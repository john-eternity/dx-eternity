#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

#include "engine/render/weather_kinematics.hpp"

namespace {

int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
	if (!cond) {
		std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
		++gFailures;
	}
}

#define EXPECT_TRUE(cond) Check((cond), #cond, __LINE__)

bool ApproxEq(float a, float b, float eps = 1e-4F)
{
	return std::fabs(a - b) <= eps;
}

// Mirrors scrollrt.cpp DrawFloor / DrawTileContent screen projection and weather.cpp CalcCameraWorldPixel.
struct IsoPoint {
	int x;
	int y;
};

constexpr int kTileW = 64;
constexpr int kTileH = 32;

IsoPoint CalcCameraWorldPixelRef(IsoPoint startTile, IsoPoint offset)
{
	return IsoPoint {
		(startTile.x - startTile.y) * (kTileW / 2) - offset.x,
		(startTile.x + startTile.y) * (kTileH / 2) - offset.y,
	};
}

IsoPoint ProjectStaticGroundTileToScreen(IsoPoint tile, IsoPoint startTile, IsoPoint offset)
{
	const int dx = tile.x - startTile.x;
	const int dy = tile.y - startTile.y;
	return IsoPoint {
		offset.x + (dx - dy) * (kTileW / 2),
		offset.y + (dx + dy) * (kTileH / 2),
	};
}

void TestCameraDeltaMatchesRenderedGroundScroll()
{
	// Verify all 8 directions (South, SW, West, NW, North, NE, East, SE) across sub-tile walking
	// steps AND tile-boundary transitions + CalcFirstTilePosition directional guard shifts.
	struct DirSpec {
		int tileDx;
		int tileDy;
		int movePxX;
		int movePxY;
		int guardTileDx;
		int guardTileDy;
		int guardOffX;
		int guardOffY;
	};
	constexpr DirSpec kDirs[8] = {
		{ 1, 1, 0, 32, 0, 0, 0, 0 },       // South
		{ 0, 1, -32, 16, -1, 1, -64, 0 },  // SouthWest (guard West)
		{ -1, 1, -64, 0, -1, 1, -64, 0 },  // West (guard West)
		{ -1, 0, -32, -16, -1, 0, -32, -16 }, // NorthWest (guard NW)
		{ -1, -1, 0, -32, -1, -1, 0, -32 },   // North (guard North)
		{ 0, -1, 32, -16, -1, -1, 0, -32 },   // NorthEast (guard North)
		{ 1, -1, 64, 0, 0, 0, 0, 0 },      // East
		{ 1, 0, 32, 16, 0, 0, 0, 0 },      // SouthEast
	};

	const IsoPoint staticGroundTile { 45, 52 };
	const IsoPoint baseTileOffset { 12, 8 };

	for (const DirSpec &d : kDirs) {
		IsoPoint viewPos { 40, 50 };
		IsoPoint prevScreen = ProjectStaticGroundTileToScreen(staticGroundTile, viewPos, baseTileOffset);
		IsoPoint prevCam = CalcCameraWorldPixelRef(viewPos, baseTileOffset);

		// Simulate 2 consecutive tiles of walking with 8 sub-tile progress steps each (including stop/start)
		for (int tileStep = 0; tileStep < 2; ++tileStep) {
			for (int step = 0; step < 8; ++step) {
				const int progress = (step * 256) / 8;
				IsoPoint startTile { viewPos.x + d.guardTileDx, viewPos.y + d.guardTileDy };
				IsoPoint offset {
					baseTileOffset.x - (d.movePxX * progress) / 256 + d.guardOffX,
					baseTileOffset.y - (d.movePxY * progress) / 256 + d.guardOffY,
				};

				const IsoPoint curScreen = ProjectStaticGroundTileToScreen(staticGroundTile, startTile, offset);
				const IsoPoint curCam = CalcCameraWorldPixelRef(startTile, offset);

				const int rawCamDeltaX = curCam.x - prevCam.x;
				const int rawCamDeltaY = curCam.y - prevCam.y;
				const int groundDeltaX = curScreen.x - prevScreen.x;
				const int groundDeltaY = curScreen.y - prevScreen.y;

				EXPECT_TRUE(groundDeltaX == -rawCamDeltaX);
				EXPECT_TRUE(groundDeltaY == -rawCamDeltaY);

				// Verify every snow layer applies exact >= 1.0 overhead parallax (-camDelta * parallaxScale)
				// on both X and Y axes across all 8 directions (Layer 0 shifts identically to ground tiles).
				const float testVy = 80.0F;
				const float testDt = 1.0F / 60.0F;
				float snowCamDX = 0.0F;
				float snowCamDY = 0.0F;
				devilution::ComputeDirectSnowCameraDelta(rawCamDeltaX, rawCamDeltaY, false, snowCamDX, snowCamDY);

				for (uint8_t layer = 0; layer < 3U; ++layer) {
					const float parallax = devilution::ComputeWeatherLayerParallaxScale(layer, /*isRainMode=*/false, /*isSnowMode=*/true);
					float fx = static_cast<float>(prevScreen.x);
					float fy = static_cast<float>(prevScreen.y);
					devilution::StepAirborneWeatherParticle(
					    fx, fy, 0.0F, testVy, testDt, snowCamDX, snowCamDY, parallax,
					    devilution::kSnowCamTrackX, devilution::kSnowCamTrackY,
					    /*isAshMode=*/false, /*isSnowMode=*/true);

					const float expectedX = static_cast<float>(prevScreen.x) - snowCamDX * parallax;
					const float expectedY = static_cast<float>(prevScreen.y) + testVy * testDt - snowCamDY * parallax;
					EXPECT_TRUE(ApproxEq(fx, expectedX));
					EXPECT_TRUE(ApproxEq(fy, expectedY));

					if (layer == 0U) {
						// Layer 0 (1.00x) shifts identically to ground tiles on both axes (zero player drag).
						EXPECT_TRUE(ApproxEq(fx - static_cast<float>(prevScreen.x), static_cast<float>(groundDeltaX)));
						EXPECT_TRUE(ApproxEq((fy - testVy * testDt) - static_cast<float>(prevScreen.y), static_cast<float>(groundDeltaY)));
					}
				}

				prevScreen = curScreen;
				prevCam = curCam;
			}
			viewPos.x += d.tileDx;
			viewPos.y += d.tileDy;
		}
	}
}

