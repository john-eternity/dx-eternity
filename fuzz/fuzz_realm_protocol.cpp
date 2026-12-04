#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include <SDL_log.h>
#include <fuzzer/FuzzedDataProvider.h>
#include <sodium.h>

#include "diablo.h"
#include "dvlnet/frame_queue.h"
#include "dvlnet/packet.h"
#include "init.h"
#include "items.h"
#include "levels/gendung.h"
#include "multi.h"
#include "net/realm_client.h"
#include "net/realm_protocol.hpp"
#include "net/realm_session_inbox.hpp"
#include "options.h"
#include "pack.h"
#include "player.h"
#include "realm/dx_eternity_guard.h"
#include "utils/paths.h"

namespace devilution {
namespace {

bool gInitialized = false;

void EnsureInitialized()
{
	if (gInitialized)
		return;
	gInitialized = true;
	HeadlessMode = true;
	SDL_LogSetAllPriority(SDL_LOG_PRIORITY_CRITICAL);
	sgOptions.Graphics.hardwareCursor.SetValue(false);
	(void)sodium_init();
	paths::SetPrefPath("/tmp/dx-eternity-fuzz-pref/");
	const char *envAssets = std::getenv("DX_FUZZ_ASSETS_DIR");
	if (envAssets != nullptr && envAssets[0] != '\0') {
		paths::SetAssetsPath(envAssets);
	}
#ifdef DX_FUZZ_ASSETS_DIR
	else {
		paths::SetAssetsPath(DX_FUZZ_ASSETS_DIR);
	}
#endif
	Players.resize(MAX_PLRS);
	MyPlayerId = 0;
	MyPlayer = &Players[0];
	gbIsMultiplayer = true;
	gbIsClosedRealm = false;
	gbIsHellfire = false;
	currlevel = 1;
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	ClearUniqueItemFlags();
	InitItems();
	std::memset(dItem, 0, sizeof(dItem));
	std::memset(dPiece, 0, sizeof(dPiece));
	std::memset(dObject, 0, sizeof(dObject));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	std::memset(dMonster, 0, sizeof(dMonster));
}

void FuzzParseRealmHostPort(FuzzedDataProvider &fdp)
{
	const uint16_t defaultPort = fdp.ConsumeIntegral<uint16_t>();
	const std::string input = fdp.ConsumeRemainingBytesAsString();
	std::string outHost;
	uint16_t outPort = 0;
	(void)RealmClient::ParseRealmHostPort(input, defaultPort, outHost, outPort);
}

void FuzzRealmPlayerPackConversion(FuzzedDataProvider &fdp)
{
	const uint8_t diffRaw = fdp.ConsumeIntegralInRange<uint8_t>(0, 3);
	const bool isHellfire = fdp.ConsumeBool();
	const bool isClosedRealm = fdp.ConsumeBool();

	realm::RealmPlayerPack wirePack {};
	const std::vector<uint8_t> raw = fdp.ConsumeBytes<uint8_t>(sizeof(wirePack));
	if (!raw.empty()) {
		std::memcpy(&wirePack, raw.data(), std::min(raw.size(), sizeof(wirePack)));
	}

	sgGameInitInfo.nDifficulty = static_cast<_difficulty>(diffRaw);
	gbIsHellfire = isHellfire;
	gbIsClosedRealm = isClosedRealm;
	gbIsMultiplayer = true;
	ClearUniqueItemFlags();
	InitItems();

	PlayerPack clientPack {};
	ConvertRealmPackToClientPack(wirePack, clientPack);

	Player &player = Players[0];
	UnPackPlayer(clientPack, player);

	PlayerPack repacked {};
	PackPlayer(repacked, player);

	realm::RealmPlayerPack wireRoundTrip {};
	ConvertClientPackToRealmPack(repacked, wireRoundTrip);

	gbIsClosedRealm = false;
}

void FuzzSessionInboxAndChatMerge(FuzzedDataProvider &fdp)
{
	InGameSessionInboxBuffer inbox;
	const uint8_t pushCount = fdp.ConsumeIntegralInRange<uint8_t>(0, 8);
	for (uint8_t i = 0; i < pushCount && fdp.remaining_bytes() > 0; ++i) {
		realm::ChatMessageEntry entry {};
		const std::vector<uint8_t> raw = fdp.ConsumeBytes<uint8_t>(sizeof(entry));
		if (!raw.empty()) {
			std::memcpy(&entry, raw.data(), std::min(raw.size(), sizeof(entry)));
		}
		entry.senderName[sizeof(entry.senderName) - 1] = '\0';
		entry.text[sizeof(entry.text) - 1] = '\0';
		(void)inbox.Push(entry);
	}

	const std::vector<realm::ChatMessageEntry> drained = inbox.Drain();

	std::vector<uint64_t> existingIds;
	const uint8_t idCount = fdp.ConsumeIntegralInRange<uint8_t>(0, 16);
	existingIds.reserve(idCount);
	for (uint8_t i = 0; i < idCount && fdp.remaining_bytes() >= sizeof(uint64_t); ++i) {
		existingIds.push_back(fdp.ConsumeIntegral<uint64_t>());
	}
	const bool hasClearedWatermark = fdp.ConsumeBool();
	const uint64_t clearedWatermark = fdp.ConsumeIntegral<uint64_t>();
	const auto merged = FilterSessionInboxForLobbyMerge(drained, existingIds, hasClearedWatermark, clearedWatermark);
	(void)merged;
	(void)ShouldDiscardAsyncReplyOnGameExit(fdp.ConsumeBool(), fdp.ConsumeBool(), fdp.ConsumeBool());
	(void)ShouldProcessPrivateInboxReply(fdp.ConsumeBool(), fdp.ConsumeIntegral<uint64_t>(), fdp.ConsumeBool());
}

void FuzzRelayPacketAndFrameQueue(FuzzedDataProvider &fdp)
{
	const uint8_t selfSlot = fdp.ConsumeIntegralInRange<uint8_t>(0, MAX_PLRS - 1);
	const uint8_t senderSlot = fdp.ConsumeIntegralInRange<uint8_t>(0, MAX_PLRS - 1);
	const bool useFrameQueue = fdp.ConsumeBool();
	const std::vector<uint8_t> raw = fdp.ConsumeRemainingBytes<uint8_t>();

	net::packet_factory pktfty;
	auto inspectPacket = [&](net::buffer_t buf) {
		if (buf.empty() || buf.size() > realm::MaxRelayPayloadBytes)
			return;
		try {
			auto pkt = pktfty.make_packet(std::move(buf));
			const net::packet_type pktType = pkt->Type();
			const net::plr_t pktSrc = pkt->Source();
			const net::plr_t pktDst = pkt->Destination();
			(void)net::packet_type_to_string(static_cast<uint8_t>(pktType));

			// Mirrors realm_relay::poll() packet validation and field extraction.
			bool drop = (pktSrc != senderSlot)
			    || (pktDst != selfSlot && pktDst != net::PLR_BROADCAST);
			if (!drop) {
				switch (pktType) {
				case net::PT_MESSAGE:
					(void)pkt->Message().size();
					break;
				case net::PT_TURN:
					(void)pkt->Turn();
					break;
				case net::PT_JOIN_ACCEPT:
				case net::PT_JOIN_REQUEST:
					(void)pkt->Cookie();
					(void)pkt->Info().size();
					drop = true;
					break;
				case net::PT_CONNECT:
					if (pkt->NewPlayer() != senderSlot)
						drop = true;
					(void)pkt->Info().size();
					break;
				case net::PT_DISCONNECT:
					if (pkt->NewPlayer() != senderSlot || pkt->LeaveInfo() == LEAVE_ENDING)
						drop = true;
					break;
				case net::PT_INFO_REPLY:
					(void)pkt->Info().size();
					break;
				case net::PT_ECHO_REQUEST:
				case net::PT_ECHO_REPLY:
					(void)pkt->Time();
					break;
				case net::PT_INFO_REQUEST:
					break;
				}
			}
			(void)drop;
		} catch (const std::exception &) {
		}
	};

	if (useFrameQueue) {
		net::frame_queue fq;
		try {
			net::buffer_t framed(raw.begin(), raw.end());
			fq.Write(std::move(framed));
			for (int i = 0; i < 8 && fq.PacketReady(); ++i) {
				inspectPacket(fq.ReadPacket());
			}
		} catch (const std::exception &) {
		}
	} else {
		net::buffer_t direct(raw.begin(), raw.end());
		inspectPacket(std::move(direct));
	}
}

void FuzzWireFramesAndGuardBounds(FuzzedDataProvider &fdp)
{
	// Exercise RealmPacketHeader validation, StatusToString, Oracle drop item unpacking,
	// and fail-closed Guard stub bounds validators.
	const uint16_t statusRaw = fdp.ConsumeIntegral<uint16_t>();
	const char *statusStr = realm::StatusToString(static_cast<realm::RealmStatus>(statusRaw));
	(void)std::strlen(statusStr);

	const uint32_t liveTickRate = fdp.ConsumeIntegral<uint32_t>();
	(void)DxGuard_ValidateTickRate(liveTickRate);
	(void)DxGuard_ValidateGoldAndStashBounds(
	    fdp.ConsumeIntegral<int32_t>(),
	    fdp.ConsumeIntegral<uint32_t>(),
	    fdp.ConsumeIntegral<uint32_t>());

	const std::vector<uint8_t> bytes = fdp.ConsumeRemainingBytes<uint8_t>();
	if (bytes.size() >= sizeof(realm::RealmPacketHeader)) {
		realm::RealmPacketHeader hdr {};
		std::memcpy(&hdr, bytes.data(), sizeof(hdr));
		const bool validMagic = (hdr.magic == realm::ProtocolMagic);
		const bool validVer = (hdr.version == realm::ProtocolVersion);
		const bool validLen = (hdr.payloadLength >= realm::PacketAeadTagSize
		    && hdr.payloadLength <= realm::MaxWirePayloadSize);
		(void)validMagic;
		(void)validVer;
		(void)validLen;
	}

	if (bytes.size() >= sizeof(realm::MonsterOrChestDropResponsePayload)) {
		realm::MonsterOrChestDropResponsePayload dropResp {};
		std::memcpy(&dropResp, bytes.data(), sizeof(dropResp));
		const size_t count = std::min<size_t>(dropResp.dropCount, realm::MaxDropsPerKill);
		ClearUniqueItemFlags();
		InitItems();
		for (size_t i = 0; i < count; ++i) {
			ItemPack pk {};
			static_assert(sizeof(ItemPack) == sizeof(realm::PkItemStruct), "size match");
			std::memcpy(&pk, &dropResp.drops[i].packed, sizeof(pk));
			Item item {};
			UnPackItem(pk, Players[0], item, true);
		}
	}
}

} // namespace
} // namespace devilution

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	using namespace devilution;
	EnsureInitialized();
	if (size == 0)
		return 0;

	FuzzedDataProvider fdp(data, size);
	const uint8_t mode = fdp.ConsumeIntegralInRange<uint8_t>(0, 4);
	switch (mode) {
	case 0:
		FuzzParseRealmHostPort(fdp);
		break;
	case 1:
		FuzzRealmPlayerPackConversion(fdp);
		break;
	case 2:
		FuzzSessionInboxAndChatMerge(fdp);
		break;
	case 3:
		FuzzRelayPacketAndFrameQueue(fdp);
		break;
	case 4:
		FuzzWireFramesAndGuardBounds(fdp);
		break;
	}
	return 0;
}
