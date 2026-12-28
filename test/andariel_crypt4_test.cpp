#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

#include "dead.h"
#include "diablo.h"
#include "effects.h"
#include "engine/palette.h"
#include "engine/random.hpp"
#include "engine/render/scrollrt.h"
#include "engine/surface.hpp"
#include "engine/trn.hpp"
#include "init.h"
#include "levels/crypt.h"
#include "levels/drlg_l1.h"
#include "levels/gendung.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "minitext.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "msg.h"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "objects.h"
#include "options.h"
#include "pack.h"
#include "player.h"
#include "qol/monhealthbar.h"
#include "quests.h"
#include "textdat.h"
#include "towners.h"

namespace devilution {

extern Point CryptUpStairsMegaPos;
extern Point CryptDownStairsMegaPos;
extern Rectangle AndarielSanctuaryMegaRect;
extern Point AndarielSanctuaryWorldCenter;
extern Rectangle AndarielSanctuaryWorldBounds;
extern void UpdateCrypt4AndarielSanctuaryCenter();

namespace {

class AndarielCrypt4Test : public ::testing::Test {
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

		HeadlessMode = true;
		gbIsHellfire = true;
		gbIsMultiplayer = true;
		gbIsClosedRealm = false;
		gbIsSpawn = false;
		gbVanilla = false;
		setlevel = false;
		currlevel = 24;
		leveltype = DTYPE_CRYPT;
		gbActivePlayers = 1;

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		CreatePlayer(*MyPlayer, HeroClass::Sorcerer);
		MyPlayer->_pLevel = 35;
		MyPlayer->_pHitPoints = 400 << 6;
		MyPlayer->_pMaxHP = 400 << 6;
		MyPlayer->_pHPBase = 400 << 6;
		MyPlayer->_pMaxHPBase = 400 << 6;
		MyPlayer->plrlevel = 24;
		MyPlayer->position.tile = { 40, 40 };
		MyPlayer->position.future = { 40, 40 };
		MyPlayer->position.old = { 40, 40 };

		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		AndarielSanctuaryMegaRect = {};
		AndarielSanctuaryWorldCenter = { -1, -1 };
		AndarielSanctuaryWorldBounds = {};
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dTransVal, 1, sizeof(dTransVal));
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[2] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		pMegaTiles = std::make_unique<MegaTile[]>(217);
		for (int i = 0; i < 217; ++i) {
			const uint16_t megaId = static_cast<uint16_t>(i + 1);
			// Crypt Dirt/border mega-tile (22) maps to solid piece 2; interior floor/substituted tiles map to walkable piece 1.
			const uint16_t sub = (megaId == 22) ? 2 : 1;
			pMegaTiles[i] = { sub, sub, sub, sub };
		}
		// Fill an open 20x20 walkable arena around (40,40) with valid floor piece index 1.
		for (int x = 25; x <= 60; ++x) {
			for (int y = 25; y <= 60; ++y) {
				dPiece[x][y] = 1;
			}
		}
	}

	void TearDown() override
	{
		InitMissiles();
		FreeMonsters();
		pMegaTiles = nullptr;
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
	}

	Monster &SpawnTestAndariel(Point pos, _difficulty diff)
	{
		sgGameInitInfo.nDifficulty = diff;
		currlevel = 24;
		leveltype = DTYPE_CRYPT;
		InitLevelMonsters();
		GetLevelMTypes();

		size_t solbrnrTypeIndex = LevelMonsterTypeCount;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == MT_SOLBRNR) {
				solbrnrTypeIndex = i;
				break;
			}
		}
		EXPECT_LT(solbrnrTypeIndex, LevelMonsterTypeCount);

		Monster *monster = AddMonster(pos, Direction::South, solbrnrTypeIndex, true);
		EXPECT_NE(monster, nullptr);
		const auto &andarielData = UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::Andariel)];
		PrepareUniqueMonst(*monster, UniqueMonsterType::Andariel, 0, 0, andarielData);
		dMonster[pos.x][pos.y] = static_cast<int>(monster->getId() + 1);
		return *monster;
	}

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
};

TEST_F(AndarielCrypt4Test, ProtocolBuildPinAndTableInvariants)
{
	EXPECT_EQ(realm::ProtocolVersion, 2U);
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000913U);
	EXPECT_EQ(NUM_MTYPES, 138);

	const size_t idx = static_cast<size_t>(UniqueMonsterType::Andariel);
	EXPECT_EQ(idx, 100U);

	const UniqueMonsterData &andariel = UniqueMonstersData[idx];
	EXPECT_EQ(andariel.mtype, MT_SOLBRNR);
	EXPECT_STREQ(andariel.mName, "Andariel");
	EXPECT_STREQ(andariel.mTrnName, "andariel");
	EXPECT_EQ(andariel.mlevel, 0);
	EXPECT_EQ(andariel.mmaxhp, 2400);
	EXPECT_EQ(andariel.mAi, MonsterAIID::Succubus);
	EXPECT_EQ(andariel.mint, 3);
	EXPECT_EQ(andariel.mMinDamage, 44);
	EXPECT_EQ(andariel.mMaxDamage, 69);
	EXPECT_EQ(andariel.mMagicRes, IMMUNE_MAGIC | RESIST_FIRE | RESIST_LIGHTNING);
	EXPECT_EQ(andariel.monsterPack, UniqueMonsterPack::None);
	EXPECT_EQ(andariel.customToHit, 0);
	EXPECT_EQ(andariel.customArmorClass, 90);
	EXPECT_EQ(andariel.mtalkmsg, TEXT_NONE);

	// Sentinel must sit at the end of UniqueMonstersData ([115], after [101..114] Crypt uniques).
	size_t sentinelIdx = 0;
	while (UniqueMonstersData[sentinelIdx].mtype != MT_INVALID) {
		++sentinelIdx;
	}
	EXPECT_EQ(sentinelIdx, 115U);
	EXPECT_EQ(UniqueMonstersData[sentinelIdx].mtype, MT_INVALID);
	EXPECT_EQ(UniqueMonstersData[sentinelIdx].mName, nullptr);
}

TEST_F(AndarielCrypt4Test, ProceduralTRNTablesAre256BytesAndValid)
{
	const uint8_t *andarielTrn = GetAndarielTRN();
	const uint8_t *greenWallTrn = GetAndarielGreenFireWallTRN();
	ASSERT_NE(andarielTrn, nullptr);
	ASSERT_NE(greenWallTrn, nullptr);

	// Verify 256-byte readability, identity 0..127, and transparent 0/255 bounds.
	EXPECT_EQ(andarielTrn[0], 0);
	EXPECT_EQ(andarielTrn[255], 0);
	EXPECT_EQ(greenWallTrn[0], 0);
	EXPECT_EQ(greenWallTrn[255], 0);

	for (size_t i = 0; i < 128; ++i) {
		EXPECT_EQ(andarielTrn[i], static_cast<uint8_t>(i));
		EXPECT_EQ(greenWallTrn[i], static_cast<uint8_t>(i));
	}

	// Verify green firewall TRN remaps fiery red/orange ramps into the acid/olive yellow-green ramp (192..207).
	for (size_t i = PAL16_ORANGE; i < PAL16_ORANGE + 16; ++i) {
		EXPECT_GE(greenWallTrn[i], PAL16_YELLOW);
		EXPECT_LT(greenWallTrn[i], PAL16_YELLOW + 16);
	}
	for (size_t i = PAL16_RED; i < PAL16_RED + 16; ++i) {
		EXPECT_GE(greenWallTrn[i], PAL16_YELLOW);
		EXPECT_LT(greenWallTrn[i], PAL16_YELLOW + 16);
	}

	// Verify PrepareUniqueMonst populates uniqueMonsterTRN in-memory without touching MPQ files.
	Monster &andariel = SpawnTestAndariel({ 42, 42 }, DIFF_HELL);
	ASSERT_NE(andariel.uniqueMonsterTRN, nullptr);
	EXPECT_EQ(std::memcmp(andariel.uniqueMonsterTRN.get(), andarielTrn, 256), 0);
	EXPECT_EQ(andariel.acidNovaCooldown, 0);
	EXPECT_EQ(andariel.acidWallCooldown, 0);
}

TEST_F(AndarielCrypt4Test, Crypt4ProceduralGenHasNoNaKrulRoomLeverOrBooksAndQuestsDisabled)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	InitQuests();

	// Q_VEIL (Lachdanan on floor 14) must remain untouched; Q_NAKRUL must NOT activate on Crypt 3/4.
	Quests[Q_NAKRUL]._qactive = QUEST_INIT;
	Quests[Q_NAKRUL]._qlevel = 24;
	currlevel = 23;
	leveltype = DTYPE_CRYPT;
	ResyncMPQuests();
	EXPECT_EQ(Quests[Q_NAKRUL]._qactive, QUEST_INIT);

	// Generate Crypt 4 procedurally across multiple seeds and verify no Na-Krul set-piece room, lever, or books.
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	for (uint32_t seed : { 101U, 2024U, 99991U }) {
		UberRow = 0;
		UberCol = 0;
		std::memset(dObject, 0, sizeof(dObject));
		CreateL5Dungeon(seed, ENTRY_MAIN);
		EXPECT_EQ(UberRow, 0) << "SetCryptRoom() must not run on Crypt 4 (seed=" << seed << ")";
		EXPECT_EQ(UberCol, 0) << "SetCryptRoom() must not run on Crypt 4 (seed=" << seed << ")";

		SetRndSeed(static_cast<int32_t>(seed));
		InitObjects();
		for (int i = 0; i < ActiveObjectCount; ++i) {
			const Object &obj = Objects[ActiveObjects[i]];
			EXPECT_NE(obj._otype, OBJ_L5LEVER) << "Na-Krul lever must not spawn on Crypt 4";
			EXPECT_NE(obj._otype, OBJ_L5BOOKS) << "Na-Krul book must not spawn on Crypt 4";
			EXPECT_NE(obj._otype, OBJ_L5CANDLE) << "Na-Krul book candle must not spawn on Crypt 4";
		}
	}
}

TEST_F(AndarielCrypt4Test, Crypt1To4Sweep256SeedsHasZeroNaKrulBooksAndDoodads)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	InitQuests();

	int naKrulBooksFound = 0;
	int naKrulCandlesFound = 0;
	int storyBooksFound = 0;
	int storyCandlesFound = 0;
	int naKrulLeversFound = 0;
	int standardCryptObjectsFound = 0;

	for (uint8_t dlvl = 21; dlvl <= 24; ++dlvl) {
		currlevel = dlvl;
		leveltype = DTYPE_CRYPT;
		for (uint32_t seedIdx = 0; seedIdx < 256U; ++seedIdx) {
			const uint32_t seed = 0x13570001U + seedIdx * 2654435761U;
			std::memset(dObject, 0, sizeof(dObject));
			CreateL5Dungeon(seed, ENTRY_MAIN);
			SetRndSeed(static_cast<int32_t>(seed));
			InitObjects();

			for (int i = 0; i < ActiveObjectCount; ++i) {
				const Object &obj = Objects[ActiveObjects[i]];
				switch (obj._otype) {
				case OBJ_L5BOOKS:
					++naKrulBooksFound;
					break;
				case OBJ_L5CANDLE:
					++naKrulCandlesFound;
					break;
				case OBJ_STORYBOOK:
					++storyBooksFound;
					break;
				case OBJ_STORYCANDLE:
					++storyCandlesFound;
					break;
				case OBJ_L5LEVER:
					++naKrulLeversFound;
					break;
				case OBJ_L5SARC:
				case OBJ_URN:
				case OBJ_URNEX:
				case OBJ_L5LDOOR:
				case OBJ_L5RDOOR:
				case OBJ_CHEST1:
				case OBJ_CHEST2:
				case OBJ_CHEST3:
					++standardCryptObjectsFound;
					break;
				default:
					break;
				}
			}
		}

		// Verify MP determinism across ENTRY_MAIN, ENTRY_PREV, and ENTRY_TWARPDN.
		const uint32_t detSeed = 0xC0FFEE00U + dlvl;
		std::vector<int> mainTypes;
		std::vector<Point> mainPositions;
		for (lvl_entry entry : { ENTRY_MAIN, ENTRY_PREV, ENTRY_TWARPDN }) {
			std::memset(dObject, 0, sizeof(dObject));
			CreateL5Dungeon(detSeed, entry);
			SetRndSeed(static_cast<int32_t>(detSeed));
			InitObjects();
			std::vector<int> types;
			std::vector<Point> positions;
			types.reserve(static_cast<size_t>(ActiveObjectCount));
			positions.reserve(static_cast<size_t>(ActiveObjectCount));
			for (int i = 0; i < ActiveObjectCount; ++i) {
				const Object &obj = Objects[ActiveObjects[i]];
				types.push_back(static_cast<int>(obj._otype));
				positions.push_back(obj.position);
			}
			if (entry == ENTRY_MAIN) {
				mainTypes = std::move(types);
				mainPositions = std::move(positions);
			} else {
				EXPECT_EQ(types, mainTypes) << "MP object type determinism mismatch on dlvl=" << static_cast<int>(dlvl);
				EXPECT_EQ(positions, mainPositions) << "MP object position determinism mismatch on dlvl=" << static_cast<int>(dlvl);
			}
		}
	}

	EXPECT_EQ(naKrulBooksFound, 0);
	EXPECT_EQ(naKrulCandlesFound, 0);
	EXPECT_EQ(storyBooksFound, 0);
	EXPECT_EQ(storyCandlesFound, 0);
	EXPECT_EQ(naKrulLeversFound, 0);
	EXPECT_GT(standardCryptObjectsFound, 0);
}

TEST_F(AndarielCrypt4Test, Crypt4BossSpawnsOnAllFourDifficultiesWithoutNaKrul)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;

	struct ExpectedTuple {
		_difficulty diff;
		const char *name;
		int expectedHp;
		unsigned int expectedLevel;
		unsigned int expectedXp;
	};
	constexpr std::array<ExpectedTuple, 4> kExpected = { {
	    { DIFF_NORMAL, "Normal", 2400, 35U, 9288U },
	    { DIFF_NIGHTMARE, "Nightmare", 7300, 50U, 22576U },
	    { DIFF_HELL, "Hell", 9800, 65U, 45152U },
	    { DIFF_TORMENT, "Torment", 12740, 84U, 58696U },
	} };

	for (const ExpectedTuple &exp : kExpected) {
		sgGameInitInfo.nDifficulty = exp.diff;
		InitQuests();
		CreateL5Dungeon(424242U, ENTRY_MAIN);
		InitLevelMonsters();
		GetLevelMTypes();

		bool hasNaKrulType = false;
		bool hasAndarielBaseType = false;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == MT_NAKRUL)
				hasNaKrulType = true;
			if (LevelMonsterTypes[i].type == MT_SOLBRNR && (LevelMonsterTypes[i].placeFlags & PLACE_UNIQUE) != 0)
				hasAndarielBaseType = true;
		}
		EXPECT_FALSE(hasNaKrulType) << "MT_NAKRUL must not be loaded on Crypt 4 (" << exp.name << ")";
		EXPECT_TRUE(hasAndarielBaseType) << "Andariel base type must load on Crypt 4 (" << exp.name << ")";

		InitMonsters();

		int naKrulCount = 0;
		int andarielCount = 0;
		const Monster *foundAndariel = nullptr;
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const Monster &m = Monsters[ActiveMonsters[i]];
			if (m.type().type == MT_NAKRUL || m.uniqueType == UniqueMonsterType::NaKrul)
				naKrulCount++;
			if (m.uniqueType == UniqueMonsterType::Andariel) {
				andarielCount++;
				foundAndariel = &m;
			}
		}

		EXPECT_EQ(naKrulCount, 0) << "Na-Krul must not spawn on " << exp.name;
		EXPECT_EQ(andarielCount, 1) << "Andariel must spawn once on " << exp.name;
		ASSERT_NE(foundAndariel, nullptr);
		EXPECT_TRUE(InDungeonBounds(foundAndariel->position.tile));
		EXPECT_EQ(foundAndariel->maxHitPoints >> 6, exp.expectedHp) << "HP mismatch on " << exp.name;
		EXPECT_EQ(foundAndariel->level(exp.diff), exp.expectedLevel) << "Level mismatch on " << exp.name;
		EXPECT_EQ(foundAndariel->exp(exp.diff), exp.expectedXp) << "XP mismatch on " << exp.name;
		EXPECT_EQ(foundAndariel->resistance, IMMUNE_MAGIC | RESIST_FIRE | RESIST_LIGHTNING);
		EXPECT_NE(foundAndariel->uniqueMonsterTRN, nullptr);
	}
}

TEST_F(AndarielCrypt4Test, AndarielAIDeterminismCooldownsSpellsAndNoFleeOrSummons)
{
	struct SimTrace {
		std::vector<Point> positions;
		std::vector<MonsterMode> modes;
		std::vector<uint16_t> novaCds;
		std::vector<uint16_t> wallCds;
		size_t acidMissilesSpawned = 0;
		size_t acidWallTilesSpawned = 0;
		size_t maxWallTilesSingleCast = 0;
		size_t minNovaBurst = 999;
		size_t maxNovaBurst = 0;
		size_t monsterCountEnd = 0;
	};

	const auto runSimulation = [&](uint32_t seed) -> SimTrace {
		SimTrace trace {};
		SetRndSeed(static_cast<int32_t>(seed));
		InitLighting();
		InitMissiles();
		*MyPlayer = {};
		CreatePlayer(*MyPlayer, HeroClass::Sorcerer);
		MyPlayer->_pLevel = 35;
		MyPlayer->_pHitPoints = 4000 << 6;
		MyPlayer->_pMaxHP = 4000 << 6;
		MyPlayer->_pHPBase = 4000 << 6;
		MyPlayer->_pMaxHPBase = 4000 << 6;
		MyPlayer->plrlevel = 24;
		MyPlayer->position.tile = { 40, 40 };
		MyPlayer->position.future = { 40, 40 };
		MyPlayer->position.old = { 40, 40 };
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dFlags, 0, sizeof(dFlags));
		dPlayer[40][40] = 1;

		Monster &andariel = SpawnTestAndariel({ 43, 40 }, DIFF_HELL);
		andariel.activeForTicks = UINT8_MAX;
		andariel.enemy = 0;
		andariel.enemyPosition = { 40, 40 };
		andariel.position.last = { 40, 40 };
		// Mark tiles visible so ProcessMonsters keeps her actively engaged.
		for (int x = 35; x <= 48; ++x) {
			for (int y = 35; y <= 48; ++y) {
				dFlags[x][y] |= DungeonFlag::Visible;
			}
		}

		const size_t initialMonsters = ActiveMonsterCount;
		for (int tick = 0; tick < 220; ++tick) {
			const size_t prevMissiles = Missiles.size();
			ProcessMonsters();

			size_t newAcid = 0;
			size_t newWall = 0;
			size_t idx = 0;
			for (const Missile &m : Missiles) {
				if (idx >= prevMissiles) {
					if (m._mitype == MissileID::Acid) {
						EXPECT_EQ(m._micaster, TARGET_PLAYERS);
						newAcid++;
					} else if (m._mitype == MissileID::FireWall) {
						EXPECT_EQ(m._micaster, TARGET_PLAYERS);
						EXPECT_TRUE(m.isAcidFireWall);
						EXPECT_LE(m._mirange, 120);
						newWall++;
					}
				}
				idx++;
			}

			if (newAcid >= 5) {
				trace.minNovaBurst = std::min(trace.minNovaBurst, newAcid);
				trace.maxNovaBurst = std::max(trace.maxNovaBurst, newAcid);
			}
			trace.acidMissilesSpawned += newAcid;
			trace.acidWallTilesSpawned += newWall;
			trace.maxWallTilesSingleCast = std::max(trace.maxWallTilesSingleCast, newWall);

			// Never flee away from player (x should not retreat past initial x=43 when player is at x=40).
			EXPECT_LE(andariel.position.tile.x, 43);
			// Never summon zombies or extra monsters.
			EXPECT_EQ(ActiveMonsterCount, initialMonsters);

			trace.positions.push_back(andariel.position.tile);
			trace.modes.push_back(andariel.mode);
			trace.novaCds.push_back(andariel.acidNovaCooldown);
			trace.wallCds.push_back(andariel.acidWallCooldown);
		}
		trace.monsterCountEnd = ActiveMonsterCount;
		return trace;
	};

	const SimTrace runA = runSimulation(777123U);
	const SimTrace runB = runSimulation(777123U);

	// Bit-exact lockstep determinism across identical seeds.
	EXPECT_EQ(runA.positions, runB.positions);
	EXPECT_EQ(runA.modes, runB.modes);
	EXPECT_EQ(runA.novaCds, runB.novaCds);
	EXPECT_EQ(runA.wallCds, runB.wallCds);
	EXPECT_EQ(runA.acidMissilesSpawned, runB.acidMissilesSpawned);
	EXPECT_EQ(runA.acidWallTilesSpawned, runB.acidWallTilesSpawned);

	// Verify Acid Split Nova (5..8 fanned bolts) and capped Acid Firewall (<= 5 tiles) both fired.
	EXPECT_GE(runA.minNovaBurst, 5U);
	EXPECT_LE(runA.maxNovaBurst, 8U);
	EXPECT_GT(runA.acidWallTilesSpawned, 0U);
	EXPECT_LE(runA.maxWallTilesSingleCast, 5U);
}

