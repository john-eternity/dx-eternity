#include "engine/render/animated_gif.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "DiabloUI/lobby_text_utils.hpp"
#include "engine/assets.hpp"
#include "engine/surface.hpp"
#include "utils/file_util.h"
#include "utils/log.hpp"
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
constexpr std::size_t kMaxDecodedRgbaBytes = 128u * 1024u * 1024u;

std::string NormalizeHostSeparators(const char *path)
{
	if (path == nullptr || path[0] == '\0')
		return {};
	std::string out(path);
#ifdef _WIN32
	std::replace(out.begin(), out.end(), '/', '\\');
#else
	std::replace(out.begin(), out.end(), '\\', '/');
#endif
	return out;
}

std::string JoinHostPath(const std::string &baseDir, const char *relPath)
{
	if (baseDir.empty() || relPath == nullptr || relPath[0] == '\0')
		return {};
	std::string rel = NormalizeHostSeparators(relPath);
	while (!rel.empty() && (rel.front() == '/' || rel.front() == '\\'))
		rel.erase(rel.begin());
	if (rel.empty())
		return {};

	std::string out = baseDir;
	if (out.back() != '/' && out.back() != '\\') {
#ifdef _WIN32
		out.push_back('\\');
#else
		out.push_back('/');
#endif
	}
	out += rel;
	return out;
}

void AddUniquePath(std::vector<std::string> &paths, std::string candidate)
{
	if (candidate.empty())
		return;
	if (std::find(paths.begin(), paths.end(), candidate) == paths.end())
		paths.push_back(std::move(candidate));
}

bool ReadBytesFromAsset(const char *path, std::vector<uint8_t> &outBytes)
{
	if (path == nullptr || path[0] == '\0')
		return false;

	size_t fileSize = 0;
	AssetHandle handle = OpenAsset(path, fileSize);
	if (!handle.ok() || fileSize == 0 || fileSize > kMaxGifFileBytes) {
		SDL_ClearError();
		return false;
	}

	outBytes.resize(fileSize);
	if (!handle.read(outBytes.data(), fileSize)) {
		outBytes.clear();
		SDL_ClearError();
		return false;
	}
	return true;
}

bool ReadBytesFromDisk(const std::string &path, std::vector<uint8_t> &outBytes)
{
	if (path.empty())
		return false;

	SDL_RWops *rw = SDL_RWFromFile(path.c_str(), "rb");
	if (rw == nullptr) {
		SDL_ClearError();
		return false;
	}

	const Sint64 sz = SDL_RWsize(rw);
	if (sz <= 0 || static_cast<std::size_t>(sz) > kMaxGifFileBytes) {
		SDL_RWclose(rw);
		SDL_ClearError();
		return false;
	}

	const std::size_t byteCount = static_cast<std::size_t>(sz);
	outBytes.resize(byteCount);
	const std::size_t readCount = SDL_RWread(rw, outBytes.data(), 1, byteCount);
	SDL_RWclose(rw);
	if (readCount != byteCount) {
		outBytes.clear();
		SDL_ClearError();
		return false;
	}
	return true;
}

bool SkipGifSubBlocks(const uint8_t *data, std::size_t size, std::size_t &pos)
{
	while (true) {
		if (pos >= size)
			return false;
		const uint8_t subLen = data[pos++];
		if (subLen == 0u)
			return true;
		if (size - pos < subLen)
			return false;
		pos += subLen;
	}
}

template <typename T, typename = void>
struct StbiGifHasHistory : std::false_type {};

template <typename T>
struct StbiGifHasHistory<T, std::void_t<decltype(std::declval<T &>().history)>> : std::true_type {};

template <typename GifT>
void AttachStbiGifHistory(GifT &gifState, std::vector<stbi_uc> &history)
{
	if constexpr (StbiGifHasHistory<GifT>::value) {
		std::fill(history.begin(), history.end(), static_cast<stbi_uc>(0));
		gifState.history = history.data();
	} else {
		(void)gifState;
		(void)history;
	}
}

template <typename GifT>
void PopulateStbiGifPalette(GifT &gifState, const uint8_t *activePal, std::size_t activePalEntries, int transparentIndex)
{
	constexpr std::size_t kEntryBytes = sizeof(gifState.pal[0]);
	static_assert(kEntryBytes == 3u || kEntryBytes == 4u, "Unexpected stbi__gif::pal entry size");
	for (std::size_t i = 0u; i < activePalEntries; ++i) {
		if constexpr (kEntryBytes == 4u) {
			gifState.pal[i][2] = activePal[i * 3u + 0u];
			gifState.pal[i][1] = activePal[i * 3u + 1u];
			gifState.pal[i][0] = activePal[i * 3u + 2u];
			gifState.pal[i][3] = (static_cast<int>(i) == transparentIndex) ? 0u : 255u;
		} else {
			(void)transparentIndex;
			gifState.pal[i][0] = activePal[i * 3u + 0u];
			gifState.pal[i][1] = activePal[i * 3u + 1u];
			gifState.pal[i][2] = activePal[i * 3u + 2u];
		}
	}
}

