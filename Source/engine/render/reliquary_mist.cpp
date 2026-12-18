/**
 * @file reliquary_mist.cpp
 *
 * Client-side volumetric floor mist for the Reliquary (levels 17 and 18).
 *
 * Architecture summary:
 * 1. Unconditionally stable 112x112 double-buffered 4-neighbor diffusion
 *    (k_open = 0.18f, k_grate = 0.05f, k_wall/closed_door = 0.0f => 1 - sum(k) >= 0.28f >= 0),
 *    stepped at ~12 Hz with pause-safe clamped dt and zero GenerateRnd() calls.
 * 2. Half-logical-res 32-bit RGBA mist rasterization with static deterministic tileable
 *    3-octave noise LUT, dual-layer counter-drifting advection, density-gradient doorway flow,
 *    6-10 px upward wisps, live D1 tile light & dFlags LOS/Explored gating, isometric wall
 *    rowDepth occlusion, and knee-level entity/pillar/sarcophagus silhouette feathering.
 * 3. Zero-artifact 3-layer SDL2 presentation strictly between dungeon world and ALL 8-bit/SDL2 UI:
 *    Layer 1: baseTexture (pure world viewport + bottom panel)
 *    Layer 2: half-res mistTex_ (RGBA32, linear scale, SDL_BLENDMODE_BLEND)
 *    Layer 3: full-res uiTex_ (RGBA32, nearest scale, preserving opaque index-0 black UI and
 *             exact stacked DrawHalfTransparentRectTo darkening)
 *    Followed by RenderVirtualGamepad() and DrawPartyHudSdl() strictly on top.
 */
#include "engine/render/reliquary_mist.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <queue>
#include <vector>

#include <SDL.h>

#include "diablo.h"
#include "engine/dx.h"
#include "engine/palette.h"
#include "engine/render/cosmetic_rng.hpp"
#include "engine/render/scrollrt.h"
#include "engine/trn.hpp"
#include "gmenu.h"
#include "levels/gendung.h"
#include "levels/reliquary_wfc.h"
#include "lighting.h"
#include "missiles.h"
#include "monster.h"
#include "objects.h"
#include "options.h"
#include "player.h"
#include "utils/clx_decode.hpp"
#include "utils/display.h"

namespace devilution {

ReliquaryMistCaptureMode gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::None;
bool gReliquaryMistWorldPassActive = false;

namespace {

constexpr int16_t kDepthUnset = std::numeric_limits<int16_t>::min();
constexpr uint8_t kUiMaskWorld = 0;
constexpr uint8_t kUiMaskMaxTransPasses = 7;
constexpr uint8_t kUiMaskOpaque = 255;

constexpr int kDirDx[4] = { 0, 1, 0, -1 };
constexpr int kDirDy[4] = { -1, 0, 1, 0 };

float SmoothStep01(float t) noexcept
{
	return t * t * (3.0F - 2.0F * t);
}

float EvalPeriodicOctave(float x, float y, int period, uint32_t seed) noexcept
{
	const int mask = period - 1;
	const float fx = x * static_cast<float>(period);
	const float fy = y * static_cast<float>(period);
	const int ix0 = static_cast<int>(std::floor(fx));
	const int iy0 = static_cast<int>(std::floor(fy));
	const float tx = SmoothStep01(fx - static_cast<float>(ix0));
	const float ty = SmoothStep01(fy - static_cast<float>(iy0));

	const uint32_t x0 = static_cast<uint32_t>(ix0 & mask);
	const uint32_t x1 = static_cast<uint32_t>((ix0 + 1) & mask);
	const uint32_t y0 = static_cast<uint32_t>(iy0 & mask);
	const uint32_t y1 = static_cast<uint32_t>((iy0 + 1) & mask);

	auto lattice = [seed](uint32_t lx, uint32_t ly) -> float {
		const uint32_t h = CosmeticHashLattice(lx, ly, seed);
		return static_cast<float>(h & 0xFFFFU) * (1.0F / 65535.0F);
	};

	const float v00 = lattice(x0, y0);
	const float v10 = lattice(x1, y0);
	const float v01 = lattice(x0, y1);
	const float v11 = lattice(x1, y1);

	const float vx0 = v00 + (v10 - v00) * tx;
	const float vx1 = v01 + (v11 - v01) * tx;
	return vx0 + (vx1 - vx0) * ty;
}

constexpr int kPuffCount = 4;
constexpr int kPuffW = 36; // 36 half-res px = 72 logical px
constexpr int kPuffH = 20; // 20 half-res px = 40 logical px
constexpr uint8_t kPeakMistAlpha = 126;

// Pre-baked deterministic wispy cloud puff alpha templates (zero GenerateRnd()).
std::array<std::array<uint8_t, kPuffW * kPuffH>, kPuffCount> gPuffAlpha {};
std::array<std::array<uint8_t, kPuffH>, kPuffCount> gPuffRowMin {};
std::array<std::array<uint8_t, kPuffH>, kPuffCount> gPuffRowMax {};
std::array<float, 256> gSinLut {};

// Pre-baked 256-entry RGBA32 soft-shoulder tone-mapped color LUTs (packed as R, G, B, A bytes).
// Index 0..255 maps accumulated puff scalar to final RGBA32 pixel with peak alpha <= kPeakMistAlpha.
std::array<std::array<uint8_t, 4>, 256> gColorLutL1 {};
std::array<std::array<uint8_t, 4>, 256> gColorLutL2 {};
std::array<std::array<uint8_t, 4>, 256> gColorLutL1Red {};
std::array<std::array<uint8_t, 4>, 256> gColorLutL2Red {};
bool gPuffAssetsInitialized = false;

inline float FastSinTurns(float turns) noexcept
{
	const float scaled = turns * 256.0F;
	const int idx = static_cast<int>(scaled) & 255;
	return gSinLut[static_cast<size_t>(idx)];
}

inline float FastCosTurns(float turns) noexcept
{
	const float scaled = turns * 256.0F;
	const int idx = (static_cast<int>(scaled) + 64) & 255;
	return gSinLut[static_cast<size_t>(idx)];
}

void BuildColorLut(
    std::array<std::array<uint8_t, 4>, 256> &lut,
    float baseR,
    float baseG,
    float baseB,
    float hiR,
    float hiG,
    float hiB,
    bool redBack) noexcept
{
	lut[0] = { 0, 0, 0, 0 };
	for (size_t i = 1; i < 256; ++i) {
		const float acc = static_cast<float>(i);
		// Soft-shoulder exponential tone map prevents overlapping puffs from clipping into flat blobs.
		const float norm = 1.0F - std::exp(-acc * (1.0F / 48.0F));
		const float alphaF = std::clamp(norm * static_cast<float>(kPeakMistAlpha), 0.0F, static_cast<float>(kPeakMistAlpha));
		const float hiMix = norm * norm;
		float r = baseR + (hiR - baseR) * hiMix;
		float g = baseG + (hiG - baseG) * hiMix;
		float b = baseB + (hiB - baseB) * hiMix;
		if (redBack) {
			const float luma = r * 0.30F + g * 0.59F + b * 0.11F;
			r = std::min(255.0F, luma * 0.85F);
			g = luma * 0.16F;
			b = luma * 0.14F;
		}
		lut[i] = {
			static_cast<uint8_t>(std::clamp(r + 0.5F, 0.0F, 255.0F)),
			static_cast<uint8_t>(std::clamp(g + 0.5F, 0.0F, 255.0F)),
			static_cast<uint8_t>(std::clamp(b + 0.5F, 0.0F, 255.0F)),
			static_cast<uint8_t>(alphaF + 0.5F),
		};
	}
}

void EnsureNoiseLutInitialized() noexcept
{
	if (gPuffAssetsInitialized) {
		return;
	}

	for (size_t i = 0; i < 256; ++i) {
		gSinLut[i] = std::sin(static_cast<float>(i) * (6.2831853F / 256.0F));
	}

	constexpr std::array<uint32_t, kPuffCount> kSeeds = {
		0x52454C31U,
		0x4D495354U,
		0x5641554CU,
		0x57495350U,
	};

	for (int t = 0; t < kPuffCount; ++t) {
		const uint32_t seed = kSeeds[static_cast<size_t>(t)];
		const float ox = static_cast<float>(t) * 0.31F;
		const float oy = static_cast<float>(t) * 0.19F;
		std::array<float, kPuffW * kPuffH> rawVals {};
		float maxVal = 1.0e-5F;

		for (int y = 0; y < kPuffH; ++y) {
			const float ey = (static_cast<float>(y) + 0.5F - static_cast<float>(kPuffH) * 0.5F)
			    / (static_cast<float>(kPuffH) * 0.5F);
			const float ny = (static_cast<float>(y) + 0.5F) / static_cast<float>(kPuffH);
			// Slightly denser lower floor coil, wispier rising crest.
			const float vertWeight = 0.80F + 0.20F * SmoothStep01(ny);

			for (int x = 0; x < kPuffW; ++x) {
				const float ex = (static_cast<float>(x) + 0.5F - static_cast<float>(kPuffW) * 0.5F)
				    / (static_cast<float>(kPuffW) * 0.5F);
				const float r2 = ex * ex + ey * ey;
				float val = 0.0F;
				if (r2 < 1.0F) {
					float radial = 1.0F - r2;
					radial *= radial; // Strict 0 at ellipse boundary with smooth C1 fade.

					const float nx = (static_cast<float>(x) + 0.5F) / static_cast<float>(kPuffW);
					// Mild domain warp forms curling tendrils instead of static circles.
					const float warpX = (EvalPeriodicOctave(nx + ox, ny + oy, 4, seed ^ 0x1111U) - 0.5F) * 0.28F;
					const float warpY = (EvalPeriodicOctave(nx + oy, ny + ox, 4, seed ^ 0x2222U) - 0.5F) * 0.22F;
					const float u = nx * 1.15F + warpX + ox;
					const float v = ny * 0.90F + warpY + oy;

					const float o1 = EvalPeriodicOctave(u, v, 2, seed);
					const float o2 = EvalPeriodicOctave(u, v, 4, seed ^ 0xA5A5U);
					const float o3 = EvalPeriodicOctave(u, v, 8, seed ^ 0x5A5AU);
					const float fbm = o1 * 0.64F + o2 * 0.26F + o3 * 0.10F;

					// High-contrast carving threshold leaves transparent air gaps inside each puff.
					const float wisp = SmoothStep01(std::clamp((fbm - 0.46F) * 2.15F, 0.0F, 1.0F));
					val = radial * wisp * vertWeight;
					if (val > maxVal) {
						maxVal = val;
					}
				}
				rawVals[static_cast<size_t>(y * kPuffW + x)] = val;
			}
		}

		// One-time 3x3 Gaussian smoothing pass eliminates steep single-pixel jumps inside puffs.
		std::array<float, kPuffW * kPuffH> blurred {};
		for (int y = 0; y < kPuffH; ++y) {
			const float ey = (static_cast<float>(y) + 0.5F - static_cast<float>(kPuffH) * 0.5F)
			    / (static_cast<float>(kPuffH) * 0.5F);
			for (int x = 0; x < kPuffW; ++x) {
				const float ex = (static_cast<float>(x) + 0.5F - static_cast<float>(kPuffW) * 0.5F)
				    / (static_cast<float>(kPuffW) * 0.5F);
				if (ex * ex + ey * ey >= 1.0F) {
					continue;
				}
				float sum = 0.0F;
				float wSum = 0.0F;
				for (int ky = -1; ky <= 1; ++ky) {
					const int sy = y + ky;
					if (sy < 0 || sy >= kPuffH) {
						continue;
					}
					const float wy = (ky == 0) ? 2.0F : 1.0F;
					for (int kx = -1; kx <= 1; ++kx) {
						const int sx = x + kx;
						if (sx < 0 || sx >= kPuffW) {
							continue;
						}
						const float w = wy * ((kx == 0) ? 2.0F : 1.0F);
						sum += rawVals[static_cast<size_t>(sy * kPuffW + sx)] * w;
						wSum += w;
					}
				}
				blurred[static_cast<size_t>(y * kPuffW + x)] = (wSum > 0.0F) ? (sum / wSum) : 0.0F;
			}
		}

		// Secondary 1D horizontal [1, 2, 1]/4 pass keeps horizontal puff transitions silky under 1/48 tone-mapping.
		std::array<float, kPuffW * kPuffH> hSmooth {};
		maxVal = 1.0e-5F;
		for (int y = 0; y < kPuffH; ++y) {
			for (int x = 0; x < kPuffW; ++x) {
				const float ll = (x > 1) ? blurred[static_cast<size_t>(y * kPuffW + (x - 2))] : 0.0F;
				const float l = (x > 0) ? blurred[static_cast<size_t>(y * kPuffW + (x - 1))] : 0.0F;
				const float c = blurred[static_cast<size_t>(y * kPuffW + x)];
				const float r = (x + 1 < kPuffW) ? blurred[static_cast<size_t>(y * kPuffW + (x + 1))] : 0.0F;
				const float rr = (x + 2 < kPuffW) ? blurred[static_cast<size_t>(y * kPuffW + (x + 2))] : 0.0F;
				const float v = (ll + 2.0F * l + 2.0F * c + 2.0F * r + rr) * 0.125F;
				hSmooth[static_cast<size_t>(y * kPuffW + x)] = v;
				if (v > maxVal) {
					maxVal = v;
				}
			}
		}

		const float invMax = 255.0F / maxVal;
		for (int y = 0; y < kPuffH; ++y) {
			uint8_t rMin = kPuffW;
			uint8_t rMax = 0;
			for (int x = 0; x < kPuffW; ++x) {
				const int ai = static_cast<int>(hSmooth[static_cast<size_t>(y * kPuffW + x)] * invMax + 0.5F);
				const uint8_t a = (ai < 8) ? 0 : static_cast<uint8_t>(std::clamp(ai, 0, 255));
				gPuffAlpha[static_cast<size_t>(t)][static_cast<size_t>(y * kPuffW + x)] = a;
				if (a > 0) {
					if (static_cast<uint8_t>(x) < rMin) {
						rMin = static_cast<uint8_t>(x);
					}
					rMax = static_cast<uint8_t>(x + 1);
				}
			}
			gPuffRowMin[static_cast<size_t>(t)][static_cast<size_t>(y)] = rMin;
			gPuffRowMax[static_cast<size_t>(t)][static_cast<size_t>(y)] = rMax;
		}
	}

	// L1 (Reliquary 1): warm pale dusty amber-ash (r > b); L2 (Reliquary 2): cool pale silver-blue (b > r).
	BuildColorLut(gColorLutL1, 196.0F, 186.0F, 172.0F, 234.0F, 224.0F, 208.0F, false);
	BuildColorLut(gColorLutL2, 164.0F, 190.0F, 224.0F, 210.0F, 230.0F, 250.0F, false);
	BuildColorLut(gColorLutL1Red, 196.0F, 186.0F, 172.0F, 234.0F, 224.0F, 208.0F, true);
	BuildColorLut(gColorLutL2Red, 164.0F, 190.0F, 224.0F, 210.0F, 230.0F, 250.0F, true);

	gPuffAssetsInitialized = true;
}

inline float HashToUnit01(int x, int y, uint32_t seed) noexcept
{
	const uint32_t h = CosmeticHashLattice(static_cast<uint32_t>(x), static_cast<uint32_t>(y), seed);
	return static_cast<float>(h & 0xFFFFU) * (1.0F / 65535.0F);
}

struct MistRepulsor {
	float wx = 0.0F;
	float wy = 0.0F;
	float radiusSq = 0.0F;
	float invRadius = 0.0F;
	float pushTiles = 0.0F;
	float minAlpha = 1.0F;
};

struct MistState {
	// Double-buffered 112x112 diffusion grids
	std::array<std::array<float, MAXDUNY>, MAXDUNX> densityA {};
	std::array<std::array<float, MAXDUNY>, MAXDUNX> densityB {};
	std::array<std::array<float, MAXDUNY>, MAXDUNX> smoothLight {};
	std::array<std::array<uint8_t, MAXDUNY>, MAXDUNX> vaultMask {};
	bool useBufferB = false;

