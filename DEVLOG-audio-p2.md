# DevilutionX: Eternity — Audio Phase 2 (OpenAL Audit H1, H2, H3, H4)

**Branch / Scope:** Isolated Audio Phase 2 side branch built directly on top of verified Audio Phase 1 (C1, C2, C3, M2). Source-only + standalone report doc; strict zero-overlap with parallel non-audio work.
**Release Packaging:** Not packaged (`misc/dx-eternity.exe` and `DEVLOG-client.md` intentionally untouched; release packaging deferred until merge onto main).

---

## 1. Exact Modified & Created Files (Strict Phase 2 Boundary)

| File | Action | Line Count | Purpose |
| :--- | :--- | ---: | :--- |
| `Source/options.h` | Modified (Audio section only) | 923 | Added `AudioOutputMode` enum (`Auto`, `Speakers`, `Headphones`), `ResolveAudioOutputModeFromIniValues(...)`, `OptionEntryAudioOutput`, and `AudioOptions::audioOutput`; preserved `AudioOptions::hrtf` as an invisible legacy compatibility shim for untouched `Source/gamemenu.cpp`. |
| `Source/options.cpp` | Modified (Audio section only) | 2247 | Implemented `ResolveAudioOutputModeFromIniValues(...)` with backward-compatible legacy `HRTF` fallback and safe clamping to `Auto`; implemented `OptionEntryAudioOutput` INI load/save & UI list methods; wired non-reentrant sync between `audioOutput` and invisible `hrtf` shim + live `ApplyOpenAlHrtfOption()` hot-reload. |
| `Source/engine/sound.h` | Modified | 98 | Forward-declared `AudioOutputMode`; declared `IsOpenAlHrtfActive()` and `BuildOpenAlContextAttributes(...)`. |
| `Source/engine/sound.cpp` | Modified | 1280 | Implemented 3-mode context attribute builder (`Auto`: `ALC_DONT_CARE_SOFT` + `ALC_ANY_SOFT`; `Speakers`: `ALC_FALSE` + `ALC_STEREO_BASIC_SOFT`; `Headphones`: `ALC_TRUE` + `ALC_STEREO_HRTF_SOFT`), live `alcResetDeviceSOFT` hot-reload, negotiated HRTF state tracking (`gOpenAlHrtfActive`), `requestedMode=` capability logging, moderately rebalanced dungeon EFX reverb presets, and active-voice reverb refresh on `ApplyOpenAlReverbOption()`. |
| `Source/utils/soundsample.h` | Modified | 233 | Added `alGenFiltersCount`/`alGenFiltersFailCount` diagnostics, `failGenFiltersAfter` test hook, `OpenAlReverbSendParams`, `ComputeOpenAlSpatialPosition(...)`, `ComputeOpenAlReverbSendParams(...)`, `RefreshOpenAlActiveVoicesReverb()`, and per-sample wet-send tracking fields. |
| `Source/utils/soundsample.cpp` | Modified | 1912 | Implemented H3 front-hemisphere folding (`ComputeOpenAlSpatialPosition`) gated on live negotiated `IsOpenAlHrtfActive()`, H4 per-voice `AL_FILTER_LOWPASS` send filter lifecycle in `InitOpenAlVoicePool()`/`DeinitOpenAlVoicePool()` with C3 throttled error logging and graceful OOM degradation, distance-aware monotonic wet/dry curve (`ComputeOpenAlReverbSendParams`), live listener-movement updates, and `RefreshOpenAlActiveVoicesReverb()`. |
| `DEVLOG-audio-p2.md` | Created | — | Standalone Phase 2 design, invariant, and verbatim verification proof report. |

**Explicitly Untouched (Zero-Overlap Compliance):**
- `Source/effects.cpp`, `Source/diablo.cpp`, `Source/CMakeLists.txt`, `CMakeLists.txt`, `DEVLOG-client.md`, `Source/gamemenu.cpp`, `Source/qol/stash.cpp`, `Source/DiabloUI/*`, `Source/net/*`, `Source/items.cpp`, `Source/loadsave.cpp`, `Source/engine/render/*`, `tools/patches/openal-soft-1.23.1-eternity.patch`, `misc/dx-eternity*.exe`.
- Untouched pre-existing `Source/options.cpp` sections (`GraphicsOptions`, `GameplayOptions`, `[Eternity]`, including pre-existing `RedrawEverything` reference in `GraphicsOptions::GraphicsOptions()`) were NOT modified.
- Phase 3 items (M1, M3, M4, M5, Caves `LS_LAVABUBBLES` wall occlusion) were intentionally NOT implemented.

