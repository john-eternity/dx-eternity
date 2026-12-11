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
#include "itemdat.h"
#include "levels/gendung.h"
#include "lighting.h"
#include "misdat.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "objects.h"
#include "options.h"
#include "player.h"
#include "spelldat.h"

namespace devilution {
namespace {

class DiabloAiTest : public ::testing::Test {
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
		currlevel = 16;
		leveltype = DTYPE_HELL;
		gbActivePlayers = 1;

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		SetupTestPlayer(0, HeroClass::Warrior, { 40, 40 }, 2000);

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

		// Fill an open walkable arena around (20..70, 20..70) with floor piece 1.
		for (int x = 20; x <= 70; ++x) {
			for (int y = 20; y <= 70; ++y) {
				dPiece[x][y] = 1;
			}
		}
		dPlayer[40][40] = 1;
	}

	void TearDown() override
	{
		InitMissiles();
		FreeMonsters();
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

	void SetupTestPlayer(int slot, HeroClass heroClass, Point pos, int hp)
	{
		Player &plr = Players[slot];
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
		plr.plrlevel = 16;
		plr.position.tile = pos;
		plr.position.future = pos;
		plr.position.old = pos;
		dPlayer[pos.x][pos.y] = static_cast<int8_t>(slot + 1);
	}

	size_t FindDiabloTypeIndex()
	{
		size_t diabloTypeIndex = LevelMonsterTypeCount;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == MT_DIABLO) {
				diabloTypeIndex = i;
				break;
			}
		}
		EXPECT_LT(diabloTypeIndex, LevelMonsterTypeCount);
		return diabloTypeIndex;
	}

