#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "control.h"
#include "controls/plrctrls.h"
#include "cursor.h"
#include "dead.h"
#include "diablo.h"
#include "engine/palette.h"
#include "engine/random.hpp"
#include "engine/trn.hpp"
#include "init.h"
#include "itemdat.h"
#include "items.h"
#include "items/validation.h"
#include "levels/drlg_l3.h"
#include "levels/gendung.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "misdat.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "mpq/mpq_reader.hpp"
#include "mpq/mpq_writer.hpp"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "objects.h"
#include "options.h"
#include "pack.h"
#include "player.h"
#include "quests.h"
#include "spelldat.h"
#include "utils/paths.h"

namespace devilution {

extern Point L3AltStairsPos;

namespace {

constexpr uint16_t kWalkablePiece = 1;
constexpr uint16_t kSolidPiece = 2;

constexpr std::array<_unique_items, 16> kExpectedCuratedUniquePool = {
	// Weapons
	UITEM_GRANDFATHER,
	UITEM_DOOMBRINGER,
	UITEM_MESSERREAVER,
	UITEM_GRIZZLY,
	UITEM_DREAMFLANGE,
	UITEM_WINDFORCE,
	UITEM_EAGLEHORN,
	// Staves
	UITEM_NAJPUZZLE,
	UITEM_MINDCRY,
	// Armor / Shield
	UITEM_ARMOFVAL,
	UITEM_DEMONSPIKE,
	UITEM_NAJPLATE,
	UITEM_STORMSHLD,
	// Helms
	UITEM_ROYCIRCLET,
	UITEM_THINKINGCAP,
	UITEM_STEELVEIL,
};

bool IsInExpectedCuratedPool(int uid)
{
	return std::any_of(kExpectedCuratedUniquePool.begin(), kExpectedCuratedUniquePool.end(), [uid](_unique_items u) {
		return static_cast<int>(u) == uid;
	});
}

void ClearItemsOnly()
{
	ActiveItemCount = 0;
	std::memset(dItem, 0, sizeof(dItem));
	for (int i = 0; i < MAXITEMS; ++i) {
		ActiveItems[i] = static_cast<uint8_t>(i);
		Items[i].clear();
	}
}

void ExpectItemParity(const Item &lhs, const Item &rhs, const char *context, bool isPackedRoundTrip)
{
	EXPECT_FALSE(rhs.isEmpty()) << context;
	EXPECT_EQ(rhs.IDidx, lhs.IDidx) << context;
	EXPECT_EQ(rhs._iMagical, lhs._iMagical) << context;
	EXPECT_EQ(rhs._iCreateInfo, lhs._iCreateInfo) << context;
	EXPECT_EQ(rhs._iSeed, lhs._iSeed) << context;
	EXPECT_EQ(rhs.dwBuff, lhs.dwBuff) << context;
	EXPECT_EQ(rhs.dwBuff & CF_HELLFIRE, 0U) << context;
	EXPECT_STREQ(rhs._iIName, lhs._iIName) << context;
	if (lhs._iMagical == ITEM_QUALITY_UNIQUE) {
		EXPECT_EQ(rhs._iUid, lhs._iUid) << context;
	}
	EXPECT_EQ(rhs._iAC, lhs._iAC) << context;
	EXPECT_EQ(rhs._iMinDam, lhs._iMinDam) << context;
	EXPECT_EQ(rhs._iMaxDam, lhs._iMaxDam) << context;
	const int expectedMaxDur = (isPackedRoundTrip && lhs._iMaxDur > 255) ? 254 : lhs._iMaxDur;
	const int expectedDur = (isPackedRoundTrip && lhs._iMaxDur > 255) ? std::min(lhs._iDurability, 254) : lhs._iDurability;
	EXPECT_EQ(rhs._iDurability, expectedDur) << context;
	EXPECT_EQ(rhs._iMaxDur, expectedMaxDur) << context;
	EXPECT_EQ(rhs._iSpell, lhs._iSpell) << context;
	EXPECT_EQ(rhs._iCharges, lhs._iCharges) << context;
	EXPECT_EQ(rhs._iMaxCharges, lhs._iMaxCharges) << context;
	EXPECT_EQ(rhs._iPLDam, lhs._iPLDam) << context;
	EXPECT_EQ(rhs._iPLToHit, lhs._iPLToHit) << context;
	EXPECT_EQ(rhs._iPLAC, lhs._iPLAC) << context;
	EXPECT_EQ(rhs._iPLStr, lhs._iPLStr) << context;
	EXPECT_EQ(rhs._iPLMag, lhs._iPLMag) << context;
	EXPECT_EQ(rhs._iPLDex, lhs._iPLDex) << context;
	EXPECT_EQ(rhs._iPLVit, lhs._iPLVit) << context;
	EXPECT_EQ(rhs._iPLHP, lhs._iPLHP) << context;
	EXPECT_EQ(rhs._iPLMana, lhs._iPLMana) << context;
	EXPECT_EQ(rhs._iPrePower, lhs._iPrePower) << context;
	EXPECT_EQ(rhs._iSufPower, lhs._iSufPower) << context;
}

#ifndef UNPACKED_MPQS
void WriteDummyFile(MpqWriter &writer, const char *filename, const uint8_t *data, size_t size)
{
	const auto *bytes = reinterpret_cast<const byte *>(data);
	ASSERT_TRUE(writer.WriteFile(filename, bytes, size)) << "Failed writing MPQ entry: " << filename;
}

std::string CreateTempMpqPath(const char *tag)
{
	return std::string("/tmp/dx_eternity_defilers_lair_test_") + tag + ".mpq";
}
#endif

class DefilersLairTest : public ::testing::Test {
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
		prevL3AltStairsPos_ = L3AltStairsPos;
		prevControlMode_ = ControlMode;
		prevRandomizePalette_ = *sgOptions.Graphics.randomizePalette;

		HeadlessMode = true;
		gbIsHellfire = false;
		gbIsMultiplayer = true;
		gbIsClosedRealm = false;
		gbIsSpawn = false;
		gbVanilla = false;
		sgGameInitInfo.nDifficulty = DIFF_NORMAL;
		setlevel = false;
		currlevel = 20;
		leveltype = DTYPE_NEST;
		gbActivePlayers = 1;
		L3AltStairsPos = { -1, -1 };
		ControlMode = ControlTypes::VirtualGamepad;
		ResetTormentSessionTownWarps();

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		SetupTestPlayer(0, HeroClass::Warrior, { 40, 40 }, 400);

		InitQuests();
		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		InitItems();
		ClearUniqueItemFlags();
		ResetOpenArena();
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
		sgOptions.Graphics.randomizePalette.SetValue(prevRandomizePalette_);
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
		L3AltStairsPos = prevL3AltStairsPos_;
		ControlMode = prevControlMode_;
	}

	void SetupTestPlayer(int slot, HeroClass heroClass, Point pos, int hp)
	{
		Player &plr = Players[static_cast<size_t>(slot)];
		plr = {};
		CreatePlayer(plr, heroClass);
		plr.plractive = true;
		plr._pLevel = 35;
		plr._pHitPoints = hp << 6;
		plr._pMaxHP = hp << 6;
		plr._pHPBase = hp << 6;
		plr._pMaxHPBase = hp << 6;
		plr._pInvincible = false;
		plr._pFireResist = 0;
		plr._pMagResist = 0;
		plr._pLghtResist = 0;
		plr._pBaseStr = 180;
		plr._pStrength = 180;
		plr._pBaseDex = 100;
		plr._pDexterity = 100;
		plr._pBaseMag = 60;
		plr._pMagic = 60;
		plr._pBaseVit = 120;
		plr._pVitality = 120;
		plr.pTownWarps = 0;
		plr.plrlevel = currlevel;
		plr.position.tile = pos;
		plr.position.future = pos;
		plr.position.old = pos;
		dPlayer[pos.x][pos.y] = static_cast<int8_t>(slot + 1);
	}

	void ResetOpenArena()
	{
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dItem, 0, sizeof(dItem));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dTransVal, 1, sizeof(dTransVal));
		std::memset(dSpecial, 0, sizeof(dSpecial));
		std::memset(dungeon, 0, sizeof(dungeon));

		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kSolidPiece] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;

		for (int x = 0; x < MAXDUNX; ++x) {
			for (int y = 0; y < MAXDUNY; ++y) {
				dPiece[x][y] = kSolidPiece;
			}
		}
		for (int x = 16; x < 96; ++x) {
			for (int y = 16; y < 96; ++y) {
				dPiece[x][y] = kWalkablePiece;
			}
		}

		for (size_t i = 0; i < Players.size(); ++i) {
			if (Players[i].plractive && InDungeonBounds(Players[i].position.tile)) {
				dPlayer[Players[i].position.tile.x][Players[i].position.tile.y] = static_cast<int8_t>(i + 1);
			}
		}
	}

	void ConfigureSyntheticL3MegaTiles()
	{
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kSolidPiece] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;

		pMegaTiles = std::make_unique<MegaTile[]>(256);
		for (int i = 0; i < 256; ++i) {
			const uint16_t megaId = static_cast<uint16_t>(i + 1);
			const uint16_t sub = (megaId == 8) ? kSolidPiece : kWalkablePiece;
			pMegaTiles[i] = { sub, sub, sub, sub };
		}
		// L3UP places mega 48 at (0,1); micro4 is ViewPosition (+1,+3), micro1 carries trigger dPiece 170.
		pMegaTiles[48 - 1] = { 170, kWalkablePiece, kWalkablePiece, kWalkablePiece };
		// L3DOWN places mega 47 at (1,0) (micro4 is ViewPosition +3,+1) and mega 46 at (1,1) (trigger dPiece 167).
		pMegaTiles[47 - 1] = { kWalkablePiece, kWalkablePiece, kWalkablePiece, kWalkablePiece };
		pMegaTiles[46 - 1] = { 167, kWalkablePiece, kWalkablePiece, kWalkablePiece };
	}

	void ConfigureSyntheticL6MegaTiles()
	{
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kSolidPiece] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;

		pMegaTiles = std::make_unique<MegaTile[]>(256);
		for (int i = 0; i < 256; ++i) {
			const uint16_t megaId = static_cast<uint16_t>(i + 1);
			const uint16_t sub = (megaId == 8) ? kSolidPiece : kWalkablePiece;
			pMegaTiles[i] = { sub, sub, sub, sub };
		}
		// L6HOLDWARP places mega 21 at (0,1); micro4 is ViewPosition (+1,+3), micro1 carries trigger dPiece 79.
		pMegaTiles[21 - 1] = { 79, kWalkablePiece, kWalkablePiece, kWalkablePiece };
		// L6UP places mega 17 at (0,1) -> trigger dPiece 65 (must be absent on dlvl 20).
		pMegaTiles[17 - 1] = { 65, kWalkablePiece, kWalkablePiece, kWalkablePiece };
		// L6DOWN places mega 15 at (1,1) -> trigger dPiece 62 (must be absent on dlvl 20).
		pMegaTiles[15 - 1] = { 62, kWalkablePiece, kWalkablePiece, kWalkablePiece };
	}

	Monster &SpawnTestDefiler(Point pos, _difficulty diff, bool multiplayer)
	{
		gbIsMultiplayer = multiplayer;
		sgGameInitInfo.nDifficulty = diff;
		currlevel = 20;
		leveltype = DTYPE_NEST;
		setlevel = false;

		InitLevelMonsters();
		GetLevelMTypes();

		size_t defilerTypeIdx = LevelMonsterTypeCount;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == MT_DEFILER) {
				defilerTypeIdx = i;
				break;
			}
		}
		EXPECT_LT(defilerTypeIdx, LevelMonsterTypeCount);

		Monster *monster = AddMonster(pos, Direction::South, defilerTypeIdx, true);
		EXPECT_NE(monster, nullptr);
		const auto &defilerData = UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::Defiler)];
		PrepareUniqueMonst(*monster, UniqueMonsterType::Defiler, 0, 0, defilerData);
		dMonster[pos.x][pos.y] = static_cast<int>(monster->getId() + 1);
		return *monster;
	}

