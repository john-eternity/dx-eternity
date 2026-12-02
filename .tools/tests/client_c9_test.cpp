#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <set>

#include "engine/palette.h"
#include "engine/render/weather_kinematics.hpp"
#include "engine/trn.hpp"
#include "levels/gendung.h"
#include "monstdat.h"

namespace {

using namespace devilution;

// ============================================================================
// D14: Camera-Decoupled Screen-Space Rain/Snow & -20% Heavy Precip Speed
// ============================================================================

TEST(ClientC9D14WeatherTest, HeavySnowRetains080xScaleWhileHeavyRainRestored)
{
	EXPECT_FLOAT_EQ(kD14HeavySnowSpeedScale, 0.80F);

	// Light Rain & Light Snow unchanged
	EXPECT_FLOAT_EQ(ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, 0.0F, /*zoomed=*/false), 460.0F);
	EXPECT_FLOAT_EQ(ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, 0.0F, /*zoomed=*/false), 145.0F);

	// Heavy Snow remains scaled by exact 0.80x (-20%); Heavy Rain restored to 488.0F in D14b
	EXPECT_FLOAT_EQ(
	    ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, 1.0F, /*zoomed=*/false),
	    kHeavyRainBaseFallSpeed);
	EXPECT_FLOAT_EQ(
	    ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, 1.0F, /*zoomed=*/false),
	    kPreD14HeavySnowFallSpeed * 0.80F);

	// Zoomed mode preserves exact 0.62x kinematic scale
	EXPECT_NEAR(
	    ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, 1.0F, /*zoomed=*/true),
	    kHeavyRainBaseFallSpeed * 0.62F,
	    1e-4F);
	EXPECT_NEAR(
	    ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, 1.0F, /*zoomed=*/true),
	    kPreD14HeavySnowFallSpeed * 0.80F * 0.62F,
	    1e-4F);
}

TEST(ClientC9D14WeatherTest, ZeroTrackFactorsDecoupleWhileCoupledModeAppliesFullDelta)
{
	float refX = 320.0F;
	float refY = 120.0F;
	StepAirborneWeatherParticle(refX, refY, -95.0F, 390.4F, 0.05F, 24, 16, 1.00F, 0.0F, 0.0F);
	EXPECT_FLOAT_EQ(refX, 320.0F - 95.0F * 0.05F);
	EXPECT_FLOAT_EQ(refY, 120.0F + 390.4F * 0.05F);

	// Coupled mode (AshStorm) applies full 1.00x parallax camera delta on both axes.
	float ashX = 320.0F;
	float ashY = 120.0F;
	StepAirborneWeatherParticle(
	    ashX, ashY, -285.0F, 20.0F, 0.05F, 10, -8, 1.00F, kAirborneAshCamTrackX, kAirborneAshCamTrackY);
	EXPECT_FLOAT_EQ(ashX, 320.0F - 285.0F * 0.05F - 10.0F);
	EXPECT_FLOAT_EQ(ashY, 120.0F + 20.0F * 0.05F + 8.0F);
}

// ============================================================================
// B8: Black Torment Diablo Palette
// ============================================================================

TEST(ClientC9B8TormentDiabloTest, ReturnsNonNullOnlyForDiabloOnTorment)
{
	// Non-Torment difficulties for MT_DIABLO MUST return nullptr (100% vanilla crimson)
	EXPECT_EQ(GetTormentDiabloTRN(MT_DIABLO, DIFF_NORMAL), nullptr);
	EXPECT_EQ(GetTormentDiabloTRN(MT_DIABLO, DIFF_NIGHTMARE), nullptr);
	EXPECT_EQ(GetTormentDiabloTRN(MT_DIABLO, DIFF_HELL), nullptr);

	// Non-Diablo monsters MUST return nullptr even on DIFF_TORMENT
	for (int id = 0; id < NUM_MTYPES; ++id) {
		const auto mid = static_cast<_monster_id>(id);
		if (mid == MT_DIABLO) {
			EXPECT_NE(GetTormentDiabloTRN(mid, DIFF_TORMENT), nullptr);
		} else {
			EXPECT_EQ(GetTormentDiabloTRN(mid, DIFF_TORMENT), nullptr);
		}
	}
}

TEST(ClientC9B8TormentDiabloTest, PreservesPaletteInvariantsAndProducesNonFlatObsidianRamps)
{
	const uint8_t *trn = GetTormentDiabloTRN(MT_DIABLO, DIFF_TORMENT);
	ASSERT_NE(trn, nullptr);

	// 0..127 must remain strictly identity (transparent/black and level tileset colors)
	for (size_t i = 0; i < 128; ++i) {
		EXPECT_EQ(trn[i], static_cast<uint8_t>(i)) << "Corrupted tileset index " << i;
	}
	// 255 -> 0 transparent/outline invariant
	EXPECT_EQ(trn[255], 0U);

	// Primary crimson body ramp (PAL16_RED = 224..239) must map monotonically into
	// dark volcanic obsidian PAL16_GRAY (240..254) with visible multi-step shading (never flat).
	std::set<uint8_t> bodyValues;
	for (size_t step = 0; step < 16; ++step) {
		const uint8_t val = trn[PAL16_RED + step];
		EXPECT_GE(val, static_cast<uint8_t>(PAL16_GRAY + 3));
		EXPECT_LE(val, static_cast<uint8_t>(PAL16_GRAY + 14));
		EXPECT_NE(val, 255U);
		if (step > 0) {
			EXPECT_GE(val, trn[PAL16_RED + step - 1]);
		}
		bodyValues.insert(val);
	}
	EXPECT_GE(bodyValues.size(), 8U) << "Obsidian body ramp collapsed too flat";

	// Secondary crimson ramp (PAL8_RED = 136..143) also maps into dark volcanic obsidian.
	for (size_t step = 0; step < 8; ++step) {
		const uint8_t val = trn[PAL8_RED + step];
		EXPECT_GE(val, static_cast<uint8_t>(PAL16_GRAY + 3));
		EXPECT_LE(val, static_cast<uint8_t>(PAL16_GRAY + 14));
		if (step > 0) {
			EXPECT_GE(val, trn[PAL8_RED + step - 1]);
		}
	}

	// Horns/claws/teeth (PAL16_BEIGE = 160..175) sit in smoked ash-bone (lighter than body highlight)
	EXPECT_LT(trn[PAL16_BEIGE], trn[PAL16_RED]);
	for (size_t step = 0; step < 16; ++step) {
		const uint8_t val = trn[PAL16_BEIGE + step];
		EXPECT_GE(val, static_cast<uint8_t>(PAL16_GRAY));
		EXPECT_LE(val, static_cast<uint8_t>(PAL16_GRAY + 14));
		if (step > 0) {
			EXPECT_GE(val, trn[PAL16_BEIGE + step - 1]);
		}
	}

	// Smoldering ember highlights (PAL8_YELLOW & PAL16_YELLOW) remain in warm ember orange ramp.
	EXPECT_GE(trn[PAL8_YELLOW], static_cast<uint8_t>(PAL8_ORANGE));
	EXPECT_LE(trn[PAL8_YELLOW + 7], static_cast<uint8_t>(PAL8_ORANGE + 7));
	EXPECT_GE(trn[PAL16_YELLOW], static_cast<uint8_t>(PAL16_ORANGE));
	EXPECT_LE(trn[PAL16_YELLOW + 15], static_cast<uint8_t>(PAL16_ORANGE + 15));

	// Guard table invariant still intact
	static_assert(sizeof(MonsterData) == 88, "MonsterData must remain 88 bytes");
}

} // namespace