	Monster &SpawnTestDiablo(Point pos, _difficulty diff)
	{
		sgGameInitInfo.nDifficulty = diff;
		currlevel = 16;
		leveltype = DTYPE_HELL;
		InitLevelMonsters();
		GetLevelMTypes();

		const size_t diabloTypeIndex = FindDiabloTypeIndex();
		Monster *monster = AddMonster(pos, Direction::South, diabloTypeIndex, true);
		EXPECT_NE(monster, nullptr);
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

TEST_F(DiabloAiTest, ProtocolBuildPinAndFrozenTableInvariants)
{
	EXPECT_EQ(realm::ProtocolVersion, 2U);
	EXPECT_EQ(realm::kClientBuildVersion, 0x0000090FU);
	EXPECT_EQ(NUM_MTYPES, 138);

	// Diablo's base MonstersData entry must remain untouched.
	const MonsterData &diablo = MonstersData[MT_DIABLO];
	EXPECT_EQ(diablo.hitPointsMinimum, 3333);
	EXPECT_EQ(diablo.hitPointsMaximum, 3333);
	EXPECT_EQ(diablo.level, 45);
	EXPECT_EQ(diablo.exp, 31666U);
	EXPECT_EQ(diablo.ai, MonsterAIID::Diablo);
	EXPECT_EQ(diablo.resistance, IMMUNE_MAGIC | RESIST_FIRE | RESIST_LIGHTNING);
	EXPECT_EQ(diablo.resistanceHell, IMMUNE_MAGIC | RESIST_FIRE | RESIST_LIGHTNING);

	// Verify MissileID::Firebolt uses MissileGraphicID::Fireball.
	EXPECT_EQ(GetMissileData(MissileID::Firebolt).mFileNum, MissileGraphicID::Fireball);
	EXPECT_EQ(GetMissileData(MissileID::BoneSpirit).mFileNum, MissileGraphicID::BoneSpirit);
	EXPECT_EQ(GetMissileData(MissileID::Guardian).mFileNum, MissileGraphicID::Guardian);
}

TEST_F(DiabloAiTest, ProceduralFireBoneSpiritTRNIs256BytesAndRemapsToFireRamps)
{
	const uint8_t *trn = GetDiabloFireBoneSpiritTRN();
	ASSERT_NE(trn, nullptr);

	EXPECT_EQ(trn[0], 0);
	EXPECT_EQ(trn[255], 0);
	for (size_t i = 0; i < 128; ++i) {
		EXPECT_EQ(trn[i], static_cast<uint8_t>(i));
	}

	const auto isFireIndex = [](uint8_t idx) {
		return (idx >= PAL8_RED && idx < PAL8_RED + 8)
		    || (idx >= PAL8_ORANGE && idx < PAL8_ORANGE + 8)
		    || (idx >= PAL16_YELLOW && idx < PAL16_YELLOW + 16)
		    || (idx >= PAL16_ORANGE && idx < PAL16_ORANGE + 16)
		    || (idx >= PAL16_RED && idx < PAL16_RED + 16);
	};

	for (size_t i = PAL8_BLUE; i < PAL8_BLUE + 8; ++i) {
		EXPECT_TRUE(isFireIndex(trn[i])) << "PAL8_BLUE index " << i << " mapped to " << static_cast<int>(trn[i]);
	}
	for (size_t i = PAL16_BLUE; i < PAL16_BLUE + 16; ++i) {
		EXPECT_TRUE(isFireIndex(trn[i])) << "PAL16_BLUE index " << i << " mapped to " << static_cast<int>(trn[i]);
	}
	for (size_t i = PAL16_GRAY; i < PAL16_GRAY + 15; ++i) {
		EXPECT_TRUE(isFireIndex(trn[i])) << "PAL16_GRAY index " << i << " mapped to " << static_cast<int>(trn[i]);
	}
	for (size_t i = PAL16_BEIGE; i < PAL16_BEIGE + 16; ++i) {
		EXPECT_TRUE(isFireIndex(trn[i])) << "PAL16_BEIGE index " << i << " mapped to " << static_cast<int>(trn[i]);
	}
}

TEST_F(DiabloAiTest, HighMonsterIdFireBoneSpiritIsOOBSafeBoundedAndFireResistible)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	InitLevelMonsters();
	GetLevelMTypes();

	// Place Diablo in a high monster slot (> MAX_PLRS) to catch any OOB Players[_misource] read.
	constexpr int HighMonsterId = 42;
	Monster &diablo = Monsters[HighMonsterId];
	diablo.levelType = static_cast<uint8_t>(FindDiabloTypeIndex());
	diablo.position.tile = { 30, 40 };
	diablo.position.future = { 30, 40 };
	diablo.position.old = { 30, 40 };
	diablo.direction = Direction::East;
	diablo.boneSpiritCooldown = 0;
	diablo.guardianCooldown = 0;

	// Move player out of aggro range to verify bounded lifespan without range reset or OOB read.
	std::memset(dPlayer, 0, sizeof(dPlayer));
	SetupTestPlayer(0, HeroClass::Warrior, { 68, 68 }, 2000);

	Missile *spirit = AddMissile({ 30, 40 }, { 38, 40 }, Direction::East, MissileID::BoneSpirit, TARGET_PLAYERS, HighMonsterId, 60, 0);
	ASSERT_NE(spirit, nullptr);
	EXPECT_TRUE(spirit->isFireBoneSpirit);
	EXPECT_EQ(spirit->_mirange, 90);
	EXPECT_EQ(spirit->_midam, 60);
	EXPECT_EQ(spirit->var3, 0);

	int prevRange = spirit->_mirange;
	bool exploded = false;
	for (int tick = 0; tick < 120 && !spirit->_miDelFlag; ++tick) {
		ProcessBoneSpirit(*spirit);
		EXPECT_EQ(spirit->_midam, 60); // Must never overwrite with monster->hitPoints >> 7
		if (!exploded) {
			if (spirit->_mimfnum == 8) {
				exploded = true;
			} else {
				EXPECT_LT(spirit->_mirange, prevRange); // Strictly counts down, never resets to 255
				prevRange = spirit->_mirange;
			}
		}
	}
	EXPECT_TRUE(spirit->_miDelFlag);

	// Verify gentle bounded homing: turn by at most 1 of 8 direction steps per turn interval.
	InitMissiles();
	std::memset(dPlayer, 0, sizeof(dPlayer));
	SetupTestPlayer(0, HeroClass::Warrior, { 35, 48 }, 2000); // South-ish of missile travelling East
	Missile *homing = AddMissile({ 35, 40 }, { 43, 40 }, Direction::East, MissileID::BoneSpirit, TARGET_PLAYERS, HighMonsterId, 60, 0);
	ASSERT_NE(homing, nullptr);
	const int initialDir = homing->_mimfnum;
	for (int tick = 0; tick < 7; ++tick) {
		ProcessBoneSpirit(*homing);
	}
	const int dirDiff = std::min((homing->_mimfnum - initialDir + 8) % 8, (initialDir - homing->_mimfnum + 8) % 8);
	EXPECT_LE(dirDiff, 1);

	// Verify Fire Bone Spirit deals flat fire-resistible damage (NOT 1/3 HP) and is reduced by _pFireResist.
	InitMissiles();
	std::memset(dPlayer, 0, sizeof(dPlayer));
	SetupTestPlayer(0, HeroClass::Warrior, { 32, 40 }, 2000);
	MyPlayer->_pArmorClass = 0;
	MyPlayer->_pDexterity = 0;
	MyPlayer->_pBlockFlag = false;
	MyPlayer->_pFireResist = 0;
	MyPlayer->_pMagResist = 75;

	int hitSeed = 0;
	for (int s = 1; s < 1000; ++s) {
		SetRndSeed(s);
		if (GenerateRnd(100) < 5) {
			hitSeed = s;
			break;
		}
	}
	ASSERT_GT(hitSeed, 0);

	Missile *hit0 = AddMissile({ 32, 40 }, { 33, 40 }, Direction::East, MissileID::BoneSpirit, TARGET_PLAYERS, HighMonsterId, 60, 0);
	ASSERT_NE(hit0, nullptr);
	SetRndSeed(hitSeed);
	ProcessBoneSpirit(*hit0);
	const int hpLossNoFireRes = (2000 << 6) - MyPlayer->_pHitPoints;
	EXPECT_GT(hpLossNoFireRes, 0);
	// Flat 60 damage (60 << 6 = 3840), nowhere near vanilla 1/3 of 2000 HP (~42666).
	EXPECT_LT(hpLossNoFireRes, 100 << 6);

	InitMissiles();
	MyPlayer->_pHitPoints = 2000 << 6;
	MyPlayer->_pFireResist = 75;
	MyPlayer->_pMagResist = 0;
	Missile *hit75 = AddMissile({ 32, 40 }, { 33, 40 }, Direction::East, MissileID::BoneSpirit, TARGET_PLAYERS, HighMonsterId, 60, 0);
	ASSERT_NE(hit75, nullptr);
	SetRndSeed(hitSeed);
	ProcessBoneSpirit(*hit75);
	const int hpLossHighFireRes = (2000 << 6) - MyPlayer->_pHitPoints;
	EXPECT_GT(hpLossHighFireRes, 0);
	EXPECT_LT(hpLossHighFireRes, hpLossNoFireRes);

	// Verify player-cast Bone Spirit remains vanilla (not Fire-colored, range 256).
	InitMissiles();
	Missile *playerSpirit = AddMissile({ 32, 40 }, { 38, 40 }, Direction::East, MissileID::BoneSpirit, TARGET_MONSTERS, 0, 0, 1);
	ASSERT_NE(playerSpirit, nullptr);
	EXPECT_FALSE(playerSpirit->isFireBoneSpirit);
	EXPECT_EQ(playerSpirit->_mirange, 256);
}

TEST_F(DiabloAiTest, HighMonsterIdGuardianIsOOBSafeCappedAtTwoAndFiresFirebolt)
{
	sgGameInitInfo.nDifficulty = DIFF_HELL;
	InitLevelMonsters();
	GetLevelMTypes();

	constexpr int HighMonsterId = 42;
	Monster &diablo = Monsters[HighMonsterId];
	diablo.levelType = static_cast<uint8_t>(FindDiabloTypeIndex());
	diablo.position.tile = { 35, 40 };
	diablo.position.future = { 35, 40 };
	diablo.position.old = { 35, 40 };

	std::memset(dPlayer, 0, sizeof(dPlayer));
	SetupTestPlayer(0, HeroClass::Sorcerer, { 40, 40 }, 1000);

	// 1st Guardian targeting player's tile must not spawn under player's feet.
	Missile *g1 = AddMissile({ 35, 40 }, { 40, 40 }, Direction::East, MissileID::Guardian, TARGET_PLAYERS, HighMonsterId, 44, 0);
	ASSERT_NE(g1, nullptr);
	EXPECT_NE(g1->position.tile, (Point { 40, 40 }));
	EXPECT_EQ(g1->_mirange, 200);
	EXPECT_EQ(CountActiveMonsterGuardians(), 1);

	// 2nd Guardian succeeds.
	Missile *g2 = AddMissile({ 35, 40 }, { 38, 42 }, Direction::East, MissileID::Guardian, TARGET_PLAYERS, HighMonsterId, 44, 0);
	ASSERT_NE(g2, nullptr);
	EXPECT_EQ(CountActiveMonsterGuardians(), 2);

	// 3rd Guardian must fizzle due to hard cap <= 2.
	Missile *g3 = AddMissile({ 35, 40 }, { 38, 38 }, Direction::East, MissileID::Guardian, TARGET_PLAYERS, HighMonsterId, 44, 0);
	EXPECT_EQ(g3, nullptr);
	EXPECT_EQ(CountActiveMonsterGuardians(), 2);

	// Process g1 until it fires a Firebolt at the player.
	bool firedFirebolt = false;
	for (int tick = 0; tick < 32; ++tick) {
		const size_t before = Missiles.size();
		ProcessGuardian(*g1);
		if (Missiles.size() > before) {
			const Missile &bolt = Missiles.back();
			if (bolt._mitype == MissileID::Firebolt) {
				EXPECT_EQ(bolt._micaster, TARGET_PLAYERS);
				EXPECT_EQ(bolt._misource, HighMonsterId);
				EXPECT_EQ(bolt._midam, 44);
				firedFirebolt = true;
				break;
			}
		}
	}
	EXPECT_TRUE(firedFirebolt);

	// Edge bounds check: Guardian near dungeon border must not crash when scanning +-6 offsets.
	InitMissiles();
	dPiece[1][1] = 1;
	dPiece[2][1] = 1;
	Missile *edgeG = AddMissile({ 1, 1 }, { 2, 1 }, Direction::East, MissileID::Guardian, TARGET_PLAYERS, HighMonsterId, 44, 0);
	ASSERT_NE(edgeG, nullptr);
	edgeG->_mirange = 17; // Next tick hits % 16 == 0 scan
	ProcessGuardian(*edgeG);
}

TEST_F(DiabloAiTest, DistanceBasedRangedPrioritizationForBoneSpiritNeverClassBased)
{
	// Case 1: Sorcerer at melee range (dist 2), Warrior at ranged distance (dist 8) -> MUST target Warrior (dist 8)!
	gbActivePlayers = 2;
	std::memset(dPlayer, 0, sizeof(dPlayer));
	SetupTestPlayer(0, HeroClass::Sorcerer, { 42, 40 }, 2000); // dist 2
	SetupTestPlayer(1, HeroClass::Warrior, { 48, 40 }, 2000);  // dist 8

	Monster &diablo = SpawnTestDiablo({ 40, 40 }, DIFF_HELL);
	diablo.activeForTicks = UINT8_MAX;
	diablo.enemy = 0;
	diablo.enemyPosition = { 42, 40 };
	diablo.position.last = { 42, 40 };
	for (int x = 35; x <= 55; ++x) {
		for (int y = 35; y <= 45; ++y) {
			dFlags[x][y] |= DungeonFlag::Visible;
		}
	}

	SetRndSeed(12345);
	ProcessMonsters();

	const Missile *spirit = nullptr;
	for (const Missile &m : Missiles) {
		if (m._mitype == MissileID::BoneSpirit) {
			spirit = &m;
			break;
		}
	}
	ASSERT_NE(spirit, nullptr);
	EXPECT_TRUE(spirit->isFireBoneSpirit);
	EXPECT_EQ(spirit->var4, 48);
	EXPECT_EQ(spirit->var5, 40);
	EXPECT_GE(diablo.boneSpiritCooldown, 100);
	EXPECT_LT(diablo.boneSpiritCooldown, 140);

	// Case 2: Warrior at dist 6, Rogue at dist 11 -> MUST pick furthest valid target (dist 11).
	InitMissiles();
	std::memset(dMonster, 0, sizeof(dMonster));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	SetupTestPlayer(0, HeroClass::Warrior, { 46, 40 }, 2000); // dist 6
	SetupTestPlayer(1, HeroClass::Rogue, { 51, 40 }, 2000);   // dist 11

	Monster &diablo2 = SpawnTestDiablo({ 40, 40 }, DIFF_HELL);
	diablo2.activeForTicks = UINT8_MAX;
	diablo2.enemy = 0;
	diablo2.enemyPosition = { 46, 40 };
	diablo2.position.last = { 46, 40 };

	SetRndSeed(12345);
	ProcessMonsters();

	const Missile *spirit2 = nullptr;
	for (const Missile &m : Missiles) {
		if (m._mitype == MissileID::BoneSpirit) {
			spirit2 = &m;
			break;
		}
	}
	ASSERT_NE(spirit2, nullptr);
	EXPECT_EQ(spirit2->var4, 51);
	EXPECT_EQ(spirit2->var5, 40);

	// Case 3: All alive players within melee range (dist <= 3) -> MUST skip Bone Spirit.
	InitMissiles();
	std::memset(dMonster, 0, sizeof(dMonster));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	SetupTestPlayer(0, HeroClass::Warrior, { 42, 40 }, 2000); // dist 2
	SetupTestPlayer(1, HeroClass::Sorcerer, { 43, 41 }, 2000); // dist 3

	Monster &diablo3 = SpawnTestDiablo({ 40, 40 }, DIFF_HELL);
	diablo3.activeForTicks = UINT8_MAX;
	diablo3.enemy = 0;
	diablo3.enemyPosition = { 42, 40 };
	diablo3.position.last = { 42, 40 };
	diablo3.guardianCooldown = 100; // Isolate Bone Spirit skip

	SetRndSeed(12345);
	ProcessMonsters();

	for (const Missile &m : Missiles) {
		EXPECT_NE(m._mitype, MissileID::BoneSpirit);
	}
	EXPECT_EQ(diablo3.boneSpiritCooldown, 0);
}

TEST_F(DiabloAiTest, AiDiabloDeterminismCooldownsGuardianCapAndFallbackCadence)
{
	struct SimTrace {
		std::vector<Point> positions;
		std::vector<MonsterMode> modes;
		std::vector<uint16_t> spiritCds;
		std::vector<uint16_t> guardCds;
		size_t boneSpiritsSpawned = 0;
		size_t guardiansSpawned = 0;
		size_t apocSpawned = 0;
		int maxActiveGuardians = 0;
	};

	const auto runSim = [&](uint32_t seed) -> SimTrace {
		SimTrace trace {};
		SetRndSeed(static_cast<int32_t>(seed));
		InitLighting();
		InitMissiles();
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dFlags, 0, sizeof(dFlags));
		gbActivePlayers = 2;
		SetupTestPlayer(0, HeroClass::Warrior, { 41, 40 }, 10000); // melee range
		SetupTestPlayer(1, HeroClass::Rogue, { 48, 40 }, 10000);   // ranged (dist 8)

		Monster &diablo = SpawnTestDiablo({ 40, 40 }, DIFF_HELL);
		EXPECT_EQ(diablo.boneSpiritCooldown, 0);
		EXPECT_EQ(diablo.guardianCooldown, 0);
		diablo.activeForTicks = UINT8_MAX;
		diablo.enemy = 0;
		diablo.enemyPosition = { 41, 40 };
		diablo.position.last = { 41, 40 };

		for (int x = 30; x <= 55; ++x) {
			for (int y = 30; y <= 55; ++y) {
				dFlags[x][y] |= DungeonFlag::Visible;
			}
		}

		for (int tick = 0; tick < 360; ++tick) {
			const size_t prevMissiles = Missiles.size();
			ProcessMonsters();

			size_t idx = 0;
			for (const Missile &m : Missiles) {
				if (idx >= prevMissiles) {
					EXPECT_NE(m._mitype, MissileID::StoneCurse);
					if (m._mitype == MissileID::BoneSpirit) {
						EXPECT_TRUE(m.isFireBoneSpirit);
						EXPECT_GE(m._midam, 60);
						EXPECT_LE(m._midam, 84);
						trace.boneSpiritsSpawned++;
					} else if (m._mitype == MissileID::Guardian) {
						EXPECT_GE(m._midam, 36);
						EXPECT_LE(m._midam, 52);
						trace.guardiansSpawned++;
					} else if (m._mitype == MissileID::DiabloApocalypse || m._mitype == MissileID::DiabloApocalypseBoom) {
						trace.apocSpawned++;
					}
				}
				idx++;
			}

			const int activeGuards = CountActiveMonsterGuardians();
			EXPECT_LE(activeGuards, 2);
			trace.maxActiveGuardians = std::max(trace.maxActiveGuardians, activeGuards);

			trace.positions.push_back(diablo.position.tile);
			trace.modes.push_back(diablo.mode);
			trace.spiritCds.push_back(diablo.boneSpiritCooldown);
			trace.guardCds.push_back(diablo.guardianCooldown);
		}
		return trace;
	};

