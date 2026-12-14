#include "net/realm_client.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <SDL.h>
#include <fmt/format.h>
#include <sodium.h>
#ifdef DX_DEV_CHEATS
#include "net/dev_cheats_guard.hpp"
#endif

#include "DiabloUI/eternity_lobby.hpp"
#include "config.h"
#include "cursor.h"
#include "effects.h"
#include "engine/random.hpp"
#include "inv.h"
#include "itemdat.h"
#include "items.h"
#include "loadsave.h"
#include "menu.h"
#include "monstdat.h"
#include "msg.h"
#include "multi.h"
#include "options.h"
#include "pack.h"
#include "pfile.h"
#include "player.h"
#include "plrmsg.h"
#include "qol/stash.h"
#include "realm/dx_eternity_guard.h"
#include "spelldat.h"
#include "utils/log.hpp"
#include "utils/paths.h"
#include "utils/str_cat.hpp"

namespace devilution {

bool gbIsClosedRealm = false;

namespace {

char gLastRealmTraceStep[512] = "Startup";

// Matches Server/net/packet_codec.cpp GetDefaultHandshakeKey() (pre-AEAD framing bootstrap key only)
constexpr std::array<uint8_t, 32> DefaultHandshakeKey = {
	0x44, 0x58, 0x2D, 0x45, 0x54, 0x45, 0x52, 0x4E,
	0x49, 0x54, 0x59, 0x2D, 0x52, 0x45, 0x41, 0x4C,
	0x4D, 0x2D, 0x56, 0x31, 0x2D, 0x48, 0x41, 0x4E,
	0x44, 0x53, 0x48, 0x41, 0x4B, 0x45, 0x2D, 0x4B
};

DxGuardPlayerStatSnapshot BuildGuardStatSnapshot(const Player &player) noexcept
{
	DxGuardPlayerStatSnapshot snap {};
	snap.pGold = static_cast<int32_t>(player._pGold);
	snap.pExperience = static_cast<int32_t>(player._pExperience);
	snap.pBaseStr = static_cast<int32_t>(player._pBaseStr);
	snap.pBaseMag = static_cast<int32_t>(player._pBaseMag);
	snap.pBaseDex = static_cast<int32_t>(player._pBaseDex);
	snap.pBaseVit = static_cast<int32_t>(player._pBaseVit);
	snap.pLevel = static_cast<int32_t>(player._pLevel);
	snap.pStatPts = static_cast<int32_t>(player._pStatPts);
	snap.pDiabloKillLevel = static_cast<uint32_t>(player.pDiabloKillLevel);
	return snap;
}

bool EnsureWinsockInitialized() noexcept
{
#ifdef _WIN32
	static std::once_flag wsaOnce;
	static bool wsaOk = false;
	std::call_once(wsaOnce, []() {
		WSADATA wsa {};
		wsaOk = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
	});
	return wsaOk;
#else
	return true;
#endif
}

bool SetSocketNonBlocking(uintptr_t sock, bool nonBlocking) noexcept
{
	if (sock == ~uintptr_t(0))
		return false;
#ifdef _WIN32
	u_long mode = nonBlocking ? 1UL : 0UL;
	return ::ioctlsocket(static_cast<SOCKET>(sock), FIONBIO, &mode) == 0;
#else
	const int flags = ::fcntl(static_cast<int>(sock), F_GETFL, 0);
	if (flags < 0)
		return false;
	const int newFlags = nonBlocking ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
	return ::fcntl(static_cast<int>(sock), F_SETFL, newFlags) == 0;
#endif
}

void CloseRawSocketHandle(uintptr_t &sock)
{
	if (sock == ~uintptr_t(0))
		return;
#ifdef _WIN32
	const SOCKET s = static_cast<SOCKET>(sock);
	::shutdown(s, SD_BOTH);
	::closesocket(s);
#else
	const int s = static_cast<int>(sock);
	::shutdown(s, SHUT_RDWR);
	::close(s);
#endif
	sock = ~uintptr_t(0);
}

bool IsAllZeroBytes(const uint8_t *buf, std::size_t len) noexcept
{
	return sodium_is_zero(buf, len) != 0;
}

struct ScopedSodiumZero {
	void *ptr;
	std::size_t len;
	ScopedSodiumZero(void *p, std::size_t n) noexcept
	    : ptr(p)
	    , len(n)
	{
	}
	~ScopedSodiumZero()
	{
		if (ptr != nullptr && len > 0)
			sodium_memzero(ptr, len);
	}
};

std::string FormatHexBytes32(const uint8_t bytes[32])
{
	static constexpr char kHex[] = "0123456789abcdef";
	std::string out(64, '0');
	for (std::size_t i = 0; i < 32; ++i) {
		out[i * 2] = kHex[(bytes[i] >> 4U) & 0x0FU];
		out[i * 2 + 1] = kHex[bytes[i] & 0x0FU];
	}
	return out;
}

// Manual PE .text hashing and plaintext attestation HMAC removed (GUARD-INT-C):
// All attestation proofs and on-disk PE .text BLAKE2b-256 hashes are delegated strictly
// to private dx-eternity-guard (`DxGuard_BuildAttestationHandshakeV2` / `DxGuard_ComputeOnDiskTextHash`).

// Deterministic 24-byte XChaCha20-Poly1305 IETF nonce matching Server 0.8c bit-for-bit:
// [0..7]   "DXER2C2S" (client->server) or "DXER2S2C" (server->client)
// [8..15]  uint64_t(sequenceNumber) little-endian
// [16..19] serverNonce[0..3]
// [20..23] clientNonce[0..3]
void BuildAeadPacketNonce(
    bool clientToServer,
    uint32_t sequenceNumber,
    const uint8_t serverNonce[32],
    const uint8_t clientNonce[32],
    uint8_t outNonce[realm::PacketAeadNonceSize]) noexcept
{
	static constexpr uint8_t kC2S[8] = { 'D', 'X', 'E', 'R', '2', 'C', '2', 'S' };
	static constexpr uint8_t kS2C[8] = { 'D', 'X', 'E', 'R', '2', 'S', '2', 'C' };
	std::memcpy(outNonce, clientToServer ? kC2S : kS2C, 8);
	const uint64_t seq64 = static_cast<uint64_t>(sequenceNumber);
	outNonce[8] = static_cast<uint8_t>(seq64 & 0xFFULL);
	outNonce[9] = static_cast<uint8_t>((seq64 >> 8U) & 0xFFULL);
	outNonce[10] = static_cast<uint8_t>((seq64 >> 16U) & 0xFFULL);
	outNonce[11] = static_cast<uint8_t>((seq64 >> 24U) & 0xFFULL);
	outNonce[12] = static_cast<uint8_t>((seq64 >> 32U) & 0xFFULL);
	outNonce[13] = static_cast<uint8_t>((seq64 >> 40U) & 0xFFULL);
	outNonce[14] = static_cast<uint8_t>((seq64 >> 48U) & 0xFFULL);
	outNonce[15] = static_cast<uint8_t>((seq64 >> 56U) & 0xFFULL);
	std::memcpy(outNonce + 16, serverNonce, 4);
	std::memcpy(outNonce + 20, clientNonce, 4);
}

void ComputePacketMac(
    const realm::RealmPacketHeader &hdr,
    const uint8_t *payload,
    std::size_t payloadLen,
    const uint8_t key[32],
    uint8_t outMac[realm::PacketMacSize])
{
	realm::RealmPacketHeader canonicalHeader = hdr;
	std::memset(canonicalHeader.mac, 0, sizeof(canonicalHeader.mac));
	crypto_generichash_state st {};
	crypto_generichash_init(&st, key, 32, realm::PacketMacSize);
	crypto_generichash_update(&st, reinterpret_cast<const unsigned char *>(&canonicalHeader), sizeof(canonicalHeader));
	if (payload != nullptr && payloadLen > 0)
		crypto_generichash_update(&st, payload, payloadLen);
	crypto_generichash_final(&st, outMac, realm::PacketMacSize);
}

// (Blocking socket SendAllBytes/RecvAllBytes removed in PERF-01: all TCP I/O runs non-blocking on workerThread_)

void CopyItemPackToRealm(const ItemPack &src, realm::PkItemStruct &dst)
{
	static_assert(sizeof(ItemPack) == sizeof(realm::PkItemStruct), "ItemPack and PkItemStruct must match in size");
	std::memcpy(&dst, &src, sizeof(realm::PkItemStruct));
}

void CopyRealmToItemPack(const realm::PkItemStruct &src, ItemPack &dst)
{
	static_assert(sizeof(ItemPack) == sizeof(realm::PkItemStruct), "ItemPack and PkItemStruct must match in size");
	std::memcpy(&dst, &src, sizeof(ItemPack));
}

std::optional<Point> UnpackDropAndSpawnFloorItem(const realm::RealmCmdGItem &gitem, Point fallbackPos)
{
	ItemPack pk {};
	pk.iSeed = gitem.dwSeed;
	pk.iCreateInfo = gitem.wCI;
	pk.idx = gitem.wIndx;
	pk.bId = gitem.bId;
	pk.bDur = gitem.bDur;
	pk.bMDur = gitem.bMDur;
	pk.bCh = gitem.bCh;
	pk.bMCh = gitem.bMCh;
	pk.wValue = gitem.wValue;
	pk.dwBuff = gitem.dwBuff;

	// Preserve deterministic LCG state so unpacking server-minted drops on the
	// authoritative killer/opener never perturbs lockstep RNG vs peers on the floor.
	const uint32_t savedRngState = GetLCGEngineState();
	Item tempItem {};
	Player fallbackPlayer {};
	const Player &refPlayer = MyPlayer != nullptr ? *MyPlayer : (!Players.empty() ? Players[0] : fallbackPlayer);
	UnPackItem(pk, refPlayer, tempItem, true);
	SetRndSeed(static_cast<int32_t>(savedRngState));
	if (tempItem.isEmpty())
		return std::nullopt;
	tempItem._iStatFlag = (!Players.empty() && MyPlayerId < Players.size()) ? Players[MyPlayerId].CanUseItem(tempItem) : true;
	Point pos { gitem.x, gitem.y };
	if (!InDungeonBounds(pos))
		pos = fallbackPos;
	if (!InDungeonBounds(pos))
		return std::nullopt;
	const int ii = AllocateItem();
	if (ii < 0)
		return std::nullopt;
	Items[ii] = tempItem;
	Items[ii].position = { 0, 0 };
	if (CanPut(pos)) {
		Items[ii].position = pos;
		dItem[pos.x][pos.y] = ii + 1;
	} else {
		const uint32_t placementRngState = GetLCGEngineState();
		GetSuperItemSpace(pos, static_cast<int8_t>(ii));
		SetRndSeed(static_cast<int32_t>(placementRngState));
		if (!InDungeonBounds(Items[ii].position) || dItem[Items[ii].position.x][Items[ii].position.y] != ii + 1) {
			for (int activeIdx = 0; activeIdx < ActiveItemCount; ++activeIdx) {
				if (ActiveItems[activeIdx] == ii) {
					DeleteItem(activeIdx);
					break;
				}
			}
			return std::nullopt;
		}
	}
	RespawnItem(Items[ii], true);
	// Broadcast server-minted floor item to co-op peers on the same floor and record floor delta.
	if (gbIsMultiplayer)
		NetSendCmdPItem(false, CMD_SPAWNITEM, Items[ii].position, Items[ii]);
	return Items[ii].position;
}

realm::RealmOpcode GetExpectedResponseOpcode(realm::RealmOpcode reqOpcode)
{
	switch (reqOpcode) {
	case realm::RealmOpcode::OP_PING:
		return realm::RealmOpcode::OP_PONG;
	case realm::RealmOpcode::OP_AUTH_CHALLENGE_REQ:
		return realm::RealmOpcode::OP_AUTH_CHALLENGE_RESP;
	case realm::RealmOpcode::OP_ATTEST_HANDSHAKE_REQ:
		return realm::RealmOpcode::OP_ATTEST_HANDSHAKE_RESP;
	case realm::RealmOpcode::OP_AUTH_REGISTER_REQ:
	case realm::RealmOpcode::OP_AUTH_LOGIN_REQ:
	case realm::RealmOpcode::OP_AUTH_RESUME_REQ:
		return realm::RealmOpcode::OP_AUTH_RESULT;
	case realm::RealmOpcode::OP_HERO_LIST_REQ:
		return realm::RealmOpcode::OP_HERO_LIST_RESP;
	case realm::RealmOpcode::OP_HERO_CREATE_REQ:
		return realm::RealmOpcode::OP_HERO_CREATE_RESP;
	case realm::RealmOpcode::OP_HERO_DELETE_REQ:
		return realm::RealmOpcode::OP_HERO_DELETE_RESP;
	case realm::RealmOpcode::OP_HERO_LOAD_REQ:
		return realm::RealmOpcode::OP_HERO_LOAD_RESP;
	case realm::RealmOpcode::OP_HERO_SAVE_REQ:
		return realm::RealmOpcode::OP_HERO_SAVE_RESP;
	case realm::RealmOpcode::OP_STASH_LOAD_REQ:
		return realm::RealmOpcode::OP_STASH_LOAD_RESP;
	case realm::RealmOpcode::OP_STASH_SAVE_REQ:
		return realm::RealmOpcode::OP_STASH_SAVE_RESP;
	case realm::RealmOpcode::OP_GAME_LIST_REQ:
		return realm::RealmOpcode::OP_GAME_LIST_RESP;
	case realm::RealmOpcode::OP_GAME_CREATE_REQ:
		return realm::RealmOpcode::OP_GAME_CREATE_RESP;
	case realm::RealmOpcode::OP_GAME_JOIN_REQ:
		return realm::RealmOpcode::OP_GAME_JOIN_RESP;
	case realm::RealmOpcode::OP_FLOOR_TRANSITION_REQ:
		return realm::RealmOpcode::OP_FLOOR_TRANSITION_RESP;
	case realm::RealmOpcode::OP_MONSTER_DROP_REQ:
		return realm::RealmOpcode::OP_MONSTER_DROP_RESP;
	case realm::RealmOpcode::OP_CHEST_DROP_REQ:
		return realm::RealmOpcode::OP_CHEST_DROP_RESP;
	case realm::RealmOpcode::OP_ITEM_PICKUP_REQ:
		return realm::RealmOpcode::OP_ITEM_PICKUP_RESP;
	case realm::RealmOpcode::OP_ITEM_DROP_REQ:
		return realm::RealmOpcode::OP_ITEM_DROP_RESP;
	case realm::RealmOpcode::OP_SHOP_BUY_REQ:
		return realm::RealmOpcode::OP_SHOP_BUY_RESP;
	case realm::RealmOpcode::OP_ITEM_REPAIR_REQ:
		return realm::RealmOpcode::OP_ITEM_REPAIR_RESP;
	case realm::RealmOpcode::OP_SHOP_SELL_REQ:
		return realm::RealmOpcode::OP_SHOP_SELL_RESP;
	case realm::RealmOpcode::OP_TRADE_REQUEST_REQ:
		return realm::RealmOpcode::OP_TRADE_REQUEST_RESP;
	case realm::RealmOpcode::OP_TRADE_SET_OFFER_REQ:
		return realm::RealmOpcode::OP_TRADE_UPDATE_NOTIFY;
	case realm::RealmOpcode::OP_TRADE_CONFIRM_REQ:
		return realm::RealmOpcode::OP_TRADE_FINALIZE_RESP;
	case realm::RealmOpcode::OP_TRADE_CANCEL_REQ:
		return realm::RealmOpcode::OP_TRADE_CANCEL_RESP;
	case realm::RealmOpcode::OP_CHAT_JOIN_CHANNEL_REQ:
		return realm::RealmOpcode::OP_CHAT_JOIN_CHANNEL_RESP;
	case realm::RealmOpcode::OP_CHAT_SEND_REQ:
		return realm::RealmOpcode::OP_CHAT_SEND_RESP;
	case realm::RealmOpcode::OP_CHAT_POLL_REQ:
		return realm::RealmOpcode::OP_CHAT_POLL_RESP;
	case realm::RealmOpcode::OP_REALM_STATS_REQ:
		return realm::RealmOpcode::OP_REALM_STATS_RESP;
	case realm::RealmOpcode::OP_POLL_GET_ACTIVE_REQ:
		return realm::RealmOpcode::OP_POLL_GET_ACTIVE_RESP;
	case realm::RealmOpcode::OP_POLL_VOTE_REQ:
		return realm::RealmOpcode::OP_POLL_VOTE_RESP;
	case realm::RealmOpcode::OP_FRIEND_LIST_REQ:
		return realm::RealmOpcode::OP_FRIEND_LIST_RESP;
	case realm::RealmOpcode::OP_FRIEND_ACTION_REQ:
		return realm::RealmOpcode::OP_FRIEND_ACTION_RESP;
	case realm::RealmOpcode::OP_CHAT_ROSTER_PINGS_REQ:
		return realm::RealmOpcode::OP_CHAT_ROSTER_PINGS_RESP;
	case realm::RealmOpcode::OP_SERVER_TIME_REQ:
		return realm::RealmOpcode::OP_SERVER_TIME_RESP;
	case realm::RealmOpcode::OP_SERVER_INFO_REQ:
		return realm::RealmOpcode::OP_SERVER_INFO_RESP;
	default:
		return static_cast<realm::RealmOpcode>(static_cast<uint16_t>(reqOpcode) + 1U);
	}
}

bool IsKnownAsyncServerPushOpcode(realm::RealmOpcode op) noexcept
{
	switch (op) {
	case realm::RealmOpcode::OP_GAME_RELAY_PACKET_NOTIFY:
	case realm::RealmOpcode::OP_GAME_RELAY_PEERS_NOTIFY:
	case realm::RealmOpcode::OP_TRADE_REQUEST_RESP:
	case realm::RealmOpcode::OP_TRADE_UPDATE_NOTIFY:
	case realm::RealmOpcode::OP_TRADE_FINALIZE_RESP:
	case realm::RealmOpcode::OP_TRADE_CANCEL_RESP:
	case realm::RealmOpcode::OP_TRADE_INCOMING_NOTIFY:
	case realm::RealmOpcode::OP_TRADE_CANCEL_NOTIFY:
	case realm::RealmOpcode::OP_CHAT_CHANNEL_ROSTER_NOTIFY:
	case realm::RealmOpcode::OP_WARDEN_CHALLENGE_REQ:
	case realm::RealmOpcode::OP_WARDEN_VERDICT_RESP:
		return true;
	default:
		return false;
	}
}

bool ContainsAsciiCaseInsensitive(std::string_view haystack, std::string_view needle) noexcept
{
	if (needle.empty() || haystack.size() < needle.size())
		return false;
	for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
		bool match = true;
		for (std::size_t j = 0; j < needle.size(); ++j) {
			unsigned char a = static_cast<unsigned char>(haystack[i + j]);
			unsigned char b = static_cast<unsigned char>(needle[j]);
			if (a >= 'A' && a <= 'Z')
				a = static_cast<unsigned char>(a - 'A' + 'a');
			if (b >= 'A' && b <= 'Z')
				b = static_cast<unsigned char>(b - 'A' + 'a');
			if (a != b) {
				match = false;
				break;
			}
		}
		if (match)
			return true;
	}
	return false;
}

bool IsFatalSessionErrorPayload(const realm::ErrorResponsePayload &errPayload, bool &outSupersededOrBanned) noexcept
{
	outSupersededOrBanned = false;
	const auto st = static_cast<realm::RealmStatus>(errPayload.statusCode);
	const std::string_view msg(errPayload.message, strnlen(errPayload.message, sizeof(errPayload.message)));
	if (ContainsAsciiCaseInsensitive(msg, "superseded")
	    || ContainsAsciiCaseInsensitive(msg, "another location")
	    || ContainsAsciiCaseInsensitive(msg, "session_superseded")) {
		outSupersededOrBanned = true;
		return true;
	}
	if (st == realm::RealmStatus::ERR_AUTH_ACCOUNT_BANNED
	    || st == realm::RealmStatus::ERR_UNAUTHORIZED
	    || st == realm::RealmStatus::ERR_ATTESTATION_FAILED
	    || st == realm::RealmStatus::ERR_PROTOCOL_VERSION_MISMATCH
	    || st == realm::RealmStatus::ERR_CLIENT_BUILD_MISMATCH) {
		outSupersededOrBanned = true;
		return true;
	}
	if (st == realm::RealmStatus::ERR_RELAY_INVALID_SESSION) {
		return true;
	}
	return false;
}

struct ScopedBoolFlag {
	bool &flag;
	explicit ScopedBoolFlag(bool &f) noexcept
	    : flag(f)
	{
		flag = true;
	}
	~ScopedBoolFlag()
	{
		flag = false;
	}
};

} // namespace

void ConvertClientPackToRealmPack(const PlayerPack &src, realm::RealmPlayerPack &dst)
{
	std::memset(&dst, 0, sizeof(dst));
	dst.dwLowDateTime = src.dwLowDateTime;
	dst.dwHighDateTime = src.dwHighDateTime;
	dst.destAction = src.destAction;
	dst.destParam1 = src.destParam1;
	dst.destParam2 = src.destParam2;
	dst.plrlevel = src.plrlevel;
	dst.px = src.px;
	dst.py = src.py;
	dst.targx = src.targx;
	dst.targy = src.targy;
	std::memcpy(dst.pName, src.pName, sizeof(dst.pName));
	dst.pName[sizeof(dst.pName) - 1] = '\0';
	dst.pClass = src.pClass;
	dst.pBaseStr = src.pBaseStr;
	dst.pBaseMag = src.pBaseMag;
	dst.pBaseDex = src.pBaseDex;
	dst.pBaseVit = src.pBaseVit;
	dst.pLevel = src.pLevel;
	dst.pStatPts = src.pStatPts;
	dst.pExperience = src.pExperience;
	dst.pGold = src.pGold;
	dst.pHPBase = src.pHPBase;
	dst.pMaxHPBase = src.pMaxHPBase;
	dst.pManaBase = src.pManaBase;
	dst.pMaxManaBase = src.pMaxManaBase;
	std::memcpy(dst.pSplLvl, src.pSplLvl, 37);
	dst.pMemSpells = src.pMemSpells;
	for (int i = 0; i < 7; ++i) {
		CopyItemPackToRealm(src.InvBody[i], dst.InvBody[i]);
		if (dst.InvBody[i].idx == 0 || dst.InvBody[i].idx > IDI_LAST)
			dst.InvBody[i].idx = 0xFFFF;
	}
	const int8_t srcNumInv = static_cast<int8_t>(src._pNumInv);
	dst._pNumInv = std::clamp<int8_t>(srcNumInv, 0, 40);
	int32_t invGoldSum = 0;
	for (int i = 0; i < 40; ++i) {
		if (i >= dst._pNumInv) {
			dst.InvList[i] = {};
			dst.InvList[i].idx = 0xFFFF;
			continue;
		}
		CopyItemPackToRealm(src.InvList[i], dst.InvList[i]);
		const bool isZeroEmptyGoldSlot = (dst.InvList[i].idx == IDI_GOLD
		    && dst.InvList[i].wValue == 0
		    && dst.InvList[i].bDur == 0
		    && dst.InvList[i].bId == 0
		    && dst.InvList[i].iSeed == 0);
		if (dst.InvList[i].idx > IDI_LAST || isZeroEmptyGoldSlot) {
			dst.InvList[i] = {};
			dst.InvList[i].idx = 0xFFFF;
		} else if (dst.InvList[i].idx == IDI_GOLD) {
			if (dst.InvList[i].wValue == 0 && dst.InvList[i].bDur > 0)
				dst.InvList[i].wValue = dst.InvList[i].bDur;
			const uint16_t goldVal = dst.InvList[i].wValue;
			dst.InvList[i].wValue = std::clamp<uint16_t>(goldVal, 1, 5000);
			invGoldSum += static_cast<int32_t>(dst.InvList[i].wValue);
		}
	}
	if (dst.pGold != invGoldSum) {
		RealmTraceLog("[GOLD_AUDIT] ConvertClientPackToRealmPack corrected pGold %d -> %d (name='%s' _pNumInv=%d)",
		    static_cast<int>(dst.pGold), static_cast<int>(invGoldSum), dst.pName, static_cast<int>(dst._pNumInv));
		dst.pGold = invGoldSum;
	}
	std::memcpy(dst.InvGrid, src.InvGrid, 40);
	for (int c = 0; c < 40; ++c) {
		const int v = dst.InvGrid[c];
		const int absIdx = std::abs(v);
		if (absIdx > dst._pNumInv || (absIdx > 0 && dst.InvList[absIdx - 1].idx == 0xFFFF)) {
			dst.InvGrid[c] = 0;
		}
	}
	for (int i = 0; i < 8; ++i) {
		CopyItemPackToRealm(src.SpdList[i], dst.SpdList[i]);
		if (dst.SpdList[i].idx == 0 || dst.SpdList[i].idx > IDI_LAST)
			dst.SpdList[i].idx = 0xFFFF;
	}
	dst.pTownWarps = src.pTownWarps;
	dst.pDungMsgs = src.pDungMsgs;
	dst.pLvlLoad = src.pLvlLoad;
	dst.pBattleNet = src.pBattleNet;
	dst.pManaShield = src.pManaShield;
	dst.pDungMsgs2 = src.pDungMsgs2;
	dst.bIsHellfire = 1;
	dst.wReflections = src.wReflections;
	std::memcpy(dst.pSplLvl2, src.pSplLvl2, sizeof(dst.pSplLvl2));
	dst.pDiabloKillLevel = src.pDiabloKillLevel;
	dst.pDifficulty = src.pDifficulty;
	dst.pDamAcFlags = static_cast<uint32_t>(src.pDamAcFlags);
}

void ConvertRealmPackToClientPack(const realm::RealmPlayerPack &src, PlayerPack &dst)
{
	std::memset(&dst, 0, sizeof(dst));
	dst.dwLowDateTime = src.dwLowDateTime;
	dst.dwHighDateTime = src.dwHighDateTime;
	dst.destAction = src.destAction;
	dst.destParam1 = src.destParam1;
	dst.destParam2 = src.destParam2;
	dst.plrlevel = src.plrlevel < NUMLEVELS ? src.plrlevel : 0;
	if (InDungeonBounds({ src.px, src.py })) {
		dst.px = src.px;
		dst.py = src.py;
	} else {
		dst.px = 75;
		dst.py = 68;
	}
	if (InDungeonBounds({ src.targx, src.targy })) {
		dst.targx = src.targx;
		dst.targy = src.targy;
	} else {
		dst.targx = dst.px;
		dst.targy = dst.py;
	}
	std::memcpy(dst.pName, src.pName, sizeof(dst.pName));
	dst.pName[sizeof(dst.pName) - 1] = '\0';
	dst.pClass = (src.pClass <= static_cast<uint8_t>(HeroClass::Barbarian))
	    ? static_cast<int8_t>(src.pClass)
	    : static_cast<int8_t>(HeroClass::Warrior);
	dst.pBaseStr = src.pBaseStr > 0 ? src.pBaseStr : 20;
	const int8_t srcBaseMag = static_cast<int8_t>(src.pBaseMag);
	dst.pBaseMag = (dst.pClass == static_cast<int8_t>(HeroClass::Barbarian))
	    ? std::max<int8_t>(srcBaseMag, 0)
	    : (src.pBaseMag > 0 ? src.pBaseMag : 10);
	dst.pBaseDex = src.pBaseDex > 0 ? src.pBaseDex : 20;
	dst.pBaseVit = src.pBaseVit > 0 ? src.pBaseVit : 20;
	const int8_t srcLevel = src.pLevel;
	const int8_t srcStatPts = static_cast<int8_t>(src.pStatPts);
	const int32_t srcExperience = src.pExperience;
	const int32_t srcGold = src.pGold;
	dst.pLevel = std::clamp<int8_t>(srcLevel, 1, 50);
	dst.pStatPts = std::max<int8_t>(srcStatPts, 0);
	dst.pExperience = std::max<int32_t>(srcExperience, 0);
	dst.pGold = std::max<int32_t>(srcGold, 0);
	dst.pMaxHPBase = src.pMaxHPBase >= 64 ? src.pMaxHPBase : (static_cast<int32_t>(dst.pBaseVit) + 10) << 6;
	dst.pHPBase = (src.pHPBase >= 64 && src.pHPBase <= dst.pMaxHPBase) ? src.pHPBase : dst.pMaxHPBase;
	dst.pMaxManaBase = src.pMaxManaBase >= 0 ? src.pMaxManaBase : static_cast<int32_t>(dst.pBaseMag) << 6;
	constexpr int32_t kMaxNegativeGearManaBase = -(2000 << 6);
	dst.pManaBase = (src.pManaBase >= kMaxNegativeGearManaBase && src.pManaBase <= dst.pMaxManaBase) ? src.pManaBase : dst.pMaxManaBase;
	std::memcpy(dst.pSplLvl, src.pSplLvl, 37);
	dst.pMemSpells = src.pMemSpells;
	for (int i = 0; i < 7; ++i) {
		CopyRealmToItemPack(src.InvBody[i], dst.InvBody[i]);
		// Gold (idx == 0) or out-of-range item index can never be equipped in InvBody; mark empty (0xFFFF)
		if (dst.InvBody[i].idx == 0 || dst.InvBody[i].idx > IDI_LAST)
			dst.InvBody[i].idx = 0xFFFF;
	}
	const int8_t realmNumInv = src._pNumInv;
	dst._pNumInv = std::clamp<int8_t>(realmNumInv, 0, 40);
	int32_t invGoldSum = 0;
	for (int i = 0; i < 40; ++i) {
		CopyRealmToItemPack(src.InvList[i], dst.InvList[i]);
		const bool isZeroEmptyGoldSlot = (dst.InvList[i].idx == IDI_GOLD
		    && dst.InvList[i].wValue == 0
		    && dst.InvList[i].bDur == 0
		    && dst.InvList[i].bId == 0
		    && dst.InvList[i].iSeed == 0);
		if (i >= dst._pNumInv || dst.InvList[i].idx > IDI_LAST || isZeroEmptyGoldSlot) {
			dst.InvList[i].idx = 0xFFFF;
		} else if (dst.InvList[i].idx == IDI_GOLD) {
			if (dst.InvList[i].wValue == 0 && dst.InvList[i].bDur > 0)
				dst.InvList[i].wValue = dst.InvList[i].bDur;
			const uint16_t goldVal = dst.InvList[i].wValue;
			dst.InvList[i].wValue = std::clamp<uint16_t>(goldVal, 1, 5000);
			invGoldSum += static_cast<int32_t>(dst.InvList[i].wValue);
		}
	}
	if (dst.pGold != invGoldSum) {
		RealmTraceLog("[GOLD_AUDIT] ConvertRealmPackToClientPack mismatch: name='%s' src.pGold=%d invGoldSum=%d _pNumInv=%d",
		    dst.pName, static_cast<int>(dst.pGold), static_cast<int>(invGoldSum), static_cast<int>(dst._pNumInv));
	}
	std::memcpy(dst.InvGrid, src.InvGrid, 40);
	for (int c = 0; c < 40; ++c) {
		const int v = dst.InvGrid[c];
		const int absIdx = std::abs(v);
		if (absIdx > dst._pNumInv || (absIdx > 0 && dst.InvList[absIdx - 1].idx == 0xFFFF)) {
			dst.InvGrid[c] = 0;
		}
	}
	for (int i = 0; i < 8; ++i) {
		CopyRealmToItemPack(src.SpdList[i], dst.SpdList[i]);
		// Belt slots can never hold Gold (idx == 0) or invalid item indices; mark empty (0xFFFF)
		if (dst.SpdList[i].idx == 0 || dst.SpdList[i].idx > IDI_LAST)
			dst.SpdList[i].idx = 0xFFFF;
	}
	dst.pTownWarps = src.pTownWarps;
	dst.pDungMsgs = src.pDungMsgs;
	dst.pLvlLoad = src.pLvlLoad;
	dst.pBattleNet = src.pBattleNet;
	dst.pManaShield = src.pManaShield;
	dst.pDungMsgs2 = src.pDungMsgs2;
	dst.bIsHellfire = (src.bIsHellfire != 0 || gbIsHellfire) ? 1 : 0;
	dst.wReflections = src.wReflections;
	std::memcpy(dst.pSplLvl2, src.pSplLvl2, sizeof(dst.pSplLvl2));
	dst.pDiabloKillLevel = src.pDiabloKillLevel;
	dst.pDifficulty = src.pDifficulty;
	dst.pDamAcFlags = static_cast<decltype(dst.pDamAcFlags)>(src.pDamAcFlags);
}

RealmClient &GetRealmClient()
{
	static RealmClient instance;
	return instance;
}

RealmClient::RealmClient()
{
	slotCharIds_.fill(0);
	slotHasCachedPack_.fill(false);
	WorkerResetCryptoState();
	WipeResumeToken();
}

RealmClient::~RealmClient()
{
	Disconnect();
}

bool RealmClient::InitWakeSockets() noexcept
{
	if (wakeRecvSock_ != ~uintptr_t(0) && wakeSendSock_ != ~uintptr_t(0))
		return true;
	CloseWakeSockets();
	if (!EnsureWinsockInitialized())
		return false;

#ifdef _WIN32
	SOCKET rx = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (rx == INVALID_SOCKET)
		return false;
	sockaddr_in bindAddr {};
	bindAddr.sin_family = AF_INET;
	bindAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bindAddr.sin_port = 0;
	if (::bind(rx, reinterpret_cast<const sockaddr *>(&bindAddr), sizeof(bindAddr)) != 0) {
		::closesocket(rx);
		return false;
	}
	sockaddr_in boundAddr {};
	int addrLen = sizeof(boundAddr);
	if (::getsockname(rx, reinterpret_cast<sockaddr *>(&boundAddr), &addrLen) != 0) {
		::closesocket(rx);
		return false;
	}
	SOCKET tx = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (tx == INVALID_SOCKET) {
		::closesocket(rx);
		return false;
	}
	if (::connect(tx, reinterpret_cast<const sockaddr *>(&boundAddr), sizeof(boundAddr)) != 0) {
		::closesocket(tx);
		::closesocket(rx);
		return false;
	}
	wakeRecvSock_ = static_cast<uintptr_t>(rx);
	wakeSendSock_ = static_cast<uintptr_t>(tx);
#else
	int rx = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (rx < 0)
		return false;
	sockaddr_in bindAddr {};
	bindAddr.sin_family = AF_INET;
	bindAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bindAddr.sin_port = 0;
	if (::bind(rx, reinterpret_cast<const sockaddr *>(&bindAddr), sizeof(bindAddr)) != 0) {
		::close(rx);
		return false;
	}
	sockaddr_in boundAddr {};
	socklen_t addrLen = sizeof(boundAddr);
	if (::getsockname(rx, reinterpret_cast<sockaddr *>(&boundAddr), &addrLen) != 0) {
		::close(rx);
		return false;
	}
	int tx = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (tx < 0) {
		::close(rx);
		return false;
	}
	if (::connect(tx, reinterpret_cast<const sockaddr *>(&boundAddr), sizeof(boundAddr)) != 0) {
		::close(tx);
		::close(rx);
		return false;
	}
	wakeRecvSock_ = static_cast<uintptr_t>(rx);
	wakeSendSock_ = static_cast<uintptr_t>(tx);
#endif
	SetSocketNonBlocking(wakeRecvSock_, true);
	SetSocketNonBlocking(wakeSendSock_, true);
	return true;
}

void RealmClient::CloseWakeSockets() noexcept
{
	CloseRawSocketHandle(wakeSendSock_);
	CloseRawSocketHandle(wakeRecvSock_);
}

void RealmClient::WakeWorker() noexcept
{
	const uintptr_t tx = wakeSendSock_;
	if (tx == ~uintptr_t(0))
		return;
	const char pingByte = 1;
#ifdef _WIN32
	::send(static_cast<SOCKET>(tx), &pingByte, 1, 0);
#else
	::send(static_cast<int>(tx), &pingByte, 1, 0);
#endif
}

void RealmClient::DrainWakeSocket() noexcept
{
	const uintptr_t rx = wakeRecvSock_;
	if (rx == ~uintptr_t(0))
		return;
	char buf[64];
	for (;;) {
#ifdef _WIN32
		const int n = ::recv(static_cast<SOCKET>(rx), buf, sizeof(buf), 0);
#else
		const ssize_t n = ::recv(static_cast<int>(rx), buf, sizeof(buf), 0);
#endif
		if (n <= 0)
			break;
	}
}

void RealmClient::EnsureNetworkThreadStarted()
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (workerRunning_)
		return;
	if (workerThread_.joinable()) {
		// Previous thread finished; join before starting a new one.
		std::thread oldThread = std::move(workerThread_);
		netMutex_.unlock();
		oldThread.join();
		netMutex_.lock();
		if (workerRunning_)
			return;
	}
	workerStopRequested_ = false;
	InitWakeSockets();
	workerRunning_ = true;
	workerThread_ = std::thread(&RealmClient::NetworkThreadMain, this);
}

void RealmClient::StopNetworkThread() noexcept
{
	std::thread toJoin;
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		workerStopRequested_ = true;
		WakeWorker();
		netCv_.notify_all();
		if (workerThread_.joinable() && workerThread_.get_id() != std::this_thread::get_id()) {
			toJoin = std::move(workerThread_);
		}
	}
	if (toJoin.joinable()) {
		toJoin.join();
	}
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		workerRunning_ = false;
		workerStopRequested_ = false;
		outboundQueue_.Clear();
		completedAsyncQueue_.clear();
		CloseWakeSockets();
		// Defensive cleanup after worker thread has completely stopped:
		CloseRawSocketHandle(sock_);
		WorkerResetCryptoState();
		workerTxBuf_.clear();
		workerTxOffset_ = 0;
		workerRxBuf_.clear();
		workerInFlightRpcs_.clear();
		connected_.store(false, std::memory_order_release);
		authenticated_.store(false, std::memory_order_release);
		asyncHeroSaveInFlight_.store(false, std::memory_order_release);
		asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
		pingInFlight_.store(false, std::memory_order_release);
		inboxPollInFlight_.store(false, std::memory_order_release);
		netCv_.notify_all();
	}
}

void RealmClient::WorkerResetCryptoState() noexcept
{
	sodium_memzero(serverNonce_, sizeof(serverNonce_));
	sodium_memzero(clientNonce_, sizeof(clientNonce_));
	sodium_memzero(clientRxKey_, sizeof(clientRxKey_));
	sodium_memzero(clientTxKey_, sizeof(clientTxKey_));
	aeadActive_ = false;
	clientSeq_ = 0;
	lastServerSeq_ = 0;
}

void RealmClient::WipeResumeToken() noexcept
{
	sodium_memzero(sessionToken_, sizeof(sessionToken_));
	hasResumeToken_ = false;
	hasResumeTokenAtomic_.store(false, std::memory_order_release);
}

void RealmClient::WorkerResolveRpcFailure(
    WorkerPendingRpc &rpc,
    const realm::RealmPacketHeader &hdr,
    const std::vector<uint8_t> &payload,
    const std::string &error,
    bool connectionLost,
    bool wipeResumeToken)
{
	if (rpc.isSync) {
		if (rpc.syncResult) {
			rpc.syncResult->hdr = hdr;
			rpc.syncResult->payload = payload;
			rpc.syncResult->ok = false;
			rpc.syncResult->wipeResumeToken = wipeResumeToken;
			rpc.syncResult->error = error;
			rpc.syncResult->done = true;
		}
		return;
	}

	if (rpc.asyncMeta.kind == AsyncReplyKind::HeroSave) {
		asyncHeroSaveInFlight_.store(false, std::memory_order_release);
	} else if (rpc.asyncMeta.kind == AsyncReplyKind::ItemPickup || rpc.asyncMeta.kind == AsyncReplyKind::ItemDrop) {
		asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
	} else if (rpc.asyncMeta.kind == AsyncReplyKind::Ping) {
		pingInFlight_.store(false, std::memory_order_release);
	} else if (rpc.asyncMeta.kind == AsyncReplyKind::PrivateInboxPoll) {
		inboxPollInFlight_.store(false, std::memory_order_release);
	}

	CompletedAsyncReply reply {};
	reply.meta = rpc.asyncMeta;
	reply.ok = false;
	reply.connectionLost = connectionLost;
	reply.hdr = hdr;
	reply.payload = payload;
	reply.error = error;
	reply.recvAt = std::chrono::steady_clock::now();
	completedAsyncQueue_.push_back(std::move(reply));
}

void RealmClient::WorkerCloseAndResetSocket(const std::string &reason, bool signalDisconnect, bool wipeResumeToken)
{
	CloseRawSocketHandle(sock_);
	WorkerResetCryptoState();
	workerTxBuf_.clear();
	workerTxOffset_ = 0;
	workerRxBuf_.clear();
	connected_.store(false, std::memory_order_release);
	authenticated_.store(false, std::memory_order_release);

	std::deque<WorkerPendingRpc> failedInFlight;
	failedInFlight.swap(workerInFlightRpcs_);

	std::lock_guard<std::mutex> netLock(netMutex_);
	const std::string effReason = reason.empty() ? "Connection to the Realm server was lost." : reason;
	const realm::RealmPacketHeader emptyHdr {};
	const std::vector<uint8_t> emptyPayload {};

	for (auto &rpc : failedInFlight) {
		WorkerResolveRpcFailure(rpc, emptyHdr, emptyPayload, effReason, /*connectionLost=*/true, wipeResumeToken);
	}

	// Fail any queued outbound SendRpc/SendFireAndForget commands that belonged to the dead connection;
	// preserve any fresh ConnectAndAttest or CloseSocket commands queued after it.
	outboundQueue_.FilterAndRetain([&](OutboundCmd &cmd) -> bool {
		if (cmd.kind == OutboundCmd::Kind::SendRpc) {
			WorkerPendingRpc pending {};
			pending.reqOpcode = cmd.opcode;
			pending.expectedRespOpcode = cmd.expectedRespOpcode;
			pending.isSync = cmd.isSync;
			pending.asyncMeta = cmd.asyncMeta;
			pending.syncResult = std::move(cmd.syncResult);
			WorkerResolveRpcFailure(pending, emptyHdr, emptyPayload, effReason, /*connectionLost=*/true, wipeResumeToken);
			return false;
		}
		if (cmd.kind == OutboundCmd::Kind::SendFireAndForget) {
			// Discard unsent relay frames for dead socket.
			return false;
		}
		return true;
	});

	asyncHeroSaveInFlight_.store(false, std::memory_order_release);
	asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
	pingInFlight_.store(false, std::memory_order_release);
	inboxPollInFlight_.store(false, std::memory_order_release);

	if (signalDisconnect) {
		relayIncomingQueue_.clear();
		relayPeersQueue_.clear();
		latestPeersState_ = {};
		hasLatestPeersState_ = false;
		if (wipeResumeToken) {
			workerDisconnectWipeResume_ = true;
		}
		if (activeGameIdAtomic_.load(std::memory_order_acquire) != 0) {
			if (!workerDisconnectSignaled_) {
				workerDisconnectSignaled_ = true;
				workerDisconnectReason_ = effReason;
				workerDisconnectAllowOneShot_ = !wipeResumeToken && hasResumeTokenAtomic_.load(std::memory_order_acquire);
			} else if (wipeResumeToken) {
				workerDisconnectAllowOneShot_ = false;
			}
			inGameDisconnectPendingAtomic_.store(true, std::memory_order_release);
		} else if (!effReason.empty() && workerDisconnectReason_.empty()) {
			workerDisconnectReason_ = effReason;
		}
	}
	netCv_.notify_all();
}

bool RealmClient::WorkerEncodeAndQueueFrame(
    realm::RealmOpcode opcode,
    const void *plaintextPayload,
    uint32_t plaintextLen,
    std::string &outError)
{
	if (sock_ == ~uintptr_t(0)) {
		outError = "Not connected to Realm server.";
		return false;
	}
	if (plaintextLen > realm::MaxPayloadSize || (plaintextLen > 0 && plaintextPayload == nullptr)) {
		outError = "Invalid outbound packet payload size.";
		return false;
	}
	if (clientSeq_ == std::numeric_limits<uint32_t>::max()) {
		outError = "Client sequence counter exhausted; reconnect required.";
		return false;
	}

	const uint32_t seq = ++clientSeq_;
	const auto *plainBytes = static_cast<const uint8_t *>(plaintextPayload);

	realm::RealmPacketHeader hdr {};
	hdr.magic = realm::ProtocolMagic;
	hdr.version = realm::ProtocolVersion;
	hdr.opcode = static_cast<uint16_t>(opcode);
	hdr.reserved = 0;
	hdr.sequenceNumber = seq;
	std::memset(hdr.mac, 0, sizeof(hdr.mac));

	if (!aeadActive_) {
		if (opcode != realm::RealmOpcode::OP_AUTH_CHALLENGE_REQ
		    && opcode != realm::RealmOpcode::OP_ATTEST_HANDSHAKE_REQ) {
			outError = "Refused to send non-handshake packet before AEAD activation.";
			return false;
		}
		hdr.flags = realm::PACKET_FLAG_NONE;
		hdr.payloadLength = plaintextLen;
		ComputePacketMac(hdr, plainBytes, plaintextLen, DefaultHandshakeKey.data(), hdr.mac);

		const size_t oldSize = workerTxBuf_.size();
		workerTxBuf_.resize(oldSize + sizeof(hdr) + plaintextLen);
		std::memcpy(workerTxBuf_.data() + oldSize, &hdr, sizeof(hdr));
		if (plaintextLen > 0)
			std::memcpy(workerTxBuf_.data() + oldSize + sizeof(hdr), plainBytes, plaintextLen);
	} else {
		hdr.flags = realm::PACKET_FLAG_AEAD_ENCRYPTED;
		hdr.payloadLength = plaintextLen + static_cast<uint32_t>(realm::PacketAeadTagSize);
		// hdr.mac MUST remain all-zero on AEAD frames.

		uint8_t nonce[realm::PacketAeadNonceSize] {};
		ScopedSodiumZero nonceGuard(nonce, sizeof(nonce));
		BuildAeadPacketNonce(/*clientToServer=*/true, seq, serverNonce_, clientNonce_, nonce);

		const size_t oldSize = workerTxBuf_.size();
		workerTxBuf_.resize(oldSize + sizeof(hdr) + hdr.payloadLength);
		std::memcpy(workerTxBuf_.data() + oldSize, &hdr, sizeof(hdr));

		static constexpr uint8_t kEmptyPlainByte = 0;
		const uint8_t *mPtr = (plaintextLen > 0) ? plainBytes : &kEmptyPlainByte;
		unsigned long long cipherLen = 0;
		if (crypto_aead_xchacha20poly1305_ietf_encrypt(
		        workerTxBuf_.data() + oldSize + sizeof(hdr),
		        &cipherLen,
		        mPtr,
		        plaintextLen,
		        reinterpret_cast<const unsigned char *>(&hdr),
		        sizeof(hdr),
		        nullptr,
		        nonce,
		        clientTxKey_)
		        != 0
		    || cipherLen != hdr.payloadLength) {
			workerTxBuf_.resize(oldSize);
			outError = "Failed to encrypt outbound Realm packet.";
			return false;
		}
	}

	constexpr size_t kMaxPendingTxBytes = 4U * 1024U * 1024U;
	if (workerTxBuf_.size() - workerTxOffset_ > kMaxPendingTxBytes) {
		outError = "Outbound Realm send buffer overflow (stalled TCP connection).";
		return false;
	}

	lastPacketSentTick_.store(SDL_GetTicks(), std::memory_order_release);
	return true;
}

bool RealmClient::WorkerFlushTxNonBlocking(std::string &outError)
{
	if (sock_ == ~uintptr_t(0))
		return false;
	while (workerTxOffset_ < workerTxBuf_.size()) {
		const size_t remaining = workerTxBuf_.size() - workerTxOffset_;
		const uint8_t *ptr = workerTxBuf_.data() + workerTxOffset_;
#ifdef _WIN32
		const int chunk = static_cast<int>(std::min<size_t>(remaining, 65536U));
		const int n = ::send(static_cast<SOCKET>(sock_), reinterpret_cast<const char *>(ptr), chunk, 0);
		if (n > 0) {
			workerTxOffset_ += static_cast<size_t>(n);
			continue;
		}
		if (n == 0) {
			outError = "Connection closed by Realm server while sending.";
			return false;
		}
		const int wsaErr = ::WSAGetLastError();
		if (wsaErr == WSAEINTR)
			continue;
		if (wsaErr == WSAEWOULDBLOCK)
			break;
		outError = fmt::format("Connection lost while sending encrypted packet to Realm server (wsaErr={}).", wsaErr);
		return false;
#else
		const ssize_t n = ::send(static_cast<int>(sock_), ptr, std::min<size_t>(remaining, 65536U), 0);
		if (n > 0) {
			workerTxOffset_ += static_cast<size_t>(n);
			continue;
		}
		if (n == 0) {
			outError = "Connection closed by Realm server while sending.";
			return false;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			break;
		outError = fmt::format("Connection lost while sending encrypted packet to Realm server (errno={}).", errno);
		return false;
#endif
	}

	if (workerTxOffset_ == workerTxBuf_.size()) {
		workerTxBuf_.clear();
		workerTxOffset_ = 0;
	} else if (workerTxOffset_ >= 65536U) {
		workerTxBuf_.erase(workerTxBuf_.begin(), workerTxBuf_.begin() + static_cast<std::ptrdiff_t>(workerTxOffset_));
		workerTxOffset_ = 0;
	}
	return true;
}

bool RealmClient::WorkerFlushTxBlockingDeadline(std::chrono::steady_clock::time_point deadline, std::string &outError)
{
	while (workerTxOffset_ < workerTxBuf_.size()) {
		if (connectCancelRequested_.load(std::memory_order_acquire)) {
			outError = "Connection cancelled.";
			return false;
		}
		if (!WorkerFlushTxNonBlocking(outError))
			return false;
		if (workerTxOffset_ >= workerTxBuf_.size())
			return true;

		const auto now = std::chrono::steady_clock::now();
		if (now >= deadline) {
			outError = "Could not reach Eternal Realm server (handshake timed out).";
			return false;
		}
		const auto remUs = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
		const auto waitUs = std::min<int64_t>(remUs, 35000);

		fd_set rfds;
		fd_set wfds;
		fd_set efds;
		FD_ZERO(&rfds);
		FD_ZERO(&wfds);
		FD_ZERO(&efds);
		timeval tv {};
		tv.tv_sec = static_cast<long>(waitUs / 1000000);
		tv.tv_usec = static_cast<long>(waitUs % 1000000);

#ifdef _WIN32
		const SOCKET rawSock = static_cast<SOCKET>(sock_);
		FD_SET(rawSock, &wfds);
		FD_SET(rawSock, &efds);
		if (wakeRecvSock_ != ~uintptr_t(0))
			FD_SET(static_cast<SOCKET>(wakeRecvSock_), &rfds);
		const int sel = ::select(0, &rfds, &wfds, &efds, &tv);
#else
		const int rawSock = static_cast<int>(sock_);
		int maxFd = rawSock;
		FD_SET(rawSock, &wfds);
		FD_SET(rawSock, &efds);
		if (wakeRecvSock_ != ~uintptr_t(0)) {
			const int wakeFd = static_cast<int>(wakeRecvSock_);
			FD_SET(wakeFd, &rfds);
			if (wakeFd > maxFd)
				maxFd = wakeFd;
		}
		const int sel = ::select(maxFd + 1, &rfds, &wfds, &efds, &tv);
#endif
		if (wakeRecvSock_ != ~uintptr_t(0)) {
			DrainWakeSocket();
		}
		if (connectCancelRequested_.load(std::memory_order_acquire)) {
			outError = "Connection cancelled.";
			return false;
		}
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			if (workerStopRequested_) {
				outError = "Realm client shutting down.";
				return false;
			}
		}
		if (sel < 0) {
#ifdef _WIN32
			if (::WSAGetLastError() == WSAEINTR)
				continue;
#else
			if (errno == EINTR)
				continue;
#endif
			outError = "Socket error while sending handshake packet to Realm server.";
			return false;
		}
	}
	return true;
}

bool RealmClient::WorkerRecvHandshakeFrame(
    std::chrono::steady_clock::time_point deadline,
    realm::RealmPacketHeader &outHdr,
    std::vector<uint8_t> &outPayload,
    std::string &outError,
    bool &outWipeResume)
{
	outWipeResume = false;
	for (;;) {
		if (workerRxBuf_.size() >= sizeof(realm::RealmPacketHeader)) {
			realm::RealmPacketHeader hdr {};
			std::memcpy(&hdr, workerRxBuf_.data(), sizeof(hdr));
			if (hdr.magic != realm::ProtocolMagic) {
				outError = "Malformed packet header received from Realm server.";
				return false;
			}
			if (hdr.version != realm::ProtocolVersion) {
				outError = realm::FormatClientStatusError(realm::RealmStatus::ERR_PROTOCOL_VERSION_MISMATCH, PROJECT_VERSION);
				outWipeResume = true;
				return false;
			}
			if (hdr.reserved != 0) {
				outError = "Malformed packet header received from Realm server.";
				return false;
			}
			if (hdr.sequenceNumber == 0
			    || hdr.sequenceNumber <= lastServerSeq_
			    || hdr.sequenceNumber == std::numeric_limits<uint32_t>::max()) {
				outError = realm::StatusToString(realm::RealmStatus::ERR_REPLAY_DETECTED);
				return false;
			}
			if (hdr.flags != realm::PACKET_FLAG_NONE || hdr.payloadLength > realm::MaxPayloadSize) {
				outError = "Malformed handshake packet header received from Realm server.";
				return false;
			}

			const size_t totalFrameBytes = sizeof(hdr) + hdr.payloadLength;
			if (workerRxBuf_.size() >= totalFrameBytes) {
				std::vector<uint8_t> payload(hdr.payloadLength);
				if (hdr.payloadLength > 0) {
					std::memcpy(payload.data(), workerRxBuf_.data() + sizeof(hdr), hdr.payloadLength);
				}
				workerRxBuf_.erase(workerRxBuf_.begin(), workerRxBuf_.begin() + static_cast<std::ptrdiff_t>(totalFrameBytes));

				uint8_t expectedMac[realm::PacketMacSize] {};
				ComputePacketMac(hdr, payload.data(), payload.size(), DefaultHandshakeKey.data(), expectedMac);
				if (sodium_memcmp(expectedMac, hdr.mac, realm::PacketMacSize) != 0) {
					outError = "Realm handshake packet MAC verification failed.";
					return false;
				}
				lastServerSeq_ = hdr.sequenceNumber;
				outHdr = hdr;
				outPayload = std::move(payload);
				return true;
			}
		}

		if (connectCancelRequested_.load(std::memory_order_acquire)) {
			outError = "Connection cancelled.";
			return false;
		}
		const auto now = std::chrono::steady_clock::now();
		if (now >= deadline) {
			outError = "Could not reach Eternal Realm server (handshake timed out).";
			return false;
		}
		const auto remUs = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
		const auto waitUs = std::min<int64_t>(remUs, 35000);

		fd_set rfds;
		fd_set efds;
		FD_ZERO(&rfds);
		FD_ZERO(&efds);
		timeval tv {};
		tv.tv_sec = static_cast<long>(waitUs / 1000000);
		tv.tv_usec = static_cast<long>(waitUs % 1000000);
#ifdef _WIN32
		const SOCKET rawSock = static_cast<SOCKET>(sock_);
		FD_SET(rawSock, &rfds);
		FD_SET(rawSock, &efds);
		if (wakeRecvSock_ != ~uintptr_t(0))
			FD_SET(static_cast<SOCKET>(wakeRecvSock_), &rfds);
		const int sel = ::select(0, &rfds, nullptr, &efds, &tv);
#else
		const int rawSock = static_cast<int>(sock_);
		int maxFd = rawSock;
		FD_SET(rawSock, &rfds);
		FD_SET(rawSock, &efds);
		if (wakeRecvSock_ != ~uintptr_t(0)) {
			const int wakeFd = static_cast<int>(wakeRecvSock_);
			FD_SET(wakeFd, &rfds);
			if (wakeFd > maxFd)
				maxFd = wakeFd;
		}
		const int sel = ::select(maxFd + 1, &rfds, nullptr, &efds, &tv);
#endif
		if (wakeRecvSock_ != ~uintptr_t(0)) {
			DrainWakeSocket();
		}
		if (connectCancelRequested_.load(std::memory_order_acquire)) {
			outError = "Connection cancelled.";
			return false;
		}
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			if (workerStopRequested_) {
				outError = "Realm client shutting down.";
				return false;
			}
		}
		if (sel < 0) {
#ifdef _WIN32
			if (::WSAGetLastError() == WSAEINTR)
				continue;
#else
			if (errno == EINTR)
				continue;
#endif
			outError = "Socket error during Realm handshake.";
			return false;
		}
		if (sel == 0)
			continue;

		uint8_t tmp[4096];
#ifdef _WIN32
		const int n = ::recv(rawSock, reinterpret_cast<char *>(tmp), sizeof(tmp), 0);
		if (n > 0) {
			workerRxBuf_.insert(workerRxBuf_.end(), tmp, tmp + n);
			continue;
		}
		if (n == 0) {
			outError = "Connection closed by Realm server during handshake (TCP EOF).";
			return false;
		}
		const int wsaErr = ::WSAGetLastError();
		if (wsaErr == WSAEINTR || wsaErr == WSAEWOULDBLOCK)
			continue;
		outError = fmt::format("Realm handshake socket receive error (wsaErr={}).", wsaErr);
		return false;
#else
		const ssize_t n = ::recv(rawSock, tmp, sizeof(tmp), 0);
		if (n > 0) {
			workerRxBuf_.insert(workerRxBuf_.end(), tmp, tmp + n);
			continue;
		}
		if (n == 0) {
			outError = "Connection closed by Realm server during handshake (TCP EOF).";
			return false;
		}
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
			continue;
		outError = fmt::format("Realm handshake socket receive error (errno={}).", errno);
		return false;
#endif
	}
}

bool RealmClient::WorkerConnectAndAttest(const std::string &host, uint16_t port, std::string &outError, bool &outWipeResume)
{
	outWipeResume = false;
	WorkerCloseAndResetSocket("Reconnecting to Realm server.", /*signalDisconnect=*/false, /*wipeResumeToken=*/false);

	if (!IsGuardInitialized()) {
		outError = "Official signed DX:Eternity release binary is required for Closed Realm.";
		outWipeResume = true;
		return false;
	}

	if (sodium_init() < 0) {
		outError = "Failed to initialize libsodium.";
		return false;
	}
	if (!EnsureWinsockInitialized()) {
		outError = "WSAStartup failed.";
		return false;
	}

	std::string resolvedHost;
	uint16_t resolvedPort = port != 0 ? port : realm::DefaultRealmPort;
	if (!ParseRealmHostPort(host, resolvedPort, resolvedHost, resolvedPort)) {
		outError = fmt::format("Cannot resolve realm host '{}:{}' (err=invalid host)", host, resolvedPort);
		RealmTraceLog("[NET] getaddrinfo skipped: empty/invalid host input='%s' port=%u", host.c_str(), static_cast<unsigned>(resolvedPort));
		return false;
	}

#ifdef DX_DEV_CHEATS
	if (!realm::IsLoopbackRealmHost(resolvedHost)) {
		outError = "DEV BUILD is locked to loopback only (127.0.0.1, localhost, or ::1). Refusing connection to '" + resolvedHost + "'.";
		RealmTraceLog("[NET] DEV BUILD blocked non-loopback host='%s' port=%u", resolvedHost.c_str(), static_cast<unsigned>(resolvedPort));
		outWipeResume = true;
		return false;
	}
	if (resolvedHost.size() >= 2 && resolvedHost.front() == '[' && resolvedHost.back() == ']') {
		resolvedHost = resolvedHost.substr(1, resolvedHost.size() - 2);
	}
#endif

	if (connectCancelRequested_.load(std::memory_order_acquire)) {
		outError = "Connection cancelled.";
		return false;
	}

	addrinfo hints {};
#ifdef DX_DEV_CHEATS
	hints.ai_family = (resolvedHost == "::1") ? AF_UNSPEC : AF_INET;
#else
	hints.ai_family = AF_INET;
#endif
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;

	const std::string portStr = std::to_string(resolvedPort);
	addrinfo *res = nullptr;
	const int gaiRc = ::getaddrinfo(resolvedHost.c_str(), portStr.c_str(), &hints, &res);
	if (gaiRc != 0 || res == nullptr) {
#ifdef _WIN32
		const int wsaErr = ::WSAGetLastError();
		const int errCode = (gaiRc != 0) ? gaiRc : wsaErr;
		const char *gaiMsg = ::gai_strerrorA(errCode);
#else
		const int errCode = gaiRc;
		const char *gaiMsg = ::gai_strerror(gaiRc);
#endif
		const char *safeMsg = (gaiMsg != nullptr && gaiMsg[0] != '\0') ? gaiMsg : "host lookup failed";
		RealmTraceLog("[NET] getaddrinfo failed host='%s' port=%u err=%d (%s)",
		    resolvedHost.c_str(),
		    static_cast<unsigned>(resolvedPort),
		    errCode,
		    safeMsg);
		outError = "Could not reach Eternal Realm server (host lookup failed).";
		return false;
	}

	if (connectCancelRequested_.load(std::memory_order_acquire)) {
		::freeaddrinfo(res);
		outError = "Connection cancelled.";
		return false;
	}

	// A47: Hard 3.5s TCP connect timeout polled in 35ms non-blocking select() slices with instant Esc cancel wakeup.
	constexpr auto kConnectTimeout = std::chrono::milliseconds(3500);
	constexpr int64_t kConnectSliceUs = 35000;

#ifdef _WIN32
	SOCKET s = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	if (s == INVALID_SOCKET) {
		::freeaddrinfo(res);
		outError = "Could not reach Eternal Realm server.";
		return false;
	}
	BOOL noDelay = TRUE;
	::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&noDelay), sizeof(noDelay));
	BOOL keepAlive = TRUE;
	::setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char *>(&keepAlive), sizeof(keepAlive));
	const uintptr_t rawHandle = static_cast<uintptr_t>(s);
	SetSocketNonBlocking(rawHandle, true);

	int connRc = ::connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen));
	const int connErr = (connRc != 0) ? ::WSAGetLastError() : 0;
	::freeaddrinfo(res);
	if (connRc != 0 && connErr != WSAEWOULDBLOCK && connErr != WSAEINPROGRESS) {
		::closesocket(s);
		RealmTraceLog("[NET] immediate connect failed host='%s' port=%u wsaErr=%d", resolvedHost.c_str(), static_cast<unsigned>(resolvedPort), connErr);
		outError = (connErr == WSAECONNREFUSED)
		    ? "Could not reach Eternal Realm server (connection refused)."
		    : "Could not reach Eternal Realm server.";
		return false;
	}
	if (connRc != 0) {
		const auto connectDeadline = std::chrono::steady_clock::now() + kConnectTimeout;
		bool established = false;
		while (!established) {
			if (connectCancelRequested_.load(std::memory_order_acquire)) {
				::closesocket(s);
				outError = "Connection cancelled.";
				return false;
			}
			const auto now = std::chrono::steady_clock::now();
			if (now >= connectDeadline) {
				::closesocket(s);
				RealmTraceLog("[NET] connect timeout (3500ms) host='%s' port=%u", resolvedHost.c_str(), static_cast<unsigned>(resolvedPort));
				outError = "Could not reach Eternal Realm server.";
				return false;
			}
			const auto remUs = std::chrono::duration_cast<std::chrono::microseconds>(connectDeadline - now).count();
			const auto waitUs = std::min<int64_t>(remUs, kConnectSliceUs);
			fd_set rfds;
			fd_set wfds;
			fd_set efds;
			FD_ZERO(&rfds);
			FD_ZERO(&wfds);
			FD_ZERO(&efds);
			FD_SET(s, &wfds);
			FD_SET(s, &efds);
			if (wakeRecvSock_ != ~uintptr_t(0))
				FD_SET(static_cast<SOCKET>(wakeRecvSock_), &rfds);
			timeval tv {};
			tv.tv_sec = static_cast<long>(waitUs / 1000000);
			tv.tv_usec = static_cast<long>(waitUs % 1000000);
			const int sel = ::select(0, &rfds, &wfds, &efds, &tv);
			if (wakeRecvSock_ != ~uintptr_t(0)) {
				DrainWakeSocket();
			}
			if (connectCancelRequested_.load(std::memory_order_acquire)) {
				::closesocket(s);
				outError = "Connection cancelled.";
				return false;
			}
			{
				std::lock_guard<std::mutex> netLock(netMutex_);
				if (workerStopRequested_) {
					::closesocket(s);
					outError = "Realm client shutting down.";
					return false;
				}
			}
			if (sel < 0) {
				if (::WSAGetLastError() == WSAEINTR)
					continue;
				::closesocket(s);
				outError = "Could not reach Eternal Realm server.";
				return false;
			}
			if (sel == 0)
				continue;
			if (FD_ISSET(s, &wfds) || FD_ISSET(s, &efds)) {
				int soErr = 0;
				int optLen = sizeof(soErr);
				if (::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&soErr), &optLen) != 0 || soErr != 0) {
					::closesocket(s);
					RealmTraceLog("[NET] async connect failed host='%s' port=%u soErr=%d", resolvedHost.c_str(), static_cast<unsigned>(resolvedPort), soErr);
					outError = (soErr == WSAECONNREFUSED)
					    ? "Could not reach Eternal Realm server (connection refused)."
					    : "Could not reach Eternal Realm server.";
					return false;
				}
				established = true;
			}
		}
	}
	if (connectCancelRequested_.load(std::memory_order_acquire)) {
		::closesocket(s);
		outError = "Connection cancelled.";
		return false;
	}
	sock_ = rawHandle;
#else
	int s = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	if (s < 0) {
		::freeaddrinfo(res);
		outError = "Could not reach Eternal Realm server.";
		return false;
	}
	int noDelay = 1;
	::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &noDelay, sizeof(noDelay));
	int keepAlive = 1;
	::setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &keepAlive, sizeof(keepAlive));
	const uintptr_t rawHandle = static_cast<uintptr_t>(s);
	SetSocketNonBlocking(rawHandle, true);
	int connRc = ::connect(s, res->ai_addr, res->ai_addrlen);
	const int connErr = (connRc != 0) ? errno : 0;
	::freeaddrinfo(res);
	if (connRc != 0 && connErr != EINPROGRESS) {
		::close(s);
		RealmTraceLog("[NET] immediate connect failed host='%s' port=%u errno=%d", resolvedHost.c_str(), static_cast<unsigned>(resolvedPort), connErr);
		outError = (connErr == ECONNREFUSED)
		    ? "Could not reach Eternal Realm server (connection refused)."
		    : "Could not reach Eternal Realm server.";
		return false;
	}
	if (connRc != 0) {
		const auto connectDeadline = std::chrono::steady_clock::now() + kConnectTimeout;
		bool established = false;
		while (!established) {
			if (connectCancelRequested_.load(std::memory_order_acquire)) {
				::close(s);
				outError = "Connection cancelled.";
				return false;
			}
			const auto now = std::chrono::steady_clock::now();
			if (now >= connectDeadline) {
				::close(s);
				RealmTraceLog("[NET] connect timeout (3500ms) host='%s' port=%u", resolvedHost.c_str(), static_cast<unsigned>(resolvedPort));
				outError = "Could not reach Eternal Realm server.";
				return false;
			}
			const auto remUs = std::chrono::duration_cast<std::chrono::microseconds>(connectDeadline - now).count();
			const auto waitUs = std::min<int64_t>(remUs, kConnectSliceUs);
			fd_set rfds;
			fd_set wfds;
			fd_set efds;
			FD_ZERO(&rfds);
			FD_ZERO(&wfds);
			FD_ZERO(&efds);
			FD_SET(s, &wfds);
			FD_SET(s, &efds);
			int maxFd = s;
			if (wakeRecvSock_ != ~uintptr_t(0)) {
				const int wakeFd = static_cast<int>(wakeRecvSock_);
				FD_SET(wakeFd, &rfds);
				if (wakeFd > maxFd)
					maxFd = wakeFd;
			}
			timeval tv {};
			tv.tv_sec = static_cast<long>(waitUs / 1000000);
			tv.tv_usec = static_cast<long>(waitUs % 1000000);
			const int sel = ::select(maxFd + 1, &rfds, &wfds, &efds, &tv);
			if (wakeRecvSock_ != ~uintptr_t(0)) {
				DrainWakeSocket();
			}
			if (connectCancelRequested_.load(std::memory_order_acquire)) {
				::close(s);
				outError = "Connection cancelled.";
				return false;
			}
			{
				std::lock_guard<std::mutex> netLock(netMutex_);
				if (workerStopRequested_) {
					::close(s);
					outError = "Realm client shutting down.";
					return false;
				}
			}
			if (sel < 0) {
				if (errno == EINTR)
					continue;
				::close(s);
				outError = "Could not reach Eternal Realm server.";
				return false;
			}
			if (sel == 0)
				continue;
			if (FD_ISSET(s, &wfds) || FD_ISSET(s, &efds)) {
				int soErr = 0;
				socklen_t optLen = sizeof(soErr);
				if (::getsockopt(s, SOL_SOCKET, SO_ERROR, &soErr, &optLen) != 0 || soErr != 0) {
					::close(s);
					RealmTraceLog("[NET] async connect failed host='%s' port=%u soErr=%d", resolvedHost.c_str(), static_cast<unsigned>(resolvedPort), soErr);
					outError = (soErr == ECONNREFUSED)
					    ? "Could not reach Eternal Realm server (connection refused)."
					    : "Could not reach Eternal Realm server.";
					return false;
				}
				established = true;
			}
		}
	}
	if (connectCancelRequested_.load(std::memory_order_acquire)) {
		::close(s);
		outError = "Connection cancelled.";
		return false;
	}
	sock_ = rawHandle;
#endif

	const auto handshakeDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);

	// Step 1 (seq = 1): Request server challenge nonce + ephemeral X25519 public key (0-byte payload)
	if (!WorkerEncodeAndQueueFrame(realm::RealmOpcode::OP_AUTH_CHALLENGE_REQ, nullptr, 0, outError)
	    || !WorkerFlushTxBlockingDeadline(handshakeDeadline, outError)) {
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, /*wipeResumeToken=*/false);
		return false;
	}

	realm::RealmPacketHeader respHdr {};
	std::vector<uint8_t> respPayload;
	if (!WorkerRecvHandshakeFrame(handshakeDeadline, respHdr, respPayload, outError, outWipeResume)) {
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, outWipeResume);
		return false;
	}
	if (static_cast<realm::RealmOpcode>(respHdr.opcode) == realm::RealmOpcode::OP_ERROR_RESPONSE
	    && respPayload.size() >= sizeof(realm::ErrorResponsePayload)) {
		realm::ErrorResponsePayload errP {};
		std::memcpy(&errP, respPayload.data(), sizeof(errP));
		errP.message[sizeof(errP.message) - 1] = '\0';
		const auto st = static_cast<realm::RealmStatus>(errP.statusCode);
		outError = realm::FormatClientStatusError(st, PROJECT_VERSION, errP.message);
		if (realm::IsClientUpdateOrAttestationError(st)) {
			outWipeResume = true;
		}
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, outWipeResume);
		return false;
	}
	if (static_cast<realm::RealmOpcode>(respHdr.opcode) != realm::RealmOpcode::OP_AUTH_CHALLENGE_RESP
	    || respPayload.size() != sizeof(realm::AuthChallengeResponsePayload)) {
		outError = "Invalid challenge response from Realm server.";
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, /*wipeResumeToken=*/false);
		return false;
	}

	realm::AuthChallengeResponsePayload chResp {};
	std::memcpy(&chResp, respPayload.data(), sizeof(chResp));
	if (chResp.serverProtocolVersion != realm::ProtocolVersion) {
		outError = realm::FormatClientStatusError(realm::RealmStatus::ERR_PROTOCOL_VERSION_MISMATCH, PROJECT_VERSION);
		outWipeResume = true;
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, /*wipeResumeToken=*/true);
		return false;
	}
	if (IsAllZeroBytes(chResp.serverNonce, sizeof(chResp.serverNonce))
	    || IsAllZeroBytes(chResp.serverEphemeralPk, sizeof(chResp.serverEphemeralPk))) {
		outError = "Invalid challenge cryptographic parameters from Realm server.";
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, /*wipeResumeToken=*/false);
		return false;
	}
	std::memcpy(serverNonce_, chResp.serverNonce, sizeof(serverNonce_));

	// Step 2 (seq = 2): Official Guard Binary Attestation + Ephemeral X25519 Key Exchange
	uint8_t clientPk[realm::PacketKxPublicKeySize] {};
	uint8_t clientSk[realm::PacketKxSecretKeySize] {};
	ScopedSodiumZero clientSkGuard(clientSk, sizeof(clientSk));
	if (crypto_kx_keypair(clientPk, clientSk) != 0 || IsAllZeroBytes(clientPk, sizeof(clientPk))) {
		outError = "Failed to generate ephemeral X25519 keypair.";
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, /*wipeResumeToken=*/false);
		return false;
	}

	DxGuardAttestHandshakeRequestV2 guardReq {};
	ScopedSodiumZero guardReqGuard(&guardReq, sizeof(guardReq));
	if (!DxGuard_BuildAttestationHandshakeV2(
	        serverNonce_,
	        chResp.serverEphemeralPk,
	        clientPk,
	        realm::kClientBuildVersion,
	        &guardReq)
	    || IsAllZeroBytes(guardReq.clientNonce, sizeof(guardReq.clientNonce))
	    || IsAllZeroBytes(guardReq.clientTextSectionHash, sizeof(guardReq.clientTextSectionHash))) {
		outError = realm::FormatClientStatusError(realm::RealmStatus::ERR_ATTESTATION_FAILED, PROJECT_VERSION);
		outWipeResume = true;
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, /*wipeResumeToken=*/true);
		return false;
	}

	// Bind AEAD packet nonces to the exact clientNonce generated inside DxGuard_BuildAttestationHandshakeV2.
	std::memcpy(clientNonce_, guardReq.clientNonce, sizeof(clientNonce_));

	realm::AttestHandshakeRequestPayload attReq {};
	static_assert(sizeof(attReq) == sizeof(guardReq), "AttestHandshakeRequestPayload must match DxGuardAttestHandshakeRequestV2");
	std::memcpy(&attReq, &guardReq, sizeof(attReq));

	if (!WorkerEncodeAndQueueFrame(realm::RealmOpcode::OP_ATTEST_HANDSHAKE_REQ, &attReq, sizeof(attReq), outError)
	    || !WorkerFlushTxBlockingDeadline(handshakeDeadline, outError)) {
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, /*wipeResumeToken=*/false);
		return false;
	}

	if (!WorkerRecvHandshakeFrame(handshakeDeadline, respHdr, respPayload, outError, outWipeResume)) {
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, outWipeResume);
		return false;
	}
	if (static_cast<realm::RealmOpcode>(respHdr.opcode) == realm::RealmOpcode::OP_ERROR_RESPONSE
	    && respPayload.size() >= sizeof(realm::ErrorResponsePayload)) {
		realm::ErrorResponsePayload errP {};
		std::memcpy(&errP, respPayload.data(), sizeof(errP));
		errP.message[sizeof(errP.message) - 1] = '\0';
		const auto st = static_cast<realm::RealmStatus>(errP.statusCode);
		outError = realm::FormatClientStatusError(st, PROJECT_VERSION, errP.message);
		if (realm::IsClientUpdateOrAttestationError(st)) {
			outWipeResume = true;
		}
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, outWipeResume);
		return false;
	}
	if (static_cast<realm::RealmOpcode>(respHdr.opcode) != realm::RealmOpcode::OP_ATTEST_HANDSHAKE_RESP
	    || respPayload.size() != sizeof(realm::AttestHandshakeResponsePayload)) {
		outError = "Binary attestation handshake failed.";
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, /*wipeResumeToken=*/false);
		return false;
	}

	realm::AttestHandshakeResponsePayload attResp {};
	std::memcpy(&attResp, respPayload.data(), sizeof(attResp));
	const auto attStatus = static_cast<realm::RealmStatus>(attResp.statusCode);
	if (attStatus != realm::RealmStatus::OK) {
		if (realm::IsClientUpdateOrAttestationError(attStatus)) {
			outError = realm::FormatClientStatusError(attStatus, PROJECT_VERSION);
			outWipeResume = true;
		} else {
			outError = fmt::format("Attestation rejected: {}", realm::StatusToString(attStatus));
		}
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, outWipeResume);
		return false;
	}

	// Derive directional XChaCha20-Poly1305 session keys strictly before any auth/login/resume packet.
	if (crypto_kx_client_session_keys(clientRxKey_, clientTxKey_, clientPk, clientSk, chResp.serverEphemeralPk) != 0) {
		outError = "Secure session key exchange failed.";
		WorkerCloseAndResetSocket(outError, /*signalDisconnect=*/false, /*wipeResumeToken=*/false);
		return false;
	}
	sodium_memzero(clientSk, sizeof(clientSk));
	aeadActive_ = true;
	connected_.store(true, std::memory_order_release);
	RealmTraceLog("[CRYPTO] Protocol v2 handshake complete on async net thread; X25519 + XChaCha20-Poly1305 AEAD active (next clientSeq=%u)",
	    static_cast<unsigned>(clientSeq_ + 1U));
	return true;
}

bool RealmClient::WorkerDrainRxNonBlocking(std::string &outError, bool &outWipeResume)
{
	outWipeResume = false;
	if (sock_ == ~uintptr_t(0))
		return false;

	uint8_t tmp[16384];
	size_t totalReadThisPass = 0;
	constexpr size_t kMaxReadBytesPerPass = 262144U;
	while (totalReadThisPass < kMaxReadBytesPerPass) {
#ifdef _WIN32
		const int n = ::recv(static_cast<SOCKET>(sock_), reinterpret_cast<char *>(tmp), sizeof(tmp), 0);
		if (n > 0) {
			workerRxBuf_.insert(workerRxBuf_.end(), tmp, tmp + n);
			totalReadThisPass += static_cast<size_t>(n);
			continue;
		}
		if (n == 0) {
			outError = "Connection closed by Realm server (TCP EOF).";
			return false;
		}
		const int wsaErr = ::WSAGetLastError();
		if (wsaErr == WSAEINTR)
			continue;
		if (wsaErr == WSAEWOULDBLOCK)
			break;
		outError = fmt::format("Realm socket receive error (wsaErr={}).", wsaErr);
		return false;
#else
		const ssize_t n = ::recv(static_cast<int>(sock_), tmp, sizeof(tmp), 0);
		if (n > 0) {
			workerRxBuf_.insert(workerRxBuf_.end(), tmp, tmp + n);
			totalReadThisPass += static_cast<size_t>(n);
			continue;
		}
		if (n == 0) {
			outError = "Connection closed by Realm server (TCP EOF).";
			return false;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			break;
		outError = fmt::format("Realm socket receive error (errno={}).", errno);
		return false;
#endif
	}

	return WorkerProcessRxFrames(outError, outWipeResume);
}

bool RealmClient::WorkerProcessRxFrames(std::string &outError, bool &outWipeResume)
{
	outWipeResume = false;
	size_t consumed = 0;
	while (workerRxBuf_.size() - consumed >= sizeof(realm::RealmPacketHeader)) {
		realm::RealmPacketHeader hdr {};
		std::memcpy(&hdr, workerRxBuf_.data() + consumed, sizeof(hdr));

		if (hdr.magic != realm::ProtocolMagic) {
			outError = "Malformed packet header received from Realm server.";
			return false;
		}
		if (hdr.version != realm::ProtocolVersion) {
			outError = realm::FormatClientStatusError(realm::RealmStatus::ERR_PROTOCOL_VERSION_MISMATCH, PROJECT_VERSION);
			outWipeResume = true;
			return false;
		}
		if (hdr.reserved != 0) {
			outError = "Malformed packet header received from Realm server.";
			return false;
		}
		if (hdr.sequenceNumber == 0
		    || hdr.sequenceNumber <= lastServerSeq_
		    || hdr.sequenceNumber == std::numeric_limits<uint32_t>::max()) {
			outError = realm::StatusToString(realm::RealmStatus::ERR_REPLAY_DETECTED);
			return false;
		}

		// Post-handshake: ZERO plaintext fallback. Must carry PACKET_FLAG_AEAD_ENCRYPTED,
		// all-zero mac[16], and wire payload length in [16..65552].
		if (!aeadActive_
		    || hdr.flags != realm::PACKET_FLAG_AEAD_ENCRYPTED
		    || !IsAllZeroBytes(hdr.mac, sizeof(hdr.mac))
		    || hdr.payloadLength < realm::PacketAeadTagSize
		    || hdr.payloadLength > realm::MaxWirePayloadSize) {
			outError = "Realm encrypted packet header validation failed.";
			return false;
		}

		const size_t totalFrameBytes = sizeof(hdr) + hdr.payloadLength;
		if (workerRxBuf_.size() - consumed < totalFrameBytes) {
			// Wait for remaining TCP stream bytes of this frame.
			break;
		}

		const uint8_t *cipherPtr = workerRxBuf_.data() + consumed + sizeof(hdr);
		const uint32_t wirePayloadLen = hdr.payloadLength;
		const uint32_t plaintextLen = wirePayloadLen - static_cast<uint32_t>(realm::PacketAeadTagSize);

		uint8_t nonce[realm::PacketAeadNonceSize] {};
		ScopedSodiumZero nonceGuard(nonce, sizeof(nonce));
		BuildAeadPacketNonce(/*clientToServer=*/false, hdr.sequenceNumber, serverNonce_, clientNonce_, nonce);

		std::vector<uint8_t> plainPayload(plaintextLen);
		uint8_t dummyPlainByte = 0;
		unsigned char *plainPtr = (plaintextLen > 0) ? plainPayload.data() : &dummyPlainByte;
		unsigned long long decryptedLen = 0;
		const int decRc = crypto_aead_xchacha20poly1305_ietf_decrypt(
		    plainPtr,
		    &decryptedLen,
		    nullptr,
		    cipherPtr,
		    wirePayloadLen,
		    reinterpret_cast<const unsigned char *>(&hdr),
		    sizeof(hdr),
		    nonce,
		    clientRxKey_);
		if (decRc != 0 || decryptedLen != plaintextLen) {
			outError = "Realm packet AEAD decryption or authentication failed.";
			return false;
		}

		// Advance server sequence high-water mark ONLY after AEAD verification succeeds.
		lastServerSeq_ = hdr.sequenceNumber;
		hdr.payloadLength = plaintextLen;
		consumed += totalFrameBytes;

		if (!WorkerDispatchInboundFrame(hdr, plainPayload, outError, outWipeResume)) {
			if (consumed > 0) {
				workerRxBuf_.erase(workerRxBuf_.begin(), workerRxBuf_.begin() + static_cast<std::ptrdiff_t>(consumed));
			}
			return false;
		}
	}

	if (consumed > 0) {
		workerRxBuf_.erase(workerRxBuf_.begin(), workerRxBuf_.begin() + static_cast<std::ptrdiff_t>(consumed));
	}
	return true;
}

bool RealmClient::WorkerDispatchInboundFrame(
    const realm::RealmPacketHeader &hdr,
    const std::vector<uint8_t> &payload,
    std::string &outError,
    bool &outWipeResume)
{
	outWipeResume = false;
	const auto rxOpcode = static_cast<realm::RealmOpcode>(hdr.opcode);
	const auto now = std::chrono::steady_clock::now();

	if (rxOpcode == realm::RealmOpcode::OP_ERROR_RESPONSE) {
		if (payload.size() < sizeof(realm::ErrorResponsePayload)) {
			outError = "Malformed error packet received from Realm server.";
			return false;
		}
		realm::ErrorResponsePayload errPayload {};
		std::memcpy(&errPayload, payload.data(), sizeof(errPayload));
		errPayload.message[sizeof(errPayload.message) - 1] = '\0';
		const auto errStatus = static_cast<realm::RealmStatus>(errPayload.statusCode);
		const std::string errMsg = realm::FormatClientStatusError(errStatus, PROJECT_VERSION, errPayload.message);

		bool supersededOrBanned = false;
		if (IsFatalSessionErrorPayload(errPayload, supersededOrBanned)) {
			outError = errMsg;
			outWipeResume = supersededOrBanned;
			return false;
		}

		// Match oldest in-flight RPC whose requestOpcode matches (or front if requestOpcode == 0).
		auto matchIt = workerInFlightRpcs_.end();
		for (auto it = workerInFlightRpcs_.begin(); it != workerInFlightRpcs_.end(); ++it) {
			if (errPayload.requestOpcode == 0 || static_cast<uint16_t>(it->reqOpcode) == errPayload.requestOpcode) {
				matchIt = it;
				break;
			}
		}

		if (matchIt != workerInFlightRpcs_.end()) {
			WorkerPendingRpc matched = std::move(*matchIt);
			workerInFlightRpcs_.erase(matchIt);
			const bool rateLimited = (errStatus == realm::RealmStatus::ERR_AUTH_RATE_LIMITED);
			const bool wipeToken = rateLimited && (matched.reqOpcode == realm::RealmOpcode::OP_AUTH_RESUME_REQ);
			{
				std::lock_guard<std::mutex> netLock(netMutex_);
				WorkerResolveRpcFailure(matched, hdr, payload, errMsg, /*connectionLost=*/false, wipeToken);
				netCv_.notify_all();
			}
			if (rateLimited) {
				outError = errMsg;
				outWipeResume = wipeToken;
				return false;
			}
			return true;
		}

		RealmTraceLog("[ASYNC_ERR] Unmatched OP_ERROR_RESPONSE req=0x%04X status=%u msg='%s'",
		    static_cast<unsigned>(errPayload.requestOpcode),
		    static_cast<unsigned>(errPayload.statusCode),
		    errPayload.message);
		return true;
	}

	// Strict FIFO match against in-flight RPCs awaiting rxOpcode.
	for (auto it = workerInFlightRpcs_.begin(); it != workerInFlightRpcs_.end(); ++it) {
		if (it->expectedRespOpcode == rxOpcode) {
			WorkerPendingRpc matched = std::move(*it);
			workerInFlightRpcs_.erase(it);
			lastPacketSentTick_.store(SDL_GetTicks(), std::memory_order_release);

			std::lock_guard<std::mutex> netLock(netMutex_);
			if (matched.isSync) {
				if (matched.syncResult) {
					matched.syncResult->hdr = hdr;
					matched.syncResult->payload = payload;
					matched.syncResult->ok = true;
					matched.syncResult->done = true;
				}
			} else {
				if (matched.asyncMeta.kind == AsyncReplyKind::HeroSave) {
					asyncHeroSaveInFlight_.store(false, std::memory_order_release);
				} else if (matched.asyncMeta.kind == AsyncReplyKind::ItemPickup || matched.asyncMeta.kind == AsyncReplyKind::ItemDrop) {
					asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
				} else if (matched.asyncMeta.kind == AsyncReplyKind::Ping) {
					pingInFlight_.store(false, std::memory_order_release);
				} else if (matched.asyncMeta.kind == AsyncReplyKind::PrivateInboxPoll) {
					inboxPollInFlight_.store(false, std::memory_order_release);
				}
				CompletedAsyncReply reply {};
				reply.meta = matched.asyncMeta;
				reply.meta.sentAt = matched.sentAt;
				reply.ok = true;
				reply.connectionLost = false;
				reply.hdr = hdr;
				reply.payload = payload;
				reply.recvAt = now;
				completedAsyncQueue_.push_back(std::move(reply));
			}
			netCv_.notify_all();
			return true;
		}
	}

	if (IsKnownAsyncServerPushOpcode(rxOpcode)) {
		return WorkerHandleAsyncNotification(rxOpcode, payload, outError, outWipeResume);
	}

	RealmTraceLog("[PROTO_ERR] Unexpected inbound opcode=0x%04X len=%zu; closing socket",
	    static_cast<unsigned>(rxOpcode), payload.size());
	outError = "Unexpected protocol packet received from Realm server.";
	return false;
}

void RealmClient::NetworkThreadMain()
{
	for (;;) {
		// 1. Drain outbound command queue under netMutex_ (brief lock, zero socket I/O while locked).
		std::deque<OutboundCmd> batch;
		bool stopNow = false;
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			stopNow = workerStopRequested_;
			outboundQueue_.DrainInto(batch);
		}
		if (stopNow) {
			WorkerCloseAndResetSocket("Realm client shutting down.", /*signalDisconnect=*/false, /*wipeResumeToken=*/false);
			break;
		}

		bool socketJustFailed = false;
		std::string failReason;
		bool failWipeResume = false;

		while (!batch.empty()) {
			OutboundCmd cmd = std::move(batch.front());
			batch.pop_front();

			if (cmd.kind == OutboundCmd::Kind::CloseSocket) {
				WorkerCloseAndResetSocket("Connection closed.", /*signalDisconnect=*/false, /*wipeResumeToken=*/false);
				if (cmd.closeBarrier) {
					std::lock_guard<std::mutex> netLock(netMutex_);
					cmd.closeBarrier->done = true;
					netCv_.notify_all();
				}
				continue;
			}

			if (cmd.kind == OutboundCmd::Kind::ConnectAndAttest) {
				std::string connErr;
				bool wipeResume = false;
				const bool ok = WorkerConnectAndAttest(cmd.host, cmd.port, connErr, wipeResume);
				if (cmd.connectResult) {
					std::lock_guard<std::mutex> netLock(netMutex_);
					cmd.connectResult->ok = ok;
					cmd.connectResult->wipeResumeToken = wipeResume;
					cmd.connectResult->error = std::move(connErr);
					cmd.connectResult->done = true;
					netCv_.notify_all();
				}
				continue;
			}

			if (cmd.kind == OutboundCmd::Kind::SendFireAndForget) {
				if (sock_ == ~uintptr_t(0) || !aeadActive_) {
					continue;
				}
				std::string encErr;
				if (!WorkerEncodeAndQueueFrame(cmd.opcode, cmd.payload.empty() ? nullptr : cmd.payload.data(),
				        static_cast<uint32_t>(cmd.payload.size()), encErr)) {
					socketJustFailed = true;
					failReason = std::move(encErr);
					break;
				}
				continue;
			}

			if (cmd.kind == OutboundCmd::Kind::SendRpc) {
				WorkerPendingRpc pending {};
				pending.reqOpcode = cmd.opcode;
				pending.expectedRespOpcode = cmd.expectedRespOpcode;
				pending.isSync = cmd.isSync;
				pending.asyncMeta = cmd.asyncMeta;
				pending.syncResult = std::move(cmd.syncResult);
				pending.sentAt = std::chrono::steady_clock::now();
				pending.deadline = pending.sentAt + std::chrono::seconds(8);

				if (sock_ == ~uintptr_t(0) || !aeadActive_) {
					std::lock_guard<std::mutex> netLock(netMutex_);
					WorkerResolveRpcFailure(pending, realm::RealmPacketHeader {}, {}, "Not connected to Realm server.",
					    /*connectionLost=*/true, /*wipeResumeToken=*/false);
					netCv_.notify_all();
					continue;
				}

				std::string encErr;
				if (!WorkerEncodeAndQueueFrame(cmd.opcode, cmd.payload.empty() ? nullptr : cmd.payload.data(),
				        static_cast<uint32_t>(cmd.payload.size()), encErr)) {
					workerInFlightRpcs_.push_back(std::move(pending));
					socketJustFailed = true;
					failReason = std::move(encErr);
					break;
				}
				workerInFlightRpcs_.push_back(std::move(pending));
			}
		}

		// Re-queue any unprocessed batch items if we broke out early on failure, then fail the connection.
		if (socketJustFailed) {
			if (!batch.empty()) {
				std::lock_guard<std::mutex> netLock(netMutex_);
				while (!batch.empty()) {
					OutboundCmd &tail = batch.back();
					const bool isHigh = (tail.kind == OutboundCmd::Kind::SendFireAndForget)
					    && IsHighPriorityOutboundOpcode(tail.opcode);
					outboundQueue_.RequeueFront(isHigh, std::move(tail));
					batch.pop_back();
				}
			}
			WorkerCloseAndResetSocket(failReason, /*signalDisconnect=*/true, failWipeResume);
			continue;
		}

		// 2. Immediately attempt non-blocking flush of any newly queued TX bytes.
		if (sock_ != ~uintptr_t(0) && workerTxOffset_ < workerTxBuf_.size()) {
			std::string txErr;
			if (!WorkerFlushTxNonBlocking(txErr)) {
				WorkerCloseAndResetSocket(txErr, /*signalDisconnect=*/true, /*wipeResumeToken=*/false);
				continue;
			}
		}

		// 3. Enforce bounded 8s per-RPC timeout on oldest in-flight RPC.
		if (sock_ != ~uintptr_t(0) && !workerInFlightRpcs_.empty()) {
			const auto now = std::chrono::steady_clock::now();
			if (now >= workerInFlightRpcs_.front().deadline) {
				WorkerCloseAndResetSocket("Realm server request timed out.", /*signalDisconnect=*/true, /*wipeResumeToken=*/false);
				continue;
			}
		}

		// 4. Wait in select() on wakeRecvSock_ + TCP sock_ (sub-millisecond wakeup on outboundQueue push).
		fd_set rfds;
		fd_set wfds;
		fd_set efds;
		FD_ZERO(&rfds);
		FD_ZERO(&wfds);
		FD_ZERO(&efds);

		const bool hasTcpSock = (sock_ != ~uintptr_t(0));
		const bool hasWakeSock = (wakeRecvSock_ != ~uintptr_t(0));
		const bool wantWrite = hasTcpSock && (workerTxOffset_ < workerTxBuf_.size());

		if (!hasTcpSock && !hasWakeSock) {
			// Fallback if loopback wake sockets unavailable while disconnected: wait on condition variable.
			std::unique_lock<std::mutex> netLock(netMutex_);
			netCv_.wait_for(netLock, std::chrono::milliseconds(5), [&]() {
				return workerStopRequested_ || !outboundQueue_.Empty();
			});
			continue;
		}

		timeval tv {};
		if (!hasWakeSock) {
			tv.tv_sec = 0;
			tv.tv_usec = 2000; // 2ms fallback poll if wake socket pair failed to create
		} else if (!workerInFlightRpcs_.empty()) {
			tv.tv_sec = 0;
			tv.tv_usec = 10000; // 10ms timeout check granularity while RPCs are in flight
		} else {
			tv.tv_sec = 0;
			tv.tv_usec = 25000; // 25ms idle heartbeat wakeup
		}

#ifdef _WIN32
		if (hasWakeSock)
			FD_SET(static_cast<SOCKET>(wakeRecvSock_), &rfds);
		if (hasTcpSock) {
			const SOCKET rawSock = static_cast<SOCKET>(sock_);
			FD_SET(rawSock, &rfds);
			FD_SET(rawSock, &efds);
			if (wantWrite)
				FD_SET(rawSock, &wfds);
		}
		const int sel = ::select(0, &rfds, wantWrite ? &wfds : nullptr, hasTcpSock ? &efds : nullptr, &tv);
		if (sel < 0) {
			const int wsaErr = ::WSAGetLastError();
			if (wsaErr == WSAEINTR)
				continue;
			if (hasTcpSock) {
				WorkerCloseAndResetSocket(fmt::format("Realm socket select error (wsaErr={}).", wsaErr),
				    /*signalDisconnect=*/true, /*wipeResumeToken=*/false);
			}
			continue;
		}
		if (hasWakeSock && FD_ISSET(static_cast<SOCKET>(wakeRecvSock_), &rfds)) {
			DrainWakeSocket();
		}
		if (hasTcpSock) {
			const SOCKET rawSock = static_cast<SOCKET>(sock_);
			if (FD_ISSET(rawSock, &efds)) {
				int soErr = 0;
				int optLen = sizeof(soErr);
				::getsockopt(rawSock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&soErr), &optLen);
				if (soErr != 0 || !FD_ISSET(rawSock, &rfds)) {
					WorkerCloseAndResetSocket(fmt::format("Realm socket error event (wsaErr={}).", soErr),
					    /*signalDisconnect=*/true, /*wipeResumeToken=*/false);
					continue;
				}
			}
			if (wantWrite && FD_ISSET(rawSock, &wfds)) {
				std::string txErr;
				if (!WorkerFlushTxNonBlocking(txErr)) {
					WorkerCloseAndResetSocket(txErr, /*signalDisconnect=*/true, /*wipeResumeToken=*/false);
					continue;
				}
			}
			if (FD_ISSET(rawSock, &rfds)) {
				std::string rxErr;
				bool wipeResume = false;
				if (!WorkerDrainRxNonBlocking(rxErr, wipeResume)) {
					WorkerCloseAndResetSocket(rxErr, /*signalDisconnect=*/true, wipeResume);
					continue;
				}
			}
		}
#else
		int maxFd = -1;
		if (hasWakeSock) {
			const int wakeFd = static_cast<int>(wakeRecvSock_);
			FD_SET(wakeFd, &rfds);
			if (wakeFd > maxFd)
				maxFd = wakeFd;
		}
		if (hasTcpSock) {
			const int rawSock = static_cast<int>(sock_);
			FD_SET(rawSock, &rfds);
			FD_SET(rawSock, &efds);
			if (wantWrite)
				FD_SET(rawSock, &wfds);
			if (rawSock > maxFd)
				maxFd = rawSock;
		}
		const int sel = ::select(maxFd + 1, &rfds, wantWrite ? &wfds : nullptr, hasTcpSock ? &efds : nullptr, &tv);
		if (sel < 0) {
			if (errno == EINTR)
				continue;
			if (hasTcpSock) {
				WorkerCloseAndResetSocket(fmt::format("Realm socket select error (errno={}).", errno),
				    /*signalDisconnect=*/true, /*wipeResumeToken=*/false);
			}
			continue;
		}
		if (hasWakeSock && FD_ISSET(static_cast<int>(wakeRecvSock_), &rfds)) {
			DrainWakeSocket();
		}
		if (hasTcpSock) {
			const int rawSock = static_cast<int>(sock_);
			if (FD_ISSET(rawSock, &efds)) {
				int soErr = 0;
				socklen_t optLen = sizeof(soErr);
				::getsockopt(rawSock, SOL_SOCKET, SO_ERROR, &soErr, &optLen);
				if (soErr != 0 || !FD_ISSET(rawSock, &rfds)) {
					WorkerCloseAndResetSocket(fmt::format("Realm socket error event (errno={}).", soErr),
					    /*signalDisconnect=*/true, /*wipeResumeToken=*/false);
					continue;
				}
			}
			if (wantWrite && FD_ISSET(rawSock, &wfds)) {
				std::string txErr;
				if (!WorkerFlushTxNonBlocking(txErr)) {
					WorkerCloseAndResetSocket(txErr, /*signalDisconnect=*/true, /*wipeResumeToken=*/false);
					continue;
				}
			}
			if (FD_ISSET(rawSock, &rfds)) {
				std::string rxErr;
				bool wipeResume = false;
				if (!WorkerDrainRxNonBlocking(rxErr, wipeResume)) {
					WorkerCloseAndResetSocket(rxErr, /*signalDisconnect=*/true, wipeResume);
					continue;
				}
			}
		}
#endif
	}
}

void RealmClient::SyncWorkerDisconnectStateLocked()
{
	bool signaled = false;
	bool allowOneShot = false;
	bool wipeResume = false;
	std::string reason;
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		if (workerDisconnectWipeResume_) {
			wipeResume = true;
			workerDisconnectWipeResume_ = false;
		}
		if (workerDisconnectSignaled_) {
			signaled = true;
			allowOneShot = workerDisconnectAllowOneShot_;
			reason = std::move(workerDisconnectReason_);
			workerDisconnectSignaled_ = false;
			workerDisconnectAllowOneShot_ = false;
			workerDisconnectReason_.clear();
		} else if (!workerDisconnectReason_.empty()) {
			reason = std::move(workerDisconnectReason_);
			workerDisconnectReason_.clear();
		}
	}
	if (!reason.empty()) {
		lastDisconnectError_ = reason;
		if (wipeResume && activeGameId_ == 0 && pendingLobbyNotice_.empty()) {
			pendingLobbyNotice_ = reason;
		}
	}
	if (wipeResume) {
		WipeResumeToken();
	}
	if (signaled && activeGameId_ != 0) {
		asyncItemTx_.OnDisconnect();
		asyncHeroSaveCoalescer_.Reset();
		asyncItemRpcLockedAtomic_.store(false, std::memory_order_release);
		if (!inGameDisconnectPending_) {
			inGameDisconnectPending_ = true;
			allowOneShotExitSave_ = allowOneShot && hasResumeToken_;
			inGameDisconnectReason_ = reason.empty() ? "Connection to the Realm server was lost." : reason;
			oneShotExitSaveAttempted_ = false;
			RealmTraceLog("[DISCONNECT] Forced in-game disconnect synced from net thread activeGameId=%llu allowOneShotSave=%d reason='%s'",
			    static_cast<unsigned long long>(activeGameId_),
			    allowOneShotExitSave_ ? 1 : 0,
			    inGameDisconnectReason_.c_str());
		} else if (!allowOneShot) {
			allowOneShotExitSave_ = false;
		}
		inGameDisconnectPendingAtomic_.store(true, std::memory_order_release);
	}
}

bool RealmClient::InitializeGuard()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (guardInitialized_.load(std::memory_order_acquire))
		return true;

	// Verify exact MinGW x86_64 engine-table strides matching GUARD-INT-1B C-ABI.
	static_assert(sizeof(AllItemsList[0]) == 48, "AllItemsList[0] stride must be 48 bytes on x64");
	static_assert(sizeof(UniqueItems[0]) == 112, "UniqueItems[0] stride must be 112 bytes on x64");
	static_assert(sizeof(SpellsData[0]) == 24, "SpellsData[0] stride must be 24 bytes on x64");
	static_assert(sizeof(MonstersData[0]) == 88, "MonstersData[0] stride must be 88 bytes on x64");
	static_assert(sizeof(realm::AttestHandshakeRequestPayload) == sizeof(DxGuardAttestHandshakeRequestV2),
	    "Protocol v2 AttestHandshakeRequestPayload must be 132 bytes");
	static_assert(sizeof(realm::WardenChallengePayload) == 28, "WardenChallengePayload must be 28 bytes");
	static_assert(sizeof(realm::WardenResponsePayload) == 52, "WardenResponsePayload must be 52 bytes");
	static_assert(sizeof(realm::WardenVerdictPayload) == 16, "WardenVerdictPayload must be 16 bytes");

	DxGuardEngineTableView tableView {};
	tableView.allItemsList = AllItemsList;
	tableView.allItemsCount = DX_GUARD_EXPECTED_ALL_ITEMS_COUNT;
	tableView.allItemsStride = sizeof(AllItemsList[0]);
	tableView.uniqueItemsList = UniqueItems;
	tableView.uniqueItemsCount = DX_GUARD_EXPECTED_UNIQUE_ITEMS_COUNT;
	tableView.uniqueItemsStride = sizeof(UniqueItems[0]);
	tableView.spellsDataList = SpellsData;
	tableView.spellsDataCount = DX_GUARD_EXPECTED_SPELLS_COUNT;
	tableView.spellsDataStride = sizeof(SpellsData[0]);
	tableView.monstersDataList = MonstersData;
	tableView.monstersDataCount = DX_GUARD_EXPECTED_MONSTERS_COUNT;
	tableView.monstersDataStride = sizeof(MonstersData[0]);
	tableView.clientBuildVersion = realm::kClientBuildVersion;
	tableView.tableLayoutMode = DX_GUARD_TABLE_LAYOUT_CLIENT;

	const bool ok = DxGuard_Initialize(&tableView);
	guardInitialized_.store(ok, std::memory_order_release);

	if (ok) {
		uint8_t onDiskTextHash[32] {};
		if (DxGuard_ComputeOnDiskTextHash(onDiskTextHash)) {
			RealmTraceLog("[GUARD] Initialized build=0x%08X tables=(%zu/%zu/%zu/%zu) strides=(%zu/%zu/%zu/%zu) textHash=%s",
			    static_cast<unsigned>(tableView.clientBuildVersion),
			    tableView.allItemsCount, tableView.uniqueItemsCount,
			    tableView.spellsDataCount, tableView.monstersDataCount,
			    tableView.allItemsStride, tableView.uniqueItemsStride,
			    tableView.spellsDataStride, tableView.monstersDataStride,
			    FormatHexBytes32(onDiskTextHash).c_str());
		} else {
			RealmTraceLog("[GUARD] Initialized build=0x%08X (on-disk PE text hash unavailable on this platform)",
			    static_cast<unsigned>(tableView.clientBuildVersion));
		}
	} else {
		RealmTraceLog("[GUARD] DxGuard_Initialize FAILED (stub build or integrity failure) — Closed Realm disabled (fail-closed)");
	}
	return ok;
}

void RealmClient::SetInGameGuardVerificationArmed(bool armed)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	inGameGuardArmed_.store(armed, std::memory_order_release);
	lastGuardVerifyTickMs_ = 0;
	guardCanaryViolationLogged_ = false;
	if (armed) {
		SealLocalPlayerGuardStats();
	}
}

void RealmClient::SealLocalPlayerGuardStats()
{
	if (!gbIsClosedRealm || !IsGuardInitialized())
		return;
	if (Players.empty() || MyPlayer == nullptr)
		return;
	const DxGuardPlayerStatSnapshot snap = BuildGuardStatSnapshot(*MyPlayer);
	DxGuard_SealPlayerStats(&snap);
}

void RealmClient::VerifyLocalPlayerGuardCanaries()
{
	if (!gbIsClosedRealm || !IsGuardInitialized() || !inGameGuardArmed_.load(std::memory_order_acquire))
		return;
	if (!gbRunGame || activeGameId_ == 0 || Players.empty() || MyPlayer == nullptr)
		return;
	if (HasInGameDisconnectPending())
		return;

	// Audit 2 (CLI-BLK-03): Run Guard canary verification every simulation tick (25Hz) without a 1000ms blind window.
	lastGuardVerifyTickMs_ = SDL_GetTicks64();

	const Player &myPlayer = *MyPlayer;
	const DxGuardPlayerStatSnapshot snap = BuildGuardStatSnapshot(myPlayer);
	const bool statsOk = DxGuard_VerifyPlayerStats(&snap);
	const bool tickOk = DxGuard_ValidateTickRate(static_cast<uint32_t>(sgGameInitInfo.nTickRate));

	uint32_t stashItemCount = 0;
	for (const Item &item : Stash.stashList) {
		if (!item.isEmpty())
			++stashItemCount;
	}
	const int32_t physicalStashGold = std::max(0, GetPhysicalStashGoldTotal());
	const int32_t legacyStashGold = std::max(0, Stash.gold);
	const uint32_t effectiveStashGold = static_cast<uint32_t>(std::max(physicalStashGold, legacyStashGold));
	const bool boundsOk = DxGuard_ValidateGoldAndStashBounds(
	    static_cast<int32_t>(myPlayer._pGold),
	    stashItemCount,
	    effectiveStashGold);

	if ((!statsOk || !tickOk || !boundsOk) && !guardCanaryViolationLogged_) {
		guardCanaryViolationLogged_ = true;
		RealmTraceLog("[GUARD] Canary violation latched statsOk=%d tickOk=%d boundsOk=%d tickRate=%u gold=%d stashItems=%u stashGold=%u",
		    statsOk ? 1 : 0,
		    tickOk ? 1 : 0,
		    boundsOk ? 1 : 0,
		    static_cast<unsigned>(sgGameInitInfo.nTickRate),
		    myPlayer._pGold,
		    static_cast<unsigned>(stashItemCount),
		    static_cast<unsigned>(effectiveStashGold));
	}
}

void RealmClient::CloseAndResetConnection() noexcept
{
	connected_.store(false, std::memory_order_release);
	authenticated_.store(false, std::memory_order_release);
	cachedServerVersion_.clear();

	std::shared_ptr<SyncBarrier> barrier;
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		if (workerRunning_ && !workerStopRequested_) {
			barrier = std::make_shared<SyncBarrier>();
			OutboundCmd cmd {};
			cmd.kind = OutboundCmd::Kind::CloseSocket;
			cmd.closeBarrier = barrier;
			outboundQueue_.PushNormal(std::move(cmd));
			WakeWorker();
		}
	}
	if (barrier) {
		std::unique_lock<std::mutex> netLock(netMutex_);
		netCv_.wait_for(netLock, std::chrono::seconds(2), [&]() {
			return barrier->done || !workerRunning_ || workerStopRequested_;
		});
	}
}

bool RealmClient::ParseRealmHostPort(const std::string &input, uint16_t defaultPort, std::string &outHost, uint16_t &outPort)
{
	auto trimAscii = [](const std::string &s) -> std::string {
		const auto first = s.find_first_not_of(" \t\r\n\v\f");
		if (first == std::string::npos)
			return {};
		const auto last = s.find_last_not_of(" \t\r\n\v\f");
		return s.substr(first, last - first + 1);
	};

	const uint16_t fallbackPort = defaultPort != 0 ? defaultPort : realm::DefaultRealmPort;
	std::string trimmed = trimAscii(input);
	outPort = fallbackPort;

	if (trimmed.empty()) {
		outHost.clear();
		return false;
	}

	const auto firstColon = trimmed.find(':');
	if (firstColon != std::string::npos && trimmed.rfind(':') == firstColon) {
		const std::string hostPart = trimAscii(trimmed.substr(0, firstColon));
		const std::string portPart = trimAscii(trimmed.substr(firstColon + 1));
		if (!portPart.empty()) {
			bool allDigits = true;
			unsigned long parsed = 0;
			for (char ch : portPart) {
				if (ch < '0' || ch > '9') {
					allDigits = false;
					break;
				}
				parsed = parsed * 10UL + static_cast<unsigned long>(ch - '0');
				if (parsed > 65535UL) {
					allDigits = false;
					break;
				}
			}
			if (allDigits && parsed >= 1UL && parsed <= 65535UL) {
				outPort = static_cast<uint16_t>(parsed);
			}
		}
		trimmed = hostPart;
	}

	outHost = std::move(trimmed);
	return !outHost.empty();
}

void RealmClient::SetServerEndpoint(std::string host, uint16_t port)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::string cleanHost;
	uint16_t newPort = port != 0 ? port : realm::DefaultRealmPort;
	if (!ParseRealmHostPort(host, newPort, cleanHost, newPort)) {
		cleanHost = "127.0.0.1";
	}
	if (serverHost_ != cleanHost || serverPort_ != newPort) {
		serverHost_ = std::move(cleanHost);
		serverPort_ = newPort;
		if (IsConnected() || hasResumeToken_) {
			CloseAndResetConnection();
			WipeResumeToken();
		}
	}
}

void RealmClient::RequestCancelConnect() noexcept
{
	connectCancelRequested_.store(true, std::memory_order_release);
	std::lock_guard<std::mutex> netLock(netMutex_);
	WakeWorker();
	netCv_.notify_all();
}

void RealmClient::ClearCancelConnect() noexcept
{
	connectCancelRequested_.store(false, std::memory_order_release);
}

bool RealmClient::IsConnectCancelRequested() const noexcept
{
	return connectCancelRequested_.load(std::memory_order_acquire);
}

void RealmClient::Disconnect()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	connectCancelRequested_.store(false, std::memory_order_release);
	inGameGuardArmed_.store(false, std::memory_order_release);
	lastGuardVerifyTickMs_ = 0;
	guardCanaryViolationLogged_ = false;
	lastSaveRejectWarnMs_ = 0;
	StopNetworkThread();
	WipeResumeToken();
	asyncItemTx_.Reset();
	asyncHeroSaveCoalescer_.Reset();
	asyncItemRpcLockedAtomic_.store(false, std::memory_order_release);
	asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
	activeCharId_ = 0;
	activeGameId_ = 0;
	activeGameIdAtomic_.store(0, std::memory_order_release);
	activeGameSeed_ = 0;
	activePlayerSlot_ = 0;
	activeGameDifficulty_ = 0;
	activeGameTickRate_ = realm::DefaultClosedRealmTickRate;
	activeGameSpeed_ = realm::GameSpeedFast;
	activeGameMaxPlayers_ = static_cast<uint8_t>(realm::MaxPlayersPerGame);
	activeGameIsHellfire_ = false;
	cachedServerVersion_.clear();
	currentServerFloor_ = 0;
	serverFloorSynced_ = false;
	monsterCombatTrack_.fill({});
	floorEnteredTimeMs_ = 0;
	floorItemUids_.clear();
	ownedItemUids_.clear();
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		relayIncomingQueue_.clear();
		relayPeersQueue_.clear();
		tradeEventQueue_.clear();
		pendingTradeIncomingQueue_.clear();
		pendingTradeCancelQueue_.clear();
		latestPeersState_ = {};
		hasLatestPeersState_ = false;
		latestChatRoster_ = {};
		hasChatRosterUpdate_ = false;
		hasLatestChatRoster_ = false;
		completedAsyncQueue_.clear();
		workerDisconnectSignaled_ = false;
		workerDisconnectAllowOneShot_ = false;
		workerDisconnectWipeResume_ = false;
		workerDisconnectReason_.clear();
	}
	pingSamplesMs_.fill(0);
	pingSampleCount_ = 0;
	pingSampleWriteIdx_ = 0;
	lastPingMs_ = 0;
	smoothedPingMs_ = 0;
	hasPingSample_ = false;
	hasPingPollTime_ = false;
	useLegacyPingPayload_ = false;
	sharedChatWatermark_ = 0;
	lastWhisperSender_.clear();
	inGameSessionInbox_.Clear();
	hasInGameInboxPollTime_ = false;
	authInFlight_ = false;
	inGameDisconnectPending_ = false;
	inGameDisconnectPendingAtomic_.store(false, std::memory_order_release);
	allowOneShotExitSave_ = false;
	inGameDisconnectReason_.clear();
	hasStagedExitSave_ = false;
	stagedExitSaveCharId_ = 0;
	stagedExitSavePack_ = {};
	hasStagedStashExitSave_ = false;
	oneShotExitSaveAttempted_ = false;
	resumeFailures_ = 0;
	lastDisconnectError_.clear();
	pendingLobbyNotice_.clear();
	ResetLobbyClearedChatState();
}

bool RealmClient::OpenAndAttestSocket(std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);

	if (connectCancelRequested_.load(std::memory_order_acquire)) {
		outError = "Connection cancelled.";
		return false;
	}

	if (!IsGuardInitialized() && !InitializeGuard()) {
		WipeResumeToken();
		outError = "Official signed DX:Eternity release binary is required for Closed Realm.";
		return false;
	}

	if (sgOptions.Network.szRealmHost[0] != '\0') {
		std::string optHost;
		uint16_t optPort = *sgOptions.Network.realmPort != 0 ? *sgOptions.Network.realmPort : realm::DefaultRealmPort;
		if (ParseRealmHostPort(sgOptions.Network.szRealmHost, optPort, optHost, optPort)) {
			serverHost_ = std::move(optHost);
			serverPort_ = optPort;
		}
	}

	EnsureNetworkThreadStarted();

	auto connRes = std::make_shared<SyncConnectResult>();
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		OutboundCmd cmd {};
		cmd.kind = OutboundCmd::Kind::ConnectAndAttest;
		cmd.host = serverHost_;
		cmd.port = serverPort_;
		cmd.connectResult = connRes;
		outboundQueue_.PushNormal(std::move(cmd));
		WakeWorker();
	}

	{
		std::unique_lock<std::mutex> netLock(netMutex_);
		const bool finished = netCv_.wait_for(netLock, std::chrono::seconds(12), [&]() {
			return connRes->done || workerStopRequested_;
		});
		if (!finished) {
			outError = "Could not reach Eternal Realm server.";
			return false;
		}
	}

	if (connRes->wipeResumeToken) {
		WipeResumeToken();
	}
	if (!connRes->ok) {
		outError = connRes->error.empty() ? "Could not reach Eternal Realm server." : connRes->error;
		return false;
	}
	return true;
}

bool RealmClient::EnsureAuthenticatedSession(std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();
	if (IsConnected() && IsAuthenticated() && !inGameDisconnectPending_)
		return true;

	// Server P2.1: GAME_SESSION_REBIND was permanently removed. OP_AUTH_RESUME_REQ is Lobby-only
	// (activeGameId == 0 && !inGameDisconnectPending_) and must never silently resume in-game.
	if (activeGameId_ != 0 || inGameDisconnectPending_) {
		CloseAndResetConnection();
		outError = inGameDisconnectReason_.empty()
		    ? "Connection to the Realm server was lost during gameplay."
		    : inGameDisconnectReason_;
		MarkInGameDisconnected(outError, hasResumeToken_);
		return false;
	}

	if (!hasResumeToken_ || accountId_ == 0) {
		outError = "Not logged in to Closed Realm.";
		return false;
	}

	if (authInFlight_) {
		outError = "An authentication request is already in progress.";
		return false;
	}
	ScopedBoolFlag authGuard(authInFlight_);

	if (!OpenAndAttestSocket(outError)) {
		if (!hasResumeToken_ || ++resumeFailures_ >= 3)
			WipeResumeToken();
		lastDisconnectError_ = outError;
		return false;
	}

	realm::AuthResumeRequestPayload req {};
	req.accountId = accountId_;
	std::memcpy(req.sessionToken, sessionToken_, sizeof(req.sessionToken));

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	const bool sentOk = SendAndReceive(realm::RealmOpcode::OP_AUTH_RESUME_REQ, &req, sizeof(req), hdr, payload, outError);
	sodium_memzero(&req, sizeof(req));
	if (!sentOk) {
		CloseAndResetConnection();
		if (!hasResumeToken_ || ++resumeFailures_ >= 3)
			WipeResumeToken();
		lastDisconnectError_ = outError;
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_AUTH_RESULT
	    || payload.size() < sizeof(realm::AuthResultPayload)) {
		outError = "Session resume failed.";
		CloseAndResetConnection();
		WipeResumeToken();
		lastDisconnectError_ = outError;
		return false;
	}

	realm::AuthResultPayload res {};
	ScopedSodiumZero resGuard(&res, sizeof(res));
	std::memcpy(&res, payload.data(), sizeof(res));
	res.message[sizeof(res.message) - 1] = '\0';
	const auto st = static_cast<realm::RealmStatus>(res.statusCode);
	if (st != realm::RealmStatus::OK) {
		outError = realm::FormatClientStatusError(st, PROJECT_VERSION, res.message);
		CloseAndResetConnection();
		if (st == realm::RealmStatus::ERR_UNAUTHORIZED
		    || st == realm::RealmStatus::ERR_AUTH_INVALID_CREDENTIALS
		    || st == realm::RealmStatus::ERR_ACCOUNT_INVALID
		    || st == realm::RealmStatus::ERR_AUTH_ACCOUNT_BANNED
		    || st == realm::RealmStatus::ERR_AUTH_RATE_LIMITED
		    || st == realm::RealmStatus::ERR_ATTESTATION_FAILED
		    || st == realm::RealmStatus::ERR_PROTOCOL_VERSION_MISMATCH
		    || st == realm::RealmStatus::ERR_CLIENT_BUILD_MISMATCH
		    || ++resumeFailures_ >= 3) {
			WipeResumeToken();
		}
		lastDisconnectError_ = outError;
		return false;
	}

	if (IsAllZeroBytes(res.sessionToken, sizeof(res.sessionToken))) {
		outError = "Realm server returned an invalid rotated session token.";
		CloseAndResetConnection();
		WipeResumeToken();
		lastDisconnectError_ = outError;
		return false;
	}

	// SEC-06: Single-use rotating resume token — wipe old token and store newly rotated token.
	sodium_memzero(sessionToken_, sizeof(sessionToken_));
	std::memcpy(sessionToken_, res.sessionToken, sizeof(sessionToken_));
	hasResumeToken_ = true;
	hasResumeTokenAtomic_.store(true, std::memory_order_release);
	resumeFailures_ = 0;
	lastDisconnectError_.clear();
	authenticated_.store(true, std::memory_order_release);
	return true;
}

bool RealmClient::WorkerHandleAsyncNotification(
    realm::RealmOpcode rxOpcode,
    const std::vector<uint8_t> &payload,
    std::string &outError,
    bool &outWipeResume)
{
	outWipeResume = false;

	if (rxOpcode == realm::RealmOpcode::OP_WARDEN_CHALLENGE_REQ) {
		if (payload.size() != sizeof(realm::WardenChallengePayload)) {
			RealmTraceLog("[WARDEN] Drop malformed challenge len=%zu expected=%zu",
			    payload.size(), sizeof(realm::WardenChallengePayload));
			outError = "Malformed Warden challenge received from Realm server.";
			outWipeResume = true;
			return false;
		}
		if (!IsGuardInitialized()) {
			outError = "Official signed DX:Eternity release binary is required for Closed Realm.";
			outWipeResume = true;
			return false;
		}

		realm::WardenChallengePayload challenge {};
		std::memcpy(&challenge, payload.data(), sizeof(challenge));

		realm::WardenResponsePayload resp {};
		if (!DxGuard_AnswerWardenChallenge(&challenge, &resp)) {
			RealmTraceLog("[WARDEN] DxGuard_AnswerWardenChallenge failed id=%llu table=%u slice=%u — closing session",
			    static_cast<unsigned long long>(challenge.challengeId),
			    static_cast<unsigned>(challenge.tableId),
			    static_cast<unsigned>(challenge.sliceIndex));
			outError = "Warden runtime verification failed.";
			outWipeResume = true;
			return false;
		}

		// Preserve low-16-bit hard tamper flags strictly; map non-kick telemetry into high-16-bit WARDEN_TELEMETRY_MASK (0xFFFF0000U).
		resp.anomalyFlags &= 0x0000FFFFU;
		const uint32_t teleFlags = DxGuard_GetTelemetryFlags();
		if ((teleFlags & (DX_GUARD_TELEMETRY_NTDLL_AV_HOOK | DX_GUARD_TELEMETRY_NTDLL_QPC_HOOK)) != 0U) {
			resp.anomalyFlags |= realm::WARDEN_TELEMETRY_NTDLL_HOOK;
		}
		if ((teleFlags & DX_GUARD_TELEMETRY_CLOCK_SLEEP_PAUSED) != 0U) {
			resp.anomalyFlags |= realm::WARDEN_TELEMETRY_CLOCK_JITTER;
		}
		if ((teleFlags & DX_GUARD_TELEMETRY_UNBACKED_EXEC_PAGE) != 0U) {
			resp.anomalyFlags |= realm::WARDEN_TELEMETRY_UNBACKED_EXEC_PAGE;
		}
		if ((teleFlags & DX_GUARD_TELEMETRY_TEXT_COW_PAGE) != 0U) {
			resp.anomalyFlags |= realm::WARDEN_TELEMETRY_TEXT_COW_PAGE;
		}

		if (!WorkerEncodeAndQueueFrame(realm::RealmOpcode::OP_WARDEN_CHALLENGE_RESP, &resp, sizeof(resp), outError)) {
			return false;
		}
		// Immediately flush non-blocking TX so the 52B AEAD Warden response hits the wire without waiting.
		if (!WorkerFlushTxNonBlocking(outError)) {
			return false;
		}

		RealmTraceLog("[WARDEN] Answered challengeId=%llu table=%u slice=%u flags=0x%08X tele=0x%X",
		    static_cast<unsigned long long>(challenge.challengeId),
		    static_cast<unsigned>(challenge.tableId),
		    static_cast<unsigned>(challenge.sliceIndex),
		    static_cast<unsigned>(resp.anomalyFlags),
		    static_cast<unsigned>(teleFlags));
		return true;
	}

	if (rxOpcode == realm::RealmOpcode::OP_WARDEN_VERDICT_RESP) {
		if (payload.size() != sizeof(realm::WardenVerdictPayload)) {
			RealmTraceLog("[WARDEN] Drop malformed verdict len=%zu expected=%zu",
			    payload.size(), sizeof(realm::WardenVerdictPayload));
			return true;
		}

		realm::WardenVerdictPayload verdict {};
		std::memcpy(&verdict, payload.data(), sizeof(verdict));
		const auto status = static_cast<realm::RealmStatus>(verdict.statusCode);
		if (status == realm::RealmStatus::OK) {
			RealmTraceLog("[WARDEN] Verdict OK challengeId=%llu driftPermille=%u",
			    static_cast<unsigned long long>(verdict.challengeId),
			    static_cast<unsigned>(verdict.driftPermille));
			return true;
		}

		const char *statusText = realm::StatusToString(status);
		RealmTraceLog("[WARDEN] FATAL verdict status=%u (%s) challengeId=%llu driftPermille=%u — disconnecting",
		    static_cast<unsigned>(verdict.statusCode),
		    statusText,
		    static_cast<unsigned long long>(verdict.challengeId),
		    static_cast<unsigned>(verdict.driftPermille));
		outError = statusText;
		outWipeResume = true;
		return false;
	}

	if (rxOpcode == realm::RealmOpcode::OP_GAME_RELAY_PACKET_NOTIFY) {
		if (payload.size() < sizeof(realm::GameRelayPacketNotifyHeader)) {
			RealmTraceLog("[RELAY] async_drop opcode=0x0329 reason=short_hdr len=%zu", payload.size());
			return true;
		}
		realm::GameRelayPacketNotifyHeader hdr {};
		std::memcpy(&hdr, payload.data(), sizeof(hdr));
		if (hdr.payloadLength == 0 || hdr.payloadLength > realm::MaxRelayPayloadBytes) {
			RealmTraceLog("[RELAY] async_drop opcode=0x0329 reason=bad_payload_len payloadLen=%u", static_cast<unsigned>(hdr.payloadLength));
			return true;
		}
		if (sizeof(realm::GameRelayPacketNotifyHeader) + hdr.payloadLength != payload.size()) {
			RealmTraceLog("[RELAY] async_drop opcode=0x0329 reason=size_mismatch len=%zu expected=%zu",
			    payload.size(), sizeof(realm::GameRelayPacketNotifyHeader) + hdr.payloadLength);
			return true;
		}
		if (hdr.senderSlot >= realm::MaxPlayersPerGame) {
			RealmTraceLog("[RELAY] async_drop opcode=0x0329 reason=bad_sender_slot slot=%u", static_cast<unsigned>(hdr.senderSlot));
			return true;
		}

		RelayIncomingPacket pkt {};
		pkt.gameId = hdr.gameId;
		pkt.senderSlot = hdr.senderSlot;
		pkt.packetFlags = hdr.packetFlags;
		pkt.payload.assign(
		    payload.begin() + sizeof(realm::GameRelayPacketNotifyHeader),
		    payload.begin() + sizeof(realm::GameRelayPacketNotifyHeader) + hdr.payloadLength);

		std::lock_guard<std::mutex> netLock(netMutex_);
		constexpr size_t MaxQueuedRelayPackets = 512U;
		if (relayIncomingQueue_.size() >= MaxQueuedRelayPackets) {
			relayIncomingQueue_.pop_front();
		}
		relayIncomingQueue_.push_back(std::move(pkt));
		return true;
	}

	if (rxOpcode == realm::RealmOpcode::OP_GAME_RELAY_PEERS_NOTIFY) {
		if (payload.size() != sizeof(realm::GameRelayPeersNotifyPayload)) {
			RealmTraceLog("[RELAY] async_drop opcode=0x032A reason=size_mismatch len=%zu expected=%zu",
			    payload.size(), sizeof(realm::GameRelayPeersNotifyPayload));
			return true;
		}
		realm::GameRelayPeersNotifyPayload peers {};
		std::memcpy(&peers, payload.data(), sizeof(peers));
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			latestPeersState_ = peers;
			hasLatestPeersState_ = true;
			constexpr size_t MaxQueuedPeersUpdates = 64U;
			if (relayPeersQueue_.size() >= MaxQueuedPeersUpdates) {
				relayPeersQueue_.pop_front();
			}
			relayPeersQueue_.push_back(peers);
		}
		RealmTraceLog("[ASYNC_PEERS] gameId=%llu selfSlot=%u activeMask=0x%02x host=%u maxSlots=%u",
		    static_cast<unsigned long long>(peers.gameId),
		    static_cast<unsigned>(peers.selfSlot),
		    static_cast<unsigned>(peers.activeSlotMask),
		    static_cast<unsigned>(peers.hostSlot),
		    static_cast<unsigned>(peers.maxSlots));
		return true;
	}

	if (rxOpcode == realm::RealmOpcode::OP_TRADE_REQUEST_RESP) {
		if (payload.size() != sizeof(realm::TradeRequestResponsePayload)) {
			RealmTraceLog("[TRADE_ASYNC] Drop 0x0321 bad size=%zu expected=%zu",
			    payload.size(), sizeof(realm::TradeRequestResponsePayload));
			return true;
		}
		TradeAsyncEvent ev {};
		ev.opcode = rxOpcode;
		std::memcpy(&ev.requestResp, payload.data(), sizeof(ev.requestResp));
		ev.requestResp.partnerName[sizeof(ev.requestResp.partnerName) - 1] = '\0';
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			constexpr size_t MaxQueuedTradeEvents = 64U;
			if (tradeEventQueue_.size() >= MaxQueuedTradeEvents)
				tradeEventQueue_.pop_front();
			tradeEventQueue_.push_back(ev);
		}
		RealmTraceLog("[TRADE_ASYNC] OP_TRADE_REQUEST_RESP status=%u tradeId=%llu partner='%s' (%llu)",
		    static_cast<unsigned>(ev.requestResp.statusCode),
		    static_cast<unsigned long long>(ev.requestResp.tradeId),
		    ev.requestResp.partnerName,
		    static_cast<unsigned long long>(ev.requestResp.partnerCharId));
		return true;
	}

	if (rxOpcode == realm::RealmOpcode::OP_TRADE_UPDATE_NOTIFY) {
		if (payload.size() != sizeof(realm::TradeUpdateNotifyPayload)) {
			RealmTraceLog("[TRADE_ASYNC] Drop 0x0323 bad size=%zu expected=%zu",
			    payload.size(), sizeof(realm::TradeUpdateNotifyPayload));
			return true;
		}
		TradeAsyncEvent ev {};
		ev.opcode = rxOpcode;
		std::memcpy(&ev.updateNotify, payload.data(), sizeof(ev.updateNotify));
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			constexpr size_t MaxQueuedTradeEvents = 64U;
			if (tradeEventQueue_.size() >= MaxQueuedTradeEvents)
				tradeEventQueue_.pop_front();
			tradeEventQueue_.push_back(ev);
		}
		RealmTraceLog("[TRADE_ASYNC] OP_TRADE_UPDATE_NOTIFY tradeId=%llu hash=0x%016llX selfGold=%u partnerGold=%u items=%u/%u confirm=%u/%u",
		    static_cast<unsigned long long>(ev.updateNotify.tradeId),
		    static_cast<unsigned long long>(ev.updateNotify.offerHash),
		    ev.updateNotify.selfGold,
		    ev.updateNotify.partnerGold,
		    static_cast<unsigned>(ev.updateNotify.selfItemCount),
		    static_cast<unsigned>(ev.updateNotify.partnerItemCount),
		    static_cast<unsigned>(ev.updateNotify.selfConfirmed),
		    static_cast<unsigned>(ev.updateNotify.partnerConfirmed));
		return true;
	}

	if (rxOpcode == realm::RealmOpcode::OP_TRADE_FINALIZE_RESP) {
		if (payload.size() != sizeof(realm::TradeFinalizeResponsePayload)) {
			RealmTraceLog("[TRADE_ASYNC] Drop 0x0325 bad size=%zu expected=%zu",
			    payload.size(), sizeof(realm::TradeFinalizeResponsePayload));
			return true;
		}
		TradeAsyncEvent ev {};
		ev.opcode = rxOpcode;
		std::memcpy(&ev.finalizeResp, payload.data(), sizeof(ev.finalizeResp));
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			constexpr size_t MaxQueuedTradeEvents = 64U;
			if (tradeEventQueue_.size() >= MaxQueuedTradeEvents)
				tradeEventQueue_.pop_front();
			tradeEventQueue_.push_back(ev);
		}
		RealmTraceLog("[TRADE_ASYNC] OP_TRADE_FINALIZE_RESP status=%u wait=%u tradeId=%llu recvGold=%u sentGold=%u recvItems=%u",
		    static_cast<unsigned>(ev.finalizeResp.statusCode),
		    static_cast<unsigned>(ev.finalizeResp.waitingForPartner),
		    static_cast<unsigned long long>(ev.finalizeResp.tradeId),
		    ev.finalizeResp.goldReceived,
		    ev.finalizeResp.goldSent,
		    static_cast<unsigned>(ev.finalizeResp.receivedItemCount));
		return true;
	}

	if (rxOpcode == realm::RealmOpcode::OP_TRADE_CANCEL_RESP) {
		if (payload.size() != sizeof(realm::TradeCancelResponsePayload)) {
			RealmTraceLog("[TRADE_ASYNC] Drop 0x0327 bad size=%zu expected=%zu",
			    payload.size(), sizeof(realm::TradeCancelResponsePayload));
			return true;
		}
		TradeAsyncEvent ev {};
		ev.opcode = rxOpcode;
		std::memcpy(&ev.cancelResp, payload.data(), sizeof(ev.cancelResp));
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			constexpr size_t MaxQueuedTradeEvents = 64U;
			if (tradeEventQueue_.size() >= MaxQueuedTradeEvents)
				tradeEventQueue_.pop_front();
			tradeEventQueue_.push_back(ev);
		}
		RealmTraceLog("[TRADE_ASYNC] OP_TRADE_CANCEL_RESP status=%u tradeId=%llu",
		    static_cast<unsigned>(ev.cancelResp.statusCode),
		    static_cast<unsigned long long>(ev.cancelResp.tradeId));
		return true;
	}

	if (rxOpcode == realm::RealmOpcode::OP_TRADE_INCOMING_NOTIFY) {
		if (payload.size() != sizeof(realm::TradeIncomingNotifyPayload)) {
			RealmTraceLog("[TRADE_ASYNC] Drop 0x032B bad size=%zu expected=%zu",
			    payload.size(), sizeof(realm::TradeIncomingNotifyPayload));
			return true;
		}
		realm::TradeIncomingNotifyPayload notify {};
		std::memcpy(&notify, payload.data(), sizeof(notify));
		notify.initiatorName[sizeof(notify.initiatorName) - 1] = '\0';
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			constexpr size_t MaxQueuedTradeNotifies = 16U;
			if (pendingTradeIncomingQueue_.size() >= MaxQueuedTradeNotifies)
				pendingTradeIncomingQueue_.pop_front();
			pendingTradeIncomingQueue_.push_back(notify);
		}
		RealmTraceLog("[TRADE_ASYNC] OP_TRADE_INCOMING_NOTIFY gameId=%llu tradeId=%llu initiator='%s' (%llu)",
		    static_cast<unsigned long long>(notify.gameId),
		    static_cast<unsigned long long>(notify.tradeId),
		    notify.initiatorName,
		    static_cast<unsigned long long>(notify.initiatorCharId));
		return true;
	}

	if (rxOpcode == realm::RealmOpcode::OP_TRADE_CANCEL_NOTIFY) {
		if (payload.size() != sizeof(realm::TradeCancelNotifyPayload)) {
			RealmTraceLog("[TRADE_ASYNC] Drop 0x032C bad size=%zu expected=%zu",
			    payload.size(), sizeof(realm::TradeCancelNotifyPayload));
			return true;
		}
		realm::TradeCancelNotifyPayload notify {};
		std::memcpy(&notify, payload.data(), sizeof(notify));
		notify.actorName[sizeof(notify.actorName) - 1] = '\0';
		{
			std::lock_guard<std::mutex> netLock(netMutex_);
			constexpr size_t MaxQueuedTradeNotifies = 16U;
			if (pendingTradeCancelQueue_.size() >= MaxQueuedTradeNotifies)
				pendingTradeCancelQueue_.pop_front();
			pendingTradeCancelQueue_.push_back(notify);
		}
		RealmTraceLog("[TRADE_ASYNC] OP_TRADE_CANCEL_NOTIFY gameId=%llu tradeId=%llu reason=%u actor='%s'",
		    static_cast<unsigned long long>(notify.gameId),
		    static_cast<unsigned long long>(notify.tradeId),
		    static_cast<unsigned>(notify.reason),
		    notify.actorName);
		return true;
	}

	if (rxOpcode == realm::RealmOpcode::OP_CHAT_CHANNEL_ROSTER_NOTIFY) {
		if (payload.size() != sizeof(realm::ChatChannelRosterNotifyPayload)) {
			RealmTraceLog("[CHAT_ASYNC] Drop 0x0407 bad size=%zu expected=%zu",
			    payload.size(), sizeof(realm::ChatChannelRosterNotifyPayload));
			return true;
		}
		realm::ChatChannelRosterNotifyPayload roster {};
		std::memcpy(&roster, payload.data(), sizeof(roster));
		roster.channelName[sizeof(roster.channelName) - 1] = '\0';
		const size_t cnt = std::min<size_t>(roster.entryCount, realm::MaxChannelRosterEntries);
		roster.entryCount = static_cast<uint8_t>(cnt);
		for (size_t i = 0; i < cnt; ++i) {
			roster.entries[i].heroName[sizeof(roster.entries[i].heroName) - 1] = '\0';
		}
		std::lock_guard<std::mutex> netLock(netMutex_);
		latestChatRoster_ = roster;
		hasChatRosterUpdate_ = true;
		hasLatestChatRoster_ = true;
		return true;
	}

	RealmTraceLog("[ASYNC_NOTIFY] Absorbed async opcode=0x%04X (len=%zu)",
	    static_cast<unsigned>(rxOpcode), payload.size());
	return true;
}

bool RealmClient::SendRelayPacket(uint8_t targetMask, uint8_t packetFlags, const uint8_t *data, uint16_t len)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();
	if (activeGameId_ == 0 || inGameDisconnectPending_)
		return false;
	if (!IsConnected() || !IsAuthenticated()) {
		CloseAndResetConnection();
		MarkInGameDisconnected("Lost connection to the Realm relay server.", hasResumeToken_);
		return false;
	}
	if (data == nullptr || len == 0 || len > realm::MaxRelayPayloadBytes)
		return false;

	realm::GameRelaySendRequestHeader relayHdr {};
	relayHdr.gameId = activeGameId_;
	relayHdr.targetMask = targetMask;
	relayHdr.packetFlags = packetFlags;
	relayHdr.payloadLength = len;

	const uint32_t totalPayloadLen = static_cast<uint32_t>(sizeof(relayHdr)) + static_cast<uint32_t>(len);
	OutboundCmd cmd {};
	cmd.kind = OutboundCmd::Kind::SendFireAndForget;
	cmd.opcode = realm::RealmOpcode::OP_GAME_RELAY_SEND_REQ;
	cmd.payload.resize(totalPayloadLen);
	std::memcpy(cmd.payload.data(), &relayHdr, sizeof(relayHdr));
	std::memcpy(cmd.payload.data() + sizeof(relayHdr), data, len);

	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		if (!workerRunning_ || workerStopRequested_)
			return false;
		outboundQueue_.Push(IsHighPriorityOutboundOpcode(cmd.opcode), std::move(cmd));
		WakeWorker();
	}
	return true;
}

bool RealmClient::PollAsyncPackets()
{
	// PERF-01: Strictly non-blocking. The dedicated network worker thread continuously drains
	// TCP frames into mutex-protected queues without stalling the 25 Hz main game loop.
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();
	if (inGameDisconnectPending_)
		return false;
	if (!IsConnected() || !IsAuthenticated()) {
		if (activeGameId_ != 0)
			MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
		return false;
	}

	std::lock_guard<std::mutex> netLock(netMutex_);
	return !relayIncomingQueue_.empty()
	    || !relayPeersQueue_.empty()
	    || !tradeEventQueue_.empty()
	    || !pendingTradeIncomingQueue_.empty()
	    || !pendingTradeCancelQueue_.empty()
	    || hasChatRosterUpdate_;
}

bool RealmClient::PopRelayPacket(RelayIncomingPacket &outPacket)
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (relayIncomingQueue_.empty())
		return false;
	outPacket = std::move(relayIncomingQueue_.front());
	relayIncomingQueue_.pop_front();
	return true;
}

bool RealmClient::ConsumePeersUpdate(realm::GameRelayPeersNotifyPayload &outPeers)
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (relayPeersQueue_.empty())
		return false;
	outPeers = relayPeersQueue_.front();
	relayPeersQueue_.pop_front();
	return true;
}

bool RealmClient::GetLatestPeersState(realm::GameRelayPeersNotifyPayload &outPeers) const
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (!hasLatestPeersState_)
		return false;
	outPeers = latestPeersState_;
	return true;
}

void RealmClient::ClearActiveGameRelayState()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		relayIncomingQueue_.clear();
		relayPeersQueue_.clear();
		tradeEventQueue_.clear();
		pendingTradeIncomingQueue_.clear();
		pendingTradeCancelQueue_.clear();
		latestPeersState_ = {};
		hasLatestPeersState_ = false;
		// Drop any stale completed game-scoped replies (monster/chest drops, private inbox polls) from the exited game.
		std::deque<CompletedAsyncReply> kept;
		while (!completedAsyncQueue_.empty()) {
			CompletedAsyncReply r = std::move(completedAsyncQueue_.front());
			completedAsyncQueue_.pop_front();
			const bool discard = ShouldDiscardAsyncReplyOnGameExit(
			    r.meta.kind == AsyncReplyKind::MonsterDrop,
			    r.meta.kind == AsyncReplyKind::ChestDrop,
			    r.meta.kind == AsyncReplyKind::PrivateInboxPoll)
			    || r.meta.kind == AsyncReplyKind::ItemPickup
			    || r.meta.kind == AsyncReplyKind::ItemDrop;
			if (!discard) {
				kept.push_back(std::move(r));
			}
		}
		completedAsyncQueue_ = std::move(kept);
	}
	asyncItemTx_.Reset();
	asyncHeroSaveCoalescer_.Reset();
	asyncItemRpcLockedAtomic_.store(false, std::memory_order_release);
	asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
	activeGameId_ = 0;
	activeGameIdAtomic_.store(0, std::memory_order_release);
	activeGameSeed_ = 0;
	activePlayerSlot_ = 0;
	currentServerFloor_ = 0;
	serverFloorSynced_ = false;
	monsterCombatTrack_.fill({});
	floorEnteredTimeMs_ = 0;
	lastSaveRejectWarnMs_ = 0;
}

uint64_t RealmClient::GetPeerCharIdBySlot(uint8_t slot) const
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (!hasLatestPeersState_ || slot >= realm::MaxPlayersPerGame)
		return 0;
	if ((latestPeersState_.activeSlotMask & static_cast<uint8_t>(1U << slot)) == 0)
		return 0;
	return latestPeersState_.slotCharIds[slot];
}

int RealmClient::GetPeerSlotByCharId(uint64_t charId) const
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (!hasLatestPeersState_ || charId == 0)
		return -1;
	for (size_t slot = 0; slot < realm::MaxPlayersPerGame; ++slot) {
		if ((latestPeersState_.activeSlotMask & static_cast<uint8_t>(1U << slot)) == 0)
			continue;
		if (latestPeersState_.slotCharIds[slot] == charId)
			return static_cast<int>(slot);
	}
	return -1;
}

uint64_t RealmClient::GetPeerCharIdByName(const std::string &name, std::string *outExactName) const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	realm::GameRelayPeersNotifyPayload peers {};
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		if (!hasLatestPeersState_ || name.empty())
			return 0;
		peers = latestPeersState_;
	}

	auto toLowerAscii = [](const std::string &s) {
		std::string out = s;
		for (char &ch : out) {
			if (ch >= 'A' && ch <= 'Z')
				ch = static_cast<char>(ch - 'A' + 'a');
		}
		return out;
	};

	const std::string queryLower = toLowerAscii(name);
	uint64_t substringMatchId = 0;
	std::string substringMatchName;

	for (size_t slot = 0; slot < realm::MaxPlayersPerGame; ++slot) {
		if ((peers.activeSlotMask & static_cast<uint8_t>(1U << slot)) == 0)
			continue;
		const uint64_t charId = peers.slotCharIds[slot];
		if (charId == 0 || charId == activeCharId_)
			continue;
		char slotNameBuf[33] {};
		std::memcpy(slotNameBuf, peers.slotNames[slot], 32);
		slotNameBuf[32] = '\0';
		const std::string slotName(slotNameBuf);
		if (slotName.empty())
			continue;
		const std::string slotLower = toLowerAscii(slotName);
		if (slotLower == queryLower) {
			if (outExactName != nullptr)
				*outExactName = slotName;
			return charId;
		}
		if (substringMatchId == 0 && slotLower.find(queryLower) != std::string::npos) {
			substringMatchId = charId;
			substringMatchName = slotName;
		}
	}

	if (substringMatchId != 0 && outExactName != nullptr)
		*outExactName = substringMatchName;
	return substringMatchId;
}

std::string RealmClient::GetPeerNameByCharId(uint64_t charId) const
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (!hasLatestPeersState_ || charId == 0)
		return {};
	for (size_t slot = 0; slot < realm::MaxPlayersPerGame; ++slot) {
		if ((latestPeersState_.activeSlotMask & static_cast<uint8_t>(1U << slot)) == 0)
			continue;
		if (latestPeersState_.slotCharIds[slot] == charId) {
			char slotNameBuf[33] {};
			std::memcpy(slotNameBuf, latestPeersState_.slotNames[slot], 32);
			slotNameBuf[32] = '\0';
			return std::string(slotNameBuf);
		}
	}
	return {};
}

uint64_t RealmClient::LookupOwnedItemUid(const Item &item) const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (item.isEmpty())
		return 0;
	ItemPack pk {};
	PackItem(pk, item, true);
	realm::PkItemStruct wireItem {};
	CopyItemPackToRealm(pk, wireItem);
	return LookupOwnedItemUidRaw(wireItem.iSeed, wireItem.idx, wireItem.iCreateInfo);
}

bool RealmClient::PopTradeEvent(TradeAsyncEvent &outEvent)
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (tradeEventQueue_.empty())
		return false;
	outEvent = tradeEventQueue_.front();
	tradeEventQueue_.pop_front();
	return true;
}

bool RealmClient::RequestTrade(
    uint64_t targetCharId,
    realm::TradeRequestResponsePayload &outResp,
    std::string &outError)
{
	std::memset(&outResp, 0, sizeof(outResp));
	outError.clear();
	if (!gbIsClosedRealm) {
		outError = "Closed Realm is not active.";
		return false;
	}

	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (asyncItemTx_.IsInFlight()) {
		outError = "Item transaction in progress.";
		return false;
	}
	WaitForPendingAsyncHeroSave();
	if (!EnsureAuthenticatedSession(outError))
		return false;
	if (activeGameId_ == 0 || targetCharId == 0 || targetCharId == activeCharId_) {
		outError = "Invalid trade target.";
		return false;
	}
	if (currlevel != 0 || !EnsureServerFloorSynced(0, &outError)) {
		outResp.statusCode = static_cast<uint16_t>(realm::RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION);
		if (outError.empty())
			outError = "You must be in Tristram to trade.";
		return false;
	}

	realm::TradeRequestPayload req {};
	req.gameId = activeGameId_;
	req.targetCharId = targetCharId;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_TRADE_REQUEST_REQ, &req, sizeof(req), hdr, payload, outError)) {
		RealmTraceLog("[TRADE] RequestTrade failed target=%llu err='%s'",
		    static_cast<unsigned long long>(targetCharId), outError.c_str());
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_TRADE_REQUEST_RESP
	    || payload.size() != sizeof(realm::TradeRequestResponsePayload)) {
		outError = "Unexpected trade request response.";
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	outResp.partnerName[sizeof(outResp.partnerName) - 1] = '\0';
	if (static_cast<realm::RealmStatus>(outResp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(outResp.statusCode));
		RealmTraceLog("[TRADE] RequestTrade rejected status=%u (%s)",
		    static_cast<unsigned>(outResp.statusCode), outError.c_str());
		return false;
	}
	RealmTraceLog("[TRADE] RequestTrade OK tradeId=%llu partner='%s' (%llu)",
	    static_cast<unsigned long long>(outResp.tradeId),
	    outResp.partnerName,
	    static_cast<unsigned long long>(outResp.partnerCharId));
	return true;
}

bool RealmClient::SetTradeOffer(
    uint64_t tradeId,
    uint32_t offeredGold,
    const std::vector<Item> &items,
    const std::vector<uint64_t> &itemUids,
    bool pollOnly,
    realm::TradeUpdateNotifyPayload &outNotify,
    std::string &outError)
{
	std::memset(&outNotify, 0, sizeof(outNotify));
	outError.clear();
	if (!gbIsClosedRealm) {
		outError = "Closed Realm is not active.";
		return false;
	}

	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (asyncItemTx_.IsInFlight()) {
		outError = "Item transaction in progress.";
		return false;
	}
	WaitForPendingAsyncHeroSave();
	if (!EnsureAuthenticatedSession(outError))
		return false;
	if (activeGameId_ == 0 || tradeId == 0) {
		outError = "No active trade session.";
		return false;
	}
	if (items.size() > realm::MaxTradeOfferItems) {
		outError = "Maximum 8 items per trade offer.";
		return false;
	}
	if (currlevel != 0 || !EnsureServerFloorSynced(0, &outError)) {
		outNotify.statusCode = static_cast<uint16_t>(realm::RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION);
		if (outError.empty())
			outError = "You must be in Tristram to trade.";
		return false;
	}

	realm::TradeSetOfferRequestPayload req {};
	req.gameId = activeGameId_;
	req.tradeId = tradeId;
	req.offeredGold = offeredGold;
	req.itemCount = static_cast<uint8_t>(items.size());
	req.pollOnly = pollOnly ? 1U : 0U;
	req.reserved = 0;

	for (size_t i = 0; i < items.size(); ++i) {
		ItemPack pk {};
		PackItem(pk, items[i], true);
		CopyItemPackToRealm(pk, req.offeredItems[i]);
		if (i < itemUids.size() && itemUids[i] != 0) {
			req.offeredItemUids[i] = itemUids[i];
		} else {
			req.offeredItemUids[i] = LookupOwnedItemUidRaw(req.offeredItems[i].iSeed, req.offeredItems[i].idx, req.offeredItems[i].iCreateInfo);
		}
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_TRADE_SET_OFFER_REQ, &req, sizeof(req), hdr, payload, outError)) {
		RealmTraceLog("[TRADE] SetTradeOffer failed tradeId=%llu err='%s'",
		    static_cast<unsigned long long>(tradeId), outError.c_str());
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_TRADE_UPDATE_NOTIFY
	    || payload.size() != sizeof(realm::TradeUpdateNotifyPayload)) {
		outError = "Unexpected trade update response.";
		return false;
	}

	std::memcpy(&outNotify, payload.data(), sizeof(outNotify));
	if (static_cast<realm::RealmStatus>(outNotify.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(outNotify.statusCode));
		RealmTraceLog("[TRADE] SetTradeOffer rejected status=%u (%s)",
		    static_cast<unsigned>(outNotify.statusCode), outError.c_str());
		return false;
	}
	return true;
}

bool RealmClient::ConfirmTrade(
    uint64_t tradeId,
    uint64_t expectedOfferHash,
    realm::TradeFinalizeResponsePayload &outResp,
    std::string &outError)
{
	std::memset(&outResp, 0, sizeof(outResp));
	outError.clear();
	if (!gbIsClosedRealm) {
		outError = "Closed Realm is not active.";
		return false;
	}

	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (asyncItemTx_.IsInFlight()) {
		outError = "Item transaction in progress.";
		return false;
	}
	WaitForPendingAsyncHeroSave();
	if (!EnsureAuthenticatedSession(outError))
		return false;
	if (activeGameId_ == 0 || tradeId == 0) {
		outError = "No active trade session.";
		return false;
	}
	if (currlevel != 0 || !EnsureServerFloorSynced(0, &outError)) {
		outResp.statusCode = static_cast<uint16_t>(realm::RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION);
		if (outError.empty())
			outError = "You must be in Tristram to trade.";
		return false;
	}

	// Drain any already-queued async notifications (e.g. partner's earlier 0x0323/0x0325)
	// before sending OP_TRADE_CONFIRM_REQ so SendAndReceive reads OUR confirm response.
	PollAsyncPackets();

	realm::TradeConfirmRequestPayload req {};
	req.gameId = activeGameId_;
	req.tradeId = tradeId;
	req.expectedOfferHash = expectedOfferHash;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_TRADE_CONFIRM_REQ, &req, sizeof(req), hdr, payload, outError)) {
		RealmTraceLog("[TRADE] ConfirmTrade failed tradeId=%llu err='%s'",
		    static_cast<unsigned long long>(tradeId), outError.c_str());
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_TRADE_FINALIZE_RESP
	    || payload.size() != sizeof(realm::TradeFinalizeResponsePayload)) {
		outError = "Unexpected trade confirm response.";
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	if (static_cast<realm::RealmStatus>(outResp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(outResp.statusCode));
		RealmTraceLog("[TRADE] ConfirmTrade rejected status=%u (%s)",
		    static_cast<unsigned>(outResp.statusCode), outError.c_str());
		return false;
	}
	RealmTraceLog("[TRADE] ConfirmTrade OK tradeId=%llu wait=%u recvGold=%u sentGold=%u recvItems=%u",
	    static_cast<unsigned long long>(outResp.tradeId),
	    static_cast<unsigned>(outResp.waitingForPartner),
	    outResp.goldReceived,
	    outResp.goldSent,
	    static_cast<unsigned>(outResp.receivedItemCount));
	return true;
}

bool RealmClient::CancelTrade(
    uint64_t tradeId,
    realm::TradeCancelResponsePayload &outResp,
    std::string &outError)
{
	std::memset(&outResp, 0, sizeof(outResp));
	outError.clear();
	if (!gbIsClosedRealm) {
		outError = "Closed Realm is not active.";
		return false;
	}

	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (!IsConnected() || !IsAuthenticated() || activeGameId_ == 0)
		return false;

	realm::TradeCancelRequestPayload req {};
	req.gameId = activeGameId_;
	req.tradeId = tradeId;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_TRADE_CANCEL_REQ, &req, sizeof(req), hdr, payload, outError)) {
		RealmTraceLog("[TRADE] CancelTrade failed tradeId=%llu err='%s'",
		    static_cast<unsigned long long>(tradeId), outError.c_str());
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_TRADE_CANCEL_RESP
	    || payload.size() != sizeof(realm::TradeCancelResponsePayload)) {
		outError = "Unexpected trade cancel response.";
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	return static_cast<realm::RealmStatus>(outResp.statusCode) == realm::RealmStatus::OK;
}

bool RealmClient::JoinChatChannel(
    uint64_t charId,
    uint8_t channelId,
    realm::ChatChannelFeedResponsePayload &outFeed,
    std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outFeed, 0, sizeof(outFeed));
	if (!EnsureAuthenticatedSession(outError))
		return false;

	if (charId == 0)
		charId = activeCharId_;
	if (channelId >= static_cast<uint8_t>(realm::RealmChatChannel::COUNT))
		channelId = static_cast<uint8_t>(realm::RealmChatChannel::General);

	realm::ChatJoinChannelRequestPayload req {};
	req.charId = charId;
	req.channelId = channelId;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_CHAT_JOIN_CHANNEL_REQ, &req, sizeof(req), hdr, payload, outError)) {
		RealmTraceLog("[CHAT] JoinChatChannel failed charId=%llu ch=%u err='%s'",
		    static_cast<unsigned long long>(charId), static_cast<unsigned>(channelId), outError.c_str());
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_CHAT_JOIN_CHANNEL_RESP
	    || payload.size() != sizeof(realm::ChatChannelFeedResponsePayload)) {
		outError = "Unexpected chat join response.";
		return false;
	}

	std::memcpy(&outFeed, payload.data(), sizeof(outFeed));
	const size_t msgCount = std::min<size_t>(outFeed.messageCount, realm::MaxChatHistoryBatch);
	outFeed.messageCount = static_cast<uint8_t>(msgCount);
	for (size_t i = 0; i < msgCount; ++i) {
		outFeed.messages[i].senderName[sizeof(outFeed.messages[i].senderName) - 1] = '\0';
		outFeed.messages[i].text[sizeof(outFeed.messages[i].text) - 1] = '\0';
	}
	if (static_cast<realm::RealmStatus>(outFeed.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(outFeed.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::SendChatMessage(
    uint8_t channelId,
    std::string_view text,
    realm::ChatSendResponsePayload &outResp,
    std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outResp, 0, sizeof(outResp));
	if (!EnsureAuthenticatedSession(outError))
		return false;

	if (channelId != realm::CHAT_CHANNEL_PRIVATE_INBOX_ONLY
	    && channelId >= static_cast<uint8_t>(realm::RealmChatChannel::COUNT))
		channelId = static_cast<uint8_t>(realm::RealmChatChannel::General);

	realm::ChatSendRequestPayload req {};
	req.channelId = channelId;
	const size_t copyLen = std::min<size_t>(text.size(), realm::MaxChatMessageLength - 1U);
	if (copyLen > 0)
		std::memcpy(req.text, text.data(), copyLen);
	req.text[copyLen] = '\0';

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_CHAT_SEND_REQ, &req, sizeof(req), hdr, payload, outError)) {
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_CHAT_SEND_RESP
	    || payload.size() != sizeof(realm::ChatSendResponsePayload)) {
		outError = "Unexpected chat send response.";
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	if (static_cast<realm::RealmStatus>(outResp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(outResp.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::SubmitFeedback(
    std::string_view category,
    std::string_view message,
    std::string &outError,
    uint16_t *outStatusCode,
    uint8_t channelId)
{
	if (outStatusCode != nullptr)
		*outStatusCode = 0;

	const auto trimSv = [](std::string_view sv) -> std::string_view {
		size_t b = 0;
		while (b < sv.size() && (sv[b] == ' ' || sv[b] == '\t' || sv[b] == '\r' || sv[b] == '\n'))
			++b;
		size_t e = sv.size();
		while (e > b && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n'))
			--e;
		return sv.substr(b, e - b);
	};

	const std::string_view trimmedMsg = trimSv(message);
	if (trimmedMsg.empty()) {
		outError = "Please enter a feedback message.";
		return false;
	}

	const std::string_view trimmedCat = trimSv(category);
	const std::string safeCat = trimmedCat.empty() ? std::string("Other") : std::string(trimmedCat);

	std::string wireCmd = "/bug [" + safeCat + "] " + std::string(trimmedMsg);
	if (wireCmd.size() >= realm::MaxChatMessageLength)
		wireCmd.resize(realm::MaxChatMessageLength - 1U);

	realm::ChatSendResponsePayload resp {};
	std::string err;
	if (!SendChatMessage(channelId, wireCmd, resp, err)) {
		if (outStatusCode != nullptr)
			*outStatusCode = resp.statusCode;
		if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_CHAT_RATE_LIMITED)) {
			outError = "Rate limited — please wait a few seconds and try again.";
		} else {
			outError = err.empty() ? "Failed to send feedback to realm." : err;
		}
		return false;
	}

	if (outStatusCode != nullptr)
		*outStatusCode = resp.statusCode;
	return true;
}

bool RealmClient::PollChatMessages(
    uint8_t channelId,
    uint64_t afterMessageId,
    realm::ChatChannelFeedResponsePayload &outFeed,
    std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outFeed, 0, sizeof(outFeed));
	if (!IsConnected() || !IsAuthenticated()) {
		outError = "Not connected to Realm server.";
		return false;
	}

	if (channelId != realm::CHAT_CHANNEL_PRIVATE_INBOX_ONLY
	    && channelId >= static_cast<uint8_t>(realm::RealmChatChannel::COUNT))
		channelId = static_cast<uint8_t>(realm::RealmChatChannel::General);

	realm::ChatPollRequestPayload req {};
	req.afterMessageId = afterMessageId;
	req.channelId = channelId;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_CHAT_POLL_REQ, &req, sizeof(req), hdr, payload, outError)) {
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_CHAT_POLL_RESP
	    || payload.size() != sizeof(realm::ChatChannelFeedResponsePayload)) {
		outError = "Unexpected chat poll response.";
		return false;
	}

	std::memcpy(&outFeed, payload.data(), sizeof(outFeed));
	const size_t msgCount = std::min<size_t>(outFeed.messageCount, realm::MaxChatHistoryBatch);
	outFeed.messageCount = static_cast<uint8_t>(msgCount);
	for (size_t i = 0; i < msgCount; ++i) {
		outFeed.messages[i].senderName[sizeof(outFeed.messages[i].senderName) - 1] = '\0';
		outFeed.messages[i].text[sizeof(outFeed.messages[i].text) - 1] = '\0';
	}
	if (static_cast<realm::RealmStatus>(outFeed.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(outFeed.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::ConsumeChatRosterUpdate(realm::ChatChannelRosterNotifyPayload &outRoster)
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (!hasChatRosterUpdate_)
		return false;
	outRoster = latestChatRoster_;
	hasChatRosterUpdate_ = false;
	return true;
}

bool RealmClient::GetLatestChatRoster(realm::ChatChannelRosterNotifyPayload &outRoster) const
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (!hasLatestChatRoster_)
		return false;
	outRoster = latestChatRoster_;
	return true;
}

bool RealmClient::GetRealmStats(realm::RealmStatsResponsePayload &outStats, std::string *errorOut)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outStats, 0, sizeof(outStats));
	if (!IsConnected() || !IsAuthenticated()) {
		if (errorOut != nullptr)
			*errorOut = "Not connected to Realm server.";
		return false;
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_REALM_STATS_REQ, nullptr, 0, hdr, payload, err)) {
		if (errorOut != nullptr)
			*errorOut = err;
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_REALM_STATS_RESP
	    || payload.size() != sizeof(realm::RealmStatsResponsePayload)) {
		if (errorOut != nullptr)
			*errorOut = "Unexpected realm stats response.";
		return false;
	}

	std::memcpy(&outStats, payload.data(), sizeof(outStats));
	if (static_cast<realm::RealmStatus>(outStats.statusCode) != realm::RealmStatus::OK) {
		if (errorOut != nullptr)
			*errorOut = realm::StatusToString(static_cast<realm::RealmStatus>(outStats.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::GetChatRosterPings(uint8_t channelId, realm::ChatRosterPingsResponsePayload &outResp, std::string *errorOut)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outResp, 0, sizeof(outResp));
	if (!IsConnected() || !IsAuthenticated()) {
		if (errorOut != nullptr)
			*errorOut = "Not connected to Realm server.";
		return false;
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_CHAT_ROSTER_PINGS_REQ, &channelId, sizeof(channelId), hdr, payload, err)) {
		if (errorOut != nullptr)
			*errorOut = err;
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_CHAT_ROSTER_PINGS_RESP
	    || payload.size() != sizeof(realm::ChatRosterPingsResponsePayload)) {
		if (errorOut != nullptr)
			*errorOut = "Unexpected channel roster pings response.";
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	if (static_cast<realm::RealmStatus>(outResp.statusCode) != realm::RealmStatus::OK) {
		if (errorOut != nullptr)
			*errorOut = realm::StatusToString(static_cast<realm::RealmStatus>(outResp.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::GetServerTime(realm::ServerTimeResponsePayload &outResp, std::string *errorOut)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outResp, 0, sizeof(outResp));
	if (!IsConnected() || !IsAuthenticated()) {
		if (errorOut != nullptr)
			*errorOut = "Not connected to Realm server.";
		return false;
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_SERVER_TIME_REQ, nullptr, 0, hdr, payload, err)) {
		if (errorOut != nullptr)
			*errorOut = err;
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_SERVER_TIME_RESP
	    || payload.size() != sizeof(realm::ServerTimeResponsePayload)) {
		if (errorOut != nullptr)
			*errorOut = "Unexpected server time response.";
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	if (static_cast<realm::RealmStatus>(outResp.statusCode) != realm::RealmStatus::OK) {
		if (errorOut != nullptr)
			*errorOut = realm::StatusToString(static_cast<realm::RealmStatus>(outResp.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::GetServerInfo(realm::ServerInfoResponsePayload &outResp, std::string *errorOut)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outResp, 0, sizeof(outResp));
	if (!IsConnected() || !IsAuthenticated()) {
		if (errorOut != nullptr)
			*errorOut = "Not connected to Realm server.";
		return false;
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_SERVER_INFO_REQ, nullptr, 0, hdr, payload, err)) {
		if (errorOut != nullptr)
			*errorOut = err;
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_SERVER_INFO_RESP
	    || payload.size() != sizeof(realm::ServerInfoResponsePayload)) {
		if (errorOut != nullptr)
			*errorOut = "Unexpected server info response.";
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	outResp.serverVersion[sizeof(outResp.serverVersion) - 1] = '\0';
	if (static_cast<realm::RealmStatus>(outResp.statusCode) != realm::RealmStatus::OK) {
		if (errorOut != nullptr)
			*errorOut = realm::StatusToString(static_cast<realm::RealmStatus>(outResp.statusCode));
		return false;
	}
	std::string ver(outResp.serverVersion);
	size_t b = 0;
	while (b < ver.size() && std::isspace(static_cast<unsigned char>(ver[b])))
		++b;
	size_t e = ver.size();
	while (e > b && std::isspace(static_cast<unsigned char>(ver[e - 1])))
		--e;
	cachedServerVersion_ = ver.substr(b, e - b);
	return true;
}

std::string RealmClient::GetCachedServerVersion() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return cachedServerVersion_;
}

void RealmClient::ClearCachedServerVersion()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	cachedServerVersion_.clear();
}

bool RealmClient::ConsumePendingTradeIncoming(realm::TradeIncomingNotifyPayload &outNotify)
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (pendingTradeIncomingQueue_.empty())
		return false;
	outNotify = pendingTradeIncomingQueue_.front();
	pendingTradeIncomingQueue_.pop_front();
	return true;
}

bool RealmClient::ConsumePendingTradeCancel(realm::TradeCancelNotifyPayload &outNotify)
{
	std::lock_guard<std::mutex> netLock(netMutex_);
	if (pendingTradeCancelQueue_.empty())
		return false;
	outNotify = pendingTradeCancelQueue_.front();
	pendingTradeCancelQueue_.pop_front();
	return true;
}

bool RealmClient::GetActivePoll(realm::PollActiveResponsePayload &outPoll, std::string *errorOut)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outPoll, 0, sizeof(outPoll));
	if (!IsConnected() || !IsAuthenticated()) {
		if (errorOut != nullptr)
			*errorOut = "Not connected to Realm server.";
		return false;
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_POLL_GET_ACTIVE_REQ, nullptr, 0, hdr, payload, err)) {
		if (errorOut != nullptr)
			*errorOut = err;
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_POLL_GET_ACTIVE_RESP
	    || payload.size() != sizeof(realm::PollActiveResponsePayload)) {
		if (errorOut != nullptr)
			*errorOut = "Unexpected active poll response.";
		return false;
	}

	std::memcpy(&outPoll, payload.data(), sizeof(outPoll));
	outPoll.question[sizeof(outPoll.question) - 1] = '\0';
	for (auto &opt : outPoll.options) {
		opt[sizeof(opt) - 1] = '\0';
	}
	if (outPoll.optionCount > 4)
		outPoll.optionCount = 4;

	if (static_cast<realm::RealmStatus>(outPoll.statusCode) != realm::RealmStatus::OK) {
		if (errorOut != nullptr)
			*errorOut = realm::StatusToString(static_cast<realm::RealmStatus>(outPoll.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::VoteActivePoll(uint32_t pollId, uint8_t optionIndex, realm::PollActiveResponsePayload &outPoll, std::string *errorOut)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outPoll, 0, sizeof(outPoll));
	if (!IsConnected() || !IsAuthenticated()) {
		if (errorOut != nullptr)
			*errorOut = "Not connected to Realm server.";
		return false;
	}

	realm::PollVoteRequestPayload req {};
	req.pollId = pollId;
	req.optionIndex = optionIndex;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_POLL_VOTE_REQ, &req, sizeof(req), hdr, payload, err)) {
		if (errorOut != nullptr)
			*errorOut = err;
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_POLL_VOTE_RESP
	    || payload.size() != sizeof(realm::PollActiveResponsePayload)) {
		if (errorOut != nullptr)
			*errorOut = "Unexpected poll vote response.";
		return false;
	}

	std::memcpy(&outPoll, payload.data(), sizeof(outPoll));
	outPoll.question[sizeof(outPoll.question) - 1] = '\0';
	for (auto &opt : outPoll.options) {
		opt[sizeof(opt) - 1] = '\0';
	}
	if (outPoll.optionCount > 4)
		outPoll.optionCount = 4;

	if (static_cast<realm::RealmStatus>(outPoll.statusCode) != realm::RealmStatus::OK) {
		if (errorOut != nullptr)
			*errorOut = realm::StatusToString(static_cast<realm::RealmStatus>(outPoll.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::GetFriendsList(realm::FriendListResponsePayload &outList, std::string *errorOut)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outList, 0, sizeof(outList));
	if (!IsConnected() || !IsAuthenticated()) {
		if (errorOut != nullptr)
			*errorOut = "Not connected to Realm server.";
		return false;
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_FRIEND_LIST_REQ, nullptr, 0, hdr, payload, err)) {
		if (errorOut != nullptr)
			*errorOut = err;
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_FRIEND_LIST_RESP
	    || payload.size() != sizeof(realm::FriendListResponsePayload)) {
		if (errorOut != nullptr)
			*errorOut = "Unexpected friends list response.";
		return false;
	}

	std::memcpy(&outList, payload.data(), sizeof(outList));
	if (outList.friendCount > 32)
		outList.friendCount = 32;
	for (size_t i = 0; i < outList.friendCount; ++i) {
		outList.entries[i].displayName[sizeof(outList.entries[i].displayName) - 1] = '\0';
		outList.entries[i].currentGameName[sizeof(outList.entries[i].currentGameName) - 1] = '\0';
	}

	if (static_cast<realm::RealmStatus>(outList.statusCode) != realm::RealmStatus::OK) {
		if (errorOut != nullptr)
			*errorOut = realm::StatusToString(static_cast<realm::RealmStatus>(outList.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::FriendAction(realm::FriendActionKind action, std::string_view targetName, realm::FriendActionResponsePayload &outResp, std::string *errorOut)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::memset(&outResp, 0, sizeof(outResp));
	if (!IsConnected() || !IsAuthenticated()) {
		if (errorOut != nullptr)
			*errorOut = "Not connected to Realm server.";
		return false;
	}

	realm::FriendActionRequestPayload req {};
	req.action = static_cast<uint8_t>(action);
	const size_t copyLen = std::min<size_t>(targetName.size(), sizeof(req.targetName) - 1);
	if (copyLen > 0)
		std::memcpy(req.targetName, targetName.data(), copyLen);
	req.targetName[copyLen] = '\0';

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_FRIEND_ACTION_REQ, &req, sizeof(req), hdr, payload, err)) {
		if (errorOut != nullptr)
			*errorOut = err;
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_FRIEND_ACTION_RESP
	    || payload.size() != sizeof(realm::FriendActionResponsePayload)) {
		if (errorOut != nullptr)
			*errorOut = "Unexpected friend action response.";
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	outResp.message[sizeof(outResp.message) - 1] = '\0';

	if (static_cast<realm::RealmStatus>(outResp.statusCode) != realm::RealmStatus::OK) {
		if (errorOut != nullptr) {
			*errorOut = outResp.message[0] != '\0'
			    ? std::string(outResp.message)
			    : std::string(realm::StatusToString(static_cast<realm::RealmStatus>(outResp.statusCode)));
		}
		return false;
	}
	return true;
}

bool RealmClient::EnqueueAsyncRpc(
    realm::RealmOpcode opcode,
    const void *reqPayload,
    uint32_t reqLen,
    const AsyncRpcMeta &meta,
    std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();
	if (inGameDisconnectPending_) {
		outError = inGameDisconnectReason_.empty() ? "Connection to the Realm server was lost." : inGameDisconnectReason_;
		return false;
	}
	if (!IsConnected() || !IsAuthenticated()) {
		outError = "Not connected to Realm server.";
		if (activeGameId_ != 0)
			MarkInGameDisconnected(outError, hasResumeToken_);
		return false;
	}

	OutboundCmd cmd {};
	cmd.kind = OutboundCmd::Kind::SendRpc;
	cmd.opcode = opcode;
	cmd.expectedRespOpcode = GetExpectedResponseOpcode(opcode);
	cmd.isSync = false;
	cmd.asyncMeta = meta;
	if (reqPayload != nullptr && reqLen > 0) {
		cmd.payload.resize(reqLen);
		std::memcpy(cmd.payload.data(), reqPayload, reqLen);
	}

	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		if (!workerRunning_ || workerStopRequested_) {
			outError = "Realm network thread is not running.";
			return false;
		}
		outboundQueue_.PushNormal(std::move(cmd));
		WakeWorker();
	}
	return true;
}

bool RealmClient::SendAndReceive(
    realm::RealmOpcode opcode,
    const void *reqPayload,
    uint32_t reqLen,
    realm::RealmPacketHeader &outHdr,
    std::vector<uint8_t> &outPayload,
    std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	outHdr = {};
	outPayload.clear();
	SyncWorkerDisconnectStateLocked();
	if (!IsConnected()) {
		outError = "Not connected to Realm server.";
		if (activeGameId_ != 0)
			MarkInGameDisconnected(outError, hasResumeToken_);
		return false;
	}

	auto res = std::make_shared<SyncRpcResult>();
	OutboundCmd cmd {};
	cmd.kind = OutboundCmd::Kind::SendRpc;
	cmd.opcode = opcode;
	cmd.expectedRespOpcode = GetExpectedResponseOpcode(opcode);
	cmd.isSync = true;
	cmd.syncResult = res;
	if (reqPayload != nullptr && reqLen > 0) {
		cmd.payload.resize(reqLen);
		std::memcpy(cmd.payload.data(), reqPayload, reqLen);
	}

	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		if (!workerRunning_ || workerStopRequested_) {
			outError = "Realm network thread is not running.";
			return false;
		}
		outboundQueue_.PushNormal(std::move(cmd));
		WakeWorker();
	}

	if (authInFlight_ && connectCancelRequested_.load(std::memory_order_acquire)) {
		outError = "Connection cancelled.";
		CloseAndResetConnection();
		return false;
	}

	bool finished = false;
	{
		std::unique_lock<std::mutex> netLock(netMutex_);
		finished = netCv_.wait_for(netLock, std::chrono::seconds(10), [&]() {
			return res->done
			    || !workerRunning_
			    || workerStopRequested_
			    || (authInFlight_ && connectCancelRequested_.load(std::memory_order_acquire));
		});
	}

	if (authInFlight_ && connectCancelRequested_.load(std::memory_order_acquire)) {
		outError = "Connection cancelled.";
		CloseAndResetConnection();
		return false;
	}

	if (!finished || !res->done) {
		outError = "Timed out waiting for Realm server response.";
		CloseAndResetConnection();
		if (activeGameId_ != 0)
			MarkInGameDisconnected(outError, hasResumeToken_);
		return false;
	}

	if (res->wipeResumeToken) {
		WipeResumeToken();
	}
	SyncWorkerDisconnectStateLocked();

	outHdr = res->hdr;
	outPayload = std::move(res->payload);
	if (!res->ok) {
		outError = res->error.empty() ? "Realm request failed." : res->error;
		return false;
	}
	return true;
}

void RealmClient::PumpAsyncRealmReplies(bool allowDeferredSaveFlush)
{
	if (!gbIsClosedRealm)
		return;

	bool shouldFlushDeferredSave = false;
	bool shouldFlushDeferredForce = false;

	std::unique_lock<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();

	std::deque<CompletedAsyncReply> replies;
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		replies.swap(completedAsyncQueue_);
	}

	while (!replies.empty()) {
		CompletedAsyncReply reply = std::move(replies.front());
		replies.pop_front();

		switch (reply.meta.kind) {
		case AsyncReplyKind::Ping: {
			if (reply.ok) {
				const auto rttMsRaw = std::chrono::duration_cast<std::chrono::milliseconds>(reply.recvAt - reply.meta.sentAt).count();
				const uint32_t rttMs = static_cast<uint32_t>(std::min<int64_t>(std::max<int64_t>(0, rttMsRaw), 9999));
				lastPingMs_ = rttMs;
				pingSamplesMs_[pingSampleWriteIdx_] = rttMs;
				pingSampleWriteIdx_ = static_cast<uint8_t>((pingSampleWriteIdx_ + 1U) % pingSamplesMs_.size());
				if (pingSampleCount_ < pingSamplesMs_.size())
					++pingSampleCount_;

				uint64_t sum = 0;
				for (uint8_t i = 0; i < pingSampleCount_; ++i)
					sum += pingSamplesMs_[i];
				smoothedPingMs_ = static_cast<uint32_t>((sum + (pingSampleCount_ / 2U)) / pingSampleCount_);
				hasPingSample_ = true;
			} else {
				if (!reply.connectionLost && !reply.meta.useLegacyPing && IsConnected() && IsAuthenticated()) {
					// Fallback cleanly if talking to an older pre-0.7w server expecting 16-byte PingPongPayload
					useLegacyPingPayload_ = true;
					RealmTraceLog("[KEEPALIVE] Switching to legacy OP_PING payload after non-fatal reply err='%s'",
					    reply.error.c_str());
				} else {
					RealmTraceLog("[KEEPALIVE] Async OP_PING failed activeGameId=%llu err='%s'",
					    static_cast<unsigned long long>(activeGameId_), reply.error.c_str());
					if (activeGameId_ != 0) {
						MarkInGameDisconnected(
						    reply.error.empty() ? "Connection to the Realm server timed out (keepalive failed)." : reply.error,
						    hasResumeToken_);
					}
				}
			}
			break;
		}

		case AsyncReplyKind::MonsterDrop:
		case AsyncReplyKind::ChestDrop: {
			const bool isMonster = (reply.meta.kind == AsyncReplyKind::MonsterDrop);
			const char *tag = isMonster ? "OP_MONSTER_DROP_RESP" : "OP_CHEST_DROP_RESP";
			const realm::RealmOpcode expectedOp = isMonster
			    ? realm::RealmOpcode::OP_MONSTER_DROP_RESP
			    : realm::RealmOpcode::OP_CHEST_DROP_RESP;

			// Discard stale replies if the player exited game or disconnected.
			if (inGameDisconnectPending_ || activeGameId_ == 0
			    || activeGameId_ != reply.meta.gameId) {
				RealmTraceLog("[DROP_ASYNC] Discarded stale %s (metaGame=%llu curGame=%llu metaLvl=%u curLvl=%u)",
				    tag,
				    static_cast<unsigned long long>(reply.meta.gameId),
				    static_cast<unsigned long long>(activeGameId_),
				    static_cast<unsigned>(reply.meta.level),
				    static_cast<unsigned>(currlevel));
				break;
			}

			// Zero vanilla local loot fallback: if the server RPC failed or returned non-OK, spawn NOTHING and award 0 XP.
			if (!reply.ok
			    || static_cast<realm::RealmOpcode>(reply.hdr.opcode) != expectedOp
			    || reply.payload.size() < sizeof(realm::MonsterOrChestDropResponsePayload)) {
				RealmTraceLog("[DROP_ASYNC] %s failed ok=%d rxOp=0x%04X len=%zu err='%s'",
				    tag, reply.ok ? 1 : 0, static_cast<unsigned>(reply.hdr.opcode),
				    reply.payload.size(), reply.error.c_str());
				break;
			}

			realm::MonsterOrChestDropResponsePayload resp {};
			std::memcpy(&resp, reply.payload.data(), sizeof(resp));
			if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
				RealmTraceLog("[DROP_ASYNC] %s rejected status=%u (%s)",
				    tag,
				    static_cast<unsigned>(resp.statusCode),
				    realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode)));
				break;
			}

			// Wave 2 Co-Op XP Gate: Award killer XP ONLY after Server confirms OP_MONSTER_DROP_RESP (status=OK).
			if (isMonster && !reply.meta.monsterIsPlayerMinion && reply.meta.monsterExp > 0
			    && MyPlayer != nullptr && MyPlayer->plractive) {
				AddPlrMonstExper(reply.meta.monsterLevel, reply.meta.monsterExp, reply.meta.monsterWhoHit);
			}

			if (currlevel != reply.meta.level) {
				RealmTraceLog("[DROP_ASYNC] Skipped floor loot spawn on floor change (metaLvl=%u curLvl=%u)",
				    static_cast<unsigned>(reply.meta.level),
				    static_cast<unsigned>(currlevel));
				break;
			}

			const uint8_t count = std::min<uint8_t>(resp.dropCount, realm::MaxDropsPerKill);
			for (uint8_t i = 0; i < count; ++i) {
				const std::optional<Point> spawnedPos = UnpackDropAndSpawnFloorItem(resp.drops[i].dropCmd, reply.meta.fallbackPos);
				if (spawnedPos.has_value()) {
					RecordGroundItemUid(resp.drops[i].packed, resp.drops[i].itemUid, reply.meta.level, *spawnedPos);
				}
			}
			break;
		}

		case AsyncReplyKind::HeroSave: {
			if (!reply.ok
			    || static_cast<realm::RealmOpcode>(reply.hdr.opcode) != realm::RealmOpcode::OP_HERO_SAVE_RESP
			    || reply.payload.size() < sizeof(realm::HeroSaveResponsePayload)) {
				RealmTraceLog("[SAVE_ASYNC] failed charId=%llu rxOp=0x%04X len=%zu err='%s'",
				    static_cast<unsigned long long>(reply.meta.charId),
				    static_cast<unsigned>(reply.hdr.opcode),
				    reply.payload.size(),
				    reply.error.c_str());
				uint16_t errStatus = 0;
				if (static_cast<realm::RealmOpcode>(reply.hdr.opcode) == realm::RealmOpcode::OP_ERROR_RESPONSE
				    && reply.payload.size() >= sizeof(realm::ErrorResponsePayload)) {
					realm::ErrorResponsePayload errResp {};
					std::memcpy(&errResp, reply.payload.data(), sizeof(errResp));
					errStatus = errResp.statusCode;
				}
				if (errStatus != 0) {
					NotifyInGameSaveRejected(errStatus);
				} else if (!reply.connectionLost) {
					NotifyInGameSaveRejected(static_cast<uint16_t>(realm::RealmStatus::ERR_MALFORMED_PACKET));
				}
				break;
			}
			realm::HeroSaveResponsePayload resp {};
			std::memcpy(&resp, reply.payload.data(), sizeof(resp));
			RealmTraceLog("[SAVE_ASYNC] charId=%llu xp=%u gold=%d activeGameId=%llu status=%u",
			    static_cast<unsigned long long>(reply.meta.charId),
			    static_cast<unsigned>(reply.meta.savePack.pExperience),
			    reply.meta.savePack.pGold,
			    static_cast<unsigned long long>(activeGameId_),
			    static_cast<unsigned>(resp.statusCode));
			if (static_cast<realm::RealmStatus>(resp.statusCode) == realm::RealmStatus::OK) {
				lastSaveRejectWarnMs_ = 0;
				// Beta v0.9f: automatic local .dxe_bak backup writes paused.
			} else {
				const char *stStr = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
				RealmTraceLog("[SAVE_ASYNC] REJECTED charId=%llu status=%u (%s)",
				    static_cast<unsigned long long>(reply.meta.charId),
				    static_cast<unsigned>(resp.statusCode),
				    stStr);
				Log("Closed Realm async SaveHero status={}: {}", resp.statusCode, stStr);
				NotifyInGameSaveRejected(resp.statusCode);
			}
			break;
		}

		case AsyncReplyKind::PrivateInboxPoll: {
			if (!ShouldProcessPrivateInboxReply(gbRunGame, activeGameId_, inGameDisconnectPending_)) {
				break;
			}
			if (!reply.ok
			    || static_cast<realm::RealmOpcode>(reply.hdr.opcode) != realm::RealmOpcode::OP_CHAT_POLL_RESP
			    || reply.payload.size() != sizeof(realm::ChatChannelFeedResponsePayload)) {
				break;
			}
			realm::ChatChannelFeedResponsePayload feed {};
			std::memcpy(&feed, reply.payload.data(), sizeof(feed));
			const size_t msgCount = std::min<size_t>(feed.messageCount, realm::MaxChatHistoryBatch);
			feed.messageCount = static_cast<uint8_t>(msgCount);
			for (size_t i = 0; i < msgCount; ++i) {
				feed.messages[i].senderName[sizeof(feed.messages[i].senderName) - 1] = '\0';
				feed.messages[i].text[sizeof(feed.messages[i].text) - 1] = '\0';
			}
			if (static_cast<realm::RealmStatus>(feed.statusCode) == realm::RealmStatus::OK) {
				ApplyPrivateInboxFeed(feed);
			}
			break;
		}

		case AsyncReplyKind::ItemPickup: {
			const auto completedOpt = asyncItemTx_.CompleteReply(reply.meta.itemTxId);
			asyncItemRpcLockedAtomic_.store(asyncItemTx_.IsInFlight(), std::memory_order_release);
			if (!completedOpt.has_value()) {
				break;
			}
			const PendingAsyncItemTx &tx = *completedOpt;
			const bool sameGameAndLevel = !inGameDisconnectPending_
			    && activeGameId_ != 0
			    && activeGameId_ == tx.gameId
			    && currlevel == tx.identity.level;

			int matchedIi = -1;
			if (sameGameAndLevel) {
				const int slot = tx.identity.slot;
				if (slot >= 0 && slot < MAXITEMS
				    && InDungeonBounds(Items[slot].position)
				    && dItem[Items[slot].position.x][Items[slot].position.y] != 0
				    && Items[slot].keyAttributesMatch(tx.identity.iSeed, static_cast<_item_indexes>(tx.identity.wIndx), tx.identity.wCI)) {
					matchedIi = slot;
				} else {
					const int activeIdx = FindGetItem(tx.identity.iSeed, static_cast<_item_indexes>(tx.identity.wIndx), tx.identity.wCI);
					if (activeIdx >= 0 && activeIdx < ActiveItemCount) {
						matchedIi = ActiveItems[activeIdx];
					}
				}
			}

			const bool transportOk = reply.ok
			    && static_cast<realm::RealmOpcode>(reply.hdr.opcode) == realm::RealmOpcode::OP_ITEM_PICKUP_RESP
			    && reply.payload.size() >= sizeof(realm::ItemPickupResponsePayload);
			realm::ItemPickupResponsePayload resp {};
			realm::RealmStatus st = realm::RealmStatus::ERR_MALFORMED_PACKET;
			if (transportOk) {
				std::memcpy(&resp, reply.payload.data(), sizeof(resp));
				st = static_cast<realm::RealmStatus>(resp.statusCode);
			} else {
				RealmTraceLog("[PICKUP_ASYNC] OP_ITEM_PICKUP_RESP failed ok=%d rxOp=0x%04X len=%zu err='%s'",
				    reply.ok ? 1 : 0, static_cast<unsigned>(reply.hdr.opcode),
				    reply.payload.size(), reply.error.c_str());
			}

			const bool statusIsOk = transportOk && (st == realm::RealmStatus::OK);
			const bool statusIsNotOnGround = transportOk && (st == realm::RealmStatus::ERR_ITEM_NOT_ON_GROUND);
			if (transportOk && (tx.reqItemUid == 0 || !statusIsOk)) {
				const char *itemName = (tx.identity.wIndx <= IDI_LAST && AllItemsList[static_cast<size_t>(tx.identity.wIndx)].iName != nullptr)
				    ? AllItemsList[static_cast<size_t>(tx.identity.wIndx)].iName
				    : "<unknown>";
				RealmTraceLog("[PICKUP_DIAG] currlevel=%u IDidx=%u iName=\"%s\" iSeed=0x%08X iCreateInfo=0x%04X tileX=%u tileY=%u itemUid=%llu status=%u (%s)",
				    static_cast<unsigned>(tx.identity.level),
				    static_cast<unsigned>(tx.identity.wIndx),
				    itemName,
				    static_cast<unsigned>(tx.identity.iSeed),
				    static_cast<unsigned>(tx.identity.wCI),
				    static_cast<unsigned>(tx.identity.tileX),
				    static_cast<unsigned>(tx.identity.tileY),
				    static_cast<unsigned long long>(tx.reqItemUid),
				    static_cast<unsigned>(resp.statusCode),
				    realm::StatusToString(st));
			}

			const bool playerDead = (MyPlayer == nullptr || !MyPlayer->plractive || MyPlayer->_pmode == PM_DEATH || MyPlayer->_pHitPoints <= 0);
			const AsyncItemReplyOutcome outcome = EvaluatePickupReplyOutcome(
			    transportOk,
			    statusIsOk,
			    statusIsNotOnGround,
			    sameGameAndLevel,
			    matchedIi != -1,
			    playerDead);

			switch (outcome) {
			case AsyncItemReplyOutcome::ApplyPickupAlive:
			case AsyncItemReplyOutcome::ApplyPickupDeadReconcile: {
				const Point groundPos { tx.identity.tileX, tx.identity.tileY };
				const uint64_t consumedUid = resp.itemUid != 0 ? resp.itemUid : tx.reqItemUid;
				ConsumeGroundItemUid(tx.identity.iSeed, tx.identity.wIndx, tx.identity.wCI, consumedUid, tx.identity.level, groundPos);
				if (resp.itemUid != 0) {
					RecordOwnedItemUid(resp.item, resp.itemUid);
				}

				if (MyPlayer != nullptr && MyPlayer->plractive) {
					const bool autoPlace = (tx.kind == AsyncItemTxKind::PickupAutoPlace);
					const bool isDeadReconcile = (outcome == AsyncItemReplyOutcome::ApplyPickupDeadReconcile);
					if (matchedIi != -1) {
						// Fire co-op peer sync command ONLY after verified OK confirmation.
						NetSendCmdGItem(true, autoPlace ? CMD_AGETITEM : CMD_GETITEM, MyPlayerId, static_cast<uint8_t>(matchedIi));
						SetItemRecord(tx.identity.iSeed, tx.identity.wCI, tx.identity.wIndx);
						const Item pickedCopy = Items[matchedIi];
						ApplyVerifiedClosedRealmItemPickup(*MyPlayer, pickedCopy, matchedIi, autoPlace, isDeadReconcile);
					} else {
						// Extreme race: local ground entry vanished during RTT even though server
						// transferred item_ledger ownership to MyPlayer. Unpack server item so
						// client and server ownership never diverge.
						ItemPack pk {};
						CopyRealmToItemPack(resp.item, pk);
						Item unpacked {};
						UnPackItem(pk, *MyPlayer, unpacked, true);
						ApplyVerifiedClosedRealmItemPickup(*MyPlayer, unpacked, -1, autoPlace, isDeadReconcile);
					}
					MyPlayer->_pGold = CalculateGold(*MyPlayer);
					SealLocalPlayerGuardStats();
					if (isDeadReconcile) {
						asyncItemTx_.MarkDeferredHeroSave(/*forceSave=*/true);
					}
				}
				break;
			}
			case AsyncItemReplyOutcome::CleanupGhostGroundItem: {
				if (tx.reqItemUid != 0) {
					ConsumeGroundItemUid(tx.identity.iSeed, tx.identity.wIndx, tx.identity.wCI, tx.reqItemUid, tx.identity.level, Point { tx.identity.tileX, tx.identity.tileY });
				}
				if (matchedIi != -1) {
					CleanupClosedRealmGroundItem(matchedIi);
				}
				break;
			}
			case AsyncItemReplyOutcome::RejectNoOp: {
				if (statusIsNotOnGround && tx.reqItemUid != 0) {
					ConsumeGroundItemUid(tx.identity.iSeed, tx.identity.wIndx, tx.identity.wCI, tx.reqItemUid, tx.identity.level, Point { tx.identity.tileX, tx.identity.tileY });
				}
				break;
			}
			default:
				break;
			}

			bool deferredForce = false;
			if (asyncItemTx_.ConsumeDeferredHeroSave(deferredForce)) {
				shouldFlushDeferredSave = true;
				if (deferredForce) {
					shouldFlushDeferredForce = true;
				}
			}
			break;
		}

		case AsyncReplyKind::ItemDrop: {
			const auto completedOpt = asyncItemTx_.CompleteReply(reply.meta.itemTxId);
			asyncItemRpcLockedAtomic_.store(asyncItemTx_.IsInFlight(), std::memory_order_release);
			if (!completedOpt.has_value()) {
				break;
			}
			const PendingAsyncItemTx &tx = *completedOpt;
			const bool sameGameAndLevel = !inGameDisconnectPending_
			    && activeGameId_ != 0
			    && activeGameId_ == tx.gameId
			    && currlevel == tx.identity.level;
			const bool holdItemEmpty = (MyPlayer == nullptr || MyPlayer->HoldItem.isEmpty());
			const bool holdItemMatches = (!holdItemEmpty
			    && MyPlayer->HoldItem.keyAttributesMatch(tx.identity.iSeed, static_cast<_item_indexes>(tx.identity.wIndx), tx.identity.wCI));

			const bool transportOk = reply.ok
			    && static_cast<realm::RealmOpcode>(reply.hdr.opcode) == realm::RealmOpcode::OP_ITEM_DROP_RESP
			    && reply.payload.size() >= sizeof(realm::ItemDropResponsePayload);
			realm::ItemDropResponsePayload resp {};
			realm::RealmStatus st = realm::RealmStatus::ERR_MALFORMED_PACKET;
			if (transportOk) {
				std::memcpy(&resp, reply.payload.data(), sizeof(resp));
				st = static_cast<realm::RealmStatus>(resp.statusCode);
			} else {
				RealmTraceLog("[DROP_ASYNC] OP_ITEM_DROP_RESP failed ok=%d rxOp=0x%04X len=%zu err='%s'",
				    reply.ok ? 1 : 0, static_cast<unsigned>(reply.hdr.opcode),
				    reply.payload.size(), reply.error.c_str());
			}

			const bool statusIsOk = transportOk && (st == realm::RealmStatus::OK);
			const AsyncItemReplyOutcome outcome = EvaluateDropReplyOutcome(
			    transportOk,
			    statusIsOk,
			    sameGameAndLevel,
			    holdItemMatches,
			    holdItemEmpty);

			switch (outcome) {
			case AsyncItemReplyOutcome::ApplyDrop:
			case AsyncItemReplyOutcome::ApplyDropFromSnapshot: {
				const Point dropTile { tx.identity.tileX, tx.identity.tileY };
				RecordGroundItemUid(resp.dropped.packed, resp.dropped.itemUid, tx.identity.level, dropTile);
				const uint16_t reqNormCi = static_cast<uint16_t>(reply.meta.itemCreateInfo & ~static_cast<uint16_t>(CF_PREGEN));
				const uint16_t respNormCi = static_cast<uint16_t>(resp.dropped.packed.iCreateInfo & ~static_cast<uint16_t>(CF_PREGEN));
				if (resp.dropped.itemUid != 0
				    && (reply.meta.itemSeed != resp.dropped.packed.iSeed
				        || reply.meta.itemIdx != resp.dropped.packed.idx
				        || reqNormCi != respNormCi)) {
					realm::PkItemStruct reqIdentity {};
					reqIdentity.iSeed = reply.meta.itemSeed;
					reqIdentity.idx = reply.meta.itemIdx;
					reqIdentity.iCreateInfo = reply.meta.itemCreateInfo;
					RecordGroundItemUid(reqIdentity, resp.dropped.itemUid, tx.identity.level, dropTile);
				}

				const bool fromSnapshot = (outcome == AsyncItemReplyOutcome::ApplyDropFromSnapshot);
				const bool hasSnapshot = reply.meta.hasDropItemSnapshot && !reply.meta.dropItemSnapshot.isEmpty();
				if (fromSnapshot && !hasSnapshot) {
					RealmTraceLog("[DROP_ASYNC] OP_ITEM_DROP_RESP OK with cleared HoldItem and missing snapshot idx=%u seed=0x%08X",
					    static_cast<unsigned>(reply.meta.itemIdx), static_cast<unsigned>(reply.meta.itemSeed));
					break;
				}
				const Item itemToDrop = fromSnapshot ? reply.meta.dropItemSnapshot : MyPlayer->HoldItem;
				if (fromSnapshot) {
					RealmTraceLog("[DROP_ASYNC] OP_ITEM_DROP_RESP OK with cleared HoldItem — spawning authoritative ground item from snapshot (idx=%u seed=0x%08X)",
					    static_cast<unsigned>(itemToDrop.IDidx), static_cast<unsigned>(itemToDrop._iSeed));
				}
				RegisterPreCommittedClosedRealmGroundDrop(itemToDrop, true);
				// Broadcast CMD_SYNCPUTITEM ONLY after verified OK confirmation so OnSyncPutItem
				// unpacks directly from the packet via SyncDropItem() and cannot be clobbered
				// by an intervening ItemLimbo overwrite.
				NetSendCmdPItem(true, CMD_SYNCPUTITEM, dropTile, itemToDrop);
				if (!fromSnapshot) {
					MyPlayer->HoldItem.clear();
					SetHoldItemFromStash(false);
					NewCursor(CURSOR_HAND);
				}
				MyPlayer->_pGold = CalculateGold(*MyPlayer);
				SealLocalPlayerGuardStats();
				break;
			}
			case AsyncItemReplyOutcome::RestoreRejectedDrop: {
				if (transportOk) {
					RealmTraceLog("[DROP_ASYNC] OP_ITEM_DROP_RESP rejected status=%u", static_cast<unsigned>(resp.statusCode));
				}
				const Item itemToDrop = MyPlayer->HoldItem;
				const bool playerDead = (MyPlayer->_pmode == PM_DEATH || MyPlayer->_pHitPoints <= 0);
				const bool restored = TryRestoreHoldItemToHero(*MyPlayer, /*allowAutoEquip=*/!playerDead);
				if (!restored) {
					MyPlayer->HoldItem = itemToDrop;
					NewCursor(MyPlayer->HoldItem);
					EventPlrMsg("Drop failed: realm rejected ground drop.", UiFlags::ColorRed);
				} else {
					EventPlrMsg("Drop failed: realm rejected ground drop. Returned to inventory.", UiFlags::ColorRed);
				}
				PlaySFX(IS_TITLEMOV);
				break;
			}
			default:
				if (transportOk && !statusIsOk) {
					RealmTraceLog("[DROP_ASYNC] OP_ITEM_DROP_RESP rejected status=%u", static_cast<unsigned>(resp.statusCode));
				}
				break;
			}

			bool deferredForce = false;
			if (asyncItemTx_.ConsumeDeferredHeroSave(deferredForce)) {
				shouldFlushDeferredSave = true;
				if (deferredForce) {
					shouldFlushDeferredForce = true;
				}
			}
			break;
		}

		default:
			break;
		}
	}

	bool canFlushDeferredSave = allowDeferredSaveFlush
	    && shouldFlushDeferredSave
	    && !inGameDisconnectPending_
	    && activeGameId_ != 0
	    && !asyncItemTx_.IsInFlight();
	if (canFlushDeferredSave && MyPlayer != nullptr && !MyPlayer->HoldItem.isEmpty()) {
		// BUG-CR-21 blocks pfile_update while HoldItem is non-empty. Preserve the deferred
		// save flag so death/pickup saves are NOT lost and flush as soon as HoldItem settles.
		asyncItemTx_.MarkDeferredHeroSave(shouldFlushDeferredForce);
		canFlushDeferredSave = false;
	}
	lock.unlock();

	if (canFlushDeferredSave) {
		pfile_update(shouldFlushDeferredForce);
	}
}

bool RealmClient::SendKeepalivePing()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();
	if (!IsConnected() || !IsAuthenticated()) {
		if (activeGameId_ != 0)
			MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
		return false;
	}
	if (pingInFlight_.load(std::memory_order_acquire)) {
		return true;
	}

	const auto now = std::chrono::steady_clock::now();
	lastPingPollTime_ = now;
	hasPingPollTime_ = true;

	AsyncRpcMeta meta {};
	meta.kind = AsyncReplyKind::Ping;
	meta.useLegacyPing = useLegacyPingPayload_;

	std::string err;
	pingInFlight_.store(true, std::memory_order_release);
	bool queued = false;
	if (!useLegacyPingPayload_) {
		// Server S-28 (0.7w+): 4-byte little-endian uint32_t reportedPingMs (0xFFFF before first RTT sample)
		const uint32_t reportedPingMs = hasPingSample_ ? std::min<uint32_t>(smoothedPingMs_, 9999U) : 0xFFFFU;
		queued = EnqueueAsyncRpc(realm::RealmOpcode::OP_PING, &reportedPingMs, sizeof(reportedPingMs), meta, err);
	} else {
		realm::PingPongPayload req {};
		req.clientTimestampMs = static_cast<uint64_t>(SDL_GetTicks());
		req.serverTimestampMs = 0;
		queued = EnqueueAsyncRpc(realm::RealmOpcode::OP_PING, &req, sizeof(req), meta, err);
	}

	if (!queued) {
		pingInFlight_.store(false, std::memory_order_release);
		RealmTraceLog("[KEEPALIVE] Failed to enqueue OP_PING activeGameId=%llu err='%s'",
		    static_cast<unsigned long long>(activeGameId_), err.c_str());
		if (activeGameId_ != 0) {
			MarkInGameDisconnected(
			    err.empty() ? "Connection to the Realm server was lost (keepalive failed)." : err,
			    hasResumeToken_);
		}
		return false;
	}
	return true;
}

void RealmClient::TickKeepalive()
{
	if (!gbIsClosedRealm)
		return;

	// Always drain completed async replies (including Lobby & In-Game OP_PONG samples).
	PumpAsyncRealmReplies();

	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		SyncWorkerDisconnectStateLocked();
		if (inGameDisconnectPending_)
			return;
		if (activeGameId_ != 0 && (!IsConnected() || !IsAuthenticated())) {
			MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
			return;
		}
		if (!IsConnected() || !IsAuthenticated())
			return;
		if (pingInFlight_.load(std::memory_order_acquire))
			return;

		const auto now = std::chrono::steady_clock::now();
		if (hasPingPollTime_) {
			const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPingPollTime_).count();
			if (elapsedMs < 5000)
				return;
		}
	}

	SendKeepalivePing();
}

std::optional<uint32_t> RealmClient::GetPingMs() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (!IsConnected() || !IsAuthenticated() || !hasPingSample_)
		return std::nullopt;
	return smoothedPingMs_;
}

void RealmClient::MarkInGameDisconnected(const std::string &reason, bool allowOneShotExitSave)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	CloseAndResetConnection();
	asyncItemTx_.OnDisconnect();
	asyncHeroSaveCoalescer_.Reset();
	asyncItemRpcLockedAtomic_.store(false, std::memory_order_release);
	asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		relayIncomingQueue_.clear();
		relayPeersQueue_.clear();
		latestPeersState_ = {};
		hasLatestPeersState_ = false;
		workerDisconnectSignaled_ = false;
		workerDisconnectAllowOneShot_ = false;
		workerDisconnectWipeResume_ = false;
		workerDisconnectReason_.clear();
	}
	if (!inGameDisconnectPending_) {
		inGameDisconnectPending_ = true;
		allowOneShotExitSave_ = allowOneShotExitSave && hasResumeToken_;
		inGameDisconnectReason_ = reason.empty() ? "Connection to the Realm server was lost." : reason;
		oneShotExitSaveAttempted_ = false;
		RealmTraceLog("[DISCONNECT] Forced in-game disconnect marked activeGameId=%llu allowOneShotSave=%d reason='%s'",
		    static_cast<unsigned long long>(activeGameId_),
		    allowOneShotExitSave_ ? 1 : 0,
		    inGameDisconnectReason_.c_str());
	} else if (!allowOneShotExitSave) {
		allowOneShotExitSave_ = false;
	}
	inGameDisconnectPendingAtomic_.store(true, std::memory_order_release);
}

bool RealmClient::HasInGameDisconnectPending() const
{
	if (inGameDisconnectPendingAtomic_.load(std::memory_order_acquire))
		return true;
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return inGameDisconnectPending_;
}

void RealmClient::ConsumeInGameDisconnect(std::string &outReason, bool &outAllowOneShotExitSave)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();
	outReason = inGameDisconnectReason_;
	outAllowOneShotExitSave = allowOneShotExitSave_;
	inGameDisconnectPending_ = false;
	inGameDisconnectPendingAtomic_.store(false, std::memory_order_release);
	allowOneShotExitSave_ = false;
	inGameDisconnectReason_.clear();
}

void RealmClient::StagePostDisconnectExitSave(uint64_t charId, const PlayerPack &pack)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (charId == 0)
		charId = activeCharId_;
	if (charId == 0)
		return;
	stagedExitSaveCharId_ = charId;
	stagedExitSavePack_ = pack;
	hasStagedExitSave_ = true;
}

void RealmClient::StagePostDisconnectStashSave()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	hasStagedStashExitSave_ = true;
}

bool RealmClient::CanResumeSession() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return hasResumeToken_ && accountId_ != 0 && activeGameId_ == 0 && resumeFailures_ < 3;
}

bool RealmClient::TryResumeLobbySession(std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (activeGameId_ != 0) {
		outError = "Cannot resume Lobby session while an active game ID is set.";
		return false;
	}
	if (!EnsureAuthenticatedSession(outError)) {
		WipeResumeToken();
		return false;
	}
	return true;
}

std::string RealmClient::GetLastDisconnectError() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return lastDisconnectError_;
}

std::string RealmClient::GetLastHeroCreateError() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return lastHeroCreateError_;
}

bool RealmClient::TryOneShotLobbyExitSave(uint32_t saveNum, std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	outError.clear();
	if (oneShotExitSaveAttempted_) {
		outError = "One-shot post-disconnect exit save was already attempted.";
		return false;
	}
	oneShotExitSaveAttempted_ = true;

	const bool hasPackToSave = hasStagedExitSave_ && stagedExitSaveCharId_ != 0;
	const bool hasStashToSave = hasStagedStashExitSave_;
	const uint64_t charIdToSave = stagedExitSaveCharId_;
	const PlayerPack packToSave = stagedExitSavePack_;
	hasStagedExitSave_ = false;
	hasStagedStashExitSave_ = false;
	stagedExitSaveCharId_ = 0;
	stagedExitSavePack_ = {};

	// Must be in Lobby (activeGameId_ == 0) before attempting OP_AUTH_RESUME_REQ.
	if (activeGameId_ != 0) {
		outError = "Cannot run Lobby exit save while an active game ID is still set.";
		return false;
	}
	if (!hasResumeToken_ || accountId_ == 0) {
		outError = "No resumable Realm session token available.";
		return false;
	}

	// Exactly ONE Lobby resume attempt (no retry loop).
	if (!EnsureAuthenticatedSession(outError)) {
		return false;
	}
	if (!hasPackToSave && !hasStashToSave) {
		return false;
	}

	// Exactly ONE OP_HERO_SAVE_REQ attempt within the server's 10-second post-disconnect window.
	bool heroSaved = true;
	if (hasPackToSave) {
		heroSaved = SaveHero(charIdToSave, packToSave, outError);
		if (heroSaved) {
			CacheSlotHeroPack(saveNum, packToSave);
		}
	}

	// If a Stash-originated cursor item could not fit in Hero on disconnect, flush the restored Stash once
	// AFTER Hero save (preserving P1P3 ordering: Hero-without-item -> Stash-with-item).
	bool stashSaved = true;
	if (hasStashToSave && heroSaved) {
		stashSaved = SaveStashToRealm();
		if (stashSaved) {
			Stash.dirty = false;
		} else if (outError.empty()) {
			outError = "Failed to flush restored Stash item after disconnect.";
		}
	}

	return heroSaved && stashSaved;
}

void RealmClient::SetPendingLobbyNotice(const std::string &notice)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	pendingLobbyNotice_ = notice;
}

bool RealmClient::ConsumePendingLobbyNotice(std::string &outNotice)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (pendingLobbyNotice_.empty())
		return false;
	outNotice = std::move(pendingLobbyNotice_);
	pendingLobbyNotice_.clear();
	return true;
}

namespace {

std::string_view TrimAsciiView(std::string_view s)
{
	while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
		s.remove_prefix(1);
	while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
		s.remove_suffix(1);
	return s;
}

std::string ToLowerAsciiStr(std::string_view s)
{
	std::string out(s);
	for (char &c : out) {
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
	}
	return out;
}

std::string StripWhisperRolePrefix(std::string_view raw)
{
	std::string_view cur = TrimAsciiView(raw);
	while (!cur.empty() && cur.front() == '[') {
		const size_t closePos = cur.find(']');
		if (closePos == std::string_view::npos)
			break;
		const std::string tag = ToLowerAsciiStr(cur.substr(1, closePos - 1));
		if (tag == "admin" || tag == "gm" || tag == "mod") {
			cur = TrimAsciiView(cur.substr(closePos + 1));
			continue;
		}
		break;
	}
	return std::string(cur);
}

std::string ExtractIncomingWhisperSender(const realm::ChatMessageEntry &entry)
{
	std::string sender = StripWhisperRolePrefix(entry.senderName);
	if (!sender.empty())
		return sender;

	std::string_view text = entry.text;
	if (text.size() > 5 && text.substr(0, 5) == "From ") {
		const size_t colonPos = text.find(':', 5);
		if (colonPos != std::string_view::npos && colonPos > 5) {
			return StripWhisperRolePrefix(text.substr(5, colonPos - 5));
		}
	}
	return {};
}

} // namespace

uint64_t RealmClient::GetSharedChatWatermark() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return sharedChatWatermark_;
}

void RealmClient::AdvanceSharedChatWatermark(uint64_t messageId)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (messageId > sharedChatWatermark_)
		sharedChatWatermark_ = messageId;
}

std::string RealmClient::GetLastWhisperSender() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return lastWhisperSender_;
}

void RealmClient::SetLastWhisperSender(std::string_view sender)
{
	std::string clean = StripWhisperRolePrefix(sender);
	if (clean.empty())
		return;
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	lastWhisperSender_ = std::move(clean);
}

void RealmClient::ApplyPrivateInboxFeed(const realm::ChatChannelFeedResponsePayload &feed)
{
	const size_t msgCount = std::min<size_t>(feed.messageCount, realm::MaxChatHistoryBatch);
	bool playedWhisperCue = false;
	bool playedAnnouncementCue = false;

	for (size_t i = 0; i < msgCount; ++i) {
		const realm::ChatMessageEntry &entry = feed.messages[i];
		if (entry.messageId != 0) {
			std::lock_guard<std::recursive_mutex> lock(mutex_);
			if (entry.messageId <= sharedChatWatermark_)
				continue;
			sharedChatWatermark_ = entry.messageId;
		}

		std::string text(entry.text);
		if (text.empty())
			continue;

		if ((entry.flags & realm::CHAT_FLAG_WHISPER) != 0) {
			const bool isIncoming = (text.rfind("From ", 0) == 0);
			if (isIncoming) {
				const std::string sender = ExtractIncomingWhisperSender(entry);
				if (!sender.empty()) {
					SetLastWhisperSender(sender);
				}
				if (!playedWhisperCue) {
					PlaySFX(IS_TITLEMOV);
					playedWhisperCue = true;
				}
			}
			EventPlrMsg(text, UiFlags::ColorPurple);
			{
				std::lock_guard<std::recursive_mutex> lock(mutex_);
				inGameSessionInbox_.Push(entry);
			}
		} else if ((entry.flags & realm::CHAT_FLAG_ANNOUNCEMENT) != 0) {
			const std::string display = (text[0] == '[') ? text : ("[System] " + text);
			EventPlrMsg(display, UiFlags::ColorOrange);
			if (!playedAnnouncementCue) {
				PlaySFX(IS_TITLSLCT);
				playedAnnouncementCue = true;
			}
			{
				std::lock_guard<std::recursive_mutex> lock(mutex_);
				inGameSessionInbox_.Push(entry);
			}
		} else if ((entry.flags & realm::CHAT_FLAG_SYSTEM) != 0 || (entry.flags & realm::CHAT_FLAG_WELCOME) != 0) {
			EventPlrMsg(text, UiFlags::ColorGold);
			{
				std::lock_guard<std::recursive_mutex> lock(mutex_);
				inGameSessionInbox_.Push(entry);
			}
		}
	}

	if (feed.latestMessageId != 0) {
		AdvanceSharedChatWatermark(feed.latestMessageId);
	}
}

std::vector<realm::ChatMessageEntry> RealmClient::DrainInGameSessionInbox()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return inGameSessionInbox_.Drain();
}

void RealmClient::ClearInGameSessionInbox()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	inGameSessionInbox_.Clear();
}

void RealmClient::NotifyInGameSaveRejected(uint16_t statusCode)
{
	if (statusCode == 0 || !gbIsClosedRealm || !gbRunGame || MyPlayer == nullptr
	    || activeGameId_ == 0 || inGameDisconnectPending_) {
		return;
	}
	const uint64_t nowMs = static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::milliseconds>(
	        std::chrono::steady_clock::now().time_since_epoch())
	        .count());
	constexpr uint64_t kSaveRejectWarnThrottleMs = 15000ULL;
	if (lastSaveRejectWarnMs_ != 0 && nowMs >= lastSaveRejectWarnMs_
	    && (nowMs - lastSaveRejectWarnMs_) < kSaveRejectWarnThrottleMs) {
		return;
	}
	lastSaveRejectWarnMs_ = nowMs;
	const std::string warning = fmt::format(
	    "WARNING: Server rejected character save (code {}) - exit to Lobby to avoid losing progress.",
	    static_cast<unsigned>(statusCode));
	EventPlrMsg(warning, UiFlags::ColorRed);
}

bool RealmClient::PollInGamePrivateInboxNow()
{
	if (!gbIsClosedRealm)
		return false;

	realm::ChatChannelFeedResponsePayload feed {};
	std::string err;
	uint64_t afterId = 0;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (!IsConnected() || !IsAuthenticated())
			return false;
		afterId = sharedChatWatermark_;
		lastInGameInboxPollTime_ = std::chrono::steady_clock::now();
		hasInGameInboxPollTime_ = true;
	}

	if (!PollChatMessages(realm::CHAT_CHANNEL_PRIVATE_INBOX_ONLY, afterId, feed, err)) {
		return false;
	}

	ApplyPrivateInboxFeed(feed);
	return true;
}

void RealmClient::TickInGamePrivateInbox()
{
	if (!gbIsClosedRealm || !IsConnected() || !IsAuthenticated() || HasInGameDisconnectPending())
		return;
	if (inboxPollInFlight_.load(std::memory_order_acquire))
		return;

	uint64_t afterId = 0;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		SyncWorkerDisconnectStateLocked();
		if (inGameDisconnectPending_ || !IsConnected() || !IsAuthenticated())
			return;
		const auto now = std::chrono::steady_clock::now();
		if (hasInGameInboxPollTime_) {
			const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastInGameInboxPollTime_).count();
			if (elapsedMs < 2000)
				return;
		}
		afterId = sharedChatWatermark_;
		lastInGameInboxPollTime_ = now;
		hasInGameInboxPollTime_ = true;
	}

	realm::ChatPollRequestPayload req {};
	req.afterMessageId = afterId;
	req.channelId = realm::CHAT_CHANNEL_PRIVATE_INBOX_ONLY;

	AsyncRpcMeta meta {};
	meta.kind = AsyncReplyKind::PrivateInboxPoll;
	std::string err;
	inboxPollInFlight_.store(true, std::memory_order_release);
	if (!EnqueueAsyncRpc(realm::RealmOpcode::OP_CHAT_POLL_REQ, &req, sizeof(req), meta, err)) {
		inboxPollInFlight_.store(false, std::memory_order_release);
	}
}

bool RealmClient::HandleInGameRealmChatCommand(std::string_view rawInput)
{
	if (!gbIsClosedRealm)
		return false;

	const std::string_view trimmed = TrimAsciiView(rawInput);
	if (trimmed.empty() || trimmed.front() != '/')
		return false;

	const size_t firstSpace = trimmed.find(' ');
	const std::string cmd = ToLowerAsciiStr(
	    firstSpace == std::string_view::npos ? trimmed : trimmed.substr(0, firstSpace));
	const std::string_view rest = (firstSpace == std::string_view::npos)
	    ? std::string_view {}
	    : TrimAsciiView(trimmed.substr(firstSpace + 1));

	std::string wireCmd;
	if (cmd == "/w" || cmd == "/whisper" || cmd == "/msg" || cmd == "/m") {
		bool validWhisper = false;
		if (!rest.empty() && rest.front() == '"') {
			const size_t closeQuote = rest.find('"', 1);
			if (closeQuote != std::string_view::npos && closeQuote > 1) {
				const std::string_view msgPart = TrimAsciiView(rest.substr(closeQuote + 1));
				validWhisper = !msgPart.empty();
			}
		} else {
			const size_t targetEnd = rest.find(' ');
			const std::string_view msgPart = (targetEnd == std::string_view::npos)
			    ? std::string_view {}
			    : TrimAsciiView(rest.substr(targetEnd + 1));
			validWhisper = (!rest.empty() && targetEnd != std::string_view::npos && !msgPart.empty());
		}
		if (!validWhisper) {
			EventPlrMsg("Usage: /w <player> <message> (use quotes for spaced names)", UiFlags::ColorGold);
			return true;
		}
		wireCmd = std::string(trimmed);
	} else if (cmd == "/r" || cmd == "/reply") {
		if (rest.empty()) {
			EventPlrMsg("Usage: /r <message>", UiFlags::ColorGold);
			return true;
		}
		const std::string replyTarget = GetLastWhisperSender();
		if (replyTarget.empty()) {
			EventPlrMsg("No one has whispered you yet.", UiFlags::ColorGold);
			return true;
		}
		if (replyTarget.find(' ') != std::string::npos) {
			wireCmd = "/w \"" + replyTarget + "\" " + std::string(rest);
		} else {
			wireCmd = "/w " + replyTarget + " " + std::string(rest);
		}
	} else if (cmd == "/who" || cmd == "/ver" || cmd == "/version"
	    || cmd == "/ignore" || cmd == "/unignore" || cmd == "/ignorelist" || cmd == "/ignores") {
		wireCmd = std::string(trimmed);
#ifdef DX_DEV_CHEATS
	} else if (cmd == "/dev") {
		wireCmd = std::string(trimmed);
#endif
	} else {
		return false;
	}

	if (wireCmd.size() >= realm::MaxChatMessageLength)
		wireCmd.resize(realm::MaxChatMessageLength - 1U);

	realm::ChatSendResponsePayload resp {};
	std::string err;
	if (!SendChatMessage(realm::CHAT_CHANNEL_PRIVATE_INBOX_ONLY, wireCmd, resp, err)) {
		if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_CHAT_RATE_LIMITED)) {
			EventPlrMsg("You are sending messages too quickly. Please wait a moment.", UiFlags::ColorRed);
		} else {
			EventPlrMsg(err.empty() ? "Failed to send Realm message." : err, UiFlags::ColorRed);
		}
		return true;
	}

	PollInGamePrivateInboxNow();
	return true;
}

bool RealmClient::IsForwardableInGameRealmSlashCommand(std::string_view rawInput)
{
	const std::string_view trimmed = TrimAsciiView(rawInput);
	if (trimmed.empty() || trimmed.front() != '/')
		return false;

	const size_t firstSpace = trimmed.find(' ');
	const std::string cmd = ToLowerAsciiStr(
	    firstSpace == std::string_view::npos ? trimmed : trimmed.substr(0, firstSpace));

	if (cmd == "/w" || cmd == "/whisper" || cmd == "/msg" || cmd == "/m"
	    || cmd == "/r" || cmd == "/reply" || cmd == "/who"
	    || cmd == "/ver" || cmd == "/version"
	    || cmd == "/ignore" || cmd == "/unignore" || cmd == "/ignorelist" || cmd == "/ignores") {
		return true;
	}
#ifdef DX_DEV_CHEATS
	if (cmd == "/dev")
		return true;
#endif
	return false;
}

bool RealmClient::RegisterAccount(const std::string &username, const std::string &password, std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (authInFlight_) {
		outError = "An authentication request is already in progress.";
		return false;
	}
	ScopedBoolFlag authGuard(authInFlight_);

	if (!OpenAndAttestSocket(outError))
		return false;

	realm::AuthCredentialsRequestPayload req {};
	std::snprintf(req.username, sizeof(req.username), "%s", username.c_str());
	std::snprintf(req.password, sizeof(req.password), "%s", password.c_str());

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	const bool sentOk = SendAndReceive(realm::RealmOpcode::OP_AUTH_REGISTER_REQ, &req, sizeof(req), hdr, payload, outError);
	sodium_memzero(&req, sizeof(req));
	if (!sentOk) {
		CloseAndResetConnection();
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_AUTH_RESULT
	    || payload.size() < sizeof(realm::AuthResultPayload)) {
		outError = "Unexpected registration response from server.";
		CloseAndResetConnection();
		return false;
	}

	realm::AuthResultPayload resp {};
	ScopedSodiumZero respGuard(&resp, sizeof(resp));
	std::memcpy(&resp, payload.data(), sizeof(resp));
	resp.message[sizeof(resp.message) - 1] = '\0';
	const auto st = static_cast<realm::RealmStatus>(resp.statusCode);
	if (st != realm::RealmStatus::OK) {
		outError = realm::FormatClientStatusError(st, PROJECT_VERSION, resp.message);
		CloseAndResetConnection();
		return false;
	}
	if (IsAllZeroBytes(resp.sessionToken, sizeof(resp.sessionToken))) {
		outError = "Realm server returned an invalid session token.";
		CloseAndResetConnection();
		return false;
	}

	accountId_ = resp.accountId;
	sodium_memzero(sessionToken_, sizeof(sessionToken_));
	std::memcpy(sessionToken_, resp.sessionToken, sizeof(sessionToken_));
	username_ = username;
	hasResumeToken_ = true;
	hasResumeTokenAtomic_.store(true, std::memory_order_release);
	resumeFailures_ = 0;
	lastDisconnectError_.clear();
	sharedChatWatermark_ = 0;
	lastWhisperSender_.clear();
	inGameSessionInbox_.Clear();
	hasInGameInboxPollTime_ = false;
	ResetLobbyClearedChatState();
	authenticated_.store(true, std::memory_order_release);
	return true;
}

bool RealmClient::LoginAccount(const std::string &username, const std::string &password, std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (authInFlight_) {
		outError = "An authentication request is already in progress.";
		return false;
	}
	ScopedBoolFlag authGuard(authInFlight_);

	if (!OpenAndAttestSocket(outError))
		return false;

	realm::AuthCredentialsRequestPayload req {};
	std::snprintf(req.username, sizeof(req.username), "%s", username.c_str());
	std::snprintf(req.password, sizeof(req.password), "%s", password.c_str());

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	const bool sentOk = SendAndReceive(realm::RealmOpcode::OP_AUTH_LOGIN_REQ, &req, sizeof(req), hdr, payload, outError);
	sodium_memzero(&req, sizeof(req));
	if (!sentOk) {
		CloseAndResetConnection();
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_AUTH_RESULT
	    || payload.size() < sizeof(realm::AuthResultPayload)) {
		outError = "Unexpected login response from server.";
		CloseAndResetConnection();
		return false;
	}

	realm::AuthResultPayload resp {};
	ScopedSodiumZero respGuard(&resp, sizeof(resp));
	std::memcpy(&resp, payload.data(), sizeof(resp));
	resp.message[sizeof(resp.message) - 1] = '\0';
	const auto st = static_cast<realm::RealmStatus>(resp.statusCode);
	if (st != realm::RealmStatus::OK) {
		outError = realm::FormatClientStatusError(st, PROJECT_VERSION, resp.message);
		CloseAndResetConnection();
		return false;
	}
	if (IsAllZeroBytes(resp.sessionToken, sizeof(resp.sessionToken))) {
		outError = "Realm server returned an invalid session token.";
		CloseAndResetConnection();
		return false;
	}

	accountId_ = resp.accountId;
	sodium_memzero(sessionToken_, sizeof(sessionToken_));
	std::memcpy(sessionToken_, resp.sessionToken, sizeof(sessionToken_));
	username_ = username;
	hasResumeToken_ = true;
	hasResumeTokenAtomic_.store(true, std::memory_order_release);
	resumeFailures_ = 0;
	lastDisconnectError_.clear();
	sharedChatWatermark_ = 0;
	lastWhisperSender_.clear();
	inGameSessionInbox_.Clear();
	hasInGameInboxPollTime_ = false;
	ResetLobbyClearedChatState();
	authenticated_.store(true, std::memory_order_release);
	return true;
}

bool RealmClient::ListHeroes(std::vector<realm::HeroSummaryInfo> &outHeroes, std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	outHeroes.clear();
	if (!EnsureAuthenticatedSession(outError))
		return false;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_HERO_LIST_REQ, nullptr, 0, hdr, payload, outError))
		return false;

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_HERO_LIST_RESP
	    || payload.size() < sizeof(realm::HeroListResponsePayload)) {
		outError = "Invalid hero list response.";
		return false;
	}

	realm::HeroListResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
		return false;
	}

	const std::size_t count = std::min<std::size_t>(resp.heroCount, realm::MaxHeroesPerAccount);
	for (std::size_t i = 0; i < count; ++i) {
		outHeroes.push_back(resp.heroes[i]);
		if (i < slotHeroSummaries_.size())
			slotHeroSummaries_[i] = resp.heroes[i];
	}
	return true;
}

bool RealmClient::CreateHero(
    const std::string &heroName,
    uint8_t heroClass,
    realm::HeroSummaryInfo &outSummary,
    PlayerPack &outPack,
    std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	lastHeroCreateError_.clear();
	if (!EnsureAuthenticatedSession(outError)) {
		lastHeroCreateError_ = outError;
		return false;
	}

	realm::HeroCreateRequestPayload req {};
	std::snprintf(req.name, sizeof(req.name), "%s", heroName.c_str());
	req.heroClass = heroClass;
	req.bIsHellfire = 1;
	req.reserved = 0;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_HERO_CREATE_REQ, &req, sizeof(req), hdr, payload, outError)) {
		lastHeroCreateError_ = outError;
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_HERO_CREATE_RESP
	    || payload.size() < sizeof(realm::HeroCreateResponsePayload)) {
		outError = "Invalid hero create response.";
		lastHeroCreateError_ = outError;
		return false;
	}

	realm::HeroCreateResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
		lastHeroCreateError_ = outError;
		return false;
	}

	outSummary = resp.summary;
	ConvertRealmPackToClientPack(resp.pack, outPack);
	activeCharId_ = resp.summary.charId;
	return true;
}

bool RealmClient::DeleteHero(uint64_t charId, std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	WaitForPendingAsyncHeroSave();
	if (!EnsureAuthenticatedSession(outError))
		return false;

	realm::HeroDeleteRequestPayload req {};
	req.charId = charId;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_HERO_DELETE_REQ, &req, sizeof(req), hdr, payload, outError))
		return false;

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_HERO_DELETE_RESP
	    || payload.size() < sizeof(realm::HeroDeleteResponsePayload)) {
		outError = "Invalid hero delete response.";
		return false;
	}

	realm::HeroDeleteResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
		return false;
	}
	return true;
}

bool RealmClient::LoadHero(uint64_t charId, PlayerPack &outPack, std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	RealmTraceLog("[3a] LoadHero start: charId=%llu", static_cast<unsigned long long>(charId));
	if (!EnsureAuthenticatedSession(outError)) {
		RealmTraceLog("[3a] LoadHero EnsureAuthenticatedSession failed: %s", outError.c_str());
		return false;
	}

	realm::HeroLoadRequestPayload req {};
	req.charId = charId;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_HERO_LOAD_REQ, &req, sizeof(req), hdr, payload, outError)) {
		RealmTraceLog("[3a] LoadHero SendAndReceive failed: %s", outError.c_str());
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_HERO_LOAD_RESP
	    || payload.size() < sizeof(realm::HeroLoadResponsePayload)) {
		outError = "Invalid hero load response.";
		RealmTraceLog("[3a] LoadHero invalid response opcode=0x%04X size=%zu",
		    static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	realm::HeroLoadResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
		RealmTraceLog("[3a] LoadHero status error=%u (%s)",
		    static_cast<unsigned>(resp.statusCode), outError.c_str());
		return false;
	}

	activeCharId_ = resp.charId;
	ConvertRealmPackToClientPack(resp.pack, outPack);
	for (std::size_t i = 0; i < slotCharIds_.size(); ++i) {
		if (slotCharIds_[i] == resp.charId) {
			slotHeroPacks_[i] = outPack;
			slotHasCachedPack_[i] = true;
		}
	}
	RealmTraceLog("[3a] LoadHero OK: charId=%llu name='%s' class=%d lvl=%d hp=%d/%d",
	    static_cast<unsigned long long>(resp.charId), outPack.pName,
	    static_cast<int>(outPack.pClass), static_cast<int>(outPack.pLevel),
	    static_cast<int>(outPack.pHPBase >> 6), static_cast<int>(outPack.pMaxHPBase >> 6));
	return true;
}

bool RealmClient::IsAsyncHeroSaveInFlight() const
{
	return asyncHeroSaveInFlight_.load(std::memory_order_acquire);
}

void RealmClient::WaitForPendingAsyncHeroSave()
{
	if (!asyncHeroSaveInFlight_.load(std::memory_order_acquire))
		return;

	{
		std::unique_lock<std::mutex> netLock(netMutex_);
		netCv_.wait_for(netLock, std::chrono::seconds(8), [&]() {
			return !asyncHeroSaveInFlight_.load(std::memory_order_acquire)
			    || !connected_.load(std::memory_order_acquire)
			    || workerStopRequested_;
		});
	}
	PumpAsyncRealmReplies(/*allowDeferredSaveFlush=*/false);
}

bool RealmClient::SaveHeroAsync(uint64_t charId, const PlayerPack &pack)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();
	for (std::size_t i = 0; i < slotCharIds_.size(); ++i) {
		if (slotCharIds_[i] == charId) {
			slotHeroPacks_[i] = pack;
			slotHasCachedPack_[i] = true;
		}
	}
	if (charId == 0 || activeGameId_ == 0 || inGameDisconnectPending_)
		return false;
	if (!IsConnected() || !IsAuthenticated()) {
		MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
		return false;
	}
	if (asyncItemTx_.IsInFlight()) {
		asyncItemTx_.MarkDeferredHeroSave(/*forceSave=*/false);
		asyncHeroSaveCoalescer_.MarkPending();
		return true;
	}
	const uint32_t nowMs = SDL_GetTicks();
	if (!asyncHeroSaveCoalescer_.TryRequestSend(
	        nowMs,
	        asyncHeroSaveInFlight_.load(std::memory_order_acquire),
	        asyncItemTx_.IsInFlight(),
	        /*holdItemBlocked=*/false)) {
		return true;
	}

	realm::HeroSaveRequestPayload req {};
	req.charId = charId;
	ConvertClientPackToRealmPack(pack, req.pack);

	AsyncRpcMeta meta {};
	meta.kind = AsyncReplyKind::HeroSave;
	meta.charId = charId;
	meta.savePack = pack;
	meta.hasSavePack = true;

	std::string err;
	asyncHeroSaveInFlight_.store(true, std::memory_order_release);
	if (!EnqueueAsyncRpc(realm::RealmOpcode::OP_HERO_SAVE_REQ, &req, sizeof(req), meta, err)) {
		asyncHeroSaveInFlight_.store(false, std::memory_order_release);
		asyncHeroSaveCoalescer_.MarkPending();
		RealmTraceLog("[SAVE_ASYNC] Enqueue failed charId=%llu err='%s'",
		    static_cast<unsigned long long>(charId), err.c_str());
		return false;
	}
	return true;
}

bool RealmClient::SaveHero(uint64_t charId, const PlayerPack &pack, std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	asyncHeroSaveCoalescer_.ClearPending();
	WaitForPendingAsyncHeroSave();
	asyncHeroSaveCoalescer_.MarkSent(SDL_GetTicks());
	for (std::size_t i = 0; i < slotCharIds_.size(); ++i) {
		if (slotCharIds_[i] == charId) {
			slotHeroPacks_[i] = pack;
			slotHasCachedPack_[i] = true;
		}
	}
	if (!EnsureAuthenticatedSession(outError)) {
		RealmTraceLog("[SAVE] trigger currlevel=%d xp=%u gold=%u activeGameId=%llu status=65534 err='%s'",
		    static_cast<int>(currlevel), static_cast<unsigned>(pack.pExperience),
		    static_cast<unsigned>(pack.pGold > 0 ? pack.pGold : 0),
		    static_cast<unsigned long long>(activeGameId_), outError.c_str());
		return false;
	}

	realm::HeroSaveRequestPayload req {};
	req.charId = charId;
	ConvertClientPackToRealmPack(pack, req.pack);

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_HERO_SAVE_REQ, &req, sizeof(req), hdr, payload, outError)) {
		RealmTraceLog("[SAVE] trigger currlevel=%d xp=%u gold=%u activeGameId=%llu status=65535 rxOp=0x%04X err='%s'",
		    static_cast<int>(currlevel), static_cast<unsigned>(req.pack.pExperience),
		    static_cast<unsigned>(req.pack.pGold > 0 ? req.pack.pGold : 0),
		    static_cast<unsigned long long>(activeGameId_), static_cast<unsigned>(hdr.opcode), outError.c_str());
		if (static_cast<realm::RealmOpcode>(hdr.opcode) == realm::RealmOpcode::OP_ERROR_RESPONSE
		    && payload.size() >= sizeof(realm::ErrorResponsePayload)) {
			realm::ErrorResponsePayload errResp {};
			std::memcpy(&errResp, payload.data(), sizeof(errResp));
			if (errResp.statusCode != 0) {
				NotifyInGameSaveRejected(errResp.statusCode);
			}
		}
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_HERO_SAVE_RESP
	    || payload.size() < sizeof(realm::HeroSaveResponsePayload)) {
		outError = "Invalid hero save response.";
		RealmTraceLog("[SAVE] trigger currlevel=%d xp=%u gold=%u activeGameId=%llu status=65533 rxOp=0x%04X len=%zu",
		    static_cast<int>(currlevel), static_cast<unsigned>(req.pack.pExperience),
		    static_cast<unsigned>(req.pack.pGold > 0 ? req.pack.pGold : 0),
		    static_cast<unsigned long long>(activeGameId_), static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	realm::HeroSaveResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	RealmTraceLog("[SAVE] trigger currlevel=%d xp=%u gold=%u activeGameId=%llu status=%u",
	    static_cast<int>(currlevel), static_cast<unsigned>(req.pack.pExperience),
	    static_cast<unsigned>(req.pack.pGold > 0 ? req.pack.pGold : 0),
	    static_cast<unsigned long long>(activeGameId_), static_cast<unsigned>(resp.statusCode));
	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
		RealmTraceLog("[SAVE_HERO] REJECTED charId=%llu pGold=%d _pNumInv=%d status=%u (%s)",
		    static_cast<unsigned long long>(charId), static_cast<int>(req.pack.pGold),
		    static_cast<int>(req.pack._pNumInv), static_cast<unsigned>(resp.statusCode), outError.c_str());
		Log("Closed Realm SaveHero status={}: {}", resp.statusCode, outError);
		NotifyInGameSaveRejected(resp.statusCode);
		return false;
	}
	lastSaveRejectWarnMs_ = 0;
	return true;
}

bool RealmClient::LoadStashFromRealm()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	RealmTraceLog("[3b] LoadStashFromRealm start");
	// NH-5: Always clear RAM stash on entry so network/auth failure can never leave a prior session's stash lingering.
	Stash = StashStruct {};
	Stash.gold = 0;
	Stash.SetPage(0);
	Stash.dirty = false;

	std::string err;
	if (!EnsureAuthenticatedSession(err)) {
		RealmTraceLog("[3b] LoadStashFromRealm EnsureAuthenticatedSession failed: %s", err.c_str());
		return false;
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_STASH_LOAD_REQ, nullptr, 0, hdr, payload, err)) {
		RealmTraceLog("[3b] LoadStashFromRealm SendAndReceive failed: %s", err.c_str());
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_STASH_LOAD_RESP
	    || payload.size() < sizeof(realm::StashDataHeader)) {
		RealmTraceLog("[3b] LoadStashFromRealm invalid response opcode=0x%04X size=%zu",
		    static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	Stash = StashStruct {};
	realm::StashDataHeader respHdr {};
	std::memcpy(&respHdr, payload.data(), sizeof(respHdr));
	if (static_cast<realm::RealmStatus>(respHdr.statusCode) != realm::RealmStatus::OK)
		return false;

	Stash.gold = 0;
	Stash.SetPage(0);

	std::size_t offset = sizeof(realm::StashDataHeader);
	int runningGoldTotal = 0;
	const uint16_t maxItems = std::min<uint16_t>(respHdr.itemCount, static_cast<uint16_t>(realm::MaxStashItems));
	std::vector<Item> decodedItems;
	decodedItems.reserve(maxItems);

	Player fallbackPlayer {};
	const Player &refPlayer = MyPlayer != nullptr ? *MyPlayer : (!Players.empty() ? Players[0] : fallbackPlayer);

	for (uint16_t i = 0; i < maxItems; ++i) {
		if (offset + sizeof(realm::PkItemStruct) > payload.size())
			break;
		realm::PkItemStruct wireItem {};
		std::memcpy(&wireItem, payload.data() + offset, sizeof(wireItem));
		offset += sizeof(wireItem);

		ItemPack pk {};
		CopyRealmToItemPack(wireItem, pk);
		Item decoded {};
		UnPackItem(pk, refPlayer, decoded, true);
		if (decoded.isEmpty())
			continue;
		decoded._iStatFlag = (!Players.empty() && MyPlayerId < Players.size()) ? Players[MyPlayerId].CanUseItem(decoded) : true;

		if (decoded._itype == ItemType::Gold) {
			decoded._ivalue = std::clamp(decoded._ivalue, 1, 5000);
			if (runningGoldTotal + decoded._ivalue > 300000) {
				const int allowed = 300000 - runningGoldTotal;
				if (allowed <= 0)
					continue;
				decoded._ivalue = allowed;
			}
			runningGoldTotal += decoded._ivalue;
			SetPlrHandGoldCurs(decoded);
		}
		decodedItems.push_back(decoded);
	}

	// CLI-BLK-03: Sort decoded items by (height * width) descending (tie-break by height descending)
	// before greedy 10x10 placement, and auto-allocate overflow pages (1..N) so NO valid server item is ever dropped.
	std::stable_sort(decodedItems.begin(), decodedItems.end(), [](const Item &a, const Item &b) {
		const Size sa = GetInventorySize(a);
		const Size sb = GetInventorySize(b);
		const int areaA = sa.width * sa.height;
		const int areaB = sb.width * sb.height;
		if (areaA != areaB)
			return areaA > areaB;
		return sa.height > sb.height;
	});

	unsigned highestPageUsed = 0;
	unsigned overflowItemCount = 0;
	for (Item &decoded : decodedItems) {
		const Size itemSize = GetInventorySize(decoded);
		if (itemSize.width < 1 || itemSize.width > 10 || itemSize.height < 1 || itemSize.height > 10) {
			RealmClientLog("ERROR", "STASH_LOAD",
			    "Impossible stash item dimension %dx%d (idx=%d seed=%u); cannot place in 10x10 grid",
			    itemSize.width, itemSize.height, static_cast<int>(decoded.IDidx), decoded._iSeed);
			continue;
		}

		bool placed = false;
		for (unsigned page = 0; !placed; ++page) {
			auto &grid = Stash.stashGrids[page];
			for (int gy = 0; gy <= 10 - itemSize.height && !placed; ++gy) {
				for (int gx = 0; gx <= 10 - itemSize.width && !placed; ++gx) {
					bool freeSpace = true;
					for (int dy = 0; dy < itemSize.height && freeSpace; ++dy) {
						for (int dx = 0; dx < itemSize.width; ++dx) {
							if (grid[gx + dx][gy + dy] != 0) {
								freeSpace = false;
								break;
							}
						}
					}
					if (!freeSpace)
						continue;

					decoded.position = Point { gx, gy + itemSize.height - 1 };
					Stash.stashList.push_back(decoded);
					const auto cellVal = static_cast<uint16_t>(Stash.stashList.size());
					for (int dy = 0; dy < itemSize.height; ++dy) {
						for (int dx = 0; dx < itemSize.width; ++dx) {
							grid[gx + dx][gy + dy] = cellVal;
						}
					}
					if (page > 0) {
						++overflowItemCount;
						if (page > highestPageUsed)
							highestPageUsed = page;
					}
					placed = true;
				}
			}
		}
	}
	if (overflowItemCount > 0) {
		RealmClientLog("WARN", "STASH_LOAD",
		    "Placed %u stash item(s) onto overflow page(s) 1..%u to prevent silent item loss",
		    overflowItemCount, highestPageUsed);
	}
	Stash.dirty = false;
	return true;
}

bool RealmClient::SaveStashToRealm()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (asyncItemTx_.IsInFlight())
		return false;
	WaitForPendingAsyncHeroSave();
	std::string err;
	if (!EnsureAuthenticatedSession(err))
		return false;

	Stash.gold = 0;

	std::vector<realm::PkItemStruct> wireItems;
	int runningGoldTotal = 0;
	for (std::size_t idx = 0; idx < Stash.stashList.size() && wireItems.size() < realm::MaxStashItems; ++idx) {
		Item itemCopy = Stash.stashList[idx];
		if (itemCopy.isEmpty())
			continue;
		if (itemCopy._itype == ItemType::Gold) {
			itemCopy._ivalue = std::clamp(itemCopy._ivalue, 1, 5000);
			if (runningGoldTotal + itemCopy._ivalue > 300000) {
				const int allowed = 300000 - runningGoldTotal;
				if (allowed <= 0)
					continue;
				itemCopy._ivalue = allowed;
			}
			runningGoldTotal += itemCopy._ivalue;
			SetPlrHandGoldCurs(itemCopy);
		}
		ItemPack pk {};
		PackItem(pk, itemCopy, true);
		realm::PkItemStruct wire {};
		CopyItemPackToRealm(pk, wire);
		wireItems.push_back(wire);
	}

	realm::StashDataHeader reqHdr {};
	reqHdr.statusCode = 0;
	reqHdr.itemCount = static_cast<uint16_t>(wireItems.size());
	reqHdr.stashGold = 0;

	std::vector<uint8_t> reqBuf(sizeof(reqHdr) + wireItems.size() * sizeof(realm::PkItemStruct));
	std::memcpy(reqBuf.data(), &reqHdr, sizeof(reqHdr));
	if (!wireItems.empty())
		std::memcpy(reqBuf.data() + sizeof(reqHdr), wireItems.data(), wireItems.size() * sizeof(realm::PkItemStruct));

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_STASH_SAVE_REQ, reqBuf.data(), static_cast<uint32_t>(reqBuf.size()), hdr, payload, err))
		return false;

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_STASH_SAVE_RESP
	    || payload.size() < sizeof(realm::StashSaveResponsePayload))
		return false;

	realm::StashSaveResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	return static_cast<realm::RealmStatus>(resp.statusCode) == realm::RealmStatus::OK;
}

bool RealmClient::ListGames(
    std::vector<realm::GameLobbyInfo> &outGames,
    std::string &outError,
    const realm::GameListFilterRequestPayload *filter)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	outGames.clear();
	if (activeGameId_ != 0) {
		outError = "Game list is only available in the Lobby.";
		return false;
	}
	if (!EnsureAuthenticatedSession(outError))
		return false;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	const void *reqPtr = (filter != nullptr) ? static_cast<const void *>(filter) : nullptr;
	const uint32_t reqLen = (filter != nullptr) ? static_cast<uint32_t>(sizeof(realm::GameListFilterRequestPayload)) : 0U;
	if (!SendAndReceive(realm::RealmOpcode::OP_GAME_LIST_REQ, reqPtr, reqLen, hdr, payload, outError))
		return false;

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_GAME_LIST_RESP
	    || payload.size() != sizeof(realm::GameListResponsePayload)) {
		outError = "Invalid game list response.";
		return false;
	}

	realm::GameListResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
		return false;
	}

	const std::size_t count = std::min<std::size_t>(resp.gameCount, realm::MaxListedGames);
	for (std::size_t i = 0; i < count; ++i) {
		realm::GameLobbyInfo info = resp.games[i];
		info.gameName[sizeof(info.gameName) - 1] = '\0';
		outGames.push_back(info);
	}
	return true;
}

bool RealmClient::CreateGame(
    const std::string &gameName,
    const std::string &gamePassword,
    uint8_t difficulty,
    uint8_t tickRate,
    realm::GameCreateOrJoinResponsePayload &outResp,
    std::string &outError,
    uint8_t maxPlayers,
    uint8_t gameSpeed,
    uint8_t levelDiffEnabled,
    uint8_t levelDiffRange)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	WaitForPendingAsyncHeroSave();
	if (!oneShotExitSaveAttempted_ && (hasStagedExitSave_ || hasStagedStashExitSave_) && activeGameId_ == 0) {
		std::string exitSaveErr;
		TryOneShotLobbyExitSave(gSaveNumber, exitSaveErr);
	}
	if (!EnsureAuthenticatedSession(outError))
		return false;

	if (activeCharId_ == 0) {
		uint64_t resolvedCharId = GetSlotCharId(gSaveNumber);
		if (resolvedCharId == 0) {
			for (uint64_t slotId : slotCharIds_) {
				if (slotId != 0) {
					resolvedCharId = slotId;
					break;
				}
			}
		}
		activeCharId_ = resolvedCharId;
	}

	std::string cleanName = gameName;
	while (!cleanName.empty() && (cleanName.front() == ' ' || cleanName.front() == '\t' || cleanName.front() == '\r' || cleanName.front() == '\n'))
		cleanName.erase(cleanName.begin());
	while (!cleanName.empty() && (cleanName.back() == ' ' || cleanName.back() == '\t' || cleanName.back() == '\r' || cleanName.back() == '\n'))
		cleanName.pop_back();
	if (cleanName.size() > 28)
		cleanName.resize(28);

	const uint8_t clampedSpeed = (gameSpeed <= realm::GameSpeedMaxValid)
	    ? gameSpeed
	    : ((tickRate == realm::MinClosedRealmTickRate) ? realm::GameSpeedNormal : realm::GameSpeedFast);
	const uint8_t resolvedTickRate = (clampedSpeed == realm::GameSpeedFast)
	    ? realm::MaxClosedRealmTickRate
	    : realm::MinClosedRealmTickRate;

	realm::GameCreateRequestPayload req {};
	req.charId = activeCharId_;
	std::snprintf(req.gameName, sizeof(req.gameName), "%s", cleanName.c_str());
	std::snprintf(req.password, sizeof(req.password), "%s", gamePassword.c_str());
	req.difficulty = std::min<uint8_t>(difficulty, DIFF_TORMENT);
	req.maxPlayers = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(maxPlayers), 2, static_cast<int>(realm::MaxPlayersPerGame)));
	req.bIsHellfire = gbIsHellfire ? 1 : 0;
	req.tickRate = resolvedTickRate;
	req.gameSpeed = clampedSpeed;
	req.levelDiffEnabled = (levelDiffEnabled != 0) ? 1 : 0;
	req.levelDiffRange = (req.levelDiffEnabled != 0)
	    ? static_cast<uint8_t>(std::clamp<int>(static_cast<int>(levelDiffRange), 1, 49))
	    : 0;

	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		relayIncomingQueue_.clear();
		relayPeersQueue_.clear();
		latestPeersState_ = {};
		hasLatestPeersState_ = false;
		workerDisconnectSignaled_ = false;
		workerDisconnectAllowOneShot_ = false;
		workerDisconnectWipeResume_ = false;
		workerDisconnectReason_.clear();
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	RealmTraceLog("[1] CreateGame sending OP_GAME_CREATE_REQ name='%s' charId=%llu diff=%u maxPlr=%u tickRate=%u speed=%u lvlDiff=%u:%u",
	    req.gameName, static_cast<unsigned long long>(req.charId), req.difficulty, req.maxPlayers, req.tickRate, req.gameSpeed,
	    req.levelDiffEnabled, req.levelDiffRange);
	if (!SendAndReceive(realm::RealmOpcode::OP_GAME_CREATE_REQ, &req, sizeof(req), hdr, payload, outError)) {
		RealmTraceLog("[2] CreateGame OP_GAME_CREATE_REQ failed: %s", outError.c_str());
		RealmClientLog("WARN", "GAME_CREATE", "OP_GAME_CREATE_REQ send/recv failed for name='%s' charId=%llu: %s",
		    req.gameName, static_cast<unsigned long long>(req.charId), outError.c_str());
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_GAME_CREATE_RESP
	    || payload.size() < sizeof(realm::GameCreateOrJoinResponsePayload)) {
		outError = "Invalid game create response.";
		RealmTraceLog("[2] CreateGame invalid response opcode=0x%04X size=%zu",
		    static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	if (static_cast<realm::RealmStatus>(outResp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(outResp.statusCode));
		RealmTraceLog("[2] CreateGame rejected status=%u (%s)", outResp.statusCode, outError.c_str());
		RealmClientLog("WARN", "GAME_CREATE", "OP_GAME_CREATE_RESP rejected status=%u (%s) name='%s' charId=%llu diff=%u tickRate=%u speed=%u",
		    outResp.statusCode, outError.c_str(), req.gameName, static_cast<unsigned long long>(req.charId),
		    req.difficulty, req.tickRate, req.gameSpeed);
		return false;
	}

	const uint8_t authSpeed = (outResp.gameSpeed <= realm::GameSpeedMaxValid)
	    ? outResp.gameSpeed
	    : ((outResp.tickRate == realm::MinClosedRealmTickRate) ? realm::GameSpeedNormal : realm::GameSpeedFast);
	const uint8_t authTickRate = (authSpeed == realm::GameSpeedFast)
	    ? realm::MaxClosedRealmTickRate
	    : realm::MinClosedRealmTickRate;
	outResp.gameSpeed = authSpeed;
	outResp.tickRate = authTickRate;

	activeGameId_ = outResp.gameId;
	activeGameIdAtomic_.store(activeGameId_, std::memory_order_release);
	activeGameSeed_ = outResp.terrainInitSeed;
	activePlayerSlot_ = outResp.playerSlot < realm::MaxPlayersPerGame ? outResp.playerSlot : 0;
	activeGameDifficulty_ = outResp.difficulty;
	activeGameSpeed_ = authSpeed;
	activeGameTickRate_ = authTickRate;
	activeGameMaxPlayers_ = outResp.maxPlayers > 0 ? outResp.maxPlayers : req.maxPlayers;
	activeGameIsHellfire_ = outResp.bIsHellfire != 0;
	currentServerFloor_ = 0;
	serverFloorSynced_ = true;
	ResetMonsterCombatTracking(true);
	floorItemUids_.clear();
	ownedItemUids_.clear();
	inGameDisconnectPending_ = false;
	inGameDisconnectPendingAtomic_.store(false, std::memory_order_release);
	allowOneShotExitSave_ = false;
	inGameDisconnectReason_.clear();
	hasStagedExitSave_ = false;
	hasStagedStashExitSave_ = false;
	stagedExitSaveCharId_ = 0;
	oneShotExitSaveAttempted_ = false;
	RealmTraceLog("[2] CreateGame OK: gameId=%llu slot=%u seed=0x%08X diff=%u tickRate=%u speed=%u",
	    static_cast<unsigned long long>(outResp.gameId), outResp.playerSlot,
	    outResp.terrainInitSeed, outResp.difficulty, outResp.tickRate, outResp.gameSpeed);
	RealmClientLog("INFO", "GAME_CREATE", "Created gameId=%llu name='%s' seed=0x%08X diff=%u tickRate=%u speed=%u",
	    static_cast<unsigned long long>(outResp.gameId), req.gameName, outResp.terrainInitSeed,
	    outResp.difficulty, outResp.tickRate, outResp.gameSpeed);
	return true;
}

bool RealmClient::JoinGame(
    const std::string &gameName,
    const std::string &gamePassword,
    realm::GameCreateOrJoinResponsePayload &outResp,
    std::string &outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	WaitForPendingAsyncHeroSave();
	if (!oneShotExitSaveAttempted_ && (hasStagedExitSave_ || hasStagedStashExitSave_) && activeGameId_ == 0) {
		std::string exitSaveErr;
		TryOneShotLobbyExitSave(gSaveNumber, exitSaveErr);
	}
	if (!EnsureAuthenticatedSession(outError))
		return false;

	if (activeCharId_ == 0) {
		uint64_t resolvedCharId = GetSlotCharId(gSaveNumber);
		if (resolvedCharId == 0) {
			for (uint64_t slotId : slotCharIds_) {
				if (slotId != 0) {
					resolvedCharId = slotId;
					break;
				}
			}
		}
		activeCharId_ = resolvedCharId;
	}

	std::string cleanName = gameName;
	while (!cleanName.empty() && (cleanName.front() == ' ' || cleanName.front() == '\t' || cleanName.front() == '\r' || cleanName.front() == '\n'))
		cleanName.erase(cleanName.begin());
	while (!cleanName.empty() && (cleanName.back() == ' ' || cleanName.back() == '\t' || cleanName.back() == '\r' || cleanName.back() == '\n'))
		cleanName.pop_back();
	if (cleanName.size() > 28)
		cleanName.resize(28);

	realm::GameJoinRequestPayload req {};
	req.charId = activeCharId_;
	std::snprintf(req.gameName, sizeof(req.gameName), "%s", cleanName.c_str());
	std::snprintf(req.password, sizeof(req.password), "%s", gamePassword.c_str());

	{
		std::lock_guard<std::mutex> netLock(netMutex_);
		relayIncomingQueue_.clear();
		relayPeersQueue_.clear();
		latestPeersState_ = {};
		hasLatestPeersState_ = false;
		workerDisconnectSignaled_ = false;
		workerDisconnectAllowOneShot_ = false;
		workerDisconnectWipeResume_ = false;
		workerDisconnectReason_.clear();
	}

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	RealmTraceLog("[1] JoinGame sending OP_GAME_JOIN_REQ name='%s' charId=%llu",
	    req.gameName, static_cast<unsigned long long>(req.charId));
	if (!SendAndReceive(realm::RealmOpcode::OP_GAME_JOIN_REQ, &req, sizeof(req), hdr, payload, outError)) {
		RealmTraceLog("[2] JoinGame OP_GAME_JOIN_REQ failed: %s", outError.c_str());
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_GAME_JOIN_RESP
	    || payload.size() < sizeof(realm::GameCreateOrJoinResponsePayload)) {
		outError = "Invalid game join response.";
		RealmTraceLog("[2] JoinGame invalid response opcode=0x%04X size=%zu",
		    static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	std::memcpy(&outResp, payload.data(), sizeof(outResp));
	if (static_cast<realm::RealmStatus>(outResp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(outResp.statusCode));
		RealmTraceLog("[2] JoinGame rejected status=%u (%s)", outResp.statusCode, outError.c_str());
		RealmClientLog("WARN", "GAME_JOIN", "OP_GAME_JOIN_RESP rejected status=%u (%s) name='%s' charId=%llu",
		    outResp.statusCode, outError.c_str(), req.gameName, static_cast<unsigned long long>(req.charId));
		return false;
	}

	const uint8_t authSpeed = (outResp.gameSpeed <= realm::GameSpeedMaxValid)
	    ? outResp.gameSpeed
	    : ((outResp.tickRate == realm::MinClosedRealmTickRate) ? realm::GameSpeedNormal : realm::GameSpeedFast);
	const uint8_t authTickRate = (authSpeed == realm::GameSpeedFast)
	    ? realm::MaxClosedRealmTickRate
	    : realm::MinClosedRealmTickRate;
	outResp.gameSpeed = authSpeed;
	outResp.tickRate = authTickRate;

	activeGameId_ = outResp.gameId;
	activeGameIdAtomic_.store(activeGameId_, std::memory_order_release);
	activeGameSeed_ = outResp.terrainInitSeed;
	activePlayerSlot_ = outResp.playerSlot < realm::MaxPlayersPerGame ? outResp.playerSlot : 0;
	activeGameDifficulty_ = outResp.difficulty;
	activeGameSpeed_ = authSpeed;
	activeGameTickRate_ = authTickRate;
	activeGameMaxPlayers_ = outResp.maxPlayers > 0 ? outResp.maxPlayers : static_cast<uint8_t>(realm::MaxPlayersPerGame);
	activeGameIsHellfire_ = outResp.bIsHellfire != 0;
	currentServerFloor_ = 0;
	serverFloorSynced_ = true;
	ResetMonsterCombatTracking(true);
	floorItemUids_.clear();
	ownedItemUids_.clear();
	inGameDisconnectPending_ = false;
	inGameDisconnectPendingAtomic_.store(false, std::memory_order_release);
	allowOneShotExitSave_ = false;
	inGameDisconnectReason_.clear();
	hasStagedExitSave_ = false;
	hasStagedStashExitSave_ = false;
	stagedExitSaveCharId_ = 0;
	oneShotExitSaveAttempted_ = false;
	RealmTraceLog("[2] JoinGame OK: gameId=%llu slot=%u seed=0x%08X diff=%u tickRate=%u speed=%u",
	    static_cast<unsigned long long>(outResp.gameId), outResp.playerSlot,
	    outResp.terrainInitSeed, outResp.difficulty, outResp.tickRate, outResp.gameSpeed);
	RealmClientLog("INFO", "GAME_JOIN", "Joined gameId=%llu name='%s' slot=%u seed=0x%08X diff=%u tickRate=%u speed=%u",
	    static_cast<unsigned long long>(outResp.gameId), req.gameName, outResp.playerSlot,
	    outResp.terrainInitSeed, outResp.difficulty, outResp.tickRate, outResp.gameSpeed);
	return true;
}

namespace {
constexpr int kMaxRealmDungeonTileCoord = 111;
static_assert(kMaxRealmDungeonTileCoord == 111, "Closed Realm tile coordinates must stay clamped to [0..111]");

uint8_t ClampRealmTileCoord(int coord) noexcept
{
	return static_cast<uint8_t>(std::clamp<int>(coord, 0, kMaxRealmDungeonTileCoord));
}

uint64_t NowMonotonicMs() noexcept
{
	const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
	    std::chrono::steady_clock::now().time_since_epoch())
	                    .count();
	return ms > 0 ? static_cast<uint64_t>(ms) : 1ULL;
}
} // namespace

uint8_t RealmClient::GetCurrentServerFloor() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return currentServerFloor_;
}

bool RealmClient::IsServerFloorSynced() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return serverFloorSynced_;
}

bool RealmClient::NotifyFloorTransition(uint8_t targetFloor, Point pos)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (asyncItemTx_.IsInFlight()) {
		WaitForPendingAsyncItemRpc(/*flushDeferredSave=*/false);
		if (asyncItemTx_.IsInFlight() || inGameDisconnectPending_) {
			serverFloorSynced_ = false;
			return false;
		}
	}
	WaitForPendingAsyncHeroSave();
	if (!IsConnected() || activeGameId_ == 0 || activeCharId_ == 0) {
		serverFloorSynced_ = false;
		return false;
	}

	if (targetFloor != currentServerFloor_) {
		serverFloorSynced_ = false;
	}

	realm::FloorTransitionRequestPayload req {};
	req.gameId = activeGameId_;
	req.fromLevel = currentServerFloor_;
	req.toLevel = targetFloor;
	req.tileX = ClampRealmTileCoord(pos.x);
	req.tileY = ClampRealmTileCoord(pos.y);

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_FLOOR_TRANSITION_REQ, &req, sizeof(req), hdr, payload, err)) {
		serverFloorSynced_ = false;
		RealmTraceLog("[FLOOR] OP_FLOOR_TRANSITION_REQ failed from=%u to=%u err='%s'",
		    static_cast<unsigned>(req.fromLevel), static_cast<unsigned>(targetFloor), err.c_str());
		return false;
	}

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_FLOOR_TRANSITION_RESP
	    || payload.size() < sizeof(realm::FloorTransitionResponsePayload)) {
		serverFloorSynced_ = false;
		RealmTraceLog("[FLOOR] Unexpected OP_FLOOR_TRANSITION_RESP opcode=0x%04X size=%zu",
		    static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	realm::FloorTransitionResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		serverFloorSynced_ = false;
		RealmTraceLog("[FLOOR] OP_FLOOR_TRANSITION_RESP rejected status=%u (%s) target=%u serverFloor=%u",
		    static_cast<unsigned>(resp.statusCode),
		    realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode)),
		    static_cast<unsigned>(targetFloor),
		    static_cast<unsigned>(resp.currentLevel));
		return false;
	}

	currentServerFloor_ = resp.currentLevel;
	serverFloorSynced_ = (resp.currentLevel == targetFloor);
	if (serverFloorSynced_) {
		// Record floor entry timestamp AFTER server ACK so client dwellMs <= server-observed floor dwell time.
		monsterCombatTrack_.fill({});
		floorEnteredTimeMs_ = NowMonotonicMs();
	}
	return serverFloorSynced_;
}

bool RealmClient::EnsureServerFloorSynced(uint8_t expectedFloor, std::string *outError)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (!IsConnected() || activeGameId_ == 0 || activeCharId_ == 0) {
		if (outError != nullptr)
			*outError = "Not connected to an active Closed Realm game.";
		return false;
	}
	if (serverFloorSynced_ && currentServerFloor_ == expectedFloor)
		return true;

	const Point syncPos = (MyPlayer != nullptr)
	    ? Point { MyPlayer->position.tile.x, MyPlayer->position.tile.y }
	    : Point { 0, 0 };
	if (NotifyFloorTransition(expectedFloor, syncPos) && serverFloorSynced_ && currentServerFloor_ == expectedFloor)
		return true;

	if (outError != nullptr)
		*outError = "Server floor transition did not complete.";
	return false;
}

namespace {
uint16_t NormalizeGroundItemCreateInfo(uint16_t ci) noexcept
{
	return static_cast<uint16_t>(ci & ~static_cast<uint16_t>(CF_PREGEN));
}
} // namespace

void RealmClient::RecordGroundItemUid(const realm::PkItemStruct &packed, uint64_t itemUid, uint8_t level, Point tile)
{
	if (itemUid == 0)
		return;
	FloorItemUidEntry entry {};
	entry.level = level;
	entry.tileX = ClampRealmTileCoord(tile.x);
	entry.tileY = ClampRealmTileCoord(tile.y);
	entry.itemUid = itemUid;
	auto &queue = floorItemUids_[{ packed.iSeed, packed.idx, NormalizeGroundItemCreateInfo(packed.iCreateInfo) }];
	for (auto &existing : queue) {
		if (existing.itemUid == itemUid) {
			existing = entry;
			return;
		}
	}
	queue.push_back(entry);
}

uint64_t RealmClient::LookupGroundItemUid(uint32_t iSeed, uint16_t idx, uint16_t iCreateInfo, uint8_t level, Point tile) const
{
	const auto it = floorItemUids_.find({ iSeed, idx, NormalizeGroundItemCreateInfo(iCreateInfo) });
	if (it == floorItemUids_.end() || it->second.empty())
		return 0ULL;
	const uint8_t tx = ClampRealmTileCoord(tile.x);
	const uint8_t ty = ClampRealmTileCoord(tile.y);
	for (const auto &entry : it->second) {
		if (entry.level == level && entry.tileX == tx && entry.tileY == ty)
			return entry.itemUid;
	}
	for (const auto &entry : it->second) {
		if (entry.level == level)
			return entry.itemUid;
	}
	return 0ULL;
}

void RealmClient::ConsumeGroundItemUid(uint32_t iSeed, uint16_t idx, uint16_t iCreateInfo, uint64_t itemUid, uint8_t level, Point tile)
{
	const auto it = floorItemUids_.find({ iSeed, idx, NormalizeGroundItemCreateInfo(iCreateInfo) });
	if (it == floorItemUids_.end())
		return;
	auto &queue = it->second;
	if (itemUid != 0) {
		for (auto qit = queue.begin(); qit != queue.end(); ++qit) {
			if (qit->itemUid == itemUid) {
				queue.erase(qit);
				if (queue.empty())
					floorItemUids_.erase(it);
				return;
			}
		}
	}
	const uint8_t tx = ClampRealmTileCoord(tile.x);
	const uint8_t ty = ClampRealmTileCoord(tile.y);
	for (auto qit = queue.begin(); qit != queue.end(); ++qit) {
		if (qit->level == level && qit->tileX == tx && qit->tileY == ty) {
			queue.erase(qit);
			if (queue.empty())
				floorItemUids_.erase(it);
			return;
		}
	}
	for (auto qit = queue.begin(); qit != queue.end(); ++qit) {
		if (qit->level == level) {
			queue.erase(qit);
			if (queue.empty())
				floorItemUids_.erase(it);
			return;
		}
	}
}

void RealmClient::RecordOwnedItemUid(const realm::PkItemStruct &packed, uint64_t itemUid)
{
	if (itemUid == 0)
		return;
	ownedItemUids_[{ packed.iSeed, packed.idx, NormalizeGroundItemCreateInfo(packed.iCreateInfo) }] = itemUid;
}

uint64_t RealmClient::LookupOwnedItemUidRaw(uint32_t iSeed, uint16_t idx, uint16_t iCreateInfo) const
{
	const auto it = ownedItemUids_.find({ iSeed, idx, NormalizeGroundItemCreateInfo(iCreateInfo) });
	return it != ownedItemUids_.end() ? it->second : 0ULL;
}

namespace {
std::array<int64_t, MaxMonsters> sLocalMonsterDamageFixed {};
} // namespace

void RealmClient::ResetMonsterCombatTracking(bool resetFloorEnteredTime)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	monsterCombatTrack_.fill({});
	sLocalMonsterDamageFixed.fill(0);
	if (resetFloorEnteredTime) {
		floorEnteredTimeMs_ = NowMonotonicMs();
	}
}

void RealmClient::ResetMonsterCombatSlot(size_t monsterId)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (monsterId < monsterCombatTrack_.size()) {
		monsterCombatTrack_[monsterId] = {};
	}
	if (monsterId < sLocalMonsterDamageFixed.size()) {
		sLocalMonsterDamageFixed[monsterId] = 0;
	}
}

void RealmClient::RecordMonsterDamage(const Monster &monster, int rawFixedPointDamage, bool recordMaxHit)
{
	if (rawFixedPointDamage <= 0)
		return;
	const size_t monsterId = monster.getId();
	if (monsterId >= monsterCombatTrack_.size())
		return;

	std::lock_guard<std::recursive_mutex> lock(mutex_);
	auto &track = monsterCombatTrack_[monsterId];
	if (track.firstDamageTimeMs == 0) {
		track.firstDamageTimeMs = NowMonotonicMs();
	}
	if (recordMaxHit) {
		track.localPlayerDamaged = true;
		if (monsterId < sLocalMonsterDamageFixed.size()) {
			sLocalMonsterDamageFixed[monsterId] += static_cast<int64_t>(rawFixedPointDamage);
		}
		const int32_t displayDamage = std::max<int32_t>(rawFixedPointDamage >> 6, 1);
		if (displayDamage > track.maxSingleHitDealt) {
			track.maxSingleHitDealt = displayDamage;
		}
	}
}

#ifdef BUILD_TESTING
RealmClient::TestMonsterCombatSnapshot RealmClient::TestGetMonsterCombatSnapshot(size_t monsterId) const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	TestMonsterCombatSnapshot snap {};
	if (monsterId < monsterCombatTrack_.size()) {
		const MonsterCombatTrack &track = monsterCombatTrack_[monsterId];
		snap.firstDamageTimeMs = track.firstDamageTimeMs;
		snap.maxSingleHitDealt = track.maxSingleHitDealt;
		snap.localPlayerDamaged = track.localPlayerDamaged;
	}
	if (monsterId < sLocalMonsterDamageFixed.size() && sLocalMonsterDamageFixed[monsterId] > 0) {
		snap.localDamageDealt = static_cast<int32_t>(
		    std::min<int64_t>(std::max<int64_t>(sLocalMonsterDamageFixed[monsterId] >> 6, 1), INT32_MAX));
	}
	return snap;
}
#endif

bool RealmClient::ShouldGrantCoopAssistXp(const Monster &monster, const Player *killer) const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (activeGameId_ == 0 || activeCharId_ == 0 || inGameDisconnectPending_)
		return false;
	if (!IsConnected() || !IsAuthenticated())
		return false;
	if (MyPlayer == nullptr || !MyPlayer->plractive || MyPlayer->plrlevel != currlevel)
		return false;
	if (monster.isPlayerMinion())
		return false;
	if ((monster.whoHit & (1 << MyPlayerId)) == 0)
		return false;

	const size_t monsterId = monster.getId();
	if (monsterId >= monsterCombatTrack_.size() || !monsterCombatTrack_[monsterId].localPlayerDamaged)
		return false;

	// Case A: Another active co-op peer on the same floor dealt the killing blow (single-owner OP_MONSTER_DROP_REQ).
	if (killer != nullptr && killer != MyPlayer && killer->plractive && killer->plrlevel == currlevel)
		return true;

	// Case B: Non-player/trap/off-floor kill where a lower-slot active co-op peer on currlevel was
	// deterministically elected as the single OP_MONSTER_DROP_REQ owner.
	const bool hasValidKillerOnFloor = (killer != nullptr && killer->plractive && killer->plrlevel == currlevel);
	if (!hasValidKillerOnFloor) {
		for (size_t i = 0; i < Players.size(); ++i) {
			if (Players[i].plractive && Players[i].plrlevel == currlevel) {
				return i != MyPlayerId;
			}
		}
	}

	return false;
}

realm::MonsterDropRequestPayload RealmClient::BuildMonsterDropRequest(
    const Monster &monster,
    uint64_t gameId,
    uint8_t level,
    int32_t localDamageDealt,
    int32_t maxSingleHitDealt,
    uint32_t combatMs)
{
	const int32_t monsterHp = std::max<int32_t>(monster.maxHitPoints >> 6, 1);

	// Note: Crypt 4 runtime unique guards Malakor (isObsidianBalrogGuard(), MT_BALROG) and
	// Venomfletch (isVenomfletchGuard(), MT_GGOATBW) intentionally have uniqueType == None
	// (zero static UniqueMonstersData edits). Both report isUniqueMonster = 0 with their base
	// MonsterType on currlevel == 24 so the Realm server recognizes them via
	// (currlevel == 24 && isUniqueMonster == 0 && monsterTypeOrUid == MT_BALROG / MT_GGOATBW)
	// without failing ServerUniqueMonstersData[] bounds validation.
	realm::MonsterDropRequestPayload req {};
	req.gameId = gameId;
	req.currlevel = level;
	req.tileX = ClampRealmTileCoord(monster.position.tile.x);
	req.tileY = ClampRealmTileCoord(monster.position.tile.y);
	req.isUniqueMonster = monster.isUnique() ? 1 : 0;
	req.monsterIndex = static_cast<uint16_t>(monster.getId());
	req.monsterTypeOrUid = monster.isUnique()
	    ? static_cast<int16_t>(monster.uniqueType)
	    : static_cast<int16_t>(monster.type().type);
	req.totalDamageDealt = std::max<int32_t>(monsterHp, localDamageDealt);
	req.maxSingleHitDealt = maxSingleHitDealt;
	req.combatDurationMs = combatMs;
	return req;
}

bool RealmClient::HandleMonsterKill(const Monster &monster, bool sendmsg, const Player *killer)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (activeGameId_ == 0 || activeCharId_ == 0)
		return false;
	if (!sendmsg)
		return false;

	// Lockstep co-op gate: only ONE client on currlevel sends OP_MONSTER_DROP_REQ per monster death.
	// - Primary authority: the authoritative killer (when active and on currlevel) matching MyPlayer.
	// - Deterministic fallback (trap/barrel/non-player/off-floor/offline killer): lowest active player
	//   slot currently on currlevel (pure lockstep Players[] scan — never depends on async peer state).
	if (MyPlayer == nullptr || !MyPlayer->plractive || MyPlayer->plrlevel != currlevel)
		return false;
	const bool hasValidKillerOnFloor = (killer != nullptr && killer->plractive && killer->plrlevel == currlevel);
	if (hasValidKillerOnFloor) {
		if (killer != MyPlayer)
			return false;
	} else {
		bool elected = false;
		for (size_t i = 0; i < Players.size(); ++i) {
			if (Players[i].plractive && Players[i].plrlevel == currlevel) {
				elected = (i == MyPlayerId);
				break;
			}
		}
		if (!elected)
			return false;
	}

	if (!IsConnected() || !IsAuthenticated()) {
		MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
		return false;
	}

	const size_t monsterId = monster.getId();
	const MonsterCombatTrack track = (monsterId < monsterCombatTrack_.size())
	    ? monsterCombatTrack_[monsterId]
	    : MonsterCombatTrack {};
	const int32_t localDamageDealt = (monsterId < sLocalMonsterDamageFixed.size() && sLocalMonsterDamageFixed[monsterId] > 0)
	    ? static_cast<int32_t>(std::min<int64_t>(std::max<int64_t>(sLocalMonsterDamageFixed[monsterId] >> 6, 1), INT32_MAX))
	    : 0;

	std::string floorErr;
	if (!EnsureServerFloorSynced(currlevel, &floorErr)) {
		RealmTraceLog("[DROP] OP_MONSTER_DROP_REQ blocked: floor sync failed currlevel=%u err='%s'",
		    static_cast<unsigned>(currlevel), floorErr.c_str());
		return false;
	}

	const uint64_t nowMs = NowMonotonicMs();
	uint32_t combatMs = (track.firstDamageTimeMs != 0 && nowMs >= track.firstDamageTimeMs)
	    ? static_cast<uint32_t>(std::min<uint64_t>(nowMs - track.firstDamageTimeMs, static_cast<uint64_t>(UINT32_MAX)))
	    : 0U;
	const uint32_t dwellMs = (floorEnteredTimeMs_ != 0 && nowMs >= floorEnteredTimeMs_)
	    ? static_cast<uint32_t>(std::min<uint64_t>(nowMs - floorEnteredTimeMs_, static_cast<uint64_t>(UINT32_MAX)))
	    : 0U;
	if (combatMs > dwellMs) {
		combatMs = dwellMs;
	}

	const int32_t maxSingleHitDealt = (track.localPlayerDamaged && localDamageDealt > 0)
	    ? std::max<int32_t>(track.maxSingleHitDealt, 1)
	    : 0;

	const realm::MonsterDropRequestPayload req = BuildMonsterDropRequest(
	    monster, activeGameId_, currlevel, localDamageDealt, maxSingleHitDealt, combatMs);

	// PERF-01: Dispatch asynchronously on dedicated network worker thread so monster kills never stall
	// the 25 Hz main loop. Reply is drained on the main thread via PumpAsyncRealmReplies().
	AsyncRpcMeta meta {};
	meta.kind = AsyncReplyKind::MonsterDrop;
	meta.gameId = activeGameId_;
	meta.level = currlevel;
	meta.fallbackPos = monster.position.tile;
	meta.monsterLevel = monster.level(sgGameInitInfo.nDifficulty);
	meta.monsterExp = monster.exp(sgGameInitInfo.nDifficulty);
	meta.monsterWhoHit = monster.whoHit;
	meta.monsterIsPlayerMinion = monster.isPlayerMinion();

	std::string err;
	if (!EnqueueAsyncRpc(realm::RealmOpcode::OP_MONSTER_DROP_REQ, &req, sizeof(req), meta, err)) {
		RealmTraceLog("[DROP_ASYNC] OP_MONSTER_DROP_REQ enqueue failed err='%s'", err.c_str());
		return false;
	}
	if (monsterId < monsterCombatTrack_.size()) {
		monsterCombatTrack_[monsterId] = {};
	}
	return true;
}

bool RealmClient::RequestChestDrop(uint8_t level, uint8_t tileX, uint8_t tileY, uint8_t chestQuality, uint16_t objectIndex, realm::DungeonContainerType containerType)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (activeGameId_ == 0 || activeCharId_ == 0)
		return false;
	if (!IsConnected() || !IsAuthenticated()) {
		MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
		return false;
	}

	std::string floorErr;
	if (!EnsureServerFloorSynced(level, &floorErr)) {
		RealmTraceLog("[DROP] OP_CHEST_DROP_REQ blocked: floor sync failed level=%u err='%s'",
		    static_cast<unsigned>(level), floorErr.c_str());
		return false;
	}

	const uint8_t clampedX = ClampRealmTileCoord(static_cast<int>(tileX));
	const uint8_t clampedY = ClampRealmTileCoord(static_cast<int>(tileY));

	realm::ChestDropRequestPayload req {};
	req.gameId = activeGameId_;
	req.currlevel = level;
	req.tileX = clampedX;
	req.tileY = clampedY;
	req.chestQuality = chestQuality;
	req.objectIndex = objectIndex;
	req.containerType = static_cast<uint8_t>(containerType);
	req.reserved = 0;

	// PERF-01: Dispatch asynchronously on dedicated network worker thread so chests/barrels/shrines
	// never stall the 25 Hz main loop. Reply is drained via PumpAsyncRealmReplies().
	AsyncRpcMeta meta {};
	meta.kind = AsyncReplyKind::ChestDrop;
	meta.gameId = activeGameId_;
	meta.level = level;
	meta.fallbackPos = Point { static_cast<int>(clampedX), static_cast<int>(clampedY) };

	std::string err;
	if (!EnqueueAsyncRpc(realm::RealmOpcode::OP_CHEST_DROP_REQ, &req, sizeof(req), meta, err)) {
		RealmTraceLog("[DROP_ASYNC] OP_CHEST_DROP_REQ enqueue failed err='%s'", err.c_str());
		return false;
	}
	return true;
}

bool RealmClient::HandleChestOpen(const Object &chest, bool sendLootMsg, realm::DungeonContainerType containerType)
{
	if (!sendLootMsg)
		return false;
	const uint8_t tx = ClampRealmTileCoord(chest.position.x);
	const uint8_t ty = ClampRealmTileCoord(chest.position.y);
	const uint8_t quality = (chest._oVar2 >= 0 && chest._oVar2 <= 2) ? static_cast<uint8_t>(chest._oVar2) : 0;
	const uint16_t objIdx = static_cast<uint16_t>(&chest - &Objects[0]);
	return RequestChestDrop(currlevel, tx, ty, quality, objIdx, containerType);
}

bool RealmClient::NotifyItemPickup(const Item &item)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	WaitForPendingAsyncHeroSave();
	if (activeGameId_ == 0 || activeCharId_ == 0)
		return false;
	if (!IsConnected() || !IsAuthenticated()) {
		MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
		return false;
	}

	std::string floorErr;
	if (!EnsureServerFloorSynced(currlevel, &floorErr)) {
		RealmTraceLog("[PICKUP] OP_ITEM_PICKUP_REQ blocked: floor sync failed currlevel=%u err='%s'",
		    static_cast<unsigned>(currlevel), floorErr.c_str());
		return false;
	}

	const uint32_t seed = static_cast<uint32_t>(item._iSeed);
	const uint16_t idx = static_cast<uint16_t>(item.IDidx);
	const uint16_t ci = item._iCreateInfo;

	realm::ItemPickupRequestPayload req {};
	req.gameId = activeGameId_;
	req.itemUid = LookupGroundItemUid(seed, idx, ci, currlevel, item.position);
	req.currlevel = currlevel;
	req.tileX = ClampRealmTileCoord(item.position.x);
	req.tileY = ClampRealmTileCoord(item.position.y);
	req.reserved = 0;
	req.iSeed = seed;
	req.idx = idx;
	req.iCreateInfo = ci;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_ITEM_PICKUP_REQ, &req, sizeof(req), hdr, payload, err)) {
		RealmTraceLog("[PICKUP] OP_ITEM_PICKUP_REQ transport/error failed idx=%u seed=0x%08X err='%s'",
		    static_cast<unsigned>(idx), static_cast<unsigned>(seed), err.c_str());
		return false;
	}
	if (static_cast<realm::RealmOpcode>(hdr.opcode) != realm::RealmOpcode::OP_ITEM_PICKUP_RESP
	    || payload.size() < sizeof(realm::ItemPickupResponsePayload)) {
		RealmTraceLog("[PICKUP] Unexpected OP_ITEM_PICKUP_RESP opcode=0x%04X size=%zu",
		    static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	realm::ItemPickupResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	const auto st = static_cast<realm::RealmStatus>(resp.statusCode);
	if (req.itemUid == 0 || st != realm::RealmStatus::OK) {
		const char *itemName = item._iName[0] != '\0'
		    ? item._iName
		    : (item.IDidx >= 0 && item.IDidx <= IDI_LAST && AllItemsList[static_cast<size_t>(item.IDidx)].iName != nullptr
		          ? AllItemsList[static_cast<size_t>(item.IDidx)].iName
		          : "<unknown>");
		RealmTraceLog("[PICKUP_DIAG] currlevel=%u IDidx=%u iName=\"%s\" iSeed=0x%08X iCreateInfo=0x%04X tileX=%u tileY=%u itemUid=%llu status=%u (%s)",
		    static_cast<unsigned>(req.currlevel),
		    static_cast<unsigned>(req.idx),
		    itemName,
		    static_cast<unsigned>(req.iSeed),
		    static_cast<unsigned>(req.iCreateInfo),
		    static_cast<unsigned>(req.tileX),
		    static_cast<unsigned>(req.tileY),
		    static_cast<unsigned long long>(req.itemUid),
		    static_cast<unsigned>(resp.statusCode),
		    realm::StatusToString(st));
	}
	if (st == realm::RealmStatus::OK) {
		const uint64_t consumedUid = resp.itemUid != 0 ? resp.itemUid : req.itemUid;
		ConsumeGroundItemUid(seed, idx, ci, consumedUid, currlevel, item.position);
		if (resp.itemUid != 0) {
			RecordOwnedItemUid(resp.item, resp.itemUid);
		}
		return true;
	}

	if (st == realm::RealmStatus::ERR_ITEM_NOT_ON_GROUND && req.itemUid != 0) {
		ConsumeGroundItemUid(seed, idx, ci, req.itemUid, currlevel, item.position);
	}

	return false;
}

bool RealmClient::NotifyItemDrop(const Item &item, Point pos)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	WaitForPendingAsyncHeroSave();
	if (activeGameId_ == 0 || activeCharId_ == 0)
		return false;
	if (!IsConnected() || !IsAuthenticated()) {
		MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
		return false;
	}

	std::string floorErr;
	if (!EnsureServerFloorSynced(currlevel, &floorErr)) {
		RealmTraceLog("[DROP] OP_ITEM_DROP_REQ blocked: floor sync failed currlevel=%u err='%s'",
		    static_cast<unsigned>(currlevel), floorErr.c_str());
		return false;
	}

	ItemPack pk {};
	PackItem(pk, item, true);

	realm::ItemDropRequestPayload req {};
	req.gameId = activeGameId_;
	req.currlevel = currlevel;
	req.tileX = ClampRealmTileCoord(pos.x);
	req.tileY = ClampRealmTileCoord(pos.y);
	req.reserved = 0;
	CopyItemPackToRealm(pk, req.item);

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	std::string err;
	if (!SendAndReceive(realm::RealmOpcode::OP_ITEM_DROP_REQ, &req, sizeof(req), hdr, payload, err))
		return false;
	if (static_cast<realm::RealmOpcode>(hdr.opcode) == realm::RealmOpcode::OP_ITEM_DROP_RESP
	    && payload.size() >= sizeof(realm::ItemDropResponsePayload)) {
		realm::ItemDropResponsePayload resp {};
		std::memcpy(&resp, payload.data(), sizeof(resp));
		if (static_cast<realm::RealmStatus>(resp.statusCode) == realm::RealmStatus::OK) {
			RecordGroundItemUid(resp.dropped.packed, resp.dropped.itemUid, currlevel, pos);
			if (resp.dropped.itemUid != 0
			    && (req.item.iSeed != resp.dropped.packed.iSeed
			        || req.item.idx != resp.dropped.packed.idx
			        || NormalizeGroundItemCreateInfo(req.item.iCreateInfo) != NormalizeGroundItemCreateInfo(resp.dropped.packed.iCreateInfo))) {
				RecordGroundItemUid(req.item, resp.dropped.itemUid, currlevel, pos);
			}
			return true;
		}
		RealmTraceLog("[DROP] OP_ITEM_DROP_RESP rejected status=%u", static_cast<unsigned>(resp.statusCode));
		return false;
	}
	RealmTraceLog("[DROP] OP_ITEM_DROP_REQ unexpected opcode=%u len=%zu",
	    static_cast<unsigned>(hdr.opcode), payload.size());
	return false;
}

bool RealmClient::IsAsyncItemRpcInFlight() const
{
	return asyncItemRpcLockedAtomic_.load(std::memory_order_acquire);
}

bool RealmClient::IsAsyncItemDropMatching(const Item &item) const
{
	if (!IsAsyncItemRpcInFlight() || item.isEmpty())
		return false;
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return asyncItemTx_.MatchesInFlightDropItem(
	    static_cast<uint32_t>(item._iSeed),
	    static_cast<uint16_t>(item.IDidx),
	    item._iCreateInfo);
}

void RealmClient::MarkDeferredHeroSave(bool forceSave)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	asyncItemTx_.MarkDeferredHeroSave(forceSave);
}

bool RealmClient::ConsumeDeferredHeroSave(bool &outForceSave)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return asyncItemTx_.ConsumeDeferredHeroSave(outForceSave);
}

bool RealmClient::ShouldFlushTrailingAsyncHeroSave(uint32_t nowMs, bool holdItemBlocked) const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return asyncHeroSaveCoalescer_.ShouldFlushTrailing(
	    nowMs,
	    asyncHeroSaveInFlight_.load(std::memory_order_acquire),
	    asyncItemTx_.IsInFlight(),
	    holdItemBlocked);
}

void RealmClient::MarkTrailingAsyncHeroSavePending()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	asyncHeroSaveCoalescer_.MarkPending();
}

void RealmClient::ClearTrailingAsyncHeroSavePending()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	asyncHeroSaveCoalescer_.ClearPending();
}

void RealmClient::WaitForPendingAsyncItemRpc(bool flushDeferredSave)
{
	if (!IsAsyncItemRpcInFlight() && !asyncItemRpcWorkerInFlight_.load(std::memory_order_acquire))
		return;

	{
		std::unique_lock<std::mutex> netLock(netMutex_);
		netCv_.wait_for(netLock, std::chrono::seconds(10), [&]() {
			return !asyncItemRpcWorkerInFlight_.load(std::memory_order_acquire)
			    || !connected_.load(std::memory_order_acquire)
			    || workerStopRequested_;
		});
	}
	PumpAsyncRealmReplies(/*allowDeferredSaveFlush=*/flushDeferredSave);

	if (IsAsyncItemRpcInFlight()) {
		MarkInGameDisconnected("Timed out waiting for pending item transaction.", hasResumeToken_);
	}
}

bool RealmClient::RequestItemPickupAsync(int itemIndex, bool autoPlace)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();
	if (!gbIsClosedRealm || MyPlayer == nullptr || !MyPlayer->plractive)
		return false;
	if (MyPlayer->_pmode == PM_DEATH || MyPlayer->_pHitPoints <= 0)
		return false;
	if (activeGameId_ == 0 || activeCharId_ == 0 || inGameDisconnectPending_)
		return false;
	if (asyncItemTx_.IsInFlight())
		return false;
	if (!IsConnected() || !IsAuthenticated()) {
		MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
		return false;
	}
	if (itemIndex < 0 || itemIndex >= MAXITEMS)
		return false;

	const Item &item = Items[itemIndex];
	if (item.isEmpty() || !InDungeonBounds(item.position) || dItem[item.position.x][item.position.y] == 0)
		return false;

	if (autoPlace) {
		if (!CanAutoGetClosedRealmItem(*MyPlayer, item)) {
			MyPlayer->Say(HeroSpeech::ICantCarryAnymore);
			return false;
		}
	} else {
		if (DoesClosedRealmPickupNeedHand(item) && !MyPlayer->HoldItem.isEmpty()) {
			return false;
		}
	}

	std::string floorErr;
	if (!EnsureServerFloorSynced(currlevel, &floorErr)) {
		RealmTraceLog("[PICKUP_ASYNC] OP_ITEM_PICKUP_REQ blocked: floor sync failed currlevel=%u err='%s'",
		    static_cast<unsigned>(currlevel), floorErr.c_str());
		return false;
	}

	const uint32_t seed = static_cast<uint32_t>(item._iSeed);
	const uint16_t idx = static_cast<uint16_t>(item.IDidx);
	const uint16_t ci = item._iCreateInfo;

	realm::ItemPickupRequestPayload req {};
	req.gameId = activeGameId_;
	req.itemUid = LookupGroundItemUid(seed, idx, ci, currlevel, item.position);
	req.currlevel = currlevel;
	req.tileX = ClampRealmTileCoord(item.position.x);
	req.tileY = ClampRealmTileCoord(item.position.y);
	req.reserved = 0;
	req.iSeed = seed;
	req.idx = idx;
	req.iCreateInfo = ci;

	AsyncItemIdentity identity {};
	identity.iSeed = seed;
	identity.wIndx = idx;
	identity.wCI = ci;
	identity.level = currlevel;
	identity.slot = static_cast<int16_t>(itemIndex);
	identity.tileX = static_cast<int16_t>(item.position.x);
	identity.tileY = static_cast<int16_t>(item.position.y);

	const auto txIdOpt = asyncItemTx_.BeginPickup(activeGameId_, identity, req.itemUid, autoPlace);
	if (!txIdOpt.has_value())
		return false;

	AsyncRpcMeta meta {};
	meta.kind = AsyncReplyKind::ItemPickup;
	meta.gameId = activeGameId_;
	meta.level = currlevel;
	meta.fallbackPos = item.position;
	meta.itemTxId = *txIdOpt;
	meta.itemSeed = seed;
	meta.itemIdx = idx;
	meta.itemCreateInfo = ci;
	meta.itemUid = req.itemUid;
	meta.groundSlot = static_cast<int16_t>(itemIndex);
	meta.autoPlace = autoPlace;

	std::string err;
	asyncItemRpcLockedAtomic_.store(true, std::memory_order_release);
	asyncItemRpcWorkerInFlight_.store(true, std::memory_order_release);
	if (!EnqueueAsyncRpc(realm::RealmOpcode::OP_ITEM_PICKUP_REQ, &req, sizeof(req), meta, err)) {
		asyncItemTx_.AbortEnqueue(*txIdOpt);
		asyncItemRpcLockedAtomic_.store(asyncItemTx_.IsInFlight(), std::memory_order_release);
		asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
		RealmTraceLog("[PICKUP_ASYNC] Enqueue OP_ITEM_PICKUP_REQ failed idx=%u seed=0x%08X err='%s'",
		    static_cast<unsigned>(idx), static_cast<unsigned>(seed), err.c_str());
		return false;
	}
	return true;
}

bool RealmClient::RequestHeroItemDropAsync(Player &player, Point itemTile, bool syncPutCmd)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	SyncWorkerDisconnectStateLocked();
	if (!gbIsClosedRealm || &player != MyPlayer || !player.plractive)
		return false;
	if (player.HoldItem.isEmpty() || IsHoldItemFromStash())
		return false;
	if (activeGameId_ == 0 || activeCharId_ == 0 || inGameDisconnectPending_)
		return false;
	if (asyncItemTx_.IsInFlight())
		return false;
	if (!IsConnected() || !IsAuthenticated()) {
		MarkInGameDisconnected("Connection to the Realm server was lost.", hasResumeToken_);
		return false;
	}
	if (!InDungeonBounds(itemTile))
		return false;
	if (ActiveItemCount >= MAXITEMS) {
		RealmTraceLog("[DROP_ASYNC] OP_ITEM_DROP_REQ blocked: ground full ActiveItemCount=%d", ActiveItemCount);
		player.Say(HeroSpeech::WhereWouldIPutThis);
		return false;
	}
	if (!CanPut(itemTile)) {
		std::optional<Point> fallbackTile = FindAdjacentPositionForItem(player.position.tile, player._pdir);
		if (!fallbackTile) {
			RealmTraceLog("[DROP_ASYNC] OP_ITEM_DROP_REQ blocked: no valid ground tile around (%d,%d)",
			    player.position.tile.x, player.position.tile.y);
			player.Say(HeroSpeech::WhereWouldIPutThis);
			return false;
		}
		itemTile = *fallbackTile;
	}

	const Item &itemToDrop = player.HoldItem;
	if (itemToDrop._itype == ItemType::Gold && itemToDrop._ivalue <= 0)
		return false;

	std::string floorErr;
	if (!EnsureServerFloorSynced(currlevel, &floorErr)) {
		RealmTraceLog("[DROP_ASYNC] OP_ITEM_DROP_REQ blocked: floor sync failed currlevel=%u err='%s'",
		    static_cast<unsigned>(currlevel), floorErr.c_str());
		return false;
	}

	ItemPack pk {};
	PackItem(pk, itemToDrop, true);

	realm::ItemDropRequestPayload req {};
	req.gameId = activeGameId_;
	req.currlevel = currlevel;
	req.tileX = ClampRealmTileCoord(itemTile.x);
	req.tileY = ClampRealmTileCoord(itemTile.y);
	req.reserved = 0;
	CopyItemPackToRealm(pk, req.item);

	AsyncItemIdentity identity {};
	identity.iSeed = static_cast<uint32_t>(itemToDrop._iSeed);
	identity.wIndx = static_cast<uint16_t>(itemToDrop.IDidx);
	identity.wCI = itemToDrop._iCreateInfo;
	identity.level = currlevel;
	identity.slot = -1;
	identity.tileX = static_cast<int16_t>(itemTile.x);
	identity.tileY = static_cast<int16_t>(itemTile.y);

	const auto txIdOpt = asyncItemTx_.BeginDrop(activeGameId_, identity, syncPutCmd);
	if (!txIdOpt.has_value())
		return false;

	AsyncRpcMeta meta {};
	meta.kind = AsyncReplyKind::ItemDrop;
	meta.gameId = activeGameId_;
	meta.level = currlevel;
	meta.fallbackPos = itemTile;
	meta.itemTxId = *txIdOpt;
	meta.itemSeed = req.item.iSeed;
	meta.itemIdx = req.item.idx;
	meta.itemCreateInfo = req.item.iCreateInfo;
	meta.syncPutCmd = syncPutCmd;
	meta.dropItemSnapshot = itemToDrop;
	meta.hasDropItemSnapshot = true;

	std::string err;
	asyncItemRpcLockedAtomic_.store(true, std::memory_order_release);
	asyncItemRpcWorkerInFlight_.store(true, std::memory_order_release);
	if (!EnqueueAsyncRpc(realm::RealmOpcode::OP_ITEM_DROP_REQ, &req, sizeof(req), meta, err)) {
		asyncItemTx_.AbortEnqueue(*txIdOpt);
		asyncItemRpcLockedAtomic_.store(asyncItemTx_.IsInFlight(), std::memory_order_release);
		asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
		RealmTraceLog("[DROP_ASYNC] Enqueue OP_ITEM_DROP_REQ failed idx=%u seed=0x%08X err='%s'",
		    static_cast<unsigned>(req.item.idx), static_cast<unsigned>(req.item.iSeed), err.c_str());
		return false;
	}
	return true;
}

bool RealmClient::RequestShopBuy(
    const Item &vendorItem,
    Item &outPurchasedItem,
    uint64_t &outItemUid,
    uint32_t &outGoldCost,
    int32_t &outRemainingGold,
    uint16_t &outStatus,
    std::string &outError)
{
	outPurchasedItem.clear();
	outItemUid = 0;
	outGoldCost = 0;
	outRemainingGold = 0;
	outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_MALFORMED_PACKET);
	outError.clear();

	if (!gbIsClosedRealm) {
		outError = "Closed Realm is not active";
		return false;
	}

	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (asyncItemTx_.IsInFlight()) {
		outError = "Item transaction in progress";
		return false;
	}
	WaitForPendingAsyncHeroSave();
	if (activeGameId_ == 0) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_GAME_NOT_FOUND);
		outError = "No active realm game session";
		RealmTraceLog("[SHOP_BUY] ABORT activeGameId=0 idx=%d _iIvalue=%d",
		    static_cast<int>(vendorItem.IDidx), vendorItem._iIvalue);
		return false;
	}
	if (vendorItem.isEmpty() || vendorItem.IDidx == IDI_NONE) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_SHOP_ITEM_INVALID);
		outError = "Invalid vendor item";
		RealmTraceLog("[SHOP_BUY] ABORT empty/invalid vendorItem gameId=%llu idx=%d",
		    static_cast<unsigned long long>(activeGameId_), static_cast<int>(vendorItem.IDidx));
		return false;
	}

	std::string err;
	if (!EnsureAuthenticatedSession(err)) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_UNAUTHORIZED);
		outError = !err.empty() ? err : "Realm session disconnected";
		RealmTraceLog("[SHOP_BUY] AUTH_FAIL gameId=%llu idx=%d err='%s'",
		    static_cast<unsigned long long>(activeGameId_), static_cast<int>(vendorItem.IDidx), outError.c_str());
		return false;
	}
	if (currlevel != 0 || !EnsureServerFloorSynced(0, &err)) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION);
		outError = !err.empty() ? err : "Must be in Tristram to buy from vendors";
		RealmTraceLog("[SHOP_BUY] FLOOR_GATE_BLOCKED currlevel=%u serverFloor=%u synced=%d err='%s'",
		    static_cast<unsigned>(currlevel), static_cast<unsigned>(currentServerFloor_),
		    serverFloorSynced_ ? 1 : 0, outError.c_str());
		return false;
	}

	ItemPack pk {};
	PackItem(pk, vendorItem, true);
	const int itemPrice = vendorItem._iIvalue > 0 ? vendorItem._iIvalue : vendorItem._ivalue;
	if (vendorItem.IDidx != IDI_GOLD && vendorItem.IDidx != IDI_EAR && itemPrice > 0) {
		pk.wValue = SDL_SwapLE16(static_cast<uint16_t>(std::min<int>(itemPrice, 65535)));
	}

	realm::ShopBuyRequestPayload req {};
	req.gameId = activeGameId_;
	CopyItemPackToRealm(pk, req.item);
	req.reserved = 0;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_SHOP_BUY_REQ, &req, sizeof(req), hdr, payload, err)) {
		const auto rxOp = static_cast<realm::RealmOpcode>(hdr.opcode);
		if (rxOp == realm::RealmOpcode::OP_ERROR_RESPONSE && payload.size() >= sizeof(realm::ErrorResponsePayload)) {
			realm::ErrorResponsePayload errResp {};
			std::memcpy(&errResp, payload.data(), sizeof(errResp));
			errResp.message[sizeof(errResp.message) - 1] = '\0';
			outStatus = errResp.statusCode;
			outError = errResp.message[0] != '\0'
			    ? errResp.message
			    : realm::StatusToString(static_cast<realm::RealmStatus>(outStatus));
		} else {
			outError = !err.empty() ? err : "Realm transport error";
		}
		RealmTraceLog("[SHOP_BUY] FAIL op=0x%04X rxOp=0x%04X status=%u gameId=%llu idx=%u ci=0x%04X seed=0x%08X wValue=%u _iIvalue=%d err='%s'",
		    static_cast<unsigned>(realm::RealmOpcode::OP_SHOP_BUY_REQ),
		    static_cast<unsigned>(hdr.opcode),
		    static_cast<unsigned>(outStatus),
		    static_cast<unsigned long long>(activeGameId_),
		    static_cast<unsigned>(req.item.idx),
		    static_cast<unsigned>(req.item.iCreateInfo),
		    static_cast<unsigned>(req.item.iSeed),
		    static_cast<unsigned>(req.item.wValue),
		    vendorItem._iIvalue,
		    outError.c_str());
		RealmClientLog("WARN", "SHOP", "OP_SHOP_BUY_REQ failed rxOp=0x%04X status=%u err=%s",
		    static_cast<unsigned>(hdr.opcode), static_cast<unsigned>(outStatus), outError.c_str());
		return false;
	}

	const auto rxOp = static_cast<realm::RealmOpcode>(hdr.opcode);
	if (rxOp != realm::RealmOpcode::OP_SHOP_BUY_RESP || payload.size() < sizeof(realm::ShopBuyResponsePayload)) {
		outError = fmt::format("Unexpected shop response 0x{:04X}", static_cast<unsigned>(hdr.opcode));
		RealmTraceLog("[SHOP_BUY] UNEXPECTED_RESP rxOp=0x%04X len=%zu gameId=%llu idx=%u",
		    static_cast<unsigned>(hdr.opcode), payload.size(),
		    static_cast<unsigned long long>(activeGameId_), static_cast<unsigned>(req.item.idx));
		RealmClientLog("WARN", "SHOP", "OP_SHOP_BUY_REQ unexpected response opcode=0x%04X size=%zu", static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	realm::ShopBuyResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	outStatus = resp.statusCode;
	outItemUid = resp.itemUid;
	outGoldCost = resp.goldCost;
	outRemainingGold = resp.remainingGold;

	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
		RealmTraceLog("[SHOP_BUY] REJECTED status=%u (%s) gameId=%llu idx=%u ci=0x%04X seed=0x%08X wValue=%u _iIvalue=%d",
		    static_cast<unsigned>(resp.statusCode),
		    outError.c_str(),
		    static_cast<unsigned long long>(activeGameId_),
		    static_cast<unsigned>(req.item.idx),
		    static_cast<unsigned>(req.item.iCreateInfo),
		    static_cast<unsigned>(req.item.iSeed),
		    static_cast<unsigned>(req.item.wValue),
		    vendorItem._iIvalue);
		RealmClientLog("INFO", "SHOP", "OP_SHOP_BUY_RESP rejected status=%u (%s)",
		    static_cast<unsigned>(resp.statusCode),
		    outError.c_str());
		return false;
	}

	ItemPack outPk {};
	CopyRealmToItemPack(resp.item, outPk);
	Player fallbackPlayer {};
	const Player &refPlayer = MyPlayer != nullptr ? *MyPlayer : (!Players.empty() ? Players[0] : fallbackPlayer);
	UnPackItem(outPk, refPlayer, outPurchasedItem, true);

	const auto respIdx = static_cast<_item_indexes>(SDL_SwapLE16(resp.item.idx));
	const uint16_t respCreateInfo = SDL_SwapLE16(resp.item.iCreateInfo);
	const uint32_t respSeed = SDL_SwapLE32(resp.item.iSeed);
	const uint32_t respDwBuff = resp.item.dwBuff;

	if (outPurchasedItem.isEmpty() || outPurchasedItem.IDidx != respIdx) {
		if (vendorItem.IDidx == respIdx) {
			outPurchasedItem = vendorItem;
		} else if (outPurchasedItem.isEmpty() && respIdx >= 0 && respIdx <= IDI_LAST && AllItemsList[static_cast<size_t>(respIdx)].iName != nullptr) {
			InitializeItem(outPurchasedItem, respIdx);
		} else if (outPurchasedItem.isEmpty()) {
			outPurchasedItem = vendorItem;
		}
		if (resp.item.bMDur > 0) {
			outPurchasedItem._iMaxDur = resp.item.bMDur;
			outPurchasedItem._iDurability = std::min<int>(resp.item.bDur, resp.item.bMDur);
		}
		if (resp.item.bMCh > 0) {
			outPurchasedItem._iMaxCharges = resp.item.bMCh;
			outPurchasedItem._iCharges = std::min<int>(resp.item.bCh, resp.item.bMCh);
		}
	}

	// Preserve exact server-minted provenance fields (idx, iCreateInfo, iSeed, dwBuff) for P1P2 item_ledger conservation.
	outPurchasedItem.IDidx = respIdx;
	outPurchasedItem._iCreateInfo = respCreateInfo;
	outPurchasedItem._iSeed = respSeed;
	outPurchasedItem.dwBuff = respDwBuff;
	outPurchasedItem._iStatFlag = (!Players.empty() && MyPlayerId < Players.size()) ? Players[MyPlayerId].CanUseItem(outPurchasedItem) : true;
	if ((resp.item.bId & 1U) != 0U || vendorItem._iIdentified) {
		outPurchasedItem._iIdentified = true;
	}
	RecordOwnedItemUid(resp.item, resp.itemUid);

	RealmTraceLog("[SHOP_BUY] OK uid=%llu cost=%u remaining=%d idx=%u seed=0x%08X",
	    static_cast<unsigned long long>(resp.itemUid),
	    static_cast<unsigned>(resp.goldCost),
	    static_cast<int>(resp.remainingGold),
	    static_cast<unsigned>(resp.item.idx),
	    static_cast<unsigned>(resp.item.iSeed));
	RealmClientLog("INFO", "SHOP", "OP_SHOP_BUY_RESP OK uid=%llu cost=%u remaining=%d idx=%u seed=0x%08X",
	    static_cast<unsigned long long>(resp.itemUid),
	    static_cast<unsigned>(resp.goldCost),
	    static_cast<int>(resp.remainingGold),
	    static_cast<unsigned>(resp.item.idx),
	    static_cast<unsigned>(resp.item.iSeed));
	return true;
}

bool RealmClient::RequestItemRepair(
    const Item &damagedItem,
    bool isEquippedSlot,
    Item &outRepairedItem,
    uint32_t &outGoldCost,
    int32_t &outRemainingGold,
    uint16_t &outStatus,
    std::string &outError)
{
	outRepairedItem.clear();
	outGoldCost = 0;
	outRemainingGold = 0;
	outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_MALFORMED_PACKET);
	outError.clear();

	if (!gbIsClosedRealm) {
		outError = "Closed Realm is not active";
		return false;
	}

	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (asyncItemTx_.IsInFlight()) {
		outError = "Item transaction in progress";
		return false;
	}
	WaitForPendingAsyncHeroSave();
	if (activeGameId_ == 0) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_GAME_NOT_FOUND);
		outError = "No active realm game session";
		RealmTraceLog("[SHOP_REPAIR] ABORT activeGameId=0 idx=%d", static_cast<int>(damagedItem.IDidx));
		return false;
	}
	if (damagedItem.isEmpty() || damagedItem.IDidx == IDI_NONE) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_SHOP_ITEM_INVALID);
		outError = "Invalid repair item";
		RealmTraceLog("[SHOP_REPAIR] ABORT empty/invalid item gameId=%llu idx=%d",
		    static_cast<unsigned long long>(activeGameId_), static_cast<int>(damagedItem.IDidx));
		return false;
	}

	std::string err;
	if (!EnsureAuthenticatedSession(err)) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_UNAUTHORIZED);
		outError = !err.empty() ? err : "Realm session disconnected";
		RealmTraceLog("[SHOP_REPAIR] AUTH_FAIL gameId=%llu idx=%d err='%s'",
		    static_cast<unsigned long long>(activeGameId_), static_cast<int>(damagedItem.IDidx), outError.c_str());
		return false;
	}
	if (currlevel != 0 || !EnsureServerFloorSynced(0, &err)) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION);
		outError = !err.empty() ? err : "Must be in Tristram to repair items";
		RealmTraceLog("[SHOP_REPAIR] FLOOR_GATE_BLOCKED currlevel=%u serverFloor=%u synced=%d err='%s'",
		    static_cast<unsigned>(currlevel), static_cast<unsigned>(currentServerFloor_),
		    serverFloorSynced_ ? 1 : 0, outError.c_str());
		return false;
	}

	ItemPack pk {};
	PackItem(pk, damagedItem, true);
	const int itemPrice = damagedItem._iIvalue > 0 ? damagedItem._iIvalue : damagedItem._ivalue;
	if (damagedItem.IDidx != IDI_GOLD && damagedItem.IDidx != IDI_EAR && itemPrice > 0) {
		pk.wValue = SDL_SwapLE16(static_cast<uint16_t>(std::min<int>(itemPrice, 65535)));
	}

	realm::ItemRepairRequestPayload req {};
	req.gameId = activeGameId_;
	CopyItemPackToRealm(pk, req.item);
	req.isEquippedSlot = isEquippedSlot ? 1U : 0U;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_ITEM_REPAIR_REQ, &req, sizeof(req), hdr, payload, err)) {
		const auto rxOp = static_cast<realm::RealmOpcode>(hdr.opcode);
		if (rxOp == realm::RealmOpcode::OP_ERROR_RESPONSE && payload.size() >= sizeof(realm::ErrorResponsePayload)) {
			realm::ErrorResponsePayload errResp {};
			std::memcpy(&errResp, payload.data(), sizeof(errResp));
			errResp.message[sizeof(errResp.message) - 1] = '\0';
			outStatus = errResp.statusCode;
			outError = errResp.message[0] != '\0'
			    ? errResp.message
			    : realm::StatusToString(static_cast<realm::RealmStatus>(outStatus));
		} else {
			outError = !err.empty() ? err : "Realm transport error";
		}
		RealmTraceLog("[SHOP_REPAIR] FAIL op=0x%04X rxOp=0x%04X status=%u gameId=%llu idx=%u ci=0x%04X seed=0x%08X wValue=%u dur=%u/%u equip=%u err='%s'",
		    static_cast<unsigned>(realm::RealmOpcode::OP_ITEM_REPAIR_REQ),
		    static_cast<unsigned>(hdr.opcode),
		    static_cast<unsigned>(outStatus),
		    static_cast<unsigned long long>(activeGameId_),
		    static_cast<unsigned>(req.item.idx),
		    static_cast<unsigned>(req.item.iCreateInfo),
		    static_cast<unsigned>(req.item.iSeed),
		    static_cast<unsigned>(req.item.wValue),
		    static_cast<unsigned>(req.item.bDur),
		    static_cast<unsigned>(req.item.bMDur),
		    static_cast<unsigned>(req.isEquippedSlot),
		    outError.c_str());
		RealmClientLog("WARN", "SHOP", "OP_ITEM_REPAIR_REQ failed rxOp=0x%04X status=%u err=%s",
		    static_cast<unsigned>(hdr.opcode), static_cast<unsigned>(outStatus), outError.c_str());
		return false;
	}

	const auto rxOp = static_cast<realm::RealmOpcode>(hdr.opcode);
	if (rxOp != realm::RealmOpcode::OP_ITEM_REPAIR_RESP || payload.size() < sizeof(realm::ItemRepairResponsePayload)) {
		outError = fmt::format("Unexpected repair response 0x{:04X}", static_cast<unsigned>(hdr.opcode));
		RealmTraceLog("[SHOP_REPAIR] UNEXPECTED_RESP rxOp=0x%04X len=%zu gameId=%llu idx=%u",
		    static_cast<unsigned>(hdr.opcode), payload.size(),
		    static_cast<unsigned long long>(activeGameId_), static_cast<unsigned>(req.item.idx));
		RealmClientLog("WARN", "SHOP", "OP_ITEM_REPAIR_REQ unexpected response opcode=0x%04X size=%zu", static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	realm::ItemRepairResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	outStatus = resp.statusCode;
	outGoldCost = resp.goldCost;
	outRemainingGold = resp.remainingGold;

	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
		RealmTraceLog("[SHOP_REPAIR] REJECTED status=%u (%s) gameId=%llu idx=%u ci=0x%04X seed=0x%08X dur=%u/%u",
		    static_cast<unsigned>(resp.statusCode),
		    outError.c_str(),
		    static_cast<unsigned long long>(activeGameId_),
		    static_cast<unsigned>(req.item.idx),
		    static_cast<unsigned>(req.item.iCreateInfo),
		    static_cast<unsigned>(req.item.iSeed),
		    static_cast<unsigned>(req.item.bDur),
		    static_cast<unsigned>(req.item.bMDur));
		RealmClientLog("INFO", "SHOP", "OP_ITEM_REPAIR_RESP rejected status=%u (%s)",
		    static_cast<unsigned>(resp.statusCode),
		    outError.c_str());
		return false;
	}

	ItemPack outPk {};
	CopyRealmToItemPack(resp.repairedItem, outPk);
	Player fallbackPlayer {};
	const Player &refPlayer = MyPlayer != nullptr ? *MyPlayer : (!Players.empty() ? Players[0] : fallbackPlayer);
	UnPackItem(outPk, refPlayer, outRepairedItem, true);
	if (outRepairedItem.isEmpty()) {
		outRepairedItem = damagedItem;
		outRepairedItem._iDurability = outRepairedItem._iMaxDur;
	}
	outRepairedItem._iStatFlag = (!Players.empty() && MyPlayerId < Players.size()) ? Players[MyPlayerId].CanUseItem(outRepairedItem) : true;

	RealmTraceLog("[SHOP_REPAIR] OK cost=%u mult=%u remaining=%d dur=%d/%d",
	    static_cast<unsigned>(resp.goldCost),
	    static_cast<unsigned>(resp.repairMultiplierPermille),
	    static_cast<int>(resp.remainingGold),
	    outRepairedItem._iDurability,
	    outRepairedItem._iMaxDur);
	RealmClientLog("INFO", "SHOP", "OP_ITEM_REPAIR_RESP OK cost=%u mult=%u remaining=%d dur=%d/%d",
	    static_cast<unsigned>(resp.goldCost),
	    static_cast<unsigned>(resp.repairMultiplierPermille),
	    static_cast<int>(resp.remainingGold),
	    outRepairedItem._iDurability,
	    outRepairedItem._iMaxDur);
	return true;
}

bool RealmClient::RequestShopSell(
    const Item &soldItem,
    uint32_t &outGoldEarned,
    int32_t &outRemainingGold,
    uint64_t &outRetiredUid,
    uint16_t &outStatus,
    std::string &outError)
{
	outGoldEarned = 0;
	outRemainingGold = 0;
	outRetiredUid = 0;
	outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_MALFORMED_PACKET);
	outError.clear();

	if (!gbIsClosedRealm) {
		outError = "Closed Realm is not active";
		return false;
	}

	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (asyncItemTx_.IsInFlight()) {
		outError = "Item transaction in progress";
		return false;
	}
	WaitForPendingAsyncHeroSave();
	if (activeGameId_ == 0) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_GAME_NOT_FOUND);
		outError = "No active realm game session";
		RealmTraceLog("[SHOP_SELL] ABORT activeGameId=0 idx=%d", static_cast<int>(soldItem.IDidx));
		return false;
	}
	if (soldItem.isEmpty() || soldItem.IDidx == IDI_NONE || soldItem.IDidx == IDI_GOLD) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_SHOP_ITEM_INVALID);
		outError = "Invalid sell item";
		RealmTraceLog("[SHOP_SELL] ABORT empty/invalid item gameId=%llu idx=%d",
		    static_cast<unsigned long long>(activeGameId_), static_cast<int>(soldItem.IDidx));
		return false;
	}

	std::string err;
	if (!EnsureAuthenticatedSession(err)) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_UNAUTHORIZED);
		outError = !err.empty() ? err : "Realm session disconnected";
		RealmTraceLog("[SHOP_SELL] AUTH_FAIL gameId=%llu idx=%d err='%s'",
		    static_cast<unsigned long long>(activeGameId_), static_cast<int>(soldItem.IDidx), outError.c_str());
		return false;
	}
	if (currlevel != 0 || !EnsureServerFloorSynced(0, &err)) {
		outStatus = static_cast<uint16_t>(realm::RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION);
		outError = !err.empty() ? err : "Must be in Tristram to sell to vendors";
		RealmTraceLog("[SHOP_SELL] FLOOR_GATE_BLOCKED currlevel=%u serverFloor=%u synced=%d err='%s'",
		    static_cast<unsigned>(currlevel), static_cast<unsigned>(currentServerFloor_),
		    serverFloorSynced_ ? 1 : 0, outError.c_str());
		return false;
	}

	ItemPack pk {};
	PackItem(pk, soldItem, true);
	const int itemPrice = (soldItem._iIdentified && soldItem._iIvalue > 0) ? soldItem._iIvalue : soldItem._ivalue;
	if (soldItem.IDidx != IDI_GOLD && soldItem.IDidx != IDI_EAR && itemPrice > 0) {
		pk.wValue = SDL_SwapLE16(static_cast<uint16_t>(std::min<int>(itemPrice, 65535)));
	}

	realm::ShopSellRequestPayload req {};
	req.gameId = activeGameId_;
	CopyItemPackToRealm(pk, req.item);
	req.reserved = 0;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(realm::RealmOpcode::OP_SHOP_SELL_REQ, &req, sizeof(req), hdr, payload, err)) {
		const auto rxOp = static_cast<realm::RealmOpcode>(hdr.opcode);
		if (rxOp == realm::RealmOpcode::OP_ERROR_RESPONSE && payload.size() >= sizeof(realm::ErrorResponsePayload)) {
			realm::ErrorResponsePayload errResp {};
			std::memcpy(&errResp, payload.data(), sizeof(errResp));
			errResp.message[sizeof(errResp.message) - 1] = '\0';
			outStatus = errResp.statusCode;
			outError = errResp.message[0] != '\0'
			    ? errResp.message
			    : realm::StatusToString(static_cast<realm::RealmStatus>(outStatus));
		} else {
			outError = !err.empty() ? err : "Realm transport error";
		}
		RealmTraceLog("[SHOP_SELL] FAIL op=0x%04X rxOp=0x%04X status=%u gameId=%llu idx=%u ci=0x%04X seed=0x%08X wValue=%u err='%s'",
		    static_cast<unsigned>(realm::RealmOpcode::OP_SHOP_SELL_REQ),
		    static_cast<unsigned>(hdr.opcode),
		    static_cast<unsigned>(outStatus),
		    static_cast<unsigned long long>(activeGameId_),
		    static_cast<unsigned>(req.item.idx),
		    static_cast<unsigned>(req.item.iCreateInfo),
		    static_cast<unsigned>(req.item.iSeed),
		    static_cast<unsigned>(req.item.wValue),
		    outError.c_str());
		RealmClientLog("WARN", "SHOP", "OP_SHOP_SELL_REQ failed rxOp=0x%04X status=%u err=%s",
		    static_cast<unsigned>(hdr.opcode), static_cast<unsigned>(outStatus), outError.c_str());
		return false;
	}

	const auto rxOp = static_cast<realm::RealmOpcode>(hdr.opcode);
	if (rxOp != realm::RealmOpcode::OP_SHOP_SELL_RESP || payload.size() < sizeof(realm::ShopSellResponsePayload)) {
		outError = fmt::format("Unexpected sell response 0x{:04X}", static_cast<unsigned>(hdr.opcode));
		RealmTraceLog("[SHOP_SELL] UNEXPECTED_RESP rxOp=0x%04X len=%zu gameId=%llu idx=%u",
		    static_cast<unsigned>(hdr.opcode), payload.size(),
		    static_cast<unsigned long long>(activeGameId_), static_cast<unsigned>(req.item.idx));
		RealmClientLog("WARN", "SHOP", "OP_SHOP_SELL_REQ unexpected response opcode=0x%04X size=%zu", static_cast<unsigned>(hdr.opcode), payload.size());
		return false;
	}

	realm::ShopSellResponsePayload resp {};
	std::memcpy(&resp, payload.data(), sizeof(resp));
	outStatus = resp.statusCode;
	outGoldEarned = resp.goldEarned;
	outRemainingGold = resp.remainingGold;
	outRetiredUid = resp.retiredUid;

	if (static_cast<realm::RealmStatus>(resp.statusCode) != realm::RealmStatus::OK) {
		outError = realm::StatusToString(static_cast<realm::RealmStatus>(resp.statusCode));
		RealmTraceLog("[SHOP_SELL] REJECTED status=%u (%s) gameId=%llu idx=%u ci=0x%04X seed=0x%08X",
		    static_cast<unsigned>(resp.statusCode),
		    outError.c_str(),
		    static_cast<unsigned long long>(activeGameId_),
		    static_cast<unsigned>(req.item.idx),
		    static_cast<unsigned>(req.item.iCreateInfo),
		    static_cast<unsigned>(req.item.iSeed));
		RealmClientLog("INFO", "SHOP", "OP_SHOP_SELL_RESP rejected status=%u (%s)",
		    static_cast<unsigned>(resp.statusCode),
		    outError.c_str());
		return false;
	}

	RealmTraceLog("[SHOP_SELL] OK retiredUid=%llu earned=%u remaining=%d idx=%u seed=0x%08X",
	    static_cast<unsigned long long>(resp.retiredUid),
	    static_cast<unsigned>(resp.goldEarned),
	    static_cast<int>(resp.remainingGold),
	    static_cast<unsigned>(req.item.idx),
	    static_cast<unsigned>(req.item.iSeed));
	RealmClientLog("INFO", "SHOP", "OP_SHOP_SELL_RESP OK retiredUid=%llu earned=%u remaining=%d idx=%u seed=0x%08X",
	    static_cast<unsigned long long>(resp.retiredUid),
	    static_cast<unsigned>(resp.goldEarned),
	    static_cast<int>(resp.remainingGold),
	    static_cast<unsigned>(req.item.idx),
	    static_cast<unsigned>(req.item.iSeed));
	return true;
}

uint32_t GetClosedRealmTotalGold(const Player &player)
{
	const uint32_t invGold = player._pGold > 0 ? static_cast<uint32_t>(player._pGold) : 0U;
	return invGold + GetPhysicalStashGoldTotal();
}

namespace {
bool sgbClosedRealmExitSaved = false;
} // namespace

void ResetClosedRealmExitSaveFlag()
{
	sgbClosedRealmExitSaved = false;
}

void FlushClosedRealmExitSave(const char *reason)
{
	if (!gbIsClosedRealm || sgbClosedRealmExitSaved)
		return;
	if (Players.empty() || MyPlayer == nullptr)
		return;

	SaveHeroSpellPrefs(*MyPlayer);

	// Never save mid-flight: drain any pending async item pickup/drop RPC first
	// without firing a redundant nested pfile_update() before the full exit save.
	GetRealmClient().WaitForPendingAsyncItemRpc(/*flushDeferredSave=*/false);

	// If an unexpected in-game disconnect is already pending, settle cursor locally and
	// skip live in-game saves — InitMulti will perform at most one Lobby OP_HERO_SAVE_REQ
	// within the server's 10-second post-disconnect window.
	if (GetRealmClient().HasInGameDisconnectPending()) {
		sgbClosedRealmExitSaved = true;
		SettleClosedRealmHoldItemForExit(*MyPlayer);
		if (GetRealmClient().GetActiveCharId() != 0
		    && MyPlayer->_pName[0] != '\0'
		    && MyPlayer->_pLevel >= 1
		    && MyPlayer->plractive) {
			std::string backupPath;
			std::string backupErr;
			if (pfile_export_local_backup(*MyPlayer, &backupPath, &backupErr)) {
				RealmTraceLog("[BACKUP] Exported local backup on disconnect exit: %s", backupPath.c_str());
			} else {
				RealmTraceLog("[BACKUP] Local backup on disconnect exit failed: %s", backupErr.c_str());
			}
		}
		PlayerPack finalPack {};
		PackPlayer(finalPack, *MyPlayer);
		GetRealmClient().StagePostDisconnectExitSave(GetRealmClient().GetActiveCharId(), finalPack);
		if (Stash.dirty) {
			GetRealmClient().StagePostDisconnectStashSave();
		}
		return;
	}

	sgbClosedRealmExitSaved = true;
	GetRealmClient().WaitForPendingAsyncHeroSave();
	SettleClosedRealmHoldItemForExit(*MyPlayer);
	RealmTraceLog("[SAVE_EXIT] reason=%s currlevel=%d xp=%u gold=%d activeGameId=%llu",
	    reason != nullptr ? reason : "unknown",
	    static_cast<int>(currlevel),
	    static_cast<unsigned>(MyPlayer->_pExperience),
	    MyPlayer->_pGold,
	    static_cast<unsigned long long>(GetRealmClient().GetActiveGameId()));
	pfile_write_hero(/*writeGameData=*/false);
	if (GetRealmClient().GetActiveCharId() != 0
	    && MyPlayer->_pName[0] != '\0'
	    && MyPlayer->_pLevel >= 1
	    && MyPlayer->plractive) {
		std::string backupPath;
		std::string backupErr;
		if (pfile_export_local_backup(*MyPlayer, &backupPath, &backupErr)) {
			RealmTraceLog("[BACKUP] Exported local backup on clean exit: %s", backupPath.c_str());
		} else {
			RealmTraceLog("[BACKUP] Local backup on clean exit failed: %s", backupErr.c_str());
		}
	}
	sfile_write_stash();
	if (Stash.dirty) {
		GetRealmClient().StagePostDisconnectStashSave();
	}
}

bool IsClosedRealmItemRpcLocked()
{
	return gbIsClosedRealm && GetRealmClient().IsAsyncItemRpcInFlight();
}

bool DeductClosedRealmGold(Player &player, int goldCost)
{
	if (goldCost <= 0)
		return false;

	int remaining = goldCost;

	auto takeFromInv = [&](bool skipMaxPiles) {
		for (int i = 0; i < player._pNumInv && remaining > 0; i++) {
			Item &item = player.InvList[i];
			if (item._itype != ItemType::Gold || (skipMaxPiles && item._ivalue == MaxGold))
				continue;

			if (remaining < item._ivalue) {
				item._ivalue -= remaining;
				SetPlrHandGoldCurs(item);
				remaining = 0;
				break;
			}

			remaining -= item._ivalue;
			player.RemoveInvItem(i);
			i = -1;
		}
	};

	takeFromInv(true);
	if (remaining > 0)
		takeFromInv(false);

	player._pGold = CalculateGold(player);
	if (&player == MyPlayer) {
		GetRealmClient().SealLocalPlayerGuardStats();
	}

	bool spentFromStash = false;
	if (remaining > 0) {
		Stash.SetPage(0);
		auto takeFromStash = [&](bool skipMaxPiles) {
			for (int i = 0; i < static_cast<int>(Stash.stashList.size()) && remaining > 0; ++i) {
				Item &stack = Stash.stashList[i];
				if (stack.isEmpty() || stack._itype != ItemType::Gold)
					continue;
				if (skipMaxPiles && stack._ivalue == MaxGold)
					continue;

				spentFromStash = true;
				if (remaining < stack._ivalue) {
					stack._ivalue -= remaining;
					SetPlrHandGoldCurs(stack);
					Stash.dirty = true;
					remaining = 0;
					break;
				}

				remaining -= stack._ivalue;
				Stash.RemoveStashItem(static_cast<StashStruct::StashCell>(i));
				Stash.dirty = true;
				--i;
			}
		};

		takeFromStash(true);
		if (remaining > 0)
			takeFromStash(false);

		Stash.gold = 0;
		if (spentFromStash)
			Stash.dirty = true;
	}

	return spentFromStash;
}

void RealmClient::SetSlotCharId(uint32_t saveNum, uint64_t charId)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (saveNum < slotCharIds_.size())
		slotCharIds_[saveNum] = charId;
}

uint64_t RealmClient::GetSlotCharId(uint32_t saveNum) const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return saveNum < slotCharIds_.size() ? slotCharIds_[saveNum] : 0;
}

void RealmClient::ClearSlotCharIds()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	slotCharIds_.fill(0);
	slotHasCachedPack_.fill(false);
}

void RealmClient::CacheSlotHeroPack(uint32_t saveNum, const PlayerPack &pack)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (saveNum < slotHeroPacks_.size()) {
		slotHeroPacks_[saveNum] = pack;
		slotHasCachedPack_[saveNum] = true;
	}
}

bool RealmClient::GetFallbackHeroPack(uint32_t saveNum, uint64_t charId, PlayerPack &outPack)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (saveNum < slotHeroPacks_.size() && slotHasCachedPack_[saveNum]) {
		outPack = slotHeroPacks_[saveNum];
		return true;
	}
	for (std::size_t i = 0; i < slotCharIds_.size(); ++i) {
		if (slotCharIds_[i] == charId && slotHasCachedPack_[i]) {
			outPack = slotHeroPacks_[i];
			return true;
		}
	}
	if (saveNum < slotHeroSummaries_.size() && slotHeroSummaries_[saveNum].charId != 0) {
		const auto &sum = slotHeroSummaries_[saveNum];
		Player tempPlr {};
		const auto heroClass = (sum.heroClass <= static_cast<uint8_t>(HeroClass::Barbarian))
		    ? static_cast<HeroClass>(sum.heroClass)
		    : HeroClass::Warrior;
		CreatePlayer(tempPlr, heroClass);
		std::snprintf(tempPlr._pName, sizeof(tempPlr._pName), "%s", sum.name);
		tempPlr._pLevel = std::clamp<int8_t>(sum.level, 1, 50);
		if (sum.baseStr > 0)
			tempPlr._pBaseStr = sum.baseStr;
		if (sum.baseMag > 0)
			tempPlr._pBaseMag = sum.baseMag;
		if (sum.baseDex > 0)
			tempPlr._pBaseDex = sum.baseDex;
		if (sum.baseVit > 0)
			tempPlr._pBaseVit = sum.baseVit;
		tempPlr._pGold = CalculateGold(tempPlr);
		PackPlayer(outPack, tempPlr);
		slotHeroPacks_[saveNum] = outPack;
		slotHasCachedPack_[saveNum] = true;
		return true;
	}
	return false;
}

bool RealmClient::GetSlotHeroSummary(uint32_t saveNum, realm::HeroSummaryInfo &outSummary) const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	bool found = false;
	outSummary = realm::HeroSummaryInfo {};
	if (saveNum < slotHeroSummaries_.size() && slotHeroSummaries_[saveNum].charId != 0) {
		outSummary = slotHeroSummaries_[saveNum];
		found = true;
	}
	if (saveNum < slotHasCachedPack_.size() && slotHasCachedPack_[saveNum]) {
		const PlayerPack &pack = slotHeroPacks_[saveNum];
		if (!found) {
			outSummary.charId = slotCharIds_[saveNum];
			outSummary.heroClass = static_cast<uint8_t>(pack.pClass);
		}
		if (pack.pName[0] != '\0')
			std::snprintf(outSummary.name, sizeof(outSummary.name), "%s", pack.pName);
		if (pack.pLevel > 0)
			outSummary.level = static_cast<uint8_t>(std::clamp<int>(pack.pLevel, 1, 50));
		found = true;
	}
	return found;
}

void RealmClient::WriteLocalCharacterBackup(const PlayerPack &pack)
{
	// Beta v0.9f: Automatic local .dxe_bak backup writes are paused (write-only redundant mirror;
	// zero runtime paths read .dxe_bak, and Server-Vault remains authoritative).
	// Existing user files in diasurgical/devilution are never modified or deleted.
	(void)pack;
}

bool RealmClient::SendRawRpc(
    realm::RealmOpcode reqOpcode,
    const void *reqPayload,
    uint32_t reqLen,
    realm::RealmOpcode expectedRespOpcode,
    void *outResp,
    uint32_t outRespLen)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	std::string err;
	if (!EnsureAuthenticatedSession(err))
		return false;

	realm::RealmPacketHeader hdr {};
	std::vector<uint8_t> payload;
	if (!SendAndReceive(reqOpcode, reqPayload, reqLen, hdr, payload, err))
		return false;

	if (static_cast<realm::RealmOpcode>(hdr.opcode) != expectedRespOpcode || payload.size() < outRespLen)
		return false;

	if (outResp != nullptr && outRespLen > 0)
		std::memcpy(outResp, payload.data(), outRespLen);
	return true;
}

const char *GetLastRealmTraceStep() noexcept
{
	return gLastRealmTraceStep;
}

namespace {

std::string GetExecutableDirectoryPath()
{
#ifdef _WIN32
	char modPath[MAX_PATH] {};
	const DWORD len = GetModuleFileNameA(nullptr, modPath, MAX_PATH);
	if (len > 0 && len < MAX_PATH) {
		std::string dir(modPath, len);
		const std::size_t slash = dir.find_last_of("\\/");
		if (slash != std::string::npos)
			return dir.substr(0, slash + 1);
	}
#endif
	return {};
}

std::string ResolveSingleLogFilePath(const char *fileName)
{
	const std::string exeDir = GetExecutableDirectoryPath();
	if (!exeDir.empty())
		return exeDir + fileName;
	const std::string prefDir = paths::PrefPath();
	if (!prefDir.empty())
		return prefDir + fileName;
	const std::string baseDir = paths::BasePath();
	if (!baseDir.empty())
		return baseDir + fileName;
	return std::string(fileName);
}

#ifdef _WIN32
void AppendLogLineToCandidatePaths(const char *fileName, const char *text)
{
	const std::string primary = ResolveSingleLogFilePath(fileName);
	if (std::FILE *fp = std::fopen(primary.c_str(), "a")) {
		std::fputs(text, fp);
		std::fflush(fp);
		std::fclose(fp);
		return;
	}
	if (std::FILE *fp = std::fopen(fileName, "a")) {
		std::fputs(text, fp);
		std::fflush(fp);
		std::fclose(fp);
	}
}
#endif

void WriteRealmTraceLine(const char *text)
{
	static std::mutex traceMutex;
	static bool initialized = false;
	static bool capReached = false;
	static size_t bytesWritten = 0;
	static std::string tracePath;
	constexpr size_t kMaxRealmTraceBytes = 128U * 1024U;

	std::lock_guard<std::mutex> lock(traceMutex);
	if (capReached)
		return;

	if (!initialized) {
		initialized = true;
		tracePath = ResolveSingleLogFilePath("dxe_realm_trace.log");
		std::FILE *fp = std::fopen(tracePath.c_str(), "wb");
		if (fp == nullptr && tracePath != "dxe_realm_trace.log") {
			tracePath = "dxe_realm_trace.log";
			fp = std::fopen(tracePath.c_str(), "wb");
		}
		if (fp != nullptr) {
			std::fclose(fp);
		}
	}

	const size_t lineLen = std::strlen(text);
	if (bytesWritten + lineLen > kMaxRealmTraceBytes) {
		capReached = true;
		if (std::FILE *fp = std::fopen(tracePath.c_str(), "ab")) {
			static constexpr char kCapMsg[] = "[TRACE] Log capped at 128 KB for this session.\n";
			std::fwrite(kCapMsg, 1, sizeof(kCapMsg) - 1, fp);
			std::fflush(fp);
			std::fclose(fp);
		}
		return;
	}

	if (std::FILE *fp = std::fopen(tracePath.c_str(), "ab")) {
		std::fwrite(text, 1, lineLen, fp);
		std::fflush(fp);
		std::fclose(fp);
		bytesWritten += lineLen;
	}
}

#ifdef _WIN32
LONG WINAPI DxEternityUnhandledExceptionFilter(EXCEPTION_POINTERS *exInfo)
{
	const DWORD exCode = (exInfo != nullptr && exInfo->ExceptionRecord != nullptr)
	    ? exInfo->ExceptionRecord->ExceptionCode
	    : 0;
	const uintptr_t exAddr = (exInfo != nullptr && exInfo->ExceptionRecord != nullptr)
	    ? reinterpret_cast<uintptr_t>(exInfo->ExceptionRecord->ExceptionAddress)
	    : 0;
	const uintptr_t exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));

	auto ResolveModuleAndOffset = [exeBase](uintptr_t addr, char *modNameBuf, size_t modNameBufSize, uintptr_t &outModBase, uintptr_t &outRva) {
		std::snprintf(modNameBuf, modNameBufSize, "<unknown>");
		outModBase = exeBase;
		outRva = (addr >= exeBase) ? (addr - exeBase) : addr;
		HMODULE hMod = nullptr;
		if (addr != 0
		    && GetModuleHandleExA(
		        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		        reinterpret_cast<LPCSTR>(addr), &hMod)
		    && hMod != nullptr) {
			outModBase = reinterpret_cast<uintptr_t>(hMod);
			outRva = (addr >= outModBase) ? (addr - outModBase) : addr;
			char fullPath[MAX_PATH] {};
			const DWORD len = GetModuleFileNameA(hMod, fullPath, MAX_PATH);
			if (len > 0 && len < MAX_PATH) {
				const char *baseName = fullPath;
				for (const char *p = fullPath; *p != '\0'; ++p) {
					if (*p == '\\' || *p == '/')
						baseName = p + 1;
				}
				std::snprintf(modNameBuf, modNameBufSize, "%s", baseName);
			}
		}
	};

	char faultModName[128] {};
	uintptr_t faultModBase = exeBase;
	uintptr_t faultOffset = (exAddr >= exeBase) ? (exAddr - exeBase) : exAddr;
	ResolveModuleAndOffset(exAddr, faultModName, sizeof(faultModName), faultModBase, faultOffset);

	uint64_t rRip = 0, rRsp = 0, rRbp = 0, rRax = 0, rRbx = 0, rRcx = 0, rRdx = 0, rRsi = 0, rRdi = 0, rR8 = 0, rR9 = 0;
#if defined(_M_X64) || defined(__x86_64__)
	if (exInfo != nullptr && exInfo->ContextRecord != nullptr) {
		rRip = exInfo->ContextRecord->Rip;
		rRsp = exInfo->ContextRecord->Rsp;
		rRbp = exInfo->ContextRecord->Rbp;
		rRax = exInfo->ContextRecord->Rax;
		rRbx = exInfo->ContextRecord->Rbx;
		rRcx = exInfo->ContextRecord->Rcx;
		rRdx = exInfo->ContextRecord->Rdx;
		rRsi = exInfo->ContextRecord->Rsi;
		rRdi = exInfo->ContextRecord->Rdi;
		rR8 = exInfo->ContextRecord->R8;
		rR9 = exInfo->ContextRecord->R9;
	}
#endif

	void *frames[16] {};
	const USHORT capturedFrames = CaptureStackBackTrace(0, 16, frames, nullptr);
	char stackBuf[2048] {};
	size_t stackPos = 0;
	for (USHORT i = 0; i < capturedFrames && stackPos + 96 < sizeof(stackBuf); ++i) {
		const uintptr_t frameAddr = reinterpret_cast<uintptr_t>(frames[i]);
		char frameModName[128] {};
		uintptr_t frameModBase = 0;
		uintptr_t frameRva = 0;
		ResolveModuleAndOffset(frameAddr, frameModName, sizeof(frameModName), frameModBase, frameRva);
		const int n = std::snprintf(
		    stackBuf + stackPos,
		    sizeof(stackBuf) - stackPos,
		    "  #%02u 0x%016llX (%s+0x%llX)\n",
		    static_cast<unsigned>(i),
		    static_cast<unsigned long long>(frameAddr),
		    frameModName,
		    static_cast<unsigned long long>(frameRva));
		if (n > 0)
			stackPos += static_cast<size_t>(n);
	}

	char report[4096] {};
	std::snprintf(report, sizeof(report),
	    "=== DX:Eternity Crash Report ===\n"
	    "ExceptionCode:    0x%08lX\n"
	    "ExceptionAddress: 0x%016llX (%s+0x%llX)\n"
	    "FaultModuleBase:  0x%016llX\n"
	    "ExeModuleBase:    0x%016llX\n"
	    "RIP=0x%016llX RSP=0x%016llX RBP=0x%016llX\n"
	    "RAX=0x%016llX RBX=0x%016llX RCX=0x%016llX RDX=0x%016llX\n"
	    "RSI=0x%016llX RDI=0x%016llX R8 =0x%016llX R9 =0x%016llX\n"
	    "LastTraceStep:    %s\n"
	    "StackTrace (%u frames):\n%s",
	    static_cast<unsigned long>(exCode),
	    static_cast<unsigned long long>(exAddr),
	    faultModName,
	    static_cast<unsigned long long>(faultOffset),
	    static_cast<unsigned long long>(faultModBase),
	    static_cast<unsigned long long>(exeBase),
	    static_cast<unsigned long long>(rRip),
	    static_cast<unsigned long long>(rRsp),
	    static_cast<unsigned long long>(rRbp),
	    static_cast<unsigned long long>(rRax),
	    static_cast<unsigned long long>(rRbx),
	    static_cast<unsigned long long>(rRcx),
	    static_cast<unsigned long long>(rRdx),
	    static_cast<unsigned long long>(rRsi),
	    static_cast<unsigned long long>(rRdi),
	    static_cast<unsigned long long>(rR8),
	    static_cast<unsigned long long>(rR9),
	    GetLastRealmTraceStep(),
	    static_cast<unsigned>(capturedFrames),
	    stackBuf);

	AppendLogLineToCandidatePaths("dxe_crash.log", report);

	char msgBoxBuf[768] {};
	std::snprintf(msgBoxBuf, sizeof(msgBoxBuf),
	    "DevilutionX: Eternity encountered an unexpected crash.\n\n"
	    "Exception: 0x%08lX at %s+0x%llX\n"
	    "Last Step: %s\n\n"
	    "Crash details were written to dxe_crash.log.",
	    static_cast<unsigned long>(exCode),
	    faultModName,
	    static_cast<unsigned long long>(faultOffset),
	    GetLastRealmTraceStep());
	MessageBoxA(nullptr, msgBoxBuf, "DevilutionX: Eternity Crash", MB_OK | MB_ICONERROR);

	return EXCEPTION_EXECUTE_HANDLER;
}
#endif

} // namespace

void InstallDxEternityCrashHandler()
{
#ifdef _WIN32
	SetUnhandledExceptionFilter(DxEternityUnhandledExceptionFilter);
#endif
}

void RealmTraceLog(const char *fmt, ...)
{
	char msgBuf[1024] {};
	va_list args;
	va_start(args, fmt);
	std::vsnprintf(msgBuf, sizeof(msgBuf), fmt, args);
	va_end(args);

	std::snprintf(gLastRealmTraceStep, sizeof(gLastRealmTraceStep), "%s", msgBuf);

	const std::time_t nowSec = std::time(nullptr);
	std::tm tmBuf {};
#ifdef _WIN32
	gmtime_s(&tmBuf, &nowSec);
#else
	gmtime_r(&nowSec, &tmBuf);
#endif
	char ts[32] {};
	std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S UTC", &tmBuf);

	char lineBuf[1152] {};
	std::snprintf(lineBuf, sizeof(lineBuf), "[%s] %s\n", ts, msgBuf);
	WriteRealmTraceLine(lineBuf);
}

void RealmClientLog(const char *severity, const char *category, const char *fmt, ...)
{
	if (!gbIsClosedRealm)
		return;

	const std::string logPath = paths::PrefPath() + "dx-eternity-client-realm.log";
	std::FILE *fp = std::fopen(logPath.c_str(), "a");
	if (fp == nullptr)
		return;

	const std::time_t nowSec = std::time(nullptr);
	std::tm tmBuf {};
#ifdef _WIN32
	gmtime_s(&tmBuf, &nowSec);
#else
	gmtime_r(&nowSec, &tmBuf);
#endif
	char ts[32] {};
	std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S UTC", &tmBuf);

	std::fprintf(fp, "[%s] [%s] [%s] ", ts, severity, category);
	va_list args;
	va_start(args, fmt);
	std::vfprintf(fp, fmt, args);
	va_end(args);
	std::fprintf(fp, "\n");
	std::fclose(fp);
}

#ifdef REALM_CHAOS_TEST
void RunRealmChaosExploitTest(int exploitId)
{
	if (!gbIsClosedRealm || MyPlayerId < 0 || MyPlayerId >= MAX_PLRS)
		return;

	auto &plr = Players[MyPlayerId];
	switch (exploitId) {
	case 1: // [Ctrl+Alt+F5] Simulate Memory Trainer: +500,000 Gold & +50 Base Strength before Save
		plr._pGold += 500000;
		plr._pBaseStr = 250;
		RealmClientLog("WARN", "CHAOS_TEST", "Triggered Trainer Gold/Str mutation -> sending OP_HERO_SAVE_REQ (expect ERR_SAVE_AUDIT_FAILED=19)");
		pfile_write_hero();
		NetSendCmdString(1 << MyPlayerId, "[Chaos Test F5] Trainer Gold/Str mutation -> sent OP_HERO_SAVE_REQ");
		break;

	case 2: // [Ctrl+Alt+F6] Simulate Item Dupe Trainer: Clone Equipped Weapon (InvBody[4]) into InvList[0]
		plr.InvList[0] = plr.InvBody[INVLOC_HAND_LEFT];
		if (plr._pNumInv < 1)
			plr._pNumInv = 1;
		RealmClientLog("WARN", "CHAOS_TEST", "Triggered Equipped Item Clone -> sending OP_HERO_SAVE_REQ (expect ERR_SAVE_AUDIT_FAILED=19)");
		pfile_write_hero();
		NetSendCmdString(1 << MyPlayerId, "[Chaos Test F6] Cloned Weapon into InvList[0] -> sent OP_HERO_SAVE_REQ");
		break;

	case 3: // [Ctrl+Alt+F7] Simulate 1-Shot God-Mode Boss Kill Packet (combatDurationMs=10ms, maxSingleHitDealt=99999)
	{
		devilution::realm::MonsterDropRequestPayload fakeKill {};
		fakeKill.gameId = GetRealmClient().GetActiveGameId();
		fakeKill.currlevel = currlevel;
		fakeKill.tileX = static_cast<uint8_t>(std::clamp<int>(plr.position.tile.x, 0, MAXDUNX - 1));
		fakeKill.tileY = static_cast<uint8_t>(std::clamp<int>(plr.position.tile.y, 0, MAXDUNY - 1));
		fakeKill.isUniqueMonster = 0;
		fakeKill.monsterIndex = 0;
		fakeKill.monsterTypeOrUid = MT_DIABLO;
		fakeKill.totalDamageDealt = 99999;
		fakeKill.maxSingleHitDealt = 99999;
		fakeKill.combatDurationMs = 10; // Impossible 10ms kill!
		devilution::realm::MonsterOrChestDropResponsePayload resp {};
		GetRealmClient().SendRawRpc(
		    devilution::realm::RealmOpcode::OP_MONSTER_DROP_REQ, &fakeKill, sizeof(fakeKill),
		    devilution::realm::RealmOpcode::OP_MONSTER_DROP_RESP, &resp, sizeof(resp));
		RealmClientLog("WARN", "CHAOS_TEST", "Sent 1-Shot Diablo Kill RPC -> server returned statusCode=%u (expect ERR_ANOMALY_TTK_VIOLATION=16)", resp.statusCode);
		NetSendCmdString(1 << MyPlayerId, fmt::format("[Chaos Test F7] 1-Shot Diablo Kill RPC -> status={} (expect 16)", resp.statusCode).c_str());
		break;
	}

	case 4: // [Ctrl+Alt+F8] Simulate Maphack / Town-to-Hell-16 Floor Warp Packet
	{
		devilution::realm::FloorTransitionRequestPayload fakeWarp {
			GetRealmClient().GetActiveGameId(),
			currlevel,
			16,
			40,
			40
		};
		devilution::realm::FloorTransitionResponsePayload resp {};
		GetRealmClient().SendRawRpc(
		    devilution::realm::RealmOpcode::OP_FLOOR_TRANSITION_REQ, &fakeWarp, sizeof(fakeWarp),
		    devilution::realm::RealmOpcode::OP_FLOOR_TRANSITION_RESP, &resp, sizeof(resp));
		RealmClientLog("WARN", "CHAOS_TEST", "Sent illegal Floor Warp %u->16 -> server returned statusCode=%u (expect ERR_ANOMALY_FLOOR_GATE_VIOLATION=18)", currlevel, resp.statusCode);
		NetSendCmdString(1 << MyPlayerId, fmt::format("[Chaos Test F8] Illegal Floor Warp {}->16 -> status={} (expect 18)", currlevel, resp.statusCode).c_str());
		break;
	}

	case 5: // [Ctrl+Alt+F9] Simulate Forged Ground Item Pickup Packet
	{
		devilution::realm::ItemPickupRequestPayload fakePickup {};
		fakePickup.gameId = GetRealmClient().GetActiveGameId();
		fakePickup.itemUid = 0xDEADBEEFULL;
		fakePickup.currlevel = currlevel;
		fakePickup.tileX = static_cast<uint8_t>(std::clamp<int>(plr.position.tile.x, 0, MAXDUNX - 1));
		fakePickup.tileY = static_cast<uint8_t>(std::clamp<int>(plr.position.tile.y, 0, MAXDUNY - 1));
		fakePickup.iSeed = 0x1337BEEFU;
		fakePickup.idx = 10;
		fakePickup.iCreateInfo = 1;
		devilution::realm::ItemPickupResponsePayload resp {};
		GetRealmClient().SendRawRpc(
		    devilution::realm::RealmOpcode::OP_ITEM_PICKUP_REQ, &fakePickup, sizeof(fakePickup),
		    devilution::realm::RealmOpcode::OP_ITEM_PICKUP_RESP, &resp, sizeof(resp));
		RealmClientLog("WARN", "CHAOS_TEST", "Sent Forged Item Pickup RPC -> server returned statusCode=%u (expect ERR_ITEM_NOT_ON_GROUND=15)", resp.statusCode);
		NetSendCmdString(1 << MyPlayerId, fmt::format("[Chaos Test F9] Forged Item Pickup RPC -> status={} (expect 15)", resp.statusCode).c_str());
		break;
	}

	case 6: // [Ctrl+Alt+F10] Simulate Unbacked Stash Gold Injection (> 300k hard cap)
	{
		devilution::realm::StashDataHeader fakeStash { 0, 0, 999999U };
		devilution::realm::StashSaveResponsePayload resp {};
		GetRealmClient().SendRawRpc(
		    devilution::realm::RealmOpcode::OP_STASH_SAVE_REQ, &fakeStash, sizeof(fakeStash),
		    devilution::realm::RealmOpcode::OP_STASH_SAVE_RESP, &resp, sizeof(resp));
		RealmClientLog("WARN", "CHAOS_TEST", "Sent Over-Cap Stash Gold Save RPC -> server returned statusCode=%u (expect ERR_SAVE_AUDIT_FAILED=19)", resp.statusCode);
		NetSendCmdString(1 << MyPlayerId, fmt::format("[Chaos Test F10] Over-Cap Stash Gold RPC -> status={} (expect 19)", resp.statusCode).c_str());
		break;
	}
	}
}
#endif

} // namespace devilution
