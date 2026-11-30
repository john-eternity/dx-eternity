# DEVLOG — Main Menu & Title Screen Animated GIF Logo Override (`PR-D5`)

> **Branch:** `feat/main-menu-animated-gif-logo`

---

## 1. Modified & Added Files (Zero Wave 2B / Closed Realm / Lobby / Character Creation / Guard Overlap)
- `Source/engine/render/animated_gif.hpp`
- `Source/engine/render/animated_gif.cpp`
- `Source/DiabloUI/ui_item.h`
- `Source/DiabloUI/diabloui.h`
- `Source/DiabloUI/diabloui.cpp`
- `Source/DiabloUI/mainmenu.cpp`
- `Source/DiabloUI/title.cpp`
- `DEVLOG-menu-gif-logo.md`

**Zero edits** to any forbidden Wave 2B / Pre-Beta / Closed Realm / Lobby / Character Creation / Guard file (`Source/monster.cpp`, `Source/loadsave.cpp`, `Source/items.cpp`, `Source/itemdat.cpp`, `Source/player.cpp`, `Source/missiles.cpp`, `Source/inv.cpp`, `Source/net/*`, `Source/qol/realm_*`, `Source/DiabloUI/selhero*`, `Source/DiabloUI/multi/*`, `Source/DiabloUI/realm_*`, `Source/DiabloUI/eternity_lobby.*`, `Source/levels/*`, `Source/engine/render/ground_fog.cpp`, `Source/engine/render/weather.cpp`, `DEVLOG-client.md`, version strings, or binaries).

Overlay parity check:
```bash
python3 tools/sync-overlay.py --check
# [overlay] PARITY OK (0 diffs)
```

---

## 2. Deterministic `logo.gif` Drop-In Lookup Order
`UiLoadMenuLogoOverride()` (`Source/DiabloUI/diabloui.cpp`) invokes `AnimatedGifAsset::LoadFromOverridePaths()` (`Source/engine/render/animated_gif.cpp`) with the following deterministic priority order:

