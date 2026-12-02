#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "engine/render/infobox_layout.hpp"
#include "engine/render/weather_kinematics.hpp"

namespace {

using namespace devilution;

// Realistic Diablo GameFont12 proportional width estimator (spacing = 1) matching
// upper-bound glyph widths for ASCII letters/digits/punctuation so tests catch real overflows.
int EstimateGameFont12Width(std::string_view sv, int spacing = 1)
{
	if (sv.empty())
		return 0;
	int width = 0;
	for (char ch : sv) {
		int glyphW = 7;
		if (ch == ' ') {
			glyphW = 4;
		} else if (ch == 'i' || ch == 'l' || ch == '!' || ch == ':' || ch == ';' || ch == '.' || ch == ',' || ch == '\'' || ch == '|') {
			glyphW = 3;
		} else if (ch == 'I' || ch == 't' || ch == 'r' || ch == '(' || ch == ')' || ch == '-') {
			glyphW = 5;
		} else if (ch == 'W' || ch == 'M' || ch == 'm' || ch == 'w' || ch == '%') {
			glyphW = 9;
		} else if (ch >= 'A' && ch <= 'Z') {
			glyphW = 8;
		}
		width += glyphW + spacing;
	}
	return width - spacing;
}

// ============================================================================
// D14b: Weather Option 1 Tracking & Brisker Rain Speed (Snow Unchanged)
// ============================================================================

TEST(ClientC10D14bWeatherTest, RainSpeedsBriskAndHeavyAtLeastLightWhileSnowUnchanged)
{
	const float lightRain = ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, 0.0F, /*zoomed=*/false);
	const float heavyRain = ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, 1.0F, /*zoomed=*/false);
	EXPECT_FLOAT_EQ(lightRain, 460.0F);
	EXPECT_FLOAT_EQ(heavyRain, 488.0F);
	EXPECT_GE(heavyRain, lightRain);

	// Snow remains 100% unchanged from verified Beta v0.9p
	const float lightSnow = ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, 0.0F, /*zoomed=*/false);
	const float heavySnow = ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, 1.0F, /*zoomed=*/false);
	EXPECT_FLOAT_EQ(lightSnow, 145.0F);
	EXPECT_FLOAT_EQ(heavySnow, 160.8F);
}

TEST(ClientC10D14bWeatherTest, RainLayerSpeedScaleFarLayerBriskAndStrictlyMonotonic)
{
	const float farScale = ComputeRainLayerSpeedScale(0U);
	const float midScale = ComputeRainLayerSpeedScale(1U);
	const float nearScale = ComputeRainLayerSpeedScale(2U);

	EXPECT_FLOAT_EQ(farScale, 0.72F);
	EXPECT_LT(farScale, midScale);
	EXPECT_LT(midScale, nearScale);
}

TEST(ClientC10D14bWeatherTest, Option1CameraTrackingAppliesFullHorizontalAndSubtleVerticalForRainSnow)
{
	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackX, 1.00F);
	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackY, 0.75F);
	EXPECT_FLOAT_EQ(kAirborneAshCamTrackX, 1.00F);
	EXPECT_FLOAT_EQ(kAirborneAshCamTrackY, 1.00F);

	// Positive test: Rain/Snow camera tracking across all 3 sub-1.0x parallax layers
	for (uint8_t layer = 0; layer <= 2; ++layer) {
		const float parallax = ComputeWeatherLayerParallaxScale(layer);
		EXPECT_LT(parallax, 1.00F);
		float x = 320.0F;
		float y = 120.0F;
		const float vx = -85.0F;
		const float vy = 488.0F;
		const float dt = 0.05F;
		const float camDx = 20.0F;
		const float camDy = 15.0F;

		StepAirborneWeatherParticle(
		    x, y, vx, vy, dt, camDx, camDy, parallax, kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);

		EXPECT_NEAR(x, 320.0F + vx * dt - camDx * parallax * kAirborneRainSnowCamTrackX, 1e-4F);
		EXPECT_NEAR(y, 120.0F + vy * dt - camDy * parallax * kAirborneRainSnowCamTrackY, 1e-4F);
	}

	// Negative test: Non-zero camDeltaX MUST shift airborne rain/snow horizontally
	float xStationary = 320.0F;
	float yStationary = 120.0F;
	StepAirborneWeatherParticle(
	    xStationary, yStationary, -80.0F, 460.0F, 0.05F, 0.0F, 0.0F, kWeatherParallaxLayer1,
	    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);

	float xWalkingEast = 320.0F;
	float yWalkingEast = 120.0F;
	StepAirborneWeatherParticle(
	    xWalkingEast, yWalkingEast, -80.0F, 460.0F, 0.05F, 16.0F, 0.0F, kWeatherParallaxLayer1,
	    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);

	EXPECT_NE(xWalkingEast, xStationary);
	EXPECT_NEAR(xWalkingEast - xStationary, -16.0F * kWeatherParallaxLayer1, 1e-4F);
	EXPECT_FLOAT_EQ(yWalkingEast, yStationary);

	// Walking south (camDy = +12) applies gentle sub-1.0x vertical tracking while still falling down.
	float xWalkingSouth = 320.0F;
	float yWalkingSouth = 120.0F;
	StepAirborneWeatherParticle(
	    xWalkingSouth, yWalkingSouth, -80.0F, 460.0F, 0.05F, 0.0F, 12.0F, kWeatherParallaxLayer1,
	    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
	EXPECT_NEAR(yWalkingSouth, yStationary - 12.0F * kWeatherParallaxLayer1 * kAirborneRainSnowCamTrackY, 1e-4F);
	EXPECT_GT(yWalkingSouth, 120.0F);

	// AshStorm keeps full 1.00x X and 1.00x Y tracking.
	float ashX = 320.0F;
	float ashY = 120.0F;
	StepAirborneWeatherParticle(
	    ashX, ashY, -300.0F, 24.0F, 0.05F, 14, -10, 1.00F, kAirborneAshCamTrackX, kAirborneAshCamTrackY);
	EXPECT_NEAR(ashX, 320.0F - 15.0F - 14.0F, 1e-4F);
	EXPECT_NEAR(ashY, 120.0F + 1.2F + 10.0F, 1e-4F);
}

