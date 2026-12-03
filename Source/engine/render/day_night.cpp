/**
 * @file day_night.cpp
 *
 * Implementation of the Tristram 24-minute Day & Night cycle, render-only Town lighting,
 * Purkinje cool-moonlit / warm-lantern dual-temperature palette grading, and weather
 * storm-overcast darkening.
 *
 * MULTIPLAYER DETERMINISM INVARIANT:
 * Uses strictly isolated client-side cosmetic clocks and PRNGs (cosmetic_rng.hpp).
 * Never calls the core gameplay LCG and never mutates dLight, dPreLight, Lights[],
 * dFlags, save files, network packets, or gameplay tables.
 */
#include "engine/render/day_night.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>

#include <SDL.h>

#include "control.h"
#include "diablo.h"
#include "engine/backbuffer_state.hpp"
#include "engine/palette.h"
#include "engine/render/cosmetic_rng.hpp"
#include "engine/render/scrollrt.h"
#include "engine/render/weather.h"
#include "gmenu.h"
#include "levels/gendung.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "missiles.h"
#include "multi.h"
#include "net/realm_client.h"
#include "objects.h"
#include "options.h"
#include "player.h"
#include "stores.h"
#include "towners.h"

namespace devilution {

namespace {

// 24 real-time minutes = 1 full 24-hour Sanctuary day/night cycle in Tristram
constexpr uint64_t TownDayNightPeriodSeconds = 1440ULL;
constexpr uint64_t TownDayNightPeriodMs = TownDayNightPeriodSeconds * 1000ULL;
constexpr uint32_t MinDungeonTimeForClockAdvanceMs = 60000U;

struct DayNightEval {
	float dawnWeight = 0.0F;  // 0..1 rose-gold dawn warmth
	float duskWeight = 0.0F;  // 0..1 Sanctuary crimson-amber sunset warmth
	float nightWeight = 0.0F; // 0..1 moonlit night / warm-lantern core state
	float rainOvercast = 0.0F;
	float ashOvercast = 0.0F;
	float snowOvercast = 0.0F;
	int timeAmbientShade = 0;      // 0..5 from time-of-day
	int stormAmbientShade = 0;     // 0..3 from rain/ash/blizzard cloud cover
	int baseAmbientShade = 0;      // 0..6 combined before lightning lift
	int effectiveAmbientShade = 0; // 0..6 after lightning shadow-fill lift
	uint8_t lightningStrength = 0;
};

bool gBaseTownPaletteCaptured = false;
std::array<SDL_Color, 256> gBaseTownOrigPalette {};

PauseSafeVisualClock gSpDayNightClock;
CosmeticPrng gHearthFlickerPrng;
bool gDayNightSeeded = false;
uint64_t gSpInitialOffsetMs = 0;
uint64_t gSpDungeonBonusMs = 0;
bool gInDungeonForClock = false;
uint32_t gDungeonClockEnterTick = 0;
uint32_t gDungeonClockAccumMs = 0;

// Monotonic sub-second interpolation for Closed Realm UTC seconds
uint64_t gLastUtcEpochSec = 0;
uint32_t gLastUtcChangeTick = 0;

// Gamma LUT cache for O(256) ComposeTownSystemPalette
int gCachedGammaSetting = -1;
std::array<uint8_t, 256> gDayNightGammaLut {};
int gLastSeenGamma = -1;

// Quantized palette/LightTable rebuild cache
uint32_t gAppliedPaletteStateKey = 0xFFFFFFFFU;
uint8_t gLastAppliedLightningStrength = 0;
bool gLastAppliedUiProtected = false;
bool gHasComposedSystemPalette = false;

// Render-only Town lighting buffers (strictly < LightsMax [15]; never touches dLight!)
uint8_t gTownStaticLight[MAXDUNX][MAXDUNY] {};
uint8_t gTownLight[MAXDUNX][MAXDUNY] {};
bool gTownLightAllZero = true;
int gCachedStaticAmbientShade = -1;
uint8_t gCachedStaticWarpMask = 0xFFU;
int gCachedStaticObjCount = -1;
int gCurrentEffectiveAmbientShade = 0;
float gCurrentTownNightWeight = 0.0F;

// Subtle 16 Hz hearth/forge flicker offsets
uint32_t gLastFlickerStepTick = 0;
float gForgeFlickerDelta = 0.0F;
float gTavernFlickerDelta = 0.0F;
float gCauldronFlickerDelta = 0.0F;

inline float SmoothStep01(float x)
{
	const float t = std::clamp(x, 0.0F, 1.0F);
	return t * t * (3.0F - 2.0F * t);
}

inline float BellCurve01(float x, float start, float peak, float end)
{
	if (x <= start || x >= end)
		return 0.0F;
	if (x < peak)
		return SmoothStep01((x - start) / std::max(0.0001F, peak - start));
	return 1.0F - SmoothStep01((x - peak) / std::max(0.0001F, end - peak));
}

void EnsureGammaLutReady()
{
	const int curGamma = *sgOptions.Graphics.gammaCorrection;
	if (gCachedGammaSetting == curGamma)
		return;
	gCachedGammaSetting = curGamma;

	if (curGamma == 100) {
		for (int i = 0; i < 256; ++i) {
			gDayNightGammaLut[i] = static_cast<uint8_t>(i);
		}
		return;
	}

	const double invGamma = static_cast<double>(curGamma) / 100.0;
	for (int i = 0; i < 256; ++i) {
		const int mapped = static_cast<int>(std::pow(static_cast<double>(i) / 256.0, invGamma) * 256.0);
		gDayNightGammaLut[i] = static_cast<uint8_t>(std::clamp(mapped, 0, 255));
	}
}

void EnsureDayNightSeeded()
{
	if (gDayNightSeeded)
		return;

	uint64_t rawSeed = 0;
	if (gbIsClosedRealm) {
		rawSeed = GetClosedRealmWeatherSessionKey() ^ 0x4441594E49474854ULL;
	} else if (gbIsMultiplayer) {
		// Deterministic across LAN/TCP co-op peers using read-only level 0 seed hash
		rawSeed = CosmeticSplitMix64(static_cast<uint64_t>(glSeedTbl[0]) ^ 0x4441594E49474854ULL);
	} else {
		rawSeed = CosmeticSplitMix64(
		    static_cast<uint64_t>(SDL_GetPerformanceCounter())
		    ^ (static_cast<uint64_t>(SDL_GetTicks()) << 32)
		    ^ 0x53414E4354554152ULL);
	}

	gSpInitialOffsetMs = rawSeed % TownDayNightPeriodMs;
	gHearthFlickerPrng.seed(rawSeed ^ 0xF11C4E52A93B7D15ULL);
	gSpDayNightClock.reset(SDL_GetTicks());
	gDayNightSeeded = true;
}

float SampleNormalizedCyclePhase(uint32_t nowTick, bool isPaused)
{
	EnsureDayNightSeeded();

	if (gbIsClosedRealm) {
		const uint64_t sessionKey = GetClosedRealmWeatherSessionKey();
		const uint64_t sessionOffsetMs = (CosmeticSplitMix64(sessionKey ^ 0x4441594E49474854ULL) % TownDayNightPeriodSeconds) * 1000ULL;

		const std::time_t nowEpoch = std::time(nullptr);
		const uint64_t utcSec = (nowEpoch > 0) ? static_cast<uint64_t>(nowEpoch) : 0ULL;
		if (utcSec != gLastUtcEpochSec) {
			gLastUtcEpochSec = utcSec;
			gLastUtcChangeTick = nowTick;
		}
		const uint32_t subSecMs = std::min<uint32_t>(999U, nowTick - gLastUtcChangeTick);
		const uint64_t totalMs = (utcSec * 1000ULL + static_cast<uint64_t>(subSecMs) + sessionOffsetMs) % TownDayNightPeriodMs;
		return static_cast<float>(totalMs) / static_cast<float>(TownDayNightPeriodMs);
	}

	const uint64_t elapsedVisualMs = gSpDayNightClock.advance(nowTick, isPaused);
	const uint64_t totalMs = (gSpInitialOffsetMs + gSpDungeonBonusMs + elapsedVisualMs) % TownDayNightPeriodMs;
	return static_cast<float>(totalMs) / static_cast<float>(TownDayNightPeriodMs);
}

DayNightEval EvaluateCurrentTownState(uint32_t nowTick, bool isPaused)
{
	DayNightEval ev {};

	if (*sgOptions.Graphics.dayNightCycle) {
		const float phase = SampleNormalizedCyclePhase(nowTick, isPaused);

		// Cycle layout across [0.0, 1.0) = 24 real-time minutes:
		// [0.000, 0.290): Full Day (shade 0)
		// [0.290, 0.435): Golden Hour -> Sanctuary Crimson-Amber Sunset -> Dusk (shade 0 -> 4)
		// [0.435, 0.855): Moonlit Sanctuary Night (shade 4 -> 5 at midnight -> 4)
		// [0.855, 1.000): Pre-Dawn Indigo -> Rose-Gold Dawn -> Morning (shade 4 -> 0)
		ev.duskWeight = BellCurve01(phase, 0.275F, 0.365F, 0.460F);
		ev.dawnWeight = BellCurve01(phase, 0.840F, 0.930F, 1.000F);

		float rawTimeShade = 0.0F;
		if (phase < 0.290F) {
			rawTimeShade = 0.0F;
			ev.nightWeight = 0.0F;
		} else if (phase < 0.435F) {
			const float u = SmoothStep01((phase - 0.290F) / (0.435F - 0.290F));
			rawTimeShade = 4.0F * u;
			ev.nightWeight = SmoothStep01((phase - 0.355F) / (0.435F - 0.355F));
		} else if (phase < 0.855F) {
			const float midArch = std::sin(((phase - 0.435F) / (0.855F - 0.435F)) * 3.14159265F);
			rawTimeShade = 4.0F + 1.0F * midArch; // 4 at early/late night, 5 around midnight
			ev.nightWeight = 1.0F;
		} else {
			const float u = SmoothStep01((phase - 0.855F) / (1.000F - 0.855F));
			rawTimeShade = 4.0F * (1.0F - u);
			ev.nightWeight = 1.0F - SmoothStep01((phase - 0.855F) / (0.935F - 0.855F));
		}

		ev.timeAmbientShade = std::clamp(static_cast<int>(std::lround(rawTimeShade)), 0, 5);
	}

	TownWeatherKind weatherKind = TownWeatherKind::Clear;
	float weatherVis = 0.0F;
	float heavyBlend = 0.0F;
	uint8_t lightningStrength = 0;
	GetWeatherOvercastState(weatherKind, weatherVis, heavyBlend, lightningStrength);
	ev.lightningStrength = lightningStrength;

	if (weatherVis > 0.01F) {
		if (weatherKind == TownWeatherKind::Rain) {
			// Light Rain -> gentle overcast (shade 1); Heavy Rain -> brooding storm gloom (shade 3)
			ev.rainOvercast = std::clamp(weatherVis * (0.38F + 0.62F * heavyBlend), 0.0F, 1.0F);
			ev.stormAmbientShade = std::clamp(static_cast<int>(std::lround(weatherVis * (1.0F + 2.0F * heavyBlend))), 0, 3);
		} else if (weatherKind == TownWeatherKind::AshStorm) {
			ev.ashOvercast = std::clamp(weatherVis * (0.35F + 0.65F * heavyBlend), 0.0F, 1.0F);
			ev.stormAmbientShade = std::clamp(static_cast<int>(std::lround(weatherVis * (1.0F + 1.0F * heavyBlend))), 0, 2);
		} else if (weatherKind == TownWeatherKind::Snow) {
			ev.snowOvercast = std::clamp(weatherVis * (0.25F + 0.75F * heavyBlend), 0.0F, 1.0F);
			ev.stormAmbientShade = std::clamp(static_cast<int>(std::lround(weatherVis * (0.35F + 0.65F * heavyBlend))), 0, 1);
		}
	}

	// Combine time-of-day shade (0..5) and storm-overcast shade (0..3) cleanly within 0..6:
	const int hiShade = std::max(ev.timeAmbientShade, ev.stormAmbientShade);
	const int loShade = std::min(ev.timeAmbientShade, ev.stormAmbientShade);
	ev.baseAmbientShade = std::clamp(hiShade + ((loShade > 0) ? ((loShade + 1) / 2) : 0), 0, 6);

	// Lightning strikes briefly lift ambient Town shadow depth within [0..6]
	const int lightningLift = (lightningStrength > 0) ? ((static_cast<int>(lightningStrength) * 4) / 150) : 0;
	ev.effectiveAmbientShade = std::clamp(ev.baseAmbientShade - lightningLift, 0, 6);

	return ev;
}

uint32_t PackQuantizedStateKey(const DayNightEval &ev)
{
	const uint32_t qDawn = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(ev.dawnWeight * 16.0F)), 0, 16));
	const uint32_t qDusk = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(ev.duskWeight * 16.0F)), 0, 16));
	const uint32_t qNight = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(ev.nightWeight * 16.0F)), 0, 16));
	const uint32_t qRain = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(ev.rainOvercast * 16.0F)), 0, 16));
	const uint32_t qAsh = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(ev.ashOvercast * 16.0F)), 0, 16));
	const uint32_t qSnow = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(ev.snowOvercast * 16.0F)), 0, 16));

	return qDawn
	    | (qDusk << 5U)
	    | (qNight << 10U)
	    | (qRain << 15U)
	    | (qAsh << 20U)
	    | (qSnow << 25U);
}

