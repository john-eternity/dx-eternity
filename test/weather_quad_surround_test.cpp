#ifndef AL_ALEXT_PROTOTYPES
#define AL_ALEXT_PROTOTYPES
#endif

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>

#include "engine/assets.hpp"
#include "engine/sound.h"
#include "options.h"
#include "utils/soundsample.h"

namespace devilution {

StubOptions sgOptions;

namespace {

ALCdevice *gTestDevice = nullptr;
ALCcontext *gTestContext = nullptr;
bool gMockHrtfActive = false;
bool gMockMultichannelSurroundActive = false;

} // namespace

bool IsOpenAlActive()
{
	return gTestContext != nullptr;
}

bool IsOpenAlHrtfActive()
{
	return gTestContext != nullptr && gMockHrtfActive;
}

bool IsOpenAlMultichannelSurroundActive()
{
	return gTestContext != nullptr && gMockMultichannelSurroundActive;
}

uint32_t GetOpenAlEfxSlot()
{
	return 0;
}

uint32_t GetOpenAlOccludedDirectFilter()
{
	return 0;
}

uint32_t GetOpenAlOccludedSendFilter()
{
	return 0;
}

uint32_t GetOpenAlStereoSendFilter()
{
	return 0;
}

bool sound_is_window_focused()
{
	return true;
}

} // namespace devilution

namespace {

using namespace devilution;

int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
	if (!cond) {
		std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
		++gFailures;
	}
}

#define EXPECT_TRUE(cond) Check((cond), #cond, __LINE__)

void WriteLe16(std::vector<std::uint8_t> &out, std::uint16_t v)
{
	out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
	out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
}

void WriteLe32(std::vector<std::uint8_t> &out, std::uint32_t v)
{
	out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
	out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
	out.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
	out.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
}

std::vector<std::uint8_t> BuildPcm16Wav(std::uint16_t channels, std::uint32_t sampleRate, std::uint32_t numFrames)
{
	const std::uint32_t dataBytes = numFrames * channels * 2U;
	const std::uint32_t riffSize = 36U + dataBytes;
	std::vector<std::uint8_t> wav;
	wav.reserve(44U + dataBytes);

	wav.insert(wav.end(), { 'R', 'I', 'F', 'F' });
	WriteLe32(wav, riffSize);
	wav.insert(wav.end(), { 'W', 'A', 'V', 'E' });

	wav.insert(wav.end(), { 'f', 'm', 't', ' ' });
	WriteLe32(wav, 16U);
	WriteLe16(wav, 1U); // PCM
	WriteLe16(wav, channels);
	WriteLe32(wav, sampleRate);
	WriteLe32(wav, sampleRate * channels * 2U);
	WriteLe16(wav, static_cast<std::uint16_t>(channels * 2U));
	WriteLe16(wav, 16U);

	wav.insert(wav.end(), { 'd', 'a', 't', 'a' });
	WriteLe32(wav, dataBytes);

	for (std::uint32_t i = 0; i < numFrames; ++i) {
		const std::int16_t sampleL = static_cast<std::int16_t>((i % 64U < 32U) ? 7000 : -7000);
		const std::int16_t sampleR = static_cast<std::int16_t>((i % 48U < 24U) ? 6000 : -6000);
		WriteLe16(wav, static_cast<std::uint16_t>(sampleL));
		if (channels == 2) {
			WriteLe16(wav, static_cast<std::uint16_t>(sampleR));
		}
	}
	return wav;
}

ArraySharedPtr<std::uint8_t> ToSharedArray(const std::vector<std::uint8_t> &bytes)
{
	auto arr = MakeArraySharedPtr<std::uint8_t>(bytes.size());
	std::memcpy(arr.get(), bytes.data(), bytes.size());
	return arr;
}

ALuint FindSolePoolSource()
{
	for (ALuint id = 1; id < 128; ++id) {
		if (alIsSource(id) == AL_TRUE) {
			return id;
		}
	}
	return 0;
}

bool InitTestOpenAl()
{
	gTestDevice = alcOpenDevice(nullptr);
	if (gTestDevice == nullptr) {
		std::fprintf(stderr, "alcOpenDevice failed\n");
		return false;
	}
	ALCint attrs[] = { ALC_FREQUENCY, 48000, 0 };
	gTestContext = alcCreateContext(gTestDevice, attrs);
	if (gTestContext == nullptr || alcMakeContextCurrent(gTestContext) == ALC_FALSE) {
		std::fprintf(stderr, "alcCreateContext / alcMakeContextCurrent failed\n");
		return false;
	}
	return true;
}