#ifndef UNPACKED_MPQS
	void MountSyntheticHivePaletteMpq(
	    const char *tag,
	    const std::array<uint8_t, 768> *lockedPal,
	    const std::array<uint8_t, 768> &basePal,
	    const std::array<uint8_t, 768> &altRndPal)
	{
		hellfire_mpq = std::nullopt;
		const std::string path = CreateTempMpqPath(tag);
		std::remove(path.c_str());
		tempFiles_.push_back(path);

		const uint8_t dummy[8] = { 'H', 'I', 'V', 'E', 1, 2, 3, 4 };
		{
			MpqWriter writer(path);
			WriteDummyFile(writer, "nlevels\\cutl6.cel", dummy, sizeof(dummy));
			WriteDummyFile(writer, "nlevels\\l6data\\l6.cel", dummy, sizeof(dummy));
			WriteDummyFile(writer, "nlevels\\l6data\\l6base1.pal", basePal.data(), basePal.size());
			WriteDummyFile(writer, "nlevels\\l6data\\l6base2.pal", basePal.data(), basePal.size());
			WriteDummyFile(writer, "nlevels\\l6data\\l6base3.pal", basePal.data(), basePal.size());
			WriteDummyFile(writer, "nlevels\\l6data\\l6base4.pal", basePal.data(), basePal.size());
			WriteDummyFile(writer, "nlevels\\l6data\\l6base5.pal", basePal.data(), basePal.size());
			WriteDummyFile(writer, "palette\\l6data\\l6_1.pal", altRndPal.data(), altRndPal.size());
			if (lockedPal != nullptr) {
				WriteDummyFile(writer, "palette\\l6data\\l6_14.pal", lockedPal->data(), lockedPal->size());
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
	uint8_t prevActivePlayers_ = 1;
	Point prevL3AltStairsPos_ = { -1, -1 };
	ControlTypes prevControlMode_ = ControlTypes::KeyboardAndMouse;
	bool prevRandomizePalette_ = false;
	std::vector<std::string> tempFiles_;
};

// Suite 1: Protocol pins & frozen static tables
TEST_F(DefilersLairTest, PinsAndFrozenTables)
{
	EXPECT_EQ(realm::ProtocolVersion, 2U);
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000912U);
	EXPECT_EQ(NUM_MTYPES, 138);
	EXPECT_EQ(sizeof(MonsterData), 88U);

	// Verify frozen AllItemsList (170), UniqueItems (115), and SpellsData (52) tables.
	EXPECT_EQ(static_cast<size_t>(IDI_LAST), 167U);
	EXPECT_NE(AllItemsList[static_cast<size_t>(IDI_LAST)].iName, nullptr);
	EXPECT_EQ(AllItemsList[168].iName, nullptr);
	EXPECT_EQ(AllItemsList[169].iName, nullptr);
	EXPECT_EQ(AllItemsList[169].iLoc, ILOC_NONE);

	size_t uniqueItemCount = 0;
	while (UniqueItems[uniqueItemCount].UIItemId != UITYPE_INVALID) {
		++uniqueItemCount;
		if (uniqueItemCount > 256)
			break;
	}
	EXPECT_EQ(uniqueItemCount + 1U, 115U);

	EXPECT_EQ(static_cast<size_t>(SpellID::RuneOfStone) + 1U, 52U);
	EXPECT_NE(SpellsData[static_cast<size_t>(SpellID::Firebolt)].sNameText, nullptr);
	EXPECT_NE(SpellsData[static_cast<size_t>(SpellID::RuneOfStone)].sNameText, nullptr);

	// Verify MT_DEFILER and UniqueMonstersData[11] remain untouched.
	const MonsterData &defilerBase = MonstersData[MT_DEFILER];
	EXPECT_EQ(defilerBase.ai, MonsterAIID::SkeletonMelee);
	EXPECT_EQ(defilerBase.level, 30);
	EXPECT_EQ(defilerBase.exp, 5000U);
	EXPECT_TRUE(defilerBase.hasSpecial);
	EXPECT_EQ(defilerBase.frames[static_cast<size_t>(MonsterGraphic::Attack)], 14);
	EXPECT_EQ(defilerBase.frames[static_cast<size_t>(MonsterGraphic::Special)], 12);

	const size_t defilerUid = static_cast<size_t>(UniqueMonsterType::Defiler);
	EXPECT_EQ(defilerUid, 11U);
	const UniqueMonsterData &defilerUniq = UniqueMonstersData[defilerUid];
	EXPECT_EQ(defilerUniq.mtype, MT_DEFILER);
	EXPECT_STREQ(defilerUniq.mName, "The Defiler");
	EXPECT_EQ(defilerUniq.mlevel, 20);
	EXPECT_EQ(defilerUniq.mmaxhp, 480);
	EXPECT_EQ(defilerUniq.mAi, MonsterAIID::SkeletonMelee);

	// Andariel & Diablo frozen static entries untouched.
	EXPECT_EQ(UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::Andariel)].mtype, MT_SOLBRNR);
	EXPECT_EQ(MonstersData[MT_DIABLO].ai, MonsterAIID::Diablo);
}

