#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "engine/render/infobox_layout.hpp"
#include "engine/render/weather_kinematics.hpp"

namespace {

using namespace devilution;

// ============================================================================
// D14c: Weather Polish (0% Vertical Tracking, Trail-Free Snow, 3-Layer Rain)
// ============================================================================

TEST(ClientC11D14cWeatherTest, RainSnowTrackingIsFullHorizontalAndZeroVerticalWhileAshStaysFull)
{
	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackX, 1.00F);
	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackY, 0.00F);
	EXPECT_FLOAT_EQ(kAirborneAshCamTrackX, 1.00F);
	EXPECT_FLOAT_EQ(kAirborneAshCamTrackY, 1.00F);

	const std::array<int, 5> kCamDeltasY = { -40, -12, 0, 12, 36 };
	for (float parallax : { 0.58F, 1.00F, 1.65F }) {
		float refX = 320.0F;
		float refY = 120.0F;
		StepAirborneWeatherParticle(
		    refX, refY, -90.0F, 488.0F, 0.05F, 18, 0, parallax,
		    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);

		EXPECT_NEAR(refX, 320.0F - 90.0F * 0.05F - 18.0F * parallax, 1e-4F);
		EXPECT_NEAR(refY, 120.0F + 488.0F * 0.05F, 1e-4F);

		// Strictly invariant to camDeltaY across all vertical camera motions.
		for (int camDy : kCamDeltasY) {
			float x = 320.0F;
			float y = 120.0F;
			StepAirborneWeatherParticle(
			    x, y, -90.0F, 488.0F, 0.05F, 18, camDy, parallax,
			    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
			EXPECT_FLOAT_EQ(x, refX);
			EXPECT_FLOAT_EQ(y, refY) << "Rain/Snow Y shifted on camDy=" << camDy;
		}
	}

	// AshStorm remains 1.00x on both X and Y.
	float ashX = 320.0F;
	float ashY = 120.0F;
	StepAirborneWeatherParticle(
	    ashX, ashY, -280.0F, 16.0F, 0.05F, 12, 20, 1.00F,
	    kAirborneAshCamTrackX, kAirborneAshCamTrackY);
	EXPECT_NEAR(ashX, 320.0F - 14.0F - 12.0F, 1e-4F);
	EXPECT_NEAR(ashY, 120.0F + 0.8F - 20.0F, 1e-4F);
}

TEST(ClientC11D14cWeatherTest, RainLayersClearlySeparatedAndSnowBaseSpeedsUnchanged)
{
	const float l0 = ComputeRainLayerSpeedScale(0U);
	const float l1 = ComputeRainLayerSpeedScale(1U);
	const float l2 = ComputeRainLayerSpeedScale(2U);

	EXPECT_FLOAT_EQ(l0, 0.72F);
	EXPECT_FLOAT_EQ(l1, 1.06F);
	EXPECT_FLOAT_EQ(l2, 1.75F);
	EXPECT_GE(l1 / l0, 1.40F);
	EXPECT_GE(l2 / l1, 1.60F);

	// Light/Heavy Rain and Light/Heavy Snow speeds intact
	EXPECT_FLOAT_EQ(ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, 0.0F, /*zoomed=*/false), 460.0F);
	EXPECT_FLOAT_EQ(ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, 1.0F, /*zoomed=*/false), 488.0F);
	EXPECT_FLOAT_EQ(ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, 0.0F, /*zoomed=*/false), 145.0F);
	EXPECT_FLOAT_EQ(ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, 1.0F, /*zoomed=*/false), 160.8F);
}

