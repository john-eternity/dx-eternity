#ifndef AL_LIBTYPE_STATIC
#define AL_LIBTYPE_STATIC
#endif
#ifndef AL_ALEXT_PROTOTYPES
#define AL_ALEXT_PROTOTYPES
#endif

#include "utils/soundsample.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>
#include <AL/efx.h>
#include <Aulib/DecoderDrmp3.h>
#include <Aulib/DecoderDrwav.h>
#include <../3rdparty/dr_libs/dr_mp3.h>
#include <../3rdparty/dr_libs/dr_wav.h>
#include <SDL.h>
#ifdef USE_SDL1
#include "utils/sdl2_to_1_2_backports.h"
#else
#include "utils/sdl2_backports.h"
#endif

#include "engine/assets.hpp"
#include "engine/audio_config_utils.hpp"
#include "engine/sound.h"
#include "engine/sound_position.hpp"
#include "options.h"
#include "utils/aulib.hpp"
#include "utils/openal_stream_list.hpp"
#include "utils/log.hpp"
#include "utils/math.h"
#include "utils/stubs.h"

namespace devilution {

namespace {

constexpr std::size_t kStreamBufferCount = 4;
constexpr std::size_t kStreamChunkFrames = 16384; // ~371 ms per buffer at 44.1 kHz (~1.5 s buffered)
constexpr std::size_t kOpenAlStreamMinFileBytes = 256 * 1024;

struct AtomicOpenAlDiagnostics {
	std::atomic<std::uint64_t> decodeCount { 0 };
	std::atomic<std::uint64_t> alGenBuffersCount { 0 };
	std::atomic<std::uint64_t> alBufferBytesUploaded { 0 };
	std::atomic<std::uint64_t> alMonoBuffersCreated { 0 };
	std::atomic<std::uint64_t> alStereoBuffersCreated { 0 };
	std::atomic<std::uint64_t> alStreamOpenCount { 0 };
	std::atomic<std::uint64_t> alStreamBuffersCreated { 0 };
	std::atomic<std::uint64_t> alStreamBuffersDeleted { 0 };
	std::atomic<std::uint64_t> alStreamRefillCount { 0 };
	std::atomic<std::uint64_t> alGenSourcesCount { 0 };
	std::atomic<std::uint64_t> alGenFiltersCount { 0 };
	std::atomic<std::uint64_t> alGenFiltersFailCount { 0 };
	std::atomic<std::uint64_t> alDirectFiltersCount { 0 };
	std::atomic<std::uint64_t> alDirectFiltersFailCount { 0 };
	std::atomic<std::uint64_t> alOutOfMemoryCount { 0 };
	std::atomic<std::uint64_t> aulibFallbackCount { 0 };
	std::atomic<std::uint64_t> voicePoolCapacity { 0 };
	std::atomic<std::uint64_t> voiceAcquireCount { 0 };
	std::atomic<std::uint64_t> voiceReclaimCount { 0 };
	std::atomic<std::uint64_t> voiceStealCount { 0 };
	std::atomic<std::uint64_t> voiceAcquireFailCount { 0 };
	std::atomic<std::uint64_t> loggedErrorCount { 0 };
	std::atomic<std::uint64_t> loggedThrottledCount { 0 };
};

AtomicOpenAlDiagnostics gDiag;

struct ErrorThrottleState {
	std::mutex mutex;
	std::unordered_map<std::string, std::uint64_t> counts;
};

ErrorThrottleState &GetErrorThrottleState()
{
	static ErrorThrottleState state;
	return state;
}

#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
struct TestFaultState {
	std::mutex mutex;
	OpenAlTestFaultConfig cfg;
	int genSourcesSuccessCount = 0;
	int genBuffersSuccessCount = 0;
	int genFiltersSuccessCount = 0;
	int genDirectFiltersSuccessCount = 0;
	int genStreamBuffersSuccessCount = 0;
};

TestFaultState &GetTestFaultState()
{
	static TestFaultState state;
	return state;
}
#endif

struct PooledVoice {
	ALuint sourceId = 0;
	ALuint sendFilterId = 0;
	ALuint directFilterId = 0;
	SoundSample *owner = nullptr;
	ALuint attachedBuffer = 0;
	OpenAlVoicePriority priority = OpenAlVoicePriority::OneShotSfx;
	float effectiveGain = 0.0F;
	float lastTileDist = 0.0F;
	bool lastUse3DSpatial = false;
	bool lastApplyReverb = false;
	bool lastOccluded = false;
	bool isStreaming = false;
	bool directLowPassEnabled = false;
	float directLowPassGain = 1.0F;
	float directLowPassGainHf = 1.0F;
	std::uint64_t playOrder = 0;
	bool inUse = false;
};

constexpr float LogBase = 10.0F;

/**
 * Scaling factor for attenuating volume.
 * Picked so that a volume change of -10 dB results in half perceived loudness.
 * VolumeScale = -1000 / log(0.5)
 */
constexpr float VolumeScale = 3321.9281F;

/**
 * Min and max volume range, in millibel.
 * -100 dB (muted) to 0 dB (max. loudness).
 */
constexpr float MillibelMin = -10000.F;
constexpr float MillibelMax = 0.F;

/**
 * Stereo separation factor for left/right speaker panning.
 */
constexpr float StereoSeparation = 6000.F;

float PanLogToLinear(int logPan)
{
	if (logPan == 0)
		return 0.0F;

	auto factor = std::pow(LogBase, static_cast<float>(-std::abs(logPan)) / StereoSeparation);

	return std::copysign(1.F - factor, static_cast<float>(logPan));
}

std::unique_ptr<Aulib::Decoder> CreateDecoder(bool isMp3)
{
	if (isMp3)
		return std::make_unique<Aulib::DecoderDrmp3>();
	return std::make_unique<Aulib::DecoderDrwav>();
}

std::unique_ptr<Aulib::Stream> CreateStream(SDL_RWops *handle, bool isMp3)
{
	auto decoder = CreateDecoder(isMp3);
	if (!decoder->open(handle))
		return nullptr;
	auto resampler = CreateAulibResampler(decoder->getRate());
	return std::make_unique<Aulib::Stream>(handle, std::move(decoder), std::move(resampler), /*closeRw=*/true);
}

float VolumeLogToLinear(int logVolume, int logMin, int logMax)
{
	const auto logScaled = math::Remap(static_cast<float>(logMin), static_cast<float>(logMax), MillibelMin, MillibelMax, static_cast<float>(logVolume));
	return std::pow(LogBase, logScaled / VolumeScale);
}

void ApplyOpenAlSourceEfx(
    ALuint source,
    ALuint voiceSendFilter,
    ALuint voiceDirectFilter,
    bool use3DSpatial,
    float tileDist,
    bool applyReverb,
    bool isOccluded,
    bool directLowPassEnabled = false,
    float directLowPassGain = 1.0F,
    float directLowPassGainHf = 1.0F,
    float *outWetGain = nullptr,
    float *outWetGainHf = nullptr)
{
	const ALuint efxSlot = GetOpenAlEfxSlot();
	const ALuint occludedDirect = GetOpenAlOccludedDirectFilter();
	if (efxSlot == 0 && occludedDirect == 0 && voiceSendFilter == 0 && voiceDirectFilter == 0)
		return;

	ALuint directFilter = AL_FILTER_NULL;
	if (use3DSpatial) {
		directFilter = (isOccluded && occludedDirect != 0) ? occludedDirect : AL_FILTER_NULL;
	} else if (directLowPassEnabled && voiceDirectFilter != 0) {
		const float safeGain = std::isfinite(directLowPassGain) ? clamp(directLowPassGain, 0.0F, 1.0F) : 1.0F;
		const float safeGainHf = std::isfinite(directLowPassGainHf) ? clamp(directLowPassGainHf, 0.0F, 1.0F) : 1.0F;
		alFilterf(voiceDirectFilter, AL_LOWPASS_GAIN, safeGain);
		alFilterf(voiceDirectFilter, AL_LOWPASS_GAINHF, safeGainHf);
		directFilter = voiceDirectFilter;
	}
	alSourcei(source, AL_DIRECT_FILTER, static_cast<ALint>(directFilter));

	if (efxSlot != 0 && applyReverb && *sgOptions.Audio.efxReverb != ReverbLevel::Off) {
		const OpenAlReverbSendParams params = ComputeOpenAlReverbSendParams(tileDist, use3DSpatial, isOccluded);
		if (outWetGain != nullptr)
			*outWetGain = params.wetGain;
		if (outWetGainHf != nullptr)
			*outWetGainHf = params.wetGainHf;

		ALuint sendFilter = AL_FILTER_NULL;
		if (voiceSendFilter != 0) {
			alFilterf(voiceSendFilter, AL_LOWPASS_GAIN, params.wetGain);
			alFilterf(voiceSendFilter, AL_LOWPASS_GAINHF, params.wetGainHf);
			sendFilter = voiceSendFilter;
		} else {
			sendFilter = use3DSpatial
			    ? (isOccluded ? GetOpenAlOccludedSendFilter() : AL_FILTER_NULL)
			    : GetOpenAlStereoSendFilter();
		}
		alSource3i(source, AL_AUXILIARY_SEND_FILTER, static_cast<ALint>(efxSlot), 0, static_cast<ALint>(sendFilter));
	} else {
		if (outWetGain != nullptr)
			*outWetGain = 0.0F;
		if (outWetGainHf != nullptr)
			*outWetGainHf = 1.0F;
		if (efxSlot != 0 || voiceSendFilter != 0) {
			alSource3i(source, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
		}
	}
}

void DetachOpenAlSourceEfx(ALuint source, bool hasEfx)
{
	if (!hasEfx && GetOpenAlEfxSlot() == 0 && GetOpenAlOccludedDirectFilter() == 0)
		return;
	alSourcei(source, AL_DIRECT_FILTER, AL_FILTER_NULL);
	alSource3i(source, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
}

void UnqueueAllSourceBuffers(ALuint source)
{
	ALint queued = 0;
	alGetSourcei(source, AL_BUFFERS_QUEUED, &queued);
	std::array<ALuint, kStreamBufferCount * 2> tmp {};
	while (queued > 0) {
		const ALsizei batch = static_cast<ALsizei>(std::min<ALint>(queued, static_cast<ALint>(tmp.size())));
		alSourceUnqueueBuffers(source, batch, tmp.data());
		queued -= batch;
	}
}

ALint ClampSampleOffsetForBuffer(ALuint bufferId, ALint sampleOffset)
{
	if (bufferId == 0 || sampleOffset <= 0)
		return 0;
	ALint sizeBytes = 0;
	ALint bits = 0;
	ALint channels = 0;
	alGetBufferi(bufferId, AL_SIZE, &sizeBytes);
	alGetBufferi(bufferId, AL_BITS, &bits);
	alGetBufferi(bufferId, AL_CHANNELS, &channels);
	const int bytesPerFrame = (bits / 8) * channels;
	if (sizeBytes <= 0 || bytesPerFrame <= 0)
		return 0;
	const ALint totalFrames = sizeBytes / bytesPerFrame;
	if (totalFrames <= 1)
		return 0;
	return std::min<ALint>(sampleOffset, totalFrames - 1);
}

size_t SdlRwDrWavRead(void *pUserData, void *pBufferOut, size_t bytesToRead)
{
	auto *rw = static_cast<SDL_RWops *>(pUserData);
	if (rw == nullptr || bytesToRead == 0)
		return 0;
	return SDL_RWread(rw, pBufferOut, 1, bytesToRead);
}

drwav_bool32 SdlRwDrWavSeek(void *pUserData, int offset, drwav_seek_origin origin)
{
	auto *rw = static_cast<SDL_RWops *>(pUserData);
	if (rw == nullptr)
		return DRWAV_FALSE;
	const int whence = (origin == drwav_seek_origin_current) ? RW_SEEK_CUR : RW_SEEK_SET;
	return SDL_RWseek(rw, static_cast<Sint64>(offset), whence) >= 0 ? DRWAV_TRUE : DRWAV_FALSE;
}

size_t SdlRwDrMp3Read(void *pUserData, void *pBufferOut, size_t bytesToRead)
{
	auto *rw = static_cast<SDL_RWops *>(pUserData);
	if (rw == nullptr || bytesToRead == 0)
		return 0;
	return SDL_RWread(rw, pBufferOut, 1, bytesToRead);
}

drmp3_bool32 SdlRwDrMp3Seek(void *pUserData, int offset, drmp3_seek_origin origin)
{
	auto *rw = static_cast<SDL_RWops *>(pUserData);
	if (rw == nullptr)
		return DRMP3_FALSE;
	const int whence = (origin == drmp3_seek_origin_current) ? RW_SEEK_CUR : RW_SEEK_SET;
	return SDL_RWseek(rw, static_cast<Sint64>(offset), whence) >= 0 ? DRMP3_TRUE : DRMP3_FALSE;
}

} // namespace

struct OpenAlRuntime {
	std::mutex mutex;
	std::condition_variable streamPumpCv;
	std::thread streamPumpThread;
	bool stopStreamPump = false;
	std::atomic<bool> active { false };
	bool hasEfx = false;
	bool hasDirectChannelsRemix = false;
	bool hasSourceSpatialize = false;
	bool hasSourceResampler = false;
	bool hasDeferredUpdates = false;
	bool hasSourceRadius = false;
	bool hasQuadFormat = false;
	ALenum quad16Format = 0;
	std::uint64_t nextPlayOrder = 0;
	std::vector<PooledVoice> voices;
	std::unordered_set<OpenAlBuffer *> liveBuffers;
	std::unordered_set<OpenAlStream *> liveStreams;
	std::vector<SoundSample *> trackedSpatialSamples;
	std::vector<SoundSample *> activeStreamingSamples;

	static void EnsureStreamPumpThreadLocked(const std::shared_ptr<OpenAlRuntime> &runtime);
	static std::size_t AcquirePooledVoiceSlotLocked(
	    OpenAlRuntime &rt,
	    SoundSample *requester,
	    std::size_t currentSlot,
	    OpenAlVoicePriority priority,
	    float logicalGain);

	~OpenAlRuntime()
	{
		std::thread threadToJoin;
		{
			std::lock_guard<std::mutex> lock(mutex);
			stopStreamPump = true;
			active.store(false, std::memory_order_release);
			threadToJoin = std::move(streamPumpThread);
		}
		streamPumpCv.notify_all();
		if (threadToJoin.joinable()) {
			threadToJoin.join();
		}
	}
};

namespace {

struct RuntimeHolder {
	std::mutex mutex;
	std::shared_ptr<OpenAlRuntime> activeRuntime;
};

RuntimeHolder &GetRuntimeHolder()
{
	static RuntimeHolder holder;
	return holder;
}

std::shared_ptr<OpenAlRuntime> GetActiveOpenAlRuntime()
{
	auto &holder = GetRuntimeHolder();
	std::lock_guard<std::mutex> lock(holder.mutex);
	if (holder.activeRuntime != nullptr && holder.activeRuntime->active.load(std::memory_order_acquire)) {
		return holder.activeRuntime;
	}
	return nullptr;
}

void RegisterTrackedSpatialSampleLocked(OpenAlRuntime &runtime, SoundSample *sample)
{
	RegisterTrackedPointer(runtime.trackedSpatialSamples, sample);
}

void UnregisterTrackedSpatialSampleLocked(OpenAlRuntime &runtime, SoundSample *sample)
{
	UnregisterTrackedPointer(runtime.trackedSpatialSamples, sample);
}

void RegisterActiveStreamingSampleLocked(OpenAlRuntime &runtime, SoundSample *sample)
{
	RegisterTrackedPointer(runtime.activeStreamingSamples, sample);
}

void UnregisterActiveStreamingSampleLocked(OpenAlRuntime &runtime, SoundSample *sample)
{
	UnregisterTrackedPointer(runtime.activeStreamingSamples, sample);
}

void ResetPooledSourceLocked(OpenAlRuntime &runtime, PooledVoice &voice)
{
	if (voice.sourceId != 0 && runtime.active.load(std::memory_order_acquire) && IsOpenAlActive()) {
		alGetError();
		alSourceStop(voice.sourceId);
		alSourcei(voice.sourceId, AL_LOOPING, AL_FALSE);
		if (voice.isStreaming) {
			UnqueueAllSourceBuffers(voice.sourceId);
		}
		alSourcei(voice.sourceId, AL_BUFFER, 0);
		alSourcef(voice.sourceId, AL_GAIN, 1.0F);
		alSourcef(voice.sourceId, AL_PITCH, 1.0F);
		alSourcei(voice.sourceId, AL_SOURCE_RELATIVE, AL_TRUE);
		alSourcef(voice.sourceId, AL_ROLLOFF_FACTOR, 0.0F);
		if (runtime.hasSourceRadius) {
			alSourcef(voice.sourceId, AL_SOURCE_RADIUS, 0.0F);
		}
		alSource3f(voice.sourceId, AL_POSITION, 0.0F, 0.0F, 0.0F);
		alSource3f(voice.sourceId, AL_VELOCITY, 0.0F, 0.0F, 0.0F);
		if (runtime.hasDirectChannelsRemix) {
			alSourcei(voice.sourceId, AL_DIRECT_CHANNELS_SOFT, AL_REMIX_UNMATCHED_SOFT);
		}
		if (runtime.hasSourceSpatialize) {
			alSourcei(voice.sourceId, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
		}
		DetachOpenAlSourceEfx(voice.sourceId, runtime.hasEfx);
		const ALenum err = alGetError();
		if (err != AL_NO_ERROR) {
			LogOpenAlErrorThrottled("ResetPooledSource", err, "error while resetting pooled OpenAL source");
		}
	}
	voice.attachedBuffer = 0;
	voice.priority = OpenAlVoicePriority::OneShotSfx;
	voice.effectiveGain = 0.0F;
	voice.lastTileDist = 0.0F;
	voice.lastUse3DSpatial = false;
	voice.lastApplyReverb = false;
	voice.lastOccluded = false;
	voice.isStreaming = false;
	voice.directLowPassEnabled = false;
	voice.directLowPassGain = 1.0F;
	voice.directLowPassGainHf = 1.0F;
	voice.playOrder = 0;
	voice.inUse = false;
}

} // namespace

void OpenAlRuntime::EnsureStreamPumpThreadLocked(const std::shared_ptr<OpenAlRuntime> &runtime)
{
	if (runtime->stopStreamPump || runtime->streamPumpThread.joinable()) {
		runtime->streamPumpCv.notify_all();
		return;
	}

	std::weak_ptr<OpenAlRuntime> weakRt = runtime;
	runtime->streamPumpThread = std::thread([weakRt]() {
		while (true) {
			std::shared_ptr<OpenAlRuntime> rt = weakRt.lock();
			if (rt == nullptr)
				return;

			std::unique_lock<std::mutex> lock(rt->mutex);
			if (rt->stopStreamPump || !rt->active.load(std::memory_order_acquire))
				return;

			if (rt->activeStreamingSamples.empty()) {
				rt->streamPumpCv.wait(lock, [&rt]() {
					return rt->stopStreamPump
					    || !rt->active.load(std::memory_order_acquire)
					    || !rt->activeStreamingSamples.empty();
				});
			} else {
				rt->streamPumpCv.wait_for(lock, std::chrono::milliseconds(80), [&rt]() {
					return rt->stopStreamPump || !rt->active.load(std::memory_order_acquire);
				});
			}

			if (rt->stopStreamPump || !rt->active.load(std::memory_order_acquire) || !IsOpenAlActive())
				return;

			PumpTrackedPointers(rt->activeStreamingSamples, [&rt](SoundSample *sample) {
				return sample->RefillOpenAlStreamLocked(*rt);
			});
		}
	});
}

namespace {

constexpr float kQuadRearAttenuation = 0.6683439F; // -3.5 dB (10^(-3.5 / 20))
constexpr float kQuadRearLowPassHz = 5000.0F;
constexpr std::uint64_t kQuadBlShiftPercent = 37ULL;
constexpr std::uint64_t kQuadBrShiftPercent = 61ULL;

float ComputeQuadRearLowPassAlpha(int sampleRate)
{
	const float sr = static_cast<float>(std::max(sampleRate, 1));
	const float dt = 1.0F / sr;
	constexpr float kTwoPi = 6.28318530717958647692F;
	const float rc = 1.0F / (kTwoPi * kQuadRearLowPassHz);
	return clamp(dt / (rc + dt), 0.0F, 1.0F);
}

std::int16_t ClampPcm16(float value)
{
	if (!std::isfinite(value))
		return 0;
	const long rounded = std::lround(value);
	return static_cast<std::int16_t>(clamp<long>(rounded, -32768L, 32767L));
}

struct StreamDecoderCursor {
	SDL_RWops *rw = nullptr;
	bool isMp3 = false;
	bool open = false;
	drwav wav {};
	drmp3 mp3 {};
	int channels = 2;
	std::uint64_t totalFrames = 0;

	bool Open(const std::string &filePath, bool mp3Mode, int expectedChannels, std::uint64_t expectedTotalFrames)
	{
		Close();
		rw = OpenAssetAsSdlRwOps(filePath.c_str(), /*threadsafe=*/true);
		if (rw == nullptr)
			return false;
		isMp3 = mp3Mode;
		if (!isMp3) {
			if (!drwav_init(&wav, SdlRwDrWavRead, SdlRwDrWavSeek, rw, nullptr)) {
				Close();
				return false;
			}
			open = true;
			channels = static_cast<int>(wav.channels);
			totalFrames = static_cast<std::uint64_t>(wav.totalPCMFrameCount);
		} else {
			if (!drmp3_init(&mp3, SdlRwDrMp3Read, SdlRwDrMp3Seek, rw, nullptr)) {
				Close();
				return false;
			}
			open = true;
			channels = static_cast<int>(mp3.channels);
			totalFrames = expectedTotalFrames > 0 ? expectedTotalFrames : static_cast<std::uint64_t>(drmp3_get_pcm_frame_count(&mp3));
			drmp3_seek_to_pcm_frame(&mp3, 0);
		}
		if (channels != expectedChannels || totalFrames <= 1) {
			Close();
			return false;
		}
		return true;
	}

	bool SeekToFrame(std::uint64_t frameIndex)
	{
		if (!open)
			return false;
		if (totalFrames > 0) {
			frameIndex %= totalFrames;
		}
		if (isMp3) {
			return drmp3_seek_to_pcm_frame(&mp3, static_cast<drmp3_uint64>(frameIndex)) == DRMP3_TRUE;
		}
		return drwav_seek_to_pcm_frame(&wav, static_cast<drwav_uint64>(frameIndex)) == DRWAV_TRUE;
	}

	std::uint64_t ReadLoopingFrames(std::size_t wantFrames, std::vector<std::int16_t> &outPcm)
	{
		outPcm.clear();
		if (!open || channels <= 0 || wantFrames == 0)
			return 0;

		outPcm.resize(wantFrames * static_cast<std::size_t>(channels));
		std::uint64_t totalRead = 0;
		while (totalRead < wantFrames) {
			const std::uint64_t want = wantFrames - totalRead;
			std::int16_t *dst = outPcm.data() + static_cast<std::size_t>(totalRead) * static_cast<std::size_t>(channels);
			std::uint64_t got = 0;
			if (isMp3) {
				got = static_cast<std::uint64_t>(drmp3_read_pcm_frames_s16(&mp3, static_cast<drmp3_uint64>(want), dst));
			} else {
				got = static_cast<std::uint64_t>(drwav_read_pcm_frames_s16(&wav, static_cast<drwav_uint64>(want), dst));
			}
			totalRead += got;
			if (got < want) {
				if (!SeekToFrame(0) || (got == 0 && totalRead == 0)) {
					break;
				}
			}
		}
		outPcm.resize(static_cast<std::size_t>(totalRead) * static_cast<std::size_t>(channels));
		return totalRead;
	}

	void Close()
	{
		if (open) {
			if (isMp3) {
				drmp3_uninit(&mp3);
			} else {
				drwav_uninit(&wav);
			}
			open = false;
		}
		if (rw != nullptr) {
			SDL_RWclose(rw);
			rw = nullptr;
		}
	}
};

} // namespace

struct OpenAlBuffer {
	std::shared_ptr<OpenAlRuntime> runtime;
	ALuint monoId = 0;
	ALuint stereoId = 0;
	ALuint quadId = 0;
	std::uint64_t uploadedBytes = 0;
	int durationMs = 0;
	int channels = 1;
	int sampleRate = 22050;

	[[nodiscard]] ALuint PrimaryId() const
	{
		return (channels == 1) ? monoId : stereoId;
	}

	[[nodiscard]] ALuint SpatialId() const
	{
		return (monoId != 0) ? monoId : stereoId;
	}

	[[nodiscard]] ALuint Direct2DId() const
	{
		return (stereoId != 0) ? stereoId : monoId;
	}

	[[nodiscard]] bool IsValid() const
	{
		return runtime != nullptr && runtime->active.load(std::memory_order_acquire) && PrimaryId() != 0;
	}

	~OpenAlBuffer()
	{
		std::shared_ptr<OpenAlRuntime> rt = runtime;
		if (rt == nullptr)
			return;

		std::lock_guard<std::mutex> lock(rt->mutex);
		rt->liveBuffers.erase(this);

		if ((monoId != 0 || stereoId != 0 || quadId != 0) && rt->active.load(std::memory_order_acquire) && IsOpenAlActive()) {
			// Guarantee no pooled source still holds a reference to any buffer before alDeleteBuffers.
			for (auto &voice : rt->voices) {
				if ((monoId != 0 && voice.attachedBuffer == monoId)
				    || (stereoId != 0 && voice.attachedBuffer == stereoId)
				    || (quadId != 0 && voice.attachedBuffer == quadId)) {
					if (voice.owner != nullptr) {
						SoundSample *owner = voice.owner;
						voice.owner = nullptr;
						owner->al_voice_slot_ = SoundSample::kInvalidVoiceSlot;
						owner->UnregisterSpatialTrackingLocked(*rt);
					}
					ResetPooledSourceLocked(*rt, voice);
				}
			}

			alGetError();
			if (monoId != 0)
				alDeleteBuffers(1, &monoId);
			if (stereoId != 0 && stereoId != monoId)
				alDeleteBuffers(1, &stereoId);
			if (quadId != 0 && quadId != monoId && quadId != stereoId)
				alDeleteBuffers(1, &quadId);
			const ALenum err = alGetError();
			if (err != AL_NO_ERROR) {
				LogOpenAlErrorThrottled("alDeleteBuffers", err, "failed to delete OpenAL buffer in ~OpenAlBuffer");
			}
		}

		monoId = 0;
		stereoId = 0;
		quadId = 0;
	}
};

struct OpenAlStream {
	std::shared_ptr<OpenAlRuntime> runtime;
	std::array<ALuint, kStreamBufferCount> bufferIds {};
	std::array<std::uint64_t, kStreamBufferCount> bufferFrameCounts {};
	SDL_RWops *rw = nullptr;
	bool isMp3 = false;
	bool decoderOpen = false;
	drwav wav {};
	drmp3 mp3 {};
	int channels = 2;
	int sampleRate = 44100;
	std::uint64_t totalFrames = 0;
	int durationMs = 0;
	std::uint64_t baseFrameOffset = 0;
	std::uint64_t completedFrames = 0;
	int remainingIterations = 0; // 0 == infinite loop, >0 == finite count
	bool reachedEof = false;
	std::vector<std::int16_t> decodeScratch;
	std::vector<std::int16_t> stereoScratch;

	void UploadChunkToBuffer(ALuint bufId, const std::vector<std::int16_t> &samples)
	{
		if (channels == 1) {
			stereoScratch.resize(samples.size() * 2);
			for (std::size_t i = 0; i < samples.size(); ++i) {
				stereoScratch[i * 2] = samples[i];
				stereoScratch[i * 2 + 1] = samples[i];
			}
			const ALsizei byteSize = static_cast<ALsizei>(stereoScratch.size() * sizeof(std::int16_t));
			alBufferData(bufId, AL_FORMAT_STEREO16, stereoScratch.data(), byteSize, static_cast<ALsizei>(sampleRate));
		} else {
			const ALsizei byteSize = static_cast<ALsizei>(samples.size() * sizeof(std::int16_t));
			alBufferData(bufId, AL_FORMAT_STEREO16, samples.data(), byteSize, static_cast<ALsizei>(sampleRate));
		}
	}

	// Optional circularly-shifted quad upmix state (used ONLY for Eternity's 8 town weather loops).
	bool hasQuadCursors = false;
	bool activeQuadMode = false;
	std::uint64_t blOffsetFrames = 0;
	std::uint64_t brOffsetFrames = 0;
	StreamDecoderCursor blCursor;
	StreamDecoderCursor brCursor;
	std::vector<std::int16_t> rearBlScratch;
	std::vector<std::int16_t> rearBrScratch;
	std::vector<std::int16_t> quadScratch;
	float rearLpStateL = 0.0F;
	float rearLpStateR = 0.0F;

	[[nodiscard]] bool IsValid() const
	{
		return runtime != nullptr
		    && runtime->active.load(std::memory_order_acquire)
		    && decoderOpen
		    && bufferIds[0] != 0;
	}

	bool SeekDecoderToFrame(std::uint64_t frameIndex)
	{
		if (!decoderOpen)
			return false;
		if (totalFrames > 0) {
			frameIndex %= totalFrames;
		}
		if (isMp3) {
			return drmp3_seek_to_pcm_frame(&mp3, static_cast<drmp3_uint64>(frameIndex)) == DRMP3_TRUE;
		}
		return drwav_seek_to_pcm_frame(&wav, static_cast<drwav_uint64>(frameIndex)) == DRWAV_TRUE;
	}

	void SeekQuadCursorsToFrame(std::uint64_t frameIndex)
	{
		if (!hasQuadCursors || totalFrames <= 1)
			return;
		blCursor.SeekToFrame((frameIndex + blOffsetFrames) % totalFrames);
		brCursor.SeekToFrame((frameIndex + brOffsetFrames) % totalFrames);
		rearLpStateL = 0.0F;
		rearLpStateR = 0.0F;
	}

	std::uint64_t ReadChunkFrames(std::size_t maxFrames, std::vector<std::int16_t> &outPcm)
	{
		outPcm.clear();
		if (!decoderOpen || channels <= 0 || maxFrames == 0)
			return 0;

		outPcm.resize(maxFrames * static_cast<std::size_t>(channels));
		std::uint64_t totalRead = 0;

		while (totalRead < maxFrames) {
			const std::uint64_t want = maxFrames - totalRead;
			std::int16_t *dst = outPcm.data() + static_cast<std::size_t>(totalRead) * static_cast<std::size_t>(channels);
			std::uint64_t got = 0;
			if (isMp3) {
				got = static_cast<std::uint64_t>(drmp3_read_pcm_frames_s16(&mp3, static_cast<drmp3_uint64>(want), dst));
			} else {
				got = static_cast<std::uint64_t>(drwav_read_pcm_frames_s16(&wav, static_cast<drwav_uint64>(want), dst));
			}
			totalRead += got;

			if (got < want) {
				// Reached EOF of current iteration.
				if (remainingIterations == 0) {
					// Infinite loop: rewind to frame 0 cleanly for gapless looping.
					if (!SeekDecoderToFrame(0)) {
						reachedEof = true;
						break;
					}
					if (got == 0 && totalRead == 0) {
						// Prevent infinite spin on empty/corrupt file.
						reachedEof = true;
						break;
					}
				} else if (remainingIterations > 1) {
					remainingIterations--;
					if (!SeekDecoderToFrame(0)) {
						reachedEof = true;
						break;
					}
				} else {
					reachedEof = true;
					break;
				}
			}
		}

		outPcm.resize(static_cast<std::size_t>(totalRead) * static_cast<std::size_t>(channels));
		return totalRead;
	}

	std::uint64_t UploadNextChunkToBuffer(ALuint bufId, ALenum quadFormat)
	{
		const std::uint64_t framesRead = ReadChunkFrames(kStreamChunkFrames, decodeScratch);
		if (framesRead == 0)
			return 0;

		if (activeQuadMode && hasQuadCursors && quadFormat != 0) {
			const std::size_t frameCount = static_cast<std::size_t>(framesRead);
			const std::uint64_t blRead = blCursor.ReadLoopingFrames(frameCount, rearBlScratch);
			const std::uint64_t brRead = brCursor.ReadLoopingFrames(frameCount, rearBrScratch);
			const float alpha = ComputeQuadRearLowPassAlpha(sampleRate);
			quadScratch.resize(frameCount * 4U);

			for (std::size_t i = 0; i < frameCount; ++i) {
				std::int16_t fl = 0;
				std::int16_t fr = 0;
				float rawBl = 0.0F;
				float rawBr = 0.0F;
				if (channels == 2) {
					fl = decodeScratch[i * 2U];
					fr = decodeScratch[i * 2U + 1U];
					rawBl = (i < blRead) ? static_cast<float>(rearBlScratch[i * 2U]) : static_cast<float>(fl);
					rawBr = (i < brRead) ? static_cast<float>(rearBrScratch[i * 2U + 1U]) : static_cast<float>(fr);
				} else {
					fl = decodeScratch[i];
					fr = decodeScratch[i];
					rawBl = (i < blRead) ? static_cast<float>(rearBlScratch[i]) : static_cast<float>(fl);
					rawBr = (i < brRead) ? static_cast<float>(rearBrScratch[i]) : static_cast<float>(fr);
				}
				rearLpStateL += alpha * (rawBl - rearLpStateL);
				rearLpStateR += alpha * (rawBr - rearLpStateR);
				quadScratch[i * 4U] = fl;
				quadScratch[i * 4U + 1U] = fr;
				quadScratch[i * 4U + 2U] = ClampPcm16(rearLpStateL * kQuadRearAttenuation);
				quadScratch[i * 4U + 3U] = ClampPcm16(rearLpStateR * kQuadRearAttenuation);
			}

			const ALsizei quadBytes = static_cast<ALsizei>(quadScratch.size() * sizeof(std::int16_t));
			alBufferData(bufId, quadFormat, quadScratch.data(), quadBytes, static_cast<ALsizei>(sampleRate));
			return framesRead;
		}

		UploadChunkToBuffer(bufId, decodeScratch);
		return framesRead;
	}

	void CloseDecoder()
	{
		blCursor.Close();
		brCursor.Close();
		hasQuadCursors = false;
		activeQuadMode = false;
		if (decoderOpen) {
			if (isMp3) {
				drmp3_uninit(&mp3);
			} else {
				drwav_uninit(&wav);
			}
			decoderOpen = false;
		}
		if (rw != nullptr) {
			SDL_RWclose(rw);
			rw = nullptr;
		}
	}

	void DeleteBuffersLocked(bool hasContext)
	{
		std::uint64_t deleted = 0;
		for (ALuint &bufId : bufferIds) {
			if (bufId != 0) {
				if (hasContext) {
					alGetError();
					alDeleteBuffers(1, &bufId);
					const ALenum err = alGetError();
					if (err != AL_NO_ERROR) {
						LogOpenAlErrorThrottled("alDeleteBuffers(stream)", err, "failed deleting OpenAL streaming buffer");
					}
				}
				bufId = 0;
				deleted++;
			}
		}
		if (deleted > 0) {
			gDiag.alStreamBuffersDeleted.fetch_add(deleted, std::memory_order_relaxed);
		}
		bufferFrameCounts.fill(0);
	}

	int FindBufferSlot(ALuint bufId) const
	{
		for (std::size_t i = 0; i < bufferIds.size(); ++i) {
			if (bufferIds[i] == bufId)
				return static_cast<int>(i);
		}
		return -1;
	}

	~OpenAlStream()
	{
		std::shared_ptr<OpenAlRuntime> rt = runtime;
		if (rt != nullptr) {
			std::lock_guard<std::mutex> lock(rt->mutex);
			rt->liveStreams.erase(this);
			const bool hasContext = rt->active.load(std::memory_order_acquire) && IsOpenAlActive();
			if (hasContext) {
				// Ensure no pooled voice still has any of this stream's buffers queued before deletion.
				for (auto &voice : rt->voices) {
					if (voice.isStreaming && voice.owner != nullptr && voice.owner->al_stream_.get() == this) {
						SoundSample *owner = voice.owner;
						voice.owner = nullptr;
						owner->al_voice_slot_ = SoundSample::kInvalidVoiceSlot;
						UnregisterActiveStreamingSampleLocked(*rt, owner);
						ResetPooledSourceLocked(*rt, voice);
					}
				}
			}
			DeleteBuffersLocked(hasContext);
		}
		CloseDecoder();
	}
};

namespace {

bool AllocateSingleOpenAlBuffer(ALuint &outId)
{
	outId = 0;
	gDiag.alGenBuffersCount.fetch_add(1, std::memory_order_relaxed);

#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
	{
		auto &fault = GetTestFaultState();
		std::lock_guard<std::mutex> lock(fault.mutex);
		if (fault.cfg.failGenBuffersAfter >= 0 && fault.genBuffersSuccessCount >= fault.cfg.failGenBuffersAfter) {
			gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
			LogOpenAlErrorThrottled("alGenBuffers", AL_OUT_OF_MEMORY, "simulated OpenAL buffer allocation failure");
			return false;
		}
		fault.genBuffersSuccessCount++;
	}
#endif

	alGetError();
	alGenBuffers(1, &outId);
	const ALenum err = alGetError();
	if (err != AL_NO_ERROR || outId == 0) {
		const ALenum effectiveErr = (err != AL_NO_ERROR) ? err : AL_OUT_OF_MEMORY;
		if (effectiveErr == AL_OUT_OF_MEMORY) {
			gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
		}
		LogOpenAlErrorThrottled("alGenBuffers", effectiveErr, "failed to generate OpenAL buffer");
		if (outId != 0)
			alDeleteBuffers(1, &outId);
		outId = 0;
		return false;
	}
	return true;
}

bool AllocateOpenAlStreamBuffers(std::array<ALuint, kStreamBufferCount> &outIds)
{
	outIds.fill(0);
	for (std::size_t i = 0; i < kStreamBufferCount; ++i) {
#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
		{
			auto &fault = GetTestFaultState();
			std::lock_guard<std::mutex> lock(fault.mutex);
			if (fault.cfg.failGenStreamBuffersAfter >= 0 && fault.genStreamBuffersSuccessCount >= fault.cfg.failGenStreamBuffersAfter) {
				gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
				LogOpenAlErrorThrottled("alGenBuffers(stream)", AL_OUT_OF_MEMORY, "simulated OpenAL stream ring buffer allocation failure");
				for (std::size_t j = 0; j < i; ++j) {
					if (outIds[j] != 0) {
						alDeleteBuffers(1, &outIds[j]);
						outIds[j] = 0;
						gDiag.alStreamBuffersDeleted.fetch_add(1, std::memory_order_relaxed);
					}
				}
				return false;
			}
			fault.genStreamBuffersSuccessCount++;
		}
#endif
		alGetError();
		ALuint id = 0;
		alGenBuffers(1, &id);
		const ALenum err = alGetError();
		if (err != AL_NO_ERROR || id == 0) {
			const ALenum effectiveErr = (err != AL_NO_ERROR) ? err : AL_OUT_OF_MEMORY;
			if (effectiveErr == AL_OUT_OF_MEMORY) {
				gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
			}
			LogOpenAlErrorThrottled("alGenBuffers(stream)", effectiveErr, "failed to generate OpenAL streaming ring buffer");
			if (id != 0)
				alDeleteBuffers(1, &id);
			for (std::size_t j = 0; j < i; ++j) {
				if (outIds[j] != 0) {
					alDeleteBuffers(1, &outIds[j]);
					outIds[j] = 0;
					gDiag.alStreamBuffersDeleted.fetch_add(1, std::memory_order_relaxed);
				}
			}
			return false;
		}
		outIds[i] = id;
		gDiag.alStreamBuffersCreated.fetch_add(1, std::memory_order_relaxed);
	}
	return true;
}

/**
 * @brief Opens a WAV or MP3 asset for incremental queued-buffer OpenAL streaming with zero
 * whole-file decoding on open and no 16 MB file-size ceiling.
 */
std::shared_ptr<OpenAlStream> OpenFileToOpenAlStream(const std::string &filePath, bool isMp3, bool enableQuadLoop = false)
{
	auto runtime = GetActiveOpenAlRuntime();
	if (runtime == nullptr || !IsOpenAlActive() || alcGetCurrentContext() == nullptr) {
		return nullptr;
	}

	SDL_RWops *rw = OpenAssetAsSdlRwOps(filePath.c_str(), /*threadsafe=*/true);
	if (rw == nullptr) {
		return nullptr;
	}

	auto stream = std::make_shared<OpenAlStream>();
	stream->rw = rw;
	stream->isMp3 = isMp3;

	if (!isMp3) {
		if (!drwav_init(&stream->wav, SdlRwDrWavRead, SdlRwDrWavSeek, rw, nullptr)) {
			stream->CloseDecoder();
			LogOpenAlErrorThrottled("drwav_init(stream)", AL_INVALID_VALUE, "failed to initialize WAV stream decoder for OpenAL");
			return nullptr;
		}
		stream->decoderOpen = true;
		stream->channels = static_cast<int>(stream->wav.channels);
		stream->sampleRate = static_cast<int>(stream->wav.sampleRate);
		stream->totalFrames = static_cast<std::uint64_t>(stream->wav.totalPCMFrameCount);
	} else {
		if (!drmp3_init(&stream->mp3, SdlRwDrMp3Read, SdlRwDrMp3Seek, rw, nullptr)) {
			stream->CloseDecoder();
			LogOpenAlErrorThrottled("drmp3_init(stream)", AL_INVALID_VALUE, "failed to initialize MP3 stream decoder for OpenAL");
			return nullptr;
		}
		stream->decoderOpen = true;
		stream->channels = static_cast<int>(stream->mp3.channels);
		stream->sampleRate = static_cast<int>(stream->mp3.sampleRate);
		stream->totalFrames = static_cast<std::uint64_t>(drmp3_get_pcm_frame_count(&stream->mp3));
		drmp3_seek_to_pcm_frame(&stream->mp3, 0);
	}

	if ((stream->channels != 1 && stream->channels != 2) || stream->sampleRate <= 0) {
		stream->CloseDecoder();
		LogOpenAlErrorThrottled("OpenAlStream::Open", AL_INVALID_VALUE, "unsupported channel count or sample rate for OpenAL stream");
		return nullptr;
	}

	if (stream->totalFrames > 0) {
		stream->durationMs = static_cast<int>((stream->totalFrames * 1000ULL) / static_cast<std::uint64_t>(stream->sampleRate));
	} else {
		stream->durationMs = 0;
	}

	if (enableQuadLoop && runtime->hasQuadFormat && stream->totalFrames > 1) {
		const bool blOk = stream->blCursor.Open(filePath, isMp3, stream->channels, stream->totalFrames);
		const bool brOk = blOk && stream->brCursor.Open(filePath, isMp3, stream->channels, stream->totalFrames);
		if (blOk && brOk) {
			stream->blOffsetFrames = (stream->totalFrames * kQuadBlShiftPercent) / 100ULL;
			stream->brOffsetFrames = (stream->totalFrames * kQuadBrShiftPercent) / 100ULL;
			stream->hasQuadCursors = true;
		} else {
			stream->blCursor.Close();
			stream->brCursor.Close();
		}
	}

	// Pre-reserve chunk scratch buffers once on open so PlayOpenAlStream, RefillOpenAlStreamLocked,
	// SeekToMs, and RefreshOpenAlWeatherLoopRouting perform zero per-chunk heap allocations.
	stream->decodeScratch.reserve(kStreamChunkFrames * static_cast<std::size_t>(stream->channels));
	if (stream->channels == 1) {
		stream->stereoScratch.reserve(kStreamChunkFrames * 2U);
	}
	if (stream->hasQuadCursors) {
		stream->rearBlScratch.reserve(kStreamChunkFrames * static_cast<std::size_t>(stream->channels));
		stream->rearBrScratch.reserve(kStreamChunkFrames * static_cast<std::size_t>(stream->channels));
		stream->quadScratch.reserve(kStreamChunkFrames * 4U);
	}

	{
		std::lock_guard<std::mutex> lock(runtime->mutex);
		if (!runtime->active.load(std::memory_order_acquire) || !IsOpenAlActive()) {
			stream->CloseDecoder();
			return nullptr;
		}
		if (!AllocateOpenAlStreamBuffers(stream->bufferIds)) {
			stream->CloseDecoder();
			return nullptr;
		}
		stream->runtime = runtime;
		runtime->liveStreams.insert(stream.get());
	}

	gDiag.alStreamOpenCount.fetch_add(1, std::memory_order_relaxed);
	return stream;
}

/**
 * @brief Decodes raw WAV or MP3 memory directly via dr_wav / dr_mp3 into OpenAL 16-bit PCM buffers.
 *
 * Mono SFX upload AL_FORMAT_MONO16 (for 3D positional spatialization) plus a companion L=R
 * AL_FORMAT_STEREO16 buffer (for 2D/UI/self direct-channel playback, since OpenAL Soft forces
 * DirectChannels=Off on FmtMono). Stereo assets upload a single AL_FORMAT_STEREO16 buffer with no
 * unused mono downmix copy. When generateQuadLoop is true (exclusively for Eternity's 8 town
 * weather loops) and AL_EXT_MCFORMATS is supported, also uploads a circularly time-shifted
 * AL_FORMAT_QUAD16 companion buffer. Readiness checks and alGenBuffers occur BEFORE decoding (M2).
 */
std::shared_ptr<OpenAlBuffer> DecodeMemoryToOpenAlBuffer(const std::uint8_t *data, std::size_t dwBytes, bool isMp3, bool generateQuadLoop = false)
{
	if (data == nullptr || dwBytes == 0)
		return nullptr;

	// Readiness check BEFORE any decoder init or PCM decoding (M2).
	auto runtime = GetActiveOpenAlRuntime();
	if (runtime == nullptr || !IsOpenAlActive() || alcGetCurrentContext() == nullptr) {
		return nullptr;
	}

	int channels = 0;
	int sampleRate = 0;
	std::vector<std::int16_t> pcm;
	ALuint bufferId = 0;

	if (!isMp3) {
		drwav wav;
		if (!drwav_init_memory(&wav, data, dwBytes, nullptr)) {
			LogOpenAlErrorThrottled("drwav_init_memory", AL_INVALID_VALUE, "failed to parse WAV header for OpenAL");
			return nullptr;
		}

		channels = static_cast<int>(wav.channels);
		sampleRate = static_cast<int>(wav.sampleRate);
		if ((channels != 1 && channels != 2) || sampleRate <= 0 || wav.totalPCMFrameCount == 0) {
			drwav_uninit(&wav);
			LogOpenAlErrorThrottled("drwav_init_memory", AL_INVALID_VALUE, "unsupported WAV channel/sample-rate metadata for OpenAL");
			return nullptr;
		}

		if (!AllocateSingleOpenAlBuffer(bufferId)) {
			drwav_uninit(&wav);
			return nullptr;
		}

		gDiag.decodeCount.fetch_add(1, std::memory_order_relaxed);
		const drwav_uint64 totalFrames = wav.totalPCMFrameCount;
		pcm.resize(static_cast<std::size_t>(totalFrames * static_cast<drwav_uint64>(channels)));
		const drwav_uint64 framesRead = drwav_read_pcm_frames_s16(&wav, totalFrames, pcm.data());
		drwav_uninit(&wav);

		if (framesRead == 0) {
			alDeleteBuffers(1, &bufferId);
			LogOpenAlErrorThrottled("drwav_read_pcm_frames_s16", AL_INVALID_VALUE, "decoded 0 WAV PCM frames");
			return nullptr;
		}
		pcm.resize(static_cast<std::size_t>(framesRead * static_cast<drwav_uint64>(channels)));
	} else {
		drmp3 mp3;
		if (!drmp3_init_memory(&mp3, data, dwBytes, nullptr)) {
			LogOpenAlErrorThrottled("drmp3_init_memory", AL_INVALID_VALUE, "failed to parse MP3 header for OpenAL");
			return nullptr;
		}

		channels = static_cast<int>(mp3.channels);
		sampleRate = static_cast<int>(mp3.sampleRate);
		if ((channels != 1 && channels != 2) || sampleRate <= 0) {
			drmp3_uninit(&mp3);
			LogOpenAlErrorThrottled("drmp3_init_memory", AL_INVALID_VALUE, "unsupported MP3 channel/sample-rate metadata for OpenAL");
			return nullptr;
		}

		if (!AllocateSingleOpenAlBuffer(bufferId)) {
			drmp3_uninit(&mp3);
			return nullptr;
		}

		gDiag.decodeCount.fetch_add(1, std::memory_order_relaxed);
		pcm.reserve(32768);
		std::array<std::int16_t, 4096> chunk {};
		const drmp3_uint64 chunkFrames = chunk.size() / static_cast<std::size_t>(channels);
		while (true) {
			const drmp3_uint64 framesRead = drmp3_read_pcm_frames_s16(&mp3, chunkFrames, chunk.data());
			if (framesRead == 0)
				break;
			const std::size_t samplesRead = static_cast<std::size_t>(framesRead) * static_cast<std::size_t>(channels);
			pcm.insert(pcm.end(), chunk.begin(), chunk.begin() + samplesRead);
		}
		drmp3_uninit(&mp3);

		if (pcm.empty()) {
			alDeleteBuffers(1, &bufferId);
			LogOpenAlErrorThrottled("drmp3_read_pcm_frames_s16", AL_INVALID_VALUE, "decoded 0 MP3 PCM frames");
			return nullptr;
		}
	}

	alGetError();
	bool simulatedUploadFailure = false;
#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
	{
		auto &fault = GetTestFaultState();
		std::lock_guard<std::mutex> lock(fault.mutex);
		simulatedUploadFailure = fault.cfg.forceBufferDataFail;
	}
#endif

	const ALenum alFormat = (channels == 1) ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;
	const std::uint64_t pcmBytes = static_cast<std::uint64_t>(pcm.size()) * sizeof(std::int16_t);
	if (!simulatedUploadFailure) {
		alBufferData(bufferId, alFormat, pcm.data(), static_cast<ALsizei>(pcmBytes), static_cast<ALsizei>(sampleRate));
	}

	const ALenum uploadErr = simulatedUploadFailure ? AL_OUT_OF_MEMORY : alGetError();
	if (uploadErr != AL_NO_ERROR) {
		if (uploadErr == AL_OUT_OF_MEMORY) {
			gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
		}
		LogOpenAlErrorThrottled("alBufferData", uploadErr, "failed to upload decoded PCM to OpenAL buffer");
		alDeleteBuffers(1, &bufferId);
		return nullptr;
	}

	// OpenAL Soft never plays AL_FORMAT_MONO16 direct (alu.cpp forces DirectChannels=Off for FmtMono),
	// so mono 2D/UI/self sounds would otherwise be convolved with 0-deg frontal HRTF.
	// Upload a companion L=R stereo buffer for mono assets so 2D playback truly bypasses HRTF.
	ALuint monoStereoId = 0;
	ALuint quadBufferId = 0;
	std::uint64_t totalUploadedBytes = pcmBytes;
	if (channels == 1 && AllocateSingleOpenAlBuffer(monoStereoId)) {
		std::vector<std::int16_t> stereoPcm(pcm.size() * 2);
		for (std::size_t i = 0; i < pcm.size(); ++i) {
			stereoPcm[i * 2] = pcm[i];
			stereoPcm[i * 2 + 1] = pcm[i];
		}
		const std::uint64_t stereoBytes = static_cast<std::uint64_t>(stereoPcm.size()) * sizeof(std::int16_t);
		alGetError();
		alBufferData(monoStereoId, AL_FORMAT_STEREO16, stereoPcm.data(), static_cast<ALsizei>(stereoBytes), static_cast<ALsizei>(sampleRate));
		if (alGetError() == AL_NO_ERROR) {
			totalUploadedBytes += stereoBytes;
			gDiag.alStereoBuffersCreated.fetch_add(1, std::memory_order_relaxed);
		} else {
			alDeleteBuffers(1, &monoStereoId);
			monoStereoId = 0;
		}
	}

	if (generateQuadLoop && runtime->hasQuadFormat && runtime->quad16Format != 0) {
		const std::size_t frameCount = pcm.size() / static_cast<std::size_t>(channels);
		std::vector<std::int16_t> quadPcm;
		SynthesizeCircularQuadLoopPcm16(pcm.data(), frameCount, channels, sampleRate, quadPcm);
		if (!quadPcm.empty() && AllocateSingleOpenAlBuffer(quadBufferId)) {
			const std::uint64_t quadBytes = static_cast<std::uint64_t>(quadPcm.size()) * sizeof(std::int16_t);
			alGetError();
			alBufferData(quadBufferId, runtime->quad16Format, quadPcm.data(), static_cast<ALsizei>(quadBytes), static_cast<ALsizei>(sampleRate));
			const ALenum quadErr = alGetError();
			if (quadErr == AL_NO_ERROR) {
				totalUploadedBytes += quadBytes;
			} else {
				LogOpenAlErrorThrottled("alBufferData(quad)", quadErr, "failed to upload quad weather loop buffer; falling back to stereo");
				alDeleteBuffers(1, &quadBufferId);
				quadBufferId = 0;
			}
		}
	}

	auto buffer = std::make_shared<OpenAlBuffer>();
	if (channels == 1) {
		buffer->monoId = bufferId;
		buffer->stereoId = monoStereoId;
		gDiag.alMonoBuffersCreated.fetch_add(1, std::memory_order_relaxed);
	} else {
		buffer->monoId = 0;
		buffer->stereoId = bufferId;
		gDiag.alStereoBuffersCreated.fetch_add(1, std::memory_order_relaxed);
	}
	buffer->quadId = quadBufferId;
	buffer->uploadedBytes = totalUploadedBytes;
	buffer->channels = channels;
	buffer->sampleRate = sampleRate;
	buffer->durationMs = static_cast<int>((pcm.size() / static_cast<std::size_t>(channels) * 1000ULL) / static_cast<std::size_t>(sampleRate));
	gDiag.alBufferBytesUploaded.fetch_add(totalUploadedBytes, std::memory_order_relaxed);

	{
		std::lock_guard<std::mutex> lock(runtime->mutex);
		if (!runtime->active.load(std::memory_order_acquire) || !IsOpenAlActive()) {
			alDeleteBuffers(1, &bufferId);
			if (monoStereoId != 0)
				alDeleteBuffers(1, &monoStereoId);
			if (quadBufferId != 0)
				alDeleteBuffers(1, &quadBufferId);
			buffer->monoId = 0;
			buffer->stereoId = 0;
			buffer->quadId = 0;
			return nullptr;
		}
		buffer->runtime = runtime;
		runtime->liveBuffers.insert(buffer.get());
	}

	return buffer;
}

} // namespace

void SynthesizeCircularQuadLoopPcm16(
    const std::int16_t *srcPcm,
    std::size_t numFrames,
    int srcChannels,
    int sampleRate,
    std::vector<std::int16_t> &outQuadPcm)
{
	outQuadPcm.clear();
	if (srcPcm == nullptr || numFrames == 0 || (srcChannels != 1 && srcChannels != 2))
		return;

	outQuadPcm.resize(numFrames * 4U);

	const std::size_t blOffset = (numFrames > 1)
	    ? static_cast<std::size_t>((static_cast<std::uint64_t>(numFrames) * kQuadBlShiftPercent) / 100ULL)
	    : 0U;
	const std::size_t brOffset = (numFrames > 1)
	    ? static_cast<std::size_t>((static_cast<std::uint64_t>(numFrames) * kQuadBrShiftPercent) / 100ULL)
	    : 0U;
	const float alpha = ComputeQuadRearLowPassAlpha(sampleRate);

	auto fetchRearL = [&](std::size_t frameIdx) -> float {
		const std::size_t idx = (frameIdx + blOffset) % numFrames;
		return static_cast<float>(srcChannels == 2 ? srcPcm[idx * 2U] : srcPcm[idx]);
	};
	auto fetchRearR = [&](std::size_t frameIdx) -> float {
		const std::size_t idx = (frameIdx + brOffset) % numFrames;
		return static_cast<float>(srcChannels == 2 ? srcPcm[idx * 2U + 1U] : srcPcm[idx]);
	};

	// Prime the 1-pole rear low-pass filters across the tail wrapping into frame 0 so the
	// loop boundary is 100% seamless with zero discontinuity.
	float lpBl = 0.0F;
	float lpBr = 0.0F;
	const std::size_t primeFrames = std::min<std::size_t>(numFrames, 64U);
	const std::size_t primeStart = numFrames - primeFrames;
	for (std::size_t p = 0; p < primeFrames; ++p) {
		const std::size_t idx = primeStart + p;
		lpBl += alpha * (fetchRearL(idx) - lpBl);
		lpBr += alpha * (fetchRearR(idx) - lpBr);
	}

	for (std::size_t i = 0; i < numFrames; ++i) {
		const std::int16_t fl = (srcChannels == 2) ? srcPcm[i * 2U] : srcPcm[i];
		const std::int16_t fr = (srcChannels == 2) ? srcPcm[i * 2U + 1U] : srcPcm[i];

		lpBl += alpha * (fetchRearL(i) - lpBl);
		lpBr += alpha * (fetchRearR(i) - lpBr);

		outQuadPcm[i * 4U] = fl;
		outQuadPcm[i * 4U + 1U] = fr;
		outQuadPcm[i * 4U + 2U] = ClampPcm16(lpBl * kQuadRearAttenuation);
		outQuadPcm[i * 4U + 3U] = ClampPcm16(lpBr * kQuadRearAttenuation);
	}
}

const char *OpenAlErrorToString(int alError)
{
	switch (static_cast<ALenum>(alError)) {
	case AL_NO_ERROR:
		return "AL_NO_ERROR";
	case AL_INVALID_NAME:
		return "AL_INVALID_NAME";
	case AL_INVALID_ENUM:
		return "AL_INVALID_ENUM";
	case AL_INVALID_VALUE:
		return "AL_INVALID_VALUE";
	case AL_INVALID_OPERATION:
		return "AL_INVALID_OPERATION";
	case AL_OUT_OF_MEMORY:
		return "AL_OUT_OF_MEMORY";
	default:
		return "AL_UNKNOWN_ERROR";
	}
}

void LogOpenAlErrorThrottled(const char *operation, int alError, const char *detail)
{
	constexpr std::uint64_t kMaxInitialLogs = 8;
	constexpr std::uint64_t kThrottleStride = 64;

	std::uint64_t count = 0;
	{
		auto &state = GetErrorThrottleState();
		std::lock_guard<std::mutex> lock(state.mutex);
		count = ++state.counts[operation != nullptr ? operation : "OpenAL"];
	}

	const bool shouldLog = (count <= kMaxInitialLogs) || ((count % kThrottleStride) == 0);
	if (!shouldLog) {
		gDiag.loggedThrottledCount.fetch_add(1, std::memory_order_relaxed);
		return;
	}

	gDiag.loggedErrorCount.fetch_add(1, std::memory_order_relaxed);
	const char *opName = operation != nullptr ? operation : "OpenAL";
	const char *errName = OpenAlErrorToString(alError);
	const char *detailText = detail != nullptr ? detail : "";
	if (count == kMaxInitialLogs) {
		LogError(LogCategory::Audio, "OpenAL {} failed: {} (0x{:x}) {} [occurrence #{}; further occurrences throttled 1/{}]",
		    opName, errName, static_cast<unsigned int>(alError), detailText, count, kThrottleStride);
	} else if (count > kMaxInitialLogs) {
		LogError(LogCategory::Audio, "OpenAL {} failed: {} (0x{:x}) {} [occurrence #{}]",
		    opName, errName, static_cast<unsigned int>(alError), detailText, count);
	} else {
		LogError(LogCategory::Audio, "OpenAL {} failed: {} (0x{:x}) {}",
		    opName, errName, static_cast<unsigned int>(alError), detailText);
	}
}

void ResetOpenAlErrorThrottle()
{
	auto &state = GetErrorThrottleState();
	std::lock_guard<std::mutex> lock(state.mutex);
	state.counts.clear();
}

#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
void SetOpenAlTestFaultConfig(const OpenAlTestFaultConfig &cfg)
{
	auto &fault = GetTestFaultState();
	std::lock_guard<std::mutex> lock(fault.mutex);
	fault.cfg = cfg;
	fault.genSourcesSuccessCount = 0;
	fault.genBuffersSuccessCount = 0;
	fault.genFiltersSuccessCount = 0;
	fault.genDirectFiltersSuccessCount = 0;
	fault.genStreamBuffersSuccessCount = 0;
}

void ResetOpenAlTestFaultConfig()
{
	SetOpenAlTestFaultConfig(OpenAlTestFaultConfig {});
}
#endif

void ComputeOpenAlSpatialPosition(float deltaX, float deltaY, bool hrtfActive, float &outX, float &outY, float &outZ)
{
	if (!std::isfinite(deltaX))
		deltaX = 0.0F;
	if (!std::isfinite(deltaY))
		deltaY = 0.0F;

	// Diablo 1 isometric projection maps world tile offsets onto screen space as:
	//   screenX ∝ (deltaX - deltaY)  [+X = Right / East, -X = Left / West]
	//   screenY ∝ (deltaX + deltaY)  [-Z = Up / North / Front, +Z = Down / South / Behind]
	// On binaural headphones (hrtfActive == true), preserve full 360-degree front/back Z.
	// On non-HRTF stereo speakers (hrtfActive == false), fold lower-screen (+Z) into the front
	// hemisphere (-Z) with a small forward bias so lower-screen sounds receive the exact same
	// wide lateral stereo panning as upper-screen sounds (avoiding OpenAL Soft's asymmetric
	// front-only ScaleAzimuthFront widening).
	const float horiz = deltaX - deltaY;
	const float vert = deltaX + deltaY;
	outX = horiz * 0.90F;
	if (hrtfActive) {
		outZ = vert * 0.50F;
	} else {
		constexpr float kMinFrontZ = 0.35F;
		outZ = -std::max(kMinFrontZ, std::fabs(vert) * 0.50F);
	}
	const float horizontalDist = std::hypot(outX, outZ);
	outY = -0.45F / (1.0F + 0.50F * horizontalDist);
}

OpenAlReverbSendParams ComputeOpenAlReverbSendParams(float tileDist, bool use3DSpatial, bool isOccluded)
{
	OpenAlReverbSendParams params {};
	if (!std::isfinite(tileDist) || tileDist < 0.0F)
		tileDist = 0.0F;

	if (!use3DSpatial) {
		// 2D / player-centered reverb-eligible SFX: keep crisp and dry-dominant.
		params.wetGain = 0.28F;
		params.wetGainHf = 0.90F;
	} else {
		// Strictly monotonic distance curve over [0, 15] tiles:
		// Close/melee (0-3 tiles) stays crisp & dry-dominant (0.22..0.34), while mid/far
		// (4-15 tiles) smoothly increases wet send ratio (0.51 at 6 tiles, 0.88 at 12 tiles,
		// 1.00 at 15+ tiles) for realistic dungeon spatial depth without washing out melee.
		constexpr float kMaxReverbRampTiles = 15.0F;
		const float t = clamp(tileDist / kMaxReverbRampTiles, 0.0F, 1.0F);
		const float curved = 0.45F * t + 0.55F * t * t * (3.0F - 2.0F * t);
		params.wetGain = 0.22F + 0.78F * curved;
		params.wetGainHf = 1.00F - 0.22F * t;
	}

	if (isOccluded) {
		params.wetGain *= 0.85F;
		params.wetGainHf *= 0.55F;
	}

	params.wetGain = std::isfinite(params.wetGain) ? clamp(params.wetGain, 0.0F, 1.0F) : 0.0F;
	params.wetGainHf = std::isfinite(params.wetGainHf) ? clamp(params.wetGainHf, 0.0F, 1.0F) : 1.0F;
	return params;
}

OpenAlDiagnostics GetOpenAlDiagnostics()
{
	OpenAlDiagnostics out;
	out.decodeCount = gDiag.decodeCount.load(std::memory_order_relaxed);
	out.alGenBuffersCount = gDiag.alGenBuffersCount.load(std::memory_order_relaxed);
	out.alBufferBytesUploaded = gDiag.alBufferBytesUploaded.load(std::memory_order_relaxed);
	out.alMonoBuffersCreated = gDiag.alMonoBuffersCreated.load(std::memory_order_relaxed);
	out.alStereoBuffersCreated = gDiag.alStereoBuffersCreated.load(std::memory_order_relaxed);
	out.alStreamOpenCount = gDiag.alStreamOpenCount.load(std::memory_order_relaxed);
	out.alStreamBuffersCreated = gDiag.alStreamBuffersCreated.load(std::memory_order_relaxed);
	out.alStreamBuffersDeleted = gDiag.alStreamBuffersDeleted.load(std::memory_order_relaxed);
	out.alStreamRefillCount = gDiag.alStreamRefillCount.load(std::memory_order_relaxed);
	out.alGenSourcesCount = gDiag.alGenSourcesCount.load(std::memory_order_relaxed);
	out.alGenFiltersCount = gDiag.alGenFiltersCount.load(std::memory_order_relaxed);
	out.alGenFiltersFailCount = gDiag.alGenFiltersFailCount.load(std::memory_order_relaxed);
	out.alDirectFiltersCount = gDiag.alDirectFiltersCount.load(std::memory_order_relaxed);
	out.alDirectFiltersFailCount = gDiag.alDirectFiltersFailCount.load(std::memory_order_relaxed);
	out.alOutOfMemoryCount = gDiag.alOutOfMemoryCount.load(std::memory_order_relaxed);
	out.aulibFallbackCount = gDiag.aulibFallbackCount.load(std::memory_order_relaxed);
	out.voicePoolCapacity = gDiag.voicePoolCapacity.load(std::memory_order_relaxed);
	out.voiceAcquireCount = gDiag.voiceAcquireCount.load(std::memory_order_relaxed);
	out.voiceReclaimCount = gDiag.voiceReclaimCount.load(std::memory_order_relaxed);
	out.voiceStealCount = gDiag.voiceStealCount.load(std::memory_order_relaxed);
	out.voiceAcquireFailCount = gDiag.voiceAcquireFailCount.load(std::memory_order_relaxed);
	out.loggedErrorCount = gDiag.loggedErrorCount.load(std::memory_order_relaxed);
	out.loggedThrottledCount = gDiag.loggedThrottledCount.load(std::memory_order_relaxed);
	return out;
}

void ResetOpenAlDiagnostics()
{
	gDiag.decodeCount.store(0, std::memory_order_relaxed);
	gDiag.alGenBuffersCount.store(0, std::memory_order_relaxed);
	gDiag.alBufferBytesUploaded.store(0, std::memory_order_relaxed);
	gDiag.alMonoBuffersCreated.store(0, std::memory_order_relaxed);
	gDiag.alStereoBuffersCreated.store(0, std::memory_order_relaxed);
	gDiag.alStreamOpenCount.store(0, std::memory_order_relaxed);
	gDiag.alStreamBuffersCreated.store(0, std::memory_order_relaxed);
	gDiag.alStreamBuffersDeleted.store(0, std::memory_order_relaxed);
	gDiag.alStreamRefillCount.store(0, std::memory_order_relaxed);
	gDiag.alGenSourcesCount.store(0, std::memory_order_relaxed);
	gDiag.alGenFiltersCount.store(0, std::memory_order_relaxed);
	gDiag.alGenFiltersFailCount.store(0, std::memory_order_relaxed);
	gDiag.alDirectFiltersCount.store(0, std::memory_order_relaxed);
	gDiag.alDirectFiltersFailCount.store(0, std::memory_order_relaxed);
	gDiag.alOutOfMemoryCount.store(0, std::memory_order_relaxed);
	gDiag.aulibFallbackCount.store(0, std::memory_order_relaxed);
	gDiag.voiceAcquireCount.store(0, std::memory_order_relaxed);
	gDiag.voiceReclaimCount.store(0, std::memory_order_relaxed);
	gDiag.voiceStealCount.store(0, std::memory_order_relaxed);
	gDiag.voiceAcquireFailCount.store(0, std::memory_order_relaxed);
	gDiag.loggedErrorCount.store(0, std::memory_order_relaxed);
	gDiag.loggedThrottledCount.store(0, std::memory_order_relaxed);
}

bool InitOpenAlVoicePool(std::size_t targetPoolSize)
{
	DeinitOpenAlVoicePool();

	ALCcontext *ctx = alcGetCurrentContext();
	if (!IsOpenAlActive() || ctx == nullptr || targetPoolSize == 0) {
		gDiag.voicePoolCapacity.store(0, std::memory_order_relaxed);
		return false;
	}

	ALCdevice *dev = alcGetContextsDevice(ctx);
	auto runtime = std::make_shared<OpenAlRuntime>();
	runtime->hasEfx = (dev != nullptr && alcIsExtensionPresent(dev, "ALC_EXT_EFX") == ALC_TRUE);
	runtime->hasDirectChannelsRemix = (alIsExtensionPresent("AL_SOFT_direct_channels_remix") == AL_TRUE);
	runtime->hasSourceSpatialize = (alIsExtensionPresent("AL_SOFT_source_spatialize") == AL_TRUE);
	runtime->hasSourceResampler = (alIsExtensionPresent("AL_SOFT_source_resampler") == AL_TRUE);
	runtime->hasDeferredUpdates = (alIsExtensionPresent("AL_SOFT_deferred_updates") == AL_TRUE);
	runtime->hasSourceRadius = (alIsExtensionPresent("AL_EXT_SOURCE_RADIUS") == AL_TRUE);
	if (alIsExtensionPresent("AL_EXT_MCFORMATS") == AL_TRUE) {
		alGetError();
		const ALenum quadFmt = alGetEnumValue("AL_FORMAT_QUAD16");
		if (alGetError() == AL_NO_ERROR && quadFmt != 0 && quadFmt != AL_NONE) {
			runtime->quad16Format = quadFmt;
			runtime->hasQuadFormat = true;
		}
	}

	ALint bestResampler = -1;
	if (runtime->hasSourceResampler) {
		const ALint numResamplers = alGetInteger(AL_NUM_RESAMPLERS_SOFT);
		if (numResamplers > 0) {
			bestResampler = numResamplers - 1;
		}
	}

	runtime->voices.reserve(targetPoolSize);
	for (std::size_t i = 0; i < targetPoolSize; ++i) {
		gDiag.alGenSourcesCount.fetch_add(1, std::memory_order_relaxed);

#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
		bool simulatedFailure = false;
		{
			auto &fault = GetTestFaultState();
			std::lock_guard<std::mutex> lock(fault.mutex);
			if (fault.cfg.failGenSourcesAfter >= 0 && fault.genSourcesSuccessCount >= fault.cfg.failGenSourcesAfter) {
				simulatedFailure = true;
			} else {
				fault.genSourcesSuccessCount++;
			}
		}
		if (simulatedFailure) {
			gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
			LogOpenAlErrorThrottled("alGenSources", AL_OUT_OF_MEMORY, "simulated OpenAL voice pool source allocation failure");
			break;
		}
#endif

		alGetError();
		ALuint source = 0;
		alGenSources(1, &source);
		const ALenum err = alGetError();
		if (err != AL_NO_ERROR || source == 0) {
			const ALenum effectiveErr = (err != AL_NO_ERROR) ? err : AL_OUT_OF_MEMORY;
			if (effectiveErr == AL_OUT_OF_MEMORY) {
				gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
			}
			LogOpenAlErrorThrottled("alGenSources", effectiveErr, "stopped expanding OpenAL voice pool");
			if (source != 0)
				alDeleteSources(1, &source);
			break;
		}

		alSourcef(source, AL_PITCH, 1.0F);
		alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
		alSourcef(source, AL_ROLLOFF_FACTOR, 0.0F);
		if (runtime->hasSourceRadius) {
			alSourcef(source, AL_SOURCE_RADIUS, 0.0F);
		}
		alSource3f(source, AL_POSITION, 0.0F, 0.0F, 0.0F);
		alSource3f(source, AL_VELOCITY, 0.0F, 0.0F, 0.0F);
		if (runtime->hasDirectChannelsRemix) {
			alSourcei(source, AL_DIRECT_CHANNELS_SOFT, AL_REMIX_UNMATCHED_SOFT);
		}
		if (runtime->hasSourceSpatialize) {
			alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
		}
		if (bestResampler >= 0) {
			alSourcei(source, AL_SOURCE_RESAMPLER_SOFT, bestResampler);
		}
		const ALenum cfgErr = alGetError();
		if (cfgErr != AL_NO_ERROR) {
			LogOpenAlErrorThrottled("alSourceConfigure", cfgErr, "error configuring pooled OpenAL source");
		}

		ALuint sendFilter = 0;
		ALuint directFilter = 0;
		if (runtime->hasEfx) {
			gDiag.alGenFiltersCount.fetch_add(1, std::memory_order_relaxed);
			bool simulatedFilterFail = false;
#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
			{
				auto &fault = GetTestFaultState();
				std::lock_guard<std::mutex> lock(fault.mutex);
				if (fault.cfg.failGenFiltersAfter >= 0 && fault.genFiltersSuccessCount >= fault.cfg.failGenFiltersAfter) {
					simulatedFilterFail = true;
				} else {
					fault.genFiltersSuccessCount++;
				}
			}
#endif
			if (simulatedFilterFail) {
				gDiag.alGenFiltersFailCount.fetch_add(1, std::memory_order_relaxed);
				gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
				LogOpenAlErrorThrottled("alGenFilters(voiceSend)", AL_OUT_OF_MEMORY, "simulated per-voice reverb send filter allocation failure");
			} else {
				alGetError();
				alGenFilters(1, &sendFilter);
				const ALenum fErr = alGetError();
				if (fErr == AL_NO_ERROR && sendFilter != 0) {
					alFilteri(sendFilter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
					alFilterf(sendFilter, AL_LOWPASS_GAIN, 1.0F);
					alFilterf(sendFilter, AL_LOWPASS_GAINHF, 1.0F);
					const ALenum fCfgErr = alGetError();
					if (fCfgErr != AL_NO_ERROR) {
						gDiag.alGenFiltersFailCount.fetch_add(1, std::memory_order_relaxed);
						LogOpenAlErrorThrottled("alFilteri(voiceSend)", fCfgErr, "failed configuring per-voice reverb send filter");
						alDeleteFilters(1, &sendFilter);
						sendFilter = 0;
					}
				} else {
					const ALenum effectiveFErr = (fErr != AL_NO_ERROR) ? fErr : AL_OUT_OF_MEMORY;
					gDiag.alGenFiltersFailCount.fetch_add(1, std::memory_order_relaxed);
					if (effectiveFErr == AL_OUT_OF_MEMORY) {
						gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
					}
					LogOpenAlErrorThrottled("alGenFilters(voiceSend)", effectiveFErr, "per-voice reverb send filter unavailable; degrading cleanly");
					if (sendFilter != 0) {
						alDeleteFilters(1, &sendFilter);
						sendFilter = 0;
					}
				}
			}

			gDiag.alDirectFiltersCount.fetch_add(1, std::memory_order_relaxed);
			bool simulatedDirectFilterFail = false;
#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
			{
				auto &fault = GetTestFaultState();
				std::lock_guard<std::mutex> lock(fault.mutex);
				if (fault.cfg.failGenDirectFiltersAfter >= 0 && fault.genDirectFiltersSuccessCount >= fault.cfg.failGenDirectFiltersAfter) {
					simulatedDirectFilterFail = true;
				} else {
					fault.genDirectFiltersSuccessCount++;
				}
			}
#endif
			if (simulatedDirectFilterFail) {
				gDiag.alDirectFiltersFailCount.fetch_add(1, std::memory_order_relaxed);
				gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
				LogOpenAlErrorThrottled("alGenFilters(voiceDirect)", AL_OUT_OF_MEMORY, "simulated per-voice direct low-pass filter allocation failure");
			} else {
				alGetError();
				alGenFilters(1, &directFilter);
				const ALenum dfErr = alGetError();
				if (dfErr == AL_NO_ERROR && directFilter != 0) {
					alFilteri(directFilter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
					alFilterf(directFilter, AL_LOWPASS_GAIN, 1.0F);
					alFilterf(directFilter, AL_LOWPASS_GAINHF, 1.0F);
					const ALenum dfCfgErr = alGetError();
					if (dfCfgErr != AL_NO_ERROR) {
						gDiag.alDirectFiltersFailCount.fetch_add(1, std::memory_order_relaxed);
						LogOpenAlErrorThrottled("alFilteri(voiceDirect)", dfCfgErr, "failed configuring per-voice direct low-pass filter");
						alDeleteFilters(1, &directFilter);
						directFilter = 0;
					}
				} else {
					const ALenum effectiveDFErr = (dfErr != AL_NO_ERROR) ? dfErr : AL_OUT_OF_MEMORY;
					gDiag.alDirectFiltersFailCount.fetch_add(1, std::memory_order_relaxed);
					if (effectiveDFErr == AL_OUT_OF_MEMORY) {
						gDiag.alOutOfMemoryCount.fetch_add(1, std::memory_order_relaxed);
					}
					LogOpenAlErrorThrottled("alGenFilters(voiceDirect)", effectiveDFErr, "per-voice direct low-pass filter unavailable; degrading cleanly");
					if (directFilter != 0) {
						alDeleteFilters(1, &directFilter);
						directFilter = 0;
					}
				}
			}
		}

		PooledVoice voice;
		voice.sourceId = source;
		voice.sendFilterId = sendFilter;
		voice.directFilterId = directFilter;
		runtime->voices.push_back(voice);
	}

	if (runtime->voices.empty()) {
		gDiag.voicePoolCapacity.store(0, std::memory_order_relaxed);
		return false;
	}

	runtime->active.store(true, std::memory_order_release);
	gDiag.voicePoolCapacity.store(runtime->voices.size(), std::memory_order_relaxed);

	{
		auto &holder = GetRuntimeHolder();
		std::lock_guard<std::mutex> lock(holder.mutex);
		holder.activeRuntime = std::move(runtime);
	}

	return true;
}

void DeinitOpenAlVoicePool()
{
	std::shared_ptr<OpenAlRuntime> runtime;
	{
		auto &holder = GetRuntimeHolder();
		std::lock_guard<std::mutex> lock(holder.mutex);
		runtime = std::move(holder.activeRuntime);
	}

	gDiag.voicePoolCapacity.store(0, std::memory_order_relaxed);

	if (runtime == nullptr)
		return;

	// Stop and join the stream pump thread OUTSIDE runtime->mutex to prevent deadlocks.
	std::thread pumpThread;
	{
		std::lock_guard<std::mutex> lock(runtime->mutex);
		runtime->active.store(false, std::memory_order_release);
		runtime->stopStreamPump = true;
		pumpThread = std::move(runtime->streamPumpThread);
	}
	runtime->streamPumpCv.notify_all();
	if (pumpThread.joinable()) {
		pumpThread.join();
	}

	std::lock_guard<std::mutex> lock(runtime->mutex);

	const bool hasContext = IsOpenAlActive() && (alcGetCurrentContext() != nullptr);

	for (auto &voice : runtime->voices) {
		if (voice.owner != nullptr) {
			SoundSample *owner = voice.owner;
			voice.owner = nullptr;
			owner->al_voice_slot_ = SoundSample::kInvalidVoiceSlot;
			owner->spatial_tracked_ = false;
		}
		if (voice.sourceId != 0) {
			if (hasContext) {
				alGetError();
				alSourceStop(voice.sourceId);
				alSourcei(voice.sourceId, AL_LOOPING, AL_FALSE);
				if (voice.isStreaming) {
					UnqueueAllSourceBuffers(voice.sourceId);
				}
				alSourcei(voice.sourceId, AL_BUFFER, 0);
				DetachOpenAlSourceEfx(voice.sourceId, runtime->hasEfx);
				alDeleteSources(1, &voice.sourceId);
				const ALenum err = alGetError();
				if (err != AL_NO_ERROR) {
					LogOpenAlErrorThrottled("alDeleteSources", err, "error deleting pooled OpenAL source during teardown");
				}
			}
			voice.sourceId = 0;
		}
		if (voice.sendFilterId != 0) {
			if (hasContext) {
				alGetError();
				alDeleteFilters(1, &voice.sendFilterId);
				const ALenum fErr = alGetError();
				if (fErr != AL_NO_ERROR) {
					LogOpenAlErrorThrottled("alDeleteFilters(voiceSend)", fErr, "error deleting per-voice reverb send filter during teardown");
				}
			}
			voice.sendFilterId = 0;
		}
		if (voice.directFilterId != 0) {
			if (hasContext) {
				alGetError();
				alDeleteFilters(1, &voice.directFilterId);
				const ALenum dfErr = alGetError();
				if (dfErr != AL_NO_ERROR) {
					LogOpenAlErrorThrottled("alDeleteFilters(voiceDirect)", dfErr, "error deleting per-voice direct low-pass filter during teardown");
				}
			}
			voice.directFilterId = 0;
		}
		voice.attachedBuffer = 0;
		voice.isStreaming = false;
		voice.inUse = false;
	}
	runtime->voices.clear();

	for (SoundSample *sample : runtime->trackedSpatialSamples) {
		if (sample != nullptr) {
			sample->spatial_tracked_ = false;
		}
	}
	runtime->trackedSpatialSamples.clear();
	runtime->activeStreamingSamples.clear();

	for (OpenAlBuffer *buf : runtime->liveBuffers) {
		if (buf == nullptr)
			continue;
		if (hasContext) {
			alGetError();
			if (buf->monoId != 0)
				alDeleteBuffers(1, &buf->monoId);
			if (buf->stereoId != 0 && buf->stereoId != buf->monoId)
				alDeleteBuffers(1, &buf->stereoId);
			if (buf->quadId != 0 && buf->quadId != buf->monoId && buf->quadId != buf->stereoId)
				alDeleteBuffers(1, &buf->quadId);
			const ALenum err = alGetError();
			if (err != AL_NO_ERROR) {
				LogOpenAlErrorThrottled("alDeleteBuffers", err, "error deleting OpenAL buffer during teardown");
			}
		}
		buf->monoId = 0;
		buf->stereoId = 0;
		buf->quadId = 0;
	}
	runtime->liveBuffers.clear();

	for (OpenAlStream *st : runtime->liveStreams) {
		if (st == nullptr)
			continue;
		st->DeleteBuffersLocked(hasContext);
	}
	runtime->liveStreams.clear();
}

void RefreshOpenAlActiveVoicesReverb()
{
	auto runtime = GetActiveOpenAlRuntime();
	if (runtime == nullptr || !IsOpenAlActive())
		return;

	std::lock_guard<std::mutex> lock(runtime->mutex);
	if (!runtime->active.load(std::memory_order_acquire))
		return;

	const bool reverbEnabled = (*sgOptions.Audio.efxReverb != ReverbLevel::Off);
	for (auto &voice : runtime->voices) {
		if (!voice.inUse || voice.sourceId == 0)
			continue;
		float wetGain = 0.0F;
		float wetGainHf = 1.0F;
		ApplyOpenAlSourceEfx(
		    voice.sourceId,
		    voice.sendFilterId,
		    voice.directFilterId,
		    voice.lastUse3DSpatial,
		    voice.lastTileDist,
		    voice.lastApplyReverb,
		    voice.lastOccluded,
		    voice.directLowPassEnabled,
		    voice.directLowPassGain,
		    voice.directLowPassGainHf,
		    &wetGain,
		    &wetGainHf);
		if (voice.owner != nullptr) {
			voice.owner->spatial_last_reverb_attached_ = voice.lastApplyReverb && reverbEnabled;
			voice.owner->spatial_last_wet_gain_ = wetGain;
			voice.owner->spatial_last_wet_gain_hf_ = wetGainHf;
		}
	}
}

void RefreshOpenAlActiveVoicesGain()
{
	auto runtime = GetActiveOpenAlRuntime();
	if (runtime == nullptr || !IsOpenAlActive())
		return;

	std::lock_guard<std::mutex> lock(runtime->mutex);
	if (!runtime->active.load(std::memory_order_acquire))
		return;

	if (runtime->hasDeferredUpdates)
		alDeferUpdatesSOFT();

	for (auto &voice : runtime->voices) {
		if (!voice.inUse || voice.sourceId == 0)
			continue;
		if (voice.owner != nullptr) {
			voice.owner->ApplyGainLocked(*runtime);
		} else if (!sound_is_window_focused()) {
			alSourcef(voice.sourceId, AL_GAIN, 0.0F);
		}
	}

	if (runtime->hasDeferredUpdates)
		alProcessUpdatesSOFT();
}

void RefreshOpenAlWeatherLoopRouting()
{
	auto runtime = GetActiveOpenAlRuntime();
	if (runtime == nullptr || !IsOpenAlActive())
		return;

	std::lock_guard<std::mutex> lock(runtime->mutex);
	if (!runtime->active.load(std::memory_order_acquire))
		return;

	const bool surroundActive = IsOpenAlMultichannelSurroundActive();
	const bool hrtfActive = IsOpenAlHrtfActive();

	for (auto &voice : runtime->voices) {
		if (!voice.inUse || voice.sourceId == 0 || voice.owner == nullptr)
			continue;
		SoundSample *owner = voice.owner;
		if (!owner->surround_weather_loop_)
			continue;

		const ALuint source = voice.sourceId;
		ALint state = AL_STOPPED;
		alGetSourcei(source, AL_SOURCE_STATE, &state);
		if (state != AL_PLAYING && state != AL_PAUSED)
			continue;

		if (owner->al_buffer_ != nullptr && !voice.isStreaming) {
			const bool wantQuad = runtime->hasQuadFormat && owner->al_buffer_->quadId != 0 && (surroundActive || hrtfActive);
			const ALuint targetBuf = wantQuad ? owner->al_buffer_->quadId : owner->al_buffer_->Direct2DId();
			const bool hasStereoDirect = (!wantQuad && owner->al_buffer_->stereoId != 0 && targetBuf == owner->al_buffer_->stereoId);

			if (voice.attachedBuffer != targetBuf) {
				ALint sampleOffset = 0;
				alGetSourcei(source, AL_SAMPLE_OFFSET, &sampleOffset);
				alSourceStop(source);
				alSourcei(source, AL_BUFFER, static_cast<ALint>(targetBuf));
				voice.attachedBuffer = targetBuf;
				if (runtime->hasDirectChannelsRemix) {
					const ALint directMode = wantQuad
					    ? (surroundActive ? AL_REMIX_UNMATCHED_SOFT : AL_FALSE)
					    : (hasStereoDirect ? AL_REMIX_UNMATCHED_SOFT : AL_FALSE);
					alSourcei(source, AL_DIRECT_CHANNELS_SOFT, directMode);
				}
				if (runtime->hasSourceSpatialize) {
					alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
				}
				const ALint clampedOffset = ClampSampleOffsetForBuffer(targetBuf, sampleOffset);
				if (clampedOffset > 0) {
					alGetError();
					alSourcei(source, AL_SAMPLE_OFFSET, clampedOffset);
					alGetError();
				}
				if (state == AL_PLAYING) {
					alSourcePlay(source);
				} else {
					if (runtime->hasDeferredUpdates)
						alDeferUpdatesSOFT();
					alSourcePlay(source);
					alSourcePause(source);
					if (runtime->hasDeferredUpdates)
						alProcessUpdatesSOFT();
				}
			} else if (wantQuad && runtime->hasDirectChannelsRemix) {
				alSourcei(source, AL_DIRECT_CHANNELS_SOFT, surroundActive ? AL_REMIX_UNMATCHED_SOFT : AL_FALSE);
			}
		} else if (owner->al_stream_ != nullptr && voice.isStreaming) {
			auto &stream = *owner->al_stream_;
			const bool wantQuad = runtime->hasQuadFormat && stream.hasQuadCursors && (surroundActive || hrtfActive);
			if (stream.activeQuadMode != wantQuad) {
				ALint queuedOffset = 0;
				alGetSourcei(source, AL_SAMPLE_OFFSET, &queuedOffset);
				const std::uint64_t resumeFrame = stream.baseFrameOffset + stream.completedFrames + static_cast<std::uint64_t>(std::max<ALint>(0, queuedOffset));
				alGetError();
				alSourceStop(source);
				UnqueueAllSourceBuffers(source);
				alSourcei(source, AL_BUFFER, 0);

				stream.activeQuadMode = wantQuad;
				const std::uint64_t targetFrame = (stream.totalFrames > 0) ? (resumeFrame % stream.totalFrames) : 0ULL;
				stream.SeekDecoderToFrame(targetFrame);
				if (wantQuad) {
					stream.SeekQuadCursorsToFrame(targetFrame);
				}
				stream.baseFrameOffset = targetFrame;
				stream.completedFrames = 0;
				stream.reachedEof = false;
				stream.bufferFrameCounts.fill(0);

				if (runtime->hasDirectChannelsRemix) {
					const ALint directMode = wantQuad
					    ? (surroundActive ? AL_REMIX_UNMATCHED_SOFT : AL_FALSE)
					    : AL_REMIX_UNMATCHED_SOFT;
					alSourcei(source, AL_DIRECT_CHANNELS_SOFT, directMode);
				}
				if (runtime->hasSourceSpatialize) {
					alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
				}

				for (std::size_t i = 0; i < kStreamBufferCount; ++i) {
					if (stream.reachedEof)
						break;
					const std::uint64_t framesRead = stream.UploadNextChunkToBuffer(stream.bufferIds[i], runtime->quad16Format);
					if (framesRead == 0)
						break;
					alSourceQueueBuffers(source, 1, &stream.bufferIds[i]);
					stream.bufferFrameCounts[i] = framesRead;
				}
				if (state == AL_PLAYING) {
					alSourcePlay(source);
				} else {
					if (runtime->hasDeferredUpdates)
						alDeferUpdatesSOFT();
					alSourcePlay(source);
					alSourcePause(source);
					if (runtime->hasDeferredUpdates)
						alProcessUpdatesSOFT();
				}
				alGetError();
			} else if (wantQuad && runtime->hasDirectChannelsRemix) {
				alSourcei(source, AL_DIRECT_CHANNELS_SOFT, surroundActive ? AL_REMIX_UNMATCHED_SOFT : AL_FALSE);
			}
		}
	}
}

void PumpOpenAlStreams()
{
	auto runtime = GetActiveOpenAlRuntime();
	if (runtime == nullptr || !IsOpenAlActive())
		return;

	std::lock_guard<std::mutex> lock(runtime->mutex);
	if (!runtime->active.load(std::memory_order_acquire) || runtime->activeStreamingSamples.empty())
		return;

	PumpTrackedPointers(runtime->activeStreamingSamples, [&runtime](SoundSample *sample) {
		return sample->RefillOpenAlStreamLocked(*runtime);
	});
}

bool IsOpenAlVoicePoolReady()
{
	return GetActiveOpenAlRuntime() != nullptr;
}

std::size_t GetOpenAlVoicePoolSize()
{
	return static_cast<std::size_t>(gDiag.voicePoolCapacity.load(std::memory_order_relaxed));
}

bool SoundSample::IsLoaded() const
{
	return (al_buffer_ != nullptr && al_buffer_->IsValid())
	    || (al_stream_ != nullptr && al_stream_->IsValid())
	    || stream_ != nullptr;
}

bool SoundSample::IsOpenAlBacked() const
{
	return (al_buffer_ != nullptr && al_buffer_->IsValid())
	    || (al_stream_ != nullptr && al_stream_->IsValid());
}

bool SoundSample::IsOpenAlStreaming() const
{
	return al_stream_ != nullptr && al_stream_->IsValid();
}

const void *SoundSample::GetThrottleKey() const
{
	if (al_buffer_ != nullptr)
		return al_buffer_.get();
	if (al_stream_ != nullptr)
		return al_stream_.get();
	if (file_data_ != nullptr)
		return file_data_.get();
	return this;
}

SoundSample::SoundSample(SoundSample &&other) noexcept
{
	std::shared_ptr<OpenAlRuntime> rt = other.al_runtime_;
	std::unique_lock<std::mutex> lock;
	if (rt != nullptr) {
		lock = std::unique_lock<std::mutex>(rt->mutex);
	}

	al_buffer_ = std::move(other.al_buffer_);
	al_stream_ = std::move(other.al_stream_);
	al_runtime_ = std::move(other.al_runtime_);
	voice_priority_ = other.voice_priority_;
	surround_weather_loop_ = std::exchange(other.surround_weather_loop_, false);
	pending_seek_ms_ = std::exchange(other.pending_seek_ms_, std::nullopt);
	saved_gain_ = other.saved_gain_;
	fade_scale_ = other.fade_scale_;
	muted_ = other.muted_;
	direct_lowpass_enabled_ = std::exchange(other.direct_lowpass_enabled_, false);
	direct_lowpass_gain_ = std::exchange(other.direct_lowpass_gain_, 1.0F);
	direct_lowpass_gainhf_ = std::exchange(other.direct_lowpass_gainhf_, 1.0F);
	spatial_world_x_ = other.spatial_world_x_;
	spatial_world_y_ = other.spatial_world_y_;
	spatial_user_volume_ = other.spatial_user_volume_;
	spatial_apply_reverb_ = other.spatial_apply_reverb_;
	spatial_last_occluded_ = other.spatial_last_occluded_;
	spatial_last_reverb_attached_ = other.spatial_last_reverb_attached_;
	spatial_last_wet_gain_ = other.spatial_last_wet_gain_;
	spatial_last_wet_gain_hf_ = other.spatial_last_wet_gain_hf_;
	file_data_ = std::move(other.file_data_);
	file_data_size_ = std::exchange(other.file_data_size_, 0);
	file_path_ = std::move(other.file_path_);
	isMp3_ = other.isMp3_;
	stream_ = std::move(other.stream_);

	if (rt != nullptr) {
		al_voice_slot_ = std::exchange(other.al_voice_slot_, kInvalidVoiceSlot);
		if (al_voice_slot_ != kInvalidVoiceSlot && al_voice_slot_ < rt->voices.size()
		    && rt->voices[al_voice_slot_].owner == &other) {
			rt->voices[al_voice_slot_].owner = this;
		} else {
			al_voice_slot_ = kInvalidVoiceSlot;
		}
		spatial_tracked_ = std::exchange(other.spatial_tracked_, false);
		if (spatial_tracked_) {
			ReplaceTrackedPointer(rt->trackedSpatialSamples, &other, this);
		} else {
			UnregisterTrackedSpatialSampleLocked(*rt, &other);
		}
		ReplaceTrackedPointer(rt->activeStreamingSamples, &other, this);
	} else {
		al_voice_slot_ = kInvalidVoiceSlot;
		spatial_tracked_ = false;
		other.al_voice_slot_ = kInvalidVoiceSlot;
		other.spatial_tracked_ = false;
	}
}

SoundSample &SoundSample::operator=(SoundSample &&other) noexcept
{
	if (this == &other)
		return *this;

	Release();

	std::shared_ptr<OpenAlRuntime> rt = other.al_runtime_;
	std::unique_lock<std::mutex> lock;
	if (rt != nullptr) {
		lock = std::unique_lock<std::mutex>(rt->mutex);
	}

	al_buffer_ = std::move(other.al_buffer_);
	al_stream_ = std::move(other.al_stream_);
	al_runtime_ = std::move(other.al_runtime_);
	voice_priority_ = other.voice_priority_;
	surround_weather_loop_ = std::exchange(other.surround_weather_loop_, false);
	pending_seek_ms_ = std::exchange(other.pending_seek_ms_, std::nullopt);
	saved_gain_ = other.saved_gain_;
	fade_scale_ = other.fade_scale_;
	muted_ = other.muted_;
	direct_lowpass_enabled_ = std::exchange(other.direct_lowpass_enabled_, false);
	direct_lowpass_gain_ = std::exchange(other.direct_lowpass_gain_, 1.0F);
	direct_lowpass_gainhf_ = std::exchange(other.direct_lowpass_gainhf_, 1.0F);
	spatial_world_x_ = other.spatial_world_x_;
	spatial_world_y_ = other.spatial_world_y_;
	spatial_user_volume_ = other.spatial_user_volume_;
	spatial_apply_reverb_ = other.spatial_apply_reverb_;
	spatial_last_occluded_ = other.spatial_last_occluded_;
	spatial_last_reverb_attached_ = other.spatial_last_reverb_attached_;
	spatial_last_wet_gain_ = other.spatial_last_wet_gain_;
	spatial_last_wet_gain_hf_ = other.spatial_last_wet_gain_hf_;
	file_data_ = std::move(other.file_data_);
	file_data_size_ = std::exchange(other.file_data_size_, 0);
	file_path_ = std::move(other.file_path_);
	isMp3_ = other.isMp3_;
	stream_ = std::move(other.stream_);

	if (rt != nullptr) {
		al_voice_slot_ = std::exchange(other.al_voice_slot_, kInvalidVoiceSlot);
		if (al_voice_slot_ != kInvalidVoiceSlot && al_voice_slot_ < rt->voices.size()
		    && rt->voices[al_voice_slot_].owner == &other) {
			rt->voices[al_voice_slot_].owner = this;
		} else {
			al_voice_slot_ = kInvalidVoiceSlot;
		}
		spatial_tracked_ = std::exchange(other.spatial_tracked_, false);
		if (spatial_tracked_) {
			ReplaceTrackedPointer(rt->trackedSpatialSamples, &other, this);
		} else {
			UnregisterTrackedSpatialSampleLocked(*rt, &other);
		}
		ReplaceTrackedPointer(rt->activeStreamingSamples, &other, this);
	} else {
		al_voice_slot_ = kInvalidVoiceSlot;
		spatial_tracked_ = false;
		other.al_voice_slot_ = kInvalidVoiceSlot;
		other.spatial_tracked_ = false;
	}
	return *this;
}

SoundSample::~SoundSample()
{
	Release();
}

void SoundSample::UnregisterSpatialTrackingLocked(OpenAlRuntime &runtime)
{
	if (spatial_tracked_) {
		UnregisterTrackedSpatialSampleLocked(runtime, this);
		spatial_tracked_ = false;
	}
}

void SoundSample::UnregisterSpatialTracking()
{
	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (rt != nullptr) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		UnregisterSpatialTrackingLocked(*rt);
	} else {
		spatial_tracked_ = false;
	}
}

void SoundSample::ReleaseVoiceLocked(OpenAlRuntime &runtime, bool clearSpatialTracking)
{
	if (clearSpatialTracking) {
		UnregisterSpatialTrackingLocked(runtime);
	}
	UnregisterActiveStreamingSampleLocked(runtime, this);
	if (al_voice_slot_ != kInvalidVoiceSlot) {
		if (al_voice_slot_ < runtime.voices.size() && runtime.voices[al_voice_slot_].owner == this) {
			auto &voice = runtime.voices[al_voice_slot_];
			voice.owner = nullptr;
			ResetPooledSourceLocked(runtime, voice);
		}
		al_voice_slot_ = kInvalidVoiceSlot;
	}
}

void SoundSample::ReleaseVoice()
{
	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (rt != nullptr) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		ReleaseVoiceLocked(*rt, /*clearSpatialTracking=*/true);
	} else {
		al_voice_slot_ = kInvalidVoiceSlot;
		spatial_tracked_ = false;
	}
	al_runtime_ = nullptr;
}

void SoundSample::Release()
{
	// Always stop, unqueue streaming buffers, and detach any bound pooled voice BEFORE dropping buffer/stream refcounts.
	ReleaseVoice();
	al_buffer_ = nullptr;
	al_stream_ = nullptr;
	stream_ = nullptr;
	file_data_ = nullptr;
	file_data_size_ = 0;
	file_path_.clear();
	pending_seek_ms_ = std::nullopt;
	saved_gain_ = 1.0F;
	fade_scale_ = 1.0F;
	muted_ = false;
	direct_lowpass_enabled_ = false;
	direct_lowpass_gain_ = 1.0F;
	direct_lowpass_gainhf_ = 1.0F;
	surround_weather_loop_ = false;
}

bool SoundSample::IsPlaying()
{
	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (al_voice_slot_ != kInvalidVoiceSlot && rt != nullptr) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		if (!rt->active.load(std::memory_order_acquire) || !IsOpenAlActive()) {
			al_voice_slot_ = kInvalidVoiceSlot;
			spatial_tracked_ = false;
			return false;
		}
		if (al_voice_slot_ < rt->voices.size() && rt->voices[al_voice_slot_].owner == this) {
			if (al_stream_ != nullptr && rt->voices[al_voice_slot_].isStreaming) {
				if (RefillOpenAlStreamLocked(*rt)) {
					return true;
				}
				UnregisterActiveStreamingSampleLocked(*rt, this);
				return false;
			}
			ALint state = AL_STOPPED;
			alGetSourcei(rt->voices[al_voice_slot_].sourceId, AL_SOURCE_STATE, &state);
			if (state == AL_PLAYING) {
				return true;
			}
			// Reclaim finished pooled voice immediately.
			ReleaseVoiceLocked(*rt, /*clearSpatialTracking=*/true);
			return false;
		}
		UnregisterActiveStreamingSampleLocked(*rt, this);
		UnregisterSpatialTrackingLocked(*rt);
		al_voice_slot_ = kInvalidVoiceSlot;
		return false;
	}
	if (al_buffer_ != nullptr || al_stream_ != nullptr) {
		return false;
	}
	return stream_ && stream_->isPlaying();
}

bool SoundSample::PlayAulib(int numIterations)
{
	if (!stream_) {
		LogError(LogCategory::Audio, "Aulib::Stream::play (from SoundSample::Play): {}", SDL_GetError());
		return false;
	}
	if (muted_ || !sound_is_window_focused()) {
		stream_->mute();
	}
	if (!stream_->play(numIterations)) {
		LogError(LogCategory::Audio, "Aulib::Stream::play (from SoundSample::Play): {}", SDL_GetError());
		return false;
	}
	return true;
}

std::size_t OpenAlRuntime::AcquirePooledVoiceSlotLocked(
    OpenAlRuntime &rt,
    SoundSample *requester,
    std::size_t currentSlot,
    OpenAlVoicePriority priority,
    float logicalGain)
{
	constexpr std::size_t kInvalid = static_cast<std::size_t>(-1);
	std::size_t chosenSlot = kInvalid;

	// 1. Reuse already-owned voice if this sample is re-triggering.
	if (currentSlot != kInvalid && currentSlot < rt.voices.size()
	    && rt.voices[currentSlot].owner == requester) {
		chosenSlot = currentSlot;
		auto &voice = rt.voices[chosenSlot];
		voice.priority = priority;
		voice.effectiveGain = logicalGain;
		voice.playOrder = ++rt.nextPlayOrder;
		voice.inUse = true;
		gDiag.voiceAcquireCount.fetch_add(1, std::memory_order_relaxed);
		return chosenSlot;
	}

	// 2. Claim a free pooled voice.
	for (std::size_t i = 0; i < rt.voices.size(); ++i) {
		auto &voice = rt.voices[i];
		if (!voice.inUse) {
			voice.owner = requester;
			voice.priority = priority;
			voice.effectiveGain = logicalGain;
			voice.playOrder = ++rt.nextPlayOrder;
			voice.inUse = true;
			gDiag.voiceAcquireCount.fetch_add(1, std::memory_order_relaxed);
			return i;
		}
	}

	// 3. Reclaim any AL_STOPPED / AL_INITIAL pooled voice.
	for (std::size_t i = 0; i < rt.voices.size(); ++i) {
		auto &voice = rt.voices[i];
		ALint state = AL_STOPPED;
		alGetSourcei(voice.sourceId, AL_SOURCE_STATE, &state);
		if (state != AL_PLAYING) {
			if (voice.owner != nullptr) {
				SoundSample *oldOwner = voice.owner;
				voice.owner = nullptr;
				oldOwner->al_voice_slot_ = kInvalid;
				oldOwner->UnregisterSpatialTrackingLocked(rt);
				UnregisterActiveStreamingSampleLocked(rt, oldOwner);
			}
			ResetPooledSourceLocked(rt, voice);
			voice.owner = requester;
			voice.priority = priority;
			voice.effectiveGain = logicalGain;
			voice.playOrder = ++rt.nextPlayOrder;
			voice.inUse = true;
			gDiag.voiceAcquireCount.fetch_add(1, std::memory_order_relaxed);
			gDiag.voiceReclaimCount.fetch_add(1, std::memory_order_relaxed);
			return i;
		}
	}

	// 4. Priority-aware voice stealing: steal quietest (tie-broken by oldest) active OneShotSfx only.
	// HARD PROTECTION: Music and LoopingSfx voices are NEVER stolen.
	constexpr float kGainTieEpsilon = 1e-4F;
	std::size_t victimSlot = kInvalid;
	float victimGain = 0.0F;
	std::uint64_t victimOrder = 0;

	for (std::size_t i = 0; i < rt.voices.size(); ++i) {
		const auto &voice = rt.voices[i];
		if (voice.priority != OpenAlVoicePriority::OneShotSfx) {
			continue;
		}
		if (victimSlot == kInvalid
		    || voice.effectiveGain + kGainTieEpsilon < victimGain
		    || (std::fabs(voice.effectiveGain - victimGain) <= kGainTieEpsilon && voice.playOrder < victimOrder)) {
			victimSlot = i;
			victimGain = voice.effectiveGain;
			victimOrder = voice.playOrder;
		}
	}

	if (victimSlot == kInvalid) {
		gDiag.voiceAcquireFailCount.fetch_add(1, std::memory_order_relaxed);
		LogOpenAlErrorThrottled("AcquireVoice", AL_OUT_OF_MEMORY, "no stealable one-shot OpenAL voice available (all voices are protected music/looping SFX)");
		return kInvalid;
	}

	auto &voice = rt.voices[victimSlot];
	if (voice.owner != nullptr) {
		SoundSample *victim = voice.owner;
		voice.owner = nullptr;
		victim->al_voice_slot_ = kInvalid;
		victim->UnregisterSpatialTrackingLocked(rt);
		UnregisterActiveStreamingSampleLocked(rt, victim);
	}
	ResetPooledSourceLocked(rt, voice);
	voice.owner = requester;
	voice.priority = priority;
	voice.effectiveGain = logicalGain;
	voice.playOrder = ++rt.nextPlayOrder;
	voice.inUse = true;
	gDiag.voiceAcquireCount.fetch_add(1, std::memory_order_relaxed);
	gDiag.voiceStealCount.fetch_add(1, std::memory_order_relaxed);
	return victimSlot;
}

bool SoundSample::RefillOpenAlStreamLocked(OpenAlRuntime &runtime)
{
	if (al_stream_ == nullptr || !al_stream_->IsValid() || al_voice_slot_ == kInvalidVoiceSlot
	    || al_voice_slot_ >= runtime.voices.size() || runtime.voices[al_voice_slot_].owner != this
	    || !runtime.active.load(std::memory_order_acquire) || !IsOpenAlActive()) {
		return false;
	}

	auto &voice = runtime.voices[al_voice_slot_];
	const ALuint source = voice.sourceId;

	alGetError();
	ALint processed = 0;
	alGetSourcei(source, AL_BUFFERS_PROCESSED, &processed);
	const ALenum procErr = alGetError();
	if (procErr != AL_NO_ERROR) {
		LogOpenAlErrorThrottled("alGetSourcei(AL_BUFFERS_PROCESSED)", procErr, "failed querying processed OpenAL stream buffers");
		ReleaseVoiceLocked(runtime, /*clearSpatialTracking=*/true);
		return false;
	}

	while (processed > 0) {
		ALuint bufId = 0;
		alSourceUnqueueBuffers(source, 1, &bufId);
		const ALenum unqErr = alGetError();
		if (unqErr != AL_NO_ERROR) {
			LogOpenAlErrorThrottled("alSourceUnqueueBuffers", unqErr, "failed unqueueing OpenAL stream buffer");
			ReleaseVoiceLocked(runtime, /*clearSpatialTracking=*/true);
			return false;
		}
		processed--;

		const int slot = al_stream_->FindBufferSlot(bufId);
		if (slot >= 0) {
			al_stream_->completedFrames += al_stream_->bufferFrameCounts[static_cast<std::size_t>(slot)];
			al_stream_->bufferFrameCounts[static_cast<std::size_t>(slot)] = 0;
		}

		if (!al_stream_->reachedEof) {
			const std::uint64_t framesRead = al_stream_->UploadNextChunkToBuffer(bufId, runtime.quad16Format);
			if (framesRead > 0) {
				alSourceQueueBuffers(source, 1, &bufId);
				const ALenum qErr = alGetError();
				if (qErr != AL_NO_ERROR) {
					LogOpenAlErrorThrottled("alSourceQueueBuffers", qErr, "failed queueing refilled OpenAL stream buffer");
					ReleaseVoiceLocked(runtime, /*clearSpatialTracking=*/true);
					return false;
				}
				if (slot >= 0) {
					al_stream_->bufferFrameCounts[static_cast<std::size_t>(slot)] = framesRead;
				}
				gDiag.alStreamRefillCount.fetch_add(1, std::memory_order_relaxed);
			}
		}
	}

	ALint queued = 0;
	ALint state = AL_STOPPED;
	alGetSourcei(source, AL_BUFFERS_QUEUED, &queued);
	alGetSourcei(source, AL_SOURCE_STATE, &state);
	if (queued == 0 && al_stream_->reachedEof) {
		ReleaseVoiceLocked(runtime, /*clearSpatialTracking=*/true);
		return false;
	}
	if (queued > 0 && state != AL_PLAYING) {
		// Recover cleanly from any brief buffer underrun while stream still has queued chunks.
		alSourcePlay(source);
		const ALenum resumeErr = alGetError();
		if (resumeErr != AL_NO_ERROR) {
			LogOpenAlErrorThrottled("alSourcePlay(streamResume)", resumeErr, "failed resuming OpenAL stream after refill");
			ReleaseVoiceLocked(runtime, /*clearSpatialTracking=*/true);
			return false;
		}
	}

	return true;
}

bool SoundSample::PlayOpenAlStream(int numIterations, OpenAlVoicePriority priority)
{
	if (al_stream_ == nullptr)
		return false;

	std::shared_ptr<OpenAlRuntime> rt = al_stream_->runtime;
	if (rt == nullptr || !rt->active.load(std::memory_order_acquire) || !IsOpenAlActive()) {
		LogOpenAlErrorThrottled("SoundSample::PlayOpenAlStream", AL_INVALID_OPERATION, "OpenAL runtime inactive");
		return false;
	}

	if (al_runtime_ != nullptr && al_runtime_ != rt) {
		ReleaseVoice();
	}

	std::lock_guard<std::mutex> lock(rt->mutex);
	if (!rt->active.load(std::memory_order_acquire) || !al_stream_->IsValid() || rt->voices.empty()) {
		LogOpenAlErrorThrottled("SoundSample::PlayOpenAlStream", AL_INVALID_OPERATION, "OpenAL stream or voice pool invalidated");
		return false;
	}

	const float logicalGain = muted_ ? 0.0F : (saved_gain_ * fade_scale_);
	const std::size_t chosenSlot = OpenAlRuntime::AcquirePooledVoiceSlotLocked(*rt, this, al_voice_slot_, priority, logicalGain);
	if (chosenSlot == kInvalidVoiceSlot) {
		return false;
	}

	al_voice_slot_ = chosenSlot;
	al_runtime_ = rt;

	auto &voice = rt->voices[chosenSlot];
	const ALuint source = voice.sourceId;

	alGetError();
	alSourceStop(source);
	alSourcei(source, AL_LOOPING, AL_FALSE);
	if (voice.isStreaming) {
		UnqueueAllSourceBuffers(source);
	}
	alSourcei(source, AL_BUFFER, 0);
	voice.attachedBuffer = 0;
	voice.isStreaming = true;

	const bool surroundActive = IsOpenAlMultichannelSurroundActive();
	const bool hrtfActive = IsOpenAlHrtfActive();
	const bool useWeatherQuad = surround_weather_loop_
	    && rt->hasQuadFormat
	    && al_stream_->hasQuadCursors
	    && (surroundActive || hrtfActive);
	al_stream_->activeQuadMode = useWeatherQuad;

	alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
	if (rt->hasDirectChannelsRemix) {
		const ALint directMode = useWeatherQuad
		    ? (surroundActive ? AL_REMIX_UNMATCHED_SOFT : AL_FALSE)
		    : AL_REMIX_UNMATCHED_SOFT;
		alSourcei(source, AL_DIRECT_CHANNELS_SOFT, directMode);
	}
	if (rt->hasSourceSpatialize) {
		alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
	}
	if (rt->hasSourceRadius) {
		alSourcef(source, AL_SOURCE_RADIUS, 0.0F);
	}
	alSource3f(source, AL_POSITION, 0.0F, 0.0F, 0.0F);
	alSourcef(source, AL_PITCH, 1.0F);

	voice.lastTileDist = 0.0F;
	voice.lastUse3DSpatial = false;
	voice.lastApplyReverb = false;
	voice.lastOccluded = false;
	voice.directLowPassEnabled = direct_lowpass_enabled_;
	voice.directLowPassGain = direct_lowpass_gain_;
	voice.directLowPassGainHf = direct_lowpass_gainhf_;
	ApplyOpenAlSourceEfx(
	    source,
	    voice.sendFilterId,
	    voice.directFilterId,
	    /*use3DSpatial=*/false,
	    0.0F,
	    /*applyReverb=*/false,
	    /*isOccluded=*/false,
	    direct_lowpass_enabled_,
	    direct_lowpass_gain_,
	    direct_lowpass_gainhf_);

	alSourcef(source, AL_GAIN, ComputeEffectiveOpenAlVoiceGain(saved_gain_, fade_scale_, muted_, sound_is_window_focused()));

	// Position decoder (honoring seek-before-play for Lobby music resume).
	std::uint64_t startFrame = 0;
	if (pending_seek_ms_.has_value() && al_stream_->sampleRate > 0) {
		startFrame = (*pending_seek_ms_ * static_cast<std::uint64_t>(al_stream_->sampleRate)) / 1000ULL;
		if (al_stream_->totalFrames > 0) {
			startFrame %= al_stream_->totalFrames;
		}
		pending_seek_ms_ = std::nullopt;
	}
	al_stream_->SeekDecoderToFrame(startFrame);
	if (useWeatherQuad) {
		al_stream_->SeekQuadCursorsToFrame(startFrame);
	}
	al_stream_->baseFrameOffset = startFrame;
	al_stream_->completedFrames = 0;
	al_stream_->remainingIterations = (numIterations <= 0) ? 0 : numIterations;
	al_stream_->reachedEof = false;
	al_stream_->bufferFrameCounts.fill(0);

	std::size_t queuedCount = 0;
	for (std::size_t i = 0; i < kStreamBufferCount; ++i) {
		if (al_stream_->reachedEof)
			break;
		const std::uint64_t framesRead = al_stream_->UploadNextChunkToBuffer(al_stream_->bufferIds[i], rt->quad16Format);
		if (framesRead == 0)
			break;
		alSourceQueueBuffers(source, 1, &al_stream_->bufferIds[i]);
		al_stream_->bufferFrameCounts[i] = framesRead;
		queuedCount++;
	}

	if (queuedCount == 0) {
		LogOpenAlErrorThrottled("PlayOpenAlStream", AL_INVALID_VALUE, "decoded 0 initial PCM frames for OpenAL stream");
		ReleaseVoiceLocked(*rt, /*clearSpatialTracking=*/true);
		return false;
	}

	alSourcePlay(source);
	const ALenum playErr = alGetError();
	if (playErr != AL_NO_ERROR) {
		LogOpenAlErrorThrottled("alSourcePlay(stream)", playErr, "failed starting OpenAL streaming voice");
		ReleaseVoiceLocked(*rt, /*clearSpatialTracking=*/true);
		return false;
	}

	UnregisterSpatialTrackingLocked(*rt);
	RegisterActiveStreamingSampleLocked(*rt, this);
	OpenAlRuntime::EnsureStreamPumpThreadLocked(rt);
	return true;
}

bool SoundSample::PlayOpenAl(bool use3DSpatial, float posX, float posY, float posZ, float tileDist, bool applyReverb, bool isOccluded, int numIterations, OpenAlVoicePriority priority, bool trackSpatial, int worldX, int worldY, int userVolume, float sourceRadius)
{
	if (al_buffer_ == nullptr)
		return false;

	std::shared_ptr<OpenAlRuntime> rt = al_buffer_->runtime;
	if (rt == nullptr || !rt->active.load(std::memory_order_acquire) || !IsOpenAlActive()) {
		LogOpenAlErrorThrottled("SoundSample::PlayOpenAl", AL_INVALID_OPERATION, "OpenAL runtime inactive");
		return false;
	}

	// If this sample held a voice on a stale runtime, clear the old binding first.
	if (al_runtime_ != nullptr && al_runtime_ != rt) {
		ReleaseVoice();
	}

	std::lock_guard<std::mutex> lock(rt->mutex);
	if (!rt->active.load(std::memory_order_acquire) || !al_buffer_->IsValid() || rt->voices.empty()) {
		LogOpenAlErrorThrottled("SoundSample::PlayOpenAl", AL_INVALID_OPERATION, "OpenAL buffer or voice pool invalidated");
		return false;
	}

	const float logicalGain = muted_ ? 0.0F : (saved_gain_ * fade_scale_);
	const std::size_t chosenSlot = OpenAlRuntime::AcquirePooledVoiceSlotLocked(*rt, this, al_voice_slot_, priority, logicalGain);
	if (chosenSlot == kInvalidVoiceSlot) {
		return false;
	}

	al_voice_slot_ = chosenSlot;
	al_runtime_ = rt;

	auto &voice = rt->voices[chosenSlot];
	const ALuint source = voice.sourceId;
	const bool surroundActive = IsOpenAlMultichannelSurroundActive();
	const bool hrtfActive = IsOpenAlHrtfActive();
	const bool useWeatherQuad = !use3DSpatial
	    && surround_weather_loop_
	    && rt->hasQuadFormat
	    && al_buffer_->quadId != 0
	    && (surroundActive || hrtfActive);
	const ALuint targetBufferId = use3DSpatial
	    ? al_buffer_->SpatialId()
	    : (useWeatherQuad ? al_buffer_->quadId : al_buffer_->Direct2DId());
	const bool hasStereoDirect = (al_buffer_->stereoId != 0 && targetBufferId == al_buffer_->stereoId);

	alGetError();
	alSourceStop(source);
	if (voice.isStreaming) {
		UnqueueAllSourceBuffers(source);
		alSourcei(source, AL_BUFFER, 0);
		voice.attachedBuffer = 0;
		voice.isStreaming = false;
	}
	if (voice.attachedBuffer != targetBufferId) {
		alSourcei(source, AL_BUFFER, static_cast<ALint>(targetBufferId));
		voice.attachedBuffer = targetBufferId;
	}

	if (use3DSpatial) {
		alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
		if (rt->hasDirectChannelsRemix) {
			alSourcei(source, AL_DIRECT_CHANNELS_SOFT, AL_FALSE);
		}
		if (rt->hasSourceSpatialize) {
			alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_TRUE);
		}
		if (rt->hasSourceRadius) {
			alSourcef(source, AL_SOURCE_RADIUS, std::max(0.0F, sourceRadius));
		}
		alSource3f(source, AL_POSITION, posX, posY, posZ);
	} else if (useWeatherQuad) {
		// Circularly time-shifted quad upmix (Eternity's 8 town weather loops only):
		// - 5.1/7.1 speakers: direct channel routing maps FL/FR + BL/BR to physical surround speakers.
		// - Headphones (HRTF): AL_DIRECT_CHANNELS_SOFT=AL_FALSE lets OpenAL Soft place QuadMap
		//   virtual speakers at +-45 deg / +-135 deg through HRTF.
		alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
		if (rt->hasDirectChannelsRemix) {
			alSourcei(source, AL_DIRECT_CHANNELS_SOFT, surroundActive ? AL_REMIX_UNMATCHED_SOFT : AL_FALSE);
		}
		if (rt->hasSourceSpatialize) {
			alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
		}
		if (rt->hasSourceRadius) {
			alSourcef(source, AL_SOURCE_RADIUS, 0.0F);
		}
		alSource3f(source, AL_POSITION, 0.0F, 0.0F, 0.0F);
	} else {
		// 2D UI, inventory, town speech, and non-positional loops (e.g. LS_LAVABUBBLES) bind
		// the stereo buffer with AL_REMIX_UNMATCHED_SOFT so OpenAL Soft writes straight to
		// RealOut.Buffer and truly bypasses HRTF convolution.
		alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
		if (rt->hasDirectChannelsRemix) {
			alSourcei(source, AL_DIRECT_CHANNELS_SOFT, hasStereoDirect ? AL_REMIX_UNMATCHED_SOFT : AL_FALSE);
		}
		if (rt->hasSourceSpatialize) {
			alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
		}
		if (rt->hasSourceRadius) {
			alSourcef(source, AL_SOURCE_RADIUS, 0.0F);
		}
		alSource3f(source, AL_POSITION, 0.0F, 0.0F, 0.0F);
	}

	float wetGain = 0.0F;
	float wetGainHf = 1.0F;
	voice.lastTileDist = tileDist;
	voice.lastUse3DSpatial = use3DSpatial;
	voice.lastApplyReverb = applyReverb;
	voice.lastOccluded = isOccluded;
	voice.directLowPassEnabled = (!use3DSpatial) && direct_lowpass_enabled_;
	voice.directLowPassGain = direct_lowpass_gain_;
	voice.directLowPassGainHf = direct_lowpass_gainhf_;
	ApplyOpenAlSourceEfx(
	    source,
	    voice.sendFilterId,
	    voice.directFilterId,
	    use3DSpatial,
	    tileDist,
	    applyReverb,
	    isOccluded,
	    voice.directLowPassEnabled,
	    voice.directLowPassGain,
	    voice.directLowPassGainHf,
	    &wetGain,
	    &wetGainHf);

	alSourcef(source, AL_PITCH, 1.0F);
	alSourcef(source, AL_GAIN, ComputeEffectiveOpenAlVoiceGain(saved_gain_, fade_scale_, muted_, sound_is_window_focused()));
	alSourcei(source, AL_LOOPING, numIterations == 0 ? AL_TRUE : AL_FALSE);

	if (pending_seek_ms_.has_value()) {
		alSourcef(source, AL_SEC_OFFSET, static_cast<float>(*pending_seek_ms_) * 0.001F);
		pending_seek_ms_ = std::nullopt;
	}

	alSourcePlay(source);
	const ALenum playErr = alGetError();
	if (playErr != AL_NO_ERROR) {
		LogOpenAlErrorThrottled("alSourcePlay", playErr, "failed to start pooled OpenAL voice");
		ReleaseVoiceLocked(*rt, /*clearSpatialTracking=*/true);
		return false;
	}

	if (trackSpatial) {
		spatial_world_x_ = worldX;
		spatial_world_y_ = worldY;
		spatial_user_volume_ = userVolume;
		spatial_apply_reverb_ = applyReverb;
		spatial_last_occluded_ = isOccluded;
		spatial_last_reverb_attached_ = applyReverb && (*sgOptions.Audio.efxReverb != ReverbLevel::Off);
		spatial_last_wet_gain_ = wetGain;
		spatial_last_wet_gain_hf_ = wetGainHf;
		spatial_tracked_ = true;
		RegisterTrackedSpatialSampleLocked(*rt, this);
	} else {
		UnregisterSpatialTrackingLocked(*rt);
	}

	return true;
}

bool SoundSample::Play(int numIterations)
{
	const OpenAlVoicePriority prio = (numIterations == 0)
	    ? std::max(voice_priority_, OpenAlVoicePriority::LoopingSfx)
	    : voice_priority_;
	if (al_stream_ != nullptr) {
		return PlayOpenAlStream(numIterations, prio);
	}
	if (al_buffer_ != nullptr) {
		return PlayOpenAl(/*use3DSpatial=*/false, 0.0F, 0.0F, 0.0F, 0.0F, /*applyReverb=*/false, /*isOccluded=*/false,
		    numIterations, prio, /*trackSpatial=*/false, 0, 0, 0);
	}
	UnregisterSpatialTracking();
	return PlayAulib(numIterations);
}

bool SoundSample::PlayWith3D(int logSoundVolume, int logUserVolume, int logPan, int deltaX, int deltaY, bool isPositional, bool applyReverb, bool isOccluded, bool loop, int worldX, int worldY)
{
	const int combinedLogVol = logSoundVolume + logUserVolume * (ATTENUATION_MIN / VOLUME_MIN);
	SetVolume(combinedLogVol, ATTENUATION_MIN, 0);

	if (al_stream_ != nullptr) {
		const OpenAlVoicePriority prio = loop
		    ? std::max(voice_priority_, OpenAlVoicePriority::LoopingSfx)
		    : voice_priority_;
		return PlayOpenAlStream(loop ? 0 : 1, prio);
	}

	if (al_buffer_ != nullptr) {
		const bool use3DSpatial = isPositional && (deltaX != 0 || deltaY != 0);
		float posX = 0.0F;
		float posY = 0.0F;
		float posZ = 0.0F;
		float tileDist = 0.0F;
		if (use3DSpatial) {
			const bool allow360Surround = IsOpenAlHrtfActive() || IsOpenAlMultichannelSurroundActive();
			ComputeOpenAlSpatialPosition(static_cast<float>(deltaX), static_cast<float>(deltaY), allow360Surround, posX, posY, posZ);
			tileDist = std::hypot(static_cast<float>(deltaX), static_cast<float>(deltaY));
		}
		const int numIterations = loop ? 0 : 1;
		const OpenAlVoicePriority prio = loop
		    ? std::max(voice_priority_, OpenAlVoicePriority::LoopingSfx)
		    : voice_priority_;
		const bool trackSpatial = use3DSpatial && (worldX != 0 || worldY != 0);
		return PlayOpenAl(use3DSpatial, posX, posY, posZ, tileDist, applyReverb, isOccluded, numIterations, prio,
		    trackSpatial, worldX, worldY, logUserVolume);
	}

	UnregisterSpatialTracking();
	SetStereoPosition(logPan);
	return PlayAulib(loop ? 0 : 1);
}

bool SoundSample::PlayOverheadSky(int logSoundVolume, int logUserVolume, float azimuthRadians, float elevationY, float horizontalDist, float sourceRadius)
{
	if (al_buffer_ != nullptr && IsOpenAlActive() && (IsOpenAlMultichannelSurroundActive() || IsOpenAlHrtfActive())) {
		const int combinedLogVol = logSoundVolume + logUserVolume * (ATTENUATION_MIN / VOLUME_MIN);
		SetVolume(combinedLogVol, ATTENUATION_MIN, 0);

		const float safeAz = std::isfinite(azimuthRadians) ? azimuthRadians : 0.0F;
		const float safeHDist = (std::isfinite(horizontalDist) && horizontalDist > 0.0F) ? horizontalDist : 2.6F;
		const float safeElevY = std::isfinite(elevationY) ? elevationY : 2.2F;
		const float safeRadius = (std::isfinite(sourceRadius) && sourceRadius >= 0.0F) ? sourceRadius : 0.0F;

		const float posX = std::sin(safeAz) * safeHDist;
		const float posZ = -std::cos(safeAz) * safeHDist;
		return PlayOpenAl(/*use3DSpatial=*/true, posX, safeElevY, posZ, /*tileDist=*/0.0F,
		    /*applyReverb=*/false, /*isOccluded=*/false, /*numIterations=*/1, voice_priority_,
		    /*trackSpatial=*/false, 0, 0, logUserVolume, safeRadius);
	}

	return PlayWith3D(logSoundVolume, logUserVolume, 0, 0, 0, /*isPositional=*/false, /*applyReverb=*/false, /*isOccluded=*/false, /*loop=*/false);
}

void SoundSample::ApplyGainLocked(OpenAlRuntime &runtime)
{
	const float logicalGain = ComputeEffectiveOpenAlVoiceGain(saved_gain_, fade_scale_, muted_, /*windowFocused=*/true);
	const float appliedGain = ComputeEffectiveOpenAlVoiceGain(saved_gain_, fade_scale_, muted_, sound_is_window_focused());
	if (al_voice_slot_ != kInvalidVoiceSlot && al_voice_slot_ < runtime.voices.size()
	    && runtime.voices[al_voice_slot_].owner == this) {
		auto &voice = runtime.voices[al_voice_slot_];
		voice.effectiveGain = logicalGain;
		if (runtime.active.load(std::memory_order_acquire) && IsOpenAlActive()) {
			alSourcef(voice.sourceId, AL_GAIN, appliedGain);
		}
	}
}

void SoundSample::ApplyDirectLowPassFilterLocked(OpenAlRuntime &runtime)
{
	if (al_voice_slot_ == kInvalidVoiceSlot || al_voice_slot_ >= runtime.voices.size()
	    || runtime.voices[al_voice_slot_].owner != this) {
		return;
	}
	auto &voice = runtime.voices[al_voice_slot_];
	if (voice.lastUse3DSpatial) {
		return;
	}
	voice.directLowPassEnabled = direct_lowpass_enabled_;
	voice.directLowPassGain = direct_lowpass_gain_;
	voice.directLowPassGainHf = direct_lowpass_gainhf_;
	if (!runtime.active.load(std::memory_order_acquire) || !IsOpenAlActive()) {
		return;
	}
	if (direct_lowpass_enabled_ && voice.directFilterId != 0) {
		alFilterf(voice.directFilterId, AL_LOWPASS_GAIN, direct_lowpass_gain_);
		alFilterf(voice.directFilterId, AL_LOWPASS_GAINHF, direct_lowpass_gainhf_);
		alSourcei(voice.sourceId, AL_DIRECT_FILTER, static_cast<ALint>(voice.directFilterId));
	} else {
		alSourcei(voice.sourceId, AL_DIRECT_FILTER, AL_FILTER_NULL);
	}
}

bool SoundSample::SetDirectLowPassFilter(bool enabled, float gain, float gainHf)
{
	direct_lowpass_enabled_ = enabled;
	direct_lowpass_gain_ = std::isfinite(gain) ? clamp(gain, 0.0F, 1.0F) : 1.0F;
	direct_lowpass_gainhf_ = std::isfinite(gainHf) ? clamp(gainHf, 0.0F, 1.0F) : 1.0F;

	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (al_voice_slot_ != kInvalidVoiceSlot && rt != nullptr) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		if (rt->active.load(std::memory_order_acquire) && IsOpenAlActive()
		    && al_voice_slot_ < rt->voices.size() && rt->voices[al_voice_slot_].owner == this) {
			ApplyDirectLowPassFilterLocked(*rt);
			return !enabled || rt->voices[al_voice_slot_].directFilterId != 0;
		}
	}
	return true;
}

bool SoundSample::UpdateSpatialStateLocked(OpenAlRuntime &runtime, float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY))
{
	if (!spatial_tracked_ || al_voice_slot_ == kInvalidVoiceSlot || !runtime.active.load(std::memory_order_acquire) || !IsOpenAlActive()) {
		spatial_tracked_ = false;
		return false;
	}
	if (al_voice_slot_ >= runtime.voices.size() || runtime.voices[al_voice_slot_].owner != this) {
		al_voice_slot_ = kInvalidVoiceSlot;
		spatial_tracked_ = false;
		return false;
	}

	auto &voice = runtime.voices[al_voice_slot_];
	ALint state = AL_STOPPED;
	alGetSourcei(voice.sourceId, AL_SOURCE_STATE, &state);
	if (state != AL_PLAYING) {
		ReleaseVoiceLocked(runtime, /*clearSpatialTracking=*/false);
		spatial_tracked_ = false;
		return false;
	}

	float deltaX = static_cast<float>(spatial_world_x_) - listenerTileX;
	float deltaY = static_cast<float>(spatial_world_y_) - listenerTileY;
	if (!std::isfinite(deltaX))
		deltaX = 0.0F;
	if (!std::isfinite(deltaY))
		deltaY = 0.0F;

	float posX = 0.0F;
	float posY = 0.0F;
	float posZ = 0.0F;
	const bool allow360Surround = IsOpenAlHrtfActive() || IsOpenAlMultichannelSurroundActive();
	ComputeOpenAlSpatialPosition(deltaX, deltaY, allow360Surround, posX, posY, posZ);
	alSource3f(voice.sourceId, AL_POSITION, posX, posY, posZ);

	const float tileDist = std::hypot(deltaX, deltaY);
	const int liveSoundVol = ComputeSoundAttenuationMillibels(deltaX, deltaY);
	if (liveSoundVol <= ATTENUATION_MIN) {
		saved_gain_ = 0.0F;
		voice.effectiveGain = 0.0F;
		alSourcef(voice.sourceId, AL_GAIN, 0.0F);
	} else {
		const int combinedLogVol = liveSoundVol + spatial_user_volume_ * (ATTENUATION_MIN / VOLUME_MIN);
		saved_gain_ = clamp(VolumeLogToLinear(combinedLogVol, ATTENUATION_MIN, 0), 0.0F, 1.0F);
		ApplyGainLocked(runtime);
	}

	const bool wantReverbAttached = spatial_apply_reverb_ && (*sgOptions.Audio.efxReverb != ReverbLevel::Off);
	const bool liveOccluded = allowOcclusion && (isOccludedAt != nullptr) && (tileDist > 4.0F)
	    && isOccludedAt(spatial_world_x_, spatial_world_y_);
	const OpenAlReverbSendParams sendParams = ComputeOpenAlReverbSendParams(tileDist, /*use3DSpatial=*/true, liveOccluded);
	const bool wetSendChanged = wantReverbAttached
	    && (std::fabs(sendParams.wetGain - spatial_last_wet_gain_) > 0.01F
	        || std::fabs(sendParams.wetGainHf - spatial_last_wet_gain_hf_) > 0.01F);

	voice.lastTileDist = tileDist;
	voice.lastOccluded = liveOccluded;

	if (liveOccluded != spatial_last_occluded_ || wantReverbAttached != spatial_last_reverb_attached_ || wetSendChanged) {
		float appliedWetGain = 0.0F;
		float appliedWetGainHf = 1.0F;
		ApplyOpenAlSourceEfx(
		    voice.sourceId,
		    voice.sendFilterId,
		    voice.directFilterId,
		    /*use3DSpatial=*/true,
		    tileDist,
		    spatial_apply_reverb_,
		    liveOccluded,
		    /*directLowPassEnabled=*/false,
		    1.0F,
		    1.0F,
		    &appliedWetGain,
		    &appliedWetGainHf);
		spatial_last_occluded_ = liveOccluded;
		spatial_last_reverb_attached_ = wantReverbAttached;
		spatial_last_wet_gain_ = appliedWetGain;
		spatial_last_wet_gain_hf_ = appliedWetGainHf;
	}

	return true;
}

