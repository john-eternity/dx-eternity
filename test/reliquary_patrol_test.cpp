#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#include <gtest/gtest.h>

#include "control.h"
#include "cursor.h"
#include "diablo.h"
#include "engine/palette.h"
#include "engine/trn.hpp"
#include "init.h"
#include "levels/gendung.h"
#include "levels/reliquary_patrol.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "misdat.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "objects.h"
#include "player.h"
#include "portal.h"

namespace devilution {
namespace {

int TestChebyshev(Point a, Point b)
{
	return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

class ReliquaryPatrolTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsClosedRealm_ = gbIsClosedRealm;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevSetLevel_ = setlevel;
		prevViewPos_ = ViewPosition;
		prevReturnPortalPos_ = ReliquaryReturnPortalPos;

		HeadlessMode = true;
		gbIsMultiplayer = false;
		gbIsClosedRealm = false;
		setlevel = false;
		currlevel = kReliquaryLevel1;
		leveltype = DTYPE_CATHEDRAL;

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		CreatePlayer(*MyPlayer, HeroClass::Warrior);
		MyPlayer->plractive = true;
		MyPlayer->plrlevel = kReliquaryLevel1;
		MyPlayer->_pHitPoints = 200 << 6;
		MyPlayer->_pMaxHP = 200 << 6;
		MyPlayer->position.tile = { 20, 20 };
		MyPlayer->position.future = { 20, 20 };
		MyPlayer->position.old = { 20, 20 };

		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		ResetReliquaryPatrols();

		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dTransVal, 1, sizeof(dTransVal));
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[2] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;

		// Build a 60x60 open walkable floor arena at [16..76, 16..76], surrounded by solid walls.
		for (int y = 0; y < MAXDUNY; ++y) {
			for (int x = 0; x < MAXDUNX; ++x) {
				const bool inside = (x >= 18 && x <= 74 && y >= 18 && y <= 74);
				dPiece[x][y] = inside ? 1 : 2;
			}
		}

		// Place entrance/stairs/portal anchors in the NW corner so the rest of the arena is >= 8 away.
		ViewPosition = { 21, 21 };
		ReliquaryReturnPortalPos = { 20, 20 };
		numtrigs = 2;
		trigs[0].position = ReliquaryReturnPortalPos;
		trigs[0]._tmsg = WM_DIABTWARPUP;
		trigs[0]._tlvl = 0;
		trigs[1].position = { 24, 24 };
		trigs[1]._tmsg = WM_DIABNEXTLVL;
		trigs[1]._tlvl = kReliquaryLevel2;

		// Clear objects.
		ActiveObjectCount = 0;
		for (auto &obj : Objects) {
			obj = {};
		}
	}

	void TearDown() override
	{
		ResetReliquaryPatrols();
		HeadlessMode = prevHeadless_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsClosedRealm = prevIsClosedRealm_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		setlevel = prevSetLevel_;
		ViewPosition = prevViewPos_;
		ReliquaryReturnPortalPos = prevReturnPortalPos_;
	}

	int SpawnTestMonster(Point pos, bool canOpenDoor)
	{
		if (LevelMonsterTypeCount == 0) {
			LevelMonsterTypes[0].type = MT_XSKELAX;
			LevelMonsterTypes[0].data = &MonstersData[MT_XSKELAX];
			LevelMonsterTypes[0].placeFlags = PLACE_SCATTER;
			LevelMonsterTypeCount = 1;
		}
		Monster *m = AddMonster(pos, Direction::South, 0, true);
		EXPECT_NE(m, nullptr);
		if (m == nullptr)
			return -1;
		m->hitPoints = 100 << 6;
		m->maxHitPoints = 100 << 6;
		m->mode = MonsterMode::Stand;
		if (canOpenDoor)
			m->flags |= MFLAG_CAN_OPEN_DOOR;
		else
			m->flags &= ~MFLAG_CAN_OPEN_DOOR;
		return static_cast<int>(m->getId());
	}

	int PlaceClosedDoor(Point pos)
	{
		const int idx = ActiveObjectCount;
		ActiveObjects[ActiveObjectCount++] = static_cast<int8_t>(idx);
		Object &door = Objects[idx];
		door = {};
		door._otype = OBJ_L1LDOOR;
		door.position = pos;
		door._oDoorFlag = true;
		door._oSolidFlag = true;
		door._oVar4 = 0;
		dObject[pos.x][pos.y] = static_cast<int8_t>(idx + 1);
		return idx;
	}