void TestOverheadParallaxAndStandingStillFallSpeed()
{
	// World-anchored / overhead foreground snow parallax constants (strictly >= 1.0 on all 3 layers)
	EXPECT_TRUE(ApproxEq(devilution::kSnowCamTrackX, 1.00F));
	EXPECT_TRUE(ApproxEq(devilution::kSnowCamTrackY, 1.00F));
	EXPECT_TRUE(ApproxEq(devilution::kSnowParallaxLayer0, 1.00F));
	EXPECT_TRUE(ApproxEq(devilution::kSnowParallaxLayer1, 1.10F));
	EXPECT_TRUE(ApproxEq(devilution::kSnowParallaxLayer2, 1.22F));
	EXPECT_TRUE(ApproxEq(devilution::kLightSnowBaseFallSpeed, 68.0F));
	EXPECT_TRUE(ApproxEq(devilution::kHeavySnowBaseFallSpeed, 84.0F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeSnowLayerSpeedScale(0U), 0.68F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeSnowLayerSpeedScale(1U), 0.96F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeSnowLayerSpeedScale(2U), 1.30F));

	constexpr float kExpectedParallax[3] = { 1.00F, 1.10F, 1.22F };
	float prevParallax = 0.0F;
	for (uint8_t layer = 0; layer < 3U; ++layer) {
		const float p = devilution::ComputeWeatherLayerParallaxScale(layer, /*isRainMode=*/false, /*isSnowMode=*/true);
		EXPECT_TRUE(ApproxEq(p, kExpectedParallax[layer]));
		EXPECT_TRUE(p >= 1.00F);
		EXPECT_TRUE(p > prevParallax);
		prevParallax = p;
	}

	// Defensive >= 1.0 clamp inside StepAirborneWeatherParticle & ComputeAirborneVerticalCamShift
	// guarantees snow can never receive sub-1.0 "follow the player" drag even if passed a small parallax.
	{
		float x = 100.0F;
		float y = 200.0F;
		devilution::StepAirborneWeatherParticle(
		    x, y, 0.0F, 68.0F, 0.05F, 12.0F, -8.0F, /*parallaxScale=*/0.25F,
		    devilution::kSnowCamTrackX, devilution::kSnowCamTrackY, /*isAshMode=*/false, /*isSnowMode=*/true);
		EXPECT_TRUE(ApproxEq(x, 100.0F - 12.0F));
		EXPECT_TRUE(ApproxEq(y, 200.0F + 68.0F * 0.05F + 8.0F));
		EXPECT_TRUE(ApproxEq(
		    devilution::ComputeAirborneVerticalCamShift(68.0F, 0.05F, 10.0F, 0.20F, devilution::kSnowCamTrackY, false, true),
		    -10.0F));
	}

	// Standing still: 3-layer speeds with +0..4% jitter stay in natural medium snowfall range [46, 113] px/s
	constexpr float kMaxLayerJitter[3] = { 0.04F, 0.04F, 0.04F };
	for (int blendStep = 0; blendStep <= 10; ++blendStep) {
		const float heavyBlend = static_cast<float>(blendStep) * 0.1F;
		const float baseVy = devilution::ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, heavyBlend, /*zoomed=*/false);
		float prevLayerMinVy = 0.0F;
		for (uint8_t layer = 0; layer < 3U; ++layer) {
			const float minScale = devilution::ComputeSnowLayerSpeedScale(layer);
			const float maxScale = minScale + kMaxLayerJitter[layer];
			const float minVy = baseVy * minScale;
			const float maxVy = baseVy * maxScale;

			EXPECT_TRUE(minVy >= 46.0F && minVy <= 113.0F);
			EXPECT_TRUE(maxVy >= 46.0F && maxVy <= 113.0F);
			EXPECT_TRUE(minVy > prevLayerMinVy);
			prevLayerMinVy = minVy;

			// Verify standing still StepAirborneWeatherParticle produces exact vy * dt
			float x = 100.0F;
			float y = 100.0F;
			const float dt = 0.05F;
			const float parallax = devilution::ComputeWeatherLayerParallaxScale(layer, false, true);
			devilution::StepAirborneWeatherParticle(
			    x, y, 0.0F, minVy, dt, 0.0F, 0.0F, parallax,
			    devilution::kSnowCamTrackX, devilution::kSnowCamTrackY, false, true);
			const float measuredVy = (y - 100.0F) / dt;
			EXPECT_TRUE(ApproxEq(measuredVy, minVy, 1e-3F));
		}
	}
}

