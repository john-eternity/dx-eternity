#pragma once

#include "engine/point.hpp"

namespace devilution {

int ComputeSoundAttenuationMillibels(float deltaX, float deltaY);
bool CalculateSoundPosition(Point soundPosition, int *plVolume, int *plPan);

} // namespace devilution