	void AdvanceWalkingMonstersOneTick()
	{
		// Complete Walk() transitions deterministically in headless tests without requiring full sprite frames.
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const int mId = ActiveMonsters[i];
			Monster &m = Monsters[static_cast<size_t>(mId)];
			if (m.mode == MonsterMode::MoveNorthwards
			    || m.mode == MonsterMode::MoveSouthwards
			    || m.mode == MonsterMode::MoveSideways) {
				const Point dest = m.position.future;
				M_ClearSquares(m);
				m.position.tile = dest;
				m.position.old = dest;
				m.position.future = dest;
				dMonster[dest.x][dest.y] = static_cast<int16_t>(mId + 1);
				M_StartStand(m, m.direction);
			}
		}
	}

	struct SimSnapshot {
		std::vector<Point> positions;
		std::vector<uint8_t> waypoints;
		std::vector<uint32_t> laps;
	};

	SimSnapshot Run5000TickPatrolSim(uint32_t seed)
	{
		SetUp();

		// Move player to town level so no LOS aggro occurs during the 5,000-tick patrol simulation.
		MyPlayer->plrlevel = 0;

		// Place closed doors adjacent to patrol routes to verify 0 door opens.
		const int door1 = PlaceClosedDoor({ 42, 39 });
		const int door2 = PlaceClosedDoor({ 56, 51 });

		// Spawn 6 monsters (enough for 2 squads of 2-3 monsters each), some with MFLAG_CAN_OPEN_DOOR set.
		std::vector<int> ids;
		for (int i = 0; i < 6; ++i) {
			ids.push_back(SpawnTestMonster({ 65 + (i % 3) * 2, 65 + (i / 3) * 2 }, (i % 2) == 0));
		}

		// Define 2 closed-loop patrol routes well outside the Chebyshev >= 8 stair/portal exclusion zone.
		std::array<PatrolRoute, 2> routes {};
		routes[0].waypoints[0] = { 40, 40 };
		routes[0].waypoints[1] = { 46, 40 };
		routes[0].waypoints[2] = { 46, 46 };
		routes[0].waypoints[3] = { 40, 46 };
		routes[0].waypointCount = 4;

		routes[1].waypoints[0] = { 54, 52 };
		routes[1].waypoints[1] = { 60, 52 };
		routes[1].waypoints[2] = { 60, 58 };
		routes[1].waypoints[3] = { 54, 58 };
		routes[1].waypointCount = 4;

		InitReliquaryPatrols(routes, seed);
		EXPECT_EQ(GetActiveReliquaryPatrolRouteCount(), 2U);

		int exclusionIntrusions = 0;
		int doorOpens = 0;

		for (int tick = 0; tick < 5000; ++tick) {
			ProcessReliquaryPatrols();
			AdvanceWalkingMonstersOneTick();

			for (int mId : ids) {
				if (!IsMonsterPatrolling(mId))
					continue;
				const Point pos = Monsters[static_cast<size_t>(mId)].position.tile;
				if (TestChebyshev(pos, ViewPosition) < kPatrolStairPortalExclusionCheb
				    || TestChebyshev(pos, ReliquaryReturnPortalPos) < kPatrolStairPortalExclusionCheb
				    || TestChebyshev(pos, trigs[0].position) < kPatrolStairPortalExclusionCheb
				    || TestChebyshev(pos, trigs[1].position) < kPatrolStairPortalExclusionCheb) {
					exclusionIntrusions++;
				}
			}
			if (!Objects[door1]._oSolidFlag || Objects[door1]._oVar4 != 0
			    || !Objects[door2]._oSolidFlag || Objects[door2]._oVar4 != 0) {
				doorOpens++;
			}
		}

		EXPECT_EQ(exclusionIntrusions, 0);
		EXPECT_EQ(doorOpens, 0);

		SimSnapshot snap;
		int leaderCount = 0;
		for (int mId : ids) {
			const PatrolState &st = gPatrolStates[static_cast<size_t>(mId)];
			snap.positions.push_back(Monsters[static_cast<size_t>(mId)].position.tile);
			snap.waypoints.push_back(st.waypointIdx);
			snap.laps.push_back(st.completedLaps);
			if (st.active && st.isLeader) {
				leaderCount++;
				EXPECT_GE(st.completedLaps, 2U) << "Leader monster " << mId << " deadlocked or failed to complete laps";
			}
		}
		EXPECT_EQ(leaderCount, 2);
		return snap;
	}

	bool prevHeadless_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	uint8_t prevCurrLevel_ = 0;
	dungeon_type prevLevelType_ = DTYPE_TOWN;
	bool prevSetLevel_ = false;
	Point prevViewPos_ {};
	Point prevReturnPortalPos_ {};
};

