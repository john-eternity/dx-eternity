#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/animationinfo.h"
#include "engine/random.hpp"
#include "init.h"
#include "itemdat.h"
#include "items.h"
#include "levels/gendung.h"
#include "lighting.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "options.h"
#include "player.h"
#include "playerdat.hpp"
#include "spelldat.h"
#include "spells.h"

namespace devilution {
namespace {

_item_indexes FindBaseItemByUniqueType(unique_base_item baseId)
{
	for (int i = 0; i <= IDI_LAST; ++i) {
		if (AllItemsList[i].iItemId == baseId) {
			return static_cast<_item_indexes>(i);
		}
	}
	return IDI_NONE;
}

class BalanceSerenity090cTest : public ::testing::Test {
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
		gbIsHellfire = false;
		gbIsMultiplayer = true;
		gbIsClosedRealm = false;
		gbIsSpawn = false;
		gbVanilla = false;
		setlevel = false;
		currlevel = 16;
		leveltype = DTYPE_HELL;
		sgGameInitInfo.nDifficulty = DIFF_HELL;
		gbActivePlayers = 1;

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		CreatePlayer(*MyPlayer, HeroClass::Monk);
		MyPlayer->plractive = true;
		MyPlayer->plrlevel = currlevel;
		MyPlayer->position.tile = { 40, 40 };
		MyPlayer->position.future = { 40, 40 };
		MyPlayer->position.old = { 40, 40 };

		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		ClearUniqueItemFlags();

		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dItem, 0, sizeof(dItem));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dTransVal, 1, sizeof(dTransVal));
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[2] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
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
		ClearUniqueItemFlags();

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

	Monster &SpawnMonsterOfType(_monster_id mtype, Point pos)
	{
		size_t typeIdx = LevelMonsterTypeCount;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == mtype) {
				typeIdx = i;
				break;
			}
		}
		if (typeIdx == LevelMonsterTypeCount) {
			typeIdx = LevelMonsterTypeCount++;
			LevelMonsterTypes[typeIdx].type = mtype;
			LevelMonsterTypes[typeIdx].data = &MonstersData[mtype];
			LevelMonsterTypes[typeIdx].placeFlags = PLACE_SCATTER;
		}
		Monster *monster = AddMonster(pos, Direction::South, typeIdx, true);
		EXPECT_NE(monster, nullptr);
		monster->position.tile = pos;
		monster->position.future = pos;
		monster->position.old = pos;
		monster->mode = MonsterMode::Stand;
		dMonster[pos.x][pos.y] = static_cast<int>(monster->getId() + 1);
		return *monster;
	}

	Monster &SpawnAndarielAt(Point pos)
	{
		Monster &m = SpawnMonsterOfType(MT_SOLBRNR, pos);
		const auto &andarielData = UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::Andariel)];
		PrepareUniqueMonst(m, UniqueMonsterType::Andariel, 0, 0, andarielData);
		m.position.tile = pos;
		m.position.future = pos;
		m.position.old = pos;
		dMonster[pos.x][pos.y] = static_cast<int>(m.getId() + 1);
		return m;
	}

	Item MakeUnique(_unique_items uid, Player &owner)
	{
		const _item_indexes baseIdx = FindBaseItemByUniqueType(UniqueItems[uid].UIItemId);
		EXPECT_NE(baseIdx, IDI_NONE);
		Item item {};
		RecreateItem(owner, item, baseIdx, static_cast<uint16_t>(CF_UNIQUE | 16), static_cast<uint32_t>(uid), UniqueItems[uid].UIValue, false);
		item._iIdentified = true;
		item._iStatFlag = true;
		return item;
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

// ============================================================================
// 1. Frozen Engine Table Counts, Build Pin, Andariel & MT_REAPER Parity
// ============================================================================

TEST_F(BalanceSerenity090cTest, BuildPinFrozenTablesAndMonsterParity)
{
	EXPECT_EQ(realm::ProtocolVersion, 2U);
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000913U);
	EXPECT_FALSE(gbIsHellfire);

	// Frozen table counts (AllItemsList == 170 and UniqueItems == 115 are also static_asserted in itemdat.cpp)
	EXPECT_EQ(static_cast<int>(IDI_LAST), 167);
	size_t activeUniqueCount = 0;
	while (UniqueItems[activeUniqueCount].UIItemId != UITYPE_INVALID) {
		activeUniqueCount++;
	}
	EXPECT_EQ(activeUniqueCount, 114U); // 114 active (0..113) + 1 UITYPE_INVALID sentinel == 115
	EXPECT_EQ(MAX_SPELLS, 52);
	EXPECT_EQ(NUM_MTYPES, 138);

	// P0-7: Torment/Hell Andariel AC = 90 & RESIST_FIRE | RESIST_LIGHTNING | IMMUNE_MAGIC
	const UniqueMonsterData &andariel = UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::Andariel)];
	EXPECT_EQ(andariel.customArmorClass, 90);
	EXPECT_EQ(andariel.mMagicRes, IMMUNE_MAGIC | RESIST_FIRE | RESIST_LIGHTNING);

	// P1-1: Crypt 4 MT_REAPER resistanceHell has RESIST_LIGHTNING (NOT IMMUNE_LIGHTNING)
	const uint16_t reaperHellRes = MonstersData[MT_REAPER].resistanceHell;
	EXPECT_EQ(reaperHellRes, IMMUNE_MAGIC | IMMUNE_FIRE | RESIST_LIGHTNING);
	EXPECT_NE(reaperHellRes & RESIST_LIGHTNING, 0U);
	EXPECT_EQ(reaperHellRes & IMMUNE_LIGHTNING, 0U);
}

// ============================================================================
// 2. Monster Fireball Splash Nerf (Direct = 100%, 3x3 Splash = 50% w/ Floor 1;
//    Player-Cast Direct & Splash = 100%)
// ============================================================================