	const SimTrace a = runSim(987654U);
	const SimTrace b = runSim(987654U);

	// Bit-exact lockstep determinism across identical seeds.
	EXPECT_EQ(a.positions, b.positions);
	EXPECT_EQ(a.modes, b.modes);
	EXPECT_EQ(a.spiritCds, b.spiritCds);
	EXPECT_EQ(a.guardCds, b.guardCds);
	EXPECT_EQ(a.boneSpiritsSpawned, b.boneSpiritsSpawned);
	EXPECT_EQ(a.guardiansSpawned, b.guardiansSpawned);
	EXPECT_EQ(a.apocSpawned, b.apocSpawned);

	EXPECT_GT(a.boneSpiritsSpawned, 0U);
	EXPECT_GT(a.guardiansSpawned, 0U);
	EXPECT_LE(a.maxActiveGuardians, 2);
	EXPECT_GT(a.apocSpawned, 0U);
}

TEST_F(DiabloAiTest, DifficultyScaledFireDamageAcrossAllFourDifficulties)
{
	struct ExpectedRange {
		_difficulty diff;
		int spiritMin;
		int spiritMax;
		int guardMin;
		int guardMax;
	};
	constexpr std::array<ExpectedRange, 4> kRanges = { {
	    { DIFF_NORMAL, 24, 36, 14, 22 },
	    { DIFF_NIGHTMARE, 40, 58, 24, 36 },
	    { DIFF_HELL, 60, 84, 36, 52 },
	    { DIFF_TORMENT, 80, 110, 48, 68 },
	} };

	for (const ExpectedRange &r : kRanges) {
		InitMissiles();
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dFlags, 0, sizeof(dFlags));
		gbActivePlayers = 1;
		SetupTestPlayer(0, HeroClass::Rogue, { 48, 40 }, 5000);
		for (int x = 35; x <= 52; ++x) {
			for (int y = 35; y <= 45; ++y) {
				dFlags[x][y] |= DungeonFlag::Visible;
			}
		}

		Monster &diablo = SpawnTestDiablo({ 40, 40 }, r.diff);
		diablo.activeForTicks = UINT8_MAX;
		diablo.enemy = 0;
		diablo.enemyPosition = { 48, 40 };
		diablo.position.last = { 48, 40 };

		// Tick 1 casts Fire Bone Spirit.
		SetRndSeed(4242);
		ProcessMonsters();
		int spiritDam = -1;
		for (const Missile &m : Missiles) {
			if (m._mitype == MissileID::BoneSpirit) {
				spiritDam = m._midam;
			}
		}
		ASSERT_GE(spiritDam, r.spiritMin);
		ASSERT_LE(spiritDam, r.spiritMax);

		// Reset to Stand with Bone Spirit on cooldown -> casts Guardian.
		diablo.mode = MonsterMode::Stand;
		diablo.boneSpiritCooldown = 100;
		diablo.guardianCooldown = 0;
		ProcessMonsters();
		int guardDam = -1;
		for (const Missile &m : Missiles) {
			if (m._mitype == MissileID::Guardian) {
				guardDam = m._midam;
			}
		}
		ASSERT_GE(guardDam, r.guardMin);
		ASSERT_LE(guardDam, r.guardMax);
	}
}

} // namespace
} // namespace devilution
