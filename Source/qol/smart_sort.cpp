/**
 * @file qol/smart_sort.cpp
 *
 * Smart space-maximizing 2D bin-packing sorter for Inventory (10x4) and Stash (10x10 per page).
 */

#include "qol/smart_sort.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <tuple>
#include <utility>
#include <vector>

#include "control.h"
#include "cursor.h"
#include "diablo.h"
#include "doom.h"
#include "effects.h"
#include "engine.h"
#include "engine/palette.h"
#include "engine/surface.hpp"
#include "gmenu.h"
#include "inv.h"
#include "items.h"
#include "minitext.h"
#include "msg.h"
#include "multi.h"
#include "net/realm_client.h"
#include "panels/ui_panels.hpp"
#include "pfile.h"
#include "player.h"
#include "plrmsg.h"
#include "qol/realm_trade.h"
#include "qol/stash.h"
#include "stores.h"

namespace devilution {

extern TBuffer lowPriorityBuffer;

namespace {

constexpr int kMaxGridCells = kMaxSortGridWidth * kMaxSortGridHeight;
constexpr int kMaxFreeRects = 128;
constexpr int kMaxBacktrackNodes = 2500;

struct FreeRect {
	uint8_t x = 0;
	uint8_t y = 0;
	uint8_t w = 0;
	uint8_t h = 0;
};

enum class ItemOrderMode : uint8_t {
	HeightDesc = 0,
	WidthDesc = 1,
	AreaDesc = 2,
	CategoryFirst = 3,
};

enum class MaxRectsHeuristic : uint8_t {
	BestShortSideFit = 0,
	LeftMostBottomLeft = 1,
	ContactPoint = 2,
};

bool InvSortButtonPressed = false;

bool CanonicalItemLess(const PackItemInput &a, const PackItemInput &b)
{
	return std::tie(a.category, a.height, a.width, a.subKey, a.tieKey, a.sourceIndex)
	    < std::tie(b.category, b.height, b.width, b.subKey, b.tieKey, b.sourceIndex);
}

bool OrderItemLess(const PackItemInput &a, const PackItemInput &b, ItemOrderMode mode)
{
	const int areaA = static_cast<int>(a.width) * static_cast<int>(a.height);
	const int areaB = static_cast<int>(b.width) * static_cast<int>(b.height);
	const int maxSideA = std::max<int>(a.width, a.height);
	const int maxSideB = std::max<int>(b.width, b.height);

	switch (mode) {
	case ItemOrderMode::HeightDesc:
		if (a.height != b.height)
			return a.height > b.height;
		if (a.width != b.width)
			return a.width > b.width;
		if (areaA != areaB)
			return areaA > areaB;
		break;
	case ItemOrderMode::WidthDesc:
		if (a.width != b.width)
			return a.width > b.width;
		if (a.height != b.height)
			return a.height > b.height;
		if (areaA != areaB)
			return areaA > areaB;
		break;
	case ItemOrderMode::AreaDesc:
		if (areaA != areaB)
			return areaA > areaB;
		if (maxSideA != maxSideB)
			return maxSideA > maxSideB;
		if (a.height != b.height)
			return a.height > b.height;
		if (a.width != b.width)
			return a.width > b.width;
		break;
	case ItemOrderMode::CategoryFirst:
		if (a.category != b.category)
			return a.category < b.category;
		if (a.height != b.height)
			return a.height > b.height;
		if (a.width != b.width)
			return a.width > b.width;
		break;
	}

	return CanonicalItemLess(a, b);
}

bool CanPlaceAt(int gridWidth, int gridHeight, const uint8_t *occupied, int x, int y, int w, int h)
{
	if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > gridWidth || y + h > gridHeight)
		return false;
	for (int dy = 0; dy < h; ++dy) {
		const int rowBase = (y + dy) * gridWidth + x;
		for (int dx = 0; dx < w; ++dx) {
			if (occupied[rowBase + dx] != 0)
				return false;
		}
	}
	return true;
}

void MarkOccupied(int gridWidth, uint8_t *occupied, int x, int y, int w, int h, uint8_t value)
{
	for (int dy = 0; dy < h; ++dy) {
		const int rowBase = (y + dy) * gridWidth + x;
		for (int dx = 0; dx < w; ++dx) {
			occupied[rowBase + dx] = value;
		}
	}
}

int32_t CountNonOverlapping2xHFreeSlots(int gridWidth, int gridHeight, const uint8_t *occupiedMask, int boxHeight)
{
	if (gridWidth < 2 || gridHeight < boxHeight)
		return 0;

	std::array<int32_t, kMaxSortGridWidth> pairCapacity {};
	for (int c = 0; c + 1 < gridWidth; ++c) {
		int32_t count = 0;
		int y = 0;
		while (y + boxHeight <= gridHeight) {
			bool freeBlock = true;
			for (int dy = 0; dy < boxHeight; ++dy) {
				const int rowBase = (y + dy) * gridWidth;
				if (occupiedMask[rowBase + c] != 0 || occupiedMask[rowBase + c + 1] != 0) {
					freeBlock = false;
					break;
				}
			}
			if (freeBlock) {
				++count;
				y += boxHeight;
			} else {
				++y;
			}
		}
		pairCapacity[static_cast<size_t>(c)] = count;
	}

	// Exact 1D DP over column pairs (c, c+1) so chosen 2-wide strips never overlap horizontally.
	std::array<int32_t, kMaxSortGridWidth + 1> dp {};
	for (int c = 2; c <= gridWidth; ++c) {
		const int32_t skip = dp[static_cast<size_t>(c - 1)];
		const int32_t take = dp[static_cast<size_t>(c - 2)] + pairCapacity[static_cast<size_t>(c - 2)];
		dp[static_cast<size_t>(c)] = std::max(skip, take);
	}
	return dp[static_cast<size_t>(gridWidth)];
}

int32_t CountResidual1x2SlotsAfter2x3(int gridWidth, int gridHeight, const uint8_t *occupiedMask)
{
	if (gridWidth <= 0 || gridHeight < 2)
		return 0;

	auto countCol1x2 = [&](int col, const uint8_t *mask) -> int32_t {
		int32_t count = 0;
		int y = 0;
		while (y + 2 <= gridHeight) {
			if (mask[y * gridWidth + col] == 0 && mask[(y + 1) * gridWidth + col] == 0) {
				++count;
				y += 2;
			} else {
				++y;
			}
		}
		return count;
	};

	std::array<int32_t, kMaxSortGridWidth> col1x2 {};
	for (int c = 0; c < gridWidth; ++c) {
		col1x2[static_cast<size_t>(c)] = countCol1x2(c, occupiedMask);
	}

	std::array<int32_t, kMaxSortGridWidth> pair2x3 {};
	std::array<int32_t, kMaxSortGridWidth> pairRes1x2 {};
	for (int c = 0; c + 1 < gridWidth; ++c) {
		std::array<uint8_t, kMaxGridCells> tmpMask {};
		std::memcpy(tmpMask.data(), occupiedMask, static_cast<size_t>(gridWidth * gridHeight));
		int32_t count = 0;
		int y = 0;
		while (y + 3 <= gridHeight) {
			bool freeBlock = true;
			for (int dy = 0; dy < 3; ++dy) {
				const int rowBase = (y + dy) * gridWidth;
				if (tmpMask[static_cast<size_t>(rowBase + c)] != 0 || tmpMask[static_cast<size_t>(rowBase + c + 1)] != 0) {
					freeBlock = false;
					break;
				}
			}
			if (freeBlock) {
				for (int dy = 0; dy < 3; ++dy) {
					const int rowBase = (y + dy) * gridWidth;
					tmpMask[static_cast<size_t>(rowBase + c)] = 1;
					tmpMask[static_cast<size_t>(rowBase + c + 1)] = 1;
				}
				++count;
				y += 3;
			} else {
				++y;
			}
		}
		pair2x3[static_cast<size_t>(c)] = count;
		pairRes1x2[static_cast<size_t>(c)] = countCol1x2(c, tmpMask.data()) + countCol1x2(c + 1, tmpMask.data());
	}

	// Lexicographic 1D DP: maximize total 2x3 slots first, then residual vertical 1x2 slots.
	std::array<int32_t, kMaxSortGridWidth + 1> dp2x3 {};
	std::array<int32_t, kMaxSortGridWidth + 1> dpRes1x2 {};
	for (int c = 1; c <= gridWidth; ++c) {
		int32_t best2x3 = dp2x3[static_cast<size_t>(c - 1)];
		int32_t bestRes = dpRes1x2[static_cast<size_t>(c - 1)] + col1x2[static_cast<size_t>(c - 1)];
		if (c >= 2) {
			const int32_t take2x3 = dp2x3[static_cast<size_t>(c - 2)] + pair2x3[static_cast<size_t>(c - 2)];
			const int32_t takeRes = dpRes1x2[static_cast<size_t>(c - 2)] + pairRes1x2[static_cast<size_t>(c - 2)];
			if (take2x3 > best2x3 || (take2x3 == best2x3 && takeRes > bestRes)) {
				best2x3 = take2x3;
				bestRes = takeRes;
			}
		}
		dp2x3[static_cast<size_t>(c)] = best2x3;
		dpRes1x2[static_cast<size_t>(c)] = bestRes;
	}
	return dpRes1x2[static_cast<size_t>(gridWidth)];
}

int32_t ComputeLargestEmptyRectArea(int gridWidth, int gridHeight, const uint8_t *occupiedMask)
{
	std::array<int32_t, kMaxSortGridWidth> heights {};
	int32_t bestArea = 0;

	for (int y = 0; y < gridHeight; ++y) {
		const int rowBase = y * gridWidth;
		for (int x = 0; x < gridWidth; ++x) {
			heights[static_cast<size_t>(x)] = (occupiedMask[rowBase + x] == 0)
			    ? (heights[static_cast<size_t>(x)] + 1)
			    : 0;
		}
		// Exact O(W^2) histogram scan (W <= 10 -> at most 55 iterations, zero allocations).
		for (int left = 0; left < gridWidth; ++left) {
			int32_t minH = heights[static_cast<size_t>(left)];
			if (minH == 0)
				continue;
			for (int right = left; right < gridWidth; ++right) {
				const int32_t h = heights[static_cast<size_t>(right)];
				if (h == 0)
					break;
				if (h < minH)
					minH = h;
				const int32_t area = minH * (right - left + 1);
				if (area > bestArea)
					bestArea = area;
			}
		}
	}
	return bestArea;
}

int64_t ComputeVisualCohesionBonus(
    int gridWidth,
    int gridHeight,
    const PackItemInput *items,
    const PackResult &candidate)
{
	if (!candidate.success || candidate.count == 0)
		return 0;

	std::array<int8_t, kMaxGridCells> catGrid {};
	catGrid.fill(-1);

	int64_t leftAnchorPenalty = 0;
	for (uint16_t i = 0; i < candidate.count; ++i) {
		const PackPlacement &p = candidate.placements[i];
		const PackItemInput &item = items[p.sourceIndex];
		const int area = static_cast<int>(p.width) * static_cast<int>(p.height);
		// Prefer larger items and earlier categories toward the left/top so empty space pools cleanly on right/bottom.
		leftAnchorPenalty += static_cast<int64_t>(p.x) * (area + (6 - std::min<int>(item.category, 5)));
		leftAnchorPenalty += static_cast<int64_t>(p.y);
		for (int dy = 0; dy < p.height; ++dy) {
			const int rowBase = (p.y + dy) * gridWidth + p.x;
			for (int dx = 0; dx < p.width; ++dx) {
				catGrid[static_cast<size_t>(rowBase + dx)] = static_cast<int8_t>(item.category);
			}
		}
	}

	int64_t sameCategoryAdjacency = 0;
	for (int y = 0; y < gridHeight; ++y) {
		for (int x = 0; x < gridWidth; ++x) {
			const int8_t c = catGrid[static_cast<size_t>(y * gridWidth + x)];
			if (c < 0)
				continue;
			if (x + 1 < gridWidth && catGrid[static_cast<size_t>(y * gridWidth + x + 1)] == c)
				++sameCategoryAdjacency;
			if (y + 1 < gridHeight && catGrid[static_cast<size_t>((y + 1) * gridWidth + x)] == c)
				++sameCategoryAdjacency;
		}
	}

	// Strictly bounded so visual cohesion NEVER overrides any primary or secondary free-space metric.
	int64_t bonus = sameCategoryAdjacency * 20LL - leftAnchorPenalty;
	return std::clamp<int64_t>(bonus, -4500LL, 4500LL);
}

bool PlacementsLexLess(const PackResult &a, const PackResult &b)
{
	if (a.count != b.count)
		return a.count < b.count;
	for (uint16_t i = 0; i < a.count; ++i) {
		const auto ta = std::tie(a.placements[i].x, a.placements[i].y, a.placements[i].width, a.placements[i].height, a.placements[i].sourceIndex);
		const auto tb = std::tie(b.placements[i].x, b.placements[i].y, b.placements[i].width, b.placements[i].height, b.placements[i].sourceIndex);
		if (ta != tb)
			return ta < tb;
	}
	return false;
}

void CanonicalizePlacementOrder(PackResult &result)
{
	std::sort(result.placements.begin(), result.placements.begin() + result.count,
	    [](const PackPlacement &a, const PackPlacement &b) {
		    return std::tie(a.x, a.y, a.sourceIndex) < std::tie(b.x, b.y, b.sourceIndex);
	    });
}

bool SplitFreeRect(
    const FreeRect &freeRect,
    int px,
    int py,
    int pw,
    int ph,
    std::array<FreeRect, kMaxFreeRects> &outRects,
    int &outCount)
{
	if (px >= freeRect.x + freeRect.w || px + pw <= freeRect.x
	    || py >= freeRect.y + freeRect.h || py + ph <= freeRect.y) {
		return false;
	}

	auto pushRect = [&](int rx, int ry, int rw, int rh) {
		if (rw <= 0 || rh <= 0 || outCount >= kMaxFreeRects)
			return;
		outRects[static_cast<size_t>(outCount++)] = FreeRect {
			static_cast<uint8_t>(rx),
			static_cast<uint8_t>(ry),
			static_cast<uint8_t>(rw),
			static_cast<uint8_t>(rh),
		};
	};

	if (px < freeRect.x + freeRect.w && px + pw > freeRect.x) {
		if (py > freeRect.y && py < freeRect.y + freeRect.h) {
			pushRect(freeRect.x, freeRect.y, freeRect.w, py - freeRect.y);
		}
		if (py + ph < freeRect.y + freeRect.h) {
			pushRect(freeRect.x, py + ph, freeRect.w, freeRect.y + freeRect.h - (py + ph));
		}
	}
	if (py < freeRect.y + freeRect.h && py + ph > freeRect.y) {
		if (px > freeRect.x && px < freeRect.x + freeRect.w) {
			pushRect(freeRect.x, freeRect.y, px - freeRect.x, freeRect.h);
		}
		if (px + pw < freeRect.x + freeRect.w) {
			pushRect(px + pw, freeRect.y, freeRect.x + freeRect.w - (px + pw), freeRect.h);
		}
	}
	return true;
}

bool IsRectContainedIn(const FreeRect &a, const FreeRect &b)
{
	return a.x >= b.x && a.y >= b.y
	    && a.x + a.w <= b.x + b.w
	    && a.y + a.h <= b.y + b.h;
}

void PruneFreeRects(std::array<FreeRect, kMaxFreeRects> &rects, int &count)
{
	for (int i = 0; i < count; ++i) {
		for (int j = i + 1; j < count; ++j) {
			if (IsRectContainedIn(rects[static_cast<size_t>(i)], rects[static_cast<size_t>(j)])) {
				rects[static_cast<size_t>(i)] = rects[static_cast<size_t>(count - 1)];
				--count;
				--i;
				break;
			}
			if (IsRectContainedIn(rects[static_cast<size_t>(j)], rects[static_cast<size_t>(i)])) {
				rects[static_cast<size_t>(j)] = rects[static_cast<size_t>(count - 1)];
				--count;
				--j;
			}
		}
	}
}

int ComputeContactScore(int gridWidth, int gridHeight, const uint8_t *occupied, int x, int y, int w, int h)
{
	int score = 0;
	if (x == 0 || x + w == gridWidth)
		score += h;
	if (y == 0 || y + h == gridHeight)
		score += w;

	for (int dy = 0; dy < h; ++dy) {
		if (x > 0 && occupied[(y + dy) * gridWidth + (x - 1)] != 0)
			++score;
		if (x + w < gridWidth && occupied[(y + dy) * gridWidth + (x + w)] != 0)
			++score;
	}
	for (int dx = 0; dx < w; ++dx) {
		if (y > 0 && occupied[(y - 1) * gridWidth + (x + dx)] != 0)
			++score;
		if (y + h < gridHeight && occupied[(y + h) * gridWidth + (x + dx)] != 0)
			++score;
	}
	return score;
}

PackResult RunMaxRects(
    int gridWidth,
    int gridHeight,
    const PackItemInput *items,
    const uint16_t *order,
    size_t count,
    MaxRectsHeuristic heuristic,
    uint8_t strategyId)
{
	PackResult result {};
	result.winningStrategy = strategyId;

	std::array<FreeRect, kMaxFreeRects> freeRects {};
	int freeCount = 1;
	freeRects[0] = FreeRect { 0, 0, static_cast<uint8_t>(gridWidth), static_cast<uint8_t>(gridHeight) };

	std::array<uint8_t, kMaxGridCells> occupied {};

	for (size_t idx = 0; idx < count; ++idx) {
		const PackItemInput &item = items[order[idx]];
		int bestX = -1;
		int bestY = -1;
		int bestPrimary = std::numeric_limits<int>::max();
		int bestSecondary = std::numeric_limits<int>::max();
		int bestContact = -1;

		for (int i = 0; i < freeCount; ++i) {
			const FreeRect &fr = freeRects[static_cast<size_t>(i)];
			if (fr.w < item.width || fr.h < item.height)
				continue;

			const int candX = fr.x;
			const int candY = fr.y;
			bool better = false;

			switch (heuristic) {
			case MaxRectsHeuristic::BestShortSideFit: {
				const int remW = fr.w - item.width;
				const int remH = fr.h - item.height;
				const int shortSide = std::min(remW, remH);
				const int longSide = std::max(remW, remH);
				if (shortSide < bestPrimary
				    || (shortSide == bestPrimary && longSide < bestSecondary)
				    || (shortSide == bestPrimary && longSide == bestSecondary && (bestX < 0 || candX < bestX || (candX == bestX && candY < bestY)))) {
					bestPrimary = shortSide;
					bestSecondary = longSide;
					better = true;
				}
			} break;
			case MaxRectsHeuristic::LeftMostBottomLeft:
				if (bestX < 0 || candX < bestX || (candX == bestX && candY < bestY)) {
					better = true;
				}
				break;
			case MaxRectsHeuristic::ContactPoint: {
				const int contact = ComputeContactScore(gridWidth, gridHeight, occupied.data(), candX, candY, item.width, item.height);
				if (contact > bestContact
				    || (contact == bestContact && (bestX < 0 || candX < bestX || (candX == bestX && candY < bestY)))) {
					bestContact = contact;
					better = true;
				}
			} break;
			}

			if (better) {
				bestX = candX;
				bestY = candY;
			}
		}

		// Fallback scan if freeRects overflowed kMaxFreeRects (rare on 10x10).
		if (bestX < 0) {
			for (int x = 0; x + item.width <= gridWidth && bestX < 0; ++x) {
				for (int y = 0; y + item.height <= gridHeight; ++y) {
					if (CanPlaceAt(gridWidth, gridHeight, occupied.data(), x, y, item.width, item.height)) {
						bestX = x;
						bestY = y;
						break;
					}
				}
			}
		}

		if (bestX < 0) {
			result.success = false;
			return result;
		}

		MarkOccupied(gridWidth, occupied.data(), bestX, bestY, item.width, item.height, 1);
		result.placements[result.count++] = PackPlacement {
			item.sourceIndex,
			static_cast<uint8_t>(bestX),
			static_cast<uint8_t>(bestY),
			item.width,
			item.height,
		};

		std::array<FreeRect, kMaxFreeRects> nextRects {};
		int nextCount = 0;
		for (int i = 0; i < freeCount; ++i) {
			if (!SplitFreeRect(freeRects[static_cast<size_t>(i)], bestX, bestY, item.width, item.height, nextRects, nextCount)) {
				if (nextCount < kMaxFreeRects) {
					nextRects[static_cast<size_t>(nextCount++)] = freeRects[static_cast<size_t>(i)];
				}
			}
		}
		PruneFreeRects(nextRects, nextCount);
		freeRects = nextRects;
		freeCount = nextCount;
	}

	result.success = (result.count == count);
	return result;
}

PackResult RunExactStripPacker(
    int gridWidth,
    int gridHeight,
    const PackItemInput *items,
    size_t count,
    bool categoryFirstWithinBucket,
    uint8_t strategyId)
{
	PackResult result {};
	result.winningStrategy = strategyId;

	std::array<uint8_t, kMaxGridCells> occupied {};
	std::array<uint8_t, kMaxSortItems> placed {};

	// Bucket standard Diablo footprints cleanly while sorting each bucket deterministically.
	std::array<uint16_t, kMaxSortItems> b2x3 {};
	std::array<uint16_t, kMaxSortItems> b2x2 {};
	std::array<uint16_t, kMaxSortItems> b1x3 {};
	std::array<uint16_t, kMaxSortItems> b1x2 {};
	std::array<uint16_t, kMaxSortItems> b1x1 {};
	size_t n2x3 = 0;
	size_t n2x2 = 0;
	size_t n1x3 = 0;
	size_t n1x2 = 0;
	size_t n1x1 = 0;

	auto sortBucket = [&](std::array<uint16_t, kMaxSortItems> &bucket, size_t n) {
		std::sort(bucket.begin(), bucket.begin() + static_cast<ptrdiff_t>(n), [&](uint16_t ia, uint16_t ib) {
			if (categoryFirstWithinBucket)
				return CanonicalItemLess(items[ia], items[ib]);
			return OrderItemLess(items[ia], items[ib], ItemOrderMode::HeightDesc);
		});
	};

	for (size_t i = 0; i < count; ++i) {
		const auto &it = items[i];
		if (it.width == 2 && it.height == 3)
			b2x3[n2x3++] = static_cast<uint16_t>(i);
		else if (it.width == 2 && it.height == 2)
			b2x2[n2x2++] = static_cast<uint16_t>(i);
		else if (it.width == 1 && it.height == 3)
			b1x3[n1x3++] = static_cast<uint16_t>(i);
		else if (it.width == 1 && it.height == 2)
			b1x2[n1x2++] = static_cast<uint16_t>(i);
		else if (it.width == 1 && it.height == 1)
			b1x1[n1x1++] = static_cast<uint16_t>(i);
	}

	sortBucket(b2x3, n2x3);
	sortBucket(b2x2, n2x2);
	sortBucket(b1x3, n1x3);
	sortBucket(b1x2, n1x2);
	sortBucket(b1x1, n1x1);

	size_t i2x3 = 0;
	size_t i2x2 = 0;
	size_t i1x3 = 0;
	size_t i1x2 = 0;
	size_t i1x1 = 0;

	auto commitPlace = [&](uint16_t idx, int x, int y) -> bool {
		const PackItemInput &it = items[idx];
		if (!CanPlaceAt(gridWidth, gridHeight, occupied.data(), x, y, it.width, it.height))
			return false;
		MarkOccupied(gridWidth, occupied.data(), x, y, it.width, it.height, 1);
		placed[idx] = 1;
		result.placements[result.count++] = PackPlacement {
			it.sourceIndex,
			static_cast<uint8_t>(x),
			static_cast<uint8_t>(y),
			it.width,
			it.height,
		};
		return true;
	};

	if (gridHeight == 4) {
		int col = 0;

		// 1) Exact 2+2 = 4 pairs of 2x2 items -> zero wasted strip!
		while (i2x2 + 1 < n2x2 && col + 2 <= gridWidth) {
			if (!commitPlace(b2x2[i2x2++], col, 0) || !commitPlace(b2x2[i2x2++], col, 2))
				break;
			col += 2;
		}

		// 2) Exact 2x3 + (1x1 + 1x1) = 4 strip -> zero wasted strip!
		while (i2x3 < n2x3 && col + 2 <= gridWidth) {
			if (!commitPlace(b2x3[i2x3++], col, 0))
				break;
			if (i1x1 < n1x1)
				commitPlace(b1x1[i1x1++], col, 3);
			if (i1x1 < n1x1)
				commitPlace(b1x1[i1x1++], col + 1, 3);
			col += 2;
		}

		// 3) Odd leftover 2x2 paired with two 1x2 (2+2=4) or 1x2+1x1+1x1 or 4x 1x1!
		if (i2x2 < n2x2 && col + 2 <= gridWidth) {
			if (commitPlace(b2x2[i2x2++], col, 0)) {
				for (int subCol = 0; subCol < 2; ++subCol) {
					if (i1x2 < n1x2) {
						commitPlace(b1x2[i1x2++], col + subCol, 2);
					} else {
						if (i1x1 < n1x1)
							commitPlace(b1x1[i1x1++], col + subCol, 2);
						if (i1x1 < n1x1)
							commitPlace(b1x1[i1x1++], col + subCol, 3);
					}
				}
				col += 2;
			}
		}

		// 4) Exact 1x3 + 1x1 = 4 single-column strips!
		while (i1x3 < n1x3 && col < gridWidth) {
			if (!commitPlace(b1x3[i1x3++], col, 0))
				break;
			if (i1x1 < n1x1)
				commitPlace(b1x1[i1x1++], col, 3);
			++col;
		}

		// 5) Exact 1x2 + 1x2 = 4 single-column strips!
		while (i1x2 + 1 < n1x2 && col < gridWidth) {
			if (!commitPlace(b1x2[i1x2++], col, 0) || !commitPlace(b1x2[i1x2++], col, 2))
				break;
			++col;
		}

		// 6) Odd leftover 1x2 + 1x1 + 1x1 = 4!
		if (i1x2 < n1x2 && col < gridWidth) {
			if (commitPlace(b1x2[i1x2++], col, 0)) {
				if (i1x1 < n1x1)
					commitPlace(b1x1[i1x1++], col, 2);
				if (i1x1 < n1x1)
					commitPlace(b1x1[i1x1++], col, 3);
				++col;
			}
		}

		// 7) Remaining 1x1 packed vertically in columns left-to-right (4 per column).
		while (i1x1 < n1x1 && col < gridWidth) {
			for (int y = 0; y < gridHeight && i1x1 < n1x1; ++y) {
				if (occupied[static_cast<size_t>(y * gridWidth + col)] == 0) {
					commitPlace(b1x1[i1x1++], col, y);
				}
			}
			++col;
		}
	} else {
		// General height (e.g., 10x10 stash): fill 2-wide strips with exact-fit height combinations (3+3+2+2=10, 3+3+3+1=10, etc.)
		int col = 0;
		while (col + 2 <= gridWidth && (i2x3 < n2x3 || i2x2 < n2x2)) {
			int y = 0;
			while (y < gridHeight) {
				const int rem = gridHeight - y;
				// Exact-fit lookahead for 2-wide items
				if (rem == 4 && i2x2 + 1 < n2x2) {
					commitPlace(b2x2[i2x2++], col, y);
					y += 2;
					continue;
				}
				if (rem == 2 && i2x2 < n2x2) {
					commitPlace(b2x2[i2x2++], col, y);
					y += 2;
					continue;
				}
				if (rem >= 3 && i2x3 < n2x3 && (rem != 4 || i2x2 + 1 >= n2x2)) {
					commitPlace(b2x3[i2x3++], col, y);
					y += 3;
					continue;
				}
				if (rem >= 2 && i2x2 < n2x2) {
					commitPlace(b2x2[i2x2++], col, y);
					y += 2;
					continue;
				}
				// Fill any remaining top-of-column gap in both sub-columns with 1-wide items
				for (int sub = 0; sub < 2; ++sub) {
					int sy = y;
					while (sy < gridHeight) {
						const int srem = gridHeight - sy;
						if (srem == 4 && i1x2 + 1 < n1x2) {
							commitPlace(b1x2[i1x2++], col + sub, sy);
							sy += 2;
						} else if (srem >= 3 && i1x3 < n1x3) {
							commitPlace(b1x3[i1x3++], col + sub, sy);
							sy += 3;
						} else if (srem >= 2 && i1x2 < n1x2) {
							commitPlace(b1x2[i1x2++], col + sub, sy);
							sy += 2;
						} else if (i1x1 < n1x1) {
							commitPlace(b1x1[i1x1++], col + sub, sy);
							sy += 1;
						} else {
							break;
						}
					}
				}
				break;
			}
			col += 2;
		}
		while (col < gridWidth && (i1x3 < n1x3 || i1x2 < n1x2 || i1x1 < n1x1)) {
			int y = 0;
			while (y < gridHeight) {
				const int rem = gridHeight - y;
				if (rem == 4 && i1x2 + 1 < n1x2) {
					commitPlace(b1x2[i1x2++], col, y);
					y += 2;
				} else if (rem >= 3 && i1x3 < n1x3) {
					commitPlace(b1x3[i1x3++], col, y);
					y += 3;
				} else if (rem >= 2 && i1x2 < n1x2) {
					commitPlace(b1x2[i1x2++], col, y);
					y += 2;
				} else if (i1x1 < n1x1) {
					commitPlace(b1x1[i1x1++], col, y);
					y += 1;
				} else {
					break;
				}
			}
			++col;
		}
	}

	// Place any unplaced items (including any non-standard footprint or overflow into leftover holes)
	// via column-major first-fit.
	std::array<uint16_t, kMaxSortItems> leftovers {};
	size_t leftoverCount = 0;
	for (size_t i = 0; i < count; ++i) {
		if (!placed[i])
			leftovers[leftoverCount++] = static_cast<uint16_t>(i);
	}
	std::sort(leftovers.begin(), leftovers.begin() + static_cast<ptrdiff_t>(leftoverCount), [&](uint16_t ia, uint16_t ib) {
		return OrderItemLess(items[ia], items[ib], ItemOrderMode::AreaDesc);
	});

	for (size_t k = 0; k < leftoverCount; ++k) {
		const uint16_t idx = leftovers[k];
		const PackItemInput &it = items[idx];
		bool ok = false;
		for (int x = 0; x + it.width <= gridWidth && !ok; ++x) {
			for (int y = 0; y + it.height <= gridHeight; ++y) {
				if (commitPlace(idx, x, y)) {
					ok = true;
					break;
				}
			}
		}
		if (!ok) {
			result.success = false;
			return result;
		}
	}

	result.success = (result.count == count);
	return result;
}

PackResult RunShelfPacker(
    int gridWidth,
    int gridHeight,
    const PackItemInput *items,
    size_t count,
    bool columnMajor,
    uint8_t strategyId)
{
	PackResult result {};
	result.winningStrategy = strategyId;

	std::array<uint8_t, kMaxGridCells> occupied {};
	std::array<uint8_t, kMaxSortItems> placed {};

	std::array<uint16_t, kMaxSortItems> order {};
	for (size_t i = 0; i < count; ++i)
		order[i] = static_cast<uint16_t>(i);
	std::sort(order.begin(), order.begin() + static_cast<ptrdiff_t>(count), [&](uint16_t a, uint16_t b) {
		return OrderItemLess(items[a], items[b], columnMajor ? ItemOrderMode::WidthDesc : ItemOrderMode::HeightDesc);
	});

	size_t placedCount = 0;
	if (columnMajor) {
		for (int x = 0; x < gridWidth && placedCount < count; ++x) {
			for (int y = 0; y < gridHeight && placedCount < count; ++y) {
				if (occupied[static_cast<size_t>(y * gridWidth + x)] != 0)
					continue;
				int maxH = 0;
				while (y + maxH < gridHeight && occupied[static_cast<size_t>((y + maxH) * gridWidth + x)] == 0)
					++maxH;

				int bestIdx = -1;
				int bestRank = std::numeric_limits<int>::max();
				for (size_t k = 0; k < count; ++k) {
					const uint16_t idx = order[k];
					if (placed[idx])
						continue;
					const PackItemInput &it = items[idx];
					if (it.height > maxH)
						continue;
					if (!CanPlaceAt(gridWidth, gridHeight, occupied.data(), x, y, it.width, it.height))
						continue;
					const int remH = maxH - it.height;
					// Prefer exact vertical fit (remH == 0), then widest item, then tallest item.
					const int rank = (remH == 0 ? 0 : 100 + remH * 10) - static_cast<int>(it.width) * 5 - static_cast<int>(it.height) * 2;
					if (rank < bestRank) {
						bestRank = rank;
						bestIdx = static_cast<int>(idx);
					}
				}
				if (bestIdx >= 0) {
					const PackItemInput &it = items[bestIdx];
					MarkOccupied(gridWidth, occupied.data(), x, y, it.width, it.height, 1);
					placed[static_cast<size_t>(bestIdx)] = 1;
					result.placements[result.count++] = PackPlacement {
						it.sourceIndex,
						static_cast<uint8_t>(x),
						static_cast<uint8_t>(y),
						it.width,
						it.height,
					};
					++placedCount;
				}
			}
		}
	} else {
		for (int y = 0; y < gridHeight && placedCount < count; ++y) {
			for (int x = 0; x < gridWidth && placedCount < count; ++x) {
				if (occupied[static_cast<size_t>(y * gridWidth + x)] != 0)
					continue;
				int maxW = 0;
				while (x + maxW < gridWidth && occupied[static_cast<size_t>(y * gridWidth + (x + maxW))] == 0)
					++maxW;

				int bestIdx = -1;
				int bestRank = std::numeric_limits<int>::max();
				for (size_t k = 0; k < count; ++k) {
					const uint16_t idx = order[k];
					if (placed[idx])
						continue;
					const PackItemInput &it = items[idx];
					if (it.width > maxW)
						continue;
					if (!CanPlaceAt(gridWidth, gridHeight, occupied.data(), x, y, it.width, it.height))
						continue;
					const int remW = maxW - it.width;
					const int rank = (remW == 0 ? 0 : 100 + remW * 10) - static_cast<int>(it.height) * 5 - static_cast<int>(it.width) * 2;
					if (rank < bestRank) {
						bestRank = rank;
						bestIdx = static_cast<int>(idx);
					}
				}
				if (bestIdx >= 0) {
					const PackItemInput &it = items[bestIdx];
					MarkOccupied(gridWidth, occupied.data(), x, y, it.width, it.height, 1);
					placed[static_cast<size_t>(bestIdx)] = 1;
					result.placements[result.count++] = PackPlacement {
						it.sourceIndex,
						static_cast<uint8_t>(x),
						static_cast<uint8_t>(y),
						it.width,
						it.height,
					};
					++placedCount;
				}
			}
		}
	}

	result.success = (placedCount == count);
	return result;
}

PackResult RunLeftWallSkyline(
    int gridWidth,
    int gridHeight,
    const PackItemInput *items,
    const uint16_t *order,
    size_t count,
    uint8_t strategyId)
{
	PackResult result {};
	result.winningStrategy = strategyId;

	std::array<uint8_t, kMaxGridCells> occupied {};
	std::array<int, kMaxSortGridHeight> rowFrontier {};

	for (size_t idx = 0; idx < count; ++idx) {
		const PackItemInput &item = items[order[idx]];
		int bestX = -1;
		int bestY = -1;
		int bestRightEdge = std::numeric_limits<int>::max();
		int bestWaste = std::numeric_limits<int>::max();

		for (int y = 0; y + item.height <= gridHeight; ++y) {
			int startX = 0;
			for (int dy = 0; dy < item.height; ++dy) {
				startX = std::max(startX, rowFrontier[static_cast<size_t>(y + dy)]);
			}
			// Try to tuck left of frontier if a pocket exists, otherwise place at frontier.
			int candX = startX;
			for (int tryX = 0; tryX <= startX && tryX + item.width <= gridWidth; ++tryX) {
				if (CanPlaceAt(gridWidth, gridHeight, occupied.data(), tryX, y, item.width, item.height)) {
					candX = tryX;
					break;
				}
			}
			if (candX + item.width > gridWidth || !CanPlaceAt(gridWidth, gridHeight, occupied.data(), candX, y, item.width, item.height))
				continue;

			int waste = 0;
			for (int dy = 0; dy < item.height; ++dy) {
				const int gap = candX - rowFrontier[static_cast<size_t>(y + dy)];
				if (gap > 0)
					waste += gap;
			}
			const int rightEdge = candX + item.width;
			if (rightEdge < bestRightEdge
			    || (rightEdge == bestRightEdge && waste < bestWaste)
			    || (rightEdge == bestRightEdge && waste == bestWaste && (bestY < 0 || y < bestY))) {
				bestRightEdge = rightEdge;
				bestWaste = waste;
				bestX = candX;
				bestY = y;
			}
		}

		if (bestX < 0) {
			result.success = false;
			return result;
		}

		MarkOccupied(gridWidth, occupied.data(), bestX, bestY, item.width, item.height, 1);
		for (int dy = 0; dy < item.height; ++dy) {
			rowFrontier[static_cast<size_t>(bestY + dy)] = std::max(rowFrontier[static_cast<size_t>(bestY + dy)], bestX + item.width);
		}
		result.placements[result.count++] = PackPlacement {
			item.sourceIndex,
			static_cast<uint8_t>(bestX),
			static_cast<uint8_t>(bestY),
			item.width,
			item.height,
		};
	}

	result.success = (result.count == count);
	return result;
}

bool BacktrackPackDfs(
    int gridWidth,
    int gridHeight,
    const PackItemInput *items,
    const uint16_t *order,
    size_t count,
    size_t depth,
    uint8_t *occupied,
    PackResult &result,
    int &nodesRemaining)
{
	if (depth == count)
		return true;
	if (nodesRemaining <= 0)
		return false;
	--nodesRemaining;

	const PackItemInput &item = items[order[depth]];
	// Symmetry breaking: if previous item has identical dimensions, start search at or after its position.
	int minCell = 0;
	if (depth > 0) {
		const PackItemInput &prev = items[order[depth - 1]];
		if (prev.width == item.width && prev.height == item.height) {
			const PackPlacement &prevPlace = result.placements[depth - 1];
			minCell = static_cast<int>(prevPlace.x) * gridHeight + static_cast<int>(prevPlace.y);
		}
	}

	for (int x = 0; x + item.width <= gridWidth; ++x) {
		for (int y = 0; y + item.height <= gridHeight; ++y) {
			if (x * gridHeight + y < minCell)
				continue;
			if (!CanPlaceAt(gridWidth, gridHeight, occupied, x, y, item.width, item.height))
				continue;
			MarkOccupied(gridWidth, occupied, x, y, item.width, item.height, 1);
			result.placements[depth] = PackPlacement {
				item.sourceIndex,
				static_cast<uint8_t>(x),
				static_cast<uint8_t>(y),
				item.width,
				item.height,
			};
			if (BacktrackPackDfs(gridWidth, gridHeight, items, order, count, depth + 1, occupied, result, nodesRemaining))
				return true;
			MarkOccupied(gridWidth, occupied, x, y, item.width, item.height, 0);
		}
	}
	return false;
}

PackResult RunBoundedBacktrackFallback(
    int gridWidth,
    int gridHeight,
    const PackItemInput *items,
    size_t count,
    uint8_t strategyId)
{
	PackResult result {};
	result.winningStrategy = strategyId;

	std::array<uint16_t, kMaxSortItems> order {};
	for (size_t i = 0; i < count; ++i)
		order[i] = static_cast<uint16_t>(i);
	std::sort(order.begin(), order.begin() + static_cast<ptrdiff_t>(count), [&](uint16_t a, uint16_t b) {
		return OrderItemLess(items[a], items[b], ItemOrderMode::AreaDesc);
	});

	std::array<uint8_t, kMaxGridCells> occupied {};
	int budget = kMaxBacktrackNodes;
	if (BacktrackPackDfs(gridWidth, gridHeight, items, order.data(), count, 0, occupied.data(), result, budget)) {
		result.count = static_cast<uint16_t>(count);
		result.success = true;
	}
	return result;
}

void BuildOccupiedMask(int gridWidth, const PackResult &result, uint8_t *occupiedMask)
{
	for (uint16_t i = 0; i < result.count; ++i) {
		const PackPlacement &p = result.placements[i];
		MarkOccupied(gridWidth, occupiedMask, p.x, p.y, p.width, p.height, 1);
	}
}

uint16_t ComputeItemSubKey(const Item &item)
{
	const uint16_t idxPart = static_cast<uint16_t>(static_cast<uint16_t>(item.IDidx) & 0x03FFU);
	const uint16_t qualPart = static_cast<uint16_t>((static_cast<uint16_t>(item._iMagical) & 0x03U) << 10U);
	const uint16_t miscPart = static_cast<uint16_t>((static_cast<uint16_t>(item._iMiscId) & 0x0FU) << 12U);
	return static_cast<uint16_t>(idxPart | qualPart | miscPart);
}

uint32_t ComputeItemTieKey(const Item &item)
{
	uint32_t h = 2166136261U;
	auto mix = [&](uint32_t v) {
		h ^= v;
		h *= 16777619U;
	};
	mix(static_cast<uint32_t>(item.IDidx));
	mix(static_cast<uint32_t>(item._iCreateInfo));
	mix(static_cast<uint32_t>(item._iSeed));
	mix(static_cast<uint32_t>(item._itype));
	mix(static_cast<uint32_t>(item._iMiscId));
	mix(static_cast<uint32_t>(item._iSpell));
	mix(static_cast<uint32_t>(item._iMagical));
	mix(static_cast<uint32_t>(item._ivalue));
	mix(static_cast<uint32_t>(item._iDurability));
	mix(static_cast<uint32_t>(item._iCharges));
	return h;
}

bool SameItemIdentity(const Item &a, const Item &b)
{
	return a._itype == b._itype
	    && a.IDidx == b.IDidx
	    && a._iSeed == b._iSeed
	    && a._iCreateInfo == b._iCreateInfo
	    && a._ivalue == b._ivalue
	    && a._iMiscId == b._iMiscId
	    && a._iSpell == b._iSpell
	    && a._iMagical == b._iMagical
	    && a._iDurability == b._iDurability
	    && a._iMaxDur == b._iMaxDur
	    && a._iCharges == b._iCharges
	    && a._iMaxCharges == b._iMaxCharges
	    && a._iCurs == b._iCurs;
}

bool ConsolidateGoldInWorkingList(std::vector<Item> &items, int goldCap)
{
	if (goldCap <= 0)
		return false;

	std::vector<size_t> goldIndices;
	int64_t totalGoldBefore = 0;
	for (size_t i = 0; i < items.size(); ++i) {
		if (items[i]._itype == ItemType::Gold && items[i]._ivalue > 0 && items[i]._ivalue <= goldCap) {
			goldIndices.push_back(i);
			totalGoldBefore += items[i]._ivalue;
		}
	}

	if (goldIndices.size() < 2)
		return true;

	size_t partialCount = 0;
	for (size_t idx : goldIndices) {
		if (items[idx]._ivalue < goldCap)
			++partialCount;
	}
	if (partialCount < 2)
		return true;

	std::sort(goldIndices.begin(), goldIndices.end(), [&](size_t a, size_t b) {
		if (items[a]._ivalue != items[b]._ivalue)
			return items[a]._ivalue > items[b]._ivalue;
		return ComputeItemTieKey(items[a]) < ComputeItemTieKey(items[b]);
	});

	int64_t remaining = totalGoldBefore;
	std::vector<uint8_t> removeMask(items.size(), 0);
	for (size_t idx : goldIndices) {
		if (remaining > 0) {
			const int take = static_cast<int>(std::min<int64_t>(goldCap, remaining));
			items[idx]._ivalue = take;
			SetPlrHandGoldCurs(items[idx]);
			remaining -= take;
		} else {
			removeMask[idx] = 1;
		}
	}

	if (remaining != 0)
		return false;

	std::vector<Item> compacted;
	compacted.reserve(items.size());
	int64_t totalGoldAfter = 0;
	for (size_t i = 0; i < items.size(); ++i) {
		if (removeMask[i] != 0)
			continue;
		if (items[i]._itype == ItemType::Gold && items[i]._ivalue > 0 && items[i]._ivalue <= goldCap)
			totalGoldAfter += items[i]._ivalue;
		compacted.push_back(items[i]);
	}

	if (totalGoldAfter != totalGoldBefore)
		return false;

	items = std::move(compacted);
	return true;
}

void DrawBoxFrame(const Surface &out, Rectangle rect, uint8_t color)
{
	if (rect.size.width < 2 || rect.size.height < 2)
		return;
	const int x = rect.position.x;
	const int y = rect.position.y;
	const int w = rect.size.width;
	const int h = rect.size.height;

	DrawHorizontalLine(out, { x, y }, w, color);
	DrawHorizontalLine(out, { x, y + h - 1 }, w, color);
	DrawVerticalLine(out, { x, y }, h, color);
	DrawVerticalLine(out, { x + w - 1, y }, h, color);
}

} // namespace

