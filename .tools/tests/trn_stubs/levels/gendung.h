#pragma once
#include <cstdint>
namespace devilution {
enum dungeon_type : uint8_t {
	DTYPE_TOWN,
	DTYPE_CATHEDRAL,
	DTYPE_CATACOMBS,
	DTYPE_CAVES,
	DTYPE_HELL,
	DTYPE_NEST,
	DTYPE_CRYPT,
	DTYPE_NONE = 0xFF,
};
enum _difficulty : uint8_t {
	DIFF_NORMAL,
	DIFF_NIGHTMARE,
	DIFF_HELL,
	DIFF_TORMENT,
	DIFF_LAST = DIFF_TORMENT,
};
} // namespace devilution
