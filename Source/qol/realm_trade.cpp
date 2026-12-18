/**
 * @file realm_trade.cpp
 * @brief Task A12: Closed Realm Server-Authoritative 2-Player Escrow Trade Window UI.
 */

#include "qol/realm_trade.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <SDL.h>
#include <fmt/format.h>

#include "control.h"
#include "cursor.h"
#include "effects.h"
#include "engine.h"
#include "engine/palette.h"
#include "engine/rectangle.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/render/reliquary_mist.h"
#include "engine/render/text_render.hpp"
#include "inv.h"
#include "items.h"
#include "levels/gendung.h"
#include "multi.h"
#include "net/realm_client.h"
#include "pack.h"
#include "panels/ui_panels.hpp"
#include "pfile.h"
#include "player.h"
#include "plrmsg.h"
#include "qol/stash.h"
#include "quests.h"
#include "utils/format_int.hpp"
#include "utils/str_cat.hpp"

namespace devilution {

bool IsRealmTradeOpen = false;

namespace {

constexpr int kTradeVisibleSlots = 4;
constexpr int kTradeSlotWidth = 70;
constexpr int kTradeSlotHeight = 92; // Merged vertically: fits full-size 1x3 & 2x3 (56x84) items with margin
constexpr int kTradeSlotGapX = 4;
constexpr int kTradeGridStartX = 14; // 4*70 + 3*4 = 292px centered in 320px left panel
constexpr int kPartnerGridStartY = 47;
constexpr int kSelfGridStartY = 182;
constexpr int kMaxGoldStackSize = 5000;
constexpr uint32_t kTradeSyncPollIntervalMs = 1000U;

constexpr Rectangle kCloseBtnRel { { 292, 6 }, { 20, 16 } };
constexpr Rectangle kGoldInputRectRel { { 100, 279 }, { 136, 18 } };
constexpr Rectangle kGoldSetBtnRel { { 242, 279 }, { 64, 18 } };
constexpr Rectangle kConfirmBtnRel { { 14, 319 }, { 188, 22 } };
constexpr Rectangle kCancelBtnRel { { 210, 319 }, { 96, 22 } };

struct RealmTradeSessionState {
	uint64_t tradeId = 0;
	uint64_t partnerCharId = 0;
	std::string partnerName;
	uint64_t offerHash = 0;
	bool selfConfirmed = false;
	bool partnerConfirmed = false;
	uint32_t offerLockUntilTick = 0;
	uint32_t lastPollTick = 0;

	std::vector<int> offeredInvIndices; // 0-based indices into MyPlayer->InvList (max 4)
	uint32_t offeredGold = 0;

	// Manual gold input state
	bool goldInputFocused = false;
	std::string goldInputText;

	std::array<Item, realm::MaxTradeOfferItems> partnerItems {};
	uint8_t partnerItemCount = 0;
	uint32_t partnerGold = 0;

	std::string statusText;
	UiFlags statusColor = UiFlags::ColorWhitegold;

	// Pending incoming request (when Trade Window is not yet open)
	uint64_t pendingGameId = 0;
	uint64_t pendingTradeId = 0;
	uint64_t pendingPartnerCharId = 0;
	std::string pendingPartnerName;

	// Hover tracking (-1 = none, 0..3 = partner slot, 4..7 = self slot)
	int hoveredSlot = -1;

	// Deduplication & late-receipt recovery so goldSent/items are never skipped or double-applied on settlement
	uint64_t lastFinalizedTradeId = 0;
	std::array<uint64_t, 16> finalizedTradeHistory {};
	size_t finalizedTradeHistoryWriteIdx = 0;
	uint64_t lastClosedTradeId = 0;
	std::string lastClosedPartnerName;
	std::vector<int> lastClosedOfferedInvIndices;
};

RealmTradeSessionState gTrade;

bool HasAppliedFinalizedTrade(uint64_t tradeId)
{
	if (tradeId == 0)
		return false;
	if (tradeId == gTrade.lastFinalizedTradeId)
		return true;
	for (uint64_t id : gTrade.finalizedTradeHistory) {
		if (id == tradeId)
			return true;
	}
	return false;
}

void RecordAppliedFinalizedTrade(uint64_t tradeId)
{
	if (tradeId == 0)
		return;
	gTrade.lastFinalizedTradeId = tradeId;
	for (uint64_t id : gTrade.finalizedTradeHistory) {
		if (id == tradeId)
			return;
	}
	gTrade.finalizedTradeHistory[gTrade.finalizedTradeHistoryWriteIdx] = tradeId;
	gTrade.finalizedTradeHistoryWriteIdx = (gTrade.finalizedTradeHistoryWriteIdx + 1U) % gTrade.finalizedTradeHistory.size();
}

std::string TrimString(string_view sv)
{
	size_t start = 0;
	while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])) != 0)
		++start;
	size_t end = sv.size();
	while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1])) != 0)
		--end;
	return std::string(sv.substr(start, end - start));
}

std::string SafeFixedCString(const char *buf, size_t maxLen)
{
	size_t len = 0;
	while (len < maxLen && buf[len] != '\0')
		++len;
	return std::string(buf, len);
}

bool IsTradePartnerOnCurrentFloor(uint64_t partnerCharId, string_view partnerName, bool *outPartnerFound)
{
	if (outPartnerFound != nullptr)
		*outPartnerFound = false;

	const int slot = GetRealmClient().GetPeerSlotByCharId(partnerCharId);
	if (slot >= 0 && static_cast<size_t>(slot) < Players.size() && Players[slot].plractive) {
		if (outPartnerFound != nullptr)
			*outPartnerFound = true;
		return Players[slot].plrlevel == currlevel;
	}

	if (!partnerName.empty()) {
		std::string lowerNeedle(partnerName);
		for (char &ch : lowerNeedle)
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

		for (size_t i = 0; i < Players.size(); ++i) {
			if (i == MyPlayerId || !Players[i].plractive)
				continue;
			std::string plrLower = Players[i]._pName;
			for (char &ch : plrLower)
				ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			if (plrLower == lowerNeedle) {
				if (outPartnerFound != nullptr)
					*outPartnerFound = true;
				return Players[i].plrlevel == currlevel;
			}
		}
	}

	return true;
}

Rectangle ToPanelRect(const Rectangle &rel)
{
	const Point panelPos = GetLeftPanel().position;
	return Rectangle { panelPos + Displacement { rel.position.x, rel.position.y }, rel.size };
}

Rectangle GetPartnerSlotRect(int slotIndex)
{
	const Point panelPos = GetLeftPanel().position;
	return Rectangle {
		panelPos + Displacement {
		    kTradeGridStartX + slotIndex * (kTradeSlotWidth + kTradeSlotGapX),
		    kPartnerGridStartY },
		Size { kTradeSlotWidth, kTradeSlotHeight }
	};
}

Rectangle GetSelfSlotRect(int slotIndex)
{
	const Point panelPos = GetLeftPanel().position;
	return Rectangle {
		panelPos + Displacement {
		    kTradeGridStartX + slotIndex * (kTradeSlotWidth + kTradeSlotGapX),
		    kSelfGridStartY },
		Size { kTradeSlotWidth, kTradeSlotHeight }
	};
}

void DrawBoxBorder(const Surface &out, const Rectangle &rect, uint8_t color)
{
	if (rect.size.width <= 1 || rect.size.height <= 1)
		return;
	DrawHorizontalLine(out, rect.position, rect.size.width, color);
	DrawHorizontalLine(out, rect.position + Displacement { 0, rect.size.height - 1 }, rect.size.width, color);
	DrawVerticalLine(out, rect.position, rect.size.height, color);
	DrawVerticalLine(out, rect.position + Displacement { rect.size.width - 1, 0 }, rect.size.height, color);
}

void DrawButton(const Surface &out, const Rectangle &rect, string_view label, UiFlags textColor, uint8_t borderColor, bool hovered, bool disabled)
{
	DrawHalfTransparentRectTo(out, rect.position.x, rect.position.y, rect.size.width, rect.size.height);
	ReliquaryMistMarkTransRect(out, rect.position.x, rect.position.y, rect.size.width, rect.size.height);
	if (hovered && !disabled) {
		DrawHalfTransparentRectTo(out, rect.position.x + 1, rect.position.y + 1, rect.size.width - 2, rect.size.height - 2);
		ReliquaryMistMarkTransRect(out, rect.position.x + 1, rect.position.y + 1, rect.size.width - 2, rect.size.height - 2);
	}
	DrawBoxBorder(out, rect, disabled ? static_cast<uint8_t>(PAL16_GRAY + 11) : borderColor);
	DrawString(out, label, rect, UiFlags::AlignCenter | UiFlags::VerticalCenter | textColor);
}

void StopGoldInputFocus()
{
	if (gTrade.goldInputFocused) {
		gTrade.goldInputFocused = false;
		SDL_StopTextInput();
	}
}

void ClearActiveTradeState()
{
	StopGoldInputFocus();
	gTrade.tradeId = 0;
	gTrade.partnerCharId = 0;
	gTrade.partnerName.clear();
	gTrade.offerHash = 0;
	gTrade.selfConfirmed = false;
	gTrade.partnerConfirmed = false;
	gTrade.offerLockUntilTick = 0;
	gTrade.lastPollTick = 0;
	gTrade.offeredInvIndices.clear();
	gTrade.offeredGold = 0;
	gTrade.goldInputText.clear();
	for (Item &item : gTrade.partnerItems)
		item.clear();
	gTrade.partnerItemCount = 0;
	gTrade.partnerGold = 0;
	gTrade.statusText.clear();
	gTrade.statusColor = UiFlags::ColorWhitegold;
	gTrade.hoveredSlot = -1;
	IsRealmTradeOpen = false;
}

void PruneInvalidOfferedIndices()
{
	if (MyPlayer == nullptr) {
		gTrade.offeredInvIndices.clear();
		return;
	}
	const int numInv = MyPlayer->_pNumInv;
	std::vector<int> cleaned;
	cleaned.reserve(gTrade.offeredInvIndices.size());
	for (int idx : gTrade.offeredInvIndices) {
		if (idx < 0 || idx >= numInv)
			continue;
		const Item &item = MyPlayer->InvList[idx];
		if (item.isEmpty() || item._itype == ItemType::Gold)
			continue;
		if (std::find(cleaned.begin(), cleaned.end(), idx) == cleaned.end())
			cleaned.push_back(idx);
	}
	if (cleaned.size() > static_cast<size_t>(kTradeVisibleSlots))
		cleaned.resize(static_cast<size_t>(kTradeVisibleSlots));
	gTrade.offeredInvIndices.swap(cleaned);
}

