#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace devilution {

// Unique Item Info Window (DrawUniqueInfoWindow: 265x297 inner dark rect at {+27, +28},
// divider bar at y = +98..+100). Symmetric 8px horizontal padding keeps centered glyphs
// cleanly inside the ornate borders on both sides.
constexpr int kUniqueInfoInnerLeft = 27;
constexpr int kUniqueInfoInnerWidth = 265;
constexpr int kUniqueInfoPadX = 8;
constexpr int kUniqueInfoTextOffsetX = kUniqueInfoInnerLeft + kUniqueInfoPadX;       // 35
constexpr int kUniqueInfoTextWidth = kUniqueInfoInnerWidth - (kUniqueInfoPadX * 2);  // 249

constexpr int kUniqueInfoTitleTop = 34;
constexpr int kUniqueInfoTitleBottom = 94;
constexpr int kUniqueInfoPowersTop = 106;
constexpr int kUniqueInfoPowersBottom = 318;

// Bottom HUD Info Box (InfoBoxSize = 288x64). 6px horizontal padding keeps text clear
// of the left/right bevel borders.
constexpr int kHudInfoBoxPadX = 6;
constexpr int kHudInfoBoxPadY = 2;

namespace detail {

inline std::size_t NextUtf8Boundary(std::string_view text, std::size_t pos) noexcept
{
	if (pos >= text.size())
		return text.size();
	const unsigned char c = static_cast<unsigned char>(text[pos]);
	std::size_t step = 1;
	if ((c & 0xE0U) == 0xC0U) {
		step = 2;
	} else if ((c & 0xF0U) == 0xE0U) {
		step = 3;
	} else if ((c & 0xF8U) == 0xF0U) {
		step = 4;
	}
	return std::min(text.size(), pos + step);
}

inline std::string_view TrimAsciiSpaces(std::string_view sv) noexcept
{
	while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t'))
		sv.remove_prefix(1);
	while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t'))
		sv.remove_suffix(1);
	return sv;
}

inline std::string_view TrimTrailingSpaces(std::string_view sv) noexcept
{
	while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t'))
		sv.remove_suffix(1);
	return sv;
}

inline std::string_view TrimLeadingSpaces(std::string_view sv) noexcept
{
	while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t'))
		sv.remove_prefix(1);
	return sv;
}

} // namespace detail

/**
 * Wraps a single or multi-line string so every output line satisfies
 * measureWidthPx(line) <= maxWidthPx (when maxWidthPx > 0).
 *
 * Break priority:
 *   1. Explicit '\n' preserved.
 *   2. Semantic punctuation delimiter (", ", "; ", ": ") when both sides fit cleanly
 *      into 2 lines (keeps e.g. "360 cleave;" / "10% Stone Curse nova" balanced).
 *   3. Rightmost fitting whitespace (' ' / '\t') word break.
 *   4. Rightmost fitting hyphen/slash break ('-' / '/').
 *   5. Hard UTF-8 codepoint break fallback for unbreakable long tokens.
 */