bool DecodeGifRgbaFrames(
    const uint8_t *data,
    std::size_t size,
    int &outWidth,
    int &outHeight,
    std::vector<uint8_t> &outRgbaFrames,
    std::vector<uint32_t> &outFrameDelaysMs)
{
	outWidth = 0;
	outHeight = 0;
	outRgbaFrames.clear();
	outFrameDelaysMs.clear();

	// Minimum GIF stream: 6-byte signature + 7-byte Logical Screen Descriptor + 1-byte trailer
	if (data == nullptr || size < 14u || size > kMaxGifFileBytes)
		return false;

	if (data[0] != 'G' || data[1] != 'I' || data[2] != 'F' || data[3] != '8'
	    || (data[4] != '7' && data[4] != '9') || data[5] != 'a') {
		return false;
	}

	const int canvasW = static_cast<int>(static_cast<uint16_t>(data[6]) | (static_cast<uint16_t>(data[7]) << 8));
	const int canvasH = static_cast<int>(static_cast<uint16_t>(data[8]) | (static_cast<uint16_t>(data[9]) << 8));
	const uint8_t lsdFlags = data[10];

	if (canvasW <= 0 || canvasH <= 0
	    || canvasW > AnimatedGifAsset::MaxDimension
	    || canvasH > AnimatedGifAsset::MaxDimension) {
		return false;
	}

	std::size_t pos = 13u;
	const bool hasGlobalPal = (lsdFlags & 0x80u) != 0u;
	std::size_t globalPalEntries = 0u;
	uint8_t globalPal[256][3] {};
	if (hasGlobalPal) {
		globalPalEntries = static_cast<std::size_t>(2u) << (lsdFlags & 0x07u);
		const std::size_t gctBytes = globalPalEntries * 3u;
		if (size - pos < gctBytes)
			return false;
		std::memcpy(globalPal, data + pos, gctBytes);
		pos += gctBytes;
	}

	const std::size_t canvasRowBytes = static_cast<std::size_t>(canvasW) * 4u;
	const std::size_t frameStride = canvasRowBytes * static_cast<std::size_t>(canvasH);
	if (frameStride == 0u || frameStride > kMaxDecodedRgbaBytes)
		return false;

	std::vector<uint8_t> canvas(frameStride, 0u);
	std::vector<stbi_uc> history(static_cast<std::size_t>(canvasW) * static_cast<std::size_t>(canvasH), 0u);
	std::vector<uint8_t> prevSubRect;
	auto gifState = std::make_unique<stbi__gif>();

	struct GceState {
		uint8_t disposal = 0u;
		int transparentIndex = -1;
		uint32_t rawDelayMs = 0u;
	} gce;

	bool sawTrailer = false;

	while (pos < size) {
		const uint8_t tag = data[pos++];
		if (tag == 0x3Bu) {
			sawTrailer = true;
			break;
		}

		if (tag == 0x21u) {
			if (pos >= size)
				return false;
			const uint8_t extLabel = data[pos++];
			if (extLabel == 0xF9u) {
				if (pos >= size)
					return false;
				const uint8_t blockSize = data[pos++];
				if (blockSize == 0u)
					continue;
				if (size - pos < blockSize)
					return false;
				if (blockSize == 4u) {
					const uint8_t packed = data[pos];
					const uint16_t delayCs = static_cast<uint16_t>(data[pos + 1u])
					    | (static_cast<uint16_t>(data[pos + 2u]) << 8);
					const uint8_t transIdx = data[pos + 3u];
					gce.disposal = static_cast<uint8_t>((packed >> 2) & 0x07u);
					gce.rawDelayMs = static_cast<uint32_t>(delayCs) * 10u;
					gce.transparentIndex = ((packed & 0x01u) != 0u) ? static_cast<int>(transIdx) : -1;
				}
				pos += blockSize;
				if (!SkipGifSubBlocks(data, size, pos))
					return false;
			} else {
				if (!SkipGifSubBlocks(data, size, pos))
					return false;
			}
			continue;
		}

		if (tag == 0x2Cu) {
			if (size - pos < 9u)
				return false;

			const int fx = static_cast<int>(static_cast<uint16_t>(data[pos]) | (static_cast<uint16_t>(data[pos + 1u]) << 8));
			const int fy = static_cast<int>(static_cast<uint16_t>(data[pos + 2u]) | (static_cast<uint16_t>(data[pos + 3u]) << 8));
			const int fw = static_cast<int>(static_cast<uint16_t>(data[pos + 4u]) | (static_cast<uint16_t>(data[pos + 5u]) << 8));
			const int fh = static_cast<int>(static_cast<uint16_t>(data[pos + 6u]) | (static_cast<uint16_t>(data[pos + 7u]) << 8));
			const uint8_t imgFlags = data[pos + 8u];
			pos += 9u;

			if (fw <= 0 || fh <= 0 || fx < 0 || fy < 0 || fx + fw > canvasW || fy + fh > canvasH)
				return false;

			if (outFrameDelaysMs.size() >= AnimatedGifAsset::MaxFrameCount)
				return false;
			if (outRgbaFrames.size() > kMaxDecodedRgbaBytes || frameStride > kMaxDecodedRgbaBytes - outRgbaFrames.size())
				return false;

			uint8_t localPal[256][3] {};
			const uint8_t *activePal = nullptr;
			std::size_t activePalEntries = 0u;
			if ((imgFlags & 0x80u) != 0u) {
				activePalEntries = static_cast<std::size_t>(2u) << (imgFlags & 0x07u);
				const std::size_t lctBytes = activePalEntries * 3u;
				if (size - pos < lctBytes)
					return false;
				std::memcpy(localPal, data + pos, lctBytes);
				pos += lctBytes;
				activePal = &localPal[0][0];
			} else if (hasGlobalPal) {
				activePal = &globalPal[0][0];
				activePalEntries = globalPalEntries;
			} else {
				return false;
			}

			// Validate LZW minimum code size and verify full sub-block chain is non-truncated
			if (pos >= size)
				return false;
			const uint8_t lzwMinCodeSize = data[pos];
			if (lzwMinCodeSize < 2u || lzwMinCodeSize > 8u)
				return false;

			std::size_t scanPos = pos + 1u;
			bool hasRasterSubBlocks = false;
			while (true) {
				if (scanPos >= size)
					return false;
				const uint8_t subLen = data[scanPos++];
				if (subLen == 0u)
					break;
				hasRasterSubBlocks = true;
				if (size - scanPos < subLen)
					return false;
				scanPos += subLen;
			}
			if (!hasRasterSubBlocks || (scanPos - pos) > static_cast<std::size_t>(INT_MAX))
				return false;

			const std::size_t subRowBytes = static_cast<std::size_t>(fw) * 4u;
			if (gce.disposal == 3u) {
				prevSubRect.resize(subRowBytes * static_cast<std::size_t>(fh));
				for (int row = 0; row < fh; ++row) {
					std::memcpy(
					    prevSubRect.data() + static_cast<std::size_t>(row) * subRowBytes,
					    canvas.data() + static_cast<std::size_t>(fy + row) * canvasRowBytes + static_cast<std::size_t>(fx) * 4u,
					    subRowBytes);
				}
			}

			std::memset(gifState.get(), 0, sizeof(*gifState));
			gifState->w = canvasW;
			gifState->h = canvasH;
			gifState->out = canvas.data();
			AttachStbiGifHistory(*gifState, history);
			gifState->line_size = canvasW * 4;
			gifState->start_x = fx * 4;
			gifState->start_y = fy * gifState->line_size;
			gifState->max_x = (fx + fw) * 4;
			gifState->max_y = (fy + fh) * gifState->line_size;
			gifState->cur_x = gifState->start_x;
			gifState->cur_y = gifState->start_y;
			gifState->lflags = imgFlags;
			if ((imgFlags & 0x40u) != 0u) {
				gifState->step = 8 * gifState->line_size;
				gifState->parse = 3;
			} else {
				gifState->step = gifState->line_size;
				gifState->parse = 0;
			}
			PopulateStbiGifPalette(*gifState, activePal, activePalEntries, gce.transparentIndex);
			gifState->color_table = &gifState->pal[0][0];
			gifState->transparent = gce.transparentIndex;

			stbi__context ctx;
			stbi__start_mem(&ctx, data + pos, static_cast<int>(scanPos - pos));
			if (stbi__process_gif_raster(&ctx, gifState.get()) == nullptr)
				return false;

			pos = scanPos;

			outRgbaFrames.insert(outRgbaFrames.end(), canvas.begin(), canvas.end());
			uint32_t delayMs = AnimatedGifAsset::ZeroDelayFallbackMs;
			if (gce.rawDelayMs > 0u)
				delayMs = std::max<uint32_t>(AnimatedGifAsset::MinFrameDelayMs, gce.rawDelayMs);
			outFrameDelaysMs.push_back(delayMs);

			// Apply GIF89a post-frame disposal to canvas before decoding the next frame:
			// 0/1 = keep canvas, 2 = clear sub-rect to transparent background, 3 = restore previous canvas
			if (gce.disposal == 2u) {
				for (int row = 0; row < fh; ++row) {
					std::memset(
					    canvas.data() + static_cast<std::size_t>(fy + row) * canvasRowBytes + static_cast<std::size_t>(fx) * 4u,
					    0,
					    subRowBytes);
				}
			} else if (gce.disposal == 3u) {
				for (int row = 0; row < fh; ++row) {
					std::memcpy(
					    canvas.data() + static_cast<std::size_t>(fy + row) * canvasRowBytes + static_cast<std::size_t>(fx) * 4u,
					    prevSubRect.data() + static_cast<std::size_t>(row) * subRowBytes,
					    subRowBytes);
				}
			}

			// Graphic Control Extension applies strictly to one graphic rendering block
			gce = GceState {};
			continue;
		}

		// Unknown top-level block tag => corrupt/malformed GIF
		return false;
	}

	if (!sawTrailer || outFrameDelaysMs.empty()) {
		outRgbaFrames.clear();
		outFrameDelaysMs.clear();
		return false;
	}

	outWidth = canvasW;
	outHeight = canvasH;
	return true;
}

