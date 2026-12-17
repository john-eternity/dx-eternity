#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <queue>
#include <set>
#include <vector>

#include "dead.h"
#include "diablo.h"
#include "engine/palette.h"
#include "engine/random.hpp"
#include "engine/trn.hpp"
#include "init.h"
#include "levels/drlg_l1.h"
#include "levels/gendung.h"
#include "levels/reliquary_patrol.h"
#include "levels/reliquary_wfc.h"
#include "levels/themes.h"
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
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kPieceSolidWall] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		// Iron grate: Solid, NOT BlockMissile, NOT BlockLight (matches live l1.sol).
		SOLData[kPieceGrate] = TileProperties::Solid;
		SOLData[kPieceL1LDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kPieceL1RDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kPieceStairsDownTrig] = TileProperties::None;
		SOLData[kPieceStairsUpTrig] = TileProperties::None;

		for (Object &obj : Objects) {
			obj = {};
		}
		ActiveObjectCount = 0;
		for (int i = 0; i < MAXOBJECTS; ++i) {
			AvailableObjects[i] = i;
		}
		std::memset(ActiveObjects, 0, sizeof(ActiveObjects));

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
				const uint8_t baseType = GetCathedralBaseTileType(t);
				if (IsCathedralWalkableMegaTile(t)) {
					for (int dy = 0; dy < 2; ++dy)
						for (int dx = 0; dx < 2; ++dx)
							dPiece[base.x + dx][base.y + dy] = kPieceFloor;
				} else if (IsCathedralGrateMegaTile(t)) {
					for (int dy = 0; dy < 2; ++dy)
						for (int dx = 0; dx < 2; ++dx)
							dPiece[base.x + dx][base.y + dy] = kPieceGrate;
				} else if (t == 25) {
					for (int dy = 0; dy < 2; ++dy)
						for (int dx = 0; dx < 2; ++dx)
							dPiece[base.x + dx][base.y + dy] = kPieceL1LDoor;
				} else if (t == 26) {
					for (int dy = 0; dy < 2; ++dy)
						for (int dx = 0; dx < 2; ++dx)
							dPiece[base.x + dx][base.y + dy] = kPieceL1RDoor;
				} else if (baseType == 1) {
					dPiece[base.x + 0][base.y + 0] = kPieceSolidWall;
					dPiece[base.x + 1][base.y + 0] = kPieceFloor;
					dPiece[base.x + 0][base.y + 1] = kPieceSolidWall;
					dPiece[base.x + 1][base.y + 1] = kPieceFloor;
				} else if (baseType == 2) {
					dPiece[base.x + 0][base.y + 0] = kPieceSolidWall;
					dPiece[base.x + 1][base.y + 0] = kPieceSolidWall;
					dPiece[base.x + 0][base.y + 1] = kPieceFloor;
					dPiece[base.x + 1][base.y + 1] = kPieceFloor;
				} else {
					for (int dy = 0; dy < 2; ++dy)
						for (int dx = 0; dx < 2; ++dx)
							dPiece[base.x + dx][base.y + dy] = kPieceSolidWall;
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
		{ MT_LTCHDMN, "Gilded Skullwing", "demskel\\demskl", "relq_skullwing" },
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

	// MT_LTCHDMN (Gilded Skullwing) copies MT_SKLWING's sprite/sound/frames/AI cleanly while leaving Crypt's MT_SKLWING 100% untouched.
	const MonsterData &gilded = MonstersData[MT_LTCHDMN];
	const MonsterData &cryptSkullwing = MonstersData[MT_SKLWING];
	ASSERT_NE(gilded.soundSuffix, nullptr);
	ASSERT_NE(cryptSkullwing.soundSuffix, nullptr);
	EXPECT_STREQ(gilded.assetsSuffix, cryptSkullwing.assetsSuffix);
	EXPECT_STREQ(gilded.soundSuffix, cryptSkullwing.soundSuffix);
	EXPECT_EQ(gilded.width, cryptSkullwing.width);
	EXPECT_EQ(gilded.hasSpecial, cryptSkullwing.hasSpecial);
	EXPECT_EQ(gilded.hasSpecialSound, cryptSkullwing.hasSpecialSound);
	EXPECT_EQ(gilded.ai, MonsterAIID::SkeletonMelee);
	EXPECT_STREQ(cryptSkullwing.name, "Skullwing");
	EXPECT_STREQ(cryptSkullwing.assetsSuffix, "demskel\\demskl");
	EXPECT_STREQ(cryptSkullwing.soundSuffix, "newsfx\\swing");
	EXPECT_EQ(cryptSkullwing.trnFile, nullptr);
	EXPECT_EQ(cryptSkullwing.availability, MonsterAvailability::Retail);
	EXPECT_EQ(cryptSkullwing.minDunLvl, 21);
	EXPECT_EQ(cryptSkullwing.maxDunLvl, 22);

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

	const std::set<_monster_id> allowedL1 = { MT_HOLOWONE, MT_PAINMSTR, MT_REALWEAV, MT_REDDTH, MT_DARKMAGE };
	const std::set<_monster_id> allowedL2 = { MT_UDEDBLRG, MT_REDDTH, MT_DARKMAGE, MT_LTCHDMN };

	// L1 (currlevel == 17): exact 3 regular PLACE_SCATTER types per run (always MT_DARKMAGE + 2 distinct from remaining 4).
	std::set<_monster_id> seenL1All;
	for (uint32_t s = 0; s < 32; ++s) {
		currlevel = kReliquaryLevel1;
		leveltype = DTYPE_CATHEDRAL;
		glSeedTbl[kReliquaryLevel1] = 0x52454C17U + s * 2654435761U;
		SetRndSeed(glSeedTbl[kReliquaryLevel1]);
		InitLevelMonsters();
		GetLevelMTypes();
		std::set<_monster_id> l1Scatter;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			const _monster_id t = LevelMonsterTypes[i].type;
			EXPECT_EQ(bannedTypes.count(t), 0U);
			if ((LevelMonsterTypes[i].placeFlags & PLACE_SCATTER) != 0) {
				l1Scatter.insert(t);
				EXPECT_EQ(allowedL1.count(t), 1U) << "Unexpected L1 scatter type " << static_cast<int>(t);
			}
		}
		EXPECT_EQ(l1Scatter.size(), 3U);
		EXPECT_EQ(l1Scatter.count(MT_DARKMAGE), 1U) << "L1 must always include MT_DARKMAGE";
		seenL1All.insert(l1Scatter.begin(), l1Scatter.end());
	}
	EXPECT_EQ(seenL1All, allowedL1) << "All 5 L1 regular types must appear across 32 seeds";

	// L2 (currlevel == 18): exact 3 regular PLACE_SCATTER types per run (always MT_DARKMAGE + 2 distinct from remaining 3)
	// + MT_SKING (PLACE_UNIQUE) + MT_BALROG (PLACE_UNIQUE) + MT_UDEDBLRG always loaded (PLACE_SCATTER or PLACE_UNIQUE).
	std::set<_monster_id> seenL2All;
	bool sawTemplarScatter = false;
	bool sawTemplarUniqueOnly = false;
	for (uint32_t s = 0; s < 32; ++s) {
		currlevel = kReliquaryLevel2;
		leveltype = DTYPE_CATHEDRAL;
		glSeedTbl[kReliquaryLevel2] = 0x52454C18U + s * 2654435761U;
		SetRndSeed(glSeedTbl[kReliquaryLevel2]);
		InitLevelMonsters();
		GetLevelMTypes();
		std::set<_monster_id> l2Scatter;
		bool hasSkingUnique = false;
		bool hasBalrogUnique = false;
		bool hasTemplarLoaded = false;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			const _monster_id t = LevelMonsterTypes[i].type;
			EXPECT_EQ(bannedTypes.count(t), 0U);
			if ((LevelMonsterTypes[i].placeFlags & PLACE_SCATTER) != 0) {
				l2Scatter.insert(t);
				EXPECT_EQ(allowedL2.count(t), 1U) << "Unexpected L2 scatter type " << static_cast<int>(t);
			}
			if (t == MT_UDEDBLRG)
				hasTemplarLoaded = true;
			if (t == MT_SKING && (LevelMonsterTypes[i].placeFlags & PLACE_UNIQUE) != 0)
				hasSkingUnique = true;
			if (t == MT_BALROG && (LevelMonsterTypes[i].placeFlags & PLACE_UNIQUE) != 0)
				hasBalrogUnique = true;
		}
		EXPECT_EQ(l2Scatter.size(), 3U);
		EXPECT_EQ(l2Scatter.count(MT_DARKMAGE), 1U) << "L2 must always include MT_DARKMAGE";
		EXPECT_TRUE(hasTemplarLoaded) << "MT_UDEDBLRG must always be loaded on L2 (scatter or unique preload)";
		EXPECT_TRUE(hasSkingUnique);
		EXPECT_TRUE(hasBalrogUnique);
		EXPECT_EQ(l2Scatter.count(MT_BALROG), 0U);
		if (l2Scatter.count(MT_UDEDBLRG) == 1U)
			sawTemplarScatter = true;
		else
			sawTemplarUniqueOnly = true;
		seenL2All.insert(l2Scatter.begin(), l2Scatter.end());
	}
	EXPECT_EQ(seenL2All, allowedL2) << "All 4 L2 regular types must appear across 32 seeds";
	EXPECT_TRUE(sawTemplarScatter) << "Expected MT_UDEDBLRG in L2 scatter on at least one seed";
	EXPECT_TRUE(sawTemplarUniqueOnly) << "Expected MT_UDEDBLRG preloaded as PLACE_UNIQUE on at least one seed";
}