TEST_F(BalanceSerenity090cTest, MonsterFireballSplashNerfAndPlayerFireballUnchanged)
{
	// MT_ARCHLICH has base mLevel=30 -> level(DIFF_HELL)=60 so PlayerMHit always hits a Lv 1 player.
	Monster &caster = SpawnMonsterOfType(MT_ARCHLICH, { 35, 40 });
	caster.minDamage = 40;
	caster.maxDamage = 40;
	ASSERT_GE(caster.level(DIFF_HELL), 50);

	auto resetPlayerAt = [&](Player &p, Point pos) {
		p = {};
		CreatePlayer(p, HeroClass::Warrior);
		p.plractive = true;
		p.plrlevel = currlevel;
		p._pLevel = 1;
		p._pHitPoints = 1000 << 6;
		p._pMaxHP = 1000 << 6;
		p._pHPBase = 1000 << 6;
		p._pMaxHPBase = 1000 << 6;
		p._pFireResist = 0;
		p._pBlockFlag = false;
		p._pInvincible = false;
		p.position.tile = pos;
		p.position.future = pos;
		p.position.old = pos;
	};

	auto fireAndDetonate = [&](Point src, Point dst, mienemy_type casterMode, int sourceId, int midam) {
		InitMissiles();
		Missile *fb = AddMissile(src, dst, GetDirection(src, dst), MissileID::Fireball, casterMode, sourceId, midam, 0);
		ASSERT_NE(fb, nullptr);
		fb->_midam = midam;
		SetRndSeed(42);
		for (int tick = 0; tick < 20; ++tick) {
			if (fb->_miAnimType == MissileGraphicID::BigExplosion || fb->_miDelFlag) {
				break;
			}
			ProcessFireball(*fb);
		}
		EXPECT_EQ(fb->_miAnimType, MissileGraphicID::BigExplosion);
	};

	// (a) Monster-cast Fireball: solid wall at (42,40), player adjacent at (42,41) -> 3x3 splash ONLY = 50% (20 HP).
	std::memset(dPlayer, 0, sizeof(dPlayer));
	dPiece[42][40] = 2; // Solid + BlockMissile wall
	resetPlayerAt(Players[0], { 42, 41 });
	dPlayer[42][41] = 1;
	fireAndDetonate({ 40, 40 }, { 42, 40 }, TARGET_PLAYERS, static_cast<int>(caster.getId()), 40);
	EXPECT_EQ((1000 << 6) - Players[0]._pHitPoints, 20 << 6)
	    << "Monster-cast Fireball 3x3 splash must deal 50% damage (20 HP)";

	// (b) Monster-cast Fireball direct impact on MyPlayer at (42,40) (open floor):
	//     direct = 100% (40 HP) + NoDirection splash = 50% (20 HP) = 60 HP total.
	dPiece[42][40] = 1;
	std::memset(dPlayer, 0, sizeof(dPlayer));
	resetPlayerAt(Players[0], { 42, 40 });
	dPlayer[42][40] = 1;
	fireAndDetonate({ 40, 40 }, { 42, 40 }, TARGET_PLAYERS, static_cast<int>(caster.getId()), 40);
	EXPECT_EQ((1000 << 6) - Players[0]._pHitPoints, 60 << 6)
	    << "Direct hit (100% = 40) + splash (50% = 20) = 60 HP";

	// (b2) Monster-cast Fireball impacts another player at (42,40) while MyPlayer stands adjacent at (42,41):
	//      MyPlayer takes ONLY 50% splash (20 HP).
	std::memset(dPlayer, 0, sizeof(dPlayer));
	resetPlayerAt(Players[0], { 42, 41 });
	resetPlayerAt(Players[1], { 42, 40 });
	dPlayer[42][41] = 1;
	dPlayer[42][40] = 2;
	fireAndDetonate({ 40, 40 }, { 42, 40 }, TARGET_PLAYERS, static_cast<int>(caster.getId()), 40);
	EXPECT_EQ((1000 << 6) - Players[0]._pHitPoints, 20 << 6)
	    << "Adjacent MyPlayer takes 50% splash (20 HP)";

	// (c) Boundary test: minDam = 1, maxDam = 1 -> splashMin = max(1, 1/2) = 1, splashMax = 1 (never 0!).
	caster.minDamage = 1;
	caster.maxDamage = 1;
	dPiece[42][40] = 2; // Wall
	std::memset(dPlayer, 0, sizeof(dPlayer));
	resetPlayerAt(Players[0], { 42, 41 });
	dPlayer[42][41] = 1;
	fireAndDetonate({ 40, 40 }, { 42, 40 }, TARGET_PLAYERS, static_cast<int>(caster.getId()), 1);
	EXPECT_EQ((1000 << 6) - Players[0]._pHitPoints, 1 << 6)
	    << "Monster Fireball splash must floor at 1 damage when minDam == 1";

	// (d) Negative test: Player-cast Fireball (TARGET_MONSTERS) direct AND 3x3 splash remain 100%!
	dPiece[42][40] = 1;
	std::memset(dPlayer, 0, sizeof(dPlayer));
	resetPlayerAt(Players[0], { 38, 40 });
	Players[0]._pClass = HeroClass::Sorcerer;
	Players[0]._pMagic = 250; // Guaranteed MonsterMHit
	Players[0]._pLevel = 50;

	Monster &directMon = SpawnMonsterOfType(MT_NZOMBIE, { 42, 40 });
	Monster &splashMon = SpawnMonsterOfType(MT_NZOMBIE, { 42, 41 });
	directMon.resistance = 0;
	splashMon.resistance = 0;
	directMon.hitPoints = 2000 << 6;
	directMon.maxHitPoints = 2000 << 6;
	splashMon.hitPoints = 2000 << 6;
	splashMon.maxHitPoints = 2000 << 6;
	fireAndDetonate({ 40, 40 }, { 42, 40 }, TARGET_MONSTERS, 0, 40);
	EXPECT_EQ((2000 << 6) - directMon.hitPoints, 80 << 6)
	    << "Player-cast Fireball direct (100% = 40) + splash (100% = 40) must remain 80 HP";
	EXPECT_EQ((2000 << 6) - splashMon.hitPoints, 40 << 6)
	    << "Player-cast Fireball 3x3 splash must remain 100% (40 HP)";
}

// ============================================================================
// 3. P0-1: Andariel Stone Curse & Worldbreaker Stone Nova Immunity
// ============================================================================

TEST_F(BalanceSerenity090cTest, AndarielImmuneToStoneCurseAndWorldbreakerStoneNova)
{
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	MyPlayer->plrlevel = 24;
	MyPlayer->position.tile = { 40, 40 };

	Monster &andariel = SpawnAndarielAt({ 41, 40 });
	ASSERT_EQ(andariel.uniqueType, UniqueMonsterType::Andariel);
	ASSERT_NE(andariel.mode, MonsterMode::Petrified);

	// (a) Direct AddStoneCurse on Andariel alone must fizzle and leave her unpetrified.
	{
		Missile sc {};
		sc._mitype = MissileID::StoneCurse;
		sc._micaster = TARGET_MONSTERS;
		sc._misource = 0;
		AddMissileParameter param { { 41, 40 }, Direction::East, nullptr, false };
		AddStoneCurse(sc, param);
		EXPECT_TRUE(sc._miDelFlag);
		EXPECT_TRUE(param.spellFizzled);
		EXPECT_NE(andariel.mode, MonsterMode::Petrified);
	}

	// (b) TriggerWorldbreakerStoneNova with Andariel + adjacent normal monster:
	//     normal monster MUST be petrified, Andariel MUST remain unpetrified.
	Monster &normalMon = SpawnMonsterOfType(MT_NZOMBIE, { 39, 40 });
	normalMon.hitPoints = 500 << 6;
	normalMon.maxHitPoints = 500 << 6;
	ASSERT_NE(normalMon.mode, MonsterMode::Petrified);

	EXPECT_TRUE(TriggerWorldbreakerStoneNova(0));
	EXPECT_EQ(normalMon.mode, MonsterMode::Petrified)
	    << "Adjacent normal monster must be petrified by Worldbreaker Stone Nova";
	EXPECT_NE(andariel.mode, MonsterMode::Petrified)
	    << "Andariel must be immune to Worldbreaker Stone Nova";

	// (c) Direct AddStoneCurse targeting near Andariel and another unpetrified normal monster:
	//     skips Andariel and petrifies the normal monster instead.
	Monster &normalMon2 = SpawnMonsterOfType(MT_NZOMBIE, { 42, 40 });
	normalMon2.hitPoints = 500 << 6;
	normalMon2.maxHitPoints = 500 << 6;
	{
		Missile sc {};
		sc._mitype = MissileID::StoneCurse;
		sc._micaster = TARGET_MONSTERS;
		sc._misource = 0;
		AddMissileParameter param { { 41, 40 }, Direction::East, nullptr, false };
		AddStoneCurse(sc, param);
		EXPECT_FALSE(sc._miDelFlag);
		EXPECT_FALSE(param.spellFizzled);
		EXPECT_NE(andariel.mode, MonsterMode::Petrified);
		EXPECT_EQ(normalMon2.mode, MonsterMode::Petrified);
	}
}

// ============================================================================
// 4. P0-2 & P0-3: Slayer Passive AllRes & Base Kit Tuning
// ============================================================================

