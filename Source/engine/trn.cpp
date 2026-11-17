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
 * is her face under the helmet visor (PAL16_ORANGE + 0..2).
 * - Skin: Keep PAL16_BEIGE + 0..4 (160..164) at identity, and map ONLY the 3 brightest
 *   helmet-face indices PAL16_ORANGE + 0..2 (208..210) to PAL16_BEIGE + 0..2 (160..162).
 *   Never map PAL16_ORANGE + 3..15, PAL8_ORANGE, or PAL16_YELLOW to skin.
 * - Hair: Map PAL16_ORANGE + 3..15 (211..223), PAL8_ORANGE (152..159), PAL16_BEIGE + 5..15 (165..175),
 *   PAL16_RED (224..239), and PAL8_RED (136..143) to deep charcoal/black (PAL16_GRAY + 11..14 and 0)
 *   so her Plate ponytail is 100% uniform black/charcoal with zero peach stripes.
 * - Metal Armor & Shoulder Spikes: Map ALL of PAL16_YELLOW (192..207), PAL8_YELLOW (144..151),
 *   PAL16_BLUE (176..191), PAL8_BLUE (128..135), and PAL16_GRAY (240..254) across PAL16_GRAY + 2..14
 *   so her shoulder spikes and plate armor are 100% metallic steel/obsidian with zero peach spikes.
 */