// ============================================================================
// UI-4: Unique Item Frame-Fit Wrapping & Vertical Clamping
// ============================================================================

TEST(ClientC10Ui4InfoBoxLayoutTest, LongCustomUniqueStringsWrapWithinInnerFrameWidth)
{
	const auto measure = [](std::string_view sv) { return EstimateGameFont12Width(sv, 1); };
	// Also test with an intentionally wider 8px/char stress font to verify zero overflow under worst-case glyphs.
	const auto measureWide = [](std::string_view sv) { return static_cast<int>(sv.size()) * 8; };

	const std::array<std::string_view, 7> kWorstCaseCustomStrings = {
		"10% chance: Apocalypse (up to 5 targets)",
		"25-50 unresistable lightning dmg",
		"360 cleave, 10% Stone Curse nova",
		"15% chance: Acid Pool on hit",
		"to hit: +150%, +250% damage",
		"lightning arrows damage 25-50",
		"Random 0 - 600% damage",
	};

	for (std::string_view line : kWorstCaseCustomStrings) {
		const auto wrappedStd = WrapTextToPixelWidth(line, kUniqueInfoTextWidth, measure);
		ASSERT_FALSE(wrappedStd.empty());
		for (const auto &seg : wrappedStd) {
			EXPECT_LE(measure(seg), kUniqueInfoTextWidth) << "Overflowed standard font width: " << seg;
		}

		const auto wrappedWide = WrapTextToPixelWidth(line, kUniqueInfoTextWidth, measureWide);
		ASSERT_FALSE(wrappedWide.empty());
		for (const auto &seg : wrappedWide) {
			EXPECT_LE(measureWide(seg), kUniqueInfoTextWidth) << "Overflowed wide stress font width: " << seg;
		}
	}

	// Verify semantic delimiter split for Worldbreaker & Omen under wide metrics where wrapping triggers.
	const auto omenWrapped = WrapTextToPixelWidth(
	    "10% chance: Apocalypse (up to 5 targets)", kUniqueInfoTextWidth, measureWide);
	ASSERT_EQ(omenWrapped.size(), 2U);
	EXPECT_EQ(omenWrapped[0], "10% chance:");
	EXPECT_EQ(omenWrapped[1], "Apocalypse (up to 5 targets)");

	const auto wbWrapped = WrapTextToPixelWidth(
	    "360 cleave, 10% Stone Curse nova", kUniqueInfoTextWidth, measureWide);
	ASSERT_EQ(wbWrapped.size(), 2U);
	EXPECT_EQ(wbWrapped[0], "360 cleave,");
	EXPECT_EQ(wbWrapped[1], "10% Stone Curse nova");
}

TEST(ClientC10Ui4InfoBoxLayoutTest, UnbreakableOversizedTokenHardWrapsWithZeroOverflow)
{
	const auto measureWide = [](std::string_view sv) { return static_cast<int>(sv.size()) * 8; };
	const std::string unbreakable(64, 'W'); // 512px wide > 249px

	const auto wrapped = WrapTextToPixelWidth(unbreakable, kUniqueInfoTextWidth, measureWide);
	ASSERT_GE(wrapped.size(), 3U);

	std::string reconstructed;
	for (const auto &seg : wrapped) {
		EXPECT_FALSE(seg.empty());
		EXPECT_LE(measureWide(seg), kUniqueInfoTextWidth);
		reconstructed += seg;
	}
	EXPECT_EQ(reconstructed, unbreakable);
}