TEST_F(BalanceSerenity090cTest, SlayerPassiveAllResAndBaseKitTuning)
{
	// P0-3: 2H Axe action frame is 10 (was 9)
	EXPECT_EQ(PlayersAnimData[static_cast<size_t>(HeroClass::Barbarian)].axeActionFrame, 10);

	Player slayer {};
	CreatePlayer(slayer, HeroClass::Barbarian);
	for (auto &slot : slayer.InvBody) {
		slot.clear();
	}

	// P0-2: Passive AllRes = _pLevel / 4 (Lv 10 -> +2%, Lv 25 -> +6%, Lv 40 -> +10%, Lv 50 -> +12%)
	const std::array<std::pair<int8_t, int8_t>, 4> expectedRes = { {
	    { 10, 2 },
	    { 25, 6 },
	    { 40, 10 },
	    { 50, 12 },
	} };
	for (const auto &[lvl, res] : expectedRes) {
		slayer._pLevel = lvl;
		CalcPlrItemVals(slayer, false);
		EXPECT_EQ(slayer._pMagResist, res) << "Lv " << static_cast<int>(lvl);
		EXPECT_EQ(slayer._pFireResist, res) << "Lv " << static_cast<int>(lvl);
		EXPECT_EQ(slayer._pLghtResist, res) << "Lv " << static_cast<int>(lvl);
	}

	// P0-3: Axe & Mace use STR/100 + shieldless VIT/200
	slayer._pLevel = 50;
	slayer._pBaseStr = 200;
	slayer._pBaseVit = 200;
	slayer._pBaseDex = 50;
	slayer._pBaseMag = 0;

	// Great Axe (2H Axe, shieldless): 50*200/100 + 50*200/200 = 100 + 50 = 150
	const _item_indexes greatAxeIdx = FindBaseItemByUniqueType(UITYPE_GREATAXE);
	ASSERT_NE(greatAxeIdx, IDI_NONE);
	GetItemAttrs(slayer.InvBody[INVLOC_HAND_LEFT], greatAxeIdx, 16);
	slayer.InvBody[INVLOC_HAND_LEFT]._iStatFlag = true;
	slayer.InvBody[INVLOC_HAND_RIGHT].clear();
	CalcPlrItemVals(slayer, false);
	EXPECT_EQ(slayer._pDamageMod, 150);

	// Maul (Mace, shieldless): 50*200/100 + 50*200/200 = 100 + 50 = 150
	const _item_indexes maulIdx = FindBaseItemByUniqueType(UITYPE_MAUL);
	ASSERT_NE(maulIdx, IDI_NONE);
	GetItemAttrs(slayer.InvBody[INVLOC_HAND_LEFT], maulIdx, 16);
	slayer.InvBody[INVLOC_HAND_LEFT]._iStatFlag = true;
	CalcPlrItemVals(slayer, false);
	EXPECT_EQ(slayer._pDamageMod, 150);

	// 1H Mace WITH shield: 50*200/100 only (NO VIT bonus) = 100
	const _item_indexes maceIdx = FindBaseItemByUniqueType(UITYPE_MACE);
	const _item_indexes shieldIdx = FindBaseItemByUniqueType(UITYPE_BUCKLER);
	ASSERT_NE(maceIdx, IDI_NONE);
	ASSERT_NE(shieldIdx, IDI_NONE);
	GetItemAttrs(slayer.InvBody[INVLOC_HAND_LEFT], maceIdx, 16);
	slayer.InvBody[INVLOC_HAND_LEFT]._iStatFlag = true;
	GetItemAttrs(slayer.InvBody[INVLOC_HAND_RIGHT], shieldIdx, 16);
	slayer.InvBody[INVLOC_HAND_RIGHT]._iStatFlag = true;
	CalcPlrItemVals(slayer, false);
	EXPECT_EQ(slayer._pDamageMod, 100);
}

// ============================================================================
// 5. P0-4: Worldbreaker Tuning (+25 VIT, 50% 360-deg Cleave Damage)
// ============================================================================

TEST_F(BalanceSerenity090cTest, WorldbreakerVit25And50PctCleaveDamage)
{
	const UniqueItem &wb = UniqueItems[UITEM_WORLDBREAKER];
	EXPECT_STREQ(wb.UIName, "Worldbreaker");
	EXPECT_EQ(wb.UIItemId, UITYPE_GREATAXE);
	EXPECT_EQ(wb.UINumPL, 6);
	EXPECT_EQ(wb.UIValue, 30000);
	EXPECT_EQ(wb.powers[2].type, IPL_VIT);
	EXPECT_EQ(wb.powers[2].param1, 25);
	EXPECT_EQ(wb.powers[2].param2, 25);

	// Verify Worldbreaker isCleaveHit deals 50% of primary hit damage.
	Player &slayer = *MyPlayer;
	CreatePlayer(slayer, HeroClass::Barbarian);
	slayer.plractive = true;
	slayer.plrlevel = currlevel;
	slayer._pLevel = 1; // Low crit chance; we'll also pick a non-crit seed
	slayer._pBaseStr = 200;
	slayer._pBaseDex = 200;
	slayer._pBaseVit = 200;
	slayer.position.tile = { 40, 40 };
	slayer.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_WORLDBREAKER, slayer);
	slayer.InvBody[INVLOC_HAND_RIGHT].clear();
	CalcPlrInv(slayer, false);
	// Override damage to fixed range so primary vs cleave ratio is exact
	slayer._pIMinDam = 100;
	slayer._pIMaxDam = 100;
	slayer._pIBonusDam = 0;
	slayer._pIBonusDamMod = 0;
	slayer._pDamageMod = 0;

	Monster &monPrimary = SpawnMonsterOfType(MT_NZOMBIE, { 41, 40 });
	monPrimary.armorClass = 0;
	monPrimary.hitPoints = 5000 << 6;
	monPrimary.maxHitPoints = 5000 << 6;

	// Pick a seed where hit roll (< 95) hits and crit roll (>= 1) does not crit
	int seed = 1;
	for (; seed < 1000; ++seed) {
		SetRndSeed(seed);
		const int hitRoll = GenerateRnd(100);
		(void)GenerateRnd(1); // maxd - mind + 1 == 1
		const int critRoll = GenerateRnd(100);
		if (hitRoll < 50 && critRoll >= 50) {
			break;
		}
	}

	// Primary hit (adjacentDamage = false, isCleaveHit = false): 100 << 6
	SetRndSeed(seed);
	ASSERT_TRUE(TestPlayerHitMonst(slayer, monPrimary, false, false));
	const int primaryDmg = (5000 << 6) - monPrimary.hitPoints;
	EXPECT_EQ(primaryDmg, 100 << 6);

	// Cleave hit (adjacentDamage = false, isCleaveHit = true): 50 << 6 (50%)
	monPrimary.hitPoints = 5000 << 6;
	SetRndSeed(seed);
	ASSERT_TRUE(TestPlayerHitMonst(slayer, monPrimary, false, true));
	const int cleaveDmg = (5000 << 6) - monPrimary.hitPoints;
	EXPECT_EQ(cleaveDmg, 50 << 6);
	EXPECT_EQ(cleaveDmg, primaryDmg >> 1);
}

// ============================================================================
// 6. P0-5, P0-6, P0-8 & Serenity IAS Stacking + Animation Safety Audit
// ============================================================================

