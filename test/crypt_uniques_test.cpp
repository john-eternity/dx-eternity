#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/random.hpp"
#include "init.h"
#include "levels/gendung.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "monstdat.h"
#include "monster.h"
#include "mpq/mpq_reader.hpp"
#include "mpq/mpq_writer.hpp"
#include "multi.h"
#include "player.h"
#include "quests.h"

namespace devilution {

extern Point CryptUpStairsMegaPos;
extern Point CryptDownStairsMegaPos;
void PlaceUniqueMonsters();

namespace {

constexpr uint16_t kWalkablePiece = 1;
constexpr uint16_t kSolidPiece = 2;

int ChebyshevDistance(Point a, Point b)
{
	return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

class CryptUniquesTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsHellfire_ = gbIsHellfire;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsSpawn_ = gbIsSpawn;
		prevVanilla_ = gbVanilla;
		prevDifficulty_ = sgGameInitInfo.nDifficulty;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevSetLevel_ = setlevel;
		prevActivePlayers_ = gbActivePlayers;
		prevUpStairs_ = CryptUpStairsMegaPos;
		prevDownStairs_ = CryptDownStairsMegaPos;
		prevNumTrigs_ = numtrigs;
		std::copy(std::begin(trigs), std::end(trigs), prevTrigs_.begin());

		HeadlessMode = true;
		gbIsHellfire = true;
		gbIsMultiplayer = true;
		gbIsSpawn = false;
		gbVanilla = false;
		sgGameInitInfo.nDifficulty = DIFF_NORMAL;
		gbActivePlayers = 1;
		setlevel = false;
		leveltype = DTYPE_CRYPT;
		currlevel = 21;

		// Mount a tiny synthetic temp MPQ with dummy 256-byte TRNs so InitTRNForUniqueMonster()
		// runs 100% headlessly without any external retail MPQ assets.
		tempMpqPath_ = "/tmp/dx_eternity_crypt_uniques_test.mpq";
		std::remove(tempMpqPath_.c_str());
		{
			MpqWriter writer(tempMpqPath_);
			std::array<byte, 256> dummyTrn {};
			for (size_t i = 0; i < dummyTrn.size(); ++i) {
				dummyTrn[i] = static_cast<byte>(i);
			}
			ASSERT_TRUE(writer.WriteFile("monsters\\monsters\\general.trn", dummyTrn.data(), dummyTrn.size()));
			ASSERT_TRUE(writer.WriteFile("monsters\\monsters\\bhka.trn", dummyTrn.data(), dummyTrn.size()));
		}
#ifndef DISABLE_MPQ
		int32_t err = 0;
		diabdat_mpq = MpqArchive::Open(tempMpqPath_.c_str(), err);
		ASSERT_TRUE(diabdat_mpq.has_value());
#endif

		for (auto &q : Quests) {
			q._qactive = QUEST_NOTAVAIL;
		}
		if (Players.empty()) {
			Players.resize(MAX_PLRS);
		}
		Players[0].position.tile = { 0, 0 };
		Players[0].position.future = { 0, 0 };

		InitOpenDungeon();
	}

	void TearDown() override
	{
#ifndef DISABLE_MPQ
		diabdat_mpq = std::nullopt;
#endif
		if (!tempMpqPath_.empty()) {
			std::remove(tempMpqPath_.c_str());
		}

		HeadlessMode = prevHeadless_;
		gbIsHellfire = prevIsHellfire_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsSpawn = prevIsSpawn_;
		gbVanilla = prevVanilla_;
		sgGameInitInfo.nDifficulty = prevDifficulty_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		setlevel = prevSetLevel_;
		gbActivePlayers = prevActivePlayers_;
		CryptUpStairsMegaPos = prevUpStairs_;
		CryptDownStairsMegaPos = prevDownStairs_;
		numtrigs = prevNumTrigs_;
		std::copy(prevTrigs_.begin(), prevTrigs_.end(), std::begin(trigs));
	}

	void InitOpenDungeon()
	{
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dTransVal, 0, sizeof(dTransVal));
		std::memset(dungeon, 0, sizeof(dungeon));