template <typename MeasureFn>
[[nodiscard]] std::vector<std::string> WrapTextToPixelWidth(
    std::string_view text,
    int maxWidthPx,
    MeasureFn &&measureWidthPx)
{
	std::vector<std::string> outLines;
	if (text.empty()) {
		return outLines;
	}

	std::size_t paraStart = 0;
	while (paraStart <= text.size()) {
		const std::size_t nlPos = text.find('\n', paraStart);
		const std::size_t paraEnd = (nlPos == std::string_view::npos) ? text.size() : nlPos;
		std::string_view remaining = text.substr(paraStart, paraEnd - paraStart);

		if (remaining.empty()) {
			outLines.emplace_back();
		} else if (maxWidthPx <= 0 || measureWidthPx(remaining) <= maxWidthPx) {
			outLines.emplace_back(remaining);
		} else {
			while (!remaining.empty()) {
				remaining = detail::TrimLeadingSpaces(remaining);
				if (remaining.empty())
					break;

				if (measureWidthPx(remaining) <= maxWidthPx) {
					outLines.emplace_back(detail::TrimTrailingSpaces(remaining));
					break;
				}

				std::size_t lastFitEnd = 0;
				std::size_t lastSpaceBreak = std::string_view::npos;
				std::size_t lastPunctBreak = std::string_view::npos;
				std::size_t bestBalancedSemanticBreak = std::string_view::npos;
				std::size_t lastHyphenBreak = std::string_view::npos;

				std::size_t pos = 0;
				while (pos < remaining.size()) {
					const std::size_t nextPos = detail::NextUtf8Boundary(remaining, pos);
					const std::string_view candidate = remaining.substr(0, nextPos);
					const int candidateWidth = measureWidthPx(candidate);
					if (candidateWidth > maxWidthPx) {
						break;
					}

					lastFitEnd = nextPos;
					const char ch = remaining[pos];
					if (ch == ' ' || ch == '\t') {
						if (pos > 0) {
							lastSpaceBreak = pos;
						}
					} else if ((ch == ',' || ch == ';' || ch == ':')
					    && nextPos < remaining.size()
					    && (remaining[nextPos] == ' ' || remaining[nextPos] == '\t')) {
						lastPunctBreak = nextPos;
						const std::string_view tail = detail::TrimAsciiSpaces(remaining.substr(nextPos));
						if (!tail.empty() && measureWidthPx(tail) <= maxWidthPx) {
							bestBalancedSemanticBreak = nextPos;
						}
					} else if ((ch == '-' || ch == '/') && nextPos < remaining.size()) {
						lastHyphenBreak = nextPos;
					}

					pos = nextPos;
				}

				std::size_t splitPos = std::string_view::npos;
				if (bestBalancedSemanticBreak != std::string_view::npos) {
					splitPos = bestBalancedSemanticBreak;
				} else if (lastSpaceBreak != std::string_view::npos) {
					splitPos = lastSpaceBreak;
				} else if (lastPunctBreak != std::string_view::npos) {
					splitPos = lastPunctBreak;
				} else if (lastHyphenBreak != std::string_view::npos) {
					splitPos = lastHyphenBreak;
				} else if (lastFitEnd > 0) {
					splitPos = lastFitEnd;
				} else {
					// Single glyph wider than maxWidthPx: advance at least one UTF-8 codepoint.
					splitPos = detail::NextUtf8Boundary(remaining, 0);
				}

				const std::string_view head = detail::TrimTrailingSpaces(remaining.substr(0, splitPos));
				if (!head.empty()) {
					outLines.emplace_back(head);
				} else {
					// Guarantee forward progress even on leading spaces.
					const std::size_t fallbackEnd = std::max<std::size_t>(1, splitPos);
					outLines.emplace_back(remaining.substr(0, fallbackEnd));
					splitPos = fallbackEnd;
				}
				remaining.remove_prefix(splitPos);
			}
		}

		if (nlPos == std::string_view::npos)
			break;
		paraStart = nlPos + 1;
	}

	return outLines;
}

struct PositionedTextLine {
	std::string text;
	int y = 0;
};

/**
 * Lays out grouped blocks of wrapped lines (e.g., unique item power entries, where each
 * power may wrap to 1..N lines) vertically centered and strictly clamped inside
 * [innerTop, innerBottom].
 *
 * Guarantees for every emitted line:
 *   line.y >= innerTop && line.y + glyphHeight <= innerBottom
 * (provided innerBottom - innerTop >= glyphHeight).
 */
