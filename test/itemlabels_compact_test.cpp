#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "control.h"
#include "cursor.h"
#include "diablo.h"
#include "engine/surface.hpp"
#include "gmenu.h"
#include "inv.h"
#include "itemdat.h"
#include "items.h"
#include "net/realm_protocol.hpp"
#include "options.h"
#include "player.h"
#include "qol/itemlabels.h"
#include "spelldat.h"
#include "stores.h"

namespace devilution {
namespace {

Item MakeItemFromAllItems(size_t idx)
{
	Item item {};
	const ItemData &data = AllItemsList[idx];
	item.IDidx = static_cast<_item_indexes>(idx);
	item._itype = data.itype;
	item._iClass = data.iClass;
	item._iLoc = data.iLoc;
	item._iCurs = data.iCurs;
	item._iMiscId = data.iMiscId;
	item._iSpell = data.iSpell;
	item._iMagical = ITEM_QUALITY_NORMAL;
	item._iCreateInfo = 1;
	item._iIdentified = true;
	item._ivalue = data.iValue;
	if (data.iName != nullptr) {
		std::strncpy(item._iName, data.iName, sizeof(item._iName) - 1);
		std::strncpy(item._iIName, data.iName, sizeof(item._iIName) - 1);
	}
	return item;
}

Item MakeSyntheticEquipment(
    ItemType type,
    item_class cls,
    item_equip_type loc,
    item_misc_id miscId,
    item_quality quality,
    uint32_t dwBuff,
    const char *name)
{
	Item item {};
	item.IDidx = IDI_SHORTSTAFF; // valid AllItemsList entry for safe getName() if called
	item._itype = type;
	item._iClass = cls;
	item._iLoc = loc;
	item._iCurs = ICURS_SHORT_SWORD;
	item._iMiscId = miscId;
	item._iMagical = quality;
	item._iCreateInfo = 1;
	item._iIdentified = true;
	item.dwBuff = dwBuff;
	std::strncpy(item._iName, name, sizeof(item._iName) - 1);
	std::strncpy(item._iIName, name, sizeof(item._iIName) - 1);
	return item;
}

class ItemLabelsCompactTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevMode_ = GetItemLabelMode();
		prevOption_ = *sgOptions.Gameplay.showItemLabels;
		prevZoom_ = *sgOptions.Graphics.zoom;
		prevStextFlag_ = stextflag;
		prevPauseMode_ = PauseMode;
		prevMyPlayerIsDead_ = MyPlayerIsDead;
		prevMousePos_ = MousePosition;
		prevPcursItem_ = pcursitem;
		prevCursPos_ = cursPosition;
		prevLastMouseAction_ = LastMouseButtonAction;
		prevViewportH_ = gnViewportHeight;

		SetItemLabelMode(ItemLabelMode::Off);
		HighlightKeyPressed(false);
		ResetItemlabelHighlighted();
		ClearItemLabelIconCache();
		sgOptions.Graphics.zoom.SetValue(false);
		stextflag = TalkID::None;
		PauseMode = 0;
		MyPlayerIsDead = false;
		LastMouseButtonAction = MouseActionType::None;
		pcursitem = -1;
		gnViewportHeight = 480;
	}

	void TearDown() override
	{
		HighlightKeyPressed(false);
		SetItemLabelMode(prevMode_);
		sgOptions.Gameplay.showItemLabels.SetValue(prevOption_);
		sgOptions.Graphics.zoom.SetValue(prevZoom_);
		stextflag = prevStextFlag_;
		PauseMode = prevPauseMode_;
		MyPlayerIsDead = prevMyPlayerIsDead_;
		MousePosition = prevMousePos_;
		pcursitem = prevPcursItem_;
		cursPosition = prevCursPos_;
		LastMouseButtonAction = prevLastMouseAction_;
		gnViewportHeight = prevViewportH_;
		ResetItemlabelHighlighted();
		ClearItemLabelIconCache();
	}

	ItemLabelMode prevMode_ = ItemLabelMode::Off;
	bool prevOption_ = false;
	bool prevZoom_ = false;
	TalkID prevStextFlag_ = TalkID::None;
	int prevPauseMode_ = 0;
	bool prevMyPlayerIsDead_ = false;
	Point prevMousePos_ {};
	int8_t prevPcursItem_ = -1;
	Point prevCursPos_ {};
	MouseActionType prevLastMouseAction_ = MouseActionType::None;
	int prevViewportH_ = 0;
};

