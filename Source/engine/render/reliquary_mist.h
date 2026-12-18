/**
 * @file reliquary_mist.h
 *
 * Client-side volumetric floor mist for the Reliquary (levels 17 and 18).
 *
 * HARD INVARIANTS:
 * - Strictly client-side cosmetic rendering.
 * - Zero calls to GenerateRnd() / AdvanceRndSeed() or any gameplay RNG.
 * - Zero mutations to gameplay simulation, AI, LOS, wire/save structs, or data tables.
 * - Zero overhead on non-Reliquary floors (!IsReliquaryLevel(currlevel)).
 */
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <SDL.h>

#include "engine/clx_sprite.hpp"
#include "engine/point.hpp"
#include "engine/render/dun_render.hpp"
#include "engine/surface.hpp"
#include "spelldat.h"
#include "utils/attributes.h"

#ifndef DVL_UNLIKELY
#if defined(__GNUC__) || defined(__clang__)
#define DVL_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define DVL_UNLIKELY(x) (x)
#endif
#endif

namespace devilution {

// Unconditionally stable 4-neighbor diffusion parameters:
// Every edge transfer k <= 0.20f, guaranteeing 1 - sum(k_i) >= 0.28f >= 0.
inline constexpr float kReliquaryMistOpenTransfer = 0.18F;
inline constexpr float kReliquaryMistGrateTransfer = 0.05F;
inline constexpr float kReliquaryMistBlockedTransfer = 0.0F;
inline constexpr float kReliquaryMistDecayPerStep = 0.0015F;
inline constexpr float kReliquaryMistVaultReplenishRate = 0.014F;
inline constexpr float kReliquaryMistVaultTargetDensity = 0.96F;
inline constexpr float kReliquaryMistHallwaySeedL1 = 0.20F;
inline constexpr float kReliquaryMistHallwaySeedL2 = 0.23F;
inline constexpr float kReliquaryMistHallwayAmbientFloorL1 = 0.22F;
inline constexpr float kReliquaryMistHallwayAmbientFloorL2 = 0.26F;
inline constexpr float kReliquaryMistHallwayReplenishRate = 0.004F;
inline constexpr float kReliquaryMistRevisitOpenVaultSeed = 0.55F;
inline constexpr int kReliquaryMistPrewarmSteps = 35;

// Simulation step cadence: 12 Hz (within 10-15 Hz band), clamped dt.
inline constexpr uint32_t kReliquaryMistStepIntervalMs = 83U;
inline constexpr uint32_t kReliquaryMistMaxFrameDeltaMs = 250U;
inline constexpr int kReliquaryMistMaxStepsPerFrame = 3;

// Knee-level entity/pillar/sarcophagus silhouette feathering constants (logical px above footY):
// - Above footY - 16 px: solid 255 occlusion
// - Across 12 px shin/knee band [footY - 16, footY - 4]: smooth 255 -> 0 ramp
// - At feet (py >= footY - 4): 0 occlusion so mist wraps organically around boots/bases
inline constexpr int kReliquaryMistKneeSolidHeightPx = 16;
inline constexpr int kReliquaryMistKneeBandPx = 12;
inline constexpr int kReliquaryMistFootFreeBandPx = 4;

enum class ReliquaryMistTileKind : uint8_t {
	Blocked,
	Grate,
	Open,
};

enum class ReliquaryMistCaptureMode : uint8_t {
	None = 0,
	WallDepth = 1,
	PillarSilhouette = 2,
	EntitySilhouette = 3,
	UiMask = 4,
};

struct ReliquaryMistPixelSample {
	uint8_t r = 0;
	uint8_t g = 0;
	uint8_t b = 0;
	uint8_t a = 0;
};

struct ReliquaryMistUiCompositeResult {
	uint8_t r = 0;
	uint8_t g = 0;
	uint8_t b = 0;
	uint8_t a = 0;
};

extern ReliquaryMistCaptureMode gReliquaryMistCaptureMode;
extern bool gReliquaryMistWorldPassActive;

inline bool IsReliquaryMistWorldPassActive() noexcept
{
	return gReliquaryMistWorldPassActive;
}

inline bool IsReliquaryMistTileCaptureActive() noexcept
{
	return gReliquaryMistCaptureMode == ReliquaryMistCaptureMode::WallDepth
	    || gReliquaryMistCaptureMode == ReliquaryMistCaptureMode::PillarSilhouette;
}

inline bool IsReliquaryMistClxCaptureActive() noexcept
{
	return gReliquaryMistCaptureMode == ReliquaryMistCaptureMode::WallDepth
	    || gReliquaryMistCaptureMode == ReliquaryMistCaptureMode::EntitySilhouette
	    || gReliquaryMistCaptureMode == ReliquaryMistCaptureMode::UiMask;
}

inline bool IsReliquaryMistUiCaptureActive() noexcept
{
	return gReliquaryMistCaptureMode == ReliquaryMistCaptureMode::UiMask;
}

/**
 * @brief Returns true when volumetric Reliquary mist is enabled for the active floor and renderer.
 * Auto-disables cleanly on non-Reliquary floors, setlevels, HeadlessMode, USE_SDL1,
 * pure SDL_Surface paths (renderer == nullptr), RenderDirectlyToOutputSurface, or option off.
 */
bool IsReliquaryMistActive();

/**
 * @brief Initializes or resets mist simulation state on level load (including SP LoadLevel revisit).
 */
void OnReliquaryMistLevelLoad();

/**
 * @brief Invalidates any cached present-frame mist composition (on level change, cutscreens, or exit).
 */
void ClearReliquaryMistFrame();

/**
 * @brief Destroys cached SDL2 mist and UI overlay textures.
 * Must be called on SDL_RENDER_TARGETS_RESET, SDL_RENDER_DEVICE_RESET, FreeRenderer(),
 * dx_cleanup(), and gRendererGeneration mismatch.
 */
void ShutdownReliquaryMistSdl();

/**
 * @brief Begins per-frame world occlusion capture at the start of DrawGame().
 * No-op when !IsReliquaryMistActive().
 */
void ReliquaryMistBeginWorldPass(
    int logicalW,
    int viewportH,
    Point startTile,
    Displacement startOffset,
    bool zoomed,
    int zoomOffsetX);

/**
 * @brief Ends per-frame world occlusion capture at the end of DrawGame().
 */
void ReliquaryMistEndWorldPass();

/**
 * @brief Sets the active occlusion capture target (used by ReliquaryMistScopedCapture).
 */
void ReliquaryMistPushCaptureTarget(
    ReliquaryMistCaptureMode mode,
    int16_t rowDepth,
    int footY,
    ReliquaryMistCaptureMode &outPrevMode,
    int16_t &outPrevDepth,
    int &outPrevFootY) noexcept;

void ReliquaryMistPopCaptureTarget(
    ReliquaryMistCaptureMode prevMode,
    int16_t prevDepth,
    int prevFootY) noexcept;

/**
 * @brief RAII guard for capturing wall depth or entity/pillar/sarcophagus silhouette occlusion.
 * Zero-cost fast-path when !IsReliquaryMistWorldPassActive().
 */
class ReliquaryMistScopedCapture {
public:
	ReliquaryMistScopedCapture(ReliquaryMistCaptureMode mode, int16_t rowDepth, int footY = 0) noexcept
	{
		if (DVL_UNLIKELY(gReliquaryMistWorldPassActive)) {
			active_ = true;
			ReliquaryMistPushCaptureTarget(mode, rowDepth, footY, prevMode_, prevDepth_, prevFootY_);
		}
	}