		for (int x = 0; x < MAXDUNX; ++x) {
			for (int y = 0; y < MAXDUNY; ++y) {
				dPiece[x][y] = kSolidPiece;
				dTransVal[x][y] = 1;
			}
		}
		for (int x = 16; x < 96; ++x) {
			for (int y = 16; y < 96; ++y) {
				dPiece[x][y] = kWalkablePiece;
			}
		}

		SetPiece = {};
		InitLighting();
		ResetMonsterState();
	}

	void ResetMonsterState()
	{
		ActiveMonsterCount = 0;
		LevelMonsterTypeCount = 0;
		for (size_t i = 0; i < MaxMonsters; ++i) {
			ActiveMonsters[i] = static_cast<int>(i);
			Monsters[i] = {};
		}
		for (auto &mt : LevelMonsterTypes) {
			mt = {};
		}
		std::memset(dMonster, 0, sizeof(dMonster));
		InitLevelMonsters();
	}

	void RegisterLevelMonsterTypes(const std::vector<_monster_id> &types)
	{
		LevelMonsterTypeCount = 0;
		for (_monster_id id : types) {
			CMonster &mt = LevelMonsterTypes[LevelMonsterTypeCount++];
			mt = {};
			mt.type = id;
			mt.placeFlags = PLACE_SCATTER;
			mt.data = &MonstersData[id];
			for (auto &anim : mt.anims) {
				anim.frames = 8;
				anim.rate = 1;
			}
		}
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
	Point prevUpStairs_ { -1, -1 };
	Point prevDownStairs_ { -1, -1 };
	int prevNumTrigs_ = 0;
	std::array<TriggerStruct, MAXTRIGGERS> prevTrigs_ {};
	std::string tempMpqPath_;
};

TEST_F(CryptUniquesTest, TableInvariantsAndRetailCryptCoverage)
{
	// 1. Array length & Andariel / sentinel pins
	size_t sentinelIdx = 0;
	while (UniqueMonstersData[sentinelIdx].mtype != MT_INVALID) {
		++sentinelIdx;
	}
	ASSERT_EQ(sentinelIdx, 115U);
	EXPECT_EQ(static_cast<size_t>(UniqueMonsterType::Andariel), 100U);
	EXPECT_EQ(UniqueMonstersData[100].mtype, MT_SOLBRNR);
	EXPECT_STREQ(UniqueMonstersData[100].mName, "Andariel");
	EXPECT_EQ(UniqueMonstersData[100].mlevel, 0);

	EXPECT_EQ(UniqueMonstersData[115].mtype, MT_INVALID);
	EXPECT_EQ(UniqueMonstersData[115].mName, nullptr);

	// 2. Verify [101..114] exact mapping: 4 on dlvl 21, 4 on dlvl 22, 6 on dlvl 23
	struct ExpectedUnique {
		size_t index;
		_monster_id mtype;
		const char *name;
		const char *trn;
		uint8_t dlvl;
		uint16_t hp;
		MonsterAIID ai;
		UniqueMonsterPack pack;
		uint8_t customAc;
	};
	constexpr std::array<ExpectedUnique, 14> kExpected = { {
	    { 101, MT_GRAVEDIG, "Marrowgnaw", "bhka", 21, 1020, MonsterAIID::Scavenger, UniqueMonsterPack::Leashed, 65 },
	    { 102, MT_TOMBRAT, "Ashbone the Undying", "general", 21, 920, MonsterAIID::SkeletonMelee, UniqueMonsterPack::Leashed, 75 },
	    { 103, MT_FIREBAT, "Cinderwing", "general", 21, 780, MonsterAIID::FireBat, UniqueMonsterPack::Leashed, 85 },
	    { 104, MT_LICH, "Malvok the Apostate", "general", 21, 880, MonsterAIID::Lich, UniqueMonsterPack::Leashed, 70 },
	    { 105, MT_BIGFALL, "Gorehulk the Mangler", "bhka", 22, 1140, MonsterAIID::SkeletonMelee, UniqueMonsterPack::Leashed, 85 },
	    { 106, MT_LRDSAYTR, "Blighthoof the Gore", "general", 22, 1180, MonsterAIID::SkeletonMelee, UniqueMonsterPack::Leashed, 85 },
	    { 107, MT_SKLWING, "Dreadpinion", "bhka", 22, 1080, MonsterAIID::SkeletonMelee, UniqueMonsterPack::Leashed, 90 },
	    { 108, MT_CRYPTDMN, "Cindermaw", "general", 22, 1280, MonsterAIID::Magma, UniqueMonsterPack::Leashed, 95 },
	    { 109, MT_HELLBAT, "Ashscreech", "general", 23, 1060, MonsterAIID::Torchant, UniqueMonsterPack::Leashed, 95 },
	    { 110, MT_BONEDEMN, "Ossuary Fiend", "general", 23, 1460, MonsterAIID::BoneDemon, UniqueMonsterPack::None, 80 },
	    { 111, MT_ARCHLICH, "Arch-Cabalist Vorath", "general", 23, 1240, MonsterAIID::ArchLich, UniqueMonsterPack::Leashed, 85 },
	    { 112, MT_BICLOPS, "Fleshrender", "bhka", 23, 1420, MonsterAIID::SkeletonMelee, UniqueMonsterPack::Leashed, 95 },
	    { 113, MT_FLESTHNG, "Plaguehusk", "general", 23, 1620, MonsterAIID::SkeletonMelee, UniqueMonsterPack::Leashed, 85 },
	    { 114, MT_REAPER, "Sir Vaelen the Accursed", "bhka", 23, 1520, MonsterAIID::SkeletonMelee, UniqueMonsterPack::Leashed, 105 },
	} };

	std::set<_monster_id> coveredCryptTypes;
	for (const auto &exp : kExpected) {
		const UniqueMonsterData &row = UniqueMonstersData[exp.index];
		EXPECT_EQ(row.mtype, exp.mtype) << "index=" << exp.index;
		EXPECT_STREQ(row.mName, exp.name) << "index=" << exp.index;
		EXPECT_STREQ(row.mTrnName, exp.trn) << "index=" << exp.index;
		EXPECT_EQ(row.mlevel, exp.dlvl) << "index=" << exp.index;
		EXPECT_EQ(row.mmaxhp, exp.hp) << "index=" << exp.index;
		EXPECT_EQ(row.mAi, exp.ai) << "index=" << exp.index;
		EXPECT_EQ(row.monsterPack, exp.pack) << "index=" << exp.index;
		EXPECT_EQ(row.customArmorClass, exp.customAc) << "index=" << exp.index;
		EXPECT_EQ(row.mtalkmsg, TEXT_NONE) << "index=" << exp.index;
		EXPECT_EQ(MonstersData[exp.mtype].availability, MonsterAvailability::Retail) << "index=" << exp.index;
		EXPECT_LE(MonstersData[exp.mtype].minDunLvl, exp.dlvl) << "index=" << exp.index;
		EXPECT_GE(MonstersData[exp.mtype].maxDunLvl, exp.dlvl) << "index=" << exp.index;
		EXPECT_TRUE(coveredCryptTypes.insert(exp.mtype).second) << "Duplicate Crypt MT_* at index=" << exp.index;
	}

	// 3. Verify 1:1 coverage across ALL Retail Crypt MT_* types (minDunLvl in 21..23)
	std::set<_monster_id> allRetailCryptTypes;
	for (int id = 0; id < NUM_MTYPES; ++id) {
		const MonsterData &md = MonstersData[id];
		if (md.availability == MonsterAvailability::Retail
		    && md.minDunLvl >= 21 && md.minDunLvl <= 23) {
			allRetailCryptTypes.insert(static_cast<_monster_id>(id));
		}
	}
	EXPECT_EQ(coveredCryptTypes.size(), 14U);
	EXPECT_EQ(coveredCryptTypes, allRetailCryptTypes);
}

TEST_F(CryptUniquesTest, PlaceUniqueMonstersTraversesPastAndarielAndSpawnsCrypt1To3)
{
	struct FloorSpec {
		uint8_t dlvl;
		std::vector<_monster_id> types;
		std::vector<size_t> expectedIndices;
	};
	const std::vector<FloorSpec> floors = {
		{ 21, { MT_GRAVEDIG, MT_TOMBRAT, MT_FIREBAT, MT_LICH }, { 101, 102, 103, 104 } },
		{ 22, { MT_BIGFALL, MT_LRDSAYTR, MT_SKLWING, MT_CRYPTDMN }, { 105, 106, 107, 108 } },
		{ 23, { MT_HELLBAT, MT_BONEDEMN, MT_ARCHLICH, MT_BICLOPS, MT_FLESTHNG, MT_REAPER }, { 109, 110, 111, 112, 113, 114 } },
	};

	for (const FloorSpec &spec : floors) {
		InitOpenDungeon();
		currlevel = spec.dlvl;
		leveltype = DTYPE_CRYPT;
		setlevel = false;
		numtrigs = 2;
		trigs[0].position = { 24, 24 };
		trigs[1].position = { 84, 84 };
		CryptUpStairsMegaPos = { -1, -1 };
		CryptDownStairsMegaPos = { -1, -1 };

		RegisterLevelMonsterTypes(spec.types);
		SetRndSeed(1000 + spec.dlvl);
		PlaceUniqueMonsters();

		std::set<size_t> spawnedUniqueIndices;
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const Monster &m = Monsters[i];
			if (!m.isUnique())
				continue;
			const size_t uid = static_cast<size_t>(m.uniqueType);
			EXPECT_NE(m.uniqueType, UniqueMonsterType::Andariel) << "Andariel must not spawn on dlvl " << int(spec.dlvl);
			spawnedUniqueIndices.insert(uid);

			const UniqueMonsterData &ud = UniqueMonstersData[uid];
			EXPECT_EQ(m.maxHitPoints, ud.mmaxhp << 6);
			EXPECT_EQ(m.armorClass, ud.customArmorClass);
			EXPECT_EQ(m.level(DIFF_NORMAL), static_cast<unsigned int>(spec.dlvl) * 2U);
			if (ud.monsterPack == UniqueMonsterPack::Leashed) {
				EXPECT_GT(m.packSize, 0) << "Expected leashed pack for " << ud.mName;
			} else {
				EXPECT_EQ(m.packSize, 0) << "Expected solo unique for " << ud.mName;
			}
		}

		std::set<size_t> expectedSet(spec.expectedIndices.begin(), spec.expectedIndices.end());
		EXPECT_EQ(spawnedUniqueIndices, expectedSet) << "dlvl=" << int(spec.dlvl);
	}
}

