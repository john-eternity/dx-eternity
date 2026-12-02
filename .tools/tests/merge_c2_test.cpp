#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "DiabloUI/lobby_text_utils.hpp"
#include "engine/bow_sfx.hpp"

namespace {

using devilution::BowSfxSelector;
using devilution::ComputeRgbaFramesVisibleVerticalBounds;
using devilution::ComputeVisibleCenteredDrawY;
using devilution::kBowSfxVariantCount;
using devilution::kMaxMonsterBowShotsPerWindow;
using devilution::kMonsterBowVolleyWindowMs;
using devilution::MonsterBowVolleyThrottle;

TEST(MergeC2BowSfxTest, ZeroAndSingleVariantBehavior)
{
	BowSfxSelector sel(0x123456789ABCDEF0ULL);

	const std::array<bool, kBowSfxVariantCount> none = { false, false, false, false, false };
	EXPECT_EQ(sel.PickNext(none), -1);
	EXPECT_EQ(sel.LastIndex(), -1);

	const std::array<bool, kBowSfxVariantCount> onlyThird = { false, false, true, false, false };
	for (int i = 0; i < 16; ++i) {
		EXPECT_EQ(sel.PickNext(onlyThird), 2);
		EXPECT_EQ(sel.LastIndex(), 2);
	}

	sel.Reset();
	EXPECT_EQ(sel.LastIndex(), -1);
}

TEST(MergeC2BowSfxTest, FiveVariantsNeverRepeatAndCoverAll)
{
	BowSfxSelector sel(0xCAFEBABE1337BEEFULL);
	const std::array<bool, kBowSfxVariantCount> all = { true, true, true, true, true };
	std::array<int, kBowSfxVariantCount> counts {};

	int prev = -1;
	for (int i = 0; i < 10000; ++i) {
		const int idx = sel.PickNext(all);
		ASSERT_GE(idx, 0);
		ASSERT_LT(idx, static_cast<int>(kBowSfxVariantCount));
		EXPECT_NE(idx, prev);
		prev = idx;
		++counts[static_cast<std::size_t>(idx)];
	}

	for (std::size_t i = 0; i < kBowSfxVariantCount; ++i) {
		EXPECT_GT(counts[i], 1000);
	}
}

TEST(MergeC2BowSfxTest, PreferredSubsetHonoredWithoutImmediateRepeat)
{
	BowSfxSelector sel(0xDEADBEEF42424242ULL);
	const std::array<bool, kBowSfxVariantCount> all = { true, true, true, true, true };
	const std::array<bool, kBowSfxVariantCount> pref01 = { true, true, false, false, false };

	const int first = sel.PickNext(all, &pref01);
	EXPECT_TRUE(first == 0 || first == 1);

	const int second = sel.PickNext(all, &pref01);
	EXPECT_TRUE(second == 0 || second == 1);
	EXPECT_NE(second, first);

	// If only the just-played variant is preferred, fall back to any non-repeating available variant.
	std::array<bool, kBowSfxVariantCount> onlyLastPref {};
	onlyLastPref[static_cast<std::size_t>(second)] = true;
	const int third = sel.PickNext(all, &onlyLastPref);
	EXPECT_NE(third, second);
}

TEST(MergeC2BowSfxTest, MonsterVolleyThrottleCapsAtTwoPer40MsAndWrapsCleanly)
{
	MonsterBowVolleyThrottle throttle;
	ASSERT_EQ(kMaxMonsterBowShotsPerWindow, 2U);
	ASSERT_EQ(kMonsterBowVolleyWindowMs, 40U);

	EXPECT_TRUE(throttle.TryAcquire(1000U));
	EXPECT_TRUE(throttle.TryAcquire(1015U));
	EXPECT_FALSE(throttle.TryAcquire(1020U));
	EXPECT_FALSE(throttle.TryAcquire(1039U));

	// Window expires at 1040 ms
	EXPECT_TRUE(throttle.TryAcquire(1040U));
	EXPECT_TRUE(throttle.TryAcquire(1055U));
	EXPECT_FALSE(throttle.TryAcquire(1079U));

	// Verify uint32_t wraparound across UINT32_MAX -> 0
	throttle.Reset();
	const std::uint32_t nearMax = std::numeric_limits<std::uint32_t>::max() - 10U;
	EXPECT_TRUE(throttle.TryAcquire(nearMax));
	EXPECT_TRUE(throttle.TryAcquire(nearMax + 5U));
	EXPECT_FALSE(throttle.TryAcquire(nearMax + 25U));
	EXPECT_TRUE(throttle.TryAcquire(nearMax + 40U));
}

TEST(MergeC2LobbyLogoCenteringTest, VisibleVerticalBoundsUnionAndThresholds)
{
	constexpr int w = 8;
	constexpr int h = 100;
	constexpr std::size_t frameCount = 2;
	std::vector<uint8_t> frames(frameCount * w * h * 4u, 0u);

	auto setPx = [&](std::size_t f, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
		const std::size_t off = (f * w * h + static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)) * 4u;
		frames[off + 0] = r;
		frames[off + 1] = g;
		frames[off + 2] = b;
		frames[off + 3] = a;
	};

