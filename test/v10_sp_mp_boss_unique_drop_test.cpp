#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "engine/path.h"
#include "engine/random.hpp"
#include "init.h"
#include "items.h"
#include "levels/gendung.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "player.h"

namespace devilution {
namespace {

class V10SpMpBossUniqueDropTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		savedDifficulty_ = sgGameInitInfo.nDifficulty;
		savedHellfire_ = gbIsHellfire;
		savedClosedRealm_ = gbIsClosedRealm;
		savedMultiplayer_ = gbIsMultiplayer;
		savedMyPlayer_ = MyPlayer;
		savedCurrLevel_ = currlevel;
		savedLevelType_ = leveltype;
		savedLevelMonsterTypeCount_ = LevelMonsterTypeCount;

		gbIsHellfire = false;
		gbIsClosedRealm = false;
		gbIsMultiplayer = false;
		sgGameInitInfo.nDifficulty = DIFF_HELL;
		currlevel = 16;
		leveltype = DTYPE_HELL;

		testPlayer_ = {};
		testPlayer_._pClass = HeroClass::Warrior;
		testPlayer_._pLevel = 45;
		MyPlayer = &testPlayer_;

		ResetFloorGrid();
		ClearUniqueItemFlags();
		InitItems();

		LevelMonsterTypeCount = 4;
		LevelMonsterTypes[0] = {};
		LevelMonsterTypes[0].type = MT_DIABLO;
		LevelMonsterTypes[0].data = &MonstersData[MT_DIABLO];
		LevelMonsterTypes[1] = {};
		LevelMonsterTypes[1].type = MT_SOLBRNR;
		LevelMonsterTypes[1].data = &MonstersData[MT_SOLBRNR];
		LevelMonsterTypes[2] = {};
		LevelMonsterTypes[2].type = MT_YZOMBIE;
		LevelMonsterTypes[2].data = &MonstersData[MT_YZOMBIE];
		LevelMonsterTypes[3] = {};
		LevelMonsterTypes[3].type = MT_DEFILER;
		LevelMonsterTypes[3].data = &MonstersData[MT_DEFILER];
	}

	void TearDown() override
	{
		sgGameInitInfo.nDifficulty = savedDifficulty_;
		gbIsHellfire = savedHellfire_;
		gbIsClosedRealm = savedClosedRealm_;
		gbIsMultiplayer = savedMultiplayer_;
		MyPlayer = savedMyPlayer_;
		currlevel = savedCurrLevel_;
		leveltype = savedLevelType_;
		LevelMonsterTypeCount = savedLevelMonsterTypeCount_;
	}

	void ResetFloorGrid()
	{
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dItem, 0, sizeof(dItem));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dFlags, 0, sizeof(dFlags));

		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[2] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		for (int x = 0; x < MAXDUNX; ++x) {
			for (int y = 0; y < MAXDUNY; ++y) {
				dPiece[x][y] = 2;
			}
		}
		for (int x = 20; x <= 60; ++x) {
			for (int y = 20; y <= 60; ++y) {
				dPiece[x][y] = 1;
			}
		}
	}

	static void ClearItemsOnly()
	{
		ActiveItemCount = 0;
		std::memset(dItem, 0, sizeof(dItem));
		for (int i = 0; i < MAXITEMS; ++i) {
			ActiveItems[i] = static_cast<uint8_t>(i);
			Items[i].clear();
		}
	}

	static Monster MakeDiablo(Point pos = { 40, 40 })
	{
		Monster m {};
		m.levelType = 0; // MT_DIABLO
		m.uniqueType = UniqueMonsterType::None;
		m.position.tile = pos;
		return m;
	}

	static Monster MakeAndariel(Point pos = { 40, 40 })
	{
		Monster m {};
		m.levelType = 1; // MT_SOLBRNR
		m.uniqueType = UniqueMonsterType::Andariel;
		m.position.tile = pos;
		return m;
	}

	static Monster MakeRegularMonster(Point pos = { 40, 40 })
	{
		Monster m {};
		m.levelType = 2; // MT_YZOMBIE
		m.uniqueType = UniqueMonsterType::None;
		m.position.tile = pos;
		return m;
	}

	static Monster MakeDefiler(Point pos = { 40, 40 })
	{
		Monster m {};
		m.levelType = 3; // MT_DEFILER
		m.uniqueType = UniqueMonsterType::Defiler;
		m.position.tile = pos;
		return m;
	}

	Player testPlayer_ {};
	_difficulty savedDifficulty_ = DIFF_NORMAL;
	bool savedHellfire_ = false;
	bool savedClosedRealm_ = false;
	bool savedMultiplayer_ = false;
	Player *savedMyPlayer_ = nullptr;
	uint8_t savedCurrLevel_ = 0;
	dungeon_type savedLevelType_ = DTYPE_TOWN;
	size_t savedLevelMonsterTypeCount_ = 0;
};

