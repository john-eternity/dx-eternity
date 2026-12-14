#include <gtest/gtest.h>

#include "engine/trn.hpp"
#include "levels/gendung.h"
#include "monstdat.h"
#include "utils/language.h"

namespace devilution {
namespace {

TEST(D8MonsterVariantsTest, CryptReaperIsDeathKnightAndHellBloodKnightUntouched)
{
	const std::string prevForceLocale = forceLocale;
	forceLocale = "en";
	EXPECT_EQ(GetDungeonMonsterVariantName(DTYPE_CRYPT, MT_REAPER), "Death Knight");
	forceLocale = "pl";
	EXPECT_EQ(GetDungeonMonsterVariantName(DTYPE_CRYPT, MT_REAPER), "Rycerz Śmierci");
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

	// Primary obsidian armor (PAL16_GRAY 240..254 -> PAL16_GRAY +3) & charred under-plate (PAL16_BEIGE 160..175 -> PAL16_GRAY +5)
	// map monotonically into dark PAL16_GRAY (243..254, zero white)
	for (int i = 0; i < 15; ++i) {
		EXPECT_GE(trn[240 + i], 243U);
		EXPECT_LE(trn[240 + i], 254U);
		if (i > 0) {
			EXPECT_GE(trn[240 + i], trn[240 + i - 1]);
		}
	}
	for (int i = 0; i < 16; ++i) {
		EXPECT_GE(trn[160 + i], 245U);
		EXPECT_LE(trn[160 + i], 254U);
		if (i > 0) {
			EXPECT_GE(trn[160 + i], trn[160 + i - 1]);
		}
	}

	// Molten amber-ember core/trim (PAL16_YELLOW 192..207 -> PAL16_ORANGE +1, 209..223, zero white)
	for (int i = 0; i < 16; ++i) {
		EXPECT_GE(trn[192 + i], 209U);
		EXPECT_LE(trn[192 + i], 223U);
		if (i > 0) {
			EXPECT_GE(trn[192 + i], trn[192 + i - 1]);
		}
	}

	// Blood-ember accents & explosion: PAL8_* -> PAL8_RED +1 (137..143), PAL16_BLUE/ORANGE/RED -> PAL16_RED (225..239)
	for (int base : { 128, 136, 144, 152 }) {
		for (int i = 0; i < 8; ++i) {
			EXPECT_GE(trn[base + i], 137U);
			EXPECT_LE(trn[base + i], 143U);
			if (i > 0) {
				EXPECT_GE(trn[base + i], trn[base + i - 1]);
			}
		}
	}
	for (int base : { 176, 208, 224 }) {
		for (int i = 0; i < 16; ++i) {
			EXPECT_GE(trn[base + i], 225U);
			EXPECT_LE(trn[base + i], 239U);
			if (i > 0) {
				EXPECT_GE(trn[base + i], trn[base + i - 1]);
			}
		}
	}
}

} // namespace
} // namespace devilution
