#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <random>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

#include "control.h"
#include "cursor.h"
#include "engine/random.hpp"
#include "inv.h"
#include "items.h"
#include "msg.h"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "player.h"
#include "qol/realm_trade.h"
#include "qol/smart_sort.h"
#include "qol/stash.h"

namespace devilution {

extern TBuffer lowPriorityBuffer;

namespace {

struct ItemSignature {
	_item_indexes idx;
	uint32_t seed;
	uint16_t createInfo;
	item_misc_id miscId;
	item_quality magical;
	int value;
	int durability;
	int charges;
	ItemType type;

	bool operator<(const ItemSignature &o) const
	{
		return std::tie(idx, seed, createInfo, miscId, magical, value, durability, charges, type)
		    < std::tie(o.idx, o.seed, o.createInfo, o.miscId, o.magical, o.value, o.durability, o.charges, o.type);
	}
	bool operator==(const ItemSignature &o) const
	{
		return std::tie(idx, seed, createInfo, miscId, magical, value, durability, charges, type)
		    == std::tie(o.idx, o.seed, o.createInfo, o.miscId, o.magical, o.value, o.durability, o.charges, o.type);
	}
};

ItemSignature SignatureOf(const Item &item)
{
	return ItemSignature {
		item.IDidx,
		item._iSeed,
		item._iCreateInfo,
		item._iMiscId,
		item._iMagical,
		item._ivalue,
		item._iDurability,
		item._iCharges,
		item._itype,
	};
}

// Known Diablo 1 / Hellfire base items covering all 5 canonical inventory footprints:
// 2x3 (Plate Mail, Long Staff), 2x2 (Buckler, Helm), 1x3 (Long Sword), 1x2 (Dagger, Short Bow), 1x1 (Ring, Amulet, Potion, Scroll, Gold)
Item MakeSizedItem(_item_indexes idx, uint32_t seed, int goldAmount = 0)
{
	Item item {};
	InitializeItem(item, idx);
	item._iSeed = seed;
	item._iCreateInfo = 0;
	if (idx == IDI_GOLD) {
		item._itype = ItemType::Gold;
		item._ivalue = goldAmount > 0 ? goldAmount : 500;
		SetPlrHandGoldCurs(item);
	}
	return item;
}

// Discovers actual AllItemsList entries matching each exact footprint (1x1, 1x2, 1x3, 2x2, 2x3)
// so tests never hardcode fragile cursor table assumptions.
struct FootprintCatalog {
	std::vector<_item_indexes> s1x1;
	std::vector<_item_indexes> s1x2;
	std::vector<_item_indexes> s1x3;
	std::vector<_item_indexes> s2x2;
	std::vector<_item_indexes> s2x3;

	FootprintCatalog()
	{
		for (int i = 0; i <= IDI_LAST; ++i) {
			const auto idx = static_cast<_item_indexes>(i);
			if (idx == IDI_NONE || idx == IDI_GOLD || idx == IDI_EAR || !IsItemAvailable(idx))
				continue;
			Item tmp {};
			InitializeItem(tmp, idx);
			if (tmp.isEmpty())
				continue;
			const Size sz = GetInventorySize(tmp);
			if (sz == Size { 1, 1 } && s1x1.size() < 12)
				s1x1.push_back(idx);
			else if (sz == Size { 1, 2 } && s1x2.size() < 12)
				s1x2.push_back(idx);
			else if (sz == Size { 1, 3 } && s1x3.size() < 12)
				s1x3.push_back(idx);
			else if (sz == Size { 2, 2 } && s2x2.size() < 12)
				s2x2.push_back(idx);
			else if (sz == Size { 2, 3 } && s2x3.size() < 12)
				s2x3.push_back(idx);
		}
	}
};

const FootprintCatalog &GetCatalog()
{
	static const FootprintCatalog catalog;
	return catalog;
}

bool TryPlaceInPlayerInvAt(Player &player, const Item &item, int x, int y)
{
	const Size sz = GetInventorySize(item);
	if (x < 0 || y < 0 || x + sz.width > 10 || y + sz.height > 4)
		return false;
	if (player._pNumInv >= InventoryGridCells)
		return false;
	for (int dy = 0; dy < sz.height; ++dy) {
		for (int dx = 0; dx < sz.width; ++dx) {
			if (player.InvGrid[(y + dy) * 10 + (x + dx)] != 0)
				return false;
		}
	}
	const int invIdx = player._pNumInv;
	player.InvList[invIdx] = item;
	player._pNumInv++;
	const int8_t gridId = static_cast<int8_t>(invIdx + 1);
	for (int dy = 0; dy < sz.height; ++dy) {
		for (int dx = 0; dx < sz.width; ++dx) {
			player.InvGrid[(y + dy) * 10 + (x + dx)] = (dx == 0 && dy == sz.height - 1) ? gridId : static_cast<int8_t>(-gridId);
		}
	}
	return true;
}

bool TryPlaceInStashPageAt(unsigned page, const Item &item, int x, int y)
{
	const Size sz = GetInventorySize(item);
	if (x < 0 || y < 0 || x + sz.width > 10 || y + sz.height > 10)
		return false;
	auto &grid = Stash.stashGrids[page];
	for (int dy = 0; dy < sz.height; ++dy) {
		for (int dx = 0; dx < sz.width; ++dx) {
			if (grid[x + dx][y + dy] != 0)
				return false;
		}
	}
	Item copy = item;
	copy.position = Point { x, y + sz.height - 1 };
	Stash.stashList.push_back(copy);
	const uint16_t cellVal = static_cast<uint16_t>(Stash.stashList.size());
	for (int dy = 0; dy < sz.height; ++dy) {
		for (int dx = 0; dx < sz.width; ++dx) {
			grid[x + dx][y + dy] = cellVal;
		}
	}
	return true;
}

std::array<uint8_t, 40> ExtractPlayerInvMask(const Player &player)
{
	std::array<uint8_t, 40> mask {};
	for (int i = 0; i < 40; ++i)
		mask[static_cast<size_t>(i)] = (player.InvGrid[i] != 0) ? 1 : 0;
	return mask;
}

std::array<uint8_t, 100> ExtractStashPageMask(unsigned page)
{
	std::array<uint8_t, 100> mask {};
	const auto it = Stash.stashGrids.find(page);
	if (it == Stash.stashGrids.end())
		return mask;
	for (int y = 0; y < 10; ++y) {
		for (int x = 0; x < 10; ++x) {
			mask[static_cast<size_t>(y * 10 + x)] = (it->second[x][y] != 0) ? 1 : 0;
		}
	}
	return mask;
}

void VerifyPlayerInvGridInvariants(const Player &player)
{
	const int n = player._pNumInv;
	ASSERT_GE(n, 0);
	ASSERT_LE(n, InventoryGridCells);

	std::array<int, InventoryGridCells> positiveAnchorCount {};
	std::array<int, InventoryGridCells> cellCount {};
	std::array<int, InventoryGridCells> anchorX {};
	std::array<int, InventoryGridCells> anchorY {};

	for (int y = 0; y < 4; ++y) {
		for (int x = 0; x < 10; ++x) {
			const int8_t val = player.InvGrid[y * 10 + x];
			if (val == 0)
				continue;
			const int absId = val > 0 ? val : -val;
			ASSERT_GE(absId, 1);
			ASSERT_LE(absId, n);
			const int idx = absId - 1;
			++cellCount[static_cast<size_t>(idx)];
			if (val > 0) {
				++positiveAnchorCount[static_cast<size_t>(idx)];
				anchorX[static_cast<size_t>(idx)] = x;
				anchorY[static_cast<size_t>(idx)] = y;
			}
		}
	}

	for (int i = 0; i < n; ++i) {
		ASSERT_FALSE(player.InvList[i].isEmpty());
		const Size sz = GetInventorySize(player.InvList[i]);
		ASSERT_EQ(positiveAnchorCount[static_cast<size_t>(i)], 1);
		ASSERT_EQ(cellCount[static_cast<size_t>(i)], sz.width * sz.height);
		const int topY = anchorY[static_cast<size_t>(i)] - (sz.height - 1);
		const int leftX = anchorX[static_cast<size_t>(i)];
		ASSERT_GE(leftX, 0);
		ASSERT_GE(topY, 0);
		ASSERT_LE(leftX + sz.width, 10);
		ASSERT_LE(topY + sz.height, 4);
		const int8_t id = static_cast<int8_t>(i + 1);
		for (int dy = 0; dy < sz.height; ++dy) {
			for (int dx = 0; dx < sz.width; ++dx) {
				const int8_t expected = (dx == 0 && dy == sz.height - 1) ? id : static_cast<int8_t>(-id);
				ASSERT_EQ(player.InvGrid[(topY + dy) * 10 + (leftX + dx)], expected);
			}
		}
	}
}

void VerifyStashPageInvariants(unsigned page)
{
	const auto it = Stash.stashGrids.find(page);
	ASSERT_NE(it, Stash.stashGrids.end());
	const auto &grid = it->second;

	std::map<uint16_t, int> cellCounts;
	std::map<uint16_t, std::tuple<int, int, int, int>> bounds;
	for (int y = 0; y < 10; ++y) {
		for (int x = 0; x < 10; ++x) {
			const uint16_t val = grid[x][y];
			if (val == 0)
				continue;
			const uint16_t idx = static_cast<uint16_t>(val - 1);
			ASSERT_LT(idx, Stash.stashList.size());
			ASSERT_FALSE(Stash.stashList[idx].isEmpty());
			++cellCounts[idx];
			auto bit = bounds.find(idx);
			if (bit == bounds.end()) {
				bounds[idx] = { x, y, x, y };
			} else {
				auto &[minX, minY, maxX, maxY] = bit->second;
				minX = std::min(minX, x);
				minY = std::min(minY, y);
				maxX = std::max(maxX, x);
				maxY = std::max(maxY, y);
			}
		}
	}

	for (const auto &[idx, count] : cellCounts) {
		const Item &item = Stash.stashList[idx];
		const Size sz = GetInventorySize(item);
		ASSERT_EQ(count, sz.width * sz.height);
		const auto [minX, minY, maxX, maxY] = bounds[idx];
		ASSERT_EQ(maxX - minX + 1, sz.width);
		ASSERT_EQ(maxY - minY + 1, sz.height);
		ASSERT_EQ(item.position, (Point { minX, maxY }));
	}
}

class SmartSortTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		Players.clear();
		Players.resize(1);
		MyPlayer = &Players[0];
		InspectPlayer = MyPlayer;
		MyPlayer->_pmode = PM_STAND;
		MyPlayer->_pHPBase = 100 << 6;
		MyPlayer->_pMaxHPBase = 100 << 6;
		MyPlayer->_pHitPoints = 100 << 6;
		MyPlayer->_pMaxHP = 100 << 6;
		MyPlayer->HoldItem.clear();
		ClearPlayerInventory(*MyPlayer);