/**
 * Grades ONLY world tileset entries orig_palette[1..127] from pristine gBaseTownOrigPalette.
 * Index 0 (black/transparent) and indices [128..255] (UI panels, orbs, text, items) stay
 * 100% untouched. At Night, [1..127] hold a subtle warm hearth-fire golden balance so tiles
 * inside lantern cores (LightTables[0..2]) glow warmly while MakeTownLightTable() shifts
 * outer shades [3..14] into cool Purkinje moonlight.
 */
void GradeTownWorldPalette(const DayNightEval &ev)
{
	if (!gBaseTownPaletteCaptured)
		return;

	orig_palette[0] = gBaseTownOrigPalette[0];
	for (int i = 128; i < 256; ++i) {
		orig_palette[i] = gBaseTownOrigPalette[i];
	}

	const bool isPureDayClear = (ev.dawnWeight <= 0.01F && ev.duskWeight <= 0.01F && ev.nightWeight <= 0.01F
	    && ev.rainOvercast <= 0.01F && ev.ashOvercast <= 0.01F && ev.snowOvercast <= 0.01F);
	if (isPureDayClear) {
		for (int i = 1; i < 128; ++i) {
			orig_palette[i] = gBaseTownOrigPalette[i];
		}
		return;
	}

	// Preserve warm lantern/doorway cores while applying smooth 24-bit RGB night & storm exposure
	const float dayRainFactor = ev.rainOvercast * (1.0F - 0.55F * ev.nightWeight);
	const float exposure = std::clamp(1.0F - 0.36F * ev.nightWeight - 0.16F * dayRainFactor, 0.50F, 1.00F);
	const float desat = std::clamp(
	    dayRainFactor * 0.24F + ev.ashOvercast * 0.16F + ev.snowOvercast * 0.14F,
	    0.0F,
	    0.34F);

	for (int i = 1; i < 128; ++i) {
		const SDL_Color &base = gBaseTownOrigPalette[i];
		float r = static_cast<float>(base.r);
		float g = static_cast<float>(base.g);
		float b = static_cast<float>(base.b);

		const float luma = 0.299F * r + 0.587F * g + 0.114F * b;
		const float lumaGate = std::clamp(luma / 96.0F, 0.0F, 1.0F);

		// 1. Overcast sky desaturation (Rain / Ash / Blizzard)
		if (desat > 0.001F) {
			r = r + (luma - r) * desat;
			g = g + (luma - g) * desat;
			b = b + (luma - b) * desat;
		}

		// 2. Weather overcast color temperature (daytime storm gloom / volcanic haze / winter sky)
		if (dayRainFactor > 0.001F) {
			r *= (1.0F - 0.10F * dayRainFactor);
			g *= (1.0F - 0.05F * dayRainFactor);
			b *= (1.0F + 0.05F * dayRainFactor);
		}
		if (ev.ashOvercast > 0.001F) {
			r = r * (1.0F + 0.03F * ev.ashOvercast) + 3.0F * ev.ashOvercast * lumaGate;
			g *= (1.0F - 0.06F * ev.ashOvercast);
			b *= (1.0F - 0.13F * ev.ashOvercast);
		}
		if (ev.snowOvercast > 0.001F) {
			r *= (1.0F - 0.05F * ev.snowOvercast);
			g *= (1.0F - 0.02F * ev.snowOvercast);
			b = b * (1.0F + 0.06F * ev.snowOvercast) + 2.5F * ev.snowOvercast * lumaGate;
		}

		// 3. Dawn rose-gold warmth
		if (ev.dawnWeight > 0.001F) {
			r = r * (1.0F + 0.08F * ev.dawnWeight) + 5.5F * ev.dawnWeight * lumaGate;
			g = g * (1.0F - 0.01F * ev.dawnWeight) + 1.0F * ev.dawnWeight * lumaGate;
			b = b * (1.0F - 0.04F * ev.dawnWeight) + 2.5F * ev.dawnWeight * lumaGate;
		}

		// 4. Sanctuary crimson-amber Sunset / Dusk warmth
		if (ev.duskWeight > 0.001F) {
			r = r * (1.0F + 0.14F * ev.duskWeight) + 8.0F * ev.duskWeight * lumaGate;
			g = g * (1.0F - 0.05F * ev.duskWeight) + 0.5F * ev.duskWeight * lumaGate;
			b *= (1.0F - 0.18F * ev.duskWeight);
		}

		// 5. Smooth 24-bit RGB night/storm exposure with subtle cool moonlit tint on non-warm entries
		//    and slight warm preservation/boost on lantern & doorway entries.
		const bool isWarmLantern = (static_cast<int>(base.r) > static_cast<int>(base.b) + 28 && base.r > 90);
		if (isWarmLantern) {
			const float warmExposure = exposure + (1.0F - exposure) * 0.65F;
			r = r * warmExposure * (1.0F + 0.08F * ev.nightWeight) + 3.5F * ev.nightWeight * lumaGate;
			g = g * warmExposure * (1.0F + 0.03F * ev.nightWeight) + 1.0F * ev.nightWeight * lumaGate;
			b = b * warmExposure * (1.0F - 0.08F * ev.nightWeight);
		} else {
			r *= exposure;
			g *= exposure;
			b *= exposure;
			if (ev.nightWeight > 0.001F) {
				r *= (1.0F - 0.09F * ev.nightWeight);
				g *= (1.0F - 0.02F * ev.nightWeight);
				b = b * (1.0F + 0.12F * ev.nightWeight) + 2.5F * ev.nightWeight * lumaGate;
			}
		}

		orig_palette[i].r = static_cast<Uint8>(std::clamp(static_cast<int>(std::lround(r)), 0, 255));
		orig_palette[i].g = static_cast<Uint8>(std::clamp(static_cast<int>(std::lround(g)), 0, 255));
		orig_palette[i].b = static_cast<Uint8>(std::clamp(static_cast<int>(std::lround(b)), 0, 255));
#ifndef USE_SDL1
		orig_palette[i].a = SDL_ALPHA_OPAQUE;
#endif
	}
}

