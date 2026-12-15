#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <set>
#include <vector>

#include "diablo.h"
#include "engine/palette.h"
#include "engine/random.hpp"
#include "engine/trn.hpp"
#include "init.h"
#include "levels/drlg_l1.h"
#include "levels/gendung.h"
#include "levels/reliquary_patrol.h"
#include "levels/reliquary_wfc.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "multi.h"
#include "net/realm_client.h"
#include "objects.h"
#include "player.h"
#include "quests.h"

namespace devilution {
namespace {

constexpr uint16_t kPieceFloor = 1;
constexpr uint16_t kPieceSolidWall = 2;
constexpr uint16_t kPieceGrate = 30;
constexpr uint16_t kPieceL1LDoor = 43;
constexpr uint16_t kPieceL1RDoor = 45;
constexpr uint16_t kPieceStairsDownTrig = 114;
constexpr uint16_t kPieceStairsUpTrig = 128;

int BestiaryChebyshev(Point a, Point b)
{
	return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

class ReliquaryBestiaryTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsClosedRealm_ = gbIsClosedRealm;
		prevIsHellfire_ = gbIsHellfire;
		prevIsSpawn_ = gbIsSpawn;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevSetLevel_ = setlevel;
		prevDifficulty_ = sgGameInitInfo.nDifficulty;
		prevViewPos_ = ViewPosition;
		prevReturnPortalPos_ = ReliquaryReturnPortalPos;

		HeadlessMode = true;
		gbIsMultiplayer = false;
		gbIsClosedRealm = false;
		gbIsHellfire = false;
		gbIsSpawn = false;
		setlevel = false;
		leveltype = DTYPE_CATHEDRAL;
		currlevel = kReliquaryLevel1;
		sgGameInitInfo.nDifficulty = DIFF_NORMAL;

		for (auto &q : Quests) {
			q = {};
			q._qactive = QUEST_NOTAVAIL;
		}

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		CreatePlayer(*MyPlayer, HeroClass::Warrior);
		MyPlayer->plractive = true;
		MyPlayer->plrlevel = kReliquaryLevel1;
		MyPlayer->pOriginalCathedral = false;
		MyPlayer->_pHitPoints = 200 << 6;
		MyPlayer->_pMaxHP = 200 << 6;

		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		ResetReliquaryPatrols();
		ResetReliquaryWfcState();
	}

	void TearDown() override
	{
		ResetReliquaryPatrols();
		ResetReliquaryWfcState();
		HeadlessMode = prevHeadless_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsClosedRealm = prevIsClosedRealm_;
		gbIsHellfire = prevIsHellfire_;
		gbIsSpawn = prevIsSpawn_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		setlevel = prevSetLevel_;
		sgGameInitInfo.nDifficulty = prevDifficulty_;
		ViewPosition = prevViewPos_;
		ReliquaryReturnPortalPos = prevReturnPortalPos_;
	}

	void PopulateHeadlessTileMetadata()
	{
		for (int y = 0; y < MAXDUNY; ++y) {
			for (int x = 0; x < MAXDUNX; ++x) {
				dPiece[x][y] = kPieceSolidWall;
				dObject[x][y] = 0;
				dMonster[x][y] = 0;
				dPlayer[x][y] = 0;
				dFlags[x][y] = DungeonFlag::None;
				dTransVal[x][y] = 1;
			}
		}

		for (int my = 0; my < DMAXY; ++my) {
			for (int mx = 0; mx < DMAXX; ++mx) {
				const uint8_t t = dungeon[mx][my];
				const Point base = Point { mx, my }.megaToWorld();
				uint16_t piece = kPieceSolidWall;
				if (IsCathedralWalkableMegaTile(t)) {
					piece = kPieceFloor;
				} else if (IsCathedralGrateMegaTile(t)) {
					piece = kPieceGrate;
				} else if (t == 25) {
					piece = kPieceL1LDoor;
				} else if (t == 26) {
					piece = kPieceL1RDoor;
				}
				for (int dy = 0; dy < 2; ++dy) {
					for (int dx = 0; dx < 2; ++dx) {
						dPiece[base.x + dx][base.y + dy] = piece;
					}
				}
			}
		}

		for (int my = 0; my < DMAXY; ++my) {
			for (int mx = 0; mx < DMAXX; ++mx) {
				const uint8_t t = dungeon[mx][my];
				const Point base = Point { mx, my }.megaToWorld();
				if (t == 67) {
					dPiece[base.x][base.y] = kPieceStairsDownTrig;
				} else if (t == 75) {
					dPiece[base.x][base.y] = kPieceStairsUpTrig;
				}
			}
		}
	}

