#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "engine/point.hpp"
#include "engine/surface.hpp"
#include "spelldat.h"
#include "utils/stdcompat/optional.hpp"
#include "utils/stdcompat/string_view.hpp"

namespace devilution {

struct Player;

struct SpellListItem {
	Point location;
	SpellType type;
	SpellID id;
	bool isSelected;
};

string_view GetSpellDisplayName(SpellID spellId, SpellType spellType);
void AddClassSkillPanelDescription(const Player &player, SpellID spellId);
std::optional<string_view> GetClassSkillDurationCooldownLabel(SpellID spellId);
std::optional<std::string> GetClassSkillSpellBookSummary(const Player &player, SpellID spellId);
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