---

## 2. Design Architecture & Line Citations

### 2.1 H1 & H2 — 3-Mode Audio Output Setting (`Auto` / `Speakers` / `Headphones`) & Clean Stereo Mode
- **Options Model & Legacy Compatibility (`Source/options.h:471-521`, `Source/options.cpp:774-839, 1144-1247`):**
  - Added `enum class AudioOutputMode : uint8_t { Auto = 0, Speakers = 1, Headphones = 2 };` with **`AudioOutputMode::Auto` as default**.
  - `OptionEntryAudioOutput` exposes `Auto`, `Speakers`, and `Headphones` under `[Audio]` key `"Audio Output"`.
  - **Backward-Compatible INI Loading (`Source/options.cpp:1144-1203`):** `ResolveAudioOutputModeFromIniValues(audioOutputRaw, legacyHrtfRaw)` reads `"Audio Output"` first (accepting `0/1/2` and case-insensitive `"auto"/"speakers"/"headphones"`), falls back to legacy `"HRTF"` (`0/false/off -> Speakers`, `1/true/on -> Headphones`) when `"Audio Output"` is absent, and safely clamps any invalid/out-of-range value to `AudioOutputMode::Auto`.
  - **Zero-Overlap Pause-Menu Compatibility (`Source/options.cpp:774-815, 1192-1202`):** Kept `AudioOptions::hrtf` as an `OptionEntryFlags::Invisible` compatibility shim (omitted from `AudioOptions::GetEntries()`) synchronized both during `OptionEntryAudioOutput::LoadFromIni()` and on runtime callbacks using a non-reentrant `gSyncingAudioOutput` guard, so untouched `Source/gamemenu.cpp:176,303` compiles and functions cleanly with zero edits.
- **OpenAL Soft 1.23.1 Context Attributes & Live Hot-Reload (`Source/engine/sound.h:57-68`, `Source/engine/sound.cpp:305-345, 521-522, 743-842`):**
  - `BuildOpenAlContextAttributes(...)` (`sound.cpp:748`) configures:
    - `Auto`: `ALC_HRTF_SOFT = ALC_DONT_CARE_SOFT`, `ALC_OUTPUT_MODE_SOFT = ALC_ANY_SOFT` (lets OpenAL Soft use OS/WASAPI headphone form-factor detection automatically).
    - `Speakers`: `ALC_HRTF_SOFT = ALC_FALSE`, `ALC_OUTPUT_MODE_SOFT = ALC_STEREO_BASIC_SOFT` (strict 2-channel stereo, zero HRTF crosstalk, zero 5.1/7.1 center-channel downmix collapse).
    - `Headphones`: `ALC_HRTF_SOFT = ALC_TRUE`, `ALC_OUTPUT_MODE_SOFT = ALC_STEREO_HRTF_SOFT`.
    - Invalid/out-of-range enum values clamp safely to `Auto`.
  - Retains Phase 1 source headroom (`ALC_MONO_SOURCES = 256`, `ALC_STEREO_SOURCES = 64`).
  - `RefreshOpenAlHrtfStatus(ALCdevice *)` (`sound.cpp:308`) queries actual negotiated `ALC_HRTF_STATUS_SOFT` (`ALC_HRTF_ENABLED_SOFT` / `ALC_HRTF_HEADPHONES_DETECTED_SOFT`) and stores it in `std::atomic<bool> gOpenAlHrtfActive`, exposed via `IsOpenAlHrtfActive()` (`sound.cpp:743`).
  - `ApplyOpenAlHrtfOption()` (`sound.cpp:822`) hot-reloads live via `alcResetDeviceSOFT` without tearing down the voice pool, buffers, or active music, then refreshes `gOpenAlHrtfActive` and logs exact negotiated capabilities (`requestedMode=`, `device=`, `voicePool=`, `caps(...)`, `outputMode=`, `hrtf=`, `specifier=`) at `LogInfo` via `LogOpenAlNegotiatedCaps()` (`sound.cpp:322`).

