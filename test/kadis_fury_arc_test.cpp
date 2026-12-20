#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include <gtest/gtest.h>

#include "diablo.h"
#include "effects.h"
#include "engine/random.hpp"
#include "engine/render/infobox_layout.hpp"
#include "engine/render/scrollrt.h"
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
#include "objects.h"
#include "player.h"
#include "realm/dx_eternity_guard.h"
#include "spelldat.h"
#include "textdat.h"

namespace devilution {

extern Point AndarielSanctuaryWorldCenter;
extern Rectangle AndarielSanctuaryWorldBounds;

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

class KadisFuryArcTest : public ::testing::Test {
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
		prevSanctuaryCenter_ = AndarielSanctuaryWorldCenter;
		prevSanctuaryBounds_ = AndarielSanctuaryWorldBounds;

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
		CreatePlayer(*MyPlayer, HeroClass::Warrior);
		MyPlayer->plractive = true;
		MyPlayer->plrlevel = currlevel;
		MyPlayer->_pLevel = 50;
		MyPlayer->_pDexterity = 250;
		MyPlayer->_pBaseDex = 250;
		MyPlayer->_pStrength = 250;
		MyPlayer->_pBaseStr = 250;
		MyPlayer->position.tile = { 39, 40 };
		MyPlayer->position.future = { 39, 40 };
		MyPlayer->position.old = { 39, 40 };

		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		ClearUniqueItemFlags();
		ClearKadisFuryArcVisuals();
		ResetKadisFuryArcCooldowns();
		GetRealmClient().ResetMonsterCombatTracking(true);

		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dItem, 0, sizeof(dItem));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dTransVal, 1, sizeof(dTransVal));
		for (auto &obj : Objects) {
			obj = {};
		}
		ActiveObjectCount = 0;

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
		ClearKadisFuryArcVisuals();
		ResetKadisFuryArcCooldowns();
		GetRealmClient().ResetMonsterCombatTracking(false);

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
		AndarielSanctuaryWorldCenter = prevSanctuaryCenter_;
		AndarielSanctuaryWorldBounds = prevSanctuaryBounds_;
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

	void EquipKadisFury(Player &player)
	{
		player.InvBody[INVLOC_HAND_LEFT] = MakeUnique(UITEM_KADISFURY, player);
		CalcPlrInv(player, false);
		ASSERT_TRUE(HasUniqueEquipped(player, UITEM_KADISFURY));
		ASSERT_EQ(player._pILMinDam, 25);
		ASSERT_EQ(player._pILMaxDam, 50);
	}

	Monster &SpawnMonster(_monster_id mtype, Point pos, int hp = 500, uint16_t res = 0)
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
			for (auto &anim : LevelMonsterTypes[typeIdx].anims) {
				anim.frames = 8;
				anim.rate = 1;
			}
		}
		Monster *monster = AddMonster(pos, Direction::South, typeIdx, true);
		EXPECT_NE(monster, nullptr);
		monster->position.tile = pos;
		monster->position.future = pos;
		monster->position.old = pos;
		monster->mode = MonsterMode::Stand;
		monster->hitPoints = hp << 6;
		monster->maxHitPoints = hp << 6;
		monster->resistance = res;
		monster->activeForTicks = 0;
		monster->whoHit = 0;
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
	Point prevSanctuaryCenter_ {};
	Rectangle prevSanctuaryBounds_ {};
};

// (a) Primary target takes full 25..50 unresistable lightning unchanged; (h) zero Missiles[] spawned.
TEST_F(KadisFuryArcTest, PrimaryTargetTakesFull25To50UnresistableLightningUnchanged)
{
	EquipKadisFury(*MyPlayer);

	// Lightning-immune primary target with no nearby secondaries.
	Monster &primary = SpawnMonster(MT_SKING, { 40, 40 }, 10000, IMMUNE_LIGHTNING);
	primary.uniqueType = UniqueMonsterType::None;

	int minObserved = 1000;
	int maxObserved = 0;
	int hitCount = 0;

	for (uint32_t seed = 1; seed <= 40; ++seed) {
		SetRndSeed(static_cast<int32_t>(seed * 997U));
		const int hpBefore = primary.hitPoints;
		const bool didHit = TestMonsterMHit(
		    0,
		    static_cast<int>(primary.getId()),
		    MyPlayer->_pILMinDam,
		    MyPlayer->_pILMaxDam,
		    0,
		    MissileID::WeaponExplosion,
		    DamageType::Lightning,
		    false);
		EXPECT_EQ(Missiles.size(), 0U);
		if (didHit) {
			const int dmgHp = (hpBefore - primary.hitPoints) >> 6;
			EXPECT_GE(dmgHp, 25);
			EXPECT_LE(dmgHp, 50);
			minObserved = std::min(minObserved, dmgHp);
			maxObserved = std::max(maxObserved, dmgHp);
			hitCount++;
		}
		// No secondary targets existed, so ICD must not be consumed.
		EXPECT_EQ(TestGetKadisFuryArcCooldown(0), 0);
	}

	EXPECT_GT(hitCount, 10);
	EXPECT_GE(minObserved, 25);
	EXPECT_LE(maxObserved, 50);
	EXPECT_EQ(Missiles.size(), 0U);
}

