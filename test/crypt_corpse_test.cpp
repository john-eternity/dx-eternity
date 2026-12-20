#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "cursor.h"
#include "dead.h"
#include "diablo.h"
#include "engine/clx_sprite.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/render/scrollrt.h"
#include "engine/surface.hpp"
#include "init.h"
#include "items.h"
#include "levels/gendung.h"
#include "lighting.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "net/realm_protocol.hpp"
#include "player.h"
#include "stores.h"
#include "utils/clx_encode.hpp"
#include "utils/endian.hpp"

namespace devilution {
namespace {

constexpr uint16_t kSatyrWidth = 160;
constexpr uint32_t kSatyrDeathFrames = 16;
constexpr size_t kNumDirections = 8;

/**
 * @brief Build a valid 8-direction CLX sprite sheet with synthetic opaque blocks
 *        at configurable bottom-row offsets per direction.
 *
 * Each frame draws an opaque block starting at (x = opaqueXStart, bottomRow = bottomRows[dir])
 * with color (0x30 + dir) so X-centering, Y-grounding, and pixel counts are verifiable.
 */
std::vector<uint8_t> BuildSyntheticDeathClxSheet(
    const std::array<int, kNumDirections> &bottomRowsPerDir,
    uint32_t numFrames = kSatyrDeathFrames,
    uint16_t frameWidth = kSatyrWidth,
    int opaqueXStart = 68,
    int opaqueW = 24,
    int opaqueH = 16)
{
	constexpr size_t FrameHeaderSize = 10;

	std::vector<uint8_t> out;
	out.resize(kNumDirections * 4, 0);

	for (size_t g = 0; g < kNumDirections; ++g) {
		const size_t groupOffset = out.size();
		WriteLE32(&out[g * 4], static_cast<uint32_t>(groupOffset));

		out.resize(groupOffset + 4 * (2 + static_cast<size_t>(numFrames)), 0);
		WriteLE32(&out[groupOffset], numFrames);

		const int bottomRows = bottomRowsPerDir[g];
		const uint16_t frameHeight = static_cast<uint16_t>(bottomRows + opaqueH + 4);
		const uint8_t color = static_cast<uint8_t>(0x30 + g);

		for (uint32_t f = 0; f < numFrames; ++f) {
			WriteLE32(&out[groupOffset + 4 * (f + 1)],
			    static_cast<uint32_t>(out.size() - groupOffset));

			const size_t headerPos = out.size();
			out.resize(headerPos + FrameHeaderSize, 0);
			WriteLE16(&out[headerPos], static_cast<uint16_t>(FrameHeaderSize));
			WriteLE16(&out[headerPos + 2], frameWidth);
			WriteLE16(&out[headerPos + 4], frameHeight);

			// Leading transparent rows below the sprite + left margin on first opaque row.
			const unsigned leadingTransparent = static_cast<unsigned>(bottomRows) * frameWidth
			    + static_cast<unsigned>(opaqueXStart);
			AppendClxTransparentRun(leadingTransparent, out);

			for (int row = 0; row < opaqueH; ++row) {
				AppendClxFillRun(color, opaqueW, out);
				const unsigned trailingRowGap = static_cast<unsigned>(frameWidth - opaqueXStart - opaqueW);
				if (row + 1 < opaqueH) {
					AppendClxTransparentRun(trailingRowGap + static_cast<unsigned>(opaqueXStart), out);
				} else {
					// Finish last opaque row + 4 top transparent rows.
					AppendClxTransparentRun(trailingRowGap + 4U * frameWidth, out);
				}
			}
		}

		WriteLE32(&out[groupOffset + 4 * (numFrames + 1)],
		    static_cast<uint32_t>(out.size() - groupOffset));
	}

	return out;
}

std::vector<uint8_t> BuildSyntheticSingleFrameClxList(
    uint16_t frameWidth,
    int bottomRows,
    int opaqueXStart,
    int opaqueW,
    int opaqueH,
    uint8_t color)
{
	constexpr size_t FrameHeaderSize = 10;
	const uint16_t frameHeight = static_cast<uint16_t>(bottomRows + opaqueH + 4);

	std::vector<uint8_t> out;
	out.resize(12, 0);
	WriteLE32(&out[0], 1U);
	WriteLE32(&out[4], 12U);

	const size_t headerPos = out.size();
	out.resize(headerPos + FrameHeaderSize, 0);
	WriteLE16(&out[headerPos], static_cast<uint16_t>(FrameHeaderSize));
	WriteLE16(&out[headerPos + 2], frameWidth);
	WriteLE16(&out[headerPos + 4], frameHeight);

	const unsigned leadingTransparent = static_cast<unsigned>(bottomRows) * frameWidth
	    + static_cast<unsigned>(opaqueXStart);
	AppendClxTransparentRun(leadingTransparent, out);

	for (int row = 0; row < opaqueH; ++row) {
		AppendClxFillRun(color, opaqueW, out);
		const unsigned trailingRowGap = static_cast<unsigned>(frameWidth - opaqueXStart - opaqueW);
		if (row + 1 < opaqueH) {
			AppendClxTransparentRun(trailingRowGap + static_cast<unsigned>(opaqueXStart), out);
		} else {
			AppendClxTransparentRun(trailingRowGap + 4U * frameWidth, out);
		}
	}

	WriteLE32(&out[8], static_cast<uint32_t>(out.size()));
	return out;
}

struct RenderedBounds {
	int minX = 100000;
	int maxX = -1;
	int minY = 100000;
	int maxY = -1;
	int opaqueCount = 0;
};

RenderedBounds RenderSpriteAndMeasureBounds(ClxSprite sprite, Point drawPos, int surfaceW = 320, int surfaceH = 260)
{
	OwnedSurface surface(surfaceW, surfaceH);
	std::memset(surface.begin(), 0, static_cast<size_t>(surfaceW) * static_cast<size_t>(surfaceH));
	ClxDraw(surface, drawPos, sprite);

	RenderedBounds bounds;
	for (int y = 0; y < surfaceH; ++y) {
		for (int x = 0; x < surfaceW; ++x) {
			if (surface[{ x, y }] != 0) {
				bounds.minX = std::min(bounds.minX, x);
				bounds.maxX = std::max(bounds.maxX, x);
				bounds.minY = std::min(bounds.minY, y);
				bounds.maxY = std::max(bounds.maxY, y);
				bounds.opaqueCount++;
			}
		}
	}
	return bounds;
}

class CryptCorpseTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		HeadlessMode = true;
		gbIsHellfire = true;
		gbIsSpawn = false;
		gbIsMultiplayer = false;
		currlevel = 21; // Crypt 1 (Satyr Lord native floor: 21-22)
		leveltype = DTYPE_CRYPT;
		setlevel = false;