TEST_F(V10SpMpBossUniqueDropTest, EmpiricalFlat8PercentRateAcross20000Trials)
{
	constexpr int kTrials = 20000;
	gbIsClosedRealm = false;

	for (const bool isMultiplayer : { false, true }) {
		gbIsMultiplayer = isMultiplayer;
		const char *modeLabel = isMultiplayer ? "StandardMP" : "SP";

		for (const _difficulty diff : { DIFF_HELL, DIFF_TORMENT }) {
			for (const SpMpBossUniquePool pool : { SpMpBossUniquePool::Diablo, SpMpBossUniquePool::Andariel }) {
				const uint32_t seed = 0x1A2B3C4DU
				    + (isMultiplayer ? 0x10000U : 0U)
				    + (diff == DIFF_TORMENT ? 0x2000U : 0U)
				    + (pool == SpMpBossUniquePool::Andariel ? 0x300U : 0U);
				SetRndSeed(seed);

				int hits = 0;
				const HeroClass killerClass = (pool == SpMpBossUniquePool::Diablo) ? HeroClass::Warrior : HeroClass::Barbarian;
				for (int i = 0; i < kTrials; ++i) {
					const _unique_items uid = RollSpMpBossUniqueDrop(pool, diff, killerClass);
					if (uid != UITEM_INVALID) {
						++hits;
						if (pool == SpMpBossUniquePool::Diablo) {
							EXPECT_TRUE(IsAnyOf(uid, UITEM_KADISFURY, UITEM_APOSTATESCROOK, UITEM_LOXLEYSBEND));
							EXPECT_FALSE(IsAnyOf(uid, UITEM_WORLDBREAKER, UITEM_SERENITY));
						} else {
							EXPECT_TRUE(IsAnyOf(uid, UITEM_WORLDBREAKER, UITEM_SERENITY));
							EXPECT_FALSE(IsAnyOf(uid, UITEM_KADISFURY, UITEM_APOSTATESCROOK, UITEM_LOXLEYSBEND));
						}
					}
				}

				const double pct = 100.0 * static_cast<double>(hits) / static_cast<double>(kTrials);
				EXPECT_GE(pct, 7.3) << modeLabel;
				EXPECT_LE(pct, 8.7) << modeLabel;
				std::printf("[V10BossUnique %s] pool=%u diff=%d (20000 trials): hits=%d (%.3f%%)\n",
				    modeLabel, static_cast<unsigned>(pool), static_cast<int>(diff), hits, pct);
			}
		}
	}
}