// (b) 18-tick ICD blocks back-to-back swings until 18 ticks elapse and resets cleanly on level load.
TEST_F(KadisFuryArcTest, InternalCooldown18TicksAndLevelLoadReset)
{
	EquipKadisFury(*MyPlayer);

	Monster &primary = SpawnMonster(MT_WSKELSD, { 40, 40 }, 5000, 0);
	Monster &secondary = SpawnMonster(MT_WSKELSD, { 41, 40 }, 5000, 0);

	// Swing 1: triggers arc and sets 18-tick ICD.
	SetRndSeed(12345);
	bool hit1 = false;
	for (int attempt = 0; attempt < 20 && !hit1; ++attempt) {
		hit1 = TestMonsterMHit(0, static_cast<int>(primary.getId()), 25, 50, 0, MissileID::WeaponExplosion, DamageType::Lightning, false);
	}
	ASSERT_TRUE(hit1);
	EXPECT_EQ(TestGetKadisFuryArcCooldown(0), 18);
	const int secHpAfterFirstArc = secondary.hitPoints;
	EXPECT_LT(secHpAfterFirstArc, 5000 << 6);

	// Ticks 1..17: secondary arc MUST remain blocked even when primary continues taking hits.
	for (int tick = 1; tick <= 17; ++tick) {
		ProcessPlayers();
		EXPECT_EQ(TestGetKadisFuryArcCooldown(0), 18 - tick);

		const bool hitWhileOnCd = TestMonsterMHit(0, static_cast<int>(primary.getId()), 25, 50, 0, MissileID::WeaponExplosion, DamageType::Lightning, false);
		if (hitWhileOnCd) {
			EXPECT_EQ(secondary.hitPoints, secHpAfterFirstArc) << "Arc bypassed ICD on tick " << tick;
		}
	}

	// Tick 18: ICD expires to 0; next primary hit triggers secondary arc again.
	ProcessPlayers();
	EXPECT_EQ(TestGetKadisFuryArcCooldown(0), 0);

	bool hitAfterCd = false;
	for (int attempt = 0; attempt < 20 && !hitAfterCd; ++attempt) {
		hitAfterCd = TestMonsterMHit(0, static_cast<int>(primary.getId()), 25, 50, 0, MissileID::WeaponExplosion, DamageType::Lightning, false);
	}
	ASSERT_TRUE(hitAfterCd);
	EXPECT_LT(secondary.hitPoints, secHpAfterFirstArc);
	EXPECT_EQ(TestGetKadisFuryArcCooldown(0), 18);

	// Level load reset (InitMissiles / ResetKadisFuryArcCooldowns) clears ICD immediately.
	InitMissiles();
	EXPECT_EQ(TestGetKadisFuryArcCooldown(0), 0);
	const int secHpBeforeResetSwing = secondary.hitPoints;
	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(primary.getId()), primary.position.tile, 40));
	EXPECT_LT(secondary.hitPoints, secHpBeforeResetSwing);
	EXPECT_EQ(TestGetKadisFuryArcCooldown(0), 18);

	// Per-player ICD independence: Player 0 on ICD must not block Player 1.
	CreatePlayer(Players[1], HeroClass::Warrior);
	Players[1].plractive = true;
	Players[1].plrlevel = currlevel;
	Players[1].position.tile = { 39, 41 };
	Players[1].position.future = { 39, 41 };
	Players[1].position.old = { 39, 41 };
	EXPECT_EQ(TestGetKadisFuryArcCooldown(1), 0);
	EXPECT_TRUE(TriggerKadisFuryProximityArc(1, static_cast<int>(primary.getId()), primary.position.tile, 40));
	EXPECT_EQ(TestGetKadisFuryArcCooldown(1), 18);
	EXPECT_EQ(Missiles.size(), 0U);
}

// (c) Deterministic target order (cheb asc, then lowest Monsters[] index) capped at 5 secondaries;
// (e) Exact decaying 60%/50%/40%/30%/20% unresistable damage (works vs IMMUNE_LIGHTNING);
// (h) Zero Missiles[] spawned.
TEST_F(KadisFuryArcTest, DeterministicTargetOrderCappedAtFiveAndExactDecayMath)
{
	EquipKadisFury(*MyPlayer);

	Monster &primary = SpawnMonster(MT_WSKELSD, { 40, 40 }, 1000, IMMUNE_LIGHTNING);

	// Spawn in intentionally unsorted distance order to verify strict (chebDist asc, monsterId asc) sort:
	// All secondaries are IMMUNE_LIGHTNING to prove unresistable arc damage.
	Monster &mDist3A = SpawnMonster(MT_WSKELSD, { 43, 40 }, 1000, IMMUNE_LIGHTNING);   // cheb 3, lower id
	Monster &mDist2A = SpawnMonster(MT_WSKELSD, { 42, 40 }, 1000, IMMUNE_LIGHTNING);   // cheb 2, lower id
	Monster &mDist4 = SpawnMonster(MT_WSKELSD, { 44, 40 }, 1000, IMMUNE_LIGHTNING);    // cheb 4 (out of range)
	Monster &mDist1A = SpawnMonster(MT_WSKELSD, { 41, 40 }, 1000, IMMUNE_LIGHTNING);   // cheb 1, lower id
	Monster &mDist3B = SpawnMonster(MT_WSKELSD, { 40, 43 }, 1000, IMMUNE_LIGHTNING);   // cheb 3, mid id (6th -> capped out)
	Monster &mDist2B = SpawnMonster(MT_WSKELSD, { 40, 42 }, 1000, IMMUNE_LIGHTNING);   // cheb 2, higher id
	Monster &mDist1B = SpawnMonster(MT_WSKELSD, { 40, 41 }, 1000, IMMUNE_LIGHTNING);   // cheb 1, higher id
	Monster &mDist3C = SpawnMonster(MT_WSKELSD, { 37, 40 }, 1000, IMMUNE_LIGHTNING);   // cheb 3, highest id (7th -> capped out)

	ASSERT_LT(mDist1A.getId(), mDist1B.getId());
	ASSERT_LT(mDist2A.getId(), mDist2B.getId());
	ASSERT_LT(mDist3A.getId(), mDist3B.getId());
	ASSERT_LT(mDist3B.getId(), mDist3C.getId());

	SetRndSeed(424242);
	const int primaryHpBefore = primary.hitPoints;
	bool hit = false;
	for (int attempt = 0; attempt < 20 && !hit; ++attempt) {
		hit = TestMonsterMHit(0, static_cast<int>(primary.getId()), 25, 50, 0, MissileID::WeaponExplosion, DamageType::Lightning, false);
	}
	ASSERT_TRUE(hit);

	const int rolledHp = (primaryHpBefore - primary.hitPoints) >> 6;
	ASSERT_GE(rolledHp, 25);
	ASSERT_LE(rolledHp, 50);

	// Expected sorted top-5: mDist1A (60%), mDist1B (50%), mDist2A (40%), mDist2B (30%), mDist3A (20%).
	const std::array<Monster *, 5> expectedOrder = { &mDist1A, &mDist1B, &mDist2A, &mDist2B, &mDist3A };
	const std::array<int, 5> expectedDecayPct = { 60, 50, 40, 30, 20 };

	for (size_t i = 0; i < expectedOrder.size(); ++i) {
		const int expectedHpLoss = std::max(1, (rolledHp * expectedDecayPct[i]) / 100);
		const int actualFixedLoss = (1000 << 6) - expectedOrder[i]->hitPoints;
		EXPECT_EQ(actualFixedLoss, expectedHpLoss << 6)
		    << "Rank " << i << " (pct=" << expectedDecayPct[i] << ", rolled=" << rolledHp << ")";
	}

	// 6th & 7th in-range targets (beyond cap of 5) and cheb == 4 target must be untouched.
	EXPECT_EQ(mDist3B.hitPoints, 1000 << 6);
	EXPECT_EQ(mDist3C.hitPoints, 1000 << 6);
	EXPECT_EQ(mDist4.hitPoints, 1000 << 6);
	EXPECT_EQ(Missiles.size(), 0U);

	// Minimum 1 HP floor check when rolledLightningHp == 1 (20% of 1 -> clamped to 1 HP).
	ResetKadisFuryArcCooldowns();
	const int hpBeforeMinFloor = mDist3A.hitPoints;
	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(primary.getId()), primary.position.tile, 1));
	EXPECT_EQ(hpBeforeMinFloor - mDist3A.hitPoints, 1 << 6);
	EXPECT_EQ(Missiles.size(), 0U);
}

