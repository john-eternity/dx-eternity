/**
 * @file ground_fog.cpp
 *
 * Implementation of 3D Isometric Volumetric Ground Fog v7:
 * - Double-buffered tear-free domain-warped FBM sheets + pause-safe sub-pixel frame drift
 * - True 0%-at-wall feathering + live 20 Hz doorway passability updates
 * - Disjoint NW/NE back-wall base vertical loft (zero floor-to-floor overlap)
 * - Scanline-interpolated C0-continuous entity wake swirl + sub-tile walking wakes
 * - Translucent internal 3D self-shading (no detached black floor blotches or chalky washout)
 * - Pass-2 ankle/base submersion for standing players, monsters, corpses, and floor objects
 * - Spatial room macro-pooling, torch thermal thinning, and 6 distinct dungeon biome profiles
 * - Intact Caves boiling magma bubbles with 15-tile proximity audio & millibel caching
 *
 * MULTIPLAYER DETERMINISM INVARIANT:
 * Uses strictly isolated client-side cosmetic state (cosmetic_rng.hpp). Never calls
 * the core gameplay LCG and never mutates any gameplay, network, or save tables.
 */
#include "engine/render/ground_fog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <SDL.h>

#include "diablo.h"
#include "effects.h"
#include "engine/audio_config_utils.hpp"
#include "engine/backbuffer_state.hpp"
#include "engine/palette.h"
#include "engine/render/cosmetic_rng.hpp"
#include "engine/render/scrollrt.h"
#include "gmenu.h"
#include "levels/gendung.h"
#include "lighting.h"
#include "missiles.h"
#include "monster.h"
#include "options.h"
#include "player.h"
#include "utils/display.h"

namespace devilution {

namespace {

constexpr int HalfGridW = MAXDUNX * 2 + 3;
constexpr int HalfGridH = MAXDUNY * 2 + 3;

struct FogHalfCell {
	uint8_t density;
	int8_t velX;
	int8_t velY;
};

struct LevelFogConfig {
	bool enabled;
	uint8_t spawnChancePercent;
	uint8_t maxDensity;
	uint8_t intensityCutoff;
	uint8_t uvScale;
	uint8_t crestShade;
	uint8_t coreShade;
	uint8_t troughShade;
	uint8_t maxBlendTier; // 0 = gentle (<= Blend19), 1 = standard (<= Blend25), 2 = deep crypt (<= Blend31)
	bool hasPulse;
	bool warmEmberGlint;
	int driftDivX;
	int driftDivY;
};

struct FogSheetSet {
	std::array<std::array<uint8_t, 256>, 256> floorA;
	std::array<std::array<uint8_t, 256>, 256> floorB;
	std::array<std::array<uint8_t, 256>, 256> canopyA;
	std::array<std::array<uint8_t, 256>, 256> canopyB;
};

bool gNoiseInitialized = false;
bool gLevelHasFog = false;
bool gLevelHasCavesLava = false;
uint32_t gLevelSeedHash = 0;

std::array<std::array<uint8_t, 256>, 256> gFogNoiseLut;
std::array<std::array<uint8_t, 256>, 256> gFogNoiseLutB;
std::array<std::array<uint8_t, 256>, 256> gFogCanopyNoiseLut;
std::array<std::array<uint8_t, 256>, 256> gFogCanopyNoiseLutB;
std::array<std::array<uint8_t, 256>, 256> gFogWarpLut;
std::array<uint8_t, 256> gFogFloorCurveLut;
std::array<uint8_t, 256> gFogCanopyCurveLut;

dungeon_type gCachedShadeDtype = DTYPE_NONE;
std::array<uint8_t, 15> gCrestByLight;
std::array<uint8_t, 15> gEmberCrestByLight;
std::array<uint8_t, 15> gCoreByLight;
std::array<uint8_t, 15> gTroughByLight;
std::array<uint8_t, 15> gLowerDomeByLight;

PauseSafeVisualClock gFogClock;
std::array<FogSheetSet, 2> gFogSheets;
uint8_t gFrontSheetIdx = 0;
uint8_t gBuildSliceIdx = 0;
uint32_t gBuildWarpTicks = 0;
uint32_t gLastWarpSliceVisualTick = 0;
uint32_t gLastFramePreparedWallTick = 0;
dungeon_type gLastFogSheetDtype = DTYPE_NONE;

int gCachedPulseOffset = 0;
int gFrameDriftX1A = 0;
int gFrameDriftY1A = 0;
int gFrameDriftX1B = 0;
int gFrameDriftY1B = 0;
int gFrameDriftX2A = 0;
int gFrameDriftY2A = 0;
int gFrameDriftX2B = 0;
int gFrameDriftY2B = 0;

/**
 * Ordered 4x4 Bayer Dither Matrix (-15..+15):
 * Smoothly feathers transitions across paletteTransparencyLookup blend tiers
 * without contour rings or blockiness.
 */
constexpr int8_t Bayer4x4[4][4] = {
	{ -15, 5, -11, 9 },
	{ 13, -7, 15, -3 },
	{ -9, 11, -13, 7 },
	{ 15, -5, 9, -11 },
};

std::array<std::array<FogHalfCell, HalfGridH>, HalfGridW> gFogHalfGrid;
std::array<std::array<bool, MAXDUNY>, MAXDUNX> gFogBasePassable;
std::array<std::array<bool, MAXDUNY>, MAXDUNX> gFogTilePassable;
std::array<std::array<uint8_t, MAXDUNY>, MAXDUNX> gFogTileTargetDensity;
std::array<std::array<uint16_t, MAXDUNY + 1>, MAXDUNX + 1> gFogVertexWallFade;

LevelFogConfig GetLevelFogConfig()
{
	switch (leveltype) {
	case DTYPE_CATHEDRAL:
		return {
			/*enabled=*/true,
			/*spawnChancePercent=*/static_cast<uint8_t>((currlevel <= 1) ? 65 : 80),
			/*maxDensity=*/224,
			/*intensityCutoff=*/98,
			/*uvScale=*/44,
			/*crestShade=*/static_cast<uint8_t>(PAL16_GRAY + 5),
			/*coreShade=*/static_cast<uint8_t>(PAL16_GRAY + 8),
			/*troughShade=*/static_cast<uint8_t>(PAL16_GRAY + 11),
			/*maxBlendTier=*/1,
			/*hasPulse=*/false,
			/*warmEmberGlint=*/false,
			/*driftDivX=*/540,
			/*driftDivY=*/780
		};
	case DTYPE_CATACOMBS:
		return {
			/*enabled=*/true,
			/*spawnChancePercent=*/72,
			/*maxDensity=*/212,
			/*intensityCutoff=*/106,
			/*uvScale=*/46,
			/*crestShade=*/static_cast<uint8_t>(PAL16_GRAY + 6),
			/*coreShade=*/static_cast<uint8_t>(PAL16_GRAY + 9),
			/*troughShade=*/static_cast<uint8_t>(PAL16_GRAY + 11),
			/*maxBlendTier=*/0,
			/*hasPulse=*/false,
			/*warmEmberGlint=*/false,
			/*driftDivX=*/580,
			/*driftDivY=*/820
		};
	case DTYPE_CAVES:
		return {
			/*enabled=*/true,
			/*spawnChancePercent=*/85,
			/*maxDensity=*/228,
			/*intensityCutoff=*/96,
			/*uvScale=*/46,
			/*crestShade=*/static_cast<uint8_t>(PAL16_GRAY + 5),
			/*coreShade=*/static_cast<uint8_t>(PAL16_GRAY + 8),
			/*troughShade=*/static_cast<uint8_t>(PAL16_GRAY + 11),
			/*maxBlendTier=*/1,
			/*hasPulse=*/false,
			/*warmEmberGlint=*/false,
			/*driftDivX=*/440,
			/*driftDivY=*/-480
		};
	case DTYPE_HELL:
		return {
			/*enabled=*/true,
			/*spawnChancePercent=*/80,
			/*maxDensity=*/218,
			/*intensityCutoff=*/100,
			/*uvScale=*/44,
			/*crestShade=*/static_cast<uint8_t>(PAL16_GRAY + 8),
			/*coreShade=*/static_cast<uint8_t>(PAL16_GRAY + 11),
			/*troughShade=*/static_cast<uint8_t>(PAL16_GRAY + 13),
			/*maxBlendTier=*/0,
			/*hasPulse=*/false,
			/*warmEmberGlint=*/true,
			/*driftDivX=*/430,
			/*driftDivY=*/-420
		};
	case DTYPE_NEST:
		return {
			/*enabled=*/true,
			/*spawnChancePercent=*/76,
			/*maxDensity=*/220,
			/*intensityCutoff=*/100,
			/*uvScale=*/48,
			/*crestShade=*/static_cast<uint8_t>(PAL16_GRAY + 7),
			/*coreShade=*/static_cast<uint8_t>(PAL16_GRAY + 9),
			/*troughShade=*/static_cast<uint8_t>(PAL16_GRAY + 12),
			/*maxBlendTier=*/0,
			/*hasPulse=*/true,
			/*warmEmberGlint=*/false,
			/*driftDivX=*/480,
			/*driftDivY=*/-560
		};
	case DTYPE_CRYPT:
		return {
			/*enabled=*/true,
			/*spawnChancePercent=*/90,
			/*maxDensity=*/236,
			/*intensityCutoff=*/92,
			/*uvScale=*/42,
			/*crestShade=*/static_cast<uint8_t>(PAL16_GRAY + 4),
			/*coreShade=*/static_cast<uint8_t>(PAL16_GRAY + 7),
			/*troughShade=*/static_cast<uint8_t>(PAL16_GRAY + 10),
			/*maxBlendTier=*/2,
			/*hasPulse=*/false,
			/*warmEmberGlint=*/false,
			/*driftDivX=*/600,
			/*driftDivY=*/820
		};
	default:
		return { false, 0, 0, 255, 44, 0, 0, 0, 0, false, false, 600, 600 };
	}
}

inline uint8_t Blend50(uint8_t a, uint8_t b)
{
	return paletteTransparencyLookup[a][b];
}

inline uint8_t Blend25(uint8_t a, uint8_t b)
{
	return Blend50(Blend50(a, b), b);
}

inline uint8_t Blend12(uint8_t a, uint8_t b)
{
	return Blend50(Blend25(a, b), b);
}

inline uint8_t Blend6(uint8_t a, uint8_t b)
{
	return Blend50(Blend12(a, b), b);
}

inline uint8_t Blend37(uint8_t a, uint8_t b)
{
	return Blend50(Blend50(a, b), Blend25(a, b));
}

inline uint8_t Blend31(uint8_t a, uint8_t b)
{
	return Blend50(Blend37(a, b), Blend25(a, b));
}

inline uint8_t Blend19(uint8_t a, uint8_t b)
{
	return Blend50(Blend25(a, b), Blend12(a, b));
}

/**
 * Shades any upper-palette 16-color ramp index (160..254) smoothly by dungeon lightIndex (0 = bright, 14 = dark)
 * WITHOUT allowing dark steps to snap to 0 (Pure Black) inside LightTables.
 */
inline uint8_t ShadeFogColor(uint8_t baseColor, int lightIndex)
{
	const int clampedLight = std::clamp(lightIndex, 0, 14);
	if (baseColor >= PAL16_BEIGE && baseColor < 255) {
		const int rampOffset = static_cast<int>(baseColor - PAL16_BEIGE);
		const int rampBase = PAL16_BEIGE + (rampOffset & ~15);
		const int maxStep = (rampBase == PAL16_GRAY) ? 13 : 14;
		const int baseStep = std::min(maxStep, rampOffset & 15);
		const int shadedStep = std::clamp(baseStep + ((clampedLight * (maxStep - baseStep)) / 16), 1, maxStep);
		return static_cast<uint8_t>(rampBase + shadedStep);
	}
	const uint8_t lit = LightTables[clampedLight][baseColor];
	return (lit == 0) ? static_cast<uint8_t>(PAL16_GRAY + 13) : lit;
}

void EnsureBiomeShadeTables(const LevelFogConfig &cfg)
{
	if (gCachedShadeDtype == leveltype)
		return;
	gCachedShadeDtype = leveltype;

	for (int l = 0; l < 15; l++) {
		gCrestByLight[l] = ShadeFogColor(cfg.crestShade, l);
		gCoreByLight[l] = ShadeFogColor(cfg.coreShade, l);
		gTroughByLight[l] = ShadeFogColor(cfg.troughShade, l);
		gLowerDomeByLight[l] = Blend50(gTroughByLight[l], gCoreByLight[l]);
		const uint8_t ember = ShadeFogColor(static_cast<uint8_t>(PAL16_RED + 10), l);
		gEmberCrestByLight[l] = Blend50(ember, gCrestByLight[l]);
	}
}

/**
 * Translucent vapor compositor: strictly caps maximum opacity at <= 19%..25%
 * (<= 31% only in the deepest Crypt pockets) and bans Blend37 / Blend50 so floor
 * flagstones, blood, traps, and dropped items always remain crisp and readable.
 */
inline uint8_t ApplyVaporFogBlend(uint8_t shade, uint8_t dst, int alpha, uint8_t maxBlendTier)
{
	if (maxBlendTier >= 2 && alpha > 212) {
		return Blend31(shade, dst);
	}
	if (maxBlendTier >= 1 && alpha > 164) {
		return Blend25(shade, dst);
	}
	if (alpha > 106) {
		return Blend19(shade, dst);
	}
	if (alpha > 56) {
		return Blend12(shade, dst);
	}
	if (alpha > 18) {
		return Blend6(shade, dst);
	}
	return dst;
}

/**
 * Continuous floating-point tileable value noise on a 256x256 torus.
 */
float ValueNoiseTileableFloat(float fx, float fy, int period, uint32_t seed)
{
	const float cellSize = 256.0F / static_cast<float>(period);
	const float gx = fx / cellSize;
	const float gy = fy / cellSize;

	const int ix = static_cast<int>(std::floor(gx));
	const int iy = static_cast<int>(std::floor(gy));
	const float tx = gx - static_cast<float>(ix);
	const float ty = gy - static_cast<float>(iy);

	const float ux = tx * tx * tx * (tx * (tx * 6.0F - 15.0F) + 10.0F);
	const float uy = ty * ty * ty * (ty * (ty * 6.0F - 15.0F) + 10.0F);

	const uint32_t gx0 = static_cast<uint32_t>((ix % period + period) % period);
	const uint32_t gy0 = static_cast<uint32_t>((iy % period + period) % period);
	const uint32_t gx1 = (gx0 + 1U) % static_cast<uint32_t>(period);
	const uint32_t gy1 = (gy0 + 1U) % static_cast<uint32_t>(period);

	const float v00 = static_cast<float>(CosmeticHashLattice(gx0, gy0, seed) & 0xFFFFU) / 65535.0F;
	const float v10 = static_cast<float>(CosmeticHashLattice(gx1, gy0, seed) & 0xFFFFU) / 65535.0F;
	const float v01 = static_cast<float>(CosmeticHashLattice(gx0, gy1, seed) & 0xFFFFU) / 65535.0F;
	const float v11 = static_cast<float>(CosmeticHashLattice(gx1, gy1, seed) & 0xFFFFU) / 65535.0F;

	const float nx0 = v00 + ux * (v10 - v00);
	const float nx1 = v01 + ux * (v11 - v01);
	return nx0 + uy * (nx1 - nx0);
}

void EnsureFogNoiseInitialized()
{
	if (gNoiseInitialized)
		return;

	for (int i = 0; i < 256; i++) {
		const float c = static_cast<float>(i) / 255.0F;
		const float n1 = std::clamp((c - 0.415F) * 5.20F, 0.0F, 1.0F);
		const float m1 = n1 * n1 * (3.0F - 2.0F * n1);
		gFogFloorCurveLut[i] = static_cast<uint8_t>(std::clamp(static_cast<int>(m1 * 255.0F + 0.5F), 0, 255));

		const float n2 = std::clamp((c - 0.398F) * 4.90F, 0.0F, 1.0F);
		const float m2 = n2 * n2 * (3.0F - 2.0F * n2);
		gFogCanopyCurveLut[i] = static_cast<uint8_t>(std::clamp(static_cast<int>(m2 * 255.0F + 0.5F), 0, 255));
	}

	for (int y = 0; y < 256; y++) {
		const float fy = static_cast<float>(y);
		for (int x = 0; x < 256; x++) {
			const float fx = static_cast<float>(x);

			const float wxA = ValueNoiseTileableFloat(fx, fy, 9, 901U);
			const float wyA = ValueNoiseTileableFloat(fx, fy, 11, 902U);
			const float wxB = ValueNoiseTileableFloat(fx, fy, 7, 911U);
			const float wyB = ValueNoiseTileableFloat(fx, fy, 9, 912U);
			gFogWarpLut[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(wxA * 255.0F + 0.5F), 0, 255));

			const float mxA = fx + (wxA - 0.5F) * 24.0F;
			const float myA = fy + (wyA - 0.5F) * 24.0F;
			const float mA = std::clamp((ValueNoiseTileableFloat(mxA, myA, 3, 771U) * 0.60F
			                                + ValueNoiseTileableFloat(mxA, myA, 7, 772U) * 0.40F - 0.28F)
			        * 2.0F,
			    0.0F, 1.0F);
			const float envA = 0.82F + 0.18F * mA;

			const float mxB = fx - (wyB - 0.5F) * 26.0F;
			const float myB = fy + (wxB - 0.5F) * 26.0F;
			const float mB = std::clamp((ValueNoiseTileableFloat(mxB, myB, 3, 781U) * 0.62F
			                                + ValueNoiseTileableFloat(mxB, myB, 5, 782U) * 0.38F - 0.28F)
			        * 2.0F,
			    0.0F, 1.0F);
			const float envB = 0.80F + 0.20F * mB;

			// 1A. Layer 1 Sheet A (pre-scaled to 0..144 so a1 + b1 requires zero runtime multiplications)
			const float sx1A = fx + (wxA - 0.5F) * 18.0F;
			const float sy1A = fy + (wyA - 0.5F) * 18.0F;
			const float n0A = ValueNoiseTileableFloat(sx1A, sy1A, 5, 101U);
			const float n1A = ValueNoiseTileableFloat(sx1A, sy1A, 11, 202U);
			const float n2A = ValueNoiseTileableFloat(sx1A, sy1A, 21, 303U);
			const float n3A = ValueNoiseTileableFloat(sx1A, sy1A, 37, 404U);
			const float fbm1A = n0A * 0.38F + n1A * 0.32F + n2A * 0.20F + n3A * 0.10F;
			const float r1A = 1.0F - std::fabs(n1A * 2.0F - 1.0F);
			const float rs1A = r1A * r1A * (3.0F - 2.0F * r1A);
			const float raw1A = (fbm1A * 0.72F + rs1A * 0.28F) * envA;
			gFogNoiseLut[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(raw1A * 144.0F + 0.5F), 0, 144));

			// 1B. Layer 1 Sheet B (pre-scaled to 0..111 so a1 + b1 is directly in 0..255)
			const float sx1B = fx - (wyB - 0.5F) * 20.0F;
			const float sy1B = fy + (wxB - 0.5F) * 20.0F;
			const float n0B = ValueNoiseTileableFloat(sx1B, sy1B, 3, 151U);
			const float n1B = ValueNoiseTileableFloat(sx1B, sy1B, 7, 252U);
			const float n2B = ValueNoiseTileableFloat(sx1B, sy1B, 15, 353U);
			const float n3B = ValueNoiseTileableFloat(sx1B, sy1B, 29, 454U);
			const float fbm1B = n0B * 0.42F + n1B * 0.30F + n2B * 0.18F + n3B * 0.10F;
			const float r1B = 1.0F - std::fabs(n1B * 2.0F - 1.0F);
			const float rs1B = r1B * r1B * (3.0F - 2.0F * r1B);
			const float raw1B = (fbm1B * 0.74F + rs1B * 0.26F) * envB;
			gFogNoiseLutB[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(raw1B * 111.0F + 0.5F), 0, 111));

