/**
 * @file party_hud.cpp
 *
 * Click-through top-left multiplayer Party HUD overlay (read-only).
 */
#include "qol/party_hud.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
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
#include "utils/paths.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#include "stb_truetype.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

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
constexpr float kPartyNameFontPx = 13.0F;
constexpr float kPartyLocationFontPx = 11.0F;
constexpr float kPingFontPx = 14.0F;
constexpr int kPingTopMargin = 8;
constexpr int kPingRightMargin = 8;
constexpr uint8_t kDropShadowAlpha = 215;

bool gPartyHudVisible = true;

struct ExocetHudFontState {
	std::vector<unsigned char> fontBytes;
	stbtt_fontinfo fontInfo {};
	float lowercaseTScale = 1.0F;
	bool attemptedLoad = false;
	bool loaded = false;

	void Clear()
	{
		fontBytes.clear();
		fontInfo = stbtt_fontinfo {};
		lowercaseTScale = 1.0F;
		attemptedLoad = false;
		loaded = false;
	}
};

ExocetHudFontState gExocetFont;

float ComputeExocetLowercaseTScale(const stbtt_fontinfo &info)
{
	int tx0 = 0;
	int ty0 = 0;
	int tx1 = 0;
	int ty1 = 0;
	if (stbtt_GetCodepointBox(&info, static_cast<int>('T'), &tx0, &ty0, &tx1, &ty1) == 0 || ty1 <= ty0)
		return 1.0F;
	const float capTHeight = static_cast<float>(ty1 - ty0);

	float refSum = 0.0F;
	int refCount = 0;
	for (int cp : { static_cast<int>('n'), static_cast<int>('s'), static_cast<int>('c') }) {
		int rx0 = 0;
		int ry0 = 0;
		int rx1 = 0;
		int ry1 = 0;
		if (stbtt_GetCodepointBox(&info, cp, &rx0, &ry0, &rx1, &ry1) != 0 && ry1 > ry0) {
			refSum += static_cast<float>(ry1 - ry0);
			++refCount;
		}
	}
	if (refCount == 0 || refSum <= 0.0F)
		return 1.0F;
	const float refHeight = refSum / static_cast<float>(refCount);
	return std::clamp(refHeight / capTHeight, 0.65F, 1.0F);
}

bool LoadMpqFontBytes(const char *assetPath, std::vector<unsigned char> &outBytes)
{
	SDL_RWops *rw = OpenAssetAsSdlRwOps(assetPath);
	if (rw == nullptr)
		return false;

	const Sint64 size = SDL_RWsize(rw);
	if (size <= 0 || size > 32 * 1024 * 1024) {
		SDL_RWclose(rw);
		return false;
	}

	outBytes.resize(static_cast<size_t>(size));
	const size_t readCount = SDL_RWread(rw, outBytes.data(), 1, static_cast<size_t>(size));
	SDL_RWclose(rw);
	if (readCount != static_cast<size_t>(size)) {
		outBytes.clear();
		return false;
	}
	return true;
}

bool LoadDiskFontBytes(const std::string &path, std::vector<unsigned char> &outBytes)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file.is_open())
		return false;

	const std::streamsize size = file.tellg();
	if (size <= 0 || size > 32 * 1024 * 1024)
		return false;

	file.seekg(0, std::ios::beg);
	outBytes.resize(static_cast<size_t>(size));
	if (!file.read(reinterpret_cast<char *>(outBytes.data()), size)) {
		outBytes.clear();
		return false;
	}
	return true;
}

bool InitExocetFromBytes(std::vector<unsigned char> &&bytes)
{
	if (bytes.empty())
		return false;
	const int offset = stbtt_GetFontOffsetForIndex(bytes.data(), 0);
	if (offset < 0)
		return false;
	stbtt_fontinfo info {};
	if (stbtt_InitFont(&info, bytes.data(), offset) == 0)
		return false;

	gExocetFont.fontBytes = std::move(bytes);
	gExocetFont.fontInfo = info;
	gExocetFont.lowercaseTScale = ComputeExocetLowercaseTScale(info);
	gExocetFont.attemptedLoad = true;
	gExocetFont.loaded = true;
	return true;
}

bool EnsureExocetHudFontLoaded()
{
	if (gExocetFont.attemptedLoad)
		return gExocetFont.loaded;

	gExocetFont.attemptedLoad = true;
	gExocetFont.loaded = false;

	constexpr std::array<const char *, 4> kMpqCandidates = {
		"assets\\fonts\\exocet.ttf",
		"assets/fonts/exocet.ttf",
		"fonts\\exocet.ttf",
		"fonts/exocet.ttf",
	};

	std::vector<unsigned char> bytes;
	for (const char *mpqPath : kMpqCandidates) {
		bytes.clear();
		if (LoadMpqFontBytes(mpqPath, bytes) && InitExocetFromBytes(std::move(bytes))) {
			return true;
		}
	}

	std::vector<std::string> diskCandidates;
	diskCandidates.emplace_back("assets/fonts/exocet.ttf");
	diskCandidates.emplace_back("misc/assets/fonts/exocet.ttf");
	if (!paths::BasePath().empty()) {
		diskCandidates.push_back(paths::BasePath() + "assets/fonts/exocet.ttf");
	}
	if (!paths::AssetsPath().empty()) {
		diskCandidates.push_back(paths::AssetsPath() + "assets/fonts/exocet.ttf");
	}

	for (const std::string &diskPath : diskCandidates) {
		bytes.clear();
		if (LoadDiskFontBytes(diskPath, bytes) && InitExocetFromBytes(std::move(bytes))) {
			return true;
		}
	}

	return false;
}