TEST_F(BalanceSerenity090cTest, MonkBlockLevelDiffInnerFocusReworkAndSerenityIAS)
{
	Player &monk = *MyPlayer;
	CreatePlayer(monk, HeroClass::Monk);
	monk.plractive = true;
	monk.plrlevel = currlevel;
	monk.InvBody[INVLOC_HAND_LEFT].clear();
	monk.InvBody[INVLOC_HAND_RIGHT].clear();
	ASSERT_FALSE(monk.IsShieldEquipped());

	// P0-5: Shieldless Monk 1x level-diff checkpoints:
	// Lv 25 (DEX 100) vs mlvl 58: 20 + 33 + 25 - 58 = 20%
	monk._pLevel = 25;
	monk._pDexterity = 100;
	EXPECT_EQ(monk.GetEffectiveBlockChance(58, true), 20);

	// Lv 40 (DEX 160) vs mlvl 75: 20 + 53 + 40 - 75 = 38%
	monk._pLevel = 40;
	monk._pDexterity = 160;
	EXPECT_EQ(monk.GetEffectiveBlockChance(75, true), 38);

	// Lv 50 (DEX 200) vs mlvl 75: 20 + 66 + 50 - 75 = 61% (< Warrior, capped 75%)
	monk._pLevel = 50;
	monk._pDexterity = 200;
	EXPECT_EQ(monk.GetEffectiveBlockChance(75, true), 61);

	// Cap check at 75%
	monk._pDexterity = 250;
	EXPECT_EQ(monk.GetEffectiveBlockChance(50, true), 75);

	// Compare against Warrior with shield at Lv 50 (DEX 150, base 30) vs mlvl 75:
	// 150 + 30 + 100 - 150 = 130 -> 100% > 61%
	Player warrior {};
	CreatePlayer(warrior, HeroClass::Warrior);
	warrior._pLevel = 50;
	warrior._pDexterity = 150;
	warrior._pBaseToBlk = 30;
	EXPECT_GT(warrior.GetEffectiveBlockChance(75, true), 61);

	// P0-6: Inner Focus Lv 50 values
	monk._pLevel = 50;
	EXPECT_EQ(monk.GetInnerFocusLifeLeechPct(), 8);
	EXPECT_EQ(monk.GetInnerFocusManaLeechPct(), 6);
	EXPECT_EQ(monk.GetInnerFocusCritPct(), 35);
	EXPECT_EQ(monk.GetInnerFocusDodgePct(), 15);

	// Serenity equipped grants FasterAttack (NOT FastestAttack) when Inner Focus is OFF
	monk._pBaseStr = 200;
	monk._pBaseDex = 200;
	monk.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_SERENITY, monk);
	monk.InvBody[INVLOC_HAND_RIGHT].clear();
	monk.classSkillActiveTicks = 0;
	CalcPlrInv(monk, false);
	EXPECT_TRUE(HasAnyOf(monk._pIFlags, ItemSpecialEffect::FasterAttack));
	EXPECT_FALSE(HasAnyOf(monk._pIFlags, ItemSpecialEffect::FastestAttack));

	// Activating Inner Focus upgrades Monk wielding Serenity (staff) to FastestAttack
	// even though FasterAttack is already present on Serenity!
	monk.classSkillActiveTicks = 200;
	CalcPlrInv(monk, false);
	EXPECT_TRUE(HasAnyOf(monk._pIFlags, ItemSpecialEffect::FasterWalk));
	EXPECT_TRUE(HasAnyOf(monk._pIFlags, ItemSpecialEffect::FasterAttack));
	EXPECT_TRUE(HasAnyOf(monk._pIFlags, ItemSpecialEffect::FastestAttack));

	// StartAttack with !includesFirstFrame must pick FastestAttack (skip = 3) BEFORE FasterAttack/FastAttack!
	monk._pIFlags |= ItemSpecialEffect::FastAttack | ItemSpecialEffect::FasterAttack | ItemSpecialEffect::FastestAttack;
	SetPlrAnims(monk);
	monk._pmode = PM_STAND;
	TestPlayerStartAttack(monk, Direction::South, /*includesFirstFrame=*/false);
	EXPECT_EQ(monk.AnimInfo.currentFrame, 3)
	    << "FastestAttack must yield 3 sustained skipped frames even when FastAttack/FasterAttack are also set";

	// StartRangeAttack with FastestAttack: 4 when includesFirstFrame=true, 3 when false
	monk._pmode = PM_STAND;
	TestPlayerStartRangeAttack(monk, Direction::South, 42, 40, /*includesFirstFrame=*/true);
	EXPECT_EQ(monk.AnimInfo.currentFrame, 4);
	monk._pmode = PM_STAND;
	TestPlayerStartRangeAttack(monk, Direction::South, 42, 40, /*includesFirstFrame=*/false);
	EXPECT_EQ(monk.AnimInfo.currentFrame, 3);

	// Inner Focus with non-staff melee weapon (sword) grants FasterAttack (NOT FastestAttack)
	const _item_indexes swordIdx = FindBaseItemByUniqueType(UITYPE_BROADSWR);
	ASSERT_NE(swordIdx, IDI_NONE);
	GetItemAttrs(monk.InvBody[INVLOC_HAND_LEFT], swordIdx, 16);
	monk.InvBody[INVLOC_HAND_LEFT]._iStatFlag = true;
	monk.classSkillActiveTicks = 200;
	CalcPlrInv(monk, false);
	EXPECT_FALSE(monk.IsUnarmedOrStaff());
	EXPECT_TRUE(HasAnyOf(monk._pIFlags, ItemSpecialEffect::FasterAttack));
	EXPECT_FALSE(HasAnyOf(monk._pIFlags, ItemSpecialEffect::FastestAttack));

	// Inner Focus 2x melee crit triggers when unarmed/staff
	monk.InvBody[INVLOC_HAND_LEFT].clear();
	monk.InvBody[INVLOC_HAND_RIGHT].clear();
	monk.classSkillActiveTicks = 200;
	CalcPlrInv(monk, false);
	ASSERT_TRUE(monk.IsUnarmedOrStaff());
	monk._pIMinDam = 100;
	monk._pIMaxDam = 100;
	monk._pIBonusDam = 0;
	monk._pIBonusDamMod = 0;
	monk._pDamageMod = 0;

	Monster &dummy = SpawnMonsterOfType(MT_NZOMBIE, { 41, 40 });
	dummy.armorClass = 0;
	int critHits = 0;
	int nonCritHits = 0;
	for (int s = 1; s <= 120; ++s) {
		dummy.hitPoints = 5000 << 6;
		SetRndSeed(s);
		if (TestPlayerHitMonst(monk, dummy, false, false)) {
			const int dmg = (5000 << 6) - dummy.hitPoints;
			if (dmg == (200 << 6)) {
				critHits++;
			} else if (dmg == (100 << 6)) {
				nonCritHits++;
			}
		}
	}
	EXPECT_GT(critHits, 10) << "Inner Focus 35% 2x crit must trigger on unarmed/staff hits";
	EXPECT_GT(nonCritHits, 10) << "Non-crit hits must also occur (not 100%)";
}

