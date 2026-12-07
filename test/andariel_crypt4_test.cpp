#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/palette.h"
#include "engine/random.hpp"
#include "engine/trn.hpp"
#include "init.h"
#include "levels/crypt.h"
#include "levels/drlg_l1.h"
#include "levels/gendung.h"
#include "lighting.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "objects.h"
#include "player.h"
#include "quests.h"

namespace devilution {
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
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000908U);
	EXPECT_EQ(NUM_MTYPES, 138);

	const size_t idx = static_cast<size_t>(UniqueMonsterType::Andariel);
	EXPECT_EQ(idx, 100U);

	const UniqueMonsterData &andariel = UniqueMonstersData[idx];
	EXPECT_EQ(andariel.mtype, MT_SOLBRNR);
	EXPECT_STREQ(andariel.mName, "Andariel");
	EXPECT_STREQ(andariel.mTrnName, "andariel");
	EXPECT_EQ(andariel.mlevel, 0);
	EXPECT_EQ(andariel.mmaxhp, 1200);
	EXPECT_EQ(andariel.mAi, MonsterAIID::Succubus);
	EXPECT_EQ(andariel.mint, 3);
	EXPECT_EQ(andariel.mMinDamage, 35);
	EXPECT_EQ(andariel.mMaxDamage, 55);
	EXPECT_EQ(andariel.mMagicRes, IMMUNE_MAGIC | RESIST_LIGHTNING);
	EXPECT_EQ(andariel.monsterPack, UniqueMonsterPack::None);
	EXPECT_EQ(andariel.customToHit, 0);
	EXPECT_EQ(andariel.customArmorClass, 0);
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
	    { DIFF_NORMAL, "Normal", 1200, 35U, 9288U },
	    { DIFF_NIGHTMARE, "Nightmare", 3700, 50U, 22576U },
	    { DIFF_HELL, "Hell", 5000, 65U, 45152U },
	    { DIFF_TORMENT, "Torment", 6500, 84U, 58696U },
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
		EXPECT_EQ(foundAndariel->resistance, IMMUNE_MAGIC | RESIST_LIGHTNING);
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
	EXPECT_GE(wall->_midam, 16 << 3);
	EXPECT_LE(wall->_midam, 26 << 3);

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

	// Fire hit: 100 damage -> 100 << 6 = 6400 -> * 3 / 2 = 9600 (150 HP), NOT 14400 (225 HP double-multiplied).
	andariel.hitPoints = baseHp;
	SetRndSeed(hitSeed);
	ASSERT_TRUE(MonsterTrapHit(mid, 100, 100, 0, MissileID::Firebolt, DamageType::Fire, false));
	EXPECT_EQ(baseHp - andariel.hitPoints, 150 << 6);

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

	// 2. Verify MonsterMHit() via player Fireball / FireWall missile collision -> exact 1.5x single-multiplication.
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
	EXPECT_EQ(baseHp - andariel.hitPoints, 150 << 6);
}

} // namespace
} // namespace devilution