bool DecodeUtf8Codepoints(string_view text, std::vector<uint32_t> &outCodepoints)
{
	outCodepoints.clear();
	outCodepoints.reserve(text.size());

	size_t i = 0;
	const size_t n = text.size();
	while (i < n) {
		const auto b0 = static_cast<uint8_t>(text[i]);
		if (b0 < 0x80U) {
			outCodepoints.push_back(b0);
			++i;
		} else if ((b0 & 0xE0U) == 0xC0U) {
			if (i + 1 >= n)
				return false;
			const auto b1 = static_cast<uint8_t>(text[i + 1]);
			if ((b1 & 0xC0U) != 0x80U)
				return false;
			const uint32_t cp = (static_cast<uint32_t>(b0 & 0x1FU) << 6U) | static_cast<uint32_t>(b1 & 0x3FU);
			if (cp < 0x80U)
				return false;
			outCodepoints.push_back(cp);
			i += 2;
		} else if ((b0 & 0xF0U) == 0xE0U) {
			if (i + 2 >= n)
				return false;
			const auto b1 = static_cast<uint8_t>(text[i + 1]);
			const auto b2 = static_cast<uint8_t>(text[i + 2]);
			if ((b1 & 0xC0U) != 0x80U || (b2 & 0xC0U) != 0x80U)
				return false;
			const uint32_t cp = (static_cast<uint32_t>(b0 & 0x0FU) << 12U)
			    | (static_cast<uint32_t>(b1 & 0x3FU) << 6U)
			    | static_cast<uint32_t>(b2 & 0x3FU);
			if (cp < 0x800U || (cp >= 0xD800U && cp <= 0xDFFFU))
				return false;
			outCodepoints.push_back(cp);
			i += 3;
		} else if ((b0 & 0xF8U) == 0xF0U) {
			if (i + 3 >= n)
				return false;
			const auto b1 = static_cast<uint8_t>(text[i + 1]);
			const auto b2 = static_cast<uint8_t>(text[i + 2]);
			const auto b3 = static_cast<uint8_t>(text[i + 3]);
			if ((b1 & 0xC0U) != 0x80U || (b2 & 0xC0U) != 0x80U || (b3 & 0xC0U) != 0x80U)
				return false;
			const uint32_t cp = (static_cast<uint32_t>(b0 & 0x07U) << 18U)
			    | (static_cast<uint32_t>(b1 & 0x3FU) << 12U)
			    | (static_cast<uint32_t>(b2 & 0x3FU) << 6U)
			    | static_cast<uint32_t>(b3 & 0x3FU);
			if (cp < 0x10000U || cp > 0x10FFFFU)
				return false;
			outCodepoints.push_back(cp);
			i += 4;
		} else {
			return false;
		}
	}
	return true;
}

void BlendRgbaPixelOver(uint8_t *dst, uint8_t srcR, uint8_t srcG, uint8_t srcB, uint8_t srcA)
{
	if (srcA == 0)
		return;
	if (srcA == 255 || dst[3] == 0) {
		dst[0] = srcR;
		dst[1] = srcG;
		dst[2] = srcB;
		dst[3] = srcA;
		return;
	}

	const uint32_t invA = 255U - static_cast<uint32_t>(srcA);
	const uint32_t dstA = static_cast<uint32_t>(dst[3]);
	const uint32_t outA = static_cast<uint32_t>(srcA) + ((dstA * invA + 127U) / 255U);
	if (outA == 0) {
		dst[0] = 0;
		dst[1] = 0;
		dst[2] = 0;
		dst[3] = 0;
		return;
	}

	const uint32_t outR = (static_cast<uint32_t>(srcR) * srcA + (static_cast<uint32_t>(dst[0]) * dstA * invA + 127U) / 255U) / outA;
	const uint32_t outG = (static_cast<uint32_t>(srcG) * srcA + (static_cast<uint32_t>(dst[1]) * dstA * invA + 127U) / 255U) / outA;
	const uint32_t outB = (static_cast<uint32_t>(srcB) * srcA + (static_cast<uint32_t>(dst[2]) * dstA * invA + 127U) / 255U) / outA;
	dst[0] = static_cast<uint8_t>(std::min<uint32_t>(255U, outR));
	dst[1] = static_cast<uint8_t>(std::min<uint32_t>(255U, outG));
	dst[2] = static_cast<uint8_t>(std::min<uint32_t>(255U, outB));
	dst[3] = static_cast<uint8_t>(std::min<uint32_t>(255U, outA));
}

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

