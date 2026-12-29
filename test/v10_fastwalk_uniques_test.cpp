#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/animationinfo.h"
#include "engine/render/infobox_layout.hpp"
#include "init.h"
#include "itemdat.h"
#include "items.h"
#include "levels/gendung.h"
#include "lighting.h"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "options.h"
#include "player.h"

namespace devilution {
namespace {

_item_indexes FindBaseItemByUniqueType(unique_base_item baseId)
{
	for (int i = 0; i <= IDI_LAST; ++i) {
		if (AllItemsList[i].iItemId == baseId) {
			return static_cast<_item_indexes>(i);
		}
	}
	return IDI_NONE;
}

int MeasureWalkTicks(Player &player, Point tile)
{
	player.position.tile = tile;
	TestPlayerStartWalkAnimation(player, Direction::South, false);
	EXPECT_GT(player.AnimInfo.numberOfFrames, 0);
	int ticks = 1;
	while (!player.AnimInfo.isLastFrame() && ticks < 32) {
		player.AnimInfo.processAnimation();
		++ticks;
	}
	return ticks;
}

class V10FastwalkUniquesTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsHellfire_ = gbIsHellfire;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsClosedRealm_ = gbIsClosedRealm;
		prevIsSpawn_ = gbIsSpawn;
		prevVanilla_ = gbVanilla;
		prevDifficulty_ = sgGameInitInfo.nDifficulty;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevSetLevel_ = setlevel;
		prevActivePlayers_ = gbActivePlayers;

		HeadlessMode = true;
		gbIsHellfire = false;
		gbIsMultiplayer = true;
		gbIsClosedRealm = false;
		gbIsSpawn = false;
		gbVanilla = false;
		setlevel = false;
		currlevel = 16;
		leveltype = DTYPE_HELL;
		sgGameInitInfo.nDifficulty = DIFF_HELL;
		gbActivePlayers = 1;

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		SetupHero(*MyPlayer, HeroClass::Barbarian);

		InitLighting();
		ClearUniqueItemFlags();
	}

	void TearDown() override
	{
		ClearUniqueItemFlags();

		HeadlessMode = prevHeadless_;
		gbIsHellfire = prevIsHellfire_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsClosedRealm = prevIsClosedRealm_;
		gbIsSpawn = prevIsSpawn_;
		gbVanilla = prevVanilla_;
		sgGameInitInfo.nDifficulty = prevDifficulty_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		setlevel = prevSetLevel_;
		gbActivePlayers = prevActivePlayers_;
	}

	void SetupHero(Player &player, HeroClass cls)
	{
		player = {};
		CreatePlayer(player, cls);
		player.plractive = true;
		player.plrlevel = currlevel;
		player._pLevel = 50;
		player._pBaseStr = 200;
		player._pBaseMag = 200;
		player._pBaseDex = 200;
		player._pBaseVit = 200;
		player.position.tile = { 40, 40 };
		player.position.future = { 40, 40 };
		player.position.old = { 40, 40 };
		player.classSkillActiveTicks = 0;
		SetPlrAnims(player);
		CalcPlrInv(player, false);
	}

	Item MakeUnique(_unique_items uid, const Player &owner, bool identified = true)
	{
		const _item_indexes baseIdx = FindBaseItemByUniqueType(UniqueItems[uid].UIItemId);
		EXPECT_NE(baseIdx, IDI_NONE);
		Item item {};
		RecreateItem(owner, item, baseIdx, static_cast<uint16_t>(CF_UNIQUE | 16), static_cast<uint32_t>(uid), UniqueItems[uid].UIValue, false);
		item._iIdentified = identified;
		item._iStatFlag = true;
		return item;
	}

	bool prevHeadless_ = false;
	bool prevIsHellfire_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	bool prevIsSpawn_ = false;
	bool prevVanilla_ = false;
	_difficulty prevDifficulty_ = DIFF_NORMAL;
	uint8_t prevCurrLevel_ = 0;
	dungeon_type prevLevelType_ = DTYPE_TOWN;
	bool prevSetLevel_ = false;
	uint8_t prevActivePlayers_ = 1;
};

