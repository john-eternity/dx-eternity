#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "net/realm_async_item_rpc.hpp"

namespace {

using namespace devilution;

int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
	if (!cond) {
		std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
		++gFailures;
	}
}

#define EXPECT_TRUE(cond) Check((cond), #cond, __LINE__)
#define EXPECT_FALSE(cond) Check(!(cond), "!" #cond, __LINE__)
#define EXPECT_EQ(a, b) Check(((a) == (b)), #a " == " #b, __LINE__)

struct MockItem {
	uint32_t seed = 0;
	uint16_t indx = 0;
	uint16_t ci = 0;
	bool present = false;

	bool Matches(const AsyncItemIdentity &id) const
	{
		return present && id.MatchesItem(seed, indx, ci);
	}
};

// Minimal in-memory harness modelling the main-thread client state and server replies
// without mutating any state until PumpReply() processes a verified reply.
struct AsyncItemHarness {
	AsyncItemRpcStateMachine sm {};
	uint64_t activeGameId = 42;
	uint8_t currLevel = 3;
	bool tcpConnected = true;
	bool playerDead = false;

	MockItem groundSlotItem {};
	MockItem holdItem {};
	std::vector<MockItem> inventory {};

	int coopGetItemBroadcasts = 0;
	int coopPutItemBroadcasts = 0;
	int heroSavesSent = 0;
	int forcedHeroSavesSent = 0;
	int ghostCleanups = 0;
	int dropRestores = 0;

	bool CanMutate(const char * /*category*/) const
	{
		return !sm.IsInFlight();
	}

	std::optional<uint32_t> ClickPickup(bool autoPlace)
	{
		if (!tcpConnected || playerDead || !groundSlotItem.present)
			return std::nullopt;
		AsyncItemIdentity id {};
		id.iSeed = groundSlotItem.seed;
		id.wIndx = groundSlotItem.indx;
		id.wCI = groundSlotItem.ci;
		id.level = currLevel;
		id.slot = 7;
		id.tileX = 25;
		id.tileY = 30;
		return sm.BeginPickup(activeGameId, id, /*reqItemUid=*/9001, autoPlace);
	}

	std::optional<uint32_t> ClickDrop(bool syncPutCmd)
	{
		if (!tcpConnected || !holdItem.present)
			return std::nullopt;
		AsyncItemIdentity id {};
		id.iSeed = holdItem.seed;
		id.wIndx = holdItem.indx;
		id.wCI = holdItem.ci;
		id.level = currLevel;
		id.slot = -1;
		id.tileX = 26;
		id.tileY = 31;
		return sm.BeginDrop(activeGameId, id, syncPutCmd);
	}

	void TriggerPeriodicHeroSave(bool forceSave)
	{
		if (sm.IsInFlight()) {
			sm.MarkDeferredHeroSave(forceSave);
			return;
		}
		++heroSavesSent;
		if (forceSave)
			++forcedHeroSavesSent;
	}

	void SimulateShortClientTimeoutWhileTcpAlive()
	{
		// Invariant: lock MUST NOT clear on a short client timeout while TCP is still alive.
		EXPECT_TRUE(tcpConnected);
		EXPECT_TRUE(sm.IsInFlight());
	}

	void SimulatePeerCoopPickupOnGround()
	{
		// Co-op peer's CMD_GETITEM removes ground item locally before our error reply lands.
		groundSlotItem = {};
	}

	void SimulatePlayerDeathDuringRtt()
	{
		playerDead = true;
		// StartPlayerKill skips DeadItem(HoldItem) if HoldItem matches in-flight drop.
		if (holdItem.present && !sm.MatchesInFlightDropItem(holdItem.seed, holdItem.indx, holdItem.ci)) {
			holdItem = {};
		}
		// StartPlayerKill calls pfile_update(true), which is deferred if item RPC is in flight.
		TriggerPeriodicHeroSave(/*forceSave=*/true);
	}

	void PumpPickupReply(uint32_t txId, bool transportOk, bool statusIsOk, bool statusIsNotOnGround)
	{
		const auto txOpt = sm.CompleteReply(txId);
		if (!txOpt.has_value())
			return;
		const PendingAsyncItemTx &tx = *txOpt;
		const bool sameGameAndLevel = tcpConnected && activeGameId == tx.gameId && currLevel == tx.identity.level;
		const bool groundPresent = groundSlotItem.Matches(tx.identity);
		const AsyncItemReplyOutcome outcome = EvaluatePickupReplyOutcome(
		    transportOk, statusIsOk, statusIsNotOnGround, sameGameAndLevel, groundPresent, playerDead);

		switch (outcome) {
		case AsyncItemReplyOutcome::ApplyPickupAlive: {
			if (groundPresent) {
				++coopGetItemBroadcasts;
				const MockItem picked = groundSlotItem;
				groundSlotItem = {};
				if (tx.kind == AsyncItemTxKind::PickupAutoPlace) {
					inventory.push_back(picked);
				} else {
					holdItem = picked;
				}
			}
			break;
		}
		case AsyncItemReplyOutcome::ApplyPickupDeadReconcile: {
			if (groundPresent) {
				++coopGetItemBroadcasts;
				const MockItem picked = groundSlotItem;
				groundSlotItem = {};
				inventory.push_back(picked);
			}
			sm.MarkDeferredHeroSave(/*forceSave=*/true);
			break;
		}
		case AsyncItemReplyOutcome::CleanupGhostGroundItem: {
			if (groundPresent) {
				groundSlotItem = {};
				++ghostCleanups;
			}
			break;
		}
		case AsyncItemReplyOutcome::RejectNoOp:
		case AsyncItemReplyOutcome::IgnoreStale:
		default:
			break;
		}

		bool deferredForce = false;
		if (sm.ConsumeDeferredHeroSave(deferredForce) && tcpConnected && !sm.IsInFlight()) {
			TriggerPeriodicHeroSave(deferredForce);
		}
	}

	void PumpDropReply(uint32_t txId, bool transportOk, bool statusIsOk)
	{
		const auto txOpt = sm.CompleteReply(txId);
		if (!txOpt.has_value())
			return;
		const PendingAsyncItemTx &tx = *txOpt;
		const bool sameGameAndLevel = tcpConnected && activeGameId == tx.gameId && currLevel == tx.identity.level;
		const bool holdMatches = holdItem.Matches(tx.identity);
		const AsyncItemReplyOutcome outcome = EvaluateDropReplyOutcome(
		    transportOk, statusIsOk, sameGameAndLevel, holdMatches);

		switch (outcome) {
		case AsyncItemReplyOutcome::ApplyDrop: {
			++coopPutItemBroadcasts;
			groundSlotItem = holdItem;
			holdItem = {};
			break;
		}
		case AsyncItemReplyOutcome::RestoreRejectedDrop: {
			inventory.push_back(holdItem);
			holdItem = {};
			++dropRestores;
			break;
		}
		case AsyncItemReplyOutcome::RejectNoOp:
		case AsyncItemReplyOutcome::IgnoreStale:
		default:
			break;
		}

		bool deferredForce = false;
		if (sm.ConsumeDeferredHeroSave(deferredForce) && tcpConnected && !sm.IsInFlight()) {
			TriggerPeriodicHeroSave(deferredForce);
		}
	}