TEST_F(ReliquaryBestiaryTest, All14ProceduralTrnsValidAndPairwiseDistinct)
{
	constexpr std::array<const char *, 15> kTrnNames = {
		"relq_warden",
		"relq_arbalest",
		"relq_stonekin",
		"relq_stalker",
		"relq_archivist",
		"relq_templar",
		"relq_skullwing",
		"relq_aldric",
		"relq_malen",
		"relq_grimspire",
		"relq_vane",
		"relq_oren",
		"relq_shroud",
		"relq_kellas",
		"relq_astral_fiend",
	};
	EXPECT_EQ(GetReliquaryTRNByName("relq_wraith"), nullptr);

	std::array<const uint8_t *, 15> tables {};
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

	// L1 roaming uniques [115..117] across 16 seeds (2-3 scatter types per run).
	std::set<UniqueMonsterType> foundL1;
	for (uint32_t s = 0; s < 16; ++s) {
		PrepareFullReliquaryFloor(kReliquaryLevel1, 0x00170001U + s * 2654435761U);
		int perSeedCount = 0;
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const Monster &m = Monsters[ActiveMonsters[i]];
			if (m.uniqueType == UniqueMonsterType::ReliquaryAldric
			    || m.uniqueType == UniqueMonsterType::ReliquaryMalen
			    || m.uniqueType == UniqueMonsterType::ReliquaryGrimspire) {
				foundL1.insert(m.uniqueType);
				perSeedCount++;
				EXPECT_FALSE(IsReliquaryTileExcludedFromPatrol(m.position.tile))
				    << "L1 roaming unique spawned inside cheb < 8 stair/portal exclusion zone";
				ASSERT_NE(m.uniqueMonsterTRN, nullptr);
				const uint8_t *expectedTrn = GetReliquaryTRNByName(UniqueMonstersData[static_cast<size_t>(m.uniqueType)].mTrnName);
				ASSERT_NE(expectedTrn, nullptr);
				EXPECT_EQ(std::memcmp(m.uniqueMonsterTRN.get(), expectedTrn, 256), 0);
			}
		}
		EXPECT_GE(perSeedCount, 1);
	}
	EXPECT_EQ(foundL1.size(), 3U);

	// L2 roaming uniques [118..120] across 16 seeds (2-3 scatter types per run).
	std::set<UniqueMonsterType> foundL2;
	for (uint32_t s = 0; s < 16; ++s) {
		PrepareFullReliquaryFloor(kReliquaryLevel2, 0x00180001U + s * 2654435761U);
		int perSeedCount = 0;
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const Monster &m = Monsters[ActiveMonsters[i]];
			if (m.uniqueType == UniqueMonsterType::ReliquaryVane
			    || m.uniqueType == UniqueMonsterType::ReliquaryOren
			    || m.uniqueType == UniqueMonsterType::ReliquaryPaleShroud) {
				foundL2.insert(m.uniqueType);
				perSeedCount++;
				EXPECT_FALSE(IsReliquaryTileExcludedFromPatrol(m.position.tile))
				    << "L2 roaming unique spawned inside cheb < 8 stair/portal exclusion zone";
				ASSERT_NE(m.uniqueMonsterTRN, nullptr);
				const uint8_t *expectedTrn = GetReliquaryTRNByName(UniqueMonstersData[static_cast<size_t>(m.uniqueType)].mTrnName);
				ASSERT_NE(expectedTrn, nullptr);
				EXPECT_EQ(std::memcmp(m.uniqueMonsterTRN.get(), expectedTrn, 256), 0);
			}
		}
		EXPECT_GE(perSeedCount, 1);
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
		bool preferredInScatter = false;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == preferredType && (LevelMonsterTypes[i].placeFlags & PLACE_SCATTER) != 0) {
				preferredInScatter = true;
				break;
			}
		}
		EXPECT_GE(patrollingTotal, 2U);
		if (preferredInScatter) {
			EXPECT_GE(patrollingPreferred, 1U) << "Expected Wardens (L1) / Templars (L2) to be prioritized in patrol squads";
		}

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
	auto findWalkablyReachablePlayerTile = [](Point uniqueTile, int minBfsSteps, int maxBfsSteps, int minChebDist, int maxChebDist) -> Point {
		// 4-neighbor walkable BFS staying strictly on open floor tiles (never crossing solid walls,
		// iron grates, or closed doors) so the test player is guaranteed to be on the same side of
		// grates/walls as the unique.
		constexpr int kDx[4] = { 0, 1, 0, -1 };
		constexpr int kDy[4] = { -1, 0, 1, 0 };
		std::array<std::array<int, MAXDUNY>, MAXDUNX> distMap {};
		for (auto &col : distMap)
			col.fill(-1);

		std::queue<Point> q;
		distMap[uniqueTile.x][uniqueTile.y] = 0;
		q.push(uniqueTile);

		Point fallback { -1, -1 };
		while (!q.empty()) {
			const Point cur = q.front();
			q.pop();
			const int d = distMap[cur.x][cur.y];
			if (d >= maxBfsSteps)
				continue;

			for (int dir = 0; dir < 4; ++dir) {
				const Point next { cur.x + kDx[dir], cur.y + kDy[dir] };
				if (!InDungeonBounds(next) || distMap[next.x][next.y] != -1)
					continue;
				if (dPiece[next.x][next.y] != kPieceFloor || TileHasAny(dPiece[next.x][next.y], TileProperties::Solid))
					continue;
				if (dObject[next.x][next.y] != 0)
					continue;

				const int nd = d + 1;
				distMap[next.x][next.y] = nd;
				q.push(next);

				const int cheb = BestiaryChebyshev(uniqueTile, next);
				if (nd >= minBfsSteps && nd <= maxBfsSteps
				    && dMonster[next.x][next.y] == 0
				    && cheb >= minChebDist && cheb <= maxChebDist) {
					const bool clearNoGrate = LineClear(
					    [](Point pt) { return InDungeonBounds(pt) && !TileHasAny(dPiece[pt.x][pt.y], TileProperties::Solid); },
					    uniqueTile,
					    next);
					if (clearNoGrate)
						return next;
					if (!InDungeonBounds(fallback))
						fallback = next;
				}
			}
		}
		return fallback;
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
					EXPECT_TRUE(IsReliquaryTileReachableFromEntrance(m.position.tile))
					    << "Unique " << m.name() << " at (" << m.position.tile.x << "," << m.position.tile.y
					    << ") is NOT walkably reachable from entrance on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
					if (m.uniqueType != UniqueMonsterType::ArchWardenKellas) {
						const int megaX = (m.position.tile.x - 16) / 2;
						const int megaY = (m.position.tile.y - 16) / 2;
						EXPECT_GE(megaX, 2) << "Roaming unique spawned in west perimeter border on seed=" << seed;
						EXPECT_LE(megaX, 37) << "Roaming unique spawned in east perimeter border on seed=" << seed;
						EXPECT_GE(megaY, 2) << "Roaming unique spawned in north perimeter border on seed=" << seed;
						EXPECT_LE(megaY, 37) << "Roaming unique spawned in south perimeter border on seed=" << seed;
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

			// 2. Every unique whose base monster type rolled on this floor must be reachable from entrance, activate, engage, and never stay pinned on its spawn tile.
			for (UniqueMonsterType uType : expectedUniques) {
				const _monster_id baseType = UniqueMonstersData[static_cast<size_t>(uType)].mtype;
				bool baseLoaded = false;
				for (size_t mt = 0; mt < LevelMonsterTypeCount; ++mt) {
					if (LevelMonsterTypes[mt].type == baseType) {
						baseLoaded = true;
						break;
					}
				}
				Monster *unique = FindUniqueMonster(uType);
				if (!baseLoaded) {
					EXPECT_EQ(unique, nullptr);
					continue;
				}
				ASSERT_NE(unique, nullptr)
				    << "Missing unique " << static_cast<int>(uType) << " on lvl=" << static_cast<int>(lvl) << " seed=" << seed;

				const Point spawnTile = unique->position.tile;
				ASSERT_TRUE(IsReliquaryTileReachableFromEntrance(spawnTile))
				    << unique->name() << " at (" << spawnTile.x << "," << spawnTile.y
				    << ") is NOT walkably reachable from entrance on lvl=" << static_cast<int>(lvl) << " seed=" << seed;

				// Gargoyle uniques (Grimspire, intelligence=3) un-petrify when distanceToEnemy < intelligence + 2 (i.e. <= 4).
				const bool isGargoyle = (unique->ai == MonsterAIID::Gargoyle);
				const int maxCheb = isGargoyle ? static_cast<int>(unique->intelligence + 1) : 7;
				Point playerTile = isGargoyle
				    ? findWalkablyReachablePlayerTile(spawnTile, 3, 4, 3, maxCheb)
				    : findWalkablyReachablePlayerTile(spawnTile, 4, 7, 4, maxCheb);
				if (!InDungeonBounds(playerTile)) {
					playerTile = findWalkablyReachablePlayerTile(spawnTile, 2, 7, 2, maxCheb);
				}
				ASSERT_TRUE(InDungeonBounds(playerTile))
				    << "Failed to find walkably reachable player tile near unique " << unique->name()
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

				for (int tick = 0; tick < 200; ++tick) {
					MyPlayer->_pHitPoints = MyPlayer->_pMaxHP;
					ProcessMonsters();
					if (unique->activeForTicks > 0)
						everActivated = true;
					if (unique->position.tile != spawnTile)
						movedOffSpawn = true;
					const int dist = BestiaryChebyshev(unique->position.tile, playerTile);
					if (dist < minDist)
						minDist = dist;
					if (movedOffSpawn
					    || dist != initialDist
					    || unique->mode == MonsterMode::MeleeAttack
					    || unique->mode == MonsterMode::RangedAttack
					    || unique->mode == MonsterMode::SpecialMeleeAttack
					    || unique->mode == MonsterMode::SpecialRangedAttack
					    || unique->mode == MonsterMode::FadeOut
					    || unique->mode == MonsterMode::FadeIn) {
						engaged = true;
					}
				}

				EXPECT_TRUE(everActivated)
				    << unique->name() << " failed to activate on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
				EXPECT_TRUE(engaged)
				    << unique->name() << " failed to engage on lvl=" << static_cast<int>(lvl) << " seed=" << seed;

				// Melee & Sneak uniques must strictly move off their initial spawn tile.
				// Gargoyle (AiAvoidance) and Counselor (teleporting caster) may kite or cast from LOS.
				if (unique->ai != MonsterAIID::Counselor && unique->ai != MonsterAIID::Gargoyle) {
					EXPECT_TRUE(movedOffSpawn)
					    << unique->name() << " remained pinned on spawn tile (" << spawnTile.x << "," << spawnTile.y
					    << ") on lvl=" << static_cast<int>(lvl) << " seed=" << seed;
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
	constexpr std::array<const char *, 15> kTrnNames = {
		"relq_warden",
		"relq_arbalest",
		"relq_stonekin",
		"relq_stalker",
		"relq_archivist",
		"relq_templar",
		"relq_skullwing",
		"relq_aldric",
		"relq_malen",
		"relq_grimspire",
		"relq_vane",
		"relq_oren",
		"relq_shroud",
		"relq_kellas",
		"relq_astral_fiend",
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

	std::array<const uint8_t *, 15> tables {};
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

	auto isBlueIndex = [](uint8_t idx) {
		return (idx >= PAL8_BLUE && idx < PAL8_BLUE + 8) || (idx >= PAL16_BLUE && idx < PAL16_BLUE + 16);
	};
	auto isRedIndex = [](uint8_t idx) {
		return (idx >= PAL8_RED && idx < PAL8_RED + 8) || (idx >= PAL16_RED && idx < PAL16_RED + 16);
	};
	auto isBeigeIndex = [](uint8_t idx) {
		return idx >= PAL16_BEIGE && idx < PAL16_BEIGE + 16;
	};
	auto isGrayIndex = [](uint8_t idx) {
		return idx >= PAL16_GRAY && idx < 255;
	};
	auto isGoldIndex = [](uint8_t idx) {
		return (idx >= PAL16_YELLOW && idx < PAL16_YELLOW + 16)
		    || (idx >= PAL16_ORANGE && idx < PAL16_ORANGE + 16);
	};

	// relq_arbalest: Obsidian charcoal-black bone (PAL16_GRAY) + vivid arterial crimson bow/quiver (PAL16_RED), ZERO blue, ZERO beige.
	const uint8_t *arbalest = GetReliquaryTRNByName("relq_arbalest");
	ASSERT_NE(arbalest, nullptr);
	for (size_t idx = 128; idx < 255; ++idx) {
		const uint8_t mapped = arbalest[idx];
		EXPECT_FALSE(isBlueIndex(mapped)) << "relq_arbalest mapped index " << idx << " into blue (" << static_cast<int>(mapped) << ")";
		EXPECT_FALSE(isBeigeIndex(mapped)) << "relq_arbalest mapped index " << idx << " into beige (" << static_cast<int>(mapped) << ")";
		EXPECT_TRUE(isGrayIndex(mapped) || isRedIndex(mapped))
		    << "relq_arbalest mapped index " << idx << " outside obsidian gray + crimson red (" << static_cast<int>(mapped) << ")";
	}
	for (uint8_t step = 0; step < 15; ++step) {
		EXPECT_TRUE(isGrayIndex(arbalest[PAL16_BEIGE + step])) << "relq_arbalest bone must map into PAL16_GRAY";
		EXPECT_TRUE(isRedIndex(arbalest[PAL16_ORANGE + step])) << "relq_arbalest bow/quiver must map into PAL16_RED";
	}

	// relq_templar: Dirty white / weathered alabaster bone-plate (PAL16_BEIGE/PAL16_GRAY) + burnished Horadric gold (PAL16_YELLOW/PAL16_ORANGE), ZERO red.
	const uint8_t *templar = GetReliquaryTRNByName("relq_templar");
	ASSERT_NE(templar, nullptr);
	for (size_t idx = 128; idx < 255; ++idx) {
		const uint8_t mapped = templar[idx];
		EXPECT_FALSE(isRedIndex(mapped)) << "relq_templar mapped index " << idx << " into red (" << static_cast<int>(mapped) << ")";
		EXPECT_TRUE(isBeigeIndex(mapped) || isGrayIndex(mapped) || isGoldIndex(mapped))
		    << "relq_templar mapped index " << idx << " outside alabaster beige/gray + gold (" << static_cast<int>(mapped) << ")";
	}
	for (uint8_t step = 0; step < 15; ++step) {
		EXPECT_TRUE(isBeigeIndex(templar[PAL16_BEIGE + step])) << "relq_templar plate must use weathered alabaster PAL16_BEIGE";
		EXPECT_TRUE(isGoldIndex(templar[PAL16_YELLOW + step])) << "relq_templar trim must use Horadric gold";
	}

	auto isOrangeIndex = [](uint8_t idx) {
		return (idx >= PAL8_ORANGE && idx < PAL8_ORANGE + 8) || (idx >= PAL16_ORANGE && idx < PAL16_ORANGE + 16);
	};
	auto isYellowIndex = [](uint8_t idx) {
		return (idx >= PAL8_YELLOW && idx < PAL8_YELLOW + 8) || (idx >= PAL16_YELLOW && idx < PAL16_YELLOW + 16);
	};

	// relq_aldric: Polished silver-steel armor (PAL16_GRAY) + royal Horadric sapphire surcoat/shield (PAL16_BLUE) + burnished gold trim (PAL16_YELLOW), ZERO red, ZERO orange.
	const uint8_t *aldric = GetReliquaryTRNByName("relq_aldric");
	ASSERT_NE(aldric, nullptr);
	for (size_t idx = 128; idx < 255; ++idx) {
		const uint8_t mapped = aldric[idx];
		EXPECT_FALSE(isRedIndex(mapped)) << "relq_aldric mapped index " << idx << " into red (" << static_cast<int>(mapped) << ")";
		EXPECT_FALSE(isOrangeIndex(mapped)) << "relq_aldric mapped index " << idx << " into orange (" << static_cast<int>(mapped) << ")";
		EXPECT_TRUE(isGrayIndex(mapped) || isBlueIndex(mapped) || isYellowIndex(mapped))
		    << "relq_aldric mapped index " << idx << " outside silver-steel + royal sapphire + gold (" << static_cast<int>(mapped) << ")";
	}
	for (uint8_t step = 0; step < 15; ++step) {
		EXPECT_TRUE(isGrayIndex(aldric[PAL16_BEIGE + step])) << "relq_aldric plate must use polished silver-steel PAL16_GRAY";
		EXPECT_TRUE(isGrayIndex(aldric[PAL16_GRAY + step])) << "relq_aldric armor edges must use polished silver-steel PAL16_GRAY";
		EXPECT_TRUE(isBlueIndex(aldric[PAL16_BLUE + step])) << "relq_aldric surcoat/shield must use royal Horadric sapphire PAL16_BLUE";
		EXPECT_TRUE(isYellowIndex(aldric[PAL16_YELLOW + step])) << "relq_aldric crest/trim must use burnished gold PAL16_YELLOW";
	}

	// relq_skullwing: Obsidian charcoal-steel wings/body (PAL16_GRAY) + burnished Horadric gold skull/ribs/trim (PAL16_YELLOW/PAL16_ORANGE), ZERO blue, ZERO red.
	const uint8_t *skullwing = GetReliquaryTRNByName("relq_skullwing");
	ASSERT_NE(skullwing, nullptr);
	for (size_t idx = 128; idx < 255; ++idx) {
		const uint8_t mapped = skullwing[idx];
		EXPECT_FALSE(isBlueIndex(mapped)) << "relq_skullwing mapped index " << idx << " into blue (" << static_cast<int>(mapped) << ")";
		EXPECT_FALSE(isRedIndex(mapped)) << "relq_skullwing mapped index " << idx << " into red (" << static_cast<int>(mapped) << ")";
		EXPECT_TRUE(isGrayIndex(mapped) || isGoldIndex(mapped))
		    << "relq_skullwing mapped index " << idx << " outside obsidian gray + gold (" << static_cast<int>(mapped) << ")";
	}
	for (uint8_t step = 0; step < 15; ++step) {
		EXPECT_TRUE(isGoldIndex(skullwing[PAL16_BEIGE + step])) << "relq_skullwing skull/ribs must use Horadric gold";
		EXPECT_TRUE(isGrayIndex(skullwing[PAL16_RED + step])) << "relq_skullwing wings must use obsidian PAL16_GRAY";
	}
}

TEST_F(ReliquaryBestiaryTest, L2AstralBindingPitGuardianAndRoamingUniqueIsolation)
{
	std::set<int> coveredLayouts;
	for (uint32_t s = 0; s < 32; ++s) {
		const uint32_t seed = 0x3D200000U + s * 2654435761U;
		PrepareFullReliquaryFloor(kReliquaryLevel2, seed);

		const ReliquaryAstralPitAnchor &pit = GetReliquaryAstralPitAnchor();
		ASSERT_TRUE(pit.valid) << "L2 Astral Pit anchor invalid on seed=" << seed;

		int totalInQuarantinedZone = 0;
		int boundBalrogCount = 0;
		int regularMobsInQuarantinedZone = 0;
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const Monster &m = Monsters[ActiveMonsters[i]];
			if (m.hitPoints <= 0)
				continue;

			const Point pos = m.position.tile;
			const bool inPit = (pos.x >= pit.pitBoundsMin.x && pos.x <= pit.pitBoundsMax.x
			    && pos.y >= pit.pitBoundsMin.y && pos.y <= pit.pitBoundsMax.y);
			const bool inQuarantined = IsReliquaryAstralPitOrHavenTile(pos);

			if (inQuarantined) {
				totalInQuarantinedZone++;
				if (inPit && m.type().type == MT_BALROG) {
					boundBalrogCount++;
					EXPECT_EQ(m.flags & MFLAG_CAN_OPEN_DOOR, 0U)
					    << "Bound Astral Fiend must not have MFLAG_CAN_OPEN_DOOR on seed=" << seed;
					const int baseMinHp = std::max((MonstersData[MT_BALROG].hitPointsMinimum << 6) / 2, 64);
					EXPECT_GT(m.maxHitPoints, baseMinHp * 2)
					    << "Bound Astral Fiend must have > 2x base MT_BALROG HP on seed=" << seed;
					EXPECT_EQ(m.name(), "Bound Astral Fiend")
					    << "Bound Astral Fiend display name mismatch on seed=" << seed;
					EXPECT_EQ(dObject[pos.x][pos.y], 0)
					    << "Bound Astral Fiend spawned on top of an object on seed=" << seed;
				} else {
					regularMobsInQuarantinedZone++;
				}
			}

			// All 3 L2 roaming uniques + Arch-Warden Kellas must NEVER be trapped behind the unopened switch!
			if (m.isUnique()) {
				EXPECT_FALSE(inQuarantined)
				    << "Unique monster spawned trapped inside sealed Astral Pit/Tunnels/Haven on seed=" << seed;
				EXPECT_TRUE(IsReliquaryTileReachableFromEntrance(pos))
				    << "Unique monster unreachable from L2 Entrance before switch pull on seed=" << seed;
			}
		}

		EXPECT_EQ(boundBalrogCount, 1) << "Expected exactly 1 Bound Balrog (MT_BALROG) inside Pit on seed=" << seed;
		EXPECT_EQ(regularMobsInQuarantinedZone, 0) << "Regular mobs leaked into Entry Tunnel/Pit/Exit Tunnel/Haven on seed=" << seed;
		EXPECT_EQ(totalInQuarantinedZone, 1) << "Expected exactly 1 monster total in Tunnels+Pit+Haven combined on seed=" << seed;

		const int quad = ((ViewPosition.x >= 56) ? 1 : 0) | ((ViewPosition.y >= 56) ? 2 : 0);
		coveredLayouts.insert(quad);
	}
	EXPECT_EQ(coveredLayouts.size(), 4U) << "Pit Balrog & quarantine test must cover all 4 macro layouts";
}

TEST_F(ReliquaryBestiaryTest, L2AstralPitFullLoadGameLevelPipelineBalrogAndCorpses)
{
	// Exercises the REAL LoadGameLevel() pipeline (CreateLevel -> LoadLevelSOLData -> GetLevelMTypes
	// -> guarded InitThemes/HoldThemeRooms -> InitObjects -> InitMonsters -> InitCorpses -> StampReliquaryAstralPitCorpses)
	// across 32 seeds in both SP and MP so theme-room DungeonFlag::Populated bugs can never regress!
	std::unique_ptr<MegaTile[]> mockMegaTiles = std::make_unique<MegaTile[]>(207);
	for (int i = 0; i < 207; ++i) {
		const uint8_t tileId = static_cast<uint8_t>(i + 1);
		const uint8_t baseType = GetCathedralBaseTileType(tileId);
		if (IsCathedralWalkableMegaTile(tileId)) {
			mockMegaTiles[i] = { kPieceFloor, kPieceFloor, kPieceFloor, kPieceFloor };
		} else if (IsCathedralGrateMegaTile(tileId)) {
			mockMegaTiles[i] = { kPieceGrate, kPieceGrate, kPieceGrate, kPieceGrate };
		} else if (tileId == 25) {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceL1LDoor, kPieceSolidWall, kPieceFloor };
		} else if (tileId == 26) {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceSolidWall, kPieceL1RDoor, kPieceFloor };
		} else if (baseType == 1) {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceFloor, kPieceSolidWall, kPieceFloor };
		} else if (baseType == 2) {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceSolidWall, kPieceFloor, kPieceFloor };
		} else {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceSolidWall, kPieceSolidWall, kPieceSolidWall };
		}
	}
	std::unique_ptr<MegaTile[]> prevMegaTiles = std::move(pMegaTiles);
	pMegaTiles = std::move(mockMegaTiles);

	SOLData.fill(TileProperties::None);
	SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
	SOLData[kPieceSolidWall] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
	SOLData[kPieceGrate] = TileProperties::Solid;
	SOLData[kPieceL1LDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
	SOLData[kPieceL1RDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;

	for (bool mp : { false, true }) {
		gbIsMultiplayer = mp;
		std::set<int> coveredLayouts;
		for (uint32_t s = 0; s < 32; ++s) {
			const uint32_t seed = 0x3F180000U + s * 2654435761U;
			currlevel = kReliquaryLevel2;
			leveltype = DTYPE_CATHEDRAL;
			setlevel = false;
			glSeedTbl[kReliquaryLevel2] = seed;
			MyPlayer->_pLvlVisited[kReliquaryLevel2] = false;
			MyPlayer->plrlevel = kReliquaryLevel2;
			MyPlayer->pOriginalCathedral = false;

			// Run the REAL LoadGameLevel() call sequence (headless-safe, no DIABDAT.MPQ / net I/O).
			SetRndSeed(seed);
			InitLighting();
			InitLevelMonsters();
			CreateL5Dungeon(seed, ENTRY_MAIN);
			PopulateHeadlessTileMetadata();
			InitL1Triggers();
			SetRndSeed(seed);
			GetLevelMTypes();
			if (IsReliquaryLevel(currlevel)) {
				numthemes = 0;
			} else {
				InitThemes();
			}
			InitMultiView();
			SetRndSeed(seed);
			if (!IsReliquaryLevel(currlevel))
				HoldThemeRooms();
			InitGolems();
			InitObjects();
			InitMonsters();
			InitItems();
			if (!IsReliquaryLevel(currlevel))
				CreateThemeRooms();
			InitMissiles();
			InitCorpses();
			if (IsReliquaryLevel(currlevel))
				StampReliquaryAstralPitCorpses();

			ASSERT_TRUE(gReliquaryAstralPitAnchor.valid) << "Pit anchor missing on mp=" << mp << " seed=" << seed;
			EXPECT_EQ(numthemes, 0) << "Reliquary must not run vanilla InitThemes() on mp=" << mp << " seed=" << seed;

			const ReliquaryAstralPitAnchor &pit = gReliquaryAstralPitAnchor;

			// Verify MT_BALROG is loaded via PLACE_UNIQUE only and l2Scatter has 2-3 types.
			size_t balrogIdx = LevelMonsterTypeCount;
			int8_t knightCorpseId = 0;
			int8_t secondCorpseId = 0;
			int scatterCount = 0;
			for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
				const CMonster &mt = LevelMonsterTypes[i];
				if (mt.type == MT_BALROG) {
					balrogIdx = i;
					EXPECT_NE(mt.placeFlags & PLACE_UNIQUE, 0);
					EXPECT_EQ(mt.placeFlags & PLACE_SCATTER, 0);
				}
				if (mt.type == MT_UDEDBLRG && knightCorpseId == 0)
					knightCorpseId = mt.corpseId;
				if ((mt.placeFlags & PLACE_SCATTER) != 0) {
					scatterCount++;
					if (mt.type != MT_UDEDBLRG && secondCorpseId == 0)
						secondCorpseId = mt.corpseId;
				}
			}
			EXPECT_LT(balrogIdx, LevelMonsterTypeCount);
			EXPECT_EQ(scatterCount, 3);
			EXPECT_GT(knightCorpseId, 0);
			EXPECT_GT(secondCorpseId, 0);

			// ZERO OBJ_MCIRCLE1 / OBJ_MCIRCLE2 anywhere on L2, and >= 1 OBJ_DECAP inside Pit.
			int magicCircleCount = 0;
			int pitDecapCount = 0;
			for (int i = 0; i < ActiveObjectCount; ++i) {
				const Object &obj = Objects[ActiveObjects[i]];
				if (obj._otype == OBJ_MCIRCLE1 || obj._otype == OBJ_MCIRCLE2)
					magicCircleCount++;
				if (obj._otype == OBJ_DECAP
				    && obj.position.x >= pit.pitBoundsMin.x && obj.position.x <= pit.pitBoundsMax.x
				    && obj.position.y >= pit.pitBoundsMin.y && obj.position.y <= pit.pitBoundsMax.y) {
					pitDecapCount++;
				}
			}
			EXPECT_EQ(magicCircleCount, 0) << "Zero magic circles allowed on L2 (mp=" << mp << " seed=" << seed << ")";
			EXPECT_GE(pitDecapCount, 1) << "Expected fallen human OBJ_DECAP inside Pit (mp=" << mp << " seed=" << seed << ")";

			// Exactly ONE alive Bound Astral Fiend (MT_BALROG) inside Pit, ZERO regular mobs in Tunnels/Pit/Haven.
			int totalQuarantined = 0;
			int boundBalrogs = 0;
			for (size_t i = 0; i < ActiveMonsterCount; ++i) {
				const Monster &m = Monsters[ActiveMonsters[i]];
				if (m.hitPoints <= 0)
					continue;
				const Point pos = m.position.tile;
				const bool inPit = (pos.x >= pit.pitBoundsMin.x && pos.x <= pit.pitBoundsMax.x
				    && pos.y >= pit.pitBoundsMin.y && pos.y <= pit.pitBoundsMax.y);
				const bool inQuarantined = IsReliquaryAstralPitOrHavenTile(pos);
				if (inQuarantined) {
					totalQuarantined++;
					if (inPit && m.type().type == MT_BALROG) {
						boundBalrogs++;
						EXPECT_EQ(m.flags & MFLAG_CAN_OPEN_DOOR, 0U);
						EXPECT_EQ(m.name(), "Bound Astral Fiend");
						EXPECT_NE(dMonster[pos.x][pos.y], 0);
						const int baseMinHp = mp ? (MonstersData[MT_BALROG].hitPointsMinimum << 6)
						                         : std::max((MonstersData[MT_BALROG].hitPointsMinimum << 6) / 2, 64);
						EXPECT_GT(m.maxHitPoints, baseMinHp * 2);
					}
				}
				if (m.isUnique()) {
					EXPECT_FALSE(inQuarantined) << "Unique trapped in Pit/Haven on mp=" << mp << " seed=" << seed;
					EXPECT_TRUE(IsReliquaryTileReachableFromEntrance(pos)) << "Unique unreachable before switch on mp=" << mp << " seed=" << seed;
				}
			}
			EXPECT_EQ(boundBalrogs, 1) << "Bound Astral Fiend missing in real LoadGameLevel() on mp=" << mp << " seed=" << seed;
			EXPECT_EQ(totalQuarantined, 1) << "Regular mob leaked into Pit/Tunnels/Haven on mp=" << mp << " seed=" << seed;

			// Both level-native monster corpses (MT_UDEDBLRG + 2nd rolled L2 scatter type) stamped cleanly in dCorpse inside Pit!
			bool foundKnightCorpse = false;
			bool foundSecondCorpse = false;
			for (int y = pit.pitBoundsMin.y; y <= pit.pitBoundsMax.y; ++y) {
				for (int x = pit.pitBoundsMin.x; x <= pit.pitBoundsMax.x; ++x) {
					const int8_t cid = dCorpse[x][y] & 0x1F;
					if (cid == knightCorpseId)
						foundKnightCorpse = true;
					if (cid == secondCorpseId)
						foundSecondCorpse = true;
				}
			}
			EXPECT_TRUE(foundKnightCorpse) << "Missing fallen Knight (MT_UDEDBLRG) corpse in Pit on mp=" << mp << " seed=" << seed;
			EXPECT_TRUE(foundSecondCorpse) << "Missing 2nd level-native monster corpse in Pit on mp=" << mp << " seed=" << seed;

			const int quad = ((gReliquarySanctumAnchor.bossSpawnTile.x >= 56) ? 1 : 0)
			    | ((gReliquarySanctumAnchor.bossSpawnTile.y >= 56) ? 2 : 0);
			coveredLayouts.insert(quad);
		}
		EXPECT_EQ(coveredLayouts.size(), 4U) << "Real LoadGameLevel() test must cover all 4 macro layouts (mp=" << mp << ")";
	}

	pMegaTiles = std::move(prevMegaTiles);
}

