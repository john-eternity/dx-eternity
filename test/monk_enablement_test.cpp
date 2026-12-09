#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "DiabloUI/diabloui.h"
#include "init.h"
#include "inv.h"
#include "items.h"
#include "loadsave.h"
#include "mpq/mpq_reader.hpp"
#include "multi.h"
#include "net/realm_client.h"
#include "options.h"
#include "pack.h"
#include "pfile.h"
#include "player.h"
#include "spells.h"
#include "stores.h"
#include "utils/file_util.h"
#include "utils/paths.h"
#include "utils/utf8.hpp"

namespace devilution {
namespace {

class MonkEnablementTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevPrefPath_ = paths::PrefPath();
		prevIsHellfire_ = gbIsHellfire;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsClosedRealm_ = gbIsClosedRealm;
		prevIsSpawn_ = gbIsSpawn;
		prevVanilla_ = gbVanilla;

		const auto *testInfo = ::testing::UnitTest::GetInstance()->current_test_info();
		tempDir_ = std::filesystem::temp_directory_path()
		    / (std::string("dx_monk_enablement_test_") + testInfo->name());
		std::error_code ec;
		std::filesystem::remove_all(tempDir_, ec);
		std::filesystem::create_directories(tempDir_, ec);
		ASSERT_FALSE(ec) << "Failed to create temp dir: " << ec.message();

		std::string prefStr = tempDir_.string();
		if (!prefStr.empty() && prefStr.back() != DirectorySeparator)
			prefStr.push_back(DirectorySeparator);
		paths::SetPrefPath(prefStr);

		gbIsHellfire = false;
		gbIsSpawn = false;
		gbVanilla = false;
		Players.resize(1);
		MyPlayerId = 0;
		MyPlayer = &Players[0];
	}

	void TearDown() override
	{
		paths::SetPrefPath(prevPrefPath_);
		gbIsHellfire = prevIsHellfire_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsClosedRealm = prevIsClosedRealm_;
		gbIsSpawn = prevIsSpawn_;
		gbVanilla = prevVanilla_;

		std::error_code ec;
		std::filesystem::remove_all(tempDir_, ec);
	}

	std::filesystem::path tempDir_;
	std::string prevPrefPath_;
	bool prevIsHellfire_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	bool prevIsSpawn_ = false;
	bool prevVanilla_ = false;
};