	~ReliquaryMistScopedCapture() noexcept
	{
		if (DVL_UNLIKELY(active_)) {
			ReliquaryMistPopCaptureTarget(prevMode_, prevDepth_, prevFootY_);
		}
	}

	ReliquaryMistScopedCapture(const ReliquaryMistScopedCapture &) = delete;
	ReliquaryMistScopedCapture &operator=(const ReliquaryMistScopedCapture &) = delete;

private:
	bool active_ = false;
	ReliquaryMistCaptureMode prevMode_ = ReliquaryMistCaptureMode::None;
	int16_t prevDepth_ = 0;
	int prevFootY_ = 0;
};

/**
 * @brief Returns true if a solid tile at tilePosition is a standalone pillar (surrounded by open floor)
 * rather than a continuous room wall, so it receives knee-level silhouette feathering.
 */
bool IsReliquaryMistStandalonePillarTile(Point tilePosition);

/**
 * @brief Returns the occlusion capture mode for a dungeon cell in DrawCell().
 * Non-solid walkable floor tiles always return ReliquaryMistCaptureMode::None.
 */
ReliquaryMistCaptureMode GetReliquaryMistCellCaptureMode(Point tilePosition) noexcept;

/**
 * @brief Cold-path occlusion capture for RenderTile() in dun_render.cpp.
 */
void ReliquaryMistCaptureDungeonTile(
    const Surface &out,
    Point position,
    LevelCelBlock levelCelBlock,
    MaskType maskType);

/**
 * @brief Cold-path silhouette / wall / UI-mask capture for ClxDraw*() in clx_render.cpp.
 */
void ReliquaryMistCaptureClxSprite(const Surface &out, Point position, ClxSprite clx);

/**
 * @brief Cold-path UI-mask capture for ClxDrawOutline*() in clx_render.cpp.
 */
void ReliquaryMistCaptureClxOutline(const Surface &out, Point position, ClxSprite clx, bool skipColorZero);

/**
 * @brief Called at the exact World/UI boundary right after DrawGame() in DrawView():
 * snapshots the pure 8-bit world viewport, arms UI-mask capture, advances diffusion,
 * and rasterizes the half-logical-res 32-bit RGBA mist buffer.
 */
void ReliquaryMistCaptureWorldAndRender(const Surface &out);

/**
 * @brief Marks a DrawHalfTransparentRectTo() region in the UI mask so World+Mist is darkened seamlessly.
 */
void ReliquaryMistMarkTransRectImpl(const Surface &out, int x, int y, int w, int h);

inline void ReliquaryMistMarkTransRect(const Surface &out, int x, int y, int w, int h)
{
	if (DVL_UNLIKELY(IsReliquaryMistUiCaptureActive())) {
		ReliquaryMistMarkTransRectImpl(out, x, y, w, h);
	}
}

/**
 * @brief Marks a non-CLX opaque UI rect (e.g., compact item label icon) in the UI mask.
 */
void ReliquaryMistMarkOpaqueRectImpl(const Surface &out, int x, int y, int w, int h);

inline void ReliquaryMistMarkOpaqueRect(const Surface &out, int x, int y, int w, int h)
{
	if (DVL_UNLIKELY(IsReliquaryMistUiCaptureActive())) {
		ReliquaryMistMarkOpaqueRectImpl(out, x, y, w, h);
	}
}

/**
 * @brief Called from RedBack() (death / pause red-tint pass) so world snapshot and mist tint stay in sync.
 */
void ReliquaryMistNotifyRedBack();

/**
 * @brief Ends UI capture right before DrawMain() in DrawAndBlit().
 */
void ReliquaryMistEndUiCapture(const Surface &out);

/**
 * @brief Returns true when RenderPresent() should execute the 3-layer World -> Mist -> UI SDL2 pass.
 */
bool HasReliquaryMistPresentFrame();

#ifndef USE_SDL1
/**
 * @brief Executes the zero-artifact 3-layer SDL2 presentation pass strictly for active Reliquary mist floors:
 *   Layer 1: baseTexture (pure World viewport + bottom bar)
 *   Layer 2: half-res mistTex_ (32-bit RGBA, bilinear upscaled, SDL_BLENDMODE_BLEND)
 *   Layer 3: full-res uiTex_ (32-bit RGBA with opaque black index-0 & exact transRect darkening)
 * Called inside RenderPresent() strictly BEFORE RenderVirtualGamepad() and DrawPartyHudSdl().
 */
void ReliquaryMistPresentSdl(SDL_Renderer *targetRenderer, SDL_Texture *baseTexture, SDL_Surface *outputSurface);
#endif

// --- Pure / Testable Helpers (used by engine and headless GTest suite) ---

ReliquaryMistTileKind ClassifyReliquaryMistTile(Point tile);
float GetReliquaryMistTilePermeability(Point tile);
bool IsReliquaryMistFireBurnMissile(MissileID id) noexcept;
uint8_t ComputeReliquaryMistKneeOcclusion(int pixelY, int footY, int zoomScale = 1) noexcept;

void ResetReliquaryMistGridForTest(float initialDensity = 0.0F, bool clearVaultMask = true);
void SetReliquaryMistTileDensityForTest(Point tile, float density);
void SetReliquaryMistVaultTileForTest(Point tile, bool isVault);
float GetReliquaryMistTileDensity(Point tile);
bool IsReliquaryMistVaultTile(Point tile);
void InitializeReliquaryMistFromLevelStateForTest(Point entranceTile, int prewarmSteps = kReliquaryMistPrewarmSteps);
void StepReliquaryMistSimulationForTest(int steps = 1);

ReliquaryMistPixelSample EvaluateReliquaryMistPixelForTest(
    int hx,
    int hy,
    float wx,
    float wy,
    int level,
    int16_t wallDepth,
    uint8_t silhouetteOccl,
    int16_t silhouetteDepth,
    float timeSec,
    int16_t cutawayDepth = -32768);

void ResetReliquaryMistOcclusionForTest(int logicalW, int viewportH);
void SetReliquaryMistOcclusionPixelForTest(
    int hx,
    int hy,
    int16_t wallDepth,
    int16_t cutawayDepth,
    uint8_t silhouetteOccl,
    int16_t silhouetteDepth);

void RasterizeReliquaryMistBufferForTest(
    int logicalW,
    int viewportH,
    Point startTile,
    Displacement startOffset,
    int level,
    float timeSec,
    std::vector<uint8_t> &outRgba,
    bool useOcclusionBuffers = false,
    bool zoomed = false,
    int zoomOffsetX = 0);

ReliquaryMistUiCompositeResult ResolveReliquaryMistUiPixelForTest(
    uint8_t preWorldIdx,
    uint8_t postPalIdx,
    uint8_t uiMask,
    const std::array<SDL_Color, 256> &palette);

void RunReliquaryMistUiSplitPassForTest(
    int logicalW,
    int viewportH,
    const uint8_t *world8,
    const uint8_t *pal8,
    int palPitch,
    const uint8_t *uiMask,
    const std::array<SDL_Color, 256> &palette,
    const std::array<uint32_t, 256> &palNative,
    uint32_t *out32,
    int outPitchBytes,
    uint8_t *outUiRgba);

void SetReliquaryMistWorldPassActiveForTest(bool active, bool zoomed = false, int zoomOffsetX = 0);
void GetReliquaryMistOcclusionPixelForTest(int hx, int hy, int16_t &outWallDepth, int16_t &outCutawayDepth);

} // namespace devilution
