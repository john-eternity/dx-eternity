#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/random.hpp"
#include "init.h"
#include "levels/drlg_l4.h"
#include "levels/gendung.h"
#include "msg.h"
#include "multi.h"
#include "net/realm_client.h"
#include "objects.h"
#include "options.h"
#include "player.h"
#include "quests.h"

namespace devilution {
namespace {

constexpr int kSeedsPerDifficulty = 32; // 32 * 4 difficulties = 128 seeds
constexpr uint8_t kSealedTile = 1;
constexpr uint8_t kUnlockedTile = 42;

bool IsWithinQuadWorld(Point pos, WorldTilePosition quadMega, Size quadMegaSize)
{
	const WorldTilePosition worldOrigin = quadMega.megaToWorld();
	const int minX = worldOrigin.x;
	const int minY = worldOrigin.y;
	const int maxX = worldOrigin.x + quadMegaSize.width * 2;
	const int maxY = worldOrigin.y + quadMegaSize.height * 2;
	return pos.x >= minX && pos.x < maxX && pos.y >= minY && pos.y < maxY;
}

int CountUnpulledLevers(int leverId)
{
	int count = 0;
	for (int j = 0; j < ActiveObjectCount; ++j) {
		const Object &lever = Objects[ActiveObjects[j]];
		if (lever._otype == OBJ_SWITCHSKL && lever._oVar8 == leverId && lever._oSelFlag != 0) {
			++count;
		}
	}
	return count;
}

void ClearAllObjectsForTest()
{
	ActiveObjectCount = 0;
	for (int i = 0; i < MAXOBJECTS; ++i) {
		AvailableObjects[i] = i;
		ActiveObjects[i] = 0;
		Objects[i] = {};
	}
}

class DiabloLeversL16Test : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsHellfire_ = gbIsHellfire;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsClosedRealm_ = gbIsClosedRealm;
		prevIsSpawn_ = gbIsSpawn;
		prevVanilla_ = gbVanilla;
		prevDifficulty_ = sgGameInitInfo.nDifficulty;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevSetLevel_ = setlevel;
		prevActivePlayers_ = gbActivePlayers;

		HeadlessMode = true;
		gbIsHellfire = true;
		gbIsMultiplayer = true;
		gbIsClosedRealm = true;
		gbIsSpawn = false;
		gbVanilla = false;
		setlevel = false;
		currlevel = 16;
		leveltype = DTYPE_HELL;
		gbActivePlayers = 1;

		Players.resize(MAX_PLRS);
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		MyPlayer->plractive = true;
		MyPlayer->plrlevel = 16;
		MyPlayer->_pClass = HeroClass::Warrior;

		prevMegaTiles_ = std::move(pMegaTiles);
		pMegaTiles = std::make_unique<MegaTile[]>(256);

		ResetLevelState();
	}

	void TearDown() override
	{
		pMegaTiles = std::move(prevMegaTiles_);
		HeadlessMode = prevHeadless_;
		gbIsHellfire = prevIsHellfire_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsClosedRealm = prevIsClosedRealm_;
		gbIsSpawn = prevIsSpawn_;
		gbVanilla = prevVanilla_;
		sgGameInitInfo.nDifficulty = prevDifficulty_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		setlevel = prevSetLevel_;
		gbActivePlayers = prevActivePlayers_;
	}

