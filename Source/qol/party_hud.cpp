/**
 * @file party_hud.cpp
 *
 * Click-through top-left multiplayer Party HUD overlay (read-only).
 */
#include "qol/party_hud.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include <fmt/format.h>

#include "automap.h"
#include "diablo.h"
#include "engine/assets.hpp"
#include "engine/palette.h"
#include "engine/render/text_render.hpp"
#include "levels/gendung.h"
#include "multi.h"
#include "net/realm_client.h"
#include "plrmsg.h"

namespace devilution {
namespace {

constexpr int kAutomapLineStep = 15;
constexpr int kDevBuildTagBottomY = 67; // DrawDevBuildTag draws at y = 52 (~15px line height)
constexpr int kHpBarBorderThickness = 1;
constexpr int kHpBarInnerWidth = kPartyHudHpBarWidth - 2 * kHpBarBorderThickness;
constexpr int kHpBarOffsetY = 13;
constexpr int kLocationOffsetY = kHpBarOffsetY + kPartyHudHpBarHeight + 2;
constexpr int kTextLineHeight = 14;
constexpr int kTextMaxWidth = 180;

void DrawClampedFilledRect(const Surface &out, int x, int y, int width, int height, uint8_t color)
{
	if (width <= 0 || height <= 0 || out.w() <= 0 || out.h() <= 0)
		return;

	const int x0 = std::max(0, x);
	const int y0 = std::max(0, y);
	const int x1 = std::min(out.w(), x + width);
	const int y1 = std::min(out.h(), y + height);
	if (x0 >= x1 || y0 >= y1)
		return;

	for (int py = y0; py < y1; ++py) {
		for (int px = x0; px < x1; ++px) {
			out.SetPixel({ px, py }, color);
		}
	}
}

void DrawClampedRectBorder(const Surface &out, int x, int y, int width, int height, uint8_t color)
{
	if (width <= 0 || height <= 0)
		return;

	DrawClampedFilledRect(out, x, y, width, 1, color);
	if (height > 1)
		DrawClampedFilledRect(out, x, y + height - 1, width, 1, color);
	if (height > 2) {
		DrawClampedFilledRect(out, x, y + 1, 1, height - 2, color);
		if (width > 1)
			DrawClampedFilledRect(out, x + width - 1, y + 1, 1, height - 2, color);
	}
}

bool ArePartyHudFontsAvailable()
{
	// Guard asset-less unit test runs where MPQ archives are not mounted.
	if (!FindAsset("fonts\\white.trn").ok())
		return false;
	return FindAsset("fonts\\12-00.clx").ok() || FindAsset("fonts\\12-00.pcx").ok();
}

void DrawShadowedText(const Surface &out, string_view text, int x, int y, UiFlags colorFlags)
{
	if (text.empty() || x >= out.w() || y >= out.h())
		return;

	const int availWidth = std::min(kTextMaxWidth, out.w() - x);
	const int availHeight = std::min(kTextLineHeight, out.h() - y);
	if (availWidth <= 0 || availHeight <= 0)
		return;

	if (x + 1 < out.w() && y + 1 < out.h()) {
		const int shadowW = std::min(kTextMaxWidth, out.w() - (x + 1));
		const int shadowH = std::min(kTextLineHeight, out.h() - (y + 1));
		if (shadowW > 0 && shadowH > 0) {
			DrawString(out, text, { { x + 1, y + 1 }, { shadowW, shadowH } }, UiFlags::ColorBlack);
		}
	}

	DrawString(out, text, { { x, y }, { availWidth, availHeight } }, colorFlags);
}

uint8_t ResolveHpFillPaletteIndex(const std::array<SDL_Color, 256> &palette, PartyHpColorTier tier)
{
	switch (tier) {
	case PartyHpColorTier::High:
		return FindNearestPaletteIndex(palette, 52, 216, 68);
	case PartyHpColorTier::Medium:
		return FindNearestPaletteIndex(palette, 236, 184, 36);
	case PartyHpColorTier::Low:
		return FindNearestPaletteIndex(palette, 220, 44, 44);
	case PartyHpColorTier::Dead:
	default:
		return FindNearestPaletteIndex(palette, 32, 24, 24, 0, 255);
	}
}

} // namespace

std::string FormatPartyHudLocation(uint8_t plrlevel, bool isDead)
{
	std::string label;
	if (plrlevel == 0) {
		label = "Town";
	} else if (plrlevel >= 1 && plrlevel <= 4) {
		label = fmt::format("Cathedral {:d}", plrlevel);
	} else if (plrlevel >= 5 && plrlevel <= 8) {
		label = fmt::format("Catacombs {:d}", plrlevel);
	} else if (plrlevel >= 9 && plrlevel <= 12) {
		label = fmt::format("Caves {:d}", plrlevel);
	} else if (plrlevel >= 13 && plrlevel <= 16) {
		label = fmt::format("Hell {:d}", plrlevel);
	} else if (plrlevel >= 17 && plrlevel <= 19) {
		label = fmt::format("Nest {:d}", plrlevel - 16);
	} else if (plrlevel == 20) {
		label = "Defiler's Lair";
	} else if (plrlevel >= 21 && plrlevel <= 24) {
		label = fmt::format("Crypt {:d}", plrlevel - 20);
	} else {
		label = fmt::format("Level {:d}", plrlevel);
	}

	if (isDead) {
		label.append(" (Dead)");
	}
	return label;
}

PartyHpBarState ComputePartyHpBarState(int rawHitPoints, int rawMaxHp, PLR_MODE mode, int innerBarWidth)
{
	PartyHpBarState state;
	const int curHp = rawHitPoints >> 6;
	const int maxHp = rawMaxHp >> 6;
	const int clampedWidth = std::max(0, innerBarWidth);

	state.currentHp = std::max(0, curHp);
	state.maxHp = std::max(0, maxHp);
	state.isDead = (curHp <= 0) || (mode == PM_DEATH);

	if (state.isDead || state.maxHp <= 0) {
		state.ratio = 0.0F;
		state.fillPixels = 0;
		state.colorTier = PartyHpColorTier::Dead;
		return state;
	}

	const int clampedHp = std::clamp(curHp, 0, state.maxHp);
	state.currentHp = clampedHp;
	state.ratio = static_cast<float>(clampedHp) / static_cast<float>(state.maxHp);

	int fillPx = static_cast<int>(std::lround(state.ratio * static_cast<float>(clampedWidth)));
	fillPx = std::clamp(fillPx, 0, clampedWidth);
	if (clampedHp > 0 && fillPx == 0 && clampedWidth > 0) {
		fillPx = 1;
	}
	state.fillPixels = fillPx;

	if (state.ratio > 0.50F) {
		state.colorTier = PartyHpColorTier::High;
	} else if (state.ratio > 0.25F) {
		state.colorTier = PartyHpColorTier::Medium;
	} else {
		state.colorTier = PartyHpColorTier::Low;
	}

	return state;
}

UiFlags GetPartyHudClassColor(HeroClass heroClass)
{
	return GetPlayerClassNameColor(heroClass);
}

int ComputePartyHudStartY(bool automapActive, bool isMultiplayer, bool hasGameNameLine, bool isSetLevel, bool hasDevBuildTag)
{
	if (!automapActive) {
		return hasDevBuildTag ? (kDevBuildTagBottomY + kPartyHudAutomapGap) : kPartyHudTopMargin;
	}

	int lineCount = 0;
	if (isMultiplayer) {
		if (hasGameNameLine)
			lineCount++;
		lineCount++; // Public Game / Password / Offline Game
	}

	if (isSetLevel) {
		lineCount++;
	} else {
		lineCount += 2; // Level line + Difficulty/Speed line
	}

	int headerBottomY = kPartyHudTopMargin + lineCount * kAutomapLineStep;
	if (hasDevBuildTag) {
		headerBottomY = std::max(headerBottomY, kDevBuildTagBottomY);
	}

	return headerBottomY + kPartyHudAutomapGap;
}

uint8_t FindNearestPaletteIndex(
    const std::array<SDL_Color, 256> &palette,
    uint8_t r,
    uint8_t g,
    uint8_t b,
    int minIndex,
    int maxIndex)
{
	const int lo = std::clamp(minIndex, 0, 255);
	const int hi = std::clamp(maxIndex, lo, 255);

	uint8_t bestIdx = static_cast<uint8_t>(lo);
	uint32_t bestDist = std::numeric_limits<uint32_t>::max();

	for (int idx = lo; idx <= hi; ++idx) {
		const SDL_Color &c = palette[static_cast<size_t>(idx)];
		const int dr = static_cast<int>(c.r) - static_cast<int>(r);
		const int dg = static_cast<int>(c.g) - static_cast<int>(g);
		const int db = static_cast<int>(c.b) - static_cast<int>(b);
		const uint32_t dist = static_cast<uint32_t>(2 * dr * dr + 4 * dg * dg + 3 * db * db);
		if (dist < bestDist) {
			bestDist = dist;
			bestIdx = static_cast<uint8_t>(idx);
		}
	}

	return bestIdx;
}

std::vector<PartyHudEntry> CollectPartyHudEntries()
{
	std::vector<PartyHudEntry> entries;
	if (!gbIsMultiplayer)
		return entries;

	constexpr size_t kMaxTeammates = MAX_PLRS > 0 ? static_cast<size_t>(MAX_PLRS - 1) : 0;
	entries.reserve(kMaxTeammates);

	const size_t slotCount = std::min<size_t>(Players.size(), MAX_PLRS);
	for (size_t i = 0; i < slotCount; ++i) {
		const Player &player = Players[i];
		if (&player == MyPlayer || !player.plractive)
			continue;

		PartyHudEntry entry;
		entry.playerSlot = i;
		entry.name = player._pName;
		entry.heroClass = player._pClass;
		entry.nameColor = GetPartyHudClassColor(player._pClass);
		entry.hp = ComputePartyHpBarState(player._pHitPoints, player._pMaxHP, player._pmode, kHpBarInnerWidth);
		entry.location = FormatPartyHudLocation(player.plrlevel, entry.hp.isDead);
		entries.push_back(std::move(entry));

		if (entries.size() >= kMaxTeammates)
			break;
	}

	return entries;
}

void DrawPartyHud(const Surface &out)
{
	if (HeadlessMode || !gbIsMultiplayer)
		return;

	if (out.w() <= 0 || out.h() <= 0)
		return;

	const std::vector<PartyHudEntry> entries = CollectPartyHudEntries();
	if (entries.empty())
		return;

	const bool hasGameNameLine = GameName != "0.0.0.0" && (!IsLoopback || gbIsClosedRealm);
#ifdef DX_DEV_CHEATS
	const bool hasDevBuildTag = gbActive;
#else
	const bool hasDevBuildTag = false;
#endif
	const int startY = ComputePartyHudStartY(AutomapActive, gbIsMultiplayer, hasGameNameLine, setlevel, hasDevBuildTag);

	const uint8_t borderColor = FindNearestPaletteIndex(logical_palette, 12, 12, 12, 0, 255);
	const uint8_t trackColor = FindNearestPaletteIndex(logical_palette, 32, 24, 24, 0, 255);
	const bool canDrawText = ArePartyHudFontsAvailable();

	int rowY = startY;
	for (const PartyHudEntry &entry : entries) {
		if (rowY >= out.h())
			break;

		// Line 1: Class-colored teammate name
		if (canDrawText) {
			DrawShadowedText(out, entry.name, kPartyHudLeftMargin, rowY, entry.nameColor);
		}

		// Line 2: Compact palette-safe HP bar with 1px dark frame
		const int barY = rowY + kHpBarOffsetY;
		DrawClampedRectBorder(out, kPartyHudLeftMargin, barY, kPartyHudHpBarWidth, kPartyHudHpBarHeight, borderColor);
		DrawClampedFilledRect(
		    out,
		    kPartyHudLeftMargin + kHpBarBorderThickness,
		    barY + kHpBarBorderThickness,
		    kHpBarInnerWidth,
		    kPartyHudHpBarHeight - 2 * kHpBarBorderThickness,
		    trackColor);

		if (entry.hp.fillPixels > 0 && !entry.hp.isDead) {
			const uint8_t fillColor = ResolveHpFillPaletteIndex(logical_palette, entry.hp.colorTier);
			DrawClampedFilledRect(
			    out,
			    kPartyHudLeftMargin + kHpBarBorderThickness,
			    barY + kHpBarBorderThickness,
			    entry.hp.fillPixels,
			    kPartyHudHpBarHeight - 2 * kHpBarBorderThickness,
			    fillColor);
		}

		// Line 3: Crisp light-blue floor location label (with Dead tag when dead)
		if (canDrawText) {
			const int locY = rowY + kLocationOffsetY;
			DrawShadowedText(out, entry.location, kPartyHudLeftMargin, locY, UiFlags::ColorBlue);
		}

		rowY += kPartyHudRowStride;
	}
}

} // namespace devilution
