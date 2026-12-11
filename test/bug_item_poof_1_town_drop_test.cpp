/**
 * @file bug_item_poof_1_town_drop_test.cpp
 * @brief Regression test for BUG-ITEM-POOF-1: Closed Realm Town (currlevel == 0)
 *        drop of found white Long Staff vanishing ("poof") with zero server logs.
 *
 * Reproduces the exact failure mode:
 *   1. Player drops a found white Long Staff (idx=152) in Closed Realm Town (currlevel=0),
 *      enqueueing async OP_ITEM_DROP_REQ.
 *   2. During the RPC RTT (or immediately after TryDropItem() returns true asynchronously),
 *      a NewCursor() call (from NewCursor(CURSOR_IDENTIFY/REPAIR/...), BlurInventory(),
 *      PerformSpellAction(), PerformPrimaryAction(), or UI/menu cursor reset) clears
 *      MyPlayer->HoldItem while OP_ITEM_DROP_REQ is still in flight.
 *   3. Server HandleItemDrop() succeeds with RealmStatus::OK (zero server error logs),
 *      transitioning item_ledger -> OnGround and stripping the item from player_pack_blob.
 *   4. PumpAsyncRealmReplies() sees holdItemMatches == false.
 *      BEFORE FIX: EvaluateDropReplyOutcome(true, true, true, false) returned RejectNoOp,
 *      skipping CMD_SYNCPUTITEM -> item vanished completely (cursor empty, inventory empty,
 *      ground empty, server already un-owned it with zero error logs).
 *      AFTER FIX:
 *        (a) NewCursor() refuses to clear HoldItem while an async drop RPC for HoldItem is
 *            in flight; and
 *        (b) EvaluateDropReplyOutcome() ALWAYS returns ApplyDrop when statusIsOk &&
 *            sameGameAndLevel, spawning the authoritative ground item from the drop snapshot
 *            so a server-committed OK drop can NEVER vanish.
 */

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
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

constexpr uint16_t kIdxShortStaff = 151;
constexpr uint16_t kIdxLongStaff = 152;
constexpr uint16_t kCfUper1 = 1U << 8;
constexpr uint32_t kCfTorment = 1U << 1;

struct TownItem {
	uint32_t seed = 0;
	uint16_t idx = 0;
	uint16_t ci = 0;
	uint32_t dwBuff = 0;
	uint8_t dur = 0;
	uint8_t mdur = 0;
	bool present = false;

	bool Matches(const AsyncItemIdentity &id) const
	{
		return present && id.MatchesItem(seed, idx, ci);
	}
};

struct TownDropHarness {
	AsyncItemRpcStateMachine sm {};
	uint64_t activeGameId = 9001;
	uint8_t currLevel = 0; // Town (currlevel == 0)
	bool tcpConnected = true;

	TownItem holdItem {};
	TownItem dropSnapshot {};
	bool hasDropSnapshot = false;
	std::vector<TownItem> groundItems {};
	std::vector<TownItem> inventory {};
	int syncPutBroadcasts = 0;

	std::optional<uint32_t> BeginTownDrop(int16_t tileX, int16_t tileY)
	{
		if (!holdItem.present || sm.IsInFlight())
			return std::nullopt;
		AsyncItemIdentity id {};
		id.iSeed = holdItem.seed;
		id.wIndx = holdItem.idx;
		id.wCI = holdItem.ci;
		id.level = currLevel;
		id.slot = -1;
		id.tileX = tileX;
		id.tileY = tileY;
		auto txId = sm.BeginDrop(activeGameId, id, /*syncPutCmd=*/true);
		if (txId.has_value()) {
			dropSnapshot = holdItem;
			hasDropSnapshot = true;
		}
		return txId;
	}

