#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "automap.h"
#include "diablo.h"
#include "engine/dx.h"
#include "engine/palette.h"
#include "engine/surface.hpp"
#include "levels/gendung.h"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "options.h"
#include "player.h"
#include "qol/party_hud.hpp"
#include "spelldat.h"
#include "utils/display.h"

namespace devilution {
namespace {

class PartyHudTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsClosedRealm_ = gbIsClosedRealm;
		prevAutomapActive_ = AutomapActive;
		prevSetLevel_ = setlevel;
		prevIsLoopback_ = IsLoopback;
		prevGameName_ = GameName;
		prevMyPlayer_ = MyPlayer;
		prevMyPlayerId_ = MyPlayerId;
		prevPalette_ = logical_palette;

		HeadlessMode = false;
		gbIsMultiplayer = true;
		gbIsClosedRealm = false;
		AutomapActive = false;
		setlevel = false;
		IsLoopback = false;
		GameName = "EternityCoop";

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = Player {};
			plr.plractive = false;
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		SetupPlayer(0, "SelfHero", HeroClass::Warrior, 100 << 6, 100 << 6, 0, PM_STAND, true);

		// Populate a clean synthetic palette with distinct dark, red, amber, and green entries
		for (size_t i = 0; i < logical_palette.size(); ++i) {
			const auto v = static_cast<uint8_t>(i);
			logical_palette[i] = SDL_Color { v, v, v, 255 };
		}
		logical_palette[10] = SDL_Color { 12, 12, 12, 255 };   // dark border
		logical_palette[20] = SDL_Color { 32, 24, 24, 255 };   // empty track
		logical_palette[50] = SDL_Color { 52, 216, 68, 255 };  // bright green (High HP)
		logical_palette[100] = SDL_Color { 236, 184, 36, 255 }; // amber/yellow (Medium HP)
		logical_palette[150] = SDL_Color { 220, 44, 44, 255 }; // red (Low HP)
	}

	void TearDown() override
	{
		HeadlessMode = prevHeadless_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsClosedRealm = prevIsClosedRealm_;
		AutomapActive = prevAutomapActive_;
		setlevel = prevSetLevel_;
		IsLoopback = prevIsLoopback_;
		GameName = prevGameName_;
		MyPlayer = prevMyPlayer_;
		MyPlayerId = prevMyPlayerId_;
		logical_palette = prevPalette_;
	}

	static void SetupPlayer(
	    size_t slot,
	    const char *name,
	    HeroClass heroClass,
	    int rawHp,
	    int rawMaxHp,
	    uint8_t level,
	    PLR_MODE mode,
	    bool active)
	{
		Player &plr = Players[slot];
		plr = Player {};
		plr.plractive = active;
		std::strncpy(plr._pName, name, sizeof(plr._pName) - 1);
		plr._pName[sizeof(plr._pName) - 1] = '\0';
		plr._pClass = heroClass;
		plr._pHitPoints = rawHp;
		plr._pMaxHP = rawMaxHp;
		plr.plrlevel = level;
		plr._pmode = mode;
	}

	bool prevHeadless_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	bool prevAutomapActive_ = false;
	bool prevSetLevel_ = false;
	bool prevIsLoopback_ = false;
	std::string prevGameName_;
	Player *prevMyPlayer_ = nullptr;
	size_t prevMyPlayerId_ = 0;
	std::array<SDL_Color, 256> prevPalette_ {};
};