struct FilterSpan {
	int first = 0;
	int last = 0;
	std::vector<float> weights;
};

std::vector<FilterSpan> BuildAxisFilterSpans(int srcLen, int dstLen)
{
	std::vector<FilterSpan> spans(static_cast<std::size_t>(dstLen));
	const double scale = static_cast<double>(srcLen) / static_cast<double>(dstLen);
	for (int d = 0; d < dstLen; ++d) {
		const double srcStart = static_cast<double>(d) * scale;
		const double srcEnd = std::max(srcStart + 1e-6, static_cast<double>(d + 1) * scale);
		const int i0 = std::clamp(static_cast<int>(std::floor(srcStart)), 0, srcLen - 1);
		const int i1 = std::clamp(static_cast<int>(std::ceil(srcEnd)) - 1, i0, srcLen - 1);
		FilterSpan &span = spans[static_cast<std::size_t>(d)];
		span.first = i0;
		span.last = i1;
		span.weights.resize(static_cast<std::size_t>(i1 - i0 + 1));
		float weightSum = 0.0f;
		for (int s = i0; s <= i1; ++s) {
			const double overlap = std::min(srcEnd, static_cast<double>(s + 1)) - std::max(srcStart, static_cast<double>(s));
			const float w = static_cast<float>(std::max(0.0, overlap));
			span.weights[static_cast<std::size_t>(s - i0)] = w;
			weightSum += w;
		}
		if (weightSum <= 0.0f) {
			span.weights[0] = 1.0f;
		}
	}
	return spans;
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

void WriteMappedPixel(uint8_t *dstRow, int x, int bpp, uint32_t pixelValue)
{
	uint8_t *p = dstRow + x * bpp;
	switch (bpp) {
	case 2: {
		const auto v16 = static_cast<uint16_t>(pixelValue);
		std::memcpy(p, &v16, sizeof(v16));
		break;
	}
	case 3:
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
		p[0] = static_cast<uint8_t>((pixelValue >> 16) & 0xFFu);
		p[1] = static_cast<uint8_t>((pixelValue >> 8) & 0xFFu);
		p[2] = static_cast<uint8_t>(pixelValue & 0xFFu);
#else
		p[0] = static_cast<uint8_t>(pixelValue & 0xFFu);
		p[1] = static_cast<uint8_t>((pixelValue >> 8) & 0xFFu);
		p[2] = static_cast<uint8_t>((pixelValue >> 16) & 0xFFu);
#endif
		break;
	case 4:
		std::memcpy(p, &pixelValue, sizeof(pixelValue));
		break;
	default:
		break;
	}
}

uint32_t ReadMappedPixel(const uint8_t *dstRow, int x, int bpp)
{
	const uint8_t *p = dstRow + x * bpp;
	switch (bpp) {
	case 2: {
		uint16_t v16 = 0;
		std::memcpy(&v16, p, sizeof(v16));
		return v16;
	}
	case 3:
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
		return (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | static_cast<uint32_t>(p[2]);
#else
		return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16);
#endif
	case 4: {
		uint32_t v32 = 0;
		std::memcpy(&v32, p, sizeof(v32));
		return v32;
	}
	default:
		return 0u;
	}
}

} // namespace

