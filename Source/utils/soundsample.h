#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <Aulib/Stream.h>

#include "engine/sound_defs.hpp"
#include "utils/stdcompat/optional.hpp"
#include "utils/stdcompat/shared_ptr_array.hpp"

namespace devilution {

struct OpenAlBuffer;
struct OpenAlRuntime;
struct OpenAlStream;

enum class OpenAlVoicePriority : std::uint8_t {
	OneShotSfx = 0, // Stealable one-shot SFX
	LoopingSfx = 1, // Hard-protected looping SFX (never stolen)
	Music = 2,      // Hard-protected background music (never stolen)
};

struct OpenAlDiagnostics {
	std::uint64_t decodeCount = 0;
	std::uint64_t alGenBuffersCount = 0;
	std::uint64_t alBufferBytesUploaded = 0;
	std::uint64_t alMonoBuffersCreated = 0;
	std::uint64_t alStereoBuffersCreated = 0;
	std::uint64_t alStreamOpenCount = 0;
	std::uint64_t alStreamBuffersCreated = 0;
	std::uint64_t alStreamBuffersDeleted = 0;
	std::uint64_t alStreamRefillCount = 0;
	std::uint64_t alGenSourcesCount = 0;
	std::uint64_t alGenFiltersCount = 0;
	std::uint64_t alGenFiltersFailCount = 0;
	std::uint64_t alDirectFiltersCount = 0;
	std::uint64_t alDirectFiltersFailCount = 0;
	std::uint64_t alOutOfMemoryCount = 0;
	std::uint64_t aulibFallbackCount = 0;
	std::uint64_t voicePoolCapacity = 0;
	std::uint64_t voiceAcquireCount = 0;
	std::uint64_t voiceReclaimCount = 0;
	std::uint64_t voiceStealCount = 0;
	std::uint64_t voiceAcquireFailCount = 0;
	std::uint64_t loggedErrorCount = 0;
	std::uint64_t loggedThrottledCount = 0;
};

struct OpenAlReverbSendParams {
	float wetGain = 0.0F;
	float wetGainHf = 1.0F;
};

constexpr std::size_t kDefaultOpenAlVoicePoolSize = 128;

bool InitOpenAlVoicePool(std::size_t targetPoolSize = kDefaultOpenAlVoicePoolSize);
void DeinitOpenAlVoicePool();
bool IsOpenAlVoicePoolReady();
std::size_t GetOpenAlVoicePoolSize();
OpenAlDiagnostics GetOpenAlDiagnostics();
void ResetOpenAlDiagnostics();
const char *OpenAlErrorToString(int alError);
void LogOpenAlErrorThrottled(const char *operation, int alError, const char *detail = nullptr);
void ResetOpenAlErrorThrottle();
void ComputeOpenAlSpatialPosition(float deltaX, float deltaY, bool hrtfActive, float &outX, float &outY, float &outZ);
OpenAlReverbSendParams ComputeOpenAlReverbSendParams(float tileDist, bool use3DSpatial, bool isOccluded);
void RefreshOpenAlActiveVoicesReverb();
void RefreshOpenAlActiveVoicesGain();
void RefreshOpenAlWeatherLoopRouting();
void PumpOpenAlStreams();
void SynthesizeCircularQuadLoopPcm16(
    const std::int16_t *srcPcm,
    std::size_t numFrames,
    int srcChannels,
    int sampleRate,
    std::vector<std::int16_t> &outQuadPcm);

#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
struct OpenAlTestFaultConfig {
	int failGenSourcesAfter = -1;       // >= 0: fail alGenSources with AL_OUT_OF_MEMORY after N successful sources
	int failGenBuffersAfter = -1;       // >= 0: fail alGenBuffers with AL_OUT_OF_MEMORY after N successful calls
	int failGenFiltersAfter = -1;       // >= 0: fail per-voice send alGenFilters with AL_OUT_OF_MEMORY after N successful filters
	int failGenDirectFiltersAfter = -1; // >= 0: fail per-voice direct alGenFilters with AL_OUT_OF_MEMORY after N successful filters
	int failGenStreamBuffersAfter = -1; // >= 0: fail streaming ring alGenBuffers with AL_OUT_OF_MEMORY after N successful calls
	bool forceBufferDataFail = false;
};
void SetOpenAlTestFaultConfig(const OpenAlTestFaultConfig &cfg);
void ResetOpenAlTestFaultConfig();
#endif

class SoundSample final {
public:
	SoundSample() = default;
	SoundSample(const SoundSample &) = delete;
	SoundSample &operator=(const SoundSample &) = delete;
	SoundSample(SoundSample &&other) noexcept;
	SoundSample &operator=(SoundSample &&other) noexcept;
	~SoundSample();