		LevelMonsterTypeCount = 0;
		ActiveMonsterCount = 0;
		for (size_t i = 0; i < MaxMonsters; ++i) {
			ActiveMonsters[i] = static_cast<int>(i);
			Monsters[i] = {};
		}
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dCorpse, 0, sizeof(dCorpse));
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dItem, 0, sizeof(dItem));
		std::memset(dLight, 0, sizeof(dLight));
		std::memset(dSpecial, 0, sizeof(dSpecial));
		Missiles.clear();
		MissilePreFlag = false;
		pcursitem = -1;
		AutoMapShowItems = false;
		stextflag = TalkID::None;

		for (auto &corpse : Corpses) {
			corpse = {};
		}

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		MyPlayer->plractive = true;
		MyPlayer->plrlevel = currlevel;
		MyPlayer->position.tile = { 50, 50 };
	}

	void TearDown() override
	{
		Missiles.clear();
		MissilePreFlag = false;
		std::memset(dCorpse, 0, sizeof(dCorpse));
		std::memset(dItem, 0, sizeof(dItem));
		for (auto &corpse : Corpses) {
			corpse = {};
		}
		for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
			LevelMonsterTypes[i].animData = nullptr;
			for (auto &anim : LevelMonsterTypes[i].anims) {
				anim.sprites = std::nullopt;
			}
		}
		LevelMonsterTypeCount = 0;
		ActiveMonsterCount = 0;
	}
};

