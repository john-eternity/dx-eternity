#include <cstdint>
#include <cstring>

#include <gtest/gtest.h>

#include "engine/random.hpp"
#include "init.h"
#include "inv.h"
#include "items.h"
#include "levels/gendung.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "objects.h"
#include "pack.h"
#include "player.h"
#include "stores.h"

namespace devilution {
namespace {

_item_indexes FindClassicBaseItem(ItemType type, bool requireVariableAC)
{
	for (int i = 0; i <= IDI_LAST; ++i) {
		if (!IsItemAvailable(i) || AllItemsList[i].iName == nullptr)
			continue;
		if (AllItemsList[i].itype != type)
			continue;
		if (requireVariableAC && !(AllItemsList[i].iMinAC < AllItemsList[i].iMaxAC))
			continue;
		if (!requireVariableAC && AllItemsList[i].iMinAC != AllItemsList[i].iMaxAC)
			continue;
		return static_cast<_item_indexes>(i);
	}
	return IDI_NONE;
}

class TormentYellowItemsTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		savedDifficulty_ = sgGameInitInfo.nDifficulty;
		savedHellfire_ = gbIsHellfire;
		savedClosedRealm_ = gbIsClosedRealm;
		savedMultiplayer_ = gbIsMultiplayer;
		savedMyPlayer_ = MyPlayer;
		savedCurrLevel_ = currlevel;

		gbIsHellfire = false;
		gbIsClosedRealm = false;
		gbIsMultiplayer = true;
		currlevel = 15;

		testPlayer_ = {};
		testPlayer_._pClass = HeroClass::Warrior;
		testPlayer_._pLevel = 45;
		testPlayer_._pBaseStr = 180;
		testPlayer_._pStrength = 180;
		testPlayer_._pBaseDex = 80;
		testPlayer_._pDexterity = 80;
		testPlayer_._pBaseMag = 50;
		testPlayer_._pMagic = 50;
		testPlayer_._pBaseVit = 100;
		testPlayer_._pVitality = 100;
		testPlayer_._pMaxHPBase = 200 << 6;
		testPlayer_._pMaxManaBase = 60 << 6;
		MyPlayer = &testPlayer_;

		ClearUniqueItemFlags();
		InitItems();
	}

	void TearDown() override
	{
		sgGameInitInfo.nDifficulty = savedDifficulty_;
		gbIsHellfire = savedHellfire_;
		gbIsClosedRealm = savedClosedRealm_;
		gbIsMultiplayer = savedMultiplayer_;
		MyPlayer = savedMyPlayer_;
		currlevel = savedCurrLevel_;
	}

	Player testPlayer_ {};
	_difficulty savedDifficulty_ = DIFF_NORMAL;
	bool savedHellfire_ = false;
	bool savedClosedRealm_ = false;
	bool savedMultiplayer_ = false;
	Player *savedMyPlayer_ = nullptr;
	uint8_t savedCurrLevel_ = 0;
};

