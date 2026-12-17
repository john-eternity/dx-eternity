#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/random.hpp"
#include "init.h"
#include "inv.h"
#include "itemdat.h"
#include "items.h"
#include "levels/gendung.h"
#include "levels/reliquary_wfc.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "options.h"
#include "player.h"
#include "spells.h"

namespace devilution {
namespace {

_item_indexes FindRingBaseIndex()
{
	for (int i = 0; i <= IDI_LAST; ++i) {
		if (AllItemsList[i].iItemId == UITYPE_RING) {
			return static_cast<_item_indexes>(i);
		}
	}
	return IDI_NONE;
}

class ReliquaryReprieveTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsHellfire_ = gbIsHellfire;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsClosedRealm_ = gbIsClosedRealm;
		prevDifficulty_ = sgGameInitInfo.nDifficulty;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevMyPlayer_ = MyPlayer;
		prevMyPlayerId_ = MyPlayerId;

		HeadlessMode = true;
		gbIsHellfire = false;
		gbIsMultiplayer = false;
		gbIsClosedRealm = false;
		sgGameInitInfo.nDifficulty = DIFF_HELL;
		currlevel = kReliquaryLevel2;
		leveltype = DTYPE_CATHEDRAL;
		setlevel = false;

		if (Players.size() < MAX_PLRS)
			Players.resize(MAX_PLRS);
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		*MyPlayer = {};
		MyPlayer->plractive = true;
		MyPlayer->plrlevel = currlevel;
		MyPlayer->position.tile = { 48, 48 };
		MyPlayer->position.future = { 48, 48 };
		MyPlayer->_pmode = PM_STAND;
		MyPlayer->_pClass = HeroClass::Warrior;
		MyPlayer->_pLevel = 30;
		MyPlayer->_pStrength = 100;
		MyPlayer->_pBaseStr = 100;
		MyPlayer->_pMagic = 100;
		MyPlayer->_pBaseMag = 100;
		MyPlayer->_pDexterity = 100;
		MyPlayer->_pBaseDex = 100;
		MyPlayer->_pVitality = 100;
		MyPlayer->_pBaseVit = 100;
		MyPlayer->_pMaxHP = 500 << 6;
		MyPlayer->_pMaxHPBase = 500 << 6;
		MyPlayer->_pHitPoints = 500 << 6;
		MyPlayer->_pHPBase = 500 << 6;
		MyPlayer->_pMaxMana = 200 << 6;
		MyPlayer->_pMaxManaBase = 200 << 6;
		MyPlayer->_pMana = 200 << 6;
		MyPlayer->_pManaBase = 200 << 6;
		MyPlayer->_pInvincible = false;

		ClearUniqueItemFlags();
		ResetAllReprieveStagger();
		InitItems();
	}

	void TearDown() override
	{
		ResetAllReprieveStagger();
		HeadlessMode = prevHeadless_;
		gbIsHellfire = prevIsHellfire_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsClosedRealm = prevIsClosedRealm_;
		sgGameInitInfo.nDifficulty = prevDifficulty_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		MyPlayer = prevMyPlayer_;
		MyPlayerId = prevMyPlayerId_;
	}

	Item MakeReprieve(bool identified = true)
	{
		const _item_indexes ringIdx = FindRingBaseIndex();
		EXPECT_NE(ringIdx, IDI_NONE);
		Item ring {};
		RecreateItem(*MyPlayer, ring, ringIdx, static_cast<uint16_t>(18U | CF_UNIQUE), static_cast<uint32_t>(UITEM_REPRIEVE), UniqueItems[UITEM_REPRIEVE].UIValue, false);
		ring._iIdentified = identified;
		ring._iStatFlag = true;
		return ring;
	}

	bool prevHeadless_ = false;
	bool prevIsHellfire_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	_difficulty prevDifficulty_ = DIFF_NORMAL;
	uint8_t prevCurrLevel_ = 0;
	dungeon_type prevLevelType_ = DTYPE_TOWN;
	Player *prevMyPlayer_ = nullptr;
	int prevMyPlayerId_ = 0;
};

