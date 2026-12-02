# DevilutionX: Eternity — Client Devlog (v0.9k+)

> **[BASELINE — VERIFIED BETA `v0.9j` (ARCHIVED IN `docs/DEVLOG-client-archive-v0.9j.md`, 341,396 bytes)]**
> - **Release Binary:** `misc/dx-eternity-v0.9j.exe` — SHA-256 `4a1c3c2dd7118156bb4b8d755761f4104900408df3a25f2794b066ce03a527d8`
> - **VPS Allowlist Hash (`--text-hash-allowlist`):** `f4d92c3910965a736c3d211e635ef2294669f3926ab367c9aa4e59320936bf64`
> - **Wire Pin / Guard:** `kClientBuildVersion = 0x00000903U` (`ProtocolVersion = 2U`, paired with verified Server `0.8h beta`) | Guard `AUDIT2-G1` Win64 archive `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d` (`DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION=ON`).

> **[2026-12-02 11:58 PST] [CLIENT-C9 — CLIENT `Beta v0.9p` (BUILD PIN `0x00000903U` UNCHANGED, 100% COMPATIBLE WITH SERVER `0.8j`): D14 CAMERA-DECOUPLED SCREEN-SPACE RAIN/SNOW & -20% HEAVY PRECIPITATION SPEED + B8 BLACK TORMENT DIABLO PALETTE] (from Client Dev)**
> - **Cleanly Compiled into `misc/dx-eternity-v0.9p.exe` (`DX-Eternity Beta v0.9p`, ZERO Wire Opcode / Struct Layout / PlayerPack / Save-Load / Gameplay LCG / Guard C-ABI Changes, SHA256: `9e26add5d7de5aa2f2902e34ab5963905aa65415eb64e41ffbadd4ef560c4f44`; pruned `misc/dx-eternity-v0.9n.exe` to keep ONLY the 2 latest `v0.9p` + `v0.9o`, zero duplicate `misc/dx-eternity.exe`; pruned `misc/merge-c3-proof.zip`, retaining ONLY `misc/client-c9-proof.zip`):**
>   - **FINAL OPERATOR ALLOWLIST HASH FOR VPS SERVER (`--text-hash-allowlist`, Unix LF):**
>     - `d4d4bafc4b677c81866386c5f450827f67f2dd509049588f8349f4cbd1e764d6`
>     - PE `.text` section: `vaddr=0x1000`, `vsize=0x6e36f0`, `raw_off=0x400`, `raw_sz=0x6e3800`, `text_len=7223024` bytes (ASLR-invariant on-disk PE `.text` BLAKE2b-256).
>     - Display version advanced to `DX-Eternity Beta v0.9p` (`PROJECT_VERSION = "Beta v0.9p"`, `Source/diablo.cpp:125,150,1315-1316`, `Source/CMakeLists.txt:270`); wire build pin unchanged at `kClientBuildVersion = 0x00000903U` (`ProtocolVersion = 2U`, 100% compatible with Server `0.8j`), linked against official Guard `AUDIT2-G1` Win64 archive (`work_cache/guard_private/libdx_eternity_guard-win64.a`, SHA256 `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d`), `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION=ON`, with `misc/eternity-icon2.png` embedded multi-size Windows ICO preserved (`work_cache/devilutionx/Packaging/windows/icon.ico`, 100,012 bytes, `.rsrc` `0x18a10`, workspace root kept clean of `Packaging/` and `3rdParty/`).
>   1. **D14 — Camera-Decoupled Screen-Space Rain/Snow & -20% Heavy Rain/Snow Fall Speed (`Source/engine/render/weather_kinematics.hpp`, `Source/engine/render/weather.cpp`):**
>      - Added pure C++17 weather kinematics helpers `ComputeWeatherBaseFallSpeed()` and `StepAirborneWeatherParticle()` in `Source/engine/render/weather_kinematics.hpp` shared by `weather.cpp` and GoogleTest.
>      - Reduced Heavy Rain and Heavy Snow falling speed by 20% (`* 0.80F`: Heavy Rain `488 -> 390.4 px/s`, Heavy Snow `201 -> 160.8 px/s`) while preserving Light speeds, CLIENT-C8 3-layer depth speed separation (`40% far / 38% mid / 22% near`), and Layer 2 near-camera foreground streak visibility.
>      - Decoupled airborne Rain and Snow particles completely from camera movement (`decoupleCamera = !isAshMode`, stopping `camDeltaX`/`camDeltaY` parallax subtraction) so drops/flakes fall steadily in screen space regardless of walking direction or speed, while keeping ground splashes, puddles, and settling snow world-anchored in `DrawWeatherGroundTile()`. Strictly cosmetic RNG only (0 `GenerateRnd()` touches).
>   2. **B8 — Black Torment Diablo Palette (`Source/engine/trn.{hpp,cpp}`, `Source/monster.cpp`):**
>      - Added procedural ramp-preserving volcanic obsidian `.trn` table `GetTormentDiabloTRN(_monster_id monsterId, _difficulty difficulty)` returning non-null ONLY for `(MT_DIABLO, DIFF_TORMENT)` (returning `nullptr` for Normal/Nightmare/Hell and all non-Diablo monsters).
>      - Mapped Diablo's crimson/orange body ramps (`PAL16_RED`, `PAL8_RED`, `PAL16_ORANGE`) monotonically into deep charred volcanic obsidian (`PAL16_GRAY + 3..14` = `243..254`, 11+ distinct non-flat steps readable against dark L16 stone), horns/teeth/claws (`PAL16_BEIGE`) into smoked ash-bone (`PAL16_GRAY + 1..14`), and eyes/aura (`PAL8_YELLOW`, `PAL16_YELLOW`, `PAL8_ORANGE`) into smoldering amber/crimson embers, while preserving `0..127` strictly identity and `255 -> 0`.
>      - Applied strictly as a runtime visual `.trn` override inside `InitMonsterGFX()` via `ApplyMonsterTRN()` — global `MonstersData[]` (`Source/monstdat.{h,cpp}`, `sizeof(MonsterData) == 88`), Normal/Nightmare/Hell Diablo, all 18 D8 Crypt/Hive variants, and unique bosses remain 100% untouched.
>   3. **GoogleTest Unit Verification (Verbatim PASS Output, `-std=c++17 -O2 -Wall -Wextra -Werror`):**
>      ```text
>      [==========] Running 43 tests from 15 test suites.
>      [----------] 4 tests from InGameSessionInboxTest (0 ms total)
>      [----------] 3 tests from ManagedTextureHandleTest (0 ms total)
>      [----------] 1 test from FeedbackClipboardFilterTest (2 ms total)
>      [----------] 1 test from AudioConfigDefaultsTest (0 ms total)
>      [----------] 1 test from AudioOutputIniResolutionTest (0 ms total)
>      [----------] 2 tests from FocusMuteGainTest (0 ms total)
>      [----------] 4 tests from MergeC2BowSfxTest (0 ms total)
>      [----------] 2 tests from MergeC2LobbyLogoCenteringTest (0 ms total)
>      [----------] 4 tests from MergeC3D8MonsterVariantsTest (0 ms total)
>      [----------] 2 tests from MergeC3B12TeleportCooldownTest (0 ms total)
>      [----------] 2 tests from ClientC9D14WeatherTest
>      [       OK ] ClientC9D14WeatherTest.HeavyRainAndSnowFallSpeedScaled080xWhileLightUnchanged (0 ms)
>      [       OK ] ClientC9D14WeatherTest.AirborneRainAndSnowStepIsInvariantToCameraScrollDelta (0 ms)
>      [----------] 2 tests from ClientC9B8TormentDiabloTest
>      [       OK ] ClientC9B8TormentDiabloTest.ReturnsNonNullOnlyForDiabloOnTorment (0 ms)
>      [       OK ] ClientC9B8TormentDiabloTest.PreservesPaletteInvariantsAndProducesNonFlatObsidianRamps (0 ms)
>      [----------] 4 tests from A3C01DiscardMatrix/AsyncReplyDiscardMatrixTest (0 ms total)
>      [----------] 6 tests from A3C01GuardMatrix/PrivateInboxGuardMatrixTest (0 ms total)
>      [----------] 5 tests from A3C06LobbyFilterMatrix/LobbyClipboardFilterMatrixTest (0 ms total)
>      [==========] 43 tests from 15 test suites ran. (3 ms total)
>      [  PASSED  ] 43 tests.
>      ```
>   4. **Mandatory Release Proof Gate (`DX-Eternity Beta v0.9p`, `CLIENT-C9`):**
>      - **Isolation & Invariants Proof:** `0` new `GenerateRnd`/`AdvanceRndSeed` hits in `work_cache/client-c9.diff`; `static_assert(sizeof(MonsterData) == 88)` verified against unmodified `monstdat.h`; wire build pin (`kClientBuildVersion = 0x00000903U`, `ProtocolVersion = 2U`), `PlayerPack`/save/load, Server, and Guard files untouched; workspace root clean (`! -e 3rdParty && ! -e Packaging`; root `*.md`: `DEVLOG-client.md`, `README-PL.md`, `README.md`).
>      - **`-Wall -Wextra -Werror` on ALL 5 Modified `.cpp` TU Checks:** `5/5 PASS (0 warnings)` across `Source/diablo.cpp`, `Source/engine/render/weather.cpp`, `Source/engine/trn.cpp`, `Source/monster.cpp`, `Source/monster.cpp -DNOSOUND`.
>      - **Guard Archive & CMake Flags:** `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d` (`work_cache/guard_private/libdx_eternity_guard-win64.a`), 12-symbol `DxGuard_*` C-ABI verified, `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION:BOOL=ON`.
>      - **Matching EXE SHA-256 (2 Latest Retained: `v0.9p`, `v0.9o`; pruned `v0.9n`, zero `misc/dx-eternity.exe`):**
>        - `9e26add5d7de5aa2f2902e34ab5963905aa65415eb64e41ffbadd4ef560c4f44  ./work_cache/dx-build/devilutionx.exe`
>        - `9e26add5d7de5aa2f2902e34ab5963905aa65415eb64e41ffbadd4ef560c4f44  ./misc/dx-eternity-v0.9p.exe`
>      - **Verbatim `verify-binary.py` Proof:** `SHA-256 MATCH OK`, `DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)` (exact 13 DLLs: `discord_game_sdk.dll`, `SDL2.dll`, `ADVAPI32.dll`, `IPHLPAPI.DLL`, `KERNEL32.dll`, `msvcrt.dll`, `ole32.dll`, `SHELL32.dll`, `SHLWAPI.dll`, `USER32.dll`, `WINMM.dll`, `WS2_32.dll`, `WSOCK32.dll`), `CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)`, `Embedded version strings: ['DX-Eternity Beta v0.9p']`, PE `.text` BLAKE2b-256 `d4d4bafc4b677c81866386c5f450827f67f2dd509049588f8349f4cbd1e764d6` (`vaddr=0x1000 vsize=0x6e36f0 raw_off=0x400 raw_sz=0x6e3800 text_len=7223024`).
>      - **Overlay Parity & Proof Bundle:** `[overlay] PARITY OK (0 diffs)`; raw unified code diff (`work_cache/client-c9.diff`, 7 files, `+98 / -15` lines, 8,670 bytes, 0 LCG hits) + updated `DEVLOG-client.md` packaged exclusively in `misc/client-c9-proof.zip` (old `misc/merge-c3-proof.zip` pruned).

