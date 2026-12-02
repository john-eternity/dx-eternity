#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace devilution {

// D14 / D14b / D14c / D14d Town precipitation kinematics:
// - Snow keeps D14 -20% heavy speed (Light: 145 px/s, Heavy: 201 * 0.80 = 160.8 px/s).
// - Rain uses Light 460 px/s, Heavy 488 px/s with unmistakable 3-layer depth separation
//   (Layer 0 far 0.72x, Layer 1 mid 1.06x, Layer 2 near 1.75x).
// - D14d gentle sub-1.0x 3-layer parallax (0.38 / 0.60 / 0.82) + smoothed camera deltas
//   with balanced vertical tracking (0.75F -> effective 0.285 / 0.450 / 0.615) so Rain & Snow
//   never strobe horizontally on 20Hz walk steps and Snow never floats upward when walking north
//   or reverses upward on screen when walking south.
//   AshStorm keeps full 1.00F world-anchored camera tracking on both axes.
constexpr float kLightRainBaseFallSpeed = 460.0F;
constexpr float kHeavyRainBaseFallSpeed = 488.0F;
constexpr float kLightSnowBaseFallSpeed = 145.0F;
constexpr float kPreD14HeavySnowFallSpeed = 201.0F;
constexpr float kD14HeavySnowSpeedScale = 0.80F;

constexpr float kAirborneRainSnowCamTrackX = 1.00F;
constexpr float kAirborneRainSnowCamTrackY = 0.75F;
constexpr float kAirborneAshCamTrackX = 1.00F;
constexpr float kAirborneAshCamTrackY = 1.00F;

// Sub-1.0x horizontal/vertical parallax across depth layers (eliminates 1.65x foreground strobe spike).
constexpr float kWeatherParallaxLayer0 = 0.38F;
constexpr float kWeatherParallaxLayer1 = 0.60F;
constexpr float kWeatherParallaxLayer2 = 0.82F;

// Frame-rate-independent exponential low-pass drain for discrete 20Hz/25Hz camera steps.
constexpr float kWeatherCamSmoothTauSec = 0.075F;
constexpr int kWeatherMaxInstantCamJumpPx = 128;
constexpr float kWeatherMaxPendingCamDeltaPx = 96.0F;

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

constexpr float ComputeWeatherLayerParallaxScale(uint8_t layer) noexcept
{
	if (layer == 0U)
		return kWeatherParallaxLayer0;
	if (layer == 1U)
		return kWeatherParallaxLayer1;
	return kWeatherParallaxLayer2;
}

struct WeatherCameraSmoother {
	float pendingX = 0.0F;
	float pendingY = 0.0F;

	void reset() noexcept
	{
		pendingX = 0.0F;
		pendingY = 0.0F;
	}

	void step(int rawDeltaX, int rawDeltaY, float dt, bool discontinuous, float &outDeltaX, float &outDeltaY) noexcept
	{
		if (discontinuous
		    || std::abs(rawDeltaX) > kWeatherMaxInstantCamJumpPx
		    || std::abs(rawDeltaY) > kWeatherMaxInstantCamJumpPx) {
			reset();
			outDeltaX = 0.0F;
			outDeltaY = 0.0F;
			return;
		}

		pendingX = std::clamp(
		    pendingX + static_cast<float>(rawDeltaX),
		    -kWeatherMaxPendingCamDeltaPx,
		    kWeatherMaxPendingCamDeltaPx);
		pendingY = std::clamp(
		    pendingY + static_cast<float>(rawDeltaY),
		    -kWeatherMaxPendingCamDeltaPx,
		    kWeatherMaxPendingCamDeltaPx);

		const float clampedDt = std::clamp(dt, 0.0F, 0.1F);
		const float alpha = (clampedDt > 0.0F)
		    ? (1.0F - std::exp(-clampedDt / kWeatherCamSmoothTauSec))
		    : 0.0F;

		outDeltaX = pendingX * alpha;
		outDeltaY = pendingY * alpha;
		pendingX -= outDeltaX;
		pendingY -= outDeltaY;

		if (std::abs(pendingX) < 1e-3F)
			pendingX = 0.0F;
		if (std::abs(pendingY) < 1e-3F)
			pendingY = 0.0F;
	}
};

inline void StepAirborneWeatherParticle(
    float &x,
    float &y,
    float vx,
    float vy,
    float dt,
    float camDeltaX,
    float camDeltaY,
    float parallaxScale,
    float camTrackX,
    float camTrackY) noexcept
{
	x += vx * dt - camDeltaX * parallaxScale * camTrackX;
	y += vy * dt - camDeltaY * parallaxScale * camTrackY;
}

} // namespace devilution
