#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "control.h"
#include "controls/plrctrls.h"
#include "cursor.h"
#include "diablo.h"
#include "engine/random.hpp"
#include "init.h"
#include "levels/crypt.h"
#include "levels/drlg_l1.h"
#include "levels/drlg_l4.h"
#include "levels/gendung.h"
#include "levels/town.h"
#include "levels/town_shortcuts.hpp"
#include "levels/trigs.h"
#include "lighting.h"
#include "missiles.h"
#include "monster.h"
#include "mpq/mpq_reader.hpp"
#include "mpq/mpq_writer.hpp"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "player.h"
#include "quests.h"
#include "utils/paths.h"

namespace devilution {

extern Point L4AltStairsPos;

namespace {

constexpr uint16_t kWalkablePiece = 1;
constexpr uint16_t kSolidPiece = 2;

void WriteDummyFile(MpqWriter &writer, const char *filename, const uint8_t *data, size_t size)
{
	const auto *bytes = reinterpret_cast<const byte *>(data);
	ASSERT_TRUE(writer.WriteFile(filename, bytes, size)) << "Failed writing MPQ entry: " << filename;
}

void WriteMinimalDun(MpqWriter &writer, const char *filename)
{
	// 1x1 .dun: width=1, height=1, tile=0 (empty)
	const uint8_t dunBytes[6] = { 1, 0, 1, 0, 0, 0 };
	WriteDummyFile(writer, filename, dunBytes, sizeof(dunBytes));
}

std::string CreateTempMpqPath(const char *tag)
{
	return std::string("/tmp/dx_eternity_crypt3_test_") + tag + ".mpq";
}

class Crypt3StairsAndRoutingTest : public ::testing::Test {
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
		prevTWarpFrom_ = TWarpFrom;
		prevL4AltStairsPos_ = L4AltStairsPos;
		prevControlMode_ = ControlMode;

		HeadlessMode = true;
		if (const char *envAssets = std::getenv("DX_FUZZ_ASSETS_DIR"); envAssets != nullptr && envAssets[0] != '\0') {
			paths::SetAssetsPath(envAssets);
		}
#ifdef DX_FUZZ_ASSETS_DIR
		else {
			paths::SetAssetsPath(DX_FUZZ_ASSETS_DIR);
		}
#endif
		gbIsHellfire = false;
		gbIsMultiplayer = false;
		gbIsClosedRealm = false;
		gbIsSpawn = false;
		gbVanilla = false;
		sgGameInitInfo.nDifficulty = DIFF_NORMAL;
		setlevel = false;
		currlevel = 23;
		leveltype = DTYPE_CRYPT;
		TWarpFrom = 0;
		L4AltStairsPos = { -1, -1 };
		ControlMode = ControlTypes::VirtualGamepad;
		ResetTormentSessionTownWarps();

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		CreatePlayer(*MyPlayer, HeroClass::Warrior);
		MyPlayer->_pLevel = 20;
		MyPlayer->pTownWarps = 0;
		MyPlayer->plrlevel = 23;
		MyPlayer->position.tile = { 40, 40 };
		MyPlayer->position.future = { 40, 40 };
		MyPlayer->position.old = { 40, 40 };

		InitQuests();
		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		Monsters[MyPlayerId].position.tile = { 1, 0 };
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dTransVal, 0, sizeof(dTransVal));
		std::memset(dSpecial, 0, sizeof(dSpecial));
		std::memset(dungeon, 0, sizeof(dungeon));

		// Configure synthetic Crypt mega-tiles matching L5STAIRSUPHF (56->157),
		// L5STAIRSDOWN (46->125), and L5STAIRSTOWN (64->183), with walkable floor
		// and solid dirt/wall border (22 -> kSolidPiece).
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid;
		SOLData[kSolidPiece] = TileProperties::Solid;

		pMegaTiles = std::make_unique<MegaTile[]>(217);
		for (int i = 0; i < 217; ++i) {
			const uint16_t megaId = static_cast<uint16_t>(i + 1);
			const uint16_t sub = (megaId == 22) ? kSolidPiece : kWalkablePiece;
			pMegaTiles[i] = { sub, sub, sub, sub };
		}
		// Place trigger dPiece IDs in micro1 while keeping micro4 (where ViewPosition lands) walkable.
		pMegaTiles[56 - 1] = { 157, kWalkablePiece, kWalkablePiece, kWalkablePiece };
		pMegaTiles[46 - 1] = { 125, kWalkablePiece, kWalkablePiece, kWalkablePiece };
		pMegaTiles[64 - 1] = { 183, kWalkablePiece, kWalkablePiece, kWalkablePiece };
	}

