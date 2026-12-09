#include <cstdint>
#include <cstring>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/random.hpp"
#include "init.h"
#include "levels/gendung.h"
#include "lighting.h"
#include "missiles.h"
#include "monster.h"
#include "multi.h"
#include "objects.h"
#include "player.h"

namespace devilution {
namespace {

class MonsterFireballSplashTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsHellfire_ = gbIsHellfire;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsSpawn_ = gbIsSpawn;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevSetLevel_ = setlevel;
		prevDifficulty_ = sgGameInitInfo.nDifficulty;

		HeadlessMode = true;
		gbIsHellfire = true;
		gbIsMultiplayer = true;
		gbIsSpawn = false;
		setlevel = false;
		currlevel = 24;
		leveltype = DTYPE_CRYPT;
		sgGameInitInfo.nDifficulty = DIFF_NORMAL;

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		CreatePlayer(*MyPlayer, HeroClass::Sorcerer);
		MyPlayer->_pLevel = 30;
		MyPlayer->_pHitPoints = 500 << 6;
		MyPlayer->_pMaxHP = 500 << 6;
		MyPlayer->_pHPBase = 500 << 6;
		MyPlayer->_pMaxHPBase = 500 << 6;
		MyPlayer->_pFireResist = 0;
		MyPlayer->_pIFlags = ItemSpecialEffect::None;
		MyPlayer->_pIGetHit = 0;
		MyPlayer->_pBlockFlag = false;
		MyPlayer->plrlevel = 24;

		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dTransVal, 1, sizeof(dTransVal));
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[2] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;

		for (int x = 25; x <= 55; ++x) {
			for (int y = 25; y <= 55; ++y) {
				dPiece[x][y] = 1;
			}
		}

		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		LevelMonsterTypeCount = 1;
		LevelMonsterTypes[0] = {};
		LevelMonsterTypes[0].type = MT_HELLBAT;
		LevelMonsterTypes[0].placeFlags = PLACE_SCATTER;
		LevelMonsterTypes[0].data = &MonstersData[MT_HELLBAT];
	}

	void TearDown() override
	{
		InitMissiles();
		FreeMonsters();
		HeadlessMode = prevHeadless_;
		gbIsHellfire = prevIsHellfire_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsSpawn = prevIsSpawn_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		setlevel = prevSetLevel_;
		sgGameInitInfo.nDifficulty = prevDifficulty_;
	}

	Monster &SpawnHellbat(Point pos, int dmgMin, int dmgMax, uint16_t resistance = 0)
	{
		size_t typeIdx = 0;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == MT_HELLBAT) {
				typeIdx = i;
				break;
			}
		}
		Monster *m = AddMonster(pos, Direction::South, typeIdx, true);
		EXPECT_NE(m, nullptr);
		m->minDamage = dmgMin;
		m->maxDamage = dmgMax;
		m->hitPoints = 1000 << 6;
		m->maxHitPoints = 1000 << 6;
		m->resistance = resistance;
		m->armorClass = 0;
		dMonster[pos.x][pos.y] = static_cast<int>(m->getId() + 1);
		return *m;
	}

	void PlacePlayerAt(Point pos)
	{
		std::memset(dPlayer, 0, sizeof(dPlayer));
		MyPlayer->position.tile = pos;
		MyPlayer->position.future = pos;
		MyPlayer->position.old = pos;
		MyPlayer->_pHitPoints = 500 << 6;
		MyPlayer->_pMaxHP = 500 << 6;
		MyPlayer->_pHPBase = 500 << 6;
		MyPlayer->_pMaxHPBase = 500 << 6;
		MyPlayer->_pFireResist = 0;
		MyPlayer->_pBlockFlag = false;
		MyPlayer->_pInvincible = false;
		dPlayer[pos.x][pos.y] = static_cast<int8_t>(MyPlayerId + 1);
	}

	void StepFireballUntilExploded(Missile &missile)
	{
		for (int tick = 0; tick < 64 && missile._miAnimType != MissileGraphicID::BigExplosion && !missile._miDelFlag; ++tick) {
			ProcessFireball(missile);
		}
		EXPECT_EQ(missile._miAnimType, MissileGraphicID::BigExplosion);
	}

	bool prevHeadless_ = false;
	bool prevIsHellfire_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsSpawn_ = false;
	uint8_t prevCurrLevel_ = 0;
	dungeon_type prevLevelType_ = DTYPE_TOWN;
	bool prevSetLevel_ = false;
	_difficulty prevDifficulty_ = DIFF_NORMAL;
};