GridFreeSpaceMetrics EvaluateGridFreeSpace(int gridWidth, int gridHeight, const uint8_t *occupiedMask)
{
	GridFreeSpaceMetrics m {};
	if (occupiedMask == nullptr || gridWidth <= 0 || gridHeight <= 0
	    || gridWidth > kMaxSortGridWidth || gridHeight > kMaxSortGridHeight) {
		return m;
	}

	for (int y = 0; y < gridHeight; ++y) {
		bool rowEmpty = true;
		for (int x = 0; x < gridWidth; ++x) {
			const uint8_t cell = occupiedMask[y * gridWidth + x];
			if (cell != 0) {
				rowEmpty = false;
				continue;
			}
			++m.freeCells;
			int emptyNeighbors = 0;
			if (x + 1 < gridWidth && occupiedMask[y * gridWidth + (x + 1)] == 0) {
				++m.emptyAdjacencyEdges;
				++emptyNeighbors;
			}
			if (x > 0 && occupiedMask[y * gridWidth + (x - 1)] == 0) {
				++emptyNeighbors;
			}
			if (y + 1 < gridHeight && occupiedMask[(y + 1) * gridWidth + x] == 0) {
				++m.emptyAdjacencyEdges;
				++emptyNeighbors;
			}
			if (y > 0 && occupiedMask[(y - 1) * gridWidth + x] == 0) {
				++emptyNeighbors;
			}
			if (emptyNeighbors == 0) {
				++m.isolated1x1Holes;
			}
		}
		if (rowEmpty)
			++m.fullEmptyRows;
	}

	for (int x = 0; x < gridWidth; ++x) {
		bool colEmpty = true;
		for (int y = 0; y < gridHeight; ++y) {
			if (occupiedMask[y * gridWidth + x] != 0) {
				colEmpty = false;
				break;
			}
		}
		if (colEmpty)
			++m.fullEmptyColumns;
	}

	for (int x = gridWidth - 1; x >= 0; --x) {
		bool colEmpty = true;
		for (int y = 0; y < gridHeight; ++y) {
			if (occupiedMask[y * gridWidth + x] != 0) {
				colEmpty = false;
				break;
			}
		}
		if (colEmpty)
			++m.rightOpenColumns;
		else
			break;
	}

	for (int y = gridHeight - 1; y >= 0; --y) {
		bool rowEmpty = true;
		for (int x = 0; x < gridWidth; ++x) {
			if (occupiedMask[y * gridWidth + x] != 0) {
				rowEmpty = false;
				break;
			}
		}
		if (rowEmpty)
			++m.bottomOpenRows;
		else
			break;
	}

	m.free2x3Slots = CountNonOverlapping2xHFreeSlots(gridWidth, gridHeight, occupiedMask, 3);
	m.free2x2Slots = CountNonOverlapping2xHFreeSlots(gridWidth, gridHeight, occupiedMask, 2);
	m.largestEmptyRectArea = ComputeLargestEmptyRectArea(gridWidth, gridHeight, occupiedMask);
	const int32_t residual1x2After2x3 = CountResidual1x2SlotsAfter2x3(gridWidth, gridHeight, occupiedMask);

	// Pure integer lexicographic-weighted composite score:
	// Primary: 2x3 free slots, residual vertical 1x2 slots after reserving 2x3, largest contiguous empty rectangle, full empty columns (and rows on tall grids)
	// Secondary: 2x2 free slots, empty-cell adjacency compactness, zero isolated 1x1 holes
	// Tertiary: contiguous open columns on right / open rows on bottom
	int64_t score = 0;
	score += static_cast<int64_t>(m.free2x3Slots) * 100000000LL;
	score += static_cast<int64_t>(residual1x2After2x3) * 25000000LL;
	score += static_cast<int64_t>(m.largestEmptyRectArea) * 2000000LL;
	score += static_cast<int64_t>(m.fullEmptyColumns) * 1500000LL;
	if (gridHeight >= 6) {
		score += static_cast<int64_t>(m.fullEmptyRows) * 1500000LL;
	}
	score += static_cast<int64_t>(m.free2x2Slots) * 500000LL;
	score += static_cast<int64_t>(m.emptyAdjacencyEdges) * 10000LL;
	score -= static_cast<int64_t>(m.isolated1x1Holes) * 200000LL;
	score += static_cast<int64_t>(m.rightOpenColumns) * 5000LL;
	score += static_cast<int64_t>(m.bottomOpenRows) * 2000LL;
	m.compositeScore = score;
	return m;
}

