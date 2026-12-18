#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

#include "effects.h"
#include "engine/random.hpp"
#include "itemdat.h"
#include "items.h"
#include "levels/drlg_l1.h"
#include "levels/gendung.h"
#include "levels/trigs.h"
#include "multi.h"
#include "net/realm_client.h"
#include "player.h"
#include "stores.h"

namespace devilution {
namespace {

TEST(ReliquaryEntranceTest, UnsealingEmberItemPropertiesAndAdriaStockRng)
{
	const ItemData &data = AllItemsList[IDI_UNSEALING_EMBER];
	EXPECT_EQ(data.iRnd, IDROP_NEVER);
	EXPECT_EQ(data.iCurs, ITEM_JPYRIMID);
	EXPECT_EQ(static_cast<int>(data.iCurs), 28);
	EXPECT_EQ(data.iMiscId, IMISC_NONE);
	EXPECT_FALSE(data.iUsable);
	EXPECT_STREQ(data.iName, "Unsealing Ember");

	Item ember {};
	GetItemAttrs(ember, IDI_UNSEALING_EMBER, 1);
	EXPECT_EQ(ember._ivalue, 75000);
	EXPECT_EQ(ember._iIvalue, 75000);

	Player testPlayer {};
	testPlayer._pClass = HeroClass::Warrior;
	testPlayer._pLevel = 30;
	MyPlayer = &testPlayer;
	gbIsClosedRealm = false;

	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	SetRndSeed(12345);
	SpawnWitch(16);
	Item normalStock[WITCH_ITEMS];
	std::copy(std::begin(witchitem), std::end(witchitem), std::begin(normalStock));
	const uint32_t normalRngAfter = GetLCGEngineState();

	sgGameInitInfo.nDifficulty = DIFF_HELL;
	SetRndSeed(12345);
	SpawnWitch(16);
	const uint32_t hellRngAfter = GetLCGEngineState();

	EXPECT_EQ(normalRngAfter, hellRngAfter);
	EXPECT_EQ(witchitem[3].IDidx, IDI_UNSEALING_EMBER);
	EXPECT_EQ(witchitem[3]._iIvalue, 75000);
	for (int i = 0; i < 3; ++i) {
		EXPECT_EQ(witchitem[i].IDidx, normalStock[i].IDidx);
	}
	for (int i = 4; i < WITCH_ITEMS; ++i) {
		EXPECT_EQ(witchitem[i].IDidx, normalStock[i - 1].IDidx);
		EXPECT_EQ(witchitem[i]._iSeed, normalStock[i - 1]._iSeed);
	}
}

TEST(ReliquaryEntranceTest, Cathedral4EntrancePlacementAcross100Seeds)
{
	HeadlessMode = true;
	pMegaTiles = std::make_unique<MegaTile[]>(256);
	Player testPlayer {};
	testPlayer._pClass = HeroClass::Warrior;
	MyPlayer = &testPlayer;
	gbIsClosedRealm = false;
	setlevel = false;
	currlevel = 4;
	leveltype = DTYPE_CATHEDRAL;

	for (uint32_t seed = 1000; seed < 1100; ++seed) {
		CreateL5Dungeon(seed, ENTRY_MAIN);
		ASSERT_TRUE(InDungeonBounds(ReliquaryCathedral4PortalPos)) << "seed=" << seed;

		// Check cheb >= 6 from all L1UpList/L1DownList stair tiles
		for (WorldTileCoord y = 0; y < MAXDUNY; ++y) {
			for (WorldTileCoord x = 0; x < MAXDUNX; ++x) {
				const uint16_t piece = dPiece[x][y];
				if (piece == 114 || piece == 128) {
					const int cheb = std::max(
					    std::abs(ReliquaryCathedral4PortalPos.x - x),
					    std::abs(ReliquaryCathedral4PortalPos.y - y));
					EXPECT_GE(cheb, 6) << "seed=" << seed;
				}
			}
		}

		// Check 100% BFS reachability from ViewPosition
		auto isWalkable = [](Point p) -> bool {
			return InDungeonBounds(p) && !TileHasAny(dPiece[p.x][p.y], TileProperties::Solid);
		};
		std::array<std::array<bool, MAXDUNY>, MAXDUNX> visited {};
		std::vector<Point> queue;
		if (isWalkable(ViewPosition)) {
			visited[ViewPosition.x][ViewPosition.y] = true;
			queue.push_back(ViewPosition);
		}
		for (size_t head = 0; head < queue.size(); ++head) {
			const Point cur = queue[head];
			constexpr Displacement dirs[4] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
			for (const Displacement &d : dirs) {
				const Point nxt = cur + d;
				if (isWalkable(nxt) && !visited[nxt.x][nxt.y]) {
					visited[nxt.x][nxt.y] = true;
					queue.push_back(nxt);
				}
			}
		}
		EXPECT_TRUE(visited[ReliquaryCathedral4PortalPos.x][ReliquaryCathedral4PortalPos.y]) << "seed=" << seed;
	}
}

TEST(ReliquaryEntranceTest, SealedGateConsumesOneEmberAndResetsOnNewSession)
{
	ResetReliquarySessionState();
	EXPECT_FALSE(gReliquarySessionUnlocked);

	Player testPlayer {};
	testPlayer._pNumInv = 0;
	EXPECT_FALSE(PlayerHasUnsealingEmber(testPlayer));
	EXPECT_FALSE(TryUnlockCathedral4ReliquaryEntrance(testPlayer));
	EXPECT_FALSE(gReliquarySessionUnlocked);

	GetItemAttrs(testPlayer.InvList[0], IDI_UNSEALING_EMBER, 1);
	testPlayer.InvList[0]._iStatFlag = true;
	GetItemAttrs(testPlayer.InvList[1], IDI_UNSEALING_EMBER, 1);
	testPlayer.InvList[1]._iStatFlag = true;
	testPlayer._pNumInv = 2;

	EXPECT_TRUE(PlayerHasUnsealingEmber(testPlayer));
	EXPECT_TRUE(TryUnlockCathedral4ReliquaryEntrance(testPlayer));
	EXPECT_TRUE(gReliquarySessionUnlocked);
	EXPECT_EQ(testPlayer._pNumInv, 1); // Exactly 1 Ember consumed

	// Subsequent re-entry in same session consumes 0 Embers
	EXPECT_TRUE(TryUnlockCathedral4ReliquaryEntrance(testPlayer));
	EXPECT_EQ(testPlayer._pNumInv, 1);

	ResetReliquarySessionState();
	EXPECT_FALSE(gReliquarySessionUnlocked);
}

TEST(ReliquaryEntranceTest, CutAudioSound47AndSound37FiveClassMapping)
{
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Warrior, ReliquarySpeechCue::BadFeeling47), PS_WARR47);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Rogue, ReliquarySpeechCue::BadFeeling47), PS_ROGUE47);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Sorcerer, ReliquarySpeechCue::BadFeeling47), PS_MAGE47);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Barbarian, ReliquarySpeechCue::BadFeeling47), PS_ROGUE47);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Monk, ReliquarySpeechCue::BadFeeling47), SFX_NONE);

	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Warrior, ReliquarySpeechCue::CannotDoThat37), PS_WARR37);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Rogue, ReliquarySpeechCue::CannotDoThat37), PS_ROGUE37);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Sorcerer, ReliquarySpeechCue::CannotDoThat37), PS_MAGE37);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Barbarian, ReliquarySpeechCue::CannotDoThat37), PS_ROGUE37);
	EXPECT_EQ(ResolveReliquaryCutSpeechSfx(HeroClass::Monk, ReliquarySpeechCue::CannotDoThat37), SFX_NONE);
}

} // namespace
} // namespace devilution