/**
 * Builds purely monotonic colorimetric Town LightTables[0..15]:
 * - LightTables[0]: exact identity [0..255] (preserves dun_render.cpp FullyLit fast path!)
 * - LightTables[1..14]: gentle linear falloff (~4% per step) with minimal +/-8% cool tint
 *   across [1..254], eliminating tile-boundary LightTable quantization steps while keeping
 *   black outlines crisp (0 -> 0, 255 -> 255).
 * - LightTables[15]: 0 (LightsMax black).
 */
void BuildTownLightTables(const DayNightEval &ev)
{
	for (int c = 0; c < 256; ++c) {
		LightTables[0][c] = static_cast<uint8_t>(c);
	}
	LightTables[15].fill(0);

	const float coolSky = std::clamp(
	    std::max(ev.nightWeight, 0.55F * ev.duskWeight + 0.45F * ev.dawnWeight)
	        + 0.45F * std::max(ev.rainOvercast, ev.snowOvercast),
	    0.0F,
	    1.0F);

	for (int s = 1; s <= 14; ++s) {
		LightTables[s][0] = 0;
		LightTables[s][255] = 255;

		const float u = static_cast<float>(s) / 14.0F;
		const float att = 1.0F - 0.60F * u;

		const float attR = att * (1.0F - 0.08F * u * coolSky);
		const float attG = att;
		const float attB = att * (1.0F + 0.08F * u * coolSky);

		for (int c = 1; c <= 254; ++c) {
			const SDL_Color &src = orig_palette[c];

			const int tr = std::clamp(static_cast<int>(std::lround(static_cast<float>(src.r) * attR)), 0, 255);
			const int tg = std::clamp(static_cast<int>(std::lround(static_cast<float>(src.g) * attG)), 0, 255);
			const int tb = std::clamp(static_cast<int>(std::lround(static_cast<float>(src.b) * attB)), 0, 255);

			uint8_t bestIdx = 1;
			uint32_t bestDist = 0xFFFFFFFFU;
			for (int k = 1; k <= 254; ++k) {
				const int dr = static_cast<int>(orig_palette[k].r) - tr;
				const int dg = static_cast<int>(orig_palette[k].g) - tg;
				const int db = static_cast<int>(orig_palette[k].b) - tb;
				const uint32_t dist = static_cast<uint32_t>(2 * dr * dr + 4 * dg * dg + 3 * db * db);
				if (dist < bestDist) {
					bestDist = dist;
					bestIdx = static_cast<uint8_t>(k);
					if (dist == 0U)
						break;
				}
			}
			LightTables[s][c] = bestIdx;
		}
	}
}