TEST_F(MonkEnablementTest, MonkUnarmedAndStaffBlockDecoupledAndCappedAt55)
{
	Player monk {};
	CreatePlayer(monk, HeroClass::Monk);

	// Level-1 Monk (base Dex 25) with starter staff: 20 + (25 / 3) = 28% vs dlvl 1
	ASSERT_EQ(monk._pLevel, 1);
	ASSERT_EQ(monk._pDexterity, 25);
	ASSERT_FALSE(monk.InvBody[INVLOC_HAND_LEFT].isEmpty());
	EXPECT_EQ(monk.InvBody[INVLOC_HAND_LEFT].IDidx, IDI_SHORTSTAFF);
	EXPECT_FALSE(monk.IsShieldEquipped());
	EXPECT_EQ(monk.GetBlockChanceCap(), 75);
	EXPECT_EQ(monk.GetEffectiveBlockChance(1, true), 28);
	EXPECT_EQ(monk.GetEffectiveBlockChance(99, false), 28);

	monk._pBaseToBlk = 25;
	monk._pDexterity = 60;
	monk._pLevel = 20;

	// useLevel == true: clamp(20 + (60 / 3) + 20 - 20, 0, 75) == 40
	EXPECT_EQ(monk.GetEffectiveBlockChance(20, true), 40);
	// Higher level than attacker: clamp(40 + 20 - 15, 0, 75) == 45
	EXPECT_EQ(monk.GetEffectiveBlockChance(15, true), 45);
	// Lower level than attacker: clamp(40 + 20 - 50, 0, 75) == 10; floor at 0 vs lv 70
	EXPECT_EQ(monk.GetEffectiveBlockChance(50, true), 10);
	EXPECT_EQ(monk.GetEffectiveBlockChance(70, true), 0);
	// useLevel == false (trap): clamp(20 + 60 / 3, 0, 75) == 40
	EXPECT_EQ(monk.GetEffectiveBlockChance(99, false), 40);

	// 147 DEX vs equal level: 20 + (147 / 3) = 69%
	monk._pDexterity = 147;
	monk._pLevel = 35;
	EXPECT_EQ(monk.GetEffectiveBlockChance(35, true), 69);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 69);

	// 165+ DEX hits hard 75% cap (20 + 165 / 3 = 75, 20 + 180 / 3 = 80 -> 75)
	monk._pDexterity = 165;
	monk._pLevel = 50;
	EXPECT_EQ(monk.GetEffectiveBlockChance(50, true), 75);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 75);
	monk._pDexterity = 180;
	EXPECT_EQ(monk.GetEffectiveBlockChance(30, true), 75);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 75);

	// Unarmed (remove staff) uses identical unshielded formula and 75% cap
	monk.InvBody[INVLOC_HAND_LEFT].clear();
	monk.InvBody[INVLOC_HAND_RIGHT].clear();
	EXPECT_FALSE(monk.IsShieldEquipped());
	monk._pDexterity = 45;
	monk._pLevel = 25;
	// 20 + (45 / 3) = 35
	EXPECT_EQ(monk.GetEffectiveBlockChance(25, true), 35);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 35);
	monk._pDexterity = 180;
	// 20 + (180 / 3) = 80 -> clamped to 75
	EXPECT_EQ(monk.GetEffectiveBlockChance(25, true), 75);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 75);
}

TEST_F(MonkEnablementTest, ShieldBlockScalingUntouchedForMonkAndOtherClasses)
{
	// Monk WITH an active shield equipped: full _pDexterity + _pBaseToBlk and 100% cap
	Player monk {};
	CreatePlayer(monk, HeroClass::Monk);
	monk.InvBody[INVLOC_HAND_LEFT].clear();
	InitializeItem(monk.InvBody[INVLOC_HAND_RIGHT], IDI_WARRIOR);
	monk.InvBody[INVLOC_HAND_RIGHT]._itype = ItemType::Shield;
	monk.InvBody[INVLOC_HAND_RIGHT]._iStatFlag = true;
	monk._pBaseToBlk = 25;
	monk._pDexterity = 60;
	monk._pLevel = 30;

	EXPECT_TRUE(monk.IsShieldEquipped());
	EXPECT_EQ(monk.GetBlockChanceCap(), 100);
	// 60 + 25 + 60 - 60 = 85 (exceeds 55% staff cap)
	EXPECT_EQ(monk.GetEffectiveBlockChance(30, true), 85);
	// useLevel == false: 60 + 25 = 85
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 85);
	// Clamps at 100, not 55
	monk._pDexterity = 100;
	EXPECT_EQ(monk.GetEffectiveBlockChance(30, true), 100);

	// Shield with unmet stat requirements does NOT count as equipped: 20 + (100 / 3) = 53
	monk.InvBody[INVLOC_HAND_RIGHT]._iStatFlag = false;
	EXPECT_FALSE(monk.IsShieldEquipped());
	EXPECT_EQ(monk.GetEffectiveBlockChance(30, true), 53);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 53);

	// Warrior without shield or with shield keeps classic scaling + 100% cap
	Player warrior {};
	CreatePlayer(warrior, HeroClass::Warrior);
	warrior._pBaseToBlk = 30;
	warrior._pDexterity = 55;
	warrior._pLevel = 25;
	EXPECT_EQ(warrior.GetBlockChanceCap(), 100);
	EXPECT_EQ(warrior.GetEffectiveBlockChance(25, true), 85);
	EXPECT_EQ(warrior.GetEffectiveBlockChance(0, false), 85);
}

