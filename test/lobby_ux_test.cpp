#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "DiabloUI/eternity_lobby.hpp"
#include "net/realm_client.h"
#include "options.h"
#include "utils/file_util.h"
#include "utils/paths.h"

namespace devilution {
namespace {

std::string ReadWholeFile(const std::filesystem::path &path)
{
	std::ifstream in(path, std::ios::binary);
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

void WriteWholeFile(const std::filesystem::path &path, const std::string &content)
{
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	ASSERT_TRUE(out.is_open()) << "Failed to open for writing: " << path.string();
	out.write(content.data(), static_cast<std::streamsize>(content.size()));
	out.flush();
	ASSERT_TRUE(out.good());
}

class LobbyUxIniTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevConfigPath_ = paths::ConfigPath();
		prevPrefPath_ = paths::PrefPath();
		std::memcpy(prevRealmHost_, sgOptions.Network.szRealmHost, sizeof(prevRealmHost_));
		std::memcpy(prevRealmUser_, sgOptions.Network.szRealmUsername, sizeof(prevRealmUser_));
		prevCreateDiff_ = sgOptions.Network.lastCreateGameDifficulty;

		const auto *testInfo = ::testing::UnitTest::GetInstance()->current_test_info();
		tempDir_ = std::filesystem::temp_directory_path()
		    / (std::string("dx_lobby_ux_test_") + testInfo->name());
		std::error_code ec;
		std::filesystem::remove_all(tempDir_, ec);
		std::filesystem::create_directories(tempDir_, ec);
		ASSERT_FALSE(ec) << "Failed to create temp dir: " << ec.message();

		std::string dirStr = tempDir_.string();
		if (!dirStr.empty() && dirStr.back() != DirectorySeparator)
			dirStr.push_back(DirectorySeparator);
		paths::SetConfigPath(dirStr);
		paths::SetPrefPath(dirStr);
	}

	void TearDown() override
	{
		paths::SetConfigPath(prevConfigPath_);
		paths::SetPrefPath(prevPrefPath_);
		std::memcpy(sgOptions.Network.szRealmHost, prevRealmHost_, sizeof(prevRealmHost_));
		std::memcpy(sgOptions.Network.szRealmUsername, prevRealmUser_, sizeof(prevRealmUser_));
		sgOptions.Network.lastCreateGameDifficulty = prevCreateDiff_;

		std::error_code ec;
		std::filesystem::remove_all(tempDir_, ec);
	}

