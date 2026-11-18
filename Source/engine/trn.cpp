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

/**
 * @brief Table 1 — Heavy Plate Armor (rh*, ITYPE_HARMOR):
 * On Heavy Plate, her legs and arms are 100% enclosed in metal armor; the ONLY skin
 * is her face under the helmet visor (PAL16_ORANGE + 0..4).
 * - Helmet Visor Face Skin: Keep 160-164 (PAL16_BEIGE + 0..4) at identity, and map
 *   208-212 (PAL16_ORANGE + 0..4, 5 shades) to PAL16_BEIGE + 0..4 (160..164).
 * - Black Loose Hair on Plate Back: Map 213-223 (PAL16_ORANGE + 5..15), 152-159 (PAL8_ORANGE),
 *   and 165-175 (PAL16_BEIGE + 5..15) to deep charcoal/black (PAL16_GRAY + 11..14 and 0).
 * - Gold Plate Trim & Spikes: Keep ALL of PAL16_YELLOW (192-207) and PAL8_YELLOW (144-151)
 *   at IDENTITY (trn[i] = i) so her Heavy Plate shoulder spikes and trim are Metallic Gold!
 * - Obsidian Black Plate Armor: Map PAL16_RED (224-239), PAL8_RED (136-143), PAL16_BLUE (176-191),
 *   PAL8_BLUE (128-135), and PAL16_GRAY (240-254) to dark obsidian steel (PAL16_GRAY + 5..14).
 */
std::array<uint8_t, 256> BuildVanguardPlateTRN()
{
	std::array<uint8_t, 256> trn {};
	for (int i = 0; i < 256; ++i) {
		trn[i] = static_cast<uint8_t>(i);
	}

	// 1. Helmet Visor Face Skin & Black Loose Hair:
	// Keep PAL16_BEIGE + 0..4 (160..164) at identity; map +5..15 (165..175) to deep charcoal/black.
	for (int i = 5; i < 16; ++i) {
		int step = 11 + ((i - 5) * 4) / 10; // 11..15
		trn[PAL16_BEIGE + i] = static_cast<uint8_t>((step >= 15) ? 0 : (PAL16_GRAY + step));
	}

	// Map PAL16_ORANGE + 0..4 (208..212) to warm skin (160..164) for the 5-shade helmet visor face;
	// map PAL16_ORANGE + 5..15 (213..223) and PAL8_ORANGE (152..159) to deep charcoal/black for the ponytail.
	for (int i = 0; i < 5; ++i) {
		trn[PAL16_ORANGE + i] = static_cast<uint8_t>(PAL16_BEIGE + i);
	}
	for (int i = 5; i < 16; ++i) {
		int step = 11 + ((i - 5) * 4) / 10; // 11..15
		trn[PAL16_ORANGE + i] = static_cast<uint8_t>((step >= 15) ? 0 : (PAL16_GRAY + step));
	}
	for (int j = 0; j < 8; ++j) {
		int step = 11 + (j * 4) / 7; // 11..15
		trn[PAL8_ORANGE + j] = static_cast<uint8_t>((step >= 15) ? 0 : (PAL16_GRAY + step));
	}

	// 2. Gold Plate Trim & Spikes:
	// PAL16_YELLOW (192..207) and PAL8_YELLOW (144..151) remain at 100% IDENTITY (trn[i] = i).

	// 3. Obsidian Black Plate Armor & Cloth Trim (PAL16_RED, PAL8_RED, PAL16_BLUE, PAL8_BLUE, PAL16_GRAY):
	for (int i = 0; i < 16; ++i) {
		int redStep = 9 + (i * 5) / 15; // PAL16_GRAY + 9..14
		trn[PAL16_RED + i] = static_cast<uint8_t>(PAL16_GRAY + redStep);

		int blueStep = 5 + (i * 9) / 15; // PAL16_GRAY + 5..14
		trn[PAL16_BLUE + i] = static_cast<uint8_t>(PAL16_GRAY + blueStep);
	}
	for (int j = 0; j < 8; ++j) {
		int redStep = 9 + (j * 5) / 7; // PAL16_GRAY + 9..14
		trn[PAL8_RED + j] = static_cast<uint8_t>(PAL16_GRAY + redStep);

		int blueStep = 5 + (j * 9) / 7; // PAL16_GRAY + 5..14
		trn[PAL8_BLUE + j] = static_cast<uint8_t>(PAL16_GRAY + blueStep);
	}
	for (int i = 0; i < 15; ++i) {
		int grayStep = 5 + (i * 9) / 14; // PAL16_GRAY + 5..14 (never 255 white)
		trn[PAL16_GRAY + i] = static_cast<uint8_t>(PAL16_GRAY + grayStep);
	}

	trn[0] = 0;
	trn[255] = 255;
	return trn;
}

