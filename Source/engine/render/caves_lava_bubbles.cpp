/**
 * @file caves_lava_bubbles.cpp
 *
 * Implementation of Caves (DTYPE_CAVES) 3D Boiling Lava Bubbles with 15-tile
 * proximity audio, continuous wall/cliff occlusion, and millibel caching.
 *
 * MULTIPLAYER DETERMINISM INVARIANT:
 * Uses strictly isolated client-side cosmetic state (cosmetic_rng.hpp). Never calls
 * the core gameplay LCG and never mutates any gameplay, network, or save tables.
 */
#include "engine/render/caves_lava_bubbles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <SDL.h>

#include "diablo.h"
#include "effects.h"
#include "engine/audio_config_utils.hpp"
#include "engine/palette.h"
#include "engine/render/cosmetic_rng.hpp"
#include "gmenu.h"
#include "levels/gendung.h"
#include "lighting.h"
#include "player.h"
#include "utils/display.h"

namespace devilution {

namespace {

uint32_t GetCavesLavaSeedHash()
{
	uint32_t h = 2166136261U;
	const uint32_t floorSeed = (currlevel < 25) ? glSeedTbl[currlevel] : 0U;
	h = (h ^ floorSeed) * 16777619U;
	h = (h ^ static_cast<uint32_t>(currlevel)) * 16777619U;
	h = (h ^ static_cast<uint32_t>(leveltype)) * 16777619U;
	return CosmeticFastHash32(h);
}

inline bool IsCavesLavaTile(Point tile)
{
	if (leveltype != DTYPE_CAVES || !InDungeonBounds(tile))
		return false;
	const uint16_t piece = dPiece[tile.x][tile.y];
	if (piece == 0)
		return false;
	if ((piece >= 55 && piece <= 146) || (piece >= 153 && piece <= 160) || piece == 149 || piece == 151)
		return true;
	return false;
}

struct LavaBubble {
	bool active;
	Point tile;
	int8_t offsetX;
	int8_t offsetY;
	bool snappedToLava;
	uint8_t swellTicks;
	uint8_t burstTicks;
	uint8_t rippleTicks;
	uint8_t age;
	uint8_t maxRadX;
	uint8_t maxRadY;
	uint8_t seed;
};

constexpr size_t MaxLavaBubbles = 36;
std::array<LavaBubble, MaxLavaBubbles> gLavaBubbles;
std::array<std::array<uint8_t, MAXDUNY>, MAXDUNX> gBubbleCountOnTile;
CosmeticPrng gLavaBubbleRng;
int gLastLavaBubbleMillibel = INT32_MIN;
bool gLastLavaWindowFocused = true;
bool gLastLavaLowPassEnabled = false;
float gLastLavaLowPassGain = 1.0F;
float gLastLavaLowPassGainHf = 1.0F;
LavaAudioOcclusionState gLavaOcclusionState {};

void ResetLavaAudioState()
{
	gLastLavaBubbleMillibel = INT32_MIN;
	gLastLavaWindowFocused = true;
	gLastLavaLowPassEnabled = false;
	gLastLavaLowPassGain = 1.0F;
	gLastLavaLowPassGainHf = 1.0F;
	gLavaOcclusionState = LavaAudioOcclusionState {};
}

inline bool IsLavaAudioTileOccluding(Point pt)
{
	if (!InDungeonBounds(pt))
		return true;
	const uint16_t piece = dPiece[pt.x][pt.y];
	if (piece == 0)
		return true;
	// Standard rock walls (BlockLight) and cave cliff/plateau edge tiles (BlockMissile).
	// Open lava rivers have neither BlockLight nor BlockMissile so sound propagates freely over open lava.
	if (TileHasAny(piece, TileProperties::BlockLight | TileProperties::BlockMissile))
		return true;
	// Elevated cave cliff overhang pieces sharing lava dPiece IDs with solid upper rock microtiles.
	if (IsCavesLavaTile(pt) && TileHasAny(piece, TileProperties::Solid)) {
		const MICROS &micros = DPieceMicros[piece];
		for (int i = 2; i < MicroTileLen; i++) {
			if (micros.mt[i] != 0)
				return true;
		}
	}
	return false;
}

bool IsLavaTileOccluded(Point listenerTile, Point lavaTile)
{
	return !LineClear([listenerTile, lavaTile](Point pt) {
		if (pt == listenerTile || pt == lavaTile)
			return true;
		return !IsLavaAudioTileOccluding(pt);
	},
	    listenerTile, lavaTile);
}

uint32_t gCachedLavaPaletteVersion = 0xFFFFFFFFU;
uint8_t gLavaCrustIdx = 1;
uint8_t gLavaBodyIdx = 10;
uint8_t gLavaRimIdx = 22;
uint8_t gLavaSpecIdx = 31;

uint32_t NextBubbleRand()
{
	return gLavaBubbleRng.nextU32();
}

/**
 * Updates live lava bubble indices from the rotated system_palette[1..31].
 */
void EnsureLiveLavaBubbleShades()
{
	if (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active()))
		return;
	if (gCachedLavaPaletteVersion == pal_surface_palette_version)
		return;
	gCachedLavaPaletteVersion = pal_surface_palette_version;