	std::filesystem::path tempDir_;
	std::string prevConfigPath_;
	std::string prevPrefPath_;
	char prevRealmHost_[129] {};
	char prevRealmUser_[33] {};
	int prevCreateDiff_ = 0;
};

LobbyState MakeTestLobbyState(int numGames = 0)
{
	LobbyState st;
	st.selfPlayer = LobbyPlayer { "MonkHero", 40, "Monk", 24, true, 0, 3 };
	st.presetChannels = {
		{ "General", "General lobby" },
		{ "Trade", "Trade channel" },
		{ "LFG", "Looking for group" },
		{ "Torment", "Torment difficulty" },
	};
	st.openTabs = { "General", "Trade", "LFG" };
	st.activeChannel = "General";
	st.channels["General"].players = {
		st.selfPlayer,
		LobbyPlayer { "Aurelia", 38, "Rogue", 32, false, 0, 0 },
		LobbyPlayer { "Kaelen", 45, "Warrior", 48, false, 1, 3 },
	};
	st.channels["Trade"].players = { st.selfPlayer };
	st.channels["LFG"].players = { st.selfPlayer };
	for (int i = 0; i < numGames; ++i) {
		LobbyGame g;
		g.id = "game-" + std::to_string(i);
		g.name = "Eternal Run " + std::to_string(i + 1);
		g.difficulty = (i % 2 == 0) ? "Normal" : "Hell";
		g.players = 1;
		g.maxPlayers = 4;
		g.ping = 30;
		g.locked = (i == 2);
		g.password = (i == 2) ? "secret" : "";
		st.games.push_back(g);
	}
	if (!st.games.empty())
		st.selectedGameId = st.games.front().id;
	return st;
}

// ============================================================================
// 1. Prod-Only diablo.ini Realm Address Overwrite & Dev Guard
// ============================================================================

TEST_F(LobbyUxIniTest, ProdLoadOptionsMigratesLegacyHostOnceAndPreservesOtherSettings)
{
	const std::filesystem::path iniFile = tempDir_ / "diablo.ini";
	WriteWholeFile(iniFile,
	    "[Audio]\n"
	    "Sound Volume=-400\n"
	    "[Network]\n"
	    "Realm Host=89.144.32.160\n"
	    "Realm Username=EternityMonk\n"
	    "[Eternity]\n"
	    "create_game_difficulty=2\n");

	LoadOptions();

#ifndef DX_DEV_CHEATS
	EXPECT_STREQ(sgOptions.Network.szRealmHost, "realm.dxeternity.net");
	EXPECT_STREQ(sgOptions.Network.szRealmUsername, "EternityMonk");
	EXPECT_EQ(sgOptions.Network.lastCreateGameDifficulty, 2);
	EXPECT_EQ(*sgOptions.Audio.soundVolume, -400);

	const std::string persisted = ReadWholeFile(iniFile);
	EXPECT_NE(persisted.find("Realm Host=realm.dxeternity.net"), std::string::npos) << persisted;
	EXPECT_NE(persisted.find("Realm Host Initialized=1"), std::string::npos) << persisted;
	EXPECT_EQ(persisted.find("Realm Host=89.144.32.160"), std::string::npos) << persisted;
	EXPECT_NE(persisted.find("Realm Username=EternityMonk"), std::string::npos) << persisted;
	EXPECT_NE(persisted.find("Sound Volume=-400"), std::string::npos) << persisted;
	EXPECT_NE(persisted.find("create_game_difficulty=2"), std::string::npos) << persisted;
	EXPECT_EQ(persisted.find("Password"), std::string::npos) << "Plaintext password must never be written to diablo.ini";
#else
	EXPECT_STREQ(sgOptions.Network.szRealmHost, "89.144.32.160");
#endif
}

TEST_F(LobbyUxIniTest, ProdLoadOptionsInitializesFreshIni)
{
	const std::filesystem::path iniFile = tempDir_ / "diablo.ini";
	// (a) Fresh empty diablo.ini writes realm.dxeternity.net + Realm Host Initialized=1
	WriteWholeFile(iniFile, "");

	LoadOptions();

#ifndef DX_DEV_CHEATS
	EXPECT_STREQ(sgOptions.Network.szRealmHost, "realm.dxeternity.net");
	const std::string persistedFresh = ReadWholeFile(iniFile);
	EXPECT_NE(persistedFresh.find("Realm Host=realm.dxeternity.net"), std::string::npos) << persistedFresh;
	EXPECT_NE(persistedFresh.find("Realm Host Initialized=1"), std::string::npos) << persistedFresh;
#else
	EXPECT_STREQ(sgOptions.Network.szRealmHost, "127.0.0.1");
#endif
}

TEST_F(LobbyUxIniTest, ProdLoadOptionsPreservesCustomHostWhenInitializedFlagIsSet)
{
	const std::filesystem::path iniFile = tempDir_ / "diablo.ini";
	// (c) Subsequent launch with custom LAN IP when flag=1 preserves the custom host untouched
	WriteWholeFile(iniFile,
	    "[Network]\n"
	    "Realm Host=192.168.1.50\n"
	    "Realm Host Initialized=1\n"
	    "Realm Username=LanHero\n");

	LoadOptions();

	EXPECT_STREQ(sgOptions.Network.szRealmHost, "192.168.1.50");
	const std::string persistedCustom = ReadWholeFile(iniFile);
	EXPECT_NE(persistedCustom.find("Realm Host=192.168.1.50"), std::string::npos) << persistedCustom;
	EXPECT_EQ(persistedCustom.find("realm.dxeternity.net"), std::string::npos) << persistedCustom;
}

TEST_F(LobbyUxIniTest, ProdLoadOptionsPreservesLoopbackWhenInitializedFlagIsSet)
{
	const std::filesystem::path iniFile = tempDir_ / "diablo.ini";
	// Subsequent launch with 127.0.0.1 when flag=1 also preserves 127.0.0.1 untouched
	WriteWholeFile(iniFile,
	    "[Network]\n"
	    "Realm Host=127.0.0.1\n"
	    "Realm Host Initialized=1\n");

	LoadOptions();

	EXPECT_STREQ(sgOptions.Network.szRealmHost, "127.0.0.1");
}

TEST(LobbyUxRealmHostPolicyTest, ProdVsDevModeGuardBehavior)
{
	NetworkOptions defaults;
#ifndef DX_DEV_CHEATS
	EXPECT_STREQ(kDefaultClosedRealmHost, "realm.dxeternity.net");
	EXPECT_STREQ(defaults.szRealmHost, "realm.dxeternity.net");
#else
	EXPECT_STREQ(kDefaultClosedRealmHost, "127.0.0.1");
	EXPECT_STREQ(defaults.szRealmHost, "127.0.0.1");
#endif

	char out[129] {};

	// Prod mode (!DX_DEV_CHEATS):
	// First startup (missing/empty) initializes to realm.dxeternity.net and requests persist.
	EXPECT_TRUE(ResolveRealmHostOnLoad(nullptr, /*realmHostInitialized=*/false, /*isDevCheatsBuild=*/false, out, sizeof(out)));
	EXPECT_STREQ(out, "realm.dxeternity.net");
	EXPECT_TRUE(ResolveRealmHostOnLoad("", /*realmHostInitialized=*/true, /*isDevCheatsBuild=*/false, out, sizeof(out)));
	EXPECT_STREQ(out, "realm.dxeternity.net");

	// One-time legacy migration (flag absent/0 with 127.0.0.1 or 89.144.32.160) migrates to realm.dxeternity.net.
	EXPECT_TRUE(ResolveRealmHostOnLoad("127.0.0.1", /*realmHostInitialized=*/false, /*isDevCheatsBuild=*/false, out, sizeof(out)));
	EXPECT_STREQ(out, "realm.dxeternity.net");
	EXPECT_TRUE(ResolveRealmHostOnLoad("89.144.32.160", /*realmHostInitialized=*/false, /*isDevCheatsBuild=*/false, out, sizeof(out)));
	EXPECT_STREQ(out, "realm.dxeternity.net");

	// Subsequent startups (flag=1 with non-empty host) preserve custom LAN IP or 127.0.0.1 untouched.
	EXPECT_FALSE(ResolveRealmHostOnLoad("192.168.1.50", /*realmHostInitialized=*/true, /*isDevCheatsBuild=*/false, out, sizeof(out)));
	EXPECT_STREQ(out, "192.168.1.50");
	EXPECT_FALSE(ResolveRealmHostOnLoad("127.0.0.1", /*realmHostInitialized=*/true, /*isDevCheatsBuild=*/false, out, sizeof(out)));
	EXPECT_STREQ(out, "127.0.0.1");
	EXPECT_FALSE(ResolveRealmHostOnLoad("realm.dxeternity.net", /*realmHostInitialized=*/true, /*isDevCheatsBuild=*/false, out, sizeof(out)));
	EXPECT_STREQ(out, "realm.dxeternity.net");

	// Dev mode (DX_DEV_CHEATS): NEVER overwrites with realm.dxeternity.net; preserves 127.0.0.1 & custom local dev overrides.
	EXPECT_FALSE(ResolveRealmHostOnLoad("127.0.0.1", /*realmHostInitialized=*/false, /*isDevCheatsBuild=*/true, out, sizeof(out)));
	EXPECT_STREQ(out, "127.0.0.1");
	EXPECT_FALSE(ResolveRealmHostOnLoad("localhost", /*realmHostInitialized=*/false, /*isDevCheatsBuild=*/true, out, sizeof(out)));
	EXPECT_STREQ(out, "localhost");
	EXPECT_FALSE(ResolveRealmHostOnLoad(nullptr, /*realmHostInitialized=*/false, /*isDevCheatsBuild=*/true, out, sizeof(out)));
	EXPECT_STREQ(out, "127.0.0.1");
	EXPECT_FALSE(ResolveRealmHostOnLoad("", /*realmHostInitialized=*/false, /*isDevCheatsBuild=*/true, out, sizeof(out)));
	EXPECT_STREQ(out, "127.0.0.1");
}

// ============================================================================
// 2. Monk Lobby Mini-Portrait Resolver & Missing-Asset Fallback
// ============================================================================

TEST(LobbyUxMonkPortraitTest, MonkSelectsMonkPngNeverSorcerer)
{
	const auto monkCands = GetLobbyHeroPortraitPngCandidates("Monk");
	ASSERT_FALSE(monkCands.empty());
	EXPECT_EQ(monkCands.front().mpqPath, "ui_art\\monk.png");
	EXPECT_EQ(monkCands.front().slashPath, "ui_art/monk.png");

	for (const auto &c : monkCands) {
		EXPECT_EQ(c.mpqPath.find("hero2"), std::string::npos) << "Monk must never map to Sorcerer hero2";
		EXPECT_EQ(c.slashPath.find("hero2"), std::string::npos);
	}

	// Case-insensitive lookup ("monk") matches identically
	const auto lowerCands = GetLobbyHeroPortraitPngCandidates("monk");
	ASSERT_FALSE(lowerCands.empty());
	EXPECT_EQ(lowerCands.front().mpqPath, "ui_art\\monk.png");

	// When dx-eternity.mpq has ui_art\monk.png alongside classic heros.pcx, Monk MUST resolve ui_art\monk.png
	const std::set<std::string> mpqFiles = { "ui_art\\monk.png", "ui_art\\slayer.png", "ui_art\\heros" };
	auto exists = [&](std::string_view p) { return mpqFiles.count(std::string(p)) > 0; };
	EXPECT_EQ(ResolveLobbyHeroPortraitAssetPath("Monk", exists), "ui_art\\monk.png");
	EXPECT_EQ(ResolveLobbyHeroPortraitAssetPath("Slayer", exists), "ui_art\\slayer.png");
	EXPECT_EQ(ResolveLobbyHeroPortraitAssetPath("Mage", exists), "ui_art\\heros");
}

TEST(LobbyUxMonkPortraitTest, MissingAssetFallbackIsCrashProof)
{
	// Only classic heros sheet present (no custom monk.png) -> safe fallback to ui_art\heros
	auto onlyHeros = [](std::string_view p) { return p == "ui_art\\heros"; };
	EXPECT_EQ(ResolveLobbyHeroPortraitAssetPath("Monk", onlyHeros), "ui_art\\heros");

	// Only forward-slash loose file present -> resolves ui_art/monk.png
	auto onlySlashMonk = [](std::string_view p) { return p == "ui_art/monk.png"; };
	EXPECT_EQ(ResolveLobbyHeroPortraitAssetPath("Monk", onlySlashMonk), "ui_art/monk.png");

	// Completely empty virtual FS and null predicate -> empty string, zero crash
	auto noneExist = [](std::string_view) { return false; };
	EXPECT_EQ(ResolveLobbyHeroPortraitAssetPath("Monk", noneExist), "");
	EXPECT_EQ(ResolveLobbyHeroPortraitAssetPath("Monk", {}), "");
}

// ============================================================================
// 3. Gamepad Navigation State Machine, Stick Repeater & List Scroll Clamping
// ============================================================================

TEST(LobbyUxGamepadTest, StickRepeaterDeadzoneInitialDelayRepeatAndDisconnectReset)
{
	LobbyGamepadStickRepeater rep;

	// Below deadzone / nav threshold -> no action
	EXPECT_EQ(rep.UpdateAxis(0.10f, 0.20f, 0.07f, 1000u), LobbyGamepadAction::None);
	EXPECT_EQ(rep.heldDir, LobbyGamepadAction::None);
	EXPECT_EQ(rep.PollRepeat(1500u), LobbyGamepadAction::None);

	// Deflect down past threshold -> immediate edge
	EXPECT_EQ(rep.UpdateAxis(0.05f, 0.85f, 0.07f, 2000u), LobbyGamepadAction::NavDown);
	EXPECT_EQ(rep.heldDir, LobbyGamepadAction::NavDown);

	// Held in same direction does not double-fire on axis jitter before initial delay
	EXPECT_EQ(rep.UpdateAxis(0.10f, 0.90f, 0.07f, 2100u), LobbyGamepadAction::None);
	EXPECT_EQ(rep.PollRepeat(2359u), LobbyGamepadAction::None);

	// Initial repeat fires at 360ms
	EXPECT_EQ(rep.PollRepeat(2360u), LobbyGamepadAction::NavDown);
	// Subsequent repeat fires at +110ms
	EXPECT_EQ(rep.PollRepeat(2469u), LobbyGamepadAction::None);
	EXPECT_EQ(rep.PollRepeat(2470u), LobbyGamepadAction::NavDown);

	// Controller disconnect resets held direction so repeat stops cleanly
	rep.Reset();
	EXPECT_EQ(rep.heldDir, LobbyGamepadAction::None);
	EXPECT_EQ(rep.PollRepeat(3000u), LobbyGamepadAction::None);
}

TEST(LobbyUxGamepadTest, ListAutoScrollClamping)
{
	// 20 rows * 44px = 880px content in 200px viewport -> maxScroll = 680px
	EXPECT_EQ(EnsureLobbyListRowVisible(0, 44, 200, 880, 0), 0);
	EXPECT_EQ(EnsureLobbyListRowVisible(3, 44, 200, 880, 0), 0);       // Row 3 bottom = 176 <= 200
	EXPECT_EQ(EnsureLobbyListRowVisible(4, 44, 200, 880, 0), 20);      // Row 4 bottom = 220 -> scroll = 20
	EXPECT_EQ(EnsureLobbyListRowVisible(19, 44, 200, 880, 20), 680);   // Clamped to maxScroll = 680
	EXPECT_EQ(EnsureLobbyListRowVisible(2, 44, 200, 880, 680), 88);    // Scroll up so row 2 top = 88 visible
	EXPECT_EQ(EnsureLobbyListRowVisible(0, 44, 200, 880, 88), 0);      // Back to top
	EXPECT_EQ(EnsureLobbyListRowVisible(5, 44, 300, 120, 999), 0);     // Content fits viewport -> always 0
	EXPECT_EQ(EnsureLobbyListRowVisible(-1, 44, 200, 880, 5000), 680); // Negative idx still clamps scroll
}

TEST(LobbyUxGamepadTest, MainLobbyWrappingTabCyclingAndBackExit)
{
	LobbyState state = MakeTestLobbyState(3);
	LobbyCallbacks callbacks;
	bool quitCalled = false;
	callbacks.OnQuitLobby = [&]() { quitCalled = true; };

	// Start navigating on Main Lobby
	state.kbFocus = LobbyKbFocus::RailQuit;
	auto r1 = HandleLobbyGamepadAction(LobbyGamepadAction::NavDown, state, callbacks);
	EXPECT_TRUE(r1.handled);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::ChatInput); // Wrapped from last to first
	EXPECT_EQ(state.focus, LobbyFocusField::None);     // Nav mode does NOT trap focus in ChatInput
	EXPECT_FALSE(state.gamepadTextEdit);