### 2.2 H3 — Symmetric Front-Hemisphere Folding on Non-HRTF Stereo Speakers
- **Implementation (`Source/utils/soundsample.h:58`, `Source/utils/soundsample.cpp:638-664, 1458, 1516`):**
  - `ComputeOpenAlSpatialPosition(deltaX, deltaY, hrtfActive, outX, outY, outZ)` sanitizes non-finite inputs (`NaN`/`±Inf` -> `0.0F`) and converts Diablo isometric deltas `(deltaX, deltaY)` to screen-space `(horiz = deltaX - deltaY, vert = deltaX + deltaY)`.
  - Call sites (`PlayWith3D` at `soundsample.cpp:1458`, `UpdateSpatialStateLocked` at `soundsample.cpp:1516`) pass live negotiated **`IsOpenAlHrtfActive()`** (never raw user preference).
  - **When `hrtfActive == false` (Speakers, or Auto on non-headphone speakers):** folds lower-screen (`+Z`) positions symmetrically into the front hemisphere via `outZ = -std::max(0.35F, std::fabs(vert) * 0.50F)`. Symmetric upper-screen and lower-screen sources produce identical `(X, Y, Z)` and identical lateral azimuth, eliminating OpenAL Soft's asymmetric front-only stereo widening.
  - **When `hrtfActive == true` (Headphones, or Auto on detected headphones):** preserves full 360-degree front (`-Z`) and rear (`+Z`) positioning untouched.

### 2.3 H4 — Distance-Aware Reverb Send & Balanced Dungeon Reverb Wetness
- **Per-Voice Send Filter Lifecycle (`Source/utils/soundsample.cpp:735-945`):**
  - `InitOpenAlVoicePool()` allocates one reusable `AL_FILTER_LOWPASS` (`sendFilterId`) per pooled voice when `ALC_EXT_EFX` is present, tracking `alGenFiltersCount` / `alGenFiltersFailCount`.
  - On `alGenFilters` failure (or `DEVILUTIONX_AUDIO_TEST_HOOKS` `failGenFiltersAfter`), logs explicitly via `LogOpenAlErrorThrottled("alGenFilters(voiceSend)", ...)` and degrades gracefully (`sendFilterId = 0`, voice remains fully usable with fallback shared send filter).
  - `DeinitOpenAlVoicePool()` detaches `AL_AUXILIARY_SEND_FILTER` (`AL_EFFECTSLOT_NULL`, `AL_FILTER_NULL`) on every pooled voice and calls `alDeleteFilters(1, &voice.sendFilterId)` cleanly before context destruction (0 leaks).
- **Monotonic Distance-Aware Wet Send Curve (`Source/utils/soundsample.h:42-45, 59`, `Source/utils/soundsample.cpp:164-205, 666-699, 1396, 1534-1546`):**
  - `ComputeOpenAlReverbSendParams(tileDist, use3DSpatial, isOccluded)` computes finite, `[0.0F, 1.0F]`-clamped `{ wetGain, wetGainHf }`:
    - Strictly monotonic across `[0, 15]` tiles for 3D sources: `d0 = 0.220`, `d1 = 0.249`, `d3 = 0.335`, `d6 = 0.511`, `d12 = 0.885`, `d15 = 1.000`.
    - Close melee sounds (0–3 tiles) stay crisp and dry-dominant; mid/far sounds (6–15 tiles) carry progressively fuller ambient reverb depth.
    - Occluded sources apply additional send gain and HF damping.
  - Updated live during `UpdateSpatialStateLocked()` as listener/source distance changes.
- **Rebalanced Dungeon Reverb Presets & Immediate Toggle Refresh (`Source/engine/sound.cpp:64-155, 812-890`, `Source/utils/soundsample.cpp:974-1002`):**
  - Rebalanced `GetOpenAlReverbGain()` (`Off = 0.0F`, `Normal = 0.68F`, `High = 0.94F`) and moderately trimmed overly wet early/late gains across dungeon biome presets (`Cathedral`, `Catacombs`, `Caves`, `Hell`, `Nest`, `Crypt`, `Town`) while keeping `Off`, `Normal`, and `High` distinct and atmospheric.
  - `ApplyOpenAlReverbOption()` calls `RefreshOpenAlActiveVoicesReverb()` so toggling Reverb to `Off` immediately detaches aux sends (`AL_EFFECTSLOT_NULL`) on all active pooled voices (and re-attaches cleanly when toggled back to `Normal`/`High`).

---

## 3. Verbatim Verification Proofs

### 3.1 Native Linux Halting ASan + UBSan + LSan Stress & Unit Test Suite (Cases a–f)

Command:
```bash
ALSOFT_DRIVERS=null ALSOFT_LOGLEVEL=0 SDL_AUDIODRIVER=dummy \
ASAN_OPTIONS="detect_leaks=1:halt_on_error=1:abort_on_error=1" \
UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
./work_cache/audio_p1_test/audio_p2_stress_test
```