uint8_t ComputeOpenTownWarpMask()
{
	uint8_t mask = 0;
	if (IsWarpOpen(DTYPE_CATACOMBS))
		mask |= (1U << 0U);
	if (IsWarpOpen(DTYPE_CAVES))
		mask |= (1U << 1U);
	if (IsWarpOpen(DTYPE_HELL))
		mask |= (1U << 2U);
	if (IsWarpOpen(DTYPE_NEST))
		mask |= (1U << 3U);
	if (IsWarpOpen(DTYPE_CRYPT))
		mask |= (1U << 4U);
	return mask;
}

void StampLightPool(uint8_t (&grid)[MAXDUNX][MAXDUNY], float centerX, float centerY, float radiusTiles, int coreShade, int ambientShade)
{
	if (radiusTiles <= 0.25F || coreShade >= ambientShade)
		return;

	const int minX = std::max(0, static_cast<int>(std::floor(centerX - radiusTiles)));
	const int maxX = std::min(MAXDUNX - 1, static_cast<int>(std::ceil(centerX + radiusTiles)));
	const int minY = std::max(0, static_cast<int>(std::floor(centerY - radiusTiles)));
	const int maxY = std::min(MAXDUNY - 1, static_cast<int>(std::ceil(centerY + radiusTiles)));
	const float invRadius = 1.0F / radiusTiles;
	const float shadeSpan = static_cast<float>(ambientShade - coreShade);

	for (int x = minX; x <= maxX; ++x) {
		const float dx = static_cast<float>(x) - centerX;
		const float dx2 = dx * dx;
		for (int y = minY; y <= maxY; ++y) {
			const float dy = static_cast<float>(y) - centerY;
			const float dist = std::sqrt(dx2 + dy * dy);
			if (dist >= radiusTiles)
				continue;

			const float falloff = std::clamp(dist * invRadius, 0.0F, 1.0F);
			const int shade = std::clamp(
			    static_cast<int>(std::lround(static_cast<float>(coreShade) + shadeSpan * falloff)),
			    coreShade,
			    ambientShade);
			if (shade < static_cast<int>(grid[x][y])) {
				grid[x][y] = static_cast<uint8_t>(shade);
			}
		}
	}
}