TEST_F(V10FastwalkUniquesTest, TableLockstepAndZeroSaveDrift)
{
	// Version pin & active unique count invariants untouched
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000913U);

	size_t activeUniqueCount = 0;
	while (UniqueItems[activeUniqueCount].UIItemId != UITYPE_INVALID) {
		++activeUniqueCount;
	}
	EXPECT_EQ(activeUniqueCount, 114U);

	// Serenity (109) lockstep
	const UniqueItem &ser = UniqueItems[UITEM_SERENITY];
	EXPECT_EQ(static_cast<int>(UITEM_SERENITY), 109);
	EXPECT_STREQ(ser.UIName, "Serenity");
	EXPECT_EQ(ser.UIItemId, UITYPE_WARSTAFF);
	EXPECT_EQ(ser.UIMinLvl, 1);
	EXPECT_EQ(ser.UINumPL, 7);
	EXPECT_EQ(ser.UIValue, 30000);
	EXPECT_EQ(ser.powers[0].type, IPL_TOHIT);
	EXPECT_EQ(ser.powers[0].param1, 100);
	EXPECT_EQ(ser.powers[0].param2, 100);
	EXPECT_EQ(ser.powers[1].type, IPL_DAMP);
	EXPECT_EQ(ser.powers[1].param1, 150);
	EXPECT_EQ(ser.powers[1].param2, 150);
	EXPECT_EQ(ser.powers[2].type, IPL_FASTATTACK);
	EXPECT_EQ(ser.powers[2].param1, 3);
	EXPECT_EQ(ser.powers[2].param2, 3);
	EXPECT_EQ(ser.powers[3].type, IPL_DEX);
	EXPECT_EQ(ser.powers[3].param1, 20);
	EXPECT_EQ(ser.powers[3].param2, 20);
	EXPECT_EQ(ser.powers[4].type, IPL_STEALLIFE);
	EXPECT_EQ(ser.powers[4].param1, 5);
	EXPECT_EQ(ser.powers[4].param2, 5);
	EXPECT_EQ(ser.powers[5].type, IPL_ALLRES);
	EXPECT_EQ(ser.powers[5].param1, -30);
	EXPECT_EQ(ser.powers[5].param2, -30);
	EXPECT_EQ(ser.powers[6].type, IPL_FASTWALK);
	EXPECT_EQ(ser.powers[6].param1, 1);
	EXPECT_EQ(ser.powers[6].param2, 1);
	EXPECT_EQ(ser.powers[7].type, IPL_INVALID);

	// Worldbreaker (113) lockstep
	const UniqueItem &wb = UniqueItems[UITEM_WORLDBREAKER];
	EXPECT_EQ(static_cast<int>(UITEM_WORLDBREAKER), 113);
	EXPECT_STREQ(wb.UIName, "Worldbreaker");
	EXPECT_EQ(wb.UIItemId, UITYPE_GREATAXE);
	EXPECT_EQ(wb.UIMinLvl, 1);
	EXPECT_EQ(wb.UINumPL, 7);
	EXPECT_EQ(wb.UIValue, 30000);
	EXPECT_EQ(wb.powers[0].type, IPL_TOHIT);
	EXPECT_EQ(wb.powers[0].param1, 100);
	EXPECT_EQ(wb.powers[0].param2, 100);
	EXPECT_EQ(wb.powers[1].type, IPL_DAMP);
	EXPECT_EQ(wb.powers[1].param1, 200);
	EXPECT_EQ(wb.powers[1].param2, 200);
	EXPECT_EQ(wb.powers[2].type, IPL_VIT);
	EXPECT_EQ(wb.powers[2].param1, 25);
	EXPECT_EQ(wb.powers[2].param2, 25);
	EXPECT_EQ(wb.powers[3].type, IPL_FASTATTACK);
	EXPECT_EQ(wb.powers[3].param1, 2);
	EXPECT_EQ(wb.powers[3].param2, 2);
	EXPECT_EQ(wb.powers[4].type, IPL_ALLRES);
	EXPECT_EQ(wb.powers[4].param1, -30);
	EXPECT_EQ(wb.powers[4].param2, -30);
	EXPECT_EQ(wb.powers[5].type, IPL_WORLDBREAKER);
	EXPECT_EQ(wb.powers[5].param1, 10);
	EXPECT_EQ(wb.powers[5].param2, 10);
	EXPECT_EQ(wb.powers[6].type, IPL_FASTWALK);
	EXPECT_EQ(wb.powers[6].param1, 1);
	EXPECT_EQ(wb.powers[6].param2, 1);
	EXPECT_EQ(wb.powers[7].type, IPL_INVALID);

	// Shockwrath (110) remains Tier 3 Fast Walk
	const UniqueItem &sw = UniqueItems[UITEM_KADISFURY];
	EXPECT_EQ(sw.powers[4].type, IPL_FASTWALK);
	EXPECT_EQ(sw.powers[4].param1, 3);
	EXPECT_EQ(sw.powers[4].param2, 3);

	// Zero variable RNG rolls for IPL_FASTWALK
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_FASTWALK, 1, 1 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_FASTWALK, 1, 1 }, true));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_FASTWALK, 1, 3 }, false));

	// Existing saved Serenity & Worldbreaker reconstruct with identical rolls + Tier 1 FastWalk
	const Item serenity = MakeUnique(UITEM_SERENITY, *MyPlayer, true);
	EXPECT_EQ(serenity._iPLToHit, 100);
	EXPECT_EQ(serenity._iPLDam, 150);
	EXPECT_EQ(serenity._iPLDex, 20);
	EXPECT_EQ(serenity._iPLFR, -30);
	EXPECT_EQ(serenity._iPLLR, -30);
	EXPECT_EQ(serenity._iPLMR, -30);
	EXPECT_TRUE(HasAnyOf(serenity._iFlags, ItemSpecialEffect::FastWalk));
	EXPECT_FALSE(HasAnyOf(serenity._iFlags, ItemSpecialEffect::FasterWalk | ItemSpecialEffect::FastestWalk));
	EXPECT_FALSE(HasAnyOf(serenity._iDamAcFlags, ItemSpecialEffectHf::FastWalk));

	const Item worldbreaker = MakeUnique(UITEM_WORLDBREAKER, *MyPlayer, true);
	EXPECT_EQ(worldbreaker._iPLToHit, 100);
	EXPECT_EQ(worldbreaker._iPLDam, 200);
	EXPECT_EQ(worldbreaker._iPLVit, 25);
	EXPECT_EQ(worldbreaker._iPLFR, -30);
	EXPECT_EQ(worldbreaker._iPLLR, -30);
	EXPECT_EQ(worldbreaker._iPLMR, -30);
	EXPECT_TRUE(HasAnyOf(worldbreaker._iFlags, ItemSpecialEffect::FastWalk));
	EXPECT_FALSE(HasAnyOf(worldbreaker._iFlags, ItemSpecialEffect::FasterWalk | ItemSpecialEffect::FastestWalk));
	EXPECT_FALSE(HasAnyOf(worldbreaker._iDamAcFlags, ItemSpecialEffectHf::FastWalk));
}