		Stash = StashStruct {};
		Stash.SetPage(0);
		Stash.gold = 0;
		Stash.dirty = false;

		gbIsMultiplayer = false;
		gbIsClosedRealm = false;
		IsRealmTradeOpen = false;
		dropGoldFlag = false;
		IsWithdrawGoldOpen = false;
		SetHoldItemFromStash(false);
	}

	void TearDown() override
	{
		gbIsMultiplayer = false;
		gbIsClosedRealm = false;
		IsRealmTradeOpen = false;
		dropGoldFlag = false;
		IsWithdrawGoldOpen = false;
		SetHoldItemFromStash(false);
	}

	static void ClearPlayerInventory(Player &p)
	{
		for (int i = 0; i < InventoryGridCells; ++i) {
			p.InvList[i].clear();
			p.InvGrid[i] = 0;
		}
		p._pNumInv = 0;
		p._pGold = 0;
	}

	static Item RandomDiabloItem(std::mt19937 &rng, uint32_t &nextSeed)
	{
		const auto &cat = GetCatalog();
		const int roll = static_cast<int>(rng() % 100);
		if (roll < 12) {
			return MakeSizedItem(IDI_GOLD, nextSeed++, static_cast<int>(100 + (rng() % 4900)));
		}
		if (roll < 28 && !cat.s2x3.empty()) {
			return MakeSizedItem(cat.s2x3[rng() % cat.s2x3.size()], nextSeed++);
		}
		if (roll < 44 && !cat.s2x2.empty()) {
			return MakeSizedItem(cat.s2x2[rng() % cat.s2x2.size()], nextSeed++);
		}
		if (roll < 58 && !cat.s1x3.empty()) {
			return MakeSizedItem(cat.s1x3[rng() % cat.s1x3.size()], nextSeed++);
		}
		if (roll < 74 && !cat.s1x2.empty()) {
			return MakeSizedItem(cat.s1x2[rng() % cat.s1x2.size()], nextSeed++);
		}
		return MakeSizedItem(cat.s1x1[rng() % cat.s1x1.size()], nextSeed++);
	}
};

TEST_F(SmartSortTest, CatalogCoversAllCanonicalDiabloFootprints)
{
	const auto &cat = GetCatalog();
	EXPECT_FALSE(cat.s1x1.empty());
	EXPECT_FALSE(cat.s1x2.empty());
	EXPECT_FALSE(cat.s1x3.empty());
	EXPECT_FALSE(cat.s2x2.empty());
	EXPECT_FALSE(cat.s2x3.empty());
}

