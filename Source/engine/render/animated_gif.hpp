#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <SDL.h>

#include "engine/clx_sprite.hpp"
#include "utils/stdcompat/optional.hpp"

namespace devilution {

/**
 * @brief Zero-dependency animated GIF loader & playback helper (~15 FPS fallback).
 *
 * Supports both SDL2 hardware texture rendering (for the widescreen Eternity Lobby)
 * and CPU RGBA32 / palette-quantized CLX sprite list rendering (for classic
 * DiabloUI menus such as Main Menu focus icons).
 */
class AnimatedGifAsset {
public:
	static constexpr uint32_t DefaultFrameDelayMs = 67u; // ~15 FPS matching Diablo 1 flame cadence
	static constexpr uint32_t ZeroDelayFallbackMs = 100u; // Standard 100ms fallback when GIF encodes 0ms delay
	static constexpr uint32_t MinFrameDelayMs = 20u; // Minimum clamped frame delay (max 50 FPS)
	static constexpr uint32_t MinEmbeddedDelayMs = 10u;
	static constexpr int MaxDimension = 4096;
	static constexpr std::size_t MaxFrameCount = 1024u;

	AnimatedGifAsset() = default;
	~AnimatedGifAsset();

	AnimatedGifAsset(const AnimatedGifAsset &) = delete;
	AnimatedGifAsset &operator=(const AnimatedGifAsset &) = delete;

	AnimatedGifAsset(AnimatedGifAsset &&other) noexcept;
	AnimatedGifAsset &operator=(AnimatedGifAsset &&other) noexcept;

	/**
	 * @brief Loads a GIF from MPQ assets (dx-eternity.mpq highest priority) with
	 *        optional loose-file disk fallback. Non-fatal if missing or 0-byte.
	 */
	bool LoadFromAsset(const char *mpqBackslashPath, const char *slashPath = nullptr);

	/**
	 * @brief Loads a custom drop-in GIF override using deterministic search order:
	 *        1. PrefPath/<relCandidates...>
	 *        2. BasePath/<relCandidates...>
	 *        3. AssetsPath/<relCandidates...>
	 *        4. Working directory <relCandidates...>
	 *        5. MPQ archives (<mpqCandidates...>)
	 *        If a loose override file exists on disk at the highest-priority match
	 *        but is empty, truncated, or corrupt, immediately fails cleanly for stock fallback.
	 */
	bool LoadFromOverridePaths(
	    const char *const *relSlashCandidates,
	    std::size_t relCandidateCount,
	    const char *const *mpqCandidates = nullptr,
	    std::size_t mpqCandidateCount = 0);

	/**
	 * @brief Decodes all RGBA32 frames and per-frame delays from a memory buffer,
	 *        handling GIF87a/GIF89a global/local palettes, transparency, and
	 *        frame disposal methods (none, restore to background, restore to previous).
	 */
	bool LoadFromMemory(const uint8_t *data, std::size_t size);

	/**
	 * @brief Releases GPU textures, cached scaled frames, and CPU decoded pixel frames.
	 */
	void Clear();

	/**
	 * @brief Uploads all decoded RGBA32 frames into cached SDL_Textures.
	 *        Safe to re-call after SDL_RENDER_DEVICE_RESET / SDL_RENDER_TARGETS_RESET.
	 */
	bool UploadTextures(SDL_Renderer *renderer);

	/**
	 * @brief Destroys cached SDL_Textures while keeping decoded RGBA32 frames in RAM.
	 */
	void ReleaseTextures();

	/**
	 * @brief Drops cached SDL_Texture handles without calling SDL_DestroyTexture.
	 *        Used when the owning SDL_Renderer has already been destroyed.
	 */
	void DetachTextures() noexcept;

	/**
	 * @brief Quantizes all decoded RGBA32 frames to the given 256-color palette
	 *        and packs them into a multi-frame OwnedClxSpriteList for classic DiabloUI.
	 */
	[[nodiscard]] OptionalOwnedClxSpriteList BuildClxSpriteList(
	    const SDL_Color palette[256],
	    int maxTargetHeight = 0,
	    uint8_t transparentColor = 250) const;

	/**
	 * @brief Creates a standalone RGBA32 SDL_Surface copy for a specific frame.
	 *        Caller owns and must SDL_FreeSurface() the returned surface.
	 */
	[[nodiscard]] SDL_Surface *CreateSdlSurfaceForFrame(std::size_t frameIndex) const;

	/**
	 * @brief Composites the current RGBA32 frame with full 24-bit color and 8-bit alpha
	 *        centered horizontally on dstSurface and vertically inside [slotTopY, slotTopY + slotHeight),
	 *        scaling down proportionally only if the GIF exceeds maxWidth x slotHeight.
	 * @param fadeLevel Brightness multiplier in [0, 256] (256 = full brightness).
	 * @return The destination rectangle drawn on dstSurface (empty if not drawn).
	 */
	SDL_Rect CompositeCurrentFrameToSurface(
	    SDL_Surface *dstSurface,
	    int slotTopY,
	    int maxWidth,
	    int slotHeight,
	    uint16_t fadeLevel = 256);

	/**
	 * @brief Resets frame cursor and playback clock.
	 */
	void ResetPlayback(uint32_t nowTicksMs = 0);

	/**
	 * @brief Advances animation based on current SDL tick timestamp.
	 * @return true if the displayed frame index changed.
	 */
	bool Update(uint32_t nowTicksMs);

	/**
	 * @brief Returns milliseconds remaining until the next frame transition,
	 *        or UINT32_MAX if not animated (<= 1 frame).
	 */
	[[nodiscard]] uint32_t TimeUntilNextFrameMs(uint32_t nowTicksMs) const;

	[[nodiscard]] bool IsLoaded() const
	{
		return width_ > 0 && height_ > 0 && frameCount_ > 0 && !rgbaFrames_.empty();
	}

	[[nodiscard]] bool IsAnimated() const
	{
		return IsLoaded() && frameCount_ > 1;
	}

	[[nodiscard]] int Width() const { return width_; }
	[[nodiscard]] int Height() const { return height_; }
	[[nodiscard]] int VisibleMinY() const { return visibleMinY_; }
	[[nodiscard]] int VisibleMaxY() const { return visibleMaxY_; }
	[[nodiscard]] std::size_t FrameCount() const { return frameCount_; }
	[[nodiscard]] std::size_t CurrentFrame() const { return currentFrame_; }

	[[nodiscard]] uint32_t FrameDelayMs(std::size_t frameIndex) const;
	[[nodiscard]] const uint8_t *GetFramePixels(std::size_t frameIndex) const;

	[[nodiscard]] SDL_Texture *GetCurrentTexture() const;
	[[nodiscard]] SDL_Texture *GetFrameTexture(std::size_t frameIndex) const;

private:
	const uint8_t *GetOrBuildScaledFramePixels(std::size_t frameIndex, int targetW, int targetH);

	int width_ = 0;
	int height_ = 0;
	int visibleMinY_ = 0;
	int visibleMaxY_ = 0;
	std::size_t frameCount_ = 0;
	std::size_t currentFrame_ = 0;
	uint32_t lastFrameTick_ = 0;
	uint32_t totalDurationMs_ = 0;
	bool playbackStarted_ = false;

	std::vector<uint8_t> rgbaFrames_;
	std::vector<uint32_t> frameDelaysMs_;
	std::vector<SDL_Texture *> textures_;

	int scaledWidth_ = 0;
	int scaledHeight_ = 0;
	std::vector<uint8_t> scaledRgbaFrames_;
};

} // namespace devilution
