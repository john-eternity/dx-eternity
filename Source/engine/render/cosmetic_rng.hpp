/**
 * @file cosmetic_rng.hpp
 *
 * Isolated client-only visual randomness and pause-safe animation timing utilities
 * for rendering systems (Dungeon Ground Fog, Tristram Weather, and Town Day/Night).
 *
 * MULTIPLAYER DETERMINISM INVARIANT:
 * Rendering/cosmetic systems MUST use these isolated helpers and MUST NEVER call
 * the core gameplay LCG or mutate any serialized/networked gameplay state.
 */
#pragma once

#include <algorithm>
#include <cstdint>

namespace devilution {

constexpr uint64_t CosmeticSplitMix64(uint64_t x) noexcept
{
	x += 0x9E3779B97F4A7C15ULL;
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
	x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
	return x ^ (x >> 31);
}

constexpr uint32_t CosmeticFastHash32(uint32_t x) noexcept
{
	x ^= x >> 16;
	x *= 0x7FEB352DU;
	x ^= x >> 15;
	x *= 0x846CA68BU;
	x ^= x >> 16;
	return x;
}

constexpr uint32_t CosmeticHashLattice(uint32_t x, uint32_t y, uint32_t seed) noexcept
{
	uint32_t h = (x * 374761393U) + (y * 668265263U) + (seed * 1442695041U);
	h = (h ^ (h >> 13)) * 1274126177U;
	return h ^ (h >> 16);
}

/**
 * Isolated 64-bit SplitMix PRNG for purely visual client-side effects.
 */
struct CosmeticPrng {
	uint64_t state = 0x853C49E6748FEA9BULL;

	constexpr void seed(uint64_t seedValue) noexcept
	{
		state = (seedValue != 0ULL) ? seedValue : 0x853C49E6748FEA9BULL;
	}

	constexpr uint64_t nextU64() noexcept
	{
		state += 0x9E3779B97F4A7C15ULL;
		uint64_t z = state;
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
		return z ^ (z >> 31);
	}

	constexpr uint32_t nextU32() noexcept
	{
		return static_cast<uint32_t>(nextU64() & 0xFFFFFFFFULL);
	}

	constexpr int nextBounded(int maxExclusive) noexcept
	{
		if (maxExclusive <= 1)
			return 0;
		return static_cast<int>(nextU32() % static_cast<uint32_t>(maxExclusive));
	}

	constexpr float nextFloat01() noexcept
	{
		return static_cast<float>(nextU32() >> 8) * (1.0F / 16777216.0F);
	}
};

/**
 * Pause-safe visual millisecond accumulator driven from SDL_GetTicks().
 * Freezes cleanly while the Single Player ESC menu or PauseMode is active.
 */
struct PauseSafeVisualClock {
	uint32_t visualTicks = 0;
	uint32_t lastWallTick = 0;
	bool initialized = false;

	void reset(uint32_t nowWallTick) noexcept
	{
		visualTicks = 0;
		lastWallTick = nowWallTick;
		initialized = true;
	}

	uint32_t advance(uint32_t nowWallTick, bool isPaused, uint32_t maxStepMs = 100U) noexcept
	{
		if (!initialized) {
			lastWallTick = nowWallTick;
			initialized = true;
			return 0;
		}
		const uint32_t rawDelta = nowWallTick - lastWallTick;
		lastWallTick = nowWallTick;
		if (isPaused)
			return 0;
		const uint32_t dt = std::min(rawDelta, maxStepMs);
		visualTicks += dt;
		return dt;
	}
};

} // namespace devilution