	void TearDown() override
	{
		InitMissiles();
		FreeMonsters();
#ifndef UNPACKED_MPQS
		hellfire_mpq = std::nullopt;
		diabdat_mpq = std::nullopt;
#endif
		for (const std::string &path : tempFiles_) {
			std::remove(path.c_str());
		}
		tempFiles_.clear();

		pMegaTiles = nullptr;
		ResetTormentSessionTownWarps();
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
		TWarpFrom = prevTWarpFrom_;
		L4AltStairsPos = prevL4AltStairsPos_;
		ControlMode = prevControlMode_;
	}

#ifndef UNPACKED_MPQS
	void MountSyntheticHellfireMpq(const char *tag, bool includeAllTownAssets, bool includeTownSectors = false)
	{
		hellfire_mpq = std::nullopt;
		const std::string path = CreateTempMpqPath(tag);
		std::remove(path.c_str());
		tempFiles_.push_back(path);

		const uint8_t payload[8] = { 'D', 'X', 'E', 'T', 1, 2, 3, 4 };
		{
			MpqWriter writer(path);
			WriteDummyFile(writer, "nlevels\\cutl5.cel", payload, sizeof(payload));
			WriteDummyFile(writer, "nlevels\\l5data\\l5.cel", payload, sizeof(payload));
			WriteDummyFile(writer, "nlevels\\towndata\\town.cel", payload, sizeof(payload));
			WriteDummyFile(writer, "nlevels\\towndata\\town.til", payload, sizeof(payload));
			WriteDummyFile(writer, "nlevels\\towndata\\town.min", payload, sizeof(payload));
			if (includeAllTownAssets) {
				WriteDummyFile(writer, "nlevels\\towndata\\town.sol", payload, sizeof(payload));
			}
			if (includeTownSectors) {
				WriteMinimalDun(writer, "levels\\towndata\\sector1s.dun");
				WriteMinimalDun(writer, "levels\\towndata\\sector2s.dun");
				WriteMinimalDun(writer, "levels\\towndata\\sector3s.dun");
				WriteMinimalDun(writer, "levels\\towndata\\sector4s.dun");
				WriteMinimalDun(writer, "levels\\towndata\\automap.dun");
			}
		}

		int32_t error = 0;
		hellfire_mpq = MpqArchive::Open(path.c_str(), error);
		ASSERT_TRUE(hellfire_mpq.has_value()) << "Failed to open synthetic MPQ: " << path << " (err=" << error << ")";
	}
#endif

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
	int prevTWarpFrom_ = 0;
	Point prevL4AltStairsPos_ = { -1, -1 };
	ControlTypes prevControlMode_ = ControlTypes::KeyboardAndMouse;
	std::vector<std::string> tempFiles_;
};

TEST_F(Crypt3StairsAndRoutingTest, LockedBuildPin)
{
	EXPECT_EQ(realm::ProtocolVersion, 2U);
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000912U);
}

TEST_F(Crypt3StairsAndRoutingTest, Crypt4TwoStairSeedSweep128Seeds)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	constexpr uint32_t kNumSeeds = 128;
	const auto sweepStart = std::chrono::steady_clock::now();

	for (uint32_t i = 0; i < kNumSeeds; ++i) {
		// Mix sequential low seeds and golden-ratio hashed seeds across the 32-bit space.
		const uint32_t seed = (i < 32U) ? (i + 1U) : (0x13579BDFU + i * 0x9E3779B9U);

		const auto seedStart = std::chrono::steady_clock::now();
		CreateL5Dungeon(seed, ENTRY_MAIN);
		const Point posMain = ViewPosition;
		uint8_t dungeonMain[DMAXX][DMAXY];
		std::memcpy(dungeonMain, dungeon, sizeof(dungeonMain));

		CreateL5Dungeon(seed, ENTRY_TWARPDN);
		const Point posTwarpDn = ViewPosition;
		ASSERT_EQ(std::memcmp(dungeonMain, dungeon, sizeof(dungeonMain)), 0)
		    << "Determinism violation on ENTRY_TWARPDN for seed=" << seed;

		const auto seedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
		    std::chrono::steady_clock::now() - seedStart)
		                        .count();
		ASSERT_LT(seedMs, 10000) << "GenerateLevel stall suspected for seed=" << seed << " (" << seedMs << " ms)";

		// Verify both staircase triggers exist on Crypt 4 (up to Crypt 3 + down to Hell 15).
		InitCryptTriggers();
		int prevCount = 0;
		int warpUpCount = 0;
		Point prevTrigPos { -1, -1 };
		Point warpUpTrigPos { -1, -1 };

		for (int t = 0; t < numtrigs; ++t) {
			if (trigs[t]._tmsg == WM_DIABPREVLVL) {
				EXPECT_EQ(dPiece[trigs[t].position.x][trigs[t].position.y], 157);
				prevTrigPos = trigs[t].position;
				++prevCount;
			} else if (trigs[t]._tmsg == WM_DIABTWARPUP) {
				EXPECT_EQ(dPiece[trigs[t].position.x][trigs[t].position.y], 125);
				EXPECT_EQ(trigs[t]._tlvl, 15);
				warpUpTrigPos = trigs[t].position;
				++warpUpCount;
			} else {
				FAIL() << "Unexpected trigger message on Crypt 4: " << trigs[t]._tmsg << " for seed=" << seed;
			}
		}

		ASSERT_EQ(prevCount, 1) << "Missing L5STAIRSUPHF (dPiece 157 -> Crypt 3) for seed=" << seed;
		ASSERT_EQ(warpUpCount, 1) << "Missing L5STAIRSDOWN (dPiece 125 -> Hell 15) for seed=" << seed;
		ASSERT_EQ(numtrigs, 2) << "Unexpected trigger count on Crypt 4 for seed=" << seed;

		// Verify ENTRY_MAIN and ENTRY_TWARPDN ViewPositions are distinct, in-bounds, and walkable.
		ASSERT_NE(posMain, posTwarpDn) << "ENTRY_MAIN and ENTRY_TWARPDN collided on Crypt 4 for seed=" << seed;

		const std::array<Point, 2> spawns = { posMain, posTwarpDn };
		for (const Point &sp : spawns) {
			ASSERT_GE(sp.x, 16) << "Spawn x out of playable bounds for seed=" << seed;
			ASSERT_LT(sp.x, 16 + DMAXX * 2) << "Spawn x out of playable bounds for seed=" << seed;
			ASSERT_GE(sp.y, 16) << "Spawn y out of playable bounds for seed=" << seed;
			ASSERT_LT(sp.y, 16 + DMAXY * 2) << "Spawn y out of playable bounds for seed=" << seed;
			const uint16_t piece = dPiece[sp.x][sp.y];
			ASSERT_NE(piece, 0U) << "Spawn landed on empty dPiece for seed=" << seed;
			ASSERT_FALSE(TileHasAny(piece, TileProperties::Solid))
			    << "Spawn landed on solid tile (piece=" << piece << ") for seed=" << seed;
		}

		// Verify tooltips on the first few seeds for both Crypt 4 staircases.
		if (i < 4U) {
			cursPosition = prevTrigPos;
			CheckTrigForce();
			EXPECT_TRUE(trigflag);
			EXPECT_EQ(InfoString.str(), "Up to Crypt level 3");

			cursPosition = warpUpTrigPos;
			CheckTrigForce();
			EXPECT_TRUE(trigflag);
			EXPECT_EQ(InfoString.str(), "Down to hell");
		}
	}

	const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
	    std::chrono::steady_clock::now() - sweepStart)
	                         .count();
	ASSERT_LT(totalMs, 120000) << "128-seed sweep took unexpectedly long: " << totalMs << " ms";
}