TEST_F(ReliquaryBestiaryTest, BoundAstralFiendMiniBossStatsTrnAndFlameWave)
{
	gbIsMultiplayer = false;
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	PrepareFullReliquaryFloor(kReliquaryLevel2, 0x00180005U);
	InitMissiles();
	InitLighting();

	Monster *fiend = nullptr;
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		Monster &m = Monsters[ActiveMonsters[i]];
		if (m.type().type == MT_BALROG && m.hitPoints > 0) {
			fiend = &m;
			break;
		}
	}
	ASSERT_NE(fiend, nullptr);
	ASSERT_NE(fiend->uniqueMonsterTRN, nullptr);
	const uint8_t *expectedTrn = GetReliquaryTRNByName("relq_astral_fiend");
	ASSERT_NE(expectedTrn, nullptr);
	EXPECT_EQ(std::memcmp(fiend->uniqueMonsterTRN.get(), expectedTrn, 256), 0);
	const int baseMinHp = std::max((MonstersData[MT_BALROG].hitPointsMinimum << 6) / 2, 64);
	EXPECT_GE(fiend->maxHitPoints, (baseMinHp * 9) / 2);
	EXPECT_EQ(fiend->resistance, IMMUNE_FIRE | RESIST_MAGIC);
	EXPECT_EQ(fiend->flags & MFLAG_CAN_OPEN_DOOR, 0U);

	// Place player on a clear LOS tile inside the Pit at distance 3..6 and tick combat AI.
	Point targetTile = fiend->position.tile + Displacement { 3, 0 };
	if (!InDungeonBounds(targetTile) || !LineClearMissile(fiend->position.tile, targetTile)) {
		targetTile = fiend->position.tile + Displacement { -3, 0 };
	}
	if (!InDungeonBounds(targetTile) || !LineClearMissile(fiend->position.tile, targetTile)) {
		targetTile = fiend->position.tile + Displacement { 0, 3 };
	}
	ASSERT_TRUE(InDungeonBounds(targetTile));
	ASSERT_TRUE(LineClearMissile(fiend->position.tile, targetTile));
	Players[0].position.tile = targetTile;
	Players[0].position.future = targetTile;
	Players[0]._pHitPoints = 1000 << 6;
	Players[0]._pMaxHP = 1000 << 6;
	Players[0]._pLvlChanging = false;
	Players[0].plrlevel = kReliquaryLevel2;
	dPlayer[targetTile.x][targetTile.y] = 1;

	fiend->mode = MonsterMode::Stand;
	fiend->activeForTicks = UINT8_MAX;
	fiend->enemy = 0;
	fiend->enemyPosition = targetTile;
	fiend->position.last = targetTile;
	fiend->acidWallCooldown = 0;

	bool sawFlameWave = false;
	for (int tick = 0; tick < 10 && !sawFlameWave; ++tick) {
		ProcessMonsters();
		for (const Missile &mis : Missiles) {
			if ((mis._mitype == MissileID::FlameWaveControl || mis._mitype == MissileID::FlameWave)
			    && mis._micaster == TARGET_PLAYERS) {
				sawFlameWave = true;
			}
		}
		ProcessMissiles();
	}
	EXPECT_TRUE(sawFlameWave) << "Bound Astral Fiend must cast FlameWave against player in range";
	EXPECT_GT(fiend->acidWallCooldown, 0U);
}