bool SoundSample::UpdateSpatialState(float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY))
{
	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (rt == nullptr) {
		spatial_tracked_ = false;
		return false;
	}
	std::lock_guard<std::mutex> lock(rt->mutex);
	const bool active = UpdateSpatialStateLocked(*rt, listenerTileX, listenerTileY, allowOcclusion, isOccludedAt);
	if (!active) {
		UnregisterTrackedSpatialSampleLocked(*rt, this);
	}
	return active;
}

void UpdateOpenAlSpatialSources(float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY))
{
	auto runtime = GetActiveOpenAlRuntime();
	if (runtime == nullptr || !IsOpenAlActive())
		return;

	std::lock_guard<std::mutex> lock(runtime->mutex);
	if (!runtime->active.load(std::memory_order_acquire) || runtime->trackedSpatialSamples.empty())
		return;

	if (runtime->hasDeferredUpdates)
		alDeferUpdatesSOFT();

	PumpTrackedPointers(runtime->trackedSpatialSamples, [&](SoundSample *sample) {
		return sample->UpdateSpatialStateLocked(*runtime, listenerTileX, listenerTileY, allowOcclusion, isOccludedAt);
	});

	if (runtime->hasDeferredUpdates)
		alProcessUpdatesSOFT();
}

void SoundSample::Stop()
{
	ReleaseVoice();
	pending_seek_ms_ = std::nullopt;
	if (stream_)
		stream_->stop();
}