TEST_F(ItemLabelsCompactTest, CycleItemLabelModeStrictThreeStateAndAltHold)
{
	SetItemLabelMode(ItemLabelMode::Off);
	EXPECT_EQ(GetItemLabelMode(), ItemLabelMode::Off);
	EXPECT_FALSE(IsHighlightingLabelsEnabled());
	EXPECT_FALSE(*sgOptions.Gameplay.showItemLabels);

	// Off -> Filtered
	EXPECT_EQ(CycleItemLabelMode(), ItemLabelMode::Filtered);
	EXPECT_EQ(GetItemLabelMode(), ItemLabelMode::Filtered);
	EXPECT_TRUE(IsHighlightingLabelsEnabled());
	EXPECT_TRUE(*sgOptions.Gameplay.showItemLabels);

	// Filtered -> All
	EXPECT_EQ(CycleItemLabelMode(), ItemLabelMode::All);
	EXPECT_EQ(GetItemLabelMode(), ItemLabelMode::All);
	EXPECT_TRUE(IsHighlightingLabelsEnabled());
	EXPECT_TRUE(*sgOptions.Gameplay.showItemLabels);

	// All -> Off
	EXPECT_EQ(CycleItemLabelMode(), ItemLabelMode::Off);
	EXPECT_EQ(GetItemLabelMode(), ItemLabelMode::Off);
	EXPECT_FALSE(IsHighlightingLabelsEnabled());
	EXPECT_FALSE(*sgOptions.Gameplay.showItemLabels);

	// ToggleItemLabelHighlight drives the exact same 3-state cycle.
	ToggleItemLabelHighlight();
	EXPECT_EQ(GetItemLabelMode(), ItemLabelMode::Filtered);
	ToggleItemLabelHighlight();
	EXPECT_EQ(GetItemLabelMode(), ItemLabelMode::All);
	ToggleItemLabelHighlight();
	EXPECT_EQ(GetItemLabelMode(), ItemLabelMode::Off);

	// Alt-hold (HighlightKeyPressed): Off+Alt -> All, Filtered+Alt -> All, All+Alt -> Off.
	SetItemLabelMode(ItemLabelMode::Off);
	HighlightKeyPressed(true);
	EXPECT_EQ(GetEffectiveItemLabelMode(), ItemLabelMode::All);
	EXPECT_TRUE(IsHighlightingLabelsEnabled());

	SetItemLabelMode(ItemLabelMode::Filtered);
	EXPECT_EQ(GetEffectiveItemLabelMode(), ItemLabelMode::All);
	EXPECT_TRUE(IsHighlightingLabelsEnabled());

	SetItemLabelMode(ItemLabelMode::All);
	EXPECT_EQ(GetEffectiveItemLabelMode(), ItemLabelMode::Off);
	EXPECT_FALSE(IsHighlightingLabelsEnabled());

	HighlightKeyPressed(false);
	EXPECT_EQ(GetEffectiveItemLabelMode(), ItemLabelMode::All);
	EXPECT_TRUE(IsHighlightingLabelsEnabled());
}