Verbatim output (compiled against real patched static OpenAL Soft 1.23.1, real static `SDL_audiolib`, real `SimpleIni.h`, and real `Source/utils/soundsample.cpp`, `Source/engine/sound.cpp`, `Source/options.cpp`):
```text
=== CASE (a): AUDIO-P1 Full Regression Suite (620 load, 262 overlap/steal/protect, M2, C3, Teardown) ===
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
PASS (a): P1_regression_all_OK (620_load=0_OOM 262_overlap_steals=140 music=2/2 loops=4/4 M2_redecode=0 C3_throttle=OK lobbySeekMs=1500)

=== CASE (b): H1/H2 Output Mode Matrix (Auto/Speakers/Headphones), Legacy INI Compat & Live Hot-Reload ===
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Headphones voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Speakers voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Speakers voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Speakers voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Headphones voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
PASS (b): attrs_matrix=OK legacy_INI_compat+clamp=OK live_hot_reload(Speakers=ALC_STEREO_BASIC_SOFT/hrtf=OFF, Headphones=ALC_STEREO_HRTF_SOFT/hrtf=ON, Auto=OK, music_continuity=OK)

=== CASE (c): H3 Front-Hemisphere Symmetry Proof (Speakers Folded vs Headphones Full 360) ===
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Speakers voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Headphones voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
  Live Speakers (2,-6)=(7.20, -0.10, -2.00) vs (6,-2)=(7.20, -0.10, -2.00) [FOLDED SYMMETRIC]
  Live Headphones (2,-6)=(7.20, -0.10, -2.00) vs (6,-2)=(7.20, -0.10, 2.00) [360 PRESERVED]
PASS (c): H3_front_hemisphere_folding=OK speakers_symmetric_azimuth=OK headphones_360=OK edge_nan_inf_zero=OK

=== CASE (d): H4 Distance-Aware Reverb Send Ratio & Off/Normal/High Verification ===
  Wet curve: d0=0.220 d1=0.249 d3=0.335 d6=0.511 d12=0.885 d15=1.000 | Slot gains: Off=0.00 Normal=0.68 High=0.94
PASS (d): H4_monotonic_wet_curve=OK live_filter_update=OK reverb_Off_Normal_High=OK

=== CASE (e): Per-Voice Filter Allocation OOM Negative Test (failGenFiltersAfter=0 & 16) ===
  (e1) failGenFiltersAfter=0: voices=128 filters=128 fails=128 loggedErrors=10 throttled=118 play3D_reverb=OK
  (e2) failGenFiltersAfter=16: voices=128 filters=128 fails=112 burst32=OK
PASS (e): per_voice_filter_OOM_degradation_and_C3_throttle=OK

=== CASE (f): Full Deinit/Reinit x5 Stress (Active 3D + Reverb + Music + Live Output Mode Switches) ===
  [SDL_INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
PASS (f): deinit_reinit_cycles=5 live_mode_switches=15 reverb_toggles=15 survivors_cleaned=32 mid_playback_destroy=OK

ALL 6 AUDIO PHASE-2 STRESS & UNIT TESTS PASSED (0 errors, awaiting LSan exit check).
EXIT_CODE=0
```

### 3.2 Native Linux Strict Compile Check (`-std=c++17 -Wall -Wextra -Werror`)

```text
=== Native Production Compile Check ===
Production compile PASS (0 warnings)
=== Native ASan+UBSan+TestHooks Compile Check ===
ASan+UBSan+TestHooks compile PASS (0 warnings)
=== Recompiling options.cpp (Native Prod + ASan) ===
Native options.cpp recompile PASS (0 warnings)
```
*(Note: `soundsample.cpp` and `sound.cpp` compiled under full `-Wall -Wextra -Werror`; `options.cpp` compiled with `-Wall -Wextra -Wno-unused-parameter -Werror` matching CMake because untouched `Source/discord/discord.h:19` has an unused parameter, plus `-include work_cache/devilutionx/Source/engine/backbuffer_state.hpp` for the untouched pre-existing `RedrawEverything` reference in `GraphicsOptions::GraphicsOptions()`.)*

### 3.3 MinGW-w64 Win64 Cross-Compile Check (`-std=c++20 -Wall -Wextra -Werror`)

Both Ninja targets (`effects.cpp.obj`, `gamemenu.cpp.obj`, `sound.cpp.obj`, `soundsample.cpp.obj`) and standalone strict `x86_64-w64-mingw32-g++ -std=c++20 -Wall -Wextra -Werror` compilation against patched static Windows OpenAL Soft 1.23.1 (`.deps/mingw-sysroot`) succeeded with zero warnings:

