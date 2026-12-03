#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

#include "net/realm_protocol.hpp"

namespace devilution {

/**
 * @brief Pure per-session buffer for in-game private inbox entries (whispers,
 *        announcements, system/welcome notices) so messages seen during active
 *        gameplay persist cleanly when returning to the Eternity Lobby.
 */
class InGameSessionInboxBuffer {
public:
	static constexpr std::size_t kMaxEntries = 64U;

	bool Push(const realm::ChatMessageEntry &entry)
	{
		if (entry.text[0] == '\0')
			return false;
		if (entry.messageId != 0) {
			for (const auto &existing : entries_) {
				if (existing.messageId == entry.messageId)
					return false;
			}
		}
		if (entries_.size() >= kMaxEntries) {
			entries_.pop_front();
		}
		entries_.push_back(entry);
		return true;
	}

	std::vector<realm::ChatMessageEntry> Drain()
	{
		std::vector<realm::ChatMessageEntry> out;
		out.reserve(entries_.size());
		for (const auto &entry : entries_) {
			out.push_back(entry);
		}
		entries_.clear();
		return out;
	}

	void Clear() noexcept
	{
		entries_.clear();
	}

	[[nodiscard]] std::size_t Size() const noexcept
	{
		return entries_.size();
	}

	[[nodiscard]] bool Empty() const noexcept
	{
		return entries_.empty();
	}

private:
	std::deque<realm::ChatMessageEntry> entries_;
};

/**
 * @brief Returns true when a completed async reply kind belongs strictly to an
 *        active gameplay session and must be discarded on game exit (A3C-01).
 */
inline bool ShouldDiscardAsyncReplyOnGameExit(
    bool isMonsterDrop,
    bool isChestDrop,
    bool isPrivateInboxPoll) noexcept
{
	return isMonsterDrop || isChestDrop || isPrivateInboxPoll;
}

/**
 * @brief Guard predicate for PumpAsyncRealmReplies(PrivateInboxPoll) (A3C-01).
 *        Prevents background Lobby polls from triggering in-game EventPlrMsg/PlaySFX
 *        or advancing sharedChatWatermark_ outside active gameplay.
 */
inline bool ShouldProcessPrivateInboxReply(
    bool runGame,
    uint64_t activeGameId,
    bool inGameDisconnectPending) noexcept
{
	return runGame && activeGameId != 0 && !inGameDisconnectPending;
}

/**
 * @brief Filters drained in-game inbox entries against existing Lobby message IDs
 *        and optional /clear watermark, guaranteeing zero duplicates on merge.
 */
inline std::vector<realm::ChatMessageEntry> FilterSessionInboxForLobbyMerge(
    const std::vector<realm::ChatMessageEntry> &buffered,
    const std::vector<uint64_t> &existingMessageIds,
    bool hasClearedWatermark,
    uint64_t clearedWatermark)
{
	std::vector<realm::ChatMessageEntry> out;
	out.reserve(buffered.size());
	std::vector<uint64_t> seenIds = existingMessageIds;

	for (const auto &entry : buffered) {
		if (entry.text[0] == '\0')
			continue;
		if (hasClearedWatermark && (entry.messageId == 0 || entry.messageId <= clearedWatermark))
			continue;
		if (entry.messageId != 0) {
			if (std::find(seenIds.begin(), seenIds.end(), entry.messageId) != seenIds.end())
				continue;
			seenIds.push_back(entry.messageId);
		}
		out.push_back(entry);
	}
	return out;
}

} // namespace devilution