			// 2A. Layer 2 Sheet A (pre-scaled to 0..144)
			const float sx2A = fx + (wyA - 0.5F) * 20.0F;
			const float sy2A = fy - (wxA - 0.5F) * 20.0F;
			const float c0A = ValueNoiseTileableFloat(sx2A, sy2A, 4, 505U);
			const float c1A = ValueNoiseTileableFloat(sx2A, sy2A, 9, 606U);
			const float c2A = ValueNoiseTileableFloat(sx2A, sy2A, 17, 707U);
			const float c3A = ValueNoiseTileableFloat(sx2A, sy2A, 31, 808U);
			const float raw2A = (c0A * 0.44F + c1A * 0.32F + c2A * 0.16F + c3A * 0.08F) * envA;
			gFogCanopyNoiseLut[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(raw2A * 144.0F + 0.5F), 0, 144));

			// 2B. Layer 2 Sheet B (pre-scaled to 0..111)
			const float sx2B = fx - (wxB - 0.5F) * 22.0F;
			const float sy2B = fy - (wyB - 0.5F) * 22.0F;
			const float c0B = ValueNoiseTileableFloat(sx2B, sy2B, 3, 555U);
			const float c1B = ValueNoiseTileableFloat(sx2B, sy2B, 6, 656U);
			const float c2B = ValueNoiseTileableFloat(sx2B, sy2B, 13, 757U);
			const float c3B = ValueNoiseTileableFloat(sx2B, sy2B, 25, 858U);
			const float raw2B = (c0B * 0.46F + c1B * 0.30F + c2B * 0.16F + c3B * 0.08F) * envB;
			gFogCanopyNoiseLutB[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(raw2B * 111.0F + 0.5F), 0, 111));
		}
	}

	gNoiseInitialized = true;
}

inline int SampleLutBilinear(const std::array<std::array<uint8_t, 256>, 256> &lut, int uFixed, int vFixed)
{
	const int u0 = (uFixed >> 8) & 0xFF;
	const int v0 = (vFixed >> 8) & 0xFF;
	const int u1 = (u0 + 1) & 0xFF;
	const int v1 = (v0 + 1) & 0xFF;
	const int fu = uFixed & 0xFF;
	const int fv = vFixed & 0xFF;

	const int p00 = lut[v0][u0];
	const int p10 = lut[v0][u1];
	const int p01 = lut[v1][u0];
	const int p11 = lut[v1][u1];

	const int top = (p00 << 8) + (p10 - p00) * fu;
	const int bot = (p01 << 8) + (p11 - p01) * fu;
	return (top + (((bot - top) * fv) >> 8)) >> 8;
}

/**
 * Rebuilds domain-warped fog sheets into a back buffer using a single locked timestamp
 * across all 8 slices, then atomically swaps gFrontSheetIdx on completion.
 * Continuous X/Y sheet drift is applied per-frame in 24.8 UV space during scanline setup,
 * delivering tear-free, zero-seam 60-240 Hz sub-pixel motion.
 */
void RebuildDomainWarpedSheetRows(FogSheetSet &dst, uint32_t warpTicks, int yStart, int yEnd)
{
	const int32_t sTicks = static_cast<int32_t>(warpTicks);
	const int warpDriftX1 = -(sTicks * 256) / 280;
	const int warpDriftY1 = (sTicks * 256) / 360;
	const int warpDriftX2 = (sTicks * 256) / 245;
	const int warpDriftY2 = -(sTicks * 256) / 310;

	const int wOffX0 = (warpDriftX1 >> 8);
	const int wOffY0 = (warpDriftY1 >> 8);
	const int wOffX1 = 41 + (warpDriftY1 >> 8);
	const int wOffY1 = 73 - (warpDriftX1 >> 8);
	const int wOffX2 = 59 + (warpDriftX2 >> 8);
	const int wOffY2 = 131 + (warpDriftY2 >> 8);

	for (int y = yStart; y < yEnd; y++) {
		const int baseV = (y << 8);
		const uint8_t *warpRow0 = gFogWarpLut[(y + wOffY0) & 0xFF].data();
		const uint8_t *warpRow1 = gFogWarpLut[(y + wOffY1) & 0xFF].data();
		const uint8_t *warpRow2 = gFogWarpLut[(y + wOffY2) & 0xFF].data();

		for (int x = 0; x < 256; x++) {
			const int baseU = (x << 8);
			const int wA = static_cast<int>(warpRow0[(x + wOffX0) & 0xFF]) - 128;
			const int wB = static_cast<int>(warpRow1[(x + wOffX1) & 0xFF]) - 128;
			const int wC = static_cast<int>(warpRow2[(x + wOffX2) & 0xFF]) - 128;

			const int warpX1A = wA * 10 + wC * 6;
			const int warpY1A = wB * 8 - wC * 5;
			dst.floorA[y][x] = static_cast<uint8_t>(SampleLutBilinear(gFogNoiseLut, baseU + warpX1A, baseV + warpY1A));

			const int warpX1B = -wB * 9 + wA * 5;
			const int warpY1B = -wC * 8 - wA * 5;
			dst.floorB[y][x] = static_cast<uint8_t>(SampleLutBilinear(gFogNoiseLutB, baseU + warpX1B + (67 << 8), baseV + warpY1B + (149 << 8)));

			const int warpX2A = -wB * 11 + wC * 6;
			const int warpY2A = wA * 9 + wC * 5;
			dst.canopyA[y][x] = static_cast<uint8_t>(SampleLutBilinear(gFogCanopyNoiseLut, baseU + warpX2A + (137 << 8), baseV + warpY2A + (89 << 8)));

			const int warpX2B = wC * 10 - wA * 6;
			const int warpY2B = -wB * 8 + wA * 5;
			dst.canopyB[y][x] = static_cast<uint8_t>(SampleLutBilinear(gFogCanopyNoiseLutB, baseU + warpX2B + (193 << 8), baseV + warpY2B + (53 << 8)));
		}
	}
}