/**
 * Rebuilds the static Tristram landmark light map whenever effectiveAmbientShade,
 * open Town warps, or Town objects change. Active whenever effectiveAmbientShade >= 2
 * (Dusk, Night, Dawn, AND Heavy Rain / AshStorm overcast!).
 */
void EnsureStaticTownLightMap(int ambientShade)
{
	const uint8_t warpMask = ComputeOpenTownWarpMask();
	if (gCachedStaticAmbientShade == ambientShade
	    && gCachedStaticWarpMask == warpMask
	    && gCachedStaticObjCount == ActiveObjectCount) {
		return;
	}

	gCachedStaticAmbientShade = ambientShade;
	gCachedStaticWarpMask = warpMask;
	gCachedStaticObjCount = ActiveObjectCount;

	std::memset(gTownStaticLight, static_cast<uint8_t>(ambientShade), sizeof(gTownStaticLight));
	if (ambientShade < 2)
		return;

	// 1. Iconic Tristram architectural landmarks & braziers (broad 10.0-13.5 tile linear pools)
	StampLightPool(gTownStaticLight, 63.0F, 53.0F, 12.0F, 1, ambientShade); // Town Square fountain centerpiece
	StampLightPool(gTownStaticLight, 55.0F, 62.0F, 13.5F, 0, ambientShade); // Ogden's Rising Sun Tavern porch & windows
	StampLightPool(gTownStaticLight, 52.0F, 60.0F, 10.5F, 1, ambientShade); // Tavern warm upper windows
	StampLightPool(gTownStaticLight, 62.0F, 63.0F, 13.5F, 0, ambientShade); // Griswold's Blacksmith forge & anvil
	StampLightPool(gTownStaticLight, 72.0F, 66.0F, 10.0F, 2, ambientShade); // North river bridge post
	StampLightPool(gTownStaticLight, 75.0F, 71.0F, 10.0F, 2, ambientShade); // South river bridge post
	StampLightPool(gTownStaticLight, 25.0F, 29.0F, 11.5F, 1, ambientShade); // Cathedral ruined entrance braziers

	// 2. Every active Town NPC (Cain, Pepin, Gillian, Adria, Farnham, Wirt, Lester, Celia, etc.)
	for (int i = 0; i < 16; ++i) {
		const Point pos = Towners[i].position;
		if (InDungeonBounds(pos) && pos != Point { 0, 0 } && dMonster[pos.x][pos.y] > 0) {
			StampLightPool(gTownStaticLight, static_cast<float>(pos.x), static_cast<float>(pos.y), 10.5F, 1, ambientShade);
		}
	}

	// 3. Active Town objects (such as the Town Stash)
	for (int i = 0; i < ActiveObjectCount; ++i) {
		const int objIdx = ActiveObjects[i];
		if (objIdx >= 0 && objIdx < MAXOBJECTS) {
			const Point pos = Objects[objIdx].position;
			if (InDungeonBounds(pos)) {
				StampLightPool(gTownStaticLight, static_cast<float>(pos.x), static_cast<float>(pos.y), 10.0F, 1, ambientShade);
			}
		}
	}

	// 4. Open Dungeon Town Warps
	if ((warpMask & (1U << 0U)) != 0U)
		StampLightPool(gTownStaticLight, 49.0F, 21.0F, 10.0F, 2, ambientShade); // Catacombs cellar stairs
	if ((warpMask & (1U << 1U)) != 0U)
		StampLightPool(gTownStaticLight, 17.0F, 69.0F, 10.0F, 2, ambientShade); // Caves fissure glow
	if ((warpMask & (1U << 2U)) != 0U)
		StampLightPool(gTownStaticLight, 41.0F, 80.0F, 12.0F, 1, ambientShade); // Hell abyssal fissure glow
	if ((warpMask & (1U << 3U)) != 0U)
		StampLightPool(gTownStaticLight, 80.0F, 62.0F, 10.0F, 2, ambientShade); // Hive entrance
	if ((warpMask & (1U << 4U)) != 0U)
		StampLightPool(gTownStaticLight, 36.0F, 24.0F, 10.0F, 2, ambientShade); // Crypt crypt-torch glow
}