	void PrepareFullReliquaryFloor(uint8_t lvl, uint32_t seed)
	{
		currlevel = lvl;
		leveltype = DTYPE_CATHEDRAL;
		setlevel = false;
		glSeedTbl[lvl] = seed;
		SetRndSeed(seed);
		ResetReliquaryWfcState();
		ResetReliquaryPatrols();
		GenerateReliquaryLevel(seed, ENTRY_MAIN);
		PopulateHeadlessTileMetadata();
		InitL1Triggers();
		SpawnReliquarySetPieceObjects();
		MyPlayer->position.tile = ViewPosition;
		MyPlayer->position.future = ViewPosition;
		MyPlayer->plrlevel = lvl;
		InitLevelMonsters();
		GetLevelMTypes();
		InitGolems();
		InitMonsters();
	}

	bool prevHeadless_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	bool prevIsHellfire_ = false;
	bool prevIsSpawn_ = false;
	uint8_t prevCurrLevel_ = 1;
	dungeon_type prevLevelType_ = DTYPE_CATHEDRAL;
	bool prevSetLevel_ = false;
	_difficulty prevDifficulty_ = DIFF_NORMAL;
	Point prevViewPos_ { 0, 0 };
	Point prevReturnPortalPos_ { -1, -1 };
};

TEST_F(ReliquaryBestiaryTest, MonstersDataSizeAndNeverAvailabilityInvariant)
{
	EXPECT_EQ(static_cast<int>(NUM_MTYPES), 138);

	struct SlotExpectation {
		_monster_id id;
		const char *name;
		const char *assets;
		const char *trn;
	};
	constexpr std::array<SlotExpectation, 7> kExpected = { {
		{ MT_HOLOWONE, "Oathbound Warden", "black\\black", "relq_warden" },
		{ MT_PAINMSTR, "Reliquary Arbalest", "skelbow\\sklbw", "relq_arbalest" },
		{ MT_REALWEAV, "Vigilant Stonekin", "gargoyle\\gargo", "relq_stonekin" },
		{ MT_REDDTH, "Mist Stalker", "sneak\\sneak", "relq_stalker" },
		{ MT_DARKMAGE, "Apostate Archivist", "mage\\mage", "relq_archivist" },
		{ MT_UDEDBLRG, "Ashen Templar", "black\\black", "relq_templar" },
		{ MT_LTCHDMN, "Unbound Wraith", "thin\\thin", "relq_wraith" },
	} };

	const std::set<_monster_id> relqSet = {
		MT_HOLOWONE, MT_PAINMSTR, MT_REALWEAV, MT_REDDTH, MT_DARKMAGE, MT_UDEDBLRG, MT_LTCHDMN,
	};

	for (const SlotExpectation &ex : kExpected) {
		const MonsterData &md = MonstersData[ex.id];
		EXPECT_EQ(md.availability, MonsterAvailability::Never) << ex.name;
		EXPECT_STREQ(md.name, ex.name);
		EXPECT_STREQ(md.assetsSuffix, ex.assets);
		ASSERT_NE(md.trnFile, nullptr);
		EXPECT_STREQ(md.trnFile, ex.trn);
		const uint16_t tripleImm = IMMUNE_MAGIC | IMMUNE_FIRE | IMMUNE_LIGHTNING;
		EXPECT_NE(md.resistance & tripleImm, tripleImm) << ex.name;
		EXPECT_NE(md.resistanceHell & tripleImm, tripleImm) << ex.name;
	}

	// Zero leak onto Cathedral 1..4 or Crypt 21..24.
	for (uint8_t lvl : { 1, 2, 3, 4, 21, 22, 23, 24 }) {
		currlevel = lvl;
		leveltype = (lvl <= 4) ? DTYPE_CATHEDRAL : DTYPE_CRYPT;
		gbIsHellfire = (lvl >= 21);
		SetRndSeed(0x12340000U + lvl);
		InitLevelMonsters();
		GetLevelMTypes();
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			EXPECT_EQ(relqSet.count(LevelMonsterTypes[i].type), 0U)
			    << "Reliquary slot leaked onto non-Reliquary level " << static_cast<int>(lvl);
		}
	}
}