TEST_F(PartyHudTest, ExactFloorNamesAndDeadSuffix)
{
	EXPECT_EQ(FormatPartyHudLocation(0, false), "Town");
	EXPECT_EQ(FormatPartyHudLocation(0, true), "Town (Dead)");

	for (uint8_t lvl = 1; lvl <= 4; ++lvl) {
		EXPECT_EQ(FormatPartyHudLocation(lvl, false), "Cathedral " + std::to_string(lvl));
	}
	for (uint8_t lvl = 5; lvl <= 8; ++lvl) {
		EXPECT_EQ(FormatPartyHudLocation(lvl, false), "Catacombs " + std::to_string(lvl));
	}
	for (uint8_t lvl = 9; lvl <= 12; ++lvl) {
		EXPECT_EQ(FormatPartyHudLocation(lvl, false), "Caves " + std::to_string(lvl));
	}
	for (uint8_t lvl = 13; lvl <= 16; ++lvl) {
		EXPECT_EQ(FormatPartyHudLocation(lvl, false), "Hell " + std::to_string(lvl));
	}

	EXPECT_EQ(FormatPartyHudLocation(20, false), "Defiler's Lair");
	EXPECT_EQ(FormatPartyHudLocation(20, true), "Defiler's Lair (Dead)");

	EXPECT_EQ(FormatPartyHudLocation(21, false), "Crypt 1");
	EXPECT_EQ(FormatPartyHudLocation(22, false), "Crypt 2");
	EXPECT_EQ(FormatPartyHudLocation(23, false), "Crypt 3");
	EXPECT_EQ(FormatPartyHudLocation(24, false), "Crypt 4");
	EXPECT_EQ(FormatPartyHudLocation(24, true), "Crypt 4 (Dead)");

	// Safe OOB fallbacks
	EXPECT_EQ(FormatPartyHudLocation(25, false), "Level 25");
	EXPECT_EQ(FormatPartyHudLocation(99, false), "Level 99");
	EXPECT_EQ(FormatPartyHudLocation(255, true), "Level 255 (Dead)");
}

TEST_F(PartyHudTest, HpRatioClampingAndColorTiers)
{
	constexpr int kInnerW = 94;

	// Negative HP -> dead, 0% fill
	const PartyHpBarState neg = ComputePartyHpBarState(-(10 << 6), 100 << 6, PM_STAND, kInnerW);
	EXPECT_TRUE(neg.isDead);
	EXPECT_FLOAT_EQ(neg.ratio, 0.0F);
	EXPECT_EQ(neg.fillPixels, 0);
	EXPECT_EQ(neg.colorTier, PartyHpColorTier::Dead);

	// Zero HP -> dead, 0% fill
	const PartyHpBarState zero = ComputePartyHpBarState(0, 100 << 6, PM_STAND, kInnerW);
	EXPECT_TRUE(zero.isDead);
	EXPECT_FLOAT_EQ(zero.ratio, 0.0F);
	EXPECT_EQ(zero.fillPixels, 0);
	EXPECT_EQ(zero.colorTier, PartyHpColorTier::Dead);

	// MaxHP == 0 -> safe guard, zero div-by-zero, 0% fill
	const PartyHpBarState zeroMax = ComputePartyHpBarState(50 << 6, 0, PM_STAND, kInnerW);
	EXPECT_FALSE(zeroMax.isDead);
	EXPECT_FLOAT_EQ(zeroMax.ratio, 0.0F);
	EXPECT_EQ(zeroMax.fillPixels, 0);
	EXPECT_EQ(zeroMax.colorTier, PartyHpColorTier::Dead);

	// HP > MaxHP -> clamped to 100%, full width, High tier
	const PartyHpBarState overMax = ComputePartyHpBarState(150 << 6, 100 << 6, PM_STAND, kInnerW);
	EXPECT_FALSE(overMax.isDead);
	EXPECT_FLOAT_EQ(overMax.ratio, 1.0F);
	EXPECT_EQ(overMax.fillPixels, kInnerW);
	EXPECT_EQ(overMax.colorTier, PartyHpColorTier::High);

	// Normal 100% -> High (green)
	const PartyHpBarState full = ComputePartyHpBarState(200 << 6, 200 << 6, PM_STAND, kInnerW);
	EXPECT_FALSE(full.isDead);
	EXPECT_FLOAT_EQ(full.ratio, 1.0F);
	EXPECT_EQ(full.fillPixels, kInnerW);
	EXPECT_EQ(full.colorTier, PartyHpColorTier::High);

	// Normal 50% -> Medium (amber/yellow)
	const PartyHpBarState half = ComputePartyHpBarState(50 << 6, 100 << 6, PM_STAND, kInnerW);
	EXPECT_FALSE(half.isDead);
	EXPECT_FLOAT_EQ(half.ratio, 0.5F);
	EXPECT_EQ(half.fillPixels, 47);
	EXPECT_EQ(half.colorTier, PartyHpColorTier::Medium);

	// Normal 25% -> Low (red)
	const PartyHpBarState quarter = ComputePartyHpBarState(25 << 6, 100 << 6, PM_STAND, kInnerW);
	EXPECT_FALSE(quarter.isDead);
	EXPECT_FLOAT_EQ(quarter.ratio, 0.25F);
	EXPECT_EQ(quarter.fillPixels, 24);
	EXPECT_EQ(quarter.colorTier, PartyHpColorTier::Low);

	// PM_DEATH flag marks dead even if raw HP is stale > 0
	const PartyHpBarState modeDead = ComputePartyHpBarState(80 << 6, 100 << 6, PM_DEATH, kInnerW);
	EXPECT_TRUE(modeDead.isDead);
	EXPECT_FLOAT_EQ(modeDead.ratio, 0.0F);
	EXPECT_EQ(modeDead.fillPixels, 0);
	EXPECT_EQ(modeDead.colorTier, PartyHpColorTier::Dead);
}

