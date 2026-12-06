// Headless NOSOUND stubs for dx-eternity OpenAL audio extension symbols.
// Used ONLY by fuzz targets built with -DNOSOUND=ON; never alters production Source/.

#include "effects.h"
#include "engine/sound.h"

namespace devilution {

void PlayWeatherSFX(_sfx_id /*psfx*/, int /*lVolume*/)
{
}

void PlayLoopingSFX(_sfx_id /*psfx*/, int /*lVolume*/)
{
}

void StopSFX(_sfx_id /*psfx*/)
{
}

void sound_update_spatial()
{
}

void UpdateSoundEnvironment(dungeon_type /*dungeonType*/)
{
}

void ApplyOpenAlReverbOption()
{
}

void ApplyOpenAlHrtfOption()
{
}

LavaAudioStepResult EvaluateLavaAudioOcclusionStep(
    LavaAudioOcclusionState & /*state*/,
    bool /*hasLavaInRange*/,
    float /*nearestUnoccludedDist*/,
    float /*nearestOccludedDist*/,
    uint32_t /*nowTickMs*/)
{
	return LavaAudioStepResult {};
}

void SetLoopingSfxDirectLowPass(int /*sfxId*/, bool /*enabled*/, float /*gain*/, float /*gainHf*/)
{
}

void PlaySlayerSwingSfxLoc(Point /*position*/)
{
}

} // namespace devilution
