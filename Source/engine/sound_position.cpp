#include "engine/sound_position.hpp"

#include <cmath>

#include "engine/sound_defs.hpp"
#include "player.h"

namespace devilution {

int ComputeSoundAttenuationMillibels(float deltaX, float deltaY)
{
	if (!std::isfinite(deltaX) || !std::isfinite(deltaY))
		return ATTENUATION_MIN;

	const float tileDist = std::hypot(deltaX, deltaY);
	if (!std::isfinite(tileDist))
		return ATTENUATION_MIN;

	const double rawMillibels = std::round(static_cast<double>(tileDist) * -64.0);
	if (!std::isfinite(rawMillibels) || rawMillibels <= static_cast<double>(ATTENUATION_MIN))
		return ATTENUATION_MIN;
	if (rawMillibels >= 0.0)
		return 0;

	return static_cast<int>(rawMillibels);
}

bool CalculateSoundPosition(Point soundPosition, int *plVolume, int *plPan)
{
	const Point playerPosition { MyPlayer->position.tile };
	const Displacement delta = soundPosition - playerPosition;

	const int pan = (delta.deltaX - delta.deltaY) * 256;
	*plPan = clamp(pan, PAN_MIN, PAN_MAX);

	const int volume = ComputeSoundAttenuationMillibels(
	    static_cast<float>(delta.deltaX),
	    static_cast<float>(delta.deltaY));

	if (volume <= ATTENUATION_MIN)
		return false;

	*plVolume = volume;

	return true;
}

} // namespace devilution