void TestIsotropicOverheadTrackingAllEightDirections()
{
	constexpr float kMoveDirs[8][2] = {
		{ 0.0F, 160.0F },    // South
		{ -160.0F, 80.0F },  // SW
		{ -320.0F, 0.0F },   // West
		{ -160.0F, -80.0F }, // NW
		{ 0.0F, -160.0F },   // North
		{ 160.0F, -80.0F },  // NE
		{ 320.0F, 0.0F },    // East
		{ 160.0F, 80.0F },   // SE
	};
	const float dt = 0.05F;

	for (int blendStep = 0; blendStep <= 4; ++blendStep) {
		const float heavyBlend = static_cast<float>(blendStep) * 0.25F;
		const float baseVy = devilution::ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, heavyBlend, /*zoomed=*/false);
		for (uint8_t layer = 0; layer < 3U; ++layer) {
			const float parallax = devilution::ComputeWeatherLayerParallaxScale(layer, false, true);
			const float vy = baseVy * devilution::ComputeSnowLayerSpeedScale(layer);

			for (const auto &dir : kMoveDirs) {
				const float camDx = dir[0] * dt;
				const float camDy = dir[1] * dt;
				float x = 200.0F;
				float y = 200.0F;
				devilution::StepAirborneWeatherParticle(
				    x, y, 0.0F, vy, dt, camDx, camDy, parallax,
				    devilution::kSnowCamTrackX, devilution::kSnowCamTrackY, false, true);

				const float screenVx = (x - 200.0F) / dt;
				const float screenVy = (y - 200.0F) / dt;
				EXPECT_TRUE(ApproxEq(screenVx, -dir[0] * parallax, 1e-3F));
				EXPECT_TRUE(ApproxEq(screenVy, vy - dir[1] * parallax, 1e-3F));

				// Confirm zero "follow the player" drag: camera-induced displacement magnitude is >= |camDelta|
				// and strictly opposite to camera movement on both axes.
				const float camInducedX = (x - 200.0F);
				const float camInducedY = (y - 200.0F) - vy * dt;
				EXPECT_TRUE(ApproxEq(camInducedX, -camDx * parallax, 1e-3F));
				EXPECT_TRUE(ApproxEq(camInducedY, -camDy * parallax, 1e-3F));
				EXPECT_TRUE(std::fabs(camInducedX) >= std::fabs(camDx) - 1e-4F);
				EXPECT_TRUE(std::fabs(camInducedY) >= std::fabs(camDy) - 1e-4F);
			}
		}
	}
}