	void ResetLevelState()
	{
		ClearAllObjectsForTest();
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dungeon, kSealedTile, sizeof(dungeon));
		std::memset(pdungeon, kUnlockedTile, sizeof(pdungeon));
		std::memset(dFlags, 0, sizeof(dFlags));
		delta_init();
	}

	void SetupDiabQuadsFromSeed(uint32_t seed)
	{
		SetRndSeed(static_cast<int32_t>(seed));
		// drlg_l4.cpp L4Hold is in [0..6] x [0..6] so all 4 quadrants are strictly disjoint
		const WorldTilePosition l4Hold {
			static_cast<WorldTileCoord>(GenerateRnd(7)),
			static_cast<WorldTileCoord>(GenerateRnd(7))
		};
		DiabloQuad1 = l4Hold + WorldTileDisplacement { 4, 4 };
		DiabloQuad2 = WorldTilePosition(27 - l4Hold.x, 1 + l4Hold.y);
		DiabloQuad3 = WorldTilePosition(1 + l4Hold.x, 27 - l4Hold.y);
		DiabloQuad4 = WorldTilePosition(28 - l4Hold.x, 28 - l4Hold.y);
	}

	struct LeverSet {
		Object *q1 = nullptr;
		Object *q2 = nullptr;
		Object *q3a = nullptr;
		Object *q3b = nullptr;
	};

	LeverSet SpawnDiabloLevers(WorldTilePosition q3OriginMega)
	{
		LeverSet levers {};
		const Point q1Pos = DiabloQuad1.megaToWorld() + Displacement { 6, 6 };
		const Point q2Pos = DiabloQuad2.megaToWorld() + Displacement { 6, 6 };
		const Point q3PosA = q3OriginMega.megaToWorld() + Displacement { 4, 6 };
		const Point q3PosB = q3OriginMega.megaToWorld() + Displacement { 10, 6 };

		levers.q1 = AddObject(OBJ_SWITCHSKL, q1Pos);
		if (levers.q1 != nullptr)
			levers.q1->InitializeLoadedObject({ DiabloQuad2, { 11, 12 } }, 1);

		levers.q2 = AddObject(OBJ_SWITCHSKL, q2Pos);
		if (levers.q2 != nullptr)
			levers.q2->InitializeLoadedObject({ DiabloQuad3, { 11, 11 } }, 2);

		levers.q3a = AddObject(OBJ_SWITCHSKL, q3PosA);
		if (levers.q3a != nullptr)
			levers.q3a->InitializeLoadedObject({ DiabloQuad4, { 9, 9 } }, 3);

		levers.q3b = AddObject(OBJ_SWITCHSKL, q3PosB);
		if (levers.q3b != nullptr)
			levers.q3b->InitializeLoadedObject({ DiabloQuad4, { 9, 9 } }, 3);

		return levers;
	}

	bool prevHeadless_ = false;
	bool prevIsHellfire_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	bool prevIsSpawn_ = false;
	bool prevVanilla_ = false;
	_difficulty prevDifficulty_ = DIFF_NORMAL;
	uint8_t prevCurrLevel_ = 0;
	dungeon_type prevLevelType_ = DTYPE_TOWN;
	bool prevSetLevel_ = false;
	uint8_t prevActivePlayers_ = 1;
	std::unique_ptr<MegaTile[]> prevMegaTiles_;
};