uint32_t GetOfferLockRemainingMs()
{
	const uint32_t now = SDL_GetTicks();
	if (gTrade.offerLockUntilTick == 0 || static_cast<int32_t>(gTrade.offerLockUntilTick - now) <= 0)
		return 0;
	return gTrade.offerLockUntilTick - now;
}

void StartOfferCooldownLock()
{
	gTrade.offerLockUntilTick = SDL_GetTicks() + static_cast<uint32_t>(realm::kClosedRealmTradeModifyCooldownMs);
}

void UnpackPartnerOfferItems(const realm::TradeUpdateNotifyPayload &notify)
{
	for (Item &item : gTrade.partnerItems)
		item.clear();

	const uint8_t count = std::min<uint8_t>(notify.partnerItemCount, static_cast<uint8_t>(realm::MaxTradeOfferItems));
	gTrade.partnerItemCount = count;

	if (MyPlayer == nullptr)
		return;

	for (uint8_t i = 0; i < count; ++i) {
		ItemPack pk {};
		static_assert(sizeof(ItemPack) == sizeof(realm::PkItemStruct), "ItemPack and PkItemStruct must match");
		std::memcpy(&pk, &notify.partnerItems[i], sizeof(ItemPack));
		Item unpacked {};
		UnPackItem(pk, *MyPlayer, unpacked, true);
		if (!unpacked.isEmpty()) {
			unpacked._iStatFlag = MyPlayer->CanUseItem(unpacked);
		}
		gTrade.partnerItems[i] = unpacked;
	}
}

void ApplyTradeUpdate(const realm::TradeUpdateNotifyPayload &notify, bool localModification)
{
	if (notify.tradeId != 0 && gTrade.tradeId != 0 && notify.tradeId != gTrade.tradeId)
		return;

	const bool hashChanged = (gTrade.offerHash != 0 && notify.offerHash != gTrade.offerHash);
	gTrade.offerHash = notify.offerHash;
	// Never let a stale in-flight OP_TRADE_UPDATE_NOTIFY (same offerHash, selfConfirmed=0)
	// unlock a submitted local confirmation and re-enable OP_TRADE_SET_OFFER_REQ chatter.
	if (!gTrade.selfConfirmed || hashChanged) {
		gTrade.selfConfirmed = (notify.selfConfirmed != 0);
	}
	gTrade.partnerConfirmed = (notify.partnerConfirmed != 0);
	gTrade.partnerGold = notify.partnerGold;
	gTrade.offeredGold = notify.selfGold;
	if (!gTrade.goldInputFocused) {
		gTrade.goldInputText = StrCat(gTrade.offeredGold);
	}
	UnpackPartnerOfferItems(notify);

	if (localModification || hashChanged) {
		StartOfferCooldownLock();
		if (hashChanged && !localModification) {
			gTrade.statusText = "Offer modified — verify before confirming!";
			gTrade.statusColor = UiFlags::ColorRed;
			PlaySFX(IS_TITLEMOV);
		} else {
			gTrade.statusText = "Offer updated — 1.5s safety lock active.";
			gTrade.statusColor = UiFlags::ColorWhitegold;
		}
	} else if (gTrade.selfConfirmed && !gTrade.partnerConfirmed) {
		gTrade.statusText = "Confirmed — waiting for partner...";
		gTrade.statusColor = UiFlags::ColorGold;
	} else if (gTrade.partnerConfirmed && !gTrade.selfConfirmed) {
		gTrade.statusText = "Partner is ready — click Confirm Trade!";
		gTrade.statusColor = UiFlags::ColorGold;
	} else if (gTrade.statusText.empty()) {
		gTrade.statusText = "Click Inventory items to add/remove (max 4).";
		gTrade.statusColor = UiFlags::ColorWhitegold;
	}
}

uint32_t DeductInventoryGoldOnly(Player &player, uint32_t goldToDeduct)
{
	int remaining = static_cast<int>(goldToDeduct);
	for (int i = player._pNumInv - 1; i >= 0 && remaining > 0; --i) {
		Item &item = player.InvList[i];
		if (item.isEmpty() || item._itype != ItemType::Gold)
			continue;
		if (item._ivalue <= remaining) {
			remaining -= item._ivalue;
			player.RemoveInvItem(i);
		} else {
			item._ivalue -= remaining;
			SetPlrHandGoldCurs(item);
			NetSyncInvItem(player, i);
			remaining = 0;
		}
	}
	return remaining > 0 ? static_cast<uint32_t>(remaining) : 0U;
}

void AddInventoryGoldStacks(Player &player, uint32_t goldToAdd)
{
	int remaining = static_cast<int>(goldToAdd);
	while (remaining > 0) {
		const int chunk = std::min(remaining, kMaxGoldStackSize);
		Item goldItem {};
		MakeGoldStack(goldItem, chunk);
		if (!GoldAutoPlace(player, goldItem)) {
			if (!AutoPlaceItemInInventory(player, goldItem, true)) {
				NetSendCmdPItem(true, CMD_SYNCPUTITEM, player.position.tile, goldItem);
			}
		}
		remaining -= chunk;
	}
}

void ApplyTradeFinalization(const realm::TradeFinalizeResponsePayload &resp)
{
	if (HasAppliedFinalizedTrade(resp.tradeId)) {
		ClearActiveTradeState();
		return;
	}
	if (MyPlayer == nullptr) {
		ClearActiveTradeState();
		return;
	}

	RecordAppliedFinalizedTrade(resp.tradeId);

	Player &player = *MyPlayer;
	const bool useClosedSnapshot = (!IsRealmTradeOpen || gTrade.tradeId == 0)
	    && resp.tradeId != 0
	    && resp.tradeId == gTrade.lastClosedTradeId;
	const std::string &partnerSrc = useClosedSnapshot ? gTrade.lastClosedPartnerName : gTrade.partnerName;
	const std::string completedPartner = partnerSrc.empty() ? "Partner" : partnerSrc;

	// 1. Remove offered InvList items in strictly descending index order so earlier indices stay valid.
	std::vector<int> descendingIndices;
	if (useClosedSnapshot) {
		for (int idx : gTrade.lastClosedOfferedInvIndices) {
			if (idx >= 0 && idx < player._pNumInv && !player.InvList[idx].isEmpty() && player.InvList[idx]._itype != ItemType::Gold) {
				if (std::find(descendingIndices.begin(), descendingIndices.end(), idx) == descendingIndices.end())
					descendingIndices.push_back(idx);
			}
		}
	} else {
		PruneInvalidOfferedIndices();
		descendingIndices = gTrade.offeredInvIndices;
	}
	std::sort(descendingIndices.begin(), descendingIndices.end(), std::greater<int>());
	for (int idx : descendingIndices) {
		if (idx >= 0 && idx < player._pNumInv) {
			player.RemoveInvItem(idx);
		}
	}

	// 2. Deduct sent gold strictly from hero inventory/cursor IDI_GOLD stacks (matching server characters.gold; never Stash).
	if (resp.goldSent > 0) {
		uint32_t remainingGoldToDeduct = DeductInventoryGoldOnly(player, resp.goldSent);
		if (remainingGoldToDeduct > 0 && !player.HoldItem.isEmpty() && player.HoldItem._itype == ItemType::Gold) {
			if (static_cast<uint32_t>(player.HoldItem._ivalue) <= remainingGoldToDeduct) {
				remainingGoldToDeduct -= static_cast<uint32_t>(player.HoldItem._ivalue);
				player.HoldItem.clear();
				NewCursor(CURSOR_HAND);
			} else {
				player.HoldItem._ivalue -= static_cast<int>(remainingGoldToDeduct);
				SetPlrHandGoldCurs(player.HoldItem);
				remainingGoldToDeduct = 0;
			}
		}
	}

	// 3. Spawn received gold as valid <= 5,000g IDI_GOLD stacks.
	if (resp.goldReceived > 0) {
		AddInventoryGoldStacks(player, resp.goldReceived);
	}

	// 4. Unpack and place received items into Inventory (with ground fallback if full).
	const uint8_t rxCount = std::min<uint8_t>(resp.receivedItemCount, static_cast<uint8_t>(realm::MaxTradeOfferItems));
	for (uint8_t i = 0; i < rxCount; ++i) {
		ItemPack pk {};
		std::memcpy(&pk, &resp.receivedItems[i], sizeof(ItemPack));
		Item item {};
		UnPackItem(pk, player, item, true);
		if (item.isEmpty())
			continue;
		item._iStatFlag = player.CanUseItem(item);
		if (!AutoPlaceItemInInventory(player, item, true)) {
			NetSendCmdPItem(true, CMD_SYNCPUTITEM, player.position.tile, item);
		}
	}

	// 5. Recompute authoritative inventory gold & stats.
	player._pGold = CalculateGold(player);
	if (gbIsClosedRealm && &player == MyPlayer) {
		GetRealmClient().SealLocalPlayerGuardStats();
	}
	CalcPlrInv(player, false);
	PlaySFX(IS_GOLD);

	// 6. Close Trade Window and notify player.
	ClearActiveTradeState();
	gTrade.lastClosedTradeId = 0;
	gTrade.lastClosedPartnerName.clear();
	gTrade.lastClosedOfferedInvIndices.clear();
	gTrade.pendingTradeId = 0;
	gTrade.pendingPartnerCharId = 0;
	gTrade.pendingPartnerName.clear();

	EventPlrMsg(fmt::format("Trade completed with {}!", completedPartner), UiFlags::ColorGold);

	// 7. Immediately persist updated character to Server-Vault (OP_HERO_SAVE_REQ).
	pfile_write_hero(false);
}

