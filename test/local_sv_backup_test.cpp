#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>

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
#include "utils/file_util.h"
#include "utils/paths.h"
#include "utils/utf8.hpp"

namespace devilution {
namespace {

class LocalSvBackupTest : public ::testing::Test {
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
		    / (std::string("dx_local_sv_backup_test_") + testInfo->name());
		std::error_code ec;
		std::filesystem::remove_all(tempDir_, ec);
		std::filesystem::create_directories(tempDir_, ec);
		ASSERT_FALSE(ec) << "Failed to create temp dir: " << ec.message();

		std::string prefStr = tempDir_.string();
		if (!prefStr.empty() && prefStr.back() != DirectorySeparator)
			prefStr.push_back(DirectorySeparator);
		paths::SetPrefPath(prefStr);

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

	void PopulateSampleHero(Player &player, const char *name, HeroClass heroClass, int8_t level)
	{
		player = {};
		CreatePlayer(player, heroClass);
		player.plractive = true;
		CopyUtf8(player._pName, name, sizeof(player._pName));
		player._pLevel = level;
		player._pBaseStr = 45;
		player._pBaseMag = 90;
		player._pBaseDex = 55;
		player._pBaseVit = 60;
		player._pStatPts = 15;
		player._pExperience = 123456;
		player._pMaxHPBase = 200 << 6;
		player._pHPBase = 180 << 6;
		player._pMaxManaBase = 300 << 6;
		player._pManaBase = 250 << 6;
		player.pDiabloKillLevel = 2;

		// Memorized spells and spell levels
		player._pMemSpells = GetSpellBitmask(SpellID::Firebolt)
		    | GetSpellBitmask(SpellID::Fireball)
		    | GetSpellBitmask(SpellID::Teleport)
		    | GetSpellBitmask(SpellID::ManaShield);
		player._pSplLvl[static_cast<int8_t>(SpellID::Firebolt)] = 5;
		player._pSplLvl[static_cast<int8_t>(SpellID::Fireball)] = 8;
		player._pSplLvl[static_cast<int8_t>(SpellID::Teleport)] = 3;
		player._pSplLvl[static_cast<int8_t>(SpellID::ManaShield)] = 4;

		// Hotkeys
		player._pSplHotKey[0] = SpellID::Fireball;
		player._pSplTHotKey[0] = SpellType::Spell;
		player._pSplHotKey[1] = SpellID::Teleport;
		player._pSplTHotKey[1] = SpellType::Spell;
		player._pRSpell = SpellID::Fireball;
		player._pRSplType = SpellType::Spell;

		// Add a gold pile and a healing potion to inventory + belt
		player._pNumInv = 0;
		std::memset(player.InvGrid, 0, sizeof(player.InvGrid));

		Item gold {};
		InitializeItem(gold, IDI_GOLD);
		gold._ivalue = 2500;
		gold._iSeed = 0x12345678;
		player.InvList[0] = gold;
		player.InvGrid[0] = 1;
		player._pNumInv = 1;

		Item beltPotion {};
		InitializeItem(beltPotion, IDI_HEAL);
		beltPotion._iSeed = 0x23456789;
		player.SpdList[0] = beltPotion;

		player._pGold = CalculateGold(player);
		CalcPlrInv(player, false);
	}

