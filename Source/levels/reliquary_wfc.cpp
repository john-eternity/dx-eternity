/**
 * @file reliquary_wfc.cpp
 *
 * Phase 2 Structured Set-Piece + Coarse 2x2-Chunk Pure-Integer MRV WFC generator
 * for The Sealed Horadric Reliquary (levels 17-18).
 *
 * Architecture:
 *  - Operates strictly on a coarse 19x19 grid of 2x2 mega-tile architectural chunks
 *    (38x38 active interior + 1-mega-tile solid outer border inside unmodified 40x40).
 *  - Stage 1: Pre-stamps axial spine, Entrance Vestibule, 2 doorless Patrol Cloisters,
 *    2-3 airtight Pressurized Vaults (solid walls + >=1 iron grate + exactly 1 closed door),
 *    and Floor Climax (L1 Guarded Stairwell / L2 Symmetrical Grand Approach + Inner Sanctum).
 *  - Stage 2: Pure-integer MRV + AC-3 WFC over 23 curated 2x2 architectural modules with
 *    zone-specific integer weights and anti-Cathedral adjacency bans (zero floats/log2).
 *  - Stage 3: Mandatory 2-pass BFS connectivity & vault airtightness verifier, micro-noise
 *    validator, Cathedral l1.til materialization, and deterministic sidecar emission.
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

namespace devilution {

std::array<ReliquaryVaultAnchor, kMaxReliquaryVaults> gReliquaryVaults {};
size_t gReliquaryVaultCount = 0;
ReliquarySanctumAnchor gReliquarySanctumAnchor {};
std::array<PatrolRoute, kMaxPatrolRoutes> gReliquaryPatrolRoutes {};
size_t gReliquaryPatrolRouteCount = 0;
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

// Edge socket types on coarse 2x2 chunk boundaries.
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

// 23 curated coarse 2x2 mega-tile architectural modules (15-25 max).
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
// Columns: M_SOLID..M_BRAZIER_CHAMBER (23 entries).
constexpr uint16_t kZoneWeights[ZONE_COUNT][M_COUNT] = {
	// ZONE_LOCKED (unused during MRV collapse; fallback weight 1)
	{ 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
	// ZONE_SPINE: heavily weights colonnades, straight halls, and rhythmic stone piers
	{ 28, 22, 22, 26, 26, 8, 8, 8, 8, 12, 12, 12, 12, 5, 10, 10, 10, 10, 4, 4, 4, 4, 4 },
	// ZONE_VAULT_WING: heavy carved-masonry negative space + grate-lined viewing corridors
	{ 46, 18, 18, 4, 4, 11, 11, 11, 11, 10, 10, 10, 10, 3, 20, 20, 20, 20, 6, 6, 6, 6, 2 },
	// ZONE_PATROL_BUFFER: zero clutter (brazier=0), clean wide stone/grate sightlines
	{ 42, 20, 20, 4, 4, 10, 10, 10, 10, 9, 9, 9, 9, 3, 18, 18, 18, 18, 5, 5, 5, 5, 0 },
	// ZONE_OUTER_CLOISTER: very heavy solid masonry negative space framing outer galleries
	{ 62, 14, 14, 2, 2, 10, 10, 10, 10, 7, 7, 7, 7, 2, 12, 12, 12, 12, 6, 6, 6, 6, 1 },
};

// Portable pure-integer popcount (identical across GCC, Clang, MinGW-w64).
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

// Precomputed module compatibility table: kCompat[modA][dir] bitmask of allowed modB at neighbor dir.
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
					// Anti-Cathedral ban 1: forbid adjacent 4-way chambers (prevents square box-room spam).
					if (kModules[a].isFourWay && kModules[b].isFourWay)
						continue;
					// Anti-Cathedral ban 2: forbid two alcoves connecting only to each other (floating 2-chunk pocket).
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

struct VaultPlan {
	int u0 = 0;
	int v0 = 0;
	int faceSide = 1; // +1: opens toward +v (v0+3); -1: opens toward -v (v0-1)
	Point doorMega { -1, -1 };
	Point interiorMegaMin { -1, -1 };
	Point interiorMegaMax { -1, -1 };
	Point grateMega1 { -1, -1 };
	Point grateMega2 { -1, -1 };
	Point viewOutsideMega { -1, -1 };
};

struct CloisterPlan {
	int u0 = 0;
	int v0 = 0;
	int w = 4; // chunk width along u
	int h = 3; // chunk height along v
	Point megaMin { -1, -1 };
	Point megaMax { -1, -1 };
	PatrolRoute route {};
};

struct GrateBayPlan {
	int u0 = 0;
	int u1 = 0;
	int vWallChunk = 0; // chunk row whose edge touches the hall
	int sideSign = -1;  // -1: bay at v < vHall (grate on bottom of vWallChunk); +1: bay at v > vHall (grate on top of vWallChunk)
};

// Transient clutter-exclusion mask (rebuilt every Reliquary floor load, cleared on reset).
Bitset2d<DMAXX, DMAXY> gClutterForbiddenMega;
Bitset2d<DMAXX, DMAXY> gPatrolLoopMega;
Bitset2d<DMAXX, DMAXY> gLockedPlayableMega;
Bitset2d<DMAXX, DMAXY> gVaultInteriorMega;
Bitset2d<DMAXX, DMAXY> gVaultShellMega;

Point SpineChunkToGrid(int u, int v, bool axisHorizontal)
{
	return axisHorizontal ? Point { u, v } : Point { v, u };
}

Point SpineMegaToGrid(int mu, int mv, bool axisHorizontal)
{
	return axisHorizontal ? Point { mu, mv } : Point { mv, mu };
}

int SpineDirToGridDir(int spineDir, bool axisHorizontal)
{
	// In spine frame: 0=North(-v), 1=East(+u), 2=South(+v), 3=West(-u).
	if (axisHorizontal)
		return spineDir;
	// Transposed (cx=v, cy=u): -v -> West(-cx), +u -> South(+cy), +v -> East(+cx), -u -> North(-cy).
	switch (spineDir) {
	case kDirN:
		return kDirW;
	case kDirE:
		return kDirS;
	case kDirS:
		return kDirE;
	default:
		return kDirN;
	}
}

uint32_t MaskWithEdge(int dir, EdgeSocket required)
{
	uint32_t m = 0;
	for (int i = 0; i < M_COUNT; ++i) {
		if (kModules[i].edges[dir] == required)
			m |= (1U << static_cast<uint32_t>(i));
	}
	return m;
}

uint32_t MaskAllowingNeighborEdge(int dir, EdgeSocket neighborEdge)
{
	uint32_t m = 0;
	for (int i = 0; i < M_COUNT; ++i) {
		if (AreSocketsCompatible(kModules[i].edges[dir], neighborEdge))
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

struct FloorBlueprint {
	bool isL2 = false;
	bool axisHorizontal = true;
	int cloisterMirror = 0;
	size_t desiredVaultCount = 3;

	std::array<std::array<BlueprintZone, kChunkH>, kChunkW> zone {};
	std::array<std::array<uint32_t, kChunkH>, kChunkW> initialDomain {};
	std::array<std::array<bool, kChunkH>, kChunkW> isPinned {};
	std::array<std::array<bool, kChunkH>, kChunkW> isLockedSolid {};
	std::array<std::array<bool, kChunkH>, kChunkW> isLockedPlayable {};
	std::array<std::array<bool, kChunkH>, kChunkW> isVaultChunk {};
	std::array<std::array<bool, kChunkH>, kChunkW> isCloisterChunk {};
	std::array<std::array<bool, kChunkH>, kChunkW> isCloisterCore {};

	std::vector<VaultPlan> vaults;
	std::vector<CloisterPlan> cloisters;
	std::vector<GrateBayPlan> grateBays;
	std::vector<Point> requiredSockets; // Grid chunk coordinates that MUST be BFS-reachable from Entrance

	Point entranceChunk { 2, 9 };
	Point climaxChunk { 16, 9 };
	Point entranceMega { 5, 19 };
	Point climaxMega { 33, 19 };
	Point l1StairsDownMega { 32, 18 };
	Point l2StairsUpMega { 4, 13 };
};

void PinChunkModule(FloorBlueprint &bp, int u, int v, WfcModuleId mod, bool countAsLockedPlayable)
{
	if (u < 0 || u >= kChunkW || v < 0 || v >= kChunkH)
		return;
	const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
	bp.zone[g.x][g.y] = ZONE_LOCKED;
	bp.initialDomain[g.x][g.y] = (1U << static_cast<uint32_t>(mod));
	bp.isPinned[g.x][g.y] = true;
	bp.isLockedSolid[g.x][g.y] = !kModules[mod].walkable;
	bp.isLockedPlayable[g.x][g.y] = countAsLockedPlayable && kModules[mod].walkable;
}

void PinChunkWalkableConstraint(FloorBlueprint &bp, int u, int v, uint32_t allowedMask, bool countAsLockedPlayable)
{
	if (u < 0 || u >= kChunkW || v < 0 || v >= kChunkH)
		return;
	const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
	bp.zone[g.x][g.y] = ZONE_LOCKED;
	bp.initialDomain[g.x][g.y] = allowedMask;
	bp.isPinned[g.x][g.y] = true;
	bp.isLockedSolid[g.x][g.y] = false;
	bp.isLockedPlayable[g.x][g.y] = countAsLockedPlayable;
}

void ConstrainUnpinnedNeighborEdge(FloorBlueprint &bp, int u, int v, int spineDirFromNeighbor, EdgeSocket edgePresentedBySetPiece)
{
	if (u < 0 || u >= kChunkW || v < 0 || v >= kChunkH)
		return;
	const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
	if (bp.isPinned[g.x][g.y])
		return;
	const int gridDir = SpineDirToGridDir(spineDirFromNeighbor, bp.axisHorizontal);
	const uint32_t compat = MaskAllowingNeighborEdge(gridDir, edgePresentedBySetPiece);
	if ((bp.initialDomain[g.x][g.y] & compat) != 0U) {
		bp.initialDomain[g.x][g.y] &= compat;
	}
}

void BuildStage1Blueprint(FloorBlueprint &bp, bool isL2, uint32_t attemptSeed)
{
	bp = {};
	bp.isL2 = isL2;

	// Deterministic macro orientation & symmetry choices derived strictly from integer RNG.
	bp.axisHorizontal = ((attemptSeed & 1U) == 0U);
	bp.cloisterMirror = static_cast<int>((attemptSeed >> 1U) & 1U);
	bp.desiredVaultCount = (((attemptSeed >> 2U) % 3U) == 0U) ? 2U : 3U;

	// Default blueprint zones before pinning Stage 1 set pieces.
	for (int u = 0; u < kChunkW; ++u) {
		for (int v = 0; v < kChunkH; ++v) {
			const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
			BlueprintZone z = ZONE_VAULT_WING;
			if (u == 0 || u == kChunkW - 1 || v == 0 || v == kChunkH - 1) {
				z = ZONE_OUTER_CLOISTER;
			} else if (v >= 8 && v <= 10 && u >= 4 && u <= 14) {
				z = ZONE_SPINE;
			}
			bp.zone[g.x][g.y] = z;
			bp.initialDomain[g.x][g.y] = kAllModulesMask;
		}
	}

	// Enforce solid outer chunk-grid boundary edges so corridors never bleed into the 1-mega-tile outer wall unpredictably.
	for (int cx = 0; cx < kChunkW; ++cx) {
		bp.initialDomain[cx][0] &= MaskWithEdge(kDirN, S_SOLID);
		bp.initialDomain[cx][kChunkH - 1] &= MaskWithEdge(kDirS, S_SOLID);
	}
	for (int cy = 0; cy < kChunkH; ++cy) {
		bp.initialDomain[0][cy] &= MaskWithEdge(kDirW, S_SOLID);
		bp.initialDomain[kChunkW - 1][cy] &= MaskWithEdge(kDirE, S_SOLID);
	}

	// -------------------------------------------------------------------------
	// 1. ENTRANCE VESTIBULE (L1 & L2): u in [1..3], v in [7..11]
	// -------------------------------------------------------------------------
	for (int u = 1; u <= 3; ++u) {
		for (int v = 7; v <= 11; ++v) {
			PinChunkWalkableConstraint(bp, u, v, MaskOpenChunks(), true);
		}
	}
	// Solid west/north back wall behind Entrance Vestibule (required for L2 L5STAIRSUP on vertical axis & clean framing on L1).
	for (int v = 7; v <= 11; ++v) {
		PinChunkModule(bp, 0, v, M_SOLID_MASONRY, false);
	}
	bp.entranceChunk = SpineChunkToGrid(2, 9, bp.axisHorizontal);
	bp.entranceMega = SpineMegaToGrid(5, 19, bp.axisHorizontal);

	if (isL2) {
		if (bp.axisHorizontal) {
			// Guarantee pure Dirt (my=11..13) + HWall (my=14) north of Entrance Vestibule for L5STAIRSUP at (4, 13).
			for (int u = 0; u <= 3; ++u) {
				PinChunkModule(bp, u, 6, M_SOLID_MASONRY, false);
			}
			for (int u = 1; u <= 3; ++u) {
				PinChunkModule(bp, u, 5, M_SOLID_MASONRY, false);
			}
			bp.l2StairsUpMega = { 4, 13 };
			// South flank iron-grate viewing bay at u in [1..2], v in [12..13], anchored by solid piers at u=0 and u=3,v=12.
			PinChunkModule(bp, 0, 12, M_SOLID_MASONRY, false);
			PinChunkModule(bp, 0, 13, M_SOLID_MASONRY, false);
			PinChunkModule(bp, 3, 12, M_SOLID_MASONRY, false);
			for (int u = 1; u <= 2; ++u) {
				PinChunkWalkableConstraint(bp, u, 12, MaskOpenChunks(), true);
				PinChunkWalkableConstraint(bp, u, 13, MaskOpenChunks(), true);
			}
			bp.grateBays.push_back({ 1, 2, 12, +1 });
			bp.requiredSockets.push_back(SpineChunkToGrid(2, 13, bp.axisHorizontal));
		} else {
			// Vertical spine: u=0 is north border -> my=1 is pure Dirt, my=2 is HWall, my=3..4 is Floor -> L5STAIRSUP at (18, 1).
			bp.l2StairsUpMega = { 18, 1 };
			// Both West (v=5..6) and East (v=12..13) flanks host symmetrical iron-grate viewing bays anchored by solid piers!
			PinChunkModule(bp, 0, 5, M_SOLID_MASONRY, false);
			PinChunkModule(bp, 0, 6, M_SOLID_MASONRY, false);
			PinChunkModule(bp, 3, 6, M_SOLID_MASONRY, false);
			PinChunkModule(bp, 0, 12, M_SOLID_MASONRY, false);
			PinChunkModule(bp, 0, 13, M_SOLID_MASONRY, false);
			PinChunkModule(bp, 3, 12, M_SOLID_MASONRY, false);
			for (int u = 1; u <= 2; ++u) {
				PinChunkWalkableConstraint(bp, u, 5, MaskOpenChunks(), true);
				PinChunkWalkableConstraint(bp, u, 6, MaskOpenChunks(), true);
				PinChunkWalkableConstraint(bp, u, 12, MaskOpenChunks(), true);
				PinChunkWalkableConstraint(bp, u, 13, MaskOpenChunks(), true);
			}
			bp.grateBays.push_back({ 1, 2, 6, -1 });
			bp.grateBays.push_back({ 1, 2, 12, +1 });
			bp.requiredSockets.push_back(SpineChunkToGrid(2, 5, bp.axisHorizontal));
			bp.requiredSockets.push_back(SpineChunkToGrid(2, 13, bp.axisHorizontal));
		}
	} else {
		// L1 Entrance Vestibule: symmetrical iron-grate viewing bays on BOTH flanks (v=5..6 and v=12..13), anchored by solid piers.
		PinChunkModule(bp, 0, 5, M_SOLID_MASONRY, false);
		PinChunkModule(bp, 0, 6, M_SOLID_MASONRY, false);
		PinChunkModule(bp, 3, 6, M_SOLID_MASONRY, false);
		PinChunkModule(bp, 0, 12, M_SOLID_MASONRY, false);
		PinChunkModule(bp, 0, 13, M_SOLID_MASONRY, false);
		PinChunkModule(bp, 3, 12, M_SOLID_MASONRY, false);
		for (int u = 1; u <= 2; ++u) {
			PinChunkWalkableConstraint(bp, u, 5, MaskOpenChunks(), true);
			PinChunkWalkableConstraint(bp, u, 6, MaskOpenChunks(), true);
			PinChunkWalkableConstraint(bp, u, 12, MaskOpenChunks(), true);
			PinChunkWalkableConstraint(bp, u, 13, MaskOpenChunks(), true);
		}
		bp.grateBays.push_back({ 1, 2, 6, -1 });
		bp.grateBays.push_back({ 1, 2, 12, +1 });
		bp.requiredSockets.push_back(SpineChunkToGrid(2, 5, bp.axisHorizontal));
		bp.requiredSockets.push_back(SpineChunkToGrid(2, 13, bp.axisHorizontal));
	}

	// -------------------------------------------------------------------------
	// 2. CENTRAL AXIAL NAVE / SPINE (Mirrored across v == 9)
	// -------------------------------------------------------------------------
	for (int u = 4; u <= 14; ++u) {
		PinChunkWalkableConstraint(bp, u, 9, MaskOpenChunks(), true);
	}
	if (!isL2) {
		// L1: rhythmic symmetrical colonnade transept bays at u=6, 9, 12 with carved stone piers between.
		constexpr std::array<int, 3> kL1Bays = { 6, 9, 12 };
		for (int u : kL1Bays) {
			PinChunkWalkableConstraint(bp, u, 8, MaskOpenChunks(), true);
			PinChunkWalkableConstraint(bp, u, 10, MaskOpenChunks(), true);
		}
		// Rhythmic solid masonry piers framing the entrance & stairwell thresholds.
		PinChunkModule(bp, 4, 8, M_SOLID_MASONRY, false);
		PinChunkModule(bp, 4, 10, M_SOLID_MASONRY, false);
		PinChunkModule(bp, 14, 8, M_SOLID_MASONRY, false);
		PinChunkModule(bp, 14, 10, M_SOLID_MASONRY, false);
	} else {
		// L2: Nave bays at u=6, 9 + Symmetrical Grand Approach at u=11..13, v=8..10 leading into Inner Sanctum.
		PinChunkWalkableConstraint(bp, 6, 8, MaskOpenChunks(), true);
		PinChunkWalkableConstraint(bp, 6, 10, MaskOpenChunks(), true);
		PinChunkWalkableConstraint(bp, 9, 8, MaskOpenChunks(), true);
		PinChunkWalkableConstraint(bp, 9, 10, MaskOpenChunks(), true);
		PinChunkModule(bp, 4, 8, M_SOLID_MASONRY, false);
		PinChunkModule(bp, 4, 10, M_SOLID_MASONRY, false);
		for (int u = 11; u <= 13; ++u) {
			for (int v = 8; v <= 10; ++v) {
				PinChunkWalkableConstraint(bp, u, v, MaskOpenChunks(), true);
			}
		}
	}

	// -------------------------------------------------------------------------
	// 3. FLOOR CLIMAX SET PIECE (L1 Guarded Stairwell vs L2 Inner Sanctum)
	// -------------------------------------------------------------------------
	if (!isL2) {
		// L1 Guarded Stairwell Chamber: u in [15..17], v in [7..11].
		for (int u = 15; u <= 17; ++u) {
			for (int v = 7; v <= 11; ++v) {
				PinChunkWalkableConstraint(bp, u, v, MaskOpenChunks(), true);
			}
		}
		for (int v = 7; v <= 11; ++v) {
			PinChunkModule(bp, 18, v, M_SOLID_MASONRY, false);
		}
		bp.climaxChunk = SpineChunkToGrid(16, 9, bp.axisHorizontal);
		bp.climaxMega = SpineMegaToGrid(33, 19, bp.axisHorizontal);
		bp.l1StairsDownMega = bp.axisHorizontal ? Point { 32, 18 } : Point { 18, 32 };
	} else {
		// L2 Symmetrical Inner Sanctum Boss Chamber (Arch-Warden Kellas): u in [14..17], v in [7..11].
		for (int u = 14; u <= 17; ++u) {
			for (int v = 7; v <= 11; ++v) {
				PinChunkWalkableConstraint(bp, u, v, MaskOpenChunks(), true);
			}
		}
		for (int v = 7; v <= 11; ++v) {
			PinChunkModule(bp, 18, v, M_SOLID_MASONRY, false);
		}
		bp.climaxChunk = SpineChunkToGrid(15, 9, bp.axisHorizontal);
		bp.climaxMega = SpineMegaToGrid(32, 19, bp.axisHorizontal);
	}
	bp.requiredSockets.push_back(bp.climaxChunk);

	// -------------------------------------------------------------------------
	// 4. PATROL GALLERIES / CLOISTERS (2 Doorless Closed-Loop Rings per floor)
	// -------------------------------------------------------------------------
	auto addCloister = [&](int u0, int v0, int w, int h) {
		CloisterPlan c;
		c.u0 = u0;
		c.v0 = v0;
		c.w = w;
		c.h = h;
		for (int du = 0; du < w; ++du) {
			for (int dv = 0; dv < h; ++dv) {
				const int u = u0 + du;
				const int v = v0 + dv;
				const bool isCore = (du >= 1 && du <= w - 2 && dv >= 1 && dv <= h - 2);
				const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
				bp.isCloisterChunk[g.x][g.y] = true;
				bp.isCloisterCore[g.x][g.y] = isCore;
				if (isCore) {
					PinChunkModule(bp, u, v, M_SOLID_MASONRY, false);
				} else {
					PinChunkWalkableConstraint(bp, u, v, MaskOpenChunks(), true);
				}
			}
		}
		// Tag surrounding 1-chunk ring as ZONE_PATROL_BUFFER (zero clutter).
		for (int du = -1; du <= w; ++du) {
			for (int dv = -1; dv <= h; ++dv) {
				const int u = u0 + du;
				const int v = v0 + dv;
				if (u < 0 || u >= kChunkW || v < 0 || v >= kChunkH)
					continue;
				const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
				if (!bp.isPinned[g.x][g.y]) {
					bp.zone[g.x][g.y] = ZONE_PATROL_BUFFER;
				}
			}
		}
		bp.requiredSockets.push_back(SpineChunkToGrid(u0 + w / 2, v0, bp.axisHorizontal));
		bp.cloisters.push_back(c);
	};

	if (!isL2) {
		// L1 Outer Containment Cloisters: two staggered 4x3 cloister rings in opposite wings.
		if (bp.cloisterMirror == 0) {
			addCloister(4, 2, 4, 3);   // North-West Cloister
			addCloister(10, 14, 4, 3); // South-East Cloister
		} else {
			addCloister(4, 14, 4, 3); // South-West Cloister
			addCloister(10, 2, 4, 3); // North-East Cloister
		}
	} else {
		// L2 Inner Sanctum Guard Cloisters: symmetrical twin 3x3 cloister rings flanking the nave.
		addCloister(5, 2, 3, 3);  // North Guard Cloister
		addCloister(5, 14, 3, 3); // South Guard Cloister
	}

	// -------------------------------------------------------------------------
	// 5. PRESSURIZED RELIQUARY VAULTS (2-3 Airtight Vaults per floor, 3x3 chunks + 3x1 Viewing Hall)
	// -------------------------------------------------------------------------
	auto addVault = [&](int u0, int v0, int faceSide) {
		VaultPlan vp;
		vp.u0 = u0;
		vp.v0 = v0;
		vp.faceSide = faceSide;

		// Pin the 3x3 vault chunk footprint as locked vault region.
		for (int du = 0; du < 3; ++du) {
			for (int dv = 0; dv < 3; ++dv) {
				const int u = u0 + du;
				const int v = v0 + dv;
				const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
				bp.zone[g.x][g.y] = ZONE_LOCKED;
				bp.initialDomain[g.x][g.y] = (1U << M_SOLID_MASONRY);
				bp.isPinned[g.x][g.y] = true;
				bp.isVaultChunk[g.x][g.y] = true;
				bp.isLockedSolid[g.x][g.y] = true;
				bp.isLockedPlayable[g.x][g.y] = false;
			}
		}

		// Pin the 3x1 Viewing Gallery immediately in front of the vault's grates + single door
		// so the viewing corridor is guaranteed >= 3 mega-tiles wide (zero 1-tile noise).
		const int vView = (faceSide > 0) ? (v0 + 3) : (v0 - 1);
		for (int du = 0; du < 3; ++du) {
			PinChunkWalkableConstraint(bp, u0 + du, vView, MaskOpenChunks(), false);
		}
		bp.requiredSockets.push_back(SpineChunkToGrid(u0 + 1, vView, bp.axisHorizontal));

		// Constrain WFC chunks on the 3 sealed exterior sides of the vault to present S_SOLID
		// so WFC respects the airtight vault walls and routes only to the exposed front Viewing Gallery socket.
		const int vBack = (faceSide > 0) ? (v0 - 1) : (v0 + 3);
		const int dirFromBackToVault = (faceSide > 0) ? kDirS : kDirN;
		for (int du = 0; du < 3; ++du) {
			ConstrainUnpinnedNeighborEdge(bp, u0 + du, vBack, dirFromBackToVault, S_SOLID);
		}
		for (int dv = 0; dv < 3; ++dv) {
			ConstrainUnpinnedNeighborEdge(bp, u0 - 1, v0 + dv, kDirE, S_SOLID);
			ConstrainUnpinnedNeighborEdge(bp, u0 + 3, v0 + dv, kDirW, S_SOLID);
		}

		bp.vaults.push_back(vp);
	};

	if (!isL2) {
		if (bp.cloisterMirror == 0) {
			addVault(11, 1, +1); // North-East Vault (facing South)
			addVault(5, 15, -1); // South-West Vault (facing North)
			if (bp.desiredVaultCount >= 3U) {
				if (((attemptSeed >> 4U) & 1U) == 0U)
					addVault(15, 1, +1); // Far North-East Vault
				else
					addVault(1, 15, -1); // Far South-West Vault
			}
		} else {
			addVault(11, 15, -1); // South-East Vault (facing North)
			addVault(5, 1, +1);   // North-West Vault (facing South)
			if (bp.desiredVaultCount >= 3U) {
				if (((attemptSeed >> 4U) & 1U) == 0U)
					addVault(15, 15, -1); // Far South-East Vault
				else
					addVault(1, 1, +1); // Far North-West Vault
			}
		}
	} else {
		// L2 Inner Sanctum & Vault: symmetrical Twin Sanctum Vaults + optional 3rd Sanctum Flank Vault.
		addVault(10, 1, +1);  // North Sanctum Vault
		addVault(10, 15, -1); // South Sanctum Vault
		if (bp.desiredVaultCount >= 3U) {
			if (bp.cloisterMirror == 0)
				addVault(15, 1, +1); // Far North-East Reliquary Vault
			else
				addVault(15, 15, -1); // Far South-East Reliquary Vault
		}
	}
}

struct ChunkSolveResult {
	bool solved = false;
	std::array<std::array<WfcModuleId, kChunkH>, kChunkW> mod {};
	std::array<std::array<bool, kChunkH>, kChunkW> open {};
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

bool SolveCoarseWfc(const FloorBlueprint &bp, int targetOpenChunks, ChunkSolveResult &out)
{
	out = {};
	std::array<std::array<uint32_t, kChunkH>, kChunkW> domain = bp.initialDomain;

	int currentOpen = 0;
	int remainingFree = 0;
	std::vector<Point> ac3Queue;
	ac3Queue.reserve(static_cast<size_t>(kChunkW * kChunkH * 4));

	for (int y = 0; y < kChunkH; ++y) {
		for (int x = 0; x < kChunkW; ++x) {
			if (bp.isPinned[x][y]) {
				if (!bp.isLockedSolid[x][y])
					currentOpen++;
				// Seed AC-3 propagation from non-open pinned walls (vault exterior constraints already applied).
				if (bp.isLockedSolid[x][y] && !bp.isVaultChunk[x][y]) {
					ac3Queue.push_back({ x, y });
				}
			} else {
				remainingFree++;
			}
		}
	}

	if (!PropagateAc3(domain, bp.isPinned, ac3Queue))
		return false;

	// Pure-integer MRV loop (minimum popcount + integer-weighted selection via GenerateRnd()).
	while (true) {
		int bestPop = 999;
		Point bestCell { -1, -1 };
		int tieCount = 0;

		for (int y = 0; y < kChunkH; ++y) {
			for (int x = 0; x < kChunkW; ++x) {
				if (bp.isPinned[x][y])
					continue;
				const uint32_t mask = domain[x][y];
				const int pop = Popcount32(mask);
				if (pop == 0)
					return false;
				if (pop == 1)
					continue;
				if (pop < bestPop) {
					bestPop = pop;
					bestCell = { x, y };
					tieCount = 1;
				} else if (pop == bestPop) {
					tieCount++;
					if (GenerateRnd(tieCount) == 0) {
						bestCell = { x, y };
					}
				}
			}
		}

		if (bestCell.x < 0)
			break; // Every unpinned cell is collapsed to 1 candidate.

		const uint32_t mask = domain[bestCell.x][bestCell.y];
		const BlueprintZone zone = bp.zone[bestCell.x][bestCell.y];

		// Pure-integer macro-budget steering (preserves heavy masonry negative space & ~1.5x Cathedral playable area).
		const bool steerTowardSolid = (currentOpen >= targetOpenChunks + 4);
		const bool steerTowardOpen = (currentOpen + remainingFree <= targetOpenChunks + 14)
		    || (currentOpen < targetOpenChunks - 18 && remainingFree < 90);

		uint32_t totalWeight = 0U;
		std::array<uint32_t, M_COUNT> weights {};
		for (int m = 0; m < M_COUNT; ++m) {
			if ((mask & (1U << static_cast<uint32_t>(m))) == 0U)
				continue;
			uint32_t w = kZoneWeights[zone][m];
			if (w == 0U) {
				// Keep fallback compatibility alive with weight 1 only if no preferred option exists.
				w = 0U;
			} else if (m == M_SOLID_MASONRY) {
				if (steerTowardSolid)
					w *= 4U;
				else if (steerTowardOpen)
					w = std::max<uint32_t>(1U, w / 4U);
			} else if (steerTowardOpen) {
				w *= 3U;
			} else if (steerTowardSolid) {
				w = std::max<uint32_t>(1U, w / 3U);
			}
			weights[m] = w;
			totalWeight += w;
		}

		if (totalWeight == 0U) {
			// All remaining candidates had zero zone weight; assign uniform weight 1.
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

	// Extract collapsed grid.
	for (int y = 0; y < kChunkH; ++y) {
		for (int x = 0; x < kChunkW; ++x) {
			if (bp.isPinned[x][y]) {
				if (bp.isLockedSolid[x][y]) {
					out.mod[x][y] = M_SOLID_MASONRY;
					out.open[x][y] = false;
				} else {
					out.mod[x][y] = M_CROSS_GALLERY;
					out.open[x][y] = true;
				}
			} else {
				const uint32_t mask = domain[x][y];
				if (mask == 0U)
					return false;
				const uint32_t lsb = mask & (~mask + 1U);
				const int mIdx = Popcount32(lsb - 1U);
				out.mod[x][y] = static_cast<WfcModuleId>(mIdx);
				out.open[x][y] = kModules[mIdx].walkable;
			}
		}
	}

	out.solved = true;
	return true;
}

// Guaranteed-valid deterministic carved macro fallback (used ONLY if all 8 WFC retries fail).
void BuildDeterministicMacroFallback(const FloorBlueprint &bp, ChunkSolveResult &out)
{
	out = {};
	for (int y = 0; y < kChunkH; ++y) {
		for (int x = 0; x < kChunkW; ++x) {
			if (bp.isPinned[x][y] && !bp.isLockedSolid[x][y]) {
				out.mod[x][y] = M_CROSS_GALLERY;
				out.open[x][y] = true;
			} else {
				out.mod[x][y] = M_SOLID_MASONRY;
				out.open[x][y] = false;
			}
		}
	}

	// Carve symmetrical longitudinal gallery corridors in both wings (v=5 and v=13) + cross transepts
	// so every set piece connects cleanly with heavy carved masonry negative space.
	auto openIfFree = [&](int u, int v, WfcModuleId m) {
		if (u < 1 || u >= kChunkW - 1 || v < 1 || v >= kChunkH - 1)
			return;
		const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
		if (bp.isPinned[g.x][g.y])
			return;
		out.mod[g.x][g.y] = m;
		out.open[g.x][g.y] = true;
	};

	for (int u = 3; u <= 15; ++u) {
		openIfFree(u, 5, bp.axisHorizontal ? M_HALL_EW : M_HALL_NS);
		openIfFree(u, 13, bp.axisHorizontal ? M_HALL_EW : M_HALL_NS);
	}
	for (int v = 4; v <= 14; ++v) {
		openIfFree(6, v, bp.axisHorizontal ? M_HALL_NS : M_HALL_EW);
		openIfFree(9, v, bp.axisHorizontal ? M_HALL_NS : M_HALL_EW);
		openIfFree(12, v, bp.axisHorizontal ? M_HALL_NS : M_HALL_EW);
		openIfFree(15, v, bp.axisHorizontal ? M_HALL_NS : M_HALL_EW);
	}
	// Outer perimeter wing loops connecting far vaults cleanly.
	for (int u = 2; u <= 16; ++u) {
		openIfFree(u, 4, bp.axisHorizontal ? M_GRATE_GALLERY_S : M_GRATE_GALLERY_E);
		openIfFree(u, 14, bp.axisHorizontal ? M_GRATE_GALLERY_N : M_GRATE_GALLERY_W);
	}

	out.solved = true;
}

// Ensures all required set-piece sockets connect to Entrance via chunk-level BFS, prunes
// disconnected wing pockets back to solid masonry, and eliminates 2x2 chunk checkerboards
// so MakeDmt() never needs diagonal 1-tile corner pinches.
void StitchAndCleanChunks(const FloorBlueprint &bp, ChunkSolveResult &res, int targetOpenChunks)
{
	auto runChunkBfs = [&](std::array<std::array<bool, kChunkH>, kChunkW> &visited) {
		visited = {};
		std::queue<Point> q;
		if (!res.open[bp.entranceChunk.x][bp.entranceChunk.y])
			return;
		visited[bp.entranceChunk.x][bp.entranceChunk.y] = true;
		q.push(bp.entranceChunk);
		while (!q.empty()) {
			const Point p = q.front();
			q.pop();
			for (int d = 0; d < 4; ++d) {
				const int nx = p.x + kDirDx[d];
				const int ny = p.y + kDirDy[d];
				if (nx < 0 || nx >= kChunkW || ny < 0 || ny >= kChunkH)
					continue;
				if (visited[nx][ny] || !res.open[nx][ny])
					continue;
				visited[nx][ny] = true;
				q.push({ nx, ny });
			}
		}
	};

	// 1. Connect any unreached set-piece socket via shortest 0-1 BFS path avoiding locked solid chunks.
	std::array<std::array<bool, kChunkH>, kChunkW> visited {};
	runChunkBfs(visited);
	for (const Point &sock : bp.requiredSockets) {
		if (visited[sock.x][sock.y])
			continue;

		// BFS from sock through any non-locked-solid cell until hitting any visited cell.
		std::array<std::array<Point, kChunkH>, kChunkW> parent {};
		std::array<std::array<bool, kChunkH>, kChunkW> seen {};
		std::queue<Point> q;
		seen[sock.x][sock.y] = true;
		parent[sock.x][sock.y] = { -1, -1 };
		q.push(sock);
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
				seen[nx][ny] = true;
				parent[nx][ny] = p;
				if (visited[nx][ny]) {
					hit = { nx, ny };
					break;
				}
				q.push({ nx, ny });
			}
		}

		if (hit.x >= 0) {
			Point cur = parent[hit.x][hit.y];
			while (cur.x >= 0) {
				if (!bp.isPinned[cur.x][cur.y]) {
					res.open[cur.x][cur.y] = true;
					res.mod[cur.x][cur.y] = M_HALL_EW;
				}
				cur = parent[cur.x][cur.y];
			}
			runChunkBfs(visited);
		}
	}

	// 2. Prune any unreachable isolated WFC pockets back into heavy carved masonry negative space.
	for (int y = 0; y < kChunkH; ++y) {
		for (int x = 0; x < kChunkW; ++x) {
			if (!bp.isPinned[x][y] && res.open[x][y] && !visited[x][y]) {
				res.open[x][y] = false;
				res.mod[x][y] = M_SOLID_MASONRY;
			}
		}
	}

	// 3. Eliminate 2x2 chunk checkerboards (diagonal-only touches that would trigger MakeDmt diagonal corners).
	for (int pass = 0; pass < 6; ++pass) {
		bool changed = false;
		for (int y = 0; y < kChunkH - 1; ++y) {
			for (int x = 0; x < kChunkW - 1; ++x) {
				const bool a = res.open[x][y];
				const bool b = res.open[x + 1][y];
				const bool c = res.open[x][y + 1];
				const bool d = res.open[x + 1][y + 1];
				if ((a && d && !b && !c) || (!a && !d && b && c)) {
					// Prefer opening an unpinned non-locked-solid corner; otherwise try closing an unpinned open leaf.
					const std::array<Point, 2> solids = (a && d)
					    ? std::array<Point, 2> { { { x + 1, y }, { x, y + 1 } } }
					    : std::array<Point, 2> { { { x, y }, { x + 1, y + 1 } } };
					const std::array<Point, 2> opens = (a && d)
					    ? std::array<Point, 2> { { { x, y }, { x + 1, y + 1 } } }
					    : std::array<Point, 2> { { { x + 1, y }, { x, y + 1 } } };

					bool fixed = false;
					// Try closing an unpinned open chunk first if it keeps all sockets connected.
					for (const Point &op : opens) {
						if (bp.isPinned[op.x][op.y])
							continue;
						res.open[op.x][op.y] = false;
						std::array<std::array<bool, kChunkH>, kChunkW> testVis {};
						runChunkBfs(testVis);
						bool ok = true;
						for (const Point &sock : bp.requiredSockets) {
							if (!testVis[sock.x][sock.y]) {
								ok = false;
								break;
							}
						}
						if (ok) {
							res.mod[op.x][op.y] = M_SOLID_MASONRY;
							fixed = true;
							changed = true;
							break;
						}
						res.open[op.x][op.y] = true;
					}
					if (!fixed) {
						for (const Point &sp : solids) {
							if (bp.isPinned[sp.x][sp.y] || bp.isLockedSolid[sp.x][sp.y])
								continue;
							res.open[sp.x][sp.y] = true;
							res.mod[sp.x][sp.y] = M_CORNER_NE;
							fixed = true;
							changed = true;
							break;
						}
					}
				}
			}
		}
		if (!changed)
			break;
	}

	// 4. Gently rebalance open chunk count if pruning dropped below or pushed slightly above target window,
	// strictly preserving connectivity, zero checkerboards, and all pinned set pieces.
	auto countOpen = [&]() {
		int cnt = 0;
		for (int y = 0; y < kChunkH; ++y)
			for (int x = 0; x < kChunkW; ++x)
				if (res.open[x][y])
					cnt++;
		return cnt;
	};

	auto createsCheckerboard = [&](int cx, int cy, bool newVal) {
		for (int oy = std::max(0, cy - 1); oy <= std::min(kChunkH - 2, cy); ++oy) {
			for (int ox = std::max(0, cx - 1); ox <= std::min(kChunkW - 2, cx); ++ox) {
				const bool a = (ox == cx && oy == cy) ? newVal : res.open[ox][oy];
				const bool b = (ox + 1 == cx && oy == cy) ? newVal : res.open[ox + 1][oy];
				const bool c = (ox == cx && oy + 1 == cy) ? newVal : res.open[ox][oy + 1];
				const bool d = (ox + 1 == cx && oy + 1 == cy) ? newVal : res.open[ox + 1][oy + 1];
				if ((a && d && !b && !c) || (!a && !d && b && c))
					return true;
			}
		}
		return false;
	};

	auto touchesVaultSealedSide = [&](int cx, int cy) {
		for (int d = 0; d < 4; ++d) {
			const int nx = cx + kDirDx[d];
			const int ny = cy + kDirDy[d];
			if (nx >= 0 && nx < kChunkW && ny >= 0 && ny < kChunkH && bp.isVaultChunk[nx][ny])
				return true;
		}
		return false;
	};

	int openCnt = countOpen();
	if (openCnt > targetOpenChunks + 10) {
		// Trim unpinned leaf/edge WFC chunks back to solid carved masonry.
		for (int pass = 0; pass < 3 && openCnt > targetOpenChunks + 6; ++pass) {
			for (int y = 0; y < kChunkH && openCnt > targetOpenChunks + 6; ++y) {
				for (int x = 0; x < kChunkW && openCnt > targetOpenChunks + 6; ++x) {
					if (bp.isPinned[x][y] || !res.open[x][y])
						continue;
					if (createsCheckerboard(x, y, false))
						continue;
					res.open[x][y] = false;
					std::array<std::array<bool, kChunkH>, kChunkW> testVis {};
					runChunkBfs(testVis);
					bool ok = true;
					for (int ty = 0; ty < kChunkH && ok; ++ty) {
						for (int tx = 0; tx < kChunkW; ++tx) {
							if (res.open[tx][ty] && !testVis[tx][ty]) {
								ok = false;
								break;
							}
						}
					}
					if (ok) {
						res.mod[x][y] = M_SOLID_MASONRY;
						openCnt--;
					} else {
						res.open[x][y] = true;
					}
				}
			}
		}
	} else if (openCnt < targetOpenChunks - 8) {
		// Expand clean gallery annexes from existing open wing chunks without touching vault sealed sides.
		for (int pass = 0; pass < 3 && openCnt < targetOpenChunks - 4; ++pass) {
			for (int y = 1; y < kChunkH - 1 && openCnt < targetOpenChunks - 4; ++y) {
				for (int x = 1; x < kChunkW - 1 && openCnt < targetOpenChunks - 4; ++x) {
					if (bp.isPinned[x][y] || res.open[x][y] || bp.isLockedSolid[x][y])
						continue;
					if (touchesVaultSealedSide(x, y))
						continue;
					if (createsCheckerboard(x, y, true))
						continue;
					int openNeighbors = 0;
					for (int d = 0; d < 4; ++d) {
						const int nx = x + kDirDx[d];
						const int ny = y + kDirDy[d];
						if (res.open[nx][ny])
							openNeighbors++;
					}
					if (openNeighbors == 1 || openNeighbors == 2) {
						res.open[x][y] = true;
						res.mod[x][y] = (openNeighbors == 1) ? M_ALCOVE_N : M_HALL_EW;
						openCnt++;
					}
				}
			}
		}
	}

	// Final prune check to guarantee 100% single connected component.
	runChunkBfs(visited);
	for (int y = 0; y < kChunkH; ++y) {
		for (int x = 0; x < kChunkW; ++x) {
			if (!bp.isPinned[x][y] && res.open[x][y] && !visited[x][y]) {
				res.open[x][y] = false;
				res.mod[x][y] = M_SOLID_MASONRY;
			}
		}
	}
}

bool TryPlaceSymmetricPillarPair(Point p1, Point p2)
{
	auto isClear3x3Floor = [](Point p) {
		if (p.x < 2 || p.x >= DMAXX - 2 || p.y < 2 || p.y >= DMAXY - 2)
			return false;
		if (Protected.test(p.x, p.y) || gPatrolLoopMega.test(p.x, p.y))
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
	// Reset transient tracking bitsets for this attempt.
	DungeonMask.reset();
	Protected.reset();
	gClutterForbiddenMega.reset();
	gPatrolLoopMega.reset();
	gLockedPlayableMega.reset();
	gVaultInteriorMega.reset();
	gVaultShellMega.reset();

	// -------------------------------------------------------------------------
	// 1. Stamp coarse 2x2 chunks into DungeonMask (1..38 inside 40x40; border 0/39 solid).
	// -------------------------------------------------------------------------
	for (int cy = 0; cy < kChunkH; ++cy) {
		for (int cx = 0; cx < kChunkW; ++cx) {
			if (bp.isVaultChunk[cx][cy])
				continue; // Stamped explicitly with airtight walls below.
			if (!solved.open[cx][cy])
				continue;
			const int mx0 = 1 + cx * 2;
			const int my0 = 1 + cy * 2;
			for (int dy = 0; dy < 2; ++dy) {
				for (int dx = 0; dx < 2; ++dx) {
					DungeonMask.set(mx0 + dx, my0 + dy);
					if (bp.isLockedPlayable[cx][cy]) {
						gLockedPlayableMega.set(mx0 + dx, my0 + dy);
					}
				}
			}
		}
	}

	// Carve 1-mega-tile iron-grate partition seams inside Entrance Flanking Viewing Bays
	// (keeping 3-mega-tile-wide viewing gallery on the outer side & full Vestibule on the inner side).
	for (const GrateBayPlan &gb : bp.grateBays) {
		const int mvWall = (gb.sideSign < 0)
		    ? (1 + gb.vWallChunk * 2 + 1) // bottom mega-row of v=6 (mv=14)
		    : (1 + gb.vWallChunk * 2);    // top mega-row of v=12 (mv=25)
		const int muStart = 1 + gb.u0 * 2;
		const int muEnd = 1 + gb.u1 * 2 + 1;
		for (int mu = muStart; mu <= muEnd; ++mu) {
			const Point p = SpineMegaToGrid(mu, mvWall, bp.axisHorizontal);
			DungeonMask.reset(p.x, p.y);
			gLockedPlayableMega.reset(p.x, p.y);
		}
	}

	// Stamp Pressurized Vaults into DungeonMask (airtight 6x6 mega-tile block: 4x3 interior + partition + viewing front).
	for (VaultPlan &vp : bp.vaults) {
		const int mu0 = 1 + vp.u0 * 2;
		const int mv0 = 1 + vp.v0 * 2;
		const int lvIntMin = (vp.faceSide > 0) ? 1 : 2;
		const int lvIntMax = (vp.faceSide > 0) ? 3 : 4;
		const int lvPart = (vp.faceSide > 0) ? 4 : 1;
		const int lvFront = (vp.faceSide > 0) ? 5 : 0;

		for (int lu = 0; lu < 6; ++lu) {
			for (int lv = 0; lv < 6; ++lv) {
				const Point p = SpineMegaToGrid(mu0 + lu, mv0 + lv, bp.axisHorizontal);
				gClutterForbiddenMega.set(p.x, p.y);
				if (lu >= 1 && lu <= 4 && lv >= lvIntMin && lv <= lvIntMax) {
					DungeonMask.set(p.x, p.y);
					gLockedPlayableMega.set(p.x, p.y);
					gVaultInteriorMega.set(p.x, p.y);
				} else if (lu >= 1 && lu <= 4 && lv == lvFront) {
					DungeonMask.set(p.x, p.y);
					gLockedPlayableMega.set(p.x, p.y);
				} else {
					DungeonMask.reset(p.x, p.y);
					gVaultShellMega.set(p.x, p.y);
				}
			}
		}

		const Point pIntA = SpineMegaToGrid(mu0 + 1, mv0 + lvIntMin, bp.axisHorizontal);
		const Point pIntB = SpineMegaToGrid(mu0 + 4, mv0 + lvIntMax, bp.axisHorizontal);
		vp.interiorMegaMin = { std::min(pIntA.x, pIntB.x), std::min(pIntA.y, pIntB.y) };
		vp.interiorMegaMax = { std::max(pIntA.x, pIntB.x), std::max(pIntA.y, pIntB.y) };
		vp.grateMega1 = SpineMegaToGrid(mu0 + 1, mv0 + lvPart, bp.axisHorizontal);
		vp.doorMega = SpineMegaToGrid(mu0 + 3, mv0 + lvPart, bp.axisHorizontal);
		vp.grateMega2 = SpineMegaToGrid(mu0 + 4, mv0 + lvPart, bp.axisHorizontal);
		vp.viewOutsideMega = SpineMegaToGrid(mu0 + 3, mv0 + lvFront, bp.axisHorizontal);
	}

	// Mark Patrol Cloister ring mega-tiles (for doorless + clutter-free enforcement).
	for (CloisterPlan &cp : bp.cloisters) {
		const int mu0 = 1 + cp.u0 * 2;
		const int mv0 = 1 + cp.v0 * 2;
		const int mu1 = mu0 + cp.w * 2 - 1;
		const int mv1 = mv0 + cp.h * 2 - 1;
		const Point pA = SpineMegaToGrid(mu0, mv0, bp.axisHorizontal);
		const Point pB = SpineMegaToGrid(mu1, mv1, bp.axisHorizontal);
		cp.megaMin = { std::min(pA.x, pB.x), std::min(pA.y, pB.y) };
		cp.megaMax = { std::max(pA.x, pB.x), std::max(pA.y, pB.y) };
		for (int mx = cp.megaMin.x; mx <= cp.megaMax.x; ++mx) {
			for (int my = cp.megaMin.y; my <= cp.megaMax.y; ++my) {
				if (DungeonMask.test(mx, my)) {
					gPatrolLoopMega.set(mx, my);
					gClutterForbiddenMega.set(mx, my);
				}
			}
		}
	}

	// Mark Entrance Vestibule & L2 Inner Sanctum as clutter-forbidden.
	for (int u = 1; u <= 3; ++u) {
		for (int v = 7; v <= 11; ++v) {
			const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
			const int mx0 = 1 + g.x * 2;
			const int my0 = 1 + g.y * 2;
			for (int dy = 0; dy < 2; ++dy)
				for (int dx = 0; dx < 2; ++dx)
					gClutterForbiddenMega.set(mx0 + dx, my0 + dy);
		}
	}
	if (bp.isL2) {
		for (int u = 14; u <= 17; ++u) {
			for (int v = 7; v <= 11; ++v) {
				const Point g = SpineChunkToGrid(u, v, bp.axisHorizontal);
				const int mx0 = 1 + g.x * 2;
				const int my0 = 1 + g.y * 2;
				for (int dy = 0; dy < 2; ++dy)
					for (int dx = 0; dx < 2; ++dx)
						gClutterForbiddenMega.set(mx0 + dx, my0 + dy);
			}
		}
	}

	// -------------------------------------------------------------------------
	// 2. Run standard Cathedral MakeDmt() + FixTilesPatterns() via drlg_l1.cpp bridge.
	// -------------------------------------------------------------------------
	ReliquaryBuildBaseWallsFromMask();

	// -------------------------------------------------------------------------
	// 3. Stamp Vault airtight partitions (2 iron grates + 1 stone jamb + 1 closed door),
	//    Entrance Flanking iron-grate screens, WFC Grate-Gallery sightlines,
	//    symmetrical Colonnade Pillars, and Stairs / Return Portal.
	// -------------------------------------------------------------------------
	// Protect all Vault exterior shell tiles so gallery grates & substitutions never breach them.
	for (int my = 0; my < DMAXY; ++my) {
		for (int mx = 0; mx < DMAXX; ++mx) {
			if (gVaultShellMega.test(mx, my)) {
				Protected.set(mx, my);
			}
		}
	}

	const uint8_t vaultGrateTile = bp.axisHorizontal ? kTileHFence : kTileVFence;
	const uint8_t vaultWallTile = bp.axisHorizontal ? kTileHWall : kTileVWall;
	const uint8_t vaultDoorTile = bp.axisHorizontal ? kTileHDoor : kTileVDoor;
	const uint8_t vaultCornerFenceTile = bp.axisHorizontal ? kTileHFenceVWall : kTileHWallVFence;

	for (const VaultPlan &vp : bp.vaults) {
		const int mu0 = 1 + vp.u0 * 2;
		const int mv0 = 1 + vp.v0 * 2;
		const int lvPart = (vp.faceSide > 0) ? 4 : 1;

		const Point pCorner = SpineMegaToGrid(mu0, mv0 + lvPart, bp.axisHorizontal);
		const Point pGrate1 = SpineMegaToGrid(mu0 + 1, mv0 + lvPart, bp.axisHorizontal);
		const Point pJamb = SpineMegaToGrid(mu0 + 2, mv0 + lvPart, bp.axisHorizontal);
		const Point pDoor = SpineMegaToGrid(mu0 + 3, mv0 + lvPart, bp.axisHorizontal);
		const Point pGrate2 = SpineMegaToGrid(mu0 + 4, mv0 + lvPart, bp.axisHorizontal);

		if (dungeon[pCorner.x][pCorner.y] == kTileDWall) {
			dungeon[pCorner.x][pCorner.y] = vaultCornerFenceTile;
		}
		dungeon[pGrate1.x][pGrate1.y] = vaultGrateTile;
		dungeon[pJamb.x][pJamb.y] = vaultWallTile;
		dungeon[pDoor.x][pDoor.y] = vaultDoorTile;
		dungeon[pGrate2.x][pGrate2.y] = vaultGrateTile;

		Protected.set(pCorner.x, pCorner.y);
		Protected.set(pGrate1.x, pGrate1.y);
		Protected.set(pJamb.x, pJamb.y);
		Protected.set(pDoor.x, pDoor.y);
		Protected.set(pGrate2.x, pGrate2.y);
	}

	// Stamp Entrance Vestibule flanking iron-grate viewing screens (floor on BOTH sides!).
	for (const GrateBayPlan &gb : bp.grateBays) {
		const int mvWall = (gb.sideSign < 0)
		    ? (1 + gb.vWallChunk * 2 + 1)
		    : (1 + gb.vWallChunk * 2);
		const int muStart = 1 + gb.u0 * 2;
		const int muEnd = 1 + gb.u1 * 2 + 1;
		for (int mu = muStart; mu <= muEnd; ++mu) {
			const Point p = SpineMegaToGrid(mu, mvWall, bp.axisHorizontal);
			const Point sideA = SpineMegaToGrid(mu, mvWall - 1, bp.axisHorizontal);
			const Point sideB = SpineMegaToGrid(mu, mvWall + 1, bp.axisHorizontal);
			if (dungeon[sideA.x][sideA.y] == kTileFloor && dungeon[sideB.x][sideB.y] == kTileFloor) {
				if (mu == muStart && dungeon[p.x][p.y] == kTileDWall) {
					dungeon[p.x][p.y] = vaultCornerFenceTile;
				} else if (mu > muStart && mu < muEnd) {
					dungeon[p.x][p.y] = vaultGrateTile;
				} else {
					dungeon[p.x][p.y] = vaultWallTile;
				}
				Protected.set(p.x, p.y);
			}
		}
	}

	// Stamp additional WFC Grate-Lined Gallery windows wherever a 1-mega-tile interior wall
	// separates two non-vault walkable halls adjacent to a M_GRATE_GALLERY_* chunk.
	int extraGrateSpans = 0;
	for (int my = 2; my < DMAXY - 2 && extraGrateSpans < 5; ++my) {
		for (int mx = 2; mx < DMAXX - 2 && extraGrateSpans < 5; ++mx) {
			if (Protected.test(mx, my))
				continue;
			// Horizontal interior wall segment with Floor north & south.
			if (dungeon[mx][my] == kTileHWall && dungeon[mx][my - 1] == kTileFloor && dungeon[mx][my + 1] == kTileFloor
			    && !gVaultInteriorMega.test(mx, my - 1) && !gVaultInteriorMega.test(mx, my + 1)) {
				int len = 0;
				while (mx + len < DMAXX - 2 && !Protected.test(mx + len, my)
				    && dungeon[mx + len][my] == kTileHWall
				    && dungeon[mx + len][my - 1] == kTileFloor
				    && dungeon[mx + len][my + 1] == kTileFloor
				    && !gVaultInteriorMega.test(mx + len, my - 1)
				    && !gVaultInteriorMega.test(mx + len, my + 1)) {
					len++;
				}
				if (len >= 2 && dungeon[mx - 1][my] != kTileFloor && dungeon[mx + len][my] != kTileFloor) {
					const int cx = (mx - 1) / 2;
					const int cy = (my - 1) / 2;
					const bool nearGrateMod = (cx >= 0 && cx < kChunkW && cy >= 0 && cy < kChunkH
					    && (kModules[solved.mod[cx][cy]].isGrateGallery
					        || (cy > 0 && kModules[solved.mod[cx][cy - 1]].isGrateGallery)
					        || (cy + 1 < kChunkH && kModules[solved.mod[cx][cy + 1]].isGrateGallery)));
					if (nearGrateMod || extraGrateSpans < 2) {
						const int stampLen = std::min(len, 3);
						for (int k = 0; k < stampLen; ++k) {
							dungeon[mx + k][my] = kTileHFence;
							Protected.set(mx + k, my);
						}
						if (dungeon[mx - 1][my] == kTileDWall && !Protected.test(mx - 1, my)) {
							dungeon[mx - 1][my] = kTileHFenceVWall;
							Protected.set(mx - 1, my);
						}
						extraGrateSpans++;
						mx += len;
					}
				}
			}
			// Vertical interior wall segment with Floor west & east.
			if (dungeon[mx][my] == kTileVWall && dungeon[mx - 1][my] == kTileFloor && dungeon[mx + 1][my] == kTileFloor
			    && !gVaultInteriorMega.test(mx - 1, my) && !gVaultInteriorMega.test(mx + 1, my)) {
				int len = 0;
				while (my + len < DMAXY - 2 && !Protected.test(mx, my + len)
				    && dungeon[mx][my + len] == kTileVWall
				    && dungeon[mx - 1][my + len] == kTileFloor
				    && dungeon[mx + 1][my + len] == kTileFloor
				    && !gVaultInteriorMega.test(mx - 1, my + len)
				    && !gVaultInteriorMega.test(mx + 1, my + len)) {
					len++;
				}
				if (len >= 2 && dungeon[mx][my - 1] != kTileFloor && dungeon[mx][my + len] != kTileFloor) {
					const int cx = (mx - 1) / 2;
					const int cy = (my - 1) / 2;
					const bool nearGrateMod = (cx >= 0 && cx < kChunkW && cy >= 0 && cy < kChunkH
					    && (kModules[solved.mod[cx][cy]].isGrateGallery
					        || (cx > 0 && kModules[solved.mod[cx - 1][cy]].isGrateGallery)
					        || (cx + 1 < kChunkW && kModules[solved.mod[cx + 1][cy]].isGrateGallery)));
					if (nearGrateMod || extraGrateSpans < 2) {
						const int stampLen = std::min(len, 3);
						for (int k = 0; k < stampLen; ++k) {
							dungeon[mx][my + k] = kTileVFence;
							Protected.set(mx, my + k);
						}
						if (dungeon[mx][my - 1] == kTileDWall && !Protected.test(mx, my - 1)) {
							dungeon[mx][my - 1] = kTileHWallVFence;
							Protected.set(mx, my - 1);
						}
						extraGrateSpans++;
					}
				}
			}
		}
	}

	// -------------------------------------------------------------------------
	// 4. Stamp Stairs / Golden Return Portal BEFORE Pillars so stairs are always clear.
	// -------------------------------------------------------------------------
	Point entranceWorldRef { -1, -1 };
	Point exitWorldRef { -1, -1 };
	Point stairsDownTriggerWorld { -1, -1 };
	Point stairsUpTriggerWorld { -1, -1 };

	if (!bp.isL2) {
		// L1: Guarded Stairwell STAIRSDOWN + Entrance Golden Return Portal.
		if (!kReliquaryStairsDown.matches(bp.l1StairsDownMega))
			return false;
		kReliquaryStairsDown.place(bp.l1StairsDownMega);
		for (int dy = 0; dy < 3; ++dy) {
			for (int dx = 0; dx < 4; ++dx) {
				Protected.set(bp.l1StairsDownMega.x + dx, bp.l1StairsDownMega.y + dy);
			}
		}

		if (dungeon[bp.entranceMega.x][bp.entranceMega.y] != kTileFloor)
			return false;
		Protected.set(bp.entranceMega.x, bp.entranceMega.y);
		ReliquaryReturnPortalPos = bp.entranceMega.megaToWorld();
		stairsDownTriggerWorld = bp.l1StairsDownMega.megaToWorld() + Displacement { 3, 3 };
		entranceWorldRef = ReliquaryReturnPortalPos;
		exitWorldRef = stairsDownTriggerWorld;

		if (entry == ENTRY_PREV) {
			ViewPosition = stairsDownTriggerWorld;
		} else {
			ViewPosition = ReliquaryReturnPortalPos + Displacement { 1, 1 };
		}
	} else {
		// L2: L5STAIRSUP on Entrance Vestibule north wall (ZERO stairs down to unused level 19!).
		ReliquaryReturnPortalPos = { -1, -1 };
		if (!L5STAIRSUP.matches(bp.l2StairsUpMega))
			return false;
		L5STAIRSUP.place(bp.l2StairsUpMega);
		for (int dy = 0; dy < 4; ++dy) {
			for (int dx = 0; dx < 4; ++dx) {
				Protected.set(bp.l2StairsUpMega.x + dx, bp.l2StairsUpMega.y + dy);
			}
		}
		ViewPosition = bp.l2StairsUpMega.megaToWorld() + Displacement { 3, 4 };
		stairsUpTriggerWorld = bp.l2StairsUpMega.megaToWorld() + Displacement { 2, 2 };
		entranceWorldRef = ViewPosition;

		// Record Inner Sanctum Boss Chamber anchor (Arch-Warden Kellas).
		const Point sMin = SpineMegaToGrid(29, 15, bp.axisHorizontal);
		const Point sMax = SpineMegaToGrid(36, 24, bp.axisHorizontal);
		const Point sBoundsMinMega { std::min(sMin.x, sMax.x), std::min(sMin.y, sMax.y) };
		const Point sBoundsMaxMega { std::max(sMin.x, sMax.x), std::max(sMin.y, sMax.y) };
		gReliquarySanctumAnchor.valid = true;
		gReliquarySanctumAnchor.bossSpawnTile = bp.climaxMega.megaToWorld() + Displacement { 1, 1 };
		gReliquarySanctumAnchor.boundsMin = sBoundsMinMega.megaToWorld();
		gReliquarySanctumAnchor.boundsMax = sBoundsMaxMega.megaToWorld() + Displacement { 1, 1 };
		exitWorldRef = gReliquarySanctumAnchor.bossSpawnTile;
	}

	// Verify entrance-to-climax separation >= 36 world tiles.
	if (ChebyshevDist(entranceWorldRef, exitWorldRef) < 36)
		return false;

	// -------------------------------------------------------------------------
	// 5. Place Rhythmic Symmetrical Colonnade Pillars (ALL-OR-NOTHING PAIRS, zero orphaned 1x1 pillars!).
	// -------------------------------------------------------------------------
	// Entrance Vestibule framing colonnade pairs.
	TryPlaceSymmetricPillarPair(
	    SpineMegaToGrid(4, 17, bp.axisHorizontal),
	    SpineMegaToGrid(4, 22, bp.axisHorizontal));
	TryPlaceSymmetricPillarPair(
	    SpineMegaToGrid(7, 17, bp.axisHorizontal),
	    SpineMegaToGrid(7, 22, bp.axisHorizontal));

	if (!bp.isL2) {
		// L1: Symmetrical Nave transept colonnade pairs + Guarded Stairwell framing pairs.
		TryPlaceSymmetricPillarPair(
		    SpineMegaToGrid(13, 18, bp.axisHorizontal),
		    SpineMegaToGrid(13, 21, bp.axisHorizontal));
		TryPlaceSymmetricPillarPair(
		    SpineMegaToGrid(19, 18, bp.axisHorizontal),
		    SpineMegaToGrid(19, 21, bp.axisHorizontal));
		TryPlaceSymmetricPillarPair(
		    SpineMegaToGrid(25, 18, bp.axisHorizontal),
		    SpineMegaToGrid(25, 21, bp.axisHorizontal));
		TryPlaceSymmetricPillarPair(
		    SpineMegaToGrid(31, 17, bp.axisHorizontal),
		    SpineMegaToGrid(31, 22, bp.axisHorizontal));
		TryPlaceSymmetricPillarPair(
		    SpineMegaToGrid(35, 17, bp.axisHorizontal),
		    SpineMegaToGrid(35, 22, bp.axisHorizontal));
	} else {
		// L2: Grand Approach colonnade rhythm + 4 symmetrical Inner Sanctum arena framing pillars.
		TryPlaceSymmetricPillarPair(
		    SpineMegaToGrid(23, 18, bp.axisHorizontal),
		    SpineMegaToGrid(23, 21, bp.axisHorizontal));
		TryPlaceSymmetricPillarPair(
		    SpineMegaToGrid(26, 18, bp.axisHorizontal),
		    SpineMegaToGrid(26, 21, bp.axisHorizontal));
		TryPlaceSymmetricPillarPair(
		    SpineMegaToGrid(30, 17, bp.axisHorizontal),
		    SpineMegaToGrid(30, 22, bp.axisHorizontal));
		TryPlaceSymmetricPillarPair(
		    SpineMegaToGrid(35, 17, bp.axisHorizontal),
		    SpineMegaToGrid(35, 22, bp.axisHorizontal));
	}

	// -------------------------------------------------------------------------
	// 6. Apply Cathedral Polish (FloodTransparency, FixDirt, FixCorner, Substitution, Shadows, FillFloor).
	// -------------------------------------------------------------------------
	ReliquaryApplyCathedralPolish();

	// -------------------------------------------------------------------------
	// 7. Build Patrol Routes from locked Cloister Rings & validate cheb >= 8 exclusion + doorless floor.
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

	for (CloisterPlan &cp : bp.cloisters) {
		if (gReliquaryPatrolRouteCount >= kMaxPatrolRoutes)
			break;

		// 4 corner waypoints on the unobstructed inner lane of the 4-world-tile-wide cloister ring
		// (strictly separated from outer wall FixTilesPatterns corner bevels).
		const Point innerMinMega = cp.megaMin + Displacement { 1, 1 };
		const Point innerMaxMega = cp.megaMax - Displacement { 1, 1 };
		const Point wMin = innerMinMega.megaToWorld();
		const Point wMax = innerMaxMega.megaToWorld() + Displacement { 1, 1 };
		const std::array<Point, 4> corners = { {
		    { wMin.x, wMin.y },
		    { wMax.x, wMin.y },
		    { wMax.x, wMax.y },
		    { wMin.x, wMax.y },
		} };

		// Verify every tile along all 4 ring segments is walkable, doorless, and >= 8 Cheb from stairs/portals.
		bool routeValid = true;
		for (size_t seg = 0; seg < 4 && routeValid; ++seg) {
			const Point a = corners[seg];
			const Point b = corners[(seg + 1) % 4];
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
		for (size_t i = 0; i < 4; ++i) {
			route.waypoints[i] = corners[i];
		}
		route.waypointCount = 4;
		cp.route = route;
		gReliquaryPatrolRoutes[gReliquaryPatrolRouteCount++] = route;
	}

	if (gReliquaryPatrolRouteCount == 0)
		return false;

	// -------------------------------------------------------------------------
	// 8. Populate gReliquaryVaults[] metadata.
	// -------------------------------------------------------------------------
	gReliquaryVaults = {};
	gReliquaryVaultCount = 0;
	for (const VaultPlan &vp : bp.vaults) {
		if (gReliquaryVaultCount >= kMaxReliquaryVaults)
			break;
		if (!IsCathedralDoorMegaTile(dungeon[vp.doorMega.x][vp.doorMega.y]))
			return false;
		const bool hasGrate = IsCathedralGrateMegaTile(dungeon[vp.grateMega1.x][vp.grateMega1.y])
		    || IsCathedralGrateMegaTile(dungeon[vp.grateMega2.x][vp.grateMega2.y]);
		if (!hasGrate)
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
		va.hasGrate = hasGrate;
	}

	if (gReliquaryVaultCount < 2 || gReliquaryVaultCount > 3)
		return false;

	// -------------------------------------------------------------------------
	// 9. Mandatory Stage 3 Two-Pass Mega-Tile BFS Verification:
	//    Pass A (closed doors blocked): reaches Entrance -> Climax/Sanctum, ALL Patrol waypoints,
	//    ALL Vault viewing galleries, and reaches ZERO Vault interior tiles (proves airtight vaults!).
	//    Pass B (doors traversable): reaches 100% of Vault interiors too!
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
				if (vis[nx][ny])
					continue;
				if (!isMegaTraversable(dungeon[nx][ny], allowDoors))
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

	// Climax / Sanctum reachable without opening vault doors.
	const Point climaxCheckMega = bp.isL2
	    ? Point { (gReliquarySanctumAnchor.bossSpawnTile.x - 16) / 2, (gReliquarySanctumAnchor.bossSpawnTile.y - 16) / 2 }
	    : bp.l1StairsDownMega;
	if (!visNoDoors[climaxCheckMega.x][climaxCheckMega.y])
		return false;

	// All Patrol Loop waypoints reachable without opening vault doors.
	for (size_t r = 0; r < gReliquaryPatrolRouteCount; ++r) {
		for (size_t w = 0; w < gReliquaryPatrolRoutes[r].waypointCount; ++w) {
			const Point wp = gReliquaryPatrolRoutes[r].waypoints[w];
			const int mx = (wp.x - 16) / 2;
			const int my = (wp.y - 16) / 2;
			if (!visNoDoors[mx][my])
				return false;
		}
	}

	// All Vault viewing corridors reachable without doors; Vault interiors UNREACHABLE without doors
	// (airtight perimeter proof) and REACHABLE through the single closed door!
	for (const VaultPlan &vp : bp.vaults) {
		if (!visNoDoors[vp.viewOutsideMega.x][vp.viewOutsideMega.y])
			return false;
		for (int my = vp.interiorMegaMin.y; my <= vp.interiorMegaMax.y; ++my) {
			for (int mx = vp.interiorMegaMin.x; mx <= vp.interiorMegaMax.x; ++mx) {
				if (visNoDoors[mx][my])
					return false; // Vault perimeter breach!
				if (!visWithDoors[mx][my])
					return false; // Vault door disconnected!
			}
		}
	}

	// Verify 100% of walkable floor mega-tiles are reachable in visWithDoors (zero orphan islands).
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
	// 10. Anti-Cathedral Micro-Noise Validator & Metrics Calculation.
	// -------------------------------------------------------------------------
	size_t playableMega = 0;
	size_t lockedPlayableMega = 0;
	size_t solidMasonryMega = 0;
	size_t grateMega = 0;
	size_t microNoise = 0;

	std::vector<Point> doorPositions;
	std::vector<Point> pillarPositions;

	for (int my = 0; my < DMAXY; ++my) {
		for (int mx = 0; mx < DMAXX; ++mx) {
			const uint8_t t = dungeon[mx][my];
			if (IsCathedralWalkableMegaTile(t)) {
				playableMega++;
				if (gLockedPlayableMega.test(mx, my))
					lockedPlayableMega++;

				// Check for 1-tile zig-zag dead-end stubs or 1-tile-wide corridor pinches in the
				// architectural room geometry (DungeonMask): every room/corridor is >= 2 mega-tiles wide.
				if (mx > 0 && mx < DMAXX - 1 && my > 0 && my < DMAXY - 1 && DungeonMask.test(mx, my)) {
					int solidCard = 0;
					for (int d = 0; d < 4; ++d) {
						if (!DungeonMask.test(mx + kDirDx[d], my + kDirDy[d])) {
							solidCard++;
						}
					}
					if (solidCard >= 3) {
						microNoise++;
					}
					// Also detect 1-tile-wide corridor zig-zags (blocked on both opposite sides).
					const bool blockedNS = !DungeonMask.test(mx, my - 1) && !DungeonMask.test(mx, my + 1);
					const bool blockedEW = !DungeonMask.test(mx - 1, my) && !DungeonMask.test(mx + 1, my);
					if (blockedNS || blockedEW) {
						microNoise++;
					}
				}
			} else if (IsCathedralGrateMegaTile(t)) {
				grateMega++;
			} else if (IsCathedralDoorMegaTile(t)) {
				doorPositions.push_back({ mx, my });
			} else if (IsCathedralSolidMasonryMegaTile(t)) {
				solidMasonryMega++;
			}
			if (t == kTilePillar) {
				pillarPositions.push_back({ mx, my });
			}
		}
	}

	// Back-to-back door check (Manhattan distance <= 2) and patrol-cloister adjacency check.
	for (size_t i = 0; i < doorPositions.size(); ++i) {
		const Point dp = doorPositions[i];
		for (size_t j = i + 1; j < doorPositions.size(); ++j) {
			const int manh = std::abs(dp.x - doorPositions[j].x) + std::abs(dp.y - doorPositions[j].y);
			if (manh <= 2)
				microNoise++;
		}
		for (int dy = -1; dy <= 1; ++dy) {
			for (int dx = -1; dx <= 1; ++dx) {
				const int nx = dp.x + dx;
				const int ny = dp.y + dy;
				if (nx >= 0 && nx < DMAXX && ny >= 0 && ny < DMAXY && gPatrolLoopMega.test(nx, ny)) {
					microNoise++;
				}
			}
		}
	}

	// Orphaned 1x1 pillar check: every Pillar MUST have a symmetric partner Pillar on the same row or column at distance 2..6.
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

	if (microNoise > 0 || grateMega == 0)
		return false;

	// Enforce carved-masonry negative space and ~1.5x Cathedral playable area (~900-960 mega-tiles)
	// with locked set-piece share within [0.32, 0.50] when not in fallback.
	if (!usedFallback) {
		if (solidMasonryMega < 560U)
			return false;
		if (playableMega < 860U || playableMega > 1040U)
			return false;
		// Integer ratio check: lockedPlayableMega / playableMega in [0.32, 0.50].
		if (lockedPlayableMega * 100U < playableMega * 32U || lockedPlayableMega * 100U > playableMega * 50U)
			return false;
	}

	// Compute deterministic 64-bit FNV-1a layout digest over all generated geometry & sidecars.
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

	for (int y = 0; y < DMAXY; ++y) {
		for (int x = 0; x < DMAXX; ++x) {
			hashByte(dungeon[x][y]);
		}
	}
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
		hashInt(gReliquaryVaults[i].boundsMin.x);
		hashInt(gReliquaryVaults[i].boundsMin.y);
		hashInt(gReliquaryVaults[i].boundsMax.x);
		hashInt(gReliquaryVaults[i].boundsMax.y);
		hashByte(gReliquaryVaults[i].hasGrate ? 1U : 0U);
	}
	hashByte(gReliquarySanctumAnchor.valid ? 1U : 0U);
	hashInt(gReliquarySanctumAnchor.bossSpawnTile.x);
	hashInt(gReliquarySanctumAnchor.bossSpawnTile.y);
	hashInt(gReliquarySanctumAnchor.boundsMin.x);
	hashInt(gReliquarySanctumAnchor.boundsMin.y);
	hashInt(gReliquarySanctumAnchor.boundsMax.x);
	hashInt(gReliquarySanctumAnchor.boundsMax.y);
	hashInt(static_cast<int>(gReliquaryPatrolRouteCount));
	for (size_t r = 0; r < gReliquaryPatrolRouteCount; ++r) {
		hashInt(static_cast<int>(gReliquaryPatrolRoutes[r].waypointCount));
		for (size_t w = 0; w < gReliquaryPatrolRoutes[r].waypointCount; ++w) {
			hashInt(gReliquaryPatrolRoutes[r].waypoints[w].x);
			hashInt(gReliquaryPatrolRoutes[r].waypoints[w].y);
		}
	}

	gReliquaryGenStats.retries = retriesUsed;
	gReliquaryGenStats.usedFallback = usedFallback;
	gReliquaryGenStats.layoutDigest = digest;
	gReliquaryGenStats.vaultCount = gReliquaryVaultCount;
	gReliquaryGenStats.patrolRouteCount = gReliquaryPatrolRouteCount;
	gReliquaryGenStats.playableMegaTiles = playableMega;
	gReliquaryGenStats.lockedSetPieceMegaTiles = lockedPlayableMega;
	gReliquaryGenStats.solidMasonryMegaTiles = solidMasonryMega;
	gReliquaryGenStats.grateMegaTiles = grateMega;
	gReliquaryGenStats.playableWorldTiles = playableMega * 4U;
	gReliquaryGenStats.microNoiseViolations = microNoise;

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
	gReliquaryGenStats = {};
	gClutterForbiddenMega.reset();
	gPatrolLoopMega.reset();
	gLockedPlayableMega.reset();
	gVaultInteriorMega.reset();
	gVaultShellMega.reset();
}

PatrolRouteSpan GetReliquaryWfcPatrolRoutes()
{
	return PatrolRouteSpan(gReliquaryPatrolRoutes.data(), gReliquaryPatrolRouteCount);
}

bool IsReliquaryClutterForbiddenTile(Point worldTile)
{
	const int mx = (worldTile.x - 16) / 2;
	const int my = (worldTile.y - 16) / 2;
	if (mx < 0 || mx >= DMAXX || my < 0 || my >= DMAXY)
		return true;
	return gClutterForbiddenMega.test(mx, my);
}

bool IsCathedralWalkableMegaTile(uint8_t tileId)
{
	if (tileId == 0 || tileId >= 207)
		return false;
	const uint8_t base = GetCathedralBaseTileType(tileId);
	if (base == kTileFloor)
		return true;
	// Arched passages (open floor beneath an overhead stone arch) are walkable.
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
	// Dirt/solid rock, carved stone walls/corners, and colonnade pillars all count as solid masonry.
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

	// Target ~216 open chunks (~905 playable mega-tiles = ~1.48x vanilla Cathedral, ~35.4% locked set-piece share).
	constexpr int kTargetOpenChunks = 216;

	for (uint32_t retry = 0; retry < kReliquaryWfcMaxRetries; ++retry) {
		// Derive deterministic per-attempt seed strictly from glSeedTbl[currlevel] + retry index (pure integer).
		const uint32_t attemptSeed = seed ^ (retry * 0x9E3779B9U) ^ (isL2 ? 0x52454C32U : 0x52454C31U);
		SetRndSeed(attemptSeed);
		DRLG_InitTrans();

		FloorBlueprint bp;
		BuildStage1Blueprint(bp, isL2, attemptSeed);

		ChunkSolveResult res;
		if (!SolveCoarseWfc(bp, kTargetOpenChunks, res))
			continue;

		StitchAndCleanChunks(bp, res, kTargetOpenChunks);

		if (MaterializeAndValidate(bp, res, entry, retry, false)) {
			return;
		}
	}

	// Deterministic guaranteed-valid carved macro fallback if all 8 retries were exhausted.
	const uint32_t fallbackSeed = seed ^ (isL2 ? 0xFA11BA02U : 0xFA11BA01U);
	SetRndSeed(fallbackSeed);
	DRLG_InitTrans();

	FloorBlueprint bp;
	BuildStage1Blueprint(bp, isL2, fallbackSeed);

	ChunkSolveResult fallbackRes;
	BuildDeterministicMacroFallback(bp, fallbackRes);
	StitchAndCleanChunks(bp, fallbackRes, kTargetOpenChunks);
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
				grid[y][x] = 'G';
			} else if (t == kTilePillar) {
				grid[y][x] = 'O';
			} else if (IsCathedralWalkableMegaTile(t)) {
				grid[y][x] = '.';
			} else {
				grid[y][x] = '#';
			}
		}
	}

	// Overlay Vault interiors ('V').
	for (size_t i = 0; i < gReliquaryVaultCount; ++i) {
		const int x0 = (gReliquaryVaults[i].boundsMin.x - 16) / 2;
		const int y0 = (gReliquaryVaults[i].boundsMin.y - 16) / 2;
		const int x1 = (gReliquaryVaults[i].boundsMax.x - 16) / 2;
		const int y1 = (gReliquaryVaults[i].boundsMax.y - 16) / 2;
		for (int y = std::max(0, y0); y <= std::min(DMAXY - 1, y1); ++y) {
			for (int x = std::max(0, x0); x <= std::min(DMAXX - 1, x1); ++x) {
				if (grid[y][x] == '.')
					grid[y][x] = 'V';
			}
		}
	}

	// Overlay Patrol Loop paths ('P').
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
					grid[my][mx] = 'P';
				}
				if (cur == b)
					break;
				cur.x += dx;
				cur.y += dy;
			}
		}
	}

	// Overlay L2 Sanctum Boss Anchor ('B').
	if (gReliquarySanctumAnchor.valid) {
		const int bx = (gReliquarySanctumAnchor.bossSpawnTile.x - 16) / 2;
		const int by = (gReliquarySanctumAnchor.bossSpawnTile.y - 16) / 2;
		if (bx >= 0 && bx < DMAXX && by >= 0 && by < DMAXY)
			grid[by][bx] = 'B';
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
