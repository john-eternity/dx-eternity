#pragma once

#include <algorithm>
#include <cstdint>

namespace devilution {

// Pre-D14 Heavy precipitation speeds were 488 px/s (Heavy Rain) and 201 px/s (Heavy Snow).
// D14 scales Heavy Rain and Heavy Snow falling speed by 0.80x (-20%) while keeping
// Light speeds, 3-layer depth speed separation, and foreground streak visibility intact.
constexpr float kLightRainBaseFallSpeed = 460.0F;
constexpr float kPreD14HeavyRainFallSpeed = 488.0F;
constexpr float kLightSnowBaseFallSpeed = 145.0F;
constexpr float kPreD14HeavySnowFallSpeed = 201.0F;
constexpr float kD14HeavyPrecipSpeedScale = 0.80F;

constexpr float ComputeWeatherBaseFallSpeed(bool isSnowMode, float heavyBlend, bool zoomed) noexcept
{
	const float clampedHeavy = (heavyBlend < 0.0F) ? 0.0F : ((heavyBlend > 1.0F) ? 1.0F : heavyBlend);
	const float lightSpeed = isSnowMode ? kLightSnowBaseFallSpeed : kLightRainBaseFallSpeed;
	const float heavySpeed = (isSnowMode ? kPreD14HeavySnowFallSpeed : kPreD14HeavyRainFallSpeed) * kD14HeavyPrecipSpeedScale;
	const float zoomKinScale = zoomed ? 0.62F : 1.00F;
	return (lightSpeed + (heavySpeed - lightSpeed) * clampedHeavy) * zoomKinScale;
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
    bool decoupleCamera) noexcept
{
	x += vx * dt;
	y += vy * dt;
	if (!decoupleCamera) {
		x -= static_cast<float>(camDeltaX) * parallaxScale;
		y -= static_cast<float>(camDeltaY) * parallaxScale;
	}
}

} // namespace devilution
