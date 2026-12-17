/**
 * @file reliquary_wfc.h
 *
 * Phase 2B Structured Set-Piece + 3-Mega-Tile-Stride Coarse WFC generator
 * for The Sealed Horadric Reliquary (levels 17-18) inside the unmodified 40x40
 * Cathedral mega-tile grid (112x112 world-tile grid).
 *
 * Architecture:
 *  - 13x13 coarse WFC chunks at 3-mega-tile stride (13 * 3 + 1 = 40 exact):
 *    each chunk owns a 2x2 mega-tile interior separated by explicit 1-mega-tile
 *    seam walls (S_SOLID=#, S_OPEN=., S_GRATE==, set-piece doors=+).
 *  - Pre-stamps and furnishes all 4 hand-authored set pieces (Horadric Scriptorium,
 *    Penitent Stockade, Arch-Warden Sanctum, Sealed Reliquary Gallery) plus
 *    Entrance Vestibule and L1 Guarded Stairwell.
 *  - All sidecar state is transient, rebuilt deterministically from glSeedTbl[currlevel]
 *    on every Reliquary level load, and cleared on non-Reliquary loads (zero struct,
 *    save-format, packet, objdat, or Guard-table modifications).
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "effects.h"
#include "engine/point.hpp"
#include "levels/gendung.h"
#include "levels/reliquary_patrol.h"
#include "objdat.h"
#include "textdat.h"

namespace devilution {

enum class HeroClass : uint8_t;

constexpr size_t kMaxReliquaryVaults = 12;
constexpr size_t kMaxReliquaryProps = 128;
constexpr int kReliquaryChunkGridW = 13;
constexpr int kReliquaryChunkGridH = 13;
constexpr int kReliquaryChunkStride = 3;
constexpr int kReliquaryWfcModuleCount = 23;
constexpr uint32_t kReliquaryWfcMaxRetries = 8;

enum class ReliquaryPropCategory : uint8_t {
	Bookcase = 0,
	Lectern = 1,
	Torture = 2,
	Altar = 3,
	MagicCircle = 4,
	Brazier = 5,
	Torch = 6,
	VaultContainer = 7,
	Journal = 8,
	Lever = 9,
	Corpse = 10,
};

struct ReliquaryPropPlacement {
	_object_id objId = OBJ_NULL;
	Point worldTile { -1, -1 };
	ReliquaryPropCategory category = ReliquaryPropCategory::VaultContainer;
	bool isSetPiece = true;
};

struct ReliquaryPropSpan {
	const ReliquaryPropPlacement *data = nullptr;
	size_t count = 0;

	constexpr ReliquaryPropSpan() = default;
	constexpr ReliquaryPropSpan(const ReliquaryPropPlacement *ptr, size_t n)
	    : data(ptr)
	    , count(n)
	{
	}

	[[nodiscard]] constexpr size_t size() const { return count; }
	[[nodiscard]] constexpr bool empty() const { return count == 0 || data == nullptr; }
	[[nodiscard]] constexpr const ReliquaryPropPlacement &operator[](size_t i) const { return data[i]; }
};

struct ReliquaryVaultAnchor {
	Point doorTile { -1, -1 };
	Point interiorTile { -1, -1 };
	Point boundsMin { -1, -1 };
	Point boundsMax { -1, -1 };
	bool hasGrate = false;
	bool isGalleryAlcove = false;
};

struct ReliquarySanctumAnchor {
	bool valid = false;
	Point bossSpawnTile { -1, -1 };
	Point boundsMin { -1, -1 };
	Point boundsMax { -1, -1 };
};

struct ReliquaryJournalAnchor {
	bool valid = false;
	Point worldTile { -1, -1 };
	Point scriptoriumBoundsMin { -1, -1 };
	Point scriptoriumBoundsMax { -1, -1 };
};

struct ReliquaryAstralPitAnchor {
	bool valid = false;
	bool unlocked = false;
	Point leverTile { -1, -1 };
	Point pitDoorTile { -1, -1 };
	Point havenDoorTile { -1, -1 };
	Point pitDoorMega { -1, -1 };
	Point havenDoorMega { -1, -1 };
	Point guardianSpawnTile { -1, -1 };
	Point magicCircleTile { -1, -1 };
	Point alcoveBoundsMin { -1, -1 };
	Point alcoveBoundsMax { -1, -1 };
	Point entryTunnelBoundsMin { -1, -1 };
	Point entryTunnelBoundsMax { -1, -1 };
	Point pitBoundsMin { -1, -1 };
	Point pitBoundsMax { -1, -1 };
	Point exitTunnelBoundsMin { -1, -1 };
	Point exitTunnelBoundsMax { -1, -1 };
	Point havenBoundsMin { -1, -1 };
	Point havenBoundsMax { -1, -1 };
	Point totalBoundsMin { -1, -1 };
	Point totalBoundsMax { -1, -1 };
};

struct ReliquaryGenStats {
	uint32_t retries = 0;
	bool usedFallback = false;
	uint64_t layoutDigest = 0;
	size_t vaultCount = 0;
	size_t galleryAlcoveCount = 0;
	size_t patrolRouteCount = 0;
	size_t playableMegaTiles = 0;
	size_t lockedSetPieceMegaTiles = 0;
	size_t solidMasonryMegaTiles = 0;
	size_t grateMegaTiles = 0;
	size_t playableWorldTiles = 0;
	size_t microNoiseViolations = 0;
	size_t maxFeaturelessOpenSquare = 0;
	size_t setPiecePropCount = 0;
	size_t ambientPropCount = 0;
};

extern DVL_API_FOR_TEST std::array<ReliquaryVaultAnchor, kMaxReliquaryVaults> gReliquaryVaults;
extern DVL_API_FOR_TEST size_t gReliquaryVaultCount;
extern DVL_API_FOR_TEST ReliquarySanctumAnchor gReliquarySanctumAnchor;
extern DVL_API_FOR_TEST ReliquaryJournalAnchor gReliquaryJournalAnchor;
extern DVL_API_FOR_TEST ReliquaryAstralPitAnchor gReliquaryAstralPitAnchor;
extern DVL_API_FOR_TEST std::array<PatrolRoute, kMaxPatrolRoutes> gReliquaryPatrolRoutes;
extern DVL_API_FOR_TEST size_t gReliquaryPatrolRouteCount;
extern DVL_API_FOR_TEST std::array<ReliquaryPropPlacement, kMaxReliquaryProps> gReliquaryProps;
extern DVL_API_FOR_TEST size_t gReliquaryPropCount;
extern DVL_API_FOR_TEST ReliquaryGenStats gReliquaryGenStats;

/** Clears all transient Reliquary Phase 2 WFC sidecars (called on every level load). */
void ResetReliquaryWfcState();