TEST_F(Crypt3StairsAndRoutingTest, Crypt3HasOnlyTwoStairsNoThirdStaircase)
{
	currlevel = 23;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	for (uint32_t seed = 1; seed <= 16; ++seed) {
		CreateL5Dungeon(seed, ENTRY_MAIN);
		const Point posMain = ViewPosition;
		CreateL5Dungeon(seed, ENTRY_PREV);
		const Point posPrev = ViewPosition;

		InitCryptTriggers();
		ASSERT_EQ(numtrigs, 2) << "Crypt 3 must have exactly 2 stairs for seed=" << seed;
		int prevCount = 0;
		int nextCount = 0;
		for (int t = 0; t < numtrigs; ++t) {
			const uint16_t piece = dPiece[trigs[t].position.x][trigs[t].position.y];
			EXPECT_NE(piece, 183U) << "Crypt 3 must not contain L5STAIRSTOWN (dPiece 183)";
			if (trigs[t]._tmsg == WM_DIABPREVLVL) {
				EXPECT_EQ(piece, 157U);
				++prevCount;
			} else if (trigs[t]._tmsg == WM_DIABNEXTLVL) {
				EXPECT_EQ(piece, 125U);
				++nextCount;
			}
		}
		EXPECT_EQ(prevCount, 1);
		EXPECT_EQ(nextCount, 1);
		EXPECT_NE(posMain, posPrev);
	}
}

