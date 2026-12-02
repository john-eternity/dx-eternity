# DEVLOG — Audio Phase 3 FINAL (M1, M3, M5 + Caves `LS_LAVABUBBLES` Wall Occlusion)

Built directly on verified **AUDIO-P1** (C1, C2, C3, M2) and **AUDIO-P2** (H1, H2, H3, H4) for **DevilutionX: Eternity** (`DX:Eternity`, DevilutionX 1.5.4 fork, `devilution::` namespace).

---

## 1. Strict Scope & Isolation Summary

### Modified / Created Files (Zero Overlap with Non-Audio Subsystems)
| File | Role |
|---|---|
| `Source/engine/sound_position.hpp` | Declare shared `ComputeSoundAttenuationMillibels(float deltaX, float deltaY)`. |
| `Source/engine/sound_position.cpp` | Replace `ApproxDistance` attenuation with exact Euclidean `std::hypot` + NaN/Inf clamping + `ATTENUATION_MIN` cutoff. |
| `Source/utils/soundsample.h` | Add Phase 3 OpenAL diagnostics (`alBufferBytesUploaded`, `alMonoBuffersCreated`, `alStereoBuffersCreated`, `alStreamOpenCount`, `alStreamBuffersCreated`, `alStreamBuffersDeleted`, `alStreamRefillCount`, `alDirectFiltersCount`, `alDirectFiltersFailCount`), test fault hooks (`failGenDirectFiltersAfter`, `failGenStreamBuffersAfter`), `OpenAlStream` declarations, `PumpOpenAlStreams()`, `SoundSample::GetThrottleKey()`, and `SoundSample::SetDirectLowPassFilter()`. |
| `Source/utils/soundsample.cpp` | Single native-channel AL buffer upload (`AllocateSingleOpenAlBuffer()`), true OpenAL 4-buffer queued streaming (`OpenAlStream` + `PumpOpenAlStreams()` + runtime-owned background pump thread cleanly joined on teardown), per-voice direct `AL_FILTER_LOWPASS` (`directFilterId`), and `UpdateSpatialStateLocked()` aligned to `ComputeSoundAttenuationMillibels()`. |
| `Source/engine/sound.h` | Declare `LavaAudioOcclusionState`, `LavaAudioStepResult`, `EvaluateLavaAudioOcclusionStep()`, `SetLoopingSfxDirectLowPass()`, and `#ifdef DEVILUTIONX_AUDIO_TEST_HOOKS DuplicateSoundForTest()`. |
| `Source/engine/sound.cpp` | Remove global 5 ms `lastDuplicateTick` throttle in `DuplicateSound()`, replace with per-sample 25 ms `duplicateSampleLastTick` map keyed by `GetThrottleKey()`; tag music samples with `OpenAlVoicePriority::Music` prior to `SetChunkStream()`; call `PumpOpenAlStreams()` in `music_update_lobby_fade()`; implement `EvaluateLavaAudioOcclusionStep()`. |
| `Source/effects.cpp` | Align `PlaySfxPriv()` initial occlusion threshold to Euclidean `std::hypot > 4.0F`; call `PumpOpenAlStreams()` in `sound_update()`; implement `SetLoopingSfxDirectLowPass()` and reset direct low-pass on `StopSFX()`. |
| `Source/engine/render/ground_fog.cpp` | Update ONLY `SyncLavaBubbleAudio()` and lava stop-resets (`ResetCavesLavaBubbles()`, `UpdateCavesLavaBubblesSimulation()`) with tile-cached wall/cliff LOS occlusion, 2-tick hysteresis, 300 ms ramp, and direct low-pass filter control (zero edits to fog rendering or options). |
| `DEVLOG-audio-p3.md` | This standalone Phase 3 design & verification report. |

### Untouched / Preserved Boundaries
- `Source/effects.h`, `Source/options.{h,cpp}`, `Source/diablo.cpp`, `Source/DiabloUI/*`, `DEVLOG-client.md`, `tools/patches/openal-soft-1.23.1-eternity.patch`, `Source/net/*`, `misc/dx-eternity.exe`, and `SDL_audiolib`/Smacker (M4) were **not modified**.
- Deterministic `GenerateRnd` LCG state was **not touched** anywhere in Phase 3.