TEST_F(ReliquaryPatrolTest, PatrolLockstep5000TicksNoIntrusionsNoDoorsNoDeadlocks)
{
	constexpr uint32_t kSeed = 0x52454C51U;
	const SimSnapshot runA = Run5000TickPatrolSim(kSeed);
	const SimSnapshot runB = Run5000TickPatrolSim(kSeed);

	ASSERT_EQ(runA.positions.size(), runB.positions.size());
	for (size_t i = 0; i < runA.positions.size(); ++i) {
		EXPECT_EQ(runA.positions[i], runB.positions[i]) << "Determinism mismatch at monster " << i;
		EXPECT_EQ(runA.waypoints[i], runB.waypoints[i]) << "Waypoint mismatch at monster " << i;
		EXPECT_EQ(runA.laps[i], runB.laps[i]) << "Lap count mismatch at monster " << i;
	}
}

TEST_F(ReliquaryPatrolTest, OneWayCoAggroOnDamageDeterministicTieBreak)
{
	// Spawn 3 monsters for a single squad (1 Leader + 2 Escorts).
	const int m0 = SpawnTestMonster({ 60, 60 }, true);
	const int m1 = SpawnTestMonster({ 62, 60 }, true);
	const int m2 = SpawnTestMonster({ 64, 60 }, false);

	std::array<PatrolRoute, 1> routes {};
	routes[0].waypoints[0] = { 44, 44 };
	routes[0].waypoints[1] = { 50, 44 };
	routes[0].waypoints[2] = { 50, 50 };
	routes[0].waypoints[3] = { 44, 50 };
	routes[0].waypointCount = 4;

	InitReliquaryPatrols(routes, 0x00000001U);

	// Identify active squad members (guaranteed >= 2: 1 Leader + >= 1 Escort).
	std::vector<int> squadMembers;
	int escortId = -1;
	for (int id : { m0, m1, m2 }) {
		if (IsMonsterPatrolling(id)) {
			squadMembers.push_back(id);
			if (!gPatrolStates[static_cast<size_t>(id)].isLeader)
				escortId = id;
		}
	}
	ASSERT_GE(squadMembers.size(), 2U);
	ASSERT_GE(escortId, 0);

	// Place Players[1] and Players[2] at EQUAL Chebyshev distance from the escort,
	// with Players[0] further away -> deterministic tie-break must pick Players[1] (lowest index among tied nearest).
	const Point escortPos = Monsters[static_cast<size_t>(escortId)].position.tile;
	Players[0].plractive = true;
	Players[0].plrlevel = kReliquaryLevel1;
	Players[0]._pHitPoints = 200 << 6;
	Players[0].position.tile = escortPos + Displacement { 12, 0 };
	Players[0].position.future = Players[0].position.tile;

	Players[1].plractive = true;
	Players[1].plrlevel = kReliquaryLevel1;
	Players[1]._pHitPoints = 200 << 6;
	Players[1].position.tile = escortPos + Displacement { 5, 0 };
	Players[1].position.future = Players[1].position.tile;

	Players[2].plractive = true;
	Players[2].plrlevel = kReliquaryLevel1;
	Players[2]._pHitPoints = 200 << 6;
	Players[2].position.tile = escortPos + Displacement { -5, 0 };
	Players[2].position.future = Players[2].position.tile;

	// Deal 1 HP damage to the Escort via M_StartHit -> must broadcast co-aggro to ALL squad members.
	M_StartHit(Monsters[static_cast<size_t>(escortId)], Players[2], 1 << 6, false);

	for (int id : squadMembers) {
		EXPECT_FALSE(IsMonsterPatrolling(id)) << "Member " << id << " must release from patrol on co-aggro";
		EXPECT_EQ(Monsters[static_cast<size_t>(id)].activeForTicks, UINT8_MAX);
		EXPECT_EQ(Monsters[static_cast<size_t>(id)].enemy, 1U)
		    << "Deterministic tie-break must choose lowest Players[] index among equidistant players";
	}

	// Run 200 more ticks with players moved away -> squad must NEVER revert to patrol.
	for (auto &plr : Players) {
		plr.plrlevel = 0;
	}
	for (int tick = 0; tick < 200; ++tick) {
		ProcessReliquaryPatrols();
	}
	for (int id : squadMembers) {
		EXPECT_FALSE(IsMonsterPatrolling(id)) << "One-way handoff violated: member " << id << " reverted to patrol";
	}
}