// Suite 2: 128-seed Caves 12 numtrigs==3 + hover non-overlap + RNG lockstep + approach tile + fail-closed bounce
TEST_F(DefilersLairTest, Caves12Stairs128SeedsAndFailClosedBounce)
{
	ConfigureSyntheticL3MegaTiles();
	currlevel = 12;
	leveltype = DTYPE_CAVES;
	setlevel = false;
	gbIsHellfire = false;
	gbIsMultiplayer = false;
	Quests[Q_ANVIL]._qactive = QUEST_NOTAVAIL;

	constexpr uint32_t kNumSeeds = 128;
	for (uint32_t i = 0; i < kNumSeeds; ++i) {
		const uint32_t seed = (i < 32U) ? (i + 1U) : (0x2468ACE1U + i * 0x9E3779B9U);

		CreateL3Dungeon(seed, ENTRY_MAIN);
		const uint32_t rngAfterMain = GetLCGEngineState();
		const Point altMain = L3AltStairsPos;
		uint8_t dungeonMain[DMAXX][DMAXY];
		std::memcpy(dungeonMain, dungeon, sizeof(dungeonMain));

		CreateL3Dungeon(seed, ENTRY_PREV);
		EXPECT_EQ(GetLCGEngineState(), rngAfterMain) << "RNG drift on ENTRY_PREV seed=" << seed;
		EXPECT_EQ(L3AltStairsPos, altMain);
		ASSERT_EQ(std::memcmp(dungeonMain, dungeon, sizeof(dungeonMain)), 0);

		CreateL3Dungeon(seed, ENTRY_TWARPUP);
		const Point vpTwarpUp = ViewPosition;
		EXPECT_EQ(GetLCGEngineState(), rngAfterMain) << "RNG drift on ENTRY_TWARPUP seed=" << seed;
		EXPECT_EQ(L3AltStairsPos, altMain);
		ASSERT_EQ(std::memcmp(dungeonMain, dungeon, sizeof(dungeonMain)), 0);

		CreateL3Dungeon(seed, ENTRY_TWARPDN);
		const Point vpTwarpDn = ViewPosition;
		EXPECT_EQ(GetLCGEngineState(), rngAfterMain) << "RNG drift on ENTRY_TWARPDN seed=" << seed;
		EXPECT_EQ(L3AltStairsPos, altMain);
		ASSERT_EQ(std::memcmp(dungeonMain, dungeon, sizeof(dungeonMain)), 0);

		ASSERT_GE(altMain.x, 0);
		ASSERT_GE(altMain.y, 0);
		const Point expectedLanding = altMain.megaToWorld() + Displacement { 3, 1 };
		EXPECT_EQ(vpTwarpUp, expectedLanding) << "seed=" << seed;
		EXPECT_EQ(vpTwarpDn, expectedLanding) << "seed=" << seed;
		ASSERT_TRUE(InDungeonBounds(expectedLanding));
		EXPECT_NE(dPiece[expectedLanding.x][expectedLanding.y], 0) << "seed=" << seed;
		EXPECT_FALSE(TileHasAny(dPiece[expectedLanding.x][expectedLanding.y], TileProperties::Solid))
		    << "Landing tile solid for seed=" << seed;

		InitL3Triggers();
		ASSERT_EQ(numtrigs, 3) << "Caves 12 must have exactly 3 triggers for seed=" << seed;

		int upCount = 0;
		int downHellCount = 0;
		int downDefilerCount = 0;
		Point upTrigPos { -1, -1 };
		Point downHellTrigPos { -1, -1 };
		Point downDefilerTrigPos { -1, -1 };

		for (int t = 0; t < numtrigs; ++t) {
			if (trigs[t]._tmsg == WM_DIABPREVLVL) {
				EXPECT_EQ(dPiece[trigs[t].position.x][trigs[t].position.y], 170);
				upTrigPos = trigs[t].position;
				++upCount;
			} else if (trigs[t]._tmsg == WM_DIABNEXTLVL) {
				EXPECT_EQ(dPiece[trigs[t].position.x][trigs[t].position.y], 167);
				downHellTrigPos = trigs[t].position;
				++downHellCount;
			} else if (trigs[t]._tmsg == WM_DIABTOWNWARP) {
				EXPECT_EQ(dPiece[trigs[t].position.x][trigs[t].position.y], 167);
				EXPECT_EQ(trigs[t]._tlvl, 20);
				downDefilerTrigPos = trigs[t].position;
				++downDefilerCount;
			} else {
				FAIL() << "Unexpected trigger on Caves 12: " << trigs[t]._tmsg;
			}
		}

		ASSERT_EQ(upCount, 1);
		ASSERT_EQ(downHellCount, 1);
		ASSERT_EQ(downDefilerCount, 1);

		// Verify 6x6 footprint non-overlap and hover-radius separation (dx >= 4 || dy >= 4, even with +2 west cursor shift).
		EXPECT_TRUE(std::abs(downDefilerTrigPos.x - upTrigPos.x) >= 6 || std::abs(downDefilerTrigPos.y - upTrigPos.y) >= 6)
		    << "Alt stairs too close to L3UP for seed=" << seed;
		EXPECT_TRUE(std::abs(downDefilerTrigPos.x - downHellTrigPos.x) >= 6 || std::abs(downDefilerTrigPos.y - downHellTrigPos.y) >= 6)
		    << "Alt stairs too close to Hell 13 L3DOWN for seed=" << seed;

		// Verify ForceL3Trig hover labels for all 3 stairs without cross-matching.
		if (i < 16U) {
			cursPosition = upTrigPos;
			CheckTrigForce();
			EXPECT_TRUE(trigflag);
			EXPECT_EQ(InfoString.str(), "Up to level 11");

			cursPosition = downHellTrigPos;
			CheckTrigForce();
			EXPECT_TRUE(trigflag);
			EXPECT_EQ(InfoString.str(), "Down to level 13");

			cursPosition = downDefilerTrigPos;
			CheckTrigForce();
			EXPECT_TRUE(trigflag);
			EXPECT_EQ(InfoString.str(), "Down to Defiler's Lair");
		}
	}

	// Non-12 floor must reset L3AltStairsPos to sentinel (-1, -1).
	currlevel = 11;
	leveltype = DTYPE_CAVES;
	CreateL3Dungeon(77U, ENTRY_MAIN);
	EXPECT_EQ(L3AltStairsPos, Point(-1, -1));

#ifndef UNPACKED_MPQS
	// Fail-closed bounce (x += 1) on WM_DIABTOWNWARP for _tlvl 20 & 17 when !HasCryptHiveAssets(_tlvl).
	hellfire_mpq = std::nullopt;
	ASSERT_FALSE(HasCryptHiveAssets(20));
	ASSERT_FALSE(HasCryptHiveAssets(17));

	ResetOpenArena();
	currlevel = 12;
	leveltype = DTYPE_CAVES;
	gbIsMultiplayer = false;
	for (int targetLvl : { 20, 17 }) {
		numtrigs = 1;
		trigs[0].position = { 45, 45 };
		trigs[0]._tmsg = WM_DIABTOWNWARP;
		trigs[0]._tlvl = targetLvl;

		// Make (45, 46) [y += 1] solid and (46, 45) [x += 1] open to verify bounce direction is x += 1.
		dPiece[45][46] = kSolidPiece;
		dPiece[46][45] = kWalkablePiece;

		MyPlayer->plrlevel = 12;
		MyPlayer->_pmode = PM_STAND;
		MyPlayer->_pInvincible = false;
		MyPlayer->position.tile = { 45, 45 };
		MyPlayer->position.future = { 45, 45 };
		CheckTriggers();

		// CheckTriggers() queues CMD_WALKXY to (x + 1, y) via NetSendCmdLoc and returns early
		// before StartNewLvl(), so player remains standing on Caves 12 without PM_NEWLVL / _pInvincible.
		EXPECT_EQ(MyPlayer->plrlevel, 12) << "Must stay on Caves 12 when assets missing for targetLvl=" << targetLvl;
		EXPECT_EQ(MyPlayer->_pmode, PM_STAND) << "Fail-closed bounce must not enter PM_NEWLVL for targetLvl=" << targetLvl;
		EXPECT_FALSE(MyPlayer->_pInvincible) << "Fail-closed bounce must not trigger level-change invincibility for targetLvl=" << targetLvl;
	}
#endif
}

// Suite 3: 128-seed dlvl 20 single-stair + no town-warp mutation
TEST_F(DefilersLairTest, DefilersLairSingleStair128SeedsAndNoTownWarpMutation)
{
	ConfigureSyntheticL6MegaTiles();
	currlevel = 20;
	leveltype = DTYPE_NEST;
	setlevel = false;
	gbIsHellfire = false;

	constexpr uint32_t kNumSeeds = 128;
	for (uint32_t i = 0; i < kNumSeeds; ++i) {
		const uint32_t seed = (i < 32U) ? (i + 1U) : (0x13572468U + i * 0x9E3779B9U);

		CreateL3Dungeon(seed, ENTRY_TWARPDN);
		EXPECT_EQ(L3AltStairsPos, Point(-1, -1));
		ASSERT_TRUE(InDungeonBounds(ViewPosition));
		EXPECT_NE(dPiece[ViewPosition.x][ViewPosition.y], 0);
		EXPECT_FALSE(TileHasAny(dPiece[ViewPosition.x][ViewPosition.y], TileProperties::Solid));

		InitHiveTriggers();
		ASSERT_EQ(numtrigs, 1) << "dlvl 20 must have ONLY return stairs trigger for seed=" << seed;
		EXPECT_EQ(trigs[0]._tmsg, WM_DIABTWARPUP);
		EXPECT_EQ(trigs[0]._tlvl, 12);
		EXPECT_EQ(dPiece[trigs[0].position.x][trigs[0].position.y], 79);

		if (i < 16U) {
			cursPosition = trigs[0].position;
			CheckTrigForce();
			EXPECT_TRUE(trigflag);
			EXPECT_EQ(InfoString.str(), "Back to Caves");

			// L6UpList / L6DownList must be suppressed on dlvl 20.
			const Point fakeTile { 20, 20 };
			const uint16_t savedPiece = dPiece[fakeTile.x][fakeTile.y];
			dPiece[fakeTile.x][fakeTile.y] = 65; // L6UpList
			cursPosition = fakeTile;
			CheckTrigForce();
			EXPECT_FALSE(trigflag);
			dPiece[fakeTile.x][fakeTile.y] = 62; // L6DownList
			CheckTrigForce();
			EXPECT_FALSE(trigflag);
			dPiece[fakeTile.x][fakeTile.y] = savedPiece;
		}
	}

	// Verify InitMonsters places Defiler >= 21 tiles from Caves 12 return stairs (L6HOLDWARP).
	CreateL3Dungeon(12345U, ENTRY_TWARPDN);
	InitHiveTriggers();
	ASSERT_EQ(numtrigs, 1);
	const Point returnStairs = trigs[0].position;
	InitLevelMonsters();
	GetLevelMTypes();
	InitMonsters();

	bool foundDefiler = false;
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		const Monster &m = Monsters[ActiveMonsters[i]];
		if (m.uniqueType == UniqueMonsterType::Defiler) {
			foundDefiler = true;
			EXPECT_GE(m.position.tile.WalkingDistance(returnStairs), 21)
			    << "Defiler spawned too close to Caves 12 return stairs";
			break;
		}
	}
	EXPECT_TRUE(foundDefiler);

	// Verify StartNewLvl on WM_DIABTWARPUP lvl == 12 never mutates pTownWarps or gTormentSessionTownWarps.
	for (_difficulty diff : { DIFF_NORMAL, DIFF_TORMENT }) {
		sgGameInitInfo.nDifficulty = diff;
		currlevel = 20;
		leveltype = DTYPE_NEST;
		MyPlayer->plrlevel = 20;
		MyPlayer->pTownWarps = 0;
		ResetTormentSessionTownWarps();

		StartNewLvl(*MyPlayer, WM_DIABTWARPUP, 12);

		EXPECT_EQ(MyPlayer->plrlevel, 12);
		EXPECT_EQ(MyPlayer->pTownWarps, 0U);
		EXPECT_EQ(GetTormentSessionTownWarps(), 0U);
	}
}

// Suite 4: Locked Hive palette (l6_14.pal) with Randomize Palette ON & OFF + fallback
TEST_F(DefilersLairTest, LockedHivePaletteWithRandomizeOnAndOff)
{
	EXPECT_STREQ(GetLockedLevelPalettePath(20, DTYPE_NEST), "palette\\l6data\\l6_14.pal");

	// All other levels and non-Nest dungeon types must return nullptr.
	for (uint8_t lvl = 0; lvl <= 24; ++lvl) {
		if (lvl != 20) {
			EXPECT_EQ(GetLockedLevelPalettePath(lvl, DTYPE_NEST), nullptr);
		}
		EXPECT_EQ(GetLockedLevelPalettePath(lvl, DTYPE_CATHEDRAL), nullptr);
		EXPECT_EQ(GetLockedLevelPalettePath(lvl, DTYPE_CATACOMBS), nullptr);
		EXPECT_EQ(GetLockedLevelPalettePath(lvl, DTYPE_CAVES), nullptr);
		EXPECT_EQ(GetLockedLevelPalettePath(lvl, DTYPE_HELL), nullptr);
		EXPECT_EQ(GetLockedLevelPalettePath(lvl, DTYPE_CRYPT), nullptr);
	}

#ifndef UNPACKED_MPQS
	std::array<uint8_t, 768> lockedPal {};
	std::array<uint8_t, 768> basePal {};
	std::array<uint8_t, 768> altRndPal {};
	for (size_t i = 0; i < 256; ++i) {
		// Distinct recognizable RGB triples for raw exact comparison (no luminance-floor washout).
		lockedPal[i * 3 + 0] = static_cast<uint8_t>((i * 5 + 17) & 0xFFU);
		lockedPal[i * 3 + 1] = static_cast<uint8_t>((i * 3 + 41) & 0xFFU);
		lockedPal[i * 3 + 2] = static_cast<uint8_t>((i * 7 + 9) & 0xFFU);

		basePal[i * 3 + 0] = static_cast<uint8_t>(200);
		basePal[i * 3 + 1] = static_cast<uint8_t>(180);
		basePal[i * 3 + 2] = static_cast<uint8_t>(160);

		altRndPal[i * 3 + 0] = static_cast<uint8_t>((i + 50) & 0xFFU);
		altRndPal[i * 3 + 1] = static_cast<uint8_t>((255 - i) & 0xFFU);
		altRndPal[i * 3 + 2] = static_cast<uint8_t>((i * 2) & 0xFFU);
	}

	MountSyntheticHivePaletteMpq("locked_pal", &lockedPal, basePal, altRndPal);
	HeadlessMode = false;
	currlevel = 20;
	leveltype = DTYPE_NEST;

	for (bool rndOpt : { false, true }) {
		sgOptions.Graphics.randomizePalette.SetValue(rndOpt);
		SetRndSeed(0x11223344U);
		const uint32_t expectedSeedAfterRnd4 = []() {
			SetRndSeed(0x11223344U);
			(void)GenerateRnd(4);
			return GetLCGEngineState();
		}();

		SetRndSeed(0x11223344U);
		LoadRndLvlPal(DTYPE_NEST);

		EXPECT_EQ(GetLCGEngineState(), expectedSeedAfterRnd4)
		    << "LoadRndLvlPal must preserve exact GenerateRnd(4) call count (rndOpt=" << rndOpt << ")";
		for (size_t i = 0; i < 256; ++i) {
			EXPECT_EQ(orig_palette[i].r, lockedPal[i * 3 + 0]);
			EXPECT_EQ(orig_palette[i].g, lockedPal[i * 3 + 1]);
			EXPECT_EQ(orig_palette[i].b, lockedPal[i * 3 + 2]);
		}
	}

	// Missing l6_14.pal must fall back cleanly to nlevels\l6data\l6base2.pal.
	MountSyntheticHivePaletteMpq("fallback_pal", nullptr, basePal, altRndPal);
	sgOptions.Graphics.randomizePalette.SetValue(true);
	LoadRndLvlPal(DTYPE_NEST);
	for (size_t i = 0; i < 256; ++i) {
		EXPECT_EQ(orig_palette[i].r, basePal[i * 3 + 0]);
		EXPECT_EQ(orig_palette[i].g, basePal[i * 3 + 1]);
		EXPECT_EQ(orig_palette[i].b, basePal[i * 3 + 2]);
	}
	HeadlessMode = true;
#endif
}

