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

constexpr bool IsTownShortcutOpen(
    bool isMultiplayer,
    _difficulty difficulty,
    int playerLevel,
    uint8_t persistentTownWarps,
    uint8_t tormentSessionWarps,
    TownShortcutKind shortcut) noexcept
{
	const uint8_t bit = static_cast<uint8_t>(shortcut);

	// B1: Torment ALWAYS starts with all 3 Tristram shortcuts closed in BOTH
	// Closed Realm / Multiplayer and Single Player, ignoring player level and
	// persistent town warps from lower difficulties. Only shortcuts reached
	// during the active Torment game session are open until the game ends.
	if (difficulty == DIFF_TORMENT)
		return (tormentSessionWarps & bit) != 0;

	if (!isMultiplayer) {
		if (ShouldOpenTownShortcutByDefault(false, difficulty))
			return true;
		return (persistentTownWarps & bit) != 0;
	}

	// Multiplayer / Closed Realm Normal, Nightmare, and Hell preserve vanilla level gates.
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

} // namespace devilution