void UpdateDynamicTownLightMap(int ambientShade, uint32_t nowTick, bool isPaused)
{
	if (ambientShade <= 0) {
		if (!gTownLightAllZero) {
			std::memset(gTownLight, 0, sizeof(gTownLight));
			gTownLightAllZero = true;
		}
		return;
	}

	EnsureStaticTownLightMap(ambientShade);
	std::memcpy(gTownLight, gTownStaticLight, sizeof(gTownLight));
	gTownLightAllZero = false;

	// 1. Subtle 16 Hz hearth/forge flicker via isolated CosmeticPrng
	if (!isPaused && (nowTick - gLastFlickerStepTick) >= 62U) {
		gLastFlickerStepTick = nowTick;
		const float targetForge = (gHearthFlickerPrng.nextFloat01() - 0.5F) * 0.90F;
		const float targetTavern = (gHearthFlickerPrng.nextFloat01() - 0.5F) * 0.80F;
		const float targetCauldron = (gHearthFlickerPrng.nextFloat01() - 0.5F) * 0.85F;
		gForgeFlickerDelta = gForgeFlickerDelta * 0.55F + targetForge * 0.45F;
		gTavernFlickerDelta = gTavernFlickerDelta * 0.55F + targetTavern * 0.45F;
		gCauldronFlickerDelta = gCauldronFlickerDelta * 0.55F + targetCauldron * 0.45F;
	}

	if (ambientShade >= 3) {
		StampLightPool(gTownLight, 62.0F, 63.0F, 13.5F + gForgeFlickerDelta, 0, ambientShade);
		StampLightPool(gTownLight, 55.0F, 62.0F, 13.5F + gTavernFlickerDelta, 0, ambientShade);
		if (IsWarpOpen(DTYPE_HELL)) {
			StampLightPool(gTownLight, 41.0F, 80.0F, 12.0F + gCauldronFlickerDelta, 1, ambientShade);
		}
		// Adria's cauldron/shack fire across the east bridge
		for (int i = 0; i < 16; ++i) {
			const Point pos = Towners[i].position;
			if (InDungeonBounds(pos) && pos.x >= 74 && dMonster[pos.x][pos.y] > 0) {
				StampLightPool(gTownLight, static_cast<float>(pos.x), static_cast<float>(pos.y), 10.5F + gCauldronFlickerDelta, 1, ambientShade);
				break;
			}
		}
	}

	// 2. Active Players in Town (smooth sub-tile walking interpolation — 100% read-only on Players[])
	for (const Player &player : Players) {
		if (!player.plractive || !player.isOnActiveLevel())
			continue;

		Point baseTile = player.position.tile;
		if (player._pmode == PM_WALK_SIDEWAYS) {
			baseTile = player.position.future;
		}
		if (!InDungeonBounds(baseTile))
			continue;

		float fx = static_cast<float>(baseTile.x);
		float fy = static_cast<float>(baseTile.y);
		if (player.isWalking()) {
			const Displacement walkPx = GetOffsetForWalking(player.AnimInfo, player._pdir);
			fx += (static_cast<float>(walkPx.deltaX) / 64.0F) + (static_cast<float>(walkPx.deltaY) / 32.0F);
			fy += (static_cast<float>(walkPx.deltaY) / 32.0F) - (static_cast<float>(walkPx.deltaX) / 64.0F);
		}

		StampLightPool(gTownLight, fx, fy, 13.0F, 0, ambientShade);
	}

	// 3. Active Town Portals & Lazarus Red Portals (100% read-only on Missiles)
	for (const Missile &missile : Missiles) {
		if (missile._miDelFlag)
			continue;
		if (missile._mitype == MissileID::TownPortal || missile._mitype == MissileID::RedPortal) {
			const Point pos = missile.position.tile;
			if (InDungeonBounds(pos)) {
				const float portalRadius = (missile._mitype == MissileID::RedPortal) ? 10.5F : 10.0F;
				StampLightPool(gTownLight, static_cast<float>(pos.x), static_cast<float>(pos.y), portalRadius, 1, ambientShade);
			}
		}
	}
}