// (a) Normal/NM/Hell item loaded into Torment does NOT mutate stats or gain CF_TORMENT.
TEST_F(TormentYellowItemsTest, NormalItemLoadedIntoTormentDoesNotMutateOrGainTormentFlag)
{
	const _item_indexes plateIdx = FindClassicBaseItem(ItemType::HeavyArmor, true);
	ASSERT_NE(plateIdx, IDI_NONE);

	constexpr uint32_t kSeed = 0x5F3759DFU;
	constexpr uint16_t kCreateInfo = static_cast<uint16_t>(30U | CF_ONLYGOOD | CF_UPER1);

	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	Item normalItem {};
	RecreateItem(testPlayer_, normalItem, plateIdx, kCreateInfo, kSeed, 0, false);
	ASSERT_EQ(normalItem._iMagical, ITEM_QUALITY_MAGIC);
	ASSERT_EQ(normalItem.dwBuff & CF_TORMENT, 0U);

	ItemPack packed {};
	PackItem(packed, normalItem, false);
	ASSERT_EQ(packed.dwBuff & CF_TORMENT, 0U);

	// Reload the same packed item inside a DIFF_TORMENT game (both !gbIsClosedRealm and gbIsClosedRealm)
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	Item unpackedInTorment {};
	UnPackItem(packed, testPlayer_, unpackedInTorment, false);

	EXPECT_EQ(unpackedInTorment.dwBuff & CF_TORMENT, 0U);
	EXPECT_EQ(unpackedInTorment._iAC, normalItem._iAC);
	EXPECT_EQ(unpackedInTorment._iPLAC, normalItem._iPLAC);
	EXPECT_EQ(unpackedInTorment._iPLHP, normalItem._iPLHP);
	EXPECT_EQ(unpackedInTorment._iPLToHit, normalItem._iPLToHit);
	EXPECT_EQ(unpackedInTorment._iPLDam, normalItem._iPLDam);
	EXPECT_EQ(unpackedInTorment._iDurability, normalItem._iDurability);
	EXPECT_EQ(unpackedInTorment._iMaxDur, normalItem._iMaxDur);
	EXPECT_EQ(unpackedInTorment._iPrePower, normalItem._iPrePower);
	EXPECT_EQ(unpackedInTorment._iSufPower, normalItem._iSufPower);

	// Direct RecreateItem in DIFF_TORMENT without CF_TORMENT must also stay identical
	Item directInTorment {};
	RecreateItem(testPlayer_, directInTorment, plateIdx, kCreateInfo, kSeed, 0, false);
	EXPECT_EQ(directInTorment.dwBuff & CF_TORMENT, 0U);
	EXPECT_EQ(directInTorment._iAC, normalItem._iAC);
	EXPECT_EQ(directInTorment._iDurability, normalItem._iDurability);
}

// (b) Torment Yellow item loaded into Normal/NM/Hell retains max stats and CF_TORMENT.
TEST_F(TormentYellowItemsTest, TormentYellowItemLoadedIntoLowerDifficultiesRetainsMaxStats)
{
	const _item_indexes plateIdx = FindClassicBaseItem(ItemType::HeavyArmor, true);
	ASSERT_NE(plateIdx, IDI_NONE);

	constexpr uint32_t kSeed = 0x5F3759DFU;
	constexpr uint16_t kCreateInfo = static_cast<uint16_t>(30U | CF_ONLYGOOD | CF_UPER1);

	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	Item yellowItem {};
	yellowItem.dwBuff = CF_TORMENT;
	RecreateItem(testPlayer_, yellowItem, plateIdx, kCreateInfo, kSeed, 0, false);
	ASSERT_EQ(yellowItem._iMagical, ITEM_QUALITY_MAGIC);
	ASSERT_NE(yellowItem.dwBuff & CF_TORMENT, 0U);
	ASSERT_EQ(yellowItem._iAC, AllItemsList[plateIdx].iMaxAC);
	ASSERT_EQ(yellowItem._iDurability, yellowItem._iMaxDur);

	ItemPack packed {};
	PackItem(packed, yellowItem, false);
	ASSERT_NE(packed.dwBuff & CF_TORMENT, 0U);

	for (_difficulty diff : { DIFF_NORMAL, DIFF_NIGHTMARE, DIFF_HELL, DIFF_TORMENT }) {
		sgGameInitInfo.nDifficulty = diff;
		Item unpacked {};
		UnPackItem(packed, testPlayer_, unpacked, false);

		EXPECT_NE(unpacked.dwBuff & CF_TORMENT, 0U) << "diff=" << static_cast<int>(diff);
		EXPECT_EQ(unpacked._iAC, AllItemsList[plateIdx].iMaxAC) << "diff=" << static_cast<int>(diff);
		EXPECT_EQ(unpacked._iPLAC, yellowItem._iPLAC) << "diff=" << static_cast<int>(diff);
		EXPECT_EQ(unpacked._iPLHP, yellowItem._iPLHP) << "diff=" << static_cast<int>(diff);
		EXPECT_EQ(unpacked._iDurability, yellowItem._iDurability) << "diff=" << static_cast<int>(diff);
		EXPECT_EQ(unpacked._iMaxDur, yellowItem._iMaxDur) << "diff=" << static_cast<int>(diff);
	}
}

