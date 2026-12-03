#pragma once

#include "levels/gendung.h"

namespace devilution {

constexpr bool ShouldOpenTownShortcutByDefault(bool isMultiplayer, _difficulty difficulty) noexcept
{
	if (isMultiplayer)
		return false;

	return difficulty == DIFF_NIGHTMARE || difficulty == DIFF_HELL;
}

} // namespace devilution