bool VerifyPackResult(int gridWidth, int gridHeight, const PackItemInput *items, size_t count, const PackResult &result)
{
	if (!result.success)
		return false;
	if (gridWidth <= 0 || gridHeight <= 0 || gridWidth > kMaxSortGridWidth || gridHeight > kMaxSortGridHeight)
		return false;
	if (count > kMaxSortItems || result.count != count)
		return false;
	if (count == 0)
		return true;
	if (items == nullptr)
		return false;

	std::array<uint8_t, kMaxSortItems> seen {};
	std::array<uint8_t, kMaxGridCells> occupied {};

	for (uint16_t i = 0; i < result.count; ++i) {
		const PackPlacement &p = result.placements[i];
		if (p.sourceIndex >= count)
			return false;
		if (seen[p.sourceIndex] != 0)
			return false;
		seen[p.sourceIndex] = 1;

		const PackItemInput &expected = items[p.sourceIndex];
		if (p.width != expected.width || p.height != expected.height)
			return false;
		if (!CanPlaceAt(gridWidth, gridHeight, occupied.data(), p.x, p.y, p.width, p.height))
			return false;
		MarkOccupied(gridWidth, occupied.data(), p.x, p.y, p.width, p.height, 1);
	}

	for (size_t i = 0; i < count; ++i) {
		if (seen[i] == 0)
			return false;
	}
	return true;
}

