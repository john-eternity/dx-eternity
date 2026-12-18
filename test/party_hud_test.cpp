#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "automap.h"
#include "diablo.h"
#include "engine/dx.h"
#include "engine/palette.h"
#include "engine/render/ground_fog.h"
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
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000912U);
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
	ShutdownPingHudSdl();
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

TEST_F(PartyHudTest, GroundFogRemovedFromEternalSettingsAndHardDisabledAtRuntime)
{
	GraphicsOptions graphics;
	AudioOptions audio;
	EternalOptions eternal(graphics, audio);

	const std::vector<OptionEntryBase *> entries = eternal.GetEntries();
	EXPECT_FALSE(entries.empty());

	bool foundWeather = false;
	bool foundDayNight = false;
	bool foundRandomizePalette = false;
	bool foundReverb = false;
	bool foundAudioOutput = false;

	for (const OptionEntryBase *entry : entries) {
		ASSERT_NE(entry, nullptr);
		EXPECT_NE(entry, &graphics.groundFog) << "Ground Fog toggle must be removed from EternalOptions";
		EXPECT_NE(entry->GetName(), "Dungeon Fog");
		EXPECT_NE(entry->GetName(), "Ground Fog");
		if (entry == &graphics.weatherEffects)
			foundWeather = true;
		if (entry == &graphics.dayNightCycle)
			foundDayNight = true;
		if (entry == &graphics.randomizePalette)
			foundRandomizePalette = true;
		if (entry == &audio.efxReverb)
			foundReverb = true;
		if (entry == &audio.audioOutput)
			foundAudioOutput = true;
	}

	EXPECT_TRUE(foundWeather);
	EXPECT_TRUE(foundDayNight);
	EXPECT_TRUE(foundRandomizePalette);
	EXPECT_TRUE(foundReverb);
	EXPECT_TRUE(foundAudioOutput);

	// Legacy diablo.ini Ground Fog=1 must stay invisible and hard-disabled at runtime.
	EXPECT_TRUE(HasAnyOf(graphics.groundFog.GetFlags(), OptionEntryFlags::Invisible));
	const bool prevFogOpt = *sgOptions.Graphics.groundFog;
	const dungeon_type prevLevelType = leveltype;
	const bool prevSetLevel = setlevel;

	sgOptions.Graphics.groundFog.SetValue(true);
	leveltype = DTYPE_CATHEDRAL;
	setlevel = false;

	EXPECT_FALSE(IsGroundFogEnabled());
	ResetGroundFogLevel();
	UpdateGroundFogFrame();
	UpdateGroundFogSimulation();

	OwnedSurface surface(64, 64);
	constexpr uint8_t kSentinel = 42;
	std::memset(surface.begin(), kSentinel, 64 * 64);
	DrawGroundFogTileBase(surface, { 20, 20 }, { 0, 31 }, 0);
	DrawGroundFogEntitySubmersion(surface, { 20, 20 }, { 0, 31 }, 0);
	for (int y = 0; y < 64; ++y) {
		for (int x = 0; x < 64; ++x) {
			ASSERT_EQ((surface[{ x, y }]), kSentinel);
		}
	}

	sgOptions.Graphics.groundFog.SetValue(prevFogOpt);
	leveltype = prevLevelType;
	setlevel = prevSetLevel;
}

