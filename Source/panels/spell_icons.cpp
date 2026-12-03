#include "panels/spell_icons.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#include "engine.h"
#include "engine/assets.hpp"
#include "engine/load_cel.hpp"
#include "engine/load_clx.hpp"
#include "engine/palette.h"
#include "engine/render/clx_render.hpp"
#include "init.h"
#include "player.h"
#include "utils/png.h"
#include "utils/stdcompat/optional.hpp"
#include "utils/surface_to_clx.hpp"

namespace devilution {

namespace {

#ifdef UNPACKED_MPQS
OptionalOwnedClxSpriteList LargeSpellIconsBackground;
OptionalOwnedClxSpriteList SmallSpellIconsBackground;
#endif

OptionalOwnedClxSpriteList SmallSpellIcons;
OptionalOwnedClxSpriteList LargeSpellIcons;

uint8_t SplTransTbl[256];
uint8_t CustomInvalidTransTbl[256];
bool CustomInvalidTransReady = false;
SpellType CurrentSpellTransType = SpellType::Skill;

constexpr int kSmallSpellIconWidth = 37;
constexpr int kSmallSpellIconHeight = 38;
constexpr uint8_t kCustomIconTransparentKey = 255;

enum class CustomClassSkillIconSlot : uint8_t {
	Bulwark,
	Deadeye,
	ArcaneSurge,
	InnerFocus,
	Count,
};

struct CustomIconSpec {
	const char *mpqPath;
	const char *slashPath;
};

constexpr std::array<CustomIconSpec, static_cast<size_t>(CustomClassSkillIconSlot::Count)> kCustomIconSpecs = { {
	{ "assets\\ico-bulwark.png", "assets/ico-bulwark.png" },
	{ "assets\\ico-deadeye.png", "assets/ico-deadeye.png" },
	{ "assets\\ico-a-surge.png", "assets/ico-a-surge.png" },
	{ "assets\\ico-i-focus.png", "assets/ico-i-focus.png" },
} };

struct DownsampledRgbaIcon {
	int width = 0;
	int height = 0;
	std::vector<uint8_t> rgba;
};

struct CustomIconCacheEntry {
	DownsampledRgbaIcon pendingRgba;
	OptionalOwnedClxSpriteList sprite;
};

std::array<CustomIconCacheEntry, static_cast<size_t>(CustomClassSkillIconSlot::Count)> LargeCustomIcons;
std::array<CustomIconCacheEntry, static_cast<size_t>(CustomClassSkillIconSlot::Count)> SmallCustomIcons;

uint32_t ReadSdlSurfacePixel(const SDL_Surface *surface, int x, int y)
{
	const int bpp = surface->format->BytesPerPixel;
	const auto *p = static_cast<const uint8_t *>(surface->pixels) + y * surface->pitch + x * bpp;
	switch (bpp) {
	case 1:
		return *p;
	case 2: {
		uint16_t val = 0;
		std::memcpy(&val, p, sizeof(val));
		return val;
	}
	case 3:
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
		return (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | static_cast<uint32_t>(p[2]);
#else
		return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16);
#endif
	case 4: {
		uint32_t val = 0;
		std::memcpy(&val, p, sizeof(val));
		return val;
	}
	default:
		return 0;
	}
}

bool IsGlobalPaletteReady()
{
	for (int idx = 128; idx < 255; ++idx) {
		if (orig_palette[idx].r != 0 || orig_palette[idx].g != 0 || orig_palette[idx].b != 0)
			return true;
	}
	return false;
}

uint8_t FindClosestGlobalPaletteIndex(uint8_t r, uint8_t g, uint8_t b)
{
	// Index 0 is pure black across every Diablo palette; indices 128..254 are global UI colors
	// shared across Town, Cathedral, Catacombs, Caves, and Hell (255 is reserved for transparency).
	uint8_t bestIndex = 0;
	uint32_t bestDist = static_cast<uint32_t>(2 * static_cast<int>(r) * static_cast<int>(r)
	    + 4 * static_cast<int>(g) * static_cast<int>(g)
	    + 3 * static_cast<int>(b) * static_cast<int>(b));

	for (int idx = 128; idx < 255; ++idx) {
		const int dr = static_cast<int>(r) - static_cast<int>(orig_palette[idx].r);
		const int dg = static_cast<int>(g) - static_cast<int>(orig_palette[idx].g);
		const int db = static_cast<int>(b) - static_cast<int>(orig_palette[idx].b);
		const uint32_t dist = static_cast<uint32_t>(2 * dr * dr + 4 * dg * dg + 3 * db * db);
		if (dist < bestDist) {
			bestDist = dist;
			bestIndex = static_cast<uint8_t>(idx);
			if (dist == 0)
				break;
		}
	}
	return bestIndex;
}

void EnsureCustomInvalidTransTable()
{
	if (CustomInvalidTransReady || !IsGlobalPaletteReady())
		return;

	for (int i = 0; i < 256; ++i)
		CustomInvalidTransTbl[i] = static_cast<uint8_t>(i);
	CustomInvalidTransTbl[0] = 0;
	CustomInvalidTransTbl[255] = 0;

	for (int idx = 128; idx < 255; ++idx) {
		const int lum = (299 * static_cast<int>(orig_palette[idx].r)
		                    + 587 * static_cast<int>(orig_palette[idx].g)
		                    + 114 * static_cast<int>(orig_palette[idx].b))
		    / 1000;
		uint8_t bestGray = 0;
		int bestDiff = lum; // distance to pure black (index 0)
		for (int gIdx = PAL16_GRAY; gIdx < PAL16_GRAY + 15; ++gIdx) {
			const int gLum = (299 * static_cast<int>(orig_palette[gIdx].r)
			                     + 587 * static_cast<int>(orig_palette[gIdx].g)
			                     + 114 * static_cast<int>(orig_palette[gIdx].b))
			    / 1000;
			const int diff = std::abs(lum - gLum);
			if (diff < bestDiff) {
				bestDiff = diff;
				bestGray = static_cast<uint8_t>(gIdx);
			}
		}
		CustomInvalidTransTbl[idx] = bestGray;
	}
	CustomInvalidTransReady = true;
}

DownsampledRgbaIcon LoadAndDownsamplePngIcon(const CustomIconSpec &spec, int dstW, int dstH)
{
	if (dstW <= 0 || dstH <= 0)
		return {};

	auto openValidRw = [](const char *path) -> SDL_RWops * {
		SDL_RWops *rw = OpenAssetAsSdlRwOps(path);
		if (rw != nullptr && SDL_RWsize(rw) <= 0) {
			SDL_RWclose(rw);
			return nullptr;
		}
		return rw;
	};

	SDL_RWops *rwops = openValidRw(spec.mpqPath);
	if (rwops == nullptr)
		rwops = openValidRw(spec.slashPath);
	if (rwops == nullptr)
		return {};

	SDL_Surface *pngSurface = IMG_LoadPNG_RW(rwops);
	SDL_RWclose(rwops);
	if (pngSurface == nullptr || pngSurface->w <= 0 || pngSurface->h <= 0
	    || pngSurface->format == nullptr || pngSurface->pixels == nullptr) {
		if (pngSurface != nullptr)
			SDL_FreeSurface(pngSurface);
		return {};
	}

	const bool needsLock = SDL_MUSTLOCK(pngSurface);
	if (needsLock && SDL_LockSurface(pngSurface) != 0) {
		SDL_FreeSurface(pngSurface);
		return {};
	}

	DownsampledRgbaIcon out;
	out.width = dstW;
	out.height = dstH;
	out.rgba.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4);