TEST_F(CryptUniquesTest, StairExclusionChebyshevGe8EnforcedOnCrypt1To3)
{
	const std::array<std::pair<uint8_t, std::vector<_monster_id>>, 3> floors = { {
	    { 21, { MT_GRAVEDIG, MT_TOMBRAT, MT_FIREBAT, MT_LICH } },
	    { 22, { MT_BIGFALL, MT_LRDSAYTR, MT_SKLWING, MT_CRYPTDMN } },
	    { 23, { MT_HELLBAT, MT_BONEDEMN, MT_ARCHLICH, MT_BICLOPS, MT_FLESTHNG, MT_REAPER } },
	} };

	for (const auto &[dlvl, types] : floors) {
		for (uint32_t seed = 1; seed <= 25; ++seed) {
			InitOpenDungeon();
			currlevel = dlvl;
			leveltype = DTYPE_CRYPT;
			setlevel = false;

			numtrigs = 2;
			trigs[0].position = { 40, 40 }; // Entrance / up stairs
			trigs[1].position = { 70, 70 }; // Exit / down stairs
			CryptUpStairsMegaPos = { 12, 12 };
			CryptDownStairsMegaPos = { 26, 26 };
			const Point upAnchor = CryptUpStairsMegaPos.megaToWorld() + Displacement { 3, 5 };
			const Point downAnchor = CryptDownStairsMegaPos.megaToWorld() + Displacement { 3, 5 };

			RegisterLevelMonsterTypes(types);
			SetRndSeed(seed * 7919U + dlvl);
			PlaceUniqueMonsters();

			size_t uniqueCount = 0;
			for (size_t i = 0; i < ActiveMonsterCount; ++i) {
				const Monster &m = Monsters[i];
				if (!m.isUnique())
					continue;
				uniqueCount++;
				EXPECT_GE(ChebyshevDistance(m.position.tile, trigs[0].position), 8)
				    << "dlvl=" << int(dlvl) << " seed=" << seed;
				EXPECT_GE(ChebyshevDistance(m.position.tile, trigs[1].position), 8)
				    << "dlvl=" << int(dlvl) << " seed=" << seed;
				EXPECT_GE(ChebyshevDistance(m.position.tile, upAnchor), 8)
				    << "dlvl=" << int(dlvl) << " seed=" << seed;
				EXPECT_GE(ChebyshevDistance(m.position.tile, downAnchor), 8)
				    << "dlvl=" << int(dlvl) << " seed=" << seed;
			}
			EXPECT_EQ(uniqueCount, types.size());
		}
	}

	// Adversarial tight map: only a stair-adjacent box (cheb < 8) and one distant safe patch (cheb >= 8) are walkable.
	InitOpenDungeon();
	currlevel = 22;
	leveltype = DTYPE_CRYPT;
	setlevel = false;
	for (int x = 16; x < 96; ++x) {
		for (int y = 16; y < 96; ++y) {
			dPiece[x][y] = kSolidPiece;
		}
	}
	const Point stairPos { 50, 50 };
	numtrigs = 1;
	trigs[0].position = stairPos;
	CryptUpStairsMegaPos = { -1, -1 };
	CryptDownStairsMegaPos = { -1, -1 };

	// Open a large 15x15 box centered on stairPos (all within cheb <= 7)
	for (int x = stairPos.x - 7; x <= stairPos.x + 7; ++x) {
		for (int y = stairPos.y - 7; y <= stairPos.y + 7; ++y) {
			dPiece[x][y] = kWalkablePiece;
		}
	}
	// Open a 7x7 safe patch centered at (75, 75) (cheb == 25 >= 8)
	for (int x = 72; x <= 78; ++x) {
		for (int y = 72; y <= 78; ++y) {
			dPiece[x][y] = kWalkablePiece;
		}
	}

	RegisterLevelMonsterTypes({ MT_CRYPTDMN });
	SetRndSeed(424242U);
	PlaceUniqueMonsters();

	ASSERT_GT(ActiveMonsterCount, 0U);
	const Monster &cindermaw = Monsters[0];
	ASSERT_TRUE(cindermaw.isUnique());
	EXPECT_EQ(static_cast<size_t>(cindermaw.uniqueType), 108U);
	EXPECT_GE(ChebyshevDistance(cindermaw.position.tile, stairPos), 8);
}