TEST_F(ReliquaryBestiaryTest, ExactReliquaryL1AndL2PoolsWithZeroBannedTypes)
{
	const std::set<_monster_id> bannedTypes = {
		// Fallen, Scavengers, Goatmen, Acid Beasts, Rhinos, Magma Demons, Succubi
		MT_RFALLSP, MT_DFALLSP, MT_YFALLSP, MT_BFALLSP,
		MT_RFALLSD, MT_DFALLSD, MT_YFALLSD, MT_BFALLSD,
		MT_NSCAV, MT_BSCAV, MT_WSCAV, MT_YSCAV,
		MT_NGOATMC, MT_BGOATMC, MT_RGOATMC, MT_GGOATMC,
		MT_NGOATBW, MT_BGOATBW, MT_RGOATBW, MT_GGOATBW,
		MT_NACID, MT_RACID, MT_BACID, MT_XACID,
		MT_HORNED, MT_MUDRUN, MT_FROSTC, MT_OBLORD,
		MT_NMAGMA, MT_YMAGMA, MT_BMAGMA, MT_WMAGMA,
		MT_SUCCUBUS, MT_SNOWWICH, MT_HLSPWN, MT_SOLBRNR,
	};

	// L1 (currlevel == 17): exact 5 regular types (+ MT_GOLEM PLACE_SPECIAL).
	currlevel = kReliquaryLevel1;
	leveltype = DTYPE_CATHEDRAL;
	SetRndSeed(0x52454C17U);
	InitLevelMonsters();
	GetLevelMTypes();
	std::set<_monster_id> l1Scatter;
	for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
		const _monster_id t = LevelMonsterTypes[i].type;
		EXPECT_EQ(bannedTypes.count(t), 0U);
		if ((LevelMonsterTypes[i].placeFlags & PLACE_SCATTER) != 0)
			l1Scatter.insert(t);
	}
	EXPECT_EQ(l1Scatter, (std::set<_monster_id> { MT_HOLOWONE, MT_PAINMSTR, MT_REALWEAV, MT_REDDTH, MT_DARKMAGE }));

	// L2 (currlevel == 18): exact 4 regular types + MT_SKING (PLACE_UNIQUE) (+ MT_GOLEM PLACE_SPECIAL).
	currlevel = kReliquaryLevel2;
	leveltype = DTYPE_CATHEDRAL;
	SetRndSeed(0x52454C18U);
	InitLevelMonsters();
	GetLevelMTypes();
	std::set<_monster_id> l2Scatter;
	bool hasSkingUnique = false;
	for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
		const _monster_id t = LevelMonsterTypes[i].type;
		EXPECT_EQ(bannedTypes.count(t), 0U);
		if ((LevelMonsterTypes[i].placeFlags & PLACE_SCATTER) != 0)
			l2Scatter.insert(t);
		if (t == MT_SKING && (LevelMonsterTypes[i].placeFlags & PLACE_UNIQUE) != 0)
			hasSkingUnique = true;
	}
	EXPECT_EQ(l2Scatter, (std::set<_monster_id> { MT_UDEDBLRG, MT_REDDTH, MT_DARKMAGE, MT_LTCHDMN }));
	EXPECT_TRUE(hasSkingUnique);
}

TEST_F(ReliquaryBestiaryTest, All14ProceduralTrnsValidAndPairwiseDistinct)
{
	constexpr std::array<const char *, 14> kTrnNames = {
		"relq_warden",
		"relq_arbalest",
		"relq_stonekin",
		"relq_stalker",
		"relq_archivist",
		"relq_templar",
		"relq_wraith",
		"relq_aldric",
		"relq_malen",
		"relq_grimspire",
		"relq_vane",
		"relq_oren",
		"relq_shroud",
		"relq_kellas",
	};

	std::array<const uint8_t *, 14> tables {};
	for (size_t i = 0; i < kTrnNames.size(); ++i) {
		tables[i] = GetReliquaryTRNByName(kTrnNames[i]);
		ASSERT_NE(tables[i], nullptr) << "Missing procedural TRN: " << kTrnNames[i];
		EXPECT_EQ(tables[i][0], 0U) << kTrnNames[i] << " must preserve transparent index 0";
		EXPECT_EQ(tables[i][255], 0U) << kTrnNames[i] << " must map index 255 -> 0";
		for (size_t idx = 1; idx < 128; ++idx) {
			EXPECT_EQ(tables[i][idx], static_cast<uint8_t>(idx)) << kTrnNames[i] << " modified non-sprite index " << idx;
		}
	}

	// All 14 TRNs must be pairwise distinct (zero reused/identical TRNs).
	for (size_t i = 0; i < tables.size(); ++i) {
		for (size_t j = i + 1; j < tables.size(); ++j) {
			EXPECT_NE(std::memcmp(tables[i], tables[j], 256), 0)
			    << "Duplicate procedural TRN between " << kTrnNames[i] << " and " << kTrnNames[j];
		}
	}
}