/**
 * @brief Table 2 — Default/Light & Mail Armor (rl* / rm*, ITYPE_HARMOR not equipped):
 * - Shared Skin/Leather/Hair Ramps: Keep ALL of 160-175 (PAL16_BEIGE), 208-223 (PAL16_ORANGE),
 *   and 152-159 (PAL8_ORANGE) at 100% IDENTITY (trn[i] = i) so her face, arms, and thighs have
 *   100% natural skin and her boots/straps/hair have natural dark leather with zero bleed!
 * - Gold Trim, Buckles & Spikes: Keep ALL of PAL16_YELLOW (192-207) and PAL8_YELLOW (144-151)
 *   at 100% IDENTITY (trn[i] = i) so her shoulder pauldron spikes, buckles, and trim are Metallic Gold!
 * - Obsidian Black Armor & Cloth Trim:
 *   * PAL16_RED (224..239) and PAL8_RED (136..143) -> PAL16_GRAY + 9..14 (deep charcoal/black cloth & trim).
 *   * PAL16_BLUE (176..191) and PAL8_BLUE (128..135) -> PAL16_GRAY + 6..13 (dark obsidian steel speculars).
 *   * PAL16_GRAY (240..254) -> PAL16_GRAY + 4..14 (dark obsidian steel, keeping 250-254 dark shadow outlines intact).
 */
std::array<uint8_t, 256> BuildVanguardLightMailTRN()
{
	std::array<uint8_t, 256> trn {};
	for (int i = 0; i < 256; ++i) {
		trn[i] = static_cast<uint8_t>(i);
	}

	// 1. Shared Skin/Leather/Hair Ramps (PAL16_BEIGE 160..175, PAL16_ORANGE 208..223, PAL8_ORANGE 152..159):
	// Kept at 100% IDENTITY (trn[i] = i).

	// 2. Gold Trim, Buckles & Spikes (PAL16_YELLOW 192..207, PAL8_YELLOW 144..151):
	// Kept at 100% IDENTITY (trn[i] = i).

	// 3. Obsidian Black Armor & Cloth Trim:
	// PAL16_RED (224..239) & PAL8_RED (136..143) -> PAL16_GRAY + 9..14
	for (int i = 0; i < 16; ++i) {
		int step = 9 + (i * 5) / 15; // 9..14
		trn[PAL16_RED + i] = static_cast<uint8_t>(PAL16_GRAY + step);
	}
	for (int j = 0; j < 8; ++j) {
		int step = 9 + (j * 5) / 7; // 9..14
		trn[PAL8_RED + j] = static_cast<uint8_t>(PAL16_GRAY + step);
	}

	// PAL16_BLUE (176..191) & PAL8_BLUE (128..135) -> PAL16_GRAY + 6..13
	for (int i = 0; i < 16; ++i) {
		int step = 6 + (i * 7) / 15; // 6..13
		trn[PAL16_BLUE + i] = static_cast<uint8_t>(PAL16_GRAY + step);
	}
	for (int j = 0; j < 8; ++j) {
		int step = 6 + (j * 7) / 7; // 6..13
		trn[PAL8_BLUE + j] = static_cast<uint8_t>(PAL16_GRAY + step);
	}

	// PAL16_GRAY (240..254) -> PAL16_GRAY + 4..14 (preserving dark shadow outlines 250..254)
	for (int i = 0; i < 15; ++i) {
		int step = 4 + (i * 10) / 14; // 4..14 (never 255 white)
		trn[PAL16_GRAY + i] = static_cast<uint8_t>(PAL16_GRAY + step);
	}

	trn[0] = 0;
	trn[255] = 255;
	return trn;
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
		if (LoadOptionalFileInMem("plrgfx\\vanguard.trn", &trn[0], 256)
		    || LoadOptionalFileInMem("plrgfx\\barbarian.trn", &trn[0], 256)) {
			return trn;
		}
		const bool isHeavyPlate = (player.InvBody[INVLOC_CHEST]._itype == ItemType::HeavyArmor && player.InvBody[INVLOC_CHEST]._iStatFlag)
		    || ((player._pgfxnum >> 4) == 2);
		return isHeavyPlate ? BuildVanguardPlateTRN() : BuildVanguardLightMailTRN();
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
