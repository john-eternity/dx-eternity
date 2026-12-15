/**
 * @file sound.h
 *
 * Interface of functions setting up the audio pipeline.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "engine/sound_defs.hpp"
#include "levels/gendung.h"
#include "utils/attributes.h"

#ifndef NOSOUND
#include "utils/soundsample.h"
#endif

namespace devilution {

enum _music_id : uint8_t {
	TMUSIC_TOWN,
	TMUSIC_CATHEDRAL,
	TMUSIC_CATACOMBS,
	TMUSIC_CAVES,
	TMUSIC_HELL,
	TMUSIC_NEST,
	TMUSIC_CRYPT,
	TMUSIC_INTRO,
	TMUSIC_LOBBY,
	TMUSIC_RELIQUARY,
	NUM_MUSIC,
};

struct TSnd {
	uint32_t start_tc;

#ifndef NOSOUND
	SoundSample DSB;

	bool isPlaying()
	{
		return DSB.IsPlaying();
	}
#else
	bool isPlaying()
	{
		return false;
	}
#endif

	~TSnd();
};

extern bool gbSndInited;
extern _music_id sgnMusicTrack;

enum class AudioOutputMode : uint8_t;

bool IsOpenAlActive();
bool IsOpenAlHrtfActive();
bool IsOpenAlMultichannelSurroundActive();
void BuildOpenAlContextAttributes(AudioOutputMode mode, uint32_t requestedSampleRate, bool hasHrtfExt, bool hasOutputModeExt, int (&attrs)[16]);
uint32_t GetOpenAlEfxSlot();
uint32_t GetOpenAlOccludedDirectFilter();
uint32_t GetOpenAlOccludedSendFilter();
uint32_t GetOpenAlStereoSendFilter();
void UpdateSoundEnvironment(dungeon_type dungeonType);
void ApplyOpenAlReverbOption();
void ApplyOpenAlHrtfOption();

struct LavaAudioOcclusionState {
	float currentOcclusion = 0.0F;
	bool targetOccluded = false;
	bool pendingOccluded = false;
	uint8_t pendingTicks = 0;
	uint32_t lastUpdateTickMs = 0;
	bool initialized = false;
	int cachedPlayerX = -1;
	int cachedPlayerY = -1;
	int cachedLevel = -1;
	bool cachedHasLava = false;
	float cachedNearestUnoccludedDist = -1.0F;
	float cachedNearestOccludedDist = -1.0F;
};

struct LavaAudioStepResult {
	bool shouldPlay = false;
	int volumeMillibels = ATTENUATION_MIN;
	float occlusionAmount = 0.0F;
	bool lowPassEnabled = false;
	float lowPassGain = 1.0F;
	float lowPassGainHf = 1.0F;
	bool allLavaOccluded = false;
	float effectiveDistTiles = 0.0F;
};

LavaAudioStepResult EvaluateLavaAudioOcclusionStep(
    LavaAudioOcclusionState &state,
    bool hasLavaInRange,
    float nearestUnoccludedDist,
    float nearestOccludedDist,
    uint32_t nowTickMs);

void SetLoopingSfxDirectLowPass(int sfxId, bool enabled, float gain, float gainHf);

#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS
#ifndef NOSOUND
SoundSample *DuplicateSoundForTest(const SoundSample &sound);
#endif
#endif

void ClearDuplicateSounds();
void snd_play_snd(TSnd *pSnd, int lVolume, int lPan);
void snd_play_snd_ex(TSnd *pSnd, int lVolume, int lPan, int deltaX, int deltaY, bool isPositional, bool applyReverb, bool isOccluded, int worldX = 0, int worldY = 0);
void UpdateOpenAlSpatialSources(float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY));
std::unique_ptr<TSnd> sound_file_load(const char *path, bool stream = false);
std::unique_ptr<TSnd> sound_file_load_weather_loop(const char *path);
void snd_init();
void snd_deinit();
_music_id GetLevelMusic(dungeon_type dungeonType);
const char *GetMusicTrackPath(_music_id nTrack);
void music_stop();
void music_start(_music_id nTrack);
bool music_start_lobby(bool resumeWithFadeIn = false);
void music_save_lobby_position();
void music_reset_lobby_position();
bool music_is_lobby_fading();
bool music_update_lobby_fade();
void sound_disable_music(bool disable);
int sound_get_or_set_music_volume(int volume);
int sound_get_or_set_sound_volume(int volume);
void music_mute();
void music_unmute();
void sound_set_window_focused(bool focused);
bool sound_is_window_focused();

/* data */

extern DVL_API_FOR_TEST bool gbMusicOn;
extern DVL_API_FOR_TEST bool gbSoundOn;

} // namespace devilution