TEST_F(Crypt3StairsAndRoutingTest, Hell15AltStairsAndCrypt1TriggerAndTooltipRouting)
{
	// 1. Crypt 1 (dlvl 21): dPiece 183 -> WM_DIABTWARPUP (_tlvl = 0, "Up to town").
	currlevel = 21;
	leveltype = DTYPE_CRYPT;
	setlevel = false;
	std::memset(dPiece, 0, sizeof(dPiece));
	dPiece[40][40] = 183;
	dPiece[50][50] = 125;

	InitCryptTriggers();
	ASSERT_EQ(numtrigs, 2);

	bool foundTownWarp = false;
	for (int i = 0; i < numtrigs; ++i) {
		if (trigs[i]._tmsg == WM_DIABTWARPUP) {
			EXPECT_EQ(trigs[i]._tlvl, 0);
			EXPECT_EQ(trigs[i].position, Point(40, 40));
			foundTownWarp = true;
		}
	}
	ASSERT_TRUE(foundTownWarp);

	cursPosition = { 40, 40 };
	CheckTrigForce();
	EXPECT_TRUE(trigflag);
	EXPECT_EQ(InfoString.str(), "Up to town");

	// 2. Hell 15 (dlvl 15): real CreateL4Dungeon places L4USTAIRS, L4PENTA2, and L4AltStairsPos.
	gbIsMultiplayer = false;
	sgGameInitInfo.fullQuests = 0;
	Quests[Q_WARLORD]._qactive = QUEST_NOTAVAIL;
	Quests[Q_BETRAYER]._qactive = QUEST_DONE;
	Quests[Q_DIABLO]._qactive = QUEST_ACTIVE;

	pMegaTiles = std::make_unique<MegaTile[]>(137);
	for (int i = 0; i < 137; ++i) {
		const uint16_t megaId = static_cast<uint16_t>(i + 1);
		const uint16_t sub = (megaId == 30) ? kSolidPiece : kWalkablePiece;
		pMegaTiles[i] = { sub, sub, sub, sub };
	}
	// L4USTAIRS places mega-tile 34 at {+1, +2}; L4PENTA2 places mega-tile 111 at {+2, +2}.
	pMegaTiles[34 - 1] = { 82, kWalkablePiece, kWalkablePiece, kWalkablePiece };
	pMegaTiles[111 - 1] = { 369, kWalkablePiece, kWalkablePiece, kWalkablePiece };

	currlevel = 15;
	leveltype = DTYPE_HELL;
	setlevel = false;

	for (uint32_t seed = 1; seed <= 16; ++seed) {
		CreateL4Dungeon(seed, ENTRY_MAIN);
		const Point posMain = ViewPosition;
		const Point altPos = L4AltStairsPos;
		ASSERT_GE(altPos.x, 0) << "Hell 15 missing L4AltStairsPos for seed=" << seed;
		ASSERT_GE(altPos.y, 0) << "Hell 15 missing L4AltStairsPos for seed=" << seed;

		CreateL4Dungeon(seed, ENTRY_PREV);
		const Point posPrev = ViewPosition;

		CreateL4Dungeon(seed, ENTRY_TWARPUP);
		const Point posTwarpUp = ViewPosition;
		EXPECT_EQ(L4AltStairsPos, altPos);
		EXPECT_EQ(posTwarpUp, (altPos.megaToWorld() + Displacement { 6, 6 }));
		EXPECT_NE(posTwarpUp, posMain);
		EXPECT_NE(posTwarpUp, posPrev);

		InitL4Triggers();
		int prevCount = 0;
		int andarielWarpCount = 0;
		int diabloGateCount = 0;
		Point andarielTrigPos { -1, -1 };
		for (int i = 0; i < numtrigs; ++i) {
			if (trigs[i]._tmsg == WM_DIABPREVLVL) {
				++prevCount;
			} else if (trigs[i]._tmsg == WM_DIABTOWNWARP) {
				EXPECT_EQ(trigs[i]._tlvl, 24);
				andarielTrigPos = trigs[i].position;
				++andarielWarpCount;
			} else if (trigs[i]._tmsg == WM_DIABNEXTLVL) {
				++diabloGateCount;
			}
		}
		ASSERT_EQ(prevCount, 1) << "Hell 15 missing normal stairs up for seed=" << seed;
		ASSERT_EQ(andarielWarpCount, 1) << "Hell 15 missing Andariel alt stairs for seed=" << seed;
		ASSERT_EQ(diabloGateCount, 1) << "Hell 15 missing Diablo Hell Gate for seed=" << seed;

		if (seed <= 4) {
			cursPosition = andarielTrigPos;
			CheckTrigForce();
			EXPECT_TRUE(trigflag);
			EXPECT_EQ(InfoString.str(), "Up to Andariel");
		}
	}

	// 3. Hell 14 (dlvl 14): L4AltStairsPos is no longer placed on Hell 14.
	currlevel = 14;
	leveltype = DTYPE_HELL;
	CreateL4Dungeon(42U, ENTRY_MAIN);
	EXPECT_EQ(L4AltStairsPos, Point(-1, -1));
	InitL4Triggers();
	for (int i = 0; i < numtrigs; ++i) {
		EXPECT_NE(trigs[i]._tmsg, WM_DIABTOWNWARP) << "Hell 14 must not have a Crypt warp trigger";
	}
}

