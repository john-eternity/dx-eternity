/**
 * @file reliquary_wfc.cpp
 *
 * Phase 2B Structured Set-Piece + 3-Mega-Tile-Stride Coarse WFC generator
 * for The Sealed Horadric Reliquary (levels 17-18).
 *
 * Key architectural fixes over Phase 2A:
 *  - Uses a 13x13 coarse chunk grid at 3-mega-tile stride inside unmodified 40x40
 *    (13 * 3 + 1 = 40 exact; outer border 0/39 is always solid stone masonry).
 *  - Materializes every 1-mega-tile seam explicitly from solved WFC edge sockets:
 *    S_SOLID -> real interior masonry wall (#), S_OPEN -> walkable passage (.),
 *    S_GRATE -> iron grate viewing wall (=), set-piece doorways -> closed door (+).
 *  - Pre-stamps and furnishes all 4 hand-authored set pieces:
 *      1. Horadric Scriptorium (L1): bookcases, lecterns, pillars, grates, double doors
 *      2. Penitent Stockade (L1): NW/NE torture cells, doorless patrol loop, central sealed vault
 *      3. Arch-Warden Sanctum (L2): stepped-corner boss chamber, altar, magic circles, 4 braziers, double doors
 *      4. Sealed Reliquary Gallery (L1 & L2): central axial spine flanked on BOTH sides by # = + # grate+door alcoves
 *  - Pure integer MRV + AC-3 WFC (zero floats/log2) with deterministic prop sidecars.
 */
#include "levels/reliquary_wfc.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <queue>
#include <string>
#include <vector>

#include "engine/point.hpp"
#include "engine/random.hpp"
#include "levels/crypt.h"
#include "levels/gendung.h"
#include "objects.h"

namespace devilution {

std::array<ReliquaryVaultAnchor, kMaxReliquaryVaults> gReliquaryVaults {};
size_t gReliquaryVaultCount = 0;
ReliquarySanctumAnchor gReliquarySanctumAnchor {};
std::array<PatrolRoute, kMaxPatrolRoutes> gReliquaryPatrolRoutes {};
size_t gReliquaryPatrolRouteCount = 0;
std::array<ReliquaryPropPlacement, kMaxReliquaryProps> gReliquaryProps {};
size_t gReliquaryPropCount = 0;
ReliquaryGenStats gReliquaryGenStats {};

namespace {

// Cathedral l1.til mega-tile constants (mirrors Source/levels/drlg_l1.cpp Tile enum).
constexpr uint8_t kTileVWall = 1;
constexpr uint8_t kTileHWall = 2;
constexpr uint8_t kTileCorner = 3;
constexpr uint8_t kTileDWall = 4;
constexpr uint8_t kTileDArch = 5;
constexpr uint8_t kTileVWallEnd = 6;
constexpr uint8_t kTileHWallEnd = 7;
constexpr uint8_t kTileHArchEnd = 8;
constexpr uint8_t kTileVArchEnd = 9;
constexpr uint8_t kTileHArchVWall = 10;
constexpr uint8_t kTileVArch = 11;
constexpr uint8_t kTileHArch = 12;
constexpr uint8_t kTileFloor = 13;
constexpr uint8_t kTileHWallVArch = 14;
constexpr uint8_t kTilePillar = 15;
constexpr uint8_t kTileVCorner = 16;
constexpr uint8_t kTileHCorner = 17;
constexpr uint8_t kTileDirtHwall = 18;
constexpr uint8_t kTileDirtVwall = 19;
constexpr uint8_t kTileVDirtCorner = 20;
constexpr uint8_t kTileHDirtCorner = 21;
constexpr uint8_t kTileDirt = 22;
constexpr uint8_t kTileDirtHwallEnd = 23;
constexpr uint8_t kTileDirtVwallEnd = 24;
constexpr uint8_t kTileVDoor = 25;
constexpr uint8_t kTileHDoor = 26;
constexpr uint8_t kTileHFenceVWall = 27;
constexpr uint8_t kTileDFence = 29;
constexpr uint8_t kTileVFenceEnd = 32;
constexpr uint8_t kTileVFence = 35;
constexpr uint8_t kTileHFence = 36;
constexpr uint8_t kTileHWallVFence = 37;
constexpr uint8_t kTileHArchVFence = 38;
constexpr uint8_t kTileStairsDownMin = 57;
constexpr uint8_t kTileStairsDownMax = 62;
constexpr uint8_t kTileStairsUpMin = 63;
constexpr uint8_t kTileStairsUpMax = 68;
constexpr uint8_t kTileDirtHWall2 = 199;
constexpr uint8_t kTileDirtVWall2 = 200;
constexpr uint8_t kTileDirtCorner2 = 202;
constexpr uint8_t kTileDirtHWallEnd2 = 204;
constexpr uint8_t kTileDirtVWallEnd2 = 205;

// Standard Cathedral STAIRSDOWN miniset (identical to drlg_l1.cpp).
const Miniset kReliquaryStairsDown {
	{ 4, 3 },
	{
	    { 13, 13, 13, 13 },
	    { 13, 13, 13, 13 },
	    { 13, 13, 13, 13 },
	},
	{
	    { 62, 57, 58, 0 },
	    { 61, 59, 60, 0 },
	    { 0, 0, 0, 0 },
	}
};

constexpr int kChunkW = kReliquaryChunkGridW;
constexpr int kChunkH = kReliquaryChunkGridH;
constexpr int kStride = kReliquaryChunkStride;

static_assert(kChunkW * kStride + 1 == DMAXX, "13x13 at 3-mega-tile stride must equal DMAXX (40)");
static_assert(kChunkH * kStride + 1 == DMAXY, "13x13 at 3-mega-tile stride must equal DMAXY (40)");

// Edge socket types on coarse 13x13 chunk seams.
enum EdgeSocket : uint8_t {
	S_SOLID = 0,
	S_OPEN = 1,
	S_GRATE = 2,
};

// Cardinal directions: 0=North(-Y), 1=East(+X), 2=South(+Y), 3=West(-X).
constexpr int kDirN = 0;
constexpr int kDirE = 1;
constexpr int kDirS = 2;
constexpr int kDirW = 3;
constexpr int kDirDx[4] = { 0, 1, 0, -1 };
constexpr int kDirDy[4] = { -1, 0, 1, 0 };
constexpr int kOppositeDir[4] = { kDirS, kDirW, kDirN, kDirE };

// 23 curated coarse architectural modules (each owns a 2x2 interior + 4 directional seams).
enum WfcModuleId : uint8_t {
	M_SOLID_MASONRY = 0,
	M_HALL_NS = 1,
	M_HALL_EW = 2,
	M_COLONNADE_NS = 3,
	M_COLONNADE_EW = 4,
	M_CORNER_NE = 5,
	M_CORNER_SE = 6,
	M_CORNER_SW = 7,
	M_CORNER_NW = 8,
	M_T_NORTH = 9,
	M_T_SOUTH = 10,
	M_T_EAST = 11,
	M_T_WEST = 12,
	M_CROSS_GALLERY = 13,
	M_GRATE_GALLERY_E = 14,
	M_GRATE_GALLERY_W = 15,
	M_GRATE_GALLERY_S = 16,
	M_GRATE_GALLERY_N = 17,
	M_ALCOVE_N = 18,
	M_ALCOVE_S = 19,
	M_ALCOVE_E = 20,
	M_ALCOVE_W = 21,
	M_BRAZIER_CHAMBER = 22,
	M_COUNT = 23,
};

static_assert(static_cast<int>(M_COUNT) == kReliquaryWfcModuleCount, "Module count mismatch");
constexpr uint32_t kAllModulesMask = (1U << M_COUNT) - 1U;

struct WfcModuleDef {
	WfcModuleId id;
	EdgeSocket edges[4]; // N, E, S, W
	bool walkable;
	bool isFourWay;
	bool isAlcove;
	bool isGrateGallery;
	bool isColonnade;
};

constexpr std::array<WfcModuleDef, M_COUNT> kModules = { {
    { M_SOLID_MASONRY,   { S_SOLID, S_SOLID, S_SOLID, S_SOLID }, false, false, false, false, false },
    { M_HALL_NS,         { S_OPEN,  S_SOLID, S_OPEN,  S_SOLID }, true,  false, false, false, false },
    { M_HALL_EW,         { S_SOLID, S_OPEN,  S_SOLID, S_OPEN  }, true,  false, false, false, false },
    { M_COLONNADE_NS,    { S_OPEN,  S_SOLID, S_OPEN,  S_SOLID }, true,  false, false, false, true  },
    { M_COLONNADE_EW,    { S_SOLID, S_OPEN,  S_SOLID, S_OPEN  }, true,  false, false, false, true  },
    { M_CORNER_NE,       { S_OPEN,  S_OPEN,  S_SOLID, S_SOLID }, true,  false, false, false, false },
    { M_CORNER_SE,       { S_SOLID, S_OPEN,  S_OPEN,  S_SOLID }, true,  false, false, false, false },
    { M_CORNER_SW,       { S_SOLID, S_SOLID, S_OPEN,  S_OPEN  }, true,  false, false, false, false },
    { M_CORNER_NW,       { S_OPEN,  S_SOLID, S_SOLID, S_OPEN  }, true,  false, false, false, false },
    { M_T_NORTH,         { S_OPEN,  S_OPEN,  S_SOLID, S_OPEN  }, true,  false, false, false, false },
    { M_T_SOUTH,         { S_SOLID, S_OPEN,  S_OPEN,  S_OPEN  }, true,  false, false, false, false },
    { M_T_EAST,          { S_OPEN,  S_OPEN,  S_OPEN,  S_SOLID }, true,  false, false, false, false },
    { M_T_WEST,          { S_OPEN,  S_SOLID, S_OPEN,  S_OPEN  }, true,  false, false, false, false },
    { M_CROSS_GALLERY,   { S_OPEN,  S_OPEN,  S_OPEN,  S_OPEN  }, true,  true,  false, false, false },
    { M_GRATE_GALLERY_E, { S_OPEN,  S_GRATE, S_OPEN,  S_SOLID }, true,  false, false, true,  false },
    { M_GRATE_GALLERY_W, { S_OPEN,  S_SOLID, S_OPEN,  S_GRATE }, true,  false, false, true,  false },
    { M_GRATE_GALLERY_S, { S_SOLID, S_OPEN,  S_GRATE, S_OPEN  }, true,  false, false, true,  false },
    { M_GRATE_GALLERY_N, { S_GRATE, S_OPEN,  S_SOLID, S_OPEN  }, true,  false, false, true,  false },
    { M_ALCOVE_N,        { S_OPEN,  S_SOLID, S_SOLID, S_SOLID }, true,  false, true,  false, false },
    { M_ALCOVE_S,        { S_SOLID, S_SOLID, S_OPEN,  S_SOLID }, true,  false, true,  false, false },
    { M_ALCOVE_E,        { S_SOLID, S_OPEN,  S_SOLID, S_SOLID }, true,  false, true,  false, false },
    { M_ALCOVE_W,        { S_SOLID, S_SOLID, S_SOLID, S_OPEN  }, true,  false, true,  false, false },
    { M_BRAZIER_CHAMBER, { S_OPEN,  S_OPEN,  S_OPEN,  S_OPEN  }, true,  true,  false, false, false },
} };

enum BlueprintZone : uint8_t {
	ZONE_LOCKED = 0,
	ZONE_SPINE = 1,
	ZONE_VAULT_WING = 2,
	ZONE_PATROL_BUFFER = 3,
	ZONE_OUTER_CLOISTER = 4,
	ZONE_COUNT = 5,
};

// Pure-integer zone weights per module (zero floats!).
constexpr uint16_t kZoneWeights[ZONE_COUNT][M_COUNT] = {
	// ZONE_LOCKED
	{ 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
	// ZONE_SPINE
	{ 14, 22, 22, 24, 24, 10, 10, 10, 10, 14, 14, 14, 14, 4, 14, 14, 14, 14, 6, 6, 6, 6, 6 },
	// ZONE_VAULT_WING
	{ 22, 20, 20, 10, 10, 14, 14, 14, 14, 14, 14, 14, 14, 4, 22, 22, 22, 22, 10, 10, 10, 10, 6 },
	// ZONE_PATROL_BUFFER (zero brazier clutter)
	{ 20, 22, 22, 8, 8, 12, 12, 12, 12, 12, 12, 12, 12, 3, 20, 20, 20, 20, 6, 6, 6, 6, 0 },
	// ZONE_OUTER_CLOISTER (heavier solid masonry framing)
	{ 34, 16, 16, 6, 6, 12, 12, 12, 12, 10, 10, 10, 10, 2, 16, 16, 16, 16, 10, 10, 10, 10, 4 },
};

constexpr int Popcount32(uint32_t x)
{
	x = x - ((x >> 1U) & 0x55555555U);
	x = (x & 0x33333333U) + ((x >> 2U) & 0x33333333U);
	return static_cast<int>((((x + (x >> 4U)) & 0x0F0F0F0FU) * 0x01010101U) >> 24U);
}

constexpr int ChebyshevDist(Point a, Point b)
{
	const int dx = a.x >= b.x ? (a.x - b.x) : (b.x - a.x);
	const int dy = a.y >= b.y ? (a.y - b.y) : (b.y - a.y);
	return dx >= dy ? dx : dy;
}

bool AreSocketsCompatible(EdgeSocket a, EdgeSocket b)
{
	if (a == S_SOLID && b == S_SOLID)
		return true;
	if (a == S_OPEN && b == S_OPEN)
		return true;
	if ((a == S_GRATE && b == S_OPEN) || (a == S_OPEN && b == S_GRATE))
		return true;
	if (a == S_GRATE && b == S_GRATE)
		return true;
	return false;
}

struct CompatTable {
	std::array<std::array<uint32_t, 4>, M_COUNT> mask {};

	CompatTable()
	{
		for (int a = 0; a < M_COUNT; ++a) {
			for (int d = 0; d < 4; ++d) {
				uint32_t m = 0;
				const int opp = kOppositeDir[d];
				for (int b = 0; b < M_COUNT; ++b) {
					if (!AreSocketsCompatible(kModules[a].edges[d], kModules[b].edges[opp]))
						continue;
					// Ban adjacent 4-way chambers (prevents empty square box-room spam).
					if (kModules[a].isFourWay && kModules[b].isFourWay)
						continue;
					// Ban isolated alcove-to-alcove 2-chunk pockets.
					if (kModules[a].isAlcove && kModules[b].isAlcove && kModules[a].edges[d] == S_OPEN)
						continue;
					m |= (1U << static_cast<uint32_t>(b));
				}
				mask[a][d] = m;
			}
		}
	}
};

const CompatTable &GetCompatTable()
{
	static const CompatTable table;
	return table;
}

// Transient bitsets rebuilt on every Reliquary floor load and cleared on reset.
Bitset2d<DMAXX, DMAXY> gClutterForbiddenMega;
Bitset2d<DMAXX, DMAXY> gPatrolLoopMega;
Bitset2d<DMAXX, DMAXY> gLockedPlayableMega;
Bitset2d<DMAXX, DMAXY> gPropOccupiedMega;
Bitset2d<DMAXX, DMAXY> gSanctumOrVestibuleMega;
Bitset2d<MAXDUNX, MAXDUNY> gReachableFromEntranceWorld;
bool gReachableFromEntranceComputed = false;
Point gReliquaryEntranceWorldTile { -1, -1 };

struct VaultRecordPlan {
	Point doorMega { -1, -1 };
	Point grateMega { -1, -1 };
	Point interiorMegaMin { -1, -1 };
	Point interiorMegaMax { -1, -1 };
	bool isGalleryAlcove = false;
};

struct PatrolLoopPlan {
	std::array<Point, 4> cornersMega {};
};

struct FloorBlueprint {
	bool isL2 = false;
	bool flipY = false;

	std::array<std::array<BlueprintZone, kChunkH>, kChunkW> zone {};
	std::array<std::array<uint32_t, kChunkH>, kChunkW> initialDomain {};
	std::array<std::array<bool, kChunkH>, kChunkW> isSetPieceChunk {};
	std::array<std::array<bool, kChunkH>, kChunkW> isPinned {};
	std::array<std::array<bool, kChunkH>, kChunkW> isLockedSolid {};
	std::array<std::array<bool, kChunkH>, kChunkW> isOpenChunkRequired {};

	std::vector<Point> requiredOpenChunks;
	std::vector<VaultRecordPlan> vaultPlans;
	std::vector<PatrolLoopPlan> patrolPlans;

	// Key anchor chunk / mega coordinates.
	Point entranceChunk { 2, 6 };
	int scriptoriumY0 = 4;
	int stockadeY0 = 28;
};

uint32_t MaskWithEdge(int dir, EdgeSocket required)
{
	uint32_t m = 0;
	for (int i = 0; i < M_COUNT; ++i) {
		if (kModules[i].edges[dir] == required)
			m |= (1U << static_cast<uint32_t>(i));
	}
	return m;
}

uint32_t MaskOpenChunks()
{
	uint32_t m = 0;
	for (int i = 0; i < M_COUNT; ++i) {
		if (kModules[i].walkable)
			m |= (1U << static_cast<uint32_t>(i));
	}
	return m;
}

void PinSetPieceChunk(FloorBlueprint &bp, int cx, int cy, bool walkable)
{
	if (cx < 0 || cx >= kChunkW || cy < 0 || cy >= kChunkH)
		return;
	bp.zone[cx][cy] = ZONE_LOCKED;
	bp.isSetPieceChunk[cx][cy] = true;
	bp.isPinned[cx][cy] = true;
	bp.isLockedSolid[cx][cy] = !walkable;
	bp.initialDomain[cx][cy] = walkable ? (1U << M_CROSS_GALLERY) : (1U << M_SOLID_MASONRY);
}

void RequireOpenWfcChunk(FloorBlueprint &bp, int cx, int cy)
{
	if (cx < 0 || cx >= kChunkW || cy < 0 || cy >= kChunkH)
		return;
	if (bp.isPinned[cx][cy])
		return;
	bp.isOpenChunkRequired[cx][cy] = true;
	bp.initialDomain[cx][cy] &= MaskOpenChunks();
	bp.requiredOpenChunks.push_back({ cx, cy });
}

void BuildStage1Blueprint(FloorBlueprint &bp, bool isL2, uint32_t attemptSeed)
{
	bp = {};
	bp.isL2 = isL2;
	bp.flipY = ((attemptSeed & 1U) != 0U);
	bp.scriptoriumY0 = bp.flipY ? 28 : 4;
	bp.stockadeY0 = bp.flipY ? 4 : 28;

	// Default blueprint zones & full domains on 13x13 chunk grid.
	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			BlueprintZone z = ZONE_VAULT_WING;
			if (cx == 0 || cx == kChunkW - 1 || cy == 0 || cy == kChunkH - 1) {
				z = ZONE_OUTER_CLOISTER;
			} else if (cy >= 5 && cy <= 7) {
				z = ZONE_SPINE;
			}
			bp.zone[cx][cy] = z;
			bp.initialDomain[cx][cy] = kAllModulesMask;
		}
	}