bool SyncLocalOfferToServer(bool pollOnly)
{
	if (!IsRealmTradeOpen || gTrade.tradeId == 0 || gTrade.tradeId == gTrade.lastFinalizedTradeId || MyPlayer == nullptr)
		return false;
	// Once local confirmation is locked (wait=1), never emit further OP_TRADE_SET_OFFER_REQ
	// updates (prevents status=36 rejection races right before ConfirmTrade settlement).
	if (gTrade.selfConfirmed)
		return false;

	PruneInvalidOfferedIndices();

	const uint32_t maxInvGold = static_cast<uint32_t>(std::max(0, CalculateGold(*MyPlayer)));
	if (gTrade.offeredGold > maxInvGold)
		gTrade.offeredGold = maxInvGold;

	std::vector<Item> items;
	std::vector<uint64_t> uids;
	items.reserve(gTrade.offeredInvIndices.size());
	uids.reserve(gTrade.offeredInvIndices.size());

	RealmClient &client = GetRealmClient();
	for (int idx : gTrade.offeredInvIndices) {
		const Item &item = MyPlayer->InvList[idx];
		items.push_back(item);
		uids.push_back(client.LookupOwnedItemUid(item));
	}

	realm::TradeUpdateNotifyPayload notify {};
	std::string err;
	gTrade.lastPollTick = SDL_GetTicks();
	if (!client.SetTradeOffer(gTrade.tradeId, gTrade.offeredGold, items, uids, pollOnly, notify, err)) {
		if (!pollOnly) {
			gTrade.statusText = err.empty() ? "Trade update failed." : err;
			gTrade.statusColor = UiFlags::ColorRed;
		}
		if (notify.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION)) {
			EventPlrMsg("Trade canceled — both players must remain in Tristram.", UiFlags::ColorRed);
			CloseRealmTrade(false);
			return false;
		}
		if (notify.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_TRADE_BUSY_OR_NONE)) {
			// Check if an async finalization arrived while polling before closing.
			client.PollAsyncPackets();
			RealmClient::TradeAsyncEvent ev {};
			while (client.PopTradeEvent(ev)) {
				if (ev.opcode == realm::RealmOpcode::OP_TRADE_FINALIZE_RESP
				    && ev.finalizeResp.statusCode == static_cast<uint16_t>(realm::RealmStatus::OK)
				    && ev.finalizeResp.waitingForPartner == 0) {
					ApplyTradeFinalization(ev.finalizeResp);
					return true;
				}
			}
			// Partner may have already settled and purged activeTrades; poll completedTradeReceipts by explicit tradeId.
			if (gTrade.tradeId != 0) {
				realm::TradeFinalizeResponsePayload finalizeResp {};
				std::string finalizeErr;
				if (client.ConfirmTrade(gTrade.tradeId, gTrade.offerHash, finalizeResp, finalizeErr)
				    && finalizeResp.statusCode == static_cast<uint16_t>(realm::RealmStatus::OK)
				    && finalizeResp.waitingForPartner == 0) {
					ApplyTradeFinalization(finalizeResp);
					return true;
				}
			}
			EventPlrMsg("Trade session ended.", UiFlags::ColorWhitegold);
			CloseRealmTrade(false);
		}
		return false;
	}

	ApplyTradeUpdate(notify, !pollOnly);
	return true;
}

void CommitGoldInputInternal(bool sendToServer)
{
	const bool wasFocused = gTrade.goldInputFocused;
	StopGoldInputFocus();
	if (!wasFocused || !IsRealmTradeOpen || gTrade.selfConfirmed || MyPlayer == nullptr)
		return;

	uint64_t parsed = 0;
	for (char c : gTrade.goldInputText) {
		if (c >= '0' && c <= '9') {
			parsed = parsed * 10ULL + static_cast<uint64_t>(c - '0');
			if (parsed > 2000000000ULL)
				parsed = 2000000000ULL;
		}
	}

	const uint32_t maxInvGold = static_cast<uint32_t>(std::max(0, CalculateGold(*MyPlayer)));
	const uint32_t clamped = static_cast<uint32_t>(std::min<uint64_t>(parsed, maxInvGold));
	const bool changed = (clamped != gTrade.offeredGold);
	gTrade.offeredGold = clamped;
	gTrade.goldInputText = StrCat(gTrade.offeredGold);

	if (sendToServer && changed) {
		PlaySFX(IS_GOLD);
		SyncLocalOfferToServer(/*pollOnly=*/false);
	}
}

// CLI-BLK-04: Side-effect-free exact 10x4 recipient inventory grid simulation matching
// ApplyTradeFinalization (remove own offered items -> deduct own offered gold ->
// place partner gold stacks -> place partner items in AutoPlaceItemInInventory order).
bool CanInventoryFitTradeSettlement(Player &player, std::string &outReason)
{
	outReason.clear();
	const uint64_t currentGold = static_cast<uint64_t>(std::max(0, CalculateGold(player)));
	if (gTrade.offeredGold > currentGold) {
		outReason = "Offered gold exceeds current inventory gold.";
		return false;
	}
	const uint64_t projectedGold = currentGold - static_cast<uint64_t>(gTrade.offeredGold) + static_cast<uint64_t>(gTrade.partnerGold);
	if (projectedGold > static_cast<uint64_t>(realm::MaxHeroInventoryGold)) {
		outReason = "Receiving gold would exceed the 200,000g inventory cap.";
		return false;
	}

	std::array<int8_t, InventoryGridCells> grid {};
	std::copy(std::begin(player.InvGrid), std::end(player.InvGrid), grid.begin());
	int numInv = player._pNumInv;

	// Track per-InvList gold values so we can simulate deducting offered gold and topping off existing stacks.
	std::array<int, InventoryGridCells> invGoldValues {};
	std::array<bool, InventoryGridCells> invIsGold {};
	std::array<bool, InventoryGridCells> invRemoved {};
	for (int i = 0; i < player._pNumInv && i < InventoryGridCells; ++i) {
		if (!player.InvList[i].isEmpty() && player.InvList[i]._itype == ItemType::Gold) {
			invIsGold[i] = true;
			invGoldValues[i] = player.InvList[i]._ivalue;
		}
	}

	auto clearSlotFromGrid = [&](int invIdx) {
		const int8_t tag = static_cast<int8_t>(invIdx + 1);
		for (int8_t &cell : grid) {
			if (cell == tag || cell == -tag)
				cell = 0;
		}
		if (!invRemoved[invIdx]) {
			invRemoved[invIdx] = true;
			if (numInv > 0)
				--numInv;
		}
	};

	// 1. Remove own offered non-gold items from simulated grid.
	for (int idx : gTrade.offeredInvIndices) {
		if (idx >= 0 && idx < player._pNumInv && idx < InventoryGridCells && !invIsGold[idx]) {
			clearSlotFromGrid(idx);
		}
	}

	// 2. Deduct own offered gold in exact DeductInventoryGoldOnly order (reverse InvList scan).
	int goldToDeduct = static_cast<int>(gTrade.offeredGold);
	for (int i = player._pNumInv - 1; i >= 0 && goldToDeduct > 0; --i) {
		if (i >= InventoryGridCells || invRemoved[i] || !invIsGold[i])
			continue;
		if (invGoldValues[i] <= goldToDeduct) {
			goldToDeduct -= invGoldValues[i];
			invGoldValues[i] = 0;
			clearSlotFromGrid(i);
		} else {
			invGoldValues[i] -= goldToDeduct;
			goldToDeduct = 0;
		}
	}

	// 3. Place partner offered gold in exact AddInventoryGoldStacks / AddGoldToInventory order.
	int goldToAdd = static_cast<int>(gTrade.partnerGold);
	for (int i = 0; i < player._pNumInv && i < InventoryGridCells && goldToAdd > 0; ++i) {
		if (invRemoved[i] || !invIsGold[i] || invGoldValues[i] >= kMaxGoldStackSize)
			continue;
		const int room = kMaxGoldStackSize - invGoldValues[i];
		const int add = std::min(goldToAdd, room);
		invGoldValues[i] += add;
		goldToAdd -= add;
	}

	auto tryPlaceGoldCell = [&](int slotIdx) {
		if (goldToAdd <= 0 || grid[slotIdx] != 0)
			return;
		if (numInv >= InventoryGridCells)
			return;
		const int pile = std::min(goldToAdd, kMaxGoldStackSize);
		grid[slotIdx] = 127;
		++numInv;
		goldToAdd -= pile;
	};
	for (int i = 39; i >= 30 && goldToAdd > 0; --i) {
		tryPlaceGoldCell(i);
	}
	for (int x = 9; x >= 0 && goldToAdd > 0; --x) {
		for (int y = 2; y >= 0 && goldToAdd > 0; --y) {
			tryPlaceGoldCell(10 * y + x);
		}
	}
	if (goldToAdd > 0) {
		outReason = "Not enough inventory space for partner's gold.";
		return false;
	}

	// 4. Place each partner offered item using exact AutoPlaceItemInInventory scan order.
	auto tryPlaceRect = [&](int slotIndex, Size itemSize) -> bool {
		if (numInv >= InventoryGridCells)
			return false;
		int yy = (slotIndex > 0) ? (10 * (slotIndex / 10)) : 0;
		for (int j = 0; j < itemSize.height; ++j) {
			if (yy >= InventoryGridCells)
				return false;
			int xx = (slotIndex > 0) ? (slotIndex % 10) : 0;
			for (int i = 0; i < itemSize.width; ++i) {
				if (xx >= 10 || grid[xx + yy] != 0)
					return false;
				++xx;
			}
			yy += 10;
		}
		yy = (slotIndex > 0) ? (10 * (slotIndex / 10)) : 0;
		for (int j = 0; j < itemSize.height; ++j) {
			int xx = (slotIndex > 0) ? (slotIndex % 10) : 0;
			for (int i = 0; i < itemSize.width; ++i) {
				grid[xx + yy] = 126;
				++xx;
			}
			yy += 10;
		}
		++numInv;
		return true;
	};

	auto tryAutoPlace = [&](Size itemSize) -> bool {
		if (itemSize.height == 1) {
			for (int i = 30; i <= 39; ++i) {
				if (tryPlaceRect(i, itemSize))
					return true;
			}
			for (int x = 9; x >= 0; --x) {
				for (int y = 2; y >= 0; --y) {
					if (tryPlaceRect(10 * y + x, itemSize))
						return true;
				}
			}
			return false;
		}
		if (itemSize.height == 2) {
			for (int x = 10 - itemSize.width; x >= 0; x -= itemSize.width) {
				for (int y = 0; y < 3; ++y) {
					if (tryPlaceRect(10 * y + x, itemSize))
						return true;
				}
			}
			if (itemSize.width == 2) {
				for (int x = 7; x >= 0; x -= 2) {
					for (int y = 0; y < 3; ++y) {
						if (tryPlaceRect(10 * y + x, itemSize))
							return true;
					}
				}
			}
			return false;
		}
		if (itemSize == Size { 1, 3 }) {
			for (int i = 0; i < 20; ++i) {
				if (tryPlaceRect(i, itemSize))
					return true;
			}
			return false;
		}
		if (itemSize == Size { 2, 3 }) {
			for (int i = 0; i < 9; ++i) {
				if (tryPlaceRect(i, itemSize))
					return true;
			}
			for (int i = 10; i < 19; ++i) {
				if (tryPlaceRect(i, itemSize))
					return true;
			}
			return false;
		}
		return false;
	};

	const uint8_t partnerCount = std::min<uint8_t>(gTrade.partnerItemCount, static_cast<uint8_t>(realm::MaxTradeOfferItems));
	for (uint8_t i = 0; i < partnerCount; ++i) {
		const Item &item = gTrade.partnerItems[i];
		if (item.isEmpty())
			continue;
		if (!tryAutoPlace(GetInventorySize(item))) {
			outReason = "Not enough inventory space to fit partner's offered items.";
			return false;
		}
	}

	return true;
}