#ifndef UNPACKED_MPQS
TEST_F(Crypt3StairsAndRoutingTest, IsWarpOpenCryptSpVsMpAndAssetFallback)
{
	gbIsHellfire = false;
	gbIsSpawn = false;

	// Case A: hellfire.mpq absent -> closed in both SP and MP.
	hellfire_mpq = std::nullopt;
	EXPECT_FALSE(HasHellfireTownAssets());

	gbIsMultiplayer = false;
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	MyPlayer->_pLevel = 30;
	MyPlayer->pTownWarps = 0xFF;
	EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));

	gbIsMultiplayer = true;
	EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));

	// Case B: partial town assets (missing town.sol) -> still closed in both SP and MP.
	MountSyntheticHellfireMpq("partial", /*includeAllTownAssets=*/false);
	EXPECT_TRUE(HasCryptHiveAssets(21));
	EXPECT_FALSE(HasHellfireTownAssets());
	gbIsMultiplayer = false;
	EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));
	gbIsMultiplayer = true;
	EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));

	// Case C: full Hellfire town + Crypt assets mounted.
	MountSyntheticHellfireMpq("full", /*includeAllTownAssets=*/true);
	EXPECT_TRUE(HasHellfireTownAssets());

	// SP Normal: strictly follows Hell shortcut bit (pTownWarps & 4).
	gbIsMultiplayer = false;
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	MyPlayer->_pLevel = 30;
	MyPlayer->pTownWarps = 0;
	EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));
	MyPlayer->pTownWarps = 0x10; // Legacy DTYPE_CRYPT-2 bit must NOT open it.
	EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));
	MyPlayer->pTownWarps = static_cast<uint8_t>(TownShortcutKind::Hell); // bit 4
	EXPECT_TRUE(IsWarpOpen(DTYPE_CRYPT));

	// SP Nightmare & Hell: open by default even at Lv1 with pTownWarps == 0.
	MyPlayer->_pLevel = 1;
	MyPlayer->pTownWarps = 0;
	sgGameInitInfo.nDifficulty = DIFF_NIGHTMARE;
	EXPECT_TRUE(IsWarpOpen(DTYPE_CRYPT));
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	EXPECT_TRUE(IsWarpOpen(DTYPE_CRYPT));

	// SP Torment: Lv >= 17 OR (gTormentSessionTownWarps & 4) != 0.
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	ResetTormentSessionTownWarps();
	MyPlayer->_pLevel = 16;
	MyPlayer->pTownWarps = 0xFF; // Persistent lower-difficulty warps ignored on Torment.
	EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));
	MyPlayer->_pLevel = 17;
	EXPECT_TRUE(IsWarpOpen(DTYPE_CRYPT));
	MyPlayer->_pLevel = 10;
	EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));
	UnlockTormentSessionTownWarpForDungeonType(DTYPE_HELL);
	EXPECT_TRUE(IsWarpOpen(DTYPE_CRYPT));

	// MP: strictly mirrors DTYPE_HELL (closed for Lv 1..16, open for Lv 17+ across all difficulties)
	// so Crypt grave visual, automap, and trigger match Catacombs/Caves/Hell town shortcuts.
	gbIsMultiplayer = true;
	ResetTormentSessionTownWarps();
	MyPlayer->pTownWarps = 0;
	for (const _difficulty diff : { DIFF_NORMAL, DIFF_NIGHTMARE, DIFF_HELL, DIFF_TORMENT }) {
		sgGameInitInfo.nDifficulty = diff;
		MyPlayer->_pLevel = 1;
		EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));
		EXPECT_EQ(IsWarpOpen(DTYPE_CRYPT), IsWarpOpen(DTYPE_HELL));
		MyPlayer->_pLevel = 16;
		EXPECT_FALSE(IsWarpOpen(DTYPE_CRYPT));
		EXPECT_EQ(IsWarpOpen(DTYPE_CRYPT), IsWarpOpen(DTYPE_HELL));
		MyPlayer->_pLevel = 17;
		EXPECT_TRUE(IsWarpOpen(DTYPE_CRYPT));
		EXPECT_EQ(IsWarpOpen(DTYPE_CRYPT), IsWarpOpen(DTYPE_HELL));
	}

	// Hive remains completely disabled (gbIsHellfire == false).
	gbIsMultiplayer = false;
	EXPECT_FALSE(IsWarpOpen(DTYPE_NEST));
	gbIsMultiplayer = true;
	EXPECT_FALSE(IsWarpOpen(DTYPE_NEST));
}

TEST_F(Crypt3StairsAndRoutingTest, SpNormalAndTormentWarpUpFromCryptUnlocksHellBit)
{
	MountSyntheticHellfireMpq("warpup", /*includeAllTownAssets=*/true);
	gbIsHellfire = false;
	gbIsMultiplayer = false;

	// 1. SP Normal: Crypt 1 -> Town (WM_DIABTWARPUP, lvl=0) sets pTownWarps |= 4 and keeps grave open.
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	currlevel = 21;
	leveltype = DTYPE_CRYPT;
	MyPlayer->plrlevel = 21;
	MyPlayer->_pLevel = 15;
	MyPlayer->pTownWarps = 0;
	ASSERT_FALSE(IsWarpOpen(DTYPE_CRYPT));

	StartNewLvl(*MyPlayer, WM_DIABTWARPUP, 0);
	EXPECT_EQ(MyPlayer->pTownWarps, static_cast<uint8_t>(TownShortcutKind::Hell));
	EXPECT_TRUE(IsWarpOpen(DTYPE_CRYPT));

	// 2. SP Torment: Crypt 1 -> Town unlocks Torment session Hell warp bit (4).
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	ResetTormentSessionTownWarps();
	MyPlayer->pTownWarps = 0;
	MyPlayer->_pLevel = 12;
	currlevel = 21;
	leveltype = DTYPE_CRYPT;
	MyPlayer->plrlevel = 21;
	ASSERT_FALSE(IsWarpOpen(DTYPE_CRYPT));

	StartNewLvl(*MyPlayer, WM_DIABTWARPUP, 0);
	EXPECT_NE(GetTormentSessionTownWarps() & static_cast<uint8_t>(TownShortcutKind::Hell), 0U);
	EXPECT_EQ(MyPlayer->pTownWarps, 0U);
	EXPECT_TRUE(IsWarpOpen(DTYPE_CRYPT));

	// 3. Crypt 4 -> Hell 15 (WM_DIABTWARPUP, lvl=15): must NOT mutate pTownWarps or Torment session warps.
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	ResetTormentSessionTownWarps();
	MyPlayer->pTownWarps = 0;
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	MyPlayer->plrlevel = 24;

	StartNewLvl(*MyPlayer, WM_DIABTWARPUP, 15);
	EXPECT_EQ(MyPlayer->pTownWarps, 0U);
	EXPECT_EQ(GetTormentSessionTownWarps(), 0U);
	EXPECT_EQ(MyPlayer->plrlevel, 15);
}