TEST_F(BalanceSerenity090cTest, FastestAttackAnimationSafetyAuditNoSkippedHitFrameOrStall)
{
	struct AnimCase {
		const char *label;
		HeroClass cls;
		PlayerWeaponGraphic weaponGfx;
		int8_t expectedFrames;
		int8_t expectedAFNum;
		int expectedSustainedTicks;
	};

	const std::array<AnimCase, 3> cases = { {
	    { "Monk Unarmed", HeroClass::Monk, PlayerWeaponGraphic::Unarmed, 12, 7, 4 },
	    { "Monk Staff", HeroClass::Monk, PlayerWeaponGraphic::Staff, 13, 8, 5 },
	    { "Warrior Kadi's Fury", HeroClass::Warrior, PlayerWeaponGraphic::Sword, 16, 9, 6 },
	} };

	for (const auto &tc : cases) {
		SCOPED_TRACE(tc.label);
		Player &p = *MyPlayer;
		CreatePlayer(p, tc.cls);
		p.plractive = true;
		p.plrlevel = currlevel;
		p._pgfxnum = static_cast<uint8_t>(tc.weaponGfx);
		p._pIFlags = ItemSpecialEffect::FastestAttack | ItemSpecialEffect::FasterAttack;
		SetPlrAnims(p);
		ASSERT_EQ(p._pAFrames, tc.expectedFrames);
		ASSERT_EQ(p._pAFNum, tc.expectedAFNum);

		// Test 1: First swing with includesFirstFrame = true (e.g., transitioning directly from walk).
		p._pmode = PM_STAND;
		TestPlayerStartAttack(p, Direction::South, /*includesFirstFrame=*/true);
		EXPECT_EQ(p.AnimInfo.currentFrame, 4);
		EXPECT_EQ(p._pmode, PM_ATTACK);
		bool hitTriggeredFirst = false;
		bool sfxTriggeredFirst = false;
		int ticksFirst = 0;
		for (int guard = 0; guard < 32; ++guard) {
			if (p.AnimInfo.currentFrame == p._pAFNum - 2 && p.AnimInfo.tickCounterOfCurrentFrame == 0) {
				sfxTriggeredFirst = true;
			}
			if (p.AnimInfo.currentFrame == p._pAFNum - 1 && p.AnimInfo.tickCounterOfCurrentFrame == 0) {
				hitTriggeredFirst = true;
			}
			if (p.CanChangeAction()) {
				break;
			}
			p.AnimInfo.processAnimation();
			const int8_t renderFrame = p.AnimInfo.getFrameToUseForRendering();
			EXPECT_GE(renderFrame, 0);
			EXPECT_LT(renderFrame, p._pAFrames);
			ticksFirst++;
		}
		EXPECT_TRUE(sfxTriggeredFirst) << "Swing SFX frame must not be skipped on first swing";
		EXPECT_TRUE(hitTriggeredFirst) << "Hit frame (_pAFNum - 1) must trigger on first swing";
		EXPECT_TRUE(p.CanChangeAction()) << "Must reach CanChangeAction() with zero stall";
		EXPECT_EQ(p.AnimInfo.currentFrame, p._pAFNum);
		EXPECT_EQ(ticksFirst, tc.expectedAFNum - 4);

		// Test 2: 5 consecutive repeated swings (includesFirstFrame = false, RepeatedAction = true).
		for (int swing = 0; swing < 5; ++swing) {
			ASSERT_TRUE(p.CanChangeAction()) << "Swing " << swing << " must be able to start";
			TestPlayerStartAttack(p, Direction::South, /*includesFirstFrame=*/false);
			ASSERT_EQ(p.AnimInfo.currentFrame, 3);
			// ProcessPlayers calls processAnimation() at the end of the tick in which StartAttack ran.
			p.AnimInfo.processAnimation();
			EXPECT_EQ(p.AnimInfo.currentFrame, 4);

			bool sfxHit = false;
			bool atkHit = false;
			int ticksThisSwing = 1; // Tick 0 already processed above
			for (int guard = 0; guard < 32; ++guard) {
				const int8_t renderFrame = p.AnimInfo.getFrameToUseForRendering();
				EXPECT_GE(renderFrame, 0);
				EXPECT_LT(renderFrame, p._pAFrames);

				if (p.AnimInfo.currentFrame == p._pAFNum - 2 && p.AnimInfo.tickCounterOfCurrentFrame == 0) {
					sfxHit = true;
				}
				if (p.AnimInfo.currentFrame == p._pAFNum - 1 && p.AnimInfo.tickCounterOfCurrentFrame == 0) {
					atkHit = true;
				}
				if (p.CanChangeAction()) {
					break;
				}
				p.AnimInfo.processAnimation();
				ticksThisSwing++;
			}
			EXPECT_TRUE(sfxHit) << "Swing " << swing << " skipped SFX frame";
			EXPECT_TRUE(atkHit) << "Swing " << swing << " skipped hit frame";
			EXPECT_TRUE(p.CanChangeAction()) << "Swing " << swing << " stalled";
			EXPECT_EQ(p.AnimInfo.currentFrame, p._pAFNum);
			EXPECT_EQ(ticksThisSwing, tc.expectedSustainedTicks)
			    << "Swing " << swing << " tick cadence mismatch";
		}
	}
}

// ============================================================================
// 7. Serenity Monk Cleave (40% dmg, 0 Adjacent To-Hit Penalty, NO AC Ignore,
//    Non-Monk Excluded)
// ============================================================================

TEST_F(BalanceSerenity090cTest, SerenityMonkCleave40PctZeroPenaltyNoAcIgnoreAndNonMonkExcluded)
{
	auto measureHitRateAndDamage = [&](HeroClass cls, bool equipSerenity, bool adjacentDamage, uint8_t monsterAc, int &outHits, int &outSampleDmg) {
		Player &p = *MyPlayer;
		CreatePlayer(p, cls);
		p.plractive = true;
		p.plrlevel = currlevel;
		p._pLevel = 30;
		p._pBaseStr = 100;
		p._pBaseDex = 100;
		p._pBaseVit = 100;
		p.classSkillActiveTicks = 0;
		p.position.tile = { 40, 40 };

		if (equipSerenity) {
			p.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_SERENITY, p);
		} else {
			const _item_indexes wsIdx = FindBaseItemByUniqueType(UITYPE_WARSTAFF);
			ASSERT_NE(wsIdx, IDI_NONE);
			GetItemAttrs(p.InvBody[INVLOC_HAND_LEFT], wsIdx, 16);
			p.InvBody[INVLOC_HAND_LEFT]._iStatFlag = true;
		}
		p.InvBody[INVLOC_HAND_RIGHT].clear();
		CalcPlrInv(p, false);

		// Pin exact melee to-hit and flat weapon damage to isolate cleave scaling & to-hit penalty
		p._pDexterity = 100;
		p._pIBonusToHit = 0;
		p._pIEnAc = 0;
		p._pIMinDam = 100;
		p._pIMaxDam = 100;
		p._pIBonusDam = 0;
		p._pIBonusDamMod = 0;
		p._pDamageMod = 0;

		Monster &m = SpawnMonsterOfType(MT_NZOMBIE, { 41, 40 });
		m.armorClass = monsterAc;

		outHits = 0;
		outSampleDmg = 0;
		for (int s = 1; s <= 200; ++s) {
			m.hitPoints = 5000 << 6;
			SetRndSeed(s);
			if (TestPlayerHitMonst(p, m, adjacentDamage, false)) {
				outHits++;
				const int dmg = (5000 << 6) - m.hitPoints;
				// Ignore Warrior 30% crit double hits when recording base sample damage
				if (outSampleDmg == 0 || dmg < outSampleDmg) {
					outSampleDmg = dmg;
				}
			}
		}
	};

	// At Lv 30, DEX 100, Monk melee to-hit = 30 + 50 + 50 = 130.
	// Against AC = 70:
	//   - Primary / Serenity Monk cleave (0 penalty): hper = clamp(130 - 70, 5, 95) = 60%
	//   - Standard Monk staff cleave (-30 penalty):   hper = clamp(130 - 30 - 70, 5, 95) = 30%
	int hitsSerenityPrimary = 0, dmgSerenityPrimary = 0;
	int hitsSerenityAdj = 0, dmgSerenityAdj = 0;
	int hitsNormalAdj = 0, dmgNormalAdj = 0;
	int hitsSerenityHighAc = 0, dmgSerenityHighAc = 0;
	int hitsWarriorSerenityAdj = 0, dmgWarriorSerenityAdj = 0;

	measureHitRateAndDamage(HeroClass::Monk, true, false, 70, hitsSerenityPrimary, dmgSerenityPrimary);
	measureHitRateAndDamage(HeroClass::Monk, true, true, 70, hitsSerenityAdj, dmgSerenityAdj);
	measureHitRateAndDamage(HeroClass::Monk, false, true, 70, hitsNormalAdj, dmgNormalAdj);
	measureHitRateAndDamage(HeroClass::Monk, true, true, 125, hitsSerenityHighAc, dmgSerenityHighAc);
	measureHitRateAndDamage(HeroClass::Warrior, true, true, 90, hitsWarriorSerenityAdj, dmgWarriorSerenityAdj);

	// Exact damage ratios: primary = 100<<6 (6400), Serenity Monk cleave = 40% (2560),
	// standard Monk cleave = 25% (1600), non-Monk (Warrior) Serenity adjacent = 25% (1600).
	EXPECT_EQ(dmgSerenityPrimary, 100 << 6);
	EXPECT_EQ(dmgSerenityAdj, static_cast<int>((static_cast<int64_t>(100 << 6) * 2) / 5)); // 2560 == 40 << 6
	EXPECT_EQ(dmgNormalAdj, 25 << 6);
	EXPECT_EQ(dmgWarriorSerenityAdj, 25 << 6)
	    << "Non-Monk wielding Serenity must NOT receive Monk 40% cleave bonus";

	// Exact To-Hit parity: Serenity Monk cleave has 0 adjacent penalty (matches primary hit count),
	// significantly higher than standard Monk cleave (-30 penalty).
	EXPECT_EQ(hitsSerenityAdj, hitsSerenityPrimary)
	    << "Serenity Monk cleave must have 0 adjacent To-Hit penalty";
	EXPECT_GT(hitsSerenityAdj, hitsNormalAdj + 30)
	    << "Serenity Monk cleave must outperform standard -30 adjacent penalty";

	// NO AC ignore: raising monster AC from 70 to 125 drops Serenity cleave hit chance from 60% to 5%.
	EXPECT_LT(hitsSerenityHighAc, 25)
	    << "Serenity Monk cleave must NOT ignore monster AC (AC 125 -> 5% hit chance)";
}