TEST_F(V10FastwalkUniquesTest, TooltipRendersSevenCleanLinesWithoutClipping)
{
	auto verifyTooltip = [&](_unique_items uid) {
		const Item item = MakeUnique(uid, *MyPlayer, true);
		const UniqueItem &uitem = UniqueItems[uid];

		std::vector<std::vector<std::string>> groups;
		for (const auto &power : uitem.powers) {
			if (power.type == IPL_INVALID)
				break;
			const StringOrView text = PrintItemPower(power.type, item);
			const string_view sv = text.str();
			ASSERT_FALSE(sv.empty());
			EXPECT_EQ(sv.find(';'), string_view::npos) << "Tooltip line must not contain semicolons: " << sv;
			groups.push_back({ std::string(sv.data(), sv.size()) });
		}

		ASSERT_EQ(groups.size(), 7U);
		EXPECT_EQ(groups[6][0], "fast walk");

		constexpr int kGlyphHeight = 12;
		const std::vector<PositionedTextLine> layout = LayoutGroupedWrappedLines(
		    groups,
		    kUniqueInfoPowersTop,
		    kUniqueInfoPowersBottom,
		    kGlyphHeight,
		    24,
		    kGlyphHeight + 2);
		ASSERT_EQ(layout.size(), 7U);
		for (const auto &line : layout) {
			EXPECT_GE(line.y, kUniqueInfoPowersTop);
			EXPECT_LE(line.y + kGlyphHeight, kUniqueInfoPowersBottom);
		}
	};

	verifyTooltip(UITEM_SERENITY);
	verifyTooltip(UITEM_WORLDBREAKER);
}