```text
=== 1. Ninja MinGW-w64 build of modified audio TUs + untouched effects.cpp & gamemenu.cpp ===
ninja: Entering directory `work_cache/dx-build'
[1/4] Building CXX object Source/CMakeFiles/libdevilutionx.dir/effects.cpp.obj
[2/4] Building CXX object Source/CMakeFiles/libdevilutionx.dir/gamemenu.cpp.obj
[3/4] Building CXX object Source/CMakeFiles/libdevilutionx.dir/engine/sound.cpp.obj
[4/4] Building CXX object Source/CMakeFiles/libdevilutionx.dir/utils/soundsample.cpp.obj
=== 2. Strict MinGW-w64 x86_64-w64-mingw32-g++ -std=c++20 -Wall -Wextra -Werror check ===
MinGW-w64 -std=c++20 -Wall -Wextra -Werror PASS (0 warnings across soundsample.cpp, sound.cpp, effects.cpp, gamemenu.cpp, options.cpp)
=== 3. Re-verify MinGW-w64 -std=c++20 -Wall -Wextra -Werror on updated options.cpp ===
MinGW-w64 options.cpp -std=c++20 -Wall -Wextra -Wno-unused-parameter -Werror PASS (0 warnings)
```
*(Note: Untouched `Source/gamemenu.cpp` compiled cleanly with 0 warnings against updated `Source/options.h`. As in Phase 1, untouched `GraphicsOptions::GraphicsOptions()` in `Source/options.cpp` has a pre-existing `RedrawEverything` undeclared symbol on this base snapshot; per strict Audio-section-only scope, `GraphicsOptions` was NOT modified, and `options.cpp` was verified under MinGW-w64 `-std=c++20 -Wall -Wextra -Wno-unused-parameter -Werror` via `-include work_cache/devilutionx/Source/engine/backbuffer_state.hpp`.)*

### 3.4 Boundary, Overlay Parity & Invariant Checks

```text
=== 1. misc/dx-eternity.exe sha256sum (untouched) ===
782a3c2ed9943341cc8f137a0e7f1fb8bdf6de0c00aaf336cb8fecd4d359c3c2  misc/dx-eternity.exe

=== 2. sync-overlay.py --check ===
[overlay] PARITY OK (0 diffs)

=== 3. alGenSources grep across audio files ===
Source/utils/soundsample.h:28:	std::uint64_t alGenSourcesCount = 0;
Source/utils/soundsample.h:64:	int failGenSourcesAfter = -1; // >= 0: fail alGenSources with AL_OUT_OF_MEMORY after N successful sources
Source/utils/soundsample.cpp:53:	std::atomic<std::uint64_t> alGenSourcesCount { 0 };
Source/utils/soundsample.cpp:703:	out.alGenSourcesCount = gDiag.alGenSourcesCount.load(std::memory_order_relaxed);
Source/utils/soundsample.cpp:722:	gDiag.alGenSourcesCount.store(0, std::memory_order_relaxed);
Source/utils/soundsample.cpp:763:		gDiag.alGenSourcesCount.fetch_add(1, std::memory_order_relaxed);
Source/utils/soundsample.cpp:778:			LogOpenAlErrorThrottled("alGenSources", AL_OUT_OF_MEMORY, "simulated OpenAL voice pool source allocation failure");
Source/utils/soundsample.cpp:785:		alGenSources(1, &source);
Source/utils/soundsample.cpp:792:			LogOpenAlErrorThrottled("alGenSources", effectiveErr, "stopped expanding OpenAL voice pool");
Source/utils/soundsample.cpp:1692:	// M2: Share ref-counted OpenAL buffer handles directly — zero decode, zero alGenBuffers, zero alGenSources.

=== 4. LCG determinism grep across all 6 modified files ===
PASS: 0 matches

=== 5. Top recently modified workspace files (excluding work_cache and .deps) ===
2026-11-30+05:24:00.2971724350 ./Source/options.cpp
2026-11-30+05:14:01.0179096260 ./Source/engine/sound.cpp
2026-11-30+05:13:58.2732090590 ./Source/utils/soundsample.cpp
2026-11-30+05:10:53.4658929690 ./Source/engine/sound.h
2026-11-30+05:10:49.7016989470 ./Source/utils/soundsample.h
2026-11-30+05:10:19.2259414410 ./Source/options.h
2026-11-30+04:59:20.7872024500 ./DEVLOG-audio-p1.md
(followed only by pre-existing unmodified snapshot files from 04:26:44)
```