// Suite 5: TRN invariants + live/corpse uniqueMonsterTRN parity
TEST_F(DefilersLairTest, DefilerFireAndPuddleTRNInvariants)
{
	const uint8_t *defilerTrn = GetDefilerFireTRN();
	const uint8_t *puddleTrn = GetDefilerFirePuddleTRN();
	ASSERT_NE(defilerTrn, nullptr);
	ASSERT_NE(puddleTrn, nullptr);

	struct RampBounds {
		uint8_t base;
		uint8_t count;
	};
	constexpr std::array<RampBounds, 10> kGlobalRamps = { {
		{ PAL8_BLUE, 8 },
		{ PAL8_RED, 8 },
		{ PAL8_YELLOW, 8 },
		{ PAL8_ORANGE, 8 },
		{ PAL16_BEIGE, 16 },
		{ PAL16_BLUE, 16 },
		{ PAL16_YELLOW, 16 },
		{ PAL16_ORANGE, 16 },
		{ PAL16_RED, 16 },
		{ PAL16_GRAY, 15 }, // 240..254; 255 is transparent 0
	} };

	for (const uint8_t *trn : { defilerTrn, puddleTrn }) {
		EXPECT_EQ(trn[0], 0);
		EXPECT_EQ(trn[255], 0);
		for (size_t i = 1; i < 128; ++i) {
			EXPECT_EQ(trn[i], static_cast<uint8_t>(i));
		}

		// Strictly monotonic progression within every global ramp (zero clamped duplicates).
		for (const RampBounds &ramp : kGlobalRamps) {
			for (uint8_t k = 0; k + 1 < ramp.count; ++k) {
				EXPECT_LT(trn[ramp.base + k], trn[ramp.base + k + 1])
				    << "Non-strict monotonicity at ramp base=" << static_cast<int>(ramp.base) << " step=" << static_cast<int>(k);
			}
		}
	}

	// Fiery puddle TRN must remap green/yellow Acid ramps (PAL8_YELLOW, PAL16_YELLOW) into fiery orange/red ramps.
	for (size_t i = PAL8_YELLOW; i < PAL8_YELLOW + 8; ++i) {
		EXPECT_GE(puddleTrn[i], PAL8_ORANGE);
		EXPECT_LT(puddleTrn[i], PAL8_ORANGE + 8);
	}
	for (size_t i = PAL16_YELLOW; i < PAL16_YELLOW + 16; ++i) {
		EXPECT_GE(puddleTrn[i], PAL16_ORANGE);
		EXPECT_LT(puddleTrn[i], PAL16_ORANGE + 16);
	}

	// Live + corpse uniqueMonsterTRN parity.
	Monster &defiler = SpawnTestDefiler({ 50, 50 }, DIFF_HELL, true);
	ASSERT_NE(defiler.uniqueMonsterTRN, nullptr);
	EXPECT_EQ(std::memcmp(defiler.uniqueMonsterTRN.get(), defilerTrn, 256), 0);

	InitCorpses();
	ASSERT_GT(defiler.corpseId, 0);
	EXPECT_EQ(Corpses[defiler.corpseId - 1].translationPaletteIndex, static_cast<int>(defiler.getId() + 1));
}

// Suite 6: 4-diff SP/MP stats + Stone Curse immunity + fast hit recovery
TEST_F(DefilersLairTest, BossStats4DiffSpMpStoneCurseAndFastHitRecovery)
{
	struct ExpectedStats {
		_difficulty diff;
		int spHp;
		int mpHp;
		uint16_t ac;
		uint16_t minDmg;
		uint16_t maxDmg;
		unsigned int exp;
		unsigned int lvl;
	};
	constexpr std::array<ExpectedStats, 4> kTable = { {
		{ DIFF_NORMAL, 1000, 2000, 80, 28, 45, 7500U, 32U },
		{ DIFF_NIGHTMARE, 3000, 6000, 125, 60, 92, 18500U, 46U },
		{ DIFF_HELL, 4200, 8400, 155, 120, 185, 37000U, 60U },
		{ DIFF_TORMENT, 5400, 10800, 200, 155, 240, 48000U, 78U },
	} };

	for (const ExpectedStats &row : kTable) {
		for (bool mp : { false, true }) {
			ResetOpenArena();
			Monster &defiler = SpawnTestDefiler({ 50, 50 }, row.diff, mp);
			const int expectedHp = mp ? row.mpHp : row.spHp;
			EXPECT_EQ(defiler.maxHitPoints, expectedHp << 6);
			EXPECT_EQ(defiler.hitPoints, expectedHp << 6);
			EXPECT_EQ(defiler.armorClass, row.ac);
			EXPECT_EQ(defiler.minDamage, row.minDmg);
			EXPECT_EQ(defiler.maxDamage, row.maxDmg);
			EXPECT_EQ(defiler.minDamageSpecial, row.minDmg);
			EXPECT_EQ(defiler.maxDamageSpecial, row.maxDmg);
			EXPECT_EQ(defiler.resistance, RESIST_FIRE);
			EXPECT_EQ(defiler.exp(row.diff), row.exp);
			EXPECT_EQ(defiler.level(row.diff), row.lvl);
		}
	}

	// Stone Curse immunity.
	ResetOpenArena();
	SetupTestPlayer(0, HeroClass::Sorcerer, { 45, 50 }, 400);
	Monster &defiler = SpawnTestDefiler({ 50, 50 }, DIFF_HELL, true);
	Missile *stoneCurse = AddMissile(
	    MyPlayer->position.tile,
	    defiler.position.tile,
	    Direction::East,
	    MissileID::StoneCurse,
	    TARGET_MONSTERS,
	    MyPlayerId,
	    0,
	    10);
	EXPECT_EQ(stoneCurse, nullptr);
	EXPECT_NE(defiler.mode, MonsterMode::Petrified);

	// Fast hit recovery: numSkippedFrames = 4 on 6-frame GotHit anim (2 frames / 100ms @ 20Hz).
	const int staggerDamage = (defiler.hitPoints >> 4) + (64 << 6);
	M_StartHit(defiler, staggerDamage, false);
	EXPECT_EQ(defiler.mode, MonsterMode::HitRecovery);
	EXPECT_EQ(defiler.animInfo.numberOfFrames, 6);
	EXPECT_EQ(defiler.animInfo.currentFrame, 4);
}

// Suite 7: Negative dormant > 20 tiles on entry
TEST_F(DefilersLairTest, NegativeDormantBeyond20TilesOnEntry)
{
	ResetOpenArena();
	SetupTestPlayer(0, HeroClass::Warrior, { 30, 30 }, 500);
	Monster &defiler = SpawnTestDefiler({ 60, 60 }, DIFF_HELL, true);
	const Point spawnPos = defiler.position.tile;

	ASSERT_GT(spawnPos.WalkingDistance(MyPlayer->position.tile), 20);
	ASSERT_FALSE(defiler.defilerAwakened);
	ASSERT_EQ(defiler.activeForTicks, 0);

	for (int tick = 0; tick < 60; ++tick) {
		ProcessMonsters();
		ProcessMissiles();
	}

	EXPECT_FALSE(defiler.defilerAwakened);
	EXPECT_EQ(defiler.activeForTicks, 0);
	EXPECT_EQ(defiler.position.tile, spawnPos);
	EXPECT_TRUE(Missiles.empty());
}