	// Solid outer boundary edges on 13x13 grid.
	for (int cx = 0; cx < kChunkW; ++cx) {
		bp.initialDomain[cx][0] &= MaskWithEdge(kDirN, S_SOLID);
		bp.initialDomain[cx][kChunkH - 1] &= MaskWithEdge(kDirS, S_SOLID);
	}
	for (int cy = 0; cy < kChunkH; ++cy) {
		bp.initialDomain[0][cy] &= MaskWithEdge(kDirW, S_SOLID);
		bp.initialDomain[kChunkW - 1][cy] &= MaskWithEdge(kDirE, S_SOLID);
	}

	// 1. Entrance Vestibule: cx=0..1, cy=5..7.
	for (int cx = 0; cx <= 1; ++cx) {
		for (int cy = 5; cy <= 7; ++cy) {
			PinSetPieceChunk(bp, cx, cy, true);
		}
	}
	if (isL2) {
		// Solid Dirt behind L2 L5STAIRSUP at (2, 14).
		PinSetPieceChunk(bp, 0, 4, false);
		PinSetPieceChunk(bp, 1, 4, false);
		// Open south flanking grate viewing gallery.
		RequireOpenWfcChunk(bp, 0, 8);
		RequireOpenWfcChunk(bp, 1, 8);
	} else {
		// Open BOTH north & south flanking grate viewing galleries around L1 Vestibule.
		RequireOpenWfcChunk(bp, 0, 4);
		RequireOpenWfcChunk(bp, 1, 4);
		RequireOpenWfcChunk(bp, 0, 8);
		RequireOpenWfcChunk(bp, 1, 8);
	}

	// 2. Central Axial Spine + Sealed Reliquary Gallery (BOTH L1 & L2):
	//    Spine hallway cy=6; North alcoves at cx={3,5,7}, cy=5; South alcoves at cx={3,5,7}, cy=7.
	const int spineEndCx = isL2 ? 8 : 9;
	for (int cx = 2; cx <= spineEndCx; ++cx) {
		PinSetPieceChunk(bp, cx, 6, true);
	}
	for (int cx : { 3, 5, 7 }) {
		PinSetPieceChunk(bp, cx, 5, false); // Airtight alcove stamped explicitly in Stage 3.
		PinSetPieceChunk(bp, cx, 7, false);
	}
	// Spine cross-passage chunks linking spine to North & South WFC wings.
	for (int cx : { 2, 4, 6, 8 }) {
		PinSetPieceChunk(bp, cx, 5, true);
		PinSetPieceChunk(bp, cx, 7, true);
		RequireOpenWfcChunk(bp, cx, 4);
		RequireOpenWfcChunk(bp, cx, 8);
	}
	if (!isL2) {
		PinSetPieceChunk(bp, 9, 5, true);
		PinSetPieceChunk(bp, 9, 7, true);
	}

	// 3. Floor Climax Set Piece:
	if (!isL2) {
		// L1 Guarded Stairwell: cx=10..12, cy=5..7.
		for (int cx = 10; cx <= 12; ++cx) {
			for (int cy = 5; cy <= 7; ++cy) {
				PinSetPieceChunk(bp, cx, cy, true);
			}
		}
		// Ensure north & south wing access around stairwell.
		RequireOpenWfcChunk(bp, 10, 4);
		RequireOpenWfcChunk(bp, 10, 8);
	} else {
		// L2 Arch-Warden Sanctum: cx=9..12, cy=5..7.
		for (int cx = 9; cx <= 12; ++cx) {
			for (int cy = 5; cy <= 7; ++cy) {
				PinSetPieceChunk(bp, cx, cy, true);
			}
		}
	}

	// 4. L1 Hand-Authored Wing Set Pieces vs L2 Twin Guard Cloisters:
	if (!isL2) {
		const int scrCy0 = bp.flipY ? 9 : 1;
		const int stkCy0 = bp.flipY ? 1 : 9;

		// Set Piece #1: Horadric Scriptorium (cx=1..4, cy=scrCy0..scrCy0+2).
		for (int cx = 1; cx <= 4; ++cx) {
			for (int dy = 0; dy < 3; ++dy) {
				PinSetPieceChunk(bp, cx, scrCy0 + dy, false); // Stamped explicitly in Stage 3.
			}
		}
		// Require open perimeter galleries around Scriptorium grates & double entry doors.
		const int scrOuterCy = bp.flipY ? 12 : 0;
		const int scrDoorCy = bp.flipY ? 8 : 4;
		RequireOpenWfcChunk(bp, 1, scrOuterCy);
		RequireOpenWfcChunk(bp, 3, scrOuterCy);
		RequireOpenWfcChunk(bp, 0, scrCy0 + 1);
		RequireOpenWfcChunk(bp, 5, scrCy0 + 1);
		RequireOpenWfcChunk(bp, 2, scrDoorCy);
		RequireOpenWfcChunk(bp, 3, scrDoorCy);

		// Set Piece #2: Penitent Stockade (cx=6..9, cy=stkCy0..stkCy0+2).
		for (int cx = 6; cx <= 9; ++cx) {
			for (int dy = 0; dy < 3; ++dy) {
				PinSetPieceChunk(bp, cx, stkCy0 + dy, false); // Stamped explicitly in Stage 3.
			}
		}
		const int stkDoorCy = bp.flipY ? 4 : 8;
		RequireOpenWfcChunk(bp, 7, stkDoorCy);
		RequireOpenWfcChunk(bp, 8, stkDoorCy);

		// L1 2nd Doorless Patrol Cloister in the opposite wing from Stockade (cx=6..8, cy=scrCy0..scrCy0+1).
		for (int cx = 6; cx <= 8; ++cx) {
			for (int dy = 0; dy < 2; ++dy) {
				PinSetPieceChunk(bp, cx, scrCy0 + dy, true);
			}
		}
		// Patrol buffer zone around the cloister.
		for (int cx = 5; cx <= 9; ++cx) {
			for (int cy = std::max(0, scrCy0 - 1); cy <= std::min(kChunkH - 1, scrCy0 + 2); ++cy) {
				if (!bp.isPinned[cx][cy])
					bp.zone[cx][cy] = ZONE_PATROL_BUFFER;
			}
		}
		RequireOpenWfcChunk(bp, 6, scrDoorCy);
	} else {
		// L2 Twin Symmetrical Doorless Patrol Cloisters (cx=3..5, cy=1..2 and cy=10..11).
		for (int cx = 3; cx <= 5; ++cx) {
			PinSetPieceChunk(bp, cx, 1, true);
			PinSetPieceChunk(bp, cx, 2, true);
			PinSetPieceChunk(bp, cx, 10, true);
			PinSetPieceChunk(bp, cx, 11, true);
		}
		for (int cx = 2; cx <= 6; ++cx) {
			for (int cy : { 0, 3, 9, 12 }) {
				if (!bp.isPinned[cx][cy])
					bp.zone[cx][cy] = ZONE_PATROL_BUFFER;
			}
		}
		// Symmetrical carved-masonry structural piers in the East wings (prevent >5x5 empty caverns).
		PinSetPieceChunk(bp, 7, 2, false);
		PinSetPieceChunk(bp, 10, 2, false);
		PinSetPieceChunk(bp, 7, 10, false);
		PinSetPieceChunk(bp, 10, 10, false);

		RequireOpenWfcChunk(bp, 4, 3);
		RequireOpenWfcChunk(bp, 4, 9);
		RequireOpenWfcChunk(bp, 1, 2);
		RequireOpenWfcChunk(bp, 1, 10);
		RequireOpenWfcChunk(bp, 8, 2);
		RequireOpenWfcChunk(bp, 8, 10);
		RequireOpenWfcChunk(bp, 11, 2);
		RequireOpenWfcChunk(bp, 11, 10);
	}
}

struct ChunkSolveResult {
	bool solved = false;
	std::array<std::array<WfcModuleId, kChunkH>, kChunkW> mod {};
	// Explicit seam states:
	// seamE[cx][cy] is the seam between (cx, cy) and (cx+1, cy) for cx in 0..kChunkW-2.
	// seamS[cx][cy] is the seam between (cx, cy) and (cx, cy+1) for cy in 0..kChunkH-2.
	std::array<std::array<EdgeSocket, kChunkH>, kChunkW> seamE {};
	std::array<std::array<EdgeSocket, kChunkH>, kChunkW> seamS {};
};

bool PropagateAc3(
    std::array<std::array<uint32_t, kChunkH>, kChunkW> &domain,
    const std::array<std::array<bool, kChunkH>, kChunkW> &pinned,
    std::vector<Point> &queue)
{
	const CompatTable &compat = GetCompatTable();
	size_t head = 0;
	while (head < queue.size()) {
		const Point cur = queue[head++];
		const uint32_t curMask = domain[cur.x][cur.y];
		if (curMask == 0U)
			return false;

		for (int d = 0; d < 4; ++d) {
			const int nx = cur.x + kDirDx[d];
			const int ny = cur.y + kDirDy[d];
			if (nx < 0 || nx >= kChunkW || ny < 0 || ny >= kChunkH)
				continue;
			if (pinned[nx][ny])
				continue;

			uint32_t allowed = 0U;
			uint32_t bits = curMask;
			while (bits != 0U) {
				const uint32_t lsb = bits & (~bits + 1U);
				const int mIdx = Popcount32(lsb - 1U);
				allowed |= compat.mask[mIdx][d];
				bits ^= lsb;
			}

			const uint32_t prev = domain[nx][ny];
			const uint32_t next = prev & allowed;
			if (next == 0U)
				return false;
			if (next != prev) {
				domain[nx][ny] = next;
				queue.push_back({ nx, ny });
			}
		}
	}
	return true;
}

void ExtractSeamsFromModules(const FloorBlueprint &bp, ChunkSolveResult &out)
{
	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			out.seamE[cx][cy] = S_SOLID;
			out.seamS[cx][cy] = S_SOLID;
		}
	}

	auto resolveEdge = [](WfcModuleId a, int dirA, WfcModuleId b, int dirB) -> EdgeSocket {
		if (!kModules[a].walkable || !kModules[b].walkable)
			return S_SOLID;
		const EdgeSocket ea = kModules[a].edges[dirA];
		const EdgeSocket eb = kModules[b].edges[dirB];
		if (ea == S_OPEN && eb == S_OPEN)
			return S_OPEN;
		if ((ea == S_GRATE && eb != S_SOLID) || (eb == S_GRATE && ea != S_SOLID))
			return S_GRATE;
		return S_SOLID;
	};

	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			if (cx + 1 < kChunkW) {
				if (bp.isSetPieceChunk[cx][cy] && bp.isSetPieceChunk[cx + 1][cy]) {
					out.seamE[cx][cy] = (kModules[out.mod[cx][cy]].walkable && kModules[out.mod[cx + 1][cy]].walkable)
					    ? S_OPEN
					    : S_SOLID;
				} else if (bp.isSetPieceChunk[cx][cy] != bp.isSetPieceChunk[cx + 1][cy]) {
					out.seamE[cx][cy] = S_SOLID;
				} else {
					out.seamE[cx][cy] = resolveEdge(out.mod[cx][cy], kDirE, out.mod[cx + 1][cy], kDirW);
				}
			}
			if (cy + 1 < kChunkH) {
				if (bp.isSetPieceChunk[cx][cy] && bp.isSetPieceChunk[cx][cy + 1]) {
					out.seamS[cx][cy] = (kModules[out.mod[cx][cy]].walkable && kModules[out.mod[cx][cy + 1]].walkable)
					    ? S_OPEN
					    : S_SOLID;
				} else if (bp.isSetPieceChunk[cx][cy] != bp.isSetPieceChunk[cx][cy + 1]) {
					out.seamS[cx][cy] = S_SOLID;
				} else {
					out.seamS[cx][cy] = resolveEdge(out.mod[cx][cy], kDirS, out.mod[cx][cy + 1], kDirN);
				}
			}
		}
	}
}