void DeinitTestOpenAl()
{
	DeinitOpenAlVoicePool();
	alcMakeContextCurrent(nullptr);
	if (gTestContext != nullptr) {
		alcDestroyContext(gTestContext);
		gTestContext = nullptr;
	}
	if (gTestDevice != nullptr) {
		alcCloseDevice(gTestDevice);
		gTestDevice = nullptr;
	}
}

void TestQuadUpmixMath()
{
	// 1. Edge cases: null / empty / invalid channels / ultra-short buffers (1, 2, 3 frames)
	std::vector<std::int16_t> quad;
	SynthesizeCircularQuadLoopPcm16(nullptr, 100, 2, 44100, quad);
	EXPECT_TRUE(quad.empty());

	const std::int16_t shortStereo[6] = { 32767, -32768, 16000, -16000, -32768, 32767 };
	SynthesizeCircularQuadLoopPcm16(shortStereo, 0, 2, 44100, quad);
	EXPECT_TRUE(quad.empty());
	SynthesizeCircularQuadLoopPcm16(shortStereo, 2, 3, 44100, quad);
	EXPECT_TRUE(quad.empty());

	for (std::size_t n : { std::size_t(1), std::size_t(2), std::size_t(3) }) {
		SynthesizeCircularQuadLoopPcm16(shortStereo, n, 2, 44100, quad);
		EXPECT_TRUE(quad.size() == n * 4U);
		EXPECT_TRUE(quad[0] == shortStereo[0] && quad[1] == shortStereo[1]);
	}

	// 2. Steady DC stereo input: verify -3.5 dB (~0.6683x) attenuation and seamless loop priming at frame 0
	constexpr std::size_t kDcFrames = 1000;
	std::vector<std::int16_t> dcStereo(kDcFrames * 2U);
	for (std::size_t i = 0; i < kDcFrames; ++i) {
		dcStereo[i * 2U] = 10000;
		dcStereo[i * 2U + 1U] = -10000;
	}
	SynthesizeCircularQuadLoopPcm16(dcStereo.data(), kDcFrames, 2, 44100, quad);
	EXPECT_TRUE(quad.size() == kDcFrames * 4U);
	// FL/FR exact preservation
	EXPECT_TRUE(quad[0] == 10000 && quad[1] == -10000);
	// Rear BL/BR attenuated to ~6683 / ~-6683 right from frame 0 (seamless filter priming)
	EXPECT_TRUE(std::abs(static_cast<int>(quad[2]) - 6683) <= 2);
	EXPECT_TRUE(std::abs(static_cast<int>(quad[3]) + 6683) <= 2);
	EXPECT_TRUE(std::abs(static_cast<int>(quad[(kDcFrames - 1U) * 4U + 2U]) - static_cast<int>(quad[2])) <= 1);
	EXPECT_TRUE(std::abs(static_cast<int>(quad[(kDcFrames - 1U) * 4U + 3U]) - static_cast<int>(quad[3])) <= 1);

	// 3. Exact 37% (BL) and 61% (BR) circular wraparound check using an impulse at frame 100
	constexpr std::size_t kImpFrames = 1000;
	std::vector<std::int16_t> impStereo(kImpFrames * 2U, 0);
	// Place a short pulse at frame 100..103 on both L and R
	for (std::size_t k = 0; k < 4; ++k) {
		impStereo[(100U + k) * 2U] = 20000;
		impStereo[(100U + k) * 2U + 1U] = 20000;
	}
	SynthesizeCircularQuadLoopPcm16(impStereo.data(), kImpFrames, 2, 44100, quad);
	// BL fetches (i + 370) % 1000 => pulse at 100 appears when i = (1000 + 100 - 370) % 1000 = 730
	// BR fetches (i + 610) % 1000 => pulse at 100 appears when i = (1000 + 100 - 610) % 1000 = 490
	std::size_t blPeakIdx = 0;
	std::size_t brPeakIdx = 0;
	int blPeakVal = 0;
	int brPeakVal = 0;
	for (std::size_t i = 0; i < kImpFrames; ++i) {
		const int bl = std::abs(static_cast<int>(quad[i * 4U + 2U]));
		const int br = std::abs(static_cast<int>(quad[i * 4U + 3U]));
		if (bl > blPeakVal) {
			blPeakVal = bl;
			blPeakIdx = i;
		}
		if (br > brPeakVal) {
			brPeakVal = br;
			brPeakIdx = i;
		}
	}
	EXPECT_TRUE(blPeakIdx >= 730U && blPeakIdx <= 734U);
	EXPECT_TRUE(brPeakIdx >= 490U && brPeakIdx <= 494U);
	EXPECT_TRUE(blPeakVal > 5000 && blPeakVal <= 14000);
	EXPECT_TRUE(brPeakVal > 5000 && brPeakVal <= 14000);

	// 4. Low-pass verification: Nyquist alternating +10000/-10000 must be attenuated far below DC 6683
	std::vector<std::int16_t> hfStereo(kDcFrames * 2U);
	for (std::size_t i = 0; i < kDcFrames; ++i) {
		const std::int16_t v = (i % 2U == 0U) ? 10000 : -10000;
		hfStereo[i * 2U] = v;
		hfStereo[i * 2U + 1U] = v;
	}
	SynthesizeCircularQuadLoopPcm16(hfStereo.data(), kDcFrames, 2, 44100, quad);
	int maxRearHf = 0;
	for (std::size_t i = 100; i < kDcFrames; ++i) {
		maxRearHf = std::max(maxRearHf, std::abs(static_cast<int>(quad[i * 4U + 2U])));
	}
	EXPECT_TRUE(maxRearHf < 3000); // Well below DC rear level (~6683)

	// 5. Mono input support + full-scale no-clipping check
	constexpr std::size_t kMonoFrames = 500;
	std::vector<std::int16_t> monoIn(kMonoFrames, -32768);
	SynthesizeCircularQuadLoopPcm16(monoIn.data(), kMonoFrames, 1, 22050, quad);
	EXPECT_TRUE(quad.size() == kMonoFrames * 4U);
	for (std::size_t i = 0; i < kMonoFrames; ++i) {
		EXPECT_TRUE(quad[i * 4U] == -32768);
		EXPECT_TRUE(quad[i * 4U + 1U] == -32768);
		EXPECT_TRUE(std::abs(static_cast<int>(quad[i * 4U + 2U]) + 21900) <= 50);
		EXPECT_TRUE(std::abs(static_cast<int>(quad[i * 4U + 3U]) + 21900) <= 50);
	}
}