TEST_F(ReliquaryReprieveTest, ReprieveTableAndTooltipInvariants)
{
	EXPECT_EQ(static_cast<int>(UITEM_REPRIEVE), 114);
	const UniqueItem &rep = UniqueItems[UITEM_REPRIEVE];
	EXPECT_STREQ(rep.UIName, "Reprieve");
	EXPECT_EQ(rep.UIItemId, UITYPE_RING);
	EXPECT_EQ(rep.UIMinLvl, 15);
	EXPECT_EQ(UniqueItems[115].UIItemId, UITYPE_INVALID);

	bool hasAllRes = false;
	bool hasAllAttr = false;
	bool hasLife = false;
	bool hasCursor = false;
	bool hasPassive = false;
	for (const auto &p : rep.powers) {
		if (p.type == IPL_ALLRES && p.param1 == 20 && p.param2 == 25)
			hasAllRes = true;
		if (p.type == IPL_ATTRIBS && p.param1 == 8 && p.param2 == 12)
			hasAllAttr = true;
		if (p.type == IPL_LIFE && p.param1 == 30 && p.param2 == 45)
			hasLife = true;
		if (p.type == IPL_INVCURS && p.param1 == ICURS_EMPYREAN_BAND)
			hasCursor = true;
		if (p.type == IPL_REPRIEVE)
			hasPassive = true;
	}
	EXPECT_TRUE(hasAllRes);
	EXPECT_TRUE(hasAllAttr);
	EXPECT_TRUE(hasLife);
	EXPECT_TRUE(hasCursor);
	EXPECT_TRUE(hasPassive);

	const Item ring = MakeReprieve(true);
	EXPECT_EQ(ring._iUid, UITEM_REPRIEVE);
	EXPECT_EQ(ring._iCurs, ICURS_EMPYREAN_BAND);
	EXPECT_EQ(ring.getName().str(), std::string_view("Reprieve"));

	const StringOrView tooltip = PrintItemPower(IPL_REPRIEVE, ring);
	const std::string_view sv(tooltip.str().data(), tooltip.str().size());
	EXPECT_NE(sv.find("Horadric Ward"), std::string_view::npos);
	EXPECT_NE(sv.find("25%"), std::string_view::npos);
	EXPECT_NE(sv.find("3s"), std::string_view::npos);
	EXPECT_NE(sv.find("Unique-Equipped"), std::string_view::npos);
}

TEST_F(ReliquaryReprieveTest, ReprieveZeroCheckUniqueShadowing)
{
	const _item_indexes ringIdx = FindRingBaseIndex();
	ASSERT_NE(ringIdx, IDI_NONE);

	// 1. 600 normal RecreateItem(..., CF_UPER15, recreate=false) rolls NEVER produce UITEM_REPRIEVE.
	for (int i = 0; i < 600; ++i) {
		ClearUniqueItemFlags();
		Item probe {};
		RecreateItem(*MyPlayer, probe, ringIdx, static_cast<uint16_t>(30U | CF_UPER15), static_cast<uint32_t>(0x12345678U + i), 0, false);
		if (probe._iMagical == ITEM_QUALITY_UNIQUE) {
			EXPECT_NE(probe._iUid, UITEM_REPRIEVE) << "Normal drop leaked UITEM_REPRIEVE on iter=" << i;
		}
	}

	// 2. Recreating Classic unique rings via RecreateItem(..., CF_UNIQUE, ...) NEVER hijacks into UITEM_REPRIEVE.
	for (int lvl = 1; lvl <= 30; ++lvl) {
		for (int trial = 0; trial < 20; ++trial) {
			Item probe {};
			const uint32_t seed = static_cast<uint32_t>(0xA0000000U + lvl * 100 + trial);
			RecreateItem(*MyPlayer, probe, ringIdx, static_cast<uint16_t>(lvl | CF_UNIQUE), seed, 0, false);
			if (probe._iMagical == ITEM_QUALITY_UNIQUE) {
				EXPECT_NE(probe._iUid, UITEM_REPRIEVE) << "RecreateItem hijacked at lvl=" << lvl;
			}
		}
	}

	// 3. Direct CF_UNIQUE recreation with iSeed == UITEM_REPRIEVE reconstructs Reprieve cleanly.
	Item spawned = MakeReprieve(true);
	EXPECT_EQ(spawned._iMagical, ITEM_QUALITY_UNIQUE);
	EXPECT_EQ(spawned._iUid, UITEM_REPRIEVE);
	EXPECT_EQ(spawned._iSeed, static_cast<uint32_t>(UITEM_REPRIEVE));
	EXPECT_NE(spawned._iCreateInfo & CF_UNIQUE, 0);
	EXPECT_GE(spawned._iPLFR, 20);
	EXPECT_LE(spawned._iPLFR, 25);
	EXPECT_GE(spawned._iPLStr, 8);
	EXPECT_LE(spawned._iPLStr, 12);
	EXPECT_GE(spawned._iPLHP, 30 << 6);
	EXPECT_LE(spawned._iPLHP, 45 << 6);
}

