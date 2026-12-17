#include "qol/stash.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>

#include <fmt/format.h>

#include "control.h"
#include "controls/plrctrls.h"
#include "cursor.h"
#include "engine/backbuffer_state.hpp"
#include "engine/clx_sprite.hpp"
#include "engine/load_clx.hpp"
#include "engine/points_in_rectangle_range.hpp"
#include "engine/rectangle.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/render/text_render.hpp"
#include "engine/size.hpp"
#include "hwcursor.hpp"
#include "levels/gendung.h"
#include "minitext.h"
#include "msg.h"
#include "multi.h"
#include "net/realm_client.h"
#include "pfile.h"
#include "plrmsg.h"
#include "qol/smart_sort.h"
#include "spells.h"
#include "stores.h"
#include "utils/format_int.hpp"
#include "utils/language.h"
#include "utils/stdcompat/algorithm.hpp"
#include "utils/str_cat.hpp"
#include "utils/utf8.hpp"

namespace devilution {

bool IsStashOpen;
StashStruct Stash;
bool IsWithdrawGoldOpen;
int WithdrawGoldValue;

namespace {

constexpr unsigned CountStashPages = 100;
constexpr unsigned LastStashPage = CountStashPages - 1;
constexpr unsigned kMaxClosedRealmStashPages = 1;
constexpr std::size_t kMaxClosedRealmStashItems = 100;
constexpr int kMaxClosedRealmGoldPile = 5000;
constexpr int kMaxClosedRealmStashGold = 300000;

struct PreCommittedGroundDrop {
	uint32_t seed = 0;
	_item_indexes idx = IDI_NONE;
	uint16_t createInfo = 0;
	bool isHeroDrop = false;
};

int InitialWithdrawGoldValue;
bool gHoldItemFromStash = false;
std::optional<StashStruct> gCommittedStashSnapshot;
std::deque<PreCommittedGroundDrop> gPreCommittedGroundDrops;

unsigned GetClosedRealmMaxAccessiblePage()
{
	unsigned maxPage = 0;
	for (const auto &entry : Stash.stashGrids) {
		if (entry.first <= maxPage)
			continue;
		for (const auto &row : entry.second) {
			for (StashStruct::StashCell cell : row) {
				if (cell != 0) {
					maxPage = entry.first;
					goto next_grid;
				}
			}
		}
	next_grid:;
	}
	return maxPage;
}

bool ShouldShowClosedRealmStashPageArrows()
{
	return GetClosedRealmMaxAccessiblePage() > 0U || Stash.GetPage() > 0U;
}

struct PlayerInventorySnapshot {
	std::array<Item, NUM_INVLOC> invBody {};
	std::array<Item, InventoryGridCells> invList {};
	std::array<Item, MaxBeltItems> spdList {};
	std::array<int8_t, InventoryGridCells> invGrid {};
	Item holdItem {};
	int numInv = 0;
	int gold = 0;

	static PlayerInventorySnapshot Capture(const Player &player)
	{
		PlayerInventorySnapshot snap {};
		std::copy_n(player.InvBody, NUM_INVLOC, snap.invBody.begin());
		std::copy_n(player.InvList, InventoryGridCells, snap.invList.begin());
		std::copy_n(player.SpdList, MaxBeltItems, snap.spdList.begin());
		std::copy_n(player.InvGrid, InventoryGridCells, snap.invGrid.begin());
		snap.holdItem = player.HoldItem;
		snap.numInv = player._pNumInv;
		snap.gold = player._pGold;
		return snap;
	}

