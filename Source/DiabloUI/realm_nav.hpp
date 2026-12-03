#pragma once

#include <cstdint>

namespace devilution {

enum class RealmCharSelectOrigin : uint8_t {
	SinglePlayerOrLan = 0,
	RealmLogin = 1,
	RealmLobby = 2,
};

enum class RealmNavTarget : uint8_t {
	MainMenu = 0,
	RealmLogin = 1,
	RealmLobby = 2,
	PreviousLocalMenu = 3,
};

constexpr RealmNavTarget ResolveRealmCharSelectCancelTarget(RealmCharSelectOrigin origin) noexcept
{
	switch (origin) {
	case RealmCharSelectOrigin::RealmLogin:
		return RealmNavTarget::RealmLogin;
	case RealmCharSelectOrigin::RealmLobby:
		return RealmNavTarget::RealmLobby;
	case RealmCharSelectOrigin::SinglePlayerOrLan:
	default:
		return RealmNavTarget::PreviousLocalMenu;
	}
}

constexpr RealmNavTarget ResolveRealmLoginCancelTarget(bool enteredFromMainMenu) noexcept
{
	return enteredFromMainMenu
	    ? RealmNavTarget::MainMenu
	    : RealmNavTarget::PreviousLocalMenu;
}

} // namespace devilution