TEST_F(AndarielCrypt4Test, HighMonsterIdAcidFireWallIsOOBSafeAndUsesAcidDamage)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	InitLevelMonsters();
	GetLevelMTypes();
	size_t solbrnrTypeIndex = LevelMonsterTypeCount;
	for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
		if (LevelMonsterTypes[i].type == MT_SOLBRNR) {
			solbrnrTypeIndex = i;
			break;
		}
	}
	ASSERT_LT(solbrnrTypeIndex, LevelMonsterTypeCount);

	// Place Andariel at a high monster slot (> MAX_PLRS) to catch any OOB Players[_misource] read under ASan.
	constexpr int HighMonsterId = 42;
	Monster &andariel = Monsters[HighMonsterId];
	andariel.levelType = static_cast<uint8_t>(solbrnrTypeIndex);
	andariel.position.tile = { 42, 40 };
	andariel.position.future = { 42, 40 };
	andariel.position.old = { 42, 40 };
	andariel.direction = Direction::West;
	const auto &andarielData = UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::Andariel)];
	PrepareUniqueMonst(andariel, UniqueMonsterType::Andariel, 0, 0, andarielData);

	SetRndSeed(1337);
	Missile *wall = AddMissile({ 40, 40 }, { 40, 40 }, Direction::West, MissileID::FireWall, TARGET_PLAYERS, HighMonsterId, 0, 0);
	ASSERT_NE(wall, nullptr);
	EXPECT_TRUE(wall->isAcidFireWall);
	EXPECT_EQ(wall->_micaster, TARGET_PLAYERS);
	EXPECT_EQ(wall->_mirange, 120);
	EXPECT_GE(wall->_midam, 20 << 3);
	EXPECT_LE(wall->_midam, 34 << 3);

	// Also verify FireWallControl -> GrowWall with TARGET_PLAYERS and HighMonsterId does not OOB-index Players[].
	Missile *ctrl = AddMissile({ 42, 40 }, { 40, 40 }, Direction::West, MissileID::FireWallControl, TARGET_PLAYERS, HighMonsterId, 0, 0);
	ASSERT_NE(ctrl, nullptr);
	ProcessFireWallControl(*ctrl);

	// Verify ProcessFireWall deals Acid damage (reduced by _pMagResist, unaffected by _pFireResist).
	MyPlayer->position.tile = { 40, 40 };
	MyPlayer->position.future = { 40, 40 };
	dPlayer[40][40] = 1;
	MyPlayer->_pFireResist = 75;
	MyPlayer->_pMagResist = 0;
	MyPlayer->_pHitPoints = 400 << 6;
	MyPlayer->_pInvincible = false;
	SetRndSeed(1);
	ProcessFireWall(*wall);
	const int hpLossLowMagRes = (400 << 6) - MyPlayer->_pHitPoints;

	MyPlayer->_pFireResist = 0;
	MyPlayer->_pMagResist = 75;
	MyPlayer->_pHitPoints = 400 << 6;
	wall->_mirange = 100;
	SetRndSeed(1);
	ProcessFireWall(*wall);
	const int hpLossHighMagRes = (400 << 6) - MyPlayer->_pHitPoints;

	EXPECT_GT(hpLossLowMagRes, 0);
	EXPECT_GT(hpLossHighMagRes, 0);
	EXPECT_LT(hpLossHighMagRes, hpLossLowMagRes);
}

TEST_F(AndarielCrypt4Test, FireVulnerabilityIsExactSingleMultiplication1Point5x)
{
	// 1. Verify MonsterTrapHit(): Fire = 1.5x, Physical = 1.0x, Lightning = 0.25x (resist), Magic = 0 (immune).
	Monster &andariel = SpawnTestAndariel({ 42, 40 }, DIFF_HELL);
	andariel.armorClass = 0; // Guarantee hit chance clamp(90, 5, 95)
	const int mid = static_cast<int>(andariel.getId());
	const int baseHp = 5000 << 6;

	// Use a deterministic seed where GenerateRnd(100) < 90.
	int hitSeed = 0;
	for (int s = 1; s < 1000; ++s) {
		SetRndSeed(s);
		if (GenerateRnd(100) < 50) {
			hitSeed = s;
			break;
		}
	}
	ASSERT_GT(hitSeed, 0);

	// Fire hit: 100 damage -> 100 << 6 = 6400 -> RESIST_FIRE (/ 4 = 1600) -> * 3 / 2 = 2400 (0.375x net).
	andariel.hitPoints = baseHp;
	SetRndSeed(hitSeed);
	ASSERT_TRUE(MonsterTrapHit(mid, 100, 100, 0, MissileID::Firebolt, DamageType::Fire, false));
	EXPECT_EQ(baseHp - andariel.hitPoints, 2400);

	// Physical hit: 100 damage -> exact 100 HP (no bonus).
	andariel.hitPoints = baseHp;
	SetRndSeed(hitSeed);
	ASSERT_TRUE(MonsterTrapHit(mid, 100, 100, 0, MissileID::Arrow, DamageType::Physical, false));
	EXPECT_EQ(baseHp - andariel.hitPoints, 100 << 6);

	// Lightning hit: 100 damage -> RESIST_LIGHTNING (/ 4) -> 25 HP.
	andariel.hitPoints = baseHp;
	SetRndSeed(hitSeed);
	ASSERT_TRUE(MonsterTrapHit(mid, 100, 100, 0, MissileID::Lightning, DamageType::Lightning, false));
	EXPECT_EQ(baseHp - andariel.hitPoints, 25 << 6);

	// Magic hit: IMMUNE_MAGIC -> false, 0 damage.
	andariel.hitPoints = baseHp;
	SetRndSeed(hitSeed);
	EXPECT_FALSE(MonsterTrapHit(mid, 100, 100, 0, MissileID::BloodStar, DamageType::Magic, false));
	EXPECT_EQ(andariel.hitPoints, baseHp);

	// 2. Verify MonsterMHit() via player Fireball / FireWall missile collision -> exact 0.375x (0.25x resist * 1.5x vuln).
	andariel.hitPoints = baseHp;
	MyPlayer->_pMagic = 200; // Guarantee high spell to-hit
	MyPlayer->_pLevel = 50;
	MyPlayer->_pIFlags = ItemSpecialEffect::None;
	dMonster[42][40] = mid + 1;

	Missile fireMissile {};
	fireMissile._mitype = MissileID::FireWall;
	fireMissile._micaster = TARGET_MONSTERS;
	fireMissile._misource = 0;
	fireMissile._midam = 100 << 6; // shift = true in ProcessFireWall
	fireMissile._mirange = 50;
	fireMissile._miAnimLen = 13;
	fireMissile.var1 = 37;
	fireMissile.position.tile = { 42, 40 };
	fireMissile.position.start = { 42, 40 };
	fireMissile.isAcidFireWall = false;

	SetRndSeed(hitSeed);
	ProcessFireWall(fireMissile);
	EXPECT_EQ(baseHp - andariel.hitPoints, 2400);
}

TEST_F(AndarielCrypt4Test, MaidenOfAnguishQuestDataSpeechesAndGossipTable)
{
	EXPECT_EQ(MAXQUESTS, 24);

	const QuestData &qd = QuestsData[Q_NAKRUL];
	EXPECT_EQ(qd._qdlvl, 24);
	EXPECT_EQ(qd._qdmultlvl, 24);
	EXPECT_FALSE(qd.isSinglePlayerOnly);
	EXPECT_EQ(qd._qdmsg, TEXT_ANDARIEL1);
	EXPECT_STREQ(qd._qlstr, "The Maiden of Anguish");

	// All 10 new _speech_id entries must be > 255 and map 1:1 to their cut SFX IDs.
	EXPECT_GT(static_cast<int>(TEXT_ANDARIEL1), 255);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL1].sfxnr, TSFX_BMAID21);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL2].sfxnr, TSFX_BMAID22);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL3].sfxnr, TSFX_BMAID23);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL_SMITH].sfxnr, TSFX_SMITH6);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL_DRUNK].sfxnr, TSFX_DRUNK6);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL_HEALER].sfxnr, TSFX_HEALER4);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL_PEGBOY].sfxnr, TSFX_PEGBOY6);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL_STORY].sfxnr, TSFX_STORY6);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL_TAVERN].sfxnr, TSFX_TAVERN4);
	EXPECT_EQ(Speeches[TEXT_ANDARIEL_WITCH].sfxnr, TSFX_WITCH6);

	// Intro dialogue must use original bmaid21 text with raw upstream annotation removed.
	const std::string_view introText(Speeches[TEXT_ANDARIEL1].txtstr);
	EXPECT_NE(introText.find("ash groves, but I've been too afraid to approach it."), std::string_view::npos);
	EXPECT_EQ(introText.find("(= blood stars)"), std::string_view::npos);

	// All 7 gossip NPCs + Gillian must be populated in QuestDialogTable[npc][Q_NAKRUL].
	EXPECT_EQ(QuestDialogTable[TOWN_SMITH][Q_NAKRUL], TEXT_ANDARIEL_SMITH);
	EXPECT_EQ(QuestDialogTable[TOWN_HEALER][Q_NAKRUL], TEXT_ANDARIEL_HEALER);
	EXPECT_EQ(QuestDialogTable[TOWN_TAVERN][Q_NAKRUL], TEXT_ANDARIEL_TAVERN);
	EXPECT_EQ(QuestDialogTable[TOWN_STORY][Q_NAKRUL], TEXT_ANDARIEL_STORY);
	EXPECT_EQ(QuestDialogTable[TOWN_DRUNK][Q_NAKRUL], TEXT_ANDARIEL_DRUNK);
	EXPECT_EQ(QuestDialogTable[TOWN_WITCH][Q_NAKRUL], TEXT_ANDARIEL_WITCH);
	EXPECT_EQ(QuestDialogTable[TOWN_PEGBOY][Q_NAKRUL], TEXT_ANDARIEL_PEGBOY);
	EXPECT_EQ(QuestDialogTable[TOWN_BMAID][Q_NAKRUL], TEXT_ANDARIEL2);
}

TEST_F(AndarielCrypt4Test, GillianQuestStateMachineAndZeroSoftlockOnClosedRealm)
{
	// Match real DX:Eternity runtime where gbIsHellfire is unconditionally false.
	gbIsHellfire = false;

	auto runFullStateMachine = [&](bool isMultiplayer, bool isClosedRealm) {
		gbIsMultiplayer = isMultiplayer;
		gbIsClosedRealm = isClosedRealm;
		MyPlayer->pAndarielQuestDone = false;
		std::memset(MyPlayer->_pLvlVisited, 0, sizeof(MyPlayer->_pLvlVisited));
		InitQuests();
		Quest &quest = Quests[Q_NAKRUL];
		EXPECT_EQ(quest._qactive, QUEST_INIT);
		EXPECT_EQ(quest._qlevel, 24);
		EXPECT_EQ(quest._qmsg, TEXT_ANDARIEL1);

		// Fresh Level 1 character (has not visited Hell 13..24) must NOT trigger the quest intro.
		EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_NONE);
		EXPECT_EQ(quest._qactive, QUEST_INIT);
		EXPECT_FALSE(quest._qlog);
		EXPECT_EQ(quest._qvar1, 0);

		// Visiting Hell Level 13 unlocks Gillian's quest intro.
		MyPlayer->_pLvlVisited[13] = true;

		// Click 1: accept quest.
		EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_ANDARIEL1);
		EXPECT_EQ(quest._qactive, QUEST_ACTIVE);
		EXPECT_TRUE(quest._qlog);
		EXPECT_EQ(quest._qvar1, 1);
		EXPECT_EQ(quest._qvar2, 0);
		EXPECT_EQ(quest._qmsg, TEXT_ANDARIEL1);
		EXPECT_FALSE(MyPlayer->pAndarielQuestDone);

		// Click 2: returns TEXT_NONE immediately so TalkToBarmaid opens Gillian's Talk/Stash menu
		// (TEXT_ANDARIEL2 remains accessible via Gillian's "Talk to Gillian" gossip menu).
		EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_NONE);
		EXPECT_EQ(quest._qactive, QUEST_ACTIVE);
		EXPECT_EQ(quest._qvar1, 1);
		EXPECT_EQ(quest._qvar2, 0);

		// Kill Andariel (CheckQuestKill, not SpawnLoot).
		Monster &andariel = SpawnTestAndariel({ 42, 42 }, DIFF_HELL);
		CheckQuestKill(andariel, false);
		EXPECT_EQ(quest._qactive, QUEST_ACTIVE);
		EXPECT_TRUE(quest._qlog);
		EXPECT_EQ(quest._qvar1, 2);

		// Turn in to Gillian -> QUEST_DONE + TEXT_ANDARIEL3 + pAndarielQuestDone.
		EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_ANDARIEL3);
		EXPECT_EQ(quest._qactive, QUEST_DONE);
		EXPECT_TRUE(quest._qlog);
		EXPECT_EQ(quest._qmsg, TEXT_ANDARIEL3);
		EXPECT_TRUE(MyPlayer->pAndarielQuestDone);

		// Subsequent clicks open normal UI.
		EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_NONE);

		// Zero-softlock flow (fresh character): Kill Andariel BEFORE ever speaking to Gillian,
		// even if _pLvlVisited[13..24] is false.
		MyPlayer->pAndarielQuestDone = false;
		std::memset(MyPlayer->_pLvlVisited, 0, sizeof(MyPlayer->_pLvlVisited));
		InitQuests();
		EXPECT_EQ(quest._qactive, QUEST_INIT);
		EXPECT_EQ(quest._qvar1, 0);

		CheckQuestKill(andariel, false);
		EXPECT_EQ(quest._qactive, QUEST_ACTIVE);
		EXPECT_TRUE(quest._qlog);
		EXPECT_EQ(quest._qmsg, TEXT_ANDARIEL1);
		EXPECT_EQ(quest._qvar1, 2);

		// Speaking to Gillian immediately completes the quest.
		EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_ANDARIEL3);
		EXPECT_EQ(quest._qactive, QUEST_DONE);
		EXPECT_EQ(quest._qmsg, TEXT_ANDARIEL3);
		EXPECT_TRUE(MyPlayer->pAndarielQuestDone);

		// Killing Andariel again does not regress QUEST_DONE.
		CheckQuestKill(andariel, false);
		EXPECT_EQ(quest._qactive, QUEST_DONE);
	};

	// 1. Closed Realm (multiplayer).
	runFullStateMachine(/*isMultiplayer=*/true, /*isClosedRealm=*/true);
	// 2. Single Player.
	runFullStateMachine(/*isMultiplayer=*/false, /*isClosedRealm=*/false);
}

TEST_F(AndarielCrypt4Test, AndarielQuestOncePerCharacterInMultiplayerAndPackRoundTrip)
{
	gbIsHellfire = false;
	gbIsMultiplayer = true;
	gbIsClosedRealm = false;

	// Complete the quest with Gillian and verify MyPlayer->pAndarielQuestDone is set.
	MyPlayer->pAndarielQuestDone = false;
	MyPlayer->_pLvlVisited[13] = true;
	MyPlayer->pDiabloKillLevel = 2;
	std::strncpy(MyPlayer->_pName, "AndarielSlayer", sizeof(MyPlayer->_pName) - 1);
	MyPlayer->_pName[sizeof(MyPlayer->_pName) - 1] = '\0';

	InitQuests();
	Quest &quest = Quests[Q_NAKRUL];
	EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_ANDARIEL1);
	Monster &andariel = SpawnTestAndariel({ 42, 42 }, DIFF_HELL);
	CheckQuestKill(andariel, false);
	EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_ANDARIEL3);
	EXPECT_TRUE(MyPlayer->pAndarielQuestDone);

	// Round-trip via PackPlayer() -> UnPackPlayer() using reserved3[0] bit 0 without altering other fields.
	PlayerPack packed {};
	PackPlayer(packed, *MyPlayer);
	EXPECT_EQ(packed.reserved3[0] & 0x01U, 0x01U);
	for (size_t i = 1; i < sizeof(packed.reserved3); ++i) {
		EXPECT_EQ(packed.reserved3[i], 0U);
	}

	Player &reloaded = Players[1];
	reloaded = {};
	UnPackPlayer(packed, reloaded);
	EXPECT_TRUE(reloaded.pAndarielQuestDone);
	EXPECT_EQ(reloaded.pDiabloKillLevel, 2U);
	EXPECT_EQ(reloaded._pLevel, MyPlayer->_pLevel);
	EXPECT_EQ(reloaded._pClass, MyPlayer->_pClass);
	EXPECT_STREQ(reloaded._pName, "AndarielSlayer");

	// Also verify false round-trips cleanly with reserved3[0] bit 0 cleared.
	reloaded.pAndarielQuestDone = false;
	PlayerPack packedFresh {};
	PackPlayer(packedFresh, reloaded);
	EXPECT_EQ(packedFresh.reserved3[0] & 0x01U, 0U);
	Player &freshUnpacked = Players[2];
	freshUnpacked = {};
	freshUnpacked.pAndarielQuestDone = true;
	UnPackPlayer(packedFresh, freshUnpacked);
	EXPECT_FALSE(freshUnpacked.pAndarielQuestDone);

	// Fresh MP game: InitQuests() resets Q_NAKRUL to QUEST_INIT.
	// Character with pAndarielQuestDone == true gets TEXT_NONE (no re-popup).
	InitQuests();
	EXPECT_EQ(Quests[Q_NAKRUL]._qactive, QUEST_INIT);
	MyPlayer->pAndarielQuestDone = true;
	EXPECT_EQ(HandleBarmaidAndarielQuest(Quests[Q_NAKRUL]), TEXT_NONE);
	EXPECT_EQ(Quests[Q_NAKRUL]._qactive, QUEST_INIT);

	// Fresh character with pAndarielQuestDone == false still receives TEXT_ANDARIEL1.
	MyPlayer->pAndarielQuestDone = false;
	EXPECT_EQ(HandleBarmaidAndarielQuest(Quests[Q_NAKRUL]), TEXT_ANDARIEL1);
	EXPECT_EQ(Quests[Q_NAKRUL]._qactive, QUEST_ACTIVE);
}

TEST_F(AndarielCrypt4Test, DeterministicAndarielCorpseDecals)
{
	// Verify all 4 male corpse decals are unclickable in AllObjects.
	for (_object_id id : { OBJ_TNUDEM1, OBJ_TNUDEM2, OBJ_TNUDEM3, OBJ_TNUDEM4 }) {
		EXPECT_EQ(AllObjects[id].ofindex, OFILE_TNUDEM);
		EXPECT_EQ(AllObjects[id].selFlag, 0);
	}

	const Point andarielPos { 42, 42 };
	auto runPlacement = [&](int32_t seed) {
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dItem, 0, sizeof(dItem));
		dMonster[andarielPos.x][andarielPos.y] = 1;
		SetRndSeed(seed);
		InitObjects();

		const int beforeCount = ActiveObjectCount;
		SetRndSeed(seed);
		SpawnAndarielCorpseDecals(andarielPos);

		std::vector<std::pair<_object_id, Point>> placed;
		for (int i = beforeCount; i < ActiveObjectCount; ++i) {
			const Object &obj = Objects[ActiveObjects[i]];
			EXPECT_EQ(obj._oSelFlag, 0);
			EXPECT_TRUE(obj._otype == OBJ_TNUDEM1 || obj._otype == OBJ_TNUDEM2 || obj._otype == OBJ_TNUDEM3 || obj._otype == OBJ_TNUDEM4);
			const int dist = std::max(std::abs(obj.position.x - andarielPos.x), std::abs(obj.position.y - andarielPos.y));
			EXPECT_GE(dist, 2);
			EXPECT_LE(dist, 3);
			placed.emplace_back(obj._otype, obj.position);
		}
		return placed;
	};

	for (int32_t seed : { 7, 1337, 424242 }) {
		const auto run1 = runPlacement(seed);
		const auto run2 = runPlacement(seed);
		EXPECT_EQ(run1.size(), 3U);
		ASSERT_EQ(run1.size(), run2.size());
		EXPECT_EQ(GetAndarielPentagramCenter(), andarielPos);
		for (size_t i = 0; i < run1.size(); ++i) {
			EXPECT_EQ(run1[i].first, run2[i].first);
			EXPECT_EQ(run1[i].second, run2[i].second);
			for (size_t j = i + 1; j < run1.size(); ++j) {
				const int sep = std::max(std::abs(run1[i].second.x - run1[j].second.x), std::abs(run1[i].second.y - run1[j].second.y));
				EXPECT_GE(sep, 3) << "Corpses should be spread in a triangle along the pentagram edges, not clumped";
			}
		}

		// Verify center recovery via corpse centroid after simulated level reload / SP save load.
		SetAndarielPentagramCenter({ 0, 0 });
		const Point recovered = GetAndarielPentagramCenter();
		EXPECT_LE(std::abs(recovered.x - andarielPos.x), 1);
		EXPECT_LE(std::abs(recovered.y - andarielPos.y), 1);
	}
}

TEST_F(AndarielCrypt4Test, AndarielGreenPentagramFloorOverlayRendersSafelyAndRespectsBounds)
{
	currlevel = 24;
	setlevel = false;

	// Populate identity light/blend tables for deterministic pixel verification in headless test.
	for (size_t l = 0; l < 15; ++l) {
		for (size_t c = 0; c < 256; ++c) {
			LightTables[l][c] = static_cast<uint8_t>(c);
		}
	}
	for (size_t a = 0; a < 256; ++a) {
		for (size_t b = 0; b < 256; ++b) {
			paletteTransparencyLookup[a][b] = static_cast<uint8_t>(b);
		}
	}

	const Point center { 42, 42 };
	SetAndarielPentagramCenter(center);

	OwnedSurface surface(64, 32);
	auto countChangedPixels = [&](Point tilePos, Point drawPos, int light) {
		std::memset(surface.begin(), 10, 64 * 32);
		DrawAndarielPentagramTile(surface, tilePos, drawPos, light);
		int changed = 0;
		for (int y = 0; y < 32; ++y) {
			for (int x = 0; x < 64; ++x) {
				const uint8_t px = surface[{ x, y }];
				if (px != 10) {
					EXPECT_GE(px, PAL16_YELLOW);
					EXPECT_LT(px, PAL16_YELLOW + 16);
					++changed;
				}
			}
		}
		return changed;
	};

	// 1. Tile intersecting the pentagram outer ring & star must render acid-green pixels.
	EXPECT_GT(countChangedPixels({ 42, 39 }, { 0, 32 }, 0), 0);
	EXPECT_GT(countChangedPixels({ 45, 42 }, { 0, 32 }, 0), 0);

	// 2. Solid wall tile must not receive pentagram pixels.
	dPiece[42][39] = 2;
	EXPECT_EQ(countChangedPixels({ 42, 39 }, { 0, 32 }, 0), 0);
	dPiece[42][39] = 1;

	// 3. Tile outside [-3, +3] bounding box must not be modified.
	EXPECT_EQ(countChangedPixels({ 48, 42 }, { 0, 32 }, 0), 0);

	// 4. Non-Crypt-4 floor must not be modified.
	currlevel = 23;
	EXPECT_EQ(countChangedPixels({ 42, 39 }, { 0, 32 }, 0), 0);
	currlevel = 24;

	// 5. Partially off-screen clipping must remain OOB-safe (ASan/UBSan).
	EXPECT_GE(countChangedPixels({ 42, 39 }, { -20, 12 }, 2), 0);
}