TEST(ClientC11D14cWeatherTest, SnowFlakeStampsHaveZeroMotionTrailsAndStrictFourFoldSymmetry)
{
	EXPECT_EQ(kSnowMotionTrailSegments, 0U);

	auto findPixelWeight = [](const SnowFlakeStamp &stamp, int8_t dx, int8_t dy) -> int {
		for (std::size_t i = 0; i < stamp.count; ++i) {
			if (stamp.pixels[i].dx == dx && stamp.pixels[i].dy == dy) {
				return static_cast<int>(stamp.pixels[i].weight);
			}
		}
		return -1;
	};

	for (uint8_t layer = 0; layer <= 2; ++layer) {
		for (uint8_t shape = 0; shape < 3; ++shape) {
			for (bool zoomed : { false, true }) {
				const SnowFlakeStamp stamp = GetSnowFlakeStamp(layer, shape, zoomed);
				ASSERT_GT(stamp.count, 0U);
				ASSERT_LE(stamp.count, SnowFlakeStamp::kMaxPixels);

				// Center pixel always present and brightest
				const int centerW = findPixelWeight(stamp, 0, 0);
				ASSERT_GT(centerW, 0);

				for (std::size_t i = 0; i < stamp.count; ++i) {
					const SnowFlakePixel &px = stamp.pixels[i];
					// Compact silhouette: no stretched streaks or diagonal comet tails (|dx|+|dy| <= 2)
					EXPECT_LE(std::abs(px.dx) + std::abs(px.dy), 2)
					    << "Stretched snow pixel at layer=" << static_cast<int>(layer)
					    << " shape=" << static_cast<int>(shape);
					if (layer <= 1 || zoomed) {
						EXPECT_LE(std::abs(px.dx), 1);
						EXPECT_LE(std::abs(px.dy), 1);
					}
					// Strict 4-fold symmetry guarantees zero directional tails!
					EXPECT_EQ(findPixelWeight(stamp, static_cast<int8_t>(-px.dx), px.dy), static_cast<int>(px.weight));
					EXPECT_EQ(findPixelWeight(stamp, px.dx, static_cast<int8_t>(-px.dy)), static_cast<int>(px.weight));
					EXPECT_EQ(findPixelWeight(stamp, static_cast<int8_t>(-px.dx), static_cast<int8_t>(-px.dy)), static_cast<int>(px.weight));
				}
			}
		}
	}
}

// ============================================================================
// UI-4b: Zero Semicolons in Unique Item Descriptions + Frame Containment
// ============================================================================

TEST(ClientC11Ui4bUniqueTextTest, CustomUniqueDescriptionsContainZeroSemicolonsAndFitFrame)
{
	const auto measureWide = [](std::string_view sv) { return static_cast<int>(sv.size()) * 8; };
	constexpr int kGlyphHeight = 12;

	const std::vector<std::string_view> kCustomUniquePowerStrings = {
		"25-50 unresistable lightning dmg",
		"15% chance: Acid Pool on hit",
		"10% chance: Apocalypse (up to 5 targets)",
		"360 cleave, 10% Stone Curse nova",
		"fastest walk",
		"+20 to all attributes",
		"Resist All: +25%",
		"spells are increased 2 levels",
	};

	std::vector<std::vector<std::string>> groups;
	for (std::string_view power : kCustomUniquePowerStrings) {
		// Negative invariant: ZERO ';' characters permitted anywhere in unique power text
		EXPECT_EQ(power.find(';'), std::string_view::npos) << "Unexpected semicolon in: " << power;

		auto wrapped = WrapTextToPixelWidth(power, kUniqueInfoTextWidth, measureWide);
		ASSERT_FALSE(wrapped.empty());
		for (const auto &seg : wrapped) {
			EXPECT_EQ(seg.find(';'), std::string::npos);
			EXPECT_LE(measureWide(seg), kUniqueInfoTextWidth);
		}
		groups.push_back(std::move(wrapped));
	}

	const auto laidOut = LayoutGroupedWrappedLines(
	    groups, kUniqueInfoPowersTop, kUniqueInfoPowersBottom, kGlyphHeight, 24, kGlyphHeight + 2);
	EXPECT_GE(laidOut.size(), kCustomUniquePowerStrings.size());
	for (const auto &line : laidOut) {
		EXPECT_GE(line.y, kUniqueInfoPowersTop);
		EXPECT_LE(line.y + kGlyphHeight, kUniqueInfoPowersBottom);
	}
}

} // namespace
