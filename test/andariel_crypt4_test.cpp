#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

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
	EXPECT_EQ(realm::kClientBuildVersion, 0x0000090EU);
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

	// Sentinel must immediately follow Andariel.
	EXPECT_EQ(UniqueMonstersData[idx + 1].mtype, MT_INVALID);
	EXPECT_EQ(UniqueMonstersData[idx + 1].mName, nullptr);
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
			if (obj._otype == OBJ_L5BOOKS) {
				EXPECT_FALSE(obj._oVar8 == 6 || obj._oVar8 == 7 || obj._oVar8 == 8)
				    << "Na-Krul tome " << obj._oVar8 << " must not spawn on Crypt 4";
			}
		}
	}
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

		// Click 2: active reminder plays once.
		EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_ANDARIEL2);
		EXPECT_EQ(quest._qactive, QUEST_ACTIVE);
		EXPECT_EQ(quest._qvar1, 1);
		EXPECT_EQ(quest._qvar2, 1);

		// Click 3: returns TEXT_NONE so TalkToBarmaid opens Gillian's Stash/Talk UI.
		EXPECT_EQ(HandleBarmaidAndarielQuest(quest), TEXT_NONE);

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
	EXPECT_LE(maxDist, 6);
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

TEST_F(AndarielCrypt4Test, MalakorBodyguardCoAggroFourDirections)
{
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	gbIsMultiplayer = true;
	gbActivePlayers = 1;
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	auto setupArenaAndPair = [&]() -> std::pair<Monster *, Monster *> {
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dItem, 0, sizeof(dItem));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dTransVal, 1, sizeof(dTransVal));
		for (int x = 20; x <= 70; ++x) {
			for (int y = 20; y <= 70; ++y) {
				dPiece[x][y] = 1;
			}
		}
		AndarielSanctuaryWorldCenter = { 45, 45 };
		AndarielSanctuaryWorldBounds = Rectangle { { 35, 35 }, { 21, 21 } };
		CryptUpStairsMegaPos = { -1, -1 };

		InitQuests();
		InitLevelMonsters();
		GetLevelMTypes();
		InitMonsters();

		Monster *andariel = nullptr;
		Monster *malakor = nullptr;
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			Monster &m = Monsters[ActiveMonsters[i]];
			if (m.uniqueType == UniqueMonsterType::Andariel)
				andariel = &m;
			else if (m.isObsidianBalrogGuard())
				malakor = &m;
		}
		return { andariel, malakor };
	};

	constexpr std::array<Displacement, 4> kDirs = { {
	    { 0, -1 }, // N
	    { 0, 1 },  // S
	    { 1, 0 },  // E
	    { -1, 0 }, // W
	} };

	int visionAndToMalPass = 0;
	int dmgAndToMalPass = 0;
	int visionMalToAndPass = 0;
	int dmgMalToAndPass = 0;

	for (size_t dIdx = 0; dIdx < kDirs.size(); ++dIdx) {
		const Displacement dir = kDirs[dIdx];
		auto [andariel, malakor] = setupArenaAndPair();
		ASSERT_NE(andariel, nullptr);
		ASSERT_NE(malakor, nullptr);

		auto placePlayer = [&](Point pos) {
			std::memset(dPlayer, 0, sizeof(dPlayer));
			Players[0].plractive = true;
			Players[0].plrlevel = 24;
			Players[0].plrIsOnSetLevel = false;
			Players[0]._pLvlChanging = false;
			Players[0]._pHitPoints = 400 << 6;
			Players[0]._pmode = PM_STAND;
			Players[0].position.tile = pos;
			Players[0].position.future = pos;
			Players[0].position.old = pos;
			dPlayer[pos.x][pos.y] = 1;
		};

		auto resetSleep = [&]() {
			std::memset(dFlags, 0, sizeof(dFlags));
			andariel->activeForTicks = 0;
			andariel->mode = MonsterMode::Stand;
			andariel->enemy = 0;
			malakor->activeForTicks = 0;
			malakor->mode = MonsterMode::Stand;
			malakor->enemy = 0;
		};

		// 1. Approach Andariel (vision wake): Andariel wakes Malakor within <= 1 tick.
		resetSleep();
		placePlayer(andariel->position.tile + Displacement { dir.deltaX * 3, dir.deltaY * 3 });
		dFlags[andariel->position.tile.x][andariel->position.tile.y] |= DungeonFlag::Visible;
		ProcessMonsters();
		EXPECT_GT(andariel->activeForTicks, 0U) << "Andariel failed to wake on dir=" << dIdx;
		EXPECT_GT(malakor->activeForTicks, 0U) << "Malakor failed to co-aggro from Andariel vision on dir=" << dIdx;
		EXPECT_EQ(malakor->enemy, 0);
		if (malakor->activeForTicks > 0U && malakor->enemy == 0)
			++visionAndToMalPass;

		// 2. Damage Andariel: immediately wakes Malakor onto attacking player.
		resetSleep();
		placePlayer(andariel->position.tile + Displacement { dir.deltaX * 6, dir.deltaY * 6 });
		M_StartHit(*andariel, Players[0], 20 << 6, false);
		EXPECT_GT(andariel->activeForTicks, 0U);
		EXPECT_GT(malakor->activeForTicks, 0U) << "Malakor failed to co-aggro from Andariel damage on dir=" << dIdx;
		EXPECT_EQ(malakor->enemy, 0);
		if (malakor->activeForTicks > 0U && malakor->enemy == 0)
			++dmgAndToMalPass;

		// 3. Approach Malakor (vision wake): Malakor wakes Andariel within <= 1 tick.
		resetSleep();
		placePlayer(malakor->position.tile + Displacement { dir.deltaX * 3, dir.deltaY * 3 });
		dFlags[malakor->position.tile.x][malakor->position.tile.y] |= DungeonFlag::Visible;
		ProcessMonsters();
		EXPECT_GT(malakor->activeForTicks, 0U) << "Malakor failed to wake on dir=" << dIdx;
		EXPECT_GT(andariel->activeForTicks, 0U) << "Andariel failed to co-aggro from Malakor vision on dir=" << dIdx;
		EXPECT_EQ(andariel->enemy, 0);
		if (andariel->activeForTicks > 0U && andariel->enemy == 0)
			++visionMalToAndPass;

		// 4. Damage Malakor: immediately wakes Andariel onto attacking player.
		resetSleep();
		placePlayer(malakor->position.tile + Displacement { dir.deltaX * 6, dir.deltaY * 6 });
		M_StartHit(*malakor, Players[0], 20 << 6, false);
		EXPECT_GT(malakor->activeForTicks, 0U);
		EXPECT_GT(andariel->activeForTicks, 0U) << "Andariel failed to co-aggro from Malakor damage on dir=" << dIdx;
		EXPECT_EQ(andariel->enemy, 0);
		if (andariel->activeForTicks > 0U && andariel->enemy == 0)
			++dmgMalToAndPass;
	}

	std::printf("[MALAKOR_COAGGRO_4DIR] visionAndToMal=%d/4 | dmgAndToMal=%d/4 | visionMalToAnd=%d/4 | dmgMalToAnd=%d/4\n",
	    visionAndToMalPass, dmgAndToMalPass, visionMalToAndPass, dmgMalToAndPass);
	EXPECT_EQ(visionAndToMalPass, 4);
	EXPECT_EQ(dmgAndToMalPass, 4);
	EXPECT_EQ(visionMalToAndPass, 4);
	EXPECT_EQ(dmgMalToAndPass, 4);
}

