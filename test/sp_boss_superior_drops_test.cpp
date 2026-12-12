#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <utility>

#include <gtest/gtest.h>

#include "engine/path.h"
#include "engine/random.hpp"
#include "init.h"
#include "items.h"
#include "levels/gendung.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "objects.h"
#include "pack.h"
#include "player.h"

namespace devilution {
namespace {

class SpBossSuperiorDropsTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		savedDifficulty_ = sgGameInitInfo.nDifficulty;
		savedHellfire_ = gbIsHellfire;
		savedClosedRealm_ = gbIsClosedRealm;
		savedMultiplayer_ = gbIsMultiplayer;
		savedMyPlayer_ = MyPlayer;
		savedCurrLevel_ = currlevel;
		savedLevelType_ = leveltype;
		savedLevelMonsterTypeCount_ = LevelMonsterTypeCount;

		gbIsHellfire = true;
		gbIsClosedRealm = false;
		gbIsMultiplayer = false;
		sgGameInitInfo.nDifficulty = DIFF_HELL;
		currlevel = 16;
		leveltype = DTYPE_HELL;

		testPlayer_ = {};
		testPlayer_._pClass = HeroClass::Warrior;
		testPlayer_._pLevel = 45;
		testPlayer_._pBaseStr = 200;
		testPlayer_._pStrength = 200;
		testPlayer_._pBaseDex = 100;
		testPlayer_._pDexterity = 100;
		testPlayer_._pBaseMag = 60;
		testPlayer_._pMagic = 60;
		testPlayer_._pBaseVit = 120;
		testPlayer_._pVitality = 120;
		testPlayer_._pMaxHPBase = 300 << 6;
		testPlayer_._pMaxManaBase = 80 << 6;
		MyPlayer = &testPlayer_;

		ResetFloorGrid();
		ClearUniqueItemFlags();
		InitItems();

		// Register MT_DIABLO (slot 0), MT_SOLBRNR (slot 1), and MT_YZOMBIE (slot 2) in LevelMonsterTypes.
		LevelMonsterTypeCount = 3;
		LevelMonsterTypes[0] = {};
		LevelMonsterTypes[0].type = MT_DIABLO;
		LevelMonsterTypes[0].data = &MonstersData[MT_DIABLO];
		LevelMonsterTypes[1] = {};
		LevelMonsterTypes[1].type = MT_SOLBRNR;
		LevelMonsterTypes[1].data = &MonstersData[MT_SOLBRNR];
		LevelMonsterTypes[2] = {};
		LevelMonsterTypes[2].type = MT_YZOMBIE;
		LevelMonsterTypes[2].data = &MonstersData[MT_YZOMBIE];
	}

	void TearDown() override
	{
		sgGameInitInfo.nDifficulty = savedDifficulty_;
		gbIsHellfire = savedHellfire_;
		gbIsClosedRealm = savedClosedRealm_;
		gbIsMultiplayer = savedMultiplayer_;
		MyPlayer = savedMyPlayer_;
		currlevel = savedCurrLevel_;
		leveltype = savedLevelType_;
		LevelMonsterTypeCount = savedLevelMonsterTypeCount_;
	}

	void ResetFloorGrid()
	{
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dItem, 0, sizeof(dItem));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dFlags, 0, sizeof(dFlags));

		// Tile piece 1 = open floor; tile pieces 0 and 2 = solid walls.
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[2] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		for (int x = 0; x < MAXDUNX; ++x) {
			for (int y = 0; y < MAXDUNY; ++y) {
				dPiece[x][y] = 2; // solid outside inner arena
			}
		}
		for (int x = 20; x <= 60; ++x) {
			for (int y = 20; y <= 60; ++y) {
				dPiece[x][y] = 1; // open floor
			}
		}
	}

	Monster MakeDiablo(Point pos = { 40, 40 })
	{
		Monster m {};
		m.levelType = 0; // MT_DIABLO
		m.uniqueType = UniqueMonsterType::None;
		m.position.tile = pos;
		return m;
	}

	Monster MakeAndariel(Point pos = { 40, 40 })
	{
		Monster m {};
		m.levelType = 1; // MT_SOLBRNR
		m.uniqueType = UniqueMonsterType::Andariel;
		m.position.tile = pos;
		return m;
	}

	Monster MakeRegularMonster(Point pos = { 40, 40 })
	{
		Monster m {};
		m.levelType = 2; // MT_YZOMBIE
		m.uniqueType = UniqueMonsterType::None;
		m.position.tile = pos;
		return m;
	}

	Player testPlayer_ {};
	_difficulty savedDifficulty_ = DIFF_NORMAL;
	bool savedHellfire_ = false;
	bool savedClosedRealm_ = false;
	bool savedMultiplayer_ = false;
	Player *savedMyPlayer_ = nullptr;
	uint8_t savedCurrLevel_ = 0;
	dungeon_type savedLevelType_ = DTYPE_TOWN;
	size_t savedLevelMonsterTypeCount_ = 0;
};