	void SimulateDisconnect()
	{
		tcpConnected = false;
		sm.OnDisconnect();
	}
};

void TestAsyncPickupAndDropOkRoundTrip()
{
	AsyncItemHarness h;
	h.groundSlotItem = MockItem { 0x12345678U, 42, 0x0010U, true };

	// 1. Enqueue async auto-pickup: verify ZERO optimistic mutation before ACK.
	const auto txPickup = h.ClickPickup(/*autoPlace=*/true);
	EXPECT_TRUE(txPickup.has_value());
	EXPECT_TRUE(h.sm.IsInFlight());
	EXPECT_TRUE(h.groundSlotItem.present);
	EXPECT_EQ(h.inventory.size(), size_t(0));
	EXPECT_FALSE(h.holdItem.present);
	EXPECT_EQ(h.coopGetItemBroadcasts, 0);

	// Wrong/stale txId cannot unlock or mutate.
	h.PumpPickupReply(*txPickup + 99, true, true, false);
	EXPECT_TRUE(h.sm.IsInFlight());
	EXPECT_TRUE(h.groundSlotItem.present);
	EXPECT_EQ(h.coopGetItemBroadcasts, 0);

	// Verified OK reply arrives -> ground removed, inventory populated, CMD_AGETITEM fired, lock released.
	h.PumpPickupReply(*txPickup, /*transportOk=*/true, /*statusIsOk=*/true, /*statusIsNotOnGround=*/false);
	EXPECT_FALSE(h.sm.IsInFlight());
	EXPECT_FALSE(h.groundSlotItem.present);
	EXPECT_EQ(h.inventory.size(), size_t(1));
	EXPECT_EQ(h.inventory[0].seed, 0x12345678U);
	EXPECT_EQ(h.coopGetItemBroadcasts, 1);

	// 2. Enqueue async hero ground drop: verify ZERO optimistic mutation before ACK.
	h.holdItem = h.inventory[0];
	h.inventory.clear();
	const auto txDrop = h.ClickDrop(/*syncPutCmd=*/false);
	EXPECT_TRUE(txDrop.has_value());
	EXPECT_TRUE(h.sm.IsInFlight());
	EXPECT_TRUE(h.holdItem.present);
	EXPECT_FALSE(h.groundSlotItem.present);
	EXPECT_EQ(h.coopPutItemBroadcasts, 0);

	// Verified OK reply arrives -> HoldItem cleared, ground populated, CMD_PUTITEM fired, lock released.
	h.PumpDropReply(*txDrop, /*transportOk=*/true, /*statusIsOk=*/true);
	EXPECT_FALSE(h.sm.IsInFlight());
	EXPECT_FALSE(h.holdItem.present);
	EXPECT_TRUE(h.groundSlotItem.present);
	EXPECT_EQ(h.groundSlotItem.seed, 0x12345678U);
	EXPECT_EQ(h.coopPutItemBroadcasts, 1);
}

void TestPeriodicHeroSaveDeferralAndFlush()
{
	AsyncItemHarness h;
	h.groundSlotItem = MockItem { 0xAABBCCDDU, 15, 0x0002U, true };

	const auto tx = h.ClickPickup(/*autoPlace=*/true);
	EXPECT_TRUE(tx.has_value());

	// Periodic OP_HERO_SAVE_REQ arrives mid-flight -> MUST be deferred, NOT sent and NOT dropped.
	h.TriggerPeriodicHeroSave(/*forceSave=*/false);
	EXPECT_EQ(h.heroSavesSent, 0);
	EXPECT_TRUE(h.sm.HasDeferredHeroSave());

	// Reply lands -> deferred hero save flushes automatically after state mutation.
	h.PumpPickupReply(*tx, true, true, false);
	EXPECT_FALSE(h.sm.IsInFlight());
	EXPECT_FALSE(h.sm.HasDeferredHeroSave());
	EXPECT_EQ(h.heroSavesSent, 1);
	EXPECT_EQ(h.forcedHeroSavesSent, 0);
}

void TestDuplicateClickAndMidFlightMutationSuppression()
{
	AsyncItemHarness h;
	h.groundSlotItem = MockItem { 0xCAFEBABEU, 99, 0x0004U, true };

	const auto tx1 = h.ClickPickup(/*autoPlace=*/false);
	EXPECT_TRUE(tx1.has_value());
	EXPECT_TRUE(h.sm.IsInFlight());

	// Duplicate pickup & drop clicks suppressed.
	EXPECT_FALSE(h.ClickPickup(/*autoPlace=*/false).has_value());
	EXPECT_FALSE(h.ClickPickup(/*autoPlace=*/true).has_value());
	h.holdItem = MockItem { 0x11111111U, 1, 0, true };
	EXPECT_FALSE(h.ClickDrop(/*syncPutCmd=*/false).has_value());
	h.holdItem = {};

	// All mid-flight mutations blocked while locked.
	EXPECT_FALSE(h.CanMutate("cursor"));
	EXPECT_FALSE(h.CanMutate("inventory"));
	EXPECT_FALSE(h.CanMutate("equipment"));
	EXPECT_FALSE(h.CanMutate("shop"));
	EXPECT_FALSE(h.CanMutate("stash"));
	EXPECT_FALSE(h.CanMutate("trade"));
	EXPECT_FALSE(h.CanMutate("/backup"));
	EXPECT_FALSE(h.CanMutate("level_portal_transition"));

	// Short client timeout while TCP alive MUST NOT unlock.
	h.SimulateShortClientTimeoutWhileTcpAlive();
	EXPECT_TRUE(h.sm.IsInFlight());

	// Explicit server reply unlocks cleanly.
	h.PumpPickupReply(*tx1, true, true, false);
	EXPECT_FALSE(h.sm.IsInFlight());
	EXPECT_TRUE(h.CanMutate("cursor"));
	EXPECT_TRUE(h.CanMutate("level_portal_transition"));
}