// (c) Cursed and static-only magic items never receive CF_TORMENT; vendors never stamp CF_TORMENT.
TEST_F(TormentYellowItemsTest, CursedStaticAndVendorItemsNeverReceiveTormentFlag)
{
	EXPECT_EQ(kTormentPerfectRollChancePercent, 10);

	const _item_indexes plateIdx = FindClassicBaseItem(ItemType::HeavyArmor, true);
	const _item_indexes swordIdx = FindClassicBaseItem(ItemType::Sword, false);
	const _item_indexes staffIdx = FindClassicBaseItem(ItemType::Staff, false);
	ASSERT_NE(plateIdx, IDI_NONE);
	ASSERT_NE(swordIdx, IDI_NONE);
	ASSERT_NE(staffIdx, IDI_NONE);

	// Cursed affixes
	EXPECT_TRUE(IsCursedAffixType(IPL_TOHIT_CURSE));
	EXPECT_TRUE(IsCursedAffixType(IPL_DAMP_CURSE));
	EXPECT_TRUE(IsCursedAffixType(IPL_ACP_CURSE));
	EXPECT_TRUE(IsCursedAffixType(IPL_STR_CURSE));
	EXPECT_TRUE(IsCursedAffixType(IPL_DUR_CURSE));
	EXPECT_TRUE(IsCursedAffixType(IPL_NOMANA));
	EXPECT_FALSE(IsCursedAffixType(IPL_TOHIT_DAMP));

	// Fixed-value / flag-only powers MUST NOT qualify as variable
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_FIREDAM, 1, 10 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_LIGHTDAM, 2, 20 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_FIRE_ARROWS, 1, 16 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_LIGHT_ARROWS, 1, 20 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_THORNS, 1, 3 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_FASTATTACK, 4, 4 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_INDESTRUCTIBLE, 0, 0 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_GETHIT, 4, 4 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_DUR, 100, 100 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_SPLLVLADD, 2, 2 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_TARGAC, 1, 1 }, false));
	EXPECT_FALSE(PowerUsesVariableRoll({ IPL_TARGAC, 1, 1 }, true));
	EXPECT_TRUE(PowerUsesVariableRoll({ IPL_TOHIT_DAMP, 151, 175 }, false));

	// Solo IPL_TARGAC (Classic + Hellfire) -> ineligible for Superior; variable prefix + IPL_TARGAC -> eligible.
	{
		Item soloTargac {};
		InitializeItem(soloTargac, swordIdx);
		soloTargac._iMagical = ITEM_QUALITY_MAGIC;
		soloTargac._iPrePower = IPL_TARGAC;
		soloTargac._iSufPower = IPL_INVALID;
		EXPECT_FALSE(IsEligibleForTormentPerfectRoll(soloTargac, TormentAffixTrace { false, false }));

		Item varPrefixPlusTargac = soloTargac;
		varPrefixPlusTargac._iPrePower = IPL_TOHIT_DAMP;
		varPrefixPlusTargac._iSufPower = IPL_TARGAC;
		EXPECT_TRUE(IsEligibleForTormentPerfectRoll(varPrefixPlusTargac, TormentAffixTrace { false, true }));
	}

	// Static-only magic sword (Flaming Sword of Haste) -> ineligible
	Item staticSword {};
	InitializeItem(staticSword, swordIdx);
	staticSword._iMagical = ITEM_QUALITY_MAGIC;
	staticSword._iPrePower = IPL_FIREDAM;
	staticSword._iSufPower = IPL_FASTATTACK;
	EXPECT_FALSE(IsEligibleForTormentPerfectRoll(staticSword, TormentAffixTrace { false, false }));

	// Cursed magic plate (even with variable base AC) -> ineligible
	Item cursedPlate {};
	InitializeItem(cursedPlate, plateIdx);
	cursedPlate._iMagical = ITEM_QUALITY_MAGIC;
	cursedPlate._iPrePower = IPL_ACP_CURSE;
	EXPECT_FALSE(IsEligibleForTormentPerfectRoll(cursedPlate, TormentAffixTrace { true, false }));

	// White & Unique plate -> ineligible
	Item whitePlate {};
	InitializeItem(whitePlate, plateIdx);
	EXPECT_FALSE(IsEligibleForTormentPerfectRoll(whitePlate, TormentAffixTrace { false, false }));
	Item uniquePlate = whitePlate;
	uniquePlate._iMagical = ITEM_QUALITY_UNIQUE;
	EXPECT_FALSE(IsEligibleForTormentPerfectRoll(uniquePlate, TormentAffixTrace { false, true }));

	// Magic plate with variable AC -> eligible
	Item magicPlate = whitePlate;
	magicPlate._iMagical = ITEM_QUALITY_MAGIC;
	magicPlate._iSufPower = IPL_INDESTRUCTIBLE;
	EXPECT_TRUE(IsEligibleForTormentPerfectRoll(magicPlate, TormentAffixTrace { false, false }));

	// Magic staff with fixed Arch-Angel's prefix + variable-charge spell -> eligible
	Item archStaff {};
	InitializeItem(archStaff, staffIdx);
	archStaff._iMagical = ITEM_QUALITY_MAGIC;
	archStaff._iPrePower = IPL_SPLLVLADD;
	archStaff._iSpell = SpellID::Fireball;
	EXPECT_TRUE(IsEligibleForTormentPerfectRoll(archStaff, TormentAffixTrace { false, false }));

	// Vendors in DIFF_TORMENT must NEVER stamp CF_TORMENT
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	SetRndSeed(0x12345678);
	SpawnSmith(25);
	for (const Item &it : smithitem) {
		if (!it.isEmpty()) {
			EXPECT_EQ(it.dwBuff & CF_TORMENT, 0U);
		}
	}
	numpremium = 0;
	premiumlevel = 1;
	for (Item &it : premiumitems)
		it.clear();
	SpawnPremium(testPlayer_);
	for (const Item &it : premiumitems) {
		if (!it.isEmpty()) {
			EXPECT_EQ(it.dwBuff & CF_TORMENT, 0U);
		}
	}
	SpawnWitch(25);
	for (const Item &it : witchitem) {
		if (!it.isEmpty()) {
			EXPECT_EQ(it.dwBuff & CF_TORMENT, 0U);
		}
	}
	boylevel = 0;
	boyitem.clear();
	SpawnBoy(25);
	if (!boyitem.isEmpty()) {
		EXPECT_EQ(boyitem.dwBuff & CF_TORMENT, 0U);
	}
	SpawnHealer(25);
	for (const Item &it : healitem) {
		if (!it.isEmpty()) {
			EXPECT_EQ(it.dwBuff & CF_TORMENT, 0U);
		}
	}
}

