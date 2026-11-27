/**
 * @file weather.cpp
 *
 * Implementation of Tristram weather & environmental particle effects:
 * - Weighted New Game weather family roll (20% Clear, 30% Rain, 30% Snow, 20% AshStorm)
 *   locked per game session; periodic transitions only change intensity (Light <-> Heavy)
 *   or turn off/on to Clear within that locked family.
 * - Smooth 10.0s Weather <-> Clear fades and 5.0s Light <-> Heavy intensity transitions
 *   with continuous velocity, density, opacity, ground-spawn, and audio crossfading.
 * - Area-normalized particle counts, Zoom-aware sizing/kinematics, panel-shift camera guard,
 *   sparse dirty-block Layer-0 mask clearing, Wu subpixel rain streaks, world-locked wet
 *   ground & glossy puddle reflections (plus river/pond Layer-0 support), precomputed
 *   snow LUT + 3 crystal templates, smooth cyclic volcanic AshStorm + glowing ember sparks,
 *   280ms exponential lightning sparing open UI panels, and OpenAL millibel caching.
 *
 * MULTIPLAYER DETERMINISM INVARIANT:
 * Uses strictly isolated client-side cosmetic randomness (cosmetic_rng.hpp). Never calls
 * the core gameplay LCG and never mutates any gameplay, network, or save tables.
 */
#include "engine/render/weather.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <vector>

#include <SDL.h>

#include "control.h"
#include "diablo.h"
#include "effects.h"
#include "engine/backbuffer_state.hpp"
#include "engine/palette.h"
#include "engine/render/cosmetic_rng.hpp"
#include "engine/render/day_night.h"
#include "engine/sound.h"
#include "gmenu.h"
#include "levels/gendung.h"
#include "multi.h"
#include "net/realm_client.h"
#include "options.h"
#include "player.h"
#include "stores.h"
#include "utils/stdcompat/algorithm.hpp"

namespace devilution {

namespace {

constexpr size_t MaxRainDrops = 2048;
constexpr size_t LightRainDropCount = 160;
constexpr size_t HeavyRainDropCount = 420;
constexpr size_t LightSnowDropCount = 380;
constexpr size_t HeavySnowDropCount = 850;
constexpr size_t LightAshDropCount = 513;
constexpr size_t HeavyAshDropCount = 1148;

constexpr uint32_t MinDungeonTimeForWeatherChangeMs = 60000;
constexpr uint64_t ClosedRealmWeatherPeriodSeconds = 240ULL; // 4-minute synchronized UTC weather cycle
constexpr uint64_t ClosedRealmLightningWindowSeconds = 45ULL;

struct RainDrop {
	float x = 0.0F;
	float y = 0.0F;
	float speedScale = 1.0F;
	float parallaxScale = 1.0F; // 0.58 (Layer 0 far), 1.00 (Layer 1 mid), 1.65 (Layer 2 near camera)
	uint8_t length = 12;
	uint8_t layer = 0;          // 0 = far/occluded, 1 = mid, 2 = near/DoF blurred
	uint8_t colorIndex = PAL16_BLUE + 4;
};

struct StormLiveSheets {
	std::array<std::array<uint8_t, 256>, 256> riverA;
	std::array<std::array<uint8_t, 256>, 256> riverB;
	std::array<std::array<uint8_t, 256>, 256> scudA;
	std::array<std::array<uint8_t, 256>, 256> scudB;
};

constexpr int8_t WeatherBayer4x4[4][4] = {
	{ -15, 5, -11, 9 },
	{ 13, -7, 15, -3 },
	{ -9, 11, -13, 7 },
	{ 15, -5, 9, -11 },
};

bool gWeatherInitialized = false;
bool gPuddleLutInitialized = false;
bool gStormCloudLutInitialized = false;
bool gTownMistTopographyReady = false;
bool gHasGameRainRoll = false;
TownWeatherKind gSessionWeatherFamily = TownWeatherKind::Clear;
TownWeatherKind gTownWeatherKind = TownWeatherKind::Clear;
TownWeatherKind gRenderWeatherKind = TownWeatherKind::Clear;
RainMode gCurrentRainMode = RainMode::Light;
float gHeavyBlend = 0.0F;        // 0.0 = Light, 1.0 = Heavy
float gWeatherVisibility = 0.0F; // 0.0 = Clear/faded out, 1.0 = Full active precipitation
float gGroundWetness = 0.0F;     // 0.0 = Dry ground, 1.0 = Rain-soaked streets & glossy puddles
uint32_t gLastWeatherTick = 0;
uint32_t gWeatherSimTick = 0;
uint32_t gNextSinglePlayerPhaseTick = 0;

bool gInDungeon = false;
uint32_t gDungeonEnterTick = 0;
uint32_t gAccumulatedDungeonMs = 0;
CosmeticPrng gWeatherCosmeticPrng;
bool gWeatherPrngSeeded = false;
uint64_t gLastClosedRealmLightningSec = 0xFFFFFFFFFFFFFFFFULL;
uint32_t gLastSyncedGameLoops = 0xFFFFFFFFU;
uint32_t gLastClosedRealmSyncTick = 0;

bool gLightningFlashActiveOnPalette = false;
uint8_t gActiveAppliedStrength = 0;
bool gActiveFlashUiProtected = false;
uint32_t gFlashStartTick = 0;
uint32_t gFlashTotalEndTick = 0;
uint8_t gFlashPeakStrength = 0;
uint32_t gNextLightningTick = 0;
uint32_t gSecondaryFlashTick = 0;
uint8_t gPendingFlashStrength = 0;

uint32_t gCachedSnowLutPaletteVersion = 0xFFFFFFFFU;
std::array<std::array<uint8_t, 256>, 16> gSnowBlendLut;
std::array<std::array<uint8_t, 128>, 128> gTownPuddleLut;

// 2-Deck 3D Isometric Storm Cloud & River Mist LUTs + double-buffered live domain-warped sheets
std::array<std::array<uint8_t, 256>, 256> gStormRiverLutA;
std::array<std::array<uint8_t, 256>, 256> gStormRiverLutB;
std::array<std::array<uint8_t, 256>, 256> gStormScudLutA;
std::array<std::array<uint8_t, 256>, 256> gStormScudLutB;
std::array<std::array<uint8_t, 256>, 256> gStormWarpLut;
std::array<uint8_t, 256> gStormMistCurveLut;
std::array<uint8_t, 256> gStormScudCurveLut;
std::array<StormLiveSheets, 2> gStormSheets;
uint8_t gStormFrontSheetIdx = 0;
uint8_t gStormBuildSliceIdx = 0;
uint32_t gStormBuildWarpTick = 0;
uint32_t gLastStormSliceTick = 0;
bool gStormSheetsPrimed = false;

int gMistDriftX1A = 0;
int gMistDriftY1A = 0;
int gMistDriftX1B = 0;
int gMistDriftY1B = 0;
int gScudDriftX2A = 0;
int gScudDriftY2A = 0;
int gScudDriftX2B = 0;
int gScudDriftY2B = 0;

std::array<std::array<uint16_t, MAXDUNY + 1>, MAXDUNX + 1> gTownMistVertexWeight;

uint32_t gPendingThunderTick = 0;
_sfx_id gPendingThunderSfx = SFX_NONE;
int gPendingThunderVolume = 0;

enum WeatherLoopSlot : size_t {
	LoopRainLight = 0,
	LoopRainHeavy = 1,
	LoopSnowLight = 2,
	LoopSnowHeavy = 3,
	LoopAshLight = 4,
	LoopAshHeavy = 5,
	WeatherLoopCount = 6
};

constexpr std::array<_sfx_id, WeatherLoopCount> kWeatherLoopSfx = {
	LS_RAINLIGHT,
	LS_RAINHEAVY,
	LS_SNOWLIGHT,
	LS_SNOWHEAVY,
	LS_ASHSTORMLIGHT,
	LS_ASHSTORMHEAVY,
};

std::array<int, WeatherLoopCount> gLastAppliedLoopVol = {
	INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN
};

bool gHasPrevCamPos = false;
Point gCamWorldPixel { 0, 0 };
bool gPrevLeftPanelOpen = false;
bool gPrevRightPanelOpen = false;
bool gPrevZoomActive = false;
int gLastViewportW = 0;
int gLastViewportH = 0;

std::array<RainDrop, MaxRainDrops> gRainDrops;

std::vector<uint16_t> gBgRainMask;
std::vector<uint8_t> gBgRainBlockGrid;
int gBgRainMaskW = 0;
int gBgRainMaskH = 0;
int gBgRainBlockCols = 0;
int gBgRainBlockRows = 0;

inline int GetEffectiveWeatherViewportW(int rawViewW)
{
	return (*sgOptions.Graphics.zoom) ? ((rawViewW + 1) / 2) : rawViewW;
}

inline size_t GetActiveWeatherDropCount(int viewW, int viewH)
{
	if (gRenderWeatherKind == TownWeatherKind::Clear || gWeatherVisibility <= 0.001F)
		return 0;

	float lightCount = static_cast<float>(LightRainDropCount);
	float heavyCount = static_cast<float>(HeavyRainDropCount);
	if (gRenderWeatherKind == TownWeatherKind::Snow) {
		lightCount = static_cast<float>(LightSnowDropCount);
		heavyCount = static_cast<float>(HeavySnowDropCount);
	} else if (gRenderWeatherKind == TownWeatherKind::AshStorm) {
		lightCount = static_cast<float>(LightAshDropCount);
		heavyCount = static_cast<float>(HeavyAshDropCount);
	}

	const int effW = GetEffectiveWeatherViewportW(viewW);
	const float areaRatio = (static_cast<float>(effW) * static_cast<float>(viewH)) / (640.0F * 352.0F);
	const float areaScale = std::clamp(areaRatio, 0.25F, 2.25F);
	const float rawCount = (lightCount + (heavyCount - lightCount) * gHeavyBlend) * gWeatherVisibility * areaScale;
	return std::min<size_t>(MaxRainDrops, static_cast<size_t>(std::max(0.0F, rawCount)));
}

inline float GetVisibilityAlphaScale()
{
	return std::clamp(gWeatherVisibility * 1.25F, 0.0F, 1.0F);
}

inline float GetLayerBaseSlant(uint8_t layer, float heavyBlend)
{
	if (layer == 0)
		return -(0.12F + 0.05F * heavyBlend);
	if (layer == 1)
		return -(0.21F + 0.08F * heavyBlend);
	return -(0.31F + 0.10F * heavyBlend);
}

inline uint8_t Blend50(uint8_t fg, uint8_t bg)
{
	return paletteTransparencyLookup[fg][bg];
}

inline uint8_t Blend75(uint8_t fg, uint8_t bg)
{
	const uint8_t mid = paletteTransparencyLookup[fg][bg];
	return paletteTransparencyLookup[fg][mid];
}

inline uint8_t Blend25(uint8_t fg, uint8_t bg)
{
	const uint8_t mid = paletteTransparencyLookup[fg][bg];
	return paletteTransparencyLookup[bg][mid];
}

inline uint8_t Blend37(uint8_t fg, uint8_t bg)
{
	const uint8_t half = paletteTransparencyLookup[fg][bg];
	const uint8_t qtr = paletteTransparencyLookup[bg][half];
	return paletteTransparencyLookup[half][qtr];
}

inline uint8_t Blend19(uint8_t fg, uint8_t bg)
{
	const uint8_t qtr = Blend25(fg, bg);
	const uint8_t eighth = paletteTransparencyLookup[bg][qtr];
	return paletteTransparencyLookup[qtr][eighth];
}

inline uint8_t Blend12(uint8_t fg, uint8_t bg)
{
	const uint8_t qtr = Blend25(fg, bg);
	return paletteTransparencyLookup[bg][qtr];
}

inline uint8_t Blend6(uint8_t fg, uint8_t bg)
{
	const uint8_t eighth = Blend12(fg, bg);
	return paletteTransparencyLookup[bg][eighth];
}

inline void PlotBlendedWeight(const Surface &out, int x, int y, uint8_t fg, int weight64)
{
	if (weight64 < 4 || x < 0 || x >= out.w() || y < 0 || y >= out.h())
		return;
	uint8_t &px = out[{ x, y }];
	if (weight64 >= 54) {
		px = Blend75(fg, px);
	} else if (weight64 >= 42) {
		px = Blend50(fg, px);
	} else if (weight64 >= 30) {
		px = Blend37(fg, px);
	} else if (weight64 >= 20) {
		px = Blend25(fg, px);
	} else if (weight64 >= 13) {
		px = Blend19(fg, px);
	} else if (weight64 >= 7) {
		px = Blend12(fg, px);
	} else {
		px = Blend6(fg, px);
	}
}

float WeatherTileableNoise128(float fx, float fy, int periodX, int periodY, uint32_t seed)
{
	const float cellSizeX = 128.0F / static_cast<float>(periodX);
	const float cellSizeY = 128.0F / static_cast<float>(periodY);
	const float gx = fx / cellSizeX;
	const float gy = fy / cellSizeY;

	const int ix = static_cast<int>(std::floor(gx));
	const int iy = static_cast<int>(std::floor(gy));
	const float tx = gx - static_cast<float>(ix);
	const float ty = gy - static_cast<float>(iy);

	const float ux = tx * tx * (3.0F - 2.0F * tx);
	const float uy = ty * ty * (3.0F - 2.0F * ty);

	const uint32_t gx0 = static_cast<uint32_t>((ix % periodX + periodX) % periodX);
	const uint32_t gy0 = static_cast<uint32_t>((iy % periodY + periodY) % periodY);
	const uint32_t gx1 = (gx0 + 1U) % static_cast<uint32_t>(periodX);
	const uint32_t gy1 = (gy0 + 1U) % static_cast<uint32_t>(periodY);

	const float v00 = static_cast<float>(CosmeticHashLattice(gx0, gy0, seed) & 0xFFFFU) / 65535.0F;
	const float v10 = static_cast<float>(CosmeticHashLattice(gx1, gy0, seed) & 0xFFFFU) / 65535.0F;
	const float v01 = static_cast<float>(CosmeticHashLattice(gx0, gy1, seed) & 0xFFFFU) / 65535.0F;
	const float v11 = static_cast<float>(CosmeticHashLattice(gx1, gy1, seed) & 0xFFFFU) / 65535.0F;

	const float nx0 = v00 + ux * (v10 - v00);
	const float nx1 = v01 + ux * (v11 - v01);
	return nx0 + uy * (nx1 - nx0);
}

void EnsureTownPuddleLutInitialized()
{
	if (gPuddleLutInitialized)
		return;

	for (int y = 0; y < 128; y++) {
		const float fy = static_cast<float>(y);
		for (int x = 0; x < 128; x++) {
			// 2:1 horizontal-to-vertical period ratio so puddles lie naturally in isometric perspective
			const float fx = static_cast<float>(x);
			const float warpX = WeatherTileableNoise128(fx, fy, 3, 6, 411U) - 0.5F;
			const float warpY = WeatherTileableNoise128(fx, fy, 4, 8, 412U) - 0.5F;
			const float sx = fx + warpX * 18.0F;
			const float sy = fy + warpY * 11.0F;

			const float n0 = WeatherTileableNoise128(sx, sy, 2, 4, 501U);
			const float n1 = WeatherTileableNoise128(sx, sy, 4, 8, 602U);
			const float n2 = WeatherTileableNoise128(sx, sy, 8, 16, 703U);
			const float fbm = n0 * 0.52F + n1 * 0.32F + n2 * 0.16F;
			const float curved = std::clamp((fbm - 0.24F) * 1.65F, 0.0F, 1.0F);
			gTownPuddleLut[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(curved * 255.0F + 0.5F), 0, 255));
		}
	}

