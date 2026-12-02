# DevilutionX: Eternity — Audio Phase 1 (OpenAL Audit C1, C2, C3, M2)

**Branch / Scope:** Isolated Audio Phase 1 side branch (source-only + standalone report doc; zero overlap with parallel main branch work).
**Release Packaging:** Not packaged (`misc/dx-eternity.exe` and `DEVLOG-client.md` intentionally untouched; release packaging deferred until merge onto main).

---

## 1. Exact Modified & Created Files (Zero-Overlap Boundary)

| File | Action | Line Count | Purpose |
| :--- | :--- | ---: | :--- |
| `Source/utils/soundsample.h` | Modified | 219 | Voice priority enum (`OpenAlVoicePriority`), `OpenAlDiagnostics`, bounded voice pool lifecycle API, throttled error diagnostics API, decoupled `SoundSample` fields (no permanent `al_source_`), `DEVILUTIONX_AUDIO_TEST_HOOKS` fault injection config. |
| `Source/utils/soundsample.cpp` | Modified | 1718 | Mutex-guarded `OpenAlRuntime` + `OpenAlBuffer` shared ownership, fixed 128-voice bounded OpenAL pool (`InitOpenAlVoicePool` / `DeinitOpenAlVoicePool`), lazy voice acquisition + priority-aware voice stealing with hard protection for `Music` and `LoopingSfx`, M2 zero-redecode `DuplicateFrom()` & pre-decode readiness/buffer allocation, C3 throttled `LogError` diagnostics. |
| `Source/engine/sound.cpp` | Modified | 1211 | Expanded `BuildOpenAlContextAttrs()` requesting `ALC_MONO_SOURCES = 256` and `ALC_STEREO_SOURCES = 64`, one-shot `LogInfo` negotiated capability report (`LogOpenAlNegotiatedCaps`), voice pool init/teardown wiring in `InitOpenAl()`/`DeinitOpenAl()`, explicit error logging on all OpenAL/EFX/ALC failure paths, `OpenAlVoicePriority::Music` tagging in `music_start_lobby()` and `music_start()`. |
| `DEVLOG-audio-p1.md` | Created | — | Standalone design, invariant, and verbatim verification proof report. |

**Explicitly Untouched (Zero-Overlap Compliance):**
- `Source/engine/sound.h`, `Source/effects.cpp`, `Source/diablo.cpp`, `Source/CMakeLists.txt`, `CMakeLists.txt`, `DEVLOG-client.md`, `Source/options.cpp`, `Source/engine/dx.cpp`, `Source/gamemenu.cpp`, `Source/qol/stash.cpp`, `Source/DiabloUI/*`, `Source/net/*`, `Source/items.cpp`, `Source/loadsave.cpp`, `Source/engine/render/*`, `tools/patches/openal-soft-1.23.1-eternity.patch`, `misc/dx-eternity*.exe`.
- Phase 2 / Phase 3 items (H1–H4, M1, M3, M4, M5 5 ms duplicate throttle, Caves `LS_LAVABUBBLES` wall occlusion) were intentionally NOT implemented.

---

## 2. Design Architecture & Line Citations

### 2.1 C1 & C2 — Bounded OpenAL Voice Pool & Decoupled Shared Buffers
- **Buffer/Source Decoupling (`Source/utils/soundsample.h:190-206`, `Source/utils/soundsample.cpp:205-345`):**
  - Removed permanent per-sample `ALuint al_source_` from `SoundSample`.
  - Decoded OpenAL PCM buffers (`monoId`, `stereoId`, `durationMs`, `sampleRate`, `channels`, `runtime`) are owned by ref-counted `std::shared_ptr<OpenAlBuffer>` (`Source/utils/soundsample.cpp:294`).
  - `SetChunk()` (`Source/utils/soundsample.cpp:1546`), `SetChunkStream()` (`Source/utils/soundsample.cpp:1518`), and `DuplicateFrom()` (`Source/utils/soundsample.cpp:1493`) perform **zero** `alGenSources` calls.