TEST_F(SmartSortTest, LosslessMultisetInventory500Randomized)
{
	std::mt19937 rng(0xD1AB1050U);
	uint32_t nextSeed = 1000U;

	SetRndSeed(0x12345678);
	const uint32_t initialRngState = GetLCGEngineState();

	for (int iter = 0; iter < 500; ++iter) {
		ClearPlayerInventory(*MyPlayer);
		const int targetAttempts = 6 + static_cast<int>(rng() % 28);
		for (int a = 0; a < targetAttempts; ++a) {
			Item it = RandomDiabloItem(rng, nextSeed);
			const int startX = static_cast<int>(rng() % 10);
			const int startY = static_cast<int>(rng() % 4);
			bool placed = false;
			for (int dy = 0; dy < 4 && !placed; ++dy) {
				for (int dx = 0; dx < 10 && !placed; ++dx) {
					placed = TryPlaceInPlayerInvAt(*MyPlayer, it, (startX + dx) % 10, (startY + dy) % 4);
				}
			}
		}
		MyPlayer->_pGold = CalculateGold(*MyPlayer);

		std::vector<ItemSignature> beforeSigs;
		for (int i = 0; i < MyPlayer->_pNumInv; ++i)
			beforeSigs.push_back(SignatureOf(MyPlayer->InvList[i]));
		std::sort(beforeSigs.begin(), beforeSigs.end());
		const int goldBefore = MyPlayer->_pGold;

		ASSERT_TRUE(SortPlayerInventory(*MyPlayer, false)) << "iter=" << iter;
		VerifyPlayerInvGridInvariants(*MyPlayer);

		std::vector<ItemSignature> afterSigs;
		for (int i = 0; i < MyPlayer->_pNumInv; ++i)
			afterSigs.push_back(SignatureOf(MyPlayer->InvList[i]));
		std::sort(afterSigs.begin(), afterSigs.end());

		ASSERT_EQ(afterSigs, beforeSigs) << "Multiset mismatch at iter=" << iter;
		ASSERT_EQ(MyPlayer->_pGold, goldBefore) << "Gold mismatch at iter=" << iter;
		ASSERT_EQ(CalculateGold(*MyPlayer), goldBefore);
	}

	// Engine invariant: deterministic GenerateRnd LCG state must NEVER be perturbed!
	EXPECT_EQ(GetLCGEngineState(), initialRngState);
}

TEST_F(SmartSortTest, LosslessMultisetStash200RandomizedAndMultiPageIsolation)
{
	std::mt19937 rng(0x57A54200U);
	uint32_t nextSeed = 50000U;

	for (int iter = 0; iter < 200; ++iter) {
		Stash = StashStruct {};
		Stash.SetPage(0);

		// Populate untouched sibling pages 1 and 2 first.
		for (unsigned otherPage : { 1U, 2U }) {
			for (int k = 0; k < 5; ++k) {
				Item it = RandomDiabloItem(rng, nextSeed);
				for (int y = 0; y < 10; ++y) {
					bool placed = false;
					for (int x = 0; x < 10; ++x) {
						if (TryPlaceInStashPageAt(otherPage, it, x, y)) {
							placed = true;
							break;
						}
					}
					if (placed)
						break;
				}
			}
		}

		// Snapshot sibling pages 1 and 2 completely.
		const auto page1GridBefore = Stash.stashGrids[1];
		const auto page2GridBefore = Stash.stashGrids[2];
		std::map<std::pair<int, int>, std::pair<ItemSignature, Point>> page1Before;
		std::map<std::pair<int, int>, std::pair<ItemSignature, Point>> page2Before;
		for (int y = 0; y < 10; ++y) {
			for (int x = 0; x < 10; ++x) {
				if (page1GridBefore[x][y] != 0) {
					const Item &it = Stash.stashList[page1GridBefore[x][y] - 1];
					page1Before[{ x, y }] = { SignatureOf(it), it.position };
				}
				if (page2GridBefore[x][y] != 0) {
					const Item &it = Stash.stashList[page2GridBefore[x][y] - 1];
					page2Before[{ x, y }] = { SignatureOf(it), it.position };
				}
			}
		}

		// Populate fragmented page 0.
		const int targetAttempts = 12 + static_cast<int>(rng() % 55);
		for (int a = 0; a < targetAttempts; ++a) {
			Item it = RandomDiabloItem(rng, nextSeed);
			const int startX = static_cast<int>(rng() % 10);
			const int startY = static_cast<int>(rng() % 10);
			bool placed = false;
			for (int dy = 0; dy < 10 && !placed; ++dy) {
				for (int dx = 0; dx < 10 && !placed; ++dx) {
					placed = TryPlaceInStashPageAt(0, it, (startX + dx) % 10, (startY + dy) % 10);
				}
			}
		}

		std::vector<ItemSignature> page0Before;
		std::vector<uint16_t> seenIds;
		for (int y = 0; y < 10; ++y) {
			for (int x = 0; x < 10; ++x) {
				const uint16_t v = Stash.stashGrids[0][x][y];
				if (v == 0)
					continue;
				const uint16_t idx = static_cast<uint16_t>(v - 1);
				if (std::find(seenIds.begin(), seenIds.end(), idx) == seenIds.end()) {
					seenIds.push_back(idx);
					page0Before.push_back(SignatureOf(Stash.stashList[idx]));
				}
			}
		}
		std::sort(page0Before.begin(), page0Before.end());

		ASSERT_TRUE(SortStashPage(0, false)) << "iter=" << iter;
		VerifyStashPageInvariants(0);
		VerifyStashPageInvariants(1);
		VerifyStashPageInvariants(2);

		std::vector<ItemSignature> page0After;
		seenIds.clear();
		for (int y = 0; y < 10; ++y) {
			for (int x = 0; x < 10; ++x) {
				const uint16_t v = Stash.stashGrids[0][x][y];
				if (v == 0)
					continue;
				const uint16_t idx = static_cast<uint16_t>(v - 1);
				if (std::find(seenIds.begin(), seenIds.end(), idx) == seenIds.end()) {
					seenIds.push_back(idx);
					page0After.push_back(SignatureOf(Stash.stashList[idx]));
				}
			}
		}
		std::sort(page0After.begin(), page0After.end());
		ASSERT_EQ(page0After, page0Before) << "Stash page 0 multiset mismatch at iter=" << iter;

		// Sibling pages 1 and 2 must be bit-for-bit identical.
		ASSERT_EQ(Stash.stashGrids[1], page1GridBefore);
		ASSERT_EQ(Stash.stashGrids[2], page2GridBefore);
		for (int y = 0; y < 10; ++y) {
			for (int x = 0; x < 10; ++x) {
				if (Stash.stashGrids[1][x][y] != 0) {
					const Item &it = Stash.stashList[Stash.stashGrids[1][x][y] - 1];
					ASSERT_EQ(page1Before.at({ x, y }), std::make_pair(SignatureOf(it), it.position));
				}
				if (Stash.stashGrids[2][x][y] != 0) {
					const Item &it = Stash.stashList[Stash.stashGrids[2][x][y] - 1];
					ASSERT_EQ(page2Before.at({ x, y }), std::make_pair(SignatureOf(it), it.position));
				}
			}
		}
	}
}