TEST_F(PartyHudTest, TeammateFilteringAndDeterministicOrdering)
{
	SetupPlayer(1, "RogueOne", HeroClass::Rogue, 80 << 6, 100 << 6, 4, PM_STAND, true);
	SetupPlayer(2, "InactiveSlot", HeroClass::Sorcerer, 100 << 6, 100 << 6, 8, PM_STAND, false);
	SetupPlayer(3, "MonkThree", HeroClass::Monk, 40 << 6, 100 << 6, 20, PM_STAND, true);

	// Single Player -> 0 rows
	gbIsMultiplayer = false;
	EXPECT_TRUE(CollectPartyHudEntries().empty());

	// Multiplayer -> skips MyPlayer (slot 0) and inactive slot 2; deterministic slot order 1, 3
	gbIsMultiplayer = true;
	const std::vector<PartyHudEntry> twoTeammates = CollectPartyHudEntries();
	ASSERT_EQ(twoTeammates.size(), 2U);
	EXPECT_EQ(twoTeammates[0].playerSlot, 1U);
	EXPECT_EQ(twoTeammates[0].name, "RogueOne");
	EXPECT_EQ(twoTeammates[0].location, "Cathedral 4");
	EXPECT_EQ(twoTeammates[1].playerSlot, 3U);
	EXPECT_EQ(twoTeammates[1].name, "MonkThree");
	EXPECT_EQ(twoTeammates[1].location, "Defiler's Lair");

	// Activate slot 2 -> 3 teammates in deterministic order 1, 2, 3
	SetupPlayer(2, "MageTwo", HeroClass::Sorcerer, 0, 100 << 6, 16, PM_DEATH, true);
	const std::vector<PartyHudEntry> threeTeammates = CollectPartyHudEntries();
	ASSERT_EQ(threeTeammates.size(), 3U);
	EXPECT_EQ(threeTeammates[0].playerSlot, 1U);
	EXPECT_EQ(threeTeammates[1].playerSlot, 2U);
	EXPECT_EQ(threeTeammates[1].location, "Hell 16 (Dead)");
	EXPECT_EQ(threeTeammates[2].playerSlot, 3U);
}

TEST_F(PartyHudTest, AllFiveActiveClassesResolveDistinctColors)
{
	const std::array<HeroClass, 5> activeClasses = {
		HeroClass::Warrior,
		HeroClass::Rogue,
		HeroClass::Sorcerer,
		HeroClass::Monk,
		HeroClass::Barbarian, // Slayer / Vanguard
	};

	std::set<uint32_t> resolvedColors;
	for (HeroClass cls : activeClasses) {
		const UiFlags col = GetPartyHudClassColor(cls);
		EXPECT_NE(col, UiFlags::None);
		resolvedColors.insert(static_cast<uint32_t>(col));
	}
	EXPECT_EQ(resolvedColors.size(), 5U);
}