- **Expanded Context Source Headroom (`Source/engine/sound.cpp:285-308`):**
  - Enlarged `BuildOpenAlContextAttrs(ALCdevice *device, ALCint (&attrs)[16])` to request `ALC_MONO_SOURCES = 256` (`line 292`) and `ALC_STEREO_SOURCES = 64` (`line 294`) alongside existing HRTF / `ALC_OUTPUT_MODE_SOFT` attributes.
- **Fixed Bounded Voice Pool (`Source/utils/soundsample.h:40-45`, `Source/utils/soundsample.cpp:657-835`, `Source/engine/sound.cpp:405-413, 514`):**
  - `InitOpenAlVoicePool(kDefaultOpenAlVoicePoolSize /*= 128*/)` allocates up to 128 reusable OpenAL sources once during `InitOpenAl()`, pre-configuring shared defaults (`AL_ROLLOFF_FACTOR`, `AL_REFERENCE_DISTANCE`, `AL_MAX_DISTANCE`, `AL_AIR_ABSORPTION_FACTOR`). If 0 sources can be allocated, `InitOpenAl()` tears down cleanly and disables OpenAL so audio degrades cleanly to Aulib.
- **Lazy Acquisition, Reclaim & Priority-Aware Voice Stealing (`Source/utils/soundsample.cpp:1054-1289`, `Source/engine/sound.cpp:1082, 1131`):**
  - `Play()` (`line 1253`) and `PlayWith3D()` (`line 1266`) acquire a pooled voice lazily inside `PlayOpenAl()` (`line 1054`) under `runtime->mutex`:
    1. Reuse the sample's currently bound pooled slot if it already owns one.
    2. Claim any unassigned free slot (`owner == nullptr`).
    3. Reclaim any slot whose `AL_SOURCE_STATE` is `AL_STOPPED` or `AL_INITIAL` (detaching old owner & spatial tracking).
    4. Priority-aware stealing: if all pooled slots are actively playing, scan only slots with `voice.priority == OpenAlVoicePriority::OneShotSfx` (`line 1145`) and steal the quietest active one-shot (tie-broken by oldest `playSeq`).
  - **Hard Protection:** `OpenAlVoicePriority::Music` (set explicitly in `music_start_lobby()` at `sound.cpp:1082` and `music_start()` at `sound.cpp:1131`, and automatically escalated for `numIterations == 0`) and `OpenAlVoicePriority::LoopingSfx` (set automatically for `loop == true` in `PlayWith3D()` and `numIterations == 0` in `Play()`) are **never** eligible for stealing. If every pooled slot is occupied by protected Music/Looping SFX, one-shot playback cleanly fails with a throttled `LogError` without touching any protected voice.
  - **Seek-Before-Play Preservation (`Source/utils/soundsample.h:195`, `Source/utils/soundsample.cpp:1220-1228, 1685-1715`):** `SeekToMs()` stores `pending_seek_ms_` when called before `Play(0)` (e.g., `music_start_lobby()`), and `PlayOpenAl()` applies `AL_SEC_OFFSET` immediately upon lazy voice binding.

### 2.2 C3 — Eliminated Silent OpenAL Failures & Structured Diagnostics
- **Throttled Error Logger (`Source/utils/soundsample.h:48-50`, `Source/utils/soundsample.cpp:567-622`):**
  - `LogOpenAlErrorThrottled()` maps OpenAL error codes to readable symbolic names via `OpenAlErrorToString()` and logs via `LogError` for the first 8 occurrences per operation, then throttles to 1 log per 64 occurrences to avoid runtime log spam while recording exact `loggedErrorCount` / `loggedThrottledCount` metrics.
- **No Silent Swallowing (`Source/utils/soundsample.cpp` & `Source/engine/sound.cpp`):**
  - Every `alGenSources`, `alGenBuffers`, `alBufferData`, `alSourcePlay`, `alDeleteSources`, `alDeleteBuffers`, `alcOpenDevice`, `alcCreateContext`, `alcMakeContextCurrent`, `alcResetDeviceSOFT`, and EFX allocation/configuration path checks and explicitly logs errors.