	gPuddleLutInitialized = true;
}

/**
 * Precomputes pure neutral snow-white lookup table gSnowBlendLut[alphaStep 0..15][bg 0..255]
 * whenever the Town palette changes, avoiding per-pixel RGB math while keeping snow
 * 100% neutral white (never pinkish-beige on brown Town dirt).
 */
void EnsureSnowBlendLutUpdated()
{
	if (gCachedSnowLutPaletteVersion == pal_surface_palette_version)
		return;
	gCachedSnowLutPaletteVersion = pal_surface_palette_version;

	for (int step = 0; step < 16; step++) {
		const int w = (step * 240) / 15;
		for (int bg = 0; bg < 256; bg++) {
			if (step == 0) {
				gSnowBlendLut[step][bg] = static_cast<uint8_t>(bg);
				continue;
			}
			const SDL_Color &c = orig_palette[bg];
			const int bgLum = (static_cast<int>(c.r) * 77 + static_cast<int>(c.g) * 150 + static_cast<int>(c.b) * 29) >> 8;
			const int targetLum = (bgLum * (256 - w) + 244 * w) >> 8;
			const int grayStep = std::clamp(14 - ((targetLum * 13 + 120) / 244), 1, 14);
			gSnowBlendLut[step][bg] = static_cast<uint8_t>(PAL16_GRAY + grayStep);
		}
	}
}

inline uint8_t LookupSnowWhitePx(uint8_t bg, int whiteWeight256)
{
	const int step = std::clamp((whiteWeight256 * 15 + 120) / 240, 0, 15);
	return gSnowBlendLut[step][bg];
}

inline void PlotSnowWhitePx(const Surface &out, int x, int y, int whiteWeight256)
{
	if (whiteWeight256 <= 8 || x < 0 || x >= out.w() || y < 0 || y >= out.h())
		return;
	uint8_t &px = out[{ x, y }];
	px = LookupSnowWhitePx(px, whiteWeight256);
}

uint32_t NextWeatherEntropy()
{
	static uint64_t sState = 0;
	if (sState == 0) {
		sState = static_cast<uint64_t>(SDL_GetPerformanceCounter())
		    ^ (static_cast<uint64_t>(SDL_GetTicks()) << 32)
		    ^ 0x9E3779B97F4A7C15ULL;
	} else {
		sState ^= static_cast<uint64_t>(SDL_GetPerformanceCounter()) * 0xBF58476D1CE4E5B9ULL;
	}
	sState += 0x9E3779B97F4A7C15ULL;
	return static_cast<uint32_t>(CosmeticSplitMix64(sState) & 0xFFFFFFFFULL);
}

inline Point CalcCameraWorldPixel(Point startTilePosition, Displacement offset)
{
	const int camX = (startTilePosition.x - startTilePosition.y) * (TILE_WIDTH / 2) - offset.deltaX;
	const int camY = (startTilePosition.x + startTilePosition.y) * (TILE_HEIGHT / 2) - offset.deltaY;
	return Point { camX, camY };
}

bool IsOutdoorWalkableGround(Point tile)
{
	if (!InDungeonBounds(tile))
		return false;
	const int piece = dPiece[tile.x][tile.y];
	if (piece <= 0)
		return false;
	if (TileHasAny(piece, TileProperties::Solid))
		return false;
	return true;
}

/**
 * Identifies flat outdoor Solid tiles in Tristram (river water, stream, bridge curbs,
 * Pepin's pond) that have NO tall wall/roof/tree microtiles in mt[4..15], allowing
 * Layer 0 precipitation and rain water ripples over water without bleeding onto roofs.
 */
bool IsTownWaterOrLowSolidTile(Point tile)
{
	if (!InDungeonBounds(tile))
		return false;
	const int piece = dPiece[tile.x][tile.y];
	if (piece <= 0 || !TileHasAny(piece, TileProperties::Solid))
		return false;

	const MICROS &micros = DPieceMicros[piece];
	if (micros.mt[0] == 0 && micros.mt[1] == 0)
		return false;
	for (int i = 4; i < MicroTileLen; ++i) {
		if (micros.mt[i] != 0)
			return false;
	}
	return true;
}

float WeatherTileableNoise256(float fx, float fy, int period, uint32_t seed)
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

inline int StormSampleLutBilinear(const std::array<std::array<uint8_t, 256>, 256> &lut, int uFixed, int vFixed)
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

void EnsureStormCloudLutInitialized()
{
	if (gStormCloudLutInitialized)
		return;

	for (int i = 0; i < 256; i++) {
		const float c = static_cast<float>(i) / 255.0F;
		const float nMist = std::clamp((c - 0.39F) * 4.6F, 0.0F, 1.0F);
		const float sMist = nMist * nMist * (3.0F - 2.0F * nMist);
		gStormMistCurveLut[i] = static_cast<uint8_t>(std::clamp(static_cast<int>(sMist * 255.0F + 0.5F), 0, 255));

		const float nScud = std::clamp((c - 0.36F) * 3.8F, 0.0F, 1.0F);
		const float sScud = nScud * nScud * (3.0F - 2.0F * nScud);
		gStormScudCurveLut[i] = static_cast<uint8_t>(std::clamp(static_cast<int>(sScud * 255.0F + 0.5F), 0, 255));
	}

	for (int y = 0; y < 256; y++) {
		const float fy = static_cast<float>(y);
		for (int x = 0; x < 256; x++) {
			const float fx = static_cast<float>(x);

			const float wxA = WeatherTileableNoise256(fx, fy, 8, 1901U);
			const float wyA = WeatherTileableNoise256(fx, fy, 10, 1902U);
			const float wxB = WeatherTileableNoise256(fx, fy, 6, 1911U);
			const float wyB = WeatherTileableNoise256(fx, fy, 9, 1912U);
			gStormWarpLut[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(wxA * 255.0F + 0.5F), 0, 255));

			// Deck 1 River Mist Sheets A (0..144) & B (0..111)
			const float rxA = fx + (wxA - 0.5F) * 20.0F;
			const float ryA = fy + (wyA - 0.5F) * 20.0F;
			const float mA = WeatherTileableNoise256(rxA, ryA, 4, 2101U) * 0.42F
			    + WeatherTileableNoise256(rxA, ryA, 9, 2202U) * 0.32F
			    + WeatherTileableNoise256(rxA, ryA, 19, 2303U) * 0.18F
			    + WeatherTileableNoise256(rxA, ryA, 33, 2404U) * 0.08F;
			gStormRiverLutA[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(mA * 144.0F + 0.5F), 0, 144));

			const float rxB = fx - (wyB - 0.5F) * 22.0F;
			const float ryB = fy + (wxB - 0.5F) * 22.0F;
			const float mB = WeatherTileableNoise256(rxB, ryB, 3, 2151U) * 0.44F
			    + WeatherTileableNoise256(rxB, ryB, 7, 2252U) * 0.30F
			    + WeatherTileableNoise256(rxB, ryB, 15, 2353U) * 0.18F
			    + WeatherTileableNoise256(rxB, ryB, 27, 2454U) * 0.08F;
			gStormRiverLutB[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(mB * 111.0F + 0.5F), 0, 111));

			// Deck 2 Overhead Storm Scud Sheets A (0..144) & B (0..111) — elongated storm ribbons & billows
			const float cxA = fx + (wyA - 0.5F) * 26.0F;
			const float cyA = fy - (wxA - 0.5F) * 18.0F;
			const float s0A = WeatherTileableNoise256(cxA, cyA, 3, 3101U);
			const float s1A = WeatherTileableNoise256(cxA, cyA, 6, 3202U);
			const float s2A = WeatherTileableNoise256(cxA, cyA, 13, 3303U);
			const float s3A = WeatherTileableNoise256(cxA, cyA, 25, 3404U);
			const float ridgeA = 1.0F - std::fabs(s1A * 2.0F - 1.0F);
			const float scudA = (s0A * 0.46F + s1A * 0.28F + s2A * 0.16F + s3A * 0.10F) * 0.78F + (ridgeA * ridgeA) * 0.22F;
			gStormScudLutA[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(scudA * 144.0F + 0.5F), 0, 144));

			const float cxB = fx - (wxB - 0.5F) * 24.0F;
			const float cyB = fy - (wyB - 0.5F) * 18.0F;
			const float s0B = WeatherTileableNoise256(cxB, cyB, 2, 3151U);
			const float s1B = WeatherTileableNoise256(cxB, cyB, 5, 3252U);
			const float s2B = WeatherTileableNoise256(cxB, cyB, 11, 3353U);
			const float s3B = WeatherTileableNoise256(cxB, cyB, 21, 3454U);
			const float scudB = s0B * 0.48F + s1B * 0.28F + s2B * 0.16F + s3B * 0.08F;
			gStormScudLutB[y][x] = static_cast<uint8_t>(std::clamp(static_cast<int>(scudB * 111.0F + 0.5F), 0, 111));
		}
	}

	gStormCloudLutInitialized = true;
}

void RebuildStormCloudSheetRows(StormLiveSheets &dst, uint32_t warpTicks, int yStart, int yEnd)
{
	const int32_t sTicks = static_cast<int32_t>(warpTicks);
	const int wOffX0 = -(sTicks / 260);
	const int wOffY0 = (sTicks / 340);
	const int wOffX1 = 53 + (sTicks / 310);
	const int wOffY1 = 97 + (sTicks / 270);
	const int wOffX2 = 113 - (sTicks / 220);
	const int wOffY2 = 161 - (sTicks / 290);

	for (int y = yStart; y < yEnd; y++) {
		const int baseV = (y << 8);
		const uint8_t *warpRow0 = gStormWarpLut[(y + wOffY0) & 0xFF].data();
		const uint8_t *warpRow1 = gStormWarpLut[(y + wOffY1) & 0xFF].data();
		const uint8_t *warpRow2 = gStormWarpLut[(y + wOffY2) & 0xFF].data();

		for (int x = 0; x < 256; x++) {
			const int baseU = (x << 8);
			const int wA = static_cast<int>(warpRow0[(x + wOffX0) & 0xFF]) - 128;
			const int wB = static_cast<int>(warpRow1[(x + wOffX1) & 0xFF]) - 128;
			const int wC = static_cast<int>(warpRow2[(x + wOffX2) & 0xFF]) - 128;

			dst.riverA[y][x] = static_cast<uint8_t>(StormSampleLutBilinear(gStormRiverLutA, baseU + wA * 9 + wC * 5, baseV + wB * 8 - wC * 4));
			dst.riverB[y][x] = static_cast<uint8_t>(StormSampleLutBilinear(gStormRiverLutB, baseU - wB * 8 + wA * 5 + (71 << 8), baseV - wC * 7 - wA * 4 + (157 << 8)));

			dst.scudA[y][x] = static_cast<uint8_t>(StormSampleLutBilinear(gStormScudLutA, baseU - wB * 12 + wC * 6 + (131 << 8), baseV + wA * 9 + wC * 5 + (83 << 8)));
			dst.scudB[y][x] = static_cast<uint8_t>(StormSampleLutBilinear(gStormScudLutB, baseU + wC * 11 - wA * 6 + (197 << 8), baseV - wB * 8 + wA * 5 + (47 << 8)));
		}
	}
}

void UpdateStormCloudSheetsAndDrift()
{
	EnsureStormCloudLutInitialized();

	const int32_t sTicks = static_cast<int32_t>(gWeatherSimTick);
	const int stormBoost = 100 + static_cast<int>(gHeavyBlend * 45.0F); // Faster storm wind in Heavy Rain

	// Deck 1: Slow creeping isometric river & valley mist
	gMistDriftX1A = ((sTicks * 9) / 16);
	gMistDriftY1A = -((sTicks * 5) / 16);
	gMistDriftX1B = ((sTicks * 7) / 16);
	gMistDriftY1B = ((sTicks * 4) / 16);

	// Deck 2: Sweeping diagonal overhead storm scud aligned with Rain wind slant
	gScudDriftX2A = ((sTicks * stormBoost) / 72);
	gScudDriftY2A = -((sTicks * stormBoost) / 165);
	gScudDriftX2B = ((sTicks * stormBoost) / 96);
	gScudDriftY2B = -((sTicks * stormBoost) / 210);

	if (!gStormSheetsPrimed) {
		gStormSheetsPrimed = true;
		gStormBuildSliceIdx = 0;
		gStormBuildWarpTick = gWeatherSimTick;
		gLastStormSliceTick = gWeatherSimTick;
		RebuildStormCloudSheetRows(gStormSheets[gStormFrontSheetIdx], gStormBuildWarpTick, 0, 256);
		return;
	}

	if ((gWeatherSimTick - gLastStormSliceTick) < 12U)
		return;
	gLastStormSliceTick = gWeatherSimTick;

	if (gStormBuildSliceIdx == 0) {
		gStormBuildWarpTick = gWeatherSimTick;
	}
	const uint8_t backIdx = static_cast<uint8_t>(gStormFrontSheetIdx ^ 1U);
	const int yStart = static_cast<int>(gStormBuildSliceIdx) * 32;
	RebuildStormCloudSheetRows(gStormSheets[backIdx], gStormBuildWarpTick, yStart, yStart + 32);
	gStormBuildSliceIdx = static_cast<uint8_t>((gStormBuildSliceIdx + 1U) & 7U);
	if (gStormBuildSliceIdx == 0) {
		gStormFrontSheetIdx = backIdx;
	}
}

void EnsureTownMistTopographyBuilt()
{
	if (gTownMistTopographyReady)
		return;
	gTownMistTopographyReady = true;

	std::array<std::array<bool, MAXDUNY>, MAXDUNX> openMistTile {};
	std::array<std::array<bool, MAXDUNY>, MAXDUNX> waterTile {};
	for (int x = 0; x < MAXDUNX; x++) {
		for (int y = 0; y < MAXDUNY; y++) {
			const Point pt { x, y };
			const bool w = IsTownWaterOrLowSolidTile(pt);
			waterTile[x][y] = w;
			openMistTile[x][y] = w || IsOutdoorWalkableGround(pt);
		}
	}

	for (int vx = 0; vx <= MAXDUNX; vx++) {
		for (int vy = 0; vy <= MAXDUNY; vy++) {
			const int x0 = std::clamp(vx - 1, 0, MAXDUNX - 1);
			const int x1 = std::clamp(vx, 0, MAXDUNX - 1);
			const int y0 = std::clamp(vy - 1, 0, MAXDUNY - 1);
			const int y1 = std::clamp(vy, 0, MAXDUNY - 1);

			const bool p00 = openMistTile[x0][y0];
			const bool p10 = openMistTile[x1][y0];
			const bool p01 = openMistTile[x0][y1];
			const bool p11 = openMistTile[x1][y1];
			const int open4 = (p00 ? 1 : 0) + (p10 ? 1 : 0) + (p01 ? 1 : 0) + (p11 ? 1 : 0);

			if (open4 <= 1 || (open4 == 2 && p00 == p11)) {
				gTownMistVertexWeight[vx][vy] = 0;
				continue;
			}

			int wallFade256 = 256;
			if (open4 == 2) {
				wallFade256 = 28; // Soft 3D wrap right along building walls & fences
			} else if (open4 == 3) {
				wallFade256 = 132;
			}

			// Measure proximity to Tristram's cold river, stream, and Pepin's pond (within 7 tiles)
			constexpr int MaxWaterSearch = 7;
			int minWaterDistSq = (MaxWaterSearch + 1) * (MaxWaterSearch + 1);
			for (int sx = std::max(0, vx - MaxWaterSearch); sx <= std::min(MAXDUNX - 1, vx + MaxWaterSearch); sx++) {
				const int dx = sx - vx;
				for (int sy = std::max(0, vy - MaxWaterSearch); sy <= std::min(MAXDUNY - 1, vy + MaxWaterSearch); sy++) {
					if (!waterTile[sx][sy])
						continue;
					const int dy = sy - vy;
					const int dSq = dx * dx + dy * dy;
					if (dSq < minWaterDistSq)
						minWaterDistSq = dSq;
				}
			}

			// Topographic mist weight: lush over river/pond (235), medium in Cathedral/Adria hollows (145),
			// and light airy storm wisps (56) across elevated central Town Square cobblestones
			int topo256 = 56;
			if (minWaterDistSq <= MaxWaterSearch * MaxWaterSearch) {
				const int waterBoost = 235 - ((minWaterDistSq * 179) / (MaxWaterSearch * MaxWaterSearch));
				topo256 = std::max(topo256, waterBoost);
			}

			// Cathedral courtyard hollow ~(25, 29) and Adria's east hollow ~(78, 76)
			const int dCathSq = (vx - 25) * (vx - 25) + (vy - 29) * (vy - 29);
			if (dCathSq < 196) {
				topo256 = std::max(topo256, 152 - ((dCathSq * 96) / 196));
			}
			const int dEastSq = (vx - 78) * (vx - 78) + (vy - 76) * (vy - 76);
			if (dEastSq < 196) {
				topo256 = std::max(topo256, 160 - ((dEastSq * 104) / 196));
			}

			gTownMistVertexWeight[vx][vy] = static_cast<uint16_t>((topo256 * wallFade256) >> 8);
		}
	}
}

void RestoreNormalTownPalette()
{
	if (!gLightningFlashActiveOnPalette)
		return;
	gLightningFlashActiveOnPalette = false;
	gActiveAppliedStrength = 0;
	gActiveFlashUiProtected = false;
	if (IsPaletteFadedIn()) {
		ComposeTownSystemPalette(0, false);
	}
}

void ApplyLightningPaletteBoost(uint8_t strength)
{
	if (!IsPaletteFadedIn())
		return;
	if (strength == 0) {
		RestoreNormalTownPalette();
		return;
	}

	const bool anyUiPanelOpen = IsLeftPanelOpen() || IsRightPanelOpen() || spselflag || stextflag != TalkID::None;
	if (gLightningFlashActiveOnPalette && gActiveAppliedStrength == strength && gActiveFlashUiProtected == anyUiPanelOpen)
		return;

	ComposeTownSystemPalette(strength, anyUiPanelOpen);
	gLightningFlashActiveOnPalette = true;
	gActiveAppliedStrength = strength;
	gActiveFlashUiProtected = anyUiPanelOpen;
}

uint8_t EvaluateLightningEnvelope(uint32_t nowTick)
{
	if (nowTick >= gFlashTotalEndTick || gFlashPeakStrength == 0)
		return 0;

	const uint32_t elapsedMs = nowTick - gFlashStartTick;
	float env = 0.0F;
	if (elapsedMs < 25U) {
		// Fast 25ms leader stroke attack
		env = static_cast<float>(elapsedMs + 4U) / 25.0F;
	} else if (elapsedMs < 70U) {
		// Jagged storm-arc plateau (85%..100%)
		const bool dip = (((elapsedMs - 25U) / 15U) == 1U);
		env = dip ? 0.85F : 1.00F;
	} else {
		// Smooth 210ms exponential decay tail
		env = std::exp(-static_cast<float>(elapsedMs - 70U) / 65.0F);
	}

	const int rawStrength = static_cast<int>(std::lround(static_cast<float>(gFlashPeakStrength) * std::clamp(env, 0.0F, 1.0F)));
	// Quantize to steps of 4 so palette_update runs at most ~12 times across the 280ms flash
	const int quantized = (rawStrength >= 4) ? ((rawStrength + 2) & ~3) : 0;
	return static_cast<uint8_t>(std::clamp(quantized, 0, 255));
}