	// Reverse wrap from first back to last
	auto r2 = HandleLobbyGamepadAction(LobbyGamepadAction::NavUp, state, callbacks);
	EXPECT_TRUE(r2.handled);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::RailQuit);

	// LB / RB cycle open channel tabs cleanly
	EXPECT_EQ(state.activeChannel, "General");
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderRB, state, callbacks);
	EXPECT_EQ(state.activeChannel, "Trade");
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderRB, state, callbacks);
	EXPECT_EQ(state.activeChannel, "LFG");
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderRB, state, callbacks);
	EXPECT_EQ(state.activeChannel, "General");
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderLB, state, callbacks);
	EXPECT_EQ(state.activeChannel, "LFG");

	// B on Main Lobby with no drawer and no text-edit backs out cleanly
	auto rBack = HandleLobbyGamepadAction(LobbyGamepadAction::CancelB, state, callbacks);
	EXPECT_TRUE(rBack.handled);
	EXPECT_TRUE(state.shouldExit);
	EXPECT_EQ(state.exitReason, LobbyExitReason::CharacterSelect);
	EXPECT_TRUE(quitCalled);
}

TEST(LobbyUxGamepadTest, JoinDrawerGameListScrollLockedPasswordAndModalFocusRestore)
{
	LobbyState state = MakeTestLobbyState(15);
	LobbyCallbacks callbacks;
	int refreshCount = 0;
	std::string joinedGameId;
	std::string joinedPassword;
	callbacks.OnRefreshGames = [&](std::vector<LobbyGame> &outGames, const std::string &) {
		++refreshCount;
		outGames = state.games;
	};
	callbacks.OnJoinGame = [&](const LobbyGame &g, const std::string &pass, std::string &) {
		joinedGameId = g.id;
		joinedPassword = pass;
		return true;
	};

	LobbyListViewportMetrics metrics;
	metrics.joinRowHeight = 44;
	metrics.joinViewHeight = 180;
	metrics.joinContentHeight = 15 * 44;

	// Focus RailJoin on Main Lobby and open Join drawer with A
	state.kbFocus = LobbyKbFocus::RailJoin;
	auto openRes = HandleLobbyGamepadAction(LobbyGamepadAction::ConfirmA, state, callbacks, metrics);
	EXPECT_TRUE(openRes.handled);
	EXPECT_EQ(state.activeDrawer, LobbyDrawerType::Join);
	EXPECT_EQ(state.preDrawerKbFocus, LobbyKbFocus::RailJoin);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::JoinGameList);
	EXPECT_FALSE(state.gamepadTextEdit);
	EXPECT_EQ(refreshCount, 1);

	// X refreshes game list directly
	HandleLobbyGamepadAction(LobbyGamepadAction::ActionX, state, callbacks, metrics);
	EXPECT_EQ(refreshCount, 2);

	// Navigate down 8 rows -> selection advances and list auto-scrolls smoothly
	for (int i = 0; i < 8; ++i) {
		HandleLobbyGamepadAction(LobbyGamepadAction::NavDown, state, callbacks, metrics);
	}
	EXPECT_EQ(state.selectedGameId, "game-8");
	EXPECT_GT(state.joinTableScrollOffset, 0);
	EXPECT_LE(state.joinTableScrollOffset, metrics.joinContentHeight - metrics.joinViewHeight);

	// RB page-jumps down and clamps to last row
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderRB, state, callbacks, metrics);
	EXPECT_EQ(state.selectedGameId, "game-13");
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderRB, state, callbacks, metrics);
	EXPECT_EQ(state.selectedGameId, "game-14");
	EXPECT_EQ(state.joinTableScrollOffset, metrics.joinContentHeight - metrics.joinViewHeight);

	// Navigate to locked game-2 and press A -> jumps to JoinPassInput in text-edit mode (OSK start)
	state.selectedGameId = "game-2";
	state.kbFocus = LobbyKbFocus::JoinGameList;
	auto lockedRes = HandleLobbyGamepadAction(LobbyGamepadAction::ConfirmA, state, callbacks, metrics);
	EXPECT_TRUE(lockedRes.handled);
	EXPECT_TRUE(lockedRes.startTextInput);
	EXPECT_TRUE(state.gamepadTextEdit);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::JoinPassInput);
	EXPECT_EQ(state.focus, LobbyFocusField::JoinPassInput);

	// First B exits text-edit cleanly WITHOUT closing Join drawer or trapping focus
	auto exitEditRes = HandleLobbyGamepadAction(LobbyGamepadAction::CancelB, state, callbacks, metrics);
	EXPECT_TRUE(exitEditRes.handled);
	EXPECT_TRUE(exitEditRes.stopTextInput);
	EXPECT_FALSE(state.gamepadTextEdit);
	EXPECT_EQ(state.focus, LobbyFocusField::None);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::JoinPassInput);
	EXPECT_EQ(state.activeDrawer, LobbyDrawerType::Join);

	// Second B closes Join drawer AND restores pre-modal focus to RailJoin
	auto closeRes = HandleLobbyGamepadAction(LobbyGamepadAction::CancelB, state, callbacks, metrics);
	EXPECT_TRUE(closeRes.handled);
	EXPECT_EQ(state.activeDrawer, LobbyDrawerType::None);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::RailJoin);
	EXPECT_EQ(state.focus, LobbyFocusField::None);

	// Re-open Join, enter password for locked game-2, and confirm with Start
	HandleLobbyGamepadAction(LobbyGamepadAction::ConfirmA, state, callbacks, metrics);
	state.selectedGameId = "game-2";
	state.joinPassText = "secret";
	HandleLobbyGamepadAction(LobbyGamepadAction::StartConfirm, state, callbacks, metrics);
	EXPECT_EQ(joinedGameId, "game-2");
	EXPECT_EQ(joinedPassword, "secret");
	EXPECT_TRUE(state.shouldExit);
	EXPECT_EQ(state.exitReason, LobbyExitReason::EnteredGame);
}