struct SdlHudTextCache {
	SDL_Renderer *rendererPtr = nullptr;
	uint64_t rendererGen = 0;
	SDL_Texture *texture = nullptr;
	int texW = 0;
	int texH = 0;
	int logicalW = 0;
	int logicalH = 0;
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
		logicalW = 0;
		logicalH = 0;
		originX = 0;
		originY = 0;
		key.clear();
	}
};

SdlHudTextCache gSdlPartyHudTextCache;
SdlHudTextCache gSdlPingHudTextCache;

float ComputeHudRenderScale(SDL_Renderer *targetRenderer, int logW, int logH, bool exocetLoaded)
{
	if (!exocetLoaded || targetRenderer == nullptr || logW <= 0 || logH <= 0)
		return 1.0F;

	int outW = 0;
	int outH = 0;
	if (SDL_GetRendererOutputSize(targetRenderer, &outW, &outH) != 0 || outW <= 0 || outH <= 0)
		return 1.0F;

	const float sx = static_cast<float>(outW) / static_cast<float>(logW);
	const float sy = static_cast<float>(outH) / static_cast<float>(logH);
	const float rawScale = std::min(sx, sy);
	const float quantized = std::round(rawScale * 4.0F) * 0.25F;
	return std::clamp(quantized, 1.0F, 4.0F);
}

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
				rgbaPixels[idx + 3] = kDropShadowAlpha;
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

void RasterizeHudLineRgba(
    std::vector<uint8_t> &rgbaPixels,
    int atlasW,
    int atlasH,
    int dstX,
    int dstY,
    string_view text,
    float logicalPixelHeight,
    float renderScale,
    SDL_Color fgColor)
{
	if (text.empty() || atlasW <= 0 || atlasH <= 0)
		return;

	const int shadowOff = std::max(1, static_cast<int>(std::lround(renderScale)));
	if (EnsureExocetHudFontLoaded()) {
		if (RasterizeExocetLineRgba(
		        rgbaPixels,
		        atlasW,
		        atlasH,
		        dstX,
		        dstY,
		        text,
		        logicalPixelHeight * renderScale,
		        fgColor,
		        shadowOff)) {
			return;
		}
	}

	if (!ArePartyHudFontsAvailable())
		return;

	if (std::abs(renderScale - 1.0F) < 0.01F) {
		RasterizeGameFont12LineRgba(rgbaPixels, atlasW, atlasH, dstX, dstY, text, fgColor);
		return;
	}

	const int tmpW = kTextMaxWidth + 2;
	const int tmpH = kTextLineHeight + 2;
	std::vector<uint8_t> tmpRgba(static_cast<size_t>(tmpW) * static_cast<size_t>(tmpH) * 4U, 0);
	RasterizeGameFont12LineRgba(tmpRgba, tmpW, tmpH, 0, 0, text, fgColor);

	const int scaledW = std::min(atlasW - dstX, static_cast<int>(std::ceil(static_cast<float>(tmpW) * renderScale)));
	const int scaledH = std::min(atlasH - dstY, static_cast<int>(std::ceil(static_cast<float>(tmpH) * renderScale)));
	for (int sy = 0; sy < scaledH; ++sy) {
		const int srcY = std::clamp(static_cast<int>(static_cast<float>(sy) / renderScale), 0, tmpH - 1);
		const int ay = dstY + sy;
		if (ay < 0 || ay >= atlasH)
			continue;
		for (int sx = 0; sx < scaledW; ++sx) {
			const int srcX = std::clamp(static_cast<int>(static_cast<float>(sx) / renderScale), 0, tmpW - 1);
			const int ax = dstX + sx;
			if (ax < 0 || ax >= atlasW)
				continue;
			const size_t sIdx = (static_cast<size_t>(srcY) * static_cast<size_t>(tmpW) + static_cast<size_t>(srcX)) * 4U;
			const uint8_t a = tmpRgba[sIdx + 3];
			if (a == 0)
				continue;
			const size_t dIdx = (static_cast<size_t>(ay) * static_cast<size_t>(atlasW) + static_cast<size_t>(ax)) * 4U;
			BlendRgbaPixelOver(&rgbaPixels[dIdx], tmpRgba[sIdx + 0], tmpRgba[sIdx + 1], tmpRgba[sIdx + 2], a);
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

uint8_t FindNearestNonCyclingPaletteIndex(
    const std::array<SDL_Color, 256> &palette,
    uint8_t r,
    uint8_t g,
    uint8_t b)
{
	uint8_t bestIdx = 0;
	uint32_t bestDist = std::numeric_limits<uint32_t>::max();

	auto considerIndex = [&](int idx) {
		const SDL_Color &c = palette[static_cast<size_t>(idx)];
		const int dr = static_cast<int>(c.r) - static_cast<int>(r);
		const int dg = static_cast<int>(c.g) - static_cast<int>(g);
		const int db = static_cast<int>(c.b) - static_cast<int>(b);
		const uint32_t dist = static_cast<uint32_t>(2 * dr * dr + 4 * dg * dg + 3 * db * db);
		if (dist < bestDist) {
			bestDist = dist;
			bestIdx = static_cast<uint8_t>(idx);
		}
	};

	considerIndex(0);
	for (int idx = 32; idx <= 255; ++idx) {
		considerIndex(idx);
	}
	return bestIdx;
}

SDL_Color GetPingLatencyRgba(int pingMs)
{
	constexpr SDL_Color kUnknownGrey { 180, 180, 180, 255 };
	constexpr SDL_Color kRaveGreen { 57, 255, 20, 255 };      // #39FF14
	constexpr SDL_Color kElectricYellow { 255, 232, 24, 255 }; // #FFE818
	constexpr SDL_Color kVividRed { 255, 36, 36, 255 };       // #FF2424

	if (pingMs < 0)
		return kUnknownGrey;
	if (pingMs <= 40)
		return kRaveGreen;
	if (pingMs >= 220)
		return kVividRed;

	auto lerpChannel = [](uint8_t a, uint8_t b, float t) -> uint8_t {
		const float v = static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * t;
		return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v)), 0, 255));
	};

	if (pingMs <= 120) {
		const float t = static_cast<float>(pingMs - 40) / 80.0F;
		return SDL_Color {
			lerpChannel(kRaveGreen.r, kElectricYellow.r, t),
			lerpChannel(kRaveGreen.g, kElectricYellow.g, t),
			lerpChannel(kRaveGreen.b, kElectricYellow.b, t),
			255,
		};
	}

	const float t = static_cast<float>(pingMs - 120) / 100.0F;
	return SDL_Color {
		lerpChannel(kElectricYellow.r, kVividRed.r, t),
		lerpChannel(kElectricYellow.g, kVividRed.g, t),
		lerpChannel(kElectricYellow.b, kVividRed.b, t),
		255,
	};
}

