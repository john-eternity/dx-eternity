# DevilutionX: Eternity — Client Devlog (v0.9p+)

> **[ARCHIVED DEVLOGS IN `docs/`]**
> - `docs/DEVLOG-client-archive-v0.9p.md` (56,314 bytes) — `Beta v0.9k` through `Beta v0.9p` (`CLIENT-C8`, `AUDIT3-C1`, `MERGE-AUDIO-C1`, `MERGE-C2`, `MERGE-C3`, `CLIENT-C9`).
> - `docs/DEVLOG-client-archive-v0.9j.md` (341,396 bytes) — `Beta v0.9j` and prior milestones.
> - `docs/DEVLOG-client-archive.md` (226,114 bytes) — earlier baseline archive.

> **[2026-12-02 13:22 PST] [CLIENT-C11 — CLIENT `Beta v0.9r` (BUILD PIN `0x00000903U` UNCHANGED, 100% COMPATIBLE WITH SERVER `0.8j`): D14c WEATHER POLISH (0% VERTICAL TRACKING, NO SNOW COMET TRAILS, 3-LAYER RAIN SEPARATION) + UI-4b REMOVE SEMICOLONS IN UNIQUES + UI-6 MAIN MENU "dxeternity.net"] (from Client Dev)**
> - **Cleanly Compiled into `misc/dx-eternity-v0.9r.exe` (`DX-Eternity Beta v0.9r`, ZERO Wire Opcode / Struct Layout / PlayerPack / Save-Load / Gameplay LCG / Guard C-ABI / Data-Table / Realm Host Changes, SHA256: `fd73efbca77916493b7161cce1765ed49d6754709b3d971a8c68fbdaf9078d2b`; pruned `misc/dx-eternity-v0.9p.exe` to keep ONLY the 2 latest `v0.9r` + `v0.9q`, zero duplicate `misc/dx-eternity.exe`; pruned `misc/client-c10-proof.zip`, retaining ONLY `misc/client-c11-proof.zip`):**
>   - **FINAL OPERATOR ALLOWLIST HASH FOR VPS SERVER (`--text-hash-allowlist`, Unix LF):**
>     - `cb2f9c8d85602509f003209bcaefaefc5f5886ddfa8164496bf14d26f7da6ffd`
>     - PE `.text` section: `vaddr=0x1000`, `vsize=0x6e4530`, `raw_off=0x400`, `raw_sz=0x6e4600`, `text_len=7226672` bytes (ASLR-invariant on-disk PE `.text` BLAKE2b-256).
>     - Display version advanced to `DX-Eternity Beta v0.9r` (`PROJECT_VERSION = "Beta v0.9r"`, `Source/diablo.cpp:125,150,1315-1316`, `Source/CMakeLists.txt:270`); wire build pin unchanged at `kClientBuildVersion = 0x00000903U` (`ProtocolVersion = 2U`, 100% compatible with Server `0.8j`), linked against official Guard `AUDIT2-G1` Win64 archive (`work_cache/guard_private/libdx_eternity_guard-win64.a`, SHA256 `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d`), `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION=ON`, with `misc/eternity-icon2.png` embedded multi-size Windows ICO preserved (`work_cache/devilutionx/Packaging/windows/icon.ico`, 100,012 bytes, `.rsrc` `0x18a10`, workspace root kept clean of `Packaging/` and `3rdParty/`).
>   1. **D14c — Weather Polish: 0% Vertical Tracking, No Snow Comet Trails & 3-Layer Rain Speed Separation (`Source/engine/render/weather_kinematics.hpp`, `Source/engine/render/weather.cpp`):**
>      - Set `kAirborneRainSnowCamTrackY = 0.00F` (0% vertical tracking) while keeping `kAirborneRainSnowCamTrackX = 1.00F` (full horizontal parallax), AshStorm `1.00F` on X & Y, and ground splashes, puddles, and settling snow 100% world-anchored.
>      - Eliminated all directional/asymmetric snowflake comet trails (`kSnowMotionTrailSegments = 0U`) by introducing pure 4-fold symmetric `GetSnowFlakeStamp(layer, shape, zoomed)` templates (`|dx| + |dy| <= 2`) across `DrawWeatherBackground()`, `DrawWeatherAir()`, and `DrawSingleSettlingSnowFlake()`, while keeping Snow base speeds unchanged (Light `145.0F`, Heavy `160.8F`).
>      - Restored clear 3-layer Rain speed separation and calmer far layer in `ComputeRainLayerSpeedScale()` (`Layer 0 = 0.72F` + jitter `0..8`, `Layer 1 = 1.06F` + jitter `0..14`, `Layer 2 = 1.75F` + jitter `0..22`), preserving Light Rain `460.0F`, Heavy Rain `488.0F`, and 40%/38%/22% layer distribution. Strictly cosmetic RNG only (`0` `GenerateRnd()` touches).
>   2. **UI-4b — Remove Semicolon (`;`) Separators from Unique Item Descriptions (`Source/items.cpp`):**
>      - Replaced the sole remaining semicolon in `PrintItemPower()` (`IPL_WORLDBREAKER`, `Source/items.cpp:4160`: `"360 cleave; 10% Stone Curse nova"` -> `"360 cleave, 10% Stone Curse nova"`). Verified `0` semicolons remain across all `PrintItemPower()` strings; `Source/itemdat.{h,cpp}` 100% untouched; `WrapTextToPixelWidth()` / `DrawUniqueInfo()` / `PrintInfo()` intact.
>   3. **UI-6 — Main Menu Closed Realm Label Update (`Source/DiabloUI/mainmenu.cpp`):**
>      - Updated Main Menu Closed Realm button display text (`Source/DiabloUI/mainmenu.cpp:44`) from `"eternal.monster"` to `"dxeternity.net"`. UI label only — live Realm server host/IP/DNS/INI settings (`Source/options.cpp:495,535,1460`, `Source/net/realm_client.{h,cpp}`) 100% untouched.
>   4. **GoogleTest Unit Verification (Verbatim PASS Output, `-std=c++17 -O2 -Wall -Wextra -Werror`):**
>      ```text
>      [==========] Running 54 tests from 19 test suites.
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
>      [----------] 2 tests from ClientC9D14WeatherTest (0 ms total)
>      [----------] 2 tests from ClientC9B8TormentDiabloTest (0 ms total)
>      [----------] 3 tests from ClientC10D14bWeatherTest (0 ms total)
>      [----------] 4 tests from ClientC10Ui4InfoBoxLayoutTest (0 ms total)
>      [----------] 3 tests from ClientC11D14cWeatherTest
>      [       OK ] ClientC11D14cWeatherTest.RainSnowTrackingIsFullHorizontalAndZeroVerticalWhileAshStaysFull (0 ms)
>      [       OK ] ClientC11D14cWeatherTest.RainLayersClearlySeparatedAndSnowBaseSpeedsUnchanged (0 ms)
>      [       OK ] ClientC11D14cWeatherTest.SnowFlakeStampsHaveZeroMotionTrailsAndStrictFourFoldSymmetry (0 ms)
>      [----------] 1 test from ClientC11Ui4bUniqueTextTest
>      [       OK ] ClientC11Ui4bUniqueTextTest.CustomUniqueDescriptionsContainZeroSemicolonsAndFitFrame (0 ms)
>      [----------] 4 tests from A3C01DiscardMatrix/AsyncReplyDiscardMatrixTest (0 ms total)
>      [----------] 6 tests from A3C01GuardMatrix/PrivateInboxGuardMatrixTest (0 ms total)
>      [----------] 5 tests from A3C06LobbyFilterMatrix/LobbyClipboardFilterMatrixTest (0 ms total)
>      [==========] 54 tests from 19 test suites ran. (2 ms total)
>      [  PASSED  ] 54 tests.
>      ```
>   5. **Mandatory Release Proof Gate (`DX-Eternity Beta v0.9r`, `CLIENT-C11`):**
>      - **Isolation & Invariants Proof:** `0` new `GenerateRnd`/`AdvanceRndSeed` hits in `work_cache/client-c11.diff`; `Source/itemdat.{h,cpp}` (`UniqueItems[]`) and `Source/monstdat.{h,cpp}` (`sizeof(MonsterData) == 88`) 100% untouched; live Realm server host/IP/DNS settings (`Source/options.cpp:495,535,1460`, `Source/net/`) 100% untouched; wire build pin (`kClientBuildVersion = 0x00000903U`, `ProtocolVersion = 2U`), `PlayerPack`/save/load, Server, and Guard files untouched; workspace root clean (`! -e 3rdParty && ! -e Packaging`; root `*.md`: `DEVLOG-client.md`, `README-PL.md`, `README.md`); `0` fuzz runs per standing policy.
>      - **`-Wall -Wextra -Werror` on ALL 4 Modified `.cpp` TU Checks:** `4/4 PASS (0 warnings)` across `Source/engine/render/weather.cpp`, `Source/items.cpp`, `Source/DiabloUI/mainmenu.cpp`, `Source/diablo.cpp`.
>      - **Guard Archive & CMake Flags:** `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d` (`work_cache/guard_private/libdx_eternity_guard-win64.a`), 12-symbol `DxGuard_*` C-ABI verified, `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION:BOOL=ON`.
>      - **Matching EXE SHA-256 (2 Latest Retained: `v0.9r`, `v0.9q`; pruned `v0.9p`, zero `misc/dx-eternity.exe`):**
>        - `fd73efbca77916493b7161cce1765ed49d6754709b3d971a8c68fbdaf9078d2b  ./work_cache/dx-build/devilutionx.exe`
>        - `fd73efbca77916493b7161cce1765ed49d6754709b3d971a8c68fbdaf9078d2b  ./misc/dx-eternity-v0.9r.exe`
>      - **Verbatim `verify-binary.py` Proof:** `SHA-256 MATCH OK`, `DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)` (exact 13 DLLs: `discord_game_sdk.dll`, `SDL2.dll`, `ADVAPI32.dll`, `IPHLPAPI.DLL`, `KERNEL32.dll`, `msvcrt.dll`, `ole32.dll`, `SHELL32.dll`, `SHLWAPI.dll`, `USER32.dll`, `WINMM.dll`, `WS2_32.dll`, `WSOCK32.dll`), `CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)`, `Embedded version strings: ['DX-Eternity Beta v0.9r']`, PE `.text` BLAKE2b-256 `cb2f9c8d85602509f003209bcaefaefc5f5886ddfa8164496bf14d26f7da6ffd` (`vaddr=0x1000 vsize=0x6e4530 raw_off=0x400 raw_sz=0x6e4600 text_len=7226672`).
>      - **Overlay Parity & Proof Bundle:** `[overlay] PARITY OK (0 diffs)`; raw unified code diff (`work_cache/client-c11.diff`, 6 files, `+104 / -88` lines, 14,613 bytes, 0 LCG hits) + updated `DEVLOG-client.md` packaged exclusively in `misc/client-c11-proof.zip` (old `misc/client-c10-proof.zip` pruned).

