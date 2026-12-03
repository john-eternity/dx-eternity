# Non-Repeating Randomized Melee Swing SFX (`swing01.wav` – `swing03.wav`)

## 1. Delivery Details
- **Branch:** `feature/randomized-swing-sfx` (branched directly from `origin/main` @ `b500207`, post-PR `#5` OpenAL/EFX revamp and PR `#8` randomized bow SFX)
- **Asset Format:** `sfx/misc/swing01.wav`, `sfx/misc/swing02.wav`, `sfx/misc/swing03.wav` in `dx-eternity.mpq` (matches all `sgSFX[]` entries; `LoadAudioFile()` probes `.mp3` first and loads `.wav` via `dr_wav` with zero encoder start-padding).

---

## 2. Conflict Report vs Open PRs (`#7`, `#10`) & Merged Audio Revamp (`#5`)
- **Merged PR `#5` (`feat/openal-audio-revamp`) & PR `#8` (`feature/randomized-bow-sfx`):** Already on `origin/main` (`b500207`). Zero overlap with OpenAL/EFX core files (`soundsample.{h,cpp}`, `sound.{h,cpp}`, `sound_position.{hpp,cpp}`, `options.{h,cpp}`).
- **Open PR `#7` (`balance/class-skills-rebalance`) & PR `#10` (`feature/torment-yellow-perfect-items`):** **Zero overlapping files** — neither PR touches `Source/effects.h`, `Source/effects.cpp`, or `Source/engine/swing_sfx.hpp`.
- **Rebase risk:** **None (0 conflicts)**.

---

## 3. Touched Files, Hook Points & Audio Decode Findings

### Touched Files (`file:line`)
- **`Source/engine/swing_sfx.hpp`** (new, `L1–168`):
  - `kSwingSfxPathsBackslash` / `kSwingSfxPathsSlash`: `"sfx\\misc\\swing01.wav"`..`"sfx\\misc\\swing03.wav"` and `"sfx/misc/swing01.wav"`..`"sfx/misc/swing03.wav"`.
  - `SwingSfxSelector`: strictly local audio-only SplitMix64 PRNG (seeded via `std::random_device` + `steady_clock` + address entropy; never touches `GenerateRnd`), single global `lastIndex_` across all player swings, O(N) non-repeating selection (`-1` fallback when 0 loaded; direct return without looping when 1 loaded; debounce-preference filtering for `snd_play_snd_ex`'s 80 ms `start_tc` window).
- **`Source/effects.h`**:
  - `L1074–1076`: appended `PS_SWING_VAR1`, `PS_SWING_VAR2`, `PS_SWING_VAR3` after `PS_BFIRE5` (before `SFX_NONE = -1`) — zero shifting of existing `_sfx_id` values.
- **`Source/effects.cpp`**:
  - `L16`: `#include "engine/swing_sfx.hpp"`.
  - `L993–995`: added `PS_SWING_VAR1`..`PS_SWING_VAR3` (`sfx_MISC`, `"sfx\\misc\\swing01.wav"`..`"sfx\\misc\\swing03.wav"`) to `sgSFX[]`.
  - `L1002–1003`, `L1059–1111`: global `gSwingSfxSelector` / `gSwingVariantsProbed`, dual-separator MPQ fallback loader (`LoadSwingVariantFallbackPaths()`), and `PickSwingVariantSfx()`.
  - `L1192–1196` (**Player Melee Swing Hook**): in `PlaySfxPriv()`, intercepts both `pSFX == &sgSFX[PS_SWING]` and `pSFX == &sgSFX[PS_SWING2]` (emitted by `Source/player.cpp:927` `DoAttack()` -> `PlaySfxLoc(PS_SWING, player.position.tile)` -> `RndSFX(PS_SWING)`) after audibility/culling checks pass. Preserves `RndSFX()`'s existing `GenerateRnd(2)` call at `L1210` (zero lockstep RNG drift), 2D self-centered playback, remote co-op 3D spatialization, EFX reverb, and occlusion. If all 3 custom variants are missing, falls back cleanly to vanilla `swing.wav` / `swing2.wav`.
  - `L1269`: invokes `LoadSwingVariantFallbackPaths()` on `PrivSoundInit(sfx_MISC)` for upfront preload.
  - `L1467–1468`: resets `gSwingVariantsProbed` and `gSwingSfxSelector` in `effects_cleanup_sfx()`.

### Audio Pre-Decode & Format Confirmation
- **Zero changes to audio decoders / pre-decoding:** `Source/utils/soundsample.{h,cpp}`, `Source/engine/sound.{h,cpp}`, `DecodeMemoryToOpenAlBuffer()`, `LoadAudioFile()`, and `dr_mp3.h` were **never touched**.
- **Pre-decode on load:** `PrivSoundInit(sfx_MISC)` pre-decodes `swing01.wav`–`swing03.wav` once via `dr_wav` into OpenAL 16-bit PCM buffers; `DuplicateFrom()` shares the ref-counted `OpenAlBuffer` (zero per-swing decoding, zero MP3 start-padding).
- **Mono authoring note:** Author `swing01.wav`–`swing03.wav` as **mono 16-bit PCM WAV** so remote co-op melee swings spatialize cleanly under PR `#5`'s single native-channel OpenAL upload.

---

## 4. Verification, Build Commands & Safety Confirmation

| Check | Exact Command | Exit Code | Result |
| --- | --- | --- | --- |
| Unit tests (`SwingSfxSelector`) | `g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wpedantic -ISource .../scratch/test_swing_sfx.cpp -o .../scratch/test_swing_sfx && .../scratch/test_swing_sfx` | `0` | **6/6 test suites passed** (0/1/2/3 variants, 100k non-repeat & uniformity, debounce preference, default-seeded PRNG), 0 warnings |
| Modified + caller TUs (`-Wall -Wextra -Werror`) | `x86_64-w64-mingw32-g++ ... -Wall -Wextra -Werror -o /dev/null -c <TU>` for `effects.cpp`, `player.cpp` | `0` (both) | **0 warnings** |
| Win64 MinGW build + PE binary verification | `ninja -C work_cache/dx-build -j"$(nproc)" devilutionx` + strip + `verify-binary.py` | `0` | `devilutionx.exe` built/stripped/verified: SHA-256 `f9ecaa0d...`, DLL allowlist OK (`SDL2.dll`, `discord_game_sdk.dll`, Windows system DLLs only), Chaos/secret scan OK, embedded `DX-Eternity Beta v0.9r` |

### Scope Confirmation
- **Zero gameplay RNG impact:** No `GenerateRnd` calls added, removed, or reordered (`RndSFX`'s `case PS_SWING:` `GenerateRnd(2)` remains untouched).
- **Zero save serialization or Closed Realm wire/server impact:** Strictly client-side audio only; no save structs, network packets, `dx-eternity-guard`, or `dx-eternity-realm` files were touched.
