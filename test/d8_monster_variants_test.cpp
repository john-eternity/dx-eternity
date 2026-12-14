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

	// White/silver Kingsguard plate & shield ramps (PAL16_BEIGE 160..175, PAL16_YELLOW 192..207, PAL16_GRAY 240..254)
	// map monotonically into PAL16_GRAY (240..254)
	for (int base : { 160, 192, 240 }) {
		const int len = (base == 240) ? 15 : 16;
		for (int i = 0; i < len; ++i) {
			EXPECT_GE(trn[base + i], 240U);
			EXPECT_LE(trn[base + i], 254U);
			if (i > 0) {
				EXPECT_GE(trn[base + i], trn[base + i - 1]);
			}
		}
	}

	// Subtle royal blue accent ramps: PAL8_* -> PAL8_BLUE (128..135), PAL16_BLUE/ORANGE/RED -> PAL16_BLUE (176..191)
	for (int base : { 128, 136, 144, 152 }) {
		for (int i = 0; i < 8; ++i) {
			EXPECT_GE(trn[base + i], 128U);
			EXPECT_LE(trn[base + i], 135U);
			if (i > 0) {
				EXPECT_GE(trn[base + i], trn[base + i - 1]);
			}
		}
	}
	for (int base : { 176, 208, 224 }) {
		for (int i = 0; i < 16; ++i) {
			EXPECT_GE(trn[base + i], 176U);
			EXPECT_LE(trn[base + i], 191U);
			if (i > 0) {
				EXPECT_GE(trn[base + i], trn[base + i - 1]);
			}
		}
	}
}

} // namespace
} // namespace devilution