TEST_F(CryptUniquesTest, DeterministicLockstepAcrossIdenticalSeeds)
{
	auto runOnce = [&]() {
		InitOpenDungeon();
		currlevel = 23;
		leveltype = DTYPE_CRYPT;
		setlevel = false;
		numtrigs = 2;
		trigs[0].position = { 30, 30 };
		trigs[1].position = { 80, 80 };
		CryptUpStairsMegaPos = { -1, -1 };
		CryptDownStairsMegaPos = { -1, -1 };
		RegisterLevelMonsterTypes({ MT_HELLBAT, MT_BONEDEMN, MT_ARCHLICH, MT_REAPER });
		SetRndSeed(0x12345678U);
		PlaceUniqueMonsters();

		std::vector<std::pair<size_t, Point>> positions;
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			if (Monsters[i].isUnique()) {
				positions.emplace_back(static_cast<size_t>(Monsters[i].uniqueType), Monsters[i].position.tile);
			}
		}
		return positions;
	};

	const auto first = runOnce();
	const auto second = runOnce();
	ASSERT_EQ(first.size(), 4U);
	EXPECT_EQ(first, second);
}

TEST_F(CryptUniquesTest, NightmareHellTormentXpNonOverflowAndMonotonic)
{
	// Verify every Crypt unique [101..114] across all 4 difficulties has non-wrapping unsigned int XP.
	for (size_t uid = 101; uid <= 114; ++uid) {
		const _monster_id mtype = UniqueMonstersData[uid].mtype;
		ResetMonsterState();
		RegisterLevelMonsterTypes({ mtype });

		Monster &m = Monsters[0];
		m.levelType = 0;
		m.uniqueType = static_cast<UniqueMonsterType>(uid);

		const unsigned int baseExp = MonstersData[mtype].exp;
		const unsigned int expNorm = m.exp(DIFF_NORMAL);
		const unsigned int expNm = m.exp(DIFF_NIGHTMARE);
		const unsigned int expHell = m.exp(DIFF_HELL);
		const unsigned int expTorm = m.exp(DIFF_TORMENT);

		EXPECT_EQ(expNorm, baseExp * 2U) << "uid=" << uid;
		EXPECT_EQ(expNm, 2U * (baseExp + 1000U) * 2U) << "uid=" << uid;
		EXPECT_EQ(expHell, 4U * (baseExp + 1000U) * 2U) << "uid=" << uid;
		EXPECT_EQ(expTorm, ((4U * (baseExp + 1000U) * 130U) / 100U) * 2U) << "uid=" << uid;

		EXPECT_LT(expNorm, expNm);
		EXPECT_LT(expNm, expHell);
		EXPECT_LT(expHell, expTorm);
		// Confirm Hell XP stays within uint16_t ceiling (<= 65535) for all 14 Crypt uniques.
		EXPECT_LE(expHell, 65535U) << "uid=" << uid;
	}

	// Explicit spot-checks on highest-XP Crypt uniques: MT_REAPER (6000) and MT_BONEDEMN (5000).
	ResetMonsterState();
	RegisterLevelMonsterTypes({ MT_REAPER, MT_BONEDEMN });

	Monster &reaper = Monsters[0];
	reaper.levelType = 0;
	reaper.uniqueType = static_cast<UniqueMonsterType>(114);
	EXPECT_EQ(reaper.exp(DIFF_NORMAL), 12000U);
	EXPECT_EQ(reaper.exp(DIFF_NIGHTMARE), 28000U);
	EXPECT_EQ(reaper.exp(DIFF_HELL), 56000U);
	EXPECT_EQ(reaper.exp(DIFF_TORMENT), 72800U);

	Monster &boneDemon = Monsters[1];
	boneDemon.levelType = 1;
	boneDemon.uniqueType = static_cast<UniqueMonsterType>(110);
	EXPECT_EQ(boneDemon.exp(DIFF_NORMAL), 10000U);
	EXPECT_EQ(boneDemon.exp(DIFF_NIGHTMARE), 24000U);
	EXPECT_EQ(boneDemon.exp(DIFF_HELL), 48000U);
	EXPECT_EQ(boneDemon.exp(DIFF_TORMENT), 62400U);
}