TEST_F(AndarielCrypt4Test, MissingAudioSafeGetSFXLengthReturnsZero)
{
	// In headless/test without MPQs, missing .wav must safely return 0 instead of null-deref.
	EXPECT_EQ(GetSFXLength(TSFX_BMAID21), 0);
}

TEST_F(AndarielCrypt4Test, FastestHitRecoverySkips5FramesForAndariel)
{
	Monster &andariel = SpawnTestAndariel({ 42, 40 }, DIFF_HELL);
	// Trigger hit recovery via M_StartHit() with damage above stagger threshold (hitPoints >> 4).
	const int staggerDamage = (andariel.hitPoints >> 4) + (64 << 6);
	M_StartHit(andariel, staggerDamage, false);
	EXPECT_EQ(andariel.mode, MonsterMode::HitRecovery);
	// MT_SOLBRNR GotHit has 7 frames; numSkippedFrames = 5 starts at frame 5 (2 frames / 100ms @ 20Hz).
	EXPECT_EQ(andariel.animInfo.numberOfFrames, 7);
	EXPECT_EQ(andariel.animInfo.currentFrame, 5);
}

TEST_F(AndarielCrypt4Test, Crypt4MonsterPoolVarietyAndRangedCapMultiSeed)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	const auto isRanged = [](_monster_id type) {
		return type == MT_HELLBAT || type == MT_BONEDEMN || type == MT_ARCHLICH;
	};
	const auto isMelee = [](_monster_id type) {
		return type == MT_FLESTHNG || type == MT_BICLOPS || type == MT_REAPER;
	};

	const auto collectTypes = [](int32_t seed) {
		SetRndSeed(seed);
		InitLevelMonsters();
		GetLevelMTypes();
		std::vector<std::pair<_monster_id, uint8_t>> result;
		result.reserve(LevelMonsterTypeCount);
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			result.emplace_back(LevelMonsterTypes[i].type, LevelMonsterTypes[i].placeFlags);
		}
		return result;
	};

	for (int k = 0; k < 64; ++k) {
		const int32_t seed = 1001 + k * 7919;
		const auto run1 = collectTypes(seed);
		const auto run2 = collectTypes(seed);
		ASSERT_EQ(run1, run2) << "Lockstep determinism violated for seed=" << seed;

		bool hasAndarielUnique = false;
		int rangedScatterCount = 0;
		int meleeScatterCount = 0;

		for (const auto &[type, flags] : run1) {
			if (type == MT_SOLBRNR) {
				EXPECT_NE(flags & PLACE_UNIQUE, 0) << "seed=" << seed;
				EXPECT_EQ(flags & PLACE_SCATTER, 0) << "MT_SOLBRNR must never be PLACE_SCATTER, seed=" << seed;
				hasAndarielUnique = true;
			}
			if ((flags & PLACE_SCATTER) != 0) {
				if (isRanged(type))
					rangedScatterCount++;
				if (isMelee(type))
					meleeScatterCount++;
			}
		}

		EXPECT_TRUE(hasAndarielUnique) << "Andariel (MT_SOLBRNR) missing on seed=" << seed;
		EXPECT_LE(rangedScatterCount, 1) << "Too many ranged scatter types on seed=" << seed;
		EXPECT_GE(meleeScatterCount, 2) << "Too few melee scatter types on seed=" << seed;
	}

	// Verify Andariel still spawns cleanly after the pool change.
	Monster &andariel = SpawnTestAndariel({ 42, 40 }, DIFF_HELL);
	EXPECT_EQ(andariel.uniqueType, UniqueMonsterType::Andariel);
	EXPECT_EQ(andariel.type().type, MT_SOLBRNR);
}

TEST_F(AndarielCrypt4Test, Crypt4AndarielSanctuary256SeedSweepAndStairExclusion)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	gbIsMultiplayer = true;
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	// Configure realistic Crypt mega-tile solidity:
	// Floor, shadow, and stair mega-tiles are walkable (1); walls, dirt, pillars (15..17, 126..128, 143..145,
	// 160..162, 167..171, 192), arches, doors, and fences are solid (2).
	auto isWalkableCryptMega = [](uint16_t id) -> bool {
		if (id == 13 || (id >= 45 && id <= 68) || (id >= 97 && id <= 101)
		    || id == 124 || id == 141 || id == 158
		    || (id >= 163 && id <= 166) || id == 172
		    || (id >= 189 && id <= 191) || (id >= 193 && id <= 198)
		    || (id >= 203 && id <= 217)) {
			return true;
		}
		return false;
	};
	for (int i = 0; i < 217; ++i) {
		const uint16_t megaId = static_cast<uint16_t>(i + 1);
		const uint16_t sub = isWalkableCryptMega(megaId) ? 1U : 2U;
		pMegaTiles[i] = { sub, sub, sub, sub };
	}
	pMegaTiles[56 - 1] = { 157, 1, 1, 1 };
	pMegaTiles[46 - 1] = { 125, 1, 1, 1 };
	pMegaTiles[64 - 1] = { 183, 1, 1, 1 };

	auto isStairTile = [](Point pt) -> bool {
		const uint16_t piece = dPiece[pt.x][pt.y];
		if (piece == 125 || piece == 157 || piece == 183)
			return true;
		if (pt.x >= 16 && pt.y >= 16) {
			const int mx = (pt.x - 16) / 2;
			const int my = (pt.y - 16) / 2;
			if (mx >= 0 && mx < DMAXX && my >= 0 && my < DMAXY) {
				if (dungeon[mx][my] >= 45 && dungeon[mx][my] <= 68)
					return true;
			}
		}
		auto inBox = [&](Point st) {
			if (st.x < 0 || st.y < 0)
				return false;
			const Point o = st.megaToWorld();
			return pt.x >= o.x && pt.x < o.x + 8 && pt.y >= o.y && pt.y < o.y + 10;
		};
		return inBox(CryptUpStairsMegaPos) || inBox(CryptDownStairsMegaPos);
	};

	auto isPillarMegaTile = [](uint8_t tile) -> bool {
		return tile == 15 || tile == 16 || tile == 17
		    || (tile >= 126 && tile <= 128)
		    || (tile >= 143 && tile <= 145)
		    || (tile >= 160 && tile <= 162)
		    || (tile >= 167 && tile <= 171)
		    || tile == 192;
	};

	constexpr uint32_t kNumSeeds = 256;
	int full37Count = 0;
	int box7Count = 0;
	int pentagramObjectOverlapCount = 0;
	int stairOverlapCount = 0;
	int chokedDoorwayCount = 0;
	int inSanctuaryCount = 0;
	int exactCenterAnchorCount = 0;
	int symmetric4PillarCount = 0;
	int asymmetricPillarCount = 0;
	int totalFramingPillars = 0;

	for (uint32_t i = 0; i < kNumSeeds; ++i) {
		const uint32_t seed = 0x13579BDFU + (24U * 10007U + i) * 0x9E3779B9U;

		struct SweepResult {
			Point andarielPos { -1, -1 };
			Point sanctuaryCenter { -1, -1 };
			Rectangle sanctuaryBounds {};
			Rectangle sanctuaryMega {};
			std::vector<Point> corpses;
			int nonCorpsePentagramObjects = 0;
			std::array<uint8_t, DMAXX * DMAXY> dungeonCopy {};
		};

		auto runCrypt4Spawn = [&](lvl_entry entry) -> SweepResult {
			InitQuests();
			std::memset(dMonster, 0, sizeof(dMonster));
			std::memset(dPlayer, 0, sizeof(dPlayer));
			std::memset(dObject, 0, sizeof(dObject));
			std::memset(dItem, 0, sizeof(dItem));
			std::memset(dFlags, 0, sizeof(dFlags));
			CreateL5Dungeon(seed, entry);
			InitCryptTriggers();

			SetRndSeed(static_cast<int32_t>(seed));
			InitObjects();
			InitLevelMonsters();
			GetLevelMTypes();
			InitMonsters();

			SweepResult res {};
			res.sanctuaryCenter = AndarielSanctuaryWorldCenter;
			res.sanctuaryBounds = AndarielSanctuaryWorldBounds;
			res.sanctuaryMega = AndarielSanctuaryMegaRect;
			std::memcpy(res.dungeonCopy.data(), dungeon, sizeof(dungeon));

			for (size_t m = 0; m < ActiveMonsterCount; ++m) {
				const Monster &mon = Monsters[ActiveMonsters[m]];
				if (mon.uniqueType == UniqueMonsterType::Andariel) {
					res.andarielPos = mon.position.tile;
					break;
				}
			}

			for (int o = 0; o < ActiveObjectCount; ++o) {
				const Object &obj = Objects[ActiveObjects[o]];
				if (obj._otype == OBJ_TNUDEM1 || obj._otype == OBJ_TNUDEM2 || obj._otype == OBJ_TNUDEM3 || obj._otype == OBJ_TNUDEM4) {
					res.corpses.push_back(obj.position);
				} else if (res.andarielPos.x >= 0 && res.andarielPos.y >= 0
				    && std::abs(obj.position.x - res.andarielPos.x) <= 3
				    && std::abs(obj.position.y - res.andarielPos.y) <= 3) {
					++res.nonCorpsePentagramObjects;
				}
			}
			return res;
		};

		const SweepResult mainRun = runCrypt4Spawn(ENTRY_MAIN);
		const Point andarielPos = mainRun.andarielPos;
		const auto &corpses = mainRun.corpses;

		ASSERT_TRUE(InDungeonBounds(andarielPos)) << "Andariel failed to spawn on seed=" << seed;
		ASSERT_EQ(GetAndarielPentagramCenter(), andarielPos);
		ASSERT_EQ(corpses.size(), 3U) << "Expected 3 corpse decals on seed=" << seed;
		ASSERT_EQ(mainRun.sanctuaryMega.size.width, 10);
		ASSERT_EQ(mainRun.sanctuaryMega.size.height, 10);
		ASSERT_EQ(mainRun.sanctuaryBounds.size.width, 20);
		ASSERT_EQ(mainRun.sanctuaryBounds.size.height, 20);
		ASSERT_TRUE(mainRun.sanctuaryBounds.contains(mainRun.sanctuaryCenter));
		const bool inSanctuary = mainRun.sanctuaryBounds.contains(andarielPos);
		if (inSanctuary)
			++inSanctuaryCount;
		EXPECT_TRUE(inSanctuary)
		    << "Andariel fell back outside AndarielSanctuaryWorldBounds on seed=" << seed;
		if (andarielPos == mainRun.sanctuaryCenter)
			++exactCenterAnchorCount;
		EXPECT_EQ(andarielPos, mainRun.sanctuaryCenter)
		    << "Andariel did not anchor at exact AndarielSanctuaryWorldCenter on seed=" << seed;
		if (mainRun.nonCorpsePentagramObjects > 0)
			++pentagramObjectOverlapCount;
		EXPECT_EQ(mainRun.nonCorpsePentagramObjects, 0)
		    << "Non-corpse object/coffin overlapped 7x7 pentagram box on seed=" << seed;

		// Verify CryptPillar1..5 (167..171) were skipped inside the Sanctuary chamber,
		// and verify all 4 framing pillars (+3/+8 relative to chamber origin, i.e. +2/+7 relative to mega rect)
		// are symmetrically placed (never 2 or 3), never collide with the 7x7 pentagram, and never choke doorways.
		const Point chamberOrigin = mainRun.sanctuaryMega.position - Displacement { 1, 1 };
		for (int my = mainRun.sanctuaryMega.position.y; my < mainRun.sanctuaryMega.position.y + mainRun.sanctuaryMega.size.height; ++my) {
			for (int mx = mainRun.sanctuaryMega.position.x; mx < mainRun.sanctuaryMega.position.x + mainRun.sanctuaryMega.size.width; ++mx) {
				EXPECT_FALSE(dungeon[mx][my] >= 167 && dungeon[mx][my] <= 171)
				    << "Random CryptPillar1..5 leaked into Sanctuary at (" << mx << "," << my << ") seed=" << seed;
			}
		}

		bool seedChokedDoorway = false;
		int seedFramingPillars = 0;
		constexpr std::array<Displacement, 4> kFramingOffsets = { {
		    { 3, 3 },
		    { 8, 3 },
		    { 3, 8 },
		    { 8, 8 },
		} };
		for (const Displacement &off : kFramingOffsets) {
			const Point pillar = chamberOrigin + off;
			if (!isPillarMegaTile(dungeon[pillar.x][pillar.y]))
				continue;
			++seedFramingPillars;
			++totalFramingPillars;

			// Every placed framing pillar must have a clear 1-mega-tile walkable ring
			// and sit 2 full mega-tiles inward from all four perimeter walls (+0/+11).
			for (int ny = -1; ny <= 1; ++ny) {
				for (int nx = -1; nx <= 1; ++nx) {
					if (nx == 0 && ny == 0)
						continue;
					if (!isWalkableCryptMega(dungeon[pillar.x + nx][pillar.y + ny]))
						seedChokedDoorway = true;
				}
			}

			// Verify framing pillar world footprint never overlaps the 7x7 pentagram box around Andariel.
			const Point pillarWorld = pillar.megaToWorld();
			for (int wy = 0; wy < 2; ++wy) {
				for (int wx = 0; wx < 2; ++wx) {
					const Point pw = pillarWorld + Displacement { wx, wy };
					EXPECT_FALSE(std::abs(pw.x - andarielPos.x) <= 3 && std::abs(pw.y - andarielPos.y) <= 3)
					    << "Sanctuary framing pillar collided with 7x7 pentagram box on seed=" << seed;
				}
			}
		}
		if (seedFramingPillars == 4) {
			++symmetric4PillarCount;
		} else {
			++asymmetricPillarCount;
		}
		EXPECT_EQ(seedFramingPillars, 4)
		    << "Expected 4 symmetric framing pillars in Sanctuary chamber (got " << seedFramingPillars << ") on seed=" << seed;
		if (seedChokedDoorway)
			++chokedDoorwayCount;
		EXPECT_FALSE(seedChokedDoorway) << "Sanctuary framing pillar choked a doorway on seed=" << seed;

		int oct37Visible = 0;
		bool box7Clear = true;
		bool overlapsStair = false;

		for (int dy = -3; dy <= 3; ++dy) {
			for (int dx = -3; dx <= 3; ++dx) {
				const Point pt = andarielPos + Displacement { dx, dy };
				const bool walkable = InDungeonBounds(pt) && dPiece[pt.x][pt.y] != 0 && !TileHasAny(dPiece[pt.x][pt.y], TileProperties::Solid);
				const bool stair = InDungeonBounds(pt) && isStairTile(pt);

				if (stair)
					overlapsStair = true;
				if (!walkable || stair)
					box7Clear = false;
				if (std::abs(dx) + std::abs(dy) <= 4 && walkable)
					++oct37Visible;
			}
		}

		for (const Point &cPos : corpses) {
			ASSERT_FALSE(isStairTile(cPos)) << "Corpse overlapped staircase on seed=" << seed;
			const int dist = std::max(std::abs(cPos.x - andarielPos.x), std::abs(cPos.y - andarielPos.y));
			EXPECT_GE(dist, 2);
			EXPECT_LE(dist, 3);
		}

		if (oct37Visible == 37)
			++full37Count;
		if (box7Clear)
			++box7Count;
		if (overlapsStair)
			++stairOverlapCount;

		EXPECT_EQ(oct37Visible, 37) << "Pentagram clipped on seed=" << seed;
		EXPECT_TRUE(box7Clear) << "Andariel lacked 7x7 pentagram clearance on seed=" << seed;
		EXPECT_FALSE(overlapsStair) << "Pentagram/corpse 7x7 overlapped stairs on seed=" << seed;

		// Deterministic MP lockstep parity across ENTRY_MAIN / ENTRY_PREV / ENTRY_TWARPDN.
		if (i < 32U) {
			for (lvl_entry altEntry : { ENTRY_PREV, ENTRY_TWARPDN }) {
				const SweepResult altRun = runCrypt4Spawn(altEntry);
				EXPECT_EQ(mainRun.dungeonCopy, altRun.dungeonCopy)
				    << "MP/entry parity diverged in dungeon[][] for entry=" << static_cast<int>(altEntry) << " seed=" << seed;
				EXPECT_EQ(mainRun.sanctuaryMega.position, altRun.sanctuaryMega.position);
				EXPECT_EQ(mainRun.sanctuaryMega.size, altRun.sanctuaryMega.size);
				EXPECT_EQ(mainRun.sanctuaryBounds.position, altRun.sanctuaryBounds.position);
				EXPECT_EQ(mainRun.sanctuaryBounds.size, altRun.sanctuaryBounds.size);
				EXPECT_EQ(mainRun.sanctuaryCenter, altRun.sanctuaryCenter);
				EXPECT_EQ(andarielPos, altRun.andarielPos)
				    << "MP/entry parity diverged for Andariel on entry=" << static_cast<int>(altEntry) << " seed=" << seed;
				EXPECT_EQ(corpses, altRun.corpses)
				    << "MP/entry parity diverged for corpses on entry=" << static_cast<int>(altEntry) << " seed=" << seed;
			}
		}
	}

	std::printf("[ANDARIEL_SANCTUARY_SWEEP] seeds=%u | 37/37=%d (%.1f%%) | 7x7=%d (%.1f%%) | objOverlaps=%d | stairOverlaps=%d | chokedDoorways=%d | inSanctuary=%d (%.1f%%) | exactCenter=%d (%.1f%%) | sym4Pillars=%d | asymPillars=%d | framingPillars=%d\n",
	    kNumSeeds,
	    full37Count, 100.0 * full37Count / kNumSeeds,
	    box7Count, 100.0 * box7Count / kNumSeeds,
	    pentagramObjectOverlapCount,
	    stairOverlapCount,
	    chokedDoorwayCount,
	    inSanctuaryCount, 100.0 * inSanctuaryCount / kNumSeeds,
	    exactCenterAnchorCount, 100.0 * exactCenterAnchorCount / kNumSeeds,
	    symmetric4PillarCount,
	    asymmetricPillarCount,
	    totalFramingPillars);

	EXPECT_EQ(full37Count, static_cast<int>(kNumSeeds));
	EXPECT_EQ(box7Count, static_cast<int>(kNumSeeds));
	EXPECT_EQ(pentagramObjectOverlapCount, 0);
	EXPECT_EQ(stairOverlapCount, 0);
	EXPECT_EQ(chokedDoorwayCount, 0);
	EXPECT_EQ(inSanctuaryCount, static_cast<int>(kNumSeeds));
	EXPECT_EQ(exactCenterAnchorCount, static_cast<int>(kNumSeeds));
	EXPECT_EQ(symmetric4PillarCount, static_cast<int>(kNumSeeds));
	EXPECT_EQ(asymmetricPillarCount, 0);
	EXPECT_EQ(totalFramingPillars, static_cast<int>(kNumSeeds * 4U));
}