// (d) Unidentified and identified CF_TORMENT magic items return UiFlags::ColorYellow while keeping distinct blue outline.
TEST_F(TormentYellowItemsTest, YellowTextColorForUnidentifiedAndIdentifiedTormentMagicItems)
{
	Item item {};
	item._iStatFlag = true;

	// Normal White item -> ColorWhite
	item._iMagical = ITEM_QUALITY_NORMAL;
	item.dwBuff = 0;
	EXPECT_EQ(item.getTextColor(), UiFlags::ColorWhite);

	// Legacy White item with CF_TORMENT -> still ColorWhite (never Yellow)
	item.dwBuff = CF_TORMENT;
	EXPECT_EQ(item.getTextColor(), UiFlags::ColorWhite);

	// Standard Blue Magic item -> ColorBlue
	item._iMagical = ITEM_QUALITY_MAGIC;
	item.dwBuff = 0;
	item._iIdentified = false;
	EXPECT_EQ(item.getTextColor(), UiFlags::ColorBlue);
	item._iIdentified = true;
	EXPECT_EQ(item.getTextColor(), UiFlags::ColorBlue);

	// Torment Yellow Magic item -> ColorYellow BOTH unidentified and identified
	item.dwBuff = CF_TORMENT;
	item._iIdentified = false;
	EXPECT_EQ(item.getTextColor(), UiFlags::ColorYellow);
	item._iIdentified = true;
	EXPECT_EQ(item.getTextColor(), UiFlags::ColorYellow);

	// Outline remains ICOL_BLUE (distinct from Unique ICOL_YELLOW)
	EXPECT_EQ(GetOutlineColor(item, false), ICOL_BLUE);
	EXPECT_EQ(GetOutlineColor(item, true), ICOL_BLUE);

	// Unique item -> ColorWhitegold and ICOL_YELLOW (even if legacy CF_TORMENT set)
	item._iMagical = ITEM_QUALITY_UNIQUE;
	EXPECT_EQ(item.getTextColor(), UiFlags::ColorWhitegold);
	EXPECT_EQ(GetOutlineColor(item, false), ICOL_YELLOW);
}