TEST_F(ReliquaryBestiaryTest, ArchWardenKellasFullBossStatsAndThreeSkills)
{
	EXPECT_EQ(UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::ArchWardenKellas)].mmaxhp, 3200U);
	EXPECT_EQ(UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::ArchWardenKellas)].mMinDamage, 48U);
	EXPECT_EQ(UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::ArchWardenKellas)].mMaxDamage, 76U);

	// Verify black+red recolor matches obsidian-gray + crimson-red palette (distinct from relq_arbalest).
	const uint8_t *kellasTrn = GetReliquaryTRNByName("relq_kellas");
	const uint8_t *arbalestTrn = GetReliquaryTRNByName("relq_arbalest");
	ASSERT_NE(kellasTrn, nullptr);
	ASSERT_NE(arbalestTrn, nullptr);
	EXPECT_NE(std::memcmp(kellasTrn, arbalestTrn, 256), 0);

	// Find an L2 seed where MT_UDEDBLRG is NOT in PLACE_SCATTER (preloaded as PLACE_UNIQUE only).
	uint32_t chosenSeed = 0;
	for (uint32_t s = 0; s < 64; ++s) {
		const uint32_t cand = 0x00181000U + s * 2654435761U;
		PrepareFullReliquaryFloor(kReliquaryLevel2, cand);
		bool templarScatter = false;
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			if (LevelMonsterTypes[i].type == MT_UDEDBLRG && (LevelMonsterTypes[i].placeFlags & PLACE_SCATTER) != 0)
				templarScatter = true;
		}
		if (!templarScatter) {
			chosenSeed = cand;
			break;
		}
	}
	ASSERT_NE(chosenSeed, 0U) << "Expected an L2 seed where MT_UDEDBLRG is PLACE_UNIQUE-only";

	Quests[Q_SKELKING]._qactive = QUEST_ACTIVE;
	Quests[Q_SKELKING]._qlevel = 3;
	InitMissiles();
	InitLighting();

	Monster *kellas = nullptr;
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		Monster &m = Monsters[ActiveMonsters[i]];
		if (m.uniqueType == UniqueMonsterType::ArchWardenKellas) {
			kellas = &m;
			break;
		}
	}
	ASSERT_NE(kellas, nullptr);

	// Pick a clear LOS tile in Sanctum at distance 4..6 from Kellas.
	Point targetTile { -1, -1 };
	for (Displacement d : { Displacement { 4, 0 }, { -4, 0 }, { 0, 4 }, { 0, -4 }, { 3, 3 }, { -3, -3 } }) {
		const Point cand = kellas->position.tile + d;
		if (InDungeonBounds(cand) && !IsTileSolid(cand) && LineClearMissile(kellas->position.tile, cand)) {
			targetTile = cand;
			break;
		}
	}
	ASSERT_TRUE(InDungeonBounds(targetTile));
	Players[0].position.tile = targetTile;
	Players[0].position.future = targetTile;
	Players[0]._pHitPoints = 5000 << 6;
	Players[0]._pMaxHP = 5000 << 6;
	Players[0]._pLvlChanging = false;
	Players[0].plrlevel = kReliquaryLevel2;
	dPlayer[targetTile.x][targetTile.y] = 1;

	auto countTemplars = []() {
		int n = 0;
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			if (Monsters[ActiveMonsters[i]].type().type == MT_UDEDBLRG && Monsters[ActiveMonsters[i]].hitPoints > 0)
				n++;
		}
		return n;
	};
	const int templarsInitial = countTemplars();

	auto prepKellasStand = [&]() {
		kellas->mode = MonsterMode::Stand;
		kellas->activeForTicks = UINT8_MAX;
		kellas->enemy = 0;
		kellas->enemyPosition = targetTile;
		kellas->position.last = targetTile;
		kellas->goal = MonsterGoal::Normal;
	};

	// 1. At 100% HP: casts BoneSpirit.
	kellas->boneSpiritCooldown = 0;
	kellas->acidNovaCooldown = 999;
	bool sawBoneSpirit = false;
	for (int t = 0; t < 5 && !sawBoneSpirit; ++t) {
		prepKellasStand();
		ProcessMonsters();
		for (const Missile &mis : Missiles) {
			if (mis._mitype == MissileID::BoneSpirit && mis._micaster == TARGET_PLAYERS)
				sawBoneSpirit = true;
		}
		ProcessMissiles();
	}
	EXPECT_TRUE(sawBoneSpirit) << "Kellas must cast BoneSpirit at range";
	EXPECT_EQ(countTemplars(), templarsInitial) << "No summon wave above 70% HP";

	// 2. At 65% HP: summons Templar Honor Guard wave 1 (2-3 MT_UDEDBLRG even when not in scatter!).
	kellas->hitPoints = (kellas->maxHitPoints * 65) / 100;
	prepKellasStand();
	ProcessMonsters();
	const int templarsAfterWave1 = countTemplars();
	EXPECT_GE(templarsAfterWave1 - templarsInitial, 2);
	EXPECT_LE(templarsAfterWave1 - templarsInitial, 3);

	// 3. At 45% HP: Phase-2 ChainLightning unlocks.
	kellas->hitPoints = (kellas->maxHitPoints * 45) / 100;
	kellas->acidNovaCooldown = 0;
	kellas->boneSpiritCooldown = 999;
	bool sawChainLightning = false;
	for (int t = 0; t < 5 && !sawChainLightning; ++t) {
		prepKellasStand();
		ProcessMonsters();
		for (const Missile &mis : Missiles) {
			if ((mis._mitype == MissileID::ChainLightning || mis._mitype == MissileID::LightningControl)
			    && mis._micaster == TARGET_PLAYERS)
				sawChainLightning = true;
		}
		ProcessMissiles();
	}
	EXPECT_TRUE(sawChainLightning) << "Kellas must cast ChainLightning in Phase 2 (<= 50% HP)";

	// 4. At 30% HP: summons Templar Honor Guard wave 2 (capped <= 6 total, never infinite).
	kellas->hitPoints = (kellas->maxHitPoints * 30) / 100;
	prepKellasStand();
	ProcessMonsters();
	const int templarsAfterWave2 = countTemplars();
	EXPECT_GE(templarsAfterWave2 - templarsAfterWave1, 2);
	EXPECT_LE(templarsAfterWave2 - templarsInitial, 6);

	for (int t = 0; t < 10; ++t) {
		prepKellasStand();
		ProcessMonsters();
	}
	EXPECT_EQ(countTemplars(), templarsAfterWave2) << "Kellas summon waves must be strictly capped (no infinite spawns)";
	EXPECT_EQ(Quests[Q_SKELKING]._qactive, QUEST_ACTIVE) << "Kellas combat must never mutate Q_SKELKING";
}