bool LoadExocetHudFontFromMemory(const uint8_t *ttfData, size_t ttfSize)
{
	if (ttfData == nullptr || ttfSize == 0 || ttfSize > 32U * 1024U * 1024U)
		return false;

	std::vector<unsigned char> copy(ttfData, ttfData + ttfSize);
	return InitExocetFromBytes(std::move(copy));
}

void ResetExocetHudFontCache()
{
	gExocetFont.Clear();
}

bool IsExocetHudFontLoaded()
{
	return gExocetFont.loaded;
}

float GetExocetLowercaseTScale()
{
	return gExocetFont.loaded ? gExocetFont.lowercaseTScale : 1.0F;
}

bool MeasureExocetLine(string_view text, float pixelHeight, int &outWidth, int &outHeight)
{
	outWidth = 0;
	outHeight = 0;
	if (!gExocetFont.loaded || text.empty() || pixelHeight <= 0.0F)
		return false;

	std::vector<uint32_t> codepoints;
	if (!DecodeUtf8Codepoints(text, codepoints) || codepoints.empty())
		return false;

	const stbtt_fontinfo &info = gExocetFont.fontInfo;
	const float scale = stbtt_ScaleForPixelHeight(&info, pixelHeight);
	if (scale <= 0.0F)
		return false;

	int rawAscent = 0;
	int rawDescent = 0;
	int rawLineGap = 0;
	stbtt_GetFontVMetrics(&info, &rawAscent, &rawDescent, &rawLineGap);
	const int ascent = static_cast<int>(std::ceil(static_cast<float>(rawAscent) * scale));
	const int descent = static_cast<int>(std::floor(static_cast<float>(rawDescent) * scale));

	float penX = 0.0F;
	int maxRight = 0;
	int prevGlyph = 0;
	bool prevWasLowerT = false;
	for (uint32_t cp : codepoints) {
		const bool isLowerT = (cp == static_cast<uint32_t>('t'));
		const uint32_t glyphCp = isLowerT ? static_cast<uint32_t>('T') : cp;
		const int glyphIdx = stbtt_FindGlyphIndex(&info, static_cast<int>(glyphCp));
		if (cp != static_cast<uint32_t>(' ') && glyphIdx == 0)
			return false;

		const float glyphScale = isLowerT ? (scale * gExocetFont.lowercaseTScale) : scale;
		if (prevGlyph != 0 && glyphIdx != 0) {
			const float kernScale = (prevWasLowerT || isLowerT)
			    ? (scale * gExocetFont.lowercaseTScale)
			    : scale;
			penX += static_cast<float>(stbtt_GetGlyphKernAdvance(&info, prevGlyph, glyphIdx)) * kernScale;
		}
		const int penIntX = static_cast<int>(std::floor(penX));
		const float shiftX = penX - static_cast<float>(penIntX);
		int ix0 = 0;
		int iy0 = 0;
		int ix1 = 0;
		int iy1 = 0;
		stbtt_GetGlyphBitmapBoxSubpixel(&info, glyphIdx, glyphScale, glyphScale, shiftX, 0.0F, &ix0, &iy0, &ix1, &iy1);
		if (ix1 > ix0) {
			maxRight = std::max(maxRight, penIntX + ix1);
		}
		int adv = 0;
		int lsb = 0;
		stbtt_GetGlyphHMetrics(&info, glyphIdx, &adv, &lsb);
		penX += static_cast<float>(adv) * glyphScale;
		prevGlyph = glyphIdx;
		prevWasLowerT = isLowerT;
	}

	outWidth = std::max(maxRight, static_cast<int>(std::ceil(penX)));
	outHeight = std::max(1, ascent - descent);
	return true;
}