// Suite 8: Positive post-aggro > 25 tiles / no-LOS locked UINT8_MAX via approach & resisted Fire hit
TEST_F(DefilersLairTest, PositivePostAggroLockedPursuitApproachAndResistedFire)
{
	auto buildBarrierWall = [&]() {
		// Vertical solid wall at x = 50 from y = 25 to y = 75 with an opening at y = 24 and y = 76
		// so direct LOS is blocked while A* pathing around the corner exists.
		for (int y = 25; y <= 75; ++y) {
			dPiece[50][y] = kSolidPiece;
		}
	};

	// Subcase A: Wake via proximity approach (~16 tiles) then retreat > 25 tiles behind solid wall.
	{
		ResetOpenArena();
		buildBarrierWall();
		SetupTestPlayer(0, HeroClass::Warrior, { 42, 50 }, 500);
		Monster &defiler = SpawnTestDefiler({ 58, 50 }, DIFF_HELL, true);
		ASSERT_EQ(defiler.position.tile.WalkingDistance(MyPlayer->position.tile), 16);
		ASSERT_FALSE(LineClearMissile(defiler.position.tile, MyPlayer->position.tile));

		ProcessMonsters();
		EXPECT_TRUE(defiler.defilerAwakened);
		EXPECT_EQ(defiler.activeForTicks, UINT8_MAX);
		EXPECT_FALSE(effect_is_playing(USFX_DEFILER8)) << "Defiler aggro speech must remain muted on wake";

		// Move player > 25 tiles away behind the barrier wall (no LOS, !IsTileVisible).
		dPlayer[42][50] = 0;
		MyPlayer->position.tile = { 28, 50 };
		MyPlayer->position.future = { 28, 50 };
		MyPlayer->position.old = { 28, 50 };
		dPlayer[28][50] = 1;
		ASSERT_GT(defiler.position.tile.WalkingDistance(MyPlayer->position.tile), 25);

		const Point startPos = defiler.position.tile;
		for (int tick = 0; tick < 300; ++tick) {
			ProcessMonsters();
		}

		EXPECT_TRUE(defiler.defilerAwakened);
		EXPECT_EQ(defiler.activeForTicks, UINT8_MAX);
		EXPECT_NE(defiler.position.tile, startPos) << "Awakened Defiler must relentlessly pursue around walls";
	}

	// Subcase B: Wake from > 25 tiles away via resisted Fire damage (ApplyMonsterDamage).
	{
		ResetOpenArena();
		buildBarrierWall();
		SetupTestPlayer(0, HeroClass::Sorcerer, { 26, 50 }, 500);
		Monster &defiler = SpawnTestDefiler({ 58, 50 }, DIFF_HELL, true);
		ASSERT_GT(defiler.position.tile.WalkingDistance(MyPlayer->position.tile), 25);
		ASSERT_FALSE(defiler.defilerAwakened);
		ASSERT_EQ(defiler.activeForTicks, 0);

		// Simulate a resisted Fire hit landing on Defiler.
		EXPECT_TRUE(defiler.isResistant(MissileID::Firebolt, DamageType::Fire));
		ApplyMonsterDamage(DamageType::Fire, defiler, 64, true);

		EXPECT_TRUE(defiler.defilerAwakened);
		EXPECT_EQ(defiler.activeForTicks, UINT8_MAX);

		// Even after 300 ticks with > 25 tile distance and no LOS, sleep decay must be 0.
		for (int tick = 0; tick < 300; ++tick) {
			ProcessMonsters();
		}
		EXPECT_TRUE(defiler.defilerAwakened);
		EXPECT_EQ(defiler.activeForTicks, UINT8_MAX);
	}
}

// Suite 9: Fiery AcidPuddle Fire dmg / 0 slow / vanilla Acid untouched + Guardian <= 2 cap & MP determinism
TEST_F(DefilersLairTest, FieryAcidPuddleAndGuardianCapMpDeterminism)
{
	// Part A: Fiery Acid -> AcidSplat -> AcidPuddle propagation and 2/3/4/5 tick damage across 4 difficulties.
	struct PuddleDiffCase {
		_difficulty diff;
		int expectedTickDam;
	};
	constexpr std::array<PuddleDiffCase, 4> kPuddleCases = { {
		{ DIFF_NORMAL, 2 },
		{ DIFF_NIGHTMARE, 3 },
		{ DIFF_HELL, 4 },
		{ DIFF_TORMENT, 5 },
	} };

	for (const PuddleDiffCase &tc : kPuddleCases) {
		ResetOpenArena();
		InitMissiles();
		SetupTestPlayer(0, HeroClass::Warrior, { 30, 30 }, 500);
		Monster &defiler = SpawnTestDefiler({ 45, 45 }, tc.diff, true);

		Missile *acid = AddMissile({ 45, 45 }, { 48, 45 }, Direction::East, MissileID::Acid, TARGET_PLAYERS, static_cast<int>(defiler.getId()), 0, 0);
		ASSERT_NE(acid, nullptr);
		EXPECT_TRUE(acid->isDefilerFirePuddle);

		// Advance until Acid expires into AcidSplat, then AcidSplat expires into AcidPuddle.
		bool sawFireSplat = false;
		bool sawFirePuddle = false;
		int observedPuddleDam = -1;
		for (int tick = 0; tick < 120; ++tick) {
			ProcessMissiles();
			for (const Missile &m : Missiles) {
				if (m._mitype == MissileID::AcidSplat && !m._miDelFlag) {
					EXPECT_TRUE(m.isDefilerFirePuddle);
					sawFireSplat = true;
				}
				if (m._mitype == MissileID::AcidPuddle && !m._miDelFlag) {
					EXPECT_TRUE(m.isDefilerFirePuddle);
					sawFirePuddle = true;
					observedPuddleDam = m._midam;
				}
			}
			if (sawFirePuddle)
				break;
		}
		EXPECT_TRUE(sawFireSplat);
		EXPECT_TRUE(sawFirePuddle);
		EXPECT_EQ(observedPuddleDam, tc.expectedTickDam);
	}

	// Part B: Fiery AcidPuddle deals DamageType::Fire (respects _pFireResist) with ZERO slow, while vanilla Acid stays Acid.
	{
		ResetOpenArena();
		InitMissiles();
		SetupTestPlayer(0, HeroClass::Warrior, { 50, 50 }, 500);
		MyPlayer->_pFireResist = 75;
		MyPlayer->_pMagResist = 0;
		Monster &defiler = SpawnTestDefiler({ 42, 50 }, DIFF_TORMENT, true);

		Missile *firePuddle = AddMissile({ 50, 50 }, { 0, 0 }, Direction::South, MissileID::AcidPuddle, TARGET_PLAYERS, static_cast<int>(defiler.getId()), 5, 0);
		ASSERT_NE(firePuddle, nullptr);
		EXPECT_TRUE(firePuddle->isDefilerFirePuddle);

		const int hpBeforeFire = MyPlayer->_pHitPoints;
		SetRndSeed(0xABCD1234U);
		ProcessMissiles();
		const int fireDamageTaken = hpBeforeFire - MyPlayer->_pHitPoints;
		// With 75% Fire Resist, damage is reduced to 25% of raw (5 << 6 = 320 -> 80) instead of unresisted 320.
		EXPECT_GT(fireDamageTaken, 0);
		EXPECT_LT(fireDamageTaken, 200) << "Fiery AcidPuddle must use DamageType::Fire and respect _pFireResist";

		// Compare against vanilla Acid Beast puddle: isDefilerFirePuddle must remain false and ignore _pFireResist.
		InitMissiles();
		size_t acidBeastTypeIdx = LevelMonsterTypeCount;
		LevelMonsterTypes[acidBeastTypeIdx] = {};
		LevelMonsterTypes[acidBeastTypeIdx].type = MT_NACID;
		LevelMonsterTypes[acidBeastTypeIdx].data = &MonstersData[MT_NACID];
		LevelMonsterTypeCount++;

		Monster *acidBeast = AddMonster({ 42, 54 }, Direction::South, acidBeastTypeIdx, true);
		ASSERT_NE(acidBeast, nullptr);
		Missile *vanillaAcid = AddMissile({ 42, 54 }, { 45, 54 }, Direction::East, MissileID::Acid, TARGET_PLAYERS, static_cast<int>(acidBeast->getId()), 0, 0);
		ASSERT_NE(vanillaAcid, nullptr);
		EXPECT_FALSE(vanillaAcid->isDefilerFirePuddle);

		Missile *vanillaPuddle = AddMissile({ 50, 50 }, { 0, 0 }, Direction::South, MissileID::AcidPuddle, TARGET_PLAYERS, static_cast<int>(acidBeast->getId()), 5, 0);
		ASSERT_NE(vanillaPuddle, nullptr);
		EXPECT_FALSE(vanillaPuddle->isDefilerFirePuddle);

		const int hpBeforeAcid = MyPlayer->_pHitPoints;
		SetRndSeed(0xABCD1234U);
		ProcessMissiles();
		const int acidDamageTaken = hpBeforeAcid - MyPlayer->_pHitPoints;
		EXPECT_GT(acidDamageTaken, fireDamageTaken) << "Vanilla AcidPuddle must remain unresisted by _pFireResist";
	}

	// Part C: Guardian hard cap <= 2 via CountActiveMonsterGuardiansExcluding + MP determinism.
	{
		ResetOpenArena();
		InitMissiles();
		SetupTestPlayer(0, HeroClass::Rogue, { 40, 40 }, 500);
		Monster &defiler = SpawnTestDefiler({ 46, 40 }, DIFF_HELL, true);

		Missile *g1 = AddMissile({ 46, 40 }, { 42, 40 }, Direction::West, MissileID::Guardian, TARGET_PLAYERS, static_cast<int>(defiler.getId()), 35, 0);
		Missile *g2 = AddMissile({ 46, 40 }, { 44, 42 }, Direction::West, MissileID::Guardian, TARGET_PLAYERS, static_cast<int>(defiler.getId()), 35, 0);
		Missile *g3 = AddMissile({ 46, 40 }, { 44, 38 }, Direction::West, MissileID::Guardian, TARGET_PLAYERS, static_cast<int>(defiler.getId()), 35, 0);

		EXPECT_NE(g1, nullptr);
		EXPECT_NE(g2, nullptr);
		EXPECT_EQ(g3, nullptr) << "Monster Guardian cap <= 2 must reject 3rd active Guardian";
		EXPECT_EQ(CountActiveMonsterGuardians(), 2);
	}

	// Deterministic MP lockstep: identical seeds produce identical Defiler actions, positions, and missiles.
	{
		struct SimSnapshot {
			Point pos;
			MonsterMode mode;
			uint16_t puddleCd;
			uint16_t guardCd;
			size_t missileCount;
		};

		auto runDeterministicSim = [&]() -> SimSnapshot {
			ResetOpenArena();
			InitMissiles();
			SetRndSeed(0x55AA1234U);
			SetupTestPlayer(0, HeroClass::Rogue, { 40, 40 }, 1000);
			Monster &defiler = SpawnTestDefiler({ 48, 40 }, DIFF_HELL, true);
			defiler.aiSeed = 0xDEADBEEFU;
			defiler.defilerAwakened = true;
			defiler.activeForTicks = UINT8_MAX;

			for (int tick = 0; tick < 80; ++tick) {
				ProcessMonsters();
				ProcessMissiles();
			}
			return {
				defiler.position.tile,
				defiler.mode,
				defiler.defilerFirePuddleCooldown,
				defiler.guardianCooldown,
				Missiles.size(),
			};
		};

		const SimSnapshot run1 = runDeterministicSim();
		const SimSnapshot run2 = runDeterministicSim();
		EXPECT_EQ(run1.pos, run2.pos);
		EXPECT_EQ(run1.mode, run2.mode);
		EXPECT_EQ(run1.puddleCd, run2.puddleCd);
		EXPECT_EQ(run1.guardCd, run2.guardCd);
		EXPECT_EQ(run1.missileCount, run2.missileCount);
	}

	// Part D: Verify Defiler cast animation safety (MonsterGraphic::Attack, 14 frames > 0, no melee hit at range).
	{
		ResetOpenArena();
		InitMissiles();
		SetupTestPlayer(0, HeroClass::Rogue, { 40, 40 }, 1000);
		Monster &defiler = SpawnTestDefiler({ 46, 40 }, DIFF_HELL, true);
		defiler.defilerAwakened = true;
		defiler.activeForTicks = UINT8_MAX;
		defiler.guardianCooldown = 0;
		defiler.defilerFirePuddleCooldown = 100;

		const int hpBefore = MyPlayer->_pHitPoints;
		ProcessMonsters();
		EXPECT_EQ(defiler.mode, MonsterMode::RangedAttack);
		EXPECT_GT(defiler.animInfo.numberOfFrames, 0);
		EXPECT_EQ(defiler.animInfo.numberOfFrames, MonstersData[MT_DEFILER].frames[static_cast<size_t>(MonsterGraphic::Attack)]);
		EXPECT_EQ(MyPlayer->_pHitPoints, hpBefore) << "Ranged Guardian cast must not deal unintended melee damage";

		// Now test Fiery Acid cast animation safety.
		defiler.mode = MonsterMode::Stand;
		defiler.guardianCooldown = 100;
		defiler.defilerFirePuddleCooldown = 0;
		ProcessMonsters();
		EXPECT_EQ(defiler.mode, MonsterMode::RangedAttack);
		EXPECT_GT(defiler.animInfo.numberOfFrames, 0);
		EXPECT_EQ(defiler.animInfo.numberOfFrames, MonstersData[MT_DEFILER].frames[static_cast<size_t>(MonsterGraphic::Attack)]);
		EXPECT_EQ(MyPlayer->_pHitPoints, hpBefore) << "Ranged Fiery Acid cast must not deal unintended melee damage";
	}
}