TEST_F(ReliquaryReprieveTest, ReprieveExclusiveReliquaryDropRate)
{
	constexpr std::array<UniqueMonsterType, 7> kDroppers = {
		UniqueMonsterType::ReliquaryAldric,
		UniqueMonsterType::ReliquaryMalen,
		UniqueMonsterType::ReliquaryGrimspire,
		UniqueMonsterType::ReliquaryVane,
		UniqueMonsterType::ReliquaryOren,
		UniqueMonsterType::ReliquaryPaleShroud,
		UniqueMonsterType::ArchWardenKellas,
	};

	// Ensure dungeon tile is walkable for SpawnUnique placement.
	SOLData.fill(TileProperties::None);
	for (int x = 0; x < MAXDUNX; ++x) {
		for (int y = 0; y < MAXDUNY; ++y) {
			dPiece[x][y] = 1;
		}
	}
	std::memset(dItem, 0, sizeof(dItem));
	std::memset(dMonster, 0, sizeof(dMonster));
	std::memset(dObject, 0, sizeof(dObject));

	// 1. Hell & Torment statistical band around 2.25% (1.8%..2.7%) across 14,000 trials.
	for (_difficulty diff : { DIFF_HELL, DIFF_TORMENT }) {
		sgGameInitInfo.nDifficulty = diff;
		SetRndSeed(diff == DIFF_HELL ? 0xCAFEBABEU : 0xDEADBEEFU);
		int drops = 0;
		constexpr int kTrials = 28000;
		for (int i = 0; i < kTrials; ++i) {
			InitItems();
			std::memset(dItem, 0, sizeof(dItem));
			Monster m {};
			m.uniqueType = kDroppers[static_cast<size_t>(i) % kDroppers.size()];
			m.position.tile = { 48, 48 };
			if (TryRollReliquaryReprieveDrop(m, false)) {
				drops++;
			}
		}
		const double rate = static_cast<double>(drops) / static_cast<double>(kTrials);
		EXPECT_GE(rate, 0.018) << "diff=" << diff << " drops=" << drops;
		EXPECT_LE(rate, 0.027) << "diff=" << diff << " drops=" << drops;
	}

	// 2. Normal & Nightmare: ZERO drops.
	for (_difficulty diff : { DIFF_NORMAL, DIFF_NIGHTMARE }) {
		sgGameInitInfo.nDifficulty = diff;
		SetRndSeed(0x11112222U);
		int drops = 0;
		for (int i = 0; i < 2000; ++i) {
			Monster m {};
			m.uniqueType = UniqueMonsterType::ArchWardenKellas;
			m.position.tile = { 48, 48 };
			if (TryRollReliquaryReprieveDrop(m, false))
				drops++;
		}
		EXPECT_EQ(drops, 0) << "Unexpected drop on diff=" << diff;
	}

	// 3. Regular mob / Bound Astral Fiend (UniqueMonsterType::None): ZERO drops.
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	SetRndSeed(0x33334444U);
	int nonUniqueDrops = 0;
	for (int i = 0; i < 2000; ++i) {
		Monster m {};
		m.uniqueType = UniqueMonsterType::None;
		m.position.tile = { 48, 48 };
		if (TryRollReliquaryReprieveDrop(m, false))
			nonUniqueDrops++;
	}
	EXPECT_EQ(nonUniqueDrops, 0);
}

