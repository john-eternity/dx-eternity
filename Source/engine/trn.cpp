#include "engine/trn.hpp"

#include <algorithm>
#include <cstdint>
#include <unordered_map>

#include <fmt/format.h>

#ifdef _DEBUG
#include "debug.h"
#endif
#include "engine/load_file.hpp"
#include "engine/palette.h"
#include "lighting.h"

namespace devilution {

namespace {

const SplitClassTRN &BuildSlayerSplitTRN(int armorTier)
{
	static const std::array<SplitClassTRN, 3> Tables = []() {
		std::array<SplitClassTRN, 3> tables {};
		for (int tier = 0; tier < 3; ++tier) {
			auto &entry = tables[static_cast<size_t>(tier)];
			entry.headHeight = (tier == 2) ? 12 : 10;
			entry.armorTier = tier;
			entry.isHeavyTier = (tier == 2);
			entry.isDeath = false;

			auto &body = entry.body;
			for (int i = 0; i < 256; ++i) {
				body[static_cast<size_t>(i)] = static_cast<uint8_t>(i);
			}

			// Verified against all 283 Rogue CL2 sheets & towndata/town.pal:
			// - 0..127 (shadow/system/tileset) and 255 stay 100% identity in base tables
			//   (Heavy internal shin 0s -> 254 and Light/Medium pink seams 164..166/212
			//   are disambiguated spatially in ClxApplySlayerTrans).
			// - Body TRN maps crimson/orange armor ramps into Royal Steel-Blue (180..191).
			// - Head TRN maps hair/ponytail ramps into dirty/honey blonde (193..196 -> 203..206,
			//   skipping olive 197..202) while preserving Medium's original dark-iron circlet (247..253).
			if (tier == 2) {
				// Heavy Plate (rha) Body: Royal Steel-Blue plate (preserving gleaming silver
				// speculars PAL16_GRAY+0..4 and solid black 254), burnished gold trim, warm
				// golden-peach visor (160..165 -> 208..212/199), steel-blue scabbard/cloth.
				for (int i = 5; i < 14; ++i) {
					body[PAL16_GRAY + i] = static_cast<uint8_t>(PAL16_BLUE + i - 1);
				}
				body[198] = 194;
				body[199] = 195;
				body[200] = 196;
				body[201] = 196;
				body[160] = 208;
				body[161] = 209;
				body[162] = 210;
				body[163] = 211;
				body[164] = 212;
				body[165] = 199;
				for (int i = 6; i < 14; ++i) {
					body[PAL16_BEIGE + i] = static_cast<uint8_t>(PAL16_BLUE + i);
				}
				for (int i = 5; i < 16; ++i) {
					body[PAL16_ORANGE + i] = static_cast<uint8_t>(PAL16_BLUE + i);
				}
				for (int i = 0; i < 16; ++i) {
					body[PAL16_RED + i] = static_cast<uint8_t>(PAL16_BLUE + i);
				}
				for (int i = 0; i < 8; ++i) {
					body[PAL8_RED + i] = static_cast<uint8_t>(PAL16_BLUE + 6 + i);
					body[PAL8_ORANGE + i] = static_cast<uint8_t>(PAL16_BLUE + 6 + i);
				}

				entry.head = body;
				auto &head = entry.head;
				constexpr std::array<uint8_t, 16> kRedToBlonde = {
					193, 194, 194, 194, 194, 194, 195, 195,
					196, 203, 203, 204, 204, 205, 206, 206
				};
				constexpr std::array<uint8_t, 8> kPal8RedToBlonde = {
					194, 194, 195, 195, 196, 203, 204, 206
				};
				constexpr std::array<uint8_t, 8> kPal8OrgToBlonde = {
					194, 194, 195, 196, 203, 204, 205, 206
				};
				for (int i = 0; i < 16; ++i) {
					head[PAL16_RED + i] = kRedToBlonde[static_cast<size_t>(i)];
				}
				for (int i = 0; i < 8; ++i) {
					head[PAL8_RED + i] = kPal8RedToBlonde[static_cast<size_t>(i)];
					head[PAL8_ORANGE + i] = kPal8OrgToBlonde[static_cast<size_t>(i)];
				}
				head[166] = 194;
				head[167] = 194;
				head[168] = 195;
				head[169] = 195;
				head[170] = 196;
				head[171] = 203;
				head[172] = 204;
				head[173] = 205;
				head[214] = 194;
				head[215] = 195;
				head[216] = 195;
				head[217] = 196;
				head[218] = 196;
				head[219] = 203;
				head[220] = 203;
				head[221] = 204;
				head[222] = 205;
				head[223] = 206;
			} else if (tier == 1) {
				// Medium Armor (rma) Body: Royal Steel-Blue cloth/tabard/boots/chainmail.
				body[166] = 182;
				for (int i = 7; i < 14; ++i) {
					body[PAL16_BEIGE + i] = static_cast<uint8_t>(PAL16_BLUE + i);
				}
				for (int i = 0; i < 16; ++i) {
					const int step = (i - 2 < 4) ? 4 : (i - 2);
					body[PAL16_RED + i] = static_cast<uint8_t>(PAL16_BLUE + step);
				}
				for (int i = 0; i < 8; ++i) {
					body[PAL8_RED + i] = static_cast<uint8_t>(PAL16_BLUE + 5 + i);
				}
				for (int i = 5; i < 16; ++i) {
					const int step = (i - 2 < 4) ? 4 : (i - 2);
					body[PAL16_ORANGE + i] = static_cast<uint8_t>(PAL16_BLUE + step);
				}
				for (int i = 3; i < 8; ++i) {
					const int step = (6 + (i - 3) * 2 > 14) ? 14 : (6 + (i - 3) * 2);
					body[PAL8_ORANGE + i] = static_cast<uint8_t>(PAL16_BLUE + step);
				}
				for (int i = 7; i < 14; ++i) {
					body[PAL16_GRAY + i] = static_cast<uint8_t>(PAL16_BLUE + i - 1);
				}

				entry.head = body;
				auto &head = entry.head;
				// Preserve Medium Armor's original neutral dark-iron headband/circlet (247..253).
				for (int g = 247; g <= 253; ++g) {
					head[static_cast<size_t>(g)] = static_cast<uint8_t>(g);
				}
				head[166] = 194;
				head[167] = 194;
				head[168] = 194;
				head[169] = 195;
				head[170] = 195;
				head[171] = 196;
				head[172] = 203;
				head[173] = 204;
				head[214] = 194;
				head[215] = 195;
				head[216] = 195;
				head[217] = 196;
				head[218] = 196;
				head[219] = 196;
				head[220] = 203;
				head[221] = 204;
				head[222] = 205;
				head[223] = 206;
				head[236] = 203;
				head[237] = 203;
			} else {
				// Light Armor (rla, tier 0) Body: Royal Steel-Blue bodice/loincloth/boots
				// (shoulder pads are mapped spatially to Burnished Gold in ClxApplySlayerTrans).
				body[166] = 182;
				for (int i = 7; i < 14; ++i) {
					body[PAL16_BEIGE + i] = static_cast<uint8_t>(PAL16_BLUE + i);
				}
				for (int i = 5; i < 16; ++i) {
					const int step = (i - 2 < 4) ? 4 : (i - 2);
					body[PAL16_ORANGE + i] = static_cast<uint8_t>(PAL16_BLUE + step);
				}
				for (int i = 3; i < 8; ++i) {
					const int step = (5 + (i - 3) * 2 > 14) ? 14 : (5 + (i - 3) * 2);
					body[PAL8_ORANGE + i] = static_cast<uint8_t>(PAL16_BLUE + step);
				}
				for (int i = 0; i < 16; ++i) {
					const int step = (i - 2 < 4) ? 4 : (i - 2);
					body[PAL16_RED + i] = static_cast<uint8_t>(PAL16_BLUE + step);
				}
				for (int i = 0; i < 8; ++i) {
					body[PAL8_RED + i] = static_cast<uint8_t>(PAL16_BLUE + 5 + i);
				}

				entry.head = body;
				auto &head = entry.head;
				head[166] = 194;
				head[167] = 194;
				head[168] = 194;
				head[169] = 195;
				head[170] = 195;
				head[171] = 196;
				head[172] = 203;
				head[173] = 204;
				head[214] = 194;
				head[215] = 195;
				head[216] = 195;
				head[217] = 196;
				head[218] = 196;
				head[219] = 196;
				head[220] = 203;
				head[221] = 204;
				head[222] = 205;
				head[223] = 206;
				head[236] = 203;
				head[237] = 204;
			}

			body[0] = 0;
			body[255] = 255;
			entry.head[0] = 0;
			entry.head[255] = 255;
		}
		return tables;
	}();

	const int clampedTier = (armorTier < 0) ? 0 : (armorTier > 2 ? 2 : armorTier);
	return Tables[static_cast<size_t>(clampedTier)];
}

} // namespace

uint8_t *GetInfravisionTRN()
{
	return InfravisionTable.data();
}

uint8_t *GetStoneTRN()
{
	return StoneTable.data();
}

uint8_t *GetPauseTRN()
{
	return PauseTable.data();
}

const uint8_t *GetSlayerLightTRN(int lightIndex)
{
	static const std::array<std::array<uint8_t, 256>, NumLightingLevels> Tables = []() {
		std::array<std::array<uint8_t, 256>, NumLightingLevels> tables {};
		constexpr std::array<uint8_t, 18> kRampSteps = {
			16, 16, 16, 16, 16, 16, 16, 16, 8, 8, 8, 8, 16, 16, 16, 16, 16, 16
		};
		for (size_t shade = 0; shade < NumLightingLevels - 1; ++shade) {
			auto &tbl = tables[shade];
			uint8_t colorIndex = 0;
			for (uint8_t steps : kRampSteps) {
				const uint8_t shading = static_cast<uint8_t>((shade * steps) / 16U);
				const uint8_t shadeStart = colorIndex;
				const uint8_t shadeEnd = static_cast<uint8_t>(shadeStart + steps - 1);
				for (uint8_t step = 0; step < steps; ++step) {
					if (colorIndex == 0) {
						tbl[colorIndex++] = 0;
						continue;
					}
					int color = shadeStart + step + shading;
					if (color > shadeEnd || color == 255)
						color = 0;
					tbl[colorIndex++] = static_cast<uint8_t>(color);
				}
			}
		}

		// Prevent dungeon lighting from shifting pale skin (160..165, 208..212, 152) into
		// saturated crimson-pink (166..173) or neon orange (214..222), and prevent honey
		// blonde hair / gold pauldrons (192..196) from shifting into olive-green (197..202).
		constexpr std::array<uint8_t, 13> kSkinBeigeChain = {
			160, 161, 162, 163, 199, 200, 201, 202, 203, 204, 205, 206, 0
		};
		constexpr std::array<uint8_t, 14> kSkinPeachChain = {
			208, 209, 210, 211, 212, 199, 200, 201, 202, 203, 204, 205, 206, 0
		};
		constexpr std::array<uint8_t, 11> kGoldChain = {
			192, 193, 194, 195, 196, 203, 204, 205, 206, 207, 0
		};

		for (int shade = 1; shade < static_cast<int>(NumLightingLevels) - 1; ++shade) {
			auto &tbl = tables[static_cast<size_t>(shade)];
			constexpr std::array<int, 6> kBeigeStarts = { 0, 1, 2, 3, 4, 4 };
			for (int k = 0; k < 6; ++k) {
				const int pos = std::min<int>(static_cast<int>(kSkinBeigeChain.size()) - 1, kBeigeStarts[static_cast<size_t>(k)] + (shade * 9) / 14);
				tbl[static_cast<size_t>(160 + k)] = kSkinBeigeChain[static_cast<size_t>(pos)];
			}
			for (int k = 0; k < 5; ++k) {
				const int pos = std::min<int>(static_cast<int>(kSkinPeachChain.size()) - 1, k + (shade * 9) / 14);
				tbl[static_cast<size_t>(208 + k)] = kSkinPeachChain[static_cast<size_t>(pos)];
			}
			const int p152 = std::min<int>(static_cast<int>(kSkinPeachChain.size()) - 1, 1 + (shade * 9) / 14);
			tbl[152] = kSkinPeachChain[static_cast<size_t>(p152)];
			for (int k = 0; k < 5; ++k) {
				const int pos = std::min<int>(static_cast<int>(kGoldChain.size()) - 1, k + (shade * 7) / 14);
				tbl[static_cast<size_t>(192 + k)] = kGoldChain[static_cast<size_t>(pos)];
			}
		}
		return tables;
	}();

	const int clamped = (lightIndex < 0) ? 0 : (lightIndex >= static_cast<int>(NumLightingLevels) ? static_cast<int>(NumLightingLevels) - 1 : lightIndex);
	return Tables[static_cast<size_t>(clamped)].data();
}

std::optional<SplitClassTRN> GetSplitClassTRN(Player &player, bool isDeath)
{
	if (player._pClass != HeroClass::Barbarian) {
		return std::nullopt;
	}
	const int armorTier = (player._pgfxnum >> 4) & 0x3;
	SplitClassTRN out = BuildSlayerSplitTRN(armorTier);
	out.isDeath = isDeath;
	return out;
}

std::optional<std::array<uint8_t, 256>> GetClassTRN(Player &player)
{
	std::array<uint8_t, 256> trn;
	const char *path;

	switch (player._pClass) {
	case HeroClass::Warrior:
		path = "plrgfx\\warrior.trn";
		break;
	case HeroClass::Rogue:
		path = "plrgfx\\rogue.trn";
		break;
	case HeroClass::Sorcerer:
		path = "plrgfx\\sorcerer.trn";
		break;
	case HeroClass::Monk:
		path = "plrgfx\\monk.trn";
		break;
	case HeroClass::Bard:
		path = "plrgfx\\bard.trn";
		break;
	case HeroClass::Barbarian: {
		const int armorTier = (player._pgfxnum >> 4) & 0x3;
		const auto &split = BuildSlayerSplitTRN(armorTier);
		return (armorTier == 2) ? split.head : split.body;
	}
	}

#ifdef _DEBUG
	if (!debugTRN.empty()) {
		path = debugTRN.c_str();
	}
#endif
	if (LoadOptionalFileInMem(path, &trn[0], 256)) {
		return trn;
	}
	return std::nullopt;
}

} // namespace devilution
