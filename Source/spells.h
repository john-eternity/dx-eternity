/**
 * @file spells.h
 *
 * Interface of functionality for casting player spells.
 */
#pragma once

#include <cstdint>

#include "effects.h"
#include "player.h"

namespace devilution {

enum class SpellCheckResult : uint8_t {
	Success,
	Fail_NoMana,
	Fail_Level0,
	Fail_Busy,
};

bool IsValidSpell(SpellID spl);
bool IsValidSpellFrom(int spellFrom);
bool IsWallSpell(SpellID spl);
bool TargetsMonster(SpellID id);
int GetManaAmount(const Player &player, SpellID sn);
void ConsumeSpell(Player &player, SpellID sn);
SpellCheckResult CheckSpell(const Player &player, SpellID sn, SpellType st, bool manaonly);

/**
 * @brief Ensures the player's current readied spell is a valid selection for the character. If the current selection is
 * incompatible with the player's items and spell (for example, if the player does not currently have access to the spell),
 * the selection is cleared.
 * @note Will force a UI redraw in case the values actually change, so that the new spell reflects on the bottom panel.
 * @param player The player whose readied spell is to be checked.
 */
void EnsureValidReadiedSpell(Player &player);
void CastSpell(int id, SpellID spl, int sx, int sy, int dx, int dy, int spllvl);

/**
 * @param pnum player index
 * @param rid target player index
 */
void DoResurrect(size_t pnum, Player &target);
void DoHealOther(const Player &caster, Player &target);
int GetSpellBookLevel(SpellID s);
int GetSpellStaffLevel(SpellID s);

/**
 * @brief Resolves the cast sound effect for a spell activation at runtime.
 *
 * All five active class skills (Warrior Bulwark / ItemRepair, Rogue Deadeye / TrapDisarm,
 * Sorcerer Arcane Surge / StaffRecharge, Monk Inner Focus / Search, and Slayer Adrenaline / Rage)
 * share IS_CAST5 (sfx/misc/cast5.wav) without modifying the Warden-hashed SpellsData table.
 * Non-class spells (including Search cast as a scroll or spell) keep GetSpellData(spellId).sSFX.
 */
inline _sfx_id ResolveSpellCastSfx(const Player &player, SpellID spellId, SpellType spellType)
{
	if (player.IsReworkedClassSkill(spellId, spellType)) {
		return IS_CAST5;
	}
	return GetSpellData(spellId).sSFX;
}

/**
 * @brief Gets a value that represents the specified spellID in 64bit bitmask format.
 * For example:
 *  - spell ID  1: 0000.0000.0000.0000.0000.0000.0000.0000.0000.0000.0000.0000.0000.0000.0000.0001
 *  - spell ID 43: 0000.0000.0000.0000.0000.0100.0000.0000.0000.0000.0000.0000.0000.0000.0000.0000
 * @param spellId The id of the spell to get a bitmask for.
 * @return A 64bit bitmask representation for the specified spell.
 */
constexpr uint64_t GetSpellBitmask(SpellID spellId)
{
	const int shift = static_cast<int8_t>(spellId) - 1;
	if (shift < 0 || shift >= 64)
		return 0;
	return 1ULL << shift;
}

} // namespace devilution
