#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/random.hpp"
#include "init.h"
#include "levels/drlg_l1.h"
#include "levels/gendung.h"
#include "levels/reliquary_patrol.h"
#include "engine/sound.h"
#include "levels/reliquary_wfc.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "objdat.h"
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
		SOLData[kPieceStairsDownTrig] = TileProperties::None;
		SOLData[kPieceStairsUpTrig] = TileProperties::None;

		pMegaTiles = std::make_unique<MegaTile[]>(217);
		for (int i = 0; i < 217; ++i) {
			const uint8_t megaId = static_cast<uint8_t>(i + 1);
			if (megaId == 25) {
				pMegaTiles[i] = { kPieceL1LDoor, kPieceSolidWall, kPieceFloor, kPieceFloor };
			} else if (megaId == 26) {
				pMegaTiles[i] = { kPieceL1RDoor, kPieceSolidWall, kPieceFloor, kPieceFloor };
			} else if (megaId == 59) {
				pMegaTiles[i] = { kPieceFloor, kPieceStairsDownTrig, kPieceFloor, kPieceFloor };
			} else if (megaId == 64) {
				pMegaTiles[i] = { kPieceSolidWall, kPieceStairsUpTrig, kPieceFloor, kPieceFloor };
			} else if (megaId >= 57 && megaId <= 68) {
				pMegaTiles[i] = { kPieceFloor, kPieceFloor, kPieceFloor, kPieceFloor };
			} else if (IsCathedralGrateMegaTile(megaId)) {
				pMegaTiles[i] = { kPieceGrate, kPieceGrate, kPieceFloor, kPieceFloor };
			} else if (IsCathedralWalkableMegaTile(megaId)) {
				pMegaTiles[i] = { kPieceFloor, kPieceFloor, kPieceFloor, kPieceFloor };
			} else if (GetCathedralBaseTileType(megaId) == 1) {
				// kTileVWall: solid NW wall on micro1/micro3, walkable floor on micro2/micro4 (matches l1.til).
				pMegaTiles[i] = { kPieceSolidWall, kPieceFloor, kPieceSolidWall, kPieceFloor };
			} else if (GetCathedralBaseTileType(megaId) == 2) {
				// kTileHWall: solid NE wall on micro1/micro2, walkable floor on micro3/micro4 (matches l1.til).
				pMegaTiles[i] = { kPieceSolidWall, kPieceSolidWall, kPieceFloor, kPieceFloor };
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
		if (IsReliquaryLevel(lvl)) {
			SpawnReliquarySetPieceObjects();
		}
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
	ASSERT_EQ(kReliquaryChunkGridW * kReliquaryChunkStride + 1, DMAXX);
	ASSERT_EQ(kReliquaryChunkGridH * kReliquaryChunkStride + 1, DMAXY);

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
		uint64_t solidAndGrateSum = 0;
		uint64_t grateSum = 0;
		uint64_t vaultSum = 0;
		uint64_t galleryAlcoveSum = 0;
		uint64_t patrolSum = 0;
		uint64_t microNoiseSum = 0;
		size_t worstFeaturelessSq = 0;
		int minSeparation = 9999;
		uint64_t separationSum = 0;
		uint64_t bookcasesSum = 0;
		uint64_t lecternsSum = 0;
		uint64_t torturesSum = 0;
		uint64_t altarsSum = 0;
		uint64_t mcirclesSum = 0;
		uint64_t braziersSum = 0;
		uint64_t torchesSum = 0;
		uint64_t containersSum = 0;
		uint64_t floatingWallStubsSum = 0;
		uint64_t floatingBookcasesSum = 0;
		uint64_t sarcClearanceViolationsSum = 0;
		uint64_t unanchoredGratesSum = 0;
		uint64_t floatingFlamesSum = 0;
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
			sum.solidAndGrateSum += (st.solidMasonryMegaTiles + st.grateMegaTiles);
			sum.grateSum += st.grateMegaTiles;
			sum.vaultSum += st.vaultCount;
			sum.galleryAlcoveSum += st.galleryAlcoveCount;
			sum.patrolSum += st.patrolRouteCount;
			sum.microNoiseSum += st.microNoiseViolations;
			sum.worstFeaturelessSq = std::max(sum.worstFeaturelessSq, st.maxFeaturelessOpenSquare);

			// Anti-Cavern + Anti-Cathedral + Grid Invariants.
			EXPECT_LE(st.maxFeaturelessOpenSquare, 5U) << "Empty cavern detected! lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			EXPECT_GE(st.solidMasonryMegaTiles + st.grateMegaTiles, 704U) << "Solid+wall+grate must be >= 44% (704/1600)";
			EXPECT_EQ(st.microNoiseViolations, 0U) << "lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			EXPECT_GT(st.grateMegaTiles, 0U) << "lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			EXPECT_EQ(st.playableMegaTiles, CountWalkableMegaTiles());

			for (int y = 0; y < DMAXY; ++y) {
				for (int x = 0; x < DMAXX; ++x) {
					EXPECT_GE(dungeon[x][y], 1U);
					EXPECT_LE(dungeon[x][y], 206U);
					if (x == 0 || x == DMAXX - 1 || y == 0 || y == DMAXY - 1) {
						EXPECT_FALSE(IsCathedralWalkableMegaTile(dungeon[x][y]));
					}
				}
			}

			// Verify ALL spawned objects have preloaded Reliquary graphics + count per category.
			size_t nBookcases = 0;
			size_t nLecterns = 0;
			size_t nTortures = 0;
			size_t nAltars = 0;
			size_t nMcircles = 0;
			size_t nBraziers = 0;
			size_t nTorches = 0;
			size_t nContainers = 0;

			for (int i = 0; i < ActiveObjectCount; ++i) {
				const Object &obj = Objects[ActiveObjects[i]];
				const object_graphic_id gfx = AllObjects[obj._otype].ofindex;
				EXPECT_TRUE(IsObjectGraphicPreloadedForReliquary(gfx))
				    << "Object type " << static_cast<int>(obj._otype) << " graphic " << static_cast<int>(gfx) << " not preloaded!";
				switch (obj._otype) {
				case OBJ_BOOKSHELF:
				case OBJ_BOOKSHELFR:
				case OBJ_BOOKCASEL:
				case OBJ_BOOKCASER:
					nBookcases++;
					break;
				case OBJ_BOOK2L:
				case OBJ_BOOK2R:
					nLecterns++;
					break;
				case OBJ_TORTURE1:
				case OBJ_TORTURE2:
				case OBJ_TORTURE3:
				case OBJ_TORTURE4:
				case OBJ_TORTURE5:
					nTortures++;
					break;
				case OBJ_ALTBOY:
					nAltars++;
					break;
				case OBJ_MCIRCLE1:
				case OBJ_MCIRCLE2:
					nMcircles++;
					break;
				case OBJ_L1LIGHT:
				case OBJ_CANDLE2:
					nBraziers++;
					break;
				case OBJ_TORCHL:
				case OBJ_TORCHR:
					nTorches++;
					break;
				case OBJ_SARC:
				case OBJ_CHEST1:
				case OBJ_CHEST2:
				case OBJ_CHEST3:
					nContainers++;
					break;
				default:
					break;
				}
			}

			sum.bookcasesSum += nBookcases;
			sum.lecternsSum += nLecterns;
			sum.torturesSum += nTortures;
			sum.altarsSum += nAltars;
			sum.mcirclesSum += nMcircles;
			sum.braziersSum += nBraziers;
			sum.torchesSum += nTorches;
			sum.containersSum += nContainers;

			if (!isL2) {
				// L1: Horadric Scriptorium + Penitent Stockade + Sealed Reliquary Gallery.
				EXPECT_GE(nBookcases, 8U) << "Horadric Scriptorium bookcases missing";
				EXPECT_GE(nLecterns, 4U) << "Horadric Scriptorium lecterns missing";
				EXPECT_GE(nTortures, 5U) << "Penitent Stockade torture props missing";
				EXPECT_GE(nContainers, 7U) << "Gallery alcoves (6) + Stockade inner vault (1) containers missing";
			} else {
				// L2: Arch-Warden Sanctum + Sealed Reliquary Gallery.
				EXPECT_GE(nAltars, 1U) << "Arch-Warden Sanctum altar missing";
				EXPECT_GE(nMcircles, 2U) << "Arch-Warden Sanctum magic circles missing";
				EXPECT_GE(nBraziers, 4U) << "Arch-Warden Sanctum 4 framing braziers missing";
				EXPECT_GE(nContainers, 6U) << "L2 Sealed Reliquary Gallery containers missing";
			}

			// P2C Invariant 1: Zero Floating 1x1 Wall Pieces (no non-pillar, non-grate, non-door solid masonry with >= 3 walkable cardinal neighbors).
			for (int my = 1; my < DMAXY - 1; ++my) {
				for (int mx = 1; mx < DMAXX - 1; ++mx) {
					const uint8_t t = dungeon[mx][my];
					if (t == 15 || IsCathedralWalkableMegaTile(t) || IsCathedralGrateMegaTile(t) || IsCathedralDoorMegaTile(t))
						continue;
					int walkCard = 0;
					if (IsCathedralWalkableMegaTile(dungeon[mx - 1][my]))
						walkCard++;
					if (IsCathedralWalkableMegaTile(dungeon[mx + 1][my]))
						walkCard++;
					if (IsCathedralWalkableMegaTile(dungeon[mx][my - 1]))
						walkCard++;
					if (IsCathedralWalkableMegaTile(dungeon[mx][my + 1]))
						walkCard++;
					if (walkCard >= 3) {
						sum.floatingWallStubsSum++;
						EXPECT_LT(walkCard, 3) << "Floating 1x1 wall stub at (" << mx << "," << my << ") lvl=" << static_cast<int>(lvl) << " seed=" << seed;
					}
				}
			}

			const auto props = GetReliquaryPropPlacements();

			// P2C/P3C Invariant 2: Zero Floating / Mid-Room Bookshelves (world sub-tile strictly flush against solid backing wall at distance == 1).
			for (size_t i = 0; i < props.size(); ++i) {
				const ReliquaryPropPlacement &p = props[i];
				if (p.objId == OBJ_BOOKSHELF || p.objId == OBJ_BOOKSHELFR
				    || p.objId == OBJ_BOOKCASEL || p.objId == OBJ_BOOKCASER) {
					const bool leftWallFacingSE = (p.objId == OBJ_BOOKSHELF || p.objId == OBJ_BOOKCASEL);
					const Point backWorld = leftWallFacingSE
					    ? Point { p.worldTile.x - 1, p.worldTile.y }
					    : Point { p.worldTile.x, p.worldTile.y - 1 };
					const int bmx = (backWorld.x - 16) / 2;
					const int bmy = (backWorld.y - 16) / 2;
					const bool validSolidBack = InDungeonBounds(backWorld)
					    && TileHasAny(dPiece[backWorld.x][backWorld.y], TileProperties::Solid)
					    && !TileHasAny(dPiece[p.worldTile.x][p.worldTile.y], TileProperties::Solid)
					    && (bmx >= 0 && bmx < DMAXX && bmy >= 0 && bmy < DMAXY)
					    && !IsCathedralWalkableMegaTile(dungeon[bmx][bmy])
					    && !IsCathedralGrateMegaTile(dungeon[bmx][bmy])
					    && !IsCathedralDoorMegaTile(dungeon[bmx][bmy])
					    && dungeon[bmx][bmy] != 15;
					if (!validSolidBack) {
						sum.floatingBookcasesSum++;
						EXPECT_TRUE(validSolidBack) << "Unbacked/mid-room bookshelf objId=" << static_cast<int>(p.objId)
						                            << " at world (" << p.worldTile.x << "," << p.worldTile.y << ") lvl=" << static_cast<int>(lvl) << " seed=" << seed;
					}
				}
			}

			// P2D Invariant 3: Universal Sarcophagus Clearance (cheb >= 4 world tiles from EVERY other prop, cheb >= 2 from every door/grate).
			for (size_t i = 0; i < props.size(); ++i) {
				if (props[i].objId != OBJ_SARC)
					continue;
				for (size_t j = 0; j < props.size(); ++j) {
					if (i == j)
						continue;
					const int cheb = TestChebyshev(props[i].worldTile, props[j].worldTile);
					if (cheb < 4) {
						sum.sarcClearanceViolationsSum++;
						EXPECT_GE(cheb, 4) << "Sarcophagus too close to objId=" << static_cast<int>(props[j].objId)
						                   << " cheb=" << cheb << " lvl=" << static_cast<int>(lvl) << " seed=" << seed;
					}
				}
				for (int dy = -2; dy <= 2; ++dy) {
					for (int dx = -2; dx <= 2; ++dx) {
						const Point adj = props[i].worldTile + Displacement { dx, dy };
						const int amx = (adj.x - 16) / 2;
						const int amy = (adj.y - 16) / 2;
						if (amx >= 0 && amx < DMAXX && amy >= 0 && amy < DMAXY) {
							const uint8_t t = dungeon[amx][amy];
							if (IsCathedralDoorMegaTile(t) || IsCathedralGrateMegaTile(t)) {
								sum.sarcClearanceViolationsSum++;
								EXPECT_FALSE(IsCathedralDoorMegaTile(t) || IsCathedralGrateMegaTile(t))
								    << "Sarcophagus within cheb 2 of door/grate lvl=" << static_cast<int>(lvl) << " seed=" << seed;
							}
						}
					}
				}
			}

			// P2D Invariant 4: Zero Freestanding / Unanchored Iron Grate Runs (both outer ends of every H/V grate run must be solid wall or door).
			auto isGrateAnchor = [](uint8_t t) {
				return !IsCathedralWalkableMegaTile(t) && t != 15;
			};
			for (int my = 1; my < DMAXY - 1; ++my) {
				int mx = 1;
				while (mx < DMAXX - 1) {
					if (dungeon[mx][my] != 36) { // kTileHFence
						mx++;
						continue;
					}
					const int x0 = mx;
					while (mx < DMAXX - 1 && dungeon[mx][my] == 36)
						mx++;
					const int x1 = mx - 1;
					if (!isGrateAnchor(dungeon[x0 - 1][my]) || !isGrateAnchor(dungeon[x1 + 1][my])) {
						sum.unanchoredGratesSum++;
						EXPECT_TRUE(isGrateAnchor(dungeon[x0 - 1][my]) && isGrateAnchor(dungeon[x1 + 1][my]))
						    << "Unanchored H-grate run x=" << x0 << ".." << x1 << " y=" << my << " lvl=" << static_cast<int>(lvl) << " seed=" << seed;
					}
				}
			}
			for (int mx = 1; mx < DMAXX - 1; ++mx) {
				int my = 1;
				while (my < DMAXY - 1) {
					if (dungeon[mx][my] != 35) { // kTileVFence
						my++;
						continue;
					}
					const int y0 = my;
					while (my < DMAXY - 1 && dungeon[mx][my] == 35)
						my++;
					const int y1 = my - 1;
					if (!isGrateAnchor(dungeon[mx][y0 - 1]) || !isGrateAnchor(dungeon[mx][y1 + 1])) {
						sum.unanchoredGratesSum++;
						EXPECT_TRUE(isGrateAnchor(dungeon[mx][y0 - 1]) && isGrateAnchor(dungeon[mx][y1 + 1]))
						    << "Unanchored V-grate run x=" << mx << " y=" << y0 << ".." << y1 << " lvl=" << static_cast<int>(lvl) << " seed=" << seed;
					}
				}
			}

			// P2D Invariant 5: Zero Floating Flame-Without-Torch Props (no bare OBJ_L1LIGHT / OBJ_TORCHL / OBJ_TORCHR on plain floor).
			for (size_t i = 0; i < props.size(); ++i) {
				const _object_id id = props[i].objId;
				if (id == OBJ_L1LIGHT || id == OBJ_TORCHL || id == OBJ_TORCHR) {
					sum.floatingFlamesSum++;
					EXPECT_NE(id, OBJ_L1LIGHT);
					EXPECT_NE(id, OBJ_TORCHL);
					EXPECT_NE(id, OBJ_TORCHR);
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
				EXPECT_FALSE(TileHasAny(dPiece[gReliquarySanctumAnchor.bossSpawnTile.x][gReliquarySanctumAnchor.bossSpawnTile.y], TileProperties::Solid));
				climaxWorld = gReliquarySanctumAnchor.bossSpawnTile;
			}

			const int sep = TestChebyshev(entranceWorld, climaxWorld);
			EXPECT_GE(sep, 36) << "lvl=" << static_cast<int>(lvl) << " seed=" << seed;
			sum.minSeparation = std::min(sum.minSeparation, sep);
			sum.separationSum += static_cast<uint64_t>(sep);

			// Vault & Gallery Alcove invariants: BOTH sides # = + #, airtight, 100% reachable through door.
			EXPECT_GE(st.galleryAlcoveCount, 6U);
			EXPECT_GE(gReliquaryVaultCount, isL2 ? 6U : 9U);

			std::array<std::array<bool, DMAXY>, DMAXX> visNoDoors {};
			std::array<std::array<bool, DMAXY>, DMAXX> visWithDoors {};
			const Point startMega { (ViewPosition.x - 16) / 2, (ViewPosition.y - 16) / 2 };
			RunIndependentMegaBfs(startMega, false, visNoDoors);
			RunIndependentMegaBfs(startMega, true, visWithDoors);

			const Point climaxMega { (climaxWorld.x - 16) / 2, (climaxWorld.y - 16) / 2 };
			EXPECT_TRUE(visWithDoors[climaxMega.x][climaxMega.y]);

			for (size_t v = 0; v < gReliquaryVaultCount; ++v) {
				const ReliquaryVaultAnchor &va = gReliquaryVaults[v];
				EXPECT_TRUE(va.hasGrate);
				Object *doorObj = FindObjectAtPosition(va.doorTile, true);
				EXPECT_NE(doorObj, nullptr) << "Missing closed door at vault " << v << " seed=" << seed;
				if (doorObj != nullptr) {
					EXPECT_TRUE(doorObj->isDoor());
					EXPECT_EQ(doorObj->_oVar4, 0);
					EXPECT_TRUE(TileHasAny(dPiece[va.doorTile.x][va.doorTile.y], TileProperties::Solid));
				}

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
				EXPECT_TRUE(foundGrateSol);

				const Point intMega { (va.interiorTile.x - 16) / 2, (va.interiorTile.y - 16) / 2 };
				EXPECT_FALSE(visNoDoors[intMega.x][intMega.y]) << "Vault/alcove leaked! v=" << v << " seed=" << seed;
				EXPECT_TRUE(visWithDoors[intMega.x][intMega.y]) << "Vault/alcove unreachable! v=" << v << " seed=" << seed;
			}

			// Patrol route invariants: 2 doorless loops, cheb >= 8 from stairs/portals, zero props/doors, reachable.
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
					EXPECT_TRUE(visWithDoors[wpMega.x][wpMega.y]);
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
	const double l1SolidPct = 100.0 * static_cast<double>(l1.solidAndGrateSum) / (kSweepSeeds * 1600.0);
	const double l2SolidPct = 100.0 * static_cast<double>(l2.solidAndGrateSum) / (kSweepSeeds * 1600.0);
	const double l1Ratio = l1PlayableMean / vanillaCathedralMean;
	const double l2Ratio = l2PlayableMean / vanillaCathedralMean;

	std::printf("\n=== RELIQUARY PHASE 2D 1,000-SEED METRICS SUMMARY ===\n");
	std::printf("Vanilla Cathedral Baseline (100 L1 + 100 L2): L1=%.1f, L2=%.1f, Mean=%.1f walkable mega-tiles\n",
	    vanillaL1Mean, vanillaL2Mean, vanillaCathedralMean);
	std::printf("Reliquary L1 (1000 seeds): fallback=%.2f%% (%d/1000), avgRetries=%.2f, playable=%.1f (%.2fx Cath), solid+wall+grate=%.1f%%, worstOpenSq=%zu, grates=%.1f, vaults=%.2f (gallery=%.1f), patrols=%.2f, minSep=%d, microNoise=%llu, floatingWalls=%llu, floatingBookcases=%llu, sarcClearanceViol=%llu, unanchoredGrates=%llu, floatingFlames=%llu, time=%.1fms\n",
	    l1FallbackPct, l1.fallbacks, static_cast<double>(l1.retriesSum) / kSweepSeeds,
	    l1PlayableMean, l1Ratio, l1SolidPct, l1.worstFeaturelessSq,
	    static_cast<double>(l1.grateSum) / kSweepSeeds,
	    static_cast<double>(l1.vaultSum) / kSweepSeeds,
	    static_cast<double>(l1.galleryAlcoveSum) / kSweepSeeds,
	    static_cast<double>(l1.patrolSum) / kSweepSeeds,
	    l1.minSeparation, static_cast<unsigned long long>(l1.microNoiseSum),
	    static_cast<unsigned long long>(l1.floatingWallStubsSum),
	    static_cast<unsigned long long>(l1.floatingBookcasesSum),
	    static_cast<unsigned long long>(l1.sarcClearanceViolationsSum),
	    static_cast<unsigned long long>(l1.unanchoredGratesSum),
	    static_cast<unsigned long long>(l1.floatingFlamesSum),
	    l1.elapsedMs);
	std::printf("  L1 Avg Props: bookcases=%.1f, lecterns=%.1f, tortures=%.1f, braziers=%.1f, torches=%.1f, containers=%.1f\n",
	    static_cast<double>(l1.bookcasesSum) / kSweepSeeds,
	    static_cast<double>(l1.lecternsSum) / kSweepSeeds,
	    static_cast<double>(l1.torturesSum) / kSweepSeeds,
	    static_cast<double>(l1.braziersSum) / kSweepSeeds,
	    static_cast<double>(l1.torchesSum) / kSweepSeeds,
	    static_cast<double>(l1.containersSum) / kSweepSeeds);
	std::printf("Reliquary L2 (1000 seeds): fallback=%.2f%% (%d/1000), avgRetries=%.2f, playable=%.1f (%.2fx Cath), solid+wall+grate=%.1f%%, worstOpenSq=%zu, grates=%.1f, vaults=%.2f (gallery=%.1f), patrols=%.2f, minSep=%d, microNoise=%llu, floatingWalls=%llu, floatingBookcases=%llu, sarcClearanceViol=%llu, unanchoredGrates=%llu, floatingFlames=%llu, time=%.1fms\n",
	    l2FallbackPct, l2.fallbacks, static_cast<double>(l2.retriesSum) / kSweepSeeds,
	    l2PlayableMean, l2Ratio, l2SolidPct, l2.worstFeaturelessSq,
	    static_cast<double>(l2.grateSum) / kSweepSeeds,
	    static_cast<double>(l2.vaultSum) / kSweepSeeds,
	    static_cast<double>(l2.galleryAlcoveSum) / kSweepSeeds,
	    static_cast<double>(l2.patrolSum) / kSweepSeeds,
	    l2.minSeparation, static_cast<unsigned long long>(l2.microNoiseSum),
	    static_cast<unsigned long long>(l2.floatingWallStubsSum),
	    static_cast<unsigned long long>(l2.floatingBookcasesSum),
	    static_cast<unsigned long long>(l2.sarcClearanceViolationsSum),
	    static_cast<unsigned long long>(l2.unanchoredGratesSum),
	    static_cast<unsigned long long>(l2.floatingFlamesSum),
	    l2.elapsedMs);
	std::printf("  L2 Avg Props: altars=%.1f, mcircles=%.1f, braziers=%.1f, torches=%.1f, bookcases=%.1f, containers=%.1f\n\n",
	    static_cast<double>(l2.altarsSum) / kSweepSeeds,
	    static_cast<double>(l2.mcirclesSum) / kSweepSeeds,
	    static_cast<double>(l2.braziersSum) / kSweepSeeds,
	    static_cast<double>(l2.torchesSum) / kSweepSeeds,
	    static_cast<double>(l2.bookcasesSum) / kSweepSeeds,
	    static_cast<double>(l2.containersSum) / kSweepSeeds);

	EXPECT_LT(l1.fallbacks, 10) << "L1 fallback rate must be < 1.0%";
	EXPECT_LT(l2.fallbacks, 10) << "L2 fallback rate must be < 1.0%";
	EXPECT_LE(l1.worstFeaturelessSq, 5U);
	EXPECT_LE(l2.worstFeaturelessSq, 5U);
	EXPECT_GE(l1SolidPct, 44.0);
	EXPECT_GE(l2SolidPct, 44.0);
	EXPECT_GE(l1Ratio, 1.15);
	EXPECT_LE(l1Ratio, 1.65);
	EXPECT_GE(l2Ratio, 1.15);
	EXPECT_LE(l2Ratio, 1.65);
	EXPECT_EQ(l1.microNoiseSum, 0U);
	EXPECT_EQ(l2.microNoiseSum, 0U);
	EXPECT_EQ(l1.floatingWallStubsSum, 0U);
	EXPECT_EQ(l2.floatingWallStubsSum, 0U);
	EXPECT_EQ(l1.floatingBookcasesSum, 0U);
	EXPECT_EQ(l2.floatingBookcasesSum, 0U);
	EXPECT_EQ(l1.sarcClearanceViolationsSum, 0U);
	EXPECT_EQ(l2.sarcClearanceViolationsSum, 0U);
	EXPECT_EQ(l1.unanchoredGratesSum, 0U);
	EXPECT_EQ(l2.unanchoredGratesSum, 0U);
	EXPECT_EQ(l1.floatingFlamesSum, 0U);
	EXPECT_EQ(l2.floatingFlamesSum, 0U);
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
		std::array<ReliquaryPropPlacement, kMaxReliquaryProps> props {};
		size_t propCount = 0;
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
		s.props = gReliquaryProps;
		s.propCount = gReliquaryPropCount;
		s.digest = gReliquaryGenStats.layoutDigest;
		return s;
	};

	for (uint8_t lvl : { static_cast<uint8_t>(kReliquaryLevel1), static_cast<uint8_t>(kReliquaryLevel2) }) {
		for (uint32_t i = 0; i < 32; ++i) {
			const uint32_t seed = 0xDEADBEEFU ^ (i * 0x9E3779B9U);
			PrepareLevelRun(lvl, seed);
			const Snapshot a = capture();

			PrepareLevelRun(lvl, seed ^ 0x12345678U);

			PrepareLevelRun(lvl, seed);
			const Snapshot b = capture();

			ASSERT_EQ(std::memcmp(a.dun.data(), b.dun.data(), sizeof(dungeon)), 0);
			ASSERT_EQ(std::memcmp(a.pdun.data(), b.pdun.data(), sizeof(pdungeon)), 0);
			ASSERT_EQ(a.viewPos, b.viewPos);
			ASSERT_EQ(a.returnPortal, b.returnPortal);
			ASSERT_EQ(a.vaultCount, b.vaultCount);
			ASSERT_EQ(a.routeCount, b.routeCount);
			ASSERT_EQ(a.propCount, b.propCount);
			for (size_t p = 0; p < a.propCount; ++p) {
				EXPECT_EQ(a.props[p].objId, b.props[p].objId);
				EXPECT_EQ(a.props[p].worldTile, b.props[p].worldTile);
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
			MyPlayer->plrlevel = 0;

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

			const PatrolRouteSpan routes = GetReliquaryWfcPatrolRoutes();
			ASSERT_GE(routes.size(), 1U);
			InitReliquaryPatrols(routes, seed);
			ASSERT_EQ(GetActiveReliquaryPatrolRouteCount(), routes.size());
			EXPECT_FALSE(IsMonsterPatrolling(counselorId));

			std::vector<int> doorIndices;
			for (int i = 0; i < ActiveObjectCount; ++i) {
				const int oi = ActiveObjects[i];
				if (Objects[oi].isDoor()) {
					ASSERT_EQ(Objects[oi]._oVar4, 0);
					doorIndices.push_back(oi);
				}
			}
			ASSERT_GE(doorIndices.size(), 6U);

			int exclusionIntrusions = 0;
			int doorOpens = 0;
			int stepMoves = 0;
			std::array<Point, 6> prevPos {};
			for (size_t i = 0; i < ids.size(); ++i)
				prevPos[i] = Monsters[static_cast<size_t>(ids[i])].position.tile;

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
					if (IsReliquaryTileExcludedFromPatrol(pos))
						exclusionIntrusions++;
				}
				for (int oi : doorIndices) {
					if (Objects[oi]._oVar4 != 0)
						doorOpens++;
				}
			}

			uint32_t totalLaps = 0;
			for (int mId : ids)
				totalLaps += gPatrolStates[static_cast<size_t>(mId)].completedLaps;

			EXPECT_EQ(exclusionIntrusions, 0);
			EXPECT_EQ(doorOpens, 0);
			EXPECT_GT(stepMoves, 40);
			EXPECT_GE(totalLaps, 2U);
		}
	}
}