TEST_F(PartyHudTest, AutomapHeaderPlacementAndNearestPaletteLookup)
{
	// Automap OFF -> top-left margin (8)
	EXPECT_EQ(ComputePartyHudStartY(/*automapActive=*/false, true, true, false, false), kPartyHudTopMargin);

	// Automap ON (4 MP lines: Game, Public, Level, Diff/Speed) -> 8 + 4*15 + 10 = 78
	const int yAutomapFull = ComputePartyHudStartY(/*automapActive=*/true, true, true, false, false);
	EXPECT_GE(yAutomapFull, 76);
	EXPECT_LE(yAutomapFull, 82);

	// Automap ON (3 MP lines, no GameName) -> 8 + 3*15 + 10 = 63
	const int yAutomapNoName = ComputePartyHudStartY(/*automapActive=*/true, true, false, false, false);
	EXPECT_LT(yAutomapNoName, yAutomapFull);

	// Automap ON with [DEV BUILD] tag -> never overlaps y=52..67
	const int yDev = ComputePartyHudStartY(/*automapActive=*/true, true, false, true, true);
	EXPECT_GE(yDev, 77);

	// Palette nearest-color lookup finds exact green, amber, red indices even under arbitrary palette layout
	EXPECT_EQ(FindNearestPaletteIndex(logical_palette, 52, 216, 68), 50U);
	EXPECT_EQ(FindNearestPaletteIndex(logical_palette, 236, 184, 36), 100U);
	EXPECT_EQ(FindNearestPaletteIndex(logical_palette, 220, 44, 44), 150U);
}

TEST_F(PartyHudTest, SurfaceRenderSmokeTest640x480And1280x720AndHeadlessNoOp)
{
	// 3 teammates: 1 dead, 1 on dlvl 20 (Defiler's Lair), 1 in Town (dlvl 0)
	SetupPlayer(1, "FallenSlayer", HeroClass::Barbarian, 0, 180 << 6, 16, PM_DEATH, true);
	SetupPlayer(2, "LairMonk", HeroClass::Monk, 140 << 6, 180 << 6, 20, PM_STAND, true);
	SetupPlayer(3, "TownMage", HeroClass::Sorcerer, 40 << 6, 100 << 6, 0, PM_STAND, true);

	auto runSurfaceSmoke = [&](int width, int height, bool automapOn) {
		AutomapActive = automapOn;
		HeadlessMode = false;
		gbIsMultiplayer = true;

		OwnedSurface surface(width, height);
		constexpr uint8_t kSentinel = 7;
		std::memset(surface.begin(), kSentinel, static_cast<size_t>(width) * static_cast<size_t>(height));

		DrawPartyHud(surface);

		int changedPixels = 0;
		for (int y = 0; y < height; ++y) {
			for (int x = 0; x < width; ++x) {
				if (surface[{ x, y }] != kSentinel) {
					++changedPixels;
				}
			}
		}
		// At least the 3 HP bars (96x5 each = 1440 px) must render cleanly within bounds
		EXPECT_GT(changedPixels, 0);
	};

	runSurfaceSmoke(640, 480, false);
	runSurfaceSmoke(640, 480, true);
	runSurfaceSmoke(1280, 720, false);
	runSurfaceSmoke(1280, 720, true);

	// Tiny surface clipping smoke test -> zero OOB writes under ASan
	{
		OwnedSurface tiny(12, 12);
		std::memset(tiny.begin(), 7, 12 * 12);
		AutomapActive = false;
		HeadlessMode = false;
		DrawPartyHud(tiny);
	}

	// HeadlessMode == true -> strict no-op (0 pixels modified)
	{
		OwnedSurface surface(640, 480);
		constexpr uint8_t kSentinel = 7;
		std::memset(surface.begin(), kSentinel, 640 * 480);
		HeadlessMode = true;
		DrawPartyHud(surface);
		for (int y = 0; y < 480; ++y) {
			for (int x = 0; x < 640; ++x) {
				const uint8_t px = surface[{ x, y }];
				ASSERT_EQ(px, kSentinel);
			}
		}
	}

	// Single Player -> strict no-op (0 pixels modified)
	{
		OwnedSurface surface(640, 480);
		constexpr uint8_t kSentinel = 7;
		std::memset(surface.begin(), kSentinel, 640 * 480);
		HeadlessMode = false;
		gbIsMultiplayer = false;
		DrawPartyHud(surface);
		for (int y = 0; y < 480; ++y) {
			for (int x = 0; x < 640; ++x) {
				const uint8_t px = surface[{ x, y }];
				ASSERT_EQ(px, kSentinel);
			}
		}
	}
}