void TestWindSwayAndWalkRunSWSESymmetry()
{
	// Verify zero mean wind drift and sway amplitude in [10, 15] px/s
	EXPECT_TRUE(ApproxEq(devilution::kSnowLightMeanWindX, 0.0F));
	EXPECT_TRUE(ApproxEq(devilution::kSnowHeavyMeanWindX, 0.0F));
	EXPECT_TRUE(devilution::kSnowSwayAmplitudePxPerSec >= 10.0F && devilution::kSnowSwayAmplitudePxPerSec <= 15.0F);

	constexpr float kMaxLayerJitter[3] = { 0.04F, 0.04F, 0.04F };
	const float dt = 0.05F;

	struct MovePair {
		float leftCamX;
		float leftCamY;
		float rightCamX;
		float rightCamY;
	};
	constexpr MovePair kPairs[4] = {
		{ -80.0F, 0.0F, 80.0F, 0.0F },     // Walk West vs Walk East
		{ -160.0F, 0.0F, 160.0F, 0.0F },   // Run West vs Run East
		{ -80.0F, 40.0F, 80.0F, 40.0F },   // Walk SW vs Walk SE
		{ -160.0F, 80.0F, 160.0F, 80.0F }, // Run SW vs Run SE
	};

	for (const MovePair &pair : kPairs) {
		for (int blendStep = 0; blendStep <= 2; ++blendStep) {
			const float heavyBlend = static_cast<float>(blendStep) * 0.5F;
			const float baseVy = devilution::ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, heavyBlend, /*zoomed=*/false);
			for (uint8_t layer = 0; layer < 3U; ++layer) {
				const float parallax = devilution::ComputeWeatherLayerParallaxScale(layer, false, true);
				const float scales[2] = {
					devilution::ComputeSnowLayerSpeedScale(layer),
					devilution::ComputeSnowLayerSpeedScale(layer) + kMaxLayerJitter[layer],
				};
				for (float sc : scales) {
					const float vy = baseVy * sc;
					double sumSpeedLeft = 0.0;
					double sumSpeedRight = 0.0;
					double sumVx = 0.0;
					constexpr int kSamples = 720;

					for (int s = 0; s < kSamples; ++s) {
						const float simSec = static_cast<float>(s) * 0.05F;
						const float vx = devilution::ComputeSnowHorizontalVelocity(layer, 7U, simSec, heavyBlend, /*zoomed=*/false);
						sumVx += static_cast<double>(vx);

						float xL = 300.0F;
						float yL = 200.0F;
						devilution::StepAirborneWeatherParticle(
						    xL, yL, vx, vy, dt, pair.leftCamX * dt, pair.leftCamY * dt, parallax,
						    devilution::kSnowCamTrackX, devilution::kSnowCamTrackY, false, true);
						const float svxL = (xL - 300.0F) / dt;
						const float svyL = (yL - 200.0F) / dt;
						const float speedL = std::hypot(svxL, svyL);

						float xR = 300.0F;
						float yR = 200.0F;
						devilution::StepAirborneWeatherParticle(
						    xR, yR, vx, vy, dt, pair.rightCamX * dt, pair.rightCamY * dt, parallax,
						    devilution::kSnowCamTrackX, devilution::kSnowCamTrackY, false, true);
						const float svxR = (xR - 300.0F) / dt;
						const float svyR = (yR - 200.0F) / dt;
						const float speedR = std::hypot(svxR, svyR);

						EXPECT_TRUE(ApproxEq(svyL, svyR, 1e-3F));
						sumSpeedLeft += static_cast<double>(speedL);
						sumSpeedRight += static_cast<double>(speedR);
					}

					const float meanVx = static_cast<float>(sumVx / static_cast<double>(kSamples));
					const float meanLeft = static_cast<float>(sumSpeedLeft / static_cast<double>(kSamples));
					const float meanRight = static_cast<float>(sumSpeedRight / static_cast<double>(kSamples));

					EXPECT_TRUE(std::fabs(meanVx) <= 2.0F);
					// Symmetric West/East and SW/SE within sway amplitude
					EXPECT_TRUE(std::fabs(meanLeft - meanRight) <= devilution::kSnowSwayAmplitudePxPerSec);
				}
			}
		}
	}
}