TEST_F(V10SpMpBossUniqueDropTest, DiabloPool65PercentClassWeightAndOffPoolUniform20000Trials)
{
	constexpr int kTrials = 20000;
	gbIsClosedRealm = false;

	struct CaseSpec {
		HeroClass heroClass;
		_unique_items preferred; // UITEM_INVALID for off-pool uniform
		uint32_t seed;
	};
	const std::array<CaseSpec, 6> cases = { {
		{ HeroClass::Warrior, UITEM_KADISFURY, 0x31000001U },
		{ HeroClass::Sorcerer, UITEM_APOSTATESCROOK, 0x31000002U },
		{ HeroClass::Rogue, UITEM_LOXLEYSBEND, 0x31000003U },
		{ HeroClass::Barbarian, UITEM_INVALID, 0x31000004U },
		{ HeroClass::Monk, UITEM_INVALID, 0x31000005U },
		{ HeroClass::Bard, UITEM_INVALID, 0x31000006U },
	} };

	for (const CaseSpec &tc : cases) {
		SetRndSeed(tc.seed);
		int kadi = 0;
		int crook = 0;
		int loxley = 0;
		int leaks = 0;

		for (int i = 0; i < kTrials; ++i) {
			const _unique_items uid = SelectSpMpBossUniqueWeapon(SpMpBossUniquePool::Diablo, tc.heroClass);
			switch (uid) {
			case UITEM_KADISFURY:
				++kadi;
				break;
			case UITEM_APOSTATESCROOK:
				++crook;
				break;
			case UITEM_LOXLEYSBEND:
				++loxley;
				break;
			default:
				++leaks;
				break;
			}
		}

		EXPECT_EQ(leaks, 0);
		EXPECT_EQ(kadi + crook + loxley, kTrials);

		const double pctKadi = 100.0 * static_cast<double>(kadi) / static_cast<double>(kTrials);
		const double pctCrook = 100.0 * static_cast<double>(crook) / static_cast<double>(kTrials);
		const double pctLoxley = 100.0 * static_cast<double>(loxley) / static_cast<double>(kTrials);

		if (tc.preferred != UITEM_INVALID) {
			const double pctPref = (tc.preferred == UITEM_KADISFURY) ? pctKadi : (tc.preferred == UITEM_APOSTATESCROOK ? pctCrook : pctLoxley);
			EXPECT_GE(pctPref, 63.0);
			EXPECT_LE(pctPref, 67.0);
			for (const auto &[uid, pct] : std::array<std::pair<_unique_items, double>, 3> { {
			         { UITEM_KADISFURY, pctKadi },
			         { UITEM_APOSTATESCROOK, pctCrook },
			         { UITEM_LOXLEYSBEND, pctLoxley },
			     } }) {
				if (uid != tc.preferred) {
					EXPECT_GE(pct, 15.5);
					EXPECT_LE(pct, 19.5);
				}
			}
		} else {
			EXPECT_GE(pctKadi, 31.3);
			EXPECT_LE(pctKadi, 35.3);
			EXPECT_GE(pctCrook, 31.3);
			EXPECT_LE(pctCrook, 35.3);
			EXPECT_GE(pctLoxley, 31.3);
			EXPECT_LE(pctLoxley, 35.3);
		}
	}
}

TEST_F(V10SpMpBossUniqueDropTest, AndarielPool65PercentClassWeightAndOffPoolUniform20000Trials)
{
	constexpr int kTrials = 20000;
	gbIsClosedRealm = false;

	struct CaseSpec {
		HeroClass heroClass;
		_unique_items preferred; // UITEM_INVALID for off-pool uniform
		uint32_t seed;
	};
	const std::array<CaseSpec, 6> cases = { {
		{ HeroClass::Barbarian, UITEM_WORLDBREAKER, 0x41000001U },
		{ HeroClass::Monk, UITEM_SERENITY, 0x41000002U },
		{ HeroClass::Warrior, UITEM_INVALID, 0x41000003U },
		{ HeroClass::Rogue, UITEM_INVALID, 0x41000004U },
		{ HeroClass::Sorcerer, UITEM_INVALID, 0x41000005U },
		{ HeroClass::Bard, UITEM_INVALID, 0x41000006U },
	} };

	for (const CaseSpec &tc : cases) {
		SetRndSeed(tc.seed);
		int worldbreaker = 0;
		int serenity = 0;
		int leaks = 0;

		for (int i = 0; i < kTrials; ++i) {
			const _unique_items uid = SelectSpMpBossUniqueWeapon(SpMpBossUniquePool::Andariel, tc.heroClass);
			switch (uid) {
			case UITEM_WORLDBREAKER:
				++worldbreaker;
				break;
			case UITEM_SERENITY:
				++serenity;
				break;
			default:
				++leaks;
				break;
			}
		}

		EXPECT_EQ(leaks, 0);
		EXPECT_EQ(worldbreaker + serenity, kTrials);

		const double pctWb = 100.0 * static_cast<double>(worldbreaker) / static_cast<double>(kTrials);
		const double pctSer = 100.0 * static_cast<double>(serenity) / static_cast<double>(kTrials);

		if (tc.preferred != UITEM_INVALID) {
			const double pctPref = (tc.preferred == UITEM_WORLDBREAKER) ? pctWb : pctSer;
			const double pctOther = (tc.preferred == UITEM_WORLDBREAKER) ? pctSer : pctWb;
			EXPECT_GE(pctPref, 63.0);
			EXPECT_LE(pctPref, 67.0);
			EXPECT_GE(pctOther, 33.0);
			EXPECT_LE(pctOther, 37.0);
		} else {
			EXPECT_GE(pctWb, 48.0);
			EXPECT_LE(pctWb, 52.0);
			EXPECT_GE(pctSer, 48.0);
			EXPECT_LE(pctSer, 52.0);
		}
	}
}