TEST_F(ItemLabelsCompactTest, FilteredModeHidesOnlyPlainNormalWhiteGear)
{
	// Plain normal white gear MUST be hidden in Filtered, shown in All, hidden in Off.
	const Item plainSword = MakeSyntheticEquipment(ItemType::Sword, ICLASS_WEAPON, ILOC_ONEHAND, IMISC_NONE, ITEM_QUALITY_NORMAL, 0, "Short Sword");
	const Item plainBuckler = MakeSyntheticEquipment(ItemType::Shield, ICLASS_ARMOR, ILOC_ONEHAND, IMISC_NONE, ITEM_QUALITY_NORMAL, 0, "Buckler");
	const Item plainCap = MakeSyntheticEquipment(ItemType::Helm, ICLASS_ARMOR, ILOC_HELM, IMISC_NONE, ITEM_QUALITY_NORMAL, 0, "Cap");
	const Item plainRing = MakeSyntheticEquipment(ItemType::Ring, ICLASS_MISC, ILOC_RING, IMISC_RING, ITEM_QUALITY_NORMAL, 0, "Ring");
	const Item plainAmulet = MakeSyntheticEquipment(ItemType::Amulet, ICLASS_MISC, ILOC_AMULET, IMISC_AMULET, ITEM_QUALITY_NORMAL, 0, "Amulet");
	const Item plainArmor = MakeSyntheticEquipment(ItemType::LightArmor, ICLASS_ARMOR, ILOC_ARMOR, IMISC_NONE, ITEM_QUALITY_NORMAL, 0, "Quilted Armor");
	const Item plainBow = MakeSyntheticEquipment(ItemType::Bow, ICLASS_WEAPON, ILOC_TWOHAND, IMISC_NONE, ITEM_QUALITY_NORMAL, 0, "Short Bow");
	const Item plainStaff = MakeSyntheticEquipment(ItemType::Staff, ICLASS_WEAPON, ILOC_TWOHAND, IMISC_STAFF, ITEM_QUALITY_NORMAL, 0, "Short Staff");

	for (const Item &plain : { plainSword, plainBuckler, plainCap, plainRing, plainAmulet, plainArmor, plainBow, plainStaff }) {
		EXPECT_FALSE(ShouldShowGroundItemLabel(plain, ItemLabelMode::Off));
		EXPECT_FALSE(ShouldShowGroundItemLabel(plain, ItemLabelMode::Filtered));
		EXPECT_TRUE(ShouldShowGroundItemLabel(plain, ItemLabelMode::All));
	}

	// Valuable gear: Superior white (CF_TORMENT), Magic (blue), Unique (gold), Torment (yellow).
	const Item superiorWhite = MakeSyntheticEquipment(ItemType::Sword, ICLASS_WEAPON, ILOC_ONEHAND, IMISC_NONE, ITEM_QUALITY_NORMAL, CF_TORMENT, "Superior Short Sword");
	const Item magicBlue = MakeSyntheticEquipment(ItemType::Sword, ICLASS_WEAPON, ILOC_ONEHAND, IMISC_NONE, ITEM_QUALITY_MAGIC, 0, "King's Sword");
	const Item tormentYellow = MakeSyntheticEquipment(ItemType::Sword, ICLASS_WEAPON, ILOC_ONEHAND, IMISC_NONE, ITEM_QUALITY_MAGIC, CF_TORMENT, "King's Sword of Haste");
	const Item uniqueGold = MakeSyntheticEquipment(ItemType::Sword, ICLASS_WEAPON, ILOC_ONEHAND, IMISC_UNIQUE, ITEM_QUALITY_UNIQUE, 0, "The Grandfather");

	// Quest items & Ears.
	const Item magicRock = MakeItemFromAllItems(IDI_ROCK);
	const Item anvilOfFury = MakeItemFromAllItems(IDI_ANVIL);
	const Item fungalTome = MakeItemFromAllItems(IDI_FUNGALTM);
	const Item ear = MakeItemFromAllItems(IDI_EAR);

	// Gold & Consumables (Potions, Scrolls, Books, Elixirs, Oils).
	Item gold = MakeItemFromAllItems(IDI_GOLD);
	gold._ivalue = 420;
	const Item healPot = MakeItemFromAllItems(IDI_HEAL);
	const Item fullHealPot = MakeItemFromAllItems(IDI_FULLHEAL);
	const Item manaPot = MakeItemFromAllItems(IDI_MANA);
	const Item fullManaPot = MakeItemFromAllItems(IDI_FULLMANA);

	Item rejuvPot = healPot;
	rejuvPot._iMiscId = IMISC_REJUV;
	rejuvPot._iCurs = ICURS_POTION_OF_REJUVENATION;

	Item fullRejuvPot = fullHealPot;
	fullRejuvPot._iMiscId = IMISC_FULLREJUV;
	fullRejuvPot._iCurs = ICURS_POTION_OF_FULL_REJUVENATION;

	Item scrollTp = healPot;
	scrollTp._iMiscId = IMISC_SCROLL;
	scrollTp._iCurs = ICURS_SCROLL_OF;
	scrollTp._iSpell = SpellID::TownPortal;

	Item bookFireball = MakeItemFromAllItems(IDI_BOOK1);
	bookFireball._iMiscId = IMISC_BOOK;
	bookFireball._iCurs = ICURS_BOOK_RED;
	bookFireball._iSpell = SpellID::Fireball;

	Item elixStr = healPot;
	elixStr._iMiscId = IMISC_ELIXSTR;
	elixStr._iCurs = ICURS_ELIXIR_OF_STRENGTH;

	Item oilSharp = healPot;
	oilSharp._iMiscId = IMISC_OILSHARP;

	for (const Item &shown : {
	         superiorWhite, magicBlue, tormentYellow, uniqueGold,
	         magicRock, anvilOfFury, fungalTome, ear,
	         gold, healPot, fullHealPot, manaPot, fullManaPot, rejuvPot, fullRejuvPot,
	         scrollTp, bookFireball, elixStr, oilSharp }) {
		EXPECT_FALSE(ShouldShowGroundItemLabel(shown, ItemLabelMode::Off));
		EXPECT_TRUE(ShouldShowGroundItemLabel(shown, ItemLabelMode::Filtered));
		EXPECT_TRUE(ShouldShowGroundItemLabel(shown, ItemLabelMode::All));
	}

	// Empty item is never shown in any mode.
	Item emptyItem {};
	EXPECT_FALSE(ShouldShowGroundItemLabel(emptyItem, ItemLabelMode::Off));
	EXPECT_FALSE(ShouldShowGroundItemLabel(emptyItem, ItemLabelMode::Filtered));
	EXPECT_FALSE(ShouldShowGroundItemLabel(emptyItem, ItemLabelMode::All));
}

