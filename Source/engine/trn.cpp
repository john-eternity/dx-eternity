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
 * @brief Constructs the dedicated 256-byte palette translation table (.trn) for the
 * Female Vanguard (HeroClass::Barbarian), recoloring all Rogue hair, leather, cloth,
 * and metal ramps (PAL16_ORANGE, PAL8_ORANGE, PAL16_YELLOW, PAL8_YELLOW, PAL16_RED,
 * PAL8_RED, PAL16_BLUE, PAL8_BLUE, and PAL16_GRAY) into a glossy dark Obsidian
 * color scheme while keeping PAL16_BEIGE untouched so her skin retains its natural
 * human flesh tone.
 */
std::array<uint8_t, 256> BuildVanguardTRN()
{
	std::array<uint8_t, 256> trn {};
	for (int i = 0; i < 256; ++i) {
		trn[i] = static_cast<uint8_t>(i);
	}

	// NOTE: PAL16_BEIGE (160..175) is the Rogue's skin tone ramp (face, shoulders,
	// arms, and legs) and is intentionally left untouched so her skin is never grey.

	// Plate, Chainmail & Dark Corset Steel (PAL16_GRAY 240..254) -> Shiny Black / Polished Obsidian:
	// Rogue plate armor uses i=1..5 for specular hotspots and i=6..13 for the armor plates,
	// while light/medium armor uses i=8..14 for the dark bodice and boots.
	// Keep bright specular glints at i=0..4, grade i=5..13 smoothly across +8..+14 so every
	// armor plate and bodice fold stays distinct, and drop i=14 to pure pitch black (index 0).
	static constexpr uint8_t kObsidianPlate[15] = {
		PAL16_GRAY + 1,
		PAL16_GRAY + 2,
		PAL16_GRAY + 4,
		PAL16_GRAY + 6,
		PAL16_GRAY + 7,
		PAL16_GRAY + 8,
		PAL16_GRAY + 9,
		PAL16_GRAY + 10,
		PAL16_GRAY + 11,
		PAL16_GRAY + 12,
		PAL16_GRAY + 12,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		PAL16_GRAY + 14,
		0,
	};
	for (int i = 0; i < 15; ++i) {
		trn[PAL16_GRAY + i] = kObsidianPlate[i];
	}

	// Hair & Orange Leather (PAL16_ORANGE 208..223 & PAL8_ORANGE 152..159) -> Jet-Black Obsidian:
	// In the Rogue .cl2 sprites, orange leather and hair live in i=6..15. Grade i=5..12 across
	// +8..+14 so hair and leather retain 3D shading and drop i=13..15 to pure black (0).
	static constexpr uint8_t kObsidianHair16[16] = {
		PAL16_GRAY + 6,
		PAL16_GRAY + 6,
		PAL16_GRAY + 7,
		PAL16_GRAY + 7,
		PAL16_GRAY + 8,
		PAL16_GRAY + 8,
		PAL16_GRAY + 9,
		PAL16_GRAY + 10,
		PAL16_GRAY + 11,
		PAL16_GRAY + 12,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		PAL16_GRAY + 14,
		0,
		0,
		0,
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_ORANGE + i] = kObsidianHair16[i];
	}
	static constexpr uint8_t kObsidianHair8[8] = {
		PAL16_GRAY + 7,
		PAL16_GRAY + 9,
		PAL16_GRAY + 10,
		PAL16_GRAY + 12,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		0,
		0,
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_ORANGE + j] = kObsidianHair8[j];
	}

	// Armor Trim, Buckles & Accents (PAL16_YELLOW 192..207 & PAL8_YELLOW 144..151) -> Glossy Obsidian Trim:
	// Slightly brighter specular curve across i=4..12 so buckles, straps, and pauldrons stand out
	// cleanly against the darker tunic and bodice.
	static constexpr uint8_t kObsidianTrim16[16] = {
		PAL16_GRAY + 3,
		PAL16_GRAY + 4,
		PAL16_GRAY + 5,
		PAL16_GRAY + 6,
		PAL16_GRAY + 6,
		PAL16_GRAY + 7,
		PAL16_GRAY + 8,
		PAL16_GRAY + 9,
		PAL16_GRAY + 10,
		PAL16_GRAY + 11,
		PAL16_GRAY + 12,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		PAL16_GRAY + 14,
		0,
		0,
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_YELLOW + i] = kObsidianTrim16[i];
	}
	static constexpr uint8_t kObsidianTrim8[8] = {
		PAL16_GRAY + 4,
		PAL16_GRAY + 6,
		PAL16_GRAY + 8,
		PAL16_GRAY + 10,
		PAL16_GRAY + 12,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		0,
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_YELLOW + j] = kObsidianTrim8[j];
	}

	// Tunic, Bodice & Boot Cuffs (PAL16_RED 224..239 & PAL8_RED 136..143) -> Deep Volcanic Obsidian:
	// In the Rogue .cl2 sprites, red cloth and boot trim use i=6..15. Step smoothly from +8 at i=6
	// down to +14 at i=12..13 and pure black (0) at i=14..15 so the outfit never flattens into 1 grey.
	static constexpr uint8_t kObsidianTunic16[16] = {
		PAL16_GRAY + 5,
		PAL16_GRAY + 6,
		PAL16_GRAY + 6,
		PAL16_GRAY + 7,
		PAL16_GRAY + 7,
		PAL16_GRAY + 7,
		PAL16_GRAY + 8,
		PAL16_GRAY + 9,
		PAL16_GRAY + 10,
		PAL16_GRAY + 11,
		PAL16_GRAY + 12,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		PAL16_GRAY + 14,
		0,
		0,
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_RED + i] = kObsidianTunic16[i];
	}
	static constexpr uint8_t kObsidianTunic8[8] = {
		PAL16_GRAY + 7,
		PAL16_GRAY + 8,
		PAL16_GRAY + 10,
		PAL16_GRAY + 11,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		0,
		0,
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_RED + j] = kObsidianTunic8[j];
	}

	// Blue-Tinted Metal / Shield / Weapon Highlights (PAL16_BLUE 176..191 & PAL8_BLUE 128..135) -> Shiny Obsidian Glass
	for (int i = 0; i < 15; ++i) {
		trn[PAL16_BLUE + i] = kObsidianPlate[i];
	}
	trn[PAL16_BLUE + 15] = 0;
	static constexpr uint8_t kObsidianBlue8[8] = {
		PAL16_GRAY + 2,
		PAL16_GRAY + 5,
		PAL16_GRAY + 8,
		PAL16_GRAY + 10,
		PAL16_GRAY + 12,
		PAL16_GRAY + 13,
		PAL16_GRAY + 14,
		0,
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_BLUE + j] = kObsidianBlue8[j];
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
	case HeroClass::Barbarian:
		if (LoadOptionalFileInMem("plrgfx\\vanguard.trn", &trn[0], 256)
		    || LoadOptionalFileInMem("plrgfx\\barbarian.trn", &trn[0], 256)) {
			return trn;
		}
		return BuildVanguardTRN();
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