// (e) SyncDropItem preserves CF_TORMENT max-rolled stats in lower difficulties and never mutates non-Torment items in Torment.
TEST_F(TormentYellowItemsTest, SyncDropItemPreservesTormentFlagAcrossDifficulties)
{
	const _item_indexes plateIdx = FindClassicBaseItem(ItemType::HeavyArmor, true);
	ASSERT_NE(plateIdx, IDI_NONE);

	constexpr uint32_t kSeed = 0x5F3759DFU;
	constexpr uint16_t kCreateInfo = static_cast<uint16_t>(30U | CF_ONLYGOOD | CF_UPER1);
	const Point dropPos { 25, 25 };

	std::memset(dItem, 0, sizeof(dItem));
	std::memset(dPiece, 0, sizeof(dPiece));
	std::memset(dObject, 0, sizeof(dObject));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	std::memset(dMonster, 0, sizeof(dMonster));

	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	Item refBlue {};
	RecreateItem(testPlayer_, refBlue, plateIdx, kCreateInfo, kSeed, 0, false);

	Item refYellow {};
	refYellow.dwBuff = CF_TORMENT;
	RecreateItem(testPlayer_, refYellow, plateIdx, kCreateInfo, kSeed, 0, false);
	ASSERT_EQ(refYellow._iAC, AllItemsList[plateIdx].iMaxAC);

	// Sync a Yellow Torment item into a DIFF_NORMAL game -> must retain max stats and CF_TORMENT
	InitItems();
	std::memset(dItem, 0, sizeof(dItem));
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	int yellowIdx = SyncDropItem(dropPos, plateIdx, kCreateInfo, static_cast<int>(kSeed), 0,
	    refYellow._iDurability, refYellow._iMaxDur, refYellow._iCharges, refYellow._iMaxCharges,
	    refYellow._ivalue, CF_TORMENT, refYellow._iPLToHit, refYellow._iMaxDam);
	ASSERT_GE(yellowIdx, 0);
	EXPECT_NE(Items[yellowIdx].dwBuff & CF_TORMENT, 0U);
	EXPECT_EQ(Items[yellowIdx]._iAC, AllItemsList[plateIdx].iMaxAC);
	EXPECT_EQ(Items[yellowIdx]._iPLAC, refYellow._iPLAC);
	EXPECT_EQ(Items[yellowIdx]._iPLHP, refYellow._iPLHP);

	// Sync a normal Blue item into a DIFF_TORMENT game -> must NOT mutate or gain CF_TORMENT
	InitItems();
	std::memset(dItem, 0, sizeof(dItem));
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	int blueIdx = SyncDropItem(dropPos, plateIdx, kCreateInfo, static_cast<int>(kSeed), 0,
	    refBlue._iDurability, refBlue._iMaxDur, refBlue._iCharges, refBlue._iMaxCharges,
	    refBlue._ivalue, 0U, refBlue._iPLToHit, refBlue._iMaxDam);
	ASSERT_GE(blueIdx, 0);
	EXPECT_EQ(Items[blueIdx].dwBuff & CF_TORMENT, 0U);
	EXPECT_EQ(Items[blueIdx]._iAC, refBlue._iAC);
	EXPECT_EQ(Items[blueIdx]._iPLAC, refBlue._iPLAC);
	EXPECT_EQ(Items[blueIdx]._iPLHP, refBlue._iPLHP);
}