	[[nodiscard]] bool IsLoaded() const;

	[[nodiscard]] bool IsOpenAlBacked() const;

	[[nodiscard]] bool IsOpenAlStreaming() const;

	[[nodiscard]] bool HasActiveVoice() const
	{
		return al_voice_slot_ != kInvalidVoiceSlot;
	}

	void SetVoicePriority(OpenAlVoicePriority priority)
	{
		voice_priority_ = priority;
	}

	/**
	 * @brief Marks one of Eternity's 8 town weather loops for circularly time-shifted
	 * AL_FORMAT_QUAD16 surround upmix on 5.1/7.1 and HRTF outputs (bypassed on 2.0 stereo).
	 */
	void SetSurroundWeatherLoop(bool enabled)
	{
		surround_weather_loop_ = enabled;
	}

	[[nodiscard]] bool IsSurroundWeatherLoop() const
	{
		return surround_weather_loop_;
	}

	[[nodiscard]] const void *GetThrottleKey() const;

	/**
	 * @brief Configure a direct low-pass filter for non-spatial stereo voices (e.g., occluded Caves lava loop)
	 * without enabling 3D spatialization or HRTF.
	 */
	bool SetDirectLowPassFilter(bool enabled, float gain, float gainHf);
	[[nodiscard]] bool IsDirectLowPassFilterActive() const
	{
		return direct_lowpass_enabled_;
	}

	void Release();
	bool IsPlaying();

	// Returns 0 on success.
	int SetChunkStream(std::string filePath, bool isMp3, bool logErrors = true);

	void SetFinishCallback(Aulib::Stream::Callback &&callback)
	{
		if (stream_ != nullptr)
			stream_->setFinishCallback(std::forward<Aulib::Stream::Callback>(callback));
	}

	/**
	 * @brief Sets the sample's WAV, FLAC, or Ogg/Vorbis data.
	 * @param fileData Buffer containing the data
	 * @param dwBytes Length of buffer
	 * @param isMp3 Whether the data is an MP3
	 * @return 0 on success, -1 otherwise
	 */
	int SetChunk(ArraySharedPtr<std::uint8_t> fileData, std::size_t dwBytes, bool isMp3);

	[[nodiscard]] bool IsStreaming() const
	{
		return al_buffer_ == nullptr && file_data_ == nullptr;
	}

	[[nodiscard]] bool MatchesData(const SoundSample &other) const
	{
		if (al_buffer_ != nullptr && other.al_buffer_ != nullptr)
			return al_buffer_.get() == other.al_buffer_.get();
		if (al_stream_ != nullptr && other.al_stream_ != nullptr)
			return !file_path_.empty() && file_path_ == other.file_path_;
		return file_data_ != nullptr && file_data_.get() == other.file_data_.get();
	}

	int DuplicateFrom(const SoundSample &other);

	/**
	 * @brief Start playing the sound for a given number of iterations (0 means loop).
	 */
	bool Play(int numIterations = 1);

	/**
	 * @brief Start playing the sound with the given sound and user volume, and a stereo position.
	 */
	bool PlayWithVolumeAndPan(int logSoundVolume, int logUserVolume, int logPan)
	{
		return PlayWith3D(logSoundVolume, logUserVolume, logPan, 0, 0, false, false, false);
	}

	/**
	 * @brief Start playing the sound with OpenAL 3D spatialization, HRTF, EFX reverb, and wall occlusion.
	 */
	bool PlayWith3D(int logSoundVolume, int logUserVolume, int logPan, int deltaX, int deltaY, bool isPositional, bool applyReverb, bool isOccluded, bool loop = false, int worldX = 0, int worldY = 0);

	/**
	 * @brief Plays a town thunder one-shot at an elevated sky azimuth with wide AL_SOURCE_RADIUS
	 * when 5.1/7.1 surround or HRTF is active, falling back to normal 2D direct stereo on 2.0 speakers.
	 */
	bool PlayOverheadSky(int logSoundVolume, int logUserVolume, float azimuthRadians, float elevationY, float horizontalDist, float sourceRadius);

