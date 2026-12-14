#include <array>
#include <cstdint>
#include <cstring>

#include <gtest/gtest.h>

#include "automap.h"
#include "diablo.h"
#include "engine/palette.h"
#include "engine/surface.hpp"
#include "options.h"

namespace devilution {
namespace {

class AutomapOpacityTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadlessMode_ = HeadlessMode;
		prevOpacity_ = *sgOptions.Graphics.automapOpacity;
		prevGamma_ = *sgOptions.Graphics.gammaCorrection;
		prevAutomapActive_ = AutomapActive;
		prevOrigPalette_ = orig_palette;
		prevLogicalPalette_ = logical_palette;
		prevSystemPalette_ = system_palette;
		HeadlessMode = true;
		SetAutomapOpacityPercent(kMaxAutomapOpacityPercent);
	}

	void TearDown() override
	{
		sgOptions.Graphics.automapOpacity.SetValue(prevOpacity_);
		sgOptions.Graphics.gammaCorrection.SetValue(prevGamma_);
		AutomapActive = prevAutomapActive_;
		orig_palette = prevOrigPalette_;
		logical_palette = prevLogicalPalette_;
		system_palette = prevSystemPalette_;
		HeadlessMode = prevHeadlessMode_;
	}

	bool prevHeadlessMode_ = true;
	int prevOpacity_ = 100;
	int prevGamma_ = 100;
	bool prevAutomapActive_ = false;
	std::array<SDL_Color, 256> prevOrigPalette_ {};
	std::array<SDL_Color, 256> prevLogicalPalette_ {};
	std::array<SDL_Color, 256> prevSystemPalette_ {};
};

TEST_F(AutomapOpacityTest, DefaultConfigIs100AndClampingStepsIn10PercentIncrements)
{
	// Fresh GraphicsOptions defaults to 100% opaque (classic behavior).
	GraphicsOptions freshGraphics;
	EXPECT_EQ(*freshGraphics.automapOpacity, 100);
	EXPECT_EQ(GetAutomapOpacityPercent(), 100);

	// Clamping below min and above max.
	EXPECT_EQ(SetAutomapOpacityPercent(0), 20);
	EXPECT_EQ(GetAutomapOpacityPercent(), 20);
	EXPECT_EQ(*sgOptions.Graphics.automapOpacity, 20);

	EXPECT_EQ(SetAutomapOpacityPercent(-50), 20);
	EXPECT_EQ(SetAutomapOpacityPercent(15), 20);
	EXPECT_EQ(SetAutomapOpacityPercent(150), 100);
	EXPECT_EQ(GetAutomapOpacityPercent(), 100);

	// Snapping to 10% steps.
	EXPECT_EQ(SetAutomapOpacityPercent(24), 20);
	EXPECT_EQ(SetAutomapOpacityPercent(25), 30);
	EXPECT_EQ(SetAutomapOpacityPercent(53), 50);
	EXPECT_EQ(SetAutomapOpacityPercent(87), 90);
	EXPECT_EQ(SetAutomapOpacityPercent(96), 100);

	// Wheel stepping: -10 on scroll down, +10 on scroll up, clamped [20, 100].
	SetAutomapOpacityPercent(100);
	EXPECT_EQ(AdjustAutomapOpacityByWheel(1), 100);
	EXPECT_EQ(AdjustAutomapOpacityByWheel(0), 100);
	for (int expected = 90; expected >= 20; expected -= 10) {
		EXPECT_EQ(AdjustAutomapOpacityByWheel(-1), expected);
		EXPECT_EQ(GetAutomapOpacityPercent(), expected);
	}
	EXPECT_EQ(AdjustAutomapOpacityByWheel(-1), 20);
	EXPECT_EQ(AdjustAutomapOpacityByWheel(-5), 20);

	for (int expected = 30; expected <= 100; expected += 10) {
		EXPECT_EQ(AdjustAutomapOpacityByWheel(1), expected);
		EXPECT_EQ(GetAutomapOpacityPercent(), expected);
	}
	EXPECT_EQ(AdjustAutomapOpacityByWheel(1), 100);
}