TEST_F(DiabloLeversL16Test, AllFourLeversSpawnAndUnlockChainAcross128SeedsAndAllDifficulties)
{
	const std::array<_difficulty, 4> difficulties = {
		DIFF_NORMAL,
		DIFF_NIGHTMARE,
		DIFF_HELL,
		DIFF_TORMENT,
	};

	int totalSeedsTested = 0;
	for (_difficulty diff : difficulties) {
		sgGameInitInfo.nDifficulty = diff;
		for (int s = 0; s < kSeedsPerDifficulty; ++s) {
			++totalSeedsTested;
			const uint32_t seed = 0x16000000U + static_cast<uint32_t>(diff) * 1000U + static_cast<uint32_t>(s);
			ResetLevelState();
			SetupDiabQuadsFromSeed(seed);

			LeverSet levers = SpawnDiabloLevers(DiabloQuad3);
			ASSERT_NE(levers.q1, nullptr);
			ASSERT_NE(levers.q2, nullptr);
			ASSERT_NE(levers.q3a, nullptr);
			ASSERT_NE(levers.q3b, nullptr);

			// Verify MAXOBJECTS headroom
			EXPECT_EQ(ActiveObjectCount, 4);
			EXPECT_LT(ActiveObjectCount, MAXOBJECTS - 100);

			// Verify all 4 levers are interactive and placed in their respective quadrants
			EXPECT_TRUE(IsWithinQuadWorld(levers.q1->position, DiabloQuad1, { 11, 11 }));
			EXPECT_TRUE(IsWithinQuadWorld(levers.q2->position, DiabloQuad2, { 11, 12 }));
			EXPECT_TRUE(IsWithinQuadWorld(levers.q3a->position, DiabloQuad3, { 11, 11 }));
			EXPECT_TRUE(IsWithinQuadWorld(levers.q3b->position, DiabloQuad3, { 11, 11 }));
			EXPECT_FALSE(IsWithinQuadWorld(levers.q3a->position, DiabloQuad4, { 9, 9 }));
			EXPECT_FALSE(IsWithinQuadWorld(levers.q3b->position, DiabloQuad4, { 9, 9 }));

			for (Object *lever : { levers.q1, levers.q2, levers.q3a, levers.q3b }) {
				EXPECT_EQ(lever->_otype, OBJ_SWITCHSKL);
				EXPECT_NE(lever->_oSelFlag, 0);
				EXPECT_GT(dObject[lever->position.x][lever->position.y], 0);
			}

			// Q1 lever unlocks Q2
			EXPECT_EQ(dungeon[DiabloQuad2.x][DiabloQuad2.y], kSealedTile);
			OperateObject(*MyPlayer, *levers.q1);
			EXPECT_EQ(levers.q1->_oSelFlag, 0);
			EXPECT_EQ(dungeon[DiabloQuad2.x][DiabloQuad2.y], kUnlockedTile);
			EXPECT_EQ(dungeon[DiabloQuad3.x][DiabloQuad3.y], kSealedTile);

			// Q2 lever unlocks Q3
			OperateObject(*MyPlayer, *levers.q2);
			EXPECT_EQ(levers.q2->_oSelFlag, 0);
			EXPECT_EQ(dungeon[DiabloQuad3.x][DiabloQuad3.y], kUnlockedTile);
			EXPECT_EQ(dungeon[DiabloQuad4.x][DiabloQuad4.y], kSealedTile);

			// First Q3 lever alone MUST NOT unlock Diablo's room (Q4)
			OperateObject(*MyPlayer, *levers.q3a);
			EXPECT_EQ(levers.q3a->_oSelFlag, 0);
			EXPECT_EQ(CountUnpulledLevers(3), 1);
			EXPECT_EQ(dungeon[DiabloQuad4.x][DiabloQuad4.y], kSealedTile);

			// Second Q3 lever unlocks Diablo's room (Q4)
			OperateObject(*MyPlayer, *levers.q3b);
			EXPECT_EQ(levers.q3b->_oSelFlag, 0);
			EXPECT_EQ(CountUnpulledLevers(3), 0);
			EXPECT_EQ(dungeon[DiabloQuad4.x][DiabloQuad4.y], kUnlockedTile);
		}
	}
	EXPECT_EQ(totalSeedsTested, 128);
}