- **Startup Capability Banner (`Source/engine/sound.cpp:310-360, 508, 772`):**
  - `LogOpenAlNegotiatedCaps()` logs once at `LogInfo` during `InitOpenAl()` (and on HRTF hot-reload): device name, `voicePool`, negotiated `mono`/`stereo`/`freq`/`auxSends`, `ALC_OUTPUT_MODE_SOFT` symbolic name + hex value, and `ALC_HRTF_STATUS_SOFT` + specifier.

### 2.3 M2 — Zero Double-Decode on Fallback & Zero Re-Decode on Duplicates
- **Pre-Decode Readiness & Buffer Allocation (`Source/utils/soundsample.cpp:347-405, 1518-1562`):**
  - `SetChunk()` and `SetChunkStream()` check `IsOpenAlActive() && IsOpenAlVoicePoolReady()` **before** invoking `dr_wav`/`dr_mp3`.
  - Inside `CreateOpenAlBufferFromMemory()`, `alGenBuffers(2, ids)` is allocated **before** running full PCM decode so `AL_OUT_OF_MEMORY` fails fast with **zero** wasted CPU decode work before falling back to Aulib.
- **Zero-Redecode Shared Duplicates (`Source/utils/soundsample.cpp:1493-1516`):**
  - When `other.al_buffer_ != nullptr`, `DuplicateFrom(other)` simply shares `other.al_buffer_` and `other.al_runtime_` (zero `dr_wav`/`dr_mp3` decode, zero `alGenBuffers`/`alBufferData`, zero `alGenSources`).
  - When `other` is on the non-OpenAL Aulib fallback path (`other.al_buffer_ == nullptr`), `DuplicateFrom(other)` goes straight to `SetChunkAulibFallback()` / `SetChunkStreamAulibFallback()` and **never** retries OpenAL decoding or `alGenBuffers`.

### 2.4 Resource Lifetime & Thread-Safety Invariants
- **No Static-Destruction Order Fiasco (`Source/utils/soundsample.cpp:205-345, 759-835`):**
  - `OpenAlRuntime` (holding `std::mutex mutex`, `voices`, `liveBuffers`, `trackedSpatialSamples`, and extension flags) is managed via `std::shared_ptr<OpenAlRuntime>` held by both `OpenAlBuffer` and `SoundSample`.
  - Even file-scope `SoundSample` objects (such as `music` in `sound.cpp`) destroyed during C++ static teardown safely lock a valid `OpenAlRuntime` with zero UAF and zero leaks.
