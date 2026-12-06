/**
 * @file engine/swing_sfx.hpp
 *
 * Client-side non-repeating randomized melee swing SFX selector.
 * Uses a strictly local audio-only PRNG and NEVER touches gameplay-seeded RNG (GenerateRnd).
 */
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <random>

namespace devilution {

constexpr std::size_t kSwingSfxVariantCount = 3;

constexpr std::array<const char *, kSwingSfxVariantCount> kSwingSfxPathsBackslash = {
	"sfx\\misc\\swing01.wav",
	"sfx\\misc\\swing02.wav",
	"sfx\\misc\\swing03.wav",
};

constexpr std::array<const char *, kSwingSfxVariantCount> kSwingSfxPathsSlash = {
	"sfx/misc/swing01.wav",
	"sfx/misc/swing02.wav",
	"sfx/misc/swing03.wav",
};

constexpr std::array<const char *, kSwingSfxVariantCount> kSlayerSwingSfxPathsBackslash = {
	"sfx\\misc\\slayer-swing01.wav",
	"sfx\\misc\\slayer-swing02.wav",
	"sfx\\misc\\slayer-swing03.wav",
};

constexpr std::array<const char *, kSwingSfxVariantCount> kSlayerSwingSfxPathsSlash = {
	"sfx/misc/slayer-swing01.wav",
	"sfx/misc/slayer-swing02.wav",
	"sfx/misc/slayer-swing03.wav",
};

constexpr bool ShouldUseSlayerSwingSfx(bool isSlayerClass, bool leftIsSwordOrAxe, bool rightIsSwordOrAxe) noexcept
{
	return isSlayerClass && (leftIsSwordOrAxe || rightIsSwordOrAxe);
}

/** Matches snd_play_snd_ex's 80 ms per-TSnd debounce window so rapid swings prefer ready variants. */
constexpr std::uint32_t kSwingSfxDebounceMs = 80U;

/**
 * @brief Non-repeating selector across swing01..swing03 using a strictly local audio-only SplitMix64 PRNG.
 *
 * Tracks a single global lastIndex across melee swings so consecutive swings never repeat the same
 * variant when at least 2 variants are loaded.
 */
class SwingSfxSelector {
public:
	SwingSfxSelector() noexcept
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
		rngState_ = (seed != 0U) ? seed : 0x517CC1B727220A95ULL;
	}

	explicit SwingSfxSelector(std::uint64_t seed) noexcept
	    : rngState_(seed != 0U ? seed : 0x517CC1B727220A95ULL)
	{
	}

	/**
	 * @brief Pick the next available swing variant index in [0, kSwingSfxVariantCount).
	 * @param available Bitmask array indicating which variants are loaded.
	 * @param preferred Optional subset of available variants to prefer (e.g., not in 80 ms debounce).
	 * @return Variant index in [0, kSwingSfxVariantCount), or -1 if no variants are available.
	 */
	int PickNext(
	    const std::array<bool, kSwingSfxVariantCount> &available,
	    const std::array<bool, kSwingSfxVariantCount> *preferred = nullptr) noexcept
	{
		std::array<int, kSwingSfxVariantCount> availIndices {};
		std::size_t availCount = 0;
		for (std::size_t i = 0; i < kSwingSfxVariantCount; ++i) {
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

		std::array<int, kSwingSfxVariantCount> nonRepeat {};
		std::size_t nonRepeatCount = 0;
		for (std::size_t i = 0; i < availCount; ++i) {
			if (availIndices[i] != lastIndex_) {
				nonRepeat[nonRepeatCount++] = availIndices[i];
			}
		}

		const int *pool = nonRepeat.data();
		std::size_t poolCount = nonRepeatCount;

		std::array<int, kSwingSfxVariantCount> prefNonRepeat {};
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

	std::uint64_t rngState_ = 0x517CC1B727220A95ULL;
	int lastIndex_ = -1;
};

} // namespace devilution