// ============================================================================
// 8. UITEM_SERENITY Table Lockstep, Drop Exclusion & Availability Gating
// ============================================================================

TEST_F(BalanceSerenity090cTest, SerenityTableLockstepAndDropAvailabilityGating)
{
	EXPECT_EQ(static_cast<int>(UITEM_SERENITY), 109);
	EXPECT_TRUE(IsUniqueAvailable(UITEM_SERENITY));

	// Exact lockstep fields matching Server item_tables.cpp:505
	const UniqueItem &ser = UniqueItems[UITEM_SERENITY];
	EXPECT_STREQ(ser.UIName, "Serenity");
	EXPECT_EQ(ser.UIItemId, UITYPE_WARSTAFF);
	EXPECT_EQ(ser.UIMinLvl, 1);
	EXPECT_EQ(ser.UINumPL, 6);
	EXPECT_EQ(ser.UIValue, 30000);

	EXPECT_EQ(ser.powers[0].type, IPL_TOHIT);
	EXPECT_EQ(ser.powers[0].param1, 100);
	EXPECT_EQ(ser.powers[0].param2, 100);

	EXPECT_EQ(ser.powers[1].type, IPL_DAMP);
	EXPECT_EQ(ser.powers[1].param1, 150);
	EXPECT_EQ(ser.powers[1].param2, 150);

	EXPECT_EQ(ser.powers[2].type, IPL_FASTATTACK);
	EXPECT_EQ(ser.powers[2].param1, 3);
	EXPECT_EQ(ser.powers[2].param2, 3);

	EXPECT_EQ(ser.powers[3].type, IPL_DEX);
	EXPECT_EQ(ser.powers[3].param1, 20);
	EXPECT_EQ(ser.powers[3].param2, 20);

	EXPECT_EQ(ser.powers[4].type, IPL_STEALLIFE);
	EXPECT_EQ(ser.powers[4].param1, 5);
	EXPECT_EQ(ser.powers[4].param2, 5);

	EXPECT_EQ(ser.powers[5].type, IPL_ALLRES);
	EXPECT_EQ(ser.powers[5].param1, -30);
	EXPECT_EQ(ser.powers[5].param2, -30);

	// CheckUnique(..., recreate=false) MUST NEVER return UITEM_SERENITY for random War Staff drops
	const _item_indexes warStaffIdx = FindBaseItemByUniqueType(UITYPE_WARSTAFF);
	ASSERT_NE(warStaffIdx, IDI_NONE);
	Item warStaff {};
	GetItemAttrs(warStaff, warStaffIdx, 30);
	for (int seed = 1; seed <= 1000; ++seed) {
		SetRndSeed(seed);
		const _unique_items rolled = TestCheckUnique(warStaff, 30, 100, /*recreate=*/false);
		EXPECT_NE(rolled, UITEM_SERENITY) << "UITEM_SERENITY leaked into random world drops at seed=" << seed;
	}

	// Recreate via RecreateItem(..., iseed=UITEM_SERENITY) MUST succeed
	Item recreated {};
	RecreateItem(*MyPlayer, recreated, warStaffIdx, static_cast<uint16_t>(CF_UNIQUE | 16), static_cast<uint32_t>(UITEM_SERENITY), UniqueItems[UITEM_SERENITY].UIValue, false);
	EXPECT_FALSE(recreated.isEmpty());
	EXPECT_EQ(recreated._iMagical, ITEM_QUALITY_UNIQUE);
	EXPECT_EQ(recreated._iUid, UITEM_SERENITY);
	EXPECT_STREQ(recreated._iIName, "Serenity");

	// SpawnUnique(UITEM_SERENITY, ...) MUST succeed on Hell/Torment
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;
	Item *spawned = SpawnUnique(UITEM_SERENITY, { 42, 42 }, std::nullopt, /*sendmsg=*/false);
	ASSERT_NE(spawned, nullptr);
	EXPECT_EQ(spawned->_iMagical, ITEM_QUALITY_UNIQUE);
	EXPECT_EQ(spawned->_iUid, UITEM_SERENITY);
	EXPECT_STREQ(spawned->_iIName, "Serenity");
	EXPECT_TRUE(HasAnyOf(spawned->_iFlags, ItemSpecialEffect::FasterAttack));
	EXPECT_FALSE(HasAnyOf(spawned->_iFlags, ItemSpecialEffect::FastestAttack));

	// HasUniqueItem fallback by name when _iUid is cleared
	Item nameOnly = *spawned;
	nameOnly._iIdentified = true;
	nameOnly._iStatFlag = true;
	nameOnly._iUid = UITEM_INVALID;
	nameOnly._iSeed = 0x12345678U;
	EXPECT_TRUE(HasUniqueItem(nameOnly, UITEM_SERENITY));
}

// ============================================================================
// 9. v0.40 CheckUnique Boss-Unique Leak Fix & Crypt 2 Dreadskull Rename
// ============================================================================

TEST_F(BalanceSerenity090cTest, CheckUniqueNeverReturnsBossUniquesOnRecreateOrRoll)
{
	constexpr std::array<unique_base_item, 5> kSharedBases = {
		UITYPE_GREATAXE,
		UITYPE_WARBOW,
		UITYPE_COMPSTAFF,
		UITYPE_WARSTAFF,
		UITYPE_BROADSWR, // UITEM_KADISFURY ("Shockwrath")
	};
	constexpr uint32_t kSmokingGunSeed = 3396355834U;

	for (const unique_base_item baseId : kSharedBases) {
		const _item_indexes baseIdx = FindBaseItemByUniqueType(baseId);
		ASSERT_NE(baseIdx, IDI_NONE) << "baseId=" << static_cast<int>(baseId);
		Item item {};
		GetItemAttrs(item, baseIdx, 30);

		for (int lvl = 1; lvl <= 30; ++lvl) {
			for (uint32_t i = 0; i <= 500U; ++i) {
				const uint32_t seed = (i == 0U) ? kSmokingGunSeed : i;
				for (const bool recreate : { false, true }) {
					SetRndSeed(seed);
					const _unique_items rolled = TestCheckUnique(item, lvl, 100, recreate);
					EXPECT_TRUE(rolled < UITEM_SERENITY || rolled > UITEM_WORLDBREAKER)
					    << "baseId=" << static_cast<int>(baseId)
					    << " lvl=" << lvl
					    << " seed=" << seed
					    << " recreate=" << recreate
					    << " rolled=" << static_cast<int>(rolled);
				}
			}
		}
	}
}