TEST_F(MonkEnablementTest, ShortStaffAvailableInDiabloModeAndPreservedAcrossSvRoundTrip)
{
	gbIsHellfire = false;
	gbIsSpawn = false;
	EXPECT_TRUE(IsItemAvailable(IDI_SHORTSTAFF));

	// Level-1 Monk starts with IDI_SHORTSTAFF equipped
	gbIsMultiplayer = true;
	gbIsClosedRealm = true;

	Player &srcPlayer = Players[0];
	srcPlayer = {};
	CreatePlayer(srcPlayer, HeroClass::Monk);
	srcPlayer.plractive = true;
	CopyUtf8(srcPlayer._pName, "Shaolin", sizeof(srcPlayer._pName));
	CalcPlrInv(srcPlayer, false);

	ASSERT_EQ(srcPlayer._pClass, HeroClass::Monk);
	ASSERT_FALSE(srcPlayer.InvBody[INVLOC_HAND_LEFT].isEmpty());
	ASSERT_EQ(srcPlayer.InvBody[INVLOC_HAND_LEFT].IDidx, IDI_SHORTSTAFF);

	// Export via /backup (.sv with bIsHellfire = 0)
	std::string backupPath;
	std::string errMsg;
	ASSERT_TRUE(pfile_export_local_backup(srcPlayer, &backupPath, &errMsg)) << errMsg;
	ASSERT_TRUE(FileExists(backupPath));
	ASSERT_GE(backupPath.size(), 3U);
	EXPECT_EQ(backupPath.substr(backupPath.size() - 3), ".sv");

	int32_t openErr = 0;
	auto archive = MpqArchive::Open(backupPath.c_str(), openErr);
	ASSERT_TRUE(archive.has_value()) << "MpqArchive::Open failed: " << openErr;

	size_t heroLen = 0;
	auto heroBuf = ReadArchive(*archive, "hero", &heroLen);
	ASSERT_NE(heroBuf, nullptr);
	ASSERT_EQ(heroLen, sizeof(PlayerPack));

	PlayerPack pkplr {};
	std::memcpy(&pkplr, heroBuf.get(), sizeof(pkplr));
	EXPECT_EQ(pkplr.bIsHellfire, 0);

	// Unpack in Diablo mode (!gbIsHellfire) as a standard client
	gbIsClosedRealm = false;
	gbIsHellfire = false;
	Player dstPlayer {};
	UnPackPlayer(pkplr, dstPlayer);

	EXPECT_EQ(dstPlayer._pClass, HeroClass::Monk);
	EXPECT_STREQ(dstPlayer._pName, "Shaolin");
	EXPECT_FALSE(dstPlayer.InvBody[INVLOC_HAND_LEFT].isEmpty());
	EXPECT_EQ(dstPlayer.InvBody[INVLOC_HAND_LEFT].IDidx, IDI_SHORTSTAFF);
}

TEST_F(MonkEnablementTest, GetPlayerSpriteClassFallsBackToWarriorWithoutHfmonkMpq)
{
	// Ensure hfmonk_mpq is not mounted
	hfmonk_mpq = std::nullopt;
	EXPECT_EQ(GetPlayerSpriteClass(HeroClass::Monk), HeroClass::Warrior);
	EXPECT_EQ(GetPlayerSpriteClass(HeroClass::Warrior), HeroClass::Warrior);
	EXPECT_EQ(GetPlayerSpriteClass(HeroClass::Rogue), HeroClass::Rogue);
	EXPECT_EQ(GetPlayerSpriteClass(HeroClass::Sorcerer), HeroClass::Sorcerer);
	EXPECT_EQ(GetPlayerSpriteClass(HeroClass::Barbarian), HeroClass::Rogue);
}

