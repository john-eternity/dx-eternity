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

#include "DiabloUI/eternity_lobby.hpp"
#include "automap.h"
#include "control.h"
#include "diablo.h"
#include "engine/assets.hpp"
#include "engine/dx.h"
#include "engine/palette.h"
#include "engine/render/text_render.hpp"
#include "gmenu.h"
#include "help.h"
#include "items.h"
#include "levels/gendung.h"
#include "minitext.h"
#include "multi.h"
#include "net/realm_client.h"
#include "plrmsg.h"
#include "qol/chatlog.h"
#include "qol/realm_trade.h"
#include "qol/stash.h"
#include "quests.h"
#include "stores.h"
#include "utils/display.h"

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

bool gPartyHudVisible = true;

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
	const SDL_Color rgba = GetPartyHudHpFillRgba(tier);
	if (tier == PartyHpColorTier::Dead) {
		return FindNearestPaletteIndex(palette, rgba.r, rgba.g, rgba.b, 0, 255);
	}
	return FindNearestPaletteIndex(palette, rgba.r, rgba.g, rgba.b);
}

#ifndef USE_SDL1
constexpr SDL_Color kHpBarBorderRgba { 12, 12, 12, 255 };
constexpr SDL_Color kHpBarTrackRgba { 32, 24, 24, 255 };

struct SdlPartyHudTextCache {
	SDL_Renderer *rendererPtr = nullptr;
	uint64_t rendererGen = 0;
	SDL_Texture *texture = nullptr;
	int texW = 0;
	int texH = 0;
	int originX = 0;
	int originY = 0;
	std::string key;

	void Reset()
	{
		if (texture != nullptr) {
			SDL_DestroyTexture(texture);
			texture = nullptr;
		}
		rendererPtr = nullptr;
		rendererGen = 0;
		texW = 0;
		texH = 0;
		originX = 0;
		originY = 0;
		key.clear();
	}
};

SdlPartyHudTextCache gSdlPartyHudTextCache;

void RasterizeGameFont12LineRgba(
    std::vector<uint8_t> &rgbaPixels,
    int atlasW,
    int atlasH,
    int dstX,
    int dstY,
    string_view text,
    SDL_Color fgColor)
{
	if (text.empty() || atlasW <= 0 || atlasH <= 0)
		return;

	const int lineW = std::min(kTextMaxWidth, atlasW - dstX);
	const int lineH = std::min(kTextLineHeight, atlasH - dstY);
	if (lineW <= 0 || lineH <= 0)
		return;

	// Dual-sentinel rasterization detects every pixel touched by Diablo GameFont12
	// regardless of which palette index (including 0 or 255) the glyph outline writes.
	OwnedSurface surf0(lineW, lineH);
	OwnedSurface surfFF(lineW, lineH);
	std::fill_n(surf0.begin(), static_cast<size_t>(lineW) * static_cast<size_t>(lineH), uint8_t { 0x00 });
	std::fill_n(surfFF.begin(), static_cast<size_t>(lineW) * static_cast<size_t>(lineH), uint8_t { 0xFF });

	const Rectangle rect { { 0, 0 }, { lineW, lineH } };
	DrawString(surf0, text, rect, UiFlags::ColorWhite);
	DrawString(surfFF, text, rect, UiFlags::ColorWhite);

	// Pass 1: 1px crisp dark drop shadow at (+1, +1)
	for (int py = 0; py < lineH; ++py) {
		const int sy = dstY + py + 1;
		if (sy < 0 || sy >= atlasH)
			continue;
		for (int px = 0; px < lineW; ++px) {
			const uint8_t p0 = surf0[{ px, py }];
			const uint8_t pFF = surfFF[{ px, py }];
			if (p0 == 0x00 && pFF == 0xFF)
				continue;

			const int sx = dstX + px + 1;
			if (sx < 0 || sx >= atlasW)
				continue;
			const size_t idx = (static_cast<size_t>(sy) * static_cast<size_t>(atlasW) + static_cast<size_t>(sx)) * 4U;
			if (rgbaPixels[idx + 3] == 0) {
				rgbaPixels[idx + 0] = 0;
				rgbaPixels[idx + 1] = 0;
				rgbaPixels[idx + 2] = 0;
				rgbaPixels[idx + 3] = 215;
			}
		}
	}

	// Pass 2: True-color RGBA glyph foreground modulated by GameFont12 glyph luminance
	for (int py = 0; py < lineH; ++py) {
		const int ay = dstY + py;
		if (ay < 0 || ay >= atlasH)
			continue;
		for (int px = 0; px < lineW; ++px) {
			const uint8_t p0 = surf0[{ px, py }];
			const uint8_t pFF = surfFF[{ px, py }];
			if (p0 == 0x00 && pFF == 0xFF)
				continue;

			const int ax = dstX + px;
			if (ax < 0 || ax >= atlasW)
				continue;

			const SDL_Color &wc = orig_palette[p0];
			const int luma = std::max({ static_cast<int>(wc.r), static_cast<int>(wc.g), static_cast<int>(wc.b) });
			const size_t idx = (static_cast<size_t>(ay) * static_cast<size_t>(atlasW) + static_cast<size_t>(ax)) * 4U;
			if (luma < 36) {
				rgbaPixels[idx + 0] = 10;
				rgbaPixels[idx + 1] = 10;
				rgbaPixels[idx + 2] = 10;
				rgbaPixels[idx + 3] = 255;
			} else {
				rgbaPixels[idx + 0] = static_cast<uint8_t>((static_cast<int>(fgColor.r) * luma) / 255);
				rgbaPixels[idx + 1] = static_cast<uint8_t>((static_cast<int>(fgColor.g) * luma) / 255);
				rgbaPixels[idx + 2] = static_cast<uint8_t>((static_cast<int>(fgColor.b) * luma) / 255);
				rgbaPixels[idx + 3] = fgColor.a;
			}
		}
	}
}