void TriggerLightningStrike(uint32_t nowTick, uint8_t strength)
{
	gFlashStartTick = nowTick;
	gFlashTotalEndTick = nowTick + 280U;
	gFlashPeakStrength = strength;
	ApplyLightningPaletteBoost(strength);
}

uint32_t GetClosedRealmWeatherSeed()
{
	uint32_t seed = GetRealmClient().GetActiveGameSeed();
	if (seed == 0) {
		seed = sgGameInitInfo.dwSeed;
	}
	return seed;
}

uint64_t GetCurrentUtcEpochSeconds()
{
	const std::time_t now = std::time(nullptr);
	return (now > 0) ? static_cast<uint64_t>(now) : 0ULL;
}

TownWeatherKind SelectSessionWeatherFamily(uint32_t roll100)
{
	const uint32_t bucket = roll100 % 100U;
	if (bucket < 20U) {
		return TownWeatherKind::Clear;
	}
	if (bucket < 50U) {
		return TownWeatherKind::Rain;
	}
	if (bucket < 80U) {
		return TownWeatherKind::Snow;
	}
	return TownWeatherKind::AshStorm;
}

void SelectWeatherPhaseForFamily(
    TownWeatherKind family,
    uint32_t phaseRoll100,
    bool allowClear,
    TownWeatherKind &outKind,
    RainMode &outMode)
{
	if (family == TownWeatherKind::Clear) {
		outKind = TownWeatherKind::Clear;
		outMode = RainMode::Light;
		return;
	}

	const uint32_t bucket = phaseRoll100 % 100U;
	if (allowClear) {
		if (bucket < 20U) {
			outKind = TownWeatherKind::Clear;
			outMode = RainMode::Light;
		} else if (bucket < 62U) {
			outKind = family;
			outMode = RainMode::Light;
		} else {
			outKind = family;
			outMode = RainMode::Heavy;
		}
	} else {
		outKind = family;
		outMode = (bucket >= 50U) ? RainMode::Heavy : RainMode::Light;
	}
}

void EnsureWeatherCosmeticPrngSeeded()
{
	if (gWeatherPrngSeeded)
		return;
	uint64_t seedVal = 0;
	if (gbIsClosedRealm) {
		seedVal = static_cast<uint64_t>(GetClosedRealmWeatherSeed()) ^ 0x6D2B79F5A341316CULL;
	} else if (gbIsMultiplayer) {
		seedVal = static_cast<uint64_t>(glSeedTbl[0]) ^ 0x6D2B79F5A341316CULL;
	} else {
		seedVal = (static_cast<uint64_t>(NextWeatherEntropy()) << 32) | static_cast<uint64_t>(NextWeatherEntropy());
	}
	gWeatherCosmeticPrng.seed(CosmeticSplitMix64(seedVal));
	gWeatherPrngSeeded = true;
}

int NextWeatherCosmeticRnd(int maxVal)
{
	EnsureWeatherCosmeticPrngSeeded();
	return gWeatherCosmeticPrng.nextBounded(maxVal);
}

void SnapGroundWetnessToCurrentWeather()
{
	if (gTownWeatherKind == TownWeatherKind::Rain) {
		const float heavy = (gCurrentRainMode == RainMode::Heavy) ? 1.0F : 0.0F;
		gGroundWetness = 0.55F + 0.45F * heavy;
	} else {
		gGroundWetness = 0.0F;
	}
}

void SyncClosedRealmWeather(bool snapBlend)
{
	const uint64_t sessionKey = GetClosedRealmWeatherSessionKey();
	const uint64_t familyHash = CosmeticSplitMix64(sessionKey ^ 0x46414D494C59ULL);
	gSessionWeatherFamily = SelectSessionWeatherFamily(static_cast<uint32_t>(familyHash % 100ULL));

	const uint64_t timeBucket = GetCurrentUtcEpochSeconds() / ClosedRealmWeatherPeriodSeconds;
	const uint64_t phaseHash = CosmeticSplitMix64(sessionKey ^ CosmeticSplitMix64(timeBucket ^ 0x5048415345ULL));
	SelectWeatherPhaseForFamily(
	    gSessionWeatherFamily,
	    static_cast<uint32_t>(phaseHash % 100ULL),
	    /*allowClear=*/true,
	    gTownWeatherKind,
	    gCurrentRainMode);

	if (snapBlend) {
		gRenderWeatherKind = gTownWeatherKind;
		gWeatherVisibility = (gTownWeatherKind == TownWeatherKind::Clear) ? 0.0F : 1.0F;
		gHeavyBlend = (gCurrentRainMode == RainMode::Heavy) ? 1.0F : 0.0F;
		SnapGroundWetnessToCurrentWeather();
	}
	gHasGameRainRoll = true;
}

void ScheduleNextLightning(uint32_t nowTick)
{
	if (gbIsClosedRealm) {
		gNextLightningTick = 0;
		return;
	}
	gNextLightningTick = nowTick + 30000U + static_cast<uint32_t>(NextWeatherCosmeticRnd(30001));
}

void RollSessionWeatherFamily(bool snapBlend = true)
{
	if (gbIsClosedRealm) {
		SyncClosedRealmWeather(snapBlend);
		return;
	}

	gSessionWeatherFamily = SelectSessionWeatherFamily(NextWeatherEntropy() % 100U);
	SelectWeatherPhaseForFamily(
	    gSessionWeatherFamily,
	    NextWeatherEntropy() % 100U,
	    /*allowClear=*/false,
	    gTownWeatherKind,
	    gCurrentRainMode);
	gNextSinglePlayerPhaseTick = SDL_GetTicks() + static_cast<uint32_t>(ClosedRealmWeatherPeriodSeconds * 1000ULL);

	if (snapBlend) {
		gRenderWeatherKind = gTownWeatherKind;
		gWeatherVisibility = (gTownWeatherKind == TownWeatherKind::Clear) ? 0.0F : 1.0F;
		gHeavyBlend = (gCurrentRainMode == RainMode::Heavy) ? 1.0F : 0.0F;
		SnapGroundWetnessToCurrentWeather();
	}
	gHasGameRainRoll = true;
}

void RollSessionWeatherPhase(bool snapBlend = false)
{
	if (gbIsClosedRealm) {
		SyncClosedRealmWeather(snapBlend);
		return;
	}
	if (!gHasGameRainRoll) {
		RollSessionWeatherFamily(snapBlend);
		return;
	}

	SelectWeatherPhaseForFamily(
	    gSessionWeatherFamily,
	    NextWeatherEntropy() % 100U,
	    /*allowClear=*/true,
	    gTownWeatherKind,
	    gCurrentRainMode);
	gNextSinglePlayerPhaseTick = SDL_GetTicks() + static_cast<uint32_t>(ClosedRealmWeatherPeriodSeconds * 1000ULL);

	if (snapBlend) {
		gRenderWeatherKind = gTownWeatherKind;
		gWeatherVisibility = (gTownWeatherKind == TownWeatherKind::Clear) ? 0.0F : 1.0F;
		gHeavyBlend = (gCurrentRainMode == RainMode::Heavy) ? 1.0F : 0.0F;
		SnapGroundWetnessToCurrentWeather();
	}
}

void InitRainDrop(RainDrop &drop, int viewW, int viewH, bool randomY)
{
	const int effW = GetEffectiveWeatherViewportW(viewW);
	const int marginX = 144;
	drop.x = static_cast<float>(NextWeatherCosmeticRnd(std::max(1, effW + marginX * 2)) - marginX);
	if (gRenderWeatherKind == TownWeatherKind::AshStorm) {
		drop.y = static_cast<float>(NextWeatherCosmeticRnd(std::max(1, viewH)));
	} else {
		drop.y = randomY
		    ? static_cast<float>(NextWeatherCosmeticRnd(std::max(1, viewH)))
		    : -static_cast<float>(NextWeatherCosmeticRnd(64));
	}

	const int roll = NextWeatherCosmeticRnd(100);
	const int layer0Cutoff = (gRenderWeatherKind == TownWeatherKind::Rain) ? 42 : 40;
	const int layer1Cutoff = (gRenderWeatherKind == TownWeatherKind::Rain) ? 84 : 80;
	if (roll < layer0Cutoff) {
		drop.layer = 0;
		drop.parallaxScale = 0.58F;
		drop.speedScale = 0.55F + static_cast<float>(NextWeatherCosmeticRnd(18)) * 0.01F;
		drop.length = static_cast<uint8_t>(9 + NextWeatherCosmeticRnd(5));
		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_BLUE : PAL16_GRAY) + 3 + NextWeatherCosmeticRnd(2));
	} else if (roll < layer1Cutoff) {
		drop.layer = 1;
		drop.parallaxScale = 1.00F;
		drop.speedScale = 0.95F + static_cast<float>(NextWeatherCosmeticRnd(24)) * 0.01F;
		drop.length = static_cast<uint8_t>(17 + NextWeatherCosmeticRnd(8));
		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_BLUE : PAL16_GRAY) + 2 + NextWeatherCosmeticRnd(2));
	} else {
		drop.layer = 2;
		drop.parallaxScale = 1.65F;
		drop.speedScale = 1.65F + static_cast<float>(NextWeatherCosmeticRnd(50)) * 0.01F;
		drop.length = static_cast<uint8_t>(32 + NextWeatherCosmeticRnd(14));
		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_GRAY : PAL16_BLUE) + 2 + NextWeatherCosmeticRnd(2));
	}
}

void StopWeatherLoopSlot(WeatherLoopSlot slot)
{
	const size_t idx = static_cast<size_t>(slot);
	if (gLastAppliedLoopVol[idx] != INT32_MIN || effect_is_playing(kWeatherLoopSfx[idx])) {
		StopSFX(kWeatherLoopSfx[idx]);
		gLastAppliedLoopVol[idx] = INT32_MIN;
	}
}

void SetWeatherLoopSlotVolume(WeatherLoopSlot slot, int targetMillibel)
{
	const size_t idx = static_cast<size_t>(slot);
	const _sfx_id sfx = kWeatherLoopSfx[idx];
	if (!effect_is_playing(sfx) || gLastAppliedLoopVol[idx] == INT32_MIN || std::abs(targetMillibel - gLastAppliedLoopVol[idx]) >= 8) {
		PlayLoopingSFX(sfx, targetMillibel);
		gLastAppliedLoopVol[idx] = targetMillibel;
	}
}

void StopAllTownWeatherLoops()
{
	for (size_t i = 0; i < WeatherLoopCount; ++i) {
		StopWeatherLoopSlot(static_cast<WeatherLoopSlot>(i));
	}
}

void PlayCrossfadedWeatherLoops(WeatherLoopSlot lightSlot, WeatherLoopSlot heavySlot)
{
	const float vis = std::clamp(gWeatherVisibility, 0.0F, 1.0F);
	const float heavy = std::clamp(gHeavyBlend, 0.0F, 1.0F);
	const float lightGain = vis * (1.0F - heavy);
	const float heavyGain = vis * heavy;

	auto gainToMillibel = [](float gain) -> int {
		if (gain <= 0.015F)
			return -3600;
		return std::clamp(static_cast<int>(std::lround(2000.0F * std::log10(gain))), -3600, 0);
	};

	if (lightGain <= 0.02F) {
		StopWeatherLoopSlot(lightSlot);
	} else {
		SetWeatherLoopSlotVolume(lightSlot, -300 + gainToMillibel(lightGain));
	}

	if (heavyGain <= 0.02F) {
		StopWeatherLoopSlot(heavySlot);
	} else {
		SetWeatherLoopSlotVolume(heavySlot, -200 + gainToMillibel(heavyGain));
	}
}

void SyncWeatherAudio()
{
	const bool isMenuPaused = (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active()));
	const bool isFocused = sound_is_window_focused() && diablo_is_focused();
	if (!gbRunGame || !gbSoundOn || !isFocused || isMenuPaused || leveltype != DTYPE_TOWN || setlevel
	    || gRenderWeatherKind == TownWeatherKind::Clear || gWeatherVisibility <= 0.02F) {
		StopAllTownWeatherLoops();
		if (!isFocused) {
			StopSFX(LS_THUNDERA);
			StopSFX(LS_THUNDERB);
		}
		return;
	}

	if (gRenderWeatherKind == TownWeatherKind::Rain) {
		StopWeatherLoopSlot(LoopSnowLight);
		StopWeatherLoopSlot(LoopSnowHeavy);
		StopWeatherLoopSlot(LoopAshLight);
		StopWeatherLoopSlot(LoopAshHeavy);
		PlayCrossfadedWeatherLoops(LoopRainLight, LoopRainHeavy);
	} else if (gRenderWeatherKind == TownWeatherKind::Snow) {
		StopWeatherLoopSlot(LoopRainLight);
		StopWeatherLoopSlot(LoopRainHeavy);
		StopWeatherLoopSlot(LoopAshLight);
		StopWeatherLoopSlot(LoopAshHeavy);
		PlayCrossfadedWeatherLoops(LoopSnowLight, LoopSnowHeavy);
	} else {
		StopWeatherLoopSlot(LoopRainLight);
		StopWeatherLoopSlot(LoopRainHeavy);
		StopWeatherLoopSlot(LoopSnowLight);
		StopWeatherLoopSlot(LoopSnowHeavy);
		PlayCrossfadedWeatherLoops(LoopAshLight, LoopAshHeavy);
	}
}

void DrawSinglePuddleSplash(const Surface &out, Point center, uint8_t stage, uint8_t variant, int visWeight64)
{
	if (center.x < -8 || center.x >= out.w() + 8 || center.y < -6 || center.y >= out.h() + 6)
		return;

	const uint8_t specCol = static_cast<uint8_t>(PAL16_GRAY + 1 + (variant & 1));
	const uint8_t brightCol = static_cast<uint8_t>(PAL16_BLUE + 1 + (variant & 1));
	const uint8_t midCol = static_cast<uint8_t>(PAL16_BLUE + 3 + (variant & 1));
	const uint8_t ringCol = static_cast<uint8_t>(PAL16_GRAY + 3 + (variant & 1));

	auto scW = [&](int base64) -> int { return (base64 * visWeight64) >> 6; };

	switch (stage) {
	case 0:
		PlotBlendedWeight(out, center.x, center.y, specCol, scW(48));
		PlotBlendedWeight(out, center.x, center.y - 1, brightCol, scW(42));
		PlotBlendedWeight(out, center.x - 1, center.y, brightCol, scW(32));
		PlotBlendedWeight(out, center.x + 1, center.y, brightCol, scW(32));
		break;
	case 1: {
		PlotBlendedWeight(out, center.x - 2, center.y - 1, specCol, scW(42));
		PlotBlendedWeight(out, center.x, center.y - 2, specCol, scW(32));
		PlotBlendedWeight(out, center.x + 2, center.y - 1, specCol, scW(42));

		PlotBlendedWeight(out, center.x - 2, center.y, brightCol, scW(36));
		PlotBlendedWeight(out, center.x + 2, center.y, brightCol, scW(36));
		PlotBlendedWeight(out, center.x - 1, center.y + 1, midCol, scW(20));
		PlotBlendedWeight(out, center.x, center.y + 1, midCol, scW(20));
		PlotBlendedWeight(out, center.x + 1, center.y + 1, midCol, scW(20));
		break;
	}
	case 2: {
		const int rx = 3 + static_cast<int>(variant & 1);
		PlotBlendedWeight(out, center.x - 1, center.y - 1, brightCol, scW(34));
		PlotBlendedWeight(out, center.x, center.y - 2, brightCol, scW(22));
		PlotBlendedWeight(out, center.x + 1, center.y - 1, brightCol, scW(34));

		PlotBlendedWeight(out, center.x - rx, center.y, brightCol, scW(32));
		PlotBlendedWeight(out, center.x + rx, center.y, midCol, scW(32));
		PlotBlendedWeight(out, center.x - (rx - 1), center.y - 1, midCol, scW(20));
		PlotBlendedWeight(out, center.x + (rx - 1), center.y - 1, midCol, scW(20));

		PlotBlendedWeight(out, center.x - (rx - 1), center.y + 1, midCol, scW(18));
		PlotBlendedWeight(out, center.x + (rx - 1), center.y + 1, midCol, scW(18));
		PlotBlendedWeight(out, center.x, center.y + 1, ringCol, scW(16));
		break;
	}
	case 3: {
		const int rx = 4 + static_cast<int>(variant & 1);
		PlotBlendedWeight(out, center.x - 2, center.y - 2, midCol, scW(18));
		PlotBlendedWeight(out, center.x, center.y - 2, brightCol, scW(20));
		PlotBlendedWeight(out, center.x + 2, center.y - 2, midCol, scW(18));

		PlotBlendedWeight(out, center.x - (rx - 1), center.y - 1, midCol, scW(18));
		PlotBlendedWeight(out, center.x + (rx - 1), center.y - 1, midCol, scW(18));

		PlotBlendedWeight(out, center.x - rx, center.y, midCol, scW(18));
		PlotBlendedWeight(out, center.x + rx, center.y, ringCol, scW(18));

		PlotBlendedWeight(out, center.x - (rx - 1), center.y + 1, ringCol, scW(16));
		PlotBlendedWeight(out, center.x + (rx - 1), center.y + 1, ringCol, scW(16));

		PlotBlendedWeight(out, center.x - 1, center.y + 2, ringCol, scW(10));
		PlotBlendedWeight(out, center.x + 1, center.y + 2, ringCol, scW(10));
		break;
	}
	default: {
		const int rx = 5 + static_cast<int>(variant & 1);
		const int ry = 2 + static_cast<int>(variant & 1);
		PlotBlendedWeight(out, center.x - 2, center.y - ry, ringCol, scW(16));
		PlotBlendedWeight(out, center.x + 2, center.y - ry, ringCol, scW(16));

		PlotBlendedWeight(out, center.x - rx, center.y, ringCol, scW(16));
		PlotBlendedWeight(out, center.x + rx, center.y, ringCol, scW(16));

		PlotBlendedWeight(out, center.x - (rx - 1), center.y - 1, ringCol, scW(10));
		PlotBlendedWeight(out, center.x + (rx - 1), center.y - 1, ringCol, scW(10));
		PlotBlendedWeight(out, center.x - (rx - 1), center.y + 1, ringCol, scW(10));
		PlotBlendedWeight(out, center.x + (rx - 1), center.y + 1, ringCol, scW(10));

		PlotBlendedWeight(out, center.x, center.y + ry, ringCol, scW(10));
		break;
	}
	}
}