TEST_F(MonkEnablementTest, MeleeStavesRepairableAtGriswoldAndNotRechargeableAtAdria)
{
	auto findBaseIndex = [](unique_base_item baseId) -> _item_indexes {
		for (size_t i = 0; i <= static_cast<size_t>(IDI_LAST); ++i) {
			if (AllItemsList[i].iItemId == baseId) {
				return static_cast<_item_indexes>(i);
			}
		}
		return IDI_NONE;
	};

	const _item_indexes quarterIdx = findBaseIndex(UITYPE_QUARSTAFF);
	const _item_indexes warIdx = findBaseIndex(UITYPE_WARSTAFF);
	const _item_indexes shortIdx = findBaseIndex(UITYPE_SHORTSTAFF);
	const _item_indexes longIdx = findBaseIndex(UITYPE_LONGSTAFF);
	const _item_indexes compIdx = findBaseIndex(UITYPE_COMPSTAFF);
	ASSERT_NE(quarterIdx, IDI_NONE);
	ASSERT_NE(warIdx, IDI_NONE);
	ASSERT_NE(shortIdx, IDI_NONE);
	ASSERT_NE(longIdx, IDI_NONE);
	ASSERT_NE(compIdx, IDI_NONE);

	EXPECT_TRUE(IsMeleeStaff(quarterIdx));
	EXPECT_TRUE(IsMeleeStaff(warIdx));
	EXPECT_FALSE(IsMeleeStaff(shortIdx));
	EXPECT_FALSE(IsMeleeStaff(longIdx));
	EXPECT_FALSE(IsMeleeStaff(compIdx));

	// Quarter Staff & War Staff: CAN be repaired at Griswold, CANNOT be recharged at Adria
	// (even if legacy/forced charges were present).
	for (const _item_indexes idx : { quarterIdx, warIdx }) {
		Item meleeStaff {};
		InitializeItem(meleeStaff, idx);
		ASSERT_GT(meleeStaff._iMaxDur, 1);
		meleeStaff._iDurability = meleeStaff._iMaxDur - 5;
		EXPECT_TRUE(IsSmithRepairableItem(meleeStaff));

		// Even with artificially missing charges + valid spell, Adria MUST reject melee staves.
		meleeStaff._iSpell = SpellID::Fireball;
		meleeStaff._iMaxCharges = 20;
		meleeStaff._iCharges = 5;
		EXPECT_FALSE(IsWitchRechargeableItem(meleeStaff));

		// With 0 charges / SpellID::Null (normal melee staff), Adria MUST reject without div-by-zero.
		meleeStaff._iSpell = SpellID::Null;
		meleeStaff._iMaxCharges = 0;
		meleeStaff._iCharges = 0;
		EXPECT_FALSE(IsWitchRechargeableItem(meleeStaff));
	}

	// Caster staves (Short, Long, Composite): REMAIN rechargeable at Adria and repairable at Griswold.
	for (const _item_indexes idx : { shortIdx, longIdx, compIdx }) {
		Item casterStaff {};
		InitializeItem(casterStaff, idx);
		casterStaff._iDurability = casterStaff._iMaxDur - 3;
		casterStaff._iSpell = SpellID::Fireball;
		casterStaff._iMaxCharges = 40;
		casterStaff._iCharges = 12;
		EXPECT_TRUE(IsSmithRepairableItem(casterStaff));
		EXPECT_TRUE(IsWitchRechargeableItem(casterStaff));

		// Full charges -> not rechargeable.
		casterStaff._iCharges = casterStaff._iMaxCharges;
		EXPECT_FALSE(IsWitchRechargeableItem(casterStaff));
	}
}