TEST_F(ReliquaryPatrolTest, OneWayCoAggroOnLineOfSight)
{
	const int m0 = SpawnTestMonster({ 60, 60 }, false);
	const int m1 = SpawnTestMonster({ 62, 60 }, false);

	std::array<PatrolRoute, 1> routes {};
	routes[0].waypoints[0] = { 48, 48 };
	routes[0].waypoints[1] = { 54, 48 };
	routes[0].waypointCount = 2;

	InitReliquaryPatrols(routes, 0xABCDEF01U);
	ASSERT_TRUE(IsMonsterPatrolling(m0));
	ASSERT_TRUE(IsMonsterPatrolling(m1));

	// Place Players[0] within clear LOS (Chebyshev distance 6 <= 10) of Leader m0.
	const Point leaderPos = Monsters[static_cast<size_t>(m0)].position.tile;
	Players[0].plractive = true;
	Players[0].plrlevel = kReliquaryLevel1;
	Players[0]._pHitPoints = 200 << 6;
	Players[0].position.tile = leaderPos + Displacement { 6, 0 };
	Players[0].position.future = Players[0].position.tile;

	ProcessReliquaryPatrols();

	EXPECT_FALSE(IsMonsterPatrolling(m0));
	EXPECT_FALSE(IsMonsterPatrolling(m1));
	EXPECT_EQ(Monsters[static_cast<size_t>(m0)].enemy, 0U);
	EXPECT_EQ(Monsters[static_cast<size_t>(m1)].enemy, 0U);
}

TEST_F(ReliquaryPatrolTest, ReliquaryPaletteZeroPlumAndSharedRangeUntouched)
{
	std::array<SDL_Color, 256> pal {};
	for (size_t i = 0; i < 256; ++i) {
		pal[i].r = static_cast<Uint8>((i * 7U + 13U) & 0xFFU);
		pal[i].g = static_cast<Uint8>((i * 11U + 29U) & 0xFFU);
		pal[i].b = static_cast<Uint8>((i * 17U + 43U) & 0xFFU);
	}
	const std::array<SDL_Color, 256> original = pal;

	for (int lvl : { kReliquaryLevel1, kReliquaryLevel2 }) {
		std::array<SDL_Color, 256> pal = original;
		BuildReliquaryPalette(pal, lvl);

		// Index 0 must remain pure black.
		EXPECT_EQ(pal[0].r, 0);
		EXPECT_EQ(pal[0].g, 0);
		EXPECT_EQ(pal[0].b, 0);

		// Shared UI/HUD/monster/item/blood/gold range (128..255) must be 100% untouched.
		for (size_t i = 128; i < 256; ++i) {
			EXPECT_EQ(pal[i].r, original[i].r) << "Shared palette R modified at index " << i;
			EXPECT_EQ(pal[i].g, original[i].g) << "Shared palette G modified at index " << i;
			EXPECT_EQ(pal[i].b, original[i].b) << "Shared palette B modified at index " << i;
		}

		// Dungeon range (1..127): strict zero-plum / zero-magenta (R >= G >= B).
		for (size_t i = 1; i < 128; ++i) {
			EXPECT_GE(pal[i].r, pal[i].g) << "R < G at index " << i << " lvl " << lvl;
			EXPECT_GE(pal[i].g, pal[i].b) << "G < B (plum/magenta drift!) at index " << i << " lvl " << lvl;
			if (lvl == kReliquaryLevel1 && (i % 16U) <= 12U) {
				EXPECT_GE(static_cast<int>(pal[i].r), static_cast<int>(pal[i].b) + 6)
				    << "L1 Brick midtone/highlight R >= B + 6 violated at index " << i;
			}
		}
	}
}