TEST_F(BalanceSerenity090cTest, SharedBaseClassicUniquesSurviveRecreateItem)
{
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;

	struct ClassicUniqueSpec {
		_unique_items uid;
		unique_base_item baseId;
		const char *name;
	};
	constexpr std::array<ClassicUniqueSpec, 4> kSpecs = { {
	    { UITEM_MESSERREAVER, UITYPE_GREATAXE, "Messerschmidt's Reaver" },
	    { UITEM_WINDFORCE, UITYPE_WARBOW, "Windforce" },
	    { UITEM_MINDCRY, UITYPE_COMPSTAFF, "Mindcry" },
	    { UITEM_RODOFONAN, UITYPE_WARSTAFF, "Rod of Onan" },
	} };

	// Explicit check on the live smoking-gun seed 3396355834 on UITYPE_GREATAXE
	const _item_indexes greatAxeIdx = FindBaseItemByUniqueType(UITYPE_GREATAXE);
	ASSERT_NE(greatAxeIdx, IDI_NONE);
	constexpr uint32_t kSmokingGunSeed = 3396355834U;
	for (uint16_t lvl = 1; lvl <= 30; ++lvl) {
		for (const uint16_t uperFlag : { static_cast<uint16_t>(CF_UPER1), static_cast<uint16_t>(CF_UPER15) }) {
			for (const uint16_t goodFlag : { static_cast<uint16_t>(0), static_cast<uint16_t>(CF_ONLYGOOD) }) {
				ClearUniqueItemFlags();
				Item dropped {};
				const uint16_t rollInfo = static_cast<uint16_t>(lvl | uperFlag | goodFlag);
				RecreateItem(*MyPlayer, dropped, greatAxeIdx, rollInfo, kSmokingGunSeed, 0, false);

				Item recreated {};
				const uint16_t recreateInfo = static_cast<uint16_t>(rollInfo | CF_UNIQUE);
				RecreateItem(*MyPlayer, recreated, greatAxeIdx, recreateInfo, kSmokingGunSeed, 0, false);
				if (recreated._iMagical == ITEM_QUALITY_UNIQUE) {
					EXPECT_TRUE(recreated._iUid < UITEM_SERENITY || recreated._iUid > UITEM_WORLDBREAKER)
					    << "Smoking-gun seed leaked boss unique at lvl=" << lvl;
				}
				if (dropped._iMagical == ITEM_QUALITY_UNIQUE && dropped._iUid == UITEM_MESSERREAVER) {
					EXPECT_EQ(recreated._iMagical, ITEM_QUALITY_UNIQUE);
					EXPECT_EQ(recreated._iUid, UITEM_MESSERREAVER);
					EXPECT_STREQ(recreated._iIName, "Messerschmidt's Reaver");
				}
			}
		}
	}

	// Normal non-direct-iseed drops for all 4 shared-base Classic uniques must survive RecreateItem()
	for (const auto &spec : kSpecs) {
		const _item_indexes baseIdx = FindBaseItemByUniqueType(spec.baseId);
		ASSERT_NE(baseIdx, IDI_NONE) << spec.name;

		bool found = false;
		for (uint32_t seed = 1000U; seed < 50000U; ++seed) {
			ClearUniqueItemFlags();
			Item dropped {};
			const uint16_t rollInfo = static_cast<uint16_t>(30 | CF_UPER15 | CF_ONLYGOOD);
			RecreateItem(*MyPlayer, dropped, baseIdx, rollInfo, seed, 0, false);
			if (dropped._iMagical != ITEM_QUALITY_UNIQUE || dropped._iUid != spec.uid)
				continue;

			ASSERT_NE(dropped._iSeed, static_cast<uint32_t>(spec.uid));
			ASSERT_NE((dropped._iCreateInfo & CF_UNIQUE), 0);

			Item recreated {};
			RecreateItem(*MyPlayer, recreated, dropped.IDidx, dropped._iCreateInfo, dropped._iSeed, dropped._ivalue, false);
			EXPECT_FALSE(recreated.isEmpty()) << spec.name;
			EXPECT_EQ(recreated._iMagical, ITEM_QUALITY_UNIQUE) << spec.name;
			EXPECT_EQ(recreated._iUid, spec.uid) << spec.name;
			EXPECT_STREQ(recreated._iIName, spec.name) << spec.name;
			found = true;
			break;
		}
		EXPECT_TRUE(found) << "Failed to roll normal drop for " << spec.name;
	}
}

TEST_F(BalanceSerenity090cTest, BossUniquesDirectCfUniqueRoundTrip)
{
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;

	struct BossUniqueSpec {
		_unique_items uid;
		const char *name;
	};
	constexpr std::array<BossUniqueSpec, 5> kBossUniques = { {
	    { UITEM_SERENITY, "Serenity" },
	    { UITEM_KADISFURY, "Shockwrath" },
	    { UITEM_APOSTATESCROOK, "Omen" },
	    { UITEM_LOXLEYSBEND, "Loxley" },
	    { UITEM_WORLDBREAKER, "Worldbreaker" },
	} };

	for (size_t i = 0; i < kBossUniques.size(); ++i) {
		const auto &spec = kBossUniques[i];
		ClearUniqueItemFlags();
		Item *spawnedPtr = SpawnUnique(spec.uid, { 40 + static_cast<int>(i), 42 }, std::nullopt, /*sendmsg=*/false);
		ASSERT_NE(spawnedPtr, nullptr) << spec.name;
		const Item spawned = *spawnedPtr;

		EXPECT_EQ(spawned._iMagical, ITEM_QUALITY_UNIQUE) << spec.name;
		EXPECT_EQ(spawned._iUid, spec.uid) << spec.name;
		EXPECT_EQ(spawned._iSeed, static_cast<uint32_t>(spec.uid)) << spec.name;
		EXPECT_NE((spawned._iCreateInfo & CF_UNIQUE), 0) << spec.name;
		EXPECT_STREQ(spawned._iIName, spec.name) << spec.name;
		EXPECT_STREQ(spawned._iIName, UniqueItems[spec.uid].UIName) << spec.name;

		Item recreated {};
		RecreateItem(*MyPlayer, recreated, spawned.IDidx, spawned._iCreateInfo, spawned._iSeed, spawned._ivalue, false);
		EXPECT_FALSE(recreated.isEmpty()) << spec.name;
		EXPECT_EQ(recreated._iMagical, ITEM_QUALITY_UNIQUE) << spec.name;
		EXPECT_EQ(recreated._iUid, spec.uid) << spec.name;
		EXPECT_EQ(recreated._iSeed, static_cast<uint32_t>(spec.uid)) << spec.name;
		EXPECT_NE((recreated._iCreateInfo & CF_UNIQUE), 0) << spec.name;
		EXPECT_STREQ(recreated._iIName, spec.name) << spec.name;
		EXPECT_EQ(recreated._iIvalue, spawned._iIvalue) << spec.name;
		EXPECT_EQ(recreated._iMinDam, spawned._iMinDam) << spec.name;
		EXPECT_EQ(recreated._iMaxDam, spawned._iMaxDam) << spec.name;
		EXPECT_EQ(recreated._iAC, spawned._iAC) << spec.name;
		EXPECT_EQ(recreated._iPLToHit, spawned._iPLToHit) << spec.name;
		EXPECT_EQ(recreated._iPLDam, spawned._iPLDam) << spec.name;
		EXPECT_EQ(recreated._iPLStr, spawned._iPLStr) << spec.name;
		EXPECT_EQ(recreated._iPLMag, spawned._iPLMag) << spec.name;
		EXPECT_EQ(recreated._iPLDex, spawned._iPLDex) << spec.name;
		EXPECT_EQ(recreated._iPLVit, spawned._iPLVit) << spec.name;
		EXPECT_EQ(recreated._iPLMana, spawned._iPLMana) << spec.name;
		EXPECT_EQ(recreated._iPLHP, spawned._iPLHP) << spec.name;
		EXPECT_EQ(recreated._iPLFR, spawned._iPLFR) << spec.name;
		EXPECT_EQ(recreated._iPLLR, spawned._iPLLR) << spec.name;
		EXPECT_EQ(recreated._iPLMR, spawned._iPLMR) << spec.name;
		EXPECT_EQ(recreated._iFlags, spawned._iFlags) << spec.name;
		EXPECT_EQ(recreated._iCurs, spawned._iCurs) << spec.name;
		EXPECT_EQ(recreated._iSplLvlAdd, spawned._iSplLvlAdd) << spec.name;
		EXPECT_EQ(recreated._iMaxDur, spawned._iMaxDur) << spec.name;
		EXPECT_EQ(recreated._iFMinDam, spawned._iFMinDam) << spec.name;
		EXPECT_EQ(recreated._iFMaxDam, spawned._iFMaxDam) << spec.name;
		EXPECT_EQ(recreated._iLMinDam, spawned._iLMinDam) << spec.name;
		EXPECT_EQ(recreated._iLMaxDam, spawned._iLMaxDam) << spec.name;
	}
}