TEST_F(CryptUniquesTest, MaxMonstersCapSafetyUnderHeavyLeashedSpawns)
{
	// Stress-test dlvl 23 with all 6 Crypt 3 types (5 leashed packs + 1 solo) when ActiveMonsterCount
	// starts near or at MaxMonsters (200). Must never exceed MaxMonsters or write OOB.
	const std::array<size_t, 4> startingCounts = { 165U, MaxMonsters - 5U, MaxMonsters - 1U, MaxMonsters };

	for (size_t startCount : startingCounts) {
		InitOpenDungeon();
		currlevel = 23;
		leveltype = DTYPE_CRYPT;
		setlevel = false;
		numtrigs = 2;
		trigs[0].position = { 24, 24 };
		trigs[1].position = { 84, 84 };
		CryptUpStairsMegaPos = { -1, -1 };
		CryptDownStairsMegaPos = { -1, -1 };

		RegisterLevelMonsterTypes({ MT_HELLBAT, MT_BONEDEMN, MT_ARCHLICH, MT_BICLOPS, MT_FLESTHNG, MT_REAPER });
		ActiveMonsterCount = startCount;

		SetRndSeed(9001U + static_cast<uint32_t>(startCount));
		PlaceUniqueMonsters();

		EXPECT_LE(ActiveMonsterCount, MaxMonsters) << "startCount=" << startCount;
		EXPECT_GE(ActiveMonsterCount, startCount) << "startCount=" << startCount;
	}
}

} // namespace
} // namespace devilution