TEST_F(ReliquaryPatrolTest, GoldenPortalsNeverTouchPlayerPortalsArray)
{
	// Verify level routing & asset predicate for Reliquary 17-18.
	EXPECT_TRUE(IsReliquaryLevel(kReliquaryLevel1));
	EXPECT_TRUE(IsReliquaryLevel(kReliquaryLevel2));
	EXPECT_FALSE(IsReliquaryLevel(1));
	EXPECT_FALSE(IsReliquaryLevel(16));
	EXPECT_FALSE(IsReliquaryLevel(19));
	EXPECT_FALSE(IsReliquaryLevel(21));
	EXPECT_EQ(GetLevelType(kReliquaryLevel1), DTYPE_CATHEDRAL);
	EXPECT_EQ(GetLevelType(kReliquaryLevel2), DTYPE_CATHEDRAL);
	EXPECT_TRUE(HasCryptHiveAssets(kReliquaryLevel1));
	EXPECT_TRUE(HasCryptHiveAssets(kReliquaryLevel2));

	// Snapshot Portals[0..MAXPORTAL-1] with sentinel values.
	for (size_t i = 0; i < MAXPORTAL; ++i) {
		Portals[i].open = false;
		Portals[i].position = { static_cast<int>(10 + i), static_cast<int>(20 + i) };
		Portals[i].level = static_cast<int>(i + 1);
	}

	// Single Player Tristram: Golden Portal trigger must be open next to Adria's shack.
	gbIsClosedRealm = false;
	currlevel = 0;
	leveltype = DTYPE_TOWN;
#ifdef DX_DEV_CHEATS
	EXPECT_TRUE(IsReliquaryPortalOpenInTown());
	InitTownTriggers();

	bool foundTownGoldenTrigger = false;
	for (int i = 0; i < numtrigs; ++i) {
		if (trigs[i].position == kTristramReliquaryPortalPos
		    && trigs[i]._tmsg == WM_DIABTOWNWARP
		    && trigs[i]._tlvl == kReliquaryLevel1) {
			foundTownGoldenTrigger = true;
			break;
		}
	}
	EXPECT_TRUE(foundTownGoldenTrigger);
#else
	EXPECT_FALSE(IsReliquaryPortalOpenInTown());
#endif

	// Closed Realm guard: must NOT expose Tristram Golden Portal on Closed Realm.
	gbIsClosedRealm = true;
	EXPECT_FALSE(IsReliquaryPortalOpenInTown());
	InitTownTriggers();
	for (int i = 0; i < numtrigs; ++i) {
		EXPECT_FALSE(trigs[i].position == kTristramReliquaryPortalPos && trigs[i]._tlvl == kReliquaryLevel1);
	}
	gbIsClosedRealm = false;

	// Reliquary L1 return portal trigger must warp back to Tristram (WM_DIABTWARPUP, _tlvl = 0).
	currlevel = kReliquaryLevel1;
	leveltype = DTYPE_CATHEDRAL;
	ReliquaryReturnPortalPos = { 30, 30 };
	InitL1Triggers();
	bool foundReturnTrigger = false;
	for (int i = 0; i < numtrigs; ++i) {
		if (trigs[i].position == ReliquaryReturnPortalPos
		    && trigs[i]._tmsg == WM_DIABTWARPUP
		    && trigs[i]._tlvl == 0) {
			foundReturnTrigger = true;
			break;
		}
	}
	EXPECT_TRUE(foundReturnTrigger);

	// Verify Portals[0..MAXPORTAL-1] is 100% untouched.
	for (size_t i = 0; i < MAXPORTAL; ++i) {
		EXPECT_FALSE(Portals[i].open);
		EXPECT_EQ(Portals[i].position, (Point { static_cast<int>(10 + i), static_cast<int>(20 + i) }));
		EXPECT_EQ(Portals[i].level, static_cast<int>(i + 1));
	}

	// Verify procedural Golden Portal TRN preserves 0, 255, and 1..127 while remapping portal blue ramps to gold.
	const uint8_t *trn = GetReliquaryGoldenPortalTRN();
	ASSERT_NE(trn, nullptr);
	EXPECT_EQ(trn[0], 0);
	EXPECT_EQ(trn[255], 0);
	for (int i = 1; i < 128; ++i) {
		EXPECT_EQ(trn[i], i);
	}
	EXPECT_EQ(trn[PAL8_BLUE + 0], PAL8_YELLOW + 0);
	EXPECT_EQ(trn[PAL16_BLUE + 0], PAL16_YELLOW + 0);
}

