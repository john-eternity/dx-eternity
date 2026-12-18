#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

#include "effects.h"
#include "engine/random.hpp"
#include "itemdat.h"
#include "items.h"
#include "levels/drlg_l1.h"
#include "levels/gendung.h"
#include "levels/trigs.h"
#include "msg.h"
#include "multi.h"
#include "net/realm_client.h"
#include "player.h"
#include "stores.h"

namespace devilution {
namespace {

TEST(ReliquaryEntranceTest, UnsealingEmberItemPropertiesAndAdriaStockRng)
{
	const ItemData &data = AllItemsList[IDI_UNSEALING_EMBER];
	EXPECT_EQ(data.iRnd, IDROP_NEVER);
	EXPECT_EQ(data.iCurs, ITEM_JPYRIMID);
	EXPECT_EQ(static_cast<int>(data.iCurs), 28);
	EXPECT_EQ(data.iMiscId, IMISC_NONE);
	EXPECT_FALSE(data.iUsable);
	EXPECT_STREQ(data.iName, "Unsealing Ember");

	Item ember {};
	GetItemAttrs(ember, IDI_UNSEALING_EMBER, 1);
	EXPECT_EQ(ember._ivalue, 1);
	EXPECT_EQ(ember._iIvalue, 1);

	Player testPlayer {};
	testPlayer._pClass = HeroClass::Warrior;
	testPlayer._pLevel = 30;
	MyPlayer = &testPlayer;
	gbIsClosedRealm = false;

	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	SetRndSeed(12345);
	SpawnWitch(16);
	Item normalStock[WITCH_ITEMS];
	std::copy(std::begin(witchitem), std::end(witchitem), std::begin(normalStock));
	const uint32_t normalRngAfter = GetLCGEngineState();

	sgGameInitInfo.nDifficulty = DIFF_HELL;
	SetRndSeed(12345);
	SpawnWitch(16);
	const uint32_t hellRngAfter = GetLCGEngineState();

	EXPECT_EQ(normalRngAfter, hellRngAfter);
	EXPECT_EQ(witchitem[3].IDidx, IDI_UNSEALING_EMBER);
	EXPECT_EQ(witchitem[3]._iIvalue, 1);
	for (int i = 0; i < 3; ++i) {
		EXPECT_EQ(witchitem[i].IDidx, normalStock[i].IDidx);
	}
	for (int i = 4; i < WITCH_ITEMS; ++i) {
		EXPECT_EQ(witchitem[i].IDidx, normalStock[i - 1].IDidx);
		EXPECT_EQ(witchitem[i]._iSeed, normalStock[i - 1]._iSeed);
	}
}

TEST(ReliquaryEntranceTest, Cathedral4EntrancePlacementAcross100Seeds)
{
	HeadlessMode = true;
	pMegaTiles = std::make_unique<MegaTile[]>(256);
	SOLData.fill(TileProperties::None);

	// Piece IDs: 1 = walkable floor/arch/stairs, 2 = closed door (Solid in live diabdat.mpq), 3 = solid wall
	constexpr uint16_t kFloorPiece = 1;
	constexpr uint16_t kClosedDoorPiece = 2;
	constexpr uint16_t kWallPiece = 3;
	constexpr uint16_t kStairsDownTrig = 114;
	constexpr uint16_t kStairsUpTrig = 128;
	SOLData[kClosedDoorPiece] = TileProperties::Solid;
	SOLData[kWallPiece] = TileProperties::Solid;

	for (int t = 1; t <= 256; ++t) {
		if (t == 59) {
			pMegaTiles[t - 1] = { kFloorPiece, kStairsDownTrig, kFloorPiece, kFloorPiece };
			continue;
		}
		if (t == 64) {
			pMegaTiles[t - 1] = { kWallPiece, kStairsUpTrig, kFloorPiece, kFloorPiece };
			continue;
		}
		uint16_t piece = kWallPiece;
		if (t == 13 || t == 102 || (t >= 104 && t <= 106) || t == 118 || t == 120 || t == 121
		    || t == 122 || t == 123 || t == 124 || t == 125 || (t >= 128 && t <= 130) || (t >= 133 && t <= 145)
		    || t == 147 || (t >= 149 && t <= 153) || t == 159 || (t >= 161 && t <= 163)
		    || (t >= 171 && t <= 174) || t == 182 || t == 184
		    || (t >= 57 && t <= 68) || (t >= 72 && t <= 78)
		    || t == 5 || t == 8 || t == 9 || t == 10 || t == 11 || t == 12 || t == 14
		    || t == 33 || t == 34 || t == 38 || t == 40 || t == 42 || t == 44) {
			piece = kFloorPiece;
		} else if (t == 25 || t == 26 || t == 28 || t == 30 || t == 31 || t == 39
		    || (t >= 175 && t <= 179) || t == 186 || t == 189 || t == 190
		    || t == 193 || t == 194 || t == 197 || t == 198) {
			piece = kClosedDoorPiece;
		}
		pMegaTiles[t - 1] = { piece, piece, piece, piece };
	}

	Player testPlayer {};
	testPlayer._pClass = HeroClass::Warrior;
	MyPlayer = &testPlayer;
	gbIsClosedRealm = false;
	setlevel = false;
	currlevel = 4;
	leveltype = DTYPE_CATHEDRAL;

	for (uint32_t seed = 1000; seed < 1100; ++seed) {
		CreateL5Dungeon(seed, ENTRY_MAIN);
		ASSERT_TRUE(InDungeonBounds(ReliquaryCathedral4PortalPos)) << "seed=" << seed;
		EXPECT_EQ(dPiece[ReliquaryCathedral4PortalPos.x][ReliquaryCathedral4PortalPos.y], kStairsDownTrig) << "seed=" << seed;
		EXPECT_FALSE(TileHasAny(dPiece[ReliquaryCathedral4PortalPos.x][ReliquaryCathedral4PortalPos.y], TileProperties::Solid)) << "seed=" << seed;

		InitL1Triggers();
		int upCount = 0;
		int nextCount = 0;
		int reliquaryCount = 0;
		for (int i = 0; i < numtrigs; ++i) {
			if (trigs[i]._tmsg == WM_DIABPREVLVL) {
				++upCount;
				const int cheb = std::max(
				    std::abs(ReliquaryCathedral4PortalPos.x - trigs[i].position.x),
				    std::abs(ReliquaryCathedral4PortalPos.y - trigs[i].position.y));
				EXPECT_GE(cheb, 6) << "seed=" << seed;
			} else if (trigs[i]._tmsg == WM_DIABNEXTLVL) {
				++nextCount;
				const int cheb = std::max(
				    std::abs(ReliquaryCathedral4PortalPos.x - trigs[i].position.x),
				    std::abs(ReliquaryCathedral4PortalPos.y - trigs[i].position.y));
				EXPECT_GE(cheb, 6) << "seed=" << seed;
			} else if (trigs[i]._tmsg == WM_DIABTOWNWARP && trigs[i]._tlvl == kReliquaryLevel1) {
				++reliquaryCount;
				EXPECT_EQ(trigs[i].position, ReliquaryCathedral4PortalPos) << "seed=" << seed;
			}
		}
		EXPECT_EQ(upCount, 1) << "seed=" << seed;
		EXPECT_EQ(nextCount, 1) << "seed=" << seed;
		EXPECT_EQ(reliquaryCount, 1) << "seed=" << seed;

		// Verify reachability from ViewPosition when closed doors are openable (only walls block)
		auto isWalkableThroughDoors = [](Point p) -> bool {
			return InDungeonBounds(p) && dPiece[p.x][p.y] != kWallPiece;
		};
		std::array<std::array<bool, MAXDUNY>, MAXDUNX> visited {};
		std::vector<Point> queue;
		if (isWalkableThroughDoors(ViewPosition)) {
			visited[ViewPosition.x][ViewPosition.y] = true;
			queue.push_back(ViewPosition);
		}
		for (size_t head = 0; head < queue.size(); ++head) {
			const Point cur = queue[head];
			constexpr Displacement dirs[4] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
			for (const Displacement &d : dirs) {
				const Point nxt = cur + d;
				if (isWalkableThroughDoors(nxt) && !visited[nxt.x][nxt.y]) {
					visited[nxt.x][nxt.y] = true;
					queue.push_back(nxt);
				}
			}
		}
		EXPECT_TRUE(visited[ReliquaryCathedral4PortalPos.x][ReliquaryCathedral4PortalPos.y]) << "seed=" << seed;
	}

	// Verify ENTRY_TWARPUP lands beside the Reliquary stairs (not on the trigger tile itself, and not solid)
	CreateL5Dungeon(1000, ENTRY_TWARPUP);
	ASSERT_TRUE(InDungeonBounds(ReliquaryCathedral4PortalPos));
	EXPECT_NE(ViewPosition, ReliquaryCathedral4PortalPos);
	EXPECT_EQ(std::max(std::abs(ViewPosition.x - ReliquaryCathedral4PortalPos.x), std::abs(ViewPosition.y - ReliquaryCathedral4PortalPos.y)), 1);
	EXPECT_FALSE(TileHasAny(dPiece[ViewPosition.x][ViewPosition.y], TileProperties::Solid));

	MyPlayer = nullptr;
	memset(dPiece, 0, sizeof(dPiece));
	SOLData.fill(TileProperties::None);
}

TEST(ReliquaryEntranceTest, UnsealingEmberDropPreservesItemAndAnimation)
{
	HeadlessMode = true;
	gbIsHellfire = false;
	gbIsClosedRealm = false;
	gbBufferMsgs = 0;

	Players.resize(1);
	Players[0] = Player {};
	Players[0].plractive = true;
	Players[0]._pClass = HeroClass::Warrior;
	Players[0]._pLevel = 30;
	Players[0].plrlevel = 0;
	Players[0]._pLvlChanging = false;
	Players[0].position.tile = { 50, 50 };
	MyPlayerId = 0;
	MyPlayer = &Players[0];
	currlevel = 0;
	leveltype = DTYPE_TOWN;
	setlevel = false;

	ActiveItemCount = 0;
	for (int i = 0; i < MAXITEMS; ++i) {
		ActiveItems[i] = static_cast<uint8_t>(i);
		Items[i].clear();
	}
	memset(dItem, 0, sizeof(dItem));

	Item ember {};
	GetItemAttrs(ember, IDI_UNSEALING_EMBER, 1);
	ember._iCreateInfo = 16;
	ember._iSeed = 0x12345678;
	ember._iIdentified = true;
	ember._iStatFlag = true;

	TCmdPItem msg {};
	msg.bCmd = CMD_SYNCPUTITEM;
	msg.x = 51;
	msg.y = 50;
	msg.def.wIndx = static_cast<_item_indexes>(SDL_SwapLE16(ember.IDidx));
	msg.def.wCI = SDL_SwapLE16(ember._iCreateInfo);
	msg.def.dwSeed = SDL_SwapLE32(ember._iSeed);
	PrepareItemForNetwork(ember, msg.item);

	EXPECT_TRUE(IsItemAvailable(IDI_UNSEALING_EMBER));
	const size_t consumed = ParseCmd(0, reinterpret_cast<const TCmd *>(&msg), sizeof(msg));
	EXPECT_EQ(consumed, sizeof(msg));
	ASSERT_EQ(ActiveItemCount, 1);

	const int ii = ActiveItems[0];
	EXPECT_FALSE(Items[ii].isEmpty());
	EXPECT_EQ(Items[ii].IDidx, IDI_UNSEALING_EMBER);
	EXPECT_EQ(Items[ii]._ivalue, 1);
	EXPECT_EQ(Items[ii]._iIvalue, 1);
	EXPECT_TRUE(Items[ii]._iIdentified);
	EXPECT_TRUE(Items[ii]._iStatFlag);
	EXPECT_EQ(Items[ii]._iCurs, ITEM_JPYRIMID);

	const int animIdx = ItemCAnimTbl[Items[ii]._iCurs];
	EXPECT_EQ(animIdx, 32);
	EXPECT_EQ(Items[ii].AnimInfo.numberOfFrames, 13);
	EXPECT_EQ(dItem[Items[ii].position.x][Items[ii].position.y], ii + 1);
}

TEST(ReliquaryEntranceTest, EnsureAdriaUnsealingEmberBackfillsLoadedHellSaveAndExcludesNormal)
{
	Player testPlayer {};
	testPlayer._pClass = HeroClass::Warrior;
	testPlayer._pLevel = 30;
	MyPlayer = &testPlayer;
	gbIsClosedRealm = false;

	// Simulate pre-patch loaded Hell SP save without Ember in witchitem[]
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	SetRndSeed(54321);
	SpawnWitch(16);
	ASSERT_NE(witchitem[3].IDidx, IDI_UNSEALING_EMBER);

	// Normal must remain excluded even if EnsureAdriaUnsealingEmber is called directly
	const uint32_t rngBeforeNormal = GetLCGEngineState();
	EnsureAdriaUnsealingEmber(16);
	EXPECT_EQ(GetLCGEngineState(), rngBeforeNormal);
	for (const Item &item : witchitem) {
		if (!item.isEmpty()) {
			EXPECT_NE(item.IDidx, IDI_UNSEALING_EMBER);
		}
	}

	// Hell save backfill must insert Ember at slot 3 without shifting RNG, and be idempotent
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	const uint32_t rngBeforeHell = GetLCGEngineState();
	EnsureAdriaUnsealingEmber(16);
	EXPECT_EQ(GetLCGEngineState(), rngBeforeHell);
	EXPECT_EQ(witchitem[3].IDidx, IDI_UNSEALING_EMBER);
	EXPECT_EQ(witchitem[3]._iIvalue, 1);

	const uint32_t seedSlot4 = witchitem[4]._iSeed;
	EnsureAdriaUnsealingEmber(16);
	EXPECT_EQ(witchitem[3].IDidx, IDI_UNSEALING_EMBER);
	EXPECT_EQ(witchitem[4]._iSeed, seedSlot4);
}

TEST(ReliquaryEntranceTest, ReliquaryL1ReturnPortalRoutesToCathedral4WhenUnlocked)
{
	memset(dPiece, 0, sizeof(dPiece));
	setlevel = false;
	currlevel = kReliquaryLevel1;
	ReliquaryReturnPortalPos = { 40, 40 };

	gReliquarySessionUnlocked = true;
	InitL1Triggers();
	ASSERT_GE(numtrigs, 1);
	EXPECT_EQ(trigs[0]._tmsg, WM_DIABTWARPUP);
	EXPECT_EQ(trigs[0]._tlvl, 4);

	gReliquarySessionUnlocked = false;
	InitL1Triggers();
	ASSERT_GE(numtrigs, 1);
	EXPECT_EQ(trigs[0]._tmsg, WM_DIABTWARPUP);
	EXPECT_EQ(trigs[0]._tlvl, 0);
}

TEST(ReliquaryEntranceTest, ResolveReliquaryWarpUpTargetRoutesToCathedral4WhenUnlocked)
{
	const ReliquaryWarpTarget unlocked = ResolveReliquaryWarpUpTarget(kReliquaryLevel1, true);
	EXPECT_EQ(unlocked.level, 4);
	EXPECT_EQ(unlocked.levelType, DTYPE_CATHEDRAL);

	const ReliquaryWarpTarget locked = ResolveReliquaryWarpUpTarget(kReliquaryLevel1, false);
	EXPECT_EQ(locked.level, 0);
	EXPECT_EQ(locked.levelType, DTYPE_TOWN);

	const ReliquaryWarpTarget otherLevel = ResolveReliquaryWarpUpTarget(5, true);
	EXPECT_EQ(otherLevel.level, 0);
	EXPECT_EQ(otherLevel.levelType, DTYPE_TOWN);
}

TEST(ReliquaryEntranceTest, SealedGateConsumesOneEmberAndResetsOnNewSession)
{
	ResetReliquarySessionState();
	EXPECT_FALSE(gReliquarySessionUnlocked);

	Player testPlayer {};
	testPlayer._pNumInv = 0;
	EXPECT_FALSE(PlayerHasUnsealingEmber(testPlayer));
	EXPECT_FALSE(TryUnlockCathedral4ReliquaryEntrance(testPlayer));
	EXPECT_FALSE(gReliquarySessionUnlocked);

	GetItemAttrs(testPlayer.InvList[0], IDI_UNSEALING_EMBER, 1);
	testPlayer.InvList[0]._iStatFlag = true;
	GetItemAttrs(testPlayer.InvList[1], IDI_UNSEALING_EMBER, 1);
	testPlayer.InvList[1]._iStatFlag = true;
	testPlayer._pNumInv = 2;

	EXPECT_TRUE(PlayerHasUnsealingEmber(testPlayer));
	EXPECT_TRUE(TryUnlockCathedral4ReliquaryEntrance(testPlayer));
	EXPECT_TRUE(gReliquarySessionUnlocked);
	EXPECT_EQ(testPlayer._pNumInv, 1); // Exactly 1 Ember consumed

	// Subsequent re-entry in same session consumes 0 Embers
	EXPECT_TRUE(TryUnlockCathedral4ReliquaryEntrance(testPlayer));
	EXPECT_EQ(testPlayer._pNumInv, 1);

	ResetReliquarySessionState();
	EXPECT_FALSE(gReliquarySessionUnlocked);
}

TEST(ReliquaryEntranceTest, CutAudioSound47AndSound37FiveClassMapping)
{
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Warrior, ReliquarySpeechCue::BadFeeling47), PS_WARR47);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Rogue, ReliquarySpeechCue::BadFeeling47), PS_ROGUE47);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Sorcerer, ReliquarySpeechCue::BadFeeling47), PS_MAGE47);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Barbarian, ReliquarySpeechCue::BadFeeling47), PS_ROGUE47);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Monk, ReliquarySpeechCue::BadFeeling47), SFX_NONE);

	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Warrior, ReliquarySpeechCue::CannotDoThat37), PS_WARR37);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Rogue, ReliquarySpeechCue::CannotDoThat37), PS_ROGUE37);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Sorcerer, ReliquarySpeechCue::CannotDoThat37), PS_MAGE37);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Barbarian, ReliquarySpeechCue::CannotDoThat37), PS_ROGUE37);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Monk, ReliquarySpeechCue::CannotDoThat37), SFX_NONE);
}

} // namespace
} // namespace devilution