TEST_F(ReliquaryBestiaryTest, SixRoamingUniquesSpawnWithStairExclusionAndNoTripleImmunity)
{
	constexpr uint16_t kTripleImm = IMMUNE_MAGIC | IMMUNE_FIRE | IMMUNE_LIGHTNING;
	for (size_t u = 115; u <= 121; ++u) {
		const UniqueMonsterData &ud = UniqueMonstersData[u];
		EXPECT_NE(ud.mtype, MT_INVALID);
		ASSERT_NE(ud.mName, nullptr);
		ASSERT_NE(ud.mTrnName, nullptr);
		EXPECT_NE(GetReliquaryTRNByName(ud.mTrnName), nullptr) << ud.mName;
		EXPECT_NE(ud.mMagicRes & kTripleImm, kTripleImm) << ud.mName << " has triple immunity";
	}

	// L1 roaming uniques [115..117]
	PrepareFullReliquaryFloor(kReliquaryLevel1, 0x00170001U);
	std::set<UniqueMonsterType> foundL1;
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		const Monster &m = Monsters[ActiveMonsters[i]];
		if (m.uniqueType == UniqueMonsterType::ReliquaryAldric
		    || m.uniqueType == UniqueMonsterType::ReliquaryMalen
		    || m.uniqueType == UniqueMonsterType::ReliquaryGrimspire) {
			foundL1.insert(m.uniqueType);
			EXPECT_FALSE(IsReliquaryTileExcludedFromPatrol(m.position.tile))
			    << "L1 roaming unique spawned inside cheb < 8 stair/portal exclusion zone";
			ASSERT_NE(m.uniqueMonsterTRN, nullptr);
			const uint8_t *expectedTrn = GetReliquaryTRNByName(UniqueMonstersData[static_cast<size_t>(m.uniqueType)].mTrnName);
			ASSERT_NE(expectedTrn, nullptr);
			EXPECT_EQ(std::memcmp(m.uniqueMonsterTRN.get(), expectedTrn, 256), 0);
		}
	}
	EXPECT_EQ(foundL1.size(), 3U);

	// L2 roaming uniques [118..120]
	PrepareFullReliquaryFloor(kReliquaryLevel2, 0x00180001U);
	std::set<UniqueMonsterType> foundL2;
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		const Monster &m = Monsters[ActiveMonsters[i]];
		if (m.uniqueType == UniqueMonsterType::ReliquaryVane
		    || m.uniqueType == UniqueMonsterType::ReliquaryOren
		    || m.uniqueType == UniqueMonsterType::ReliquaryPaleShroud) {
			foundL2.insert(m.uniqueType);
			EXPECT_FALSE(IsReliquaryTileExcludedFromPatrol(m.position.tile))
			    << "L2 roaming unique spawned inside cheb < 8 stair/portal exclusion zone";
			ASSERT_NE(m.uniqueMonsterTRN, nullptr);
			const uint8_t *expectedTrn = GetReliquaryTRNByName(UniqueMonstersData[static_cast<size_t>(m.uniqueType)].mTrnName);
			ASSERT_NE(expectedTrn, nullptr);
			EXPECT_EQ(std::memcmp(m.uniqueMonsterTRN.get(), expectedTrn, 256), 0);
		}
	}
	EXPECT_EQ(foundL2.size(), 3U);
}

