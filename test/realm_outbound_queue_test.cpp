#include <cstdint>
#include <cstdio>
#include <deque>
#include <vector>

#include "net/realm_outbound_queue.hpp"

namespace {

using namespace devilution;
using realm::RealmOpcode;

int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
	if (!cond) {
		std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
		++gFailures;
	}
}

#define EXPECT_TRUE(cond) Check((cond), #cond, __LINE__)
#define EXPECT_EQ(a, b) Check(((a) == (b)), #a " == " #b, __LINE__)

struct TestCmd {
	RealmOpcode opcode = RealmOpcode::OP_PING;
	uint32_t seq = 0;
};

void TestOpcodeClassification()
{
	EXPECT_TRUE(IsHighPriorityOutboundOpcode(RealmOpcode::OP_GAME_RELAY_SEND_REQ));
	EXPECT_TRUE(!IsHighPriorityOutboundOpcode(RealmOpcode::OP_HERO_SAVE_REQ));
	EXPECT_TRUE(!IsHighPriorityOutboundOpcode(RealmOpcode::OP_CHAT_POLL_REQ));
	EXPECT_TRUE(!IsHighPriorityOutboundOpcode(RealmOpcode::OP_PING));
}

void TestRelayPrioritizedAheadOfHeroSaveAndChatPollInStrictFifo()
{
	TwoTierOutboundQueue<TestCmd> q;

	// Enqueue bulk normal-tier frames first.
	q.PushNormal(TestCmd { RealmOpcode::OP_HERO_SAVE_REQ, 100 });
	q.PushNormal(TestCmd { RealmOpcode::OP_CHAT_POLL_REQ, 101 });
	q.PushNormal(TestCmd { RealmOpcode::OP_HERO_SAVE_REQ, 102 });

	// Enqueue multiple relay frames afterwards; they must flush ahead of the
	// bulk frames while strictly preserving 1 -> 2 -> 3 -> 4 -> 5 FIFO order.
	for (uint32_t i = 1; i <= 5; ++i) {
		const RealmOpcode op = RealmOpcode::OP_GAME_RELAY_SEND_REQ;
		q.Push(IsHighPriorityOutboundOpcode(op), TestCmd { op, i });
	}

	EXPECT_EQ(q.HighSize(), 5U);
	EXPECT_EQ(q.NormalSize(), 3U);
	EXPECT_EQ(q.Size(), 8U);

	std::deque<TestCmd> drained;
	q.DrainInto(drained);

	EXPECT_TRUE(q.Empty());
	EXPECT_EQ(drained.size(), 8U);

	// First 5 items must be the relay packets in exact FIFO order 1..5.
	for (uint32_t i = 0; i < 5; ++i) {
		EXPECT_EQ(drained[i].opcode, RealmOpcode::OP_GAME_RELAY_SEND_REQ);
		EXPECT_EQ(drained[i].seq, i + 1);
	}
	// Remaining 3 items must be the normal-tier packets in exact FIFO order 100..102.
	EXPECT_EQ(drained[5].opcode, RealmOpcode::OP_HERO_SAVE_REQ);
	EXPECT_EQ(drained[5].seq, 100U);
	EXPECT_EQ(drained[6].opcode, RealmOpcode::OP_CHAT_POLL_REQ);
	EXPECT_EQ(drained[6].seq, 101U);
	EXPECT_EQ(drained[7].opcode, RealmOpcode::OP_HERO_SAVE_REQ);
	EXPECT_EQ(drained[7].seq, 102U);
}

