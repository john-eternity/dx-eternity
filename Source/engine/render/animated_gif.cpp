#include "engine/render/animated_gif.hpp"

#include <algorithm>
#include <climits>
#include <cstring>
#include <string>
#include <vector>

#include "engine/assets.hpp"
#include "engine/surface.hpp"
#include "utils/paths.h"
#include "utils/surface_to_clx.hpp"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#define STBI_NO_STDIO
#define STBI_ONLY_GIF
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace devilution {
namespace {

constexpr std::size_t kMaxGifFileBytes = 64u * 1024u * 1024u;

bool ReadBytesFromAsset(const char *path, std::vector<uint8_t> &outBytes)
{
	if (path == nullptr || path[0] == '\0')
		return false;

	size_t fileSize = 0;
	AssetHandle handle = OpenAsset(path, fileSize);
	if (!handle.ok() || fileSize == 0 || fileSize > kMaxGifFileBytes)
		return false;

	outBytes.resize(fileSize);
	if (!handle.read(outBytes.data(), fileSize)) {
		outBytes.clear();
		return false;
	}
	return true;
}

bool ReadBytesFromDisk(const std::string &path, std::vector<uint8_t> &outBytes)
{
	if (path.empty())
		return false;

	SDL_RWops *rw = SDL_RWFromFile(path.c_str(), "rb");
	if (rw == nullptr)
		return false;

	const Sint64 sz = SDL_RWsize(rw);
	if (sz <= 0 || static_cast<std::size_t>(sz) > kMaxGifFileBytes) {
		SDL_RWclose(rw);
		return false;
	}

	const std::size_t byteCount = static_cast<std::size_t>(sz);
	outBytes.resize(byteCount);
	const std::size_t readCount = SDL_RWread(rw, outBytes.data(), 1, byteCount);
	SDL_RWclose(rw);
	if (readCount != byteCount) {
		outBytes.clear();
		return false;
	}
	return true;
}

uint8_t FindClosestPaletteIndex(const SDL_Color palette[256], uint8_t r, uint8_t g, uint8_t b, uint8_t transparentColor)
{
	uint8_t bestIndex = (transparentColor == 0) ? 1 : 0;
	int bestDist = INT_MAX;
	for (int i = 0; i < 256; ++i) {
		if (static_cast<uint8_t>(i) == transparentColor)
			continue;
		const int dr = static_cast<int>(r) - static_cast<int>(palette[i].r);
		const int dg = static_cast<int>(g) - static_cast<int>(palette[i].g);
		const int db = static_cast<int>(b) - static_cast<int>(palette[i].b);
		const int dist = dr * dr + dg * dg + db * db;
		if (dist < bestDist) {
			bestDist = dist;
			bestIndex = static_cast<uint8_t>(i);
			if (dist == 0)
				break;
		}
	}
	return bestIndex;
}

} // namespace

AnimatedGifAsset::~AnimatedGifAsset()
{
	ReleaseTextures();
}

AnimatedGifAsset::AnimatedGifAsset(AnimatedGifAsset &&other) noexcept
    : width_(other.width_)
    , height_(other.height_)
    , frameCount_(other.frameCount_)
    , currentFrame_(other.currentFrame_)
    , lastFrameTick_(other.lastFrameTick_)
    , totalDurationMs_(other.totalDurationMs_)
    , playbackStarted_(other.playbackStarted_)
    , rgbaFrames_(std::move(other.rgbaFrames_))
    , frameDelaysMs_(std::move(other.frameDelaysMs_))
    , textures_(std::move(other.textures_))
{
	other.width_ = 0;
	other.height_ = 0;
	other.frameCount_ = 0;
	other.currentFrame_ = 0;
	other.lastFrameTick_ = 0;
	other.totalDurationMs_ = 0;
	other.playbackStarted_ = false;
	other.textures_.clear();
}

AnimatedGifAsset &AnimatedGifAsset::operator=(AnimatedGifAsset &&other) noexcept
{
	if (this == &other)
		return *this;

	ReleaseTextures();
	width_ = other.width_;
	height_ = other.height_;
	frameCount_ = other.frameCount_;
	currentFrame_ = other.currentFrame_;
	lastFrameTick_ = other.lastFrameTick_;
	totalDurationMs_ = other.totalDurationMs_;
	playbackStarted_ = other.playbackStarted_;
	rgbaFrames_ = std::move(other.rgbaFrames_);
	frameDelaysMs_ = std::move(other.frameDelaysMs_);
	textures_ = std::move(other.textures_);

	other.width_ = 0;
	other.height_ = 0;
	other.frameCount_ = 0;
	other.currentFrame_ = 0;
	other.lastFrameTick_ = 0;
	other.totalDurationMs_ = 0;
	other.playbackStarted_ = false;
	other.textures_.clear();
	return *this;
}

bool AnimatedGifAsset::LoadFromAsset(const char *mpqBackslashPath, const char *slashPath)
{
	Clear();

	std::vector<uint8_t> rawBytes;
	// Highest priority: dx-eternity.mpq via DevilutionX asset loader
	if (ReadBytesFromAsset(mpqBackslashPath, rawBytes)) {
		if (LoadFromMemory(rawBytes.data(), rawBytes.size()))
			return true;
		rawBytes.clear();
	}
	if (slashPath != nullptr && (mpqBackslashPath == nullptr || std::strcmp(mpqBackslashPath, slashPath) != 0)) {
		if (ReadBytesFromAsset(slashPath, rawBytes)) {
			if (LoadFromMemory(rawBytes.data(), rawBytes.size()))
				return true;
			rawBytes.clear();
		}
	}

	// Fallback: loose files relative to working dir / exe dir / assets dir
	const char *relPath = (slashPath != nullptr && slashPath[0] != '\0') ? slashPath : mpqBackslashPath;
	if (relPath != nullptr && relPath[0] != '\0') {
		std::vector<std::string> diskCandidates;
		diskCandidates.emplace_back(relPath);
		diskCandidates.emplace_back(std::string("misc/") + relPath);
		if (!paths::BasePath().empty())
			diskCandidates.push_back(paths::BasePath() + relPath);
		if (!paths::AssetsPath().empty())
			diskCandidates.push_back(paths::AssetsPath() + relPath);

		for (const std::string &candidate : diskCandidates) {
			if (ReadBytesFromDisk(candidate, rawBytes)) {
				if (LoadFromMemory(rawBytes.data(), rawBytes.size()))
					return true;
				rawBytes.clear();
			}
		}
	}

	return false;
}

bool AnimatedGifAsset::LoadFromMemory(const uint8_t *data, std::size_t size)
{
	Clear();
	if (data == nullptr || size == 0 || size > static_cast<std::size_t>(INT_MAX))
		return false;

	int *delays = nullptr;
	int w = 0;
	int h = 0;
	int frames = 0;
	int comp = 0;

	stbi_uc *pixels = stbi_load_gif_from_memory(
	    data,
	    static_cast<int>(size),
	    &delays,
	    &w,
	    &h,
	    &frames,
	    &comp,
	    4);
	if (pixels == nullptr || w <= 0 || h <= 0 || frames <= 0) {
		if (pixels != nullptr)
			stbi_image_free(pixels);
		if (delays != nullptr)
			stbi_image_free(delays);
		return false;
	}

	const std::size_t frameStride = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u;
	const std::size_t totalBytes = frameStride * static_cast<std::size_t>(frames);

	width_ = w;
	height_ = h;
	frameCount_ = static_cast<std::size_t>(frames);
	rgbaFrames_.assign(pixels, pixels + totalBytes);

	frameDelaysMs_.resize(frameCount_, DefaultFrameDelayMs);
	uint64_t totalDur = 0;
	for (std::size_t i = 0; i < frameCount_; ++i) {
		uint32_t d = DefaultFrameDelayMs;
		if (delays != nullptr && delays[i] > static_cast<int>(MinEmbeddedDelayMs)) {
			d = static_cast<uint32_t>(delays[i]);
		}
		frameDelaysMs_[i] = d;
		totalDur += d;
	}
	totalDurationMs_ = static_cast<uint32_t>(std::min<uint64_t>(totalDur, static_cast<uint64_t>(UINT32_MAX)));

	stbi_image_free(pixels);
	if (delays != nullptr)
		stbi_image_free(delays);

	currentFrame_ = 0;
	lastFrameTick_ = 0;
	playbackStarted_ = false;
	return true;
}

void AnimatedGifAsset::Clear()
{
	ReleaseTextures();
	width_ = 0;
	height_ = 0;
	frameCount_ = 0;
	currentFrame_ = 0;
	lastFrameTick_ = 0;
	totalDurationMs_ = 0;
	playbackStarted_ = false;
	rgbaFrames_.clear();
	frameDelaysMs_.clear();
}

bool AnimatedGifAsset::UploadTextures(SDL_Renderer *renderer)
{
	ReleaseTextures();
	if (!IsLoaded() || renderer == nullptr)
		return false;

	textures_.reserve(frameCount_);
	const int pitch = width_ * 4;
	for (std::size_t i = 0; i < frameCount_; ++i) {
		const uint8_t *framePtr = GetFramePixels(i);
		if (framePtr == nullptr) {
			ReleaseTextures();
			return false;
		}
		SDL_Texture *tex = SDL_CreateTexture(
		    renderer,
		    SDL_PIXELFORMAT_RGBA32,
		    SDL_TEXTUREACCESS_STATIC,
		    width_,
		    height_);
		if (tex == nullptr) {
			ReleaseTextures();
			return false;
		}
		if (SDL_UpdateTexture(tex, nullptr, framePtr, pitch) != 0) {
			SDL_DestroyTexture(tex);
			ReleaseTextures();
			return false;
		}
		SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
		SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
#endif
		textures_.push_back(tex);
	}
	return true;
}

void AnimatedGifAsset::ReleaseTextures()
{
	for (SDL_Texture *tex : textures_) {
		if (tex != nullptr)
			SDL_DestroyTexture(tex);
	}
	textures_.clear();
}

OptionalOwnedClxSpriteList AnimatedGifAsset::BuildClxSpriteList(
    const SDL_Color palette[256],
    int maxTargetHeight,
    uint8_t transparentColor) const
{
	if (!IsLoaded() || palette == nullptr)
		return std::nullopt;

	int dstW = width_;
	int dstH = height_;
	if (maxTargetHeight > 0 && dstH > maxTargetHeight) {
		dstW = std::max(1, (dstW * maxTargetHeight) / dstH);
		dstH = maxTargetHeight;
	}

	const int totalH = dstH * static_cast<int>(frameCount_);
	if (dstW <= 0 || totalH <= 0)
		return std::nullopt;

	OwnedSurface palSurface(dstW, totalH);
	for (std::size_t f = 0; f < frameCount_; ++f) {
		const uint8_t *framePixels = GetFramePixels(f);
		if (framePixels == nullptr)
			return std::nullopt;

		const int yBase = static_cast<int>(f) * dstH;
		for (int y = 0; y < dstH; ++y) {
			const int srcY = (height_ == dstH) ? y : (y * height_) / dstH;
			const uint8_t *rowPtr = framePixels + (static_cast<std::size_t>(srcY) * static_cast<std::size_t>(width_) * 4u);
			for (int x = 0; x < dstW; ++x) {
				const int srcX = (width_ == dstW) ? x : (x * width_) / dstW;
				const uint8_t *px = rowPtr + (static_cast<std::size_t>(srcX) * 4u);
				const uint8_t a = px[3];
				if (a < 128) {
					palSurface[{ x, yBase + y }] = transparentColor;
				} else {
					palSurface[{ x, yBase + y }] = FindClosestPaletteIndex(palette, px[0], px[1], px[2], transparentColor);
				}
			}
		}
	}

	return SurfaceToClx(palSurface, static_cast<unsigned>(frameCount_), transparentColor);
}

SDL_Surface *AnimatedGifAsset::CreateSdlSurfaceForFrame(std::size_t frameIndex) const
{
	const uint8_t *framePixels = GetFramePixels(frameIndex);
	if (framePixels == nullptr)
		return nullptr;

	SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, width_, height_, 32, SDL_PIXELFORMAT_RGBA32);
	if (surf == nullptr)
		return nullptr;

	if (SDL_MUSTLOCK(surf))
		SDL_LockSurface(surf);
	const std::size_t rowBytes = static_cast<std::size_t>(width_) * 4u;
	auto *dst = static_cast<uint8_t *>(surf->pixels);
	for (int y = 0; y < height_; ++y) {
		std::memcpy(
		    dst + (static_cast<std::size_t>(y) * static_cast<std::size_t>(surf->pitch)),
		    framePixels + (static_cast<std::size_t>(y) * rowBytes),
		    rowBytes);
	}
	if (SDL_MUSTLOCK(surf))
		SDL_UnlockSurface(surf);
	return surf;
}

