#include <cstdint>
#include <cstring>
#include <string>

#include <gtest/gtest.h>

#include "DiabloUI/ui_item.h"
#include "net/realm_client.h"
#include "options.h"
#include "utils/utf8.hpp"

namespace devilution {
namespace {

TEST(ServerIpDialogRoomTest, MaxLengthConstantSupportsDnsHostnamesAndFitsOptionBuffer)
{
	static_assert(RealmClient::kMaxRealmHostInputLength >= 64U, "Server IP prompt max length must be at least 64");
	static_assert(RealmClient::kMaxRealmHostInputLength <= sizeof(sgOptions.Network.szRealmHost) - 1U, "Server IP prompt max length must fit szRealmHost with NUL");

	EXPECT_GE(RealmClient::kMaxRealmHostInputLength, 64U);
	EXPECT_LE(RealmClient::kMaxRealmHostInputLength, sizeof(sgOptions.Network.szRealmHost) - 1U);

	const std::string kHostOnly = "realm.dxeternity.net";
	const std::string kHostWithPort = "realm.dxeternity.net:6112";
	EXPECT_EQ(kHostOnly.size(), 20U);
	EXPECT_EQ(kHostWithPort.size(), 25U);
	EXPECT_LE(kHostOnly.size(), RealmClient::kMaxRealmHostInputLength);
	EXPECT_LE(kHostWithPort.size(), RealmClient::kMaxRealmHostInputLength);

	char hostBuf[RealmClient::kMaxRealmHostInputLength + 1] {};
	CopyUtf8(hostBuf, kHostOnly, sizeof(hostBuf));
	EXPECT_STREQ(hostBuf, kHostOnly.c_str());

	std::memset(hostBuf, 0, sizeof(hostBuf));
	CopyUtf8(hostBuf, kHostWithPort, sizeof(hostBuf));
	EXPECT_STREQ(hostBuf, kHostWithPort.c_str());
}

TEST(ServerIpDialogRoomTest, ParseRealmHostPortHandlesDnsAndIpv4WithoutTruncation)
{
	std::string outHost;
	uint16_t outPort = 0;

	ASSERT_TRUE(RealmClient::ParseRealmHostPort("realm.dxeternity.net", 6112, outHost, outPort));
	EXPECT_EQ(outHost, "realm.dxeternity.net");
	EXPECT_EQ(outPort, 6112U);

	ASSERT_TRUE(RealmClient::ParseRealmHostPort("realm.dxeternity.net:6112", 4000, outHost, outPort));
	EXPECT_EQ(outHost, "realm.dxeternity.net");
	EXPECT_EQ(outPort, 6112U);

	ASSERT_TRUE(RealmClient::ParseRealmHostPort("sub-1.realm.dxeternity.net:4000", 6112, outHost, outPort));
	EXPECT_EQ(outHost, "sub-1.realm.dxeternity.net");
	EXPECT_EQ(outPort, 4000U);

	ASSERT_TRUE(RealmClient::ParseRealmHostPort("REALM.DXETERNITY.NET:6112", 4000, outHost, outPort));
	EXPECT_EQ(outHost, "REALM.DXETERNITY.NET");
	EXPECT_EQ(outPort, 6112U);

	ASSERT_TRUE(RealmClient::ParseRealmHostPort("89.144.32.160", 6112, outHost, outPort));
	EXPECT_EQ(outHost, "89.144.32.160");
	EXPECT_EQ(outPort, 6112U);

	ASSERT_TRUE(RealmClient::ParseRealmHostPort("89.144.32.160:6112", 4000, outHost, outPort));
	EXPECT_EQ(outHost, "89.144.32.160");
	EXPECT_EQ(outPort, 6112U);
}

TEST(ServerIpDialogRoomTest, ParseRealmHostPortTrimsWhitespaceAndRejectsEmpty)
{
	std::string outHost = "sentinel";
	uint16_t outPort = 0;

	EXPECT_FALSE(RealmClient::ParseRealmHostPort("   \t\r\n  ", 6112, outHost, outPort));
	EXPECT_TRUE(outHost.empty());
	EXPECT_EQ(outPort, 6112U);

	ASSERT_TRUE(RealmClient::ParseRealmHostPort("  realm.dxeternity.net:6112  ", 4000, outHost, outPort));
	EXPECT_EQ(outHost, "realm.dxeternity.net");
	EXPECT_EQ(outPort, 6112U);
}

TEST(ServerIpDialogRoomTest, EnterServerIpEditSuppressesPentagramsAndFitsInsideDialogFrame)
{
	char hostBuf[RealmClient::kMaxRealmHostInputLength + 1] = "realm.dxeternity.net:6112";
	const SDL_Rect rectDefault = { 305, 314, 285, 33 };
	const SDL_Rect rectServerIp = { 275, 314, 335, 33 };

	// Default UiEdit keeps spinning pentagrams enabled.
	UiEdit defaultEdit("Default", hostBuf, RealmClient::kMaxRealmHostInputLength, false, rectDefault, UiFlags::FontSize24 | UiFlags::ColorUiGold, false);
	EXPECT_FALSE(defaultEdit.m_hidePentagrams);

	// Enter Server IP edit suppresses spinning pentagrams and stays inside the 640px modal frame.
	const UiFlags serverIpFlags = UiFlags::AlignCenter | UiFlags::FontSize12 | UiFlags::VerticalCenter | UiFlags::ColorUiGold;
	UiEdit serverIpEdit("Enter Server IP", hostBuf, RealmClient::kMaxRealmHostInputLength, false, rectServerIp, serverIpFlags, false, true);
	EXPECT_TRUE(serverIpEdit.m_hidePentagrams);
	EXPECT_EQ(serverIpEdit.GetFlags(), serverIpFlags);
	EXPECT_LE(rectServerIp.x + rectServerIp.w, 640);
	EXPECT_GE(rectServerIp.w - 2 * 12, 300); // Padded inner width (311px) fits FontSize12 host:port cleanly
}

} // namespace
} // namespace devilution