- **Safe Buffer Detach & Teardown Ordering (`Source/utils/soundsample.cpp:310-345, 759-835`):**
  - `~OpenAlBuffer()` locks `runtime->mutex`, removes itself from `liveBuffers`, stops & detaches `AL_BUFFER = 0` on any pooled voice referencing `monoId`/`stereoId`, then deletes both AL buffers.
  - `DeinitOpenAlVoicePool()` runs at the very start of `DeinitOpenAl()` (`sound.cpp:514`, before EFX and `alcDestroyContext`), marks `runtime->active = false`, stops/detaches/deletes all pooled voices (clearing every owner's `al_voice_slot_` and `spatial_tracked_`), clears `trackedSpatialSamples`, and deletes + zeroes all registered `OpenAlBuffer` handles while the AL context is still current.
- **Zero Deterministic LCG Perturbation:** Zero references to `GenerateRnd`, `SetRndSeed`, or `AdvanceRndSeed` in any audio file.

---

## 3. Verbatim Verification Proofs

### 3.1 Native Linux ASan + UBSan + LSan Audio Stress Test (Cases a–e)

Command:
```bash
ALSOFT_DRIVERS=null ALSOFT_LOGLEVEL=0 SDL_AUDIODRIVER=dummy \
ASAN_OPTIONS="detect_leaks=1:halt_on_error=1:abort_on_error=1" \
UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
./work_cache/audio_p1_test/audio_p1_stress_test
```

Verbatim output (against real patched static OpenAL Soft 1.23.1 + static `SDL_audiolib` + real `Source/utils/soundsample.cpp`, `Source/engine/sound.cpp`, `Source/options.cpp`):
```text
=== TEST (a): 500+ Sample Load Test (620 samples: 350 SFX + 192 Monster + 78 Stream) ===
  [SDL_INFO] OpenAL initialized: device='No Output' voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
PASS (a): loaded=620 OpenAL-backed=620 alGenSources_at_load=0 alGenBuffers=620 alOOM=0 aulibFallback=0 late_500_to_619_played=120

=== TEST (b): 250+ Concurrent/Overlapping Play + Voice Stealing + Hard Music/Loop Protection ===
  (b1) Reclaim check: voiceReclaimCount=32 voiceStealCount=0
PASS (b): total_oneshots=262 protected_music=2/2 protected_loops=4/4 quiet_remaining=0 loud_active=122 voiceStealCount=140 lobbySeekMs=1500

=== TEST (c): M2 Zero-Redecode Assertion (DuplicateFrom OpenAL + Non-OpenAL Fallback) ===
  (c1) OpenAL clones=120: decodeCount=0 alGenBuffers=0 alGenSources=0
  [SDL_ERROR] OpenAL alGenSources failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL voice pool source allocation failure
  [SDL_ERROR] Failed to initialize OpenAL voice pool (0 sources available); disabling OpenAL and falling back to Aulib
  [SDL_INFO] OpenAL initialized: device='No Output' voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
PASS (c): OpenAL_120_clones(decode=0,genBuf=0,genSrc=0) Fallback_120_clones+reinit(decode=0,genBuf=0,genSrc=0)

=== TEST (d): C3 Negative Failure Test (Simulated OOM / Partial Pool / Buffer Fail / Exhaustion) ===
  [SDL_ERROR] OpenAL alGenSources failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL voice pool source allocation failure
  [SDL_ERROR] Failed to initialize OpenAL voice pool (0 sources available); disabling OpenAL and falling back to Aulib
  (d1) failGenSourcesAfter=0: OpenAL disabled cleanly, loggedErrorCount=1, wastedDecode=0
  [SDL_ERROR] OpenAL alGenSources failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL voice pool source allocation failure
  [SDL_INFO] OpenAL initialized: device='No Output' voicePool=16 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
  (d2) Partial pool (16 voices): alOOM=1 voiceStealCount=14
  [SDL_INFO] OpenAL initialized: device='No Output' voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
  [SDL_ERROR] OpenAL alGenBuffers failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL buffer allocation failure
  [SDL_ERROR] OpenAL SetChunk failed: AL_INVALID_OPERATION (0xa004) OpenAL buffer creation failed; falling back to Aulib
  [SDL_ERROR] OpenAL alGenBuffers failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL buffer allocation failure
  [SDL_ERROR] OpenAL SetChunk failed: AL_INVALID_OPERATION (0xa004) OpenAL buffer creation failed; falling back to Aulib
  [SDL_ERROR] OpenAL alGenBuffers failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL buffer allocation failure
  [SDL_ERROR] OpenAL SetChunk failed: AL_INVALID_OPERATION (0xa004) OpenAL buffer creation failed; falling back to Aulib
  [SDL_ERROR] OpenAL alGenBuffers failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL buffer allocation failure
  [SDL_ERROR] OpenAL SetChunk failed: AL_INVALID_OPERATION (0xa004) OpenAL buffer creation failed; falling back to Aulib
  [SDL_ERROR] OpenAL alGenBuffers failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL buffer allocation failure
  [SDL_ERROR] OpenAL SetChunk failed: AL_INVALID_OPERATION (0xa004) OpenAL buffer creation failed; falling back to Aulib
  [SDL_ERROR] OpenAL alGenBuffers failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL buffer allocation failure
  [SDL_ERROR] OpenAL SetChunk failed: AL_INVALID_OPERATION (0xa004) OpenAL buffer creation failed; falling back to Aulib
  [SDL_ERROR] OpenAL alGenBuffers failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL buffer allocation failure
  [SDL_ERROR] OpenAL SetChunk failed: AL_INVALID_OPERATION (0xa004) OpenAL buffer creation failed; falling back to Aulib
  [SDL_ERROR] OpenAL alGenBuffers failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL buffer allocation failure [occurrence #8; further occurrences throttled 1/64]
  [SDL_ERROR] OpenAL SetChunk failed: AL_INVALID_OPERATION (0xa004) OpenAL buffer creation failed; falling back to Aulib [occurrence #8; further occurrences throttled 1/64]
  [SDL_ERROR] OpenAL alGenBuffers failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL buffer allocation failure [occurrence #64]
  [SDL_ERROR] OpenAL SetChunk failed: AL_INVALID_OPERATION (0xa004) OpenAL buffer creation failed; falling back to Aulib [occurrence #64]
  (d3) alGenBuffers OOM x80: emitted_LogError=9 throttled=142 wastedDecode=0 fallbacks=80
  [SDL_ERROR] OpenAL alGenSources failed: AL_OUT_OF_MEMORY (0xa005) simulated OpenAL voice pool source allocation failure
  [SDL_INFO] OpenAL initialized: device='No Output' voicePool=8 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
  [SDL_ERROR] OpenAL AcquireVoice failed: AL_OUT_OF_MEMORY (0xa005) no stealable one-shot OpenAL voice available (all voices are protected music/looping SFX)
  [SDL_ERROR] OpenAL AcquireVoice failed: AL_OUT_OF_MEMORY (0xa005) no stealable one-shot OpenAL voice available (all voices are protected music/looping SFX)
  [SDL_ERROR] OpenAL AcquireVoice failed: AL_OUT_OF_MEMORY (0xa005) no stealable one-shot OpenAL voice available (all voices are protected music/looping SFX)
  [SDL_ERROR] OpenAL AcquireVoice failed: AL_OUT_OF_MEMORY (0xa005) no stealable one-shot OpenAL voice available (all voices are protected music/looping SFX)
  [SDL_ERROR] OpenAL AcquireVoice failed: AL_OUT_OF_MEMORY (0xa005) no stealable one-shot OpenAL voice available (all voices are protected music/looping SFX)
  [SDL_ERROR] OpenAL AcquireVoice failed: AL_OUT_OF_MEMORY (0xa005) no stealable one-shot OpenAL voice available (all voices are protected music/looping SFX)
  [SDL_ERROR] OpenAL AcquireVoice failed: AL_OUT_OF_MEMORY (0xa005) no stealable one-shot OpenAL voice available (all voices are protected music/looping SFX)
  [SDL_ERROR] OpenAL AcquireVoice failed: AL_OUT_OF_MEMORY (0xa005) no stealable one-shot OpenAL voice available (all voices are protected music/looping SFX) [occurrence #8; further occurrences throttled 1/64]
PASS (d): d1(init_oom)=OK d2(partial_16)=OK d3(genBuf_oom_throttled)=OK d4(all_protected_exhaustion: rejected=24 stolen=0 throttled=16)

=== TEST (e): Teardown, Mid-Playback Destruction & Multi-Cycle Re-Init Stress (ASan+UBSan+LSan) ===
  [SDL_INFO] OpenAL initialized: device='No Output' voicePool=128 caps(mono=256 stereo=64 freq=48000Hz auxSends=2) outputMode=ALC_STEREO_HRTF_SOFT (0x19b2) hrtf=ENABLED specifier='default-44100'
PASS (e): mid_playback_destroys=OK move_active_voice=OK spatial_updates=OK deinit_reinit_cycles=5 survivors_cleaned=32

ALL 5 AUDIO PHASE-1 STRESS TESTS PASSED (0 errors, awaiting LSan exit check).
EXIT_CODE=0
```

### 3.2 Native Linux Strict Compile Check (`-std=c++17 -Wall -Wextra -Werror`)

```text
=== Native Production Compile Check (-Wall -Wextra -Werror) ===
Production compile PASS (0 warnings)
=== Native ASan+UBSan+TestHooks Compile Check (-Wall -Wextra -Werror) ===
ASan+UBSan+TestHooks compile PASS (0 warnings)
```

### 3.3 MinGW-w64 Win64 Cross-Compile Check (`-std=c++20 -Wall -Wextra -Werror`)

Both Ninja targets (`Source/CMakeFiles/libdevilutionx.dir/utils/soundsample.cpp.obj`, `Source/CMakeFiles/libdevilutionx.dir/engine/sound.cpp.obj`, `Source/CMakeFiles/libdevilutionx.dir/effects.cpp.obj`) and standalone strict `-std=c++20 -Wall -Wextra -Werror` compilation against patched static Windows OpenAL Soft 1.23.1 (`.deps/mingw-sysroot`) succeeded with zero warnings:

```text
=== 1. Ninja MinGW-w64 build of modified audio TUs + effects.cpp ===
ninja: Entering directory `work_cache/dx-build'
[1/3] /usr/bin/x86_64-w64-mingw32-g++ ... -c /app/applet/work_cache/devilutionx/Source/effects.cpp
[2/3] /usr/bin/x86_64-w64-mingw32-g++ ... -c /app/applet/work_cache/devilutionx/Source/engine/sound.cpp
[3/3] /usr/bin/x86_64-w64-mingw32-g++ ... -c /app/applet/work_cache/devilutionx/Source/utils/soundsample.cpp
=== 2. Strict MinGW-w64 x86_64-w64-mingw32-g++ -std=c++20 -Wall -Wextra -Werror check ===
MinGW-w64 -std=c++20 -Wall -Wextra -Werror PASS (0 warnings)
```

*Note on full-tree Win64 executable link in this snapshot:* A pre-existing unrelated compile error exists in untouched `Source/options.cpp:1196` (`'RedrawEverything' was not declared in this scope`) on this base workspace snapshot. Per the strict isolation boundary (`Do NOT touch Source/options.cpp` / non-audio files), `Source/options.cpp` was not modified. All modified audio TUs and `Source/effects.cpp` compile with 0 warnings under both native `g++ -Wall -Wextra -Werror` and MinGW-w64 `x86_64-w64-mingw32-g++ -std=c++20 -Wall -Wextra -Werror`.

### 3.4 Invariant, Overlay Parity & Boundary Checks

```text
=== 1. misc/dx-eternity.exe sha256sum (untouched) ===
782a3c2ed9943341cc8f137a0e7f1fb8bdf6de0c00aaf336cb8fecd4d359c3c2  misc/dx-eternity.exe

=== 2. sync-overlay.py --check ===
[overlay] PARITY OK (0 diffs)

=== 3. alGenSources grep across audio files ===
Source/utils/soundsample.h:28:	std::uint64_t alGenSourcesCount = 0;
Source/utils/soundsample.h:54:	int failGenSourcesAfter = -1; // >= 0: fail alGenSources with AL_OUT_OF_MEMORY after N successful sources
Source/utils/soundsample.cpp:53:	std::atomic<std::uint64_t> alGenSourcesCount { 0 };
Source/utils/soundsample.cpp:629:	out.alGenSourcesCount = gDiag.alGenSourcesCount.load(std::memory_order_relaxed);
Source/utils/soundsample.cpp:646:	gDiag.alGenSourcesCount.store(0, std::memory_order_relaxed);
Source/utils/soundsample.cpp:682:		gDiag.alGenSourcesCount.fetch_add(1, std::memory_order_relaxed);
Source/utils/soundsample.cpp:697:			LogOpenAlErrorThrottled("alGenSources", AL_OUT_OF_MEMORY, "simulated OpenAL voice pool source allocation failure");
Source/utils/soundsample.cpp:704:		alGenSources(1, &source);
Source/utils/soundsample.cpp:711:			LogOpenAlErrorThrottled("alGenSources", effectiveErr, "stopped expanding OpenAL voice pool");
Source/utils/soundsample.cpp:1498:	// M2: Share ref-counted OpenAL buffer handles directly — zero decode, zero alGenBuffers, zero alGenSources.

=== 4. LCG determinism grep across audio files ===
PASS: 0 matches

=== 5. Top modified workspace files (excluding work_cache and .deps) ===
2026-11-30 04:43:34.1188928150 ./Source/engine/sound.cpp
2026-11-30 04:42:21.1848545810 ./Source/utils/soundsample.cpp
2026-11-30 04:39:39.9644911770 ./Source/utils/soundsample.h
(followed only by pre-existing unmodified snapshot files from 04:26:44)
```