TEST_F(SmartSortTest, SpaceMaximizationUnlocks2x3SlotsInFragmentedInventoryAndStash)
{
	const auto &cat = GetCatalog();
	uint32_t seed = 900U;

	// Build a deliberately fragmented 10x4 inventory: 16 cells occupied (24 free!),
	// yet ZERO 2x3 slots available before sort because items sit in rows 1..2 across every column pair!
	ClearPlayerInventory(*MyPlayer);
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x2[0], seed++), 0, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x2[0], seed++), 3, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x2[0], seed++), 5, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x2[0], seed++), 8, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 2, 2));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 4, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 7, 2));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 9, 1));

	const Item bigArmor = MakeSizedItem(cat.s2x3[0], seed++);
	const auto maskBefore = ExtractPlayerInvMask(*MyPlayer);
	const auto metricsBefore = EvaluateGridFreeSpace(10, 4, maskBefore.data());
	EXPECT_EQ(metricsBefore.free2x3Slots, 0);
	EXPECT_FALSE(AutoPlaceItemInInventory(*MyPlayer, bigArmor, false));

	ASSERT_TRUE(SortPlayerInventory(*MyPlayer, false));
	VerifyPlayerInvGridInvariants(*MyPlayer);

	const auto maskAfter = ExtractPlayerInvMask(*MyPlayer);
	const auto metricsAfter = EvaluateGridFreeSpace(10, 4, maskAfter.data());
	// 16 occupied cells packed cleanly into 4 columns -> 6 full empty columns -> 3 non-overlapping 2x3 slots!
	EXPECT_EQ(metricsAfter.free2x3Slots, 3);
	EXPECT_EQ(metricsAfter.fullEmptyColumns, 6);
	EXPECT_EQ(metricsAfter.largestEmptyRectArea, 24);
	EXPECT_TRUE(AutoPlaceItemInInventory(*MyPlayer, bigArmor, false));

	// Fragmented 10x10 stash page: 16 scattered 1x1 items at checker positions blocking every 2x3 box.
	Stash = StashStruct {};
	Stash.SetPage(0);
	for (int y = 2; y < 10; y += 3) {
		for (int x = 1; x < 10; x += 2) {
			ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(cat.s1x1[0], seed++), x, y));
		}
	}
	const auto stashBefore = EvaluateGridFreeSpace(10, 10, ExtractStashPageMask(0).data());
	EXPECT_EQ(stashBefore.free2x3Slots, 0);

	ASSERT_TRUE(SortStashPage(0, false));
	VerifyStashPageInvariants(0);
	const auto stashAfter = EvaluateGridFreeSpace(10, 10, ExtractStashPageMask(0).data());
	EXPECT_GE(stashAfter.free2x3Slots, 12);
	EXPECT_GE(stashAfter.largestEmptyRectArea, 80);
}

TEST_F(SmartSortTest, StripPackingEfficiency2Plus2And3Plus1ExactHeight)
{
	const auto &cat = GetCatalog();
	uint32_t seed = 3000U;

	// Case A: 4x (2x2) items -> MUST stack 2+2 = 4 across 4 columns (leaving 6 full empty columns & 3 free 2x3 slots).
	ClearPlayerInventory(*MyPlayer);
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x2[0], seed++), 0, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x2[0], seed++), 2, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x2[0], seed++), 5, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x2[0], seed++), 8, 1));
	ASSERT_TRUE(SortPlayerInventory(*MyPlayer, false));
	const auto mA = EvaluateGridFreeSpace(10, 4, ExtractPlayerInvMask(*MyPlayer).data());
	EXPECT_EQ(mA.fullEmptyColumns, 6);
	EXPECT_EQ(mA.free2x3Slots, 3);
	EXPECT_EQ(mA.isolated1x1Holes, 0);

	// Case B: 3x (2x3) + 6x (1x1) = 24 cells -> MUST tuck 1x1 under 2x3 (3+1 = 4) across 6 columns (4 full empty columns, 2 free 2x3 slots!).
	ClearPlayerInventory(*MyPlayer);
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x3[0], seed++), 0, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x3[0], seed++), 3, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x3[0], seed++), 6, 0));
	for (int i = 0; i < 6; ++i) {
		const int x = (i < 4) ? 8 : 9;
		const int y = i % 4;
		ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), x, y));
	}
	ASSERT_TRUE(SortPlayerInventory(*MyPlayer, false));
	const auto mB = EvaluateGridFreeSpace(10, 4, ExtractPlayerInvMask(*MyPlayer).data());
	EXPECT_EQ(mB.fullEmptyColumns, 4);
	EXPECT_EQ(mB.free2x3Slots, 2);
	EXPECT_EQ(mB.largestEmptyRectArea, 16);
	EXPECT_EQ(mB.isolated1x1Holes, 0);

	// Case C: 2x (1x3) + 2x (1x1) + 2x (1x2) = 12 cells -> 3 exact full columns (7 empty columns, 3 free 2x3 slots!).
	ClearPlayerInventory(*MyPlayer);
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x3[0], seed++), 0, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x3[0], seed++), 2, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x2[0], seed++), 4, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x2[0], seed++), 6, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 8, 2));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 9, 1));
	ASSERT_TRUE(SortPlayerInventory(*MyPlayer, false));
	const auto mC = EvaluateGridFreeSpace(10, 4, ExtractPlayerInvMask(*MyPlayer).data());
	EXPECT_EQ(mC.fullEmptyColumns, 7);
	EXPECT_EQ(mC.free2x3Slots, 3);
	EXPECT_EQ(mC.largestEmptyRectArea, 28);
}

TEST_F(SmartSortTest, StatisticalBenchmarkVsNaiveFirstFit)
{
	std::mt19937 rng(0xBEEFCAFEU);
	constexpr std::array<std::pair<uint8_t, uint8_t>, 5> kFootprints = { {
	    { 2, 3 },
	    { 2, 2 },
	    { 1, 3 },
	    { 1, 2 },
	    { 1, 1 },
	} };

	auto runBench = [&](const char *label, int w, int h, int trials, int minFillPct, int maxFillPct) {
		int bothSolved = 0;
		int smartOnlySolved = 0;
		int naiveOnlySolved = 0;
		int64_t smart2x3Sum = 0;
		int64_t naive2x3Sum = 0;
		int64_t smartRectSum = 0;
		int64_t naiveRectSum = 0;
		int64_t smartColsSum = 0;
		int64_t naiveColsSum = 0;
		int smartStrictlyBetterCount = 0;

		for (int t = 0; t < trials; ++t) {
			const int targetArea = (w * h * (minFillPct + static_cast<int>(rng() % static_cast<unsigned>(maxFillPct - minFillPct + 1)))) / 100;
			std::vector<PackItemInput> inputs;
			int area = 0;
			uint32_t key = 1U;
			while (area < targetArea && inputs.size() < static_cast<size_t>(kMaxSortItems)) {
				const auto [iw, ih] = kFootprints[rng() % kFootprints.size()];
				if (area + iw * ih > targetArea)
					break;
				inputs.push_back(PackItemInput {
				    static_cast<uint16_t>(inputs.size()),
				    iw,
				    ih,
				    static_cast<uint8_t>(rng() % 6),
				    static_cast<uint16_t>(rng() % 50),
				    key++,
				});
				area += iw * ih;
			}
			// Shuffle to simulate realistic unsorted drop order.
			std::shuffle(inputs.begin(), inputs.end(), rng);
			for (size_t i = 0; i < inputs.size(); ++i)
				inputs[i].sourceIndex = static_cast<uint16_t>(i);

			const PackResult naive = SolveNaiveFirstFit(w, h, inputs.data(), inputs.size());
			const PackResult smart = SolveSmartPacking(w, h, inputs.data(), inputs.size());

			if (smart.success && naive.success) {
				++bothSolved;
				smart2x3Sum += smart.metrics.free2x3Slots;
				naive2x3Sum += naive.metrics.free2x3Slots;
				smartRectSum += smart.metrics.largestEmptyRectArea;
				naiveRectSum += naive.metrics.largestEmptyRectArea;
				smartColsSum += smart.metrics.fullEmptyColumns;
				naiveColsSum += naive.metrics.fullEmptyColumns;
				if (smart.metrics.compositeScore > naive.metrics.compositeScore)
					++smartStrictlyBetterCount;
			} else if (smart.success && !naive.success) {
				++smartOnlySolved;
			} else if (!smart.success && naive.success) {
				++naiveOnlySolved;
			}
		}

		std::printf(
		    "[BENCH %s %dx%d] trials=%d both=%d smart_only=%d naive_only=%d | "
		    "free2x3: smart=%lld naive=%lld | largestRect: smart=%lld naive=%lld | "
		    "emptyCols: smart=%lld naive=%lld | smart_better=%d/%d\n",
		    label, w, h, trials, bothSolved, smartOnlySolved, naiveOnlySolved,
		    static_cast<long long>(smart2x3Sum), static_cast<long long>(naive2x3Sum),
		    static_cast<long long>(smartRectSum), static_cast<long long>(naiveRectSum),
		    static_cast<long long>(smartColsSum), static_cast<long long>(naiveColsSum),
		    smartStrictlyBetterCount, bothSolved);

		EXPECT_EQ(naiveOnlySolved, 0);
		EXPECT_GT(smart2x3Sum, naive2x3Sum);
		EXPECT_GT(smartRectSum, naiveRectSum);
		EXPECT_GE(smartColsSum, naiveColsSum);
	};

	runBench("INVENTORY", 10, 4, 300, 40, 85);
	runBench("STASH", 10, 10, 150, 45, 88);
}