/**
 * @brief Generates a Reliquary floor (L1 currlevel==17 or L2 currlevel==18) into
 * dungeon[DMAXX][DMAXY] and pdungeon[DMAXX][DMAXY] using Stage 1 pre-stamped
 * hand-authored set pieces, Stage 2 13x13 (3-stride) pure-integer MRV WFC with
 * explicit seam materialization, and Stage 3 BFS/airtightness/anti-cavern verification.
 */
void GenerateReliquaryLevel(uint32_t seed, lvl_entry entry);

/** Returns a span over the deterministic closed-loop PatrolRoutes emitted for this floor. */
PatrolRouteSpan GetReliquaryWfcPatrolRoutes();

/** Returns a span over the deterministic set-piece + ambient prop placements for this floor. */
ReliquaryPropSpan GetReliquaryPropPlacements();

/** Returns the deterministic L2 Arch-Warden Sanctum boss anchor (valid on currlevel == 18). */
inline const ReliquarySanctumAnchor &GetReliquarySanctumAnchor()
{
	return gReliquarySanctumAnchor;
}

/** Returns the deterministic L1 Horadric Scriptorium Narrator Journal anchor (valid on currlevel == 17). */
inline const ReliquaryJournalAnchor &GetReliquaryJournalAnchor()
{
	return gReliquaryJournalAnchor;
}