TEST_F(ReliquaryReprieveTest, ReprieveUniqueEquippedEnforcement)
{
	Item r1 = MakeReprieve(true);
	Item r2 = MakeReprieve(true);
	Item rUnid = MakeReprieve(false);

	EXPECT_TRUE(IsReprieveRing(r1));
	EXPECT_TRUE(IsReprieveRing(rUnid));

	// Equip 1st Reprieve in left ring slot.
	EXPECT_TRUE(AutoEquip(*MyPlayer, r1, true));
	EXPECT_TRUE(IsReprieveRing(MyPlayer->InvBody[INVLOC_RING_LEFT]));
	EXPECT_TRUE(MyPlayer->InvBody[INVLOC_RING_RIGHT].isEmpty());

	// Swapping directly onto the SAME slot (left) is allowed.
	EXPECT_FALSE(WouldEquipDuplicateReprieve(*MyPlayer, r2, INVLOC_RING_LEFT));
	// Equipping a 2nd Reprieve into the OPPOSITE slot (right) is BLOCKED (both identified & unidentified!).
	EXPECT_TRUE(WouldEquipDuplicateReprieve(*MyPlayer, r2, INVLOC_RING_RIGHT));
	EXPECT_TRUE(WouldEquipDuplicateReprieve(*MyPlayer, rUnid, INVLOC_RING_RIGHT));
	EXPECT_FALSE(AutoEquip(*MyPlayer, r2, true));
	EXPECT_FALSE(AutoEquip(*MyPlayer, rUnid, true));
	EXPECT_TRUE(MyPlayer->InvBody[INVLOC_RING_RIGHT].isEmpty());

	// Moving Left -> Right after unequipping Left succeeds.
	MyPlayer->InvBody[INVLOC_RING_LEFT].clear();
	MyPlayer->InvBody[INVLOC_RING_RIGHT] = r1;
	EXPECT_TRUE(IsReprieveRing(MyPlayer->InvBody[INVLOC_RING_RIGHT]));
	EXPECT_TRUE(WouldEquipDuplicateReprieve(*MyPlayer, r2, INVLOC_RING_LEFT));
	EXPECT_FALSE(AutoEquip(*MyPlayer, r2, true));

	// Forced dual-equip (e.g. edited save) NEVER stacks stagger above 25%.
	MyPlayer->InvBody[INVLOC_RING_LEFT] = r1;
	MyPlayer->InvBody[INVLOC_RING_RIGHT] = r2;
	MyPlayer->_pHitPoints = 400 << 6;
	MyPlayer->_pHPBase = 400 << 6;
	ResetAllReprieveStagger();
	ApplyPlrDamage(DamageType::Physical, *MyPlayer, 100);
	const ReprieveStaggerState st = GetReprieveStaggerState(MyPlayerId);
	EXPECT_EQ(st.pool, (25 << 6));
	EXPECT_EQ(MyPlayer->_pHitPoints, 325 << 6);
}