	struct IdxLum {
		uint8_t idx;
		int lum;
	};
	std::array<IdxLum, 31> entries;
	for (int i = 1; i <= 31; i++) {
		const SDL_Color &c = system_palette[i];
		entries[i - 1] = { static_cast<uint8_t>(i), static_cast<int>(c.r) * 2 + static_cast<int>(c.g) * 3 + static_cast<int>(c.b) };
	}
	std::sort(entries.begin(), entries.end(), [](const IdxLum &a, const IdxLum &b) {
		return a.lum < b.lum;
	});

	gLavaCrustIdx = entries[4].idx;
	gLavaBodyIdx = entries[15].idx;
	gLavaRimIdx = entries[24].idx;
	gLavaSpecIdx = entries[30].idx;
}

/**
 * Plays LS_LAVABUBBLES strictly on non-positional stereo direct channels (no HRTF, no 3D panning)
 * with a 15-tile hearing radius, continuous tile-cached wall/cliff occlusion (no tileDist > 4 exemption),
 * 2-tick hysteresis, smooth 300ms occlusion ramp, and direct low-pass filter muffling.
 */
void SyncLavaBubbleAudio()
{
	const bool isMenuPaused = (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active()));
	if (!gbRunGame || !gbSoundOn || isMenuPaused || leveltype != DTYPE_CAVES || setlevel) {
		if (gLastLavaBubbleMillibel != INT32_MIN) {
			StopSFX(LS_LAVABUBBLES);
			ResetLavaAudioState();
		}
		return;
	}

	const Point center = MyPlayer != nullptr ? Point(MyPlayer->position.tile) : ViewPosition;
	constexpr int MaxHearRadius = 15;
	constexpr int MaxHearRadiusSq = MaxHearRadius * MaxHearRadius;