TEST_F(PartyHudTest, ToggleVisibilityAndNoOpWhenHidden)
{
	SetPartyHudVisible(true);
	EXPECT_TRUE(IsPartyHudVisible());

	TogglePartyHudVisible();
	EXPECT_FALSE(IsPartyHudVisible());

	// When toggled off, DrawPartyHud must be a strict no-op (0 pixels modified) even in multiplayer.
	gbIsMultiplayer = true;
	HeadlessMode = false;
	Players[0].plractive = true;
	Players[1].plractive = true;
	std::strcpy(Players[1]._pName, "Ally");
	Players[1]._pHitPoints = 100 << 6;
	Players[1]._pMaxHP = 100 << 6;
	Players[1].plrlevel = 1;

	OwnedSurface surface(640, 480);
	constexpr uint8_t kSentinel = 7;
	std::memset(surface.begin(), kSentinel, 640 * 480);
	DrawPartyHud(surface);
	for (int y = 0; y < 480; ++y) {
		for (int x = 0; x < 640; ++x) {
			ASSERT_EQ((surface[{ x, y }]), kSentinel);
		}
	}

	// SDL2 true-color presentation path must also suppress when hudVisible is false.
	PartyHudSuppressionState sdlState;
	sdlState.hudVisible = true;
	EXPECT_FALSE(ShouldSuppressSdlPartyHud(sdlState));
	sdlState.hudVisible = IsPartyHudVisible();
	EXPECT_TRUE(ShouldSuppressSdlPartyHud(sdlState));

	TogglePartyHudVisible();
	EXPECT_TRUE(IsPartyHudVisible());
	sdlState.hudVisible = IsPartyHudVisible();
	EXPECT_FALSE(ShouldSuppressSdlPartyHud(sdlState));
}

TEST_F(PartyHudTest, ZeroProtocolOrTablePinDrift)
{
	EXPECT_EQ(realm::ProtocolVersion, 2U);
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000911U);
	EXPECT_EQ(MAX_SPELLS, 52);
}

TEST_F(PartyHudTest, AllFiveClassesHaveDistinctTrueColorRgbaAndTrueTealMonk)
{
	const std::array<HeroClass, 5> activeClasses = {
		HeroClass::Warrior,
		HeroClass::Rogue,
		HeroClass::Sorcerer,
		HeroClass::Monk,
		HeroClass::Barbarian, // Slayer / Vanguard
	};

	std::set<uint32_t> packedRgb;
	for (HeroClass cls : activeClasses) {
		const SDL_Color c = GetPartyHudClassRgba(cls);
		EXPECT_EQ(c.a, 255U);
		const double luma601 = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
		const double luma709 = 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
		EXPECT_GE(luma601, 110.0) << "Class " << static_cast<int>(cls) << " too dark over dungeon backgrounds";
		EXPECT_GE(luma709, 110.0) << "Class " << static_cast<int>(cls) << " too dark (Rec.709)";

		const uint32_t key = (static_cast<uint32_t>(c.r) << 16U) | (static_cast<uint32_t>(c.g) << 8U) | static_cast<uint32_t>(c.b);
		packedRgb.insert(key);
	}
	EXPECT_EQ(packedRgb.size(), 5U);

	// Monk MUST be vibrant true teal (strong green + blue chroma, never grey collapse)
	const SDL_Color monk = GetPartyHudClassRgba(HeroClass::Monk);
	EXPECT_GE(monk.g, 170U);
	EXPECT_GE(monk.b, 150U);
	const int monkChroma = static_cast<int>(std::max({ monk.r, monk.g, monk.b }))
	    - static_cast<int>(std::min({ monk.r, monk.g, monk.b }));
	EXPECT_GE(monkChroma, 70);

	// HP fill & location RGBA sanity
	const SDL_Color hpHigh = GetPartyHudHpFillRgba(PartyHpColorTier::High);
	const SDL_Color hpMed = GetPartyHudHpFillRgba(PartyHpColorTier::Medium);
	const SDL_Color hpLow = GetPartyHudHpFillRgba(PartyHpColorTier::Low);
	EXPECT_GT(hpHigh.g, hpHigh.r);
	EXPECT_GT(hpHigh.g, hpHigh.b);
	EXPECT_GT(hpMed.r, hpMed.b);
	EXPECT_GT(hpMed.g, hpMed.b);
	EXPECT_GT(hpLow.r, hpLow.g);
	EXPECT_GT(hpLow.r, hpLow.b);

	const SDL_Color loc = GetPartyHudLocationRgba();
	EXPECT_EQ(loc.a, 255U);
	EXPECT_GT(loc.b, loc.r);
}