TEST_F(AndarielCrypt4Test, Crypt4MalakorGuardStatsTRNAndGreenFire)
{
	// 1. Verify frozen MonstersData[MT_BALROG] static fields remain untouched.
	EXPECT_EQ(NUM_MTYPES, 138);
	const MonsterData &balrogStatic = MonstersData[MT_BALROG];
	EXPECT_EQ(balrogStatic.hitPointsMinimum, 180);
	EXPECT_EQ(balrogStatic.hitPointsMaximum, 200);
	EXPECT_EQ(balrogStatic.armorClass, 75);
	EXPECT_EQ(balrogStatic.minDamage, 22);
	EXPECT_EQ(balrogStatic.maxDamage, 30);
	EXPECT_EQ(balrogStatic.exp, 3643);

	// 2. Verify GetObsidianBalrogTRN() is 256 bytes, identity 0..127, baked +3 shade full-contrast
	// volcanic obsidian (PAL16_GRAY+7..+14 + PAL16_BLUE+15 near-black shadow floor) for direct ClxDrawTRN.
	const uint8_t *obsidianTrn = GetObsidianBalrogTRN();
	ASSERT_NE(obsidianTrn, nullptr);
	EXPECT_EQ(obsidianTrn[0], 0);
	EXPECT_EQ(obsidianTrn[255], 0);
	for (size_t i = 1; i < 255; ++i) {
		EXPECT_NE(obsidianTrn[i], 0) << "Malakor TRN mapped visible palette index " << i << " to transparent 0";
		EXPECT_NE(obsidianTrn[i], 255) << "Malakor TRN mapped visible palette index " << i << " to 255";
	}
	for (size_t i = 0; i < 128; ++i) {
		EXPECT_EQ(obsidianTrn[i], static_cast<uint8_t>(i));
	}
	constexpr uint8_t kObsidianDeepBlack = PAL16_BLUE + 15;
	auto isDarkObsidianStep = [](uint8_t v, uint8_t minGrayOffset) {
		return v == kObsidianDeepBlack || (v >= PAL16_GRAY + minGrayOffset && v <= PAL16_GRAY + 14);
	};
	for (size_t i = PAL16_RED; i < PAL16_RED + 16; ++i) {
		EXPECT_TRUE(isDarkObsidianStep(obsidianTrn[i], 7));
	}
	// Verify baked +3 curve: crisp rim (+7), dark obsidian midtone (+13), near-black shadow (PAL16_BLUE+15).
	EXPECT_EQ(obsidianTrn[PAL16_RED + 0], PAL16_GRAY + 7);
	EXPECT_EQ(obsidianTrn[PAL16_RED + 8], PAL16_GRAY + 13);
	EXPECT_EQ(obsidianTrn[PAL16_RED + 15], kObsidianDeepBlack);
	for (size_t i = PAL16_ORANGE; i < PAL16_ORANGE + 16; ++i) {
		EXPECT_TRUE(isDarkObsidianStep(obsidianTrn[i], 8));
	}
	for (size_t i = PAL16_YELLOW; i < PAL16_YELLOW + 16; ++i) {
		EXPECT_TRUE(isDarkObsidianStep(obsidianTrn[i], 4));
	}

	// 3. Verify Malakor spawns on all 4 difficulties with Hell-tier Sir Gorash equivalent runtime stats.
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;
	gbIsMultiplayer = true;

	struct ExpectedMalakor {
		_difficulty diff;
		const char *name;
		int expectedHp;
		uint16_t expectedMinDmg;
		uint16_t expectedMaxDmg;
		uint16_t expectedAc;
		unsigned int expectedLevel;
	};
	constexpr std::array<ExpectedMalakor, 4> kExpected = { {
	    { DIFF_NORMAL, "Normal", 1100, 26, 44, 85, 31U },
	    { DIFF_NIGHTMARE, "Nightmare", 3400, 56, 92, 135, 46U },
	    { DIFF_HELL, "Hell", 4600, 110, 182, 165, 61U },
	    { DIFF_TORMENT, "Torment", 5980, 143, 236, 214, 79U },
	} };

	for (const ExpectedMalakor &exp : kExpected) {
		sgGameInitInfo.nDifficulty = exp.diff;
		InitQuests();
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dItem, 0, sizeof(dItem));
		std::memset(dFlags, 0, sizeof(dFlags));
		CreateL5Dungeon(424242U, ENTRY_MAIN);
		InitCryptTriggers();
		SetRndSeed(424242);
		InitObjects();
		InitLevelMonsters();
		GetLevelMTypes();

		bool hasBalrogUniqueType = false;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == MT_BALROG) {
				EXPECT_NE(LevelMonsterTypes[i].placeFlags & PLACE_UNIQUE, 0);
				EXPECT_EQ(LevelMonsterTypes[i].placeFlags & PLACE_SCATTER, 0);
				hasBalrogUniqueType = true;
			}
		}
		EXPECT_TRUE(hasBalrogUniqueType) << "MT_BALROG must load as PLACE_UNIQUE on Crypt 4 (" << exp.name << ")";

		InitMonsters();

		int guardCount = 0;
		const Monster *malakor = nullptr;
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const Monster &m = Monsters[ActiveMonsters[i]];
			if (m.isObsidianBalrogGuard()) {
				++guardCount;
				malakor = &m;
			}
		}
		EXPECT_EQ(guardCount, 1) << "Expected exactly 1 Malakor on " << exp.name;
		ASSERT_NE(malakor, nullptr);
		EXPECT_EQ(malakor->name(), "Malakor");
		EXPECT_EQ(malakor->type().type, MT_BALROG);
		EXPECT_EQ(malakor->ai, MonsterAIID::Mega);
		EXPECT_EQ(malakor->maxHitPoints >> 6, exp.expectedHp) << "HP mismatch on " << exp.name;
		EXPECT_EQ(malakor->minDamage, exp.expectedMinDmg) << "MinDmg mismatch on " << exp.name;
		EXPECT_EQ(malakor->maxDamage, exp.expectedMaxDmg) << "MaxDmg mismatch on " << exp.name;
		EXPECT_EQ(malakor->armorClass, exp.expectedAc) << "AC mismatch on " << exp.name;
		EXPECT_EQ(malakor->level(exp.diff), exp.expectedLevel) << "Level mismatch on " << exp.name;
		EXPECT_EQ(malakor->resistance, IMMUNE_FIRE | RESIST_MAGIC | RESIST_LIGHTNING);
		ASSERT_NE(malakor->uniqueMonsterTRN, nullptr);
		EXPECT_EQ(std::memcmp(malakor->uniqueMonsterTRN.get(), obsidianTrn, 256), 0);

		// 4. Verify Malakor's Inferno flame missile gets render-time green palette tint (isGreenFlame == true).
		InitMissiles();
		Missile *greenFlame = AddMissile(malakor->position.tile, malakor->position.tile + Displacement { 1, 0 }, Direction::South, MissileID::Inferno, TARGET_PLAYERS, static_cast<int>(malakor->getId()), 0, 0);
		ASSERT_NE(greenFlame, nullptr);
		EXPECT_TRUE(greenFlame->isGreenFlame);
		EXPECT_FALSE(greenFlame->isAcidFireWall);
		EXPECT_GE(greenFlame->_midam, static_cast<int>(exp.expectedMinDmg));
		EXPECT_LE(greenFlame->_midam, static_cast<int>(exp.expectedMaxDmg));

		// 5. Verify Malakor resolves to unique gold name color in the monster health bar (matching unique bosses).
		EXPECT_EQ(GetMonsterHealthBarNameColor(*malakor), UiFlags::ColorWhitegold);
		Monster normalMob {};
		normalMob.uniqueType = UniqueMonsterType::None;
		normalMob.leader = Monster::NoLeader;
		normalMob.flags = 0;
		EXPECT_EQ(GetMonsterHealthBarNameColor(normalMob), UiFlags::ColorWhite);
	}

	// 6. Verify Andariel's Quest Log entry resolves to gold (UiFlags::ColorWhitegold) both active and completed.
	EXPECT_EQ(GetQuestLogEntryColor(Q_NAKRUL, false), UiFlags::ColorWhitegold);
	EXPECT_EQ(GetQuestLogEntryColor(Q_NAKRUL, true), UiFlags::ColorWhitegold);
	EXPECT_EQ(GetQuestLogEntryColor(Q_DIABLO, true), UiFlags::ColorWhitegold);
	EXPECT_EQ(GetQuestLogEntryColor(Q_BETRAYER, true), UiFlags::ColorWhitegold);
	EXPECT_EQ(GetQuestLogEntryColor(Q_BUTCHER, false), UiFlags::ColorWhite);
}

TEST_F(AndarielCrypt4Test, Crypt4MalakorGuard256SeedSweepAndAggroSeparation)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	gbIsMultiplayer = true;
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	auto isWalkableCryptMega = [](uint16_t id) -> bool {
		if (id == 13 || (id >= 45 && id <= 68) || (id >= 97 && id <= 101)
		    || id == 124 || id == 141 || id == 158
		    || (id >= 163 && id <= 166) || id == 172
		    || (id >= 189 && id <= 191) || (id >= 193 && id <= 198)
		    || (id >= 203 && id <= 217)) {
			return true;
		}
		return false;
	};
	for (int i = 0; i < 217; ++i) {
		const uint16_t megaId = static_cast<uint16_t>(i + 1);
		const uint16_t sub = isWalkableCryptMega(megaId) ? 1U : 2U;
		pMegaTiles[i] = { sub, sub, sub, sub };
	}
	pMegaTiles[56 - 1] = { 157, 1, 1, 1 };
	pMegaTiles[46 - 1] = { 125, 1, 1, 1 };
	pMegaTiles[64 - 1] = { 183, 1, 1, 1 };

	auto isStairTile = [](Point pt) -> bool {
		const uint16_t piece = dPiece[pt.x][pt.y];
		if (piece == 125 || piece == 157 || piece == 183)
			return true;
		if (pt.x >= 16 && pt.y >= 16) {
			const int mx = (pt.x - 16) / 2;
			const int my = (pt.y - 16) / 2;
			if (mx >= 0 && mx < DMAXX && my >= 0 && my < DMAXY) {
				if (dungeon[mx][my] >= 45 && dungeon[mx][my] <= 68)
					return true;
			}
		}
		auto inBox = [&](Point st) {
			if (st.x < 0 || st.y < 0)
				return false;
			const Point o = st.megaToWorld();
			return pt.x >= o.x && pt.x < o.x + 8 && pt.y >= o.y && pt.y < o.y + 10;
		};
		return inBox(CryptUpStairsMegaPos) || inBox(CryptDownStairsMegaPos);
	};

	constexpr uint32_t kNumSeeds = 256;
	int spawnedCount = 0;
	int inSanctuaryCount = 0;
	int reachableCount = 0;
	int pentagramOverlaps = 0;
	int stairOverlaps = 0;
	int objectOverlaps = 0;
	std::vector<int> chebDists;
	chebDists.reserve(kNumSeeds);

	for (uint32_t i = 0; i < kNumSeeds; ++i) {
		const uint32_t seed = 0x13579BDFU + (24U * 10007U + i) * 0x9E3779B9U;

		auto runCrypt4 = [&](lvl_entry entry) -> std::tuple<Point, Point, size_t> {
			InitQuests();
			std::memset(dMonster, 0, sizeof(dMonster));
			std::memset(dPlayer, 0, sizeof(dPlayer));
			std::memset(dObject, 0, sizeof(dObject));
			std::memset(dItem, 0, sizeof(dItem));
			std::memset(dFlags, 0, sizeof(dFlags));
			CreateL5Dungeon(seed, entry);
			InitCryptTriggers();

			SetRndSeed(static_cast<int32_t>(seed));
			InitObjects();
			InitLevelMonsters();
			GetLevelMTypes();
			InitMonsters();

			Point andarielPos { -1, -1 };
			Point malakorPos { -1, -1 };
			size_t malakorSlot = MaxMonsters;
			for (size_t m = 0; m < ActiveMonsterCount; ++m) {
				const Monster &mon = Monsters[ActiveMonsters[m]];
				if (mon.uniqueType == UniqueMonsterType::Andariel) {
					andarielPos = mon.position.tile;
				} else if (mon.isObsidianBalrogGuard()) {
					malakorPos = mon.position.tile;
					malakorSlot = m;
				}
			}
			return { andarielPos, malakorPos, malakorSlot };
		};

		const auto [andarielPos, malakorPos, malakorSlot] = runCrypt4(ENTRY_MAIN);
		ASSERT_TRUE(InDungeonBounds(andarielPos)) << "Andariel missing on seed=" << seed;
		ASSERT_TRUE(InDungeonBounds(malakorPos)) << "Malakor missing on seed=" << seed;
		++spawnedCount;

		// Spawned in PlaceQuestMonsters() before general floor scatter (right after golems + Andariel).
		EXPECT_LT(malakorSlot, 10U) << "Malakor must spawn before floor scatter on seed=" << seed;

		const bool inSanctuary = AndarielSanctuaryWorldBounds.contains(malakorPos);
		if (inSanctuary)
			++inSanctuaryCount;
		EXPECT_TRUE(inSanctuary) << "Malakor spawned outside Sanctuary chamber on seed=" << seed;

		// Verify BFS walkable reachability between Andariel and Malakor (never trapped in sealed pocket).
		std::array<std::array<uint8_t, MAXDUNY>, MAXDUNX> visited {};
		std::vector<Point> bfsQueue;
		bfsQueue.push_back(andarielPos);
		visited[andarielPos.x][andarielPos.y] = 1;
		bool malakorReachable = false;
		for (size_t qi = 0; qi < bfsQueue.size(); ++qi) {
			const Point cur = bfsQueue[qi];
			if (cur == malakorPos) {
				malakorReachable = true;
				break;
			}
			constexpr std::array<Displacement, 4> kDirs = { { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } } };
			for (const Displacement &d : kDirs) {
				const Point nxt = cur + d;
				if (!InDungeonBounds(nxt) || visited[nxt.x][nxt.y] != 0)
					continue;
				if (dPiece[nxt.x][nxt.y] == 0 || TileHasAny(dPiece[nxt.x][nxt.y], TileProperties::Solid))
					continue;
				visited[nxt.x][nxt.y] = 1;
				bfsQueue.push_back(nxt);
			}
		}
		if (malakorReachable)
			++reachableCount;
		EXPECT_TRUE(malakorReachable) << "Malakor trapped/unreachable from Andariel on seed=" << seed;

		const int chebDist = std::max(std::abs(malakorPos.x - andarielPos.x), std::abs(malakorPos.y - andarielPos.y));
		chebDists.push_back(chebDist);

		if (chebDist <= 3)
			++pentagramOverlaps;
		if (isStairTile(malakorPos))
			++stairOverlaps;
		if (dObject[malakorPos.x][malakorPos.y] != 0)
			++objectOverlaps;
		for (int t = 0; t < numtrigs; ++t) {
			const int trigDist = std::max(std::abs(malakorPos.x - trigs[t].position.x), std::abs(malakorPos.y - trigs[t].position.y));
			EXPECT_GT(trigDist, 1) << "Malakor overlapped trigger on seed=" << seed;
		}

		EXPECT_GE(chebDist, 4) << "Malakor overlapped 7x7 pentagram on seed=" << seed;
		EXPECT_FALSE(isStairTile(malakorPos)) << "Malakor overlapped stairs on seed=" << seed;
		EXPECT_EQ(dObject[malakorPos.x][malakorPos.y], 0) << "Malakor overlapped object on seed=" << seed;
		EXPECT_FALSE(TileHasAny(dPiece[malakorPos.x][malakorPos.y], TileProperties::Solid))
		    << "Malakor spawned on solid tile on seed=" << seed;

		// Bit-identical MP lockstep & entry-independence check across first 32 seeds.
		if (i < 32U) {
			for (lvl_entry altEntry : { ENTRY_PREV, ENTRY_TWARPDN }) {
				const auto [andB, malB, slotB] = runCrypt4(altEntry);
				EXPECT_EQ(andarielPos, andB) << "Andariel MP parity diverged on seed=" << seed;
				EXPECT_EQ(malakorPos, malB) << "Malakor MP parity diverged on seed=" << seed;
				EXPECT_EQ(malakorSlot, slotB) << "Malakor slot parity diverged on seed=" << seed;
			}
		}
	}

	std::sort(chebDists.begin(), chebDists.end());
	const int minDist = chebDists.front();
	const int medianDist = chebDists[chebDists.size() / 2];
	const int maxDist = chebDists.back();

	std::printf("[MALAKOR_GUARD_SWEEP] seeds=%u | spawned=%d (%.1f%%) | inSanctuary=%d (%.1f%%) | reachable=%d (%.1f%%) | minCheb=%d | medianCheb=%d | maxCheb=%d | pentagramOverlaps=%d | stairOverlaps=%d | objOverlaps=%d\n",
	    kNumSeeds,
	    spawnedCount, 100.0 * spawnedCount / kNumSeeds,
	    inSanctuaryCount, 100.0 * inSanctuaryCount / kNumSeeds,
	    reachableCount, 100.0 * reachableCount / kNumSeeds,
	    minDist, medianDist, maxDist,
	    pentagramOverlaps, stairOverlaps, objectOverlaps);

	EXPECT_EQ(spawnedCount, static_cast<int>(kNumSeeds));
	EXPECT_EQ(inSanctuaryCount, static_cast<int>(kNumSeeds));
	EXPECT_EQ(reachableCount, static_cast<int>(kNumSeeds));
	EXPECT_GE(minDist, 4);
	EXPECT_EQ(pentagramOverlaps, 0);
	EXPECT_EQ(stairOverlaps, 0);
	EXPECT_EQ(objectOverlaps, 0);
}

TEST_F(AndarielCrypt4Test, Crypt4MalakorAndPentagramCenterMatrixAndAsciiProof)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	// Configure realistic Hellfire Crypt l5.til/l5.sol micro-tile solidity:
	// - Floor/shadow/stair tiles: all 4 micro-tiles walkable (1)
	// - Pillar mega-tiles (15..17, 126..128, 143..145, 160..162, 167..171, 192): solid column on micro1 (+0,+0) = 2, others walkable (1)
	// - VWall tiles (1, 3, 6, 7, 18, 25, 29, 30, ...): solid on left edge micro1,micro3 (2,1,2,1)
	// - HWall tiles (2, 19, 26, 31, ...): solid on top edge micro1,micro2 (2,2,1,1)
	// - Corner tiles (4, 10, ...): solid on micro1,micro2,micro3 (2,2,2,1)
	// - Dirt/void/other solid tiles: all 4 micro-tiles solid (2,2,2,2)
	auto isWalkableCryptMega = [](uint16_t id) -> bool {
		return id == 13 || (id >= 45 && id <= 68) || (id >= 97 && id <= 101)
		    || id == 124 || id == 141 || id == 158
		    || (id >= 163 && id <= 166) || id == 172
		    || (id >= 189 && id <= 191) || (id >= 193 && id <= 198)
		    || (id >= 203 && id <= 217);
	};
	auto isPillarCryptMega = [](uint16_t id) -> bool {
		return id == 15 || id == 16 || id == 17
		    || (id >= 126 && id <= 128)
		    || (id >= 143 && id <= 145)
		    || (id >= 160 && id <= 162)
		    || (id >= 167 && id <= 171)
		    || id == 192;
	};
	auto isVWallCryptMega = [](uint16_t id) -> bool {
		return id == 1 || id == 6 || id == 11 || id == 18 || id == 25 || id == 29 || id == 30
		    || (id >= 69 && id <= 75) || (id >= 86 && id <= 89) || id == 112 || id == 129 || id == 146 || id == 176;
	};
	auto isHWallCryptMega = [](uint16_t id) -> bool {
		return id == 2 || id == 7 || id == 12 || id == 19 || id == 26 || id == 31
		    || (id >= 76 && id <= 85) || (id >= 90 && id <= 93) || id == 113 || id == 130 || id == 147 || id == 179;
	};
	for (int i = 0; i < 217; ++i) {
		const uint16_t megaId = static_cast<uint16_t>(i + 1);
		if (isWalkableCryptMega(megaId)) {
			pMegaTiles[i] = { 1, 1, 1, 1 };
		} else if (isPillarCryptMega(megaId)) {
			pMegaTiles[i] = { 2, 1, 1, 1 };
		} else if (isVWallCryptMega(megaId)) {
			pMegaTiles[i] = { 2, 1, 2, 1 };
		} else if (isHWallCryptMega(megaId)) {
			pMegaTiles[i] = { 2, 2, 1, 1 };
		} else if (megaId == 4 || megaId == 10 || megaId == 3 || megaId == 28) {
			pMegaTiles[i] = { 2, 2, 2, 1 };
		} else {
			pMegaTiles[i] = { 2, 2, 2, 2 };
		}
	}
	pMegaTiles[56 - 1] = { 157, 1, 1, 1 };
	pMegaTiles[46 - 1] = { 125, 1, 1, 1 };
	pMegaTiles[64 - 1] = { 183, 1, 1, 1 };

	// Audit Malakor TRN: zero indices in 1..254 may map to 0 (transparent) or 255.
	const uint8_t *obsidianTrn = GetObsidianBalrogTRN();
	ASSERT_NE(obsidianTrn, nullptr);
	for (size_t idx = 1; idx < 255; ++idx) {
		ASSERT_NE(obsidianTrn[idx], 0) << "TRN[" << idx << "] mapped to transparent 0";
		ASSERT_NE(obsidianTrn[idx], 255) << "TRN[" << idx << "] mapped to 255";
	}

	constexpr std::array<bool, 2> kModes = { false, true }; // SP, MP
	constexpr std::array<_difficulty, 4> kDiffs = { DIFF_NORMAL, DIFF_NIGHTMARE, DIFF_HELL, DIFF_TORMENT };
	constexpr std::array<uint32_t, 4> kSeeds = {
		0x13579BDFU + (24U * 10007U + 0U) * 0x9E3779B9U,
		0x13579BDFU + (24U * 10007U + 1U) * 0x9E3779B9U,
		0x13579BDFU + (24U * 10007U + 2U) * 0x9E3779B9U,
		0x13579BDFU + (24U * 10007U + 5U) * 0x9E3779B9U,
	};

	int totalMatrixRuns = 0;
	int totalMatrixPasses = 0;

	for (bool isMp : kModes) {
		for (_difficulty diff : kDiffs) {
			gbIsMultiplayer = isMp;
			sgGameInitInfo.nDifficulty = diff;
			int cellPass = 0;

			for (uint32_t seed : kSeeds) {
				++totalMatrixRuns;
				InitQuests();
				std::memset(dMonster, 0, sizeof(dMonster));
				std::memset(dPlayer, 0, sizeof(dPlayer));
				std::memset(dObject, 0, sizeof(dObject));
				std::memset(dItem, 0, sizeof(dItem));
				std::memset(dFlags, 0, sizeof(dFlags));
				CreateL5Dungeon(seed, ENTRY_MAIN);
				InitCryptTriggers();
				SetRndSeed(static_cast<int32_t>(seed));
				InitObjects();
				InitLevelMonsters();
				GetLevelMTypes();
				InitGolems();
				InitMonsters();

				const Monster *andariel = nullptr;
				const Monster *malakor = nullptr;
				for (size_t m = 0; m < ActiveMonsterCount; ++m) {
					const Monster &mon = Monsters[ActiveMonsters[m]];
					if (mon.uniqueType == UniqueMonsterType::Andariel)
						andariel = &mon;
					else if (mon.isObsidianBalrogGuard())
						malakor = &mon;
				}
				ASSERT_NE(andariel, nullptr) << "Andariel missing mp=" << isMp << " diff=" << static_cast<int>(diff) << " seed=" << seed;
				ASSERT_NE(malakor, nullptr) << "Malakor missing mp=" << isMp << " diff=" << static_cast<int>(diff) << " seed=" << seed;

				EXPECT_FALSE(malakor->isInvalid);
				EXPECT_GT(malakor->hitPoints, 0);
				EXPECT_EQ(malakor->mode, MonsterMode::Stand);
				EXPECT_NE(dMonster[malakor->position.tile.x][malakor->position.tile.y], 0);
				EXPECT_FALSE(TileHasAny(dPiece[malakor->position.tile.x][malakor->position.tile.y], TileProperties::Solid));
				EXPECT_EQ(dObject[malakor->position.tile.x][malakor->position.tile.y], 0);
				EXPECT_TRUE(AndarielSanctuaryWorldBounds.contains(malakor->position.tile))
				    << "Malakor outside Sanctuary mp=" << isMp << " diff=" << static_cast<int>(diff) << " seed=" << seed;

				// Compute actual solid micro-tile coordinates of the 4 placed Sanctuary framing pillars.
				const Point chamberOrigin = AndarielSanctuaryMegaRect.position - Displacement { 1, 1 };
				constexpr std::array<Displacement, 4> kFramingOffsets = { { { 3, 3 }, { 8, 3 }, { 3, 8 }, { 8, 8 } } };
				std::array<Point, 4> solidPillars {};
				int sumPX = 0;
				int sumPY = 0;
				for (size_t pIdx = 0; pIdx < 4; ++pIdx) {
					const Point pm = chamberOrigin + kFramingOffsets[pIdx];
					ASSERT_TRUE(isPillarCryptMega(dungeon[pm.x][pm.y]));
					const Point pw = pm.megaToWorld();
					int foundSolid = 0;
					for (int dy = 0; dy < 2; ++dy) {
						for (int dx = 0; dx < 2; ++dx) {
							const Point pt = pw + Displacement { dx, dy };
							if (TileHasAny(dPiece[pt.x][pt.y], TileProperties::Solid)) {
								solidPillars[pIdx] = pt;
								++foundSolid;
							}
						}
					}
					ASSERT_EQ(foundSolid, 1) << "Expected single solid micro-tile per Crypt pillar";
					sumPX += solidPillars[pIdx].x;
					sumPY += solidPillars[pIdx].y;
				}
				const Point pillarMidpoint { sumPX / 4, sumPY / 4 };
				const Point pentCenter = GetAndarielPentagramCenter();
				EXPECT_EQ(pentCenter, andariel->position.tile);
				EXPECT_EQ(pentCenter, AndarielSanctuaryWorldCenter);
				EXPECT_EQ(pentCenter, pillarMidpoint);
				EXPECT_LE(std::abs(pentCenter.x - pillarMidpoint.x), 1);
				EXPECT_LE(std::abs(pentCenter.y - pillarMidpoint.y), 1);

				// Verify exact symmetric walkable clearance between 7x7 pentagram [c-3..c+3] and all 4 pillars.
				const int gapW = (pentCenter.x - 3) - solidPillars[0].x - 1;
				const int gapE = solidPillars[1].x - (pentCenter.x + 3) - 1;
				const int gapN = (pentCenter.y - 3) - solidPillars[0].y - 1;
				const int gapS = solidPillars[2].y - (pentCenter.y + 3) - 1;
				EXPECT_EQ(gapW, 1);
				EXPECT_EQ(gapE, 1);
				EXPECT_EQ(gapN, 1);
				EXPECT_EQ(gapS, 1);

				// Verify Malakor is outside the 7x7 pentagram and not on any pillar tile.
				const int malCheb = std::max(
				    std::abs(malakor->position.tile.x - pentCenter.x),
				    std::abs(malakor->position.tile.y - pentCenter.y));
				EXPECT_GE(malCheb, 4);
				for (const Point &sp : solidPillars) {
					EXPECT_NE(malakor->position.tile, sp);
				}

				++cellPass;
				++totalMatrixPasses;

				// Print real micro-tile ASCII maps of the generated Sanctuary chamber for 3 distinct seeds
				// on SP Normal (the live-reported mode/difficulty).
				if (!isMp && diff == DIFF_NORMAL && cellPass <= 3) {
					const Point wallStart = chamberOrigin.megaToWorld();
					const int minX = wallStart.x;
					const int maxX = wallStart.x + 22;
					const int minY = wallStart.y;
					const int maxY = wallStart.y + 22;
					std::printf("\n[SANCTUARY_ASCII_PROOF seed=%u mode=SP diff=Normal] center=(%d,%d) pillarMid=(%d,%d) gaps(N=%d,S=%d,W=%d,E=%d) A=(%d,%d) M=(%d,%d)\n",
					    seed, pentCenter.x, pentCenter.y, pillarMidpoint.x, pillarMidpoint.y,
					    gapN, gapS, gapW, gapE,
					    andariel->position.tile.x, andariel->position.tile.y,
					    malakor->position.tile.x, malakor->position.tile.y);
					for (int y = minY; y <= maxY; ++y) {
						std::printf("y=%02d ", y);
						for (int x = minX; x <= maxX; ++x) {
							const Point pt { x, y };
							const bool isSolid = dPiece[x][y] == 0 || TileHasAny(dPiece[x][y], TileProperties::Solid);
							bool isPillarTile = false;
							for (const Point &sp : solidPillars) {
								if (pt == sp)
									isPillarTile = true;
							}
							const bool isPentagram = std::abs(x - pentCenter.x) <= 3 && std::abs(y - pentCenter.y) <= 3;
							char ch = isSolid ? '#' : '.';
							if (isPentagram && !isSolid)
								ch = '*';
							if (dObject[x][y] != 0)
								ch = 'O';
							if (isPillarTile)
								ch = 'P';
							if (pt == malakor->position.tile)
								ch = 'M';
							if (pt == andariel->position.tile)
								ch = 'A';
							std::putchar(ch);
						}
						std::putchar('\n');
					}
				}
			}
			std::printf("[MATRIX_CELL] mode=%s diff=%d passed=%d/%zu\n",
			    isMp ? "MP" : "SP", static_cast<int>(diff), cellPass, kSeeds.size());
		}
	}

	// Also verify Diablo-classic (gbIsHellfire == false) SP + MP Normal still spawns Malakor cleanly.
	gbIsHellfire = false;
	for (bool isMp : kModes) {
		gbIsMultiplayer = isMp;
		sgGameInitInfo.nDifficulty = DIFF_NORMAL;
		InitQuests();
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dItem, 0, sizeof(dItem));
		std::memset(dFlags, 0, sizeof(dFlags));
		CreateL5Dungeon(kSeeds[0], ENTRY_MAIN);
		InitCryptTriggers();
		SetRndSeed(static_cast<int32_t>(kSeeds[0]));
		InitObjects();
		InitLevelMonsters();
		GetLevelMTypes();
		InitGolems();
		InitMonsters();

		bool foundMalakor = false;
		for (size_t m = 0; m < ActiveMonsterCount; ++m) {
			const Monster &mon = Monsters[ActiveMonsters[m]];
			if (mon.isObsidianBalrogGuard()) {
				foundMalakor = true;
				EXPECT_GT(mon.hitPoints, 0);
				EXPECT_TRUE(AndarielSanctuaryWorldBounds.contains(mon.position.tile));
			}
		}
		EXPECT_TRUE(foundMalakor) << "Malakor missing with gbIsHellfire=false mp=" << isMp;
	}
	gbIsHellfire = true;

	EXPECT_EQ(totalMatrixPasses, totalMatrixRuns);
}