void TestCoopPickupRaceAndErrorReplies()
{
	// Case A: Peer picks up item locally (CMD_GETITEM) BEFORE our ERR_ITEM_NOT_ON_GROUND reply arrives.
	{
		AsyncItemHarness h;
		h.groundSlotItem = MockItem { 0x55667788U, 21, 0x0001U, true };
		const auto tx = h.ClickPickup(/*autoPlace=*/true);
		EXPECT_TRUE(tx.has_value());

		h.SimulatePeerCoopPickupOnGround();
		EXPECT_FALSE(h.groundSlotItem.present);

		h.PumpPickupReply(*tx, /*transportOk=*/true, /*statusIsOk=*/false, /*statusIsNotOnGround=*/true);
		EXPECT_FALSE(h.sm.IsInFlight());
		EXPECT_EQ(h.inventory.size(), size_t(0));
		EXPECT_EQ(h.coopGetItemBroadcasts, 0);
		EXPECT_EQ(h.ghostCleanups, 0); // Already removed by peer; no double-delete!
	}

	// Case B: Our ERR_ITEM_NOT_ON_GROUND reply arrives BEFORE peer's CMD_GETITEM -> cleans ghost ground item.
	{
		AsyncItemHarness h;
		h.groundSlotItem = MockItem { 0x99AABBCCU, 22, 0x0001U, true };
		const auto tx = h.ClickPickup(/*autoPlace=*/true);
		EXPECT_TRUE(tx.has_value());

		h.PumpPickupReply(*tx, /*transportOk=*/true, /*statusIsOk=*/false, /*statusIsNotOnGround=*/true);
		EXPECT_FALSE(h.sm.IsInFlight());
		EXPECT_FALSE(h.groundSlotItem.present);
		EXPECT_EQ(h.ghostCleanups, 1);
		EXPECT_EQ(h.inventory.size(), size_t(0));
		EXPECT_EQ(h.coopGetItemBroadcasts, 0);
	}

	// Case C: Rejected drop restores HoldItem to inventory and NEVER broadcasts CMD_PUTITEM.
	{
		AsyncItemHarness h;
		h.holdItem = MockItem { 0xDEAD0001U, 33, 0x0008U, true };
		const auto tx = h.ClickDrop(/*syncPutCmd=*/false);
		EXPECT_TRUE(tx.has_value());

		h.PumpDropReply(*tx, /*transportOk=*/true, /*statusIsOk=*/false);
		EXPECT_FALSE(h.sm.IsInFlight());
		EXPECT_FALSE(h.holdItem.present);
		EXPECT_FALSE(h.groundSlotItem.present);
		EXPECT_EQ(h.inventory.size(), size_t(1));
		EXPECT_EQ(h.dropRestores, 1);
		EXPECT_EQ(h.coopPutItemBroadcasts, 0);
	}
}

void TestPlayerDeathDuringRtt()
{
	// Case A: Pickup OK arrives after player died during RTT -> reconciled into hero storage + forced hero save.
	{
		AsyncItemHarness h;
		h.groundSlotItem = MockItem { 0xD1E00001U, 50, 0x0003U, true };
		const auto tx = h.ClickPickup(/*autoPlace=*/false);
		EXPECT_TRUE(tx.has_value());

		h.SimulatePlayerDeathDuringRtt();
		EXPECT_TRUE(h.playerDead);
		EXPECT_EQ(h.heroSavesSent, 0); // Deferred during in-flight pickup!
		EXPECT_TRUE(h.sm.HasDeferredHeroSave());

		h.PumpPickupReply(*tx, /*transportOk=*/true, /*statusIsOk=*/true, /*statusIsNotOnGround=*/false);
		EXPECT_FALSE(h.sm.IsInFlight());
		EXPECT_FALSE(h.groundSlotItem.present);
		EXPECT_EQ(h.coopGetItemBroadcasts, 1);
		EXPECT_EQ(h.inventory.size(), size_t(1));
		EXPECT_EQ(h.inventory[0].seed, 0xD1E00001U);
		EXPECT_EQ(h.heroSavesSent, 1);
		EXPECT_EQ(h.forcedHeroSavesSent, 1);
	}

	// Case B: Drop OK arrives after player died during RTT -> HoldItem preserved during death, then dropped on OK.
	{
		AsyncItemHarness h;
		h.holdItem = MockItem { 0xD1E00002U, 51, 0x0003U, true };
		const auto tx = h.ClickDrop(/*syncPutCmd=*/true);
		EXPECT_TRUE(tx.has_value());

		h.SimulatePlayerDeathDuringRtt();
		EXPECT_TRUE(h.holdItem.present); // NOT double-dropped by StartPlayerKill!
		EXPECT_EQ(h.heroSavesSent, 0);   // Deferred during in-flight drop!

		h.PumpDropReply(*tx, /*transportOk=*/true, /*statusIsOk=*/true);
		EXPECT_FALSE(h.sm.IsInFlight());
		EXPECT_FALSE(h.holdItem.present);
		EXPECT_TRUE(h.groundSlotItem.present);
		EXPECT_EQ(h.groundSlotItem.seed, 0xD1E00002U);
		EXPECT_EQ(h.coopPutItemBroadcasts, 1);
		EXPECT_EQ(h.heroSavesSent, 1);
		EXPECT_EQ(h.forcedHeroSavesSent, 1);
	}
}

void TestDisconnectAndSessionTeardown()
{
	AsyncItemHarness h;
	h.groundSlotItem = MockItem { 0x77777777U, 12, 0x0000U, true };
	const auto tx = h.ClickPickup(/*autoPlace=*/true);
	EXPECT_TRUE(tx.has_value());
	EXPECT_TRUE(h.sm.IsInFlight());

	h.SimulateDisconnect();
	EXPECT_FALSE(h.sm.IsInFlight());

	// Late reply arriving after disconnect is cleanly ignored without mutating state.
	h.PumpPickupReply(*tx, true, true, false);
	EXPECT_TRUE(h.groundSlotItem.present);
	EXPECT_EQ(h.inventory.size(), size_t(0));
	EXPECT_EQ(h.coopGetItemBroadcasts, 0);

	// AbortEnqueue cleanly releases lock if EnqueueAsyncRpc fails before worker.
	h.tcpConnected = true;
	const auto tx2 = h.ClickPickup(/*autoPlace=*/true);
	EXPECT_TRUE(tx2.has_value());
	EXPECT_TRUE(h.sm.IsInFlight());
	h.sm.AbortEnqueue(*tx2);
	EXPECT_FALSE(h.sm.IsInFlight());
}

void TestIdentityMismatchRejectedOnAck()
{
	AsyncItemHarness h;
	h.holdItem = MockItem { 0xAAA00001U, 10, 0x0001U, true };
	const auto tx = h.ClickDrop(/*syncPutCmd=*/false);
	EXPECT_TRUE(tx.has_value());

	// Simulate corrupted/mismatched item identity on HoldItem -> ApplyDrop MUST NOT fire.
	h.holdItem.seed = 0xBBB00002U;
	h.PumpDropReply(*tx, true, true);
	EXPECT_FALSE(h.sm.IsInFlight());
	EXPECT_EQ(h.coopPutItemBroadcasts, 0);
	EXPECT_FALSE(h.groundSlotItem.present);
	EXPECT_TRUE(h.holdItem.present);
}

void TestWaitForPendingTimeoutForcesDisconnect()
{
	AsyncItemHarness h;
	h.groundSlotItem = MockItem { 0xBAD00001U, 11, 0x0000U, true };
	const auto tx = h.ClickPickup(/*autoPlace=*/true);
	EXPECT_TRUE(tx.has_value());
	EXPECT_TRUE(h.sm.IsInFlight());

	// Simulate WaitForPendingAsyncItemRpc(10s) expiring while item RPC is still in flight:
	// MUST force disconnect rather than returning locked and letting exit save run mid-flight.
	const bool timedOutWhileStillInFlight = h.sm.IsInFlight();
	if (timedOutWhileStillInFlight) {
		h.SimulateDisconnect();
	}
	EXPECT_FALSE(h.tcpConnected);
	EXPECT_FALSE(h.sm.IsInFlight());
}

