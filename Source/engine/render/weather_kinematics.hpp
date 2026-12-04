#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace devilution {

// D14 / D14b / D14c / D14d / D14e Town precipitation kinematics:
// - Snow uses world-anchored / foreground-parallax camera tracking (parallax >= 1.0:
//   Layer 0 ground-level 1.00x, Layer 1 mid 1.10x, Layer 2 near/foreground 1.22x;
//   zero camera smoothing lag; isotropic 1.00x tracking on both X and Y axes so
//   stationary world points shift identically to ground tiles and never follow/drag
//   with the player) with medium 3-layer snowfall speeds (Light 68 px/s, Heavy 84 px/s;
//   layers 0.68 / 0.96 / 1.30), zero mean horizontal wind drift plus per-flake sinusoidal
//   sway (+/-10 px/s), and compact 3x3 4-fold symmetric flakes.
// - Rain uses Light 460 px/s, Heavy 488 px/s with unmistakable 3-layer depth separation
//   (Layer 0 far 0.72x, Layer 1 mid 1.06x, Layer 2 near 1.75x) and velocity-aligned
//   apparent slant so consecutive frames are 100% collinear (zero parallel-line strobe).
// - D14e gentle sub-1.0x 3-layer parallax (0.25 / 0.42 / 0.60) + smoothed camera deltas
//   for Rain with North/South-safe vertical tracking (0.82x North so Layer 0 never drifts upward
//   relative to ground tiles; <= 0.35x South clamped to <= 45% of vy so no layer ever
//   stalls or reverses upward on screen). AshStorm keeps full 1.00F tracking on both axes.
constexpr float kLightRainBaseFallSpeed = 460.0F;
constexpr float kHeavyRainBaseFallSpeed = 488.0F;
constexpr float kLightSnowBaseFallSpeed = 68.0F;
constexpr float kHeavySnowBaseFallSpeed = 84.0F;

constexpr float kAirborneRainSnowCamTrackX = 1.00F;
constexpr float kAirborneRainSnowCamTrackY = 0.82F;
constexpr float kAirborneRainSnowCamTrackNorthY = 0.82F;
constexpr float kAirborneRainSnowCamTrackSouthY = 0.35F;
constexpr float kAirborneRainSnowMaxSouthCamCancelRatio = 0.45F;
constexpr float kSnowCamTrackX = 1.00F;
constexpr float kSnowCamTrackY = 1.00F;
constexpr float kAirborneAshCamTrackX = 1.00F;
constexpr float kAirborneAshCamTrackY = 1.00F;

// Gentle sub-1.0x horizontal parallax for Rain (prevents streak strobe);
// Ash preserves sub/unit parallax; Snow uses strictly >= 1.0x world-anchored / overhead
// foreground parallax (1.00x ground-level up to 1.22x near-camera) so flakes never drag with the player.
constexpr float kWeatherParallaxLayer0 = 0.25F;
constexpr float kWeatherParallaxLayer1 = 0.42F;
constexpr float kWeatherParallaxLayer2 = 0.60F;
constexpr float kAshParallaxLayer0 = 0.85F;
constexpr float kAshParallaxLayer1 = 0.92F;
constexpr float kAshParallaxLayer2 = 1.00F;
constexpr float kSnowParallaxLayer0 = 1.00F;
constexpr float kSnowParallaxLayer1 = 1.10F;
constexpr float kSnowParallaxLayer2 = 1.22F;

// Snow horizontal wind & sway: zero mean wind drift + gentle per-flake sinusoidal sway (+/-10 px/s)
// for symmetric East/West and SE/SW motion with zero horizontal lockstep.
constexpr float kSnowLightMeanWindX = 0.0F;
constexpr float kSnowHeavyMeanWindX = 0.0F;
constexpr float kSnowSwayAmplitudePxPerSec = 10.0F;
constexpr int kSnowWrapMarginX = 32;
constexpr int kSnowWrapMarginY = 32;

// Maximum rain streak apparent slant |dx/dy| < 1 so Wu 1px-per-row AA stays contiguous with zero stretching.
constexpr float kRainMaxApparentSlant = 0.68F;

// Frame-rate-independent exponential low-pass drain for discrete 20Hz/25Hz camera steps (Rain/Ash only).
constexpr float kWeatherCamSmoothTauSec = 0.040F;
constexpr int kWeatherMaxInstantCamJumpPx = 128;
constexpr float kWeatherMaxPendingCamDeltaPx = 96.0F;

// Snowflakes render strictly as compact, 4-fold symmetric flakes (<= 3x3) with zero comet trails.
constexpr uint32_t kSnowMotionTrailSegments = 0U;

struct SnowFlakePixel {
	int8_t dx = 0;
	int8_t dy = 0;
	uint8_t weight = 0;
};