TEST_F(CryptCorpseTest, SatyrLordDeathClxGroundingAllEightDirections)
{
	// Reproduces Hellfire goatld.cl2 bug (diasurgical/devilution#64):
	// South (0), North (4), NorthEast (5), East (6), SouthEast (7) are grounded near the floor,
	// while SouthWest (1), West (2), NorthWest (3) hover high in the air (72-96px bottom padding).
	const std::array<int, kNumDirections> rawBottomRows = {
		4,  // Direction::South
		72, // Direction::SouthWest (hovering)
		84, // Direction::West (hovering)
		96, // Direction::NorthWest (hovering)
		6,  // Direction::North
		5,  // Direction::NorthEast
		7,  // Direction::East
		8,  // Direction::SouthEast
	};

	std::vector<uint8_t> clxSheetData = BuildSyntheticDeathClxSheet(rawBottomRows);
	const uint16_t rawNumLists = GetNumListsFromClxListOrSheetBuffer(clxSheetData.data(), clxSheetData.size());
	ASSERT_EQ(rawNumLists, kNumDirections);

	const Point tileAnchor { 160, 220 };
	const Point drawPos { tileAnchor.x - CalculateWidth2(kSatyrWidth), tileAnchor.y };

	// Before normalization: SW, W, NW corpses hover 66-90px high in the air.
	ClxSpriteSheet rawSheet { clxSheetData.data(), rawNumLists };
	std::array<RenderedBounds, kNumDirections> beforeBounds {};
	for (size_t d = 0; d < kNumDirections; ++d) {
		const ClxSprite corpseSprite = rawSheet[d][kSatyrDeathFrames - 1];
		EXPECT_EQ(MeasureClxFrameBottomTransparentRows(corpseSprite), rawBottomRows[d]);
		beforeBounds[d] = RenderSpriteAndMeasureBounds(corpseSprite, drawPos);
		EXPECT_EQ(beforeBounds[d].opaqueCount, 24 * 16);
		EXPECT_EQ(beforeBounds[d].maxY, tileAnchor.y - rawBottomRows[d]);
	}
	EXPECT_LT(beforeBounds[static_cast<size_t>(Direction::SouthWest)].maxY, tileAnchor.y - 60);
	EXPECT_LT(beforeBounds[static_cast<size_t>(Direction::West)].maxY, tileAnchor.y - 70);
	EXPECT_LT(beforeBounds[static_cast<size_t>(Direction::NorthWest)].maxY, tileAnchor.y - 80);

	// Apply runtime grounding fix.
	NormalizeElevatedDeathClxSheet(clxSheetData);

	const uint16_t fixedNumLists = GetNumListsFromClxListOrSheetBuffer(clxSheetData.data(), clxSheetData.size());
	ASSERT_EQ(fixedNumLists, kNumDirections);
	ClxSpriteSheet fixedSheet { clxSheetData.data(), fixedNumLists };

	// Sorted grounded rows: {4, 5, 6, 7, 8, ...} -> median of 5 grounded = 6.
	constexpr int kExpectedBaseline = 6;
	for (size_t d = 0; d < kNumDirections; ++d) {
		for (uint32_t f = 0; f < kSatyrDeathFrames; ++f) {
			const ClxSprite sprite = fixedSheet[d][f];
			EXPECT_EQ(sprite.width(), kSatyrWidth);
			const int fixedBottom = MeasureClxFrameBottomTransparentRows(sprite);
			if (d == static_cast<size_t>(Direction::SouthWest)
			    || d == static_cast<size_t>(Direction::West)
			    || d == static_cast<size_t>(Direction::NorthWest)) {
				EXPECT_EQ(fixedBottom, kExpectedBaseline) << "dir=" << d << " frame=" << f;
				EXPECT_EQ(sprite.height(), static_cast<uint16_t>(kExpectedBaseline + 16 + 4));
			} else {
				EXPECT_EQ(fixedBottom, rawBottomRows[d]) << "dir=" << d << " frame=" << f;
			}
		}

		// Rendered corpse bounding box sits grounded on the tile with exact X & pixel preservation.
		const ClxSprite corpseSprite = fixedSheet[d][kSatyrDeathFrames - 1];
		const RenderedBounds after = RenderSpriteAndMeasureBounds(corpseSprite, drawPos);
		EXPECT_EQ(after.opaqueCount, beforeBounds[d].opaqueCount) << "dir=" << d;
		EXPECT_EQ(after.minX, beforeBounds[d].minX) << "dir=" << d;
		EXPECT_EQ(after.maxX, beforeBounds[d].maxX) << "dir=" << d;
		EXPECT_GE(after.maxY, tileAnchor.y - 8) << "Corpse hovering in dir=" << d;
		EXPECT_LE(after.maxY, tileAnchor.y - 4) << "Corpse sunk below tile in dir=" << d;
	}
}