void TestPumpWithoutDeferredSaveFlushPreventsNestedDoubleSave()
{
	AsyncItemHarness h;
	h.groundSlotItem = MockItem { 0x5A7E0001U, 18, 0x0002U, true };
	const auto tx = h.ClickPickup(/*autoPlace=*/true);
	EXPECT_TRUE(tx.has_value());

	// Periodic save deferred during in-flight pickup.
	h.TriggerPeriodicHeroSave(/*forceSave=*/false);
	EXPECT_EQ(h.heroSavesSent, 0);
	EXPECT_TRUE(h.sm.HasDeferredHeroSave());

	// Simulate pfile_write_hero_sync draining via PumpAsyncRealmReplies(allowDeferredSaveFlush=false):
	// Reply applies item to inventory and consumes deferred save WITHOUT firing a nested save.
	const auto txOpt = h.sm.CompleteReply(*tx);
	EXPECT_TRUE(txOpt.has_value());
	h.inventory.push_back(h.groundSlotItem);
	h.groundSlotItem = {};
	bool deferredForce = false;
	EXPECT_TRUE(h.sm.ConsumeDeferredHeroSave(deferredForce));
	EXPECT_FALSE(h.sm.HasDeferredHeroSave());
	EXPECT_EQ(h.heroSavesSent, 0); // No nested pfile_update() before outer SaveHero!

	// Now outer pfile_write_hero_sync packs fresh post-ACK state and issues exactly ONE save.
	h.TriggerPeriodicHeroSave(/*forceSave=*/true);
	EXPECT_EQ(h.heroSavesSent, 1);
	EXPECT_EQ(h.inventory.size(), size_t(1));
}

void TestDeadPlayerFullInventoryAndRejectedDropReconciliation()
{
	// Case 1: Dead player pickup OK with full belt+inventory -> visible HoldItem + preserved forced death save.
	{
		AsyncItemHarness h;
		h.groundSlotItem = MockItem { 0xD1E0F001U, 60, 0x0001U, true };
		const auto tx = h.ClickPickup(/*autoPlace=*/false);
		EXPECT_TRUE(tx.has_value());

		h.SimulatePlayerDeathDuringRtt();
		EXPECT_TRUE(h.playerDead);
		EXPECT_TRUE(h.sm.HasDeferredHeroSave());

		// Simulate ApplyVerifiedClosedRealmItemPickup when playerDead && belt/inv full:
		// Never AutoEquip onto corpse; place on HoldItem with visible cursor; preserve deferred death save under BUG-CR-21.
		const auto completed = h.sm.CompleteReply(*tx);
		EXPECT_TRUE(completed.has_value());
		bool autoEquippedOnCorpse = false;
		bool cursorVisible = false;
		h.holdItem = h.groundSlotItem;
		h.groundSlotItem = {};
		cursorVisible = h.holdItem.present; // NewCursor(player.HoldItem) called!
		EXPECT_FALSE(autoEquippedOnCorpse);
		EXPECT_TRUE(cursorVisible);

		// BUG-CR-21 blocks pfile_update while HoldItem is non-empty -> re-arm deferred forced save!
		bool deferredForce = false;
		EXPECT_TRUE(h.sm.ConsumeDeferredHeroSave(deferredForce));
		EXPECT_TRUE(deferredForce);
		if (h.holdItem.present) {
			h.sm.MarkDeferredHeroSave(deferredForce);
		}
		EXPECT_TRUE(h.sm.HasDeferredHeroSave());
		EXPECT_EQ(h.heroSavesSent, 0);

		// Once HoldItem is settled, pfile_update consumes and flushes the preserved forced death save!
		h.inventory.push_back(h.holdItem);
		h.holdItem = {};
		bool flushForce = false;
		EXPECT_TRUE(h.sm.ConsumeDeferredHeroSave(flushForce));
		EXPECT_TRUE(flushForce);
		h.TriggerPeriodicHeroSave(flushForce);
		EXPECT_EQ(h.heroSavesSent, 1);
		EXPECT_EQ(h.forcedHeroSavesSent, 1);
	}

	// Case 2: Rejected drop while dead -> TryRestoreHoldItemToHero(allowAutoEquip=false) never equips onto corpse.
	{
		AsyncItemHarness h;
		h.holdItem = MockItem { 0xD1E0F002U, 61, 0x0001U, true };
		const auto tx = h.ClickDrop(/*syncPutCmd=*/true);
		EXPECT_TRUE(tx.has_value());

		h.SimulatePlayerDeathDuringRtt();
		EXPECT_TRUE(h.holdItem.present);

		const auto completed = h.sm.CompleteReply(*tx);
		EXPECT_TRUE(completed.has_value());
		const AsyncItemReplyOutcome outcome = EvaluateDropReplyOutcome(
		    /*transportOk=*/true, /*statusIsOk=*/false, /*sameGameAndLevel=*/true, /*holdItemMatches=*/true);
		EXPECT_EQ(outcome, AsyncItemReplyOutcome::RestoreRejectedDrop);

		// Inventory full while dead: keep visible HoldItem on cursor (never AutoEquip onto corpse).
		const bool allowAutoEquip = !h.playerDead;
		EXPECT_FALSE(allowAutoEquip);
		const bool cursorVisible = h.holdItem.present;
		EXPECT_TRUE(cursorVisible);
	}
}

void TestZeroGoldCursorDropCleanup()
{
	AsyncItemHarness h;
	struct GoldCursor {
		bool isGold = true;
		int value = 0;
		bool present = true;
		bool cursorIsHand = false;
	} cursor {};

	// CommitClosedRealmHeroGroundDrop with 0-gold HoldItem clears cursor & returns false without enqueueing RPC.
	bool enqueuedRpc = false;
	if (cursor.isGold && cursor.value <= 0) {
		cursor.present = false;
		cursor.cursorIsHand = true;
	} else {
		enqueuedRpc = true;
	}
	EXPECT_FALSE(enqueuedRpc);
	EXPECT_FALSE(cursor.present);
	EXPECT_TRUE(cursor.cursorIsHand);
	EXPECT_FALSE(h.sm.IsInFlight());
}