	/**
	 * @brief Dynamically updates 3D OpenAL position, distance volume, and wall occlusion as the listener moves.
	 * @return false when the source is no longer actively playing and should be removed from tracking.
	 */
	bool UpdateSpatialState(float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY));

	/**
	 * @brief Stop playing the sound
	 */
	void Stop();

	void SetVolume(int logVolume, int logMin, int logMax);
	void SetFadeScale(float fadeScale);
	void SetStereoPosition(int logPan);

	void Mute();
	void Unmute();

	/**
	 * @return Audio duration in ms
	 */
	int GetLength() const;

	/**
	 * @return Exact current playback position in ms if supported by the active backend (OpenAL).
	 */
	std::optional<std::uint64_t> GetPlaybackPositionMs() const;

	/**
	 * @brief Seek playback position to the given millisecond offset (wrapping modulo track duration).
	 */
	bool SeekToMs(std::uint64_t posMs);

private:
	static constexpr std::size_t kInvalidVoiceSlot = static_cast<std::size_t>(-1);

	friend struct OpenAlBuffer;
	friend struct OpenAlRuntime;
	friend struct OpenAlStream;
	friend void DeinitOpenAlVoicePool();
	friend void RefreshOpenAlActiveVoicesReverb();
	friend void RefreshOpenAlActiveVoicesGain();
	friend void RefreshOpenAlWeatherLoopRouting();
	friend void PumpOpenAlStreams();
	friend void UpdateOpenAlSpatialSources(float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY));

	bool PlayOpenAl(bool use3DSpatial, float posX, float posY, float posZ, float tileDist, bool applyReverb, bool isOccluded, int numIterations, OpenAlVoicePriority priority, bool trackSpatial, int worldX, int worldY, int userVolume, float sourceRadius = 0.0F);
	bool PlayOpenAlStream(int numIterations, OpenAlVoicePriority priority);
	bool PlayAulib(int numIterations);
	bool RefillOpenAlStreamLocked(OpenAlRuntime &runtime);
	bool UpdateSpatialStateLocked(OpenAlRuntime &runtime, float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY));
	void ApplyGainLocked(OpenAlRuntime &runtime);
	void ApplyDirectLowPassFilterLocked(OpenAlRuntime &runtime);
	void UnregisterSpatialTracking();
	void UnregisterSpatialTrackingLocked(OpenAlRuntime &runtime);
	void ReleaseVoice();
	void ReleaseVoiceLocked(OpenAlRuntime &runtime, bool clearSpatialTracking);
	int SetChunkAulibFallback(ArraySharedPtr<std::uint8_t> fileData, std::size_t dwBytes, bool isMp3);
	int SetChunkStreamAulibFallback(std::string filePath, bool isMp3, bool logErrors);

	// OpenAL Soft fields for low-latency 3D/HRTF/EFX playback (lazy pooled voices):
	std::shared_ptr<OpenAlBuffer> al_buffer_;
	std::shared_ptr<OpenAlStream> al_stream_;
	std::shared_ptr<OpenAlRuntime> al_runtime_;
	std::size_t al_voice_slot_ = kInvalidVoiceSlot;
	OpenAlVoicePriority voice_priority_ = OpenAlVoicePriority::OneShotSfx;
	bool surround_weather_loop_ = false;
	std::optional<std::uint64_t> pending_seek_ms_;
	float saved_gain_ = 1.0F;
	float fade_scale_ = 1.0F;
	bool muted_ = false;
	bool direct_lowpass_enabled_ = false;
	float direct_lowpass_gain_ = 1.0F;
	float direct_lowpass_gainhf_ = 1.0F;
	bool spatial_tracked_ = false;
	int spatial_world_x_ = 0;
	int spatial_world_y_ = 0;
	int spatial_user_volume_ = 0;
	bool spatial_apply_reverb_ = false;
	bool spatial_last_occluded_ = false;
	bool spatial_last_reverb_attached_ = false;
	float spatial_last_wet_gain_ = -1.0F;
	float spatial_last_wet_gain_hf_ = -1.0F;

	// Non-streaming fallback audio fields:
	ArraySharedPtr<std::uint8_t> file_data_;
	std::size_t file_data_size_ = 0;

	// Set for streaming audio to allow for duplicating it:
	std::string file_path_;

	bool isMp3_ = false;

	std::unique_ptr<Aulib::Stream> stream_;
};

} // namespace devilution
