/**
 * @file party_hud.hpp
 *
 * Click-through top-left multiplayer Party HUD overlay (read-only).
 */
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <SDL.h>

#include "DiabloUI/ui_flags.hpp"
#include "engine/surface.hpp"
#include "player.h"

namespace devilution {

enum class PartyHpColorTier : uint8_t {
	Dead,
	Low,    // <= 25%
	Medium, // > 25% and <= 50%
	High,   // > 50%
};

struct PartyHpBarState {
	int currentHp = 0;
	int maxHp = 0;
	float ratio = 0.0F;
	int fillPixels = 0;
	bool isDead = false;
	PartyHpColorTier colorTier = PartyHpColorTier::Dead;
};

struct PartyHudEntry {
	size_t playerSlot = 0;
	std::string name;
	HeroClass heroClass = HeroClass::Warrior;
	UiFlags nameColor = UiFlags::ColorWhitegold;
	PartyHpBarState hp;
	std::string location;
};

inline constexpr int kPartyHudLeftMargin = 8;
inline constexpr int kPartyHudTopMargin = 8;
inline constexpr int kPartyHudHpBarWidth = 96;
inline constexpr int kPartyHudHpBarHeight = 5;
inline constexpr int kPartyHudRowStride = 38;
inline constexpr int kPartyHudAutomapGap = 10;

/**
 * @brief Formats a teammate's floor location string (plus " (Dead)" suffix if dead).
 */
std::string FormatPartyHudLocation(uint8_t plrlevel, bool isDead);

/**
 * @brief Computes clamped HP ratio, pixel fill width, dead state, and color tier.
 */
PartyHpBarState ComputePartyHpBarState(int rawHitPoints, int rawMaxHp, PLR_MODE mode, int innerBarWidth);

/**
 * @brief Resolves the class-colored UiFlags style for a teammate's name.
 */
UiFlags GetPartyHudClassColor(HeroClass heroClass);

/**
 * @brief Computes the starting Y coordinate for the Party HUD based on automap header state.
 */
int ComputePartyHudStartY(bool automapActive, bool isMultiplayer, bool hasGameNameLine, bool isSetLevel, bool hasDevBuildTag);

/**
 * @brief Finds the palette index in [minIndex, maxIndex] closest to the target RGB color.
 */
uint8_t FindNearestPaletteIndex(
    const std::array<SDL_Color, 256> &palette,
    uint8_t r,
    uint8_t g,
    uint8_t b,
    int minIndex = 1,
    int maxIndex = 254);

/**
 * @brief Collects up to MAX_PLRS - 1 active remote teammates in deterministic slot order.
 * Returns empty when not in multiplayer (!gbIsMultiplayer).
 */
std::vector<PartyHudEntry> CollectPartyHudEntries();

/**
 * @brief Renders the click-through multiplayer Party HUD onto the target Surface.
 * Safe no-op in Single Player or when HeadlessMode is true.
 */
void DrawPartyHud(const Surface &out);

} // namespace devilution
