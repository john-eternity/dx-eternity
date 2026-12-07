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
#include <deque>
#include "net/realm_async_item_rpc.hpp"
#include "net/realm_client.h"
#include "net/realm_outbound_queue.hpp"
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

void FuzzTwoTierOutboundQueue(FuzzedDataProvider &fdp)
{
	struct FuzzItem {
		uint32_t id = 0;
		bool isHigh = false;
		uint8_t tag = 0;
	};

	const std::size_t maxBurst = fdp.ConsumeIntegralInRange<std::size_t>(0, 16);
	TwoTierOutboundQueue<FuzzItem> q(maxBurst);
	const std::size_t effectiveLimit = (maxBurst > 0U) ? maxBurst : 1U;
	if (q.MaxConsecutiveHigh() != effectiveLimit) {
		std::abort();
	}

	std::deque<FuzzItem> refHigh;
	std::deque<FuzzItem> refNormal;
	std::size_t consecutiveHighWhileNormalWaiting = 0U;
	uint32_t nextId = 1U;

	auto checkSizes = [&]() {
		if (q.HighSize() != refHigh.size()
		    || q.NormalSize() != refNormal.size()
		    || q.Size() != refHigh.size() + refNormal.size()
		    || q.Empty() != (refHigh.empty() && refNormal.empty())) {
			std::abort();
		}
	};

	auto verifyPopped = [&](const FuzzItem &got, bool normalWasWaiting) {
		if (got.isHigh) {
			if (refHigh.empty() || refHigh.front().id != got.id || refHigh.front().tag != got.tag) {
				std::abort();
			}
			refHigh.pop_front();
			if (normalWasWaiting) {
				++consecutiveHighWhileNormalWaiting;
				if (consecutiveHighWhileNormalWaiting > effectiveLimit) {
					std::abort();
				}
			} else {
				consecutiveHighWhileNormalWaiting = 0U;
			}
		} else {
			if (refNormal.empty() || refNormal.front().id != got.id || refNormal.front().tag != got.tag) {
				std::abort();
			}
			refNormal.pop_front();
			consecutiveHighWhileNormalWaiting = 0U;
		}
	};

	const uint8_t steps = fdp.ConsumeIntegralInRange<uint8_t>(1, 96);
	for (uint8_t s = 0; s < steps && fdp.remaining_bytes() > 0; ++s) {
		const uint8_t op = fdp.ConsumeIntegralInRange<uint8_t>(0, 7);
		switch (op) {
		case 0: { // PushHigh
			const FuzzItem item { nextId++, true, fdp.ConsumeIntegral<uint8_t>() };
			q.PushHigh(item);
			refHigh.push_back(item);
			break;
		}
		case 1: { // PushNormal
			const FuzzItem item { nextId++, false, fdp.ConsumeIntegral<uint8_t>() };
			q.PushNormal(item);
			refNormal.push_back(item);
			break;
		}
		case 2: { // Push via opcode classification
			const uint16_t rawOp = fdp.ConsumeIntegral<uint16_t>();
			const bool isHigh = IsHighPriorityOutboundOpcode(static_cast<realm::RealmOpcode>(rawOp));
			const FuzzItem item { nextId++, isHigh, fdp.ConsumeIntegral<uint8_t>() };
			q.Push(isHigh, item);
			if (isHigh) {
				refHigh.push_back(item);
			} else {
				refNormal.push_back(item);
			}
			break;
		}
		case 3: { // RequeueFront
			const bool isHigh = fdp.ConsumeBool();
			const FuzzItem item { nextId++, isHigh, fdp.ConsumeIntegral<uint8_t>() };
			q.RequeueFront(isHigh, item);
			if (isHigh) {
				refHigh.push_front(item);
			} else {
				refNormal.push_front(item);
			}
			break;
		}
		case 4: { // PopNext
			const bool normalWasWaiting = !refNormal.empty();
			const bool wasEmpty = refHigh.empty() && refNormal.empty();
			FuzzItem popped {};
			const bool ok = q.PopNext(popped);
			if (ok == wasEmpty) {
				std::abort();
			}
			if (ok) {
				verifyPopped(popped, normalWasWaiting);
			}
			break;
		}
		case 5: { // DrainInto
			std::deque<FuzzItem> drained;
			q.DrainInto(drained);
			for (const FuzzItem &got : drained) {
				const bool normalWasWaiting = !refNormal.empty();
				verifyPopped(got, normalWasWaiting);
			}
			if (!refHigh.empty() || !refNormal.empty() || !q.Empty()) {
				std::abort();
			}
			break;
		}
		case 6: { // FilterAndRetain
			const uint8_t mask = fdp.ConsumeIntegral<uint8_t>();
			auto pred = [mask](const FuzzItem &item) {
				return ((item.tag ^ mask) & 1U) == 0U;
			};
			q.FilterAndRetain(pred);
			std::deque<FuzzItem> keptHigh;
			for (const auto &it : refHigh) {
				if (pred(it))
					keptHigh.push_back(it);
			}
			refHigh = std::move(keptHigh);
			std::deque<FuzzItem> keptNormal;
			for (const auto &it : refNormal) {
				if (pred(it))
					keptNormal.push_back(it);
			}
			refNormal = std::move(keptNormal);
			consecutiveHighWhileNormalWaiting = 0U;
			break;
		}
		case 7: { // Clear
			q.Clear();
			refHigh.clear();
			refNormal.clear();
			consecutiveHighWhileNormalWaiting = 0U;
			break;
		}
		}
		checkSizes();
	}

	// Final full drain check.
	std::deque<FuzzItem> tail;
	q.DrainInto(tail);
	for (const FuzzItem &got : tail) {
		const bool normalWasWaiting = !refNormal.empty();
		verifyPopped(got, normalWasWaiting);
	}
	checkSizes();
}