void TestZeroCameraSmootherLagAndSafetyGuards()
{
	// Instantaneous start from rest: frame 0 receives 100% of raw delta immediately (zero lag).
	float dx = -1.0F;
	float dy = -1.0F;
	devilution::ComputeDirectSnowCameraDelta(16, -8, /*discontinuous=*/false, dx, dy);
	EXPECT_TRUE(ApproxEq(dx, 16.0F));
	EXPECT_TRUE(ApproxEq(dy, -8.0F));

	// Sustained motion across multiple frames
	for (int f = 0; f < 10; ++f) {
		devilution::ComputeDirectSnowCameraDelta(-16, 8, /*discontinuous=*/false, dx, dy);
		EXPECT_TRUE(ApproxEq(dx, -16.0F));
		EXPECT_TRUE(ApproxEq(dy, 8.0F));
	}

	// Instantaneous stop: the very next frame with raw delta (0, 0) produces EXACTLY (0, 0) — zero rubber-banding!
	devilution::ComputeDirectSnowCameraDelta(0, 0, /*discontinuous=*/false, dx, dy);
	EXPECT_TRUE(ApproxEq(dx, 0.0F));
	EXPECT_TRUE(ApproxEq(dy, 0.0F));

	// Verify a flake stepped on that stop frame moves ONLY by (vx*dt, vy*dt) with 0 camera bleed
	float fx = 250.0F;
	float fy = 150.0F;
	const float dt = 1.0F / 60.0F;
	devilution::StepAirborneWeatherParticle(fx, fy, 5.0F, 32.0F, dt, dx, dy, devilution::kSnowParallaxLayer2,
	    devilution::kSnowCamTrackX, devilution::kSnowCamTrackY, false, true);
	EXPECT_TRUE(ApproxEq(fx, 250.0F + 5.0F * dt));
	EXPECT_TRUE(ApproxEq(fy, 150.0F + 32.0F * dt));

	// Discontinuity / teleport jump (> kWeatherMaxInstantCamJumpPx) is safely zeroed
	devilution::ComputeDirectSnowCameraDelta(200, 0, /*discontinuous=*/false, dx, dy);
	EXPECT_TRUE(ApproxEq(dx, 0.0F));
	EXPECT_TRUE(ApproxEq(dy, 0.0F));

	devilution::ComputeDirectSnowCameraDelta(-200, 0, /*discontinuous=*/false, dx, dy);
	EXPECT_TRUE(ApproxEq(dx, 0.0F));
	EXPECT_TRUE(ApproxEq(dy, 0.0F));

	devilution::ComputeDirectSnowCameraDelta(16, 8, /*discontinuous=*/true, dx, dy);
	EXPECT_TRUE(ApproxEq(dx, 0.0F));
	EXPECT_TRUE(ApproxEq(dy, 0.0F));

	// INT_MIN / INT_MAX safety guards (zero signed std::abs(INT_MIN) UB)
	const int kIntMin = std::numeric_limits<int>::min();
	const int kIntMax = std::numeric_limits<int>::max();
	devilution::ComputeDirectSnowCameraDelta(kIntMin, 0, /*discontinuous=*/false, dx, dy);
	EXPECT_TRUE(ApproxEq(dx, 0.0F) && ApproxEq(dy, 0.0F));
	devilution::ComputeDirectSnowCameraDelta(0, kIntMin, /*discontinuous=*/false, dx, dy);
	EXPECT_TRUE(ApproxEq(dx, 0.0F) && ApproxEq(dy, 0.0F));
	devilution::ComputeDirectSnowCameraDelta(kIntMax, kIntMin, /*discontinuous=*/false, dx, dy);
	EXPECT_TRUE(ApproxEq(dx, 0.0F) && ApproxEq(dy, 0.0F));

	devilution::WeatherCameraSmoother smoother;
	smoother.step(16, -8, 0.016F, false, dx, dy);
	smoother.step(kIntMin, kIntMin, 0.016F, false, dx, dy);
	EXPECT_TRUE(ApproxEq(dx, 0.0F) && ApproxEq(dy, 0.0F));
	EXPECT_TRUE(ApproxEq(smoother.pendingX, 0.0F) && ApproxEq(smoother.pendingY, 0.0F));

	// WrapWeatherCoord non-finite (NaN / +/-Inf) & degenerate span safety guards
	const float kNaN = std::numeric_limits<float>::quiet_NaN();
	const float kInf = std::numeric_limits<float>::infinity();
	const float kMaxF = std::numeric_limits<float>::max();
	bool wrapped = true;
	const float rNan = devilution::WrapWeatherCoord(kNaN, -32.0F, 672.0F, wrapped);
	EXPECT_TRUE(!wrapped && ApproxEq(rNan, -32.0F));

	wrapped = true;
	const float rPosInf = devilution::WrapWeatherCoord(kInf, -32.0F, 672.0F, wrapped);
	EXPECT_TRUE(!wrapped && ApproxEq(rPosInf, -32.0F));

	wrapped = true;
	const float rNegInf = devilution::WrapWeatherCoord(-kInf, -32.0F, 672.0F, wrapped);
	EXPECT_TRUE(!wrapped && ApproxEq(rNegInf, -32.0F));

	wrapped = true;
	const float rNanMin = devilution::WrapWeatherCoord(10.0F, kNaN, 672.0F, wrapped);
	EXPECT_TRUE(!wrapped && ApproxEq(rNanMin, 0.0F));

	wrapped = true;
	const float rBadSpan = devilution::WrapWeatherCoord(10.0F, 100.0F, 100.0F, wrapped);
	EXPECT_TRUE(!wrapped && ApproxEq(rBadSpan, 100.0F));

	wrapped = true;
	const float rOverflowSpan = devilution::WrapWeatherCoord(0.0F, -kMaxF, kMaxF, wrapped);
	EXPECT_TRUE(!wrapped && std::isfinite(rOverflowSpan));
}

