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
#include "utils/stdcompat/string_view.hpp"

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

struct PartyHudSuppressionState {
	bool runGame = true;
	bool headlessMode = false;
	bool isMultiplayer = true;
	bool chrflag = false;
	bool questLogOpen = false;
	bool helpFlag = false;
	bool storeOpen = false;
	bool qtextFlag = false;
	bool menuActive = false;
	bool paused = false;
	bool spellSelectOpen = false;
	bool stashOpen = false;
	bool realmTradeOpen = false;
	bool chatLogOpen = false;
	bool uniqueInfoOpen = false;
	bool playerDead = false;
	bool hudVisible = true;
};

/**
 * @brief Resolves the class-colored UiFlags style for a teammate's name (8-bit fallback).
 */
UiFlags GetPartyHudClassColor(HeroClass heroClass);

/**
 * @brief Resolves the canonical true-color RGBA class name color for SDL2 rendering.
 * Matches the Eternity Lobby class palette across all dungeon biomes without 8-bit grey collapse.
 */
SDL_Color GetPartyHudClassRgba(HeroClass heroClass);

/**
 * @brief Resolves the canonical true-color RGBA HP bar fill color for the given tier.
 */
SDL_Color GetPartyHudHpFillRgba(PartyHpColorTier tier);

/**
 * @brief Resolves the canonical true-color RGBA floor location label color.
 */
SDL_Color GetPartyHudLocationRgba();

/**
 * @brief Pure predicate determining whether the SDL2 presentation-layer Party HUD must be suppressed
 * (inactive game, non-MP, or any left-covering panel / modal / NPC overlay is open).
 */
bool ShouldSuppressSdlPartyHud(const PartyHudSuppressionState &state);

/**
 * @brief Returns true when the SDL2 true-color presentation-layer path is active
 * (renderer != nullptr && !HeadlessMode), meaning the 8-bit DrawPartyHud blit must be skipped.
 */
bool IsSdlTrueColorPartyHudActive();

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
 * @brief Finds the palette index closest to the target RGB color while strictly excluding
 * animated palette-cycling slots [1..31] (only searches index 0 and [32..255]).
 */
uint8_t FindNearestNonCyclingPaletteIndex(
    const std::array<SDL_Color, 256> &palette,
    uint8_t r,
    uint8_t g,
    uint8_t b);

/**
 * @brief Resolves the smooth 2-segment true-color RGBA latency gradient for top-right ping:
 *   < 0ms     : neutral grey (180, 180, 180, 255)
 *   <= 40ms   : Rave Green   (57, 255, 20, 255)
 *   40..120ms : linear lerp  Rave Green -> Electric Yellow (255, 232, 24, 255)
 *   120..220ms: linear lerp  Electric Yellow -> Vivid Red  (255, 36, 36, 255)
 *   >= 220ms  : Vivid Red    (255, 36, 36, 255)
 */
SDL_Color GetPingLatencyRgba(int pingMs);

/**
 * @brief Loads an in-memory TTF byte buffer into the shared Exocet HUD font rasterizer (for tests/overrides).
 * Returns false if data is null/empty or invalid TTF.
 */
bool LoadExocetHudFontFromMemory(const uint8_t *ttfData, size_t ttfSize);

/**
 * @brief Clears the cached Exocet HUD font state (next draw will lazily attempt reload).
 */
void ResetExocetHudFontCache();

/**
 * @brief Returns true if the shared Exocet HUD font is currently loaded and ready.
 */
bool IsExocetHudFontLoaded();

/**
 * @brief Returns the computed lowercase 't' -> uppercase 'T' scale factor for the loaded Exocet HUD font.
 */
float GetExocetLowercaseTScale();

/**
 * @brief Rasterizes a single UTF-8 line using the loaded Exocet TTF font with anti-aliased
 * stb_truetype coverage and a 1px dark drop shadow at (+shadowOffset, +shadowOffset).
 * Returns false (leaving fallback to GameFont12) if the font is not loaded, UTF-8 is invalid,
 * or any non-space codepoint has no glyph in the font (stbtt_FindGlyphIndex == 0).
 */
bool RasterizeExocetLineRgba(
    std::vector<uint8_t> &rgbaPixels,
    int atlasW,
    int atlasH,
    int dstX,
    int dstY,
    string_view text,
    float pixelHeight,
    SDL_Color fgColor,
    int shadowOffset = 1);

/**
 * @brief Measures a single UTF-8 line rendered by the loaded Exocet TTF font.
 * Returns false if the font is not loaded or any non-space codepoint is missing.
 */
bool MeasureExocetLine(string_view text, float pixelHeight, int &outWidth, int &outHeight);

/**
 * @brief Collects up to MAX_PLRS - 1 active remote teammates in deterministic slot order.
 * Returns empty when not in multiplayer (!gbIsMultiplayer).
 */
std::vector<PartyHudEntry> CollectPartyHudEntries();

/**
 * @brief Returns whether the multiplayer Party HUD overlay is currently visible.
 */
bool IsPartyHudVisible();

/**
 * @brief Sets whether the multiplayer Party HUD overlay is visible.
 */
void SetPartyHudVisible(bool visible);

/**
 * @brief Toggles the multiplayer Party HUD overlay visibility.
 */
void TogglePartyHudVisible();

/**
 * @brief Renders the click-through multiplayer Party HUD onto the 8-bit software Surface.
 * Safe no-op in Single Player, when hidden, when HeadlessMode is true, or when SDL2 true-color HUD is active.
 */
void DrawPartyHud(const Surface &out);

/**
 * @brief Returns true when the SDL2 true-color presentation-layer ping overlay is active,
 * meaning the 8-bit software DrawRealmPing blit must be skipped.
 */
bool IsSdlTrueColorPingHudActive();

/**
 * @brief Software / non-SDL2 fallback renderer for the top-right Closed Realm ping text.
 * Maps GetPingLatencyRgba() via orig_palette strictly excluding cycling indices [1..31].
 */
void DrawPingHudSoftware(const Surface &out);

#ifndef USE_SDL1
/**
 * @brief Renders the click-through multiplayer Party HUD in true-color RGBA on the SDL2 presentation layer.
 * Called strictly after SDL_RenderCopy(renderer, texture, ...) and before SDL_RenderPresent(renderer).
 */
void DrawPartyHudSdl(SDL_Renderer *targetRenderer);

/**
 * @brief Renders the top-right Closed Realm ping in true-color RGBA on the SDL2 presentation layer.
 * Called strictly alongside DrawPartyHudSdl() and before RenderRealmTransitionFadeOutOverlay().
 */
void DrawPingHudSdl(SDL_Renderer *targetRenderer);
#endif

/**
 * @brief Destroys any cached SDL2 Party HUD textures (call on renderer teardown or device/target reset).
 */
void ShutdownPartyHudSdl();

/**
 * @brief Destroys any cached SDL2 Ping HUD textures (call on renderer teardown or device/target reset).
 */
void ShutdownPingHudSdl();

} // namespace devilution