TEST_F(V10SpMpBossUniqueDropTest, NormalNightmareAndClosedRealmProduceZeroLocalRolls)
{
	Monster diablo = MakeDiablo();
	Monster andariel = MakeAndariel();

	// 1. Normal & Nightmare MUST produce 0 drops in both SP and Standard MP.
	gbIsClosedRealm = false;
	for (const bool isMultiplayer : { false, true }) {
		gbIsMultiplayer = isMultiplayer;
		for (const _difficulty diff : { DIFF_NORMAL, DIFF_NIGHTMARE }) {
			sgGameInitInfo.nDifficulty = diff;
			SetRndSeed(0x55AA55AAU);
			const uint32_t seedBefore = GetLCGEngineState();
			for (int i = 0; i < 5000; ++i) {
				EXPECT_EQ(RollSpMpBossUniqueDrop(SpMpBossUniquePool::Diablo, diff, HeroClass::Warrior), UITEM_INVALID);
				EXPECT_EQ(RollSpMpBossUniqueDrop(SpMpBossUniquePool::Andariel, diff, HeroClass::Barbarian), UITEM_INVALID);
			}
			EXPECT_EQ(GetLCGEngineState(), seedBefore);

			currlevel = 16;
			EXPECT_EQ(SpawnSpMpBossUniqueDrop(diablo, diablo.position.tile, /*sendmsg=*/false, &testPlayer_), nullptr);
			currlevel = 24;
			EXPECT_EQ(SpawnSpMpBossUniqueDrop(andariel, andariel.position.tile, /*sendmsg=*/false, &testPlayer_), nullptr);
			EXPECT_EQ(ActiveItemCount, 0);
		}
	}

	// 2. Closed Realm (gbIsClosedRealm == true) MUST return early with 0 local rolls & untouched RNG.
	for (const bool isMultiplayer : { true, false }) {
		gbIsClosedRealm = true;
		gbIsMultiplayer = isMultiplayer;
		sgGameInitInfo.nDifficulty = DIFF_TORMENT;

		SetRndSeed(0xCAFEBABEU);
		const uint32_t seedBefore = GetLCGEngineState();

		for (int i = 0; i < 5000; ++i) {
			EXPECT_EQ(RollSpMpBossUniqueDrop(SpMpBossUniquePool::Diablo, DIFF_HELL, HeroClass::Warrior), UITEM_INVALID);
			EXPECT_EQ(RollSpMpBossUniqueDrop(SpMpBossUniquePool::Andariel, DIFF_TORMENT, HeroClass::Monk), UITEM_INVALID);
		}
		currlevel = 16;
		EXPECT_EQ(GetSpMpBossUniquePool(diablo, 16), SpMpBossUniquePool::None);
		EXPECT_EQ(SpawnSpMpBossUniqueDrop(diablo, diablo.position.tile, /*sendmsg=*/false, &testPlayer_), nullptr);
		currlevel = 24;
		EXPECT_EQ(GetSpMpBossUniquePool(andariel, 24), SpMpBossUniquePool::None);
		EXPECT_EQ(SpawnSpMpBossUniqueDrop(andariel, andariel.position.tile, /*sendmsg=*/false, &testPlayer_), nullptr);

		EXPECT_EQ(GetLCGEngineState(), seedBefore);
		EXPECT_EQ(ActiveItemCount, 0);
	}
}