TEST_F(SmartSortTest, IdempotenceAndOrderIndependence)
{
	std::mt19937 rng(0x1D301D30U);
	uint32_t nextSeed = 7000U;

	for (int iter = 0; iter < 50; ++iter) {
		ClearPlayerInventory(*MyPlayer);
		for (int a = 0; a < 18; ++a) {
			Item it = RandomDiabloItem(rng, nextSeed);
			for (int y = 0; y < 4; ++y) {
				bool placed = false;
				for (int x = 0; x < 10; ++x) {
					if (TryPlaceInPlayerInvAt(*MyPlayer, it, x, y)) {
						placed = true;
						break;
					}
				}
				if (placed)
					break;
			}
		}
		MyPlayer->_pGold = CalculateGold(*MyPlayer);

		ASSERT_TRUE(SortPlayerInventory(*MyPlayer, true));
		std::array<int8_t, InventoryGridCells> gridAfterFirst {};
		std::array<ItemSignature, InventoryGridCells> sigsAfterFirst {};
		const int numAfterFirst = MyPlayer->_pNumInv;
		for (int i = 0; i < InventoryGridCells; ++i)
			gridAfterFirst[static_cast<size_t>(i)] = MyPlayer->InvGrid[i];
		for (int i = 0; i < numAfterFirst; ++i)
			sigsAfterFirst[static_cast<size_t>(i)] = SignatureOf(MyPlayer->InvList[i]);

		// Second sort must be bit-identical.
		ASSERT_TRUE(SortPlayerInventory(*MyPlayer, true));
		ASSERT_EQ(MyPlayer->_pNumInv, numAfterFirst);
		for (int i = 0; i < InventoryGridCells; ++i)
			ASSERT_EQ(MyPlayer->InvGrid[i], gridAfterFirst[static_cast<size_t>(i)]);
		for (int i = 0; i < numAfterFirst; ++i)
			ASSERT_EQ(SignatureOf(MyPlayer->InvList[i]), sigsAfterFirst[static_cast<size_t>(i)]);
	}

	// Stash idempotence across 30 randomized pages.
	for (int iter = 0; iter < 30; ++iter) {
		Stash = StashStruct {};
		Stash.SetPage(0);
		for (int a = 0; a < 35; ++a) {
			Item it = RandomDiabloItem(rng, nextSeed);
			for (int y = 0; y < 10; ++y) {
				bool placed = false;
				for (int x = 0; x < 10; ++x) {
					if (TryPlaceInStashPageAt(0, it, x, y)) {
						placed = true;
						break;
					}
				}
				if (placed)
					break;
			}
		}
		ASSERT_TRUE(SortStashPage(0, true));
		const auto grid1 = Stash.stashGrids[0];
		const auto listSize1 = Stash.stashList.size();
		std::vector<Point> pos1;
		for (const auto &it : Stash.stashList)
			pos1.push_back(it.position);

		ASSERT_TRUE(SortStashPage(0, true));
		ASSERT_EQ(Stash.stashGrids[0], grid1);
		ASSERT_EQ(Stash.stashList.size(), listSize1);
		for (size_t i = 0; i < listSize1; ++i)
			ASSERT_EQ(Stash.stashList[i].position, pos1[i]);
	}

	// Order independence on SolveSmartPacking with distinct tieKeys.
	std::vector<PackItemInput> baseItems = {
		{ 0, 2, 3, 0, 10, 1001 },
		{ 1, 2, 2, 0, 12, 1002 },
		{ 2, 2, 2, 0, 14, 1003 },
		{ 3, 1, 3, 0, 20, 1004 },
		{ 4, 1, 2, 2, 30, 1005 },
		{ 5, 1, 1, 4, 40, 1006 },
		{ 6, 1, 1, 4, 41, 1007 },
		{ 7, 1, 1, 5, 50, 1008 },
	};
	const PackResult ref = SolveSmartPacking(10, 4, baseItems.data(), baseItems.size());
	ASSERT_TRUE(ref.success);
	std::map<uint32_t, std::pair<uint8_t, uint8_t>> refPos;
	for (uint16_t i = 0; i < ref.count; ++i) {
		refPos[baseItems[ref.placements[i].sourceIndex].tieKey] = { ref.placements[i].x, ref.placements[i].y };
	}

	std::vector<PackItemInput> permuted = baseItems;
	std::shuffle(permuted.begin(), permuted.end(), rng);
	for (size_t i = 0; i < permuted.size(); ++i)
		permuted[i].sourceIndex = static_cast<uint16_t>(i);
	const PackResult permRes = SolveSmartPacking(10, 4, permuted.data(), permuted.size());
	ASSERT_TRUE(permRes.success);
	for (uint16_t i = 0; i < permRes.count; ++i) {
		const uint32_t tk = permuted[permRes.placements[i].sourceIndex].tieKey;
		EXPECT_EQ(refPos.at(tk), std::make_pair(permRes.placements[i].x, permRes.placements[i].y));
	}
}

