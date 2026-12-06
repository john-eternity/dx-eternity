#pragma once

#include <cstdint>

#include "levels/gendung.h"

namespace devilution {

enum class TownShortcutKind : uint8_t {
	Catacombs = 1,
	Caves = 2,
	Hell = 4,
};

constexpr uint8_t TownShortcutBitForDungeonType(dungeon_type type) noexcept
{
	switch (type) {
	case DTYPE_CATACOMBS:
		return static_cast<uint8_t>(TownShortcutKind::Catacombs);
	case DTYPE_CAVES:
		return static_cast<uint8_t>(TownShortcutKind::Caves);
	case DTYPE_HELL:
		return static_cast<uint8_t>(TownShortcutKind::Hell);
	default:
		return 0;
	}
}

constexpr uint8_t TownShortcutBitForLevel(uint8_t level) noexcept
{
	switch (level) {
	case 5:
		return static_cast<uint8_t>(TownShortcutKind::Catacombs);
	case 9:
		return static_cast<uint8_t>(TownShortcutKind::Caves);
	case 13:
		return static_cast<uint8_t>(TownShortcutKind::Hell);
	default:
		return 0;
	}
}

constexpr bool ShouldOpenTownShortcutByDefault(bool isMultiplayer, _difficulty difficulty) noexcept
{
	if (isMultiplayer)
		return false;

	return difficulty == DIFF_NIGHTMARE || difficulty == DIFF_HELL;
}

constexpr bool MeetsStandardTownShortcutLevel(int playerLevel, TownShortcutKind shortcut) noexcept
{
	switch (shortcut) {
	case TownShortcutKind::Catacombs:
		return playerLevel >= 8;
	case TownShortcutKind::Caves:
		return playerLevel >= 13;
	case TownShortcutKind::Hell:
		return playerLevel >= 17;
	}
	return false;
}

constexpr bool IsTownShortcutOpen(
    bool isMultiplayer,
    _difficulty difficulty,
    int playerLevel,
    uint8_t persistentTownWarps,
    uint8_t tormentSessionWarps,
    TownShortcutKind shortcut) noexcept
{
	const uint8_t bit = static_cast<uint8_t>(shortcut);

	// CLIENT-C21 (Beta): On DIFF_TORMENT (both Closed Realm/MP and Single Player),
	// open Tristram shortcuts by the standard level thresholds (Catacombs >= 8,
	// Caves >= 13, Hell >= 17) OR when unlocked during the active Torment session
	// (preserving carried lower-level unlocks). Lower-difficulty persistentTownWarps
	// remain ignored on Torment without mutating PlayerPack::pTownWarps.
	if (difficulty == DIFF_TORMENT)
		return MeetsStandardTownShortcutLevel(playerLevel, shortcut) || ((tormentSessionWarps & bit) != 0);

	if (!isMultiplayer) {
		if (ShouldOpenTownShortcutByDefault(false, difficulty))
			return true;
		return (persistentTownWarps & bit) != 0;
	}

	// Multiplayer / Closed Realm Normal, Nightmare, and Hell preserve vanilla level gates.
	return MeetsStandardTownShortcutLevel(playerLevel, shortcut);
}

} // namespace devilution
