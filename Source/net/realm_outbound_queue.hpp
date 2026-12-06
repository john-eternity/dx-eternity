#pragma once

#include <cstddef>
#include <deque>
#include <utility>

#include "net/realm_protocol.hpp"

namespace devilution {

/**
 * @brief Returns true for low-latency gameplay relay opcodes that should be
 *        prioritized ahead of bulk background RPCs (e.g. OP_HERO_SAVE_REQ,
 *        OP_CHAT_POLL_REQ) in the client's outbound queue.
 */
constexpr bool IsHighPriorityOutboundOpcode(realm::RealmOpcode opcode) noexcept
{
	return opcode == realm::RealmOpcode::OP_GAME_RELAY_SEND_REQ;
}

/**
 * @brief Two-tier FIFO outbound command queue with anti-starvation scheduling.
 *
 * Maintains separate high-priority and normal-priority FIFO deques so
 * high-priority frames (OP_GAME_RELAY_SEND_REQ) jump ahead of bulk normal-tier
 * frames (OP_HERO_SAVE_REQ, OP_CHAT_POLL_REQ, etc.) while preserving strict
 * FIFO ordering within each tier.
 *
 * To prevent normal-tier starvation under sustained heavy co-op relay traffic,
 * at most maxConsecutiveHigh_ high-priority items are dequeued consecutively
 * while normal-tier items are waiting before yielding one normal-tier item.
 */
template <typename T>
class TwoTierOutboundQueue {
public:
	static constexpr std::size_t DefaultMaxConsecutiveHigh = 8U;

	explicit TwoTierOutboundQueue(std::size_t maxConsecutiveHigh = DefaultMaxConsecutiveHigh) noexcept
	    : maxConsecutiveHigh_(maxConsecutiveHigh > 0U ? maxConsecutiveHigh : 1U)
	{
	}

	void PushHigh(T item)
	{
		high_.push_back(std::move(item));
	}

	void PushNormal(T item)
	{
		normal_.push_back(std::move(item));
	}

	void Push(bool isHighPriority, T item)
	{
		if (isHighPriority) {
			PushHigh(std::move(item));
		} else {
			PushNormal(std::move(item));
		}
	}

	/**
	 * @brief Restores an unpopped item back to the front of its tier during
	 *        mid-batch failure recovery (never used for normal enqueuing).
	 */
	void RequeueFront(bool isHighPriority, T item)
	{
		if (isHighPriority) {
			high_.push_front(std::move(item));
		} else {
			normal_.push_front(std::move(item));
		}
	}

	[[nodiscard]] bool PopNext(T &out)
	{
		if (high_.empty() && normal_.empty())
			return false;

		if (high_.empty()) {
			out = std::move(normal_.front());
			normal_.pop_front();
			consecutiveHigh_ = 0U;
			return true;
		}

		if (normal_.empty()) {
			out = std::move(high_.front());
			high_.pop_front();
			consecutiveHigh_ = 0U;
			return true;
		}

		if (consecutiveHigh_ < maxConsecutiveHigh_) {
			out = std::move(high_.front());
			high_.pop_front();
			++consecutiveHigh_;
			return true;
		}

		out = std::move(normal_.front());
		normal_.pop_front();
		consecutiveHigh_ = 0U;
		return true;
	}

	void DrainInto(std::deque<T> &outBatch)
	{
		T item {};
		while (PopNext(item)) {
			outBatch.push_back(std::move(item));
		}
	}

	void Clear() noexcept
	{
		high_.clear();
		normal_.clear();
		consecutiveHigh_ = 0U;
	}

	[[nodiscard]] bool Empty() const noexcept
	{
		return high_.empty() && normal_.empty();
	}

	[[nodiscard]] std::size_t Size() const noexcept
	{
		return high_.size() + normal_.size();
	}

	[[nodiscard]] std::size_t HighSize() const noexcept
	{
		return high_.size();
	}

	[[nodiscard]] std::size_t NormalSize() const noexcept
	{
		return normal_.size();
	}

	[[nodiscard]] std::size_t MaxConsecutiveHigh() const noexcept
	{
		return maxConsecutiveHigh_;
	}

	template <typename Fn>
	void FilterAndRetain(Fn &&shouldKeep)
	{
		std::deque<T> keptHigh;
		while (!high_.empty()) {
			T item = std::move(high_.front());
			high_.pop_front();
			if (shouldKeep(item)) {
				keptHigh.push_back(std::move(item));
			}
		}
		high_ = std::move(keptHigh);

		std::deque<T> keptNormal;
		while (!normal_.empty()) {
			T item = std::move(normal_.front());
			normal_.pop_front();
			if (shouldKeep(item)) {
				keptNormal.push_back(std::move(item));
			}
		}
		normal_ = std::move(keptNormal);
		consecutiveHigh_ = 0U;
	}

private:
	std::deque<T> high_;
	std::deque<T> normal_;
	std::size_t maxConsecutiveHigh_ = DefaultMaxConsecutiveHigh;
	std::size_t consecutiveHigh_ = 0U;
};

} // namespace devilution