TEST_F(SmartSortTest, GoldConsolidationBitForBitConservation)
{
	uint32_t seed = 12000U;
	MaxGold = GOLD_MAX_LIMIT;

	// Inventory: 5 partial gold piles summing to 9001 -> must compact to 2 piles (5000 + 4001), freeing 3 slots!
	ClearPlayerInventory(*MyPlayer);
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(IDI_GOLD, seed++, 1234), 0, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(IDI_GOLD, seed++, 2766), 2, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(IDI_GOLD, seed++, 4500), 5, 2));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(IDI_GOLD, seed++, 500), 7, 3));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(IDI_GOLD, seed++, 1), 9, 0));
	MyPlayer->_pGold = CalculateGold(*MyPlayer);
	ASSERT_EQ(MyPlayer->_pGold, 9001);

	ASSERT_TRUE(SortPlayerInventory(*MyPlayer, true));
	VerifyPlayerInvGridInvariants(*MyPlayer);
	EXPECT_EQ(MyPlayer->_pNumInv, 2);
	EXPECT_EQ(MyPlayer->_pGold, 9001);
	EXPECT_EQ(CalculateGold(*MyPlayer), 9001);
	int sum = 0;
	for (int i = 0; i < MyPlayer->_pNumInv; ++i) {
		EXPECT_EQ(MyPlayer->InvList[i]._itype, ItemType::Gold);
		EXPECT_GE(MyPlayer->InvList[i]._ivalue, 1);
		EXPECT_LE(MyPlayer->InvList[i]._ivalue, GOLD_MAX_LIMIT);
		sum += MyPlayer->InvList[i]._ivalue;
	}
	EXPECT_EQ(sum, 9001);

	// Stash: consolidate page 0 gold piles ONLY, never touch page 1 gold piles!
	Stash = StashStruct {};
	Stash.SetPage(0);
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(IDI_GOLD, seed++, 1500), 1, 1));
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(IDI_GOLD, seed++, 2500), 4, 4));
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(IDI_GOLD, seed++, 3500), 8, 8));
	ASSERT_TRUE(TryPlaceInStashPageAt(1, MakeSizedItem(IDI_GOLD, seed++, 777), 3, 5));
	ASSERT_TRUE(TryPlaceInStashPageAt(1, MakeSizedItem(IDI_GOLD, seed++, 223), 6, 7));

	ASSERT_TRUE(SortStashPage(0, true));
	VerifyStashPageInvariants(0);
	VerifyStashPageInvariants(1);

	int page0Gold = 0;
	int page0Count = 0;
	for (int y = 0; y < 10; ++y) {
		for (int x = 0; x < 10; ++x) {
			if (Stash.stashGrids[0][x][y] != 0) {
				page0Gold += Stash.stashList[Stash.stashGrids[0][x][y] - 1]._ivalue;
				++page0Count;
			}
		}
	}
	EXPECT_EQ(page0Gold, 7500);
	EXPECT_EQ(page0Count, 2); // 5000 + 2500

	// Page 1 must still have both untouched piles at (3,5)=777 and (6,7)=223.
	ASSERT_NE(Stash.stashGrids[1][3][5], 0);
	ASSERT_NE(Stash.stashGrids[1][6][7], 0);
	EXPECT_EQ(Stash.stashList[Stash.stashGrids[1][3][5] - 1]._ivalue, 777);
	EXPECT_EQ(Stash.stashList[Stash.stashGrids[1][6][7] - 1]._ivalue, 223);
}

TEST_F(SmartSortTest, EdgeCasesSafetyGuardsAndProtocolInvariants)
{
	const auto &cat = GetCatalog();
	uint32_t seed = 20000U;

	// Hard invariants check.
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000911U);
	EXPECT_EQ(InventoryGridCells, 40);

	// Verify InvSortButtonRect has ZERO overlap with any InvRect slot on right panel (0..SLOTXY_INV_LAST).
	for (int slot = SLOTXY_EQUIPPED_FIRST; slot <= SLOTXY_INV_LAST; ++slot) {
		const Rectangle &r = InvRect[slot];
		const bool overlaps = !(InvSortButtonRect.position.x + InvSortButtonRect.size.width <= r.position.x
		    || r.position.x + r.size.width <= InvSortButtonRect.position.x
		    || InvSortButtonRect.position.y + InvSortButtonRect.size.height <= r.position.y
		    || r.position.y + r.size.height <= InvSortButtonRect.position.y);
		EXPECT_FALSE(overlaps) << "InvSortButtonRect overlaps InvRect[" << slot << "]";
	}

	// Empty inventory & empty stash page: safe no-op.
	ClearPlayerInventory(*MyPlayer);
	EXPECT_TRUE(SortPlayerInventory(*MyPlayer, true));
	EXPECT_EQ(MyPlayer->_pNumInv, 0);
	EXPECT_TRUE(SortStashPage(0, true));

	// Single item -> placed at (0, 0).
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x3[0], seed++), 7, 1));
	ASSERT_TRUE(SortPlayerInventory(*MyPlayer, true));
	VerifyPlayerInvGridInvariants(*MyPlayer);
	EXPECT_EQ(MyPlayer->InvGrid[2 * 10 + 0], 1); // bottom-left of 2x3 at (0, 0) is (0, 2)

	// 100% full 10x4 (40x 1x1) & 100% full 10x10 (100x 1x1).
	ClearPlayerInventory(*MyPlayer);
	for (int y = 0; y < 4; ++y) {
		for (int x = 0; x < 10; ++x) {
			ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), x, y));
		}
	}
	ASSERT_TRUE(SortPlayerInventory(*MyPlayer, false));
	VerifyPlayerInvGridInvariants(*MyPlayer);
	EXPECT_EQ(MyPlayer->_pNumInv, 40);

	Stash = StashStruct {};
	Stash.SetPage(0);
	for (int y = 0; y < 10; ++y) {
		for (int x = 0; x < 10; ++x) {
			ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(cat.s1x1[0], seed++), x, y));
		}
	}
	ASSERT_TRUE(SortStashPage(0, false));
	VerifyStashPageInvariants(0);
	EXPECT_EQ(Stash.stashList.size(), 100U);

	// 100% full mixed 10x4 (40/40 cells: 2x 2x3 + 3x 2x2 + 2x 1x3 + 3x 1x2 + 4x 1x1 = 12+12+6+6+4 = 40 cells!).
	ClearPlayerInventory(*MyPlayer);
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x3[0], seed++), 0, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x3[0], seed++), 2, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x2[0], seed++), 4, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x2[0], seed++), 4, 2));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s2x2[0], seed++), 6, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x2[0], seed++), 6, 2));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x2[0], seed++), 7, 2));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x3[0], seed++), 8, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x3[0], seed++), 9, 0));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 0, 3));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 1, 3));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 2, 3));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 3, 3));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 8, 3));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(*MyPlayer, MakeSizedItem(cat.s1x1[0], seed++), 9, 3));
	ASSERT_TRUE(SortPlayerInventory(*MyPlayer, false));
	VerifyPlayerInvGridInvariants(*MyPlayer);
	EXPECT_EQ(MyPlayer->_pNumInv, 15);

	// Safety guards: non-empty HoldItem, dead player, IsRealmTradeOpen, Closed Realm locked page.
	const auto invGridSaved = std::vector<int8_t>(MyPlayer->InvGrid, MyPlayer->InvGrid + InventoryGridCells);

	MyPlayer->HoldItem = MakeSizedItem(cat.s1x1[0], seed++);
	EXPECT_FALSE(CanSortInventory(*MyPlayer));
	EXPECT_FALSE(SortPlayerInventory(*MyPlayer, true));
	EXPECT_FALSE(CanSortStashPage(0));
	EXPECT_FALSE(SortStashPage(0, true));
	MyPlayer->HoldItem.clear();

	MyPlayer->_pmode = PM_DEATH;
	EXPECT_FALSE(CanSortInventory(*MyPlayer));
	EXPECT_FALSE(SortPlayerInventory(*MyPlayer, true));
	EXPECT_FALSE(CanSortStashPage(0));
	EXPECT_FALSE(SortStashPage(0, true));
	MyPlayer->_pmode = PM_STAND;

	IsRealmTradeOpen = true;
	EXPECT_FALSE(CanSortInventory(*MyPlayer));
	EXPECT_FALSE(SortPlayerInventory(*MyPlayer, true));
	EXPECT_FALSE(CanSortStashPage(0));
	EXPECT_FALSE(SortStashPage(0, true));
	IsRealmTradeOpen = false;

	// Closed Realm inaccessible stash page check.
	gbIsClosedRealm = true;
	EXPECT_TRUE(CanSortStashPage(0));
	EXPECT_FALSE(CanSortStashPage(2));
	EXPECT_FALSE(SortStashPage(2, true));
	gbIsClosedRealm = false;

	// Verify inventory was never mutated during any rejected call.
	for (int i = 0; i < InventoryGridCells; ++i)
		EXPECT_EQ(MyPlayer->InvGrid[i], invGridSaved[static_cast<size_t>(i)]);
}