// Suite 10: Defiler Boss Superior exclusion, Q_DEFILER guard, SP/LAN Defiler loot & Closed Realm wire parity
TEST_F(DefilersLairTest, SpSuperiorDropsAndWireParity)
{
	// Q_DEFILER must remain untouched when !gbIsHellfire on Defiler death, and MonsterDeath must route to SpawnDefilerLairLoot.
	{
		ResetOpenArena();
		InitItems();
		ClearUniqueItemFlags();
		gbIsHellfire = false;
		gbIsMultiplayer = false;
		gbIsClosedRealm = false;
		Quests[Q_DEFILER]._qactive = QUEST_NOTAVAIL;
		Monster &defiler = SpawnTestDefiler({ 50, 50 }, DIFF_HELL, false);
		const int itemsBefore = ActiveItemCount;
		MonsterDeath(defiler, Direction::South, false, MyPlayer);
		EXPECT_EQ(Quests[Q_DEFILER]._qactive, QUEST_NOTAVAIL);
		EXPECT_GE(ActiveItemCount - itemsBefore, 3);
		EXPECT_LE(ActiveItemCount - itemsBefore, 4);
		for (int i = itemsBefore; i < ActiveItemCount; ++i) {
			const Item &it = Items[ActiveItems[i]];
			EXPECT_EQ(it.dwBuff & CF_HELLFIRE, 0U);
			EXPECT_TRUE(it._iMagical == ITEM_QUALITY_MAGIC || it._iMagical == ITEM_QUALITY_UNIQUE);
		}
	}

	// Defiler is strictly excluded from SpawnSpBossSuperiorDrops on all floors and difficulties in SP & LAN/MP.
	for (bool isMp : { false, true }) {
		for (const _difficulty diff : { DIFF_NORMAL, DIFF_NIGHTMARE, DIFF_HELL, DIFF_TORMENT }) {
			ResetOpenArena();
			InitItems();
			ClearUniqueItemFlags();
			gbIsMultiplayer = isMp;
			gbIsClosedRealm = false;
			gbIsHellfire = false;
			Monster &defiler = SpawnTestDefiler({ 50, 50 }, diff, isMp);

			EXPECT_FALSE(IsSpBossSuperiorDropEligible(defiler, 20));
			EXPECT_FALSE(IsSpBossSuperiorDropEligible(defiler, 17));
			EXPECT_FALSE(IsSpBossSuperiorDropEligible(defiler, 12));
			EXPECT_EQ(SpawnSpBossSuperiorDrops(defiler, { 50, 50 }, /*sendmsg=*/false, MyPlayer), 0);

			// SpawnDefilerLairLoot strips CF_HELLFIRE even if ambient gbIsHellfire == true, and round-trips via RecreateItem.
			gbIsHellfire = true;
			SetRndSeed(0x98765432U);
			const int itemsBefore = ActiveItemCount;
			const int spawned = SpawnDefilerLairLoot(defiler, { 50, 50 }, /*sendmsg=*/false, MyPlayer);
			EXPECT_TRUE(gbIsHellfire);
			EXPECT_GE(spawned, (diff == DIFF_HELL || diff == DIFF_TORMENT) ? 3 : 2);
			EXPECT_LE(spawned, (diff == DIFF_HELL || diff == DIFF_TORMENT) ? 4 : 3);
			EXPECT_EQ(ActiveItemCount - itemsBefore, spawned);

			gbIsHellfire = false;
			for (int i = itemsBefore; i < ActiveItemCount; ++i) {
				const Item &item = Items[ActiveItems[i]];
				EXPECT_EQ(item.dwBuff & CF_HELLFIRE, 0U) << "CF_HELLFIRE must be stripped on Defiler loot";

				ClearUniqueItemFlags();
				Item recreated {};
				recreated.dwBuff = item.dwBuff;
				RecreateItem(*MyPlayer, recreated, item.IDidx, item._iCreateInfo, item._iSeed, item._ivalue, false);
				ExpectItemParity(item, recreated, "Suite10 RecreateItem", /*isPackedRoundTrip=*/false);
			}
		}
	}

	// Strictly bypassed on Closed Realm (both gbIsMultiplayer true and false).
	for (bool isMp : { true, false }) {
		ResetOpenArena();
		InitItems();
		Monster &defiler = SpawnTestDefiler({ 50, 50 }, DIFF_TORMENT, isMp);
		gbIsMultiplayer = isMp;
		gbIsClosedRealm = true;
		EXPECT_FALSE(IsSpBossSuperiorDropEligible(defiler, 20));
		EXPECT_EQ(SpawnSpBossSuperiorDrops(defiler, { 50, 50 }, /*sendmsg=*/false, MyPlayer), 0);
		EXPECT_EQ(SpawnDefilerLairLoot(defiler, { 50, 50 }, /*sendmsg=*/false, MyPlayer), 0);
	}

	// BuildMonsterDropRequest wire parity across all 4 MP difficulties.
	struct WireCase {
		_difficulty diff;
		int32_t expectedMpHp;
	};
	constexpr std::array<WireCase, 4> kWireCases = { {
		{ DIFF_NORMAL, 2000 },
		{ DIFF_NIGHTMARE, 6000 },
		{ DIFF_HELL, 8400 },
		{ DIFF_TORMENT, 10800 },
	} };

	for (const WireCase &wc : kWireCases) {
		ResetOpenArena();
		gbIsClosedRealm = true;
		Monster &defiler = SpawnTestDefiler({ 52, 48 }, wc.diff, true);
		EXPECT_EQ(defiler.maxHitPoints >> 6, wc.expectedMpHp);

		const realm::MonsterDropRequestPayload req = RealmClient::BuildMonsterDropRequest(
		    defiler, 0x123456789ABCDEF0ULL, 20, 100, 100, 5000U);
		EXPECT_EQ(req.currlevel, 20U);
		EXPECT_EQ(req.isUniqueMonster, 1U);
		EXPECT_EQ(req.monsterTypeOrUid, static_cast<int16_t>(UniqueMonsterType::Defiler));
		EXPECT_EQ(req.monsterTypeOrUid, 11);
		EXPECT_EQ(req.totalDamageDealt, wc.expectedMpHp);
	}
}

TEST_F(DefilersLairTest, CuratedUniquePoolMatchesExact16EndgameClassicUniques)
{
	ASSERT_EQ(DefilerCuratedUniquePool.size(), 16U);
	EXPECT_EQ(DefilerCuratedUniquePool, kExpectedCuratedUniquePool);

	EXPECT_STREQ(UniqueItems[UITEM_GRANDFATHER].UIName, "The Grandfather");
	EXPECT_STREQ(UniqueItems[UITEM_DOOMBRINGER].UIName, "Doombringer");
	EXPECT_STREQ(UniqueItems[UITEM_MESSERREAVER].UIName, "Messerschmidt's Reaver");
	EXPECT_STREQ(UniqueItems[UITEM_GRIZZLY].UIName, "The Grizzly");
	EXPECT_STREQ(UniqueItems[UITEM_DREAMFLANGE].UIName, "Dreamflange");
	EXPECT_STREQ(UniqueItems[UITEM_WINDFORCE].UIName, "Windforce");
	EXPECT_STREQ(UniqueItems[UITEM_EAGLEHORN].UIName, "Eaglehorn");
	EXPECT_STREQ(UniqueItems[UITEM_NAJPUZZLE].UIName, "Naj's Puzzler");
	EXPECT_STREQ(UniqueItems[UITEM_MINDCRY].UIName, "Mindcry");
	EXPECT_STREQ(UniqueItems[UITEM_ARMOFVAL].UIName, "Arkaine's Valor");
	EXPECT_STREQ(UniqueItems[UITEM_DEMONSPIKE].UIName, "Demonspike Coat");
	EXPECT_STREQ(UniqueItems[UITEM_NAJPLATE].UIName, "Naj's Light Plate");
	EXPECT_STREQ(UniqueItems[UITEM_STORMSHLD].UIName, "Stormshield");
	EXPECT_STREQ(UniqueItems[UITEM_ROYCIRCLET].UIName, "Royal Circlet");
	EXPECT_STREQ(UniqueItems[UITEM_THINKINGCAP].UIName, "Thinking Cap");
	EXPECT_STREQ(UniqueItems[UITEM_STEELVEIL].UIName, "Veil of Steel");
}