void SoundSample::Mute()
{
	muted_ = true;
	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (al_voice_slot_ != kInvalidVoiceSlot && rt != nullptr) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		ApplyGainLocked(*rt);
		return;
	}
	if (al_buffer_ != nullptr || al_stream_ != nullptr)
		return;
	if (stream_)
		stream_->mute();
}

void SoundSample::Unmute()
{
	muted_ = false;
	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (al_voice_slot_ != kInvalidVoiceSlot && rt != nullptr) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		ApplyGainLocked(*rt);
		return;
	}
	if (al_buffer_ != nullptr || al_stream_ != nullptr)
		return;
	if (stream_) {
		if (sound_is_window_focused())
			stream_->unmute();
		else
			stream_->mute();
	}
}

int SoundSample::SetChunkAulibFallback(ArraySharedPtr<std::uint8_t> fileData, std::size_t dwBytes, bool isMp3)
{
	gDiag.aulibFallbackCount.fetch_add(1, std::memory_order_relaxed);
	isMp3_ = isMp3;
	file_data_ = std::move(fileData);
	file_data_size_ = dwBytes;
	SDL_RWops *buf = SDL_RWFromConstMem(file_data_.get(), static_cast<int>(dwBytes));
	if (buf == nullptr) {
		file_data_ = nullptr;
		file_data_size_ = 0;
		return -1;
	}

	stream_ = CreateStream(buf, isMp3_);
	if (!stream_ || !stream_->open()) {
		stream_ = nullptr;
		file_data_ = nullptr;
		file_data_size_ = 0;
		LogError(LogCategory::Audio, "Aulib::Stream::open (from SoundSample::SetChunk): {}", SDL_GetError());
		return -1;
	}

	return 0;
}