TEST_F(SmartSortTest, PerformanceWithinStrictTimeBudget)
{
	std::mt19937 rng(0x50EDBEEFU);
	constexpr std::array<std::pair<uint8_t, uint8_t>, 5> kFootprints = { {
	    { 2, 3 },
	    { 2, 2 },
	    { 1, 3 },
	    { 1, 2 },
	    { 1, 1 },
	} };

	auto makeBatch = [&](int w, int h, int count) {
		std::vector<std::vector<PackItemInput>> batch;
		batch.reserve(static_cast<size_t>(count));
		for (int b = 0; b < count; ++b) {
			std::vector<PackItemInput> items;
			std::vector<uint8_t> occ(static_cast<size_t>(w * h), 0);
			int area = 0;
			const int maxArea = (w * h * 85) / 100;
			uint32_t key = 1U;
			for (int attempts = 0; attempts < 80 && area < maxArea && items.size() < static_cast<size_t>(kMaxSortItems); ++attempts) {
				const auto [iw, ih] = kFootprints[rng() % kFootprints.size()];
				if (area + iw * ih > maxArea)
					continue;
				bool placed = false;
				for (int y = 0; y + ih <= h && !placed; ++y) {
					for (int x = 0; x + iw <= w && !placed; ++x) {
						bool fits = true;
						for (int dy = 0; dy < ih && fits; ++dy) {
							for (int dx = 0; dx < iw; ++dx) {
								if (occ[static_cast<size_t>((y + dy) * w + (x + dx))] != 0) {
									fits = false;
									break;
								}
							}
						}
						if (fits) {
							for (int dy = 0; dy < ih; ++dy) {
								for (int dx = 0; dx < iw; ++dx) {
									occ[static_cast<size_t>((y + dy) * w + (x + dx))] = 1;
								}
							}
							items.push_back(PackItemInput {
							    static_cast<uint16_t>(items.size()),
							    iw,
							    ih,
							    static_cast<uint8_t>(rng() % 6),
							    static_cast<uint16_t>(rng() % 30),
							    key++,
							});
							area += iw * ih;
							placed = true;
						}
					}
				}
			}
			batch.push_back(std::move(items));
		}
		return batch;
	};

	const auto invBatch = makeBatch(10, 4, 100);
	const auto t0 = std::chrono::steady_clock::now();
	for (const auto &items : invBatch) {
		const PackResult r = SolveSmartPacking(10, 4, items.data(), items.size());
		ASSERT_TRUE(r.success);
	}
	const auto t1 = std::chrono::steady_clock::now();
	const double invAvgMs = std::chrono::duration<double, std::milli>(t1 - t0).count() / static_cast<double>(invBatch.size());

	const auto stashBatch = makeBatch(10, 10, 50);
	const auto t2 = std::chrono::steady_clock::now();
	for (const auto &items : stashBatch) {
		const PackResult r = SolveSmartPacking(10, 10, items.data(), items.size());
		ASSERT_TRUE(r.success);
	}
	const auto t3 = std::chrono::steady_clock::now();
	const double stashAvgMs = std::chrono::duration<double, std::milli>(t3 - t2).count() / static_cast<double>(stashBatch.size());

	std::printf("[PERF] Inventory 10x4 avg=%.4f ms (100 runs) | Stash 10x10 avg=%.4f ms (50 runs)\n", invAvgMs, stashAvgMs);

#if defined(__SANITIZE_ADDRESS__)
	constexpr double kInvLimitMs = 5.0;
	constexpr double kStashLimitMs = 25.0;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
	constexpr double kInvLimitMs = 5.0;
	constexpr double kStashLimitMs = 25.0;
#else
	constexpr double kInvLimitMs = 1.0;
	constexpr double kStashLimitMs = 5.0;
#endif
#else
	constexpr double kInvLimitMs = 1.0;
	constexpr double kStashLimitMs = 5.0;
#endif

	EXPECT_LT(invAvgMs, kInvLimitMs);
	EXPECT_LT(stashAvgMs, kStashLimitMs);
}

