/**
 * @file reliquary_patrol.cpp
 *
 * Implementation of the decoupled Patrol Squad Engine for The Sealed Horadric Reliquary.
 */
#include "levels/reliquary_patrol.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdlib>
#include <vector>

#include "engine/direction.hpp"
#include "engine/path.h"
#include "levels/gendung.h"
#include "levels/reliquary_wfc.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "objects.h"
#include "player.h"

namespace devilution {

std::array<PatrolRoute, kMaxPatrolRoutes> gPatrolRoutes {};
std::array<PatrolState, MaxMonsters> gPatrolStates {};

namespace {

size_t gActivePatrolRouteCount = 0;
uint32_t gPatrolRngState = 0x52454C51U;

bool CanMonsterPatrol(const Monster &m)
{
	if (m.hitPoints <= 0 || m.mode == MonsterMode::Death || m.mode == MonsterMode::SpecialStand || m.isInvalid)
		return false;
	if (m.isPlayerMinion() || m.isUnique() || m.leaderRelation != LeaderRelation::None || (m.flags & MFLAG_HIDDEN) != 0)
		return false;
	if (m.position.tile == Point { 1, 0 })
		return false;
	// Never recruit monsters inside sealed Astral Pit/Haven/Vault zones or the L2 Bound Astral Fiend (MT_BALROG).
	const _monster_id mtype = m.type().type;
	if (IsReliquaryLevel(currlevel)
	    && ((currlevel == kReliquaryLevel2 && mtype == MT_BALROG)
	        || IsReliquaryAstralPitOrHavenTile(m.position.tile))) {
		return false;
	}
	// Teleport-only casters (Counselor/Magistrate/Cabalist/Advocate/Lich/Arch-Lich/Dark Mage)
	// intentionally skip loading MonsterGraphic::Walk in InitMonsterGFX(); calling Walk() on them
	// leaves animInfo.sprites null and crashes DrawMonsterHelper().
	if (mtype == MT_GOLEM || m.ai == MonsterAIID::Golem)
		return false;
	if (IsAnyOf(mtype, MT_COUNSLR, MT_MAGISTR, MT_CABALIST, MT_ADVOCATE, MT_LICH, MT_ARCHLICH, MT_DARKMAGE))
		return false;
	if (m.ai == MonsterAIID::Counselor)
		return false;
	if (m.data().frames[static_cast<size_t>(MonsterGraphic::Walk)] <= 1)
		return false;
	if (!HeadlessMode && !m.type().getAnimData(MonsterGraphic::Walk).sprites)
		return false;
	return true;
}

int PatrolChebyshev(Point a, Point b)
{
	return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

uint32_t NextPatrolRng()
{
	// Deterministic SplitMix32 step — never perturbs global gameplay GenerateRnd().
	gPatrolRngState += 0x9E3779B9U;
	uint32_t z = gPatrolRngState;
	z = (z ^ (z >> 16)) * 0x85EBCA6BU;
	z = (z ^ (z >> 13)) * 0xC2B2AE35U;
	return z ^ (z >> 16);
}

uint8_t NextPatrolRange(uint8_t minVal, uint8_t maxVal)
{
	if (maxVal <= minVal)
		return minVal;
	const uint32_t span = static_cast<uint32_t>(maxVal - minVal) + 1U;
	return static_cast<uint8_t>(minVal + (NextPatrolRng() % span));
}

bool HasClosedDoorAt(Point pt)
{
	Object *obj = FindObjectAtPosition(pt, true);
	return obj != nullptr && obj->isDoor() && obj->_oSolidFlag;
}

bool IsDoorlessPatrolFloor(Point pt)
{
	if (!InDungeonBounds(pt))
		return false;
	if (IsTileSolid(pt))
		return false;
	if (HasClosedDoorAt(pt))
		return false;
	if (IsReliquaryTileExcludedFromPatrol(pt))
		return false;
	return true;
}

bool IsPatrolStepTileValid(const Monster &monster, Point pt)
{
	if (!IsDoorlessPatrolFloor(pt))
		return false;
	if (dPlayer[pt.x][pt.y] != 0 || dMonster[pt.x][pt.y] != 0)
		return false;
	return IsTileAccessible(monster, pt);
}

bool PlaceMonsterOnPatrolTile(Monster &monster, int monsterId, Point dest)
{
	if (!IsDoorlessPatrolFloor(dest))
		return false;
	if (dPlayer[dest.x][dest.y] != 0)
		return false;
	if (dMonster[dest.x][dest.y] != 0 && dMonster[dest.x][dest.y] != monsterId + 1)
		return false;

	M_ClearSquares(monster);
	monster.position.tile = dest;
	monster.position.future = dest;
	monster.position.old = dest;
	if (monster.lightId != NO_LIGHT)
		ChangeLightXY(monster.lightId, dest);
	dMonster[dest.x][dest.y] = static_cast<int16_t>(monsterId + 1);
	M_StartStand(monster, monster.direction);
	return true;
}

bool TryGreedyPatrolStep(Monster &monster, Point target, Point &outOldTile)
{
	const Point cur = monster.position.tile;
	if (cur == target)
		return false;

	constexpr std::array<Direction, 8> kAllDirs = {
		Direction::North,
		Direction::NorthEast,
		Direction::East,
		Direction::SouthEast,
		Direction::South,
		Direction::SouthWest,
		Direction::West,
		Direction::NorthWest,
	};

	const int curDist = PatrolChebyshev(cur, target);
	const int curManh = std::abs(cur.x - target.x) + std::abs(cur.y - target.y);

	Direction bestDir = Direction::NoDirection;
	int bestScore = INT_MAX;

	for (Direction dir : kAllDirs) {
		const Point next = cur + dir;
		if (!IsPatrolStepTileValid(monster, next))
			continue;
		const int nextDist = PatrolChebyshev(next, target);
		const int nextManh = std::abs(next.x - target.x) + std::abs(next.y - target.y);
		if (nextDist > curDist && nextManh >= curManh)
			continue;
		const int score = nextDist * 16 + nextManh;
		if (score < bestScore) {
			bestScore = score;
			bestDir = dir;
		}
	}

	if (bestDir == Direction::NoDirection)
		return false;

	outOldTile = cur;
	return Walk(monster, bestDir);
}

bool TryPathRecoveryPatrolStep(Monster &monster, Point target, Point &outOldTile)
{
	int8_t path[MaxPathLength];
	constexpr Direction kPlr2Monst[9] = {
		Direction::South,
		Direction::NorthEast,
		Direction::NorthWest,
		Direction::SouthEast,
		Direction::SouthWest,
		Direction::North,
		Direction::East,
		Direction::South,
		Direction::West,
	};

	const int steps = FindPath(
	    [&monster](Point position) { return IsPatrolStepTileValid(monster, position); },
	    monster.position.tile,
	    target,
	    path);
	if (steps <= 0 || path[0] < 1 || path[0] > 8)
		return false;

	const Direction dir = kPlr2Monst[path[0]];
	const Point next = monster.position.tile + dir;
	if (!IsPatrolStepTileValid(monster, next))
		return false;

	outOldTile = monster.position.tile;
	return Walk(monster, dir);
}

void AdvanceWaypoint(PatrolState &state, const PatrolRoute &route)
{
	if (route.waypointCount == 0)
		return;
	if (!state.reverseDir) {
		const uint8_t nextIdx = static_cast<uint8_t>((static_cast<size_t>(state.waypointIdx) + 1U) % route.waypointCount);
		if (nextIdx == 0)
			state.completedLaps++;
		state.waypointIdx = nextIdx;
	} else {
		if (state.waypointIdx == 0) {
			state.waypointIdx = static_cast<uint8_t>(route.waypointCount - 1U);
			state.completedLaps++;
		} else {
			state.waypointIdx--;
		}
	}
}

bool HasPatrolLineOfSightToAnyPlayer(const Monster &monster)
{
	for (size_t i = 0; i < Players.size(); ++i) {
		const Player &player = Players[i];
		if (!player.plractive || player.plrlevel != currlevel || (player._pHitPoints >> 6) <= 0 || player._pInvincible)
			continue;
		if (PatrolChebyshev(monster.position.tile, player.position.tile) > kPatrolSightRangeCheb)
			continue;
		if (LineClearMissile(monster.position.tile, player.position.tile))
			return true;
	}
	return false;
}

bool IsRectLoopWalkable(int x0, int y0, int w, int h)
{
	for (int x = x0; x <= x0 + w; ++x) {
		if (!IsDoorlessPatrolFloor({ x, y0 }) || !IsDoorlessPatrolFloor({ x, y0 + h }))
			return false;
	}
	for (int y = y0; y <= y0 + h; ++y) {
		if (!IsDoorlessPatrolFloor({ x0, y }) || !IsDoorlessPatrolFloor({ x0 + w, y }))
			return false;
	}
	return true;
}

} // namespace

void ResetReliquaryPatrols()
{
	gPatrolRoutes = {};
	gPatrolStates = {};
	gActivePatrolRouteCount = 0;
	gPatrolRngState = 0x52454C51U;
}

bool IsReliquaryTileExcludedFromPatrol(Point pt)
{
	if (InDungeonBounds(ViewPosition) && PatrolChebyshev(pt, ViewPosition) < kPatrolStairPortalExclusionCheb)
		return true;
	if (InDungeonBounds(ReliquaryReturnPortalPos) && PatrolChebyshev(pt, ReliquaryReturnPortalPos) < kPatrolStairPortalExclusionCheb)
		return true;
	for (int i = 0; i < numtrigs; ++i) {
		if (InDungeonBounds(trigs[i].position) && PatrolChebyshev(pt, trigs[i].position) < kPatrolStairPortalExclusionCheb)
			return true;
	}
	return false;
}

int PickDeterministicReliquaryAggroPlayer(Point origin)
{
	int bestId = -1;
	int bestDist = INT_MAX;

	for (size_t i = 0; i < Players.size(); ++i) {
		const Player &player = Players[i];
		if (!player.plractive || player.plrlevel != currlevel || (player._pHitPoints >> 6) <= 0 || player._pInvincible)
			continue;
		const int dist = PatrolChebyshev(origin, player.position.tile);
		if (dist < bestDist || (dist == bestDist && (bestId < 0 || static_cast<int>(i) < bestId))) {
			bestDist = dist;
			bestId = static_cast<int>(i);
		}
	}
	return bestId;
}

bool IsMonsterPatrolling(int monsterId)
{
	if (monsterId < 0 || static_cast<size_t>(monsterId) >= MaxMonsters)
		return false;
	return gPatrolStates[static_cast<size_t>(monsterId)].active;
}

size_t GetActiveReliquaryPatrolRouteCount()
{
	return gActivePatrolRouteCount;
}

void InitReliquaryPatrols(PatrolRouteSpan routes, uint32_t seed)
{
	ResetReliquaryPatrols();
	gPatrolRngState = (seed != 0U) ? seed : 0x52454C51U;

	if (routes.empty())
		return;

	// Validate & copy up to kMaxPatrolRoutes closed-loop routes.
	for (size_t r = 0; r < routes.size() && gActivePatrolRouteCount < kMaxPatrolRoutes; ++r) {
		const PatrolRoute &src = routes[r];
		if (src.waypointCount < 2 || src.waypointCount > kMaxPatrolWaypoints)
			continue;
		bool valid = true;
		for (size_t w = 0; w < src.waypointCount; ++w) {
			if (!IsDoorlessPatrolFloor(src.waypoints[w])) {
				valid = false;
				break;
			}
		}
		if (!valid)
			continue;
		gPatrolRoutes[gActivePatrolRouteCount++] = src;
	}

	if (gActivePatrolRouteCount == 0)
		return;

	// Collect eligible living non-minion, non-unique monsters on the floor.
	std::vector<int> candidates;
	candidates.reserve(ActiveMonsterCount);
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		const int mId = ActiveMonsters[i];
		if (mId < 0 || static_cast<size_t>(mId) >= MaxMonsters)
			continue;
		const Monster &m = Monsters[static_cast<size_t>(mId)];
		if (!CanMonsterPatrol(m))
			continue;
		candidates.push_back(mId);
	}