TEST_F(ReliquaryWfcTest, VanillaCathedralZeroRegression)
{
	PrepareLevelRun(kReliquaryLevel2, 0xCAFEBABEU);
	ASSERT_GT(gReliquaryVaultCount, 0U);
	ASSERT_GT(gReliquaryPropCount, 0U);
	ASSERT_TRUE(gReliquarySanctumAnchor.valid);

	for (uint8_t vanillaLvl : { static_cast<uint8_t>(1), static_cast<uint8_t>(2) }) {
		PrepareLevelRun(vanillaLvl, 0x13572468U + vanillaLvl);
		EXPECT_EQ(gReliquaryVaultCount, 0U);
		EXPECT_EQ(gReliquaryPatrolRouteCount, 0U);
		EXPECT_EQ(gReliquaryPropCount, 0U);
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

	std::printf("\n=== RELIQUARY PHASE 2B ENRICHED ASCII FLOORPLAN DUMPS ===\n");
	std::printf("Legend: #=Wall ==Grate +=ClosedDoor P=Pillar E=Entrance D=StairsDown U=StairsUp *=BossAnchor o=PatrolLoop B=Bookcase L=Lectern T=Torture A=Altar O=MagicCircle F=Brazier/Torch S=Sarc/Chest .=Floor\n\n");

	for (uint32_t seed : kL1Seeds) {
		PrepareLevelRun(kReliquaryLevel1, seed);
		const std::string ascii = FormatReliquaryAsciiFloorplan();
		std::printf("--- L1 (Outer Containment Cloisters) seed=0x%08X playable=%zu solid+grate=%zu maxSq=%zu grates=%zu vaults=%zu props=%zu retries=%u fallback=%d ---\n%s\n",
		    seed,
		    gReliquaryGenStats.playableMegaTiles,
		    gReliquaryGenStats.solidMasonryMegaTiles + gReliquaryGenStats.grateMegaTiles,
		    gReliquaryGenStats.maxFeaturelessOpenSquare,
		    gReliquaryGenStats.grateMegaTiles,
		    gReliquaryGenStats.vaultCount,
		    gReliquaryPropCount,
		    gReliquaryGenStats.retries,
		    gReliquaryGenStats.usedFallback ? 1 : 0,
		    ascii.c_str());

		EXPECT_NE(ascii.find('E'), std::string::npos);
		EXPECT_NE(ascii.find('D'), std::string::npos);
		EXPECT_NE(ascii.find('='), std::string::npos);
		EXPECT_NE(ascii.find('+'), std::string::npos);
		EXPECT_NE(ascii.find('P'), std::string::npos);
		EXPECT_NE(ascii.find('o'), std::string::npos);
		EXPECT_NE(ascii.find('B'), std::string::npos);
		EXPECT_NE(ascii.find('L'), std::string::npos);
		EXPECT_NE(ascii.find('T'), std::string::npos);
		EXPECT_NE(ascii.find('S'), std::string::npos);
	}

	for (uint32_t seed : kL2Seeds) {
		PrepareLevelRun(kReliquaryLevel2, seed);
		const std::string ascii = FormatReliquaryAsciiFloorplan();
		std::printf("--- L2 (Inner Sanctum & Vault) seed=0x%08X playable=%zu solid+grate=%zu maxSq=%zu grates=%zu vaults=%zu props=%zu retries=%u fallback=%d ---\n%s\n",
		    seed,
		    gReliquaryGenStats.playableMegaTiles,
		    gReliquaryGenStats.solidMasonryMegaTiles + gReliquaryGenStats.grateMegaTiles,
		    gReliquaryGenStats.maxFeaturelessOpenSquare,
		    gReliquaryGenStats.grateMegaTiles,
		    gReliquaryGenStats.vaultCount,
		    gReliquaryPropCount,
		    gReliquaryGenStats.retries,
		    gReliquaryGenStats.usedFallback ? 1 : 0,
		    ascii.c_str());

		EXPECT_NE(ascii.find('E'), std::string::npos);
		EXPECT_NE(ascii.find('U'), std::string::npos);
		EXPECT_NE(ascii.find('*'), std::string::npos);
		EXPECT_EQ(ascii.find('D'), std::string::npos);
		EXPECT_NE(ascii.find('='), std::string::npos);
		EXPECT_NE(ascii.find('+'), std::string::npos);
		EXPECT_NE(ascii.find('P'), std::string::npos);
		EXPECT_NE(ascii.find('o'), std::string::npos);
		EXPECT_NE(ascii.find('A'), std::string::npos);
		EXPECT_NE(ascii.find('O'), std::string::npos);
		EXPECT_NE(ascii.find('F'), std::string::npos);
		EXPECT_NE(ascii.find('S'), std::string::npos);
	}
}

TEST_F(ReliquaryWfcTest, ReliquaryMusicTrackResolution)
{
	currlevel = kReliquaryLevel1;
	EXPECT_EQ(GetLevelMusic(DTYPE_CATHEDRAL), TMUSIC_RELIQUARY);
	EXPECT_STREQ(GetMusicTrackPath(TMUSIC_RELIQUARY), "music\\reliquary.mp3");

	currlevel = kReliquaryLevel2;
	EXPECT_EQ(GetLevelMusic(DTYPE_CATHEDRAL), TMUSIC_RELIQUARY);

	currlevel = 1;
	EXPECT_EQ(GetLevelMusic(DTYPE_CATHEDRAL), TMUSIC_CATHEDRAL);
	EXPECT_STREQ(GetMusicTrackPath(TMUSIC_CATHEDRAL), "music\\dlvla.wav");
}

TEST_F(ReliquaryWfcTest, MacroLayoutDiversityAndNonCollinearRouting)
{
	auto worldQuadrant = [](Point w) -> int {
		const int east = (w.x >= 56) ? 1 : 0;
		const int south = (w.y >= 56) ? 2 : 0;
		return east | south; // 0=NW, 1=NE, 2=SW, 3=SE
	};
	auto vectorOctant = [](Point from, Point to) -> int {
		const int dx = to.x - from.x;
		const int dy = to.y - from.y;
		const int east = (dx >= 0) ? 1 : 0;
		const int south = (dy >= 0) ? 2 : 0;
		return east | south; // 0=NW, 1=NE, 2=SW, 3=SE
	};
	auto hasSolidAlongStraightLine = [](Point a, Point b) -> bool {
		int x0 = a.x;
		int y0 = a.y;
		const int x1 = b.x;
		const int y1 = b.y;
		const int dx = std::abs(x1 - x0);
		const int sx = (x0 < x1) ? 1 : -1;
		const int dy = -std::abs(y1 - y0);
		const int sy = (y0 < y1) ? 1 : -1;
		int err = dx + dy;
		while (true) {
			if ((x0 != a.x || y0 != a.y) && (x0 != x1 || y0 != y1)) {
				if (InDungeonBounds({ x0, y0 }) && TileHasAny(dPiece[x0][y0], TileProperties::Solid))
					return true;
			}
			if (x0 == x1 && y0 == y1)
				break;
			const int e2 = 2 * err;
			if (e2 >= dy) {
				err += dy;
				x0 += sx;
			}
			if (e2 <= dx) {
				err += dx;
				y0 += sy;
			}
		}
		return false;
	};

	constexpr int kSeeds = 100;
	std::array<int, 4> l1QuadCounts {};
	std::array<int, 4> l2QuadCounts {};
	std::set<int> l1Quads;
	std::set<int> l1Vecs;
	std::set<std::pair<int, int>> l1Anchors;
	std::set<int> l2Quads;
	std::set<int> l2Vecs;
	std::set<std::pair<int, int>> l2Anchors;

	for (int s = 0; s < kSeeds; ++s) {
		const uint32_t l1Seed = 0x3C170000U + static_cast<uint32_t>(s) * 2654435761U;
		PrepareLevelRun(kReliquaryLevel1, l1Seed, ENTRY_MAIN);
		Point l1StairsWorld { -1, -1 };
		for (int t = 0; t < numtrigs; ++t) {
			if (trigs[t]._tmsg == WM_DIABNEXTLVL) {
				l1StairsWorld = trigs[t].position;
				break;
			}
		}
		ASSERT_TRUE(InDungeonBounds(l1StairsWorld));
		ASSERT_TRUE(InDungeonBounds(ReliquaryReturnPortalPos));
		const int q1 = worldQuadrant(l1StairsWorld);
		l1QuadCounts[static_cast<size_t>(q1)]++;
		l1Quads.insert(q1);
		l1Vecs.insert(vectorOctant(ReliquaryReturnPortalPos, l1StairsWorld));
		l1Anchors.insert({ (l1StairsWorld.x - 16) / 2, (l1StairsWorld.y - 16) / 2 });
		EXPECT_TRUE(hasSolidAlongStraightLine(ReliquaryReturnPortalPos, l1StairsWorld))
		    << "L1 straight-line corridor from entrance to stairs down detected on seed=" << l1Seed;

		const uint32_t l2Seed = 0x3C180000U + static_cast<uint32_t>(s) * 2654435761U;
		PrepareLevelRun(kReliquaryLevel2, l2Seed, ENTRY_MAIN);
		ASSERT_TRUE(gReliquarySanctumAnchor.valid);
		const Point bossWorld = gReliquarySanctumAnchor.bossSpawnTile;
		ASSERT_TRUE(InDungeonBounds(bossWorld));
		const int q2 = worldQuadrant(bossWorld);
		l2QuadCounts[static_cast<size_t>(q2)]++;
		l2Quads.insert(q2);
		l2Vecs.insert(vectorOctant(ViewPosition, bossWorld));
		l2Anchors.insert({ (bossWorld.x - 16) / 2, (bossWorld.y - 16) / 2 });
		EXPECT_TRUE(hasSolidAlongStraightLine(ViewPosition, bossWorld))
		    << "L2 straight-line corridor from stairs up to Arch-Warden Sanctum detected on seed=" << l2Seed;
	}

	std::printf("\n=== RELQ-P3C MACRO LAYOUT QUADRANT DISTRIBUTION (100 L1 + 100 L2 SEEDS) ===\n");
	std::printf("L1 Stairs-Down Quadrants: NW=%d, NE=%d, SW=%d, SE=%d (distinct anchors=%zu, distinct vectors=%zu)\n",
	    l1QuadCounts[0], l1QuadCounts[1], l1QuadCounts[2], l1QuadCounts[3], l1Anchors.size(), l1Vecs.size());
	std::printf("L2 Sanctum Boss Quadrants: NW=%d, NE=%d, SW=%d, SE=%d (distinct anchors=%zu, distinct vectors=%zu)\n\n",
	    l2QuadCounts[0], l2QuadCounts[1], l2QuadCounts[2], l2QuadCounts[3], l2Anchors.size(), l2Vecs.size());

	EXPECT_GE(l1Quads.size(), 3U);
	EXPECT_GE(l1Anchors.size(), 3U);
	EXPECT_GE(l1Vecs.size(), 3U);
	EXPECT_GE(l2Quads.size(), 3U);
	EXPECT_GE(l2Anchors.size(), 3U);
	EXPECT_GE(l2Vecs.size(), 3U);
}

TEST_F(ReliquaryWfcTest, ScriptoriumBookcasesFlushFilledAndLit)
{
	MakeLightTable();

	std::set<int> coveredLayouts;
	for (uint32_t s = 0; s < 32; ++s) {
		const uint32_t seed = 0x5B00C000U + s;
		InitLighting();
		std::memset(dLight, 15, sizeof(dLight));
		std::memset(dPreLight, 15, sizeof(dPreLight));
		PrepareLevelRun(kReliquaryLevel1, seed, ENTRY_MAIN);

		int westCount = 0;
		int northCount = 0;
		for (int i = 0; i < ActiveObjectCount; ++i) {
			const Object &obj = Objects[ActiveObjects[i]];
			EXPECT_NE(obj._otype, OBJ_BOOKSHELF) << "Empty OBJ_BOOKSHELF must not be spawned in Scriptorium";
			EXPECT_NE(obj._otype, OBJ_BOOKSHELFR) << "Empty OBJ_BOOKSHELFR must not be spawned in Scriptorium";
			if (obj._otype != OBJ_BOOKCASEL && obj._otype != OBJ_BOOKCASER)
				continue;

			const bool isLeft = (obj._otype == OBJ_BOOKCASEL);
			if (isLeft) {
				westCount++;
				EXPECT_EQ(obj._oAnimFrame, 3) << "OBJ_BOOKCASEL must render book-filled frame 3";
			} else {
				northCount++;
				EXPECT_EQ(obj._oAnimFrame, 4) << "OBJ_BOOKCASER must render book-filled frame 4";
			}
			EXPECT_TRUE(obj._oPreFlag) << "Scriptorium bookcase must have _oPreFlag=true";
			EXPECT_EQ(obj._oSelFlag, 0) << "Scriptorium bookcase must stay permanently filled (non-lootable)";

			const Point pos = obj.position;
			const Point back = isLeft ? Point { pos.x - 1, pos.y } : Point { pos.x, pos.y - 1 };
			const Point front = isLeft ? Point { pos.x + 1, pos.y } : Point { pos.x, pos.y + 1 };

			// Strictly flush against solid wall at distance == 1 world sub-tile (ZERO walkable gap behind!).
			ASSERT_TRUE(InDungeonBounds(back));
			ASSERT_TRUE(InDungeonBounds(front));
			EXPECT_TRUE(TileHasAny(dPiece[back.x][back.y], TileProperties::Solid))
			    << "Bookcase at (" << pos.x << "," << pos.y << ") has walkable gap at back (" << back.x << "," << back.y << ") on seed=" << seed;
			EXPECT_FALSE(TileHasAny(dPiece[pos.x][pos.y], TileProperties::Solid))
			    << "Bookcase tile (" << pos.x << "," << pos.y << ") must be walkable wall-flush sub-tile";

			// Unobstructed front floor tile.
			EXPECT_FALSE(TileHasAny(dPiece[front.x][front.y], TileProperties::Solid))
			    << "Bookcase front (" << front.x << "," << front.y << ") blocked by solid tile on seed=" << seed;
			EXPECT_EQ(dObject[front.x][front.y], 0)
			    << "Bookcase front (" << front.x << "," << front.y << ") obstructed by another object on seed=" << seed;

			// Clearly lit (dLight < 15) under Scriptorium candelabra illumination.
			EXPECT_LT(static_cast<int>(dLight[pos.x][pos.y]), 15)
			    << "Bookcase at (" << pos.x << "," << pos.y << ") is pitch-black (dLight=15) on seed=" << seed;
		}

		EXPECT_EQ(westCount, 4) << "Expected 4 West-wall OBJ_BOOKCASEL in Scriptorium on seed=" << seed;
		EXPECT_EQ(northCount, 4) << "Expected 4 North-wall OBJ_BOOKCASER in Scriptorium on seed=" << seed;

		const int quad = ((ReliquaryReturnPortalPos.x >= 56) ? 1 : 0) | ((ReliquaryReturnPortalPos.y >= 56) ? 2 : 0);
		coveredLayouts.insert(quad);
	}
	EXPECT_EQ(coveredLayouts.size(), 4U) << "ScriptoriumBookcasesFlushFilledAndLit must cover all 4 macro layouts";
}

} // namespace
} // namespace devilution