void RefreshTownDayNightInternal(bool forcePaletteRebuild, bool applySystemPalette)
{
	if (leveltype != DTYPE_TOWN || setlevel) {
		gCurrentEffectiveAmbientShade = 0;
		gCurrentTownNightWeight = 0.0F;
		return;
	}

	if (!gBaseTownPaletteCaptured) {
		gBaseTownOrigPalette = orig_palette;
		gBaseTownPaletteCaptured = true;
	}

	const uint32_t nowTick = SDL_GetTicks();
	const bool isPaused = (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active()));
	const DayNightEval ev = EvaluateCurrentTownState(nowTick, isPaused);
	gCurrentEffectiveAmbientShade = ev.effectiveAmbientShade;
	gCurrentTownNightWeight = ev.nightWeight;

	const uint32_t stateKey = PackQuantizedStateKey(ev);
	const int curGamma = *sgOptions.Graphics.gammaCorrection;
	const bool anyUiPanelOpen = IsLeftPanelOpen() || IsRightPanelOpen() || spselflag || stextflag != TalkID::None;

	bool paletteGradedChanged = false;
	if (forcePaletteRebuild || stateKey != gAppliedPaletteStateKey) {
		gAppliedPaletteStateKey = stateKey;
		GradeTownWorldPalette(ev);
		if (applySystemPalette && IsPaletteFadedIn()) {
			logical_palette = orig_palette;
		}
		BuildTownLightTables(ev);
		paletteGradedChanged = true;
	}

	if (applySystemPalette && IsPaletteFadedIn()) {
		if (paletteGradedChanged
		    || !gHasComposedSystemPalette
		    || gLastSeenGamma != curGamma
		    || gLastAppliedLightningStrength != ev.lightningStrength
		    || (ev.lightningStrength > 0 && gLastAppliedUiProtected != anyUiPanelOpen)) {
			ComposeTownSystemPalette(ev.lightningStrength, anyUiPanelOpen);
		}
	}

	UpdateDynamicTownLightMap(ev.effectiveAmbientShade, nowTick, isPaused);
}

} // namespace

void OnDayNightNewGame()
{
	gDayNightSeeded = false;
	gSpInitialOffsetMs = 0;
	gSpDungeonBonusMs = 0;
	gInDungeonForClock = false;
	gDungeonClockEnterTick = 0;
	gDungeonClockAccumMs = 0;
	gBaseTownPaletteCaptured = false;
	gAppliedPaletteStateKey = 0xFFFFFFFFU;
	gCachedStaticAmbientShade = -1;
	gCachedStaticWarpMask = 0xFFU;
	gCachedStaticObjCount = -1;
	gCurrentEffectiveAmbientShade = 0;
	gCurrentTownNightWeight = 0.0F;
	gHasComposedSystemPalette = false;
	EnsureDayNightSeeded();
}

