#pragma once
#include <array>
#include <cstdint>
namespace devilution {
constexpr size_t NumLightingLevels = 16;
extern std::array<uint8_t, 256> InfravisionTable;
extern std::array<uint8_t, 256> StoneTable;
extern std::array<uint8_t, 256> PauseTable;
} // namespace devilution