void UpdateFogFrameDriftAndSheets(const LevelFogConfig &cfg, bool forceFullRebuild)
{
	const int32_t sTicks = static_cast<int32_t>(gFogClock.visualTicks);

	gFrameDriftX1A = (sTicks * 256) / ((cfg.driftDivX * 100) / 121);
	gFrameDriftY1A = (sTicks * 256) / ((cfg.driftDivY * 100) / 60);
	gFrameDriftX1B = (sTicks * 256) / ((cfg.driftDivX * 100) / 89);
	gFrameDriftY1B = -(sTicks * 256) / ((cfg.driftDivY * 100) / 52);

	gFrameDriftX2A = -((sTicks * 256) / ((cfg.driftDivX * 100) / 199));
	gFrameDriftY2A = (sTicks * 256) / ((cfg.driftDivY * 100) / 127);
	gFrameDriftX2B = -((sTicks * 256) / ((cfg.driftDivX * 100) / 145));
	gFrameDriftY2B = -(sTicks * 256) / ((cfg.driftDivY * 100) / 96);

	if (cfg.hasPulse) {
		const int phase = (sTicks / 153) & 0xFF;
		const int triWave = (phase < 128) ? phase : (255 - phase);
		gCachedPulseOffset = (triWave >> 2) - 16;
	} else {
		gCachedPulseOffset = 0;
	}

	if (forceFullRebuild || gLastFogSheetDtype != leveltype) {
		gLastFogSheetDtype = leveltype;
		gBuildSliceIdx = 0;
		gBuildWarpTicks = gFogClock.visualTicks;
		gLastWarpSliceVisualTick = gFogClock.visualTicks;
		RebuildDomainWarpedSheetRows(gFogSheets[gFrontSheetIdx], gBuildWarpTicks, 0, 256);
		return;
	}

	if ((gFogClock.visualTicks - gLastWarpSliceVisualTick) < 12U)
		return;
	gLastWarpSliceVisualTick = gFogClock.visualTicks;

	if (gBuildSliceIdx == 0) {
		gBuildWarpTicks = gFogClock.visualTicks;
	}
	const uint8_t backIdx = static_cast<uint8_t>(gFrontSheetIdx ^ 1U);
	const int yStart = static_cast<int>(gBuildSliceIdx) * 32;
	RebuildDomainWarpedSheetRows(gFogSheets[backIdx], gBuildWarpTicks, yStart, yStart + 32);
	gBuildSliceIdx = static_cast<uint8_t>((gBuildSliceIdx + 1U) & 7U);
	if (gBuildSliceIdx == 0) {
		gFrontSheetIdx = backIdx;
	}
}

uint32_t GetFloorFogSeedHash()
{
	uint32_t h = 2166136261U;
	const uint32_t floorSeed = (currlevel < 25) ? glSeedTbl[currlevel] : 0U;
	h = (h ^ floorSeed) * 16777619U;
	h = (h ^ static_cast<uint32_t>(currlevel)) * 16777619U;
	h = (h ^ static_cast<uint32_t>(leveltype)) * 16777619U;
	return CosmeticFastHash32(h);
}

inline bool IsCavesLavaTile(Point tile)
{
	if (leveltype != DTYPE_CAVES || !InDungeonBounds(tile))
		return false;
	const uint16_t piece = dPiece[tile.x][tile.y];
	if (piece == 0)
		return false;
	if ((piece >= 55 && piece <= 146) || (piece >= 153 && piece <= 160) || piece == 149 || piece == 151)
		return true;
	return false;
}

inline bool ComputeFogPassableTile(Point tile)
{
	if (!InDungeonBounds(tile))
		return false;

	const uint16_t piece = dPiece[tile.x][tile.y];
	if (piece == 0)
		return false;

	if (!TileHasAny(piece, TileProperties::Solid))
		return true;

	// Cathedral standing floor torches/candlesticks (LAMPS miniset: dPiece 269)
	if (leveltype == DTYPE_CATHEDRAL && piece == 269)
		return true;

	// Caves open lava river tiles (excluding cliff/wall rock pieces)
	if (IsCavesLavaTile(tile)) {
		const MICROS &micros = DPieceMicros[piece];
		for (int i = 2; i < MicroTileLen; i++) {
			if (micros.mt[i] != 0)
				return false;
		}
		return true;
	}

	return false;
}

inline bool ComputeDerivedTilePassable(int x, int y)
{
	if (x < 0 || x >= MAXDUNX || y < 0 || y >= MAXDUNY)
		return false;
	if (gFogBasePassable[x][y])
		return true;
	if (x <= 0 || x >= MAXDUNX - 1 || y <= 0 || y >= MAXDUNY - 1 || dPiece[x][y] == 0)
		return false;

	// Order-independent freestanding pillar check (>= 3 open cardinal neighbors)
	const int passableCardinals = (gFogBasePassable[x - 1][y] ? 1 : 0)
	    + (gFogBasePassable[x + 1][y] ? 1 : 0)
	    + (gFogBasePassable[x][y - 1] ? 1 : 0)
	    + (gFogBasePassable[x][y + 1] ? 1 : 0);
	return passableCardinals >= 3;
}

inline uint16_t ComputeVertexWallFade(int vx, int vy)
{
	const int x0 = std::clamp(vx - 1, 0, MAXDUNX - 1);
	const int x1 = std::clamp(vx, 0, MAXDUNX - 1);
	const int y0 = std::clamp(vy - 1, 0, MAXDUNY - 1);
	const int y1 = std::clamp(vy, 0, MAXDUNY - 1);

	const bool p00 = gFogTilePassable[x0][y0];
	const bool p10 = gFogTilePassable[x1][y0];
	const bool p01 = gFogTilePassable[x0][y1];
	const bool p11 = gFogTilePassable[x1][y1];
	const int pass4 = (p00 ? 1 : 0) + (p10 ? 1 : 0) + (p01 ? 1 : 0) + (p11 ? 1 : 0);

	if (pass4 <= 1) {
		return 0;
	}
	if (pass4 == 2) {
		// Diagonal pinch between two opposing solid corners -> 0; straight wall edge -> 28 (~11% subtle kiss)
		if (p00 == p11)
			return 0;
		return 28;
	}
	if (pass4 == 3) {
		return 128; // Smooth 50% wrap around convex wall corners & doorway jambs
	}
	return 256;
}

uint8_t ComputeTileTargetDensity(int tx, int ty, const LevelFogConfig &cfg, uint32_t seedHash, bool levelHasLava)
{
	if (!gFogTilePassable[tx][ty])
		return 0;

	// 1. Room openness pooling (5x5 neighborhood): thick in chambers, airy in narrow 1-tile corridors
	int open25 = 0;
	for (int ox = -2; ox <= 2; ox++) {
		const int nx = std::clamp(tx + ox, 0, MAXDUNX - 1);
		for (int oy = -2; oy <= 2; oy++) {
			const int ny = std::clamp(ty + oy, 0, MAXDUNY - 1);
			if (gFogTilePassable[nx][ny])
				open25++;
		}
	}
	const int openness256 = std::clamp(112 + ((open25 - 6) * 144) / 14, 120, 256);

	// 2. Smooth low-frequency macro pooling (~16-tile pockets & clearings)
	const float macroX = static_cast<float>((tx * 11) & 255);
	const float macroY = static_cast<float>((ty * 11) & 255);
	const float macroWave = ValueNoiseTileableFloat(macroX, macroY, 4, seedHash ^ 0x9E3779B9U);
	const int macro256 = 158 + static_cast<int>(macroWave * 106.0F); // ~62%..103%

	int target = (static_cast<int>(cfg.maxDensity) * openness256) >> 8;
	target = (target * macro256) >> 8;

	// 3. Torch / firepit thermal thinning (warm static flames gently thin cold mist right at the source)
	if (leveltype != DTYPE_CAVES) {
		const int preLight = static_cast<int>(dPreLight[tx][ty]);
		if (preLight <= 3) {
			const int thermal256 = 132 + preLight * 31; // 52% at core -> 88% at radius 3
			target = (target * thermal256) >> 8;
		}
	} else if (levelHasLava) {
		// 4. Caves geothermal steam concentrates around open magma rivers & pools
		constexpr int MaxLavaSearch = 8;
		int minDistSq = (MaxLavaSearch + 1) * (MaxLavaSearch + 1);
		const int minX = std::max(0, tx - MaxLavaSearch);
		const int maxX = std::min(MAXDUNX - 1, tx + MaxLavaSearch);
		const int minY = std::max(0, ty - MaxLavaSearch);
		const int maxY = std::min(MAXDUNY - 1, ty + MaxLavaSearch);
		for (int lx = minX; lx <= maxX; lx++) {
			const int dx = lx - tx;
			for (int ly = minY; ly <= maxY; ly++) {
				const int dy = ly - ty;
				const int dSq = dx * dx + dy * dy;
				if (dSq < minDistSq && IsCavesLavaTile({ lx, ly })) {
					minDistSq = dSq;
				}
			}
		}
		if (minDistSq <= MaxLavaSearch * MaxLavaSearch) {
			const int lavaProx256 = 264 - ((minDistSq * 168) / (MaxLavaSearch * MaxLavaSearch));
			target = (target * lavaProx256) >> 8;
		} else {
			target = (target * 96) >> 8;
		}
	}

	return static_cast<uint8_t>(std::clamp(target, 0, 255));
}

inline bool IsFogPassableTile(Point tile)
{
	if (!InDungeonBounds(tile))
		return false;
	return gFogTilePassable[tile.x][tile.y];
}

inline bool IsSolidBackWallTile(int tx, int ty)
{
	if (tx < 0 || tx >= MAXDUNX || ty < 0 || ty >= MAXDUNY)
		return false;
	if (gFogTilePassable[tx][ty])
		return false;
	const uint16_t piece = dPiece[tx][ty];
	if (piece == 0 || !TileHasAny(piece, TileProperties::Solid))
		return false;
	const MICROS &micros = DPieceMicros[piece];
	return (micros.mt[2] != 0 || micros.mt[3] != 0 || micros.mt[4] != 0 || micros.mt[5] != 0);
}

/**
 * Live 20 Hz passability refresh around active players so opening/closing dungeon doors
 * smoothly lets mist spill across thresholds without leaving permanent rectangular holes.
 */