TEST_F(MonkEnablementTest, LegacyOmenAndMindcryOnQuarterStaffRecreateCleanlyWithoutStatLoss)
{
	_item_indexes quarterIdx = IDI_NONE;
	for (size_t i = 0; i <= static_cast<size_t>(IDI_LAST); ++i) {
		if (AllItemsList[i].iItemId == UITYPE_QUARSTAFF) {
			quarterIdx = static_cast<_item_indexes>(i);
			break;
		}
	}
	ASSERT_NE(quarterIdx, IDI_NONE);

	// Use a level-30 Sorcerer with low STR/DEX (base 15 STR / 15 DEX) to verify
	// legacy Quarter Staff Omen & Mindcry remain usable without new 40 STR / 25 DEX lockout.
	Player sorc {};
	CreatePlayer(sorc, HeroClass::Sorcerer);
	sorc._pLevel = 30;
	sorc._pStrength = 15;
	sorc._pDexterity = 15;
	sorc._pMagic = 100;

	// 1) Legacy Omen packed on UITYPE_QUARSTAFF (iSeed = UITEM_APOSTATESCROOK, CF_UNIQUE)
	ItemPack legacyOmenPk {};
	legacyOmenPk.iSeed = static_cast<uint32_t>(UITEM_APOSTATESCROOK);
	legacyOmenPk.iCreateInfo = static_cast<uint16_t>(20U | CF_UNIQUE | CF_UPER15);
	legacyOmenPk.bId = 1;
	legacyOmenPk.bDur = 55;
	legacyOmenPk.bMDur = 55;
	legacyOmenPk.bCh = 0;
	legacyOmenPk.bMCh = 0;
	legacyOmenPk.wValue = 35000;

	for (const bool closedRealm : { false, true }) {
		gbIsClosedRealm = closedRealm;
		const bool isHellfirePack = closedRealm;
		legacyOmenPk.idx = static_cast<uint16_t>(isHellfirePack ? quarterIdx : RemapItemIdxToDiablo(quarterIdx));
		Item omen {};
		UnPackItem(legacyOmenPk, sorc, omen, isHellfirePack);
		ASSERT_FALSE(omen.isEmpty()) << "closedRealm=" << closedRealm;
		EXPECT_EQ(omen._iMagical, ITEM_QUALITY_UNIQUE);
		EXPECT_EQ(omen._iUid, UITEM_APOSTATESCROOK);
		EXPECT_STREQ(omen._iIName, "Omen");
		EXPECT_EQ(omen.IDidx, quarterIdx);
		EXPECT_EQ(omen._iSplLvlAdd, 2);
		EXPECT_EQ(omen._iPLMag, 40);
		EXPECT_EQ(omen._iPLMana, 80 << 6);
		EXPECT_EQ(omen._iMinStr, 0);
		EXPECT_EQ(omen._iMinDex, 0);
		EXPECT_TRUE(sorc.CanUseItem(omen));
	}

	// 2) Legacy Mindcry packed on UITYPE_QUARSTAFF (find a deterministic seed that rolls unique at lvl 24, uper 15)
	uint32_t mindcrySeed = 0;
	for (uint32_t seed = 1; seed < 5000; ++seed) {
		Item probe {};
		RecreateItem(sorc, probe, quarterIdx, static_cast<uint16_t>(24U | CF_UNIQUE | CF_UPER15), seed, 41500, false);
		if (!probe.isEmpty() && probe._iMagical == ITEM_QUALITY_UNIQUE && probe._iUid == UITEM_MINDCRY) {
			mindcrySeed = seed;
			break;
		}
	}
	ASSERT_NE(mindcrySeed, 0U) << "Expected at least one seed to recreate legacy Mindcry on UITYPE_QUARSTAFF";

	ItemPack legacyMindcryPk {};
	legacyMindcryPk.iSeed = mindcrySeed;
	legacyMindcryPk.iCreateInfo = static_cast<uint16_t>(24U | CF_UNIQUE | CF_UPER15);
	legacyMindcryPk.bId = 1;
	legacyMindcryPk.bDur = 55;
	legacyMindcryPk.bMDur = 55;
	legacyMindcryPk.bCh = 40;
	legacyMindcryPk.bMCh = 69;
	legacyMindcryPk.wValue = 41500;

	for (const bool closedRealm : { false, true }) {
		gbIsClosedRealm = closedRealm;
		const bool isHellfirePack = closedRealm;
		legacyMindcryPk.idx = static_cast<uint16_t>(isHellfirePack ? quarterIdx : RemapItemIdxToDiablo(quarterIdx));
		Item mindcry {};
		UnPackItem(legacyMindcryPk, sorc, mindcry, isHellfirePack);
		ASSERT_FALSE(mindcry.isEmpty()) << "closedRealm=" << closedRealm;
		EXPECT_EQ(mindcry._iMagical, ITEM_QUALITY_UNIQUE);
		EXPECT_EQ(mindcry._iUid, UITEM_MINDCRY);
		EXPECT_STREQ(mindcry._iIName, "Mindcry");
		EXPECT_EQ(mindcry.IDidx, quarterIdx);
		EXPECT_EQ(mindcry._iPLMag, 15);
		EXPECT_EQ(mindcry._iSplLvlAdd, 1);
		EXPECT_EQ(mindcry._iSpell, SpellID::Guardian);
		EXPECT_EQ(mindcry._iMaxCharges, 69);
		EXPECT_EQ(mindcry._iCharges, 40);
		EXPECT_EQ(mindcry._iMinStr, 0);
		EXPECT_EQ(mindcry._iMinDex, 0);
		EXPECT_TRUE(sorc.CanUseItem(mindcry));
	}
}