void HandleConfirmClick()
{
	if (!IsRealmTradeOpen || gTrade.tradeId == 0 || MyPlayer == nullptr)
		return;
	CommitGoldInputInternal(/*sendToServer=*/true);
	if (gTrade.selfConfirmed)
		return;
	const uint32_t maxInvGold = static_cast<uint32_t>(std::max(0, CalculateGold(*MyPlayer)));
	if (gTrade.offeredGold > maxInvGold) {
		gTrade.offeredGold = maxInvGold;
		gTrade.goldInputText = StrCat(gTrade.offeredGold);
		SyncLocalOfferToServer(/*pollOnly=*/false);
		gTrade.statusText = "Gold offer exceeded inventory — adjusted & locked.";
		gTrade.statusColor = UiFlags::ColorRed;
		PlaySFX(IS_TITLEMOV);
		return;
	}
	if (GetOfferLockRemainingMs() > 0) {
		gTrade.statusText = "Wait for 1.5s safety lock before confirming.";
		gTrade.statusColor = UiFlags::ColorRed;
		return;
	}

	std::string spaceErr;
	if (!CanInventoryFitTradeSettlement(*MyPlayer, spaceErr)) {
		gTrade.statusText = spaceErr.empty() ? "Not enough inventory space for trade." : spaceErr;
		gTrade.statusColor = UiFlags::ColorRed;
		EventPlrMsg(gTrade.statusText, UiFlags::ColorRed);
		PlaySFX(IS_TITLEMOV);
		return;
	}

	realm::TradeFinalizeResponsePayload resp {};
	std::string err;
	const bool ok = GetRealmClient().ConfirmTrade(gTrade.tradeId, gTrade.offerHash, resp, err);
	if (!ok) {
		if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_TRADE_COOLDOWN_ACTIVE)) {
			gTrade.offerLockUntilTick = SDL_GetTicks() + 600U;
			gTrade.statusText = "Safety cooldown active — try again in a moment.";
			gTrade.statusColor = UiFlags::ColorRed;
		} else if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_TRADE_OFFER_CHANGED)) {
			gTrade.selfConfirmed = false;
			gTrade.statusText = "Offer changed — refreshing...";
			gTrade.statusColor = UiFlags::ColorRed;
			SyncLocalOfferToServer(/*pollOnly=*/true);
			StartOfferCooldownLock();
		} else if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION)) {
			EventPlrMsg("Trade canceled — both players must remain in Tristram.", UiFlags::ColorRed);
			CloseRealmTrade(false);
		} else if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_TRADE_BUSY_OR_NONE)) {
			RealmClient &client = GetRealmClient();
			client.PollAsyncPackets();
			RealmClient::TradeAsyncEvent ev {};
			while (client.PopTradeEvent(ev)) {
				if (ev.opcode == realm::RealmOpcode::OP_TRADE_FINALIZE_RESP
				    && ev.finalizeResp.statusCode == static_cast<uint16_t>(realm::RealmStatus::OK)
				    && ev.finalizeResp.waitingForPartner == 0) {
					ApplyTradeFinalization(ev.finalizeResp);
					return;
				}
			}
			EventPlrMsg("Trade session ended.", UiFlags::ColorWhitegold);
			CloseRealmTrade(false);
		} else if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_TRADE_INVENTORY_FULL)) {
			gTrade.selfConfirmed = false;
			gTrade.statusText = "Not enough inventory space to complete trade.";
			gTrade.statusColor = UiFlags::ColorRed;
			EventPlrMsg(gTrade.statusText, UiFlags::ColorRed);
		} else {
			gTrade.statusText = err.empty() ? "Confirm failed." : err;
			gTrade.statusColor = UiFlags::ColorRed;
		}
		PlaySFX(IS_TITLSLCT);
		return;
	}

	PlaySFX(IS_TITLSLCT);
	if (resp.waitingForPartner != 0) {
		StopGoldInputFocus();
		gTrade.selfConfirmed = true;
		gTrade.lastPollTick = SDL_GetTicks();
		gTrade.statusText = "Confirmed — waiting for partner...";
		gTrade.statusColor = UiFlags::ColorGold;
	} else {
		ApplyTradeFinalization(resp);
	}
}

bool OpenTradeSessionWithCharId(uint64_t targetCharId, const std::string &displayName, std::string &outFeedback)
{
	if (IsClosedRealmItemRpcLocked()) {
		outFeedback = "Finish your active item transaction before trading.";
		return false;
	}
	if (!gbIsClosedRealm) {
		outFeedback = "Trading is only available on Closed Realm.";
		return false;
	}
	if (currlevel != 0 || leveltype != DTYPE_TOWN) {
		outFeedback = "You must be in Tristram to trade.";
		return false;
	}
	if (MyPlayer == nullptr || !MyPlayer->HoldItem.isEmpty()) {
		outFeedback = "Place the item on your cursor down before trading.";
		return false;
	}

	RealmClient &client = GetRealmClient();
	if (!client.IsConnected()) {
		outFeedback = "Not connected to Closed Realm server.";
		return false;
	}
	if (targetCharId == 0 || targetCharId == client.GetActiveCharId()) {
		outFeedback = "Cannot trade with yourself or an unknown player.";
		return false;
	}
	bool partnerFound = false;
	if (!IsTradePartnerOnCurrentFloor(targetCharId, displayName, &partnerFound) && partnerFound) {
		outFeedback = "Both players must be in Tristram on the same floor to trade.";
		EventPlrMsg(outFeedback, UiFlags::ColorRed);
		return false;
	}

	realm::TradeRequestResponsePayload resp {};
	std::string err;
	if (!client.RequestTrade(targetCharId, resp, err)) {
		outFeedback = err.empty() ? "Trade request failed." : err;
		EventPlrMsg(outFeedback, UiFlags::ColorRed);
		return false;
	}
	if (resp.tradeId == 0) {
		outFeedback = "Server returned an invalid trade session ID.";
		EventPlrMsg(outFeedback, UiFlags::ColorRed);
		return false;
	}

	// Close conflicting left/right panels cleanly before opening Escrow Trade + Inventory.
	chrflag = false;
	QuestLogIsOpen = false;
	CloseGoldWithdraw();
	CloseStash();
	sbookflag = false;

	ClearActiveTradeState();
	gTrade.tradeId = resp.tradeId;
	gTrade.partnerCharId = resp.partnerCharId != 0 ? resp.partnerCharId : targetCharId;
	const std::string serverName = SafeFixedCString(resp.partnerName, sizeof(resp.partnerName));
	gTrade.partnerName = !serverName.empty() ? serverName : (!displayName.empty() ? displayName : client.GetPeerNameByCharId(gTrade.partnerCharId));
	if (gTrade.partnerName.empty())
		gTrade.partnerName = "Partner";

	// Clear matching pending invite
	if (gTrade.pendingPartnerCharId == gTrade.partnerCharId || gTrade.pendingTradeId == gTrade.tradeId) {
		gTrade.pendingTradeId = 0;
		gTrade.pendingPartnerCharId = 0;
		gTrade.pendingPartnerName.clear();
	}

	IsRealmTradeOpen = true;
	invflag = true;
	gTrade.goldInputText = "0";
	gTrade.statusText = "Click Inventory items to add/remove (max 4).";
	gTrade.statusColor = UiFlags::ColorWhitegold;
	PlaySFX(IS_TITLEMOV);

	// Immediately poll current trade state so any partner offer already staged is visible right away.
	SyncLocalOfferToServer(/*pollOnly=*/true);

	EventPlrMsg(fmt::format("Opened Trade with {}.", gTrade.partnerName), UiFlags::ColorGold);
	outFeedback.clear();
	return true;
}

void DrawTradeSlotItem(const Surface &out, const Rectangle &rect, const Item &item, bool hovered)
{
	if (item.isEmpty())
		return;

	uint8_t borderColor = static_cast<uint8_t>(PAL16_BEIGE + 8);
	if (item._iMagical == ITEM_QUALITY_MAGIC)
		borderColor = static_cast<uint8_t>(PAL16_BLUE + 5);
	else if (item._iMagical == ITEM_QUALITY_UNIQUE)
		borderColor = static_cast<uint8_t>(PAL16_YELLOW + 3);
	if (hovered)
		borderColor = static_cast<uint8_t>(PAL16_YELLOW + 1);

	DrawBoxBorder(out, rect, borderColor);

	// Full-size native inventory sprite (max 56x84) centered inside 70x92 vertical slot
	// across all resolutions (480p, 540p, 576p) using GetLeftPanel()-relative coordinates.
	const ClxSprite sprite = GetInvItemSprite(item._iCurs + CURSOR_FIRSTITEM);
	const int spriteW = static_cast<int>(sprite.width());
	const int spriteH = static_cast<int>(sprite.height());
	if (spriteW <= 0 || spriteH <= 0)
		return;

	const int topLeftX = rect.position.x + (rect.size.width - spriteW) / 2;
	const int topLeftY = rect.position.y + (rect.size.height - spriteH) / 2;
	const Point drawPos { topLeftX, topLeftY + spriteH - 1 };

	if (hovered) {
		const uint8_t outline = GetOutlineColor(item, true);
		ClxDrawOutline(out, outline, drawPos, sprite);
	}
	DrawItem(item, out, drawPos, sprite);
}

void ClearPendingTradeInvite()
{
	gTrade.pendingGameId = 0;
	gTrade.pendingTradeId = 0;
	gTrade.pendingPartnerCharId = 0;
	gTrade.pendingPartnerName.clear();
}

struct TradeInvitePopupLayout {
	Rectangle box;
	Rectangle acceptBtn;
	Rectangle declineBtn;
};

TradeInvitePopupLayout GetTradeInvitePopupLayout(int screenW)
{
	const int boxW = std::min(352, std::max(260, screenW - 24));
	const int boxH = 68;
	const int boxX = std::max(8, (screenW - boxW) / 2);
	const int boxY = 26;
	const int btnW = 128;
	const int btnH = 22;
	const int btnGap = 16;
	const int totalBtnW = btnW * 2 + btnGap;
	const int btnStartX = boxX + (boxW - totalBtnW) / 2;
	const int btnY = boxY + 37;

	TradeInvitePopupLayout lay {};
	lay.box = Rectangle { { boxX, boxY }, { boxW, boxH } };
	lay.acceptBtn = Rectangle { { btnStartX, btnY }, { btnW, btnH } };
	lay.declineBtn = Rectangle { { btnStartX + btnW + btnGap, btnY }, { btnW, btnH } };
	return lay;
}

