#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <queue>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/random.hpp"
#include "init.h"
#include "levels/drlg_l1.h"
#include "levels/gendung.h"
#include "levels/reliquary_patrol.h"
#include "levels/reliquary_wfc.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "objects.h"
#include "player.h"
#include "quests.h"

namespace devilution {
namespace {

constexpr uint16_t kPieceFloor = 1;
constexpr uint16_t kPieceSolidWall = 2;
constexpr uint16_t kPieceGrate = 30;
constexpr uint16_t kPieceL1LDoor = 43;
constexpr uint16_t kPieceL1RDoor = 45;
constexpr uint16_t kPieceStairsDownTrig = 114;
constexpr uint16_t kPieceStairsUpTrig = 128;

constexpr int kDirDx[4] = { 0, 1, 0, -1 };
constexpr int kDirDy[4] = { -1, 0, 1, 0 };

int TestChebyshev(Point a, Point b)
{
	return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

class ReliquaryWfcTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsClosedRealm_ = gbIsClosedRealm;
		prevIsHellfire_ = gbIsHellfire;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevSetLevel_ = setlevel;
		prevViewPos_ = ViewPosition;
		prevReturnPortalPos_ = ReliquaryReturnPortalPos;

		HeadlessMode = true;
		gbIsMultiplayer = false;
		gbIsClosedRealm = false;
		gbIsHellfire = false;
		setlevel = false;
		leveltype = DTYPE_CATHEDRAL;
		currlevel = kReliquaryLevel1;

		for (auto &q : Quests) {
			q = {};
			q._qactive = QUEST_NOTAVAIL;
		}

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		CreatePlayer(*MyPlayer, HeroClass::Warrior);
		MyPlayer->plractive = true;
		MyPlayer->plrlevel = kReliquaryLevel1;
		MyPlayer->pOriginalCathedral = false;
		MyPlayer->_pHitPoints = 200 << 6;
		MyPlayer->_pMaxHP = 200 << 6;

		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		ResetReliquaryPatrols();
		ResetReliquaryWfcState();
		ClearObjectsForTest();
		InstallMockCathedralMegaTilesAndSol();
	}

	void TearDown() override
	{
		ResetReliquaryPatrols();
		ResetReliquaryWfcState();
		pMegaTiles = nullptr;
		HeadlessMode = prevHeadless_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsClosedRealm = prevIsClosedRealm_;
		gbIsHellfire = prevIsHellfire_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		setlevel = prevSetLevel_;
		ViewPosition = prevViewPos_;
		ReliquaryReturnPortalPos = prevReturnPortalPos_;
	}

	void ClearObjectsForTest()
	{
		for (Object &obj : Objects) {
			obj = {};
		}
		ActiveObjectCount = 0;
		for (int i = 0; i < MAXOBJECTS; ++i) {
			AvailableObjects[i] = i;
		}
		std::memset(ActiveObjects, 0, sizeof(ActiveObjects));
		std::memset(dObject, 0, sizeof(dObject));
	}

	void InstallMockCathedralMegaTilesAndSol()
	{
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kPieceSolidWall] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		// Iron grate property: Solid, NOT BlockMissile, NOT BlockLight (nSolidTable && !nMissileTable).
		SOLData[kPieceGrate] = TileProperties::Solid;
		SOLData[kPieceL1LDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kPieceL1RDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		// Stairs triggers are walkable trigger pieces.
		SOLData[kPieceStairsDownTrig] = TileProperties::None;
		SOLData[kPieceStairsUpTrig] = TileProperties::None;

		pMegaTiles = std::make_unique<MegaTile[]>(217);
		for (int i = 0; i < 217; ++i) {
			const uint8_t megaId = static_cast<uint8_t>(i + 1);
			if (megaId == 25) {
				// VDoor -> OBJ_L1LDOOR on micro1 (matches AddL1Objs piece 43).
				pMegaTiles[i] = { kPieceL1LDoor, kPieceSolidWall, kPieceFloor, kPieceFloor };
			} else if (megaId == 26) {
				// HDoor -> OBJ_L1RDOOR on micro1 (matches AddL1Objs piece 45).
				pMegaTiles[i] = { kPieceL1RDoor, kPieceSolidWall, kPieceFloor, kPieceFloor };
			} else if (megaId == 59) {
				// STAIRSDOWN center -> trigger piece 114 (InitL1Triggers WM_DIABNEXTLVL).
				pMegaTiles[i] = { kPieceFloor, kPieceStairsDownTrig, kPieceFloor, kPieceFloor };
			} else if (megaId == 64) {
				// L5STAIRSUP / STAIRSUP center -> trigger piece 128 (InitL1Triggers WM_DIABPREVLVL).
				pMegaTiles[i] = { kPieceSolidWall, kPieceStairsUpTrig, kPieceFloor, kPieceFloor };
			} else if (megaId >= 57 && megaId <= 68) {
				pMegaTiles[i] = { kPieceFloor, kPieceFloor, kPieceFloor, kPieceFloor };
			} else if (IsCathedralGrateMegaTile(megaId)) {
				pMegaTiles[i] = { kPieceGrate, kPieceGrate, kPieceFloor, kPieceFloor };
			} else if (IsCathedralWalkableMegaTile(megaId)) {
				pMegaTiles[i] = { kPieceFloor, kPieceFloor, kPieceFloor, kPieceFloor };
			} else {
				pMegaTiles[i] = { kPieceSolidWall, kPieceSolidWall, kPieceSolidWall, kPieceSolidWall };
			}
		}
	}

