// Stubbed implementations of sound functions for the NOSOUND mode.
#include "engine/sound.h"

namespace devilution {

bool gbSndInited;
bool gbMusicOn;
bool gbSoundOn;
_music_id sgnMusicTrack = NUM_MUSIC;

// Disable clang-format here because our config says:
// AllowShortFunctionsOnASingleLine: None
// clang-format off
void ClearDuplicateSounds() { }
void snd_play_snd(TSnd * /*pSnd*/, int /*lVolume*/, int /*lPan*/) { }
void snd_play_snd_ex(TSnd * /*pSnd*/, int /*lVolume*/, int /*lPan*/, int /*deltaX*/, int /*deltaY*/, bool /*isPositional*/, bool /*applyReverb*/, bool /*isOccluded*/, int /*worldX*/, int /*worldY*/) { }
void UpdateOpenAlSpatialSources(float /*listenerTileX*/, float /*listenerTileY*/, bool /*allowOcclusion*/, bool (* /*isOccludedAt*/)(int sourceTileX, int sourceTileY)) { }
std::unique_ptr<TSnd> sound_file_load(const char * /*path*/, bool /*stream*/) { return nullptr; }
std::unique_ptr<TSnd> sound_file_load_weather_loop(const char * /*path*/) { return nullptr; }
TSnd::~TSnd()
{
}
void snd_init() { }
void snd_deinit() { }
void music_stop() { }
void music_start(_music_id /*nTrack*/) { }
bool music_start_lobby(bool /*resumeWithFadeIn*/) { return false; }
void music_save_lobby_position() { }
void music_reset_lobby_position() { }
bool music_is_lobby_fading() { return false; }
bool music_update_lobby_fade() { return false; }
void sound_disable_music(bool /*disable*/) { }
int sound_get_or_set_music_volume(int /*volume*/) { return 0; }
int sound_get_or_set_sound_volume(int /*volume*/) { return 0; }
void music_mute() { }
void music_unmute() { }
void sound_set_window_focused(bool /*focused*/) { }
bool sound_is_window_focused() { return true; }
_music_id GetLevelMusic(dungeon_type /*dungeonType*/) { return TMUSIC_TOWN; }
// clang-format on

} // namespace devilution