TEST_F(SpBossSuperiorDropsTest, EmpiricalDropCurve10000Trials)
{
	constexpr int kTrials = 10000;
	gbIsClosedRealm = false;
	gbIsMultiplayer = false;

	auto runTrials = [](_difficulty diff, uint32_t seed) {
		SetRndSeed(seed);
		std::array<int, 4> hist {};
		int total = 0;
		for (int i = 0; i < kTrials; ++i) {
			const int count = RollSpBossSuperiorDropCount(diff);
			EXPECT_GE(count, 0);
			EXPECT_LE(count, 3);
			if (count >= 0 && count <= 3) {
				hist[static_cast<size_t>(count)]++;
			}
			total += count;
		}
		return std::make_pair(hist, total);
	};

	// Normal: 0% (always 0)
	{
		const auto [hist, total] = runTrials(DIFF_NORMAL, 0x10000001U);
		EXPECT_EQ(hist[0], kTrials);
		EXPECT_EQ(hist[1], 0);
		EXPECT_EQ(hist[2], 0);
		EXPECT_EQ(hist[3], 0);
		EXPECT_EQ(total, 0);
		std::printf("[SpBossSuperiorDrops] Normal (10000 trials): 0=%d (100.00%%), >=1=0 (0.00%%), mean=0.0000\n", hist[0]);
	}

	// Nightmare: 50% +/- 2% for 1 item, 0% >= 2
	{
		const auto [hist, total] = runTrials(DIFF_NIGHTMARE, 0x20000002U);
		const double pct1 = 100.0 * static_cast<double>(hist[1]) / kTrials;
		const double mean = static_cast<double>(total) / kTrials;
		EXPECT_EQ(hist[2], 0);
		EXPECT_EQ(hist[3], 0);
		EXPECT_GE(pct1, 48.0);
		EXPECT_LE(pct1, 52.0);
		std::printf("[SpBossSuperiorDrops] Nightmare (10000 trials): ==1=%d (%.2f%%), >=2=%d (0.00%%), mean=%.4f\n",
		    hist[1], pct1, hist[2] + hist[3], mean);
	}

	// Hell: 100% >= 1, 50% +/- 2% >= 2, 25% +/- 2% == 3 (mean ~1.75)
	{
		const auto [hist, total] = runTrials(DIFF_HELL, 0x30000003U);
		const int ge1 = hist[1] + hist[2] + hist[3];
		const int ge2 = hist[2] + hist[3];
		const int eq3 = hist[3];
		const double pctGe1 = 100.0 * static_cast<double>(ge1) / kTrials;
		const double pctGe2 = 100.0 * static_cast<double>(ge2) / kTrials;
		const double pctEq3 = 100.0 * static_cast<double>(eq3) / kTrials;
		const double mean = static_cast<double>(total) / kTrials;
		EXPECT_EQ(hist[0], 0);
		EXPECT_EQ(ge1, kTrials);
		EXPECT_GE(pctGe2, 48.0);
		EXPECT_LE(pctGe2, 52.0);
		EXPECT_GE(pctEq3, 23.0);
		EXPECT_LE(pctEq3, 27.0);
		std::printf("[SpBossSuperiorDrops] Hell (10000 trials): >=1=%d (%.2f%%), >=2=%d (%.2f%%), ==3=%d (%.2f%%), mean=%.4f\n",
		    ge1, pctGe1, ge2, pctGe2, eq3, pctEq3, mean);
	}

	// Torment: 100% >= 1, 50% +/- 2% >= 2, 25% +/- 2% == 3 (mean ~1.75)
	{
		const auto [hist, total] = runTrials(DIFF_TORMENT, 0x40000004U);
		const int ge1 = hist[1] + hist[2] + hist[3];
		const int ge2 = hist[2] + hist[3];
		const int eq3 = hist[3];
		const double pctGe1 = 100.0 * static_cast<double>(ge1) / kTrials;
		const double pctGe2 = 100.0 * static_cast<double>(ge2) / kTrials;
		const double pctEq3 = 100.0 * static_cast<double>(eq3) / kTrials;
		const double mean = static_cast<double>(total) / kTrials;
		EXPECT_EQ(hist[0], 0);
		EXPECT_EQ(ge1, kTrials);
		EXPECT_GE(pctGe2, 48.0);
		EXPECT_LE(pctGe2, 52.0);
		EXPECT_GE(pctEq3, 23.0);
		EXPECT_LE(pctEq3, 27.0);
		std::printf("[SpBossSuperiorDrops] Torment (10000 trials): >=1=%d (%.2f%%), >=2=%d (%.2f%%), ==3=%d (%.2f%%), mean=%.4f\n",
		    ge1, pctGe1, ge2, pctGe2, eq3, pctEq3, mean);
	}
}

