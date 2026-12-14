/**
 * @file ground_fog.h
 *
 * 3D Isometric Volumetric Ground Fog & Interactive Entity Dispersion.
 */
#pragma once

#include "engine/point.hpp"
#include "engine/surface.hpp"

namespace devilution {

/**
 * @brief Returns whether dungeon ground fog is enabled at runtime (currently hard-disabled).
 */
bool IsGroundFogEnabled();

/**
 * @brief Resets the interactive fog density, spatial room/torch pooling targets,
 * wall-feather corner weights, and per-floor spawn roll when entering a level.
 */
void ResetGroundFogLevel();

/**
 * @brief Advances the 20 Hz fog dispersion simulation (sub-tile player/monster/missile
 * displacement, dynamic door/breakable passability refresh, and density recovery).
 * Called from GameLogic(). Uses strictly isolated cosmetic state (zero gameplay RNG).
 */
void UpdateGroundFogSimulation();

/**
 * @brief Advances the pause-safe visual fog clock and double-buffered noise sheets
 * once per rendered frame prior to DrawFloor(), preventing mid-frame slice tearing
 * and freezing fog drift while the Single Player ESC menu is active.
 */
void UpdateGroundFogFrame();

/**
 * @brief Pass 1: Renders the 3D isometric volumetric ground-hugging fog/smoke blanket onto a
 * passable floor diamond (64x32), with true 0%-at-wall feathering, back-wall base loft,
 * internal self-shaded vapor tiers, and scanline-continuous entity wake swirl.
 * Called in DrawCell() right after floor microtiles mt[0..1] and before upper wall/arch
 * microtiles mt[2..15] so walls, pillars, and objects naturally occlude the fog.
 */
void DrawGroundFogTileBase(const Surface &out, Point tilePosition, Point targetBufferPosition, int lightIndex);

/**
 * @brief Pass 2: Renders soft elliptical ankle-high volumetric fog wisps over the lower boots/bases
 * of standing players, monsters, corpses, and floor objects on a foggy tile so they appear nestled
 * inside the 3D mist volume rather than pasted on top of it.
 */
void DrawGroundFogEntitySubmersion(const Surface &out, Point tilePosition, Point targetBufferPosition, int lightIndex, Displacement spriteOffset = {});

} // namespace devilution