TEST_F(PartyHudTest, SdlPartyHudSuppressionGuardrails)
{
	PartyHudSuppressionState base {};
	base.runGame = true;
	base.headlessMode = false;
	base.isMultiplayer = true;
	EXPECT_FALSE(ShouldSuppressSdlPartyHud(base));

	auto expectSuppressed = [&](auto mutator, const char *label) {
		PartyHudSuppressionState s = base;
		mutator(s);
		EXPECT_TRUE(ShouldSuppressSdlPartyHud(s)) << "Expected suppression for: " << label;
	};

	expectSuppressed([](PartyHudSuppressionState &s) { s.runGame = false; }, "!gbRunGame");
	expectSuppressed([](PartyHudSuppressionState &s) { s.headlessMode = true; }, "HeadlessMode");
	expectSuppressed([](PartyHudSuppressionState &s) { s.isMultiplayer = false; }, "!gbIsMultiplayer");
	expectSuppressed([](PartyHudSuppressionState &s) { s.chrflag = true; }, "chrflag");
	expectSuppressed([](PartyHudSuppressionState &s) { s.questLogOpen = true; }, "questlog");
	expectSuppressed([](PartyHudSuppressionState &s) { s.helpFlag = true; }, "helpflag");
	expectSuppressed([](PartyHudSuppressionState &s) { s.storeOpen = true; }, "stextflag != STORE_NONE");
	expectSuppressed([](PartyHudSuppressionState &s) { s.qtextFlag = true; }, "qtextflag");
	expectSuppressed([](PartyHudSuppressionState &s) { s.menuActive = true; }, "gmenu_is_active");
	expectSuppressed([](PartyHudSuppressionState &s) { s.paused = true; }, "PauseMode != 0");
	expectSuppressed([](PartyHudSuppressionState &s) { s.spellSelectOpen = true; }, "spselflag");
	expectSuppressed([](PartyHudSuppressionState &s) { s.stashOpen = true; }, "IsStashOpen");
	expectSuppressed([](PartyHudSuppressionState &s) { s.realmTradeOpen = true; }, "IsRealmTradeOpen");
	expectSuppressed([](PartyHudSuppressionState &s) { s.chatLogOpen = true; }, "ChatLogFlag");
	expectSuppressed([](PartyHudSuppressionState &s) { s.uniqueInfoOpen = true; }, "ShowUniqueItemInfoBox");
	expectSuppressed([](PartyHudSuppressionState &s) { s.playerDead = true; }, "MyPlayerIsDead");
}