TEST_F(MonsterFireballSplashTest, MonsterFireballDirectHitDeals150Percent)
{
	SetRndSeed(42);
	Monster &bat = SpawnHellbat({ 35, 40 }, 30, 30);
	PlacePlayerAt({ 38, 40 });

	const int hpBefore = MyPlayer->_pHitPoints;
	Missile *m = AddMissile({ 35, 40 }, { 38, 40 }, Direction::East, MissileID::Fireball, TARGET_PLAYERS, static_cast<int>(bat.getId()), 0, 0);
	ASSERT_NE(m, nullptr);

	StepFireballUntilExploded(*m);

	// 100% direct (30) + 50% splash (15) = 45 HP (45 << 6).
	const int damageTaken = hpBefore - MyPlayer->_pHitPoints;
	EXPECT_EQ(damageTaken, 45 << 6);
}

TEST_F(MonsterFireballSplashTest, MonsterFireballWallSplashDeals50Percent)
{
	SetRndSeed(42);
	Monster &bat = SpawnHellbat({ 35, 40 }, 30, 30);
	// Wall at (38, 40); player stands adjacent at (38, 41) so only splash hits.
	dPiece[38][40] = 2;
	PlacePlayerAt({ 38, 41 });

	const int hpBefore = MyPlayer->_pHitPoints;
	Missile *m = AddMissile({ 35, 40 }, { 38, 40 }, Direction::East, MissileID::Fireball, TARGET_PLAYERS, static_cast<int>(bat.getId()), 0, 0);
	ASSERT_NE(m, nullptr);

	StepFireballUntilExploded(*m);

	// 0% direct + 50% splash (15) = 15 HP (15 << 6).
	const int damageTaken = hpBefore - MyPlayer->_pHitPoints;
	EXPECT_EQ(damageTaken, 15 << 6);
}

TEST_F(MonsterFireballSplashTest, MonsterFireballSmallDamageClampsToAtLeastOne)
{
	SetRndSeed(42);
	Monster &bat = SpawnHellbat({ 35, 40 }, 1, 1);
	PlacePlayerAt({ 38, 40 });

	const int hpBefore = MyPlayer->_pHitPoints;
	Missile *m = AddMissile({ 35, 40 }, { 38, 40 }, Direction::East, MissileID::Fireball, TARGET_PLAYERS, static_cast<int>(bat.getId()), 0, 0);
	ASSERT_NE(m, nullptr);

	StepFireballUntilExploded(*m);

	// Direct (1) + clamped splash (max(1, 1/2) = 1) = 2 HP (2 << 6).
	const int damageTaken = hpBefore - MyPlayer->_pHitPoints;
	EXPECT_EQ(damageTaken, 2 << 6);
}

TEST_F(MonsterFireballSplashTest, PlayerFireballUnchangedAt200PercentDirectAnd100PercentSplash)
{
	SetRndSeed(42);
	PlacePlayerAt({ 35, 40 });
	MyPlayer->_pMagic = 250;
	Monster &directTarget = SpawnHellbat({ 38, 40 }, 30, 30, 0);
	Monster &splashTarget = SpawnHellbat({ 38, 41 }, 30, 30, 0);

	const int directHpBefore = directTarget.hitPoints;
	const int splashHpBefore = splashTarget.hitPoints;

	Missile *m = AddMissile({ 35, 40 }, { 38, 40 }, Direction::East, MissileID::Fireball, TARGET_MONSTERS, MyPlayerId, 0, 0);
	ASSERT_NE(m, nullptr);
	m->_midam = 40;

	StepFireballUntilExploded(*m);

	// Player-cast Fireball: 100% direct + 100% splash = 80 HP on direct target, 40 HP on adjacent splash target.
	EXPECT_EQ(directHpBefore - directTarget.hitPoints, 80 << 6);
	EXPECT_EQ(splashHpBefore - splashTarget.hitPoints, 40 << 6);
}

} // namespace
} // namespace devilution
