#include <gtest/gtest.h>

#include "engine/trn.hpp"
#include "levels/gendung.h"
#include "monstdat.h"
#include "utils/language.h"

namespace devilution {
namespace {

TEST(D8MonsterVariantsTest, CryptReaperIsRoyalKnightAndHellBloodKnightUntouched)
{
	const std::string prevForceLocale = forceLocale;
	forceLocale = "en";
	EXPECT_EQ(GetDungeonMonsterVariantName(DTYPE_CRYPT, MT_REAPER), "Royal Knight");
	forceLocale = "pl";
	EXPECT_EQ(GetDungeonMonsterVariantName(DTYPE_CRYPT, MT_REAPER), "Królewski Rycerz");
	forceLocale = prevForceLocale;

	EXPECT_TRUE(GetDungeonMonsterVariantName(DTYPE_HELL, MT_REAPER).empty());
	EXPECT_EQ(std::string_view(MonstersData[MT_REAPER].name), "Blood Knight");

	const uint8_t *trn = GetDungeonMonsterVariantTRN(DTYPE_CRYPT, MT_REAPER);
	ASSERT_NE(trn, nullptr);
	EXPECT_EQ(GetDungeonMonsterVariantTRN(DTYPE_HELL, MT_REAPER), nullptr);
	EXPECT_NE(trn, GetDungeonMonsterVariantTRN(DTYPE_CRYPT, MT_FLESTHNG));
	EXPECT_NE(trn, GetDungeonMonsterVariantTRN(DTYPE_CRYPT, MT_BICLOPS));

	// 0..127 identity & 255 -> 0 invariant
	for (int i = 0; i < 128; ++i) {
		EXPECT_EQ(trn[i], static_cast<uint8_t>(i));
	}
	EXPECT_EQ(trn[255], 0U);

	// Crisp white highlights (PAL16_YELLOW 192..207) and dark blackened steel under-plate (PAL16_BEIGE 160..175)
	// map monotonically into PAL16_GRAY (240..254).
	for (int base : { 160, 192 }) {
		for (int i = 0; i < 16; ++i) {
			EXPECT_GE(trn[base + i], 240U);
			EXPECT_LE(trn[base + i], 254U);
			if (i > 0) {
				EXPECT_GE(trn[base + i], trn[base + i - 1]);
			}
		}
	}
	// Verify crisp white highlights stay bright (192 -> 240) and blackened steel stays dark (175 -> 254)
	EXPECT_EQ(trn[192], 240U);
	EXPECT_EQ(trn[175], 254U);

	// Main silver/mid-plate & blade (PAL16_GRAY 240..254) maps monotonically into crimson steel (PAL16_BEIGE 160..175)
	for (int i = 0; i < 15; ++i) {
		EXPECT_GE(trn[240 + i], 160U);
		EXPECT_LE(trn[240 + i], 175U);
		if (i > 0) {
			EXPECT_GE(trn[240 + i], trn[240 + i - 1]);
		}
	}

	// Deep crimson accents: PAL8_* -> PAL8_RED (136..143), PAL16_BLUE/ORANGE/RED -> PAL16_RED (224..239)
	for (int base : { 128, 136, 144, 152 }) {
		for (int i = 0; i < 8; ++i) {
			EXPECT_GE(trn[base + i], 136U);
			EXPECT_LE(trn[base + i], 143U);
			if (i > 0) {
				EXPECT_GE(trn[base + i], trn[base + i - 1]);
			}
		}
	}
	for (int base : { 176, 208, 224 }) {
		for (int i = 0; i < 16; ++i) {
			EXPECT_GE(trn[base + i], 224U);
			EXPECT_LE(trn[base + i], 239U);
			if (i > 0) {
				EXPECT_GE(trn[base + i], trn[base + i - 1]);
			}
		}
	}
}

} // namespace
} // namespace devilution