	auto patrolPriority = [](int mId) -> int {
		const _monster_id t = Monsters[static_cast<size_t>(mId)].type().type;
		if (t == MT_HOLOWONE || t == MT_UDEDBLRG)
			return 0;
		if (t == MT_PAINMSTR || t == MT_REDDTH)
			return 1;
		return 2;
	};
	std::stable_sort(candidates.begin(), candidates.end(), [&](int a, int b) {
		return patrolPriority(a) < patrolPriority(b);
	});

	size_t nextCandidate = 0;
	for (size_t r = 0; r < gActivePatrolRouteCount; ++r) {
		const size_t remaining = candidates.size() - nextCandidate;
		if (remaining < kMinPatrolSquadSize)
			break;

		const size_t desiredSize = (remaining >= kMaxPatrolSquadSize && (NextPatrolRng() & 1U) != 0U)
		    ? kMaxPatrolSquadSize
		    : kMinPatrolSquadSize;
		const PatrolRoute &route = gPatrolRoutes[r];
		const Point leaderStart = route.waypoints[0];

		// Pick trailing escort tiles adjacent to leaderStart that are valid doorless floor outside exclusion.
		constexpr std::array<Displacement, 8> kTrailOffsets = { {
		    { -1, 0 },
		    { 0, -1 },
		    { 1, 0 },
		    { 0, 1 },
		    { -1, -1 },
		    { 1, -1 },
		    { -1, 1 },
		    { 1, 1 },
		} };

		std::array<Point, kMaxPatrolSquadSize> spawnTiles {};
		spawnTiles[0] = leaderStart;
		size_t foundSpawns = 1;

		for (size_t s = 1; s < desiredSize; ++s) {
			const Point anchor = spawnTiles[s - 1];
			bool placed = false;
			for (const Displacement &off : kTrailOffsets) {
				const Point cand = anchor + off;
				if (!IsDoorlessPatrolFloor(cand))
					continue;
				bool dup = false;
				for (size_t k = 0; k < foundSpawns; ++k) {
					if (spawnTiles[k] == cand) {
						dup = true;
						break;
					}
				}
				if (dup)
					continue;
				if (dPlayer[cand.x][cand.y] != 0)
					continue;
				spawnTiles[foundSpawns++] = cand;
				placed = true;
				break;
			}
			if (!placed)
				break;
		}

		if (foundSpawns < kMinPatrolSquadSize)
			continue;

		size_t assigned = 0;
		for (size_t s = 0; s < foundSpawns && nextCandidate < candidates.size(); ++s) {
			const int mId = candidates[nextCandidate++];
			Monster &monster = Monsters[static_cast<size_t>(mId)];
			if (!PlaceMonsterOnPatrolTile(monster, mId, spawnTiles[s]))
				continue;

			PatrolState &st = gPatrolStates[static_cast<size_t>(mId)];
			st = {};
			st.routeId = static_cast<uint8_t>(r);
			st.squadId = static_cast<uint8_t>(r);
			st.waypointIdx = static_cast<uint8_t>(1U % route.waypointCount);
			st.isLeader = (assigned == 0);
			st.escortOrder = static_cast<uint8_t>(assigned);
			st.moveCooldownTicks = NextPatrolRange(kPatrolStepTicksMin, kPatrolStepTicksMax);
			st.pauseTicks = 0;
			st.pathRetryCooldownTicks = 0;
			st.savedCanOpenDoor = (monster.flags & MFLAG_CAN_OPEN_DOOR) != 0;
			monster.flags &= ~MFLAG_CAN_OPEN_DOOR;
			st.lastTile = monster.position.tile;
			st.active = true;
			assigned++;
		}
	}
}

void InitReliquaryFloorPatrols(uint32_t seed)
{
	std::vector<PatrolRoute> discovered;
	discovered.reserve(kMaxPatrolRoutes);

	// Scan for 1-3 spatially separated doorless closed rectangular loops on walkable floor.
	constexpr std::array<int, 3> kLoopSizes = { 6, 4, 3 };
	for (int size : kLoopSizes) {
		if (discovered.size() >= kMaxPatrolRoutes)
			break;
		for (int y = 18; y < MAXDUNY - 20 - size && discovered.size() < kMaxPatrolRoutes; y += 3) {
			for (int x = 18; x < MAXDUNX - 20 - size && discovered.size() < kMaxPatrolRoutes; x += 3) {
				if (!IsRectLoopWalkable(x, y, size, size))
					continue;
				const Point center { x + size / 2, y + size / 2 };
				bool tooClose = false;
				for (const PatrolRoute &existing : discovered) {
					if (PatrolChebyshev(center, existing.waypoints[0]) < 10) {
						tooClose = true;
						break;
					}
				}
				if (tooClose)
					continue;

				PatrolRoute route {};
				route.waypoints[0] = { x, y };
				route.waypoints[1] = { x + size, y };
				route.waypoints[2] = { x + size, y + size };
				route.waypoints[3] = { x, y + size };
				route.waypointCount = 4;
				discovered.push_back(route);
			}
		}
	}

	InitReliquaryPatrols(discovered, seed);
}

void NotifyReliquaryPatrolAggro(int monsterId, int preferredPlayerId)
{
	if (monsterId < 0 || static_cast<size_t>(monsterId) >= MaxMonsters)
		return;
	const PatrolState &triggerState = gPatrolStates[static_cast<size_t>(monsterId)];
	if (!triggerState.active)
		return;

	const uint8_t squadId = triggerState.squadId;
	const Point origin = Monsters[static_cast<size_t>(monsterId)].position.tile;
	int targetPlayerId = PickDeterministicReliquaryAggroPlayer(origin);
	if (targetPlayerId < 0 && preferredPlayerId >= 0 && static_cast<size_t>(preferredPlayerId) < Players.size()) {
		const Player &preferred = Players[static_cast<size_t>(preferredPlayerId)];
		if (preferred.plractive && (preferred._pHitPoints >> 6) > 0 && !preferred._pInvincible)
			targetPlayerId = preferredPlayerId;
	}

	for (size_t i = 0; i < MaxMonsters; ++i) {
		PatrolState &st = gPatrolStates[i];
		if (!st.active || st.squadId != squadId)
			continue;

		// One-way handoff: permanently clear patrol state and restore door-opening flag.
		st.active = false;
		Monster &m = Monsters[i];
		if (st.savedCanOpenDoor)
			m.flags |= MFLAG_CAN_OPEN_DOOR;

		if (m.hitPoints <= 0 || m.mode == MonsterMode::Death)
			continue;

		m.activeForTicks = UINT8_MAX;
		m.flags &= ~MFLAG_TARGETS_MONSTER;
		if (targetPlayerId >= 0) {
			m.enemy = static_cast<uint8_t>(targetPlayerId);
			m.enemyPosition = Players[static_cast<size_t>(targetPlayerId)].position.future;
			m.position.last = Players[static_cast<size_t>(targetPlayerId)].position.future;
		}
	}
}

void ProcessReliquaryPatrols()
{
	if (gActivePatrolRouteCount == 0)
		return;

	// Pass 1: LOS detection for every active patrolling member (no viewport culling).
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		const int mId = ActiveMonsters[i];
		if (!IsMonsterPatrolling(mId))
			continue;
		const Monster &m = Monsters[static_cast<size_t>(mId)];
		if (m.hitPoints <= 0 || m.mode == MonsterMode::Death) {
			NotifyReliquaryPatrolAggro(mId, -1);
			continue;
		}
		if (HasPatrolLineOfSightToAnyPlayer(m)) {
			NotifyReliquaryPatrolAggro(mId, -1);
		}
	}