void DrawSingleSettlingSnowFlake(const Surface &out, Point center, uint8_t stage, uint32_t progressPermille, uint8_t variant, int visWeight256)
{
	if (center.x < -8 || center.x >= out.w() + 8 || center.y < -8 || center.y >= out.h() + 8)
		return;

	if (gRenderWeatherKind == TownWeatherKind::Snow) {
		auto sw = [&](int w) -> int { return (w * visWeight256) >> 8; };
		switch (stage) {
		case 0:
		case 1:
		case 2:
			PlotSnowWhitePx(out, center.x, center.y, sw(66));
			PlotSnowWhitePx(out, center.x - 1, center.y, sw(38));
			PlotSnowWhitePx(out, center.x + 1, center.y, sw(38));
			PlotSnowWhitePx(out, center.x, center.y - 1, sw(28));
			PlotSnowWhitePx(out, center.x, center.y + 1, sw(28));
			break;
		case 3:
			PlotSnowWhitePx(out, center.x, center.y, sw(44));
			PlotSnowWhitePx(out, center.x - 1, center.y, sw(24));
			PlotSnowWhitePx(out, center.x + 1, center.y, sw(24));
			break;
		default:
			PlotSnowWhitePx(out, center.x, center.y, sw(24));
			PlotSnowWhitePx(out, center.x + 1, center.y, sw(14));
			break;
		}
		return;
	}

	// AshStorm mode: wind-swept ground skittering volcanic soot & glowing ember sparks
	const int dirY = ((variant & 1U) != 0) ? 1 : -1;
	const float t = static_cast<float>(progressPermille) * 0.001F;
	const float sweepDistX = 48.0F + static_cast<float>((variant >> 2) & 3U) * 10.0F;
	const float driftY = static_cast<float>(dirY) * (t * (8.0F + static_cast<float>((variant >> 4) & 3U) * 3.0F));
	const int skitterX = center.x - static_cast<int>(std::lround(t * sweepDistX));
	const int skitterY = center.y + static_cast<int>(std::lround(driftY));
	const int vis64 = std::clamp(visWeight256 >> 2, 0, 64);

	const bool isEmber = ((variant % 10U) == 0U);
	if (isEmber) {
		// Compact bright skittering ember spark with trailing red cinder wake
		const uint8_t sparkCore = static_cast<uint8_t>(((variant & 2U) != 0U) ? (PAL16_YELLOW + 1) : (PAL16_ORANGE + 1));
		const uint8_t sparkMid = static_cast<uint8_t>(PAL16_ORANGE + 3 + (variant & 1U));
		const uint8_t sparkTail = static_cast<uint8_t>(PAL16_RED + 4 + (variant & 3U));
		const int fade64 = (stage <= 2) ? vis64 : ((stage == 3) ? ((vis64 * 3) >> 2) : (vis64 >> 1));
		PlotBlendedWeight(out, skitterX, skitterY, sparkCore, (56 * fade64) >> 6);
		PlotBlendedWeight(out, skitterX + 1, skitterY, sparkMid, (42 * fade64) >> 6);
		PlotBlendedWeight(out, skitterX + 2, skitterY, sparkTail, (26 * fade64) >> 6);
		PlotBlendedWeight(out, skitterX + 3, skitterY - dirY, sparkTail, (14 * fade64) >> 6);
		return;
	}

	const bool isScorchedCinder = ((variant % 5U) == 1U);
	const uint8_t headCol = isScorchedCinder
	    ? static_cast<uint8_t>(PAL16_BEIGE + 9 + (variant & 3U))
	    : static_cast<uint8_t>(PAL16_GRAY + 6 + (variant & 3U));
	const uint8_t tailCol = isScorchedCinder
	    ? static_cast<uint8_t>(PAL16_BEIGE + 11 + (variant & 3U))
	    : static_cast<uint8_t>(PAL16_GRAY + 9 + (variant & 3U));

	auto aw = [&](int base64) -> int { return (base64 * vis64) >> 6; };

	if (stage <= 2) {
		PlotBlendedWeight(out, skitterX, skitterY, headCol, aw(34));
		PlotBlendedWeight(out, skitterX + 1, skitterY, headCol, aw(24));
		PlotBlendedWeight(out, skitterX - 1, skitterY, headCol, aw(18));
		PlotBlendedWeight(out, skitterX, skitterY + dirY, headCol, aw(18));
		PlotBlendedWeight(out, skitterX + 2, skitterY, tailCol, aw(16));
		PlotBlendedWeight(out, skitterX + 1, skitterY - dirY, tailCol, aw(12));
		PlotBlendedWeight(out, skitterX + 3, skitterY, tailCol, aw(9));
	} else if (stage == 3) {
		PlotBlendedWeight(out, skitterX, skitterY, headCol, aw(24));
		PlotBlendedWeight(out, skitterX + 1, skitterY, tailCol, aw(18));
		PlotBlendedWeight(out, skitterX, skitterY + dirY, tailCol, aw(12));
		PlotBlendedWeight(out, skitterX + 2, skitterY, tailCol, aw(9));
	} else {
		PlotBlendedWeight(out, skitterX, skitterY, tailCol, aw(14));
		PlotBlendedWeight(out, skitterX + 1, skitterY, tailCol, aw(9));
	}
}

void DrawGroundSteamWisp(const Surface &out, Point basePos, uint32_t progressPermille, uint8_t variant)
{
	if (basePos.x < -24 || basePos.x >= out.w() + 24 || basePos.y < -8 || basePos.y >= out.h() + 24)
		return;

	const uint8_t coreCol = static_cast<uint8_t>(PAL16_GRAY + 2 + (variant & 1));
	const uint8_t haloCol = static_cast<uint8_t>(((variant & 2) != 0 ? PAL16_BLUE : PAL16_GRAY) + 3 + (variant & 1));
	const float phaseBase = static_cast<float>(variant) * 0.85F + static_cast<float>(progressPermille) * 0.00628F;

	for (int p = 0; p < 3; ++p) {
		const int localPermille = (static_cast<int>(progressPermille) + p * 333) % 1000;
		const float t = static_cast<float>(localPermille) * 0.001F;
		const int risePx = static_cast<int>(t * 16.0F);
		const int swayPx = static_cast<int>(std::sin(phaseBase + t * 5.2F + static_cast<float>(p) * 1.7F) * (3.5F + t * 4.5F));

		const int cx = basePos.x + swayPx + (p - 1) * 4;
		const int cy = basePos.y - risePx;

		const int rx = 6 + static_cast<int>(t * 7.0F);
		const int ry = 3 + static_cast<int>(t * 3.5F);
		const int invRx2 = std::max(1, rx * rx);
		const int invRy2 = std::max(1, ry * ry);
		const bool hasDenseCore = (localPermille >= 180 && localPermille <= 650 && gWeatherVisibility >= 0.55F);

		const int yStart = std::max(0, cy - ry);
		const int yEnd = std::min(out.h() - 1, cy + ry);
		const int xStart = std::max(0, cx - rx);
		const int xEnd = std::min(out.w() - 1, cx + rx);

		for (int y = yStart; y <= yEnd; ++y) {
			const int dy = y - cy;
			const int dyNorm256 = (dy * dy * 256) / invRy2;
			if (dyNorm256 >= 256)
				continue;

			for (int x = xStart; x <= xEnd; ++x) {
				const int dx = x - cx;
				const int d2 = (dx * dx * 256) / invRx2 + dyNorm256;
				if (d2 >= 256)
					continue;

				uint8_t &px = out[{ x, y }];
				if (hasDenseCore && d2 < 92) {
					px = Blend12(coreCol, px);
				} else {
					px = Blend6(haloCol, px);
				}
			}
		}
	}
}

/**
 * Deck 1 (Ground Pass): Renders projected overhead storm-cloud ground shadows AND
 * 3D isometric low-lying river/valley mist onto walkable ground and river/pond tiles
 * right before mt[2..15] roofs, walls, arches, NPCs, players, and tree canopies occlude it.
 */
float GetEffectiveTownMistVisibility()
{
	if (!*sgOptions.Graphics.townFog)
		return 0.0F;
	if (*sgOptions.Graphics.weatherEffects && gRenderWeatherKind == TownWeatherKind::Rain && gWeatherVisibility > 0.02F) {
		return std::max(0.38F, gWeatherVisibility);
	}
	// Calm cold-river & nocturnal valley mist when Tristram Fog is enabled outside Rain storms
	const float nightFrac = std::clamp(static_cast<float>(GetTownAmbientShade()) / 12.0F, 0.0F, 1.0F);
	return 0.36F + 0.30F * nightFrac;
}

float GetEffectiveStormScudVisibility()
{
	if (!*sgOptions.Graphics.townFog || !*sgOptions.Graphics.weatherEffects || gRenderWeatherKind != TownWeatherKind::Rain)
		return 0.0F;
	return gWeatherVisibility;
}

void DrawDeck1RiverMistAndCloudShadowOnTile(const Surface &out, Point tilePosition, Point targetBufferPosition)
{
	const float mistVis = GetEffectiveTownMistVisibility();
	const float scudVis = GetEffectiveStormScudVisibility();
	if (mistVis <= 0.02F && scudVis <= 0.02F)
		return;

	EnsureTownMistTopographyBuilt();
	EnsureStormCloudLutInitialized();
	if (!gStormSheetsPrimed) {
		UpdateStormCloudSheetsAndDrift();
	}

	const StormLiveSheets &sheets = gStormSheets[gStormFrontSheetIdx];
	const int tx = tilePosition.x;
	const int ty = tilePosition.y;

	const int mw00 = static_cast<int>(gTownMistVertexWeight[tx][ty]);
	const int mw10 = static_cast<int>(gTownMistVertexWeight[tx + 1][ty]);
	const int mw01 = static_cast<int>(gTownMistVertexWeight[tx][ty + 1]);
	const int mw11 = static_cast<int>(gTownMistVertexWeight[tx + 1][ty + 1]);
	const bool hasLocalMist = ((mw00 | mw10 | mw01 | mw11) > 8);
	if (!hasLocalMist && scudVis <= 0.02F)
		return;

	const int mistVis256 = std::clamp(static_cast<int>(mistVis * 256.0F + 0.5F), 0, 256);
	const int scudVis256 = std::clamp(static_cast<int>(scudVis * 256.0F + 0.5F), 0, 256);
	const float activeHeavy = (*sgOptions.Graphics.weatherEffects && gRenderWeatherKind == TownWeatherKind::Rain) ? gHeavyBlend : 0.0F;
	const int heavy256 = std::clamp(static_cast<int>(activeHeavy * 256.0F + 0.5F), 0, 256);
	const int mistGlobalBoost = 156 + ((heavy256 * 100) >> 8); // Richer valley mist in Heavy Rain
	const int mistCutoff = 112 - ((heavy256 * 16) >> 8);
	const int mistScaleRecip = (256 * 256) / std::max(64, 255 - mistCutoff);

	const int scudCutoff = 160 - ((heavy256 * 22) >> 8);
	const int shadowCutoff = scudCutoff + 20;

	const bool lightningGlow = (*sgOptions.Graphics.weatherEffects && gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 28);
	const int ambientShade = GetTownAmbientShade();
	const int tileShade = GetTownTileLight(tilePosition);
	const bool warmLanternMist = (!lightningGlow && ambientShade >= 5 && tileShade <= 4);
	const bool darkNightMist = (!lightningGlow && ambientShade >= 6 && tileShade > 4);

	uint8_t mistCrestCol = static_cast<uint8_t>(PAL16_BLUE + 3);
	uint8_t mistBodyCol = static_cast<uint8_t>(PAL16_GRAY + 6);
	uint8_t mistTroughCol = static_cast<uint8_t>(PAL16_GRAY + 10);
	if (lightningGlow) {
		mistCrestCol = static_cast<uint8_t>(PAL16_BLUE + 1);
		mistBodyCol = static_cast<uint8_t>(PAL16_GRAY + 3);
	} else if (warmLanternMist) {
		mistCrestCol = static_cast<uint8_t>(PAL16_BEIGE + 5);
		mistBodyCol = static_cast<uint8_t>(PAL16_BEIGE + 8);
		mistTroughCol = static_cast<uint8_t>(PAL16_GRAY + 9);
	} else if (darkNightMist) {
		mistCrestCol = static_cast<uint8_t>(PAL16_BLUE + 9);
		mistBodyCol = static_cast<uint8_t>(PAL16_GRAY + 10);
		mistTroughCol = static_cast<uint8_t>(PAL16_GRAY + 13);
	}

	auto evalBilinear256 = [](int c00, int c10, int c01, int c11, int u256, int v256) -> int {
		const int top = (c00 << 8) + (c10 - c00) * u256;
		const int bot = (c01 << 8) + (c11 - c01) * u256;
		return (top + (((bot - top) * v256) >> 8)) >> 8;
	};

	const int viewW = out.w();
	const int viewH = out.h();
	const int topY = targetBufferPosition.y - 31;
	const int leftX = targetBufferPosition.x;

	// Exact disjoint 64x32 floor diamond scanlines (dy = 1..31 -> zero tile-overlap seams!)
	for (int dy = 1; dy <= 31; ++dy) {
		const int py = topY + dy;
		if (py < 0 || py >= viewH)
			continue;

		const int halfSpan = (dy <= 16) ? (dy * 2) : ((32 - dy) * 2);
		const int dLeft = 32 - halfSpan;
		const int dRight = 32 + halfSpan;
		const int spanLen = std::max(1, dRight - dLeft);
		const int relY = dy - 16;

		int mwFixed = 0;
		int mwStep = 0;
		if (hasLocalMist) {
			const int relXL = dLeft - 32;
			const int uL = std::clamp((relY * 2 + relXL) * 4 + 128, 0, 256);
			const int vL = std::clamp((relY * 2 - relXL) * 4 + 128, 0, 256);
			const int relXR = dRight - 32;
			const int uR = std::clamp((relY * 2 + relXR) * 4 + 128, 0, 256);
			const int vR = std::clamp((relY * 2 - relXR) * 4 + 128, 0, 256);

			const int wL = evalBilinear256(mw00, mw10, mw01, mw11, uL, vL);
			const int wR = evalBilinear256(mw00, mw10, mw01, mw11, uR, vR);
			mwFixed = wL << 8;
			mwStep = ((wR - wL) << 8) / spanLen;
		}

		const int wy = gCamWorldPixel.y + py;
		const int8_t *bayerRow = WeatherBayer4x4[py & 3];
		uint8_t *dstRow = &out[{ 0, py }];

		for (int dx = dLeft; dx < dRight; ++dx, mwFixed += mwStep) {
			const int px = leftX + dx;
			if (px < 0 || px >= viewW)
				continue;

			uint8_t curPx = dstRow[px];
			if (curPx == 0)
				continue;

			const int wx = gCamWorldPixel.x + px;
			const int dither = bayerRow[px & 3];

			// A. Projected Ground Shadow from Deck-2 Overhead Storm Clouds (offset -52, -34 from Z=140px)
			if (scudVis256 > 6 && !lightningGlow && ambientShade < 9) {
				const int shX = wx - 52;
				const int shY = wy - 34;
				const int su2A = (((shX * 43) + gScudDriftX2A) >> 8) & 0xFF;
				const int sv2A = (((shY * 102) + (shX * 11) + gScudDriftY2A) >> 8) & 0xFF;
				const int su2B = (((shX * 31) + (shY * 7) + gScudDriftX2B) >> 8) & 0xFF;
				const int sv2B = (((shY * 74) - (shX * 15) + gScudDriftY2B) >> 8) & 0xFF;
				const int rawScudShadow = gStormScudCurveLut[std::min(255, sheets.scudA[sv2A][su2A] + sheets.scudB[sv2B][su2B])];
				if (rawScudShadow > shadowCutoff) {
					const int shAlpha = (((rawScudShadow - shadowCutoff) * scudVis256) >> 8) + dither;
					if (shAlpha > 52 && heavy256 > 128) {
						const uint8_t d12 = Blend12(0, curPx);
						if (d12 != 0)
							curPx = d12;
					} else if (shAlpha > 16) {
						const uint8_t d6 = Blend6(0, curPx);
						if (d6 != 0)
							curPx = d6;
					}
				}
			}

			// B. Deck 1 Low Isometric River & Valley Mist (2:1 ground plane + -10px Z-lofted billow)
			const int localMistW = ((((mwFixed >> 8) * mistGlobalBoost) >> 8) * mistVis256) >> 8;
			if (localMistW > 12) {
				const int isoU = (wx >> 1) + wy;
				const int isoV = wy - (wx >> 1);

				const int u1A = (isoU * 144 + gMistDriftX1A);
				const int v1A = (isoV * 144 + gMistDriftY1A);
				const int u1B = (isoU * 98 + isoV * 46 + gMistDriftX1B);
				const int v1B = (isoV * 98 - isoU * 46 + gMistDriftY1B);

				// Fast 1-tap skip on clear gaps
				const int c1 = sheets.riverA[(v1A >> 8) & 0xFF][(u1A >> 8) & 0xFF]
				    + sheets.riverB[(v1B >> 8) & 0xFF][(u1B >> 8) & 0xFF];
				if (gStormMistCurveLut[std::min(255, c1 + 18)] > mistCutoff) {
					const int bedSum = StormSampleLutBilinear(sheets.riverA, u1A, v1A)
					    + StormSampleLutBilinear(sheets.riverB, u1B, v1B);
					// Lofted Z-crest sample (+10px world-Y lift for 3D vertical thickness above water/grass)
					const int loftSum = StormSampleLutBilinear(sheets.riverA, u1A + (10 * 144), v1A + (10 * 144))
					    + StormSampleLutBilinear(sheets.riverB, u1B + (10 * 144), v1B + (10 * 52));
					const int rawMist = gStormMistCurveLut[std::min(255, std::max(bedSum, (bedSum + loftSum) >> 1))];

					if (rawMist > mistCutoff) {
						const int normMist = std::min(255, ((rawMist - mistCutoff) * mistScaleRecip) >> 8);
						const int alpha = ((normMist * localMistW) >> 8) + dither;
						if (alpha > 18) {
							const int guA = ((u1A - 640) >> 8) & 0xFF;
							const int gvA = ((v1A - 640) >> 8) & 0xFF;
							const int guB = ((u1B - 512) >> 8) & 0xFF;
							const int gvB = ((v1B - 512) >> 8) & 0xFF;
							const int upLeftRaw = gStormMistCurveLut[std::min(255, sheets.riverA[gvA][guA] + sheets.riverB[gvB][guB])];
							const int slope = rawMist - upLeftRaw;

							uint8_t mistCol = mistBodyCol;
							if (slope + dither > 14) {
								mistCol = mistCrestCol;
							} else if (slope + dither < -14) {
								mistCol = mistTroughCol;
							}

							if (alpha > 122 && !darkNightMist) {
								curPx = Blend19(mistCol, curPx);
							} else if (alpha > 62) {
								curPx = Blend12(mistCol, curPx);
							} else {
								curPx = Blend6(mistCol, curPx);
							}
						}
					}
				}
			}

			dstRow[px] = curPx;
		}
	}
}