void FuzzAsyncItemRpcAndSaveCoalescer(FuzzedDataProvider &fdp)
{
	AsyncItemRpcStateMachine sm;
	const uint32_t minInterval = fdp.ConsumeIntegralInRange<uint32_t>(0U, 5000U);
	AsyncHeroSaveCoalescer coalescer(minInterval);

	uint32_t nowMs = fdp.ConsumeIntegral<uint32_t>();
	uint32_t activeTxId = 0U;
	AsyncItemTxKind activeKind = AsyncItemTxKind::None;
	bool saveInFlight = false;
	bool refDeferred = false;
	bool refDeferredForce = false;

	const uint8_t steps = fdp.ConsumeIntegralInRange<uint8_t>(1, 96);
	for (uint8_t s = 0; s < steps && fdp.remaining_bytes() > 0; ++s) {
		nowMs = static_cast<uint32_t>(nowMs + fdp.ConsumeIntegralInRange<uint32_t>(0U, 2500U));
		const uint8_t op = fdp.ConsumeIntegralInRange<uint8_t>(0, 10);
		switch (op) {
		case 0: { // BeginPickup
			const uint64_t gameId = fdp.ConsumeBool() ? fdp.ConsumeIntegralInRange<uint64_t>(1ULL, 4ULL) : 0ULL;
			AsyncItemIdentity id {};
			id.iSeed = fdp.ConsumeIntegral<uint32_t>();
			id.wIndx = fdp.ConsumeIntegral<uint16_t>();
			id.wCI = fdp.ConsumeIntegral<uint16_t>();
			id.level = fdp.ConsumeIntegralInRange<uint8_t>(0, 16);
			id.slot = fdp.ConsumeIntegralInRange<int16_t>(-1, 127);
			const bool autoPlace = fdp.ConsumeBool();
			const auto res = sm.BeginPickup(gameId, id, fdp.ConsumeIntegral<uint64_t>(), autoPlace);
			const bool shouldSucceed = (activeKind == AsyncItemTxKind::None && gameId != 0ULL);
			if (res.has_value() != shouldSucceed) {
				std::abort();
			}
			if (res.has_value()) {
				if (*res == 0U) {
					std::abort();
				}
				activeTxId = *res;
				activeKind = autoPlace ? AsyncItemTxKind::PickupAutoPlace : AsyncItemTxKind::PickupToCursor;
			}
			break;
		}
		case 1: { // BeginDrop
			const uint64_t gameId = fdp.ConsumeBool() ? fdp.ConsumeIntegralInRange<uint64_t>(1ULL, 4ULL) : 0ULL;
			AsyncItemIdentity id {};
			id.iSeed = fdp.ConsumeIntegral<uint32_t>();
			id.wIndx = fdp.ConsumeIntegral<uint16_t>();
			id.wCI = fdp.ConsumeIntegral<uint16_t>();
			id.level = fdp.ConsumeIntegralInRange<uint8_t>(0, 16);
			id.tileX = fdp.ConsumeIntegralInRange<int16_t>(0, 111);
			id.tileY = fdp.ConsumeIntegralInRange<int16_t>(0, 111);
			const auto res = sm.BeginDrop(gameId, id, fdp.ConsumeBool());
			const bool shouldSucceed = (activeKind == AsyncItemTxKind::None && gameId != 0ULL);
			if (res.has_value() != shouldSucceed) {
				std::abort();
			}
			if (res.has_value()) {
				if (*res == 0U || !sm.MatchesInFlightDropItem(id.iSeed, id.wIndx, id.wCI)) {
					std::abort();
				}
				activeTxId = *res;
				activeKind = AsyncItemTxKind::HeroGroundDrop;
			}
			break;
		}
		case 2: { // AbortEnqueue (matching or stale txId)
			const uint32_t txId = fdp.ConsumeBool() ? activeTxId : fdp.ConsumeIntegral<uint32_t>();
			sm.AbortEnqueue(txId);
			if (activeKind != AsyncItemTxKind::None && txId != 0U && txId == activeTxId) {
				activeTxId = 0U;
				activeKind = AsyncItemTxKind::None;
			}
			break;
		}
		case 3: { // CompleteReply (matching or stale txId)
			const uint32_t txId = fdp.ConsumeBool() ? activeTxId : fdp.ConsumeIntegral<uint32_t>();
			const auto completed = sm.CompleteReply(txId);
			const bool shouldComplete = (activeKind != AsyncItemTxKind::None && txId != 0U && txId == activeTxId);
			if (completed.has_value() != shouldComplete) {
				std::abort();
			}
			if (completed.has_value()) {
				if (completed->txId != activeTxId || completed->kind != activeKind) {
					std::abort();
				}
				activeTxId = 0U;
				activeKind = AsyncItemTxKind::None;
			}
			break;
		}
		case 4: { // MarkDeferredHeroSave
			const bool force = fdp.ConsumeBool();
			sm.MarkDeferredHeroSave(force);
			refDeferred = true;
			refDeferredForce = refDeferredForce || force;
			break;
		}
		case 5: { // ConsumeDeferredHeroSave
			bool outForce = true;
			const bool got = sm.ConsumeDeferredHeroSave(outForce);
			if (got != refDeferred || outForce != (refDeferred ? refDeferredForce : false)) {
				std::abort();
			}
			refDeferred = false;
			refDeferredForce = false;
			break;
		}
		case 6: { // EvaluatePickupReplyOutcome & EvaluateDropReplyOutcome invariants
			const bool transportOk = fdp.ConsumeBool();
			const bool statusIsOk = fdp.ConsumeBool();
			const bool statusIsNotOnGround = fdp.ConsumeBool();
			const bool sameGameAndLevel = fdp.ConsumeBool();
			const bool groundItemPresent = fdp.ConsumeBool();
			const bool playerDead = fdp.ConsumeBool();
			const bool holdItemMatches = fdp.ConsumeBool();
			const auto pOut = EvaluatePickupReplyOutcome(
			    transportOk, statusIsOk, statusIsNotOnGround, sameGameAndLevel, groundItemPresent, playerDead);
			if (!sameGameAndLevel && pOut != AsyncItemReplyOutcome::IgnoreStale) {
				std::abort();
			}
			if (sameGameAndLevel && (!transportOk || !statusIsOk)
			    && (pOut == AsyncItemReplyOutcome::ApplyPickupAlive || pOut == AsyncItemReplyOutcome::ApplyPickupDeadReconcile)) {
				std::abort();
			}
			const auto dOut = EvaluateDropReplyOutcome(transportOk, statusIsOk, sameGameAndLevel, holdItemMatches);
			if (!sameGameAndLevel && dOut != AsyncItemReplyOutcome::IgnoreStale) {
				std::abort();
			}
			if (sameGameAndLevel && (!transportOk || !statusIsOk || !holdItemMatches) && dOut == AsyncItemReplyOutcome::ApplyDrop) {
				std::abort();
			}
			break;
		}
		case 7: { // AsyncHeroSaveCoalescer::TryRequestSend
			const bool holdBlocked = fdp.ConsumeBool();
			const bool sent = coalescer.TryRequestSend(nowMs, saveInFlight, sm.IsInFlight(), holdBlocked);
			if (sent) {
				if (saveInFlight || sm.IsInFlight() || holdBlocked || coalescer.HasPending()) {
					std::abort();
				}
				saveInFlight = true;
			} else {
				if (!coalescer.HasPending()) {
					std::abort();
				}
			}
			break;
		}
		case 8: { // AsyncHeroSaveCoalescer::ShouldFlushTrailing + MarkSent
			const bool holdBlocked = fdp.ConsumeBool();
			if (coalescer.ShouldFlushTrailing(nowMs, saveInFlight, sm.IsInFlight(), holdBlocked)) {
				if (saveInFlight || sm.IsInFlight() || holdBlocked) {
					std::abort();
				}
				coalescer.MarkSent(nowMs);
				saveInFlight = true;
			}
			break;
		}
		case 9: { // Complete in-flight async save / sync barrier MarkSent
			if (fdp.ConsumeBool()) {
				saveInFlight = false;
			} else {
				coalescer.ClearPending();
				coalescer.MarkSent(nowMs);
				saveInFlight = false;
			}
			break;
		}
		case 10: { // OnDisconnect / Reset
			if (fdp.ConsumeBool()) {
				sm.OnDisconnect();
			} else {
				sm.Reset();
			}
			coalescer.Reset();
			activeTxId = 0U;
			activeKind = AsyncItemTxKind::None;
			saveInFlight = false;
			refDeferred = false;
			refDeferredForce = false;
			break;
		}
		}

		if (sm.IsInFlight() != (activeKind != AsyncItemTxKind::None)
		    || sm.HasDeferredHeroSave() != refDeferred
		    || sm.CurrentTx().txId != activeTxId
		    || sm.CurrentTx().kind != activeKind) {
			std::abort();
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
	const uint8_t mode = fdp.ConsumeIntegralInRange<uint8_t>(0, 6);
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
	case 5:
		FuzzTwoTierOutboundQueue(fdp);
		break;
	case 6:
		FuzzAsyncItemRpcAndSaveCoalescer(fdp);
		break;
	}
	return 0;
}
