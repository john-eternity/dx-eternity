#include <cstdio>
#include <cstdlib>

#include "net/dev_cheats_guard.hpp"

#define CHECK(expr)                                                                                  \
	do {                                                                                             \
		if (!(expr)) {                                                                               \
			std::fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #expr);                    \
			std::exit(1);                                                                            \
		}                                                                                            \
	} while (false)

int main()
{
	using devilution::realm::ClassifyDevChatCommand;
	using devilution::realm::DevChatRoute;
	using devilution::realm::IsLoopbackRealmHost;

	// 1. Loopback-only host enforcement: ONLY 127.0.0.1, localhost, and ::1 (or [::1]) are permitted.
	CHECK(IsLoopbackRealmHost("127.0.0.1"));
	CHECK(IsLoopbackRealmHost("  127.0.0.1  "));
	CHECK(IsLoopbackRealmHost("localhost"));
	CHECK(IsLoopbackRealmHost("LOCALHOST"));
	CHECK(IsLoopbackRealmHost("LocalHost"));
	CHECK(IsLoopbackRealmHost("::1"));
	CHECK(IsLoopbackRealmHost("[::1]"));
	CHECK(IsLoopbackRealmHost(" [::1] "));

	// Remote, LAN, non-exact loopback, spoofed, and empty hosts MUST be rejected.
	CHECK(!IsLoopbackRealmHost("dxeternity.net"));
	CHECK(!IsLoopbackRealmHost("play.dxeternity.net"));
	CHECK(!IsLoopbackRealmHost("192.168.1.5"));
	CHECK(!IsLoopbackRealmHost("10.0.0.1"));
	CHECK(!IsLoopbackRealmHost("8.8.8.8"));
	CHECK(!IsLoopbackRealmHost("0.0.0.0"));
	CHECK(!IsLoopbackRealmHost("127.0.0.2"));
	CHECK(!IsLoopbackRealmHost("127.0.0.1.evil.com"));
	CHECK(!IsLoopbackRealmHost("localhost.evil.com"));
	CHECK(!IsLoopbackRealmHost("evil-localhost"));
	CHECK(!IsLoopbackRealmHost("::2"));
	CHECK(!IsLoopbackRealmHost(""));
	CHECK(!IsLoopbackRealmHost("   "));

	// 2. /dev pass-through vs local debug command vs standard slash command routing.
	CHECK(ClassifyDevChatCommand("/dev") == DevChatRoute::ForwardToServerDev);
	CHECK(ClassifyDevChatCommand("/dev level 40") == DevChatRoute::ForwardToServerDev);
	CHECK(ClassifyDevChatCommand("  /DEV give gold 10000  ") == DevChatRoute::ForwardToServerDev);
	CHECK(ClassifyDevChatCommand("/Dev\tspawn andariel") == DevChatRoute::ForwardToServerDev);

	// Unrelated slash commands must NOT be hijacked as /dev or swallowed by local debug commands.
	CHECK(ClassifyDevChatCommand("/device") == DevChatRoute::NormalChat);
	CHECK(ClassifyDevChatCommand("/w Alice hello") == DevChatRoute::NormalChat);
	CHECK(ClassifyDevChatCommand("/who") == DevChatRoute::NormalChat);
	CHECK(ClassifyDevChatCommand("/trade Bob") == DevChatRoute::NormalChat);
	CHECK(ClassifyDevChatCommand("/backup") == DevChatRoute::NormalChat);
	CHECK(ClassifyDevChatCommand("/help") == DevChatRoute::NormalChat);

	// Local DevilutionX debug commands (and F5-F8/F9-F12 quick messages) route to local debug check first.
	CHECK(ClassifyDevChatCommand("god") == DevChatRoute::TryLocalDebug);
	CHECK(ClassifyDevChatCommand("changelevel 24") == DevChatRoute::TryLocalDebug);
	CHECK(ClassifyDevChatCommand("goto 24") == DevChatRoute::TryLocalDebug);
	CHECK(ClassifyDevChatCommand("spawn succubus") == DevChatRoute::TryLocalDebug);
	CHECK(ClassifyDevChatCommand("spawnu andariel") == DevChatRoute::TryLocalDebug);
	CHECK(ClassifyDevChatCommand("fill") == DevChatRoute::TryLocalDebug);
	CHECK(ClassifyDevChatCommand("") == DevChatRoute::NormalChat);
	CHECK(ClassifyDevChatCommand("   ") == DevChatRoute::NormalChat);

	// 3. Debug warp upper floor cap: Closed Realm sets gbIsHellfire == false while enabling Crypt/Hive via HasCryptHiveAssets().
	using devilution::realm::DevWarpMaxLevel;
	CHECK(DevWarpMaxLevel(/*isHellfire=*/false, /*hasCryptHiveAssets=*/true) == 24);
	CHECK(DevWarpMaxLevel(/*isHellfire=*/false, /*hasCryptHiveAssets=*/false) == 16);
	CHECK(DevWarpMaxLevel(/*isHellfire=*/true, /*hasCryptHiveAssets=*/false) == 24);
	CHECK(DevWarpMaxLevel(/*isHellfire=*/true, /*hasCryptHiveAssets=*/true) == 24);

	std::printf("ALL DEV-1 LOOPBACK, CHAT ROUTING & WARP CAP TESTS PASSED\n");
	return 0;
}