TEST_F(SmartSortTest, MpPeerSyncExactReconstructionAndBufferOverflowGuard)
{
	const auto &cat = GetCatalog();
	ASSERT_FALSE(cat.s2x3.empty());
	ASSERT_FALSE(cat.s2x2.empty());
	ASSERT_FALSE(cat.s1x3.empty());
	ASSERT_FALSE(cat.s1x2.empty());
	ASSERT_FALSE(cat.s1x1.empty());

	Players.clear();
	Players.resize(2);
	MyPlayerId = 0;
	MyPlayer = &Players[0];
	InspectPlayer = MyPlayer;
	for (Player &p : Players) {
		p._pmode = PM_STAND;
		p._pHPBase = 100 << 6;
		p._pMaxHPBase = 100 << 6;
		p._pHitPoints = 100 << 6;
		p._pMaxHP = 100 << 6;
		p.HoldItem.clear();
		ClearPlayerInventory(p);
	}

	// Populate identical unsorted mixed-footprint inventory on local player (0) and remote mirror (1).
	uint32_t seed = 0x7100U;
	const std::vector<std::tuple<Item, int, int>> placements = {
		{ MakeSizedItem(cat.s2x3[0], seed++), 6, 0 },
		{ MakeSizedItem(cat.s2x2[0], seed++), 2, 1 },
		{ MakeSizedItem(cat.s1x3[0], seed++), 9, 0 },
		{ MakeSizedItem(cat.s1x2[0], seed++), 4, 2 },
		{ MakeSizedItem(cat.s1x1[0], seed++), 0, 3 },
		{ MakeSizedItem(IDI_GOLD, seed++, 1200), 1, 0 },
		{ MakeSizedItem(IDI_GOLD, seed++, 800), 8, 3 },
	};
	for (const auto &[item, x, y] : placements) {
		ASSERT_TRUE(TryPlaceInPlayerInvAt(Players[0], item, x, y));
		ASSERT_TRUE(TryPlaceInPlayerInvAt(Players[1], item, x, y));
	}

	lowPriorityBuffer.dwNextWriteOffset = 0;
	lowPriorityBuffer.bData[0] = byte { 0 };
	gbIsMultiplayer = true;
	gbBufferMsgs = 0;
	sgwPackPlrOffsetTbl[1] = 0;

	ASSERT_TRUE(SortPlayerInventory(Players[0], true));
	VerifyPlayerInvGridInvariants(Players[0]);
	ASSERT_GT(lowPriorityBuffer.dwNextWriteOffset, 0U);

	// Replay every queued lowPriorityBuffer packet through ParseCmd onto remote mirror Players[1].
	size_t delCount = 0;
	size_t chgCount = 0;
	size_t offset = 0;
	while (offset < lowPriorityBuffer.dwNextWriteOffset) {
		const auto chunkSize = static_cast<uint8_t>(lowPriorityBuffer.bData[offset]);
		ASSERT_GT(chunkSize, 0U);
		ASSERT_LE(offset + 1U + chunkSize, static_cast<size_t>(lowPriorityBuffer.dwNextWriteOffset));
		const auto *cmd = reinterpret_cast<const TCmd *>(&lowPriorityBuffer.bData[offset + 1U]);
		if (cmd->bCmd == CMD_DELINVITEMS)
			++delCount;
		else if (cmd->bCmd == CMD_CHANGEINVITEMS)
			++chgCount;
		const size_t consumed = ParseCmd(1, cmd, chunkSize);
		ASSERT_EQ(consumed, static_cast<size_t>(chunkSize));
		offset += 1U + chunkSize;
	}

	EXPECT_EQ(delCount, placements.size());
	EXPECT_EQ(chgCount, static_cast<size_t>(Players[0]._pNumInv));

	VerifyPlayerInvGridInvariants(Players[1]);
	EXPECT_EQ(Players[1]._pNumInv, Players[0]._pNumInv);
	for (int c = 0; c < InventoryGridCells; ++c) {
		EXPECT_EQ(Players[1].InvGrid[c], Players[0].InvGrid[c]);
	}
	for (int i = 0; i < Players[0]._pNumInv; ++i) {
		EXPECT_EQ(Players[1].InvList[i].IDidx, Players[0].InvList[i].IDidx);
		EXPECT_EQ(Players[1].InvList[i]._iSeed, Players[0].InvList[i]._iSeed);
		EXPECT_EQ(Players[1].InvList[i]._ivalue, Players[0].InvList[i]._ivalue);
	}

	// Overflow guard: when lowPriorityBuffer lacks room for all packets, SortPlayerInventory must abort atomically.
	ClearPlayerInventory(Players[0]);
	ASSERT_TRUE(TryPlaceInPlayerInvAt(Players[0], MakeSizedItem(cat.s2x3[0], seed++), 7, 1));
	ASSERT_TRUE(TryPlaceInPlayerInvAt(Players[0], MakeSizedItem(cat.s1x1[0], seed++), 0, 3));
	std::array<int8_t, InventoryGridCells> gridBefore {};
	for (int c = 0; c < InventoryGridCells; ++c)
		gridBefore[static_cast<size_t>(c)] = Players[0].InvGrid[c];

	const uint32_t nearFullOffset = static_cast<uint32_t>(sizeof(lowPriorityBuffer.bData) - 32U);
	lowPriorityBuffer.dwNextWriteOffset = nearFullOffset;
	EXPECT_FALSE(SortPlayerInventory(Players[0], true));
	EXPECT_EQ(lowPriorityBuffer.dwNextWriteOffset, nearFullOffset);
	for (int c = 0; c < InventoryGridCells; ++c) {
		EXPECT_EQ(Players[0].InvGrid[c], gridBefore[static_cast<size_t>(c)]);
	}

	lowPriorityBuffer.dwNextWriteOffset = 0;
	lowPriorityBuffer.bData[0] = byte { 0 };
}

TEST_F(SmartSortTest, StashGoldConsolidationDoesNotCorruptGlobalOrSiblingPages)
{
	const auto &cat = GetCatalog();
	ASSERT_FALSE(cat.s2x3.empty());
	ASSERT_FALSE(cat.s2x2.empty());

	uint32_t seed = 0x8200U;
	// Page 0: three partial gold piles + a 2x3 item.
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(IDI_GOLD, seed++, 1500), 8, 8));
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(IDI_GOLD, seed++, 2000), 4, 5));
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(IDI_GOLD, seed++, 1000), 1, 9));
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(cat.s2x3[0], seed++), 6, 2));

	// Page 1 (sibling page, also currently active page!): 2x2 item + gold pile.
	const Item siblingArmor = MakeSizedItem(cat.s2x2[0], seed++);
	const Item siblingGold = MakeSizedItem(IDI_GOLD, seed++, 3333);
	ASSERT_TRUE(TryPlaceInStashPageAt(1, siblingArmor, 5, 5));
	ASSERT_TRUE(TryPlaceInStashPageAt(1, siblingGold, 9, 9));
	Stash.SetPage(1);

	const StashStruct::StashGrid page1Before = Stash.stashGrids[1];
	ASSERT_TRUE(SortStashPage(0, true));

	VerifyStashPageInvariants(0);
	VerifyStashPageInvariants(1);

	// Page 0 gold consolidated: 1500 + 2000 + 1000 = 4500 in a single stack.
	int page0GoldTotal = 0;
	int page0GoldStacks = 0;
	std::vector<uint16_t> seenPage0;
	for (int x = 0; x < 10; ++x) {
		for (int y = 0; y < 10; ++y) {
			const uint16_t v = Stash.stashGrids[0][x][y];
			if (v == 0)
				continue;
			const uint16_t id = static_cast<uint16_t>(v - 1);
			if (std::find(seenPage0.begin(), seenPage0.end(), id) == seenPage0.end()) {
				seenPage0.push_back(id);
				if (Stash.stashList[id]._itype == ItemType::Gold) {
					++page0GoldStacks;
					page0GoldTotal += Stash.stashList[id]._ivalue;
				}
			}
		}
	}
	EXPECT_EQ(page0GoldStacks, 1);
	EXPECT_EQ(page0GoldTotal, 4500);

	// Sibling Page 1 must remain completely intact (exact same item identities at exact same cells).
	for (int x = 0; x < 10; ++x) {
		for (int y = 0; y < 10; ++y) {
			const uint16_t beforeVal = page1Before[x][y];
			const uint16_t afterVal = Stash.stashGrids[1][x][y];
			EXPECT_EQ(beforeVal == 0, afterVal == 0);
			if (afterVal != 0) {
				const Item &it = Stash.stashList[afterVal - 1];
				if (x >= 5 && x <= 6 && y >= 5 && y <= 6) {
					EXPECT_EQ(it.IDidx, siblingArmor.IDidx);
					EXPECT_EQ(it._iSeed, siblingArmor._iSeed);
				} else {
					EXPECT_EQ(it._itype, ItemType::Gold);
					EXPECT_EQ(it._ivalue, 3333);
				}
			}
		}
	}
}

TEST_F(SmartSortTest, ClosedRealmStashRollbackPreservesPreSortStateAndDirtyFlag)
{
	const auto &cat = GetCatalog();
	ASSERT_FALSE(cat.s2x3.empty());

	uint32_t seed = 0x9300U;
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(cat.s2x3[0], seed++), 7, 6));
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(IDI_GOLD, seed++, 1200), 2, 8));
	ASSERT_TRUE(TryPlaceInStashPageAt(0, MakeSizedItem(IDI_GOLD, seed++, 1300), 9, 1));
	Stash.SetPage(0);
	Stash.dirty = true;

	const StashStruct snapshotBefore = Stash;
	gbIsClosedRealm = true;

	// Without an authenticated realm session, SaveStashToRealm() fails and SortStashPage() must roll back cleanly.
	EXPECT_FALSE(SortStashPage(0, true));
	EXPECT_TRUE(Stash.dirty);
	EXPECT_EQ(Stash.stashList.size(), snapshotBefore.stashList.size());
	EXPECT_EQ(Stash.stashGrids[0], snapshotBefore.stashGrids.at(0));
}

} // namespace
} // namespace devilution
