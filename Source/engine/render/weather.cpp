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
 *   sparse dirty-block Layer-0 mask clearing, Wu subpixel rain streaks, river/pond Layer-0
 *   raindrop ripples, precomputed snow LUT + 3 crystal templates, smooth cyclic volcanic
 *   AshStorm + glowing ember sparks, 280ms exponential lightning sparing open UI panels,
 *   and OpenAL millibel caching.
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
#include "engine/render/weather_kinematics.hpp"
#include "engine/sound.h"
#include "gmenu.h"
#include "levels/gendung.h"
#include "multi.h"
#include "net/realm_client.h"
#include "options.h"
#include "player.h"
#include "stores.h"
#include "utils/display.h"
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
	float parallaxScale = 0.42F; // 0.25 (Layer 0 far), 0.42 (Layer 1 mid), 0.60 (Layer 2 near camera)
	uint8_t length = 12;
	uint8_t layer = 0;          // 0 = far/occluded, 1 = mid, 2 = near/DoF blurred
	uint8_t colorIndex = PAL16_BLUE + 4;
};

bool gWeatherInitialized = false;
bool gHasGameRainRoll = false;
TownWeatherKind gSessionWeatherFamily = TownWeatherKind::Clear;
TownWeatherKind gTownWeatherKind = TownWeatherKind::Clear;
TownWeatherKind gRenderWeatherKind = TownWeatherKind::Clear;
RainMode gCurrentRainMode = RainMode::Light;
float gHeavyBlend = 0.0F;        // 0.0 = Light, 1.0 = Heavy
float gWeatherVisibility = 0.0F; // 0.0 = Clear/faded out, 1.0 = Full active precipitation
uint32_t gLastWeatherTick = 0;
uint64_t gLastWeatherPerfCounter = 0;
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
	LoopClearDay = 6,
	LoopClearNight = 7,
	WeatherLoopCount = 8
};

constexpr std::array<_sfx_id, WeatherLoopCount> kWeatherLoopSfx = {
	LS_RAINLIGHT,
	LS_RAINHEAVY,
	LS_SNOWLIGHT,
	LS_SNOWHEAVY,
	LS_ASHSTORMLIGHT,
	LS_ASHSTORMHEAVY,
	LS_TRISTRAMDAY,
	LS_TRISTRAMNIGHT,
};

std::array<int, WeatherLoopCount> gLastAppliedLoopVol = {
	INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN
};

bool gHasPrevCamPos = false;
Point gCamWorldPixel { 0, 0 };
WeatherCameraSmoother gWeatherCamSmoother;
float gSmoothedCamVelX = 0.0F;
float gSmoothedCamVelY = 0.0F;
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
	if (TileHasAny(piece, TileProperties::Solid | TileProperties::BlockLight | TileProperties::BlockMissile))
		return false;
	if (dSpecial[tile.x][tile.y] != 0)
		return false;
	if (dObject[tile.x][tile.y] != 0)
		return false;
	// Strictly require open floor-only tiles (no wall/roof/fence/overhang microtiles in mt[2..15]).
	const MICROS &micros = DPieceMicros[piece];
	for (int i = 2; i < MicroTileLen; ++i) {
		if (micros.mt[i] != 0)
			return false;
	}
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

void ClearLightningStateWithoutPaletteUpdate()
{
	gLightningFlashActiveOnPalette = false;
	gActiveAppliedStrength = 0;
	gActiveFlashUiProtected = false;
	gFlashStartTick = 0;
	gFlashTotalEndTick = 0;
	gFlashPeakStrength = 0;
	gSecondaryFlashTick = 0;
	gPendingFlashStrength = 0;
	gPendingThunderTick = 0;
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
	if (bucket < 15U) {
		return TownWeatherKind::Clear; // 15% (0..14)
	}
	if (bucket < 50U) {
		return TownWeatherKind::Rain; // 35% (15..49)
	}
	if (bucket < 80U) {
		return TownWeatherKind::Snow; // 30% (50..79)
	}
	return TownWeatherKind::AshStorm; // 20% (80..99)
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
	}
}