void RefreshLocalFogPassability(const LevelFogConfig &cfg)
{
	auto refreshAroundCenter = [&](Point center) {
		constexpr int ScanRadius = 9;
		const int minX = std::max(1, center.x - ScanRadius);
		const int maxX = std::min(MAXDUNX - 2, center.x + ScanRadius);
		const int minY = std::max(1, center.y - ScanRadius);
		const int maxY = std::min(MAXDUNY - 2, center.y + ScanRadius);

		for (int x = minX; x <= maxX; x++) {
			for (int y = minY; y <= maxY; y++) {
				const bool newBase = ComputeFogPassableTile({ x, y });
				if (newBase == gFogBasePassable[x][y])
					continue;

				gFogBasePassable[x][y] = newBase;

				for (int rx = std::max(0, x - 1); rx <= std::min(MAXDUNX - 1, x + 1); rx++) {
					for (int ry = std::max(0, y - 1); ry <= std::min(MAXDUNY - 1, y + 1); ry++) {
						const bool wasPass = gFogTilePassable[rx][ry];
						const bool nowPass = ComputeDerivedTilePassable(rx, ry);
						gFogTilePassable[rx][ry] = nowPass;
						const uint8_t newTarget = ComputeTileTargetDensity(rx, ry, cfg, gLevelSeedHash, gLevelHasCavesLava);
						gFogTileTargetDensity[rx][ry] = newTarget;

						if (!wasPass && nowPass) {
							const uint8_t seedDens = static_cast<uint8_t>(newTarget / 3U);
							for (int hx = rx * 2; hx <= std::min(HalfGridW - 1, rx * 2 + 2); hx++) {
								for (int hy = ry * 2; hy <= std::min(HalfGridH - 1, ry * 2 + 2); hy++) {
									gFogHalfGrid[hx][hy].density = std::max(gFogHalfGrid[hx][hy].density, seedDens);
								}
							}
						}
					}
				}

				for (int vx = std::max(0, x - 1); vx <= std::min(MAXDUNX, x + 2); vx++) {
					for (int vy = std::max(0, y - 1); vy <= std::min(MAXDUNY, y + 2); vy++) {
						gFogVertexWallFade[vx][vy] = ComputeVertexWallFade(vx, vy);
					}
				}
			}
		}
	};

	bool refreshedAnyPlayer = false;
	for (const Player &player : Players) {
		if (!player.plractive || !player.isOnActiveLevel())
			continue;
		refreshAroundCenter(player.position.tile);
		refreshedAnyPlayer = true;
	}
	if (!refreshedAnyPlayer && InDungeonBounds(ViewPosition)) {
		refreshAroundCenter(ViewPosition);
	}
}

void CarveHalfTileEntityWake(Point tile, Displacement subTileOffset, int carveStrength, int pushVx, int pushVy)
{
	if (!InDungeonBounds(tile))
		return;

	const int offX = std::clamp(subTileOffset.deltaX, -48, 48);
	const int offY = std::clamp(subTileOffset.deltaY, -24, 24);
	// Matches scrollrt.cpp isometric axes: tx++ moves (+32, +16), ty++ moves (-32, +16)
	const int dHx16 = (offY * 2 + offX) / 2;
	const int dHy16 = (offY * 2 - offX) / 2;

	const int centerHx16 = (tile.x * 2 + 1) * 16 + dHx16;
	const int centerHy16 = (tile.y * 2 + 1) * 16 + dHy16;

	constexpr int Radius16 = 52;
	constexpr int RadiusSq = Radius16 * Radius16;

	const int minHx = std::max(0, (centerHx16 - Radius16) / 16);
	const int maxHx = std::min(HalfGridW - 1, (centerHx16 + Radius16 + 15) / 16);
	const int minHy = std::max(0, (centerHy16 - Radius16) / 16);
	const int maxHy = std::min(HalfGridH - 1, (centerHy16 + Radius16 + 15) / 16);

	for (int hx = minHx; hx <= maxHx; hx++) {
		const int nodeX16 = hx * 16;
		const int dx = nodeX16 - centerHx16;
		for (int hy = minHy; hy <= maxHy; hy++) {
			const int nodeY16 = hy * 16;
			const int dy = nodeY16 - centerHy16;
			const int distSq = dx * dx + dy * dy;
			if (distSq >= RadiusSq)
				continue;

			const int falloff256 = ((RadiusSq - distSq) * 256) / RadiusSq;
			const int smoothFalloff = (falloff256 * falloff256) >> 8;
			const int carve = (carveStrength * smoothFalloff) >> 8;

			FogHalfCell &cell = gFogHalfGrid[hx][hy];
			cell.density = static_cast<uint8_t>(std::max(0, static_cast<int>(cell.density) - carve));

			if ((pushVx | pushVy) != 0) {
				const int radialPushX = (dx * 16) / Radius16;
				const int radialPushY = (dy * 16) / Radius16;
				const int targetVx = ((pushVx + radialPushX) * smoothFalloff) >> 8;
				const int targetVy = ((pushVy + radialPushY) * smoothFalloff) >> 8;
				cell.velX = static_cast<int8_t>(std::clamp(static_cast<int>(cell.velX) + targetVx, -96, 96));
				cell.velY = static_cast<int8_t>(std::clamp(static_cast<int>(cell.velY) + targetVy, -96, 96));
			}
		}
	}
}

inline int LightIndexToVisibility256(int lIdx)
{
	if (lIdx >= LightsMax)
		return 0;
	if (lIdx <= 9)
		return 256;
	static constexpr int Lut[5] = { 218, 172, 120, 68, 24 };
	return Lut[std::clamp(lIdx - 10, 0, 4)];
}

/**
 * Evaluates fog weight (density * wallFade * lightVisibility), light shade index (0..14 * 256),
 * and entity wake swirl at a SHARED tile-grid vertex (vx, vy) for C0 continuity across tiles.
 */
inline void SampleSharedGridVertex(
    int vx,
    int vy,
    int &outWeight256,
    int &outLight256,
    int &outSwirlX,
    int &outSwirlY)
{
	const int cvx = std::clamp(vx, 0, MAXDUNX);
	const int cvy = std::clamp(vy, 0, MAXDUNY);
	const int wallFade = static_cast<int>(gFogVertexWallFade[cvx][cvy]);
	if (wallFade == 0) {
		outWeight256 = 0;
		outLight256 = 14 * 256;
		outSwirlX = 0;
		outSwirlY = 0;
		return;
	}

	const int hx = std::clamp(cvx * 2, 0, HalfGridW - 1);
	const int hy = std::clamp(cvy * 2, 0, HalfGridH - 1);
	const FogHalfCell &vCell = gFogHalfGrid[hx][hy];

	const int tX0 = std::clamp(vx - 1, 0, MAXDUNX - 1);
	const int tX1 = std::clamp(vx, 0, MAXDUNX - 1);
	const int tY0 = std::clamp(vy - 1, 0, MAXDUNY - 1);
	const int tY1 = std::clamp(vy, 0, MAXDUNY - 1);

	const int l00 = dLight[tX0][tY0];
	const int l10 = dLight[tX1][tY0];
	const int l01 = dLight[tX0][tY1];
	const int l11 = dLight[tX1][tY1];

	const int avgVis = (LightIndexToVisibility256(l00) + LightIndexToVisibility256(l10)
	                       + LightIndexToVisibility256(l01) + LightIndexToVisibility256(l11))
	    >> 2;
	const int avgLight = (std::clamp(l00, 0, 14) + std::clamp(l10, 0, 14)
	                         + std::clamp(l01, 0, 14) + std::clamp(l11, 0, 14))
	    << 6; // * 256 / 4

	outWeight256 = (((static_cast<int>(vCell.density) * wallFade) >> 8) * avgVis) >> 8;
	outLight256 = avgLight;
	outSwirlX = static_cast<int>(vCell.velX);
	outSwirlY = static_cast<int>(vCell.velY);
}

/**
 * Renders a subtle 5-pixel vertical mist loft along solid NW (tx - 1, ty) and NE (tx, ty - 1)
 * stone back walls that were already drawn on row i - 1. Never overlaps adjacent open floor tiles!
 */
void DrawBackWallLoftSkirt(
    const Surface &out,
    const FogSheetSet &sheets,
    const LevelFogConfig &cfg,
    int tx,
    int ty,
    int leftX,
    int topY,
    int lightIndex,
    int canopyCutoff,
    int canopyScaleRecip,
    int uvScale2A)
{
	const bool loftNW = IsSolidBackWallTile(tx - 1, ty);
	const bool loftNE = IsSolidBackWallTile(tx, ty - 1);
	if (!loftNW && !loftNE)
		return;

	const int vis256 = LightIndexToVisibility256(lightIndex);
	if (vis256 <= 16)
		return;

	const FogHalfCell &centerCell = gFogHalfGrid[std::clamp(tx * 2 + 1, 0, HalfGridW - 1)][std::clamp(ty * 2 + 1, 0, HalfGridH - 1)];
	const int baseWeight = (static_cast<int>(centerCell.density) * vis256) >> 8;
	if (baseWeight <= 24)
		return;

	constexpr int UvScale2BMain = 12;
	constexpr int UvScale2BCross = 7;
	constexpr int LoftHeightPx = 5;
	const int clipW = out.w();
	const int clipH = out.h();
	const int clampedLight = std::clamp(lightIndex, 0, 14);
	const uint8_t litCrest = gCrestByLight[clampedLight];
	const uint8_t litCore = gCoreByLight[clampedLight];

	auto drawHalfEdgeLoft = [&](int dxBegin, int dxEnd, bool isNW) {
		for (int dx = dxBegin; dx < dxEnd; dx++) {
			const int screenX = leftX + dx;
			if (screenX < 0 || screenX >= clipW)
				continue;

			// Floor diamond upper border Y for this dx:
			const int edgeDy = isNW ? (16 - (dx >> 1)) : (((dx - 32) >> 1) + 1);
			const int edgeParam256 = isNW ? ((32 - dx) * 8) : ((dx - 32) * 8);
			const int worldU = (tx << 8) + (isNW ? 0 : edgeParam256);
			const int worldV = (ty << 8) + (isNW ? edgeParam256 : 0);

			const int u2A = worldU * uvScale2A + gFrameDriftX2A;
			const int v2A = worldV * uvScale2A + gFrameDriftY2A;
			const int u2B = worldU * UvScale2BMain + worldV * UvScale2BCross + gFrameDriftX2B;
			const int v2B = worldV * UvScale2BMain - worldU * UvScale2BCross + gFrameDriftY2B;

			for (int h = 1; h <= LoftHeightPx; h++) {
				const int screenY = topY + edgeDy - h;
				if (screenY < 0 || screenY >= clipH)
					continue;

				const int liftUv = h * 96;
				const int sum2 = SampleLutBilinear(sheets.canopyA, u2A - liftUv, v2A - liftUv)
				    + SampleLutBilinear(sheets.canopyB, u2B - liftUv, v2B - liftUv);
				const int raw2 = gFogCanopyCurveLut[std::min(255, sum2)];
				if (raw2 <= canopyCutoff + 8)
					continue;

				uint8_t &dstPx = out[{ screenX, screenY }];
				if (leveltype == DTYPE_CAVES && dstPx >= 1 && dstPx <= 31)
					continue;

				const int norm2 = std::min(255, ((raw2 - canopyCutoff) * canopyScaleRecip) >> 8);
				const int verticalTaper = ((LoftHeightPx + 1 - h) * 38); // ~75% at h=1 -> 15% at h=5
				const int loftAlpha = ((((norm2 * baseWeight) >> 8) * verticalTaper) >> 8) + Bayer4x4[screenY & 3][screenX & 3];
				if (loftAlpha > 64 && cfg.maxBlendTier >= 1) {
					dstPx = Blend12(litCrest, dstPx);
				} else if (loftAlpha > 20) {
					dstPx = Blend6(litCore, dstPx);
				}
			}
		}
	};

	if (loftNW) {
		drawHalfEdgeLoft(0, 32, true);
	}
	if (loftNE) {
		drawHalfEdgeLoft(32, 64, false);
	}
}

// ============================================================================
// Caves Boiling Lava Bubbles (Rendered Below Ground Fog + 15-Tile Smooth Audio)
// ============================================================================

struct LavaBubble {
	bool active;
	Point tile;
	int8_t offsetX;
	int8_t offsetY;
	bool snappedToLava;
	uint8_t swellTicks;
	uint8_t burstTicks;
	uint8_t rippleTicks;
	uint8_t age;
	uint8_t maxRadX;
	uint8_t maxRadY;
	uint8_t seed;
};

constexpr size_t MaxLavaBubbles = 36;
std::array<LavaBubble, MaxLavaBubbles> gLavaBubbles;
std::array<std::array<uint8_t, MAXDUNY>, MAXDUNX> gBubbleCountOnTile;
CosmeticPrng gLavaBubbleRng;
int gLastLavaBubbleMillibel = INT32_MIN;
bool gLastLavaWindowFocused = true;
bool gLastLavaLowPassEnabled = false;
float gLastLavaLowPassGain = 1.0F;
float gLastLavaLowPassGainHf = 1.0F;
LavaAudioOcclusionState gLavaOcclusionState {};