TEST_F(DefilersLairTest, EmpiricalDrops2000TrialsPerDifficultySpAndLanMp)
{
	constexpr int kTrials = 2000;
	gbIsClosedRealm = false;
	gbIsHellfire = false;

	// Explicitly mark Valor & Veil quests unavailable to verify questless spawning.
	Quests[Q_BLOOD]._qactive = QUEST_NOTAVAIL;
	Quests[Q_VEIL]._qactive = QUEST_NOTAVAIL;

	const std::array<_difficulty, 4> difficulties = {
		DIFF_NORMAL,
		DIFF_NIGHTMARE,
		DIFF_HELL,
		DIFF_TORMENT,
	};

	for (const bool isMultiplayer : { false, true }) {
		gbIsMultiplayer = isMultiplayer;
		const char *modeLabel = isMultiplayer ? "LAN/MP" : "SP";

		for (const _difficulty diff : difficulties) {
			ResetOpenArena();
			Monster &defiler = SpawnTestDefiler({ 40, 40 }, diff, isMultiplayer);

			int totalMagics = 0;
			int totalSuperiors = 0;
			int totalUniques = 0;
			int trialsWith2Magics = 0;
			int trialsWith3Magics = 0;
			int outOfPoolUniques = 0;
			int hellfireFlagged = 0;
			std::set<int> observedUniques;

			const uint32_t seedBase = 0x10000000U
			    + (isMultiplayer ? 0x08000000U : 0U)
			    + static_cast<uint32_t>(diff) * 0x01000000U;

			for (int t = 0; t < kTrials; ++t) {
				ClearItemsOnly();
				ClearUniqueItemFlags();
				SetRndSeed(seedBase + static_cast<uint32_t>(t) * 2654435761U);

				const int spawned = SpawnDefilerLairLoot(defiler, defiler.position.tile, /*sendmsg=*/false, MyPlayer);
				ASSERT_EQ(ActiveItemCount, spawned) << modeLabel << " diff=" << static_cast<int>(diff) << " trial=" << t;

				int trialMagics = 0;
				int trialUniques = 0;
				std::set<std::pair<int, int>> occupiedTiles;

				for (int i = 0; i < ActiveItemCount; ++i) {
					const int ii = ActiveItems[i];
					const Item &it = Items[ii];
					ASSERT_FALSE(it.isEmpty());
					ASSERT_TRUE(InDungeonBounds(it.position));
					EXPECT_FALSE(IsTileSolid(it.position));
					EXPECT_EQ(dItem[it.position.x][it.position.y], ii + 1);
					EXPECT_TRUE(occupiedTiles.insert({ it.position.x, it.position.y }).second);

					if ((it.dwBuff & CF_HELLFIRE) != 0U)
						++hellfireFlagged;
					EXPECT_TRUE(IsItemAvailable(it.IDidx));
					EXPECT_TRUE(IsItemValid(it));

					if (it._iMagical == ITEM_QUALITY_MAGIC) {
						++trialMagics;
						++totalMagics;
						if ((it.dwBuff & CF_TORMENT) != 0U) {
							++totalSuperiors;
							EXPECT_FALSE(IsCursedAffixType(it._iPrePower));
							EXPECT_FALSE(IsCursedAffixType(it._iSufPower));
						}
					} else if (it._iMagical == ITEM_QUALITY_UNIQUE) {
						++trialUniques;
						++totalUniques;
						EXPECT_EQ(it.dwBuff & CF_TORMENT, 0U);
						if (!IsInExpectedCuratedPool(it._iUid)) {
							++outOfPoolUniques;
						}
						observedUniques.insert(it._iUid);
					} else {
						ADD_FAILURE() << "Unexpected non-magic/non-unique item quality=" << static_cast<int>(it._iMagical)
						              << " idx=" << static_cast<int>(it.IDidx);
					}
				}

				if (diff == DIFF_NORMAL || diff == DIFF_NIGHTMARE) {
					EXPECT_GE(trialMagics, 2) << modeLabel << " diff=" << static_cast<int>(diff);
					EXPECT_LE(trialMagics, 3) << modeLabel << " diff=" << static_cast<int>(diff);
					EXPECT_EQ(trialUniques, 0) << modeLabel << " diff=" << static_cast<int>(diff);
					if (trialMagics == 2)
						++trialsWith2Magics;
					if (trialMagics == 3)
						++trialsWith3Magics;
				} else {
					EXPECT_EQ(trialMagics, 3) << modeLabel << " diff=" << static_cast<int>(diff);
					EXPECT_LE(trialUniques, 1) << modeLabel << " diff=" << static_cast<int>(diff);
				}
			}

			EXPECT_EQ(outOfPoolUniques, 0) << modeLabel << " diff=" << static_cast<int>(diff);
			EXPECT_EQ(hellfireFlagged, 0) << modeLabel << " diff=" << static_cast<int>(diff);

			const double superiorPct = 100.0 * static_cast<double>(totalSuperiors) / static_cast<double>(totalMagics);
			const double uniquePct = 100.0 * static_cast<double>(totalUniques) / static_cast<double>(kTrials);

			// Natural ~10% Superior rate (definitely not guaranteed 100%, and not 0%).
			EXPECT_GE(superiorPct, 6.0) << modeLabel << " diff=" << static_cast<int>(diff);
			EXPECT_LE(superiorPct, 14.0) << modeLabel << " diff=" << static_cast<int>(diff);

			if (diff == DIFF_NORMAL || diff == DIFF_NIGHTMARE) {
				EXPECT_GT(trialsWith2Magics, 0);
				EXPECT_GT(trialsWith3Magics, 0);
				EXPECT_EQ(totalUniques, 0);
			} else if (diff == DIFF_HELL) {
				EXPECT_GE(uniquePct, 16.0) << modeLabel;
				EXPECT_LE(uniquePct, 24.0) << modeLabel;
				EXPECT_EQ(observedUniques.size(), 16U) << modeLabel;
				EXPECT_EQ(observedUniques.count(UITEM_ARMOFVAL), 1U) << modeLabel;
				EXPECT_EQ(observedUniques.count(UITEM_STEELVEIL), 1U) << modeLabel;
			} else if (diff == DIFF_TORMENT) {
				EXPECT_GE(uniquePct, 26.0) << modeLabel;
				EXPECT_LE(uniquePct, 34.0) << modeLabel;
				EXPECT_EQ(observedUniques.size(), 16U) << modeLabel;
				EXPECT_EQ(observedUniques.count(UITEM_ARMOFVAL), 1U) << modeLabel;
				EXPECT_EQ(observedUniques.count(UITEM_STEELVEIL), 1U) << modeLabel;
			}

			std::printf("[DefilersLair %s] diff=%d (%d trials): magics=%d, superior=%.2f%%, uniques=%d (%.2f%%), distinctUniques=%zu\n",
			    modeLabel, static_cast<int>(diff), kTrials, totalMagics, superiorPct, totalUniques, uniquePct, observedUniques.size());
		}
	}
}

TEST_F(DefilersLairTest, PackUnPackAndRecreateItemRoundTripParityAll16UniquesAndMagics)
{
	gbIsClosedRealm = false;
	gbIsHellfire = false;

	// Quests unavailable AND all UniqueItemFlags pre-set to verify questless & repeat-drop parity.
	Quests[Q_BLOOD]._qactive = QUEST_NOTAVAIL;
	Quests[Q_VEIL]._qactive = QUEST_NOTAVAIL;

	ResetOpenArena();
	Monster &defiler = SpawnTestDefiler({ 40, 40 }, DIFF_TORMENT, false);
	std::set<int> verifiedUniques;
	int verifiedBlueMagics = 0;
	int verifiedYellowSuperiors = 0;

	for (uint32_t trial = 0; trial < 2000 && (verifiedUniques.size() < 16U || verifiedBlueMagics < 20 || verifiedYellowSuperiors < 20); ++trial) {
		ClearItemsOnly();
		std::fill(std::begin(UniqueItemFlags), std::end(UniqueItemFlags), true);
		gbIsMultiplayer = (trial % 2U == 1U);
		SetRndSeed(0xA5A50001U + trial * 1103515245U);

		const int spawned = SpawnDefilerLairLoot(defiler, defiler.position.tile, /*sendmsg=*/false, MyPlayer);
		ASSERT_GE(spawned, 3);
		ASSERT_LE(spawned, 4);

		for (int i = 0; i < ActiveItemCount; ++i) {
			const Item &it = Items[ActiveItems[i]];
			ASSERT_EQ(it.dwBuff & CF_HELLFIRE, 0U);
			EXPECT_TRUE(IsItemValid(it));

			bool shouldVerify = false;
			if (it._iMagical == ITEM_QUALITY_UNIQUE) {
				ASSERT_TRUE(IsInExpectedCuratedPool(it._iUid));
				if (verifiedUniques.insert(it._iUid).second) {
					shouldVerify = true;
				}
			} else if (it._iMagical == ITEM_QUALITY_MAGIC) {
				if ((it.dwBuff & CF_TORMENT) != 0U && verifiedYellowSuperiors < 20) {
					++verifiedYellowSuperiors;
					shouldVerify = true;
				} else if ((it.dwBuff & CF_TORMENT) == 0U && verifiedBlueMagics < 20) {
					++verifiedBlueMagics;
					shouldVerify = true;
				}
			}

			if (!shouldVerify)
				continue;

			// Clear UniqueItemFlags before round-trip to simulate loading in a fresh game session.
			ClearUniqueItemFlags();

			// 1) PackItem -> UnPackItem round-trip (Classic).
			ItemPack packed {};
			PackItem(packed, it, /*isHellfire=*/false);
			EXPECT_EQ(packed.dwBuff & CF_HELLFIRE, 0U);

			Item unpacked {};
			UnPackItem(packed, *MyPlayer, unpacked, /*isHellfire=*/false);
			ExpectItemParity(it, unpacked, "Pack/UnPack", /*isPackedRoundTrip=*/true);

			// 2) Direct RecreateItem round-trip (matches LAN/MP network sync path).
			Item recreated {};
			recreated.dwBuff = it.dwBuff;
			RecreateItem(*MyPlayer, recreated, it.IDidx, it._iCreateInfo, it._iSeed, it._ivalue, /*isHellfire=*/false);
			ExpectItemParity(it, recreated, "RecreateItem", /*isPackedRoundTrip=*/false);
		}
	}

	EXPECT_EQ(verifiedUniques.size(), 16U);
	EXPECT_EQ(verifiedUniques.count(UITEM_ARMOFVAL), 1U) << "Arkaine's Valor must round-trip cleanly";
	EXPECT_EQ(verifiedUniques.count(UITEM_STEELVEIL), 1U) << "Veil of Steel must round-trip cleanly";
	EXPECT_EQ(verifiedUniques.count(UITEM_MINDCRY), 1U) << "Mindcry must not be hijacked by Omen";
	EXPECT_EQ(verifiedUniques.count(UITEM_WINDFORCE), 1U) << "Windforce must not be hijacked by Loxley";
	EXPECT_EQ(verifiedUniques.count(UITEM_MESSERREAVER), 1U) << "Messerschmidt's Reaver must not be hijacked by Worldbreaker";
	EXPECT_GE(verifiedBlueMagics, 20);
	EXPECT_GE(verifiedYellowSuperiors, 20);
}