TEST_F(AndarielCrypt4Test, Crypt4SanctuaryCleanupAndTrioSpawn256Seeds)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	auto isWalkableCryptMega = [](uint16_t id) -> bool {
		return id == 13 || (id >= 45 && id <= 68) || (id >= 97 && id <= 101)
		    || id == 124 || id == 141 || id == 158
		    || (id >= 163 && id <= 166) || id == 172
		    || (id >= 189 && id <= 191) || (id >= 193 && id <= 198)
		    || (id >= 203 && id <= 217);
	};
	auto isPillarCryptMega = [](uint16_t id) -> bool {
		return id == 15 || id == 16 || id == 17
		    || (id >= 126 && id <= 128)
		    || (id >= 143 && id <= 145)
		    || (id >= 160 && id <= 162)
		    || (id >= 167 && id <= 171)
		    || id == 192;
	};
	auto isVWallCryptMega = [](uint16_t id) -> bool {
		return id == 1 || id == 6 || id == 11 || id == 18 || id == 25 || id == 29 || id == 30
		    || (id >= 69 && id <= 75) || (id >= 86 && id <= 89) || id == 112 || id == 129 || id == 146 || id == 176;
	};
	auto isHWallCryptMega = [](uint16_t id) -> bool {
		return id == 2 || id == 7 || id == 12 || id == 19 || id == 26 || id == 31
		    || (id >= 76 && id <= 85) || (id >= 90 && id <= 93) || id == 113 || id == 130 || id == 147 || id == 179;
	};
	for (int i = 0; i < 217; ++i) {
		const uint16_t megaId = static_cast<uint16_t>(i + 1);
		if (isWalkableCryptMega(megaId)) {
			pMegaTiles[i] = { 1, 1, 1, 1 };
		} else if (isPillarCryptMega(megaId)) {
			pMegaTiles[i] = { 2, 1, 1, 1 };
		} else if (isVWallCryptMega(megaId)) {
			pMegaTiles[i] = { 2, 1, 2, 1 };
		} else if (isHWallCryptMega(megaId)) {
			pMegaTiles[i] = { 2, 2, 1, 1 };
		} else if (megaId == 4 || megaId == 10 || megaId == 3 || megaId == 28) {
			pMegaTiles[i] = { 2, 2, 2, 1 };
		} else {
			pMegaTiles[i] = { 2, 2, 2, 2 };
		}
	}
	pMegaTiles[56 - 1] = { 157, 1, 1, 1 };
	pMegaTiles[46 - 1] = { 125, 1, 1, 1 };
	pMegaTiles[64 - 1] = { 183, 1, 1, 1 };

	auto isInPaddedSanctuary = [](Point pt) -> bool {
		constexpr int kPad = 4;
		const int minX = AndarielSanctuaryWorldBounds.position.x - kPad;
		const int minY = AndarielSanctuaryWorldBounds.position.y - kPad;
		const int maxX = AndarielSanctuaryWorldBounds.position.x + AndarielSanctuaryWorldBounds.size.width + kPad;
		const int maxY = AndarielSanctuaryWorldBounds.position.y + AndarielSanctuaryWorldBounds.size.height + kPad;
		return pt.x >= minX && pt.x < maxX && pt.y >= minY && pt.y < maxY;
	};

	auto bfsReachable = [](Point start, Point goal) -> bool {
		std::array<std::array<uint8_t, MAXDUNY>, MAXDUNX> visited {};
		std::vector<Point> q;
		q.push_back(start);
		visited[start.x][start.y] = 1;
		constexpr std::array<Displacement, 4> kDirs = { { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } } };
		for (size_t qi = 0; qi < q.size(); ++qi) {
			const Point cur = q[qi];
			if (cur == goal)
				return true;
			for (const Displacement &d : kDirs) {
				const Point nxt = cur + d;
				if (nxt.x < 16 || nxt.x >= 96 || nxt.y < 16 || nxt.y >= 96)
					continue;
				if (visited[nxt.x][nxt.y] != 0)
					continue;
				if (dPiece[nxt.x][nxt.y] == 0 || TileHasAny(dPiece[nxt.x][nxt.y], TileProperties::Solid))
					continue;
				visited[nxt.x][nxt.y] = 1;
				q.push_back(nxt);
			}
		}
		return false;
	};

	constexpr uint32_t kNumSeeds = 256;
	for (bool isMp : { true, false }) {
		gbIsMultiplayer = isMp;
		sgGameInitInfo.nDifficulty = DIFF_NORMAL;

		int trashInPaddedSanctuaryTotal = 0;
		int minOutsideTrash = INT_MAX;
		int pillarIntegrityPass = 0;
		size_t minMTypeCount = MaxLvlMTypes;
		size_t maxMTypeCount = 0;
		std::vector<int> malChebs;
		std::vector<int> venChebs;
		std::vector<int> sepChebs;
		malChebs.reserve(kNumSeeds);
		venChebs.reserve(kNumSeeds);
		sepChebs.reserve(kNumSeeds);

		for (uint32_t s = 0; s < kNumSeeds; ++s) {
			const uint32_t seed = 0x2468ACE1U + s * 0x9E3779B9U;
			InitQuests();
			std::memset(dMonster, 0, sizeof(dMonster));
			std::memset(dPlayer, 0, sizeof(dPlayer));
			std::memset(dObject, 0, sizeof(dObject));
			std::memset(dItem, 0, sizeof(dItem));
			std::memset(dFlags, 0, sizeof(dFlags));
			CreateL5Dungeon(seed, ENTRY_MAIN);
			InitCryptTriggers();
			SetRndSeed(static_cast<int32_t>(seed));
			InitObjects();
			InitLevelMonsters();
			GetLevelMTypes();

			ASSERT_LE(LevelMonsterTypeCount, MaxLvlMTypes);
			minMTypeCount = std::min(minMTypeCount, LevelMonsterTypeCount);
			maxMTypeCount = std::max(maxMTypeCount, LevelMonsterTypeCount);

			bool hasAndarielType = false;
			bool hasBalrogType = false;
			bool hasGoatArcherType = false;
			int scatterMeleeTypes = 0;
			int scatterRangedTypes = 0;
			for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
				const _monster_id mt = LevelMonsterTypes[t].type;
				if (mt == MT_SOLBRNR)
					hasAndarielType = true;
				if (mt == MT_BALROG)
					hasBalrogType = true;
				if (mt == MT_GGOATBW)
					hasGoatArcherType = true;
				if ((LevelMonsterTypes[t].placeFlags & PLACE_SCATTER) != 0) {
					if (mt == MT_HELLBAT || mt == MT_BONEDEMN || mt == MT_ARCHLICH)
						++scatterRangedTypes;
					else
						++scatterMeleeTypes;
				}
			}
			ASSERT_TRUE(hasAndarielType);
			ASSERT_TRUE(hasBalrogType);
			ASSERT_TRUE(hasGoatArcherType);
			ASSERT_LE(scatterRangedTypes, 1);
			ASSERT_GE(scatterMeleeTypes, 2);

			InitGolems();
			InitMonsters();

			// 4-pillar integrity check
			const Point chamberOrigin = AndarielSanctuaryMegaRect.position - Displacement { 1, 1 };
			constexpr std::array<Displacement, 4> kFramingOffsets = { { { 3, 3 }, { 8, 3 }, { 3, 8 }, { 8, 8 } } };
			std::array<Point, 4> solidPillars {};
			bool allPillarsIntact = true;
			for (size_t pIdx = 0; pIdx < 4; ++pIdx) {
				const Point pm = chamberOrigin + kFramingOffsets[pIdx];
				if (!isPillarCryptMega(dungeon[pm.x][pm.y]))
					allPillarsIntact = false;
				const Point pw = pm.megaToWorld();
				solidPillars[pIdx] = pw;
			}
			if (allPillarsIntact)
				++pillarIntegrityPass;

			const Monster *andariel = nullptr;
			const Monster *malakor = nullptr;
			const Monster *venomfletch = nullptr;
			size_t malakorSlot = MaxMonsters;
			size_t venomfletchSlot = MaxMonsters;
			int outsideTrash = 0;

			for (size_t i = MAX_PLRS; i < ActiveMonsterCount; ++i) {
				const int monId = ActiveMonsters[i];
				const Monster &mon = Monsters[monId];
				if (mon.uniqueType == UniqueMonsterType::Andariel) {
					andariel = &mon;
				} else if (mon.isObsidianBalrogGuard()) {
					malakor = &mon;
					malakorSlot = static_cast<size_t>(monId);
				} else if (mon.isVenomfletchGuard()) {
					venomfletch = &mon;
					venomfletchSlot = static_cast<size_t>(monId);
				} else {
					if (isInPaddedSanctuary(mon.position.tile))
						++trashInPaddedSanctuaryTotal;
					else
						++outsideTrash;
				}
			}
			minOutsideTrash = std::min(minOutsideTrash, outsideTrash);

			ASSERT_NE(andariel, nullptr);
			ASSERT_NE(malakor, nullptr);
			ASSERT_NE(venomfletch, nullptr);
			EXPECT_LT(malakorSlot, 10U);
			EXPECT_LT(venomfletchSlot, 10U);
			EXPECT_EQ(malakor->uniqueType, UniqueMonsterType::None);
			EXPECT_EQ(venomfletch->uniqueType, UniqueMonsterType::None);
			EXPECT_NE(malakor->position.tile, venomfletch->position.tile);
			EXPECT_TRUE(AndarielSanctuaryWorldBounds.contains(malakor->position.tile));
			EXPECT_TRUE(AndarielSanctuaryWorldBounds.contains(venomfletch->position.tile));
			EXPECT_EQ(dObject[malakor->position.tile.x][malakor->position.tile.y], 0);
			EXPECT_EQ(dObject[venomfletch->position.tile.x][venomfletch->position.tile.y], 0);
			EXPECT_FALSE(TileHasAny(dPiece[malakor->position.tile.x][malakor->position.tile.y], TileProperties::Solid));
			EXPECT_FALSE(TileHasAny(dPiece[venomfletch->position.tile.x][venomfletch->position.tile.y], TileProperties::Solid));
			EXPECT_TRUE(bfsReachable(andariel->position.tile, malakor->position.tile));
			EXPECT_TRUE(bfsReachable(andariel->position.tile, venomfletch->position.tile));

			for (const Point &sp : solidPillars) {
				EXPECT_NE(malakor->position.tile, sp);
				EXPECT_NE(venomfletch->position.tile, sp);
			}

			const int malCheb = std::max(
			    std::abs(malakor->position.tile.x - andariel->position.tile.x),
			    std::abs(malakor->position.tile.y - andariel->position.tile.y));
			const int venCheb = std::max(
			    std::abs(venomfletch->position.tile.x - andariel->position.tile.x),
			    std::abs(venomfletch->position.tile.y - andariel->position.tile.y));
			const int sepCheb = std::max(
			    std::abs(venomfletch->position.tile.x - malakor->position.tile.x),
			    std::abs(venomfletch->position.tile.y - malakor->position.tile.y));
			EXPECT_GE(malCheb, 4);
			EXPECT_LE(malCheb, 6);
			EXPECT_GE(venCheb, 5);
			EXPECT_LE(venCheb, 7);
			malChebs.push_back(malCheb);
			venChebs.push_back(venCheb);
			sepChebs.push_back(sepCheb);
		}

		std::sort(malChebs.begin(), malChebs.end());
		std::sort(venChebs.begin(), venChebs.end());
		std::sort(sepChebs.begin(), sepChebs.end());

		std::printf(
		    "[SANCTUARY_256_SWEEP mode=%s] trashInPadded=%d minOutsideTrash=%d pillars=%d/256 "
		    "mtypeSlots=%zu..%zu malCheb(min/med/max)=%d/%d/%d venCheb(min/med/max)=%d/%d/%d sepCheb(min/med/max)=%d/%d/%d\n",
		    isMp ? "MP" : "SP",
		    trashInPaddedSanctuaryTotal,
		    minOutsideTrash,
		    pillarIntegrityPass,
		    minMTypeCount,
		    maxMTypeCount,
		    malChebs.front(), malChebs[malChebs.size() / 2], malChebs.back(),
		    venChebs.front(), venChebs[venChebs.size() / 2], venChebs.back(),
		    sepChebs.front(), sepChebs[sepChebs.size() / 2], sepChebs.back());

		EXPECT_EQ(trashInPaddedSanctuaryTotal, 0);
		EXPECT_GT(minOutsideTrash, 10);
		EXPECT_EQ(pillarIntegrityPass, static_cast<int>(kNumSeeds));
	}

	// 32-seed MP entry-mode lockstep verification (ENTRY_MAIN / ENTRY_PREV / ENTRY_TWARPDN).
	gbIsMultiplayer = true;
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	constexpr std::array<lvl_entry, 3> kEntries = { ENTRY_MAIN, ENTRY_PREV, ENTRY_TWARPDN };
	for (uint32_t s = 0; s < 32; ++s) {
		const uint32_t seed = 0x77771111U + s * 0x9E3779B9U;
		Point refAnd { -1, -1 };
		Point refMal { -1, -1 };
		Point refVen { -1, -1 };
		size_t refActive = 0;
		size_t refTypes = 0;

		for (size_t ei = 0; ei < kEntries.size(); ++ei) {
			InitQuests();
			std::memset(dMonster, 0, sizeof(dMonster));
			std::memset(dPlayer, 0, sizeof(dPlayer));
			std::memset(dObject, 0, sizeof(dObject));
			std::memset(dItem, 0, sizeof(dItem));
			std::memset(dFlags, 0, sizeof(dFlags));
			CreateL5Dungeon(seed, kEntries[ei]);
			InitCryptTriggers();
			SetRndSeed(static_cast<int32_t>(seed));
			InitObjects();
			InitLevelMonsters();
			GetLevelMTypes();
			InitGolems();
			InitMonsters();

			Point curAnd { -1, -1 };
			Point curMal { -1, -1 };
			Point curVen { -1, -1 };
			for (size_t i = MAX_PLRS; i < ActiveMonsterCount; ++i) {
				const Monster &mon = Monsters[ActiveMonsters[i]];
				if (mon.uniqueType == UniqueMonsterType::Andariel)
					curAnd = mon.position.tile;
				else if (mon.isObsidianBalrogGuard())
					curMal = mon.position.tile;
				else if (mon.isVenomfletchGuard())
					curVen = mon.position.tile;
			}
			if (ei == 0) {
				refAnd = curAnd;
				refMal = curMal;
				refVen = curVen;
				refActive = ActiveMonsterCount;
				refTypes = LevelMonsterTypeCount;
			} else {
				EXPECT_EQ(curAnd, refAnd) << "Andariel lockstep drift seed=" << seed << " entry=" << ei;
				EXPECT_EQ(curMal, refMal) << "Malakor lockstep drift seed=" << seed << " entry=" << ei;
				EXPECT_EQ(curVen, refVen) << "Venomfletch lockstep drift seed=" << seed << " entry=" << ei;
				EXPECT_EQ(ActiveMonsterCount, refActive) << "ActiveMonsterCount lockstep drift seed=" << seed;
				EXPECT_EQ(LevelMonsterTypeCount, refTypes) << "LevelMonsterTypeCount lockstep drift seed=" << seed;
			}
		}
	}
}