PackResult SolveNaiveFirstFit(int gridWidth, int gridHeight, const PackItemInput *items, size_t count)
{
	PackResult result {};
	if (gridWidth <= 0 || gridHeight <= 0 || gridWidth > kMaxSortGridWidth || gridHeight > kMaxSortGridHeight)
		return result;
	if (count > kMaxSortItems)
		return result;
	if (count == 0) {
		result.success = true;
		std::array<uint8_t, kMaxGridCells> emptyMask {};
		result.metrics = EvaluateGridFreeSpace(gridWidth, gridHeight, emptyMask.data());
		return result;
	}
	if (items == nullptr)
		return result;

	std::array<uint8_t, kMaxGridCells> occupied {};
	for (size_t i = 0; i < count; ++i) {
		const PackItemInput &it = items[i];
		if (it.width == 0 || it.height == 0 || it.width > gridWidth || it.height > gridHeight)
			return result;
		bool placed = false;
		for (int y = 0; y + it.height <= gridHeight && !placed; ++y) {
			for (int x = 0; x + it.width <= gridWidth; ++x) {
				if (CanPlaceAt(gridWidth, gridHeight, occupied.data(), x, y, it.width, it.height)) {
					MarkOccupied(gridWidth, occupied.data(), x, y, it.width, it.height, 1);
					result.placements[result.count++] = PackPlacement {
						it.sourceIndex,
						static_cast<uint8_t>(x),
						static_cast<uint8_t>(y),
						it.width,
						it.height,
					};
					placed = true;
					break;
				}
			}
		}
		if (!placed)
			return result;
	}

	result.success = true;
	if (!VerifyPackResult(gridWidth, gridHeight, items, count, result)) {
		result.success = false;
		return result;
	}
	result.metrics = EvaluateGridFreeSpace(gridWidth, gridHeight, occupied.data());
	return result;
}

