#include <cstdint>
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
	monk._pBaseToBlk = 25;
	monk._pDexterity = 50;
	monk._pLevel = 20;

	// Starter staff equipped (no shield): decoupled from _pBaseToBlk (25)
	ASSERT_FALSE(monk.InvBody[INVLOC_HAND_LEFT].isEmpty());
	EXPECT_EQ(monk.InvBody[INVLOC_HAND_LEFT].IDidx, IDI_SHORTSTAFF);
	EXPECT_FALSE(monk.IsShieldEquipped());
	EXPECT_EQ(monk.GetBlockChanceCap(), 55);

	// useLevel == true: clamp((50 / 2) + (20 * 2) - (20 * 2), 0, 55) == 25
	EXPECT_EQ(monk.GetEffectiveBlockChance(20, true), 25);
	// Higher level than attacker: clamp(25 + 40 - 20, 0, 55) == 45
	EXPECT_EQ(monk.GetEffectiveBlockChance(10, true), 45);
	// Lower level than attacker (floor at 0): clamp(25 + 40 - 100, 0, 55) == 0
	EXPECT_EQ(monk.GetEffectiveBlockChance(50, true), 0);
	// useLevel == false (trap): clamp(50 / 2, 0, 55) == 25
	EXPECT_EQ(monk.GetEffectiveBlockChance(99, false), 25);

	// High dex + level advantage hits hard 55% cap
	monk._pDexterity = 150;
	monk._pLevel = 50;
	EXPECT_EQ(monk.GetEffectiveBlockChance(30, true), 55);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 55);

	// Unarmed (remove staff) uses identical unshielded formula and 55% cap
	monk.InvBody[INVLOC_HAND_LEFT].clear();
	monk.InvBody[INVLOC_HAND_RIGHT].clear();
	EXPECT_FALSE(monk.IsShieldEquipped());
	monk._pDexterity = 60;
	monk._pLevel = 25;
	EXPECT_EQ(monk.GetEffectiveBlockChance(25, true), 30);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 30);
	monk._pDexterity = 140;
	EXPECT_EQ(monk.GetEffectiveBlockChance(25, true), 55);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 55);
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

	// Shield with unmet stat requirements does NOT count as equipped
	monk.InvBody[INVLOC_HAND_RIGHT]._iStatFlag = false;
	EXPECT_FALSE(monk.IsShieldEquipped());
	EXPECT_EQ(monk.GetEffectiveBlockChance(30, true), 50);
	EXPECT_EQ(monk.GetEffectiveBlockChance(0, false), 50);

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

} // namespace
} // namespace devilution