void TestSeamlessViewportWrapNoEmptyBands()
{
	constexpr int kViewW = 640;
	constexpr int kViewH = 352;
	const float minX = static_cast<float>(-devilution::kSnowWrapMarginX);
	const float maxX = static_cast<float>(kViewW + devilution::kSnowWrapMarginX);
	const float minY = static_cast<float>(-devilution::kSnowWrapMarginY);
	const float maxY = static_cast<float>(kViewH + devilution::kSnowWrapMarginY);

	struct Flake {
		float x;
		float y;
		float vy;
		uint8_t layer;
	};
	constexpr int kGridX = 24;
	constexpr int kGridY = 16;
	std::vector<Flake> flakes;
	flakes.reserve(kGridX * kGridY);
	for (int gy = 0; gy < kGridY; ++gy) {
		for (int gx = 0; gx < kGridX; ++gx) {
			const uint8_t layer = static_cast<uint8_t>((gx + gy) % 3);
			flakes.push_back(Flake {
			    minX + ((static_cast<float>(gx) + 0.5F) / static_cast<float>(kGridX)) * (maxX - minX),
			    minY + ((static_cast<float>(gy) + 0.5F) / static_cast<float>(kGridY)) * (maxY - minY),
			    68.0F * devilution::ComputeSnowLayerSpeedScale(layer),
			    layer,
			});
		}
	}

	// Run in all 8 directions (Run-in-Town speeds) for 60 frames each and confirm all 4 edge bands stay populated
	constexpr float kRunDirs[8][2] = {
		{ 0.0F, 160.0F },    // South
		{ -160.0F, 80.0F },  // SW
		{ -320.0F, 0.0F },   // West
		{ -160.0F, -80.0F }, // NW
		{ 0.0F, -160.0F },   // North
		{ 160.0F, -80.0F },  // NE
		{ 320.0F, 0.0F },    // East
		{ 160.0F, 80.0F },   // SE
	};

	const float dt = 1.0F / 20.0F;
	uint32_t rng = 0x12345678U;
	auto nextRand = [&](int bound) -> int {
		rng = rng * 1664525U + 1013904223U;
		return static_cast<int>((rng >> 8) % static_cast<uint32_t>(bound));
	};

	for (const auto &dir : kRunDirs) {
		for (int frame = 0; frame < 60; ++frame) {
			int topBand = 0;
			int bottomBand = 0;
			int leftBand = 0;
			int rightBand = 0;
			for (size_t i = 0; i < flakes.size(); ++i) {
				Flake &f = flakes[i];
				const float vx = devilution::ComputeSnowHorizontalVelocity(f.layer, i, static_cast<float>(frame) * dt, 0.5F, false);
				const float parallax = devilution::ComputeWeatherLayerParallaxScale(f.layer, /*isRainMode=*/false, /*isSnowMode=*/true);
				devilution::StepAirborneWeatherParticle(
				    f.x, f.y, vx, f.vy, dt, dir[0] * dt, dir[1] * dt, parallax,
				    devilution::kSnowCamTrackX, devilution::kSnowCamTrackY, false, true);
				bool wx = false;
				bool wy = false;
				f.x = devilution::WrapWeatherCoord(f.x, minX, maxX, wx);
				f.y = devilution::WrapWeatherCoord(f.y, minY, maxY, wy);
				if (wx && !wy) {
					f.y = minY + static_cast<float>(nextRand(kViewH + devilution::kSnowWrapMarginY * 2));
				} else if (wy && !wx) {
					f.x = minX + static_cast<float>(nextRand(kViewW + devilution::kSnowWrapMarginX * 2));
				}

				EXPECT_TRUE(f.x >= minX && f.x < maxX);
				EXPECT_TRUE(f.y >= minY && f.y < maxY);

				if (f.x >= 0.0F && f.x < static_cast<float>(kViewW) && f.y >= 0.0F && f.y < static_cast<float>(kViewH)) {
					if (f.y < 64.0F)
						++topBand;
					if (f.y >= static_cast<float>(kViewH - 64))
						++bottomBand;
					if (f.x < 96.0F)
						++leftBand;
					if (f.x >= static_cast<float>(kViewW - 96))
						++rightBand;
				}
			}
			EXPECT_TRUE(topBand > 0);
			EXPECT_TRUE(bottomBand > 0);
			EXPECT_TRUE(leftBand > 0);
			EXPECT_TRUE(rightBand > 0);
		}
	}
}