	if (gLavaOcclusionState.cachedPlayerX != center.x
	    || gLavaOcclusionState.cachedPlayerY != center.y
	    || gLavaOcclusionState.cachedLevel != static_cast<int>(currlevel)) {
		struct LavaCandidate {
			int dSq;
			Point tile;
		};
		std::array<LavaCandidate, (MaxHearRadius * 2 + 1) * (MaxHearRadius * 2 + 1)> candidates {};
		size_t candidateCount = 0;

		const int minX = std::max(0, center.x - MaxHearRadius);
		const int maxX = std::min(MAXDUNX - 1, center.x + MaxHearRadius);
		const int minY = std::max(0, center.y - MaxHearRadius);
		const int maxY = std::min(MAXDUNY - 1, center.y + MaxHearRadius);

		for (int x = minX; x <= maxX; x++) {
			const int dx = x - center.x;
			for (int y = minY; y <= maxY; y++) {
				const int dy = y - center.y;
				const int dSq = dx * dx + dy * dy;
				if (dSq > MaxHearRadiusSq)
					continue;
				if (IsCavesLavaTile({ x, y })) {
					candidates[candidateCount++] = { dSq, { x, y } };
				}
			}
		}

		float nearestUnoccludedDist = -1.0F;
		float nearestOccludedDist = -1.0F;
		if (candidateCount > 0) {
			std::sort(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(candidateCount),
			    [](const LavaCandidate &a, const LavaCandidate &b) {
				    return a.dSq < b.dSq;
			    });
			nearestOccludedDist = std::sqrt(static_cast<float>(candidates[0].dSq));
			for (size_t i = 0; i < candidateCount; i++) {
				if (!IsLavaTileOccluded(center, candidates[i].tile)) {
					nearestUnoccludedDist = std::sqrt(static_cast<float>(candidates[i].dSq));
					break;
				}
			}
		}

		gLavaOcclusionState.cachedPlayerX = center.x;
		gLavaOcclusionState.cachedPlayerY = center.y;
		gLavaOcclusionState.cachedLevel = static_cast<int>(currlevel);
		gLavaOcclusionState.cachedHasLava = (candidateCount > 0);
		gLavaOcclusionState.cachedNearestUnoccludedDist = nearestUnoccludedDist;
		gLavaOcclusionState.cachedNearestOccludedDist = nearestOccludedDist;
	}

	const LavaAudioStepResult step = EvaluateLavaAudioOcclusionStep(
	    gLavaOcclusionState,
	    gLavaOcclusionState.cachedHasLava,
	    gLavaOcclusionState.cachedNearestUnoccludedDist,
	    gLavaOcclusionState.cachedNearestOccludedDist,
	    SDL_GetTicks());

	if (!step.shouldPlay) {
		if (gLastLavaBubbleMillibel != INT32_MIN) {
			StopSFX(LS_LAVABUBBLES);
			gLastLavaBubbleMillibel = INT32_MIN;
			gLastLavaLowPassEnabled = false;
			gLastLavaLowPassGain = 1.0F;
			gLastLavaLowPassGainHf = 1.0F;
		}
		return;
	}

	const bool isFocused = sound_is_window_focused() && diablo_is_focused();
	const bool needsVolUpdate = ShouldSyncLoopingLavaAudio(
	    effect_is_playing(LS_LAVABUBBLES),
	    gLastLavaBubbleMillibel,
	    step.volumeMillibels,
	    gLastLavaWindowFocused,
	    isFocused);
	if (needsVolUpdate) {
		PlayLoopingSFX(LS_LAVABUBBLES, step.volumeMillibels);
		gLastLavaBubbleMillibel = step.volumeMillibels;
		gLastLavaWindowFocused = isFocused;
	}

	const bool needsFilterUpdate = needsVolUpdate
	    || step.lowPassEnabled != gLastLavaLowPassEnabled
	    || std::fabs(step.lowPassGain - gLastLavaLowPassGain) >= 0.01F
	    || std::fabs(step.lowPassGainHf - gLastLavaLowPassGainHf) >= 0.01F;
	if (needsFilterUpdate) {
		SetLoopingSfxDirectLowPass(LS_LAVABUBBLES, step.lowPassEnabled, step.lowPassGain, step.lowPassGainHf);
		gLastLavaLowPassEnabled = step.lowPassEnabled;
		gLastLavaLowPassGain = step.lowPassGain;
		gLastLavaLowPassGainHf = step.lowPassGainHf;
	}
}