TEST_F(V10FastwalkUniquesTest, PositiveWalkTiersAndNonAdditiveClassBuffStacking)
{
	// 1. Identified Worldbreaker on Slayer -> Tier 1
	Player &slayer = *MyPlayer;
	SetupHero(slayer, HeroClass::Barbarian);
	slayer.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_WORLDBREAKER, slayer, true);
	CalcPlrInv(slayer, false);
	EXPECT_EQ(GetPlayerWalkSpeedTier(slayer), 1);
	EXPECT_TRUE(HasAnyOf(slayer._pIFlags, ItemSpecialEffect::FastWalk));

	// 2. Slayer + Worldbreaker + Bloodlust -> Tier 2 (NOT Tier 3)
	slayer.classSkillActiveTicks = 100;
	CalcPlrInv(slayer, false);
	ASSERT_TRUE(slayer.IsAdrenalineActive());
	EXPECT_EQ(GetPlayerWalkSpeedTier(slayer), 2);

	// Verify animation ticks match Slayer + Bloodlust alone (strictly non-additive)
	Player &slayerBuffOnly = Players[1];
	SetupHero(slayerBuffOnly, HeroClass::Barbarian);
	slayerBuffOnly.classSkillActiveTicks = 100;
	CalcPlrInv(slayerBuffOnly, false);
	ASSERT_EQ(GetPlayerWalkSpeedTier(slayerBuffOnly), 2);

	Player &shockwrathHero = Players[2];
	SetupHero(shockwrathHero, HeroClass::Warrior);
	shockwrathHero.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_KADISFURY, shockwrathHero, true);
	CalcPlrInv(shockwrathHero, false);
	EXPECT_EQ(GetPlayerWalkSpeedTier(shockwrathHero), 3);

	int totalTicksCombined = 0;
	int totalTicksBuffOnly = 0;
	int totalTicksTier3 = 0;
	for (int dx = 0; dx < 14; ++dx) {
		const Point tile { 30 + dx, 40 };
		const int tCombined = MeasureWalkTicks(slayer, tile);
		const int tBuffOnly = MeasureWalkTicks(slayerBuffOnly, tile);
		const int tTier3 = MeasureWalkTicks(shockwrathHero, tile);
		EXPECT_EQ(tCombined, tBuffOnly) << "Worldbreaker + Bloodlust must match Tier 2 ticks at tile x=" << tile.x;
		totalTicksCombined += tCombined;
		totalTicksBuffOnly += tBuffOnly;
		totalTicksTier3 += tTier3;
	}
	EXPECT_EQ(totalTicksCombined, totalTicksBuffOnly);
	EXPECT_GT(totalTicksCombined, totalTicksTier3) << "Tier 2 must remain slower than Tier 3 (Shockwrath)";

	// 3. Identified Serenity on Monk -> Tier 1
	Player &monk = *MyPlayer;
	SetupHero(monk, HeroClass::Monk);
	monk.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_SERENITY, monk, true);
	CalcPlrInv(monk, false);
	EXPECT_EQ(GetPlayerWalkSpeedTier(monk), 1);
	EXPECT_TRUE(HasAnyOf(monk._pIFlags, ItemSpecialEffect::FastWalk));

	// 4. Monk + Serenity + Inner Focus -> Tier 2 (NOT Tier 3)
	monk.classSkillActiveTicks = 100;
	CalcPlrInv(monk, false);
	ASSERT_TRUE(monk.IsInnerFocusActive());
	EXPECT_EQ(GetPlayerWalkSpeedTier(monk), 2);

	Player &monkBuffOnly = Players[1];
	SetupHero(monkBuffOnly, HeroClass::Monk);
	monkBuffOnly.classSkillActiveTicks = 100;
	CalcPlrInv(monkBuffOnly, false);
	ASSERT_EQ(GetPlayerWalkSpeedTier(monkBuffOnly), 2);

	for (int dx = 0; dx < 14; ++dx) {
		const Point tile { 30 + dx, 42 };
		EXPECT_EQ(MeasureWalkTicks(monk, tile), MeasureWalkTicks(monkBuffOnly, tile))
		    << "Serenity + Inner Focus must match Tier 2 ticks at tile x=" << tile.x;
	}
}