void AnimatedGifAsset::ResetPlayback(uint32_t nowTicksMs)
{
	currentFrame_ = 0;
	lastFrameTick_ = nowTicksMs;
	playbackStarted_ = (nowTicksMs != 0);
}

bool AnimatedGifAsset::Update(uint32_t nowTicksMs)
{
	if (!IsAnimated())
		return false;

	if (!playbackStarted_) {
		playbackStarted_ = true;
		lastFrameTick_ = nowTicksMs;
		currentFrame_ = 0;
		return false;
	}

	uint32_t elapsed = nowTicksMs - lastFrameTick_;
	if (elapsed < frameDelaysMs_[currentFrame_])
		return false;

	const std::size_t prevFrame = currentFrame_;
	if (totalDurationMs_ > 0 && elapsed >= totalDurationMs_) {
		elapsed %= totalDurationMs_;
	}

	std::size_t steps = 0;
	while (elapsed >= frameDelaysMs_[currentFrame_] && steps < frameCount_) {
		elapsed -= frameDelaysMs_[currentFrame_];
		currentFrame_ = (currentFrame_ + 1) % frameCount_;
		++steps;
	}
	lastFrameTick_ = nowTicksMs - elapsed;
	return currentFrame_ != prevFrame;
}

uint32_t AnimatedGifAsset::TimeUntilNextFrameMs(uint32_t nowTicksMs) const
{
	if (!IsAnimated())
		return UINT32_MAX;

	if (!playbackStarted_)
		return frameDelaysMs_.empty() ? DefaultFrameDelayMs : frameDelaysMs_[0];

	const uint32_t delay = frameDelaysMs_[currentFrame_];
	const uint32_t elapsed = nowTicksMs - lastFrameTick_;
	if (elapsed >= delay)
		return 0u;
	return delay - elapsed;
}

uint32_t AnimatedGifAsset::FrameDelayMs(std::size_t frameIndex) const
{
	if (frameIndex >= frameDelaysMs_.size())
		return DefaultFrameDelayMs;
	return frameDelaysMs_[frameIndex];
}

const uint8_t *AnimatedGifAsset::GetFramePixels(std::size_t frameIndex) const
{
	if (!IsLoaded() || frameIndex >= frameCount_)
		return nullptr;
	const std::size_t frameStride = static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 4u;
	return rgbaFrames_.data() + (frameIndex * frameStride);
}

SDL_Texture *AnimatedGifAsset::GetCurrentTexture() const
{
	return GetFrameTexture(currentFrame_);
}

SDL_Texture *AnimatedGifAsset::GetFrameTexture(std::size_t frameIndex) const
{
	if (frameIndex >= textures_.size())
		return nullptr;
	return textures_[frameIndex];
}

} // namespace devilution