PackResult SolveSmartPacking(int gridWidth, int gridHeight, const PackItemInput *items, size_t count)
{
	PackResult best {};
	if (gridWidth <= 0 || gridHeight <= 0 || gridWidth > kMaxSortGridWidth || gridHeight > kMaxSortGridHeight)
		return best;
	if (count > kMaxSortItems)
		return best;
	if (count == 0) {
		best.success = true;
		std::array<uint8_t, kMaxGridCells> emptyMask {};
		best.metrics = EvaluateGridFreeSpace(gridWidth, gridHeight, emptyMask.data());
		return best;
	}
	if (items == nullptr)
		return best;

	int totalArea = 0;
	std::array<PackItemInput, kMaxSortItems> canonical {};
	for (size_t i = 0; i < count; ++i) {
		const PackItemInput &in = items[i];
		if (in.width == 0 || in.height == 0 || in.width > gridWidth || in.height > gridHeight)
			return best;
		totalArea += static_cast<int>(in.width) * static_cast<int>(in.height);
		canonical[i] = in;
		canonical[i].sourceIndex = static_cast<uint16_t>(i);
	}
	if (totalArea > gridWidth * gridHeight)
		return best;

	// Precompute canonical index orderings (independent of input permutation except identical-item fallback).
	std::array<std::array<uint16_t, kMaxSortItems>, 4> orders {};
	for (int m = 0; m < 4; ++m) {
		for (size_t i = 0; i < count; ++i)
			orders[static_cast<size_t>(m)][i] = static_cast<uint16_t>(i);
		const auto mode = static_cast<ItemOrderMode>(m);
		std::sort(orders[static_cast<size_t>(m)].begin(),
		    orders[static_cast<size_t>(m)].begin() + static_cast<ptrdiff_t>(count),
		    [&](uint16_t a, uint16_t b) {
			    return OrderItemLess(canonical[a], canonical[b], mode);
		    });
	}

	int64_t bestTotalScore = std::numeric_limits<int64_t>::min();

	auto considerCandidate = [&](PackResult candidate) {
		if (!VerifyPackResult(gridWidth, gridHeight, canonical.data(), count, candidate))
			return;
		CanonicalizePlacementOrder(candidate);
		std::array<uint8_t, kMaxGridCells> mask {};
		BuildOccupiedMask(gridWidth, candidate, mask.data());
		candidate.metrics = EvaluateGridFreeSpace(gridWidth, gridHeight, mask.data());
		const int64_t totalScore = candidate.metrics.compositeScore + ComputeVisualCohesionBonus(gridWidth, gridHeight, canonical.data(), candidate);

		if (!best.success
		    || totalScore > bestTotalScore
		    || (totalScore == bestTotalScore && PlacementsLexLess(candidate, best))) {
			best = candidate;
			bestTotalScore = totalScore;
		}
	};

	// Strategy 0 & 1: Exact-height column strip packer (2+2=4, 3+1=4, etc.)
	considerCandidate(RunExactStripPacker(gridWidth, gridHeight, canonical.data(), count, false, 0));
	considerCandidate(RunExactStripPacker(gridWidth, gridHeight, canonical.data(), count, true, 1));

	// Strategy 2 & 3: Column-major and Row-major best-remainder shelf packers
	considerCandidate(RunShelfPacker(gridWidth, gridHeight, canonical.data(), count, true, 2));
	considerCandidate(RunShelfPacker(gridWidth, gridHeight, canonical.data(), count, false, 3));

	// Strategies 4..7: MaxRects Best Short Side Fit across all 4 orderings
	for (int m = 0; m < 4; ++m) {
		considerCandidate(RunMaxRects(gridWidth, gridHeight, canonical.data(), orders[static_cast<size_t>(m)].data(), count,
		    MaxRectsHeuristic::BestShortSideFit, static_cast<uint8_t>(4 + m)));
	}

	// Strategies 8..10: MaxRects Left-Most Bottom-Left across Height/Width/Area orderings
	for (int m = 0; m < 3; ++m) {
		considerCandidate(RunMaxRects(gridWidth, gridHeight, canonical.data(), orders[static_cast<size_t>(m)].data(), count,
		    MaxRectsHeuristic::LeftMostBottomLeft, static_cast<uint8_t>(8 + m)));
	}

	// Strategies 11..12: MaxRects Contact-Point across Height/Area orderings
	considerCandidate(RunMaxRects(gridWidth, gridHeight, canonical.data(), orders[0].data(), count, MaxRectsHeuristic::ContactPoint, 11));
	considerCandidate(RunMaxRects(gridWidth, gridHeight, canonical.data(), orders[2].data(), count, MaxRectsHeuristic::ContactPoint, 12));

	// Strategy 13: Left-Wall Skyline packer
	considerCandidate(RunLeftWallSkyline(gridWidth, gridHeight, canonical.data(), orders[0].data(), count, 13));

	// Strategy 14: Bounded exact-fit backtracking fallback if every fast heuristic failed on a near-100% full grid
	if (!best.success) {
		considerCandidate(RunBoundedBacktrackFallback(gridWidth, gridHeight, canonical.data(), count, 14));
	}

	if (!best.success)
		return best;

	// Strategy 15 (Post-pass on 4-tall inventory): tuck rightmost 1x1 items into the 1-tall
	// bottom strip under free 2x3 slots (rows 0..2) when doing so unlocks extra vertical 1x2+ slots.
	if (gridHeight == 4 && best.metrics.free2x3Slots > 0) {
		std::array<uint8_t, kMaxGridCells> occ {};
		for (uint16_t i = 0; i < best.count; ++i) {
			const PackPlacement &p = best.placements[i];
			MarkOccupied(gridWidth, occ.data(), p.x, p.y, p.width, p.height, 1);
		}
		std::vector<std::pair<uint8_t, uint8_t>> tuckCells;
		std::array<uint8_t, kMaxSortGridWidth> colReserved {};
		for (int c = gridWidth - 2; c >= 0; --c) {
			if (colReserved[static_cast<size_t>(c)] != 0 || colReserved[static_cast<size_t>(c + 1)] != 0)
				continue;
			bool top2x3Free = true;
			for (int dy = 0; dy < 3; ++dy) {
				if (occ[static_cast<size_t>(dy * gridWidth + c)] != 0 || occ[static_cast<size_t>(dy * gridWidth + c + 1)] != 0) {
					top2x3Free = false;
					break;
				}
			}
			if (top2x3Free) {
				colReserved[static_cast<size_t>(c)] = 1;
				colReserved[static_cast<size_t>(c + 1)] = 1;
				if (occ[static_cast<size_t>(3 * gridWidth + c)] == 0)
					tuckCells.emplace_back(static_cast<uint8_t>(c), static_cast<uint8_t>(3));
				if (occ[static_cast<size_t>(3 * gridWidth + c + 1)] == 0)
					tuckCells.emplace_back(static_cast<uint8_t>(c + 1), static_cast<uint8_t>(3));
			}
		}
		if (!tuckCells.empty()) {
			std::vector<uint16_t> movable1x1;
			for (uint16_t i = 0; i < best.count; ++i) {
				const PackPlacement &p = best.placements[i];
				if (p.width == 1 && p.height == 1 && colReserved[p.x] == 0)
					movable1x1.push_back(i);
			}
			std::sort(movable1x1.begin(), movable1x1.end(), [&](uint16_t a, uint16_t b) {
				if (best.placements[a].x != best.placements[b].x)
					return best.placements[a].x > best.placements[b].x;
				return best.placements[a].y < best.placements[b].y;
			});
			const PackResult base = best;
			const size_t maxTuck = std::min(tuckCells.size(), movable1x1.size());
			for (size_t k = 1; k <= maxTuck; ++k) {
				PackResult cand = base;
				for (size_t j = 0; j < k; ++j) {
					cand.placements[movable1x1[j]].x = tuckCells[j].first;
					cand.placements[movable1x1[j]].y = tuckCells[j].second;
				}
				considerCandidate(cand);
			}
		}
	}

	// Map canonical sourceIndex back to caller's original sourceIndex.
	for (uint16_t i = 0; i < best.count; ++i) {
		best.placements[i].sourceIndex = items[best.placements[i].sourceIndex].sourceIndex;
	}
	return best;
}