void TrySpawnCavesLavaBubble(Point center, bool randomInitialAge)
{
	const uint32_t r = NextBubbleRand();
	const int tx = center.x - 15 + static_cast<int>(r % 31U);
	const int ty = center.y - 15 + static_cast<int>((r >> 6) % 31U);
	const Point candidate { tx, ty };
	if (!IsCavesLavaTile(candidate))
		return;

	if (gBubbleCountOnTile[tx][ty] >= 1)
		return;

	LavaBubble *freeSlot = nullptr;
	for (LavaBubble &b : gLavaBubbles) {
		if (!b.active) {
			freeSlot = &b;
			break;
		}
	}
	if (freeSlot == nullptr)
		return;

	const uint32_t r2 = NextBubbleRand();
	freeSlot->active = true;
	freeSlot->tile = candidate;
	freeSlot->offsetX = static_cast<int8_t>(-7 + static_cast<int>(r2 % 15U));
	freeSlot->offsetY = static_cast<int8_t>(-3 + static_cast<int>((r2 >> 5) % 7U));
	freeSlot->snappedToLava = false;
	freeSlot->swellTicks = static_cast<uint8_t>(60 + ((r2 >> 9) % 32U));
	freeSlot->burstTicks = static_cast<uint8_t>(14 + ((r2 >> 15) % 6U));
	freeSlot->rippleTicks = static_cast<uint8_t>(16 + ((r2 >> 18) % 8U));
	freeSlot->age = randomInitialAge ? static_cast<uint8_t>(r2 % freeSlot->swellTicks) : 0;
	freeSlot->maxRadX = static_cast<uint8_t>(7 + ((r2 >> 21) % 4U));
	freeSlot->maxRadY = static_cast<uint8_t>(std::max<int>(5, (freeSlot->maxRadX * 2 + 1) / 3));
	freeSlot->seed = static_cast<uint8_t>((r2 >> 24) & 0xFFU);
	gBubbleCountOnTile[tx][ty]++;
}

inline bool IsSafeLavaFootprint(const Surface &out, int cx, int cy, int radX, int radY)
{
	const int rx = radX + 2;
	const int ry = radY + 2;
	if (cx - rx < 0 || cx + rx >= out.w() || cy - ry < 0 || cy + ry >= out.h())
		return false;

	auto isLavaPx = [&](int px, int py) {
		const uint8_t c = out[{ px, py }];
		return c >= 1 && c <= 31;
	};

	return isLavaPx(cx, cy) && isLavaPx(cx - rx, cy) && isLavaPx(cx + rx, cy)
	    && isLavaPx(cx, cy - ry) && isLavaPx(cx, cy + ry);
}

} // namespace

void ResetCavesLavaBubbles()
{
	StopSFX(LS_LAVABUBBLES);
	ResetLavaAudioState();
	for (LavaBubble &b : gLavaBubbles) {
		b.active = false;
	}
	for (int x = 0; x < MAXDUNX; x++) {
		for (int y = 0; y < MAXDUNY; y++) {
			gBubbleCountOnTile[x][y] = 0;
		}
	}
	gLavaBubbleRng.seed(static_cast<uint64_t>(GetCavesLavaSeedHash()) ^ 0x5BF03635A341316CULL);
	gCachedLavaPaletteVersion = 0xFFFFFFFFU;

	if (leveltype == DTYPE_CAVES) {
		const Point center = MyPlayer != nullptr ? Point(MyPlayer->position.tile) : ViewPosition;
		for (int i = 0; i < 64; i++) {
			TrySpawnCavesLavaBubble(center, true);
		}
	}
}

void UpdateCavesLavaBubblesSimulation()
{
	if (leveltype != DTYPE_CAVES) {
		if (gLastLavaBubbleMillibel != INT32_MIN) {
			StopSFX(LS_LAVABUBBLES);
			ResetLavaAudioState();
		}
		return;
	}

	if (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active())) {
		if (gLastLavaBubbleMillibel != INT32_MIN) {
			StopSFX(LS_LAVABUBBLES);
			ResetLavaAudioState();
		}
		return;
	}

	const Point center = MyPlayer != nullptr ? Point(MyPlayer->position.tile) : ViewPosition;

	for (LavaBubble &b : gLavaBubbles) {
		if (!b.active)
			continue;

		b.age++;
		if (b.age >= b.swellTicks + b.burstTicks + b.rippleTicks
		    || std::abs(b.tile.x - center.x) > 20
		    || std::abs(b.tile.y - center.y) > 20) {
			if (InDungeonBounds(b.tile) && gBubbleCountOnTile[b.tile.x][b.tile.y] > 0) {
				gBubbleCountOnTile[b.tile.x][b.tile.y]--;
			}
			b.active = false;
		}
	}

	for (int attempt = 0; attempt < 3; attempt++) {
		TrySpawnCavesLavaBubble(center, false);
	}

	SyncLavaBubbleAudio();
}