	// Track player & monster tiles for subtle macro wake + smooth repulsion fade
	std::array<Point, MAX_PLRS> prevPlayerTile {};
	std::array<bool, MAX_PLRS> prevPlayerTileValid {};
	std::array<float, MAX_PLRS> playerRepel {};
	std::array<Point, MaxMonsters> prevMonsterTile {};
	std::array<bool, MaxMonsters> prevMonsterTileValid {};
	std::array<float, MaxMonsters> monsterRepel {};
	std::vector<MistRepulsor> repulsors;

	// Pause-safe visual clock & fixed-rate accumulator
	PauseSafeVisualClock clock {};
	uint32_t simAccumMs = 0;
	bool ambientReplenishEnabled = false;
	bool levelInitialized = false;

	// Current world pass camera & capture metadata
	int logicalW = 0;
	int viewportH = 0;
	int halfW = 0;
	int halfH = 0;
	Point startTile {};
	Displacement startOffset {};
	bool zoomed = false;
	int zoomOffsetX = 0;
	int16_t activeDepth = 0;
	int activeFootY = 0;

	// Half-res occlusion buffers, scalar accumulation buffer, & RGBA32 mist output
	std::vector<int16_t> wallDepthBuf;
	std::vector<int16_t> cutawayDepthBuf;
	std::vector<uint8_t> silhouetteOcclBuf;
	std::vector<int16_t> silhouetteDepthBuf;
	std::vector<uint16_t> accumBuf;
	std::vector<uint8_t> mistRgba;

	// Full-res world snapshot, UI mask, and RGBA32 UI overlay
	std::vector<uint8_t> worldSnapshot8;
	std::vector<uint8_t> uiMask;
	std::vector<uint8_t> uiRgba;

