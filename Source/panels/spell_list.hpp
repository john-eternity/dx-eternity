#pragma once

#include <cstddef>
#include <vector>

#include "engine/point.hpp"
#include "engine/surface.hpp"
#include "spelldat.h"

namespace devilution {

struct Player;

struct SpellListItem {
	Point location;
	SpellType type;
	SpellID id;
	bool isSelected;
};

bool HasActiveSpellTimer(const Player &player, SpellID spell);
void DrawSpell(const Surface &out);
void DrawSpellList(const Surface &out);
void DrawActiveSpellStatusIcons(const Surface &out);
std::vector<SpellListItem> GetSpellListItems();
void SetSpell();
void SetSpeedSpell(size_t slot);
void ToggleSpell(size_t slot);

/**
 * Draws the "Speed Book": the rows of known spells for quick-setting a spell that
 * show up when you click the spell slot at the control panel.
 */
void DoSpeedBook();

} // namespace devilution