	const int srcW = pngSurface->w;
	const int srcH = pngSurface->h;
	for (int dy = 0; dy < dstH; ++dy) {
		const int y0 = (dy * srcH) / dstH;
		const int y1 = std::min(srcH, std::max(y0 + 1, ((dy + 1) * srcH) / dstH));
		for (int dx = 0; dx < dstW; ++dx) {
			const int x0 = (dx * srcW) / dstW;
			const int x1 = std::min(srcW, std::max(x0 + 1, ((dx + 1) * srcW) / dstW));

			uint64_t sumR = 0;
			uint64_t sumG = 0;
			uint64_t sumB = 0;
			uint64_t sumA = 0;
			uint64_t count = 0;
			for (int sy = y0; sy < y1; ++sy) {
				for (int sx = x0; sx < x1; ++sx) {
					const uint32_t pixel = ReadSdlSurfacePixel(pngSurface, sx, sy);
					uint8_t r = 0;
					uint8_t g = 0;
					uint8_t b = 0;
					uint8_t a = 255;
					SDL_GetRGBA(pixel, pngSurface->format, &r, &g, &b, &a);
					sumR += static_cast<uint64_t>(r) * a;
					sumG += static_cast<uint64_t>(g) * a;
					sumB += static_cast<uint64_t>(b) * a;
					sumA += a;
					count++;
				}
			}

			const size_t dstOff = (static_cast<size_t>(dy) * static_cast<size_t>(dstW) + static_cast<size_t>(dx)) * 4;
			const uint8_t avgA = count > 0 ? static_cast<uint8_t>(sumA / count) : 0;
			if (sumA > 0) {
				out.rgba[dstOff + 0] = static_cast<uint8_t>(sumR / sumA);
				out.rgba[dstOff + 1] = static_cast<uint8_t>(sumG / sumA);
				out.rgba[dstOff + 2] = static_cast<uint8_t>(sumB / sumA);
			} else {
				out.rgba[dstOff + 0] = 0;
				out.rgba[dstOff + 1] = 0;
				out.rgba[dstOff + 2] = 0;
			}
			out.rgba[dstOff + 3] = avgA;
		}
	}