---

## 2. Design & Implementation Details

### 2.1 M1 — First-Frame Volume & Position Parity
- **Root Cause**: `CalculateSoundPosition()` previously used DevilutionX's octant `ApproxDistance` approximation while `UpdateSpatialStateLocked()` used Euclidean `std::hypot`, producing up to ~10% (~1–2 dB) first-frame gain/position jumps on diagonal offsets. `PlaySfxPriv()` also used `ApproxDistance` for its initial `> 4` tile occlusion threshold.
- **Fix**:
  - Added `ComputeSoundAttenuationMillibels(float deltaX, float deltaY)` (`Source/engine/sound_position.hpp:7`, `Source/engine/sound_position.cpp:10-26`): validates `std::isfinite` on inputs and `std::hypot(deltaX, deltaY)`, computes `std::round(static_cast<double>(tileDist) * -64.0)`, clamps to `[ATTENUATION_MIN, 0]`, and returns `ATTENUATION_MIN` on `NaN`/`Inf` or out-of-range offsets.
  - Wired both `CalculateSoundPosition()` (`Source/engine/sound_position.cpp:28-46`) and `UpdateSpatialStateLocked()` (`Source/utils/soundsample.cpp:2477`) to call `ComputeSoundAttenuationMillibels()`, yielding **0.000000 gain diff and 0.000000 position diff** between frame 0 (`PlayWith3D()`) and frame 1 (`UpdateOpenAlSpatialSources()`).
  - Updated `PlaySfxPriv()` (`Source/effects.cpp:1050`) to use `std::hypot(deltaX, deltaY) > 4.0F` so initial and live occlusion thresholds match identically.

### 2.2 M3 — Single Native-Channel AL Buffers (~3x RAM Reduction) & True OpenAL Queued Streaming
- **Single-Buffer Static Assets**:
  - Verified directly in patched OpenAL Soft 1.23.1 (`.deps/src/openal-soft-1.23.1/alc/alu.cpp:1689-1693`) that `AL_SOURCE_SPATIALIZE_SOFT = AL_FALSE` (`SpatializeMode::Off`) routes **both mono and stereo** buffers through `CalcNonAttnSourceParams()`, completely bypassing HRTF, 3D panning, and distance attenuation.
  - Replaced the legacy dual-buffer `AllocateOpenAlBufferPair()` with `AllocateSingleOpenAlBuffer()` (`Source/utils/soundsample.cpp:722`, called at lines `919` and `951`):
    - Mono SFX upload **1** `AL_FORMAT_MONO16` buffer (0 redundant stereo L/R copies — cutting static SFX OpenAL RAM **3.0x -> 1.0x**).
    - Stereo assets upload **1** `AL_FORMAT_STEREO16` buffer (0 unused mono downmix copies).
  - `DuplicateFrom()` (`Source/utils/soundsample.cpp:2661`) shares the ref-counted buffer handle with **0 decode, 0 `alGenBuffers`, 0 `alGenSources`**.