void DrawClampedSdlFillRect(SDL_Renderer *r, int x, int y, int w, int h, int maxW, int maxH, SDL_Color color)
{
	if (w <= 0 || h <= 0 || maxW <= 0 || maxH <= 0)
		return;
	const int x0 = std::max(0, x);
	const int y0 = std::max(0, y);
	const int x1 = std::min(maxW, x + w);
	const int y1 = std::min(maxH, y + h);
	if (x0 >= x1 || y0 >= y1)
		return;

	SDL_SetRenderDrawColor(r, color.r, color.g, color.b, color.a);
	const SDL_Rect rect { x0, y0, x1 - x0, y1 - y0 };
	SDL_RenderFillRect(r, &rect);
}

void DrawClampedSdlRectBorder(SDL_Renderer *r, int x, int y, int w, int h, int maxW, int maxH, SDL_Color color)
{
	if (w <= 0 || h <= 0)
		return;
	DrawClampedSdlFillRect(r, x, y, w, 1, maxW, maxH, color);
	if (h > 1)
		DrawClampedSdlFillRect(r, x, y + h - 1, w, 1, maxW, maxH, color);
	if (h > 2) {
		DrawClampedSdlFillRect(r, x, y + 1, 1, h - 2, maxW, maxH, color);
		if (w > 1)
			DrawClampedSdlFillRect(r, x + w - 1, y + 1, 1, h - 2, maxW, maxH, color);
	}
}

PartyHudSuppressionState CaptureLiveSuppressionState()
{
	PartyHudSuppressionState state;
	state.runGame = gbRunGame;
	state.headlessMode = HeadlessMode;
	state.isMultiplayer = gbIsMultiplayer;
	state.chrflag = chrflag;
	state.questLogOpen = QuestLogIsOpen;
	state.helpFlag = HelpFlag;
	state.storeOpen = (stextflag != TalkID::None);
	state.qtextFlag = qtextflag;
	state.menuActive = gmenu_is_active();
	state.paused = (PauseMode != 0);
	state.spellSelectOpen = spselflag;
	state.stashOpen = IsStashOpen;
	state.realmTradeOpen = IsRealmTradeOpen;
	state.chatLogOpen = ChatLogFlag;
	state.uniqueInfoOpen = ShowUniqueItemInfoBox;
	state.playerDead = MyPlayerIsDead;
	state.hudVisible = IsPartyHudVisible();
	return state;
}
#endif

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

SDL_Color GetPartyHudClassRgba(HeroClass heroClass)
{
	switch (heroClass) {
	case HeroClass::Warrior:
		return LobbyPalette::ClsWarrior; // #C69B6D bronze/tan
	case HeroClass::Rogue:
		return LobbyPalette::ClsRogue; // #FFF468 rogue yellow
	case HeroClass::Sorcerer:
		return LobbyPalette::ClsMage; // #3FC7EB mage sky-blue
	case HeroClass::Monk:
		return LobbyPalette::ClsMonk; // #00FF98 vibrant true teal
	case HeroClass::Bard:
		return LobbyPalette::ClsBard; // #D4A3FF lavender
	case HeroClass::Barbarian:
		// Brightened Slayer crimson (#F25262) for high readability over dark dungeon biomes
		return SDL_Color { 0xF2, 0x52, 0x62, 0xFF };
	default:
		return LobbyPalette::TextPrimary;
	}
}

