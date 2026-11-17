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
 * and metal ramps into a glossy dark Obsidian & Pitch-Black color scheme while
 * preserving natural warm human skin tones across all 3 armor tiers.
 */
std::array<uint8_t, 256> BuildVanguardTRN()
{
	std::array<uint8_t, 256> trn {};
	for (int i = 0; i < 256; ++i) {
		trn[i] = static_cast<uint8_t>(i);
	}

	// 1. PAL16_BEIGE (160..175) — Extended Warm Skin (+0..+8) & Deep Black Hair/Trim (+9..+15):
	// - Keep +0..+8 (160..168) as natural warm skin tones so Default/Mail faces and shaded limb
	//   contours stay warm skin-colored instead of turning grey.
	// - Map +9..+15 (169..175) to deep charcoal/black for dark hair and leather trim.
	static constexpr uint8_t kBeigeSkinAndBlackGinger[16] = {
		PAL16_BEIGE + 0, // 160: Skin highlight (identity)
		PAL16_BEIGE + 1, // 161: Skin light (identity)
		PAL16_BEIGE + 2, // 162: Skin mid-light (identity)
		PAL16_BEIGE + 3, // 163: Skin mid (identity)
		PAL16_BEIGE + 4, // 164: Skin mid-shade (identity)
		PAL16_BEIGE + 2, // 165: Warm skin mid-tone for Default/Mail face & limb shading
		PAL16_BEIGE + 3, // 166: Warm skin mid-tone for Default/Mail face & limb shading
		PAL16_BEIGE + 4, // 167: Warm skin shaded contour
		PAL16_BEIGE + 4, // 168: Warm skin deep contour
		PAL16_GRAY + 11, // 169: #3d3d3d (Dark charcoal highlight)
		PAL16_GRAY + 12, // 170: #2e2e2e (Deep obsidian)
		PAL16_GRAY + 13, // 171: #1e1e1e (Very dark obsidian)
		PAL16_GRAY + 13, // 172: #1e1e1e (Very dark obsidian)
		PAL16_GRAY + 14, // 173: #111111 (Near-black)
		PAL16_GRAY + 14, // 174: #111111 (Near-black)
		0,               // 175: #000000 (Pure black outline)
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_BEIGE + i] = kBeigeSkinAndBlackGinger[i];
	}

	// 2. Plate, Chainmail & Dark Corset Steel (PAL16_GRAY 240..254) -> Smooth Dark-Steel / Obsidian Gradient:
	// Avoid crushing mid/dark steps to #000000; reserve pure black only for the final step (i=14)
	// so chestplates, mail, and corsets retain 3D relief.
	static constexpr uint8_t kObsidianPlate[15] = {
		PAL16_GRAY + 1,  // 240 -> #dedede (Specular glint)
		PAL16_GRAY + 2,  // 241 -> #cccccc
		PAL16_GRAY + 4,  // 242 -> #a3a3a3
		PAL16_GRAY + 5,  // 243 -> #949494
		PAL16_GRAY + 6,  // 244 -> #858585
		PAL16_GRAY + 7,  // 245 -> #737373
		PAL16_GRAY + 8,  // 246 -> #666666
		PAL16_GRAY + 9,  // 247 -> #595959
		PAL16_GRAY + 10, // 248 -> #4c4c4c
		PAL16_GRAY + 11, // 249 -> #3d3d3d
		PAL16_GRAY + 12, // 250 -> #2e2e2e
		PAL16_GRAY + 13, // 251 -> #1e1e1e
		PAL16_GRAY + 13, // 252 -> #1e1e1e
		PAL16_GRAY + 14, // 253 -> #111111
		0,               // 254 -> #000000 (Deepest outline)
	};
	for (int i = 0; i < 15; ++i) {
		trn[PAL16_GRAY + i] = kObsidianPlate[i];
	}

	// 3. Warm Peach Skin (+0..+7) + Deep Black Hair & Leather (+8..+15) (PAL16_ORANGE 208..223 & PAL8_ORANGE 152..159):
	// - Map +0..+7 (208..215) to warm human skin (PAL16_BEIGE + 0..4) so faces and shaded skin
	//   across Default, Mail, and Heavy Plate stay warm skin-colored.
	// - Map +8..+15 (216..223) to deep charcoal/black (+11..+14 and 0) for hair and leather.
	static constexpr uint8_t kOrangeSkinAndBlackHair16[16] = {
		PAL16_BEIGE + 0, // 208 -> warm skin highlight
		PAL16_BEIGE + 1, // 209 -> warm skin light
		PAL16_BEIGE + 1, // 210 -> warm skin light
		PAL16_BEIGE + 2, // 211 -> warm skin mid-light
		PAL16_BEIGE + 2, // 212 -> warm skin mid-light
		PAL16_BEIGE + 3, // 213 -> warm skin mid
		PAL16_BEIGE + 3, // 214 -> warm skin mid
		PAL16_BEIGE + 4, // 215 -> warm skin shaded
		PAL16_GRAY + 11, // 216 -> #3d3d3d (Dark charcoal hair/leather)
		PAL16_GRAY + 12, // 217 -> #2e2e2e (Deep obsidian hair/leather)
		PAL16_GRAY + 13, // 218 -> #1e1e1e (Very dark obsidian hair/leather)
		PAL16_GRAY + 13, // 219 -> #1e1e1e
		PAL16_GRAY + 14, // 220 -> #111111 (Near-black hair)
		PAL16_GRAY + 14, // 221 -> #111111 (Near-black hair)
		0,               // 222 -> #000000 (Pure black hair shadow)
		0,               // 223 -> #000000 (Pure black hair shadow)
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_ORANGE + i] = kOrangeSkinAndBlackHair16[i];
	}
	static constexpr uint8_t kOrangeSkinAndBlackHair8[8] = {
		PAL16_BEIGE + 1, // 152 -> warm skin light
		PAL16_BEIGE + 2, // 153 -> warm skin mid-light
		PAL16_BEIGE + 3, // 154 -> warm skin mid
		PAL16_BEIGE + 4, // 155 -> warm skin shaded
		PAL16_GRAY + 11, // 156 -> dark charcoal
		PAL16_GRAY + 13, // 157 -> very dark obsidian
		PAL16_GRAY + 14, // 158 -> near-black
		0,               // 159 -> pure black
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_ORANGE + j] = kOrangeSkinAndBlackHair8[j];
	}

	// 4. Armor Trim, Buckles & Accents (PAL16_YELLOW 192..207 & PAL8_YELLOW 144..151) -> Smooth Obsidian Trim:
	static constexpr uint8_t kObsidianTrim16[16] = {
		PAL16_BEIGE + 0, // 192 -> warm skin highlight
		PAL16_BEIGE + 1, // 193 -> warm skin light
		PAL16_BEIGE + 2, // 194 -> warm skin mid-light
		PAL16_BEIGE + 3, // 195 -> warm skin mid
		PAL16_BEIGE + 4, // 196 -> warm skin shaded
		PAL16_GRAY + 6,  // 197 -> #858585
		PAL16_GRAY + 7,  // 198 -> #737373
		PAL16_GRAY + 8,  // 199 -> #666666
		PAL16_GRAY + 9,  // 200 -> #595959
		PAL16_GRAY + 10, // 201 -> #4c4c4c
		PAL16_GRAY + 11, // 202 -> #3d3d3d
		PAL16_GRAY + 12, // 203 -> #2e2e2e
		PAL16_GRAY + 13, // 204 -> #1e1e1e
		PAL16_GRAY + 14, // 205 -> #111111
		PAL16_GRAY + 14, // 206 -> #111111
		0,               // 207 -> #000000
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_YELLOW + i] = kObsidianTrim16[i];
	}
	static constexpr uint8_t kObsidianTrim8[8] = {
		PAL16_GRAY + 5,
		PAL16_GRAY + 7,
		PAL16_GRAY + 8,
		PAL16_GRAY + 10,
		PAL16_GRAY + 11,
		PAL16_GRAY + 12,
		PAL16_GRAY + 14,
		0,
	};
	for (int j = 0; j < 8; ++j) {
		trn[PAL8_YELLOW + j] = kObsidianTrim8[j];
	}

	// 5. Upper Plate Hair, Tunic, Bodice & Boot Cuffs (PAL16_RED 224..239 & PAL8_RED 136..143) -> Deep Charcoal/Black:
	// Darkened across +10..+14 and 0 so the upper half of Plate hair (which uses PAL16_RED) seamlessly
	// matches the lower half of her hair instead of appearing light grey on top and black on bottom,
	// while keeping subtle 3D charcoal shading on her bodice/corset (only i=14..15 hit pure black 0).
	static constexpr uint8_t kObsidianTunic16[16] = {
		PAL16_GRAY + 10, // 224 -> #4c4c4c
		PAL16_GRAY + 10, // 225 -> #4c4c4c
		PAL16_GRAY + 11, // 226 -> #3d3d3d
		PAL16_GRAY + 11, // 227 -> #3d3d3d
		PAL16_GRAY + 11, // 228 -> #3d3d3d
		PAL16_GRAY + 12, // 229 -> #2e2e2e
		PAL16_GRAY + 12, // 230 -> #2e2e2e
		PAL16_GRAY + 12, // 231 -> #2e2e2e
		PAL16_GRAY + 13, // 232 -> #1e1e1e
		PAL16_GRAY + 13, // 233 -> #1e1e1e
		PAL16_GRAY + 13, // 234 -> #1e1e1e
		PAL16_GRAY + 14, // 235 -> #111111
		PAL16_GRAY + 14, // 236 -> #111111
		PAL16_GRAY + 14, // 237 -> #111111
		0,               // 238 -> #000000
		0,               // 239 -> #000000
	};
	for (int i = 0; i < 16; ++i) {
		trn[PAL16_RED + i] = kObsidianTunic16[i];
	}
	static constexpr uint8_t kObsidianTunic8[8] = {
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
		trn[PAL8_RED + j] = kObsidianTunic8[j];
	}

	// 6. Blue-Tinted Metal / Shield / Weapon Highlights (PAL16_BLUE 176..191 & PAL8_BLUE 128..135) -> Smooth Obsidian Steel
	for (int i = 0; i < 15; ++i) {
		trn[PAL16_BLUE + i] = kObsidianPlate[i];
	}
	trn[PAL16_BLUE + 15] = 0;
	static constexpr uint8_t kObsidianBlue8[8] = {
		PAL16_GRAY + 2,
		PAL16_GRAY + 5,
		PAL16_GRAY + 7,
		PAL16_GRAY + 9,
		PAL16_GRAY + 11,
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