// (d) LineClear() blocks arcs across walls and closed doors (never pulls or damages through blockers).
TEST_F(KadisFuryArcTest, LineClearBlocksAcrossWallsAndClosedDoors)
{
	EquipKadisFury(*MyPlayer);

	Monster &primary = SpawnMonster(MT_WSKELSD, { 40, 40 }, 1000, 0);
	Monster &behindWall = SpawnMonster(MT_WSKELSD, { 42, 40 }, 1000, 0);
	Monster &behindClosedDoor = SpawnMonster(MT_WSKELSD, { 38, 40 }, 1000, 0);
	Monster &clearLos = SpawnMonster(MT_WSKELSD, { 40, 42 }, 1000, 0);

	// Place solid/BlockMissile wall tile at (41, 40) between primary (40,40) and behindWall (42,40).
	dPiece[41][40] = 2;

	// Place closed door object at (39, 40) between primary (40,40) and behindClosedDoor (38,40).
	Objects[0] = {};
	Objects[0]._otype = _object_id::OBJ_L1LDOOR;
	Objects[0].position = { 39, 40 };
	Objects[0]._oSolidFlag = true;
	Objects[0]._oMissFlag = false;
	dObject[39][40] = 1;

	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(primary.getId()), primary.position.tile, 50));

	// Clear LOS target is damaged and woken; walled & closed-door targets are untouched and stay dormant.
	EXPECT_EQ((1000 << 6) - clearLos.hitPoints, 30 << 6); // 60% of 50 == 30 HP
	EXPECT_EQ(clearLos.activeForTicks, UINT8_MAX);

	EXPECT_EQ(behindWall.hitPoints, 1000 << 6);
	EXPECT_EQ(behindWall.activeForTicks, 0);

	EXPECT_EQ(behindClosedDoor.hitPoints, 1000 << 6);
	EXPECT_EQ(behindClosedDoor.activeForTicks, 0);

	// Open the door (_oMissFlag = true): arc now passes through the open doorway, wall still blocks.
	Objects[0]._oMissFlag = true;
	Objects[0]._oSolidFlag = false;
	ResetKadisFuryArcCooldowns();
	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(primary.getId()), primary.position.tile, 50));

	EXPECT_LT(behindClosedDoor.hitPoints, 1000 << 6);
	EXPECT_EQ(behindClosedDoor.activeForTicks, UINT8_MAX);
	EXPECT_EQ(behindWall.hitPoints, 1000 << 6);
	EXPECT_EQ(behindWall.activeForTicks, 0);
	EXPECT_EQ(Missiles.size(), 0U);

	// Adjacent cheb == 1 diagonal corner: (40,40) -> (41,41) blocked when both (41,40) and (40,41) are walls/closed doors.
	InitLevelMonsters();
	std::memset(dMonster, 0, sizeof(dMonster));
	std::memset(dObject, 0, sizeof(dObject));
	for (int x = 25; x <= 60; ++x) {
		for (int y = 25; y <= 60; ++y) {
			dPiece[x][y] = 1;
		}
	}
	ResetKadisFuryArcCooldowns();

	Monster &diagPrimary = SpawnMonster(MT_WSKELSD, { 40, 40 }, 1000, 0);
	Monster &diagTarget = SpawnMonster(MT_WSKELSD, { 41, 41 }, 1000, 0);

	// Corner 1: solid wall at (41,40) + closed door at (40,41) -> diagonal cheb == 1 blocked.
	dPiece[41][40] = 2;
	Objects[0] = {};
	Objects[0]._otype = _object_id::OBJ_L1LDOOR;
	Objects[0].position = { 40, 41 };
	Objects[0]._oSolidFlag = true;
	Objects[0]._oMissFlag = false;
	dObject[40][41] = 1;

	EXPECT_FALSE(TriggerKadisFuryProximityArc(0, static_cast<int>(diagPrimary.getId()), diagPrimary.position.tile, 50));
	EXPECT_EQ(diagTarget.hitPoints, 1000 << 6);
	EXPECT_EQ(diagTarget.activeForTicks, 0);

	// Open the door at (40,41) -> diagonal corner now has an open side and arcs cleanly.
	Objects[0]._oMissFlag = true;
	Objects[0]._oSolidFlag = false;
	EXPECT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(diagPrimary.getId()), diagPrimary.position.tile, 50));
	EXPECT_EQ((1000 << 6) - diagTarget.hitPoints, 30 << 6);
	EXPECT_EQ(diagTarget.activeForTicks, UINT8_MAX);
	EXPECT_EQ(Missiles.size(), 0U);
}

// (f) Zero MM_GOTHIT (MonsterMode::HitRecovery) stunlock on surviving secondaries; preserves active swings.
TEST_F(KadisFuryArcTest, ZeroHitRecoveryStunlockOnSurvivingSecondaries)
{
	EquipKadisFury(*MyPlayer);

	Monster &primary = SpawnMonster(MT_WSKELSD, { 40, 40 }, 1000, 0);
	Monster &standingSec = SpawnMonster(MT_WSKELSD, { 41, 40 }, 200, 0);
	Monster &swingingSec = SpawnMonster(MT_WSKELSD, { 40, 41 }, 200, 0);

	swingingSec.mode = MonsterMode::MeleeAttack;
	swingingSec.activeForTicks = UINT8_MAX;
	swingingSec.enemy = 0;
	swingingSec.animInfo.currentFrame = 3;

	// 50 HP rolled -> 30 HP & 25 HP secondary hits (far above IsHardHit threshold for 200 HP monsters).
	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(primary.getId()), primary.position.tile, 50));

	EXPECT_EQ((200 << 6) - standingSec.hitPoints, 30 << 6);
	EXPECT_NE(standingSec.mode, MonsterMode::HitRecovery);
	EXPECT_EQ(standingSec.mode, MonsterMode::Stand);
	EXPECT_EQ(standingSec.activeForTicks, UINT8_MAX);

	EXPECT_EQ((200 << 6) - swingingSec.hitPoints, 25 << 6);
	EXPECT_NE(swingingSec.mode, MonsterMode::HitRecovery);
	EXPECT_EQ(swingingSec.mode, MonsterMode::MeleeAttack);
	EXPECT_EQ(swingingSec.animInfo.currentFrame, 3);
	EXPECT_EQ(Missiles.size(), 0U);
}