void TestNoNormalTierStarvationUnderHeavyRelayTraffic()
{
	constexpr std::size_t kBurstLimit = 4U;
	TwoTierOutboundQueue<TestCmd> q(kBurstLimit);

	// Seed normal-tier requests.
	q.PushNormal(TestCmd { RealmOpcode::OP_HERO_SAVE_REQ, 1000 });
	q.PushNormal(TestCmd { RealmOpcode::OP_CHAT_POLL_REQ, 1001 });
	q.PushNormal(TestCmd { RealmOpcode::OP_HERO_SAVE_REQ, 1002 });

	// Continuously feed heavy co-op relay traffic while popping one frame at a time.
	uint32_t nextRelaySeq = 1;
	for (int i = 0; i < 6; ++i) {
		q.PushHigh(TestCmd { RealmOpcode::OP_GAME_RELAY_SEND_REQ, nextRelaySeq++ });
	}

	std::vector<uint32_t> relayOrder;
	std::vector<uint32_t> normalOrder;
	std::size_t consecutiveHighSeen = 0;
	std::size_t maxConsecutiveHighWhileNormalWaiting = 0;

	for (int step = 0; step < 30; ++step) {
		// Keep relay queue saturated to simulate sustained heavy co-op traffic.
		if (q.HighSize() < 4U) {
			q.PushHigh(TestCmd { RealmOpcode::OP_GAME_RELAY_SEND_REQ, nextRelaySeq++ });
		}
		const bool normalWasWaiting = (q.NormalSize() > 0U);
		TestCmd popped {};
		EXPECT_TRUE(q.PopNext(popped));

		if (popped.opcode == RealmOpcode::OP_GAME_RELAY_SEND_REQ) {
			relayOrder.push_back(popped.seq);
			if (normalWasWaiting) {
				++consecutiveHighSeen;
				if (consecutiveHighSeen > maxConsecutiveHighWhileNormalWaiting) {
					maxConsecutiveHighWhileNormalWaiting = consecutiveHighSeen;
				}
			}
		} else {
			normalOrder.push_back(popped.seq);
			consecutiveHighSeen = 0;
		}
	}

	// All 3 normal-tier frames MUST have been served (zero starvation).
	EXPECT_EQ(normalOrder.size(), 3U);
	if (normalOrder.size() == 3U) {
		EXPECT_EQ(normalOrder[0], 1000U);
		EXPECT_EQ(normalOrder[1], 1001U);
		EXPECT_EQ(normalOrder[2], 1002U);
	}

	// While normal frames were waiting, no more than kBurstLimit high frames
	// may ever be emitted consecutively.
	EXPECT_TRUE(maxConsecutiveHighWhileNormalWaiting <= kBurstLimit);
	EXPECT_EQ(maxConsecutiveHighWhileNormalWaiting, kBurstLimit);

	// Relay packets must remain strictly monotonically ordered (strict FIFO).
	EXPECT_TRUE(!relayOrder.empty());
	for (std::size_t i = 0; i < relayOrder.size(); ++i) {
		EXPECT_EQ(relayOrder[i], static_cast<uint32_t>(i + 1));
	}
}

void TestFilterAndRetainAndRequeueFront()
{
	TwoTierOutboundQueue<TestCmd> q;
	q.PushHigh(TestCmd { RealmOpcode::OP_GAME_RELAY_SEND_REQ, 2 });
	q.PushHigh(TestCmd { RealmOpcode::OP_GAME_RELAY_SEND_REQ, 3 });
	q.PushNormal(TestCmd { RealmOpcode::OP_HERO_SAVE_REQ, 20 });
	q.PushNormal(TestCmd { RealmOpcode::OP_PING, 21 });

	// Simulate mid-batch failure requeue preserving front order of each tier.
	q.RequeueFront(true, TestCmd { RealmOpcode::OP_GAME_RELAY_SEND_REQ, 1 });
	q.RequeueFront(false, TestCmd { RealmOpcode::OP_CHAT_POLL_REQ, 19 });

	// Retain only OP_PING (analogous to preserving control commands on disconnect).
	q.FilterAndRetain([](const TestCmd &cmd) {
		return cmd.opcode == RealmOpcode::OP_PING;
	});

	EXPECT_EQ(q.HighSize(), 0U);
	EXPECT_EQ(q.NormalSize(), 1U);
	TestCmd remaining {};
	EXPECT_TRUE(q.PopNext(remaining));
	EXPECT_EQ(remaining.opcode, RealmOpcode::OP_PING);
	EXPECT_EQ(remaining.seq, 21U);
	EXPECT_TRUE(q.Empty());
}

} // namespace

int main()
{
	TestOpcodeClassification();
	TestRelayPrioritizedAheadOfHeroSaveAndChatPollInStrictFifo();
	TestNoNormalTierStarvationUnderHeavyRelayTraffic();
	TestFilterAndRetainAndRequeueFront();

	if (gFailures == 0) {
		std::printf("ALL REALM OUTBOUND QUEUE TESTS PASSED\n");
		return 0;
	}
	std::fprintf(stderr, "REALM OUTBOUND QUEUE TESTS FAILED (%d failures)\n", gFailures);
	return 1;
}