TEST(ClientC10Ui4InfoBoxLayoutTest, CustomUniquesAndDensePowerListsFitStrictlyInsideFrameBounds)
{
	const auto measureWide = [](std::string_view sv) { return static_cast<int>(sv.size()) * 8; };
	constexpr int kGlyphHeight = 12;

	struct UniqueSample {
		const char *name;
		std::vector<std::string_view> powers;
	};

	// Exact displayed power sets for the 4 new Eternity custom uniques (minus hidden IPL_INVCURS)
	const std::vector<UniqueSample> kCustomUniques = {
		{
		    "Kadi's Fury",
		    {
		        "+20 to all attributes",
		        "+25% armor",
		        "Resist Lightning: +40%",
		        "25-50 unresistable lightning dmg",
		        "fastest walk",
		        "faster hit recovery",
		        "high durability",
		    },
		},
		{
		    "Omen",
		    {
		        "+20 to vitality",
		        "+50 to magic",
		        "Mana: +100",
		        "Resist All: +25%",
		        "10% chance: Apocalypse (up to 5 targets)",
		        "spells are increased 2 levels",
		        "high durability",
		    },
		},
		{
		    "Loxley",
		    {
		        "+30 to dexterity",
		        "chance to hit: +35%",
		        "+150% damage",
		        "fastest attack",
		        "15% chance: Acid Pool on hit",
		        "Resist All: +20%",
		        "high durability",
		    },
		},
		{
		    "Worldbreaker",
		    {
		        "+35 to strength",
		        "+200% damage",
		        "chance to hit: +30%",
		        "360 cleave, 10% Stone Curse nova",
		        "knocks target back",
		        "indestructible",
		        "fast attack",
		    },
		},
	};

	for (const auto &sample : kCustomUniques) {
		std::vector<std::vector<std::string>> groups;
		for (std::string_view power : sample.powers) {
			auto wrapped = WrapTextToPixelWidth(power, kUniqueInfoTextWidth, measureWide);
			ASSERT_FALSE(wrapped.empty());
			for (const auto &seg : wrapped) {
				EXPECT_LE(measureWide(seg), kUniqueInfoTextWidth) << sample.name << " horizontal overflow: " << seg;
			}
			groups.push_back(std::move(wrapped));
		}

		const auto laidOut = LayoutGroupedWrappedLines(
		    groups, kUniqueInfoPowersTop, kUniqueInfoPowersBottom, kGlyphHeight, 24, kGlyphHeight + 2);
		EXPECT_GE(laidOut.size(), sample.powers.size()) << sample.name << " dropped a power line";

		int prevBottom = kUniqueInfoPowersTop - 1;
		for (const auto &line : laidOut) {
			EXPECT_GE(line.y, kUniqueInfoPowersTop) << sample.name << " spilled above divider";
			EXPECT_LE(line.y + kGlyphHeight, kUniqueInfoPowersBottom) << sample.name << " spilled below frame bottom";
			EXPECT_GT(line.y, prevBottom) << sample.name << " overlapping lines";
			prevBottom = line.y + kGlyphHeight - 1;
		}
	}

	// Extreme stress test: 10 dense powers, every power wrapping to 2 lines (20 lines total)
	std::vector<std::vector<std::string>> extremeGroups;
	for (int i = 0; i < 10; ++i) {
		extremeGroups.push_back(WrapTextToPixelWidth(
		    "10% chance: Apocalypse (up to 5 targets)", kUniqueInfoTextWidth, measureWide));
	}
	const auto extremeLaidOut = LayoutGroupedWrappedLines(
	    extremeGroups, kUniqueInfoPowersTop, kUniqueInfoPowersBottom, kGlyphHeight, 24, kGlyphHeight + 2);
	ASSERT_FALSE(extremeLaidOut.empty());
	for (const auto &line : extremeLaidOut) {
		EXPECT_GE(line.y, kUniqueInfoPowersTop);
		EXPECT_LE(line.y + kGlyphHeight, kUniqueInfoPowersBottom);
	}
}

TEST(ClientC10Ui4InfoBoxLayoutTest, HudInfoBoxUniformLayoutClampsVerticallyForSixPlusLines)
{
	constexpr int kHudBoxHeight = 64;
	constexpr int kInnerTop = kHudInfoBoxPadY;
	constexpr int kInnerBottom = kHudBoxHeight - kHudInfoBoxPadY;
	constexpr int kGlyphHeight = 12;

	for (int lineCount : { 1, 2, 3, 4, 5, 6, 8 }) {
		const UniformLinesLayout layout = ComputeUniformLinesLayout(
		    lineCount, kInnerTop, kInnerBottom, kGlyphHeight, 0);
		EXPECT_GT(layout.visibleCount, 0);
		EXPECT_LE(layout.visibleCount, lineCount);
		for (int i = 0; i < layout.visibleCount; ++i) {
			const int y = layout.startY + i * layout.lineStep;
			EXPECT_GE(y, kInnerTop);
			EXPECT_LE(y + kGlyphHeight, kInnerBottom);
		}
	}

	// Verify 6 wrapped lines all fit visibly inside 60px inner height without clipping!
	const UniformLinesLayout sixLines = ComputeUniformLinesLayout(6, kInnerTop, kInnerBottom, kGlyphHeight, 0);
	EXPECT_EQ(sixLines.visibleCount, 6);
}

} // namespace
