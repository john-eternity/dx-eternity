/**
 * @file sound.cpp
 *
 * Implementation of functions setting up the audio pipeline (OpenAL Soft + EFX + HRTF).
 */
#ifndef AL_LIBTYPE_STATIC
#define AL_LIBTYPE_STATIC
#endif
#ifndef AL_ALEXT_PROTOTYPES
#define AL_ALEXT_PROTOTYPES
#endif

#include "engine/sound.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>
#include <AL/efx-presets.h>
#include <AL/efx.h>
#include <SDL.h>

#include "engine/assets.hpp"
#include "engine/audio_config_utils.hpp"
#include "init.h"
#include "levels/gendung.h"
#include "options.h"
#include "utils/log.hpp"
#include "utils/math.h"
#include "utils/sdl_mutex.h"
#include "utils/stdcompat/algorithm.hpp"
#include "utils/stdcompat/optional.hpp"
#include "utils/stdcompat/shared_ptr_array.hpp"
#include "utils/str_cat.hpp"
#include "utils/stubs.h"

namespace devilution {

bool gbSndInited;
/** The active background music track id. */
_music_id sgnMusicTrack = NUM_MUSIC;

bool gbMusicOn = true;
/** Specifies whether sound effects are enabled. */
bool gbSoundOn = true;

namespace {

ALCdevice *gAlDevice = nullptr;
ALCcontext *gAlContext = nullptr;
ALuint gEfxSlot = 0;
ALuint gEfxEffect = 0;
ALuint gFilterOccludedDirect = 0;
ALuint gFilterOccludedSend = 0;
ALuint gFilterStereoSend = 0;
dungeon_type gActiveReverbDungeon = DTYPE_NONE;
std::atomic<bool> gSoundWindowFocused { true };
std::atomic<bool> gOpenAlHrtfActive { false };
std::atomic<bool> gOpenAlMultichannelSurroundActive { false };

float GetOpenAlReverbGain()
{
	switch (*sgOptions.Audio.efxReverb) {
	case ReverbLevel::High:
		return 0.94F;
	case ReverbLevel::Normal:
		return 0.68F;
	case ReverbLevel::Off:
	default:
		return 0.0F;
	}
}

void LoadEaxReverbPreset(ALuint effect, const EFXEAXREVERBPROPERTIES &preset, float highGainTrim)
{
	const bool isHigh = (*sgOptions.Audio.efxReverb == ReverbLevel::High);
	const float gainScale = isHigh ? (1.12F * highGainTrim) : 0.92F;
	const float reflScale = isHigh ? 1.15F : 0.95F;
	const float lateScale = isHigh ? 1.14F : 0.86F;
	const float decayScale = isHigh ? 1.06F : 0.88F;
	const float scaledGain = clamp(preset.flGain * gainScale, 0.0F, 1.0F);
	const float scaledDecayTime = clamp(preset.flDecayTime * decayScale, 0.1F, 20.0F);

	alGetError();
	alEffecti(effect, AL_EFFECT_TYPE, AL_EFFECT_EAXREVERB);
	if (alGetError() == AL_NO_ERROR) {
		alEffectf(effect, AL_EAXREVERB_DENSITY, clamp(preset.flDensity, 0.0F, 1.0F));
		alEffectf(effect, AL_EAXREVERB_DIFFUSION, clamp(preset.flDiffusion, 0.0F, 1.0F));
		alEffectf(effect, AL_EAXREVERB_GAIN, scaledGain);
		alEffectf(effect, AL_EAXREVERB_GAINHF, clamp(preset.flGainHF, 0.0F, 1.0F));
		alEffectf(effect, AL_EAXREVERB_GAINLF, clamp(preset.flGainLF, 0.0F, 1.0F));
		alEffectf(effect, AL_EAXREVERB_DECAY_TIME, scaledDecayTime);
		alEffectf(effect, AL_EAXREVERB_DECAY_HFRATIO, clamp(preset.flDecayHFRatio, 0.1F, 2.0F));
		alEffectf(effect, AL_EAXREVERB_DECAY_LFRATIO, clamp(preset.flDecayLFRatio, 0.1F, 2.0F));
		alEffectf(effect, AL_EAXREVERB_REFLECTIONS_GAIN, clamp(preset.flReflectionsGain * reflScale, 0.0F, 3.16F));
		alEffectf(effect, AL_EAXREVERB_REFLECTIONS_DELAY, clamp(preset.flReflectionsDelay, 0.0F, 0.3F));
		alEffectfv(effect, AL_EAXREVERB_REFLECTIONS_PAN, preset.flReflectionsPan);
		alEffectf(effect, AL_EAXREVERB_LATE_REVERB_GAIN, clamp(preset.flLateReverbGain * lateScale, 0.0F, 10.0F));
		alEffectf(effect, AL_EAXREVERB_LATE_REVERB_DELAY, clamp(preset.flLateReverbDelay, 0.0F, 0.1F));
		alEffectfv(effect, AL_EAXREVERB_LATE_REVERB_PAN, preset.flLateReverbPan);
		alEffectf(effect, AL_EAXREVERB_ECHO_TIME, clamp(preset.flEchoTime, 0.075F, 0.25F));
		alEffectf(effect, AL_EAXREVERB_ECHO_DEPTH, clamp(preset.flEchoDepth, 0.0F, 1.0F));
		alEffectf(effect, AL_EAXREVERB_MODULATION_TIME, clamp(preset.flModulationTime, 0.04F, 4.0F));
		alEffectf(effect, AL_EAXREVERB_MODULATION_DEPTH, clamp(preset.flModulationDepth, 0.0F, 1.0F));
		alEffectf(effect, AL_EAXREVERB_AIR_ABSORPTION_GAINHF, clamp(preset.flAirAbsorptionGainHF, 0.892F, 1.0F));
		alEffectf(effect, AL_EAXREVERB_HFREFERENCE, clamp(preset.flHFReference, 1000.0F, 20000.0F));
		alEffectf(effect, AL_EAXREVERB_LFREFERENCE, clamp(preset.flLFReference, 20.0F, 1000.0F));
		alEffectf(effect, AL_EAXREVERB_ROOM_ROLLOFF_FACTOR, clamp(preset.flRoomRolloffFactor, 0.0F, 10.0F));
		alEffecti(effect, AL_EAXREVERB_DECAY_HFLIMIT, preset.iDecayHFLimit);
		return;
	}

	alEffecti(effect, AL_EFFECT_TYPE, AL_EFFECT_REVERB);
	alEffectf(effect, AL_REVERB_DENSITY, clamp(preset.flDensity, 0.0F, 1.0F));
	alEffectf(effect, AL_REVERB_DIFFUSION, clamp(preset.flDiffusion, 0.0F, 1.0F));
	alEffectf(effect, AL_REVERB_GAIN, scaledGain);
	alEffectf(effect, AL_REVERB_GAINHF, clamp(preset.flGainHF, 0.0F, 1.0F));
	alEffectf(effect, AL_REVERB_DECAY_TIME, scaledDecayTime);
	alEffectf(effect, AL_REVERB_DECAY_HFRATIO, clamp(preset.flDecayHFRatio, 0.1F, 2.0F));
	alEffectf(effect, AL_REVERB_REFLECTIONS_GAIN, clamp(preset.flReflectionsGain * reflScale, 0.0F, 3.16F));
	alEffectf(effect, AL_REVERB_REFLECTIONS_DELAY, clamp(preset.flReflectionsDelay, 0.0F, 0.3F));
	alEffectf(effect, AL_REVERB_LATE_REVERB_GAIN, clamp(preset.flLateReverbGain * lateScale, 0.0F, 10.0F));
	alEffectf(effect, AL_REVERB_LATE_REVERB_DELAY, clamp(preset.flLateReverbDelay, 0.0F, 0.1F));
	alEffectf(effect, AL_REVERB_AIR_ABSORPTION_GAINHF, clamp(preset.flAirAbsorptionGainHF, 0.892F, 1.0F));
	alEffectf(effect, AL_REVERB_ROOM_ROLLOFF_FACTOR, clamp(preset.flRoomRolloffFactor, 0.0F, 10.0F));
	alEffecti(effect, AL_REVERB_DECAY_HFLIMIT, preset.iDecayHFLimit);
}

// Bespoke architectural EAX Reverb presets designed per Diablo / Hellfire biome.
// Rebalanced for distance-aware wet/dry sends: close melee stays crisp and localized while
// mid/far dungeon reflections remain cleanly distinct across Off, Normal, and High.
constexpr EFXEAXREVERBPROPERTIES kBiomePresetTown = {
	/* flDensity */ 0.65F, /* flDiffusion */ 0.62F, /* flGain */ 0.34F,
	/* flGainHF */ 0.52F, /* flGainLF */ 0.68F, /* flDecayTime */ 0.80F,
	/* flDecayHFRatio */ 0.48F, /* flDecayLFRatio */ 0.70F,
	/* flReflectionsGain */ 0.38F, /* flReflectionsDelay */ 0.018F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 0.40F, /* flLateReverbDelay */ 0.028F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.190F, /* flEchoDepth */ 0.10F,
	/* flModulationTime */ 0.25F, /* flModulationDepth */ 0.00F,
	/* flAirAbsorptionGainHF */ 0.992F, /* flHFReference */ 5000.0F, /* flLFReference */ 250.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetCathedral = {
	/* flDensity */ 1.00F, /* flDiffusion */ 0.94F, /* flGain */ 0.58F,
	/* flGainHF */ 0.74F, /* flGainLF */ 0.88F, /* flDecayTime */ 2.15F,
	/* flDecayHFRatio */ 0.72F, /* flDecayLFRatio */ 1.02F,
	/* flReflectionsGain */ 0.64F, /* flReflectionsDelay */ 0.022F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 0.96F, /* flLateReverbDelay */ 0.032F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.250F, /* flEchoDepth */ 0.00F,
	/* flModulationTime */ 0.25F, /* flModulationDepth */ 0.00F,
	/* flAirAbsorptionGainHF */ 0.994F, /* flHFReference */ 5000.0F, /* flLFReference */ 250.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetCatacombs = {
	/* flDensity */ 0.86F, /* flDiffusion */ 0.76F, /* flGain */ 0.60F,
	/* flGainHF */ 0.62F, /* flGainLF */ 0.92F, /* flDecayTime */ 1.50F,
	/* flDecayHFRatio */ 0.58F, /* flDecayLFRatio */ 1.06F,
	/* flReflectionsGain */ 0.84F, /* flReflectionsDelay */ 0.010F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 0.86F, /* flLateReverbDelay */ 0.018F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.140F, /* flEchoDepth */ 0.08F,
	/* flModulationTime */ 0.25F, /* flModulationDepth */ 0.00F,
	/* flAirAbsorptionGainHF */ 0.990F, /* flHFReference */ 5000.0F, /* flLFReference */ 220.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetCaves = {
	/* flDensity */ 0.92F, /* flDiffusion */ 0.68F, /* flGain */ 0.56F,
	/* flGainHF */ 0.66F, /* flGainLF */ 0.94F, /* flDecayTime */ 2.30F,
	/* flDecayHFRatio */ 0.64F, /* flDecayLFRatio */ 1.18F,
	/* flReflectionsGain */ 0.68F, /* flReflectionsDelay */ 0.028F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 0.92F, /* flLateReverbDelay */ 0.036F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.210F, /* flEchoDepth */ 0.22F,
	/* flModulationTime */ 0.35F, /* flModulationDepth */ 0.04F,
	/* flAirAbsorptionGainHF */ 0.986F, /* flHFReference */ 4800.0F, /* flLFReference */ 200.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetHell = {
	/* flDensity */ 1.00F, /* flDiffusion */ 0.84F, /* flGain */ 0.58F,
	/* flGainHF */ 0.52F, /* flGainLF */ 0.96F, /* flDecayTime */ 2.75F,
	/* flDecayHFRatio */ 0.54F, /* flDecayLFRatio */ 1.24F,
	/* flReflectionsGain */ 0.54F, /* flReflectionsDelay */ 0.036F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 0.96F, /* flLateReverbDelay */ 0.046F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.240F, /* flEchoDepth */ 0.18F,
	/* flModulationTime */ 1.40F, /* flModulationDepth */ 0.12F,
	/* flAirAbsorptionGainHF */ 0.978F, /* flHFReference */ 4200.0F, /* flLFReference */ 180.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetNest = {
	/* flDensity */ 0.74F, /* flDiffusion */ 0.72F, /* flGain */ 0.56F,
	/* flGainHF */ 0.36F, /* flGainLF */ 0.92F, /* flDecayTime */ 1.25F,
	/* flDecayHFRatio */ 0.34F, /* flDecayLFRatio */ 1.12F,
	/* flReflectionsGain */ 0.72F, /* flReflectionsDelay */ 0.009F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 0.80F, /* flLateReverbDelay */ 0.017F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.120F, /* flEchoDepth */ 0.05F,
	/* flModulationTime */ 0.95F, /* flModulationDepth */ 0.14F,
	/* flAirAbsorptionGainHF */ 0.972F, /* flHFReference */ 3600.0F, /* flLFReference */ 240.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetCrypt = {
	/* flDensity */ 1.00F, /* flDiffusion */ 0.92F, /* flGain */ 0.58F,
	/* flGainHF */ 0.84F, /* flGainLF */ 0.82F, /* flDecayTime */ 2.50F,
	/* flDecayHFRatio */ 0.88F, /* flDecayLFRatio */ 0.92F,
	/* flReflectionsGain */ 0.66F, /* flReflectionsDelay */ 0.024F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 0.95F, /* flLateReverbDelay */ 0.034F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.220F, /* flEchoDepth */ 0.10F,
	/* flModulationTime */ 0.25F, /* flModulationDepth */ 0.00F,
	/* flAirAbsorptionGainHF */ 0.996F, /* flHFReference */ 5500.0F, /* flLFReference */ 250.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

const char *AlcErrorToString(ALCenum err)
{
	switch (err) {
	case ALC_NO_ERROR:
		return "ALC_NO_ERROR";
	case ALC_INVALID_DEVICE:
		return "ALC_INVALID_DEVICE";
	case ALC_INVALID_CONTEXT:
		return "ALC_INVALID_CONTEXT";
	case ALC_INVALID_ENUM:
		return "ALC_INVALID_ENUM";
	case ALC_INVALID_VALUE:
		return "ALC_INVALID_VALUE";
	case ALC_OUT_OF_MEMORY:
		return "ALC_OUT_OF_MEMORY";
	default:
		return "ALC_UNKNOWN_ERROR";
	}
}

const char *OutputModeToString(ALCint mode)
{
	switch (mode) {
	case ALC_ANY_SOFT:
		return "ALC_ANY_SOFT";
	case ALC_MONO_SOFT:
		return "ALC_MONO_SOFT";
	case ALC_STEREO_SOFT:
		return "ALC_STEREO_SOFT";
	case ALC_STEREO_BASIC_SOFT:
		return "ALC_STEREO_BASIC_SOFT";
	case ALC_STEREO_UHJ_SOFT:
		return "ALC_STEREO_UHJ_SOFT";
	case ALC_STEREO_HRTF_SOFT:
		return "ALC_STEREO_HRTF_SOFT";
	case ALC_QUAD_SOFT:
		return "ALC_QUAD_SOFT";
	case ALC_SURROUND_5_1_SOFT:
		return "ALC_SURROUND_5_1_SOFT";
	case ALC_SURROUND_6_1_SOFT:
		return "ALC_SURROUND_6_1_SOFT";
	case ALC_SURROUND_7_1_SOFT:
		return "ALC_SURROUND_7_1_SOFT";
	default:
		return "UNKNOWN";
	}
}

const char *HrtfStatusToString(ALCint status)
{
	switch (status) {
	case ALC_HRTF_DISABLED_SOFT:
		return "DISABLED";
	case ALC_HRTF_ENABLED_SOFT:
		return "ENABLED";
	case ALC_HRTF_DENIED_SOFT:
		return "DENIED";
	case ALC_HRTF_REQUIRED_SOFT:
		return "REQUIRED";
	case ALC_HRTF_HEADPHONES_DETECTED_SOFT:
		return "HEADPHONES_DETECTED";
	case ALC_HRTF_UNSUPPORTED_FORMAT_SOFT:
		return "UNSUPPORTED_FORMAT";
	default:
		return "UNKNOWN";
	}
}

const char *AudioOutputModeToString(AudioOutputMode mode)
{
	switch (mode) {
	case AudioOutputMode::Auto:
		return "Auto";
	case AudioOutputMode::Speakers:
		return "Speakers";
	case AudioOutputMode::Headphones:
		return "Headphones";
	default:
		return "Auto";
	}
}

void BuildOpenAlContextAttrs(ALCdevice *device, ALCint (&attrs)[16])
{
	const bool hasHrtfExt = (alcIsExtensionPresent(device, "ALC_SOFT_HRTF") == ALC_TRUE);
	const bool hasOutputModeExt = (alcIsExtensionPresent(device, "ALC_SOFT_output_mode") == ALC_TRUE);
	BuildOpenAlContextAttributes(*sgOptions.Audio.audioOutput, *sgOptions.Audio.sampleRate, hasHrtfExt, hasOutputModeExt, attrs);
}

void RefreshOpenAlHrtfStatus(ALCdevice *device)
{
	if (device == nullptr) {
		gOpenAlHrtfActive.store(false, std::memory_order_release);
		gOpenAlMultichannelSurroundActive.store(false, std::memory_order_release);
		return;
	}

	if (alcIsExtensionPresent(device, "ALC_SOFT_HRTF") == ALC_TRUE) {
		ALCint hrtfStatus = ALC_HRTF_DISABLED_SOFT;
		alcGetIntegerv(device, ALC_HRTF_STATUS_SOFT, 1, &hrtfStatus);
		const bool active = (hrtfStatus == ALC_HRTF_ENABLED_SOFT
		    || hrtfStatus == ALC_HRTF_REQUIRED_SOFT
		    || hrtfStatus == ALC_HRTF_HEADPHONES_DETECTED_SOFT);
		gOpenAlHrtfActive.store(active, std::memory_order_release);
	} else {
		gOpenAlHrtfActive.store(false, std::memory_order_release);
	}

	if (alcIsExtensionPresent(device, "ALC_SOFT_output_mode") == ALC_TRUE) {
		ALCint outputMode = 0;
		alcGetIntegerv(device, ALC_OUTPUT_MODE_SOFT, 1, &outputMode);
		const bool multichannel = (outputMode == ALC_QUAD_SOFT
		    || outputMode == ALC_SURROUND_5_1_SOFT
		    || outputMode == ALC_SURROUND_6_1_SOFT
		    || outputMode == ALC_SURROUND_7_1_SOFT);
		gOpenAlMultichannelSurroundActive.store(multichannel, std::memory_order_release);
	} else {
		gOpenAlMultichannelSurroundActive.store(false, std::memory_order_release);
	}
}

void LogOpenAlNegotiatedCaps(ALCdevice *device)
{
	if (device == nullptr)
		return;

	const ALCchar *deviceName = nullptr;
	if (alcIsExtensionPresent(nullptr, "ALC_ENUMERATE_ALL_EXT") == ALC_TRUE) {
		deviceName = alcGetString(device, ALC_ALL_DEVICES_SPECIFIER);
	}
	if (deviceName == nullptr) {
		deviceName = alcGetString(device, ALC_DEVICE_SPECIFIER);
	}

	ALCint freq = 0;
	ALCint monoSources = 0;
	ALCint stereoSources = 0;
	ALCint maxAuxSends = 0;
	alcGetIntegerv(device, ALC_FREQUENCY, 1, &freq);
	alcGetIntegerv(device, ALC_MONO_SOURCES, 1, &monoSources);
	alcGetIntegerv(device, ALC_STEREO_SOURCES, 1, &stereoSources);
	alcGetIntegerv(device, ALC_MAX_AUXILIARY_SENDS, 1, &maxAuxSends);

	const char *outputModeStr = "UNSUPPORTED";
	ALCint outputMode = 0;
	if (alcIsExtensionPresent(device, "ALC_SOFT_output_mode") == ALC_TRUE) {
		alcGetIntegerv(device, ALC_OUTPUT_MODE_SOFT, 1, &outputMode);
		outputModeStr = OutputModeToString(outputMode);
	}

	const char *hrtfStatusStr = "UNSUPPORTED";
	const ALCchar *hrtfSpecifier = nullptr;
	if (alcIsExtensionPresent(device, "ALC_SOFT_HRTF") == ALC_TRUE) {
		ALCint hrtfStatus = ALC_HRTF_DISABLED_SOFT;
		alcGetIntegerv(device, ALC_HRTF_STATUS_SOFT, 1, &hrtfStatus);
		hrtfStatusStr = HrtfStatusToString(hrtfStatus);
		hrtfSpecifier = alcGetString(device, ALC_HRTF_SPECIFIER_SOFT);
	}

	LogInfo(LogCategory::Audio,
	    "OpenAL initialized: device='{}' requestedMode={} voicePool={} caps(mono={} stereo={} freq={}Hz auxSends={}) outputMode={} (0x{:x}) hrtf={} specifier='{}'",
	    deviceName != nullptr ? deviceName : "(unknown)",
	    AudioOutputModeToString(*sgOptions.Audio.audioOutput),
	    GetOpenAlVoicePoolSize(),
	    monoSources,
	    stereoSources,
	    freq,
	    maxAuxSends,
	    outputModeStr,
	    static_cast<unsigned int>(outputMode),
	    hrtfStatusStr,
	    hrtfSpecifier != nullptr ? hrtfSpecifier : "(none)");
}

void DeinitOpenAl();

void InitOpenAl()
{
	ResetOpenAlErrorThrottle();

	const std::string devOpt = *sgOptions.Audio.device;
	gAlDevice = alcOpenDevice(devOpt.empty() ? nullptr : devOpt.c_str());
	if (gAlDevice == nullptr && !devOpt.empty()) {
		LogWarn(LogCategory::Audio, "Failed to open requested OpenAL device '{}'; falling back to default device", devOpt);
		gAlDevice = alcOpenDevice(nullptr);
	}
	if (gAlDevice == nullptr) {
		LogError(LogCategory::Audio, "Failed to open OpenAL audio device (requested='{}'); falling back to Aulib", devOpt.empty() ? "default" : devOpt);
		return;
	}

	ALCint attrs[16] {};
	BuildOpenAlContextAttrs(gAlDevice, attrs);

	alcGetError(gAlDevice);
	gAlContext = alcCreateContext(gAlDevice, attrs);
	const ALCenum createErr = alcGetError(gAlDevice);
	if (gAlContext == nullptr) {
		LogError(LogCategory::Audio, "Failed to create OpenAL context: {} (0x{:x}); falling back to Aulib",
		    AlcErrorToString(createErr), static_cast<unsigned int>(createErr));
		alcCloseDevice(gAlDevice);
		gAlDevice = nullptr;
		return;
	}

	alcGetError(gAlDevice);
	if (alcMakeContextCurrent(gAlContext) == ALC_FALSE) {
		const ALCenum makeErr = alcGetError(gAlDevice);
		LogError(LogCategory::Audio, "Failed to activate OpenAL context: {} (0x{:x}); falling back to Aulib",
		    AlcErrorToString(makeErr), static_cast<unsigned int>(makeErr));
		alcDestroyContext(gAlContext);
		gAlContext = nullptr;
		alcCloseDevice(gAlDevice);
		gAlDevice = nullptr;
		return;
	}

	if (!InitOpenAlVoicePool(kDefaultOpenAlVoicePoolSize)) {
		LogError(LogCategory::Audio, "Failed to initialize OpenAL voice pool (0 sources available); disabling OpenAL and falling back to Aulib");
		DeinitOpenAl();
		return;
	}

	alDopplerFactor(0.0F);
	const ALfloat listenerOri[] = { 0.0F, 0.0F, -1.0F, 0.0F, 1.0F, 0.0F };
	alListener3f(AL_POSITION, 0.0F, 0.0F, 0.0F);
	alListener3f(AL_VELOCITY, 0.0F, 0.0F, 0.0F);
	alListenerfv(AL_ORIENTATION, listenerOri);
	alListenerf(AL_GAIN, ComputeOpenAlListenerGain(gSoundWindowFocused.load(std::memory_order_acquire)));

	if (alcIsExtensionPresent(gAlDevice, "ALC_EXT_EFX") == ALC_TRUE) {
		alGetError();
		alGenAuxiliaryEffectSlots(1, &gEfxSlot);
		const ALenum slotErr = alGetError();
		if (slotErr != AL_NO_ERROR || gEfxSlot == 0) {
			LogOpenAlErrorThrottled("alGenAuxiliaryEffectSlots", slotErr != AL_NO_ERROR ? slotErr : AL_OUT_OF_MEMORY, "EFX reverb slot unavailable");
			if (gEfxSlot != 0) {
				alDeleteAuxiliaryEffectSlots(1, &gEfxSlot);
				gEfxSlot = 0;
			}
		}

		alGetError();
		alGenEffects(1, &gEfxEffect);
		const ALenum effErr = alGetError();
		if (effErr != AL_NO_ERROR || gEfxEffect == 0) {
			LogOpenAlErrorThrottled("alGenEffects", effErr != AL_NO_ERROR ? effErr : AL_OUT_OF_MEMORY, "EFX reverb effect unavailable");
			if (gEfxEffect != 0) {
				alDeleteEffects(1, &gEfxEffect);
				gEfxEffect = 0;
			}
		}

		if (gEfxSlot == 0 || gEfxEffect == 0) {
			if (gEfxSlot != 0) {
				alDeleteAuxiliaryEffectSlots(1, &gEfxSlot);
				gEfxSlot = 0;
			}
			if (gEfxEffect != 0) {
				alDeleteEffects(1, &gEfxEffect);
				gEfxEffect = 0;
			}
		} else {
			alAuxiliaryEffectSlotf(gEfxSlot, AL_EFFECTSLOT_GAIN, GetOpenAlReverbGain());
			alAuxiliaryEffectSloti(gEfxSlot, AL_EFFECTSLOT_AUXILIARY_SEND_AUTO, AL_TRUE);
		}

		alGetError();
		alGenFilters(1, &gFilterOccludedDirect);
		const ALenum fDirectErr = alGetError();
		if (fDirectErr == AL_NO_ERROR && gFilterOccludedDirect != 0) {
			alFilteri(gFilterOccludedDirect, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
			alFilterf(gFilterOccludedDirect, AL_LOWPASS_GAIN, 0.72F);
			alFilterf(gFilterOccludedDirect, AL_LOWPASS_GAINHF, 0.48F);
		} else {
			LogOpenAlErrorThrottled("alGenFilters(occludedDirect)", fDirectErr != AL_NO_ERROR ? fDirectErr : AL_OUT_OF_MEMORY, "EFX direct occlusion filter unavailable");
			if (gFilterOccludedDirect != 0) {
				alDeleteFilters(1, &gFilterOccludedDirect);
				gFilterOccludedDirect = 0;
			}
		}

		alGetError();
		alGenFilters(1, &gFilterOccludedSend);
		const ALenum fSendErr = alGetError();
		if (fSendErr == AL_NO_ERROR && gFilterOccludedSend != 0) {
			alFilteri(gFilterOccludedSend, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
			alFilterf(gFilterOccludedSend, AL_LOWPASS_GAIN, 0.85F);
			alFilterf(gFilterOccludedSend, AL_LOWPASS_GAINHF, 0.55F);
		} else {
			LogOpenAlErrorThrottled("alGenFilters(occludedSend)", fSendErr != AL_NO_ERROR ? fSendErr : AL_OUT_OF_MEMORY, "EFX send occlusion filter unavailable");
			if (gFilterOccludedSend != 0) {
				alDeleteFilters(1, &gFilterOccludedSend);
				gFilterOccludedSend = 0;
			}
		}

		alGetError();
		alGenFilters(1, &gFilterStereoSend);
		const ALenum fStereoErr = alGetError();
		if (fStereoErr == AL_NO_ERROR && gFilterStereoSend != 0) {
			alFilteri(gFilterStereoSend, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
			alFilterf(gFilterStereoSend, AL_LOWPASS_GAIN, 0.50F);
			alFilterf(gFilterStereoSend, AL_LOWPASS_GAINHF, 1.00F);
		} else {
			LogOpenAlErrorThrottled("alGenFilters(stereoSend)", fStereoErr != AL_NO_ERROR ? fStereoErr : AL_OUT_OF_MEMORY, "EFX stereo send filter unavailable");
			if (gFilterStereoSend != 0) {
				alDeleteFilters(1, &gFilterStereoSend);
				gFilterStereoSend = 0;
			}
		}

		const ALenum efxConfigErr = alGetError();
		if (efxConfigErr != AL_NO_ERROR) {
			LogOpenAlErrorThrottled("InitOpenAl(EFX)", efxConfigErr, "error configuring EFX filters/slots");
		}
		gActiveReverbDungeon = DTYPE_NONE;
		UpdateSoundEnvironment(DTYPE_TOWN);
	}

	RefreshOpenAlHrtfStatus(gAlDevice);
	LogOpenAlNegotiatedCaps(gAlDevice);
}

void DeinitOpenAl()
{
	// Always stop/detach/delete all pooled voices and registered OpenAL buffers BEFORE deleting EFX or context.
	DeinitOpenAlVoicePool();
	gOpenAlHrtfActive.store(false, std::memory_order_release);
	gOpenAlMultichannelSurroundActive.store(false, std::memory_order_release);

	if (gAlContext == nullptr && gAlDevice == nullptr)
		return;

	alGetError();
	if (gFilterOccludedDirect != 0) {
		alDeleteFilters(1, &gFilterOccludedDirect);
		gFilterOccludedDirect = 0;
	}
	if (gFilterOccludedSend != 0) {
		alDeleteFilters(1, &gFilterOccludedSend);
		gFilterOccludedSend = 0;
	}
	if (gFilterStereoSend != 0) {
		alDeleteFilters(1, &gFilterStereoSend);
		gFilterStereoSend = 0;
	}
	if (gEfxSlot != 0) {
		alAuxiliaryEffectSloti(gEfxSlot, AL_EFFECTSLOT_EFFECT, AL_EFFECT_NULL);
		alDeleteAuxiliaryEffectSlots(1, &gEfxSlot);
		gEfxSlot = 0;
	}
	if (gEfxEffect != 0) {
		alDeleteEffects(1, &gEfxEffect);
		gEfxEffect = 0;
	}
	const ALenum teardownErr = alGetError();
	if (teardownErr != AL_NO_ERROR) {
		LogOpenAlErrorThrottled("DeinitOpenAl(EFX)", teardownErr, "error deleting EFX objects during teardown");
	}

	alcMakeContextCurrent(nullptr);
	if (gAlContext != nullptr) {
		alcDestroyContext(gAlContext);
		gAlContext = nullptr;
	}
	if (gAlDevice != nullptr) {
		alcCloseDevice(gAlDevice);
		gAlDevice = nullptr;
	}
	gActiveReverbDungeon = DTYPE_NONE;
}

SoundSample music;
constexpr uint32_t kLobbyMusicFadeInMs = 3000U;
uint64_t gLobbyMusicResumeMs = 0;
uint64_t gLobbyMusicPlayOffsetMs = 0;
uint32_t gLobbyMusicPlayStartTick = 0;
bool gLobbyMusicFadeActive = false;
uint32_t gLobbyMusicFadeStartTick = 0;

std::string GetMp3Path(const char *path)
{
	std::string mp3Path = path;
	const std::string::size_type dot = mp3Path.find_last_of('.');
	mp3Path.replace(dot + 1, mp3Path.size() - (dot + 1), "mp3");
	return mp3Path;
}

bool LoadAudioFile(const char *path, bool stream, bool errorDialog, SoundSample &result)
{
	bool isMp3 = true;
	std::string foundPath = GetMp3Path(path);
	AssetRef ref = FindAsset(foundPath.c_str());
	if (!ref.ok()) {
		ref = FindAsset(path);
		foundPath = path;
		isMp3 = false;
	}
	if (!ref.ok()) {
		if (errorDialog)
			ErrDlg("Audio file not found", StrCat(path, "\n", SDL_GetError(), "\n"), __FILE__, __LINE__);
		return false;
	}

#ifdef STREAM_ALL_AUDIO_MIN_FILE_SIZE
#if STREAM_ALL_AUDIO_MIN_FILE_SIZE == 0
	stream = true;
#else
	size_t size;
	if (!stream) {
		size = ref.size();
		stream = size >= STREAM_ALL_AUDIO_MIN_FILE_SIZE;
	}
#endif
#endif

	if (stream) {
		if (result.SetChunkStream(foundPath, isMp3, /*logErrors=*/true) != 0) {
			if (errorDialog) {
				ErrDlg("Failed to load audio file", StrCat(foundPath, "\n", SDL_GetError(), "\n"), __FILE__, __LINE__);
			}
			return false;
		}
	} else {
#if !defined(STREAM_ALL_AUDIO_MIN_FILE_SIZE) || STREAM_ALL_AUDIO_MIN_FILE_SIZE == 0
		const size_t size = ref.size();
#endif
		AssetHandle handle = OpenAsset(std::move(ref));
		if (!handle.ok()) {
			if (errorDialog)
				ErrDlg("Failed to load audio file", StrCat(foundPath, "\n", SDL_GetError(), "\n"), __FILE__, __LINE__);
			return false;
		}
		auto waveFile = MakeArraySharedPtr<std::uint8_t>(size);
		if (!handle.read(waveFile.get(), size)) {
			if (errorDialog)
				ErrDlg("Failed to read file", StrCat(foundPath, ": ", SDL_GetError()), __FILE__, __LINE__);
			return false;
		}
		const int error = result.SetChunk(waveFile, size, isMp3);
		if (error != 0) {
			if (errorDialog)
				ErrSdl();
			return false;
		}
	}
	return true;
}

std::list<std::unique_ptr<SoundSample>> duplicateSounds;
std::optional<SdlMutex> duplicateSoundsMutex;
std::unordered_map<const void *, uint32_t> duplicateSampleLastTick;
constexpr size_t MaxActiveDuplicateSounds = 32;
constexpr size_t MaxPooledDuplicateSounds = 64;
constexpr uint32_t PerSampleDuplicateThrottleMs = 25;

SoundSample *DuplicateSound(const SoundSample &sound)
{
	if (!duplicateSoundsMutex)
		return nullptr;

	const uint32_t tc = SDL_GetTicks();
	const void *throttleKey = sound.GetThrottleKey();

	{
		const std::lock_guard<SdlMutex> lock(*duplicateSoundsMutex);
		if (throttleKey != nullptr) {
			const auto it = duplicateSampleLastTick.find(throttleKey);
			if (it != duplicateSampleLastTick.end() && (tc - it->second) < PerSampleDuplicateThrottleMs) {
				return nullptr;
			}
		}

		SoundSample *reusable = nullptr;
		size_t activeCount = 0;
		for (auto &dup : duplicateSounds) {
			if (dup->IsPlaying()) {
				activeCount++;
			} else if (reusable == nullptr && !sound.IsStreaming() && dup->MatchesData(sound)) {
				reusable = dup.get();
			}
		}

		if (activeCount >= MaxActiveDuplicateSounds) {
			return nullptr;
		}

		if (reusable != nullptr) {
			if (throttleKey != nullptr) {
				duplicateSampleLastTick[throttleKey] = tc;
			}
			return reusable;
		}

		if (duplicateSounds.size() >= MaxPooledDuplicateSounds) {
			for (auto it = duplicateSounds.begin(); it != duplicateSounds.end(); ++it) {
				if (!(*it)->IsPlaying()) {
					duplicateSounds.erase(it);
					break;
				}
			}
		}
	}

	auto duplicate = std::make_unique<SoundSample>();
	if (duplicate->DuplicateFrom(sound) != 0)
		return nullptr;
	auto *result = duplicate.get();
	{
		const std::lock_guard<SdlMutex> lock(*duplicateSoundsMutex);
		if (throttleKey != nullptr) {
			duplicateSampleLastTick[throttleKey] = tc;
		}
		duplicateSounds.push_back(std::move(duplicate));
	}
	return result;
}

/** Maps from track ID to track name in spawn. */
const char *const SpawnMusicTracks[NUM_MUSIC] = {
	"music\\stowne.wav",
	"music\\slvla.wav",
	"music\\slvla.wav",
	"music\\slvla.wav",
	"music\\slvla.wav",
	"music\\dlvlf.wav",
	"music\\dlvle.wav",
	"music\\sintro.wav",
	"music\\lobby.mp3",
	"music\\reliquary.mp3",
};
/** Maps from track ID to track name. */
const char *const MusicTracks[NUM_MUSIC] = {
	"music\\dtowne.wav",
	"music\\dlvla.wav",
	"music\\dlvlb.wav",
	"music\\dlvlc.wav",
	"music\\dlvld.wav",
	"music\\dlvlf.wav",
	"music\\dlvle.wav",
	"music\\dintro.wav",
	"music\\lobby.mp3",
	"music\\reliquary.mp3",
};

int CapVolume(int volume)
{
	return clamp(volume, VOLUME_MIN, VOLUME_MAX);
}

} // namespace

bool IsOpenAlActive()
{
	return gAlContext != nullptr;
}

bool IsOpenAlHrtfActive()
{
	return IsOpenAlActive() && gOpenAlHrtfActive.load(std::memory_order_acquire);
}

bool IsOpenAlMultichannelSurroundActive()
{
	return IsOpenAlActive() && gOpenAlMultichannelSurroundActive.load(std::memory_order_acquire);
}

void BuildOpenAlContextAttributes(AudioOutputMode mode, uint32_t requestedSampleRate, bool hasHrtfExt, bool hasOutputModeExt, int (&attrs)[16])
{
	static_assert(sizeof(int) == sizeof(ALCint), "ALCint must match int");
	const ALCint sampleRate = static_cast<ALCint>(std::max<std::uint32_t>(requestedSampleRate, 48000U));
	size_t idx = 0;
	attrs[idx++] = ALC_FREQUENCY;
	attrs[idx++] = sampleRate;
	attrs[idx++] = ALC_MONO_SOURCES;
	attrs[idx++] = 256;
	attrs[idx++] = ALC_STEREO_SOURCES;
	attrs[idx++] = 64;
	attrs[idx++] = ALC_MAX_AUXILIARY_SENDS;
	attrs[idx++] = 2;

	ALCint hrtfReq = ALC_DONT_CARE_SOFT;
	ALCint outModeReq = ALC_ANY_SOFT;
	switch (mode) {
	case AudioOutputMode::Speakers:
		hrtfReq = ALC_FALSE;
		outModeReq = ALC_ANY_SOFT;
		break;
	case AudioOutputMode::Headphones:
		hrtfReq = ALC_TRUE;
		outModeReq = ALC_STEREO_HRTF_SOFT;
		break;
	case AudioOutputMode::Auto:
	default:
		hrtfReq = ALC_DONT_CARE_SOFT;
		outModeReq = ALC_ANY_SOFT;
		break;
	}

	if (hasHrtfExt) {
		attrs[idx++] = ALC_HRTF_SOFT;
		attrs[idx++] = hrtfReq;
	}
	if (hasOutputModeExt) {
		attrs[idx++] = ALC_OUTPUT_MODE_SOFT;
		attrs[idx++] = outModeReq;
	}
	attrs[idx++] = 0;
	attrs[idx] = 0;
}

uint32_t GetOpenAlEfxSlot()
{
	return gEfxSlot;
}

uint32_t GetOpenAlOccludedDirectFilter()
{
	return gFilterOccludedDirect;
}

uint32_t GetOpenAlOccludedSendFilter()
{
	return gFilterOccludedSend;
}

uint32_t GetOpenAlStereoSendFilter()
{
	return gFilterStereoSend;
}

void ApplyOpenAlReverbOption()
{
	if (!IsOpenAlActive() || gEfxSlot == 0 || gEfxEffect == 0)
		return;
	const dungeon_type targetDungeon = (gActiveReverbDungeon != DTYPE_NONE) ? gActiveReverbDungeon : DTYPE_TOWN;
	gActiveReverbDungeon = DTYPE_NONE;
	UpdateSoundEnvironment(targetDungeon);
	RefreshOpenAlActiveVoicesReverb();
}

void ApplyOpenAlHrtfOption()
{
	if (!IsOpenAlActive() || gAlDevice == nullptr)
		return;
	if (alcIsExtensionPresent(gAlDevice, "ALC_SOFT_HRTF") != ALC_TRUE
	    && alcIsExtensionPresent(gAlDevice, "ALC_SOFT_output_mode") != ALC_TRUE) {
		return;
	}
	ALCint attrs[16] {};
	BuildOpenAlContextAttrs(gAlDevice, attrs);
	alcGetError(gAlDevice);
	if (alcResetDeviceSOFT(gAlDevice, attrs) == ALC_FALSE) {
		const ALCenum resetErr = alcGetError(gAlDevice);
		LogError(LogCategory::Audio, "OpenAL alcResetDeviceSOFT failed when changing Audio Output mode ({}): {} (0x{:x})",
		    AudioOutputModeToString(*sgOptions.Audio.audioOutput), AlcErrorToString(resetErr), static_cast<unsigned int>(resetErr));
		RefreshOpenAlHrtfStatus(gAlDevice);
		return;
	}
	RefreshOpenAlHrtfStatus(gAlDevice);
	LogOpenAlNegotiatedCaps(gAlDevice);
	RefreshOpenAlWeatherLoopRouting();
}

void UpdateSoundEnvironment(dungeon_type dungeonType)
{
	if (!IsOpenAlActive() || gEfxSlot == 0 || gEfxEffect == 0)
		return;
	if (gActiveReverbDungeon == dungeonType)
		return;

	gActiveReverbDungeon = dungeonType;

	const EFXEAXREVERBPROPERTIES *preset = &kBiomePresetTown;
	float highGainTrim = 1.00F;

	switch (dungeonType) {
	case DTYPE_TOWN:
		preset = &kBiomePresetTown;
		break;
	case DTYPE_CATHEDRAL:
		preset = &kBiomePresetCathedral;
		break;
	case DTYPE_CATACOMBS:
		preset = &kBiomePresetCatacombs;
		break;
	case DTYPE_CAVES:
		preset = &kBiomePresetCaves;
		highGainTrim = 0.90F;
		break;
	case DTYPE_HELL:
		preset = &kBiomePresetHell;
		highGainTrim = 0.90F;
		break;
	case DTYPE_NEST:
		preset = &kBiomePresetNest;
		break;
	case DTYPE_CRYPT:
		preset = &kBiomePresetCrypt;
		break;
	default:
		preset = &kBiomePresetTown;
		break;
	}

	LoadEaxReverbPreset(gEfxEffect, *preset, highGainTrim);
	alAuxiliaryEffectSloti(gEfxSlot, AL_EFFECTSLOT_EFFECT, static_cast<ALint>(gEfxEffect));
	alAuxiliaryEffectSlotf(gEfxSlot, AL_EFFECTSLOT_GAIN, GetOpenAlReverbGain());
}

LavaAudioStepResult EvaluateLavaAudioOcclusionStep(
    LavaAudioOcclusionState &state,
    bool hasLavaInRange,
    float nearestUnoccludedDist,
    float nearestOccludedDist,
    uint32_t nowTickMs)
{
	LavaAudioStepResult out {};
	if (!hasLavaInRange) {
		state.currentOcclusion = 0.0F;
		state.targetOccluded = false;
		state.pendingOccluded = false;
		state.pendingTicks = 0;
		state.initialized = false;
		state.lastUpdateTickMs = nowTickMs;
		return out;
	}

	const bool hasUnoccluded = std::isfinite(nearestUnoccludedDist) && nearestUnoccludedDist >= 0.0F;
	const bool rawOccluded = !hasUnoccluded;

	if (!state.initialized) {
		state.initialized = true;
		state.targetOccluded = rawOccluded;
		state.pendingOccluded = rawOccluded;
		state.pendingTicks = 0;
		state.currentOcclusion = rawOccluded ? 1.0F : 0.0F;
		state.lastUpdateTickMs = nowTickMs;
	} else {
		// 2-tick hysteresis: target occlusion state must hold for 2 consecutive ticks before flipping.
		if (rawOccluded == state.targetOccluded) {
			state.pendingOccluded = rawOccluded;
			state.pendingTicks = 0;
		} else {
			if (state.pendingOccluded == rawOccluded) {
				if (state.pendingTicks < 255)
					state.pendingTicks++;
			} else {
				state.pendingOccluded = rawOccluded;
				state.pendingTicks = 1;
			}
			if (state.pendingTicks >= 2) {
				state.targetOccluded = rawOccluded;
				state.pendingTicks = 0;
			}
		}

		// Smooth 300ms ramp between clear (0.0) and occluded (1.0).
		constexpr float kRampDurationMs = 300.0F;
		const uint32_t elapsed = nowTickMs - state.lastUpdateTickMs;
		state.lastUpdateTickMs = nowTickMs;
		const float dtMs = static_cast<float>(std::min<uint32_t>(elapsed, 100U));
		const float maxStep = dtMs / kRampDurationMs;
		const float goal = state.targetOccluded ? 1.0F : 0.0F;
		if (state.currentOcclusion < goal) {
			state.currentOcclusion = std::min(goal, state.currentOcclusion + maxStep);
		} else if (state.currentOcclusion > goal) {
			state.currentOcclusion = std::max(goal, state.currentOcclusion - maxStep);
		}
	}

	constexpr float kMaxHearRadius = 15.0F;
	constexpr float kMaxOcclusionPenaltyMb = 1500.0F;
	const float effectiveDist = hasUnoccluded
	    ? nearestUnoccludedDist
	    : ((std::isfinite(nearestOccludedDist) && nearestOccludedDist >= 0.0F) ? nearestOccludedDist : kMaxHearRadius);
	const float normDist = clamp(effectiveDist / kMaxHearRadius, 0.0F, 1.0F);
	const float smoothCurve = normDist * (0.45F + 0.55F * normDist);
	const int baseVolume = -150 - static_cast<int>(smoothCurve * 2200.0F);
	const int occlusionPenalty = static_cast<int>(std::lround(state.currentOcclusion * kMaxOcclusionPenaltyMb));
	const int finalVolume = baseVolume - occlusionPenalty;

	out.allLavaOccluded = rawOccluded;
	out.effectiveDistTiles = effectiveDist;
	out.occlusionAmount = state.currentOcclusion;
	out.volumeMillibels = finalVolume;
	out.shouldPlay = (finalVolume > ATTENUATION_MIN);
	out.lowPassEnabled = (state.currentOcclusion > 0.005F);
	out.lowPassGain = clamp(1.0F - 0.55F * state.currentOcclusion, 0.45F, 1.0F);
	out.lowPassGainHf = clamp(1.0F - 0.85F * state.currentOcclusion, 0.15F, 1.0F);
	return out;
}

#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
SoundSample *DuplicateSoundForTest(const SoundSample &sound)
{
	return DuplicateSound(sound);
}
#endif

void ClearDuplicateSounds()
{
	if (!duplicateSoundsMutex)
		return;
	const std::lock_guard<SdlMutex> lock(*duplicateSoundsMutex);
	duplicateSounds.clear();
	duplicateSampleLastTick.clear();
}

void snd_play_snd_ex(TSnd *pSnd, int lVolume, int lPan, int deltaX, int deltaY, bool isPositional, bool applyReverb, bool isOccluded, int worldX, int worldY)
{
	if (pSnd == nullptr || !gbSoundOn || !gSoundWindowFocused.load(std::memory_order_acquire)) {
		return;
	}

	uint32_t tc = SDL_GetTicks();
	if (tc - pSnd->start_tc < 80) {
		return;
	}

	SoundSample *sound = &pSnd->DSB;
	if (sound->IsPlaying()) {
		sound = DuplicateSound(*sound);
		if (sound == nullptr)
			return;
	}

	sound->PlayWith3D(lVolume, *sgOptions.Audio.soundVolume, lPan, deltaX, deltaY, isPositional, applyReverb, isOccluded, /*loop=*/false, worldX, worldY);
	pSnd->start_tc = tc;
}

void snd_play_snd(TSnd *pSnd, int lVolume, int lPan)
{
	snd_play_snd_ex(pSnd, lVolume, lPan, 0, 0, false, false, false, 0, 0);
}

std::unique_ptr<TSnd> sound_file_load(const char *path, bool stream)
{
	auto snd = std::make_unique<TSnd>();
	snd->start_tc = SDL_GetTicks() - 80 - 1;
#ifndef NOSOUND
	LoadAudioFile(path, stream, /*errorDialog=*/false, snd->DSB);
#endif
	return snd;
}

std::unique_ptr<TSnd> sound_file_load_weather_loop(const char *path)
{
	auto snd = std::make_unique<TSnd>();
	snd->start_tc = SDL_GetTicks() - 80 - 1;
#ifndef NOSOUND
	snd->DSB.SetSurroundWeatherLoop(true);
	LoadAudioFile(path, /*stream=*/false, /*errorDialog=*/false, snd->DSB);
#endif
	return snd;
}

TSnd::~TSnd()
{
	if (DSB.IsLoaded())
		DSB.Stop();
	DSB.Release();
}

void snd_init()
{
	sgOptions.Audio.soundVolume.SetValue(CapVolume(*sgOptions.Audio.soundVolume));
	gbSoundOn = *sgOptions.Audio.soundVolume > VOLUME_MIN;
	sgbSaveSoundOn = gbSoundOn;

	sgOptions.Audio.musicVolume.SetValue(CapVolume(*sgOptions.Audio.musicVolume));
	gbMusicOn = *sgOptions.Audio.musicVolume > VOLUME_MIN;

	// Initialize OpenAL Soft (3D spatialization, Binaural HRTF, and EFX environmental reverb)
	InitOpenAl();

	// Initialize SDL_audiolib for streaming music and Smacker video playback
	if (!Aulib::init(*sgOptions.Audio.sampleRate, AUDIO_S16, *sgOptions.Audio.channels, *sgOptions.Audio.bufferSize, *sgOptions.Audio.device)) {
		LogError(LogCategory::Audio, "Failed to initialize audio (Aulib::init): {}", SDL_GetError());
		if (!IsOpenAlActive())
			return;
	}

	duplicateSoundsMutex.emplace();
	gbSndInited = true;
}

void snd_deinit()
{
	if (gbSndInited) {
		music.Release();
		ClearDuplicateSounds();
		DeinitOpenAl();
		Aulib::quit();
		duplicateSoundsMutex = std::nullopt;
	}

	gbSndInited = false;
}

_music_id GetLevelMusic(dungeon_type dungeonType)
{
	switch (dungeonType) {
	case DTYPE_TOWN:
		return TMUSIC_TOWN;
	case DTYPE_CATHEDRAL:
		return IsReliquaryLevel(currlevel) ? TMUSIC_RELIQUARY : TMUSIC_CATHEDRAL;
	case DTYPE_CATACOMBS:
		return TMUSIC_CATACOMBS;
	case DTYPE_CAVES:
		return TMUSIC_CAVES;
	case DTYPE_HELL:
		return TMUSIC_HELL;
	case DTYPE_NEST:
		return TMUSIC_NEST;
	case DTYPE_CRYPT:
		return TMUSIC_CRYPT;
	default:
		return TMUSIC_INTRO;
	}
}

const char *GetMusicTrackPath(_music_id nTrack)
{
	if (nTrack >= NUM_MUSIC)
		return "";
	return MusicTracks[nTrack];
}

void music_stop()
{
	music.Release();
	sgnMusicTrack = NUM_MUSIC;
	gLobbyMusicFadeActive = false;
}

void music_save_lobby_position()
{
	if (!gbSndInited || sgnMusicTrack != TMUSIC_LOBBY || !music.IsLoaded())
		return;

	uint64_t posMs = 0;
	if (auto exactMs = music.GetPlaybackPositionMs(); exactMs.has_value()) {
		posMs = *exactMs;
	} else {
		const uint32_t nowTick = SDL_GetTicks();
		const uint64_t elapsedMs = static_cast<uint64_t>(nowTick - gLobbyMusicPlayStartTick);
		posMs = gLobbyMusicPlayOffsetMs + elapsedMs;
	}

	const int trackLenMs = music.GetLength();
	if (trackLenMs > 0) {
		posMs %= static_cast<uint64_t>(trackLenMs);
	}
	gLobbyMusicResumeMs = posMs;
}

void music_reset_lobby_position()
{
	gLobbyMusicResumeMs = 0;
	gLobbyMusicPlayOffsetMs = 0;
	gLobbyMusicPlayStartTick = 0;
	gLobbyMusicFadeActive = false;
}

bool music_is_lobby_fading()
{
	return gLobbyMusicFadeActive && sgnMusicTrack == TMUSIC_LOBBY && music.IsLoaded();
}

bool music_update_lobby_fade()
{
	PumpOpenAlStreams();
	if (!gLobbyMusicFadeActive)
		return false;
	if (!gbSndInited || !gbMusicOn || sgnMusicTrack != TMUSIC_LOBBY || !music.IsLoaded()) {
		gLobbyMusicFadeActive = false;
		return false;
	}

	const uint32_t elapsedMs = SDL_GetTicks() - gLobbyMusicFadeStartTick;
	const float progress = clamp(static_cast<float>(elapsedMs) / static_cast<float>(kLobbyMusicFadeInMs), 0.0F, 1.0F);
	music.SetVolume(*sgOptions.Audio.musicVolume, VOLUME_MIN, VOLUME_MAX);
	music.SetFadeScale(progress);
	if (progress >= 1.0F) {
		gLobbyMusicFadeActive = false;
		return false;
	}
	return true;
}

bool music_start_lobby(bool resumeWithFadeIn)
{
	if (!gbSndInited)
		return false;
	if (!gbMusicOn) {
		music_stop();
		return false;
	}
	if (sgnMusicTrack == TMUSIC_LOBBY && music.IsLoaded() && music.IsPlaying()) {
		music.SetVolume(*sgOptions.Audio.musicVolume, VOLUME_MIN, VOLUME_MAX);
		if (gLobbyMusicFadeActive) {
			music_update_lobby_fade();
		} else {
			music.SetFadeScale(1.0F);
		}
		if (!gSoundWindowFocused.load(std::memory_order_acquire) || !diablo_is_focused())
			music_mute();
		else
			music_unmute();
		return true;
	}

	struct LobbyTrackCandidate {
		const char *path;
		bool isMp3;
	};
	static constexpr LobbyTrackCandidate kCandidates[] = {
		{ "music\\lobby.mp3", true },
		{ "music/lobby.mp3", true },
		{ "music\\lobby.wav", false },
		{ "music/lobby.wav", false },
	};

	const char *foundPath = nullptr;
	bool foundIsMp3 = true;
	size_t foundSize = 0;
	for (const LobbyTrackCandidate &cand : kCandidates) {
		AssetRef ref = FindAsset(cand.path);
		if (ref.ok() && ref.size() > 0) {
			foundPath = cand.path;
			foundIsMp3 = cand.isMp3;
			foundSize = ref.size();
			break;
		}
	}
	if (foundPath == nullptr) {
		// Gracefully preserve existing menu music if music/lobby.mp3 is missing or 0-byte.
		return false;
	}

	const _music_id prevTrack = sgnMusicTrack;
	music_stop();

	bool loaded = false;
#ifdef DISABLE_STREAMING_MUSIC
	const bool stream = false;
#else
	const bool stream = true;
#endif
	music.SetVoicePriority(OpenAlVoicePriority::Music);
	if (stream) {
		loaded = (music.SetChunkStream(foundPath, foundIsMp3, /*logErrors=*/false) == 0);
	} else {
		AssetRef ref = FindAsset(foundPath);
		AssetHandle handle = ref.ok() ? OpenAsset(std::move(ref)) : AssetHandle {};
		if (handle.ok()) {
			auto buf = MakeArraySharedPtr<std::uint8_t>(foundSize);
			if (handle.read(buf.get(), foundSize)) {
				loaded = (music.SetChunk(buf, foundSize, foundIsMp3) == 0);
			}
		}
	}

	if (!loaded) {
		music_stop();
		if (prevTrack < NUM_MUSIC && prevTrack != TMUSIC_LOBBY) {
			music_start(prevTrack);
		}
		return false;
	}

	const bool shouldResume = resumeWithFadeIn && (gLobbyMusicResumeMs > 0);
	uint64_t appliedOffsetMs = 0;
	if (shouldResume) {
		const int trackLenMs = music.GetLength();
		appliedOffsetMs = (trackLenMs > 0)
		    ? (gLobbyMusicResumeMs % static_cast<uint64_t>(trackLenMs))
		    : gLobbyMusicResumeMs;
		music.SeekToMs(appliedOffsetMs);
	}

	music.SetVoicePriority(OpenAlVoicePriority::Music);
	music.SetVolume(*sgOptions.Audio.musicVolume, VOLUME_MIN, VOLUME_MAX);
	music.SetFadeScale(shouldResume ? 0.0F : 1.0F);
	if (!gSoundWindowFocused.load(std::memory_order_acquire) || !diablo_is_focused())
		music_mute();
	if (!music.Play(/*numIterations=*/0)) {
		music_stop();
		if (prevTrack < NUM_MUSIC && prevTrack != TMUSIC_LOBBY) {
			music_start(prevTrack);
		}
		return false;
	}

	const uint32_t nowTick = SDL_GetTicks();
	gLobbyMusicPlayOffsetMs = appliedOffsetMs;
	gLobbyMusicPlayStartTick = nowTick;
	gLobbyMusicFadeActive = shouldResume;
	gLobbyMusicFadeStartTick = nowTick;
	sgnMusicTrack = TMUSIC_LOBBY;
	return true;
}

void music_start(_music_id nTrack)
{
	const char *trackPath;

	assert(nTrack < NUM_MUSIC);
	if (nTrack == TMUSIC_LOBBY) {
		music_start_lobby();
		return;
	}
	music_stop();
	if (!gbMusicOn)
		return;
	if (HaveSpawn())
		trackPath = SpawnMusicTracks[nTrack];
	else
		trackPath = MusicTracks[nTrack];

#ifdef DISABLE_STREAMING_MUSIC
	const bool stream = false;
#else
	const bool stream = true;
#endif
	music.SetVoicePriority(OpenAlVoicePriority::Music);
	if (!LoadAudioFile(trackPath, stream, /*errorDialog=*/false, music)) {
		if (nTrack == TMUSIC_RELIQUARY) {
			const char *fallbackPath = HaveSpawn() ? SpawnMusicTracks[TMUSIC_CATHEDRAL] : MusicTracks[TMUSIC_CATHEDRAL];
			if (!LoadAudioFile(fallbackPath, stream, /*errorDialog=*/false, music)) {
				music_stop();
				return;
			}
		} else {
			music_stop();
			return;
		}
	}

	music.SetVoicePriority(OpenAlVoicePriority::Music);
	music.SetVolume(*sgOptions.Audio.musicVolume, VOLUME_MIN, VOLUME_MAX);
	if (!gSoundWindowFocused.load(std::memory_order_acquire) || !diablo_is_focused())
		music_mute();
	if (!music.Play(/*numIterations=*/0)) {
		LogError(LogCategory::Audio, "music.Play failed (from music_start): {}", SDL_GetError());
		music_stop();
		return;
	}

	sgnMusicTrack = nTrack;
}

void sound_disable_music(bool disable)
{
	if (disable) {
		music_stop();
	} else if (sgnMusicTrack != NUM_MUSIC) {
		music_start(sgnMusicTrack);
	}
}

int sound_get_or_set_music_volume(int volume)
{
	if (volume == 1)
		return *sgOptions.Audio.musicVolume;

	sgOptions.Audio.musicVolume.SetValue(volume);

	if (music.IsLoaded())
		music.SetVolume(*sgOptions.Audio.musicVolume, VOLUME_MIN, VOLUME_MAX);

	return *sgOptions.Audio.musicVolume;
}

int sound_get_or_set_sound_volume(int volume)
{
	if (volume == 1)
		return *sgOptions.Audio.soundVolume;

	sgOptions.Audio.soundVolume.SetValue(volume);

	return *sgOptions.Audio.soundVolume;
}

void music_mute()
{
	if (music.IsLoaded())
		music.Mute();
}

void music_unmute()
{
	if (!gSoundWindowFocused.load(std::memory_order_acquire) || !gbMusicOn)
		return;
	if (music.IsLoaded())
		music.Unmute();
}

bool sound_is_window_focused()
{
	return gSoundWindowFocused.load(std::memory_order_acquire);
}

void sound_set_window_focused(bool focused)
{
	gSoundWindowFocused.store(focused, std::memory_order_release);

	if (IsOpenAlActive()) {
		alListenerf(AL_GAIN, ComputeOpenAlListenerGain(focused));
		RefreshOpenAlActiveVoicesGain();
	}

	if (!focused) {
		music_mute();
	} else if (gbMusicOn && music.IsLoaded()) {
		music.SetVolume(*sgOptions.Audio.musicVolume, VOLUME_MIN, VOLUME_MAX);
		music.Unmute();
	}
}

} // namespace devilution
