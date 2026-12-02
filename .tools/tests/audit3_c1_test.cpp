#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

#include "DiabloUI/lobby_text_utils.hpp"
#include "net/realm_session_inbox.hpp"

namespace devilution {
namespace {

realm::ChatMessageEntry MakeInboxEntry(uint64_t id, uint8_t flags, const char *sender, const char *text)
{
	realm::ChatMessageEntry e {};
	e.messageId = id;
	e.flags = flags;
	if (sender != nullptr)
		std::strncpy(e.senderName, sender, sizeof(e.senderName) - 1);
	if (text != nullptr)
		std::strncpy(e.text, text, sizeof(e.text) - 1);
	return e;
}

// ============================================================================
// 1. In-Game Whisper Session Buffer + Dedupe + Cap + Logout Clear
// ============================================================================

TEST(InGameSessionInboxTest, BuffersWhispersAndDrainsInOrder)
{
	InGameSessionInboxBuffer buf;
	EXPECT_TRUE(buf.Empty());

	EXPECT_TRUE(buf.Push(MakeInboxEntry(101, realm::CHAT_FLAG_WHISPER, "Alice", "From Alice: hi")));
	EXPECT_TRUE(buf.Push(MakeInboxEntry(102, realm::CHAT_FLAG_WHISPER, "Bob", "To Alice: hey")));
	EXPECT_TRUE(buf.Push(MakeInboxEntry(103, realm::CHAT_FLAG_ANNOUNCEMENT, "", "[System] Restart in 5m")));
	EXPECT_EQ(buf.Size(), 3U);

	// Duplicate non-zero messageId must be ignored
	EXPECT_FALSE(buf.Push(MakeInboxEntry(101, realm::CHAT_FLAG_WHISPER, "Alice", "From Alice: hi")));
	EXPECT_EQ(buf.Size(), 3U);

	// Empty text must be rejected
	EXPECT_FALSE(buf.Push(MakeInboxEntry(104, realm::CHAT_FLAG_WHISPER, "Alice", "")));
	EXPECT_EQ(buf.Size(), 3U);

	const auto drained = buf.Drain();
	ASSERT_EQ(drained.size(), 3U);
	EXPECT_EQ(drained[0].messageId, 101U);
	EXPECT_EQ(drained[1].messageId, 102U);
	EXPECT_EQ(drained[2].messageId, 103U);
	EXPECT_TRUE(buf.Empty());
}

TEST(InGameSessionInboxTest, EnforcesCapOf64EvictingOldest)
{
	InGameSessionInboxBuffer buf;
	for (uint64_t id = 1; id <= 80; ++id) {
		const std::string msg = "From Hero: msg " + std::to_string(id);
		EXPECT_TRUE(buf.Push(MakeInboxEntry(id, realm::CHAT_FLAG_WHISPER, "Hero", msg.c_str())));
	}
	EXPECT_EQ(buf.Size(), InGameSessionInboxBuffer::kMaxEntries);

	const auto drained = buf.Drain();
	ASSERT_EQ(drained.size(), 64U);
	EXPECT_EQ(drained.front().messageId, 17U);
	EXPECT_EQ(drained.back().messageId, 80U);
}

TEST(InGameSessionInboxTest, ClearWipesAllEntriesForFreshSession)
{
	InGameSessionInboxBuffer buf;
	ASSERT_TRUE(buf.Push(MakeInboxEntry(55, realm::CHAT_FLAG_WHISPER, "OldUser", "From OldUser: leak?")));
	EXPECT_EQ(buf.Size(), 1U);
	buf.Clear();
	EXPECT_TRUE(buf.Empty());
	EXPECT_TRUE(buf.Drain().empty());
}

TEST(InGameSessionInboxTest, MergeFilterDedupesExistingIdsAndRespectsClearWatermark)
{
	std::vector<realm::ChatMessageEntry> buffered;
	buffered.push_back(MakeInboxEntry(10, realm::CHAT_FLAG_WHISPER, "A", "From A: old cleared"));
	buffered.push_back(MakeInboxEntry(20, realm::CHAT_FLAG_WHISPER, "A", "From A: already in lobby"));
	buffered.push_back(MakeInboxEntry(25, realm::CHAT_FLAG_WHISPER, "B", "From B: keep me"));
	buffered.push_back(MakeInboxEntry(25, realm::CHAT_FLAG_WHISPER, "B", "From B: dup in batch"));
	buffered.push_back(MakeInboxEntry(30, realm::CHAT_FLAG_SYSTEM, "", "System notice"));

	const std::vector<uint64_t> existingIds = { 20, 22 };
	const auto merged = FilterSessionInboxForLobbyMerge(
	    buffered, existingIds, /*hasClearedWatermark=*/true, /*clearedWatermark=*/15U);

	ASSERT_EQ(merged.size(), 2U);
	EXPECT_EQ(merged[0].messageId, 25U);
	EXPECT_EQ(merged[1].messageId, 30U);
}

// ============================================================================
// 2. A3C-01: Async Reply Discard & PrivateInboxPoll Gameplay Guard Matrix
// ============================================================================

struct AsyncDiscardParam {
	const char *name;
	bool isMonsterDrop;
	bool isChestDrop;
	bool isPrivateInboxPoll;
	bool expectedDiscard;
};

class AsyncReplyDiscardMatrixTest : public ::testing::TestWithParam<AsyncDiscardParam> {};

TEST_P(AsyncReplyDiscardMatrixTest, DiscardsOnlyGameScopedRepliesOnGameExit)
{
	const auto &p = GetParam();
	EXPECT_EQ(
	    ShouldDiscardAsyncReplyOnGameExit(p.isMonsterDrop, p.isChestDrop, p.isPrivateInboxPoll),
	    p.expectedDiscard)
	    << "Case: " << p.name;
}

INSTANTIATE_TEST_SUITE_P(
    A3C01DiscardMatrix,
    AsyncReplyDiscardMatrixTest,
    ::testing::Values(
        AsyncDiscardParam { "MonsterDrop", true, false, false, true },
        AsyncDiscardParam { "ChestDrop", false, true, false, true },
        AsyncDiscardParam { "PrivateInboxPoll", false, false, true, true },
        AsyncDiscardParam { "PingOrHeroSave", false, false, false, false }));

struct PrivateInboxGuardParam {
	bool runGame;
	uint64_t activeGameId;
	bool disconnectPending;
	bool expectedAllow;
};

class PrivateInboxGuardMatrixTest : public ::testing::TestWithParam<PrivateInboxGuardParam> {};

TEST_P(PrivateInboxGuardMatrixTest, ProcessesPrivateInboxOnlyDuringActiveConnectedGameplay)
{
	const auto &p = GetParam();
	EXPECT_EQ(
	    ShouldProcessPrivateInboxReply(p.runGame, p.activeGameId, p.disconnectPending),
	    p.expectedAllow);
}

INSTANTIATE_TEST_SUITE_P(
    A3C01GuardMatrix,
    PrivateInboxGuardMatrixTest,
    ::testing::Values(
        PrivateInboxGuardParam { true, 42U, false, true },
        PrivateInboxGuardParam { false, 42U, false, false },
        PrivateInboxGuardParam { true, 0U, false, false },
        PrivateInboxGuardParam { true, 42U, true, false },
        PrivateInboxGuardParam { false, 0U, false, false },
        PrivateInboxGuardParam { false, 0U, true, false }));

// ============================================================================
// 3. A3C-02 / A3C-09: ManagedTextureHandle (LobbyTexture) Move-Only RAII
// ============================================================================

namespace {
struct FakeTexture {
	int id = 0;
};

int gDestroyCount = 0;
std::vector<FakeTexture *> gDestroyedPtrs;

void FakeDestroyTexture(FakeTexture *ptr)
{
	++gDestroyCount;
	gDestroyedPtrs.push_back(ptr);
}

using TestLobbyTexture = ManagedTextureHandle<FakeTexture *, FakeDestroyTexture>;
} // namespace

static_assert(!std::is_copy_constructible_v<TestLobbyTexture>, "LobbyTexture must not be copy constructible");
static_assert(!std::is_copy_assignable_v<TestLobbyTexture>, "LobbyTexture must not be copy assignable");
static_assert(std::is_move_constructible_v<TestLobbyTexture>, "LobbyTexture must be move constructible");
static_assert(std::is_move_assignable_v<TestLobbyTexture>, "LobbyTexture must be move assignable");

TEST(ManagedTextureHandleTest, ScopeExitDestroysExactlyOnce)
{
	gDestroyCount = 0;
	gDestroyedPtrs.clear();
	FakeTexture fake1 { 1 };
	{
		TestLobbyTexture t;
		t.tex = &fake1;
		t.w = 64;
		t.h = 32;
	}
	EXPECT_EQ(gDestroyCount, 1);
	ASSERT_EQ(gDestroyedPtrs.size(), 1U);
	EXPECT_EQ(gDestroyedPtrs[0], &fake1);
}

TEST(ManagedTextureHandleTest, MoveCtorAndMoveAssignTransferOwnershipWithoutDoubleFree)
{
	gDestroyCount = 0;
	gDestroyedPtrs.clear();
	FakeTexture fake1 { 1 };
	FakeTexture fake2 { 2 };
	{
		TestLobbyTexture a;
		a.tex = &fake1;
		a.w = 100;
		a.h = 50;

		TestLobbyTexture b(std::move(a));
		EXPECT_EQ(a.tex, nullptr);
		EXPECT_EQ(a.w, 0);
		EXPECT_EQ(a.h, 0);
		EXPECT_EQ(b.tex, &fake1);
		EXPECT_EQ(gDestroyCount, 0);

		TestLobbyTexture c;
		c.tex = &fake2;
		c.w = 200;
		c.h = 80;

		// Move-assigning over c must destroy fake2 first, then own fake1.
		c = std::move(b);
		EXPECT_EQ(gDestroyCount, 1);
		EXPECT_EQ(gDestroyedPtrs[0], &fake2);
		EXPECT_EQ(b.tex, nullptr);
		EXPECT_EQ(c.tex, &fake1);
		EXPECT_EQ(c.w, 100);
		EXPECT_EQ(c.h, 50);

		// Self-move must be safe.
		auto &selfRef = c;
		c = std::move(selfRef);
		EXPECT_EQ(c.tex, &fake1);
		EXPECT_EQ(gDestroyCount, 1);
	}
	EXPECT_EQ(gDestroyCount, 2);
	ASSERT_EQ(gDestroyedPtrs.size(), 2U);
	EXPECT_EQ(gDestroyedPtrs[1], &fake1);
}

TEST(ManagedTextureHandleTest, DetachDropsHandleWithoutCallingDestroy)
{
	gDestroyCount = 0;
	gDestroyedPtrs.clear();
	FakeTexture stale { 99 };
	{
		TestLobbyTexture t;
		t.tex = &stale;
		t.w = 128;
		t.h = 128;
		t.Detach();
		EXPECT_EQ(t.tex, nullptr);
		EXPECT_EQ(t.w, 0);
		EXPECT_EQ(t.h, 0);
	}
	EXPECT_EQ(gDestroyCount, 0);
}

// ============================================================================
// 4. A3C-06: Bounded ASCII Clipboard Filters (Lobby & Feedback Dialog)
// ============================================================================

struct ClipboardFilterParam {
	const char *input;
	std::size_t maxLen;
	bool digitsOnly;
	const char *expected;
};

class LobbyClipboardFilterMatrixTest : public ::testing::TestWithParam<ClipboardFilterParam> {};

TEST_P(LobbyClipboardFilterMatrixTest, FiltersAndCapsCorrectly)
{
	const auto &p = GetParam();
	EXPECT_EQ(FilterLobbyAsciiInput(p.input, p.maxLen, p.digitsOnly), p.expected);
}

INSTANTIATE_TEST_SUITE_P(
    A3C06LobbyFilterMatrix,
    LobbyClipboardFilterMatrixTest,
    ::testing::Values(
        ClipboardFilterParam { "Hello\r\nWorld\t!", 64, false, "Hello World !" },
        ClipboardFilterParam { "abc123def456", 4, true, "1234" },
        ClipboardFilterParam { "A\x01\x1F\x7F\x80\xFF" "B", 64, false, "AB" },
        ClipboardFilterParam { "0123456789ABCDEF", 5, false, "01234" },
        ClipboardFilterParam { "anything", 0, false, "" }));

TEST(FeedbackClipboardFilterTest, StrictlyAllowsPrintableAscii0x20To0x7EAndStopsAtLimit)
{
	// Rejects control chars <0x20, DEL (0x7F), and high bytes >=0x80 while mapping CRLF/tab -> space.
	const char raw[] = "Bug:\r\nHP\tbar\x7F\xC3\xA9\xFF!~";
	EXPECT_EQ(FilterFeedbackAsciiInput(raw, 140), "Bug: HP bar!~");

	// Oversized 1MB clipboard stops immediately at 140 chars without scanning/allocating megabytes.
	const std::string huge(1024U * 1024U, 'X');
	const std::string out = FilterFeedbackAsciiInput(huge.c_str(), 140);
	EXPECT_EQ(out.size(), 140U);
	EXPECT_EQ(out, std::string(140U, 'X'));

	// Null / zero cap safety.
	EXPECT_EQ(FilterFeedbackAsciiInput(nullptr, 140), "");
	EXPECT_EQ(FilterFeedbackAsciiInput("hello", 0), "");
}

} // namespace
} // namespace devilution