int SoundSample::SetChunkStreamAulibFallback(std::string filePath, bool isMp3, bool logErrors)
{
	gDiag.aulibFallbackCount.fetch_add(1, std::memory_order_relaxed);
	SDL_RWops *handle = OpenAssetAsSdlRwOps(filePath.c_str(), /*threadsafe=*/true);
	if (handle == nullptr) {
		if (logErrors)
			LogError(LogCategory::Audio, "OpenAsset failed (from SoundSample::SetChunkStream) for {}: {}", filePath, SDL_GetError());
		return -1;
	}
	file_path_ = std::move(filePath);
	isMp3_ = isMp3;
	stream_ = CreateStream(handle, isMp3);
	if (!stream_ || !stream_->open()) {
		stream_ = nullptr;
		if (logErrors)
			LogError(LogCategory::Audio, "Aulib::Stream::open (from SoundSample::SetChunkStream) for {}: {}", file_path_, SDL_GetError());
		return -1;
	}
	return 0;
}

int SoundSample::DuplicateFrom(const SoundSample &other)
{
	if (&other == this)
		return 0;

	// M2: Share ref-counted OpenAL buffer handles directly — zero decode, zero alGenBuffers, zero alGenSources.
	if (other.al_buffer_ != nullptr && other.al_buffer_->IsValid() && IsOpenAlActive() && IsOpenAlVoicePoolReady()) {
		Release();
		al_buffer_ = other.al_buffer_;
		file_path_ = other.file_path_;
		isMp3_ = other.isMp3_;
		voice_priority_ = other.voice_priority_;
		surround_weather_loop_ = other.surround_weather_loop_;
		return 0;
	}

	// OpenAL streaming duplicate: open an independent stream decoder on the same asset path.
	if (other.al_stream_ != nullptr && other.al_stream_->IsValid() && IsOpenAlActive() && IsOpenAlVoicePoolReady()) {
		Release();
		voice_priority_ = other.voice_priority_;
		surround_weather_loop_ = other.surround_weather_loop_;
		al_stream_ = OpenFileToOpenAlStream(other.file_path_, other.isMp3_, surround_weather_loop_);
		if (al_stream_ != nullptr) {
			file_path_ = other.file_path_;
			isMp3_ = other.isMp3_;
			return 0;
		}
		return -1;
	}

	// M2: If the base sample is on the non-OpenAL fallback path, stay on Aulib — never retry OpenAL decode or alGenBuffers.
	if (other.stream_ == nullptr)
		return -1;

	Release();
	if (other.IsStreaming())
		return SetChunkStreamAulibFallback(other.file_path_, other.isMp3_, /*logErrors=*/true);
	return SetChunkAulibFallback(other.file_data_, other.file_data_size_, other.isMp3_);
}