/**
 * Deck 2 (Elevated Canopy Pass): Renders high-altitude (Z ~ 140px, 1.45x camera parallax)
 * 2.4:1 foreshortened isometric storm scud ribbons with dark storm bellies and internal
 * sheet-lightning illumination. Uses an 8x4 coarse sky-block pre-check to skip open sky in 1 tap.
 */
void DrawDeck2OverheadStormScud(const Surface &out, Point camWorld)
{
	if (GetEffectiveStormScudVisibility() <= 0.02F)
		return;

	EnsureStormCloudLutInitialized();
	if (!gStormSheetsPrimed) {
		UpdateStormCloudSheetsAndDrift();
	}

	const StormLiveSheets &sheets = gStormSheets[gStormFrontSheetIdx];
	const int effW = std::min(out.w(), GetEffectiveWeatherViewportW(out.w()));
	const int viewH = out.h();
	if (effW <= 0 || viewH <= 0)
		return;

	// 1.45x elevated 3D canopy parallax (371 / 256 = 1.4492x)
	const int skyCamX = (camWorld.x * 371) >> 8;
	const int skyCamY = (camWorld.y * 371) >> 8;

	const int vis256 = std::clamp(static_cast<int>(gWeatherVisibility * 256.0F + 0.5F), 0, 256);
	const int heavy256 = std::clamp(static_cast<int>(gHeavyBlend * 256.0F + 0.5F), 0, 256);
	const int scudCutoff = 158 - ((heavy256 * 24) >> 8); // ~70-82% open readable viewport!
	const int scudScaleRecip = (256 * 256) / std::max(64, 255 - scudCutoff);

	const bool sheetLightning = (gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 24);
	const int lightningWeight = sheetLightning ? std::min(256, static_cast<int>(gActiveAppliedStrength) * 2) : 0;
	const int ambientShade = GetTownAmbientShade();
	const bool nightSkyClouds = (!sheetLightning && ambientShade >= 6);
	const bool deepNightSky = (!sheetLightning && ambientShade >= 8);

	constexpr int BlockW = 8;
	constexpr int BlockH = 4;

	for (int by = 0; by < viewH; by += BlockH) {
		const int yEnd = std::min(viewH, by + BlockH);
		const int midY = skyCamY + ((by + yEnd) >> 1);

		for (int bx = 0; bx < effW; bx += BlockW) {
			const int xEnd = std::min(effW, bx + BlockW);
			const int midX = skyCamX + ((bx + xEnd) >> 1);

			// 1-tap coarse block bound check (skips 70-80% open sky blocks in O(1))
			const int cu2A = ((midX * 43 + gScudDriftX2A) >> 8) & 0xFF;
			const int cv2A = ((midY * 102 + midX * 11 + gScudDriftY2A) >> 8) & 0xFF;
			const int cu2B = ((midX * 31 + midY * 7 + gScudDriftX2B) >> 8) & 0xFF;
			const int cv2B = ((midY * 74 - midX * 15 + gScudDriftY2B) >> 8) & 0xFF;
			const int coarseSum = sheets.scudA[cv2A][cu2A] + sheets.scudB[cv2B][cu2B];
			if (gStormScudCurveLut[std::min(255, coarseSum + 24)] <= scudCutoff)
				continue;

			for (int py = by; py < yEnd; ++py) {
				const int sy = skyCamY + py;
				const int sx0 = skyCamX + bx;

				int u2A = sx0 * 43 + gScudDriftX2A;
				int v2A = sy * 102 + sx0 * 11 + gScudDriftY2A;
				int u2B = sx0 * 31 + sy * 7 + gScudDriftX2B;
				int v2B = sy * 74 - sx0 * 15 + gScudDriftY2B;

				const int8_t *bayerRow = WeatherBayer4x4[py & 3];
				uint8_t *dstRow = &out[{ 0, py }];

				for (int px = bx; px < xEnd; ++px, u2A += 43, v2A += 11, u2B += 31, v2B -= 15) {
					const int sumScud = StormSampleLutBilinear(sheets.scudA, u2A, v2A)
					    + StormSampleLutBilinear(sheets.scudB, u2B, v2B);
					const int rawScud = gStormScudCurveLut[std::min(255, sumScud)];
					if (rawScud <= scudCutoff)
						continue;

					const int normScud = std::min(255, ((rawScud - scudCutoff) * scudScaleRecip) >> 8);
					const int dither = bayerRow[px & 3];
					const int alpha = (((normScud * (180 + (heavy256 >> 2))) >> 8) * vis256 >> 8) + dither;
					if (alpha <= 20)
						continue;

					// Directional derivative across the 3D storm billow
					const int gu2A = ((u2A - 512) >> 8) & 0xFF;
					const int gv2A = ((v2A - 768) >> 8) & 0xFF;
					const int gu2B = ((u2B - 384) >> 8) & 0xFF;
					const int gv2B = ((v2B - 640) >> 8) & 0xFF;
					const int upLeftScud = gStormScudCurveLut[std::min(255, sheets.scudA[gv2A][gu2A] + sheets.scudB[gv2B][gu2B])];
					const int dScud = rawScud - upLeftScud;

					uint8_t &dstPx = dstRow[px];
					if (sheetLightning && normScud + dither > 88) {
						// Internal sheet-lightning illumination glowing from inside the storm cloud core!
						const uint8_t flashCol = (normScud > 156)
						    ? static_cast<uint8_t>(PAL16_GRAY + 2)
						    : static_cast<uint8_t>(PAL16_BLUE + 2);
						if (lightningWeight > 180 && alpha > 96) {
							dstPx = Blend25(flashCol, dstPx);
						} else if (alpha > 54) {
							dstPx = Blend19(flashCol, dstPx);
						} else {
							dstPx = Blend12(flashCol, dstPx);
						}
						continue;
					}

					uint8_t cloudCol;
					if (dScud + dither > 14) {
						// Sky-lit windward upper billow rim (moonlit slate at night)
						cloudCol = nightSkyClouds
						    ? static_cast<uint8_t>(((px ^ py) & 1) != 0 ? (PAL16_BLUE + 8) : (PAL16_GRAY + 9))
						    : static_cast<uint8_t>(((px ^ py) & 1) != 0 ? (PAL16_BLUE + 4) : (PAL16_GRAY + 4));
					} else if (dScud + dither < -10 && normScud > 104) {
						// Heavy brooding dark storm-cloud belly
						cloudCol = nightSkyClouds
						    ? static_cast<uint8_t>(((px + py) & 1) != 0 ? (PAL16_GRAY + 13) : (PAL16_BLUE + 14))
						    : static_cast<uint8_t>(((px + py) & 1) != 0 ? (PAL16_GRAY + 11) : (PAL16_BLUE + 12));
					} else {
						cloudCol = static_cast<uint8_t>(nightSkyClouds ? (PAL16_GRAY + 11) : (PAL16_GRAY + 7));
					}

					if (alpha > 132 && heavy256 > 96 && !deepNightSky) {
						dstPx = Blend19(cloudCol, dstPx);
					} else if (alpha > 66 && !deepNightSky) {
						dstPx = Blend12(cloudCol, dstPx);
					} else {
						dstPx = Blend6(cloudCol, dstPx);
					}
				}
			}
		}
	}
}

void ClearDirtyBgRainBlocks()
{
	if (gBgRainMask.empty() || gBgRainBlockGrid.empty() || gBgRainMaskW <= 0 || gBgRainMaskH <= 0)
		return;

	for (int by = 0; by < gBgRainBlockRows; ++by) {
		const size_t rowBlockOff = static_cast<size_t>(by) * static_cast<size_t>(gBgRainBlockCols);
		for (int bx = 0; bx < gBgRainBlockCols; ++bx) {
			uint8_t &flag = gBgRainBlockGrid[rowBlockOff + static_cast<size_t>(bx)];
			if (flag == 0U)
				continue;
			flag = 0U;

			const int x0 = bx << 4;
			const int x1 = std::min(gBgRainMaskW, x0 + 16);
			const int y0 = by << 4;
			const int y1 = std::min(gBgRainMaskH, y0 + 16);
			for (int y = y0; y < y1; ++y) {
				uint16_t *rowPtr = &gBgRainMask[static_cast<size_t>(y) * static_cast<size_t>(gBgRainMaskW) + static_cast<size_t>(x0)];
				std::fill(rowPtr, rowPtr + (x1 - x0), static_cast<uint16_t>(0xFFFFU));
			}
		}
	}
}

} // namespace

uint64_t GetClosedRealmWeatherSessionKey()
{
	const uint64_t gameId = GetRealmClient().GetActiveGameId();
	const uint64_t seed = static_cast<uint64_t>(GetClosedRealmWeatherSeed());
	return CosmeticSplitMix64((seed << 32) ^ seed ^ (gameId * 0x9E3779B97F4A7C15ULL) ^ 0x44584557544852ULL);
}

void GetWeatherOvercastState(
    TownWeatherKind &outKind,
    float &outVisibility,
    float &outHeavyBlend,
    uint8_t &outLightningStrength)
{
	if (!*sgOptions.Graphics.weatherEffects || !gbRunGame || leveltype != DTYPE_TOWN || setlevel || !gWeatherInitialized) {
		outKind = TownWeatherKind::Clear;
		outVisibility = 0.0F;
		outHeavyBlend = 0.0F;
		outLightningStrength = 0;
		return;
	}

	outKind = gRenderWeatherKind;
	outVisibility = std::clamp(gWeatherVisibility, 0.0F, 1.0F);
	outHeavyBlend = std::clamp(gHeavyBlend, 0.0F, 1.0F);
	outLightningStrength = gLightningFlashActiveOnPalette ? gActiveAppliedStrength : 0;
}

void OnWeatherNewGame()
{
	ResetWeatherState();
	StopSFX(LS_LAVABUBBLES);
	gHasGameRainRoll = false;
	gWeatherInitialized = false;
	gSessionWeatherFamily = TownWeatherKind::Clear;
	gTownWeatherKind = TownWeatherKind::Clear;
	gRenderWeatherKind = TownWeatherKind::Clear;
	gWeatherVisibility = 0.0F;
	gHeavyBlend = 0.0F;
	gGroundWetness = 0.0F;
	gNextSinglePlayerPhaseTick = 0;
	gInDungeon = false;
	gDungeonEnterTick = 0;
	gAccumulatedDungeonMs = 0;
	gLastClosedRealmLightningSec = 0xFFFFFFFFFFFFFFFFULL;
	gLastSyncedGameLoops = 0xFFFFFFFFU;
	gLastClosedRealmSyncTick = 0;
	gWeatherPrngSeeded = false;
	EnsureWeatherCosmeticPrngSeeded();
}

void OnWeatherLevelLoad(bool firstflag, dungeon_type levelType)
{
	const uint32_t nowTick = SDL_GetTicks();

	if (gbIsClosedRealm) {
		SyncClosedRealmWeather(/*snapBlend=*/true);
		gInDungeon = (levelType != DTYPE_TOWN || setlevel);
		gDungeonEnterTick = 0;
		gAccumulatedDungeonMs = 0;
		if (levelType != DTYPE_TOWN || setlevel) {
			RestoreNormalTownPalette();
			StopAllTownWeatherLoops();
			StopSFX(LS_THUNDERA);
			StopSFX(LS_THUNDERB);
			gHasPrevCamPos = false;
			gSecondaryFlashTick = 0;
			gPendingThunderTick = 0;
		} else {
			StopSFX(LS_LAVABUBBLES);
			gCachedSnowLutPaletteVersion = 0xFFFFFFFFU;
			gTownMistTopographyReady = false;
			gHasPrevCamPos = false;
			gPendingThunderTick = 0;
			gNextLightningTick = 0;
		}
		return;
	}

	if (firstflag || !gHasGameRainRoll) {
		if (firstflag) {
			gHasGameRainRoll = false;
		}
		RollSessionWeatherFamily(/*snapBlend=*/true);
		gInDungeon = false;
		gDungeonEnterTick = 0;
		gAccumulatedDungeonMs = 0;
		ScheduleNextLightning(nowTick);
	}

	if (levelType != DTYPE_TOWN || setlevel) {
		RestoreNormalTownPalette();
		StopAllTownWeatherLoops();
		StopSFX(LS_THUNDERA);
		StopSFX(LS_THUNDERB);
		gHasPrevCamPos = false;
		gSecondaryFlashTick = 0;
		gPendingThunderTick = 0;

		if (!gInDungeon) {
			gInDungeon = true;
			gDungeonEnterTick = nowTick;
		}
	} else {
		StopSFX(LS_LAVABUBBLES);
		gCachedSnowLutPaletteVersion = 0xFFFFFFFFU;
		gTownMistTopographyReady = false;
		if (gInDungeon) {
			gAccumulatedDungeonMs += (nowTick - gDungeonEnterTick);
			gInDungeon = false;
			if (gAccumulatedDungeonMs >= MinDungeonTimeForWeatherChangeMs) {
				RollSessionWeatherPhase(/*snapBlend=*/true);
			}
			gAccumulatedDungeonMs = 0;
		}
		gHasPrevCamPos = false;
		gPendingThunderTick = 0;
		ScheduleNextLightning(nowTick);
	}
}

