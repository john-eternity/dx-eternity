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

constexpr size_t MaxSteamFogBanks = 14;
constexpr size_t LightRainFogBankCount = 9;
constexpr size_t HeavyRainFogBankCount = 14;
constexpr int FogWorldWrapW = 1560;
constexpr int FogWorldWrapH = 1040;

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

struct SteamFogBank {
	float worldX = 0.0F;
	float worldY = 0.0F;
	float phase = 0.0F;
	float phaseSpeed = 0.50F;
	float speedMultX = 1.0F;
	float driftVelY = -4.0F;
	float swayAmpY = 14.0F;
	float swayFreq = 0.35F;
	int16_t boundRx = 88;
	int16_t boundRy = 56;
	int16_t puffRx[4] = { 42, 54, 48, 40 };
	int16_t puffRy[4] = { 30, 38, 34, 28 };
	int8_t puffOffX[4] = { -22, -4, 14, 24 };
	int8_t puffOffY[4] = { 8, -10, 10, -6 };
	uint8_t colorIndex = PAL16_GRAY + 6;
};

struct DrawnFogRect {
	int cx;
	int cy;
	int rx;
	int ry;
};

enum class TownWeatherKind : uint8_t {
	Clear,
	Rain,
	Snow,
	AshStorm,
};

constexpr int8_t WeatherBayer4x4[4][4] = {
	{ -15, 5, -11, 9 },
	{ 13, -7, 15, -3 },
	{ -9, 11, -13, 7 },
	{ 15, -5, 9, -11 },
};

bool gWeatherInitialized = false;
bool gPuddleLutInitialized = false;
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

int gCachedGammaValue = -1;
std::array<uint8_t, 256> gGammaLut;

uint32_t gCachedSnowLutPaletteVersion = 0xFFFFFFFFU;
std::array<std::array<uint8_t, 256>, 16> gSnowBlendLut;
std::array<std::array<uint8_t, 128>, 128> gTownPuddleLut;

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
std::array<SteamFogBank, MaxSteamFogBanks> gSteamFogBanks;

std::vector<uint16_t> gBgRainMask;
std::vector<uint8_t> gBgRainBlockGrid;
int gBgRainMaskW = 0;
int gBgRainMaskH = 0;
int gBgRainBlockCols = 0;
int gBgRainBlockRows = 0;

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

	const float areaRatio = (static_cast<float>(viewW) * static_cast<float>(viewH)) / (640.0F * 352.0F);
	const float areaScale = std::clamp(areaRatio, 0.35F, 2.25F);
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

inline int PositiveMod(int value, int mod)
{
	const int r = value % mod;
	return r < 0 ? r + mod : r;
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

void EnsureGammaLutUpdated()
{
	const int curGamma = *sgOptions.Graphics.gammaCorrection;
	if (gCachedGammaValue == curGamma)
		return;
	gCachedGammaValue = curGamma;

	const double g = static_cast<double>(curGamma) / 100.0;
	for (int i = 0; i < 256; i++) {
		gGammaLut[i] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::pow(static_cast<double>(i) / 256.0, g) * 256.0), 0, 255));
	}
}