bool SolveCoarseWfc(const FloorBlueprint &bp, int targetOpenWingChunks, ChunkSolveResult &out)
{
	out = {};
	std::array<std::array<uint32_t, kChunkH>, kChunkW> domain = bp.initialDomain;

	int currentOpen = 0;
	int remainingFree = 0;
	std::vector<Point> ac3Queue;
	ac3Queue.reserve(static_cast<size_t>(kChunkW * kChunkH * 4));

	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			if (!bp.isPinned[cx][cy]) {
				remainingFree++;
				if (bp.isOpenChunkRequired[cx][cy]) {
					ac3Queue.push_back({ cx, cy });
				}
			}
		}
	}

	if (!PropagateAc3(domain, bp.isPinned, ac3Queue))
		return false;

	// Pure-integer MRV collapse loop (zero floats / std::log2!).
	while (true) {
		int bestPop = 999;
		Point bestCell { -1, -1 };
		int tieCount = 0;

		for (int cy = 0; cy < kChunkH; ++cy) {
			for (int cx = 0; cx < kChunkW; ++cx) {
				if (bp.isPinned[cx][cy])
					continue;
				const uint32_t mask = domain[cx][cy];
				const int pop = Popcount32(mask);
				if (pop == 0)
					return false;
				if (pop == 1)
					continue;
				if (pop < bestPop) {
					bestPop = pop;
					bestCell = { cx, cy };
					tieCount = 1;
				} else if (pop == bestPop) {
					tieCount++;
					if (GenerateRnd(tieCount) == 0) {
						bestCell = { cx, cy };
					}
				}
			}
		}

		if (bestCell.x < 0)
			break;

		const uint32_t mask = domain[bestCell.x][bestCell.y];
		const BlueprintZone zone = bp.zone[bestCell.x][bestCell.y];

		const bool steerSolid = (currentOpen >= targetOpenWingChunks + 6);
		const bool steerOpen = (currentOpen + remainingFree <= targetOpenWingChunks + 8);

		uint32_t totalWeight = 0U;
		std::array<uint32_t, M_COUNT> weights {};
		for (int m = 0; m < M_COUNT; ++m) {
			if ((mask & (1U << static_cast<uint32_t>(m))) == 0U)
				continue;
			uint32_t w = kZoneWeights[zone][m];
			if (w > 0U) {
				if (m == M_SOLID_MASONRY) {
					if (steerSolid)
						w *= 4U;
					else if (steerOpen)
						w = std::max<uint32_t>(1U, w / 4U);
				} else if (steerOpen) {
					w *= 3U;
				} else if (steerSolid) {
					w = std::max<uint32_t>(1U, w / 3U);
				}
			}
			weights[m] = w;
			totalWeight += w;
		}

		if (totalWeight == 0U) {
			for (int m = 0; m < M_COUNT; ++m) {
				if ((mask & (1U << static_cast<uint32_t>(m))) != 0U) {
					weights[m] = 1U;
					totalWeight += 1U;
				}
			}
		}

		uint32_t pick = static_cast<uint32_t>(GenerateRnd(static_cast<int32_t>(totalWeight)));
		int chosen = M_SOLID_MASONRY;
		for (int m = 0; m < M_COUNT; ++m) {
			if (weights[m] == 0U)
				continue;
			if (pick < weights[m]) {
				chosen = m;
				break;
			}
			pick -= weights[m];
		}

		domain[bestCell.x][bestCell.y] = (1U << static_cast<uint32_t>(chosen));
		remainingFree--;
		if (kModules[chosen].walkable)
			currentOpen++;

		ac3Queue.clear();
		ac3Queue.push_back(bestCell);
		if (!PropagateAc3(domain, bp.isPinned, ac3Queue))
			return false;
	}

	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			if (bp.isPinned[cx][cy]) {
				out.mod[cx][cy] = bp.isLockedSolid[cx][cy] ? M_SOLID_MASONRY : M_CROSS_GALLERY;
			} else {
				const uint32_t mask = domain[cx][cy];
				if (mask == 0U)
					return false;
				const uint32_t lsb = mask & (~mask + 1U);
				out.mod[cx][cy] = static_cast<WfcModuleId>(Popcount32(lsb - 1U));
			}
		}
	}

	ExtractSeamsFromModules(bp, out);
	out.solved = true;
	return true;
}

void BuildDeterministicMacroFallback(const FloorBlueprint &bp, ChunkSolveResult &out)
{
	out = {};
	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			const bool isH = (cy == 0 || cy == 4 || cy == 8 || cy == 12) && cx <= 10;
			const bool isV = (cx == 0 || cx == 6 || cx == 10);
			if (bp.isPinned[cx][cy]) {
				out.mod[cx][cy] = bp.isLockedSolid[cx][cy] ? M_SOLID_MASONRY : M_CROSS_GALLERY;
			} else if (isH && isV) {
				out.mod[cx][cy] = M_CROSS_GALLERY;
			} else if (isH) {
				out.mod[cx][cy] = M_HALL_EW;
			} else if (isV) {
				out.mod[cx][cy] = M_HALL_NS;
			} else if (bp.isOpenChunkRequired[cx][cy]) {
				out.mod[cx][cy] = M_T_NORTH;
			} else {
				out.mod[cx][cy] = M_SOLID_MASONRY;
			}
		}
	}
	ExtractSeamsFromModules(bp, out);
	out.solved = true;
}

// Connects every required open wing chunk to the central spine via explicit S_OPEN seams
// (never breaching set-piece locked walls) and prunes unreachable WFC wing pockets.
void StitchChunkSeams(const FloorBlueprint &bp, ChunkSolveResult &res)
{
	auto getSeam = [&](int cx, int cy, int dir) -> EdgeSocket {
		if (dir == kDirE && cx + 1 < kChunkW)
			return res.seamE[cx][cy];
		if (dir == kDirW && cx > 0)
			return res.seamE[cx - 1][cy];
		if (dir == kDirS && cy + 1 < kChunkH)
			return res.seamS[cx][cy];
		if (dir == kDirN && cy > 0)
			return res.seamS[cx][cy - 1];
		return S_SOLID;
	};

	auto setSeam = [&](int cx, int cy, int dir, EdgeSocket s) {
		if (dir == kDirE && cx + 1 < kChunkW)
			res.seamE[cx][cy] = s;
		else if (dir == kDirW && cx > 0)
			res.seamE[cx - 1][cy] = s;
		else if (dir == kDirS && cy + 1 < kChunkH)
			res.seamS[cx][cy] = s;
		else if (dir == kDirN && cy > 0)
			res.seamS[cx][cy - 1] = s;
	};

	// Explicitly open spine cross-passage seams into cy=4 and cy=8 at cx={2,4,6,8} (and L1 stairwell cx=10).
	for (int cx : { 2, 4, 6, 8 }) {
		if (kModules[res.mod[cx][4]].walkable)
			res.seamS[cx][4] = S_OPEN;
		if (kModules[res.mod[cx][8]].walkable)
			res.seamS[cx][7] = S_OPEN;
	}
	if (!bp.isL2) {
		if (kModules[res.mod[10][4]].walkable)
			res.seamS[10][4] = S_OPEN;
		if (kModules[res.mod[10][8]].walkable)
			res.seamS[10][7] = S_OPEN;
		// Connect L1 2nd Patrol Cloister (cx=6..8, cy=1..2 or cy=9..10) to wing corridor.
		if (!bp.flipY) {
			if (kModules[res.mod[6][3]].walkable)
				res.seamS[6][2] = S_OPEN;
		} else {
			if (kModules[res.mod[6][8]].walkable)
				res.seamS[6][8] = S_OPEN;
		}
	} else {
		// Connect L2 Twin Symmetrical Guard Cloisters (cy=1..2 and cy=10..11) to wing corridors.
		if (kModules[res.mod[4][3]].walkable)
			res.seamS[4][2] = S_OPEN;
		if (kModules[res.mod[4][9]].walkable)
			res.seamS[4][9] = S_OPEN;
	}

	auto runSeamBfs = [&](std::array<std::array<bool, kChunkH>, kChunkW> &vis) {
		vis = {};
		std::queue<Point> q;
		vis[bp.entranceChunk.x][bp.entranceChunk.y] = true;
		q.push(bp.entranceChunk);
		while (!q.empty()) {
			const Point p = q.front();
			q.pop();
			for (int d = 0; d < 4; ++d) {
				const int nx = p.x + kDirDx[d];
				const int ny = p.y + kDirDy[d];
				if (nx < 0 || nx >= kChunkW || ny < 0 || ny >= kChunkH)
					continue;
				if (vis[nx][ny] || !kModules[res.mod[nx][ny]].walkable)
					continue;
				if (getSeam(p.x, p.y, d) != S_OPEN)
					continue;
				vis[nx][ny] = true;
				q.push({ nx, ny });
			}
		}
	};

	std::array<std::array<bool, kChunkH>, kChunkW> vis {};
	runSeamBfs(vis);

	// Connect any unreached required open chunk via shortest path through non-locked-solid chunks.
	for (const Point &req : bp.requiredOpenChunks) {
		if (!kModules[res.mod[req.x][req.y]].walkable) {
			res.mod[req.x][req.y] = M_HALL_EW;
		}
		if (vis[req.x][req.y])
			continue;

		std::array<std::array<Point, kChunkH>, kChunkW> parent {};
		std::array<std::array<int, kChunkH>, kChunkW> parentDir {};
		std::array<std::array<bool, kChunkH>, kChunkW> seen {};
		std::queue<Point> q;
		seen[req.x][req.y] = true;
		parent[req.x][req.y] = { -1, -1 };
		q.push(req);
		Point hit { -1, -1 };

		while (!q.empty() && hit.x < 0) {
			const Point p = q.front();
			q.pop();
			for (int d = 0; d < 4; ++d) {
				const int nx = p.x + kDirDx[d];
				const int ny = p.y + kDirDy[d];
				if (nx < 0 || nx >= kChunkW || ny < 0 || ny >= kChunkH)
					continue;
				if (seen[nx][ny] || bp.isLockedSolid[nx][ny])
					continue;
				// Never carve through sealed set-piece exterior walls.
				if (bp.isSetPieceChunk[p.x][p.y] != bp.isSetPieceChunk[nx][ny]) {
					const bool allowedSpineCross = ((p.y == 4 && ny == 5) || (p.y == 5 && ny == 4)
					    || (p.y == 7 && ny == 8) || (p.y == 8 && ny == 7))
					    && (p.x == 2 || p.x == 4 || p.x == 6 || p.x == 8 || (!bp.isL2 && p.x == 10));
					const bool allowedCloisterLink = (bp.isL2 && ((p.y == 2 && ny == 3) || (p.y == 3 && ny == 2)
					    || (p.y == 9 && ny == 10) || (p.y == 10 && ny == 9)) && p.x >= 3 && p.x <= 5);
					const bool allowedL1CloisterLink = (!bp.isL2 && p.x >= 6 && p.x <= 8
					    && ((p.y == 2 && ny == 3) || (p.y == 3 && ny == 2)
					        || (p.y == 9 && ny == 10) || (p.y == 10 && ny == 9)));
					if (!allowedSpineCross && !allowedCloisterLink && !allowedL1CloisterLink)
						continue;
				}
				seen[nx][ny] = true;
				parent[nx][ny] = p;
				parentDir[nx][ny] = d;
				if (vis[nx][ny]) {
					hit = { nx, ny };
					break;
				}
				q.push({ nx, ny });
			}
		}

		if (hit.x >= 0) {
			Point cur = hit;
			while (parent[cur.x][cur.y].x >= 0) {
				const Point prev = parent[cur.x][cur.y];
				const int d = parentDir[cur.x][cur.y];
				if (!bp.isPinned[prev.x][prev.y] && !kModules[res.mod[prev.x][prev.y]].walkable) {
					res.mod[prev.x][prev.y] = (d == kDirE || d == kDirW) ? M_HALL_EW : M_HALL_NS;
				}
				setSeam(prev.x, prev.y, d, S_OPEN);
				cur = prev;
			}
			runSeamBfs(vis);
		}
	}

	// On L2, bridge disconnected walkable WFC wing components only while open wing chunk count < 62
	// so L2 stays cleanly within [690, 880] playable mega-tiles without exceeding solid+grate >= 44%.
	if (bp.isL2) {
		auto countWalkableChunks = [&]() {
			int cnt = 0;
			for (int cy = 0; cy < kChunkH; ++cy)
				for (int cx = 0; cx < kChunkW; ++cx)
					if (!bp.isPinned[cx][cy] && vis[cx][cy])
						cnt++;
			return cnt;
		};
		for (int pass = 0; pass < 4 && countWalkableChunks() < 62; ++pass) {
			bool bridged = false;
			for (int cy = 0; cy < kChunkH && countWalkableChunks() < 62; ++cy) {
				for (int cx = 0; cx < kChunkW && countWalkableChunks() < 62; ++cx) {
					if (bp.isPinned[cx][cy] || vis[cx][cy] || !kModules[res.mod[cx][cy]].walkable)
						continue;
					for (int d = 0; d < 4; ++d) {
						const int nx = cx + kDirDx[d];
						const int ny = cy + kDirDy[d];
						if (nx < 0 || nx >= kChunkW || ny < 0 || ny >= kChunkH)
							continue;
						if (!vis[nx][ny] || bp.isSetPieceChunk[nx][ny])
							continue;
						setSeam(cx, cy, d, S_OPEN);
						runSeamBfs(vis);
						bridged = true;
						break;
					}
				}
			}
			if (!bridged)
				break;
		}
	}

	// Prune any remaining unreachable unpinned WFC chunks back to solid carved masonry.
	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			if (!bp.isPinned[cx][cy] && kModules[res.mod[cx][cy]].walkable && !vis[cx][cy]) {
				res.mod[cx][cy] = M_SOLID_MASONRY;
				if (cx + 1 < kChunkW)
					res.seamE[cx][cy] = S_SOLID;
				if (cx > 0)
					res.seamE[cx - 1][cy] = S_SOLID;
				if (cy + 1 < kChunkH)
					res.seamS[cx][cy] = S_SOLID;
				if (cy > 0)
					res.seamS[cx][cy - 1] = S_SOLID;
			}
		}
	}
}