void AcceptPendingTradeInvite()
{
	if (gTrade.pendingPartnerCharId == 0)
		return;
	const uint64_t targetCharId = gTrade.pendingPartnerCharId;
	const std::string partnerName = gTrade.pendingPartnerName;
	ClearPendingTradeInvite();
	PlaySFX(IS_TITLSLCT);

	std::string feedback;
	if (!OpenTradeSessionWithCharId(targetCharId, partnerName, feedback) && !feedback.empty()) {
		EventPlrMsg(feedback, UiFlags::ColorRed);
	}
}

void DeclinePendingTradeInvite(bool showLocalMessage)
{
	if (gTrade.pendingTradeId == 0 && gTrade.pendingPartnerCharId == 0)
		return;
	const uint64_t tradeId = gTrade.pendingTradeId;
	const std::string partnerName = gTrade.pendingPartnerName.empty() ? "Player" : gTrade.pendingPartnerName;
	ClearPendingTradeInvite();
	PlaySFX(IS_TITLSLCT);

	if (tradeId != 0 && gbIsClosedRealm && GetRealmClient().IsConnected()) {
		realm::TradeCancelResponsePayload resp {};
		std::string err;
		GetRealmClient().CancelTrade(tradeId, resp, err);
	}
	if (showLocalMessage) {
		EventPlrMsg(fmt::format("Declined trade request from {}.", partnerName), UiFlags::ColorWhitegold);
	}
}

} // namespace

bool TryInitiateRealmTradeByName(string_view name, std::string &outFeedback)
{
	if (!gbIsClosedRealm) {
		outFeedback = "Trading is only available on Closed Realm.";
		return false;
	}
	if (currlevel != 0 || leveltype != DTYPE_TOWN) {
		outFeedback = "You must be in Tristram to trade.";
		return false;
	}

	const std::string trimmed = TrimString(name);
	RealmClient &client = GetRealmClient();

	// Empty "/trade" accepts any pending incoming trade request
	if (trimmed.empty()) {
		if (gTrade.pendingPartnerCharId != 0) {
			return OpenTradeSessionWithCharId(gTrade.pendingPartnerCharId, gTrade.pendingPartnerName, outFeedback);
		}
		outFeedback = "Usage: /trade <HeroName> (or Shift-Click a player in Tristram)";
		return false;
	}

	std::string exactName;
	uint64_t targetCharId = client.GetPeerCharIdByName(trimmed, &exactName);

	// Fallback: match active game Players[] array by case-insensitive name and resolve slot -> charId
	if (targetCharId == 0) {
		std::string lowerNeedle = trimmed;
		for (char &ch : lowerNeedle)
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

		for (size_t i = 0; i < Players.size(); ++i) {
			if (i == MyPlayerId || !Players[i].plractive)
				continue;
			std::string plrLower = Players[i]._pName;
			for (char &ch : plrLower)
				ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			if (plrLower == lowerNeedle) {
				targetCharId = client.GetPeerCharIdBySlot(static_cast<uint8_t>(i));
				exactName = Players[i]._pName;
				break;
			}
		}
	}

	if (targetCharId == 0) {
		outFeedback = fmt::format("Player '{}' not found in this Closed Realm game.", trimmed);
		return false;
	}

	return OpenTradeSessionWithCharId(targetCharId, exactName.empty() ? trimmed : exactName, outFeedback);
}

bool TryInitiateRealmTradeBySlot(uint8_t slot)
{
	if (!gbIsClosedRealm || currlevel != 0 || leveltype != DTYPE_TOWN)
		return false;
	if (slot >= Players.size() || slot == MyPlayerId || !Players[slot].plractive)
		return false;
	if (Players[slot].plrlevel != currlevel) {
		EventPlrMsg("That player must be in Tristram on the same floor to trade.", UiFlags::ColorRed);
		return false;
	}

	RealmClient &client = GetRealmClient();
	const uint64_t targetCharId = client.GetPeerCharIdBySlot(slot);
	if (targetCharId == 0) {
		EventPlrMsg("Unable to resolve player for trade yet — try /trade <Name>.", UiFlags::ColorRed);
		return false;
	}

	std::string feedback;
	const bool ok = OpenTradeSessionWithCharId(targetCharId, Players[slot]._pName, feedback);
	if (!ok && !feedback.empty()) {
		EventPlrMsg(feedback, UiFlags::ColorRed);
	}
	return ok;
}

void CloseRealmTrade(bool sendCancelRpc)
{
	StopGoldInputFocus();
	const uint64_t closingTradeId = gTrade.tradeId;
	const uint64_t closingOfferHash = gTrade.offerHash;
	const bool wasSelfConfirmed = gTrade.selfConfirmed;
	if (closingTradeId != 0 && !HasAppliedFinalizedTrade(closingTradeId)) {
		gTrade.lastClosedTradeId = closingTradeId;
		gTrade.lastClosedPartnerName = gTrade.partnerName;
		gTrade.lastClosedOfferedInvIndices = gTrade.offeredInvIndices;
	}
	if (sendCancelRpc && closingTradeId != 0 && gbIsClosedRealm && GetRealmClient().IsConnected()) {
		RealmClient &client = GetRealmClient();
		realm::TradeCancelResponsePayload resp {};
		std::string err;
		const bool cancelOk = client.CancelTrade(closingTradeId, resp, err);
		// CLI-BLK-04: If we already confirmed and CancelTrade returns ERR_TRADE_BUSY_OR_NONE,
		// the trade may have already settled on the server — drain queued push receipts and
		// query ConfirmTrade by explicit tradeId before clearing gTrade.
		if (wasSelfConfirmed
		    && !cancelOk
		    && resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_TRADE_BUSY_OR_NONE)
		    && !HasAppliedFinalizedTrade(closingTradeId)) {
			client.PollAsyncPackets();
			RealmClient::TradeAsyncEvent ev {};
			while (client.PopTradeEvent(ev)) {
				if (ev.opcode == realm::RealmOpcode::OP_TRADE_FINALIZE_RESP
				    && ev.finalizeResp.statusCode == static_cast<uint16_t>(realm::RealmStatus::OK)
				    && ev.finalizeResp.waitingForPartner == 0
				    && (ev.finalizeResp.tradeId == 0 || ev.finalizeResp.tradeId == closingTradeId)) {
					ApplyTradeFinalization(ev.finalizeResp);
					return;
				}
			}
			if (!HasAppliedFinalizedTrade(closingTradeId)) {
				realm::TradeFinalizeResponsePayload finalizeResp {};
				std::string confirmErr;
				if (client.ConfirmTrade(closingTradeId, closingOfferHash, finalizeResp, confirmErr)
				    && finalizeResp.statusCode == static_cast<uint16_t>(realm::RealmStatus::OK)
				    && finalizeResp.waitingForPartner == 0) {
					ApplyTradeFinalization(finalizeResp);
					return;
				}
			}
		}
	}
	ClearActiveTradeState();
}