TEST_F(AndarielCrypt4Test, MalakorMpMeleeDefensePriorityOverRangedKiter)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	gbIsMultiplayer = true;
	gbActivePlayers = 2;
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	std::memset(dPiece, 0, sizeof(dPiece));
	std::memset(dMonster, 0, sizeof(dMonster));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	std::memset(dObject, 0, sizeof(dObject));
	std::memset(dItem, 0, sizeof(dItem));
	std::memset(dFlags, 0, sizeof(dFlags));
	std::memset(dTransVal, 1, sizeof(dTransVal));
	for (int x = 20; x <= 70; ++x) {
		for (int y = 20; y <= 70; ++y) {
			dPiece[x][y] = 1;
		}
	}

	AndarielSanctuaryWorldCenter = { 44, 44 };
	AndarielSanctuaryWorldBounds = Rectangle { { 34, 34 }, { 21, 21 } };
	CryptUpStairsMegaPos = { -1, -1 };

	InitQuests();
	InitLevelMonsters();
	GetLevelMTypes();
	InitMonsters();

	Monster *andariel = nullptr;
	Monster *malakor = nullptr;
	int andId = -1;
	int malId = -1;
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		const int mid = ActiveMonsters[i];
		Monster &m = Monsters[mid];
		if (m.uniqueType == UniqueMonsterType::Andariel) {
			andariel = &m;
			andId = mid;
		} else if (m.isObsidianBalrogGuard()) {
			malakor = &m;
			malId = mid;
		}
	}
	ASSERT_NE(andariel, nullptr);
	ASSERT_NE(malakor, nullptr);

	// Isolate Andariel + Malakor in the open arena.
	std::memset(dMonster, 0, sizeof(dMonster));
	ActiveMonsters[0] = andId;
	ActiveMonsters[1] = malId;
	ActiveMonsterCount = 2;

	auto moveMonster = [](Monster &m, Point pos) {
		dMonster[m.position.tile.x][m.position.tile.y] = 0;
		dMonster[m.position.future.x][m.position.future.y] = 0;
		m.position.tile = pos;
		m.position.future = pos;
		m.position.old = pos;
		dMonster[pos.x][pos.y] = static_cast<int16_t>(m.getId() + 1);
	};

	const Point andPos { 44, 44 };
	const Point malPos { 49, 44 }; // dist 5 from Andariel
	const Point p0Pos { 51, 44 };  // Player 0: ranged kiter, dist 7 from Andariel, dist 2 from Malakor
	const Point p1Pos { 43, 44 };  // Player 1: melee attacker, dist 1 from Andariel

	moveMonster(*andariel, andPos);
	moveMonster(*malakor, malPos);

	CreatePlayer(Players[1], HeroClass::Warrior);
	for (int p = 0; p < 2; ++p) {
		Players[p].plractive = true;
		Players[p].plrlevel = 24;
		Players[p].plrIsOnSetLevel = false;
		Players[p]._pLvlChanging = false;
		Players[p]._pLevel = 35;
		Players[p]._pHitPoints = 400 << 6;
		Players[p]._pMaxHP = 400 << 6;
	}
	Players[0].position.tile = p0Pos;
	Players[0].position.future = p0Pos;
	Players[0].position.old = p0Pos;
	Players[0]._pmode = PM_STAND;
	dPlayer[p0Pos.x][p0Pos.y] = 1;

	Players[1].position.tile = p1Pos;
	Players[1].position.future = p1Pos;
	Players[1].position.old = p1Pos;
	Players[1]._pmode = PM_ATTACK;
	dPlayer[p1Pos.x][p1Pos.y] = 2;

	// Mark arena visible and start Malakor focused on nearby ranged Player 0 (even after Player 0 hits Malakor).
	for (int x = 35; x <= 55; ++x) {
		for (int y = 35; y <= 55; ++y) {
			dFlags[x][y] |= DungeonFlag::Visible;
		}
	}
	andariel->activeForTicks = UINT8_MAX;
	andariel->mode = MonsterMode::Stand;
	malakor->activeForTicks = UINT8_MAX;
	malakor->mode = MonsterMode::Stand;
	malakor->enemy = 0;
	malakor->enemyPosition = p0Pos;
	malakor->position.last = p0Pos;
	M_StartHit(*malakor, Players[0], 10 << 6, false);
	malakor->mode = MonsterMode::Stand;

	const int startDistToP1 = std::max(std::abs(malakor->position.tile.x - p1Pos.x), std::abs(malakor->position.tile.y - p1Pos.y));
	int switchedOnTick = -1;
	int minDistToP1 = startDistToP1;
	int minDistToP0 = std::max(std::abs(malakor->position.tile.x - p0Pos.x), std::abs(malakor->position.tile.y - p0Pos.y));
	bool engagedP1 = false;

	for (int tick = 1; tick <= 160; ++tick) {
		// Keep Andariel anchored at andPos and Player 1 alive and swinging in melee so we isolate Malakor's target priority.
		moveMonster(*andariel, andPos);
		andariel->mode = MonsterMode::Stand;
		andariel->enemy = 1;
		Players[1]._pHitPoints = Players[1]._pMaxHP;
		Players[1]._pmode = PM_ATTACK;
		ProcessMonsters();
		if (switchedOnTick < 0 && malakor->enemy == 1) {
			switchedOnTick = tick;
		}
		EXPECT_EQ(malakor->enemy, 1) << "Malakor failed to prioritize Tier 1 melee attacker Player 1 on tick=" << tick
		                             << " malMode=" << static_cast<int>(malakor->mode)
		                             << " malFlags=" << malakor->flags
		                             << " and=(" << static_cast<int>(andariel->position.tile.x) << "," << static_cast<int>(andariel->position.tile.y) << ")"
		                             << " mal=(" << static_cast<int>(malakor->position.tile.x) << "," << static_cast<int>(malakor->position.tile.y) << ")";
		const int dP1 = std::max(std::abs(malakor->position.tile.x - p1Pos.x), std::abs(malakor->position.tile.y - p1Pos.y));
		const int dP0 = std::max(std::abs(malakor->position.tile.x - p0Pos.x), std::abs(malakor->position.tile.y - p0Pos.y));
		minDistToP1 = std::min(minDistToP1, dP1);
		minDistToP0 = std::min(minDistToP0, dP0);
		if (dP1 <= 2 || malakor->mode == MonsterMode::MeleeAttack || malakor->mode == MonsterMode::SpecialRangedAttack) {
			if (malakor->enemy == 1 && dP1 < startDistToP1)
				engagedP1 = true;
		}
	}

	std::printf("[MALAKOR_MP_PRIORITY] switchedOnTick=%d | startDistP1=%d | minDistP1=%d | minDistP0=%d | engagedP1=%d\n",
	    switchedOnTick, startDistToP1, minDistToP1, minDistToP0, engagedP1 ? 1 : 0);

	EXPECT_EQ(switchedOnTick, 1);
	EXPECT_LT(minDistToP1, startDistToP1);
	EXPECT_LE(minDistToP1, 3);
	EXPECT_EQ(minDistToP0, 2);
	EXPECT_TRUE(engagedP1);
}