TEST_F(V10FastwalkUniquesTest, NegativeUnidentifiedGateAndMultiSourceNonAdditiveCap)
{
	// Baseline naked walk ticks
	Player &naked = Players[1];
	SetupHero(naked, HeroClass::Barbarian);
	ASSERT_EQ(GetPlayerWalkSpeedTier(naked), 0);

	// Unidentified Worldbreaker grants Tier 0
	Player &slayer = *MyPlayer;
	SetupHero(slayer, HeroClass::Barbarian);
	slayer.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_WORLDBREAKER, slayer, /*identified=*/false);
	CalcPlrInv(slayer, false);
	EXPECT_EQ(GetPlayerWalkSpeedTier(slayer), 0);
	EXPECT_FALSE(HasAnyOf(slayer._pIFlags, ItemSpecialEffect::FastWalk | ItemSpecialEffect::FasterWalk | ItemSpecialEffect::FastestWalk));
	EXPECT_EQ(MeasureWalkTicks(slayer, { 40, 40 }), MeasureWalkTicks(naked, { 40, 40 }));

	// Unidentified Serenity grants Tier 0
	Player &monk = *MyPlayer;
	SetupHero(monk, HeroClass::Monk);
	monk.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_SERENITY, monk, /*identified=*/false);
	CalcPlrInv(monk, false);
	EXPECT_EQ(GetPlayerWalkSpeedTier(monk), 0);
	EXPECT_FALSE(HasAnyOf(monk._pIFlags, ItemSpecialEffect::FastWalk | ItemSpecialEffect::FasterWalk | ItemSpecialEffect::FastestWalk));
	EXPECT_EQ(MeasureWalkTicks(monk, { 40, 40 }), MeasureWalkTicks(naked, { 40, 40 }));

	// Multiple Tier 1 items never sum to Tier 2
	SetupHero(slayer, HeroClass::Barbarian);
	slayer.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_WORLDBREAKER, slayer, true);
	Item tier1Ring {};
	const _item_indexes ringIdx = FindBaseItemByUniqueType(UITYPE_RING);
	ASSERT_NE(ringIdx, IDI_NONE);
	InitializeItem(tier1Ring, ringIdx);
	tier1Ring._iMagical = ITEM_QUALITY_MAGIC;
	tier1Ring._iIdentified = true;
	tier1Ring._iStatFlag = true;
	tier1Ring._iFlags |= ItemSpecialEffect::FastWalk;
	slayer.InvBody[INVLOC_RING_LEFT] = tier1Ring;
	CalcPlrInv(slayer, false);
	EXPECT_EQ(GetPlayerWalkSpeedTier(slayer), 1);

	// Tier 1 + Tier 2 item + Bloodlust resolves to Tier 2 (never Tier 3)
	Item tier2Ring = tier1Ring;
	tier2Ring._iFlags = ItemSpecialEffect::FasterWalk;
	slayer.InvBody[INVLOC_RING_RIGHT] = tier2Ring;
	slayer.classSkillActiveTicks = 100;
	CalcPlrInv(slayer, false);
	EXPECT_EQ(GetPlayerWalkSpeedTier(slayer), 2);

	// Tier 1 + Tier 2 + Tier 3 (Shockwrath) + Bloodlust resolves to Tier 3 (clamped <= 3)
	slayer.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_KADISFURY, slayer, true);
	CalcPlrInv(slayer, false);
	EXPECT_EQ(GetPlayerWalkSpeedTier(slayer), 3);
	EXPECT_LE(GetPlayerWalkSpeedTier(slayer), 3);
}

} // namespace
} // namespace devilution