TEST_F(AutomapOpacityTest, ShiftScrollRoutingPredicateRespectsModifiersAndModals)
{
	// Only active when AutomapActive && !modalOrMenuConsumingWheel && shiftHeld && !ctrlHeld.
	EXPECT_TRUE(ShouldAdjustAutomapOpacityOnWheel(/*automapActive=*/true, /*modalOrMenuConsumingWheel=*/false, /*shiftHeld=*/true, /*ctrlHeld=*/false));

	// Must NOT trigger when Ctrl is held (Ctrl+Scroll is automap zoom).
	EXPECT_FALSE(ShouldAdjustAutomapOpacityOnWheel(true, false, false, true));
	EXPECT_FALSE(ShouldAdjustAutomapOpacityOnWheel(true, false, true, true));

	// Must NOT trigger when Shift is not held (normal scroll).
	EXPECT_FALSE(ShouldAdjustAutomapOpacityOnWheel(true, false, false, false));

	// Must NOT trigger when automap is closed.
	EXPECT_FALSE(ShouldAdjustAutomapOpacityOnWheel(false, false, true, false));

	// Must NOT trigger when stores / menus / chat log / stash / modals are consuming the wheel.
	EXPECT_FALSE(ShouldAdjustAutomapOpacityOnWheel(true, true, true, false));
}

TEST_F(AutomapOpacityTest, OwnedSurfaceBlendLutMatchesOpacityAndClipsSafely)
{
	// Populate a linear 256-step grayscale orig_palette so index i has RGB(i, i, i).
	for (int i = 0; i < 256; ++i) {
		orig_palette[static_cast<size_t>(i)] = {
			static_cast<Uint8>(i),
			static_cast<Uint8>(i),
			static_cast<Uint8>(i),
			255
		};
	}

	constexpr uint8_t kBgIdx = 40;
	constexpr uint8_t kFgIdx = 220;

	auto renderAndReadPixel = [&](int opacityPct) -> uint8_t {
		OwnedSurface surface(64, 64);
		std::memset(surface.begin(), kBgIdx, static_cast<size_t>(surface.pitch()) * static_cast<size_t>(surface.h()));
		SetAutomapOpacityPercent(opacityPct);
		DrawAutomapLineNEWithOpacity(surface, { 10, 30 }, 8, kFgIdx);
		return surface[{ 10, 30 }];
	};

	const uint8_t px100 = renderAndReadPixel(100);
	const uint8_t px50 = renderAndReadPixel(50);
	const uint8_t px20 = renderAndReadPixel(20);

	// At 100%: exact opaque foreground index.
	EXPECT_EQ(px100, kFgIdx);

	// At 50%: midpoint between bg (40) and fg (220) -> 130.
	EXPECT_GT(px50, kBgIdx);
	EXPECT_LT(px50, kFgIdx);
	EXPECT_EQ(px50, 130);

	// At 20%: 20% toward fg (40 + 0.2 * 180 = 76), strictly closer to bg than 50%.
	EXPECT_GT(px20, kBgIdx);
	EXPECT_LT(px20, px50);
	EXPECT_EQ(px20, 76);

	// Verify automatic LUT invalidation when orig_palette changes.
	orig_palette[kFgIdx] = { 120, 120, 120, 255 };
	const uint8_t px50AfterPaletteChange = renderAndReadPixel(50);
	// New midpoint between bg (40) and fg (120) -> 80.
	EXPECT_EQ(px50AfterPaletteChange, 80);

	// Verify zero OOB writes across all 4 clipped edges at <100% opacity.
	OwnedSurface clipped(32, 32);
	std::memset(clipped.begin(), kBgIdx, static_cast<size_t>(clipped.pitch()) * static_cast<size_t>(clipped.h()));
	SetAutomapOpacityPercent(40);
	DrawAutomapLineNEWithOpacity(clipped, { -10, 2 }, 12, kFgIdx);
	DrawAutomapLineNEWithOpacity(clipped, { 24, 31 }, 12, kFgIdx);
	DrawAutomapLineNEWithOpacity(clipped, { 0, -4 }, 10, kFgIdx);
	DrawAutomapLineNEWithOpacity(clipped, { 30, 5 }, 10, kFgIdx);
	// Unrelated interior pixel must remain untouched.
	EXPECT_EQ((clipped[{ 15, 15 }]), kBgIdx);
}