void ResetLavaAudioState()
{
	gLastLavaBubbleMillibel = INT32_MIN;
	gLastLavaWindowFocused = true;
	gLastLavaLowPassEnabled = false;
	gLastLavaLowPassGain = 1.0F;
	gLastLavaLowPassGainHf = 1.0F;
	gLavaOcclusionState = LavaAudioOcclusionState {};
}

inline bool IsLavaAudioTileOccluding(Point pt)
{
	if (!InDungeonBounds(pt))
		return true;
	const uint16_t piece = dPiece[pt.x][pt.y];
	if (piece == 0)
		return true;
	// Standard rock walls (BlockLight) and cave cliff/plateau edge tiles (BlockMissile).
	// Open lava rivers have neither BlockLight nor BlockMissile so sound propagates freely over open lava.
	if (TileHasAny(piece, TileProperties::BlockLight | TileProperties::BlockMissile))
		return true;
	// Elevated cave cliff overhang pieces sharing lava dPiece IDs with solid upper rock microtiles.
	if (IsCavesLavaTile(pt) && TileHasAny(piece, TileProperties::Solid)) {
		const MICROS &micros = DPieceMicros[piece];
		for (int i = 2; i < MicroTileLen; i++) {
			if (micros.mt[i] != 0)
				return true;
		}
	}
	return false;
}

bool IsLavaTileOccluded(Point listenerTile, Point lavaTile)
{
	return !LineClear([listenerTile, lavaTile](Point pt) {
		if (pt == listenerTile || pt == lavaTile)
			return true;
		return !IsLavaAudioTileOccluding(pt);
	},
	    listenerTile, lavaTile);
}

uint32_t gCachedLavaPaletteVersion = 0xFFFFFFFFU;
uint8_t gLavaCrustIdx = 1;
uint8_t gLavaBodyIdx = 10;
uint8_t gLavaRimIdx = 22;
uint8_t gLavaSpecIdx = 31;

uint32_t NextBubbleRand()
{
	return gLavaBubbleRng.nextU32();
}

/**
 * Updates live lava bubble indices from the rotated system_palette[1..31].
 */
void EnsureLiveLavaBubbleShades()
{
	if (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active()))
		return;
	if (gCachedLavaPaletteVersion == pal_surface_palette_version)
		return;
	gCachedLavaPaletteVersion = pal_surface_palette_version;

	struct IdxLum {
		uint8_t idx;
		int lum;
	};
	std::array<IdxLum, 31> entries;
	for (int i = 1; i <= 31; i++) {
		const SDL_Color &c = system_palette[i];
		entries[i - 1] = { static_cast<uint8_t>(i), static_cast<int>(c.r) * 2 + static_cast<int>(c.g) * 3 + static_cast<int>(c.b) };
	}
	std::sort(entries.begin(), entries.end(), [](const IdxLum &a, const IdxLum &b) {
		return a.lum < b.lum;
	});

	gLavaCrustIdx = entries[4].idx;
	gLavaBodyIdx = entries[15].idx;
	gLavaRimIdx = entries[24].idx;
	gLavaSpecIdx = entries[30].idx;
}

/**
 * Plays LS_LAVABUBBLES strictly on non-positional stereo direct channels (no HRTF, no 3D panning)
 * with a 15-tile hearing radius, continuous tile-cached wall/cliff occlusion (no tileDist > 4 exemption),
 * 2-tick hysteresis, smooth 300ms occlusion ramp, and direct low-pass filter muffling.
 */
void SyncLavaBubbleAudio()
{
	const bool isMenuPaused = (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active()));
	if (!gbRunGame || !gbSoundOn || isMenuPaused || leveltype != DTYPE_CAVES || setlevel) {
		if (gLastLavaBubbleMillibel != INT32_MIN) {
			StopSFX(LS_LAVABUBBLES);
			ResetLavaAudioState();
		}
		return;
	}

	const Point center = MyPlayer != nullptr ? Point(MyPlayer->position.tile) : ViewPosition;
	constexpr int MaxHearRadius = 15;
	constexpr int MaxHearRadiusSq = MaxHearRadius * MaxHearRadius;

	if (gLavaOcclusionState.cachedPlayerX != center.x
	    || gLavaOcclusionState.cachedPlayerY != center.y
	    || gLavaOcclusionState.cachedLevel != static_cast<int>(currlevel)) {
		struct LavaCandidate {
			int dSq;
			Point tile;
		};
		std::array<LavaCandidate, (MaxHearRadius * 2 + 1) * (MaxHearRadius * 2 + 1)> candidates {};
		size_t candidateCount = 0;

		const int minX = std::max(0, center.x - MaxHearRadius);
		const int maxX = std::min(MAXDUNX - 1, center.x + MaxHearRadius);
		const int minY = std::max(0, center.y - MaxHearRadius);
		const int maxY = std::min(MAXDUNY - 1, center.y + MaxHearRadius);

		for (int x = minX; x <= maxX; x++) {
			const int dx = x - center.x;
			for (int y = minY; y <= maxY; y++) {
				const int dy = y - center.y;
				const int dSq = dx * dx + dy * dy;
				if (dSq > MaxHearRadiusSq)
					continue;
				if (IsCavesLavaTile({ x, y })) {
					candidates[candidateCount++] = { dSq, { x, y } };
				}
			}
		}

		float nearestUnoccludedDist = -1.0F;
		float nearestOccludedDist = -1.0F;
		if (candidateCount > 0) {
			std::sort(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(candidateCount),
			    [](const LavaCandidate &a, const LavaCandidate &b) {
				    return a.dSq < b.dSq;
			    });
			nearestOccludedDist = std::sqrt(static_cast<float>(candidates[0].dSq));
			for (size_t i = 0; i < candidateCount; i++) {
				if (!IsLavaTileOccluded(center, candidates[i].tile)) {
					nearestUnoccludedDist = std::sqrt(static_cast<float>(candidates[i].dSq));
					break;
				}
			}
		}

		gLavaOcclusionState.cachedPlayerX = center.x;
		gLavaOcclusionState.cachedPlayerY = center.y;
		gLavaOcclusionState.cachedLevel = static_cast<int>(currlevel);
		gLavaOcclusionState.cachedHasLava = (candidateCount > 0);
		gLavaOcclusionState.cachedNearestUnoccludedDist = nearestUnoccludedDist;
		gLavaOcclusionState.cachedNearestOccludedDist = nearestOccludedDist;
	}

	const LavaAudioStepResult step = EvaluateLavaAudioOcclusionStep(
	    gLavaOcclusionState,
	    gLavaOcclusionState.cachedHasLava,
	    gLavaOcclusionState.cachedNearestUnoccludedDist,
	    gLavaOcclusionState.cachedNearestOccludedDist,
	    SDL_GetTicks());

	if (!step.shouldPlay) {
		if (gLastLavaBubbleMillibel != INT32_MIN) {
			StopSFX(LS_LAVABUBBLES);
			gLastLavaBubbleMillibel = INT32_MIN;
			gLastLavaLowPassEnabled = false;
			gLastLavaLowPassGain = 1.0F;
			gLastLavaLowPassGainHf = 1.0F;
		}
		return;
	}

	const bool isFocused = sound_is_window_focused() && diablo_is_focused();
	const bool needsVolUpdate = ShouldSyncLoopingLavaAudio(
	    effect_is_playing(LS_LAVABUBBLES),
	    gLastLavaBubbleMillibel,
	    step.volumeMillibels,
	    gLastLavaWindowFocused,
	    isFocused);
	if (needsVolUpdate) {
		PlayLoopingSFX(LS_LAVABUBBLES, step.volumeMillibels);
		gLastLavaBubbleMillibel = step.volumeMillibels;
		gLastLavaWindowFocused = isFocused;
	}

	const bool needsFilterUpdate = needsVolUpdate
	    || step.lowPassEnabled != gLastLavaLowPassEnabled
	    || std::fabs(step.lowPassGain - gLastLavaLowPassGain) >= 0.01F
	    || std::fabs(step.lowPassGainHf - gLastLavaLowPassGainHf) >= 0.01F;
	if (needsFilterUpdate) {
		SetLoopingSfxDirectLowPass(LS_LAVABUBBLES, step.lowPassEnabled, step.lowPassGain, step.lowPassGainHf);
		gLastLavaLowPassEnabled = step.lowPassEnabled;
		gLastLavaLowPassGain = step.lowPassGain;
		gLastLavaLowPassGainHf = step.lowPassGainHf;
	}
}

void TrySpawnCavesLavaBubble(Point center, bool randomInitialAge)
{
	const uint32_t r = NextBubbleRand();
	const int tx = center.x - 15 + static_cast<int>(r % 31U);
	const int ty = center.y - 15 + static_cast<int>((r >> 6) % 31U);
	const Point candidate { tx, ty };
	if (!IsCavesLavaTile(candidate))
		return;

	if (gBubbleCountOnTile[tx][ty] >= 1)
		return;

	LavaBubble *freeSlot = nullptr;
	for (LavaBubble &b : gLavaBubbles) {
		if (!b.active) {
			freeSlot = &b;
			break;
		}
	}
	if (freeSlot == nullptr)
		return;

	const uint32_t r2 = NextBubbleRand();
	freeSlot->active = true;
	freeSlot->tile = candidate;
	freeSlot->offsetX = static_cast<int8_t>(-7 + static_cast<int>(r2 % 15U));
	freeSlot->offsetY = static_cast<int8_t>(-3 + static_cast<int>((r2 >> 5) % 7U));
	freeSlot->snappedToLava = false;
	freeSlot->swellTicks = static_cast<uint8_t>(60 + ((r2 >> 9) % 32U));
	freeSlot->burstTicks = static_cast<uint8_t>(14 + ((r2 >> 15) % 6U));
	freeSlot->rippleTicks = static_cast<uint8_t>(16 + ((r2 >> 18) % 8U));
	freeSlot->age = randomInitialAge ? static_cast<uint8_t>(r2 % freeSlot->swellTicks) : 0;
	freeSlot->maxRadX = static_cast<uint8_t>(7 + ((r2 >> 21) % 4U));
	freeSlot->maxRadY = static_cast<uint8_t>(std::max<int>(5, (freeSlot->maxRadX * 2 + 1) / 3));
	freeSlot->seed = static_cast<uint8_t>((r2 >> 24) & 0xFFU);
	gBubbleCountOnTile[tx][ty]++;
}

void ResetCavesLavaBubbles()
{
	StopSFX(LS_LAVABUBBLES);
	ResetLavaAudioState();
	for (LavaBubble &b : gLavaBubbles) {
		b.active = false;
	}
	for (int x = 0; x < MAXDUNX; x++) {
		for (int y = 0; y < MAXDUNY; y++) {
			gBubbleCountOnTile[x][y] = 0;
		}
	}
	gLavaBubbleRng.seed(static_cast<uint64_t>(GetFloorFogSeedHash()) ^ 0x5BF03635A341316CULL);
	gCachedLavaPaletteVersion = 0xFFFFFFFFU;

	if (leveltype == DTYPE_CAVES) {
		const Point center = MyPlayer != nullptr ? Point(MyPlayer->position.tile) : ViewPosition;
		for (int i = 0; i < 64; i++) {
			TrySpawnCavesLavaBubble(center, true);
		}
	}
}

void UpdateCavesLavaBubblesSimulation()
{
	if (leveltype != DTYPE_CAVES) {
		if (gLastLavaBubbleMillibel != INT32_MIN) {
			StopSFX(LS_LAVABUBBLES);
			ResetLavaAudioState();
		}
		return;
	}

	if (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active())) {
		if (gLastLavaBubbleMillibel != INT32_MIN) {
			StopSFX(LS_LAVABUBBLES);
			ResetLavaAudioState();
		}
		return;
	}

	const Point center = MyPlayer != nullptr ? Point(MyPlayer->position.tile) : ViewPosition;

	for (LavaBubble &b : gLavaBubbles) {
		if (!b.active)
			continue;

		b.age++;
		if (b.age >= b.swellTicks + b.burstTicks + b.rippleTicks
		    || std::abs(b.tile.x - center.x) > 20
		    || std::abs(b.tile.y - center.y) > 20) {
			if (InDungeonBounds(b.tile) && gBubbleCountOnTile[b.tile.x][b.tile.y] > 0) {
				gBubbleCountOnTile[b.tile.x][b.tile.y]--;
			}
			b.active = false;
		}
	}

	for (int attempt = 0; attempt < 3; attempt++) {
		TrySpawnCavesLavaBubble(center, false);
	}

	SyncLavaBubbleAudio();
}