bool AddReliquaryProp(Point megaTile, Displacement worldSubOffset, _object_id objId, ReliquaryPropCategory cat, bool isSetPiece)
{
	if (gReliquaryPropCount >= kMaxReliquaryProps)
		return false;
	if (megaTile.x < 1 || megaTile.x >= DMAXX - 1 || megaTile.y < 1 || megaTile.y >= DMAXY - 1)
		return false;
	if (!IsCathedralWalkableMegaTile(dungeon[megaTile.x][megaTile.y]))
		return false;
	if (gPatrolLoopMega.test(megaTile.x, megaTile.y))
		return false;

	const Point worldPos = megaTile.megaToWorld() + worldSubOffset;
	if (!InDungeonBounds(worldPos))
		return false;

	auto isContainerObj = [](_object_id id) {
		return id == OBJ_SARC || id == OBJ_CHEST1 || id == OBJ_CHEST2 || id == OBJ_CHEST3;
	};
	auto isClearanceSensitiveObj = [&](_object_id id) {
		return isContainerObj(id)
		    || id == OBJ_ALTBOY
		    || id == OBJ_BOOKSHELF
		    || id == OBJ_BOOKSHELFR
		    || id == OBJ_BOOK2L
		    || id == OBJ_BOOK2R;
	};

	const bool newIsContainer = isContainerObj(objId);
	const bool newIsSensitive = isClearanceSensitiveObj(objId);

	for (size_t i = 0; i < gReliquaryPropCount; ++i) {
		const ReliquaryPropPlacement &existing = gReliquaryProps[i];
		if (existing.worldTile == worldPos)
			return false;
		if (objId == OBJ_SARC || existing.objId == OBJ_SARC) {
			if (ChebyshevDist(worldPos, existing.worldTile) < 4)
				return false;
		} else if ((newIsContainer && isClearanceSensitiveObj(existing.objId))
		    || (newIsSensitive && isContainerObj(existing.objId))) {
			if (ChebyshevDist(worldPos, existing.worldTile) < 3)
				return false;
		}
	}

	if (objId == OBJ_SARC) {
		if (dungeon[megaTile.x][megaTile.y] == kTilePillar)
			return false;
		for (int dy = -2; dy <= 2; ++dy) {
			for (int dx = -2; dx <= 2; ++dx) {
				const Point adj = worldPos + Displacement { dx, dy };
				const int amx = (adj.x - 16) / 2;
				const int amy = (adj.y - 16) / 2;
				if (amx >= 0 && amx < DMAXX && amy >= 0 && amy < DMAXY) {
					const uint8_t t = dungeon[amx][amy];
					if (IsCathedralDoorMegaTile(t) || IsCathedralGrateMegaTile(t))
						return false;
				}
			}
		}
	}

	gReliquaryProps[gReliquaryPropCount++] = { objId, worldPos, cat, isSetPiece };
	gPropOccupiedMega.set(megaTile.x, megaTile.y);
	return true;
}

bool TryPlaceSymmetricPillarPair(Point p1, Point p2)
{
	auto isClear3x3Floor = [](Point p) {
		if (p.x < 2 || p.x >= DMAXX - 2 || p.y < 2 || p.y >= DMAXY - 2)
			return false;
		if (Protected.test(p.x, p.y) || gPatrolLoopMega.test(p.x, p.y) || gPropOccupiedMega.test(p.x, p.y))
			return false;
		for (int dy = -1; dy <= 1; ++dy) {
			for (int dx = -1; dx <= 1; ++dx) {
				if (dungeon[p.x + dx][p.y + dy] != kTileFloor)
					return false;
			}
		}
		return true;
	};

	if (p1 == p2)
		return false;
	if (!isClear3x3Floor(p1) || !isClear3x3Floor(p2))
		return false;

	dungeon[p1.x][p1.y] = kTilePillar;
	dungeon[p2.x][p2.y] = kTilePillar;
	Protected.set(p1.x, p1.y);
	Protected.set(p2.x, p2.y);
	return true;
}