TEST_F(SpBossSuperiorDropsTest, StrictlyBypassedOnClosedRealmAndMultiplayer)
{
	Monster diablo = MakeDiablo();
	Monster andariel = MakeAndariel();

	// Closed Realm (gbIsClosedRealm = true, gbIsMultiplayer = true)
	gbIsClosedRealm = true;
	gbIsMultiplayer = true;
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	SetRndSeed(0xCAFEBABEU);
	for (int i = 0; i < 100; ++i) {
		EXPECT_EQ(RollSpBossSuperiorDropCount(DIFF_NIGHTMARE), 0);
		EXPECT_EQ(RollSpBossSuperiorDropCount(DIFF_HELL), 0);
		EXPECT_EQ(RollSpBossSuperiorDropCount(DIFF_TORMENT), 0);
	}
	currlevel = 16;
	EXPECT_FALSE(IsSpBossSuperiorDropEligible(diablo, 16));
	EXPECT_EQ(SpawnSpBossSuperiorDrops(diablo, diablo.position.tile), 0);
	currlevel = 24;
	EXPECT_FALSE(IsSpBossSuperiorDropEligible(andariel, 24));
	EXPECT_EQ(SpawnSpBossSuperiorDrops(andariel, andariel.position.tile), 0);
	EXPECT_EQ(ActiveItemCount, 0);

	// Closed Realm flag alone (defense-in-depth even if gbIsMultiplayer were false)
	gbIsClosedRealm = true;
	gbIsMultiplayer = false;
	currlevel = 16;
	EXPECT_EQ(RollSpBossSuperiorDropCount(DIFF_HELL), 0);
	EXPECT_FALSE(IsSpBossSuperiorDropEligible(diablo, 16));
	EXPECT_EQ(SpawnSpBossSuperiorDrops(diablo, diablo.position.tile), 0);
	EXPECT_EQ(ActiveItemCount, 0);

	// Standard LAN/MP (gbIsMultiplayer = true, gbIsClosedRealm = false): enabled with SP parity
	gbIsClosedRealm = false;
	gbIsMultiplayer = true;
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	currlevel = 16;
	EXPECT_GE(RollSpBossSuperiorDropCount(DIFF_HELL), 1);
	EXPECT_TRUE(IsSpBossSuperiorDropEligible(diablo, 16));
	currlevel = 24;
	EXPECT_TRUE(IsSpBossSuperiorDropEligible(andariel, 24));
}

TEST_F(SpBossSuperiorDropsTest, BossAndFloorEligibility)
{
	gbIsClosedRealm = false;
	gbIsMultiplayer = false;

	Monster diablo = MakeDiablo();
	Monster andariel = MakeAndariel();
	Monster zombie = MakeRegularMonster();

	EXPECT_TRUE(IsSpBossSuperiorDropEligible(diablo, 16));
	EXPECT_FALSE(IsSpBossSuperiorDropEligible(diablo, 15));
	EXPECT_FALSE(IsSpBossSuperiorDropEligible(diablo, 24));

	EXPECT_TRUE(IsSpBossSuperiorDropEligible(andariel, 24));
	EXPECT_FALSE(IsSpBossSuperiorDropEligible(andariel, 23));
	EXPECT_FALSE(IsSpBossSuperiorDropEligible(andariel, 16));

	EXPECT_FALSE(IsSpBossSuperiorDropEligible(zombie, 16));
	EXPECT_FALSE(IsSpBossSuperiorDropEligible(zombie, 24));

	// Player minion must never be eligible
	diablo.flags |= MFLAG_GOLEM;
	EXPECT_FALSE(IsSpBossSuperiorDropEligible(diablo, 16));
}