	bool redBackApplied = false;
	bool frameReady = false;

#ifndef USE_SDL1
	SDL_Renderer *cachedRenderer = nullptr;
	uint64_t cachedRendererGen = 0;
	SDL_Texture *cachedBaseTexture = nullptr;
	SDL_Texture *mistTex = nullptr;
	int mistTexW = 0;
	int mistTexH = 0;
	SDL_Texture *uiTex = nullptr;
	int uiTexW = 0;
	int uiTexH = 0;
#endif
};

MistState gMist;

inline std::array<std::array<float, MAXDUNY>, MAXDUNX> &CurrentDensity() noexcept
{
	return gMist.useBufferB ? gMist.densityB : gMist.densityA;
}

inline std::array<std::array<float, MAXDUNY>, MAXDUNX> &NextDensity() noexcept
{
	return gMist.useBufferB ? gMist.densityA : gMist.densityB;
}

inline const std::array<std::array<float, MAXDUNY>, MAXDUNX> &CurrentDensityConst() noexcept
{
	return gMist.useBufferB ? gMist.densityB : gMist.densityA;
}

inline const std::array<std::array<float, MAXDUNY>, MAXDUNX> &PrevDensityConst() noexcept
{
	return gMist.useBufferB ? gMist.densityA : gMist.densityB;
}

inline bool IsTileVisibilityAllowed(Point tile) noexcept
{
	if (!InDungeonBounds(tile)) {
		return false;
	}
	if (!HasAllOf(dFlags[tile.x][tile.y], DungeonFlag::Explored | DungeonFlag::Lit)) {
		return false;
	}
	return static_cast<int>(dLight[tile.x][tile.y]) < static_cast<int>(LightsMax);
}

inline float SampleTileLightFactor(Point tile) noexcept
{
	if (!IsTileVisibilityAllowed(tile)) {
		return 0.0F;
	}
	const int rawLight = std::clamp(static_cast<int>(dLight[tile.x][tile.y]), 0, static_cast<int>(LightsMax));
	const float linear = 1.0F - static_cast<float>(rawLight) / static_cast<float>(LightsMax);
	// Gentle response curve keeps lit mist glowing while dim torch-edge corners remain atmospheric.
	return linear * (0.55F + 0.45F * linear);
}

void SyncSmoothLightImmediate() noexcept
{
	for (int x = 0; x < MAXDUNX; ++x) {
		for (int y = 0; y < MAXDUNY; ++y) {
			gMist.smoothLight[x][y] = SampleTileLightFactor({ x, y });
		}
	}
}

void UpdateSmoothLight(uint32_t dtMs) noexcept
{
	if (dtMs == 0) {
		return;
	}
	const float dtSec = static_cast<float>(dtMs) * 0.001F;
	// Smooth ~160ms fade-in / ~240ms fade-out prevents 1-frame tile popping when LOS or dLight steps.
	const float alphaIn = 1.0F - std::exp(-dtSec * (1.0F / 0.16F));
	const float alphaOut = 1.0F - std::exp(-dtSec * (1.0F / 0.24F));
	for (int x = 0; x < MAXDUNX; ++x) {
		for (int y = 0; y < MAXDUNY; ++y) {
			const float target = SampleTileLightFactor({ x, y });
			float cur = gMist.smoothLight[x][y];
			const float diff = target - cur;
			if (std::fabs(diff) < 1.0e-4F) {
				gMist.smoothLight[x][y] = target;
			} else {
				gMist.smoothLight[x][y] = cur + diff * ((diff > 0.0F) ? alphaIn : alphaOut);
			}
		}
	}
}

void EnsureBuffersSized(int logicalW, int viewportH)
{
	const int clampedW = std::max(0, logicalW);
	const int clampedH = std::max(0, viewportH);
	const int halfW = (clampedW + 1) / 2;
	const int halfH = (clampedH + 1) / 2;

	gMist.logicalW = clampedW;
	gMist.viewportH = clampedH;
	gMist.halfW = halfW;
	gMist.halfH = halfH;

	const size_t halfPixels = static_cast<size_t>(halfW) * static_cast<size_t>(halfH);
	const size_t fullPixels = static_cast<size_t>(clampedW) * static_cast<size_t>(clampedH);

	if (gMist.wallDepthBuf.size() != halfPixels) {
		gMist.wallDepthBuf.resize(halfPixels);
		gMist.cutawayDepthBuf.resize(halfPixels);
		gMist.silhouetteOcclBuf.resize(halfPixels);
		gMist.silhouetteDepthBuf.resize(halfPixels);
		gMist.accumBuf.resize(halfPixels);
		gMist.mistRgba.resize(halfPixels * 4U);
	}
	if (gMist.worldSnapshot8.size() != fullPixels) {
		gMist.worldSnapshot8.resize(fullPixels);
		gMist.uiMask.resize(fullPixels);
		gMist.uiRgba.resize(fullPixels * 4U);
	}
}

bool ResolveSurfaceOriginInPalSurface(const Surface &out, int &outOriginX, int &outOriginY) noexcept
{
	if (PalSurface == nullptr || PalSurface->pixels == nullptr || out.begin() == nullptr) {
		return false;
	}
	const auto *palBase = static_cast<const uint8_t *>(PalSurface->pixels);
	const ptrdiff_t palSize = static_cast<ptrdiff_t>(PalSurface->pitch) * static_cast<ptrdiff_t>(PalSurface->h);
	const ptrdiff_t offset = out.begin() - palBase;
	if (offset < 0 || offset >= palSize || PalSurface->pitch <= 0) {
		return false;
	}
	outOriginY = static_cast<int>(offset / PalSurface->pitch);
	outOriginX = static_cast<int>(offset % PalSurface->pitch);
	return true;
}

inline void RecordWallDepthSpanHalfRes(int outX0, int outX1, int outY) noexcept
{
	if (outX1 <= outX0) {
		return;
	}
	const int logicalY = gMist.zoomed ? (outY * 2) : outY;
	if (logicalY < 0 || logicalY >= gMist.viewportH) {
		return;
	}
	const int hy = logicalY >> 1;
	if (hy < 0 || hy >= gMist.halfH) {
		return;
	}

	const int logicalX0 = gMist.zoomed ? (gMist.zoomOffsetX + outX0 * 2) : outX0;
	const int logicalX1 = gMist.zoomed ? (gMist.zoomOffsetX + outX1 * 2) : outX1;
	const int hx0 = std::max(0, logicalX0 >> 1);
	const int hx1 = std::min(gMist.halfW, (logicalX1 + 1) >> 1);
	if (hx0 >= hx1) {
		return;
	}

	int16_t *row = gMist.wallDepthBuf.data() + static_cast<size_t>(hy) * static_cast<size_t>(gMist.halfW);
	const int16_t depth = gMist.activeDepth;
	for (int hx = hx0; hx < hx1; ++hx) {
		if (depth > row[hx]) {
			row[hx] = depth;
		}
	}
}

inline void RecordCutawayDepthSpanHalfRes(int outX0, int outX1, int outY) noexcept
{
	if (outX1 <= outX0) {
		return;
	}
	const int logicalY = gMist.zoomed ? (outY * 2) : outY;
	if (logicalY < 0 || logicalY >= gMist.viewportH) {
		return;
	}
	const int hy = logicalY >> 1;
	if (hy < 0 || hy >= gMist.halfH) {
		return;
	}

	const int logicalX0 = gMist.zoomed ? (gMist.zoomOffsetX + outX0 * 2) : outX0;
	const int logicalX1 = gMist.zoomed ? (gMist.zoomOffsetX + outX1 * 2) : outX1;
	const int hx0 = std::max(0, logicalX0 >> 1);
	const int hx1 = std::min(gMist.halfW, (logicalX1 + 1) >> 1);
	if (hx0 >= hx1) {
		return;
	}

	int16_t *row = gMist.cutawayDepthBuf.data() + static_cast<size_t>(hy) * static_cast<size_t>(gMist.halfW);
	const int16_t depth = gMist.activeDepth;
	for (int hx = hx0; hx < hx1; ++hx) {
		if (depth > row[hx]) {
			row[hx] = depth;
		}
	}
}

inline void RecordSilhouetteSpanHalfRes(int outX0, int outX1, int outY) noexcept
{
	if (outX1 <= outX0) {
		return;
	}
	const int zoomScale = gMist.zoomed ? 2 : 1;
	const uint8_t occl = ComputeReliquaryMistKneeOcclusion(outY, gMist.activeFootY, zoomScale);
	if (occl == 0) {
		return;
	}

	const int logicalY = gMist.zoomed ? (outY * 2) : outY;
	if (logicalY < 0 || logicalY >= gMist.viewportH) {
		return;
	}
	const int hy = logicalY >> 1;
	if (hy < 0 || hy >= gMist.halfH) {
		return;
	}

	const int logicalX0 = gMist.zoomed ? (gMist.zoomOffsetX + outX0 * 2) : outX0;
	const int logicalX1 = gMist.zoomed ? (gMist.zoomOffsetX + outX1 * 2) : outX1;
	const int hx0 = std::max(0, logicalX0 >> 1);
	const int hx1 = std::min(gMist.halfW, (logicalX1 + 1) >> 1);
	if (hx0 >= hx1) {
		return;
	}

	const size_t rowOffset = static_cast<size_t>(hy) * static_cast<size_t>(gMist.halfW);
	uint8_t *occlRow = gMist.silhouetteOcclBuf.data() + rowOffset;
	int16_t *depthRow = gMist.silhouetteDepthBuf.data() + rowOffset;
	const int16_t depth = gMist.activeDepth;
	for (int hx = hx0; hx < hx1; ++hx) {
		if (depth > depthRow[hx]) {
			depthRow[hx] = depth;
			occlRow[hx] = occl;
		} else if (depth == depthRow[hx] && occl > occlRow[hx]) {
			occlRow[hx] = occl;
		}
	}
}

inline void StampUiMaskOpaqueSpan(int palX0, int palX1, int palY) noexcept
{
	if (palY < 0 || palY >= gMist.viewportH) {
		return;
	}
	const int x0 = std::max(0, palX0);
	const int x1 = std::min(gMist.logicalW, palX1);
	if (x0 >= x1) {
		return;
	}
	uint8_t *row = gMist.uiMask.data() + static_cast<size_t>(palY) * static_cast<size_t>(gMist.logicalW);
	std::memset(row + x0, kUiMaskOpaque, static_cast<size_t>(x1 - x0));
}

inline void StampUiMaskOpaquePixel(int palX, int palY) noexcept
{
	if (palX < 0 || palX >= gMist.logicalW || palY < 0 || palY >= gMist.viewportH) {
		return;
	}
	gMist.uiMask[static_cast<size_t>(palY) * static_cast<size_t>(gMist.logicalW) + static_cast<size_t>(palX)] = kUiMaskOpaque;
}

void StepDiffusionOnly(bool applyVaultReplenish) noexcept
{
	const auto &src = CurrentDensityConst();
	auto &dst = NextDensity();

	// Pre-classify permeability per tile once for this step so all 4-neighbor edges are consistent.
	std::array<std::array<float, MAXDUNY>, MAXDUNX> perm {};
	for (int x = 0; x < MAXDUNX; ++x) {
		for (int y = 0; y < MAXDUNY; ++y) {
			perm[x][y] = GetReliquaryMistTilePermeability({ x, y });
		}
	}

	const float decayScale = 1.0F - kReliquaryMistDecayPerStep;

	for (int x = 0; x < MAXDUNX; ++x) {
		for (int y = 0; y < MAXDUNY; ++y) {
			const float pSelf = perm[x][y];
			if (pSelf <= 0.0F) {
				dst[x][y] = 0.0F;
				continue;
			}

			float sumK = 0.0F;
			float sumNeighbor = 0.0F;
			for (int d = 0; d < 4; ++d) {
				const int nx = x + kDirDx[d];
				const int ny = y + kDirDy[d];
				if (nx < 0 || nx >= MAXDUNX || ny < 0 || ny >= MAXDUNY) {
					continue;
				}
				const float pNeigh = perm[nx][ny];
				if (pNeigh <= 0.0F) {
					continue;
				}
				// Edge permeability k = min(pSelf, pNeigh) <= 0.18f => 1 - sum(k) >= 0.28f >= 0.
				const float k = std::min(pSelf, pNeigh);
				sumK += k;
				sumNeighbor += k * src[nx][ny];
			}

			const float selfWeight = 1.0F - sumK;
			float nextVal = selfWeight * src[x][y] + sumNeighbor;

			const float ambientFloor = (currlevel == kReliquaryLevel2)
			    ? kReliquaryMistHallwayAmbientFloorL2
			    : kReliquaryMistHallwayAmbientFloorL1;

			if (applyVaultReplenish && pSelf >= kReliquaryMistOpenTransfer && gMist.vaultMask[x][y] == 0 && gMist.ambientReplenishEnabled) {
				// Gentle ambient drift: spilled mist above ambientFloor decays smoothly back to baseline,
				// while burned/displaced pockets stay clear briefly and refill organically instead of dying to 0.
				if (nextVal > ambientFloor) {
					nextVal = ambientFloor + (nextVal - ambientFloor) * decayScale;
				} else if (nextVal < ambientFloor) {
					nextVal += kReliquaryMistHallwayReplenishRate * (ambientFloor - nextVal);
				}
			} else {
				// Mild dissipation over time so spilled mist naturally thins out.
				nextVal *= decayScale;

				// Stronger replenishment strictly inside vault chambers so sealed rooms stay visibly pressurized.
				if (applyVaultReplenish && gMist.vaultMask[x][y] != 0 && pSelf >= kReliquaryMistOpenTransfer) {
					nextVal += kReliquaryMistVaultReplenishRate * (kReliquaryMistVaultTargetDensity - nextVal);
				}
			}

			dst[x][y] = std::clamp(nextVal, 0.0F, 1.0F);
		}
	}

	gMist.useBufferB = !gMist.useBufferB;
}

void DisplaceTileMist(std::array<std::array<float, MAXDUNY>, MAXDUNX> &cur, Point tile, float fraction, float pushRatio, int moveDx, int moveDy) noexcept
{
	if (!InDungeonBounds(tile) || ClassifyReliquaryMistTile(tile) != ReliquaryMistTileKind::Open) {
		return;
	}
	const float centerVal = cur[tile.x][tile.y];
	if (centerVal <= 0.001F) {
		return;
	}
	const float displaced = centerVal * fraction;
	cur[tile.x][tile.y] = std::max(0.0F, centerVal - displaced);

	float weights[4] {};
	float totalWeight = 0.0F;
	const bool hasDir = (moveDx != 0 || moveDy != 0);
	for (int d = 0; d < 4; ++d) {
		const Point n { tile.x + kDirDx[d], tile.y + kDirDy[d] };
		if (InDungeonBounds(n) && ClassifyReliquaryMistTile(n) == ReliquaryMistTileKind::Open) {
			float w = 1.0F;
			if (hasDir) {
				// Gentle lateral bias perpendicular to travel keeps the macro diffusion field smooth.
				const int dot = kDirDx[d] * moveDx + kDirDy[d] * moveDy;
				if (dot == 0) {
					w = 1.35F;
				} else if (dot > 0) {
					w = 0.85F;
				} else {
					w = 0.65F;
				}
			}
			weights[d] = w;
			totalWeight += w;
		}
	}
	if (totalWeight > 0.0F) {
		const float invTotal = (displaced * pushRatio) / totalWeight;
		for (int d = 0; d < 4; ++d) {
			if (weights[d] > 0.0F) {
				const Point n { tile.x + kDirDx[d], tile.y + kDirDy[d] };
				cur[n.x][n.y] = std::min(1.0F, cur[n.x][n.y] + weights[d] * invTotal);
			}
		}
	}
}

void ApplyPlayerMovementDisplacement() noexcept
{
	auto &cur = CurrentDensity();
	const size_t count = std::min<size_t>(Players.size(), MAX_PLRS);
	for (size_t i = 0; i < count; ++i) {
		const Player &plr = Players[i];
		if (!plr.plractive || !plr.isOnActiveLevel() || plr._pHitPoints <= 0) {
			gMist.prevPlayerTileValid[i] = false;
			continue;
		}
		const Point tile = plr.position.tile;
		const bool hadPrev = gMist.prevPlayerTileValid[i];
		const Point prevTile = gMist.prevPlayerTile[i];
		const bool moved = hadPrev && (prevTile != tile);
		gMist.prevPlayerTile[i] = tile;
		gMist.prevPlayerTileValid[i] = true;

		const bool attacking = (plr._pmode == PM_ATTACK || plr._pmode == PM_RATTACK || plr._pmode == PM_SPELL);
		if (!plr.isWalking() && !moved && !attacking) {
			continue;
		}

		int moveDx = moved ? (tile.x - prevTile.x) : 0;
		int moveDy = moved ? (tile.y - prevTile.y) : 0;
		if (!moved && static_cast<size_t>(plr._pdir) < 8) {
			const Displacement dirDisp = Displacement(plr._pdir);
			moveDx = dirDisp.deltaX;
			moveDy = dirDisp.deltaY;
		}

		if (plr.isWalking() || moved) {
			// Subtle macro diffusion wake (primary visible parting is continuous sub-tile puff repulsion).
			DisplaceTileMist(cur, tile, 0.14F, 0.70F, moveDx, moveDy);
		}
		if (attacking && static_cast<size_t>(plr._pdir) < 8) {
			DisplaceTileMist(cur, tile, 0.12F, 0.75F, moveDx, moveDy);
			const Point frontTile = tile + Displacement(plr._pdir);
			DisplaceTileMist(cur, frontTile, 0.18F, 0.75F, moveDx, moveDy);
		}
	}
}

void ApplyMonsterMovementDisplacement() noexcept
{
	auto &cur = CurrentDensity();
	const size_t activeCount = std::min<size_t>(ActiveMonsterCount, MaxMonsters);
	for (size_t idx = 0; idx < activeCount; ++idx) {
		const int mi = ActiveMonsters[idx];
		if (mi < 0 || static_cast<size_t>(mi) >= MaxMonsters) {
			continue;
		}
		const Monster &mon = Monsters[mi];
		if (mon.isInvalid || (mon.hitPoints >> 6) <= 0 || mon.mode == MonsterMode::Death) {
			gMist.prevMonsterTileValid[static_cast<size_t>(mi)] = false;
			continue;
		}
		const Point tile = mon.position.tile;
		const bool hadPrev = gMist.prevMonsterTileValid[static_cast<size_t>(mi)];
		const Point prevTile = gMist.prevMonsterTile[static_cast<size_t>(mi)];
		const bool moved = hadPrev && (prevTile != tile);
		gMist.prevMonsterTile[static_cast<size_t>(mi)] = tile;
		gMist.prevMonsterTileValid[static_cast<size_t>(mi)] = true;

		if (!mon.isWalking() && !moved) {
			continue;
		}
		int moveDx = moved ? (tile.x - prevTile.x) : 0;
		int moveDy = moved ? (tile.y - prevTile.y) : 0;
		if (!moved && static_cast<size_t>(mon.direction) < 8) {
			const Displacement dirDisp = Displacement(mon.direction);
			moveDx = dirDisp.deltaX;
			moveDy = dirDisp.deltaY;
		}
		DisplaceTileMist(cur, tile, 0.14F, 0.70F, moveDx, moveDy);
	}
}

void ApplyFireMissileBurnOff() noexcept
{
	auto &cur = CurrentDensity();
	for (const Missile &m : Missiles) {
		if (m._miDelFlag || !IsReliquaryMistFireBurnMissile(m._mitype)) {
			continue;
		}
		const Point tile = m.position.tile;
		if (!InDungeonBounds(tile)) {
			continue;
		}

		const bool heavyFlame = (m._mitype == MissileID::Fireball
		    || m._mitype == MissileID::FireWall
		    || m._mitype == MissileID::FlameWave
		    || m._mitype == MissileID::Inferno);
		const float centerBurn = heavyFlame ? 0.65F : 0.45F;
		const float haloBurn = heavyFlame ? 0.25F : 0.14F;

		if (ClassifyReliquaryMistTile(tile) != ReliquaryMistTileKind::Blocked) {
			cur[tile.x][tile.y] = std::max(0.0F, cur[tile.x][tile.y] * (1.0F - centerBurn) - 0.08F);
		}
		for (int d = 0; d < 4; ++d) {
			const Point n { tile.x + kDirDx[d], tile.y + kDirDy[d] };
			if (InDungeonBounds(n) && ClassifyReliquaryMistTile(n) == ReliquaryMistTileKind::Open) {
				cur[n.x][n.y] = std::max(0.0F, cur[n.x][n.y] * (1.0F - haloBurn));
			}
		}
	}
}

void StepFullSimulationOnce() noexcept
{
	StepDiffusionOnly(/*applyVaultReplenish=*/true);
	ApplyPlayerMovementDisplacement();
	ApplyMonsterMovementDisplacement();
	ApplyFireMissileBurnOff();
}

void InitializeFromCurrentLevel(Point entranceSeed, int prewarmSteps)
{
	EnsureNoiseLutInitialized();

	for (int x = 0; x < MAXDUNX; ++x) {
		gMist.densityA[x].fill(0.0F);
		gMist.densityB[x].fill(0.0F);
		gMist.vaultMask[x].fill(0);
	}
	gMist.useBufferB = false;
	gMist.prevPlayerTileValid.fill(false);
	gMist.playerRepel.fill(0.0F);
	gMist.prevMonsterTileValid.fill(false);
	gMist.monsterRepel.fill(0.0F);
	gMist.simAccumMs = 0;
	gMist.ambientReplenishEnabled = true;
	gMist.clock.reset(HeadlessMode ? 0U : SDL_GetTicks());

	// Locate a valid open seed tile near entranceSeed for deterministic closed-door flood-fill.
	Point bfsStart = entranceSeed;
	if (!InDungeonBounds(bfsStart) || ClassifyReliquaryMistTile(bfsStart) != ReliquaryMistTileKind::Open) {
		bool found = false;
		for (int radius = 1; radius <= 8 && !found; ++radius) {
			for (int dy = -radius; dy <= radius && !found; ++dy) {
				for (int dx = -radius; dx <= radius && !found; ++dx) {
					const Point candidate { entranceSeed.x + dx, entranceSeed.y + dy };
					if (InDungeonBounds(candidate) && ClassifyReliquaryMistTile(candidate) == ReliquaryMistTileKind::Open) {
						bfsStart = candidate;
						found = true;
					}
				}
			}
		}
		if (!found) {
			for (int y = 0; y < MAXDUNY && !found; ++y) {
				for (int x = 0; x < MAXDUNX && !found; ++x) {
					if (ClassifyReliquaryMistTile({ x, y }) == ReliquaryMistTileKind::Open) {
						bfsStart = { x, y };
						found = true;
					}
				}
			}
		}
	}

	// Deterministic flood-fill through Open tiles only (stops at walls, grates, and closed doors).
	std::array<std::array<uint8_t, MAXDUNY>, MAXDUNX> reachable {};
	if (InDungeonBounds(bfsStart) && ClassifyReliquaryMistTile(bfsStart) == ReliquaryMistTileKind::Open) {
		std::queue<Point> q;
		reachable[bfsStart.x][bfsStart.y] = 1;
		q.push(bfsStart);
		while (!q.empty()) {
			const Point p = q.front();
			q.pop();
			for (int d = 0; d < 4; ++d) {
				const Point n { p.x + kDirDx[d], p.y + kDirDy[d] };
				if (!InDungeonBounds(n) || reachable[n.x][n.y] != 0) {
					continue;
				}
				if (ClassifyReliquaryMistTile(n) != ReliquaryMistTileKind::Open) {
					continue;
				}
				reachable[n.x][n.y] = 1;
				q.push(n);
			}
		}
	}

	const float hallwaySeed = (currlevel == kReliquaryLevel2) ? kReliquaryMistHallwaySeedL2 : kReliquaryMistHallwaySeedL1;
	const bool hasWfcVaults = (gReliquaryVaultCount > 0);
	auto &cur = CurrentDensity();

	for (int x = 0; x < MAXDUNX; ++x) {
		for (int y = 0; y < MAXDUNY; ++y) {
			const ReliquaryMistTileKind kind = ClassifyReliquaryMistTile({ x, y });
			if (kind != ReliquaryMistTileKind::Open) {
				cur[x][y] = 0.0F;
				gMist.vaultMask[x][y] = 0;
				continue;
			}
			const bool isWfcVault = hasWfcVaults && IsReliquaryVaultInteriorTile({ x, y });
			const bool sealedBehindDoor = (reachable[x][y] == 0);

			if (sealedBehindDoor) {
				// Sealed vault behind closed door/grate starts pressurized to 1.0f.
				cur[x][y] = 1.0F;
				gMist.vaultMask[x][y] = 1;
			} else if (isWfcVault) {
				// SP revisit of an already-opened WFC vault keeps lingering haze & vault replenishment.
				cur[x][y] = kReliquaryMistRevisitOpenVaultSeed;
				gMist.vaultMask[x][y] = 1;
			} else {
				cur[x][y] = hallwaySeed;
				gMist.vaultMask[x][y] = 0;
			}
		}
	}

	const int clampedPrewarm = std::max(0, prewarmSteps);
	for (int step = 0; step < clampedPrewarm; ++step) {
		StepDiffusionOnly(/*applyVaultReplenish=*/true);
	}

	SyncSmoothLightImmediate();
	gMist.levelInitialized = true;
}

inline uint32_t ApplyPuffPixelOcclusion(
    uint32_t alpha,
    int16_t puffDepth,
    int16_t wallDepth,
    int16_t cutawayDepth,
    uint8_t silOccl,
    int16_t silDepth) noexcept
{
	if (wallDepth > puffDepth) {
		return 0;
	}
	if (cutawayDepth > puffDepth) {
		// Attenuate mist behind foreground cutaway walls (~91% scalar -> ~24% final alpha after 1/48 tone map).
		alpha = (alpha * 24U) >> 8;
	}
	if (silOccl > 0 && silDepth >= puffDepth) {
		alpha = (alpha * static_cast<uint32_t>(255U - silOccl)) >> 8;
	}
	return alpha;
}

inline void ComputeActorContinuousWorldPos(
    Point anchorTile,
    Displacement subTileOffset,
    float &outWx,
    float &outWy) noexcept
{
	outWx = static_cast<float>(anchorTile.x)
	    + static_cast<float>(subTileOffset.deltaX) * (1.0F / 64.0F)
	    + static_cast<float>(subTileOffset.deltaY) * (1.0F / 32.0F);
	outWy = static_cast<float>(anchorTile.y)
	    + static_cast<float>(subTileOffset.deltaY) * (1.0F / 32.0F)
	    - static_cast<float>(subTileOffset.deltaX) * (1.0F / 64.0F);
}

void UpdateRepelFadeAndCollect(
    uint32_t dtMs,
    bool instantForTest,
    int minTx,
    int maxTx,
    int minTy,
    int maxTy) noexcept
{
	auto &reps = gMist.repulsors;
	reps.clear();
	if (reps.capacity() < 64) {
		reps.reserve(64);
	}

	const float dtSec = static_cast<float>(dtMs) * 0.001F;
	const float attackAlpha = instantForTest ? 1.0F : ((dtMs > 0) ? (1.0F - std::exp(-dtSec * (1.0F / 0.06F))) : 0.0F);
	const float releaseAlpha = instantForTest ? 1.0F : ((dtMs > 0) ? (1.0F - std::exp(-dtSec * (1.0F / 0.35F))) : 0.0F);

	auto updateFade = [attackAlpha, releaseAlpha](float &cur, float target) {
		const float diff = target - cur;
		cur += diff * ((diff > 0.0F) ? attackAlpha : releaseAlpha);
		if (cur < 0.005F && target == 0.0F) {
			cur = 0.0F;
		}
	};

	const int pad = 3;
	const int loX = minTx - pad;
	const int hiX = maxTx + pad;
	const int loY = minTy - pad;
	const int hiY = maxTy + pad;

	// 1. Active living players on this floor.
	const size_t plrCount = std::min<size_t>(Players.size(), MAX_PLRS);
	for (size_t i = 0; i < plrCount; ++i) {
		const Player &plr = Players[i];
		if (!plr.plractive || !plr.isOnActiveLevel() || plr._pHitPoints <= 0) {
			gMist.playerRepel[i] = 0.0F;
			continue;
		}
		Point anchor = (plr._pmode == PM_WALK_SIDEWAYS) ? plr.position.future : plr.position.tile;
		if (!InDungeonBounds(anchor)) {
			gMist.playerRepel[i] = 0.0F;
			continue;
		}
		const bool walking = plr.isWalking();
		const bool attacking = (plr._pmode == PM_ATTACK || plr._pmode == PM_RATTACK || plr._pmode == PM_SPELL);
		const float target = (walking || attacking) ? 1.0F : 0.0F;
		updateFade(gMist.playerRepel[i], target);
		const float strength = instantForTest ? target : gMist.playerRepel[i];
		if (strength <= 0.01F) {
			continue;
		}
		if (anchor.x < loX || anchor.x > hiX || anchor.y < loY || anchor.y > hiY) {
			continue;
		}

		Displacement walkPx {};
		if (walking && static_cast<size_t>(plr._pdir) < 8 && plr.AnimInfo.numberOfFrames > 0) {
			walkPx = GetOffsetForWalking(plr.AnimInfo, plr._pdir);
		}
		float wx = 0.0F;
		float wy = 0.0F;
		ComputeActorContinuousWorldPos(anchor, walkPx, wx, wy);
		if (attacking && static_cast<size_t>(plr._pdir) < 8) {
			const Displacement fd = Displacement(plr._pdir);
			wx += static_cast<float>(fd.deltaX) * 0.35F;
			wy += static_cast<float>(fd.deltaY) * 0.35F;
		}

		const float radius = attacking ? 2.15F : 1.60F;
		const float push = (attacking ? 0.85F : 0.58F) * strength;
		const float baseMinA = attacking ? 0.22F : 0.55F;
		const float minAlpha = 1.0F - (1.0F - baseMinA) * strength;
		reps.push_back({ wx, wy, radius * radius, 1.0F / radius, push, minAlpha });
	}

	// 2. Active living visible monsters.
	const size_t activeCount = std::min<size_t>(ActiveMonsterCount, MaxMonsters);
	for (size_t idx = 0; idx < activeCount; ++idx) {
		const int mi = ActiveMonsters[idx];
		if (mi < 0 || static_cast<size_t>(mi) >= MaxMonsters) {
			continue;
		}
		const Monster &mon = Monsters[mi];
		if (mon.isInvalid || (mon.hitPoints >> 6) <= 0 || mon.mode == MonsterMode::Death || (mon.flags & MFLAG_HIDDEN) != 0) {
			gMist.monsterRepel[static_cast<size_t>(mi)] = 0.0F;
			continue;
		}
		Point anchor = mon.position.tile;
		if (!InDungeonBounds(anchor)) {
			continue;
		}
		const bool walking = mon.isWalking();
		const bool attacking = (mon.mode == MonsterMode::MeleeAttack
		    || mon.mode == MonsterMode::SpecialMeleeAttack
		    || mon.mode == MonsterMode::RangedAttack
		    || mon.mode == MonsterMode::SpecialRangedAttack
		    || mon.mode == MonsterMode::Charge);
		const float target = (walking || attacking) ? 1.0F : 0.0F;
		updateFade(gMist.monsterRepel[static_cast<size_t>(mi)], target);
		const float strength = instantForTest ? target : gMist.monsterRepel[static_cast<size_t>(mi)];
		if (strength <= 0.01F) {
			continue;
		}
		if (anchor.x < loX || anchor.x > hiX || anchor.y < loY || anchor.y > hiY) {
			continue;
		}

		Displacement walkPx {};
		if (walking && static_cast<size_t>(mon.direction) < 8 && mon.animInfo.numberOfFrames > 0) {
			const bool isSideLeft = (mon.mode == MonsterMode::MoveSideways && mon.direction == Direction::West);
			const bool isSideRight = (mon.mode == MonsterMode::MoveSideways && mon.direction == Direction::East);
			if (isSideRight) {
				anchor = mon.position.future;
			}
			walkPx = GetOffsetForWalking(mon.animInfo, mon.direction);
			if (isSideLeft) {
				walkPx -= Displacement { TILE_WIDTH, 0 };
			}
		}
		float wx = 0.0F;
		float wy = 0.0F;
		ComputeActorContinuousWorldPos(anchor, walkPx, wx, wy);

		const float radius = attacking ? 1.90F : 1.48F;
		const float push = (attacking ? 0.72F : 0.48F) * strength;
		const float baseMinA = attacking ? 0.28F : 0.60F;
		const float minAlpha = 1.0F - (1.0F - baseMinA) * strength;
		reps.push_back({ wx, wy, radius * radius, 1.0F / radius, push, minAlpha });
	}

	// 3. Active fire missiles carve smooth local puff pockets.
	for (const Missile &m : Missiles) {
		if (m._miDelFlag || !IsReliquaryMistFireBurnMissile(m._mitype)) {
			continue;
		}
		const Point pos = m.position.tile;
		if (pos.x < loX || pos.x > hiX || pos.y < loY || pos.y > hiY) {
			continue;
		}
		const bool heavy = (m._mitype == MissileID::Fireball
		    || m._mitype == MissileID::FireWall
		    || m._mitype == MissileID::FlameWave
		    || m._mitype == MissileID::Inferno);
		const float radius = heavy ? 1.85F : 1.35F;
		reps.push_back({ static_cast<float>(pos.x), static_cast<float>(pos.y), radius * radius, 1.0F / radius, 0.25F, 0.08F });
	}
}

template <bool UseOcclusion>
inline void StampPuff(
    int tmplIdx,
    int centerHx,
    int centerHy,
    uint32_t weight,
    int16_t puffDepth,
    int halfW,
    int halfH) noexcept
{
	if (weight == 0) {
		return;
	}
	const int dstX0 = centerHx - (kPuffW / 2);
	const int dstY0 = centerHy - (kPuffH / 2);
	const int yStart = std::max(0, -dstY0);
	const int yEnd = std::min(kPuffH, halfH - dstY0);
	if (yStart >= yEnd) {
		return;
	}

	const uint8_t *tmpl = gPuffAlpha[static_cast<size_t>(tmplIdx)].data();
	const uint8_t *rowMins = gPuffRowMin[static_cast<size_t>(tmplIdx)].data();
	const uint8_t *rowMaxs = gPuffRowMax[static_cast<size_t>(tmplIdx)].data();
	uint16_t *accum = gMist.accumBuf.data();
	const int16_t *wallBuf = UseOcclusion ? gMist.wallDepthBuf.data() : nullptr;
	const int16_t *cutBuf = UseOcclusion ? gMist.cutawayDepthBuf.data() : nullptr;
	const uint8_t *silOcclBuf = UseOcclusion ? gMist.silhouetteOcclBuf.data() : nullptr;
	const int16_t *silDepthBuf = UseOcclusion ? gMist.silhouetteDepthBuf.data() : nullptr;

	for (int sy = yStart; sy < yEnd; ++sy) {
		const int rMin = static_cast<int>(rowMins[sy]);
		const int rMax = static_cast<int>(rowMaxs[sy]);
		if (rMin >= rMax) {
			continue;
		}
		const int xStart = std::max(rMin, -dstX0);
		const int xEnd = std::min(rMax, halfW - dstX0);
		if (xStart >= xEnd) {
			continue;
		}

		const size_t dstRow = static_cast<size_t>(dstY0 + sy) * static_cast<size_t>(halfW);
		const uint8_t *src = tmpl + static_cast<size_t>(sy) * static_cast<size_t>(kPuffW);
		uint16_t *accRow = accum + dstRow;

		if constexpr (!UseOcclusion) {
			for (int sx = xStart; sx < xEnd; ++sx) {
				const uint32_t a = (static_cast<uint32_t>(src[sx]) * weight + 128U) >> 8;
				accRow[dstX0 + sx] = static_cast<uint16_t>(accRow[dstX0 + sx] + a);
			}
		} else {
			const int16_t *wRow = wallBuf + dstRow;
			const int16_t *cRow = cutBuf + dstRow;
			const uint8_t *soRow = silOcclBuf + dstRow;
			const int16_t *sdRow = silDepthBuf + dstRow;
			for (int sx = xStart; sx < xEnd; ++sx) {
				const uint32_t sa = static_cast<uint32_t>(src[sx]);
				if (sa == 0) {
					continue;
				}
				const int dx = dstX0 + sx;
				if (wRow[dx] > puffDepth) {
					continue;
				}
				uint32_t a = (sa * weight + 128U) >> 8;
				if (cRow[dx] > puffDepth) {
					a = (a * 24U + 128U) >> 8;
				}
				const uint8_t so = soRow[dx];
				if (so > 0 && sdRow[dx] >= puffDepth) {
					a = (a * static_cast<uint32_t>(255U - so)) >> 8;
				}
				accRow[dx] = static_cast<uint16_t>(accRow[dx] + a);
			}
		}
	}
}

void RasterizeMistToBuffer(
    int logicalW,
    int viewportH,
    Point startTile,
    Displacement startOffset,
    bool zoomed,
    int zoomOffsetX,
    int level,
    float timeSec,
    uint32_t dtMs,
    bool useOcclusionBuffers,
    bool applyRedBackTint,
    bool useSmoothLight,
    bool instantRepelForTest,
    float simFrac,
    std::vector<uint8_t> &outRgba) noexcept
{
	EnsureNoiseLutInitialized();

	const int halfW = (logicalW + 1) / 2;
	const int halfH = (viewportH + 1) / 2;
	const size_t pixelCount = static_cast<size_t>(halfW) * static_cast<size_t>(halfH);
	if (outRgba.size() != pixelCount * 4U) {
		outRgba.resize(pixelCount * 4U);
	}
	if (halfW <= 0 || halfH <= 0) {
		return;
	}
	if (gMist.accumBuf.size() != pixelCount) {
		gMist.accumBuf.resize(pixelCount);
	}
	std::memset(gMist.accumBuf.data(), 0, pixelCount * sizeof(uint16_t));

	const float originCenterX = static_cast<float>(startOffset.deltaX + TILE_WIDTH / 2);
	const float originCenterY = static_cast<float>(startOffset.deltaY - TILE_HEIGHT / 2);
	const float invZoom = zoomed ? 0.5F : 1.0F;
	const float zoomScale = zoomed ? 2.0F : 1.0F;

	// Compute tight world-tile bounding box covering the viewport.
	auto screenToWorld = [&](float sx, float sy, float &wx, float &wy) {
		const float bx = (sx - static_cast<float>(zoomOffsetX)) * invZoom;
		const float by = sy * invZoom;
		const float rx = bx - originCenterX;
		const float ry = by - originCenterY;
		wx = static_cast<float>(startTile.x) + (2.0F * ry + rx) * (1.0F / 64.0F);
		wy = static_cast<float>(startTile.y) + (2.0F * ry - rx) * (1.0F / 64.0F);
	};

	float wx0 = 0.0F, wy0 = 0.0F;
	float wx1 = 0.0F, wy1 = 0.0F;
	float wx2 = 0.0F, wy2 = 0.0F;
	float wx3 = 0.0F, wy3 = 0.0F;
	screenToWorld(0.0F, 0.0F, wx0, wy0);
	screenToWorld(static_cast<float>(logicalW), 0.0F, wx1, wy1);
	screenToWorld(0.0F, static_cast<float>(viewportH), wx2, wy2);
	screenToWorld(static_cast<float>(logicalW), static_cast<float>(viewportH), wx3, wy3);

	const int minTx = std::max(0, static_cast<int>(std::floor(std::min({ wx0, wx1, wx2, wx3 }))) - 2);
	const int maxTx = std::min(MAXDUNX - 1, static_cast<int>(std::ceil(std::max({ wx0, wx1, wx2, wx3 }))) + 2);
	const int minTy = std::max(0, static_cast<int>(std::floor(std::min({ wy0, wy1, wy2, wy3 }))) - 2);
	const int maxTy = std::min(MAXDUNY - 1, static_cast<int>(std::ceil(std::max({ wy0, wy1, wy2, wy3 }))) + 2);

	UpdateRepelFadeAndCollect(dtMs, instantRepelForTest, minTx, maxTx, minTy, maxTy);
	const auto &reps = gMist.repulsors;
	const bool hasReps = !reps.empty();

	const bool canSampleOccl = useOcclusionBuffers
	    && gMist.wallDepthBuf.size() == pixelCount
	    && gMist.cutawayDepthBuf.size() == pixelCount
	    && gMist.silhouetteOcclBuf.size() == pixelCount
	    && gMist.silhouetteDepthBuf.size() == pixelCount;

	const auto &curGrid = CurrentDensityConst();
	const auto &prevGrid = PrevDensityConst();
	const float invFrac = 1.0F - simFrac;
	const bool useRawCur = (simFrac >= 0.999F);

	constexpr std::array<int, 2> kLayerDy = { 0, -7 };
	constexpr std::array<float, 2> kLayerAlpha = { 0.90F, 0.70F };
	constexpr std::array<float, 2> kLayerDriftSpeed = { 0.28F, 0.44F };

	// Iterate ONLY over on-screen tiles with density > 0.02f and visible/lit light > 0.
	const float halfStartX = static_cast<float>(startTile.x);
	const float halfStartY = static_cast<float>(startTile.y);
	const float zoomOffF = static_cast<float>(zoomOffsetX);

	auto emitTilePuffs = [&](auto tag) {
		constexpr bool kOccl = decltype(tag)::value;
		for (int tx = minTx; tx <= maxTx; ++tx) {
			for (int ty = minTy; ty <= maxTy; ++ty) {
				const float rho = useRawCur
				    ? curGrid[tx][ty]
				    : (prevGrid[tx][ty] * invFrac + curGrid[tx][ty] * simFrac);
				if (rho <= 0.02F) {
					continue;
				}
				const float light = useSmoothLight ? gMist.smoothLight[tx][ty] : SampleTileLightFactor({ tx, ty });
				if (light <= 0.005F) {
					continue;
				}

				// Quick coarse screen cull using tile center.
				const float rdx = static_cast<float>(tx) - halfStartX;
				const float rdy = static_cast<float>(ty) - halfStartY;
				const float cbx = originCenterX + (rdx - rdy) * 32.0F;
				const float cby = originCenterY + (rdx + rdy) * 16.0F;
				const float csx = (zoomOffF + cbx * zoomScale) * 0.5F;
				const float csy = (cby * zoomScale) * 0.5F;
				if (csx < static_cast<float>(-kPuffW - 24) || csx >= static_cast<float>(halfW + kPuffW + 24)
				    || csy < static_cast<float>(-kPuffH - 24) || csy >= static_cast<float>(halfH + kPuffH + 32)) {
					continue;
				}

				// Pre-check if any repulsor is within ~3 tiles of this tile before entering layer loop.
				bool tileNearRep = false;
				if (hasReps) {
					const float ftx = static_cast<float>(tx);
					const float fty = static_cast<float>(ty);
					for (const MistRepulsor &rep : reps) {
						if (std::fabs(ftx - rep.wx) < 3.0F && std::fabs(fty - rep.wy) < 3.0F) {
							tileNearRep = true;
							break;
						}
					}
				}

				// Local density gradient (advect wisps gently downhill from dense vaults through opened doors).
				const float rL = (tx > 0) ? curGrid[tx - 1][ty] : 0.0F;
				const float rR = (tx + 1 < MAXDUNX) ? curGrid[tx + 1][ty] : 0.0F;
				const float rU = (ty > 0) ? curGrid[tx][ty - 1] : 0.0F;
				const float rD = (ty + 1 < MAXDUNY) ? curGrid[tx][ty + 1] : 0.0F;
				const float advX = (rL - rR) * 0.34F;
				const float advY = (rU - rD) * 0.34F;

				const int16_t puffDepth = static_cast<int16_t>(tx + ty);
				const float baseDensity = std::clamp(rho, 0.0F, 1.0F);
				// Per-tile sqrt boost lifts ambient hallways (0.15-0.23) into legible wisps; sprite edges remain smooth.
				const float densityScale = std::sqrt(baseDensity) * light;

				for (int layer = 0; layer < 2; ++layer) {
					const uint32_t seed = 0x51A70000U + static_cast<uint32_t>(layer) * 0x9E37U;
					const float h0 = HashToUnit01(tx, ty, seed);
					const float h1 = HashToUnit01(tx, ty, seed ^ 0x3C6EF372U);
					const float h2 = HashToUnit01(tx, ty, seed ^ 0x6A09E667U);
					const float h3 = HashToUnit01(tx, ty, seed ^ 0xBB67AE85U);

					// Deterministic jitter + smooth slow drift + gradient advection (zero libm trig in hot loop).
					const float turnBase = h2;
					const float spdTurns = kLayerDriftSpeed[static_cast<size_t>(layer)] * (1.0F / 6.2831853F);
					float px = static_cast<float>(tx) + (h0 - 0.5F) * 0.78F + FastCosTurns(timeSec * spdTurns + turnBase) * 0.20F + advX;
					float py = static_cast<float>(ty) + (h1 - 0.5F) * 0.78F + FastSinTurns(timeSec * spdTurns * 0.83F + turnBase * 1.37F) * 0.20F + advY;

					float alphaMul = (0.48F + 0.52F * h3) * (0.80F + 0.20F * FastSinTurns(timeSec * 0.10F + turnBase));

					if (tileNearRep) {
						for (const MistRepulsor &rep : reps) {
							const float dx = px - rep.wx;
							const float dy = py - rep.wy;
							const float distSq = dx * dx + dy * dy;
							if (distSq >= rep.radiusSq) {
								continue;
							}
							const float dist = std::sqrt(distSq);
							const float t = 1.0F - dist * rep.invRadius;
							const float falloff = SmoothStep01(t);
							if (dist > 1.0e-3F) {
								const float invDist = 1.0F / dist;
								px += dx * invDist * rep.pushTiles * falloff;
								py += dy * invDist * rep.pushTiles * falloff;
							} else {
								px += rep.pushTiles * falloff;
							}
							alphaMul *= (1.0F - (1.0F - rep.minAlpha) * falloff);
						}
					}

					const uint32_t weight = static_cast<uint32_t>(std::clamp(
					    densityScale * kLayerAlpha[static_cast<size_t>(layer)] * alphaMul * 255.0F,
					    0.0F,
					    255.0F));
					if (weight < 2U) {
						continue;
					}

					const float pdx = px - halfStartX;
					const float pdy = py - halfStartY;
					const float pbx = originCenterX + (pdx - pdy) * 32.0F;
					const float pby = originCenterY + (pdx + pdy) * 16.0F;
					const int centerHx = static_cast<int>((zoomOffF + pbx * zoomScale) * 0.5F);
					const int centerHy = static_cast<int>((pby * zoomScale) * 0.5F) + kLayerDy[static_cast<size_t>(layer)];
					const int tmplIdx = static_cast<int>((CosmeticHashLattice(static_cast<uint32_t>(tx), static_cast<uint32_t>(ty), seed ^ 0x1F123BB5U)) & 3U);

					StampPuff<kOccl>(tmplIdx, centerHx, centerHy, weight, puffDepth, halfW, halfH);
				}
			}
		}
	};

	if (canSampleOccl) {
		emitTilePuffs(std::true_type {});
	} else {
		emitTilePuffs(std::false_type {});
	}

	// Single linear pass converting scalar accumulation buffer to RGBA32 via pre-baked tone-mapped LUT.
	const auto &lut = (level == kReliquaryLevel2)
	    ? (applyRedBackTint ? gColorLutL2Red : gColorLutL2)
	    : (applyRedBackTint ? gColorLutL1Red : gColorLutL1);

	const uint16_t *accum = gMist.accumBuf.data();
	uint8_t *dst = outRgba.data();
	for (size_t i = 0; i < pixelCount; ++i) {
		const uint32_t v = accum[i];
		const uint32_t idx = (v < 255U) ? v : 255U;
		const auto &c = lut[idx];
		dst[0] = c[0];
		dst[1] = c[1];
		dst[2] = c[2];
		dst[3] = c[3];
		dst += 4;
	}
}

inline ReliquaryMistUiCompositeResult ResolveUiPixel(
    uint8_t preWorldIdx,
    uint8_t postPalIdx,
    uint8_t uiMask,
    const std::array<SDL_Color, 256> &palette) noexcept
{
	if (uiMask == kUiMaskOpaque) {
		const SDL_Color &c = palette[postPalIdx];
		return { c.r, c.g, c.b, 255 };
	}

	if (uiMask >= 1 && uiMask <= kUiMaskMaxTransPasses) {
		uint8_t expected = preWorldIdx;
		for (uint8_t pass = 0; pass < uiMask; ++pass) {
			expected = paletteTransparencyLookup[0][expected];
		}
		if (postPalIdx == expected) {
			// Exact k-pass 50% darkening over World+Mist (even when preWorldIdx == 0).
			const uint8_t alpha = static_cast<uint8_t>(255U - (255U >> uiMask));
			return { 0, 0, 0, alpha };
		}
		// Non-CLX opaque UI (border line, HP fill bar, highlight) drew on top of transRect.
		const SDL_Color &c = palette[postPalIdx];
		return { c.r, c.g, c.b, 255 };
	}

	// uiMask == 0: untouched world unless a non-CLX drawer (automap line, debug grid, etc.) modified it.
	if (postPalIdx == preWorldIdx) {
		return { 0, 0, 0, 0 };
	}
	const SDL_Color &c = palette[postPalIdx];
	return { c.r, c.g, c.b, 255 };
}

void SplitUiPassBpp4(
    int logicalW,
    int viewportH,
    int stateStride,
    const uint8_t *world8,
    const uint8_t *palPixels,
    int palPitch,
    const uint8_t *uiMask,
    const std::array<SDL_Color, 256> &palette,
    const std::array<uint32_t, 256> &palNative,
    uint8_t *outPixels,
    int outPitch,
    uint8_t *uiRgba) noexcept
{
	std::array<uint32_t, 256> palRgbaOpaque {};
	for (size_t i = 0; i < 256; ++i) {
		const SDL_Color &c = palette[i];
		const uint8_t bytes[4] = { c.r, c.g, c.b, 255 };
		std::memcpy(&palRgbaOpaque[i], bytes, 4);
	}

	for (int y = 0; y < viewportH; ++y) {
		const uint8_t *palRow = palPixels + static_cast<size_t>(y) * static_cast<size_t>(palPitch);
		const size_t rowBase = static_cast<size_t>(y) * static_cast<size_t>(stateStride);
		const uint8_t *worldRow = world8 + rowBase;
		const uint8_t *maskRow = uiMask + rowBase;
		auto *ui32 = reinterpret_cast<uint32_t *>(uiRgba + static_cast<size_t>(y) * static_cast<size_t>(logicalW) * 4U);
		auto *out32 = reinterpret_cast<uint32_t *>(outPixels + static_cast<size_t>(y) * static_cast<size_t>(outPitch));

		for (int x = 0; x < logicalW; ++x) {
			const uint8_t pre = worldRow[x];
			const uint8_t post = palRow[x];
			out32[x] = palNative[pre];

			const uint8_t mask = maskRow[x];
			if (mask == kUiMaskWorld && post == pre) {
				ui32[x] = 0U;
				continue;
			}
			if (mask == kUiMaskOpaque || mask == kUiMaskWorld) {
				ui32[x] = palRgbaOpaque[post];
				continue;
			}
			const ReliquaryMistUiCompositeResult uiPx = ResolveUiPixel(pre, post, mask, palette);
			const uint8_t bytes[4] = { uiPx.r, uiPx.g, uiPx.b, uiPx.a };
			std::memcpy(&ui32[x], bytes, 4);
		}
	}
}

#ifndef USE_SDL1
void DestroySdlTextures() noexcept
{
	if (gMist.mistTex != nullptr) {
		SDL_DestroyTexture(gMist.mistTex);
		gMist.mistTex = nullptr;
	}
	if (gMist.uiTex != nullptr) {
		SDL_DestroyTexture(gMist.uiTex);
		gMist.uiTex = nullptr;
	}
	gMist.mistTexW = 0;
	gMist.mistTexH = 0;
	gMist.uiTexW = 0;
	gMist.uiTexH = 0;
	gMist.cachedRenderer = nullptr;
	gMist.cachedRendererGen = 0;
	gMist.cachedBaseTexture = nullptr;
}

bool EnsureSdlTextures(SDL_Renderer *targetRenderer, SDL_Texture *baseTexture, int halfW, int halfH, int fullW, int fullH) noexcept
{
	if (targetRenderer == nullptr || halfW <= 0 || halfH <= 0 || fullW <= 0 || fullH <= 0) {
		return false;
	}

	const uint64_t liveGen = GetRendererGeneration();
	if (gMist.cachedRenderer != targetRenderer || gMist.cachedRendererGen != liveGen) {
		DestroySdlTextures();
		gMist.cachedRenderer = targetRenderer;
		gMist.cachedRendererGen = liveGen;
	}

	if (gMist.mistTex == nullptr || gMist.mistTexW != halfW || gMist.mistTexH != halfH) {
		if (gMist.mistTex != nullptr) {
			SDL_DestroyTexture(gMist.mistTex);
			gMist.mistTex = nullptr;
		}
		gMist.mistTex = SDL_CreateTexture(
		    targetRenderer,
		    SDL_PIXELFORMAT_RGBA32,
		    SDL_TEXTUREACCESS_STREAMING,
		    halfW,
		    halfH);
		if (gMist.mistTex == nullptr) {
			return false;
		}
		SDL_SetTextureBlendMode(gMist.mistTex, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
		SDL_SetTextureScaleMode(gMist.mistTex, SDL_ScaleModeLinear);
#endif
		gMist.mistTexW = halfW;
		gMist.mistTexH = halfH;
	}

	bool uiTexRecreated = false;
	if (gMist.uiTex == nullptr || gMist.uiTexW != fullW || gMist.uiTexH != fullH) {
		if (gMist.uiTex != nullptr) {
			SDL_DestroyTexture(gMist.uiTex);
			gMist.uiTex = nullptr;
		}
		gMist.uiTex = SDL_CreateTexture(
		    targetRenderer,
		    SDL_PIXELFORMAT_RGBA32,
		    SDL_TEXTUREACCESS_STREAMING,
		    fullW,
		    fullH);
		if (gMist.uiTex == nullptr) {
			return false;
		}
		SDL_SetTextureBlendMode(gMist.uiTex, SDL_BLENDMODE_BLEND);
		gMist.uiTexW = fullW;
		gMist.uiTexH = fullH;
		uiTexRecreated = true;
	}

	if (uiTexRecreated || gMist.cachedBaseTexture != baseTexture) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
		SDL_ScaleMode baseScaleMode = SDL_ScaleModeNearest;
		if (baseTexture != nullptr && SDL_GetTextureScaleMode(baseTexture, &baseScaleMode) == 0) {
			SDL_SetTextureScaleMode(gMist.uiTex, baseScaleMode);
		} else {
			SDL_SetTextureScaleMode(gMist.uiTex, SDL_ScaleModeNearest);
		}
#endif
		gMist.cachedBaseTexture = baseTexture;
	}

	return true;
}
#endif

} // namespace

bool IsReliquaryMistActive()
{
#ifdef USE_SDL1
	return false;
#else
	if (HeadlessMode || renderer == nullptr || RenderDirectlyToOutputSurface) {
		return false;
	}
	if (setlevel || !IsReliquaryLevel(currlevel)) {
		return false;
	}
	return *sgOptions.Graphics.reliquaryMist;
#endif
}

void OnReliquaryMistLevelLoad()
{
	gMist.frameReady = false;
	gMist.redBackApplied = false;
	gReliquaryMistWorldPassActive = false;
	gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::None;

	if (setlevel || !IsReliquaryLevel(currlevel)) {
		gMist.levelInitialized = false;
		return;
	}

	Point entranceSeed = ViewPosition;
	if (MyPlayer != nullptr && InDungeonBounds(MyPlayer->position.tile)) {
		entranceSeed = MyPlayer->position.tile;
	}
	InitializeFromCurrentLevel(entranceSeed, kReliquaryMistPrewarmSteps);
}

void ClearReliquaryMistFrame()
{
	gMist.frameReady = false;
	gMist.redBackApplied = false;
	gReliquaryMistWorldPassActive = false;
	gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::None;
}

void ShutdownReliquaryMistSdl()
{
	ClearReliquaryMistFrame();
#ifndef USE_SDL1
	DestroySdlTextures();
#endif
}

void ReliquaryMistBeginWorldPass(
    int logicalW,
    int viewportH,
    Point startTile,
    Displacement startOffset,
    bool zoomed,
    int zoomOffsetX)
{
	gMist.frameReady = false;
	gMist.redBackApplied = false;
	gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::None;

	if (!IsReliquaryMistActive() || logicalW <= 0 || viewportH <= 0) {
		gReliquaryMistWorldPassActive = false;
		return;
	}

	if (!gMist.levelInitialized) {
		OnReliquaryMistLevelLoad();
	}

	EnsureBuffersSized(logicalW, viewportH);
	gMist.startTile = startTile;
	gMist.startOffset = startOffset;
	gMist.zoomed = zoomed;
	gMist.zoomOffsetX = zoomOffsetX;
	gMist.activeDepth = 0;
	gMist.activeFootY = 0;

	std::fill(gMist.wallDepthBuf.begin(), gMist.wallDepthBuf.end(), kDepthUnset);
	std::fill(gMist.cutawayDepthBuf.begin(), gMist.cutawayDepthBuf.end(), kDepthUnset);
	std::fill(gMist.silhouetteOcclBuf.begin(), gMist.silhouetteOcclBuf.end(), static_cast<uint8_t>(0));
	std::fill(gMist.silhouetteDepthBuf.begin(), gMist.silhouetteDepthBuf.end(), kDepthUnset);

	gReliquaryMistWorldPassActive = true;
}

void ReliquaryMistEndWorldPass()
{
	gReliquaryMistWorldPassActive = false;
	gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::None;
}

void ReliquaryMistPushCaptureTarget(
    ReliquaryMistCaptureMode mode,
    int16_t rowDepth,
    int footY,
    ReliquaryMistCaptureMode &outPrevMode,
    int16_t &outPrevDepth,
    int &outPrevFootY) noexcept
{
	outPrevMode = gReliquaryMistCaptureMode;
	outPrevDepth = gMist.activeDepth;
	outPrevFootY = gMist.activeFootY;
	gReliquaryMistCaptureMode = mode;
	gMist.activeDepth = rowDepth;
	gMist.activeFootY = footY;
}

void ReliquaryMistPopCaptureTarget(
    ReliquaryMistCaptureMode prevMode,
    int16_t prevDepth,
    int prevFootY) noexcept
{
	gReliquaryMistCaptureMode = prevMode;
	gMist.activeDepth = prevDepth;
	gMist.activeFootY = prevFootY;
}

bool IsReliquaryMistStandalonePillarTile(Point tilePosition)
{
	if (!InDungeonBounds(tilePosition)) {
		return false;
	}
	const uint16_t piece = dPiece[tilePosition.x][tilePosition.y];
	if (piece == 0 || !TileHasAny(piece, TileProperties::Solid) || !TileHasAny(piece, TileProperties::BlockMissile)) {
		return false;
	}
	// Never classify doors as standalone pillars.
	const int8_t rawObj = dObject[tilePosition.x][tilePosition.y];
	if (rawObj != 0) {
		const int oi = rawObj > 0 ? (static_cast<int>(rawObj) - 1) : (-static_cast<int>(rawObj) - 1);
		if (oi >= 0 && oi < MAXOBJECTS) {
			const _object_id otype = Objects[oi]._otype;
			if (otype == OBJ_L1LDOOR || otype == OBJ_L1RDOOR) {
				return false;
			}
		}
	}

	int openCardinals = 0;
	for (int d = 0; d < 4; ++d) {
		const Point n { tilePosition.x + kDirDx[d], tilePosition.y + kDirDy[d] };
		if (InDungeonBounds(n) && dPiece[n.x][n.y] != 0
		    && !TileHasAny(dPiece[n.x][n.y], TileProperties::Solid)) {
			++openCardinals;
		}
	}
	// Standalone pillars have open walkable floor on at least 3 cardinal sides.
	return openCardinals >= 3;
}

ReliquaryMistCaptureMode GetReliquaryMistCellCaptureMode(Point tilePosition) noexcept
{
	if (!InDungeonBounds(tilePosition)) {
		return ReliquaryMistCaptureMode::None;
	}
	const uint16_t piece = dPiece[tilePosition.x][tilePosition.y];
	if (piece == 0 || !TileHasAny(piece, TileProperties::Solid)) {
		return ReliquaryMistCaptureMode::None;
	}
	return IsReliquaryMistStandalonePillarTile(tilePosition)
	    ? ReliquaryMistCaptureMode::PillarSilhouette
	    : ReliquaryMistCaptureMode::WallDepth;
}

void ReliquaryMistCaptureDungeonTile(
    const Surface &out,
    Point position,
    LevelCelBlock levelCelBlock,
    MaskType maskType)
{
	if (!gReliquaryMistWorldPassActive || !IsReliquaryMistTileCaptureActive()) {
		return;
	}
	const bool isCutaway = (maskType == MaskType::Transparent || maskType == MaskType::Left || maskType == MaskType::Right);

	constexpr int kTileW = TILE_WIDTH / 2; // 32
	const TileType tileType = levelCelBlock.type();
	const int tileH = (tileType == TileType::LeftTriangle || tileType == TileType::RightTriangle) ? 31 : 32;
	if (position.x + kTileW <= 0 || position.x >= out.w() || position.y < 0 || position.y - tileH + 1 >= out.h()) {
		return;
	}

	const bool isPillar = (gReliquaryMistCaptureMode == ReliquaryMistCaptureMode::PillarSilhouette);
	auto emitSpan = [isPillar, isCutaway, &out](int x0, int x1, int py) {
		if (py < 0 || py >= out.h()) {
			return;
		}
		const int cx0 = std::max(0, x0);
		const int cx1 = std::min(out.w(), x1);
		if (cx0 >= cx1) {
			return;
		}
		if (isPillar) {
			RecordSilhouetteSpanHalfRes(cx0, cx1, py);
		} else if (isCutaway) {
			RecordCutawayDepthSpanHalfRes(cx0, cx1, py);
		} else {
			RecordWallDepthSpanHalfRes(cx0, cx1, py);
		}
	};

	switch (tileType) {
	case TileType::Square:
		for (int row = 0; row < 32; ++row) {
			emitSpan(position.x, position.x + kTileW, position.y - row);
		}
		break;

	case TileType::LeftTriangle:
		for (int row = 0; row < 16; ++row) {
			const int w = 2 * (row + 1);
			emitSpan(position.x + kTileW - w, position.x + kTileW, position.y - row);
		}
		for (int row = 0; row < 15; ++row) {
			const int w = 2 * (15 - row);
			emitSpan(position.x + kTileW - w, position.x + kTileW, position.y - 16 - row);
		}
		break;

	case TileType::RightTriangle:
		for (int row = 0; row < 16; ++row) {
			const int w = 2 * (row + 1);
			emitSpan(position.x, position.x + w, position.y - row);
		}
		for (int row = 0; row < 15; ++row) {
			const int w = 2 * (15 - row);
			emitSpan(position.x, position.x + w, position.y - 16 - row);
		}
		break;

	case TileType::LeftTrapezoid:
		for (int row = 0; row < 16; ++row) {
			const int w = 2 * (row + 1);
			emitSpan(position.x + kTileW - w, position.x + kTileW, position.y - row);
		}
		for (int row = 16; row < 32; ++row) {
			emitSpan(position.x, position.x + kTileW, position.y - row);
		}
		break;

	case TileType::RightTrapezoid:
		for (int row = 0; row < 16; ++row) {
			const int w = 2 * (row + 1);
			emitSpan(position.x, position.x + w, position.y - row);
		}
		for (int row = 16; row < 32; ++row) {
			emitSpan(position.x, position.x + kTileW, position.y - row);
		}
		break;

	case TileType::TransparentSquare: {
		if (pDungeonCels == nullptr) {
			return;
		}
		const auto *pFrameTable = reinterpret_cast<const uint32_t *>(pDungeonCels.get());
		const uint8_t *src = reinterpret_cast<const uint8_t *>(&pDungeonCels[SDL_SwapLE32(pFrameTable[levelCelBlock.frame()])]);
		for (int row = 0; row < 32; ++row) {
			const int py = position.y - row;
			int col = 0;
			while (col < kTileW) {
				const auto v = static_cast<int8_t>(*src++);
				if (v > 0) {
					const int run = static_cast<int>(v);
					emitSpan(position.x + col, position.x + col + run, py);
					src += run;
					col += run;
				} else {
					col += -static_cast<int>(v);
				}
			}
		}
		break;
	}
	}
}

void ReliquaryMistCaptureClxSprite(const Surface &out, Point position, ClxSprite clx)
{
	const ReliquaryMistCaptureMode mode = gReliquaryMistCaptureMode;
	if (mode == ReliquaryMistCaptureMode::None || mode == ReliquaryMistCaptureMode::PillarSilhouette) {
		return;
	}

	const int width = static_cast<int>(clx.width());
	const int height = static_cast<int>(clx.height());
	if (width <= 0 || height <= 0) {
		return;
	}
	if (position.y < 0 || position.y - height + 1 >= out.h() || position.x + width <= 0 || position.x >= out.w()) {
		return;
	}

	int palOriginX = 0;
	int palOriginY = 0;
	if (mode == ReliquaryMistCaptureMode::UiMask) {
		if (!ResolveSurfaceOriginInPalSurface(out, palOriginX, palOriginY)) {
			return;
		}
	} else if (!gReliquaryMistWorldPassActive) {
		return;
	}

	const uint8_t *src = clx.pixelData();
	const uint8_t *end = src + clx.pixelDataSize();
	int x = 0;
	int y = position.y;
	const int minY = std::max(0, position.y - height + 1);

	while (src < end && y >= minY) {
		const BlitCommand cmd = ClxGetBlitCommand(src);
		const int len = static_cast<int>(cmd.length);
		src = cmd.srcEnd;

		if (cmd.type == BlitType::Transparent) {
			x += len;
			while (x >= width) {
				x -= width;
				--y;
			}
			continue;
		}

		// Opaque Fill or Pixels run (can theoretically wrap if malformed, handle safely).
		int rem = len;
		while (rem > 0 && y >= minY) {
			const int seg = std::min(rem, width - x);
			if (y >= 0 && y < out.h()) {
				const int sx0 = std::max(0, position.x + x);
				const int sx1 = std::min(out.w(), position.x + x + seg);
				if (sx0 < sx1) {
					if (mode == ReliquaryMistCaptureMode::UiMask) {
						StampUiMaskOpaqueSpan(palOriginX + sx0, palOriginX + sx1, palOriginY + y);
					} else if (mode == ReliquaryMistCaptureMode::EntitySilhouette) {
						RecordSilhouetteSpanHalfRes(sx0, sx1, y);
					} else if (mode == ReliquaryMistCaptureMode::WallDepth) {
						RecordWallDepthSpanHalfRes(sx0, sx1, y);
					}
				}
			}
			x += seg;
			rem -= seg;
			if (x >= width) {
				x -= width;
				--y;
			}
		}
	}
}

void ReliquaryMistCaptureClxOutline(const Surface &out, Point position, ClxSprite clx, bool skipColorZero)
{
	if (gReliquaryMistCaptureMode != ReliquaryMistCaptureMode::UiMask) {
		return;
	}

	const int width = static_cast<int>(clx.width());
	const int height = static_cast<int>(clx.height());
	if (width <= 0 || height <= 0) {
		return;
	}
	if (position.y < -1 || position.y - height >= out.h() || position.x + width < 0 || position.x > out.w()) {
		return;
	}

	int palOriginX = 0;
	int palOriginY = 0;
	if (!ResolveSurfaceOriginInPalSurface(out, palOriginX, palOriginY)) {
		return;
	}

	const uint8_t *src = clx.pixelData();
	const uint8_t *end = src + clx.pixelDataSize();
	int x = 0;
	int y = position.y;
	const int minY = std::max(-1, position.y - height + 1);

	auto stamp4Neighbors = [palOriginX, palOriginY, &out](int sx, int sy) {
		if (sy - 1 >= 0 && sy - 1 < out.h() && sx >= 0 && sx < out.w()) {
			StampUiMaskOpaquePixel(palOriginX + sx, palOriginY + sy - 1);
		}
		if (sy + 1 >= 0 && sy + 1 < out.h() && sx >= 0 && sx < out.w()) {
			StampUiMaskOpaquePixel(palOriginX + sx, palOriginY + sy + 1);
		}
		if (sy >= 0 && sy < out.h()) {
			if (sx - 1 >= 0 && sx - 1 < out.w()) {
				StampUiMaskOpaquePixel(palOriginX + sx - 1, palOriginY + sy);
			}
			if (sx + 1 >= 0 && sx + 1 < out.w()) {
				StampUiMaskOpaquePixel(palOriginX + sx + 1, palOriginY + sy);
			}
		}
	};

	while (src < end && y >= minY) {
		const uint8_t *cmdStart = src;
		const BlitCommand cmd = ClxGetBlitCommand(src);
		const int len = static_cast<int>(cmd.length);
		src = cmd.srcEnd;

		if (cmd.type == BlitType::Transparent) {
			x += len;
			while (x >= width) {
				x -= width;
				--y;
			}
			continue;
		}

		if (cmd.type == BlitType::Fill) {
			if (skipColorZero && cmd.color == 0) {
				x += len;
				while (x >= width) {
					x -= width;
					--y;
				}
				continue;
			}
			int rem = len;
			while (rem > 0 && y >= minY) {
				const int seg = std::min(rem, width - x);
				const int sx0 = std::max(0, position.x + x);
				const int sx1 = std::min(out.w(), position.x + x + seg);
				if (sx0 < sx1) {
					if (y - 1 >= 0 && y - 1 < out.h()) {
						StampUiMaskOpaqueSpan(palOriginX + sx0, palOriginX + sx1, palOriginY + y - 1);
					}
					if (y + 1 >= 0 && y + 1 < out.h()) {
						StampUiMaskOpaqueSpan(palOriginX + sx0, palOriginX + sx1, palOriginY + y + 1);
					}
					if (y >= 0 && y < out.h()) {
						const int lx0 = std::max(0, position.x + x - 1);
						const int lx1 = std::min(out.w(), position.x + x + seg + 1);
						StampUiMaskOpaqueSpan(palOriginX + lx0, palOriginX + lx1, palOriginY + y);
					}
				}
				x += seg;
				rem -= seg;
				if (x >= width) {
					x -= width;
					--y;
				}
			}
			continue;
		}

		// BlitType::Pixels
		const uint8_t *pix = cmdStart + 1;
		for (int k = 0; k < len && y >= minY; ++k) {
			if (!skipColorZero || pix[k] != 0) {
				stamp4Neighbors(position.x + x, y);
			}
			++x;
			if (x >= width) {
				x -= width;
				--y;
			}
		}
	}
}

void ReliquaryMistCaptureWorldAndRender(const Surface &out)
{
	if (!IsReliquaryMistActive() || PalSurface == nullptr || PalSurface->pixels == nullptr) {
		gMist.frameReady = false;
		gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::None;
		return;
	}

	const int logicalW = std::min(static_cast<int>(gnScreenWidth), out.w());
	const int viewportH = std::min(static_cast<int>(gnViewportHeight), out.h());
	if (logicalW <= 0 || viewportH <= 0) {
		gMist.frameReady = false;
		gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::None;
		return;
	}

	EnsureBuffersSized(logicalW, viewportH);

	// 1. Copy 8-bit pure world viewport (1 memcpy block) before any UI draws.
	const auto *palPixels = static_cast<const uint8_t *>(PalSurface->pixels);
	const int palPitch = PalSurface->pitch;
	for (int y = 0; y < viewportH; ++y) {
		std::memcpy(
		    gMist.worldSnapshot8.data() + static_cast<size_t>(y) * static_cast<size_t>(logicalW),
		    palPixels + static_cast<size_t>(y) * static_cast<size_t>(palPitch),
		    static_cast<size_t>(logicalW));
	}

	// 2. Clear UI mask and arm UI capture for all subsequent UI draws in DrawView() & DrawAndBlit().
	std::fill(gMist.uiMask.begin(), gMist.uiMask.end(), kUiMaskWorld);
	gMist.redBackApplied = false;
	gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::UiMask;

	// 3. Advance pause-safe 12 Hz diffusion simulation (clamped dt, zero GenerateRnd()) and smooth per-tile light.
	const bool isPaused = (PauseMode != 0) || (!gbIsMultiplayer && gmenu_is_active());
	const uint32_t dtMs = gMist.clock.advance(SDL_GetTicks(), isPaused, kReliquaryMistMaxFrameDeltaMs);
	UpdateSmoothLight(dtMs);
	gMist.simAccumMs += dtMs;

	int steps = 0;
	while (gMist.simAccumMs >= kReliquaryMistStepIntervalMs && steps < kReliquaryMistMaxStepsPerFrame) {
		StepFullSimulationOnce();
		gMist.simAccumMs -= kReliquaryMistStepIntervalMs;
		++steps;
	}
	if (gMist.simAccumMs > kReliquaryMistStepIntervalMs * 2U) {
		gMist.simAccumMs = kReliquaryMistStepIntervalMs;
	}

	const float simFrac = std::clamp(
	    static_cast<float>(gMist.simAccumMs) / static_cast<float>(kReliquaryMistStepIntervalMs),
	    0.0F,
	    1.0F);

	// 4. Rasterize half-logical-res 32-bit RGBA mist using captured world occlusion buffers.
	const float timeSec = static_cast<float>(gMist.clock.visualTicks) * 0.001F;
	RasterizeMistToBuffer(
	    logicalW,
	    viewportH,
	    gMist.startTile,
	    gMist.startOffset,
	    gMist.zoomed,
	    gMist.zoomOffsetX,
	    static_cast<int>(currlevel),
	    timeSec,
	    dtMs,
	    /*useOcclusionBuffers=*/true,
	    /*applyRedBackTint=*/false,
	    /*useSmoothLight=*/true,
	    /*instantRepelForTest=*/false,
	    simFrac,
	    gMist.mistRgba);

	gMist.frameReady = true;
}

void ReliquaryMistMarkTransRectImpl(const Surface &out, int x, int y, int w, int h)
{
	if (!gMist.frameReady || w <= 0 || h <= 0) {
		return;
	}
	int originX = 0;
	int originY = 0;
	if (!ResolveSurfaceOriginInPalSurface(out, originX, originY)) {
		return;
	}

	const int cx0 = std::max(0, originX + std::max(0, x));
	const int cy0 = std::max(0, originY + std::max(0, y));
	const int cx1 = std::min(gMist.logicalW, originX + std::min(out.w(), x + w));
	const int cy1 = std::min(gMist.viewportH, originY + std::min(out.h(), y + h));
	if (cx0 >= cx1 || cy0 >= cy1) {
		return;
	}

	for (int py = cy0; py < cy1; ++py) {
		uint8_t *row = gMist.uiMask.data() + static_cast<size_t>(py) * static_cast<size_t>(gMist.logicalW);
		for (int px = cx0; px < cx1; ++px) {
			if (row[px] < kUiMaskMaxTransPasses) {
				++row[px];
			}
		}
	}
}

void ReliquaryMistMarkOpaqueRectImpl(const Surface &out, int x, int y, int w, int h)
{
	if (!gMist.frameReady || w <= 0 || h <= 0) {
		return;
	}
	int originX = 0;
	int originY = 0;
	if (!ResolveSurfaceOriginInPalSurface(out, originX, originY)) {
		return;
	}

	const int cx0 = std::max(0, originX + std::max(0, x));
	const int cy0 = std::max(0, originY + std::max(0, y));
	const int cx1 = std::min(gMist.logicalW, originX + std::min(out.w(), x + w));
	const int cy1 = std::min(gMist.viewportH, originY + std::min(out.h(), y + h));
	if (cx0 >= cx1 || cy0 >= cy1) {
		return;
	}

	for (int py = cy0; py < cy1; ++py) {
		StampUiMaskOpaqueSpan(cx0, cx1, py);
	}
}

void ReliquaryMistNotifyRedBack()
{
	if (!gMist.frameReady || gReliquaryMistCaptureMode != ReliquaryMistCaptureMode::UiMask) {
		return;
	}
	if (PalSurface == nullptr || PalSurface->pixels == nullptr) {
		return;
	}

	const uint8_t *pauseTrn = GetPauseTRN();
	const auto *palPixels = static_cast<const uint8_t *>(PalSurface->pixels);
	const int palPitch = PalSurface->pitch;
	const int w = gMist.logicalW;
	const int h = gMist.viewportH;

	// Called right before RedBack() remaps PalSurface in-place:
	// 1. Any non-CLX UI already drawn onto PalSurface (e.g. automap lines, pre-RedBack transRect)
	//    is promoted to opaque so its post-RedBack red-tinted color is preserved verbatim.
	// 2. Pure world pixels in worldSnapshot8 are remapped with pauseTrn so post == pre holds after RedBack().
	for (int y = 0; y < h; ++y) {
		const uint8_t *palRow = palPixels + static_cast<size_t>(y) * static_cast<size_t>(palPitch);
		const size_t rowBase = static_cast<size_t>(y) * static_cast<size_t>(w);
		uint8_t *worldRow = gMist.worldSnapshot8.data() + rowBase;
		uint8_t *maskRow = gMist.uiMask.data() + rowBase;
		for (int x = 0; x < w; ++x) {
			if (maskRow[x] != kUiMaskWorld || palRow[x] != worldRow[x]) {
				maskRow[x] = kUiMaskOpaque;
			}
			worldRow[x] = pauseTrn[worldRow[x]];
		}
	}

	if (!gMist.redBackApplied) {
		gMist.redBackApplied = true;
		// Tint already-rasterized mist RGBA buffer to match the crimson RedBack pause/death look.
		const size_t n = static_cast<size_t>(gMist.halfW) * static_cast<size_t>(gMist.halfH);
		for (size_t i = 0; i < n; ++i) {
			uint8_t *px = gMist.mistRgba.data() + i * 4U;
			if (px[3] == 0) {
				continue;
			}
			const float luma = static_cast<float>(px[0]) * 0.30F
			    + static_cast<float>(px[1]) * 0.59F
			    + static_cast<float>(px[2]) * 0.11F;
			px[0] = static_cast<uint8_t>(std::clamp(luma * 0.85F + 0.5F, 0.0F, 255.0F));
			px[1] = static_cast<uint8_t>(std::clamp(luma * 0.16F + 0.5F, 0.0F, 255.0F));
			px[2] = static_cast<uint8_t>(std::clamp(luma * 0.14F + 0.5F, 0.0F, 255.0F));
		}
	}
}

void ReliquaryMistEndUiCapture(const Surface & /*out*/)
{
	gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::None;
}

bool HasReliquaryMistPresentFrame()
{
#ifdef USE_SDL1
	return false;
#else
	return gMist.frameReady && IsReliquaryMistActive() && PalSurface != nullptr && PalSurface->pixels != nullptr;
#endif
}

#ifndef USE_SDL1
void ReliquaryMistPresentSdl(SDL_Renderer *targetRenderer, SDL_Texture *baseTexture, SDL_Surface *outputSurface)
{
	if (targetRenderer == nullptr || baseTexture == nullptr || outputSurface == nullptr
	    || outputSurface->pixels == nullptr || outputSurface->format == nullptr
	    || PalSurface == nullptr || PalSurface->pixels == nullptr) {
		return;
	}

	const int logicalW = std::min(gMist.logicalW, std::min(outputSurface->w, PalSurface->w));
	const int viewportH = std::min(gMist.viewportH, std::min(outputSurface->h, PalSurface->h));
	if (logicalW <= 0 || viewportH <= 0
	    || !EnsureSdlTextures(targetRenderer, baseTexture, gMist.halfW, gMist.halfH, logicalW, viewportH)) {
		// Graceful fallback to standard baseTexture upload if texture creation failed.
		SDL_UpdateTexture(baseTexture, nullptr, outputSurface->pixels, outputSurface->pitch);
		SDL_SetRenderDrawColor(targetRenderer, 0, 0, 0, 255);
		SDL_RenderClear(targetRenderer);
		SDL_RenderCopy(targetRenderer, baseTexture, nullptr, nullptr);
		return;
	}

	// Precompute 256-entry palette LUT in outputSurface's exact native pixel format.
	std::array<uint32_t, 256> palNative {};
	for (size_t i = 0; i < 256; ++i) {
		const SDL_Color &c = system_palette[i];
		palNative[i] = SDL_MapRGBA(outputSurface->format, c.r, c.g, c.b, 255);
	}

	// Single linear pass:
	// - Writes pure World pixels into outputSurface[0..viewportH) (preserving bottom bar below viewportH).
	// - Writes zero-artifact RGBA32 UI pixels (opaque black index-0 + exact transRect darkening) into uiRgba.
	const auto *palPixels = static_cast<const uint8_t *>(PalSurface->pixels);
	const int palPitch = PalSurface->pitch;
	const uint8_t bpp = outputSurface->format->BytesPerPixel;

	if (bpp == 4) {
		SplitUiPassBpp4(
		    logicalW,
		    viewportH,
		    gMist.logicalW,
		    gMist.worldSnapshot8.data(),
		    palPixels,
		    palPitch,
		    gMist.uiMask.data(),
		    system_palette,
		    palNative,
		    static_cast<uint8_t *>(outputSurface->pixels),
		    outputSurface->pitch,
		    gMist.uiRgba.data());
	} else {
		for (int y = 0; y < viewportH; ++y) {
			const uint8_t *palRow = palPixels + static_cast<size_t>(y) * static_cast<size_t>(palPitch);
			const size_t rowBase = static_cast<size_t>(y) * static_cast<size_t>(gMist.logicalW);
			const uint8_t *worldRow = gMist.worldSnapshot8.data() + rowBase;
			const uint8_t *maskRow = gMist.uiMask.data() + rowBase;
			auto *ui32 = reinterpret_cast<uint32_t *>(gMist.uiRgba.data() + static_cast<size_t>(y) * static_cast<size_t>(logicalW) * 4U);
			auto *outBytes = static_cast<uint8_t *>(outputSurface->pixels) + static_cast<size_t>(y) * static_cast<size_t>(outputSurface->pitch);
			for (int x = 0; x < logicalW; ++x) {
				const uint8_t pre = worldRow[x];
				const uint8_t post = palRow[x];
				const uint32_t native = palNative[pre];
				std::memcpy(outBytes + static_cast<size_t>(x) * static_cast<size_t>(bpp), &native, bpp);

				const uint8_t mask = maskRow[x];
				if (mask == kUiMaskWorld && post == pre) {
					ui32[x] = 0U;
					continue;
				}
				const ReliquaryMistUiCompositeResult uiPx = ResolveUiPixel(pre, post, mask, system_palette);
				const uint8_t bytes[4] = { uiPx.r, uiPx.g, uiPx.b, uiPx.a };
				std::memcpy(&ui32[x], bytes, 4);
			}
		}
	}

	// Scale mist smoothly with PaletteFadeIn / PaletteFadeOut.
	const uint8_t fadeMod = (logical_palette[255].r > 0)
	    ? static_cast<uint8_t>(std::min<int>(255, (static_cast<int>(system_palette[255].r) * 255) / static_cast<int>(logical_palette[255].r)))
	    : system_palette[255].r;
	SDL_SetTextureColorMod(gMist.mistTex, fadeMod, fadeMod, fadeMod);

	// Layer 1: Pure World viewport + bottom control bar
	SDL_UpdateTexture(baseTexture, nullptr, outputSurface->pixels, outputSurface->pitch);
	SDL_SetRenderDrawColor(targetRenderer, 0, 0, 0, 255);
	SDL_RenderClear(targetRenderer);
	SDL_RenderCopy(targetRenderer, baseTexture, nullptr, nullptr);

	const SDL_Rect viewportDst { 0, 0, logicalW, viewportH };

	// Layer 2: Half-res 32-bit RGBA mist (GPU bilinear upscaled, strictly below all UI)
	SDL_UpdateTexture(gMist.mistTex, nullptr, gMist.mistRgba.data(), gMist.halfW * 4);
	SDL_RenderCopy(targetRenderer, gMist.mistTex, nullptr, &viewportDst);

	// Layer 3: Full-res 32-bit RGBA UI layer (strictly on top of mist, scale mode cached in EnsureSdlTextures)
	SDL_UpdateTexture(gMist.uiTex, nullptr, gMist.uiRgba.data(), logicalW * 4);
	SDL_RenderCopy(targetRenderer, gMist.uiTex, nullptr, &viewportDst);
}
#endif

// --- Pure / Testable Helpers ---

ReliquaryMistTileKind ClassifyReliquaryMistTile(Point tile)
{
	if (!InDungeonBounds(tile)) {
		return ReliquaryMistTileKind::Blocked;
	}
	const uint16_t piece = dPiece[tile.x][tile.y];
	if (piece == 0) {
		return ReliquaryMistTileKind::Blocked;
	}

	// Check L1 cathedral doors explicitly: closed doors block 100%, opened doors pass 100%.
	const int8_t rawObj = dObject[tile.x][tile.y];
	if (rawObj != 0) {
		const int oi = rawObj > 0 ? (static_cast<int>(rawObj) - 1) : (-static_cast<int>(rawObj) - 1);
		if (oi >= 0 && oi < MAXOBJECTS) {
			const Object &obj = Objects[oi];
			if (obj._otype == OBJ_L1LDOOR || obj._otype == OBJ_L1RDOOR) {
				// DOOR_CLOSED == 0; DOOR_OPEN == 1, DOOR_BLOCKED == 2.
				return (obj._oVar4 == 0) ? ReliquaryMistTileKind::Blocked : ReliquaryMistTileKind::Open;
			}
		}
	}

	if (!TileHasAny(piece, TileProperties::Solid)) {
		return ReliquaryMistTileKind::Open;
	}
	// Iron grates are Solid without BlockMissile (nSolidTable && !nMissileTable).
	if (!TileHasAny(piece, TileProperties::BlockMissile)) {
		return ReliquaryMistTileKind::Grate;
	}
	return ReliquaryMistTileKind::Blocked;
}

float GetReliquaryMistTilePermeability(Point tile)
{
	switch (ClassifyReliquaryMistTile(tile)) {
	case ReliquaryMistTileKind::Open:
		return kReliquaryMistOpenTransfer;
	case ReliquaryMistTileKind::Grate:
		return kReliquaryMistGrateTransfer;
	case ReliquaryMistTileKind::Blocked:
	default:
		return kReliquaryMistBlockedTransfer;
	}
}

bool IsReliquaryMistFireBurnMissile(MissileID id) noexcept
{
	switch (id) {
	case MissileID::Firebolt:
	case MissileID::Fireball:
	case MissileID::FireWall:
	case MissileID::FlameWave:
	case MissileID::Guardian:
	case MissileID::Inferno:
		return true;
	default:
		return false;
	}
}

uint8_t ComputeReliquaryMistKneeOcclusion(int pixelY, int footY, int zoomScale) noexcept
{
	const int scale = std::max(1, zoomScale);
	const int heightAboveFootPx = (footY - pixelY) * scale;
	if (heightAboveFootPx >= kReliquaryMistKneeSolidHeightPx) {
		return 255;
	}
	if (heightAboveFootPx <= kReliquaryMistFootFreeBandPx) {
		return 0;
	}
	const int bandPos = heightAboveFootPx - kReliquaryMistFootFreeBandPx;
	return static_cast<uint8_t>((bandPos * 255 + (kReliquaryMistKneeBandPx / 2)) / kReliquaryMistKneeBandPx);
}

void ResetReliquaryMistGridForTest(float initialDensity, bool clearVaultMask)
{
	EnsureNoiseLutInitialized();
	const float clamped = std::clamp(initialDensity, 0.0F, 1.0F);
	for (int x = 0; x < MAXDUNX; ++x) {
		gMist.densityA[x].fill(clamped);
		gMist.densityB[x].fill(clamped);
		if (clearVaultMask) {
			gMist.vaultMask[x].fill(0);
		}
	}
	SyncSmoothLightImmediate();
	gMist.useBufferB = false;
	gMist.prevPlayerTileValid.fill(false);
	gMist.playerRepel.fill(0.0F);
	gMist.prevMonsterTileValid.fill(false);
	gMist.monsterRepel.fill(0.0F);
	gMist.simAccumMs = 0;
	gMist.ambientReplenishEnabled = (clamped > 0.0F);
	gMist.levelInitialized = true;
}

void SetReliquaryMistTileDensityForTest(Point tile, float density)
{
	if (!InDungeonBounds(tile)) {
		return;
	}
	const float clamped = std::clamp(density, 0.0F, 1.0F);
	gMist.densityA[tile.x][tile.y] = clamped;
	gMist.densityB[tile.x][tile.y] = clamped;
}

void SetReliquaryMistVaultTileForTest(Point tile, bool isVault)
{
	if (!InDungeonBounds(tile)) {
		return;
	}
	gMist.vaultMask[tile.x][tile.y] = isVault ? 1 : 0;
}

float GetReliquaryMistTileDensity(Point tile)
{
	if (!InDungeonBounds(tile)) {
		return 0.0F;
	}
	return CurrentDensityConst()[tile.x][tile.y];
}

bool IsReliquaryMistVaultTile(Point tile)
{
	if (!InDungeonBounds(tile)) {
		return false;
	}
	return gMist.vaultMask[tile.x][tile.y] != 0;
}

void InitializeReliquaryMistFromLevelStateForTest(Point entranceTile, int prewarmSteps)
{
	InitializeFromCurrentLevel(entranceTile, prewarmSteps);
}

void StepReliquaryMistSimulationForTest(int steps)
{
	EnsureNoiseLutInitialized();
	const int count = std::max(0, steps);
	for (int i = 0; i < count; ++i) {
		StepFullSimulationOnce();
	}
}

ReliquaryMistPixelSample EvaluateReliquaryMistPixelForTest(
    int /*hx*/,
    int /*hy*/,
    float wx,
    float wy,
    int level,
    int16_t wallDepth,
    uint8_t silhouetteOccl,
    int16_t silhouetteDepth,
    float /*timeSec*/,
    int16_t cutawayDepth)
{
	EnsureNoiseLutInitialized();
	const int tx = static_cast<int>(std::floor(wx + 0.5F));
	const int ty = static_cast<int>(std::floor(wy + 0.5F));
	const float light = SampleTileLightFactor({ tx, ty });
	if (light <= 0.005F) {
		return {};
	}
	const float rho = InDungeonBounds({ tx, ty }) ? CurrentDensityConst()[tx][ty] : 0.0F;
	if (rho <= 0.02F) {
		return {};
	}
	const float baseDensity = std::clamp(rho, 0.0F, 1.0F);
	const uint32_t rawAlpha = static_cast<uint32_t>(std::clamp(baseDensity * (1.35F - 0.35F * baseDensity) * light * 160.0F, 0.0F, 255.0F));
	const auto puffDepth = static_cast<int16_t>(tx + ty);
	const uint32_t occluded = ApplyPuffPixelOcclusion(rawAlpha, puffDepth, wallDepth, cutawayDepth, silhouetteOccl, silhouetteDepth);
	const uint32_t idx = (occluded < 255U) ? occluded : 255U;
	const auto &lut = (level == kReliquaryLevel2) ? gColorLutL2 : gColorLutL1;
	const auto &c = lut[idx];
	return { c[0], c[1], c[2], c[3] };
}

void ResetReliquaryMistOcclusionForTest(int logicalW, int viewportH)
{
	EnsureBuffersSized(logicalW, viewportH);
	std::fill(gMist.wallDepthBuf.begin(), gMist.wallDepthBuf.end(), kDepthUnset);
	std::fill(gMist.cutawayDepthBuf.begin(), gMist.cutawayDepthBuf.end(), kDepthUnset);
	std::fill(gMist.silhouetteOcclBuf.begin(), gMist.silhouetteOcclBuf.end(), static_cast<uint8_t>(0));
	std::fill(gMist.silhouetteDepthBuf.begin(), gMist.silhouetteDepthBuf.end(), kDepthUnset);
}

void SetReliquaryMistOcclusionPixelForTest(
    int hx,
    int hy,
    int16_t wallDepth,
    int16_t cutawayDepth,
    uint8_t silhouetteOccl,
    int16_t silhouetteDepth)
{
	if (hx < 0 || hx >= gMist.halfW || hy < 0 || hy >= gMist.halfH) {
		return;
	}
	const size_t idx = static_cast<size_t>(hy) * static_cast<size_t>(gMist.halfW) + static_cast<size_t>(hx);
	gMist.wallDepthBuf[idx] = wallDepth;
	gMist.cutawayDepthBuf[idx] = cutawayDepth;
	gMist.silhouetteOcclBuf[idx] = silhouetteOccl;
	gMist.silhouetteDepthBuf[idx] = silhouetteDepth;
}

void RasterizeReliquaryMistBufferForTest(
    int logicalW,
    int viewportH,
    Point startTile,
    Displacement startOffset,
    int level,
    float timeSec,
    std::vector<uint8_t> &outRgba,
    bool useOcclusionBuffers,
    bool zoomed,
    int zoomOffsetX)
{
	RasterizeMistToBuffer(
	    logicalW,
	    viewportH,
	    startTile,
	    startOffset,
	    zoomed,
	    zoomOffsetX,
	    level,
	    timeSec,
	    /*dtMs=*/0,
	    useOcclusionBuffers,
	    /*applyRedBackTint=*/false,
	    /*useSmoothLight=*/false,
	    /*instantRepelForTest=*/true,
	    /*simFrac=*/1.0F,
	    outRgba);
}

ReliquaryMistUiCompositeResult ResolveReliquaryMistUiPixelForTest(
    uint8_t preWorldIdx,
    uint8_t postPalIdx,
    uint8_t uiMask,
    const std::array<SDL_Color, 256> &palette)
{
	return ResolveUiPixel(preWorldIdx, postPalIdx, uiMask, palette);
}

void RunReliquaryMistUiSplitPassForTest(
    int logicalW,
    int viewportH,
    const uint8_t *world8,
    const uint8_t *pal8,
    int palPitch,
    const uint8_t *uiMask,
    const std::array<SDL_Color, 256> &palette,
    const std::array<uint32_t, 256> &palNative,
    uint32_t *out32,
    int outPitchBytes,
    uint8_t *outUiRgba)
{
	SplitUiPassBpp4(
	    logicalW,
	    viewportH,
	    logicalW,
	    world8,
	    pal8,
	    palPitch,
	    uiMask,
	    palette,
	    palNative,
	    reinterpret_cast<uint8_t *>(out32),
	    outPitchBytes,
	    outUiRgba);
}

void SetReliquaryMistWorldPassActiveForTest(bool active, bool zoomed, int zoomOffsetX)
{
	gReliquaryMistWorldPassActive = active;
	gReliquaryMistCaptureMode = ReliquaryMistCaptureMode::None;
	gMist.zoomed = zoomed;
	gMist.zoomOffsetX = zoomOffsetX;
}

void GetReliquaryMistOcclusionPixelForTest(int hx, int hy, int16_t &outWallDepth, int16_t &outCutawayDepth)
{
	if (hx < 0 || hx >= gMist.halfW || hy < 0 || hy >= gMist.halfH) {
		outWallDepth = kDepthUnset;
		outCutawayDepth = kDepthUnset;
		return;
	}
	const size_t idx = static_cast<size_t>(hy) * static_cast<size_t>(gMist.halfW) + static_cast<size_t>(hx);
	outWallDepth = gMist.wallDepthBuf[idx];
	outCutawayDepth = gMist.cutawayDepthBuf[idx];
}

} // namespace devilution
