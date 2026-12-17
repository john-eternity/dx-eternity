/**
 * @file itemlabels.h
 *
 * Adds item labels QoL feature with 3-state visibility mode and compact consumable icons.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "engine.h"
#include "engine/rectangle.hpp"

namespace devilution {

struct Item;

enum class ItemLabelMode : uint8_t {
	Off = 0,
	Filtered = 1,
	All = 2,
};

enum class GroundItemLabelKind : uint8_t {
	Text = 0,
	PotionIcon = 1,
	InlineIconText = 2,
};

struct FormattedGroundItemLabel {
	GroundItemLabelKind kind = GroundItemLabelKind::Text;
	int iconCursId = -1;
	int maxIconWidth = 0;
	int maxIconHeight = 0;
	std::string text;
};

struct CompactLabelIcon {
	int width = 0;
	int height = 0;
	uint8_t transparentKey = 1;
	std::vector<uint8_t> pixels;

	[[nodiscard]] bool empty() const
	{
		return width <= 0 || height <= 0 || pixels.empty();
	}
};

struct GroundItemLabelRect {
	int itemId = -1;
	Rectangle bounds;
};

inline constexpr int kMinGroundLabelWidth = 18;
inline constexpr int kMinGroundLabelHeight = 16;
inline constexpr int kPotionIconMaxWidth = 16;
inline constexpr int kPotionIconMaxHeight = 16;
inline constexpr int kInlineIconMaxWidth = 13;
inline constexpr int kInlineIconMaxHeight = 13;
inline constexpr int kBookIconMaxWidth = 20;
inline constexpr int kBookIconMaxHeight = 20;

ItemLabelMode GetItemLabelMode();
void SetItemLabelMode(ItemLabelMode mode);
ItemLabelMode CycleItemLabelMode();
ItemLabelMode GetEffectiveItemLabelMode();
bool ShouldShowGroundItemLabel(const Item &item, ItemLabelMode mode);

FormattedGroundItemLabel FormatGroundItemLabel(const Item &item, ItemLabelMode mode = ItemLabelMode::Filtered);
CompactLabelIcon BuildCompactIconFromRaster(
    const uint8_t *srcPixels,
    int srcWidth,
    int srcHeight,
    int srcPitch,
    uint8_t transparentKey,
    int maxWidth,
    int maxHeight);
const CompactLabelIcon *GetCachedCompactItemIcon(int itemCursId, int maxWidth, int maxHeight);
void ClearItemLabelIconCache();
const std::vector<GroundItemLabelRect> &GetLastRenderedItemLabelRects();

void ToggleItemLabelHighlight();
void HighlightKeyPressed(bool pressed);
bool IsItemLabelHighlighted();
void ResetItemlabelHighlighted();
bool IsHighlightingLabelsEnabled();
void AddItemToLabelQueue(int id, Point position);
void DrawItemNameLabels(const Surface &out);

} // namespace devilution