void OnWeatherGameTick()
{
	if (!gbIsClosedRealm || !gbRunGame)
		return;

	SyncClosedRealmWeather(/*snapBlend=*/false);

	if (!*sgOptions.Graphics.weatherEffects
	    || leveltype != DTYPE_TOWN || setlevel
	    || gTownWeatherKind != TownWeatherKind::Rain
	    || gRenderWeatherKind != TownWeatherKind::Rain
	    || gWeatherVisibility < 0.65F) {
		return;
	}

	const uint64_t sessionKey = GetClosedRealmWeatherSessionKey();
	const uint64_t utcNowSec = GetCurrentUtcEpochSeconds();
	const uint64_t windowIdx = utcNowSec / ClosedRealmLightningWindowSeconds;
	constexpr uint64_t minOffsetSec = 15ULL;
	constexpr uint64_t spanSec = ClosedRealmLightningWindowSeconds - minOffsetSec;
	const uint64_t strikeHash = CosmeticSplitMix64(sessionKey ^ CosmeticSplitMix64(windowIdx ^ 0x4C544E47ULL));
	const uint64_t strikeSec = windowIdx * ClosedRealmLightningWindowSeconds + minOffsetSec + (strikeHash % spanSec);

	// 3-second tolerance window guarantees brief hitches never drop a synchronized lightning strike
	if (utcNowSec >= strikeSec && utcNowSec <= strikeSec + 2ULL && gLastClosedRealmLightningSec != strikeSec) {
		gLastClosedRealmLightningSec = strikeSec;
		const uint32_t nowTick = SDL_GetTicks();
		const bool isHeavy = (gCurrentRainMode == RainMode::Heavy);
		const uint32_t detailHash = static_cast<uint32_t>(CosmeticSplitMix64(strikeHash ^ 0x27D4EB2DULL));
		const uint8_t flashStrength = isHeavy
		    ? static_cast<uint8_t>(135U + (detailHash % 36U))
		    : static_cast<uint8_t>(100U + (detailHash % 31U));
		TriggerLightningStrike(nowTick, flashStrength);

		if (isHeavy) {
			gPendingThunderSfx = LS_THUNDERB;
			gPendingThunderTick = nowTick + 608U + ((detailHash >> 8) % 608U);
			gPendingThunderVolume = -80;
		} else {
			gPendingThunderSfx = LS_THUNDERA;
			gPendingThunderTick = nowTick + 1553U + ((detailHash >> 8) % 945U);
			gPendingThunderVolume = -180;
		}

		const uint32_t doubleStrikeChance = isHeavy ? 50U : 25U;
		if (((detailHash >> 18) % 100U) < doubleStrikeChance) {
			gSecondaryFlashTick = nowTick + 125U + ((detailHash >> 25) % 45U);
			gPendingFlashStrength = static_cast<uint8_t>((static_cast<uint32_t>(flashStrength) * 80U) / 100U);
		}
	}
}

void ResetWeatherState()
{
	RestoreNormalTownPalette();
	StopAllTownWeatherLoops();
	StopSFX(LS_THUNDERA);
	StopSFX(LS_THUNDERB);
	gHasPrevCamPos = false;
	gSecondaryFlashTick = 0;
	gPendingThunderTick = 0;
	gFlashPeakStrength = 0;
}

void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacement offset)
{
	const bool wantWeather = *sgOptions.Graphics.weatherEffects;
	const bool wantTownFog = *sgOptions.Graphics.townFog;

	if ((!wantWeather && !wantTownFog) || !gbRunGame || leveltype != DTYPE_TOWN || setlevel) {
		ResetWeatherState();
		if (!wantWeather) {
			gGroundWetness = 0.0F;
		}
		return;
	}

	const uint32_t nowTick = SDL_GetTicks();

	// Fog-only mode (Tristram Fog ON while Tristram Weather is OFF): advance camera & mist drift with 0 precipitation/audio
	if (!wantWeather) {
		RestoreNormalTownPalette();
		StopAllTownWeatherLoops();
		StopSFX(LS_THUNDERA);
		StopSFX(LS_THUNDERB);
		gGroundWetness = 0.0F;
		gSecondaryFlashTick = 0;
		gPendingThunderTick = 0;
		gFlashPeakStrength = 0;

		if (!gWeatherInitialized) {
			gWeatherInitialized = true;
			gLastWeatherTick = nowTick;
			if (gWeatherSimTick == 0) {
				gWeatherSimTick = nowTick;
			}
		}

		uint32_t dtMs = nowTick - gLastWeatherTick;
		gLastWeatherTick = nowTick;
		if (dtMs > 100U) {
			dtMs = 33U;
		}

		gCamWorldPixel = CalcCameraWorldPixel(startTilePosition, offset);
		gHasPrevCamPos = true;

		if (PauseMode == 0 && (gbIsMultiplayer || !gmenu_is_active())) {
			gWeatherSimTick += dtMs;
			UpdateStormCloudSheetsAndDrift();
		}
		return;
	}

	EnsureTownPuddleLutInitialized();
	EnsureSnowBlendLutUpdated();

	const int viewW = out.w();
	const int viewH = out.h();
	const int effViewW = GetEffectiveWeatherViewportW(viewW);

	if (!gWeatherInitialized || gLastViewportW != effViewW || gLastViewportH != viewH) {
		if (!gHasGameRainRoll) {
			RollSessionWeatherFamily(/*snapBlend=*/true);
		}
		if (!gWeatherInitialized) {
			ScheduleNextLightning(nowTick);
		}
		gLastViewportW = effViewW;
		gLastViewportH = viewH;
		for (auto &drop : gRainDrops) {
			InitRainDrop(drop, viewW, viewH, /*randomY=*/true);
		}
		gWeatherInitialized = true;
		gLastWeatherTick = nowTick;
		if (gWeatherSimTick == 0) {
			gWeatherSimTick = nowTick;
		}
	}

	if (gLightningFlashActiveOnPalette) {
		const uint8_t curStrength = EvaluateLightningEnvelope(nowTick);
		if (curStrength == 0) {
			RestoreNormalTownPalette();
		} else {
			ApplyLightningPaletteBoost(curStrength);
		}
	}

	uint32_t dtMs = nowTick - gLastWeatherTick;
	gLastWeatherTick = nowTick;
	if (dtMs > 100U) {
		dtMs = 33U;
	}

	if (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active())) {
		SyncWeatherAudio();
		return;
	}

	if (gbIsClosedRealm) {
		if ((nowTick - gLastClosedRealmSyncTick) >= 1000U) {
			gLastClosedRealmSyncTick = nowTick;
			SyncClosedRealmWeather(/*snapBlend=*/false);
		}
		const uint32_t tickRate = std::max<uint32_t>(1U, static_cast<uint32_t>(sgGameInitInfo.nTickRate));
		const uint32_t syncedTickMs = static_cast<uint32_t>((static_cast<uint64_t>(sgdwGameLoops) * 1000ULL) / tickRate);
		if (gLastSyncedGameLoops != sgdwGameLoops) {
			gLastSyncedGameLoops = sgdwGameLoops;
			gWeatherSimTick = syncedTickMs;
		} else {
			const uint32_t maxTickMs = syncedTickMs + (1000U / tickRate);
			gWeatherSimTick = std::min(maxTickMs, gWeatherSimTick + dtMs);
		}
	} else {
		gWeatherSimTick += dtMs;
		if (gSessionWeatherFamily != TownWeatherKind::Clear && gNextSinglePlayerPhaseTick != 0
		    && static_cast<int32_t>(nowTick - gNextSinglePlayerPhaseTick) >= 0) {
			RollSessionWeatherPhase(/*snapBlend=*/false);
		}
	}
	const float dt = static_cast<float>(dtMs) * 0.001F;

	// Smooth transitions:
	// - Weather <-> Clear: 10.0 seconds (0.10F / sec)
	// - Light <-> Heavy intensity within locked family: 5.0 seconds (0.20F / sec)
	const float visStep = dt * 0.10F;
	const float targetHeavy = (gCurrentRainMode == RainMode::Heavy) ? 1.0F : 0.0F;
	if (gRenderWeatherKind != gTownWeatherKind) {
		if (gRenderWeatherKind == TownWeatherKind::Clear) {
			gRenderWeatherKind = gTownWeatherKind;
			gWeatherVisibility = 0.0F;
			gHeavyBlend = targetHeavy;
			for (auto &drop : gRainDrops) {
				InitRainDrop(drop, viewW, viewH, /*randomY=*/true);
			}
		} else {
			gWeatherVisibility = std::max(0.0F, gWeatherVisibility - visStep);
			if (gWeatherVisibility <= 0.001F) {
				gWeatherVisibility = 0.0F;
				gRenderWeatherKind = gTownWeatherKind;
				gHeavyBlend = targetHeavy;
				if (gRenderWeatherKind != TownWeatherKind::Clear) {
					for (auto &drop : gRainDrops) {
						InitRainDrop(drop, viewW, viewH, /*randomY=*/true);
					}
				}
			}
		}
	} else {
		const float targetVis = (gTownWeatherKind == TownWeatherKind::Clear) ? 0.0F : 1.0F;
		if (gWeatherVisibility < targetVis) {
			gWeatherVisibility = std::min(targetVis, gWeatherVisibility + visStep);
		} else if (gWeatherVisibility > targetVis) {
			gWeatherVisibility = std::max(targetVis, gWeatherVisibility - visStep);
		}

		const float intensityStep = dt * 0.20F;
		if (gHeavyBlend < targetHeavy) {
			gHeavyBlend = std::min(targetHeavy, gHeavyBlend + intensityStep);
		} else if (gHeavyBlend > targetHeavy) {
			gHeavyBlend = std::max(targetHeavy, gHeavyBlend - intensityStep);
		}
	}

	// Ground wetness accumulator: soaks Tristram during Rain (~12s) and lingers/dries slowly (~25s) after Clear
	if (gRenderWeatherKind == TownWeatherKind::Rain && gWeatherVisibility > 0.02F) {
		const float targetWetness = (0.55F + 0.45F * gHeavyBlend) * std::min(1.0F, gWeatherVisibility * 1.35F);
		if (gGroundWetness < targetWetness) {
			gGroundWetness = std::min(targetWetness, gGroundWetness + dt * 0.08F);
		} else {
			gGroundWetness = std::max(targetWetness, gGroundWetness - dt * 0.03F);
		}
	} else if (gGroundWetness > 0.0F) {
		gGroundWetness = std::max(0.0F, gGroundWetness - dt * 0.04F);
	}

	if (gTownWeatherKind == TownWeatherKind::Rain && gRenderWeatherKind == TownWeatherKind::Rain && gWeatherVisibility >= 0.50F) {
		if (gPendingThunderTick != 0 && nowTick >= gPendingThunderTick) {
			gPendingThunderTick = 0;
			if (sound_is_window_focused() && diablo_is_focused()) {
				PlayWeatherSFX(gPendingThunderSfx, gPendingThunderVolume);
			}
		}

		if (gSecondaryFlashTick != 0 && nowTick >= gSecondaryFlashTick) {
			gSecondaryFlashTick = 0;
			TriggerLightningStrike(nowTick, gPendingFlashStrength);
		} else if (!gbIsClosedRealm && nowTick >= gNextLightningTick) {
			const bool isHeavy = (gHeavyBlend >= 0.5F);
			const uint8_t flashStrength = isHeavy
			    ? static_cast<uint8_t>(135 + NextWeatherCosmeticRnd(36))
			    : static_cast<uint8_t>(100 + NextWeatherCosmeticRnd(31));
			TriggerLightningStrike(nowTick, flashStrength);

			if (isHeavy) {
				gPendingThunderSfx = LS_THUNDERB;
				gPendingThunderTick = nowTick + 608U + static_cast<uint32_t>(NextWeatherCosmeticRnd(608));
				gPendingThunderVolume = -80;
			} else {
				gPendingThunderSfx = LS_THUNDERA;
				gPendingThunderTick = nowTick + 1553U + static_cast<uint32_t>(NextWeatherCosmeticRnd(945));
				gPendingThunderVolume = -180;
			}

			const int doubleStrikeChance = isHeavy ? 50 : 25;
			if (NextWeatherCosmeticRnd(100) < doubleStrikeChance) {
				gSecondaryFlashTick = nowTick + 125U + static_cast<uint32_t>(NextWeatherCosmeticRnd(45));
				gPendingFlashStrength = static_cast<uint8_t>((static_cast<uint32_t>(flashStrength) * 80U) / 100U);
			}
			ScheduleNextLightning(nowTick);
		}
	} else {
		gPendingThunderTick = 0;
		gSecondaryFlashTick = 0;
	}

	const Point newCamWorldPixel = CalcCameraWorldPixel(startTilePosition, offset);
	const bool curLeftPanel = IsLeftPanelOpen();
	const bool curRightPanel = IsRightPanelOpen();
	const bool curZoom = *sgOptions.Graphics.zoom;

	int camDeltaX = 0;
	int camDeltaY = 0;
	if (gHasPrevCamPos) {
		const bool panelOrZoomShifted = (curLeftPanel != gPrevLeftPanelOpen)
		    || (curRightPanel != gPrevRightPanelOpen)
		    || (curZoom != gPrevZoomActive);
		if (!panelOrZoomShifted) {
			camDeltaX = newCamWorldPixel.x - gCamWorldPixel.x;
			camDeltaY = newCamWorldPixel.y - gCamWorldPixel.y;
			if (std::abs(camDeltaX) > 256 || std::abs(camDeltaY) > 256) {
				camDeltaX = 0;
				camDeltaY = 0;
			}
		}
	}
	gCamWorldPixel = newCamWorldPixel;
	gPrevLeftPanelOpen = curLeftPanel;
	gPrevRightPanelOpen = curRightPanel;
	gPrevZoomActive = curZoom;
	gHasPrevCamPos = true;

	if (wantTownFog) {
		UpdateStormCloudSheetsAndDrift();
	}

	if (gRenderWeatherKind == TownWeatherKind::Clear || gWeatherVisibility <= 0.001F) {
		SyncWeatherAudio();
		return;
	}

	const bool isSnowMode = (gRenderWeatherKind == TownWeatherKind::Snow);
	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);

	const float zoomKinScale = curZoom ? 0.62F : 1.00F;
	const float baseFallSpeed = (isSnowMode
	                                ? (145.0F + 123.0F * gHeavyBlend)
	                                : (460.0F + 190.0F * gHeavyBlend))
	    * zoomKinScale;
	const int marginX = 144;
	const size_t activeDropCount = GetActiveWeatherDropCount(viewW, viewH);
	const float simSec = static_cast<float>(gWeatherSimTick) * 0.001F;

	for (size_t i = 0; i < activeDropCount; ++i) {
		RainDrop &drop = gRainDrops[i];
		float vy = baseFallSpeed * drop.speedScale;
		float vx = vy * GetLayerBaseSlant(drop.layer, gHeavyBlend);
		if (isSnowMode) {
			const float lightSway = std::sin(simSec * 2.1F + static_cast<float>(i) * 0.37F) * (24.0F * drop.parallaxScale * zoomKinScale);
			const float lightVx = vx * 0.45F + lightSway;
			const float gust = 1.0F + 0.22F * std::sin(simSec * 2.8F + static_cast<float>(i) * 0.19F);
			const float heavySway = std::sin(simSec * 2.2F + static_cast<float>(i) * 0.37F) * (18.0F * drop.parallaxScale * zoomKinScale);
			const float heavyVx = -vy * (0.56F + 0.11F * static_cast<float>(drop.layer)) * gust + heavySway;
			vx = lightVx + (heavyVx - lightVx) * gHeavyBlend;
		} else if (isAshMode) {
			const uint32_t h = CosmeticFastHash32(static_cast<uint32_t>(i * 0x9E3779B9U));
			const float indivSpeed = 0.82F + 0.42F * (static_cast<float>(h & 63U) / 63.0F);
			const float freqJitter = 0.78F + 0.50F * (static_cast<float>((h >> 6) & 31U) / 31.0F);
			const float phaseJitter = static_cast<float>((h >> 11) & 255U) * 0.0246399F;

			const float layerSpeedMult = (drop.layer == 0)
			    ? 0.86F
			    : ((drop.layer == 1) ? 1.00F : 1.14F);

			const float gust1 = std::cos(simSec * (2.6F * freqJitter) + drop.y * 0.015F + phaseJitter);
			const float gust2 = std::sin(simSec * (6.1F * freqJitter) - drop.x * 0.012F + phaseJitter * 1.7F);
			const float chaoticGust = std::clamp(1.0F + 0.32F * gust1 + 0.22F * gust2, 0.68F, 1.48F);

			vx = -(285.0F + 125.0F * gHeavyBlend) * indivSpeed * layerSpeedMult * chaoticGust * zoomKinScale;

			const float vortexPhase1 = simSec * (4.7F * freqJitter) + drop.x * 0.013F - drop.y * 0.011F + phaseJitter;
			const float vortexPhase2 = simSec * (8.3F * freqJitter) - drop.x * 0.019F + drop.y * 0.017F - phaseJitter * 1.3F;
			const float thermalBias = (static_cast<float>(static_cast<int>((h >> 19) & 63U) - 26) / 37.0F) * 68.0F;
			const float eddyY = (std::sin(vortexPhase1) * 135.0F + std::cos(vortexPhase2) * 78.0F) * (0.75F + 0.25F * gHeavyBlend);
			vy = (18.0F + thermalBias + eddyY) * (0.78F + 0.12F * static_cast<float>(drop.layer)) * zoomKinScale;
		}

		drop.x += vx * dt - static_cast<float>(camDeltaX) * drop.parallaxScale;
		drop.y += vy * dt - static_cast<float>(camDeltaY) * drop.parallaxScale;

		const float minX = static_cast<float>(-marginX);
		const float maxX = static_cast<float>(effViewW + marginX);
		const float spanX = std::max(1.0F, maxX - minX);
		if (drop.x < minX) {
			drop.x += spanX;
		} else if (drop.x >= maxX) {
			drop.x -= spanX;
		}

		const float maxY = static_cast<float>(viewH + 64);
		if (drop.y >= maxY) {
			if (isAshMode) {
				drop.y -= static_cast<float>(viewH + 96);
			} else {
				InitRainDrop(drop, viewW, viewH, /*randomY=*/false);
			}
		} else if (drop.y < -64.0F) {
			drop.y += static_cast<float>(viewH + 96);
		}
	}

	SyncWeatherAudio();
}