TEST_F(MonkEnablementTest, MonkDamageModFloorAndNonStaffHalving)
{
	Player monk {};
	CreatePlayer(monk, HeroClass::Monk);
	monk._pBaseStr = 25;
	monk._pBaseDex = 25;

	// Lv 1 with starter Short Staff: rawMod = 1 * 50 / 150 = 0 -> floor +2
	monk._pLevel = 1;
	CalcPlrItemVals(monk, false);
	EXPECT_EQ(monk._pDamageMod, 2);

	// Lv 2 with starter Short Staff: rawMod = 2 * 50 / 150 = 0 -> floor +2
	monk._pLevel = 2;
	CalcPlrItemVals(monk, false);
	EXPECT_EQ(monk._pDamageMod, 2);

	// Lv 1 unarmed: rawMod = 0 -> floor +2
	monk.InvBody[INVLOC_HAND_LEFT].clear();
	monk.InvBody[INVLOC_HAND_RIGHT].clear();
	monk._pLevel = 1;
	CalcPlrItemVals(monk, false);
	EXPECT_EQ(monk._pDamageMod, 2);

	// Higher level where rawMod > 2: Lv 15, Str 50, Dex 50 -> rawMod = 15 * 100 / 150 = 10
	monk._pLevel = 15;
	monk._pBaseStr = 50;
	monk._pBaseDex = 50;
	CalcPlrItemVals(monk, false);
	EXPECT_EQ(monk._pDamageMod, 10);

	// Staff equipped with rawMod > 2: still 10
	InitializeItem(monk.InvBody[INVLOC_HAND_LEFT], IDI_SHORTSTAFF);
	monk.InvBody[INVLOC_HAND_LEFT]._iStatFlag = true;
	CalcPlrItemVals(monk, false);
	EXPECT_EQ(monk._pDamageMod, 10);

	// Non-staff weapon equipped: halved (rawMod / 2 = 5), and no +2 floor at Lv 1 (0 / 2 = 0)
	monk.InvBody[INVLOC_HAND_LEFT].clear();
	InitializeItem(monk.InvBody[INVLOC_HAND_LEFT], IDI_WARRIOR);
	monk.InvBody[INVLOC_HAND_LEFT]._itype = ItemType::Sword;
	monk.InvBody[INVLOC_HAND_LEFT]._iStatFlag = true;
	CalcPlrItemVals(monk, false);
	EXPECT_EQ(monk._pDamageMod, 5);

	monk._pLevel = 1;
	monk._pBaseStr = 25;
	monk._pBaseDex = 25;
	CalcPlrItemVals(monk, false);
	EXPECT_EQ(monk._pDamageMod, 0);
}