SmartSortCategory ClassifySortCategory(const Item &item)
{
	if (item._itype == ItemType::Gold)
		return SmartSortCategory::Gold;

	if (item._itype == ItemType::Ring || item._itype == ItemType::Amulet)
		return SmartSortCategory::Jewelry;

	if (item._itype == ItemType::Misc) {
		switch (item._iMiscId) {
		case IMISC_HEAL:
		case IMISC_FULLHEAL:
		case IMISC_MANA:
		case IMISC_FULLMANA:
		case IMISC_REJUV:
		case IMISC_FULLREJUV:
		case IMISC_ELIXSTR:
		case IMISC_ELIXMAG:
		case IMISC_ELIXDEX:
		case IMISC_ELIXVIT:
		case IMISC_SPECELIX:
			return SmartSortCategory::Potions;
		case IMISC_BOOK:
		case IMISC_SCROLL:
		case IMISC_SCROLLT:
		case IMISC_RUNEF:
		case IMISC_RUNEL:
		case IMISC_RUNES:
			return SmartSortCategory::BooksAndScrolls;
		default:
			return SmartSortCategory::QuestAndSpecial;
		}
	}

	return SmartSortCategory::Equipment;
}

bool CanSortInventory(const Player &player)
{
	if (player._pmode == PM_DEATH || player._pHitPoints <= 0)
		return false;
	if (!player.HoldItem.isEmpty())
		return false;
	if (&player == MyPlayer) {
		if (IsInspectingPlayer())
			return false;
		if (IsRealmTradeOpen || dropGoldFlag || IsWithdrawGoldOpen)
			return false;
		if (IsClosedRealmItemRpcLocked() || IsClosedRealmStashTransferInProgress())
			return false;
		if (gbIsClosedRealm && GetRealmClient().HasInGameDisconnectPending())
			return false;
		if (IsHoldItemFromStash() || HasCommittedStashSnapshot())
			return false;
	}
	return true;
}