	void PrepareLevelRun(uint8_t lvl, uint32_t seed, lvl_entry entry = ENTRY_MAIN)
	{
		currlevel = lvl;
		leveltype = DTYPE_CATHEDRAL;
		setlevel = false;
		MyPlayer->plrlevel = lvl;
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dSpecial, 0, sizeof(dSpecial));
		ClearObjectsForTest();
		InitNoTriggers();
		CreateL5Dungeon(seed, entry);
		InitL1Triggers();
		AddL1Objs(0, 0, MAXDUNX, MAXDUNY);
	}

	static size_t CountWalkableMegaTiles()
	{
		size_t cnt = 0;
		for (int y = 0; y < DMAXY; ++y) {
			for (int x = 0; x < DMAXX; ++x) {
				if (IsCathedralWalkableMegaTile(dungeon[x][y]))
					cnt++;
			}
		}
		return cnt;
	}

	static void RunIndependentMegaBfs(
	    Point startMega,
	    bool allowDoors,
	    std::array<std::array<bool, DMAXY>, DMAXX> &vis)
	{
		vis = {};
		auto traversable = [allowDoors](uint8_t t) {
			if (IsCathedralWalkableMegaTile(t))
				return true;
			if (t >= 57 && t <= 68)
				return true;
			if (allowDoors && IsCathedralDoorMegaTile(t))
				return true;
			return false;
		};
		if (startMega.x < 1 || startMega.x >= DMAXX - 1 || startMega.y < 1 || startMega.y >= DMAXY - 1)
			return;
		if (!traversable(dungeon[startMega.x][startMega.y]))
			return;
		std::queue<Point> q;
		vis[startMega.x][startMega.y] = true;
		q.push(startMega);
		while (!q.empty()) {
			const Point p = q.front();
			q.pop();
			for (int d = 0; d < 4; ++d) {
				const int nx = p.x + kDirDx[d];
				const int ny = p.y + kDirDy[d];
				if (nx < 1 || nx >= DMAXX - 1 || ny < 1 || ny >= DMAXY - 1)
					continue;
				if (vis[nx][ny] || !traversable(dungeon[nx][ny]))
					continue;
				vis[nx][ny] = true;
				q.push({ nx, ny });
			}
		}
	}

	int SpawnPatrolTestMonster(Point pos, _monster_id mtype, bool canOpenDoor)
	{
		size_t typeIdx = LevelMonsterTypeCount;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == mtype) {
				typeIdx = i;
				break;
			}
		}
		if (typeIdx == LevelMonsterTypeCount) {
			LevelMonsterTypes[typeIdx].type = mtype;
			LevelMonsterTypes[typeIdx].data = &MonstersData[mtype];
			LevelMonsterTypes[typeIdx].placeFlags = PLACE_SCATTER;
			LevelMonsterTypeCount++;
		}
		Monster *m = AddMonster(pos, Direction::South, typeIdx, true);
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

	void AdvanceWalkingMonstersOneTick()
	{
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

	bool prevHeadless_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	bool prevIsHellfire_ = false;
	uint8_t prevCurrLevel_ = 0;
	dungeon_type prevLevelType_ = DTYPE_TOWN;
	bool prevSetLevel_ = false;
	Point prevViewPos_ {};
	Point prevReturnPortalPos_ {};
};

