#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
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

void TestAllGameplayEconomyAndTransitionRpcsStayInNormalTier()
{
	// ONLY real-time co-op relay packets use the High tier.
	EXPECT_TRUE(IsHighPriorityOutboundOpcode(RealmOpcode::OP_GAME_RELAY_SEND_REQ));

	// ALL gameplay, economy, floor-transition, trade, shop, and save RPCs MUST share Normal FIFO tier.
	const RealmOpcode normalTierOpcodes[] = {
		RealmOpcode::OP_FLOOR_TRANSITION_REQ,
		RealmOpcode::OP_MONSTER_DROP_REQ,
		RealmOpcode::OP_CHEST_DROP_REQ,
		RealmOpcode::OP_ITEM_PICKUP_REQ,
		RealmOpcode::OP_ITEM_DROP_REQ,
		RealmOpcode::OP_SHOP_BUY_REQ,
		RealmOpcode::OP_SHOP_SELL_REQ,
		RealmOpcode::OP_TRADE_REQUEST_REQ,
		RealmOpcode::OP_TRADE_SET_OFFER_REQ,
		RealmOpcode::OP_TRADE_CONFIRM_REQ,
		RealmOpcode::OP_TRADE_CANCEL_REQ,
		RealmOpcode::OP_HERO_SAVE_REQ,
		RealmOpcode::OP_STASH_SAVE_REQ,
		RealmOpcode::OP_GAME_CREATE_REQ,
		RealmOpcode::OP_GAME_JOIN_REQ,
		RealmOpcode::OP_CHAT_POLL_REQ,
		RealmOpcode::OP_PING,
	};
	for (RealmOpcode op : normalTierOpcodes) {
		EXPECT_TRUE(!IsHighPriorityOutboundOpcode(op));
	}
}

void TestAntiStarvationAndStrictFifoUnder12kRelayFlood()
{
	TwoTierOutboundQueue<TestCmd> q; // DefaultMaxConsecutiveHigh = 8
	EXPECT_EQ(q.MaxConsecutiveHigh(), TwoTierOutboundQueue<TestCmd>::DefaultMaxConsecutiveHigh);
	EXPECT_EQ(q.MaxConsecutiveHigh(), 8U);

	constexpr uint32_t kTotalHigh = 12000U;
	constexpr uint32_t kTotalNormal = 1500U;
	const RealmOpcode normalPool[] = {
		RealmOpcode::OP_FLOOR_TRANSITION_REQ,
		RealmOpcode::OP_MONSTER_DROP_REQ,
		RealmOpcode::OP_CHEST_DROP_REQ,
		RealmOpcode::OP_ITEM_PICKUP_REQ,
		RealmOpcode::OP_ITEM_DROP_REQ,
		RealmOpcode::OP_SHOP_BUY_REQ,
		RealmOpcode::OP_TRADE_CONFIRM_REQ,
		RealmOpcode::OP_HERO_SAVE_REQ,
		RealmOpcode::OP_STASH_SAVE_REQ,
	};
	constexpr std::size_t kNormalPoolCount = sizeof(normalPool) / sizeof(normalPool[0]);

	uint32_t nextHighPush = 1U;
	uint32_t nextNormalPush = 1U;
	uint32_t expectedHighPop = 1U;
	uint32_t expectedNormalPop = 1U;
	std::size_t consecutiveHighWhileNormalWaiting = 0U;
	std::size_t maxConsecutiveHighWhileNormalWaiting = 0U;

	// Seed an initial backlog of both tiers, then interleave sustained high flood + normal arrivals with pops.
	for (uint32_t i = 0; i < 64U; ++i) {
		q.PushHigh(TestCmd { RealmOpcode::OP_GAME_RELAY_SEND_REQ, nextHighPush++ });
	}
	for (uint32_t i = 0; i < 32U; ++i) {
		q.PushNormal(TestCmd { normalPool[i % kNormalPoolCount], nextNormalPush++ });
	}

	while (nextHighPush <= kTotalHigh || nextNormalPush <= kTotalNormal || !q.Empty()) {
		// Sustain heavy relay flood whenever high tier has remaining work.
		for (int burst = 0; burst < 3 && nextHighPush <= kTotalHigh; ++burst) {
			q.PushHigh(TestCmd { RealmOpcode::OP_GAME_RELAY_SEND_REQ, nextHighPush++ });
		}
		if (nextNormalPush <= kTotalNormal && (nextHighPush % 7U == 0U || nextHighPush > kTotalHigh)) {
			q.PushNormal(TestCmd { normalPool[nextNormalPush % kNormalPoolCount], nextNormalPush++ });
		}

		// Drain 2 items per step while checking anti-starvation and strict intra-tier FIFO.
		for (int popStep = 0; popStep < 2 && !q.Empty(); ++popStep) {
			const bool normalWasWaiting = (q.NormalSize() > 0U);
			TestCmd popped {};
			EXPECT_TRUE(q.PopNext(popped));
			if (IsHighPriorityOutboundOpcode(popped.opcode)) {
				EXPECT_EQ(popped.seq, expectedHighPop++);
				if (normalWasWaiting) {
					++consecutiveHighWhileNormalWaiting;
					if (consecutiveHighWhileNormalWaiting > maxConsecutiveHighWhileNormalWaiting) {
						maxConsecutiveHighWhileNormalWaiting = consecutiveHighWhileNormalWaiting;
					}
				}
			} else {
				EXPECT_EQ(popped.seq, expectedNormalPop++);
				consecutiveHighWhileNormalWaiting = 0U;
			}
		}
	}

	EXPECT_EQ(expectedHighPop, kTotalHigh + 1U);
	EXPECT_EQ(expectedNormalPop, kTotalNormal + 1U);
	EXPECT_TRUE(maxConsecutiveHighWhileNormalWaiting <= TwoTierOutboundQueue<TestCmd>::DefaultMaxConsecutiveHigh);
	EXPECT_EQ(maxConsecutiveHighWhileNormalWaiting, TwoTierOutboundQueue<TestCmd>::DefaultMaxConsecutiveHigh);
	EXPECT_TRUE(q.Empty());
}