	void Restore(Player &player) const
	{
		std::copy_n(invBody.begin(), NUM_INVLOC, player.InvBody);
		std::copy_n(invList.begin(), InventoryGridCells, player.InvList);
		std::copy_n(spdList.begin(), MaxBeltItems, player.SpdList);
		std::copy_n(invGrid.begin(), InventoryGridCells, player.InvGrid);
		player.HoldItem = holdItem;
		player._pNumInv = numInv;
		player._pGold = gold;
		if (gbIsClosedRealm && &player == MyPlayer) {
			GetRealmClient().SealLocalPlayerGuardStats();
		}
		CalcPlrInv(player, true);
		if (&player == MyPlayer) {
			NewCursor(player.HoldItem);
			RedrawComponent(PanelDrawComponent::Belt);
		}
	}
};

void RollbackClosedRealmStashDeposit(Player &player, const StashStruct &stashBefore, const PlayerInventorySnapshot &heroBefore, bool wasHeldFromStash, string_view message)
{
	Stash = stashBefore;
	heroBefore.Restore(player);
	if (!wasHeldFromStash && !player.HoldItem.isEmpty()) {
		if (TryRestoreHoldItemToHero(player)) {
			pfile_write_hero_sync(false);
		}
	}
	SetHoldItemFromStash(wasHeldFromStash && !player.HoldItem.isEmpty());
	EventPlrMsg(message, UiFlags::ColorRed);
	PlaySFX(IS_TITLEMOV);
}

constexpr Size ButtonSize { 27, 16 };
/** Contains mappings for the buttons in the stash (2 navigation buttons, withdraw gold buttons, 2 navigation buttons) */
constexpr Rectangle StashButtonRect[] = {
	// clang-format off
	{ {  19, 19 }, ButtonSize }, // 10 left
	{ {  56, 19 }, ButtonSize }, // 1 left
	{ {  93, 19 }, ButtonSize }, // withdraw gold
	{ { 242, 19 }, ButtonSize }, // 1 right
	{ { 279, 19 }, ButtonSize }  // 10 right
	// clang-format on
};

constexpr Size StashGridSize { 10, 10 };
constexpr PointsInRectangleRange<int> StashGridRange { { { 0, 0 }, StashGridSize } };

OptionalOwnedClxSpriteList StashPanelArt;
OptionalOwnedClxSpriteList StashNavButtonArt;

/**
 * @param page The stash page index.
 * @param position Position to add the item to.
 * @param stashListIndex The item's StashList index
 * @param itemSize Size of item
 */
void AddItemToStashGrid(unsigned page, Point position, uint16_t stashListIndex, Size itemSize)
{
	for (Point point : PointsInRectangle(Rectangle { position, itemSize })) {
		Stash.stashGrids[page][point.x][point.y] = stashListIndex + 1;
	}
}

std::optional<Point> FindTargetSlotUnderItemCursor(Point cursorPosition, Size itemSize)
{
	for (auto point : StashGridRange) {
		Rectangle cell {
			GetStashSlotCoord(point),
			InventorySlotSizeInPixels + 1
		};

		if (cell.contains(cursorPosition)) {
			// When trying to paste into the stash we need to determine the top left cell of the nearest area that could fit the item, not the slot under the center/hot pixel.
			if (itemSize.height <= 1 && itemSize.width <= 1) {
				// top left cell of a 1x1 item is the same cell as the hot pixel, no work to do
				return point;
			}
			// Otherwise work out how far the central cell is from the top-left cell
			Displacement hotPixelCellOffset = { (itemSize.width - 1) / 2, (itemSize.height - 1) / 2 };
			// For even dimension items we need to work out if the cursor is in the left/right (or top/bottom) half of the central cell and adjust the offset so the item lands in the area most covered by the cursor.
			if (itemSize.width % 2 == 0 && cell.contains(cursorPosition + Displacement { INV_SLOT_HALF_SIZE_PX, 0 })) {
				// hot pixel was in the left half of the cell, so we want to increase the offset to preference the column to the left
				hotPixelCellOffset.deltaX++;
			}
			if (itemSize.height % 2 == 0 && cell.contains(cursorPosition + Displacement { 0, INV_SLOT_HALF_SIZE_PX })) {
				// hot pixel was in the top half of the cell, so we want to increase the offset to preference the row above
				hotPixelCellOffset.deltaY++;
			}
			// Then work out the top left cell of the nearest area that could fit this item (as pasting on the edge of the stash would otherwise put it out of bounds)
			point.y = clamp(point.y - hotPixelCellOffset.deltaY, 0, StashGridSize.height - itemSize.height);
			point.x = clamp(point.x - hotPixelCellOffset.deltaX, 0, StashGridSize.width - itemSize.width);
			return point;
		}
	}

	return {};
}

bool IsItemAllowedInStash(const Item &item)
{
	return item._iMiscId != IMISC_ARENAPOT;
}

void CheckStashPaste(Point cursorPosition)
{
	Player &player = *MyPlayer;

	if (!IsItemAllowedInStash(player.HoldItem))
		return;

	if (gbIsClosedRealm) {
		Stash.SetPage(0);
	}

	if (!gbIsClosedRealm && player.HoldItem._itype == ItemType::Gold) {
		if (Stash.gold > std::numeric_limits<int>::max() - player.HoldItem._ivalue)
			return;
		Stash.gold += player.HoldItem._ivalue;
		player.HoldItem.clear();
		PlaySFX(IS_GOLD);
		Stash.dirty = true;
		NewCursor(CURSOR_HAND);
		return;
	}

	const Size itemSize = GetInventorySize(player.HoldItem);

	std::optional<Point> targetSlot = FindTargetSlotUnderItemCursor(cursorPosition, itemSize);
	if (!targetSlot)
		return;

	Point firstSlot = *targetSlot;

	// Check that no more than 1 item is replaced by the move
	StashStruct::StashCell stashIndex = StashStruct::EmptyCell;
	for (Point point : PointsInRectangle(Rectangle { firstSlot, itemSize })) {
		StashStruct::StashCell iv = Stash.GetItemIdAtPosition(point);
		if (iv == StashStruct::EmptyCell || stashIndex == iv)
			continue;
		if (stashIndex == StashStruct::EmptyCell) {
			stashIndex = iv; // Found first item
			continue;
		}
		return; // Found a second item
	}

	if (gbIsClosedRealm) {
		ScopedStashTransferGuard transferGuard;
		const StashStruct stashBefore = Stash;
		const PlayerInventorySnapshot heroBefore = PlayerInventorySnapshot::Capture(player);
		const bool wasHeldFromStash = IsHoldItemFromStash();

		// =========================================================================
		// Case A: Stash-originated HoldItem -> Stash (BUG-CR-21 Zero-Cursor-Limbo)
		// Server Stash still holds gCommittedStashSnapshot. Never commit a partial
		// state that omits an item floating on cursor; commit ONE OP_STASH_SAVE_REQ
		// only when cursor becomes empty, and allow local Stash<->Stash swaps with
		// zero RPCs while preserving gCommittedStashSnapshot untouched.
		// =========================================================================
		if (wasHeldFromStash) {
			if (player.HoldItem._itype == ItemType::Gold) {
				const int currentStashGold = GetPhysicalStashGoldTotal();
				const int totalRoom = std::max(0, kMaxClosedRealmStashGold - currentStashGold);

				if (stashIndex != StashStruct::EmptyCell && Stash.stashList[stashIndex]._itype == ItemType::Gold) {
					Item &existingGold = Stash.stashList[stashIndex];
					const int slotRoom = std::max(0, kMaxClosedRealmGoldPile - existingGold._ivalue);
					const int deposit = std::min({ player.HoldItem._ivalue, slotRoom, totalRoom });
					if (deposit <= 0)
						return;

					existingGold._ivalue += deposit;
					SetPlrHandGoldCurs(existingGold);
					player.HoldItem._ivalue -= deposit;

					if (player.HoldItem._ivalue <= 0) {
						player.HoldItem.clear();
						Stash.dirty = true;
						if (!sfile_write_stash_sync(true)) {
							RestoreCommittedStashSnapshot(player);
							EventPlrMsg("Stash gold merge failed: could not save stash. Stash restored.", UiFlags::ColorRed);
							PlaySFX(IS_TITLEMOV);
							return;
						}
						PlaySFX(IS_GOLD);
						SetHoldItemFromStash(false);
						NewCursor(CURSOR_HAND);
						return;
					}

					// Partial merge leaves gold remainder on cursor: keep local-only until remainder is placed.
					SetPlrHandGoldCurs(player.HoldItem);
					Stash.dirty = false;
					PlaySFX(IS_GOLD);
					NewCursor(player.HoldItem);
					return;
				}

				if (stashIndex == StashStruct::EmptyCell) {
					if (Stash.stashList.size() >= kMaxClosedRealmStashItems)
						return;
					const int deposit = std::min({ player.HoldItem._ivalue, kMaxClosedRealmGoldPile, totalRoom });
					if (deposit <= 0)
						return;

					if (deposit < player.HoldItem._ivalue) {
						Item splitGold = player.HoldItem;
						splitGold._ivalue = deposit;
						SetPlrHandGoldCurs(splitGold);
						splitGold.position = firstSlot + Displacement { 0, itemSize.height - 1 };
						Stash.stashList.emplace_back(splitGold);
						const auto newIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
						AddItemToStashGrid(0, firstSlot, newIndex, itemSize);

						player.HoldItem._ivalue -= deposit;
						SetPlrHandGoldCurs(player.HoldItem);
						Stash.dirty = false;
						PlaySFX(IS_GOLD);
						NewCursor(player.HoldItem);
						return;
					}

					Item goldToDeposit = player.HoldItem;
					SetPlrHandGoldCurs(goldToDeposit);
					goldToDeposit.position = firstSlot + Displacement { 0, itemSize.height - 1 };
					Stash.stashList.emplace_back(goldToDeposit);
					const auto newIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
					AddItemToStashGrid(0, firstSlot, newIndex, itemSize);
					player.HoldItem.clear();
					Stash.dirty = true;

					if (!sfile_write_stash_sync(true)) {
						RestoreCommittedStashSnapshot(player);
						EventPlrMsg("Stash gold move failed: could not save stash. Stash restored.", UiFlags::ColorRed);
						PlaySFX(IS_TITLEMOV);
						return;
					}

					PlaySFX(IS_GOLD);
					SetHoldItemFromStash(false);
					NewCursor(CURSOR_HAND);
					return;
				}

				// Same-container Stash <-> Stash swap (held stash gold onto occupied non-gold stash item).
				if (player.HoldItem._ivalue > kMaxClosedRealmGoldPile || player.HoldItem._ivalue > totalRoom)
					return;
				SetPlrHandGoldCurs(player.HoldItem);
			} else if (stashIndex == StashStruct::EmptyCell && Stash.stashList.size() >= kMaxClosedRealmStashItems) {
				return;
			}

			const bool isSwap = (stashIndex != StashStruct::EmptyCell);
			const _sfx_id sfxId = (player.HoldItem._itype == ItemType::Gold)
			    ? IS_GOLD
			    : ItemInvSnds[ItemCAnimTbl[player.HoldItem._iCurs]];
			player.HoldItem.position = firstSlot + Displacement { 0, itemSize.height - 1 };

			if (!isSwap) {
				Stash.stashList.emplace_back(player.HoldItem.pop());
				stashIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
				AddItemToStashGrid(Stash.GetPage(), firstSlot, stashIndex, itemSize);
				Stash.dirty = true;

				if (!sfile_write_stash_sync(true)) {
					RestoreCommittedStashSnapshot(player);
					EventPlrMsg("Stash move failed: could not save stash. Stash restored.", UiFlags::ColorRed);
					PlaySFX(IS_TITLEMOV);
					return;
				}

				PlaySFX(sfxId);
				SetHoldItemFromStash(false);
				NewCursor(CURSOR_HAND);
				return;
			}

			// Same-container Stash <-> Stash swap: apply locally with 0 RPCs and keep
			// gCommittedStashSnapshot intact until the final held item is placed or canceled.
			std::swap(Stash.stashList[stashIndex], player.HoldItem);
			for (auto &row : Stash.GetCurrentGrid()) {
				for (auto &itemId : row) {
					if (itemId - 1 == stashIndex)
						itemId = 0;
				}
			}
			AddItemToStashGrid(Stash.GetPage(), firstSlot, stashIndex, itemSize);
			Stash.dirty = false;
			PlaySFX(sfxId);
			gHoldItemFromStash = true;
			NewCursor(player.HoldItem);
			return;
		}

		// =========================================================================
		// Case B: Hero-originated HoldItem -> Stash (BUG-CR-21 Zero-Cursor-Limbo)
		// Reject cross-container occupied-slot swaps and partial gold splits so no
		// item or gold remainder can ever exist solely in Client cursor RAM.
		// =========================================================================
		if (player.HoldItem._itype == ItemType::Gold) {
			const int currentStashGold = GetPhysicalStashGoldTotal();
			const int totalRoom = std::max(0, kMaxClosedRealmStashGold - currentStashGold);

			if (stashIndex != StashStruct::EmptyCell) {
				if (Stash.stashList[stashIndex]._itype != ItemType::Gold) {
					EventPlrMsg("Place item into an empty stash slot.", UiFlags::ColorRed);
					PlaySFX(IS_TITLEMOV);
					return;
				}

				Item &existingGold = Stash.stashList[stashIndex];
				const int slotRoom = std::max(0, kMaxClosedRealmGoldPile - existingGold._ivalue);
				const int deposit = std::min({ player.HoldItem._ivalue, slotRoom, totalRoom });
				if (deposit < player.HoldItem._ivalue || deposit <= 0) {
					EventPlrMsg("Place gold into an empty stash slot or a pile with enough room.", UiFlags::ColorRed);
					PlaySFX(IS_TITLEMOV);
					return;
				}

				// Step 1: Persist Hero without the held gold first.
				if (!pfile_write_hero_sync(false)) {
					EventPlrMsg("Stash gold deposit failed: could not save hero.", UiFlags::ColorRed);
					PlaySFX(IS_TITLEMOV);
					return;
				}

				existingGold._ivalue += deposit;
				SetPlrHandGoldCurs(existingGold);
				player.HoldItem.clear();
				Stash.dirty = true;

				// Step 2: Persist Stash with the merged gold; rollback and re-flush Hero on failure.
				if (!sfile_write_stash_sync(true)) {
					RollbackClosedRealmStashDeposit(player, stashBefore, heroBefore, false,
					    "Stash gold deposit failed: could not save stash. Gold restored.");
					return;
				}

				PlaySFX(IS_GOLD);
				SetHoldItemFromStash(false);
				NewCursor(CURSOR_HAND);
				return;
			}

			if (Stash.stashList.size() >= kMaxClosedRealmStashItems)
				return;
			if (player.HoldItem._ivalue <= 0
			    || player.HoldItem._ivalue > kMaxClosedRealmGoldPile
			    || player.HoldItem._ivalue > totalRoom) {
				EventPlrMsg("Cannot deposit more than 5,000 gold per slot or exceed stash limit.", UiFlags::ColorRed);
				PlaySFX(IS_TITLEMOV);
				return;
			}

			// Step 1: Persist Hero without the held gold first.
			if (!pfile_write_hero_sync(false)) {
				EventPlrMsg("Stash gold deposit failed: could not save hero.", UiFlags::ColorRed);
				PlaySFX(IS_TITLEMOV);
				return;
			}

			Item goldToDeposit = player.HoldItem;
			SetPlrHandGoldCurs(goldToDeposit);
			goldToDeposit.position = firstSlot + Displacement { 0, itemSize.height - 1 };
			Stash.stashList.emplace_back(goldToDeposit);
			const auto newIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
			AddItemToStashGrid(0, firstSlot, newIndex, itemSize);
			player.HoldItem.clear();
			Stash.dirty = true;

			// Step 2: Persist Stash with full gold pile; rollback on failure.
			if (!sfile_write_stash_sync(true)) {
				RollbackClosedRealmStashDeposit(player, stashBefore, heroBefore, false,
				    "Stash gold deposit failed: could not save stash. Gold restored.");
				return;
			}

			PlaySFX(IS_GOLD);
			SetHoldItemFromStash(false);
			NewCursor(CURSOR_HAND);
			return;
		}

		// Non-gold Hero item -> Stash: reject occupied target slot (no cross-container swap).
		if (stashIndex != StashStruct::EmptyCell) {
			EventPlrMsg("Place item into an empty stash slot.", UiFlags::ColorRed);
			PlaySFX(IS_TITLEMOV);
			return;
		}

		if (Stash.stashList.size() >= kMaxClosedRealmStashItems)
			return;

		// Step 1: Persist Hero without the item first.
		if (!pfile_write_hero_sync(false)) {
			EventPlrMsg("Stash deposit failed: could not save hero.", UiFlags::ColorRed);
			PlaySFX(IS_TITLEMOV);
			return;
		}

		const _sfx_id sfxId = ItemInvSnds[ItemCAnimTbl[player.HoldItem._iCurs]];
		player.HoldItem.position = firstSlot + Displacement { 0, itemSize.height - 1 };
		Stash.stashList.emplace_back(player.HoldItem.pop());
		stashIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
		AddItemToStashGrid(Stash.GetPage(), firstSlot, stashIndex, itemSize);
		Stash.dirty = true;

		// Step 2: Persist Stash with the deposited item; rollback Stash & Hero on failure.
		if (!sfile_write_stash_sync(true)) {
			RollbackClosedRealmStashDeposit(player, stashBefore, heroBefore, false,
			    "Stash deposit failed: could not save stash. Item restored.");
			return;
		}

		PlaySFX(sfxId);
		SetHoldItemFromStash(false);
		NewCursor(CURSOR_HAND);
		return;
	}

	PlaySFX(ItemInvSnds[ItemCAnimTbl[player.HoldItem._iCurs]]);

	// Need to set the item anchor position to the bottom left so drawing code functions correctly.
	player.HoldItem.position = firstSlot + Displacement { 0, itemSize.height - 1 };

	if (stashIndex == StashStruct::EmptyCell) {
		Stash.stashList.emplace_back(player.HoldItem.pop());
		// stashList will have at most 10 000 items, up to 65 535 are supported with uint16_t indexes
		stashIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
	} else {
		// swap the held item and whatever was in the stash at this position
		std::swap(Stash.stashList[stashIndex], player.HoldItem);
		// then clear the space occupied by the old item
		for (auto &row : Stash.GetCurrentGrid()) {
			for (auto &itemId : row) {
				if (itemId - 1 == stashIndex)
					itemId = 0;
			}
		}
	}

	// Finally mark the area now occupied by the pasted item in the current page/grid.
	AddItemToStashGrid(Stash.GetPage(), firstSlot, stashIndex, itemSize);

	Stash.dirty = true;

	NewCursor(player.HoldItem);
}

void CheckStashCut(Point cursorPosition, bool automaticMove)
{
	Player &player = *MyPlayer;

	if (IsWithdrawGoldOpen) {
		IsWithdrawGoldOpen = false;
		WithdrawGoldValue = 0;
	}

	Point slot = InvalidStashPoint;

	for (auto point : StashGridRange) {
		Rectangle cell {
			GetStashSlotCoord(point),
			InventorySlotSizeInPixels + 1
		};

		// check which inventory rectangle the mouse is in, if any
		if (cell.contains(cursorPosition)) {
			slot = point;
			break;
		}
	}

	if (slot == InvalidStashPoint) {
		return;
	}

	if (gbIsClosedRealm) {
		StashStruct::StashCell iv = Stash.GetItemIdAtPosition(slot);
		if (iv == StashStruct::EmptyCell || iv >= Stash.stashList.size())
			return;

		const Item itemToCut = Stash.stashList[iv];
		if (itemToCut.isEmpty())
			return;

		ScopedStashTransferGuard transferGuard;
		const StashStruct stashBefore = Stash;
		const PlayerInventorySnapshot heroBefore = PlayerInventorySnapshot::Capture(player);

		if (automaticMove) {
			const bool toBelt = CanBePlacedOnBelt(itemToCut);
			const bool canMove = toBelt
			    ? AutoPlaceItemInBelt(player, itemToCut, false)
			    : AutoEquip(player, itemToCut, false);
			if (!canMove) {
				player.SaySpecific(toBelt ? HeroSpeech::IHaveNoRoom : HeroSpeech::ICantDoThat);
				return;
			}

			// Step 1: Remove from Stash and commit OP_STASH_SAVE_REQ FIRST.
			Stash.RemoveStashItem(iv);
			Stash.dirty = true;
			if (!sfile_write_stash_sync(true)) {
				Stash = stashBefore;
				EventPlrMsg("Stash withdrawal failed: could not save stash.", UiFlags::ColorRed);
				PlaySFX(IS_TITLEMOV);
				return;
			}

			// Place into Hero (Belt or Equipment).
			const bool moved = toBelt
			    ? AutoPlaceItemInBelt(player, itemToCut, true)
			    : AutoEquip(player, itemToCut, true);
			if (!moved) {
				Stash = stashBefore;
				Stash.dirty = true;
				if (sfile_write_stash_sync(true)) {
					Stash.dirty = false;
				} else {
					Stash.dirty = true;
					GetRealmClient().StagePostDisconnectStashSave();
				}
				EventPlrMsg("Stash withdrawal failed: no room on hero. Item restored to stash.", UiFlags::ColorRed);
				PlaySFX(IS_TITLEMOV);
				return;
			}

			CalcPlrInv(player, true);

			// Step 2: Commit OP_HERO_SAVE_REQ; rollback Hero & Stash and re-flush Stash on failure.
			if (!pfile_write_hero_sync(false)) {
				heroBefore.Restore(player);
				Stash = stashBefore;
				Stash.dirty = true;
				if (sfile_write_stash_sync(true)) {
					Stash.dirty = false;
				} else {
					Stash.dirty = true;
					GetRealmClient().StagePostDisconnectStashSave();
				}
				EventPlrMsg("Stash withdrawal failed: could not save hero. Item restored to stash.", UiFlags::ColorRed);
				PlaySFX(IS_TITLEMOV);
				return;
			}

			SetHoldItemFromStash(false);
			PlaySFX(!toBelt ? ItemInvSnds[ItemCAnimTbl[itemToCut._iCurs]] : IS_IGRAB);
			return;
		}

		// Left-click pickup to cursor (BUG-CR-21 Zero-Cursor-Limbo):
		// Snapshot the last server-committed Stash and remove locally only; DO NOT send
		// OP_STASH_SAVE_REQ yet. Server Stash DB retains the item until committed at placement.
		if (!gCommittedStashSnapshot) {
			gCommittedStashSnapshot = Stash;
		}
		Stash.RemoveStashItem(iv);
		Stash.dirty = false;

		player.HoldItem = itemToCut;
		player.HoldItem._iStatFlag = player.CanUseItem(player.HoldItem);
		CalcPlrInv(player, true);
		gHoldItemFromStash = true;
		PlaySFX(IS_IGRAB);
		NewCursor(player.HoldItem);
		return;
	}

	Item &holdItem = player.HoldItem;
	holdItem.clear();

	bool automaticallyMoved = false;
	bool automaticallyEquipped = false;

	StashStruct::StashCell iv = Stash.GetItemIdAtPosition(slot);
	if (iv != StashStruct::EmptyCell) {
		holdItem = Stash.stashList[iv];
		if (automaticMove) {
			if (CanBePlacedOnBelt(holdItem)) {
				automaticallyMoved = AutoPlaceItemInBelt(player, holdItem, true);
			} else {
				automaticallyMoved = automaticallyEquipped = AutoEquip(player, holdItem);
			}
		}

		if (!automaticMove || automaticallyMoved) {
			Stash.RemoveStashItem(iv);
		}
	}

	if (!holdItem.isEmpty()) {
		CalcPlrInv(player, true);
		holdItem._iStatFlag = player.CanUseItem(holdItem);
		if (automaticallyEquipped) {
			PlaySFX(ItemInvSnds[ItemCAnimTbl[holdItem._iCurs]]);
		} else if (!automaticMove || automaticallyMoved) {
			PlaySFX(IS_IGRAB);
		}

		if (automaticMove) {
			if (!automaticallyMoved) {
				if (CanBePlacedOnBelt(holdItem)) {
					player.SaySpecific(HeroSpeech::IHaveNoRoom);
				} else {
					player.SaySpecific(HeroSpeech::ICantDoThat);
				}
			}

			holdItem.clear();
		} else {
			NewCursor(holdItem);
		}
	}
}

void WithdrawGold(Player &player, int amount)
{
	if (&player == MyPlayer && IsClosedRealmItemRpcLocked())
		return;
	if (gbIsClosedRealm)
		return;
	AddGoldToInventory(player, amount);
	Stash.gold -= amount;
	Stash.dirty = true;
}

} // namespace

bool IsHoldItemFromStash()
{
	return gHoldItemFromStash && MyPlayer != nullptr && !MyPlayer->HoldItem.isEmpty();
}

void SetHoldItemFromStash(bool fromStash)
{
	gHoldItemFromStash = fromStash;
	if (!fromStash) {
		gCommittedStashSnapshot.reset();
	}
}

bool HasCommittedStashSnapshot()
{
	return gCommittedStashSnapshot.has_value();
}

void RestoreCommittedStashSnapshot(Player &player)
{
	if (gCommittedStashSnapshot) {
		Stash = *gCommittedStashSnapshot;
		gCommittedStashSnapshot.reset();
	}
	Stash.dirty = false;
	player.HoldItem.clear();
	gHoldItemFromStash = false;
	CalcPlrInv(player, true);
	if (&player == MyPlayer) {
		NewCursor(CURSOR_HAND);
		RedrawComponent(PanelDrawComponent::Belt);
	}
}

bool CommitStashSnapshotRemovalForDestination(StashStruct &outCommittedBackup)
{
	outCommittedBackup = gCommittedStashSnapshot ? *gCommittedStashSnapshot : Stash;
	Stash.dirty = true;
	if (!sfile_write_stash_sync(true)) {
		return false;
	}
	gCommittedStashSnapshot.reset();
	return true;
}

void RollbackStashAfterDestinationFailure(Player &player, const StashStruct &committedBackup)
{
	Stash = committedBackup;
	Stash.dirty = true;
	// CLI-BLK-02: Clear Stash.dirty ONLY on confirmed server OK; if rollback save fails
	// (e.g. mid-transfer disconnect), keep Stash.dirty = true and stage the one-shot Lobby stash save.
	if (sfile_write_stash_sync(true)) {
		Stash.dirty = false;
	} else {
		Stash.dirty = true;
		GetRealmClient().StagePostDisconnectStashSave();
		EventPlrMsg("Stash rollback save pending — will commit on Lobby reconnect.", UiFlags::ColorRed);
	}
	gCommittedStashSnapshot.reset();
	player.HoldItem.clear();
	gHoldItemFromStash = false;
	CalcPlrInv(player, true);
	if (&player == MyPlayer) {
		NewCursor(CURSOR_HAND);
		RedrawComponent(PanelDrawComponent::Belt);
	}
}

bool CommitClosedRealmStashGroundDrop(Player &player, Point itemTile, bool syncPutCmd)
{
	if (!gbIsClosedRealm || !IsHoldItemFromStash() || player.HoldItem.isEmpty())
		return false;
	if (IsClosedRealmItemRpcLocked())
		return false;

	RealmClient &realm = GetRealmClient();
	std::string floorErr;
	if (currlevel != 0 || leveltype != DTYPE_TOWN || !realm.EnsureServerFloorSynced(0, &floorErr)) {
		EventPlrMsg("Stash items can only be dropped in Town.", UiFlags::ColorRed);
		PlaySFX(IS_TITLEMOV);
		return false;
	}

	if (ActiveItemCount >= MAXITEMS) {
		EventPlrMsg("Drop failed: no room on the ground.", UiFlags::ColorRed);
		PlaySFX(IS_TITLEMOV);
		return false;
	}
	if (!CanPut(itemTile)) {
		std::optional<Point> fallbackTile = FindAdjacentPositionForItem(player.position.tile, player._pdir);
		if (!fallbackTile) {
			EventPlrMsg("Drop failed: no room on the ground.", UiFlags::ColorRed);
			PlaySFX(IS_TITLEMOV);
			return false;
		}
		itemTile = *fallbackTile;
	}

	ScopedStashTransferGuard transferGuard;
	const Item itemToDrop = player.HoldItem;
	StashStruct committedBackup {};

	// Step 1: Commit Stash removal first (item leaves Server Stash).
	if (!CommitStashSnapshotRemovalForDestination(committedBackup)) {
		RestoreCommittedStashSnapshot(player);
		EventPlrMsg("Drop failed: could not save stash. Item restored to stash.", UiFlags::ColorRed);
		PlaySFX(IS_TITLEMOV);
		return false;
	}

	// Step 2: Register the authoritative ground drop on the server.
	if (!realm.NotifyItemDrop(itemToDrop, itemTile)) {
		RollbackStashAfterDestinationFailure(player, committedBackup);
		EventPlrMsg("Drop failed: realm rejected ground drop. Item restored to stash.", UiFlags::ColorRed);
		PlaySFX(IS_TITLEMOV);
		return false;
	}

	// Both Step 1 and Step 2 succeeded; record provenance so OnPutItem skips duplicate OP_ITEM_DROP_REQ.
	RegisterPreCommittedClosedRealmGroundDrop(itemToDrop, false);
	NetSendCmdPItem(true, syncPutCmd ? CMD_SYNCPUTITEM : CMD_PUTITEM, itemTile, itemToDrop);
	player.HoldItem.clear();
	SetHoldItemFromStash(false);
	if (&player == MyPlayer) {
		NewCursor(CURSOR_HAND);
	}
	return true;
}

bool CommitClosedRealmHeroGroundDrop(Player &player, Point itemTile, bool syncPutCmd)
{
	if (!gbIsClosedRealm || player.HoldItem.isEmpty())
		return false;
	if (IsClosedRealmItemRpcLocked())
		return false;

	if (player.HoldItem._itype == ItemType::Gold && player.HoldItem._ivalue <= 0) {
		player.HoldItem.clear();
		SetHoldItemFromStash(false);
		if (&player == MyPlayer)
			NewCursor(CURSOR_HAND);
		return false;
	}

	// Non-blocking authoritative Closed Realm drop: enqueue OP_ITEM_DROP_REQ without
	// mutating HoldItem, cursor, ground arrays, or broadcasting CMD_PUTITEM / CMD_SYNCPUTITEM
	// until verified OK confirmation arrives in RealmClient::PumpAsyncRealmReplies().
	return GetRealmClient().RequestHeroItemDropAsync(player, itemTile, syncPutCmd);
}

void RegisterPreCommittedClosedRealmGroundDrop(const Item &item, bool wasHeroDrop)
{
	gPreCommittedGroundDrops.push_back(PreCommittedGroundDrop {
	    static_cast<uint32_t>(item._iSeed),
	    item.IDidx,
	    item._iCreateInfo,
	    wasHeroDrop });
}

bool HasPreCommittedClosedRealmGroundDropByKey(uint32_t seed, _item_indexes idx, uint16_t createInfo)
{
	for (const auto &entry : gPreCommittedGroundDrops) {
		if (seed == entry.seed && idx == entry.idx && createInfo == entry.createInfo) {
			return true;
		}
	}
	return false;
}

bool ConsumePreCommittedClosedRealmGroundDropByKey(uint32_t seed, _item_indexes idx, uint16_t createInfo, bool *outWasHeroDrop)
{
	for (auto it = gPreCommittedGroundDrops.begin(); it != gPreCommittedGroundDrops.end(); ++it) {
		if (seed == it->seed && idx == it->idx && createInfo == it->createInfo) {
			if (outWasHeroDrop != nullptr)
				*outWasHeroDrop = it->isHeroDrop;
			gPreCommittedGroundDrops.erase(it);
			return true;
		}
	}
	return false;
}

bool ConsumePreCommittedClosedRealmGroundDrop(const Item &item, bool *outWasHeroDrop)
{
	return ConsumePreCommittedClosedRealmGroundDropByKey(
	    static_cast<uint32_t>(item._iSeed), item.IDidx, item._iCreateInfo, outWasHeroDrop);
}

bool TryRestoreHoldItemToHero(Player &player, bool allowAutoEquip)
{
	if (player.HoldItem.isEmpty())
		return true;

	if (player.HoldItem._itype == ItemType::Gold) {
		if (RoomForGold() < player.HoldItem._ivalue)
			return false;
		AddGoldToInventory(player, player.HoldItem._ivalue);
		player.HoldItem.clear();
		player._pGold = CalculateGold(player);
		if (gbIsClosedRealm && &player == MyPlayer) {
			GetRealmClient().SealLocalPlayerGuardStats();
		}
		CalcPlrInv(player, true);
		if (&player == MyPlayer)
			NewCursor(CURSOR_HAND);
		return true;
	}

	const bool canAutoEquip = allowAutoEquip && player._pmode != PM_DEATH && player._pHitPoints > 0;
	if (AutoPlaceItemInInventory(player, player.HoldItem, true)
	    || AutoPlaceItemInBelt(player, player.HoldItem, true)
	    || (canAutoEquip && AutoEquip(player, player.HoldItem, true))) {
		player.HoldItem.clear();
		CalcPlrInv(player, true);
		if (&player == MyPlayer) {
			NewCursor(CURSOR_HAND);
			RedrawComponent(PanelDrawComponent::Belt);
		}
		return true;
	}

	return false;
}

void SettleClosedRealmHoldItemForExit(Player &player)
{
	if (!gbIsClosedRealm || (player.HoldItem.isEmpty() && !gCommittedStashSnapshot))
		return;

	ScopedStashTransferGuard transferGuard;

	// BUG-CR-21 Zero-Cursor-Limbo: Stash-originated cursor items were never removed from
	// the server Stash DB. Restore local Stash from gCommittedStashSnapshot with ZERO RPCs
	// and never call TryRestoreHoldItemToHero or StagePostDisconnectStashSave (safe even
	// with 100% full Hero inventory and a hard-killed VPS server).
	if (IsHoldItemFromStash() || gCommittedStashSnapshot) {
		RestoreCommittedStashSnapshot(player);
		return;
	}

	// Hero-originated cursor item: restore back into Hero locally (if disconnected) or
	// restore + save Hero (if connected).
	RealmClient &realm = GetRealmClient();
	if (!realm.IsConnected() || !realm.IsAuthenticated() || realm.HasInGameDisconnectPending()) {
		TryRestoreHoldItemToHero(player);
		SetHoldItemFromStash(false);
		return;
	}

	const StashStruct stashBefore = Stash;
	const PlayerInventorySnapshot heroBefore = PlayerInventorySnapshot::Capture(player);
	const Item holdCopy = player.HoldItem;

	if (TryRestoreHoldItemToHero(player)) {
		if (pfile_write_hero_sync(false)) {
			SetHoldItemFromStash(false);
			return;
		}
		heroBefore.Restore(player);
	}

	if (AutoPlaceItemInStash(player, holdCopy, false)) {
		if (pfile_write_hero_sync(false)) {
			if (AutoPlaceItemInStash(player, holdCopy, true) && sfile_write_stash_sync(true)) {
				player.HoldItem.clear();
				SetHoldItemFromStash(false);
				if (&player == MyPlayer)
					NewCursor(CURSOR_HAND);
				return;
			}
			Stash = stashBefore;
			heroBefore.Restore(player);
		}
	}
}

Point GetStashSlotCoord(Point slot)
{
	constexpr int StashNextCell = INV_SLOT_SIZE_PX + 1; // spacing between each cell

	return GetPanelPosition(UiPanels::Stash, slot * StashNextCell + Displacement { 17, 48 });
}

void FreeStashGFX()
{
	StashNavButtonArt = std::nullopt;
	StashPanelArt = std::nullopt;
}

void InitStash()
{
	InitialWithdrawGoldValue = 0;
	gHoldItemFromStash = false;
	gCommittedStashSnapshot.reset();
	gPreCommittedGroundDrops.clear();

	if (!HeadlessMode) {
		StashPanelArt = LoadClx("data\\stash.clx");
		StashNavButtonArt = LoadClx("data\\stashnavbtns.clx");
	}
}

void TransferItemToInventory(Player &player, uint16_t itemId)
{
	if (&player == MyPlayer && IsClosedRealmItemRpcLocked())
		return;
	if (itemId == StashStruct::EmptyCell || itemId >= Stash.stashList.size()) {
		return;
	}

	const Item item = Stash.stashList[itemId];
	if (item.isEmpty()) {
		return;
	}

	if (gbIsClosedRealm) {
		const bool isGold = (item._itype == ItemType::Gold);
		const bool hasRoom = isGold
		    ? (RoomForGold() >= item._ivalue)
		    : AutoPlaceItemInInventory(player, item, false);
		if (!hasRoom) {
			player.SaySpecific(HeroSpeech::IHaveNoRoom);
			return;
		}

		ScopedStashTransferGuard transferGuard;
		const StashStruct stashBefore = Stash;
		const PlayerInventorySnapshot heroBefore = PlayerInventorySnapshot::Capture(player);

		// Step 1: Remove from Stash and commit OP_STASH_SAVE_REQ FIRST.
		Stash.RemoveStashItem(itemId);
		Stash.dirty = true;
		if (!sfile_write_stash_sync(true)) {
			Stash = stashBefore;
			EventPlrMsg("Stash withdrawal failed: could not save stash.", UiFlags::ColorRed);
			PlaySFX(IS_TITLEMOV);
			return;
		}

		// Place item or gold into Hero inventory.
		bool placed = false;
		if (isGold) {
			AddGoldToInventory(player, item._ivalue);
			player._pGold = CalculateGold(player);
			if (gbIsClosedRealm && &player == MyPlayer) {
				GetRealmClient().SealLocalPlayerGuardStats();
			}
			placed = true;
		} else {
			placed = AutoPlaceItemInInventory(player, item, true);
		}
		if (!placed) {
			Stash = stashBefore;
			Stash.dirty = true;
			if (sfile_write_stash_sync(true)) {
				Stash.dirty = false;
			} else {
				Stash.dirty = true;
				GetRealmClient().StagePostDisconnectStashSave();
			}
			EventPlrMsg("Stash withdrawal failed: could not place item. Item restored to stash.", UiFlags::ColorRed);
			PlaySFX(IS_TITLEMOV);
			return;
		}

		CalcPlrInv(player, true);

		// Step 2: Commit OP_HERO_SAVE_REQ; rollback Hero & Stash and re-flush Stash on failure.
		if (!pfile_write_hero_sync(false)) {
			heroBefore.Restore(player);
			Stash = stashBefore;
			Stash.dirty = true;
			if (sfile_write_stash_sync(true)) {
				Stash.dirty = false;
			} else {
				Stash.dirty = true;
				GetRealmClient().StagePostDisconnectStashSave();
			}
			EventPlrMsg("Stash withdrawal failed: could not save hero. Item restored to stash.", UiFlags::ColorRed);
			PlaySFX(IS_TITLEMOV);
			return;
		}

		PlaySFX(isGold ? IS_GOLD : ItemInvSnds[ItemCAnimTbl[item._iCurs]]);
		return;
	}

	if (item._itype == ItemType::Gold) {
		if (RoomForGold() < item._ivalue) {
			player.SaySpecific(HeroSpeech::IHaveNoRoom);
			return;
		}
		AddGoldToInventory(player, item._ivalue);
		player._pGold = CalculateGold(player);
	} else if (!AutoPlaceItemInInventory(player, item, true)) {
		player.SaySpecific(HeroSpeech::IHaveNoRoom);
		return;
	}

	PlaySFX(ItemInvSnds[ItemCAnimTbl[item._iCurs]]);

	Stash.RemoveStashItem(itemId);
}

int StashButtonPressed = -1;
bool StashSortButtonPressed = false;

void CheckStashButtonRelease(Point mousePosition)
{
	if (StashSortButtonPressed) {
		StashSortButtonPressed = false;
		Rectangle sortBtn = StashSortButtonRect;
		sortBtn.position = GetPanelPosition(UiPanels::Stash, sortBtn.position);
		if (IsStashOpen && sortBtn.contains(mousePosition)) {
			if (SortStashPage(Stash.GetPage(), true)) {
				PlaySFX(IS_IGRAB);
			} else {
				PlaySFX(IS_TITLEMOV);
			}
		}
		StashButtonPressed = -1;
		return;
	}
	if (gbIsClosedRealm) {
		if (!ShouldShowClosedRealmStashPageArrows() || StashButtonPressed == -1) {
			StashButtonPressed = -1;
			return;
		}
		Rectangle stashButton = StashButtonRect[StashButtonPressed];
		stashButton.position = GetPanelPosition(UiPanels::Stash, stashButton.position);
		if (stashButton.contains(mousePosition)) {
			if (StashButtonPressed == 1) {
				Stash.PreviousPage();
			} else if (StashButtonPressed == 3) {
				const unsigned maxOverflowPage = GetClosedRealmMaxAccessiblePage();
				if (Stash.GetPage() < maxOverflowPage)
					Stash.NextPage();
			}
		}
		StashButtonPressed = -1;
		return;
	}
	if (StashButtonPressed == -1)
		return;

	Rectangle stashButton = StashButtonRect[StashButtonPressed];
	stashButton.position = GetPanelPosition(UiPanels::Stash, stashButton.position);
	if (stashButton.contains(mousePosition)) {
		switch (StashButtonPressed) {
		case 0:
			Stash.PreviousPage(10);
			break;
		case 1:
			Stash.PreviousPage();
			break;
		case 2:
			StartGoldWithdraw();
			break;
		case 3:
			Stash.NextPage();
			break;
		case 4:
			Stash.NextPage(10);
			break;
		}
	}

	StashButtonPressed = -1;
}

void CheckStashButtonPress(Point mousePosition)
{
	StashSortButtonPressed = false;
	if (IsClosedRealmItemRpcLocked()) {
		StashButtonPressed = -1;
		return;
	}
	if (IsStashOpen) {
		Rectangle sortBtn = StashSortButtonRect;
		sortBtn.position = GetPanelPosition(UiPanels::Stash, sortBtn.position);
		if (sortBtn.contains(mousePosition)) {
			StashButtonPressed = -1;
			if (CanSortStashPage(Stash.GetPage())) {
				StashSortButtonPressed = true;
			} else {
				PlaySFX(IS_TITLEMOV);
			}
			return;
		}
	}
	if (gbIsClosedRealm) {
		if (!ShouldShowClosedRealmStashPageArrows()) {
			StashButtonPressed = -1;
			return;
		}
		for (int i : { 1, 3 }) {
			Rectangle stashButton = StashButtonRect[i];
			stashButton.position = GetPanelPosition(UiPanels::Stash, stashButton.position);
			if (stashButton.contains(mousePosition)) {
				StashButtonPressed = i;
				return;
			}
		}
		StashButtonPressed = -1;
		return;
	}

	Rectangle stashButton;

	for (int i = 0; i < 5; i++) {
		stashButton = StashButtonRect[i];
		stashButton.position = GetPanelPosition(UiPanels::Stash, stashButton.position);
		if (stashButton.contains(mousePosition)) {
			StashButtonPressed = i;
			return;
		}
	}

	StashButtonPressed = -1;
}

void DrawStash(const Surface &out)
{
	if (gbIsClosedRealm && Stash.GetPage() > LastStashPage) {
		Stash.SetPage(LastStashPage);
	}
	const bool showClosedRealmPageArrows = gbIsClosedRealm && ShouldShowClosedRealmStashPageArrows();
	const Point panelPos = GetPanelPosition(UiPanels::Stash);

	RenderClxSprite(out, (*StashPanelArt)[0], panelPos);

	const bool hideSinglePageStrip = gbIsClosedRealm && !showClosedRealmPageArrows;
	if (hideSinglePageStrip) {
		// Cover top [ 1 ] page box (x=130..190, y=2..14) with continuous adjacent top bevel/stone border (x=56..116, y=2..14).
		for (int dy = 0; dy < 13; ++dy) {
			const int py = panelPos.y + 2 + dy;
			for (int dx = 0; dx < 61; ++dx) {
				const Point src { panelPos.x + 56 + dx, py };
				const Point dst { panelPos.x + 130 + dx, py };
				if (out.InBounds(src) && out.InBounds(dst)) {
					out[dst] = out[src];
				}
			}
		}
		// Cover left (<<, <: x=15..86, y=15..36) and right (>, >>: x=238..309, y=15..36) nav button wells
		// with matching mottled dark stone sampled directly from the clean recess strip above (y=11..14),
		// leaving the Gold withdraw button (x=90..120) and Gold readout box (x=121..235) completely untouched.
		auto fillStoneRect = [&](int startX, int width) {
			for (int dy = 0; dy < 22; ++dy) {
				const int py = panelPos.y + 15 + dy;
				const int srcY = panelPos.y + 11 + (dy & 3);
				const int rowShift = (dy >> 2) * 11;
				for (int dx = 0; dx < width; ++dx) {
					const Point src { panelPos.x + startX + ((dx + rowShift) % width), srcY };
					const Point dst { panelPos.x + startX + dx, py };
					if (out.InBounds(src) && out.InBounds(dst)) {
						out[dst] = out[src];
					}
				}
			}
		};
		fillStoneRect(15, 72);
		fillStoneRect(238, 72);
	}

	if (StashButtonPressed != -1 && (!gbIsClosedRealm || (showClosedRealmPageArrows && (StashButtonPressed == 1 || StashButtonPressed == 3)))) {
		Point stashButton = GetPanelPosition(UiPanels::Stash, StashButtonRect[StashButtonPressed].position);
		RenderClxSprite(out, (*StashNavButtonArt)[StashButtonPressed], stashButton);
	}

	constexpr Displacement offset { 0, INV_SLOT_SIZE_PX - 1 };

	for (auto slot : StashGridRange) {
		StashStruct::StashCell itemId = Stash.GetItemIdAtPosition(slot);
		if (itemId == StashStruct::EmptyCell) {
			continue; // No item in the given slot
		}
		Item &item = Stash.stashList[itemId];
		InvDrawSlotBack(out, GetStashSlotCoord(slot) + offset, InventorySlotSizeInPixels, item._iMagical);
	}

	for (auto slot : StashGridRange) {
		StashStruct::StashCell itemId = Stash.GetItemIdAtPosition(slot);
		if (itemId == StashStruct::EmptyCell) {
			continue; // No item in the given slot
		}

		Item &item = Stash.stashList[itemId];
		if (item.position != slot) {
			continue; // Not the first slot of the item
		}

		int frame = item._iCurs + CURSOR_FIRSTITEM;

		const Point position = GetStashSlotCoord(item.position) + offset;
		const ClxSprite sprite = GetInvItemSprite(frame);

		if (pcursstashitem == itemId) {
			uint8_t color = GetOutlineColor(item, true);
			ClxDrawOutline(out, color, position, sprite);
		}

		DrawItem(item, out, position, sprite);
	}

	Point position = panelPos;
	UiFlags style = UiFlags::VerticalCenter | UiFlags::ColorWhite;

	const unsigned displayedPage = Stash.GetPage() + 1U;
	const int displayedGold = gbIsClosedRealm ? GetPhysicalStashGoldTotal() : Stash.gold;
	if (!hideSinglePageStrip) {
		DrawString(out, StrCat(displayedPage), { position + Displacement { 132, 0 }, { 57, 11 } }, UiFlags::AlignCenter | style);
	}
	DrawString(out, FormatInteger(displayedGold), { position + Displacement { 122, 19 }, { 107, 13 } }, UiFlags::AlignRight | style);

	Rectangle sortBtn = StashSortButtonRect;
	sortBtn.position = GetPanelPosition(UiPanels::Stash, sortBtn.position);
	const bool sortHovered = sortBtn.contains(MousePosition);
	const bool sortEnabled = CanSortStashPage(Stash.GetPage());
	DrawSortButton(out, sortBtn, sortHovered, StashSortButtonPressed && sortHovered, sortEnabled);
}

void CheckStashItem(Point mousePosition, bool isShiftHeld, bool isCtrlHeld)
{
	if (IsClosedRealmItemRpcLocked())
		return;
	if (!MyPlayer->HoldItem.isEmpty()) {
		CheckStashPaste(mousePosition);
	} else if (isCtrlHeld) {
		TransferItemToInventory(*MyPlayer, pcursstashitem);
	} else {
		CheckStashCut(mousePosition, isShiftHeld);
	}
}

uint16_t CheckStashHLight(Point mousePosition)
{
	Rectangle sortBtn = StashSortButtonRect;
	sortBtn.position = GetPanelPosition(UiPanels::Stash, sortBtn.position);
	if (sortBtn.contains(mousePosition)) {
		InfoColor = UiFlags::ColorWhitegold;
		InfoString = _("Sort Stash Page (R)");
		return StashStruct::EmptyCell;
	}

	Point slot = InvalidStashPoint;
	for (auto point : StashGridRange) {
		Rectangle cell {
			GetStashSlotCoord(point),
			InventorySlotSizeInPixels + 1
		};

		if (cell.contains(mousePosition)) {
			slot = point;
			break;
		}
	}

	if (slot == InvalidStashPoint)
		return -1;

	InfoColor = UiFlags::ColorWhite;

	StashStruct::StashCell itemId = Stash.GetItemIdAtPosition(slot);
	if (itemId == StashStruct::EmptyCell) {
		return -1;
	}

	Item &item = Stash.stashList[itemId];
	if (item.isEmpty()) {
		return -1;
	}

	InfoColor = item.getTextColor();
	InfoString = item.getName();
	if (item._iIdentified) {
		PrintItemDetails(item);
	} else {
		PrintItemDur(item);
	}

	return itemId;
}

bool UseStashItem(uint16_t c)
{
	if (IsClosedRealmItemRpcLocked())
		return false;
	if (MyPlayer->_pInvincible && MyPlayer->_pHitPoints == 0)
		return true;
	if (pcurs != CURSOR_HAND)
		return true;
	if (stextflag != TalkID::None)
		return true;

	Item *item = &Stash.stashList[c];

	constexpr int SpeechDelay = 10;
	if (item->IDidx == IDI_MUSHROOM) {
		MyPlayer->Say(HeroSpeech::NowThatsOneBigMushroom, SpeechDelay);
		return true;
	}
	if (item->IDidx == IDI_FUNGALTM) {
		PlaySFX(IS_IBOOK);
		MyPlayer->Say(HeroSpeech::ThatDidntDoAnything, SpeechDelay);
		return true;
	}

	if (!item->isUsable())
		return false;

	item->updateRequiredStatsCacheForPlayer(*MyPlayer);
	if (!MyPlayer->CanUseItem(*item)) {
		MyPlayer->Say(HeroSpeech::ICantUseThisYet);
		return true;
	}

	if (IsWithdrawGoldOpen) {
		IsWithdrawGoldOpen = false;
		WithdrawGoldValue = 0;
	}

	if (item->isScroll()) {
		return true;
	}

	if (item->_iMiscId > IMISC_RUNEFIRST && item->_iMiscId < IMISC_RUNELAST && leveltype == DTYPE_TOWN) {
		return true;
	}

	const item_misc_id miscId = item->_iMiscId;
	const SpellID spellId = item->_iSpell;
	const int cursId = item->_iCurs;

	// Pre-check Stat Elixir class attribute caps before removing from Stash.
	if (IsAnyOf(miscId, IMISC_ELIXSTR, IMISC_ELIXMAG, IMISC_ELIXDEX, IMISC_ELIXVIT, IMISC_SPECELIX)) {
		const Player &player = *MyPlayer;
		bool canGainStat = false;
		switch (miscId) {
		case IMISC_ELIXSTR:
			canGainStat = player.GetBaseAttributeValue(CharacterAttribute::Strength) < player.GetMaximumAttributeValue(CharacterAttribute::Strength);
			break;
		case IMISC_ELIXMAG:
			canGainStat = player.GetBaseAttributeValue(CharacterAttribute::Magic) < player.GetMaximumAttributeValue(CharacterAttribute::Magic);
			break;
		case IMISC_ELIXDEX:
			canGainStat = player.GetBaseAttributeValue(CharacterAttribute::Dexterity) < player.GetMaximumAttributeValue(CharacterAttribute::Dexterity);
			break;
		case IMISC_ELIXVIT:
			canGainStat = player.GetBaseAttributeValue(CharacterAttribute::Vitality) < player.GetMaximumAttributeValue(CharacterAttribute::Vitality);
			break;
		case IMISC_SPECELIX:
			canGainStat = player.GetBaseAttributeValue(CharacterAttribute::Strength) < player.GetMaximumAttributeValue(CharacterAttribute::Strength)
			    || player.GetBaseAttributeValue(CharacterAttribute::Magic) < player.GetMaximumAttributeValue(CharacterAttribute::Magic)
			    || player.GetBaseAttributeValue(CharacterAttribute::Dexterity) < player.GetMaximumAttributeValue(CharacterAttribute::Dexterity)
			    || player.GetBaseAttributeValue(CharacterAttribute::Vitality) < player.GetMaximumAttributeValue(CharacterAttribute::Vitality);
			break;
		default:
			break;
		}
		if (!canGainStat) {
			MyPlayer->Say(HeroSpeech::ICantUseThisYet);
			EventPlrMsg(_("That attribute is already at its class maximum."), UiFlags::ColorWhitegold);
			return true;
		}
	}

	// Pre-check Spellbook validity and max spell level before removing from Stash.
	if (miscId == IMISC_BOOK) {
		const size_t spellIdx = static_cast<size_t>(spellId);
		if (!IsValidSpell(spellId) || spellId == SpellID::Null || GetSpellBookLevel(spellId) == -1 || spellIdx >= sizeof(MyPlayer->_pSplLvl)) {
			MyPlayer->Say(HeroSpeech::ICantUseThisYet);
			return true;
		}
		if (MyPlayer->_pSplLvl[spellIdx] >= MaxSpellLevel) {
			MyPlayer->Say(HeroSpeech::ICantUseThisYet);
			EventPlrMsg(_("That spell is already at maximum level."), UiFlags::ColorWhitegold);
			return true;
		}
	}

	if (gbIsClosedRealm && miscId != IMISC_MAPOFDOOM && miscId != IMISC_NOTE) {
		ScopedStashTransferGuard transferGuard;
		Player &player = *MyPlayer;
		const PlayerInventorySnapshot invBefore = PlayerInventorySnapshot::Capture(player);
		const int baseStrBefore = player._pBaseStr;
		const int baseMagBefore = player._pBaseMag;
		const int baseDexBefore = player._pBaseDex;
		const int baseVitBefore = player._pBaseVit;
		const int statPtsBefore = player._pStatPts;
		const int hpBefore = player._pHitPoints;
		const int maxHpBefore = player._pMaxHP;
		const int hpBaseBefore = player._pHPBase;
		const int maxHpBaseBefore = player._pMaxHPBase;
		const int manaBefore = player._pMana;
		const int maxManaBefore = player._pMaxMana;
		const int manaBaseBefore = player._pManaBase;
		const int maxManaBaseBefore = player._pMaxManaBase;
		const uint64_t memSpellsBefore = player._pMemSpells;
		int8_t splLvlBefore[64];
		std::copy(std::begin(player._pSplLvl), std::end(player._pSplLvl), std::begin(splLvlBefore));
		const SpellID rSpellBefore = player._pRSpell;
		const SpellType rSplTypeBefore = player._pRSplType;
		const StashStruct stashBefore = Stash;
		Stash.RemoveStashItem(c);
		Stash.dirty = true;
		if (!sfile_write_stash_sync(true)) {
			Stash = stashBefore;
			Stash.dirty = false;
			EventPlrMsg("Could not consume stash item: failed to save stash.", UiFlags::ColorRed);
			PlaySFX(IS_TITLEMOV);
			return true;
		}
		UseItem(MyPlayerId, miscId, spellId, -1);
		CalcPlrInv(player, true);
		GetRealmClient().SealLocalPlayerGuardStats();
		if (!pfile_write_hero_sync(false)) {
			// CLI-BLK-02: Zero silent swallow — roll back Hero and restore Stash cleanly on Hero save failure.
			invBefore.Restore(player);
			player._pBaseStr = baseStrBefore;
			player._pBaseMag = baseMagBefore;
			player._pBaseDex = baseDexBefore;
			player._pBaseVit = baseVitBefore;
			player._pStatPts = statPtsBefore;
			player._pHitPoints = hpBefore;
			player._pMaxHP = maxHpBefore;
			player._pHPBase = hpBaseBefore;
			player._pMaxHPBase = maxHpBaseBefore;
			player._pMana = manaBefore;
			player._pMaxMana = maxManaBefore;
			player._pManaBase = manaBaseBefore;
			player._pMaxManaBase = maxManaBaseBefore;
			player._pMemSpells = memSpellsBefore;
			std::copy(std::begin(splLvlBefore), std::end(splLvlBefore), std::begin(player._pSplLvl));
			player._pRSpell = rSpellBefore;
			player._pRSplType = rSplTypeBefore;
			CalcPlrInv(player, true);
			GetRealmClient().SealLocalPlayerGuardStats();
			RedrawComponent(PanelDrawComponent::Health);
			RedrawComponent(PanelDrawComponent::Mana);
			RedrawComponent(PanelDrawComponent::Belt);
			Stash = stashBefore;
			Stash.dirty = true;
			if (sfile_write_stash_sync(true)) {
				Stash.dirty = false;
			} else {
				Stash.dirty = true;
				GetRealmClient().StagePostDisconnectStashSave();
			}
			EventPlrMsg("Could not consume stash item: failed to save hero. Stash restored.", UiFlags::ColorRed);
			PlaySFX(IS_TITLEMOV);
			return true;
		}
		if (miscId == IMISC_BOOK)
			PlaySFX(IS_RBOOK);
		else
			PlaySFX(ItemInvSnds[ItemCAnimTbl[cursId]]);
		return true;
	}

	if (miscId == IMISC_BOOK)
		PlaySFX(IS_RBOOK);
	else
		PlaySFX(ItemInvSnds[ItemCAnimTbl[cursId]]);

	UseItem(MyPlayerId, miscId, spellId, -1);

	if (Stash.stashList[c]._iMiscId == IMISC_MAPOFDOOM)
		return true;
	if (Stash.stashList[c]._iMiscId == IMISC_NOTE) {
		InitQTextMsg(TEXT_BOOK9);
		CloseInventory();
		return true;
	}
	Stash.RemoveStashItem(c);

	return true;
}

void StashStruct::RemoveStashItem(StashStruct::StashCell iv)
{
	// Iterate through stashGrid and remove every reference to item
	for (auto &row : GetCurrentGrid()) {
		for (StashStruct::StashCell &itemId : row) {
			if (itemId - 1 == iv) {
				itemId = 0;
			}
		}
	}

	if (stashList.empty()) {
		return;
	}

	// If the item at the end of stash array isn't the one we removed, we need to swap its position in the array with the removed item
	StashStruct::StashCell lastItemIndex = static_cast<StashStruct::StashCell>(stashList.size() - 1);
	if (lastItemIndex != iv) {
		stashList[iv] = stashList[lastItemIndex];

		for (auto &pair : stashGrids) {
			auto &grid = pair.second;
			for (auto &row : grid) {
				for (StashStruct::StashCell &itemId : row) {
					if (itemId == lastItemIndex + 1) {
						itemId = iv + 1;
					}
				}
			}
		}
	}
	stashList.pop_back();
	dirty = true;
}

void StashStruct::SetPage(unsigned newPage)
{
	if (gbIsClosedRealm) {
		const unsigned maxPage = GetClosedRealmMaxAccessiblePage();
		const unsigned clamped = std::min(newPage, maxPage);
		if (page != clamped) {
			page = clamped;
		}
		return;
	}
	page = std::min(newPage, LastStashPage);
	dirty = true;
}

void StashStruct::NextPage(unsigned offset)
{
	if (gbIsClosedRealm) {
		const unsigned maxPage = GetClosedRealmMaxAccessiblePage();
		if (page < maxPage) {
			page += std::min(offset, maxPage - page);
		} else {
			page = maxPage;
		}
		return;
	}
	if (page <= LastStashPage) {
		page += std::min(offset, LastStashPage - page);
	} else {
		page = LastStashPage;
	}
	dirty = true;
}

void StashStruct::PreviousPage(unsigned offset)
{
	if (gbIsClosedRealm) {
		const unsigned maxPage = GetClosedRealmMaxAccessiblePage();
		if (page <= maxPage) {
			page -= std::min(offset, page);
		} else {
			page = maxPage;
		}
		return;
	}
	if (page <= LastStashPage) {
		page -= std::min(offset, page);
	} else {
		page = LastStashPage;
	}
	dirty = true;
}

void StashStruct::RefreshItemStatFlags()
{
	for (auto &item : Stash.stashList) {
		item.updateRequiredStatsCacheForPlayer(*MyPlayer);
	}
}

void StartGoldWithdraw()
{
	if (gbIsClosedRealm)
		return;

	CloseGoldDrop();

	InitialWithdrawGoldValue = std::min(RoomForGold(), Stash.gold);

	if (talkflag)
		control_reset_talk();

	Point start = GetPanelPosition(UiPanels::Stash, { 67, 128 });
	SDL_Rect rect = MakeSdlRect(start.x, start.y, 180, 20);
	SDL_SetTextInputRect(&rect);

	IsWithdrawGoldOpen = true;
	WithdrawGoldValue = 0;
	SDL_StartTextInput();
}

void WithdrawGoldKeyPress(SDL_Keycode vkey)
{
	Player &myPlayer = *MyPlayer;

	if (myPlayer._pHitPoints >> 6 <= 0) {
		CloseGoldWithdraw();
		return;
	}

	if ((vkey == SDLK_RETURN) || (vkey == SDLK_KP_ENTER)) {
		if (WithdrawGoldValue > 0) {
			WithdrawGold(myPlayer, WithdrawGoldValue);
			PlaySFX(IS_GOLD);
		}
		CloseGoldWithdraw();
	} else if (vkey == SDLK_ESCAPE) {
		CloseGoldWithdraw();
	} else if (vkey == SDLK_BACKSPACE) {
		WithdrawGoldValue /= 10;
	}
}

void DrawGoldWithdraw(const Surface &out, int amount)
{
	if (!IsWithdrawGoldOpen) {
		return;
	}

	const int dialogX = 30;

	ClxDraw(out, GetPanelPosition(UiPanels::Stash, { dialogX, 178 }), (*pGBoxBuff)[0]);

	// Pre-wrap the string at spaces, otherwise DrawString would hard wrap in the middle of words
	const std::string wrapped = WordWrapString(_("How many gold pieces do you want to withdraw?"), 200);

	// The split gold dialog is roughly 4 lines high, but we need at least one line for the player to input an amount.
	// Using a clipping region 50 units high (approx 3 lines with a lineheight of 17) to ensure there is enough room left
	//  for the text entered by the player.
	DrawString(out, wrapped, { GetPanelPosition(UiPanels::Stash, { dialogX + 31, 75 }), { 200, 50 } }, UiFlags::ColorWhitegold | UiFlags::AlignCenter, 1, 17);

	std::string value = "";
	if (amount > 0) {
		value = StrCat(amount);
	}
	// Even a ten digit amount of gold only takes up about half a line. There's no need to wrap or clip text here so we
	// use the Point form of DrawString.
	DrawString(out, value, GetPanelPosition(UiPanels::Stash, { dialogX + 37, 128 }), UiFlags::ColorWhite | UiFlags::PentaCursor);
}

void CloseGoldWithdraw()
{
	if (!IsWithdrawGoldOpen)
		return;
	IsWithdrawGoldOpen = false;
	WithdrawGoldValue = 0;
	SDL_StopTextInput();
}

void GoldWithdrawNewText(string_view text)
{
	for (char vkey : text) {
		int digit = vkey - '0';
		if (digit >= 0 && digit <= 9) {
			int newGoldValue = WithdrawGoldValue * 10;
			newGoldValue += digit;
			if (newGoldValue <= InitialWithdrawGoldValue) {
				WithdrawGoldValue = newGoldValue;
			}
		}
	}
}

int GetPhysicalStashGoldTotal()
{
	int total = 0;
	for (const Item &item : Stash.stashList) {
		if (!item.isEmpty() && item._itype == ItemType::Gold) {
			total += item._ivalue;
		}
	}
	return total;
}

unsigned GetClosedRealmMaxAccessibleStashPage()
{
	return GetClosedRealmMaxAccessiblePage();
}

bool CanPlaceItemInClosedRealmStash(const Item &item)
{
	if (!IsItemAllowedInStash(item))
		return false;
	if (Stash.stashList.size() >= kMaxClosedRealmStashItems && item._itype != ItemType::Gold)
		return false;
	if (item._itype == ItemType::Gold) {
		if (item._ivalue <= 0 || item._ivalue > kMaxClosedRealmGoldPile)
			return false;
		if (GetPhysicalStashGoldTotal() + item._ivalue > kMaxClosedRealmStashGold)
			return false;
	}
	return true;
}

bool AutoPlaceItemInStash(Player &player, const Item &item, bool persistItem)
{
	if (!IsItemAllowedInStash(item))
		return false;

	if (gbIsClosedRealm) {
		Stash.SetPage(0);
	}

	if (item._itype == ItemType::Gold) {
		if (!gbIsClosedRealm) {
			if (Stash.gold > std::numeric_limits<int>::max() - item._ivalue)
				return false;
			if (persistItem) {
				Stash.gold += item._ivalue;
				Stash.dirty = true;
			}
			return true;
		}

		// Closed Realm: store gold strictly as physical IDI_GOLD stacks (<= 5,000g per slot, <= 300,000g total) on Page 0
		if (item._ivalue <= 0)
			return false;
		const int currentGold = GetPhysicalStashGoldTotal();
		if (currentGold + item._ivalue > kMaxClosedRealmStashGold)
			return false;

		int remaining = item._ivalue;
		for (auto slot : StashGridRange) {
			StashStruct::StashCell iv = Stash.GetItemIdAtPosition(slot);
			if (iv == StashStruct::EmptyCell)
				continue;
			const Item &existing = Stash.stashList[iv];
			if (existing._itype == ItemType::Gold && existing._ivalue < kMaxClosedRealmGoldPile) {
				remaining -= std::min(remaining, kMaxClosedRealmGoldPile - existing._ivalue);
				if (remaining <= 0)
					break;
			}
		}

		std::size_t projectedItems = Stash.stashList.size();
		if (remaining > 0) {
			for (auto slot : StashGridRange) {
				if (Stash.stashGrids[0][slot.x][slot.y] != 0)
					continue;
				if (projectedItems >= kMaxClosedRealmStashItems)
					break;
				projectedItems++;
				remaining -= std::min(remaining, kMaxClosedRealmGoldPile);
				if (remaining <= 0)
					break;
			}
		}

		if (remaining > 0)
			return false;

		if (persistItem) {
			int toDeposit = item._ivalue;
			for (auto slot : StashGridRange) {
				if (toDeposit <= 0)
					break;
				StashStruct::StashCell iv = Stash.GetItemIdAtPosition(slot);
				if (iv == StashStruct::EmptyCell)
					continue;
				Item &existing = Stash.stashList[iv];
				if (existing._itype == ItemType::Gold && existing._ivalue < kMaxClosedRealmGoldPile) {
					const int add = std::min(toDeposit, kMaxClosedRealmGoldPile - existing._ivalue);
					existing._ivalue += add;
					SetPlrHandGoldCurs(existing);
					toDeposit -= add;
				}
			}

			for (auto slot : StashGridRange) {
				if (toDeposit <= 0)
					break;
				if (Stash.stashGrids[0][slot.x][slot.y] != 0)
					continue;
				if (Stash.stashList.size() >= kMaxClosedRealmStashItems)
					break;
				const int pileAmount = std::min(toDeposit, kMaxClosedRealmGoldPile);
				Item goldItem = item;
				goldItem._ivalue = pileAmount;
				SetPlrHandGoldCurs(goldItem);
				goldItem.position = slot;
				Stash.stashList.push_back(goldItem);
				const auto stashIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
				AddItemToStashGrid(0, slot, stashIndex, Size { 1, 1 });
				toDeposit -= pileAmount;
			}

			Stash.dirty = true;
		}
		return true;
	}

	if (gbIsClosedRealm && Stash.stashList.size() >= kMaxClosedRealmStashItems)
		return false;

	Size itemSize = GetInventorySize(item);
	const unsigned maxPages = gbIsClosedRealm ? kMaxClosedRealmStashPages : CountStashPages;

	// Try to add the item to the current active page and if it's not possible move forward
	for (unsigned pageCounter = 0; pageCounter < maxPages; pageCounter++) {
		unsigned pageIndex = gbIsClosedRealm ? 0U : (Stash.GetPage() + pageCounter);
		// Wrap around if needed
		if (pageIndex >= maxPages)
			pageIndex -= maxPages;
		// Search all possible position in stash grid
		for (auto stashPosition : PointsInRectangle(Rectangle { { 0, 0 }, Size { 10 - (itemSize.width - 1), 10 - (itemSize.height - 1) } })) {
			// Check that all needed slots are free
			bool isSpaceFree = true;
			for (auto itemPoint : PointsInRectangle(Rectangle { stashPosition, itemSize })) {
				uint16_t iv = Stash.stashGrids[pageIndex][itemPoint.x][itemPoint.y];
				if (iv != 0) {
					isSpaceFree = false;
					break;
				}
			}
			if (!isSpaceFree)
				continue;
			if (persistItem) {
				Stash.stashList.push_back(item);
				uint16_t stashIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
				Stash.stashList[stashIndex].position = stashPosition + Displacement { 0, itemSize.height - 1 };
				AddItemToStashGrid(pageIndex, stashPosition, stashIndex, itemSize);
				Stash.dirty = true;
			}
			return true;
		}
	}

	return false;
}

} // namespace devilution