int SoundSample::SetChunkStream(std::string filePath, bool isMp3, bool logErrors)
{
	const OpenAlVoicePriority preservedPriority = voice_priority_;
	const bool preservedWeatherQuad = surround_weather_loop_;
	Release();
	voice_priority_ = preservedPriority;
	surround_weather_loop_ = preservedWeatherQuad;

	if (IsOpenAlActive() && IsOpenAlVoicePoolReady()) {
		AssetRef ref = FindAsset(filePath.c_str());
		if (ref.ok() && ref.size() > 0) {
			const std::size_t size = ref.size();
			// Music tracks and large streams (>256 KB, including >16 MB tracks) use incremental
			// OpenAL queued-buffer streaming (zero whole-file main-thread decode, zero 16 MB cliff).
			if (voice_priority_ == OpenAlVoicePriority::Music || size > kOpenAlStreamMinFileBytes) {
				al_stream_ = OpenFileToOpenAlStream(filePath, isMp3, surround_weather_loop_);
				if (al_stream_ != nullptr) {
					file_path_ = std::move(filePath);
					isMp3_ = isMp3;
					return 0;
				}
				LogOpenAlErrorThrottled("SetChunkStream", AL_INVALID_OPERATION, "OpenAL queued stream open failed; falling back to Aulib");
			} else {
				// Short speech/ambient streams (<=256 KB) decode into a single native-channel OpenAL buffer
				// so 3D positional NPC/boss voice lines remain spatializable.
				AssetHandle assetHandle = OpenAsset(std::move(ref));
				if (assetHandle.ok()) {
					auto rawData = MakeArraySharedPtr<std::uint8_t>(size);
					if (assetHandle.read(rawData.get(), size)) {
						al_buffer_ = DecodeMemoryToOpenAlBuffer(rawData.get(), size, isMp3, surround_weather_loop_);
						if (al_buffer_ != nullptr) {
							file_path_ = std::move(filePath);
							isMp3_ = isMp3;
							return 0;
						}
						LogOpenAlErrorThrottled("SetChunkStream", AL_INVALID_OPERATION, "OpenAL stream buffer creation failed; falling back to Aulib");
					}
				}
			}
		}
	}

	return SetChunkStreamAulibFallback(std::move(filePath), isMp3, logErrors);
}

