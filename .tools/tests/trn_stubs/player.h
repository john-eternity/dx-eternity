#pragma once
#include <cstdint>
namespace devilution {
enum class HeroClass : uint8_t {
	Warrior,
	Rogue,
	Sorcerer,
	Monk,
	Bard,
	Barbarian,
};
struct Player {
	HeroClass _pClass = HeroClass::Warrior;
	uint8_t _pgfxnum = 0;
};
} // namespace devilution
