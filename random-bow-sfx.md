# Non-Repeating Randomized Bow Shot SFX (`Bow01.wav` – `Bow05.wav`)

## 1. Delivery Details
- **Branch:** `feature/randomized-bow-sfx` (branched directly from `main`; PR `#5` not merged)
- **Commits:** `3d9844b` (initial implementation), `efa99bf` (`.wav` asset adjustment + `random-bow-sounds.md`), plus `random-bow-sfx.md`
- **Pull Request:** https://github.com/john-eternity/dx-eternity/pull/8
- **Asset Format:** `sfx/misc/Bow01.wav` – `sfx/misc/Bow05.wav` in `dx-eternity.mpq` (matches all other `sgSFX[]` entries; `LoadAudioFile()` automatically probes `.mp3` first and then loads `.wav` cleanly via `dr_wav`, so both `.wav` and optional `.mp3` overrides work seamlessly).

---

## 2. Conflict Report vs PR `#5` (`feat(audio): OpenAL/EFX audio revamp`)
- **PR `#5` (`91f0747`) modified files:**
  - `DEVLOG-audio-p1.md`, `DEVLOG-audio-p2.md`, `DEVLOG-audio-p3.md`
  - `Source/effects.cpp`
  - `Source/engine/render/ground_fog.cpp`
  - `Source/engine/sound.cpp`, `Source/engine/sound.h`
  - `Source/engine/sound_position.cpp`, `Source/engine/sound_position.hpp`
  - `Source/options.cpp`, `Source/options.h`
  - `Source/utils/soundsample.cpp`, `Source/utils/soundsample.h`
- **Overlapping files:** **1 file only — `Source/effects.cpp`**.
  - PR `#5` touches lines `5` (`#include <cmath>`), `1046–1053` (`PlaySfxPriv` Euclidean `tileDist`), `1213–1225` (`SetLoopingSfxDirectLowPass` + `StopSFX`), and `1289` (`PumpOpenAlStreams()` in `sound_update`).
  - This branch's edits in `Source/effects.cpp` are strictly in disjoint hunks (`L14`, `L986–1050`, `L1126–1130`, `L1201–1203`, `L1377–1379`, `L1452–1498`), leaving every PR `#5` hunk and its 3-line diff context untouched.
- **Zero overlap on:** `Source/engine/bow_sfx.hpp` (new), `Source/effects.h`, `Source/monster.cpp`, `random-bow-sounds.md` (new), `random-bow-sfx.md` (new). All PR `#5` core audio engine files (`soundsample.{h,cpp}`, `sound.{h,cpp}`, `sound_position.{hpp,cpp}`, `options.{h,cpp}`) are completely untouched.
- **Rebase risk:** **Minimal (0 textual conflicts)** — verified via 3-way `git merge-file` of `Source/effects.cpp` against `91f0747~1` and `91f0747` (`exit=0`, 0 conflict markers).

---

## 3. Touched Files, Hook Points & Audio Decode Findings

### Touched Files (`file:line`)
- **`Source/engine/bow_sfx.hpp`** (new, `L1–200`):
  - `kBowSfxPathsBackslash` / `kBowSfxPathsSlash`: `"sfx\\misc\\Bow01.wav"`..`"sfx\\misc\\Bow05.wav"` and `"sfx/misc/Bow01.wav"`..`"sfx/misc/Bow05.wav"`.
  - `BowSfxSelector`: strictly local audio-only SplitMix64 PRNG (seeded via `std::random_device` + `steady_clock` + address entropy; never touches `GenerateRnd`), single global `lastIndex_` shared across players and archer mobs, O(N) non-repeating selection (`-1` fallback when 0 loaded; direct return without looping when 1 loaded; debounce-preference filtering for 80 ms `start_tc` avoidance).
  - `MonsterBowVolleyThrottle`: caps simultaneous archer mob bow releases at **2 per 40 ms window** (Diablo runs at 50 ms/tick) and defines `kMonsterBowVolumeTrim = -256` (~`-2.4 dB`) so multi-archer volleys respect channel/voice budgets, avoid transient clipping, and leave ≥ 3 of 5 variants off `start_tc` cooldown for player shots.
- **`Source/effects.h`**:
  - `L1069–1073`: appended `PS_BFIRE1`..`PS_BFIRE5` at the end of `enum _sfx_id` (zero shifting of existing enum values).
  - `L1114–1122`: declared `TryAcquireMonsterBowSfx(int &lVolume, bool &throttled)` with an inline `#ifdef NOSOUND` stub so `NOSOUND` builds link cleanly without modifying upstream `effects_stubs.cpp`.