TEST_F(AutomapOpacityTest, BlendLutUsesOrigPaletteWhenLogicalBlackOrMidFadeAndExcludesCyclingIndices)
{
	// Fill orig_palette with a linear grayscale ramp for 32..255, black at 0,
	// and plant an EXACT RGB trap inside animated cycling indices 1..31.
	for (int i = 0; i < 256; ++i) {
		orig_palette[static_cast<size_t>(i)] = {
			static_cast<Uint8>(i),
			static_cast<Uint8>(i),
			static_cast<Uint8>(i),
			255
		};
	}
	// Make index 15 an exact match for RGB(18, 18, 18) while 0 is (0,0,0) and 32 is (32,32,32).
	// Also test a bright exact match at index 10 = RGB(120, 120, 120) when index 120 is shifted slightly.
	orig_palette[10] = { 120, 120, 120, 255 };
	orig_palette[120] = { 121, 121, 121, 255 };
	orig_palette[15] = { 18, 18, 18, 255 };

	// 1. Set logical_palette to all-black (fade == 0) — automap LUT MUST still resolve against orig_palette!
	for (auto &c : logical_palette) {
		c = { 0, 0, 0, 255 };
	}

	auto blendSingle = [](uint8_t bgIdx, uint8_t fgIdx, int opacityPct) -> uint8_t {
		OwnedSurface surface(32, 32);
		std::memset(surface.begin(), bgIdx, static_cast<size_t>(surface.pitch()) * static_cast<size_t>(surface.h()));
		SetAutomapOpacityPercent(opacityPct);
		DrawAutomapLineNEWithOpacity(surface, { 8, 16 }, 4, fgIdx);
		return surface[{ 8, 16 }];
	};

	const uint8_t idxBlackLogical = blendSingle(40, 200, 50); // target RGB = 120
	EXPECT_EQ(idxBlackLogical, 119);
	EXPECT_FALSE(idxBlackLogical >= 1 && idxBlackLogical <= 31) << "Cycling index picked despite exclusion";

	// Even when target RGB (18, 18, 18) is an exact match for cycling index 15, result must NEVER be in 1..31.
	const uint8_t idxDarkTarget = blendSingle(0, 36, 50); // target RGB = 18
	EXPECT_FALSE(idxDarkTarget >= 1 && idxDarkTarget <= 31) << "Cycling index " << static_cast<int>(idxDarkTarget) << " leaked";
	EXPECT_EQ(idxDarkTarget, 32); // 32 is distance 14 vs 0 distance 18 -> 32 wins, never 15!

	// 2. Set logical_palette to a darkened mid-fade palette (25% brightness) -> result must be identical.
	for (int i = 0; i < 256; ++i) {
		logical_palette[static_cast<size_t>(i)] = {
			static_cast<Uint8>(i / 4),
			static_cast<Uint8>(i / 4),
			static_cast<Uint8>(i / 4),
			255
		};
	}
	const uint8_t idxMidFadeLogical = blendSingle(40, 200, 50);
	EXPECT_EQ(idxMidFadeLogical, idxBlackLogical);

	// 3. Exhaustive check: across ALL 256 background indices, blend LUT NEVER outputs cycling indices 1..31.
	for (int bg = 0; bg < 256; ++bg) {
		const uint8_t outIdx = blendSingle(static_cast<uint8_t>(bg), 200, 50);
		EXPECT_FALSE(outIdx >= 1 && outIdx <= 31)
		    << "bg=" << bg << " produced cycling index " << static_cast<int>(outIdx);
	}

	// 4. InitAutomapOnce() invalidates cache cleanly.
	InitAutomapOnce();
	const uint8_t idxAfterInit = blendSingle(40, 200, 50);
	EXPECT_EQ(idxAfterInit, 119);
}