int SoundSample::SetChunk(ArraySharedPtr<std::uint8_t> fileData, std::size_t dwBytes, bool isMp3)
{
	const OpenAlVoicePriority preservedPriority = voice_priority_;
	const bool preservedWeatherQuad = surround_weather_loop_;
	Release();
	voice_priority_ = preservedPriority;
	surround_weather_loop_ = preservedWeatherQuad;
	isMp3_ = isMp3;

	// Readiness check BEFORE decoding; single native-channel AL buffer, no permanent AL source (C1/C2/M2/M3).
	if (IsOpenAlActive() && IsOpenAlVoicePoolReady()) {
		al_buffer_ = DecodeMemoryToOpenAlBuffer(fileData.get(), dwBytes, isMp3_, surround_weather_loop_);
		if (al_buffer_ != nullptr) {
			return 0;
		}
		LogOpenAlErrorThrottled("SetChunk", AL_INVALID_OPERATION, "OpenAL buffer creation failed; falling back to Aulib");
	}

	return SetChunkAulibFallback(std::move(fileData), dwBytes, isMp3_);
}

void SoundSample::SetVolume(int logVolume, int logMin, int logMax)
{
	saved_gain_ = clamp(VolumeLogToLinear(logVolume, logMin, logMax), 0.0F, 1.0F);
	const float effectiveGain = saved_gain_ * fade_scale_;
	const bool shouldMute = muted_ || !sound_is_window_focused();

	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (al_voice_slot_ != kInvalidVoiceSlot && rt != nullptr) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		ApplyGainLocked(*rt);
		return;
	}
	if (al_buffer_ != nullptr || al_stream_ != nullptr)
		return;
	if (stream_) {
		stream_->setVolume(effectiveGain);
		if (shouldMute)
			stream_->mute();
	}
}