TEST_F(ReliquaryWfcTest, Sweep1000SeedsL1AndL2AndVanillaCathedralBenchmark)
{
	// Grid constants MUST remain completely unmodified.
	ASSERT_EQ(DMAXX, 40);
	ASSERT_EQ(DMAXY, 40);
	ASSERT_EQ(MAXDUNX, 112);
	ASSERT_EQ(MAXDUNY, 112);

	// 1. Benchmark vanilla Cathedral L1 & L2 walkable mega-tile baseline (100 seeds each).
	constexpr int kVanillaSeeds = 100;
	uint64_t vanillaL1Sum = 0;
	uint64_t vanillaL2Sum = 0;
	for (int s = 0; s < kVanillaSeeds; ++s) {
		const uint32_t seed = 0x10000001U + static_cast<uint32_t>(s) * 2654435761U;
		PrepareLevelRun(1, seed);
		vanillaL1Sum += CountWalkableMegaTiles();
		PrepareLevelRun(2, seed);
		vanillaL2Sum += CountWalkableMegaTiles();
	}
	const double vanillaL1Mean = static_cast<double>(vanillaL1Sum) / static_cast<double>(kVanillaSeeds);
	const double vanillaL2Mean = static_cast<double>(vanillaL2Sum) / static_cast<double>(kVanillaSeeds);
	const double vanillaCathedralMean = 0.5 * (vanillaL1Mean + vanillaL2Mean);
	ASSERT_GT(vanillaCathedralMean, 200.0);

	// 2. 1,000-seed sweep on L1 (17) and 1,000-seed sweep on L2 (18).
	constexpr int kSweepSeeds = 1000;
	struct FloorSummary {
		int fallbacks = 0;
		uint64_t retriesSum = 0;
		uint64_t playableSum = 0;
		uint64_t lockedSum = 0;
		uint64_t solidSum = 0;
		uint64_t grateSum = 0;
		uint64_t vaultSum = 0;
		uint64_t patrolSum = 0;
		uint64_t microNoiseSum = 0;
		int minSeparation = 9999;
		uint64_t separationSum = 0;
		double elapsedMs = 0.0;
	};

	auto runSweep = [&](uint8_t lvl) -> FloorSummary {
		FloorSummary sum;
		const bool isL2 = (lvl == kReliquaryLevel2);
		const auto t0 = std::chrono::steady_clock::now();

		for (int s = 0; s < kSweepSeeds; ++s) {
			const uint32_t seed = 0x52454C00U + static_cast<uint32_t>(s) * 1664525U + (isL2 ? 0x20000U : 0x10000U);
			PrepareLevelRun(lvl, seed, ENTRY_MAIN);

			const ReliquaryGenStats &st = gReliquaryGenStats;
			if (st.usedFallback)
				sum.fallbacks++;
			sum.retriesSum += st.retries;
			sum.playableSum += st.playableMegaTiles;
			sum.lockedSum += st.lockedSetPieceMegaTiles;
			sum.solidSum += st.solidMasonryMegaTiles;
			sum.grateSum += st.grateMegaTiles;
			sum.vaultSum += st.vaultCount;
			sum.patrolSum += st.patrolRouteCount;
			sum.microNoiseSum += st.microNoiseViolations;

			// Anti-Cathedral & grid invariants.
			EXPECT_EQ(st.microNoiseViolations, 0U) << "lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			EXPECT_GT(st.grateMegaTiles, 0U) << "lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			EXPECT_GE(st.solidMasonryMegaTiles, 560U) << "lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			EXPECT_EQ(st.playableMegaTiles, CountWalkableMegaTiles());

			const double lockedRatio = static_cast<double>(st.lockedSetPieceMegaTiles)
			    / static_cast<double>(std::max<size_t>(1, st.playableMegaTiles));
			EXPECT_GE(lockedRatio, 0.32) << "lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			EXPECT_LE(lockedRatio, 0.50) << "lvl=" << static_cast<int>(lvl) << " seed=" << seed;

			// Valid mega-tile IDs & solid outer border.
			for (int y = 0; y < DMAXY; ++y) {
				for (int x = 0; x < DMAXX; ++x) {
					EXPECT_GE(dungeon[x][y], 1U);
					EXPECT_LE(dungeon[x][y], 206U);
					if (x == 0 || x == DMAXX - 1 || y == 0 || y == DMAXY - 1) {
						EXPECT_FALSE(IsCathedralWalkableMegaTile(dungeon[x][y]));
					}
				}
			}

			// Triggers, entrance/climax separation, and L2 Sanctum anchor.
			int downTrigCount = 0;
			int upTrigCount = 0;
			int portalTrigCount = 0;
			Point climaxWorld { -1, -1 };
			Point entranceWorld = isL2 ? ViewPosition : ReliquaryReturnPortalPos;

			for (int t = 0; t < numtrigs; ++t) {
				if (trigs[t]._tmsg == WM_DIABNEXTLVL) {
					downTrigCount++;
					climaxWorld = trigs[t].position;
				} else if (trigs[t]._tmsg == WM_DIABPREVLVL) {
					upTrigCount++;
				} else if (trigs[t]._tmsg == WM_DIABTWARPUP) {
					portalTrigCount++;
				}
			}

			if (!isL2) {
				EXPECT_TRUE(InDungeonBounds(ReliquaryReturnPortalPos));
				EXPECT_EQ(portalTrigCount, 1);
				EXPECT_GE(downTrigCount, 1);
				EXPECT_FALSE(gReliquarySanctumAnchor.valid);
			} else {
				EXPECT_EQ(ReliquaryReturnPortalPos, (Point { -1, -1 }));
				EXPECT_GE(upTrigCount, 1);
				EXPECT_EQ(downTrigCount, 0) << "L2 must have ZERO stairs down to unused level 19";
				EXPECT_TRUE(gReliquarySanctumAnchor.valid);
				EXPECT_TRUE(InDungeonBounds(gReliquarySanctumAnchor.bossSpawnTile));
				EXPECT_GE(gReliquarySanctumAnchor.bossSpawnTile.x, gReliquarySanctumAnchor.boundsMin.x);
				EXPECT_LE(gReliquarySanctumAnchor.bossSpawnTile.x, gReliquarySanctumAnchor.boundsMax.x);
				EXPECT_GE(gReliquarySanctumAnchor.bossSpawnTile.y, gReliquarySanctumAnchor.boundsMin.y);
				EXPECT_LE(gReliquarySanctumAnchor.bossSpawnTile.y, gReliquarySanctumAnchor.boundsMax.y);
				EXPECT_FALSE(TileHasAny(dPiece[gReliquarySanctumAnchor.bossSpawnTile.x][gReliquarySanctumAnchor.bossSpawnTile.y], TileProperties::Solid));
				climaxWorld = gReliquarySanctumAnchor.bossSpawnTile;
			}

			const int sep = TestChebyshev(entranceWorld, climaxWorld);
			EXPECT_GE(sep, 36) << "lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			sum.minSeparation = std::min(sum.minSeparation, sep);
			sum.separationSum += static_cast<uint64_t>(sep);

			// Vault invariants: 2-3 airtight vaults with iron grates (Solid && !BlockMissile) and 1 real closed door.
			EXPECT_GE(gReliquaryVaultCount, 2U);
			EXPECT_LE(gReliquaryVaultCount, 3U);

			std::array<std::array<bool, DMAXY>, DMAXX> visNoDoors {};
			std::array<std::array<bool, DMAXY>, DMAXX> visWithDoors {};
			const Point startMega { (ViewPosition.x - 16) / 2, (ViewPosition.y - 16) / 2 };
			RunIndependentMegaBfs(startMega, false, visNoDoors);
			RunIndependentMegaBfs(startMega, true, visWithDoors);

			// Climax / Sanctum reachable without opening vault doors.
			const Point climaxMega { (climaxWorld.x - 16) / 2, (climaxWorld.y - 16) / 2 };
			EXPECT_TRUE(visNoDoors[climaxMega.x][climaxMega.y]);

			for (size_t v = 0; v < gReliquaryVaultCount; ++v) {
				const ReliquaryVaultAnchor &va = gReliquaryVaults[v];
				EXPECT_TRUE(va.hasGrate);
				// Verify real closed Cathedral door object spawned by AddL1Objs at doorTile.
				Object *doorObj = FindObjectAtPosition(va.doorTile, true);
				EXPECT_NE(doorObj, nullptr) << "Missing closed door object at vault " << v << " seed=" << seed;
				if (doorObj != nullptr) {
					EXPECT_TRUE(doorObj->isDoor());
					EXPECT_EQ(doorObj->_oVar4, 0);
					EXPECT_TRUE(TileHasAny(dPiece[va.doorTile.x][va.doorTile.y], TileProperties::Solid));
				}

				// Verify at least one iron grate world tile (Solid && !BlockMissile) on vault perimeter.
				bool foundGrateSol = false;
				for (int wy = va.boundsMin.y - 2; wy <= va.boundsMax.y + 2 && !foundGrateSol; ++wy) {
					for (int wx = va.boundsMin.x - 2; wx <= va.boundsMax.x + 2; ++wx) {
						if (!InDungeonBounds({ wx, wy }))
							continue;
						const uint16_t piece = dPiece[wx][wy];
						if (TileHasAny(piece, TileProperties::Solid) && !TileHasAny(piece, TileProperties::BlockMissile)) {
							foundGrateSol = true;
							break;
						}
					}
				}
				EXPECT_TRUE(foundGrateSol) << "Vault missing Solid && !BlockMissile iron grate tile";

				// Verify vault interior is airtight (unreachable without opening door, reachable with door).
				const Point intMega { (va.interiorTile.x - 16) / 2, (va.interiorTile.y - 16) / 2 };
				EXPECT_FALSE(visNoDoors[intMega.x][intMega.y]) << "Vault perimeter leaked! seed=" << seed;
				EXPECT_TRUE(visWithDoors[intMega.x][intMega.y]) << "Vault unreachable via door! seed=" << seed;
			}

			// Patrol route invariants: 1-3 doorless loops, cheb >= 8 from stairs/portals, 100% reachable.
			EXPECT_GE(gReliquaryPatrolRouteCount, 1U);
			EXPECT_LE(gReliquaryPatrolRouteCount, 3U);
			for (size_t r = 0; r < gReliquaryPatrolRouteCount; ++r) {
				const PatrolRoute &route = gReliquaryPatrolRoutes[r];
				EXPECT_GE(route.waypointCount, 4U);
				for (size_t w = 0; w < route.waypointCount; ++w) {
					const Point wp = route.waypoints[w];
					EXPECT_FALSE(IsReliquaryTileExcludedFromPatrol(wp));
					EXPECT_FALSE(TileHasAny(dPiece[wp.x][wp.y], TileProperties::Solid));
					EXPECT_EQ(FindObjectAtPosition(wp, true), nullptr);
					const Point wpMega { (wp.x - 16) / 2, (wp.y - 16) / 2 };
					EXPECT_TRUE(visNoDoors[wpMega.x][wpMega.y]);
				}
			}
		}

		const auto t1 = std::chrono::steady_clock::now();
		sum.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
		return sum;
	};

	const FloorSummary l1 = runSweep(kReliquaryLevel1);
	const FloorSummary l2 = runSweep(kReliquaryLevel2);

	const double l1FallbackPct = 100.0 * static_cast<double>(l1.fallbacks) / kSweepSeeds;
	const double l2FallbackPct = 100.0 * static_cast<double>(l2.fallbacks) / kSweepSeeds;
	const double l1PlayableMean = static_cast<double>(l1.playableSum) / kSweepSeeds;
	const double l2PlayableMean = static_cast<double>(l2.playableSum) / kSweepSeeds;
	const double l1LockedPct = 100.0 * static_cast<double>(l1.lockedSum) / static_cast<double>(l1.playableSum);
	const double l2LockedPct = 100.0 * static_cast<double>(l2.lockedSum) / static_cast<double>(l2.playableSum);
	const double l1SolidPct = 100.0 * static_cast<double>(l1.solidSum) / (kSweepSeeds * 1600.0);
	const double l2SolidPct = 100.0 * static_cast<double>(l2.solidSum) / (kSweepSeeds * 1600.0);
	const double l1Ratio = l1PlayableMean / vanillaCathedralMean;
	const double l2Ratio = l2PlayableMean / vanillaCathedralMean;

	std::printf("\n=== RELIQUARY PHASE 2 1,000-SEED METRICS SUMMARY ===\n");
	std::printf("Vanilla Cathedral Baseline (100 L1 + 100 L2): L1=%.1f, L2=%.1f, Mean=%.1f walkable mega-tiles\n",
	    vanillaL1Mean, vanillaL2Mean, vanillaCathedralMean);
	std::printf("Reliquary L1 (1000 seeds): fallback=%.2f%% (%d/1000), avgRetries=%.2f, playable=%.1f (%.2fx Cath, %.0f world tiles), locked=%.1f%%, solidMasonry=%.1f%%, grates=%.1f, vaults=%.2f, patrols=%.2f, minSep=%d, avgSep=%.1f, microNoise=%llu, time=%.1fms\n",
	    l1FallbackPct, l1.fallbacks, static_cast<double>(l1.retriesSum) / kSweepSeeds,
	    l1PlayableMean, l1Ratio, l1PlayableMean * 4.0, l1LockedPct, l1SolidPct,
	    static_cast<double>(l1.grateSum) / kSweepSeeds,
	    static_cast<double>(l1.vaultSum) / kSweepSeeds,
	    static_cast<double>(l1.patrolSum) / kSweepSeeds,
	    l1.minSeparation, static_cast<double>(l1.separationSum) / kSweepSeeds,
	    static_cast<unsigned long long>(l1.microNoiseSum), l1.elapsedMs);
	std::printf("Reliquary L2 (1000 seeds): fallback=%.2f%% (%d/1000), avgRetries=%.2f, playable=%.1f (%.2fx Cath, %.0f world tiles), locked=%.1f%%, solidMasonry=%.1f%%, grates=%.1f, vaults=%.2f, patrols=%.2f, minSep=%d, avgSep=%.1f, microNoise=%llu, time=%.1fms\n\n",
	    l2FallbackPct, l2.fallbacks, static_cast<double>(l2.retriesSum) / kSweepSeeds,
	    l2PlayableMean, l2Ratio, l2PlayableMean * 4.0, l2LockedPct, l2SolidPct,
	    static_cast<double>(l2.grateSum) / kSweepSeeds,
	    static_cast<double>(l2.vaultSum) / kSweepSeeds,
	    static_cast<double>(l2.patrolSum) / kSweepSeeds,
	    l2.minSeparation, static_cast<double>(l2.separationSum) / kSweepSeeds,
	    static_cast<unsigned long long>(l2.microNoiseSum), l2.elapsedMs);

	// Aggregate assertions.
	EXPECT_LT(l1.fallbacks, 10) << "L1 fallback rate must be < 1.0%";
	EXPECT_LT(l2.fallbacks, 10) << "L2 fallback rate must be < 1.0%";
	EXPECT_GE(l1LockedPct, 35.0);
	EXPECT_LE(l1LockedPct, 45.0);
	EXPECT_GE(l2LockedPct, 35.0);
	EXPECT_LE(l2LockedPct, 45.0);
	EXPECT_GE(l1Ratio, 1.45) << "L1 playable area must be >= 1.45x vanilla Cathedral average";
	EXPECT_LE(l1Ratio, 1.85) << "L1 playable area must be <= 1.85x vanilla Cathedral average";
	EXPECT_GE(l2Ratio, 1.45) << "L2 playable area must be >= 1.45x vanilla Cathedral average";
	EXPECT_LE(l2Ratio, 1.85) << "L2 playable area must be <= 1.85x vanilla Cathedral average";
	EXPECT_EQ(l1.microNoiseSum, 0U);
	EXPECT_EQ(l2.microNoiseSum, 0U);
}