TEST_F(PartyHudTest, SingleDrawPathAndSoftwareFallback)
{
	SetupPlayer(1, "TealMonk", HeroClass::Monk, 160 << 6, 200 << 6, 14, PM_STAND, true);

	SDL_Renderer *prevRenderer = renderer;
	const bool prevRunGame = gbRunGame;
	const uint16_t prevScreenW = gnScreenWidth;
	const uint16_t prevScreenH = gnScreenHeight;
	const uint16_t prevViewportH = gnViewportHeight;

	// Software fallback (renderer == nullptr): 8-bit DrawPartyHud renders normally
	renderer = nullptr;
	HeadlessMode = false;
	gbIsMultiplayer = true;
	EXPECT_FALSE(IsSdlTrueColorPartyHudActive());
	{
		OwnedSurface swSurface(640, 480);
		constexpr uint8_t kSentinel = 7;
		std::memset(swSurface.begin(), kSentinel, 640 * 480);
		DrawPartyHud(swSurface);
		int changed = 0;
		for (int y = 0; y < 480; ++y) {
			for (int x = 0; x < 640; ++x) {
				if (swSurface[{ x, y }] != kSentinel)
					++changed;
			}
		}
		EXPECT_GT(changed, 0);
	}

#ifndef USE_SDL1
	// SDL2 true-color presentation path active (renderer != nullptr && !HeadlessMode):
	// 8-bit DrawPartyHud MUST be skipped (zero double-draw), and DrawPartyHudSdl draws RGBA cleanly.
	SDL_Surface *rgbaSurf = SDL_CreateRGBSurfaceWithFormat(0, 640, 480, 32, SDL_PIXELFORMAT_RGBA32);
	ASSERT_NE(rgbaSurf, nullptr);
	SDL_Renderer *swRenderer = SDL_CreateSoftwareRenderer(rgbaSurf);
	ASSERT_NE(swRenderer, nullptr);

	renderer = swRenderer;
	gbRunGame = true;
	gnScreenWidth = 640;
	gnScreenHeight = 480;
	gnViewportHeight = 352;
	SDL_RenderSetLogicalSize(swRenderer, 640, 480);
	SDL_SetRenderDrawColor(swRenderer, 0, 0, 0, 255);
	SDL_RenderClear(swRenderer);

	EXPECT_TRUE(IsSdlTrueColorPartyHudActive());

	// 8-bit path MUST NOT draw anything when SDL2 path is active
	{
		OwnedSurface eightBit(640, 480);
		constexpr uint8_t kSentinel = 7;
		std::memset(eightBit.begin(), kSentinel, 640 * 480);
		DrawPartyHud(eightBit);
		for (int y = 0; y < 480; ++y) {
			for (int x = 0; x < 640; ++x) {
				const uint8_t px = eightBit[{ x, y }];
				ASSERT_EQ(px, kSentinel);
			}
		}
	}

	// SDL2 true-color path renders HP bar pixels onto rgbaSurf
	DrawPartyHudSdl(swRenderer);
	int nonBlackPixels = 0;
	const auto *pixels = static_cast<const uint8_t *>(rgbaSurf->pixels);
	for (int y = 0; y < 480; ++y) {
		const uint8_t *row = pixels + y * rgbaSurf->pitch;
		for (int x = 0; x < 640; ++x) {
			if (row[x * 4 + 0] != 0 || row[x * 4 + 1] != 0 || row[x * 4 + 2] != 0)
				++nonBlackPixels;
		}
	}
	EXPECT_GT(nonBlackPixels, 0);

	// HeadlessMode forces IsSdlTrueColorPartyHudActive() false even if renderer != nullptr
	HeadlessMode = true;
	EXPECT_FALSE(IsSdlTrueColorPartyHudActive());

	ShutdownPartyHudSdl();
	renderer = prevRenderer;
	gbRunGame = prevRunGame;
	gnScreenWidth = prevScreenW;
	gnScreenHeight = prevScreenH;
	gnViewportHeight = prevViewportH;
	SDL_DestroyRenderer(swRenderer);
	SDL_FreeSurface(rgbaSurf);
#else
	renderer = prevRenderer;
	gbRunGame = prevRunGame;
	gnScreenWidth = prevScreenW;
	gnScreenHeight = prevScreenH;
	gnViewportHeight = prevViewportH;
#endif
}

TEST_F(PartyHudTest, EternalOptionsExcludesLegacyGroundFogToggle)
{
	const std::vector<OptionEntryBase *> eternalEntries = sgOptions.Eternal.GetEntries();
	EXPECT_EQ(eternalEntries.size(), 5U);
	for (const OptionEntryBase *entry : eternalEntries) {
		ASSERT_NE(entry, nullptr);
		EXPECT_NE(entry->GetName(), "Dungeon Fog");
		EXPECT_NE(entry->GetName(), "Ground Fog");
	}
	EXPECT_EQ(eternalEntries[0], &sgOptions.Graphics.weatherEffects);
	EXPECT_EQ(eternalEntries[1], &sgOptions.Graphics.dayNightCycle);
	EXPECT_EQ(eternalEntries[2], &sgOptions.Graphics.randomizePalette);
	EXPECT_EQ(eternalEntries[3], &sgOptions.Audio.efxReverb);
	EXPECT_EQ(eternalEntries[4], &sgOptions.Audio.audioOutput);

	for (const OptionEntryBase *entry : sgOptions.Graphics.GetEntries()) {
		ASSERT_NE(entry, nullptr);
		EXPECT_NE(entry->GetName(), "Dungeon Fog");
		EXPECT_NE(entry->GetName(), "Ground Fog");
	}
}

} // namespace
} // namespace devilution

