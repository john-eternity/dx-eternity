#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/palette.h"
#include "init.h"
#include "inv.h"
#include "itemdat.h"
#include "items.h"
#include "multi.h"
#include "net/realm_client.h"
#include "options.h"
#include "player.h"
#include "qol/stash.h"
#include "stores.h"

namespace devilution {
namespace {

constexpr int kSmithTalkLine = 10;
constexpr int kSmithBuyBasicLine = 12;
constexpr int kSmithBuyPremiumLine = 14;
constexpr int kSmithSellItemsLine = 16;
constexpr int kSmithRepairItemsLine = 18;
constexpr int kSmithRepairEquippedLine = 20;
constexpr int kSmithLeaveLine = 22;

class GriswoldMenuUxTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevIsHellfire_ = gbIsHellfire;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevIsClosedRealm_ = gbIsClosedRealm;
		prevShowItemGraphics_ = *sgOptions.Gameplay.showItemGraphicsInStores;
		prevStashGold_ = Stash.gold;
		prevStashDirty_ = Stash.dirty;
		prevStextFlag_ = stextflag;
		prevStextSel_ = stextsel;
		prevMyPlayerId_ = MyPlayerId;
		prevMyPlayer_ = MyPlayer;
		prevPlayers_ = std::move(Players);

		HeadlessMode = true;
		gbIsHellfire = true;
		gbIsMultiplayer = false;
		gbIsClosedRealm = false;
		sgOptions.Gameplay.showItemGraphicsInStores.SetValue(false);
		Stash.gold = 0;
		Stash.dirty = false;

		Players.resize(1);
		Players[0] = {};
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		MyPlayer->_pGold = 1000;
		MyPlayer->plractive = true;
		InitStores();
	}

	void TearDown() override
	{
		InitStores();
		Players = std::move(prevPlayers_);
		MyPlayerId = prevMyPlayerId_;
		MyPlayer = prevMyPlayer_;
		Stash.gold = prevStashGold_;
		Stash.dirty = prevStashDirty_;
		stextflag = prevStextFlag_;
		stextsel = prevStextSel_;
		sgOptions.Gameplay.showItemGraphicsInStores.SetValue(prevShowItemGraphics_);
		gbIsClosedRealm = prevIsClosedRealm_;
		gbIsMultiplayer = prevIsMultiplayer_;
		gbIsHellfire = prevIsHellfire_;
		HeadlessMode = prevHeadless_;
	}

	static void EquipSword(int durability, int maxDurability, int value = 100)
	{
		Item &weapon = MyPlayer->InvBody[INVLOC_HAND_LEFT];
		weapon = {};
		weapon._itype = ItemType::Sword;
		weapon._iLoc = ILOC_ONEHAND;
		weapon._iMagical = ITEM_QUALITY_NORMAL;
		weapon._iIdentified = true;
		weapon._iMaxDur = maxDurability;
		weapon._iDurability = durability;
		weapon._ivalue = value;
		weapon._iIvalue = value;
		weapon._iCurs = 0;
		weapon.IDidx = IDI_NONE;
	}

	bool prevHeadless_ = false;
	bool prevIsHellfire_ = false;
	bool prevIsMultiplayer_ = false;
	bool prevIsClosedRealm_ = false;
	bool prevShowItemGraphics_ = false;
	int prevStashGold_ = 0;
	bool prevStashDirty_ = false;
	TalkID prevStextFlag_ = TalkID::None;
	int prevStextSel_ = -1;
	int prevMyPlayerId_ = 0;
	Player *prevMyPlayer_ = nullptr;
	std::vector<Player> prevPlayers_;
};

TEST_F(GriswoldMenuUxTest, DefaultsToRepairEquippedWhenGearDamaged)
{
	EquipSword(10, 40, 200);

	StartStore(TalkID::Smith);

	EXPECT_EQ(stextflag, TalkID::Smith);
	EXPECT_TRUE(IsStoreLineSelectable(kSmithRepairEquippedLine));
	EXPECT_TRUE(IsStoreLineSelectable(kSmithSellItemsLine));
	EXPECT_EQ(stextsel, kSmithRepairEquippedLine);
	EXPECT_NE(stextsel, kSmithTalkLine);
}

TEST_F(GriswoldMenuUxTest, DefaultsToSellItemsWhenAllGearAtFullDurability)
{
	EquipSword(40, 40, 200);

	StartStore(TalkID::Smith);

	EXPECT_EQ(stextflag, TalkID::Smith);
	EXPECT_FALSE(IsStoreLineSelectable(kSmithRepairEquippedLine));
	EXPECT_TRUE(IsStoreLineSelectable(kSmithSellItemsLine));
	EXPECT_EQ(stextsel, kSmithSellItemsLine);
	EXPECT_NE(stextsel, kSmithTalkLine);
	EXPECT_TRUE(IsStoreLineSelectable(stextsel));
}

