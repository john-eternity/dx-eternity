#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

#include <gtest/gtest.h>

#include "engine/palette.h"

namespace devilution {
namespace {

float ComputeLuminance(const SDL_Color &c)
{
	return 0.2126F * static_cast<float>(c.r)
	    + 0.7152F * static_cast<float>(c.g)
	    + 0.0722F * static_cast<float>(c.b);
}

TEST(RandomPaletteLuminanceTest, LiftsCrushedTileRampsWithoutDarkeningBrightOrMutatingNonTileIndices)
{
	std::array<SDL_Color, 256> base {};
	std::array<SDL_Color, 256> pal {};

	for (unsigned i = 0; i < 256; ++i) {
		base[i] = { static_cast<Uint8>((i * 3) % 256), static_cast<Uint8>((i * 5) % 256), static_cast<Uint8>((i * 7) % 256), 255 };
		pal[i] = { static_cast<Uint8>((i * 11) % 256), static_cast<Uint8>((i * 13) % 256), static_cast<Uint8>((i * 17) % 256), 255 };
	}

	// Set up controlled tile-ramp test cases in 32..127:
	// 1) Normal dark crushed ramp (indices 32..47): random is half as bright as base with distinct warm-purple hue
	for (unsigned i = 32; i < 48; ++i) {
		const Uint8 bVal = static_cast<Uint8>(140 - (i - 32) * 7);
		base[i] = { bVal, bVal, bVal, 255 };
		pal[i] = { static_cast<Uint8>(bVal / 2), static_cast<Uint8>(bVal / 4), static_cast<Uint8>((bVal * 3) / 5), 255 };
	}
	// 2) Already brighter entries (indices 48..63): must NOT be darkened
	for (unsigned i = 48; i < 64; ++i) {
		base[i] = { 40, 40, 40, 255 };
		pal[i] = { 180, 120, 90, 255 };
	}
	// 3) Near-black noisy entries (indices 64..71): must lift neutrally without neon explosion
	for (unsigned i = 64; i < 72; ++i) {
		base[i] = { 30, 30, 30, 255 };
		pal[i] = { static_cast<Uint8>(i % 3), 0, static_cast<Uint8>((i + 1) % 2), 255 };
	}
	// 4) Scale-capped saturated blue entry (index 72: 60 * 4.0 = 240, then smoothly lifted to baseLum)
	base[72] = { 50, 50, 50, 255 };
	pal[72] = { 0, 0, 60, 255 };
	// 5) Base black entry (index 73): must remain untouched
	base[73] = { 0, 0, 0, 255 };
	pal[73] = { 12, 34, 56, 255 };
	// 6) Channel-clipped saturated blue entry (index 74: 120 * 4.0 clips to 255, remaining luminance filled smoothly)
	base[74] = { 50, 50, 50, 255 };
	pal[74] = { 0, 0, 120, 255 };

	const std::array<SDL_Color, 256> originalPal = pal;

	ApplyRandomPaletteLuminanceFloor(pal, base);

	// Animated/special indices 0..31 untouched
	for (unsigned i = 0; i < 32; ++i) {
		EXPECT_EQ(pal[i].r, originalPal[i].r);
		EXPECT_EQ(pal[i].g, originalPal[i].g);
		EXPECT_EQ(pal[i].b, originalPal[i].b);
	}

	// Global UI/sprite/gold/health indices 128..255 untouched
	for (unsigned i = 128; i < 256; ++i) {
		EXPECT_EQ(pal[i].r, originalPal[i].r);
		EXPECT_EQ(pal[i].g, originalPal[i].g);
		EXPECT_EQ(pal[i].b, originalPal[i].b);
	}

	// All tile-ramp entries 32..127 with baseLum > 0 meet or exceed base luminance (within 1.0 rounding)
	for (unsigned i = 32; i < 128; ++i) {
		const float baseLum = ComputeLuminance(base[i]);
		if (baseLum > 0.0F) {
			EXPECT_GE(ComputeLuminance(pal[i]), baseLum - 1.0F) << "index " << i;
		}
	}

	// Hue/channel ordering preserved on proportional lift (indices 32..47: b > r > g)
	for (unsigned i = 32; i < 48; ++i) {
		EXPECT_GT(pal[i].b, pal[i].r) << "index " << i;
		EXPECT_GT(pal[i].r, pal[i].g) << "index " << i;
	}

	// Brighter entries (48..63) were never darkened or mutated
	for (unsigned i = 48; i < 64; ++i) {
		EXPECT_EQ(pal[i].r, originalPal[i].r);
		EXPECT_EQ(pal[i].g, originalPal[i].g);
		EXPECT_EQ(pal[i].b, originalPal[i].b);
	}

	// Near-black noisy entries (64..71) lifted neutrally (no neon channel spike)
	for (unsigned i = 64; i < 72; ++i) {
		EXPECT_EQ(pal[i].r, 30);
		EXPECT_EQ(pal[i].g, 30);
		EXPECT_EQ(pal[i].b, 30);
	}

	// Scale-capped saturated blue entry (72) reaches target luminance cleanly while remaining blue-dominant
	EXPECT_GE(ComputeLuminance(pal[72]), ComputeLuminance(base[72]) - 1.0F);
	EXPECT_GE(pal[72].b, 240);
	EXPECT_LT(pal[72].r, pal[72].b);

	// Zero-base entry (73) untouched
	EXPECT_EQ(pal[73].r, originalPal[73].r);
	EXPECT_EQ(pal[73].g, originalPal[73].g);
	EXPECT_EQ(pal[73].b, originalPal[73].b);

	// Channel-clipped saturated blue entry (74) clips blue cleanly at 255 and reaches target luminance
	EXPECT_GE(ComputeLuminance(pal[74]), ComputeLuminance(base[74]) - 1.0F);
	EXPECT_EQ(pal[74].b, 255);
	EXPECT_LT(pal[74].r, pal[74].b);
}

TEST(RandomPaletteLuminanceTest, UniformSelectionEliminatesClusteringAndIsDeterministic)
{
	EXPECT_EQ(SelectUniformRandomPaletteIndex({}, 12345U), 0U);
	EXPECT_EQ(SelectUniformRandomPaletteIndex({ 42U }, 99999U), 42U);

	// Actual 18 passing Crypt palette indices (non-contiguous with a 23-slot gap 47..69)
	const std::vector<uint32_t> cryptValid = {
		5, 6, 10, 11, 12, 13, 17, 23, 24, 26, 27, 39, 40, 41, 45, 46, 70, 71
	};
	ASSERT_EQ(cryptValid.size(), 18U);

	std::map<uint32_t, uint32_t> cryptCounts;
	constexpr uint32_t kCryptSamples = 18000U;
	for (uint32_t h = 0; h < kCryptSamples; ++h) {
		const uint32_t picked = SelectUniformRandomPaletteIndex(cryptValid, h);
		EXPECT_EQ(picked, SelectUniformRandomPaletteIndex(cryptValid, h)); // Deterministic
		cryptCounts[picked]++;
	}
	EXPECT_EQ(cryptCounts.size(), cryptValid.size());
	for (const uint32_t idx : cryptValid) {
		EXPECT_EQ(cryptCounts[idx], kCryptSamples / 18U) << "Crypt index " << idx;
	}

	// 52 passing Nest indices
	std::vector<uint32_t> nestValid;
	nestValid.reserve(52);
	for (uint32_t i = 1; i <= 52; ++i) {
		nestValid.push_back(i * 2 - 1);
	}
	std::map<uint32_t, uint32_t> nestCounts;
	constexpr uint32_t kNestSamples = 52000U;
	for (uint32_t h = 0; h < kNestSamples; ++h) {
		nestCounts[SelectUniformRandomPaletteIndex(nestValid, h)]++;
	}
	EXPECT_EQ(nestCounts.size(), nestValid.size());
	for (const uint32_t idx : nestValid) {
		EXPECT_EQ(nestCounts[idx], kNestSamples / 52U) << "Nest index " << idx;
	}
}

} // namespace
} // namespace devilution