void TestStaticWeatherLoopRoutingAndFallback(ALuint poolSource)
{
	const auto stereoWav = BuildPcm16Wav(2, 44100, 16000);
	SoundSample weatherLoop;
	weatherLoop.SetSurroundWeatherLoop(true);
	EXPECT_TRUE(weatherLoop.SetChunk(ToSharedArray(stereoWav), stereoWav.size(), /*isMp3=*/false) == 0);
	EXPECT_TRUE(weatherLoop.IsOpenAlBacked());

	// A. 5.1 / 7.1 surround mode -> 4-ch quad buffer + direct remix + non-spatialized
	gMockMultichannelSurroundActive = true;
	gMockHrtfActive = false;
	EXPECT_TRUE(weatherLoop.PlayWith3D(-300, 0, 0, 0, 0, /*isPositional=*/false, /*applyReverb=*/false, /*isOccluded=*/false, /*loop=*/true));
	EXPECT_TRUE(weatherLoop.IsPlaying());
	ALint quadBufId = 0;
	{
		ALint chans = 0;
		ALint direct = 0;
		ALint spat = 0;
		ALint rel = 0;
		alGetSourcei(poolSource, AL_BUFFER, &quadBufId);
		alGetBufferi(static_cast<ALuint>(quadBufId), AL_CHANNELS, &chans);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		alGetSourcei(poolSource, AL_SOURCE_RELATIVE, &rel);
		EXPECT_TRUE(quadBufId != 0);
		EXPECT_TRUE(chans == 4);
		EXPECT_TRUE(direct == AL_REMIX_UNMATCHED_SOFT);
		EXPECT_TRUE(spat == AL_FALSE);
		EXPECT_TRUE(rel == AL_TRUE);
	}

	// B. Live switch to HRTF headphones -> stays playing on 4-ch quad buffer with AL_DIRECT_CHANNELS_SOFT=AL_FALSE
	gMockMultichannelSurroundActive = false;
	gMockHrtfActive = true;
	RefreshOpenAlWeatherLoopRouting();
	EXPECT_TRUE(weatherLoop.IsPlaying());
	{
		ALint buf = 0;
		ALint chans = 0;
		ALint direct = 0;
		ALint spat = 0;
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		EXPECT_TRUE(buf == quadBufId);
		EXPECT_TRUE(chans == 4);
		EXPECT_TRUE(direct == AL_FALSE);
		EXPECT_TRUE(spat == AL_FALSE);
	}

	// C. Live switch to 2.0 stereo speakers -> swaps to 2-ch stereo direct buffer and stays playing
	gMockMultichannelSurroundActive = false;
	gMockHrtfActive = false;
	RefreshOpenAlWeatherLoopRouting();
	EXPECT_TRUE(weatherLoop.IsPlaying());
	ALint stereoBufId = 0;
	{
		ALint chans = 0;
		ALint direct = 0;
		ALint spat = 0;
		alGetSourcei(poolSource, AL_BUFFER, &stereoBufId);
		alGetBufferi(static_cast<ALuint>(stereoBufId), AL_CHANNELS, &chans);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		EXPECT_TRUE(stereoBufId != 0 && stereoBufId != quadBufId);
		EXPECT_TRUE(chans == 2);
		EXPECT_TRUE(direct == AL_REMIX_UNMATCHED_SOFT);
		EXPECT_TRUE(spat == AL_FALSE);
	}

	// D. Release deletes BOTH stereoId and quadId cleanly
	weatherLoop.Stop();
	weatherLoop.Release();
	EXPECT_TRUE(alIsBuffer(static_cast<ALuint>(quadBufId)) == AL_FALSE);
	EXPECT_TRUE(alIsBuffer(static_cast<ALuint>(stereoBufId)) == AL_FALSE);
}

