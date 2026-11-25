/**
 * @file sound.h
 *
 * Interface of functions setting up the audio pipeline.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string>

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

bool IsOpenAlActive();
uint32_t GetOpenAlEfxSlot();
uint32_t GetOpenAlOccludedDirectFilter();
uint32_t GetOpenAlOccludedSendFilter();
uint32_t GetOpenAlStereoSendFilter();
void UpdateSoundEnvironment(dungeon_type dungeonType);
void ApplyOpenAlReverbOption();
void ApplyOpenAlHrtfOption();

void ClearDuplicateSounds();
void snd_play_snd(TSnd *pSnd, int lVolume, int lPan);
void snd_play_snd_ex(TSnd *pSnd, int lVolume, int lPan, int deltaX, int deltaY, bool isPositional, bool applyReverb, bool isOccluded, int worldX = 0, int worldY = 0);
void UpdateOpenAlSpatialSources(float listenerTileX, float listenerTileY, bool allowOcclusion, bool (*isOccludedAt)(int sourceTileX, int sourceTileY));
std::unique_ptr<TSnd> sound_file_load(const char *path, bool stream = false);
void snd_init();
void snd_deinit();
_music_id GetLevelMusic(dungeon_type dungeonType);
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