AnimatedGifAsset::~AnimatedGifAsset()
{
	ReleaseTextures();
}

AnimatedGifAsset::AnimatedGifAsset(AnimatedGifAsset &&other) noexcept
    : width_(other.width_)
    , height_(other.height_)
    , visibleMinY_(other.visibleMinY_)
    , visibleMaxY_(other.visibleMaxY_)
    , frameCount_(other.frameCount_)
    , currentFrame_(other.currentFrame_)
    , lastFrameTick_(other.lastFrameTick_)
    , totalDurationMs_(other.totalDurationMs_)
    , playbackStarted_(other.playbackStarted_)
    , rgbaFrames_(std::move(other.rgbaFrames_))
    , frameDelaysMs_(std::move(other.frameDelaysMs_))
    , textures_(std::move(other.textures_))
    , scaledWidth_(other.scaledWidth_)
    , scaledHeight_(other.scaledHeight_)
    , scaledRgbaFrames_(std::move(other.scaledRgbaFrames_))
{
	other.width_ = 0;
	other.height_ = 0;
	other.visibleMinY_ = 0;
	other.visibleMaxY_ = 0;
	other.frameCount_ = 0;
	other.currentFrame_ = 0;
	other.lastFrameTick_ = 0;
	other.totalDurationMs_ = 0;
	other.playbackStarted_ = false;
	other.textures_.clear();
	other.scaledWidth_ = 0;
	other.scaledHeight_ = 0;
}

