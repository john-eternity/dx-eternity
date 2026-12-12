#include <gtest/gtest.h>

#include "effects.h"
#include "player.h"
#include "spelldat.h"
#include "spells.h"

namespace devilution {
namespace {

Player MakePlayer(HeroClass heroClass)
{
	Player player {};
	player._pClass = heroClass;
	return player;
}

TEST(ClassSkillCast5SfxTest, AllFiveActiveClassSkillsResolveToCast5)
{
	struct SkillCase {
		HeroClass heroClass;
		SpellID spellId;
		_sfx_id expectedTableSfx;
	};

	const SkillCase kCases[] = {
		{ HeroClass::Barbarian, SpellID::Rage, IS_CAST5 },          // Slayer: Adrenaline
		{ HeroClass::Warrior, SpellID::ItemRepair, IS_CAST6 },      // Warrior: Bulwark
		{ HeroClass::Sorcerer, SpellID::StaffRecharge, IS_CAST6 },  // Sorcerer: Arcane Surge
		{ HeroClass::Rogue, SpellID::TrapDisarm, IS_CAST6 },        // Rogue: Deadeye
		{ HeroClass::Monk, SpellID::Search, IS_CAST6 },             // Monk: Inner Focus
	};

	for (const SkillCase &tc : kCases) {
		const Player player = MakePlayer(tc.heroClass);
		ASSERT_TRUE(player.IsReworkedClassSkill(tc.spellId, SpellType::Skill));

		// Runtime resolver routes all 5 active class skills to IS_CAST5 (sfx/misc/cast5.wav).
		EXPECT_EQ(ResolveSpellCastSfx(player, tc.spellId, SpellType::Skill), IS_CAST5);

		// SpellsData[52] entries remain 100% unmodified (Warden hash invariance).
		EXPECT_EQ(GetSpellData(tc.spellId).sSFX, tc.expectedTableSfx);
	}
}

TEST(ClassSkillCast5SfxTest, NonClassSpellsAndNonSkillTypesKeepSpellsDataSfx)
{
	const Player warrior = MakePlayer(HeroClass::Warrior);
	const Player monk = MakePlayer(HeroClass::Monk);

	// Monk Search cast as Scroll or Spell keeps its normal SpellsData sSFX (IS_CAST6).
	EXPECT_FALSE(monk.IsReworkedClassSkill(SpellID::Search, SpellType::Scroll));
	EXPECT_EQ(ResolveSpellCastSfx(monk, SpellID::Search, SpellType::Scroll), GetSpellData(SpellID::Search).sSFX);
	EXPECT_EQ(ResolveSpellCastSfx(monk, SpellID::Search, SpellType::Scroll), IS_CAST6);

	EXPECT_FALSE(monk.IsReworkedClassSkill(SpellID::Search, SpellType::Spell));
	EXPECT_EQ(ResolveSpellCastSfx(monk, SpellID::Search, SpellType::Spell), GetSpellData(SpellID::Search).sSFX);
	EXPECT_EQ(ResolveSpellCastSfx(monk, SpellID::Search, SpellType::Spell), IS_CAST6);

	// Cross-class SpellType::Skill does NOT override.
	EXPECT_FALSE(warrior.IsReworkedClassSkill(SpellID::TrapDisarm, SpellType::Skill));
	EXPECT_EQ(ResolveSpellCastSfx(warrior, SpellID::TrapDisarm, SpellType::Skill), GetSpellData(SpellID::TrapDisarm).sSFX);
	EXPECT_EQ(ResolveSpellCastSfx(warrior, SpellID::TrapDisarm, SpellType::Skill), IS_CAST6);

	// Representative normal spells keep their SpellsData sSFX unchanged.
	const SpellID kNormalSpells[] = {
		SpellID::Firebolt,
		SpellID::Healing,
		SpellID::Lightning,
		SpellID::Identify,
		SpellID::TownPortal,
		SpellID::Teleport,
		SpellID::ChainLightning,
		SpellID::Apocalypse,
	};
	for (const SpellID spellId : kNormalSpells) {
		EXPECT_EQ(ResolveSpellCastSfx(warrior, spellId, SpellType::Spell), GetSpellData(spellId).sSFX);
		EXPECT_EQ(ResolveSpellCastSfx(warrior, spellId, SpellType::Scroll), GetSpellData(spellId).sSFX);
		EXPECT_EQ(ResolveSpellCastSfx(warrior, spellId, SpellType::Charges), GetSpellData(spellId).sSFX);
	}
}

TEST(ClassSkillCast5SfxTest, SpellsDataTableSizeAndClassSkillEntriesUnchanged)
{
	// Confirm Warden-hashed SpellsData table retains exact 52 entries (Null + 51 spells).
	EXPECT_EQ(static_cast<int>(SpellID::LAST) + 1, 52);

	EXPECT_EQ(GetSpellData(SpellID::Rage).sSFX, IS_CAST5);
	EXPECT_EQ(GetSpellData(SpellID::ItemRepair).sSFX, IS_CAST6);
	EXPECT_EQ(GetSpellData(SpellID::StaffRecharge).sSFX, IS_CAST6);
	EXPECT_EQ(GetSpellData(SpellID::TrapDisarm).sSFX, IS_CAST6);
	EXPECT_EQ(GetSpellData(SpellID::Search).sSFX, IS_CAST6);
}

} // namespace
} // namespace devilution
