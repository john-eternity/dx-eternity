#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace devilution {

// D14 / D14b / D14c Town precipitation kinematics:
// - Snow keeps D14 -20% heavy speed (Light: 145 px/s, Heavy: 201 * 0.80 = 160.8 px/s).
// - Rain uses Light 460 px/s, Heavy 488 px/s with unmistakable 3-layer depth separation
//   (Layer 0 far 0.72x, Layer 1 mid 1.06x, Layer 2 near 1.75x).
// - D14c airborne camera tracking for Rain & Snow:
//   full horizontal world-anchored parallax (1.00F) + ZERO vertical tracking (0.00F).
//   AshStorm keeps full 1.00F world-anchored camera tracking on both axes.
constexpr float kLightRainBaseFallSpeed = 460.0F;
constexpr float kHeavyRainBaseFallSpeed = 488.0F;
constexpr float kLightSnowBaseFallSpeed = 145.0F;
constexpr float kPreD14HeavySnowFallSpeed = 201.0F;
constexpr float kD14HeavySnowSpeedScale = 0.80F;

constexpr float kAirborneRainSnowCamTrackX = 1.00F;
constexpr float kAirborneRainSnowCamTrackY = 0.00F;
constexpr float kAirborneAshCamTrackX = 1.00F;
constexpr float kAirborneAshCamTrackY = 1.00F;

// Snowflakes render strictly as compact, 4-fold symmetric flakes with zero comet trails.
constexpr uint32_t kSnowMotionTrailSegments = 0U;

struct SnowFlakePixel {
	int8_t dx = 0;
	int8_t dy = 0;
	uint8_t weight = 0;
};

struct SnowFlakeStamp {
	static constexpr std::size_t kMaxPixels = 13;
	std::array<SnowFlakePixel, kMaxPixels> pixels {};
	std::size_t count = 0;
};

constexpr SnowFlakeStamp GetSnowFlakeStamp(uint8_t layer, uint8_t shape, bool zoomed) noexcept
{
	SnowFlakeStamp stamp {};
	auto add = [&](int8_t dx, int8_t dy, uint8_t weight) {
		stamp.pixels[stamp.count++] = SnowFlakePixel { dx, dy, weight };
	};

	if (layer == 0U) {
		// Layer 0 (far): crisp 1px dot or compact symmetric 3x3 cross (zero horizontal dash or streak).
		add(0, 0, 175U);
		if (!zoomed && (shape % 3U) != 0U) {
			add(-1, 0, 112U);
			add(1, 0, 112U);
			add(0, -1, 112U);
			add(0, 1, 112U);
		}
		return stamp;
	}

	if (layer == 1U || zoomed) {
		// Layer 1 (mid) or zoomed: compact symmetric 3x3 cross or soft round crystal.
		add(0, 0, 215U);
		add(-1, 0, 158U);
		add(1, 0, 158U);
		add(0, -1, 158U);
		add(0, 1, 158U);
		if (!zoomed && (shape % 3U) == 0U) {
			add(-1, -1, 96U);
			add(1, -1, 96U);
			add(-1, 1, 96U);
			add(1, 1, 96U);
		}
		return stamp;
	}

	// Layer 2 (near): compact 4-fold symmetric soft crystal (zero diagonal comet tails).
	add(0, 0, 228U);
	add(-1, 0, 184U);
	add(1, 0, 184U);
	add(0, -1, 184U);
	add(0, 1, 184U);
	add(-1, -1, 132U);
	add(1, -1, 132U);
	add(-1, 1, 132U);
	add(1, 1, 132U);
	if ((shape % 3U) != 0U) {
		add(-2, 0, 84U);
		add(2, 0, 84U);
		add(0, -2, 84U);
		add(0, 2, 84U);
	}
	return stamp;
}

constexpr float ComputeWeatherBaseFallSpeed(bool isSnowMode, float heavyBlend, bool zoomed) noexcept
{
	const float clampedHeavy = (heavyBlend < 0.0F) ? 0.0F : ((heavyBlend > 1.0F) ? 1.0F : heavyBlend);
	const float lightSpeed = isSnowMode ? kLightSnowBaseFallSpeed : kLightRainBaseFallSpeed;
	const float heavySpeed = isSnowMode
	    ? (kPreD14HeavySnowFallSpeed * kD14HeavySnowSpeedScale)
	    : kHeavyRainBaseFallSpeed;
	const float zoomKinScale = zoomed ? 0.62F : 1.00F;
	return (lightSpeed + (heavySpeed - lightSpeed) * clampedHeavy) * zoomKinScale;
}

constexpr float ComputeRainLayerSpeedScale(uint8_t layer) noexcept
{
	if (layer == 0U)
		return 0.72F;
	if (layer == 1U)
		return 1.06F;
	return 1.75F;
}

inline void StepAirborneWeatherParticle(
    float &x,
    float &y,
    float vx,
    float vy,
    float dt,
    int camDeltaX,
    int camDeltaY,
    float parallaxScale,
    float camTrackX,
    float camTrackY) noexcept
{
	x += vx * dt - static_cast<float>(camDeltaX) * parallaxScale * camTrackX;
	y += vy * dt - static_cast<float>(camDeltaY) * parallaxScale * camTrackY;
}

} // namespace devilution