TEST_F(AndarielCrypt4Test, Crypt4TriDirectionalCoAggroFromAllCardinalsAndDamage)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;
	gbIsMultiplayer = true;
	gbActivePlayers = 2;

	AndarielSanctuaryWorldCenter = { 42, 42 };
	AndarielSanctuaryWorldBounds = { { 32, 32 }, { 20, 20 } };

	auto setupTrio = [&](Monster *&outAnd, Monster *&outMal, Monster *&outVen) {
		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		GetLevelMTypes();
		InitGolems();
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dFlags, 0, sizeof(dFlags));

		const size_t andType = [&]() {
			for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
				if (LevelMonsterTypes[t].type == MT_SOLBRNR)
					return t;
			}
			return size_t { 0 };
		}();
		const size_t malType = [&]() {
			for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
				if (LevelMonsterTypes[t].type == MT_BALROG)
					return t;
			}
			return size_t { 0 };
		}();
		const size_t venType = [&]() {
			for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
				if (LevelMonsterTypes[t].type == MT_GGOATBW)
					return t;
			}
			return size_t { 0 };
		}();

		outAnd = AddMonster({ 42, 42 }, Direction::South, andType, true);
		ASSERT_NE(outAnd, nullptr);
		outAnd->uniqueType = UniqueMonsterType::Andariel;
		outAnd->ai = MonsterAIID::AcidUnique;
		outAnd->maxHitPoints = 1000 << 6;
		outAnd->hitPoints = outAnd->maxHitPoints;
		outAnd->activeForTicks = 0;

		outMal = AddMonster({ 42, 46 }, Direction::South, malType, true);
		ASSERT_NE(outMal, nullptr);
		outMal->flags |= MFLAG_OBSIDIAN_GUARD;
		outMal->ai = MonsterAIID::Mega;
		outMal->maxHitPoints = 1000 << 6;
		outMal->hitPoints = outMal->maxHitPoints;
		outMal->activeForTicks = 0;

		outVen = AddMonster({ 42, 36 }, Direction::South, venType, true);
		ASSERT_NE(outVen, nullptr);
		outVen->flags |= MFLAG_VENOMFLETCH_GUARD | MFLAG_SEARCH | MFLAG_CAN_OPEN_DOOR;
		outVen->ai = MonsterAIID::GoatRanged;
		outVen->maxHitPoints = 850 << 6;
		outVen->hitPoints = outVen->maxHitPoints;
		outVen->activeForTicks = 0;

		for (size_t p = 0; p < 2; ++p) {
			CreatePlayer(Players[p], HeroClass::Warrior);
			Players[p].plractive = true;
			Players[p].plrlevel = 24;
			Players[p]._pHitPoints = 400 << 6;
			Players[p]._pMaxHP = 400 << 6;
		}
	};

	// 1. Visibility pull of each trio member from N, S, E, W wakes the other 2 within <= 1 tick.
	constexpr std::array<Displacement, 4> kCardinals = { { { 0, -5 }, { 0, 5 }, { 5, 0 }, { -5, 0 } } };
	for (int pullIdx = 0; pullIdx < 3; ++pullIdx) {
		for (const Displacement &card : kCardinals) {
			Monster *andariel = nullptr;
			Monster *malakor = nullptr;
			Monster *venomfletch = nullptr;
			setupTrio(andariel, malakor, venomfletch);
			std::array<Monster *, 3> trio = { andariel, malakor, venomfletch };

			const Point pullerPos = trio[pullIdx]->position.tile + card;
			Players[0].position.tile = pullerPos;
			Players[0].position.future = pullerPos;
			Players[0].position.old = pullerPos;
			Players[1].plractive = false;
			dPlayer[pullerPos.x][pullerPos.y] = 1;

			// Mark ONLY the pulled member's tile as Visible so the other two are NOT in vision.
			dFlags[trio[pullIdx]->position.tile.x][trio[pullIdx]->position.tile.y] |= DungeonFlag::Visible;
			ProcessMonsters();

			EXPECT_GE(andariel->activeForTicks, UINT8_MAX - 1) << "pullIdx=" << pullIdx;
			EXPECT_GE(malakor->activeForTicks, UINT8_MAX - 1) << "pullIdx=" << pullIdx;
			EXPECT_GE(venomfletch->activeForTicks, UINT8_MAX - 1) << "pullIdx=" << pullIdx;
			EXPECT_EQ(andariel->enemy, 0);
			EXPECT_EQ(malakor->enemy, 0);
			EXPECT_EQ(venomfletch->enemy, 0);
		}
	}

	// 2. Damage wake on any trio member wakes the others immediately without resetting active mid-swing animation.
	for (int hitIdx = 0; hitIdx < 3; ++hitIdx) {
		Monster *andariel = nullptr;
		Monster *malakor = nullptr;
		Monster *venomfletch = nullptr;
		setupTrio(andariel, malakor, venomfletch);
		std::array<Monster *, 3> trio = { andariel, malakor, venomfletch };

		Players[0].position.tile = { 54, 54 };
		Players[0].position.future = { 54, 54 };
		Players[1].position.tile = { 35, 35 };
		Players[1].position.future = { 35, 35 };

		Monster &midSwing = *trio[(hitIdx + 1) % 3];
		midSwing.mode = MonsterMode::MeleeAttack;
		midSwing.animInfo.currentFrame = 3;

		M_StartHit(*trio[hitIdx], Players[1], 10 << 6, false);

		EXPECT_EQ(andariel->activeForTicks, UINT8_MAX);
		EXPECT_EQ(malakor->activeForTicks, UINT8_MAX);
		EXPECT_EQ(venomfletch->activeForTicks, UINT8_MAX);
		EXPECT_EQ(midSwing.mode, MonsterMode::MeleeAttack) << "Co-aggro must NOT reset mid-swing mode";
		EXPECT_EQ(midSwing.animInfo.currentFrame, 3) << "Co-aggro must NOT reset mid-swing anim frame";
		EXPECT_EQ(trio[(hitIdx + 2) % 3]->enemy, 1);
	}
}

TEST_F(AndarielCrypt4Test, Crypt4MpRoleSplitTargetingMalakorAndVenomfletch)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;
	gbIsMultiplayer = true;
	gbActivePlayers = 2;

	AndarielSanctuaryWorldCenter = { 42, 42 };
	AndarielSanctuaryWorldBounds = { { 32, 32 }, { 20, 20 } };

	InitLighting();
	InitMissiles();
	InitLevelMonsters();
	GetLevelMTypes();
	InitGolems();
	std::memset(dMonster, 0, sizeof(dMonster));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	std::memset(dFlags, 0, sizeof(dFlags));

	size_t andType = 0;
	size_t malType = 0;
	size_t venType = 0;
	for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
		if (LevelMonsterTypes[t].type == MT_SOLBRNR)
			andType = t;
		if (LevelMonsterTypes[t].type == MT_BALROG)
			malType = t;
		if (LevelMonsterTypes[t].type == MT_GGOATBW)
			venType = t;
	}

	Monster *andariel = AddMonster({ 42, 42 }, Direction::South, andType, true);
	Monster *malakor = AddMonster({ 47, 42 }, Direction::South, malType, true);
	Monster *venomfletch = AddMonster({ 36, 42 }, Direction::South, venType, true);
	ASSERT_NE(andariel, nullptr);
	ASSERT_NE(malakor, nullptr);
	ASSERT_NE(venomfletch, nullptr);

	andariel->uniqueType = UniqueMonsterType::Andariel;
	andariel->ai = MonsterAIID::AcidUnique;
	andariel->maxHitPoints = 1000 << 6;
	andariel->hitPoints = andariel->maxHitPoints;
	andariel->activeForTicks = UINT8_MAX;

	malakor->flags |= MFLAG_OBSIDIAN_GUARD;
	malakor->ai = MonsterAIID::Mega;
	malakor->maxHitPoints = 1000 << 6;
	malakor->hitPoints = malakor->maxHitPoints;
	malakor->activeForTicks = UINT8_MAX;
	malakor->enemy = 0; // Initially pointing at the closer ranged kiter (Player 0)

	venomfletch->flags |= MFLAG_VENOMFLETCH_GUARD | MFLAG_SEARCH | MFLAG_CAN_OPEN_DOOR;
	venomfletch->ai = MonsterAIID::GoatRanged;
	venomfletch->maxHitPoints = 850 << 6;
	venomfletch->hitPoints = venomfletch->maxHitPoints;
	venomfletch->activeForTicks = UINT8_MAX;
	venomfletch->enemy = 1; // Initially pointing at the melee player (Player 1)

	// Player 0: ranged kiter at dist 7 from Andariel, dist 2 from Malakor.
	CreatePlayer(Players[0], HeroClass::Rogue);
	Players[0].plractive = true;
	Players[0].plrlevel = 24;
	Players[0]._pHitPoints = 400 << 6;
	Players[0]._pMaxHP = 400 << 6;
	Players[0]._pmode = PM_STAND;
	Players[0].position.tile = { 49, 42 };
	Players[0].position.future = { 49, 42 };
	Players[0].position.old = { 49, 42 };
	dPlayer[49][42] = 1;

	// Player 1: melee attacker at dist 1 from Andariel (PM_ATTACK).
	CreatePlayer(Players[1], HeroClass::Warrior);
	Players[1].plractive = true;
	Players[1].plrlevel = 24;
	Players[1]._pHitPoints = 400 << 6;
	Players[1]._pMaxHP = 400 << 6;
	Players[1]._pmode = PM_ATTACK;
	Players[1].position.tile = { 41, 42 };
	Players[1].position.future = { 41, 42 };
	Players[1].position.old = { 41, 42 };
	dPlayer[41][42] = 2;

	SetRndSeed(424242);
	ProcessMonsters();

	// Role split verified: Malakor peels onto Tier 1 melee threat (Player 1),
	// Venomfletch suppresses ranged backliner (Player 0)!
	EXPECT_EQ(malakor->enemy, 1);
	EXPECT_EQ(venomfletch->enemy, 0);

	// Fallback check: when ALL living players are in melee of Andariel (cheb <= 2), Venomfletch still targets a living player.
	dPlayer[49][42] = 0;
	Players[0].position.tile = { 43, 42 };
	Players[0].position.future = { 43, 42 };
	Players[0].position.old = { 43, 42 };
	Players[0]._pmode = PM_STAND;
	dPlayer[43][42] = 1;

	malakor->mode = MonsterMode::Stand;
	venomfletch->mode = MonsterMode::Stand;
	ProcessMonsters();

	// Malakor prefers PM_ATTACK among Tier 1 melee threats -> still Player 1!
	EXPECT_EQ(malakor->enemy, 1);
	// Venomfletch falls back cleanly to closest living melee player (Player 1 at (41,42), dist 5 vs Player 0 at (43,42), dist 7).
	EXPECT_EQ(venomfletch->enemy, 1);
}

TEST_F(AndarielCrypt4Test, Crypt4LeashesAndPostDeathRelease)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;
	gbIsMultiplayer = true;
	gbActivePlayers = 1;

	AndarielSanctuaryWorldCenter = { 42, 42 };
	AndarielSanctuaryWorldBounds = { { 32, 32 }, { 20, 20 } };

	// Expand walkable floor to cover outside-Sanctuary tiles too.
	for (int x = 20; x <= 68; ++x) {
		for (int y = 20; y <= 68; ++y) {
			dPiece[x][y] = 1;
		}
	}

	InitLighting();
	InitMissiles();
	InitLevelMonsters();
	GetLevelMTypes();
	InitGolems();
	std::memset(dMonster, 0, sizeof(dMonster));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	std::memset(dFlags, 0, sizeof(dFlags));

	size_t andType = 0;
	size_t malType = 0;
	size_t venType = 0;
	for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
		if (LevelMonsterTypes[t].type == MT_SOLBRNR)
			andType = t;
		if (LevelMonsterTypes[t].type == MT_BALROG)
			malType = t;
		if (LevelMonsterTypes[t].type == MT_GGOATBW)
			venType = t;
	}

	Monster *andariel = AddMonster({ 42, 42 }, Direction::South, andType, true);
	Monster *malakor = AddMonster({ 46, 42 }, Direction::South, malType, true);
	Monster *venomfletch = AddMonster({ 32, 42 }, Direction::South, venType, true); // On West inner edge of Sanctuary
	ASSERT_NE(andariel, nullptr);
	ASSERT_NE(malakor, nullptr);
	ASSERT_NE(venomfletch, nullptr);

	andariel->uniqueType = UniqueMonsterType::Andariel;
	andariel->ai = MonsterAIID::AcidUnique;
	andariel->maxHitPoints = 1000 << 6;
	andariel->hitPoints = andariel->maxHitPoints;
	andariel->activeForTicks = 0; // Keep Andariel stationary at (42,42) during leash measurement

	malakor->flags |= MFLAG_OBSIDIAN_GUARD;
	malakor->ai = MonsterAIID::Mega;
	malakor->intelligence = 3;
	malakor->maxHitPoints = 1000 << 6;
	malakor->hitPoints = malakor->maxHitPoints;
	malakor->activeForTicks = UINT8_MAX;

	venomfletch->flags |= MFLAG_VENOMFLETCH_GUARD | MFLAG_SEARCH | MFLAG_CAN_OPEN_DOOR;
	venomfletch->ai = MonsterAIID::GoatRanged;
	venomfletch->intelligence = 3;
	venomfletch->maxHitPoints = 850 << 6;
	venomfletch->hitPoints = venomfletch->maxHitPoints;
	venomfletch->activeForTicks = UINT8_MAX;

	// Lone distant kiter at dist 12 East of Andariel -> (54, 42).
	CreatePlayer(Players[0], HeroClass::Sorcerer);
	Players[0].plractive = true;
	Players[0].plrlevel = 24;
	Players[0]._pHitPoints = 400 << 6;
	Players[0]._pMaxHP = 400 << 6;
	Players[0].position.tile = { 54, 42 };
	Players[0].position.future = { 54, 42 };
	Players[0].position.old = { 54, 42 };
	dPlayer[54][42] = 1;

	// 1. Malakor stays tethered <= 6 tiles from Andariel while Andariel is alive.
	int maxMalDistWhileAlive = 0;
	SetRndSeed(10101);
	for (int tick = 0; tick < 80; ++tick) {
		andariel->activeForTicks = 0; // Pin Andariel at (42,42)
		andariel->mode = MonsterMode::Stand;
		malakor->activeForTicks = UINT8_MAX;
		ProcessMonsters();
		const int dist = std::max(
		    std::abs(malakor->position.tile.x - andariel->position.tile.x),
		    std::abs(malakor->position.tile.y - andariel->position.tile.y));
		maxMalDistWhileAlive = std::max(maxMalDistWhileAlive, dist);
	}
	EXPECT_LE(maxMalDistWhileAlive, 6);

	// 2. If Malakor is displaced > 6 tiles from Andariel (no Tier 1 threat), escort leash pulls him back <= 6.
	dMonster[malakor->position.tile.x][malakor->position.tile.y] = 0;
	malakor->position.tile = { 51, 42 }; // cheb == 9 from Andariel
	malakor->position.old = { 51, 42 };
	malakor->position.future = { 51, 42 };
	malakor->mode = MonsterMode::Stand;
	dMonster[51][42] = static_cast<int>(malakor->getId()) + 1;
	for (int tick = 0; tick < 80; ++tick) {
		andariel->activeForTicks = 0;
		andariel->mode = MonsterMode::Stand;
		malakor->activeForTicks = UINT8_MAX;
		ProcessMonsters();
	}
	const int pulledBackDist = std::max(
	    std::abs(malakor->position.tile.x - andariel->position.tile.x),
	    std::abs(malakor->position.tile.y - andariel->position.tile.y));
	EXPECT_LE(pulledBackDist, 6);

	// 3. Venomfletch Sanctuary soft-leash: while Andariel is alive, cannot step outside AndarielSanctuaryWorldBounds.
	// Reset Venomfletch onto the West inner edge of Sanctuary after Malakor's 160 leash ticks.
	dMonster[venomfletch->position.tile.x][venomfletch->position.tile.y] = 0;
	venomfletch->position.tile = { 32, 42 };
	venomfletch->position.old = { 32, 42 };
	venomfletch->position.future = { 32, 42 };
	venomfletch->mode = MonsterMode::Stand;
	dMonster[32][42] = static_cast<int>(venomfletch->getId()) + 1;
	EXPECT_FALSE(DirOK(*venomfletch, Direction::NorthWest)); // (32,42) + (-1,0) = (31,42) outside Sanctuary
	dPlayer[54][42] = 0;
	Players[0].position.tile = { 34, 42 }; // Close to Venomfletch to trigger retreat Westward
	Players[0].position.future = { 34, 42 };
	Players[0].position.old = { 34, 42 };
	dPlayer[34][42] = 1;
	for (int tick = 0; tick < 60; ++tick) {
		andariel->activeForTicks = 0;
		andariel->mode = MonsterMode::Stand;
		venomfletch->activeForTicks = UINT8_MAX;
		ProcessMonsters();
		ASSERT_TRUE(AndarielSanctuaryWorldBounds.contains(venomfletch->position.tile))
		    << "Venomfletch stepped outside Sanctuary at tick=" << tick
		    << " pos=(" << venomfletch->position.tile.x << "," << venomfletch->position.tile.y << ")";
	}

	// 4. Post-Death Release: once Andariel dies, BOTH leashes drop immediately!
	andariel->hitPoints = 0;
	andariel->mode = MonsterMode::Death;
	andariel->isInvalid = true;
	dMonster[andariel->position.tile.x][andariel->position.tile.y] = 0;

	// Venomfletch on West edge can now step outside Sanctuary.
	dMonster[venomfletch->position.tile.x][venomfletch->position.tile.y] = 0;
	venomfletch->position.tile = { 32, 42 };
	venomfletch->position.old = { 32, 42 };
	venomfletch->position.future = { 32, 42 };
	venomfletch->mode = MonsterMode::Stand;
	dMonster[32][42] = static_cast<int>(venomfletch->getId()) + 1;
	EXPECT_TRUE(DirOK(*venomfletch, Direction::NorthWest));

	// Malakor drops tether and crosses > 6 tiles from Andariel's former tile pursuing the distant kiter.
	dPlayer[34][42] = 0;
	Players[0].position.tile = { 56, 42 };
	Players[0].position.future = { 56, 42 };
	Players[0].position.old = { 56, 42 };
	dPlayer[56][42] = 1;
	malakor->mode = MonsterMode::Stand;
	int maxMalDistAfterDeath = 0;
	for (int tick = 0; tick < 120; ++tick) {
		malakor->activeForTicks = UINT8_MAX;
		ProcessMonsters();
		const int dist = std::max(
		    std::abs(malakor->position.tile.x - 42),
		    std::abs(malakor->position.tile.y - 42));
		maxMalDistAfterDeath = std::max(maxMalDistAfterDeath, dist);
	}
	EXPECT_GT(maxMalDistAfterDeath, 6);
}

TEST_F(AndarielCrypt4Test, Crypt4VenomfletchPoisonArrowMagicDamageAndTrnInvariants)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;
	gbIsMultiplayer = true;
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;

	// 1. Audit Venomfletch body TRN & poison arrow TRN invariants.
	const uint8_t *bodyTrn = GetVenomfletchTRN();
	const uint8_t *arrowTrn = GetVenomfletchArrowTRN();
	ASSERT_NE(bodyTrn, nullptr);
	ASSERT_NE(arrowTrn, nullptr);
	EXPECT_EQ(bodyTrn[0], 0);
	EXPECT_EQ(bodyTrn[255], 0);
	EXPECT_EQ(arrowTrn[0], 0);
	EXPECT_EQ(arrowTrn[255], 0);
	for (size_t i = 1; i < 128; ++i) {
		EXPECT_EQ(bodyTrn[i], static_cast<uint8_t>(i));
		EXPECT_EQ(arrowTrn[i], static_cast<uint8_t>(i));
	}
	for (size_t i = 1; i < 255; ++i) {
		EXPECT_NE(bodyTrn[i], 0) << "Venomfletch body TRN[" << i << "] mapped to transparent 0";
		EXPECT_NE(bodyTrn[i], 255) << "Venomfletch body TRN[" << i << "] mapped to 255";
		EXPECT_NE(arrowTrn[i], 0) << "Venomfletch arrow TRN[" << i << "] mapped to transparent 0";
		EXPECT_NE(arrowTrn[i], 255) << "Venomfletch arrow TRN[" << i << "] mapped to 255";
	}
	// Body TRN: fur/armor (PAL16_GRAY, PAL16_BEIGE) use charcoal/ashen PAL16_GRAY or non-zero floor 191;
	// cloth/trim (PAL16_RED, PAL16_ORANGE) use muted sickly-green PAL16_YELLOW+5..15 (never neon 192..195).
	for (size_t i = 0; i < 16; ++i) {
		if (i < 15) { // PAL16_GRAY + 15 == 255 (transparent index 0)
			const uint8_t grayMapped = bodyTrn[PAL16_GRAY + i];
			EXPECT_TRUE((grayMapped >= PAL16_GRAY && grayMapped <= PAL16_GRAY + 14) || grayMapped == PAL16_BLUE + 15);
		}
		const uint8_t clothMapped = bodyTrn[PAL16_RED + i];
		EXPECT_GE(clothMapped, PAL16_YELLOW + 5);
		EXPECT_LE(clothMapped, PAL16_YELLOW + 15);
		// Arrow TRN: fire ramps map into toxic-green PAL16_YELLOW.
		EXPECT_GE(arrowTrn[PAL16_ORANGE + i], PAL16_YELLOW);
		EXPECT_LE(arrowTrn[PAL16_ORANGE + i], PAL16_YELLOW + 15);
		EXPECT_GE(arrowTrn[PAL16_RED + i], PAL16_YELLOW);
		EXPECT_LE(arrowTrn[PAL16_RED + i], PAL16_YELLOW + 15);
	}

	// 2. Verify Venomfletch display name, gold healthbar color, corpse TRN preservation, and Magic-damage FireArrow
	//    from a monster slot index >= MAX_PLRS (ensures zero Players[p] OOB under ASan!).
	auto fireVenomfletchArrowAndMeasureDamage = [&](int8_t magRes, int8_t fireRes) -> int {
		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		GetLevelMTypes();
		InitGolems();
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dFlags, 0, sizeof(dFlags));

		size_t venType = 0;
		for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
			if (LevelMonsterTypes[t].type == MT_GGOATBW)
				venType = t;
		}
		// Pad monster slots so Venomfletch sits at index >= 10 (strictly > MAX_PLRS to prove OOB safety).
		for (int k = 0; k < 8; ++k) {
			AddMonster({ 26 + k, 26 }, Direction::South, venType, true);
		}
		Monster *venomfletch = AddMonster({ 38, 40 }, Direction::East, venType, true);
		EXPECT_NE(venomfletch, nullptr);
		EXPECT_GE(venomfletch->getId(), 10U);
		venomfletch->flags |= MFLAG_VENOMFLETCH_GUARD | MFLAG_SEARCH | MFLAG_CAN_OPEN_DOOR;
		venomfletch->ai = MonsterAIID::GoatRanged;
		venomfletch->minDamage = 40;
		venomfletch->maxDamage = 40;
		venomfletch->uniqueType = UniqueMonsterType::None;
		{
			auto trn = std::make_unique<uint8_t[]>(256);
			std::copy_n(GetVenomfletchTRN(), 256, trn.get());
			venomfletch->uniqueMonsterTRN = std::move(trn);
		}
		EXPECT_EQ(venomfletch->name(), "Venomfletch the Blighted");
		EXPECT_EQ(GetMonsterHealthBarNameColor(*venomfletch), UiFlags::ColorWhitegold);

		InitCorpses();
		EXPECT_GT(venomfletch->corpseId, 0);
		EXPECT_EQ(Corpses[venomfletch->corpseId - 1].translationPaletteIndex, static_cast<int>(venomfletch->getId()) + 1);

		CreatePlayer(Players[0], HeroClass::Sorcerer);
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		Players[0].plractive = true;
		Players[0].plrlevel = 24;
		Players[0]._pLevel = 1; // Low level & AC so arrow reliably hits on deterministic seed
		Players[0]._pArmorClass = 0;
		Players[0]._pIAC = 0;
		Players[0]._pIBonusAC = 0;
		Players[0]._pBlockFlag = false;
		Players[0]._pHitPoints = 500 << 6;
		Players[0]._pMaxHP = 500 << 6;
		Players[0]._pHPBase = 500 << 6;
		Players[0]._pMaxHPBase = 500 << 6;
		Players[0]._pMagResist = magRes;
		Players[0]._pFireResist = fireRes;
		Players[0]._pLghtResist = 0;
		Players[0].position.tile = { 42, 40 };
		Players[0].position.future = { 42, 40 };
		Players[0].position.old = { 42, 40 };
		dPlayer[42][40] = 1;

		const int hpBefore = Players[0]._pHitPoints;
		SetRndSeed(77777);
		Missile *m = AddMissile(
		    venomfletch->position.tile,
		    Players[0].position.tile,
		    Direction::East,
		    MissileID::FireArrow,
		    TARGET_PLAYERS,
		    static_cast<int>(venomfletch->getId()),
		    0,
		    0);
		EXPECT_NE(m, nullptr);

		bool sawExplosionAnim = false;
		for (int tick = 0; tick < 30 && !Missiles.empty(); ++tick) {
			ProcessMissiles();
			for (const Missile &active : Missiles) {
				if (active._mitype == MissileID::FireArrow && active._miAnimType == MissileGraphicID::MagmaBallExplosion) {
					sawExplosionAnim = true;
				}
			}
		}
		EXPECT_TRUE(sawExplosionAnim);
		return hpBefore - Players[0]._pHitPoints;
	};

	const int dmgBase = fireVenomfletchArrowAndMeasureDamage(0, 0);
	const int dmgFireRes = fireVenomfletchArrowAndMeasureDamage(0, 75);
	const int dmgMagRes = fireVenomfletchArrowAndMeasureDamage(75, 0);

	std::printf("[VENOMFLETCH_ARROW_DMG] base=%d fireRes75=%d magRes75=%d\n", dmgBase, dmgFireRes, dmgMagRes);
	EXPECT_GT(dmgBase, 0);
	EXPECT_EQ(dmgFireRes, dmgBase) << "Venomfletch FireArrow must NOT be reduced by Fire Resist";
	EXPECT_LT(dmgMagRes, dmgBase / 2) << "Venomfletch FireArrow must be reduced by Magic Resist";
}