TEST_F(CryptCorpseTest, CryptLevelSatyrLordKillAndCorpseResolutionAllOrientationsAndStates)
{
	auto registerMonsterType = [](_monster_id type, placeflag flag) -> size_t {
		const size_t idx = LevelMonsterTypeCount++;
		CMonster &mt = LevelMonsterTypes[idx];
		mt = {};
		mt.type = type;
		mt.placeFlags = flag;
		InitMonsterGFX(mt);
		return idx;
	};

	// Load Crypt 1-4 monster mix alongside Satyr Lord and Crypt 4 bosses.
	registerMonsterType(MT_GOLEM, PLACE_SPECIAL);
	const size_t satyrTypeIdx = registerMonsterType(MT_LRDSAYTR, PLACE_SCATTER);
	registerMonsterType(MT_GRAVEDIG, PLACE_SCATTER);
	registerMonsterType(MT_TOMBRAT, PLACE_SCATTER);
	registerMonsterType(MT_FIREBAT, PLACE_SCATTER);
	registerMonsterType(MT_LICH, PLACE_SCATTER);
	registerMonsterType(MT_ARCHLICH, PLACE_SCATTER);
	registerMonsterType(MT_REAPER, PLACE_SCATTER);
	registerMonsterType(MT_SOLBRNR, PLACE_UNIQUE);
	registerMonsterType(MT_BALROG, PLACE_UNIQUE);
	registerMonsterType(MT_GGOATBW, PLACE_UNIQUE);

	// Attach normalized Satyr Lord death CLX sheet (simulating non-headless InitMonsterGFX).
	const std::array<int, kNumDirections> rawBottomRows = { 4, 76, 88, 92, 6, 5, 7, 8 };
	std::vector<uint8_t> clxSheetData = BuildSyntheticDeathClxSheet(rawBottomRows);
	NormalizeElevatedDeathClxSheet(clxSheetData);

	CMonster &satyrType = LevelMonsterTypes[satyrTypeIdx];
	AnimStruct &deathAnim = satyrType.anims[static_cast<size_t>(MonsterGraphic::Death)];
	deathAnim.frames = MonstersData[MT_LRDSAYTR].frames[static_cast<size_t>(MonsterGraphic::Death)];
	deathAnim.width = MonstersData[MT_LRDSAYTR].width;
	deathAnim.sprites = ClxSpriteListOrSheet {
		clxSheetData.data(),
		GetNumListsFromClxListOrSheetBuffer(clxSheetData.data(), clxSheetData.size())
	};

	InitCorpses();

	ASSERT_GE(satyrType.corpseId, 1);
	ASSERT_LE(static_cast<unsigned>(satyrType.corpseId), MaxCorpses);
	const Corpse &satyrCorpse = Corpses[satyrType.corpseId - 1];
	EXPECT_EQ(satyrCorpse.frame, 15);
	EXPECT_EQ(satyrCorpse.width, 160);
	EXPECT_EQ(satyrCorpse.translationPaletteIndex, 0);
	ASSERT_TRUE(static_cast<bool>(satyrCorpse.sprites));

	// Relative player tile offsets that produce each of the 8 exact Directions via GetDirection(monster, player).
	constexpr std::array<std::pair<Direction, Displacement>, kNumDirections> kDirOffsets = { {
		{ Direction::South,     {  1,  1 } },
		{ Direction::SouthWest, {  0,  1 } },
		{ Direction::West,      { -1,  1 } },
		{ Direction::NorthWest, { -1,  0 } },
		{ Direction::North,     { -1, -1 } },
		{ Direction::NorthEast, {  0, -1 } },
		{ Direction::East,      {  1, -1 } },
		{ Direction::SouthEast, {  1,  0 } },
	} };

	constexpr std::array<MonsterMode, kNumDirections> kPreDeathModes = {
		MonsterMode::Stand,
		MonsterMode::MoveNorthwards,
		MonsterMode::MoveSouthwards,
		MonsterMode::MoveSideways,
		MonsterMode::MeleeAttack,
		MonsterMode::HitRecovery,
		MonsterMode::Delay,
		MonsterMode::Stand,
	};

	const Point tileAnchor { 160, 220 };
	for (size_t i = 0; i < kNumDirections; ++i) {
		const Direction expectedDir = kDirOffsets[i].first;
		const Point monsterPos { 40 + static_cast<int>(i) * 3, 40 };
		Monster *mon = AddMonster(monsterPos, Direction::South, satyrTypeIdx, true);
		ASSERT_NE(mon, nullptr);
		mon->mode = kPreDeathModes[i];
		mon->position.old = monsterPos;
		mon->position.tile = monsterPos;
		mon->position.future = monsterPos;

		MyPlayer->position.tile = monsterPos + kDirOffsets[i].second;
		ASSERT_EQ(GetDirection(mon->position.tile, MyPlayer->position.tile), expectedDir);

		M_StartKill(*mon, *MyPlayer);
		EXPECT_EQ(mon->mode, MonsterMode::Death);
		EXPECT_EQ(mon->direction, expectedDir);
		EXPECT_FALSE(mon->isWalking());

		// Advance to final death frame and commit corpse via AddCorpse().
		mon->animInfo.currentFrame = deathAnim.frames - 1;
		mon->animInfo.tickCounterOfCurrentFrame = mon->animInfo.ticksPerFrame - 1;
		AddCorpse(mon->position.tile, mon->type().corpseId, mon->direction);

		const int8_t bDead = dCorpse[monsterPos.x][monsterPos.y];
		ASSERT_NE(bDead, 0) << "dCorpse empty for dir=" << static_cast<int>(expectedDir);
		EXPECT_EQ(bDead & 0x1F, satyrType.corpseId);
		const auto decodedDir = static_cast<Direction>((bDead >> 5) & 7);
		EXPECT_EQ(decodedDir, expectedDir);

		const Corpse &resolved = Corpses[(bDead & 0x1F) - 1];
		const Point drawPos { tileAnchor.x - CalculateWidth2(resolved.width), tileAnchor.y };
		const ClxSprite sprite = resolved.spritesForDirection(decodedDir)[resolved.frame];
		const RenderedBounds bounds = RenderSpriteAndMeasureBounds(sprite, drawPos);
		EXPECT_EQ(bounds.opaqueCount, 24 * 16);
		EXPECT_GE(bounds.maxY, tileAnchor.y - 8) << "Corpse hovering for dir=" << static_cast<int>(expectedDir);
		EXPECT_LE(bounds.maxY, tileAnchor.y - 4) << "Corpse sunk for dir=" << static_cast<int>(expectedDir);
	}
}

