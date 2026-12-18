/**
 * @file clx_render.cpp
 *
 * CL2 rendering.
 */
#include "clx_render.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "engine/render/blit_impl.hpp"
#include "engine/render/reliquary_mist.h"
#include "engine/render/scrollrt.h"
#include "utils/attributes.h"
#include "utils/clx_decode.hpp"

#ifdef DEBUG_CLX
#include <fmt/format.h>

#include "utils/str_cat.hpp"
#endif

namespace devilution {
namespace {

/**
 * CL2 is similar to CEL, with the following differences:
 *
 * 1. Transparent runs can cross line boundaries.
 * 2. Control bytes are different, and the [0x80, 0xBE] control byte range
 *    indicates a fill-N command.
 */

struct ClipX {
	int_fast16_t left;
	int_fast16_t right;
	int_fast16_t width;
};

DVL_ALWAYS_INLINE DVL_ATTRIBUTE_HOT ClipX CalculateClipX(int_fast16_t x, std::size_t w, const Surface &out)
{
	ClipX clip;
	clip.left = static_cast<int_fast16_t>(x < 0 ? -x : 0);
	clip.right = static_cast<int_fast16_t>(static_cast<int_fast16_t>(x + w) > out.w() ? x + w - out.w() : 0);
	clip.width = static_cast<int_fast16_t>(w - clip.left - clip.right);
	return clip;
}

// Source data for rendering backwards: first line of input -> last line of output.
struct RenderSrc {
	const uint8_t *begin;
	const uint8_t *end;
	uint_fast16_t width;
};

struct SkipSize {
	int_fast16_t wholeLines;
	int_fast16_t xOffset;
};

DVL_ALWAYS_INLINE DVL_ATTRIBUTE_HOT SkipSize GetSkipSize(int_fast16_t remainingWidth, int_fast16_t srcWidth)
{
	if (remainingWidth < 0) {
		// If `remainingWidth` is negative, `-remainingWidth` is the overrun.
		const int_fast16_t overrunLines = -remainingWidth / srcWidth;
		return {
			static_cast<int_fast16_t>(1 + overrunLines),
			static_cast<int_fast16_t>(-remainingWidth - srcWidth * overrunLines)
		};
	}
	// If `remainingWidth` is non-negative, then it is 0, meaning we drew a whole line.
	return { 1, 0 };
}

DVL_ALWAYS_INLINE DVL_ATTRIBUTE_HOT const uint8_t *SkipRestOfLineWithOverrun(
    const uint8_t *src, int_fast16_t srcWidth, SkipSize &skipSize)
{
	int_fast16_t remainingWidth = srcWidth - skipSize.xOffset;
	while (remainingWidth > 0) {
		const BlitCommand cmd = ClxGetBlitCommand(src);
		src = cmd.srcEnd;
		remainingWidth -= cmd.length;
	}
	skipSize = GetSkipSize(remainingWidth, srcWidth);
	return src;
}

// Returns the horizontal overrun.
DVL_ALWAYS_INLINE DVL_ATTRIBUTE_HOT int_fast16_t SkipLinesForRenderBackwardsWithOverrun(
    Point &position, RenderSrc &src, int_fast16_t dstHeight)
{
	SkipSize skipSize { 0, 0 };
	while (position.y >= dstHeight && src.begin != src.end) {
		src.begin = SkipRestOfLineWithOverrun(
		    src.begin, static_cast<int_fast16_t>(src.width), skipSize);
		position.y -= static_cast<int>(skipSize.wholeLines);
	}
	return skipSize.xOffset;
}

template <typename BlitFn>
void DoRenderBackwardsClipY(
    const Surface &out, Point position, RenderSrc src, BlitFn &&blitFn)
{
	// Skip the bottom clipped lines.
	int_fast16_t xOffset = SkipLinesForRenderBackwardsWithOverrun(position, src, out.h());
	if (src.begin >= src.end)
		return;

	auto *dst = &out[position];
	const auto *dstBegin = out.begin();
	const int dstPitch = out.pitch();
	while (src.begin != src.end && dst >= dstBegin) {
		auto remainingWidth = static_cast<int_fast16_t>(src.width) - xOffset;
		dst += xOffset;
		while (remainingWidth > 0) {
			BlitCommand cmd = ClxGetBlitCommand(src.begin);
			blitFn(cmd, dst, src.begin + 1);
			src.begin = cmd.srcEnd;
			dst += cmd.length;
			remainingWidth -= cmd.length;
		}

		const SkipSize skipSize = GetSkipSize(remainingWidth, static_cast<int_fast16_t>(src.width));
		xOffset = skipSize.xOffset;
		dst -= skipSize.wholeLines * dstPitch + src.width - remainingWidth;
	}
}

template <typename BlitFn>
void DoRenderBackwardsClipXY(
    const Surface &out, Point position, RenderSrc src, ClipX clipX, BlitFn &&blitFn)
{
	// Skip the bottom clipped lines.
	int_fast16_t xOffset = SkipLinesForRenderBackwardsWithOverrun(position, src, out.h());
	if (src.begin >= src.end)
		return;

	position.x += static_cast<int>(clipX.left);
	auto *dst = &out[position];
	const auto *dstBegin = out.begin();
	const int dstPitch = out.pitch();

	while (src.begin != src.end && dst >= dstBegin) {
		// Skip initial src if clipping on the left.
		// Handles overshoot, i.e. when the RLE segment goes into the unclipped area.
		int_fast16_t remainingWidth = clipX.width;
		int_fast16_t remainingLeftClip = clipX.left - xOffset;
		if (remainingLeftClip < 0) {
			dst += std::min<unsigned>(remainingWidth, -remainingLeftClip);
			remainingWidth += remainingLeftClip;
		}
		while (remainingLeftClip > 0) {
			BlitCommand cmd = ClxGetBlitCommand(src.begin);
			if (static_cast<int_fast16_t>(cmd.length) > remainingLeftClip) {
				const auto overshoot = static_cast<int>(cmd.length - remainingLeftClip);
				cmd.length = std::min<unsigned>(remainingWidth, overshoot);
				blitFn(cmd, dst, src.begin + 1 + remainingLeftClip);
				dst += cmd.length;
				remainingWidth -= overshoot;
				src.begin = cmd.srcEnd;
				break;
			}
			src.begin = cmd.srcEnd;
			remainingLeftClip -= cmd.length;
		}
		while (remainingWidth > 0) {
			BlitCommand cmd = ClxGetBlitCommand(src.begin);
			const unsigned unclippedLength = cmd.length;
			cmd.length = std::min<unsigned>(remainingWidth, cmd.length);
			blitFn(cmd, dst, src.begin + 1);
			src.begin = cmd.srcEnd;
			dst += cmd.length;
			remainingWidth -= unclippedLength; // result can be negative
		}

		// `remainingWidth` can be negative, in which case it is the amount of pixels
		// that the source has overran the line.
		remainingWidth += clipX.right;
		SkipSize skipSize;
		if (remainingWidth > 0) {
			skipSize.xOffset = static_cast<int_fast16_t>(src.width) - remainingWidth;
			src.begin = SkipRestOfLineWithOverrun(
			    src.begin, static_cast<int_fast16_t>(src.width), skipSize);
		} else {
			skipSize = GetSkipSize(remainingWidth, static_cast<int_fast16_t>(src.width));
		}
		xOffset = skipSize.xOffset;
		dst -= dstPitch * skipSize.wholeLines + clipX.width;
	}
}

template <typename BlitFn>
void DoRenderBackwards(
    const Surface &out, Point position, const uint8_t *src, size_t srcSize,
    unsigned srcWidth, unsigned srcHeight, BlitFn &&blitFn)
{
	if (position.y < 0 || position.y + 1 >= static_cast<int>(out.h() + srcHeight))
		return;
	const ClipX clipX = CalculateClipX(position.x, srcWidth, out);
	if (clipX.width <= 0)
		return;
	RenderSrc srcForBackwards { src, src + srcSize, static_cast<uint_fast16_t>(srcWidth) };
	if (static_cast<std::size_t>(clipX.width) == srcWidth) {
		DoRenderBackwardsClipY(
		    out, position, srcForBackwards, std::forward<BlitFn>(blitFn));
	} else {
		DoRenderBackwardsClipXY(
		    out, position, srcForBackwards, clipX, std::forward<BlitFn>(blitFn));
	}
}

template <bool North, bool West, bool South, bool East>
DVL_ALWAYS_INLINE DVL_ATTRIBUTE_HOT void RenderOutlineForPixel(uint8_t *dst, int dstPitch, uint8_t color)
{
	if (North)
		dst[-dstPitch] = color;
	if (West)
		dst[-1] = color;
	if (East)
		dst[1] = color;
	if (South)
		dst[dstPitch] = color;
}

template <bool North, bool West, bool South, bool East, bool SkipColorIndexZero = true>
DVL_ALWAYS_INLINE DVL_ATTRIBUTE_HOT void RenderOutlineForPixel(uint8_t *dst, int dstPitch, uint8_t srcColor, uint8_t color)
{
	if (SkipColorIndexZero && srcColor == 0)
		return;
	RenderOutlineForPixel<North, West, South, East>(dst, dstPitch, color);
}

template <bool North, bool West, bool South, bool East>
DVL_ALWAYS_INLINE DVL_ATTRIBUTE_HOT void RenderOutlineForPixels(uint8_t *dst, int dstPitch, int width, uint8_t color)
{
	if (North)
		std::memset(dst - dstPitch, color, width);

	if (West && East)
		std::memset(dst - 1, color, width + 2);
	else if (West)
		std::memset(dst - 1, color, width);
	else if (East)
		std::memset(dst + 1, color, width);

	if (South)
		std::memset(dst + dstPitch, color, width);
}

template <bool North, bool West, bool South, bool East, bool SkipColorIndexZero>
DVL_ALWAYS_INLINE DVL_ATTRIBUTE_HOT void RenderOutlineForPixels(uint8_t *dst, int dstPitch, int width, const uint8_t *src, uint8_t color)
{
	if (SkipColorIndexZero) {
		while (width-- > 0)
			RenderOutlineForPixel<North, West, South, East>(dst++, dstPitch, *src++, color);
	} else {
		RenderOutlineForPixels<North, West, South, East>(dst, dstPitch, width, color);
	}
}

template <bool Fill, bool North, bool West, bool South, bool East, bool SkipColorIndexZero>
void RenderClxOutlinePixelsCheckFirstColumn(
    uint8_t *dst, int dstPitch, int dstX,
    const uint8_t *src, uint8_t width, uint8_t color)
{
	if (dstX == -1) {
		if (Fill) {
			RenderOutlineForPixel</*North=*/false, /*West=*/false, /*South=*/false, East>(
			    dst++, dstPitch, color);
		} else {
			RenderOutlineForPixel</*North=*/false, /*West=*/false, /*South=*/false, East, SkipColorIndexZero>(
			    dst++, dstPitch, *src++, color);
		}
		--width;
	}
	if (width > 0) {
		if (Fill) {
			RenderOutlineForPixel<North, /*West=*/false, South, East>(dst++, dstPitch, color);
		} else {
			RenderOutlineForPixel<North, /*West=*/false, South, East, SkipColorIndexZero>(dst++, dstPitch, *src++, color);
		}
		--width;
	}
	if (width > 0) {
		if (Fill) {
			RenderOutlineForPixels<North, West, South, East>(dst, dstPitch, width, color);
		} else {
			RenderOutlineForPixels<North, West, South, East, SkipColorIndexZero>(dst, dstPitch, width, src, color);
		}
	}
}

template <bool Fill, bool North, bool West, bool South, bool East, bool SkipColorIndexZero>
void RenderClxOutlinePixelsCheckLastColumn(
    uint8_t *dst, int dstPitch, int dstX, int dstW,
    const uint8_t *src, uint8_t width, uint8_t color)
{
	const bool lastPixel = dstX != dstW;
	const bool oobPixel = dstX + width == dstW + 1;
	const int numSpecialPixels = (lastPixel ? 1 : 0) + (oobPixel ? 1 : 0);
	if (width > numSpecialPixels) {
		width -= numSpecialPixels;
		if (Fill) {
			RenderOutlineForPixels<North, West, South, East>(dst, dstPitch, width, color);
		} else {
			RenderOutlineForPixels<North, West, South, East, SkipColorIndexZero>(dst, dstPitch, width, src, color);
			src += width;
		}
		dst += width;
	}
	if (lastPixel) {
		if (Fill) {
			RenderOutlineForPixel<North, West, South, /*East=*/false>(dst++, dstPitch, color);
		} else {
			RenderOutlineForPixel<North, West, South, /*East=*/false, SkipColorIndexZero>(dst++, dstPitch, *src++, color);
		}
	}
	if (oobPixel) {
		if (Fill) {
			RenderOutlineForPixel</*North=*/false, West, /*South=*/false, /*East=*/false>(dst, dstPitch, color);
		} else {
			RenderOutlineForPixel</*North=*/false, West, /*South=*/false, /*East=*/false, SkipColorIndexZero>(dst, dstPitch, *src, color);
		}
	}
}

template <bool Fill, bool North, bool West, bool South, bool East, bool SkipColorIndexZero, bool CheckFirstColumn, bool CheckLastColumn>
void RenderClxOutlinePixels(
    uint8_t *dst, int dstPitch, int dstX, int dstW,
    const uint8_t *src, uint8_t width, uint8_t color)
{
	if (SkipColorIndexZero && Fill && *src == 0)
		return;

	if (CheckFirstColumn && dstX <= 0) {
		RenderClxOutlinePixelsCheckFirstColumn<Fill, North, West, South, East, SkipColorIndexZero>(
		    dst, dstPitch, dstX, src, width, color);
	} else if (CheckLastColumn && dstX + width >= dstW) {
		RenderClxOutlinePixelsCheckLastColumn<Fill, North, West, South, East, SkipColorIndexZero>(
		    dst, dstPitch, dstX, dstW, src, width, color);
	} else if (Fill) {
		RenderOutlineForPixels<North, West, South, East>(dst, dstPitch, width, color);
	} else {
		RenderOutlineForPixels<North, West, South, East, SkipColorIndexZero>(dst, dstPitch, width, src, color);
	}
}

template <bool North, bool West, bool South, bool East, bool SkipColorIndexZero,
    bool ClipWidth = false, bool CheckFirstColumn = false, bool CheckLastColumn = false>
const uint8_t *RenderClxOutlineRowClipped( // NOLINT(readability-function-cognitive-complexity)
    const Surface &out, Point position, const uint8_t *src, std::size_t srcWidth,
    ClipX clipX, uint8_t color, SkipSize &skipSize)
{
	int_fast16_t remainingWidth = clipX.width;
	uint8_t v;

	auto *dst = &out[position];
	const auto dstPitch = out.pitch();

	const auto renderPixels = [&](bool fill, uint8_t w) {
		if (fill) {
			RenderClxOutlinePixels</*Fill=*/true, North, West, South, East, SkipColorIndexZero, CheckFirstColumn, CheckLastColumn>(
			    dst, dstPitch, position.x, out.w(), src, w, color);
			++src;
		} else {
			RenderClxOutlinePixels</*Fill=*/false, North, West, South, East, SkipColorIndexZero, CheckFirstColumn, CheckLastColumn>(
			    dst, dstPitch, position.x, out.w(), src, w, color);
			src += v;
		}
		dst += w;
	};

	if (ClipWidth) {
		auto remainingLeftClip = clipX.left - skipSize.xOffset;
		if (skipSize.xOffset > clipX.left) {
			position.x += static_cast<int>(skipSize.xOffset - clipX.left);
			dst += skipSize.xOffset - clipX.left;
		}
		while (remainingLeftClip > 0) {
			v = static_cast<uint8_t>(*src++);
			if (IsClxOpaque(v)) {
				const bool fill = IsClxOpaqueFill(v);
				v = fill ? GetClxOpaqueFillWidth(v) : GetClxOpaquePixelsWidth(v);
				if (v > remainingLeftClip) {
					const uint8_t overshoot = v - remainingLeftClip;
					renderPixels(fill, overshoot);
					position.x += overshoot;
				} else {
					src += fill ? 1 : v;
				}
			} else {
				if (v > remainingLeftClip) {
					const uint8_t overshoot = v - remainingLeftClip;
					dst += overshoot;
					position.x += overshoot;
				}
			}
			remainingLeftClip -= v;
		}
		remainingWidth += remainingLeftClip;
	} else {
		position.x += static_cast<int>(skipSize.xOffset);
		dst += skipSize.xOffset;
		remainingWidth -= skipSize.xOffset;
	}

	while (remainingWidth > 0) {
		v = static_cast<uint8_t>(*src++);
		if (IsClxOpaque(v)) {
			const bool fill = IsClxOpaqueFill(v);
			v = fill ? GetClxOpaqueFillWidth(v) : GetClxOpaquePixelsWidth(v);
			renderPixels(fill, ClipWidth ? std::min(remainingWidth, static_cast<int_fast16_t>(v)) : v);
		} else {
			dst += v;
		}
		remainingWidth -= v;
		position.x += v;
	}

	if (ClipWidth) {
		remainingWidth += clipX.right;
		if (remainingWidth > 0) {
			skipSize.xOffset = static_cast<int_fast16_t>(srcWidth) - remainingWidth;
			return SkipRestOfLineWithOverrun(src, static_cast<int_fast16_t>(srcWidth), skipSize);
		}
	}
	skipSize = GetSkipSize(remainingWidth, srcWidth);

	return src;
}

template <bool SkipColorIndexZero>
void RenderClxOutlineClippedY(const Surface &out, Point position, RenderSrc src, // NOLINT(readability-function-cognitive-complexity)
    uint8_t color)
{
	// Skip the bottom clipped lines.
	const int dstHeight = out.h();
	SkipSize skipSize = { 0, SkipLinesForRenderBackwardsWithOverrun(position, src, dstHeight) };
	if (src.begin == src.end)
		return;

	const ClipX clipX = { 0, 0, static_cast<decltype(ClipX {}.width)>(src.width) };

	if (position.y == dstHeight) {
		// After-bottom line - can only draw north.
		src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/false, /*South=*/false, /*East=*/false, SkipColorIndexZero>(
		    out, position, src.begin, src.width, clipX, color, skipSize);
		position.y -= static_cast<int>(skipSize.wholeLines);
	}
	if (src.begin == src.end)
		return;

	if (position.y + 1 == dstHeight) {
		// Bottom line - cannot draw south.
		src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/true, /*South=*/false, /*East=*/true, SkipColorIndexZero>(
		    out, position, src.begin, src.width, clipX, color, skipSize);
		position.y -= static_cast<int>(skipSize.wholeLines);
	}

	while (position.y > 0 && src.begin != src.end) {
		src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/true, /*South=*/true, /*East=*/true, SkipColorIndexZero>(
		    out, position, src.begin, src.width, clipX, color, skipSize);
		position.y -= static_cast<int>(skipSize.wholeLines);
	}
	if (src.begin == src.end)
		return;

	if (position.y == 0) {
		src.begin = RenderClxOutlineRowClipped</*North=*/false, /*West=*/true, /*South=*/true, /*East=*/true, SkipColorIndexZero>(
		    out, position, src.begin, src.width, clipX, color, skipSize);
		position.y -= static_cast<int>(skipSize.wholeLines);
	}
	if (src.begin == src.end)
		return;

	if (position.y == -1) {
		// Special case: the top of the sprite is 1px below the last line, render just the outline above.
		RenderClxOutlineRowClipped</*North=*/false, /*West=*/false, /*South=*/true, /*East=*/false, SkipColorIndexZero>(
		    out, position, src.begin, src.width, clipX, color, skipSize);
	}
}

template <bool SkipColorIndexZero>
void RenderClxOutlineClippedXY(const Surface &out, Point position, RenderSrc src, // NOLINT(readability-function-cognitive-complexity)
    uint8_t color)
{
	// Skip the bottom clipped lines.
	const int dstHeight = out.h();
	SkipSize skipSize = { 0, SkipLinesForRenderBackwardsWithOverrun(position, src, dstHeight) };
	if (src.begin == src.end)
		return;

	ClipX clipX = CalculateClipX(position.x, src.width, out);
	if (clipX.width < 0)
		return;
	if (clipX.left > 0) {
		--clipX.left, ++clipX.width;
	} else if (clipX.right > 0) {
		--clipX.right, ++clipX.width;
	}
	position.x += static_cast<int>(clipX.left);

	if (position.y == dstHeight) {
		// After-bottom line - can only draw north.
		if (position.x <= 0) {
			src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/false, /*South=*/false, /*East=*/false, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/true, /*CheckLastColumn=*/false>(out, position, src.begin, src.width, clipX, color, skipSize);
		} else if (position.x + clipX.width >= out.w()) {
			src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/false, /*South=*/false, /*East=*/false, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/false, /*CheckLastColumn=*/true>(out, position, src.begin, src.width, clipX, color, skipSize);
		} else {
			src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/false, /*South=*/false, /*East=*/false, SkipColorIndexZero,
			    /*ClipWidth=*/true>(out, position, src.begin, src.width, clipX, color, skipSize);
		}
		position.y -= static_cast<int>(skipSize.wholeLines);
	}
	if (src.begin == src.end)
		return;

	if (position.y + 1 == dstHeight) {
		// Bottom line - cannot draw south.
		if (position.x <= 0) {
			src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/true, /*South=*/false, /*East=*/true, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/true, /*CheckLastColumn=*/false>(
			    out, position, src.begin, src.width, clipX, color, skipSize);
		} else if (position.x + clipX.width >= out.w()) {
			src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/true, /*South=*/false, /*East=*/true, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/false, /*CheckLastColumn=*/true>(
			    out, position, src.begin, src.width, clipX, color, skipSize);
		} else {
			src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/true, /*South=*/false, /*East=*/true, SkipColorIndexZero,
			    /*ClipWidth=*/true>(
			    out, position, src.begin, src.width, clipX, color, skipSize);
		}
		position.y -= static_cast<int>(skipSize.wholeLines);
	}

	if (position.x <= 0) {
		while (position.y > 0 && src.begin != src.end) {
			src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/true, /*South=*/true, /*East=*/true, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/true, /*CheckLastColumn=*/false>(
			    out, position, src.begin, src.width, clipX, color, skipSize);
			position.y -= static_cast<int>(skipSize.wholeLines);
		}
	} else if (position.x + clipX.width >= out.w()) {
		while (position.y > 0 && src.begin != src.end) {
			src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/true, /*South=*/true, /*East=*/true, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/false, /*CheckLastColumn=*/true>(
			    out, position, src.begin, src.width, clipX, color, skipSize);
			position.y -= static_cast<int>(skipSize.wholeLines);
		}
	} else {
		while (position.y > 0 && src.begin != src.end) {
			src.begin = RenderClxOutlineRowClipped</*North=*/true, /*West=*/true, /*South=*/true, /*East=*/true, SkipColorIndexZero,
			    /*ClipWidth=*/true>(
			    out, position, src.begin, src.width, clipX, color, skipSize);
			position.y -= static_cast<int>(skipSize.wholeLines);
		}
	}
	if (src.begin == src.end)
		return;

	if (position.y == 0) {
		if (position.x <= 0) {
			src.begin = RenderClxOutlineRowClipped</*North=*/false, /*West=*/true, /*South=*/true, /*East=*/true, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/true, /*CheckLastColumn=*/false>(
			    out, position, src.begin, src.width, clipX, color, skipSize);
		} else if (position.x + clipX.width >= out.w()) {
			src.begin = RenderClxOutlineRowClipped</*North=*/false, /*West=*/true, /*South=*/true, /*East=*/true, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/false, /*CheckLastColumn=*/true>(
			    out, position, src.begin, src.width, clipX, color, skipSize);
		} else {
			src.begin = RenderClxOutlineRowClipped</*North=*/false, /*West=*/true, /*South=*/true, /*East=*/true, SkipColorIndexZero,
			    /*ClipWidth=*/true>(
			    out, position, src.begin, src.width, clipX, color, skipSize);
		}
		position.y -= static_cast<int>(skipSize.wholeLines);
	}
	if (src.begin == src.end)
		return;

	if (position.y == -1) {
		// Before-top line - can only draw south.
		if (position.x <= 0) {
			src.begin = RenderClxOutlineRowClipped</*North=*/false, /*West=*/false, /*South=*/true, /*East=*/false, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/true, /*CheckLastColumn=*/false>(out, position, src.begin, src.width, clipX, color, skipSize);
		} else if (position.x + clipX.width >= out.w()) {
			src.begin = RenderClxOutlineRowClipped</*North=*/false, /*West=*/false, /*South=*/true, /*East=*/false, SkipColorIndexZero,
			    /*ClipWidth=*/true, /*CheckFirstColumn=*/false, /*CheckLastColumn=*/true>(out, position, src.begin, src.width, clipX, color, skipSize);
		} else {
			src.begin = RenderClxOutlineRowClipped</*North=*/false, /*West=*/false, /*South=*/true, /*East=*/false, SkipColorIndexZero,
			    /*ClipWidth=*/true>(out, position, src.begin, src.width, clipX, color, skipSize);
		}
	}
}

template <bool SkipColorIndexZero>
void RenderClxOutline(const Surface &out, Point position, const uint8_t *src, std::size_t srcSize,
    std::size_t srcWidth, uint8_t color)
{
	RenderSrc srcForBackwards { src, src + srcSize, static_cast<uint_fast16_t>(srcWidth) };
	if (position.x > 0 && position.x + static_cast<int>(srcWidth) < static_cast<int>(out.w())) {
		RenderClxOutlineClippedY<SkipColorIndexZero>(out, position, srcForBackwards, color);
	} else {
		RenderClxOutlineClippedXY<SkipColorIndexZero>(out, position, srcForBackwards, color);
	}
}

void ClxApplyTrans(ClxSprite sprite, const uint8_t *trn)
{
	// A bit of a hack but this is the only place in the code where we need mutable sprites.
	auto *dst = const_cast<uint8_t *>(sprite.pixelData());
	uint16_t remaining = sprite.pixelDataSize();
	while (remaining != 0) {
		uint8_t val = *dst++;
		--remaining;
		if (!IsClxOpaque(val))
			continue;
		if (IsClxOpaqueFill(val)) {
			--remaining;
			*dst = trn[*dst];
			dst++;
		} else {
			val = GetClxOpaquePixelsWidth(val);
			remaining -= val;
			while (val-- > 0) {
				*dst = trn[*dst];
				dst++;
			}
		}
	}
}

constexpr int kSlayerMaxGridW = 144;
constexpr int kSlayerMaxGridH = 144;
constexpr size_t kSlayerMaxDirFrames = 64;
constexpr size_t kSlayerMaxBloodQueue = 4096;

struct SlayerGrid {
	uint8_t color[kSlayerMaxGridH][kSlayerMaxGridW];
	uint8_t opaque[kSlayerMaxGridH][kSlayerMaxGridW]; // 0=transparent, 1=opaque, 2=visited, 3=blood
};

inline bool IsCrimsonOrOrangeArmor(uint8_t c) noexcept
{
	return (c >= 167 && c <= 173) || (c >= 213 && c <= 239) || (c >= 136 && c <= 143) || (c >= 155 && c <= 159);
}

inline bool IsPaleBareSkin(uint8_t c) noexcept
{
	return (c >= 160 && c <= 163) || (c >= 208 && c <= 211) || c == 152;
}

inline bool IsRedBloodCandidate(uint8_t c) noexcept
{
	return (c >= 136 && c <= 143) || (c >= 224 && c <= 239);
}

inline bool IsFireSparkOrFlame(uint8_t c) noexcept
{
	return (c >= 144 && c <= 154) || (c >= 208 && c <= 215) || (c >= 224 && c <= 231) || (c >= 136 && c <= 139);
}

inline uint8_t LookupLightGoldShoulder(uint8_t c, bool &matched) noexcept
{
	matched = true;
	switch (c) {
	case 212:
	case 213:
		return 194;
	case 165:
	case 167:
	case 214:
	case 215:
	case 216:
		return 195;
	case 166:
	case 168:
	case 169:
	case 217:
	case 218:
		return 196;
	case 157:
	case 170:
	case 171:
	case 219:
		return 203;
	case 158:
	case 172:
	case 220:
		return 204;
	case 173:
	case 221:
		return 205;
	case 222:
		return 206;
	default:
		matched = false;
		return c;
	}
}

int DecodeSlayerClxGrid(ClxSprite sprite, int width, int height, SlayerGrid &grid) noexcept
{
	for (int ry = 0; ry < height; ++ry) {
		std::memset(grid.opaque[ry], 0, static_cast<size_t>(width));
	}

	int fireSparkCount = 0;
	const uint8_t *src = sprite.pixelData();
	uint16_t remaining = sprite.pixelDataSize();
	int x = 0;
	int y = height - 1;
	while (remaining != 0 && y >= 0) {
		const uint8_t val = *src++;
		--remaining;
		if (!IsClxOpaque(val)) {
			x += val;
			while (x >= width) {
				x -= width;
				--y;
			}
			continue;
		}
		if (IsClxOpaqueFill(val)) {
			if (remaining == 0)
				break;
			const uint8_t fillW = GetClxOpaqueFillWidth(val);
			const uint8_t color = *src++;
			--remaining;
			const bool isSpark = (color >= 144 && color <= 150);
			for (uint8_t k = 0; k < fillW && y >= 0; ++k) {
				grid.color[y][x] = color;
				grid.opaque[y][x] = 1;
				if (isSpark)
					++fireSparkCount;
				++x;
				if (x >= width) {
					x -= width;
					--y;
				}
			}
		} else {
			const uint8_t pixW = GetClxOpaquePixelsWidth(val);
			if (pixW > remaining)
				break;
			remaining -= pixW;
			for (uint8_t k = 0; k < pixW && y >= 0; ++k) {
				const uint8_t color = *src++;
				grid.color[y][x] = color;
				grid.opaque[y][x] = 1;
				if (color >= 144 && color <= 150)
					++fireSparkCount;
				++x;
				if (x >= width) {
					x -= width;
					--y;
				}
			}
		}
	}
	return fireSparkCount;
}

inline bool IsOpaqueNonShadow(const SlayerGrid &grid, int x, int y) noexcept
{
	return grid.opaque[y][x] != 0 && grid.color[y][x] != 0;
}

bool IsHeavySolidShinZero(const SlayerGrid &grid, int width, int height, int rx, int ry) noexcept
{
	bool hasUp = false;
	const int upLo = std::max(0, ry - 6);
	for (int ny = upLo; ny < ry; ++ny) {
		if (IsOpaqueNonShadow(grid, rx, ny)) {
			hasUp = true;
			break;
		}
	}
	if (!hasUp)
		return false;

	bool hasDown = false;
	const int dnHi = std::min(height - 1, ry + 6);
	for (int ny = ry + 1; ny <= dnHi; ++ny) {
		if (IsOpaqueNonShadow(grid, rx, ny)) {
			hasDown = true;
			break;
		}
	}
	if (!hasDown)
		return false;

	const int y0 = std::max(0, ry - 1);
	const int y1 = std::min(height - 1, ry + 1);
	const int x0 = std::max(0, rx - 1);
	const int x1 = std::min(width - 1, rx + 1);
	for (int ny = y0; ny <= y1; ++ny) {
		for (int nx = x0; nx <= x1; ++nx) {
			if (IsOpaqueNonShadow(grid, nx, ny))
				return true;
		}
	}
	return false;
}

void FindSlayerFrameCrown(const SlayerGrid &grid, int width, int height, int armorTier, int &outTopY, int &outCenterX, int &outFeetBotY) noexcept
{
	const int cxLo = std::max(0, width / 2 - 18);
	const int cxHi = std::min(width - 1, width / 2 + 18);

	int feetBotY = -1;
	for (int ry = height - 1; ry >= 0; --ry) {
		for (int rx = cxLo; rx <= cxHi; ++rx) {
			if (IsOpaqueNonShadow(grid, rx, ry)) {
				const uint8_t c = grid.color[ry][rx];
				if (!(c >= 144 && c <= 159)) {
					feetBotY = ry;
					break;
				}
			}
		}
		if (feetBotY >= 0)
			break;
	}
	if (feetBotY < 0)
		feetBotY = height - 1;
	outFeetBotY = feetBotY;

	const int upperY = (height * 62) / 100;
	int helmTopY = -1;
	for (int ry = 0; ry < upperY; ++ry) {
		int solidCount = 0;
		for (int rx = cxLo; rx <= cxHi; ++rx) {
			if (!IsOpaqueNonShadow(grid, rx, ry))
				continue;
			const uint8_t c = grid.color[ry][rx];
			if (!(c >= 240 && c <= 250) && !IsFireSparkOrFlame(c))
				++solidCount;
		}
		if (solidCount >= 3) {
			helmTopY = ry;
			break;
		}
	}
	if (helmTopY < 0) {
		outTopY = -1;
		outCenterX = width / 2;
		return;
	}

	const int scanLo = std::max({ 0, helmTopY - 1, feetBotY - 69 });
	const int scanHi = std::min({ upperY, helmTopY + (armorTier == 2 ? 16 : 11), feetBotY - 46 });
	if (scanLo >= scanHi) {
		outTopY = -1;
		outCenterX = width / 2;
		return;
	}

	const bool isHeavy = (armorTier == 2);
	std::array<int, kSlayerMaxGridH> rowCnt {};
	std::array<int, kSlayerMaxGridH> rowXSum {};
	for (int ry = scanLo; ry < scanHi; ++ry) {
		for (int rx = cxLo; rx <= cxHi; ++rx) {
			if (!IsOpaqueNonShadow(grid, rx, ry))
				continue;
			const uint8_t c = grid.color[ry][rx];
			const bool isMarker = (c >= 167 && c <= 172)
			    || (isHeavy && ((c >= 225 && c <= 238) || (c >= 137 && c <= 142)));
			if (isMarker) {
				rowCnt[static_cast<size_t>(ry)]++;
				rowXSum[static_cast<size_t>(ry)] += rx;
			}
		}
	}

	int htop = -1;
	for (int ry = scanLo; ry < scanHi; ++ry) {
		if (rowCnt[static_cast<size_t>(ry)] >= 2) {
			htop = ry;
			break;
		}
	}
	if (htop < 0) {
		for (int ry = scanLo; ry < scanHi; ++ry) {
			if (rowCnt[static_cast<size_t>(ry)] >= 1) {
				htop = ry;
				break;
			}
		}
	}
	if (htop < 0) {
		outTopY = -1;
		outCenterX = width / 2;
		return;
	}

	int sx = 0;
	int cx = 0;
	const int sampleEnd = std::min(scanHi, htop + 5);
	for (int ry = htop; ry < sampleEnd; ++ry) {
		sx += rowXSum[static_cast<size_t>(ry)];
		cx += rowCnt[static_cast<size_t>(ry)];
	}
	outTopY = htop;
	outCenterX = (cx > 0) ? (sx / cx) : (width / 2);
}

void MarkSlayerDeathBloodPools(SlayerGrid &grid, int width, int height) noexcept
{
	int botY = -1;
	for (int ry = height - 1; ry >= 0 && botY < 0; --ry) {
		for (int rx = 0; rx < width; ++rx) {
			if (IsOpaqueNonShadow(grid, rx, ry)) {
				botY = ry;
				break;
			}
		}
	}
	if (botY < 0)
		botY = height - 1;

	std::array<uint16_t, kSlayerMaxBloodQueue> comp {};
	for (int ry = 0; ry < height; ++ry) {
		for (int rx = 0; rx < width; ++rx) {
			if (grid.opaque[ry][rx] != 1)
				continue;
			const uint8_t seedCol = grid.color[ry][rx];
			if (!IsRedBloodCandidate(seedCol))
				continue;

			size_t compLen = 0;
			size_t qHead = 0;
			bool has142 = (seedCol == 142);
			grid.opaque[ry][rx] = 2;
			comp[compLen++] = static_cast<uint16_t>((ry << 8) | rx);

			while (qHead < compLen) {
				const uint16_t cur = comp[qHead++];
				const int cy = static_cast<int>(cur >> 8);
				const int cx = static_cast<int>(cur & 0xFFU);
				for (int dy = -1; dy <= 1; ++dy) {
					const int ny = cy + dy;
					if (ny < 0 || ny >= height)
						continue;
					for (int dx = -1; dx <= 1; ++dx) {
						const int nx = cx + dx;
						if (nx < 0 || nx >= width || grid.opaque[ny][nx] != 1)
							continue;
						const uint8_t nc = grid.color[ny][nx];
						if (!IsRedBloodCandidate(nc))
							continue;
						grid.opaque[ny][nx] = 2;
						if (nc == 142)
							has142 = true;
						if (compLen < kSlayerMaxBloodQueue)
							comp[compLen++] = static_cast<uint16_t>((ny << 8) | nx);
					}
				}
			}

			if ((has142 && compLen >= 12) || (seedCol == 142 && compLen <= 5 && ry >= botY - 22)) {
				for (size_t k = 0; k < compLen; ++k) {
					const int py = static_cast<int>(comp[k] >> 8);
					const int px = static_cast<int>(comp[k] & 0xFFU);
					grid.opaque[py][px] = 3;
				}
			}
		}
	}
}

uint8_t MapSlayerPixel(
    const SlayerGrid &grid, int width, int height, int rx, int ry, uint8_t c,
    const uint8_t *headTrn, const uint8_t *bodyTrn,
    int armorTier, bool isDeath, bool suppressHeavyFlameHeadBox,
    int hairTopY, int headYMin, int headYMax, int headXMin, int headXMax, int hairCenterX, int kneeY) noexcept
{
	if (c == 0) {
		if (armorTier == 2 && IsHeavySolidShinZero(grid, width, height, rx, ry))
			return 254;
		return 0;
	}

	if (isDeath) {
		if (grid.opaque[ry][rx] == 3)
			return c;
		if (hairTopY >= 0 && ry >= headYMin && ry <= headYMax && rx >= headXMin && rx <= headXMax)
			return headTrn[c];
		if (armorTier == 2 && IsRedBloodCandidate(c))
			return headTrn[c];
		if ((armorTier == 0 || armorTier == 1) && c == 166) {
			int nbCrim = 0;
			const int y0 = std::max(0, ry - 1);
			const int y1 = std::min(height - 1, ry + 1);
			const int x0 = std::max(0, rx - 1);
			const int x1 = std::min(width - 1, rx + 1);
			for (int ny = y0; ny <= y1; ++ny) {
				for (int nx = x0; nx <= x1; ++nx) {
					if ((nx != rx || ny != ry) && IsOpaqueNonShadow(grid, nx, ny) && IsCrimsonOrOrangeArmor(grid.color[ny][nx]))
						++nbCrim;
				}
			}
			return (nbCrim >= 2) ? 182 : 199;
		}
		return bodyTrn[c];
	}

	if (hairTopY >= 0 && ry >= headYMin && ry <= headYMax && rx >= headXMin && rx <= headXMax) {
		if (suppressHeavyFlameHeadBox && ((c >= 136 && c <= 143) || (c >= 152 && c <= 159) || (c >= 224 && c <= 239)))
			return bodyTrn[c];
		return headTrn[c];
	}

	// Light Armor (tier 0) Burnished Gold shoulder pads (anchored to neckline below head box).
	if (armorTier == 0 && hairTopY >= 0 && ry > headYMax && ry <= hairTopY + 15
	    && rx >= hairCenterX - 10 && rx <= hairCenterX + 10) {
		bool isGoldCandidate = false;
		const uint8_t goldCol = LookupLightGoldShoulder(c, isGoldCandidate);
		if (isGoldCandidate) {
			if (IsCrimsonOrOrangeArmor(c))
				return goldCol;
			int nbCrim = 0;
			const int y0 = std::max(0, ry - 1);
			const int y1 = std::min(height - 1, ry + 1);
			const int x0 = std::max(0, rx - 1);
			const int x1 = std::min(width - 1, rx + 1);
			for (int ny = y0; ny <= y1; ++ny) {
				for (int nx = x0; nx <= x1; ++nx) {
					if ((nx != rx || ny != ry) && IsOpaqueNonShadow(grid, nx, ny) && IsCrimsonOrOrangeArmor(grid.color[ny][nx]))
						++nbCrim;
				}
			}
			if (nbCrim >= 2)
				return goldCol;
		}
	}

	// Spatial disambiguation of shared skin/armor highlight & anti-aliased seam indices on Light & Medium.
	if ((armorTier == 0 || armorTier == 1) && (c == 164 || c == 165 || c == 166 || c == 212)) {
		if (ry >= kneeY)
			return (c == 164 || c == 212) ? 181 : 182;

		int nbCrim = 0;
		int nbSkin = 0;
		const int y0 = std::max(0, ry - 1);
		const int y1 = std::min(height - 1, ry + 1);
		const int x0 = std::max(0, rx - 1);
		const int x1 = std::min(width - 1, rx + 1);
		for (int ny = y0; ny <= y1; ++ny) {
			for (int nx = x0; nx <= x1; ++nx) {
				if (nx == rx && ny == ry)
					continue;
				if (!IsOpaqueNonShadow(grid, nx, ny))
					continue;
				const uint8_t nc = grid.color[ny][nx];
				if (IsCrimsonOrOrangeArmor(nc))
					++nbCrim;
				else if (IsPaleBareSkin(nc))
					++nbSkin;
			}
		}
		if (c == 166)
			return (nbCrim >= 2) ? 182 : 199;
		if ((c == 165 || c == 212) && nbCrim >= 2 && nbSkin == 0)
			return (c == 212) ? 180 : 181;
		if (c == 165 && nbCrim >= 3 && nbSkin <= 2)
			return 199;
	}

	return bodyTrn[c];
}

void RewriteSlayerSpriteInPlace(
    ClxSprite sprite, const SlayerGrid &grid, int width, int height,
    const uint8_t *headTrn, const uint8_t *bodyTrn,
    int armorTier, bool isDeath, bool suppressHeavyFlameHeadBox,
    int hairTopY, int hairCenterX, int headHeight, int feetBotY) noexcept
{
	const int headYMin = (hairTopY >= 0) ? std::max(0, hairTopY - 1) : -1;
	const int headYMax = (hairTopY >= 0) ? (hairTopY + headHeight) : -1;
	const int headXMin = hairCenterX - 10;
	const int headXMax = hairCenterX + 10;
	const int kneeY = feetBotY - 22;

	auto *dst = const_cast<uint8_t *>(sprite.pixelData());
	uint16_t remaining = sprite.pixelDataSize();
	int x = 0;
	int y = height - 1;
	while (remaining != 0 && y >= 0) {
		const uint8_t val = *dst++;
		--remaining;
		if (!IsClxOpaque(val)) {
			x += val;
			while (x >= width) {
				x -= width;
				--y;
			}
			continue;
		}
		if (IsClxOpaqueFill(val)) {
			if (remaining == 0)
				break;
			const uint8_t fillW = GetClxOpaqueFillWidth(val);
			--remaining;
			const uint8_t c = *dst;
			if (c == 0) {
				if (armorTier == 2 && fillW <= 3) {
					bool allShin = true;
					for (uint8_t k = 0; k < fillW; ++k) {
						if (x + k >= width || !IsHeavySolidShinZero(grid, width, height, x + k, y)) {
							allShin = false;
							break;
						}
					}
					if (allShin)
						*dst = 254;
				}
			} else {
				const int midX = std::min(width - 1, x + static_cast<int>(fillW) / 2);
				*dst = MapSlayerPixel(
				    grid, width, height, midX, y, c,
				    headTrn, bodyTrn, armorTier, isDeath, suppressHeavyFlameHeadBox,
				    hairTopY, headYMin, headYMax, headXMin, headXMax, hairCenterX, kneeY);
			}
			++dst;
			x += fillW;
			while (x >= width) {
				x -= width;
				--y;
			}
		} else {
			const uint8_t pixW = GetClxOpaquePixelsWidth(val);
			if (pixW > remaining)
				break;
			remaining -= pixW;
			for (uint8_t k = 0; k < pixW && y >= 0; ++k) {
				*dst = MapSlayerPixel(
				    grid, width, height, x, y, *dst,
				    headTrn, bodyTrn, armorTier, isDeath, suppressHeavyFlameHeadBox,
				    hairTopY, headYMin, headYMax, headXMin, headXMax, hairCenterX, kneeY);
				++dst;
				++x;
				if (x >= width) {
					x -= width;
					--y;
				}
			}
		}
	}
}

void ClxApplySlayerListTrans(ClxSpriteList list, const uint8_t *headTrn, const uint8_t *bodyTrn, int headHeight, int armorTier, bool isDeath)
{
	SlayerGrid grid {};

	if (isDeath) {
		size_t frameIdx = 0;
		for (ClxSprite sprite : list) {
			const int width = static_cast<int>(sprite.width());
			const int height = static_cast<int>(sprite.height());
			if (width <= 0 || height <= 0 || width > kSlayerMaxGridW || height > kSlayerMaxGridH) {
				ClxApplyTrans(sprite, (armorTier == 2) ? headTrn : bodyTrn);
				++frameIdx;
				continue;
			}
			DecodeSlayerClxGrid(sprite, width, height, grid);
			int htop = -1;
			int hcx = width / 2;
			int feetBotY = height - 1;
			if (frameIdx <= 6) {
				FindSlayerFrameCrown(grid, width, height, armorTier, htop, hcx, feetBotY);
			}
			MarkSlayerDeathBloodPools(grid, width, height);
			RewriteSlayerSpriteInPlace(
			    sprite, grid, width, height, headTrn, bodyTrn,
			    armorTier, /*isDeath=*/true, /*suppressHeavyFlameHeadBox=*/false,
			    htop, hcx, headHeight, feetBotY);
			++frameIdx;
		}
		return;
	}

	std::array<int, kSlayerMaxDirFrames> crownY {};
	std::array<int, kSlayerMaxDirFrames> crownX {};
	std::array<int, kSlayerMaxDirFrames> feetY {};
	std::array<int, kSlayerMaxDirFrames> validY {};
	size_t frameCount = 0;
	size_t validCount = 0;

	for (ClxSprite sprite : list) {
		if (frameCount >= kSlayerMaxDirFrames)
			break;
		const int width = static_cast<int>(sprite.width());
		const int height = static_cast<int>(sprite.height());
		if (width <= 0 || height <= 0 || width > kSlayerMaxGridW || height > kSlayerMaxGridH) {
			crownY[frameCount] = -1;
			crownX[frameCount] = width / 2;
			feetY[frameCount] = height - 1;
			++frameCount;
			continue;
		}
		DecodeSlayerClxGrid(sprite, width, height, grid);
		int cy = -1;
		int cx = width / 2;
		int fb = height - 1;
		FindSlayerFrameCrown(grid, width, height, armorTier, cy, cx, fb);
		crownY[frameCount] = cy;
		crownX[frameCount] = cx;
		feetY[frameCount] = fb;
		if (cy >= 0)
			validY[validCount++] = cy;
		++frameCount;
	}

	if (validCount > 0) {
		std::sort(validY.begin(), validY.begin() + validCount);
		const int medianY = validY[validCount / 2];
		for (size_t i = 0; i < frameCount; ++i) {
			if (crownY[i] >= 0 && std::abs(crownY[i] - medianY) > 8)
				crownY[i] = -1;
		}
		for (size_t i = 0; i < frameCount; ++i) {
			if (crownY[i] < 0) {
				for (size_t dist = 1; dist < frameCount; ++dist) {
					if (i >= dist && crownY[i - dist] >= 0) {
						crownY[i] = crownY[i - dist];
						crownX[i] = crownX[i - dist];
						break;
					}
					if (i + dist < frameCount && crownY[i + dist] >= 0) {
						crownY[i] = crownY[i + dist];
						crownX[i] = crownX[i + dist];
						break;
					}
				}
			}
		}
	}

	size_t fIdx = 0;
	for (ClxSprite sprite : list) {
		const int width = static_cast<int>(sprite.width());
		const int height = static_cast<int>(sprite.height());
		if (fIdx >= frameCount || width <= 0 || height <= 0 || width > kSlayerMaxGridW || height > kSlayerMaxGridH) {
			ClxApplyTrans(sprite, bodyTrn);
			++fIdx;
			continue;
		}
		const int fireSparkCount = DecodeSlayerClxGrid(sprite, width, height, grid);
		const bool suppressHeavyFlameHeadBox = (armorTier == 2 && fireSparkCount >= 16);
		RewriteSlayerSpriteInPlace(
		    sprite, grid, width, height, headTrn, bodyTrn,
		    armorTier, /*isDeath=*/false, suppressHeavyFlameHeadBox,
		    crownY[fIdx], crownX[fIdx], headHeight, feetY[fIdx]);
		++fIdx;
	}
}

} // namespace

void ClxApplyTrans(ClxSpriteList list, const uint8_t *trn)
{
	for (ClxSprite sprite : list) {
		ClxApplyTrans(sprite, trn);
	}
}

void ClxApplyTrans(ClxSpriteSheet sheet, const uint8_t *trn)
{
	for (ClxSpriteList list : sheet) {
		ClxApplyTrans(list, trn);
	}
}

void ClxApplySlayerTrans(ClxSpriteSheet sheet, const uint8_t *headTrn, const uint8_t *bodyTrn, int headHeight, int armorTier, bool isDeath)
{
	for (ClxSpriteList list : sheet) {
		ClxApplySlayerListTrans(list, headTrn, bodyTrn, headHeight, armorTier, isDeath);
	}
}

void ClxApplySplitHeadTrans(ClxSpriteSheet sheet, const uint8_t *headTrn, const uint8_t *bodyTrn, int headHeight, bool isHeavyTier)
{
	ClxApplySlayerTrans(sheet, headTrn, bodyTrn, headHeight, isHeavyTier ? 2 : 0, /*isDeath=*/false);
}

std::pair<int, int> ClxMeasureSolidHorizontalBounds(ClxSprite clx)
{
	const uint8_t *src = clx.pixelData();
	const uint8_t *end = src + clx.pixelDataSize();
	const uint16_t width = clx.width();

	int xBegin = width;
	int xEnd = 0;
	int xCur = 0;
	while (src < end) {
		while (xCur < width) {
			auto val = *src++;
			if (!IsClxOpaque(val)) {
				xCur += val;
				continue;
			}
			if (IsClxOpaqueFill(val)) {
				val = GetClxOpaqueFillWidth(val);
				++src;
			} else {
				val = GetClxOpaquePixelsWidth(val);
				src += val;
			}
			xBegin = std::min(xBegin, xCur);
			xCur += val;
			xEnd = std::max(xEnd, xCur);
		}
		while (xCur >= width)
			xCur -= width;
		if (xBegin == 0 && xEnd == width)
			break;
	}
	return { xBegin, xEnd };
}

#ifdef DEBUG_CLX
std::string ClxDescribe(ClxSprite clx)
{
	std::string out = StrCat(
	    "CLX sprite: ", clx.width(), "x", clx.height(), " pixelDataSize=", clx.pixelDataSize(),
	    "b\n\n"
	    "command | width | bytes | color(s)\n"
	    "--------|------:|------:|---------\n");
	const uint8_t *src = clx.pixelData();
	const uint8_t *end = src + clx.pixelDataSize();
	while (src < end) {
		BlitCommand cmd = ClxGetBlitCommand(src);
		switch (cmd.type) {
		case BlitType::Transparent:
			out.append(fmt::format("Transp. | {:>5} | {:>5} |\n", cmd.length, cmd.srcEnd - src));
			break;
		case BlitType::Fill:
			out.append(fmt::format("Fill    | {:>5} | {:>5} | {}\n", cmd.length, cmd.srcEnd - src, cmd.color));
			break;
		case BlitType::Pixels:
			out.append(fmt::format("Pixels  | {:>5} | {:>5} | {}\n", cmd.length, cmd.srcEnd - src, fmt::join(src + 1, src + 1 + cmd.length, " ")));
			break;
		}
		src = cmd.srcEnd;
	}
	return out;
}
#endif // DEBUG_CLX

void ClxDraw(const Surface &out, Point position, ClxSprite clx)
{
	if (DVL_UNLIKELY(IsReliquaryMistClxCaptureActive())) {
		ReliquaryMistCaptureClxSprite(out, position, clx);
	}
	DoRenderBackwards(out, position, clx.pixelData(), clx.pixelDataSize(), clx.width(), clx.height(), BlitDirect {});
}

void ClxDrawTRN(const Surface &out, Point position, ClxSprite clx, const uint8_t *trn)
{
	if (DVL_UNLIKELY(IsReliquaryMistClxCaptureActive())) {
		ReliquaryMistCaptureClxSprite(out, position, clx);
	}
	DoRenderBackwards(out, position, clx.pixelData(), clx.pixelDataSize(), clx.width(), clx.height(), BlitWithMap { trn });
}

void ClxDrawBlendedTRN(const Surface &out, Point position, ClxSprite clx, const uint8_t *trn)
{
	if (DVL_UNLIKELY(IsReliquaryMistClxCaptureActive())) {
		ReliquaryMistCaptureClxSprite(out, position, clx);
	}
	DoRenderBackwards(out, position, clx.pixelData(), clx.pixelDataSize(), clx.width(), clx.height(), BlitBlendedWithMap { trn });
}

void ClxDrawOutline(const Surface &out, uint8_t col, Point position, ClxSprite clx)
{
	if (DVL_UNLIKELY(IsReliquaryMistUiCaptureActive())) {
		ReliquaryMistCaptureClxOutline(out, position, clx, /*skipColorZero=*/false);
	}
	RenderClxOutline</*SkipColorIndexZero=*/false>(out, position, clx.pixelData(), clx.pixelDataSize(), clx.width(), col);
}

void ClxDrawOutlineSkipColorZero(const Surface &out, uint8_t col, Point position, ClxSprite clx)
{
	if (DVL_UNLIKELY(IsReliquaryMistUiCaptureActive())) {
		ReliquaryMistCaptureClxOutline(out, position, clx, /*skipColorZero=*/true);
	}
	RenderClxOutline</*SkipColorIndexZero=*/true>(out, position, clx.pixelData(), clx.pixelDataSize(), clx.width(), col);
}

} // namespace devilution