	void PumpDropReply(uint32_t txId, bool transportOk, bool statusIsOk)
	{
		auto txOpt = sm.CompleteReply(txId);
		if (!txOpt.has_value())
			return;
		const PendingAsyncItemTx &tx = *txOpt;
		const bool sameGameAndLevel = tcpConnected
		    && activeGameId != 0
		    && activeGameId == tx.gameId
		    && currLevel == tx.identity.level;
		const bool holdItemEmpty = !holdItem.present;
		const bool holdMatches = holdItem.Matches(tx.identity);
		const AsyncItemReplyOutcome outcome = EvaluateDropReplyOutcome(
		    transportOk, statusIsOk, sameGameAndLevel, holdMatches, holdItemEmpty);

		switch (outcome) {
		case AsyncItemReplyOutcome::ApplyDrop:
		case AsyncItemReplyOutcome::ApplyDropFromSnapshot: {
			const bool fromSnapshot = (outcome == AsyncItemReplyOutcome::ApplyDropFromSnapshot);
			const TownItem &itemToSpawn = fromSnapshot ? dropSnapshot : holdItem;
			if (itemToSpawn.present) {
				groundItems.push_back(itemToSpawn);
				++syncPutBroadcasts;
			}
			if (!fromSnapshot) {
				holdItem = {};
			}
			break;
		}
		case AsyncItemReplyOutcome::RestoreRejectedDrop:
			if (holdMatches) {
				inventory.push_back(holdItem);
				holdItem = {};
			}
			break;
		default:
			break;
		}
		dropSnapshot = {};
		hasDropSnapshot = false;
	}
};

void TestWhiteLongStaffTownDropAfterNewCursorClearDoesNotPoof()
{
	TownDropHarness h {};
	// Found white Long Staff: idx=152, ilvl=4 | CF_UPER1, dur=35/35, dwBuff=0
	h.holdItem = TownItem { 0x4A1B2C3DU, kIdxLongStaff, static_cast<uint16_t>(4U | kCfUper1), 0U, 35, 35, true };

	const auto txId = h.BeginTownDrop(55, 68);
	EXPECT_TRUE(txId.has_value());
	EXPECT_TRUE(h.sm.IsInFlight());

	// Simulate an intervening NewCursor() / BlurInventory() / PerformPrimaryAction()
	// clearing HoldItem during the OP_ITEM_DROP_REQ RTT before OP_ITEM_DROP_RESP arrives.
	h.holdItem = {};

	// Server HandleItemDrop() returns RealmStatus::OK (zero server error logs;
	// server has already moved item_ledger -> OnGround and stripped player_pack_blob).
	h.PumpDropReply(*txId, /*transportOk=*/true, /*statusIsOk=*/true);

	// Hard invariant: item MUST land on the Town ground (never poof!).
	EXPECT_FALSE(h.sm.IsInFlight());
	EXPECT_EQ(h.syncPutBroadcasts, 1);
	EXPECT_EQ(h.groundItems.size(), static_cast<size_t>(1));
	if (!h.groundItems.empty()) {
		EXPECT_EQ(h.groundItems[0].idx, kIdxLongStaff);
		EXPECT_EQ(h.groundItems[0].seed, 0x4A1B2C3DU);
		EXPECT_EQ(h.groundItems[0].ci, static_cast<uint16_t>(4U | kCfUper1));
	}
}

void TestSuperiorWhiteLongStaffTownDropDoesNotPoof()
{
	TownDropHarness h {};
	// Found Superior white Long Staff: idx=152, ilvl=16 | CF_UPER1, dwBuff=CF_TORMENT
	h.holdItem = TownItem { 0x9F8E7D6CU, kIdxLongStaff, static_cast<uint16_t>(16U | kCfUper1), kCfTorment, 35, 35, true };

	const auto txId = h.BeginTownDrop(56, 68);
	EXPECT_TRUE(txId.has_value());

	// Even if HoldItem is cleared mid-RTT, server-committed OK drop must spawn on ground.
	h.holdItem = {};
	h.PumpDropReply(*txId, /*transportOk=*/true, /*statusIsOk=*/true);

	EXPECT_EQ(h.syncPutBroadcasts, 1);
	EXPECT_EQ(h.groundItems.size(), static_cast<size_t>(1));
	if (!h.groundItems.empty()) {
		EXPECT_EQ(h.groundItems[0].idx, kIdxLongStaff);
		EXPECT_EQ(h.groundItems[0].dwBuff, kCfTorment);
	}
}

void TestContrastWhiteShortStaffTownDropSucceedsNormally()
{
	TownDropHarness h {};
	// Found white Short Staff: idx=151, ilvl=1 | CF_UPER1, dur=25/25, dwBuff=0
	h.holdItem = TownItem { 0x11223344U, kIdxShortStaff, static_cast<uint16_t>(1U | kCfUper1), 0U, 25, 25, true };

	const auto txId = h.BeginTownDrop(57, 68);
	EXPECT_TRUE(txId.has_value());

	// Normal case: HoldItem untouched during RTT.
	h.PumpDropReply(*txId, /*transportOk=*/true, /*statusIsOk=*/true);

	EXPECT_FALSE(h.holdItem.present);
	EXPECT_EQ(h.syncPutBroadcasts, 1);
	EXPECT_EQ(h.groundItems.size(), static_cast<size_t>(1));
	if (!h.groundItems.empty()) {
		EXPECT_EQ(h.groundItems[0].idx, kIdxShortStaff);
	}
}

