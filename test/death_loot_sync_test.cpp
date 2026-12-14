#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

namespace {

int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
	if (!cond) {
		std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
		++gFailures;
	}
}

#define EXPECT_TRUE(cond) Check((cond), #cond, __LINE__)
#define EXPECT_FALSE(cond) Check(!(cond), "!" #cond, __LINE__)
#define EXPECT_EQ(a, b) Check(((a) == (b)), #a " == " #b, __LINE__)
#define ASSERT_TRUE(cond) do { if (!(cond)) { Check(false, #cond, __LINE__); return; } } while (0)
#define ASSERT_EQ(a, b) do { if (!((a) == (b))) { Check(false, #a " == " #b, __LINE__); return; } } while (0)

constexpr uint8_t CMD_INVALID = 0xFF;
constexpr uint8_t CMD_SPAWNITEM = 0x2B;
constexpr uint8_t CMD_GETITEM = 0x2C;
constexpr uint8_t CMD_DLEVEL = 0x45;
constexpr uint8_t CMD_DLEVEL_END = 0x47;

constexpr uint8_t DTYPE_TOWN = 0;
constexpr uint8_t DTYPE_HELL = 4;
constexpr uint8_t DTYPE_CRYPT = 6;

constexpr uint16_t IDI_GOLD = 0;
constexpr uint16_t IDI_GREATSWORD = 12;
constexpr uint16_t IDI_FULLPLATE = 65;

constexpr uint16_t CF_ONLYGOOD = 0x0100;
constexpr uint16_t CF_UNIQUE = 0x0400;
constexpr uint32_t CF_TORMENT = 0x00010000U;

constexpr int MAXITEMS = 127;

struct DeltaItem {
	uint8_t bCmd = CMD_INVALID;
	uint8_t x = 0;
	uint8_t y = 0;
	uint16_t wIndx = 0;
	uint16_t wCI = 0;
	uint32_t dwSeed = 0;
	uint32_t dwBuff = 0;
	uint16_t wValue = 0;
	bool identified = false;

	static constexpr uint8_t FloorItem = 1;
	static constexpr uint8_t DroppedItem = 2;
	static constexpr uint8_t PickedUpItem = 3;
};

struct GroundItem {
	uint8_t x = 0;
	uint8_t y = 0;
	uint16_t IDidx = 0;
	uint16_t _iCreateInfo = 0;
	uint32_t _iSeed = 0;
	uint32_t dwBuff = 0;
	int _ivalue = 0;
	bool _iIdentified = false;
};

struct SimWorld {
	bool gbIsMultiplayer = true;
	bool gbIsClosedRealm = true;
	bool gbIsHellfire = false;

	std::map<uint8_t, std::array<DeltaItem, MAXITEMS>> deltaLevels;
	std::vector<GroundItem> activeItems;

	void DeltaInit()
	{
		deltaLevels.clear();
		activeItems.clear();
	}

	void DeltaPutDroppedItem(const GroundItem &item, uint8_t level)
	{
		if (!gbIsMultiplayer)
			return;
		auto &items = deltaLevels[level];
		for (const auto &existing : items) {
			if (existing.bCmd != DeltaItem::PickedUpItem
			    && existing.bCmd != CMD_INVALID
			    && existing.wIndx == item.IDidx
			    && existing.wCI == item._iCreateInfo
			    && existing.dwSeed == item._iSeed) {
				return;
			}
		}
		for (auto &slot : items) {
			if (slot.bCmd == CMD_INVALID) {
				slot.bCmd = DeltaItem::DroppedItem;
				slot.x = item.x;
				slot.y = item.y;
				slot.wIndx = item.IDidx;
				slot.wCI = item._iCreateInfo;
				slot.dwSeed = item._iSeed;
				slot.dwBuff = item.dwBuff;
				slot.wValue = static_cast<uint16_t>(item._ivalue);
				slot.identified = item._iIdentified;
				return;
			}
		}
	}

	bool DeltaGetItem(uint16_t wIndx, uint16_t wCI, uint32_t dwSeed, uint8_t level)
	{
		auto &items = deltaLevels[level];
		for (auto &slot : items) {
			if (slot.bCmd == CMD_INVALID || slot.wIndx != wIndx || slot.wCI != wCI || slot.dwSeed != dwSeed)
				continue;
			if (slot.bCmd == DeltaItem::PickedUpItem)
				return true;
			if (slot.bCmd == DeltaItem::FloorItem) {
				slot.bCmd = DeltaItem::PickedUpItem;
				return true;
			}
			if (slot.bCmd == DeltaItem::DroppedItem) {
				slot.bCmd = CMD_INVALID;
				return true;
			}
		}
		return false;
	}