bool MaterializeAndValidate(
    FloorBlueprint &bp,
    const ChunkSolveResult &solved,
    lvl_entry entry,
    uint32_t retriesUsed,
    bool usedFallback)
{
	DungeonMask.reset();
	Protected.reset();
	gClutterForbiddenMega.reset();
	gPatrolLoopMega.reset();
	gLockedPlayableMega.reset();
	gPropOccupiedMega.reset();
	gSanctumOrVestibuleMega.reset();
	gReliquaryProps = {};
	gReliquaryPropCount = 0;
	bp.vaultPlans.clear();
	bp.patrolPlans.clear();

	auto setFloorRect = [&](int x0, int y0, int x1, int y1, bool lockedPlayable, bool noClutter) {
		for (int y = y0; y <= y1; ++y) {
			for (int x = x0; x <= x1; ++x) {
				DungeonMask.set(x, y);
				if (lockedPlayable)
					gLockedPlayableMega.set(x, y);
				if (noClutter)
					gClutterForbiddenMega.set(x, y);
			}
		}
	};

	auto clearRect = [&](int x0, int y0, int x1, int y1, bool noClutter) {
		for (int y = y0; y <= y1; ++y) {
			for (int x = x0; x <= x1; ++x) {
				DungeonMask.reset(x, y);
				gLockedPlayableMega.reset(x, y);
				if (noClutter)
					gClutterForbiddenMega.set(x, y);
			}
		}
	};

	// -------------------------------------------------------------------------
	// 1. Stamp 13x13 WFC chunks at 3-mega-tile stride with EXPLICIT seam walls!
	// -------------------------------------------------------------------------
	struct SeamGrate {
		Point mega;
		bool horizontal; // true -> HFence, false -> VFence
	};
	std::vector<SeamGrate> wfcSeamGrates;

	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			if (bp.isSetPieceChunk[cx][cy])
				continue;
			if (!kModules[solved.mod[cx][cy]].walkable)
				continue;
			const int mx0 = cx * kStride + 1;
			const int my0 = cy * kStride + 1;
			setFloorRect(mx0, my0, mx0 + 1, my0 + 1, false, false);
		}
	}

	// Materialize East & South seams explicitly from solved.seamE / solved.seamS!
	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			if (cx + 1 < kChunkW && !(bp.isSetPieceChunk[cx][cy] && bp.isSetPieceChunk[cx + 1][cy])) {
				const int sx = cx * kStride + 3;
				const int sy0 = cy * kStride + 1;
				if (solved.seamE[cx][cy] == S_OPEN) {
					DungeonMask.set(sx, sy0);
					DungeonMask.set(sx, sy0 + 1);
				} else if (solved.seamE[cx][cy] == S_GRATE) {
					wfcSeamGrates.push_back({ { sx, sy0 }, false });
					wfcSeamGrates.push_back({ { sx, sy0 + 1 }, false });
				}
			}
			if (cy + 1 < kChunkH && !(bp.isSetPieceChunk[cx][cy] && bp.isSetPieceChunk[cx][cy + 1])) {
				const int sx0 = cx * kStride + 1;
				const int sy = cy * kStride + 3;
				if (solved.seamS[cx][cy] == S_OPEN) {
					DungeonMask.set(sx0, sy);
					DungeonMask.set(sx0 + 1, sy);
				} else if (solved.seamS[cx][cy] == S_GRATE) {
					wfcSeamGrates.push_back({ { sx0, sy }, true });
					wfcSeamGrates.push_back({ { sx0 + 1, sy }, true });
				}
			}
		}
	}

	// -------------------------------------------------------------------------
	// 2. Stamp All Pre-Authored Macro Set Pieces into DungeonMask!
	// -------------------------------------------------------------------------
	// 2a. Entrance Vestibule: x=1..5, y=16..23 (+ east spine exit x=6, y=19..20).
	setFloorRect(1, 16, 5, 23, true, true);
	setFloorRect(6, 19, 6, 20, true, true);
	for (int y = 16; y <= 23; ++y)
		for (int x = 1; x <= 5; ++x)
			gSanctumOrVestibuleMega.set(x, y);
	if (bp.isL2) {
		// Guarantee pure Dirt at y=13..14, x=1..5 and HWall at y=15, x=1..5 for L5STAIRSUP.
		clearRect(1, 13, 5, 15, true);
	}

	// 2b. Set Piece #4: Sealed Reliquary Gallery (Central Axial Spine + 6 BOTH-SIDES # = + # Alcoves).
	const int spineEndX = bp.isL2 ? 26 : 30;
	setFloorRect(7, 19, spineEndX, 20, true, true);
	// Spine cross-passages at cx={2,4,6,8} (x=7..8, 13..14, 19..20, 25..26) connecting cy=5..7 to wings.
	for (int cx : { 2, 4, 6, 8 }) {
		const int x0 = cx * kStride + 1;
		setFloorRect(x0, 15, x0 + 1, 18, true, true);
		setFloorRect(x0, 21, x0 + 1, 24, true, true);
	}
	if (!bp.isL2) {
		// Connect spine into Guarded Stairwell cleanly at x=28..30.
		setFloorRect(28, 16, 29, 23, true, true);
		setFloorRect(30, 19, 30, 20, true, true);
	}

	// Stamp 6 Sealed Reliquary Gallery Alcoves (3 North at y=16..17, 3 South at y=22..23) at cx={3,5,7}.
	for (int cx : { 3, 5, 7 }) {
		const int x0 = cx * kStride + 1;
		// North alcove: solid walls x0-1, x0+2, y=15, y=18; interior x0..x0+1, y=16..17.
		clearRect(x0 - 1, 15, x0 + 2, 18, true);
		setFloorRect(x0, 16, x0 + 1, 17, true, true);
		bp.vaultPlans.push_back({ { x0 + 1, 18 }, { x0, 18 }, { x0, 16 }, { x0 + 1, 17 }, true });

		// South alcove: solid walls x0-1, x0+2, y=21, y=24; interior x0..x0+1, y=22..23.
		clearRect(x0 - 1, 21, x0 + 2, 24, true);
		setFloorRect(x0, 22, x0 + 1, 23, true, true);
		bp.vaultPlans.push_back({ { x0 + 1, 21 }, { x0, 21 }, { x0, 22 }, { x0 + 1, 23 }, true });
	}

	// 2c. Floor Climax Set Piece (L1 Guarded Stairwell vs L2 Arch-Warden Sanctum).
	if (!bp.isL2) {
		// L1 Guarded Stairwell: x=31..38, y=16..23.
		setFloorRect(31, 16, 38, 23, true, true);
	} else {
		// L2 Set Piece #3: Arch-Warden Sanctum (x=28..38, y=16..23) with stepped outer corners!
		clearRect(27, 15, 38, 24, true);
		setFloorRect(28, 16, 38, 23, true, true);
		// Stepped corner solid masonry (# # # corners, # # upper/lower flanks).
		clearRect(28, 16, 29, 16, true);
		clearRect(28, 17, 28, 17, true);
		clearRect(37, 16, 38, 16, true);
		clearRect(38, 17, 38, 17, true);
		clearRect(28, 23, 29, 23, true);
		clearRect(28, 22, 28, 22, true);
		clearRect(37, 23, 38, 23, true);
		clearRect(38, 22, 38, 22, true);
		for (int y = 16; y <= 23; ++y)
			for (int x = 28; x <= 38; ++x)
				gSanctumOrVestibuleMega.set(x, y);
		// Ensure spine approach outside West wall (x=25..26, y=17..22) is wide open for double doors + grates.
		setFloorRect(25, 17, 26, 22, true, true);
	}

	// 2d. L1 Horadric Scriptorium + Penitent Stockade + 2nd Cloister OR L2 Twin Guard Cloisters.
	if (!bp.isL2) {
		// Set Piece #1: Horadric Scriptorium (x=4..14, y=scriptoriumY0..scriptoriumY0+7; walls at x=3,15, y0-1, y0+8).
		const int sy0 = bp.scriptoriumY0;
		clearRect(3, sy0 - 1, 15, sy0 + 8, true);
		setFloorRect(4, sy0, 14, sy0 + 7, true, true);
		// Ensure open corridors outside Scriptorium double doors & grates.
		const int sDoorY = bp.flipY ? (sy0 - 1) : (sy0 + 8);
		const int sOutDoorY = bp.flipY ? (sy0 - 2) : (sy0 + 9);
		setFloorRect(7, std::min(sOutDoorY, bp.flipY ? 25 : 13), 11, std::max(sOutDoorY, bp.flipY ? 26 : 14), false, true);
		// Outer grate corridor (y=1..2 if North, y=37..38 if South) and side grate corridors (x=1..2 and x=16..17).
		const int sOuterY0 = bp.flipY ? 37 : 1;
		setFloorRect(4, sOuterY0, 14, sOuterY0 + 1, false, false);
		setFloorRect(1, sy0 + 2, 2, sy0 + 5, false, false);
		setFloorRect(16, sy0 + 2, 17, sy0 + 5, false, false);
		(void)sDoorY;

		// Set Piece #2: Penitent Stockade (x=19..29, y=stockadeY0..stockadeY0+7; walls at x=18,30, y0-1, y0+8).
		const int ky0 = bp.stockadeY0;
		clearRect(18, ky0 - 1, 30, ky0 + 8, true);
		setFloorRect(19, ky0, 29, ky0 + 7, true, true);

		// NW Torture Cell: interior x=19..20, y=ky0..ky0+1; walls x=21 (y=ky0..ky0+2), y=ky0+2 (x=19..21).
		clearRect(21, ky0, 21, ky0 + 2, true);
		clearRect(19, ky0 + 2, 21, ky0 + 2, true);
		bp.vaultPlans.push_back({ { 20, ky0 + 2 }, { 19, ky0 + 2 }, { 19, ky0 }, { 20, ky0 + 1 }, false });

		// NE Torture Cell: interior x=28..29, y=ky0..ky0+1; walls x=27 (y=ky0..ky0+2), y=ky0+2 (x=27..29).
		clearRect(27, ky0, 27, ky0 + 2, true);
		clearRect(27, ky0 + 2, 29, ky0 + 2, true);
		bp.vaultPlans.push_back({ { 28, ky0 + 2 }, { 29, ky0 + 2 }, { 28, ky0 }, { 29, ky0 + 1 }, false });

		// Central Sealed Inner Vault: x=23..25, y=ky0+3..ky0+5 (3x3 block, center (24, ky0+4) interior!).
		clearRect(23, ky0 + 3, 25, ky0 + 5, true);
		setFloorRect(24, ky0 + 4, 24, ky0 + 4, true, true);
		bp.vaultPlans.push_back({ { 24, ky0 + 5 }, { 24, ky0 + 3 }, { 24, ky0 + 4 }, { 24, ky0 + 4 }, false });

		// Stockade Patrol Loop circling the Central Vault: corners (22, ky0+1), (26, ky0+1), (26, ky0+7), (22, ky0+7).
		PatrolLoopPlan stkLoop;
		stkLoop.cornersMega = { {
		    { 22, ky0 + 1 },
		    { 26, ky0 + 1 },
		    { 26, ky0 + 7 },
		    { 22, ky0 + 7 },
		} };
		bp.patrolPlans.push_back(stkLoop);

		// L1 2nd Doorless Patrol Cloister in opposite wing: cx=6..8, cy=scrCy0..scrCy0+1 -> x=19..26, y=sy0..sy0+4.
		setFloorRect(19, sy0, 26, sy0 + 4, true, true);
		clearRect(22, sy0 + 2, 23, sy0 + 2, true); // Solid carved masonry core!
		PatrolLoopPlan wingLoop;
		wingLoop.cornersMega = { {
		    { 20, sy0 + 1 },
		    { 25, sy0 + 1 },
		    { 25, sy0 + 3 },
		    { 20, sy0 + 3 },
		} };
		bp.patrolPlans.push_back(wingLoop);
	} else {
		// L2 Twin Symmetrical Doorless Patrol Cloisters (North x=10..17, y=4..8; South x=10..17, y=31..35).
		setFloorRect(10, 4, 17, 8, true, true);
		clearRect(13, 6, 14, 6, true);
		bp.patrolPlans.push_back({ { { { 11, 5 }, { 16, 5 }, { 16, 7 }, { 11, 7 } } } });

		setFloorRect(10, 31, 17, 35, true, true);
		clearRect(13, 33, 14, 33, true);
		bp.patrolPlans.push_back({ { { { 11, 32 }, { 16, 32 }, { 16, 34 }, { 11, 34 } } } });
	}

	// Mark patrol loop lanes in gPatrolLoopMega & gClutterForbiddenMega.
	for (const PatrolLoopPlan &pl : bp.patrolPlans) {
		for (size_t seg = 0; seg < 4; ++seg) {
			const Point a = pl.cornersMega[seg];
			const Point b = pl.cornersMega[(seg + 1) % 4];
			const int dx = (b.x > a.x) ? 1 : (b.x < a.x ? -1 : 0);
			const int dy = (b.y > a.y) ? 1 : (b.y < a.y ? -1 : 0);
			Point cur = a;
			while (true) {
				gPatrolLoopMega.set(cur.x, cur.y);
				gClutterForbiddenMega.set(cur.x, cur.y);
				if (cur == b)
					break;
				cur.x += dx;
				cur.y += dy;
			}
		}
	}

	// -------------------------------------------------------------------------
	// 2e. Eliminate WFC chunk-corner & isolated 1x1 wall stubs (outside locked set-piece shells/cores).
	// -------------------------------------------------------------------------
	for (int cy = 0; cy < kChunkH - 1; ++cy) {
		for (int cx = 0; cx < kChunkW - 1; ++cx) {
			const int ix = cx * kStride + 3;
			const int iy = cy * kStride + 3;
			if (ix <= 0 || ix >= DMAXX - 1 || iy <= 0 || iy >= DMAXY - 1)
				continue;
			if (Protected.test(ix, iy) || DungeonMask.test(ix, iy))
				continue;
			int openCard = 0;
			if (DungeonMask.test(ix - 1, iy))
				openCard++;
			if (DungeonMask.test(ix + 1, iy))
				openCard++;
			if (DungeonMask.test(ix, iy - 1))
				openCard++;
			if (DungeonMask.test(ix, iy + 1))
				openCard++;
			if (openCard >= 3)
				DungeonMask.set(ix, iy);
		}
	}

	for (int pass = 0; pass < 8; ++pass) {
		bool changed = false;
		for (int y = 1; y < DMAXY - 1; ++y) {
			for (int x = 1; x < DMAXX - 1; ++x) {
				if (DungeonMask.test(x, y) || Protected.test(x, y))
					continue;
				int openCard = 0;
				if (DungeonMask.test(x - 1, y))
					openCard++;
				if (DungeonMask.test(x + 1, y))
					openCard++;
				if (DungeonMask.test(x, y - 1))
					openCard++;
				if (DungeonMask.test(x, y + 1))
					openCard++;
				if (openCard >= 3) {
					DungeonMask.set(x, y);
					changed = true;
				}
			}
		}
		if (!changed)
			break;
	}

	// -------------------------------------------------------------------------
	// 3. Build Cathedral l1.til Base Walls (MakeDmt + FixTilesPatterns).
	// -------------------------------------------------------------------------
	ReliquaryBuildBaseWallsFromMask();

	// -------------------------------------------------------------------------
	// 4. Stamp Iron Grates (=) and Closed Cathedral Doors (+) on Set Pieces & WFC Seams.
	// -------------------------------------------------------------------------
	auto stampGrate = [&](Point p, bool horizontal) {
		if (p.x < 1 || p.x >= DMAXX - 1 || p.y < 1 || p.y >= DMAXY - 1)
			return;
		const Point a = horizontal ? Point { p.x, p.y - 1 } : Point { p.x - 1, p.y };
		const Point b = horizontal ? Point { p.x, p.y + 1 } : Point { p.x + 1, p.y };
		if (dungeon[a.x][a.y] == kTileFloor && dungeon[b.x][b.y] == kTileFloor) {
			dungeon[p.x][p.y] = horizontal ? kTileHFence : kTileVFence;
			Protected.set(p.x, p.y);
		}
	};

	auto stampDoor = [&](Point p, bool horizontal) {
		if (p.x < 1 || p.x >= DMAXX - 1 || p.y < 1 || p.y >= DMAXY - 1)
			return;
		dungeon[p.x][p.y] = horizontal ? kTileHDoor : kTileVDoor;
		Protected.set(p.x, p.y);
	};

	// 4a. Entrance Vestibule flanking iron grates.
	if (!bp.isL2) {
		stampGrate({ 2, 15 }, true);
		stampGrate({ 3, 15 }, true);
		stampGrate({ 4, 15 }, true);
	}
	stampGrate({ 2, 24 }, true);
	stampGrate({ 3, 24 }, true);
	stampGrate({ 4, 24 }, true);

	// 4b. Sealed Reliquary Gallery BOTH-SIDES # = + # (grate + single closed door per alcove).
	for (int cx : { 3, 5, 7 }) {
		const int x0 = cx * kStride + 1;
		// North alcove spine wall y=18: x0=grate, x0+1=door.
		stampGrate({ x0, 18 }, true);
		stampDoor({ x0 + 1, 18 }, true);
		Protected.set(x0 - 1, 18);
		Protected.set(x0 + 2, 18);
		// South alcove spine wall y=21: x0=grate, x0+1=door.
		stampGrate({ x0, 21 }, true);
		stampDoor({ x0 + 1, 21 }, true);
		Protected.set(x0 - 1, 21);
		Protected.set(x0 + 2, 21);
	}

	// 4c. L1 Scriptorium & Stockade doors/grates OR L2 Arch-Warden Sanctum double approach doors/grates.
	if (!bp.isL2) {
		const int sy0 = bp.scriptoriumY0;
		const int sOuterWallY = bp.flipY ? (sy0 + 8) : (sy0 - 1);
		const int sDoorWallY = bp.flipY ? (sy0 - 1) : (sy0 + 8);
		// Scriptorium north/outer grates = =, east/west grates =, south/spine double sealed doors + +.
		stampGrate({ 5, sOuterWallY }, true);
		stampGrate({ 6, sOuterWallY }, true);
		stampGrate({ 11, sOuterWallY }, true);
		stampGrate({ 12, sOuterWallY }, true);
		stampGrate({ 3, sy0 + 3 }, false);
		stampGrate({ 3, sy0 + 4 }, false);
		stampGrate({ 15, sy0 + 3 }, false);
		stampGrate({ 15, sy0 + 4 }, false);
		stampDoor({ 8, sDoorWallY }, true);
		stampDoor({ 10, sDoorWallY }, true);
		Protected.set(9, sDoorWallY);

		// Penitent Stockade entry door + flanking grates, NW/NE torture cell grates+doors, Central Vault grates+door.
		const int ky0 = bp.stockadeY0;
		const int kDoorWallY = bp.flipY ? (ky0 + 8) : (ky0 - 1);
		stampDoor({ 24, kDoorWallY }, true);
		stampGrate({ 22, kDoorWallY }, true);
		stampGrate({ 26, kDoorWallY }, true);

		// NW Torture Cell: grate at (19, ky0+2), door at (20, ky0+2).
		stampGrate({ 19, ky0 + 2 }, true);
		stampDoor({ 20, ky0 + 2 }, true);
		// NE Torture Cell: door at (28, ky0+2), grate at (29, ky0+2).
		stampDoor({ 28, ky0 + 2 }, true);
		stampGrate({ 29, ky0 + 2 }, true);

		// Central Sealed Inner Vault (# = # / = S = / # + #).
		stampGrate({ 24, ky0 + 3 }, true);
		stampGrate({ 23, ky0 + 4 }, false);
		stampGrate({ 25, ky0 + 4 }, false);
		stampDoor({ 24, ky0 + 5 }, true);
		Protected.set(23, ky0 + 3);
		Protected.set(25, ky0 + 3);
		Protected.set(23, ky0 + 5);
		Protected.set(25, ky0 + 5);

		// L1 2nd Cloister core: symmetric pillar pair at dx=3 (zero freestanding 2-tile iron grate bars).
		dungeon[22][sy0 + 2] = kTileFloor;
		dungeon[23][sy0 + 2] = kTileFloor;
		dungeon[21][sy0 + 2] = kTilePillar;
		dungeon[24][sy0 + 2] = kTilePillar;
		Protected.set(21, sy0 + 2);
		Protected.set(24, sy0 + 2);
	} else {
		// L2 Arch-Warden Sanctum West Approach Wall (x=27): double doors + + flanking iron grates = =!
		stampDoor({ 27, 18 }, false);
		stampGrate({ 27, 19 }, false);
		stampGrate({ 27, 20 }, false);
		stampDoor({ 27, 21 }, false);

		// L2 Twin Cloister cores: symmetric pillar pairs at dx=3 (zero freestanding 2-tile iron grate bars).
		dungeon[13][6] = kTileFloor;
		dungeon[14][6] = kTileFloor;
		dungeon[12][6] = kTilePillar;
		dungeon[15][6] = kTilePillar;
		Protected.set(12, 6);
		Protected.set(15, 6);
		dungeon[13][33] = kTileFloor;
		dungeon[14][33] = kTileFloor;
		dungeon[12][33] = kTilePillar;
		dungeon[15][33] = kTilePillar;
		Protected.set(12, 33);
		Protected.set(15, 33);
	}

	// 4d. WFC Grate-Gallery Seam Grates (only where Floor is on both sides & not touching protected vaults).
	for (const SeamGrate &sg : wfcSeamGrates) {
		if (!Protected.test(sg.mega.x, sg.mega.y)) {
			stampGrate(sg.mega, sg.horizontal);
		}
	}

	// 4e. Post-Grate Anchor Pass: revert any horizontal or vertical grate run not solidly anchored on BOTH outer ends.
	auto isGrateAnchor = [](uint8_t t) {
		return !IsCathedralWalkableMegaTile(t) && t != kTilePillar;
	};
	for (int pass = 0; pass < 4; ++pass) {
		bool reverted = false;
		// Check horizontal grate runs (kTileHFence).
		for (int my = 1; my < DMAXY - 1; ++my) {
			int mx = 1;
			while (mx < DMAXX - 1) {
				if (dungeon[mx][my] != kTileHFence) {
					mx++;
					continue;
				}
				const int x0 = mx;
				while (mx < DMAXX - 1 && dungeon[mx][my] == kTileHFence)
					mx++;
				const int x1 = mx - 1;
				if (!isGrateAnchor(dungeon[x0 - 1][my]) || !isGrateAnchor(dungeon[x1 + 1][my])) {
					for (int x = x0; x <= x1; ++x)
						dungeon[x][my] = kTileFloor;
					reverted = true;
				}
			}
		}
		// Check vertical grate runs (kTileVFence).
		for (int mx = 1; mx < DMAXX - 1; ++mx) {
			int my = 1;
			while (my < DMAXY - 1) {
				if (dungeon[mx][my] != kTileVFence) {
					my++;
					continue;
				}
				const int y0 = my;
				while (my < DMAXY - 1 && dungeon[mx][my] == kTileVFence)
					my++;
				const int y1 = my - 1;
				if (!isGrateAnchor(dungeon[mx][y0 - 1]) || !isGrateAnchor(dungeon[mx][y1 + 1])) {
					for (int y = y0; y <= y1; ++y)
						dungeon[mx][y] = kTileFloor;
					reverted = true;
				}
			}
		}
		if (!reverted)
			break;
	}

	// -------------------------------------------------------------------------
	// 5. Stamp Stairs / Golden Return Portal BEFORE Pillars & Props.
	// -------------------------------------------------------------------------
	Point entranceWorldRef { -1, -1 };
	Point exitWorldRef { -1, -1 };
	Point stairsDownTriggerWorld { -1, -1 };
	Point stairsUpTriggerWorld { -1, -1 };
	const Point l1StairsDownMega { 33, 18 };
	const Point l2StairsUpMega { 2, 14 };

	if (!bp.isL2) {
		if (!kReliquaryStairsDown.matches(l1StairsDownMega))
			return false;
		kReliquaryStairsDown.place(l1StairsDownMega);
		for (int dy = 0; dy < 3; ++dy)
			for (int dx = 0; dx < 4; ++dx)
				Protected.set(l1StairsDownMega.x + dx, l1StairsDownMega.y + dy);

		const Point portalMega { 2, 19 };
		if (dungeon[portalMega.x][portalMega.y] != kTileFloor)
			return false;
		Protected.set(portalMega.x, portalMega.y);
		ReliquaryReturnPortalPos = portalMega.megaToWorld();
		stairsDownTriggerWorld = l1StairsDownMega.megaToWorld() + Displacement { 3, 3 };
		entranceWorldRef = ReliquaryReturnPortalPos;
		exitWorldRef = stairsDownTriggerWorld;
		ViewPosition = (entry == ENTRY_PREV) ? stairsDownTriggerWorld : (ReliquaryReturnPortalPos + Displacement { 1, 1 });
	} else {
		ReliquaryReturnPortalPos = { -1, -1 };
		if (!L5STAIRSUP.matches(l2StairsUpMega))
			return false;
		L5STAIRSUP.place(l2StairsUpMega);
		for (int dy = 0; dy < 4; ++dy)
			for (int dx = 0; dx < 4; ++dx)
				Protected.set(l2StairsUpMega.x + dx, l2StairsUpMega.y + dy);
		ViewPosition = l2StairsUpMega.megaToWorld() + Displacement { 3, 4 };
		stairsUpTriggerWorld = l2StairsUpMega.megaToWorld() + Displacement { 2, 2 };
		entranceWorldRef = ViewPosition;

		gReliquarySanctumAnchor.valid = true;
		gReliquarySanctumAnchor.bossSpawnTile = Point { 34, 19 }.megaToWorld();
		gReliquarySanctumAnchor.boundsMin = Point { 28, 16 }.megaToWorld();
		gReliquarySanctumAnchor.boundsMax = Point { 38, 23 }.megaToWorld() + Displacement { 1, 1 };
		exitWorldRef = gReliquarySanctumAnchor.bossSpawnTile;
	}

	if (ChebyshevDist(entranceWorldRef, exitWorldRef) < 36)
		return false;

	gReliquaryEntranceWorldTile = entranceWorldRef;
	gReachableFromEntranceWorld.reset();
	gReachableFromEntranceComputed = false;

	// -------------------------------------------------------------------------
	// 6. Stamp Rhythmic Symmetrical Colonnade Pillars (all-or-nothing pairs).
	// -------------------------------------------------------------------------
	if (!bp.isL2) {
		// L1 Entrance Vestibule pillars.
		TryPlaceSymmetricPillarPair({ 4, 17 }, { 4, 22 });
		// L1 Horadric Scriptorium pillars.
		const int sy0 = bp.scriptoriumY0;
		TryPlaceSymmetricPillarPair({ 6, sy0 + 2 }, { 12, sy0 + 2 });
		TryPlaceSymmetricPillarPair({ 6, sy0 + 5 }, { 12, sy0 + 5 });
		// L1 Guarded Stairwell framing pillars.
		TryPlaceSymmetricPillarPair({ 28, 17 }, { 28, 22 });
		TryPlaceSymmetricPillarPair({ 32, 17 }, { 32, 22 });
		TryPlaceSymmetricPillarPair({ 37, 17 }, { 37, 22 });
	} else {
		// L2 Entrance Vestibule pillars (clear of L5STAIRSUP at y=14..17).
		TryPlaceSymmetricPillarPair({ 2, 22 }, { 4, 22 });
		// L2 Arch-Warden Sanctum symmetrical colonnade pillars.
		TryPlaceSymmetricPillarPair({ 31, 17 }, { 35, 17 });
		TryPlaceSymmetricPillarPair({ 31, 22 }, { 35, 22 });
	}

	// -------------------------------------------------------------------------
	// 7. Apply Cathedral Polish (FloodTransparency, FixDirt, FixCorner, Substitution, Shadows, FillFloor).
	// -------------------------------------------------------------------------
	ReliquaryApplyCathedralPolish();

	// -------------------------------------------------------------------------
	// 8. Emit Deterministic Set-Piece & Curated Ambient WFC Props!
	// -------------------------------------------------------------------------
	// 8a. Sealed Reliquary Gallery Alcove Containers (BOTH L1 & L2, 6 alcoves: compact OBJ_CHEST2 & OBJ_CHEST3 — zero giant sarcophagi in tight 1x2 alcoves).
	constexpr std::array<_object_id, 2> kVaultContainers = { OBJ_CHEST2, OBJ_CHEST3 };
	size_t containerIdx = 0;
	for (int cx : { 3, 5, 7 }) {
		const int x0 = cx * kStride + 1;
		AddReliquaryProp({ x0, 16 }, { 0, 0 }, kVaultContainers[containerIdx++ % kVaultContainers.size()], ReliquaryPropCategory::VaultContainer, true);
		AddReliquaryProp({ x0, 23 }, { 0, 1 }, kVaultContainers[containerIdx++ % kVaultContainers.size()], ReliquaryPropCategory::VaultContainer, true);
	}

	if (!bp.isL2) {
		// 8b. Set Piece #1: Horadric Scriptorium furnishings (8 wall-backed bookcases, 4 lecterns, 2 candelabra).
		const int sy0 = bp.scriptoriumY0;
		// West solid backdrop wall (x = 3 is solid masonry at dy = 1,2,5,6; grates are at dy = 3,4): OBJ_BOOKSHELF faces SE.
		for (int dy : { 1, 2, 5, 6 }) {
			AddReliquaryProp({ 4, sy0 + dy }, { 0, 0 }, OBJ_BOOKSHELF, ReliquaryPropCategory::Bookcase, true);
		}
		// North solid backdrop wall (y = sy0 - 1 is solid masonry at these x positions; avoids grates & doors): OBJ_BOOKSHELFR faces SW.
		const std::array<int, 4> northBookcaseXs = bp.flipY
		    ? std::array<int, 4> { 5, 6, 12, 13 }
		    : std::array<int, 4> { 7, 8, 10, 13 };
		for (int mx : northBookcaseXs) {
			AddReliquaryProp({ mx, sy0 }, { 0, 0 }, OBJ_BOOKSHELFR, ReliquaryPropCategory::Bookcase, true);
		}
		AddReliquaryProp({ 8, sy0 + 2 }, { 0, 0 }, OBJ_BOOK2L, ReliquaryPropCategory::Lectern, true);
		AddReliquaryProp({ 10, sy0 + 2 }, { 1, 0 }, OBJ_BOOK2R, ReliquaryPropCategory::Lectern, true);
		AddReliquaryProp({ 8, sy0 + 5 }, { 0, 1 }, OBJ_BOOK2L, ReliquaryPropCategory::Lectern, true);
		AddReliquaryProp({ 10, sy0 + 5 }, { 1, 1 }, OBJ_BOOK2R, ReliquaryPropCategory::Lectern, true);
		AddReliquaryProp({ 9, sy0 + 1 }, { 0, 0 }, OBJ_CANDLE2, ReliquaryPropCategory::Brazier, true);
		AddReliquaryProp({ 9, sy0 + 6 }, { 0, 1 }, OBJ_CANDLE2, ReliquaryPropCategory::Brazier, true);

		// 8c. Set Piece #2: Penitent Stockade furnishings (NW/NE torture cells + Central Sealed Inner Vault).
		const int ky0 = bp.stockadeY0;
		AddReliquaryProp({ 19, ky0 }, { 0, 0 }, OBJ_TORTURE1, ReliquaryPropCategory::Torture, true);
		AddReliquaryProp({ 20, ky0 + 1 }, { 1, 0 }, OBJ_TORTURE2, ReliquaryPropCategory::Torture, true);
		AddReliquaryProp({ 29, ky0 }, { 1, 0 }, OBJ_TORTURE3, ReliquaryPropCategory::Torture, true);
		AddReliquaryProp({ 28, ky0 + 1 }, { 0, 0 }, OBJ_TORTURE4, ReliquaryPropCategory::Torture, true);
		AddReliquaryProp({ 29, ky0 + 1 }, { 1, 1 }, OBJ_TORTURE5, ReliquaryPropCategory::Torture, true);
		// Central Sealed Inner Vault centerpiece royal chest (fits cleanly inside 1x1 grated vault without crowding grates/door).
		AddReliquaryProp({ 24, ky0 + 4 }, { 0, 0 }, OBJ_CHEST3, ReliquaryPropCategory::VaultContainer, true);
	} else {
		// 8d. Set Piece #3: Arch-Warden Sanctum furnishings (Altar, 2 Magic Circles, 4 Framing Candelabra — self-contained OBJ_CANDLE2, zero floating bare flames!).
		AddReliquaryProp({ 37, 19 }, { 1, 0 }, OBJ_ALTBOY, ReliquaryPropCategory::Altar, true);
		AddReliquaryProp({ 33, 18 }, { 0, 0 }, OBJ_MCIRCLE1, ReliquaryPropCategory::MagicCircle, true);
		AddReliquaryProp({ 33, 21 }, { 0, 1 }, OBJ_MCIRCLE2, ReliquaryPropCategory::MagicCircle, true);
		AddReliquaryProp({ 30, 17 }, { 0, 0 }, OBJ_CANDLE2, ReliquaryPropCategory::Brazier, true);
		AddReliquaryProp({ 36, 17 }, { 1, 0 }, OBJ_CANDLE2, ReliquaryPropCategory::Brazier, true);
		AddReliquaryProp({ 30, 22 }, { 0, 1 }, OBJ_CANDLE2, ReliquaryPropCategory::Brazier, true);
		AddReliquaryProp({ 36, 22 }, { 1, 1 }, OBJ_CANDLE2, ReliquaryPropCategory::Brazier, true);
	}

	// 8e. Curated Ambient WFC Wing Props (true dead-end alcoves with compact chests, standing candelabra; zero bookshelves, zero bare floating flames, zero on patrol loops/exclusion).
	size_t setPieceProps = gReliquaryPropCount;
	size_t ambientProps = 0;
	for (int cy = 0; cy < kChunkH && ambientProps < 18; ++cy) {
		for (int cx = 0; cx < kChunkW && ambientProps < 18; ++cx) {
			if (bp.isSetPieceChunk[cx][cy])
				continue;
			const WfcModuleId mod = solved.mod[cx][cy];
			if (!kModules[mod].walkable)
				continue;
			const int mx0 = cx * kStride + 1;
			const int my0 = cy * kStride + 1;
			const Point centerMega { mx0, my0 };
			const Point centerWorld = centerMega.megaToWorld();
			if (ChebyshevDist(centerWorld, entranceWorldRef) < kPatrolStairPortalExclusionCheb)
				continue;
			if (ChebyshevDist(centerWorld, exitWorldRef) < kPatrolStairPortalExclusionCheb)
				continue;

			if (mod == M_BRAZIER_CHAMBER) {
				if (AddReliquaryProp({ mx0, my0 }, { 1, 1 }, OBJ_CANDLE2, ReliquaryPropCategory::Brazier, false))
					ambientProps++;
			} else if (kModules[mod].isAlcove) {
				// Verify the chunk is STILL a true dead-end alcove AFTER StitchChunkSeams() (exactly 1 open seam).
				int openSeams = 0;
				if (cy > 0 && solved.seamS[cx][cy - 1] == S_OPEN)
					openSeams++;
				if (cy + 1 < kChunkH && solved.seamS[cx][cy] == S_OPEN)
					openSeams++;
				if (cx > 0 && solved.seamE[cx - 1][cy] == S_OPEN)
					openSeams++;
				if (cx + 1 < kChunkW && solved.seamE[cx][cy] == S_OPEN)
					openSeams++;
				if (openSeams != 1)
					continue;

				const Point nicheMega = (mod == M_ALCOVE_N) ? Point { mx0, my0 + 1 }
				    : (mod == M_ALCOVE_S)                   ? Point { mx0, my0 }
				    : (mod == M_ALCOVE_E)                   ? Point { mx0, my0 }
				                                            : Point { mx0 + 1, my0 };
				int solidAdj = 0;
				if (IsCathedralSolidMasonryMegaTile(dungeon[nicheMega.x - 1][nicheMega.y]))
					solidAdj++;
				if (IsCathedralSolidMasonryMegaTile(dungeon[nicheMega.x + 1][nicheMega.y]))
					solidAdj++;
				if (IsCathedralSolidMasonryMegaTile(dungeon[nicheMega.x][nicheMega.y - 1]))
					solidAdj++;
				if (IsCathedralSolidMasonryMegaTile(dungeon[nicheMega.x][nicheMega.y + 1]))
					solidAdj++;
				if (solidAdj < 2)
					continue;

				// Compact floor-standing chests ONLY (never OBJ_BOOKSHELF/OBJ_BOOKSHELFR or giant OBJ_SARC in tight 2x2 alcoves!).
				const _object_id nicheObj = ((cx + cy) % 2 == 0) ? OBJ_CHEST1 : OBJ_CHEST2;
				if (AddReliquaryProp(nicheMega, { 0, 0 }, nicheObj, ReliquaryPropCategory::VaultContainer, false))
					ambientProps++;
			} else if (kModules[mod].isColonnade && ((cx + cy) % 2 == 0)) {
				if (AddReliquaryProp({ mx0, my0 }, { 0, 0 }, OBJ_CANDLE2, ReliquaryPropCategory::Brazier, false))
					ambientProps++;
			}
		}
	}

	// 8f. Break up any 6x6 featureless open WFC junction (created when 2e removed 1x1 wall stubs) with a centered standing candelabrum.
	for (int iter = 0; iter < 8; ++iter) {
		std::array<std::array<int, DMAXY>, DMAXX> sqDp {};
		Point worstPos { -1, -1 };
		int worstVal = 0;
		for (int my = 0; my < DMAXY; ++my) {
			for (int mx = 0; mx < DMAXX; ++mx) {
				const uint8_t t = dungeon[mx][my];
				if (IsCathedralWalkableMegaTile(t)
				    && !gSanctumOrVestibuleMega.test(mx, my)
				    && !gPropOccupiedMega.test(mx, my)
				    && t != kTilePillar) {
					const int left = (mx > 0) ? sqDp[mx - 1][my] : 0;
					const int up = (my > 0) ? sqDp[mx][my - 1] : 0;
					const int diag = (mx > 0 && my > 0) ? sqDp[mx - 1][my - 1] : 0;
					const int val = 1 + std::min({ left, up, diag });
					sqDp[mx][my] = val;
					if (val > worstVal) {
						worstVal = val;
						worstPos = { mx, my };
					}
				}
			}
		}
		if (worstVal <= 5)
			break;
		const Point centerMega { worstPos.x - worstVal / 2, worstPos.y - worstVal / 2 };
		if (!AddReliquaryProp(centerMega, { 1, 1 }, OBJ_CANDLE2, ReliquaryPropCategory::Brazier, false))
			break;
	}

	// -------------------------------------------------------------------------
	// 9. Build Patrol Routes & Validate cheb >= 8 Exclusion + Doorless Walkability.
	// -------------------------------------------------------------------------
	gReliquaryPatrolRoutes = {};
	gReliquaryPatrolRouteCount = 0;

	auto isWorldPointExcluded = [&](Point wt) {
		if (InDungeonBounds(ViewPosition) && ChebyshevDist(wt, ViewPosition) < kPatrolStairPortalExclusionCheb)
			return true;
		if (InDungeonBounds(ReliquaryReturnPortalPos)
		    && ChebyshevDist(wt, ReliquaryReturnPortalPos) < kPatrolStairPortalExclusionCheb)
			return true;
		if (InDungeonBounds(stairsDownTriggerWorld)
		    && ChebyshevDist(wt, stairsDownTriggerWorld) < kPatrolStairPortalExclusionCheb)
			return true;
		if (InDungeonBounds(stairsUpTriggerWorld)
		    && ChebyshevDist(wt, stairsUpTriggerWorld) < kPatrolStairPortalExclusionCheb)
			return true;
		return false;
	};

	for (const PatrolLoopPlan &pl : bp.patrolPlans) {
		if (gReliquaryPatrolRouteCount >= kMaxPatrolRoutes)
			break;
		std::array<Point, 4> cornersWorld {};
		for (size_t i = 0; i < 4; ++i) {
			cornersWorld[i] = pl.cornersMega[i].megaToWorld();
		}

		bool routeValid = true;
		for (size_t seg = 0; seg < 4 && routeValid; ++seg) {
			const Point a = cornersWorld[seg];
			const Point b = cornersWorld[(seg + 1) % 4];
			const int dx = (b.x > a.x) ? 1 : (b.x < a.x ? -1 : 0);
			const int dy = (b.y > a.y) ? 1 : (b.y < a.y ? -1 : 0);
			Point cur = a;
			while (true) {
				if (isWorldPointExcluded(cur)) {
					routeValid = false;
					break;
				}
				const int mx = (cur.x - 16) / 2;
				const int my = (cur.y - 16) / 2;
				if (mx < 1 || mx >= DMAXX - 1 || my < 1 || my >= DMAXY - 1
				    || !IsCathedralWalkableMegaTile(dungeon[mx][my])) {
					routeValid = false;
					break;
				}
				if (cur == b)
					break;
				cur.x += dx;
				cur.y += dy;
			}
		}
		if (!routeValid)
			return false;

		PatrolRoute route {};
		for (size_t i = 0; i < 4; ++i)
			route.waypoints[i] = cornersWorld[i];
		route.waypointCount = 4;
		gReliquaryPatrolRoutes[gReliquaryPatrolRouteCount++] = route;
	}

	if (gReliquaryPatrolRouteCount == 0)
		return false;

	// -------------------------------------------------------------------------
	// 10. Populate gReliquaryVaults[] Metadata (Gallery Alcoves + Stockade Inner Vault & Cells).
	// -------------------------------------------------------------------------
	gReliquaryVaults = {};
	gReliquaryVaultCount = 0;
	size_t galleryAlcoveCount = 0;

	for (const VaultRecordPlan &vp : bp.vaultPlans) {
		if (gReliquaryVaultCount >= kMaxReliquaryVaults)
			break;
		if (!IsCathedralDoorMegaTile(dungeon[vp.doorMega.x][vp.doorMega.y]))
			return false;
		if (!IsCathedralGrateMegaTile(dungeon[vp.grateMega.x][vp.grateMega.y]))
			return false;
		const Point intCenterMega {
			(vp.interiorMegaMin.x + vp.interiorMegaMax.x) / 2,
			(vp.interiorMegaMin.y + vp.interiorMegaMax.y) / 2,
		};
		if (!IsCathedralWalkableMegaTile(dungeon[intCenterMega.x][intCenterMega.y]))
			return false;

		ReliquaryVaultAnchor &va = gReliquaryVaults[gReliquaryVaultCount++];
		va.doorTile = vp.doorMega.megaToWorld();
		va.interiorTile = intCenterMega.megaToWorld();
		va.boundsMin = vp.interiorMegaMin.megaToWorld();
		va.boundsMax = vp.interiorMegaMax.megaToWorld() + Displacement { 1, 1 };
		va.hasGrate = true;
		va.isGalleryAlcove = vp.isGalleryAlcove;
		if (vp.isGalleryAlcove)
			galleryAlcoveCount++;
	}

	if (galleryAlcoveCount < 6U)
		return false;

	// -------------------------------------------------------------------------
	// 11. Stage 3 Two-Pass Mega-Tile BFS Verification:
	//     Pass A (doors blocked): airtight proof for EVERY vault/alcove/cell!
	//     Pass B (doors traversable): 100% reachability to EVERY walkable mega-tile,
	//     climax/sanctum, vault, gallery alcove, torture cell, and patrol waypoint!
	// -------------------------------------------------------------------------
	auto isMegaTraversable = [](uint8_t tile, bool allowDoors) {
		if (IsCathedralWalkableMegaTile(tile))
			return true;
		if (tile >= kTileStairsDownMin && tile <= kTileStairsUpMax)
			return true;
		if (allowDoors && IsCathedralDoorMegaTile(tile))
			return true;
		return false;
	};

	auto runMegaBfs = [&](Point startMega, bool allowDoors, std::array<std::array<bool, DMAXY>, DMAXX> &vis) {
		vis = {};
		if (startMega.x < 1 || startMega.x >= DMAXX - 1 || startMega.y < 1 || startMega.y >= DMAXY - 1)
			return;
		if (!isMegaTraversable(dungeon[startMega.x][startMega.y], allowDoors))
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
				if (vis[nx][ny] || !isMegaTraversable(dungeon[nx][ny], allowDoors))
					continue;
				vis[nx][ny] = true;
				q.push({ nx, ny });
			}
		}
	};

	const Point startMega { (ViewPosition.x - 16) / 2, (ViewPosition.y - 16) / 2 };
	std::array<std::array<bool, DMAXY>, DMAXX> visNoDoors {};
	std::array<std::array<bool, DMAXY>, DMAXX> visWithDoors {};
	runMegaBfs(startMega, false, visNoDoors);
	runMegaBfs(startMega, true, visWithDoors);

	const Point climaxCheckMega = bp.isL2
	    ? Point { (gReliquarySanctumAnchor.bossSpawnTile.x - 16) / 2, (gReliquarySanctumAnchor.bossSpawnTile.y - 16) / 2 }
	    : l1StairsDownMega;
	if (!visWithDoors[climaxCheckMega.x][climaxCheckMega.y])
		return false;
	if (!bp.isL2 && !visNoDoors[climaxCheckMega.x][climaxCheckMega.y])
		return false;

	for (const VaultRecordPlan &vp : bp.vaultPlans) {
		for (int my = vp.interiorMegaMin.y; my <= vp.interiorMegaMax.y; ++my) {
			for (int mx = vp.interiorMegaMin.x; mx <= vp.interiorMegaMax.x; ++mx) {
				if (visNoDoors[mx][my])
					return false; // Vault/alcove/cell perimeter leaked!
				if (!visWithDoors[mx][my])
					return false; // Vault/alcove/cell unreachable through its door!
			}
		}
	}

	for (size_t r = 0; r < gReliquaryPatrolRouteCount; ++r) {
		for (size_t w = 0; w < gReliquaryPatrolRoutes[r].waypointCount; ++w) {
			const Point wp = gReliquaryPatrolRoutes[r].waypoints[w];
			const int mx = (wp.x - 16) / 2;
			const int my = (wp.y - 16) / 2;
			if (!visWithDoors[mx][my])
				return false;
		}
	}

	for (int my = 0; my < DMAXY; ++my) {
		for (int mx = 0; mx < DMAXX; ++mx) {
			const uint8_t t = dungeon[mx][my];
			if (t == 0 || t >= 207)
				return false;
			if (mx == 0 || mx == DMAXX - 1 || my == 0 || my == DMAXY - 1) {
				if (IsCathedralWalkableMegaTile(t))
					return false;
			}
			if (IsCathedralWalkableMegaTile(t) && !visWithDoors[mx][my])
				return false;
		}
	}

	// -------------------------------------------------------------------------
	// 12. Anti-Cavern (maxFeaturelessOpenSquare <= 5) + Micro-Noise + Budget Metrics.
	// -------------------------------------------------------------------------
	size_t playableMega = 0;
	size_t lockedPlayableMega = 0;
	size_t solidMasonryMega = 0;
	size_t grateMega = 0;
	size_t microNoise = 0;

	std::vector<Point> doorPositions;
	std::vector<Point> pillarPositions;
	std::array<std::array<int, DMAXY>, DMAXX> openSqDp {};
	int maxFeaturelessSq = 0;

	for (int my = 0; my < DMAXY; ++my) {
		for (int mx = 0; mx < DMAXX; ++mx) {
			const uint8_t t = dungeon[mx][my];
			const bool isWalk = IsCathedralWalkableMegaTile(t);
			if (isWalk) {
				playableMega++;
				if (gLockedPlayableMega.test(mx, my))
					lockedPlayableMega++;

				// Anti-cavern DP outside Arch-Warden Sanctum & Entrance Vestibule.
				const bool featureless = !gSanctumOrVestibuleMega.test(mx, my)
				    && !gPropOccupiedMega.test(mx, my)
				    && t != kTilePillar;
				if (featureless) {
					const int left = (mx > 0) ? openSqDp[mx - 1][my] : 0;
					const int up = (my > 0) ? openSqDp[mx][my - 1] : 0;
					const int diag = (mx > 0 && my > 0) ? openSqDp[mx - 1][my - 1] : 0;
					const int val = 1 + std::min({ left, up, diag });
					openSqDp[mx][my] = val;
					if (val > maxFeaturelessSq)
						maxFeaturelessSq = val;
				}
			} else if (IsCathedralGrateMegaTile(t)) {
				grateMega++;
			} else if (IsCathedralDoorMegaTile(t)) {
				doorPositions.push_back({ mx, my });
			} else if (IsCathedralSolidMasonryMegaTile(t)) {
				solidMasonryMega++;
				if (t != kTilePillar && mx > 0 && mx < DMAXX - 1 && my > 0 && my < DMAXY - 1) {
					int walkCard = 0;
					if (IsCathedralWalkableMegaTile(dungeon[mx - 1][my]))
						walkCard++;
					if (IsCathedralWalkableMegaTile(dungeon[mx + 1][my]))
						walkCard++;
					if (IsCathedralWalkableMegaTile(dungeon[mx][my - 1]))
						walkCard++;
					if (IsCathedralWalkableMegaTile(dungeon[mx][my + 1]))
						walkCard++;
					if (walkCard >= 3)
						microNoise++;
				}
			}
			if (t == kTilePillar) {
				pillarPositions.push_back({ mx, my });
			}
		}
	}

	// Zero back-to-back doors (Manhattan == 1) and zero doors on patrol loops.
	for (size_t i = 0; i < doorPositions.size(); ++i) {
		const Point dp = doorPositions[i];
		for (size_t j = i + 1; j < doorPositions.size(); ++j) {
			const int manh = std::abs(dp.x - doorPositions[j].x) + std::abs(dp.y - doorPositions[j].y);
			if (manh <= 1)
				microNoise++;
		}
		if (gPatrolLoopMega.test(dp.x, dp.y))
			microNoise++;
	}

	// Zero orphaned 1x1 pillars (every pillar must have a symmetric partner at distance 2..6).
	for (size_t i = 0; i < pillarPositions.size(); ++i) {
		bool hasPartner = false;
		for (size_t j = 0; j < pillarPositions.size(); ++j) {
			if (i == j)
				continue;
			const int dx = std::abs(pillarPositions[i].x - pillarPositions[j].x);
			const int dy = std::abs(pillarPositions[i].y - pillarPositions[j].y);
			if ((dx == 0 && dy >= 2 && dy <= 6) || (dy == 0 && dx >= 2 && dx <= 6)) {
				hasPartner = true;
				break;
			}
		}
		if (!hasPartner)
			microNoise++;
	}

	if (microNoise > 0 || grateMega == 0 || maxFeaturelessSq > 5)
		return false;

	const size_t solidAndGrateMega = solidMasonryMega + grateMega;
	if (!usedFallback) {
		// >= 44% solid masonry + interior walls + grates (>= 704 / 1600).
		if (solidAndGrateMega < 704U)
			return false;
		if (playableMega < 690U || playableMega > 880U)
			return false;
	}

	// Compute deterministic 64-bit FNV-1a layout digest covering geometry, sidecars, AND prop placements.
	uint64_t digest = 14695981039346656037ULL;
	auto hashByte = [&](uint8_t b) {
		digest ^= static_cast<uint64_t>(b);
		digest *= 1099511628211ULL;
	};
	auto hashInt = [&](int v) {
		const uint32_t u = static_cast<uint32_t>(v);
		hashByte(static_cast<uint8_t>(u & 0xFFU));
		hashByte(static_cast<uint8_t>((u >> 8U) & 0xFFU));
		hashByte(static_cast<uint8_t>((u >> 16U) & 0xFFU));
		hashByte(static_cast<uint8_t>((u >> 24U) & 0xFFU));
	};

	for (int y = 0; y < DMAXY; ++y)
		for (int x = 0; x < DMAXX; ++x)
			hashByte(dungeon[x][y]);
	hashInt(ViewPosition.x);
	hashInt(ViewPosition.y);
	hashInt(ReliquaryReturnPortalPos.x);
	hashInt(ReliquaryReturnPortalPos.y);
	hashInt(static_cast<int>(gReliquaryVaultCount));
	for (size_t i = 0; i < gReliquaryVaultCount; ++i) {
		hashInt(gReliquaryVaults[i].doorTile.x);
		hashInt(gReliquaryVaults[i].doorTile.y);
		hashInt(gReliquaryVaults[i].interiorTile.x);
		hashInt(gReliquaryVaults[i].interiorTile.y);
		hashByte(gReliquaryVaults[i].hasGrate ? 1U : 0U);
		hashByte(gReliquaryVaults[i].isGalleryAlcove ? 1U : 0U);
	}
	hashByte(gReliquarySanctumAnchor.valid ? 1U : 0U);
	hashInt(gReliquarySanctumAnchor.bossSpawnTile.x);
	hashInt(gReliquarySanctumAnchor.bossSpawnTile.y);
	hashInt(static_cast<int>(gReliquaryPatrolRouteCount));
	for (size_t r = 0; r < gReliquaryPatrolRouteCount; ++r) {
		hashInt(static_cast<int>(gReliquaryPatrolRoutes[r].waypointCount));
		for (size_t w = 0; w < gReliquaryPatrolRoutes[r].waypointCount; ++w) {
			hashInt(gReliquaryPatrolRoutes[r].waypoints[w].x);
			hashInt(gReliquaryPatrolRoutes[r].waypoints[w].y);
		}
	}
	hashInt(static_cast<int>(gReliquaryPropCount));
	for (size_t i = 0; i < gReliquaryPropCount; ++i) {
		hashInt(static_cast<int>(gReliquaryProps[i].objId));
		hashInt(gReliquaryProps[i].worldTile.x);
		hashInt(gReliquaryProps[i].worldTile.y);
	}

	gReliquaryGenStats.retries = retriesUsed;
	gReliquaryGenStats.usedFallback = usedFallback;
	gReliquaryGenStats.layoutDigest = digest;
	gReliquaryGenStats.vaultCount = gReliquaryVaultCount;
	gReliquaryGenStats.galleryAlcoveCount = galleryAlcoveCount;
	gReliquaryGenStats.patrolRouteCount = gReliquaryPatrolRouteCount;
	gReliquaryGenStats.playableMegaTiles = playableMega;
	gReliquaryGenStats.lockedSetPieceMegaTiles = lockedPlayableMega;
	gReliquaryGenStats.solidMasonryMegaTiles = solidMasonryMega;
	gReliquaryGenStats.grateMegaTiles = grateMega;
	gReliquaryGenStats.playableWorldTiles = playableMega * 4U;
	gReliquaryGenStats.microNoiseViolations = microNoise;
	gReliquaryGenStats.maxFeaturelessOpenSquare = static_cast<size_t>(maxFeaturelessSq);
	gReliquaryGenStats.setPiecePropCount = setPieceProps;
	gReliquaryGenStats.ambientPropCount = ambientProps;

	return true;
}

} // namespace