/** Returns the deterministic L2 Astral Binding Pit & Protected Haven anchor (valid on currlevel == 18). */
inline const ReliquaryAstralPitAnchor &GetReliquaryAstralPitAnchor()
{
	return gReliquaryAstralPitAnchor;
}

/** Marks the L2 Astral Binding Pit sealed tunnel unlocked/locked and invalidates the reachability cache. */
void SetReliquaryAstralPitUnlocked(bool unlocked);

/** Returns true if worldTile lies inside the L2 Entry Tunnel, Astral Binding Pit, Exit Tunnel, or Protected Haven. */
bool IsReliquaryAstralPitOrHavenTile(Point worldTile);

/** Returns true if worldTile lies inside the L2 Protected Haven vault interior. */
bool IsReliquaryProtectedHavenTile(Point worldTile);

/** Resolves the Sound 07 SFX ID for the L1 Horadric Scriptorium Narrator Journal by player class (Monk = SFX_NONE). */
_sfx_id ResolveReliquaryJournalSfx(HeroClass heroClass);

/** Resolves the trimmed journal speech ID by player class (Rogue/Bard/Slayer starts at "It seems that..."). */
_speech_id ResolveReliquaryJournalSpeechId(HeroClass heroClass);

/** Returns the exact edited audio duration in ms (31s Warrior, 33s Rogue/Bard/Slayer/Monk, 38s Sorcerer). */
uint32_t GetReliquaryJournalTargetDurationMs(HeroClass heroClass);

/**
 * @brief Returns true if random Cathedral barrels/sarcophagi/wall traps must not spawn on
 * this world tile (protects doorless patrol cloisters, set pieces, vault doorways/interiors,
 * entrance vestibule decompression hall, and the L2 Inner Sanctum boss arena).
 */
bool IsReliquaryClutterForbiddenTile(Point worldTile);

/**
 * @brief Returns true if worldTile lies inside any sealed Reliquary vault or Gallery alcove
 * behind a closed door (used to keep roaming uniques out of sealed vaults/alcoves).
 */
bool IsReliquaryVaultInteriorTile(Point worldTile);

/**
 * @brief Returns true if worldTile is walkably reachable from the floor entrance
 * (ReliquaryReturnPortalPos on L1, L2 Stairs-Up walkable landing on L2) via open floors
 * and openable doors without crossing solid walls, iron grates, or perimeter wall voids.
 */
bool IsReliquaryTileReachableFromEntrance(Point worldTile);

/**
 * @brief Returns true if the given object_graphic_id is explicitly preloaded by
 * InitObjectGFX() on Reliquary floors (17-18) so set-piece & ambient props never render null.
 */
bool IsObjectGraphicPreloadedForReliquary(object_graphic_id gfxId);

/** Spawns all authored Reliquary set-piece and curated ambient wing props (implemented in objects.cpp). */
void SpawnReliquarySetPieceObjects();

/** Stamps 2 fallen level-native L2 monster corpses inside the Astral Binding Pit after InitCorpses() (implemented in monster.cpp). */
void StampReliquaryAstralPitCorpses();

/** Cathedral mega-tile classification helpers (shared by generator & tests). */
bool IsCathedralWalkableMegaTile(uint8_t tileId);
bool IsCathedralGrateMegaTile(uint8_t tileId);
bool IsCathedralDoorMegaTile(uint8_t tileId);
bool IsCathedralSolidMasonryMegaTile(uint8_t tileId);

/** Internal Cathedral l1.til pipeline bridges implemented in drlg_l1.cpp. */
uint8_t GetCathedralBaseTileType(uint8_t tileId);
void ReliquaryBuildBaseWallsFromMask();
void ReliquaryApplyCathedralPolish();

/** Renders a clean 40x40 enriched ASCII floorplan showing walls, grates, doors, pillars, patrol loops, and props. */
std::string FormatReliquaryAsciiFloorplan();

} // namespace devilution
