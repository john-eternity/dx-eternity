/**
 * @file trn.hpp
 *
 * Contains most of trn logic
 */
#pragma once

#include <array>
#include <cstdint>

#include "levels/gendung.h"
#include "monstdat.h"
#include "player.h"
#include "utils/stdcompat/optional.hpp"
#include "utils/stdcompat/string_view.hpp"

namespace devilution {

struct SplitClassTRN {
	std::array<uint8_t, 256> head;
	std::array<uint8_t, 256> body;
	int headHeight;
	int armorTier;
	bool isHeavyTier;
	bool isDeath;
};

uint8_t *GetInfravisionTRN();
uint8_t *GetStoneTRN();
uint8_t *GetPauseTRN();
const uint8_t *GetSlayerLightTRN(int lightIndex);
const uint8_t *GetDungeonMonsterVariantTRN(dungeon_type dungeonType, _monster_id monsterId);
string_view GetDungeonMonsterVariantName(dungeon_type dungeonType, _monster_id monsterId);
const uint8_t *GetTormentDiabloTRN(_monster_id monsterId, _difficulty difficulty);
const uint8_t *GetAndarielTRN();
const uint8_t *GetAndarielGreenFireWallTRN();
const uint8_t *GetObsidianBalrogTRN();
const uint8_t *GetVenomfletchTRN();
const uint8_t *GetVenomfletchArrowTRN();
const uint8_t *GetDiabloFireBoneSpiritTRN();
const uint8_t *GetDefilerFireTRN();
const uint8_t *GetDefilerFirePuddleTRN();
/** Direction index in TownPortal CL2 for the steady continuous open swirling vortex (0 = open/close transition). */
constexpr uint8_t kReliquaryGoldenPortalAnimDir = 1;
const uint8_t *GetReliquaryGoldenPortalTRN();
const uint8_t *GetReliquaryTRNByName(string_view trnName);
std::optional<std::array<uint8_t, 256>> GetClassTRN(Player &player);
std::optional<SplitClassTRN> GetSplitClassTRN(Player &player, bool isDeath);

} // namespace devilution
