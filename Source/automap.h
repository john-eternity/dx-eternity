/**
 * @file automap.h
 *
 * Interface of the in-game map overlay.
 */
#pragma once

#include <cstdint>

#include "engine.h"
#include "engine/displacement.hpp"
#include "engine/point.hpp"
#include "levels/gendung.h"
#include "utils/attributes.h"

namespace devilution {

constexpr int kMinAutomapOpacityPercent = 20;
constexpr int kMaxAutomapOpacityPercent = 100;
constexpr int kAutomapOpacityStepPercent = 10;

enum MapExplorationType : uint8_t {
	/** unexplored map tile */
	MAP_EXP_NONE,
	/** map tile explored in vanilla - compatibility reasons */
	MAP_EXP_OLD,
	/** map explored by a shrine */
	MAP_EXP_SHRINE,
	/** map tile explored by someone else in multiplayer */
	MAP_EXP_OTHERS,
	/** map tile explored by current player */
	MAP_EXP_SELF,
};

/** Specifies whether the automap is enabled. */
extern DVL_API_FOR_TEST bool AutomapActive;
/** Tracks the explored areas of the map. */
extern uint8_t AutomapView[DMAXX][DMAXY];
/** Specifies the scale of the automap. */
extern DVL_API_FOR_TEST int AutoMapScale;
extern DVL_API_FOR_TEST Displacement AutomapOffset;

inline int AmLine(int x)
{
	assert(x >= 4 && x <= 64);
	assert((x & (x - 1)) == 0);
	return AutoMapScale * x / 100;
}

/**
 * @brief Clamps and snaps an automap opacity percentage to [20, 100] in 10% steps.
 */
int ClampAutomapOpacityPercent(int pct);

/**
 * @brief Returns the active automap opacity percentage in [20, 100] (10% steps).
 */
int GetAutomapOpacityPercent();

/**
 * @brief Sets the automap opacity percentage (clamped to [20, 100], snapped to 10% steps).
 */
int SetAutomapOpacityPercent(int pct);

/**
 * @brief Adjusts the automap opacity by +10% (wheelY > 0) or -10% (wheelY < 0), clamped to [20, 100].
 */
int AdjustAutomapOpacityByWheel(int wheelY);

/**
 * @brief Returns true when an SDL_MOUSEWHEEL event should adjust automap opacity (Shift+Scroll without Ctrl or consuming UI).
 */
bool ShouldAdjustAutomapOpacityOnWheel(bool automapActive, bool modalOrMenuConsumingWheel, bool shiftHeld, bool ctrlHeld);

/**
 * @brief Draws an automap NE line segment using the active automap opacity (opaque fast path at 100%, palette-blend LUT below 100%).
 */
void DrawAutomapLineNEWithOpacity(const Surface &out, Point from, int height, uint8_t colorIndex);

/**
 * @brief Initializes the automap.
 */
void InitAutomapOnce();

/**
 * @brief Loads the mapping between tile IDs and automap shapes.
 */
void InitAutomap();

/**
 * @brief Displays the automap.
 */
void StartAutomap();

/**
 * @brief Scrolls the automap upwards.
 */
void AutomapUp();

/**
 * @brief Scrolls the automap downwards.
 */
void AutomapDown();

/**
 * @brief Scrolls the automap leftwards.
 */
void AutomapLeft();

/**
 * @brief Scrolls the automap rightwards.
 */
void AutomapRight();

/**
 * @brief Increases the zoom level of the automap.
 */
void AutomapZoomIn();

/**
 * @brief Decreases the zoom level of the automap.
 */
void AutomapZoomOut();

/**
 * @brief Renders the automap to the given buffer.
 */
void DrawAutomap(const Surface &out);

/**
 * @brief Updates automap explorer at point if value is higher than existing.
 */
void UpdateAutomapExplorer(Point map, MapExplorationType explorer);

/**
 * @brief Marks the given coordinate as within view on the automap.
 */
void SetAutomapView(Point tile, MapExplorationType explorer);

/**
 * @brief Resets the zoom level of the automap.
 */
void AutomapZoomReset();

} // namespace devilution