TEST_F(ReliquaryBestiaryTest, ArchWardenKellasSanctumSpawnTrnAndZeroSkelKingQuestMutation)
{
	Quests[Q_SKELKING]._qactive = QUEST_ACTIVE;
	Quests[Q_SKELKING]._qlevel = 3;

	PrepareFullReliquaryFloor(kReliquaryLevel2, 0x00180002U);

	const ReliquarySanctumAnchor &anchor = GetReliquarySanctumAnchor();
	ASSERT_TRUE(anchor.valid);

	const Monster *kellas = nullptr;
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		const Monster &m = Monsters[ActiveMonsters[i]];
		if (m.uniqueType == UniqueMonsterType::ArchWardenKellas) {
			kellas = &m;
			break;
		}
	}
	ASSERT_NE(kellas, nullptr) << "Arch-Warden Kellas failed to spawn on Reliquary L2";
	EXPECT_EQ(kellas->type().type, MT_SKING);
	EXPECT_LE(BestiaryChebyshev(kellas->position.tile, anchor.bossSpawnTile), 6);
	EXPECT_GE(kellas->position.tile.x, anchor.boundsMin.x);
	EXPECT_LE(kellas->position.tile.x, anchor.boundsMax.x);
	EXPECT_GE(kellas->position.tile.y, anchor.boundsMin.y);
	EXPECT_LE(kellas->position.tile.y, anchor.boundsMax.y);

	ASSERT_NE(kellas->uniqueMonsterTRN, nullptr);
	const uint8_t *kellasTrn = GetReliquaryTRNByName("relq_kellas");
	ASSERT_NE(kellasTrn, nullptr);
	EXPECT_EQ(std::memcmp(kellas->uniqueMonsterTRN.get(), kellasTrn, 256), 0);

	// Killing Arch-Warden Kellas on Reliquary L2 must NEVER mutate Quests[Q_SKELKING]!
	CheckQuestKill(*kellas, false);
	EXPECT_EQ(Quests[Q_SKELKING]._qactive, QUEST_ACTIVE);

	// Vanilla L3 Skeleton King must still complete Q_SKELKING cleanly.
	currlevel = 3;
	CheckQuestKill(*kellas, false);
	EXPECT_EQ(Quests[Q_SKELKING]._qactive, QUEST_DONE);
}

TEST_F(ReliquaryBestiaryTest, ZeroXpOverflowAcrossAllFourDifficulties)
{
	constexpr std::array<_difficulty, 4> kDiffs = {
		DIFF_NORMAL, DIFF_NIGHTMARE, DIFF_HELL, DIFF_TORMENT,
	};

	for (uint8_t lvl : { kReliquaryLevel1, kReliquaryLevel2 }) {
		currlevel = lvl;
		leveltype = DTYPE_CATHEDRAL;
		InitLevelMonsters();
		GetLevelMTypes();
		for (size_t idx = 0; idx < LevelMonsterTypeCount; ++idx) {
			Monster m {};
			m.levelType = idx;
			m.uniqueType = UniqueMonsterType::None;
			unsigned int prevExp = 0;
			for (_difficulty diff : kDiffs) {
				const unsigned int e = m.exp(diff);
				EXPECT_GE(e, prevExp);
				EXPECT_LE(e, 65535U) << "Regular monster XP overflowed uint16_t";
				prevExp = e;
			}
		}

		for (size_t u = 115; u <= 121; ++u) {
			const _monster_id mtype = UniqueMonstersData[u].mtype;
			size_t idx = LevelMonsterTypeCount;
			for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
				if (LevelMonsterTypes[i].type == mtype) {
					idx = i;
					break;
				}
			}
			if (idx >= LevelMonsterTypeCount)
				continue;
			Monster m {};
			m.levelType = idx;
			m.uniqueType = static_cast<UniqueMonsterType>(u);
			unsigned int prevExp = 0;
			for (_difficulty diff : kDiffs) {
				const unsigned int e = m.exp(diff);
				EXPECT_GT(e, prevExp);
				EXPECT_LE(e, 65535U) << "Unique monster XP overflowed uint16_t for " << UniqueMonstersData[u].mName;
				prevExp = e;
			}
		}
	}
}

TEST_F(ReliquaryBestiaryTest, PatrolSquadPrioritizesWardensTemplarsAndExcludesArchivist)
{
	for (uint8_t lvl : { kReliquaryLevel1, kReliquaryLevel2 }) {
		PrepareFullReliquaryFloor(lvl, (lvl == kReliquaryLevel1) ? 0x00170007U : 0x00180007U);
		InitReliquaryPatrols(GetReliquaryWfcPatrolRoutes(), glSeedTbl[lvl]);

		size_t patrollingTotal = 0;
		size_t patrollingPreferred = 0;
		const _monster_id preferredType = (lvl == kReliquaryLevel1) ? MT_HOLOWONE : MT_UDEDBLRG;

		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const int mId = ActiveMonsters[i];
			if (!IsMonsterPatrolling(mId))
				continue;
			const Monster &m = Monsters[static_cast<size_t>(mId)];
			EXPECT_NE(m.type().type, MT_DARKMAGE) << "Apostate Archivist must NEVER enroll in walking patrols";
			patrollingTotal++;
			if (m.type().type == preferredType)
				patrollingPreferred++;
		}
		EXPECT_GE(patrollingTotal, 2U);
		EXPECT_GE(patrollingPreferred, 1U) << "Expected Wardens (L1) / Templars (L2) to be prioritized in patrol squads";

		for (int tick = 0; tick < 400; ++tick) {
			ProcessReliquaryPatrols();
		}
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const int mId = ActiveMonsters[i];
			if (!IsMonsterPatrolling(mId))
				continue;
			const Monster &m = Monsters[static_cast<size_t>(mId)];
			EXPECT_FALSE(IsReliquaryTileExcludedFromPatrol(m.position.tile));
		}
	}
}