TEST_F(ReliquaryWfcTest, BitExactSeedDeterminism32Seeds)
{
	struct Snapshot {
		std::array<std::array<uint8_t, DMAXY>, DMAXX> dun {};
		std::array<std::array<uint8_t, DMAXY>, DMAXX> pdun {};
		Point viewPos {};
		Point returnPortal {};
		std::array<ReliquaryVaultAnchor, kMaxReliquaryVaults> vaults {};
		size_t vaultCount = 0;
		ReliquarySanctumAnchor sanctum {};
		std::array<PatrolRoute, kMaxPatrolRoutes> routes {};
		size_t routeCount = 0;
		uint64_t digest = 0;
	};

	auto capture = [&]() {
		Snapshot s;
		std::memcpy(s.dun.data(), dungeon, sizeof(dungeon));
		std::memcpy(s.pdun.data(), pdungeon, sizeof(pdungeon));
		s.viewPos = ViewPosition;
		s.returnPortal = ReliquaryReturnPortalPos;
		s.vaults = gReliquaryVaults;
		s.vaultCount = gReliquaryVaultCount;
		s.sanctum = gReliquarySanctumAnchor;
		s.routes = gReliquaryPatrolRoutes;
		s.routeCount = gReliquaryPatrolRouteCount;
		s.digest = gReliquaryGenStats.layoutDigest;
		return s;
	};

	for (uint8_t lvl : { static_cast<uint8_t>(kReliquaryLevel1), static_cast<uint8_t>(kReliquaryLevel2) }) {
		for (uint32_t i = 0; i < 32; ++i) {
			const uint32_t seed = 0xDEADBEEFU ^ (i * 0x9E3779B9U);
			PrepareLevelRun(lvl, seed);
			const Snapshot a = capture();

			// Perturb global state between runs to verify zero hidden state leakage.
			PrepareLevelRun(lvl, seed ^ 0x12345678U);

			PrepareLevelRun(lvl, seed);
			const Snapshot b = capture();

			ASSERT_EQ(std::memcmp(a.dun.data(), b.dun.data(), sizeof(dungeon)), 0);
			ASSERT_EQ(std::memcmp(a.pdun.data(), b.pdun.data(), sizeof(pdungeon)), 0);
			ASSERT_EQ(a.viewPos, b.viewPos);
			ASSERT_EQ(a.returnPortal, b.returnPortal);
			ASSERT_EQ(a.vaultCount, b.vaultCount);
			for (size_t v = 0; v < a.vaultCount; ++v) {
				EXPECT_EQ(a.vaults[v].doorTile, b.vaults[v].doorTile);
				EXPECT_EQ(a.vaults[v].interiorTile, b.vaults[v].interiorTile);
				EXPECT_EQ(a.vaults[v].boundsMin, b.vaults[v].boundsMin);
				EXPECT_EQ(a.vaults[v].boundsMax, b.vaults[v].boundsMax);
				EXPECT_EQ(a.vaults[v].hasGrate, b.vaults[v].hasGrate);
			}
			EXPECT_EQ(a.sanctum.valid, b.sanctum.valid);
			EXPECT_EQ(a.sanctum.bossSpawnTile, b.sanctum.bossSpawnTile);
			EXPECT_EQ(a.sanctum.boundsMin, b.sanctum.boundsMin);
			EXPECT_EQ(a.sanctum.boundsMax, b.sanctum.boundsMax);
			ASSERT_EQ(a.routeCount, b.routeCount);
			for (size_t r = 0; r < a.routeCount; ++r) {
				ASSERT_EQ(a.routes[r].waypointCount, b.routes[r].waypointCount);
				for (size_t w = 0; w < a.routes[r].waypointCount; ++w) {
					EXPECT_EQ(a.routes[r].waypoints[w], b.routes[r].waypoints[w]);
				}
			}
			EXPECT_EQ(a.digest, b.digest);
			EXPECT_NE(a.digest, 0ULL);
		}
	}
}