TEST_F(DefilersLairTest, StripsHellfireFlagAndForcesClassicPoolEvenWhenAmbientHellfireTrue)
{
	gbIsClosedRealm = false;
	gbIsMultiplayer = false;
	gbIsHellfire = true;

	ResetOpenArena();
	Monster &defiler = SpawnTestDefiler({ 40, 40 }, DIFF_TORMENT, false);
	for (int t = 0; t < 100; ++t) {
		ClearItemsOnly();
		ClearUniqueItemFlags();
		SetRndSeed(0xBEEF0001U + static_cast<uint32_t>(t) * 193U);

		const int spawned = SpawnDefilerLairLoot(defiler, defiler.position.tile, /*sendmsg=*/false, MyPlayer);
		EXPECT_TRUE(gbIsHellfire) << "ScopedClassicMode must restore ambient gbIsHellfire";
		ASSERT_GE(spawned, 3);
		ASSERT_LE(spawned, 4);

		gbIsHellfire = false;
		for (int i = 0; i < ActiveItemCount; ++i) {
			const Item &it = Items[ActiveItems[i]];
			EXPECT_EQ(it.dwBuff & CF_HELLFIRE, 0U);
			EXPECT_TRUE(IsItemAvailable(it.IDidx));
			if (it._iMagical == ITEM_QUALITY_UNIQUE) {
				EXPECT_TRUE(IsInExpectedCuratedPool(it._iUid));
			}
		}
		gbIsHellfire = true;
	}
}

TEST_F(DefilersLairTest, StrictlyBypassedOnClosedRealmAndMaxItemsSafety)
{
	ResetOpenArena();
	Monster &defiler = SpawnTestDefiler({ 40, 40 }, DIFF_TORMENT, false);

	// Closed Realm (both multiplayer=true and defense-in-depth multiplayer=false) -> strictly 0 drops.
	for (const bool isMultiplayer : { true, false }) {
		gbIsClosedRealm = true;
		gbIsMultiplayer = isMultiplayer;
		for (const _difficulty diff : { DIFF_NORMAL, DIFF_NIGHTMARE, DIFF_HELL, DIFF_TORMENT }) {
			sgGameInitInfo.nDifficulty = diff;
			ClearItemsOnly();
			SetRndSeed(0xDEAD1234U + static_cast<uint32_t>(diff));
			EXPECT_EQ(SpawnDefilerLairLoot(defiler, defiler.position.tile, /*sendmsg=*/false, MyPlayer), 0);
			EXPECT_EQ(ActiveItemCount, 0);
			EXPECT_FALSE(IsSpBossSuperiorDropEligible(defiler, currlevel));
		}
	}

	// MaxItems boundary safety (MAXITEMS - 1 and MAXITEMS) in SP and LAN/MP.
	gbIsClosedRealm = false;
	gbIsHellfire = false;
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	for (const bool isMultiplayer : { false, true }) {
		gbIsMultiplayer = isMultiplayer;
		ResetOpenArena();
		InitItems();
		ClearItemsOnly();
		for (int i = 0; i < MAXITEMS - 1; ++i) {
			const int ii = AllocateItem();
			InitializeItem(Items[ii], IDI_GOLD);
			const Point pt { 21 + (i % 35), 21 + (i / 35) };
			Items[ii].position = pt;
			dItem[pt.x][pt.y] = static_cast<int8_t>(ii + 1);
		}
		ASSERT_EQ(ActiveItemCount, MAXITEMS - 1);

		SetRndSeed(0x99990001U);
		const int spawnedAtCapMinusOne = SpawnDefilerLairLoot(defiler, defiler.position.tile, /*sendmsg=*/false, MyPlayer);
		EXPECT_EQ(spawnedAtCapMinusOne, 1);
		EXPECT_EQ(ActiveItemCount, MAXITEMS);

		const int spawnedAtCap = SpawnDefilerLairLoot(defiler, defiler.position.tile, /*sendmsg=*/false, MyPlayer);
		EXPECT_EQ(spawnedAtCap, 0);
		EXPECT_EQ(ActiveItemCount, MAXITEMS);
	}
}

TEST_F(DefilersLairTest, RecreateItemStillRecreatesAll5EternityUniques)
{
	gbIsClosedRealm = false;
	gbIsHellfire = false;

	constexpr std::array<_unique_items, 5> kEternityUniques = {
		UITEM_SERENITY,
		UITEM_KADISFURY,
		UITEM_APOSTATESCROOK,
		UITEM_LOXLEYSBEND,
		UITEM_WORLDBREAKER,
	};

	for (const _unique_items uid : kEternityUniques) {
		ResetOpenArena();
		InitItems();
		ClearUniqueItemFlags();

		Item *spawned = SpawnUnique(uid, { 40, 40 }, std::nullopt, false);
		ASSERT_NE(spawned, nullptr) << "SpawnUnique failed for uid=" << static_cast<int>(uid);
		ASSERT_EQ(spawned->_iMagical, ITEM_QUALITY_UNIQUE);
		ASSERT_EQ(spawned->_iUid, uid);

		// Simulate fresh reload / Closed Realm wire sync where UniqueItemFlags may be cleared or set.
		ClearUniqueItemFlags();

		ItemPack packed {};
		PackItem(packed, *spawned, /*isHellfire=*/false);
		Item unpacked {};
		UnPackItem(packed, *MyPlayer, unpacked, /*isHellfire=*/false);
		ExpectItemParity(*spawned, unpacked, "EternityUnique Pack/UnPack", /*isPackedRoundTrip=*/true);

		Item recreated {};
		recreated.dwBuff = spawned->dwBuff;
		RecreateItem(*MyPlayer, recreated, spawned->IDidx, spawned->_iCreateInfo, spawned->_iSeed, spawned->_ivalue, /*isHellfire=*/false);
		ExpectItemParity(*spawned, recreated, "EternityUnique RecreateItem", /*isPackedRoundTrip=*/false);
	}
}

TEST_F(DefilersLairTest, MeleeAndRangedRealTimeFieryPuddlesAndDeterminism)
{
	struct PuddleRunTrace {
		std::vector<int> castTicks;
		std::vector<Point> puddleCoords;
		int meleeAttackTicks = 0;
		uint16_t finalPuddleCd = 0;
		uint16_t finalGuardianCd = 0;
	};

	auto runSim = [&](Point defilerStart, uint32_t seed) -> PuddleRunTrace {
		ResetOpenArena();
		InitMissiles();
		SetRndSeed(seed);
		SetupTestPlayer(0, HeroClass::Warrior, { 40, 40 }, 50000);
		Monster &defiler = SpawnTestDefiler(defilerStart, DIFF_HELL, true);
		defiler.aiSeed = 0xCAFEBABEU;
		defiler.defilerAwakened = true;
		defiler.activeForTicks = UINT8_MAX;
		defiler.defilerFirePuddleCooldown = 0;
		defiler.guardianCooldown = 0;

		PuddleRunTrace trace {};
		std::set<const Missile *> prevPuddles;
		uint16_t prevPuddleCd = defiler.defilerFirePuddleCooldown;

		for (int tick = 0; tick < 260; ++tick) {
			ProcessMonsters();
			if (defiler.mode == MonsterMode::MeleeAttack) {
				trace.meleeAttackTicks++;
			}
			if (defiler.defilerFirePuddleCooldown > prevPuddleCd) {
				trace.castTicks.push_back(tick);
			}
			prevPuddleCd = defiler.defilerFirePuddleCooldown;

			ProcessMissiles();

			std::set<const Missile *> currentPuddles;
			for (const Missile &m : Missiles) {
				if (m._mitype == MissileID::AcidPuddle && !m._miDelFlag) {
					EXPECT_TRUE(m.isDefilerFirePuddle);
					currentPuddles.insert(&m);
					if (prevPuddles.find(&m) == prevPuddles.end()) {
						trace.puddleCoords.push_back(m.position.tile);
					}
				}
			}
			prevPuddles = std::move(currentPuddles);
		}

		trace.finalPuddleCd = defiler.defilerFirePuddleCooldown;
		trace.finalGuardianCd = defiler.guardianCooldown;
		return trace;
	};

	// (1) Melee (dist == 1): >= 2 fiery AcidPuddle casts landing directly on player's tile {40, 40},
	// while Defiler still executes melee attacks between cooldowns.
	const PuddleRunTrace melee1 = runSim({ 41, 40 }, 0x13579BDFU);
	const PuddleRunTrace melee2 = runSim({ 41, 40 }, 0x13579BDFU);

	EXPECT_GE(melee1.puddleCoords.size(), 2U) << "Melee Defiler must spawn >= 2 fiery AcidPuddles over 260 ticks";
	EXPECT_GT(melee1.meleeAttackTicks, 0) << "Melee Defiler must still execute melee attacks between puddle cooldowns";
	for (const Point &coord : melee1.puddleCoords) {
		EXPECT_EQ(coord, (Point { 40, 40 })) << "Melee fiery AcidPuddle must land directly on the player's tile";
	}

	// (2) Ranged (dist == 6, clear LOS): >= 2 fiery AcidPuddle casts over 260 ticks while walking/casting Guardians.
	const PuddleRunTrace ranged1 = runSim({ 46, 40 }, 0x2468ACE0U);
	const PuddleRunTrace ranged2 = runSim({ 46, 40 }, 0x2468ACE0U);

	EXPECT_GE(ranged1.puddleCoords.size(), 2U) << "Ranged Defiler must spawn >= 2 fiery AcidPuddles over 260 ticks";

	// (3) Identical-seed determinism: identical cooldown cast ticks and puddle coordinates.
	EXPECT_EQ(melee1.castTicks, melee2.castTicks);
	EXPECT_EQ(melee1.puddleCoords, melee2.puddleCoords);
	EXPECT_EQ(melee1.finalPuddleCd, melee2.finalPuddleCd);
	EXPECT_EQ(melee1.finalGuardianCd, melee2.finalGuardianCd);

	EXPECT_EQ(ranged1.castTicks, ranged2.castTicks);
	EXPECT_EQ(ranged1.puddleCoords, ranged2.puddleCoords);
	EXPECT_EQ(ranged1.finalPuddleCd, ranged2.finalPuddleCd);
	EXPECT_EQ(ranged1.finalGuardianCd, ranged2.finalGuardianCd);
}

} // namespace
} // namespace devilution