TEST_F(Crypt3StairsAndRoutingTest, TownCreateLandingAndMpCollisionParityAndFallback)
{
	pMegaTiles = std::make_unique<MegaTile[]>(376);
	for (int i = 0; i < 376; ++i) {
		pMegaTiles[i] = { 1, 1, 1, 1 };
	}

	// 1. With Hellfire town assets: MP Lv1 stamps TownCloseGrave() (matching Hell/Caves/Catacombs closed below level gate),
	//    while MP Lv17+ stamps TownOpenGrave(), and Hive stays untouched.
	MountSyntheticHellfireMpq("town_full", /*includeAllTownAssets=*/true, /*includeTownSectors=*/true);
	gbIsHellfire = false;
	gbIsMultiplayer = true;
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	currlevel = 0;
	leveltype = DTYPE_TOWN;
	TWarpFrom = 21;

	MyPlayer->_pLevel = 1;
	CreateTown(ENTRY_TWARPUP);
	EXPECT_EQ(ViewPosition, Point(36, 25));
	EXPECT_EQ(dPiece[36][21], 0x52a);
	EXPECT_EQ(dPiece[36][24], 0x530);
	EXPECT_EQ(dPiece[78][60], 426); // Hive untouched!

	MyPlayer->_pLevel = 17;
	CreateTown(ENTRY_TWARPUP);
	EXPECT_EQ(ViewPosition, Point(36, 25));
	EXPECT_EQ(dPiece[36][21], 0x532);
	EXPECT_EQ(dPiece[36][24], 0x538);
	EXPECT_EQ(dPiece[78][60], 426); // Hive untouched!
	uint16_t dPieceLv17[MAXDUNX][MAXDUNY];
	std::memcpy(dPieceLv17, dPiece, sizeof(dPieceLv17));

	MyPlayer->_pLevel = 30;
	CreateTown(ENTRY_TWARPUP);
	for (int x = 33; x <= 38; ++x) {
		for (int y = 20; y <= 25; ++y) {
			EXPECT_EQ(dPieceLv17[x][y], dPiece[x][y])
			    << "MP town Crypt grave dPiece diverged between Lv17 and Lv30 at (" << x << "," << y << ")";
		}
	}
	EXPECT_EQ(dungeon[14][7], 47);
	EXPECT_EQ(dungeon[14][8], 47);

	// 2. SP Normal with pTownWarps == 0 -> TownCloseGrave() stamped, Hive untouched.
	gbIsMultiplayer = false;
	MyPlayer->pTownWarps = 0;
	CreateTown(ENTRY_TWARPUP);
	EXPECT_EQ(ViewPosition, Point(36, 25));
	EXPECT_EQ(dPiece[36][21], 0x52a);
	EXPECT_EQ(dPiece[36][24], 0x530);
	EXPECT_EQ(dPiece[78][60], 426);

	// 3. Vanilla fallback (no hellfire.mpq, only diabdat.mpq with town sectors):
	// no grave tiles stamped, no Crypt trigger, TownOpenGrave() is a safe no-op.
	hellfire_mpq = std::nullopt;
	const std::string diabPath = CreateTempMpqPath("vanilla_diabdat");
	std::remove(diabPath.c_str());
	tempFiles_.push_back(diabPath);
	{
		MpqWriter writer(diabPath);
		WriteMinimalDun(writer, "levels\\towndata\\sector1s.dun");
		WriteMinimalDun(writer, "levels\\towndata\\sector2s.dun");
		WriteMinimalDun(writer, "levels\\towndata\\sector3s.dun");
		WriteMinimalDun(writer, "levels\\towndata\\sector4s.dun");
		WriteMinimalDun(writer, "levels\\towndata\\automap.dun");
	}
	int32_t err = 0;
	diabdat_mpq = MpqArchive::Open(diabPath.c_str(), err);
	ASSERT_TRUE(diabdat_mpq.has_value());

	gbIsMultiplayer = true;
	CreateTown(ENTRY_TWARPUP);
	EXPECT_EQ(dPiece[36][24], 426); // Vanilla tile untouched
	TownOpenGrave();                // Defense-in-depth no-op without Hellfire assets
	EXPECT_EQ(dPiece[36][24], 426);

	InitTownTriggers();
	for (int i = 0; i < numtrigs; ++i) {
		EXPECT_NE(trigs[i]._tlvl, 21) << "Phantom Crypt trigger created without hellfire.mpq!";
	}
}

