#pragma once

#include <algorithm>
#include <cstdint>

namespace devilution {

// D14 / D14b Town precipitation kinematics:
// - Snow keeps D14 -20% heavy speed (Light: 145 px/s, Heavy: 201 * 0.80 = 160.8 px/s).
// - D14b restores Heavy Rain to 488 px/s (>= Light Rain 460 px/s) and raises the
//   slowest far rain layer (layer 0) speed factor to >= 0.82F while preserving
//   3-layer depth separation (layer 0 < layer 1 < layer 2).
// - D14b Option 1 airborne camera tracking for Rain & Snow:
//   full horizontal world-anchored parallax (1.00F) + subtle vertical tracking (0.18F).
//   AshStorm keeps full 1.00F world-anchored camera tracking on both axes.
constexpr float kLightRainBaseFallSpeed = 460.0F;
constexpr float kHeavyRainBaseFallSpeed = 488.0F;
constexpr float kLightSnowBaseFallSpeed = 145.0F;
constexpr float kPreD14HeavySnowFallSpeed = 201.0F;
constexpr float kD14HeavySnowSpeedScale = 0.80F;

constexpr float kAirborneRainSnowCamTrackX = 1.00F;
constexpr float kAirborneRainSnowCamTrackY = 0.18F;
constexpr float kAirborneAshCamTrackX = 1.00F;
constexpr float kAirborneAshCamTrackY = 1.00F;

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
		return 0.84F;
	if (layer == 1U)
		return 1.04F;
	return 1.42F;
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