void TickRealmTrade()
{
	if (!gbIsClosedRealm) {
		if (IsRealmTradeOpen)
			ClearActiveTradeState();
		ClearPendingTradeInvite();
		return;
	}

	RealmClient &client = GetRealmClient();
	if (!client.IsConnected() || client.HasInGameDisconnectPending()) {
		if (IsRealmTradeOpen) {
			EventPlrMsg("Disconnected — trade canceled.", UiFlags::ColorRed);
			ClearActiveTradeState();
		}
		ClearPendingTradeInvite();
		return;
	}

	// Enforce same-floor / town-only trade rule for both local player and partner
	if (currlevel != 0 || leveltype != DTYPE_TOWN) {
		if (IsRealmTradeOpen) {
			EventPlrMsg("Left Tristram — trade canceled.", UiFlags::ColorWhitegold);
			CloseRealmTrade(true);
		}
		if (HasPendingRealmTradeInvite()) {
			DeclinePendingTradeInvite(/*showLocalMessage=*/false);
		}
		return;
	}
	if (IsRealmTradeOpen && gTrade.partnerCharId != 0) {
		bool partnerFound = false;
		if (!IsTradePartnerOnCurrentFloor(gTrade.partnerCharId, gTrade.partnerName, &partnerFound) && partnerFound) {
			const std::string partnerLabel = gTrade.partnerName.empty() ? "Trade partner" : gTrade.partnerName;
			EventPlrMsg(fmt::format("{} left Tristram — trade canceled.", partnerLabel), UiFlags::ColorWhitegold);
			CloseRealmTrade(true);
			return;
		}
	}
	if (HasPendingRealmTradeInvite() && gTrade.pendingPartnerCharId != 0) {
		bool pendingPartnerFound = false;
		if (!IsTradePartnerOnCurrentFloor(gTrade.pendingPartnerCharId, gTrade.pendingPartnerName, &pendingPartnerFound) && pendingPartnerFound) {
			DeclinePendingTradeInvite(/*showLocalMessage=*/false);
		}
	}

	// Non-blocking poll for any server-pushed trade notifications
	client.PollAsyncPackets();
	if (client.HasInGameDisconnectPending()) {
		if (IsRealmTradeOpen)
			ClearActiveTradeState();
		ClearPendingTradeInvite();
		return;
	}

	// Task A39: Unsolicited incoming trade invite (0x032B)
	realm::TradeIncomingNotifyPayload incoming {};
	while (client.ConsumePendingTradeIncoming(incoming)) {
		if (incoming.gameId != 0 && client.GetActiveGameId() != 0 && incoming.gameId != client.GetActiveGameId())
			continue;
		if (IsRealmTradeOpen)
			continue;
		gTrade.pendingGameId = incoming.gameId;
		gTrade.pendingTradeId = incoming.tradeId;
		gTrade.pendingPartnerCharId = incoming.initiatorCharId;
		const std::string initiatorName = SafeFixedCString(incoming.initiatorName, sizeof(incoming.initiatorName));
		gTrade.pendingPartnerName = !initiatorName.empty() ? initiatorName : client.GetPeerNameByCharId(incoming.initiatorCharId);
		if (gTrade.pendingPartnerName.empty())
			gTrade.pendingPartnerName = "A player";
		PlaySFX(IS_TITLSLCT);
	}

	// Task A39: Unsolicited partner cancel / decline / disconnect notification (0x032C)
	realm::TradeCancelNotifyPayload cancelNotify {};
	while (client.ConsumePendingTradeCancel(cancelNotify)) {
		if (cancelNotify.gameId != 0 && client.GetActiveGameId() != 0 && cancelNotify.gameId != client.GetActiveGameId())
			continue;
		std::string actorName = SafeFixedCString(cancelNotify.actorName, sizeof(cancelNotify.actorName));
		if (actorName.empty()) {
			if (!gTrade.partnerName.empty())
				actorName = gTrade.partnerName;
			else if (!gTrade.pendingPartnerName.empty())
				actorName = gTrade.pendingPartnerName;
			else
				actorName = "Trade partner";
		}

		std::string statusMsg;
		if (cancelNotify.reason == realm::TRADE_CANCEL_REASON_DECLINED) {
			statusMsg = fmt::format("{} declined your trade request.", actorName);
		} else if (cancelNotify.reason == realm::TRADE_CANCEL_REASON_DISCONNECTED) {
			statusMsg = fmt::format("{} left the game; trade cancelled.", actorName);
		} else {
			statusMsg = fmt::format("{} cancelled the trade.", actorName);
		}

		const bool matchesOpenTrade = IsRealmTradeOpen
		    && (cancelNotify.tradeId == 0 || gTrade.tradeId == 0 || cancelNotify.tradeId == gTrade.tradeId);
		const bool matchesPendingInvite = (gTrade.pendingTradeId != 0 || gTrade.pendingPartnerCharId != 0)
		    && (cancelNotify.tradeId == 0 || gTrade.pendingTradeId == 0 || cancelNotify.tradeId == gTrade.pendingTradeId);

		if (matchesOpenTrade) {
			CloseRealmTrade(false);
			PlaySFX(IS_TITLSLCT);
			EventPlrMsg(statusMsg, UiFlags::ColorWhitegold);
		} else if (matchesPendingInvite) {
			ClearPendingTradeInvite();
			EventPlrMsg(statusMsg, UiFlags::ColorWhitegold);
		}
	}

	RealmClient::TradeAsyncEvent ev {};
	while (client.PopTradeEvent(ev)) {
		switch (ev.opcode) {
		case realm::RealmOpcode::OP_TRADE_REQUEST_RESP: {
			if (ev.requestResp.statusCode != static_cast<uint16_t>(realm::RealmStatus::OK))
				break;
			const std::string partnerName = SafeFixedCString(ev.requestResp.partnerName, sizeof(ev.requestResp.partnerName));
			if (!IsRealmTradeOpen) {
				gTrade.pendingGameId = client.GetActiveGameId();
				gTrade.pendingTradeId = ev.requestResp.tradeId;
				gTrade.pendingPartnerCharId = ev.requestResp.partnerCharId;
				gTrade.pendingPartnerName = !partnerName.empty() ? partnerName : client.GetPeerNameByCharId(ev.requestResp.partnerCharId);
				if (gTrade.pendingPartnerName.empty())
					gTrade.pendingPartnerName = "A player";
				PlaySFX(IS_TITLSLCT);
			}
			break;
		}
		case realm::RealmOpcode::OP_TRADE_UPDATE_NOTIFY: {
			if (!IsRealmTradeOpen)
				break;
			if (ev.updateNotify.statusCode == static_cast<uint16_t>(realm::RealmStatus::OK)) {
				ApplyTradeUpdate(ev.updateNotify, /*localModification=*/false);
			}
			break;
		}
		case realm::RealmOpcode::OP_TRADE_FINALIZE_RESP: {
			if (!IsRealmTradeOpen) {
				if (ev.finalizeResp.statusCode == static_cast<uint16_t>(realm::RealmStatus::OK)
				    && ev.finalizeResp.waitingForPartner == 0
				    && ev.finalizeResp.tradeId != 0
				    && ev.finalizeResp.tradeId == gTrade.lastClosedTradeId
				    && !HasAppliedFinalizedTrade(ev.finalizeResp.tradeId)) {
					ApplyTradeFinalization(ev.finalizeResp);
				}
				break;
			}
			if (ev.finalizeResp.tradeId != 0 && gTrade.tradeId != 0 && ev.finalizeResp.tradeId != gTrade.tradeId)
				break;
			if (ev.finalizeResp.statusCode == static_cast<uint16_t>(realm::RealmStatus::OK)) {
				if (ev.finalizeResp.waitingForPartner != 0) {
					// Unsolicited/async 0x0325 with waitingForPartner=1 indicates the PARTNER confirmed first;
					// NEVER lock out selfConfirmed here or both players would deadlock waiting on each other!
					gTrade.partnerConfirmed = true;
					if (!gTrade.selfConfirmed) {
						gTrade.statusText = "Partner is ready — click Confirm Trade!";
						gTrade.statusColor = UiFlags::ColorGold;
						PlaySFX(IS_TITLEMOV);
					}
				} else {
					ApplyTradeFinalization(ev.finalizeResp);
				}
			} else {
				const auto st = static_cast<realm::RealmStatus>(ev.finalizeResp.statusCode);
				if (st == realm::RealmStatus::ERR_TRADE_INVENTORY_FULL) {
					gTrade.selfConfirmed = false;
					gTrade.statusText = "Not enough inventory space to complete trade.";
					gTrade.statusColor = UiFlags::ColorRed;
					EventPlrMsg(gTrade.statusText, UiFlags::ColorRed);
				} else {
					gTrade.statusText = realm::StatusToString(st);
					gTrade.statusColor = UiFlags::ColorRed;
				}
			}
			break;
		}
		case realm::RealmOpcode::OP_TRADE_CANCEL_RESP: {
			if (IsRealmTradeOpen
			    && (ev.cancelResp.tradeId == 0 || gTrade.tradeId == 0 || ev.cancelResp.tradeId == gTrade.tradeId)) {
				EventPlrMsg("Trade was canceled.", UiFlags::ColorWhitegold);
				CloseRealmTrade(false);
			} else if (gTrade.pendingTradeId != 0 && ev.cancelResp.tradeId == gTrade.pendingTradeId) {
				ClearPendingTradeInvite();
			}
			break;
		}
		default:
			break;
		}
	}

	// Periodic sync poll while Trade Window is open:
	// - While editing (!selfConfirmed), poll OP_TRADE_SET_OFFER_REQ (pollOnly=true) for partner changes.
	// - Once local confirmation is locked (selfConfirmed / wait=1), NEVER send OP_TRADE_SET_OFFER_REQ;
	//   poll ConfirmTrade by explicit tradeId instead so settled receipts arrive cleanly without status=36 chatter.
	if (IsRealmTradeOpen && gTrade.tradeId != 0 && gTrade.tradeId != gTrade.lastFinalizedTradeId) {
		const uint32_t now = SDL_GetTicks();
		if (now - gTrade.lastPollTick >= kTradeSyncPollIntervalMs) {
			if (!gTrade.selfConfirmed) {
				SyncLocalOfferToServer(/*pollOnly=*/true);
			} else if (GetOfferLockRemainingMs() == 0) {
				gTrade.lastPollTick = now;
				realm::TradeFinalizeResponsePayload resp {};
				std::string err;
				if (client.ConfirmTrade(gTrade.tradeId, gTrade.offerHash, resp, err)) {
					if (resp.waitingForPartner == 0) {
						ApplyTradeFinalization(resp);
					}
				} else if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_TRADE_OFFER_CHANGED)) {
					gTrade.selfConfirmed = false;
					SyncLocalOfferToServer(/*pollOnly=*/true);
					StartOfferCooldownLock();
				} else if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_TRADE_INVENTORY_FULL)) {
					gTrade.selfConfirmed = false;
					gTrade.statusText = "Not enough inventory space to complete trade.";
					gTrade.statusColor = UiFlags::ColorRed;
					EventPlrMsg(gTrade.statusText, UiFlags::ColorRed);
				} else if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION)) {
					EventPlrMsg("Trade canceled — both players must remain in Tristram.", UiFlags::ColorRed);
					CloseRealmTrade(false);
				} else if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_TRADE_BUSY_OR_NONE)) {
					client.PollAsyncPackets();
					RealmClient::TradeAsyncEvent settledEv {};
					bool settled = false;
					while (client.PopTradeEvent(settledEv)) {
						if (settledEv.opcode == realm::RealmOpcode::OP_TRADE_FINALIZE_RESP
						    && settledEv.finalizeResp.statusCode == static_cast<uint16_t>(realm::RealmStatus::OK)
						    && settledEv.finalizeResp.waitingForPartner == 0) {
							ApplyTradeFinalization(settledEv.finalizeResp);
							settled = true;
							break;
						}
					}
					if (!settled && IsRealmTradeOpen) {
						EventPlrMsg("Trade session ended.", UiFlags::ColorWhitegold);
						CloseRealmTrade(false);
					}
				}
			}
		}
	}
}

bool ToggleInventoryItemInRealmTrade(int invItemSlot)
{
	if (!IsRealmTradeOpen || MyPlayer == nullptr || IsClosedRealmItemRpcLocked())
		return false;

	if (gTrade.selfConfirmed) {
		gTrade.statusText = "Confirmed — Cancel trade to change your offer.";
		gTrade.statusColor = UiFlags::ColorGold;
		return true;
	}

	CommitGoldInputInternal(/*sendToServer=*/true);

	if (invItemSlot < INVITEM_INV_FIRST || invItemSlot > INVITEM_INV_LAST) {
		gTrade.statusText = "Only backpack items can be traded (unequip first).";
		gTrade.statusColor = UiFlags::ColorRed;
		return true;
	}

	const int invIdx = invItemSlot - INVITEM_INV_FIRST;
	if (invIdx < 0 || invIdx >= MyPlayer->_pNumInv)
		return true;

	const Item &item = MyPlayer->InvList[invIdx];
	if (item.isEmpty())
		return true;

	if (item._itype == ItemType::Gold) {
		gTrade.statusText = "Click the Gold box to type a gold amount.";
		gTrade.statusColor = UiFlags::ColorWhitegold;
		return true;
	}

	PruneInvalidOfferedIndices();

	auto it = std::find(gTrade.offeredInvIndices.begin(), gTrade.offeredInvIndices.end(), invIdx);
	if (it != gTrade.offeredInvIndices.end()) {
		gTrade.offeredInvIndices.erase(it);
		PlaySFX(ItemInvSnds[ItemCAnimTbl[item._iCurs]]);
	} else {
		if (gTrade.offeredInvIndices.size() >= static_cast<size_t>(kTradeVisibleSlots)) {
			gTrade.statusText = "Maximum 4 items per trade offer.";
			gTrade.statusColor = UiFlags::ColorRed;
			return true;
		}
		gTrade.offeredInvIndices.push_back(invIdx);
		PlaySFX(ItemInvSnds[ItemCAnimTbl[item._iCurs]]);
	}

	SyncLocalOfferToServer(/*pollOnly=*/false);
	return true;
}

bool IsInventoryItemOfferedInRealmTrade(int invListIdx)
{
	if (!IsRealmTradeOpen || invListIdx < 0)
		return false;
	return std::find(gTrade.offeredInvIndices.begin(), gTrade.offeredInvIndices.end(), invListIdx) != gTrade.offeredInvIndices.end();
}

bool IsRealmTradeGoldInputActive()
{
	return IsRealmTradeOpen && gTrade.goldInputFocused;
}