bool SortPlayerInventory(Player &player, bool consolidateGold)
{
	if (!CanSortInventory(player))
		return false;

	const int numInv = std::clamp<int>(player._pNumInv, 0, InventoryGridCells);
	if (numInv <= 0)
		return true;

	std::vector<Item> workingItems;
	workingItems.reserve(static_cast<size_t>(numInv));

	int64_t totalGoldBefore = 0;
	int nonGoldCountBefore = 0;
	for (int i = 0; i < numInv; ++i) {
		const Item &item = player.InvList[i];
		if (item.isEmpty())
			continue;
		if (item._itype == ItemType::Gold) {
			totalGoldBefore += item._ivalue;
		} else {
			++nonGoldCountBefore;
		}
		workingItems.push_back(item);
	}

	if (workingItems.empty())
		return true;

	if (consolidateGold) {
		const int goldCap = gbIsClosedRealm ? GOLD_MAX_LIMIT : std::clamp<int>(MaxGold, 1, GOLD_MAX_LIMIT * 2);
		if (!ConsolidateGoldInWorkingList(workingItems, goldCap))
			return false;
	}

	if (workingItems.size() > static_cast<size_t>(InventoryGridCells))
		return false;

	int64_t totalGoldCheck = 0;
	int nonGoldCountCheck = 0;
	std::array<PackItemInput, InventoryGridCells> inputs {};
	for (size_t i = 0; i < workingItems.size(); ++i) {
		const Item &item = workingItems[i];
		if (item._itype == ItemType::Gold)
			totalGoldCheck += item._ivalue;
		else
			++nonGoldCountCheck;

		const Size sz = GetInventorySize(item);
		if (sz.width <= 0 || sz.height <= 0 || sz.width > InventorySizeInSlots.width || sz.height > InventorySizeInSlots.height)
			return false;

		inputs[i] = PackItemInput {
			static_cast<uint16_t>(i),
			static_cast<uint8_t>(sz.width),
			static_cast<uint8_t>(sz.height),
			static_cast<uint8_t>(ClassifySortCategory(item)),
			ComputeItemSubKey(item),
			ComputeItemTieKey(item),
		};
	}

	if (totalGoldCheck != totalGoldBefore || nonGoldCountCheck != nonGoldCountBefore)
		return false;

	const PackResult result = SolveSmartPacking(InventorySizeInSlots.width, InventorySizeInSlots.height, inputs.data(), workingItems.size());
	if (!VerifyPackResult(InventorySizeInSlots.width, InventorySizeInSlots.height, inputs.data(), workingItems.size(), result))
		return false;

	// Build temporary target InvList and InvGrid atomically before mutating player.
	std::array<Item, InventoryGridCells> newInvList {};
	std::array<int8_t, InventoryGridCells> newInvGrid {};
	std::array<uint8_t, InventoryGridCells> newTopLeftSlot {};

	for (uint16_t i = 0; i < result.count; ++i) {
		const PackPlacement &p = result.placements[i];
		const int8_t gridId = static_cast<int8_t>(i + 1);
		newInvList[i] = workingItems[p.sourceIndex];
		newTopLeftSlot[i] = static_cast<uint8_t>(p.y * InventorySizeInSlots.width + p.x);

		for (int dy = 0; dy < p.height; ++dy) {
			const int rowBase = (p.y + dy) * InventorySizeInSlots.width + p.x;
			for (int dx = 0; dx < p.width; ++dx) {
				if (newInvGrid[static_cast<size_t>(rowBase + dx)] != 0)
					return false;
				newInvGrid[static_cast<size_t>(rowBase + dx)] = (dx == 0 && dy == p.height - 1) ? gridId : static_cast<int8_t>(-gridId);
			}
		}
	}

	// Verify positive bottom-left anchors & gold conservation on the temporary grid.
	int anchorCount = 0;
	for (int8_t v : newInvGrid) {
		if (v > 0)
			++anchorCount;
	}
	if (anchorCount != static_cast<int>(result.count))
		return false;

	int64_t finalGold = 0;
	for (uint16_t i = 0; i < result.count; ++i) {
		if (newInvList[i]._itype == ItemType::Gold)
			finalGold += newInvList[i]._ivalue;
	}
	if (finalGold != totalGoldBefore)
		return false;

	// Check if layout is already identical (idempotent no-op).
	bool changed = (player._pNumInv != static_cast<int8_t>(result.count));
	if (!changed) {
		for (int c = 0; c < InventoryGridCells; ++c) {
			if (player.InvGrid[c] != newInvGrid[static_cast<size_t>(c)]) {
				changed = true;
				break;
			}
		}
	}
	if (!changed) {
		for (uint16_t i = 0; i < result.count; ++i) {
			if (!SameItemIdentity(player.InvList[i], newInvList[i])) {
				changed = true;
				break;
			}
		}
	}
	if (!changed)
		return true;

	// Record pre-sort positive anchor cells for MP peer sync before overwriting InvGrid.
	std::array<uint8_t, InventoryGridCells> oldAnchors {};
	size_t oldAnchorCount = 0;
	if (gbIsMultiplayer && &player == MyPlayer) {
		for (int c = 0; c < InventoryGridCells; ++c) {
			if (player.InvGrid[c] > 0)
				oldAnchors[oldAnchorCount++] = static_cast<uint8_t>(c);
		}
		// CopyPacket() silently drops packets when dwNextWriteOffset + size + 2 > sizeof(bData).
		// Abort atomically before mutating player if lowPriorityBuffer cannot hold all sync packets.
		const size_t requiredLoPriBytes = oldAnchorCount * (sizeof(TCmdParam1) + 1)
		    + static_cast<size_t>(result.count) * (sizeof(TCmdChItem) + 1);
		if (static_cast<size_t>(lowPriorityBuffer.dwNextWriteOffset) + requiredLoPriBytes + 2 > sizeof(lowPriorityBuffer.bData))
			return false;
	}

	// Atomic commit to player.
	for (int i = 0; i < InventoryGridCells; ++i) {
		if (i < static_cast<int>(result.count))
			player.InvList[i] = newInvList[static_cast<size_t>(i)];
		else
			player.InvList[i].clear();
		player.InvGrid[i] = newInvGrid[static_cast<size_t>(i)];
	}
	player._pNumInv = static_cast<int8_t>(result.count);
	player._pGold = CalculateGold(player);
	CalcPlrInv(player, true);

	if (&player == MyPlayer) {
		if (gbIsMultiplayer) {
			for (size_t i = 0; i < oldAnchorCount; ++i) {
				NetSendCmdParam1(false, CMD_DELINVITEMS, oldAnchors[i]);
			}
			for (uint16_t i = 0; i < result.count; ++i) {
				NetSendCmdChInvItem(false, newTopLeftSlot[i]);
			}
		}
		if (gbIsClosedRealm) {
			GetRealmClient().SealLocalPlayerGuardStats();
			pfile_save_hero_async();
		}
	}

	return true;
}

bool CanSortStashPage(unsigned page)
{
	if (MyPlayer == nullptr)
		return false;
	if (MyPlayer->_pmode == PM_DEATH || MyPlayer->_pHitPoints <= 0)
		return false;
	if (!MyPlayer->HoldItem.isEmpty())
		return false;
	if (IsRealmTradeOpen || dropGoldFlag || IsWithdrawGoldOpen)
		return false;
	if (IsClosedRealmItemRpcLocked() || IsClosedRealmStashTransferInProgress())
		return false;
	if (gbIsClosedRealm && GetRealmClient().HasInGameDisconnectPending())
		return false;
	if (IsHoldItemFromStash() || HasCommittedStashSnapshot())
		return false;
	if (gbIsClosedRealm && page > GetClosedRealmMaxAccessibleStashPage())
		return false;
	return true;
}

bool SortStashPage(unsigned page, bool consolidateGold)
{
	if (!CanSortStashPage(page))
		return false;

	const auto origGridIt = Stash.stashGrids.find(page);
	if (origGridIt == Stash.stashGrids.end())
		return true;

	// Collect unique stashList indices residing on THIS page only.
	std::vector<uint16_t> pageItemIds;
	pageItemIds.reserve(kMaxSortItems);
	for (int y = 0; y < 10; ++y) {
		for (int x = 0; x < 10; ++x) {
			const uint16_t cellVal = origGridIt->second[x][y];
			if (cellVal == 0)
				continue;
			const uint16_t idx = static_cast<uint16_t>(cellVal - 1);
			if (idx >= Stash.stashList.size() || Stash.stashList[idx].isEmpty())
				return false;
			if (std::find(pageItemIds.begin(), pageItemIds.end(), idx) == pageItemIds.end())
				pageItemIds.push_back(idx);
		}
	}

	if (pageItemIds.empty())
		return true;
	if (pageItemIds.size() > static_cast<size_t>(kMaxSortItems))
		return false;

	// Operate strictly on a temporary StashStruct copy for fail-safe atomicity.
	StashStruct workingStash = Stash;

	int64_t pageGoldBefore = 0;
	int pageNonGoldBefore = 0;
	for (uint16_t idx : pageItemIds) {
		const Item &item = workingStash.stashList[idx];
		if (item._itype == ItemType::Gold)
			pageGoldBefore += item._ivalue;
		else
			++pageNonGoldBefore;
	}

	// Optional gold consolidation scoped strictly to gold piles on this page.
	if (consolidateGold) {
		constexpr int kStashGoldCap = GOLD_MAX_LIMIT;
		std::vector<uint16_t> goldIds;
		int64_t eligibleGold = 0;
		for (uint16_t idx : pageItemIds) {
			const Item &it = workingStash.stashList[idx];
			if (it._itype == ItemType::Gold && it._ivalue > 0 && it._ivalue <= kStashGoldCap) {
				goldIds.push_back(idx);
				eligibleGold += it._ivalue;
			}
		}

		size_t partialCount = 0;
		for (uint16_t idx : goldIds) {
			if (workingStash.stashList[idx]._ivalue < kStashGoldCap)
				++partialCount;
		}

		if (goldIds.size() >= 2 && partialCount >= 2) {
			std::sort(goldIds.begin(), goldIds.end(), [&](uint16_t a, uint16_t b) {
				if (workingStash.stashList[a]._ivalue != workingStash.stashList[b]._ivalue)
					return workingStash.stashList[a]._ivalue > workingStash.stashList[b]._ivalue;
				return ComputeItemTieKey(workingStash.stashList[a]) < ComputeItemTieKey(workingStash.stashList[b]);
			});

			int64_t remaining = eligibleGold;
			std::vector<uint16_t> absorbedIds;
			for (uint16_t idx : goldIds) {
				if (remaining > 0) {
					const int take = static_cast<int>(std::min<int64_t>(kStashGoldCap, remaining));
					workingStash.stashList[idx]._ivalue = take;
					SetPlrHandGoldCurs(workingStash.stashList[idx]);
					remaining -= take;
				} else {
					absorbedIds.push_back(idx);
				}
			}
			if (remaining != 0)
				return false;

			// Remove absorbed empty gold stacks in descending index order on workingStash only
			// (scoped explicitly to `page` so sorting a non-active page stays isolated).
			std::sort(absorbedIds.begin(), absorbedIds.end(), std::greater<uint16_t>());
			for (uint16_t remId : absorbedIds) {
				auto targetIt = workingStash.stashGrids.find(page);
				if (targetIt != workingStash.stashGrids.end()) {
					for (auto &col : targetIt->second) {
						for (StashStruct::StashCell &cell : col) {
							if (cell == remId + 1)
								cell = 0;
						}
					}
				}
				if (workingStash.stashList.empty() || remId >= workingStash.stashList.size())
					return false;
				const uint16_t lastIdx = static_cast<uint16_t>(workingStash.stashList.size() - 1);
				if (lastIdx != remId) {
					workingStash.stashList[remId] = workingStash.stashList[lastIdx];
					for (auto &pair : workingStash.stashGrids) {
						for (auto &col : pair.second) {
							for (StashStruct::StashCell &cell : col) {
								if (cell == lastIdx + 1)
									cell = static_cast<StashStruct::StashCell>(remId + 1);
							}
						}
					}
				}
				workingStash.stashList.pop_back();
			}

			// Re-collect remaining pageItemIds from workingStash page grid after removals.
			pageItemIds.clear();
			const auto workIt = workingStash.stashGrids.find(page);
			if (workIt == workingStash.stashGrids.end())
				return false;
			for (int y = 0; y < 10; ++y) {
				for (int x = 0; x < 10; ++x) {
					const uint16_t cellVal = workIt->second[x][y];
					if (cellVal == 0)
						continue;
					const uint16_t idx = static_cast<uint16_t>(cellVal - 1);
					if (idx >= workingStash.stashList.size())
						return false;
					if (std::find(pageItemIds.begin(), pageItemIds.end(), idx) == pageItemIds.end())
						pageItemIds.push_back(idx);
				}
			}
		}
	}

	int64_t pageGoldCheck = 0;
	int pageNonGoldCheck = 0;
	std::array<PackItemInput, kMaxSortItems> inputs {};
	for (size_t i = 0; i < pageItemIds.size(); ++i) {
		const Item &item = workingStash.stashList[pageItemIds[i]];
		if (item._itype == ItemType::Gold)
			pageGoldCheck += item._ivalue;
		else
			++pageNonGoldCheck;

		const Size sz = GetInventorySize(item);
		if (sz.width <= 0 || sz.height <= 0 || sz.width > 10 || sz.height > 10)
			return false;

		inputs[i] = PackItemInput {
			static_cast<uint16_t>(i),
			static_cast<uint8_t>(sz.width),
			static_cast<uint8_t>(sz.height),
			static_cast<uint8_t>(ClassifySortCategory(item)),
			ComputeItemSubKey(item),
			ComputeItemTieKey(item),
		};
	}

	if (pageGoldCheck != pageGoldBefore || pageNonGoldCheck != pageNonGoldBefore)
		return false;

	const PackResult result = SolveSmartPacking(10, 10, inputs.data(), pageItemIds.size());
	if (!VerifyPackResult(10, 10, inputs.data(), pageItemIds.size(), result))
		return false;

	// Build target 10x10 StashGrid for this page only.
	StashStruct::StashGrid newPageGrid {};
	for (uint16_t i = 0; i < result.count; ++i) {
		const PackPlacement &p = result.placements[i];
		const uint16_t stashIdx = pageItemIds[p.sourceIndex];
		const uint16_t cellValue = static_cast<uint16_t>(stashIdx + 1);

		for (int dy = 0; dy < p.height; ++dy) {
			for (int dx = 0; dx < p.width; ++dx) {
				if (newPageGrid[p.x + dx][p.y + dy] != 0)
					return false;
				newPageGrid[p.x + dx][p.y + dy] = cellValue;
			}
		}
		// Stash item.position is the bottom-left cell (matching StashStruct::InsertItem).
		workingStash.stashList[stashIdx].position = Point { static_cast<int>(p.x), static_cast<int>(p.y) + static_cast<int>(p.height) - 1 };
	}

	workingStash.stashGrids[page] = newPageGrid;

	// Verify multi-page isolation: every other page Q != page must match original cell-by-cell items.
	for (const auto &entry : Stash.stashGrids) {
		if (entry.first == page)
			continue;
		const auto wit = workingStash.stashGrids.find(entry.first);
		if (wit == workingStash.stashGrids.end())
			return false;
		for (int x = 0; x < 10; ++x) {
			for (int y = 0; y < 10; ++y) {
				const uint16_t origVal = entry.second[x][y];
				const uint16_t workVal = wit->second[x][y];
				if ((origVal == 0) != (workVal == 0))
					return false;
				if (origVal != 0) {
					const Item &origItem = Stash.stashList[origVal - 1];
					const Item &workItem = workingStash.stashList[workVal - 1];
					if (!SameItemIdentity(origItem, workItem) || origItem.position != workItem.position)
						return false;
				}
			}
		}
	}

	// Check if page actually changed (idempotent no-op avoids redundant dirty/RPC churn).
	bool changed = (workingStash.stashList.size() != Stash.stashList.size())
	    || (workingStash.stashGrids[page] != origGridIt->second);
	if (!changed) {
		for (uint16_t idx : pageItemIds) {
			if (!SameItemIdentity(workingStash.stashList[idx], Stash.stashList[idx])
			    || workingStash.stashList[idx].position != Stash.stashList[idx].position) {
				changed = true;
				break;
			}
		}
	}
	if (!changed)
		return true;

	// Atomic commit (with Closed Realm server sync + rollback on failure).
	if (gbIsClosedRealm) {
		ScopedStashTransferGuard transferGuard;
		const StashStruct stashBefore = Stash;
		Stash = std::move(workingStash);
		Stash.dirty = true;
		if (!sfile_write_stash_sync(true)) {
			Stash = stashBefore;
			EventPlrMsg("Stash sort failed: could not sync with realm.", UiFlags::ColorRed);
			PlaySFX(IS_TITLEMOV);
			return false;
		}
		return true;
	}

	Stash = std::move(workingStash);
	Stash.dirty = true;
	return true;
}