> **[2026-12-02 12:48 PST] [CLIENT-C10 — CLIENT `Beta v0.9q` (BUILD PIN `0x00000903U` UNCHANGED, 100% COMPATIBLE WITH SERVER `0.8j`): D14b WEATHER OPTION 1 CAMERA TRACKING & BRISKER RAIN SPEED + UI-4 UNIQUE ITEM INFO-BOX & HUD FRAME OVERFLOW FIX] (from Client Dev)**
> - **Cleanly Compiled into `misc/dx-eternity-v0.9q.exe` (`DX-Eternity Beta v0.9q`, ZERO Wire Opcode / Struct Layout / PlayerPack / Save-Load / Gameplay LCG / Guard C-ABI / Data-Table Changes, SHA256: `a68d26dca510ebcfaab624b8f60c3666e8b08e4eb0fde93e2b0464a992333f9e`; pruned `misc/dx-eternity-v0.9o.exe` to keep ONLY the 2 latest `v0.9q` + `v0.9p`, zero duplicate `misc/dx-eternity.exe`; pruned `misc/client-c9-proof.zip`, retaining ONLY `misc/client-c10-proof.zip`):**
>   - **FINAL OPERATOR ALLOWLIST HASH FOR VPS SERVER (`--text-hash-allowlist`, Unix LF):**
>     - `7b16a852ee3b4a4ac42d45bce96e5aa1c4ecd2da9deda54bd3dbd9ca3144f2c0`
>     - PE `.text` section: `vaddr=0x1000`, `vsize=0x6e46b0`, `raw_off=0x400`, `raw_sz=0x6e4800`, `text_len=7227056` bytes (ASLR-invariant on-disk PE `.text` BLAKE2b-256).
>     - Display version advanced to `DX-Eternity Beta v0.9q` (`PROJECT_VERSION = "Beta v0.9q"`, `Source/diablo.cpp:125,150,1315-1316`, `Source/CMakeLists.txt:270`); wire build pin unchanged at `kClientBuildVersion = 0x00000903U` (`ProtocolVersion = 2U`, 100% compatible with Server `0.8j`), linked against official Guard `AUDIT2-G1` Win64 archive (`work_cache/guard_private/libdx_eternity_guard-win64.a`, SHA256 `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d`), `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION=ON`, with `misc/eternity-icon2.png` embedded multi-size Windows ICO preserved (`work_cache/devilutionx/Packaging/windows/icon.ico`, 100,012 bytes, `.rsrc` `0x18a10`, workspace root kept clean of `Packaging/` and `3rdParty/`).
>   1. **D14b — Airborne Rain & Snow Option 1 Camera Tracking & Brisker Rain Speed (`Source/engine/render/weather_kinematics.hpp`, `Source/engine/render/weather.cpp`):**
>      - Replaced single `decoupleCamera` bool in `StepAirborneWeatherParticle()` with explicit `camTrackX` / `camTrackY` tracking scales: Rain & Snow use `kAirborneRainSnowCamTrackX = 1.00F` (full horizontal world-anchored parallax) and `kAirborneRainSnowCamTrackY = 0.18F` (subtle 18% vertical tracking so walking south never freezes drops); AshStorm keeps `1.00F` on both axes; ground splashes, puddles, and settling snow remain 100% world-anchored in `DrawWeatherGroundTile()`.
>      - Kept Snow speed and layer scales 100% unchanged from verified `Beta v0.9p` (Light Snow `145.0F`, Heavy Snow `201.0F * 0.80F = 160.8F`, unchanged Snow layer speed ranges).
>      - Restored Heavy Rain base fall speed to `488.0F` (`Heavy >= Light` `460.0F`) and extracted pure `ComputeRainLayerSpeedScale(uint8_t layer)` (`0.84F` far / `1.04F` mid / `1.42F` near; `layer 0 >= 0.82F` and strictly `layer 0 < layer 1 < layer 2`), preserving CLIENT-C8 40%/38%/22% distribution and foreground Layer 2 streak visibility. Strictly cosmetic RNG only (`0` `GenerateRnd()` touches).
>   2. **UI-4 — Unique Item Frame Overflow Fix (`Source/engine/render/infobox_layout.hpp`, `Source/items.cpp`, `Source/control.cpp`):**
>      - Added pure header-only layout & wrapping engine `Source/engine/render/infobox_layout.hpp` (`WrapTextToPixelWidth()`, `LayoutGroupedWrappedLines()`, `ComputeUniformLinesLayout()`): measures text against exact inner usable pixel width, prefers semantic punctuation splits (`", "`, `"; "`, `": "`) when balanced, falls back to rightmost whitespace / hyphen-slash word break, and hard-wraps unbreakable UTF-8 tokens with zero overflow.
>      - Updated `DrawUniqueInfo()` (`Source/items.cpp`) to wrap unique item titles and every `PrintItemPower()` line within symmetric `kUniqueInfoTextWidth = 249px` (`8px` horizontal padding inside the `265x297` inner ornate frame) and clamp grouped wrapped power lines strictly within `[position.y + 106, position.y + 318]` below the divider bar, preventing horizontal or vertical border spill on long custom uniques (`Kadi's Fury`, `Omen`, `Loxley`, `Worldbreaker`) without editing `UniqueItems[]` (`Source/itemdat.{h,cpp}` 100% untouched).
>      - Updated `PrintInfo()` (`Source/control.cpp`) to preserve exact vanilla spacing when `InfoString` fits within `InfoBoxSize` (`288x64`) and automatically word-wrap (`spacing = 1`, `innerWidth = 276px`) + vertically clamp `6+` wrapped lines inside `InfoBoxSize` whenever long or dense item/UI lines would otherwise overflow.
>   3. **GoogleTest Unit Verification (Verbatim PASS Output, `-std=c++17 -O2 -Wall -Wextra -Werror`):**
>      ```text
>      [==========] Running 50 tests from 17 test suites.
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
>      [----------] 2 tests from ClientC9D14WeatherTest (0 ms total)
>      [----------] 2 tests from ClientC9B8TormentDiabloTest (0 ms total)
>      [----------] 3 tests from ClientC10D14bWeatherTest
>      [       OK ] ClientC10D14bWeatherTest.RainSpeedsBriskAndHeavyAtLeastLightWhileSnowUnchanged (0 ms)
>      [       OK ] ClientC10D14bWeatherTest.RainLayerSpeedScaleFarLayerBriskAndStrictlyMonotonic (0 ms)
>      [       OK ] ClientC10D14bWeatherTest.Option1CameraTrackingAppliesFullHorizontalAndSubtleVerticalForRainSnow (0 ms)
>      [----------] 4 tests from ClientC10Ui4InfoBoxLayoutTest
>      [       OK ] ClientC10Ui4InfoBoxLayoutTest.LongCustomUniqueStringsWrapWithinInnerFrameWidth (0 ms)
>      [       OK ] ClientC10Ui4InfoBoxLayoutTest.UnbreakableOversizedTokenHardWrapsWithZeroOverflow (0 ms)
>      [       OK ] ClientC10Ui4InfoBoxLayoutTest.CustomUniquesAndDensePowerListsFitStrictlyInsideFrameBounds (0 ms)
>      [       OK ] ClientC10Ui4InfoBoxLayoutTest.HudInfoBoxUniformLayoutClampsVerticallyForSixPlusLines (0 ms)
>      [----------] 4 tests from A3C01DiscardMatrix/AsyncReplyDiscardMatrixTest (0 ms total)
>      [----------] 6 tests from A3C01GuardMatrix/PrivateInboxGuardMatrixTest (0 ms total)
>      [----------] 5 tests from A3C06LobbyFilterMatrix/LobbyClipboardFilterMatrixTest (0 ms total)
>      [==========] 50 tests from 17 test suites ran. (2 ms total)
>      [  PASSED  ] 50 tests.
>      ```
>   4. **Mandatory Release Proof Gate (`DX-Eternity Beta v0.9q`, `CLIENT-C10`):**
>      - **Isolation & Invariants Proof:** `0` new `GenerateRnd`/`AdvanceRndSeed` hits in `work_cache/client-c10.diff`; `Source/itemdat.{h,cpp}` (`UniqueItems[]`) and `Source/monstdat.{h,cpp}` (`sizeof(MonsterData) == 88`) 100% untouched; wire build pin (`kClientBuildVersion = 0x00000903U`, `ProtocolVersion = 2U`), `PlayerPack`/save/load, Server, and Guard files untouched; workspace root clean (`! -e 3rdParty && ! -e Packaging`; root `*.md`: `DEVLOG-client.md`, `README-PL.md`, `README.md`); `0` fuzz runs per standing policy.
>      - **`-Wall -Wextra -Werror` on ALL 4 Modified `.cpp` TU Checks:** `4/4 PASS (0 warnings)` across `Source/engine/render/weather.cpp`, `Source/control.cpp`, `Source/items.cpp`, `Source/diablo.cpp`.
>      - **Guard Archive & CMake Flags:** `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d` (`work_cache/guard_private/libdx_eternity_guard-win64.a`), 12-symbol `DxGuard_*` C-ABI verified, `DX_USE_GUARD_STUB=OFF`, `REALM_CHAOS_TEST=OFF`, `DISCORD_INTEGRATION:BOOL=ON`.
>      - **Matching EXE SHA-256 (2 Latest Retained: `v0.9q`, `v0.9p`; pruned `v0.9o`, zero `misc/dx-eternity.exe`):**
>        - `a68d26dca510ebcfaab624b8f60c3666e8b08e4eb0fde93e2b0464a992333f9e  ./work_cache/dx-build/devilutionx.exe`
>        - `a68d26dca510ebcfaab624b8f60c3666e8b08e4eb0fde93e2b0464a992333f9e  ./misc/dx-eternity-v0.9q.exe`
>      - **Verbatim `verify-binary.py` Proof:** `SHA-256 MATCH OK`, `DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)` (exact 13 DLLs: `discord_game_sdk.dll`, `SDL2.dll`, `ADVAPI32.dll`, `IPHLPAPI.DLL`, `KERNEL32.dll`, `msvcrt.dll`, `ole32.dll`, `SHELL32.dll`, `SHLWAPI.dll`, `USER32.dll`, `WINMM.dll`, `WS2_32.dll`, `WSOCK32.dll`), `CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)`, `Embedded version strings: ['DX-Eternity Beta v0.9q']`, PE `.text` BLAKE2b-256 `7b16a852ee3b4a4ac42d45bce96e5aa1c4ecd2da9deda54bd3dbd9ca3144f2c0` (`vaddr=0x1000 vsize=0x6e46b0 raw_off=0x400 raw_sz=0x6e4800 text_len=7227056`).
>      - **Overlay Parity & Proof Bundle:** `[overlay] PARITY OK (0 diffs)`; raw unified code diff (`work_cache/client-c10.diff`, 7 files, `+476 / -50` lines, 28,062 bytes, 0 LCG hits) + rotated `DEVLOG-client.md` packaged exclusively in `misc/client-c10-proof.zip` (old `misc/client-c9-proof.zip` pruned).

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