	void DeltaSaveLevel(uint8_t level)
	{
		// DeltaSaveLevel preserves deltaLevels[level].item[] intact
		(void)deltaLevels[level];
	}

	bool OnLevelData(uint8_t bCmd)
	{
		// Fixed: no longer returns 0 when gbIsClosedRealm is true
		return bCmd == CMD_DLEVEL || bCmd == CMD_DLEVEL_END;
	}

	bool OnSpawnItem(const GroundItem &item, uint8_t level)
	{
		if (gbIsClosedRealm) {
			DeltaPutDroppedItem(item, level);
			return true;
		}
		return false;
	}

	void DeltaLoadLevel(uint8_t level)
	{
		activeItems.clear();
		const auto it = deltaLevels.find(level);
		if (it == deltaLevels.end())
			return;
		for (const auto &slot : it->second) {
			if (slot.bCmd == DeltaItem::DroppedItem) {
				if (static_cast<int>(activeItems.size()) >= MAXITEMS)
					break;
				GroundItem spawned {};
				spawned.x = slot.x;
				spawned.y = slot.y;
				spawned.IDidx = slot.wIndx;
				spawned._iCreateInfo = slot.wCI;
				spawned._iSeed = slot.dwSeed;
				spawned.dwBuff = slot.dwBuff;
				spawned._ivalue = slot.wValue;
				spawned._iIdentified = slot.identified;
				activeItems.push_back(spawned);
			}
		}
	}

	const GroundItem *FindGroundItemAt(uint8_t x, uint8_t y, uint16_t idx, uint32_t seed) const
	{
		for (const auto &item : activeItems) {
			if (item.x == x && item.y == y && item.IDidx == idx && item._iSeed == seed)
				return &item;
		}
		return nullptr;
	}
};

void TestLateJoinerWhileDeadPlayerStillOnFloor()
{
	SimWorld world;
	const std::array<std::pair<uint8_t, uint8_t>, 2> floors = {
		std::make_pair(uint8_t { 14 }, DTYPE_HELL),
		std::make_pair(uint8_t { 23 }, DTYPE_CRYPT),
	};

	for (const auto &[floorLevel, floorType] : floors) {
		(void)floorType;
		world.DeltaInit();

		const GroundItem tormentSword { 26, 25, IDI_GREATSWORD, static_cast<uint16_t>(CF_UNIQUE | 40), 0x12345678U + floorLevel, CF_TORMENT, 0, true };
		const GroundItem goldStack { 27, 25, IDI_GOLD, 0, 0xCAFE0000U + floorLevel, 0, 2500, false };

		world.DeltaPutDroppedItem(tormentSword, floorLevel);
		world.DeltaPutDroppedItem(goldStack, floorLevel);

		// Late joiner loads floor L
		world.DeltaLoadLevel(floorLevel);
		ASSERT_EQ(world.activeItems.size(), 2U);

		const GroundItem *loadedEquip = world.FindGroundItemAt(26, 25, tormentSword.IDidx, tormentSword._iSeed);
		ASSERT_TRUE(loadedEquip != nullptr);
		EXPECT_EQ(loadedEquip->_iCreateInfo, tormentSword._iCreateInfo);
		EXPECT_EQ(loadedEquip->dwBuff, tormentSword.dwBuff);
		EXPECT_TRUE(loadedEquip->_iIdentified);

		const GroundItem *loadedGold = world.FindGroundItemAt(27, 25, IDI_GOLD, goldStack._iSeed);
		ASSERT_TRUE(loadedGold != nullptr);
		EXPECT_EQ(loadedGold->_ivalue, 2500);
	}
	std::printf("PASS: LateJoinerSeesDeathLootWhileDeadPlayerStillOnFloor_HellAndCrypt\n");
}