void TestMultiThreadedMutexContentionStress()
{
	struct ConcurrentCmd {
		uint32_t producerId = 0;
		uint32_t seq = 0;
		bool isHigh = false;
		bool retainOnFilter = true;
	};

	std::mutex mtx;
	TwoTierOutboundQueue<ConcurrentCmd> q;
	std::atomic<bool> startFlag { false };
	std::atomic<int> producersDone { 0 };

	constexpr int kHighProducers = 2;
	constexpr int kNormalProducers = 2;
	constexpr int kTotalProducers = kHighProducers + kNormalProducers;
	constexpr uint32_t kItemsPerProducer = 3000U;

	std::vector<std::thread> threads;
	threads.reserve(static_cast<std::size_t>(kTotalProducers + 2));

	for (int p = 0; p < kTotalProducers; ++p) {
		const bool isHigh = (p < kHighProducers);
		threads.emplace_back([&, p, isHigh]() {
			while (!startFlag.load(std::memory_order_acquire)) {
				std::this_thread::yield();
			}
			for (uint32_t seq = 1U; seq <= kItemsPerProducer; ++seq) {
				ConcurrentCmd cmd { static_cast<uint32_t>(p), seq, isHigh, (seq % 17U != 0U) };
				{
					std::lock_guard<std::mutex> lock(mtx);
					if (isHigh) {
						q.PushHigh(cmd);
					} else {
						q.PushNormal(cmd);
					}
				}
				if ((seq & 63U) == 0U) {
					std::this_thread::yield();
				}
			}
			producersDone.fetch_add(1, std::memory_order_release);
		});
	}

	// Maintenance thread interleaving FilterAndRetain and periodic Clear checks under the same mutex.
	std::atomic<uint64_t> filterCalls { 0 };
	std::atomic<uint64_t> clearCalls { 0 };
	threads.emplace_back([&]() {
		while (!startFlag.load(std::memory_order_acquire)) {
			std::this_thread::yield();
		}
		int iter = 0;
		while (producersDone.load(std::memory_order_acquire) < kTotalProducers) {
			{
				std::lock_guard<std::mutex> lock(mtx);
				if ((iter % 5) == 0) {
					q.FilterAndRetain([](const ConcurrentCmd &c) { return c.retainOnFilter; });
					filterCalls.fetch_add(1, std::memory_order_relaxed);
				} else if ((iter % 29) == 0) {
					// Simulate occasional disconnect Clear() under contention.
					q.Clear();
					clearCalls.fetch_add(1, std::memory_order_relaxed);
				}
			}
			++iter;
			std::this_thread::yield();
		}
	});

	// Consumer thread concurrently draining batches and checking strict per-producer monotonic sequence order.
	std::atomic<uint64_t> totalConsumed { 0 };
	std::atomic<bool> orderingViolation { false };
	threads.emplace_back([&]() {
		uint32_t lastSeqByProducer[kTotalProducers] = { 0, 0, 0, 0 };
		while (!startFlag.load(std::memory_order_acquire)) {
			std::this_thread::yield();
		}
		for (;;) {
			std::deque<ConcurrentCmd> batch;
			const bool done = (producersDone.load(std::memory_order_acquire) >= kTotalProducers);
			{
				std::lock_guard<std::mutex> lock(mtx);
				q.DrainInto(batch);
			}
			for (const ConcurrentCmd &cmd : batch) {
				if (cmd.producerId >= static_cast<uint32_t>(kTotalProducers)
				    || cmd.seq <= lastSeqByProducer[cmd.producerId]) {
					orderingViolation.store(true, std::memory_order_release);
				} else {
					lastSeqByProducer[cmd.producerId] = cmd.seq;
				}
				totalConsumed.fetch_add(1, std::memory_order_relaxed);
			}
			if (done && batch.empty()) {
				std::lock_guard<std::mutex> lock(mtx);
				if (q.Empty()) {
					break;
				}
			}
			std::this_thread::yield();
		}
	});

	startFlag.store(true, std::memory_order_release);
	for (auto &t : threads) {
		t.join();
	}

	EXPECT_TRUE(!orderingViolation.load(std::memory_order_acquire));
	EXPECT_TRUE(totalConsumed.load(std::memory_order_relaxed) > 0U);
	EXPECT_TRUE(filterCalls.load(std::memory_order_relaxed) > 0U);
	EXPECT_TRUE(q.Empty());
}