inline bool IsSafeLavaFootprint(const Surface &out, int cx, int cy, int radX, int radY)
{
	const int rx = radX + 2;
	const int ry = radY + 2;
	if (cx - rx < 0 || cx + rx >= out.w() || cy - ry < 0 || cy + ry >= out.h())
		return false;

	auto isLavaPx = [&](int px, int py) {
		const uint8_t c = out[{ px, py }];
		return c >= 1 && c <= 31;
	};

	return isLavaPx(cx, cy) && isLavaPx(cx - rx, cy) && isLavaPx(cx + rx, cy)
	    && isLavaPx(cx, cy - ry) && isLavaPx(cx, cy + ry);
}

void DrawCavesLavaBubblesOnTile(const Surface &out, Point tilePosition, Point targetBufferPosition, int lightIndex)
{
	if (leveltype != DTYPE_CAVES || lightIndex >= LightsMax)
		return;
	if (!InDungeonBounds(tilePosition) || gBubbleCountOnTile[tilePosition.x][tilePosition.y] == 0)
		return;

	EnsureLiveLavaBubbleShades();

	const uint8_t crustCol = gLavaCrustIdx;
	const uint8_t bodyCol = gLavaBodyIdx;
	const uint8_t rimCol = gLavaRimIdx;
	const uint8_t specCol = gLavaSpecIdx;

	const int tileCenterX = targetBufferPosition.x + 32;
	const int tileCenterY = targetBufferPosition.y - 16;

	auto plotLavaOnly = [&](int px, int py, uint8_t col) {
		if (px < 0 || px >= out.w() || py < 0 || py >= out.h())
			return;
		uint8_t &dst = out[{ px, py }];
		if (dst >= 1 && dst <= 31) {
			dst = col;
		}
	};

	for (LavaBubble &b : gLavaBubbles) {
		if (!b.active || b.tile != tilePosition)
			continue;

		const int maxRx = static_cast<int>(b.maxRadX);
		const int maxRy = static_cast<int>(b.maxRadY);

		if (!b.snappedToLava) {
			bool foundSafeSpot = IsSafeLavaFootprint(out, tileCenterX + b.offsetX, tileCenterY + b.offsetY, maxRx, maxRy);
			if (!foundSafeSpot) {
				for (int tryIdx = 0; tryIdx < 16; tryIdx++) {
					const int candOffX = -8 + ((b.seed * 7 + tryIdx * 5) % 17);
					const int candOffY = -4 + ((b.seed * 3 + tryIdx * 3) % 9);
					if (IsSafeLavaFootprint(out, tileCenterX + candOffX, tileCenterY + candOffY, maxRx, maxRy)) {
						b.offsetX = static_cast<int8_t>(candOffX);
						b.offsetY = static_cast<int8_t>(candOffY);
						foundSafeSpot = true;
						break;
					}
				}
			}
			if (!foundSafeSpot) {
				if (gBubbleCountOnTile[tilePosition.x][tilePosition.y] > 0)
					gBubbleCountOnTile[tilePosition.x][tilePosition.y]--;
				b.active = false;
				continue;
			}
			b.snappedToLava = true;
		}

		const int cx = tileCenterX + static_cast<int>(b.offsetX);
		const int cy = tileCenterY + static_cast<int>(b.offsetY);

		if (b.age < b.swellTicks) {
			const int progress256 = (static_cast<int>(b.age) * 256) / std::max<int>(1, b.swellTicks);
			const int ease256 = 256 - (((256 - progress256) * (256 - progress256)) >> 8);
			const int rx16 = std::max(40, (maxRx * 16 * ease256 + 128) >> 8);
			const int ry16 = std::max(32, (maxRy * 16 * ease256 + 128) >> 8);
			const int rxBound = (rx16 + 15) >> 4;
			const int ryBound = (ry16 + 15) >> 4;
			const int domeLift = (6 * ease256 + 128) >> 8;

			const int rxSq256 = std::max(1, rx16 * rx16);
			const int rySq256 = std::max(1, ry16 * ry16);

			for (int dy = -ryBound - domeLift - 1; dy <= ryBound + 1; dy++) {
				for (int dx = -rxBound - 1; dx <= rxBound + 1; dx++) {
					const int baseNorm256 = (dx * dx * 65536) / rxSq256 + (dy * dy * 65536) / rySq256;
					if (baseNorm256 >= 196 && baseNorm256 <= 284 && dy >= -1) {
						plotLavaOnly(cx + dx, cy + dy, crustCol);
					}

					const int domeDy = dy + domeLift;
					const int domeNorm256 = (dx * dx * 65536) / rxSq256 + (domeDy * domeDy * 65536) / rySq256;
					if (domeNorm256 > 256)
						continue;

					const int specDx16 = dx * 16 + std::max(16, rx16 / 3);
					const int specDy16 = domeDy * 16 + std::max(16, ry16 / 3);
					const int specNorm256 = (specDx16 * specDx16 * 256) / rxSq256 + (specDy16 * specDy16 * 256) / rySq256;

					uint8_t col = bodyCol;
					if (domeNorm256 >= 196) {
						col = crustCol;
					} else if (specNorm256 <= 44) {
						col = specCol;
					} else if (specNorm256 <= 118) {
						col = rimCol;
					}
					plotLavaOnly(cx + dx, cy + dy, col);
				}
			}
		} else if (b.age < b.swellTicks + b.burstTicks) {
			const int burstAge = static_cast<int>(b.age - b.swellTicks);
			const int burst256 = (burstAge * 256) / std::max<int>(1, b.burstTicks);
			const int rx16 = maxRx * 16 + ((burst256 * 48) >> 8);
			const int ry16 = maxRy * 16 + ((burst256 * 28) >> 8);
			const int rxBound = (rx16 + 15) >> 4;
			const int ryBound = (ry16 + 15) >> 4;
			const int rxSq256 = std::max(1, rx16 * rx16);
			const int rySq256 = std::max(1, ry16 * ry16);

			for (int dy = -ryBound - 1; dy <= ryBound + 1; dy++) {
				for (int dx = -rxBound - 1; dx <= rxBound + 1; dx++) {
					const int norm256 = (dx * dx * 65536) / rxSq256 + (dy * dy * 65536) / rySq256;
					if (norm256 < 115 || norm256 > 264)
						continue;

					const int angleHash = ((dx * 7 + dy * 13 + static_cast<int>(b.seed)) & 7);
					if (burst256 > 140 && angleHash < 2)
						continue;

					const uint8_t col = (norm256 >= 170 && norm256 <= 225)
					    ? ((angleHash == 3) ? specCol : rimCol)
					    : bodyCol;
					plotLavaOnly(cx + dx, cy + dy, col);
				}
			}
		} else {
			const int rippleAge = static_cast<int>(b.age - b.swellTicks - b.burstTicks);
			const int ripple256 = (rippleAge * 256) / std::max<int>(1, b.rippleTicks);
			const int rx16 = (maxRx + 3) * 16 + ((ripple256 * 40) >> 8);
			const int ry16 = (maxRy + 2) * 16 + ((ripple256 * 24) >> 8);
			const int rxBound = (rx16 + 15) >> 4;
			const int ryBound = (ry16 + 15) >> 4;
			const int rxSq256 = std::max(1, rx16 * rx16);
			const int rySq256 = std::max(1, ry16 * ry16);

			for (int dy = -ryBound; dy <= ryBound; dy++) {
				for (int dx = -rxBound; dx <= rxBound; dx++) {
					const int norm256 = (dx * dx * 65536) / rxSq256 + (dy * dy * 65536) / rySq256;
					if (norm256 >= 185 && norm256 <= 256) {
						plotLavaOnly(cx + dx, cy + dy, (ripple256 < 128) ? bodyCol : crustCol);
					}
				}
			}
		}
	}
}

} // namespace

bool IsGroundFogEnabled()
{
	return false;
}

void ResetGroundFogLevel()
{
	if (!IsGroundFogEnabled()) {
		gLevelHasFog = false;
		gLevelHasCavesLava = false;
		if (leveltype == DTYPE_CAVES) {
			for (int x = 0; x < MAXDUNX; x++) {
				for (int y = 0; y < MAXDUNY; y++) {
					if (IsCavesLavaTile({ x, y })) {
						gLevelHasCavesLava = true;
						break;
					}
				}
				if (gLevelHasCavesLava)
					break;
			}
		}
		for (int x = 0; x < MAXDUNX; x++) {
			for (int y = 0; y < MAXDUNY; y++) {
				gFogTileTargetDensity[x][y] = 0;
			}
		}
		for (int hx = 0; hx < HalfGridW; hx++) {
			for (int hy = 0; hy < HalfGridH; hy++) {
				gFogHalfGrid[hx][hy] = { 0, 0, 0 };
			}
		}
		ResetCavesLavaBubbles();
		return;
	}

	EnsureFogNoiseInitialized();
	gLastFogSheetDtype = DTYPE_NONE;
	gCachedShadeDtype = DTYPE_NONE;
	gFogClock.reset(SDL_GetTicks());
	gLastFramePreparedWallTick = 0;
	gLevelSeedHash = GetFloorFogSeedHash();
	gLevelHasCavesLava = false;

	for (int x = 0; x < MAXDUNX; x++) {
		for (int y = 0; y < MAXDUNY; y++) {
			gFogBasePassable[x][y] = ComputeFogPassableTile({ x, y });
			if (leveltype == DTYPE_CAVES && IsCavesLavaTile({ x, y })) {
				gLevelHasCavesLava = true;
			}
		}
	}
	for (int x = 0; x < MAXDUNX; x++) {
		for (int y = 0; y < MAXDUNY; y++) {
			gFogTilePassable[x][y] = ComputeDerivedTilePassable(x, y);
		}
	}

	for (int vx = 0; vx <= MAXDUNX; vx++) {
		for (int vy = 0; vy <= MAXDUNY; vy++) {
			gFogVertexWallFade[vx][vy] = ComputeVertexWallFade(vx, vy);
		}
	}

	const LevelFogConfig cfg = GetLevelFogConfig();
	if (!cfg.enabled || leveltype == DTYPE_TOWN || setlevel) {
		gLevelHasFog = false;
		for (int x = 0; x < MAXDUNX; x++) {
			for (int y = 0; y < MAXDUNY; y++) {
				gFogTileTargetDensity[x][y] = 0;
			}
		}
		for (int hx = 0; hx < HalfGridW; hx++) {
			for (int hy = 0; hy < HalfGridH; hy++) {
				gFogHalfGrid[hx][hy] = { 0, 0, 0 };
			}
		}
		ResetCavesLavaBubbles();
		return;
	}

	EnsureBiomeShadeTables(cfg);

	const uint32_t roll = gLevelSeedHash % 100U;
	gLevelHasFog = (roll < cfg.spawnChancePercent);

	for (int x = 0; x < MAXDUNX; x++) {
		for (int y = 0; y < MAXDUNY; y++) {
			gFogTileTargetDensity[x][y] = gLevelHasFog
			    ? ComputeTileTargetDensity(x, y, cfg, gLevelSeedHash, gLevelHasCavesLava)
			    : 0;
		}
	}

	for (int hx = 0; hx < HalfGridW; hx++) {
		const int tx = std::clamp(hx / 2, 0, MAXDUNX - 1);
		for (int hy = 0; hy < HalfGridH; hy++) {
			const int ty = std::clamp(hy / 2, 0, MAXDUNY - 1);
			gFogHalfGrid[hx][hy] = { gFogTileTargetDensity[tx][ty], 0, 0 };
		}
	}

	if (gLevelHasFog) {
		UpdateFogFrameDriftAndSheets(cfg, /*forceFullRebuild=*/true);
	}
	ResetCavesLavaBubbles();
}

void UpdateGroundFogFrame()
{
	if (!IsGroundFogEnabled())
		return;

	const uint32_t nowTick = SDL_GetTicks();
	gLastFramePreparedWallTick = nowTick;

	const bool isMenuPaused = (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active()));
	gFogClock.advance(nowTick, isMenuPaused);

	if (!*sgOptions.Graphics.groundFog || !gLevelHasFog || leveltype == DTYPE_TOWN || setlevel)
		return;

	const LevelFogConfig cfg = GetLevelFogConfig();
	if (!cfg.enabled)
		return;

	EnsureFogNoiseInitialized();
	EnsureBiomeShadeTables(cfg);
	UpdateFogFrameDriftAndSheets(cfg, /*forceFullRebuild=*/false);
}

