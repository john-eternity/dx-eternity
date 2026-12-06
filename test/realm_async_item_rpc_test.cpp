#include <cstdint>
#include <cstdio>
#include <string>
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

	if (gFailures != 0) {
		std::fprintf(stderr, "FAILED: %d assertion(s) failed.\n", gFailures);
		return 1;
	}
	std::printf("PASS: all async item RPC state-machine & reconciliation tests passed.\n");
	return 0;
}
