#include <gtest/gtest.h>

#include "cursor.h"
#include "engine/palette.h"
#include "engine/trn.hpp"
#include "itemdat.h"
#include "items.h"

namespace devilution {
namespace {

TEST(ItemDisplayOverridesTest, WorldbreakerFallsBackToGreatAxeWhenObjcurs2NotLoaded)
{
	Item worldbreaker {};
	worldbreaker._itype = ItemType::Axe;
	worldbreaker._iCurs = ICURS_GREAT_AXE;
	worldbreaker._iMagical = ITEM_QUALITY_UNIQUE;
	worldbreaker._iUid = UITEM_WORLDBREAKER;
	worldbreaker._iIdentified = true;

	// In unit test environment without InitCursor()/objcurs2.cel loaded,
	// GetItemDisplayCursId must safely fall back to Classic Great Axe without crashing.
	EXPECT_EQ(GetItemDisplayCursId(worldbreaker), static_cast<int>(CURSOR_FIRSTITEM) + ICURS_GREAT_AXE);
	EXPECT_EQ(worldbreaker._iCurs, ICURS_GREAT_AXE);

	worldbreaker._iIdentified = false;
	EXPECT_EQ(GetItemDisplayCursId(worldbreaker), static_cast<int>(CURSOR_FIRSTITEM) + ICURS_GREAT_AXE);

	const Size wbSize = GetInvItemSize(179 + 55); // InvItems1Size (179) + 55 = 234 (Objcurs2.CEL 0-based index 54)
	EXPECT_EQ(wbSize.width, 56);
	EXPECT_EQ(wbSize.height, 84);
}

TEST(ItemDisplayOverridesTest, NonWorldbreakerAxesAreNotOverridden)
{
	Item reaver {};
	reaver._itype = ItemType::Axe;
	reaver._iCurs = ICURS_GREAT_AXE;
	reaver._iMagical = ITEM_QUALITY_UNIQUE;
	reaver._iUid = UITEM_MESSERREAVER;
	reaver._iIdentified = true;
	EXPECT_EQ(GetItemDisplayCursId(reaver), static_cast<int>(CURSOR_FIRSTITEM) + ICURS_GREAT_AXE);

	Item magicGreatAxe {};
	magicGreatAxe._itype = ItemType::Axe;
	magicGreatAxe._iCurs = ICURS_GREAT_AXE;
	magicGreatAxe._iMagical = ITEM_QUALITY_MAGIC;
	magicGreatAxe._iUid = 0;
	EXPECT_EQ(GetItemDisplayCursId(magicGreatAxe), static_cast<int>(CURSOR_FIRSTITEM) + ICURS_GREAT_AXE);

	EXPECT_STREQ(UniqueItems[UITEM_WORLDBREAKER].UIName, "Worldbreaker");
}

TEST(ItemDisplayOverridesTest, PinkElixirOfMagicTRNOnlyAppliesToElixirOfMagic)
{
	Item elixMag {};
	elixMag._itype = ItemType::Misc;
	elixMag._iMiscId = IMISC_ELIXMAG;
	elixMag._iCurs = ICURS_ELIXIR_OF_MAGIC;

	const uint8_t *trn = GetItemTintTRN(elixMag);
	ASSERT_NE(trn, nullptr);
	EXPECT_EQ(trn[0], 0);
	EXPECT_EQ(trn[255], 0);
	// Ribbon (PAL16_YELLOW), cork (PAL16_BEIGE), and glass (PAL16_GRAY) remain identity
	EXPECT_EQ(trn[PAL16_YELLOW + 2], PAL16_YELLOW + 2);
	EXPECT_EQ(trn[PAL16_YELLOW + 11], PAL16_YELLOW + 11);
	EXPECT_EQ(trn[PAL16_BEIGE + 8], PAL16_BEIGE + 8);
	EXPECT_EQ(trn[PAL16_GRAY], PAL16_GRAY);
	EXPECT_EQ(trn[PAL16_GRAY + 5], PAL16_GRAY + 5);
	// Liquid indices (PAL8_ORANGE 152..159 + PAL16_ORANGE+14..15) map to Hot Pink (option E)
	EXPECT_EQ(trn[PAL8_ORANGE + 0], 240);
	EXPECT_EQ(trn[PAL8_ORANGE + 1], 224);
	EXPECT_EQ(trn[PAL8_ORANGE + 2], 136);
	EXPECT_EQ(trn[PAL8_ORANGE + 3], 225);
	EXPECT_EQ(trn[PAL8_ORANGE + 4], 137);
	EXPECT_EQ(trn[PAL8_ORANGE + 5], 228);
	EXPECT_EQ(trn[PAL8_ORANGE + 6], 229);
	EXPECT_EQ(trn[PAL8_ORANGE + 7], 234);
	EXPECT_EQ(trn[PAL16_ORANGE + 14], 236);
	EXPECT_EQ(trn[PAL16_ORANGE + 15], 239);

	for (item_misc_id otherId : { IMISC_ELIXSTR, IMISC_ELIXDEX, IMISC_ELIXVIT, IMISC_HEAL, IMISC_MANA, IMISC_REJUV }) {
		Item other {};
		other._itype = ItemType::Misc;
		other._iMiscId = otherId;
		EXPECT_EQ(GetItemTintTRN(other), nullptr);
	}
}

} // namespace
} // namespace devilution