	if (needsLock)
		SDL_UnlockSurface(pngSurface);
	SDL_FreeSurface(pngSurface);

	return out;
}

void FinalizeCustomIconSprite(CustomIconCacheEntry &entry)
{
	if (entry.sprite || entry.pendingRgba.rgba.empty() || !IsGlobalPaletteReady())
		return;

	OwnedSurface palSurface(entry.pendingRgba.width, entry.pendingRgba.height);
	for (int y = 0; y < entry.pendingRgba.height; ++y) {
		for (int x = 0; x < entry.pendingRgba.width; ++x) {
			const size_t off = (static_cast<size_t>(y) * static_cast<size_t>(entry.pendingRgba.width) + static_cast<size_t>(x)) * 4;
			const uint8_t r = entry.pendingRgba.rgba[off + 0];
			const uint8_t g = entry.pendingRgba.rgba[off + 1];
			const uint8_t b = entry.pendingRgba.rgba[off + 2];
			const uint8_t a = entry.pendingRgba.rgba[off + 3];
			if (a < 128) {
				palSurface[{ x, y }] = kCustomIconTransparentKey;
			} else {
				palSurface[{ x, y }] = FindClosestGlobalPaletteIndex(r, g, b);
			}
		}
	}

	entry.sprite = SurfaceToClx(palSurface, 1, kCustomIconTransparentKey);
	entry.pendingRgba = {};
}

std::optional<CustomClassSkillIconSlot> GetCustomClassSkillIconSlot(SpellID spell)
{
	switch (spell) {
	case SpellID::ItemRepair:
		return CustomClassSkillIconSlot::Bulwark;
	case SpellID::TrapDisarm:
		return CustomClassSkillIconSlot::Deadeye;
	case SpellID::StaffRecharge:
		return CustomClassSkillIconSlot::ArcaneSurge;
	case SpellID::Search:
		if (CurrentSpellTransType == SpellType::Skill
		    || (CurrentSpellTransType == SpellType::Invalid && MyPlayer != nullptr && MyPlayer->_pClass == HeroClass::Monk)) {
			return CustomClassSkillIconSlot::InnerFocus;
		}
		return std::nullopt;
	default:
		return std::nullopt;
	}
}

bool TryDrawCustomSpellIcon(
    const Surface &out,
    Point position,
    SpellID spell,
    std::array<CustomIconCacheEntry, static_cast<size_t>(CustomClassSkillIconSlot::Count)> &cache)
{
	const auto slot = GetCustomClassSkillIconSlot(spell);
	if (!slot)
		return false;

	CustomIconCacheEntry &entry = cache[static_cast<size_t>(*slot)];
	FinalizeCustomIconSprite(entry);
	if (!entry.sprite)
		return false;

	if (CurrentSpellTransType == SpellType::Invalid) {
		EnsureCustomInvalidTransTable();
		ClxDrawTRN(out, position, (*entry.sprite)[0], CustomInvalidTransReady ? CustomInvalidTransTbl : SplTransTbl);
	} else {
		ClxDrawTRN(out, position, (*entry.sprite)[0], SplTransTbl);
	}
	return true;
}

/** Maps from SpellID to spelicon.cel frame number. */
const uint8_t SpellITbl[] = {
	26,
	0,
	1,
	2,
	3,
	4,
	5,
	6,
	7,
	8,
	27,
	12,
	11,
	17,
	15,
	13,
	17,
	18,
	10,
	19,
	14,
	20,
	22,
	23,
	24,
	21,
	25,
	28,
	36,
	37,
	38,
	41,
	40,
	39,
	9,
	35,
	29,
	50,
	50,
	49,
	45,
	46,
	42,
	44,
	47,
	48,
	43,
	34,
	34,
	34,
	34,
	34,
};

} // namespace

