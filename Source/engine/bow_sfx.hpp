/**
 * @file engine/bow_sfx.hpp
 *
 * Client-side non-repeating randomized bow shot SFX selector and archer volley throttle.
 * Uses a strictly local audio-only PRNG and NEVER touches gameplay-seeded RNG (GenerateRnd).
 */
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <random>

namespace devilution {

constexpr std::size_t kBowSfxVariantCount = 5;

constexpr std::array<const char *, kBowSfxVariantCount> kBowSfxPathsBackslash = {
	"sfx\\misc\\Bow01.wav",
	"sfx\\misc\\Bow02.wav",
	"sfx\\misc\\Bow03.wav",
	"sfx\\misc\\Bow04.wav",
	"sfx\\misc\\Bow05.wav",
};

constexpr std::array<const char *, kBowSfxVariantCount> kBowSfxPathsSlash = {
	"sfx/misc/Bow01.wav",
	"sfx/misc/Bow02.wav",
	"sfx/misc/Bow03.wav",
	"sfx/misc/Bow04.wav",
	"sfx/misc/Bow05.wav",
};

/** Matches snd_play_snd_ex's 80 ms per-TSnd debounce window so player shots prefer ready variants. */
constexpr std::uint32_t kBowSfxDebounceMs = 80U;

/** Same-tick / short-window volley throttle for archer monsters (Diablo runs at 50 ms per game tick). */
constexpr std::uint32_t kMonsterBowVolleyWindowMs = 40U;
constexpr std::uint32_t kMaxMonsterBowShotsPerWindow = 2U;

/** Slight attenuation trim (~-2.4 dB) on archer monster bow shots so volleys never overpower player shots. */
constexpr int kMonsterBowVolumeTrim = -256;

/**
 * @brief Non-repeating selector across Bow01..Bow05 using a strictly local audio-only SplitMix64 PRNG.
 *
 * Tracks a single global lastIndex across both player and archer mob bow shots so consecutive
 * bow releases never repeat the same variant when at least 2 variants are loaded.
 */
class BowSfxSelector {
public:
	BowSfxSelector() noexcept
	{
		std::uint64_t seed = static_cast<std::uint64_t>(
		    std::chrono::steady_clock::now().time_since_epoch().count());
		seed ^= static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(this));
		try {
			std::random_device rd;
			const std::uint64_t hi = static_cast<std::uint64_t>(rd());
			const std::uint64_t lo = static_cast<std::uint64_t>(rd());
			seed ^= (hi << 32) ^ lo;
		} catch (...) {
			// Fallback to clock + address entropy if std::random_device is unavailable.
		}
		rngState_ = (seed != 0U) ? seed : 0x243F6A8885A308D3ULL;
	}

	explicit BowSfxSelector(std::uint64_t seed) noexcept
	    : rngState_(seed != 0U ? seed : 0x243F6A8885A308D3ULL)
	{
	}

	/**
	 * @brief Pick the next available bow variant index in [0, kBowSfxVariantCount).
	 * @param available Bitmask array indicating which variants are loaded.
	 * @param preferred Optional subset of available variants to prefer (e.g., not in 80 ms debounce).
	 * @return Variant index in [0, kBowSfxVariantCount), or -1 if no variants are available.
	 */
	int PickNext(
	    const std::array<bool, kBowSfxVariantCount> &available,
	    const std::array<bool, kBowSfxVariantCount> *preferred = nullptr) noexcept
	{
		std::array<int, kBowSfxVariantCount> availIndices {};
		std::size_t availCount = 0;
		for (std::size_t i = 0; i < kBowSfxVariantCount; ++i) {
			if (available[i]) {
				availIndices[availCount++] = static_cast<int>(i);
			}
		}

		if (availCount == 0) {
			return -1;
		}
		if (availCount == 1) {
			lastIndex_ = availIndices[0];
			return lastIndex_;
		}

		std::array<int, kBowSfxVariantCount> nonRepeat {};
		std::size_t nonRepeatCount = 0;
		for (std::size_t i = 0; i < availCount; ++i) {
			if (availIndices[i] != lastIndex_) {
				nonRepeat[nonRepeatCount++] = availIndices[i];
			}
		}

		const int *pool = nonRepeat.data();
		std::size_t poolCount = nonRepeatCount;

		std::array<int, kBowSfxVariantCount> prefNonRepeat {};
		if (preferred != nullptr) {
			std::size_t prefCount = 0;
			for (std::size_t i = 0; i < nonRepeatCount; ++i) {
				const int idx = nonRepeat[i];
				if ((*preferred)[static_cast<std::size_t>(idx)]) {
					prefNonRepeat[prefCount++] = idx;
				}
			}
			if (prefCount > 0) {
				pool = prefNonRepeat.data();
				poolCount = prefCount;
			}
		}

		const std::size_t pick = (poolCount == 1) ? 0U : NextBounded(poolCount);
		lastIndex_ = pool[pick];
		return lastIndex_;
	}

	[[nodiscard]] int LastIndex() const noexcept
	{
		return lastIndex_;
	}

	void Reset() noexcept
	{
		lastIndex_ = -1;
	}

private:
	std::uint64_t NextU64() noexcept
	{
		std::uint64_t z = (rngState_ += 0x9E3779B97F4A7C15ULL);
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
		return z ^ (z >> 31);
	}

	std::size_t NextBounded(std::size_t bound) noexcept
	{
		const std::uint64_t b = static_cast<std::uint64_t>(bound);
		const std::uint64_t threshold = (0ULL - b) % b;
		while (true) {
			const std::uint64_t r = NextU64();
			if (r >= threshold) {
				return static_cast<std::size_t>(r % b);
			}
		}
	}

	std::uint64_t rngState_ = 0x243F6A8885A308D3ULL;
	int lastIndex_ = -1;
};

/**
 * @brief Caps simultaneous archer monster bow releases within a short tick window
 * to prevent volley transient clipping and preserve free variants for player shots.
 */
class MonsterBowVolleyThrottle {
public:
	bool TryAcquire(std::uint32_t nowTickMs) noexcept
	{
		if (!initialized_ || (nowTickMs - windowStartMs_) >= kMonsterBowVolleyWindowMs) {
			initialized_ = true;
			windowStartMs_ = nowTickMs;
			countInWindow_ = 1U;
			return true;
		}
		if (countInWindow_ < kMaxMonsterBowShotsPerWindow) {
			++countInWindow_;
			return true;
		}
		return false;
	}

	void Reset() noexcept
	{
		initialized_ = false;
		windowStartMs_ = 0U;
		countInWindow_ = 0U;
	}

private:
	bool initialized_ = false;
	std::uint32_t windowStartMs_ = 0U;
	std::uint32_t countInWindow_ = 0U;
};

} // namespace devilution