struct SnowFlakeStamp {
	static constexpr std::size_t kMaxPixels = 9;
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
		// Layer 0 (far): crisp 1px dot or delicate symmetric 3x3 cross.
		add(0, 0, 170U);
		if (!zoomed && (shape % 3U) != 0U) {
			add(-1, 0, 96U);
			add(1, 0, 96U);
			add(0, -1, 96U);
			add(0, 1, 96U);
		}
		return stamp;
	}

	if (layer == 1U || zoomed) {
		// Layer 1 (mid) or zoomed: compact symmetric 3x3 cross or soft crystal.
		add(0, 0, 200U);
		add(-1, 0, 136U);
		add(1, 0, 136U);
		add(0, -1, 136U);
		add(0, 1, 136U);
		if (!zoomed && (shape % 3U) == 0U) {
			add(-1, -1, 72U);
			add(1, -1, 72U);
			add(-1, 1, 72U);
			add(1, 1, 72U);
		}
		return stamp;
	}

	// Layer 2 (near): compact 3x3 4-fold symmetric soft crystal (no oversized 5x5 comet glare).
	add(0, 0, 216U);
	add(-1, 0, 164U);
	add(1, 0, 164U);
	add(0, -1, 164U);
	add(0, 1, 164U);
	if ((shape % 3U) != 0U) {
		add(-1, -1, 104U);
		add(1, -1, 104U);
		add(-1, 1, 104U);
		add(1, 1, 104U);
	}
	return stamp;
}