- **`Source/effects.cpp`**:
  - `L14`: `#include "engine/bow_sfx.hpp"`.
  - `L986–990`: added `PS_BFIRE1`..`PS_BFIRE5` (`sfx_MISC`, `"sfx\\misc\\Bow01.wav"`..`"sfx\\misc\\Bow05.wav"`) to `sgSFX[]`.
  - `L994–1050`: global selector/throttle instances, dual-separator MPQ fallback loader (`LoadBowVariantFallbackPaths()` tries `sfx\misc\Bow0N.wav` then `sfx/misc/Bow0N.wav`), and `PickPlayerBowVariantSfx()`.
  - `L1126–1130` (**Player Hook**): in `PlaySfxPriv()`, resolves `pSFX == &sgSFX[PS_BFIRE]` (invoked from `Source/player.cpp:1054` `DoRangeAttack` for Arrow / FireArrow / LightningArrow / MultipleArrows primary release) after `gbSndInited`/`gbSoundOn`/`CalculateSoundPosition` checks pass; falls back cleanly to vanilla `bfire.wav` if 0 variants load. Hellfire secondary multi-arrow `IS_STING1` and magic `SpectralArrow` spell-bow SFX (`IS_FBALLBOW`, `LS_CBOLT`, `LS_HOLYBOLT`) remain preserved.
  - `L1201–1203`: invokes `LoadBowVariantFallbackPaths()` on `PrivSoundInit(sfx_MISC)` for upfront preload.
  - `L1377–1379`: resets selector/throttle/probe state in `effects_cleanup_sfx()`.
  - `L1452–1498`: implements `TryAcquireMonsterBowSfx()`.
- **`Source/monster.cpp`**:
  - `L4420–4431` (**Archer Mob Hook**): inside `PlayEffect()`, hooks `mode == MonsterSound::Attack && monster.mode == MonsterMode::RangedAttack && static_cast<MissileID>(monster.var1) == MissileID::Arrow` (called by `MonsterRangedAttack` at `L1317–1346` for all Skeleton Archers `MT_*SKELBW`, Goat Archers `MT_*GOATBW`, and unique archer bosses `Deadeye`, `Skullfire`, `Blackash the Burning`, `Bloodskin Darkbow`, `Gorestone`). Runs **after** `GenerateRnd(2)` (`L4405`) and `CalculateSoundPosition` (`L4417`), preserving all lockstep RNG, all monster vocalizations (`Hit`/`Death`/`Special`), non-archer attacks, and existing 3D spatialization/EFX/occlusion. Falls back cleanly to vanilla `sklbwa1/2.wav` or `goatba1/2.wav` if 0 variants load.

### Audio Pre-Decode & Format Findings (WAV vs MP3)
- **OpenAL path (default on both `main` and PR `#5`):** `PrivSoundInit(sfx_MISC)` -> `sound_file_load()` -> `LoadAudioFile()` -> `SoundSample::SetChunk(..., isMp3=false)` -> `DecodeMemoryToOpenAlBuffer()` (`Source/utils/soundsample.cpp:121-216`) **pre-decodes `.wav` files once on load** via `drwav_init_memory` + `drwav_read_pcm_frames_s16` into OpenAL 16-bit PCM buffers. `DuplicateFrom()` shares the ref-counted `OpenAlBuffer` — **zero per-shot decoding**.
- **Zero start-padding with `.wav`:** Using uncompressed `.wav` completely eliminates the MP3 encoder delay / start-padding (~13–50 ms) that bundled `dr_mp3 v0.6.34` does not strip from LAME/Xing headers, giving sample-accurate transient snap on bow release.
- **Mono authoring note for PR `#5`:** PR `#5` uploads a single native-channel buffer to OpenAL (no automatic stereo-to-mono downmix); authoring `Bow01.wav`–`Bow05.wav` as **mono 16-bit PCM WAV** ensures full 3D HRTF spatialization for archer mobs once PR `#5` merges.

---

## 4. Verification, Build Commands & Safety Confirmation

| Check | Exact Command | Exit Code | Result |
| --- | --- | --- | --- |
| Unit tests (`BowSfxSelector` + `MonsterBowVolleyThrottle`) | `g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wpedantic -ISource .../scratch/test_bow_sfx.cpp -o .../scratch/test_bow_sfx && .../scratch/test_bow_sfx` | `0` | **7/7 test suites passed** (0/1/2/5 variants, 100k non-repeat & uniformity, debounce preference, volley throttle + `uint32_t` wraparound), 0 warnings |
| Modified TUs (`-Wall -Wextra -Werror`) | `x86_64-w64-mingw32-g++ ... -Wall -Wextra -Werror -o /dev/null -c <TU>` for `effects.cpp`, `monster.cpp`, `monster.cpp -DNOSOUND` (using exact `work_cache/dx-build/build.ninja` flags) | `0` (all 3) | **0 warnings** |
| Synchronous Win64 build + binary verification | `bash tools/build.sh work_cache/dx-eternity-win64.exe` | `0` | `devilutionx.exe` built/stripped/verified: SHA-256 match OK, DLL allowlist OK (`SDL2.dll`, `discord_game_sdk.dll`, Windows system DLLs only), Chaos/secret scan OK, overlay parity OK (0 diffs) |
| PR `#5` 3-way merge check | `git merge-file -p ours base pr5` on `Source/effects.cpp` | `0` | **0 merge conflicts** |

### Scope Confirmation
- **Zero gameplay RNG impact:** No `GenerateRnd` calls added, removed, or reordered (`PlayEffect`'s existing `GenerateRnd(2)` at `Source/monster.cpp:4405` remains unconditional).
- **Zero save serialization or Closed Realm wire/server impact:** Strictly client-side audio only; no save structs, network packets, `dx-eternity-guard`, or `dx-eternity-realm` files were touched.
