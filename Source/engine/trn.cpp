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
#include "init.h"
#include "lighting.h"
#include "utils/language.h"

namespace devilution {

namespace {

struct RampTarget {
	uint8_t base;
	uint8_t size;
	int8_t shift;
};

struct MonsterRampSpec {
	RampTarget pal8Blue;
	RampTarget pal8Red;
	RampTarget pal8Yellow;
	RampTarget pal8Orange;
	RampTarget pal16Beige;
	RampTarget pal16Blue;
	RampTarget pal16Yellow;
	RampTarget pal16Orange;
	RampTarget pal16Red;
	RampTarget pal16Gray;
};

struct DungeonMonsterVariantEntry {
	dungeon_type dungeonType;
	_monster_id monsterId;
	const char *nameEn;
	const char *namePl;
	MonsterRampSpec ramps;
};

constexpr RampTarget Ramp8(uint8_t base, int8_t shift = 0) noexcept
{
	return { base, 8, shift };
}

constexpr RampTarget Ramp16(uint8_t base, int8_t shift = 0) noexcept
{
	return { base, 16, shift };
}

void ApplyRampMapping(std::array<uint8_t, 256> &trn, uint8_t srcBase, uint8_t srcSize, RampTarget dst)
{
	const int dstMax = (dst.base == PAL16_GRAY) ? 14 : (static_cast<int>(dst.size) - 1);
	for (uint8_t step = 0; step < srcSize; ++step) {
		int mapped = 0;
		if (srcSize == dst.size) {
			mapped = static_cast<int>(step) + static_cast<int>(dst.shift);
		} else if (srcSize == 8 && dst.size == 16) {
			mapped = static_cast<int>(step) * 2 + static_cast<int>(dst.shift);
		} else {
			mapped = static_cast<int>(step) / 2 + static_cast<int>(dst.shift);
		}
		mapped = std::clamp(mapped, 0, dstMax);
		trn[static_cast<size_t>(srcBase) + step] = static_cast<uint8_t>(dst.base + mapped);
	}
}

std::array<uint8_t, 256> BuildDungeonMonsterTRN(const MonsterRampSpec &spec)
{
	std::array<uint8_t, 256> trn {};
	for (size_t i = 0; i < 256; ++i) {
		trn[i] = static_cast<uint8_t>(i);
	}

	// Keep 0..127 (transparent/black and level-specific tileset colors) strictly identity.
	// Remap global sprite ramps 128..254 monotonically within valid LightTables ramp blocks.
	ApplyRampMapping(trn, PAL8_BLUE, 8, spec.pal8Blue);
	ApplyRampMapping(trn, PAL8_RED, 8, spec.pal8Red);
	ApplyRampMapping(trn, PAL8_YELLOW, 8, spec.pal8Yellow);
	ApplyRampMapping(trn, PAL8_ORANGE, 8, spec.pal8Orange);
	ApplyRampMapping(trn, PAL16_BEIGE, 16, spec.pal16Beige);
	ApplyRampMapping(trn, PAL16_BLUE, 16, spec.pal16Blue);
	ApplyRampMapping(trn, PAL16_YELLOW, 16, spec.pal16Yellow);
	ApplyRampMapping(trn, PAL16_ORANGE, 16, spec.pal16Orange);
	ApplyRampMapping(trn, PAL16_RED, 16, spec.pal16Red);
	ApplyRampMapping(trn, PAL16_GRAY, 16, spec.pal16Gray);

	// Preserve transparency/outline index 0 and match InitMonsterTRN's 255 -> 0 rule.
	trn[0] = 0;
	trn[255] = 0;
	return trn;
}

// D8: Client-side visual (.trn) and display-name overrides for vanilla Diablo 1 monsters
// spawning in Hive (DTYPE_NEST) and Crypt (DTYPE_CRYPT). Native Hellfire/unused-art monsters
// and unique bosses are intentionally excluded.
constexpr std::array<DungeonMonsterVariantEntry, 18> kDungeonMonsterVariants = { {
	// --- HIVE (DTYPE_NEST, Levels 17-20): bile, chitin, flesh, and acid-green tones ---
	{
	    DTYPE_NEST,
	    MT_UNRAV, // base: sneak\sneak (Illusion Weaver) -> Acid-Green & Sickly Flesh
	    P_("monster", "Acid Stalker"),
	    "Kwasowy Łowca",
	    {
	        Ramp16(PAL16_YELLOW, 2), // PAL8_BLUE
	        Ramp8(PAL8_ORANGE, 0),   // PAL8_RED
	        Ramp8(PAL8_YELLOW, 0),   // PAL8_YELLOW
	        Ramp16(PAL16_BEIGE, 0),  // PAL8_ORANGE
	        Ramp16(PAL16_BEIGE, 0),  // PAL16_BEIGE
	        Ramp16(PAL16_YELLOW, 2), // PAL16_BLUE -> olive/acid-green
	        Ramp16(PAL16_YELLOW, 1), // PAL16_YELLOW
	        Ramp16(PAL16_BEIGE, 1),  // PAL16_ORANGE
	        Ramp16(PAL16_ORANGE, 0), // PAL16_RED
	        Ramp16(PAL16_YELLOW, 2), // PAL16_GRAY -> bile-green hide
	    },
	},
	{
	    DTYPE_NEST,
	    MT_HELLBOAR, // base: rhino\rhino (Obsidian Lord) -> Olive Chitin & Ivory Horn
	    P_("monster", "Chitin Charger"),
	    "Chitynowy Taran",
	    {
	        Ramp16(PAL16_YELLOW, 3), // PAL8_BLUE
	        Ramp8(PAL8_RED, 1),      // PAL8_RED
	        Ramp8(PAL8_YELLOW, 1),   // PAL8_YELLOW
	        Ramp16(PAL16_YELLOW, 2), // PAL8_ORANGE
	        Ramp16(PAL16_YELLOW, 2), // PAL16_BEIGE -> dark bile-chitin
	        Ramp16(PAL16_YELLOW, 3), // PAL16_BLUE
	        Ramp16(PAL16_YELLOW, 1), // PAL16_YELLOW
	        Ramp16(PAL16_YELLOW, 2), // PAL16_ORANGE -> olive chitin
	        Ramp16(PAL16_RED, 1),    // PAL16_RED -> raw hive-flesh accents
	        Ramp16(PAL16_BEIGE, -1), // PAL16_GRAY -> pale ivory tusks/horns
	    },
	},
	{
	    DTYPE_NEST,
	    MT_STINGER, // base: snake\snake (Fire Drake) -> Acid-Bile Scales & Flesh Belly
	    P_("monster", "Bile Viper"),
	    "Żmija Żółciowa",
	    {
	        Ramp8(PAL8_YELLOW, 0),   // PAL8_BLUE
	        Ramp16(PAL16_YELLOW, 1), // PAL8_RED
	        Ramp8(PAL8_YELLOW, 0),   // PAL8_YELLOW
	        Ramp16(PAL16_YELLOW, 1), // PAL8_ORANGE
	        Ramp16(PAL16_BEIGE, 0),  // PAL16_BEIGE -> bruised flesh belly
	        Ramp16(PAL16_YELLOW, 0), // PAL16_BLUE
	        Ramp16(PAL16_YELLOW, 1), // PAL16_YELLOW
	        Ramp16(PAL16_YELLOW, 1), // PAL16_ORANGE -> bile-green scales
	        Ramp16(PAL16_YELLOW, 2), // PAL16_RED -> deep olive scales
	        Ramp16(PAL16_BEIGE, 1),  // PAL16_GRAY
	    },
	},
	{
	    DTYPE_NEST,
	    MT_PSYCHORB, // base: magma\magma (Blood Stone) -> Pale Necrotic Flesh & Bile Glow
	    P_("monster", "Hive Sporeling"),
	    "Zarodnik Roju",
	    {
	        Ramp16(PAL16_YELLOW, 3), // PAL8_BLUE
	        Ramp8(PAL8_YELLOW, 0),   // PAL8_RED
	        Ramp8(PAL8_YELLOW, 0),   // PAL8_YELLOW
	        Ramp16(PAL16_BEIGE, 0),  // PAL8_ORANGE
	        Ramp16(PAL16_BEIGE, -1), // PAL16_BEIGE -> pale spore-flesh
	        Ramp16(PAL16_YELLOW, 3), // PAL16_BLUE -> dark olive crevices
	        Ramp16(PAL16_YELLOW, 0), // PAL16_YELLOW -> bright acid-bile glow
	        Ramp16(PAL16_BEIGE, 0),  // PAL16_ORANGE -> flesh exterior
	        Ramp16(PAL16_YELLOW, 0), // PAL16_RED -> toxic bile fissures
	        Ramp16(PAL16_BEIGE, -1), // PAL16_GRAY -> pale necrotic husk
	    },
	},
	{
	    DTYPE_NEST,
	    MT_HORKSPWN, // base: acid\acid (Lava Maw) -> Raw Hive-Flesh & Crimson Maw
	    P_("monster", "Flesh Maw"),
	    "Krwiopaszczy",
	    {
	        Ramp16(PAL16_YELLOW, 1), // PAL8_BLUE -> bile pustules
	        Ramp8(PAL8_RED, 0),      // PAL8_RED
	        Ramp16(PAL16_BEIGE, 0),  // PAL8_YELLOW -> pale flesh hide
	        Ramp16(PAL16_RED, 1),    // PAL8_ORANGE -> raw crimson veins
	        Ramp16(PAL16_BEIGE, 1),  // PAL16_BEIGE -> fleshy tan-rose
	        Ramp16(PAL16_YELLOW, 1), // PAL16_BLUE -> toxic acid spots
	        Ramp16(PAL16_BEIGE, 0),  // PAL16_YELLOW -> raw hive flesh
	        Ramp16(PAL16_RED, 1),    // PAL16_ORANGE -> flayed crimson flesh
	        Ramp16(PAL16_RED, 0),    // PAL16_RED -> visceral blood-red
	        Ramp16(PAL16_BEIGE, 1),  // PAL16_GRAY
	    },
	},
	{
	    DTYPE_NEST,
	    MT_VENMTAIL, // base: snake\snake (Azure Drake) -> Deep Crimson Chitin & Bone Spines
	    P_("monster", "Venom Fang"),
	    "Jadowity Kieł",
	    {
	        Ramp8(PAL8_ORANGE, 0),   // PAL8_BLUE -> amber venom crest
	        Ramp8(PAL8_RED, 1),      // PAL8_RED
	        Ramp16(PAL16_RED, 1),    // PAL8_YELLOW
	        Ramp16(PAL16_RED, 1),    // PAL8_ORANGE
	        Ramp16(PAL16_GRAY, -1),  // PAL16_BEIGE -> pale bone underbelly
	        Ramp16(PAL16_ORANGE, 0), // PAL16_BLUE -> amber accents
	        Ramp16(PAL16_RED, 1),    // PAL16_YELLOW -> deep crimson chitin
	        Ramp16(PAL16_RED, 1),    // PAL16_ORANGE -> crimson scales
	        Ramp16(PAL16_RED, 2),    // PAL16_RED -> dark oxblood chitin
	        Ramp16(PAL16_GRAY, -1),  // PAL16_GRAY -> bone spines
	    },
	},
	{
	    DTYPE_NEST,
	    MT_NECRMORB, // base: magma\magma (Hell Stone) -> Dark Chitin Husk & Visceral Crimson
	    P_("monster", "Blight Husk"),
	    "Skorupa Zarazy",
	    {
	        Ramp16(PAL16_ORANGE, 3), // PAL8_BLUE -> dark chitin shell
	        Ramp8(PAL8_RED, 0),      // PAL8_RED
	        Ramp8(PAL8_RED, 0),      // PAL8_YELLOW -> crimson glow
	        Ramp16(PAL16_RED, 0),    // PAL8_ORANGE -> crimson core
	        Ramp16(PAL16_ORANGE, 3), // PAL16_BEIGE -> dark umber chitin
	        Ramp16(PAL16_ORANGE, 3), // PAL16_BLUE -> dark chitin
	        Ramp16(PAL16_RED, 0),    // PAL16_YELLOW -> glowing scarlet fissures
	        Ramp16(PAL16_RED, 0),    // PAL16_ORANGE -> visceral crimson veins
	        Ramp16(PAL16_RED, 0),    // PAL16_RED -> bright crimson core
	        Ramp16(PAL16_ORANGE, 3), // PAL16_GRAY -> dark chitin exterior
	    },
	},
	{
	    DTYPE_NEST,
	    MT_LASHWORM, // base: thin\thin (Maelstrom) -> Luminous Bile-Green & Pale Flesh
	    P_("monster", "Hive Wraith"),
	    "Upiór Roju",
	    {
	        Ramp8(PAL8_YELLOW, 0),   // PAL8_BLUE -> luminous bile-green
	        Ramp8(PAL8_YELLOW, 1),   // PAL8_RED
	        Ramp8(PAL8_YELLOW, 0),   // PAL8_YELLOW
	        Ramp8(PAL8_YELLOW, 0),   // PAL8_ORANGE
	        Ramp16(PAL16_BEIGE, -1), // PAL16_BEIGE -> pale tendrils
	        Ramp16(PAL16_YELLOW, 0), // PAL16_BLUE -> acid-bile aura
	        Ramp16(PAL16_YELLOW, 1), // PAL16_YELLOW
	        Ramp16(PAL16_YELLOW, 0), // PAL16_ORANGE -> toxic bile-green
	        Ramp16(PAL16_YELLOW, 1), // PAL16_RED -> olive-acid body
	        Ramp16(PAL16_BEIGE, -1), // PAL16_GRAY -> pale ivory wisps
	    },
	},
	// --- CRYPT (DTYPE_CRYPT, Levels 21-24): spectral, bone, obsidian, and cursed tones ---
	{
	    DTYPE_CRYPT,
	    MT_GRAVEDIG, // base: scav\scav (Bone Gasher) -> Spectral Slate-Blue & Bleached Bone
	    P_("monster", "Tomb Gnawer"),
	    "Grobowy Gryzoń",
	    {
	        Ramp8(PAL8_BLUE, 0),     // PAL8_BLUE
	        Ramp16(PAL16_GRAY, -1),  // PAL8_RED -> pale bone claws/eyes
	        Ramp8(PAL8_BLUE, 0),     // PAL8_YELLOW
	        Ramp8(PAL8_BLUE, 0),     // PAL8_ORANGE
	        Ramp16(PAL16_BLUE, 0),   // PAL16_BEIGE -> spectral slate-blue hide
	        Ramp16(PAL16_BLUE, 0),   // PAL16_BLUE
	        Ramp16(PAL16_BLUE, 1),   // PAL16_YELLOW -> cold blue-slate
	        Ramp16(PAL16_BLUE, 0),   // PAL16_ORANGE -> spectral blue-gray
	        Ramp16(PAL16_GRAY, -1),  // PAL16_RED -> bleached bone highlights
	        Ramp16(PAL16_GRAY, 1),   // PAL16_GRAY -> obsidian-ash shadow
	    },
	},
	{
	    DTYPE_CRYPT,
	    MT_TOMBRAT, // base: skelsd\sklsr (Horror Captain) -> Spectral Frost-Bone & Silver Steel
	    P_("monster", "Crypt Warden"),
	    "Strażnik Krypty",
	    {
	        Ramp8(PAL8_BLUE, 0),     // PAL8_BLUE
	        Ramp16(PAL16_BLUE, -1),  // PAL8_RED -> ghostly frost-bone
	        Ramp16(PAL16_BLUE, -1),  // PAL8_YELLOW
	        Ramp16(PAL16_BLUE, -1),  // PAL8_ORANGE
	        Ramp16(PAL16_GRAY, -1),  // PAL16_BEIGE -> burnished silver shield
	        Ramp16(PAL16_BLUE, 0),   // PAL16_BLUE
	        Ramp16(PAL16_BLUE, -1),  // PAL16_YELLOW -> spectral ice-blue
	        Ramp16(PAL16_BLUE, -1),  // PAL16_ORANGE -> spectral frost-bone
	        Ramp16(PAL16_BLUE, -1),  // PAL16_RED -> luminous ghostly bone
	        Ramp16(PAL16_GRAY, -1),  // PAL16_GRAY -> tarnished silver steel
	    },
	},
	{
	    DTYPE_CRYPT,
	    MT_FIREBAT, // base: bat\bat (Firebat) -> Bleached Bone-Ash & Cursed Ember-Gold
	    P_("monster", "Cinder Wing"),
	    "Skrzydło Popiołu",
	    {
	        Ramp16(PAL16_GRAY, 2),   // PAL8_BLUE -> charcoal wing shadows
	        Ramp8(PAL8_YELLOW, 0),   // PAL8_RED -> cursed ember-gold
	        Ramp16(PAL16_GRAY, -1),  // PAL8_YELLOW
	        Ramp16(PAL16_GRAY, -1),  // PAL8_ORANGE -> pale ash-bone
	        Ramp16(PAL16_GRAY, -1),  // PAL16_BEIGE -> bleached bone-ash
	        Ramp16(PAL16_GRAY, 2),   // PAL16_BLUE -> dark ash
	        Ramp16(PAL16_GRAY, 0),   // PAL16_YELLOW -> pale funerary ash
	        Ramp16(PAL16_GRAY, -1),  // PAL16_ORANGE -> bleached bone wings
	        Ramp16(PAL16_YELLOW, 0), // PAL16_RED -> cursed ember accents
	        Ramp16(PAL16_GRAY, 0),   // PAL16_GRAY
	    },
	},
	{
	    DTYPE_CRYPT,
	    MT_LICH, // base: mage\mage (Counselor) -> Spectral Sapphire Robes & Bone-Silver Trim
	    P_("monster", "Crypt Acolyte"),
	    "Akolita Krypty",
	    {
	        Ramp8(PAL8_BLUE, 0),    // PAL8_BLUE
	        Ramp8(PAL8_BLUE, 0),    // PAL8_RED -> spectral sapphire robes
	        Ramp16(PAL16_GRAY, -1), // PAL8_YELLOW -> bone-silver trim
	        Ramp8(PAL8_BLUE, 0),    // PAL8_ORANGE
	        Ramp16(PAL16_GRAY, -1), // PAL16_BEIGE -> bleached bone trim/staff
	        Ramp16(PAL16_BLUE, 0),  // PAL16_BLUE
	        Ramp16(PAL16_GRAY, -1), // PAL16_YELLOW -> silver funerary trim
	        Ramp16(PAL16_BLUE, 0),  // PAL16_ORANGE -> spectral azure robes
	        Ramp16(PAL16_BLUE, 0),  // PAL16_RED -> spectral sapphire robes
	        Ramp16(PAL16_BLUE, 3),  // PAL16_GRAY -> obsidian-slate hood
	    },
	},
	{
	    DTYPE_CRYPT,
	    MT_CRYPTDMN, // base: magma\magma (Lava Lord) -> Dark Obsidian Stone & Spectral Cyan Core
	    P_("monster", "Obsidian Fiend"),
	    "Obsydianowy Bies",
	    {
	        Ramp16(PAL16_BLUE, -1), // PAL8_BLUE -> spectral cyan core
	        Ramp16(PAL16_BLUE, -1), // PAL8_RED -> cursed cyan fissures
	        Ramp16(PAL16_BLUE, -1), // PAL8_YELLOW -> spectral frost glow
	        Ramp16(PAL16_GRAY, 2),  // PAL8_ORANGE -> dark obsidian stone
	        Ramp16(PAL16_GRAY, 2),  // PAL16_BEIGE -> charcoal-obsidian hide
	        Ramp16(PAL16_BLUE, -1), // PAL16_BLUE -> glowing spectral veins
	        Ramp16(PAL16_BLUE, -1), // PAL16_YELLOW -> icy cyan cracks
	        Ramp16(PAL16_GRAY, 2),  // PAL16_ORANGE -> obsidian stone shell
	        Ramp16(PAL16_BLUE, -1), // PAL16_RED -> spectral cyan lava core
	        Ramp16(PAL16_GRAY, 2),  // PAL16_GRAY -> dark obsidian rock
	    },
	},
	{
	    DTYPE_CRYPT,
	    MT_HELLBAT, // base: bat\bat (Hellbat) -> Midnight Indigo & Cursed Blood-Crimson
	    P_("monster", "Dread Wing"),
	    "Skrzydło Grozy",
	    {
	        Ramp8(PAL8_BLUE, 1),   // PAL8_BLUE
	        Ramp8(PAL8_RED, 0),    // PAL8_RED -> cursed crimson highlights
	        Ramp16(PAL16_BLUE, 2), // PAL8_YELLOW -> midnight indigo
	        Ramp16(PAL16_BLUE, 2), // PAL8_ORANGE -> dark midnight wings
	        Ramp16(PAL16_BLUE, 2), // PAL16_BEIGE -> obsidian-indigo hide
	        Ramp16(PAL16_BLUE, 2), // PAL16_BLUE
	        Ramp16(PAL16_BLUE, 2), // PAL16_YELLOW -> midnight indigo
	        Ramp16(PAL16_BLUE, 2), // PAL16_ORANGE -> dark indigo wings
	        Ramp16(PAL16_RED, 0),  // PAL16_RED -> cursed blood-crimson
	        Ramp16(PAL16_RED, 1),  // PAL16_GRAY -> dark crimson claws/eyes
	    },
	},
	{
	    DTYPE_CRYPT,
	    MT_ARCHLICH, // base: mage\mage (Advocate) -> Bleached Bone-White Robes & Cursed Crimson
	    P_("monster", "Tomb Lich"),
	    "Grobowy Lisz",
	    {
	        Ramp16(PAL16_GRAY, 3),  // PAL8_BLUE -> deep obsidian hood shadow
	        Ramp16(PAL16_GRAY, -2), // PAL8_RED -> pale bone-white vestments
	        Ramp8(PAL8_RED, 0),     // PAL8_YELLOW -> cursed crimson runes
	        Ramp16(PAL16_GRAY, -2), // PAL8_ORANGE -> spectral bone-white
	        Ramp16(PAL16_ORANGE, -1), // PAL16_BEIGE -> cursed tarnished-gold trim
	        Ramp16(PAL16_GRAY, 3),  // PAL16_BLUE -> obsidian hood interior
	        Ramp16(PAL16_RED, 0),   // PAL16_YELLOW -> cursed crimson trim
	        Ramp16(PAL16_GRAY, -2), // PAL16_ORANGE -> bleached bone robes
	        Ramp16(PAL16_GRAY, -2), // PAL16_RED -> ghostly funerary white robes
	        Ramp16(PAL16_GRAY, 2),  // PAL16_GRAY -> obsidian accents
	    },
	},
	{
	    DTYPE_CRYPT,
	    MT_BICLOPS, // base: fat\fat (Flayed One) -> Charred Obsidian & Arterial Crimson
	    P_("monster", "Crypt Butcher"),
	    "Rzeźnik Krypty",
	    {
	        Ramp16(PAL16_RED, 1),   // PAL8_BLUE -> cursed arterial crimson
	        Ramp16(PAL16_GRAY, 1),  // PAL8_RED -> charred obsidian-ash hide
	        Ramp16(PAL16_RED, 0),   // PAL8_YELLOW -> vivid arterial blood
	        Ramp16(PAL16_RED, 1),   // PAL8_ORANGE -> flayed crimson wounds
	        Ramp16(PAL16_GRAY, 1),  // PAL16_BEIGE -> charred obsidian corpse skin
	        Ramp16(PAL16_GRAY, -1), // PAL16_BLUE -> pale bone-steel trim
	        Ramp16(PAL16_RED, 0),   // PAL16_YELLOW -> arterial crimson gashes
	        Ramp16(PAL16_RED, 1),   // PAL16_ORANGE -> flayed crimson flesh
	        Ramp16(PAL16_RED, 2),   // PAL16_RED -> deep oxblood shadow creases
	        Ramp16(PAL16_GRAY, -1), // PAL16_GRAY -> bleached bone horns & spike
	    },
	},
	{
	    DTYPE_CRYPT,
	    MT_FLESTHNG, // base: zombie\zombie (Black Death) -> Spectral Frost-Pallor & Obsidian
	    P_("monster", "Cursed Dead"),
	    "Przeklęty Zmarły",
	    {
	        Ramp8(PAL8_BLUE, 0),    // PAL8_BLUE
	        Ramp8(PAL8_RED, 1),     // PAL8_RED -> cursed blood stains
	        Ramp16(PAL16_BLUE, -1), // PAL8_YELLOW -> pale frost-undead skin
	        Ramp16(PAL16_BLUE, -1), // PAL8_ORANGE -> spectral cyan pallor
	        Ramp16(PAL16_BLUE, -1), // PAL16_BEIGE -> eerie spectral frost-flesh
	        Ramp16(PAL16_BLUE, 0),  // PAL16_BLUE
	        Ramp16(PAL16_BLUE, -1), // PAL16_YELLOW -> frost-pallor flesh
	        Ramp16(PAL16_BLUE, -1), // PAL16_ORANGE -> spectral corpse skin
	        Ramp16(PAL16_RED, 1),   // PAL16_RED -> cursed crimson shroud/wounds
	        Ramp16(PAL16_GRAY, 2),  // PAL16_GRAY -> obsidian burial shroud
	    },
	},
	{
	    DTYPE_CRYPT,
	    MT_REAPER, // base: black\black (Blood Knight) -> Crimson Steel & Blackened Steel Plate with Crisp White Highlights
	    P_("monster", "Royal Knight"),
	    "Królewski Rycerz",
	    {
	        Ramp8(PAL8_RED, 2),     // PAL8_BLUE -> deep crimson accent
	        Ramp8(PAL8_RED, 2),     // PAL8_RED -> deep crimson accent
	        Ramp8(PAL8_RED, 2),     // PAL8_YELLOW -> deep crimson accent
	        Ramp8(PAL8_RED, 2),     // PAL8_ORANGE -> deep crimson accent
	        Ramp16(PAL16_GRAY, 3),  // PAL16_BEIGE -> dark blackened steel under-plate & recesses
	        Ramp16(PAL16_RED, 2),   // PAL16_BLUE -> deep crimson filigree/trim
	        Ramp16(PAL16_GRAY, -6), // PAL16_YELLOW -> crisp white highlights, crest & shield trim
	        Ramp16(PAL16_RED, 2),   // PAL16_ORANGE -> deep crimson accent
	        Ramp16(PAL16_RED, 2),   // PAL16_RED -> deep crimson accent
	        Ramp16(PAL16_BEIGE, 0), // PAL16_GRAY -> metallic crimson steel plate & blade (l5base.pal rose-burgundy steel)
	    },
	},
} };

const std::array<std::array<uint8_t, 256>, kDungeonMonsterVariants.size()> &GetDungeonMonsterVariantTables()
{
	static const std::array<std::array<uint8_t, 256>, kDungeonMonsterVariants.size()> Tables = []() {
		std::array<std::array<uint8_t, 256>, kDungeonMonsterVariants.size()> tables {};
		for (size_t i = 0; i < kDungeonMonsterVariants.size(); ++i) {
			tables[i] = BuildDungeonMonsterTRN(kDungeonMonsterVariants[i].ramps);
		}
		return tables;
	}();
	return Tables;
}

// B8: Procedural charred volcanic obsidian palette for MT_DIABLO on DIFF_TORMENT only.
// Maps crimson/orange body ramps into deep charcoal-obsidian (PAL16_GRAY+3..14) with
// smoked ash-bone horns/claws (PAL16_GRAY+1..14) and subtle smoldering ember eye/aura accents
// so Torment Diablo remains unmistakably dark yet clearly readable against dark L16 stone.
constexpr MonsterRampSpec kTormentDiabloRampSpec = {
	Ramp16(PAL16_GRAY, 3),   // PAL8_BLUE   -> deep slate-obsidian shadow
	Ramp16(PAL16_GRAY, 4),   // PAL8_RED    -> charred volcanic obsidian
	Ramp8(PAL8_ORANGE, 0),   // PAL8_YELLOW -> smoldering amber-ember glow (eyes/cast)
	Ramp16(PAL16_RED, 2),    // PAL8_ORANGE -> deep smoldering crimson ember edge
	Ramp16(PAL16_GRAY, 1),   // PAL16_BEIGE -> smoked ash-bone horns, teeth & claws
	Ramp16(PAL16_GRAY, 3),   // PAL16_BLUE  -> deep obsidian shadow
	Ramp16(PAL16_ORANGE, 1), // PAL16_YELLOW -> smoldering molten ember accents
	Ramp16(PAL16_GRAY, 3),   // PAL16_ORANGE -> smoked obsidian-ash body crests
	Ramp16(PAL16_GRAY, 4),   // PAL16_RED   -> charred volcanic black body (244..254)
	Ramp16(PAL16_GRAY, 2),   // PAL16_GRAY  -> darkened volcanic charcoal
};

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
	const char *path = nullptr;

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
		path = hfmonk_mpq ? "plrgfx\\monk.trn" : "plrgfx\\warrior.trn";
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
	if (path != nullptr && LoadOptionalFileInMem(path, &trn[0], 256)) {
		return trn;
	}
	return std::nullopt;
}

const uint8_t *GetDungeonMonsterVariantTRN(dungeon_type dungeonType, _monster_id monsterId)
{
	if (dungeonType != DTYPE_NEST && dungeonType != DTYPE_CRYPT) {
		return nullptr;
	}
	const auto &tables = GetDungeonMonsterVariantTables();
	for (size_t i = 0; i < kDungeonMonsterVariants.size(); ++i) {
		if (kDungeonMonsterVariants[i].dungeonType == dungeonType && kDungeonMonsterVariants[i].monsterId == monsterId) {
			return tables[i].data();
		}
	}
	return nullptr;
}

string_view GetDungeonMonsterVariantName(dungeon_type dungeonType, _monster_id monsterId)
{
	if (dungeonType != DTYPE_NEST && dungeonType != DTYPE_CRYPT) {
		return {};
	}
	for (const auto &entry : kDungeonMonsterVariants) {
		if (entry.dungeonType == dungeonType && entry.monsterId == monsterId) {
			const string_view translated = pgettext("monster", entry.nameEn);
			if (translated.data() != entry.nameEn) {
				return translated;
			}
			const string_view lang = GetLanguageCode();
			if (lang.size() >= 2 && lang[0] == 'p' && lang[1] == 'l') {
				return entry.namePl;
			}
			return translated;
		}
	}
	return {};
}

const uint8_t *GetTormentDiabloTRN(_monster_id monsterId, _difficulty difficulty)
{
	if (monsterId != MT_DIABLO || difficulty != DIFF_TORMENT) {
		return nullptr;
	}
	static const std::array<uint8_t, 256> Table = BuildDungeonMonsterTRN(kTormentDiabloRampSpec);
	return Table.data();
}

const uint8_t *GetAndarielTRN()
{
	// In-memory 256-byte palette swap for Andariel (MT_SOLBRNR base):
	// venomous acid-green carapace/wings, pallid ash-flesh, and visceral crimson accents.
	static constexpr MonsterRampSpec kAndarielRampSpec = {
		Ramp16(PAL16_YELLOW, 2), // PAL8_BLUE   -> dark acid-olive shadow
		Ramp8(PAL8_RED, 0),      // PAL8_RED    -> blood-crimson markings
		Ramp16(PAL16_YELLOW, 1), // PAL8_YELLOW -> toxic bile-green highlight
		Ramp16(PAL16_YELLOW, 2), // PAL8_ORANGE -> venomous olive-green
		Ramp16(PAL16_GRAY, 0),   // PAL16_BEIGE -> pallid ash-flesh
		Ramp16(PAL16_YELLOW, 2), // PAL16_BLUE  -> venomous acid-green wings/carapace
		Ramp16(PAL16_YELLOW, 1), // PAL16_YELLOW -> luminous venom-green glow
		Ramp16(PAL16_RED, 1),    // PAL16_ORANGE -> deep crimson accents
		Ramp16(PAL16_RED, 0),    // PAL16_RED   -> visceral blood-red
		Ramp16(PAL16_GRAY, 2),   // PAL16_GRAY  -> dark obsidian-iron claws/armor
	};
	static const std::array<uint8_t, 256> Table = BuildDungeonMonsterTRN(kAndarielRampSpec);
	return Table.data();
}

const uint8_t *GetAndarielGreenFireWallTRN()
{
	// In-memory 256-byte green palette remap for Andariel's Acid Firewall flames:
	// remaps warm flame ramps into corrosive bile/olive acid-green ramps.
	static constexpr MonsterRampSpec kAndarielGreenFireWallRampSpec = {
		Ramp16(PAL16_YELLOW, 6), // PAL8_BLUE   -> dark toxic shadow
		Ramp16(PAL16_YELLOW, 5), // PAL8_RED    -> deep venomous olive flame
		Ramp8(PAL8_YELLOW, 0),   // PAL8_YELLOW -> luminous acid-bile core
		Ramp16(PAL16_YELLOW, 4), // PAL8_ORANGE -> bright corrosive green
		Ramp16(PAL16_YELLOW, 4), // PAL16_BEIGE -> sickly acid-green glow
		Ramp16(PAL16_YELLOW, 6), // PAL16_BLUE  -> dark acid shadow
		Ramp16(PAL16_YELLOW, 2), // PAL16_YELLOW -> luminous bile flame core
		Ramp16(PAL16_YELLOW, 3), // PAL16_ORANGE -> corrosive acid flame
		Ramp16(PAL16_YELLOW, 5), // PAL16_RED   -> venomous olive flame body
		Ramp16(PAL16_YELLOW, 4), // PAL16_GRAY  -> toxic green smoke/glow
	};
	static const std::array<uint8_t, 256> Table = BuildDungeonMonsterTRN(kAndarielGreenFireWallRampSpec);
	return Table.data();
}

const uint8_t *GetObsidianBalrogTRN()
{
	// In-memory 256-byte palette swap for Malakor (Crypt 4 Obsidian Balrog guard, MT_BALROG base):
	// DrawMonster renders uniqueMonsterTRN via ClxDrawTRN (direct shade 0, bypassing LightTables),
	// so the +3 Crypt shade falloff is baked directly into the curves below: crisp muted steel/ash
	// rim highlights (PAL16_GRAY+7..+10), dark charcoal-obsidian midtones (PAL16_GRAY+11..+14),
	// and non-zero near-black obsidian shadow creases (PAL16_BLUE+15 = 191, RGB(5,7,12)) so
	// musculature and wing ribs read cleanly without crushing to transparent 0.
	static const std::array<uint8_t, 256> Table = []() {
		std::array<uint8_t, 256> trn {};
		for (size_t i = 0; i < 256; ++i) {
			trn[i] = static_cast<uint8_t>(i);
		}

		// Sentinel offset 15 maps to PAL16_BLUE + 15 (idx 191, RGB(5,7,12), non-zero near-black obsidian).
		constexpr uint8_t kObsidianDeepBlack = PAL16_BLUE + 15;
		constexpr auto mapObsidianOffset = [](uint8_t offset) constexpr noexcept -> uint8_t {
			const uint8_t shaded = static_cast<uint8_t>(offset + 3);
			return (shaded <= 14) ? static_cast<uint8_t>(PAL16_GRAY + shaded) : kObsidianDeepBlack;
		};

		constexpr std::array<uint8_t, 16> kObsidianBodyCurve = {
			4, 5, 5, 6, 7, 7, 8, 9, 10, 10, 11, 12, 13, 13, 14, 14
		};
		constexpr std::array<uint8_t, 16> kObsidianBeigeCurve = {
			3, 4, 5, 6, 7, 8, 9, 9, 10, 11, 11, 12, 13, 13, 14, 14
		};
		constexpr std::array<uint8_t, 16> kObsidianOrangeCurve = {
			5, 6, 7, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 14, 14, 14
		};
		constexpr std::array<uint8_t, 16> kObsidianBlueCurve = {
			5, 6, 7, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14
		};
		constexpr std::array<uint8_t, 16> kObsidianSteelCurve = {
			2, 3, 4, 5, 6, 7, 8, 8, 9, 10, 11, 12, 12, 13, 14, 14
		};
		constexpr std::array<uint8_t, 16> kObsidianHornCurve = {
			1, 2, 3, 4, 5, 6, 7, 7, 8, 9, 10, 10, 11, 12, 13, 14
		};
		constexpr std::array<uint8_t, 8> kObsidianHideCurve8 = {
			4, 6, 8, 9, 11, 12, 13, 14
		};
		constexpr std::array<uint8_t, 8> kObsidianHornCurve8 = {
			2, 4, 6, 7, 9, 10, 12, 13
		};

		auto applyCurve16 = [&](uint8_t srcBase, const std::array<uint8_t, 16> &offsets) {
			for (size_t i = 0; i < 16; ++i) {
				trn[static_cast<size_t>(srcBase) + i] = mapObsidianOffset(offsets[i]);
			}
		};
		auto applyCurve8 = [&](uint8_t srcBase, const std::array<uint8_t, 8> &offsets) {
			for (size_t i = 0; i < 8; ++i) {
				trn[static_cast<size_t>(srcBase) + i] = mapObsidianOffset(offsets[i]);
			}
		};

		applyCurve8(PAL8_BLUE, kObsidianHideCurve8);
		applyCurve8(PAL8_RED, kObsidianHideCurve8);
		applyCurve8(PAL8_YELLOW, kObsidianHornCurve8);
		applyCurve8(PAL8_ORANGE, kObsidianHideCurve8);
		applyCurve16(PAL16_BEIGE, kObsidianBeigeCurve);
		applyCurve16(PAL16_BLUE, kObsidianBlueCurve);
		applyCurve16(PAL16_YELLOW, kObsidianHornCurve);
		applyCurve16(PAL16_ORANGE, kObsidianOrangeCurve);
		applyCurve16(PAL16_RED, kObsidianBodyCurve);
		applyCurve16(PAL16_GRAY, kObsidianSteelCurve);

		trn[0] = 0;
		trn[255] = 0;
		return trn;
	}();
	return Table.data();
}

const uint8_t *GetVenomfletchTRN()
{
	// In-memory 256-byte dark blighted palette swap for Venomfletch the Blighted
	// (Crypt 4 Goat Archer lieutenant, MT_GGOATBW base):
	// DrawMonster renders uniqueMonsterTRN via ClxDrawTRN (direct shade 0, bypassing LightTables),
	// so Crypt 4 shade 3 is baked into the curves: deep charcoal/ashen fur, hide, and armor
	// (PAL16_GRAY dark ramp with non-zero near-black shadow floor PAL16_BLUE+15 = 191) paired with
	// muted sickly olive-green cloth/trim/quiver accents (PAL16_YELLOW+5..+15, no neon greens),
	// preserving identity 0..127 and trn[0] = trn[255] = 0.
	static const std::array<uint8_t, 256> Table = []() {
		std::array<uint8_t, 256> trn {};
		for (size_t i = 0; i < 256; ++i) {
			trn[i] = static_cast<uint8_t>(i);
		}

		constexpr uint8_t kCharcoalDeepFloor = PAL16_BLUE + 15; // idx 191, non-zero near-black shadow floor
		constexpr auto mapCharcoalOffset = [](uint8_t offset) constexpr noexcept -> uint8_t {
			const uint8_t shaded = static_cast<uint8_t>(offset + 3);
			return (shaded <= 14) ? static_cast<uint8_t>(PAL16_GRAY + shaded) : kCharcoalDeepFloor;
		};
		constexpr auto mapMutedBlightOffset = [](uint8_t offset) constexpr noexcept -> uint8_t {
			const uint8_t clamped = (offset < 5) ? 5 : ((offset > 15) ? 15 : offset);
			return static_cast<uint8_t>(PAL16_YELLOW + clamped);
		};

		constexpr std::array<uint8_t, 16> kCharcoalFurCurve = {
			3, 4, 5, 6, 7, 8, 8, 9, 10, 10, 11, 12, 12, 13, 14, 14
		};
		constexpr std::array<uint8_t, 16> kCharcoalArmorCurve = {
			2, 3, 4, 5, 6, 7, 8, 9, 9, 10, 11, 12, 12, 13, 14, 14
		};
		constexpr std::array<uint8_t, 16> kCharcoalShadowCurve = {
			4, 5, 6, 7, 8, 9, 9, 10, 11, 11, 12, 12, 13, 13, 14, 14
		};
		constexpr std::array<uint8_t, 8> kCharcoalCurve8 = {
			4, 6, 7, 9, 10, 12, 13, 14
		};
		// Muted sickly olive-green cloth/trim/accent ramp (PAL16_YELLOW+5..15 = 197..207, no neon green).
		constexpr std::array<uint8_t, 16> kMutedBlightClothCurve = {
			5, 6, 7, 7, 8, 9, 9, 10, 11, 11, 12, 13, 13, 14, 15, 15
		};
		constexpr std::array<uint8_t, 16> kMutedBlightTrimCurve = {
			5, 5, 6, 7, 8, 8, 9, 10, 10, 11, 12, 12, 13, 14, 15, 15
		};
		constexpr std::array<uint8_t, 8> kMutedBlightCurve8 = {
			5, 7, 8, 10, 11, 13, 14, 15
		};

		auto applyCharcoal16 = [&](uint8_t srcBase, const std::array<uint8_t, 16> &offsets) {
			for (size_t i = 0; i < 16; ++i) {
				trn[static_cast<size_t>(srcBase) + i] = mapCharcoalOffset(offsets[i]);
			}
		};
		auto applyCharcoal8 = [&](uint8_t srcBase, const std::array<uint8_t, 8> &offsets) {
			for (size_t i = 0; i < 8; ++i) {
				trn[static_cast<size_t>(srcBase) + i] = mapCharcoalOffset(offsets[i]);
			}
		};
		auto applyBlight16 = [&](uint8_t srcBase, const std::array<uint8_t, 16> &offsets) {
			for (size_t i = 0; i < 16; ++i) {
				trn[static_cast<size_t>(srcBase) + i] = mapMutedBlightOffset(offsets[i]);
			}
		};
		auto applyBlight8 = [&](uint8_t srcBase, const std::array<uint8_t, 8> &offsets) {
			for (size_t i = 0; i < 8; ++i) {
				trn[static_cast<size_t>(srcBase) + i] = mapMutedBlightOffset(offsets[i]);
			}
		};

		// Fur, hide, horns, and armor -> deep charcoal / ashen PAL16_GRAY dark ramp.
		applyCharcoal8(PAL8_BLUE, kCharcoalCurve8);
		applyCharcoal16(PAL16_BEIGE, kCharcoalFurCurve);
		applyCharcoal16(PAL16_BLUE, kCharcoalShadowCurve);
		applyCharcoal16(PAL16_GRAY, kCharcoalArmorCurve);

		// Cloth, wraps, trim, and accents -> muted sickly olive-green (not full-body neon).
		applyBlight8(PAL8_RED, kMutedBlightCurve8);
		applyBlight8(PAL8_YELLOW, kMutedBlightCurve8);
		applyBlight8(PAL8_ORANGE, kMutedBlightCurve8);
		applyBlight16(PAL16_YELLOW, kMutedBlightTrimCurve);
		applyBlight16(PAL16_ORANGE, kMutedBlightClothCurve);
		applyBlight16(PAL16_RED, kMutedBlightClothCurve);

		trn[0] = 0;
		trn[255] = 0;
		return trn;
	}();
	return Table.data();
}

const uint8_t *GetVenomfletchArrowTRN()
{
	// In-memory 256-byte toxic-green flame remap for Venomfletch's poisoned Fire Arrows
	// (MIS_FARROW + MagmaBallExplosion impact burst): remaps warm fire/ember ramps into
	// bright luminous toxic green while keeping 0..127 identity + trn[0] = trn[255] = 0.
	static constexpr MonsterRampSpec kVenomfletchArrowRampSpec = {
		Ramp16(PAL16_YELLOW, 6), // PAL8_BLUE    -> dark toxic shadow
		Ramp16(PAL16_YELLOW, 4), // PAL8_RED     -> venomous olive outer flame
		Ramp16(PAL16_YELLOW, 1), // PAL8_YELLOW  -> bright toxic-green flame core
		Ramp16(PAL16_YELLOW, 3), // PAL8_ORANGE  -> vibrant poison-green flame
		Ramp16(PAL16_YELLOW, 2), // PAL16_BEIGE  -> luminous acid-green glow
		Ramp16(PAL16_YELLOW, 6), // PAL16_BLUE   -> dark acid shadow
		Ramp16(PAL16_YELLOW, 1), // PAL16_YELLOW -> bright toxic-green core
		Ramp16(PAL16_YELLOW, 2), // PAL16_ORANGE -> vivid toxic-green flame body
		Ramp16(PAL16_YELLOW, 4), // PAL16_RED    -> venomous olive flame edge
		Ramp16(PAL16_YELLOW, 5), // PAL16_GRAY   -> toxic-green trail/smoke tint
	};
	static const std::array<uint8_t, 256> Table = BuildDungeonMonsterTRN(kVenomfletchArrowRampSpec);
	return Table.data();
}

const uint8_t *GetDiabloFireBoneSpiritTRN()
{
	// In-memory 256-byte fire palette remap for Diablo's Fire Bone Spirit:
	// remaps Bone Spirit's pale/blue/gray/white spectral ramps into vivid orange-red/ember fire ramps.
	static constexpr MonsterRampSpec kDiabloFireBoneSpiritRampSpec = {
		Ramp16(PAL16_RED, 2),    // PAL8_BLUE    -> deep ember-crimson outer wisps
		Ramp8(PAL8_RED, 0),      // PAL8_RED     -> vivid crimson flame
		Ramp16(PAL16_ORANGE, 0), // PAL8_YELLOW  -> bright molten amber core
		Ramp8(PAL8_ORANGE, 0),   // PAL8_ORANGE  -> vivid fiery orange
		Ramp16(PAL16_ORANGE, 0), // PAL16_BEIGE  -> incandescent orange-gold bone glow
		Ramp16(PAL16_RED, 1),    // PAL16_BLUE   -> fiery crimson-red spectral aura
		Ramp16(PAL16_YELLOW, 0), // PAL16_YELLOW -> white-hot golden flame core
		Ramp16(PAL16_ORANGE, 0), // PAL16_ORANGE -> blazing fire-orange body
		Ramp16(PAL16_RED, 0),    // PAL16_RED    -> intense inferno red
		Ramp16(PAL16_ORANGE, 1), // PAL16_GRAY   -> blazing ember-orange skull/highlights
	};
	static const std::array<uint8_t, 256> Table = BuildDungeonMonsterTRN(kDiabloFireBoneSpiritRampSpec);
	return Table.data();
}

const uint8_t *GetDefilerFireTRN()
{
	// In-memory 256-byte fire-themed palette swap for The Defiler (MT_DEFILER):
	// charred obsidian-crimson carapace, molten lava core/spines, and blazing yellow-orange-crimson fire orb.
	// Preserves trn[0] == trn[255] == 0, 1..127 identity, and strictly monotonic per-ramp luminance.
	static constexpr MonsterRampSpec kDefilerFireRampSpec = {
		Ramp16(PAL16_RED, 1),    // PAL8_BLUE    -> charred crimson carapace shadows (225,227,...,239)
		Ramp8(PAL8_RED, 0),      // PAL8_RED     -> molten crimson core/veins
		Ramp8(PAL8_ORANGE, 0),   // PAL8_YELLOW  -> blazing yellow-orange fire orb highlights
		Ramp8(PAL8_ORANGE, 0),   // PAL8_ORANGE  -> molten lava spines
		Ramp16(PAL16_RED, 0),    // PAL16_BEIGE  -> charred obsidian-crimson carapace plates
		Ramp16(PAL16_RED, 0),    // PAL16_BLUE   -> deep obsidian-crimson under-carapace
		Ramp16(PAL16_ORANGE, 0), // PAL16_YELLOW -> blazing yellow-orange-crimson fire orb
		Ramp16(PAL16_ORANGE, 0), // PAL16_ORANGE -> incandescent molten lava core/spines
		Ramp16(PAL16_RED, 0),    // PAL16_RED    -> molten crimson lava fissures
		Ramp16(PAL16_GRAY, 0),   // PAL16_GRAY   -> charred obsidian armor/chitin edges (240..254, 255->0)
	};
	static const std::array<uint8_t, 256> Table = BuildDungeonMonsterTRN(kDefilerFireRampSpec);
	return Table.data();
}

const uint8_t *GetDefilerFirePuddleTRN()
{
	// In-memory 256-byte molten fire/lava remap for Defiler's fiery Acid/AcidSplat/AcidPuddle:
	// remaps green/yellow acid ramps into vivid molten yellow-orange-crimson fire/lava while preserving
	// trn[0] == trn[255] == 0, 1..127 identity, and strictly monotonic per-ramp luminance.
	static constexpr MonsterRampSpec kDefilerFirePuddleRampSpec = {
		Ramp16(PAL16_RED, 1),    // PAL8_BLUE    -> deep crimson ember edge (225,227,...,239)
		Ramp8(PAL8_RED, 0),      // PAL8_RED     -> vivid crimson flame
		Ramp8(PAL8_ORANGE, 0),   // PAL8_YELLOW  -> vivid molten yellow-orange core
		Ramp8(PAL8_RED, 0),      // PAL8_ORANGE  -> blazing crimson-lava ring
		Ramp16(PAL16_ORANGE, 0), // PAL16_BEIGE  -> incandescent molten amber-orange
		Ramp16(PAL16_RED, 0),    // PAL16_BLUE   -> deep crimson lava shadow
		Ramp16(PAL16_ORANGE, 0), // PAL16_YELLOW -> vivid molten yellow-orange fire core
		Ramp16(PAL16_RED, 0),    // PAL16_ORANGE -> blazing crimson lava body
		Ramp16(PAL16_RED, 0),    // PAL16_RED    -> intense inferno crimson
		Ramp16(PAL16_ORANGE, 0), // PAL16_GRAY   -> bright molten yellow-orange sparks (208..222, 255->0)
	};
	static const std::array<uint8_t, 256> Table = BuildDungeonMonsterTRN(kDefilerFirePuddleRampSpec);
	return Table.data();
}

const uint8_t *GetReliquaryGoldenPortalTRN()
{
	// In-memory 256-byte luminous antique/molten gold remap for Portal.cl2
	// (which uses PAL8_BLUE 129..135 for core and PAL16_BLUE 180..191 for outer shimmer).
	// Works identically in Tristram (town.pal) and Reliquary (128..255 untouched).
	static const std::array<uint8_t, 256> Table = []() {
		std::array<uint8_t, 256> trn {};
		for (size_t i = 0; i < 256; ++i) {
			trn[i] = static_cast<uint8_t>(i);
		}

		// Remap PAL8_BLUE (128..135) -> smooth monotonic fade from blazing pale-gold core
		// down to deep dark bronze shadow matching Portal.cl2's anti-aliased outer edge (134-135).
		constexpr std::array<uint8_t, 8> kGoldenCore = {
			PAL8_YELLOW + 0,   // 144: (255,253,159) blazing pale-gold core
			PAL8_YELLOW + 1,   // 145: (255,252, 87) radiant molten gold
			PAL16_YELLOW + 0,  // 192: (255,227,164) luminous antique gold
			PAL16_YELLOW + 3,  // 195: (204,183,117) rich burnished gold
			PAL16_YELLOW + 7,  // 199: (135,126, 84) mid antique bronze
			PAL16_YELLOW + 11, // 203: ( 72, 64, 39) deep burnished bronze
			PAL16_YELLOW + 14, // 206: ( 26, 20,  8) dark amber outer halo (matches idx 134)
			PAL16_YELLOW + 15, // 207: ( 20, 11,  0) near-black outer feather (matches idx 135)
		};
		for (size_t i = 0; i < kGoldenCore.size(); ++i) {
			trn[PAL8_BLUE + i] = kGoldenCore[i];
		}

		// Remap PAL16_BLUE (176..191) -> PAL16_YELLOW (192..207) antique gold shimmer.
		for (size_t i = 0; i < 16; ++i) {
			trn[PAL16_BLUE + i] = static_cast<uint8_t>(PAL16_YELLOW + i);
		}

		trn[0] = 0;
		trn[255] = 0;
		return trn;
	}();
	return Table.data();
}

const uint8_t *GetReliquaryTRNByName(string_view trnName)
{
	if (trnName.empty())
		return nullptr;

	struct ReliquaryTrnEntry {
		string_view name;
		MonsterRampSpec spec;
	};

	// 15 brand-new procedural Horadric Reliquary .trn palettes (7 regular mobs, 6 roaming uniques, 1 mini-boss, 1 boss).
	// Each table is pairwise distinct, preserves 0..127 identity + index 0/255 == 0, and maintains sharp
	// silhouette contrast against both L1 Weathered Kiln-Fired Brick and L2 Luminous Weathered Alabaster.
	static constexpr std::array<ReliquaryTrnEntry, 15> kReliquaryTrns = { {
		// 1. relq_warden (Oathbound Warden, MT_HOLOWONE): Forged Charcoal-Steel Plate & Oxidized Verdigris-Teal Trim
		{
		    "relq_warden",
		    {
		        Ramp16(PAL16_BLUE, 2),   // PAL8_BLUE   -> oxidized teal shadow
		        Ramp16(PAL16_GRAY, 2),   // PAL8_RED    -> forged charcoal-steel plate
		        Ramp16(PAL16_BLUE, 1),   // PAL8_YELLOW -> verdigris-teal trim
		        Ramp16(PAL16_GRAY, 1),   // PAL8_ORANGE -> forged steel highlight
		        Ramp16(PAL16_GRAY, 1),   // PAL16_BEIGE -> smoked steel armor
		        Ramp16(PAL16_BLUE, 1),   // PAL16_BLUE  -> oxidized teal heraldry
		        Ramp16(PAL16_BLUE, 0),   // PAL16_YELLOW -> bright verdigris highlight
		        Ramp16(PAL16_GRAY, 2),   // PAL16_ORANGE -> charcoal iron midtone
		        Ramp16(PAL16_GRAY, 2),   // PAL16_RED   -> gunmetal plate
		        Ramp16(PAL16_GRAY, 1),   // PAL16_GRAY  -> forged steel edges
		    },
		},
		// 2. relq_arbalest (Reliquary Arbalest, MT_PAINMSTR): Obsidian Charcoal-Black Bone & Vivid Arterial Crimson-Red Bow/Quiver
		{
		    "relq_arbalest",
		    {
		        Ramp16(PAL16_GRAY, 3),   // PAL8_BLUE   -> deep obsidian charcoal bone shadow
		        Ramp16(PAL16_RED, 0),    // PAL8_RED    -> vivid arterial crimson fletching
		        Ramp16(PAL16_GRAY, 1),   // PAL8_YELLOW -> obsidian charcoal bone highlight
		        Ramp16(PAL16_RED, 1),    // PAL8_ORANGE -> arterial crimson bow fittings
		        Ramp16(PAL16_GRAY, 2),   // PAL16_BEIGE -> obsidian charcoal-black skeleton bone (zero blue, zero beige)
		        Ramp16(PAL16_GRAY, 3),   // PAL16_BLUE  -> deep obsidian joints (zero blue)
		        Ramp16(PAL16_RED, 0),    // PAL16_YELLOW -> vivid arterial crimson trim glint
		        Ramp16(PAL16_RED, 1),    // PAL16_ORANGE -> vivid arterial crimson bow/quiver (out of vanilla brown)
		        Ramp16(PAL16_RED, 2),    // PAL16_RED   -> deep arterial crimson quiver shadow
		        Ramp16(PAL16_GRAY, 2),   // PAL16_GRAY  -> obsidian charcoal skull/ribs
		    },
		},
		// 3. relq_stonekin (Vigilant Stonekin, MT_REALWEAV): Carved Weathered Basalt & Warm Burnt-Amber Eyes/Claws
		{
		    "relq_stonekin",
		    {
		        Ramp16(PAL16_GRAY, 3),   // PAL8_BLUE   -> deep basalt crevice
		        Ramp16(PAL16_ORANGE, 1), // PAL8_RED    -> warm burnt-amber eyes/claws
		        Ramp16(PAL16_ORANGE, 0), // PAL8_YELLOW -> bright amber glint
		        Ramp16(PAL16_GRAY, 2),   // PAL8_ORANGE -> carved basalt stone
		        Ramp16(PAL16_GRAY, 2),   // PAL16_BEIGE -> weathered basalt hide
		        Ramp16(PAL16_GRAY, 3),   // PAL16_BLUE  -> basalt shadow
		        Ramp16(PAL16_ORANGE, 1), // PAL16_YELLOW -> burnt-amber accent
		        Ramp16(PAL16_GRAY, 1),   // PAL16_ORANGE -> chiseled granite wing
		        Ramp16(PAL16_ORANGE, 2), // PAL16_RED   -> amber claw/eye ember
		        Ramp16(PAL16_GRAY, 2),   // PAL16_GRAY  -> carved basalt stone
		    },
		},
		// 4. relq_stalker (Mist Stalker, MT_REDDTH): Cold Crypt-Slate Cloak & Pale Fog Mantle
		{
		    "relq_stalker",
		    {
		        Ramp16(PAL16_BLUE, 3),   // PAL8_BLUE   -> cold slate cloak shadow
		        Ramp16(PAL16_GRAY, 1),   // PAL8_RED    -> pale fog mantle
		        Ramp16(PAL16_GRAY, 0),   // PAL8_YELLOW -> mist-silver trim
		        Ramp16(PAL16_BLUE, 2),   // PAL8_ORANGE -> slate-blue hide
		        Ramp16(PAL16_GRAY, 0),   // PAL16_BEIGE -> pale fog shroud
		        Ramp16(PAL16_BLUE, 2),   // PAL16_BLUE  -> cold crypt-slate cloak
		        Ramp16(PAL16_GRAY, 0),   // PAL16_YELLOW -> pale mist highlight
		        Ramp16(PAL16_BLUE, 2),   // PAL16_ORANGE -> slate shadow
		        Ramp16(PAL16_GRAY, 1),   // PAL16_RED   -> ash-fog limbs
		        Ramp16(PAL16_BLUE, 1),   // PAL16_GRAY  -> cool mist steel
		    },
		},
		// 5. relq_archivist (Apostate Archivist, MT_DARKMAGE): Horadric Sapphire-Indigo Robes & Aged Gold Stole
		{
		    "relq_archivist",
		    {
		        Ramp16(PAL16_BLUE, 1),   // PAL8_BLUE   -> Horadric sapphire-indigo
		        Ramp16(PAL16_BLUE, 2),   // PAL8_RED    -> sapphire-indigo robes
		        Ramp16(PAL16_YELLOW, 1), // PAL8_YELLOW -> aged Horadric gold stole
		        Ramp16(PAL16_YELLOW, 2), // PAL8_ORANGE -> antique gold embroidery
		        Ramp16(PAL16_BLUE, 2),   // PAL16_BEIGE -> sapphire robe folds
		        Ramp16(PAL16_BLUE, 0),   // PAL16_BLUE  -> luminous Horadric sapphire
		        Ramp16(PAL16_YELLOW, 1), // PAL16_YELLOW -> aged gold clasp/runes
		        Ramp16(PAL16_YELLOW, 1), // PAL16_ORANGE -> burnished gold trim
		        Ramp16(PAL16_BLUE, 2),   // PAL16_RED   -> indigo mantle
		        Ramp16(PAL16_BLUE, 3),   // PAL16_GRAY  -> deep sapphire hood
		    },
		},
		// 6. relq_templar (Ashen Templar, MT_UDEDBLRG): Dirty White / Weathered Alabaster Bone-Plate & Burnished Horadric Gold Trim/Sash
		{
		    "relq_templar",
		    {
		        Ramp16(PAL16_GRAY, 3),   // PAL8_BLUE   -> dark armor creases for crisp silhouette against L2 Alabaster
		        Ramp16(PAL16_YELLOW, 1), // PAL8_RED    -> burnished Horadric gold sash
		        Ramp16(PAL16_YELLOW, 0), // PAL8_YELLOW -> bright Horadric gold trim
		        Ramp16(PAL16_BEIGE, 1),  // PAL8_ORANGE -> dirty-white weathered alabaster plate
		        Ramp16(PAL16_BEIGE, 1),  // PAL16_BEIGE -> weathered alabaster bone-plate
		        Ramp16(PAL16_GRAY, 2),   // PAL16_BLUE  -> dark steel armor recesses/creases
		        Ramp16(PAL16_YELLOW, 0), // PAL16_YELLOW -> burnished Horadric gold heraldry
		        Ramp16(PAL16_ORANGE, 1), // PAL16_ORANGE -> antique Horadric gold trim/sash
		        Ramp16(PAL16_BEIGE, 2),  // PAL16_RED   -> weathered bone-plate midtone (zero red)
		        Ramp16(PAL16_GRAY, 0),   // PAL16_GRAY  -> light weathered alabaster plate edges
		    },
		},
		// 7. relq_skullwing (Gilded Skullwing, MT_LTCHDMN): Obsidian Charcoal-Steel Wings/Body & Burnished Horadric Gold Skull/Ribs/Trim
		{
		    "relq_skullwing",
		    {
		        Ramp16(PAL16_GRAY, 3),   // PAL8_BLUE   -> deep obsidian wing shadow
		        Ramp16(PAL16_GRAY, 2),   // PAL8_RED    -> obsidian charcoal-steel wing membrane
		        Ramp16(PAL16_YELLOW, 0), // PAL8_YELLOW -> burnished Horadric gold skull/trim highlight
		        Ramp16(PAL16_ORANGE, 0), // PAL8_ORANGE -> gilded gold ribs/crest
		        Ramp16(PAL16_YELLOW, 1), // PAL16_BEIGE -> burnished Horadric gold skull & ribs
		        Ramp16(PAL16_GRAY, 3),   // PAL16_BLUE  -> obsidian charcoal-steel body recess
		        Ramp16(PAL16_YELLOW, 0), // PAL16_YELLOW -> bright Horadric gold trim
		        Ramp16(PAL16_ORANGE, 1), // PAL16_ORANGE -> antique Horadric gold fittings
		        Ramp16(PAL16_GRAY, 2),   // PAL16_RED   -> obsidian charcoal-steel wings
		        Ramp16(PAL16_GRAY, 1),   // PAL16_GRAY  -> readable obsidian steel wing edges
		    },
		},
		// 8. relq_aldric (Sir Aldric the Unrelieved, Unique MT_HOLOWONE): Polished Silver-Steel Plate, Royal Horadric Sapphire Surcoat/Shield & Burnished Gold Trim
		{
		    "relq_aldric",
		    {
		        Ramp16(PAL16_BLUE, 2),   // PAL8_BLUE   -> royal sapphire surcoat shadow
		        Ramp16(PAL16_GRAY, 1),   // PAL8_RED    -> polished silver-steel armor plate
		        Ramp16(PAL16_YELLOW, 0), // PAL8_YELLOW -> bright burnished Horadric gold trim/crest
		        Ramp16(PAL16_YELLOW, 1), // PAL8_ORANGE -> burnished gold pauldron accents
		        Ramp16(PAL16_GRAY, 0),   // PAL16_BEIGE -> bright polished silver-steel plate highlights
		        Ramp16(PAL16_BLUE, 0),   // PAL16_BLUE  -> royal Horadric sapphire/cobalt surcoat, shield field & plume
		        Ramp16(PAL16_YELLOW, 0), // PAL16_YELLOW -> bright burnished Horadric gold crest & trim
		        Ramp16(PAL16_BLUE, 1),   // PAL16_ORANGE -> royal cobalt shield/tabard midtone
		        Ramp16(PAL16_GRAY, 2),   // PAL16_RED   -> tempered steel plate creases & midtones
		        Ramp16(PAL16_GRAY, 0),   // PAL16_GRAY  -> gleaming silver-steel armor edges & blade
		    },
		},
		// 9. relq_malen (Cantor Malen, Unique MT_DARKMAGE): Ecclesiastical Crimson-Plum Robes & Gleaming Silver Trim
		{
		    "relq_malen",
		    {
		        Ramp16(PAL16_RED, 3),    // PAL8_BLUE   -> deep plum shadow
		        Ramp16(PAL16_RED, 2),    // PAL8_RED    -> ecclesiastical plum robe
		        Ramp16(PAL16_GRAY, 0),   // PAL8_YELLOW -> bright silver trim
		        Ramp16(PAL16_GRAY, 1),   // PAL8_ORANGE -> silver embroidery
		        Ramp16(PAL16_RED, 2),    // PAL16_BEIGE -> plum-crimson vestments
		        Ramp16(PAL16_RED, 2),    // PAL16_BLUE  -> ecclesiastical plum cowl
		        Ramp16(PAL16_GRAY, -1),  // PAL16_YELLOW -> gleaming silver runes
		        Ramp16(PAL16_GRAY, 1),   // PAL16_ORANGE -> silver stole
		        Ramp16(PAL16_RED, 2),    // PAL16_RED   -> rich ecclesiastical plum
		        Ramp16(PAL16_GRAY, 0),   // PAL16_GRAY  -> silver edging
		    },
		},
		// 10. relq_grimspire (Grimspire, Unique MT_REALWEAV): Oxidized Copper-Patina Verdigris Gargoyle
		{
		    "relq_grimspire",
		    {
		        Ramp16(PAL16_BLUE, 3),   // PAL8_BLUE   -> deep copper-patina shadow
		        Ramp16(PAL16_ORANGE, 1), // PAL8_RED    -> raw tarnished copper veins
		        Ramp16(PAL16_BLUE, 0),   // PAL8_YELLOW -> bright verdigris patina
		        Ramp16(PAL16_BLUE, 1),   // PAL8_ORANGE -> oxidized verdigris stone
		        Ramp16(PAL16_BLUE, 1),   // PAL16_BEIGE -> patina-coated hide
		        Ramp16(PAL16_BLUE, 3),   // PAL16_BLUE  -> deep verdigris recess
		        Ramp16(PAL16_ORANGE, 0), // PAL16_YELLOW -> burnished copper claws
		        Ramp16(PAL16_BLUE, 1),   // PAL16_ORANGE -> oxidized patina wings
		        Ramp16(PAL16_ORANGE, 2), // PAL16_RED   -> aged copper highlights
		        Ramp16(PAL16_BLUE, 0),   // PAL16_GRAY  -> verdigris edges
		    },
		},
		// 11. relq_vane (Inquisitor Vane, Unique MT_UDEDBLRG): Tempered Dark-Steel Plate & Cold Sea-Steel Trim
		{
		    "relq_vane",
		    {
		        Ramp16(PAL16_BLUE, 3),   // PAL8_BLUE   -> deep sea-steel shadow
		        Ramp16(PAL16_GRAY, 2),   // PAL8_RED    -> dark tempered steel plate
		        Ramp16(PAL16_BLUE, 0),   // PAL8_YELLOW -> bright cold sea-steel trim
		        Ramp16(PAL16_GRAY, 2),   // PAL8_ORANGE -> tempered steel
		        Ramp16(PAL16_GRAY, 2),   // PAL16_BEIGE -> darkened steel plate
		        Ramp16(PAL16_BLUE, 1),   // PAL16_BLUE  -> cold sea-steel sash
		        Ramp16(PAL16_BLUE, 0),   // PAL16_YELLOW -> bright sea-steel edge
		        Ramp16(PAL16_GRAY, 2),   // PAL16_ORANGE -> darkened armor plates
		        Ramp16(PAL16_BLUE, 2),   // PAL16_RED   -> steel-blue mantle
		        Ramp16(PAL16_BLUE, 1),   // PAL16_GRAY  -> sea-steel pauldrons
		    },
		},
		// 12. relq_oren (Scribe-Lich Oren, Unique MT_DARKMAGE): Charcoal Funerary Robes & Warm Parchment-Gold Runes
		{
		    "relq_oren",
		    {
		        Ramp16(PAL16_GRAY, 3),   // PAL8_BLUE   -> deep funerary shadow
		        Ramp16(PAL16_GRAY, 2),   // PAL8_RED    -> charcoal funerary robes
		        Ramp16(PAL16_BEIGE, -1), // PAL8_YELLOW -> warm parchment-gold runes
		        Ramp16(PAL16_YELLOW, 0), // PAL8_ORANGE -> illuminated gold sigils
		        Ramp16(PAL16_GRAY, 2),   // PAL16_BEIGE -> funerary charcoal cloth
		        Ramp16(PAL16_GRAY, 3),   // PAL16_BLUE  -> deep charcoal hood
		        Ramp16(PAL16_YELLOW, 0), // PAL16_YELLOW -> bright parchment-gold
		        Ramp16(PAL16_BEIGE, 0),  // PAL16_ORANGE -> aged parchment stole
		        Ramp16(PAL16_GRAY, 2),   // PAL16_RED   -> charcoal sleeves
		        Ramp16(PAL16_GRAY, 2),   // PAL16_GRAY  -> charcoal funerary hem
		    },
		},
		// 13. relq_shroud (The Pale Shroud, Unique MT_REDDTH): Stark Ash-Silver & Charcoal Shadow Monochrome Phantom
		{
		    "relq_shroud",
		    {
		        Ramp16(PAL16_GRAY, 3),   // PAL8_BLUE   -> deep shadow core
		        Ramp16(PAL16_GRAY, 0),   // PAL8_RED    -> stark ash-silver cloak
		        Ramp16(PAL16_GRAY, -1),  // PAL8_YELLOW -> bright bone-silver edge
		        Ramp16(PAL16_GRAY, 3),   // PAL8_ORANGE -> charcoal monochrome shadow
		        Ramp16(PAL16_GRAY, -1),  // PAL16_BEIGE -> stark ash-silver veil
		        Ramp16(PAL16_GRAY, 3),   // PAL16_BLUE  -> deep charcoal shadow
		        Ramp16(PAL16_GRAY, -1),  // PAL16_YELLOW -> ghost-white highlight
		        Ramp16(PAL16_GRAY, 2),   // PAL16_ORANGE -> charcoal shadow fold
		        Ramp16(PAL16_GRAY, 0),   // PAL16_RED   -> ash-silver phantom
		        Ramp16(PAL16_GRAY, -1),  // PAL16_GRAY  -> crisp silver outline
		    },
		},
		// 14. relq_kellas (Arch-Warden Kellas, L2 Boss MT_SKING): Obsidian-Black Royal Bone/Armor & Vivid Blood-Crimson Crown/Cape/Trim (inspired by relq_arbalest, pairwise distinct)
		{
		    "relq_kellas",
		    {
		        Ramp16(PAL16_GRAY, 3),   // PAL8_BLUE   -> deep obsidian shadow
		        Ramp16(PAL16_RED, 1),    // PAL8_RED    -> deep blood-crimson trim
		        Ramp16(PAL16_RED, 0),    // PAL8_YELLOW -> vivid arterial crimson crown/emblem
		        Ramp16(PAL16_RED, 0),    // PAL8_ORANGE -> bright crimson accents
		        Ramp16(PAL16_GRAY, 3),   // PAL16_BEIGE -> obsidian-black skull & armor plate
		        Ramp16(PAL16_GRAY, 2),   // PAL16_BLUE  -> charcoal-black armor recesses
		        Ramp16(PAL16_RED, 1),    // PAL16_YELLOW -> royal crimson trim
		        Ramp16(PAL16_RED, 2),    // PAL16_ORANGE -> dark crimson cape/fittings
		        Ramp16(PAL16_RED, 0),    // PAL16_RED   -> vivid blood-crimson mantle
		        Ramp16(PAL16_GRAY, 1),   // PAL16_GRAY  -> crisp charcoal-silver blade/skull edge
		    },
		},
		// 15. relq_astral_fiend (Bound Astral Fiend, L2 Pit Mini-Boss MT_BALROG): Astral Violet / Void-Indigo Body & Wings with Pale Spectral Silver-Lavender Highlights
		{
		    "relq_astral_fiend",
		    {
		        Ramp16(PAL16_BLUE, 2),   // PAL8_BLUE   -> void-indigo shadow
		        Ramp16(PAL16_BLUE, 1),   // PAL8_RED    -> deep astral indigo-violet hide
		        Ramp16(PAL16_GRAY, 0),   // PAL8_YELLOW -> pale spectral silver-lavender highlight
		        Ramp16(PAL16_BLUE, 0),   // PAL8_ORANGE -> luminous astral-violet wing rim
		        Ramp16(PAL16_GRAY, 1),   // PAL16_BEIGE -> spectral silver-ash horns/claws
		        Ramp16(PAL16_BLUE, 3),   // PAL16_BLUE  -> abyssal void-indigo wing recess
		        Ramp16(PAL16_GRAY, -1),  // PAL16_YELLOW -> bright astral-silver flare
		        Ramp16(PAL16_BLUE, 1),   // PAL16_ORANGE -> astral indigo-violet wing membrane
		        Ramp16(PAL16_BLUE, 2),   // PAL16_RED   -> deep astral violet-indigo body
		        Ramp16(PAL16_BLUE, 0),   // PAL16_GRAY  -> crisp luminous indigo-silver edges
		    },
		},
	} };

	static const std::array<std::array<uint8_t, 256>, 15> kBuiltTables = []() {
		std::array<std::array<uint8_t, 256>, 15> tables {};
		for (size_t i = 0; i < kReliquaryTrns.size(); ++i) {
			tables[i] = BuildDungeonMonsterTRN(kReliquaryTrns[i].spec);
		}
		return tables;
	}();

	for (size_t i = 0; i < kReliquaryTrns.size(); ++i) {
		if (kReliquaryTrns[i].name == trnName)
			return kBuiltTables[i].data();
	}
	return nullptr;
}

} // namespace devilution