void ResetReliquaryWfcState()
{
	gReliquaryVaults = {};
	gReliquaryVaultCount = 0;
	gReliquarySanctumAnchor = {};
	gReliquaryPatrolRoutes = {};
	gReliquaryPatrolRouteCount = 0;
	gReliquaryProps = {};
	gReliquaryPropCount = 0;
	gReliquaryGenStats = {};
	gClutterForbiddenMega.reset();
	gPatrolLoopMega.reset();
	gLockedPlayableMega.reset();
	gPropOccupiedMega.reset();
	gSanctumOrVestibuleMega.reset();
	gReachableFromEntranceWorld.reset();
	gReachableFromEntranceComputed = false;
	gReliquaryEntranceWorldTile = { -1, -1 };
}

PatrolRouteSpan GetReliquaryWfcPatrolRoutes()
{
	return PatrolRouteSpan(gReliquaryPatrolRoutes.data(), gReliquaryPatrolRouteCount);
}

ReliquaryPropSpan GetReliquaryPropPlacements()
{
	return ReliquaryPropSpan(gReliquaryProps.data(), gReliquaryPropCount);
}

bool IsReliquaryClutterForbiddenTile(Point worldTile)
{
	const int mx = (worldTile.x - 16) / 2;
	const int my = (worldTile.y - 16) / 2;
	if (mx < 0 || mx >= DMAXX || my < 0 || my >= DMAXY)
		return true;
	for (int dy = -1; dy <= 1; ++dy) {
		for (int dx = -1; dx <= 1; ++dx) {
			const int nx = mx + dx;
			const int ny = my + dy;
			if (nx < 0 || nx >= DMAXX || ny < 0 || ny >= DMAXY)
				continue;
			if (gClutterForbiddenMega.test(nx, ny)
			    || gPropOccupiedMega.test(nx, ny)
			    || IsCathedralDoorMegaTile(dungeon[nx][ny])) {
				return true;
			}
		}
	}
	return false;
}