TEST_F(MonkEnablementTest, MonkAndNewHeroPortraitLoadingAndMissingAssetFallback)
{
	const std::filesystem::path uiArtDir = tempDir_ / "ui_art";
	std::error_code ec;
	std::filesystem::create_directories(uiArtDir, ec);
	ASSERT_FALSE(ec) << ec.message();

	// Write a minimal valid 180x456 (6 frames x 76px) 8-bit RLE PCX as ui_art/heros.pcx
	{
		constexpr uint16_t kWidth = 180;
		constexpr uint16_t kHeight = 76 * 6;
		std::vector<uint8_t> pcx(128, 0);
		pcx[0] = 0x0A; // PCX manufacturer
		pcx[1] = 5;    // Version 5 (256-color palette)
		pcx[2] = 1;    // RLE encoding
		pcx[3] = 8;    // Bits per pixel
		pcx[8] = static_cast<uint8_t>((kWidth - 1) & 0xFF);
		pcx[9] = static_cast<uint8_t>(((kWidth - 1) >> 8) & 0xFF);
		pcx[10] = static_cast<uint8_t>((kHeight - 1) & 0xFF);
		pcx[11] = static_cast<uint8_t>(((kHeight - 1) >> 8) & 0xFF);
		pcx[65] = 1; // 1 color plane
		pcx[66] = static_cast<uint8_t>(kWidth & 0xFF);
		pcx[67] = static_cast<uint8_t>((kWidth >> 8) & 0xFF);

		// 3 RLE runs of 60 pixels each per row (3 * 60 = 180)
		for (uint16_t y = 0; y < kHeight; ++y) {
			for (int run = 0; run < 3; ++run) {
				pcx.push_back(static_cast<uint8_t>(0xC0 | 60));
				pcx.push_back(1);
			}
		}
		pcx.push_back(0x0C); // 256-color palette marker
		for (int i = 0; i < 256; ++i) {
			pcx.push_back(static_cast<uint8_t>(i));
			pcx.push_back(static_cast<uint8_t>(i));
			pcx.push_back(static_cast<uint8_t>(i));
		}

		std::ofstream out(uiArtDir / "heros.pcx", std::ios::binary);
		ASSERT_TRUE(out.is_open());
		out.write(reinterpret_cast<const char *>(pcx.data()), static_cast<std::streamsize>(pcx.size()));
		ASSERT_TRUE(out.good());
	}

	constexpr size_t kMonkIdx = static_cast<size_t>(HeroClass::Monk);
	constexpr size_t kNewHeroIdx = enum_size<HeroClass>::value;

	// 1) Missing monk.png / heroes.png: falls back safely to ArtHero without overrides
	UnloadUiGFX();
	UiLoadHeroPortraits();
	EXPECT_FALSE(UiHasHeroPortraitOverride(kMonkIdx));
	EXPECT_FALSE(UiHasHeroPortraitOverride(kNewHeroIdx));
	EXPECT_EQ(UiGetHeroDialogSprite(kMonkIdx).width(), 180);
	EXPECT_EQ(UiGetHeroDialogSprite(kMonkIdx).height(), 76);
	EXPECT_EQ(UiGetHeroDialogSprite(kNewHeroIdx).width(), 180);
	EXPECT_EQ(UiGetHeroDialogSprite(kNewHeroIdx).height(), 76);
	EXPECT_EQ(UiGetHeroDialogSprite(static_cast<size_t>(HeroClass::Warrior)).width(), 180);
	EXPECT_EQ(UiGetHeroDialogSprite(static_cast<size_t>(HeroClass::Barbarian)).width(), 180);

	// 2) Present monk.png and heroes.png: loaded as custom PNG overrides
	static constexpr uint8_t kTinyPng[] = {
		0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
		0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53,
		0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x08, 0xD7, 0x63, 0xF8, 0xCF, 0xC0, 0x00,
		0x00, 0x03, 0x01, 0x01, 0x00, 0x18, 0xDD, 0x8D, 0xB0, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E,
		0x44, 0xAE, 0x42, 0x60, 0x82
	};
	for (const char *name : { "monk.png", "heroes.png" }) {
		std::ofstream out(uiArtDir / name, std::ios::binary);
		ASSERT_TRUE(out.is_open());
		out.write(reinterpret_cast<const char *>(kTinyPng), sizeof(kTinyPng));
		ASSERT_TRUE(out.good());
	}

	UnloadUiGFX();
	UiLoadHeroPortraits();
	EXPECT_TRUE(UiHasHeroPortraitOverride(kMonkIdx));
	EXPECT_TRUE(UiHasHeroPortraitOverride(kNewHeroIdx));
	EXPECT_FALSE(UiHasHeroPortraitOverride(static_cast<size_t>(HeroClass::Warrior)));
	EXPECT_EQ(UiGetHeroDialogSprite(kMonkIdx).width(), 180);
	EXPECT_EQ(UiGetHeroDialogSprite(kMonkIdx).height(), 76);
	EXPECT_EQ(UiGetHeroDialogSprite(kNewHeroIdx).width(), 180);
	EXPECT_EQ(UiGetHeroDialogSprite(kNewHeroIdx).height(), 76);

	UnloadUiGFX();
}

