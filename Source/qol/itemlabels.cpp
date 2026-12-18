#include "qol/itemlabels.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "control.h"
#include "cursor.h"
#include "engine/assets.hpp"
#include "engine/point.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/render/text_render.hpp"
#include "engine/trn.hpp"
#include "engine/surface.hpp"
#include "gmenu.h"
#include "inv.h"
#include "items.h"
#include "options.h"
#include "qol/stash.h"
#include "spelldat.h"
#include "stores.h"
#include "utils/format_int.hpp"
#include "utils/language.h"
#include "utils/stdcompat/optional.hpp"
#include "utils/stdcompat/string_view.hpp"

namespace devilution {

namespace {

struct ItemLabel {
	int id = -1;
	int width = 0;
	int height = 0;
	Point pos;
	GroundItemLabelKind kind = GroundItemLabelKind::Text;
	const CompactLabelIcon *icon = nullptr;
	std::string text;
};

struct CachedIconEntry {
	int itemCursId = -1;
	int maxWidth = 0;
	int maxHeight = 0;
	CompactLabelIcon icon;
};

std::vector<ItemLabel> labelQueue;
std::vector<GroundItemLabelRect> lastRenderedLabels;
std::deque<CachedIconEntry> compactIconCache;

ItemLabelMode itemLabelMode = ItemLabelMode::Off;
bool highlightKeyPressed = false;
bool isLabelHighlighted = false;
std::array<std::optional<int>, ITEMTYPES> labelCenterOffsets;

constexpr int BorderX = 2;       // tight horizontal space between labels (640x480 friendly)
constexpr int BorderY = 1;       // tight vertical space between labels
constexpr int MarginX = 2;       // horizontal padding between content and label box edges
constexpr int InlineIconGap = 2; // gap between inline icon and shortened text
constexpr int MaxPotionPillWidth = 22;
constexpr int MaxPotionFallbackWidth = 24;
constexpr uint8_t IconTransparentKey = 1;

// Vertical space between the text and the edges of the label.
int TextMarginTop()
{
	return 1;
}

int TextMarginBottom()
{
	return IsSmallFontTall() ? 1 : 4;
}

// The base height of a text label box (enforces >= kMinGroundLabelHeight for crisp clicking).
int LabelHeight()
{
	const int baseHeight = (IsSmallFontTall() ? 16 : 11) + TextMarginBottom() + TextMarginTop();
	return std::max(kMinGroundLabelHeight, baseHeight);
}

bool AreLabelFontsAvailable()
{
	if (!FindAsset("fonts\\white.trn").ok())
		return false;
	return FindAsset("fonts\\12-00.clx").ok() || FindAsset("fonts\\12-00.pcx").ok();
}

int MeasureLabelTextWidth(string_view text)
{
	if (text.empty())
		return 0;
	if (AreLabelFontsAvailable())
		return GetLineWidth(text);
	// Asset-less headless fallback estimate (~6 px per glyph in GameFont12).
	return static_cast<int>(text.size()) * 6;
}

bool IsCompactPotionItem(const Item &item)
{
	return IsAnyOf(
	    item._iMiscId,
	    IMISC_HEAL,
	    IMISC_FULLHEAL,
	    IMISC_MANA,
	    IMISC_FULLMANA,
	    IMISC_REJUV,
	    IMISC_FULLREJUV,
	    IMISC_ARENAPOT);
}

bool IsStatElixirItem(const Item &item)
{
	return IsAnyOf(
	    item._iMiscId,
	    IMISC_ELIXSTR,
	    IMISC_ELIXMAG,
	    IMISC_ELIXDEX,
	    IMISC_ELIXVIT);
}

const char *GetCompactPotionFallbackText(item_misc_id miscId)
{
	switch (miscId) {
	case IMISC_HEAL:
		return "HP";
	case IMISC_FULLHEAL:
		return "FHP";
	case IMISC_MANA:
		return "MP";
	case IMISC_FULLMANA:
		return "FMP";
	case IMISC_REJUV:
		return "RJ";
	case IMISC_FULLREJUV:
		return "FRJ";
	case IMISC_ARENAPOT:
		return "AP";
	case IMISC_ELIXSTR:
		return "STR";
	case IMISC_ELIXMAG:
		return "MAG";
	case IMISC_ELIXDEX:
		return "DEX";
	case IMISC_ELIXVIT:
		return "VIT";
	default:
		return "PT";
	}
}

std::string StripLeadingPrefix(string_view text, string_view prefix)
{
	if (text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix)
		return std::string(text.substr(prefix.size()));
	return std::string(text);
}

std::string AbbreviateScrollSpellName(string_view spellName)
{
	if (spellName == "Town Portal")
		return "TP";
	if (spellName == "Identify")
		return "ID";
	return std::string(spellName);
}

std::string GetShortSpellTextForScroll(const Item &item)
{
	if (item._iSpell == SpellID::TownPortal)
		return "TP";
	if (item._iSpell == SpellID::Identify)
		return "ID";
	if (item._iSpell != SpellID::Null && item._iSpell != SpellID::Invalid) {
		const string_view spellName = pgettext("spell", GetSpellData(item._iSpell).sNameText);
		if (!spellName.empty())
			return AbbreviateScrollSpellName(spellName);
	}
	const StringOrView fullName = item.getName();
	const std::string stripped = StripLeadingPrefix(string_view(fullName), "Scroll of ");
	return AbbreviateScrollSpellName(stripped);
}

std::string GetShortSpellTextForBook(const Item &item)
{
	if (item._iSpell != SpellID::Null && item._iSpell != SpellID::Invalid) {
		const string_view spellName = pgettext("spell", GetSpellData(item._iSpell).sNameText);
		if (!spellName.empty())
			return std::string(spellName);
	}
	const StringOrView fullName = item.getName();
	return StripLeadingPrefix(string_view(fullName), "Book of ");
}

void BlitCompactIcon(const Surface &out, Point origin, const CompactLabelIcon &icon)
{
	if (icon.empty() || out.surface == nullptr || out.w() <= 0 || out.h() <= 0)
		return;

	const int startY = std::max(0, -origin.y);
	const int endY = std::min(icon.height, out.h() - origin.y);
	const int startX = std::max(0, -origin.x);
	const int endX = std::min(icon.width, out.w() - origin.x);

	for (int y = startY; y < endY; ++y) {
		const uint8_t *srcRow = icon.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(icon.width);
		uint8_t *dstRow = out.at(origin.x + startX, origin.y + y);
		for (int x = startX; x < endX; ++x) {
			const uint8_t px = srcRow[x];
			if (px != icon.transparentKey)
				dstRow[x - startX] = px;
		}
	}
}

/**
 * @brief The set of used X coordinates for a certain Y coordinate.
 */
class UsedX {
public:
	[[nodiscard]] bool contains(int val) const
	{
		return std::find(data_.begin(), data_.end(), val) != data_.end();
	}

