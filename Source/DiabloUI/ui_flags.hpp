#pragma once

#include <cstdint>

#include "utils/enum_traits.h"

namespace devilution {

enum class UiFlags : uint64_t {
	// clang-format off
	None               = 0,

	FontSize12         = 1ULL << 0,
	FontSize24         = 1ULL << 1,
	FontSize30         = 1ULL << 2,
	FontSize42         = 1ULL << 3,
	FontSize46         = 1ULL << 4,
	FontSizeDialog     = 1ULL << 5,

	ColorUiGold        = 1ULL << 6,
	ColorUiSilver      = 1ULL << 7,
	ColorUiGoldDark    = 1ULL << 8,
	ColorUiSilverDark  = 1ULL << 9,
	ColorDialogWhite   = 1ULL << 10,
	ColorYellow        = 1ULL << 11,
	ColorGold          = 1ULL << 12,
	ColorBlack         = 1ULL << 13,
	ColorWhite         = 1ULL << 14,
	ColorWhitegold     = 1ULL << 15,
	ColorRed           = 1ULL << 16,
	ColorBlue          = 1ULL << 17,
	ColorOrange        = 1ULL << 18,
	ColorButtonface    = 1ULL << 19,
	ColorButtonpushed  = 1ULL << 20,

	AlignCenter        = 1ULL << 21,
	AlignRight         = 1ULL << 22,
	VerticalCenter     = 1ULL << 23,

	KerningFitSpacing  = 1ULL << 24,

	ElementDisabled    = 1ULL << 25,
	ElementHidden      = 1ULL << 26,

	PentaCursor        = 1ULL << 27,
	TextCursor         = 1ULL << 28,
	Outlined           = 1ULL << 29,

	/** @brief Ensures that the if current element is active that the next element is also visible. */
	NeedsNextElement   = 1ULL << 30,
	ColorGreen         = 1ULL << 31,
	ColorPurple        = 1ULL << 32,
	// clang-format on
};
use_enum_as_flags(UiFlags);

} // namespace devilution