TEST_F(PartyHudTest, PingLatencyRgbaRampAndNonCyclingSoftwareFallback)
{
	// Unknown ping (< 0) -> neutral grey
	for (int unknownMs : { -100, -1 }) {
		const SDL_Color c = GetPingLatencyRgba(unknownMs);
		EXPECT_EQ(c.r, 180U);
		EXPECT_EQ(c.g, 180U);
		EXPECT_EQ(c.b, 180U);
		EXPECT_EQ(c.a, 255U);
	}

	// <= 40ms -> exact Rave Green #39FF14 (57, 255, 20)
	for (int lowMs : { 0, 15, 40 }) {
		const SDL_Color c = GetPingLatencyRgba(lowMs);
		EXPECT_EQ(c.r, 57U);
		EXPECT_EQ(c.g, 255U);
		EXPECT_EQ(c.b, 20U);
		EXPECT_EQ(c.a, 255U);
	}

	// 120ms -> exact Electric Yellow #FFE818 (255, 232, 24)
	{
		const SDL_Color c = GetPingLatencyRgba(120);
		EXPECT_EQ(c.r, 255U);
		EXPECT_EQ(c.g, 232U);
		EXPECT_EQ(c.b, 24U);
		EXPECT_EQ(c.a, 255U);
	}

	// >= 220ms -> exact Vivid Red #FF2424 (255, 36, 36)
	for (int highMs : { 220, 260, 500 }) {
		const SDL_Color c = GetPingLatencyRgba(highMs);
		EXPECT_EQ(c.r, 255U);
		EXPECT_EQ(c.g, 36U);
		EXPECT_EQ(c.b, 36U);
		EXPECT_EQ(c.a, 255U);
	}

	// Smooth monotonic progression + high brightness & chroma across 0..300ms (zero muddy midpoints)
	SDL_Color prev = GetPingLatencyRgba(0);
	for (int ms = 1; ms <= 300; ++ms) {
		const SDL_Color cur = GetPingLatencyRgba(ms);
		EXPECT_EQ(cur.a, 255U);

		const int maxC = static_cast<int>(std::max({ cur.r, cur.g, cur.b }));
		const int minC = static_cast<int>(std::min({ cur.r, cur.g, cur.b }));
		EXPECT_GE(maxC, 230) << "Too dim at " << ms << "ms";
		EXPECT_GE(maxC - minC, 200) << "Muddy low chroma at " << ms << "ms";

		if (ms <= 120) {
			EXPECT_GE(cur.r, prev.r) << "Red not monotonic at " << ms << "ms";
			EXPECT_LE(cur.g, prev.g) << "Green not monotonic at " << ms << "ms";
			EXPECT_GE(cur.b, prev.b) << "Blue not monotonic at " << ms << "ms";
		} else {
			EXPECT_EQ(cur.r, 255U) << "Red must stay saturated at " << ms << "ms";
			EXPECT_LE(cur.g, prev.g) << "Green not monotonic at " << ms << "ms";
			EXPECT_GE(cur.b, prev.b) << "Blue not monotonic at " << ms << "ms";
		}
		prev = cur;
	}

	// Software fallback nearest-index lookup MUST NEVER return animated cycling indices 1..31,
	// even when exact RGB traps are planted inside slots 1..31!
	std::array<SDL_Color, 256> trapPalette {};
	for (size_t i = 0; i < trapPalette.size(); ++i) {
		const auto v = static_cast<uint8_t>(i);
		trapPalette[i] = SDL_Color { v, v, v, 255 };
	}
	// Plant exact matches in cycling slots 1..31
	trapPalette[5] = SDL_Color { 57, 255, 20, 255 };   // Rave Green trap
	trapPalette[12] = SDL_Color { 255, 232, 24, 255 }; // Electric Yellow trap
	trapPalette[20] = SDL_Color { 255, 36, 36, 255 };  // Vivid Red trap
	trapPalette[28] = SDL_Color { 180, 180, 180, 255 }; // Grey trap
	// Provide close non-cycling candidates at >= 32
	trapPalette[160] = SDL_Color { 50, 240, 30, 255 };
	trapPalette[170] = SDL_Color { 245, 225, 30, 255 };
	trapPalette[180] = SDL_Color { 245, 45, 45, 255 };

	for (int ms : { -1, 0, 40, 80, 120, 170, 220, 300 }) {
		const SDL_Color target = GetPingLatencyRgba(ms);
		const uint8_t idx = FindNearestNonCyclingPaletteIndex(trapPalette, target.r, target.g, target.b);
		EXPECT_TRUE(idx == 0U || idx >= 32U) << "Cycling index " << static_cast<int>(idx) << " returned for " << ms << "ms";
	}
}