- **True Queued-Buffer OpenAL Streaming (`OpenAlStream`)**:
  - Implemented `struct OpenAlStream` (`Source/utils/soundsample.cpp:557`) using a 4-buffer ring (`kStreamBufferCount = 4`, `kStreamChunkFrames = 16384` ≈ 371 ms/buffer, ~1.5 s total buffered at 44.1 kHz, `Source/utils/soundsample.cpp:53-54`) backed by `drwav_init`/`drmp3_init` on `SDL_RWops` (WAV & MP3).
  - Music-priority tracks (`OpenAlVoicePriority::Music`, set before `SetChunkStream()` in `Source/engine/sound.cpp:1227,1259,1303,1309`) and streams `> 256 KB` open incrementally via `OpenAlStream` with **zero whole-file decode on open** and **zero 16 MB Aulib fallback cliff** (tested with a 17.64 MB stereo WAV: `aulib_fallbacks=0`).
  - Supports lobby seek-before-play (`SeekToMs()` before `Play()`), mid-stream `SeekToMs()` (`Source/utils/soundsample.cpp:2918-2941`), seamless looping, volume/fade updates, mute/unmute, and voice-pool steal immunity (`OpenAlVoicePriority::Music`).
  - **Refill Strategy & UI Loop Safety**: Audited `UiPollAndRender()` (`Source/DiabloUI/diabloui.cpp:1247-1273`, out of scope) and confirmed it does not invoke `sound_update()`. Therefore `OpenAlRuntime` spawns a single, lazy, mutex-guarded `streamPumpThread` (`OpenAlRuntime::EnsureStreamPumpThreadLocked()`, `Source/utils/soundsample.cpp:450`) that wakes every 80 ms *only while `activeStreamingSamples` is non-empty*, in addition to explicit `PumpOpenAlStreams()` (`Source/utils/soundsample.cpp:1589`) calls in `sound_update()` (`Source/effects.cpp:1312`) and `music_update_lobby_fade()` (`Source/engine/sound.cpp:1149`).
  - **Lifecycle & Teardown Invariant**: `DeinitOpenAlVoicePool()` (`Source/utils/soundsample.cpp:1433`) joins `streamPumpThread` cleanly **outside** `runtime->mutex`, stops all streaming sources, unqueues all queued buffers, detaches `AL_BUFFER = 0`, and deletes every stream `ALuint` buffer (`stream_bufs_created == stream_bufs_deleted` verified across rapid switches, mid-stream device reinits, and partial OOM failures).

### 2.3 M5 — Per-Sample Duplicate Throttle (Eliminating Global 5 ms Drop)
- **Root Cause**: `DuplicateSound()` previously used a single global `lastDuplicateTick` 5 ms gate, silently dropping unrelated simultaneous sounds (e.g., player swing + monster hit + potion drink occurring 1 ms apart).
- **Fix**:
  - Added `SoundSample::GetThrottleKey()` (`Source/utils/soundsample.h:111`, `Source/utils/soundsample.cpp:1640`) returning a stable identity key for the underlying shared buffer/asset.
  - Replaced global `lastDuplicateTick` with `duplicateSampleLastTick` (`std::unordered_map<const void *, uint32_t>`, `Source/engine/sound.cpp:654-714`) using `PerSampleDuplicateThrottleMs = 25` ms (cleared in `ClearDuplicateSounds()` at line `1001`).
  - Distinct simultaneous sounds 1 ms apart (or on the same tick) BOTH duplicate and acquire voices; same-sample rapid spam within 25 ms is cleanly throttled without starving other samples.

### 2.4 Caves `LS_LAVABUBBLES` Wall Occlusion & Direct Low-Pass Filter
- **Strictly Non-Positional Stereo Direct**: `LS_LAVABUBBLES` remains on `AL_SOURCE_SPATIALIZE_SOFT == AL_FALSE` (no HRTF, no 3D panning).
- **Per-Voice Direct `AL_FILTER_LOWPASS`**:
  - Each pooled voice allocates a dedicated `directFilterId` (`AL_FILTER_LOWPASS`) in `InitOpenAlVoicePool()` (`Source/utils/soundsample.cpp:1384,1412`) and deletes it in `DeinitOpenAlVoicePool()` (`Source/utils/soundsample.cpp:1500-1509`).
  - Allocation failures emit throttled C3 `LogError` and degrade gracefully (voices continue operating with volume attenuation only, zero crashes/leaks).
  - `SoundSample::SetDirectLowPassFilter(bool enabled, float gain, float gainHf)` (`Source/utils/soundsample.h:117`, `Source/utils/soundsample.cpp:2424`) attaches/updates `AL_DIRECT_FILTER` on active non-spatial loops without touching spatialization flags, and `StopSFX()` (`Source/effects.cpp:1242`) resets it to `(false, 1.0F, 1.0F)`.