constexpr float ComputeWeatherBaseFallSpeed(bool isSnowMode, float heavyBlend, bool zoomed) noexcept
{
	const float clampedHeavy = (heavyBlend < 0.0F) ? 0.0F : ((heavyBlend > 1.0F) ? 1.0F : heavyBlend);
	const float lightSpeed = isSnowMode ? kLightSnowBaseFallSpeed : kLightRainBaseFallSpeed;
	const float heavySpeed = isSnowMode ? kHeavySnowBaseFallSpeed : kHeavyRainBaseFallSpeed;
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

constexpr float ComputeSnowLayerSpeedScale(uint8_t layer) noexcept
{
	if (layer == 0U)
		return 0.68F;
	if (layer == 1U)
		return 0.96F;
	return 1.30F;
}

constexpr float ComputeWeatherLayerParallaxScale(uint8_t layer, bool isRainMode = true, bool isSnowMode = false) noexcept
{
	if (isSnowMode) {
		if (layer == 0U)
			return kSnowParallaxLayer0;
		if (layer == 1U)
			return kSnowParallaxLayer1;
		return kSnowParallaxLayer2;
	}
	if (!isRainMode) {
		if (layer == 0U)
			return kAshParallaxLayer0;
		if (layer == 1U)
			return kAshParallaxLayer1;
		return kAshParallaxLayer2;
	}
	if (layer == 0U)
		return kWeatherParallaxLayer0;
	if (layer == 1U)
		return kWeatherParallaxLayer1;
	return kWeatherParallaxLayer2;
}

inline float ComputeSnowHorizontalVelocity(
    uint8_t layer,
    std::size_t flakeIndex,
    float simSec,
    float heavyBlend,
    bool zoomed) noexcept
{
	const float clampedHeavy = std::clamp(heavyBlend, 0.0F, 1.0F);
	const float zoomKinScale = zoomed ? 0.62F : 1.00F;
	const float clampedLayer = static_cast<float>(layer > 2U ? 2U : layer);
	const float meanWindX = kSnowLightMeanWindX + (kSnowHeavyMeanWindX - kSnowLightMeanWindX) * clampedHeavy;
	const float swayFreq = (1.65F + 0.30F * clampedLayer) + 0.25F * clampedHeavy;
	const float phase = simSec * swayFreq + static_cast<float>(flakeIndex) * 0.37F;
	const float sway = std::sin(phase) * kSnowSwayAmplitudePxPerSec;
	return (meanWindX + sway) * zoomKinScale;
}

inline void ComputeDirectSnowCameraDelta(
    int rawDeltaX,
    int rawDeltaY,
    bool discontinuous,
    float &outDeltaX,
    float &outDeltaY) noexcept
{
	if (discontinuous
	    || rawDeltaX < -kWeatherMaxInstantCamJumpPx || rawDeltaX > kWeatherMaxInstantCamJumpPx
	    || rawDeltaY < -kWeatherMaxInstantCamJumpPx || rawDeltaY > kWeatherMaxInstantCamJumpPx) {
		outDeltaX = 0.0F;
		outDeltaY = 0.0F;
		return;
	}
	outDeltaX = static_cast<float>(rawDeltaX);
	outDeltaY = static_cast<float>(rawDeltaY);
}

inline float WrapWeatherCoord(float value, float minVal, float maxVal, bool &wrapped) noexcept
{
	if (!std::isfinite(value) || !std::isfinite(minVal) || !std::isfinite(maxVal)) {
		wrapped = false;
		return std::isfinite(minVal) ? minVal : 0.0F;
	}
	const float span = maxVal - minVal;
	if (span <= 0.0F || !std::isfinite(span)) {
		wrapped = false;
		return minVal;
	}
	if (value >= minVal && value < maxVal) {
		wrapped = false;
		return value;
	}
	wrapped = true;
	float offset = std::fmod(value - minVal, span);
	if (offset < 0.0F) {
		offset += span;
	}
	float res = minVal + offset;
	if (res >= maxVal || res < minVal) {
		res = minVal;
	}
	return res;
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
		    || rawDeltaX < -kWeatherMaxInstantCamJumpPx || rawDeltaX > kWeatherMaxInstantCamJumpPx
		    || rawDeltaY < -kWeatherMaxInstantCamJumpPx || rawDeltaY > kWeatherMaxInstantCamJumpPx) {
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

inline float ComputeAirborneVerticalCamShift(
    float vy,
    float dt,
    float camDeltaY,
    float parallaxScale,
    float camTrackY,
    bool isAshMode,
    bool isSnowMode = false) noexcept
{
	if (isAshMode) {
		return -camDeltaY * parallaxScale * camTrackY;
	}
	if (isSnowMode) {
		// World-anchored / overhead foreground parallax (strictly >= 1.0):
		// Layer 0 (1.00x) shifts identically to ground tiles; higher foreground layers
		// (1.10x / 1.22x) shift slightly faster opposite to camera motion, never < 1.0x drag.
		const float effectiveParallax = std::max(1.0F, parallaxScale);
		return -camDeltaY * effectiveParallax * camTrackY;
	}
	if (camDeltaY < 0.0F) {
		return -camDeltaY * kAirborneRainSnowCamTrackNorthY;
	}
	if (camDeltaY > 0.0F) {
		const float rawSub = camDeltaY * kAirborneRainSnowCamTrackSouthY;
		const float maxSub = std::max(0.0F, vy * dt * kAirborneRainSnowMaxSouthCamCancelRatio);
		return -std::min(rawSub, maxSub);
	}
	return 0.0F;
}

inline float ComputeRainApparentSlant(
    float baseSlant,
    float vy,
    float parallaxScale,
    float camVelX,
    float camVelY,
    float camTrackX,
    float camTrackY) noexcept
{
	const float screenVx = vy * baseSlant - camVelX * parallaxScale * camTrackX;
	const float screenVy = vy + ComputeAirborneVerticalCamShift(
	    vy, 1.0F, camVelY, parallaxScale, camTrackY, /*isAshMode=*/false, /*isSnowMode=*/false);
	if (screenVy <= 1.0F) {
		return std::clamp(baseSlant, -kRainMaxApparentSlant, kRainMaxApparentSlant);
	}
	return std::clamp(screenVx / screenVy, -kRainMaxApparentSlant, kRainMaxApparentSlant);
}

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
    float camTrackY,
    bool isAshMode = false,
    bool isSnowMode = false) noexcept
{
	if (isSnowMode) {
		const float effectiveParallax = std::max(1.0F, parallaxScale);
		x += vx * dt - camDeltaX * effectiveParallax * camTrackX;
		y += vy * dt + ComputeAirborneVerticalCamShift(vy, dt, camDeltaY, effectiveParallax, camTrackY, isAshMode, true);
		return;
	}
	x += vx * dt - camDeltaX * parallaxScale * camTrackX;
	y += vy * dt + ComputeAirborneVerticalCamShift(vy, dt, camDeltaY, parallaxScale, camTrackY, isAshMode, false);
}

constexpr float kWeatherAmbienceStopThreshold = 0.02F;

struct ClearWeatherAmbienceMix {
	float dayGain = 0.0F;
	float nightGain = 0.0F;
};

constexpr ClearWeatherAmbienceMix ComputeClearWeatherAmbienceGains(
    bool isClearWeatherKind,
    float weatherVisibility,
    float nightWeight) noexcept
{
	const float precipVis = isClearWeatherKind
	    ? 0.0F
	    : ((weatherVisibility < 0.0F) ? 0.0F : ((weatherVisibility > 1.0F) ? 1.0F : weatherVisibility));
	const float clearWeight = 1.0F - precipVis;
	const float clampedNight = (nightWeight < 0.0F) ? 0.0F : ((nightWeight > 1.0F) ? 1.0F : nightWeight);
	return ClearWeatherAmbienceMix {
		clearWeight * (1.0F - clampedNight),
		clearWeight * clampedNight,
	};
}

inline int WeatherGainToMillibel(float gain) noexcept
{
	if (gain <= 0.015F) {
		return -3600;
	}
	return std::clamp(static_cast<int>(std::lround(2000.0F * std::log10(gain))), -3600, 0);
}

} // namespace devilution
