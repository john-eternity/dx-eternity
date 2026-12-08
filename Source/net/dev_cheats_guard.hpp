#pragma once

#include <cctype>
#include <string_view>

namespace devilution::realm {

inline std::string_view TrimDevAsciiView(std::string_view input) noexcept
{
	while (!input.empty() && std::isspace(static_cast<unsigned char>(input.front())) != 0)
		input.remove_prefix(1);
	while (!input.empty() && std::isspace(static_cast<unsigned char>(input.back())) != 0)
		input.remove_suffix(1);
	return input;
}

inline bool AsciiCaseInsensitiveEquals(std::string_view a, std::string_view b) noexcept
{
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); ++i) {
		if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
			return false;
	}
	return true;
}

/**
 * @brief Hard loopback host check for compile-time DX_DEV_CHEATS=ON builds.
 *
 * Allows ONLY explicit loopback addresses: "127.0.0.1", "localhost", or "::1"
 * (with optional IPv6 brackets "[::1]"). Rejects all remote hostnames and IPs
 * (e.g. "dxeternity.net", "192.168.1.5", "8.8.8.8", "127.0.0.2").
 */
inline bool IsLoopbackRealmHost(std::string_view rawHost) noexcept
{
	std::string_view host = TrimDevAsciiView(rawHost);
	if (host.empty())
		return false;
	if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
		host.remove_prefix(1);
		host.remove_suffix(1);
		host = TrimDevAsciiView(host);
	}
	return host == "127.0.0.1"
	    || host == "::1"
	    || AsciiCaseInsensitiveEquals(host, "localhost");
}

enum class DevChatRoute {
	ForwardToServerDev,
	TryLocalDebug,
	NormalChat,
};

/**
 * @brief Classifies chat / quick-message input when DX_DEV_CHEATS=ON.
 *
 * - "/dev" or "/dev <args>" (case-insensitive) -> ForwardToServerDev (never swallowed locally).
 * - Other slash commands ("/w", "/who", "/trade", "/backup", "/help", ...) -> NormalChat.
 * - Non-slash text -> TryLocalDebug (evaluated against DevilutionX debug commands first;
 *   unmatched text falls through to NormalChat).
 */
inline DevChatRoute ClassifyDevChatCommand(std::string_view rawInput) noexcept
{
	const std::string_view trimmed = TrimDevAsciiView(rawInput);
	if (trimmed.empty())
		return DevChatRoute::NormalChat;

	if (trimmed.front() == '/') {
		if (trimmed.size() == 4 && AsciiCaseInsensitiveEquals(trimmed, "/dev"))
			return DevChatRoute::ForwardToServerDev;
		if (trimmed.size() > 4
		    && AsciiCaseInsensitiveEquals(trimmed.substr(0, 4), "/dev")
		    && std::isspace(static_cast<unsigned char>(trimmed[4])) != 0)
			return DevChatRoute::ForwardToServerDev;
		return DevChatRoute::NormalChat;
	}

	return DevChatRoute::TryLocalDebug;
}

/**
 * @brief Computes the maximum dungeon floor reachable via debug warp commands
 *        (`goto` / `changelevel`).
 *
 * DX:Eternity Closed Realm runs with `gbIsHellfire == false` while enabling
 * Hive (17..20) and Crypt (21..24) whenever Crypt/Hive assets are mounted.
 */
constexpr int DevWarpMaxLevel(bool isHellfire, bool hasCryptHiveAssets) noexcept
{
	return (isHellfire || hasCryptHiveAssets) ? 24 : 16;
}

} // namespace devilution::realm