1. **User Preference / Override Directory (`paths::PrefPath()`):**
   - `<PrefPath>/ui_art/logo.gif`
   - `<PrefPath>/logo.gif`
   *(Windows: `%AppData%\diasurgical\devilution\`, or portable `./` when `diablo.ini` sits next to the executable; Linux: `~/.local/share/diasurgical/devilution/`)*
2. **Executable / Game Data Directory (`paths::BasePath()`):**
   - `<BasePath>/ui_art/logo.gif`
   - `<BasePath>/logo.gif` *(easiest drop-in right next to `dx-eternity.exe` / `DIABDAT.MPQ`)*
3. **Assets Override Directory (`paths::AssetsPath()`):**
   - `<BasePath>/assets/ui_art/logo.gif`
   - `<BasePath>/assets/logo.gif`
4. **Current Working Directory:**
   - `./ui_art/logo.gif`
   - `./logo.gif`
5. **MPQ Archives (via `OpenAsset`, `dx-eternity.mpq` highest archive priority):**
   - `ui_art\logo.gif`
   - `ui_art/logo.gif`
   - `logo.gif`

If a loose override file exists on disk at the highest-priority matched path and fails validation (0-byte, truncated, corrupt LZW/header, 0 frames, or dimensions `> 4096x4096`), loading immediately aborts cleanly (`SDL_ClearError()`, zero error popups) and falls back 100% seamlessly to stock art.

---

## 3. Architecture: True-Color + Real Alpha, GIF89a Disposal, Timing, Centering & Lifecycle
1. **Scoped Strictly to Main Menu & Title Screen Logo Slots ONLY:**
   - **Main Menu (`Source/DiabloUI/mainmenu.cpp`):** `MainmenuLoad()` calls `UiLoadMenuLogoOverride()` and `UiAddMainMenuLogo(&vecMainMenuDialog, slotHeight)` (`182` px normal, `140` px Hellfire Shareware). When no valid `logo.gif` is present, falls back directly to `UiAddLogo(&vecMainMenuDialog)` (`*ArtLogo` = 15-frame `ui_art\smlogo.pcx` / 16-frame `ui_art\hf_logo2.pcx`).
   - **Startup Title Screen (`Source/DiabloUI/title.cpp`):** `TitleLoad()` / `UiTitleDialog()` hooks `UiLoadMenuLogoOverride()` and `UiAddTitleLogoOverride(&vecTitleScreen, /*slotOffsetY=*/182, /*slotHeight=*/216)`, falling back seamlessly to stock 15-frame `ui_art\logo.pcx` (`DiabloTitleLogo`).
   - Unrelated UI panels (`selhero`, `selgame`, `selconn`, `settingsmenu`, `selok`, `selyesno`, `selstart`) and in-game pause/HUD art (`gmenu.cpp`) remain 100% untouched.
2. **True-Color 24-Bit RGB + Real Alpha Rendering (No 8-Bit `PalSurface` Quantization or Green Chroma Key):**
   - Classic `DiabloUI` draws into 8-bit `PalSurface` (`mainmenu.pcx` palette). `UiFadeIn()` blits `PalSurface` onto 32-bit `GetOutputSurface()` (`RendererTextureSurface` when upscaled or window surface when unscaled) right before `RenderPresent()`.
   - `UiImageAnimatedGif` arms `PendingGifLogo` only during frames that render the Main Menu or Title screen, and `UiFadeIn()` composites the current RGBA32 GIF frame directly onto `GetOutputSurface()` via `AnimatedGifAsset::CompositeCurrentFrameToSurface()`, modulated by `fadeValue` (`0..256`) for smooth fade-in from black and preserving software mouse cursor z-order (`CompositeSoftwareCursorOverRect()`).
3. **Spec-Accurate GIF87a/GIF89a Decoding & Disposal (`DecodeGifRgbaFrames`):**
   - Reuses the zero-DLL in-repo `stb_image.h` LZW raster decoder (`STBI_ONLY_GIF` / `stbi__process_gif_raster`) with strict container bounds & LZW sub-block chain validation so truncated/corrupt files never read past EOF or leak.
   - Properly handles Global Color Tables, per-frame Local Color Tables, Graphic Control Extension transparency indices (scoped strictly to the single following frame), and all GIF89a disposal methods:
     - `0` / `1` (*None / Do Not Dispose*): preserves composited canvas for delta frames.
     - `2` (*Restore to Background*): clears the frame's sub-rectangle `(fx, fy, fw, fh)` to transparent `RGBA(0, 0, 0, 0)` (preventing `stb_image`'s opaque `bgindex` box smear).
     - `3` (*Restore to Previous*): snapshots and restores the exact prior canvas sub-rectangle.
4. **Accurate Per-Frame Timing & Aspect-Safe Centering:**
   - Honors each GIF frame's embedded centisecond delay (`delayCs * 10 ms`), applying a `100 ms` standard fallback when a frame encodes `0 ms` delay and clamping `1..19 ms` delays to `>= 20 ms` (`max 50 FPS`). Single-frame GIFs display statically (`IsAnimated() == false`) with zero modulo/divide-by-zero.
   - Centers horizontally via `(dstSurface->w - drawW) / 2` across `640x480`, `854x480` widescreen, and upscaled resolutions, and centers vertically within `[uiPos.y + slotOffsetY, uiPos.y + slotOffsetY + slotHeight)`. Stock-sized `390x181` (Main Menu) and `550x216` (Title) render 1:1 at exact stock anchors; oversized GIFs scale down proportionally via premultiplied-alpha box filtering so Main Menu buttons at `uiPos.y + 192` are never overlapped or clipped.
5. **Clean Lifecycle / Zero Leaks:**
   - `MainmenuFree()`, `TitleFree()`, and `UnloadUiGFX()` call `UiFreeMenuLogoOverride()` -> `MenuLogoGif.Clear()`, releasing all decoded RGBA32 frames, scaled frame caches, and any SDL textures across `Main Menu <-> Game <-> Main Menu` and resolution/fullscreen transitions.

---

## 4. Build, Binary Allowlist & Sanitizer Verification
1. **Strict `-Wall -Wextra -Werror` Compilation + Full MinGW-w64 Client Link + DLL Allowlist Check:**
   - Compiled all modified translation units (`animated_gif.cpp`, `diabloui.cpp`, `mainmenu.cpp`, `title.cpp`) cleanly under `-Wall -Wextra -Werror` (0 warnings, exit code `0`).
   - Built full `devilutionx.exe` (`DX_USE_GUARD_STUB=ON`) and verified zero new DLL dependencies via `tools/verify-binary.py` (`SDL2.dll`, `discord_game_sdk.dll`, and standard Windows system DLLs only).
2. **AddressSanitizer + UndefinedBehaviorSanitizer + LeakSanitizer Runtime Suite (`-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined`):**
   - `[PASS] 1.` Absent `logo.gif` returns `false` cleanly with empty `SDL_GetError()` for stock `logo.pcx` fallback.
   - `[PASS] 2.` Null, 0-byte, wrong-magic, 0-frame, extreme-dimension (`8192x8192`), every-single-byte prefix truncation of a valid GIF, and corrupt loose disk overrides safely rejected.
   - `[PASS] 3.` Multi-frame transparent GIF with disposal `1` (keep), `2` (restore transparent bg without opaque `bgindex` box), `3` (restore previous), per-frame local color table, GCE per-frame reset, `0 ms -> 100 ms` fallback, `10 ms -> 20 ms` clamp, and `60 ms` exact frame progression + loop verified pixel-for-pixel.
   - `[PASS] 4.` 1-frame static GIF renders statically (`Update() == false`, zero divide-by-zero).
   - `[PASS] 5.` Deterministic 9-tier lookup order (`PrefPath` > `BasePath` > `AssetsPath` > `CWD` > `MPQ`) verified.
   - `[PASS] 6.` True-color 24-bit RGB + alpha compositing, oversized `800x400 -> 364x182` downscaling above `uiPos.y + 192`, centering across `640x480` / `854x480` / `1066x600`, fade-in brightness modulation, and 200 repeated load/render/free cycles completed with **0 ASan/UBSan errors and 0 leaked bytes**.