void TestStreamedWeatherLoopRouting(ALuint poolSource)
{
	// > 256 KB stereo WAV (~320 KB = 80,000 stereo frames) forces OpenAlStream queued path
	const auto bigStereoWav = BuildPcm16Wav(2, 44100, 80000);
	GetTestAssetStore()["test_weather_rain.wav"] = bigStereoWav;

	SoundSample weatherStream;
	weatherStream.SetSurroundWeatherLoop(true);
	EXPECT_TRUE(weatherStream.SetChunkStream("test_weather_rain.wav", /*isMp3=*/false, /*logErrors=*/true) == 0);
	EXPECT_TRUE(weatherStream.IsOpenAlStreaming());

	// 1. 5.1/7.1 surround -> 4-ch queued quad buffers + AL_REMIX_UNMATCHED_SOFT
	gMockMultichannelSurroundActive = true;
	gMockHrtfActive = false;
	EXPECT_TRUE(weatherStream.PlayWith3D(-200, 0, 0, 0, 0, /*isPositional=*/false, /*applyReverb=*/false, /*isOccluded=*/false, /*loop=*/true));
	EXPECT_TRUE(weatherStream.IsPlaying());
	{
		ALint buf = 0;
		ALint chans = 0;
		ALint direct = 0;
		ALint spat = 0;
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		if (buf != 0) {
			alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		}
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		EXPECT_TRUE(chans == 4);
		EXPECT_TRUE(direct == AL_REMIX_UNMATCHED_SOFT);
		EXPECT_TRUE(spat == AL_FALSE);
	}

	// 2. HRTF -> AL_DIRECT_CHANNELS_SOFT=AL_FALSE, still 4-ch quad
	gMockMultichannelSurroundActive = false;
	gMockHrtfActive = true;
	RefreshOpenAlWeatherLoopRouting();
	EXPECT_TRUE(weatherStream.IsPlaying());
	{
		ALint direct = 0;
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		EXPECT_TRUE(direct == AL_FALSE);
	}

	// 3. Seek keeps 4-ch quad active
	EXPECT_TRUE(weatherStream.SeekToMs(500));
	EXPECT_TRUE(weatherStream.IsPlaying());
	{
		ALint buf = 0;
		ALint chans = 0;
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		if (buf != 0) {
			alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		}
		EXPECT_TRUE(chans == 4);
	}

	// 4. Live switch to 2.0 stereo -> re-queues 2-ch stereo direct
	gMockMultichannelSurroundActive = false;
	gMockHrtfActive = false;
	RefreshOpenAlWeatherLoopRouting();
	EXPECT_TRUE(weatherStream.IsPlaying());
	{
		ALint buf = 0;
		ALint chans = 0;
		ALint direct = 0;
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		if (buf != 0) {
			alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		}
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		EXPECT_TRUE(chans == 2);
		EXPECT_TRUE(direct == AL_REMIX_UNMATCHED_SOFT);
	}

	weatherStream.Stop();
	weatherStream.Release();
}