TEST_F(GriswoldMenuUxTest, MovesCursorToSellItemsAfterExecutingRepairEquipped)
{
	EquipSword(10, 40, 200);
	const int goldBefore = MyPlayer->_pGold;

	StartStore(TalkID::Smith);
	ASSERT_EQ(stextsel, kSmithRepairEquippedLine);
	ASSERT_TRUE(IsStoreLineSelectable(kSmithRepairEquippedLine));

	// Invoke Griswold's "Repair equipped" row (SP/LAN synchronous repair path).
	StoreEnter();

	EXPECT_EQ(stextflag, TalkID::Smith);
	EXPECT_EQ(MyPlayer->InvBody[INVLOC_HAND_LEFT]._iDurability, 40);
	EXPECT_LT(MyPlayer->_pGold, goldBefore);
	EXPECT_FALSE(IsStoreLineSelectable(kSmithRepairEquippedLine));
	EXPECT_EQ(stextsel, kSmithSellItemsLine);
	EXPECT_NE(stextsel, kSmithTalkLine);
	EXPECT_NE(stextsel, kSmithRepairEquippedLine);

	// Re-invoking Repair equipped on the no-op path (totalCost <= 0) also lands on Sell items.
	stextsel = kSmithRepairEquippedLine;
	StoreEnter();
	EXPECT_EQ(stextflag, TalkID::Smith);
	EXPECT_EQ(stextsel, kSmithSellItemsLine);
}

TEST_F(GriswoldMenuUxTest, NavigationFromDefaultAndPostRepairLandsOnSelectableRows)
{
	// Damaged gear: initial default is Repair equipped (20).
	EquipSword(10, 40, 200);
	StartStore(TalkID::Smith);
	ASSERT_EQ(stextsel, kSmithRepairEquippedLine);

	StoreUp();
	EXPECT_EQ(stextsel, kSmithRepairItemsLine);
	EXPECT_TRUE(IsStoreLineSelectable(stextsel));

	StoreDown();
	EXPECT_EQ(stextsel, kSmithRepairEquippedLine);
	EXPECT_TRUE(IsStoreLineSelectable(stextsel));

	StoreDown();
	EXPECT_EQ(stextsel, kSmithLeaveLine);
	EXPECT_TRUE(IsStoreLineSelectable(stextsel));

	StoreDown();
	EXPECT_EQ(stextsel, kSmithTalkLine);
	EXPECT_TRUE(IsStoreLineSelectable(stextsel));

	// Execute Repair equipped -> cursor lands on Sell items (16) and row 20 is disabled.
	stextsel = kSmithRepairEquippedLine;
	StoreEnter();
	ASSERT_EQ(stextsel, kSmithSellItemsLine);
	ASSERT_FALSE(IsStoreLineSelectable(kSmithRepairEquippedLine));

	StoreUp();
	EXPECT_EQ(stextsel, kSmithBuyPremiumLine);
	EXPECT_TRUE(IsStoreLineSelectable(stextsel));

	StoreDown();
	EXPECT_EQ(stextsel, kSmithSellItemsLine);
	EXPECT_TRUE(IsStoreLineSelectable(stextsel));

	StoreDown();
	EXPECT_EQ(stextsel, kSmithRepairItemsLine);
	EXPECT_TRUE(IsStoreLineSelectable(stextsel));

	// Disabled Repair equipped (20) must be skipped cleanly.
	StoreDown();
	EXPECT_EQ(stextsel, kSmithLeaveLine);
	EXPECT_TRUE(IsStoreLineSelectable(stextsel));

	// Submenu ESC return invariants remain intact.
	stextflag = TalkID::SmithBuy;
	StoreESC();
	EXPECT_EQ(stextsel, kSmithBuyBasicLine);

	stextflag = TalkID::SmithPremiumBuy;
	StoreESC();
	EXPECT_EQ(stextsel, kSmithBuyPremiumLine);

	stextflag = TalkID::SmithSell;
	StoreESC();
	EXPECT_EQ(stextsel, kSmithSellItemsLine);

	stextflag = TalkID::SmithRepair;
	StoreESC();
	EXPECT_EQ(stextsel, kSmithRepairItemsLine);
}

TEST_F(GriswoldMenuUxTest, GillianMenuDefaultsToAccessStorage)
{
	StartStore(TalkID::Barmaid);
	EXPECT_EQ(stextflag, TalkID::Barmaid);
	EXPECT_EQ(stextsel, 14);
	EXPECT_TRUE(IsStoreLineSelectable(14));
}

} // namespace
} // namespace devilution