TEST_F(ItemLabelsCompactTest, CompactFormattingForPotionsScrollsBooksGoldAndElixirs)
{
	// Potions -> PotionIcon kind with exact original ICURS sprite id.
	const Item fullHeal = MakeItemFromAllItems(IDI_FULLHEAL);
	const FormattedGroundItemLabel fullHealFmt = FormatGroundItemLabel(fullHeal);
	EXPECT_EQ(fullHealFmt.kind, GroundItemLabelKind::PotionIcon);
	EXPECT_EQ(fullHealFmt.iconCursId, static_cast<int>(ICURS_POTION_OF_FULL_HEALING));

	const Item fullMana = MakeItemFromAllItems(IDI_FULLMANA);
	const FormattedGroundItemLabel fullManaFmt = FormatGroundItemLabel(fullMana);
	EXPECT_EQ(fullManaFmt.kind, GroundItemLabelKind::PotionIcon);
	EXPECT_EQ(fullManaFmt.iconCursId, static_cast<int>(ICURS_POTION_OF_FULL_MANA)); // 0 must be preserved!

	// Scrolls -> InlineIconText with original scroll icon (13x13) + abbreviated spell name.
	Item scrollTp = MakeItemFromAllItems(IDI_HEAL);
	scrollTp._iMiscId = IMISC_SCROLL;
	scrollTp._iCurs = ICURS_SCROLL_OF;
	scrollTp._iSpell = SpellID::TownPortal;
	const FormattedGroundItemLabel scrollTpFmt = FormatGroundItemLabel(scrollTp);
	EXPECT_EQ(scrollTpFmt.kind, GroundItemLabelKind::InlineIconText);
	EXPECT_EQ(scrollTpFmt.iconCursId, static_cast<int>(ICURS_SCROLL_OF));
	EXPECT_EQ(scrollTpFmt.maxIconWidth, kInlineIconMaxWidth);
	EXPECT_EQ(scrollTpFmt.maxIconHeight, kInlineIconMaxHeight);
	EXPECT_EQ(scrollTpFmt.maxIconWidth, 13);
	EXPECT_EQ(scrollTpFmt.maxIconHeight, 13);
	EXPECT_EQ(scrollTpFmt.text, "TP");

	Item scrollId = scrollTp;
	scrollId._iSpell = SpellID::Identify;
	const FormattedGroundItemLabel scrollIdFmt = FormatGroundItemLabel(scrollId);
	EXPECT_EQ(scrollIdFmt.kind, GroundItemLabelKind::InlineIconText);
	EXPECT_EQ(scrollIdFmt.iconCursId, static_cast<int>(ICURS_SCROLL_OF));
	EXPECT_EQ(scrollIdFmt.maxIconWidth, 13);
	EXPECT_EQ(scrollIdFmt.maxIconHeight, 13);
	EXPECT_EQ(scrollIdFmt.text, "ID");

	Item scrollFb = scrollTp;
	scrollFb._iMiscId = IMISC_SCROLLT;
	scrollFb._iSpell = SpellID::Fireball;
	const FormattedGroundItemLabel scrollFbFmt = FormatGroundItemLabel(scrollFb);
	EXPECT_EQ(scrollFbFmt.kind, GroundItemLabelKind::InlineIconText);
	EXPECT_EQ(scrollFbFmt.iconCursId, static_cast<int>(ICURS_SCROLL_OF));
	EXPECT_EQ(scrollFbFmt.maxIconWidth, 13);
	EXPECT_EQ(scrollFbFmt.maxIconHeight, 13);
	EXPECT_EQ(scrollFbFmt.text, "Fireball");

	// Books -> InlineIconText with +25% larger original book icon (20x20) + spell name (no "Book of " prefix).
	Item bookFb = MakeItemFromAllItems(IDI_BOOK1);
	bookFb._iMiscId = IMISC_BOOK;
	bookFb._iCurs = ICURS_BOOK_RED;
	bookFb._iSpell = SpellID::Fireball;
	const FormattedGroundItemLabel bookFbFmt = FormatGroundItemLabel(bookFb);
	EXPECT_EQ(bookFbFmt.kind, GroundItemLabelKind::InlineIconText);
	EXPECT_EQ(bookFbFmt.iconCursId, static_cast<int>(ICURS_BOOK_RED));
	EXPECT_EQ(kBookIconMaxWidth, 20);
	EXPECT_EQ(kBookIconMaxHeight, 20);
	EXPECT_EQ(bookFbFmt.maxIconWidth, kBookIconMaxWidth);
	EXPECT_EQ(bookFbFmt.maxIconHeight, kBookIconMaxHeight);
	EXPECT_EQ(bookFbFmt.maxIconWidth, 20);
	EXPECT_EQ(bookFbFmt.maxIconHeight, 20);
	EXPECT_EQ(bookFbFmt.text, "Fireball");

	// Gold -> "<N>g".
	Item gold420 = MakeItemFromAllItems(IDI_GOLD);
	gold420._ivalue = 420;
	const FormattedGroundItemLabel gold420Fmt = FormatGroundItemLabel(gold420);
	EXPECT_EQ(gold420Fmt.kind, GroundItemLabelKind::Text);
	EXPECT_EQ(gold420Fmt.text, "420g");

	// Stat Elixirs -> icon-only compact pills (PotionIcon, 16x16) with ultra-short fallback text.
	struct StatElixirCase {
		item_misc_id miscId;
		int cursId;
		const char *fallbackText;
	};
	const std::array<StatElixirCase, 4> statElixirs { {
	    { IMISC_ELIXSTR, ICURS_ELIXIR_OF_STRENGTH, "STR" },
	    { IMISC_ELIXMAG, ICURS_ELIXIR_OF_MAGIC, "MAG" },
	    { IMISC_ELIXDEX, ICURS_ELIXIR_OF_DEXTERITY, "DEX" },
	    { IMISC_ELIXVIT, ICURS_ELIXIR_OF_VITALITY, "VIT" },
	} };
	for (const StatElixirCase &tc : statElixirs) {
		Item elix = MakeItemFromAllItems(IDI_HEAL);
		elix._iMiscId = tc.miscId;
		elix._iCurs = tc.cursId;
		const FormattedGroundItemLabel elixFmt = FormatGroundItemLabel(elix);
		EXPECT_EQ(elixFmt.kind, GroundItemLabelKind::PotionIcon);
		EXPECT_EQ(elixFmt.iconCursId, tc.cursId);
		EXPECT_EQ(elixFmt.maxIconWidth, kPotionIconMaxWidth);
		EXPECT_EQ(elixFmt.maxIconHeight, kPotionIconMaxHeight);
		EXPECT_EQ(elixFmt.text, tc.fallbackText);
	}

	// Spectral Elixir -> remains InlineIconText ("Spectral") so it stays unmistakably distinct.
	Item specElix = MakeItemFromAllItems(IDI_HEAL);
	specElix._iMiscId = IMISC_SPECELIX;
	specElix._iCurs = ICURS_SPECTRAL_ELIXIR;
	const FormattedGroundItemLabel specElixFmt = FormatGroundItemLabel(specElix);
	EXPECT_EQ(specElixFmt.kind, GroundItemLabelKind::InlineIconText);
	EXPECT_EQ(specElixFmt.iconCursId, static_cast<int>(ICURS_SPECTRAL_ELIXIR));
	EXPECT_EQ(specElixFmt.maxIconWidth, kInlineIconMaxWidth);
	EXPECT_EQ(specElixFmt.maxIconHeight, kInlineIconMaxHeight);
	EXPECT_EQ(specElixFmt.text, "Spectral");
}

