/**
 * @file palette.cpp
 *
 * Implementation of functions for handling the engines color palette.
 */
#include "engine/palette.h"

#include <cmath>
#include <cstdint>

#include <fmt/core.h>

#include "engine/assets.hpp"
#include "engine/backbuffer_state.hpp"
#include "engine/demomode.h"
#include "engine/dx.h"
#include "engine/load_file.hpp"
#include "engine/random.hpp"
#include "hwcursor.hpp"
#include "levels/gendung.h"
#include "lighting.h"
#include "options.h"
#include "utils/display.h"
#include "utils/sdl_compat.h"

namespace devilution {

std::array<SDL_Color, 256> logical_palette;
std::array<SDL_Color, 256> system_palette;
std::array<SDL_Color, 256> orig_palette;
std::array<std::array<Uint8, 256>, 256> paletteTransparencyLookup;

#if DEVILUTIONX_PALETTE_TRANSPARENCY_BLACK_16_LUT
uint16_t paletteTransparencyLookupBlack16[65536];
#endif

namespace {

/** Specifies whether the palette has max brightness. */
bool sgbFadedIn = true;

void LoadGamma()
{
	int gammaValue = *sgOptions.Graphics.gammaCorrection;
	gammaValue = clamp(gammaValue, 30, 100);
	sgOptions.Graphics.gammaCorrection.SetValue(gammaValue - gammaValue % 5);
}

Uint8 FindBestMatchForColor(std::array<SDL_Color, 256> &palette, SDL_Color color, int skipFrom, int skipTo)
{
	Uint8 best;
	Uint32 bestDiff = SDL_MAX_UINT32;
	for (int i = 0; i < 256; i++) {
		if (i >= skipFrom && i <= skipTo)
			continue;
		int diffr = palette[i].r - color.r;
		int diffg = palette[i].g - color.g;
		int diffb = palette[i].b - color.b;
		Uint32 diff = diffr * diffr + diffg * diffg + diffb * diffb;

		if (bestDiff > diff) {
			best = i;
			bestDiff = diff;
		}
	}
	return best;
}

/**
 * @brief Generate lookup table for transparency
 *
 * This is based of the same technique found in Quake2.
 *
 * To mimic 50% transparency we figure out what colors in the existing palette are the best match for the combination of any 2 colors.
 * We save this into a lookup table for use during rendering.
 *
 * @param palette The colors to operate on
 * @param skipFrom Do not use colors between this index and skipTo
 * @param skipTo Do not use colors between skipFrom and this index
 * @param toUpdate Only update the first n colors
 */
void GenerateBlendedLookupTable(std::array<SDL_Color, 256> &palette, int skipFrom, int skipTo, int toUpdate = 256)
{
	for (int i = 0; i < 256; i++) {
		for (int j = 0; j < 256; j++) {
			if (i == j) { // No need to calculate transparency between 2 identical colors
				paletteTransparencyLookup[i][j] = j;
				continue;
			}
			if (i > j) { // Half the blends will be mirror identical ([i][j] is the same as [j][i]), so simply copy the existing combination.
				paletteTransparencyLookup[i][j] = paletteTransparencyLookup[j][i];
				continue;
			}
			if (i > toUpdate && j > toUpdate) {
				continue;
			}

			SDL_Color blendedColor;
			blendedColor.r = ((int)palette[i].r + (int)palette[j].r) / 2;
			blendedColor.g = ((int)palette[i].g + (int)palette[j].g) / 2;
			blendedColor.b = ((int)palette[i].b + (int)palette[j].b) / 2;
			Uint8 best = FindBestMatchForColor(palette, blendedColor, skipFrom, skipTo);
			paletteTransparencyLookup[i][j] = best;
		}
	}

#if DEVILUTIONX_PALETTE_TRANSPARENCY_BLACK_16_LUT
	for (unsigned i = 0; i < 256; ++i) {
		for (unsigned j = 0; j < 256; ++j) {
			const std::uint16_t index = i | (j << 8);
			paletteTransparencyLookupBlack16[index] = paletteTransparencyLookup[0][i] | (paletteTransparencyLookup[0][j] << 8);
		}
	}
#endif
}

/**
 * @brief Cycle the given range of colors in the palette
 * @param from First color index of the range
 * @param to First color index of the range
 */
void CycleColors(int from, int to)
{
	std::rotate(system_palette.begin() + from, system_palette.begin() + from + 1, system_palette.begin() + to + 1);

	for (auto &palette : paletteTransparencyLookup) {
		std::rotate(palette.begin() + from, palette.begin() + from + 1, palette.begin() + to + 1);
	}

	std::rotate(paletteTransparencyLookup.begin() + from, paletteTransparencyLookup.begin() + from + 1, paletteTransparencyLookup.begin() + to + 1);
}

/**
 * @brief Cycle the given range of colors in the palette in reverse direction
 * @param from First color index of the range
 * @param to Last color index of the range
 */
void CycleColorsReverse(int from, int to)
{
	std::rotate(system_palette.begin() + from, system_palette.begin() + to, system_palette.begin() + to + 1);

	for (auto &palette : paletteTransparencyLookup) {
		std::rotate(palette.begin() + from, palette.begin() + to, palette.begin() + to + 1);
	}

	std::rotate(paletteTransparencyLookup.begin() + from, paletteTransparencyLookup.begin() + to, paletteTransparencyLookup.begin() + to + 1);
}

struct RawPalColor {
	uint8_t r;
	uint8_t g;
	uint8_t b;
};

/**
 * @brief Checks if a custom palette asset exists in MPQs or loose game/save/assets paths.
 */
bool AssetPaletteExists(const char *pszFileName)
{
	AssetRef ref = FindAsset(pszFileName);
	return ref.ok() && ref.size() >= 768;
}

/**
 * @brief Rejects monochrome / single-hue "colorized" .pal presets in DevilutionXRandomizer
 * where >68% of all saturated level colors (1..127) are crammed into a single 40-degree hue window
 * or fewer than 3 distinct 30-degree hue buckets are populated.
 */
bool IsMultiHuePalette(const std::array<RawPalColor, 256> &palData)
{
	float hues[128];
	int hueCount = 0;
	int bucketCounts[12] = {};

	for (int i = 1; i < 128; i++) {
		const int r = palData[i].r;
		const int g = palData[i].g;
		const int b = palData[i].b;
		const int cmax = std::max({ r, g, b });
		const int cmin = std::min({ r, g, b });
		const int delta = cmax - cmin;

		// Require non-trivial brightness (cmax >= 28) and saturation (delta / cmax >= ~0.12)
		if (cmax >= 28 && delta * 255 >= cmax * 30) {
			float h = 0.0F;
			if (cmax == r)
				h = 60.0F * std::fmod(static_cast<float>(g - b) / static_cast<float>(delta), 6.0F);
			else if (cmax == g)
				h = 60.0F * ((static_cast<float>(b - r) / static_cast<float>(delta)) + 2.0F);
			else
				h = 60.0F * ((static_cast<float>(r - g) / static_cast<float>(delta)) + 4.0F);
			if (h < 0.0F)
				h += 360.0F;

			hues[hueCount++] = h;
			const int bucket = static_cast<int>(h / 30.0F) % 12;
			bucketCounts[bucket]++;
		}
	}

	if (hueCount < 16)
		return false;

	int activeBuckets = 0;
	for (int count : bucketCounts) {
		if (count >= 3)
			activeBuckets++;
	}
	if (activeBuckets < 3)
		return false;

	int maxIn40Deg = 0;
	for (int center = 0; center < 360; center += 5) {
		int cnt = 0;
		for (int i = 0; i < hueCount; i++) {
			float diff = std::fabs(hues[i] - static_cast<float>(center));
			if (diff > 180.0F)
				diff = 360.0F - diff;
			if (diff <= 20.0F)
				cnt++;
		}
		if (cnt > maxIn40Deg)
			maxIn40Deg = cnt;
	}

	// Reject if more than 68% of colored entries fall within a single 40-degree hue cone
	return (maxIn40Deg * 100) <= (hueCount * 68);
}

/**
 * @brief Deterministic Murmur3-style hash from the current level's seed and depth
 * so palette selection is fixed per floor and never perturbs gameplay RNG (GenerateRnd).
 */
uint32_t GetLevelPaletteHash(dungeon_type l)
{
	uint32_t h = (currlevel < NUMLEVELS ? static_cast<uint32_t>(glSeedTbl[currlevel]) : 0U);
	if (h == 0 && NUMLEVELS > 1)
		h = static_cast<uint32_t>(glSeedTbl[1]);
	h ^= static_cast<uint32_t>(currlevel) * 0x9E3779B9U;
	h ^= static_cast<uint32_t>(l) * 0x85EBCA6BU;
	h ^= h >> 16;
	h *= 0x85EBCA6BU;
	h ^= h >> 13;
	h *= 0xC2B2AE35U;
	h ^= h >> 16;
	return h;
}

/**
 * @brief Fallback procedural split-complementary hue/saturation shift on already-colored
 * level palette entries (indices 1..127) when external DevilutionXRandomizer .pal files
 * are not present. Neutral greyscale stone (s < 0.10) is left untouched so levels never
 * turn into a flat 1-color monochrome wash.
 */
/**
 * @brief Applies one of 4 deterministic lava color variants to Caves animated lava
 * palette indices (1..31) while preserving the per-index brightness wave so
 * CycleColors(1, 31) animates flowing lava ripples across all 4 variants:
 *   Variant 0: Classic Molten Magma (Orange-Amber)
 *   Variant 1: Sulfuric Brimstone (Golden-Yellow)
 *   Variant 2: Poison / Toxic Acid-Lava (Venomous Green)
 *   Variant 3: Subterranean Phosphene (Bioluminescent Cyan-Teal, no red)
 */
void ApplyCavesLavaVariant(uint32_t hash)
{
	const uint32_t variant = (hash >> 4) % 3U;

	for (int i = 1; i <= 31; i++) {
		const float r0 = orig_palette[i].r / 255.0F;
		const float g0 = orig_palette[i].g / 255.0F;
		const float b0 = orig_palette[i].b / 255.0F;
		const float cmax = std::max({ r0, g0, b0 });
		const float luma = 0.299F * r0 + 0.587F * g0 + 0.114F * b0;
		const float t = clamp(cmax * 0.65F + luma * 0.35F, 0.04F, 1.0F);
		const float t2 = t * t;

		float rp = r0;
		float gp = g0;
		float bp = b0;

		switch (variant) {
		case 0: // Classic Molten Magma (Orange-Amber)
			rp = clamp(t * 1.25F, 0.0F, 1.0F);
			gp = clamp(t2 * 0.82F + t * 0.12F, 0.0F, 1.0F);
			bp = clamp(t2 * t * 0.30F, 0.0F, 1.0F);
			break;
		case 1: // Sulfuric Brimstone (Golden-Yellow)
			rp = clamp(t * 1.18F, 0.0F, 1.0F);
			gp = clamp(t * 0.96F + t2 * 0.12F, 0.0F, 1.0F);
			bp = clamp(t2 * 0.26F, 0.0F, 1.0F);
			break;
		case 2: // Poison / Toxic Acid-Lava (Venomous Green)
		default:
			rp = clamp(t2 * 0.50F + t * 0.08F, 0.0F, 1.0F);
			gp = clamp(t * 1.22F, 0.0F, 1.0F);
			bp = clamp(t2 * 0.24F + t * 0.05F, 0.0F, 1.0F);
			break;
		}

		orig_palette[i].r = static_cast<Uint8>(clamp(static_cast<int>(rp * 255.0F + 0.5F), 0, 255));
		orig_palette[i].g = static_cast<Uint8>(clamp(static_cast<int>(gp * 255.0F + 0.5F), 0, 255));
		orig_palette[i].b = static_cast<Uint8>(clamp(static_cast<int>(bp * 255.0F + 0.5F), 0, 255));
	}
}

/**
 * @brief Applies a deterministic animated lava/blood-sea variant to Hell (L4)
 * palette indices 1..31 (the animated bank cycled via LightTables[0..14] in
 * lighting_color_cycling()) without touching index 0 or indices 32..255
 * (guaranteeing 0 HUD, font, item, or monster palette corruption):
 *   Variant 0: Classic Hell Crimson Blood/Lava (vanilla ramp preserved)
 *   Variant 1: Dark Obsidian / Black-ish Tar (deep charcoal-obsidian ramp with
 *              subtle cool specular sheen so flowing waves remain visibly animated)
 */
void ApplyHellLavaVariant(uint32_t hash)
{
	const uint32_t variant = (hash >> 5) % 2U;
	if (variant == 0U)
		return;

	// Measure the vanilla dynamic range across indices 1..16 (exact output indices of
	// Hell's blood/lava LightTables) so the obsidian ramp preserves full wave contrast
	// regardless of which l4_1..4.pal base was loaded.
	float minVal = 1.0F;
	float maxVal = 0.0F;
	for (int i = 1; i <= 16; i++) {
		const float r0 = orig_palette[i].r / 255.0F;
		const float g0 = orig_palette[i].g / 255.0F;
		const float b0 = orig_palette[i].b / 255.0F;
		const float cmax = std::max({ r0, g0, b0 });
		const float luma = 0.299F * r0 + 0.587F * g0 + 0.114F * b0;
		const float v = cmax * 0.65F + luma * 0.35F;
		if (v < minVal)
			minVal = v;
		if (v > maxVal)
			maxVal = v;
	}
	const float span = std::max(0.05F, maxVal - minVal);

	for (int i = 1; i <= 31; i++) {
		const float r0 = orig_palette[i].r / 255.0F;
		const float g0 = orig_palette[i].g / 255.0F;
		const float b0 = orig_palette[i].b / 255.0F;
		const float cmax = std::max({ r0, g0, b0 });
		const float luma = 0.299F * r0 + 0.587F * g0 + 0.114F * b0;
		const float v = cmax * 0.65F + luma * 0.35F;
		const float u = clamp((v - minVal) / span, 0.0F, 1.0F);
		const float u2 = u * u;

		// Deep volcanic obsidian / black-ish tar ramp:
		//   trough (u=0.0): (7, 7, 9)    — near-black obsidian shadow, never dead flat #000000
		//   mid    (u=0.5): (38, 36, 41) — oily dark basalt/tar body
		//   crest  (u=1.0): (84, 79, 90) — subtle obsidian-graphite wave sheen
		const int r = static_cast<int>(7.0F + 45.0F * u + 32.0F * u2 + 0.5F);
		const int g = static_cast<int>(7.0F + 42.0F * u + 30.0F * u2 + 0.5F);
		const int b = static_cast<int>(9.0F + 47.0F * u + 34.0F * u2 + 0.5F);

		orig_palette[i].r = static_cast<Uint8>(clamp(r, 0, 255));
		orig_palette[i].g = static_cast<Uint8>(clamp(g, 0, 255));
		orig_palette[i].b = static_cast<Uint8>(clamp(b, 0, 255));
	}
}

void ApplyLevelPaletteVariation(dungeon_type l, uint32_t hash)
{
	if (l == DTYPE_CAVES) {
		ApplyCavesLavaVariant(hash);
		GenerateBlendedLookupTable(orig_palette, 1, 31);
	} else if (l == DTYPE_HELL) {
		ApplyHellLavaVariant(hash);
		GenerateBlendedLookupTable(orig_palette, -1, -1);
	}
}

} // namespace

void palette_update(int first, int ncolor)
{
	if (HeadlessMode)
		return;

	assert(Palette);
	if (SDLC_SetSurfaceAndPaletteColors(PalSurface, Palette.get(), system_palette.data(), first, ncolor) < 0) {
		ErrSdl();
	}
	pal_surface_palette_version++;
}

void ApplyGamma(std::array<SDL_Color, 256> &dst, const std::array<SDL_Color, 256> &src, int n)
{
	double g = *sgOptions.Graphics.gammaCorrection / 100.0;

	for (int i = 0; i < n; i++) {
		dst[i].r = static_cast<Uint8>(pow(src[i].r / 256.0, g) * 256.0);
		dst[i].g = static_cast<Uint8>(pow(src[i].g / 256.0, g) * 256.0);
		dst[i].b = static_cast<Uint8>(pow(src[i].b / 256.0, g) * 256.0);
	}
	RedrawEverything();
}

void palette_init()
{
	LoadGamma();
	system_palette = orig_palette;
	InitPalette();
}

void LoadPalette(const char *pszFileName, bool blend /*= true*/)
{
	assert(pszFileName);

	if (HeadlessMode)
		return;

	struct Color {
		uint8_t r;
		uint8_t g;
		uint8_t b;
	};

	std::array<Color, 256> palData;

	LoadFileInMem(pszFileName, palData);

	for (unsigned i = 0; i < palData.size(); i++) {
		orig_palette[i].r = palData[i].r;
		orig_palette[i].g = palData[i].g;
		orig_palette[i].b = palData[i].b;
#ifndef USE_SDL1
		orig_palette[i].a = SDL_ALPHA_OPAQUE;
#endif
	}

	if (blend) {
		if (leveltype == DTYPE_CAVES || leveltype == DTYPE_CRYPT) {
			GenerateBlendedLookupTable(orig_palette, 1, 31);
		} else if (leveltype == DTYPE_NEST) {
			GenerateBlendedLookupTable(orig_palette, 1, 15);
		} else {
			GenerateBlendedLookupTable(orig_palette, -1, -1);
		}
	}
}

void ApplyRandomPaletteLuminanceFloor(std::array<SDL_Color, 256> &palette, const std::array<SDL_Color, 256> &basePalette)
{
	constexpr float kNearBlackLum = 2.0F;
	constexpr float kMaxScale = 4.0F;

	for (unsigned i = 32; i < 128; i++) {
		const float baseLum = 0.2126F * static_cast<float>(basePalette[i].r)
		    + 0.7152F * static_cast<float>(basePalette[i].g)
		    + 0.0722F * static_cast<float>(basePalette[i].b);
		if (baseLum <= 0.0F)
			continue;

		const float r = static_cast<float>(palette[i].r);
		const float g = static_cast<float>(palette[i].g);
		const float b = static_cast<float>(palette[i].b);
		const float curLum = 0.2126F * r + 0.7152F * g + 0.0722F * b;
		if (curLum >= baseLum)
			continue;

		const Uint8 cmax = std::max({ palette[i].r, palette[i].g, palette[i].b });
		if (curLum < kNearBlackLum || cmax < 4) {
			const auto v = static_cast<Uint8>(clamp(static_cast<int>(baseLum + 0.5F), 0, 255));
			palette[i].r = v;
			palette[i].g = v;
			palette[i].b = v;
			continue;
		}

		const float scale = std::min(baseLum / curLum, kMaxScale);
		float r1 = std::min(255.0F, r * scale);
		float g1 = std::min(255.0F, g * scale);
		float b1 = std::min(255.0F, b * scale);

		const float scaledLum = 0.2126F * r1 + 0.7152F * g1 + 0.0722F * b1;
		if (scaledLum < baseLum && scaledLum < 254.999F) {
			const float t = clamp((baseLum - scaledLum) / (255.0F - scaledLum), 0.0F, 1.0F);
			r1 += t * (255.0F - r1);
			g1 += t * (255.0F - g1);
			b1 += t * (255.0F - b1);
		}

		palette[i].r = static_cast<Uint8>(clamp(static_cast<int>(r1 + 0.5F), 0, 255));
		palette[i].g = static_cast<Uint8>(clamp(static_cast<int>(g1 + 0.5F), 0, 255));
		palette[i].b = static_cast<Uint8>(clamp(static_cast<int>(b1 + 0.5F), 0, 255));
	}
}

uint32_t SelectUniformRandomPaletteIndex(const std::vector<uint32_t> &validIndices, uint32_t hash)
{
	if (validIndices.empty())
		return 0;
	return validIndices[hash % static_cast<uint32_t>(validIndices.size())];
}

const char *GetLockedLevelPalettePath(uint8_t level, dungeon_type dungeonType)
{
	if (level == 20 && dungeonType == DTYPE_NEST) {
		return "palette\\l6data\\l6_14.pal";
	}
	return nullptr;
}

void BuildReliquaryPalette(std::array<SDL_Color, 256> &palette, int level)
{
	// Horadric Reliquary procedural palettes (ZERO Plum / ZERO Magenta):
	//   L1 (currlevel 17): Weathered Kiln-Fired Brick / Terracotta & Burnished Candlelight Gold
	//   L2 (currlevel 18): Luminous Weathered Alabaster / Dirty White & Candlelight Gold
	// Leaves shared UI/HUD/monster/item/blood/gold range 128..255 100% untouched.
	// Every ramp in 1..127 enforces R >= G >= B (mathematically preventing any plum/berry/magenta cast).
	struct RampSpec {
		uint8_t brightR;
		uint8_t brightG;
		uint8_t brightB;
		uint8_t darkR;
		uint8_t darkG;
		uint8_t darkB;
		float gamma;
	};

	static constexpr std::array<RampSpec, 8> kBrickRamps = { {
	    // Band 0 (1..15): Primary walls & arches — Deep Kiln-Fired Brick / Weathered Terracotta
	    { 132, 62, 48, 14, 5, 4, 1.35F },
	    // Band 1 (16..31): Primary floor & masonry — Dark Aged Oxblood-Brick & Charred Clay
	    { 114, 56, 46, 12, 4, 4, 1.38F },
	    // Band 2 (32..47): Pillars & sculpted stone — Warm Sun-Baked Terracotta Trim
	    { 146, 86, 66, 15, 7, 5, 1.32F },
	    // Band 3 (48..63): Tapestries/carpets/trim — Deep Royal Oxblood-Burgundy Cloth
	    { 154, 44, 40, 14, 3, 3, 1.40F },
	    // Band 4 (64..79): Damp stone & recesses — Weathered Soot-Umber / Ash Mortar Shadow
	    { 96, 72, 64, 10, 6, 5, 1.35F },
	    // Band 5 (80..95): Braziers/altars/glow — Warm Burnished Candlelight Gold / Amber-Brass
	    { 228, 178, 102, 24, 14, 6, 1.28F },
	    // Band 6 (96..111): Carved column detail — Aged Burnt-Sienna Brick
	    { 126, 68, 52, 13, 6, 4, 1.35F },
	    // Band 7 (112..127): Mortar & stonework highlights — Warm Limestone-Clay Mortar
	    { 156, 114, 92, 16, 10, 8, 1.32F },
	} };

	static constexpr std::array<RampSpec, 8> kDirtyWhiteRamps = { {
	    // Band 0 (1..15): Primary walls & arches — Luminous Chalk-Limestone
	    { 252, 248, 236, 30, 29, 25, 1.02F },
	    // Band 1 (16..31): Primary floor & masonry — Bright Travertine / Limestone
	    { 238, 234, 220, 26, 25, 22, 1.05F },
	    // Band 2 (32..47): Pillars & sculpted stone — Sun-Bleached Alabaster
	    { 255, 253, 244, 34, 32, 29, 0.98F },
	    // Band 3 (48..63): Tapestries/carpets/trim — Faded Parchment-Taupe
	    { 206, 174, 152, 24, 19, 16, 1.06F },
	    // Band 4 (64..79): Damp stone & recesses — Light Ash-Stone & Mortar Recesses
	    { 214, 212, 198, 24, 23, 20, 1.04F },
	    // Band 5 (80..95): Braziers/altars/glow — Bright Burnished Candlelight Gold
	    { 255, 240, 184, 38, 30, 16, 0.96F },
	    // Band 6 (96..111): Carved column detail — Pale Bone-Stone
	    { 246, 240, 224, 28, 27, 23, 1.02F },
	    // Band 7 (112..127): Mortar & stonework highlights — Bright Chalk-Ivory Relief
	    { 255, 254, 248, 36, 35, 31, 0.95F },
	} };

	const bool isLevel2 = (level == kReliquaryLevel2);
	const auto &ramps = isLevel2 ? kDirtyWhiteRamps : kBrickRamps;

	palette[0].r = 0;
	palette[0].g = 0;
	palette[0].b = 0;
#ifndef USE_SDL1
	palette[0].a = SDL_ALPHA_OPAQUE;
#endif

	for (size_t band = 0; band < ramps.size(); ++band) {
		const RampSpec &spec = ramps[band];
		const size_t base = band * 16;
		const size_t startStep = (band == 0) ? 1 : 0;
		for (size_t step = startStep; step < 16; ++step) {
			const float t = 1.0F - (static_cast<float>(step) / 15.0F);
			const float w = std::pow(t, spec.gamma);
			const int r = static_cast<int>(static_cast<float>(spec.darkR) + (static_cast<float>(spec.brightR - spec.darkR) * w) + 0.5F);
			const int g = static_cast<int>(static_cast<float>(spec.darkG) + (static_cast<float>(spec.brightG - spec.darkG) * w) + 0.5F);
			const int b = static_cast<int>(static_cast<float>(spec.darkB) + (static_cast<float>(spec.brightB - spec.darkB) * w) + 0.5F);
			const int clampedB = clamp(b, 0, 255);
			const int clampedG = clamp(std::max(g, clampedB), 0, 255);
			const int minR = (!isLevel2 && step <= 12) ? (clampedB + 6) : clampedB;
			const int clampedR = clamp(std::max({ r, clampedG, minR }), 0, 255);

			SDL_Color &dst = palette[base + step];
			dst.r = static_cast<Uint8>(clampedR);
			dst.g = static_cast<Uint8>(clampedG);
			dst.b = static_cast<Uint8>(clampedB);
#ifndef USE_SDL1
			dst.a = SDL_ALPHA_OPAQUE;
#endif
		}
	}
}

void LoadReliquaryPalette()
{
	if (HeadlessMode)
		return;

	// Load Cathedral base palette with blend=false to populate untouched 128..255 without flashing.
	LoadPalette("levels\\l1data\\l1_1.pal", /*blend=*/false);
	BuildReliquaryPalette(orig_palette, currlevel);
	GenerateBlendedLookupTable(orig_palette, -1, -1);
	MakeLightTable();
}

void LoadRndLvlPal(dungeon_type l)
{
	if (HeadlessMode)
		return;

	// Town (Tristram) always uses its original vanilla palette so returning to Town
	// or starting a New Game never recolors Tristram.
	if (l == DTYPE_TOWN) {
		LoadPalette("levels\\towndata\\town.pal");
		return;
	}

	// Preserve exact vanilla GenerateRnd(4) call count for dungeon levels
	// so dungeon generation seeds and multiplayer sync remain 100% identical.
	int rv = GenerateRnd(4) + 1;

	if (IsReliquaryLevel(currlevel)) {
		LoadReliquaryPalette();
		return;
	}

	if (const char *lockedPalPath = GetLockedLevelPalettePath(currlevel, l); lockedPalPath != nullptr) {
		if (AssetPaletteExists(lockedPalPath)) {
			LoadPalette(lockedPalPath);
		} else {
			LoadPalette("nlevels\\l6data\\l6base2.pal");
		}
		return;
	}

	const bool allowRandomPalette = *sgOptions.Graphics.randomizePalette && currlevel != 24;

	if (allowRandomPalette) {
		const uint32_t hash = GetLevelPaletteHash(l);
		char szRndFileName[64];

		struct RndPalInfo {
			const char *folder;
			const char *prefix;
			uint32_t count;
			size_t cacheSlot;
		};

		RndPalInfo info = { "l1data", "l1", 66, 0 };
		switch (l) {
		case DTYPE_CATHEDRAL:
			info = { "l1data", "l1", 66, 0 };
			break;
		case DTYPE_CATACOMBS:
			info = { "l2data", "l2", 74, 1 };
			break;
		case DTYPE_CAVES:
			info = { "l3data", "l3", 58, 2 };
			break;
		case DTYPE_HELL:
			info = { "l4data", "l4", 46, 3 };
			break;
		case DTYPE_NEST:
			info = { "l6data", "l6", 79, 4 };
			break;
		case DTYPE_CRYPT:
			info = { "l5data", "l5", 74, 5 };
			break;
		default:
			break;
		}

		struct ValidPaletteCacheEntry {
			bool scanned = false;
			std::vector<uint32_t> validIndices;
		};
		static std::array<ValidPaletteCacheEntry, 6> sValidPaletteCache;
		ValidPaletteCacheEntry &cache = sValidPaletteCache[info.cacheSlot];

		if (!cache.scanned) {
			cache.scanned = true;
			cache.validIndices.clear();
			for (uint32_t idx = 1; idx <= info.count; idx++) {
				*fmt::format_to(szRndFileName, R"(palette\{0}\{1}_{2}.pal)", info.folder, info.prefix, idx) = '\0';
				if (!AssetPaletteExists(szRndFileName)) {
					if (idx == 1)
						break; // Palette folder for this dungeon is not installed
					continue;
				}
				std::array<RawPalColor, 256> probeData;
				LoadFileInMem(szRndFileName, probeData);
				if (IsMultiHuePalette(probeData)) {
					cache.validIndices.push_back(idx);
				}
			}
		}

		const uint32_t rndIdx = SelectUniformRandomPaletteIndex(cache.validIndices, hash);
		if (rndIdx != 0) {
			*fmt::format_to(szRndFileName, R"(palette\{0}\{1}_{2}.pal)", info.folder, info.prefix, rndIdx) = '\0';
			std::array<RawPalColor, 256> palData;
			LoadFileInMem(szRndFileName, palData);

			// Load the vanilla base palette first so animated/special ramps (like Hell's
			// red blood/lava ramp 1..31) and luminance floor targets have authentic vanilla shades ready
			if (l == DTYPE_CRYPT) {
				LoadPalette("nlevels\\l5data\\l5base.pal", /*blend=*/false);
			} else if (l == DTYPE_NEST) {
				const int nestRv = (!*sgOptions.Graphics.alternateNestArt) ? (rv + 1) : rv;
				char szBase[32];
				*fmt::format_to(szBase, R"(nlevels\l6data\l6base{0}.pal)", nestRv) = '\0';
				LoadPalette(szBase, /*blend=*/false);
			} else {
				char szBase[32];
				*fmt::format_to(szBase, R"(levels\l{0}data\l{0}_{1}.pal)", static_cast<int>(l), rv) = '\0';
				LoadPalette(szBase, /*blend=*/false);
			}

			const std::array<SDL_Color, 256> basePalette = orig_palette;

			for (unsigned i = 0; i < palData.size(); i++) {
				if (l == DTYPE_HELL) {
					// In Hell, indices 1..31 are the animated red blood/lava ramp, and strongly red
					// vanilla entries in 32..127 are Hell's blood/flesh/lava — always keep them red!
					if (i >= 1 && i <= 31)
						continue;
					if (i >= 32 && i < 128) {
						const int vr = orig_palette[i].r;
						const int vg = orig_palette[i].g;
						const int vb = orig_palette[i].b;
						if (vr > 36 && vr > (vg * 3) / 2 && vr > (vb * 3) / 2) {
							// Keep red-dominant Hell blood/lava/flesh in the red family
							// (scale brightness by palData luminance while preserving vanilla red ratio)
							const int vLum = std::max(1, vr * 2 + vg * 3 + vb);
							const int pLum = static_cast<int>(palData[i].r) * 2 + static_cast<int>(palData[i].g) * 3 + static_cast<int>(palData[i].b);
							orig_palette[i].r = static_cast<Uint8>(clamp((vr * pLum) / vLum, 0, 255));
							orig_palette[i].g = static_cast<Uint8>(clamp((vg * pLum) / vLum, 0, 255));
							orig_palette[i].b = static_cast<Uint8>(clamp((vb * pLum) / vLum, 0, 255));
							continue;
						}
					}
				}
				orig_palette[i].r = palData[i].r;
				orig_palette[i].g = palData[i].g;
				orig_palette[i].b = palData[i].b;
#ifndef USE_SDL1
				orig_palette[i].a = SDL_ALPHA_OPAQUE;
#endif
			}

			ApplyRandomPaletteLuminanceFloor(orig_palette, basePalette);

			if (l == DTYPE_CAVES) {
				ApplyCavesLavaVariant(hash);
				GenerateBlendedLookupTable(orig_palette, 1, 31);
			} else if (l == DTYPE_HELL) {
				ApplyHellLavaVariant(hash);
				GenerateBlendedLookupTable(orig_palette, -1, -1);
			} else if (l == DTYPE_CRYPT) {
				GenerateBlendedLookupTable(orig_palette, 1, 31);
			} else if (l == DTYPE_NEST) {
				GenerateBlendedLookupTable(orig_palette, 1, 15);
			} else {
				GenerateBlendedLookupTable(orig_palette, -1, -1);
			}
			return;
		}
	}

	if (l == DTYPE_CRYPT) {
		LoadPalette("nlevels\\l5data\\l5base.pal");
		if (allowRandomPalette)
			ApplyLevelPaletteVariation(l, GetLevelPaletteHash(l));
		return;
	}

	char szFileName[27];
	if (l == DTYPE_NEST) {
		if (!*sgOptions.Graphics.alternateNestArt) {
			rv++;
		}
		*fmt::format_to(szFileName, R"(nlevels\l{0}data\l{0}base{1}.pal)", 6, rv) = '\0';
	} else {
		*fmt::format_to(szFileName, R"(levels\l{0}data\l{0}_{1}.pal)", static_cast<int>(l), rv) = '\0';
	}
	LoadPalette(szFileName);
	if (allowRandomPalette)
		ApplyLevelPaletteVariation(l, GetLevelPaletteHash(l));
}

void ClearPaletteToBlack(std::array<SDL_Color, 256> &palette)
{
	for (auto &color : palette) {
		color.r = 0;
		color.g = 0;
		color.b = 0;
#ifndef USE_SDL1
		color.a = SDL_ALPHA_OPAQUE;
#endif
	}
}

void IncreaseGamma()
{
	int gammaValue = *sgOptions.Graphics.gammaCorrection;
	if (gammaValue < 100) {
		sgOptions.Graphics.gammaCorrection.SetValue(std::min(gammaValue + 5, 100));
		if (sgbFadedIn) {
			ApplyGamma(system_palette, logical_palette, 256);
			palette_update();
		}
	}
}

void DecreaseGamma()
{
	int gammaValue = *sgOptions.Graphics.gammaCorrection;
	if (gammaValue > 30) {
		sgOptions.Graphics.gammaCorrection.SetValue(std::max(gammaValue - 5, 30));
		if (sgbFadedIn) {
			ApplyGamma(system_palette, logical_palette, 256);
			palette_update();
		}
	}
}

int UpdateGamma(int gamma)
{
	if (gamma > 0) {
		sgOptions.Graphics.gammaCorrection.SetValue(130 - gamma);
		if (sgbFadedIn) {
			ApplyGamma(system_palette, logical_palette, 256);
			palette_update();
		}
	}
	return 130 - *sgOptions.Graphics.gammaCorrection;
}

void SetFadeLevel(int fadeval, bool updateHardwareCursor)
{
	for (int i = 0; i < 256; i++) {
		system_palette[i].r = (fadeval * logical_palette[i].r) / 256;
		system_palette[i].g = (fadeval * logical_palette[i].g) / 256;
		system_palette[i].b = (fadeval * logical_palette[i].b) / 256;
	}
	if (HeadlessMode)
		return;

	palette_update();
	if (updateHardwareCursor && IsHardwareCursor()) {
		ReinitializeHardwareCursor();
	}
}

void BlackPalette()
{
	// Keep logical_palette and system_palette black across palette/level swaps
	// until the new level has rendered and PaletteFadeIn() begins.
	ClearPaletteToBlack(logical_palette);
	SetFadeLevel(0, /*updateHardwareCursor=*/false);
	sgbFadedIn = false;
}

void PaletteFadeIn(int fr)
{
	if (HeadlessMode) {
		logical_palette = orig_palette;
		ApplyGamma(system_palette, orig_palette, 256);
		sgbFadedIn = true;
		return;
	}
	if (demo::IsRunning())
		fr = 0;

	ApplyGamma(logical_palette, orig_palette, 256);

	if (fr > 0) {
		const uint32_t tc = SDL_GetTicks();
		fr *= 3;
		uint32_t prevFadeValue = 255;
		for (uint32_t i = 0; i < 256; i = fr * (SDL_GetTicks() - tc) / 50) {
			if (i != prevFadeValue) {
				// We can skip hardware cursor update for fade level 0 (everything is black).
				SetFadeLevel(i, /*updateHardwareCursor=*/i != 0u);
				prevFadeValue = i;
			}
			BltFast(nullptr, nullptr);
			RenderPresent();
		}
		SetFadeLevel(256);
	} else {
		SetFadeLevel(256);
		BltFast(nullptr, nullptr);
		RenderPresent();
	}

	logical_palette = orig_palette;

	sgbFadedIn = true;
}

void PaletteFadeOut(int fr)
{
	if (!sgbFadedIn)
		return;
	if (HeadlessMode) {
		ClearPaletteToBlack(logical_palette);
		SetFadeLevel(0, /*updateHardwareCursor=*/false);
		sgbFadedIn = false;
		return;
	}
	if (demo::IsRunning())
		fr = 0;

	// Apply current gamma before fading out so frame 1 does not snap in brightness.
	ApplyGamma(logical_palette, logical_palette, 256);

	if (fr > 0) {
		const uint32_t tc = SDL_GetTicks();
		fr *= 3;
		uint32_t prevFadeValue = 0;
		for (uint32_t i = 0; i < 256; i = fr * (SDL_GetTicks() - tc) / 50) {
			if (i != prevFadeValue) {
				SetFadeLevel(256 - i);
				prevFadeValue = i;
			}
			BltFast(nullptr, nullptr);
			RenderPresent();
		}
		SetFadeLevel(0);
		BltFast(nullptr, nullptr);
		RenderPresent();
	} else {
		SetFadeLevel(0);
		BltFast(nullptr, nullptr);
		RenderPresent();
	}

	ClearPaletteToBlack(logical_palette);
	sgbFadedIn = false;
}

bool IsPaletteFadedIn()
{
	return sgbFadedIn && !HeadlessMode;
}

void palette_update_caves()
{
	if (!sgbFadedIn)
		return;
	CycleColors(1, 31);
	palette_update(0, 31);
}

/**
 * @brief Cycle the lava every other frame, and glow every frame
 * Lava has 15 colors and the glow 16, so the full animation has 240 frames before it loops
 */
void palette_update_crypt()
{
	if (!sgbFadedIn)
		return;
	static bool delayLava = false;

	if (!delayLava) {
		CycleColorsReverse(1, 15);
		delayLava = false;
	}

	CycleColorsReverse(16, 31);
	palette_update(0, 31);
	delayLava = !delayLava;
}

/**
 * @brief Cycle the pond waves and bubles colors every 3rd frame
 * Bubles have 8 colors and waves 7, so the full animation has 56 frames before it loops
 */
void palette_update_hive()
{
	if (!sgbFadedIn)
		return;
	static uint8_t delay = 0;

	if (delay != 2) {
		delay++;
		return;
	}

	CycleColorsReverse(1, 8);
	CycleColorsReverse(9, 15);
	palette_update(0, 15);
	delay = 0;
}

void palette_update_quest_palette(int n)
{
	if (!sgbFadedIn)
		return;
	int i = 32 - n;
	logical_palette[i] = orig_palette[i];
	ApplyGamma(system_palette, logical_palette, 32);
	palette_update(0, 31);
	// Update blended transparency, but only for the color that was updated
	for (int j = 0; j < 256; j++) {
		if (i == j) { // No need to calculate transparency between 2 identical colors
			paletteTransparencyLookup[i][j] = j;
			continue;
		}
		SDL_Color blendedColor;
		blendedColor.r = ((int)logical_palette[i].r + (int)logical_palette[j].r) / 2;
		blendedColor.g = ((int)logical_palette[i].g + (int)logical_palette[j].g) / 2;
		blendedColor.b = ((int)logical_palette[i].b + (int)logical_palette[j].b) / 2;
		Uint8 best = FindBestMatchForColor(logical_palette, blendedColor, 1, 31);
		paletteTransparencyLookup[i][j] = paletteTransparencyLookup[j][i] = best;
	}
}

} // namespace devilution
