#include <array>
#include <cstdint>
#include <cstring>

#include <gtest/gtest.h>

#include "automap.h"
#include "engine/palette.h"
#include "engine/surface.hpp"
#include "options.h"

namespace devilution {
namespace {

class AutomapOpacityTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevOpacity_ = *sgOptions.Graphics.automapOpacity;
		prevAutomapActive_ = AutomapActive;
		prevPalette_ = logical_palette;
		SetAutomapOpacityPercent(kMaxAutomapOpacityPercent);
	}

	void TearDown() override
	{
		sgOptions.Graphics.automapOpacity.SetValue(prevOpacity_);
		AutomapActive = prevAutomapActive_;
		logical_palette = prevPalette_;
	}

	int prevOpacity_ = 100;
	bool prevAutomapActive_ = false;
	std::array<SDL_Color, 256> prevPalette_ {};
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
	// Populate a linear 256-step grayscale logical_palette so index i has RGB(i, i, i).
	for (int i = 0; i < 256; ++i) {
		logical_palette[static_cast<size_t>(i)] = {
			static_cast<Uint8>(i),
			static_cast<Uint8>(i),
			static_cast<Uint8>(i),
			255
		};
	}

	constexpr uint8_t kBgIdx = 20;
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

	// At 50%: midpoint between bg (20) and fg (220) -> 120.
	EXPECT_GT(px50, kBgIdx);
	EXPECT_LT(px50, kFgIdx);
	EXPECT_EQ(px50, 120);

	// At 20%: 20% toward fg (20 + 0.2 * 200 = 60), strictly closer to bg than 50%.
	EXPECT_GT(px20, kBgIdx);
	EXPECT_LT(px20, px50);
	EXPECT_EQ(px20, 60);

	// Verify automatic LUT invalidation when logical_palette changes.
	logical_palette[kFgIdx] = { 120, 120, 120, 255 };
	const uint8_t px50AfterPaletteChange = renderAndReadPixel(50);
	// New midpoint between bg (20) and fg (120) -> 70.
	EXPECT_EQ(px50AfterPaletteChange, 70);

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

} // namespace
} // namespace devilution