void DrawWeatherGroundTile(const Surface &out, Point tilePosition, Point targetBufferPosition)
{
	const bool wantWeather = *sgOptions.Graphics.weatherEffects;
	const bool wantTownFog = *sgOptions.Graphics.townFog;
	if ((!wantWeather && !wantTownFog) || !gbRunGame || leveltype != DTYPE_TOWN || setlevel || !gWeatherInitialized)
		return;

	const bool hasActivePrecip = wantWeather && (gRenderWeatherKind != TownWeatherKind::Clear && gWeatherVisibility > 0.001F);
	const bool hasWetGround = wantWeather && (gGroundWetness > 0.02F);
	const bool hasTownMist = wantTownFog && (GetEffectiveTownMistVisibility() > 0.02F);
	if (!hasActivePrecip && !hasWetGround && !hasTownMist)
		return;

	const bool isWalkableGround = IsOutdoorWalkableGround(tilePosition);
	const bool isWaterOrLowSolid = (!isWalkableGround && IsTownWaterOrLowSolidTile(tilePosition));
	if (!isWalkableGround && !isWaterOrLowSolid)
		return;

	const int viewW = out.w();
	const int viewH = out.h();
	const uint32_t nowTick = gWeatherSimTick;
	const int ambientShade = GetTownAmbientShade();
	const int tileShade = GetTownTileLight(tilePosition);

	// 1. World-locked wet ground darkening & glossy puddle reflections (lingers naturally after Rain stops!)
	if (isWalkableGround && hasWetGround) {
		const int wet256 = std::clamp(static_cast<int>(gGroundWetness * 256.0F), 0, 256);
		const int dampCutoff = 172 - ((wet256 * 54) >> 8);   // 172 -> 118 as town gets soaked
		const int puddleCutoff = 212 - ((wet256 * 34) >> 8); // 212 -> 178 for glossy puddle basins
		const bool lightningSheen = (gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 40);
		const bool warmLanternPool = (!lightningSheen && ambientShade >= 4 && tileShade <= 3);
		const bool darkNightPool = (!lightningSheen && ambientShade >= 6 && tileShade > 4);

		uint8_t puddleSkyCol = static_cast<uint8_t>(PAL16_BLUE + 5);
		uint8_t puddleGlintCol = static_cast<uint8_t>(PAL16_GRAY + 3);
		if (lightningSheen) {
			puddleSkyCol = static_cast<uint8_t>(PAL16_BLUE + 2);
		} else if (warmLanternPool) {
			// Warm golden hearth/torchlight shimmering in rain-soaked cobblestones!
			puddleSkyCol = static_cast<uint8_t>(PAL16_BEIGE + 5);
			puddleGlintCol = static_cast<uint8_t>(PAL16_ORANGE + 3);
		} else if (darkNightPool) {
			puddleSkyCol = static_cast<uint8_t>(PAL16_BLUE + 11);
			puddleGlintCol = static_cast<uint8_t>(PAL16_BLUE + 6);
		}

		const int topY = targetBufferPosition.y - 31;
		const int leftX = targetBufferPosition.x;
		const uint32_t ripplePhase = (nowTick >> 6);

		// Exact disjoint 64x32 floor diamond scanline partition (dy = 1..31 -> zero neighbor double-darkening!)
		for (int dy = 1; dy <= 31; ++dy) {
			const int py = topY + dy;
			if (py < 0 || py >= viewH)
				continue;

			const int halfSpan = (dy <= 16) ? (dy * 2) : ((32 - dy) * 2);
			const int xStart = std::max(0, leftX + 32 - halfSpan);
			const int xEnd = std::min(viewW - 1, leftX + 32 + halfSpan - 1);
			const int wy = gCamWorldPixel.y + py;
			const uint8_t *puddleRow = gTownPuddleLut[wy & 127].data();
			const int8_t *bayerRow = WeatherBayer4x4[py & 3];
			uint8_t *dstRow = &out[{ 0, py }];

			for (int px = xStart; px <= xEnd; ++px) {
				const int wx = gCamWorldPixel.x + px;
				const int puddleVal = static_cast<int>(puddleRow[wx & 127]);
				const int dither = bayerRow[px & 3];
				if (puddleVal + (dither >> 1) <= dampCutoff)
					continue;

				uint8_t curPx = dstRow[px];
				if (curPx == 0)
					continue;

				if (wet256 > 84 && puddleVal + (dither >> 2) > puddleCutoff) {
					// Glossy puddle basin: dark wet bed + sky/lantern reflection & wind-ripple glint
					const uint8_t wetBed = Blend12(0, curPx);
					if (wetBed != 0)
						curPx = wetBed;
					const bool rippleGlint = (((wx + wy * 2 + static_cast<int>(ripplePhase)) & 15) == 0);
					if (lightningSheen) {
						curPx = Blend25(puddleSkyCol, curPx);
					} else if (rippleGlint) {
						curPx = Blend19(puddleGlintCol, curPx);
					} else {
						curPx = Blend12(puddleSkyCol, curPx);
					}
				} else {
					// Damp rain-soaked soil & cobblestones
					const uint8_t darkened = (puddleVal + dither > dampCutoff + 26 && wet256 > 128)
					    ? Blend12(0, curPx)
					    : Blend6(0, curPx);
					if (darkened != 0)
						curPx = darkened;
				}
				dstRow[px] = curPx;
			}
		}
	}

	if (hasTownMist) {
		DrawDeck1RiverMistAndCloudShadowOnTile(out, tilePosition, targetBufferPosition);
	}

	if (!hasActivePrecip)
		return;

	const uint32_t tileSeed = CosmeticFastHash32(static_cast<uint32_t>(tilePosition.x * 73856093 ^ tilePosition.y * 19349663));
	const float visAlpha = GetVisibilityAlphaScale();
	const int visWeight64 = std::clamp(static_cast<int>(visAlpha * 64.0F + 0.5F), 0, 64);
	const int rawVis256 = std::clamp(static_cast<int>(visAlpha * 256.0F + 0.5F), 0, 256);
	// Settling snow gleams brightly inside lantern pools (tileShade <= 3) and softens to moonlit silver in dark snowfields
	const int groundSnowScale = (gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 32)
	    ? 256
	    : std::clamp(256 - std::max(0, tileShade - 2) * 11, 140, 256);
	const int visWeight256 = (rawVis256 * groundSnowScale) >> 8;

	if (wantTownFog && isWalkableGround && gRenderWeatherKind == TownWeatherKind::Rain && gWeatherVisibility >= 0.35F && (tileSeed & 7U) == 0U) {
		const uint8_t wispVariant = static_cast<uint8_t>((tileSeed >> 4) & 3U);
		const uint32_t wispPeriodMs = 3000U + ((tileSeed >> 8) % 900U);
		const uint32_t wispPhaseMs = (nowTick + (tileSeed % wispPeriodMs)) % wispPeriodMs;
		const uint32_t activeWindowMs = (wispPeriodMs * 72U) / 100U;
		if (wispPhaseMs < activeWindowMs) {
			const uint32_t progressPermille = (wispPhaseMs * 1000U) / activeWindowMs;
			const int localX = 24 + static_cast<int>((tileSeed >> 12) % 17U);
			const int localY = -12 - static_cast<int>((tileSeed >> 17) % 9U);
			const Point basePos { targetBufferPosition.x + localX, targetBufferPosition.y + localY };
			DrawGroundSteamWisp(out, basePos, progressPermille, wispVariant);
		}
	}

	const bool isSnow = (gRenderWeatherKind == TownWeatherKind::Snow);
	const bool isAsh = (gRenderWeatherKind == TownWeatherKind::AshStorm);
	// On river/pond water tiles, allow Rain ripples only (never settling snowflakes or skittering ash)
	if (isWalkableGround || gRenderWeatherKind == TownWeatherKind::Rain) {
		const int maxSlots = isAsh ? 7 : (isSnow ? 5 : 2);
		const float baseSpawnThresholdF = isAsh
		    ? (216.0F + 486.0F * gHeavyBlend)
		    : (isSnow ? (168.0F + 352.0F * gHeavyBlend) : (68.0F + 210.0F * gHeavyBlend));
		const uint32_t baseThresholdPermille = static_cast<uint32_t>(
		    std::max(0.0F, baseSpawnThresholdF * gWeatherVisibility));

		const uint32_t cycleDurationMs = isSnow
		    ? 2500U
		    : (isAsh ? 640U : 520U);
		const uint32_t animDurationMs = isSnow
		    ? 2200U
		    : (isAsh ? 440U : 260U);

		for (int slot = 0; slot < maxSlots; ++slot) {
			const uint32_t slotSeed = CosmeticFastHash32(tileSeed ^ static_cast<uint32_t>(slot * 0x9E3779B9U));
			const uint32_t cycleIdx = (nowTick + (slotSeed % cycleDurationMs)) / cycleDurationMs;
			const uint32_t cycleRoll = CosmeticFastHash32(slotSeed ^ (cycleIdx * 0x85EBCA6BU));

			const int localX = 20 + static_cast<int>((cycleRoll >> 14) % 25U);
			const int localY = -10 - static_cast<int>((cycleRoll >> 20) % 13U);
			const Point splashCenter {
				targetBufferPosition.x + localX,
				targetBufferPosition.y + localY
			};

			uint32_t thresholdPermille = baseThresholdPermille;
			if (gRenderWeatherKind == TownWeatherKind::Rain) {
				const int wx = gCamWorldPixel.x + splashCenter.x;
				const int wy = gCamWorldPixel.y + splashCenter.y;
				if (isWaterOrLowSolid || gTownPuddleLut[wy & 127][wx & 127] > 150) {
					thresholdPermille = std::min<uint32_t>(950U, (thresholdPermille * 9U) / 5U);
				}
			}

			if ((cycleRoll % 1000U) >= thresholdPermille)
				continue;

			const uint32_t elapsedInCycle = (nowTick + (slotSeed % cycleDurationMs)) % cycleDurationMs;
			if (elapsedInCycle >= animDurationMs)
				continue;

			const uint32_t progressPermille = (elapsedInCycle * 1000U) / animDurationMs;
			const uint8_t stage = static_cast<uint8_t>((elapsedInCycle * 5U) / animDurationMs);
			const uint8_t variant = static_cast<uint8_t>((cycleRoll >> 10) & 3U);

			if (gRenderWeatherKind == TownWeatherKind::Rain) {
				DrawSinglePuddleSplash(out, splashCenter, stage, variant, visWeight64);
			} else {
				DrawSingleSettlingSnowFlake(out, splashCenter, stage, progressPermille, static_cast<uint8_t>((cycleRoll >> 8) & 0xFFU), visWeight256);
			}
		}
	}

	// Composite Layer 0 background weather onto both walkable ground AND flat river/pond tiles
	// right before mt[2..15] roofs/walls/trees and closer buildings occlude it in 3D.
	if (gBgRainMaskW == viewW && gBgRainMaskH == viewH && gBgRainMask.size() == static_cast<size_t>(viewW) * static_cast<size_t>(viewH)) {
		const int yTop = std::max(0, targetBufferPosition.y - 31);
		const int yBot = std::min(viewH - 1, targetBufferPosition.y);
		const int xTileLeft = std::max(0, targetBufferPosition.x);
		const int xTileRight = std::min(viewW - 1, targetBufferPosition.x + 63);
		if (yTop <= yBot && xTileLeft <= xTileRight) {
			bool hasAnyMaskBlock = false;
			const int bxStart = xTileLeft >> 4;
			const int bxEnd = std::min(gBgRainBlockCols - 1, xTileRight >> 4);
			const int byStart = yTop >> 4;
			const int byEnd = std::min(gBgRainBlockRows - 1, yBot >> 4);
			for (int by = byStart; by <= byEnd && !hasAnyMaskBlock; ++by) {
				const size_t rowBlockOff = static_cast<size_t>(by) * static_cast<size_t>(gBgRainBlockCols);
				for (int bx = bxStart; bx <= bxEnd; ++bx) {
					if (gBgRainBlockGrid[rowBlockOff + static_cast<size_t>(bx)] != 0U) {
						hasAnyMaskBlock = true;
						break;
					}
				}
			}

			if (hasAnyMaskBlock) {
				for (int row = 0; row < 32; ++row) {
					const int py = targetBufferPosition.y - row;
					if (py < 0 || py >= viewH)
						continue;
					const int diamondRow = (row < 16) ? row : (31 - row);
					const int xStart = std::max(xTileLeft, targetBufferPosition.x + 28 - 2 * diamondRow);
					const int xEnd = std::min(xTileRight, targetBufferPosition.x + 35 + 2 * diamondRow);
					const size_t rowOffset = static_cast<size_t>(py) * static_cast<size_t>(viewW);
					for (int px = xStart; px <= xEnd; ++px) {
						uint16_t &entry = gBgRainMask[rowOffset + static_cast<size_t>(px)];
						if (entry == 0xFFFFU)
							continue;
						const uint8_t mode = static_cast<uint8_t>(entry >> 8);
						const uint8_t payload = static_cast<uint8_t>(entry & 0xFFU);
						uint8_t &curPx = out[{ px, py }];
						switch (mode) {
						case 1:
							curPx = LookupSnowWhitePx(curPx, payload);
							break;
						case 2:
							curPx = Blend12(payload, curPx);
							break;
						case 3:
							curPx = Blend19(payload, curPx);
							break;
						case 4:
							curPx = Blend25(payload, curPx);
							break;
						case 5:
							curPx = Blend37(payload, curPx);
							break;
						case 6:
							curPx = Blend50(payload, curPx);
							break;
						case 7:
							curPx = Blend6(payload, curPx);
							break;
						default:
							break;
						}
						entry = 0xFFFFU;
					}
				}
			}
		}
	}
}

