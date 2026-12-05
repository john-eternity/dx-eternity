#ifndef AL_ALEXT_PROTOTYPES
#define AL_ALEXT_PROTOTYPES
#endif

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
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

} // namespace

bool IsOpenAlActive()
{
	return gTestContext != nullptr;
}

bool IsOpenAlHrtfActive()
{
	return gTestContext != nullptr;
}

bool IsOpenAlMultichannelSurroundActive()
{
	return false;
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
		const std::int16_t sample = static_cast<std::int16_t>((i % 64U < 32U) ? 8000 : -8000);
		for (std::uint16_t c = 0; c < channels; ++c) {
			WriteLe16(wav, static_cast<std::uint16_t>(sample));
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
	ALCint attrs[8] {};
	std::size_t idx = 0;
	attrs[idx++] = ALC_FREQUENCY;
	attrs[idx++] = 48000;
	if (alcIsExtensionPresent(gTestDevice, "ALC_SOFT_HRTF") == ALC_TRUE) {
		attrs[idx++] = ALC_HRTF_SOFT;
		attrs[idx++] = ALC_TRUE;
	}
	attrs[idx] = 0;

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

void TestMonoAndStereoStaticUploads()
{
	ResetOpenAlDiagnostics();

	// 1. Mono static SFX uploads monoId (1x) + companion L=R stereoId (2x) => 3x monoBytes
	constexpr std::uint32_t kMonoFrames = 22050; // 1.0 s at 22050 Hz
	const std::uint64_t monoBytes = static_cast<std::uint64_t>(kMonoFrames) * sizeof(std::int16_t);
	const auto monoWav = BuildPcm16Wav(1, 22050, kMonoFrames);

	SoundSample monoSample;
	EXPECT_TRUE(monoSample.SetChunk(ToSharedArray(monoWav), monoWav.size(), /*isMp3=*/false) == 0);
	EXPECT_TRUE(monoSample.IsOpenAlBacked());

	const OpenAlDiagnostics monoDiag = GetOpenAlDiagnostics();
	EXPECT_TRUE(monoDiag.alMonoBuffersCreated == 1);
	EXPECT_TRUE(monoDiag.alStereoBuffersCreated == 1);
	EXPECT_TRUE(monoDiag.alBufferBytesUploaded == monoBytes * 3ULL);

	// 2. Stereo static asset uploads ONLY 1x stereo buffer (no unused mono downmix)
	ResetOpenAlDiagnostics();
	constexpr std::uint32_t kStereoFrames = 8000;
	const std::uint64_t stereoBytes = static_cast<std::uint64_t>(kStereoFrames) * 2ULL * sizeof(std::int16_t);
	const auto stereoWav = BuildPcm16Wav(2, 44100, kStereoFrames);

	SoundSample stereoSample;
	EXPECT_TRUE(stereoSample.SetChunk(ToSharedArray(stereoWav), stereoWav.size(), /*isMp3=*/false) == 0);
	EXPECT_TRUE(stereoSample.IsOpenAlBacked());

	const OpenAlDiagnostics stereoDiag = GetOpenAlDiagnostics();
	EXPECT_TRUE(stereoDiag.alMonoBuffersCreated == 0);
	EXPECT_TRUE(stereoDiag.alStereoBuffersCreated == 1);
	EXPECT_TRUE(stereoDiag.alBufferBytesUploaded == stereoBytes);

	monoSample.Release();
	stereoSample.Release();
}

void TestMono2DBypassAnd3DSpatialRouting(ALuint poolSource)
{
	const auto monoWav = BuildPcm16Wav(1, 22050, 22050);
	SoundSample sample;
	EXPECT_TRUE(sample.SetChunk(ToSharedArray(monoWav), monoWav.size(), /*isMp3=*/false) == 0);

	// 2D menu / UI playback via Play(1) -> must bind 2-channel stereoId with AL_REMIX_UNMATCHED_SOFT
	EXPECT_TRUE(sample.Play(1));
	EXPECT_TRUE(sample.IsPlaying());
	{
		ALint buf = 0;
		ALint chans = 0;
		ALint direct = 0;
		ALint spat = 0;
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		EXPECT_TRUE(buf != 0);
		EXPECT_TRUE(chans == 2);
		EXPECT_TRUE(direct == AL_REMIX_UNMATCHED_SOFT);
		EXPECT_TRUE(spat == AL_FALSE);
	}

	// 3D positional playback -> must bind 1-channel monoId with AL_DIRECT_CHANNELS_SOFT=AL_FALSE, SPATIALIZE=AL_TRUE
	EXPECT_TRUE(sample.PlayWith3D(0, 0, 0, 3, 0, /*isPositional=*/true, /*applyReverb=*/false, /*isOccluded=*/false));
	EXPECT_TRUE(sample.IsPlaying());
	{
		ALint buf = 0;
		ALint chans = 0;
		ALint direct = 0;
		ALint spat = 0;
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		EXPECT_TRUE(buf != 0);
		EXPECT_TRUE(chans == 1);
		EXPECT_TRUE(direct == AL_FALSE);
		EXPECT_TRUE(spat == AL_TRUE);
	}

	sample.Stop();
	sample.Release();
}

void TestSetStereoPositionCrossingZeroPreservesPlayback(ALuint poolSource)
{
	// 2-second mono sample so playback stays AL_PLAYING well across test sleeps
	const auto monoWav = BuildPcm16Wav(1, 22050, 44100);
	SoundSample sample;
	EXPECT_TRUE(sample.SetChunk(ToSharedArray(monoWav), monoWav.size(), /*isMp3=*/false) == 0);

	// Capture both buffer IDs (2D stereoId and 3D monoId) so we can verify both are freed on Release().
	EXPECT_TRUE(sample.Play(1));
	ALint stereoBufId = 0;
	alGetSourcei(poolSource, AL_BUFFER, &stereoBufId);
	EXPECT_TRUE(stereoBufId != 0 && alIsBuffer(static_cast<ALuint>(stereoBufId)) == AL_TRUE);

	// Start in 3D positional mode (monoId attached)
	EXPECT_TRUE(sample.PlayWith3D(0, 0, 1200, 4, 0, /*isPositional=*/true, /*applyReverb=*/false, /*isOccluded=*/false));
	EXPECT_TRUE(sample.IsPlaying());
	ALint monoBufId = 0;
	alGetSourcei(poolSource, AL_BUFFER, &monoBufId);
	EXPECT_TRUE(monoBufId != 0 && monoBufId != stereoBufId && alIsBuffer(static_cast<ALuint>(monoBufId)) == AL_TRUE);

	// Let playback advance slightly
	std::this_thread::sleep_for(std::chrono::milliseconds(60));
	ALint offsetBefore = 0;
	alGetSourcei(poolSource, AL_SAMPLE_OFFSET, &offsetBefore);

	// 1. Live spatial voice crossing logPan == 0 MUST stay on monoId (zero stop/swap/restart, zero tonal jump)
	sample.SetStereoPosition(0);
	EXPECT_TRUE(sample.IsPlaying());
	{
		ALint state = AL_STOPPED;
		ALint buf = 0;
		ALint chans = 0;
		ALint direct = 0;
		ALint spat = 0;
		ALint offsetAfter = 0;
		ALfloat pos[3] = {};
		alGetSourcei(poolSource, AL_SOURCE_STATE, &state);
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		alGetSourcei(poolSource, AL_SAMPLE_OFFSET, &offsetAfter);
		alGetSourcefv(poolSource, AL_POSITION, pos);
		EXPECT_TRUE(state == AL_PLAYING);
		EXPECT_TRUE(buf == monoBufId);
		EXPECT_TRUE(chans == 1);
		EXPECT_TRUE(direct == AL_FALSE);
		EXPECT_TRUE(spat == AL_TRUE);
		EXPECT_TRUE(offsetAfter >= offsetBefore);
		EXPECT_TRUE(pos[0] == 0.0F && pos[1] == 0.0F && pos[2] == -1.5F);
	}

	// Panning away from 0 again keeps playing smoothly on monoId
	std::this_thread::sleep_for(std::chrono::milliseconds(40));
	ALint offsetBefore2 = 0;
	alGetSourcei(poolSource, AL_SAMPLE_OFFSET, &offsetBefore2);

	sample.SetStereoPosition(-1500);
	EXPECT_TRUE(sample.IsPlaying());
	{
		ALint state = AL_STOPPED;
		ALint buf = 0;
		ALint offsetAfter2 = 0;
		alGetSourcei(poolSource, AL_SOURCE_STATE, &state);
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		alGetSourcei(poolSource, AL_SAMPLE_OFFSET, &offsetAfter2);
		EXPECT_TRUE(state == AL_PLAYING);
		EXPECT_TRUE(buf == monoBufId);
		EXPECT_TRUE(offsetAfter2 >= offsetBefore2);
	}

	// 2. Paused 2D voice swapped to spatial via SetStereoPosition(nonZero) MUST stay AL_PAUSED at same offset
	EXPECT_TRUE(sample.Play(1));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	alSourcePause(poolSource);
	ALint pausedStateBefore = AL_STOPPED;
	ALint pausedOffsetBefore = 0;
	alGetSourcei(poolSource, AL_SOURCE_STATE, &pausedStateBefore);
	alGetSourcei(poolSource, AL_SAMPLE_OFFSET, &pausedOffsetBefore);
	EXPECT_TRUE(pausedStateBefore == AL_PAUSED);

	sample.SetStereoPosition(1500);
	{
		ALint state = AL_STOPPED;
		ALint buf = 0;
		ALint direct = 0;
		ALint spat = 0;
		ALint pausedOffsetAfter = 0;
		alGetSourcei(poolSource, AL_SOURCE_STATE, &state);
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		alGetSourcei(poolSource, AL_SAMPLE_OFFSET, &pausedOffsetAfter);
		EXPECT_TRUE(state == AL_PAUSED);
		EXPECT_TRUE(buf == monoBufId);
		EXPECT_TRUE(direct == AL_FALSE);
		EXPECT_TRUE(spat == AL_TRUE);
		EXPECT_TRUE(pausedOffsetAfter == pausedOffsetBefore);
	}

	// 3. Freeing the sound MUST release BOTH monoId and companion stereoId
	sample.Stop();
	sample.Release();
	EXPECT_TRUE(alIsBuffer(static_cast<ALuint>(monoBufId)) == AL_FALSE);
	EXPECT_TRUE(alIsBuffer(static_cast<ALuint>(stereoBufId)) == AL_FALSE);
}

void TestMonoAndStereoStreamsBypassHrtf(ALuint poolSource)
{
	// > 256 KB mono WAV (e.g., town speech stream) -> 160,000 frames (~320 KB)
	const auto monoStreamWav = BuildPcm16Wav(1, 22050, 160000);
	GetTestAssetStore()["test_mono_speech.wav"] = monoStreamWav;

	SoundSample monoStream;
	EXPECT_TRUE(monoStream.SetChunkStream("test_mono_speech.wav", /*isMp3=*/false, /*logErrors=*/true) == 0);
	EXPECT_TRUE(monoStream.IsOpenAlStreaming());
	EXPECT_TRUE(monoStream.Play(1));
	EXPECT_TRUE(monoStream.IsPlaying());
	{
		ALint direct = 0;
		ALint spat = 0;
		ALint queued = 0;
		ALint buf = 0;
		ALint chans = 0;
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		alGetSourcei(poolSource, AL_BUFFERS_QUEUED, &queued);
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		if (buf != 0) {
			alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		}
		EXPECT_TRUE(direct == AL_REMIX_UNMATCHED_SOFT);
		EXPECT_TRUE(spat == AL_FALSE);
		EXPECT_TRUE(queued > 0);
		EXPECT_TRUE(chans == 2);
	}

	// Verify SeekToMs also uploads stereo-upmixed chunks cleanly and keeps playing
	EXPECT_TRUE(monoStream.SeekToMs(1000));
	EXPECT_TRUE(monoStream.IsPlaying());
	{
		ALint buf = 0;
		ALint chans = 0;
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		if (buf != 0) {
			alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		}
		EXPECT_TRUE(chans == 2);
	}
	monoStream.Stop();
	monoStream.Release();

	// > 256 KB stereo music WAV -> remains 1x stereo direct
	const auto stereoStreamWav = BuildPcm16Wav(2, 44100, 80000);
	GetTestAssetStore()["test_stereo_music.wav"] = stereoStreamWav;

	SoundSample stereoStream;
	stereoStream.SetVoicePriority(OpenAlVoicePriority::Music);
	EXPECT_TRUE(stereoStream.SetChunkStream("test_stereo_music.wav", /*isMp3=*/false, /*logErrors=*/true) == 0);
	EXPECT_TRUE(stereoStream.IsOpenAlStreaming());
	EXPECT_TRUE(stereoStream.Play(0));
	EXPECT_TRUE(stereoStream.IsPlaying());
	{
		ALint direct = 0;
		ALint spat = 0;
		ALint buf = 0;
		ALint chans = 0;
		alGetSourcei(poolSource, AL_DIRECT_CHANNELS_SOFT, &direct);
		alGetSourcei(poolSource, AL_SOURCE_SPATIALIZE_SOFT, &spat);
		alGetSourcei(poolSource, AL_BUFFER, &buf);
		if (buf != 0) {
			alGetBufferi(static_cast<ALuint>(buf), AL_CHANNELS, &chans);
		}
		EXPECT_TRUE(direct == AL_REMIX_UNMATCHED_SOFT);
		EXPECT_TRUE(spat == AL_FALSE);
		EXPECT_TRUE(chans == 2);
	}
	stereoStream.Stop();
	stereoStream.Release();
}

} // namespace

int main()
{
	if (!InitTestOpenAl()) {
		return 1;
	}

	EXPECT_TRUE(InitOpenAlVoicePool(1));
	const ALuint poolSource = FindSolePoolSource();
	EXPECT_TRUE(poolSource != 0);

	if (poolSource != 0) {
		TestMonoAndStereoStaticUploads();
		TestMono2DBypassAnd3DSpatialRouting(poolSource);
		TestSetStereoPositionCrossingZeroPreservesPlayback(poolSource);
		TestMonoAndStereoStreamsBypassHrtf(poolSource);
	}

	DeinitTestOpenAl();

	if (gFailures == 0) {
		std::printf("ALL MONO 2D HRTF BYPASS TESTS PASSED\n");
		return 0;
	}
	std::fprintf(stderr, "MONO 2D HRTF BYPASS TESTS FAILED (%d failures)\n", gFailures);
	return 1;
}