TEST_F(V10SpMpBossUniqueDropTest, StandardMpLockstepBitIdenticalAndKillerClassAuthoritative)
{
	gbIsClosedRealm = false;
	gbIsMultiplayer = true;
	sgGameInitInfo.nDifficulty = DIFF_HELL;

	// Identical seed sequences across two independent runs produce bit-identical drop sequences.
	constexpr int kKills = 4000;
	auto runSequence = [&](SpMpBossUniquePool pool, HeroClass killerClass, uint32_t seed) {
		SetRndSeed(seed);
		std::vector<_unique_items> seq;
		seq.reserve(kKills);
		for (int i = 0; i < kKills; ++i) {
			seq.push_back(RollSpMpBossUniqueDrop(pool, DIFF_HELL, killerClass));
		}
		return seq;
	};

	const auto peerADiablo = runSequence(SpMpBossUniquePool::Diablo, HeroClass::Sorcerer, 0xDEADBEEFU);
	const auto peerBDiablo = runSequence(SpMpBossUniquePool::Diablo, HeroClass::Sorcerer, 0xDEADBEEFU);
	EXPECT_EQ(peerADiablo, peerBDiablo);

	const auto peerAAndariel = runSequence(SpMpBossUniquePool::Andariel, HeroClass::Monk, 0xFEEDFACEU);
	const auto peerBAndariel = runSequence(SpMpBossUniquePool::Andariel, HeroClass::Monk, 0xFEEDFACEU);
	EXPECT_EQ(peerAAndariel, peerBAndariel);

	// Verify SpawnSpMpBossUniqueDrop uses killer->_pClass (not MyPlayer->_pClass) so Peer A & Peer B match.
	Player killerSorc {};
	killerSorc._pClass = HeroClass::Sorcerer;
	Player localPeerWarrior {};
	localPeerWarrior._pClass = HeroClass::Warrior;
	Player localPeerRogue {};
	localPeerRogue._pClass = HeroClass::Rogue;

	Monster diablo = MakeDiablo({ 40, 40 });
	currlevel = 16;

	uint32_t hitSeed = 0;
	for (uint32_t s = 1; s < 10000; ++s) {
		SetRndSeed(s);
		if (RollSpMpBossUniqueDrop(SpMpBossUniquePool::Diablo, DIFF_HELL, HeroClass::Sorcerer) != UITEM_INVALID) {
			hitSeed = s;
			break;
		}
	}
	ASSERT_NE(hitSeed, 0U);

	// Peer A (MyPlayer = Warrior, killer = Sorcerer)
	ClearItemsOnly();
	ClearUniqueItemFlags();
	MyPlayer = &localPeerWarrior;
	SetRndSeed(hitSeed);
	Item *itemPeerA = SpawnSpMpBossUniqueDrop(diablo, diablo.position.tile, /*sendmsg=*/false, &killerSorc);
	ASSERT_NE(itemPeerA, nullptr);
	const int uidA = itemPeerA->_iUid;
	const uint32_t seedA = itemPeerA->_iSeed;
	const Point posA = itemPeerA->position;

	// Peer B (MyPlayer = Rogue, killer = Sorcerer)
	ClearItemsOnly();
	ClearUniqueItemFlags();
	MyPlayer = &localPeerRogue;
	SetRndSeed(hitSeed);
	Item *itemPeerB = SpawnSpMpBossUniqueDrop(diablo, diablo.position.tile, /*sendmsg=*/false, &killerSorc);
	ASSERT_NE(itemPeerB, nullptr);

	EXPECT_EQ(itemPeerB->_iUid, uidA);
	EXPECT_EQ(itemPeerB->_iSeed, seedA);
	EXPECT_EQ(itemPeerB->position, posA);
	EXPECT_EQ(itemPeerB->_iMagical, ITEM_QUALITY_UNIQUE);
}