void LoadLargeSpellIcons()
{
	if (!gbIsHellfire) {
#ifdef UNPACKED_MPQS
		LargeSpellIcons = LoadClx("ctrlpan\\spelicon_fg.clx");
		LargeSpellIconsBackground = LoadClx("ctrlpan\\spelicon_bg.clx");
#else
		LargeSpellIcons = LoadCel("ctrlpan\\spelicon", SPLICONLENGTH);
#endif
	} else {
#ifdef UNPACKED_MPQS
		LargeSpellIcons = LoadClx("data\\spelicon_fg.clx");
		LargeSpellIconsBackground = LoadClx("data\\spelicon_bg.clx");
#else
		LargeSpellIcons = LoadCel("data\\spelicon", SPLICONLENGTH);
#endif
	}

	if (!HeadlessMode) {
		for (size_t i = 0; i < LargeCustomIcons.size(); ++i) {
			LargeCustomIcons[i] = {};
			LargeCustomIcons[i].pendingRgba = LoadAndDownsamplePngIcon(kCustomIconSpecs[i], SPLICONLENGTH, SPLICONLENGTH);
			FinalizeCustomIconSprite(LargeCustomIcons[i]);
		}
	}

	SetSpellTrans(SpellType::Skill);
}

void FreeLargeSpellIcons()
{
#ifdef UNPACKED_MPQS
	LargeSpellIconsBackground = std::nullopt;
#endif
	LargeSpellIcons = std::nullopt;
	for (auto &entry : LargeCustomIcons)
		entry = {};
	CustomInvalidTransReady = false;
}

void LoadSmallSpellIcons()
{
#ifdef UNPACKED_MPQS
	SmallSpellIcons = LoadClx("data\\spelli2_fg.clx");
	SmallSpellIconsBackground = LoadClx("data\\spelli2_bg.clx");
#else
	SmallSpellIcons = LoadCel("data\\spelli2", kSmallSpellIconWidth);
#endif

	if (!HeadlessMode) {
		for (size_t i = 0; i < SmallCustomIcons.size(); ++i) {
			SmallCustomIcons[i] = {};
			SmallCustomIcons[i].pendingRgba = LoadAndDownsamplePngIcon(kCustomIconSpecs[i], kSmallSpellIconWidth, kSmallSpellIconHeight);
			FinalizeCustomIconSprite(SmallCustomIcons[i]);
		}
	}
}

void FreeSmallSpellIcons()
{
#ifdef UNPACKED_MPQS
	SmallSpellIconsBackground = std::nullopt;
#endif
	SmallSpellIcons = std::nullopt;
	for (auto &entry : SmallCustomIcons)
		entry = {};
	CustomInvalidTransReady = false;
}

void DrawLargeSpellIcon(const Surface &out, Point position, SpellID spell)
{
#ifdef UNPACKED_MPQS
	ClxDrawTRN(out, position, (*LargeSpellIconsBackground)[0], SplTransTbl);
#endif
	if (TryDrawCustomSpellIcon(out, position, spell, LargeCustomIcons))
		return;
	ClxDrawTRN(out, position, (*LargeSpellIcons)[SpellITbl[static_cast<int8_t>(spell)]], SplTransTbl);
}