void SoundSample::SetFadeScale(float fadeScale)
{
	fade_scale_ = clamp(fadeScale, 0.0F, 1.0F);
	const float effectiveGain = saved_gain_ * fade_scale_;
	const bool shouldMute = muted_ || !sound_is_window_focused();

	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (al_voice_slot_ != kInvalidVoiceSlot && rt != nullptr) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		ApplyGainLocked(*rt);
		return;
	}
	if (al_buffer_ != nullptr || al_stream_ != nullptr)
		return;
	if (stream_) {
		stream_->setVolume(effectiveGain);
		if (shouldMute)
			stream_->mute();
	}
}

void SoundSample::SetStereoPosition(int logPan)
{
	const float panLinear = PanLogToLinear(logPan);
	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (al_voice_slot_ != kInvalidVoiceSlot && al_buffer_ != nullptr && rt != nullptr) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		if (rt->active.load(std::memory_order_acquire) && IsOpenAlActive()
		    && al_voice_slot_ < rt->voices.size() && rt->voices[al_voice_slot_].owner == this) {
			auto &voice = rt->voices[al_voice_slot_];
			const ALuint source = voice.sourceId;
			ALint state = AL_STOPPED;
			alGetSourcei(source, AL_SOURCE_STATE, &state);
			const bool isLive = (state == AL_PLAYING || state == AL_PAUSED);

			// Keep an already-spatial live voice on its mono spatial path when pan crosses dead-center
			// (logPan == 0) so we never stop/swap/restart mid-playback (avoiding clicks/pops and tonal jumps).
			const bool keepLiveSpatial = (logPan == 0)
			    && isLive
			    && (al_buffer_->monoId != 0)
			    && (voice.attachedBuffer == al_buffer_->monoId);

			const bool useDirect2D = (logPan == 0 && !keepLiveSpatial);
			const ALuint targetId = useDirect2D ? al_buffer_->Direct2DId() : al_buffer_->SpatialId();
			const bool hasStereoDirect = (al_buffer_->stereoId != 0 && targetId == al_buffer_->stereoId);

			bool swappedWhileLive = false;
			ALint savedSampleOffset = 0;
			if (voice.attachedBuffer != targetId) {
				swappedWhileLive = isLive;
				if (swappedWhileLive) {
					alGetSourcei(source, AL_SAMPLE_OFFSET, &savedSampleOffset);
				}
				alSourceStop(source);
				alSourcei(source, AL_BUFFER, static_cast<ALint>(targetId));
				voice.attachedBuffer = targetId;
			}
			if (useDirect2D) {
				if (rt->hasDirectChannelsRemix) {
					alSourcei(source, AL_DIRECT_CHANNELS_SOFT, hasStereoDirect ? AL_REMIX_UNMATCHED_SOFT : AL_FALSE);
				}
				if (rt->hasSourceSpatialize) {
					alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
				}
				alSource3f(source, AL_POSITION, 0.0F, 0.0F, 0.0F);
			} else {
				if (rt->hasDirectChannelsRemix) {
					alSourcei(source, AL_DIRECT_CHANNELS_SOFT, AL_FALSE);
				}
				if (rt->hasSourceSpatialize) {
					alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_TRUE);
				}
				alSource3f(source, AL_POSITION, panLinear * 2.5F, 0.0F, -1.5F);
			}
			if (swappedWhileLive) {
				const ALint clampedOffset = ClampSampleOffsetForBuffer(targetId, savedSampleOffset);
				if (clampedOffset > 0) {
					alGetError();
					alSourcei(source, AL_SAMPLE_OFFSET, clampedOffset);
					alGetError();
				}
				if (state == AL_PLAYING) {
					alSourcePlay(source);
				} else if (state == AL_PAUSED) {
					if (rt->hasDeferredUpdates) {
						alDeferUpdatesSOFT();
					}
					alSourcePlay(source);
					alSourcePause(source);
					if (rt->hasDeferredUpdates) {
						alProcessUpdatesSOFT();
					}
				}
			}
			return;
		}
	}
	if (al_buffer_ != nullptr || al_stream_ != nullptr)
		return;
	if (stream_)
		stream_->setStereoPosition(panLinear);
}