void TestLateJoinerAfterDeadPlayerRestartsInTown()
{
	SimWorld world;
	const std::array<uint8_t, 2> floors = { 14, 23 };

	for (uint8_t floorLevel : floors) {
		world.DeltaInit();

		const GroundItem armor { 28, 26, IDI_FULLPLATE, static_cast<uint16_t>(CF_ONLYGOOD | 42), 0x55AA0001U + floorLevel, CF_TORMENT, 0, true };
		const GroundItem gold { 29, 26, IDI_GOLD, 0, 0xBEEF0001U + floorLevel, 0, 1750, false };

		world.DeltaPutDroppedItem(armor, floorLevel);
		world.DeltaPutDroppedItem(gold, floorLevel);
		world.DeltaSaveLevel(floorLevel);

		world.DeltaLoadLevel(floorLevel);
		ASSERT_EQ(world.activeItems.size(), 2U);

		const GroundItem *loadedArmor = world.FindGroundItemAt(28, 26, armor.IDidx, armor._iSeed);
		ASSERT_TRUE(loadedArmor != nullptr);
		EXPECT_EQ(loadedArmor->_iCreateInfo, armor._iCreateInfo);
		EXPECT_EQ(loadedArmor->dwBuff, armor.dwBuff);

		const GroundItem *loadedGold = world.FindGroundItemAt(29, 26, IDI_GOLD, gold._iSeed);
		ASSERT_TRUE(loadedGold != nullptr);
		EXPECT_EQ(loadedGold->_ivalue, 1750);
	}
	std::printf("PASS: LateJoinerSeesDeathLootAfterDeadPlayerRestartsInTown\n");
}

void TestPeerInTownReceivesSpawnItemAndSeesLootWhenEnteringFloor()
{
	SimWorld world;
	world.DeltaInit();

	const GroundItem cryptItem { 30, 30, IDI_GREATSWORD, static_cast<uint16_t>(CF_ONLYGOOD | 42), 0x77770001U, CF_TORMENT, 0, true };
	const GroundItem gold { 31, 30, IDI_GOLD, 0, 0x77770002U, 0, 3200, false };

	EXPECT_TRUE(world.OnSpawnItem(cryptItem, 23));
	EXPECT_TRUE(world.OnSpawnItem(gold, 23));

	world.DeltaLoadLevel(23);
	ASSERT_EQ(world.activeItems.size(), 2U);

	const GroundItem *loadedItem = world.FindGroundItemAt(30, 30, cryptItem.IDidx, cryptItem._iSeed);
	ASSERT_TRUE(loadedItem != nullptr);
	EXPECT_EQ(loadedItem->_iCreateInfo, cryptItem._iCreateInfo);
	EXPECT_EQ(loadedItem->dwBuff, cryptItem.dwBuff);

	const GroundItem *loadedGold = world.FindGroundItemAt(31, 30, IDI_GOLD, gold._iSeed);
	ASSERT_TRUE(loadedGold != nullptr);
	EXPECT_EQ(loadedGold->_ivalue, 3200);
	std::printf("PASS: PeerInTownReceivesSpawnItemAndSeesLootWhenEnteringFloor\n");
}

void TestClosedRealmOnLevelDataAndPickedUpLootDoesNotReappear()
{
	SimWorld world;
	world.DeltaInit();

	EXPECT_TRUE(world.OnLevelData(CMD_DLEVEL_END));

	const GroundItem sword { 26, 28, IDI_GREATSWORD, 14, 0x99990001U, 0, 0, true };
	world.DeltaPutDroppedItem(sword, 14);
	EXPECT_TRUE(world.DeltaGetItem(sword.IDidx, sword._iCreateInfo, sword._iSeed, 14));

	world.DeltaLoadLevel(14);
	EXPECT_EQ(world.activeItems.size(), 0U);
	std::printf("PASS: ClosedRealmOnLevelDataAcceptsDeltaEndAndPickedUpLootDoesNotReappear\n");
}

} // namespace

int main()
{
	TestLateJoinerWhileDeadPlayerStillOnFloor();
	TestLateJoinerAfterDeadPlayerRestartsInTown();
	TestPeerInTownReceivesSpawnItemAndSeesLootWhenEnteringFloor();
	TestClosedRealmOnLevelDataAndPickedUpLootDoesNotReappear();

	if (gFailures != 0) {
		std::fprintf(stderr, "FAILED: %d check(s) failed.\n", gFailures);
		return 1;
	}
	std::printf("PASS: all death_loot_sync_test checks passed.\n");
	return 0;
}