// (g) Dormant wake/aggro + Crypt 4 trio co-aggro + skip predicates + lethal M_StartKill + Closed Realm tracking;
// (h) Zero Missiles[] spawned & headless visual no-op.
TEST_F(KadisFuryArcTest, WakeSkipPredicatesLethalKillAndClosedRealmTracking)
{
	EquipKadisFury(*MyPlayer);
	gbIsClosedRealm = true;
	GetRealmClient().ResetMonsterCombatTracking(true);

	Monster &primary = SpawnMonster(MT_WSKELSD, { 40, 40 }, 1000, 0);

	// Skip-predicate targets (all within cheb <= 2):
	Monster &petrified = SpawnMonster(MT_WSKELSD, { 41, 40 }, 500, 0);
	petrified.mode = MonsterMode::Petrified;

	Monster &minion = SpawnMonster(MT_GOLEM, { 40, 41 }, 500, 0);
	minion.flags |= MFLAG_GOLEM;
	minion.flags &= ~MFLAG_BERSERK;
	ASSERT_TRUE(minion.isPlayerMinion());

	Monster &deadMon = SpawnMonster(MT_WSKELSD, { 39, 41 }, 500, 0);
	deadMon.hitPoints = 0;
	deadMon.mode = MonsterMode::Death;

	Monster &hiddenMon = SpawnMonster(MT_WSKELSD, { 41, 41 }, 500, 0);
	hiddenMon.flags |= MFLAG_HIDDEN;

	Monster &stoneGarg = SpawnMonster(MT_GARGOYLE, { 42, 40 }, 500, 0);
	stoneGarg.ai = MonsterAIID::Gargoyle;
	stoneGarg.flags |= MFLAG_ALLOW_SPECIAL;

	Monster &talker = SpawnMonster(MT_WSKELSD, { 40, 42 }, 500, 0);
	talker.talkMsg = TEXT_GARBUD1;

	// Eligible surviving dormant target (cheb 2) and eligible lethal low-HP target (cheb 3):
	Monster &dormantSurviving = SpawnMonster(MT_WSKELSD, { 42, 41 }, 500, 0);
	Monster &lethalLowHp = SpawnMonster(MT_WSKELSD, { 43, 40 }, 10, 0);

	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(primary.getId()), primary.position.tile, 50));

	// All 6 skipped targets must remain completely untouched.
	EXPECT_EQ(petrified.hitPoints, 500 << 6);
	EXPECT_EQ(minion.hitPoints, 500 << 6);
	EXPECT_EQ(deadMon.hitPoints, 0);
	EXPECT_EQ(hiddenMon.hitPoints, 500 << 6);
	EXPECT_EQ(stoneGarg.hitPoints, 500 << 6);
	EXPECT_EQ(talker.hitPoints, 500 << 6);

	// Rank 0: dormantSurviving took 60% of 50 = 30 HP, woke cleanly, and recorded Closed Realm combat damage.
	EXPECT_EQ((500 << 6) - dormantSurviving.hitPoints, 30 << 6);
	EXPECT_EQ(dormantSurviving.activeForTicks, UINT8_MAX);
	EXPECT_EQ(dormantSurviving.enemy, 0U);
	EXPECT_NE(dormantSurviving.whoHit & 1, 0);

	const auto snap = GetRealmClient().TestGetMonsterCombatSnapshot(dormantSurviving.getId());
	EXPECT_TRUE(snap.localPlayerDamaged);
	EXPECT_GT(snap.firstDamageTimeMs, 0ULL);
	EXPECT_EQ(snap.localDamageDealt, 30);
	EXPECT_EQ(snap.maxSingleHitDealt, 30);

	const realm::MonsterDropRequestPayload dropReq = RealmClient::BuildMonsterDropRequest(
	    dormantSurviving, /*gameId=*/77ULL, currlevel, snap.localDamageDealt, snap.maxSingleHitDealt, /*combatMs=*/250U);
	EXPECT_GT(dropReq.totalDamageDealt, 0);
	EXPECT_EQ(dropReq.maxSingleHitDealt, 30);
	EXPECT_EQ(dropReq.combatDurationMs, 250U);

	// Rank 1: lethalLowHp took 50% of 50 = 25 HP (>= 10 HP) -> killed via M_StartKill().
	EXPECT_EQ(lethalLowHp.mode, MonsterMode::Death);
	EXPECT_EQ(lethalLowHp.hitPoints, 0);
	EXPECT_NE(lethalLowHp.whoHit & 1, 0);

	// Zero Missiles[] spawned and HeadlessMode visual buffer stays empty.
	EXPECT_EQ(Missiles.size(), 0U);
	EXPECT_EQ(TestGetKadisFuryArcVisualCount(), 0U);

	// Crypt 4 Sanctuary trio co-aggro invariant: arc hitting dormant Malakor wakes Andariel + Venomfletch too!
	currlevel = 24;
	leveltype = DTYPE_CRYPT;
	MyPlayer->plrlevel = 24;
	AndarielSanctuaryWorldCenter = { 42, 42 };
	AndarielSanctuaryWorldBounds = { { 32, 32 }, { 20, 20 } };

	InitLevelMonsters();
	std::memset(dMonster, 0, sizeof(dMonster));
	ResetKadisFuryArcCooldowns();

	Monster &c4Primary = SpawnMonster(MT_WSKELSD, { 38, 40 }, 1000, 0);
	Monster &malakor = SpawnMonster(MT_BALROG, { 40, 40 }, 2000, 0); // cheb 2 from c4Primary
	malakor.flags |= MFLAG_OBSIDIAN_GUARD;
	Monster &andariel = SpawnMonster(MT_SOLBRNR, { 46, 40 }, 3000, 0); // cheb 8 (outside arc range)
	andariel.uniqueType = UniqueMonsterType::Andariel;
	Monster &venomfletch = SpawnMonster(MT_GGOATBW, { 46, 44 }, 2000, 0); // cheb 8 (outside arc range)
	venomfletch.flags |= MFLAG_VENOMFLETCH_GUARD;

	ASSERT_EQ(malakor.activeForTicks, 0);
	ASSERT_EQ(andariel.activeForTicks, 0);
	ASSERT_EQ(venomfletch.activeForTicks, 0);

	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(c4Primary.getId()), c4Primary.position.tile, 50));

	EXPECT_EQ((2000 << 6) - malakor.hitPoints, 30 << 6);
	EXPECT_EQ(malakor.activeForTicks, UINT8_MAX);
	EXPECT_EQ(andariel.activeForTicks, UINT8_MAX);
	EXPECT_EQ(venomfletch.activeForTicks, UINT8_MAX);
	EXPECT_EQ(Missiles.size(), 0U);
}