TEST_F(AndarielCrypt4Test, MalakorAntiKiteEscortLeashAndPostDeathRelease)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	gbIsMultiplayer = true;
	gbActivePlayers = 1;
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	setlevel = false;

	std::memset(dPiece, 0, sizeof(dPiece));
	std::memset(dMonster, 0, sizeof(dMonster));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	std::memset(dObject, 0, sizeof(dObject));
	std::memset(dItem, 0, sizeof(dItem));
	std::memset(dFlags, 0, sizeof(dFlags));
	std::memset(dTransVal, 1, sizeof(dTransVal));
	for (int x = 20; x <= 75; ++x) {
		for (int y = 20; y <= 75; ++y) {
			dPiece[x][y] = 1;
		}
	}

	AndarielSanctuaryWorldCenter = { 40, 40 };
	AndarielSanctuaryWorldBounds = Rectangle { { 30, 30 }, { 21, 21 } };
	CryptUpStairsMegaPos = { -1, -1 };

	InitQuests();
	InitLevelMonsters();
	GetLevelMTypes();
	InitMonsters();

	Monster *andariel = nullptr;
	Monster *malakor = nullptr;
	int andId = -1;
	int malId = -1;
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		const int mid = ActiveMonsters[i];
		Monster &m = Monsters[mid];
		if (m.uniqueType == UniqueMonsterType::Andariel) {
			andariel = &m;
			andId = mid;
		} else if (m.isObsidianBalrogGuard()) {
			malakor = &m;
			malId = mid;
		}
	}
	ASSERT_NE(andariel, nullptr);
	ASSERT_NE(malakor, nullptr);

	// Isolate Andariel + Malakor in the open arena (remove unrelated floor scatter monsters).
	std::memset(dMonster, 0, sizeof(dMonster));
	ActiveMonsters[0] = andId;
	ActiveMonsters[1] = malId;
	ActiveMonsterCount = 2;

	auto moveMonster = [](Monster &m, Point pos) {
		dMonster[m.position.tile.x][m.position.tile.y] = 0;
		dMonster[m.position.future.x][m.position.future.y] = 0;
		m.position.tile = pos;
		m.position.future = pos;
		m.position.old = pos;
		dMonster[pos.x][pos.y] = static_cast<int16_t>(m.getId() + 1);
	};

	// Phase 1: Anti-Kite Escort Leash.
	// Place Andariel at (35,40), Malakor at (39,40) (dist 4), and a distant ranged player at (45,40) (dist 10).
	moveMonster(*andariel, { 35, 40 });
	moveMonster(*malakor, { 39, 40 });

	auto placePlayer0 = [&](Point pos) {
		std::memset(dPlayer, 0, sizeof(dPlayer));
		Players[0].plractive = true;
		Players[0].plrlevel = 24;
		Players[0].plrIsOnSetLevel = false;
		Players[0]._pLvlChanging = false;
		Players[0]._pHitPoints = 400 << 6;
		Players[0]._pmode = PM_STAND;
		Players[0].position.tile = pos;
		Players[0].position.future = pos;
		Players[0].position.old = pos;
		dPlayer[pos.x][pos.y] = 1;
	};
	placePlayer0({ 45, 40 });

	for (int x = 22; x <= 72; ++x) {
		for (int y = 22; y <= 72; ++y) {
			dFlags[x][y] |= DungeonFlag::Visible;
		}
	}
	andariel->activeForTicks = UINT8_MAX;
	andariel->mode = MonsterMode::Stand;
	malakor->activeForTicks = UINT8_MAX;
	malakor->mode = MonsterMode::Stand;

	int maxEscortDist = 0;
	for (int tick = 1; tick <= 120; ++tick) {
		// Keep Player 0 kiting at dist 10 from Andariel while Andariel advances.
		const Point kiterPos {
			std::min(72, andariel->position.tile.x + 10),
			andariel->position.tile.y
		};
		placePlayer0(kiterPos);
		ProcessMonsters();
		const int dist = std::max(
		    std::abs(malakor->position.tile.x - andariel->position.tile.x),
		    std::abs(malakor->position.tile.y - andariel->position.tile.y));
		maxEscortDist = std::max(maxEscortDist, dist);
		EXPECT_LE(dist, 6) << "Malakor drifted beyond escort leash (> 6) on tick=" << tick
		                   << " and=(" << andariel->position.tile.x << "," << andariel->position.tile.y << ")"
		                   << " mal=(" << malakor->position.tile.x << "," << malakor->position.tile.y << ")"
		                   << " p0=(" << Players[0].position.tile.x << "," << Players[0].position.tile.y << ")"
		                   << " malMode=" << static_cast<int>(malakor->mode)
		                   << " andMode=" << static_cast<int>(andariel->mode);
	}

	// Phase 2: Post-Death Release.
	// Kill Andariel; place Player 0 at dist 12 from Andariel's corpse and assert Malakor drops the tether and pursues.
	const Point corpsePos = andariel->position.tile;
	const Point distantPos = corpsePos + Displacement { 12, 0 };
	placePlayer0(distantPos);
	andariel->hitPoints = 0;
	andariel->mode = MonsterMode::Death;
	dMonster[corpsePos.x][corpsePos.y] = 0;

	const int preReleaseDistToPlayer = std::max(
	    std::abs(malakor->position.tile.x - distantPos.x),
	    std::abs(malakor->position.tile.y - distantPos.y));
	int maxDistFromCorpse = 0;
	int minDistToPlayerAfterDeath = preReleaseDistToPlayer;

	for (int tick = 1; tick <= 160; ++tick) {
		ProcessMonsters();
		const int distCorpse = std::max(
		    std::abs(malakor->position.tile.x - corpsePos.x),
		    std::abs(malakor->position.tile.y - corpsePos.y));
		const int distPlr = std::max(
		    std::abs(malakor->position.tile.x - distantPos.x),
		    std::abs(malakor->position.tile.y - distantPos.y));
		maxDistFromCorpse = std::max(maxDistFromCorpse, distCorpse);
		minDistToPlayerAfterDeath = std::min(minDistToPlayerAfterDeath, distPlr);
	}

	std::printf("[MALAKOR_LEASH_AND_RELEASE] maxEscortDistAlive=%d | postDeathMaxDistFromCorpse=%d | preReleaseDistPlr=%d | postDeathMinDistPlr=%d\n",
	    maxEscortDist, maxDistFromCorpse, preReleaseDistToPlayer, minDistToPlayerAfterDeath);

	EXPECT_LE(maxEscortDist, 6);
	EXPECT_GT(maxDistFromCorpse, 6) << "Malakor remained tethered after Andariel died";
	EXPECT_LT(minDistToPlayerAfterDeath, preReleaseDistToPlayer);
	EXPECT_LE(minDistToPlayerAfterDeath, 4);
}