TEST_F(AndarielCrypt4Test, VenomfletchClosedRealmKillReportingMirrorsMalakor)
{
	gbIsMultiplayer = true;
	gbIsHellfire = false;
	currlevel = 24;
	setlevel = false;

	const std::array<_difficulty, 4> diffs = { DIFF_NORMAL, DIFF_NIGHTMARE, DIFF_HELL, DIFF_TORMENT };
	for (_difficulty diff : diffs) {
		sgGameInitInfo.nDifficulty = diff;
		InitLighting();
		InitLevelMonsters();
		GetLevelMTypes();
		std::memset(dMonster, 0, sizeof(dMonster));

		size_t malType = LevelMonsterTypeCount;
		size_t venType = LevelMonsterTypeCount;
		for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
			if (LevelMonsterTypes[t].type == MT_BALROG)
				malType = t;
			else if (LevelMonsterTypes[t].type == MT_GGOATBW)
				venType = t;
		}
		ASSERT_LT(malType, LevelMonsterTypeCount);
		ASSERT_LT(venType, LevelMonsterTypeCount);

		Monster *andariel = AddMonster({ 40, 40 }, Direction::South, malType, true);
		Monster *malakor = AddMonster({ 36, 40 }, Direction::South, malType, true);
		Monster *venomfletch = AddMonster({ 38, 42 }, Direction::South, venType, true);
		ASSERT_NE(andariel, nullptr);
		ASSERT_NE(malakor, nullptr);
		ASSERT_NE(venomfletch, nullptr);

		andariel->uniqueType = UniqueMonsterType::Andariel;
		andariel->maxHitPoints = 1800 << 6;
		malakor->uniqueType = UniqueMonsterType::None;
		malakor->flags |= MFLAG_OBSIDIAN_GUARD;
		malakor->maxHitPoints = 1100 << 6;
		venomfletch->uniqueType = UniqueMonsterType::None;
		venomfletch->flags |= MFLAG_VENOMFLETCH_GUARD | MFLAG_SEARCH | MFLAG_CAN_OPEN_DOOR;
		venomfletch->maxHitPoints = 850 << 6;

		// Both Crypt 4 runtime unique guards have uniqueType == None (zero static UniqueMonstersData edits).
		EXPECT_FALSE(malakor->isUnique());
		EXPECT_FALSE(venomfletch->isUnique());
		EXPECT_TRUE(andariel->isUnique());
		EXPECT_TRUE(malakor->isObsidianBalrogGuard());
		EXPECT_TRUE(venomfletch->isVenomfletchGuard());

		const realm::MonsterDropRequestPayload malReq = RealmClient::BuildMonsterDropRequest(
		    *malakor, /*gameId=*/42ULL, /*level=*/24U, /*localDamageDealt=*/100, /*maxSingleHitDealt=*/50, /*combatMs=*/1200U);
		const realm::MonsterDropRequestPayload venReq = RealmClient::BuildMonsterDropRequest(
		    *venomfletch, /*gameId=*/42ULL, /*level=*/24U, /*localDamageDealt=*/100, /*maxSingleHitDealt=*/50, /*combatMs=*/1200U);
		const realm::MonsterDropRequestPayload andReq = RealmClient::BuildMonsterDropRequest(
		    *andariel, /*gameId=*/42ULL, /*level=*/24U, /*localDamageDealt=*/100, /*maxSingleHitDealt=*/50, /*combatMs=*/1200U);

		// Wire contract parity: both guards report isUniqueMonster=0 + base MonsterType on currlevel=24
		// so Server SERVER-S22 matches them identically to isCrypt4MalakorGuard without UniqueMonstersData bounds errors.
		EXPECT_EQ(malReq.currlevel, 24U);
		EXPECT_EQ(venReq.currlevel, 24U);
		EXPECT_EQ(malReq.isUniqueMonster, 0U);
		EXPECT_EQ(venReq.isUniqueMonster, 0U);
		EXPECT_EQ(malReq.monsterTypeOrUid, static_cast<int16_t>(MT_BALROG));
		EXPECT_EQ(venReq.monsterTypeOrUid, static_cast<int16_t>(MT_GGOATBW));
		EXPECT_EQ(malReq.totalDamageDealt, malakor->maxHitPoints >> 6);
		EXPECT_EQ(venReq.totalDamageDealt, venomfletch->maxHitPoints >> 6);

		// Static unique (Andariel) still reports isUniqueMonster=1 + UniqueMonsterType::Andariel.
		EXPECT_EQ(andReq.isUniqueMonster, 1U);
		EXPECT_EQ(andReq.monsterTypeOrUid, static_cast<int16_t>(UniqueMonsterType::Andariel));

		// Runtime metadata parity: Venomfletch carries 2x unique EXP multiplier and base level 30.
		const unsigned int venExp = venomfletch->exp(diff);
		const unsigned int venLvl = venomfletch->level(diff);
		venomfletch->flags &= ~MFLAG_VENOMFLETCH_GUARD;
		EXPECT_EQ(venExp, venomfletch->exp(diff) * 2U);
		EXPECT_GT(venLvl, venomfletch->level(diff));
	}
}

TEST_F(AndarielCrypt4Test, VenomfletchTrioEscortOutsideSanctuaryAndCoAggroLock)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;
	gbIsMultiplayer = true;
	gbActivePlayers = 1;

	AndarielSanctuaryWorldCenter = { 42, 42 };
	AndarielSanctuaryWorldBounds = { { 32, 32 }, { 20, 20 } }; // [32..51, 32..51]

	// Large open walkable arena extending well outside Sanctuary.
	for (int x = 16; x <= 80; ++x) {
		for (int y = 16; y <= 80; ++y) {
			dPiece[x][y] = 1;
		}
	}

	InitLighting();
	InitMissiles();
	InitLevelMonsters();
	GetLevelMTypes();
	InitGolems();
	std::memset(dMonster, 0, sizeof(dMonster));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	std::memset(dFlags, 0, sizeof(dFlags));

	size_t andType = 0;
	size_t malType = 0;
	size_t venType = 0;
	for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
		if (LevelMonsterTypes[t].type == MT_SOLBRNR)
			andType = t;
		if (LevelMonsterTypes[t].type == MT_BALROG)
			malType = t;
		if (LevelMonsterTypes[t].type == MT_GGOATBW)
			venType = t;
	}

	// Place Andariel OUTSIDE the Sanctuary to the East at (62, 42).
	Monster *andariel = AddMonster({ 62, 42 }, Direction::South, andType, true);
	Monster *malakor = AddMonster({ 58, 42 }, Direction::South, malType, true);
	// Place Venomfletch inside the Sanctuary near East edge at (49, 42) -> cheb == 13 (> 9) from Andariel!
	Monster *venomfletch = AddMonster({ 49, 42 }, Direction::South, venType, true);
	ASSERT_NE(andariel, nullptr);
	ASSERT_NE(malakor, nullptr);
	ASSERT_NE(venomfletch, nullptr);

	andariel->uniqueType = UniqueMonsterType::Andariel;
	andariel->ai = MonsterAIID::AcidUnique;
	andariel->maxHitPoints = 1000 << 6;
	andariel->hitPoints = andariel->maxHitPoints;
	andariel->activeForTicks = 40; // Awake, but < UINT8_MAX and not visible
	andariel->enemy = 0;
	andariel->enemyPosition = { 70, 42 };
	andariel->position.last = { 70, 42 };

	malakor->flags |= MFLAG_OBSIDIAN_GUARD;
	malakor->ai = MonsterAIID::Mega;
	malakor->intelligence = 3;
	malakor->maxHitPoints = 1000 << 6;
	malakor->hitPoints = malakor->maxHitPoints;
	malakor->activeForTicks = 1; // About to decay to 0 if co-aggro lock were missing
	malakor->flags |= MFLAG_NO_ENEMY;

	venomfletch->flags |= MFLAG_VENOMFLETCH_GUARD | MFLAG_SEARCH | MFLAG_CAN_OPEN_DOOR;
	venomfletch->ai = MonsterAIID::GoatRanged;
	venomfletch->intelligence = 3;
	venomfletch->maxHitPoints = 850 << 6;
	venomfletch->hitPoints = venomfletch->maxHitPoints;
	venomfletch->activeForTicks = 1; // About to decay to 0 if co-aggro lock were missing
	venomfletch->flags |= MFLAG_NO_ENEMY;

	// Player outside Sanctuary at (70, 42) — well out of visibility (dFlags == 0).
	CreatePlayer(Players[0], HeroClass::Sorcerer);
	Players[0].plractive = true;
	Players[0].plrlevel = 24;
	Players[0]._pHitPoints = 400 << 6;
	Players[0]._pMaxHP = 400 << 6;
	Players[0].position.tile = { 70, 42 };
	Players[0].position.future = { 70, 42 };
	Players[0].position.old = { 70, 42 };
	dPlayer[70][42] = 1;

	// 1. Verify DirOK allows Venomfletch to step closer to Andariel (East -> SouthEast (+1, 0))
	//    even across the Sanctuary boundary, while forbidding steps farther (> 10).
	EXPECT_TRUE(DirOK(*venomfletch, Direction::SouthEast)); // (50,42), dist 12 < 13
	EXPECT_FALSE(DirOK(*venomfletch, Direction::NorthWest)); // (48,42), dist 14 > 10 && >= 13

	// 2. Step ProcessMonsters while Andariel fights/moves naturally outside the Sanctuary (awake with activeForTicks = 40,
	//    < UINT8_MAX and not visible).
	//    Verify:
	//    - Co-aggro sleep-decay lock keeps both Malakor and Venomfletch at UINT8_MAX with valid targets (no MFLAG_NO_ENEMY).
	//    - Venomfletch exits AndarielSanctuaryWorldBounds and pulls back to <= 9 tiles from Andariel.
	//    - Malakor stays outside Sanctuary flanking Andariel (<= 6 tiles).
	SetRndSeed(242424);
	for (int tick = 0; tick < 160; ++tick) {
		andariel->activeForTicks = 40;
		ProcessMonsters();
		EXPECT_EQ(malakor->activeForTicks, UINT8_MAX);
		EXPECT_EQ(venomfletch->activeForTicks, UINT8_MAX);
		EXPECT_EQ(malakor->flags & MFLAG_NO_ENEMY, 0U);
		EXPECT_EQ(venomfletch->flags & MFLAG_NO_ENEMY, 0U);
	}

	EXPECT_FALSE(AndarielSanctuaryWorldBounds.contains(venomfletch->position.tile))
	    << "Venomfletch must exit Sanctuary to escort living Andariel outside, got pos=("
	    << venomfletch->position.tile.x << "," << venomfletch->position.tile.y << ")";
	const int venDistAfterPullback = std::max(
	    std::abs(venomfletch->position.tile.x - andariel->position.tile.x),
	    std::abs(venomfletch->position.tile.y - andariel->position.tile.y));
	EXPECT_LE(venDistAfterPullback, 9);

	const int malDistOutside = std::max(
	    std::abs(malakor->position.tile.x - andariel->position.tile.x),
	    std::abs(malakor->position.tile.y - andariel->position.tile.y));
	EXPECT_LE(malDistOutside, 6);
	EXPECT_FALSE(AndarielSanctuaryWorldBounds.contains(malakor->position.tile));

	// 3. Verify Venomfletch stays <= 10 tiles from Andariel even when outside Sanctuary.
	const Point andNow = andariel->position.tile;
	const Point edgePos { static_cast<WorldTileCoord>(andNow.x - 10), andNow.y }; // cheb == 10 West of Andariel
	dMonster[venomfletch->position.tile.x][venomfletch->position.tile.y] = 0;
	venomfletch->position.tile = edgePos;
	venomfletch->position.old = edgePos;
	venomfletch->position.future = edgePos;
	venomfletch->mode = MonsterMode::Stand;
	dMonster[edgePos.x][edgePos.y] = static_cast<int>(venomfletch->getId()) + 1;
	EXPECT_FALSE(DirOK(*venomfletch, Direction::NorthWest)); // (-1,0) -> dist 11 > 10
	EXPECT_TRUE(DirOK(*venomfletch, Direction::SouthEast));  // (+1,0) -> dist 9 <= 10

	// 4. Post-death release: killing Andariel immediately frees Venomfletch to step beyond 10 tiles.
	andariel->hitPoints = 0;
	andariel->mode = MonsterMode::Death;
	andariel->isInvalid = true;
	dMonster[andariel->position.tile.x][andariel->position.tile.y] = 0;
	EXPECT_TRUE(DirOK(*venomfletch, Direction::NorthWest));
}

TEST_F(AndarielCrypt4Test, BodyguardRuntimeWalkSpeedStrictlyFasterThanAndarielAndVanillaOutsideCrypt4)
{
	auto measureWalkTicksPerTile = [&](uint8_t level, dungeon_type dtype, _monster_id mtype, uint32_t extraFlags, UniqueMonsterType uniqueType) -> int {
		currlevel = level;
		leveltype = dtype;
		setlevel = false;
		gbIsMultiplayer = true;
		gbIsHellfire = (dtype == DTYPE_CRYPT || dtype == DTYPE_NEST);

		for (int x = 20; x <= 60; ++x) {
			for (int y = 20; y <= 60; ++y) {
				dPiece[x][y] = 1;
			}
		}

		InitLighting();
		InitMissiles();
		// Register MT_SOLBRNR, MT_BALROG, and MT_GGOATBW via Crypt 4's GetLevelMTypes(),
		// then switch currlevel/leveltype to the target dungeon floor before spawning and walking.
		currlevel = 24;
		leveltype = DTYPE_CRYPT;
		setlevel = false;
		gbIsHellfire = true;
		InitLevelMonsters();
		GetLevelMTypes();

		currlevel = level;
		leveltype = dtype;
		gbIsHellfire = (dtype == DTYPE_CRYPT || dtype == DTYPE_NEST);
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dFlags, 0, sizeof(dFlags));

		size_t typeIdx = LevelMonsterTypeCount;
		for (size_t t = 0; t < LevelMonsterTypeCount; ++t) {
			if (LevelMonsterTypes[t].type == mtype) {
				typeIdx = t;
				break;
			}
		}
		EXPECT_LT(typeIdx, LevelMonsterTypeCount);

		const Point startPos { 35, 35 };
		Monster *m = AddMonster(startPos, Direction::SouthEast, typeIdx, true);
		EXPECT_NE(m, nullptr);
		m->uniqueType = uniqueType;
		m->flags |= extraFlags;
		m->activeForTicks = 0; // Keep AI idle so we measure exact walk animation ticks/tile
		m->mode = MonsterMode::Stand;

		// Place player far away on the same level so ProcessMonsters doesn't trigger visibility/attacks.
		Players[0].plractive = true;
		Players[0].plrlevel = level;
		Players[0].position.tile = { 58, 58 };
		Players[0].position.future = { 58, 58 };
		Players[0].position.old = { 58, 58 };
		dPlayer[58][58] = 1;

		// Start a single 1-tile walk on Tick 0 (complete Tick 0's end-of-tick processAnimation),
		// then count exact 20 Hz ProcessMonsters() ticks until MonsterWalk transitions back to Stand
		// (on which tick the monster can immediately start its next walk).
		EXPECT_TRUE(Walk(*m, Direction::SouthEast));
		EXPECT_TRUE(m->isWalking());
		m->animInfo.processAnimation(false);

		int ticks = 0;
		while (ticks < 30 && m->isWalking()) {
			ProcessMonsters();
			ticks++;
		}
		EXPECT_EQ(m->mode, MonsterMode::Stand);
		EXPECT_NE(m->position.tile, startPos);
		return ticks;
	};

	const int andarielTicks = measureWalkTicksPerTile(24, DTYPE_CRYPT, MT_SOLBRNR, 0U, UniqueMonsterType::Andariel);
	const int malakorTicks = measureWalkTicksPerTile(24, DTYPE_CRYPT, MT_BALROG, MFLAG_OBSIDIAN_GUARD, UniqueMonsterType::None);
	const int venomfletchTicks = measureWalkTicksPerTile(24, DTYPE_CRYPT, MT_GGOATBW, MFLAG_VENOMFLETCH_GUARD, UniqueMonsterType::None);
	const int vanillaBalrogTicks = measureWalkTicksPerTile(15, DTYPE_HELL, MT_BALROG, 0U, UniqueMonsterType::None);
	const int vanillaGoatbowTicks = measureWalkTicksPerTile(7, DTYPE_CATACOMBS, MT_GGOATBW, 0U, UniqueMonsterType::None);

	std::printf(
	    "[WALK_TICKS_PER_TILE] Andariel=%d Malakor=%d Venomfletch=%d VanillaBalrog(Hell15)=%d VanillaGoatbow(Cat7)=%d\n",
	    andarielTicks, malakorTicks, venomfletchTicks, vanillaBalrogTicks, vanillaGoatbowTicks);

	// Exact expected 20 Hz ticks/tile:
	EXPECT_EQ(andarielTicks, 8);
	EXPECT_EQ(malakorTicks, 6);
	EXPECT_EQ(venomfletchTicks, 7);

	// Both Crypt 4 bodyguards strictly faster than Andariel:
	EXPECT_LT(malakorTicks, andarielTicks);
	EXPECT_LT(venomfletchTicks, andarielTicks);

	// Negative invariant: ordinary MT_BALROG and MT_GGOATBW outside Crypt 4 keep 100% vanilla ticks/tile.
	EXPECT_EQ(vanillaBalrogTicks, 7);
	EXPECT_EQ(vanillaGoatbowTicks, 8);
}