// (i) Zero struct/table/pin drift verification.
TEST_F(KadisFuryArcTest, ZeroStructTableAndProtocolPinDrift)
{
	EXPECT_EQ(realm::ProtocolVersion, 2U);
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000913U);
	EXPECT_EQ(static_cast<int>(IDI_LAST), 167);
	EXPECT_EQ(static_cast<unsigned>(DX_GUARD_EXPECTED_UNIQUE_ITEMS_COUNT), 114U);

	size_t activeUniqueCount = 0;
	while (UniqueItems[activeUniqueCount].UIItemId != UITYPE_INVALID) {
		activeUniqueCount++;
	}
	EXPECT_EQ(activeUniqueCount, 114U);
	EXPECT_EQ(MAX_SPELLS, 52);
	EXPECT_EQ(NUM_MTYPES, 138);

	// Shockwrath (internal UITEM_KADISFURY) static table entry unchanged (25..50 IPL_LIGHTDAM).
	const UniqueItem &kadis = UniqueItems[static_cast<size_t>(UITEM_KADISFURY)];
	EXPECT_STREQ(kadis.UIName, "Shockwrath");
	EXPECT_EQ(kadis.UIItemId, UITYPE_BROADSWR);
	bool foundLightDam25To50 = false;
	for (const auto &power : kadis.powers) {
		if (power.type == IPL_LIGHTDAM && power.param1 == 25 && power.param2 == 50) {
			foundLightDam25To50 = true;
			break;
		}
	}
	EXPECT_TRUE(foundLightDam25To50);
}

// (j) Simultaneous multi-kill advances RNG across each lethal secondary hit (no duplicate loot seed).
TEST_F(KadisFuryArcTest, SimultaneousMultiKillAdvancesRngWithoutDuplicateSeed)
{
	EquipKadisFury(*MyPlayer);

	// First measure RNG state after a single kill from seed 77777.
	Monster &singlePrimary = SpawnMonster(MT_WSKELSD, { 40, 40 }, 1000, 0);
	Monster &singleLowHp = SpawnMonster(MT_WSKELSD, { 41, 40 }, 5, 0);

	SetRndSeed(77777);
	const uint32_t seedBefore = GetLCGEngineState();
	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(singlePrimary.getId()), singlePrimary.position.tile, 50));
	EXPECT_EQ(singleLowHp.mode, MonsterMode::Death);
	const uint32_t seedAfterOneKill = GetLCGEngineState();
	EXPECT_NE(seedAfterOneKill, seedBefore);

	// Reset and kill 3 low-HP secondaries in a single arc from the same seed 77777.
	InitLevelMonsters();
	std::memset(dMonster, 0, sizeof(dMonster));
	ResetKadisFuryArcCooldowns();

	Monster &multiPrimary = SpawnMonster(MT_WSKELSD, { 40, 40 }, 1000, 0);
	Monster &kill1 = SpawnMonster(MT_WSKELSD, { 41, 40 }, 5, 0);
	Monster &kill2 = SpawnMonster(MT_WSKELSD, { 40, 41 }, 5, 0);
	Monster &kill3 = SpawnMonster(MT_WSKELSD, { 39, 40 }, 5, 0);

	SetRndSeed(77777);
	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(multiPrimary.getId()), multiPrimary.position.tile, 50));
	EXPECT_EQ(kill1.mode, MonsterMode::Death);
	EXPECT_EQ(kill2.mode, MonsterMode::Death);
	EXPECT_EQ(kill3.mode, MonsterMode::Death);

	const uint32_t seedAfterThreeKills = GetLCGEngineState();
	EXPECT_NE(seedAfterThreeKills, seedBefore);
	EXPECT_NE(seedAfterThreeKills, seedAfterOneKill);
	EXPECT_EQ(Missiles.size(), 0U);
}

// (k) Closed Realm combat attribution: remote player arc does NOT credit MyPlayer; local player credits once.
TEST_F(KadisFuryArcTest, ClosedRealmAttributionLocalVsRemotePlayer)
{
	EquipKadisFury(*MyPlayer);
	gbIsClosedRealm = true;
	GetRealmClient().ResetMonsterCombatTracking(true);

	CreatePlayer(Players[1], HeroClass::Warrior);
	Players[1].plractive = true;
	Players[1].plrlevel = currlevel;
	Players[1]._pLevel = 50;
	Players[1]._pStrength = 250;
	Players[1]._pBaseStr = 250;
	Players[1]._pDexterity = 250;
	Players[1]._pBaseDex = 250;
	Players[1]._pVitality = 250;
	Players[1]._pBaseVit = 250;
	Players[1]._pMagic = 250;
	Players[1]._pBaseMag = 250;
	Players[1].position.tile = { 39, 41 };
	Players[1].position.future = { 39, 41 };
	Players[1].position.old = { 39, 41 };
	EquipKadisFury(Players[1]);

	Monster &primary = SpawnMonster(MT_WSKELSD, { 40, 40 }, 1000, 0);
	Monster &secondary = SpawnMonster(MT_WSKELSD, { 41, 40 }, 500, 0);

	// Remote player (&Players[1] != MyPlayer) triggers arc: must NOT credit localPlayerDamaged or decrement local HP.
	ASSERT_TRUE(TriggerKadisFuryProximityArc(1, static_cast<int>(primary.getId()), primary.position.tile, 50));
	const auto remoteSnap = GetRealmClient().TestGetMonsterCombatSnapshot(secondary.getId());
	EXPECT_FALSE(remoteSnap.localPlayerDamaged);
	EXPECT_EQ(remoteSnap.localDamageDealt, 0);
	EXPECT_EQ(remoteSnap.maxSingleHitDealt, 0);
	EXPECT_EQ(secondary.hitPoints, 500 << 6);

	// Local player (&Players[0] == MyPlayer) triggers arc: credits localPlayerDamaged and damage exactly once.
	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(primary.getId()), primary.position.tile, 50));
	const auto localSnap = GetRealmClient().TestGetMonsterCombatSnapshot(secondary.getId());
	EXPECT_TRUE(localSnap.localPlayerDamaged);
	EXPECT_EQ(localSnap.localDamageDealt, 30);
	EXPECT_EQ(localSnap.maxSingleHitDealt, 30);
	EXPECT_EQ(secondary.hitPoints, (500 - 30) << 6);
	EXPECT_EQ(Missiles.size(), 0U);
}

