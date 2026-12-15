#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <set>
#include <vector>

#include "diablo.h"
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

} // namespace
} // namespace devilution