TEST_F(ItemLabelsCompactTest, SpriteCropAndNearestNeighborFitPreservesPaletteAndBounds)
{
	constexpr int kSrcW = 28;
	constexpr int kSrcH = 28;
	constexpr uint8_t kTrans = 1;
	std::vector<uint8_t> raster(static_cast<size_t>(kSrcW * kSrcH), kTrans);

	// Draw a synthetic 12x24 tall potion bottle centered in the 28x28 cell using palette indices 140 & 144.
	for (int y = 2; y < 26; ++y) {
		for (int x = 8; x < 20; ++x) {
			raster[static_cast<size_t>(y * kSrcW + x)] = (y < 8) ? 144 : 140;
		}
	}

	const CompactLabelIcon potionIcon = BuildCompactIconFromRaster(
	    raster.data(), kSrcW, kSrcH, kSrcW, kTrans, kPotionIconMaxWidth, kPotionIconMaxHeight);
	ASSERT_FALSE(potionIcon.empty());
	EXPECT_LE(potionIcon.height, kPotionIconMaxHeight);
	EXPECT_LE(potionIcon.width, kPotionIconMaxWidth);
	// Aspect ratio 12:24 (1:2) scaled to height 16 -> width 8, height 16.
	EXPECT_EQ(potionIcon.height, 16);
	EXPECT_EQ(potionIcon.width, 8);

	int nonTransparentCount = 0;
	for (uint8_t px : potionIcon.pixels) {
		if (px != kTrans) {
			++nonTransparentCount;
			EXPECT_TRUE(px == 140 || px == 144);
		}
	}
	EXPECT_GT(nonTransparentCount, 0);

	// Inline scroll/book icon fits within <= 13 px height.
	const CompactLabelIcon inlineIcon = BuildCompactIconFromRaster(
	    raster.data(), kSrcW, kSrcH, kSrcW, kTrans, kInlineIconMaxWidth, kInlineIconMaxHeight);
	ASSERT_FALSE(inlineIcon.empty());
	EXPECT_LE(inlineIcon.height, kInlineIconMaxHeight);
	EXPECT_LE(inlineIcon.width, kInlineIconMaxWidth);

	// Empty all-transparent raster returns empty icon safely.
	std::vector<uint8_t> emptyRaster(static_cast<size_t>(kSrcW * kSrcH), kTrans);
	const CompactLabelIcon emptyIcon = BuildCompactIconFromRaster(
	    emptyRaster.data(), kSrcW, kSrcH, kSrcW, kTrans, kPotionIconMaxWidth, kPotionIconMaxHeight);
	EXPECT_TRUE(emptyIcon.empty());
}