TEST_F(AutomapOpacityTest, LevelTransitionPaletteSwapKeepsLogicalAndSystemPaletteBlackUntilFadeIn)
{
	auto isAllBlack = [](const std::array<SDL_Color, 256> &pal) -> bool {
		for (const auto &c : pal) {
			if (c.r != 0 || c.g != 0 || c.b != 0) {
				return false;
			}
		}
		return true;
	};

	// Old level palette (warm red/amber).
	for (int i = 0; i < 256; ++i) {
		orig_palette[static_cast<size_t>(i)] = {
			static_cast<Uint8>(i),
			static_cast<Uint8>(i / 2),
			static_cast<Uint8>(i / 4),
			255
		};
	}

	// Faded in on old level.
	sgOptions.Graphics.gammaCorrection.SetValue(100);
	PaletteFadeIn(8);
	EXPECT_FALSE(isAllBlack(logical_palette));
	EXPECT_FALSE(isAllBlack(system_palette));

	// Transition begins: fade out old level.
	PaletteFadeOut(8);
	EXPECT_TRUE(isAllBlack(logical_palette)) << "logical_palette must stay black after PaletteFadeOut";
	EXPECT_TRUE(isAllBlack(system_palette)) << "system_palette must stay black after PaletteFadeOut";

	// Swap orig_palette to new level palette (cool blue/grayscale) while faded out.
	for (int i = 0; i < 256; ++i) {
		orig_palette[static_cast<size_t>(i)] = {
			static_cast<Uint8>(i / 4),
			static_cast<Uint8>(i / 2),
			static_cast<Uint8>(i),
			255
		};
	}

	// Gamma adjustments and dungeon palette cycling during fade-out MUST NOT push non-black colors!
	IncreaseGamma();
	DecreaseGamma();
	UpdateGamma(100);
	palette_update_caves();
	palette_update_crypt();
	palette_update_hive();
	palette_update_quest_palette(10);

	EXPECT_TRUE(isAllBlack(logical_palette)) << "logical_palette leaked non-black colors during level load";
	EXPECT_TRUE(isAllBlack(system_palette)) << "system_palette flashed non-black colors before PaletteFadeIn";

	// Pre-fade automap draw (as executed by DrawAndBlit before PaletteFadeIn) still blends cleanly against new orig_palette.
	OwnedSurface preFadeSurf(32, 32);
	std::memset(preFadeSurf.begin(), 40, static_cast<size_t>(preFadeSurf.pitch()) * static_cast<size_t>(preFadeSurf.h()));
	SetAutomapOpacityPercent(50);
	DrawAutomapLineNEWithOpacity(preFadeSurf, { 8, 16 }, 4, 200);
	EXPECT_EQ((preFadeSurf[{ 8, 16 }]), 120);

	// Now PaletteFadeIn begins for the new level: logical_palette and system_palette adopt the new level's palette.
	PaletteFadeIn(8);
	EXPECT_EQ(logical_palette[200].r, orig_palette[200].r);
	EXPECT_EQ(logical_palette[200].g, orig_palette[200].g);
	EXPECT_EQ(logical_palette[200].b, orig_palette[200].b);
	EXPECT_FALSE(isAllBlack(system_palette));

	// BlackPalette() cleanly zeroes system_palette while preserving logical_palette for DiabloUI fade-ins.
	BlackPalette();
	EXPECT_FALSE(isAllBlack(logical_palette));
	EXPECT_TRUE(isAllBlack(system_palette));
}

} // namespace
} // namespace devilution