TEST_F(ReliquaryWfcTest, EndToEndPhase1BPatrolIntegration)
{
	constexpr std::array<uint32_t, 4> kSeeds = { 0x10101U, 0x20202U, 0x30303U, 0x40404U };

	for (uint8_t lvl : { static_cast<uint8_t>(kReliquaryLevel1), static_cast<uint8_t>(kReliquaryLevel2) }) {
		for (uint32_t seed : kSeeds) {
			PrepareLevelRun(lvl, seed);
			InitLevelMonsters();

			// Keep player in town so patrols complete laps cleanly without LOS aggro.
			MyPlayer->plrlevel = 0;

			// Find walkable non-vault spawn tiles for 6 patrol-eligible monsters + 1 Counselor (must be excluded by Phase 1B).
			std::vector<int> ids;
			int counselorId = -1;
			for (int wy = 20; wy < MAXDUNY - 20 && ids.size() < 6; wy += 2) {
				for (int wx = 20; wx < MAXDUNX - 20 && ids.size() < 6; wx += 2) {
					if (TileHasAny(dPiece[wx][wy], TileProperties::Solid))
						continue;
					if (dMonster[wx][wy] != 0 || FindObjectAtPosition({ wx, wy }, true) != nullptr)
						continue;
					if (IsReliquaryTileExcludedFromPatrol({ wx, wy }))
						continue;
					ids.push_back(SpawnPatrolTestMonster({ wx, wy }, MT_XSKELAX, true));
				}
			}
			ASSERT_EQ(ids.size(), 6U);

			for (int wy = 20; wy < MAXDUNY - 20 && counselorId < 0; wy += 2) {
				for (int wx = 20; wx < MAXDUNX - 20 && counselorId < 0; wx += 2) {
					if (TileHasAny(dPiece[wx][wy], TileProperties::Solid))
						continue;
					if (dMonster[wx][wy] != 0 || FindObjectAtPosition({ wx, wy }, true) != nullptr)
						continue;
					counselorId = SpawnPatrolTestMonster({ wx, wy }, MT_COUNSLR, false);
				}
			}
			ASSERT_GE(counselorId, 0);

			// Wire WFC-emitted patrol routes directly into Phase 1 InitReliquaryPatrols().
			const PatrolRouteSpan routes = GetReliquaryWfcPatrolRoutes();
			ASSERT_GE(routes.size(), 1U);
			InitReliquaryPatrols(routes, seed);
			ASSERT_EQ(GetActiveReliquaryPatrolRouteCount(), routes.size());
			EXPECT_FALSE(IsMonsterPatrolling(counselorId)) << "Phase 1B teleport-caster exclusion must hold";

			// Snapshot initial closed vault doors.
			std::vector<int> vaultDoorIndices;
			for (int i = 0; i < ActiveObjectCount; ++i) {
				const int oi = ActiveObjects[i];
				if (Objects[oi].isDoor()) {
					ASSERT_EQ(Objects[oi]._oVar4, 0);
					vaultDoorIndices.push_back(oi);
				}
			}
			ASSERT_GE(vaultDoorIndices.size(), 2U);

			int exclusionIntrusions = 0;
			int doorOpens = 0;
			int stepMoves = 0;
			std::array<Point, 6> prevPos {};
			for (size_t i = 0; i < ids.size(); ++i) {
				prevPos[i] = Monsters[static_cast<size_t>(ids[i])].position.tile;
			}

			for (int tick = 0; tick < 1000; ++tick) {
				ProcessReliquaryPatrols();
				AdvanceWalkingMonstersOneTick();

				for (size_t i = 0; i < ids.size(); ++i) {
					const int mId = ids[i];
					if (!IsMonsterPatrolling(mId))
						continue;
					const Point pos = Monsters[static_cast<size_t>(mId)].position.tile;
					if (pos != prevPos[i]) {
						stepMoves++;
						prevPos[i] = pos;
					}
					if (IsReliquaryTileExcludedFromPatrol(pos)) {
						exclusionIntrusions++;
					}
				}
				for (int oi : vaultDoorIndices) {
					if (Objects[oi]._oVar4 != 0) {
						doorOpens++;
					}
				}
			}

			uint32_t totalLaps = 0;
			for (int mId : ids) {
				totalLaps += gPatrolStates[static_cast<size_t>(mId)].completedLaps;
			}

			EXPECT_EQ(exclusionIntrusions, 0);
			EXPECT_EQ(doorOpens, 0);
			EXPECT_GT(stepMoves, 40) << "Patrols deadlocked on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			EXPECT_GE(totalLaps, 2U) << "Expected multiple completed laps in 1,000 ticks";
		}
	}
}