TEST_F(BalanceSerenity090cTest, Crypt2SkullwingRenamedToDreadskull)
{
	EXPECT_EQ(UniqueMonstersData[107].mtype, MT_SKLWING);
	EXPECT_EQ(UniqueMonstersData[107].mlevel, 22);
	EXPECT_EQ(std::string(UniqueMonstersData[107].mName), "Dreadskull");
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000913U);

	EXPECT_EQ(static_cast<int>(IDI_LAST), 167);
	size_t activeUniqueCount = 0;
	while (UniqueItems[activeUniqueCount].UIItemId != UITYPE_INVALID) {
		++activeUniqueCount;
	}
	EXPECT_EQ(activeUniqueCount, 114U);
	EXPECT_EQ(MAX_SPELLS, 52);
	EXPECT_EQ(NUM_MTYPES, 138);
}

TEST_F(BalanceSerenity090cTest, LoxleyAcidPuddleDoubledPlayerDamagePerTick)
{
	struct LevelCase {
		int8_t level;
		int expectedMidam;
	};
	constexpr std::array<LevelCase, 4> kCases = { {
	    { 1, 4 },
	    { 30, 34 },
	    { 35, 38 },
	    { 50, 54 },
	} };

	for (const auto &tc : kCases) {
		InitMissiles();
		MyPlayer->_pLevel = tc.level;
		Missile *puddle = AddMissile({ 42, 42 }, { 42, 42 }, Direction::South, MissileID::AcidPuddle, TARGET_MONSTERS, MyPlayerId, 0, 0);
		ASSERT_NE(puddle, nullptr) << "level=" << static_cast<int>(tc.level);
		EXPECT_EQ(puddle->_midam, tc.expectedMidam) << "level=" << static_cast<int>(tc.level);
		EXPECT_LT(puddle->_midam, 1400);
		EXPECT_FALSE(puddle->isDefilerFirePuddle);
		EXPECT_GE(puddle->_mirange, 120);
		EXPECT_LE(puddle->_mirange, 134);
	}

	// Verify exact acid damage per 5-tick interval at Lv 50: normal (100%), acid-immune broken by Arcane Surge (25%), acid-immune without Arcane Surge (0%).
	MyPlayer->_pLevel = 50;

	auto runSingleTickDamage = [&](uint16_t resistanceFlags, bool arcaneSurgeActive) -> int {
		InitMissiles();
		InitLevelMonsters();
		std::memset(dMonster, 0, sizeof(dMonster));

		MyPlayer->_pClass = arcaneSurgeActive ? HeroClass::Sorcerer : HeroClass::Rogue;
		MyPlayer->classSkillActiveTicks = arcaneSurgeActive ? 20 : 0;

		LevelMonsterTypes[0] = {};
		LevelMonsterTypes[0].type = MT_YZOMBIE;
		LevelMonsterTypes[0].data = &MonstersData[MT_YZOMBIE];
		LevelMonsterTypeCount = 1;

		Monster *mon = AddMonster({ 42, 42 }, Direction::South, 0, true);
		if (mon == nullptr) {
			return -1;
		}
		mon->mode = MonsterMode::Stand;
		mon->hitPoints = 5000 << 6;
		mon->maxHitPoints = 5000 << 6;
		mon->resistance = resistanceFlags;

		Missile *puddle = AddMissile({ 42, 42 }, { 42, 42 }, Direction::South, MissileID::AcidPuddle, TARGET_MONSTERS, MyPlayerId, 0, 0);
		if (puddle == nullptr) {
			return -1;
		}
		// Set _mirange so after _mirange-- in ProcessAcidPuddle, (range % 5) == 0 triggers immediately.
		puddle->_mirange = 101;
		puddle->_mimfnum = 0;
		const int hpBefore = mon->hitPoints;
		ProcessAcidPuddle(*puddle);
		return hpBefore - mon->hitPoints;
	};

	const int expectedNormalDam = 54 << 6;
	EXPECT_EQ(runSingleTickDamage(0, false), expectedNormalDam);
	EXPECT_EQ(runSingleTickDamage(IMMUNE_ACID, true), expectedNormalDam >> 2);
	EXPECT_EQ(runSingleTickDamage(IMMUNE_ACID, false), 0);
}

TEST_F(BalanceSerenity090cTest, LoxleyAcidPuddleIsolationMonsterDefilerAndUniqueTableUnchanged)
{
	InitMissiles();
	InitLevelMonsters();

	// Acid Spitter (monster-sourced TARGET_PLAYERS): _midam must remain exactly as passed.
	Monster &spitter = Monsters[0];
	spitter = {};
	spitter.intelligence = 2;
	spitter.uniqueType = UniqueMonsterType::None;
	Missile *spitterPuddle = AddMissile({ 45, 45 }, { 0, 0 }, Direction::South, MissileID::AcidPuddle, TARGET_PLAYERS, 0, 3, 0);
	ASSERT_NE(spitterPuddle, nullptr);
	EXPECT_EQ(spitterPuddle->_midam, 3);
	EXPECT_FALSE(spitterPuddle->isDefilerFirePuddle);

	// Andariel (monster-sourced TARGET_PLAYERS): _midam must remain exactly as passed.
	Monster &andariel = Monsters[1];
	andariel = {};
	andariel.intelligence = 3;
	andariel.uniqueType = UniqueMonsterType::Andariel;
	Missile *andarielPuddle = AddMissile({ 46, 46 }, { 0, 0 }, Direction::South, MissileID::AcidPuddle, TARGET_PLAYERS, 1, 4, 0);
	ASSERT_NE(andarielPuddle, nullptr);
	EXPECT_EQ(andarielPuddle->_midam, 4);
	EXPECT_FALSE(andarielPuddle->isDefilerFirePuddle);

	// Defiler fiery AcidPuddle (2/3/4/5): _midam must remain exactly 2/3/4/5 and isDefilerFirePuddle == true.
	Monster &defiler = Monsters[2];
	defiler = {};
	defiler.intelligence = 3;
	defiler.uniqueType = UniqueMonsterType::Defiler;
	for (int dam : { 2, 3, 4, 5 }) {
		InitMissiles();
		Missile *defilerPuddle = AddMissile({ 47, 47 }, { 0, 0 }, Direction::South, MissileID::AcidPuddle, TARGET_PLAYERS, 2, dam, 0);
		ASSERT_NE(defilerPuddle, nullptr);
		EXPECT_EQ(defilerPuddle->_midam, dam);
		EXPECT_TRUE(defilerPuddle->isDefilerFirePuddle);
	}

	// UniqueItems[112] (Loxley) table entry stays untouched.
	EXPECT_EQ(static_cast<int>(UITEM_LOXLEYSBEND), 112);
	EXPECT_STREQ(UniqueItems[112].UIName, "Loxley");
	EXPECT_EQ(UniqueItems[112].UIItemId, UITYPE_WARBOW);
	EXPECT_EQ(UniqueItems[112].UIValue, 35000);
}

} // namespace
} // namespace devilution