TEST_F(V10SpMpBossUniqueDropTest, BossFloorIsolationFloorSpawnNoCollisionAndCheckUniqueExclusion)
{
	gbIsClosedRealm = false;
	gbIsMultiplayer = false;
	sgGameInitInfo.nDifficulty = DIFF_TORMENT;

	Monster diablo = MakeDiablo({ 40, 40 });
	Monster andariel = MakeAndariel({ 40, 40 });
	Monster defiler = MakeDefiler({ 40, 40 });
	Monster zombie = MakeRegularMonster({ 40, 40 });
	Monster minionDiablo = MakeDiablo({ 40, 40 });
	minionDiablo.flags |= MFLAG_GOLEM;

	// Pool eligibility strictly enforces boss identity + exact floor + non-minion.
	EXPECT_EQ(GetSpMpBossUniquePool(diablo, 16), SpMpBossUniquePool::Diablo);
	EXPECT_EQ(GetSpMpBossUniquePool(diablo, 15), SpMpBossUniquePool::None);
	EXPECT_EQ(GetSpMpBossUniquePool(diablo, 24), SpMpBossUniquePool::None);
	EXPECT_EQ(GetSpMpBossUniquePool(andariel, 24), SpMpBossUniquePool::Andariel);
	EXPECT_EQ(GetSpMpBossUniquePool(andariel, 23), SpMpBossUniquePool::None);
	EXPECT_EQ(GetSpMpBossUniquePool(andariel, 16), SpMpBossUniquePool::None);
	EXPECT_EQ(GetSpMpBossUniquePool(defiler, 20), SpMpBossUniquePool::None);
	EXPECT_EQ(GetSpMpBossUniquePool(zombie, 16), SpMpBossUniquePool::None);
	EXPECT_EQ(GetSpMpBossUniquePool(minionDiablo, 16), SpMpBossUniquePool::None);

	// Co-existence with SpawnSpBossSuperiorDrops: distinct non-solid tiles, no collision.
	for (const bool isAndariel : { false, true }) {
		Monster boss = isAndariel ? MakeAndariel({ 40, 40 }) : MakeDiablo({ 40, 40 });
		currlevel = isAndariel ? 24 : 16;
		testPlayer_._pClass = isAndariel ? HeroClass::Monk : HeroClass::Warrior;

		Item *uniqueSpawned = nullptr;
		int superiorCount = 0;
		for (uint32_t seed = 0x90000001U; seed < 0x90001000U; ++seed) {
			ResetFloorGrid();
			ClearItemsOnly();
			ClearUniqueItemFlags();
			SetRndSeed(seed);
			superiorCount = SpawnSpBossSuperiorDrops(boss, boss.position.tile, /*sendmsg=*/false, &testPlayer_);
			uniqueSpawned = SpawnSpMpBossUniqueDrop(boss, boss.position.tile, /*sendmsg=*/false, &testPlayer_);
			if (uniqueSpawned != nullptr)
				break;
		}
		ASSERT_NE(uniqueSpawned, nullptr);
		EXPECT_GE(superiorCount, 1);
		EXPECT_EQ(ActiveItemCount, superiorCount + 1);
		EXPECT_EQ(uniqueSpawned->_iMagical, ITEM_QUALITY_UNIQUE);
		if (isAndariel) {
			EXPECT_TRUE(IsAnyOf(uniqueSpawned->_iUid, UITEM_WORLDBREAKER, UITEM_SERENITY));
		} else {
			EXPECT_TRUE(IsAnyOf(uniqueSpawned->_iUid, UITEM_KADISFURY, UITEM_APOSTATESCROOK, UITEM_LOXLEYSBEND));
		}

		std::set<std::pair<int, int>> occupiedTiles;
		for (int i = 0; i < ActiveItemCount; ++i) {
			const int ii = ActiveItems[i];
			const Item &it = Items[ii];
			ASSERT_TRUE(InDungeonBounds(it.position));
			EXPECT_FALSE(IsTileSolid(it.position));
			EXPECT_EQ(dItem[it.position.x][it.position.y], ii + 1);
			EXPECT_TRUE(occupiedTiles.insert({ it.position.x, it.position.y }).second);
		}
	}

	// Verify CheckUnique() still unconditionally excludes UITEM_SERENITY..UITEM_WORLDBREAKER (109..113).
	ClearUniqueItemFlags();
	for (const _unique_items bossUid : { UITEM_SERENITY, UITEM_KADISFURY, UITEM_APOSTATESCROOK, UITEM_LOXLEYSBEND, UITEM_WORLDBREAKER }) {
		_item_indexes baseIdx = IDI_NONE;
		for (int i = 0; i <= IDI_LAST; ++i) {
			if (AllItemsList[static_cast<size_t>(i)].iItemId == UniqueItems[bossUid].UIItemId) {
				baseIdx = static_cast<_item_indexes>(i);
				break;
			}
		}
		ASSERT_NE(baseIdx, IDI_NONE);
		Item probe {};
		InitializeItem(probe, baseIdx);
		for (int trial = 0; trial < 200; ++trial) {
			SetRndSeed(0xA0000001U + static_cast<uint32_t>(trial));
			const _unique_items rolled = TestCheckUnique(probe, 50, 100, /*recreate=*/false);
			EXPECT_FALSE(rolled >= UITEM_SERENITY && rolled <= UITEM_WORLDBREAKER);
		}
	}
}

} // namespace
} // namespace devilution