SDL_Color GetPartyHudHpFillRgba(PartyHpColorTier tier)
{
	switch (tier) {
	case PartyHpColorTier::High:
		return SDL_Color { 52, 216, 68, 255 }; // >50%: crisp green
	case PartyHpColorTier::Medium:
		return SDL_Color { 236, 184, 36, 255 }; // 25-50%: crisp gold/yellow
	case PartyHpColorTier::Low:
		return SDL_Color { 220, 44, 44, 255 }; // <=25%: crisp crimson
	case PartyHpColorTier::Dead:
	default:
		return SDL_Color { 32, 24, 24, 255 };
	}
}

SDL_Color GetPartyHudLocationRgba()
{
	return SDL_Color { 122, 200, 248, 255 }; // Crisp sky/light blue
}

bool ShouldSuppressSdlPartyHud(const PartyHudSuppressionState &state)
{
	if (!state.runGame || state.headlessMode || !state.isMultiplayer || !state.hudVisible)
		return true;
	if (state.chrflag || state.questLogOpen || state.helpFlag || state.storeOpen
	    || state.qtextFlag || state.menuActive || state.paused || state.spellSelectOpen)
		return true;
	if (state.stashOpen || state.realmTradeOpen || state.chatLogOpen
	    || state.uniqueInfoOpen || state.playerDead)
		return true;
	return false;
}