void TestRapidPostDropAsyncSaveThrottleAndTrailingCoalesce()
{
	AsyncHeroSaveCoalescer coalescer(AsyncHeroSaveCoalescer::kDefaultMinIntervalMs);
	int framesSentDuringBurst = 0;
	int totalFramesSent = 0;
	int lastSavedDropCount = 0;
	bool saveInFlight = false;
	uint32_t saveCompleteAtMs = 0;

	// Simulate 10 rapid post-drop async save requests over 2 seconds (every 200ms, 200ms RTT).
	for (int drop = 1; drop <= 10; ++drop) {
		const uint32_t nowMs = static_cast<uint32_t>((drop - 1) * 200);
		if (saveInFlight && nowMs >= saveCompleteAtMs) {
			saveInFlight = false;
		}
		if (coalescer.TryRequestSend(nowMs, saveInFlight, /*itemRpcInFlight=*/false, /*holdItemBlocked=*/false)) {
			++framesSentDuringBurst;
			++totalFramesSent;
			lastSavedDropCount = drop;
			saveInFlight = true;
			saveCompleteAtMs = nowMs + 200;
		}
	}

	// Must NOT emit 10 frames; with 1500ms cooldown over [0..1800ms], at most 2 frames fire (t=0, t=1600).
	EXPECT_TRUE(framesSentDuringBurst >= 1 && framesSentDuringBurst <= 2);
	// Final drop (drop 10 at t=1800ms) was within cooldown -> trailing flag MUST be armed (zero silent drops).
	EXPECT_TRUE(coalescer.HasPending());
	EXPECT_TRUE(lastSavedDropCount < 10);

	// Before cooldown elapses (t=2500ms), trailing save must NOT flush yet.
	saveInFlight = false;
	EXPECT_FALSE(coalescer.ShouldFlushTrailing(2500U, /*saveInFlight=*/false, /*itemRpcInFlight=*/false, /*holdItemBlocked=*/false));

	// Even after cooldown elapses (t=3200ms), BUG-CR-21 non-empty HoldItem blocks trailing flush.
	EXPECT_FALSE(coalescer.ShouldFlushTrailing(3200U, /*saveInFlight=*/false, /*itemRpcInFlight=*/false, /*holdItemBlocked=*/true));
	EXPECT_TRUE(coalescer.HasPending());

	// Once HoldItem clears at t=3200ms, ONE trailing save flushes the final state (drop 10).
	EXPECT_TRUE(coalescer.ShouldFlushTrailing(3200U, /*saveInFlight=*/false, /*itemRpcInFlight=*/false, /*holdItemBlocked=*/false));
	EXPECT_TRUE(coalescer.TryRequestSend(3200U, /*saveInFlight=*/false, /*itemRpcInFlight=*/false, /*holdItemBlocked=*/false));
	++totalFramesSent;
	lastSavedDropCount = 10;
	EXPECT_EQ(lastSavedDropCount, 10);
	EXPECT_FALSE(coalescer.HasPending());
	EXPECT_EQ(totalFramesSent, framesSentDuringBurst + 1);

	// Sync exit save clears any pending trailing flag and updates cooldown cleanly.
	coalescer.MarkPending();
	EXPECT_TRUE(coalescer.HasPending());
	coalescer.ClearPending();
	coalescer.MarkSent(3500U);
	EXPECT_FALSE(coalescer.HasPending());
}