TEST_F(ReliquaryBestiaryTest, L2AstralPitPatrolExclusionAndContainment)
{
	std::unique_ptr<MegaTile[]> mockMegaTiles = std::make_unique<MegaTile[]>(207);
	for (int i = 0; i < 207; ++i) {
		const uint8_t tileId = static_cast<uint8_t>(i + 1);
		const uint8_t baseType = GetCathedralBaseTileType(tileId);
		if (IsCathedralWalkableMegaTile(tileId)) {
			mockMegaTiles[i] = { kPieceFloor, kPieceFloor, kPieceFloor, kPieceFloor };
		} else if (IsCathedralGrateMegaTile(tileId)) {
			mockMegaTiles[i] = { kPieceGrate, kPieceGrate, kPieceGrate, kPieceGrate };
		} else if (tileId == 25) {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceL1LDoor, kPieceSolidWall, kPieceFloor };
		} else if (tileId == 26) {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceSolidWall, kPieceL1RDoor, kPieceFloor };
		} else if (baseType == 1) {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceFloor, kPieceSolidWall, kPieceFloor };
		} else if (baseType == 2) {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceSolidWall, kPieceFloor, kPieceFloor };
		} else {
			mockMegaTiles[i] = { kPieceSolidWall, kPieceSolidWall, kPieceSolidWall, kPieceSolidWall };
		}
	}
	std::unique_ptr<MegaTile[]> prevMegaTiles = std::move(pMegaTiles);
	pMegaTiles = std::move(mockMegaTiles);

	SOLData.fill(TileProperties::None);
	SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
	SOLData[kPieceSolidWall] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
	SOLData[kPieceGrate] = TileProperties::Solid;
	SOLData[kPieceL1LDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
	SOLData[kPieceL1RDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;

	auto inPit = [](const ReliquaryAstralPitAnchor &pit, Point p) {
		return p.x >= pit.pitBoundsMin.x && p.x <= pit.pitBoundsMax.x
		    && p.y >= pit.pitBoundsMin.y && p.y <= pit.pitBoundsMax.y;
	};

	for (bool mp : { false, true }) {
		gbIsMultiplayer = mp;
		for (uint32_t s = 0; s < 32; ++s) {
			const uint32_t seed = 0x4A180000U + s * 2654435761U;
			currlevel = kReliquaryLevel2;
			leveltype = DTYPE_CATHEDRAL;
			setlevel = false;
			glSeedTbl[kReliquaryLevel2] = seed;
			MyPlayer->plractive = true;
			MyPlayer->plrlevel = kReliquaryLevel2;
			MyPlayer->_pHitPoints = 500 << 6;
			MyPlayer->_pMaxHP = 500 << 6;
			MyPlayer->_pHPBase = 500 << 6;
			MyPlayer->_pMaxHPBase = 500 << 6;
			MyPlayer->_pmode = PM_STAND;
			MyPlayer->pOriginalCathedral = false;

			ResetReliquaryPatrols();
			ResetReliquaryWfcState();
			SetRndSeed(seed);
			InitLighting();
			InitLevelMonsters();
			CreateL5Dungeon(seed, ENTRY_MAIN);
			PopulateHeadlessTileMetadata();
			InitL1Triggers();
			SetRndSeed(seed);
			GetLevelMTypes();
			numthemes = 0;
			InitMultiView();
			SetRndSeed(seed);
			InitGolems();
			InitObjects();
			InitMonsters();
			InitItems();
			InitMissiles();
			InitCorpses();
			StampReliquaryAstralPitCorpses();

			// Run BOTH WFC patrol init and floor-fallback patrol init (first visit + simulated revisit).
			for (int visit = 0; visit < 2; ++visit) {
				const PatrolRouteSpan wfcRoutes = GetReliquaryWfcPatrolRoutes();
				if (visit == 0 && !wfcRoutes.empty()) {
					InitReliquaryPatrols(wfcRoutes, seed);
				} else {
					InitReliquaryFloorPatrols(seed ^ static_cast<uint32_t>(visit));
				}

				const ReliquaryAstralPitAnchor &pit = gReliquaryAstralPitAnchor;
				ASSERT_TRUE(pit.valid);
				int balrogsInPit = 0;
				int balrogsOutsidePit = 0;
				for (size_t i = 0; i < ActiveMonsterCount; ++i) {
					const Monster &m = Monsters[ActiveMonsters[i]];
					if (m.hitPoints <= 0 || m.type().type != MT_BALROG)
						continue;
					if (inPit(pit, m.position.tile)) {
						balrogsInPit++;
						EXPECT_EQ(m.flags & MFLAG_CAN_OPEN_DOOR, 0U);
					} else {
						balrogsOutsidePit++;
					}
				}
				EXPECT_EQ(balrogsInPit, 1) << "mp=" << mp << " seed=" << seed << " visit=" << visit;
				EXPECT_EQ(balrogsOutsidePit, 0) << "mp=" << mp << " seed=" << seed << " visit=" << visit;
			}

			// Simulate 220 combat/AI ticks with player in the Observation Alcove (switch unpulled).
			const ReliquaryAstralPitAnchor &pit = gReliquaryAstralPitAnchor;
			MyPlayer->position.tile = pit.leverTile;
			MyPlayer->position.future = pit.leverTile;
			for (size_t i = 0; i < ActiveMonsterCount; ++i) {
				Monster &m = Monsters[ActiveMonsters[i]];
				if (m.type().type == MT_BALROG) {
					m.activeForTicks = UINT8_MAX;
					m.enemy = MyPlayerId;
					m.enemyPosition = pit.leverTile;
					m.flags &= ~MFLAG_NO_ENEMY;
				}
			}
			for (int tick = 0; tick < 220; ++tick) {
				MyPlayer->_pHitPoints = MyPlayer->_pMaxHP;
				MyPlayer->_pHPBase = MyPlayer->_pMaxHPBase;
				ProcessMonsters();
			}
			int balrogsInPitAfter = 0;
			int balrogsOutsideAfter = 0;
			for (size_t i = 0; i < ActiveMonsterCount; ++i) {
				const Monster &m = Monsters[ActiveMonsters[i]];
				if (m.hitPoints <= 0 || m.type().type != MT_BALROG)
					continue;
				if (inPit(pit, m.position.tile))
					balrogsInPitAfter++;
				else
					balrogsOutsideAfter++;
			}
			EXPECT_EQ(balrogsInPitAfter, 1) << "Escaped Pit after 220 ticks! mp=" << mp << " seed=" << seed;
			EXPECT_EQ(balrogsOutsideAfter, 0) << "Found outside Pit after 220 ticks! mp=" << mp << " seed=" << seed;
		}
	}

	pMegaTiles = std::move(prevMegaTiles);
}

} // namespace
} // namespace devilution