std::array<uint8_t, 256> BuildVanguardPlateTRN()
{
	std::array<uint8_t, 256> trn {};
	for (int i = 0; i < 256; ++i) {
		trn[i] = static_cast<uint8_t>(i);
	}

	// 1. PAL16_BEIGE (160..175): Keep +0..+4 at identity for skin; map +5..+15 to deep charcoal/black for hair/trim.
	static constexpr uint8_t kPlateBeige16[16] = {
		PAL16_BEIGE + 0, // 160: Skin highlight (identity)
		PAL16_BEIGE + 1, // 161: Skin light (identity)
		PAL16_BEIGE + 2, // 162: Skin mid-light (identity)
		PAL16_BEIGE + 3, // 163: Skin mid (identity)
		PAL16_BEIGE + 4, // 164: Skin mid-shade (identity)
		PAL16_GRAY + 11, // 165: #3d3d3d (Dark charcoal)
		PAL16_GRAY + 12, // 166: #2e2e2e (Deep obsidian)
		PAL16_GRAY + 12, // 167: #2e2e2e (Deep obsidian)
		PAL16_GRAY + 13, // 168: #1e1e1e (Very dark obsidian)
		PAL16_GRAY + 13, // 169: #1e1e1e (Very dark obsidian)
		PAL16_GRAY + 14, // 170: #111111 (Near-black)
		PAL16_GRAY + 14, // 171: #111111 (Near-black)
		PAL16_GRAY + 14, // 172: #111111 (Near-black)
		0,               // 173: #000000 (Pure black)
		0,               // 174: #000000 (Pure black)
		0,               // 175: #000000 (Pure black)
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_BEIGE + i] = kPlateBeige16[i];
	}

	// 2. PAL16_ORANGE (208..223) & PAL8_ORANGE (152..159):
	// Map +0..+4 (208..212) to warm skin (160..164) for the 5-shade helmet visor face.
	// Map +5..+15 (213..223) and all of PAL8_ORANGE (152..159) to deep charcoal/black for the ponytail!
	for (int i = 0; i < 5; ++i) {
		trn[PAL16_ORANGE + i] = static_cast<uint8_t>(PAL16_BEIGE + i);
	}
	for (int i = 5; i < 16; ++i) {
		int step = 11 + ((i - 5) * 4) / 10; // 11..15
		trn[PAL16_ORANGE + i] = static_cast<uint8_t>((step >= 15) ? 0 : (PAL16_GRAY + step));
	}
	static constexpr uint8_t kPlateOrange8[8] = {
		PAL16_GRAY + 11, // 152 -> #3d3d3d
		PAL16_GRAY + 12, // 153 -> #2e2e2e
		PAL16_GRAY + 12, // 154 -> #2e2e2e
		PAL16_GRAY + 13, // 155 -> #1e1e1e
		PAL16_GRAY + 14, // 156 -> #111111
		PAL16_GRAY + 14, // 157 -> #111111
		0,               // 158 -> #000000
		0,               // 159 -> #000000
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_ORANGE + j] = kPlateOrange8[j];
	}

	// 3. PAL16_RED (224..239) & PAL8_RED (136..143) -> Deep Charcoal/Black (Upper Ponytail & Trim):
	static constexpr uint8_t kPlateRed16[16] = {
		PAL16_GRAY + 11, // 224 -> #3d3d3d
		PAL16_GRAY + 11, // 225 -> #3d3d3d
		PAL16_GRAY + 11, // 226 -> #3d3d3d
		PAL16_GRAY + 12, // 227 -> #2e2e2e
		PAL16_GRAY + 12, // 228 -> #2e2e2e
		PAL16_GRAY + 12, // 229 -> #2e2e2e
		PAL16_GRAY + 13, // 230 -> #1e1e1e
		PAL16_GRAY + 13, // 231 -> #1e1e1e
		PAL16_GRAY + 13, // 232 -> #1e1e1e
		PAL16_GRAY + 14, // 233 -> #111111
		PAL16_GRAY + 14, // 234 -> #111111
		PAL16_GRAY + 14, // 235 -> #111111
		PAL16_GRAY + 14, // 236 -> #111111
		0,               // 237 -> #000000
		0,               // 238 -> #000000
		0,               // 239 -> #000000
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_RED + i] = kPlateRed16[i];
	}
	static constexpr uint8_t kPlateRed8[8] = {
		PAL16_GRAY + 11,
		PAL16_GRAY + 12,
		PAL16_GRAY + 12,
		PAL16_GRAY + 13,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		PAL16_GRAY + 14,
		0,
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_RED + j] = kPlateRed8[j];
	}

	// 4. Metal Armor & Shoulder Spikes (PAL16_GRAY, PAL16_YELLOW, PAL8_YELLOW, PAL16_BLUE, PAL8_BLUE):
	// Map 100% across metallic dark-steel/obsidian (PAL16_GRAY + 2..14) with zero skin mapping!
	static constexpr uint8_t kMetallicObsidian15[15] = {
		PAL16_GRAY + 2,  // +0 -> #cccccc (Specular glint)
		PAL16_GRAY + 3,  // +1 -> #b8b8b8
		PAL16_GRAY + 4,  // +2 -> #a3a3a3
		PAL16_GRAY + 5,  // +3 -> #949494
		PAL16_GRAY + 6,  // +4 -> #858585
		PAL16_GRAY + 7,  // +5 -> #737373
		PAL16_GRAY + 8,  // +6 -> #666666
		PAL16_GRAY + 9,  // +7 -> #595959
		PAL16_GRAY + 10, // +8 -> #4c4c4c
		PAL16_GRAY + 11, // +9 -> #3d3d3d
		PAL16_GRAY + 12, // +10 -> #2e2e2e
		PAL16_GRAY + 13, // +11 -> #1e1e1e
		PAL16_GRAY + 13, // +12 -> #1e1e1e
		PAL16_GRAY + 14, // +13 -> #111111
		0,               // +14 -> #000000 (Deepest outline)
	};
	for (int i = 0; i < 15; ++i) {
		trn[PAL16_GRAY + i] = kMetallicObsidian15[i];
		trn[PAL16_BLUE + i] = kMetallicObsidian15[i];
	}
	trn[PAL16_BLUE + 15] = 0;

	static constexpr uint8_t kMetallicSpikes16[16] = {
		PAL16_GRAY + 2,  // 192 -> #cccccc (Metallic shoulder spike highlight)
		PAL16_GRAY + 3,  // 193 -> #b8b8b8
		PAL16_GRAY + 4,  // 194 -> #a3a3a3
		PAL16_GRAY + 5,  // 195 -> #949494
		PAL16_GRAY + 6,  // 196 -> #858585
		PAL16_GRAY + 7,  // 197 -> #737373
		PAL16_GRAY + 8,  // 198 -> #666666
		PAL16_GRAY + 9,  // 199 -> #595959
		PAL16_GRAY + 10, // 200 -> #4c4c4c
		PAL16_GRAY + 11, // 201 -> #3d3d3d
		PAL16_GRAY + 12, // 202 -> #2e2e2e
		PAL16_GRAY + 12, // 203 -> #2e2e2e
		PAL16_GRAY + 13, // 204 -> #1e1e1e
		PAL16_GRAY + 14, // 205 -> #111111
		PAL16_GRAY + 14, // 206 -> #111111
		0,               // 207 -> #000000
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_YELLOW + i] = kMetallicSpikes16[i];
	}

	static constexpr uint8_t kMetallic8[8] = {
		PAL16_GRAY + 3,
		PAL16_GRAY + 5,
		PAL16_GRAY + 7,
		PAL16_GRAY + 9,
		PAL16_GRAY + 11,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		0,
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_YELLOW + j] = kMetallic8[j];
		trn[PAL8_BLUE + j] = kMetallic8[j];
	}

	return trn;
}