TEST_F(CryptCorpseTest, NormalizeElevatedDeathClxSheetDefensiveEdgeCases)
{
	// 1. Empty and truncated buffers must be safe no-ops.
	std::vector<uint8_t> empty;
	NormalizeElevatedDeathClxSheet(empty);
	EXPECT_TRUE(empty.empty());

	std::vector<uint8_t> tiny = { 1, 2, 3, 4 };
	const auto tinyCopy = tiny;
	NormalizeElevatedDeathClxSheet(tiny);
	EXPECT_EQ(tiny, tinyCopy);

	// 2. Already-grounded 8-direction sheet must remain byte-for-byte identical.
	const std::array<int, kNumDirections> groundedRows = { 4, 6, 8, 5, 7, 6, 4, 9 };
	std::vector<uint8_t> grounded = BuildSyntheticDeathClxSheet(groundedRows);
	const auto groundedCopy = grounded;
	NormalizeElevatedDeathClxSheet(grounded);
	EXPECT_EQ(grounded, groundedCopy);
}

TEST_F(CryptCorpseTest, GuardHashedTableAndProtocolPinInvariants)
{
	// Verify zero mutation to Guard/Warden-hashed MonstersData table or client build pin.
	EXPECT_EQ(static_cast<int>(NUM_MTYPES), 138);
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000913U);
	EXPECT_EQ(MaxCorpses, 31U);

	const MonsterData &satyr = MonstersData[MT_LRDSAYTR];
	EXPECT_EQ(std::string_view(satyr.assetsSuffix), "goatlord\\goatl");
	EXPECT_EQ(satyr.width, 160);
	EXPECT_EQ(satyr.frames[0], 13);
	EXPECT_EQ(satyr.frames[1], 13);
	EXPECT_EQ(satyr.frames[2], 14);
	EXPECT_EQ(satyr.frames[3], 9);
	EXPECT_EQ(satyr.frames[4], 16);
	EXPECT_EQ(satyr.frames[5], 0);
	EXPECT_EQ(satyr.minDunLvl, 21);
	EXPECT_EQ(satyr.maxDunLvl, 22);
}