void TestPartialWriteEagainFramingAndDisconnectReset()
{
	struct FramedCmd {
		enum class Kind : uint8_t { ControlReconnect, SendRpc, SendRelay };
		Kind kind = Kind::SendRpc;
		RealmOpcode opcode = RealmOpcode::OP_PING;
		uint32_t tag = 0;
		std::vector<uint8_t> payload;
	};

	struct WireHeader {
		uint32_t magic;
		uint32_t seq;
		uint16_t opcode;
		uint16_t len;
		uint32_t checksum;
	};
	constexpr uint32_t kFrameMagic = 0x45544552U;

	auto computeChecksum = [](uint32_t seq, uint16_t op, const std::vector<uint8_t> &body) -> uint32_t {
		uint32_t acc = seq * 2654435761U ^ static_cast<uint32_t>(op) * 40503U;
		for (uint8_t b : body) {
			acc = (acc * 16777619U) ^ b;
		}
		return acc;
	};

	TwoTierOutboundQueue<FramedCmd> q;
	std::vector<uint8_t> workerTxBuf;
	std::size_t workerTxOffset = 0U;
	std::vector<uint8_t> wireReceived;
	uint32_t clientSeq = 0U;

	auto encodeNextBatchIntoTxBuf = [&]() {
		std::deque<FramedCmd> batch;
		q.DrainInto(batch);
		while (!batch.empty()) {
			FramedCmd cmd = std::move(batch.front());
			batch.pop_front();
			if (cmd.kind == FramedCmd::Kind::ControlReconnect) {
				continue;
			}
			const uint32_t seq = ++clientSeq;
			WireHeader hdr {
				kFrameMagic,
				seq,
				static_cast<uint16_t>(cmd.opcode),
				static_cast<uint16_t>(cmd.payload.size()),
				computeChecksum(seq, static_cast<uint16_t>(cmd.opcode), cmd.payload),
			};
			const std::size_t oldSz = workerTxBuf.size();
			workerTxBuf.resize(oldSz + sizeof(hdr) + cmd.payload.size());
			std::memcpy(workerTxBuf.data() + oldSz, &hdr, sizeof(hdr));
			if (!cmd.payload.empty()) {
				std::memcpy(workerTxBuf.data() + oldSz + sizeof(hdr), cmd.payload.data(), cmd.payload.size());
			}
		}
	};

	auto flushPartialChunk = [&](std::size_t maxBytesThisCall) {
		if (workerTxOffset >= workerTxBuf.size() || maxBytesThisCall == 0U)
			return; // Simulates EAGAIN / WSAEWOULDBLOCK with 0 bytes written
		const std::size_t n = std::min(maxBytesThisCall, workerTxBuf.size() - workerTxOffset);
		wireReceived.insert(wireReceived.end(),
		    workerTxBuf.begin() + static_cast<std::ptrdiff_t>(workerTxOffset),
		    workerTxBuf.begin() + static_cast<std::ptrdiff_t>(workerTxOffset + n));
		workerTxOffset += n;
		if (workerTxOffset == workerTxBuf.size()) {
			workerTxBuf.clear();
			workerTxOffset = 0U;
		} else if (workerTxOffset >= 128U) {
			workerTxBuf.erase(workerTxBuf.begin(), workerTxBuf.begin() + static_cast<std::ptrdiff_t>(workerTxOffset));
			workerTxOffset = 0U;
		}
	};

	// Phase 1: Interleave byte-by-byte and pseudo-random partial writes with concurrent high+normal arrivals.
	uint32_t lcg = 0xC0FFEE11U;
	auto nextPrng = [&]() -> uint32_t {
		lcg = lcg * 1664525U + 1013904223U;
		return lcg;
	};

	constexpr uint32_t kTotalWaves = 40U;
	uint32_t expectedFrames = 0U;
	for (uint32_t wave = 0; wave < kTotalWaves; ++wave) {
		// Enqueue normal RPC + high relay burst while previous frames are mid-partial-write in workerTxBuf.
		std::vector<uint8_t> normalBody(13U + (wave % 29U), static_cast<uint8_t>(wave & 0xFFU));
		q.PushNormal(FramedCmd { FramedCmd::Kind::SendRpc, RealmOpcode::OP_FLOOR_TRANSITION_REQ, wave, std::move(normalBody) });
		++expectedFrames;

		for (uint32_t r = 0; r < 3U; ++r) {
			std::vector<uint8_t> relayBody(5U + ((wave + r) % 19U), static_cast<uint8_t>((wave * 7U + r) & 0xFFU));
			q.PushHigh(FramedCmd { FramedCmd::Kind::SendRelay, RealmOpcode::OP_GAME_RELAY_SEND_REQ, wave * 10U + r, std::move(relayBody) });
			++expectedFrames;
		}

		encodeNextBatchIntoTxBuf();

		// Alternate 1-byte trickle, EAGAIN (0 bytes), and random chunk sizes (1..17 bytes).
		flushPartialChunk(1U);
		flushPartialChunk(0U); // EAGAIN
		flushPartialChunk(static_cast<std::size_t>((nextPrng() % 17U) + 1U));
	}

	// Finish draining remaining TX bytes via byte-by-byte writes.
	while (workerTxOffset < workerTxBuf.size()) {
		flushPartialChunk(1U);
	}
	EXPECT_TRUE(workerTxBuf.empty());
	EXPECT_EQ(workerTxOffset, 0U);

	// Parse EVERY frame from wireReceived and prove ZERO mid-frame interleaving or corruption.
	std::size_t cursor = 0U;
	uint32_t parsedFrames = 0U;
	while (cursor < wireReceived.size()) {
		EXPECT_TRUE(cursor + sizeof(WireHeader) <= wireReceived.size());
		if (cursor + sizeof(WireHeader) > wireReceived.size())
			break;
		WireHeader hdr {};
		std::memcpy(&hdr, wireReceived.data() + cursor, sizeof(hdr));
		cursor += sizeof(hdr);
		EXPECT_EQ(hdr.magic, kFrameMagic);
		EXPECT_EQ(hdr.seq, parsedFrames + 1U);
		EXPECT_TRUE(cursor + hdr.len <= wireReceived.size());
		if (cursor + hdr.len > wireReceived.size())
			break;
		std::vector<uint8_t> body(
		    wireReceived.begin() + static_cast<std::ptrdiff_t>(cursor),
		    wireReceived.begin() + static_cast<std::ptrdiff_t>(cursor + hdr.len));
		cursor += hdr.len;
		EXPECT_EQ(hdr.checksum, computeChecksum(hdr.seq, hdr.opcode, body));
		++parsedFrames;
	}
	EXPECT_EQ(cursor, wireReceived.size());
	EXPECT_EQ(parsedFrames, expectedFrames);

	// Phase 2: Mid-stream partial write followed by disconnect/reconnect reset (mirrors WorkerCloseAndResetSocket).
	for (uint32_t i = 0; i < 6U; ++i) {
		q.PushHigh(FramedCmd { FramedCmd::Kind::SendRelay, RealmOpcode::OP_GAME_RELAY_SEND_REQ, i, { 0xAA, 0xBB } });
	}
	q.PushNormal(FramedCmd { FramedCmd::Kind::SendRpc, RealmOpcode::OP_HERO_SAVE_REQ, 99, { 0x11, 0x22, 0x33 } });
	encodeNextBatchIntoTxBuf();
	flushPartialChunk(3U); // Leave mid-frame bytes stranded in workerTxBuf
	EXPECT_TRUE(!workerTxBuf.empty());

	// Queue fresh items + a reconnect control command, then simulate WorkerCloseAndResetSocket.
	q.PushHigh(FramedCmd { FramedCmd::Kind::SendRelay, RealmOpcode::OP_GAME_RELAY_SEND_REQ, 100, { 0xCC } });
	q.PushNormal(FramedCmd { FramedCmd::Kind::SendRpc, RealmOpcode::OP_ITEM_PICKUP_REQ, 101, { 0xDD } });
	q.PushNormal(FramedCmd { FramedCmd::Kind::ControlReconnect, RealmOpcode::OP_PING, 102, {} });

	workerTxBuf.clear();
	workerTxOffset = 0U;
	clientSeq = 0U;
	q.FilterAndRetain([](const FramedCmd &cmd) {
		return cmd.kind == FramedCmd::Kind::ControlReconnect;
	});

	EXPECT_TRUE(workerTxBuf.empty());
	EXPECT_EQ(workerTxOffset, 0U);
	EXPECT_EQ(q.HighSize(), 0U);
	EXPECT_EQ(q.NormalSize(), 1U);

	// Verify consecutiveHigh_ was reset to 0 by FilterAndRetain and fresh session starts cleanly at seq=1.
	FramedCmd ctrl {};
	EXPECT_TRUE(q.PopNext(ctrl));
	EXPECT_EQ(ctrl.kind, FramedCmd::Kind::ControlReconnect);
	EXPECT_TRUE(q.Empty());

	for (uint32_t i = 1U; i <= TwoTierOutboundQueue<FramedCmd>::DefaultMaxConsecutiveHigh; ++i) {
		q.PushHigh(FramedCmd { FramedCmd::Kind::SendRelay, RealmOpcode::OP_GAME_RELAY_SEND_REQ, i, { 0x42 } });
	}
	q.PushNormal(FramedCmd { FramedCmd::Kind::SendRpc, RealmOpcode::OP_GAME_JOIN_REQ, 500, { 0x99 } });

	// Because consecutiveHigh_ was reset to 0, all DefaultMaxConsecutiveHigh (8) high frames pop first, then the normal frame.
	for (uint32_t i = 1U; i <= TwoTierOutboundQueue<FramedCmd>::DefaultMaxConsecutiveHigh; ++i) {
		FramedCmd out {};
		EXPECT_TRUE(q.PopNext(out));
		EXPECT_EQ(out.kind, FramedCmd::Kind::SendRelay);
		EXPECT_EQ(out.tag, i);
	}
	FramedCmd postReconnectNormal {};
	EXPECT_TRUE(q.PopNext(postReconnectNormal));
	EXPECT_EQ(postReconnectNormal.kind, FramedCmd::Kind::SendRpc);
	EXPECT_EQ(postReconnectNormal.tag, 500U);
	EXPECT_TRUE(q.Empty());
}

} // namespace

int main()
{
	TestOpcodeClassification();
	TestRelayPrioritizedAheadOfHeroSaveAndChatPollInStrictFifo();
	TestNoNormalTierStarvationUnderHeavyRelayTraffic();
	TestFilterAndRetainAndRequeueFront();
	TestAllGameplayEconomyAndTransitionRpcsStayInNormalTier();
	TestAntiStarvationAndStrictFifoUnder12kRelayFlood();
	TestMultiThreadedMutexContentionStress();
	TestPartialWriteEagainFramingAndDisconnectReset();

	if (gFailures == 0) {
		std::printf("ALL REALM OUTBOUND QUEUE TESTS PASSED\n");
		return 0;
	}
	std::fprintf(stderr, "REALM OUTBOUND QUEUE TESTS FAILED (%d failures)\n", gFailures);
	return 1;
}