	// Invisible noise: low alpha (alpha = 15) and dark opaque padding (rgb = 12, alpha = 255)
	setPx(0, 2, 5, 255, 180, 40, 15);
	setPx(0, 3, 10, 12, 12, 12, 255);
	setPx(1, 4, 95, 10, 8, 12, 255);

	// Empty-only scan should fall back to [0, h - 1]
	int minY = -1;
	int maxY = -1;
	ComputeRgbaFramesVisibleVerticalBounds(frames.data(), w, h, frameCount, minY, maxY);
	EXPECT_EQ(minY, 0);
	EXPECT_EQ(maxY, h - 1);

	// Add visible pixels across two different frames: flame tip at y=22 (frame 1), base at y=84 (frame 0)
	setPx(1, 5, 22, 220, 90, 20, 200);
	setPx(0, 1, 84, 180, 40, 15, 255);
	ComputeRgbaFramesVisibleVerticalBounds(frames.data(), w, h, frameCount, minY, maxY);
	EXPECT_EQ(minY, 22);
	EXPECT_EQ(maxY, 84);
}

TEST(MergeC2LobbyLogoCenteringTest, TopPaddedCanvasCentersVisibleArtworkEquidistantWithSafeClamping)
{
	// Simulated 599x337 burning infinity GIF with heavy top padding above flames [64..330]
	constexpr int srcH = 337;
	constexpr int visMinY = 64;
	constexpr int visMaxY = 330;

	struct ViewportCase {
		int slotTopY;
		int slotH;
		int drawH;
		int padY;
	};
	const ViewportCase cases[] = {
		{ 10, 68, 74, 4 },   // ~640x480
		{ 14, 104, 114, 4 }, // ~1280x720
		{ 18, 160, 140, 4 }, // ~1920x1080
	};

	for (const auto &c : cases) {
		const int drawY = ComputeVisibleCenteredDrawY(
		    c.slotTopY, c.slotH, srcH, visMinY, visMaxY, c.drawH, c.padY);

		const float scaleY = static_cast<float>(c.drawH) / static_cast<float>(srcH);
		const float visTop = static_cast<float>(drawY) + static_cast<float>(visMinY) * scaleY;
		const float visBot = static_cast<float>(drawY) + static_cast<float>(visMaxY + 1) * scaleY;

		const float topGap = visTop - static_cast<float>(c.slotTopY);
		const float botGap = static_cast<float>(c.slotTopY + c.slotH) - visBot;

		// Top and bottom gaps around visible artwork are equidistant within integer rounding (<= 1.0px)
		EXPECT_NEAR(topGap, botGap, 1.0f);
		// Safe clamping: visible flame tips never clip top rail border and bottom emblem never clips CHANNELS
		EXPECT_GE(topGap, static_cast<float>(c.padY) - 0.5f);
		EXPECT_GE(botGap, static_cast<float>(c.padY) - 0.5f);
	}
}

} // namespace