	void insert(int val)
	{
		if (!contains(val))
			data_.push_back(val);
	}

	void clear()
	{
		data_.clear();
	}

private:
	std::vector<int> data_;
};

bool IsMouseOverGameArea()
{
	if ((IsRightPanelOpen()) && GetRightPanel().contains(MousePosition))
		return false;
	if ((IsLeftPanelOpen()) && GetLeftPanel().contains(MousePosition))
		return false;
	if (GetMainPanel().contains(MousePosition))
		return false;

	return true;
}

void FillRect(const Surface &out, int x, int y, int width, int height, Uint8 col)
{
	for (int j = 0; j < height; j++) {
		DrawHorizontalLine(out, { x, y + j }, width, col);
	}
}

} // namespace

ItemLabelMode GetItemLabelMode()
{
	const bool optionEnabled = *sgOptions.Gameplay.showItemLabels;
	if (!optionEnabled && itemLabelMode != ItemLabelMode::Off) {
		itemLabelMode = ItemLabelMode::Off;
	} else if (optionEnabled && itemLabelMode == ItemLabelMode::Off) {
		itemLabelMode = ItemLabelMode::Filtered;
	}
	return itemLabelMode;
}

void SetItemLabelMode(ItemLabelMode mode)
{
	itemLabelMode = mode;
	sgOptions.Gameplay.showItemLabels.SetValue(mode != ItemLabelMode::Off);
}

ItemLabelMode CycleItemLabelMode()
{
	const ItemLabelMode current = GetItemLabelMode();
	ItemLabelMode next = ItemLabelMode::Off;
	switch (current) {
	case ItemLabelMode::Off:
		next = ItemLabelMode::Filtered;
		break;
	case ItemLabelMode::Filtered:
		next = ItemLabelMode::All;
		break;
	case ItemLabelMode::All:
	default:
		next = ItemLabelMode::Off;
		break;
	}
	SetItemLabelMode(next);
	return next;
}

ItemLabelMode GetEffectiveItemLabelMode()
{
	const ItemLabelMode baseMode = GetItemLabelMode();
	if (!highlightKeyPressed)
		return baseMode;

	// Holding Alt while Off or Filtered reveals all ground items; holding Alt while All temporarily hides labels.
	if (baseMode == ItemLabelMode::All)
		return ItemLabelMode::Off;
	return ItemLabelMode::All;
}

bool ShouldShowGroundItemLabel(const Item &item, ItemLabelMode mode)
{
	if (item.isEmpty())
		return false;
	if (mode == ItemLabelMode::Off)
		return false;
	if (mode == ItemLabelMode::All)
		return true;

	// Filtered mode: show everything valuable + consumables; hide ONLY plain normal non-Superior white gear.
	if (item._iMagical != ITEM_QUALITY_NORMAL)
		return true;
	if ((item.dwBuff & CF_TORMENT) != 0)
		return true;
	if (item._iMiscId == IMISC_UNIQUE)
		return true;

	// Quest items & Ears.
	if (item._iClass == ICLASS_QUEST)
		return true;
	if (item.IDidx == IDI_EAR || item._iMiscId == IMISC_EAR)
		return true;
	if (IsAnyOf(item._iMiscId, IMISC_MAPOFDOOM, IMISC_NOTE, IMISC_AURIC))
		return true;

	// Gold.
	if (item._itype == ItemType::Gold || item.IDidx == IDI_GOLD || item._iClass == ICLASS_GOLD)
		return true;

	// All consumables: Potions, Elixirs, Scrolls, Books, Oils, Runes, Arena Potion.
	if (item._iMiscId > IMISC_USEFIRST && item._iMiscId < IMISC_USELAST)
		return true;
	if (IsAnyOf(item._iMiscId, IMISC_SPECELIX, IMISC_ARENAPOT, IMISC_BOOK))
		return true;
	if (item.isScroll())
		return true;
	if (item._iMiscId > IMISC_OILFIRST && item._iMiscId < IMISC_OILLAST)
		return true;
	if (item.isRune())
		return true;

	return false;
}

FormattedGroundItemLabel FormatGroundItemLabel(const Item &item, ItemLabelMode mode)
{
	FormattedGroundItemLabel formatted;
	if (item.isEmpty())
		return formatted;

	if (mode != ItemLabelMode::Filtered) {
		formatted.kind = GroundItemLabelKind::Text;
		formatted.iconCursId = -1;
		if (item._itype == ItemType::Gold || item.IDidx == IDI_GOLD) {
			formatted.text = fmt::format(fmt::runtime(_(/* TRANSLATORS: {:s} is the amount of gold */ "{:s} gold")), FormatInteger(item._ivalue));
		} else {
			const StringOrView fullName = item.getName();
			formatted.text = std::string(string_view(fullName));
		}
		return formatted;
	}

	if (IsCompactPotionItem(item) || IsStatElixirItem(item)) {
		formatted.kind = GroundItemLabelKind::PotionIcon;
		formatted.iconCursId = static_cast<int>(item._iCurs);
		formatted.maxIconWidth = kPotionIconMaxWidth;
		formatted.maxIconHeight = kPotionIconMaxHeight;
		formatted.text = GetCompactPotionFallbackText(item._iMiscId);
		return formatted;
	}

	if (item.isScroll()) {
		formatted.kind = GroundItemLabelKind::InlineIconText;
		formatted.iconCursId = item._iCurs != 0 ? static_cast<int>(item._iCurs) : static_cast<int>(ICURS_SCROLL_OF);
		formatted.maxIconWidth = kInlineIconMaxWidth;
		formatted.maxIconHeight = kInlineIconMaxHeight;
		formatted.text = GetShortSpellTextForScroll(item);
		return formatted;
	}

	if (item._iMiscId == IMISC_BOOK) {
		formatted.kind = GroundItemLabelKind::InlineIconText;
		formatted.iconCursId = item._iCurs != 0 ? static_cast<int>(item._iCurs) : static_cast<int>(ICURS_BOOK_GREY);
		formatted.maxIconWidth = kBookIconMaxWidth;
		formatted.maxIconHeight = kBookIconMaxHeight;
		formatted.text = GetShortSpellTextForBook(item);
		return formatted;
	}

	if (item._iMiscId == IMISC_SPECELIX) {
		formatted.kind = GroundItemLabelKind::InlineIconText;
		formatted.iconCursId = static_cast<int>(item._iCurs);
		formatted.maxIconWidth = kInlineIconMaxWidth;
		formatted.maxIconHeight = kInlineIconMaxHeight;
		formatted.text = "Spectral";
		return formatted;
	}

	if (item._itype == ItemType::Gold || item.IDidx == IDI_GOLD) {
		formatted.kind = GroundItemLabelKind::Text;
		formatted.iconCursId = -1;
		formatted.text = fmt::format("{:s}g", FormatInteger(item._ivalue));
		return formatted;
	}

	formatted.kind = GroundItemLabelKind::Text;
	formatted.iconCursId = -1;
	const StringOrView fullName = item.getName();
	formatted.text = std::string(string_view(fullName));
	return formatted;
}

CompactLabelIcon BuildCompactIconFromRaster(
    const uint8_t *srcPixels,
    int srcWidth,
    int srcHeight,
    int srcPitch,
    uint8_t transparentKey,
    int maxWidth,
    int maxHeight)
{
	CompactLabelIcon result;
	result.transparentKey = transparentKey;

	if (srcPixels == nullptr || srcWidth <= 0 || srcHeight <= 0 || srcPitch < srcWidth || maxWidth <= 0 || maxHeight <= 0)
		return result;

	int minX = srcWidth;
	int minY = srcHeight;
	int maxX = -1;
	int maxY = -1;

	for (int y = 0; y < srcHeight; ++y) {
		const uint8_t *row = srcPixels + static_cast<size_t>(y) * static_cast<size_t>(srcPitch);
		for (int x = 0; x < srcWidth; ++x) {
			if (row[x] != transparentKey) {
				minX = std::min(minX, x);
				minY = std::min(minY, y);
				maxX = std::max(maxX, x);
				maxY = std::max(maxY, y);
			}
		}
	}

	if (maxX < minX || maxY < minY)
		return result;

	const int cropW = maxX - minX + 1;
	const int cropH = maxY - minY + 1;

	int dstW = cropW;
	int dstH = cropH;
	if (cropW > maxWidth || cropH > maxHeight) {
		const double scaleX = static_cast<double>(maxWidth) / static_cast<double>(cropW);
		const double scaleY = static_cast<double>(maxHeight) / static_cast<double>(cropH);
		const double scale = std::min(scaleX, scaleY);
		dstW = std::clamp(static_cast<int>(std::lround(static_cast<double>(cropW) * scale)), 1, maxWidth);
		dstH = std::clamp(static_cast<int>(std::lround(static_cast<double>(cropH) * scale)), 1, maxHeight);
	}

	result.width = dstW;
	result.height = dstH;
	result.pixels.assign(static_cast<size_t>(dstW) * static_cast<size_t>(dstH), transparentKey);

	for (int dy = 0; dy < dstH; ++dy) {
		const int sy = std::clamp(minY + ((2 * dy + 1) * cropH) / (2 * dstH), minY, maxY);
		const uint8_t *srcRow = srcPixels + static_cast<size_t>(sy) * static_cast<size_t>(srcPitch);
		uint8_t *dstRow = result.pixels.data() + static_cast<size_t>(dy) * static_cast<size_t>(dstW);
		for (int dx = 0; dx < dstW; ++dx) {
			const int sx = std::clamp(minX + ((2 * dx + 1) * cropW) / (2 * dstW), minX, maxX);
			dstRow[dx] = srcRow[sx];
		}
	}

	return result;
}

const CompactLabelIcon *GetCachedCompactItemIcon(int itemCursId, int maxWidth, int maxHeight)
{
	if (itemCursId < 0 || maxWidth <= 0 || maxHeight <= 0)
		return nullptr;

	for (const CachedIconEntry &entry : compactIconCache) {
		if (entry.itemCursId == itemCursId && entry.maxWidth == maxWidth && entry.maxHeight == maxHeight) {
			return entry.icon.empty() ? nullptr : &entry.icon;
		}
	}

	const std::optional<ClxSprite> sprite = TryGetInvItemSprite(itemCursId + static_cast<int>(CURSOR_FIRSTITEM));
	if (!sprite)
		return nullptr;

	const int spriteW = static_cast<int>(sprite->width());
	const int spriteH = static_cast<int>(sprite->height());
	if (spriteW <= 0 || spriteH <= 0)
		return nullptr;

	OwnedSurface scratch { spriteW, spriteH };
	if (scratch.surface == nullptr)
		return nullptr;

	SDL_Rect clipRect = MakeSdlRect(0, 0, spriteW, spriteH);
	SDL_SetClipRect(scratch.surface, &clipRect);
	SDL_FillRect(scratch.surface, nullptr, IconTransparentKey);
	if (itemCursId == ICURS_ELIXIR_OF_MAGIC) {
		RenderClxSpriteWithTRN(scratch, *sprite, { 0, 0 }, GetPinkElixirTRN());
	} else {
		RenderClxSprite(scratch, *sprite, { 0, 0 });
	}

	CompactLabelIcon icon = BuildCompactIconFromRaster(
	    static_cast<const uint8_t *>(scratch.surface->pixels),
	    spriteW,
	    spriteH,
	    scratch.pitch(),
	    IconTransparentKey,
	    maxWidth,
	    maxHeight);

	if (icon.empty())
		return nullptr;

	compactIconCache.push_back(CachedIconEntry { itemCursId, maxWidth, maxHeight, std::move(icon) });
	return &compactIconCache.back().icon;
}

void ClearItemLabelIconCache()
{
	compactIconCache.clear();
}

const std::vector<GroundItemLabelRect> &GetLastRenderedItemLabelRects()
{
	return lastRenderedLabels;
}

void ToggleItemLabelHighlight()
{
	CycleItemLabelMode();
}

void HighlightKeyPressed(bool pressed)
{
	highlightKeyPressed = pressed;
}

bool IsItemLabelHighlighted()
{
	return isLabelHighlighted;
}

void ResetItemlabelHighlighted()
{
	isLabelHighlighted = false;
}

bool IsHighlightingLabelsEnabled()
{
	return stextflag == TalkID::None && GetEffectiveItemLabelMode() != ItemLabelMode::Off;
}

void AddItemToLabelQueue(int id, Point position)
{
	if (!IsHighlightingLabelsEnabled())
		return;
	if (id < 0 || id >= MAXITEMS)
		return;

	const Item &item = Items[id];
	const ItemLabelMode effectiveMode = GetEffectiveItemLabelMode();
	if (!ShouldShowGroundItemLabel(item, effectiveMode))
		return;

	FormattedGroundItemLabel formatted = FormatGroundItemLabel(item, effectiveMode);
	const CompactLabelIcon *icon = nullptr;
	int labelWidth = kMinGroundLabelWidth;
	int labelHeight = LabelHeight();

	if (formatted.kind == GroundItemLabelKind::PotionIcon) {
		const int iconMaxW = formatted.maxIconWidth > 0 ? formatted.maxIconWidth : kPotionIconMaxWidth;
		const int iconMaxH = formatted.maxIconHeight > 0 ? formatted.maxIconHeight : kPotionIconMaxHeight;
		icon = GetCachedCompactItemIcon(formatted.iconCursId, iconMaxW, iconMaxH);
		if (icon != nullptr) {
			labelWidth = std::clamp(icon->width + 6, kMinGroundLabelWidth, MaxPotionPillWidth);
			labelHeight = std::clamp(std::max(labelHeight, icon->height + 2), kMinGroundLabelHeight, 18);
		} else {
			const int fallbackWidth = MeasureLabelTextWidth(formatted.text);
			labelWidth = std::clamp(fallbackWidth + MarginX * 2, kMinGroundLabelWidth, MaxPotionFallbackWidth);
		}
	} else if (formatted.kind == GroundItemLabelKind::InlineIconText) {
		const int iconMaxW = formatted.maxIconWidth > 0 ? formatted.maxIconWidth : kInlineIconMaxWidth;
		const int iconMaxH = formatted.maxIconHeight > 0 ? formatted.maxIconHeight : kInlineIconMaxHeight;
		icon = GetCachedCompactItemIcon(formatted.iconCursId, iconMaxW, iconMaxH);
		const int textWidth = MeasureLabelTextWidth(formatted.text);
		const int iconSpan = icon != nullptr ? (icon->width + InlineIconGap) : 0;
		labelWidth = std::max(kMinGroundLabelWidth, MarginX + iconSpan + textWidth + MarginX);
		if (icon != nullptr) {
			const int maxLabelHeight = std::max(18, iconMaxH + 2);
			labelHeight = std::clamp(std::max(labelHeight, icon->height + 2), kMinGroundLabelHeight, maxLabelHeight);
		}
	} else {
		const int textWidth = MeasureLabelTextWidth(formatted.text);
		labelWidth = std::max(kMinGroundLabelWidth, textWidth + MarginX * 2);
	}

	int centerOffset = 0;
	const int index = ItemCAnimTbl[item._iCurs];
	if (index >= 0 && index < ITEMTYPES) {
		if (!labelCenterOffsets[index] && static_cast<bool>(item.AnimInfo.sprites)) {
			std::pair<int, int> itemBounds = ClxMeasureSolidHorizontalBounds((*item.AnimInfo.sprites)[item.AnimInfo.currentFrame]);
			labelCenterOffsets[index].emplace((itemBounds.first + itemBounds.second) / 2);
		}
		if (labelCenterOffsets[index])
			centerOffset = *labelCenterOffsets[index];
	}

	position.x += centerOffset;
	position.y -= TILE_HEIGHT;
	if (*sgOptions.Graphics.zoom) {
		position *= 2;
	}
	position.x -= labelWidth / 2;
	position.y -= labelHeight;
	labelQueue.push_back(ItemLabel { id, labelWidth, labelHeight, position, formatted.kind, icon, std::move(formatted.text) });
}

void DrawItemNameLabels(const Surface &out)
{
	const int viewportH = (gnViewportHeight > 0 && gnViewportHeight <= out.h()) ? gnViewportHeight : out.h();
	const Surface clippedOut = out.subregionY(0, viewportH);
	isLabelHighlighted = false;
	lastRenderedLabels.clear();
	if (labelQueue.empty())
		return;

	UsedX usedX;
	const int labelMarginTop = TextMarginTop();
	const bool canDrawText = AreLabelFontsAvailable();

	for (unsigned i = 0; i < labelQueue.size(); ++i) {
		usedX.clear();

		bool canShow;
		int guard = 0;
		constexpr int kMaxResolveSteps = 256;
		do {
			canShow = true;
			for (unsigned j = 0; j < i; ++j) {
				ItemLabel &a = labelQueue[i];
				ItemLabel &b = labelQueue[j];
				const bool verticalOverlap = (a.pos.y < b.pos.y + b.height + BorderY)
				    && (b.pos.y < a.pos.y + a.height + BorderY);
				if (verticalOverlap) {
					const int widthA = a.width + BorderX;
					const int widthB = b.width + BorderX;
					int newpos = b.pos.x;
					if (b.pos.x >= a.pos.x && b.pos.x - a.pos.x < widthA) {
						newpos -= widthA;
						if (usedX.contains(newpos))
							newpos = b.pos.x + widthB;
					} else if (b.pos.x < a.pos.x && a.pos.x - b.pos.x < widthB) {
						newpos += widthB;
						if (usedX.contains(newpos))
							newpos = b.pos.x - widthA;
					} else {
						continue;
					}
					canShow = false;
					a.pos.x = newpos;
					usedX.insert(newpos);
				}
			}
			++guard;
		} while (!canShow && guard < kMaxResolveSteps);
	}

	for (const ItemLabel &label : labelQueue) {
		const Item &item = Items[label.id];
		const Rectangle bounds { label.pos, { label.width, label.height } };
		lastRenderedLabels.push_back(GroundItemLabelRect { label.id, bounds });

		if (MousePosition.x >= label.pos.x && MousePosition.x < label.pos.x + label.width
		    && MousePosition.y >= label.pos.y && MousePosition.y < label.pos.y + label.height) {
			if (!gmenu_is_active()
			    && PauseMode == 0
			    && !MyPlayerIsDead
			    && stextflag == TalkID::None
			    && IsMouseOverGameArea()
			    && LastMouseButtonAction == MouseActionType::None) {
				isLabelHighlighted = true;
				cursPosition = item.position;
				pcursitem = static_cast<int8_t>(label.id);
			}
		}

		if (pcursitem == label.id && stextflag == TalkID::None)
			FillRect(clippedOut, label.pos.x, label.pos.y, label.width, label.height, PAL8_BLUE + 6);
		else
			DrawHalfTransparentRectTo(clippedOut, label.pos.x, label.pos.y, label.width, label.height);

		if (label.kind == GroundItemLabelKind::PotionIcon && label.icon != nullptr) {
			const int iconX = label.pos.x + (label.width - label.icon->width) / 2;
			const int iconY = label.pos.y + (label.height - label.icon->height) / 2;
			BlitCompactIcon(clippedOut, { iconX, iconY }, *label.icon);
		} else if (label.kind == GroundItemLabelKind::InlineIconText && label.icon != nullptr) {
			const int iconX = label.pos.x + MarginX;
			const int iconY = label.pos.y + (label.height - label.icon->height) / 2;
			BlitCompactIcon(clippedOut, { iconX, iconY }, *label.icon);
			if (canDrawText && !label.text.empty()) {
				const int textX = iconX + label.icon->width + InlineIconGap;
				const int textAvailW = std::max(0, label.pos.x + label.width - textX);
				const int textY = label.pos.y + labelMarginTop + std::max(0, (label.height - LabelHeight()) / 2);
				DrawString(
				    clippedOut,
				    label.text,
				    { { textX, textY }, { textAvailW, label.height } },
				    item.getTextColor());
			}
		} else if (canDrawText && !label.text.empty()) {
			const int textX = label.pos.x + MarginX;
			const int textAvailW = std::max(0, label.width - MarginX);
			DrawString(
			    clippedOut,
			    label.text,
			    { { textX, label.pos.y + labelMarginTop }, { textAvailW, label.height } },
			    item.getTextColor());
		}
	}
	labelQueue.clear();
}

} // namespace devilution