TEST_F(ReliquaryPatrolTest, StandardMultiplayerReliquaryLifecycleAndCounselorExclusion)
{
	gbIsMultiplayer = true;
	gbIsClosedRealm = false;
	const bool prevHellfire = gbIsHellfire;
	gbIsHellfire = false;

	// Snapshot Portals[] to ensure zero mutation across MP transitions.
	for (size_t i = 0; i < MAXPORTAL; ++i) {
		Portals[i].open = false;
		Portals[i].level = static_cast<int>(i + 1);
	}

	// 1. Tristram Golden Portal open in standard MP (non-Closed Realm).
	currlevel = 0;
	leveltype = DTYPE_TOWN;
#ifdef DX_DEV_CHEATS
	EXPECT_TRUE(IsReliquaryPortalOpenInTown());
	InitTownTriggers();
	bool foundTownWarp = false;
	for (int i = 0; i < numtrigs; ++i) {
		if (trigs[i].position == kTristramReliquaryPortalPos
		    && trigs[i]._tmsg == WM_DIABTOWNWARP
		    && trigs[i]._tlvl == kReliquaryLevel1) {
			foundTownWarp = true;
			break;
		}
	}
	EXPECT_TRUE(foundTownWarp);
#else
	EXPECT_FALSE(IsReliquaryPortalOpenInTown());
#endif

	// 2. Reliquary L1 (17) & L2 (18) GetLevelMTypes must never leak Hellfire Hive monsters.
	for (int lvl : { kReliquaryLevel1, kReliquaryLevel2 }) {
		currlevel = static_cast<uint8_t>(lvl);
		leveltype = DTYPE_CATHEDRAL;
		InitLevelMonsters();
		GetLevelMTypes();
		EXPECT_GT(LevelMonsterTypeCount, 1U);
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			const _monster_id mt = LevelMonsterTypes[i].type;
			EXPECT_FALSE(IsAnyOf(mt, MT_HORKSPWN, MT_HORKDMN, MT_STINGER, MT_HELLBOAR, MT_PSYCHORB, MT_ARACHNON, MT_FELLTWIN, MT_DEFILER))
			    << "Hellfire Hive monster leaked onto Reliquary lvl " << lvl;
		}
	}

	// 3. Reliquary L1 patrol init must strictly exclude teleport-only casters (Counselor/Magistrate/Cabalist)
	//    that lack MonsterGraphic::Walk sprites, while enrolling walking monsters cleanly.
	currlevel = kReliquaryLevel1;
	leveltype = DTYPE_CATHEDRAL;
	InitLevelMonsters();
	LevelMonsterTypes[0].type = MT_GOLEM;
	LevelMonsterTypes[0].data = &MonstersData[MT_GOLEM];
	LevelMonsterTypes[0].placeFlags = PLACE_SPECIAL;
	LevelMonsterTypes[1].type = MT_COUNSLR;
	LevelMonsterTypes[1].data = &MonstersData[MT_COUNSLR];
	LevelMonsterTypes[1].placeFlags = PLACE_SCATTER;
	LevelMonsterTypes[2].type = MT_MAGISTR;
	LevelMonsterTypes[2].data = &MonstersData[MT_MAGISTR];
	LevelMonsterTypes[2].placeFlags = PLACE_SCATTER;
	LevelMonsterTypes[3].type = MT_NBLACK;
	LevelMonsterTypes[3].data = &MonstersData[MT_NBLACK];
	LevelMonsterTypes[3].placeFlags = PLACE_SCATTER;
	LevelMonsterTypeCount = 4;

	Monster *dormantGolem = AddMonster(Point { 1, 0 }, Direction::South, 0, false);
	Monster *counslr = AddMonster({ 58, 58 }, Direction::South, 1, true);
	Monster *magistr = AddMonster({ 60, 58 }, Direction::South, 2, true);
	Monster *knight0 = AddMonster({ 62, 58 }, Direction::South, 3, true);
	Monster *knight1 = AddMonster({ 64, 58 }, Direction::South, 3, true);
	Monster *knight2 = AddMonster({ 66, 58 }, Direction::South, 3, true);
	ASSERT_NE(dormantGolem, nullptr);
	ASSERT_NE(counslr, nullptr);
	ASSERT_NE(magistr, nullptr);
	ASSERT_NE(knight0, nullptr);
	ASSERT_NE(knight1, nullptr);
	ASSERT_NE(knight2, nullptr);
	for (Monster *m : { dormantGolem, counslr, magistr, knight0, knight1, knight2 }) {
		m->hitPoints = 100 << 6;
		m->maxHitPoints = 100 << 6;
		m->mode = MonsterMode::Stand;
	}

	MyPlayer->plrlevel = 0; // keep player out of LOS during patrol tick check
	InitReliquaryFloorPatrols(0xBEEF1234U);

	EXPECT_FALSE(IsMonsterPatrolling(dormantGolem->getId())) << "Dormant GolemHoldingCell slot must never be enrolled in patrol";
	EXPECT_EQ(dormantGolem->position.tile, (Point { 1, 0 }));
	EXPECT_FALSE(IsMonsterPatrolling(counslr->getId())) << "Teleport-only Counselor must never be enrolled in patrol";
	EXPECT_FALSE(IsMonsterPatrolling(magistr->getId())) << "Teleport-only Magistrate must never be enrolled in patrol";
	int patrollingKnights = 0;
	for (Monster *m : { knight0, knight1, knight2 }) {
		if (IsMonsterPatrolling(m->getId()))
			patrollingKnights++;
	}
	EXPECT_GE(patrollingKnights, 2);

	for (int tick = 0; tick < 250; ++tick) {
		ProcessReliquaryPatrols();
		AdvanceWalkingMonstersOneTick();
	}
	EXPECT_FALSE(IsMonsterPatrolling(counslr->getId()));
	EXPECT_FALSE(IsMonsterPatrolling(magistr->getId()));

	// 4. Return warp 17 -> 0 via WM_DIABTWARPUP must not shift negative or corrupt pTownWarps.
	MyPlayer->plrlevel = kReliquaryLevel1;
	const uint8_t prevWarps = MyPlayer->pTownWarps;
	StartNewLvl(*MyPlayer, WM_DIABTWARPUP, 0);
	EXPECT_EQ(MyPlayer->pTownWarps, prevWarps);
	EXPECT_EQ(MyPlayer->plrlevel, 0);

	// 5. Portals[] remains 100% untouched.
	for (size_t i = 0; i < MAXPORTAL; ++i) {
		EXPECT_FALSE(Portals[i].open);
		EXPECT_EQ(Portals[i].level, static_cast<int>(i + 1));
	}

	gbIsHellfire = prevHellfire;
}