bool IsReliquaryVaultInteriorTile(Point worldTile)
{
	for (size_t i = 0; i < gReliquaryVaultCount; ++i) {
		const ReliquaryVaultAnchor &va = gReliquaryVaults[i];
		if (worldTile.x >= va.boundsMin.x && worldTile.x <= va.boundsMax.x
		    && worldTile.y >= va.boundsMin.y && worldTile.y <= va.boundsMax.y) {
			return true;
		}
	}
	return false;
}

bool IsReliquaryTileReachableFromEntrance(Point worldTile)
{
	if (!InDungeonBounds(worldTile))
		return false;

	if (!gReachableFromEntranceComputed) {
		gReachableFromEntranceWorld.reset();
		gReachableFromEntranceComputed = true;

		auto isWorldTileTraversable = [](Point p) {
			if (!InDungeonBounds(p))
				return false;
			if (p.x < 16 || p.x >= 96 || p.y < 16 || p.y >= 96)
				return false;
			const int mx = (p.x - 16) / 2;
			const int my = (p.y - 16) / 2;
			if (mx <= 0 || mx >= DMAXX - 1 || my <= 0 || my >= DMAXY - 1)
				return false;
			const uint8_t megaTile = dungeon[mx][my];
			if (IsCathedralGrateMegaTile(megaTile) || IsCathedralSolidMasonryMegaTile(megaTile))
				return false;
			if (IsCathedralDoorMegaTile(megaTile))
				return true;
			if (Object *obj = FindObjectAtPosition(p, true); obj != nullptr && obj->isDoor())
				return true;
			const int piece = dPiece[p.x][p.y];
			if (piece == 0)
				return false;
			return !TileHasAny(piece, TileProperties::Solid);
		};

		const Point seed = InDungeonBounds(gReliquaryEntranceWorldTile)
		    ? gReliquaryEntranceWorldTile
		    : (InDungeonBounds(ReliquaryReturnPortalPos) ? ReliquaryReturnPortalPos : ViewPosition);

		Point start { -1, -1 };
		if (InDungeonBounds(seed)) {
			if (isWorldTileTraversable(seed)) {
				start = seed;
			} else {
				for (int r = 1; r <= 2 && !InDungeonBounds(start); ++r) {
					for (int dy = -r; dy <= r && !InDungeonBounds(start); ++dy) {
						for (int dx = -r; dx <= r && !InDungeonBounds(start); ++dx) {
							const Point cand = seed + Displacement { dx, dy };
							if (isWorldTileTraversable(cand))
								start = cand;
						}
					}
				}
			}
		}

		if (InDungeonBounds(start)) {
			std::queue<Point> q;
			gReachableFromEntranceWorld.set(start.x, start.y);
			q.push(start);
			while (!q.empty()) {
				const Point cur = q.front();
				q.pop();
				for (int d = 0; d < 4; ++d) {
					const Point next { cur.x + kDirDx[d], cur.y + kDirDy[d] };
					if (!InDungeonBounds(next) || gReachableFromEntranceWorld.test(next.x, next.y))
						continue;
					if (!isWorldTileTraversable(next))
						continue;
					gReachableFromEntranceWorld.set(next.x, next.y);
					q.push(next);
				}
			}
		}
	}

	return gReachableFromEntranceWorld.test(worldTile.x, worldTile.y);
}