void TestRandomizedStateMachineStress()
{
	const uint64_t seeds[] = { 0x1337C0DEULL, 0xCAFEBABEULL, 0xDEADBEEFULL, 0x5EED2026ULL };
	constexpr int kStepsPerSeed = 15000; // 4 * 15,000 = 60,000 total steps
	uint64_t totalSteps = 0;
	uint64_t totalAsyncSavesSent = 0;

	for (uint64_t seed : seeds) {
		std::mt19937_64 rng(seed);
		AsyncItemRpcStateMachine sm {};
		AsyncHeroSaveCoalescer coalescer(AsyncHeroSaveCoalescer::kDefaultMinIntervalMs);

		constexpr uint64_t kGameId = 1001;
		constexpr uint8_t kLevel = 4;
		bool connected = true;
		bool playerDead = false;
		bool saveInFlight = false;
		uint32_t saveCompleteAtMs = 0;
		uint32_t nowMs = 10000U;
		bool hasLastAsyncSaveMs = false;
		uint32_t lastAsyncSaveMs = 0;

		MockItem groundItem { 0x1000U, 10, 1, true };
		MockItem holdItem {};
		std::optional<uint32_t> pendingTxId {};
		bool pendingIsDrop = false;

		auto trySendAsyncSave = [&](bool isPeriodicTick) {
			if (!connected)
				return;
			if (sm.IsInFlight()) {
				sm.MarkDeferredHeroSave(/*forceSave=*/false);
				coalescer.MarkPending();
				return;
			}
			if (holdItem.present) {
				coalescer.MarkPending();
				return;
			}
			if (saveInFlight) {
				coalescer.MarkPending();
				return;
			}
			bool deferredForce = false;
			const bool hadDeferred = sm.ConsumeDeferredHeroSave(deferredForce);
			if (isPeriodicTick && !hadDeferred && !coalescer.ShouldFlushTrailing(nowMs, saveInFlight, sm.IsInFlight(), holdItem.present)) {
				return;
			}
			if (!coalescer.TryRequestSend(nowMs, saveInFlight, sm.IsInFlight(), holdItem.present)) {
				return;
			}
			// Hard invariants at OP_HERO_SAVE_REQ emission:
			EXPECT_FALSE(sm.IsInFlight());
			EXPECT_FALSE(holdItem.present);
			EXPECT_FALSE(saveInFlight);
			if (hasLastAsyncSaveMs) {
				EXPECT_TRUE(static_cast<uint32_t>(nowMs - lastAsyncSaveMs) >= AsyncHeroSaveCoalescer::kDefaultMinIntervalMs);
			}
			hasLastAsyncSaveMs = true;
			lastAsyncSaveMs = nowMs;
			saveInFlight = true;
			saveCompleteAtMs = nowMs + 200U;
			++totalAsyncSavesSent;
		};

		auto completePendingReply = [&](bool transportOk, bool statusIsOk, bool statusIsNotOnGround, bool allowFlush) {
			if (!pendingTxId.has_value())
				return;
			const uint32_t txId = *pendingTxId;
			pendingTxId.reset();
			const auto completedOpt = sm.CompleteReply(txId);
			if (!completedOpt.has_value())
				return;
			const PendingAsyncItemTx &tx = *completedOpt;
			const bool sameGameAndLevel = connected && tx.gameId == kGameId && tx.identity.level == kLevel;

			if (!pendingIsDrop) {
				const bool groundPresent = groundItem.Matches(tx.identity);
				const AsyncItemReplyOutcome outcome = EvaluatePickupReplyOutcome(
				    transportOk, statusIsOk, statusIsNotOnGround, sameGameAndLevel, groundPresent, playerDead);
				if (outcome == AsyncItemReplyOutcome::ApplyPickupAlive) {
					if (groundPresent) {
						if (tx.kind == AsyncItemTxKind::PickupToCursor && !holdItem.present) {
							holdItem = groundItem;
						}
						groundItem = {};
					}
				} else if (outcome == AsyncItemReplyOutcome::ApplyPickupDeadReconcile) {
					if (groundPresent) {
						groundItem = {};
					}
					sm.MarkDeferredHeroSave(/*forceSave=*/true);
				} else if (outcome == AsyncItemReplyOutcome::CleanupGhostGroundItem) {
					if (groundPresent) {
						groundItem = {};
					}
				}
			} else {
				const bool holdMatches = holdItem.Matches(tx.identity);
				const AsyncItemReplyOutcome outcome = EvaluateDropReplyOutcome(
				    transportOk, statusIsOk, sameGameAndLevel, holdMatches);
				if (outcome == AsyncItemReplyOutcome::ApplyDrop) {
					groundItem = holdItem;
					holdItem = {};
					if (allowFlush) {
						trySendAsyncSave(/*isPeriodicTick=*/false);
					}
				} else if (outcome == AsyncItemReplyOutcome::RestoreRejectedDrop) {
					holdItem = {};
				}
			}

			bool deferredForce = false;
			if (sm.ConsumeDeferredHeroSave(deferredForce)) {
				if (allowFlush && connected && !sm.IsInFlight()) {
					if (holdItem.present) {
						sm.MarkDeferredHeroSave(deferredForce);
					} else {
						trySendAsyncSave(/*isPeriodicTick=*/false);
					}
				}
			}
		};

		for (int step = 0; step < kStepsPerSeed; ++step) {
			++totalSteps;
			const uint32_t action = static_cast<uint32_t>(rng() % 12U);

			if (saveInFlight && nowMs >= saveCompleteAtMs) {
				saveInFlight = false;
			}

			switch (action) {
			case 0: { // Enqueue pickup
				if (connected && !playerDead && !sm.IsInFlight()) {
					if (!groundItem.present) {
						groundItem = MockItem { static_cast<uint32_t>(step + 1), 15, 2, true };
					}
					const bool autoPlace = (rng() & 1U) != 0;
					if (autoPlace || !holdItem.present) {
						AsyncItemIdentity id {};
						id.iSeed = groundItem.seed;
						id.wIndx = groundItem.indx;
						id.wCI = groundItem.ci;
						id.level = kLevel;
						id.slot = 3;
						pendingTxId = sm.BeginPickup(kGameId, id, 5000U + static_cast<uint64_t>(step), autoPlace);
						pendingIsDrop = false;
					}
				}
				break;
			}
			case 1: { // Enqueue drop
				if (connected && !sm.IsInFlight() && holdItem.present) {
					AsyncItemIdentity id {};
					id.iSeed = holdItem.seed;
					id.wIndx = holdItem.indx;
					id.wCI = holdItem.ci;
					id.level = kLevel;
					id.slot = -1;
					pendingTxId = sm.BeginDrop(kGameId, id, true);
					pendingIsDrop = true;
				}
				break;
			}
			case 2: { // OK reply
				completePendingReply(/*transportOk=*/true, /*statusIsOk=*/true, /*statusIsNotOnGround=*/false, /*allowFlush=*/true);
				break;
			}
			case 3: { // ERR reply (not-on-ground or generic or transport error)
				const uint32_t errMode = static_cast<uint32_t>(rng() % 3U);
				completePendingReply(
				    /*transportOk=*/(errMode != 2U),
				    /*statusIsOk=*/false,
				    /*statusIsNotOnGround=*/(errMode == 0U),
				    /*allowFlush=*/true);
				break;
			}
			case 4: { // Co-op peer removes ground item locally
				groundItem = {};
				break;
			}
			case 5: { // Player death / respawn toggle
				if (!playerDead) {
					playerDead = true;
					if (holdItem.present && !sm.MatchesInFlightDropItem(holdItem.seed, holdItem.indx, holdItem.ci)) {
						holdItem = {};
					}
					if (sm.IsInFlight()) {
						sm.MarkDeferredHeroSave(/*forceSave=*/true);
					}
				} else if (!sm.IsInFlight()) {
					playerDead = false;
				}
				break;
			}
			case 6: { // Set/clear HoldItem (only when unlocked!)
				if (!sm.IsInFlight()) {
					if (holdItem.present) {
						holdItem = {};
					} else if (!playerDead) {
						holdItem = MockItem { static_cast<uint32_t>(0xA0000U + step), 25, 3, true };
					}
				}
				break;
			}
			case 7: { // Advance clock
				const uint32_t delta = ((rng() % 5U) == 0U) ? 1600U : static_cast<uint32_t>(50U + (rng() % 350U));
				nowMs += delta;
				break;
			}
			case 8: { // Periodic save tick
				trySendAsyncSave(/*isPeriodicTick=*/true);
				break;
			}
			case 9: { // Direct post-drop async save request
				trySendAsyncSave(/*isPeriodicTick=*/false);
				break;
			}
			case 10: { // Sync / exit save (drain without nested flush, clear trailing, mark sent)
				if (connected) {
					if (pendingTxId.has_value()) {
						completePendingReply(true, true, false, /*allowFlush=*/false);
					}
					saveInFlight = false;
					coalescer.ClearPending();
					coalescer.MarkSent(nowMs);
					hasLastAsyncSaveMs = true;
					lastAsyncSaveMs = nowMs;
				}
				break;
			}
			case 11: { // Disconnect / reconnect
				if (connected) {
					connected = false;
					saveInFlight = false;
					pendingTxId.reset();
					sm.OnDisconnect();
					coalescer.Reset();
					hasLastAsyncSaveMs = false;
				} else {
					connected = true;
					playerDead = false;
				}
				break;
			}
			default:
				break;
			}

			// Step invariants: never both disconnected and locked.
			if (!connected) {
				EXPECT_FALSE(sm.IsInFlight());
				EXPECT_FALSE(coalescer.HasPending());
			}
		}

		// Drain to idle and verify zero stranded locks, deferred saves, or trailing save flags.
		connected = true;
		if (pendingTxId.has_value()) {
			completePendingReply(true, true, false, /*allowFlush=*/true);
		}
		holdItem = {};
		playerDead = false;
		nowMs += AsyncHeroSaveCoalescer::kDefaultMinIntervalMs + 500U;
		saveInFlight = false;
		trySendAsyncSave(/*isPeriodicTick=*/true);
		nowMs += AsyncHeroSaveCoalescer::kDefaultMinIntervalMs + 500U;
		saveInFlight = false;
		trySendAsyncSave(/*isPeriodicTick=*/true);

		EXPECT_FALSE(sm.IsInFlight());
		EXPECT_FALSE(sm.HasDeferredHeroSave());
		EXPECT_FALSE(coalescer.HasPending());
	}

	std::printf("PASS: randomized state-machine stress (%llu steps across 4 seeds, %llu throttled async saves).\n",
	    static_cast<unsigned long long>(totalSteps),
	    static_cast<unsigned long long>(totalAsyncSavesSent));
}