void UpdateGroundFogSimulation()
{
	UpdateCavesLavaBubblesSimulation();

	if (!IsGroundFogEnabled() || !*sgOptions.Graphics.groundFog || !gLevelHasFog)
		return;

	const LevelFogConfig cfg = GetLevelFogConfig();
	if (!cfg.enabled || leveltype == DTYPE_TOWN || setlevel)
		return;

	RefreshLocalFogPassability(cfg);

	for (int hx = 0; hx < HalfGridW; hx++) {
		const int tx = std::clamp(hx / 2, 0, MAXDUNX - 1);
		for (int hy = 0; hy < HalfGridH; hy++) {
			const int ty = std::clamp(hy / 2, 0, MAXDUNY - 1);
			FogHalfCell &cell = gFogHalfGrid[hx][hy];
			if (!gFogTilePassable[tx][ty]) {
				cell = { 0, 0, 0 };
				continue;
			}

			const uint8_t target = gFogTileTargetDensity[tx][ty];
			if (cell.density < target) {
				const int step = (cell.density < 110) ? 1 : 2;
				cell.density = static_cast<uint8_t>(std::min<int>(target, static_cast<int>(cell.density) + step));
			} else if (cell.density > target) {
				cell.density = static_cast<uint8_t>(std::max<int>(target, static_cast<int>(cell.density) - 2));
			}
			cell.velX = static_cast<int8_t>((static_cast<int>(cell.velX) * 7) / 8);
			cell.velY = static_cast<int8_t>((static_cast<int>(cell.velY) * 7) / 8);
		}
	}

	for (const Player &player : Players) {
		if (!player.plractive || !player.isOnActiveLevel())
			continue;

		const Point pos = player.position.tile;
		const Point fut = player.position.future;
		const bool isMoving = (fut != pos) || player.isWalking();
		const bool isSwinging = (player._pmode == PM_ATTACK || player._pmode == PM_RATTACK || player._pmode == PM_SPELL);
		const Displacement subOff = player.isWalking()
		    ? GetOffsetForWalking(player.AnimInfo, player._pdir)
		    : Displacement { 0, 0 };

		if (!isMoving && !isSwinging) {
			// Gentle ankle warmth pocket around a standing player so mist curls around boots without burying 100%
			CarveHalfTileEntityWake(pos, { 0, 0 }, 24, 0, 0);
			continue;
		}

		const int dirX = std::clamp(fut.x - pos.x, -1, 1);
		const int dirY = std::clamp(fut.y - pos.y, -1, 1);
		const int pushVx = -dirX * 34 + dirY * 12;
		const int pushVy = -dirY * 34 - dirX * 12;
		const int carve = isMoving ? 148 : 125;

		CarveHalfTileEntityWake(pos, subOff, carve, pushVx, pushVy);
		if (isMoving && fut != pos && InDungeonBounds(fut) && IsFogPassableTile(fut)) {
			CarveHalfTileEntityWake(fut, { 0, 0 }, 96, pushVx, pushVy);
		}
	}

	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		const Monster &monster = Monsters[ActiveMonsters[i]];
		if (monster.isInvalid || monster.hitPoints <= 0)
			continue;

		const Point pos = monster.position.tile;
		const Point fut = monster.position.future;
		const bool isMoving = (fut != pos) || monster.isWalking();
		if (!isMoving && monster.mode != MonsterMode::MeleeAttack && monster.mode != MonsterMode::SpecialMeleeAttack)
			continue;

		Displacement subOff = { 0, 0 };
		if (monster.isWalking()) {
			subOff = GetOffsetForWalking(monster.animInfo, monster.direction);
			if (monster.mode == MonsterMode::MoveSideways && monster.direction == Direction::West) {
				subOff -= Displacement { 64, 0 };
			}
		}

		const int dirX = std::clamp(fut.x - pos.x, -1, 1);
		const int dirY = std::clamp(fut.y - pos.y, -1, 1);
		const int carve = isMoving ? 132 : 92;

		CarveHalfTileEntityWake(pos, subOff, carve, -dirX * 26, -dirY * 26);
		if (isMoving && fut != pos && InDungeonBounds(fut) && IsFogPassableTile(fut)) {
			CarveHalfTileEntityWake(fut, { 0, 0 }, 84, -dirX * 26, -dirY * 26);
		}
	}

	for (const Missile &missile : Missiles) {
		if (missile._miDelFlag)
			continue;

		const Point pos = missile.position.tile;
		const int pushVx = std::clamp(-missile.position.velocity.deltaX / 512, -48, 48);
		const int pushVy = std::clamp(-missile.position.velocity.deltaY / 512, -48, 48);
		CarveHalfTileEntityWake(pos, missile.position.offset, 155, pushVx, pushVy);
	}
}

static void DrawGroundFogTileSpan(const Surface &out, Point tilePosition, Point targetBufferPosition, int lightIndex, int dyMin, int dyMax)
{
	if (!IsGroundFogEnabled() || !*sgOptions.Graphics.groundFog || !gLevelHasFog)
		return;

	if (!InDungeonBounds(tilePosition) || lightIndex >= LightsMax)
		return;

	const int tx = tilePosition.x;
	const int ty = tilePosition.y;
	if (!gFogTilePassable[tx][ty])
		return;

	const LevelFogConfig cfg = GetLevelFogConfig();
	if (!cfg.enabled)
		return;

	EnsureFogNoiseInitialized();
	EnsureBiomeShadeTables(cfg);
	if (leveltype == DTYPE_CAVES) {
		EnsureLiveLavaBubbleShades();
	}

	if (gLastFogSheetDtype != leveltype || gLastFramePreparedWallTick == 0) {
		UpdateGroundFogFrame();
	}

	const FogSheetSet &sheets = gFogSheets[gFrontSheetIdx];

	// Evaluate fog weight, light index, and swirl at the 4 SHARED tile-grid vertices:
	//   (tx, ty) = Top, (tx + 1, ty) = Right, (tx, ty + 1) = Left, (tx + 1, ty + 1) = Bottom.
	int w00 = 0, l00 = 0, sx00 = 0, sy00 = 0;
	int w10 = 0, l10 = 0, sx10 = 0, sy10 = 0;
	int w01 = 0, l01 = 0, sx01 = 0, sy01 = 0;
	int w11 = 0, l11 = 0, sx11 = 0, sy11 = 0;

	SampleSharedGridVertex(tx, ty, w00, l00, sx00, sy00);
	SampleSharedGridVertex(tx + 1, ty, w10, l10, sx10, sy10);
	SampleSharedGridVertex(tx, ty + 1, w01, l01, sx01, sy01);
	SampleSharedGridVertex(tx + 1, ty + 1, w11, l11, sx11, sy11);

	const int floorCutoff = static_cast<int>(cfg.intensityCutoff) + gCachedPulseOffset;
	const int canopyCutoff = static_cast<int>(cfg.intensityCutoff) + 22 + gCachedPulseOffset;
	const int floorScaleRecip = (256 * 256) / std::max(64, 255 - floorCutoff);
	const int canopyScaleRecip = (256 * 256) / std::max(64, 255 - canopyCutoff);
	const int uvScale2A = std::max(15, (static_cast<int>(cfg.uvScale) * 19) / 44);

	const int topY = targetBufferPosition.y - 31;
	const int leftX = targetBufferPosition.x;

	// Subtle 5-px vertical mist loft along solid NW/NE stone back walls (zero floor overlap)
	DrawBackWallLoftSkirt(out, sheets, cfg, tx, ty, leftX, topY, lightIndex, canopyCutoff, canopyScaleRecip, uvScale2A);

	if ((w00 | w10 | w01 | w11) <= 4)
		return;

	// Convert vertex wake velocities into 24.8 UV swirl offsets for C0-continuous scanline interpolation
	const int vsx00 = sx00 * 48;
	const int vsx10 = sx10 * 48;
	const int vsx01 = sx01 * 48;
	const int vsx11 = sx11 * 48;
	const int vsy00 = sy00 * 48;
	const int vsy10 = sy10 * 48;
	const int vsy01 = sy01 * 48;
	const int vsy11 = sy11 * 48;

	constexpr int UvScale1A = 23;
	constexpr int UvScale1BMain = 15;
	constexpr int UvScale1BCross = 8;
	constexpr int UvScale2BMain = 12;
	constexpr int UvScale2BCross = 7;
	const int gradOff2A = 4 * uvScale2A;
	constexpr int GradOff2BU = 4 * (UvScale2BMain + UvScale2BCross);
	constexpr int GradOff2BV = 4 * (UvScale2BMain - UvScale2BCross);

	const int clipW = out.w();
	const int clipH = out.h();

	auto evalBilinear256 = [](int c00, int c10, int c01, int c11, int u256, int v256) -> int {
		const int top = (c00 << 8) + (c10 - c00) * u256;
		const int bot = (c01 << 8) + (c11 - c01) * u256;
		return (top + (((bot - top) * v256) >> 8)) >> 8;
	};

	const int clampedDyMin = std::max(1, dyMin);
	const int clampedDyMax = std::min(31, dyMax);

	// Exact disjoint isometric diamond scanline partition (dy = 1..31, 1024 pixels/tile)
	for (int dy = clampedDyMin; dy <= clampedDyMax; dy++) {
		const int screenY = topY + dy;
		if (screenY < 0 || screenY >= clipH)
			continue;

		const int halfSpan = (dy <= 16) ? (dy * 2) : ((32 - dy) * 2);
		const int xStart = 32 - halfSpan;
		const int xEnd = 32 + halfSpan;
		const int spanLen = std::max(1, xEnd - xStart);
		const int relY = dy - 16;

		const int relXLeft = xStart - 32;
		const int uLeft = std::clamp((relY * 2 + relXLeft) * 4 + 128, 0, 256);
		const int vLeft = std::clamp((relY * 2 - relXLeft) * 4 + 128, 0, 256);

		const int relXRight = xEnd - 32;
		const int uRight = std::clamp((relY * 2 + relXRight) * 4 + 128, 0, 256);
		const int vRight = std::clamp((relY * 2 - relXRight) * 4 + 128, 0, 256);

		const int wLeft = evalBilinear256(w00, w10, w01, w11, uLeft, vLeft);
		const int wRight = evalBilinear256(w00, w10, w01, w11, uRight, vRight);
		if ((wLeft | wRight) <= 4)
			continue;

		const int lLeft = evalBilinear256(l00, l10, l01, l11, uLeft, vLeft);
		const int lRight = evalBilinear256(l00, l10, l01, l11, uRight, vRight);

		const int sxLeft = evalBilinear256(vsx00, vsx10, vsx01, vsx11, uLeft, vLeft);
		const int sxRight = evalBilinear256(vsx00, vsx10, vsx01, vsx11, uRight, vRight);
		const int syLeft = evalBilinear256(vsy00, vsy10, vsy01, vsy11, uLeft, vLeft);
		const int syRight = evalBilinear256(vsy00, vsy10, vsy01, vsy11, uRight, vRight);

		int wFixed = wLeft << 8;
		const int wStep = ((wRight - wLeft) << 8) / spanLen;
		int lFixed = lLeft << 8;
		const int lStep = ((lRight - lLeft) << 8) / spanLen;

		const int sxStep = (sxRight - sxLeft) / spanLen;
		const int syStep = (syRight - syLeft) / spanLen;

		const int worldU = (tx << 8) + uLeft;
		const int worldV = (ty << 8) + vLeft;

		int u1AFixed = worldU * UvScale1A + gFrameDriftX1A + sxLeft;
		int v1AFixed = worldV * UvScale1A + gFrameDriftY1A + syLeft;
		const int stepU1A = 4 * UvScale1A + sxStep;
		const int stepV1A = -4 * UvScale1A + syStep;

		int u1BFixed = worldU * UvScale1BMain + worldV * UvScale1BCross + gFrameDriftX1B - syLeft;
		int v1BFixed = worldV * UvScale1BMain - worldU * UvScale1BCross + gFrameDriftY1B + sxLeft;
		const int stepU1B = 4 * (UvScale1BMain - UvScale1BCross) - syStep;
		const int stepV1B = -4 * (UvScale1BMain + UvScale1BCross) + sxStep;

		int u2AFixed = worldU * uvScale2A + gFrameDriftX2A + (sxLeft >> 1);
		int v2AFixed = worldV * uvScale2A + gFrameDriftY2A + (syLeft >> 1);
		const int stepU2A = 4 * uvScale2A + (sxStep >> 1);
		const int stepV2A = -4 * uvScale2A + (syStep >> 1);

		int u2BFixed = worldU * UvScale2BMain + worldV * UvScale2BCross + gFrameDriftX2B - (syLeft >> 1);
		int v2BFixed = worldV * UvScale2BMain - worldU * UvScale2BCross + gFrameDriftY2B + (sxLeft >> 1);
		const int stepU2B = 4 * (UvScale2BMain - UvScale2BCross) - (syStep >> 1);
		const int stepV2B = -4 * (UvScale2BMain + UvScale2BCross) + (sxStep >> 1);

		const int8_t *bayerRow = Bayer4x4[screenY & 3];
		uint8_t *dstRow = &out[{ 0, screenY }];

		for (int dx = xStart; dx < xEnd; dx++, wFixed += wStep, lFixed += lStep,
		         u1AFixed += stepU1A, v1AFixed += stepV1A,
		         u1BFixed += stepU1B, v1BFixed += stepV1B,
		         u2AFixed += stepU2A, v2AFixed += stepV2A,
		         u2BFixed += stepU2B, v2BFixed += stepV2B) {
			const int screenX = leftX + dx;
			if (screenX < 0 || screenX >= clipW)
				continue;

			const int weight = wFixed >> 8;
			if (weight <= 6)
				continue;

			// Fast 1-tap coarse bound check (skips bare-floor pixels with zero bilinear lerps)
			const int u1A0 = (u1AFixed >> 8) & 0xFF;
			const int v1A0 = (v1AFixed >> 8) & 0xFF;
			const int u1B0 = (u1BFixed >> 8) & 0xFF;
			const int v1B0 = (v1BFixed >> 8) & 0xFF;
			const int coarse1 = sheets.floorA[v1A0][u1A0] + sheets.floorB[v1B0][u1B0];

			const int u2A0 = (u2AFixed >> 8) & 0xFF;
			const int v2A0 = (v2AFixed >> 8) & 0xFF;
			const int u2B0 = (u2BFixed >> 8) & 0xFF;
			const int v2B0 = (v2BFixed >> 8) & 0xFF;
			const int coarse2 = sheets.canopyA[v2A0][u2A0] + sheets.canopyB[v2B0][u2B0];

			const bool hasL1 = (gFogFloorCurveLut[std::min(255, coarse1 + 10)] > floorCutoff);
			const bool hasL2 = (gFogCanopyCurveLut[std::min(255, coarse2 + 10)] > canopyCutoff);
			if (!hasL1 && !hasL2)
				continue;

			uint8_t outPx = dstRow[screenX];
			// Preserve animated Caves magma indices (1..31)
			if (leveltype == DTYPE_CAVES && outPx >= 1 && outPx <= 31)
				continue;

			int rawDensity1 = 0;
			if (hasL1) {
				const int sum1 = SampleLutBilinear(sheets.floorA, u1AFixed, v1AFixed)
				    + SampleLutBilinear(sheets.floorB, u1BFixed, v1BFixed);
				rawDensity1 = gFogFloorCurveLut[std::min(255, sum1)];
			}

			int rawDensity2 = 0;
			int rawSlopeNeighbor2 = 0;
			if (hasL2) {
				const int sum2 = SampleLutBilinear(sheets.canopyA, u2AFixed, v2AFixed)
				    + SampleLutBilinear(sheets.canopyB, u2BFixed, v2BFixed);
				rawDensity2 = gFogCanopyCurveLut[std::min(255, sum2)];
				if (rawDensity2 > canopyCutoff) {
					const int gu2A = ((u2AFixed - gradOff2A) >> 8) & 0xFF;
					const int gv2A = ((v2AFixed - gradOff2A) >> 8) & 0xFF;
					const int gu2B = ((u2BFixed - GradOff2BU) >> 8) & 0xFF;
					const int gv2B = ((v2BFixed - GradOff2BV) >> 8) & 0xFF;
					const int sumUpLeft = sheets.canopyA[gv2A][gu2A] + sheets.canopyB[gv2B][gu2B];
					rawSlopeNeighbor2 = gFogCanopyCurveLut[std::min(255, sumUpLeft)];
				}
			}

			if (rawDensity1 <= floorCutoff && rawDensity2 <= canopyCutoff)
				continue;

			const int dither = bayerRow[screenX & 3];
			const int smoothLightIdx = std::clamp(((lFixed >> 8) + dither * 8) >> 8, 0, 14);
			const uint8_t litCrest = (cfg.warmEmberGlint && smoothLightIdx <= 5 && ((screenX ^ screenY) & 3) == 0)
			    ? gEmberCrestByLight[smoothLightIdx]
			    : gCrestByLight[smoothLightIdx];
			const uint8_t litCore = gCoreByLight[smoothLightIdx];
			const uint8_t litTrough = gTroughByLight[smoothLightIdx];
			const uint8_t litLowerDome = gLowerDomeByLight[smoothLightIdx];

			// Pass 1: Layer 1 (Low Ground-Hugging Vapor Bed — strictly <= Blend19)
			if (rawDensity1 > floorCutoff) {
				const int norm1 = std::min(255, ((rawDensity1 - floorCutoff) * floorScaleRecip) >> 8);
				const int smooth1 = (norm1 * (384 - norm1)) >> 8;
				const int alpha1 = (((smooth1 * weight) >> 8) * 168 >> 8) + dither;
				if (alpha1 > 18) {
					const uint8_t shade1 = (norm1 + dither * 3 > 148) ? litCore : litTrough;
					outPx = ApplyVaporFogBlend(shade1, outPx, alpha1, 0);
				}
			}

			// Pass 2: Layer 2 (Internal 3D Self-Shaded Vapor Billows — zero black blotches)
			if (rawDensity2 > canopyCutoff) {
				const int norm2 = std::min(255, ((rawDensity2 - canopyCutoff) * canopyScaleRecip) >> 8);
				const int smooth2 = (norm2 * (384 - norm2)) >> 8;
				const int alpha2 = ((((smooth2 * 196) >> 8) + 14) * weight >> 8) + dither;
				if (alpha2 > 18) {
					const int slope = (rawDensity2 - rawSlopeNeighbor2);
					uint8_t shade2;
					if (slope + dither > 18 || norm2 + dither * 2 > 168) {
						shade2 = litCrest;
					} else if (slope + dither >= -22) {
						shade2 = litCore;
					} else {
						shade2 = litLowerDome;
					}
					outPx = ApplyVaporFogBlend(shade2, outPx, alpha2, cfg.maxBlendTier);
				}
			}

			dstRow[screenX] = outPx;
		}
	}
}