void HandleRealmTradeKeyPress(SDL_Keycode vkey)
{
	if (!IsRealmTradeGoldInputActive())
		return;
	if (gTrade.selfConfirmed) {
		StopGoldInputFocus();
		return;
	}

	if (vkey == SDLK_RETURN || vkey == SDLK_KP_ENTER) {
		CommitGoldInputInternal(/*sendToServer=*/true);
		return;
	}
	if (vkey == SDLK_ESCAPE) {
		// Restore previous value and unfocus without closing the whole Trade Window.
		StopGoldInputFocus();
		gTrade.goldInputText = StrCat(gTrade.offeredGold);
		return;
	}
	if (vkey == SDLK_BACKSPACE) {
		if (!gTrade.goldInputText.empty())
			gTrade.goldInputText.pop_back();
		return;
	}
}

void HandleRealmTradeTextInput(string_view text)
{
	if (!IsRealmTradeGoldInputActive() || MyPlayer == nullptr)
		return;
	if (gTrade.selfConfirmed) {
		StopGoldInputFocus();
		return;
	}

	const uint32_t maxInvGold = static_cast<uint32_t>(std::max(0, CalculateGold(*MyPlayer)));
	for (char c : text) {
		if (c < '0' || c > '9')
			continue;
		if (gTrade.goldInputText == "0")
			gTrade.goldInputText.clear();
		if (gTrade.goldInputText.size() >= 10)
			break;
		std::string candidate = gTrade.goldInputText + c;
		uint64_t val = 0;
		for (char d : candidate)
			val = val * 10ULL + static_cast<uint64_t>(d - '0');
		if (val > maxInvGold) {
			gTrade.goldInputText = StrCat(maxInvGold);
		} else {
			gTrade.goldInputText = std::move(candidate);
		}
	}
}

void CommitRealmTradeGoldInputIfActive()
{
	CommitGoldInputInternal(/*sendToServer=*/true);
}

bool CheckRealmTradeClick(Point mousePosition)
{
	if (!IsRealmTradeOpen || IsClosedRealmItemRpcLocked())
		return false;

	const Rectangle panel = GetLeftPanel();
	if (!panel.contains(mousePosition)) {
		CommitGoldInputInternal(/*sendToServer=*/true);
		return false;
	}

	// Click inside manual Gold input box -> focus for typing (disabled once confirmed)
	if (ToPanelRect(kGoldInputRectRel).contains(mousePosition)) {
		if (gTrade.selfConfirmed) {
			gTrade.statusText = "Confirmed — Cancel trade to change your offer.";
			gTrade.statusColor = UiFlags::ColorGold;
			return true;
		}
		if (!gTrade.goldInputFocused) {
			gTrade.goldInputFocused = true;
			gTrade.goldInputText = (gTrade.offeredGold == 0) ? "" : StrCat(gTrade.offeredGold);
			SDL_StartTextInput();
			PlaySFX(IS_TITLSLCT);
		}
		return true;
	}

	// Click "Set" button beside Gold input -> commit & sync
	if (ToPanelRect(kGoldSetBtnRel).contains(mousePosition)) {
		if (gTrade.selfConfirmed) {
			gTrade.statusText = "Confirmed — Cancel trade to change your offer.";
			gTrade.statusColor = UiFlags::ColorGold;
			return true;
		}
		if (gTrade.goldInputFocused) {
			CommitGoldInputInternal(/*sendToServer=*/true);
		} else {
			PlaySFX(IS_TITLSLCT);
		}
		return true;
	}

	// Any other click inside the Trade panel commits any pending gold edit first
	CommitGoldInputInternal(/*sendToServer=*/true);

	// Close [X] or Cancel button
	if (ToPanelRect(kCloseBtnRel).contains(mousePosition) || ToPanelRect(kCancelBtnRel).contains(mousePosition)) {
		PlaySFX(IS_TITLSLCT);
		EventPlrMsg("Trade canceled.", UiFlags::ColorWhitegold);
		CloseRealmTrade(true);
		return true;
	}

	// Confirm button
	if (ToPanelRect(kConfirmBtnRel).contains(mousePosition)) {
		HandleConfirmClick();
		return true;
	}

	// Clicking an occupied slot in Your Offer removes it (disabled once confirmed)
	PruneInvalidOfferedIndices();
	for (size_t i = 0; i < gTrade.offeredInvIndices.size() && i < static_cast<size_t>(kTradeVisibleSlots); ++i) {
		if (GetSelfSlotRect(static_cast<int>(i)).contains(mousePosition)) {
			if (gTrade.selfConfirmed) {
				gTrade.statusText = "Confirmed — Cancel trade to change your offer.";
				gTrade.statusColor = UiFlags::ColorGold;
				return true;
			}
			const int invIdx = gTrade.offeredInvIndices[i];
			if (MyPlayer != nullptr && invIdx >= 0 && invIdx < MyPlayer->_pNumInv) {
				PlaySFX(ItemInvSnds[ItemCAnimTbl[MyPlayer->InvList[invIdx]._iCurs]]);
			}
			gTrade.offeredInvIndices.erase(gTrade.offeredInvIndices.begin() + static_cast<ptrdiff_t>(i));
			SyncLocalOfferToServer(/*pollOnly=*/false);
			return true;
		}
	}

	return true;
}

void CheckRealmTradeHLight(Point mousePosition)
{
	gTrade.hoveredSlot = -1;
	if (!IsRealmTradeOpen || !GetLeftPanel().contains(mousePosition))
		return;

	// Partner offer slots (0..3)
	for (int i = 0; i < static_cast<int>(gTrade.partnerItemCount) && i < kTradeVisibleSlots; ++i) {
		if (GetPartnerSlotRect(i).contains(mousePosition)) {
			const Item &item = gTrade.partnerItems[i];
			if (!item.isEmpty()) {
				gTrade.hoveredSlot = i;
				InfoColor = item.getTextColor();
				InfoString = item.getName();
				if (item._iIdentified)
					PrintItemDetails(item);
				else
					PrintItemDur(item);
				return;
			}
		}
	}

	// Your offer slots (4..7)
	PruneInvalidOfferedIndices();
	if (MyPlayer != nullptr) {
		for (size_t i = 0; i < gTrade.offeredInvIndices.size() && i < static_cast<size_t>(kTradeVisibleSlots); ++i) {
			if (GetSelfSlotRect(static_cast<int>(i)).contains(mousePosition)) {
				const int invIdx = gTrade.offeredInvIndices[i];
				if (invIdx >= 0 && invIdx < MyPlayer->_pNumInv && !MyPlayer->InvList[invIdx].isEmpty()) {
					const Item &item = MyPlayer->InvList[invIdx];
					gTrade.hoveredSlot = kTradeVisibleSlots + static_cast<int>(i);
					InfoColor = item.getTextColor();
					InfoString = item.getName();
					if (item._iIdentified)
						PrintItemDetails(item);
					else
						PrintItemDur(item);
					return;
				}
			}
		}
	}

	// Helpful hover text on controls
	if (ToPanelRect(kGoldInputRectRel).contains(mousePosition)) {
		InfoColor = UiFlags::ColorWhitegold;
		InfoString = string_view("Click to type Gold amount");
	} else if (ToPanelRect(kGoldSetBtnRel).contains(mousePosition)) {
		InfoColor = UiFlags::ColorWhitegold;
		InfoString = string_view("Apply Gold Offer");
	} else if (ToPanelRect(kConfirmBtnRel).contains(mousePosition)) {
		InfoColor = UiFlags::ColorWhitegold;
		InfoString = string_view("Confirm Trade");
	} else if (ToPanelRect(kCancelBtnRel).contains(mousePosition) || ToPanelRect(kCloseBtnRel).contains(mousePosition)) {
		InfoColor = UiFlags::ColorWhitegold;
		InfoString = string_view("Cancel Trade");
	}
}