TEST_F(Crypt3StairsAndRoutingTest, CheckTriggersMpLevelGateForCrypt1VsCrypt4)
{
	MountSyntheticHellfireMpq("checktrigs", /*includeAllTownAssets=*/true);
	gbIsHellfire = false;
	gbIsMultiplayer = true;
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;

	// Town -> Crypt 1 (_tlvl == 21): blocked for MP Lv16, allowed for MP Lv17.
	currlevel = 0;
	leveltype = DTYPE_TOWN;
	InitTownTriggers();
	MyPlayer->plrlevel = 0;
	MyPlayer->_pmode = PM_STAND;
	MyPlayer->position.tile = { 36, 24 };
	MyPlayer->_pLevel = 16;
	CheckTriggers();
	EXPECT_EQ(MyPlayer->plrlevel, 0);

	MyPlayer->_pmode = PM_STAND;
	MyPlayer->_pLevel = 17;
	CheckTriggers();
	EXPECT_EQ(MyPlayer->plrlevel, 21);

	// Hell 15 -> Crypt 4 (_tlvl == 24): NOT blocked by the town shortcut Lv17+ check.
	currlevel = 15;
	leveltype = DTYPE_HELL;
	numtrigs = 1;
	trigs[0].position = { 38, 44 };
	trigs[0]._tmsg = WM_DIABTOWNWARP;
	trigs[0]._tlvl = 24;
	MyPlayer->plrlevel = 15;
	MyPlayer->_pmode = PM_STAND;
	MyPlayer->position.tile = { 38, 44 };
	MyPlayer->_pLevel = 16;
	CheckTriggers();
	EXPECT_EQ(MyPlayer->plrlevel, 24);

	// Hell 15 -> Crypt 4 (_tlvl == 24): blocked when hellfire.mpq is absent (HasCryptHiveAssets(24) == false).
	hellfire_mpq = std::nullopt;
	MyPlayer->plrlevel = 15;
	MyPlayer->_pmode = PM_STAND;
	MyPlayer->position.tile = { 38, 44 };
	MyPlayer->_pLevel = 30;
	CheckTriggers();
	EXPECT_EQ(MyPlayer->plrlevel, 15);
}
#endif

TEST_F(Crypt3StairsAndRoutingTest, CryptStairSeparation256SeedSweepAllFloorsAndSpCornerStone)
{
	constexpr uint32_t kNumSeeds = 256;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	auto runFloorSweep = [&](uint8_t dlvl, bool isMultiplayer, const char *label) {
		currlevel = dlvl;
		gbIsMultiplayer = isMultiplayer;

		std::vector<int> chebDists;
		std::vector<int> manhDists;
		chebDists.reserve(kNumSeeds);
		manhDists.reserve(kNumSeeds);
		int le10 = 0;
		int le16 = 0;

		for (uint32_t i = 0; i < kNumSeeds; ++i) {
			const uint32_t seed = 0x13579BDFU + (static_cast<uint32_t>(dlvl) * 10007U + i) * 0x9E3779B9U;
			const auto seedStart = std::chrono::steady_clock::now();

			CreateL5Dungeon(seed, ENTRY_MAIN);
			const Point upSpawn = ViewPosition;
			const lvl_entry downEntry = (dlvl == 24) ? ENTRY_TWARPDN : ENTRY_PREV;
			CreateL5Dungeon(seed, downEntry);
			const Point downSpawn = ViewPosition;

			const auto seedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
			    std::chrono::steady_clock::now() - seedStart)
			                        .count();
			ASSERT_LT(seedMs, 10000) << "GenerateLevel stall on " << label << " seed=" << seed;

			InitCryptTriggers();
			ASSERT_EQ(numtrigs, 2) << "Expected 2 triggers on " << label << " seed=" << seed;
			const uint16_t expectedUpPiece = (dlvl == 21) ? 183U : 157U;
			int upCount = 0;
			int downCount = 0;
			Point upTrig { -1, -1 };
			Point downTrig { -1, -1 };
			for (int t = 0; t < numtrigs; ++t) {
				const uint16_t piece = dPiece[trigs[t].position.x][trigs[t].position.y];
				if (piece == expectedUpPiece) {
					upTrig = trigs[t].position;
					++upCount;
				} else if (piece == 125U) {
					downTrig = trigs[t].position;
					++downCount;
				}
			}
			ASSERT_EQ(upCount, 1) << "Missing UP trigger on " << label << " seed=" << seed;
			ASSERT_EQ(downCount, 1) << "Missing DOWN trigger on " << label << " seed=" << seed;
			ASSERT_NE(upTrig, downTrig);
			ASSERT_NE(upSpawn, downSpawn);

			for (const Point &sp : { upSpawn, downSpawn }) {
				ASSERT_GE(sp.x, 16);
				ASSERT_LT(sp.x, 16 + DMAXX * 2);
				ASSERT_GE(sp.y, 16);
				ASSERT_LT(sp.y, 16 + DMAXY * 2);
				const uint16_t piece = dPiece[sp.x][sp.y];
				ASSERT_NE(piece, 0U);
				ASSERT_FALSE(TileHasAny(piece, TileProperties::Solid));
			}

			const int cheb = std::max(std::abs(downSpawn.x - upSpawn.x), std::abs(downSpawn.y - upSpawn.y));
			const int manh = std::abs(downSpawn.x - upSpawn.x) + std::abs(downSpawn.y - upSpawn.y);
			chebDists.push_back(cheb);
			manhDists.push_back(manh);
			if (cheb <= 10)
				++le10;
			if (cheb <= 16)
				++le16;
		}

		std::sort(chebDists.begin(), chebDists.end());
		std::sort(manhDists.begin(), manhDists.end());
		const int chebMin = chebDists.front();
		const int chebP10 = chebDists[(kNumSeeds - 1) / 10];
		const int chebP25 = chebDists[(kNumSeeds - 1) / 4];
		const int chebMed = chebDists[(kNumSeeds - 1) / 2];
		const int manhMed = manhDists[(kNumSeeds - 1) / 2];
		const double pctLe10 = 100.0 * static_cast<double>(le10) / static_cast<double>(kNumSeeds);
		const double pctLe16 = 100.0 * static_cast<double>(le16) / static_cast<double>(kNumSeeds);

		std::printf("[CRYPT_STAIRS_SWEEP] %s: Cheb min=%d p10=%d p25=%d med=%d | Manh med=%d | <=10=%.2f%% <=16=%.2f%%\n",
		    label, chebMin, chebP10, chebP25, chebMed, manhMed, pctLe10, pctLe16);

		EXPECT_LT(pctLe16, 5.0) << label << " had too many close-stair spawns (<=16 tiles)";
		EXPECT_GE(chebMed, 36) << label << " median Chebyshev distance too small";
	};

	runFloorSweep(21, /*isMultiplayer=*/true, "dlvl21_MP");
	runFloorSweep(22, /*isMultiplayer=*/true, "dlvl22_MP");
	runFloorSweep(23, /*isMultiplayer=*/true, "dlvl23_MP");
	runFloorSweep(24, /*isMultiplayer=*/true, "dlvl24_MP");