// (l) Screen-coordinate projection is exact (0 px error) across all 8 cardinal/diagonal directions and distances 1..3.
TEST_F(KadisFuryArcTest, ScreenProjectionExactAcrossAllEightDirections)
{
	const Point cameraTile { 36, 36 };
	const Displacement cameraOffset { 12, -8 };
	const Point viewOriginPx { 320, 240 };
	const Point sourceTile { 42, 42 };

	auto expectedTorsoScreen = [&](Point tile) -> Point {
		const Displacement d = tile - cameraTile;
		const Displacement screenDelta {
			(d.deltaX - d.deltaY) * (TILE_WIDTH / 2),
			(d.deltaX + d.deltaY) * (TILE_HEIGHT / 2),
		};
		return viewOriginPx + cameraOffset + screenDelta + Displacement { TILE_WIDTH / 2, -TILE_HEIGHT };
	};

	Monster &primary = SpawnMonster(MT_WSKELSD, sourceTile, 500, 0);
	const Point srcPx = ResolveMonsterTorsoScreenPos(cameraTile, cameraOffset, viewOriginPx, &primary, sourceTile);
	EXPECT_EQ(srcPx, expectedTorsoScreen(sourceTile));

	struct DirCase {
		const char *name;
		Displacement step;
		Displacement expectedUnitScreenDelta;
	};
	constexpr std::array<DirCase, 8> kDirs = { {
	    { "N", { -1, -1 }, { 0, -TILE_HEIGHT } },
	    { "NE", { 0, -1 }, { TILE_WIDTH / 2, -TILE_HEIGHT / 2 } },
	    { "E", { 1, -1 }, { TILE_WIDTH, 0 } },
	    { "SE", { 1, 0 }, { TILE_WIDTH / 2, TILE_HEIGHT / 2 } },
	    { "S", { 1, 1 }, { 0, TILE_HEIGHT } },
	    { "SW", { 0, 1 }, { -TILE_WIDTH / 2, TILE_HEIGHT / 2 } },
	    { "W", { -1, 1 }, { -TILE_WIDTH, 0 } },
	    { "NW", { -1, 0 }, { -TILE_WIDTH / 2, -TILE_HEIGHT / 2 } },
	} };

	for (const DirCase &dc : kDirs) {
		for (int dist = 1; dist <= 3; ++dist) {
			const Point targetTile = sourceTile + dc.step * dist;
			Monster &target = SpawnMonster(MT_WSKELSD, targetTile, 500, 0);

			const Point dstPx = ResolveMonsterTorsoScreenPos(cameraTile, cameraOffset, viewOriginPx, &target, targetTile);
			const Point expectedDst = expectedTorsoScreen(targetTile);
			EXPECT_EQ(dstPx, expectedDst) << "dir=" << dc.name << " dist=" << dist;
			EXPECT_EQ(dstPx - srcPx, dc.expectedUnitScreenDelta * dist) << "dir=" << dc.name << " dist=" << dist;

			// Guard against the old inverted worldToScreen() sign bug: srcPx - dstPx must NOT equal +(sourceTile - targetTile).worldToScreen().
			const Displacement oldBuggySrcDelta = (sourceTile - targetTile).worldToScreen();
			EXPECT_NE(srcPx - dstPx, oldBuggySrcDelta) << "dir=" << dc.name << " dist=" << dist;

			// Clean up monster slot for next direction.
			dMonster[targetTile.x][targetTile.y] = 0;
			target.isInvalid = true;
			target.hitPoints = 0;
		}
	}
}

// (m) Live monster tracking follows moved tiles + walking sub-tile offsets and falls back cleanly on death.
TEST_F(KadisFuryArcTest, LiveMonsterTrackingFollowsWalkTileOffsetAndFallsBackOnDeath)
{
	const Point cameraTile { 36, 36 };
	const Displacement cameraOffset { 0, 0 };
	const Point viewOriginPx { 320, 240 };

	const Point initialTile { 42, 40 };
	Monster &target = SpawnMonster(MT_WSKELSD, initialTile, 500, 0);

	const Point initialPx = ResolveMonsterTorsoScreenPos(cameraTile, cameraOffset, viewOriginPx, &target, initialTile);
	const Point expectedInitialPx = viewOriginPx
	    + Displacement { ((initialTile.x - cameraTile.x) - (initialTile.y - cameraTile.y)) * (TILE_WIDTH / 2),
		      ((initialTile.x - cameraTile.x) + (initialTile.y - cameraTile.y)) * (TILE_HEIGHT / 2) }
	    + Displacement { TILE_WIDTH / 2, -TILE_HEIGHT };
	EXPECT_EQ(initialPx, expectedInitialPx);

	// Mid-effect: mob steps to a new tile with an active walking animation producing a non-zero sub-tile offset.
	const Point movedTile { 43, 41 };
	target.position.old = initialTile;
	target.position.tile = movedTile;
	target.position.future = movedTile;
	target.mode = MonsterMode::MoveSouthwards;
	target.direction = Direction::SouthEast;
	target.animInfo.setNewAnimation(std::nullopt, 8, 2);
	target.animInfo.currentFrame = 2;
	target.animInfo.tickCounterOfCurrentFrame = 1;

	const Displacement expectedWalkOffset = GetOffsetForWalking(target.animInfo, target.direction);
	ASSERT_NE(expectedWalkOffset, (Displacement { 0, 0 }));

	const Point liveWalkingPx = ResolveMonsterTorsoScreenPos(cameraTile, cameraOffset, viewOriginPx, &target, initialTile);
	const Point expectedMovedBasePx = viewOriginPx
	    + Displacement { ((movedTile.x - cameraTile.x) - (movedTile.y - cameraTile.y)) * (TILE_WIDTH / 2),
		      ((movedTile.x - cameraTile.x) + (movedTile.y - cameraTile.y)) * (TILE_HEIGHT / 2) }
	    + Displacement { TILE_WIDTH / 2, -TILE_HEIGHT };
	EXPECT_EQ(liveWalkingPx, expectedMovedBasePx + expectedWalkOffset);
	EXPECT_NE(liveWalkingPx, initialPx);

	// Sideways East walk anchors to position.future + GetOffsetForWalking (matching DrawMonsterHelper).
	const Point eastOldTile { 43, 41 };
	const Point eastFutureTile { 44, 40 };
	target.position.tile = eastOldTile;
	target.position.future = eastFutureTile;
	target.mode = MonsterMode::MoveSideways;
	target.direction = Direction::East;
	const Displacement eastWalkOffset = GetOffsetForWalking(target.animInfo, Direction::East);
	const Point expectedEastBasePx = viewOriginPx
	    + Displacement { ((eastFutureTile.x - cameraTile.x) - (eastFutureTile.y - cameraTile.y)) * (TILE_WIDTH / 2),
		      ((eastFutureTile.x - cameraTile.x) + (eastFutureTile.y - cameraTile.y)) * (TILE_HEIGHT / 2) }
	    + Displacement { TILE_WIDTH / 2, -TILE_HEIGHT };
	EXPECT_EQ(ResolveMonsterTorsoScreenPos(cameraTile, cameraOffset, viewOriginPx, &target, initialTile),
	    expectedEastBasePx + eastWalkOffset);

	// Sideways West walk anchors to position.tile + GetOffsetForWalking - {TILE_WIDTH, 0} (matching DrawMonsterHelper).
	target.position.tile = eastFutureTile;
	target.position.future = eastOldTile;
	target.direction = Direction::West;
	const Displacement westWalkOffset = GetOffsetForWalking(target.animInfo, Direction::West) - Displacement { TILE_WIDTH, 0 };
	EXPECT_EQ(ResolveMonsterTorsoScreenPos(cameraTile, cameraOffset, viewOriginPx, &target, initialTile),
	    expectedEastBasePx + westWalkOffset);

	// If the monster dies mid-arc, anchor cleanly at the fallback/death tile with zero walking offset.
	target.hitPoints = 0;
	target.mode = MonsterMode::Death;
	const Point deathFallbackTile = movedTile;
	const Point deadPx = ResolveMonsterTorsoScreenPos(cameraTile, cameraOffset, viewOriginPx, &target, deathFallbackTile);
	EXPECT_EQ(deadPx, expectedMovedBasePx);
}