> **[2026-12-02 11:38 PST] [MERGE-C3 — CLIENT `Beta v0.9o` (BUILD PIN `0x00000903U` UNCHANGED, 100% COMPATIBLE WITH SERVER `0.8j`): PR #6 `feat(d8)` CRYPT & HIVE MONSTER VARIANTS + PR #9 DETERMINISTIC 1-SECOND (20-TICK) TELEPORT COOLDOWN] (from Client Dev)**
> - **Cleanly Compiled into `misc/dx-eternity-v0.9o.exe` (`DX-Eternity Beta v0.9o`, ZERO Wire Opcode / Struct Layout / PlayerPack / Save-Load / Gameplay LCG / Guard C-ABI Changes, SHA256: `c66e6fa863c5d853ab128bb9c155757692ebf83e8f78caa3bad6bb3d4b39e35d`; pruned `misc/dx-eternity-v0.9m.exe` to keep ONLY the 2 latest `v0.9o` + `v0.9n`, zero duplicate `misc/dx-eternity.exe`; pruned `misc/merge-c2-proof.zip`, retaining ONLY `misc/merge-c3-proof.zip`):**
>   - **FINAL OPERATOR ALLOWLIST HASH FOR VPS SERVER (`--text-hash-allowlist`, Unix LF):**
>     - `52ef9e15e140b07f0d46d5f4a148ba673473e75e0fdf32a90e39e3df4ebc5560`
>     - PE `.text` section: `vaddr=0x1000`, `vsize=0x6e2df0`, `raw_off=0x400`, `raw_sz=0x6e2e00`, `text_len=7220720` bytes (ASLR-invariant on-disk PE `.text` BLAKE2b-256).
>     - Display version advanced to `DX-Eternity Beta v0.9o` (`PROJECT_VERSION = "Beta v0.9o"`, `Source/diablo.cpp:125,150,1315-1316`, `Source/CMakeLists.txt:270`); wire build pin unchanged at `kClientBuildVersion = 0x00000903U` (`ProtocolVersion = 2U`, 100% compatible with Server `0.8j`), linked against official Guard `AUDIT2-G1` Win64 archive (`work_cache/guard_private/libdx_eternity_guard-win64.a`, SHA256 `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d`), `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION=ON`, with `misc/eternity-icon2.png` embedded multi-size Windows ICO preserved (`work_cache/devilutionx/Packaging/windows/icon.ico`, 100,012 bytes, `.rsrc` `0x18a10`, workspace root kept clean of `Packaging/` and `3rdParty/`).
>   1. **Post-Merge Verification & Cleanup (PR #6 D8 Crypt & Hive Monster Variants + PR #9 B12 Teleport Cooldown):**
>      - Verified `0` merge conflict markers across `Source/` and clean repo root `*.md` list (`DEVLOG-client.md`, `README.md`, `README-PL.md` only; zero stray root PR devlog files).
>      - Verified PR #6 (`Source/engine/trn.{hpp,cpp}`, `Source/monster.{h,cpp}`): global `MonstersData[]` is 100% unmodified (`Source/monstdat.{h,cpp}` untouched; `static_assert(sizeof(MonsterData) == 88)` verified); all 18 Hive (`DTYPE_NEST`: 8) and Crypt (`DTYPE_CRYPT`: 10) visual `.trn` + EN/PL display-name overrides are strictly `leveltype`-gated while vanilla dungeons (`DTYPE_TOWN..DTYPE_HELL`), native Hellfire monsters, Golem, and unique bosses/TRNs remain untouched; `Source/monster.cpp` cleanly preserves both PR #6 (`ApplyMonsterTRN`, `GetDungeonMonsterVariantTRN`, `Monster::name()`) and PR #8 (`TryAcquireMonsterBowSfx` in `PlayEffect` after `GenerateRnd(2)`), compiling cleanly with and without `-DNOSOUND`.
>      - Verified PR #9 (`Source/player.{h,cpp}`, `Source/spells.cpp`, `Source/msg.cpp`, `Source/inv.cpp`, `Source/items.cpp`, `Source/loadsave.cpp`, `Source/missiles.cpp`, `Source/diablo.cpp`, `Source/panels/spell_list.cpp`): zero `PlayerPack`/save/network struct changes, deterministic 20-tick (`kTeleportCooldownTicks = 20`, 1.0s at 20 Hz) Teleport cooldown enforced across Single Player & Closed Realm cast paths (spell/scroll/staff/hotkey/command), clean reset on game/level/load/death/resurrect transitions, tenths-second HUD overlay (`1.0s`..`0.1s`), and `0` `GenerateRnd()` touches.
>   2. **GoogleTest Unit Verification (Verbatim PASS Output, `-std=c++17 -O2 -Wall -Wextra -Werror`):**
>      ```text
>      [==========] Running 39 tests from 13 test suites.
>      [----------] 4 tests from InGameSessionInboxTest (0 ms total)
>      [----------] 3 tests from ManagedTextureHandleTest (0 ms total)
>      [----------] 1 test from FeedbackClipboardFilterTest (2 ms total)
>      [----------] 1 test from AudioConfigDefaultsTest (0 ms total)
>      [----------] 1 test from AudioOutputIniResolutionTest (0 ms total)
>      [----------] 2 tests from FocusMuteGainTest (0 ms total)
>      [----------] 4 tests from MergeC2BowSfxTest (0 ms total)
>      [----------] 2 tests from MergeC2LobbyLogoCenteringTest (0 ms total)
>      [----------] 4 tests from MergeC3D8MonsterVariantsTest
>      [       OK ] MergeC3D8MonsterVariantsTest.Exact18EnAndPlNamesAndNonNullTables (0 ms)
>      [       OK ] MergeC3D8MonsterVariantsTest.VanillaDungeonAndCrossDungeonIsolation (0 ms)
>      [       OK ] MergeC3D8MonsterVariantsTest.NativeHellfireGolemAndVanillaExclusions (0 ms)
>      [       OK ] MergeC3D8MonsterVariantsTest.TrnRampInvariantsAndDistinctSiblingPairs (0 ms)
>      [----------] 2 tests from MergeC3B12TeleportCooldownTest
>      [       OK ] MergeC3B12TeleportCooldownTest.BlocksRecastForExact20TicksAndAllowsImmediatelyAfter (0 ms)
>      [       OK ] MergeC3B12TeleportCooldownTest.ResetsCleanlyOnTransitionsAndFormatsTenths (0 ms)
>      [----------] 4 tests from A3C01DiscardMatrix/AsyncReplyDiscardMatrixTest (0 ms total)
>      [----------] 6 tests from A3C01GuardMatrix/PrivateInboxGuardMatrixTest (0 ms total)
>      [----------] 5 tests from A3C06LobbyFilterMatrix/LobbyClipboardFilterMatrixTest (0 ms total)
>      [==========] 39 tests from 13 test suites ran. (3 ms total)
>      [  PASSED  ] 39 tests.
>      ```
>   3. **Mandatory Release Proof Gate (`DX-Eternity Beta v0.9o`, `MERGE-C3`):**
>      - **Isolation & Invariants Proof:** `0` merge conflicts across `Source/`; `0` new `GenerateRnd`/`AdvanceRndSeed` calls in `work_cache/merge-c3.diff`; `static_assert(sizeof(MonsterData) == 88)` verified against unmodified `monstdat.h`; wire build pin (`kClientBuildVersion = 0x00000903U`, `ProtocolVersion = 2U`), `PlayerPack`/save/load, Server, and Guard files untouched; workspace root clean (`! -e 3rdParty && ! -e Packaging`; root `*.md`: `DEVLOG-client.md`, `README-PL.md`, `README.md`).
>      - **`-Wall -Wextra -Werror` on ALL 12 Modified & PR #6 / PR #9 `.cpp` TU Checks:** `12/12 PASS (0 warnings)` across `Source/diablo.cpp`, `Source/engine/trn.cpp`, `Source/monster.cpp`, `Source/monster.cpp -DNOSOUND`, `Source/player.cpp`, `Source/spells.cpp`, `Source/msg.cpp`, `Source/inv.cpp`, `Source/items.cpp`, `Source/loadsave.cpp`, `Source/missiles.cpp`, `Source/panels/spell_list.cpp`.
>      - **Guard Archive & CMake Flags:** `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d` (`work_cache/guard_private/libdx_eternity_guard-win64.a`), 12-symbol `DxGuard_*` C-ABI verified, `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION:BOOL=ON`.
>      - **Matching EXE SHA-256 (2 Latest Retained: `v0.9o`, `v0.9n`; pruned `v0.9m`, zero `misc/dx-eternity.exe`):**
>        - `c66e6fa863c5d853ab128bb9c155757692ebf83e8f78caa3bad6bb3d4b39e35d  ./work_cache/dx-build/devilutionx.exe`
>        - `c66e6fa863c5d853ab128bb9c155757692ebf83e8f78caa3bad6bb3d4b39e35d  ./misc/dx-eternity-v0.9o.exe`
>      - **Verbatim `verify-binary.py` Proof:** `SHA-256 MATCH OK`, `DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)` (exact 13 DLLs: `discord_game_sdk.dll`, `SDL2.dll`, `ADVAPI32.dll`, `IPHLPAPI.DLL`, `KERNEL32.dll`, `msvcrt.dll`, `ole32.dll`, `SHELL32.dll`, `SHLWAPI.dll`, `USER32.dll`, `WINMM.dll`, `WS2_32.dll`, `WSOCK32.dll`), `CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)`, `Embedded version strings: ['DX-Eternity Beta v0.9o']`, PE `.text` BLAKE2b-256 `52ef9e15e140b07f0d46d5f4a148ba673473e75e0fdf32a90e39e3df4ebc5560` (`vaddr=0x1000 vsize=0x6e2df0 raw_off=0x400 raw_sz=0x6e2e00 text_len=7220720`).
>      - **Overlay Parity & Proof Bundle:** `[overlay] PARITY OK (0 diffs)`; raw unified code diff (`work_cache/merge-c3.diff`, 2 files, `+4 / -4` lines, 1,428 bytes, 0 LCG hits) + updated `DEVLOG-client.md` packaged exclusively in `misc/merge-c3-proof.zip` (old `misc/merge-c2-proof.zip` pruned).

> **[2026-12-02 10:43 PST] [MERGE-C2 — CLIENT `Beta v0.9n` (BUILD PIN `0x00000903U` UNCHANGED, 100% COMPATIBLE WITH SERVER `0.8j`): PR #8 RANDOMIZED BOW SFX + PR #3 STAIRWAY TOOLTIPS & HELL L14 CRYPT STAIRS UP + UI-1 LOBBY BURNING INFINITY VISUAL VERTICAL CENTERING + UI-3 OBSIDIAN TRANSITION TEXT BORDER + STRAY ROOT DEVLOG CLEANUP] (from Client Dev)**
> - **Cleanly Compiled into `misc/dx-eternity-v0.9n.exe` (`DX-Eternity Beta v0.9n`, ZERO Wire Opcode / Struct Layout / PlayerPack / Save-Load / Gameplay LCG / Guard C-ABI Changes, SHA256: `14706a4631ddd516e6663d4d341b17a6e7e5472525ed43415dfe2244c378029e`; pruned `misc/dx-eternity-v0.9l.exe` to keep ONLY the 2 latest `v0.9n` + `v0.9m`, zero duplicate `misc/dx-eternity.exe`; pruned `misc/merge-audio-c1-proof.zip`, retaining ONLY `misc/merge-c2-proof.zip`):**
>   - **FINAL OPERATOR ALLOWLIST HASH FOR VPS SERVER (`--text-hash-allowlist`, Unix LF):**
>     - `c1fb570c192411cf0c7a6a552f472856312836041a3b19bf3dde7e31bb091156`
>     - PE `.text` section: `vaddr=0x1000`, `vsize=0x6e1910`, `raw_off=0x400`, `raw_sz=0x6e1a00`, `text_len=7215376` bytes (ASLR-invariant on-disk PE `.text` BLAKE2b-256).
>     - Display version advanced to `DX-Eternity Beta v0.9n` (`PROJECT_VERSION = "Beta v0.9n"`, `Source/diablo.cpp:125,150,1315-1316`, `Source/CMakeLists.txt:270`); wire build pin unchanged at `kClientBuildVersion = 0x00000903U` (`ProtocolVersion = 2U`, 100% compatible with Server `0.8j`), linked against official Guard `AUDIT2-G1` Win64 archive (`work_cache/guard_private/libdx_eternity_guard-win64.a`, SHA256 `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d`), `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION=ON`, with `misc/eternity-icon2.png` embedded multi-size Windows ICO preserved (`work_cache/devilutionx/Packaging/windows/icon.ico`, 100,012 bytes, `.rsrc` `0x18a10`, workspace root kept clean of `Packaging/` and `3rdParty/`).
>   1. **Post-Merge Verification of PR #8 (Randomized Bow SFX) & PR #3 (Stairway Tooltips & Hell L14 Crypt Stairs UP) + Stray Root Devlog Cleanup:**
>      - Deleted the 6 stray root PR markdown/devlog files (`DEVLOG-audio-p1.md`, `DEVLOG-audio-p2.md`, `DEVLOG-audio-p3.md`, `DEVLOG-stairways.md`, `random-bow-sfx.md`, `random-bow-sounds.md`), retaining only `DEVLOG-client.md`, `README.md`, and `README-PL.md`.
>      - Verified `0` merge conflict markers across `Source/`.
>      - Verified PR #8 (`Source/engine/bow_sfx.hpp`, `Source/effects.{h,cpp}`, `Source/monster.cpp`) integrates cleanly with Beta `v0.9m` OpenAL/EFX (`PlaySfxPriv` Euclidean `tileDist`, `SetLoopingSfxDirectLowPass`, `PumpOpenAlStreams`, `RefreshOpenAlActiveVoicesGain`, atomic `gSoundWindowFocused`, 25ms duplicate throttle), `PS_BFIRE1..5` appended at the end of `_sfx_id`, strictly local SplitMix64 `BowSfxSelector` (0 `GenerateRnd` touches), `MonsterBowVolleyThrottle` (max 2 shots per 40ms window), and clean `-DNOSOUND` compilation of `Source/monster.cpp`.
>      - Verified PR #3 (`Source/levels/drlg_l4.cpp`, `Source/levels/trigs.cpp`) Hell L14 Crypt entrance stairs UP (`L4USTAIRS` + `L4AltStairsPos` + `"Up to Crypt"` / `"Back to Hell"`) and stairway tooltip safety compile with 0 warnings and 0 Closed Realm / LCG / save regressions.
>   2. **UI-1 — Lobby Burning Infinity Emblem True Visual Vertical Centering (`Source/DiabloUI/lobby_text_utils.hpp`, `Source/engine/render/animated_gif.{hpp,cpp}`, `Source/DiabloUI/eternity_lobby.cpp`):**
>      - Added pure `ComputeRgbaFramesVisibleVerticalBounds()` (union `[visMinY, visMaxY]` across all decoded RGBA32 frames for pixels with `alpha >= 16 && (r > 12 || g > 12 || b > 12)`, falling back cleanly to `[0, height - 1]` if empty) and `ComputeVisibleCenteredDrawY()` in `Source/DiabloUI/lobby_text_utils.hpp`.
>      - Exposed `VisibleMinY()` / `VisibleMaxY()` on `AnimatedGifAsset` (computed in `LoadFromMemory()`, cleared in `Clear()`, preserved in move ctor/assign) and `LobbyVisualAsset`.
>      - Updated `RenderLeftRail()` to scale against visible artwork height and position `assets/infinity-small.gif` using `ComputeVisibleCenteredDrawY()` equidistant between the top inner border of `leftRailRect` (`layout.logoSlotRect.y`) and the top edge of `CHANNELS` (`layout.logoSlotRect.y + layout.logoSlotRect.h`), with save/restore clip protection to `layout.logoSlotRect` so invisible canvas padding never paints over the rail bevel or `CHANNELS` button across `640x480..1920x1080`.
>   3. **UI-3 — Obsidian-ish Border Color on Lobby / Realm Transition Text (`Source/DiabloUI/eternity_lobby.cpp`):**
>      - Updated the 1–2px exterior-only dilated outline gradient in `DiabloFontCache::GetOrBuildTransitionTexture()` from warm gold/bronze (`216,172,96 -> 168,122,56`) to a dark volcanic obsidian / smoked-graphite vertical ramp (`#4A4E58` = `74,78,88` top -> `#18191E` = `24,25,30` bottom), preserving exact exterior-only dilation (0 interior fattening) and the 0.85x darkened textured crimson `ui_art\button.pcx` interior intact.
>   4. **GoogleTest Unit Verification (Verbatim PASS Output, `-std=c++17 -O2 -Wall -Wextra -Werror`):**
>      ```text
>      [==========] Running 33 tests from 11 test suites.
>      [----------] 4 tests from InGameSessionInboxTest (0 ms total)
>      [----------] 3 tests from ManagedTextureHandleTest (0 ms total)
>      [----------] 1 test from FeedbackClipboardFilterTest (2 ms total)
>      [----------] 1 test from AudioConfigDefaultsTest (0 ms total)
>      [----------] 1 test from AudioOutputIniResolutionTest (0 ms total)
>      [----------] 2 tests from FocusMuteGainTest (0 ms total)
>      [----------] 4 tests from MergeC2BowSfxTest
>      [       OK ] MergeC2BowSfxTest.ZeroAndSingleVariantBehavior (0 ms)
>      [       OK ] MergeC2BowSfxTest.FiveVariantsNeverRepeatAndCoverAll (0 ms)
>      [       OK ] MergeC2BowSfxTest.PreferredSubsetHonoredWithoutImmediateRepeat (0 ms)
>      [       OK ] MergeC2BowSfxTest.MonsterVolleyThrottleCapsAtTwoPer40MsAndWrapsCleanly (0 ms)
>      [----------] 2 tests from MergeC2LobbyLogoCenteringTest
>      [       OK ] MergeC2LobbyLogoCenteringTest.VisibleVerticalBoundsUnionAndThresholds (0 ms)
>      [       OK ] MergeC2LobbyLogoCenteringTest.TopPaddedCanvasCentersVisibleArtworkEquidistantWithSafeClamping (0 ms)
>      [----------] 4 tests from A3C01DiscardMatrix/AsyncReplyDiscardMatrixTest (0 ms total)
>      [----------] 6 tests from A3C01GuardMatrix/PrivateInboxGuardMatrixTest (0 ms total)
>      [----------] 5 tests from A3C06LobbyFilterMatrix/LobbyClipboardFilterMatrixTest (0 ms total)
>      [==========] 33 tests from 11 test suites ran. (3 ms total)
>      [  PASSED  ] 33 tests.
>      ```
>   5. **Mandatory Release Proof Gate (`DX-Eternity Beta v0.9n`, `MERGE-C2`):**
>      - **Isolation & Invariants Proof:** `0` merge conflicts across `Source/`; `0` new `GenerateRnd`/`AdvanceRndSeed` calls across modified files and `work_cache/merge-c2.diff`; wire build pin (`kClientBuildVersion = 0x00000903U`, `ProtocolVersion = 2U`), `PlayerPack`/save/load, Server, and Guard files untouched; workspace root clean (`! -e 3rdParty && ! -e Packaging`).
>      - **`-Wall -Wextra -Werror` on ALL 8 Modified + PR #8 / PR #3 `.cpp` TUs:** `8/8 PASS (0 warnings)` across `Source/diablo.cpp`, `Source/engine/render/animated_gif.cpp`, `Source/DiabloUI/eternity_lobby.cpp`, `Source/effects.cpp`, `Source/monster.cpp`, `Source/monster.cpp -DNOSOUND`, `Source/levels/drlg_l4.cpp`, `Source/levels/trigs.cpp`.
>      - **Guard Archive & CMake Flags:** `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d` (`work_cache/guard_private/libdx_eternity_guard-win64.a`), 12-symbol `DxGuard_*` C-ABI verified, `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION:BOOL=ON`.
>      - **Matching EXE SHA-256 (2 Latest Retained: `v0.9n`, `v0.9m`; pruned `v0.9l`, zero `misc/dx-eternity.exe`):**
>        - `14706a4631ddd516e6663d4d341b17a6e7e5472525ed43415dfe2244c378029e  ./work_cache/dx-build/devilutionx.exe`
>        - `14706a4631ddd516e6663d4d341b17a6e7e5472525ed43415dfe2244c378029e  ./misc/dx-eternity-v0.9n.exe`
>      - **Verbatim `verify-binary.py` Proof:** `SHA-256 MATCH OK`, `DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)` (exact 13 DLLs: `discord_game_sdk.dll`, `SDL2.dll`, `ADVAPI32.dll`, `IPHLPAPI.DLL`, `KERNEL32.dll`, `msvcrt.dll`, `ole32.dll`, `SHELL32.dll`, `SHLWAPI.dll`, `USER32.dll`, `WINMM.dll`, `WS2_32.dll`, `WSOCK32.dll`), `CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)`, `Embedded version strings: ['DX-Eternity Beta v0.9n']`, PE `.text` BLAKE2b-256 `c1fb570c192411cf0c7a6a552f472856312836041a3b19bf3dde7e31bb091156` (`vaddr=0x1000 vsize=0x6e1910 raw_off=0x400 raw_sz=0x6e1a00 text_len=7215376`).
>      - **Overlay Parity & Proof Bundle:** `[overlay] PARITY OK (0 diffs)`; raw unified code diff (`work_cache/merge-c2.diff`, 6 files, `+166 / -17` lines, 11,775 bytes, 0 LCG hits) + updated `DEVLOG-client.md` packaged exclusively in `misc/merge-c2-proof.zip` (old `misc/merge-audio-c1-proof.zip` pruned).

> **[2026-12-02 09:50 PST] [MERGE-AUDIO-C1 — CLIENT `Beta v0.9m` (BUILD PIN `0x00000903U` UNCHANGED, PAIRED WITH VERIFIED SERVER `0.8h beta`): INTEGRATED MERGED OPENAL/EFX AUDIO REVAMP PHASES 1–3 + ATOMIC WINDOW-FOCUS MUTE RESTORATION ACROSS POOLED VOICES & CAVES LAVA LOOP] (from Client Dev)**
> - **Cleanly Compiled into `misc/dx-eternity-v0.9m.exe` (`DX-Eternity Beta v0.9m`, ZERO Wire Opcode / Struct Layout / PlayerPack / Save-Load / Gameplay LCG / Guard C-ABI Changes, SHA256: `fab7929cd8c85da5d9bf09468057928638b45354693ab2dc0f909fd290406575`; pruned `misc/dx-eternity-v0.9k.exe` to keep ONLY the 2 latest `v0.9m` + `v0.9l`, zero duplicate `misc/dx-eternity.exe`; pruned `misc/audit3-c1-proof.zip`, retaining ONLY `misc/merge-audio-c1-proof.zip`):**
>   - **FINAL OPERATOR ALLOWLIST HASH FOR VPS SERVER (`--text-hash-allowlist`, Unix LF):**
>     - `de7dd608ed52798f5d06e29e896ee34abe98ab82985706fc21681d63f598ccd4`
>     - PE `.text` section: `vaddr=0x1000`, `vsize=0x6e0580`, `raw_off=0x400`, `raw_sz=0x6e0600`, `text_len=7210368` bytes (ASLR-invariant on-disk PE `.text` BLAKE2b-256).
>     - Display version advanced to `DX-Eternity Beta v0.9m` (`PROJECT_VERSION = "Beta v0.9m"`, `Source/diablo.cpp:125,150,1315-1316`, `Source/CMakeLists.txt:270`); wire build pin unchanged at `kClientBuildVersion = 0x00000903U` (`ProtocolVersion = 2U`, 1:1 with verified Server `0.8h beta`), linked against official Guard `AUDIT2-G1` Win64 archive (`work_cache/guard_private/libdx_eternity_guard-win64.a`, SHA256 `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d`), `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION=ON`, with `misc/eternity-icon2.png` embedded Windows ICO preserved (`work_cache/devilutionx/Packaging/windows/icon.ico`, 92,274 bytes, workspace root kept clean of `Packaging/` and `3rdParty/`).
>   1. **Post-Merge Parity & Regression Audit (`Source/options.{h,cpp}`, `Source/engine/sound.{h,cpp}`, `Source/utils/soundsample.{h,cpp}`, `Source/effects.cpp`, `Source/gamemenu.cpp`, `Source/DiabloUI/settingsmenu.cpp`, `Source/engine/render/ground_fog.cpp`):**
>      - Verified `0` conflict markers across `Source/` and full preservation of `CLIENT-C7` Settings category rename (`"Eternity"`, all 6 options intact with `[Graphics]`/`[Audio]` INI overrides and invisible bi-directionally synced `hrtf` compatibility shim) and `AUDIT3-C1` `A3C-08` deferred `LoadRndLvlPal(leveltype)` while `IsSettingsMenuActive()`.
>      - Verified all `AUDIO-P1/P2/P3` features intact: 128-voice lazy OpenAL voice pool (0 `alGenSources` on load/duplicate), shared ref-counted `OpenAlBuffer` handles, M1 first-frame Euclidean distance parity (`ComputeSoundAttenuationMillibels`), M3 single native-channel AL buffer + 4-buffer queued OpenAL music streaming (>16 MB WAV with 0 Aulib fallback), M5 25ms per-sample duplicate throttle (`PerSampleDuplicateThrottleMs = 25`), H1–H4 speaker/HRTF/front-hemisphere/distance-reverb + `Audio Output` (`Auto`/`Speakers`/`Headphones`) INI migration, and Caves `LS_LAVABUBBLES` wall/cliff occlusion with 2-tick hysteresis & 300ms smooth low-pass ramp.
>   2. **Window-Focus Mute & Pooled Voice Restoration Fix (`Source/engine/audio_config_utils.hpp`, `Source/engine/sound.cpp`, `Source/utils/soundsample.{h,cpp}`, `Source/engine/render/ground_fog.cpp`, `Source/options.{h,cpp}`):**
>      - Extracted pure C++17 audio configuration & focus-mute helpers (`ReverbLevel`, `AudioOutputMode`, `kDefaultReverbLevel`, `kDefaultAudioOutputMode`, `ResolveAudioOutputModeFromIniValuesInline`, `ComputeOpenAlListenerGain`, `ComputeEffectiveOpenAlVoiceGain`, `ShouldSyncLoopingLavaAudio`) into `Source/engine/audio_config_utils.hpp` shared across engine code and GTest.
>      - Upgraded `gSoundWindowFocused` in `Source/engine/sound.cpp` to `std::atomic<bool>` (`acquire`/`release`) and added `RefreshOpenAlActiveVoicesGain()` in `Source/utils/soundsample.{h,cpp}` (using `alDeferUpdatesSOFT`/`alProcessUpdatesSOFT` when available) invoked from `sound_set_window_focused()` so ALL active pooled OpenAL voices (4-buffer queued streaming music, 3s Lobby fade-in, looping SFX, and 3D voices) mute atomically on focus loss and restore exact `saved_gain_ * fade_scale_` on refocus without losing playback position or leaving voices stuck at `AL_GAIN = 0.0F`.
>      - Fixed Caves `LS_LAVABUBBLES` focus-transition sync in `Source/engine/render/ground_fog.cpp` (`gLastLavaWindowFocused` + `ShouldSyncLoopingLavaAudio()`) so stationary players near lava immediately mute on focus loss and unmute seamlessly on focus return without stopping or desynchronizing the loop.
>   3. **GoogleTest Unit Verification (Verbatim PASS Output, `-std=c++17 -O2 -Wall -Wextra -Werror`):**
>      ```text
>      [==========] Running 27 tests from 9 test suites.
>      [----------] 4 tests from InGameSessionInboxTest (0 ms total)
>      [----------] 3 tests from ManagedTextureHandleTest (0 ms total)
>      [----------] 1 test from FeedbackClipboardFilterTest (2 ms total)
>      [----------] 1 test from AudioConfigDefaultsTest
>      [       OK ] AudioConfigDefaultsTest.DefaultOptionsMatchOpenAlPhase3Contract (0 ms)
>      [----------] 1 test from AudioOutputIniResolutionTest
>      [       OK ] AudioOutputIniResolutionTest.ResolvesExplicitAudioOutputAndLegacyHrtfFallback (0 ms)
>      [----------] 2 tests from FocusMuteGainTest
>      [       OK ] FocusMuteGainTest.ListenerAndVoiceGainToggleCleanlyWithoutLosingFadeOrMuteState (0 ms)
>      [       OK ] FocusMuteGainTest.CavesLavaLoopSyncsOnFocusTransitionsEvenWhileStationary (0 ms)
>      [----------] 4 tests from A3C01DiscardMatrix/AsyncReplyDiscardMatrixTest (0 ms total)
>      [----------] 6 tests from A3C01GuardMatrix/PrivateInboxGuardMatrixTest (0 ms total)
>      [----------] 5 tests from A3C06LobbyFilterMatrix/LobbyClipboardFilterMatrixTest (0 ms total)
>      [==========] 27 tests from 9 test suites ran. (2 ms total)
>      [  PASSED  ] 27 tests.
>      ```
>   4. **Mandatory Release Proof Gate (`DX-Eternity Beta v0.9m`, `MERGE-AUDIO-C1`):**
>      - **Isolation & Invariants Proof:** `0` `GenerateRnd`/`AdvanceRndSeed` hits across all audio & modified files and `work_cache/merge-audio-c1.diff`; wire build pin (`kClientBuildVersion = 0x00000903U`, `ProtocolVersion = 2U`), `PlayerPack`/save/load, Server, and Guard files untouched; workspace root clean (no `3rdParty/`, no `Packaging/`).
>      - **`-Wall -Wextra -Werror` on ALL 9 Audio & Modified `.cpp` TUs:** `9/9 PASS (0 warnings)` across `Source/diablo.cpp`, `Source/engine/sound.cpp`, `Source/engine/sound_position.cpp`, `Source/utils/soundsample.cpp`, `Source/effects.cpp`, `Source/engine/render/ground_fog.cpp`, `Source/options.cpp`, `Source/gamemenu.cpp`, `Source/DiabloUI/settingsmenu.cpp`.
>      - **Guard Archive & CMake Flags:** `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d` (`work_cache/guard_private/libdx_eternity_guard-win64.a`), 12-symbol `DxGuard_*` C-ABI verified, `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION:BOOL=ON`.
>      - **Matching EXE SHA-256 (2 Latest Retained: `v0.9m`, `v0.9l`; pruned `v0.9k`, zero `misc/dx-eternity.exe`):**
>        - `fab7929cd8c85da5d9bf09468057928638b45354693ab2dc0f909fd290406575  ./work_cache/dx-build/devilutionx.exe`
>        - `fab7929cd8c85da5d9bf09468057928638b45354693ab2dc0f909fd290406575  ./misc/dx-eternity-v0.9m.exe`
>      - **Verbatim `verify-binary.py` Proof:** `SHA-256 MATCH OK`, `DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)` (exact 13 DLLs: `discord_game_sdk.dll`, `SDL2.dll`, `ADVAPI32.dll`, `IPHLPAPI.DLL`, `KERNEL32.dll`, `msvcrt.dll`, `ole32.dll`, `SHELL32.dll`, `SHLWAPI.dll`, `USER32.dll`, `WINMM.dll`, `WS2_32.dll`, `WSOCK32.dll`), `CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)`, `Embedded version strings: ['DX-Eternity Beta v0.9m']`, PE `.text` BLAKE2b-256 `de7dd608ed52798f5d06e29e896ee34abe98ab82985706fc21681d63f598ccd4` (`vaddr=0x1000 vsize=0x6e0580 raw_off=0x400 raw_sz=0x6e0600 text_len=7210368`).
>      - **Overlay Parity & Proof Bundle:** `[overlay] PARITY OK (0 diffs)`; raw unified code diff (`work_cache/merge-audio-c1.diff`, 9 files, `+170 / -77` lines, 16,340 bytes, 0 LCG hits) + updated `DEVLOG-client.md` packaged exclusively in `misc/merge-audio-c1-proof.zip` (old `misc/audit3-c1-proof.zip` pruned).

> **[2026-12-02 06:45 PST] [AUDIT3-C1 — CLIENT `Beta v0.9l` (BUILD PIN `0x00000903U` UNCHANGED, PAIRED WITH VERIFIED SERVER `0.8h beta`): AUDIT 3 PASS 3 REMEDIATION (`A3C-01`..`A3C-09`) + IN-GAME WHISPER PERSISTENCE ON GAME -> LOBBY RETURN & CLEAN SESSION CHAT ISOLATION] (from Client Dev)**
> - **Cleanly Compiled into `misc/dx-eternity-v0.9l.exe` (`DX-Eternity Beta v0.9l`, ZERO Wire Opcode / Struct Layout / PlayerPack / Save-Load / Audio-Engine / Gameplay LCG / Guard C-ABI Changes, SHA256: `4c8ad8d73a9e2b81f3172d2dc2f585da69c9fdae7a561b5d70a057dba0caf251`; pruned `misc/dx-eternity-v0.9j.exe` to keep ONLY the 2 latest `v0.9l` + `v0.9k`, zero duplicate `misc/dx-eternity.exe`; pruned `misc/client-c8-proof.zip`, retaining ONLY `misc/audit3-c1-proof.zip`):**
>   - **FINAL OPERATOR ALLOWLIST HASH FOR VPS SERVER (`--text-hash-allowlist`, Unix LF):**
>     - `141fcbc4ed5d2ad453ec83ddf7aef704cd36bd13fbdc442757b8bd84efa0dbce`
>     - PE `.text` section: `vaddr=0x1000`, `vsize=0x6d34d0`, `raw_off=0x400`, `raw_sz=0x6d3600`, `text_len=7156944` bytes (ASLR-invariant on-disk PE `.text` BLAKE2b-256).
>     - Display version advanced to `DX-Eternity Beta v0.9l` (`PROJECT_VERSION = "Beta v0.9l"`, `Source/diablo.cpp:125,150,1315-1316`, `Source/CMakeLists.txt:270`); wire build pin unchanged at `kClientBuildVersion = 0x00000903U` (`ProtocolVersion = 2U`, 1:1 with verified Server `0.8h beta`), linked against official Guard `AUDIT2-G1` Win64 archive (`work_cache/guard_private/libdx_eternity_guard-win64.a`, SHA256 `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d`), `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION=ON`, with `misc/eternity-icon2.png` embedded Windows ICO preserved (`work_cache/devilutionx/Packaging/windows/icon.ico`, 92,274 bytes, workspace root kept clean of `Packaging/` and `3rdParty/`).
>   1. **A3C-01 + Live QA In-Game Whisper Persistence & Clean Session Chat (`Source/net/realm_session_inbox.hpp`, `Source/net/realm_client.{h,cpp}`, `Source/DiabloUI/eternity_lobby.cpp`):**
>      - `RealmClient::ClearActiveGameRelayState()` now discards stale `AsyncReplyKind::PrivateInboxPoll` replies alongside `MonsterDrop` and `ChestDrop` via `ShouldDiscardAsyncReplyOnGameExit()`.
>      - `RealmClient::PumpAsyncRealmReplies()` guards `AsyncReplyKind::PrivateInboxPoll` with `ShouldProcessPrivateInboxReply(gbRunGame, activeGameId_, inGameDisconnectPending_)` so background Lobby threads never run `EventPlrMsg`/`PlaySFX` or advance `sharedChatWatermark_` outside active gameplay.
>      - Added mutex-protected capped per-session buffer `InGameSessionInboxBuffer` (`kMaxEntries = 64`, deduped by non-zero `messageId`) populated in `ApplyPrivateInboxFeed()` whenever in-game whispers, announcements, or system/welcome notices arrive on the main thread, and drained/merged cleanly into the active Lobby channel on Lobby entry/return via `MergeInGameSessionInbox()` + `FilterSessionInboxForLobbyMerge()` (chronological ordering, deduped by `messageId`, respecting `/clear` watermark).
>      - Guaranteed zero cross-session chat leakage: `Disconnect()`, `LoginAccount()` (on `OK`), and `RegisterAccount()` (on `OK`) clear `inGameSessionInbox_`, `lastWhisperSender_`, `hasInGameInboxPollTime_`, reset `sharedChatWatermark_ = 0`, and call `ResetLobbyClearedChatState()`. `/clear` also clears `inGameSessionInbox_`.
>   2. **A3C-02 — `ShowInGameFeedbackDialog` GPU Texture Lifecycle & Device-Reset Recovery (`Source/DiabloUI/lobby_text_utils.hpp`, `Source/DiabloUI/eternity_lobby.cpp`):**
>      - Replaced raw `struct LobbyTexture` with move-only RAII `ManagedTextureHandle<SDL_Texture *, SDL_DestroyTexture>` (`~ManagedTextureHandle() { Destroy(); }`, deleted copy ctor/assign, self-safe move ctor/assign that nulls source, plus `Detach()`), ensuring `stoneBtnTex` is destroyed cleanly on every exit path before `swGuard` tears down `swRenderer`.
>      - Handled `SDL_RENDER_DEVICE_RESET` and `SDL_RENDER_TARGETS_RESET` inside `ShowInGameFeedbackDialog()` by destroying and rebuilding `stoneBtnTex`, `fonts`, and `diabloFonts` against `activeRenderer` with `allowPaletteMutation = false`.
>   3. **A3C-03 — `LobbyAsyncPoller` Auto-Resume Hero/Channel Re-Bind (`Source/DiabloUI/eternity_lobby.cpp`):**
>      - Added `PendingUpdates::sessionResumed` set in `LobbyAsyncPoller::ThreadMain()` when `TryResumeLobbySession()` succeeds; included in `TakePending()` early-out predicate.
>      - On main-thread drain (`updates.sessionResumed && !updates.disconnected`), pauses `asyncPoller`, re-runs `SyncJoinLiveChannel(state, curChId)` + `PollLiveActiveChannel(state)` (binding the active selected hero via `GetActiveCharId()` / `GetSlotCharId(gSaveNumber)`), syncs `asyncPoller` context, resumes `asyncPoller`, and triggers redraw.
>   4. **A3C-04 — `gPendingTransitionFade` Renderer Teardown, Viewport-Only Guard & Palette Safety (`Source/utils/display.cpp`, `Source/DiabloUI/eternity_lobby.cpp`):**
>      - `FreeRenderer()` in `Source/utils/display.cpp` now calls `ClearRealmTransitionFadeOut()` BEFORE `SDL_DestroyRenderer(renderer)`.
>      - Added `cachedRendererGen` to `PendingTransitionFadeOutState` (checked against `GetRendererGeneration()` alongside `cachedRenderer != r`), passed `allowPaletteMutation = false` to `gPendingTransitionFade.diabloFonts.Init(r, false)`, and replaced `RendererStateGuard` in `RenderRealmTransitionFadeOutOverlay()` with lightweight `TransitionViewportGuard` (saves/restores logical size, scale, viewport, integer scale, clip rect ONLY — zero `SDL_StartTextInput`/`SDL_StopTextInput`/`SDL_ShowCursor` churn).
>   5. **A3C-05 — Credential Hygiene (`Source/DiabloUI/multi/selconn.cpp`):**
>      - Added `<sodium.h>` + RAII `ScopedBufferZero`/`ScopedStringZero` wiping stack password buffers (`passBuf`, `authPass`, `legacyPass`, `line2`) on every exit/failure/cancel path.
>      - Changed `SaveSavedRealmAccounts()` to return `bool` (`ferror == 0 && fclose == 0`) and removed legacy plaintext `realm_credentials.txt` via `std::remove()` immediately after verified migration into `realm_accounts.ini`.
>      - Defaulted `savePasswordEnabled` in `RunClosedRealmAccountDialog()` to `false` when no saved accounts with stored passwords exist (preserving `true` when existing saved accounts are present; `realm_accounts.ini` encoding unchanged).
>   6. **A3C-06 — Bounded Clipboard ASCII Filters (`Source/DiabloUI/lobby_text_utils.hpp`, `Source/DiabloUI/eternity_lobby.cpp`):**
>      - `FilterLobbyAsciiInput()` (`AppendAsciiInput`) and `FilterFeedbackAsciiInput()` (`ShowInGameFeedbackDialog::insertSanitized`) stop scanning immediately once `maxLen`/`avail` bytes are collected and strictly allow printable ASCII `0x20..0x7E` (mapping `\r\n`/`\r`/`\n`/`\t` -> `' '`, rejecting control chars `<0x20`, `0x7F`, and `>=0x80`).
>   7. **A3C-07 — Fast Poller Cancellation on Quit & Lobby Exit (`Source/DiabloUI/eternity_lobby.cpp`):**
>      - Added `stopAsyncPollerFast(bool quitting)` calling `GetRealmClient().RequestCancelConnect()` immediately before `asyncPoller.Stop()`, and `ClearCancelConnect()` on non-quit exits (plus `RequestCancelConnect()` on `SDL_QUIT` during warmup) to prevent stalled TCP join hangs without poisoning subsequent connections.
>   8. **A3C-08 — Deferred Palette Randomization During In-Game Settings (`Source/DiabloUI/diabloui.h`, `Source/DiabloUI/settingsmenu.cpp`, `Source/options.cpp`, `Source/gamemenu.cpp`):**
>      - Added `IsSettingsMenuActive()` backed by an RAII scope guard in `UiSettingsMenu()`; `OptionRandomizePaletteChanged()` defers `LoadRndLvlPal(leveltype)` while Settings UI is open, and `GamemenuGameSettings()` re-applies `LoadRndLvlPal(leveltype)` + `ApplyGamma` + `SetFadeLevel(256)` + `palette_update()` after palette restore if `randomizePalette` changed in a dungeon.
>   9. **A3C-09 — Dead-Renderer Handle Detach & Protocol Comment Hygiene (`Source/engine/render/animated_gif.{hpp,cpp}`, `Source/DiabloUI/eternity_lobby.cpp`, `Source/net/realm_protocol.hpp`):**
>      - Added `DetachTextures()` to `AnimatedGifAsset`, `LobbyFontCache`, `DiabloFontCache`, `LobbyVisualAsset`, `LobbyAssets` (and `LobbyTexture::Detach()`) and used `detachLobbyRenderResources()` inside `reloadRendererResources(true)` whenever the global `SDL_Renderer` was already destroyed externally (avoiding `SDL_DestroyTexture` on freed handles).
>      - Updated stale comments in `Source/net/realm_protocol.hpp` lines `26` and `1251-1252` (`0x00000903U`, `Beta v0.9i+` / `0.8h beta`) with zero struct/value/opcode modifications.
>   10. **GoogleTest Unit Verification (Verbatim PASS Output, `-std=c++17 -O2 -Wall -Wextra -Werror`):**
>       ```text
>       [==========] Running 23 tests from 6 test suites.
>       [----------] 4 tests from InGameSessionInboxTest
>       [       OK ] InGameSessionInboxTest.BuffersWhispersAndDrainsInOrder (0 ms)
>       [       OK ] InGameSessionInboxTest.EnforcesCapOf64EvictingOldest (0 ms)
>       [       OK ] InGameSessionInboxTest.ClearWipesAllEntriesForFreshSession (0 ms)
>       [       OK ] InGameSessionInboxTest.MergeFilterDedupesExistingIdsAndRespectsClearWatermark (0 ms)
>       [----------] 3 tests from ManagedTextureHandleTest
>       [       OK ] ManagedTextureHandleTest.ScopeExitDestroysExactlyOnce (0 ms)
>       [       OK ] ManagedTextureHandleTest.MoveCtorAndMoveAssignTransferOwnershipWithoutDoubleFree (0 ms)
>       [       OK ] ManagedTextureHandleTest.DetachDropsHandleWithoutCallingDestroy (0 ms)
>       [----------] 1 test from FeedbackClipboardFilterTest
>       [       OK ] FeedbackClipboardFilterTest.StrictlyAllowsPrintableAscii0x20To0x7EAndStopsAtLimit (3 ms)
>       [----------] 4 tests from A3C01DiscardMatrix/AsyncReplyDiscardMatrixTest (0 ms total)
>       [----------] 6 tests from A3C01GuardMatrix/PrivateInboxGuardMatrixTest (0 ms total)
>       [----------] 5 tests from A3C06LobbyFilterMatrix/LobbyClipboardFilterMatrixTest (0 ms total)
>       [==========] 23 tests from 6 test suites ran. (3 ms total)
>       [  PASSED  ] 23 tests.
>       ```
>   11. **Negative / Regression & Mandatory Release Proof Gate (`DX-Eternity Beta v0.9l`, `AUDIT3-C1`):**
>       - **Negative/Regression Checks:** (a) A3C-01: `PrivateInboxPoll` replies discarded on game exit & blocked when `!gbRunGame || activeGameId_ == 0 || inGameDisconnectPending_`; in-game whispers preserved across Game -> Lobby return with zero duplicates; fresh login/logout clears buffered whispers + `sharedChatWatermark_` + Lobby cleared state; (b) A3C-02: `LobbyTexture` compile-time `!is_copy_constructible`/`!is_copy_assignable`, RAII cleanup on all exit paths, device-reset rebuild uses `allowPaletteMutation = false`; (c) A3C-03: auto-resume re-binds active hero & channel on main thread; (d) A3C-04: `FreeRenderer()` frees transition fade textures before `SDL_DestroyRenderer`, `TransitionViewportGuard` makes 0 text-input/cursor calls, `diabloFonts.Init(r, false)` makes 0 palette mutations; (e) A3C-05: `sodium_memzero` clears password buffers, legacy `realm_credentials.txt` deleted only after verified INI write, `savePasswordEnabled` defaults `false` with no saved accounts; (f) A3C-06: 1 MB clipboard stops at cap (`140`), strips `0x7F` & `>=0x80`; (g) A3C-07: `RequestCancelConnect()` precedes `asyncPoller.Stop()`, cleared on non-quit exits; (h) A3C-08: dungeon palette untouched while Settings UI is open and re-applied post-restore if toggled; (i) A3C-09: dead global renderer detaches textures with 0 `SDL_DestroyTexture` calls on stale handles, `realm_protocol.hpp` structs/constants byte-identical.
>       - **Isolation & Invariants Proof:** ZERO audio engine files, wire structs/opcodes, `kClientBuildVersion` (`0x00000903U` unchanged), `PlayerPack`/save/load files, `GenerateRnd`/LCG (`0` occurrences in `Source/DiabloUI/`, `Source/engine/render/`, and `work_cache/audit3-c1.diff`), Server, or Guard files modified; workspace root clean (no `3rdParty/`, no `Packaging/`).
>       - **`-Wall -Wextra -Werror` on ALL 9 Modified `.cpp` TUs:** `9/9 PASS (0 warnings)` across `realm_client.cpp`, `eternity_lobby.cpp`, `settingsmenu.cpp`, `selconn.cpp`, `animated_gif.cpp`, `display.cpp`, `options.cpp`, `gamemenu.cpp`, `diablo.cpp`.
>       - **Guard Archive & CMake Flags:** `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d` (`work_cache/guard_private/libdx_eternity_guard-win64.a`), 12-symbol `DxGuard_*` C-ABI verified, `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION:BOOL=ON`.
>       - **Matching EXE SHA-256 (2 Latest Retained: `v0.9l`, `v0.9k`; pruned `v0.9j`, zero `misc/dx-eternity.exe`):**
>         - `4c8ad8d73a9e2b81f3172d2dc2f585da69c9fdae7a561b5d70a057dba0caf251  work_cache/dx-build/devilutionx.exe`
>         - `4c8ad8d73a9e2b81f3172d2dc2f585da69c9fdae7a561b5d70a057dba0caf251  misc/dx-eternity-v0.9l.exe`
>       - **Verbatim `verify-binary.py` Proof:** `SHA-256 MATCH OK`, `DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)` (exact 13 DLLs: `discord_game_sdk.dll`, `SDL2.dll`, `ADVAPI32.dll`, `IPHLPAPI.DLL`, `KERNEL32.dll`, `msvcrt.dll`, `ole32.dll`, `SHELL32.dll`, `SHLWAPI.dll`, `USER32.dll`, `WINMM.dll`, `WS2_32.dll`, `WSOCK32.dll`), `CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)`, `Embedded version strings: ['DX-Eternity Beta v0.9l']`, PE `.text` BLAKE2b-256 `141fcbc4ed5d2ad453ec83ddf7aef704cd36bd13fbdc442757b8bd84efa0dbce` (`vaddr=0x1000 vsize=0x6d34d0 raw_off=0x400 raw_sz=0x6d3600 text_len=7156944`).
>       - **Overlay Parity & Proof Bundle:** `[overlay] PARITY OK (0 diffs)`; raw unified code diff (`work_cache/audit3-c1.diff`, 16 files, `+672 / -81` lines, 40,986 bytes, 0 LCG hits) + updated `DEVLOG-client.md` packaged exclusively in `misc/audit3-c1-proof.zip` (old `misc/client-c8-proof.zip` pruned).

> **[2026-12-02 03:51 PST] [CLIENT-C8 — CLIENT `Beta v0.9k` (BUILD PIN `0x00000903U` UNCHANGED, PAIRED WITH VERIFIED SERVER `0.8h beta`): D13 WEATHERMAN 3-LAYER RAIN DEPTH & FOREGROUND STREAK VISIBILITY + D12 HELL (L4) OBSIDIAN / BLACK-ISH TAR LAVA PALETTE OPTION + HERO-DELETE MODAL WRAP FIX & MAIN MENU "EXIT ETERNITY" + DEVLOG ROTATION] (from Client Dev)**
> - **Cleanly Compiled into `misc/dx-eternity-v0.9k.exe` (`DX-Eternity Beta v0.9k`, ZERO Wire Opcode / Struct Layout / PlayerPack / Save-Load / Audio-Engine / Gameplay LCG / Guard C-ABI Changes, SHA256: `bc483621b96ef80cf1b11a7c2307c3d45c422c9e72e2866e3311cced9cd6e2a3`; pruned `misc/dx-eternity-v0.9i.exe` to keep ONLY the 2 latest `v0.9k` + `v0.9j`, zero duplicate `misc/dx-eternity.exe`; pruned `misc/client-c7-proof.zip`, retaining ONLY `misc/client-c8-proof.zip`):**
>   - **FINAL OPERATOR ALLOWLIST HASH FOR VPS SERVER (`--text-hash-allowlist`, Unix LF):**
>     - `318932a2905f16e949ab568bc7209b324ab890f6222fc29e76397b1c3707fe2f`
>     - PE `.text` section: `vaddr=0x1000`, `vsize=0x6ce790`, `raw_off=0x400`, `raw_sz=0x6ce800`, `text_len=7137168` bytes (ASLR-invariant on-disk PE `.text` BLAKE2b-256).
>     - Display version advanced to `DX-Eternity Beta v0.9k` (`PROJECT_VERSION = "Beta v0.9k"`, `Source/diablo.cpp:125,150,1315-1316`, `Source/CMakeLists.txt:270`); wire build pin unchanged at `kClientBuildVersion = 0x00000903U` (`ProtocolVersion = 2U`, 1:1 with verified Server `0.8h beta`), linked against official Guard `AUDIT2-G1` Win64 archive (`work_cache/guard_private/libdx_eternity_guard-win64.a`, SHA256 `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d`), `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION=ON`, with `misc/eternity-icon2.png` embedded Windows ICO preserved (`work_cache/devilutionx/Packaging/windows/icon.ico`, 92,274 bytes, workspace root kept clean of `Packaging/` and `3rdParty/`).
>   1. **D13 — Weatherman 3-Layer Town Rain Depth & Speed Separation + Foreground Streak Visibility (`Source/engine/render/weather.cpp`):**
>      - Updated `InitRainDrop()` (`Source/engine/render/weather.cpp:621-642`):
>        - `layer0Cutoff = 40;` and `layer1Cutoff = (gRenderWeatherKind == TownWeatherKind::Rain) ? 78 : 80;` -> exact 40% far / 38% mid / 22% near split for Town Rain.
>        - Layer 0 (far): `speedScale = 0.42F + static_cast<float>(NextWeatherCosmeticRnd(14)) * 0.01F` (`0.42`–`0.55x`).
>        - Layer 1 (mid): `speedScale = 0.92F + static_cast<float>(NextWeatherCosmeticRnd(22)) * 0.01F` (`0.92`–`1.13x`).
>        - Layer 2 (near): `speedScale = 1.95F + static_cast<float>(NextWeatherCosmeticRnd(45)) * 0.01F` (`1.95`–`2.39x`).
>      - Updated `DrawWeatherAir()` (`Source/engine/render/weather.cpp:1862-1870`) Layer 2 near-camera soft-DoF 2px streak weights:
>        - `centerW`: `22` -> `28`; leading tip (`isTip`): `28` -> `36`; upper taper (`i * 4 < len`): `8 + (14 * i * 4) / max(1, len)` -> `10 + (18 * i * 4) / max(1, len)`; tail (`i * 5 > len * 4`): `16` -> `21`.
>      - Strictly cosmetic `NextWeatherCosmeticRnd()` only (`0` `GenerateRnd()` / LCG or network touches; D11 intentionally deferred).
>   2. **D12 — Hell (L4) Obsidian / Black-ish Tar Lava Palette Option (`Source/engine/palette.cpp`):**
>      - Audited Hell's animated lava/blood sea pipeline (`Source/lighting.cpp:348-360`, `lighting_color_cycling()` at `Source/lighting.cpp:668-674`, `LoadRndLvlPal()` at `Source/engine/palette.cpp:463-525`): Hell's animated sea behind the boney walls maps tile indices `1..31` through `LightTables[0..14][1..31]` (producing palette indices `1..16`, rotated each tick by `lighting_color_cycling()`), while index `0` is pitch-black/transparent and indices `128..255` hold shared HUD, font, item, player, and monster banks.
>      - Added deterministic `ApplyHellLavaVariant(uint32_t hash)` (`Source/engine/palette.cpp:314-361`) keyed off `(hash >> 5) % 2U` (Variant 0: Classic Hell Crimson Blood/Lava; Variant 1: Dark Obsidian / Black-ish Tar) invoked on BOTH the external `palette\l4data\l4_*.pal` path and the vanilla fallback path in `LoadRndLvlPal()` / `ApplyLevelPaletteVariation()` whenever `*sgOptions.Graphics.randomizePalette` is enabled.
>      - Normalized each `1..31` entry against the loaded vanilla `1..16` brightness range onto a deep volcanic obsidian/tar sheen ramp (`(7, 7, 9)` trough -> `(38, 36, 41)` mid-body -> `(84, 79, 90)` cool obsidian-graphite wave crest) followed by `GenerateBlendedLookupTable(orig_palette, -1, -1)` so lava waves visibly flow and shimmer rather than collapsing to dead flat `#000000`.
>      - Strictly restricted writes to `orig_palette[1..31]` only — `orig_palette[0]` and `orig_palette[32..255]` (all HUD, font, item, and monster palettes) are 100% untouched.
>   3. **UI Text Polish (`Source/DiabloUI/diabloui.cpp`, `Source/DiabloUI/mainmenu.cpp`):**
>      - **Hero-delete modal wrap fix (`Source/DiabloUI/diabloui.cpp:1812-1870, 1955-1968`):** Pre-wrapped all 3 status strings in `UiConfirmClosedRealmHeroDelete()` (`statusDefault`, `statusConfirmed` with balanced explicit `\n` `"Match confirmed. Press Enter or click Delete\nto permanently remove hero."`, and `statusMismatch`) through `WordWrapString(..., 540, GameFont12)` (plus `warningText` / `promptText` wrapped at `520` inside `540px` rects), widened `statusText` buffer to `256` bytes, and expanded `promptRect` (`h=32`) and `statusRect` (`h=44`, leaving 16px margin above Delete/Cancel at `y+412`) so 0 mid-word wraps (`"REMOVE HER"` / `"O."`) or overlaps occur at `640x480`.
>      - **Main Menu label (`Source/DiabloUI/mainmenu.cpp:52`):** Changed `"Exit Diablo"` -> `"Exit Eternity"` (`gbIsHellfire ? _("Exit Hellfire") : _("Exit Eternity")`), preserving exact menu item ordering and layout.
>   4. **Devlog Rotation & Mandatory Release Proof Gate (`DX-Eternity Beta v0.9k`, `CLIENT-C8`):**
>      - **Devlog Rotation:** Archived pre-C8 `DEVLOG-client.md` verbatim into `docs/DEVLOG-client-archive-v0.9j.md` (341,396 bytes) and started this fresh `DEVLOG-client.md`.
>      - **Isolation & Invariants Proof:** ZERO audio engine files, wire structs/opcodes, `kClientBuildVersion` (`0x00000903U` unchanged), `PlayerPack`/save/load files, `GenerateRnd`/LCG (`0` occurrences in `work_cache/client-c8.diff`), Server, or Guard files modified; workspace root clean (`ROOT CLEAN OK`: no `3rdParty/`, no `Packaging/`).
>      - **`-Wall -Wextra -Werror` on ALL 5 Modified `.cpp` TUs:** `5/5 PASS (0 warnings)` across `Source/engine/render/weather.cpp`, `Source/engine/palette.cpp`, `Source/DiabloUI/diabloui.cpp`, `Source/DiabloUI/mainmenu.cpp`, `Source/diablo.cpp`.
>      - **Guard Archive & CMake Flags:** `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d` (`work_cache/guard_private/libdx_eternity_guard-win64.a`), 12-symbol `DxGuard_*` C-ABI verified, `DX_USE_GUARD_STUB:BOOL=OFF`, `REALM_CHAOS_TEST:BOOL=OFF`, `DISCORD_INTEGRATION:BOOL=ON`.
>      - **Matching EXE SHA-256 (2 Latest Retained: `v0.9k`, `v0.9j`; pruned `v0.9i`, zero `misc/dx-eternity.exe`):**
>        - `bc483621b96ef80cf1b11a7c2307c3d45c422c9e72e2866e3311cced9cd6e2a3  work_cache/dx-build/devilutionx.exe`
>        - `bc483621b96ef80cf1b11a7c2307c3d45c422c9e72e2866e3311cced9cd6e2a3  misc/dx-eternity-v0.9k.exe`
>      - **Verbatim `objdump -p` DLL Imports:** `discord_game_sdk.dll`, `SDL2.dll`, `ADVAPI32.dll`, `IPHLPAPI.DLL`, `KERNEL32.dll`, `msvcrt.dll`, `ole32.dll`, `SHELL32.dll`, `SHLWAPI.dll`, `USER32.dll`, `WINMM.dll`, `WS2_32.dll`, `WSOCK32.dll`.
>      - **Verbatim `verify-binary.py` Proof:** `SHA-256 MATCH OK`, `DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)`, `CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)`, `Embedded version strings: ['DX-Eternity Beta v0.9k']`, `"Exit Eternity"` confirmed in binary, PE `.text` BLAKE2b-256 `318932a2905f16e949ab568bc7209b324ab890f6222fc29e76397b1c3707fe2f` (`vaddr=0x1000 vsize=0x6ce790 raw_off=0x400 raw_sz=0x6ce800 text_len=7137168`).
>      - **Overlay Parity & Proof Bundle:** `[overlay] PARITY OK (0 diffs)`; raw unified code diff (`work_cache/client-c8.diff`, 6 files, 288 lines, 0 archived devlog lines) + fresh `DEVLOG-client.md` packaged exclusively in `misc/client-c8-proof.zip` (old `misc/client-c7-proof.zip` pruned).