TEST_F(SpBossSuperiorDropsTest, TileSafetyAndSuperiorItemQualityForDiabloAndAndariel)
{
	gbIsClosedRealm = false;

	const auto clearItemsOnly = []() {
		ActiveItemCount = 0;
		for (int i = 0; i < MAXITEMS; ++i) {
			ActiveItems[i] = static_cast<int8_t>(i);
			Items[i].clear();
		}
	};

	const auto verifyBossDrops = [&](Monster boss, uint8_t dlvl, _difficulty diff, bool isAndariel, bool isMp) {
		gbIsMultiplayer = isMp;
		currlevel = dlvl;
		sgGameInitInfo.nDifficulty = diff;
		const Point center = boss.position.tile;

		// Expected count: Andariel 0/0/1/1; Diablo 0 (Normal), 1 (NM), 3 (Hell/Torment, via seed search).
		int expectedCount = 0;
		if (isAndariel) {
			expectedCount = (diff == DIFF_HELL || diff == DIFF_TORMENT) ? 1 : 0;
		} else {
			expectedCount = (diff == DIFF_NORMAL) ? 0 : ((diff == DIFF_NIGHTMARE) ? 1 : 3);
		}

		int spawned = 0;
		for (uint32_t seed = 0x55550001U; seed < 0x55550100U; ++seed) {
			ResetFloorGrid();
			clearItemsOnly();
			ClearUniqueItemFlags();
			// Put solid walls on 4 adjacent tiles around the boss to verify wall avoidance.
			dPiece[center.x - 1][center.y] = 2;
			dPiece[center.x + 1][center.y] = 2;
			dPiece[center.x][center.y - 1] = 2;
			dPiece[center.x - 1][center.y - 1] = 2;
			// Pre-place normal boss loot on center tile (simulating SpawnItem before bonus Superior drops).
			const int bIdx = AllocateItem();
			InitializeItem(Items[bIdx], IDI_GOLD);
			Items[bIdx].position = center;
			dItem[center.x][center.y] = static_cast<int8_t>(bIdx + 1);

			SetRndSeed(seed);
			spawned = SpawnSpBossSuperiorDrops(boss, center, /*sendmsg=*/false, &testPlayer_);
			if (spawned == expectedCount) {
				break;
			}
		}

		ASSERT_EQ(spawned, expectedCount);
		EXPECT_EQ(ActiveItemCount, 1 + spawned);
		if (expectedCount == 0) {
			return;
		}

		// Verify base loot was not overwritten and every Superior item is on a distinct, non-solid tile.
		std::set<std::pair<int, int>> occupiedTiles;
		occupiedTiles.insert({ center.x, center.y });
		EXPECT_EQ(Items[ActiveItems[0]].IDidx, IDI_GOLD);
		EXPECT_EQ(Items[ActiveItems[0]].position, center);

		for (int i = 1; i < ActiveItemCount; ++i) {
			const int ii = ActiveItems[i];
			const Item &it = Items[ii];
			EXPECT_FALSE(it.isEmpty());
			EXPECT_EQ(it._iMagical, ITEM_QUALITY_MAGIC);
			EXPECT_NE(it.dwBuff & CF_TORMENT, 0U);
			EXPECT_EQ(it.dwBuff & CF_HELLFIRE, 0U);
			EXPECT_FALSE(IsCursedAffixType(it._iPrePower));
			EXPECT_FALSE(IsCursedAffixType(it._iSufPower));

			// Tile safety: inside bounds, non-solid, matches dItem, unique tile.
			ASSERT_TRUE(InDungeonBounds(it.position));
			EXPECT_FALSE(IsTileSolid(it.position));
			EXPECT_EQ(dItem[it.position.x][it.position.y], ii + 1);
			EXPECT_TRUE(occupiedTiles.insert({ it.position.x, it.position.y }).second);

			// Pack/UnPack & RecreateItem round-trip preserves CF_TORMENT, CF_HELLFIRE==0, and maxed stats.
			ItemPack packed {};
			PackItem(packed, it, false);
			EXPECT_NE(packed.dwBuff & CF_TORMENT, 0U);
			EXPECT_EQ(packed.dwBuff & CF_HELLFIRE, 0U);
			Item unpacked {};
			UnPackItem(packed, testPlayer_, unpacked, false);
			EXPECT_NE(unpacked.dwBuff & CF_TORMENT, 0U);
			EXPECT_EQ(unpacked.dwBuff & CF_HELLFIRE, 0U);
			EXPECT_EQ(unpacked._iMagical, ITEM_QUALITY_MAGIC);
			EXPECT_EQ(unpacked._iAC, it._iAC);
			EXPECT_EQ(unpacked._iDurability, it._iDurability);
			EXPECT_EQ(unpacked._iPLDam, it._iPLDam);
			EXPECT_EQ(unpacked._iPLToHit, it._iPLToHit);
			EXPECT_EQ(unpacked._iPLAC, it._iPLAC);

			Item recreated {};
			recreated.dwBuff = it.dwBuff;
			RecreateItem(testPlayer_, recreated, it.IDidx, it._iCreateInfo, it._iSeed, it._ivalue, false);
			EXPECT_EQ(recreated._iMagical, ITEM_QUALITY_MAGIC);
			EXPECT_NE(recreated.dwBuff & CF_TORMENT, 0U);
			EXPECT_EQ(recreated.dwBuff & CF_HELLFIRE, 0U);
			EXPECT_EQ(recreated._iAC, it._iAC);
			EXPECT_EQ(recreated._iPLDam, it._iPLDam);
			EXPECT_EQ(recreated._iPLToHit, it._iPLToHit);
			EXPECT_EQ(recreated._iPLAC, it._iPLAC);
		}
	};

	for (bool isMp : { false, true }) {
		verifyBossDrops(MakeDiablo(), 16, DIFF_NORMAL, false, isMp);
		verifyBossDrops(MakeDiablo(), 16, DIFF_NIGHTMARE, false, isMp);
		verifyBossDrops(MakeDiablo(), 16, DIFF_HELL, false, isMp);
		verifyBossDrops(MakeDiablo(), 16, DIFF_TORMENT, false, isMp);

		verifyBossDrops(MakeAndariel(), 24, DIFF_NORMAL, true, isMp);
		verifyBossDrops(MakeAndariel(), 24, DIFF_NIGHTMARE, true, isMp);
		verifyBossDrops(MakeAndariel(), 24, DIFF_HELL, true, isMp);
		verifyBossDrops(MakeAndariel(), 24, DIFF_TORMENT, true, isMp);
	}
}