/**
 * @brief Table 2 — Default/Light & Mail Armor (rl* / rm*, ITYPE_HARMOR not equipped):
 * - Skin: Keep PAL16_BEIGE + 0..6 (160..166) at identity for her warm skin/face.
 * - Dark Hair, Boots, Bracers & Shield Leather: Map PAL16_BEIGE + 7..15 (167..175)
 *   to dark charcoal / pitch black (PAL16_GRAY + 11..14 and 0).
 * - Metal Shoulder Spikes & Chainmail: Map ALL of PAL16_YELLOW (192..207), PAL8_YELLOW (144..151),
 *   PAL16_BLUE (176..191), PAL8_BLUE (128..135), and PAL16_GRAY (240..254) across PAL16_GRAY + 2..14
 *   (never mapping PAL16_YELLOW to skin).
 * - Black Hair & Dark Outfit: Map ALL of PAL16_ORANGE (208..223), PAL8_ORANGE (152..159),
 *   PAL16_RED (224..239), and PAL8_RED (136..143) to deep charcoal/black (PAL16_GRAY + 10..14 and 0).
 */
std::array<uint8_t, 256> BuildVanguardLightMailTRN()
{
	std::array<uint8_t, 256> trn {};
	for (int i = 0; i < 256; ++i) {
		trn[i] = static_cast<uint8_t>(i);
	}

	// 1. Skin (PAL16_BEIGE + 0..6 = 160..166) & Dark Hair/Boots/Bracers/Shield (PAL16_BEIGE + 7..15 = 167..175):
	for (int i = 0; i < 7; ++i) {
		trn[PAL16_BEIGE + i] = static_cast<uint8_t>(PAL16_BEIGE + i);
	}
	for (int i = 7; i < 16; ++i) {
		int step = 11 + ((i - 7) * 4) / 8; // 11..15
		trn[PAL16_BEIGE + i] = static_cast<uint8_t>((step >= 15) ? 0 : (PAL16_GRAY + step));
	}

	// 2. Metal Shoulder Spikes, Chainmail & Corset Steel (PAL16_GRAY, PAL16_YELLOW, PAL8_YELLOW, PAL16_BLUE, PAL8_BLUE):
	// Map 100% across PAL16_GRAY + 2..14 (never mapping PAL16_YELLOW to skin so Mail shoulder spikes are metallic steel!).
	static constexpr uint8_t kMetallicObsidian15[15] = {
		PAL16_GRAY + 2,  // +0 -> #cccccc
		PAL16_GRAY + 3,  // +1 -> #b8b8b8
		PAL16_GRAY + 4,  // +2 -> #a3a3a3
		PAL16_GRAY + 5,  // +3 -> #949494
		PAL16_GRAY + 6,  // +4 -> #858585
		PAL16_GRAY + 7,  // +5 -> #737373
		PAL16_GRAY + 8,  // +6 -> #666666
		PAL16_GRAY + 9,  // +7 -> #595959
		PAL16_GRAY + 10, // +8 -> #4c4c4c
		PAL16_GRAY + 11, // +9 -> #3d3d3d
		PAL16_GRAY + 12, // +10 -> #2e2e2e
		PAL16_GRAY + 13, // +11 -> #1e1e1e
		PAL16_GRAY + 13, // +12 -> #1e1e1e
		PAL16_GRAY + 14, // +13 -> #111111
		0,               // +14 -> #000000
	};
	for (int i = 0; i < 15; ++i) {
		trn[PAL16_GRAY + i] = kMetallicObsidian15[i];
		trn[PAL16_BLUE + i] = kMetallicObsidian15[i];
	}
	trn[PAL16_BLUE + 15] = 0;

	static constexpr uint8_t kMetallicSpikes16[16] = {
		PAL16_GRAY + 2,  // 192 -> #cccccc (Metallic shoulder spike highlight)
		PAL16_GRAY + 3,  // 193 -> #b8b8b8
		PAL16_GRAY + 4,  // 194 -> #a3a3a3
		PAL16_GRAY + 5,  // 195 -> #949494
		PAL16_GRAY + 6,  // 196 -> #858585
		PAL16_GRAY + 7,  // 197 -> #737373
		PAL16_GRAY + 8,  // 198 -> #666666
		PAL16_GRAY + 9,  // 199 -> #595959
		PAL16_GRAY + 10, // 200 -> #4c4c4c
		PAL16_GRAY + 11, // 201 -> #3d3d3d
		PAL16_GRAY + 12, // 202 -> #2e2e2e
		PAL16_GRAY + 12, // 203 -> #2e2e2e
		PAL16_GRAY + 13, // 204 -> #1e1e1e
		PAL16_GRAY + 14, // 205 -> #111111
		PAL16_GRAY + 14, // 206 -> #111111
		0,               // 207 -> #000000
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_YELLOW + i] = kMetallicSpikes16[i];
	}

	static constexpr uint8_t kMetallic8[8] = {
		PAL16_GRAY + 3,
		PAL16_GRAY + 5,
		PAL16_GRAY + 7,
		PAL16_GRAY + 9,
		PAL16_GRAY + 11,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		0,
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_YELLOW + j] = kMetallic8[j];
		trn[PAL8_BLUE + j] = kMetallic8[j];
	}

	// 3. Black Hair & Dark Outfit (PAL16_ORANGE 208..223, PAL8_ORANGE 152..159, PAL16_RED 224..239, PAL8_RED 136..143):
	// Map ALL of PAL16_ORANGE, PAL8_ORANGE, PAL16_RED, and PAL8_RED to deep charcoal/black (PAL16_GRAY + 10..14 and 0).
	static constexpr uint8_t kBlackHairAndOutfit16[16] = {
		PAL16_GRAY + 10, // +0 -> #4c4c4c
		PAL16_GRAY + 10, // +1 -> #4c4c4c
		PAL16_GRAY + 11, // +2 -> #3d3d3d
		PAL16_GRAY + 11, // +3 -> #3d3d3d
		PAL16_GRAY + 11, // +4 -> #3d3d3d
		PAL16_GRAY + 12, // +5 -> #2e2e2e
		PAL16_GRAY + 12, // +6 -> #2e2e2e
		PAL16_GRAY + 12, // +7 -> #2e2e2e
		PAL16_GRAY + 13, // +8 -> #1e1e1e
		PAL16_GRAY + 13, // +9 -> #1e1e1e
		PAL16_GRAY + 13, // +10 -> #1e1e1e
		PAL16_GRAY + 14, // +11 -> #111111
		PAL16_GRAY + 14, // +12 -> #111111
		PAL16_GRAY + 14, // +13 -> #111111
		0,               // +14 -> #000000
		0,               // +15 -> #000000
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_ORANGE + i] = kBlackHairAndOutfit16[i];
		trn[PAL16_RED + i] = kBlackHairAndOutfit16[i];
	}

	static constexpr uint8_t kBlackHairAndOutfit8[8] = {
		PAL16_GRAY + 10,
		PAL16_GRAY + 11,
		PAL16_GRAY + 12,
		PAL16_GRAY + 12,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		PAL16_GRAY + 14,
		0,
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_ORANGE + j] = kBlackHairAndOutfit8[j];
		trn[PAL8_RED + j] = kBlackHairAndOutfit8[j];
	}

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