	std::filesystem::path tempDir_;
	std::string prevPrefPath_;
	bool prevIsHellfire_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	bool prevIsSpawn_ = false;
	bool prevVanilla_ = false;
};

TEST_F(LocalSvBackupTest, SanitizesUnsafeAndReservedCharacterNames)
{
	EXPECT_EQ(SanitizeLocalBackupName("Aidan"), "Aidan");
	EXPECT_EQ(SanitizeLocalBackupName("Dark Knight"), "Dark Knight");
	EXPECT_EQ(SanitizeLocalBackupName("Hero_01-X"), "Hero_01-X");

	// Path traversal and directory separators
	EXPECT_EQ(SanitizeLocalBackupName("../evil"), "evil");
	EXPECT_EQ(SanitizeLocalBackupName("..\\..\\etc\\passwd"), "etc_passwd");
	EXPECT_EQ(SanitizeLocalBackupName("a/../../b"), "a_b");

	// Invalid Windows filename characters and control chars
	EXPECT_EQ(SanitizeLocalBackupName("Bad:Name*?\"<>|"), "Bad_Name");
	EXPECT_EQ(SanitizeLocalBackupName(string_view("He\x01ro\x7F\n\r", 8)), "Hero");

	// Empty / dots / separators fallback
	EXPECT_EQ(SanitizeLocalBackupName(""), "hero");
	EXPECT_EQ(SanitizeLocalBackupName("   "), "hero");
	EXPECT_EQ(SanitizeLocalBackupName("..."), "hero");
	EXPECT_EQ(SanitizeLocalBackupName("///\\\\\\"), "hero");

	// Windows reserved device names (case-insensitive)
	EXPECT_EQ(SanitizeLocalBackupName("CON"), "hero_CON");
	EXPECT_EQ(SanitizeLocalBackupName("prn"), "hero_prn");
	EXPECT_EQ(SanitizeLocalBackupName("Aux"), "hero_Aux");
	EXPECT_EQ(SanitizeLocalBackupName("nul"), "hero_nul");
	EXPECT_EQ(SanitizeLocalBackupName("COM1"), "hero_COM1");
	EXPECT_EQ(SanitizeLocalBackupName("com9"), "hero_com9");
	EXPECT_EQ(SanitizeLocalBackupName("LPT1"), "hero_LPT1");
	EXPECT_EQ(SanitizeLocalBackupName("lpt9"), "hero_lpt9");
}

TEST_F(LocalSvBackupTest, ExportsToEternityRealmBackupsWithCorrectExtension)
{
	const std::string expectedDir = tempDir_.string() + DIRECTORY_SEPARATOR_STR + "EternityRealmBackups" + DIRECTORY_SEPARATOR_STR;
	EXPECT_EQ(GetLocalBackupDirectory(), expectedDir);

	gbIsHellfire = false;
	EXPECT_EQ(GetLocalBackupPath("Aidan"), expectedDir + "Aidan.sv");

	gbIsHellfire = true;
	EXPECT_EQ(GetLocalBackupPath("Aidan"), expectedDir + "Aidan.hsv");
}

TEST_F(LocalSvBackupTest, DiabloSvClosedRealmRoundTrip)
{
	gbIsHellfire = false;
	gbIsMultiplayer = true;
	gbIsClosedRealm = true;

	Player &srcPlayer = Players[0];
	PopulateSampleHero(srcPlayer, "Archmage", HeroClass::Sorcerer, 25);

	std::string backupPath;
	std::string errMsg;
	ASSERT_TRUE(pfile_export_local_backup(srcPlayer, &backupPath, &errMsg)) << errMsg;
	EXPECT_TRUE(FileExists(backupPath));
	EXPECT_FALSE(FileExists(backupPath + ".tmp"));
	EXPECT_NE(backupPath.find("EternityRealmBackups"), std::string::npos);
	ASSERT_GE(backupPath.size(), 3U);
	EXPECT_EQ(backupPath.substr(backupPath.size() - 3), ".sv");

	// Strictly one-way: normal save slots in PrefPath must remain untouched
	EXPECT_FALSE(FileExists(tempDir_.string() + DIRECTORY_SEPARATOR_STR + "multi_0.sv"));
	EXPECT_FALSE(FileExists(tempDir_.string() + DIRECTORY_SEPARATOR_STR + "single_0.sv"));

	// Open and decode via native MpqArchive + ReadArchive + UnPackPlayer (as standard offline/LAN DevilutionX)
	int32_t openErr = 0;
	auto archive = MpqArchive::Open(backupPath.c_str(), openErr);
	ASSERT_TRUE(archive.has_value()) << "MpqArchive::Open failed with error " << openErr;

	size_t heroLen = 0;
	auto heroBuf = ReadArchive(*archive, "hero", &heroLen);
	ASSERT_NE(heroBuf, nullptr);
	ASSERT_EQ(heroLen, sizeof(PlayerPack));

	size_t hotkeysLen = 0;
	auto hotkeysBuf = ReadArchive(*archive, "hotkeys", &hotkeysLen);
	ASSERT_NE(hotkeysBuf, nullptr);
	EXPECT_GT(hotkeysLen, 0U);

	size_t heroItemsLen = 0;
	auto heroItemsBuf = ReadArchive(*archive, "heroitems", &heroItemsLen);
	ASSERT_NE(heroItemsBuf, nullptr);
	EXPECT_GT(heroItemsLen, 0U);

	PlayerPack pkplr {};
	std::memcpy(&pkplr, heroBuf.get(), sizeof(pkplr));
	EXPECT_EQ(pkplr.bIsHellfire, 0);

	// Unpack with gbIsClosedRealm = false to prove standard DevilutionX compatibility
	gbIsClosedRealm = false;
	Player dstPlayer {};
	UnPackPlayer(pkplr, dstPlayer);

	EXPECT_STREQ(dstPlayer._pName, "Archmage");
	EXPECT_EQ(dstPlayer._pClass, HeroClass::Sorcerer);
	EXPECT_EQ(dstPlayer._pLevel, 25);
	EXPECT_EQ(dstPlayer._pBaseStr, 45);
	EXPECT_EQ(dstPlayer._pBaseMag, 90);
	EXPECT_EQ(dstPlayer._pBaseDex, 55);
	EXPECT_EQ(dstPlayer._pBaseVit, 60);
	EXPECT_EQ(dstPlayer._pStatPts, 15);
	EXPECT_EQ(dstPlayer._pExperience, 123456U);
	EXPECT_EQ(dstPlayer._pGold, 2500);
	EXPECT_EQ(dstPlayer._pMaxHPBase, 200 << 6);
	EXPECT_EQ(dstPlayer._pHPBase, 180 << 6);
	EXPECT_EQ(dstPlayer._pMaxManaBase, 300 << 6);
	EXPECT_EQ(dstPlayer._pManaBase, 250 << 6);
	EXPECT_EQ(dstPlayer.pDiabloKillLevel, 2U);

	// Spells
	EXPECT_EQ(dstPlayer._pMemSpells, srcPlayer._pMemSpells);
	EXPECT_EQ(dstPlayer._pSplLvl[static_cast<int8_t>(SpellID::Firebolt)], 5);
	EXPECT_EQ(dstPlayer._pSplLvl[static_cast<int8_t>(SpellID::Fireball)], 8);
	EXPECT_EQ(dstPlayer._pSplLvl[static_cast<int8_t>(SpellID::Teleport)], 3);
	EXPECT_EQ(dstPlayer._pSplLvl[static_cast<int8_t>(SpellID::ManaShield)], 4);

	// Inventory & Belt
	EXPECT_EQ(dstPlayer._pNumInv, 1);
	EXPECT_EQ(dstPlayer.InvList[0].IDidx, IDI_GOLD);
	EXPECT_EQ(dstPlayer.InvList[0]._ivalue, 2500);
	EXPECT_EQ(dstPlayer.SpdList[0].IDidx, IDI_HEAL);
	EXPECT_FALSE(dstPlayer.InvBody[INVLOC_HAND_LEFT].isEmpty());
	EXPECT_EQ(dstPlayer.InvBody[INVLOC_HAND_LEFT].IDidx, srcPlayer.InvBody[INVLOC_HAND_LEFT].IDidx);
}

TEST_F(LocalSvBackupTest, HellfireHsvRoundTripAndAtomicOverwrite)
{
	gbIsHellfire = true;
	gbIsMultiplayer = false;
	gbIsClosedRealm = false;

	Player &srcPlayer = Players[0];
	PopulateSampleHero(srcPlayer, "MonkHero", HeroClass::Monk, 10);

	std::string backupPath1;
	std::string errMsg;
	ASSERT_TRUE(pfile_export_local_backup(srcPlayer, &backupPath1, &errMsg)) << errMsg;
	ASSERT_GE(backupPath1.size(), 4U);
	EXPECT_EQ(backupPath1.substr(backupPath1.size() - 4), ".hsv");
	EXPECT_TRUE(FileExists(backupPath1));
	EXPECT_FALSE(FileExists(backupPath1 + ".tmp"));

	// Advance level and atomically overwrite existing backup
	srcPlayer._pLevel = 30;
	srcPlayer._pExperience = 987654;

	std::string backupPath2;
	ASSERT_TRUE(pfile_export_local_backup(srcPlayer, &backupPath2, &errMsg)) << errMsg;
	EXPECT_EQ(backupPath1, backupPath2);
	EXPECT_FALSE(FileExists(backupPath2 + ".tmp"));

	int32_t openErr = 0;
	auto archive = MpqArchive::Open(backupPath2.c_str(), openErr);
	ASSERT_TRUE(archive.has_value()) << "MpqArchive::Open failed with error " << openErr;

	size_t heroLen = 0;
	auto heroBuf = ReadArchive(*archive, "hero", &heroLen);
	ASSERT_NE(heroBuf, nullptr);
	ASSERT_EQ(heroLen, sizeof(PlayerPack));

	PlayerPack pkplr {};
	std::memcpy(&pkplr, heroBuf.get(), sizeof(pkplr));
	EXPECT_EQ(pkplr.bIsHellfire, 1);

	Player dstPlayer {};
	UnPackPlayer(pkplr, dstPlayer);

	EXPECT_STREQ(dstPlayer._pName, "MonkHero");
	EXPECT_EQ(dstPlayer._pClass, HeroClass::Monk);
	EXPECT_EQ(dstPlayer._pLevel, 30);
	EXPECT_EQ(dstPlayer._pExperience, 987654U);
	EXPECT_EQ(dstPlayer._pMemSpells, srcPlayer._pMemSpells);
	EXPECT_EQ(dstPlayer._pGold, 2500);
}

TEST_F(LocalSvBackupTest, RefusesUninitializedOrInactiveHeroWithoutTouchingFiles)
{
	gbIsHellfire = false;
	gbIsMultiplayer = true;
	gbIsClosedRealm = true;

	// 1. Blank name hero must be refused before creating EternityRealmBackups/
	{
		Player blank {};
		blank.plractive = true;
		blank._pLevel = 10;
		blank._pName[0] = '\0';
		std::string outPath;
		std::string outErr;
		EXPECT_FALSE(pfile_export_local_backup(blank, &outPath, &outErr));
		EXPECT_FALSE(outErr.empty());
		EXPECT_TRUE(outPath.empty());
		EXPECT_FALSE(DirectoryExists(GetLocalBackupDirectory().c_str()));
	}

	// 2. Level-0 hero must be refused before creating EternityRealmBackups/
	{
		Player lvlZero {};
		CreatePlayer(lvlZero, HeroClass::Warrior);
		lvlZero.plractive = true;
		CopyUtf8(lvlZero._pName, "ZeroLvl", sizeof(lvlZero._pName));
		lvlZero._pLevel = 0;
		std::string outPath;
		std::string outErr;
		EXPECT_FALSE(pfile_export_local_backup(lvlZero, &outPath, &outErr));
		EXPECT_FALSE(outErr.empty());
		EXPECT_FALSE(DirectoryExists(GetLocalBackupDirectory().c_str()));
	}

	// 3. Inactive hero must be refused before creating EternityRealmBackups/
	{
		Player inactive {};
		PopulateSampleHero(inactive, "InactiveHero", HeroClass::Rogue, 15);
		inactive.plractive = false;
		std::string outPath;
		std::string outErr;
		EXPECT_FALSE(pfile_export_local_backup(inactive, &outPath, &outErr));
		EXPECT_FALSE(outErr.empty());
		EXPECT_FALSE(DirectoryExists(GetLocalBackupDirectory().c_str()));
	}

	// 4. Existing valid backup must NOT be overwritten by a subsequent uninitialized/inactive hero
	Player validHero {};
	PopulateSampleHero(validHero, "Paladin", HeroClass::Warrior, 25);
	std::string validPath;
	std::string errMsg;
	ASSERT_TRUE(pfile_export_local_backup(validHero, &validPath, &errMsg)) << errMsg;
	ASSERT_TRUE(FileExists(validPath));

	Player badOverwrite {};
	CreatePlayer(badOverwrite, HeroClass::Warrior);
	CopyUtf8(badOverwrite._pName, "Paladin", sizeof(badOverwrite._pName));
	badOverwrite._pLevel = 0;
	badOverwrite.plractive = false;
	std::string badErr;
	EXPECT_FALSE(pfile_export_local_backup(badOverwrite, nullptr, &badErr));
	EXPECT_FALSE(badErr.empty());
	EXPECT_FALSE(FileExists(validPath + ".tmp"));

	// Verify original valid backup is untouched and still level 25
	int32_t openErr = 0;
	auto archive = MpqArchive::Open(validPath.c_str(), openErr);
	ASSERT_TRUE(archive.has_value()) << "MpqArchive::Open failed with error " << openErr;
	size_t heroLen = 0;
	auto heroBuf = ReadArchive(*archive, "hero", &heroLen);
	ASSERT_NE(heroBuf, nullptr);
	ASSERT_EQ(heroLen, sizeof(PlayerPack));
	PlayerPack pkplr {};
	std::memcpy(&pkplr, heroBuf.get(), sizeof(pkplr));
	gbIsClosedRealm = false;
	Player unpacked {};
	UnPackPlayer(pkplr, unpacked);
	EXPECT_STREQ(unpacked._pName, "Paladin");
	EXPECT_EQ(unpacked._pLevel, 25);
}

} // namespace
} // namespace devilution