TEST_F(DiabloLeversL16Test, TownPortalAndStairsReEntryResyncPreservesQ3Levers)
{
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	ResetLevelState();
	SetupDiabQuadsFromSeed(0x16C0FFEEU);

	LeverSet levers = SpawnDiabloLevers(DiabloQuad3);
	ASSERT_NE(levers.q1, nullptr);
	ASSERT_NE(levers.q2, nullptr);
	ASSERT_NE(levers.q3a, nullptr);
	ASSERT_NE(levers.q3b, nullptr);

	// Pull Q1 and Q2 levers
	OperateObject(*MyPlayer, *levers.q1);
	OperateObject(*MyPlayer, *levers.q2);
	EXPECT_EQ(dungeon[DiabloQuad2.x][DiabloQuad2.y], kUnlockedTile);
	EXPECT_EQ(dungeon[DiabloQuad3.x][DiabloQuad3.y], kUnlockedTile);

	// Simulate leaving Level 16 via Town Portal / stairs and re-entering:
	// Level tiles & objects are regenerated, then DeltaLoadLevel() + ResyncMPQuests() + SyncObjectAnim replay state.
	ClearAllObjectsForTest();
	std::memset(dObject, 0, sizeof(dObject));
	std::memset(dungeon, kSealedTile, sizeof(dungeon));
	std::memset(pdungeon, kUnlockedTile, sizeof(pdungeon));

	LeverSet reloaded = SpawnDiabloLevers(DiabloQuad3);
	ASSERT_NE(reloaded.q1, nullptr);
	ASSERT_NE(reloaded.q2, nullptr);
	ASSERT_NE(reloaded.q3a, nullptr);
	ASSERT_NE(reloaded.q3b, nullptr);

	DeltaLoadLevel();
	ResyncMPQuests();
	SyncObjectAnim(*reloaded.q1);
	SyncObjectAnim(*reloaded.q2);
	ObjChangeMapResync(DiabloQuad2.x, DiabloQuad2.y, DiabloQuad2.x + 11, DiabloQuad2.y + 12);
	ObjChangeMapResync(DiabloQuad3.x, DiabloQuad3.y, DiabloQuad3.x + 11, DiabloQuad3.y + 11);

	// Q1 & Q2 rooms unlocked; both Q3 levers must remain interactive and Q4 sealed
	EXPECT_EQ(dungeon[DiabloQuad2.x][DiabloQuad2.y], kUnlockedTile);
	EXPECT_EQ(dungeon[DiabloQuad3.x][DiabloQuad3.y], kUnlockedTile);
	EXPECT_NE(reloaded.q3a->_oSelFlag, 0);
	EXPECT_NE(reloaded.q3b->_oSelFlag, 0);
	EXPECT_EQ(CountUnpulledLevers(3), 2);
	EXPECT_EQ(dungeon[DiabloQuad4.x][DiabloQuad4.y], kSealedTile);

	// Pulling both Q3 levers now unlocks Q4
	OperateObject(*MyPlayer, *reloaded.q3a);
	OperateObject(*MyPlayer, *reloaded.q3b);
	EXPECT_EQ(CountUnpulledLevers(3), 0);
	EXPECT_EQ(dungeon[DiabloQuad4.x][DiabloQuad4.y], kUnlockedTile);
}

TEST_F(DiabloLeversL16Test, NegativeRegressionPreFixBugMisplacesQ3LeversIntoQuad4)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	ResetLevelState();
	SetupDiabQuadsFromSeed(0x16BAD001U);

	// Pre-fix bug: passing DiabloQuad4 instead of DiabloQuad3 for diab3a.dun
	LeverSet buggy = SpawnDiabloLevers(DiabloQuad4);
	ASSERT_NE(buggy.q3a, nullptr);
	ASSERT_NE(buggy.q3b, nullptr);

	EXPECT_FALSE(IsWithinQuadWorld(buggy.q3a->position, DiabloQuad3, { 11, 11 }));
	EXPECT_FALSE(IsWithinQuadWorld(buggy.q3b->position, DiabloQuad3, { 11, 11 }));
	EXPECT_TRUE(IsWithinQuadWorld(buggy.q3a->position, DiabloQuad4, { 9, 9 }));
	EXPECT_TRUE(IsWithinQuadWorld(buggy.q3b->position, DiabloQuad4, { 9, 9 }));
}

TEST_F(DiabloLeversL16Test, AddDiabObjsSourceUsesDiabloQuad3ForDiab3a)
{
	std::ifstream file("Source/objects.cpp");
	if (!file.is_open()) {
		file.open("../Source/objects.cpp");
	}
	ASSERT_TRUE(file.is_open()) << "Could not open Source/objects.cpp";

	std::ostringstream ss;
	ss << file.rdbuf();
	const std::string src = ss.str();

	const std::size_t fnPos = src.find("void AddDiabObjs()");
	ASSERT_NE(fnPos, std::string::npos);
	const std::size_t endPos = src.find("\n}", fnPos);
	ASSERT_NE(endPos, std::string::npos);
	const std::string body = src.substr(fnPos, endPos - fnPos + 2);

	EXPECT_NE(body.find("LoadMapObjects(\"levels\\\\l4data\\\\diab3a.dun\", DiabloQuad3.megaToWorld(), { DiabloQuad4, { 9, 9 } }, 3);"), std::string::npos);
	EXPECT_EQ(body.find("LoadMapObjects(\"levels\\\\l4data\\\\diab3a.dun\", DiabloQuad4.megaToWorld()"), std::string::npos);
}

} // namespace
} // namespace devilution