TEST_F(KadisFuryArcTest, ShockwrathTooltipWrapsToTwoLinesCleanly)
{
	Item shockwrath = MakeUnique(UITEM_KADISFURY, *MyPlayer);
	const StringOrView shockwrathText = PrintItemPower(IPL_LIGHTDAM, shockwrath);
	EXPECT_EQ(shockwrathText.str(), "25-50 unresistible chain lightning dmg");

	// Non-Shockwrath IPL_LIGHTDAM items remain completely untouched.
	Item otherLight {};
	otherLight._iMagical = ITEM_QUALITY_MAGIC;
	otherLight._iLMinDam = 25;
	otherLight._iLMaxDam = 50;
	const StringOrView otherText = PrintItemPower(IPL_LIGHTDAM, otherLight);
	EXPECT_EQ(otherText.str(), "Lightning hit damage: 25-50");

	// Verify exact 2-line wrap against kUniqueInfoTextWidth (249px at 640x480) using GameFont12 metrics
	// (proportional caps ~8-9px + 1px spacing; tested across both 8px and 9px average glyph widths).
	for (int charPitch : { 9, 10 }) {
		auto measureLine = [charPitch](std::string_view sv) -> int {
			return static_cast<int>(sv.size()) * charPitch;
		};
		const std::vector<std::string> wrapped = WrapTextToPixelWidth(
		    std::string_view(shockwrathText.str().data(), shockwrathText.str().size()),
		    kUniqueInfoTextWidth,
		    measureLine);
		ASSERT_EQ(wrapped.size(), 2U);
		EXPECT_NE(wrapped[0].find(' '), std::string::npos);
		EXPECT_NE(wrapped[1].find(' '), std::string::npos);
		EXPECT_LE(measureLine(wrapped[0]), kUniqueInfoTextWidth);
		EXPECT_LE(measureLine(wrapped[1]), kUniqueInfoTextWidth);
	}
}

TEST_F(KadisFuryArcTest, ShockwrathZapSfxPathsAndNonLockstepSelector)
{
	// Enum entries must be appended strictly after PS_SLAYER_SWING_VAR3 (zero renumbering).
	EXPECT_GT(static_cast<int>(PS_SW_ZAP1), static_cast<int>(PS_SLAYER_SWING_VAR3));
	EXPECT_EQ(static_cast<int>(PS_SW_ZAP2), static_cast<int>(PS_SW_ZAP1) + 1);
	EXPECT_EQ(static_cast<int>(PS_SW_ZAP3), static_cast<int>(PS_SW_ZAP2) + 1);

	ASSERT_NE(GetSfxPath(PS_SW_ZAP1), nullptr);
	ASSERT_NE(GetSfxPath(PS_SW_ZAP2), nullptr);
	ASSERT_NE(GetSfxPath(PS_SW_ZAP3), nullptr);
	EXPECT_STREQ(GetSfxPath(PS_SW_ZAP1), "sfx\\misc\\sw-zap01.wav");
	EXPECT_STREQ(GetSfxPath(PS_SW_ZAP2), "sfx\\misc\\sw-zap02.wav");
	EXPECT_STREQ(GetSfxPath(PS_SW_ZAP3), "sfx\\misc\\sw-zap03.wav");

	// Non-lockstep proof: 60 picks must hit all 3 variants with zero consecutive repeats
	// and ZERO calls to GenerateRnd() (game RNG state stays bit-for-bit identical).
	SetRndSeed(0x13579BDF);
	const int32_t expectedNext = AdvanceRndSeed();
	SetRndSeed(0x13579BDF);

	std::array<int, 3> counts = { 0, 0, 0 };
	_sfx_id prev = SFX_NONE;
	for (int i = 0; i < 60; ++i) {
		const _sfx_id picked = PickShockwrathZapSfx();
		EXPECT_TRUE(picked == PS_SW_ZAP1 || picked == PS_SW_ZAP2 || picked == PS_SW_ZAP3);
		EXPECT_NE(picked, prev);
		counts[static_cast<size_t>(picked - PS_SW_ZAP1)]++;
		prev = picked;
	}

	EXPECT_GT(counts[0], 0);
	EXPECT_GT(counts[1], 0);
	EXPECT_GT(counts[2], 0);
	EXPECT_EQ(AdvanceRndSeed(), expectedNext);
}