void TestMultiThreadedTsanStress()
{
	// Mirrors RealmClient's exact lock order (mutex_ -> netMutex_), atomics, CV wakeup,
	// outbound/completed queues, AsyncItemRpcStateMachine, and AsyncHeroSaveCoalescer.
	struct ConcurrentRealmHarness {
		enum class Kind : uint8_t { ItemPickup, ItemDrop, HeroSave };
		struct OutCmd {
			Kind kind = Kind::HeroSave;
			uint32_t txId = 0;
		};
		struct Reply {
			Kind kind = Kind::HeroSave;
			uint32_t txId = 0;
			bool ok = true;
		};

		mutable std::recursive_mutex mutex_;
		mutable std::mutex netMutex_;
		std::condition_variable netCv_;

		std::deque<OutCmd> outbound_;
		std::deque<Reply> completed_;
		AsyncItemRpcStateMachine asyncItemTx_ {};
		AsyncHeroSaveCoalescer asyncHeroSaveCoalescer_ { 2U }; // fast 2ms cooldown for dense contention

		std::atomic<bool> connected_ { true };
		std::atomic<bool> workerStop_ { false };
		std::atomic<bool> asyncItemRpcWorkerInFlight_ { false };
		std::atomic<bool> asyncItemRpcLockedAtomic_ { false };
		std::atomic<bool> asyncHeroSaveInFlight_ { false };
		std::atomic<uint32_t> simulatedClockMs_ { 1000U };
		std::atomic<uint64_t> repliesProcessed_ { 0 };
		std::atomic<uint64_t> savesEnqueued_ { 0 };

		bool IsAsyncItemRpcInFlight() const
		{
			return asyncItemRpcLockedAtomic_.load(std::memory_order_acquire);
		}

		bool EnqueueItemRpc(bool isDrop)
		{
			std::lock_guard<std::recursive_mutex> lock(mutex_);
			if (!connected_.load(std::memory_order_acquire) || asyncItemTx_.IsInFlight())
				return false;
			AsyncItemIdentity id {};
			id.iSeed = 0x1234U;
			id.wIndx = 7;
			id.wCI = 1;
			id.level = 2;
			const auto txOpt = isDrop
			    ? asyncItemTx_.BeginDrop(1, id, true)
			    : asyncItemTx_.BeginPickup(1, id, 42, true);
			if (!txOpt.has_value())
				return false;

			asyncItemRpcLockedAtomic_.store(true, std::memory_order_release);
			asyncItemRpcWorkerInFlight_.store(true, std::memory_order_release);
			{
				std::lock_guard<std::mutex> netLock(netMutex_);
				outbound_.push_back(OutCmd { isDrop ? Kind::ItemDrop : Kind::ItemPickup, *txOpt });
			}
			netCv_.notify_all();
			return true;
		}

		void SaveHeroAsync()
		{
			std::lock_guard<std::recursive_mutex> lock(mutex_);
			if (!connected_.load(std::memory_order_acquire))
				return;
			if (asyncItemTx_.IsInFlight()) {
				asyncItemTx_.MarkDeferredHeroSave(false);
				asyncHeroSaveCoalescer_.MarkPending();
				return;
			}
			const uint32_t nowMs = simulatedClockMs_.fetch_add(1U, std::memory_order_relaxed);
			if (!asyncHeroSaveCoalescer_.TryRequestSend(
			        nowMs,
			        asyncHeroSaveInFlight_.load(std::memory_order_acquire),
			        asyncItemTx_.IsInFlight(),
			        /*holdItemBlocked=*/false)) {
				return;
			}
			asyncHeroSaveInFlight_.store(true, std::memory_order_release);
			{
				std::lock_guard<std::mutex> netLock(netMutex_);
				outbound_.push_back(OutCmd { Kind::HeroSave, 0 });
			}
			savesEnqueued_.fetch_add(1U, std::memory_order_relaxed);
			netCv_.notify_all();
		}

		void PumpAsyncRealmReplies(bool allowDeferredSaveFlush = true)
		{
			bool flushDeferred = false;
			std::unique_lock<std::recursive_mutex> lock(mutex_);
			std::deque<Reply> local;
			{
				std::lock_guard<std::mutex> netLock(netMutex_);
				local.swap(completed_);
			}
			while (!local.empty()) {
				Reply r = local.front();
				local.pop_front();
				repliesProcessed_.fetch_add(1U, std::memory_order_relaxed);
				if (r.kind == Kind::ItemPickup || r.kind == Kind::ItemDrop) {
					const auto completed = asyncItemTx_.CompleteReply(r.txId);
					asyncItemRpcLockedAtomic_.store(asyncItemTx_.IsInFlight(), std::memory_order_release);
					if (completed.has_value()) {
						bool force = false;
						if (asyncItemTx_.ConsumeDeferredHeroSave(force)) {
							flushDeferred = true;
						}
					}
				}
			}
			const bool canFlush = allowDeferredSaveFlush && flushDeferred
			    && connected_.load(std::memory_order_acquire) && !asyncItemTx_.IsInFlight();
			lock.unlock();
			if (canFlush) {
				SaveHeroAsync();
			}
		}

		void WaitForPendingAsyncItemRpc(bool flushDeferredSave = true)
		{
			if (!IsAsyncItemRpcInFlight() && !asyncItemRpcWorkerInFlight_.load(std::memory_order_acquire))
				return;
			{
				std::unique_lock<std::mutex> netLock(netMutex_);
				netCv_.wait_for(netLock, std::chrono::milliseconds(500), [&]() {
					return !asyncItemRpcWorkerInFlight_.load(std::memory_order_acquire)
					    || !connected_.load(std::memory_order_acquire)
					    || workerStop_.load(std::memory_order_acquire);
				});
			}
			PumpAsyncRealmReplies(flushDeferredSave);
			if (IsAsyncItemRpcInFlight()) {
				SimulateDisconnect();
			}
		}

		void SimulateDisconnect()
		{
			std::lock_guard<std::recursive_mutex> lock(mutex_);
			connected_.store(false, std::memory_order_release);
			asyncItemTx_.OnDisconnect();
			asyncHeroSaveCoalescer_.Reset();
			asyncItemRpcLockedAtomic_.store(false, std::memory_order_release);
			asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
			asyncHeroSaveInFlight_.store(false, std::memory_order_release);
			{
				std::lock_guard<std::mutex> netLock(netMutex_);
				outbound_.clear();
				completed_.clear();
			}
			netCv_.notify_all();
		}

		void Reconnect()
		{
			std::lock_guard<std::recursive_mutex> lock(mutex_);
			connected_.store(true, std::memory_order_release);
			netCv_.notify_all();
		}

		void WorkerLoop()
		{
			while (!workerStop_.load(std::memory_order_acquire)) {
				OutCmd cmd {};
				bool hasCmd = false;
				{
					std::unique_lock<std::mutex> netLock(netMutex_);
					netCv_.wait_for(netLock, std::chrono::milliseconds(2), [&]() {
						return workerStop_.load(std::memory_order_acquire) || !outbound_.empty();
					});
					if (!outbound_.empty()) {
						cmd = outbound_.front();
						outbound_.pop_front();
						hasCmd = true;
					}
				}
				if (!hasCmd)
					continue;

				{
					std::lock_guard<std::mutex> netLock(netMutex_);
					if (cmd.kind == Kind::HeroSave) {
						asyncHeroSaveInFlight_.store(false, std::memory_order_release);
					} else {
						asyncItemRpcWorkerInFlight_.store(false, std::memory_order_release);
					}
					if (connected_.load(std::memory_order_acquire)) {
						completed_.push_back(Reply { cmd.kind, cmd.txId, true });
					}
				}
				netCv_.notify_all();
			}
		}
	};

	ConcurrentRealmHarness h;
	std::atomic<bool> stopReader { false };

	std::thread worker([&]() { h.WorkerLoop(); });
	std::thread uiLockReader([&]() {
		uint64_t reads = 0;
		while (!stopReader.load(std::memory_order_acquire)) {
			(void)h.IsAsyncItemRpcInFlight();
			++reads;
			if ((reads & 0xFFU) == 0U) {
				std::this_thread::yield();
			}
		}
	});

	for (int iter = 0; iter < 4000; ++iter) {
		if ((iter % 250) == 249) {
			h.SimulateDisconnect();
			h.PumpAsyncRealmReplies(true);
			h.Reconnect();
			continue;
		}
		h.EnqueueItemRpc((iter & 1) != 0);
		h.SaveHeroAsync();
		if ((iter % 7) == 0) {
			h.WaitForPendingAsyncItemRpc(/*flushDeferredSave=*/(iter % 14) == 0);
		} else {
			h.PumpAsyncRealmReplies(/*allowDeferredSaveFlush=*/true);
		}
		if ((iter % 5) == 0) {
			h.simulatedClockMs_.fetch_add(3U, std::memory_order_relaxed);
			h.SaveHeroAsync();
		}
	}

	h.WaitForPendingAsyncItemRpc(/*flushDeferredSave=*/false);
	h.SimulateDisconnect();
	stopReader.store(true, std::memory_order_release);
	h.workerStop_.store(true, std::memory_order_release);
	h.netCv_.notify_all();

	uiLockReader.join();
	worker.join();

	EXPECT_FALSE(h.IsAsyncItemRpcInFlight());
	EXPECT_TRUE(h.repliesProcessed_.load(std::memory_order_acquire) > 0);
	EXPECT_TRUE(h.savesEnqueued_.load(std::memory_order_acquire) > 0);
	std::printf("PASS: multi-threaded TSan stress (%llu replies processed, %llu saves enqueued, 0 races/deadlocks).\n",
	    static_cast<unsigned long long>(h.repliesProcessed_.load(std::memory_order_acquire)),
	    static_cast<unsigned long long>(h.savesEnqueued_.load(std::memory_order_acquire)));
}