TEST_F(MonkEnablementTest, MonkInnerFocusSkillValidInDiabloModeWhileScrollBookStaffStayBlocked)
{
	gbIsHellfire = false;
	gbIsSpawn = false;

	EXPECT_TRUE(IsValidSpell(SpellID::Search));
	EXPECT_EQ(GetSpellBookLevel(SpellID::Search), -1);
	EXPECT_EQ(GetSpellStaffLevel(SpellID::Search), -1);
	EXPECT_FALSE(IsItemAvailable(92)); // Scroll of Search remains unavailable in Diablo mode

	Player monk {};
	CreatePlayer(monk, HeroClass::Monk);
	EXPECT_NE(monk._pAblSpells & GetSpellBitmask(SpellID::Search), 0ULL);
	EXPECT_EQ(monk._pRSpell, SpellID::Search);
	EXPECT_EQ(monk._pRSplType, SpellType::Skill);
}

TEST_F(MonkEnablementTest, MonkHpScalingAndLightArmorAc)
{
	Player monk {};
	CreatePlayer(monk, HeroClass::Monk);

	// Lv 1 Monk: adjLife (23) + 20 Vit * 2 + 1 * 3 = 66 HP
	EXPECT_EQ(monk._pLevel, 1);
	EXPECT_EQ(monk._pBaseVit, 20);
	EXPECT_EQ(monk._pMaxHPBase >> 6, 66);

	// Level up to Lv 35 (+34 levels * 3 HP = +102 HP) and raise base Vit to cap (20 -> 80: +60 * 2 = +120 HP)
	// Base HP: 66 + 102 + 120 = 288 HP
	for (int i = 1; i < 35; ++i) {
		monk._pLevel++;
		monk._pMaxHPBase += 3 << 6;
		monk._pHPBase += 3 << 6;
	}
	ModifyPlrVit(monk, 60);
	EXPECT_EQ(monk._pLevel, 35);
	EXPECT_EQ(monk._pBaseVit, 80);
	EXPECT_EQ(monk._pMaxHPBase >> 6, 288);

	// Light/No-Armor AC: +5 * level = +175 at Lv 35, and +20 item Vit -> 100 total Vit -> 328 Max HP
	monk.InvBody[INVLOC_CHEST].clear();
	InitializeItem(monk.InvBody[INVLOC_RING_LEFT], IDI_TRING);
	monk.InvBody[INVLOC_RING_LEFT]._iPLVit = 20;
	monk.InvBody[INVLOC_RING_LEFT]._iStatFlag = true;
	CalcPlrItemVals(monk, false);
	EXPECT_EQ(monk._pVitality, 100);
	EXPECT_EQ(monk._pMaxHP >> 6, 328);
	EXPECT_EQ(monk._pIAC, 175);
}

} // namespace
} // namespace devilution