void OnDayNightLevelEnter(bool firstflag, dungeon_type levelType)
{
	const uint32_t nowTick = SDL_GetTicks();
	if (firstflag) {
		EnsureDayNightSeeded();
	}

	if (levelType != DTYPE_TOWN || setlevel) {
		gBaseTownPaletteCaptured = false;
		gAppliedPaletteStateKey = 0xFFFFFFFFU;
		gCachedStaticAmbientShade = -1;
		gCurrentEffectiveAmbientShade = 0;
		gCurrentTownNightWeight = 0.0F;
		gHasComposedSystemPalette = false;
		if (!gbIsClosedRealm && !gInDungeonForClock) {
			gInDungeonForClock = true;
			gDungeonClockEnterTick = nowTick;
		}
		return;
	}

	// Entering Tristram
	gBaseTownPaletteCaptured = false;
	gAppliedPaletteStateKey = 0xFFFFFFFFU;
	gCachedStaticAmbientShade = -1;
	gHasComposedSystemPalette = false;

	if (!gbIsClosedRealm && gInDungeonForClock) {
		gDungeonClockAccumMs += (nowTick - gDungeonClockEnterTick);
		gInDungeonForClock = false;
		if (gDungeonClockAccumMs >= MinDungeonTimeForClockAdvanceMs) {
			gSpDungeonBonusMs = (gSpDungeonBonusMs + static_cast<uint64_t>(gDungeonClockAccumMs)) % TownDayNightPeriodMs;
		}
		gDungeonClockAccumMs = 0;
		// Re-anchor pause-safe visual clock so dungeon time isn't double-counted
		gSpDayNightClock.advance(nowTick, /*isPaused=*/true);
	}
}

void OnDayNightLevelReady()
{
	if (leveltype != DTYPE_TOWN || setlevel) {
		gCurrentEffectiveAmbientShade = 0;
		gCurrentTownNightWeight = 0.0F;
		return;
	}

	gBaseTownOrigPalette = orig_palette;
	gBaseTownPaletteCaptured = true;
	gAppliedPaletteStateKey = 0xFFFFFFFFU;
	gCachedStaticAmbientShade = -1;
	gHasComposedSystemPalette = false;
	// LoadGameLevel() runs while ShowProgress() displays cuttt.pal (IsPaletteFadedIn() == true).
	// Grade orig_palette[1..127] and build LightTables/light map only; leave logical/system
	// palettes untouched so ShowProgress() fades cuttt.pal out cleanly and PaletteFadeIn()
	// fades Town directly into the graded palette on frame 1.
	RefreshTownDayNightInternal(/*forcePaletteRebuild=*/true, /*applySystemPalette=*/false);
}

void UpdateDayNightFrame()
{
	if (!gbRunGame || leveltype != DTYPE_TOWN || setlevel) {
		gCurrentEffectiveAmbientShade = 0;
		gCurrentTownNightWeight = 0.0F;
		return;
	}

	RefreshTownDayNightInternal(/*forcePaletteRebuild=*/false, /*applySystemPalette=*/true);
}

int GetTownTileLight(Point tilePosition)
{
	if (leveltype != DTYPE_TOWN || setlevel || gCurrentEffectiveAmbientShade <= 0)
		return 0;
	if (!InDungeonBounds(tilePosition))
		return gCurrentEffectiveAmbientShade;
	return static_cast<int>(gTownLight[tilePosition.x][tilePosition.y]);
}

int GetTownAmbientShade()
{
	if (leveltype != DTYPE_TOWN || setlevel)
		return 0;
	return gCurrentEffectiveAmbientShade;
}

float GetTownNightWeight()
{
	if (leveltype != DTYPE_TOWN || setlevel || !*sgOptions.Graphics.dayNightCycle)
		return 0.0F;
	return std::clamp(gCurrentTownNightWeight, 0.0F, 1.0F);
}

void ComposeTownSystemPalette(uint8_t lightningStrength, bool protectUiPanels)
{
	if (!IsPaletteFadedIn())
		return;

	EnsureGammaLutReady();
	gLastSeenGamma = *sgOptions.Graphics.gammaCorrection;

	for (int i = 0; i < 256; ++i) {
		system_palette[i].r = gDayNightGammaLut[logical_palette[i].r];
		system_palette[i].g = gDayNightGammaLut[logical_palette[i].g];
		system_palette[i].b = gDayNightGammaLut[logical_palette[i].b];
#ifndef USE_SDL1
		system_palette[i].a = SDL_ALPHA_OPAQUE;
#endif
	}

	if (lightningStrength > 0) {
		const int worldStrength = static_cast<int>(lightningStrength);
		const int uiStrength = protectUiPanels ? 0 : ((worldStrength * 28) / 100);

		auto boostRange = [](int idxStart, int idxEnd, int str) {
			if (str <= 0)
				return;
			const int addR = (56 * str) / 100;
			const int addG = (70 * str) / 100;
			const int addB = (98 * str) / 100;
			const int multNum = 256 + str;
			for (int i = idxStart; i <= idxEnd; ++i) {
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
	}

	palette_update(0, 256);
	gLastAppliedLightningStrength = lightningStrength;
	gLastAppliedUiProtected = protectUiPanels;
	gHasComposedSystemPalette = true;
}

void OnDayNightOptionChanged()
{
	if (!gbRunGame || leveltype != DTYPE_TOWN || setlevel)
		return;

	if (!*sgOptions.Graphics.weatherEffects) {
		ResetWeatherState();
	}

	gAppliedPaletteStateKey = 0xFFFFFFFFU;
	gCachedStaticAmbientShade = -1;
	RefreshTownDayNightInternal(/*forcePaletteRebuild=*/true, /*applySystemPalette=*/true);
	RedrawEverything();
}

} // namespace devilution