void ApplyGammaToSystemPaletteFast()
{
	EnsureGammaLutUpdated();
	for (int i = 0; i < 256; i++) {
		system_palette[i].r = gGammaLut[logical_palette[i].r];
		system_palette[i].g = gGammaLut[logical_palette[i].g];
		system_palette[i].b = gGammaLut[logical_palette[i].b];
		system_palette[i].a = SDL_ALPHA_OPAQUE;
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
		ApplyGammaToSystemPaletteFast();
		palette_update(0, 256);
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

	ApplyGammaToSystemPaletteFast();

	// 100% lightning boost on Town world tileset [1..127];
	// 0% on UI/item ramp [128..254] when any UI panel/dialog is open (gentle 28% when closed)
	const int worldStrength = static_cast<int>(strength);
	const int uiStrength = anyUiPanelOpen ? 0 : ((worldStrength * 28) / 100);

	auto boostRange = [](int idxStart, int idxEnd, int str) {
		if (str <= 0)
			return;
		const int addR = (56 * str) / 100;
		const int addG = (70 * str) / 100;
		const int addB = (98 * str) / 100;
		const int multNum = 256 + str;
		for (int i = idxStart; i <= idxEnd; i++) {
			const int r = (static_cast<int>(system_palette[i].r) * multNum) >> 8;
			const int g = (static_cast<int>(system_palette[i].g) * multNum) >> 8;
			const int b = (static_cast<int>(system_palette[i].b) * multNum) >> 8;
			system_palette[i].r = static_cast<Uint8>(std::min(255, r + addR));
			system_palette[i].g = static_cast<Uint8>(std::min(255, g + addG));
			system_palette[i].b = static_cast<Uint8>(std::min(255, b + addB));
		}
	};

	boostRange(1, 127, worldStrength);
	boostRange(128, 254, uiStrength);

	palette_update(0, 256);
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

uint64_t GetClosedRealmWeatherSessionKey()
{
	const uint64_t gameId = GetRealmClient().GetActiveGameId();
	const uint64_t seed = static_cast<uint64_t>(GetClosedRealmWeatherSeed());
	return CosmeticSplitMix64((seed << 32) ^ seed ^ (gameId * 0x9E3779B97F4A7C15ULL) ^ 0x44584557544852ULL);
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
	const int marginX = 144;
	drop.x = static_cast<float>(NextWeatherCosmeticRnd(std::max(1, viewW + marginX * 2)) - marginX);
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

void InitSteamFogBank(SteamFogBank &bank, size_t index)
{
	const int slotX = static_cast<int>((index * 5U + 2U) % MaxSteamFogBanks);
	const int slotY = static_cast<int>((index * 9U + 3U) % MaxSteamFogBanks);
	const int stepX = FogWorldWrapW / static_cast<int>(MaxSteamFogBanks);
	const int stepY = FogWorldWrapH / static_cast<int>(MaxSteamFogBanks);

	bank.worldX = static_cast<float>((slotX * stepX + NextWeatherCosmeticRnd(std::max(1, stepX))) % FogWorldWrapW);
	bank.worldY = static_cast<float>((slotY * stepY + NextWeatherCosmeticRnd(std::max(1, stepY))) % FogWorldWrapH);
	bank.phase = static_cast<float>(NextWeatherCosmeticRnd(628)) * 0.01F;
	bank.phaseSpeed = 0.42F + static_cast<float>(NextWeatherCosmeticRnd(48)) * 0.01F;

	bank.speedMultX = 0.64F + static_cast<float>(NextWeatherCosmeticRnd(79)) * 0.01F;
	bank.driftVelY = -9.5F + static_cast<float>(NextWeatherCosmeticRnd(165)) * 0.1F;
	bank.swayAmpY = 10.0F + static_cast<float>(NextWeatherCosmeticRnd(140)) * 0.1F;
	bank.swayFreq = 0.26F + static_cast<float>(NextWeatherCosmeticRnd(32)) * 0.01F;

	const int shapeRoll = NextWeatherCosmeticRnd(100);
	int baseRx = 48;
	int baseRy = 34;
	if (shapeRoll < 48) {
		baseRx = 38 + NextWeatherCosmeticRnd(17);
		baseRy = 29 + NextWeatherCosmeticRnd(14);
	} else if (shapeRoll < 82) {
		baseRx = 46 + NextWeatherCosmeticRnd(19);
		baseRy = 26 + NextWeatherCosmeticRnd(12);
	} else {
		baseRx = 54 + NextWeatherCosmeticRnd(20);
		baseRy = 22 + NextWeatherCosmeticRnd(10);
	}

	const int spreadX = (baseRx * 42) / 100;
	const int spreadY = (baseRy * 38) / 100;

	bank.puffOffX[0] = static_cast<int8_t>(-spreadX - NextWeatherCosmeticRnd(7));
	bank.puffOffY[0] = static_cast<int8_t>(NextWeatherCosmeticRnd(spreadY + 1) - (spreadY / 2));

	bank.puffOffX[1] = static_cast<int8_t>(-(spreadX / 4) + NextWeatherCosmeticRnd(9) - 4);
	bank.puffOffY[1] = static_cast<int8_t>(-spreadY - NextWeatherCosmeticRnd(5));

	bank.puffOffX[2] = static_cast<int8_t>((spreadX / 4) + NextWeatherCosmeticRnd(9) - 4);
	bank.puffOffY[2] = static_cast<int8_t>(spreadY + NextWeatherCosmeticRnd(5));

	bank.puffOffX[3] = static_cast<int8_t>(spreadX + NextWeatherCosmeticRnd(7));
	bank.puffOffY[3] = static_cast<int8_t>(NextWeatherCosmeticRnd(spreadY + 1) - (spreadY / 2));

	int maxExtentX = 24;
	int maxExtentY = 20;
	for (int i = 0; i < 4; ++i) {
		const int pctX = (i == 1 || i == 2) ? (88 + NextWeatherCosmeticRnd(20)) : (74 + NextWeatherCosmeticRnd(22));
		const int pctY = (i == 1 || i == 2) ? (92 + NextWeatherCosmeticRnd(22)) : (78 + NextWeatherCosmeticRnd(22));
		bank.puffRx[i] = static_cast<int16_t>(std::max(14, (baseRx * pctX) / 100));
		bank.puffRy[i] = static_cast<int16_t>(std::max(12, (baseRy * pctY) / 100));

		maxExtentX = std::max(maxExtentX, std::abs(static_cast<int>(bank.puffOffX[i])) + static_cast<int>(bank.puffRx[i]) + 8);
		maxExtentY = std::max(maxExtentY, std::abs(static_cast<int>(bank.puffOffY[i])) + static_cast<int>(bank.puffRy[i]) + 8);
	}
	bank.boundRx = static_cast<int16_t>(maxExtentX);
	bank.boundRy = static_cast<int16_t>(maxExtentY);

	const bool coolTint = (NextWeatherCosmeticRnd(3) == 0);
	bank.colorIndex = static_cast<uint8_t>((coolTint ? PAL16_BLUE : PAL16_GRAY) + 6 + NextWeatherCosmeticRnd(2));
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

void DrawSingleSteamFogBank(
    const Surface &out,
    const SteamFogBank &bank,
    int screenCx,
    int screenCy,
    std::array<DrawnFogRect, 32> &drawnRects,
    size_t &drawnCount)
{
	int puffCx[4];
	int puffCy[4];
	int invRx2[4];
	int invRy2[4];
	int rawMinX = out.w();
	int rawMaxX = -1;
	int rawMinY = out.h();
	int rawMaxY = -1;

	for (int i = 0; i < 4; ++i) {
		const float angle = bank.phase + static_cast<float>(i) * 1.5707963F;
		const float breathX = std::sin(angle);
		const float breathY = std::cos(angle * 0.85F);
		puffCx[i] = screenCx + static_cast<int>(bank.puffOffX[i]) + static_cast<int>(breathX * 5.0F);
		puffCy[i] = screenCy + static_cast<int>(bank.puffOffY[i]) + static_cast<int>(breathY * 4.5F);

		const int prx = std::max(12, static_cast<int>(bank.puffRx[i]) + static_cast<int>(breathY * 3.0F));
		const int pry = std::max(10, static_cast<int>(bank.puffRy[i]) + static_cast<int>(breathX * 2.5F));
		invRx2[i] = prx * prx;
		invRy2[i] = pry * pry;

		rawMinX = std::min(rawMinX, puffCx[i] - prx);
		rawMaxX = std::max(rawMaxX, puffCx[i] + prx);
		rawMinY = std::min(rawMinY, puffCy[i] - pry - 4);
		rawMaxY = std::max(rawMaxY, puffCy[i] + pry + 4);
	}

	const int minX = std::max(0, rawMinX);
	const int maxX = std::min(out.w() - 1, rawMaxX);
	const int minY = std::max(0, rawMinY);
	const int maxY = std::min(out.h() - 1, rawMaxY);
	if (minX > maxX || minY > maxY)
		return;

	const int bankCx = (rawMinX + rawMaxX) / 2;
	const int bankCy = (rawMinY + rawMaxY) / 2;
	const int bankRx = std::max(16, (rawMaxX - rawMinX) / 2);
	const int bankRy = std::max(14, (rawMaxY - rawMinY) / 2);

	for (size_t r = 0; r < drawnCount; ++r) {
		const float dx = static_cast<float>(bankCx - drawnRects[r].cx);
		const float dy = static_cast<float>(bankCy - drawnRects[r].cy);
		const float sumRx = static_cast<float>(bankRx + drawnRects[r].rx + 8);
		const float sumRy = static_cast<float>(bankRy + drawnRects[r].ry + 8);
		if ((dx * dx) / (sumRx * sumRx) + (dy * dy) / (sumRy * sumRy) < 1.0F) {
			return;
		}
	}
	if (drawnCount < drawnRects.size()) {
		drawnRects[drawnCount++] = DrawnFogRect { bankCx, bankCy, bankRx, bankRy };
	}

	const float pulse = 0.85F + 0.15F * std::sin(bank.phase);
	const int coreCutoff = static_cast<int>(64.0F * pulse);

	for (int y = minY; y <= maxY; ++y) {
		for (int x = minX; x <= maxX; ++x) {
			const int waveOffsetY = (((x - screenCx) * 3 + (y - screenCy) * 2) >> 5) & 1;
			const int wy = y + waveOffsetY;

			int minD2 = 256;
			int secondMinD2 = 256;
			for (int i = 0; i < 4; ++i) {
				const int dy = wy - puffCy[i];
				const int dyNorm = (dy * dy * 256) / invRy2[i];
				if (dyNorm >= secondMinD2)
					continue;
				const int dx = x - puffCx[i];
				const int d2 = (dx * dx * 256) / invRx2[i] + dyNorm;
				if (d2 < minD2) {
					secondMinD2 = minD2;
					minD2 = d2;
				} else if (d2 < secondMinD2) {
					secondMinD2 = d2;
				}
			}

			if (secondMinD2 < 256) {
				minD2 = std::max(0, minD2 - ((256 - secondMinD2) >> 3));
			}

			if (minD2 >= 256)
				continue;

			uint8_t &px = out[{ x, y }];
			if (minD2 < coreCutoff && gWeatherVisibility >= 0.55F) {
				px = Blend12(bank.colorIndex, px);
			} else {
				px = Blend6(bank.colorIndex, px);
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

	if (leveltype != DTYPE_TOWN || setlevel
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
	if (!gbRunGame || leveltype != DTYPE_TOWN || setlevel) {
		ResetWeatherState();
		return;
	}

	EnsureTownPuddleLutInitialized();
	EnsureSnowBlendLutUpdated();

	const int viewW = out.w();
	const int viewH = out.h();
	const uint32_t nowTick = SDL_GetTicks();

	if (!gWeatherInitialized || gLastViewportW != viewW || gLastViewportH != viewH) {
		if (!gHasGameRainRoll) {
			RollSessionWeatherFamily(/*snapBlend=*/true);
		}
		if (!gWeatherInitialized) {
			ScheduleNextLightning(nowTick);
			for (size_t i = 0; i < gSteamFogBanks.size(); ++i) {
				InitSteamFogBank(gSteamFogBanks[i], i);
			}
		}
		gLastViewportW = viewW;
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

	if (gRenderWeatherKind == TownWeatherKind::Clear || gWeatherVisibility <= 0.001F) {
		SyncWeatherAudio();
		return;
	}

	const bool isSnowMode = (gRenderWeatherKind == TownWeatherKind::Snow);
	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);

	const float baseFogWindX = isAshMode
	    ? -(62.0F + 42.0F * gHeavyBlend)
	    : -(15.0F + 11.0F * gHeavyBlend);
	const float wrapW = static_cast<float>(FogWorldWrapW);
	const float wrapH = static_cast<float>(FogWorldWrapH);
	const float halfW = wrapW * 0.5F;
	const float halfH = wrapH * 0.5F;

	for (size_t i = 0; i < gSteamFogBanks.size(); ++i) {
		SteamFogBank &bank = gSteamFogBanks[i];
		bank.phase += bank.phaseSpeed * dt;
		if (bank.phase > 6.2831853F) {
			bank.phase -= 6.2831853F;
		}

		const float waveVelY = isAshMode
		    ? (std::sin(bank.phase * bank.swayFreq + static_cast<float>(i) * 1.3F) * bank.swayAmpY * 1.45F
		        + std::cos(bank.phase * 2.3F + static_cast<float>(i) * 2.1F) * 18.0F)
		    : (std::sin(bank.phase * bank.swayFreq + static_cast<float>(i) * 1.1F) * bank.swayAmpY);
		const float waveVelX = isAshMode
		    ? (std::cos(bank.phase * 0.9F + static_cast<float>(i) * 0.7F) * 26.0F
		        + std::sin(bank.phase * 2.1F + static_cast<float>(i) * 1.7F) * 19.0F)
		    : (std::cos(bank.phase * 0.5F + static_cast<float>(i) * 0.7F) * 3.5F);

		bank.worldX += (baseFogWindX * bank.speedMultX + waveVelX) * dt;
		bank.worldY += (bank.driftVelY + waveVelY) * dt;
	}

	for (int pass = 0; pass < 2; ++pass) {
		for (size_t i = 0; i < gSteamFogBanks.size(); ++i) {
			for (size_t j = i + 1; j < gSteamFogBanks.size(); ++j) {
				SteamFogBank &a = gSteamFogBanks[i];
				SteamFogBank &b = gSteamFogBanks[j];

				float dx = a.worldX - b.worldX;
				if (dx > halfW)
					dx -= wrapW;
				else if (dx < -halfW)
					dx += wrapW;

				float dy = a.worldY - b.worldY;
				if (dy > halfH)
					dy -= wrapH;
				else if (dy < -halfH)
					dy += wrapH;

				const float minSepX = static_cast<float>(a.boundRx + b.boundRx + 26);
				const float minSepY = static_cast<float>(a.boundRy + b.boundRy + 24);
				const float nx = dx / minSepX;
				const float ny = dy / minSepY;
				const float distSq = nx * nx + ny * ny;

				if (distSq < 1.0F) {
					const float dist = std::sqrt(std::max(0.0001F, distSq));
					const float overlap = 1.0F - dist;
					float dirX = nx / dist;
					float dirY = ny / dist;
					if (std::abs(dirY) < 0.35F) {
						dirY = (dirY >= 0.0F) ? 0.55F : -0.55F;
					}
					const float pushX = dirX * overlap * minSepX * 0.52F;
					const float pushY = dirY * overlap * minSepY * 0.58F;
					a.worldX += pushX;
					a.worldY += pushY;
					b.worldX -= pushX;
					b.worldY -= pushY;
				}
			}
		}
	}

	for (auto &bank : gSteamFogBanks) {
		while (bank.worldX < 0.0F)
			bank.worldX += wrapW;
		while (bank.worldX >= wrapW)
			bank.worldX -= wrapW;
		while (bank.worldY < 0.0F)
			bank.worldY += wrapH;
		while (bank.worldY >= wrapH)
			bank.worldY -= wrapH;
	}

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
		const float maxX = static_cast<float>(viewW + marginX);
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
	if (!gbRunGame || leveltype != DTYPE_TOWN || setlevel || !gWeatherInitialized)
		return;

	const bool hasActivePrecip = (gRenderWeatherKind != TownWeatherKind::Clear && gWeatherVisibility > 0.001F);
	const bool hasWetGround = (gGroundWetness > 0.02F);
	if (!hasActivePrecip && !hasWetGround)
		return;

	const bool isWalkableGround = IsOutdoorWalkableGround(tilePosition);
	const bool isWaterOrLowSolid = (!isWalkableGround && IsTownWaterOrLowSolidTile(tilePosition));
	if (!isWalkableGround && !isWaterOrLowSolid)
		return;

	const int viewW = out.w();
	const int viewH = out.h();
	const uint32_t nowTick = gWeatherSimTick;

	// 1. World-locked wet ground darkening & glossy puddle reflections (lingers naturally after Rain stops!)
	if (isWalkableGround && hasWetGround) {
		const int wet256 = std::clamp(static_cast<int>(gGroundWetness * 256.0F), 0, 256);
		const int dampCutoff = 172 - ((wet256 * 54) >> 8);   // 172 -> 118 as town gets soaked
		const int puddleCutoff = 212 - ((wet256 * 34) >> 8); // 212 -> 178 for glossy puddle basins
		const bool lightningSheen = (gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 40);
		const uint8_t puddleSkyCol = lightningSheen
		    ? static_cast<uint8_t>(PAL16_BLUE + 2)
		    : static_cast<uint8_t>(PAL16_BLUE + 5);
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
					// Glossy puddle basin: dark wet bed + cool sky reflection & subtle wind-ripple glint
					const uint8_t wetBed = Blend12(0, curPx);
					if (wetBed != 0)
						curPx = wetBed;
					const bool rippleGlint = (((wx + wy * 2 + static_cast<int>(ripplePhase)) & 15) == 0);
					if (lightningSheen) {
						curPx = Blend25(puddleSkyCol, curPx);
					} else if (rippleGlint) {
						curPx = Blend19(static_cast<uint8_t>(PAL16_GRAY + 3), curPx);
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

	if (!hasActivePrecip)
		return;

	const uint32_t tileSeed = CosmeticFastHash32(static_cast<uint32_t>(tilePosition.x * 73856093 ^ tilePosition.y * 19349663));
	const float visAlpha = GetVisibilityAlphaScale();
	const int visWeight64 = std::clamp(static_cast<int>(visAlpha * 64.0F + 0.5F), 0, 64);
	const int visWeight256 = std::clamp(static_cast<int>(visAlpha * 256.0F + 0.5F), 0, 256);

	if (isWalkableGround && gRenderWeatherKind == TownWeatherKind::Rain && gWeatherVisibility >= 0.35F && (tileSeed & 7U) == 0U) {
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
	if (!gbRunGame || leveltype != DTYPE_TOWN || setlevel || !gWeatherInitialized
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
	const int vis256 = std::clamp(static_cast<int>(visAlpha * 256.0F + 0.5F), 0, 256);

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
				// Compact Layer-0 distant glowing cinder spark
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
			    ? static_cast<uint8_t>(PAL16_BEIGE + 9 + (idx & 3U))
			    : static_cast<uint8_t>(PAL16_GRAY + 7 + (idx & 3U));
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
	if (!gbRunGame || leveltype != DTYPE_TOWN || setlevel || !gWeatherInitialized
	    || gRenderWeatherKind == TownWeatherKind::Clear || gWeatherVisibility <= 0.001F)
		return;

	const int viewW = out.w();
	const int viewH = out.h();
	if (viewW <= 0 || viewH <= 0)
		return;

	// 1. Drifting Rain steam/fog banks (scheduled for 3D Isometric Dual-Deck replacement in Phase 3)
	if (gRenderWeatherKind == TownWeatherKind::Rain) {
		const Point camWorld = CalcCameraWorldPixel(startTilePosition, offset);
		const float rawFogBanks = (static_cast<float>(LightRainFogBankCount)
		                              + static_cast<float>(HeavyRainFogBankCount - LightRainFogBankCount) * gHeavyBlend)
		    * gWeatherVisibility;
		const size_t activeFogBanks = std::min<size_t>(
		    MaxSteamFogBanks,
		    static_cast<size_t>(std::max(0.0F, rawFogBanks + 0.5F)));

		std::array<DrawnFogRect, 32> drawnFogRects {};
		size_t drawnFogCount = 0;

		for (size_t i = 0; i < activeFogBanks; ++i) {
			const SteamFogBank &bank = gSteamFogBanks[i];
			const int baseScreenX = PositiveMod(static_cast<int>(bank.worldX) - camWorld.x, FogWorldWrapW);
			const int baseScreenY = PositiveMod(static_cast<int>(bank.worldY) - camWorld.y, FogWorldWrapH);

			for (int ox = -FogWorldWrapW; ox <= FogWorldWrapW; ox += FogWorldWrapW) {
				const int sx = baseScreenX + ox;
				if (sx + bank.boundRx < 0 || sx - bank.boundRx >= viewW)
					continue;

				for (int oy = -FogWorldWrapH; oy <= FogWorldWrapH; oy += FogWorldWrapH) {
					const int sy = baseScreenY + oy;
					if (sy + bank.boundRy < 0 || sy - bank.boundRy >= viewH)
						continue;

					DrawSingleSteamFogBank(out, bank, sx, sy, drawnFogRects, drawnFogCount);
				}
			}
		}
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
	const int vis256 = std::clamp(static_cast<int>(visAlpha * 256.0F + 0.5F), 0, 256);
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
				// Compact glowing ember spark + wind-aligned red cinder tail (sinusoidal glow pulse)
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
			    ? static_cast<uint8_t>(PAL16_BEIGE + 9 + (idx & 3U))
			    : static_cast<uint8_t>(PAL16_GRAY + 6 + (idx & 3U));
			const uint8_t tailCol = isScorched
			    ? static_cast<uint8_t>(PAL16_BEIGE + 11 + (idx & 3U))
			    : static_cast<uint8_t>(PAL16_GRAY + 9 + (idx & 3U));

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