bool IsSdlTrueColorPartyHudActive()
{
#ifndef USE_SDL1
	return (renderer != nullptr) && !HeadlessMode;
#else
	return false;
#endif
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

bool IsPartyHudVisible()
{
	return gPartyHudVisible;
}

void SetPartyHudVisible(bool visible)
{
	gPartyHudVisible = visible;
}

void TogglePartyHudVisible()
{
	gPartyHudVisible = !gPartyHudVisible;
}

void DrawPartyHud(const Surface &out)
{
	if (HeadlessMode || !gbIsMultiplayer || !IsPartyHudVisible() || IsSdlTrueColorPartyHudActive())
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

#ifndef USE_SDL1
void DrawPartyHudSdl(SDL_Renderer *targetRenderer)
{
	if (targetRenderer == nullptr)
		return;

	const PartyHudSuppressionState suppression = CaptureLiveSuppressionState();
	if (ShouldSuppressSdlPartyHud(suppression))
		return;

	const std::vector<PartyHudEntry> entries = CollectPartyHudEntries();
	if (entries.empty())
		return;

	int logW = 0;
	int logH = 0;
	SDL_RenderGetLogicalSize(targetRenderer, &logW, &logH);
	if (logW <= 0 || logH <= 0) {
		logW = gnScreenWidth;
		logH = gnScreenHeight;
	}
	if (logW <= 0 || logH <= 0) {
		SDL_GetRendererOutputSize(targetRenderer, &logW, &logH);
	}
	if (logW <= 0 || logH <= 0)
		return;

	const int maxHudY = (gnViewportHeight > 0 && gnViewportHeight <= logH) ? gnViewportHeight : logH;
	if (maxHudY <= 0)
		return;

	const bool hasGameNameLine = GameName != "0.0.0.0" && (!IsLoopback || gbIsClosedRealm);
#ifdef DX_DEV_CHEATS
	const bool hasDevBuildTag = gbActive;
#else
	const bool hasDevBuildTag = false;
#endif
	const int startY = ComputePartyHudStartY(AutomapActive, gbIsMultiplayer, hasGameNameLine, setlevel, hasDevBuildTag);
	if (startY >= maxHudY)
		return;

	const uint64_t liveGen = GetRendererGeneration();
	if (gSdlPartyHudTextCache.rendererPtr != targetRenderer || gSdlPartyHudTextCache.rendererGen != liveGen) {
		gSdlPartyHudTextCache.Reset();
	}

	const bool canDrawText = ArePartyHudFontsAvailable();
	if (canDrawText) {
		std::string newKey = fmt::format("{}:{}:{}:{}", startY, logW, maxHudY, entries.size());
		for (const PartyHudEntry &entry : entries) {
			newKey.push_back('|');
			newKey.append(entry.name);
			newKey.push_back(':');
			newKey.append(std::to_string(static_cast<int>(entry.heroClass)));
			newKey.push_back(':');
			newKey.append(entry.location);
		}

		if (gSdlPartyHudTextCache.texture == nullptr || gSdlPartyHudTextCache.key != newKey) {
			gSdlPartyHudTextCache.Reset();

			const int atlasW = std::min(kTextMaxWidth + 2, std::max(0, logW - kPartyHudLeftMargin));
			const int totalRowsHeight = static_cast<int>(entries.size()) * kPartyHudRowStride;
			const int atlasH = std::min(totalRowsHeight + 2, std::max(0, maxHudY - startY));

			if (atlasW > 0 && atlasH > 0) {
				std::vector<uint8_t> rgbaPixels(static_cast<size_t>(atlasW) * static_cast<size_t>(atlasH) * 4U, 0);
				const SDL_Color locRgba = GetPartyHudLocationRgba();

				int relY = 0;
				for (const PartyHudEntry &entry : entries) {
					if (relY >= atlasH)
						break;

					RasterizeGameFont12LineRgba(
					    rgbaPixels, atlasW, atlasH, 0, relY, entry.name, GetPartyHudClassRgba(entry.heroClass));
					RasterizeGameFont12LineRgba(
					    rgbaPixels, atlasW, atlasH, 0, relY + kLocationOffsetY, entry.location, locRgba);
					relY += kPartyHudRowStride;
				}

				SDL_Texture *tex = SDL_CreateTexture(
				    targetRenderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, atlasW, atlasH);
				if (tex != nullptr) {
					SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
					if (SDL_UpdateTexture(tex, nullptr, rgbaPixels.data(), atlasW * 4) == 0) {
						gSdlPartyHudTextCache.rendererPtr = targetRenderer;
						gSdlPartyHudTextCache.rendererGen = liveGen;
						gSdlPartyHudTextCache.texture = tex;
						gSdlPartyHudTextCache.texW = atlasW;
						gSdlPartyHudTextCache.texH = atlasH;
						gSdlPartyHudTextCache.originX = kPartyHudLeftMargin;
						gSdlPartyHudTextCache.originY = startY;
						gSdlPartyHudTextCache.key = std::move(newKey);
					} else {
						SDL_DestroyTexture(tex);
					}
				}
			}
		}
	}

	Uint8 prevR = 0;
	Uint8 prevG = 0;
	Uint8 prevB = 0;
	Uint8 prevA = 255;
	SDL_BlendMode prevBlend = SDL_BLENDMODE_NONE;
	SDL_GetRenderDrawColor(targetRenderer, &prevR, &prevG, &prevB, &prevA);
	SDL_GetRenderDrawBlendMode(targetRenderer, &prevBlend);
	SDL_SetRenderDrawBlendMode(targetRenderer, SDL_BLENDMODE_BLEND);

	if (canDrawText && gSdlPartyHudTextCache.texture != nullptr) {
		const SDL_Rect dstRect {
			gSdlPartyHudTextCache.originX,
			gSdlPartyHudTextCache.originY,
			gSdlPartyHudTextCache.texW,
			gSdlPartyHudTextCache.texH,
		};
		SDL_RenderCopy(targetRenderer, gSdlPartyHudTextCache.texture, nullptr, &dstRect);
	}

	int rowY = startY;
	for (const PartyHudEntry &entry : entries) {
		if (rowY >= maxHudY)
			break;

		const int barY = rowY + kHpBarOffsetY;
		DrawClampedSdlRectBorder(
		    targetRenderer, kPartyHudLeftMargin, barY, kPartyHudHpBarWidth, kPartyHudHpBarHeight, logW, maxHudY, kHpBarBorderRgba);
		DrawClampedSdlFillRect(
		    targetRenderer,
		    kPartyHudLeftMargin + kHpBarBorderThickness,
		    barY + kHpBarBorderThickness,
		    kHpBarInnerWidth,
		    kPartyHudHpBarHeight - 2 * kHpBarBorderThickness,
		    logW,
		    maxHudY,
		    kHpBarTrackRgba);

		if (entry.hp.fillPixels > 0 && !entry.hp.isDead) {
			DrawClampedSdlFillRect(
			    targetRenderer,
			    kPartyHudLeftMargin + kHpBarBorderThickness,
			    barY + kHpBarBorderThickness,
			    entry.hp.fillPixels,
			    kPartyHudHpBarHeight - 2 * kHpBarBorderThickness,
			    logW,
			    maxHudY,
			    GetPartyHudHpFillRgba(entry.hp.colorTier));
		}

		rowY += kPartyHudRowStride;
	}

	SDL_SetRenderDrawBlendMode(targetRenderer, prevBlend);
	SDL_SetRenderDrawColor(targetRenderer, prevR, prevG, prevB, prevA);
}
#endif

void ShutdownPartyHudSdl()
{
#ifndef USE_SDL1
	gSdlPartyHudTextCache.Reset();
#endif
}

} // namespace devilution