#ifndef UNPACKED_MPQS
	// Also sweep SP dlvl 21 with CornerStone active (mounts synthetic nlevels\l5data\cornerstone.dun).
	{
		hellfire_mpq = std::nullopt;
		const std::string path = CreateTempMpqPath("cornerstone_sweep");
		std::remove(path.c_str());
		tempFiles_.push_back(path);

		// 8x8 .dun filled with Floor (13) so PlaceDunTiles marks the 8x8 chamber Protected.
		std::vector<uint8_t> dunBytes(4 + 8 * 8 * 2, 0);
		dunBytes[0] = 8;
		dunBytes[2] = 8;
		for (size_t idx = 0; idx < 64; ++idx) {
			dunBytes[4 + idx * 2] = 13;
		}
		{
			MpqWriter writer(path);
			WriteDummyFile(writer, "nlevels\\l5data\\cornerstone.dun", dunBytes.data(), dunBytes.size());
		}
		int32_t err = 0;
		hellfire_mpq = MpqArchive::Open(path.c_str(), err);
		ASSERT_TRUE(hellfire_mpq.has_value());

		runFloorSweep(21, /*isMultiplayer=*/false, "dlvl21_SP_CornerStone");
	}
#endif
}

TEST_F(Crypt3StairsAndRoutingTest, CryptStairsEntryIndependenceLockstep)
{
	gbIsMultiplayer = true;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	for (uint8_t dlvl : { uint8_t { 21 }, uint8_t { 22 }, uint8_t { 23 }, uint8_t { 24 } }) {
		currlevel = dlvl;
		for (uint32_t i = 0; i < 16; ++i) {
			const uint32_t seed = 0x2468ACE1U + (static_cast<uint32_t>(dlvl) * 997U + i) * 0x9E3779B9U;

			CreateL5Dungeon(seed, ENTRY_MAIN);
			uint8_t dungeonMain[DMAXX][DMAXY];
			uint16_t dPieceMain[MAXDUNX][MAXDUNY];
			std::memcpy(dungeonMain, dungeon, sizeof(dungeonMain));
			std::memcpy(dPieceMain, dPiece, sizeof(dPieceMain));
			const int32_t rndAfterMain = GenerateRnd(0x7FFF);

			for (lvl_entry altEntry : { ENTRY_PREV, ENTRY_TWARPDN }) {
				CreateL5Dungeon(seed, altEntry);
				const int32_t rndAfterAlt = GenerateRnd(0x7FFF);
				ASSERT_EQ(std::memcmp(dungeonMain, dungeon, sizeof(dungeonMain)), 0)
				    << "dungeon[][] diverged for dlvl=" << static_cast<int>(dlvl) << " seed=" << seed;
				ASSERT_EQ(std::memcmp(dPieceMain, dPiece, sizeof(dPieceMain)), 0)
				    << "dPiece[][] diverged for dlvl=" << static_cast<int>(dlvl) << " seed=" << seed;
				ASSERT_EQ(rndAfterMain, rndAfterAlt)
				    << "GenerateRnd() state diverged for dlvl=" << static_cast<int>(dlvl) << " seed=" << seed;
			}
		}
	}
}

} // namespace
} // namespace devilution