TEST_F(ItemLabelsCompactTest, HeadlessFallbackRenderHitboxesAndHoverHighlight)
{
	// Missing MPQ / objcurs must be 100% crash-proof and still register valid clickable hitboxes.
	EXPECT_FALSE(TryGetInvItemSprite(static_cast<int>(CURSOR_FIRSTITEM) + ICURS_POTION_OF_HEALING).has_value());
	EXPECT_EQ(GetCachedCompactItemIcon(ICURS_POTION_OF_HEALING, kPotionIconMaxWidth, kPotionIconMaxHeight), nullptr);

	SetItemLabelMode(ItemLabelMode::Filtered);

	Items[0] = MakeItemFromAllItems(IDI_FULLHEAL);
	Items[0].position = { 20, 20 };

	Items[1] = MakeItemFromAllItems(IDI_GOLD);
	Items[1]._ivalue = 420;
	Items[1].position = { 21, 20 };

	Items[2] = MakeSyntheticEquipment(ItemType::Sword, ICLASS_WEAPON, ILOC_ONEHAND, IMISC_NONE, ITEM_QUALITY_NORMAL, 0, "Short Sword");
	Items[2].position = { 22, 20 };

	OwnedSurface surface { 640, 480 };
	ASSERT_NE(surface.surface, nullptr);

	// Place potion and gold at identical screen position to verify collision separation + hitbox invariants.
	AddItemToLabelQueue(0, { 320, 240 });
	AddItemToLabelQueue(1, { 320, 240 });
	AddItemToLabelQueue(2, { 320, 240 }); // Plain white sword -> filtered out in Filtered mode!

	MousePosition = { 0, 0 };
	DrawItemNameLabels(surface);

	const auto &rects = GetLastRenderedItemLabelRects();
	ASSERT_EQ(rects.size(), 2U); // Plain white sword was excluded!

	const Rectangle potionRect = rects[0].bounds;
	const Rectangle goldRect = rects[1].bounds;

	// Potion pill width strictly <= 24 px and >= 18x16 px clickable hitbox.
	EXPECT_EQ(rects[0].itemId, 0);
	EXPECT_GE(potionRect.size.width, kMinGroundLabelWidth);
	EXPECT_LE(potionRect.size.width, 24);
	EXPECT_GE(potionRect.size.height, kMinGroundLabelHeight);

	// Gold label valid clickable hitbox and non-overlapping with potion pill.
	EXPECT_EQ(rects[1].itemId, 1);
	EXPECT_GE(goldRect.size.width, kMinGroundLabelWidth);
	EXPECT_GE(goldRect.size.height, kMinGroundLabelHeight);
	const bool horizontalSeparated = (potionRect.position.x + potionRect.size.width <= goldRect.position.x)
	    || (goldRect.position.x + goldRect.size.width <= potionRect.position.x);
	EXPECT_TRUE(horizontalSeparated);

	// Hover outside -> IsItemLabelHighlighted() is false (cursor targeting stays free).
	EXPECT_FALSE(IsItemLabelHighlighted());

	// Re-queue and hover inside the potion pill hitbox -> IsItemLabelHighlighted() is true and pcursitem == 0.
	AddItemToLabelQueue(0, { 320, 240 });
	MousePosition = {
		potionRect.position.x + potionRect.size.width / 2,
		potionRect.position.y + potionRect.size.height / 2,
	};
	DrawItemNameLabels(surface);
	EXPECT_TRUE(IsItemLabelHighlighted());
	EXPECT_EQ(pcursitem, 0);
	EXPECT_EQ(cursPosition, Items[0].position);
}