TEST_F(ReliquaryBestiaryTest, SirAldricAndAllReliquaryUniquesAggroAndMoveOffSpawn)
{
	auto findUnobstructedPlayerTile = [](Point uniqueTile, int minDist, int maxDist) -> Point {
		// Prefer distance 4 first so Gargoyle uniques (Grimspire, intelligence=3 -> wake dist < 5)
		// wake immediately while still within the 4..7 test band.
		for (int dist = minDist; dist <= maxDist; ++dist) {
			for (int dy = -dist; dy <= dist; ++dy) {
				for (int dx = -dist; dx <= dist; ++dx) {
					if (std::max(std::abs(dx), std::abs(dy)) != dist)
						continue;
					const Point cand = uniqueTile + Displacement { dx, dy };
					if (!InDungeonBounds(cand))
						continue;
					if (dPiece[cand.x][cand.y] != kPieceFloor)
						continue;
					if (dObject[cand.x][cand.y] != 0 || dMonster[cand.x][cand.y] != 0)
						continue;
					if (!LineClearMissile(uniqueTile, cand))
						continue;
					return cand;
				}
			}
		}
		return { -1, -1 };
	};

	auto verifyLevelSeeds = [&](uint8_t lvl, uint32_t seedBase, const std::vector<UniqueMonsterType> &expectedUniques) {
		for (uint32_t s = 0; s < 20; ++s) {
			const uint32_t seed = seedBase + s;
			PrepareFullReliquaryFloor(lvl, seed);
			InitReliquaryPatrols(GetReliquaryWfcPatrolRoutes(), glSeedTbl[lvl]);

			// 1. Patrol engine must NEVER enroll any unique leader OR any unique pack minion.
			for (size_t i = 0; i < ActiveMonsterCount; ++i) {
				const int mId = ActiveMonsters[i];
				const Monster &m = Monsters[static_cast<size_t>(mId)];
				if (m.isUnique()) {
					EXPECT_FALSE(IsMonsterPatrolling(mId))
					    << "Unique leader enrolled in patrol on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
					if (m.uniqueType != UniqueMonsterType::ArchWardenKellas) {
						EXPECT_FALSE(IsReliquaryVaultInteriorTile(m.position.tile))
						    << "Roaming unique spawned inside sealed vault/alcove on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
						EXPECT_FALSE(IsReliquaryTileExcludedFromPatrol(m.position.tile))
						    << "Roaming unique spawned inside stair/portal exclusion on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
					}
				}
				if (m.leaderRelation != LeaderRelation::None) {
					EXPECT_FALSE(IsMonsterPatrolling(mId))
					    << "Unique pack minion hijacked into patrol on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
				}
			}

			// 2. Every unique on the floor must activate, engage, and never stay pinned on its spawn tile.
			for (UniqueMonsterType uType : expectedUniques) {
				Monster *unique = FindUniqueMonster(uType);
				ASSERT_NE(unique, nullptr)
				    << "Missing unique " << static_cast<int>(uType) << " on lvl=" << static_cast<int>(lvl) << " seed=" << seed;

				const Point spawnTile = unique->position.tile;
				Point playerTile = findUnobstructedPlayerTile(spawnTile, 4, 7);
				if (!InDungeonBounds(playerTile)) {
					playerTile = findUnobstructedPlayerTile(spawnTile, 2, 7);
				}
				ASSERT_TRUE(InDungeonBounds(playerTile))
				    << "Failed to find unobstructed tile near unique " << unique->name()
				    << " at (" << spawnTile.x << "," << spawnTile.y << ") on seed=" << seed;

				if (InDungeonBounds(MyPlayer->position.tile)) {
					dPlayer[MyPlayer->position.tile.x][MyPlayer->position.tile.y] = 0;
				}
				MyPlayer->position.tile = playerTile;
				MyPlayer->position.future = playerTile;
				MyPlayer->position.last = playerTile;
				MyPlayer->_pMaxHP = 2000 << 6;
				MyPlayer->_pHitPoints = MyPlayer->_pMaxHP;
				dPlayer[playerTile.x][playerTile.y] = static_cast<int8_t>(MyPlayerId + 1);

				// Refresh visibility and light around the player & unique so AI vision and SneakAi lighting match live play.
				for (int y = 0; y < MAXDUNY; ++y) {
					for (int x = 0; x < MAXDUNX; ++x) {
						dFlags[x][y] &= ~DungeonFlag::Visible;
					}
				}
				DoVision(playerTile, 10, MAP_EXP_NONE, false);
				for (int y = std::max(0, playerTile.y - 10); y <= std::min(MAXDUNY - 1, playerTile.y + 10); ++y) {
					for (int x = std::max(0, playerTile.x - 10); x <= std::min(MAXDUNX - 1, playerTile.x + 10); ++x) {
						dLight[x][y] = 0;
					}
				}

				const int initialDist = BestiaryChebyshev(spawnTile, playerTile);
				int minDist = initialDist;
				bool everActivated = false;
				bool movedOffSpawn = false;
				bool engaged = false;

				for (int tick = 0; tick < 80; ++tick) {
					MyPlayer->_pHitPoints = MyPlayer->_pMaxHP;
					ProcessMonsters();
					if (unique->activeForTicks > 0)
						everActivated = true;
					if (unique->position.tile != spawnTile)
						movedOffSpawn = true;
					const int dist = BestiaryChebyshev(unique->position.tile, playerTile);
					if (dist < minDist)
						minDist = dist;
					if (dist < initialDist
					    || unique->mode == MonsterMode::MeleeAttack
					    || unique->mode == MonsterMode::RangedAttack
					    || unique->mode == MonsterMode::FadeOut
					    || unique->mode == MonsterMode::FadeIn) {
						engaged = true;
					}
				}

				EXPECT_TRUE(everActivated)
				    << unique->name() << " failed to activate on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
				EXPECT_TRUE(engaged)
				    << unique->name() << " failed to engage on lvl=" << static_cast<int>(lvl) << " seed=" << seed;

				// Melee & boss uniques must strictly move off their initial spawn tile within 80 ticks.
				// Teleporting Counselor casters (Cantor Malen / Scribe-Lich Oren) may cast ranged spells from LOS;
				// verify they also relocate cleanly when allowed to cycle their AI.
				if (unique->ai != MonsterAIID::Counselor) {
					EXPECT_TRUE(movedOffSpawn)
					    << unique->name() << " remained pinned on spawn tile (" << spawnTile.x << "," << spawnTile.y
					    << ") on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
					EXPECT_LT(minDist, initialDist)
					    << unique->name() << " failed to close distance on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
				} else if (!movedOffSpawn) {
					for (int extra = 0; extra < 400 && !movedOffSpawn; ++extra) {
						MyPlayer->_pHitPoints = MyPlayer->_pMaxHP;
						ProcessMonsters();
						if (unique->position.tile != spawnTile)
							movedOffSpawn = true;
					}
					EXPECT_TRUE(movedOffSpawn)
					    << unique->name() << " (Counselor) remained pinned on spawn tile on lvl=" << static_cast<int>(lvl)
					    << " seed=" << seed;
				}
			}
		}
	};

	verifyLevelSeeds(kReliquaryLevel1, 0x00171000U, {
	                                                   UniqueMonsterType::ReliquaryAldric,
	                                                   UniqueMonsterType::ReliquaryMalen,
	                                                   UniqueMonsterType::ReliquaryGrimspire,
	                                               });
	verifyLevelSeeds(kReliquaryLevel2, 0x00181000U, {
	                                                   UniqueMonsterType::ReliquaryVane,
	                                                   UniqueMonsterType::ReliquaryOren,
	                                                   UniqueMonsterType::ReliquaryPaleShroud,
	                                                   UniqueMonsterType::ArchWardenKellas,
	                                               });
}

