/**
 * @file reliquary_wfc.h
 *
 * Phase 2 Structured Set-Piece + Coarse 2x2-Chunk Pure-Integer MRV WFC generator
 * for The Sealed Horadric Reliquary (levels 17-18) inside the unmodified 40x40
 * Cathedral mega-tile grid (112x112 world-tile grid).
 *
 * All sidecar state is transient, rebuilt deterministically from glSeedTbl[currlevel]
 * on every Reliquary level load, and cleared on non-Reliquary loads (zero struct,
 * save-format, packet, or Guard-table modifications).
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "engine/point.hpp"
#include "levels/gendung.h"
#include "levels/reliquary_patrol.h"

namespace devilution {

constexpr size_t kMaxReliquaryVaults = 6;
constexpr int kReliquaryChunkGridW = 19;
constexpr int kReliquaryChunkGridH = 19;
constexpr int kReliquaryWfcModuleCount = 23;
constexpr uint32_t kReliquaryWfcMaxRetries = 8;

struct ReliquaryVaultAnchor {
	Point doorTile { -1, -1 };
	Point interiorTile { -1, -1 };
	Point boundsMin { -1, -1 };
	Point boundsMax { -1, -1 };
	bool hasGrate = false;
};

struct ReliquarySanctumAnchor {
	bool valid = false;
	Point bossSpawnTile { -1, -1 };
	Point boundsMin { -1, -1 };
	Point boundsMax { -1, -1 };
};

struct ReliquaryGenStats {
	uint32_t retries = 0;
	bool usedFallback = false;
	uint64_t layoutDigest = 0;
	size_t vaultCount = 0;
	size_t patrolRouteCount = 0;
	size_t playableMegaTiles = 0;
	size_t lockedSetPieceMegaTiles = 0;
	size_t solidMasonryMegaTiles = 0;
	size_t grateMegaTiles = 0;
	size_t playableWorldTiles = 0;
	size_t microNoiseViolations = 0;
};

extern DVL_API_FOR_TEST std::array<ReliquaryVaultAnchor, kMaxReliquaryVaults> gReliquaryVaults;
extern DVL_API_FOR_TEST size_t gReliquaryVaultCount;
extern DVL_API_FOR_TEST ReliquarySanctumAnchor gReliquarySanctumAnchor;
extern DVL_API_FOR_TEST std::array<PatrolRoute, kMaxPatrolRoutes> gReliquaryPatrolRoutes;
extern DVL_API_FOR_TEST size_t gReliquaryPatrolRouteCount;
extern DVL_API_FOR_TEST ReliquaryGenStats gReliquaryGenStats;

/** Clears all transient Reliquary Phase 2 WFC sidecars (called on every level load). */
void ResetReliquaryWfcState();

/**
 * @brief Generates a Reliquary floor (L1 currlevel==17 or L2 currlevel==18) into
 * dungeon[DMAXX][DMAXY] and pdungeon[DMAXX][DMAXY] using Stage 1 pre-stamped
 * macro set pieces, Stage 2 coarse 2x2-chunk pure-integer MRV WFC, and Stage 3
 * BFS/socket/micro-noise verification + Cathedral l1.til materialization.
 */
void GenerateReliquaryLevel(uint32_t seed, lvl_entry entry);

/** Returns a span over the deterministic closed-loop PatrolRoutes emitted for this floor. */
PatrolRouteSpan GetReliquaryWfcPatrolRoutes();

/**
 * @brief Returns true if random Cathedral barrels/sarcophagi/wall traps must not spawn on
 * this world tile (protects doorless patrol cloisters, vault doorways/interiors,
 * entrance vestibule decompression hall, and the L2 Inner Sanctum boss arena).
 */
bool IsReliquaryClutterForbiddenTile(Point worldTile);

/** Cathedral mega-tile classification helpers (shared by generator & tests). */
bool IsCathedralWalkableMegaTile(uint8_t tileId);
bool IsCathedralGrateMegaTile(uint8_t tileId);
bool IsCathedralDoorMegaTile(uint8_t tileId);
bool IsCathedralSolidMasonryMegaTile(uint8_t tileId);

/** Internal Cathedral l1.til pipeline bridges implemented in drlg_l1.cpp. */
uint8_t GetCathedralBaseTileType(uint8_t tileId);
void ReliquaryBuildBaseWallsFromMask();
void ReliquaryApplyCathedralPolish();

/** Renders a clean 40x40 ASCII floorplan of the active Reliquary floor for inspection. */
std::string FormatReliquaryAsciiFloorplan();

} // namespace devilution