bool IsObjectGraphicPreloadedForReliquary(object_graphic_id gfxId)
{
	switch (gfxId) {
	case OFILE_L1BRAZ:
	case OFILE_L1DOORS:
	case OFILE_CHEST1:
	case OFILE_CHEST2:
	case OFILE_CHEST3:
	case OFILE_CANDLE2:
	case OFILE_BOOK2:
	case OFILE_TSOUL:
	case OFILE_WTORCH4:
	case OFILE_WTORCH3:
	case OFILE_SARC:
	case OFILE_BCASE:
	case OFILE_BARREL:
	case OFILE_BARRELEX:
	case OFILE_TRAPHOLE:
	case OFILE_ALTBOY:
	case OFILE_MCIRL:
		return true;
	default:
		return false;
	}
}

bool IsCathedralWalkableMegaTile(uint8_t tileId)
{
	if (tileId == 0 || tileId >= 207)
		return false;
	const uint8_t base = GetCathedralBaseTileType(tileId);
	if (base == kTileFloor)
		return true;
	if (tileId == kTileVArch || tileId == kTileHArch || tileId == kTileDArch)
		return true;
	return false;
}

bool IsCathedralGrateMegaTile(uint8_t tileId)
{
	return tileId == kTileVFence
	    || tileId == kTileHFence
	    || tileId == kTileDFence
	    || tileId == kTileVFenceEnd
	    || tileId == kTileHFenceVWall
	    || tileId == kTileHWallVFence
	    || tileId == kTileHArchVFence;
}

bool IsCathedralDoorMegaTile(uint8_t tileId)
{
	return tileId == kTileVDoor || tileId == kTileHDoor;
}

bool IsCathedralSolidMasonryMegaTile(uint8_t tileId)
{
	if (tileId == 0 || tileId >= 207)
		return false;
	if (IsCathedralWalkableMegaTile(tileId) || IsCathedralGrateMegaTile(tileId) || IsCathedralDoorMegaTile(tileId))
		return false;
	if (tileId >= kTileStairsDownMin && tileId <= kTileStairsUpMax)
		return false;
	if (tileId == kTileDirt
	    || tileId == kTileDirtHwall || tileId == kTileDirtVwall
	    || tileId == kTileVDirtCorner || tileId == kTileHDirtCorner
	    || tileId == kTileDirtHwallEnd || tileId == kTileDirtVwallEnd
	    || tileId == kTileDirtHWall2 || tileId == kTileDirtVWall2
	    || tileId == kTileDirtCorner2 || tileId == kTileDirtHWallEnd2 || tileId == kTileDirtVWallEnd2) {
		return true;
	}
	const uint8_t base = GetCathedralBaseTileType(tileId);
	return base == kTileVWall || base == kTileHWall || base == kTileCorner || base == kTileDWall
	    || base == kTileVWallEnd || base == kTileHWallEnd || base == kTileVCorner || base == kTileHCorner
	    || base == kTilePillar || base == kTileHArchVWall || base == kTileHWallVArch
	    || base == kTileHArchEnd || base == kTileVArchEnd;
}

void GenerateReliquaryLevel(uint32_t seed, lvl_entry entry)
{
	ResetReliquaryWfcState();
	const bool isL2 = (currlevel == kReliquaryLevel2);

	// Target open wing chunks for ~740-840 playable mega-tiles (1.20x-1.37x Cathedral) & >=45% solid/wall/grate.
	const int targetOpenWingChunks = isL2 ? 42 : 46;

	for (uint32_t retry = 0; retry < kReliquaryWfcMaxRetries; ++retry) {
		const uint32_t attemptSeed = seed ^ (retry * 0x9E3779B9U) ^ (isL2 ? 0x52454C32U : 0x52454C31U);
		SetRndSeed(attemptSeed);
		DRLG_InitTrans();

		FloorBlueprint bp;
		BuildStage1Blueprint(bp, isL2, attemptSeed);

		ChunkSolveResult res;
		if (!SolveCoarseWfc(bp, targetOpenWingChunks, res))
			continue;

		StitchChunkSeams(bp, res);

		if (MaterializeAndValidate(bp, res, entry, retry, false)) {
			return;
		}
	}

	// Guaranteed-valid deterministic carved macro fallback.
	const uint32_t fallbackSeed = seed ^ (isL2 ? 0xFA11BA02U : 0xFA11BA01U);
	SetRndSeed(fallbackSeed);
	DRLG_InitTrans();

	FloorBlueprint bp;
	BuildStage1Blueprint(bp, isL2, fallbackSeed);

	ChunkSolveResult fallbackRes;
	BuildDeterministicMacroFallback(bp, fallbackRes);
	StitchChunkSeams(bp, fallbackRes);
	MaterializeAndValidate(bp, fallbackRes, entry, kReliquaryWfcMaxRetries, true);
}

std::string FormatReliquaryAsciiFloorplan()
{
	std::array<std::array<char, DMAXX>, DMAXY> grid {};
	for (int y = 0; y < DMAXY; ++y) {
		for (int x = 0; x < DMAXX; ++x) {
			const uint8_t t = dungeon[x][y];
			if (t >= kTileStairsDownMin && t <= kTileStairsDownMax) {
				grid[y][x] = 'D';
			} else if (t >= kTileStairsUpMin && t <= kTileStairsUpMax) {
				grid[y][x] = 'U';
			} else if (IsCathedralDoorMegaTile(t)) {
				grid[y][x] = '+';
			} else if (IsCathedralGrateMegaTile(t)) {
				grid[y][x] = '=';
			} else if (t == kTilePillar) {
				grid[y][x] = 'P';
			} else if (IsCathedralWalkableMegaTile(t)) {
				grid[y][x] = '.';
			} else {
				grid[y][x] = '#';
			}
		}
	}

	// Overlay Patrol Loop lanes ('o').
	for (size_t r = 0; r < gReliquaryPatrolRouteCount; ++r) {
		const PatrolRoute &route = gReliquaryPatrolRoutes[r];
		for (size_t w = 0; w < route.waypointCount; ++w) {
			const Point a = route.waypoints[w];
			const Point b = route.waypoints[(w + 1) % route.waypointCount];
			const int dx = (b.x > a.x) ? 1 : (b.x < a.x ? -1 : 0);
			const int dy = (b.y > a.y) ? 1 : (b.y < a.y ? -1 : 0);
			Point cur = a;
			while (true) {
				const int mx = (cur.x - 16) / 2;
				const int my = (cur.y - 16) / 2;
				if (mx >= 0 && mx < DMAXX && my >= 0 && my < DMAXY && grid[my][mx] == '.') {
					grid[my][mx] = 'o';
				}
				if (cur == b)
					break;
				cur.x += dx;
				cur.y += dy;
			}
		}
	}

	// Overlay spawned set-piece & ambient props (B=Bookcase, L=Lectern, T=Torture, A=Altar, O=MagicCircle, F=Brazier/Torch, S=Sarc/Chest).
	for (size_t i = 0; i < gReliquaryPropCount; ++i) {
		const ReliquaryPropPlacement &prop = gReliquaryProps[i];
		const int mx = (prop.worldTile.x - 16) / 2;
		const int my = (prop.worldTile.y - 16) / 2;
		if (mx < 0 || mx >= DMAXX || my < 0 || my >= DMAXY)
			continue;
		char ch = 'S';
		switch (prop.category) {
		case ReliquaryPropCategory::Bookcase:
			ch = 'B';
			break;
		case ReliquaryPropCategory::Lectern:
			ch = 'L';
			break;
		case ReliquaryPropCategory::Torture:
			ch = 'T';
			break;
		case ReliquaryPropCategory::Altar:
			ch = 'A';
			break;
		case ReliquaryPropCategory::MagicCircle:
			ch = 'O';
			break;
		case ReliquaryPropCategory::Brazier:
		case ReliquaryPropCategory::Torch:
			ch = 'F';
			break;
		case ReliquaryPropCategory::VaultContainer:
			ch = 'S';
			break;
		}
		grid[my][mx] = ch;
	}

	// Overlay L2 Arch-Warden Sanctum Boss Anchor ('*').
	if (gReliquarySanctumAnchor.valid) {
		const int bx = (gReliquarySanctumAnchor.bossSpawnTile.x - 16) / 2;
		const int by = (gReliquarySanctumAnchor.bossSpawnTile.y - 16) / 2;
		if (bx >= 0 && bx < DMAXX && by >= 0 && by < DMAXY)
			grid[by][bx] = '*';
	}

	// Overlay Entrance / Portal ('E').
	const Point entranceWorld = InDungeonBounds(ReliquaryReturnPortalPos) ? ReliquaryReturnPortalPos : ViewPosition;
	if (InDungeonBounds(entranceWorld)) {
		const int ex = (entranceWorld.x - 16) / 2;
		const int ey = (entranceWorld.y - 16) / 2;
		if (ex >= 0 && ex < DMAXX && ey >= 0 && ey < DMAXY)
			grid[ey][ex] = 'E';
	}

	std::string out;
	out.reserve(static_cast<size_t>((DMAXX + 1) * DMAXY));
	for (int y = 0; y < DMAXY; ++y) {
		for (int x = 0; x < DMAXX; ++x) {
			out.push_back(grid[y][x]);
		}
		out.push_back('\n');
	}
	return out;
}

} // namespace devilution
