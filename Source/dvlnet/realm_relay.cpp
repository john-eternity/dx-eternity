#include "dvlnet/realm_relay.h"

#include <cstring>

#include <SDL.h>

#include "config.h"
#include "diablo.h"
#include "multi.h"
#include "net/realm_client.h"
#include "options.h"
#include "player.h"

namespace devilution {
namespace net {

realm_relay::realm_relay()
{
	pktfty = std::make_unique<packet_factory>();
}

uint8_t realm_relay::LowestSetSlot(uint8_t mask, uint8_t fallback)
{
	for (uint8_t slot = 0; slot < MAX_PLRS; ++slot) {
		if ((mask & static_cast<uint8_t>(1U << slot)) != 0)
			return slot;
	}
	return fallback;
}

void realm_relay::setup_password(std::string /*pw*/)
{
	// Closed Realm validates game passwords server-side in OP_GAME_JOIN_REQ and
	// authenticates every outer wire frame via session-keyed BLAKE2b MAC.
	// Keep the inner dvlnet packet_factory unencrypted and password-independent so
	// creator/joiner framing can never desync on UI password strings.
	pktfty = std::make_unique<packet_factory>();
}

void realm_relay::clear_password()
{
	pktfty = std::make_unique<packet_factory>();
}

std::string realm_relay::make_default_gamename()
{
	return "realm";
}

bool realm_relay::IsGameHost()
{
	return isGameHost_;
}

void realm_relay::ApplyPeersNotify(const realm::GameRelayPeersNotifyPayload &peers)
{
	if (plr_self >= MAX_PLRS)
		return;

	const uint64_t activeGameId = GetRealmClient().GetActiveGameId();
	const uint32_t activeGameId32 = static_cast<uint32_t>(activeGameId);
	if (activeGameId32 == 0 || peers.gameId != activeGameId32)
		return;

	const uint8_t selfBit = static_cast<uint8_t>(1U << plr_self);
	const uint8_t oldMask = knownActiveSlotMask_;
	const uint8_t newMask = static_cast<uint8_t>((peers.activeSlotMask & realm::RelayBroadcastTargetMask) | selfBit);
	const uint8_t addedMask = static_cast<uint8_t>(newMask & ~oldMask);
	const uint8_t removedMask = static_cast<uint8_t>(oldMask & ~newMask);

	knownActiveSlotMask_ = newMask;
	hostSlot_ = LowestSetSlot(knownActiveSlotMask_, plr_self);

	const uint8_t remoteMask = static_cast<uint8_t>(knownActiveSlotMask_ & ~selfBit);
	isGameHost_ = (plr_self == hostSlot_) || (remoteMask == 0);

	RealmTraceLog("[RELAY] peers_notify gameId=%llu selfSlot=%u oldMask=0x%02x newMask=0x%02x",
	    static_cast<unsigned long long>(activeGameId),
	    static_cast<unsigned>(plr_self),
	    static_cast<unsigned>(oldMask),
	    static_cast<unsigned>(newMask));

	for (plr_t slot = 0; slot < MAX_PLRS; ++slot) {
		if (slot == plr_self)
			continue;
		const uint8_t slotBit = static_cast<uint8_t>(1U << slot);
		if ((addedMask & slotBit) != 0) {
			Connect(slot);
			auto connectPkt = pktfty->make_packet<PT_CONNECT>(plr_self, slot, plr_self);
			send(*connectPkt);
			SendEchoRequest(slot);
		} else if ((removedMask & slotBit) != 0) {
			if (IsConnected(slot)) {
				auto pkt = pktfty->make_packet<PT_DISCONNECT>(plr_self, PLR_BROADCAST, slot, static_cast<leaveinfo_t>(LEAVE_DROP));
				RecvLocal(*pkt);
			}
		}
	}
}

void realm_relay::DrainPeersUpdates()
{
	realm::GameRelayPeersNotifyPayload peers {};
	while (GetRealmClient().ConsumePeersUpdate(peers)) {
		ApplyPeersNotify(peers);
	}
}

int realm_relay::create(std::string /*addrstr*/)
{
	RealmClient &client = GetRealmClient();
	if (!client.IsConnected() || client.GetActiveGameId() == 0) {
		RealmTraceLog("[RELAY] create() failed: RealmClient not in an active game");
		return -1;
	}

	const uint8_t slot = client.GetActivePlayerSlot();
	if (slot >= MAX_PLRS) {
		RealmTraceLog("[RELAY] create() failed: invalid slot=%u", static_cast<unsigned>(slot));
		return -1;
	}

	pktfty = std::make_unique<packet_factory>();
	plr_self = slot;
	isJoinedSession_ = false;
	txSampleCount_ = 0;
	txMessageLogCount_ = 0;
	rxSampleCount_ = 0;
	rxMessageLogCount_ = 0;
	knownActiveSlotMask_ = static_cast<uint8_t>(1U << slot);
	hostSlot_ = LowestSetSlot(knownActiveSlotMask_, slot);
	isGameHost_ = true;

	Connect(plr_self);
	client.PollAsyncPackets();
	DrainPeersUpdates();

	RealmTraceLog("[RELAY] create/join isJoin=0 gameId=%llu selfSlot=%u mask=0x%02x gbIsMultiplayer=%d MyPlayerId=%d",
	    static_cast<unsigned long long>(client.GetActiveGameId()),
	    static_cast<unsigned>(plr_self),
	    static_cast<unsigned>(knownActiveSlotMask_),
	    gbIsMultiplayer ? 1 : 0,
	    static_cast<int>(MyPlayerId));
	return static_cast<int>(plr_self);
}

int realm_relay::join(std::string /*addrstr*/)
{
	RealmClient &client = GetRealmClient();
	if (!client.IsConnected() || client.GetActiveGameId() == 0) {
		RealmTraceLog("[RELAY] join() failed: RealmClient not in an active game");
		return -1;
	}

	const uint8_t slot = client.GetActivePlayerSlot();
	if (slot >= MAX_PLRS) {
		RealmTraceLog("[RELAY] join() failed: invalid slot=%u", static_cast<unsigned>(slot));
		return -1;
	}

	pktfty = std::make_unique<packet_factory>();
	plr_self = slot;
	isJoinedSession_ = true;
	txSampleCount_ = 0;
	txMessageLogCount_ = 0;
	rxSampleCount_ = 0;
	rxMessageLogCount_ = 0;
	const uint8_t selfBit = static_cast<uint8_t>(1U << plr_self);
	knownActiveSlotMask_ = selfBit;

	const uint32_t activeGameId32 = static_cast<uint32_t>(client.GetActiveGameId());

	// Wait briefly for initial OP_GAME_RELAY_PEERS_NOTIFY pushed by the server upon join
	// so we know the authoritative active peer mask before NetInit() begins.
	realm::GameRelayPeersNotifyPayload peers {};
	bool hasPeers = client.GetLatestPeersState(peers) && peers.gameId == activeGameId32;
	bool sentEarlyProbe = false;
	const uint32_t waitStart = SDL_GetTicks();
	while (!hasPeers && (SDL_GetTicks() - waitStart) < 800U) {
		client.PollAsyncPackets();
		if (client.GetLatestPeersState(peers) && peers.gameId == activeGameId32) {
			hasPeers = true;
			break;
		}
		if (!sentEarlyProbe && (SDL_GetTicks() - waitStart) >= 100U) {
			sentEarlyProbe = true;
			auto probePkt = pktfty->make_packet<PT_CONNECT>(plr_self, PLR_BROADCAST, plr_self);
			send(*probePkt);
		}
		SDL_Delay(5);
	}

	// Drain any queued peers updates matching this game so latest state is authoritative.
	realm::GameRelayPeersNotifyPayload queued {};
	while (client.ConsumePeersUpdate(queued)) {
		if (queued.gameId == activeGameId32) {
			peers = queued;
			hasPeers = true;
		}
	}

	const uint8_t activeMask = hasPeers
	    ? static_cast<uint8_t>((peers.activeSlotMask & realm::RelayBroadcastTargetMask) | selfBit)
	    : selfBit;
	const uint8_t remoteMask = static_cast<uint8_t>(activeMask & ~selfBit);

	knownActiveSlotMask_ = activeMask;
	hostSlot_ = LowestSetSlot(knownActiveSlotMask_, plr_self);
	isGameHost_ = (remoteMask == 0);

	Connect(plr_self);
	for (plr_t s = 0; s < MAX_PLRS; ++s) {
		if (s != plr_self && (remoteMask & (1U << s)) != 0) {
			Connect(s);
		}
	}

	if (remoteMask != 0) {
		// Fire EVENT_TYPE_PLAYER_CREATE_GAME so multi.cpp adopts the server's GameData
		// and sets sgbPlayerTurnBitTbl[plr_self] = true (enabling msg_wait_resync()).
		GameData joinData {};
		joinData.size = sizeof(GameData);
		joinData.dwSeed = client.GetActiveGameSeed();
		joinData.programid = GAME_ID;
		joinData.versionMajor = PROJECT_VERSION_MAJOR;
		joinData.versionMinor = PROJECT_VERSION_MINOR;
		joinData.versionPatch = PROJECT_VERSION_PATCH;
		joinData.nDifficulty = static_cast<_difficulty>(client.GetActiveGameDifficulty());
		joinData.nTickRate = client.GetActiveGameTickRate();
		joinData.bRunInTown = 1;
		joinData.bTheoQuest = 1;
		joinData.bCowQuest = 1;
		joinData.bFriendlyFire = *sgOptions.Gameplay.friendlyFire ? 1 : 0;
		joinData.fullQuests = *sgOptions.Gameplay.multiplayerFullQuests ? 1 : 0;
		joinData.swapLE();

		game_init_info.resize(sizeof(GameData));
		std::memcpy(game_init_info.data(), &joinData, sizeof(GameData));

		_SNETEVENT ev {};
		ev.eventid = EVENT_TYPE_PLAYER_CREATE_GAME;
		ev.playerid = plr_self;
		ev.data = game_init_info.data();
		ev.databytes = static_cast<uint32_t>(game_init_info.size());
		RunEventHandler(ev);
	}

	// Always announce our slot unconditionally over the relay when joining so existing peers
	// discover us immediately even if OP_GAME_RELAY_PEERS_NOTIFY was delayed.
	auto connectPkt = pktfty->make_packet<PT_CONNECT>(plr_self, PLR_BROADCAST, plr_self);
	send(*connectPkt);

	for (plr_t s = 0; s < MAX_PLRS; ++s) {
		if (s != plr_self && (remoteMask & (1U << s)) != 0) {
			SendEchoRequest(s);
		}
	}

	RealmTraceLog("[RELAY] create/join isJoin=1 gameId=%llu selfSlot=%u mask=0x%02x gbIsMultiplayer=%d MyPlayerId=%d",
	    static_cast<unsigned long long>(client.GetActiveGameId()),
	    static_cast<unsigned>(plr_self),
	    static_cast<unsigned>(knownActiveSlotMask_),
	    gbIsMultiplayer ? 1 : 0,
	    static_cast<int>(MyPlayerId));
	return static_cast<int>(plr_self);
}

void realm_relay::send(packet &pkt)
{
	if (plr_self >= MAX_PLRS)
		return;

	RealmClient &client = GetRealmClient();
	if (!client.IsConnected() || client.GetActiveGameId() == 0)
		return;

	const packet_type pktType = pkt.Type();
	const plr_t src = pkt.Source();
	const plr_t dest = pkt.Destination();
	const uint8_t selfBit = static_cast<uint8_t>(1U << plr_self);
	const uint8_t remoteMask = static_cast<uint8_t>(knownActiveSlotMask_ & ~selfBit);
	const bool isAlwaysAllowedControl = (pktType == PT_CONNECT || pktType == PT_DISCONNECT);
	const bool allowBroadcastWithoutPeers = isAlwaysAllowedControl || (isJoinedSession_ && pktType == PT_MESSAGE);

	if (remoteMask == 0 && !allowBroadcastWithoutPeers) {
		// 1-player solo Closed Realm fast path: zero periodic PT_TURN/heartbeat traffic over the wire.
		return;
	}

	uint8_t targetMask = 0;
	if (dest == PLR_BROADCAST) {
		targetMask = static_cast<uint8_t>(realm::RelayBroadcastTargetMask & ~selfBit);
	} else if (dest < MAX_PLRS && dest != plr_self) {
		const uint8_t destBit = static_cast<uint8_t>(1U << dest);
		if ((remoteMask & destBit) == 0 && !isAlwaysAllowedControl && !isJoinedSession_)
			return;
		targetMask = destBit;
	} else {
		return;
	}

	if (targetMask == 0)
		return;

	const buffer_t &data = pkt.Data();
	if (data.empty() || data.size() > realm::MaxRelayPayloadBytes) {
		RealmTraceLog("[RELAY] tx_sample targetMask=0x%02x type=%u src=%u dst=%u len=%u ok=0",
		    static_cast<unsigned>(targetMask),
		    static_cast<unsigned>(pktType),
		    static_cast<unsigned>(src),
		    static_cast<unsigned>(dest),
		    static_cast<unsigned>(data.size()));
		return;
	}

	const bool ok = client.SendRelayPacket(targetMask, 0, data.data(), static_cast<uint16_t>(data.size()));
	const bool isImportantType = (pktType == PT_CONNECT || pktType == PT_INFO_REQUEST || pktType == PT_INFO_REPLY);
	const bool logMessage = (pktType == PT_MESSAGE && txMessageLogCount_ < 500U);
	if (txSampleCount_ < 10U || isImportantType || logMessage || !ok) {
		RealmTraceLog("[RELAY] tx_sample targetMask=0x%02x type=%u src=%u dst=%u len=%u ok=%d",
		    static_cast<unsigned>(targetMask),
		    static_cast<unsigned>(pktType),
		    static_cast<unsigned>(src),
		    static_cast<unsigned>(dest),
		    static_cast<unsigned>(data.size()),
		    ok ? 1 : 0);
		if (pktType == PT_MESSAGE)
			++txMessageLogCount_;
	}
	++txSampleCount_;
}

void realm_relay::poll()
{
	if (plr_self >= MAX_PLRS)
		return;

	RealmClient &client = GetRealmClient();
	if (!client.IsConnected() || client.GetActiveGameId() == 0)
		return;

	client.PollAsyncPackets();
	DrainPeersUpdates();

	const uint32_t activeGameId32 = static_cast<uint32_t>(client.GetActiveGameId());
	const uint8_t selfBit = static_cast<uint8_t>(1U << plr_self);
	RealmClient::RelayIncomingPacket incoming {};
	while (client.PopRelayPacket(incoming)) {
		if (incoming.gameId != activeGameId32) {
			RealmTraceLog("[RELAY] rx_sample fromSlot=%u len=%u decodeOk=0 type=0 pktSrc=255 pktDst=255 dropReason=game_id_mismatch",
			    static_cast<unsigned>(incoming.senderSlot),
			    static_cast<unsigned>(incoming.payload.size()));
			continue;
		}
		if (incoming.senderSlot >= MAX_PLRS || incoming.senderSlot == plr_self) {
			RealmTraceLog("[RELAY] rx_sample fromSlot=%u len=%u decodeOk=0 type=0 pktSrc=255 pktDst=255 dropReason=invalid_sender_slot",
			    static_cast<unsigned>(incoming.senderSlot),
			    static_cast<unsigned>(incoming.payload.size()));
			continue;
		}
		if (incoming.payload.empty() || incoming.payload.size() > realm::MaxRelayPayloadBytes) {
			RealmTraceLog("[RELAY] rx_sample fromSlot=%u len=%u decodeOk=0 type=0 pktSrc=255 pktDst=255 dropReason=invalid_payload_len",
			    static_cast<unsigned>(incoming.senderSlot),
			    static_cast<unsigned>(incoming.payload.size()));
			continue;
		}

		try {
			buffer_t buf(incoming.payload.begin(), incoming.payload.end());
			auto pkt = pktfty->make_packet(std::move(buf));
			const packet_type pktType = pkt->Type();
			const plr_t pktSrc = pkt->Source();
			const plr_t pktDst = pkt->Destination();

			const bool isControlPacket = (pktType == PT_CONNECT
			    || pktType == PT_DISCONNECT
			    || pktType == PT_JOIN_ACCEPT
			    || pktType == PT_INFO_REQUEST
			    || pktType == PT_INFO_REPLY
			    || pktType == PT_ECHO_REQUEST
			    || pktType == PT_ECHO_REPLY);

			const char *dropReason = nullptr;
			if (!isControlPacket) {
				if (pktSrc != incoming.senderSlot) {
					dropReason = "src_mismatch";
				}
			} else {
				if (pktSrc != incoming.senderSlot && pktSrc != PLR_MASTER && pktSrc != PLR_BROADCAST) {
					dropReason = "ctrl_src_mismatch";
				}
			}
			if (dropReason == nullptr && pktDst != plr_self && pktDst != PLR_BROADCAST) {
				dropReason = "dst_mismatch";
			}

			if (dropReason != nullptr) {
				RealmTraceLog("[RELAY] rx_sample fromSlot=%u len=%u decodeOk=1 type=%u pktSrc=%u pktDst=%u dropReason=%s",
				    static_cast<unsigned>(incoming.senderSlot),
				    static_cast<unsigned>(incoming.payload.size()),
				    static_cast<unsigned>(pktType),
				    static_cast<unsigned>(pktSrc),
				    static_cast<unsigned>(pktDst),
				    dropReason);
				continue;
			}

			// Ensure sender slot is reflected in knownActiveSlotMask_ and connected even if
			// this relay packet arrived ahead of OP_GAME_RELAY_PEERS_NOTIFY.
			const uint8_t senderBit = static_cast<uint8_t>(1U << incoming.senderSlot);
			if ((knownActiveSlotMask_ & senderBit) == 0) {
				knownActiveSlotMask_ |= senderBit;
				hostSlot_ = LowestSetSlot(knownActiveSlotMask_, plr_self);
				const uint8_t remoteMask = static_cast<uint8_t>(knownActiveSlotMask_ & ~selfBit);
				isGameHost_ = (plr_self == hostSlot_) || (remoteMask == 0);
				Connect(incoming.senderSlot);
				auto connectReply = pktfty->make_packet<PT_CONNECT>(plr_self, incoming.senderSlot, plr_self);
				send(*connectReply);
			}

			const bool isNonTurnLog = (pktType != PT_TURN && (pktType != PT_MESSAGE || rxMessageLogCount_ < 500U));
			if (rxSampleCount_ < 10U || isNonTurnLog) {
				RealmTraceLog("[RELAY] rx_sample fromSlot=%u len=%u decodeOk=1 type=%u pktSrc=%u pktDst=%u dropReason=none",
				    static_cast<unsigned>(incoming.senderSlot),
				    static_cast<unsigned>(incoming.payload.size()),
				    static_cast<unsigned>(pktType),
				    static_cast<unsigned>(pktSrc),
				    static_cast<unsigned>(pktDst));
				if (pktType == PT_MESSAGE)
					++rxMessageLogCount_;
			}
			++rxSampleCount_;

			RecvLocal(*pkt);
		} catch (const dvlnet_exception &) {
			RealmTraceLog("[RELAY] rx_sample fromSlot=%u len=%u decodeOk=0 type=0 pktSrc=255 pktDst=255 dropReason=decode_exception",
			    static_cast<unsigned>(incoming.senderSlot),
			    static_cast<unsigned>(incoming.payload.size()));
		}
	}
}

bool realm_relay::SNetLeaveGame(int type)
{
	if (plr_self < MAX_PLRS) {
		base::SNetLeaveGame(type);
	}
	knownActiveSlotMask_ = 0;
	hostSlot_ = 0;
	isGameHost_ = false;
	isJoinedSession_ = false;
	txSampleCount_ = 0;
	txMessageLogCount_ = 0;
	rxSampleCount_ = 0;
	rxMessageLogCount_ = 0;
	GetRealmClient().ClearActiveGameRelayState();
	return true;
}

bool realm_relay::SNetDropPlayer(int playerid, uint32_t flags)
{
	const bool ok = base::SNetDropPlayer(playerid, flags);
	if (playerid >= 0 && playerid < MAX_PLRS) {
		knownActiveSlotMask_ &= static_cast<uint8_t>(~(1U << playerid));
		if (plr_self < MAX_PLRS) {
			const uint8_t selfBit = static_cast<uint8_t>(1U << plr_self);
			hostSlot_ = LowestSetSlot(knownActiveSlotMask_, plr_self);
			const uint8_t remoteMask = static_cast<uint8_t>(knownActiveSlotMask_ & ~selfBit);
			isGameHost_ = (plr_self == hostSlot_) || (remoteMask == 0);
		}
	}
	return ok;
}

} // namespace net
} // namespace devilution