void TestRainAndAshUntouched()
{
	EXPECT_TRUE(ApproxEq(devilution::ComputeWeatherBaseFallSpeed(false, 0.0F, false), 460.0F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeWeatherBaseFallSpeed(false, 1.0F, false), 488.0F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeRainLayerSpeedScale(0U), 0.72F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeRainLayerSpeedScale(1U), 1.06F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeRainLayerSpeedScale(2U), 1.75F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeWeatherLayerParallaxScale(0U, true, false), 0.25F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeWeatherLayerParallaxScale(1U, true, false), 0.42F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeWeatherLayerParallaxScale(2U, true, false), 0.60F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeWeatherLayerParallaxScale(0U, false, false), 0.85F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeWeatherLayerParallaxScale(1U, false, false), 0.92F));
	EXPECT_TRUE(ApproxEq(devilution::ComputeWeatherLayerParallaxScale(2U, false, false), 1.00F));
}

void TestClearWeatherAmbienceDayNightAndTransitions()
{
	// Full Clear Day: day track at 1.0, night track silenced (<= stop threshold)
	{
		const auto mix = devilution::ComputeClearWeatherAmbienceGains(/*isClearWeatherKind=*/true, 0.0F, 0.0F);
		EXPECT_TRUE(ApproxEq(mix.dayGain, 1.0F));
		EXPECT_TRUE(ApproxEq(mix.nightGain, 0.0F));
		EXPECT_TRUE(mix.dayGain > devilution::kWeatherAmbienceStopThreshold);
		EXPECT_TRUE(mix.nightGain <= devilution::kWeatherAmbienceStopThreshold);
		EXPECT_TRUE(devilution::WeatherGainToMillibel(mix.dayGain) == 0);
	}

	// Full Clear Night: night track at 1.0, day track silenced
	{
		const auto mix = devilution::ComputeClearWeatherAmbienceGains(/*isClearWeatherKind=*/true, 0.0F, 1.0F);
		EXPECT_TRUE(ApproxEq(mix.dayGain, 0.0F));
		EXPECT_TRUE(ApproxEq(mix.nightGain, 1.0F));
		EXPECT_TRUE(mix.dayGain <= devilution::kWeatherAmbienceStopThreshold);
		EXPECT_TRUE(mix.nightGain > devilution::kWeatherAmbienceStopThreshold);
		EXPECT_TRUE(devilution::WeatherGainToMillibel(mix.nightGain) == 0);
	}

	// Smooth Dusk/Dawn crossfade: monotonic dayGain down, nightGain up, sum == 1.0
	{
		float prevDay = 2.0F;
		float prevNight = -1.0F;
		for (int step = 0; step <= 20; ++step) {
			const float nightWeight = static_cast<float>(step) / 20.0F;
			const auto mix = devilution::ComputeClearWeatherAmbienceGains(/*isClearWeatherKind=*/true, 0.0F, nightWeight);
			EXPECT_TRUE(mix.dayGain <= prevDay + 1e-5F);
			EXPECT_TRUE(mix.nightGain >= prevNight - 1e-5F);
			EXPECT_TRUE(ApproxEq(mix.dayGain + mix.nightGain, 1.0F));
			prevDay = mix.dayGain;
			prevNight = mix.nightGain;
		}
	}

	// Full Rain/Snow/Ash (visibility == 1.0): both Clear ambience tracks silenced
	{
		const auto dayStorm = devilution::ComputeClearWeatherAmbienceGains(/*isClearWeatherKind=*/false, 1.0F, 0.0F);
		const auto nightStorm = devilution::ComputeClearWeatherAmbienceGains(/*isClearWeatherKind=*/false, 1.0F, 1.0F);
		EXPECT_TRUE(dayStorm.dayGain <= devilution::kWeatherAmbienceStopThreshold);
		EXPECT_TRUE(dayStorm.nightGain <= devilution::kWeatherAmbienceStopThreshold);
		EXPECT_TRUE(nightStorm.dayGain <= devilution::kWeatherAmbienceStopThreshold);
		EXPECT_TRUE(nightStorm.nightGain <= devilution::kWeatherAmbienceStopThreshold);
	}

	// Mid-transition Clear <-> Rain/Snow (visibility == 0.4, dusk nightWeight == 0.25)
	{
		const auto mix = devilution::ComputeClearWeatherAmbienceGains(/*isClearWeatherKind=*/false, 0.4F, 0.25F);
		EXPECT_TRUE(ApproxEq(mix.dayGain, 0.6F * 0.75F));
		EXPECT_TRUE(ApproxEq(mix.nightGain, 0.6F * 0.25F));
		EXPECT_TRUE(devilution::WeatherGainToMillibel(mix.dayGain) < 0);
		EXPECT_TRUE(devilution::WeatherGainToMillibel(mix.nightGain) < devilution::WeatherGainToMillibel(mix.dayGain));
		EXPECT_TRUE(devilution::WeatherGainToMillibel(0.01F) == -3600);
	}

	// Out-of-range inputs are safely clamped
	{
		const auto clamped = devilution::ComputeClearWeatherAmbienceGains(/*isClearWeatherKind=*/false, -0.5F, 1.5F);
		EXPECT_TRUE(ApproxEq(clamped.dayGain, 0.0F));
		EXPECT_TRUE(ApproxEq(clamped.nightGain, 1.0F));
	}
}

} // namespace

int main()
{
	TestCameraDeltaMatchesRenderedGroundScroll();
	TestOverheadParallaxAndStandingStillFallSpeed();
	TestIsotropicOverheadTrackingAllEightDirections();
	TestWindSwayAndWalkRunSWSESymmetry();
	TestZeroCameraSmootherLagAndSafetyGuards();
	TestSeamlessViewportWrapNoEmptyBands();
	TestRainAndAshUntouched();
	TestClearWeatherAmbienceDayNightAndTransitions();

	if (gFailures != 0) {
		std::fprintf(stderr, "snow_world_space_test FAILED (%d failures)\n", gFailures);
		return 1;
	}
	std::printf("snow_world_space_test PASSED (all invariants verified)\n");
	return 0;
}