AnimatedGifAsset &AnimatedGifAsset::operator=(AnimatedGifAsset &&other) noexcept
{
	if (this == &other)
		return *this;

	ReleaseTextures();
	width_ = other.width_;
	height_ = other.height_;
	visibleMinY_ = other.visibleMinY_;
	visibleMaxY_ = other.visibleMaxY_;
	frameCount_ = other.frameCount_;
	currentFrame_ = other.currentFrame_;
	lastFrameTick_ = other.lastFrameTick_;
	totalDurationMs_ = other.totalDurationMs_;
	playbackStarted_ = other.playbackStarted_;
	rgbaFrames_ = std::move(other.rgbaFrames_);
	frameDelaysMs_ = std::move(other.frameDelaysMs_);
	textures_ = std::move(other.textures_);
	scaledWidth_ = other.scaledWidth_;
	scaledHeight_ = other.scaledHeight_;
	scaledRgbaFrames_ = std::move(other.scaledRgbaFrames_);

	other.width_ = 0;
	other.height_ = 0;
	other.visibleMinY_ = 0;
	other.visibleMaxY_ = 0;
	other.frameCount_ = 0;
	other.currentFrame_ = 0;
	other.lastFrameTick_ = 0;
	other.totalDurationMs_ = 0;
	other.playbackStarted_ = false;
	other.textures_.clear();
	other.scaledWidth_ = 0;
	other.scaledHeight_ = 0;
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
		AddUniquePath(diskCandidates, NormalizeHostSeparators(relPath));
		AddUniquePath(diskCandidates, JoinHostPath("misc", relPath));
		if (!paths::BasePath().empty())
			AddUniquePath(diskCandidates, JoinHostPath(paths::BasePath(), relPath));
		if (!paths::AssetsPath().empty())
			AddUniquePath(diskCandidates, JoinHostPath(paths::AssetsPath(), relPath));

		for (const std::string &candidate : diskCandidates) {
			if (!FileExists(candidate.c_str()))
				continue;
			if (ReadBytesFromDisk(candidate, rawBytes) && LoadFromMemory(rawBytes.data(), rawBytes.size())) {
				SDL_ClearError();
				return true;
			}
			rawBytes.clear();
		}
	}

	SDL_ClearError();
	return false;
}