void DrawRealmTrade(const Surface &out)
{
	if (!IsRealmTradeOpen)
		return;

	const Rectangle panel = GetLeftPanel();
	const Point origin = panel.position;

	// Deep Gothic dark background (double-pass half-transparent shading)
	DrawHalfTransparentRectTo(out, origin.x, origin.y, panel.size.width, panel.size.height);
	ReliquaryMistMarkTransRect(out, origin.x, origin.y, panel.size.width, panel.size.height);
	DrawHalfTransparentRectTo(out, origin.x + 2, origin.y + 2, panel.size.width - 4, panel.size.height - 4);
	ReliquaryMistMarkTransRect(out, origin.x + 2, origin.y + 2, panel.size.width - 4, panel.size.height - 4);

	// Double bronze/gold Gothic frame
	DrawBoxBorder(out, panel, static_cast<uint8_t>(PAL16_BEIGE + 5));
	DrawBoxBorder(out, Rectangle { origin + Displacement { 2, 2 }, Size { panel.size.width - 4, panel.size.height - 4 } }, static_cast<uint8_t>(PAL16_BEIGE + 11));

	// Title bar
	DrawString(out, "Trade", { origin + Displacement { 12, 8 }, { 268, 16 } }, UiFlags::ColorWhitegold | UiFlags::VerticalCenter);
	const Rectangle closeRect = ToPanelRect(kCloseBtnRel);
	const bool closeHovered = closeRect.contains(MousePosition);
	DrawButton(out, closeRect, "X", closeHovered ? UiFlags::ColorRed : UiFlags::ColorWhitegold, static_cast<uint8_t>(PAL16_BEIGE + 6), closeHovered, false);

	DrawHorizontalLine(out, origin + Displacement { 6, 26 }, panel.size.width - 12, static_cast<uint8_t>(PAL16_BEIGE + 9));

	// TOP PANE — Partner's Offer (4 tall vertical slots: 70x92)
	const std::string partnerHeader = StrCat(gTrade.partnerName.empty() ? "Partner" : gTrade.partnerName, "'s Offer");
	DrawString(out, partnerHeader, { origin + Displacement { 14, 30 }, { 206, 14 } }, UiFlags::ColorWhitegold | UiFlags::VerticalCenter);
	DrawString(
	    out,
	    gTrade.partnerConfirmed ? "[READY]" : "[WAITING]",
	    { origin + Displacement { 222, 30 }, { 84, 14 } },
	    (gTrade.partnerConfirmed ? UiFlags::ColorGold : UiFlags::ColorWhite) | UiFlags::AlignRight | UiFlags::VerticalCenter);

	for (int i = 0; i < kTradeVisibleSlots; ++i) {
		const Rectangle slotRect = GetPartnerSlotRect(i);
		DrawHalfTransparentRectTo(out, slotRect.position.x, slotRect.position.y, slotRect.size.width, slotRect.size.height);
		ReliquaryMistMarkTransRect(out, slotRect.position.x, slotRect.position.y, slotRect.size.width, slotRect.size.height);
		DrawBoxBorder(out, slotRect, static_cast<uint8_t>(PAL16_BEIGE + 11));
		if (i < static_cast<int>(gTrade.partnerItemCount) && !gTrade.partnerItems[i].isEmpty()) {
			DrawTradeSlotItem(out, slotRect, gTrade.partnerItems[i], gTrade.hoveredSlot == i);
		}
	}

	DrawString(
	    out,
	    StrCat("Partner Gold: ", FormatInteger(static_cast<int>(gTrade.partnerGold))),
	    { origin + Displacement { 14, 143 }, { 292, 14 } },
	    UiFlags::ColorGold | UiFlags::VerticalCenter);

	DrawHorizontalLine(out, origin + Displacement { 6, 161 }, panel.size.width - 12, static_cast<uint8_t>(PAL16_BEIGE + 9));

	// BOTTOM PANE — Your Offer (4 tall vertical slots: 70x92)
	DrawString(out, "Your Offer", { origin + Displacement { 14, 165 }, { 200, 14 } }, UiFlags::ColorWhitegold | UiFlags::VerticalCenter);
	DrawString(
	    out,
	    gTrade.selfConfirmed ? "[READY]" : "[EDITING]",
	    { origin + Displacement { 222, 165 }, { 84, 14 } },
	    (gTrade.selfConfirmed ? UiFlags::ColorGold : UiFlags::ColorWhite) | UiFlags::AlignRight | UiFlags::VerticalCenter);

	PruneInvalidOfferedIndices();
	for (int i = 0; i < kTradeVisibleSlots; ++i) {
		const Rectangle slotRect = GetSelfSlotRect(i);
		DrawHalfTransparentRectTo(out, slotRect.position.x, slotRect.position.y, slotRect.size.width, slotRect.size.height);
		ReliquaryMistMarkTransRect(out, slotRect.position.x, slotRect.position.y, slotRect.size.width, slotRect.size.height);
		DrawBoxBorder(out, slotRect, static_cast<uint8_t>(PAL16_BEIGE + 11));
		if (MyPlayer != nullptr && static_cast<size_t>(i) < gTrade.offeredInvIndices.size()) {
			const int invIdx = gTrade.offeredInvIndices[i];
			if (invIdx >= 0 && invIdx < MyPlayer->_pNumInv && !MyPlayer->InvList[invIdx].isEmpty()) {
				DrawTradeSlotItem(out, slotRect, MyPlayer->InvList[invIdx], gTrade.hoveredSlot == (kTradeVisibleSlots + i));
			}
		}
	}

	// Your Gold — Manual Numeric Input Box + Set Button
	DrawString(
	    out,
	    "Your Gold:",
	    { origin + Displacement { 14, 280 }, { 82, 16 } },
	    UiFlags::ColorGold | UiFlags::VerticalCenter);

	const Rectangle goldBoxRect = ToPanelRect(kGoldInputRectRel);
	DrawHalfTransparentRectTo(out, goldBoxRect.position.x, goldBoxRect.position.y, goldBoxRect.size.width, goldBoxRect.size.height);
	ReliquaryMistMarkTransRect(out, goldBoxRect.position.x, goldBoxRect.position.y, goldBoxRect.size.width, goldBoxRect.size.height);
	DrawHalfTransparentRectTo(out, goldBoxRect.position.x + 1, goldBoxRect.position.y + 1, goldBoxRect.size.width - 2, goldBoxRect.size.height - 2);
	ReliquaryMistMarkTransRect(out, goldBoxRect.position.x + 1, goldBoxRect.position.y + 1, goldBoxRect.size.width - 2, goldBoxRect.size.height - 2);
	DrawBoxBorder(
	    out,
	    goldBoxRect,
	    gTrade.goldInputFocused ? static_cast<uint8_t>(PAL16_YELLOW + 2) : static_cast<uint8_t>(PAL16_BEIGE + 7));

	const std::string goldDisplay = gTrade.goldInputFocused
	    ? gTrade.goldInputText
	    : FormatInteger(static_cast<int>(gTrade.offeredGold));
	const Rectangle goldTextRect {
		goldBoxRect.position + Displacement { 6, 1 },
		Size { goldBoxRect.size.width - 12, goldBoxRect.size.height - 2 }
	};
	DrawString(
	    out,
	    goldDisplay,
	    goldTextRect,
	    (gTrade.goldInputFocused ? (UiFlags::ColorWhite | UiFlags::PentaCursor) : UiFlags::ColorGold) | UiFlags::VerticalCenter);

	const Rectangle setBtnRect = ToPanelRect(kGoldSetBtnRel);
	DrawButton(
	    out,
	    setBtnRect,
	    "Set",
	    UiFlags::ColorWhitegold,
	    static_cast<uint8_t>(PAL16_BEIGE + 6),
	    setBtnRect.contains(MousePosition),
	    false);

	// Status line
	if (!gTrade.statusText.empty()) {
		DrawString(
		    out,
		    gTrade.statusText,
		    { origin + Displacement { 10, 300 }, { 300, 14 } },
		    UiFlags::AlignCenter | UiFlags::VerticalCenter | gTrade.statusColor);
	}

	// Action Buttons: Confirm Trade (with visible 1.5s anti-swap lock) & Cancel
	const Rectangle confirmRect = ToPanelRect(kConfirmBtnRel);
	const Rectangle cancelRect = ToPanelRect(kCancelBtnRel);
	const uint32_t lockRemainingMs = GetOfferLockRemainingMs();
	const bool confirmLocked = (lockRemainingMs > 0);
	const bool confirmDisabled = confirmLocked || gTrade.selfConfirmed;

	std::string confirmLabel;
	UiFlags confirmTextColor = UiFlags::ColorGold;
	uint8_t confirmBorder = static_cast<uint8_t>(PAL16_YELLOW + 3);
	if (confirmLocked) {
		confirmLabel = fmt::format("Locked ({:.1f}s)...", static_cast<double>(lockRemainingMs) / 1000.0);
		confirmTextColor = UiFlags::ColorWhite;
		confirmBorder = static_cast<uint8_t>(PAL16_GRAY + 11);
	} else if (gTrade.selfConfirmed) {
		confirmLabel = "Confirmed...";
		confirmTextColor = UiFlags::ColorGold;
		confirmBorder = static_cast<uint8_t>(PAL16_BEIGE + 8);
	} else {
		confirmLabel = "Confirm Trade";
		confirmTextColor = UiFlags::ColorGold;
		confirmBorder = static_cast<uint8_t>(PAL16_YELLOW + 2);
	}

	DrawButton(
	    out,
	    confirmRect,
	    confirmLabel,
	    confirmTextColor,
	    confirmBorder,
	    confirmRect.contains(MousePosition),
	    confirmDisabled);

	const bool cancelHovered = cancelRect.contains(MousePosition);
	DrawButton(
	    out,
	    cancelRect,
	    "Cancel",
	    cancelHovered ? UiFlags::ColorRed : UiFlags::ColorWhitegold,
	    static_cast<uint8_t>(PAL16_RED + 5),
	    cancelHovered,
	    false);
}

bool HasPendingRealmTradeInvite()
{
	return gbIsClosedRealm && !IsRealmTradeOpen && gTrade.pendingPartnerCharId != 0;
}

void DrawRealmTradeInvitePopup(const Surface &out)
{
	if (!HasPendingRealmTradeInvite())
		return;

	const TradeInvitePopupLayout lay = GetTradeInvitePopupLayout(out.w());
	// Double half-transparent dark obsidian backdrop for crisp contrast over Tristram ground
	DrawHalfTransparentRectTo(out, lay.box.position.x, lay.box.position.y, lay.box.size.width, lay.box.size.height);
	ReliquaryMistMarkTransRect(out, lay.box.position.x, lay.box.position.y, lay.box.size.width, lay.box.size.height);
	DrawHalfTransparentRectTo(out, lay.box.position.x + 1, lay.box.position.y + 1, lay.box.size.width - 2, lay.box.size.height - 2);
	ReliquaryMistMarkTransRect(out, lay.box.position.x + 1, lay.box.position.y + 1, lay.box.size.width - 2, lay.box.size.height - 2);

	// Double Gothic bronze/gold border
	DrawBoxBorder(out, lay.box, static_cast<uint8_t>(PAL16_YELLOW + 2));
	const Rectangle innerBorder { lay.box.position + Displacement { 2, 2 }, { lay.box.size.width - 4, lay.box.size.height - 4 } };
	DrawBoxBorder(out, innerBorder, static_cast<uint8_t>(PAL16_BEIGE + 11));

	const std::string prompt = fmt::format("{} wants to trade with you", gTrade.pendingPartnerName);
	DrawString(
	    out,
	    prompt,
	    { lay.box.position + Displacement { 10, 10 }, { lay.box.size.width - 20, 20 } },
	    UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::ColorGold);

	const bool acceptHovered = lay.acceptBtn.contains(MousePosition);
	DrawButton(
	    out,
	    lay.acceptBtn,
	    "Accept [Y]",
	    acceptHovered ? UiFlags::ColorYellow : UiFlags::ColorGold,
	    static_cast<uint8_t>(PAL16_YELLOW + 2),
	    acceptHovered,
	    false);

	const bool declineHovered = lay.declineBtn.contains(MousePosition);
	DrawButton(
	    out,
	    lay.declineBtn,
	    "Decline [N]",
	    declineHovered ? UiFlags::ColorRed : UiFlags::ColorWhitegold,
	    static_cast<uint8_t>(PAL16_RED + 5),
	    declineHovered,
	    false);
}

bool CheckRealmTradeInviteClick(Point mousePosition)
{
	if (!HasPendingRealmTradeInvite())
		return false;

	const TradeInvitePopupLayout lay = GetTradeInvitePopupLayout(gnScreenWidth);
	if (lay.acceptBtn.contains(mousePosition)) {
		AcceptPendingTradeInvite();
		return true;
	}
	if (lay.declineBtn.contains(mousePosition)) {
		DeclinePendingTradeInvite(/*showLocalMessage=*/true);
		return true;
	}
	// Consume clicks inside the banner frame so they never fall through to world movement
	return lay.box.contains(mousePosition);
}

bool HandleRealmTradeInviteKeyPress(SDL_Keycode vkey)
{
	if (!HasPendingRealmTradeInvite())
		return false;

	if (vkey == SDLK_y || vkey == SDLK_RETURN || vkey == SDLK_KP_ENTER) {
		AcceptPendingTradeInvite();
		return true;
	}
	if (vkey == SDLK_n || vkey == SDLK_ESCAPE) {
		DeclinePendingTradeInvite(/*showLocalMessage=*/true);
		return true;
	}
	return false;
}

} // namespace devilution