TEST_F(CryptCorpseTest, SpellsAndItemsRenderStrictlyAboveSatyrCorpseAllDirections)
{
	// Wide MT_LRDSAYTR corpse (width=160, opaque 128x32) normalized across all 8 directions.
	const std::array<int, kNumDirections> rawBottomRows = { 4, 72, 84, 96, 6, 5, 7, 8 };
	std::vector<uint8_t> satyrClx = BuildSyntheticDeathClxSheet(rawBottomRows, kSatyrDeathFrames, kSatyrWidth, /*opaqueXStart=*/16, /*opaqueW=*/128, /*opaqueH=*/32);
	NormalizeElevatedDeathClxSheet(satyrClx);

	const uint16_t numLists = GetNumListsFromClxListOrSheetBuffer(satyrClx.data(), satyrClx.size());
	ASSERT_EQ(numLists, kNumDirections);

	Corpses[0].sprites = ClxSpriteListOrSheet { satyrClx.data(), numLists };
	Corpses[0].frame = kSatyrDeathFrames - 1;
	Corpses[0].width = kSatyrWidth;
	Corpses[0].translationPaletteIndex = 0;

	constexpr uint8_t kPreSpellColor = 0xE1;
	constexpr uint8_t kPostSpellColor = 0xE2;
	constexpr uint8_t kItemColor = 0xD5;

	std::vector<uint8_t> preSpellClx = BuildSyntheticSingleFrameClxList(64, /*bottomRows=*/10, /*opaqueXStart=*/20, /*opaqueW=*/20, /*opaqueH=*/14, kPreSpellColor);
	std::vector<uint8_t> postSpellClx = BuildSyntheticSingleFrameClxList(64, /*bottomRows=*/10, /*opaqueXStart=*/20, /*opaqueW=*/20, /*opaqueH=*/14, kPostSpellColor);
	std::vector<uint8_t> itemClx = BuildSyntheticSingleFrameClxList(64, /*bottomRows=*/8, /*opaqueXStart=*/24, /*opaqueW=*/16, /*opaqueH=*/12, kItemColor);

	const Point startTile { 40, 40 };
	const Point startScreen { 160, 120 };
	constexpr int kSurfW = 480;
	constexpr int kSurfH = 320;
	constexpr int kExpectedSpellPixels = 20 * 14;
	constexpr int kExpectedItemPixels = 16 * 12;

	auto countColor = [&](const OwnedSurface &surf, uint8_t color) -> int {
		int count = 0;
		for (int y = 0; y < kSurfH; ++y) {
			for (int x = 0; x < kSurfW; ++x) {
				if (surf[{ x, y }] == color) {
					count++;
				}
			}
		}
		return count;
	};

	const Point entityTile { 41, 41 };
	// Test both same-tile AND neighboring East (same row, drawn later) & South-East (next row, drawn later) corpse placements.
	const std::array<Point, 3> corpseTiles = {
		entityTile,
		entityTile + Direction::East,
		entityTile + Displacement { 1, 0 },
	};

	for (size_t d = 0; d < kNumDirections; ++d) {
		const auto dir = static_cast<Direction>(d);
		const uint8_t corpseColor = static_cast<uint8_t>(0x30 + d);

		for (const Point corpseTile : corpseTiles) {
			// 1. Pre-flag ground missile (e.g. Acid Puddle / FlashTop) must render strictly ABOVE Satyr corpse.
			{
				std::memset(dCorpse, 0, sizeof(dCorpse));
				std::memset(dItem, 0, sizeof(dItem));
				Missiles.clear();

				AddCorpse(corpseTile, 1, dir);

				Missile m {};
				m.position.tile = entityTile;
				m.position.tileForRendering = entityTile;
				m.position.offset = { 0, 0 };
				m.position.offsetForRendering = { 0, 0 };
				m.position.velocity = { 0, 0 };
				m._miAnimData = ClxSpriteList { preSpellClx.data() };
				m._miAnimWidth2 = 0;
				m._miAnimFrame = 1;
				m._miDrawFlag = true;
				m._miLightFlag = false;
				m._miPreFlag = true;
				Missiles.push_back(m);
				MissilePreFlag = true;

				OwnedSurface surf(kSurfW, kSurfH);
				std::memset(surf.begin(), 0, static_cast<size_t>(surf.pitch()) * static_cast<size_t>(surf.h()));
				TestRenderDungeonRegion(surf, startTile, startScreen, /*rows=*/6, /*columns=*/6);

				EXPECT_EQ(countColor(surf, kPreSpellColor), kExpectedSpellPixels)
				    << "Pre-flag spell overwritten by Satyr corpse dir=" << d
				    << " corpseTile=(" << corpseTile.x << "," << corpseTile.y << ")";
				EXPECT_GT(countColor(surf, corpseColor), 0)
				    << "Satyr corpse failed to render dir=" << d;
			}

			// 2. Normal missile (MissilePreFlag == false) must render strictly ABOVE Satyr corpse.
			{
				std::memset(dCorpse, 0, sizeof(dCorpse));
				std::memset(dItem, 0, sizeof(dItem));
				Missiles.clear();
				MissilePreFlag = false;

				AddCorpse(corpseTile, 1, dir);

				Missile m {};
				m.position.tile = entityTile;
				m.position.tileForRendering = entityTile;
				m.position.offset = { 0, 0 };
				m.position.offsetForRendering = { 0, 0 };
				m.position.velocity = { 0, 0 };
				m._miAnimData = ClxSpriteList { postSpellClx.data() };
				m._miAnimWidth2 = 0;
				m._miAnimFrame = 1;
				m._miDrawFlag = true;
				m._miLightFlag = false;
				m._miPreFlag = false;
				Missiles.push_back(m);

				OwnedSurface surf(kSurfW, kSurfH);
				std::memset(surf.begin(), 0, static_cast<size_t>(surf.pitch()) * static_cast<size_t>(surf.h()));
				TestRenderDungeonRegion(surf, startTile, startScreen, /*rows=*/6, /*columns=*/6);

				EXPECT_EQ(countColor(surf, kPostSpellColor), kExpectedSpellPixels)
				    << "Normal spell overwritten by Satyr corpse dir=" << d
				    << " corpseTile=(" << corpseTile.x << "," << corpseTile.y << ")";
				EXPECT_GT(countColor(surf, corpseColor), 0);
			}

			// 3. Ground item (pre-draw) must render strictly ABOVE Satyr corpse.
			{
				std::memset(dCorpse, 0, sizeof(dCorpse));
				std::memset(dItem, 0, sizeof(dItem));
				Missiles.clear();
				MissilePreFlag = false;

				AddCorpse(corpseTile, 1, dir);

				Items[0] = {};
				Items[0]._iPostDraw = false;
				Items[0].AnimInfo.setNewAnimation(OptionalClxSpriteList { ClxSpriteList { itemClx.data() } }, 1, 1);
				dItem[entityTile.x][entityTile.y] = 1;

				OwnedSurface surf(kSurfW, kSurfH);
				std::memset(surf.begin(), 0, static_cast<size_t>(surf.pitch()) * static_cast<size_t>(surf.h()));
				TestRenderDungeonRegion(surf, startTile, startScreen, /*rows=*/6, /*columns=*/6);

				EXPECT_EQ(countColor(surf, kItemColor), kExpectedItemPixels)
				    << "Ground item overwritten by Satyr corpse dir=" << d
				    << " corpseTile=(" << corpseTile.x << "," << corpseTile.y << ")";
				EXPECT_GT(countColor(surf, corpseColor), 0);
			}
		}
	}
}

} // namespace
} // namespace devilution