void DrawCavesLavaBubblesOnTile(const Surface &out, Point tilePosition, Point targetBufferPosition, int lightIndex)
{
	if (leveltype != DTYPE_CAVES || lightIndex >= LightsMax)
		return;
	if (!InDungeonBounds(tilePosition) || gBubbleCountOnTile[tilePosition.x][tilePosition.y] == 0)
		return;

	EnsureLiveLavaBubbleShades();

	const uint8_t crustCol = gLavaCrustIdx;
	const uint8_t bodyCol = gLavaBodyIdx;
	const uint8_t rimCol = gLavaRimIdx;
	const uint8_t specCol = gLavaSpecIdx;

	const int tileCenterX = targetBufferPosition.x + 32;
	const int tileCenterY = targetBufferPosition.y - 16;

	auto plotLavaOnly = [&](int px, int py, uint8_t col) {
		if (px < 0 || px >= out.w() || py < 0 || py >= out.h())
			return;
		uint8_t &dst = out[{ px, py }];
		if (dst >= 1 && dst <= 31) {
			dst = col;
		}
	};

	for (LavaBubble &b : gLavaBubbles) {
		if (!b.active || b.tile != tilePosition)
			continue;

		const int maxRx = static_cast<int>(b.maxRadX);
		const int maxRy = static_cast<int>(b.maxRadY);

		if (!b.snappedToLava) {
			bool foundSafeSpot = IsSafeLavaFootprint(out, tileCenterX + b.offsetX, tileCenterY + b.offsetY, maxRx, maxRy);
			if (!foundSafeSpot) {
				for (int tryIdx = 0; tryIdx < 16; tryIdx++) {
					const int candOffX = -8 + ((b.seed * 7 + tryIdx * 5) % 17);
					const int candOffY = -4 + ((b.seed * 3 + tryIdx * 3) % 9);
					if (IsSafeLavaFootprint(out, tileCenterX + candOffX, tileCenterY + candOffY, maxRx, maxRy)) {
						b.offsetX = static_cast<int8_t>(candOffX);
						b.offsetY = static_cast<int8_t>(candOffY);
						foundSafeSpot = true;
						break;
					}
				}
			}
			if (!foundSafeSpot) {
				if (gBubbleCountOnTile[tilePosition.x][tilePosition.y] > 0)
					gBubbleCountOnTile[tilePosition.x][tilePosition.y]--;
				b.active = false;
				continue;
			}
			b.snappedToLava = true;
		}

		const int cx = tileCenterX + static_cast<int>(b.offsetX);
		const int cy = tileCenterY + static_cast<int>(b.offsetY);

		if (b.age < b.swellTicks) {
			const int progress256 = (static_cast<int>(b.age) * 256) / std::max<int>(1, b.swellTicks);
			const int ease256 = 256 - (((256 - progress256) * (256 - progress256)) >> 8);
			const int rx16 = std::max(40, (maxRx * 16 * ease256 + 128) >> 8);
			const int ry16 = std::max(32, (maxRy * 16 * ease256 + 128) >> 8);
			const int rxBound = (rx16 + 15) >> 4;
			const int ryBound = (ry16 + 15) >> 4;
			const int domeLift = (6 * ease256 + 128) >> 8;

			const int rxSq256 = std::max(1, rx16 * rx16);
			const int rySq256 = std::max(1, ry16 * ry16);

			for (int dy = -ryBound - domeLift - 1; dy <= ryBound + 1; dy++) {
				for (int dx = -rxBound - 1; dx <= rxBound + 1; dx++) {
					const int baseNorm256 = (dx * dx * 65536) / rxSq256 + (dy * dy * 65536) / rySq256;
					if (baseNorm256 >= 196 && baseNorm256 <= 284 && dy >= -1) {
						plotLavaOnly(cx + dx, cy + dy, crustCol);
					}

					const int domeDy = dy + domeLift;
					const int domeNorm256 = (dx * dx * 65536) / rxSq256 + (domeDy * domeDy * 65536) / rySq256;
					if (domeNorm256 > 256)
						continue;

					const int specDx16 = dx * 16 + std::max(16, rx16 / 3);
					const int specDy16 = domeDy * 16 + std::max(16, ry16 / 3);
					const int specNorm256 = (specDx16 * specDx16 * 256) / rxSq256 + (specDy16 * specDy16 * 256) / rySq256;

					uint8_t col = bodyCol;
					if (domeNorm256 >= 196) {
						col = crustCol;
					} else if (specNorm256 <= 44) {
						col = specCol;
					} else if (specNorm256 <= 118) {
						col = rimCol;
					}
					plotLavaOnly(cx + dx, cy + dy, col);
				}
			}
		} else if (b.age < b.swellTicks + b.burstTicks) {
			const int burstAge = static_cast<int>(b.age - b.swellTicks);
			const int burst256 = (burstAge * 256) / std::max<int>(1, b.burstTicks);
			const int rx16 = maxRx * 16 + ((burst256 * 48) >> 8);
			const int ry16 = maxRy * 16 + ((burst256 * 28) >> 8);
			const int rxBound = (rx16 + 15) >> 4;
			const int ryBound = (ry16 + 15) >> 4;
			const int rxSq256 = std::max(1, rx16 * rx16);
			const int rySq256 = std::max(1, ry16 * ry16);

			for (int dy = -ryBound - 1; dy <= ryBound + 1; dy++) {
				for (int dx = -rxBound - 1; dx <= rxBound + 1; dx++) {
					const int norm256 = (dx * dx * 65536) / rxSq256 + (dy * dy * 65536) / rySq256;
					if (norm256 < 115 || norm256 > 264)
						continue;

					const int angleHash = ((dx * 7 + dy * 13 + static_cast<int>(b.seed)) & 7);
					if (burst256 > 140 && angleHash < 2)
						continue;

					const uint8_t col = (norm256 >= 170 && norm256 <= 225)
					    ? ((angleHash == 3) ? specCol : rimCol)
					    : bodyCol;
					plotLavaOnly(cx + dx, cy + dy, col);
				}
			}
		} else {
			const int rippleAge = static_cast<int>(b.age - b.swellTicks - b.burstTicks);
			const int ripple256 = (rippleAge * 256) / std::max<int>(1, b.rippleTicks);
			const int rx16 = (maxRx + 3) * 16 + ((ripple256 * 40) >> 8);
			const int ry16 = (maxRy + 2) * 16 + ((ripple256 * 24) >> 8);
			const int rxBound = (rx16 + 15) >> 4;
			const int ryBound = (ry16 + 15) >> 4;
			const int rxSq256 = std::max(1, rx16 * rx16);
			const int rySq256 = std::max(1, ry16 * ry16);

			for (int dy = -ryBound; dy <= ryBound; dy++) {
				for (int dx = -rxBound; dx <= rxBound; dx++) {
					const int norm256 = (dx * dx * 65536) / rxSq256 + (dy * dy * 65536) / rySq256;
					if (norm256 >= 185 && norm256 <= 256) {
						plotLavaOnly(cx + dx, cy + dy, (ripple256 < 128) ? bodyCol : crustCol);
					}
				}
			}
		}
	}
}

} // namespace devilution
