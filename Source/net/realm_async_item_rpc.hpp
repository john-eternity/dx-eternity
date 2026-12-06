#pragma once

#include <cstdint>
#include <optional>

namespace devilution {

enum class AsyncItemTxKind : uint8_t {
	None = 0,
	PickupToCursor,
	PickupAutoPlace,
	HeroGroundDrop,
};

struct AsyncItemIdentity {
	uint32_t iSeed = 0;
	uint16_t wIndx = 0;
	uint16_t wCI = 0;
	uint8_t level = 0;
	int16_t slot = -1;
	int16_t tileX = 0;
	int16_t tileY = 0;

	constexpr bool MatchesItem(uint32_t seed, uint16_t indx, uint16_t ci) const noexcept
	{
		return iSeed == seed && wIndx == indx && wCI == ci;
	}
};

struct PendingAsyncItemTx {
	uint32_t txId = 0;
	AsyncItemTxKind kind = AsyncItemTxKind::None;
	uint64_t gameId = 0;
	AsyncItemIdentity identity {};
	uint64_t reqItemUid = 0;
	bool syncPutCmd = false;
};

enum class AsyncItemReplyOutcome : uint8_t {
	IgnoreStale = 0,
	ApplyPickupAlive,
	ApplyPickupDeadReconcile,
	CleanupGhostGroundItem,
	RejectNoOp,
	ApplyDrop,
	RestoreRejectedDrop,
};

/**
 * @brief Main-thread transaction lock and late-ACK reconciliation state machine
 *        for non-blocking OP_ITEM_PICKUP_REQ and OP_ITEM_DROP_REQ RPCs.
 *
 * Invariants:
 *  - At most ONE pickup/drop transaction may be in flight at any time.
 *  - No client state (inventory, cursor, ground items, co-op sync commands)
 *    is mutated until a verified OK reply is processed in PumpAsyncRealmReplies().
 *  - The lock is released ONLY on matching server reply (OK or error),
 *    disconnect, or session teardown — NEVER on a short client timeout while
 *    the TCP connection remains alive.
 *  - Periodic/forced OP_HERO_SAVE_REQ requests arriving while in-flight are
 *    deferred (never silently dropped) and flushed once the reply lands.
 */
class AsyncItemRpcStateMachine {
public:
	bool IsInFlight() const noexcept
	{
		return pending_.kind != AsyncItemTxKind::None;
	}

	const PendingAsyncItemTx &CurrentTx() const noexcept
	{
		return pending_;
	}

	bool MatchesInFlight(uint32_t txId, AsyncItemTxKind kind) const noexcept
	{
		return pending_.kind == kind && pending_.txId != 0 && pending_.txId == txId;
	}

	bool MatchesInFlightPickup(uint32_t txId) const noexcept
	{
		return (pending_.kind == AsyncItemTxKind::PickupToCursor
		           || pending_.kind == AsyncItemTxKind::PickupAutoPlace)
		    && pending_.txId != 0
		    && pending_.txId == txId;
	}

	bool MatchesInFlightDropItem(uint32_t iSeed, uint16_t wIndx, uint16_t wCI) const noexcept
	{
		return pending_.kind == AsyncItemTxKind::HeroGroundDrop
		    && pending_.identity.MatchesItem(iSeed, wIndx, wCI);
	}

	std::optional<uint32_t> BeginPickup(
	    uint64_t gameId,
	    const AsyncItemIdentity &identity,
	    uint64_t reqItemUid,
	    bool autoPlace) noexcept
	{
		if (IsInFlight() || gameId == 0) {
			return std::nullopt;
		}
		const uint32_t id = AllocateTxId();
		pending_ = PendingAsyncItemTx {};
		pending_.txId = id;
		pending_.kind = autoPlace ? AsyncItemTxKind::PickupAutoPlace : AsyncItemTxKind::PickupToCursor;
		pending_.gameId = gameId;
		pending_.identity = identity;
		pending_.reqItemUid = reqItemUid;
		pending_.syncPutCmd = false;
		return id;
	}

