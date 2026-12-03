/**
 * @file day_night.h
 *
 * Interface of the Tristram 24-minute Day & Night cycle, render-only Town lighting,
 * Purkinje cool-moonlit / warm-lantern dual-temperature palette grading, and weather
 * storm-overcast darkening.
 *
 * MULTIPLAYER DETERMINISM INVARIANT:
 * Uses strictly isolated client-side cosmetic clocks and PRNGs (cosmetic_rng.hpp).
 * Never calls the core gameplay LCG and never mutates dLight, dPreLight, Lights[],
 * dFlags, save files, network packets, or gameplay tables.
 */
#pragma once

#include <cstdint>

#include "engine/point.hpp"
#include "levels/gendung.h"

namespace devilution {

/**
 * @brief Resets single-player/LAN cosmetic time-of-day seed and dungeon duration
 * tracking when starting a new game session.
 */
void OnDayNightNewGame();

/**
 * @brief Tracks transitions between Town and dungeons at the start of LoadGameLevel()
 * so spending >= 60 seconds in dungeons advances single-player/LAN Town time naturally.
 */
void OnDayNightLevelEnter(bool firstflag, dungeon_type levelType);

/**
 * @brief Captures the freshly loaded Town base palette (town.pal) at the end of
 * LoadGameLevel() before PaletteFadeIn(), grades world colors [1..127], builds the
 * Town LightTables, and populates the render-only Town light map so Town fades in
 * directly at its current Day/Night + Weather state without a 1-frame daytime flash.
 */
void OnDayNightLevelReady();

/**
 * @brief Updates the 24-minute Town Day/Night clock, weather storm-overcast darkening,
 * dual-temperature Town palette & LightTables, and dynamic render-only Town lights
 * (players, portals, and subtle flickering hearths) once per rendered frame.
 */
void UpdateDayNightFrame();

/**
 * @brief Returns the render-only Town lighting shade [0..14] (< LightsMax) for a tile
 * when in Tristram (DTYPE_TOWN && !setlevel), or 0 when fully lit.
 */
int GetTownTileLight(Point tilePosition);

/**
 * @brief Returns the current effective ambient Town darkness shade [0..6] so weather
 * particles, river mist, and storm clouds can respond to Dusk and Night.
 */
int GetTownAmbientShade();

/**
 * @brief Returns the smooth [0.0, 1.0] night blend weight for the Tristram Day/Night
 * cycle (0.0 during full day or when day/night cycle is disabled, smoothly ramping across
 * dusk and dawn, 1.0 during night).
 */
float GetTownNightWeight();

/**
 * @brief Unified Town system_palette composer combining user Gamma, current Town
 * Day/Night + Storm Overcast grading, and active lightning flash boost while
 * protecting UI ramp [128..255] when panels/dialogs are open.
 */
void ComposeTownSystemPalette(uint8_t lightningStrength, bool protectUiPanels);

/**
 * @brief Live callback invoked when Graphics.dayNightCycle or Graphics.weatherEffects
 * is toggled in the Settings menu so Town lighting and palette refresh immediately.
 */
void OnDayNightOptionChanged();

} // namespace devilution
