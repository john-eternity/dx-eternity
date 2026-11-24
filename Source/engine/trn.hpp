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
	bool isHeavyTier;
};

uint8_t *GetInfravisionTRN();
uint8_t *GetStoneTRN();
uint8_t *GetPauseTRN();
std::optional<std::array<uint8_t, 256>> GetClassTRN(Player &player);
std::optional<SplitClassTRN> GetSplitClassTRN(Player &player, bool isDeath);

} // namespace devilution