TEST_F(AndarielCrypt4Test, Crypt1To4RangedScatterCap256SeedsAndNonCryptUnaffected)
{
	const auto isCryptRangedScatterType = [](_monster_id type) {
		return type == MT_FIREBAT || type == MT_HELLBAT || type == MT_LICH
		    || type == MT_ARCHLICH || type == MT_CRYPTDMN || type == MT_BONEDEMN;
	};

	gbIsHellfire = true;
	gbIsMultiplayer = true;
	setlevel = false;

	for (uint8_t dlvl = 21; dlvl <= 24; ++dlvl) {
		int maxRangedSeen = 0;
		int minMeleeSeen = INT_MAX;
		int seedsWithRanged = 0;

		for (uint32_t seed = 1; seed <= 256; ++seed) {
			currlevel = dlvl;
			leveltype = DTYPE_CRYPT;
			SetRndSeed(static_cast<int32_t>(seed * 2654435761U + dlvl));
			InitLevelMonsters();
			GetLevelMTypes();

			int rangedScatter = 0;
			int meleeScatter = 0;
			bool hasAndariel = false;
			bool hasMalakor = false;
			bool hasVenomfletch = false;

			for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
				const CMonster &cm = LevelMonsterTypes[i];
				if (cm.type == MT_SOLBRNR)
					hasAndariel = true;
				if (cm.type == MT_BALROG)
					hasMalakor = true;
				if (cm.type == MT_GGOATBW)
					hasVenomfletch = true;
				if ((cm.placeFlags & PLACE_SCATTER) == 0)
					continue;
				if (isCryptRangedScatterType(cm.type))
					rangedScatter++;
				else
					meleeScatter++;
			}

			EXPECT_LE(rangedScatter, 1) << "dlvl=" << static_cast<int>(dlvl) << " seed=" << seed;
			EXPECT_GE(meleeScatter, 2) << "dlvl=" << static_cast<int>(dlvl) << " seed=" << seed;
			if (dlvl == 24) {
				EXPECT_TRUE(hasAndariel);
				EXPECT_TRUE(hasMalakor);
				EXPECT_TRUE(hasVenomfletch);
			}

			maxRangedSeen = std::max(maxRangedSeen, rangedScatter);
			minMeleeSeen = std::min(minMeleeSeen, meleeScatter);
			if (rangedScatter > 0)
				seedsWithRanged++;
		}

		std::printf(
		    "[CRYPT_RANGED_CAP] dlvl=%u seeds=256 maxRanged=%d minMelee=%d seedsWithRanged=%d\n",
		    static_cast<unsigned>(dlvl), maxRangedSeen, minMeleeSeen, seedsWithRanged);
		EXPECT_LE(maxRangedSeen, 1);
		EXPECT_GE(minMeleeSeen, 2);
	}

	// Verify non-Crypt dungeons (Hell dlvl 15, Hive dlvl 18) are untouched and still roll normal scatter pools.
	{
		int maxHellRanged = 0;
		for (uint32_t seed = 1; seed <= 64; ++seed) {
			currlevel = 15;
			leveltype = DTYPE_HELL;
			SetRndSeed(static_cast<int32_t>(seed * 1103515245U + 12345U));
			InitLevelMonsters();
			GetLevelMTypes();

			int hellRanged = 0;
			int hellScatter = 0;
			for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
				const CMonster &cm = LevelMonsterTypes[i];
				if ((cm.placeFlags & PLACE_SCATTER) == 0)
					continue;
				hellScatter++;
				if (cm.data->ai == MonsterAIID::Succubus || cm.data->ai == MonsterAIID::Counselor
				    || cm.data->ai == MonsterAIID::Magma || cm.data->ai == MonsterAIID::Storm) {
					hellRanged++;
				}
			}
			EXPECT_GE(hellScatter, 1);
			maxHellRanged = std::max(maxHellRanged, hellRanged);
		}
		EXPECT_GE(maxHellRanged, 2) << "Non-Crypt Hell dlvl 15 should remain uncapped";
	}
	{
		currlevel = 18;
		leveltype = DTYPE_NEST;
		SetRndSeed(777);
		InitLevelMonsters();
		GetLevelMTypes();
		int hiveScatter = 0;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if ((LevelMonsterTypes[i].placeFlags & PLACE_SCATTER) != 0)
				hiveScatter++;
		}
		EXPECT_GE(hiveScatter, 2);
	}
}

TEST_F(AndarielCrypt4Test, Crypt4SanctuaryEmptyArenaFix512SeedsFullLoadGameLevelPipeline)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	// Hypothetical-solid variant tables for CryptStar (172) and lava floor (101, 196..198) mega-tiles.
	enum class Variant { Baseline, SolidStar, SolidLava, ObstructedCenter };
	constexpr uint32_t kNumSeeds = 512;
	constexpr std::array<Variant, 4> kVariants = { Variant::Baseline, Variant::SolidStar, Variant::SolidLava, Variant::ObstructedCenter };
	constexpr std::array<_difficulty, 4> kDiffs = { DIFF_NORMAL, DIFF_NIGHTMARE, DIFF_HELL, DIFF_TORMENT };

	int total = 0;
	int inSanctuary = 0;
	int emptyArena = 0;
	int malInSanctuary = 0;
	int venInSanctuary = 0;
	int lockstepDrift = 0;
	int baselineExact = 0;
	int baselineTotal = 0;

	for (const Variant variant : kVariants) {
		for (int i = 0; i < 217; ++i) {
			const uint16_t id = static_cast<uint16_t>(i + 1);
			const bool walkable = id == 13 || (id >= 45 && id <= 68) || (id >= 97 && id <= 101)
			    || id == 124 || id == 141 || id == 158 || (id >= 163 && id <= 166) || id == 172
			    || (id >= 189 && id <= 191) || (id >= 193 && id <= 198) || (id >= 203 && id <= 217);
			uint16_t sub = walkable ? 1U : 2U;
			if (variant == Variant::SolidStar && id == 172)
				sub = 2U;
			if (variant == Variant::SolidLava && (id == 101 || (id >= 196 && id <= 198)))
				sub = 2U;
			pMegaTiles[i] = { sub, sub, sub, sub };
		}
		pMegaTiles[56 - 1] = { 157, 1, 1, 1 };
		pMegaTiles[46 - 1] = { 125, 1, 1, 1 };
		pMegaTiles[64 - 1] = { 183, 1, 1, 1 };
		for (const bool mp : { false, true }) {
			for (const _difficulty diff : kDiffs) {
				sgGameInitInfo.nDifficulty = diff;
				gbIsMultiplayer = mp;
				for (uint32_t s = 0; s < kNumSeeds; ++s) {
					const uint32_t seed = 0x13579BDFU + (24U * 10007U + s) * 0x9E3779B9U;
					struct Out {
						Point andariel { -1, -1 };
						Point malakor { -1, -1 };
						Point venomfletch { -1, -1 };
						Point center { -1, -1 };
						Rectangle bounds {};
						int objectsIn7x7 = 0;
					};
					auto run = [&](lvl_entry entry) -> Out {
						InitQuests();
						std::memset(dMonster, 0, sizeof(dMonster));
						std::memset(dPlayer, 0, sizeof(dPlayer));
						std::memset(dObject, 0, sizeof(dObject));
						std::memset(dItem, 0, sizeof(dItem));
						std::memset(dFlags, 0, sizeof(dFlags));
						CreateL5Dungeon(seed, entry);
						InitCryptTriggers();
						SetRndSeed(static_cast<int32_t>(seed));
						InitObjects();
						if (variant == Variant::ObstructedCenter && AndarielSanctuaryWorldCenter.x >= 0)
							AddObject(OBJ_URN, AndarielSanctuaryWorldCenter);
						InitLevelMonsters();
						GetLevelMTypes();
						InitMonsters();
						Out o;
						o.center = AndarielSanctuaryWorldCenter;
						o.bounds = AndarielSanctuaryWorldBounds;
						for (size_t m = 0; m < ActiveMonsterCount; ++m) {
							const Monster &mon = Monsters[ActiveMonsters[m]];
							if (mon.uniqueType == UniqueMonsterType::Andariel)
								o.andariel = mon.position.tile;
							else if (mon.isObsidianBalrogGuard())
								o.malakor = mon.position.tile;
							else if (mon.isVenomfletchGuard())
								o.venomfletch = mon.position.tile;
						}
						return o;
					};
					const Out main = run(ENTRY_MAIN);
					const auto inside = [&](Point p) {
						return p.x >= main.bounds.position.x && p.y >= main.bounds.position.y
						    && p.x < main.bounds.position.x + main.bounds.size.width
						    && p.y < main.bounds.position.y + main.bounds.size.height;
					};
					++total;
					const bool andInside = inside(main.andariel);
					inSanctuary += andInside ? 1 : 0;
					malInSanctuary += inside(main.malakor) ? 1 : 0;
					venInSanctuary += inside(main.venomfletch) ? 1 : 0;
					if (!andInside)
						++emptyArena;
					if (variant == Variant::Baseline || variant == Variant::SolidLava) {
						++baselineTotal;
						baselineExact += (main.andariel == main.center) ? 1 : 0;
					}
					if (s % 16 == 0) {
						for (const lvl_entry entry : { ENTRY_PREV, ENTRY_TWARPDN }) {
							const Out other = run(entry);
							if (other.andariel != main.andariel || other.malakor != main.malakor || other.venomfletch != main.venomfletch)
								++lockstepDrift;
						}
					}
				}
			}
		}
	}

	std::printf("[CRYPT4_FIX2_512] variants=4 runs=%d inSanctuary=%d/%d exactCenterBaselineAndLava=%d/%d emptyArena=%d malakorInside=%d/%d venomfletchInside=%d/%d lockstepDrift=%d\n",
	    total, inSanctuary, total, baselineExact, baselineTotal, emptyArena, malInSanctuary, total, venInSanctuary, total, lockstepDrift);
	EXPECT_EQ(inSanctuary, total);
	EXPECT_EQ(emptyArena, 0);
	EXPECT_EQ(malInSanctuary, total);
	EXPECT_EQ(venInSanctuary, total);
	EXPECT_EQ(baselineExact, baselineTotal);
	EXPECT_EQ(lockstepDrift, 0);
}

TEST_F(AndarielCrypt4Test, AndarielPentagramRenderedPixelCentroidMatchesFourPillarMidpoint)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;
	gbIsHellfire = true;
	gbVanilla = false;
	gbIsSpawn = false;
	sgGameInitInfo.nDifficulty = DIFF_HELL;

	// Identity light and transparency tables so drawn pentagram pixels are deterministically detectable.
	for (size_t l = 0; l < 15; ++l) {
		for (size_t c = 0; c < 256; ++c) {
			LightTables[l][c] = static_cast<uint8_t>(c);
		}
	}
	for (size_t a = 0; a < 256; ++a) {
		for (size_t b = 0; b < 256; ++b) {
			paletteTransparencyLookup[a][b] = static_cast<uint8_t>(b);
		}
	}

	// Enable solid lava (101, 196..198) + solid CryptStar (172) to match real Hellfire l5.til/l5.sol.
	pMegaTiles = std::make_unique<MegaTile[]>(256);
	SOLData.fill(TileProperties::None);
	SOLData[0] = TileProperties::Solid | TileProperties::BlockLight | TileProperties::BlockMissile;
	SOLData[2] = TileProperties::Solid | TileProperties::BlockLight | TileProperties::BlockMissile;
	SOLData[157] = TileProperties::Solid | TileProperties::BlockLight | TileProperties::BlockMissile;
	SOLData[125] = TileProperties::Solid | TileProperties::BlockLight | TileProperties::BlockMissile;
	SOLData[183] = TileProperties::Solid | TileProperties::BlockLight | TileProperties::BlockMissile;

	auto isWalkableCryptMega = [](uint16_t id) -> bool {
		if (id == 13 || (id >= 97 && id <= 100) || id == 124 || id == 141 || id == 158
		    || (id >= 163 && id <= 166) || (id >= 189 && id <= 191) || (id >= 193 && id <= 195)
		    || (id >= 203 && id <= 217))
			return true;
		return false;
	};
	auto isPillarCryptMega = [](uint16_t id) -> bool {
		return id == 15 || id == 16 || id == 17 || id == 126 || id == 127 || id == 128
		    || id == 143 || id == 144 || id == 145 || id == 160 || id == 161 || id == 162 || id == 192;
	};

	for (uint16_t i = 0; i < 256; ++i) {
		const uint16_t id = i + 1;
		if (isPillarCryptMega(id)) {
			pMegaTiles[i] = { 2U, 1U, 1U, 1U };
			continue;
		}
		const uint16_t sub = isWalkableCryptMega(id) ? 1U : 2U;
		pMegaTiles[i] = { sub, sub, sub, sub };
	}
	pMegaTiles[56 - 1] = { 157, 1, 1, 1 };
	pMegaTiles[46 - 1] = { 125, 1, 1, 1 };
	pMegaTiles[64 - 1] = { 183, 1, 1, 1 };

	constexpr uint8_t kBgColor = 10;
	constexpr int kSurfW = 640;
	constexpr int kSurfH = 480;
	OwnedSurface surface(kSurfW, kSurfH);
	OwnedSurface tileSurface(TILE_WIDTH, TILE_HEIGHT);

	constexpr uint32_t kSeeds = 64;
	constexpr std::array<lvl_entry, 3> kEntries = { ENTRY_MAIN, ENTRY_PREV, ENTRY_TWARPDN };

	int checkedRuns = 0;
	double maxAbsErrX = 0.0;
	double maxAbsErrY = 0.0;

	for (const bool isMp : { false, true }) {
		gbIsMultiplayer = isMp;
		for (uint32_t s = 0; s < kSeeds; ++s) {
			const uint32_t seed = 0x2468ACE1U + s * 0x9E3779B9U;
			Point mainCenter { -1, -1 };

			for (const lvl_entry entry : kEntries) {
				// Check all 3 entry modes on every 4th seed (and ENTRY_MAIN on all 64 seeds) for both SP and MP.
				if (entry != ENTRY_MAIN && (s % 4) != 0)
					continue;

				InitQuests();
				std::memset(dMonster, 0, sizeof(dMonster));
				std::memset(dPlayer, 0, sizeof(dPlayer));
				std::memset(dObject, 0, sizeof(dObject));
				std::memset(dItem, 0, sizeof(dItem));
				std::memset(dFlags, 0, sizeof(dFlags));

				CreateL5Dungeon(seed, entry);
				UpdateCrypt4AndarielSanctuaryCenter();
				InitCryptTriggers();
				SetRndSeed(static_cast<int32_t>(seed));
				InitObjects();
				InitLevelMonsters();
				GetLevelMTypes();
				InitMonsters();

				ASSERT_GT(AndarielSanctuaryMegaRect.size.width, 0);
				ASSERT_GT(AndarielSanctuaryMegaRect.size.height, 0);

				const Point chamberOrigin = AndarielSanctuaryMegaRect.position - Displacement { 1, 1 };
				constexpr std::array<Displacement, 4> kFramingOffsets = { { { 3, 3 }, { 8, 3 }, { 3, 8 }, { 8, 8 } } };
				int sumPX = 0;
				int sumPY = 0;
				for (const Displacement &off : kFramingOffsets) {
					const Point pm = chamberOrigin + off;
					ASSERT_TRUE(isPillarCryptMega(dungeon[pm.x][pm.y])) << "mp=" << isMp << " seed=" << seed;
					const Point pw = pm.megaToWorld();
					int foundSolid = 0;
					Point solidPt {};
					for (int dy = 0; dy < 2; ++dy) {
						for (int dx = 0; dx < 2; ++dx) {
							const Point pt = pw + Displacement { dx, dy };
							if (TileHasAny(dPiece[pt.x][pt.y], TileProperties::Solid)) {
								solidPt = pt;
								++foundSolid;
							}
						}
					}
					ASSERT_EQ(foundSolid, 1);
					sumPX += solidPt.x;
					sumPY += solidPt.y;
				}
				const Point pillarMidpoint { sumPX / 4, sumPY / 4 };
				const Point pentCenter = GetAndarielPentagramCenter();
				ASSERT_EQ(AndarielSanctuaryWorldCenter, pillarMidpoint) << "mp=" << isMp << " seed=" << seed;
				ASSERT_EQ(pentCenter, pillarMidpoint) << "mp=" << isMp << " seed=" << seed;

				if (entry == ENTRY_MAIN) {
					mainCenter = pentCenter;
				} else {
					EXPECT_EQ(pentCenter, mainCenter) << "Entry parity drift mp=" << isMp << " seed=" << seed;
				}

				// Render DrawAndarielPentagramTile across the entire Sanctuary + perimeter walls onto a real Surface.
				std::memset(surface.begin(), kBgColor, static_cast<size_t>(kSurfW * kSurfH));
				const Point cameraTile = pillarMidpoint;
				const Point cameraOriginPx { kSurfW / 2 - TILE_WIDTH / 2, kSurfH / 2 + TILE_HEIGHT / 2 };

				auto projectTilePos = [&](Point tile) -> Point {
					const Displacement d = tile - cameraTile;
					return cameraOriginPx + Displacement {
						(d.deltaX - d.deltaY) * (TILE_WIDTH / 2),
						(d.deltaX + d.deltaY) * (TILE_HEIGHT / 2),
					};
				};

				const int minX = AndarielSanctuaryWorldBounds.position.x - 2;
				const int maxX = AndarielSanctuaryWorldBounds.position.x + AndarielSanctuaryWorldBounds.size.width + 1;
				const int minY = AndarielSanctuaryWorldBounds.position.y - 2;
				const int maxY = AndarielSanctuaryWorldBounds.position.y + AndarielSanctuaryWorldBounds.size.height + 1;

				int solidWallPixelsDrawn = 0;
				for (int y = minY; y <= maxY; ++y) {
					for (int x = minX; x <= maxX; ++x) {
						const Point tile { x, y };
						const Point drawPos = projectTilePos(tile);
						DrawAndarielPentagramTile(surface, tile, drawPos, 0);

						if (InDungeonBounds(tile) && !IsTileNotSolid(tile)) {
							std::memset(tileSurface.begin(), kBgColor, TILE_WIDTH * TILE_HEIGHT);
							DrawAndarielPentagramTile(tileSurface, tile, { 0, TILE_HEIGHT }, 0);
							for (int ty = 0; ty < TILE_HEIGHT; ++ty) {
								for (int tx = 0; tx < TILE_WIDTH; ++tx) {
									if (tileSurface[{ tx, ty }] != kBgColor) {
										++solidWallPixelsDrawn;
									}
								}
							}
						}
					}
				}
				EXPECT_EQ(solidWallPixelsDrawn, 0) << "Pentagram drew pixels on solid wall tile mp=" << isMp << " seed=" << seed;

				// Compute actual rendered pixel centroid (meanX, meanY).
				int64_t sumX = 0;
				int64_t sumY = 0;
				int64_t pixelCount = 0;
				for (int py = 0; py < kSurfH; ++py) {
					for (int px = 0; px < kSurfW; ++px) {
						if (surface[{ px, py }] != kBgColor) {
							sumX += px;
							sumY += py;
							++pixelCount;
						}
					}
				}
				ASSERT_GT(pixelCount, 100) << "Expected non-trivial pentagram render mp=" << isMp << " seed=" << seed;

				const double meanX = static_cast<double>(sumX) / static_cast<double>(pixelCount);
				const double meanY = static_cast<double>(sumY) / static_cast<double>(pixelCount);

				// Exact screen projection of the 4-pillar midpoint diamond center.
				const Point expectedMidTilePos = projectTilePos(pillarMidpoint);
				const double expectedCenterX = static_cast<double>(expectedMidTilePos.x + TILE_WIDTH / 2);
				const double expectedCenterY = static_cast<double>(expectedMidTilePos.y - TILE_HEIGHT / 2);

				const double errX = std::abs(meanX - expectedCenterX);
				const double errY = std::abs(meanY - expectedCenterY);
				maxAbsErrX = std::max(maxAbsErrX, errX);
				maxAbsErrY = std::max(maxAbsErrY, errY);

				EXPECT_LE(errX, 2.0) << "Pentagram centroid X drift mp=" << isMp << " seed=" << seed;
				EXPECT_LE(errY, 2.0) << "Pentagram centroid Y drift mp=" << isMp << " seed=" << seed;

				++checkedRuns;
			}
		}
	}

	std::printf("[PENTAGRAM_PIXEL_CENTROID] runs=%d maxAbsErrX=%.3f maxAbsErrY=%.3f\n", checkedRuns, maxAbsErrX, maxAbsErrY);
	EXPECT_GE(checkedRuns, 128);
}

TEST_F(AndarielCrypt4Test, AndarielKillSpeechSfxMapping)
{
	EXPECT_EQ(GetAndarielKillSpeechSfx(HeroClass::Warrior), std::optional<_sfx_id>(PS_WARR84));
	EXPECT_EQ(GetAndarielKillSpeechSfx(HeroClass::Rogue), std::optional<_sfx_id>(PS_ROGUE84));
	EXPECT_EQ(GetAndarielKillSpeechSfx(HeroClass::Sorcerer), std::optional<_sfx_id>(PS_MAGE84));
	EXPECT_EQ(GetAndarielKillSpeechSfx(HeroClass::Barbarian), std::optional<_sfx_id>(PS_ROGUE84));
	EXPECT_EQ(GetAndarielKillSpeechSfx(HeroClass::Monk), std::nullopt);
}

TEST_F(AndarielCrypt4Test, AndarielPoisonLaunchSfxResolution)
{
	// Frozen table invariant: MissilesData[] entries themselves remain untouched.
	const _sfx_id acidSfx = GetMissileData(MissileID::Acid).mlSFX;
	const _sfx_id succubusMissileSfx = GetMissileData(MissileID::BloodStar).mlSFX;
	EXPECT_EQ(acidSfx, LS_ACID);
	EXPECT_EQ(succubusMissileSfx, SFX_NONE);
	EXPECT_NE(succubusMissileSfx, acidSfx);

	// Positive: Andariel firing MissileID::Acid resolves to default Succubus missile launch SFX.
	constexpr int kAndarielId = 4;
	Monsters[kAndarielId] = {};
	Monsters[kAndarielId].uniqueType = UniqueMonsterType::Andariel;
	EXPECT_EQ(ResolveMissileLaunchSfx(MissileID::Acid, TARGET_PLAYERS, kAndarielId), succubusMissileSfx);
	EXPECT_NE(ResolveMissileLaunchSfx(MissileID::Acid, TARGET_PLAYERS, kAndarielId), acidSfx);

	// Non-Acid missile from Andariel keeps its own launch SFX unchanged.
	EXPECT_EQ(
	    ResolveMissileLaunchSfx(MissileID::FireWall, TARGET_PLAYERS, kAndarielId),
	    GetMissileData(MissileID::FireWall).mlSFX);

	// Negative / Isolation: regular Acid Spitter keeps original MissileID::Acid launch SFX.
	constexpr int kSpitterId = 5;
	Monsters[kSpitterId] = {};
	Monsters[kSpitterId].uniqueType = UniqueMonsterType::None;
	EXPECT_EQ(ResolveMissileLaunchSfx(MissileID::Acid, TARGET_PLAYERS, kSpitterId), acidSfx);

	// Negative / Isolation: Defiler keeps original MissileID::Acid launch SFX.
	constexpr int kDefilerId = 6;
	Monsters[kDefilerId] = {};
	Monsters[kDefilerId].uniqueType = UniqueMonsterType::Defiler;
	EXPECT_EQ(ResolveMissileLaunchSfx(MissileID::Acid, TARGET_PLAYERS, kDefilerId), acidSfx);

	// Negative / Isolation: player caster (TARGET_MONSTERS) keeps original launch SFX even if id matches Andariel slot.
	EXPECT_EQ(ResolveMissileLaunchSfx(MissileID::Acid, TARGET_MONSTERS, kAndarielId), acidSfx);

	// Bounds safety: trap/negative source ID and OOB source ID resolve cleanly with zero OOB reads.
	EXPECT_EQ(ResolveMissileLaunchSfx(MissileID::Acid, TARGET_PLAYERS, -1), acidSfx);
	EXPECT_EQ(ResolveMissileLaunchSfx(MissileID::Acid, TARGET_PLAYERS, static_cast<int>(MaxMonsters)), acidSfx);
}

} // namespace
} // namespace devilution
