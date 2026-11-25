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
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>

#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>
#include <AL/efx-presets.h>
#include <AL/efx.h>
#include <SDL.h>

#include "engine/assets.hpp"
#include "init.h"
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
bool gSoundWindowFocused = true;

float GetOpenAlReverbGain()
{
	switch (*sgOptions.Audio.efxReverb) {
	case ReverbLevel::High:
		return 1.00F;
	case ReverbLevel::Normal:
		return 0.78F;
	case ReverbLevel::Off:
	default:
		return 0.0F;
	}
}

void LoadEaxReverbPreset(ALuint effect, const EFXEAXREVERBPROPERTIES &preset, float highGainTrim)
{
	const bool isHigh = (*sgOptions.Audio.efxReverb == ReverbLevel::High);
	const float gainScale = isHigh ? (1.18F * highGainTrim) : 1.00F;
	const float reflScale = isHigh ? 1.25F : 1.00F;
	const float lateScale = isHigh ? 1.32F : 1.00F;
	const float decayScale = isHigh ? 1.15F : 0.95F;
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
// Baseline values are calibrated for Reverb: Normal (~50% / -6 dB below High) so Normal is
// unmistakably atmospheric while preserving crisp 3D HRTF localization.
constexpr EFXEAXREVERBPROPERTIES kBiomePresetTown = {
	/* flDensity */ 0.65F, /* flDiffusion */ 0.62F, /* flGain */ 0.36F,
	/* flGainHF */ 0.52F, /* flGainLF */ 0.68F, /* flDecayTime */ 0.85F,
	/* flDecayHFRatio */ 0.48F, /* flDecayLFRatio */ 0.70F,
	/* flReflectionsGain */ 0.40F, /* flReflectionsDelay */ 0.018F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 0.44F, /* flLateReverbDelay */ 0.028F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.190F, /* flEchoDepth */ 0.10F,
	/* flModulationTime */ 0.25F, /* flModulationDepth */ 0.00F,
	/* flAirAbsorptionGainHF */ 0.992F, /* flHFReference */ 5000.0F, /* flLFReference */ 250.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetCathedral = {
	/* flDensity */ 1.00F, /* flDiffusion */ 0.94F, /* flGain */ 0.66F,
	/* flGainHF */ 0.76F, /* flGainLF */ 0.88F, /* flDecayTime */ 2.45F,
	/* flDecayHFRatio */ 0.74F, /* flDecayLFRatio */ 1.04F,
	/* flReflectionsGain */ 0.68F, /* flReflectionsDelay */ 0.022F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 1.18F, /* flLateReverbDelay */ 0.032F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.250F, /* flEchoDepth */ 0.00F,
	/* flModulationTime */ 0.25F, /* flModulationDepth */ 0.00F,
	/* flAirAbsorptionGainHF */ 0.994F, /* flHFReference */ 5000.0F, /* flLFReference */ 250.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetCatacombs = {
	/* flDensity */ 0.86F, /* flDiffusion */ 0.76F, /* flGain */ 0.68F,
	/* flGainHF */ 0.64F, /* flGainLF */ 0.95F, /* flDecayTime */ 1.65F,
	/* flDecayHFRatio */ 0.60F, /* flDecayLFRatio */ 1.10F,
	/* flReflectionsGain */ 0.92F, /* flReflectionsDelay */ 0.010F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 1.02F, /* flLateReverbDelay */ 0.018F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.140F, /* flEchoDepth */ 0.08F,
	/* flModulationTime */ 0.25F, /* flModulationDepth */ 0.00F,
	/* flAirAbsorptionGainHF */ 0.990F, /* flHFReference */ 5000.0F, /* flLFReference */ 220.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetCaves = {
	/* flDensity */ 0.92F, /* flDiffusion */ 0.68F, /* flGain */ 0.62F,
	/* flGainHF */ 0.68F, /* flGainLF */ 0.96F, /* flDecayTime */ 2.65F,
	/* flDecayHFRatio */ 0.66F, /* flDecayLFRatio */ 1.24F,
	/* flReflectionsGain */ 0.74F, /* flReflectionsDelay */ 0.028F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 1.08F, /* flLateReverbDelay */ 0.036F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.210F, /* flEchoDepth */ 0.24F,
	/* flModulationTime */ 0.35F, /* flModulationDepth */ 0.04F,
	/* flAirAbsorptionGainHF */ 0.986F, /* flHFReference */ 4800.0F, /* flLFReference */ 200.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetHell = {
	/* flDensity */ 1.00F, /* flDiffusion */ 0.84F, /* flGain */ 0.64F,
	/* flGainHF */ 0.52F, /* flGainLF */ 1.00F, /* flDecayTime */ 3.25F,
	/* flDecayHFRatio */ 0.56F, /* flDecayLFRatio */ 1.32F,
	/* flReflectionsGain */ 0.58F, /* flReflectionsDelay */ 0.036F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 1.15F, /* flLateReverbDelay */ 0.046F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.240F, /* flEchoDepth */ 0.20F,
	/* flModulationTime */ 1.40F, /* flModulationDepth */ 0.12F,
	/* flAirAbsorptionGainHF */ 0.978F, /* flHFReference */ 4200.0F, /* flLFReference */ 180.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetNest = {
	/* flDensity */ 0.74F, /* flDiffusion */ 0.72F, /* flGain */ 0.62F,
	/* flGainHF */ 0.36F, /* flGainLF */ 0.94F, /* flDecayTime */ 1.35F,
	/* flDecayHFRatio */ 0.34F, /* flDecayLFRatio */ 1.16F,
	/* flReflectionsGain */ 0.78F, /* flReflectionsDelay */ 0.009F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 0.92F, /* flLateReverbDelay */ 0.017F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.120F, /* flEchoDepth */ 0.05F,
	/* flModulationTime */ 0.95F, /* flModulationDepth */ 0.14F,
	/* flAirAbsorptionGainHF */ 0.972F, /* flHFReference */ 3600.0F, /* flLFReference */ 240.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

constexpr EFXEAXREVERBPROPERTIES kBiomePresetCrypt = {
	/* flDensity */ 1.00F, /* flDiffusion */ 0.92F, /* flGain */ 0.66F,
	/* flGainHF */ 0.88F, /* flGainLF */ 0.82F, /* flDecayTime */ 2.95F,
	/* flDecayHFRatio */ 0.92F, /* flDecayLFRatio */ 0.92F,
	/* flReflectionsGain */ 0.72F, /* flReflectionsDelay */ 0.024F, { 0.0F, 0.0F, 0.0F },
	/* flLateReverbGain */ 1.16F, /* flLateReverbDelay */ 0.034F, { 0.0F, 0.0F, 0.0F },
	/* flEchoTime */ 0.220F, /* flEchoDepth */ 0.10F,
	/* flModulationTime */ 0.25F, /* flModulationDepth */ 0.00F,
	/* flAirAbsorptionGainHF */ 0.996F, /* flHFReference */ 5500.0F, /* flLFReference */ 250.0F,
	/* flRoomRolloffFactor */ 0.0F, /* iDecayHFLimit */ 1
};

void BuildOpenAlContextAttrs(ALCdevice *device, ALCint (&attrs)[10])
{
	const ALCint sampleRate = static_cast<ALCint>(std::max<std::uint32_t>(*sgOptions.Audio.sampleRate, 48000U));
	const bool enableHrtf = *sgOptions.Audio.hrtf;
	size_t idx = 0;
	attrs[idx++] = ALC_FREQUENCY;
	attrs[idx++] = sampleRate;
	attrs[idx++] = ALC_MAX_AUXILIARY_SENDS;
	attrs[idx++] = 2;
	if (alcIsExtensionPresent(device, "ALC_SOFT_HRTF") == ALC_TRUE) {
		attrs[idx++] = ALC_HRTF_SOFT;
		attrs[idx++] = enableHrtf ? ALC_TRUE : ALC_FALSE;
	}
	if (alcIsExtensionPresent(device, "ALC_SOFT_output_mode") == ALC_TRUE) {
		attrs[idx++] = ALC_OUTPUT_MODE_SOFT;
		attrs[idx++] = enableHrtf ? ALC_STEREO_HRTF_SOFT : ALC_ANY_SOFT;
	}
	attrs[idx++] = 0;
	attrs[idx] = 0;
}

void LogOpenAlHrtfStatus(ALCdevice *device)
{
	if (device == nullptr || alcIsExtensionPresent(device, "ALC_SOFT_HRTF") != ALC_TRUE)
		return;
	ALCint hrtfStatus = ALC_HRTF_DISABLED_SOFT;
	alcGetIntegerv(device, ALC_HRTF_STATUS_SOFT, 1, &hrtfStatus);
	const ALCchar *specifier = alcGetString(device, ALC_HRTF_SPECIFIER_SOFT);
	LogVerbose(LogCategory::Audio, "OpenAL HRTF status={} specifier={}", hrtfStatus, specifier != nullptr ? specifier : "(none)");
}

void InitOpenAl()
{
	const std::string devOpt = *sgOptions.Audio.device;
	gAlDevice = alcOpenDevice(devOpt.empty() ? nullptr : devOpt.c_str());
	if (gAlDevice == nullptr && !devOpt.empty()) {
		gAlDevice = alcOpenDevice(nullptr);
	}
	if (gAlDevice == nullptr) {
		LogError(LogCategory::Audio, "Failed to open OpenAL audio device");
		return;
	}

	ALCint attrs[10] {};
	BuildOpenAlContextAttrs(gAlDevice, attrs);

	gAlContext = alcCreateContext(gAlDevice, attrs);
	if (gAlContext == nullptr || alcMakeContextCurrent(gAlContext) == ALC_FALSE) {
		LogError(LogCategory::Audio, "Failed to create or activate OpenAL context");
		if (gAlContext != nullptr) {
			alcDestroyContext(gAlContext);
			gAlContext = nullptr;
		}
		alcCloseDevice(gAlDevice);
		gAlDevice = nullptr;
		return;
	}

	LogOpenAlHrtfStatus(gAlDevice);

	alDopplerFactor(0.0F);
	const ALfloat listenerOri[] = { 0.0F, 0.0F, -1.0F, 0.0F, 1.0F, 0.0F };
	alListener3f(AL_POSITION, 0.0F, 0.0F, 0.0F);
	alListener3f(AL_VELOCITY, 0.0F, 0.0F, 0.0F);
	alListenerfv(AL_ORIENTATION, listenerOri);
	alListenerf(AL_GAIN, gSoundWindowFocused ? 1.0F : 0.0F);

	if (alcIsExtensionPresent(gAlDevice, "ALC_EXT_EFX") == ALC_TRUE) {
		alGetError();
		alGenAuxiliaryEffectSlots(1, &gEfxSlot);
		if (alGetError() != AL_NO_ERROR) {
			if (gEfxSlot != 0) {
				alDeleteAuxiliaryEffectSlots(1, &gEfxSlot);
				gEfxSlot = 0;
			}
		}

		alGetError();
		alGenEffects(1, &gEfxEffect);
		if (alGetError() != AL_NO_ERROR) {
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
		if (alGetError() == AL_NO_ERROR && gFilterOccludedDirect != 0) {
			alFilteri(gFilterOccludedDirect, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
			alFilterf(gFilterOccludedDirect, AL_LOWPASS_GAIN, 0.72F);
			alFilterf(gFilterOccludedDirect, AL_LOWPASS_GAINHF, 0.48F);
		} else {
			if (gFilterOccludedDirect != 0) {
				alDeleteFilters(1, &gFilterOccludedDirect);
				gFilterOccludedDirect = 0;
			}
		}

		alGetError();
		alGenFilters(1, &gFilterOccludedSend);
		if (alGetError() == AL_NO_ERROR && gFilterOccludedSend != 0) {
			alFilteri(gFilterOccludedSend, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
			alFilterf(gFilterOccludedSend, AL_LOWPASS_GAIN, 0.85F);
			alFilterf(gFilterOccludedSend, AL_LOWPASS_GAINHF, 0.55F);
		} else {
			if (gFilterOccludedSend != 0) {
				alDeleteFilters(1, &gFilterOccludedSend);
				gFilterOccludedSend = 0;
			}
		}

		alGetError();
		alGenFilters(1, &gFilterStereoSend);
		if (alGetError() == AL_NO_ERROR && gFilterStereoSend != 0) {
			alFilteri(gFilterStereoSend, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
			alFilterf(gFilterStereoSend, AL_LOWPASS_GAIN, 0.50F);
			alFilterf(gFilterStereoSend, AL_LOWPASS_GAINHF, 1.00F);
		} else {
			if (gFilterStereoSend != 0) {
				alDeleteFilters(1, &gFilterStereoSend);
				gFilterStereoSend = 0;
			}
		}

		alGetError();
		gActiveReverbDungeon = DTYPE_NONE;
		UpdateSoundEnvironment(DTYPE_TOWN);
	}
}

void DeinitOpenAl()
{
	if (gAlContext == nullptr && gAlDevice == nullptr)
		return;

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
constexpr size_t MaxActiveDuplicateSounds = 32;
constexpr size_t MaxPooledDuplicateSounds = 64;
uint32_t lastDuplicateTick = 0;

SoundSample *DuplicateSound(const SoundSample &sound)
{
	const uint32_t tc = SDL_GetTicks();
	if (tc - lastDuplicateTick < 5) {
		return nullptr;
	}

	{
		const std::lock_guard<SdlMutex> lock(*duplicateSoundsMutex);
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
			lastDuplicateTick = tc;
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
		duplicateSounds.push_back(std::move(duplicate));
	}
	lastDuplicateTick = tc;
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
}

void ApplyOpenAlHrtfOption()
{
	if (!IsOpenAlActive() || gAlDevice == nullptr)
		return;
	if (alcIsExtensionPresent(gAlDevice, "ALC_SOFT_HRTF") != ALC_TRUE)
		return;
	ALCint attrs[10] {};
	BuildOpenAlContextAttrs(gAlDevice, attrs);
	if (alcResetDeviceSOFT(gAlDevice, attrs) == ALC_FALSE) {
		LogError(LogCategory::Audio, "OpenAL alcResetDeviceSOFT failed when toggling HRTF");
		return;
	}
	LogOpenAlHrtfStatus(gAlDevice);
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

void ClearDuplicateSounds()
{
	if (!duplicateSoundsMutex)
		return;
	const std::lock_guard<SdlMutex> lock(*duplicateSoundsMutex);
	duplicateSounds.clear();
}

void snd_play_snd_ex(TSnd *pSnd, int lVolume, int lPan, int deltaX, int deltaY, bool isPositional, bool applyReverb, bool isOccluded, int worldX, int worldY)
{
	if (pSnd == nullptr || !gbSoundOn || !gSoundWindowFocused) {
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
		return TMUSIC_CATHEDRAL;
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
		if (!gSoundWindowFocused || !diablo_is_focused())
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

	music.SetVolume(*sgOptions.Audio.musicVolume, VOLUME_MIN, VOLUME_MAX);
	music.SetFadeScale(shouldResume ? 0.0F : 1.0F);
	if (!gSoundWindowFocused || !diablo_is_focused())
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
	if (!LoadAudioFile(trackPath, stream, /*errorDialog=*/false, music)) {
		music_stop();
		return;
	}

	music.SetVolume(*sgOptions.Audio.musicVolume, VOLUME_MIN, VOLUME_MAX);
	if (!gSoundWindowFocused || !diablo_is_focused())
		music_mute();
	if (!music.Play(/*numIterations=*/0)) {
		LogError(LogCategory::Audio, "Aulib::Stream::play (from music_start): {}", SDL_GetError());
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
	if (!gSoundWindowFocused || !gbMusicOn)
		return;
	if (music.IsLoaded())
		music.Unmute();
}

bool sound_is_window_focused()
{
	return gSoundWindowFocused;
}

void sound_set_window_focused(bool focused)
{
	gSoundWindowFocused = focused;

	if (IsOpenAlActive()) {
		alListenerf(AL_GAIN, focused ? 1.0F : 0.0F);
	}

	if (!focused) {
		music_mute();
	} else if (gbMusicOn && music.IsLoaded()) {
		music.SetVolume(*sgOptions.Audio.musicVolume, VOLUME_MIN, VOLUME_MAX);
		music.Unmute();
	}
}

} // namespace devilution
