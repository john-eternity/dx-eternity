#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <SDL.h>
#include <SDL_log.h>
#include <fuzzer/FuzzedDataProvider.h>

#include "diablo.h"
#include "engine/palette.h"
#include "engine/render/animated_gif.hpp"
#include "engine/render/day_night.h"
#include "engine/render/weather.h"
#include "engine/render/weather_kinematics.hpp"
#include "engine/surface.hpp"
#include "levels/gendung.h"
#include "multi.h"
#include "net/realm_client.h"
#include "options.h"
#include "player.h"
#include "utils/class_color_spans.hpp"
#include "utils/eternity_icon_data.hpp"
#include "utils/paths.h"

namespace devilution {
namespace {

bool gInitialized = false;
SDL_Color gTestPalette[256] {};
SDL_Surface *gCompositeSurface = nullptr;

void EnsureInitialized()
{
	if (gInitialized)
		return;
	gInitialized = true;
	HeadlessMode = true;
	SDL_LogSetAllPriority(SDL_LOG_PRIORITY_CRITICAL);
	sgOptions.Graphics.hardwareCursor.SetValue(false);
	sgOptions.Graphics.weatherEffects.SetValue(true);
	sgOptions.Graphics.dayNightCycle.SetValue(true);
	paths::SetPrefPath("/tmp/dx-eternity-fuzz-pref/");
	const char *envAssets = std::getenv("DX_FUZZ_ASSETS_DIR");
	if (envAssets != nullptr && envAssets[0] != '\0') {
		paths::SetAssetsPath(envAssets);
	}
#ifdef DX_FUZZ_ASSETS_DIR
	else {
		paths::SetAssetsPath(DX_FUZZ_ASSETS_DIR);
	}
#endif

	for (int i = 0; i < 256; ++i) {
		gTestPalette[i] = SDL_Color {
			static_cast<uint8_t>(i),
			static_cast<uint8_t>((i * 3) & 0xFF),
			static_cast<uint8_t>((255 - i) & 0xFF),
			255,
		};
	}
	std::memcpy(orig_palette.data(), gTestPalette, sizeof(gTestPalette));
	std::memcpy(logical_palette.data(), gTestPalette, sizeof(gTestPalette));
	std::memcpy(system_palette.data(), gTestPalette, sizeof(gTestPalette));

	gCompositeSurface = SDL_CreateRGBSurfaceWithFormat(0, 64, 64, 32, SDL_PIXELFORMAT_RGBA32);

	Players.resize(MAX_PLRS);
	for (size_t i = 0; i < Players.size(); ++i) {
		Players[i] = {};
		Players[i].plrlevel = 0;
		Players[i].position.tile = { 75, 68 };
		Players[i].position.future = { 75, 68 };
		Players[i].plractive = (i == 0);
	}
	MyPlayerId = 0;
	MyPlayer = &Players[0];
	currlevel = 0;
	leveltype = DTYPE_TOWN;
	setlevel = false;
	gbIsMultiplayer = false;
	gbIsClosedRealm = false;
}

void FuzzAnimatedGifAndIcons(FuzzedDataProvider &fdp)
{
	const uint32_t tickStart = fdp.ConsumeIntegral<uint32_t>();
	const uint32_t tickDelta = fdp.ConsumeIntegralInRange<uint32_t>(0, 10000);
	const int maxTargetHeight = fdp.ConsumeIntegralInRange<int>(0, 64);
	const uint8_t transparentColor = fdp.ConsumeIntegral<uint8_t>();
	const uint16_t fadeLevel = fdp.ConsumeIntegralInRange<uint16_t>(0, 256);
	const bool doClxQuantize = fdp.ConsumeBool();
	const std::vector<uint8_t> raw = fdp.ConsumeRemainingBytes<uint8_t>();

	if (raw.empty())
		return;

	AnimatedGifAsset gif;
	if (!gif.LoadFromMemory(raw.data(), raw.size()))
		return;

	if (!gif.IsLoaded())
		return;

	gif.ResetPlayback(tickStart);
	(void)gif.Update(tickStart + tickDelta);
	(void)gif.TimeUntilNextFrameMs(tickStart + tickDelta);
	(void)gif.FrameDelayMs(0);
	(void)gif.GetFramePixels(0);
	(void)gif.VisibleMinY();
	(void)gif.VisibleMaxY();

	if (gif.Width() <= 64 && gif.Height() <= 64 && gif.FrameCount() <= 8) {
		if (SDL_Surface *frameSurf = gif.CreateSdlSurfaceForFrame(0)) {
			SDL_FreeSurface(frameSurf);
		}
		if (gCompositeSurface != nullptr) {
			(void)gif.CompositeCurrentFrameToSurface(gCompositeSurface, 0, 64, 64, fadeLevel);
		}
		if (doClxQuantize) {
			auto clx = gif.BuildClxSpriteList(gTestPalette, maxTargetHeight, transparentColor);
			(void)clx;
		}
	}
}

void FuzzEmbeddedIconAndRgbaSurface(FuzzedDataProvider &fdp)
{
	// Exercise embedded Eternity window icon slice sampling and software RGBA surface compositing.
	const int offsetPx = fdp.ConsumeIntegralInRange<int>(0, (kEternityWindowIconWidth * kEternityWindowIconHeight) - 1);
	const uint8_t r = kEternityWindowIconRgba[static_cast<size_t>(offsetPx) * 4U + 0U];
	const uint8_t g = kEternityWindowIconRgba[static_cast<size_t>(offsetPx) * 4U + 1U];
	const uint8_t b = kEternityWindowIconRgba[static_cast<size_t>(offsetPx) * 4U + 2U];
	const uint8_t a = kEternityWindowIconRgba[static_cast<size_t>(offsetPx) * 4U + 3U];
	volatile uint32_t sink = static_cast<uint32_t>(r) ^ (static_cast<uint32_t>(g) << 8)
	    ^ (static_cast<uint32_t>(b) << 16) ^ (static_cast<uint32_t>(a) << 24);
	(void)sink;

	// Build a tiny valid GIF89a header + fuzzed LZW/body to reach deep AnimatedGifAsset decode paths quickly.
	const uint8_t w = fdp.ConsumeIntegralInRange<uint8_t>(1, 16);
	const uint8_t h = fdp.ConsumeIntegralInRange<uint8_t>(1, 16);
	const std::vector<uint8_t> body = fdp.ConsumeRemainingBytes<uint8_t>();
	std::vector<uint8_t> synth;
	synth.reserve(13 + body.size());
	const uint8_t hdr[13] = {
		'G', 'I', 'F', '8', '9', 'a',
		w, 0, h, 0,
		0x80, 0x00, 0x00
	};
	synth.insert(synth.end(), hdr, hdr + sizeof(hdr));
	synth.insert(synth.end(), body.begin(), body.end());

	AnimatedGifAsset gif;
	if (gif.LoadFromMemory(synth.data(), synth.size()) && gif.IsLoaded()) {
		if (gCompositeSurface != nullptr && gif.Width() <= 32 && gif.Height() <= 32 && gif.FrameCount() <= 4) {
			(void)gif.CompositeCurrentFrameToSurface(gCompositeSurface, 0, 64, 64, 256);
		}
	}
}

void FuzzWeatherKinematics(FuzzedDataProvider &fdp)
{
	const uint8_t layer = fdp.ConsumeIntegral<uint8_t>();
	const uint8_t shape = fdp.ConsumeIntegral<uint8_t>();
	const bool zoomed = fdp.ConsumeBool();
	const bool isSnow = fdp.ConsumeBool();
	const bool isRain = fdp.ConsumeBool();
	const bool isAsh = fdp.ConsumeBool();
	const bool discontinuous = fdp.ConsumeBool();

	const auto stamp = GetSnowFlakeStamp(layer, shape, zoomed);
	(void)stamp.count;

	const float heavyBlend = fdp.ConsumeFloatingPointInRange<float>(-2.0F, 3.0F);
	const float baseVy = ComputeWeatherBaseFallSpeed(isSnow, heavyBlend, zoomed);
	const float rainScale = ComputeRainLayerSpeedScale(layer);
	const float snowScale = ComputeSnowLayerSpeedScale(layer);
	const float parallax = ComputeWeatherLayerParallaxScale(layer, isRain, isSnow);
	const float simSec = fdp.ConsumeFloatingPointInRange<float>(-1000.0F, 1000.0F);
	const size_t flakeIdx = fdp.ConsumeIntegralInRange<size_t>(0, 2048);
	const float vx = ComputeSnowHorizontalVelocity(layer, flakeIdx, simSec, heavyBlend, zoomed);

	const int rawDx = fdp.ConsumeIntegralInRange<int>(-500, 500);
	const int rawDy = fdp.ConsumeIntegralInRange<int>(-500, 500);
	float snowCamDx = 0.0F;
	float snowCamDy = 0.0F;
	ComputeDirectSnowCameraDelta(rawDx, rawDy, discontinuous, snowCamDx, snowCamDy);

	WeatherCameraSmoother smoother;
	const float dt = fdp.ConsumeFloatingPointInRange<float>(-0.2F, 0.5F);
	float smDx = 0.0F;
	float smDy = 0.0F;
	smoother.step(rawDx, rawDy, dt, discontinuous, smDx, smDy);
	smoother.step(fdp.ConsumeIntegralInRange<int>(-200, 200), fdp.ConsumeIntegralInRange<int>(-200, 200), dt, false, smDx, smDy);

	const float vy = baseVy * (isSnow ? snowScale : rainScale);
	const float baseSlant = fdp.ConsumeFloatingPointInRange<float>(-2.0F, 2.0F);
	const float camVelX = fdp.ConsumeFloatingPointInRange<float>(-500.0F, 500.0F);
	const float camVelY = fdp.ConsumeFloatingPointInRange<float>(-500.0F, 500.0F);
	(void)ComputeRainApparentSlant(baseSlant, vy, parallax, camVelX, camVelY, 1.0F, 1.0F);

	float px = fdp.ConsumeFloatingPointInRange<float>(-500.0F, 1500.0F);
	float py = fdp.ConsumeFloatingPointInRange<float>(-500.0F, 1500.0F);
	StepAirborneWeatherParticle(px, py, vx, vy, dt, smDx, smDy, parallax, 1.0F, 1.0F, isAsh, isSnow);

	bool wrapped = false;
	const float minV = fdp.ConsumeFloatingPointInRange<float>(-100.0F, 100.0F);
	const float maxV = fdp.ConsumeFloatingPointInRange<float>(-100.0F, 800.0F);
	(void)WrapWeatherCoord(px, minV, maxV, wrapped);
	(void)WrapWeatherCoord(py, minV, maxV, wrapped);

	const float vis = fdp.ConsumeFloatingPointInRange<float>(-1.0F, 2.0F);
	const float nightW = fdp.ConsumeFloatingPointInRange<float>(-1.0F, 2.0F);
	const auto mix = ComputeClearWeatherAmbienceGains(!isRain && !isSnow && !isAsh, vis, nightW);
	(void)WeatherGainToMillibel(mix.dayGain);
	(void)WeatherGainToMillibel(mix.nightGain);
}

void FuzzWeatherAndDayNightState(FuzzedDataProvider &fdp)
{
	const bool weatherOn = fdp.ConsumeBool();
	const bool dayNightOn = fdp.ConsumeBool();
	const bool firstFlag = fdp.ConsumeBool();
	const uint8_t dtypeRaw = fdp.ConsumeIntegralInRange<uint8_t>(0, 6);
	const auto dtype = static_cast<dungeon_type>(dtypeRaw);
	const Point startTile {
		fdp.ConsumeIntegralInRange<int>(0, MAXDUNX - 1),
		fdp.ConsumeIntegralInRange<int>(0, MAXDUNY - 1),
	};
	const Displacement offset {
		fdp.ConsumeIntegralInRange<int>(-64, 64),
		fdp.ConsumeIntegralInRange<int>(-64, 64),
	};
	const Point tilePos {
		fdp.ConsumeIntegralInRange<int>(0, MAXDUNX - 1),
		fdp.ConsumeIntegralInRange<int>(0, MAXDUNY - 1),
	};
	const Point targetBufPos {
		fdp.ConsumeIntegralInRange<int>(-32, 160),
		fdp.ConsumeIntegralInRange<int>(-32, 128),
	};

	sgOptions.Graphics.weatherEffects.SetValue(weatherOn);
	sgOptions.Graphics.dayNightCycle.SetValue(dayNightOn);
	leveltype = dtype;
	currlevel = (dtype == DTYPE_TOWN) ? 0 : 1;
	setlevel = false;

	OnWeatherNewGame();
	OnDayNightNewGame();
	OnWeatherLevelLoad(firstFlag, dtype);
	OnDayNightLevelEnter(firstFlag, dtype);
	OnWeatherGameTick();
	(void)GetClosedRealmWeatherSessionKey();

	TownWeatherKind kind = TownWeatherKind::Clear;
	float visibility = 0.0F;
	float heavyBlend = 0.0F;
	uint8_t lightning = 0;
	GetWeatherOvercastState(kind, visibility, heavyBlend, lightning);

	(void)GetTownTileLight(tilePos);
	(void)GetTownAmbientShade();
	(void)GetTownNightWeight();

	OwnedSurface surface(128, 96);
	UpdateWeatherState(surface, startTile, offset);
	DrawWeatherGroundTile(surface, tilePos, targetBufPos);
	DrawWeatherBackground(surface, startTile, offset);
	DrawWeatherAir(surface, startTile, offset);
	ResetWeatherState();
}

void FuzzClassColorSpans(FuzzedDataProvider &fdp)
{
	const std::string text = fdp.ConsumeRemainingBytesAsString();
	(void)HasClassColorSpan(text);
	const auto spans = SplitClassColorSpans(text);
	(void)spans.size();
}

} // namespace
} // namespace devilution

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	using namespace devilution;
	EnsureInitialized();
	if (size == 0)
		return 0;

	FuzzedDataProvider fdp(data, size);
	const uint8_t mode = fdp.ConsumeIntegralInRange<uint8_t>(0, 4);
	switch (mode) {
	case 0:
		FuzzAnimatedGifAndIcons(fdp);
		break;
	case 1:
		FuzzEmbeddedIconAndRgbaSurface(fdp);
		break;
	case 2:
		FuzzWeatherKinematics(fdp);
		break;
	case 3:
		FuzzWeatherAndDayNightState(fdp);
		break;
	case 4:
		FuzzClassColorSpans(fdp);
		break;
	}
	return 0;
}