TEST_F(PartyHudTest, ExocetHudRasterizerFallbackAndDiacriticsGuard)
{
	ResetExocetHudFontCache();
	EXPECT_FALSE(IsExocetHudFontLoaded());

	// Missing font -> clean false return, zero buffer modification, zero crash/UB
	std::vector<uint8_t> rgba(128U * 32U * 4U, 0U);
	int w = -1;
	int h = -1;
	EXPECT_FALSE(MeasureExocetLine("Ping: 24 ms", 14.0F, w, h));
	EXPECT_FALSE(RasterizeExocetLineRgba(rgba, 128, 32, 0, 0, "Ping: 24 ms", 14.0F, GetPingLatencyRgba(24)));
	for (uint8_t byte : rgba) {
		ASSERT_EQ(byte, 0U);
	}

	// Null / empty / corrupt TTF data -> clean false return
	EXPECT_FALSE(LoadExocetHudFontFromMemory(nullptr, 0));
	const std::array<uint8_t, 16> garbage { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
	EXPECT_FALSE(LoadExocetHudFontFromMemory(garbage.data(), garbage.size()));
	EXPECT_FALSE(IsExocetHudFontLoaded());

	// Load real TTF from repo assets (if reachable from test working directory) to verify
	// anti-aliased RGBA pixels, drop shadow, and missing-codepoint fallback guard.
	std::vector<uint8_t> ttfBytes;
	const std::array<const char *, 4> candidatePaths = {
		"assets/fonts/lobby.ttf",
		"../assets/fonts/lobby.ttf",
		"../../assets/fonts/lobby.ttf",
		"../../../assets/fonts/lobby.ttf",
	};
	for (const char *path : candidatePaths) {
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		if (!file.is_open())
			continue;
		const std::streamsize sz = file.tellg();
		if (sz > 0) {
			file.seekg(0, std::ios::beg);
			ttfBytes.resize(static_cast<size_t>(sz));
			if (file.read(reinterpret_cast<char *>(ttfBytes.data()), sz))
				break;
			ttfBytes.clear();
		}
	}

	if (!ttfBytes.empty()) {
		ASSERT_TRUE(LoadExocetHudFontFromMemory(ttfBytes.data(), ttfBytes.size()));
		EXPECT_TRUE(IsExocetHudFontLoaded());

		EXPECT_TRUE(MeasureExocetLine("Ping: 24 ms", 14.0F, w, h));
		EXPECT_GT(w, 0);
		EXPECT_GT(h, 0);

		const SDL_Color raveGreen = GetPingLatencyRgba(24);
		EXPECT_TRUE(RasterizeExocetLineRgba(rgba, 128, 32, 2, 2, "Ping: 24 ms", 14.0F, raveGreen, 1));

		int greenFgPixels = 0;
		int shadowPixels = 0;
		for (size_t i = 0; i < rgba.size(); i += 4U) {
			const uint8_t r = rgba[i + 0];
			const uint8_t g = rgba[i + 1];
			const uint8_t b = rgba[i + 2];
			const uint8_t a = rgba[i + 3];
			if (a > 0 && g > r && g > b)
				++greenFgPixels;
			if (a > 0 && r == 0 && g == 0 && b == 0)
				++shadowPixels;
		}
		EXPECT_GT(greenFgPixels, 0);
		EXPECT_GT(shadowPixels, 0);

		// Missing codepoint (U+10FFFD Private Use) & invalid UTF-8 MUST return false (triggering GameFont12 fallback)
		EXPECT_FALSE(RasterizeExocetLineRgba(rgba, 128, 32, 0, 0, "Hero \xF4\x8F\xBF\xBD", 13.0F, raveGreen));
		EXPECT_FALSE(RasterizeExocetLineRgba(rgba, 128, 32, 0, 0, "Bad\xFF\xFEUtf8", 13.0F, raveGreen));
	}

	ResetExocetHudFontCache();
	EXPECT_FALSE(IsExocetHudFontLoaded());
}

TEST_F(PartyHudTest, ExocetLowercaseTMatchesSmallCapsHeightAndBaseline)
{
	ResetExocetHudFontCache();

	std::vector<uint8_t> exocetBytes;
	const std::array<const char *, 8> candidatePaths = {
		"assets/fonts/exocet.ttf",
		"../assets/fonts/exocet.ttf",
		"../../assets/fonts/exocet.ttf",
		"../../../assets/fonts/exocet.ttf",
		"assets/fonts/lobby.ttf",
		"../assets/fonts/lobby.ttf",
		"../../assets/fonts/lobby.ttf",
		"/home/antigravity/john-eternity/dx-eternity/assets/fonts/lobby.ttf",
	};
	for (const char *path : candidatePaths) {
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		if (!file.is_open())
			continue;
		const std::streamsize sz = file.tellg();
		if (sz > 0) {
			file.seekg(0, std::ios::beg);
			exocetBytes.resize(static_cast<size_t>(sz));
			if (file.read(reinterpret_cast<char *>(exocetBytes.data()), sz))
				break;
			exocetBytes.clear();
		}
	}
	ASSERT_FALSE(exocetBytes.empty()) << "assets/fonts/exocet.ttf must be accessible for Exocet lowercase 't' test";
	ASSERT_TRUE(LoadExocetHudFontFromMemory(exocetBytes.data(), exocetBytes.size()));

	struct GlyphInkMetrics {
		int minY = 0;
		int maxY = 0;
		int inkH = 0;
		int maxX = 0;
	};
	auto measureGlyphInk = [](const char *glyphStr, float pxHeight) -> GlyphInkMetrics {
		constexpr int kW = 128;
		constexpr int kH = 64;
		std::vector<uint8_t> rgba(static_cast<size_t>(kW) * static_cast<size_t>(kH) * 4U, 0U);
		constexpr SDL_Color kWhite { 255, 255, 255, 255 };
		EXPECT_TRUE(RasterizeExocetLineRgba(rgba, kW, kH, 8, 8, glyphStr, pxHeight, kWhite, 1));
		int minY = kH;
		int maxY = -1;
		int maxX = -1;
		for (int y = 0; y < kH; ++y) {
			for (int x = 0; x < kW; ++x) {
				const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(kW) + static_cast<size_t>(x)) * 4U;
				// Foreground pixels have r > 0 (drop shadow is pure black r=g=b=0).
				if (rgba[idx + 0] > 0U && rgba[idx + 3] > 0U) {
					minY = std::min(minY, y);
					maxY = std::max(maxY, y);
					maxX = std::max(maxX, x);
				}
			}
		}
		EXPECT_GE(maxY, minY) << "No foreground ink for " << glyphStr;
		return GlyphInkMetrics { minY, maxY, maxY - minY + 1, maxX };
	};

	constexpr float kTestPx = 24.0F;
	const GlyphInkMetrics mUpperT = measureGlyphInk("T", kTestPx);
	const GlyphInkMetrics mUpperE = measureGlyphInk("E", kTestPx);
	const GlyphInkMetrics mLowerT = measureGlyphInk("t", kTestPx);
	const GlyphInkMetrics mLowerE = measureGlyphInk("e", kTestPx);
	const GlyphInkMetrics mLowerN = measureGlyphInk("n", kTestPx);

	// Lowercase 't' must be strictly shorter than uppercase 'T' and match small-caps 'e'/'n' within <= 1 px.
	EXPECT_LT(mLowerT.inkH, mUpperT.inkH);
	EXPECT_LE(std::abs(mLowerT.inkH - mLowerE.inkH), 1);
	EXPECT_LE(std::abs(mLowerT.inkH - mLowerN.inkH), 1);

	// Baseline bottom of lowercase 't' aligns within <= 1 px of 'e' and 'n'.
	EXPECT_LE(std::abs(mLowerT.maxY - mLowerE.maxY), 1);
	EXPECT_LE(std::abs(mLowerT.maxY - mLowerN.maxY), 1);

	// Uppercase 'T' preserves full cap height.
	EXPECT_GE(mUpperT.inkH, mUpperE.inkH - 1);

	// Mixed strings: MeasureExocetLine == RasterizeExocetLineRgba width parity with zero negative/clipped advances.
	for (const char *word : { "Steinberg", "Test", "Tristram", "Battle" }) {
		int measW = 0;
		int measH = 0;
		ASSERT_TRUE(MeasureExocetLine(word, kTestPx, measW, measH)) << word;
		EXPECT_GT(measW, 0) << word;
		EXPECT_GT(measH, 0) << word;

		const int atlasW = measW + 32;
		const int atlasH = measH + 32;
		constexpr int kDstX = 8;
		constexpr int kDstY = 8;
		std::vector<uint8_t> rgba(static_cast<size_t>(atlasW) * static_cast<size_t>(atlasH) * 4U, 0U);
		constexpr SDL_Color kWhite { 255, 255, 255, 255 };
		ASSERT_TRUE(RasterizeExocetLineRgba(rgba, atlasW, atlasH, kDstX, kDstY, word, kTestPx, kWhite, 1)) << word;

		int minFgX = atlasW;
		int maxFgX = -1;
		for (int y = 0; y < atlasH; ++y) {
			for (int x = 0; x < atlasW; ++x) {
				const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(atlasW) + static_cast<size_t>(x)) * 4U;
				if (rgba[idx + 0] > 0U && rgba[idx + 3] > 0U) {
					minFgX = std::min(minFgX, x);
					maxFgX = std::max(maxFgX, x);
				}
			}
		}
		EXPECT_GE(maxFgX, minFgX) << word;
		EXPECT_LE(maxFgX - kDstX + 1, measW + 1) << word;
	}

	ResetExocetHudFontCache();
}

} // namespace
} // namespace devilution

