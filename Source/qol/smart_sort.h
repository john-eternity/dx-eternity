/**
 * @file qol/smart_sort.h
 *
 * Smart space-maximizing 2D bin-packing sorter for Inventory (10x4) and Stash (10x10 per page).
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "engine/point.hpp"
#include "engine/rectangle.hpp"

namespace devilution {

struct Item;
struct Player;
struct Surface;

constexpr int kMaxSortGridWidth = 10;
constexpr int kMaxSortGridHeight = 10;
constexpr int kMaxSortItems = 100;

constexpr Rectangle InvSortButtonRect { { 150, 181 }, { 22, 22 } };
constexpr Rectangle StashSortButtonRect { { 292, 1 }, { 14, 14 } };

enum class SmartSortCategory : uint8_t {
	Equipment = 0,
	Jewelry = 1,
	BooksAndScrolls = 2,
	QuestAndSpecial = 3,
	Potions = 4,
	Gold = 5,
};

struct PackItemInput {
	uint16_t sourceIndex = 0;
	uint8_t width = 1;
	uint8_t height = 1;
	uint8_t category = 0;
	uint16_t subKey = 0;
	uint32_t tieKey = 0;
};

struct PackPlacement {
	uint16_t sourceIndex = 0;
	uint8_t x = 0;
	uint8_t y = 0;
	uint8_t width = 1;
	uint8_t height = 1;
};

struct GridFreeSpaceMetrics {
	int32_t freeCells = 0;
	int32_t free2x3Slots = 0;
	int32_t free2x2Slots = 0;
	int32_t largestEmptyRectArea = 0;
	int32_t fullEmptyColumns = 0;
	int32_t fullEmptyRows = 0;
	int32_t emptyAdjacencyEdges = 0;
	int32_t isolated1x1Holes = 0;
	int32_t rightOpenColumns = 0;
	int32_t bottomOpenRows = 0;
	int64_t compositeScore = 0;
};

struct PackResult {
	bool success = false;
	std::array<PackPlacement, kMaxSortItems> placements {};
	uint16_t count = 0;
	GridFreeSpaceMetrics metrics {};
	uint8_t winningStrategy = 0;
};

/**
 * @brief Evaluates usable free space quality on an occupied cell mask (row-major: y * width + x).
 * Pure integer, deterministic, zero-float.
 */
GridFreeSpaceMetrics EvaluateGridFreeSpace(int gridWidth, int gridHeight, const uint8_t *occupiedMask);

/**
 * @brief Validates that a PackResult is a strict lossless bijection with zero overlaps and zero OOB cells.
 */
bool VerifyPackResult(int gridWidth, int gridHeight, const PackItemInput *items, size_t count, const PackResult &result);

/**
 * @brief Pure deterministic multi-strategy 2D bin-packing solver maximizing usable free space.
 */
PackResult SolveSmartPacking(int gridWidth, int gridHeight, const PackItemInput *items, size_t count);

/**
 * @brief Baseline top-left first-fit packer (used for deterministic benchmarking in tests).
 */
PackResult SolveNaiveFirstFit(int gridWidth, int gridHeight, const PackItemInput *items, size_t count);

/**
 * @brief Classifies an Item into a deterministic visual sorting category and sub-key.
 */
SmartSortCategory ClassifySortCategory(const Item &item);

/**
 * @brief Checks whether sorting the player's inventory is currently permitted (SP/MP/Closed Realm safe).
 */
bool CanSortInventory(const Player &player);

/**
 * @brief Atomically smart-sorts the player's 10x4 inventory grid.
 * @return true on success (including empty or already-sorted no-op), false if blocked or aborted.
 */
bool SortPlayerInventory(Player &player, bool consolidateGold = true);

/**
 * @brief Checks whether sorting the given 10x10 stash page is currently permitted (SP/MP/Closed Realm safe).
 */
bool CanSortStashPage(unsigned page);

/**
 * @brief Atomically smart-sorts only the specified 10x10 stash page without modifying any other page.
 * @return true on success (including empty or already-sorted no-op), false if blocked or sync failed (rolled back).
 */
bool SortStashPage(unsigned page, bool consolidateGold = true);

/**
 * @brief Renders a native beveled Diablo-style "Sort" button.
 */
void DrawSortButton(const Surface &out, Rectangle rect, bool hovered, bool pressed, bool enabled);

/**
 * @brief Inventory Sort button press/release state handlers.
 */
bool CheckInvSortButtonPress(Point mousePosition);
bool CheckInvSortButtonRelease(Point mousePosition);
bool IsInvSortButtonPressed();
void ResetInvSortButtonState();

/**
 * @brief Handles the non-conflicting Smart Sort keyboard shortcut (Ctrl+R) when Inventory or Stash is open.
 * @return true if the hotkey was consumed.
 */
bool TryHandleSmartSortHotkey();

} // namespace devilution