TEST_F(AndarielCrypt4Test, Crypt4NormalMpAndSp256SeedSanctuarySweep)
{
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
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
	for (int i = 0; i < 217; ++i) {
		const uint16_t megaId = static_cast<uint16_t>(i + 1);
		const uint16_t sub = isWalkableCryptMega(megaId) ? 1U : 2U;
		pMegaTiles[i] = { sub, sub, sub, sub };
	}
	pMegaTiles[56 - 1] = { 157, 1, 1, 1 };
	pMegaTiles[46 - 1] = { 125, 1, 1, 1 };
	pMegaTiles[64 - 1] = { 183, 1, 1, 1 };

	constexpr uint32_t kNumSeeds = 256;
	for (bool isMp : { true, false }) {
		gbIsMultiplayer = isMp;
		int passed = 0;
		int minCheb = 999;
		int maxCheb = 0;
		int overlaps = 0;
		int lockstepPass = 0;

		for (uint32_t i = 0; i < kNumSeeds; ++i) {
			const uint32_t seed = 0x13579BDFU + (24U * 10007U + i) * 0x9E3779B9U;

			auto runSeed = [&](lvl_entry entry) -> std::pair<Point, Point> {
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

				Point andPos { -1, -1 };
				Point malPos { -1, -1 };
				for (size_t m = 0; m < ActiveMonsterCount; ++m) {
					const Monster &mon = Monsters[ActiveMonsters[m]];
					if (mon.uniqueType == UniqueMonsterType::Andariel)
						andPos = mon.position.tile;
					else if (mon.isObsidianBalrogGuard())
						malPos = mon.position.tile;
				}
				return { andPos, malPos };
			};

			const auto [andPos, malPos] = runSeed(ENTRY_MAIN);
			ASSERT_TRUE(InDungeonBounds(andPos));
			ASSERT_TRUE(InDungeonBounds(malPos));
			const int cheb = std::max(std::abs(malPos.x - andPos.x), std::abs(malPos.y - andPos.y));
			minCheb = std::min(minCheb, cheb);
			maxCheb = std::max(maxCheb, cheb);

			const bool inSanc = AndarielSanctuaryWorldBounds.contains(malPos);
			const bool overlap = (cheb <= 3) || (dObject[malPos.x][malPos.y] != 0)
			    || TileHasAny(dPiece[malPos.x][malPos.y], TileProperties::Solid);
			if (overlap)
				++overlaps;
			if (inSanc && cheb >= 4 && cheb <= 6 && !overlap)
				++passed;

			EXPECT_TRUE(inSanc);
			EXPECT_GE(cheb, 4);
			EXPECT_LE(cheb, 6);
			EXPECT_FALSE(overlap);

			if (isMp && i < 32U) {
				const auto [andPrev, malPrev] = runSeed(ENTRY_PREV);
				const auto [andTwarp, malTwarp] = runSeed(ENTRY_TWARPDN);
				if (andPos == andPrev && malPos == malPrev && andPos == andTwarp && malPos == malTwarp)
					++lockstepPass;
				EXPECT_EQ(andPos, andPrev);
				EXPECT_EQ(malPos, malPrev);
				EXPECT_EQ(andPos, andTwarp);
				EXPECT_EQ(malPos, malTwarp);
			}
		}

		std::printf("[NORMAL_%s_256_SWEEP] passed=%d/%u | cheb=%d..%d | overlaps=%d | lockstep32=%d/32\n",
		    isMp ? "MP" : "SP", passed, kNumSeeds, minCheb, maxCheb, overlaps, isMp ? lockstepPass : 0);
		EXPECT_EQ(passed, static_cast<int>(kNumSeeds));
		EXPECT_EQ(overlaps, 0);
		if (isMp) {
			EXPECT_EQ(lockstepPass, 32);
		}
	}
}

} // namespace
} // namespace devilution