TEST_F(ReliquaryPatrolTest, GoldenPortalSteadyVortexAndSmoothEdgeFadeTRN)
{
	// Steady continuous open swirling vortex is direction 1 (direction 0 is one-shot open/close).
	EXPECT_EQ(kReliquaryGoldenPortalAnimDir, 1U);
	const MissileFileData &portalData = GetMissileSpriteData(MissileGraphicID::TownPortal);
	EXPECT_EQ(portalData.animLen(kReliquaryGoldenPortalAnimDir), 16U);
	EXPECT_EQ(portalData.animDelay(kReliquaryGoldenPortalAnimDir), 1U);

	const uint8_t *trn = GetReliquaryGoldenPortalTRN();
	ASSERT_NE(trn, nullptr);
	EXPECT_EQ(trn[0], 0);
	EXPECT_EQ(trn[255], 0);
	for (int i = 1; i < 128; ++i) {
		EXPECT_EQ(trn[i], i);
	}

	// Verify PAL8_BLUE (128..135) maps strictly monotonically from blazing pale-gold core
	// down to dark amber/bronze outer edge (206, 207) with zero unmapped blue indices.
	constexpr std::array<uint8_t, 8> kExpectedCore = { 144, 145, 192, 195, 199, 203, 206, 207 };
	for (size_t i = 0; i < kExpectedCore.size(); ++i) {
		EXPECT_EQ(trn[PAL8_BLUE + i], kExpectedCore[i]) << "Mismatch at PAL8_BLUE+" << i;
	}
	// Verify outer-edge indices (134..135) map to deepest dark bronze (206..207) for smooth feathering.
	EXPECT_GE(trn[PAL8_BLUE + 6], PAL16_YELLOW + 14);
	EXPECT_EQ(trn[PAL8_BLUE + 7], PAL16_YELLOW + 15);

	// Verify PAL16_BLUE (176..191) maps 1:1 monotonically onto PAL16_YELLOW (192..207).
	for (size_t i = 0; i < 16; ++i) {
		EXPECT_EQ(trn[PAL16_BLUE + i], static_cast<uint8_t>(PAL16_YELLOW + i));
	}
}

} // namespace
} // namespace devilution