[[nodiscard]] inline std::vector<PositionedTextLine> LayoutGroupedWrappedLines(
    const std::vector<std::vector<std::string>> &groups,
    int innerTop,
    int innerBottom,
    int glyphHeight,
    int preferredGroupStep = 24,
    int preferredWrapStep = 14)
{
	std::vector<PositionedTextLine> result;
	const int availableHeight = innerBottom - innerTop;
	if (groups.empty() || availableHeight < glyphHeight || glyphHeight <= 0) {
		return result;
	}

	int totalLines = 0;
	int nonEmptyGroups = 0;
	for (const auto &g : groups) {
		if (!g.empty()) {
			++nonEmptyGroups;
			totalLines += static_cast<int>(g.size());
		}
	}
	if (totalLines == 0) {
		return result;
	}

	const int interGroupGaps = std::max(0, nonEmptyGroups - 1);
	const int intraGroupGaps = std::max(0, totalLines - nonEmptyGroups);

	int groupStep = std::max(glyphHeight, preferredGroupStep);
	int wrapStep = std::max(glyphHeight, std::min(preferredWrapStep, groupStep));

	auto calcTotalHeight = [&](int gStep, int wStep) -> int {
		return interGroupGaps * gStep + intraGroupGaps * wStep + glyphHeight;
	};

	// First tighten inter-group spacing toward wrapStep if total height overflows.
	if (calcTotalHeight(groupStep, wrapStep) > availableHeight && interGroupGaps > 0) {
		const int remainingForGroups = availableHeight - glyphHeight - intraGroupGaps * wrapStep;
		groupStep = std::clamp(remainingForGroups / interGroupGaps, wrapStep, groupStep);
	}

	// If still overflowing, tighten both wrapStep and groupStep uniformly down to minStep.
	const int minStep = std::max(8, glyphHeight - 2);
	if (calcTotalHeight(groupStep, wrapStep) > availableHeight && totalLines > 1) {
		const int uniformStep = std::clamp((availableHeight - glyphHeight) / (totalLines - 1), minStep, wrapStep);
		groupStep = uniformStep;
		wrapStep = uniformStep;
	}

	const int totalHeight = calcTotalHeight(groupStep, wrapStep);
	const int maxStartY = innerBottom - glyphHeight;
	const int startY = std::clamp(innerTop + std::max(0, (availableHeight - totalHeight) / 2), innerTop, maxStartY);

	result.reserve(static_cast<std::size_t>(totalLines));
	int curY = startY;
	bool firstLine = true;
	for (const auto &g : groups) {
		if (g.empty())
			continue;
		for (std::size_t i = 0; i < g.size(); ++i) {
			if (!firstLine) {
				curY += (i == 0) ? groupStep : wrapStep;
			}
			firstLine = false;
			if (curY + glyphHeight > innerBottom) {
				return result;
			}
			result.push_back(PositionedTextLine { g[i], curY });
		}
	}
	return result;
}

struct UniformLinesLayout {
	int startY = 0;
	int lineStep = 12;
	int visibleCount = 0;
};

/**
 * Computes vertical placement for N uniformly-spaced lines (e.g. HUD InfoBox or
 * wrapped unique title) strictly clamped inside [innerTop, innerBottom].
 */
[[nodiscard]] inline UniformLinesLayout ComputeUniformLinesLayout(
    int lineCount,
    int innerTop,
    int innerBottom,
    int glyphHeight,
    int preferredSpacing) noexcept
{
	UniformLinesLayout layout {};
	const int availableHeight = innerBottom - innerTop;
	if (lineCount <= 0 || availableHeight < glyphHeight || glyphHeight <= 0) {
		return layout;
	}

	int lineStep = glyphHeight + std::max(0, preferredSpacing);
	const int minStep = std::max(9, glyphHeight - 3);
	if (lineCount > 1 && (lineCount - 1) * lineStep + glyphHeight > availableHeight) {
		lineStep = std::max(minStep, (availableHeight - glyphHeight) / (lineCount - 1));
	}

	const int maxVisible = (lineStep > 0)
	    ? (1 + std::max(0, (availableHeight - glyphHeight) / lineStep))
	    : 1;
	layout.visibleCount = std::min(lineCount, maxVisible);
	layout.lineStep = lineStep;

	const int blockHeight = (layout.visibleCount - 1) * lineStep + glyphHeight;
	const int maxStartY = innerBottom - glyphHeight;
	layout.startY = std::clamp(innerTop + std::max(0, (availableHeight - blockHeight) / 2), innerTop, maxStartY);
	return layout;
}

} // namespace devilution