TEST_F(ItemLabelsCompactTest, BookHeightAndStatElixirPillBounds)
{
	SetItemLabelMode(ItemLabelMode::Filtered);

	Items[0] = MakeItemFromAllItems(IDI_BOOK1);
	Items[0]._iMiscId = IMISC_BOOK;
	Items[0]._iCurs = ICURS_BOOK_RED;
	Items[0]._iSpell = SpellID::Fireball;
	Items[0].position = { 20, 20 };

	const std::array<std::pair<item_misc_id, int>, 4> statElixirs { {
	    { IMISC_ELIXSTR, ICURS_ELIXIR_OF_STRENGTH },
	    { IMISC_ELIXMAG, ICURS_ELIXIR_OF_MAGIC },
	    { IMISC_ELIXDEX, ICURS_ELIXIR_OF_DEXTERITY },
	    { IMISC_ELIXVIT, ICURS_ELIXIR_OF_VITALITY },
	} };
	for (size_t i = 0; i < statElixirs.size(); ++i) {
		Items[i + 1] = MakeItemFromAllItems(IDI_HEAL);
		Items[i + 1]._iMiscId = statElixirs[i].first;
		Items[i + 1]._iCurs = statElixirs[i].second;
		Items[i + 1].position = { static_cast<int>(21 + i), 20 };
	}

	Items[5] = MakeItemFromAllItems(IDI_HEAL);
	Items[5]._iMiscId = IMISC_SCROLL;
	Items[5]._iCurs = ICURS_SCROLL_OF;
	Items[5]._iSpell = SpellID::TownPortal;
	Items[5].position = { 25, 20 };

	Items[6] = MakeItemFromAllItems(IDI_HEAL);
	Items[6].position = { 26, 20 };

	OwnedSurface surface { 640, 480 };
	ASSERT_NE(surface.surface, nullptr);

	for (int id = 0; id < 7; ++id) {
		AddItemToLabelQueue(id, { 60 + id * 80, 240 });
	}
	MousePosition = { 0, 0 };
	DrawItemNameLabels(surface);

	const auto &rects = GetLastRenderedItemLabelRects();
	ASSERT_EQ(rects.size(), 7U);

	// Book label height cleanly fits within [kMinGroundLabelHeight, 22] px for 20x20 book icons.
	EXPECT_EQ(rects[0].itemId, 0);
	EXPECT_GE(rects[0].bounds.size.height, kMinGroundLabelHeight);
	EXPECT_LE(rects[0].bounds.size.height, 22);

	// All 4 stat elixirs render as compact <= 24 px wide, <= 18 px tall pills.
	for (size_t i = 1; i <= 4; ++i) {
		EXPECT_EQ(rects[i].itemId, static_cast<int>(i));
		EXPECT_GE(rects[i].bounds.size.width, kMinGroundLabelWidth);
		EXPECT_LE(rects[i].bounds.size.width, 24);
		EXPECT_GE(rects[i].bounds.size.height, kMinGroundLabelHeight);
		EXPECT_LE(rects[i].bounds.size.height, 18);
	}

	// Scroll and potion labels remain strictly <= 18 px tall.
	EXPECT_EQ(rects[5].itemId, 5);
	EXPECT_GE(rects[5].bounds.size.height, kMinGroundLabelHeight);
	EXPECT_LE(rects[5].bounds.size.height, 18);

	EXPECT_EQ(rects[6].itemId, 6);
	EXPECT_GE(rects[6].bounds.size.height, kMinGroundLabelHeight);
	EXPECT_LE(rects[6].bounds.size.height, 18);
}