bool AnimatedGifAsset::LoadFromOverridePaths(
    const char *const *relSlashCandidates,
    std::size_t relCandidateCount,
    const char *const *mpqCandidates,
    std::size_t mpqCandidateCount)
{
	Clear();
	if (relSlashCandidates == nullptr || relCandidateCount == 0)
		return false;

	std::vector<std::string> diskCandidates;
	const std::string &prefDir = paths::PrefPath();
	const std::string &baseDir = paths::BasePath();
	const std::string &assetsDir = paths::AssetsPath();

	// 1. User preference / override directory (<PrefPath>/ui_art/logo.gif, <PrefPath>/logo.gif)
	for (std::size_t i = 0; i < relCandidateCount; ++i)
		AddUniquePath(diskCandidates, JoinHostPath(prefDir, relSlashCandidates[i]));
	// 2. Executable / game data directory (<BasePath>/ui_art/logo.gif, <BasePath>/logo.gif)
	for (std::size_t i = 0; i < relCandidateCount; ++i)
		AddUniquePath(diskCandidates, JoinHostPath(baseDir, relSlashCandidates[i]));
	// 3. Bundled assets override directory (<AssetsPath>/ui_art/logo.gif, <AssetsPath>/logo.gif)
	for (std::size_t i = 0; i < relCandidateCount; ++i)
		AddUniquePath(diskCandidates, JoinHostPath(assetsDir, relSlashCandidates[i]));
	// 4. Current working directory (ui_art/logo.gif, logo.gif)
	for (std::size_t i = 0; i < relCandidateCount; ++i)
		AddUniquePath(diskCandidates, NormalizeHostSeparators(relSlashCandidates[i]));

	std::vector<uint8_t> rawBytes;
	for (const std::string &candidate : diskCandidates) {
		if (!FileExists(candidate.c_str()))
			continue;
		if (ReadBytesFromDisk(candidate, rawBytes) && LoadFromMemory(rawBytes.data(), rawBytes.size())) {
			SDL_ClearError();
			LogVerbose("Loaded animated GIF override: {}", candidate);
			return true;
		}
		Clear();
		SDL_ClearError();
		LogVerbose("Invalid animated GIF override '{}'; falling back to stock art", candidate);
		return false;
	}

	// 5. Optional MPQ archive fallback (dx-eternity.mpq highest archive priority)
	if (mpqCandidates != nullptr) {
		for (std::size_t i = 0; i < mpqCandidateCount; ++i) {
			if (!ReadBytesFromAsset(mpqCandidates[i], rawBytes))
				continue;
			if (LoadFromMemory(rawBytes.data(), rawBytes.size())) {
				SDL_ClearError();
				return true;
			}
			Clear();
			SDL_ClearError();
			return false;
		}
	}

	SDL_ClearError();
	return false;
}

bool AnimatedGifAsset::LoadFromMemory(const uint8_t *data, std::size_t size)
{
	Clear();
	if (data == nullptr || size == 0 || size > kMaxGifFileBytes)
		return false;

	int w = 0;
	int h = 0;
	std::vector<uint8_t> decodedPixels;
	std::vector<uint32_t> decodedDelays;
	if (!DecodeGifRgbaFrames(data, size, w, h, decodedPixels, decodedDelays))
		return false;

	width_ = w;
	height_ = h;
	frameCount_ = decodedDelays.size();
	rgbaFrames_ = std::move(decodedPixels);
	frameDelaysMs_ = std::move(decodedDelays);
	ComputeRgbaFramesVisibleVerticalBounds(
	    rgbaFrames_.data(),
	    width_,
	    height_,
	    frameCount_,
	    visibleMinY_,
	    visibleMaxY_);

	uint64_t totalDur = 0;
	for (uint32_t d : frameDelaysMs_)
		totalDur += d;
	totalDurationMs_ = static_cast<uint32_t>(std::min<uint64_t>(totalDur, static_cast<uint64_t>(UINT32_MAX)));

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
	visibleMinY_ = 0;
	visibleMaxY_ = 0;
	frameCount_ = 0;
	currentFrame_ = 0;
	lastFrameTick_ = 0;
	totalDurationMs_ = 0;
	playbackStarted_ = false;
	rgbaFrames_.clear();
	rgbaFrames_.shrink_to_fit();
	frameDelaysMs_.clear();
	frameDelaysMs_.shrink_to_fit();
	scaledWidth_ = 0;
	scaledHeight_ = 0;
	scaledRgbaFrames_.clear();
	scaledRgbaFrames_.shrink_to_fit();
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

void AnimatedGifAsset::DetachTextures() noexcept
{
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

const uint8_t *AnimatedGifAsset::GetOrBuildScaledFramePixels(std::size_t frameIndex, int targetW, int targetH)
{
	if (!IsLoaded() || frameIndex >= frameCount_ || targetW <= 0 || targetH <= 0)
		return nullptr;

	if (targetW == width_ && targetH == height_)
		return GetFramePixels(frameIndex);

	const std::size_t dstStride = static_cast<std::size_t>(targetW) * static_cast<std::size_t>(targetH) * 4u;
	const std::size_t totalScaledBytes = dstStride * frameCount_;
	if (scaledWidth_ != targetW || scaledHeight_ != targetH || scaledRgbaFrames_.size() != totalScaledBytes) {
		scaledRgbaFrames_.assign(totalScaledBytes, 0u);
		scaledWidth_ = targetW;
		scaledHeight_ = targetH;

		const std::vector<FilterSpan> xSpans = BuildAxisFilterSpans(width_, targetW);
		const std::vector<FilterSpan> ySpans = BuildAxisFilterSpans(height_, targetH);
		const std::size_t srcRowBytes = static_cast<std::size_t>(width_) * 4u;
		const std::size_t dstRowBytes = static_cast<std::size_t>(targetW) * 4u;

		for (std::size_t f = 0; f < frameCount_; ++f) {
			const uint8_t *srcFrame = GetFramePixels(f);
			uint8_t *dstFrame = scaledRgbaFrames_.data() + (f * dstStride);
			for (int dy = 0; dy < targetH; ++dy) {
				const FilterSpan &ys = ySpans[static_cast<std::size_t>(dy)];
				uint8_t *dstRow = dstFrame + static_cast<std::size_t>(dy) * dstRowBytes;
				for (int dx = 0; dx < targetW; ++dx) {
					const FilterSpan &xs = xSpans[static_cast<std::size_t>(dx)];
					float sumWeight = 0.0f;
					float sumAlpha = 0.0f;
					float sumPremulR = 0.0f;
					float sumPremulG = 0.0f;
					float sumPremulB = 0.0f;

					for (int sy = ys.first; sy <= ys.last; ++sy) {
						const float wy = ys.weights[static_cast<std::size_t>(sy - ys.first)];
						const uint8_t *srcRow = srcFrame + static_cast<std::size_t>(sy) * srcRowBytes;
						for (int sx = xs.first; sx <= xs.last; ++sx) {
							const float w = wy * xs.weights[static_cast<std::size_t>(sx - xs.first)];
							const uint8_t *px = srcRow + static_cast<std::size_t>(sx) * 4u;
							const float a = static_cast<float>(px[3]);
							sumWeight += w;
							sumAlpha += w * a;
							sumPremulR += w * a * static_cast<float>(px[0]);
							sumPremulG += w * a * static_cast<float>(px[1]);
							sumPremulB += w * a * static_cast<float>(px[2]);
						}
					}

					uint8_t *outPx = dstRow + static_cast<std::size_t>(dx) * 4u;
					const int outA = (sumWeight > 0.0f)
					    ? std::clamp(static_cast<int>(std::lround(sumAlpha / sumWeight)), 0, 255)
					    : 0;
					if (outA <= 0 || sumAlpha <= 0.0f) {
						outPx[0] = 0;
						outPx[1] = 0;
						outPx[2] = 0;
						outPx[3] = 0;
					} else {
						outPx[0] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(sumPremulR / sumAlpha)), 0, 255));
						outPx[1] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(sumPremulG / sumAlpha)), 0, 255));
						outPx[2] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(sumPremulB / sumAlpha)), 0, 255));
						outPx[3] = static_cast<uint8_t>(outA);
					}
				}
			}
		}
	}

	return scaledRgbaFrames_.data() + (frameIndex * dstStride);
}