TEST_F(SpBossSuperiorDropsTest, MaxItemsBoundarySafety)
{
	gbIsClosedRealm = false;
	gbIsMultiplayer = false;
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	currlevel = 16;

	Monster diablo = MakeDiablo({ 40, 40 });

	// Fill ActiveItemCount up to MAXITEMS - 1.
	ResetFloorGrid();
	InitItems();
	for (int i = 0; i < MAXITEMS - 1; ++i) {
		const int ii = AllocateItem();
		InitializeItem(Items[ii], IDI_GOLD);
		const Point pt { 21 + (i % 35), 21 + (i / 35) };
		Items[ii].position = pt;
		dItem[pt.x][pt.y] = static_cast<int8_t>(ii + 1);
	}
	ASSERT_EQ(ActiveItemCount, MAXITEMS - 1);

	SetRndSeed(0x77777777U);
	const int spawnedAtCapMinusOne = SpawnSpBossSuperiorDrops(diablo, diablo.position.tile);
	EXPECT_EQ(spawnedAtCapMinusOne, 1);
	EXPECT_EQ(ActiveItemCount, MAXITEMS);

	// At MAXITEMS, spawning must cleanly return 0 with zero overflow.
	const int spawnedAtCap = SpawnSpBossSuperiorDrops(diablo, diablo.position.tile);
	EXPECT_EQ(spawnedAtCap, 0);
	EXPECT_EQ(ActiveItemCount, MAXITEMS);
}

} // namespace
} // namespace devilution