TEST_F(KadisFuryArcTest, ShockwrathProcPlaysZapSfxOncePerChainWithoutTouchingGameRng)
{
	EquipKadisFury(*MyPlayer);

	Monster &primary = SpawnMonster(MT_SKING, { 40, 40 }, 10000);
	primary.uniqueType = UniqueMonsterType::None;

	// Spawn 5 valid secondary targets within range 3.
	Monster &s1 = SpawnMonster(MT_YZOMBIE, { 41, 40 }, 500);
	Monster &s2 = SpawnMonster(MT_YZOMBIE, { 39, 40 }, 500);
	Monster &s3 = SpawnMonster(MT_YZOMBIE, { 40, 41 }, 500);
	Monster &s4 = SpawnMonster(MT_YZOMBIE, { 40, 39 }, 500);
	Monster &s5 = SpawnMonster(MT_YZOMBIE, { 42, 40 }, 500);

	TestResetShockwrathZapPlayCount();

	// Missing-MPQ headless proc invokes SFX cleanly with 0 crashes and strictly ONCE
	// across a 5-target chain (never 5 overlapping clips).
	ASSERT_TRUE(TriggerKadisFuryProximityArc(0, static_cast<int>(primary.getId()), primary.position.tile, 50));
	EXPECT_LT(s1.hitPoints, 500 << 6);
	EXPECT_LT(s2.hitPoints, 500 << 6);
	EXPECT_LT(s3.hitPoints, 500 << 6);
	EXPECT_LT(s4.hitPoints, 500 << 6);
	EXPECT_LT(s5.hitPoints, 500 << 6);
	EXPECT_EQ(TestGetShockwrathZapPlayCount(), 1);

	// Subsequent attempt during 18-tick ICD must not proc or replay SFX.
	EXPECT_FALSE(TriggerKadisFuryProximityArc(0, static_cast<int>(primary.getId()), primary.position.tile, 50));
	EXPECT_EQ(TestGetShockwrathZapPlayCount(), 1);

	// Direct positional SFX playback in missing-MPQ headless mode must not touch GenerateRnd().
	SetRndSeed(0x2468ACE0);
	const int32_t expectedNext = AdvanceRndSeed();
	SetRndSeed(0x2468ACE0);
	PlayShockwrathZapSfxLoc(primary.position.tile);
	EXPECT_EQ(AdvanceRndSeed(), expectedNext);
	EXPECT_EQ(TestGetShockwrathZapPlayCount(), 2);
}

TEST_F(KadisFuryArcTest, ShockwrathSuppressesDefaultVanillaLightningHitVfxOnly)
{
	// (a) Shockwrath melee lightning WeaponExplosion suppresses ONLY the default vanilla hit visual
	// (_miDrawFlag == false, no vanilla hit light flash), while preserving 25..50 unresistable
	// primary damage, proximity chain arc visual/damage, and exact AdvanceRndSeed() lockstep parity.
	HeadlessMode = false;
	EquipKadisFury(*MyPlayer);

	Monster &primary = SpawnMonster(MT_SKING, { 40, 40 }, 10000, IMMUNE_LIGHTNING);
	primary.uniqueType = UniqueMonsterType::None;
	Monster &secondary = SpawnMonster(MT_YZOMBIE, { 41, 40 }, 500, 0);

	constexpr int32_t kParitySeed = 0x5A5A5A5A;
	SetRndSeed(kParitySeed);
	const int primaryHpBefore = primary.hitPoints;
	const int secondaryHpBefore = secondary.hitPoints;

	Missile *swMissile = AddMissile(
	    primary.position.tile,
	    { 2, 0 },
	    Direction::South,
	    MissileID::WeaponExplosion,
	    TARGET_MONSTERS,
	    0,
	    0,
	    0);
	ASSERT_NE(swMissile, nullptr);
	EXPECT_FALSE(swMissile->_miDrawFlag);
	EXPECT_EQ(swMissile->_mlid, NO_LIGHT);

	ProcessMissiles();
	if (!Missiles.empty()) {
		EXPECT_FALSE(Missiles.front()._miDrawFlag);
		EXPECT_EQ(Missiles.front()._mlid, NO_LIGHT);
	}
	const int primaryDmgHp = (primaryHpBefore - primary.hitPoints) >> 6;
	EXPECT_GE(primaryDmgHp, 25);
	EXPECT_LE(primaryDmgHp, 50);
	EXPECT_LT(secondary.hitPoints, secondaryHpBefore);
	EXPECT_GT(TestGetKadisFuryArcVisualCount(), 0U);
	const int32_t shockwrathNextSeed = AdvanceRndSeed();

	// Lockstep RNG parity: forcing _miDrawFlag = true on the same seed must produce the
	// exact same AdvanceRndSeed() state (proving zero RNG/simulation drift across MP peers).
	InitMissiles();
	ClearKadisFuryArcVisuals();
	ResetKadisFuryArcCooldowns();
	primary.hitPoints = 10000 << 6;
	secondary.hitPoints = 500 << 6;

	SetRndSeed(kParitySeed);
	Missile *refMissile = AddMissile(
	    primary.position.tile,
	    { 2, 0 },
	    Direction::South,
	    MissileID::WeaponExplosion,
	    TARGET_MONSTERS,
	    0,
	    0,
	    0);
	ASSERT_NE(refMissile, nullptr);
	refMissile->_miDrawFlag = true;
	ProcessMissiles();
	EXPECT_EQ(AdvanceRndSeed(), shockwrathNextSeed);

	// (b) A non-Shockwrath weapon with ItemSpecialEffect::LightningDamage still triggers
	// the default vanilla lightning hit visual (_miDrawFlag == true and light flash active).
	InitMissiles();
	ClearKadisFuryArcVisuals();
	ResetKadisFuryArcCooldowns();
	MyPlayer->InvBody[INVLOC_HAND_LEFT].clear();
	CalcPlrInv(*MyPlayer, false);
	ASSERT_FALSE(HasUniqueEquipped(*MyPlayer, UITEM_KADISFURY));
	MyPlayer->_pIFlags |= ItemSpecialEffect::LightningDamage;
	MyPlayer->_pILMinDam = 10;
	MyPlayer->_pILMaxDam = 20;

	Missile *vanillaMissile = AddMissile(
	    primary.position.tile,
	    { 2, 0 },
	    Direction::South,
	    MissileID::WeaponExplosion,
	    TARGET_MONSTERS,
	    0,
	    0,
	    0);
	ASSERT_NE(vanillaMissile, nullptr);
	EXPECT_TRUE(vanillaMissile->_miDrawFlag);
	ProcessMissiles();
	ASSERT_FALSE(Missiles.empty());
	EXPECT_TRUE(Missiles.front()._miDrawFlag);
	EXPECT_NE(Missiles.front()._mlid, NO_LIGHT);
}

} // namespace
} // namespace devilution