void InitRainDrop(RainDrop &drop, int viewW, int viewH, bool randomY)
{
	const int effW = GetEffectiveWeatherViewportW(viewW);
	const bool isRainMode = (gRenderWeatherKind == TownWeatherKind::Rain);
	const bool isSnowMode = (gRenderWeatherKind == TownWeatherKind::Snow);
	if (isSnowMode) {
		drop.x = static_cast<float>(NextWeatherCosmeticRnd(std::max(1, effW + kSnowWrapMarginX * 2)) - kSnowWrapMarginX);
		drop.y = randomY
		    ? static_cast<float>(NextWeatherCosmeticRnd(std::max(1, viewH + kSnowWrapMarginY * 2)) - kSnowWrapMarginY)
		    : -static_cast<float>(NextWeatherCosmeticRnd(kSnowWrapMarginY));
	} else {
		const int marginX = 144;
		drop.x = static_cast<float>(NextWeatherCosmeticRnd(std::max(1, effW + marginX * 2)) - marginX);
		if (gRenderWeatherKind == TownWeatherKind::AshStorm) {
			drop.y = static_cast<float>(NextWeatherCosmeticRnd(std::max(1, viewH)));
		} else {
			drop.y = randomY
			    ? static_cast<float>(NextWeatherCosmeticRnd(std::max(1, viewH)))
			    : -static_cast<float>(NextWeatherCosmeticRnd(64));
		}
	}

	const int roll = NextWeatherCosmeticRnd(100);
	const int layer0Cutoff = 40;
	const int layer1Cutoff = isRainMode ? 78 : 80;
	if (roll < layer0Cutoff) {
		drop.layer = 0;
		drop.parallaxScale = ComputeWeatherLayerParallaxScale(0U, isRainMode, isSnowMode);
		drop.speedScale = isRainMode
		    ? (ComputeRainLayerSpeedScale(0U) + static_cast<float>(NextWeatherCosmeticRnd(9)) * 0.01F)
		    : (ComputeSnowLayerSpeedScale(0U) + static_cast<float>(NextWeatherCosmeticRnd(5)) * 0.01F);
		drop.length = static_cast<uint8_t>(9 + NextWeatherCosmeticRnd(5));
		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_BLUE : PAL16_GRAY) + 3 + NextWeatherCosmeticRnd(2));
	} else if (roll < layer1Cutoff) {
		drop.layer = 1;
		drop.parallaxScale = ComputeWeatherLayerParallaxScale(1U, isRainMode, isSnowMode);
		drop.speedScale = isRainMode
		    ? (ComputeRainLayerSpeedScale(1U) + static_cast<float>(NextWeatherCosmeticRnd(15)) * 0.01F)
		    : (ComputeSnowLayerSpeedScale(1U) + static_cast<float>(NextWeatherCosmeticRnd(5)) * 0.01F);
		drop.length = static_cast<uint8_t>(17 + NextWeatherCosmeticRnd(8));
		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_BLUE : PAL16_GRAY) + 2 + NextWeatherCosmeticRnd(2));
	} else {
		drop.layer = 2;
		drop.parallaxScale = ComputeWeatherLayerParallaxScale(2U, isRainMode, isSnowMode);
		drop.speedScale = isRainMode
		    ? (ComputeRainLayerSpeedScale(2U) + static_cast<float>(NextWeatherCosmeticRnd(23)) * 0.01F)
		    : (ComputeSnowLayerSpeedScale(2U) + static_cast<float>(NextWeatherCosmeticRnd(5)) * 0.01F);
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

	if (lightGain <= kWeatherAmbienceStopThreshold) {
		StopWeatherLoopSlot(lightSlot);
	} else {
		SetWeatherLoopSlotVolume(lightSlot, -300 + WeatherGainToMillibel(lightGain));
	}

	if (heavyGain <= kWeatherAmbienceStopThreshold) {
		StopWeatherLoopSlot(heavySlot);
	} else {
		SetWeatherLoopSlotVolume(heavySlot, -200 + WeatherGainToMillibel(heavyGain));
	}
}