	// Pass 2: Advance Leaders first, then Escorts in single-file order.
	for (uint8_t order = 0; order < kMaxPatrolSquadSize; ++order) {
		for (size_t i = 0; i < ActiveMonsterCount; ++i) {
			const int mId = ActiveMonsters[i];
			if (!IsMonsterPatrolling(mId))
				continue;
			PatrolState &st = gPatrolStates[static_cast<size_t>(mId)];
			if (st.escortOrder != order)
				continue;

			Monster &monster = Monsters[static_cast<size_t>(mId)];
			if (!CanMonsterPatrol(monster)) {
				st.active = false;
				continue;
			}
			// Keep door opening strictly suppressed while patrolling.
			monster.flags &= ~MFLAG_CAN_OPEN_DOOR;

			if (monster.mode != MonsterMode::Stand)
				continue;

			if (st.pauseTicks > 0) {
				st.pauseTicks--;
				continue;
			}
			if (st.pathRetryCooldownTicks > 0) {
				st.pathRetryCooldownTicks--;
			}
			if (st.moveCooldownTicks > 0) {
				st.moveCooldownTicks--;
				continue;
			}

			if (st.routeId >= gActivePatrolRouteCount) {
				st.active = false;
				continue;
			}
			const PatrolRoute &route = gPatrolRoutes[st.routeId];
			if (route.waypointCount == 0) {
				st.active = false;
				continue;
			}

			if (st.isLeader) {
				const Point target = route.waypoints[st.waypointIdx];
				if (monster.position.tile == target) {
					AdvanceWaypoint(st, route);
					st.pauseTicks = NextPatrolRange(kPatrolCornerPauseMin, kPatrolCornerPauseMax);
					st.stuckCount = 0;
					continue;
				}

				Point oldTile = monster.position.tile;
				if (TryGreedyPatrolStep(monster, target, oldTile)) {
					st.lastTile = oldTile;
					st.moveCooldownTicks = NextPatrolRange(kPatrolStepTicksMin, kPatrolStepTicksMax);
					st.stuckCount = 0;
					continue;
				}

				if (st.pathRetryCooldownTicks == 0) {
					st.pathRetryCooldownTicks = NextPatrolRange(kPatrolPathRetryMin, kPatrolPathRetryMax);
					if (TryPathRecoveryPatrolStep(monster, target, oldTile)) {
						st.lastTile = oldTile;
						st.moveCooldownTicks = NextPatrolRange(kPatrolStepTicksMin, kPatrolStepTicksMax);
						st.stuckCount = 0;
						continue;
					}
					st.stuckCount++;
					if (st.stuckCount >= 2) {
						if (route.waypointCount == 2)
							st.reverseDir = !st.reverseDir;
						AdvanceWaypoint(st, route);
						st.stuckCount = 0;
					}
				}
			} else {
				// Escort follows preceding squad member's lastTile in single file.
				Point followTarget { -1, -1 };
				for (size_t j = 0; j < ActiveMonsterCount; ++j) {
					const int otherId = ActiveMonsters[j];
					if (!IsMonsterPatrolling(otherId))
						continue;
					const PatrolState &otherSt = gPatrolStates[static_cast<size_t>(otherId)];
					if (otherSt.squadId == st.squadId && otherSt.escortOrder == st.escortOrder - 1) {
						followTarget = otherSt.lastTile;
						break;
					}
				}
				if (!InDungeonBounds(followTarget) || followTarget == monster.position.tile) {
					st.moveCooldownTicks = NextPatrolRange(kPatrolStepTicksMin, kPatrolStepTicksMax);
					continue;
				}

				Point oldTile = monster.position.tile;
				if (TryGreedyPatrolStep(monster, followTarget, oldTile)) {
					st.lastTile = oldTile;
					st.moveCooldownTicks = NextPatrolRange(kPatrolStepTicksMin, kPatrolStepTicksMax);
					st.stuckCount = 0;
				} else if (st.pathRetryCooldownTicks == 0) {
					st.pathRetryCooldownTicks = NextPatrolRange(kPatrolPathRetryMin, kPatrolPathRetryMax);
					if (TryPathRecoveryPatrolStep(monster, followTarget, oldTile)) {
						st.lastTile = oldTile;
						st.moveCooldownTicks = NextPatrolRange(kPatrolStepTicksMin, kPatrolStepTicksMax);
						st.stuckCount = 0;
					}
				}
			}
		}
	}
}

} // namespace devilution