TEST_F(ReliquaryBestiaryTest, ArbalestWraithAndAll14TrnsVisuallyDistinctAndNotCrushedBlack)
{
	constexpr std::array<const char *, 14> kTrnNames = {
		"relq_warden",
		"relq_arbalest",
		"relq_stonekin",
		"relq_stalker",
		"relq_archivist",
		"relq_templar",
		"relq_wraith",
		"relq_aldric",
		"relq_malen",
		"relq_grimspire",
		"relq_vane",
		"relq_oren",
		"relq_shroud",
		"relq_kellas",
	};

	constexpr std::array<uint8_t, 10> kSpriteRampBases = {
		PAL8_BLUE,
		PAL8_RED,
		PAL8_YELLOW,
		PAL8_ORANGE,
		PAL16_BEIGE,
		PAL16_BLUE,
		PAL16_YELLOW,
		PAL16_ORANGE,
		PAL16_RED,
		PAL16_GRAY,
	};

	std::array<const uint8_t *, 14> tables {};
	for (size_t i = 0; i < kTrnNames.size(); ++i) {
		tables[i] = GetReliquaryTRNByName(kTrnNames[i]);
		ASSERT_NE(tables[i], nullptr) << "Missing procedural TRN: " << kTrnNames[i];
		EXPECT_EQ(tables[i][0], 0U) << kTrnNames[i] << " must preserve transparent index 0";
		EXPECT_EQ(tables[i][255], 0U) << kTrnNames[i] << " must map index 255 -> 0";
		for (size_t idx = 1; idx < 128; ++idx) {
			EXPECT_EQ(tables[i][idx], static_cast<uint8_t>(idx)) << kTrnNames[i] << " modified non-sprite index " << idx;
		}

		// Prevent pitch-black corpses under L1 dLight: bright ramp head (step 0..3) of every 128..254 ramp
		// must NEVER collapse into the darkest bottom 4 shades (offset 12..15) of a 16-color ramp or index 0.
		for (uint8_t base : kSpriteRampBases) {
			for (uint8_t step = 0; step < 4; ++step) {
				const uint8_t mapped = tables[i][static_cast<size_t>(base) + step];
				EXPECT_NE(mapped, 0U) << kTrnNames[i] << " crushed bright step " << static_cast<int>(step)
				                      << " of ramp " << static_cast<int>(base) << " to index 0";
				if (mapped >= PAL16_BEIGE && mapped < 255) {
					const uint8_t offsetIn16 = static_cast<uint8_t>((mapped - PAL16_BEIGE) % 16);
					EXPECT_LT(offsetIn16, 12U)
					    << kTrnNames[i] << " collapsed bright step " << static_cast<int>(step)
					    << " of ramp " << static_cast<int>(base) << " into bottom-4 dark shade (offset "
					    << static_cast<int>(offsetIn16) << ", idx " << static_cast<int>(mapped) << ")";
				}
			}
		}
	}

	// All 14 TRNs must be pairwise distinct.
	for (size_t i = 0; i < tables.size(); ++i) {
		for (size_t j = i + 1; j < tables.size(); ++j) {
			EXPECT_NE(std::memcmp(tables[i], tables[j], 256), 0)
			    << "Duplicate procedural TRN between " << kTrnNames[i] << " and " << kTrnNames[j];
		}
	}

	// relq_arbalest must remap vanilla Skeleton Archer bone (PAL16_BEIGE) & brown bow (PAL16_ORANGE) OUT of their vanilla families.
	const uint8_t *arbalest = GetReliquaryTRNByName("relq_arbalest");
	ASSERT_NE(arbalest, nullptr);
	for (uint8_t step = 0; step < 16; ++step) {
		const uint8_t boneMapped = arbalest[PAL16_BEIGE + step];
		EXPECT_TRUE(boneMapped < PAL16_BEIGE || boneMapped >= PAL16_BEIGE + 16)
		    << "relq_arbalest left PAL16_BEIGE+" << static_cast<int>(step) << " in vanilla beige family";
		const uint8_t bowMapped = arbalest[PAL16_ORANGE + step];
		EXPECT_TRUE(bowMapped < PAL16_ORANGE || bowMapped >= PAL16_ORANGE + 16)
		    << "relq_arbalest left PAL16_ORANGE+" << static_cast<int>(step) << " in vanilla orange/brown family";
	}

	// relq_wraith must remap vanilla Lightning Demon blue (PAL8_BLUE & PAL16_BLUE) completely OUT of blue.
	const uint8_t *wraith = GetReliquaryTRNByName("relq_wraith");
	ASSERT_NE(wraith, nullptr);
	auto isBlueIndex = [](uint8_t idx) {
		return (idx >= PAL8_BLUE && idx < PAL8_BLUE + 8) || (idx >= PAL16_BLUE && idx < PAL16_BLUE + 16);
	};
	for (uint8_t step = 0; step < 8; ++step) {
		EXPECT_FALSE(isBlueIndex(wraith[PAL8_BLUE + step]))
		    << "relq_wraith left PAL8_BLUE+" << static_cast<int>(step) << " in vanilla blue family";
	}
	for (uint8_t step = 0; step < 16; ++step) {
		EXPECT_FALSE(isBlueIndex(wraith[PAL16_BLUE + step]))
		    << "relq_wraith left PAL16_BLUE+" << static_cast<int>(step) << " in vanilla blue family";
	}
}

} // namespace
} // namespace devilution