TEST_F(ReliquaryWfcTest, VanillaCathedralZeroRegression)
{
	// Populate Reliquary state first to confirm vanilla Cathedral cleanly resets it.
	PrepareLevelRun(kReliquaryLevel2, 0xCAFEBABEU);
	ASSERT_GT(gReliquaryVaultCount, 0U);
	ASSERT_TRUE(gReliquarySanctumAnchor.valid);

	for (uint8_t vanillaLvl : { static_cast<uint8_t>(1), static_cast<uint8_t>(2) }) {
		PrepareLevelRun(vanillaLvl, 0x13572468U + vanillaLvl);
		EXPECT_EQ(gReliquaryVaultCount, 0U);
		EXPECT_EQ(gReliquaryPatrolRouteCount, 0U);
		EXPECT_FALSE(gReliquarySanctumAnchor.valid);
		EXPECT_EQ(ReliquaryReturnPortalPos, (Point { -1, -1 }));
		EXPECT_GT(CountWalkableMegaTiles(), 200U);

		int upCount = 0;
		int downCount = 0;
		for (int i = 0; i < numtrigs; ++i) {
			if (trigs[i]._tmsg == WM_DIABPREVLVL)
				upCount++;
			if (trigs[i]._tmsg == WM_DIABNEXTLVL)
				downCount++;
		}
		EXPECT_GE(upCount, 1);
		EXPECT_GE(downCount, 1);
	}
}