void PlayClearWeatherLoops(float dayGain, float nightGain)
{
	if (dayGain <= kWeatherAmbienceStopThreshold) {
		StopWeatherLoopSlot(LoopClearDay);
	} else {
		SetWeatherLoopSlotVolume(LoopClearDay, -300 + WeatherGainToMillibel(dayGain));
	}

	if (nightGain <= kWeatherAmbienceStopThreshold) {
		StopWeatherLoopSlot(LoopClearNight);
	} else {
		SetWeatherLoopSlotVolume(LoopClearNight, -300 + WeatherGainToMillibel(nightGain));
	}
}

void SyncWeatherAudio()
{
	const bool isMenuPaused = (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active()));
	const bool isFocused = sound_is_window_focused() && diablo_is_focused();
	if (!gbRunGame || !gbSoundOn || !isFocused || isMenuPaused || leveltype != DTYPE_TOWN || setlevel) {
		StopAllTownWeatherLoops();
		if (!isFocused) {
			StopSFX(LS_THUNDERA);
			StopSFX(LS_THUNDERB);
		}
		return;
	}

	const bool isClearKind = (gRenderWeatherKind == TownWeatherKind::Clear);
	const ClearWeatherAmbienceMix clearMix = ComputeClearWeatherAmbienceGains(
	    isClearKind, gWeatherVisibility, GetTownNightWeight());
	PlayClearWeatherLoops(clearMix.dayGain, clearMix.nightGain);

	if (isClearKind || gWeatherVisibility <= kWeatherAmbienceStopThreshold) {
		StopWeatherLoopSlot(LoopRainLight);
		StopWeatherLoopSlot(LoopRainHeavy);
		StopWeatherLoopSlot(LoopSnowLight);
		StopWeatherLoopSlot(LoopSnowHeavy);
		StopWeatherLoopSlot(LoopAshLight);
		StopWeatherLoopSlot(LoopAshHeavy);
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
			PlotSnowWhitePx(out, center.x - 1, center.y, sw(22));
			PlotSnowWhitePx(out, center.x + 1, center.y, sw(22));
			PlotSnowWhitePx(out, center.x, center.y - 1, sw(22));
			PlotSnowWhitePx(out, center.x, center.y + 1, sw(22));
			break;
		default:
			PlotSnowWhitePx(out, center.x, center.y, sw(24));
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
	const TownWeatherKind prevRenderKind = gRenderWeatherKind;

	// LoadGameLevel() runs while ShowProgress() displays the loading cutscreen.
	// Clear lightning state cleanly WITHOUT calling palette_update() so the live
	// cutscreen palette is never overwritten and destination PaletteFadeIn() uploads
	// the clean next-level palette.
	ClearLightningStateWithoutPaletteUpdate();

	if (gbIsClosedRealm) {
		SyncClosedRealmWeather(/*snapBlend=*/true);
		if (gRenderWeatherKind != prevRenderKind) {
			gWeatherInitialized = false;
		}
		gInDungeon = (levelType != DTYPE_TOWN || setlevel);
		gDungeonEnterTick = 0;
		gAccumulatedDungeonMs = 0;
		if (levelType != DTYPE_TOWN || setlevel) {
			StopAllTownWeatherLoops();
			StopSFX(LS_THUNDERA);
			StopSFX(LS_THUNDERB);
			gHasPrevCamPos = false;
			gWeatherCamSmoother.reset();
			gSmoothedCamVelX = 0.0F;
			gSmoothedCamVelY = 0.0F;
			gLastWeatherPerfCounter = 0;
		} else {
			StopSFX(LS_LAVABUBBLES);
			gCachedSnowLutPaletteVersion = 0xFFFFFFFFU;
			gHasPrevCamPos = false;
			gWeatherCamSmoother.reset();
			gSmoothedCamVelX = 0.0F;
			gSmoothedCamVelY = 0.0F;
			gLastWeatherPerfCounter = 0;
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
		StopAllTownWeatherLoops();
		StopSFX(LS_THUNDERA);
		StopSFX(LS_THUNDERB);
		gHasPrevCamPos = false;
		gWeatherCamSmoother.reset();
		gSmoothedCamVelX = 0.0F;
		gSmoothedCamVelY = 0.0F;
		gLastWeatherPerfCounter = 0;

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
		if (gRenderWeatherKind != prevRenderKind) {
			gWeatherInitialized = false;
		}
		gHasPrevCamPos = false;
		gWeatherCamSmoother.reset();
		gSmoothedCamVelX = 0.0F;
		gSmoothedCamVelY = 0.0F;
		gLastWeatherPerfCounter = 0;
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
	gWeatherCamSmoother.reset();
	gSmoothedCamVelX = 0.0F;
	gSmoothedCamVelY = 0.0F;
	gLastWeatherPerfCounter = 0;
	gSecondaryFlashTick = 0;
	gPendingThunderTick = 0;
	gFlashPeakStrength = 0;
}

void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacement offset)
{
	if (!*sgOptions.Graphics.weatherEffects || !gbRunGame || leveltype != DTYPE_TOWN || setlevel) {
		ResetWeatherState();
		return;
	}

	const uint32_t nowTick = SDL_GetTicks();
	const uint64_t nowPerf = SDL_GetPerformanceCounter();
	const uint64_t perfFreq = SDL_GetPerformanceFrequency();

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
		gHasPrevCamPos = false;
		gWeatherCamSmoother.reset();
		gSmoothedCamVelX = 0.0F;
		gSmoothedCamVelY = 0.0F;
		gWeatherInitialized = true;
		gLastWeatherTick = nowTick;
		gLastWeatherPerfCounter = nowPerf;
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

	float dt = static_cast<float>(dtMs) * 0.001F;
	if (perfFreq > 0ULL && gLastWeatherPerfCounter != 0ULL && nowPerf >= gLastWeatherPerfCounter) {
		const double rawDt = static_cast<double>(nowPerf - gLastWeatherPerfCounter) / static_cast<double>(perfFreq);
		dt = (rawDt > 0.1) ? 0.033F : static_cast<float>(rawDt);
	}
	gLastWeatherPerfCounter = nowPerf;

	if (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active())) {
		gHasPrevCamPos = false;
		gWeatherCamSmoother.reset();
		gSmoothedCamVelX = 0.0F;
		gSmoothedCamVelY = 0.0F;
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

	int rawCamDeltaX = 0;
	int rawCamDeltaY = 0;
	bool camDiscontinuous = !gHasPrevCamPos;
	if (gHasPrevCamPos) {
		const bool panelOrZoomShifted = (curLeftPanel != gPrevLeftPanelOpen)
		    || (curRightPanel != gPrevRightPanelOpen)
		    || (curZoom != gPrevZoomActive);
		if (panelOrZoomShifted) {
			camDiscontinuous = true;
		} else {
			rawCamDeltaX = newCamWorldPixel.x - gCamWorldPixel.x;
			rawCamDeltaY = newCamWorldPixel.y - gCamWorldPixel.y;
		}
	}
	const bool isSnowMode = (gRenderWeatherKind == TownWeatherKind::Snow);
	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);

	float camDeltaX = 0.0F;
	float camDeltaY = 0.0F;
	if (isSnowMode) {
		gWeatherCamSmoother.reset();
		ComputeDirectSnowCameraDelta(rawCamDeltaX, rawCamDeltaY, camDiscontinuous, camDeltaX, camDeltaY);
		gSmoothedCamVelX = 0.0F;
		gSmoothedCamVelY = 0.0F;
	} else {
		gWeatherCamSmoother.step(rawCamDeltaX, rawCamDeltaY, dt, camDiscontinuous, camDeltaX, camDeltaY);
		if (dt > 1e-4F) {
			gSmoothedCamVelX = camDeltaX / dt;
			gSmoothedCamVelY = camDeltaY / dt;
		} else {
			gSmoothedCamVelX = 0.0F;
			gSmoothedCamVelY = 0.0F;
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

	const float zoomKinScale = curZoom ? 0.62F : 1.00F;
	// Snow uses medium 3-layer fall speeds (Light 68 px/s, Heavy 84 px/s; layers 0.68 / 0.96 / 1.30);
	// Rain uses Light 460 px/s, Heavy 488 px/s with distinct 3-layer separation (0.72 / 1.06 / 1.75).
	const float baseFallSpeed = ComputeWeatherBaseFallSpeed(isSnowMode, gHeavyBlend, curZoom);
	const int marginX = 144;
	const size_t activeDropCount = GetActiveWeatherDropCount(viewW, viewH);
	const float simSec = static_cast<float>(gWeatherSimTick) * 0.001F;

	for (size_t i = 0; i < activeDropCount; ++i) {
		RainDrop &drop = gRainDrops[i];
		float vy = baseFallSpeed * drop.speedScale;
		float vx = vy * GetLayerBaseSlant(drop.layer, gHeavyBlend);
		if (isSnowMode) {
			vx = ComputeSnowHorizontalVelocity(drop.layer, i, simSec, gHeavyBlend, curZoom);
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

		// Rain uses sub-1.0x horizontal parallax (0.25/0.42/0.60) with collinear velocity-aligned
		// streaks; Snow uses world-anchored / overhead foreground parallax (1.00/1.10/1.22, strictly >= 1.0)
		// with isotropic 1.00x camera tracking on both axes so flakes never follow/drag with the player.
		const float camTrackX = isSnowMode
		    ? kSnowCamTrackX
		    : (isAshMode ? kAirborneAshCamTrackX : kAirborneRainSnowCamTrackX);
		const float camTrackY = isSnowMode
		    ? kSnowCamTrackY
		    : (isAshMode ? kAirborneAshCamTrackY : kAirborneRainSnowCamTrackY);
		const float parallaxScale = isSnowMode
		    ? ComputeWeatherLayerParallaxScale(drop.layer, /*isRainMode=*/false, /*isSnowMode=*/true)
		    : drop.parallaxScale;
		StepAirborneWeatherParticle(
		    drop.x,
		    drop.y,
		    vx,
		    vy,
		    dt,
		    camDeltaX,
		    camDeltaY,
		    parallaxScale,
		    camTrackX,
		    camTrackY,
		    isAshMode,
		    isSnowMode);

		if (isSnowMode) {
			const float minX = static_cast<float>(-kSnowWrapMarginX);
			const float maxX = static_cast<float>(effViewW + kSnowWrapMarginX);
			const float minY = static_cast<float>(-kSnowWrapMarginY);
			const float maxY = static_cast<float>(viewH + kSnowWrapMarginY);
			bool wrappedX = false;
			bool wrappedY = false;
			drop.x = WrapWeatherCoord(drop.x, minX, maxX, wrappedX);
			drop.y = WrapWeatherCoord(drop.y, minY, maxY, wrappedY);
			if (wrappedX && !wrappedY) {
				drop.y = minY + static_cast<float>(NextWeatherCosmeticRnd(std::max(1, viewH + kSnowWrapMarginY * 2)));
			} else if (wrappedY && !wrappedX) {
				drop.x = minX + static_cast<float>(NextWeatherCosmeticRnd(std::max(1, effViewW + kSnowWrapMarginX * 2)));
			}
			continue;
		}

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
	if (!*sgOptions.Graphics.weatherEffects || !gbRunGame || leveltype != DTYPE_TOWN || setlevel || !gWeatherInitialized
	    || gRenderWeatherKind == TownWeatherKind::Clear || gWeatherVisibility <= 0.001F)
		return;

	const bool isWalkableGround = IsOutdoorWalkableGround(tilePosition);
	const bool isWaterOrLowSolid = (!isWalkableGround && IsTownWaterOrLowSolidTile(tilePosition));
	if (!isWalkableGround && !isWaterOrLowSolid)
		return;

	const int viewW = out.w();
	const int viewH = out.h();
	const uint32_t nowTick = gWeatherSimTick;
	const int tileShade = GetTownTileLight(tilePosition);

	const uint32_t tileSeed = CosmeticFastHash32(static_cast<uint32_t>(tilePosition.x * 73856093 ^ tilePosition.y * 19349663));
	const float visAlpha = GetVisibilityAlphaScale();
	const int visWeight64 = std::clamp(static_cast<int>(visAlpha * 64.0F + 0.5F), 0, 64);
	const int rawVis256 = std::clamp(static_cast<int>(visAlpha * 256.0F + 0.5F), 0, 256);
	// Settling snow gleams brightly inside lantern pools (tileShade <= 1) and softens to moonlit silver in dark snowfields
	const int groundSnowScale = (gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 32)
	    ? 256
	    : std::clamp(256 - std::max(0, tileShade - 1) * 22, 140, 256);
	const int visWeight256 = (rawVis256 * groundSnowScale) >> 8;

	const bool isSnow = (gRenderWeatherKind == TownWeatherKind::Snow);
	const bool isAsh = (gRenderWeatherKind == TownWeatherKind::AshStorm);
	// Strictly walkable unobstructed Town ground ONLY — never on buildings, roofs, walls, fences, trees, barrels, or water/props.
	if (isWalkableGround) {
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

			if ((cycleRoll % 1000U) >= baseThresholdPermille)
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
	const float baseSlant0 = GetLayerBaseSlant(0, gHeavyBlend);
	const float rainBaseFallSpeed = ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, gHeavyBlend, isZoomed);
	const size_t activeDropCount = GetActiveWeatherDropCount(viewW, viewH);
	const float visAlpha = GetVisibilityAlphaScale();
	const int vis64 = std::clamp(static_cast<int>(visAlpha * 64.0F + 0.5F), 0, 64);
	const int ambientShade = GetTownAmbientShade();
	const int nightSnowScale = (gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 32)
	    ? 256
	    : std::clamp(256 - std::max(0, ambientShade - 1) * 22, 144, 256);
	const int vis256 = (std::clamp(static_cast<int>(visAlpha * 256.0F + 0.5F), 0, 256) * nightSnowScale) >> 8;
	const int nightAshShift = (ambientShade >= 3) ? 2 : 0;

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

		if (isSnowMode) {
			const int x0 = static_cast<int>(std::floor(drop.x + 0.5F));
			const int y0 = static_cast<int>(std::floor(drop.y + 0.5F));
			const SnowFlakeStamp stamp = GetSnowFlakeStamp(0U, static_cast<uint8_t>(idx % 3U), isZoomed);
			for (size_t p = 0; p < stamp.count; ++p) {
				const uint8_t w = static_cast<uint8_t>(std::clamp((static_cast<int>(stamp.pixels[p].weight) * vis256) >> 8, 0, 240));
				if (w > 8U) {
					recordBgEntry(x0 + stamp.pixels[p].dx, y0 + stamp.pixels[p].dy, 1U, w);
				}
			}
			continue;
		}

		if (isAshMode) {
			const int x0 = static_cast<int>(drop.x);
			const int y0 = static_cast<int>(drop.y);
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

		// Layer 0 Wu subpixel anti-aliased rain streak (velocity-aligned slant + subpixel Y-phase lock)
		const float dropVy = rainBaseFallSpeed * drop.speedScale;
		const float slant0 = ComputeRainApparentSlant(
		    baseSlant0, dropVy, drop.parallaxScale, gSmoothedCamVelX, gSmoothedCamVelY,
		    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
		const float yFloor = std::floor(drop.y);
		const int y0 = static_cast<int>(yFloor);
		const float xAtY0 = drop.x - (drop.y - yFloor) * slant0;
		const int rawLen = static_cast<int>(drop.length);
		const int len = isZoomed ? std::max(4, (rawLen * 17) >> 5) : rawLen;
		for (int i = 0; i < len; ++i) {
			const float fx = xAtY0 + static_cast<float>(i) * slant0;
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

void DrawWeatherAir(const Surface &out, Point /*startTilePosition*/, Displacement /*offset*/)
{
	if (!*sgOptions.Graphics.weatherEffects || !gbRunGame || leveltype != DTYPE_TOWN || setlevel || !gWeatherInitialized
	    || gRenderWeatherKind == TownWeatherKind::Clear || gWeatherVisibility <= 0.001F)
		return;

	const int viewW = out.w();
	const int viewH = out.h();
	if (viewW <= 0 || viewH <= 0)
		return;

	// Midground (Layer 1) and Near-Camera DoF Foreground (Layer 2)
	const bool isSnowMode = (gRenderWeatherKind == TownWeatherKind::Snow);
	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);
	const bool isZoomed = *sgOptions.Graphics.zoom;
	const float baseSlant1 = GetLayerBaseSlant(1, gHeavyBlend);
	const float baseSlant2 = GetLayerBaseSlant(2, gHeavyBlend);
	const float rainBaseFallSpeed = ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, gHeavyBlend, isZoomed);
	const size_t activeDropCount = GetActiveWeatherDropCount(viewW, viewH);
	const float visAlpha = GetVisibilityAlphaScale();
	const int vis64 = std::clamp(static_cast<int>(visAlpha * 64.0F + 0.5F), 0, 64);
	const int ambientShade = GetTownAmbientShade();
	const int nightSnowScale = (gLightningFlashActiveOnPalette && gActiveAppliedStrength >= 32)
	    ? 256
	    : std::clamp(256 - std::max(0, ambientShade - 1) * 22, 148, 256);
	const int vis256 = (std::clamp(static_cast<int>(visAlpha * 256.0F + 0.5F), 0, 256) * nightSnowScale) >> 8;
	const int nightAshShift = (ambientShade >= 3) ? 2 : 0;
	const float simSec = static_cast<float>(gWeatherSimTick) * 0.001F;

	static constexpr int kRotX[4] = { 1, -1, -1, 1 };
	static constexpr int kRotY[4] = { 1, 1, -1, -1 };
	const uint32_t tumbleStep = gWeatherSimTick / 96U;

	for (size_t idx = 0; idx < activeDropCount; ++idx) {
		const RainDrop &drop = gRainDrops[idx];
		if (drop.layer == 0)
			continue;

		if (isSnowMode) {
			const int x0 = static_cast<int>(std::floor(drop.x + 0.5F));
			const int y0 = static_cast<int>(std::floor(drop.y + 0.5F));
			if (x0 < -6 || x0 >= viewW + 6 || y0 < -6 || y0 >= viewH + 6)
				continue;

			const SnowFlakeStamp stamp = GetSnowFlakeStamp(drop.layer, static_cast<uint8_t>(idx % 3U), isZoomed);
			for (size_t p = 0; p < stamp.count; ++p) {
				const int w = (static_cast<int>(stamp.pixels[p].weight) * vis256) >> 8;
				PlotSnowWhitePx(out, x0 + stamp.pixels[p].dx, y0 + stamp.pixels[p].dy, w);
			}
			continue;
		}

		if (isAshMode) {
			const int x0 = static_cast<int>(drop.x);
			const int y0 = static_cast<int>(drop.y);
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
		// Align streak slope to exact smoothed screen-space velocity + subpixel Y-phase lock
		// so consecutive frames glide collinearly with zero parallel-line strobe.
		const float baseSlant = (drop.layer == 1) ? baseSlant1 : baseSlant2;
		const float dropVy = rainBaseFallSpeed * drop.speedScale;
		const float slant = ComputeRainApparentSlant(
		    baseSlant, dropVy, drop.parallaxScale, gSmoothedCamVelX, gSmoothedCamVelY,
		    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
		const float yFloor = std::floor(drop.y);
		const int y0 = static_cast<int>(yFloor);
		const float xAtY0 = drop.x - (drop.y - yFloor) * slant;
		const int rawLen = static_cast<int>(drop.length);
		const int len = isZoomed ? std::max(5, (rawLen * 17) >> 5) : rawLen;
		const uint8_t tipSpecCol = static_cast<uint8_t>(PAL16_GRAY + 2);
		for (int i = 0; i < len; ++i) {
			const float fx = xAtY0 + static_cast<float>(i) * slant;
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
				int centerW = 28;
				if (isTip) {
					centerW = 36;
				} else if (i * 4 < len) {
					centerW = 10 + (18 * i * 4) / std::max(1, len);
				} else if (i * 5 > len * 4) {
					centerW = 21;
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