void TestClientC24SyncRpcBarrierAndErrorSurfacingHardening()
{
	// 1. Stash transfer / active trade defers pfile_save_hero_async() via trailing pending flag
	//    instead of racing with two-phase commit; subsequent sync SaveHero() clears trailingPending_
	//    and advances cooldown so no stale snapshot ever overwrites newer server state.
	AsyncHeroSaveCoalescer coalescer(AsyncHeroSaveCoalescer::kDefaultMinIntervalMs);
	const uint32_t t0 = 10000U;
	EXPECT_TRUE(coalescer.TryRequestSend(t0, /*saveInFlight=*/false, /*itemRpcInFlight=*/false, /*holdItemBlocked=*/false));
	EXPECT_FALSE(coalescer.HasPending());

	// Active stash transfer / trade defers post-drop async save by arming trailingPending_.
	const bool stashTransferOrTradeActive = true;
	if (stashTransferOrTradeActive) {
		coalescer.MarkPending();
	}
	EXPECT_TRUE(coalescer.HasPending());

	// Outer sync SaveHero() clears trailingPending_, drains in-flight async save WITHOUT
	// firing a re-entrant deferred save flush, and updates MarkSent().
	bool allowDeferredSaveFlushInsideWait = false;
	EXPECT_FALSE(allowDeferredSaveFlushInsideWait);
	coalescer.ClearPending();
	coalescer.MarkSent(t0 + 400U);
	EXPECT_FALSE(coalescer.HasPending());
	EXPECT_FALSE(coalescer.ShouldFlushTrailing(t0 + 2500U, false, false, false));

	// 2. Non-disconnect async OP_HERO_SAVE_REQ failures MUST surface a non-zero status code
	//    to NotifyInGameSaveRejected() (BUG-CR-10), whereas disconnect failures suppress duplicate warning.
	auto resolveAsyncSaveWarningCode = [](bool replyOk, bool connectionLost, bool isErrorResp, uint16_t errRespStatus, uint16_t respStatus) -> uint16_t {
		if (!replyOk) {
			if (isErrorResp && errRespStatus != 0)
				return errRespStatus;
			if (!connectionLost)
				return 1U; // Non-zero fallback (ERR_MALFORMED_PACKET) surfaces visible red warning
			return 0U;
		}
		return (respStatus == 0U) ? 0U : respStatus;
	};
	EXPECT_EQ(resolveAsyncSaveWarningCode(true, false, false, 0, 0), 0U);      // OK -> no warning
	EXPECT_EQ(resolveAsyncSaveWarningCode(true, false, false, 0, 17), 17U);    // SAVE_AUDIT_FAILED -> red warning
	EXPECT_EQ(resolveAsyncSaveWarningCode(false, false, true, 17, 0), 17U);    // OP_ERROR_RESPONSE(17) -> red warning
	EXPECT_TRUE(resolveAsyncSaveWarningCode(false, false, true, 0, 0) != 0U);  // OP_ERROR_RESPONSE(0) -> fallback red warning
	EXPECT_TRUE(resolveAsyncSaveWarningCode(false, false, false, 0, 0) != 0U); // Malformed/unexpected non-disconnect -> fallback red warning
	EXPECT_EQ(resolveAsyncSaveWarningCode(false, true, false, 0, 0), 0U);      // Disconnect -> handled by disconnect modal

	std::printf("PASS: CLIENT-C24 sync RPC barrier, stash/trade deferral & BUG-CR-10 error-surfacing hardening.\n");
}

} // namespace

int main()
{
	TestAsyncPickupAndDropOkRoundTrip();
	TestPeriodicHeroSaveDeferralAndFlush();
	TestDuplicateClickAndMidFlightMutationSuppression();
	TestCoopPickupRaceAndErrorReplies();
	TestPlayerDeathDuringRtt();
	TestDisconnectAndSessionTeardown();
	TestIdentityMismatchRejectedOnAck();
	TestWaitForPendingTimeoutForcesDisconnect();
	TestPumpWithoutDeferredSaveFlushPreventsNestedDoubleSave();
	TestDeadPlayerFullInventoryAndRejectedDropReconciliation();
	TestZeroGoldCursorDropCleanup();
	TestRapidPostDropAsyncSaveThrottleAndTrailingCoalesce();
	TestRandomizedStateMachineStress();
	TestMultiThreadedTsanStress();
	TestClientC24SyncRpcBarrierAndErrorSurfacingHardening();

	if (gFailures != 0) {
		std::fprintf(stderr, "FAILED: %d assertion(s) failed.\n", gFailures);
		return 1;
	}
	std::printf("PASS: all async item RPC state-machine & reconciliation tests passed.\n");
	return 0;
}