void DrawSmallSpellIcon(const Surface &out, Point position, SpellID spell)
{
#ifdef UNPACKED_MPQS
	ClxDrawTRN(out, position, (*SmallSpellIconsBackground)[0], SplTransTbl);
#endif
	if (TryDrawCustomSpellIcon(out, position, spell, SmallCustomIcons))
		return;
	ClxDrawTRN(out, position, (*SmallSpellIcons)[SpellITbl[static_cast<int8_t>(spell)]], SplTransTbl);
}

void DrawLargeSpellIconBorder(const Surface &out, Point position, uint8_t color)
{
	const int width = (*LargeSpellIcons)[0].width();
	const int height = (*LargeSpellIcons)[0].height();
	UnsafeDrawBorder2px(out, Rectangle { Point { position.x, position.y - height + 1 }, Size { width, height } }, color);
}

void DrawSmallSpellIconBorder(const Surface &out, Point position)
{
	const int width = (*SmallSpellIcons)[0].width();
	const int height = (*SmallSpellIcons)[0].height();
	UnsafeDrawBorder2px(out, Rectangle { Point { position.x, position.y - height + 1 }, Size { width, height } }, SplTransTbl[PAL8_YELLOW + 2]);
}

void SetSpellTrans(SpellType t)
{
	CurrentSpellTransType = t;
	if (t == SpellType::Skill) {
		for (int i = 0; i < 128; i++)
			SplTransTbl[i] = i;
	}
	for (int i = 128; i < 256; i++)
		SplTransTbl[i] = i;
	SplTransTbl[255] = 0;

	switch (t) {
	case SpellType::Spell:
		SplTransTbl[PAL8_YELLOW] = PAL16_BLUE + 1;
		SplTransTbl[PAL8_YELLOW + 1] = PAL16_BLUE + 3;
		SplTransTbl[PAL8_YELLOW + 2] = PAL16_BLUE + 5;
		for (int i = PAL16_BLUE; i < PAL16_BLUE + 16; i++) {
			SplTransTbl[PAL16_BEIGE - PAL16_BLUE + i] = i;
			SplTransTbl[PAL16_YELLOW - PAL16_BLUE + i] = i;
			SplTransTbl[PAL16_ORANGE - PAL16_BLUE + i] = i;
		}
		break;
	case SpellType::Scroll:
		SplTransTbl[PAL8_YELLOW] = PAL16_BEIGE + 1;
		SplTransTbl[PAL8_YELLOW + 1] = PAL16_BEIGE + 3;
		SplTransTbl[PAL8_YELLOW + 2] = PAL16_BEIGE + 5;
		for (int i = PAL16_BEIGE; i < PAL16_BEIGE + 16; i++) {
			SplTransTbl[PAL16_YELLOW - PAL16_BEIGE + i] = i;
			SplTransTbl[PAL16_ORANGE - PAL16_BEIGE + i] = i;
		}
		break;
	case SpellType::Charges:
		SplTransTbl[PAL8_YELLOW] = PAL16_ORANGE + 1;
		SplTransTbl[PAL8_YELLOW + 1] = PAL16_ORANGE + 3;
		SplTransTbl[PAL8_YELLOW + 2] = PAL16_ORANGE + 5;
		for (int i = PAL16_ORANGE; i < PAL16_ORANGE + 16; i++) {
			SplTransTbl[PAL16_BEIGE - PAL16_ORANGE + i] = i;
			SplTransTbl[PAL16_YELLOW - PAL16_ORANGE + i] = i;
		}
		break;
	case SpellType::Invalid:
		SplTransTbl[PAL8_YELLOW] = PAL16_GRAY + 1;
		SplTransTbl[PAL8_YELLOW + 1] = PAL16_GRAY + 3;
		SplTransTbl[PAL8_YELLOW + 2] = PAL16_GRAY + 5;
		for (int i = PAL16_GRAY; i < PAL16_GRAY + 15; i++) {
			SplTransTbl[PAL16_BEIGE - PAL16_GRAY + i] = i;
			SplTransTbl[PAL16_YELLOW - PAL16_GRAY + i] = i;
			SplTransTbl[PAL16_ORANGE - PAL16_GRAY + i] = i;
		}
		SplTransTbl[PAL16_BEIGE + 15] = 0;
		SplTransTbl[PAL16_YELLOW + 15] = 0;
		SplTransTbl[PAL16_ORANGE + 15] = 0;
		break;
	case SpellType::Skill:
		break;
	}
}

} // namespace devilution