void TestThunderSkyPlacementAndNonWeatherUnaffected(ALuint poolSource)
{
	const auto thunderWav = BuildPcm16Wav(2, 44100, 12000);
	SoundSample thunder;
	EXPECT_TRUE(thunder.SetChunk(ToSharedArray(thunderWav), thunderWav.size(), /*isMp3=*/false) == 0);

	// 1. Thunder on HRTF -> elevated sky position + wide AL_SOURCE_RADIUS + spatialized
	gMockMultichannelSurroundActive = false;
	gMockHrtfActive = true;
	constexpr float kAz = 1.57079632679F; // +90 deg (+X)
	EXPECT_TRUE(thunder.PlayOverheadSky(-80, 0, kAz, 2.2F, 2.6F, 2.4F));
	EXPECT_TRUE(thunder.IsPlaying());
	{
		ALint spat = 0;
		ALint direct = 0;
		ALfloat pos[3] = {};
		ALfloat radius = 0.0F;
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcefv(poolSource, AL_POSITION, pos);
		alGetSourcef(poolSource, AL_SOURCE_RADIUS, &radius);
		EXPECT_TRUE(spat == AL_TRUE);
		EXPECT_TRUE(direct == AL_FALSE);
		EXPECT_TRUE(std::fabs(pos[0] - 2.6F) < 1e-3F);
		EXPECT_TRUE(std::fabs(pos[1] - 2.2F) < 1e-3F);
		EXPECT_TRUE(std::fabs(pos[2]) < 1e-3F);
		EXPECT_TRUE(std::fabs(radius - 2.4F) < 1e-3F);
	}
	thunder.Stop();

	// 2. Thunder on 2.0 stereo -> flat 2D direct stereo, radius reset to 0.0F
	gMockMultichannelSurroundActive = false;
	gMockHrtfActive = false;
	EXPECT_TRUE(thunder.PlayOverheadSky(-80, 0, kAz, 2.2F, 2.6F, 2.4F));
	EXPECT_TRUE(thunder.IsPlaying());
	{
		ALint spat = 0;
		ALint direct = 0;
		ALfloat pos[3] = {};
		ALfloat radius = -1.0F;
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcefv(poolSource, AL_POSITION, pos);
		alGetSourcef(poolSource, AL_SOURCE_RADIUS, &radius);
		EXPECT_TRUE(spat == AL_FALSE);
		EXPECT_TRUE(direct == AL_REMIX_UNMATCHED_SOFT);
		EXPECT_TRUE(pos[0] == 0.0F && pos[1] == 0.0F && pos[2] == 0.0F);
		EXPECT_TRUE(radius == 0.0F);
	}
	thunder.Stop();

	// 3. Non-weather stereo sound (music/UI/etc.) in 5.1 surround: NEVER upmixed to quad, and resets thunder radius
	gMockMultichannelSurroundActive = true;
	gMockHrtfActive = false;
	EXPECT_TRUE(thunder.PlayOverheadSky(-80, 0, 0.0F, 2.2F, 2.6F, 2.4F));
	thunder.Stop();

	const auto normalStereoWav = BuildPcm16Wav(2, 44100, 8000);
	SoundSample normalSfx;
	EXPECT_TRUE(!normalSfx.IsSurroundWeatherLoop());
	EXPECT_TRUE(normalSfx.SetChunk(ToSharedArray(normalStereoWav), normalStereoWav.size(), /*isMp3=*/false) == 0);
	EXPECT_TRUE(normalSfx.Play(1));
	EXPECT_TRUE(normalSfx.IsPlaying());
	{
		ALint buf = 0;
		ALint chans = 0;
		ALint direct = 0;
		ALint spat = 0;
		ALfloat radius = -1.0F;
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		alGetSourcef(poolSource, AL_SOURCE_RADIUS, &radius);
		EXPECT_TRUE(chans == 2);
		EXPECT_TRUE(direct == AL_REMIX_UNMATCHED_SOFT);
		EXPECT_TRUE(spat == AL_FALSE);
		EXPECT_TRUE(radius == 0.0F);
	}
	normalSfx.Stop();
	normalSfx.Release();
	thunder.Release();
}

} // namespace

int main()
{
	TestQuadUpmixMath();

	if (!InitTestOpenAl()) {
		return 1;
	}

	EXPECT_TRUE(InitOpenAlVoicePool(1));
	const ALuint poolSource = FindSolePoolSource();
	EXPECT_TRUE(poolSource != 0);

	if (poolSource != 0) {
		TestStaticWeatherLoopRoutingAndFallback(poolSource);
		TestStreamedWeatherLoopRouting(poolSource);
		TestThunderSkyPlacementAndNonWeatherUnaffected(poolSource);
	}

	DeinitTestOpenAl();

	if (gFailures == 0) {
		std::printf("ALL WEATHER QUAD SURROUND TESTS PASSED\n");
		return 0;
	}
	std::fprintf(stderr, "WEATHER QUAD SURROUND TESTS FAILED (%d failures)\n", gFailures);
	return 1;
}