void DrawSortButton(const Surface &out, Rectangle rect, bool hovered, bool pressed, bool enabled)
{
	if (rect.size.width <= 6 || rect.size.height <= 6)
		return;

	const int x = rect.position.x;
	const int y = rect.position.y;
	const int w = rect.size.width;
	const int h = rect.size.height;

	// Dark translucent recessed well matching Diablo's stone/gold UI panels.
	DrawHalfTransparentRectTo(out, x, y, w, h);
	if (pressed || !enabled) {
		DrawHalfTransparentRectTo(out, x + 1, y + 1, w - 2, h - 2);
	}

	const uint8_t borderLight = !enabled
	    ? static_cast<uint8_t>(PAL16_GRAY + 10)
	    : (hovered ? static_cast<uint8_t>(PAL16_YELLOW + 2) : static_cast<uint8_t>(PAL16_YELLOW + 5));
	const uint8_t borderDark = !enabled
	    ? static_cast<uint8_t>(PAL16_GRAY + 13)
	    : (hovered ? static_cast<uint8_t>(PAL16_YELLOW + 8) : static_cast<uint8_t>(PAL16_YELLOW + 11));
	const uint8_t innerTrim = !enabled
	    ? static_cast<uint8_t>(PAL16_GRAY + 13)
	    : static_cast<uint8_t>(PAL16_GRAY + 11);

	const uint8_t topLeftColor = (pressed && enabled) ? borderDark : borderLight;
	const uint8_t bottomRightColor = (pressed && enabled) ? borderLight : borderDark;

	DrawHorizontalLine(out, { x, y }, w, topLeftColor);
	DrawVerticalLine(out, { x, y }, h, topLeftColor);
	DrawHorizontalLine(out, { x, y + h - 1 }, w, bottomRightColor);
	DrawVerticalLine(out, { x + w - 1, y }, h, bottomRightColor);

	if (w >= 16 && h >= 16) {
		DrawBoxFrame(out, Rectangle { { x + 1, y + 1 }, { w - 2, h - 2 } }, innerTrim);
	}

	// Crisp 2x2 grid icon: 4 beveled mini-squares forming a larger square.
	const int minDim = std::min(w, h);
	const int gap = 2;
	const int tile = (minDim >= 20) ? 5 : std::max(2, (minDim - 6 - gap) / 2);
	const int iconSpan = tile * 2 + gap;
	const int pressOffset = (pressed && enabled) ? 1 : 0;
	const int iconX = x + (w - iconSpan) / 2 + pressOffset;
	const int iconY = y + (h - iconSpan) / 2 + pressOffset;

	const uint8_t tileHi = !enabled
	    ? static_cast<uint8_t>(PAL16_GRAY + 8)
	    : (hovered ? static_cast<uint8_t>(PAL16_YELLOW + 1) : static_cast<uint8_t>(PAL16_YELLOW + 3));
	const uint8_t tileFill = !enabled
	    ? static_cast<uint8_t>(PAL16_GRAY + 10)
	    : (hovered ? static_cast<uint8_t>(PAL16_YELLOW + 3) : static_cast<uint8_t>(PAL16_YELLOW + 5));
	const uint8_t tileLo = !enabled
	    ? static_cast<uint8_t>(PAL16_GRAY + 13)
	    : (hovered ? static_cast<uint8_t>(PAL16_YELLOW + 9) : static_cast<uint8_t>(PAL16_YELLOW + 10));

	for (int row = 0; row < 2; ++row) {
		for (int col = 0; col < 2; ++col) {
			const int tx = iconX + col * (tile + gap);
			const int ty = iconY + row * (tile + gap);
			for (int dy = 0; dy < tile; ++dy) {
				for (int dx = 0; dx < tile; ++dx) {
					const Point px { tx + dx, ty + dy };
					if (!out.InBounds(px))
						continue;
					uint8_t color = tileFill;
					if (dy == 0 || dx == 0) {
						color = tileHi;
					}
					if (dy == tile - 1 || dx == tile - 1) {
						color = tileLo;
					}
					out[px] = color;
				}
			}
		}
	}
}

bool CheckInvSortButtonPress(Point mousePosition)
{
	if (!invflag || IsInspectingPlayer()) {
		InvSortButtonPressed = false;
		return false;
	}
	Rectangle btn = InvSortButtonRect;
	btn.position = GetPanelPosition(UiPanels::Inventory, btn.position);
	if (!btn.contains(mousePosition)) {
		InvSortButtonPressed = false;
		return false;
	}
	if (MyPlayer != nullptr && CanSortInventory(*MyPlayer)) {
		InvSortButtonPressed = true;
	} else {
		InvSortButtonPressed = false;
		PlaySFX(IS_TITLEMOV);
	}
	return true;
}

bool CheckInvSortButtonRelease(Point mousePosition)
{
	if (!InvSortButtonPressed)
		return false;
	InvSortButtonPressed = false;

	if (!invflag || IsInspectingPlayer() || MyPlayer == nullptr)
		return true;

	Rectangle btn = InvSortButtonRect;
	btn.position = GetPanelPosition(UiPanels::Inventory, btn.position);
	if (!btn.contains(mousePosition))
		return true;

	if (SortPlayerInventory(*MyPlayer, true)) {
		PlaySFX(IS_IGRAB);
	} else {
		PlaySFX(IS_TITLEMOV);
	}
	return true;
}

bool IsInvSortButtonPressed()
{
	return InvSortButtonPressed;
}

void ResetInvSortButtonState()
{
	InvSortButtonPressed = false;
}

bool TryHandleSmartSortHotkey()
{
	if (!invflag && !IsStashOpen)
		return false;
	if (PauseMode != 0 || DoomFlag || qtextflag)
		return false;
	if (talkflag || gmenu_is_active() || stextflag != TalkID::None)
		return false;
	if (dropGoldFlag || IsWithdrawGoldOpen || IsRealmTradeOpen)
		return false;
	if (MyPlayer == nullptr)
		return false;

	const bool overStash = IsStashOpen && GetLeftPanel().contains(MousePosition);
	const bool overInv = invflag && GetRightPanel().contains(MousePosition);

	if (overStash || (IsStashOpen && !invflag)) {
		if (SortStashPage(Stash.GetPage(), true)) {
			PlaySFX(IS_IGRAB);
		} else {
			PlaySFX(IS_TITLEMOV);
		}
		return true;
	}

	if (overInv || invflag) {
		if (SortPlayerInventory(*MyPlayer, true)) {
			PlaySFX(IS_IGRAB);
		} else {
			PlaySFX(IS_TITLEMOV);
		}
		return true;
	}

	return false;
}

} // namespace devilution