bool RasterizeExocetLineRgba(
    std::vector<uint8_t> &rgbaPixels,
    int atlasW,
    int atlasH,
    int dstX,
    int dstY,
    string_view text,
    float pixelHeight,
    SDL_Color fgColor,
    int shadowOffset)
{
	if (!gExocetFont.loaded || text.empty() || atlasW <= 0 || atlasH <= 0 || pixelHeight <= 0.0F)
		return false;

	const size_t requiredBytes = static_cast<size_t>(atlasW) * static_cast<size_t>(atlasH) * 4U;
	if (rgbaPixels.size() < requiredBytes)
		return false;

	std::vector<uint32_t> codepoints;
	if (!DecodeUtf8Codepoints(text, codepoints) || codepoints.empty())
		return false;

	const stbtt_fontinfo &info = gExocetFont.fontInfo;
	const float scale = stbtt_ScaleForPixelHeight(&info, pixelHeight);
	if (scale <= 0.0F)
		return false;

	struct GlyphPlacement {
		int glyphIdx = 0;
		int ix0 = 0;
		int iy0 = 0;
		int ix1 = 0;
		int iy1 = 0;
		int penIntX = 0;
		float shiftX = 0.0F;
		float glyphScale = 0.0F;
	};
	std::vector<GlyphPlacement> placements;
	placements.reserve(codepoints.size());

	float penX = 0.0F;
	int prevGlyph = 0;
	bool prevWasLowerT = false;
	for (uint32_t cp : codepoints) {
		const bool isLowerT = (cp == static_cast<uint32_t>('t'));
		const uint32_t glyphCp = isLowerT ? static_cast<uint32_t>('T') : cp;
		const int glyphIdx = stbtt_FindGlyphIndex(&info, static_cast<int>(glyphCp));
		if (cp != static_cast<uint32_t>(' ') && glyphIdx == 0)
			return false;

		const float glyphScale = isLowerT ? (scale * gExocetFont.lowercaseTScale) : scale;
		if (prevGlyph != 0 && glyphIdx != 0) {
			const float kernScale = (prevWasLowerT || isLowerT)
			    ? (scale * gExocetFont.lowercaseTScale)
			    : scale;
			penX += static_cast<float>(stbtt_GetGlyphKernAdvance(&info, prevGlyph, glyphIdx)) * kernScale;
		}

		const int penIntX = static_cast<int>(std::floor(penX));
		const float shiftX = penX - static_cast<float>(penIntX);
		int ix0 = 0;
		int iy0 = 0;
		int ix1 = 0;
		int iy1 = 0;
		stbtt_GetGlyphBitmapBoxSubpixel(&info, glyphIdx, glyphScale, glyphScale, shiftX, 0.0F, &ix0, &iy0, &ix1, &iy1);
		if (ix1 > ix0 && iy1 > iy0) {
			placements.push_back(GlyphPlacement { glyphIdx, ix0, iy0, ix1, iy1, penIntX, shiftX, glyphScale });
		}

		int adv = 0;
		int lsb = 0;
		stbtt_GetGlyphHMetrics(&info, glyphIdx, &adv, &lsb);
		penX += static_cast<float>(adv) * glyphScale;
		prevGlyph = glyphIdx;
		prevWasLowerT = isLowerT;
	}

	if (placements.empty())
		return true;

	int rawAscent = 0;
	int rawDescent = 0;
	int rawLineGap = 0;
	stbtt_GetFontVMetrics(&info, &rawAscent, &rawDescent, &rawLineGap);
	const int baselineY = dstY + static_cast<int>(std::ceil(static_cast<float>(rawAscent) * scale));
	const int safeShadowOff = std::max(1, shadowOffset);

	std::vector<unsigned char> tmpGlyph;

	// Pass 1: 1px crisp dark drop shadow at (+safeShadowOff, +safeShadowOff)
	for (const GlyphPlacement &gp : placements) {
		const int gw = gp.ix1 - gp.ix0;
		const int gh = gp.iy1 - gp.iy0;
		if (gw <= 0 || gh <= 0)
			continue;

		tmpGlyph.assign(static_cast<size_t>(gw) * static_cast<size_t>(gh), 0);
		stbtt_MakeGlyphBitmapSubpixel(&info, tmpGlyph.data(), gw, gh, gw, gp.glyphScale, gp.glyphScale, gp.shiftX, 0.0F, gp.glyphIdx);

		const int baseX = dstX + gp.penIntX + gp.ix0 + safeShadowOff;
		const int baseY = baselineY + gp.iy0 + safeShadowOff;
		for (int gy = 0; gy < gh; ++gy) {
			const int sy = baseY + gy;
			if (sy < 0 || sy >= atlasH)
				continue;
			for (int gx = 0; gx < gw; ++gx) {
				const int sx = baseX + gx;
				if (sx < 0 || sx >= atlasW)
					continue;
				const uint8_t cov = tmpGlyph[static_cast<size_t>(gy) * static_cast<size_t>(gw) + static_cast<size_t>(gx)];
				if (cov == 0)
					continue;
				const auto shadowA = static_cast<uint8_t>((static_cast<uint32_t>(cov) * kDropShadowAlpha) / 255U);
				const size_t idx = (static_cast<size_t>(sy) * static_cast<size_t>(atlasW) + static_cast<size_t>(sx)) * 4U;
				BlendRgbaPixelOver(&rgbaPixels[idx], 0, 0, 0, shadowA);
			}
		}
	}

	// Pass 2: Anti-aliased foreground glyph coverage over drop shadow
	for (const GlyphPlacement &gp : placements) {
		const int gw = gp.ix1 - gp.ix0;
		const int gh = gp.iy1 - gp.iy0;
		if (gw <= 0 || gh <= 0)
			continue;

		tmpGlyph.assign(static_cast<size_t>(gw) * static_cast<size_t>(gh), 0);
		stbtt_MakeGlyphBitmapSubpixel(&info, tmpGlyph.data(), gw, gh, gw, gp.glyphScale, gp.glyphScale, gp.shiftX, 0.0F, gp.glyphIdx);

		const int baseX = dstX + gp.penIntX + gp.ix0;
		const int baseY = baselineY + gp.iy0;
		for (int gy = 0; gy < gh; ++gy) {
			const int ay = baseY + gy;
			if (ay < 0 || ay >= atlasH)
				continue;
			for (int gx = 0; gx < gw; ++gx) {
				const int ax = baseX + gx;
				if (ax < 0 || ax >= atlasW)
					continue;
				const uint8_t cov = tmpGlyph[static_cast<size_t>(gy) * static_cast<size_t>(gw) + static_cast<size_t>(gx)];
				if (cov == 0)
					continue;
				const float aNorm = static_cast<float>(cov) / 255.0F;
				const int lifted = std::clamp(static_cast<int>(std::lround(std::pow(aNorm, 0.85F) * 255.0F)), 0, 255);
				const auto srcA = static_cast<uint8_t>((static_cast<uint32_t>(lifted) * fgColor.a) / 255U);
				const size_t idx = (static_cast<size_t>(ay) * static_cast<size_t>(atlasW) + static_cast<size_t>(ax)) * 4U;
				BlendRgbaPixelOver(&rgbaPixels[idx], fgColor.r, fgColor.g, fgColor.b, srcA);
			}
		}
	}

	return true;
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

bool IsSdlTrueColorPingHudActive()
{
#ifndef USE_SDL1
	return (renderer != nullptr) && !HeadlessMode;
#else
	return false;
#endif
}

void DrawPingHudSoftware(const Surface &out)
{
	if (!gbIsClosedRealm || !gbActive || HeadlessMode || IsSdlTrueColorPingHudActive())
		return;
	if (out.w() <= 0 || out.h() <= 0 || !ArePartyHudFontsAvailable())
		return;

	const std::optional<uint32_t> pingOpt = GetRealmClient().GetPingMs();
	int pingMs = -1;
	char buf[32] {};
	if (pingOpt.has_value()) {
		pingMs = static_cast<int>(std::min<uint32_t>(*pingOpt, static_cast<uint32_t>(std::numeric_limits<int>::max())));
		std::snprintf(buf, sizeof(buf), "Ping: %u ms", static_cast<unsigned>(*pingOpt));
	} else {
		std::snprintf(buf, sizeof(buf), "Ping: --");
	}

	const string_view text(buf);
	const int measuredW = std::min(kTextMaxWidth, std::max(1, GetLineWidth(text, GameFont12, 1) + 2));
	const int lineH = std::min(kTextLineHeight, out.h());
	const int lineW = std::min(measuredW, out.w());
	if (lineW <= 0 || lineH <= 0)
		return;

	const int dstX = std::max(0, out.w() - kPingRightMargin - lineW);
	const int dstY = kPingTopMargin;
	if (dstY >= out.h())
		return;

	const SDL_Color rgba = GetPingLatencyRgba(pingMs);
	const uint8_t fgIdx = FindNearestNonCyclingPaletteIndex(orig_palette, rgba.r, rgba.g, rgba.b);
	const uint8_t shadowIdx = FindNearestNonCyclingPaletteIndex(orig_palette, 0, 0, 0);

	OwnedSurface surf0(lineW, lineH);
	OwnedSurface surfFF(lineW, lineH);
	std::fill_n(surf0.begin(), static_cast<size_t>(lineW) * static_cast<size_t>(lineH), uint8_t { 0x00 });
	std::fill_n(surfFF.begin(), static_cast<size_t>(lineW) * static_cast<size_t>(lineH), uint8_t { 0xFF });

	const Rectangle rect { { 0, 0 }, { lineW, lineH } };
	DrawString(surf0, text, rect, UiFlags::ColorWhite);
	DrawString(surfFF, text, rect, UiFlags::ColorWhite);

	for (int py = 0; py < lineH; ++py) {
		const int sy = dstY + py + 1;
		if (sy < 0 || sy >= out.h())
			continue;
		for (int px = 0; px < lineW; ++px) {
			if (surf0[{ px, py }] == 0x00 && surfFF[{ px, py }] == 0xFF)
				continue;
			const int sx = dstX + px + 1;
			if (sx >= 0 && sx < out.w()) {
				out.SetPixel({ sx, sy }, shadowIdx);
			}
		}
	}

	for (int py = 0; py < lineH; ++py) {
		const int ay = dstY + py;
		if (ay < 0 || ay >= out.h())
			continue;
		for (int px = 0; px < lineW; ++px) {
			const uint8_t p0 = surf0[{ px, py }];
			if (p0 == 0x00 && surfFF[{ px, py }] == 0xFF)
				continue;
			const int ax = dstX + px;
			if (ax < 0 || ax >= out.w())
				continue;
			const SDL_Color &wc = orig_palette[p0];
			const int luma = std::max({ static_cast<int>(wc.r), static_cast<int>(wc.g), static_cast<int>(wc.b) });
			out.SetPixel({ ax, ay }, luma < 36 ? shadowIdx : fgIdx);
		}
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

	const bool exocetLoaded = EnsureExocetHudFontLoaded();
	const bool canDrawText = exocetLoaded || ArePartyHudFontsAvailable();
	if (canDrawText) {
		const float renderScale = ComputeHudRenderScale(targetRenderer, logW, logH, exocetLoaded);
		const int scalePct = static_cast<int>(std::lround(renderScale * 100.0F));

		std::string newKey = fmt::format("{}:{}:{}:{}:{}:{}", startY, logW, maxHudY, entries.size(), scalePct, exocetLoaded ? 1 : 0);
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

			const int logicalW = std::min(kTextMaxWidth + 2, std::max(0, logW - kPartyHudLeftMargin));
			const int totalRowsHeight = static_cast<int>(entries.size()) * kPartyHudRowStride;
			const int logicalH = std::min(totalRowsHeight + 2, std::max(0, maxHudY - startY));
			const int atlasW = static_cast<int>(std::ceil(static_cast<float>(logicalW) * renderScale));
			const int atlasH = static_cast<int>(std::ceil(static_cast<float>(logicalH) * renderScale));

			if (logicalW > 0 && logicalH > 0 && atlasW > 0 && atlasH > 0) {
				std::vector<uint8_t> rgbaPixels(static_cast<size_t>(atlasW) * static_cast<size_t>(atlasH) * 4U, 0);
				const SDL_Color locRgba = GetPartyHudLocationRgba();

				int relLogicalY = 0;
				for (const PartyHudEntry &entry : entries) {
					if (relLogicalY >= logicalH)
						break;

					const int nameDstY = static_cast<int>(std::lround(static_cast<float>(relLogicalY) * renderScale));
					const int locDstY = static_cast<int>(std::lround(static_cast<float>(relLogicalY + kLocationOffsetY) * renderScale));

					RasterizeHudLineRgba(
					    rgbaPixels,
					    atlasW,
					    atlasH,
					    0,
					    nameDstY,
					    entry.name,
					    kPartyNameFontPx,
					    renderScale,
					    GetPartyHudClassRgba(entry.heroClass));
					RasterizeHudLineRgba(
					    rgbaPixels,
					    atlasW,
					    atlasH,
					    0,
					    locDstY,
					    entry.location,
					    kPartyLocationFontPx,
					    renderScale,
					    locRgba);
					relLogicalY += kPartyHudRowStride;
				}

				SDL_Texture *tex = SDL_CreateTexture(
				    targetRenderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, atlasW, atlasH);
				if (tex != nullptr) {
					SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
					SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
#endif
					if (SDL_UpdateTexture(tex, nullptr, rgbaPixels.data(), atlasW * 4) == 0) {
						gSdlPartyHudTextCache.rendererPtr = targetRenderer;
						gSdlPartyHudTextCache.rendererGen = liveGen;
						gSdlPartyHudTextCache.texture = tex;
						gSdlPartyHudTextCache.texW = atlasW;
						gSdlPartyHudTextCache.texH = atlasH;
						gSdlPartyHudTextCache.logicalW = logicalW;
						gSdlPartyHudTextCache.logicalH = logicalH;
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
			gSdlPartyHudTextCache.logicalW,
			gSdlPartyHudTextCache.logicalH,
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

void DrawPingHudSdl(SDL_Renderer *targetRenderer)
{
	if (targetRenderer == nullptr || HeadlessMode || !gbRunGame || !gbIsClosedRealm || !gbActive || !IsPaletteFadedIn())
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

	const uint64_t liveGen = GetRendererGeneration();
	if (gSdlPingHudTextCache.rendererPtr != targetRenderer || gSdlPingHudTextCache.rendererGen != liveGen) {
		gSdlPingHudTextCache.Reset();
	}

	const bool exocetLoaded = EnsureExocetHudFontLoaded();
	const bool canDrawText = exocetLoaded || ArePartyHudFontsAvailable();
	if (!canDrawText)
		return;

	const std::optional<uint32_t> pingOpt = GetRealmClient().GetPingMs();
	int pingMs = -1;
	char buf[32] {};
	if (pingOpt.has_value()) {
		pingMs = static_cast<int>(std::min<uint32_t>(*pingOpt, static_cast<uint32_t>(std::numeric_limits<int>::max())));
		std::snprintf(buf, sizeof(buf), "Ping: %u ms", static_cast<unsigned>(*pingOpt));
	} else {
		std::snprintf(buf, sizeof(buf), "Ping: --");
	}
	const string_view text(buf);
	const SDL_Color fgColor = GetPingLatencyRgba(pingMs);

	const float renderScale = ComputeHudRenderScale(targetRenderer, logW, logH, exocetLoaded);
	const int scalePct = static_cast<int>(std::lround(renderScale * 100.0F));
	std::string newKey = fmt::format(
	    "{}|{},{},{},{}|{}|{}|{}",
	    text,
	    fgColor.r,
	    fgColor.g,
	    fgColor.b,
	    fgColor.a,
	    scalePct,
	    logW,
	    exocetLoaded ? 1 : 0);

	if (gSdlPingHudTextCache.texture == nullptr || gSdlPingHudTextCache.key != newKey) {
		gSdlPingHudTextCache.Reset();

		int logicalW = 0;
		int logicalH = 0;
		int pxW = 0;
		int pxH = 0;
		if (exocetLoaded && MeasureExocetLine(text, kPingFontPx * renderScale, pxW, pxH)) {
			logicalW = std::min(kTextMaxWidth + 4, std::max(1, static_cast<int>(std::ceil(static_cast<float>(pxW) / renderScale)) + 2));
			logicalH = std::max(kTextLineHeight, static_cast<int>(std::ceil(static_cast<float>(pxH) / renderScale)) + 2);
		} else if (ArePartyHudFontsAvailable()) {
			logicalW = std::min(kTextMaxWidth + 2, std::max(1, GetLineWidth(text, GameFont12, 1) + 2));
			logicalH = kTextLineHeight + 2;
		} else {
			return;
		}

		logicalW = std::min(logicalW, std::max(0, logW - kPingRightMargin));
		logicalH = std::min(logicalH, std::max(0, logH - kPingTopMargin));
		const int atlasW = static_cast<int>(std::ceil(static_cast<float>(logicalW) * renderScale));
		const int atlasH = static_cast<int>(std::ceil(static_cast<float>(logicalH) * renderScale));
		if (logicalW <= 0 || logicalH <= 0 || atlasW <= 0 || atlasH <= 0)
			return;

		std::vector<uint8_t> rgbaPixels(static_cast<size_t>(atlasW) * static_cast<size_t>(atlasH) * 4U, 0);
		RasterizeHudLineRgba(rgbaPixels, atlasW, atlasH, 0, 0, text, kPingFontPx, renderScale, fgColor);

		SDL_Texture *tex = SDL_CreateTexture(
		    targetRenderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, atlasW, atlasH);
		if (tex != nullptr) {
			SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
			SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
#endif
			if (SDL_UpdateTexture(tex, nullptr, rgbaPixels.data(), atlasW * 4) == 0) {
				gSdlPingHudTextCache.rendererPtr = targetRenderer;
				gSdlPingHudTextCache.rendererGen = liveGen;
				gSdlPingHudTextCache.texture = tex;
				gSdlPingHudTextCache.texW = atlasW;
				gSdlPingHudTextCache.texH = atlasH;
				gSdlPingHudTextCache.logicalW = logicalW;
				gSdlPingHudTextCache.logicalH = logicalH;
				gSdlPingHudTextCache.originX = std::max(0, logW - kPingRightMargin - logicalW);
				gSdlPingHudTextCache.originY = kPingTopMargin;
				gSdlPingHudTextCache.key = std::move(newKey);
			} else {
				SDL_DestroyTexture(tex);
			}
		}
	}

	if (gSdlPingHudTextCache.texture != nullptr) {
		const SDL_Rect dstRect {
			gSdlPingHudTextCache.originX,
			gSdlPingHudTextCache.originY,
			gSdlPingHudTextCache.logicalW,
			gSdlPingHudTextCache.logicalH,
		};
		SDL_RenderCopy(targetRenderer, gSdlPingHudTextCache.texture, nullptr, &dstRect);
	}
}
#endif

void ShutdownPartyHudSdl()
{
#ifndef USE_SDL1
	gSdlPartyHudTextCache.Reset();
#endif
}

void ShutdownPingHudSdl()
{
#ifndef USE_SDL1
	gSdlPingHudTextCache.Reset();
#endif
}

} // namespace devilution
