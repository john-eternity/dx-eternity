#ifndef AL_LIBTYPE_STATIC
#define AL_LIBTYPE_STATIC
#endif
#ifndef AL_ALEXT_PROTOTYPES
#define AL_ALEXT_PROTOTYPES
#endif

#include "utils/soundsample.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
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
#include "engine/sound.h"
#include "options.h"
#include "utils/aulib.hpp"
#include "utils/log.hpp"
#include "utils/math.h"
#include "utils/stubs.h"

namespace devilution {

struct OpenAlBuffer {
	ALuint monoId = 0;
	ALuint stereoId = 0;
	int durationMs = 0;
	int channels = 1;
	int sampleRate = 22050;

	~OpenAlBuffer()
	{
		if (IsOpenAlActive()) {
			if (monoId != 0)
				alDeleteBuffers(1, &monoId);
			if (stereoId != 0 && stereoId != monoId)
				alDeleteBuffers(1, &stereoId);
		}
	}
};

namespace {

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

/**
 * @brief Decodes raw WAV or MP3 memory directly via dr_wav / dr_mp3 into native 16-bit PCM frames
 * and creates both a mono buffer (for 3D positional HRTF/surround spatialization) and a stereo
 * buffer (for direct uncolored 2D UI/inventory/player-centered playback that bypasses HRTF).
 */
std::shared_ptr<OpenAlBuffer> DecodeMemoryToOpenAlBuffer(const std::uint8_t *data, std::size_t dwBytes, bool isMp3)
{
	if (data == nullptr || dwBytes == 0)
		return nullptr;

	int channels = 0;
	int sampleRate = 0;
	std::vector<std::int16_t> pcm;

	if (!isMp3) {
		drwav wav;
		if (!drwav_init_memory(&wav, data, dwBytes, nullptr))
			return nullptr;

		channels = static_cast<int>(wav.channels);
		sampleRate = static_cast<int>(wav.sampleRate);
		if ((channels != 1 && channels != 2) || sampleRate <= 0 || wav.totalPCMFrameCount == 0) {
			drwav_uninit(&wav);
			return nullptr;
		}

		const drwav_uint64 totalFrames = wav.totalPCMFrameCount;
		pcm.resize(static_cast<std::size_t>(totalFrames * static_cast<drwav_uint64>(channels)));
		const drwav_uint64 framesRead = drwav_read_pcm_frames_s16(&wav, totalFrames, pcm.data());
		drwav_uninit(&wav);

		if (framesRead == 0)
			return nullptr;
		pcm.resize(static_cast<std::size_t>(framesRead * static_cast<drwav_uint64>(channels)));
	} else {
		drmp3 mp3;
		if (!drmp3_init_memory(&mp3, data, dwBytes, nullptr))
			return nullptr;

		channels = static_cast<int>(mp3.channels);
		sampleRate = static_cast<int>(mp3.sampleRate);
		if ((channels != 1 && channels != 2) || sampleRate <= 0) {
			drmp3_uninit(&mp3);
			return nullptr;
		}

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

		if (pcm.empty())
			return nullptr;
	}

	auto buffer = std::make_shared<OpenAlBuffer>();
	ALuint ids[2] = { 0, 0 };
	alGetError();
	alGenBuffers(2, ids);
	if (alGetError() != AL_NO_ERROR || ids[0] == 0 || ids[1] == 0) {
		if (ids[0] != 0 || ids[1] != 0)
			alDeleteBuffers(2, ids);
		return nullptr;
	}
	buffer->monoId = ids[0];
	buffer->stereoId = ids[1];

	if (channels == 1) {
		alBufferData(buffer->monoId, AL_FORMAT_MONO16, pcm.data(), static_cast<ALsizei>(pcm.size() * sizeof(std::int16_t)), static_cast<ALsizei>(sampleRate));
		std::vector<std::int16_t> stereoPcm(pcm.size() * 2);
		for (std::size_t i = 0; i < pcm.size(); ++i) {
			stereoPcm[i * 2] = pcm[i];
			stereoPcm[i * 2 + 1] = pcm[i];
		}
		alBufferData(buffer->stereoId, AL_FORMAT_STEREO16, stereoPcm.data(), static_cast<ALsizei>(stereoPcm.size() * sizeof(std::int16_t)), static_cast<ALsizei>(sampleRate));
	} else {
		alBufferData(buffer->stereoId, AL_FORMAT_STEREO16, pcm.data(), static_cast<ALsizei>(pcm.size() * sizeof(std::int16_t)), static_cast<ALsizei>(sampleRate));
		const std::size_t frameCount = pcm.size() / 2;
		std::vector<std::int16_t> monoPcm(frameCount);
		for (std::size_t i = 0; i < frameCount; ++i) {
			monoPcm[i] = static_cast<std::int16_t>((static_cast<int>(pcm[i * 2]) + static_cast<int>(pcm[i * 2 + 1])) / 2);
		}
		alBufferData(buffer->monoId, AL_FORMAT_MONO16, monoPcm.data(), static_cast<ALsizei>(monoPcm.size() * sizeof(std::int16_t)), static_cast<ALsizei>(sampleRate));
	}

	if (alGetError() != AL_NO_ERROR) {
		return nullptr;
	}

	buffer->channels = channels;
	buffer->sampleRate = sampleRate;
	buffer->durationMs = static_cast<int>((pcm.size() / static_cast<std::size_t>(channels) * 1000ULL) / static_cast<std::size_t>(sampleRate));
	return buffer;
}

std::vector<SoundSample *> gTrackedSpatialSamples;

void RegisterTrackedSpatialSample(SoundSample *sample)
{
	if (std::find(gTrackedSpatialSamples.begin(), gTrackedSpatialSamples.end(), sample) == gTrackedSpatialSamples.end()) {
		gTrackedSpatialSamples.push_back(sample);
	}
}

void UnregisterTrackedSpatialSample(SoundSample *sample)
{
	auto it = std::find(gTrackedSpatialSamples.begin(), gTrackedSpatialSamples.end(), sample);
	if (it != gTrackedSpatialSamples.end()) {
		*it = gTrackedSpatialSamples.back();
		gTrackedSpatialSamples.pop_back();
	}
}

void ComputeOpenAlSpatialPosition(float deltaX, float deltaY, float &outX, float &outY, float &outZ)
{
	// Diablo 1 isometric projection maps world tile offsets onto screen space as:
	//   screenX ∝ (deltaX - deltaY)  [+X = Right / East, -X = Left / West]
	//   screenY ∝ (deltaX + deltaY)  [-Z = Up / North / Front, +Z = Down / South / Behind]
	// Using a 0.55 vertical-to-horizontal depth ratio matches Diablo's 2:1 isometric screen angle
	// across all 360 degrees (pure E/W at +-90 deg, NE/SE corridors at +-61 / +-119 deg, N/S at 0 / 180 deg).
	// A gentle floor-plane elevation offset near the player prevents abrupt azimuth snaps when
	// walking directly across a sound source while fading to the horizontal ear plane at distance.
	const float horiz = deltaX - deltaY;
	const float vert = deltaX + deltaY;
	outX = horiz * 0.90F;
	outZ = vert * 0.50F;
	const float horizontalDist = std::hypot(outX, outZ);
	outY = -0.45F / (1.0F + 0.50F * horizontalDist);
}

void ApplyOpenAlSourceEfx(ALuint source, bool use3DSpatial, bool applyReverb, bool isOccluded)
{
	const ALuint efxSlot = GetOpenAlEfxSlot();
	const ALuint occludedDirect = GetOpenAlOccludedDirectFilter();
	if (efxSlot == 0 && occludedDirect == 0)
		return;

	const ALuint directFilter = (use3DSpatial && isOccluded && occludedDirect != 0) ? occludedDirect : AL_FILTER_NULL;
	alSourcei(source, AL_DIRECT_FILTER, static_cast<ALint>(directFilter));

	if (efxSlot != 0 && applyReverb && *sgOptions.Audio.efxReverb != ReverbLevel::Off) {
		const ALuint sendFilter = use3DSpatial
		    ? (isOccluded ? GetOpenAlOccludedSendFilter() : AL_FILTER_NULL)
		    : GetOpenAlStereoSendFilter();
		alSource3i(source, AL_AUXILIARY_SEND_FILTER, static_cast<ALint>(efxSlot), 0, static_cast<ALint>(sendFilter));
	} else if (efxSlot != 0) {
		alSource3i(source, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
	}
}

ALuint CreateOpenAlSource(ALuint bufferId)
{
	alGetError();
	ALuint source = 0;
	alGenSources(1, &source);
	if (alGetError() != AL_NO_ERROR || source == 0)
		return 0;

	alSourcei(source, AL_BUFFER, static_cast<ALint>(bufferId));
	alSourcef(source, AL_PITCH, 1.0F);
	alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
	alSourcef(source, AL_ROLLOFF_FACTOR, 0.0F);
	alSourcef(source, AL_SOURCE_RADIUS, 0.0F);
	alSource3f(source, AL_POSITION, 0.0F, 0.0F, 0.0F);
	alSource3f(source, AL_VELOCITY, 0.0F, 0.0F, 0.0F);
	// Default every newly created stereo/2D source (including background music) to direct uncolored
	// channel routing so enabling HRTF never collapses stereo music into narrow +-30 deg virtual speakers.
	alSourcei(source, AL_DIRECT_CHANNELS_SOFT, AL_REMIX_UNMATCHED_SOFT);
	alSourcei(source, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);

	// Use OpenAL Soft's highest-quality 24-point band-limited sinc resampler (BSinc24)
	const ALint numResamplers = alGetInteger(AL_NUM_RESAMPLERS_SOFT);
	if (numResamplers > 0) {
		alSourcei(source, AL_SOURCE_RESAMPLER_SOFT, numResamplers - 1);
	}
	alGetError();
	return source;
}

} // namespace

SoundSample::SoundSample(SoundSample &&other) noexcept
    : al_buffer_(std::move(other.al_buffer_))
    , al_source_(std::exchange(other.al_source_, 0))
    , saved_gain_(other.saved_gain_)
    , fade_scale_(other.fade_scale_)
    , muted_(other.muted_)
    , spatial_tracked_(std::exchange(other.spatial_tracked_, false))
    , spatial_world_x_(other.spatial_world_x_)
    , spatial_world_y_(other.spatial_world_y_)
    , spatial_user_volume_(other.spatial_user_volume_)
    , spatial_apply_reverb_(other.spatial_apply_reverb_)
    , spatial_last_occluded_(other.spatial_last_occluded_)
    , spatial_last_reverb_attached_(other.spatial_last_reverb_attached_)
    , file_data_(std::move(other.file_data_))
    , file_data_size_(std::exchange(other.file_data_size_, 0))
    , file_path_(std::move(other.file_path_))
    , isMp3_(other.isMp3_)
    , stream_(std::move(other.stream_))
{
	if (spatial_tracked_) {
		UnregisterTrackedSpatialSample(&other);
		RegisterTrackedSpatialSample(this);
	}
}

SoundSample &SoundSample::operator=(SoundSample &&other) noexcept
{
	if (this == &other)
		return *this;

	Release();
	al_buffer_ = std::move(other.al_buffer_);
	al_source_ = std::exchange(other.al_source_, 0);
	saved_gain_ = other.saved_gain_;
	fade_scale_ = other.fade_scale_;
	muted_ = other.muted_;
	spatial_tracked_ = std::exchange(other.spatial_tracked_, false);
	spatial_world_x_ = other.spatial_world_x_;
	spatial_world_y_ = other.spatial_world_y_;
	spatial_user_volume_ = other.spatial_user_volume_;
	spatial_apply_reverb_ = other.spatial_apply_reverb_;
	spatial_last_occluded_ = other.spatial_last_occluded_;
	spatial_last_reverb_attached_ = other.spatial_last_reverb_attached_;
	file_data_ = std::move(other.file_data_);
	file_data_size_ = std::exchange(other.file_data_size_, 0);
	file_path_ = std::move(other.file_path_);
	isMp3_ = other.isMp3_;
	stream_ = std::move(other.stream_);

	if (spatial_tracked_) {
		UnregisterTrackedSpatialSample(&other);
		RegisterTrackedSpatialSample(this);
	}
	return *this;
}

SoundSample::~SoundSample()
{
	Release();
}

void SoundSample::UnregisterSpatialTracking()
{
	if (spatial_tracked_) {
		UnregisterTrackedSpatialSample(this);
		spatial_tracked_ = false;
	}
}

void SoundSample::Release()
{
	UnregisterSpatialTracking();
	if (al_source_ != 0) {
		if (IsOpenAlActive()) {
			alSourceStop(al_source_);
			alSourcei(al_source_, AL_BUFFER, 0);
			alDeleteSources(1, &al_source_);
		}
		al_source_ = 0;
	}
	al_buffer_ = nullptr;
	stream_ = nullptr;
	file_data_ = nullptr;
	file_data_size_ = 0;
	fade_scale_ = 1.0F;
	muted_ = false;
}

bool SoundSample::IsPlaying()
{
	if (al_source_ != 0 && IsOpenAlActive()) {
		ALint state = AL_STOPPED;
		alGetSourcei(al_source_, AL_SOURCE_STATE, &state);
		return state == AL_PLAYING;
	}
	return stream_ && stream_->isPlaying();
}

bool SoundSample::PlayInternal(int numIterations)
{
	if (al_source_ != 0 && IsOpenAlActive()) {
		alGetError();
		alSourcef(al_source_, AL_PITCH, 1.0F);
		alSourcef(al_source_, AL_GAIN, (muted_ || !sound_is_window_focused()) ? 0.0F : (saved_gain_ * fade_scale_));
		alSourcei(al_source_, AL_LOOPING, numIterations == 0 ? AL_TRUE : AL_FALSE);
		alSourcePlay(al_source_);
		return alGetError() == AL_NO_ERROR;
	}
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

bool SoundSample::Play(int numIterations)
{
	UnregisterSpatialTracking();
	if (al_source_ != 0 && al_buffer_ != nullptr && IsOpenAlActive()) {
		ALint currentBuffer = 0;
		alGetSourcei(al_source_, AL_BUFFER, &currentBuffer);
		if (static_cast<ALuint>(currentBuffer) != al_buffer_->stereoId) {
			alSourceStop(al_source_);
			alSourcei(al_source_, AL_BUFFER, static_cast<ALint>(al_buffer_->stereoId));
		}
		alSourcei(al_source_, AL_SOURCE_RELATIVE, AL_TRUE);
		alSourcei(al_source_, AL_DIRECT_CHANNELS_SOFT, AL_REMIX_UNMATCHED_SOFT);
		alSourcei(al_source_, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
		alSource3f(al_source_, AL_POSITION, 0.0F, 0.0F, 0.0F);
		ApplyOpenAlSourceEfx(al_source_, /*use3DSpatial=*/false, /*applyReverb=*/false, /*isOccluded=*/false);
	}
	return PlayInternal(numIterations);
}

bool SoundSample::PlayWith3D(int logSoundVolume, int logUserVolume, int logPan, int deltaX, int deltaY, bool isPositional, bool applyReverb, bool isOccluded, bool loop, int worldX, int worldY)
{
	const int combinedLogVol = logSoundVolume + logUserVolume * (ATTENUATION_MIN / VOLUME_MIN);
	SetVolume(combinedLogVol, ATTENUATION_MIN, 0);

	if (al_source_ != 0 && al_buffer_ != nullptr && IsOpenAlActive()) {
		const bool use3DSpatial = isPositional && (deltaX != 0 || deltaY != 0);
		const ALuint targetBufferId = use3DSpatial ? al_buffer_->monoId : al_buffer_->stereoId;

		ALint currentBuffer = 0;
		alGetSourcei(al_source_, AL_BUFFER, &currentBuffer);
		if (static_cast<ALuint>(currentBuffer) != targetBufferId) {
			alSourceStop(al_source_);
			alSourcei(al_source_, AL_BUFFER, static_cast<ALint>(targetBufferId));
		}

		if (use3DSpatial) {
			float posX = 0.0F;
			float posY = 0.0F;
			float posZ = 0.0F;
			ComputeOpenAlSpatialPosition(static_cast<float>(deltaX), static_cast<float>(deltaY), posX, posY, posZ);

			alSourcei(al_source_, AL_SOURCE_RELATIVE, AL_TRUE);
			alSourcei(al_source_, AL_DIRECT_CHANNELS_SOFT, AL_FALSE);
			alSourcei(al_source_, AL_SOURCE_SPATIALIZE_SOFT, AL_TRUE);
			alSourcef(al_source_, AL_SOURCE_RADIUS, 0.0F);
			alSource3f(al_source_, AL_POSITION, posX, posY, posZ);
		} else {
			// 2D UI, inventory, town speech, and player-centered sounds (delta == 0,0) use the stereo buffer
			// with AL_REMIX_UNMATCHED_SOFT and AL_SOURCE_SPATIALIZE_SOFT=AL_FALSE to bypass HRTF coloration completely.
			alSourcei(al_source_, AL_SOURCE_RELATIVE, AL_TRUE);
			alSourcei(al_source_, AL_DIRECT_CHANNELS_SOFT, AL_REMIX_UNMATCHED_SOFT);
			alSourcei(al_source_, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
			alSource3f(al_source_, AL_POSITION, 0.0F, 0.0F, 0.0F);
		}

		ApplyOpenAlSourceEfx(al_source_, use3DSpatial, applyReverb, isOccluded);

		const bool played = PlayInternal(loop ? 0 : 1);
		if (played && use3DSpatial && (worldX != 0 || worldY != 0)) {
			spatial_world_x_ = worldX;
			spatial_world_y_ = worldY;
			spatial_user_volume_ = logUserVolume;
			spatial_apply_reverb_ = applyReverb;
			spatial_last_occluded_ = isOccluded;
			spatial_last_reverb_attached_ = applyReverb && (*sgOptions.Audio.efxReverb != ReverbLevel::Off);
			spatial_tracked_ = true;
			RegisterTrackedSpatialSample(this);
		} else {
			UnregisterSpatialTracking();
		}
		return played;
	}

	UnregisterSpatialTracking();
	SetStereoPosition(logPan);
	return PlayInternal(loop ? 0 : 1);
}

bool SoundSample::UpdateSpatialState(float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY))
{
	if (!spatial_tracked_ || al_source_ == 0 || !IsOpenAlActive()) {
		spatial_tracked_ = false;
		return false;
	}

	ALint state = AL_STOPPED;
	alGetSourcei(al_source_, AL_SOURCE_STATE, &state);
	if (state != AL_PLAYING) {
		spatial_tracked_ = false;
		return false;
	}

	const float deltaX = static_cast<float>(spatial_world_x_) - listenerTileX;
	const float deltaY = static_cast<float>(spatial_world_y_) - listenerTileY;

	float posX = 0.0F;
	float posY = 0.0F;
	float posZ = 0.0F;
	ComputeOpenAlSpatialPosition(deltaX, deltaY, posX, posY, posZ);
	alSource3f(al_source_, AL_POSITION, posX, posY, posZ);

	const float tileDist = std::hypot(deltaX, deltaY);
	const int liveSoundVol = static_cast<int>(std::lround(tileDist * -64.0F));
	if (liveSoundVol <= ATTENUATION_MIN) {
		saved_gain_ = 0.0F;
		alSourcef(al_source_, AL_GAIN, 0.0F);
	} else {
		const int combinedLogVol = liveSoundVol + spatial_user_volume_ * (ATTENUATION_MIN / VOLUME_MIN);
		SetVolume(combinedLogVol, ATTENUATION_MIN, 0);
	}

	const bool wantReverbAttached = spatial_apply_reverb_ && (*sgOptions.Audio.efxReverb != ReverbLevel::Off);
	const bool liveOccluded = allowOcclusion && (isOccludedAt != nullptr) && (tileDist > 4.0F)
	    && isOccludedAt(spatial_world_x_, spatial_world_y_);
	if (liveOccluded != spatial_last_occluded_ || wantReverbAttached != spatial_last_reverb_attached_) {
		ApplyOpenAlSourceEfx(al_source_, /*use3DSpatial=*/true, spatial_apply_reverb_, liveOccluded);
		spatial_last_occluded_ = liveOccluded;
		spatial_last_reverb_attached_ = wantReverbAttached;
	}

	return true;
}

void UpdateOpenAlSpatialSources(float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY))
{
	if (!IsOpenAlActive() || gTrackedSpatialSamples.empty())
		return;

	alDeferUpdatesSOFT();
	size_t i = 0;
	while (i < gTrackedSpatialSamples.size()) {
		SoundSample *sample = gTrackedSpatialSamples[i];
		if (sample == nullptr || !sample->UpdateSpatialState(listenerTileX, listenerTileY, allowOcclusion, isOccludedAt)) {
			gTrackedSpatialSamples[i] = gTrackedSpatialSamples.back();
			gTrackedSpatialSamples.pop_back();
		} else {
			++i;
		}
	}
	alProcessUpdatesSOFT();
}

void SoundSample::Stop()
{
	UnregisterSpatialTracking();
	if (al_source_ != 0 && IsOpenAlActive()) {
		alSourceStop(al_source_);
		alSourcei(al_source_, AL_LOOPING, AL_FALSE);
		return;
	}
	if (stream_)
		stream_->stop();
}

void SoundSample::Mute()
{
	muted_ = true;
	if (al_source_ != 0 && IsOpenAlActive()) {
		alSourcef(al_source_, AL_GAIN, 0.0F);
		return;
	}
	if (stream_)
		stream_->mute();
}

void SoundSample::Unmute()
{
	muted_ = false;
	const bool allowAudio = sound_is_window_focused();
	if (al_source_ != 0 && IsOpenAlActive()) {
		alSourcef(al_source_, AL_GAIN, allowAudio ? (saved_gain_ * fade_scale_) : 0.0F);
		return;
	}
	if (stream_) {
		if (allowAudio)
			stream_->unmute();
		else
			stream_->mute();
	}
}

int SoundSample::DuplicateFrom(const SoundSample &other)
{
	if (other.al_buffer_ != nullptr && IsOpenAlActive()) {
		Release();
		al_buffer_ = other.al_buffer_;
		al_source_ = CreateOpenAlSource(al_buffer_->stereoId);
		if (al_source_ == 0) {
			al_buffer_ = nullptr;
			return -1;
		}
		return 0;
	}
	if (other.IsStreaming())
		return SetChunkStream(other.file_path_, other.isMp3_);
	return SetChunk(other.file_data_, other.file_data_size_, other.isMp3_);
}

int SoundSample::SetChunkStream(std::string filePath, bool isMp3, bool logErrors)
{
	Release();

	// Decode speech/boss taunt and ambient weather loop streams (< 16 MB) directly into OpenAL Soft
	if (IsOpenAlActive()) {
		AssetRef ref = FindAsset(filePath.c_str());
		if (ref.ok() && ref.size() > 0 && ref.size() <= 16 * 1024 * 1024) {
			const std::size_t size = ref.size();
			AssetHandle assetHandle = OpenAsset(std::move(ref));
			if (assetHandle.ok()) {
				auto rawData = MakeArraySharedPtr<std::uint8_t>(size);
				if (assetHandle.read(rawData.get(), size)) {
					al_buffer_ = DecodeMemoryToOpenAlBuffer(rawData.get(), size, isMp3);
					if (al_buffer_ != nullptr) {
						al_source_ = CreateOpenAlSource(al_buffer_->stereoId);
						if (al_source_ != 0) {
							file_path_ = std::move(filePath);
							isMp3_ = isMp3;
							return 0;
						}
						al_buffer_ = nullptr;
					}
				}
			}
		}
	}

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

int SoundSample::SetChunk(ArraySharedPtr<std::uint8_t> fileData, std::size_t dwBytes, bool isMp3)
{
	Release();
	isMp3_ = isMp3;

	if (IsOpenAlActive()) {
		al_buffer_ = DecodeMemoryToOpenAlBuffer(fileData.get(), dwBytes, isMp3_);
		if (al_buffer_ != nullptr) {
			al_source_ = CreateOpenAlSource(al_buffer_->stereoId);
			if (al_source_ != 0) {
				return 0;
			}
			al_buffer_ = nullptr;
		}
	}

	file_data_ = std::move(fileData);
	file_data_size_ = dwBytes;
	SDL_RWops *buf = SDL_RWFromConstMem(file_data_.get(), static_cast<int>(dwBytes));
	if (buf == nullptr) {
		return -1;
	}

	stream_ = CreateStream(buf, isMp3_);
	if (!stream_ || !stream_->open()) {
		stream_ = nullptr;
		file_data_ = nullptr;
		LogError(LogCategory::Audio, "Aulib::Stream::open (from SoundSample::SetChunk): {}", SDL_GetError());
		return -1;
	}

	return 0;
}

void SoundSample::SetVolume(int logVolume, int logMin, int logMax)
{
	saved_gain_ = clamp(VolumeLogToLinear(logVolume, logMin, logMax), 0.0F, 1.0F);
	const float effectiveGain = saved_gain_ * fade_scale_;
	const bool shouldMute = muted_ || !sound_is_window_focused();
	if (al_source_ != 0 && IsOpenAlActive()) {
		alSourcef(al_source_, AL_GAIN, shouldMute ? 0.0F : effectiveGain);
		return;
	}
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
	if (al_source_ != 0 && IsOpenAlActive()) {
		alSourcef(al_source_, AL_GAIN, shouldMute ? 0.0F : effectiveGain);
		return;
	}
	if (stream_) {
		stream_->setVolume(effectiveGain);
		if (shouldMute)
			stream_->mute();
	}
}

void SoundSample::SetStereoPosition(int logPan)
{
	const float panLinear = PanLogToLinear(logPan);
	if (al_source_ != 0 && al_buffer_ != nullptr && IsOpenAlActive()) {
		if (logPan == 0) {
			ALint currentBuffer = 0;
			alGetSourcei(al_source_, AL_BUFFER, &currentBuffer);
			if (static_cast<ALuint>(currentBuffer) != al_buffer_->stereoId) {
				alSourceStop(al_source_);
				alSourcei(al_source_, AL_BUFFER, static_cast<ALint>(al_buffer_->stereoId));
			}
			alSourcei(al_source_, AL_DIRECT_CHANNELS_SOFT, AL_REMIX_UNMATCHED_SOFT);
			alSourcei(al_source_, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
			alSource3f(al_source_, AL_POSITION, 0.0F, 0.0F, 0.0F);
		} else {
			ALint currentBuffer = 0;
			alGetSourcei(al_source_, AL_BUFFER, &currentBuffer);
			if (static_cast<ALuint>(currentBuffer) != al_buffer_->monoId) {
				alSourceStop(al_source_);
				alSourcei(al_source_, AL_BUFFER, static_cast<ALint>(al_buffer_->monoId));
			}
			alSourcei(al_source_, AL_DIRECT_CHANNELS_SOFT, AL_FALSE);
			alSourcei(al_source_, AL_SOURCE_SPATIALIZE_SOFT, AL_TRUE);
			alSource3f(al_source_, AL_POSITION, panLinear * 2.5F, 0.0F, -1.5F);
		}
		return;
	}
	if (stream_)
		stream_->setStereoPosition(panLinear);
}

int SoundSample::GetLength() const
{
	if (al_buffer_ != nullptr)
		return al_buffer_->durationMs;
	if (!stream_)
		return 0;
	return std::chrono::duration_cast<std::chrono::milliseconds>(stream_->duration()).count();
}

std::optional<std::uint64_t> SoundSample::GetPlaybackPositionMs() const
{
	if (al_source_ != 0 && IsOpenAlActive()) {
		ALfloat secOffset = 0.0F;
		alGetError();
		alGetSourcef(al_source_, AL_SEC_OFFSET, &secOffset);
		if (alGetError() == AL_NO_ERROR && secOffset >= 0.0F) {
			return static_cast<std::uint64_t>(secOffset * 1000.0F);
		}
	}
	return std::nullopt;
}

bool SoundSample::SeekToMs(std::uint64_t posMs)
{
	const int lengthMs = GetLength();
	if (lengthMs > 0) {
		posMs %= static_cast<std::uint64_t>(lengthMs);
	}
	if (al_source_ != 0 && IsOpenAlActive()) {
		alGetError();
		alSourcef(al_source_, AL_SEC_OFFSET, static_cast<float>(posMs) * 0.001F);
		return alGetError() == AL_NO_ERROR;
	}
	if (stream_) {
		return stream_->seekToTime(std::chrono::milliseconds(posMs));
	}
	return false;
}

} // namespace devilution