TEST_F(ItemLabelsCompactTest, AllModeUsesFullTextLabelsAndNoCompactIconsOrGoldShorthand)
{
	const Item healPot = MakeItemFromAllItems(IDI_HEAL);
	const FormattedGroundItemLabel healAll = FormatGroundItemLabel(healPot, ItemLabelMode::All);
	EXPECT_EQ(healAll.kind, GroundItemLabelKind::Text);
	EXPECT_EQ(healAll.iconCursId, -1);
	EXPECT_EQ(healAll.text, "Potion of Healing");

	Item elixMag = MakeItemFromAllItems(IDI_HEAL);
	elixMag._iMiscId = IMISC_ELIXMAG;
	elixMag._iCurs = ICURS_ELIXIR_OF_MAGIC;
	std::strncpy(elixMag._iName, "Elixir of Magic", sizeof(elixMag._iName) - 1);
	std::strncpy(elixMag._iIName, "Elixir of Magic", sizeof(elixMag._iIName) - 1);
	const FormattedGroundItemLabel elixAll = FormatGroundItemLabel(elixMag, ItemLabelMode::All);
	EXPECT_EQ(elixAll.kind, GroundItemLabelKind::Text);
	EXPECT_EQ(elixAll.iconCursId, -1);
	EXPECT_EQ(elixAll.text, std::string(string_view(elixMag.getName())));

	Item scrollId = MakeItemFromAllItems(IDI_HEAL);
	scrollId._iMiscId = IMISC_SCROLL;
	scrollId._iCurs = ICURS_SCROLL_OF;
	scrollId._iSpell = SpellID::Identify;
	std::strncpy(scrollId._iName, "Scroll of Identify", sizeof(scrollId._iName) - 1);
	std::strncpy(scrollId._iIName, "Scroll of Identify", sizeof(scrollId._iIName) - 1);
	const FormattedGroundItemLabel scrollAll = FormatGroundItemLabel(scrollId, ItemLabelMode::All);
	EXPECT_EQ(scrollAll.kind, GroundItemLabelKind::Text);
	EXPECT_EQ(scrollAll.iconCursId, -1);
	EXPECT_EQ(scrollAll.text, std::string(string_view(scrollId.getName())));

	Item bookFb = MakeItemFromAllItems(IDI_BOOK1);
	bookFb._iMiscId = IMISC_BOOK;
	bookFb._iCurs = ICURS_BOOK_RED;
	bookFb._iSpell = SpellID::Fireball;
	std::strncpy(bookFb._iName, "Book of Fireball", sizeof(bookFb._iName) - 1);
	std::strncpy(bookFb._iIName, "Book of Fireball", sizeof(bookFb._iIName) - 1);
	const FormattedGroundItemLabel bookAll = FormatGroundItemLabel(bookFb, ItemLabelMode::All);
	EXPECT_EQ(bookAll.kind, GroundItemLabelKind::Text);
	EXPECT_EQ(bookAll.iconCursId, -1);
	EXPECT_EQ(bookAll.text, std::string(string_view(bookFb.getName())));

	Item gold100 = MakeItemFromAllItems(IDI_GOLD);
	gold100._ivalue = 100;
	const FormattedGroundItemLabel goldAll = FormatGroundItemLabel(gold100, ItemLabelMode::All);
	EXPECT_EQ(goldAll.kind, GroundItemLabelKind::Text);
	EXPECT_EQ(goldAll.iconCursId, -1);
	EXPECT_EQ(goldAll.text, "100 gold");

	const Item plainSword = MakeSyntheticEquipment(ItemType::Sword, ICLASS_WEAPON, ILOC_ONEHAND, IMISC_NONE, ITEM_QUALITY_NORMAL, 0, "Short Sword");
	const FormattedGroundItemLabel swordAll = FormatGroundItemLabel(plainSword, ItemLabelMode::All);
	EXPECT_EQ(swordAll.kind, GroundItemLabelKind::Text);
	EXPECT_EQ(swordAll.iconCursId, -1);
	EXPECT_EQ(swordAll.text, std::string(string_view(plainSword.getName())));

	// DrawItemNameLabels in ItemLabelMode::All shows plain white gear + full-width text labels (not <= 24px pills)
	// with valid non-overlapping hitboxes.
	SetItemLabelMode(ItemLabelMode::All);
	Items[0] = healPot;
	Items[0].position = { 20, 20 };
	Items[1] = gold100;
	Items[1].position = { 21, 20 };
	Items[2] = plainSword;
	Items[2].position = { 22, 20 };

	OwnedSurface surface { 640, 480 };
	ASSERT_NE(surface.surface, nullptr);

	AddItemToLabelQueue(0, { 320, 240 });
	AddItemToLabelQueue(1, { 320, 240 });
	AddItemToLabelQueue(2, { 320, 240 });
	MousePosition = { 0, 0 };
	DrawItemNameLabels(surface);

	const auto &allRects = GetLastRenderedItemLabelRects();
	ASSERT_EQ(allRects.size(), 3U);
	EXPECT_GT(allRects[0].bounds.size.width, 24); // Full "Potion of Healing" text, not compact pill
	EXPECT_GE(allRects[1].bounds.size.width, kMinGroundLabelWidth);
	EXPECT_GE(allRects[2].bounds.size.width, kMinGroundLabelWidth);

	// Alt-hold while Filtered reveals All mode (shows plain white gear + full text width).
	SetItemLabelMode(ItemLabelMode::Filtered);
	HighlightKeyPressed(true);
	EXPECT_EQ(GetEffectiveItemLabelMode(), ItemLabelMode::All);
	AddItemToLabelQueue(0, { 320, 240 });
	AddItemToLabelQueue(2, { 320, 240 });
	DrawItemNameLabels(surface);
	const auto &altRects = GetLastRenderedItemLabelRects();
	ASSERT_EQ(altRects.size(), 2U);
	EXPECT_GT(altRects[0].bounds.size.width, 24);
	HighlightKeyPressed(false);
}

TEST_F(ItemLabelsCompactTest, ZeroProtocolAndBuildVersionDrift)
{
	EXPECT_EQ(realm::kClientBuildVersion, 0x00000913U);
}

} // namespace
} // namespace devilution