int SoundSample::GetLength() const
{
	if (al_stream_ != nullptr)
		return al_stream_->durationMs;
	if (al_buffer_ != nullptr)
		return al_buffer_->durationMs;
	if (!stream_)
		return 0;
	return std::chrono::duration_cast<std::chrono::milliseconds>(stream_->duration()).count();
}

std::optional<std::uint64_t> SoundSample::GetPlaybackPositionMs() const
{
	std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
	if (al_voice_slot_ != kInvalidVoiceSlot && rt != nullptr && IsOpenAlActive()) {
		std::lock_guard<std::mutex> lock(rt->mutex);
		if (rt->active.load(std::memory_order_acquire)
		    && al_voice_slot_ < rt->voices.size() && rt->voices[al_voice_slot_].owner == this) {
			if (al_stream_ != nullptr && rt->voices[al_voice_slot_].isStreaming && al_stream_->sampleRate > 0) {
				ALint sampleOffset = 0;
				alGetError();
				alGetSourcei(rt->voices[al_voice_slot_].sourceId, AL_SAMPLE_OFFSET, &sampleOffset);
				const ALenum err = alGetError();
				if (err == AL_NO_ERROR) {
					const std::uint64_t curSample = (sampleOffset > 0) ? static_cast<std::uint64_t>(sampleOffset) : 0ULL;
					std::uint64_t absFrame = al_stream_->baseFrameOffset + al_stream_->completedFrames + curSample;
					if (al_stream_->totalFrames > 0) {
						absFrame %= al_stream_->totalFrames;
					}
					return (absFrame * 1000ULL) / static_cast<std::uint64_t>(al_stream_->sampleRate);
				}
				LogOpenAlErrorThrottled("alGetSourcei(AL_SAMPLE_OFFSET)", err, "failed querying streaming playback offset");
				return std::nullopt;
			}

			ALfloat secOffset = 0.0F;
			alGetError();
			alGetSourcef(rt->voices[al_voice_slot_].sourceId, AL_SEC_OFFSET, &secOffset);
			const ALenum err = alGetError();
			if (err == AL_NO_ERROR && secOffset >= 0.0F) {
				return static_cast<std::uint64_t>(secOffset * 1000.0F);
			}
			if (err != AL_NO_ERROR) {
				LogOpenAlErrorThrottled("alGetSourcef(AL_SEC_OFFSET)", err, "failed querying playback offset");
			}
		}
	}
	if (pending_seek_ms_.has_value()) {
		return pending_seek_ms_;
	}
	return std::nullopt;
}

bool SoundSample::SeekToMs(std::uint64_t posMs)
{
	const int lengthMs = GetLength();
	if (lengthMs > 0) {
		posMs %= static_cast<std::uint64_t>(lengthMs);
	}
	if (al_stream_ != nullptr && al_stream_->IsValid() && IsOpenAlActive()) {
		std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
		if (al_voice_slot_ != kInvalidVoiceSlot && rt != nullptr) {
			std::lock_guard<std::mutex> lock(rt->mutex);
			if (rt->active.load(std::memory_order_acquire)
			    && al_voice_slot_ < rt->voices.size() && rt->voices[al_voice_slot_].owner == this) {
				auto &voice = rt->voices[al_voice_slot_];
				const ALuint source = voice.sourceId;
				alGetError();
				alSourceStop(source);
				UnqueueAllSourceBuffers(source);
				alSourcei(source, AL_BUFFER, 0);

				std::uint64_t targetFrame = (posMs * static_cast<std::uint64_t>(al_stream_->sampleRate)) / 1000ULL;
				if (al_stream_->totalFrames > 0) {
					targetFrame %= al_stream_->totalFrames;
				}
				if (!al_stream_->SeekDecoderToFrame(targetFrame)) {
					LogOpenAlErrorThrottled("OpenAlStream::SeekToMs", AL_INVALID_VALUE, "failed seeking stream decoder");
					return false;
				}
				if (al_stream_->activeQuadMode) {
					al_stream_->SeekQuadCursorsToFrame(targetFrame);
				}
				al_stream_->baseFrameOffset = targetFrame;
				al_stream_->completedFrames = 0;
				al_stream_->reachedEof = false;
				al_stream_->bufferFrameCounts.fill(0);

				for (std::size_t i = 0; i < kStreamBufferCount; ++i) {
					if (al_stream_->reachedEof)
						break;
					const std::uint64_t framesRead = al_stream_->UploadNextChunkToBuffer(al_stream_->bufferIds[i], rt->quad16Format);
					if (framesRead == 0)
						break;
					alSourceQueueBuffers(source, 1, &al_stream_->bufferIds[i]);
					al_stream_->bufferFrameCounts[i] = framesRead;
				}
				alSourcePlay(source);
				const ALenum seekErr = alGetError();
				if (seekErr != AL_NO_ERROR) {
					LogOpenAlErrorThrottled("OpenAlStream::SeekToMs", seekErr, "failed restarting OpenAL stream after seek");
					return false;
				}
				pending_seek_ms_ = std::nullopt;
				return true;
			}
		}
		// Lazy voice not yet acquired (e.g. music_start_lobby seeks before Play(0)): apply on next Play().
		pending_seek_ms_ = posMs;
		return true;
	}
	if (al_buffer_ != nullptr && al_buffer_->IsValid() && IsOpenAlActive()) {
		std::shared_ptr<OpenAlRuntime> rt = al_runtime_;
		if (al_voice_slot_ != kInvalidVoiceSlot && rt != nullptr) {
			std::lock_guard<std::mutex> lock(rt->mutex);
			if (rt->active.load(std::memory_order_acquire)
			    && al_voice_slot_ < rt->voices.size() && rt->voices[al_voice_slot_].owner == this) {
				alGetError();
				alSourcef(rt->voices[al_voice_slot_].sourceId, AL_SEC_OFFSET, static_cast<float>(posMs) * 0.001F);
				const ALenum err = alGetError();
				if (err != AL_NO_ERROR) {
					LogOpenAlErrorThrottled("alSourcef(AL_SEC_OFFSET)", err, "failed seeking active OpenAL voice");
					return false;
				}
				pending_seek_ms_ = std::nullopt;
				return true;
			}
		}
		// Lazy voice not yet acquired (e.g. music_start_lobby seeks before Play(0)): apply on next Play().
		pending_seek_ms_ = posMs;
		return true;
	}
	if (stream_) {
		return stream_->seekToTime(std::chrono::milliseconds(posMs));
	}
	return false;
}

} // namespace devilution
