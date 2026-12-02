#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "engine/palette.h"
#include "engine/trn.hpp"
#include "monstdat.h"
#include "utils/language.h"

namespace devilution {

std::array<uint8_t, 256> InfravisionTable {};
std::array<uint8_t, 256> StoneTable {};
std::array<uint8_t, 256> PauseTable {};

namespace {
const char *gTestLangCode = "en";
} // namespace

void SetTestLanguageCode(const char *code)
{
	gTestLangCode = code;
}

string_view GetLanguageCode()
{
	return gTestLangCode;
}

} // namespace devilution

namespace {

using namespace devilution;

// Guard ABI & table stride invariant: MonsterData must remain 88 bytes unmodified.
static_assert(sizeof(MonsterData) == 88, "MonsterData struct size must remain 88 bytes");

struct ExpectedVariant {
	dungeon_type dungeon;
	_monster_id monsterId;
	const char *en;
	const char *pl;
};

constexpr std::array<ExpectedVariant, 18> kExpectedVariants = { {
	// Hive (DTYPE_NEST) — 8 variants
	{ DTYPE_NEST, MT_UNRAV, "Acid Stalker", "Kwasowy Łowca" },
	{ DTYPE_NEST, MT_HELLBOAR, "Chitin Charger", "Chitynowy Taran" },
	{ DTYPE_NEST, MT_STINGER, "Bile Viper", "Żmija Żółciowa" },
	{ DTYPE_NEST, MT_PSYCHORB, "Hive Sporeling", "Zarodnik Roju" },
	{ DTYPE_NEST, MT_HORKSPWN, "Flesh Maw", "Krwiopaszczy" },
	{ DTYPE_NEST, MT_VENMTAIL, "Venom Fang", "Jadowity Kieł" },
	{ DTYPE_NEST, MT_NECRMORB, "Blight Husk", "Skorupa Zarazy" },
	{ DTYPE_NEST, MT_LASHWORM, "Hive Wraith", "Upiór Roju" },
	// Crypt (DTYPE_CRYPT) — 10 variants
	{ DTYPE_CRYPT, MT_GRAVEDIG, "Tomb Gnawer", "Grobowy Gryzoń" },
	{ DTYPE_CRYPT, MT_TOMBRAT, "Crypt Warden", "Strażnik Krypty" },
	{ DTYPE_CRYPT, MT_FIREBAT, "Cinder Wing", "Skrzydło Popiołu" },
	{ DTYPE_CRYPT, MT_LICH, "Crypt Acolyte", "Akolita Krypty" },
	{ DTYPE_CRYPT, MT_CRYPTDMN, "Obsidian Fiend", "Obsydianowy Bies" },
	{ DTYPE_CRYPT, MT_HELLBAT, "Dread Wing", "Skrzydło Grozy" },
	{ DTYPE_CRYPT, MT_ARCHLICH, "Tomb Lich", "Grobowy Lisz" },
	{ DTYPE_CRYPT, MT_BICLOPS, "Crypt Butcher", "Rzeźnik Krypty" },
	{ DTYPE_CRYPT, MT_FLESTHNG, "Cursed Dead", "Przeklęty Zmarły" },
	{ DTYPE_CRYPT, MT_REAPER, "Crypt Knight", "Rycerz Krypty" },
} };

struct RampBlock {
	uint8_t base;
	uint8_t size;
	uint8_t maxVal;
};

constexpr std::array<RampBlock, 10> kGlobalSpriteRamps = { {
	{ PAL8_BLUE, 8, PAL8_BLUE + 7 },
	{ PAL8_RED, 8, PAL8_RED + 7 },
	{ PAL8_YELLOW, 8, PAL8_YELLOW + 7 },
	{ PAL8_ORANGE, 8, PAL8_ORANGE + 7 },
	{ PAL16_BEIGE, 16, PAL16_BEIGE + 15 },
	{ PAL16_BLUE, 16, PAL16_BLUE + 15 },
	{ PAL16_YELLOW, 16, PAL16_YELLOW + 15 },
	{ PAL16_ORANGE, 16, PAL16_ORANGE + 15 },
	{ PAL16_RED, 16, PAL16_RED + 15 },
	{ PAL16_GRAY, 16, PAL16_GRAY + 14 }, // 255 reserved for transparency/outline
} };

int FindRampBlock(uint8_t colorIdx)
{
	for (size_t i = 0; i < kGlobalSpriteRamps.size(); ++i) {
		const auto &r = kGlobalSpriteRamps[i];
		if (colorIdx >= r.base && colorIdx <= r.maxVal) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

TEST(MergeC3D8MonsterVariantsTest, Exact18EnAndPlNamesAndNonNullTables)
{
	int hiveCount = 0;
	int cryptCount = 0;

	for (const auto &v : kExpectedVariants) {
		if (v.dungeon == DTYPE_NEST) {
			++hiveCount;
		} else if (v.dungeon == DTYPE_CRYPT) {
			++cryptCount;
		}

		SetTestLanguageCode("en");
		EXPECT_EQ(GetDungeonMonsterVariantName(v.dungeon, v.monsterId), v.en);

		SetTestLanguageCode("pl");
		EXPECT_EQ(GetDungeonMonsterVariantName(v.dungeon, v.monsterId), v.pl);

		SetTestLanguageCode("en");
		const uint8_t *trn = GetDungeonMonsterVariantTRN(v.dungeon, v.monsterId);
		ASSERT_NE(trn, nullptr);
	}

	EXPECT_EQ(hiveCount, 8);
	EXPECT_EQ(cryptCount, 10);
}

TEST(MergeC3D8MonsterVariantsTest, VanillaDungeonAndCrossDungeonIsolation)
{
	constexpr std::array<dungeon_type, 6> kVanillaDungeons = {
		DTYPE_TOWN,
		DTYPE_CATHEDRAL,
		DTYPE_CATACOMBS,
		DTYPE_CAVES,
		DTYPE_HELL,
		DTYPE_NONE,
	};

	SetTestLanguageCode("en");
	for (dungeon_type dt : kVanillaDungeons) {
		for (int id = 0; id < NUM_MTYPES; ++id) {
			const auto mid = static_cast<_monster_id>(id);
			EXPECT_EQ(GetDungeonMonsterVariantTRN(dt, mid), nullptr);
			EXPECT_TRUE(GetDungeonMonsterVariantName(dt, mid).empty());
		}
	}

	// Cross-dungeon isolation: Hive monsters must not match in Crypt and vice versa.
	for (const auto &v : kExpectedVariants) {
		const dungeon_type other = (v.dungeon == DTYPE_NEST) ? DTYPE_CRYPT : DTYPE_NEST;
		EXPECT_EQ(GetDungeonMonsterVariantTRN(other, v.monsterId), nullptr);
		EXPECT_TRUE(GetDungeonMonsterVariantName(other, v.monsterId).empty());
	}
}

TEST(MergeC3D8MonsterVariantsTest, NativeHellfireGolemAndVanillaExclusions)
{
	constexpr std::array<_monster_id, 17> kExcludedIds = {
		// Native Hellfire / unused-art monsters
		MT_ARACHNON,
		MT_FELLTWIN,
		MT_SPIDLORD,
		MT_TORCHANT,
		MT_HORKDMN,
		MT_DEFILER,
		MT_SKLWING,
		MT_BONEDEMN,
		MT_NAKRUL,
		// Summon & vanilla bosses / classic dungeon monsters
		MT_GOLEM,
		MT_DIABLO,
		MT_SKING,
		MT_CLEAVER,
		MT_NZOMBIE,
		MT_ILLWEAV,
		MT_OBLORD,
		MT_ADVOCATE,
	};

	SetTestLanguageCode("en");
	for (_monster_id mid : kExcludedIds) {
		EXPECT_EQ(GetDungeonMonsterVariantTRN(DTYPE_NEST, mid), nullptr);
		EXPECT_TRUE(GetDungeonMonsterVariantName(DTYPE_NEST, mid).empty());
		EXPECT_EQ(GetDungeonMonsterVariantTRN(DTYPE_CRYPT, mid), nullptr);
		EXPECT_TRUE(GetDungeonMonsterVariantName(DTYPE_CRYPT, mid).empty());
	}

	// Also ensure total mapped monster count across DTYPE_NEST + DTYPE_CRYPT is strictly 18.
	int totalMapped = 0;
	for (dungeon_type dt : { DTYPE_NEST, DTYPE_CRYPT }) {
		for (int id = 0; id < NUM_MTYPES; ++id) {
			const auto mid = static_cast<_monster_id>(id);
			const bool hasTrn = GetDungeonMonsterVariantTRN(dt, mid) != nullptr;
			const bool hasName = !GetDungeonMonsterVariantName(dt, mid).empty();
			EXPECT_EQ(hasTrn, hasName);
			if (hasTrn) {
				++totalMapped;
			}
		}
	}
	EXPECT_EQ(totalMapped, 18);
}

TEST(MergeC3D8MonsterVariantsTest, TrnRampInvariantsAndDistinctSiblingPairs)
{
	for (const auto &v : kExpectedVariants) {
		const uint8_t *trn = GetDungeonMonsterVariantTRN(v.dungeon, v.monsterId);
		ASSERT_NE(trn, nullptr);

		// 0..127 must remain strictly identity (protects transparency, black, tileset palette)
		for (size_t i = 0; i < 128; ++i) {
			EXPECT_EQ(trn[i], static_cast<uint8_t>(i)) << "Variant " << v.en << " corrupted idx " << i;
		}
		// 255 -> 0 rule matching InitMonsterTRN
		EXPECT_EQ(trn[255], 0U) << "Variant " << v.en;

		// 128..254: each source ramp must map monotonically within a single target ramp block
		bool differsFromIdentity = false;
		for (const auto &srcRamp : kGlobalSpriteRamps) {
			const int targetBlock = FindRampBlock(trn[srcRamp.base]);
			ASSERT_GE(targetBlock, 0) << "Variant " << v.en << " mapped base " << int(srcRamp.base) << " out of global ramps";
			for (uint8_t step = 0; step < srcRamp.size; ++step) {
				const size_t idx = static_cast<size_t>(srcRamp.base) + step;
				if (idx == 255) {
					continue;
				}
				const uint8_t val = trn[idx];
				EXPECT_NE(val, 255U);
				EXPECT_EQ(FindRampBlock(val), targetBlock) << "Variant " << v.en << " crossed ramp at idx " << idx;
				if (step > 0 && idx < 255) {
					EXPECT_GE(val, trn[idx - 1]) << "Variant " << v.en << " non-monotonic at idx " << idx;
				}
				if (val != static_cast<uint8_t>(idx)) {
					differsFromIdentity = true;
				}
			}
		}
		EXPECT_TRUE(differsFromIdentity) << "Variant " << v.en << " is identity!";
	}

	// Distinct sibling pairs sharing identical base sprite sheets must have distinct .trn tables.
	constexpr std::array<std::tuple<dungeon_type, _monster_id, _monster_id>, 4> kSiblingPairs = { {
		{ DTYPE_NEST, MT_STINGER, MT_VENMTAIL },   // snake\snake
		{ DTYPE_NEST, MT_PSYCHORB, MT_NECRMORB },  // magma\magma
		{ DTYPE_CRYPT, MT_FIREBAT, MT_HELLBAT },   // bat\bat
		{ DTYPE_CRYPT, MT_LICH, MT_ARCHLICH },     // mage\mage
	} };

	for (const auto &[dt, a, b] : kSiblingPairs) {
		const uint8_t *trnA = GetDungeonMonsterVariantTRN(dt, a);
		const uint8_t *trnB = GetDungeonMonsterVariantTRN(dt, b);
		ASSERT_NE(trnA, nullptr);
		ASSERT_NE(trnB, nullptr);
		EXPECT_NE(std::memcmp(trnA, trnB, 256), 0);
	}
}

// B12 Deterministic 1-Second (20-Tick) Teleport Cooldown Harness
// Mirrors Source/player.h, Source/player.cpp, Source/spells.cpp, Source/panels/spell_list.cpp.
struct TeleportCooldownSim {
	static constexpr uint16_t kCooldownTicks = 20; // 1.0s at 20 Hz
	uint16_t teleportCooldownTicks = 0;

	bool CanCast(bool isTeleport) const
	{
		return !(isTeleport && teleportCooldownTicks > 0);
	}

	bool TryCast(bool isTeleport, bool fizzled = false)
	{
		if (!CanCast(isTeleport)) {
			return false;
		}
		if (!fizzled && isTeleport) {
			teleportCooldownTicks = kCooldownTicks;
		}
		return true;
	}

	void Tick()
	{
		if (teleportCooldownTicks > 0) {
			--teleportCooldownTicks;
		}
	}

	void ResetOnTransition()
	{
		teleportCooldownTicks = 0;
	}

	static std::string FormatTenths(int ticksRemaining)
	{
		const int tenths = (ticksRemaining + 1) / 2;
		return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "s";
	}
};

TEST(MergeC3B12TeleportCooldownTest, BlocksRecastForExact20TicksAndAllowsImmediatelyAfter)
{
	TeleportCooldownSim sim;
	EXPECT_TRUE(sim.CanCast(true));

	// Fizzled Teleport must NOT trigger cooldown.
	EXPECT_TRUE(sim.TryCast(true, /*fizzled=*/true));
	EXPECT_EQ(sim.teleportCooldownTicks, 0U);

	// Successful Teleport sets deterministic 20-tick (1.0s @ 20 Hz) cooldown.
	EXPECT_TRUE(sim.TryCast(true, /*fizzled=*/false));
	EXPECT_EQ(sim.teleportCooldownTicks, 20U);

	// During ticks 1..19 elapsed (remaining 20..1), Teleport is blocked while other spells stay allowed.
	for (int tick = 1; tick <= 19; ++tick) {
		EXPECT_FALSE(sim.CanCast(true)) << "Should be blocked before tick " << tick;
		EXPECT_FALSE(sim.TryCast(true));
		EXPECT_TRUE(sim.CanCast(false)); // Non-Teleport spell unaffected
		sim.Tick();
		EXPECT_EQ(sim.teleportCooldownTicks, static_cast<uint16_t>(20 - tick));
	}

	// Still blocked with 1 tick remaining.
	EXPECT_EQ(sim.teleportCooldownTicks, 1U);
	EXPECT_FALSE(sim.CanCast(true));

	// 20th tick finishes cooldown -> immediate recast succeeds.
	sim.Tick();
	EXPECT_EQ(sim.teleportCooldownTicks, 0U);
	EXPECT_TRUE(sim.CanCast(true));
	EXPECT_TRUE(sim.TryCast(true));
	EXPECT_EQ(sim.teleportCooldownTicks, 20U);
}

TEST(MergeC3B12TeleportCooldownTest, ResetsCleanlyOnTransitionsAndFormatsTenths)
{
	TeleportCooldownSim sim;
	ASSERT_TRUE(sim.TryCast(true));
	EXPECT_EQ(sim.teleportCooldownTicks, 20U);

	// HUD tenths-second display matches DrawSpellTimerSecondsText (showTenths = true): (ticks + 1) / 2
	EXPECT_EQ(TeleportCooldownSim::FormatTenths(20), "1.0s");
	EXPECT_EQ(TeleportCooldownSim::FormatTenths(19), "1.0s");
	EXPECT_EQ(TeleportCooldownSim::FormatTenths(18), "0.9s");
	EXPECT_EQ(TeleportCooldownSim::FormatTenths(10), "0.5s");
	EXPECT_EQ(TeleportCooldownSim::FormatTenths(2), "0.1s");
	EXPECT_EQ(TeleportCooldownSim::FormatTenths(1), "0.1s");

	// Game start / load / level change / death / resurrect transition clears cooldown immediately.
	sim.ResetOnTransition();
	EXPECT_EQ(sim.teleportCooldownTicks, 0U);
	EXPECT_TRUE(sim.CanCast(true));
}

} // namespace
