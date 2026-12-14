/**
 * @file reliquary_patrol.h
 *
 * Decoupled patrol squad engine for The Sealed Horadric Reliquary (levels 17-18).
 * All state lives in transient sidecar arrays (zero MonsterStruct edits) rebuilt
 * deterministically from glSeedTbl[currlevel] and cleared on level load, town entry, or death.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "engine/point.hpp"
#include "monster.h"

namespace devilution {

constexpr size_t kMaxPatrolRoutes = 3;
constexpr size_t kMaxPatrolWaypoints = 32;
constexpr int kPatrolStairPortalExclusionCheb = 8;
constexpr size_t kMinPatrolSquadSize = 2;
constexpr size_t kMaxPatrolSquadSize = 3;
constexpr uint8_t kPatrolStepTicksMin = 12;
constexpr uint8_t kPatrolStepTicksMax = 16;
constexpr uint8_t kPatrolCornerPauseMin = 25;
constexpr uint8_t kPatrolCornerPauseMax = 50;
constexpr uint8_t kPatrolPathRetryMin = 20;
constexpr uint8_t kPatrolPathRetryMax = 40;
constexpr int kPatrolSightRangeCheb = 10;

struct PatrolRoute {
	std::array<Point, kMaxPatrolWaypoints> waypoints {};
	size_t waypointCount = 0;
};

struct PatrolRouteSpan {
	const PatrolRoute *data = nullptr;
	size_t count = 0;

	constexpr PatrolRouteSpan() = default;
	constexpr PatrolRouteSpan(const PatrolRoute *ptr, size_t n)
	    : data(ptr)
	    , count(n)
	{
	}
	template <size_t N>
	constexpr PatrolRouteSpan(const std::array<PatrolRoute, N> &arr)
	    : data(arr.data())
	    , count(N)
	{
	}
	PatrolRouteSpan(const std::vector<PatrolRoute> &vec)
	    : data(vec.data())
	    , count(vec.size())
	{
	}

	[[nodiscard]] constexpr size_t size() const { return count; }
	[[nodiscard]] constexpr bool empty() const { return count == 0 || data == nullptr; }
	[[nodiscard]] constexpr const PatrolRoute &operator[](size_t i) const { return data[i]; }
};

struct PatrolState {
	uint8_t routeId = 0;
	uint8_t waypointIdx = 0;
	uint8_t squadId = 0;
	bool isLeader = false;
	uint8_t moveCooldownTicks = 0;
	uint8_t pauseTicks = 0;
	uint8_t pathRetryCooldownTicks = 0;
	bool active = false;
	bool reverseDir = false;
	bool savedCanOpenDoor = false;
	uint8_t stuckCount = 0;
	uint8_t escortOrder = 0;
	Point lastTile { -1, -1 };
	uint32_t completedLaps = 0;
};

extern std::array<PatrolRoute, kMaxPatrolRoutes> gPatrolRoutes;
extern std::array<PatrolState, MaxMonsters> gPatrolStates;

/** Clears all Reliquary patrol routes and per-monster patrol states. */
void ResetReliquaryPatrols();

/**
 * @brief External-route injection entry point (used by Phase 1 floor builder and Phase 2 WFC).
 * Validates routes against stair/portal exclusion (Chebyshev >= 8) and doorless walkability,
 * then deterministically assigns 1-3 squads of 2-3 monsters each.
 */
void InitReliquaryPatrols(PatrolRouteSpan routes, uint32_t seed);

/**
 * @brief Phase 1 floor-route builder: discovers 1-3 valid doorless closed loops from
 * walkable Reliquary corridors and delegates to InitReliquaryPatrols().
 */
void InitReliquaryFloorPatrols(uint32_t seed);

/**
 * @brief Advances all active Reliquary patrol squads deterministically (no viewport culling).
 */
void ProcessReliquaryPatrols();

/**
 * @brief One-way squad co-aggro handoff triggered on LOS detection or damage to any squad member.
 * Broadcasts aggro to all members of the squad, permanently clears active=false, and assigns the
 * deterministic tie-broken player target (nearest Chebyshev distance, then lowest Players[] index).
 */
void NotifyReliquaryPatrolAggro(int monsterId, int preferredPlayerId = -1);

/** Returns true if the given monster index is currently under active Reliquary patrol control. */
bool IsMonsterPatrolling(int monsterId);

/** Returns true if the tile violates the Chebyshev < 8 exclusion zone around stairs/portals. */
bool IsReliquaryTileExcludedFromPatrol(Point pt);

/** Deterministically picks the closest living active player on currlevel (tie-break: lowest index). */
int PickDeterministicReliquaryAggroPlayer(Point origin);

/** Returns the number of active patrol routes currently loaded. */
size_t GetActiveReliquaryPatrolRouteCount();

} // namespace devilution
