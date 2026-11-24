#include "engine/trn.hpp"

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
			entry.headHeight = (tier == 2) ? 12 : 9;
			entry.isHeavyTier = (tier == 2);

			auto &body = entry.body;
			for (int i = 0; i < 256; ++i) {
				body[static_cast<size_t>(i)] = static_cast<uint8_t>(i);
			}

			// Verified against real Rogue CL2 frames & towndata/town.pal:
			// - 0..127 (shadow/system/tileset) and 255 stay 100% identity.
			// - Bare skin (160..166, 209..212, 199..202) stays 100% identity.
			// - Body TRN maps shared dark-crimson indices (167..173) at MATCHING luminance
			//   into Royal Steel-Blue (183..189), eliminating all glowing yellow blotches on
			//   boots, calves, gauntlets, hip scabbards, and inner-thigh shadows.
			// - Head TRN starts from Body TRN and remaps hair/ponytail indices (167..173,
			//   left-edge shadow 218..223, and Heavy ponytail 224..239) into one consistent
			//   dirty/honey blonde ramp (194..196 -> 203..206, zero olive 197..202) across
			//   all 3 armor tiers with zero blue hair stripe.
			if (tier == 2) {
				// Heavy Plate (rha) Body: Royal Steel-Blue plate (preserving gleaming silver
				// speculars PAL16_GRAY+0..4), burnished gold trim, steel-blue scabbard/cloth.
				for (int i = 5; i < 14; ++i) {
					body[PAL16_GRAY + i] = static_cast<uint8_t>(PAL16_BLUE + i - 1);
				}
				body[198] = 194;
				body[199] = 195;
				body[200] = 196;
				body[201] = 196;
				for (int i = 6; i < 14; ++i) {
					body[PAL16_BEIGE + i] = static_cast<uint8_t>(PAL16_BLUE + i);
				}
				for (int i = 6; i < 16; ++i) {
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
				head[216] = 195;
				head[217] = 196;
				head[218] = 196;
				head[219] = 203;
				head[220] = 203;
				head[221] = 204;
				head[222] = 205;
				head[223] = 206;
			} else if (tier == 1) {
				// Medium Armor (rma) Body: matching-luminance Royal Steel-Blue on crimson
				// gauntlets/boots/thigh-edges (167..173), sapphire cloth/skirt/shield, cool steel chainmail.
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
				for (int i = 6; i < 16; ++i) {
					const int step = (i - 2 < 5) ? 5 : (i - 2);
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
				head[167] = 194;
				head[168] = 194;
				head[169] = 195;
				head[170] = 195;
				head[171] = 196;
				head[172] = 203;
				head[173] = 204;
				head[218] = 196;
				head[219] = 196;
				head[220] = 203;
				head[221] = 204;
				head[222] = 205;
				head[223] = 206;
				head[237] = 203;
			} else {
				// Light Armor (rla, tier 0) Body: matching-luminance Royal Steel-Blue on crimson
				// bracers/boots/quiver/thigh-edges (167..173), sapphire bodice/loincloth/boots.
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
				head[167] = 194;
				head[168] = 194;
				head[169] = 195;
				head[170] = 195;
				head[171] = 196;
				head[172] = 203;
				head[173] = 204;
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

std::optional<SplitClassTRN> GetSplitClassTRN(Player &player, bool isDeath)
{
	if (player._pClass != HeroClass::Barbarian || isDeath) {
		return std::nullopt;
	}
	const int armorTier = (player._pgfxnum >> 4) & 0x3;
	return BuildSlayerSplitTRN(armorTier);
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
