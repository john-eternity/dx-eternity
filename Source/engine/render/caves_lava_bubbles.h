/**
 * @file caves_lava_bubbles.h
 *
 * Caves (DTYPE_CAVES) 3D Boiling Lava Bubbles & 15-Tile Smooth Occluded Audio.
 */
#pragma once

#include "engine/point.hpp"
#include "engine/surface.hpp"

namespace devilution {

/**
 * @brief Resets the Caves lava bubble pool, deterministic visual RNG, and proximity audio state
 * when entering or leaving a level.
 */
void ResetCavesLavaBubbles();

/**
 * @brief Advances the 20 Hz Caves boiling lava bubble simulation and 15-tile occluded audio sync.
 * Called from GameLogic(). Uses strictly isolated cosmetic state (zero gameplay RNG).
 */
void UpdateCavesLavaBubblesSimulation();

/**
 * @brief Renders animated 3D boiling magma bubbles strictly onto live lava pixels (palette 1..31)
 * on Caves tiles.
 */
void DrawCavesLavaBubblesOnTile(const Surface &out, Point tilePosition, Point targetBufferPosition, int lightIndex);

} // namespace devilution