	std::optional<uint32_t> BeginDrop(
	    uint64_t gameId,
	    const AsyncItemIdentity &identity,
	    bool syncPutCmd) noexcept
	{
		if (IsInFlight() || gameId == 0) {
			return std::nullopt;
		}
		const uint32_t id = AllocateTxId();
		pending_ = PendingAsyncItemTx {};
		pending_.txId = id;
		pending_.kind = AsyncItemTxKind::HeroGroundDrop;
		pending_.gameId = gameId;
		pending_.identity = identity;
		pending_.reqItemUid = 0;
		pending_.syncPutCmd = syncPutCmd;
		return id;
	}

	void AbortEnqueue(uint32_t txId) noexcept
	{
		if (pending_.txId != 0 && pending_.txId == txId) {
			pending_ = PendingAsyncItemTx {};
		}
	}

	std::optional<PendingAsyncItemTx> CompleteReply(uint32_t txId) noexcept
	{
		if (!IsInFlight() || txId == 0 || pending_.txId != txId) {
			return std::nullopt;
		}
		PendingAsyncItemTx completed = pending_;
		pending_ = PendingAsyncItemTx {};
		return completed;
	}

	void MarkDeferredHeroSave(bool forceSave) noexcept
	{
		deferredHeroSave_ = true;
		if (forceSave) {
			deferredHeroSaveForce_ = true;
		}
	}

	bool HasDeferredHeroSave() const noexcept
	{
		return deferredHeroSave_;
	}

	bool ConsumeDeferredHeroSave(bool &outForceSave) noexcept
	{
		if (!deferredHeroSave_) {
			outForceSave = false;
			return false;
		}
		outForceSave = deferredHeroSaveForce_;
		deferredHeroSave_ = false;
		deferredHeroSaveForce_ = false;
		return true;
	}

	void OnDisconnect() noexcept
	{
		pending_ = PendingAsyncItemTx {};
		deferredHeroSave_ = false;
		deferredHeroSaveForce_ = false;
	}

	void Reset() noexcept
	{
		pending_ = PendingAsyncItemTx {};
		deferredHeroSave_ = false;
		deferredHeroSaveForce_ = false;
	}

private:
	uint32_t AllocateTxId() noexcept
	{
		++nextTxId_;
		if (nextTxId_ == 0) {
			nextTxId_ = 1;
		}
		return nextTxId_;
	}

	uint32_t nextTxId_ = 0;
	PendingAsyncItemTx pending_ {};
	bool deferredHeroSave_ = false;
	bool deferredHeroSaveForce_ = false;
};

constexpr AsyncItemReplyOutcome EvaluatePickupReplyOutcome(
    bool transportOk,
    bool statusIsOk,
    bool statusIsNotOnGround,
    bool sameGameAndLevel,
    bool groundItemPresent,
    bool playerDead) noexcept
{
	if (!sameGameAndLevel) {
		return AsyncItemReplyOutcome::IgnoreStale;
	}
	if (!transportOk) {
		return AsyncItemReplyOutcome::RejectNoOp;
	}
	if (statusIsOk) {
		return playerDead
		    ? AsyncItemReplyOutcome::ApplyPickupDeadReconcile
		    : AsyncItemReplyOutcome::ApplyPickupAlive;
	}
	if (statusIsNotOnGround && groundItemPresent) {
		return AsyncItemReplyOutcome::CleanupGhostGroundItem;
	}
	return AsyncItemReplyOutcome::RejectNoOp;
}

constexpr AsyncItemReplyOutcome EvaluateDropReplyOutcome(
    bool transportOk,
    bool statusIsOk,
    bool sameGameAndLevel,
    bool holdItemMatches) noexcept
{
	if (!sameGameAndLevel) {
		return AsyncItemReplyOutcome::IgnoreStale;
	}
	if (!transportOk) {
		return holdItemMatches ? AsyncItemReplyOutcome::RestoreRejectedDrop : AsyncItemReplyOutcome::RejectNoOp;
	}
	if (statusIsOk) {
		return holdItemMatches ? AsyncItemReplyOutcome::ApplyDrop : AsyncItemReplyOutcome::RejectNoOp;
	}
	return holdItemMatches ? AsyncItemReplyOutcome::RestoreRejectedDrop : AsyncItemReplyOutcome::RejectNoOp;
}

} // namespace devilution