SDL_Rect AnimatedGifAsset::CompositeCurrentFrameToSurface(
    SDL_Surface *dstSurface,
    int slotTopY,
    int maxWidth,
    int slotHeight,
    uint16_t fadeLevel)
{
	if (!IsLoaded() || dstSurface == nullptr || dstSurface->pixels == nullptr || dstSurface->format == nullptr)
		return SDL_Rect { 0, 0, 0, 0 };
	if (dstSurface->w <= 0 || dstSurface->h <= 0 || maxWidth <= 0 || slotHeight <= 0)
		return SDL_Rect { 0, 0, 0, 0 };

	const int boundW = std::min(maxWidth, dstSurface->w);
	const int boundH = std::min(slotHeight, dstSurface->h);

	int drawW = width_;
	int drawH = height_;
	if (drawW > boundW || drawH > boundH) {
		const double scale = std::min(
		    static_cast<double>(boundW) / static_cast<double>(width_),
		    static_cast<double>(boundH) / static_cast<double>(height_));
		drawW = std::clamp(static_cast<int>(std::lround(static_cast<double>(width_) * scale)), 1, boundW);
		drawH = std::clamp(static_cast<int>(std::lround(static_cast<double>(height_) * scale)), 1, boundH);
	}

	const int dstX = (dstSurface->w - drawW) / 2;
	const int dstY = slotTopY + (slotHeight - drawH) / 2;

	const int x0 = std::max(0, dstX);
	const int y0 = std::max(0, dstY);
	const int x1 = std::min(dstSurface->w, dstX + drawW);
	const int y1 = std::min(dstSurface->h, dstY + drawH);
	if (x0 >= x1 || y0 >= y1)
		return SDL_Rect { 0, 0, 0, 0 };

	const uint8_t *srcFrame = GetOrBuildScaledFramePixels(currentFrame_, drawW, drawH);
	if (srcFrame == nullptr)
		return SDL_Rect { 0, 0, 0, 0 };

	const uint32_t clampedFade = std::min<uint32_t>(fadeLevel, 256u);
	const SDL_PixelFormat *fmt = dstSurface->format;
	const int bpp = fmt->BytesPerPixel;
	if (bpp < 2 || bpp > 4)
		return SDL_Rect { 0, 0, 0, 0 };

	if (SDL_MUSTLOCK(dstSurface))
		SDL_LockSurface(dstSurface);

	auto *dstBase = static_cast<uint8_t *>(dstSurface->pixels);
	const std::size_t srcRowBytes = static_cast<std::size_t>(drawW) * 4u;
	const bool fast32 = (bpp == 4 && fmt->Rloss == 0 && fmt->Gloss == 0 && fmt->Bloss == 0);
	const uint8_t rShift = fmt->Rshift;
	const uint8_t gShift = fmt->Gshift;
	const uint8_t bShift = fmt->Bshift;
	const uint32_t aMask = fmt->Amask;

	for (int y = y0; y < y1; ++y) {
		const uint8_t *srcRow = srcFrame + static_cast<std::size_t>(y - dstY) * srcRowBytes;
		uint8_t *dstRow = dstBase + static_cast<std::size_t>(y) * static_cast<std::size_t>(dstSurface->pitch);

		if (fast32) {
			auto *dstRow32 = reinterpret_cast<uint32_t *>(dstRow);
			for (int x = x0; x < x1; ++x) {
				const uint8_t *sp = srcRow + static_cast<std::size_t>(x - dstX) * 4u;
				const uint32_t a = sp[3];
				if (a == 0u)
					continue;

				const uint32_t sr = (clampedFade >= 256u) ? sp[0] : ((static_cast<uint32_t>(sp[0]) * clampedFade) >> 8);
				const uint32_t sg = (clampedFade >= 256u) ? sp[1] : ((static_cast<uint32_t>(sp[1]) * clampedFade) >> 8);
				const uint32_t sb = (clampedFade >= 256u) ? sp[2] : ((static_cast<uint32_t>(sp[2]) * clampedFade) >> 8);

				if (a == 255u) {
					dstRow32[x] = (sr << rShift) | (sg << gShift) | (sb << bShift) | aMask;
				} else {
					const uint32_t dp = dstRow32[x];
					const uint32_t dr = (dp >> rShift) & 0xFFu;
					const uint32_t dg = (dp >> gShift) & 0xFFu;
					const uint32_t db = (dp >> bShift) & 0xFFu;
					const uint32_t invA = 255u - a;
					const uint32_t outR = (sr * a + dr * invA + 127u) / 255u;
					const uint32_t outG = (sg * a + dg * invA + 127u) / 255u;
					const uint32_t outB = (sb * a + db * invA + 127u) / 255u;
					dstRow32[x] = (outR << rShift) | (outG << gShift) | (outB << bShift) | aMask;
				}
			}
		} else {
			for (int x = x0; x < x1; ++x) {
				const uint8_t *sp = srcRow + static_cast<std::size_t>(x - dstX) * 4u;
				const uint32_t a = sp[3];
				if (a == 0u)
					continue;

				const uint32_t sr = (clampedFade >= 256u) ? sp[0] : ((static_cast<uint32_t>(sp[0]) * clampedFade) >> 8);
				const uint32_t sg = (clampedFade >= 256u) ? sp[1] : ((static_cast<uint32_t>(sp[1]) * clampedFade) >> 8);
				const uint32_t sb = (clampedFade >= 256u) ? sp[2] : ((static_cast<uint32_t>(sp[2]) * clampedFade) >> 8);

				if (a == 255u) {
					WriteMappedPixel(dstRow, x, bpp, SDL_MapRGB(fmt, static_cast<uint8_t>(sr), static_cast<uint8_t>(sg), static_cast<uint8_t>(sb)));
				} else {
					uint8_t dr = 0;
					uint8_t dg = 0;
					uint8_t db = 0;
					SDL_GetRGB(ReadMappedPixel(dstRow, x, bpp), fmt, &dr, &dg, &db);
					const uint32_t invA = 255u - a;
					const auto outR = static_cast<uint8_t>((sr * a + static_cast<uint32_t>(dr) * invA + 127u) / 255u);
					const auto outG = static_cast<uint8_t>((sg * a + static_cast<uint32_t>(dg) * invA + 127u) / 255u);
					const auto outB = static_cast<uint8_t>((sb * a + static_cast<uint32_t>(db) * invA + 127u) / 255u);
					WriteMappedPixel(dstRow, x, bpp, SDL_MapRGB(fmt, outR, outG, outB));
				}
			}
		}
	}

	if (SDL_MUSTLOCK(dstSurface))
		SDL_UnlockSurface(dstSurface);

	return SDL_Rect { x0, y0, x1 - x0, y1 - y0 };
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