void DrawWeatherBackground(const Surface &out, Point /*startTilePosition*/, Displacement /*offset*/)
{
	if (!*sgOptions.Graphics.weatherEffects || !gbRunGame || leveltype != DTYPE_TOWN || setlevel || !gWeatherInitialized
	    || gRenderWeatherKind == TownWeatherKind::Clear || gWeatherVisibility <= 0.001F) {
		ClearDirtyBgRainBlocks();
		return;
	}

	const int viewW = out.w();
	const int viewH = out.h();
	if (viewW <= 0 || viewH <= 0)
		return;

	const size_t pixelCount = static_cast<size_t>(viewW) * static_cast<size_t>(viewH);
	gBgRainBlockCols = (viewW + 15) >> 4;
	gBgRainBlockRows = (viewH + 15) >> 4;
	const size_t blockCount = static_cast<size_t>(gBgRainBlockCols) * static_cast<size_t>(gBgRainBlockRows);

	if (gBgRainMask.size() != pixelCount || gBgRainMaskW != viewW || gBgRainMaskH != viewH || gBgRainBlockGrid.size() != blockCount) {
		gBgRainMaskW = viewW;
		gBgRainMaskH = viewH;
		gBgRainMask.assign(pixelCount, 0xFFFFU);
		gBgRainBlockGrid.assign(blockCount, 0U);
	} else {
		// Sparse O(dirty_blocks) reset — avoids memsetting 1-2 MB every rendered frame!
		ClearDirtyBgRainBlocks();
	}

	const bool isSnowMode = (gRenderWeatherKind == TownWeatherKind::Snow);
	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);
	const bool isZoomed = *sgOptions.Graphics.zoom;
	const float slant0 = GetLayerBaseSlant(0, gHeavyBlend);
	const size_t activeDropCount = GetActiveWeatherDropCount(viewW, viewH);
	const float visAlpha = GetVisibilityAlphaScale();
	const int vis64 = std::clamp(static_cast<int>(visAlpha * 64.0F + 0.5F), 0, 64);
	const int ambientShade = GetTownAmbientShade();
	const int nightSnowScale = (gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 32)
	    ? 256
	    : std::clamp(256 - std::max(0, ambientShade - 2) * 11, 144, 256);
	const int vis256 = (std::clamp(static_cast<int>(visAlpha * 256.0F + 0.5F), 0, 256) * nightSnowScale) >> 8;
	const int nightAshShift = (ambientShade >= 6) ? 2 : 0;

	auto recordBgEntry = [&](int px, int py, uint8_t mode, uint8_t payload) {
		if (px < 0 || px >= viewW || py < 0 || py >= viewH)
			return;
		gBgRainMask[static_cast<size_t>(py) * static_cast<size_t>(viewW) + static_cast<size_t>(px)]
		    = static_cast<uint16_t>((static_cast<uint16_t>(mode) << 8) | payload);
		gBgRainBlockGrid[static_cast<size_t>(py >> 4) * static_cast<size_t>(gBgRainBlockCols) + static_cast<size_t>(px >> 4)] = 1U;
	};

	auto recordBgWeight = [&](int px, int py, uint8_t col, int weight64) {
		if (weight64 < 4)
			return;
		uint8_t mode = 7U; // Blend6
		if (weight64 >= 42)
			mode = 6U; // Blend50
		else if (weight64 >= 30)
			mode = 5U; // Blend37
		else if (weight64 >= 20)
			mode = 4U; // Blend25
		else if (weight64 >= 13)
			mode = 3U; // Blend19
		else if (weight64 >= 7)
			mode = 2U; // Blend12
		recordBgEntry(px, py, mode, col);
	};

	static constexpr int kRotX[4] = { 1, -1, -1, 1 };
	static constexpr int kRotY[4] = { 1, 1, -1, -1 };
	const uint32_t tumbleStep = gWeatherSimTick / 96U;

	for (size_t idx = 0; idx < activeDropCount; ++idx) {
		const RainDrop &drop = gRainDrops[idx];
		if (drop.layer != 0)
			continue;

		const int x0 = static_cast<int>(drop.x);
		const int y0 = static_cast<int>(drop.y);
		if (isSnowMode) {
			const uint8_t coreW = static_cast<uint8_t>(std::clamp((175 * vis256) >> 8, 0, 240));
			const uint8_t armW = static_cast<uint8_t>(std::clamp((122 * vis256) >> 8, 0, 240));
			if (coreW <= 8)
				continue;

			recordBgEntry(x0, y0, 1U, coreW);
			if (!isZoomed) {
				const size_t shape = idx % 3U;
				if (shape == 0U) {
					recordBgEntry(x0 - 1, y0, 1U, armW);
					recordBgEntry(x0 + 1, y0, 1U, armW);
					recordBgEntry(x0, y0 - 1, 1U, armW);
					recordBgEntry(x0, y0 + 1, 1U, armW);
				} else if (shape == 1U) {
					recordBgEntry(x0 - 1, y0 - 1, 1U, armW);
					recordBgEntry(x0 + 1, y0 + 1, 1U, armW);
					recordBgEntry(x0 - 1, y0 + 1, 1U, armW);
					recordBgEntry(x0 + 1, y0 - 1, 1U, armW);
				} else {
					recordBgEntry(x0 - 1, y0, 1U, armW);
					recordBgEntry(x0 + 1, y0, 1U, armW);
				}
			} else {
				recordBgEntry(x0 + ((idx & 1U) != 0U ? 1 : 0), y0 + ((idx & 1U) != 0U ? 0 : 1), 1U, armW);
			}
			continue;
		}

		if (isAshMode) {
			const bool isEmber = ((idx % 10U) == 0U);
			if (isEmber) {
				// Compact Layer-0 distant glowing cinder spark (stays 100% vivid at night!)
				const uint8_t coreCol = static_cast<uint8_t>(PAL16_ORANGE + 1 + (idx & 1U));
				const uint8_t tailCol = static_cast<uint8_t>(PAL16_RED + 4 + (idx & 1U));
				recordBgWeight(x0, y0, coreCol, (46 * vis64) >> 6);
				recordBgWeight(x0 + 1, y0, tailCol, (28 * vis64) >> 6);
				if (!isZoomed) {
					recordBgWeight(x0 + 2, y0, tailCol, (14 * vis64) >> 6);
				}
				continue;
			}

			// Cyclic 96ms 4-step tumbling volcanic charcoal & scorched ash platelets (zero 31 Hz strobe)
			const uint32_t rot = (tumbleStep + static_cast<uint32_t>(idx)) & 3U;
			const int sx = kRotX[rot];
			const int sy = kRotY[rot];
			const bool isScorched = ((idx % 5U) == 1U);
			const uint8_t col = isScorched
			    ? static_cast<uint8_t>(PAL16_BEIGE + std::min<int>(15, 9 + nightAshShift + static_cast<int>(idx & 3U)))
			    : static_cast<uint8_t>(PAL16_GRAY + std::min<int>(15, 7 + nightAshShift + static_cast<int>(idx & 3U)));
			recordBgWeight(x0, y0, col, (24 * vis64) >> 6);
			recordBgWeight(x0 + sx, y0, col, (16 * vis64) >> 6);
			recordBgWeight(x0, y0 + sy, col, (14 * vis64) >> 6);
			if (!isZoomed) {
				recordBgWeight(x0 - sx, y0, col, (12 * vis64) >> 6);
				recordBgWeight(x0 + sx, y0 + sy, col, (10 * vis64) >> 6);
				recordBgWeight(x0 - sx, y0 - sy, col, (7 * vis64) >> 6);
			}
			continue;
		}

		// Layer 0 Wu subpixel anti-aliased rain streak
		const int rawLen = static_cast<int>(drop.length);
		const int len = isZoomed ? std::max(4, (rawLen * 17) >> 5) : rawLen;
		for (int i = 0; i < len; ++i) {
			const float fx = drop.x + static_cast<float>(i) * slant0;
			const float fxFloor = std::floor(fx);
			const int ix = static_cast<int>(fxFloor);
			const int frac64 = static_cast<int>((fx - fxFloor) * 64.0F);
			const int py = y0 + i;
			const int baseW = ((i * 3 < len) ? 12 : 24) * vis64 >> 6;
			recordBgWeight(ix, py, drop.colorIndex, (baseW * (64 - frac64)) >> 6);
			recordBgWeight(ix + 1, py, drop.colorIndex, (baseW * frac64) >> 6);
		}
	}
}

void DrawWeatherAir(const Surface &out, Point startTilePosition, Displacement offset)
{
	if (!*sgOptions.Graphics.weatherEffects || !gbRunGame || leveltype != DTYPE_TOWN || setlevel || !gWeatherInitialized
	    || gRenderWeatherKind == TownWeatherKind::Clear || gWeatherVisibility <= 0.001F)
		return;

	const int viewW = out.w();
	const int viewH = out.h();
	if (viewW <= 0 || viewH <= 0)
		return;

	// 1. Deck 2 Elevated 3D Isometric Storm Scud (1.45x camera parallax, 2.4:1 foreshortening, internal lightning)
	if (gRenderWeatherKind == TownWeatherKind::Rain) {
		const Point camWorld = CalcCameraWorldPixel(startTilePosition, offset);
		DrawDeck2OverheadStormScud(out, camWorld);
	}

	// 2. Midground (Layer 1) and Near-Camera DoF Foreground (Layer 2)
	const bool isSnowMode = (gRenderWeatherKind == TownWeatherKind::Snow);
	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);
	const bool isZoomed = *sgOptions.Graphics.zoom;
	const float slant1 = GetLayerBaseSlant(1, gHeavyBlend);
	const float slant2 = GetLayerBaseSlant(2, gHeavyBlend);
	const size_t activeDropCount = GetActiveWeatherDropCount(viewW, viewH);
	const float visAlpha = GetVisibilityAlphaScale();
	const int vis64 = std::clamp(static_cast<int>(visAlpha * 64.0F + 0.5F), 0, 64);
	const int ambientShade = GetTownAmbientShade();
	const int nightSnowScale = (gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 32)
	    ? 256
	    : std::clamp(256 - std::max(0, ambientShade - 2) * 11, 148, 256);
	const int vis256 = (std::clamp(static_cast<int>(visAlpha * 256.0F + 0.5F), 0, 256) * nightSnowScale) >> 8;
	const int nightAshShift = (ambientShade >= 6) ? 2 : 0;
	const float simSec = static_cast<float>(gWeatherSimTick) * 0.001F;

	static constexpr int kRotX[4] = { 1, -1, -1, 1 };
	static constexpr int kRotY[4] = { 1, 1, -1, -1 };
	const uint32_t tumbleStep = gWeatherSimTick / 96U;

	for (size_t idx = 0; idx < activeDropCount; ++idx) {
		const RainDrop &drop = gRainDrops[idx];
		if (drop.layer == 0)
			continue;

		const int x0 = static_cast<int>(drop.x);
		const int y0 = static_cast<int>(drop.y);
		const int rawLen = static_cast<int>(drop.length);
		const int len = isZoomed ? std::max(5, (rawLen * 17) >> 5) : rawLen;

		if (isSnowMode) {
			if (x0 < -6 || x0 >= viewW + 6 || y0 < -6 || y0 >= viewH + 6)
				continue;

			auto sw = [&](int w) -> int { return (w * vis256) >> 8; };
			const size_t shape = idx % 3U;

			if (drop.layer == 1 || isZoomed) {
				PlotSnowWhitePx(out, x0, y0, sw(215));
				PlotSnowWhitePx(out, x0 - 1, y0, sw(162));
				PlotSnowWhitePx(out, x0 + 1, y0, sw(162));
				PlotSnowWhitePx(out, x0, y0 - 1, sw(162));
				PlotSnowWhitePx(out, x0, y0 + 1, sw(162));
				if (shape == 0U && !isZoomed) {
					PlotSnowWhitePx(out, x0 - 1, y0 - 1, sw(102));
					PlotSnowWhitePx(out, x0 + 1, y0 - 1, sw(102));
					PlotSnowWhitePx(out, x0 - 1, y0 + 1, sw(102));
					PlotSnowWhitePx(out, x0 + 1, y0 + 1, sw(102));
				} else if (shape == 2U && !isZoomed) {
					PlotSnowWhitePx(out, x0 - 1, y0 - 1, sw(92));
					PlotSnowWhitePx(out, x0 + 1, y0 + 1, sw(92));
				}
			} else {
				// Layer 2 near-camera soft snow crystal (3 varied templates)
				PlotSnowWhitePx(out, x0, y0, sw(228));
				PlotSnowWhitePx(out, x0 - 1, y0, sw(185));
				PlotSnowWhitePx(out, x0 + 1, y0, sw(185));
				PlotSnowWhitePx(out, x0, y0 - 1, sw(185));
				PlotSnowWhitePx(out, x0, y0 + 1, sw(185));
				PlotSnowWhitePx(out, x0 - 1, y0 - 1, sw(138));
				PlotSnowWhitePx(out, x0 + 1, y0 - 1, sw(138));
				PlotSnowWhitePx(out, x0 - 1, y0 + 1, sw(138));
				PlotSnowWhitePx(out, x0 + 1, y0 + 1, sw(138));
				if (shape != 1U) {
					PlotSnowWhitePx(out, x0 - 2, y0, sw(90));
					PlotSnowWhitePx(out, x0 + 2, y0, sw(90));
					PlotSnowWhitePx(out, x0, y0 - 2, sw(90));
					PlotSnowWhitePx(out, x0, y0 + 2, sw(90));
				}
				if (shape == 2U) {
					PlotSnowWhitePx(out, x0 - 2, y0 - 2, sw(64));
					PlotSnowWhitePx(out, x0 + 2, y0 + 2, sw(64));
				}
			}
			continue;
		}

		if (isAshMode) {
			if (x0 < -10 || x0 >= viewW + 10 || y0 < -10 || y0 >= viewH + 10)
				continue;

			const bool isEmber = ((idx % 10U) == 0U);
			if (isEmber) {
				// Compact glowing ember spark + wind-aligned red cinder tail (stays vivid at night!)
				const float pulse = 0.82F + 0.18F * std::sin(simSec * 9.0F + static_cast<float>(idx) * 1.3F);
				const int eW = static_cast<int>(static_cast<float>(vis64) * pulse);
				const uint8_t sparkBright = static_cast<uint8_t>(((idx & 2U) != 0U) ? (PAL16_YELLOW + 1) : (PAL16_ORANGE + 1));
				const uint8_t sparkMid = static_cast<uint8_t>(PAL16_ORANGE + 2 + (idx & 1U));
				const uint8_t sparkTail = static_cast<uint8_t>(PAL16_RED + 3 + (idx & 3U));

				PlotBlendedWeight(out, x0, y0, sparkBright, (58 * eW) >> 6);
				PlotBlendedWeight(out, x0 + 1, y0, sparkMid, (44 * eW) >> 6);
				PlotBlendedWeight(out, x0, y0 + ((idx & 1U) != 0U ? 1 : -1), sparkMid, (28 * eW) >> 6);
				PlotBlendedWeight(out, x0 + 2, y0, sparkTail, (28 * eW) >> 6);
				if (!isZoomed) {
					PlotBlendedWeight(out, x0 + 3, y0, sparkTail, (18 * eW) >> 6);
					if (drop.layer == 2) {
						PlotBlendedWeight(out, x0 + 4, y0 - 1, sparkTail, (11 * eW) >> 6);
						PlotBlendedWeight(out, x0 - 1, y0, sparkMid, (24 * eW) >> 6);
					}
				}
				continue;
			}

			// Cyclic 96ms 4-orientation tumbling volcanic charcoal & scorched ash platelets
			const uint32_t rot = (tumbleStep + static_cast<uint32_t>(idx)) & 3U;
			const int sx = kRotX[rot];
			const int sy = kRotY[rot];
			const bool isScorched = ((idx % 5U) == 1U);
			const uint8_t headCol = isScorched
			    ? static_cast<uint8_t>(PAL16_BEIGE + std::min<int>(15, 9 + nightAshShift + static_cast<int>(idx & 3U)))
			    : static_cast<uint8_t>(PAL16_GRAY + std::min<int>(15, 6 + nightAshShift + static_cast<int>(idx & 3U)));
			const uint8_t tailCol = isScorched
			    ? static_cast<uint8_t>(PAL16_BEIGE + std::min<int>(15, 11 + nightAshShift + static_cast<int>(idx & 3U)))
			    : static_cast<uint8_t>(PAL16_GRAY + std::min<int>(15, 9 + nightAshShift + static_cast<int>(idx & 3U)));

			auto aw = [&](int base64) -> int { return (base64 * vis64) >> 6; };

			if (drop.layer == 1 || isZoomed) {
				PlotBlendedWeight(out, x0, y0, headCol, aw(30));
				PlotBlendedWeight(out, x0 + sx, y0, headCol, aw(22));
				PlotBlendedWeight(out, x0 - sx, y0, headCol, aw(18));
				PlotBlendedWeight(out, x0, y0 + sy, headCol, aw(18));
				PlotBlendedWeight(out, x0, y0 - sy, tailCol, aw(15));
				PlotBlendedWeight(out, x0 + sx, y0 + sy, tailCol, aw(15));
				if (!isZoomed) {
					PlotBlendedWeight(out, x0 - sx, y0 - sy, tailCol, aw(12));
					PlotBlendedWeight(out, x0 + 2 * sx, y0, tailCol, aw(12));
					PlotBlendedWeight(out, x0, y0 + 2 * sy, tailCol, aw(10));
					PlotBlendedWeight(out, x0 - 2 * sx, y0, tailCol, aw(8));
				}
			} else {
				// Layer 2 foreground soft tumbling ash cluster
				PlotBlendedWeight(out, x0, y0, headCol, aw(28));
				PlotBlendedWeight(out, x0 + sx, y0, headCol, aw(22));
				PlotBlendedWeight(out, x0, y0 + sy, headCol, aw(22));
				PlotBlendedWeight(out, x0 - sx, y0, headCol, aw(18));
				PlotBlendedWeight(out, x0, y0 - sy, headCol, aw(18));
				PlotBlendedWeight(out, x0 + sx, y0 + sy, headCol, aw(16));
				PlotBlendedWeight(out, x0 - sx, y0 - sy, tailCol, aw(14));
				PlotBlendedWeight(out, x0 + sx, y0 - sy, tailCol, aw(14));
				PlotBlendedWeight(out, x0 - sx, y0 + sy, tailCol, aw(14));
				PlotBlendedWeight(out, x0 + 2 * sx, y0, tailCol, aw(12));
				PlotBlendedWeight(out, x0 - 2 * sx, y0, tailCol, aw(10));
				PlotBlendedWeight(out, x0, y0 + 2 * sy, tailCol, aw(10));
				PlotBlendedWeight(out, x0, y0 - 2 * sy, tailCol, aw(9));
				PlotBlendedWeight(out, x0 + 2 * sx, y0 + sy, tailCol, aw(8));
			}
			continue;
		}

		// Layer 1 & Layer 2 Wu subpixel anti-aliased rain streaks + specular leading droplet tip
		const float slant = (drop.layer == 1) ? slant1 : slant2;
		const uint8_t tipSpecCol = static_cast<uint8_t>(PAL16_GRAY + 2);
		for (int i = 0; i < len; ++i) {
			const float fx = drop.x + static_cast<float>(i) * slant;
			const float fxFloor = std::floor(fx);
			const int ix = static_cast<int>(fxFloor);
			const int frac64 = static_cast<int>((fx - fxFloor) * 64.0F);
			const int py = y0 + i;

			const bool isTip = (i >= len - 2);
			const uint8_t streakCol = isTip ? tipSpecCol : drop.colorIndex;

			if (drop.layer == 1) {
				int baseW = 32;
				if (isTip) {
					baseW = 42;
				} else if (i * 3 < len) {
					baseW = 10 + (18 * i * 3) / std::max(1, len);
				}
				const int scaledW = (baseW * vis64) >> 6;
				PlotBlendedWeight(out, ix, py, streakCol, (scaledW * (64 - frac64)) >> 6);
				PlotBlendedWeight(out, ix + 1, py, streakCol, (scaledW * frac64) >> 6);
			} else {
				// Layer 2 near-camera soft DoF 2px-wide subpixel streak
				int centerW = 22;
				if (isTip) {
					centerW = 28;
				} else if (i * 4 < len) {
					centerW = 8 + (14 * i * 4) / std::max(1, len);
				} else if (i * 5 > len * 4) {
					centerW = 16;
				}
				const int scaledW = (centerW * vis64) >> 6;
				PlotBlendedWeight(out, ix - 1, py, streakCol, (scaledW * (64 - frac64)) >> 7);
				PlotBlendedWeight(out, ix, py, streakCol, scaledW);
				PlotBlendedWeight(out, ix + 1, py, streakCol, (scaledW * (32 + (frac64 >> 1))) >> 6);
			}
		}
	}
}

} // namespace devilution