TEST_F(ReliquaryWfcTest, AsciiFloorplanDump3L1And3L2)
{
	constexpr std::array<uint32_t, 3> kL1Seeds = { 0x170001U, 0x170002U, 0x170007U };
	constexpr std::array<uint32_t, 3> kL2Seeds = { 0x180001U, 0x180002U, 0x180007U };

	std::printf("\n=== RELIQUARY PHASE 2 ASCII FLOORPLAN DUMPS ===\n");
	std::printf("Legend: E=Entrance/Portal D=StairsDown U=StairsUp B=SanctumBossAnchor V=VaultInterior G=Grate +=ClosedDoor P=PatrolLoop O=ColonnadePillar #=Wall .=Floor\n\n");

	for (uint32_t seed : kL1Seeds) {
		PrepareLevelRun(kReliquaryLevel1, seed);
		const std::string ascii = FormatReliquaryAsciiFloorplan();
		std::printf("--- L1 (Outer Containment Cloisters) seed=0x%08X playable=%zu locked=%zu solid=%zu grates=%zu vaults=%zu patrols=%zu retries=%u fallback=%d ---\n%s\n",
		    seed,
		    gReliquaryGenStats.playableMegaTiles,
		    gReliquaryGenStats.lockedSetPieceMegaTiles,
		    gReliquaryGenStats.solidMasonryMegaTiles,
		    gReliquaryGenStats.grateMegaTiles,
		    gReliquaryGenStats.vaultCount,
		    gReliquaryGenStats.patrolRouteCount,
		    gReliquaryGenStats.retries,
		    gReliquaryGenStats.usedFallback ? 1 : 0,
		    ascii.c_str());

		EXPECT_NE(ascii.find('E'), std::string::npos);
		EXPECT_NE(ascii.find('D'), std::string::npos);
		EXPECT_NE(ascii.find('V'), std::string::npos);
		EXPECT_NE(ascii.find('G'), std::string::npos);
		EXPECT_NE(ascii.find('+'), std::string::npos);
		EXPECT_NE(ascii.find('P'), std::string::npos);
		EXPECT_NE(ascii.find('O'), std::string::npos);
		EXPECT_NE(ascii.find('#'), std::string::npos);
		EXPECT_NE(ascii.find('.'), std::string::npos);
	}

	for (uint32_t seed : kL2Seeds) {
		PrepareLevelRun(kReliquaryLevel2, seed);
		const std::string ascii = FormatReliquaryAsciiFloorplan();
		std::printf("--- L2 (Inner Sanctum & Vault) seed=0x%08X playable=%zu locked=%zu solid=%zu grates=%zu vaults=%zu patrols=%zu retries=%u fallback=%d ---\n%s\n",
		    seed,
		    gReliquaryGenStats.playableMegaTiles,
		    gReliquaryGenStats.lockedSetPieceMegaTiles,
		    gReliquaryGenStats.solidMasonryMegaTiles,
		    gReliquaryGenStats.grateMegaTiles,
		    gReliquaryGenStats.vaultCount,
		    gReliquaryGenStats.patrolRouteCount,
		    gReliquaryGenStats.retries,
		    gReliquaryGenStats.usedFallback ? 1 : 0,
		    ascii.c_str());

		EXPECT_NE(ascii.find('E'), std::string::npos);
		EXPECT_NE(ascii.find('U'), std::string::npos);
		EXPECT_NE(ascii.find('B'), std::string::npos);
		EXPECT_EQ(ascii.find('D'), std::string::npos);
		EXPECT_NE(ascii.find('V'), std::string::npos);
		EXPECT_NE(ascii.find('G'), std::string::npos);
		EXPECT_NE(ascii.find('+'), std::string::npos);
		EXPECT_NE(ascii.find('P'), std::string::npos);
		EXPECT_NE(ascii.find('O'), std::string::npos);
		EXPECT_NE(ascii.find('#'), std::string::npos);
		EXPECT_NE(ascii.find('.'), std::string::npos);
	}
}

} // namespace
} // namespace devilution