- **Continuous Tile-Cached LOS Scan (`Source/engine/render/ground_fog.cpp:1050-1240`)**:
  - Recomputes only when `(player.x, player.y, currlevel)` changes using a stack-allocated `std::array` sorted by squared distance (`MaxHearRadius = 15`).
  - `IsLavaAudioTileOccluding(Point pt)` (`ground_fog.cpp:1059-1079`) blocks on `TileProperties::BlockLight | TileProperties::BlockMissile` plus elevated cave cliff overhang tiles (`IsCavesLavaTile(pt) && TileHasAny(piece, TileProperties::Solid)` with non-zero upper microtiles `DPieceMicros[piece].mt[2..MicroTileLen-1]`). Open lava rivers have none of these flags, so sound propagates freely over open lava.
  - `IsLavaTileOccluded()` (`ground_fog.cpp:1081-1089`) applies `LineClear` with **no `tileDist > 4` exemption** — lava 2 tiles away behind a rock wall or cliff is occluded.
  - If any in-range lava tile has clear LOS, selects the nearest unoccluded tile without muffling; if all in-range lava tiles are occluded, applies `-1500` mB penalty + direct low-pass (`AL_LOWPASS_GAIN: 1.0 -> 0.45`, `AL_LOWPASS_GAINHF: 1.0 -> 0.15`).
- **2-Tick Hysteresis & Smooth 300 ms Ramp (`Source/engine/sound.cpp:905-986`)**:
  - `EvaluateLavaAudioOcclusionStep()` requires 2 consecutive ticks of the new raw occlusion state before flipping `targetOccluded` (rejecting 1-tick corner flicker), then ramps `currentOcclusion` smoothly over `kRampDurationMs = 300.0F` ms (`dtMs` clamped to `100 ms`).

---

## 3. Verification Evidence (Verbatim Outputs)

### 3.1 MinGW-w64 Ninja Build + Dual-Toolchain Strict `-Wall -Wextra -Werror`
All 5 modified TUs (`utils/soundsample.cpp`, `engine/sound.cpp`, `engine/sound_position.cpp`, `effects.cpp`, `engine/render/ground_fog.cpp`) compiled with **0 errors and 0 warnings** under both MinGW-w64 C++20 (`x86_64-w64-mingw32-g++`) and Native Linux C++17 (`g++`):

```text
[MINGW -Wall -Wextra -Werror] utils/soundsample.cpp
[MINGW -Wall -Wextra -Werror] engine/sound.cpp
[MINGW -Wall -Wextra -Werror] engine/sound_position.cpp
[MINGW -Wall -Wextra -Werror] effects.cpp
[MINGW -Wall -Wextra -Werror] engine/render/ground_fog.cpp
MINGW_WERROR_ALL_5_TUS_PASS
[NATIVE g++ -std=c++17 -Wall -Wextra -Werror] utils/soundsample.cpp
[NATIVE g++ -std=c++17 -Wall -Wextra -Werror] engine/sound.cpp
[NATIVE g++ -std=c++17 -Wall -Wextra -Werror] engine/sound_position.cpp
[NATIVE g++ -std=c++17 -Wall -Wextra -Werror] effects.cpp
[NATIVE g++ -std=c++17 -Wall -Wextra -Werror] engine/render/ground_fog.cpp
NATIVE_WERROR_ALL_5_TUS_PASS
```

### 3.2 Native Linux Halting ASan + UBSan + LSan Phase 3 Test Suite (Cases `(a)`–`(g)`)
Compiled with `g++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -DDEVILUTIONX_AUDIO_TEST_HOOKS` against real patched OpenAL Soft 1.23.1 (`work_cache/openal-native-install`) and ASan-instrumented `libSDL_audiolib.a`, executed under:
`ALSOFT_DRIVERS=null SDL_AUDIODRIVER=dummy ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`