void DrawGroundFogTileBase(const Surface &out, Point tilePosition, Point targetBufferPosition, int lightIndex)
{
	if (leveltype == DTYPE_CAVES) {
		DrawCavesLavaBubblesOnTile(out, tilePosition, targetBufferPosition, lightIndex);
	}
	DrawGroundFogTileSpan(out, tilePosition, targetBufferPosition, lightIndex, 1, 31);
}

void DrawGroundFogEntitySubmersion(
    const Surface &out,
    Point tilePosition,
    Point targetBufferPosition,
    int lightIndex,
    Displacement spriteOffset)
{
	if (!IsGroundFogEnabled() || !*sgOptions.Graphics.groundFog || !gLevelHasFog || leveltype == DTYPE_TOWN || setlevel)
		return;
	if (!InDungeonBounds(tilePosition) || lightIndex >= LightsMax)
		return;

	const int tx = tilePosition.x;
	const int ty = tilePosition.y;
	if (!gFogTilePassable[tx][ty])
		return;

	const int vis256 = LightIndexToVisibility256(lightIndex);
	if (vis256 <= 16)
		return;

	const FogHalfCell &centerCell = gFogHalfGrid[std::clamp(tx * 2 + 1, 0, HalfGridW - 1)][std::clamp(ty * 2 + 1, 0, HalfGridH - 1)];
	// When an entity is actively walking/attacking and parting a wake, let them step cleanly out of the mist
	if (centerCell.density < 88)
		return;

	const LevelFogConfig cfg = GetLevelFogConfig();
	if (!cfg.enabled)
		return;

	EnsureFogNoiseInitialized();
	EnsureBiomeShadeTables(cfg);

	const FogSheetSet &sheets = gFogSheets[gFrontSheetIdx];
	constexpr int UvScale1A = 23;
	constexpr int UvScale1BMain = 15;
	constexpr int UvScale1BCross = 8;
	const int worldU = (tx << 8) + 128;
	const int worldV = (ty << 8) + 128;
	const int u1A = ((worldU * UvScale1A + gFrameDriftX1A) >> 8) & 0xFF;
	const int v1A = ((worldV * UvScale1A + gFrameDriftY1A) >> 8) & 0xFF;
	const int u1B = ((worldU * UvScale1BMain + worldV * UvScale1BCross + gFrameDriftX1B) >> 8) & 0xFF;
	const int v1B = ((worldV * UvScale1BMain - worldU * UvScale1BCross + gFrameDriftY1B) >> 8) & 0xFF;
	const int localFloorRaw = gFogFloorCurveLut[std::min(255, sheets.floorA[v1A][u1A] + sheets.floorB[v1B][u1B])];
	const int floorCutoff = static_cast<int>(cfg.intensityCutoff) + gCachedPulseOffset;
	if (localFloorRaw <= floorCutoff + 4)
		return;

	const int clampedLight = std::clamp(lightIndex, 0, 14);
	const uint8_t litCrest = gCrestByLight[clampedLight];
	const uint8_t litCore = gCoreByLight[clampedLight];

	// Soft 36x14 ankle/base ellipse nestled around grounded boots, barrels, chests, corpses & torches
	constexpr int Rx = 18;
	constexpr int Ry = 7;
	constexpr int InvRxSq256 = (256 * 256) / (Rx * Rx);
	constexpr int InvRySq256 = (256 * 256) / (Ry * Ry);

	const int cx = targetBufferPosition.x + 32 + spriteOffset.deltaX;
	const int cy = targetBufferPosition.y - 11 + spriteOffset.deltaY;
	const int clipW = out.w();
	const int clipH = out.h();

	const int yMin = std::max(0, cy - Ry);
	const int yMax = std::min(clipH - 1, cy + Ry);
	const int xMin = std::max(0, cx - Rx);
	const int xMax = std::min(clipW - 1, cx + Rx);
	if (xMin > xMax || yMin > yMax)
		return;

	const int submersionWeight = (((static_cast<int>(centerCell.density) * vis256) >> 8)
	                                 * std::min(255, (localFloorRaw - floorCutoff) * 2))
	    >> 8;
	if (submersionWeight <= 20)
		return;

	for (int py = yMin; py <= yMax; py++) {
		const int dy = py - cy;
		const int dyNorm256 = (dy * dy * InvRySq256) >> 8;
		if (dyNorm256 >= 256)
			continue;

		// Stronger mist near grounded soles (dy > 0), feathering off smoothly by shin height (dy < 0)
		const int verticalBias256 = 168 + ((dy * 88) / Ry);
		const int8_t *bayerRow = Bayer4x4[py & 3];
		uint8_t *dstRow = &out[{ 0, py }];

		for (int px = xMin; px <= xMax; px++) {
			const int dx = px - cx;
			const int rNorm256 = ((dx * dx * InvRxSq256) >> 8) + dyNorm256;
			if (rNorm256 >= 256)
				continue;

			uint8_t &dstPx = dstRow[px];
			if (leveltype == DTYPE_CAVES && dstPx >= 1 && dstPx <= 31)
				continue;

			const int radialFalloff = 256 - rNorm256;
			const int env256 = (((radialFalloff * verticalBias256) >> 8) * submersionWeight) >> 8;
			const int alpha = env256 + bayerRow[px & 3];
			if (alpha > 118) {
				dstPx = Blend19(litCore, dstPx);
			} else if (alpha > 62) {
				dstPx = Blend12(litCore, dstPx);
			} else if (alpha > 22) {
				dstPx = Blend6(litCrest, dstPx);
			}
		}
	}
}

} // namespace devilution