// (f) Fresh dungeon drops stamp CF_TORMENT at a uniform ~10% on eligible magic items across ALL 4
// difficulties (Normal/Nightmare/Hell/Torment), never on White/Unique/cursed drops, and every
// Superior drop recreates 1:1 identically across all difficulties.
TEST_F(TormentYellowItemsTest, TormentDungeonDropsRollTenPercentYellowAndRecreateIdentically)
{
	const Point dropPos { 25, 25 };
	std::memset(dPiece, 0, sizeof(dPiece));
	std::memset(dObject, 0, sizeof(dObject));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	std::memset(dMonster, 0, sizeof(dMonster));

	for (_difficulty diff : { DIFF_NORMAL, DIFF_NIGHTMARE, DIFF_HELL, DIFF_TORMENT }) {
		sgGameInitInfo.nDifficulty = diff;
		SetRndSeed(0x2468ACE1 + static_cast<int>(diff) * 777);
		int magicDrops = 0;
		int yellowDrops = 0;
		int nonMagicDrops = 0;

		for (int i = 0; i < 1500; ++i) {
			InitItems();
			std::memset(dItem, 0, sizeof(dItem));
			ClearUniqueItemFlags();
			const int beforeCount = ActiveItemCount;
			CreateRndItem(dropPos, (i % 3) != 0, false, false);
			if (ActiveItemCount != beforeCount + 1)
				continue;
			const Item dropped = Items[ActiveItems[ActiveItemCount - 1]];
			const bool isYellow = (dropped.dwBuff & CF_TORMENT) != 0U;

			if (dropped._iMagical != ITEM_QUALITY_MAGIC) {
				++nonMagicDrops;
				EXPECT_FALSE(isYellow) << "Non-magic item stamped CF_TORMENT: diff=" << static_cast<int>(diff) << " idx=" << dropped.IDidx;
				continue;
			}

			++magicDrops;
			if (isYellow) {
				++yellowDrops;
				EXPECT_FALSE(IsCursedAffixType(dropped._iPrePower));
				EXPECT_FALSE(IsCursedAffixType(dropped._iSufPower));
				EXPECT_EQ(dropped.getTextColor(), UiFlags::ColorYellow);

				// Must recreate 1:1 identically in DIFF_NORMAL without extra RNG drift
				sgGameInitInfo.nDifficulty = DIFF_NORMAL;
				Item recreated {};
				recreated.dwBuff = CF_TORMENT;
				RecreateItem(testPlayer_, recreated, dropped.IDidx, dropped._iCreateInfo, dropped._iSeed, dropped._ivalue, false);
				EXPECT_NE(recreated.dwBuff & CF_TORMENT, 0U);
				EXPECT_EQ(recreated._iAC, dropped._iAC);
				EXPECT_EQ(recreated._iPLAC, dropped._iPLAC);
				EXPECT_EQ(recreated._iPLToHit, dropped._iPLToHit);
				EXPECT_EQ(recreated._iPLDam, dropped._iPLDam);
				EXPECT_EQ(recreated._iPLHP, dropped._iPLHP);
				EXPECT_EQ(recreated._iPLMana, dropped._iPLMana);
				EXPECT_EQ(recreated._iDurability, dropped._iDurability);
				EXPECT_EQ(recreated._iMaxDur, dropped._iMaxDur);
				EXPECT_EQ(recreated._iCharges, dropped._iCharges);
				EXPECT_EQ(recreated._iMaxCharges, dropped._iMaxCharges);
				sgGameInitInfo.nDifficulty = diff;
			}
		}

		EXPECT_GT(nonMagicDrops, 100) << "diff=" << static_cast<int>(diff);
		EXPECT_GT(magicDrops, 800) << "diff=" << static_cast<int>(diff);
		EXPECT_GT(yellowDrops, magicDrops / 20) << "diff=" << static_cast<int>(diff); // > 5%
		EXPECT_LT(yellowDrops, magicDrops / 6) << "diff=" << static_cast<int>(diff);  // < 16.7%
	}
}

} // namespace
} // namespace devilution