TEST_F(ReliquaryReprieveTest, ReprieveHoradricWardDeterministicStaggerAndLethalBleed)
{
	// 1. Unidentified Reprieve has ZERO stagger effect.
	MyPlayer->InvBody[INVLOC_RING_LEFT] = MakeReprieve(false);
	EXPECT_FALSE(HasUniqueEquipped(*MyPlayer, UITEM_REPRIEVE));
	MyPlayer->_pHitPoints = 400 << 6;
	MyPlayer->_pHPBase = 400 << 6;
	ApplyPlrDamage(DamageType::Physical, *MyPlayer, 100);
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).pool, 0);
	EXPECT_EQ(MyPlayer->_pHitPoints, 300 << 6);

	// 2. Mana Shield absorbs first BEFORE 25% HP stagger.
	MyPlayer->InvBody[INVLOC_RING_LEFT] = MakeReprieve(true);
	EXPECT_TRUE(HasUniqueEquipped(*MyPlayer, UITEM_REPRIEVE));
	MyPlayer->_pHitPoints = 400 << 6;
	MyPlayer->_pHPBase = 400 << 6;
	MyPlayer->_pMana = 60 << 6;
	MyPlayer->_pManaBase = 60 << 6;
	MyPlayer->pManaShield = true;
	MyPlayer->_pSplLvl[static_cast<int8_t>(SpellID::ManaShield)] = 0; // 1:1 absorption
	ResetAllReprieveStagger();
	ApplyPlrDamage(DamageType::Physical, *MyPlayer, 100);
	// 60 absorbed by mana, 40 remaining HP damage -> 10 deferred, 30 immediate.
	EXPECT_EQ(MyPlayer->_pMana, 0);
	EXPECT_EQ(MyPlayer->_pHitPoints, 370 << 6);
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).pool, 10 << 6);
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).ticksRemaining, kReprieveStaggerTicks);

	// 3. Exact 60-tick drain to 0 with ZERO hit-recovery stunlock (_pmode != PM_GOTHIT).
	MyPlayer->pManaShield = false;
	for (int t = 0; t < kReprieveStaggerTicks; ++t) {
		MyPlayer->_pmode = PM_STAND;
		ProcessPlayers();
		EXPECT_NE(MyPlayer->_pmode, PM_GOTHIT) << "Stagger drain triggered hit recovery on tick " << t;
	}
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).pool, 0);
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).ticksRemaining, 0);
	EXPECT_EQ(MyPlayer->_pHitPoints, 360 << 6);

	// 4. Overlapping multi-hit accumulation without overflow or recursion.
	ApplyPlrDamage(DamageType::Physical, *MyPlayer, 80); // 20 deferred, 60 immediate -> HP 300
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).pool, 20 << 6);
	ProcessPlayers(); // drains 1 tick
	const int poolAfter1 = GetReprieveStaggerState(MyPlayerId).pool;
	ApplyPlrDamage(DamageType::Physical, *MyPlayer, 40); // +10 deferred, resets timer to 60
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).pool, poolAfter1 + (10 << 6));
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).ticksRemaining, kReprieveStaggerTicks);

	// 5. Town entry clears stagger pool cleanly.
	currlevel = 0;
	leveltype = DTYPE_TOWN;
	MyPlayer->plrlevel = 0;
	ProcessPlayers();
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).pool, 0);
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).ticksRemaining, 0);

	// 6. Clean lethal bleed death (PM_DEATH, never stuck alive at 0 HP).
	currlevel = kReliquaryLevel2;
	leveltype = DTYPE_CATHEDRAL;
	MyPlayer->plrlevel = kReliquaryLevel2;
	MyPlayer->_pHitPoints = 100 << 6;
	MyPlayer->_pHPBase = 100 << 6;
	MyPlayer->_pmode = PM_STAND;
	MyPlayer->_pInvincible = false;
	ApplyPlrDamage(DamageType::Physical, *MyPlayer, 120); // 30 deferred, 90 immediate -> HP 10
	EXPECT_EQ(MyPlayer->_pHitPoints, 10 << 6);
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).pool, 30 << 6);
	for (int t = 0; t < kReprieveStaggerTicks; ++t) {
		if (MyPlayer->_pmode == PM_DEATH)
			break;
		ProcessPlayers();
	}
	EXPECT_EQ(MyPlayer->_pmode, PM_DEATH);
	EXPECT_EQ(MyPlayer->_pHitPoints, 0);
	EXPECT_EQ(GetReprieveStaggerState(MyPlayerId).pool, 0);
}

} // namespace
} // namespace devilution