```text
=== CASE (a): Full AUDIO-P1 + AUDIO-P2 Regression Suite ===
  [LOG:INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [LOG:INFO] OpenAL initialized: device='No Output' requestedMode=Speakers voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [LOG:INFO] OpenAL initialized: device='No Output' requestedMode=Headphones voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
  [LOG:INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
PASS (a): P1_620samples_pool128_stealProtect=OK P2_H1H2H3H4=OK mono_bufs=620 stereo_bufs=0 fallbacks=0

=== CASE (b): M1 First-Frame Volume & Position Parity Proof ===
PASS (b): M1_first_frame_parity=OK tested_offsets=7 max_gain_diff=0.000000 max_pos_diff=0.000000 (0.000 dB / 0.000 tile step)

=== CASE (c): M3 Single-Buffer Memory & >16 MB OpenAL Streaming Music ===
  (c1) mono_1s: bufs=1 bytes=44100 (1.0x vs 3.0x legacy) | stereo_1s: bufs=1 mono_downmix=0 bytes=88200
  [LOG:INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  (x5 mid-stream reinits)
PASS (c): M3_single_buffer=OK big_17mb_bytes=17640044 aulib_fallbacks=0 stream_bufs_created=64 deleted=64 seek_pre_and_mid=OK rapid_switch_10x=OK mid_stream_reinit_5x=OK

=== CASE (d): M5 Per-Sample Duplicate Throttle Proof (Zero Global 5ms Drop) ===
PASS (d): M5_distinct_1ms_both_played=OK voice_acquires_delta=2 same_sample_spam_throttled=OK distinct_C_same_tick=OK

=== CASE (e): Caves LS_LAVABUBBLES Wall Occlusion, 2-Tick Hysteresis, 300ms Ramp & Direct Low-Pass ===
PASS (e): lava_clear_mB=-303 lava_2tile_occluded_mB=-1803 delta=-1500mB direct_LPF=(0.45,0.15) spatialize=OFF hysteresis_2tick=OK ramp_300ms=OK mixed_select_unoccluded=OK

=== CASE (f): Negative OOM Test (Direct Filter + Stream Buffer Failures) ===
  [LOG:INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
  [LOG:ERR] OpenAL alGenBuffers(stream) failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL stream ring buffer allocation failure
  [LOG:ERR] OpenAL SetChunkStream failed: AL_INVALID_OPERATION (0xa004) OpenAL queued stream open failed; falling back to Aulib
PASS (f): direct_filter_OOM_degrade=OK stream_ring_partial_OOM_0leaks=OK C3_throttled_LogError=OK

=== CASE (g): Full Deinit/Reinit x5 Stress (Streaming Music + Occluded Lava + 3D Reverb) ===
  [LOG:INFO] OpenAL initialized: device='No Output' requestedMode=Auto voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_BASIC_SOFT (0x19ae) hrtf=DISABLED specifier=''
PASS (g): combined_deinit_reinit_5x=OK stream_bufs_created=20 deleted=20 zero_leaks=OK

ALL 7 AUDIO PHASE-3 STRESS & UNIT TESTS PASSED (0 errors, awaiting LSan exit check).
EXIT_CODE=0
```

### 3.3 Boundary & Invariant Audits
- **Overlay Parity**: `python3 tools/sync-overlay.py --check` -> `[overlay] PARITY OK (0 diffs)`
- **`alGenSources` Audit**: `grep -rn "alGenSources" Source/` -> ONLY called inside `InitOpenAlVoicePool()` (`Source/utils/soundsample.cpp:1280`); zero calls in load, stream open, or `DuplicateFrom()`.
- **Deterministic LCG Audit**: `grep -rnE "GenerateRnd|SetRndSeed|AdvanceRndSeed"` across all 8 modified files -> ONLY pre-existing `RndSFX` in `Source/effects.cpp:1096-1107`; zero new LCG touches.
- **Protected Binary Integrity**: `sha256sum misc/dx-eternity.exe` -> `782a3c2ed9943341cc8f137a0e7f1fb8bdf6de0c00aaf336cb8fecd4d359c3c2` (unchanged).

---

## 4. Verified Assumptions & Residual Notes
- **OpenAL EFX `AL_DIRECT_FILTER` Write-Only Semantics**: Confirmed against real OpenAL Soft 1.23.1 that `AL_DIRECT_FILTER` (`0x20005`) is valid for `alSourcei()` only (not `alGetSourcei()`). Production code strictly uses `alSourcei(..., AL_DIRECT_FILTER, ...)` and never calls `alGetSourcei` on it.
- **Stream Refill Thread Safety**: `OpenAlRuntime::streamPumpThread` locks `runtime->mutex` solely for OpenAL stream unqueue/decode/requeue work and is always joined **outside** `runtime->mutex` in `DeinitOpenAlVoicePool()`, preventing lock-inversion deadlocks and static-destruction-order races under halting ASan+LSan.
- **No Unintended Scope Edits**: Verified via file timestamps that only the 8 allowed `Source/` files + `DEVLOG-audio-p3.md` were modified.
