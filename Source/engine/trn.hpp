/**
 * @file trn.hpp
 *
 * Contains most of trn logic
 */
#pragma once

#include <array>
#include <cstdint>

#include "player.h"
#include "utils/stdcompat/optional.hpp"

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
std::optional<std::array<uint8_t, 256>> GetClassTRN(Player &player);
std::optional<SplitClassTRN> GetSplitClassTRN(Player &player, bool isDeath);

} // namespace devilution