TEST(LobbyUxGamepadTest, CreateDrawerTextEditEnterExitAndDifficultyCyclingWithoutFocusTrap)
{
	LobbyState state = MakeTestLobbyState(2);
	LobbyCallbacks callbacks;

	// Focus RailSettings, press Y to open Create Game drawer -> captures RailSettings
	state.kbFocus = LobbyKbFocus::RailSettings;
	HandleLobbyGamepadAction(LobbyGamepadAction::ActionY, state, callbacks);
	EXPECT_EQ(state.activeDrawer, LobbyDrawerType::Create);
	EXPECT_EQ(state.preDrawerKbFocus, LobbyKbFocus::RailSettings);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::CgSubmitBtn);
	EXPECT_FALSE(state.gamepadTextEdit);

	// D-Pad Up from CgSubmitBtn navigates cleanly without focus trap; wrap via Down twice to CgNameInput
	HandleLobbyGamepadAction(LobbyGamepadAction::NavUp, state, callbacks);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::CgCancelBtn);
	HandleLobbyGamepadAction(LobbyGamepadAction::NavDown, state, callbacks);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::CgSubmitBtn);
	HandleLobbyGamepadAction(LobbyGamepadAction::NavDown, state, callbacks);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::DrawerCloseBtn);
	HandleLobbyGamepadAction(LobbyGamepadAction::NavDown, state, callbacks);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::CgNameInput);

	// A on CgNameInput enters text-edit and requests SDL_StartTextInput
	auto enterRes = HandleLobbyGamepadAction(LobbyGamepadAction::ConfirmA, state, callbacks);
	EXPECT_TRUE(enterRes.startTextInput);
	EXPECT_TRUE(state.gamepadTextEdit);
	EXPECT_EQ(state.focus, LobbyFocusField::CreateNameInput);

	// Pressing D-Pad Down while editing exits text-edit (no focus trap!) and advances to CgRandomBtn
	auto escapeDownRes = HandleLobbyGamepadAction(LobbyGamepadAction::NavDown, state, callbacks);
	EXPECT_TRUE(escapeDownRes.stopTextInput);
	EXPECT_FALSE(state.gamepadTextEdit);
	EXPECT_EQ(state.focus, LobbyFocusField::None);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::CgRandomBtn);

	// RB cycles Create Game difficulty Normal -> Nightmare -> Hell -> Torment -> Normal
	EXPECT_EQ(state.createDifficulty, "Normal");
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderRB, state, callbacks);
	EXPECT_EQ(state.createDifficulty, "Nightmare");
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderRB, state, callbacks);
	EXPECT_EQ(state.createDifficulty, "Hell");
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderRB, state, callbacks);
	EXPECT_EQ(state.createDifficulty, "Torment");
	HandleLobbyGamepadAction(LobbyGamepadAction::ShoulderRB, state, callbacks);
	EXPECT_EQ(state.createDifficulty, "Normal");

	// B closes Create drawer and restores pre-modal focus to RailSettings
	HandleLobbyGamepadAction(LobbyGamepadAction::CancelB, state, callbacks);
	EXPECT_EQ(state.activeDrawer, LobbyDrawerType::None);
	EXPECT_EQ(state.kbFocus, LobbyKbFocus::RailSettings);
}

TEST(LobbyUxTest, ClosedRealmSlashCommandAllowlistsAcceptVerAndIgnoreCommands)
{
	const char *kAccepted[] = {
		"/ver",
		"/VER",
		"/version",
		"/VERSION",
		"/ignore SomePlayer",
		"/IGNORE SomePlayer",
		"/unignore SomePlayer",
		"/ignorelist",
		"/ignores",
		"/who",
		"/w Alice hi",
	};
	for (const char *cmd : kAccepted) {
		EXPECT_TRUE(IsRecognizedClosedRealmLobbySlashCommand(cmd)) << "Lobby rejected: " << cmd;
		EXPECT_TRUE(RealmClient::IsForwardableInGameRealmSlashCommand(cmd)) << "In-game rejected: " << cmd;
	}

	EXPECT_FALSE(IsRecognizedClosedRealmLobbySlashCommand("/foobar"));
	EXPECT_FALSE(IsRecognizedClosedRealmLobbySlashCommand("/foobar arg"));
	EXPECT_FALSE(RealmClient::IsForwardableInGameRealmSlashCommand("/foobar"));
	EXPECT_FALSE(RealmClient::IsForwardableInGameRealmSlashCommand("/foobar arg"));
}

} // namespace
} // namespace devilution
