#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace devilution {

/**
 * @brief Move-only RAII wrapper for GPU texture handles (A3C-02 / A3C-09).
 *        Automatically destroys owned handles on scope exit, prevents double-free
 *        copies, and supports Detach() when the owning renderer was already freed.
 */
template <typename HandleT, void (*DestroyFn)(HandleT)>
struct ManagedTextureHandle {
	HandleT tex = nullptr;
	int w = 0;
	int h = 0;

	ManagedTextureHandle() = default;

	~ManagedTextureHandle()
	{
		Destroy();
	}

	ManagedTextureHandle(const ManagedTextureHandle &) = delete;
	ManagedTextureHandle &operator=(const ManagedTextureHandle &) = delete;

	ManagedTextureHandle(ManagedTextureHandle &&other) noexcept
	    : tex(other.tex)
	    , w(other.w)
	    , h(other.h)
	{
		other.tex = nullptr;
		other.w = 0;
		other.h = 0;
	}

	ManagedTextureHandle &operator=(ManagedTextureHandle &&other) noexcept
	{
		if (this != &other) {
			Destroy();
			tex = other.tex;
			w = other.w;
			h = other.h;
			other.tex = nullptr;
			other.w = 0;
			other.h = 0;
		}
		return *this;
	}

	void Destroy() noexcept
	{
		if (tex != nullptr) {
			DestroyFn(tex);
			tex = nullptr;
		}
		w = 0;
		h = 0;
	}

	void Detach() noexcept
	{
		tex = nullptr;
		w = 0;
		h = 0;
	}
};

/**
 * @brief Bounds-checked ASCII clipboard/text input sanitizer for Eternity Lobby
 *        inputs (A3C-06). Stops scanning immediately once maxLen bytes are collected.
 */
inline std::string FilterLobbyAsciiInput(const char *utf8Text, std::size_t maxLen, bool digitsOnly)
{
	std::string filtered;
	if (utf8Text == nullptr || maxLen == 0)
		return filtered;

	filtered.reserve(maxLen < 256U ? maxLen : 256U);
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(utf8Text);
	     *p != 0 && filtered.size() < maxLen;
	     ++p) {
		if (digitsOnly) {
			if (*p >= '0' && *p <= '9') {
				filtered.push_back(static_cast<char>(*p));
			}
			continue;
		}
		if (*p == '\r' || *p == '\n' || *p == '\t') {
			if (*p == '\r' && *(p + 1) == '\n')
				++p;
			filtered.push_back(' ');
		} else if (*p >= 0x20U && *p <= 0x7EU) {
			filtered.push_back(static_cast<char>(*p));
		}
	}
	return filtered;
}

/**
 * @brief Bounds-checked printable ASCII sanitizer (0x20..0x7E) for the in-game
 *        feedback dialog (A3C-06). Stops scanning immediately once maxChars are collected.
 */
inline std::string FilterFeedbackAsciiInput(const char *raw, std::size_t maxChars)
{
	std::string clean;
	if (raw == nullptr || raw[0] == '\0' || maxChars == 0)
		return clean;

	clean.reserve(maxChars < 256U ? maxChars : 256U);
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(raw);
	     *p != '\0' && clean.size() < maxChars;
	     ++p) {
		const unsigned char ch = *p;
		if (ch == '\r' || ch == '\n' || ch == '\t') {
			if (ch == '\r' && *(p + 1) == '\n')
				++p;
			clean.push_back(' ');
		} else if (ch >= 0x20U && ch <= 0x7EU) {
			clean.push_back(static_cast<char>(ch));
		}
	}
	return clean;
}

/**
 * @brief Computes the union visible vertical pixel bounds [outMinY, outMaxY] across
 *        all decoded RGBA32 frames. A pixel counts as visible when alpha >= 16 AND
 *        (r > 12 || g > 12 || b > 12). Falls back cleanly to [0, height - 1] if empty.
 */
inline void ComputeRgbaFramesVisibleVerticalBounds(
    const uint8_t *rgbaFrames,
    int width,
    int height,
    std::size_t frameCount,
    int &outMinY,
    int &outMaxY) noexcept
{
	if (width <= 0 || height <= 0) {
		outMinY = 0;
		outMaxY = 0;
		return;
	}
	if (rgbaFrames == nullptr || frameCount == 0u) {
		outMinY = 0;
		outMaxY = height - 1;
		return;
	}

	int minY = height;
	int maxY = -1;
	const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u;
	const std::size_t frameStride = rowBytes * static_cast<std::size_t>(height);

	for (std::size_t f = 0; f < frameCount; ++f) {
		const uint8_t *frame = rgbaFrames + (f * frameStride);
		for (int y = 0; y < height; ++y) {
			const uint8_t *row = frame + (static_cast<std::size_t>(y) * rowBytes);
			for (int x = 0; x < width; ++x) {
				const uint8_t *px = row + (static_cast<std::size_t>(x) * 4u);
				if (px[3] >= 16u && (px[0] > 12u || px[1] > 12u || px[2] > 12u)) {
					if (y < minY)
						minY = y;
					if (y > maxY)
						maxY = y;
					break;
				}
			}
		}
	}

	if (minY > maxY) {
		outMinY = 0;
		outMaxY = height - 1;
		return;
	}

	outMinY = minY;
	outMaxY = maxY;
}

/**
 * @brief Computes the destination drawY for an image of height srcHeight rendered at
 *        height drawH so that its visible vertical band [visMinY, visMaxY] is centered
 *        equidistant between slotTopY and (slotTopY + slotHeight), clamped safely so
 *        visible artwork never clips past padY inside the slot.
 */
inline int ComputeVisibleCenteredDrawY(
    int slotTopY,
    int slotHeight,
    int srcHeight,
    int visMinY,
    int visMaxY,
    int drawH,
    int padY = 2) noexcept
{
	if (srcHeight <= 0 || drawH <= 0 || slotHeight <= 0)
		return slotTopY;

	const int clampedMinY = std::clamp(visMinY, 0, srcHeight - 1);
	const int clampedMaxY = std::clamp(visMaxY, clampedMinY, srcHeight - 1);
	const int clampedPadY = std::max(0, padY);

	const float scaleY = static_cast<float>(drawH) / static_cast<float>(srcHeight);
	const float visTopOff = static_cast<float>(clampedMinY) * scaleY;
	const float visBotOff = static_cast<float>(clampedMaxY + 1) * scaleY;
	const float visMidOff = 0.5f * (visTopOff + visBotOff);
	const float slotMidY = static_cast<float>(slotTopY) + 0.5f * static_cast<float>(slotHeight);

	const int idealY = static_cast<int>(std::lround(slotMidY - visMidOff));
	const int minDrawY = static_cast<int>(std::ceil(static_cast<float>(slotTopY + clampedPadY) - visTopOff));
	const int maxDrawY = static_cast<int>(std::floor(static_cast<float>(slotTopY + slotHeight - clampedPadY) - visBotOff));

	if (minDrawY > maxDrawY)
		return idealY;
	return std::clamp(idealY, minDrawY, maxDrawY);
}

} // namespace devilution