void TestRejectedTownDropRestoresAndNeverBroadcasts()
{
	TownDropHarness h {};
	h.holdItem = TownItem { 0x55667788U, kIdxLongStaff, static_cast<uint16_t>(4U | kCfUper1), 0U, 35, 35, true };

	const auto txId = h.BeginTownDrop(55, 68);
	EXPECT_TRUE(txId.has_value());

	h.PumpDropReply(*txId, /*transportOk=*/true, /*statusIsOk=*/false);

	EXPECT_FALSE(h.holdItem.present);
	EXPECT_EQ(h.syncPutBroadcasts, 0);
	EXPECT_EQ(h.groundItems.size(), static_cast<size_t>(0));
	EXPECT_EQ(h.inventory.size(), static_cast<size_t>(1));
	if (!h.inventory.empty()) {
		EXPECT_EQ(h.inventory[0].idx, kIdxLongStaff);
	}
}

void TestStaleLevelDropReplyIsIgnored()
{
	const AsyncItemReplyOutcome stale = EvaluateDropReplyOutcome(
	    /*transportOk=*/true,
	    /*statusIsOk=*/true,
	    /*sameGameAndLevel=*/false,
	    /*holdItemMatches=*/false);
	EXPECT_EQ(stale, AsyncItemReplyOutcome::IgnoreStale);
}

void TestConcurrentTownDropStressTsan()
{
	std::mutex mu;
	TownDropHarness h {};
	std::atomic<uint32_t> pendingTx { 0 };
	std::atomic<bool> done { false };

	// Worker thread simulating server OP_ITEM_DROP_RESP (always OK).
	std::thread worker([&]() {
		while (!done.load(std::memory_order_acquire)) {
			uint32_t tx = pendingTx.exchange(0, std::memory_order_acq_rel);
			if (tx != 0) {
				std::lock_guard<std::mutex> lock(mu);
				h.PumpDropReply(tx, /*transportOk=*/true, /*statusIsOk=*/true);
			}
		}
	});

	constexpr int kDrops = 200;
	for (int i = 0; i < kDrops; ++i) {
		uint32_t txId = 0;
		{
			std::lock_guard<std::mutex> lock(mu);
			h.holdItem = TownItem {
				static_cast<uint32_t>(0x10000U + i),
				(i % 2 == 0) ? kIdxLongStaff : kIdxShortStaff,
				static_cast<uint16_t>(4U | kCfUper1),
				(i % 4 == 0) ? kCfTorment : 0U,
				35, 35, true
			};
			auto opt = h.BeginTownDrop(55, 68);
			EXPECT_TRUE(opt.has_value());
			if (opt.has_value()) {
				txId = *opt;
				// Every other Long Staff simulates a mid-RTT HoldItem clear.
				if (i % 2 == 0) {
					h.holdItem = {};
				}
			}
		}
		if (txId != 0) {
			pendingTx.store(txId, std::memory_order_release);
			while (true) {
				std::lock_guard<std::mutex> lock(mu);
				if (!h.sm.IsInFlight())
					break;
			}
		}
	}

	done.store(true, std::memory_order_release);
	worker.join();

	EXPECT_EQ(h.syncPutBroadcasts, kDrops);
	EXPECT_EQ(h.groundItems.size(), static_cast<size_t>(kDrops));
}

} // namespace

int main()
{
	TestWhiteLongStaffTownDropAfterNewCursorClearDoesNotPoof();
	TestSuperiorWhiteLongStaffTownDropDoesNotPoof();
	TestContrastWhiteShortStaffTownDropSucceedsNormally();
	TestRejectedTownDropRestoresAndNeverBroadcasts();
	TestStaleLevelDropReplyIsIgnored();
	TestConcurrentTownDropStressTsan();

	if (gFailures != 0) {
		std::fprintf(stderr, "FAIL: BUG-ITEM-POOF-1 regression suite had %d failure(s).\n", gFailures);
		return 1;
	}
	std::printf("PASS: BUG-ITEM-POOF-1 Closed Realm Town Long Staff / Short Staff drop regression tests passed.\n");
	return 0;
}
