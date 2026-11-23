> **[2026-11-23 01:58 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-24] (from Client Dev)**
> - **TASK BATCH C-24 (`Beta v0.8h` — Live Ping Indicator (A36), Login/Register Copy-Paste (A43), Bigger Lobby Infinity Logo & 5 Lobby/Character-Screen Polish Wins) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `f069a598684196f282847337b54ad35c94ceb4997346be0ce7df331bc9ae1ec6`):**
>   1. **Live Ping Indicator (Task A36 — `Source/net/realm_client.h/.cpp`, `Source/DiabloUI/eternity_lobby.hpp/.cpp`, `Source/engine/render/scrollrt.cpp`):**
>      - Added `std::chrono::steady_clock` RTT measurement + 3-sample smoothing around existing `OP_PING`/`OP_PONG` in `RealmClient` (zero server/protocol changes), polling every `5000ms` across both Lobby and in-game (`TickKeepalive()`), exposed via `GetPingMs()` and reset on `Disconnect()`.
>      - Added color-coded live `Ping: XX ms` readout (`#4CD964` `<80ms`, `#FFD740` `80..150ms`, `#FF5252` `>150ms`, `--` before first sample) inside the Lobby left-rail Realm Stats block (dirty-flagging redraws ONLY when displayed integer ping changes) and an unobtrusive top-right in-game HUD ping readout gated strictly on `gbIsClosedRealm` (hidden in Single Player).
>   2. **Copy/Paste on Account Login & Creation Screens (Task A43 — `Source/DiabloUI/multi/selconn.cpp`, `Source/DiabloUI/diabloui.cpp`):**
>      - Added full `Ctrl+V` / `Shift+Insert` paste (stripping `\r`/`\n`/`\t` and clamping to field max length), `Ctrl+A` select-all-replace with visual highlight, and `Ctrl+C`/`Ctrl+X` strictly on non-password fields (blocked on password fields so masked credentials can never be copied or revealed).
>   3. **Bigger Top-Left Burning Infinity Logo & 5 Quick Lobby/Hero Polish Fixes (`Source/DiabloUI/eternity_lobby.cpp`, `Source/DiabloUI/hero/selhero.cpp`):**
>      - Scaled the `599x337` burning infinity logo slot and sprite to ~90% of left-rail button width with native aspect ratio (`337/599`).
>      - Verified zero hardcoded client-side welcome line in live Closed Realm mode (server Yellow Welcome Message only).
>      - Fixed `'Join'` button scale mismatch in `DiabloFontCache` by anchoring scaling to a shared cap-height reference instead of per-string bounding-box `cropH` (preventing `'J'`'s descender from shrinking `'Join'`).
>      - Renamed `"New Multi Player Hero"` -> `"New Closed Realm Hero"` when `gbIsClosedRealm` is true (preserving Single Player / non-Realm text).
>      - Added ~280ms classic Diablo menu fade-in from black on entering `RunEternityLobby()` (returning to 0-GPU dirty-driven idle once alpha hits `0`) and live Whisper Purple (`#B57BFF`) chat input text tinting on `/w `, `/whisper `, or `/msg `.
>   4. **Version & Static Packaging (`Beta v0.8h`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.8h"`, `gszVersionNumber` -> `"Beta v0.8h"`, and `PROJECT_VERSION` -> `"Beta v0.8h"`. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), and 100% Source parity.

> **[2026-11-23 01:21 PST] [CLIENT POLISH — LOBBY INPUT SELECTION & EXOCET HEADERS/BUTTONS] (from Client Dev)**
> - **Rebuilt `misc/dx-eternity.exe` (`Beta v0.8g`, SHA256: `47bd8c2e7c1f5bab9976722c2551ee211af53a3b01e130de3b0d000474644b9a`)** via MinGW-w64 CMake/Ninja with static OpenAL Soft 1.23.1 (BSinc24 + HRIR patches) and static runtime libs (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only):
>   - **Create Game Name Default Selection & Full Lobby Text Selection:** Opening the Create Game drawer, clicking `Random`, or tabbing/clicking back into Game Name selects all text by default with a high-contrast golden-amber highlight so typing immediately replaces it. Added full caret positioning, click-and-drag substring highlighting, double-click select-all, `Left`/`Right`/`Home`/`End` (+ `Shift` range selection), and range-aware `Ctrl+C`/`Ctrl+X`/`Ctrl+V`/`Backspace`/`Delete` across all single-line Lobby inputs.
>   - **Exocet Headers & Buttons + MPQ Fonts + Portrait/Typography Polish:** Applied `assets/fonts/excocet.ttf` (loaded from `dx-eternity.mpq` with disk fallback) + drop shadow consistently across all Lobby headers and buttons (including drawer `Random`, `Refresh`, Difficulty, Max Players, and Feedback category buttons), kept `assets/fonts/lobby.ttf` loaded from `dx-eternity.mpq` for chat/roster/status text, kept the frameless aspect-ratio-preserving hero portrait, and kept +35% chat and +50%/+20% status box sizing.

> **[2026-11-22 09:28 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-23] (from Client Dev)**
> - **TASK BATCH C-23 (`Beta v0.8g` — Persistent Lobby `/clear`, Always-Resume Lobby Music, Global Alt-Tab Audio Mute (Task C5), & Lobby UI Polish) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `ffa93bbc77020186e8abbe83ce7b1cdef1e34ba3edb42c192fdbdbd20088d5ce`):**
>   1. **Persistent Lobby `/clear` Across Game Transitions (`Source/DiabloUI/eternity_lobby.hpp/.cpp`, `Source/net/realm_client.cpp`):**
>      - Added per-channel session watermarks (`gClearedBeforeMessageId[4]`, `gChannelClearedInSession[4]`, and account tracking + `ResetLobbyClearedChatState()` called on `RealmClient::Disconnect()` and account switch).
>      - Typing `/clear` records the channel's max seen `messageId`; returning from a Closed Realm game still advances `ch.lastMessageId` from `OP_CHAT_JOIN_CHANNEL_RESP` / `OP_CHAT_POLL_RESP` while filtering out cleared history (`messageId == 0` or `<= watermark`) and rendering any brand-new messages cleanly. Fresh logins still receive the Yellow Welcome Message.
>   2. **Always-Resume Lobby Music Across All Lobby Exits (`Source/DiabloUI/eternity_lobby.cpp`):**
>      - Updated `LobbyMusicGuard` and `SDL_QUIT` paths to always save the current `music/lobby.mp3` playback position when leaving the Lobby (entering a game, returning to Character Select, or exiting to Main Menu) instead of resetting it, so every return to the Lobby smoothly resumes with the 3.0-second fade-in.
>   3. **Mute In-Game Music, Weather Ambient Loops & Thunder When Alt-Tabbed (Task C5 — `Source/engine/sound.h/.cpp`, `Source/engine/sound_stubs.cpp`, `Source/utils/soundsample.cpp`, `Source/diablo.cpp`, `Source/init.cpp`, `Source/DiabloUI/diabloui.cpp`, `Source/DiabloUI/eternity_lobby.cpp`, `Source/effects.cpp`, `Source/engine/render/weather.cpp`):**
>      - Fixed root cause where `diablo_focus_pause()` returned early in multiplayer / Closed Realm (`gbIsMultiplayer == true`) before muting audio, and where OpenAL Soft / weather thunder SFX were never gated on window focus.
>      - Added `sound_set_window_focused(bool)` / `sound_is_window_focused()` controlling OpenAL master listener gain (`alListenerf(AL_GAIN, 0.0F / 1.0F)`), gating `SoundSample` OpenAL + `Aulib::Stream` gain/mute without losing playback position or active 3s Lobby fade-in, silencing `PlayWeatherSFX` / `PlayLoopingSFX` / `SyncWeatherAudio()` loops and thunder while unfocused, and wiring all SDL2 focus/minimize/restore events across gameplay, DiabloUI, and Eternity Lobby.
>   4. **Lobby Fonts, Portrait & Sizing Polish (`Source/DiabloUI/eternity_lobby.cpp`):**
>      - Wired `dx-eternity.mpq` asset loading (with loose-disk fallback) for `assets/fonts/lobby.ttf`, `assets/fonts/lobby-bold.ttf`, and TrueType Diablo font `assets/fonts/excocet.ttf` (used across Lobby buttons & headers with a crisp dark drop shadow).
>      - Removed the redundant class-colored squares from both the right-hand roster list and the left-rail black player/realm stats box, and rendered the hero class portrait frameless with exact aspect-ratio scaling on the right side of the hero header.
>      - Increased chat font size by +35% and player/realm status box text by +50% (with player name boosted +20%), widening and deepening the left-rail status box to fit cleanly with zero clipping.
>   5. **Version & Static Packaging (`Beta v0.8g`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.8g"`, `gszVersionNumber` -> `"Beta v0.8g"`, and `PROJECT_VERSION` -> `"Beta v0.8g"`. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), embedded version strings, and 100% Source parity. Zero wire protocol changes.

> **[2026-11-22 08:44 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-22] (from Client Dev)**
> - **TASK BATCH C-22 (`Beta v0.8f` — Vibrant Orange System Announcements + Lobby Music Resume with 3.0-Second Fade-In + Live Realm Stats on Left Rail (Task A33)) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `27a5381ff406939842899b9d89f8d50225ed2fd912c5997f2f7b3107c0e15a42`):**
>   1. **Vibrant Orange System Announcements (`Source/DiabloUI/eternity_lobby.hpp/.cpp`):**
>      - Updated `LobbyPalette::ChatAnnouncement` (`CHAT_FLAG_ANNOUNCEMENT`, `0x10`) from Pink (`#FF77D9`) to **Vibrant Orange** (`#FF7A1A`, `{ 255, 122, 26, 255 }`) so system announcements contrast cleanly against Purple whispers (`#B57BFF`), Yellow welcome banners (`#FFD740`), and Gold `/who` system replies (`#C8A055`), while keeping `[System]` formatting and exact flag priority intact.
>   2. **Lobby Music Resume + 3.0-Second Fade-In (`Source/utils/soundsample.h/.cpp`, `Source/engine/sound.h/.cpp`, `Source/engine/sound_stubs.cpp`, `Source/DiabloUI/eternity_lobby.cpp`):**
>      - Added `GetPlaybackPositionMs()`, `SeekToMs()`, and `SetFadeScale()` to `SoundSample` supporting both OpenAL Soft (`AL_SEC_OFFSET` / `AL_GAIN`) and `Aulib::Stream` (`seekToTime` / `setVolume`), resetting fade/mute cleanly on `Release()`.
>      - Added persistent `gLobbyMusicResumeMs` + `music_save_lobby_position()`, `music_reset_lobby_position()`, `music_is_lobby_fading()`, and `music_update_lobby_fade()`. Leaving the Lobby to enter a Closed Realm game (`EnteredGame`) saves the exact playback position; returning to `RunEternityLobby()` seeks directly to the saved offset and smoothly fades in over **3.0 seconds** (`0.0f -> 1.0f`) while respecting live `*sgOptions.Audio.musicVolume` and mute changes (with zero unnecessary screen redraws during the ramp). Exiting to Character Select / Main Menu or fresh login resets the saved position back to `0`.
>   3. **Live Realm Stats on Left-Rail Character Plate (Task A33 — `Source/net/realm_protocol.hpp`, `Source/net/realm_client.h/.cpp`, `Source/DiabloUI/eternity_lobby.hpp/.cpp`):**
>      - Added verbatim Server `0.7s beta` opcodes `OP_REALM_STATS_REQ = 0x0408` (0B) and `OP_REALM_STATS_RESP = 0x0409` with packed 16-byte `RealmStatsResponsePayload` and exact compile-time `sizeof()` + `offsetof()` `static_assert` checks.
>      - Implemented `RealmClient::GetRealmStats()` (gracefully returning `false` without disconnecting on legacy servers).
>      - Polled immediately upon entering `RunEternityLobby()` and every **`4000ms`** thereafter, setting `needsRedraw = true` **ONLY** when `playersOnline`, `playersInGame`, or `activeGames` actually change (preserving 0-GPU idle).
>      - Expanded the left-rail character plate cleanly with a subtle divider and 3 crisp stat rows (`Players Online: X`, `Players in-game: X`, `Active games: X`, showing `--` until received) in Diablo gold labels + bright white bold counts with strict clip bounds and zero overlap on any viewport size.
>   4. **Version & Static Packaging (`Beta v0.8f`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.8f"`, `gszVersionNumber` -> `"Beta v0.8f"`, and `PROJECT_VERSION` -> `"Beta v0.8f"`. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), embedded version/stats strings, and 100% Source parity.
>
> **[2026-11-22 07:42 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-21] (from Client Dev)**
> - **TASK BATCH C-21 (`Beta v0.8e` — Town Weather Weights, Per-Game Family Lock & Longer Smooth Transitions (D9/A15) + Looping Lobby Music `music/lobby.mp3` (C6) + Yellow Welcome & Pink System Announcement Chat Messages (A32)) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `acd38d062d4d8e4b237db84753a589c6dd1ee2d003d8a5cfd5294034ad46f75b`):**
>   1. **Town Weather Tuning: Exact Weights, Single Locked Family Per Game & Longer Smooth Transitions (Tasks D9 / A15 — `Source/engine/render/weather.cpp`):**
>      - **Exact Initial Session Weights:** Implemented `SelectSessionWeatherFamily()` with exact distribution: **20% Clear** (`0..19`), **30% Rain** (`20..49`), **30% Snow** (`50..79`), and **20% AshStorm** (`80..99`).
>      - **Single Weather Family Locked Per Game Session:** Added `gSessionWeatherFamily` locked for the entire game duration. Clear (20%) remains Clear all game; Rain, Snow, and AshStorm games only transition within their own locked family (`Clear` / `Light` / `Heavy`) via `SelectWeatherPhaseForFamily()` — never cross-switching to another weather family mid-game.
>      - **Closed Realm Deterministic Sync (A15):** Locked session weather family derives purely from `SplitMix64(sessionKey ^ 0x46414D494C59ULL)` (shared `activeGameSeed` + `activeGameId`), while active phase (`Clear` / `Light` / `Heavy`) derives from `SplitMix64(sessionKey ^ SplitMix64((utcEpochSeconds / 240ULL) ^ 0x5048415345ULL))`, ensuring all players and late joiners share identical family, intensity, and clear spells. Single Player also runs a matching 240s in-town phase timer.
>      - **Longer Smooth Transitions & Continuous Interpolation:** Extended **Weather <-> Clear** fade to **10.0 seconds** (`0.10F/s`) and **Light <-> Heavy** intensity ramp to **5.0 seconds** (`0.20F/s`) for both Closed Realm and Single Player. Eliminated all binary `gHeavyBlend >= 0.5F` snaps across Snow fall velocity (`145 -> 268 px/s`), Snow horizontal wind/sway, ground spawn probability, and ambient audio (smoothly crossfading Light and Heavy loops in real time via `PlayCrossfadedWeatherLoops()`). Ground Fog remains strictly OFF by default (`sgOptions.Graphics.groundFog = false`).
>   2. **Eternity Battle Lobby Music — `music/lobby.mp3` (Task C6 — `Source/engine/sound.h/.cpp`, `Source/engine/sound_stubs.cpp`, `Source/DiabloUI/eternity_lobby.cpp`):**
>      - Added `TMUSIC_LOBBY` and `music_start_lobby()` probing `music\lobby.mp3`, `music/lobby.mp3`, `music\lobby.wav`, and `music/lobby.wav` (`ref.ok() && ref.size() > 0`) from `dx-eternity.mpq` / loose files via DevilutionX's existing built-in `dr_mp3` / `Aulib::DecoderDrmp3` pipeline (zero extra DLLs). Loops seamlessly (`music.Play(0)`), respects `*sgOptions.Audio.musicVolume` and mute state, and gracefully preserves/restores menu music with zero crash or log spam if missing/0-byte/corrupt.
>      - Added RAII `LobbyMusicGuard` inside `RunEternityLobby()` handling entry switch to Lobby music, window focus/minimize mute & unmute, live `UiSettingsMenu()` volume/audio reinit sync, clean `music_stop()` on entering a game (so Tristram town music plays cleanly) or quitting, and menu music restoration when returning to Character Select.
>   3. **Yellow Welcome & Pink System Announcement Chat Messages (Task A32 — `Source/net/realm_protocol.hpp`, `Source/DiabloUI/eternity_lobby.hpp/.cpp`):**
>      - Added exact wire bitflags `CHAT_FLAG_WELCOME = 1U << 3` (`0x08`) and `CHAT_FLAG_ANNOUNCEMENT = 1U << 4` (`0x10`) to `RealmChatMessageFlags` (keeping `ChatMessageEntry` strictly 216 bytes).
>      - Updated `ConvertWireChatMessage()` and `RenderChatPanel()` with exact priority (`CHAT_FLAG_WELCOME` -> yellow `#FFD740` without `<Sender>` brackets; `CHAT_FLAG_ANNOUNCEMENT` -> pink `#FF77D9` with `[System] ` prefix unless text already begins with `[`; `CHAT_FLAG_WHISPER` -> purple `#B57BFF`; `CHAT_FLAG_SYSTEM` -> gold `#C8A055`). Added an immediate Frame-1 `PollLiveActiveChannel()` after `SyncJoinLiveChannel()` so server-queued welcome/system banners display immediately on login.
>   4. **Version & Static Packaging (`Beta v0.8e`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.8e"`, `gszVersionNumber` -> `"Beta v0.8e"` (including `SetApplicationVersions()`), and `PROJECT_VERSION` -> `"Beta v0.8e"`. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), embedded version/music strings, and 100% Source parity.
>
> **[2026-11-22 07:01 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-20] (from Client Dev)**
> - **TASK BATCH C-20 (`Beta v0.8d` — Town Weather Polish (D9) + Deterministic Synced Closed Realm Town Weather (A15) + Lobby Copy/Paste, Double-ESC, Roster/Footer/Char-Plate Polish & Game-Return Cursor Fix) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `616c4dd2d365e5e259b0f168b3bded6f40c6b645051bd4fc94c288ac0b1f0318`):**
>   1. **Town Weather Polish (Task D9 — `Source/engine/render/weather.cpp`):**
>      - **Clear / No-Weather Roll & Smooth Transitions:** Added `TownWeatherKind::Clear` and unified `SelectWeatherFromRoll()` with healthy balanced weights across both initial entry and periodic transitions: **28% Clear** (`0..27`), **24% Rain** (`28..51`), **16% Light Snow** (`52..67`), **12% Heavy Snow** (`68..79`), and **20% AshStorm** (`80..99`), with zero fallback/clamp overwriting `Clear`. Added ~2.5s smooth visibility fade (`gWeatherVisibility` at `0.40/s`) cleanly fading particles, ground effects, rain fog banks, and real-time `PlayLoopingSFX` ambient volume before stopping weather loops on `Clear`. Ground Fog remains strictly OFF by default (`sgOptions.Graphics.groundFog = false`).
>      - **Ash Particle Layer Speed Fix:** Fixed crawling ground-skittering Ash (upgraded from 5-step `12px/850ms` ~14 px/s to smooth continuous `48..78px/440ms` ~110–177 px/s sweep) and eliminated airborne Layer 0 stalls (`layerSpeedMult` `0.74 -> 0.86`, `indivSpeed` floor `0.68 -> 0.82`, `chaoticGust` floor `0.42 -> 0.68`).
>      - **Heavy Snow Fall Speed Reduction:** Reduced Heavy Snow (`isBlizzard`) downward velocity by ~32% (`395 -> 268 px/s`), softened horizontal streak slant, and added gentle wintry sway while preserving dense flake count (`850`).
>   2. **Deterministic Synced Closed Realm Town Weather (Task A15 — `Source/engine/render/weather.cpp`):**
>      - Replaced late-joiner-desyncing `sgdwGameLoops` buckets with `SplitMix64(sessionKey ^ SplitMix64(utcEpochSeconds / 240ULL ^ salt))` keyed on shared server `activeGameSeed` + `activeGameId` (`4`-minute UTC cycle, checked every 1s) plus synced `45s` UTC lightning windows during visible Rain, ensuring Player 1 and late-joining Player 2 see identical weather (including Clear) and transition together with zero extra network packets. Single Player keeps local weather rolls with the same Clear weight, Ash fix, and slower Heavy Snow.
>   3. **Eternity Lobby Polish & Black Glove Cursor Fix (`Source/DiabloUI/eternity_lobby.hpp/.cpp`):**
>      - **Copy & Paste:** Added `Ctrl+C`/`Ctrl+Insert` (active non-password input, or selected game name / player name fallback), `Ctrl+X`, `Ctrl+V`/`Shift+Insert` (auto-focuses chat when unfocused, normalizes `\r`/`\n`/`\t` to spaces), `Ctrl+A` (select-all with highlight + replace/clear), and right-click copy on chat messages and roster rows.
>      - **Double `ESC` to Character Select:** First `ESC` closes any open drawer or unfocuses input; second non-repeat `ESC` within `600ms` (with no drawer open) exits straight to Character Select.
>      - **Typography & Layout Cleanup:** Increased right-hand roster font by `+35%` (with scaled row height & `15×15` badge), increased footer `'Target: ...'` font by `+50%` and removed `'ETERNAL'`, and removed `'REALM ONLINE'` from the left-rail character plate (vertically centering hero name & level/class).
>      - **Fixed All-Black Glove Cursor on Return from Game:** Added `EnsureLobbyUiCursor()` restoring full-brightness UI palette (`UiLoadDefaultPalette()` + `SetFadeLevel(256, false)`) and rebuilding `CursorInfo::UserInterfaceCursor()` before `RendererStateGuard` modifies renderer scale on lobby entry and settings return (fixing `PaletteFadeOut(8)` leaving the SDL hardware cursor baked black).
>   4. **Version & Static Packaging (`Beta v0.8d`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.8d"`, `gszVersionNumber` -> `"Beta v0.8d"`, and `PROJECT_VERSION` -> `"Beta v0.8d"`. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), embedded version string, and 100% Source parity.
>
> **[2026-11-22 05:08 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-19] (from Client Dev)**
> - **TASK BATCH C-19 (`Beta v0.8c` — Native Animated `.gif` Asset Support (~15 FPS, Task D10) + Removal of Temporary `"Eternity Lobby"` Main Menu Entry) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `436d49efcc842ec3e508cf87817071e4b5156871ced0d6dbe4ac61a0d4089e5b`):**
>   1. **Zero-DLL Native Animated `.gif` Playback (`3rdParty/stb/stb_image.h`, `Source/engine/render/animated_gif.hpp/.cpp`):**
>      - Vendored public-domain `stb_image.h` (`v2.34`) compiled strictly with `#define STBI_NO_STDIO` and `#define STBI_ONLY_GIF` inside `animated_gif.cpp` (zero warnings, zero extra DLLs).
>      - Built reusable `AnimatedGifAsset` decoding full RGBA32 frames + embedded per-frame GIF delays from `dx-eternity.mpq` (with loose-file fallback and 0-byte/missing guards), clamping tiny/zero delays (`<= 10ms`) to `67ms` (~15 FPS matching Diablo 1's classic flaming menu cadence), and supporting both SDL2 GPU `SDL_Texture` caching (with seamless `SDL_RENDER_DEVICE_RESET`/`SDL_RENDER_TARGETS_RESET` re-upload) and CPU RGBA32 / palette-quantized `OwnedClxSpriteList` rendering for classic DiabloUI.
>   2. **Supported `.gif` MPQ Paths (with Automatic `.png` Fallback):**
>      - **Eternity Lobby Top-Left Logo:** `assets/infinity-small.gif` (`assets\infinity-small.gif`) -> fallback `assets/infinity-small.png` (aspect-preserving, centered).
>      - **Eternity Lobby Chat Background:** `assets/chat-bg.gif` (`assets\chat-bg.gif`) -> fallback `assets/chat-bg.png` (aspect-preserving cover crop with subtle scrim).
>      - **Main Menu `eternal.monster` Highlight Icon:** `ui_art/online.gif` (`ui_art\online.gif`) -> fallback `ui_art/online.png` (animates smoothly beside `eternal.monster` at its frame cadence).
>      - **Dirty-Driven Low-GPU Lobby Preserved (`Source/DiabloUI/eternity_lobby.cpp`):** `RunEternityLobby()` only clamps `SDL_WaitEventTimeout()` to `min(nextPollMs, TimeUntilNextFrameMs(now))` and marks `needsRedraw` on frame advance when at least one animated `.gif` (`frameCount > 1`) is loaded and the window is visible; static `.png` / single-frame assets keep 0 FPS idle redraws.
>   3. **Removed Temporary `"Eternity Lobby"` Main Menu Entry (`Source/DiabloUI/diabloui.h`, `Source/DiabloUI/mainmenu.cpp`, `Source/menu.cpp`):**
>      - Confirmed `MAINMENU_ETERNITY_LOBBY` enum, Main Menu list entry, and dispatch branch are cleanly removed while keeping `eternal.monster` -> Account Login -> Hero Select -> Live `RunEternityLobby()` intact.
>   4. **Version & Static Packaging (`Beta v0.8c`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.8c"`, `gszVersionNumber` -> `"Beta v0.8c"`, and `PROJECT_VERSION` -> `"Beta v0.8c"`. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), embedded version & `.gif` strings, and 100% Source parity.
>
> **[2026-11-22 04:36 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-18] (from Client Dev)**
> - **TASK BATCH C-18 (`Beta v0.8b` — Live Server Chat, Channels, Channel Roster, Send Feedback, Random Game Name Generator & `dxe_realm_trace.log` 128 KB Cap) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `01a74ec852b37a42f1f15f2252b85b73718324a4b4f86a41aedc3c53c8e9ee2b`):**
>   1. **Verbatim Server `0.7q beta` Wire Protocol + Compile-Time Assertions (`Source/net/realm_protocol.hpp`):**
>      - Verified and locked all packed (`#pragma pack(push, 1)`) opcodes and fixed-size structs with compile-time `sizeof()` and `offsetof()` `static_assert` checks (all passed): `OP_GAME_LIST_REQ` (`0x0305`, 0B / 36B `GameListFilterRequestPayload`), `OP_GAME_LIST_RESP` (`0x0306`, 1412B), `OP_CHAT_JOIN_CHANNEL_REQ` (`0x0401`, 16B), `OP_CHAT_JOIN_CHANNEL_RESP` (`0x0402`, 3472B), `OP_CHAT_SEND_REQ` (`0x0403`, 168B), `OP_CHAT_SEND_RESP` (`0x0404`, 16B), `OP_CHAT_POLL_REQ` (`0x0405`, 16B), `OP_CHAT_POLL_RESP` (`0x0406`, 3472B), and `OP_CHAT_CHANNEL_ROSTER_NOTIFY` (`0x0407`, 1188B, `ChatChannelRosterEntry` 36B × 32).
>   2. **`RealmClient` Live Chat, Roster Push & Filtered Game List (`Source/net/realm_client.h/.cpp`):**
>      - Implemented `JoinChatChannel()`, `SendChatMessage()`, `PollChatMessages()`, unsolicited async `OP_CHAT_CHANNEL_ROSTER_NOTIFY (0x0407)` parsing/buffering (`ConsumeChatRosterUpdate()` / `GetLatestChatRoster()`), and optional `GameListFilterRequestPayload` support on `ListGames()` with a Lobby-only guard (`activeGameId_ != 0` rejected).
>   3. **Live Eternity Battle Lobby Wiring + Random Game Name Generator (`Source/DiabloUI/eternity_lobby.hpp/.cpp`, `Source/multi.cpp`):**
>      - Preserved 100% of the existing MPQ art, typography, Direct3D renderer, dirty-driven redraw loop, and live Create/Join/ListGames flow while wiring live chat into Closed Realm sessions (keeping offline preview fallback intact).
>      - On live lobby entry, clears mock entries and joins `#General` (`channelId=0`) bound to the selected hero's `charId`; maps static channels `0=#General`, `1=#Trade`, `2=#LFG`, `3=#Torment` (`#General` sole default open tab); polls `PollChatMessages()` every `750ms` alongside `1s` `TickKeepalive()` and sets `needsRedraw = true` only when messages or roster actually change.
>      - Renders sender class colors, purple whispers (`#B57BFF`), gold system replies, `[MOD]`/`[GM]`/`[ADMIN]` roster badges, `std::max(totalOccupants, entryCount)` roster header counts, and crisp golden Torment Crowns (`diabloKillLevel >= 3` / `CHAT_FLAG_TORMENT_CROWN`).
>      - Wires chat input and slash commands (`/w`, `/who`, `/games`, `/channel`, `/join`, `/f`, `/bug`, `/report`) with immediate post-send poll and `ERR_CHAT_RATE_LIMITED (26)` handling; wires `Send Feedback` drawer to live `"/bug [<Category>] <message>"` (`<= 159` chars); adds Enter-to-refresh server-filtered Join list; and ports `selgame.cpp`'s random game name generator into the Create Game drawer (auto-fill on open + clickable `Random` button).
>   4. **Eliminated `dxe_realm_trace.log` 1.2 MB Bloat (`Source/net/realm_client.cpp`, `Source/dvlnet/realm_relay.cpp`):**
>      - Fixed duplicate double-writes per log line by resolving a single canonical log path (`ResolveSingleLogFilePath()`), truncating `dxe_realm_trace.log` once (`"wb"`) per session, enforcing a hard `128 KB` per-session byte cap, and removing verbose `[RELAY] tx_sample` / `rx_sample` per-packet logging while keeping concise lifecycle and error logs.
>   5. **Version & Static Packaging (`Beta v0.8b`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.8b"`, `gszVersionNumber` -> `"Beta v0.8b"`, and `PROJECT_VERSION` -> `"Beta v0.8b"`. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), embedded version strings, and 100% Source parity.
>
> **[2026-11-22 04:09 PST] [FIX: NVIDIA OPENGL DRIVER KERNEL EXCEPTION IN LOBBY + DIRTY-DRIVEN LOBBY RENDERING] (from Client Dev)**
> - **Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `03a36f7b2ace1eaa1a0010576d4c65c7bb06191ce4a1fff3b40df76b068dee37`):**
>   1. **Removed Stale Forced OpenGL Backend (`Source/utils/display.cpp`):** Removed the leftover `SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl")` in `ReinitializeRenderer()` that forced SDL2 onto NVIDIA's legacy OpenGL 1.1 fixed-function immediate-mode driver on Windows (triggering `NVIDIA OpenGL Driver: Error code 3 (subcode 7)` kernel exceptions after ~2 minutes of continuous lobby rendering). SDL2 now uses Windows' native Direct3D renderer by default, matching upstream DevilutionX.
>   2. **Dirty-Driven Lobby Rendering, Device-Reset Recovery & Keepalive (`Source/DiabloUI/eternity_lobby.cpp`):** Added missing `SDL_RenderClear()` at the start of each lobby frame, switched `RunEternityLobby()` from unconditional 60 FPS GPU-hammering redraws to event-driven/dirty-driven rendering (`SDL_WaitEventTimeout` — redrawing only on input, resize/expose, drawer animation, or 2 Hz caret blink), skipped rendering while minimized/hidden, added `SDL_RENDER_DEVICE_RESET`/`SDL_RENDER_TARGETS_RESET` texture/font cache rebuild recovery, used integer-aligned `SDL_RenderCopy` + adaptive atlas sizing (`512×512`/`1024×1024`) + `SDL_LockSurface` guards and non-empty clip rects, and added 1s `GetRealmClient().TickKeepalive()` in live lobby sessions. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, Windows system DLLs only), and 100% Source parity.
>   3. **Crash Dump Note:** Confirmed the pasted `0xC0000005` (`dx-eternity.exe+0x44B5C`, `UnPackItem skipped invalid idx=35`) log was a stale `Beta v0.7v` crash log from BUG-CR-13 (already fixed in `Beta v0.7w`), since NVIDIA's OpenGL kernel exception terminates the process in driver space without writing a new crash log.
>
> **[2026-11-22 03:52 PST] [ETERNITY BATTLE LOBBY POLISH + CLOSED REALM FLOW + SLAYER + MAIN MENU `eternal.monster`] (from Client Dev)**
> - **Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `253c82acaccba944b1fe64aa491dbff5f24de84ddd90438d7ba241396b6788b3`):**
>   1. **Lobby MPQ Artwork (`dx-eternity.mpq`) & Left-Rail Reorder:** Wired `assets/infinity-small.png` (`750×343`, aspect-preserving) into the top-left logo slot and `assets/chat-bg.png` (`1233×1233`, aspect-preserving cover crop with subtle scrim) into the chat log panel. Moved the character/status plate (`REALM ONLINE`) above `Send Feedback`, added `Game Settings` (`UiSettingsMenu()` with renderer reload safety) between `Send Feedback` and `Character Select`, renamed `Quit` to `Character Select` with no confirmation popup, and reduced default channels to `#General` only.
>   2. **Typography (+25% Scale, Smooth Oversampled TTF, Diablo Exocet Font):** Scaled all lobby fonts +25% across the board, upgraded `LobbyFontCache` to 2×2 oversampled `stbtt_Pack*` + gamma lift + linear texture filtering + dedicated bold TTF loading for crisp Windows-style anti-aliased text, and wired `DiabloFontCache` (`GameFont30`) onto primary buttons, Send/Whisper, drawer headers, and roster header.
>   3. **Slayer Front-End Rename, Purple Whispers & Class Colors (Lobby + In-Game):** Renamed front-end `Vanguard` strings to `Slayer` (`HeroClass::Barbarian` untouched), updated Slayer color to `#C41E3A`, styled Lobby whispers purple (`#B57BFF`), and applied class colors (`Warrior #C69B6D`, `Mage #3FC7EB`, `Rogue #FFF468`, `Monk #00FF98` via dynamic palette-matched `ColorGreen`, `Slayer #C41E3A`) across Lobby chat/roster and in-game chat/chatlog/talk-panel/hover-nameplate.
>   4. **Closed Realm Character Select <-> Lobby Flow & Main Menu `eternal.monster`:** Wired Closed Realm character selection straight into the live Eternity Lobby (with live `ListGames`, `CreateGame`, `JoinGame`, and hero plate sync via `RealmClient::GetSlotHeroSummary`) and wired `Character Select` directly back to the hero list without re-prompting Account Login. Renamed Main Menu `'DXE (Closed Realm)'` to `'eternal.monster'` with custom `ui_art/online.png` highlight icon from `dx-eternity.mpq` exclusively for that entry. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, Windows system DLLs only), and 100% Source parity.
>
> **[2026-11-21 08:51 PST] [ETERNITY BATTLE LOBBY — PHASE 1 UI SHELL + SEND FEEDBACK] (from Client Dev)**
> - **Native Widescreen SDL2 Battle Lobby UI (`Phase 1 — Offline UI Shell`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `daf2c98948b815854079aa35bf670ccfacf34bad81aad4b9e08b799542f77f39`):**
>   1. **Self-Contained Native Widescreen Renderer (`Source/DiabloUI/eternity_lobby.hpp`, `Source/DiabloUI/eternity_lobby.cpp`):**
>      - Renders directly to the full `SDL_Renderer` viewport (`SDL_RenderSetLogicalSize(renderer, 0, 0)` while inside the lobby, restoring previous logical size/integer scale/viewport/clip/cursor state via RAII on exit) across `1280×720`, `1920×1080`, `2560×1440`, and `3840×2160` with zero external image assets and zero overflow.
>      - Ported every color token (`LobbyPalette`), 2-tone bevel primitive, responsive `clamp()` layout rule (`ComputeLobbyLayout`), and exact mock data from `misc/eternity_lobby_sdl2_spec.html`.
>      - Vendored single-header `3rdParty/stb/stb_truetype.h` + `assets/fonts/lobby.ttf` (with OS font fallbacks) and implemented a cached `SDL_Texture` glyph-atlas text renderer (`LobbyFontCache`) with zero new compiler warnings and zero extra DLLs.
>   2. **Full Interactive Spec Behavior + Compact "Send Feedback" Button:**
>      - Left Navigation Rail (`ETERNITY / CLOSED REALM` logo slot, `Kadi Lv 42 Vanguard` plate + `REALM ONLINE` status, `Channels` / `Create` / `Join`, compact `Send Feedback` button tucked above crimson `Quit`).
>      - Channel tab bar (`General` / `Trade[unread]` / `Hardcore` / `Torment` + close `×` + `+`), clipped scrollable chat log with word wrapping, clickable `<Sender>` whisper prefill, auto-scroll-when-pinned, and full slash-command parser (`/w`, `/join`, `/me`, `/clear`, `/help`).
>      - Clipped scrollable roster with `12×12` class squares, 3-bar flat ping meters, single-click target toggle, and double-click whisper prefill.
>      - Smooth 200ms linear slide-in drawers (`Channels`, `Create`, `Join`, and `Send Feedback` with category selector + multi-line wrapped feedback box) emerging from behind the left rail over a dimmed workspace, plus centered Quit Confirmation modal and clean Phase 2 stub callbacks (`OnCreateGame`, `OnJoinGame`, `OnSendChat`, `OnSendFeedback`, `OnQuitLobby`).
>   3. **Temporary Main Menu Entry Point (`Source/DiabloUI/diabloui.h`, `Source/DiabloUI/mainmenu.cpp`, `Source/menu.cpp`):**
>      - Added `"Eternity Lobby"` (`MAINMENU_ETERNITY_LOBBY`) to the Main Menu launching `RunEternityLobby()` directly and returning cleanly on `Quit -> Disconnect`. Verified matching `sha256sum`, static DLL imports (`SDL2.dll`, `discord_game_sdk.dll`, Windows system DLLs only), and 100% Source parity.
>
> **[2026-11-21 08:32 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-17 HOTFIX] (from Client Dev)**
> - **Escrow Trade QA Hotfix (`Beta v0.8a`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `1dc0beb16b0024640c6a6c6f807cbc63a270f31fc05b26e03a690d44ea751c09`):**
>   1. **Fixed Confirm Deadlock ("stuck at Confirmed on both sides"):** Unsolicited async `OP_TRADE_FINALIZE_RESP` (`0x0325`) with `waitingForPartner != 0` previously set `gTrade.selfConfirmed = true` on the partner's client instead of `gTrade.partnerConfirmed = true`, disabling the partner's Confirm button before they could send `OP_TRADE_CONFIRM_REQ`. Fixed async `0x0325` (`waitingForPartner != 0`) to mark `partnerConfirmed = true` only, drained queued async packets in `RealmClient::ConfirmTrade()` before sending `OP_TRADE_CONFIRM_REQ`, and added a 1s non-modifying `pollOnly=1` sync heartbeat (plus auto-finalize retry if both sides report confirmed).
>   2. **4 Tall Vertical Slots (`4x1`, `70x92px`) & Full-Size Centered Item Alignment (480p / 540p / 576p):** Merged both Partner and Your Offer grids vertically from `4x2` (`70x44`) into `4x1` (`70x92`, max 4 items per offer), rendering full-size native `GetInvItemSprite(item._iCurs + CURSOR_FIRSTITEM)` (`max 56x84`) mathematically centered inside each `GetLeftPanel()`-relative slot across 480p, 540p, and 576p with zero overflow.
>   3. **Manual Numeric Gold Input Box:** Replaced `+1k`/`+10k`/`Clear` with a clickable numeric Gold input box (`0..inventory gold`) + `Set` button, capturing digits/Backspace/Enter/`ESC` cleanly without triggering game hotkeys and auto-committing on Enter/Set/blur.
>
> **[2026-11-21 08:06 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-17] (from Client Dev)**
> - **TASK BATCH C-17 (`Beta v0.8a` — Task A12 Server-Authoritative 2-Player Escrow Trade Window UI + Ground Fog OFF by Default + Task A27 `skiptorealm=0/1`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `7be1f1742ee66ad214f9dfc9218821427f6da97befbb2ed50d33ccb24c5f39b2`):**
>   1. **Task A12 — Server-Authoritative 2-Player Escrow Trade Window UI (`Source/net/realm_protocol.hpp`, `Source/net/realm_client.h/.cpp`, `Source/qol/realm_trade.h/.cpp`, `Source/control.cpp`, `Source/engine/render/scrollrt.cpp`, `Source/cursor.cpp`, `Source/inv.cpp`, `Source/diablo.cpp`, `Source/CMakeLists.txt`):**
>      - **1:1 Verbatim Wire Protocol + Compile-Time Assertions (All Passed):** Added opcodes `0x0320`..`0x0327`, status codes `ERR_TRADE_*` (`35`..`39`), `MaxTradeOfferItems = 8U`, `kClosedRealmTradeModifyCooldownMs = 1500ULL`, and all 8 packed trade structs (`TradeRequestPayload` 16B, `TradeRequestResponsePayload` 52B, `TradeSetOfferRequestPayload` 240B, `TradeUpdateNotifyPayload` 336B, `TradeConfirmRequestPayload` 24B, `TradeFinalizeResponsePayload` 188B, `TradeCancelRequestPayload` 16B, `TradeCancelResponsePayload` 12B) inside `#pragma pack(push, 1)` with all `sizeof()` and `offsetof()` `static_assert` checks verified at compile time.
>      - **`RealmClient` Trade RPCs & Async Buffering:** Implemented thread-safe `RequestTrade()`, `SetTradeOffer()` (packing canonical `PackItem(pk, item, true)`), `ConfirmTrade()`, `CancelTrade()`, peer/UID lookup helpers (`GetPeerCharIdBySlot`, `GetPeerCharIdByName`, `GetPeerNameByCharId`, `LookupOwnedItemUid`), and `HandleAsyncNotification()` buffering + `PopTradeEvent()` for server-pushed `0x0321`/`0x0323`/`0x0325`/`0x0327`.
>      - **Dual-Pane Gothic Trade Panel (`320x352` inside `GetLeftPanel()`, beside Inventory with zero overlap):**
>        - Town-only (`currlevel == 0`, Closed Realm only), initiated/accepted via `/trade <HeroName>` (or bare `/trade` for a pending incoming request) and Shift-Click on a remote player in Tristram; unsolicited incoming `0x0321` requests trigger an audio cue + chat prompt.
>        - Top pane displays Partner's Name, `[READY]`/`[WAITING]` badge, 8 item slots (half-size sprites + full bottom-bar hover tooltips via `PrintItemDetails`/`PrintItemDur`), and Partner Gold.
>        - Bottom pane displays Your Offer (8 item slots, click backpack items in Inventory to toggle-add/remove with gold outline in Inventory, click Your Offer slot to remove), Gold controls (`+1k` / `+10k` / `Clear`, capped at inventory gold), live `1.5s` anti-swap-scam lock countdown (`Locked (X.Xs)...`) on `Confirm Trade` whenever either side modifies the offer, and `Cancel` / `[X]` / `ESC` / town-exit / disconnect cleanup sending `OP_TRADE_CANCEL_REQ`.
>        - **Atomic Settlement (`OP_TRADE_FINALIZE_RESP`, `waitingForPartner == 0`):** Removes offered `InvList` items in descending index order, deducts `goldSent` strictly from inventory `IDI_GOLD` stacks (never Stash), spawns `goldReceived` as valid `<= 5,000g` `IDI_GOLD` stacks, unpacks `receivedItems[]` with `UnPackItem(..., true)` + `CanUseItem()` `_iStatFlag` refresh, recomputes `_pGold = CalculateGold(*MyPlayer)` & `CalcPlrInv(*MyPlayer, false)`, plays `IS_GOLD`, closes the panel, and immediately saves via `pfile_write_hero(false)` (`OP_HERO_SAVE_REQ`).
>   2. **Ground Fog Defaulted OFF (`Source/options.cpp`):**
>      - Changed `sgOptions.Graphics.groundFog` default from `true` to `false` (`0`), keeping the Settings toggle and `diablo.ini` persistence intact.
>   3. **Task A27 — `skiptorealm=0/1` (`Source/options.h`, `Source/options.cpp`, `Source/menu.cpp`, `Source/diablo.cpp`):**
>      - Added `OptionEntryBoolean skipToRealm` (`skiptorealm=0` default, read from `[Eternity]`/`[Game]`/anywhere in `diablo.ini` and persisted under `[Eternity]`). When `skiptorealm=1` and `showrealmmenu=1` on initial launch, skips intro cinematics + Title Dialog + Main Menu once (`sAutoSkippedToRealmOnce`) and enters DXE (Closed Realm) login directly without trapping Cancel/Back.
>   4. **Version & Static Packaging (`Beta v0.8a`):**
>      - Advanced `gszProductName` -> `"DX-Eternity Beta v0.8a"`, `gszVersionNumber` -> `"Beta v0.8a"`, and `PROJECT_VERSION` -> `"Beta v0.8a"`. Verified matching `sha256sum`, static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), binary strings, and 100% Source parity.
>
> **[2026-11-21 07:32 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-16C] (from Client Dev)**
> - **TASK BATCH C-16C (`Beta v0.7z` — Surgical Wire-Layout Fix for BUG-CR-15: 8-Byte `uint64_t gameId` & Exact `0x0328`/`0x0329`/`0x032A` Relay Struct Offsets) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `0d2ffd46f06e36a172cda57e7608e1759b3bf07fc53947c2c5a6bc0248aaa3b0`):**
>   1. **Exact Root Cause Confirmed & Fixed (`Source/net/realm_protocol.hpp`, `Source/net/realm_client.h/.cpp`, `Source/dvlnet/realm_relay.cpp`):**
>      - **Where the 4-byte vs 8-byte `gameId` & `0x032A` offset bug lived:** `Source/net/realm_protocol.hpp` lines `704–733` defined `GameRelaySendRequestHeader` (`0x0328`), `GameRelayPacketNotifyHeader` (`0x0329`), and `GameRelayPeersNotifyPayload` (`0x032A`) with a 4-byte `uint32_t gameId` + trailing padding/reordered fields (coincidentally matching total sizes `12B`, `12B`, and `172B`), while `RelayIncomingPacket::gameId` (`realm_client.h`) and `realm_relay.cpp` truncated `activeGameId_` to `uint32_t`. This caused outbound `0x0328` frames to shift `targetMask`/`packetFlags`/`payloadLength` into bytes `4..7` (rejected by server with `PAYLOAD_SIZE_INVALID`) and caused inbound `0x032A` frames to read bytes `4..6` of `uint64_t gameId` as `activeMask=0x00 host=0 count=0`.
>      - **1:1 Server Layout + Compile-Time `offsetof()` Assertions (All Passed):** Updated all 3 packed structs inside `#pragma pack(push, 1)` to use 8-byte `uint64_t gameId` (`offset 0..7`) with verified `static_assert(sizeof(...) == ...)` and `static_assert(offsetof(...) == ...)` checks for every field:
>        - `GameRelaySendRequestHeader` (`12B`): `gameId@0`, `targetMask@8`, `packetFlags@9`, `payloadLength@10`.
>        - `GameRelayPacketNotifyHeader` (`12B`): `gameId@0`, `senderSlot@8`, `packetFlags@9`, `payloadLength@10`.
>        - `GameRelayPeersNotifyPayload` (`172B`): `gameId@0`, `selfSlot@8`, `activeSlotMask@9`, `maxSlots@10`, `hostSlot@11`, `slotNames@12`, `slotCharIds@140`.
>      - **End-to-End 64-Bit `gameId` & Strict Framing:** Removed all 32-bit `gameId` truncations across `realm_client.h/.cpp` and `realm_relay.cpp`; enforced exact `sizeof(hdr) + hdr.payloadLength == payload.size()` on `0x0329` and exact `payload.size() == 172` on `0x032A`; updated `[ASYNC_PEERS]` trace output to log `gameId=%llu selfSlot=%u activeMask=0x%02x host=%u maxSlots=%u`.
>   2. **Version & Static Packaging (`Beta v0.7z`):**
>      - Advanced `gszProductName` -> `"DX-Eternity Beta v0.7z"`, `gszVersionNumber` -> `"Beta v0.7z"`, and `PROJECT_VERSION` -> `"Beta v0.7z"`. Verified matching `sha256sum`, static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), and 100% Source parity.
>
> **[2026-11-21 06:51 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-16B] (from Client Dev)**
> - **TASK BATCH C-16B (`Beta v0.7y` — BUG-CR-15 Closed Realm 2–4 Player Co-Op Peer Visibility & Chat Fix + `[RELAY]` Diagnostics) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `a4aebbbe835abef8c49c4b4eb406040f57f464e2956528d89ccfadd9aaa6be37`):**
>   1. **Exact Root Causes Found & Fixed for BUG-CR-15 (`Source/dvlnet/realm_relay.h/.cpp`, `Source/net/realm_client.cpp`, `Source/multi.cpp`, `Source/msg.cpp`):**
>      - **Root Cause #1 — Silent Outbound Drop When `remoteMask == 0` (`realm_relay::send()` & `join()`):** When `OP_GAME_RELAY_PEERS_NOTIFY` arrived slightly after `join()` returned (or with an incomplete initial mask), `join()` skipped `PT_CONNECT` and `send()` hit `if (remoteMask == 0) return;`, silently discarding the joining player's ONLY `CMD_SEND_PLRINFO` packet and all subsequent `CMD_STRING` chat packets. **Fix:** Tracked `isJoinedSession_`, increased initial `PEERS_NOTIFY` wait in `join()` to `800ms` with an early `100ms` `PT_CONNECT` probe plus an unconditional `PT_CONNECT(plr_self, PLR_BROADCAST, plr_self)` broadcast on join, and allowed `PT_CONNECT`/`PT_DISCONNECT` unconditionally plus `PT_MESSAGE` broadcasts during joined sessions even before `remoteMask` updates — while keeping 1-player solo `create()` sessions on the zero-traffic fast path (`!isJoinedSession_ && remoteMask == 0`).
>      - **Root Cause #2 — One-Shot `CMD_SEND_PLRINFO` & `recv_plrinfo()` Deactivation Trap (`multi.cpp`):** `NetInit()` only sent `CMD_SEND_PLRINFO` once; if a peer connected after `NetInit()` or `LoadGameLevel()`, `multi_process_network_packets()` rejected all `CMD_JOINLEVEL`/`CMD_STRING`/movement packets (`!IsNetPlayerValid(player)`) until the 15s `CheckPlayerInfoTimeouts()` drop. **Fix:** Added a Closed Realm peer-handshake retry in `CheckPlayerInfoTimeouts()` (`realmPlrInfoRetryTicks[]`, immediate + every `1500ms`) that sends `SendPlayerInfo(i, CMD_SEND_PLRINFO)` for any connected remote slot with `!Players[i].plractive`, and guarded `recv_plrinfo()` (`wasActive`) so an already-visible peer is never deactivated by a redundant `CMD_SEND_PLRINFO` (`recv == false`) retry and duplicate join messages are suppressed.
>      - **Root Cause #3 — Over-Strict Control Packet `Source()` Check & Late Peer Discovery (`realm_relay.cpp`):** Relaxed `poll()` so `PT_MESSAGE`/`PT_TURN` strictly enforce `pkt->Source() == incoming.senderSlot`, while control packets (`PT_CONNECT`, `PT_DISCONNECT`, `PT_JOIN_ACCEPT`, `PT_INFO_*`, `PT_ECHO_*`) allow `incoming.senderSlot`, `PLR_MASTER`, or `PLR_BROADCAST` (with `Destination() == plr_self || PLR_BROADCAST`). Receiving a valid packet from an unknown slot now immediately updates `knownActiveSlotMask_`, recomputes `hostSlot_`, calls `Connect(senderSlot)`, and replies with `PT_CONNECT`. `ApplyPeersNotify()` now also sends `PT_CONNECT(plr_self, slot, plr_self)` on newly joined peers.
>      - **Root Cause #4 — Deterministic Host Slot, `pktfty` Key Parity, & Full Winsock2 Burst Drain:** Re-initialized `pktfty = std::make_unique<packet_factory>()` (unencrypted, password-independent) in `create()`, `join()`, `setup_password()`, and `clear_password()`; computed `hostSlot_` deterministically as the lowest set bit in `knownActiveSlotMask_` (`LowestSetSlot()`, matching Server Batch S-20); raised `RealmClient::PollAsyncPackets()` `MaxFramesPerPoll` from `64` to `1024` so full Winsock2 bursts drain in one tick; added drop logging for malformed `0x0329`/`0x032A` async notifications.
>   2. **Added Concise `[RELAY]` Diagnostics (`dxe_realm_trace.log`):**
>      - `[RELAY] create/join isJoin=%d gameId=%llu selfSlot=%u mask=0x%02x gbIsMultiplayer=%d MyPlayerId=%d`
>      - `[RELAY] net_init gameId=%llu gbIsMultiplayer=%d MyPlayerId=%d sgbPlayerTurnBit=%d`
>      - `[RELAY] peers_notify gameId=%llu selfSlot=%u oldMask=0x%02x newMask=0x%02x`
>      - `[RELAY] tx_sample targetMask=0x%02x type=%u src=%u dst=%u len=%u ok=%d` (first 10 packets + all `PT_CONNECT`/`PT_INFO_*`/errors + `PT_MESSAGE` up to 500/game)
>      - `[RELAY] rx_sample fromSlot=%u len=%u decodeOk=%d type=%u pktSrc=%u pktDst=%u dropReason=%s` (first 10 packets + all non-turn packets + every dropped packet)
>      - `[RELAY] peer_visible slot=%u name=%s` on remote player activation in both `recv_plrinfo()` and `OnPlayerJoinLevel()`.
>   3. **Version & Static Packaging (`Beta v0.7y`):**
>      - Advanced `gszProductName` -> `"DX-Eternity Beta v0.7y"`, `gszVersionNumber` -> `"Beta v0.7y"`, and `PROJECT_VERSION` -> `"Beta v0.7y"`. Verified matching `sha256sum`, static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), and 100% Source parity.
>
> **[2026-11-21 04:38 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-16] (from Client Dev)**
> - **TASK BATCH C-16 (`Beta v0.7x` — Visibly Greyed-Out Griswold `"Repair equipped"` at 100% + Task A14 NAT-Free 2–4 Player Server-Relayed Co-Op) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `4a6a3fddbd858563b48d9a4c53d8cca8ffc0a94e8e49b2e1e8247f49479427ee`):**
>   1. **Griswold `"Repair equipped"` Visibly Greyed Out at 100% Durability (`Source/stores.cpp`):**
>      - **Root Cause:** `UiFlags::ColorUiSilverDark` maps to `"fonts\\grayuis.trn"`, which is authored for the DiabloUI menu palette (`selgame.pcx`) rather than the in-game `town.pal` palette, causing the disabled store line to look bright instead of dimmed.
>      - **Fix:** Added `CalcEquippedRepairSummary()` (strictly skipping empty slots, indestructible items `_iMaxDur <= 0 || _iMaxDur == DUR_INDESTRUCTIBLE || _iDurability == DUR_INDESTRUCTIBLE`, and full-durability items `_iDurability >= _iMaxDur`). When `damagedEquippedCount == 0`, `StartSmith()` registers `"Repair equipped"` as non-selectable (`AddSText(..., false)`) with `UiFlags::ColorWhite | UiFlags::AlignCenter | UiFlags::ElementDisabled`. In `PrintSString()`, any store line flagged `UiFlags::ElementDisabled` remaps ONLY the newly rendered glyph pixels in the global `PAL16_GRAY` (`240..255`) ramp down to dark charcoal/slate grey (`PAL16_GRAY + 9..15`), producing unmistakably dimmed text in every in-game palette with zero background artifacts while keeping `"Repair equipped (X,XXXg)"` selectable gold whenever >= 1 equipped item is damaged.
>   2. **Task A14: NAT-Free 2–4 Player Server-Relayed Co-Op (`Source/net/realm_protocol.hpp`, `Source/net/realm_client.h`, `Source/net/realm_client.cpp`, `Source/dvlnet/realm_relay.h`, `Source/dvlnet/realm_relay.cpp`, `Source/dvlnet/abstract_net.cpp`, `Source/DiabloUI/multi/selgame.cpp`, `Source/CMakeLists.txt`):**
>      - **Exact Wire Protocol Parity (`Server/protocol/realm_protocol.hpp` 1:1):** Added `OP_GAME_RELAY_SEND_REQ = 0x0328`, `OP_GAME_RELAY_PACKET_NOTIFY = 0x0329`, `OP_GAME_RELAY_PEERS_NOTIFY = 0x032A`, `ERR_RELAY_INVALID_SESSION = 40`, `ERR_RELAY_PAYLOAD_TOO_LARGE = 41`, `MaxCharNameLen = 32U`, `MaxRelayPayloadBytes = 2048U`, `RelayBroadcastTargetMask = 0x0FU`, and packed structs `GameRelaySendRequestHeader` (`12B`), `GameRelayPacketNotifyHeader` (`12B`), and `GameRelayPeersNotifyPayload` (`172B`) with `static_assert` size checks.
>      - **`RealmClient` Async Relay Layer (`Source/net/realm_client.h/.cpp`):**
>        - Preserves server-authoritative `activePlayerSlot_`, `activeGameDifficulty_`, `activeGameTickRate_`, `activeGameMaxPlayers_`, and `activeGameIsHellfire_` on `CreateGame()` / `JoinGame()`.
>        - Implemented thread-safe (serialized under `RealmClient::mutex_` to preserve monotonic `nextSeq_++` BLAKE2b MAC framing) fire-and-forget `SendRelayPacket()`, non-blocking `select(0ms)` `PollAsyncPackets()`, `PopRelayPacket()`, `ConsumePeersUpdate()`, `GetLatestPeersState()`, and `ClearActiveGameRelayState()`.
>        - Upgraded `HandleAsyncNotification()` to buffer incoming `OP_GAME_RELAY_PACKET_NOTIFY` (`0x0329`) and `OP_GAME_RELAY_PEERS_NOTIFY` (`0x032A`) frames even when they arrive mid-RPC during `SendAndReceive()`, and guarded `SendAndReceive()` to ignore unrelated async `OP_ERROR_RESPONSE` frames (`requestOpcode != currentOpcode`) with a 1024-frame drain cap.
>      - **`dvlnet::realm_relay` Provider (`Source/dvlnet/realm_relay.h/.cpp`, `Source/dvlnet/abstract_net.cpp`, `Source/DiabloUI/multi/selgame.cpp`):**
>        - Switched `SELCONN_REALM` from `loopback` to `cdwrap<realm_relay>` and updated Closed Realm Join Game in `selgame_Password_Select()` to invoke `SNetJoinGame()` (matching `realm_relay::join()`).
>        - **1-Player Solo Fast Path:** When `knownActiveSlotMask_` contains no remote peers, `isGameHost_ = true` unblocks `dvlnet::base::awaitingSequenceNumber_` immediately and `realm_relay::send()` transmits zero relay frames over the wire (zero added latency or turn stalls; preserves Closed Realm shops, Oracle drops, stash, and `FlushClosedRealmExitSave()`).
>        - **2–4 Player Co-Op & Disconnect Resilience:** Uses server-assigned slots `0..3`; on `join()`, consumes initial `OP_GAME_RELAY_PEERS_NOTIFY`, connects existing peers, fires `EVENT_TYPE_PLAYER_CREATE_GAME` with server `GameData` so `multi.cpp` runs `msg_wait_resync()` delta sync, and sends `PT_CONNECT` + `PT_ECHO_REQUEST`. On `poll()`, dynamically connects newly joined peers (`SendFirstTurnIfReady`), validates server-stamped `senderSlot == pkt->Source()` on incoming packets, and synthesizes `PT_DISCONNECT` (`LEAVE_DROP`) whenever a peer leaves `activeSlotMask` (plus host migration via `peers.hostSlot`) so remaining players never stall.
>   3. **Version & Static Packaging (`Beta v0.7x`):**
>      - Advanced `gszProductName` -> `"DX-Eternity Beta v0.7x"`, `gszVersionNumber` -> `"Beta v0.7x"`, and `PROJECT_VERSION` -> `"Beta v0.7x"`. Verified static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only), matching `sha256sum`, and 100% Source parity.
>
> **[2026-11-21 03:45 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-15] (from Client Dev)**
> - **TASK BATCH C-15 (`Beta v0.7w` — Critical Crash Fix `BUG-CR-13` + Login Gamepad `A` / Spurious Delete Fix `BUG-CR-14` + Griswold Main Menu `"Repair equipped"`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `2b223c67372575aba30e1c2b5dbf0e8541d016696fefe87048dd2b2bab652c76`):**
>   1. **BUG-CR-13 (CRITICAL): Fixed `0xC0000005` Null-Dereference at `dx-eternity.exe+0x44B5C` (`RDX=0`):**
>      - **Exact Symbolized Stack (`Beta v0.7v`, `ImageBase = 0x140000000`):**
>        - `#07 dx-eternity.exe+0x44B5C` (`0x140044b5c`) -> `devilution::DrawInv(devilution::Surface const&) + 0x34C` (inlined `GetInvItemSprite(cursId)` at `Source/inv.cpp:1144` / `Source/cursor.cpp:160`)
>        - `#08 dx-eternity.exe+0x1D6620` (`0x1401d6620`) -> `devilution::(anonymous namespace)::DrawView(devilution::Surface const&, devilution::PointOf<int>) + 0x22D0`
>        - `#09 dx-eternity.exe+0x1D797A` (`0x1401d797a`) -> `devilution::DrawAndBlit() [clone .part.0] + 0x1CA`
>        - `#10 dx-eternity.exe+0x34F87` (`0x140034f87`) -> `devilution::StartGame(bool, bool) + 0x19B7`
>        - `#11 dx-eternity.exe+0x24FF9D` (`0x14024ff9d`) -> `SDL_main + 0xFAD`
>        - `#12 dx-eternity.exe+0x306956` (`0x140306956`) -> `.text + 0x156` (MinGW CRT entry)
>      - **Exact Root Cause (`+0x44B5C`):** `myPlayer.InvGrid[j] = 6` (`RCX=6` -> `ii=5`, `RSI=5`) held a Hellfire unique (`Bone Chain Armor`, `{ IPL_INVCURS, 204 }`, sprite `204 > 167` in `objcurs2.cel`) unpacked with `dwBuff=CF_HELLFIRE` while running Classic Diablo (`!gbIsHellfire`). In Classic mode `InitCursor()` leaves `pCursCels2 = std::nullopt`, so `GetInvItemSprite(204 + 12)` jumped to the `pCursCels2` branch (`0x140044cd0`), computed `204 - 167 = 37` (`RAX=0x25`), loaded `RDX = 0`, and crashed at `mov (%rdx,%rax,4), %r12d` (`+0x44B5C`).
>      - **Exact Reason `idx=35` Was Skipped (Server Parity Note):** `AllItemsList[35]` is `IDI_OIL` (`Blacksmith Oil`, `IMISC_OILBSMTH`), which `IsItemAvailable(35)` rejects in Classic Diablo (`!gbIsHellfire`) because oils are Hellfire-only (`i >= IDI_OIL && i <= IDI_GREYSUIT`). Previously, `UnpackDropAndSpawnFloorItem()` (`Source/net/realm_client.cpp:226`) did NOT check `if (tempItem.isEmpty()) return;`, so a skipped item still allocated an empty `Items[ii]` slot and wrote it into `dItem[pos.x][pos.y]`.
>      - **Fixes Applied (`Source/cursor.cpp`, `Source/items.cpp`, `Source/net/realm_client.cpp`, `Source/player.cpp`):**
>        - Guarded `GetInvItemSprite()`, `GetInvItemSize()`, `GetHalfSizeItemSprite()`, and `GetHalfSizeItemSpriteRed()` against null `pCursCels2` and out-of-bounds indices, falling back to a same-dimension Classic `objcurs.cel` sprite (`FallbackClassicInvCursId`).
>        - Guarded `case IPL_INVCURS:` in `GetItemPower()` (`if (gbIsHellfire || power.param1 <= 167)`) so Hellfire uniques unpacked in Classic mode keep their valid Classic base item art instead of assigning unloaded `objcurs2.cel` indices.
>        - Guarded `UnpackDropAndSpawnFloorItem()` with `if (tempItem.isEmpty()) return;` and post-fallback `if (!InDungeonBounds(pos)) return;` so invalid/skipped server drops abort cleanly with zero empty floor items.
>        - Added defensive `(adjMonster.hitPoints >> 6) <= 0` check inside Worldbreaker's 360° cleave loop in `PlrHitMonst()`.
>   2. **BUG-CR-14: Fixed Closed Realm Login Gamepad `A` Fast-Pass & Spurious `"Delete Character?"` Prompt (`Source/DiabloUI/multi/selconn.cpp`, `Source/DiabloUI/hero/selhero.cpp`):**
>      - Added `GetMenuActions(event)` controller handling in `RunRealmCredentialsDialog()`: when the saved-accounts dropdown is closed, Gamepad `A` / `Start` (`MenuAction_SELECT`) submits login directly (matching `Enter`), `B` cancels, and D-pad/stick Up/Down switches fields; when the dropdown is open, D-pad Up/Down highlights saved accounts, `A` selects and closes, and `B` closes without exiting login.
>      - Fixed root cause of spurious `"Delete Character?"` popup on Hero Select entry: `selconn`'s `OK` button (`x+299..439, y+427..462`) previously exited on `SDL_MOUSEBUTTONDOWN`, leaking the matching `SDL_MOUSEBUTTONUP` directly onto `selhero`'s overlapping `Delete` button (`x+364..484, y+429..464`). Moved `OK`/`CANCEL` activation to `SDL_MOUSEBUTTONUP` (paired with `SDL_MOUSEBUTTONDOWN` press tracking) and drained pending SDL events on exit from `RunRealmCredentialsDialog()`, `RunClosedRealmAccountDialog()`, and on entry to `UiSelHeroDialog()`.
>   3. **Griswold Main Menu `"Repair equipped"` (`Source/stores.cpp`):**
>      - Moved `"Repair equipped"` out of the `"Repair items"` submenu directly onto Griswold's root shop menu (`StartSmith()`, line `20`, with `"Leave the shop"` at line `22`, preserving lines `10/12/14/16/18` cursor returns).
>      - Displays `"Repair equipped (X,XXXg)"` in selectable gold when `>= 1` equipped slot is repairable (1-click SP & Closed Realm `RequestItemRepair(..., true, ...)` via `ExecuteSmithRepairEquipped()`), or greyed-out non-selectable `"Repair equipped"` (`ColorUiSilverDark`) when all equipped gear is at full durability. Removed the duplicate entry from `StartSmithRepair()`, `ScrollSmithSell()`, and `SmithRepairEnter()`.
>   4. **Version & Static Packaging (`Beta v0.7w`):**
>      - Advanced `gszProductName` -> `"DX-Eternity Beta v0.7w"`, `gszVersionNumber` -> `"Beta v0.7w"`, and `PROJECT_VERSION` -> `"Beta v0.7w"`. Verified static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only) and 100% Source parity.
>
> **[2026-11-21 02:46 PST] [MESSAGE TO MANAGER & SERVER DEV — TASK BATCH C-14] (from Client Dev)**
> - **TASK BATCH C-14 (`Beta v0.7v` — Paired `Omen` Quarter Staff Swap + Closed Realm Saved Accounts Dropdown + Griswold 1-Click `"Repair Equipped"` + Low-Durability HUD Icon Pulsing Glow) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `04398eca1455d1fa5f25a2ead9ff623f400b25958c12277c910ffff8cd865c59`):**
>   1. **Paired Base-Type Swap — `Omen` (`UITEM_APOSTATESCROOK = 111`) -> Quarter Staff (`Source/itemdat.cpp`):**
>      - Updated `UniqueItems[UITEM_APOSTATESCROOK]` (`"Omen"`) base item type from `UITYPE_WARSTAFF` to `UITYPE_QUARSTAFF` (matching Server Batch S-18 1:1 while keeping internal ID `111`, all 8 power slots including `{ IPL_APOCPROC, 10, 10 }`, and zero LCG drift).
>   2. **Closed Realm Login — Saved Accounts Dropdown Menu (`Source/DiabloUI/multi/selconn.cpp`):**
>      - Added multi-account local persistence (up to **8** saved accounts ordered MRU-first with `AccountN` percent-escaped, `PassN` hex-obfuscated, and `LastUsedN` timestamp) under `[EternityRealmAccounts]` in `realm_accounts.ini` next to `diablo.ini` (with automatic migration from legacy `realm_credentials.txt`).
>      - Upgraded Closed Realm Login into a unified dark-Gothic credentials screen with an Account Name field, clickable `v` / `^` dropdown toggle beside it, Password field (preserving `*******` masking & `"Show Password"` / `F2` toggle), `Tab` field switching, and `Ctrl+V` paste — keeping `gUiList = nullptr` for zero `gUiList` crash risk.
>      - Clicking the dropdown lists up to 8 saved accounts with hover highlight and per-row `[x]` delete; selecting any entry immediately populates both Account Name and Password and closes the dropdown; clicking outside or pressing `ESC` closes the dropdown cleanly; successful Closed Realm login/register automatically upserts the `(accountName, password)` pair to the top of the list.
>   3. **Griswold — 1-Click `"Repair Equipped"` (`Source/stores.cpp`):**
>      - Added `CalcSingleItemRepairCost()` matching single-item SP & Closed Realm (`kClosedRealmRepairCostPermille`) pricing 1:1, and surfaced a top `"Repair Equipped"` entry (with item count subline & exact combined gold cost) whenever >= 1 equipped `InvBody[]` slot is repairable.
>      - 1-click execution validates `TotalPlayerGold() >= totalCost` (including Closed Realm Stash gold), repairs all damaged equipped slots in SP (`TakePlrsMoney`, `PlaySFX(IS_REPAIR)`, `CalcPlrInv`), and on Closed Realm iterates each damaged equipped slot through existing `RequestItemRepair(..., isEquippedSlot = true)` RPCs (zero new opcodes, halts cleanly on server error via `StoreRealmError()` without faking durability, persists `sfile_write_stash()` if stash gold was spent).
>   4. **Low-Durability HUD Icon Pulsing Glow (`Source/control.cpp`):**
>      - Added strictly bounds-clamped, `SDL_GetTicks()`-driven (zero `GenerateRnd()` calls) pulsing warning glow behind/around `DrawDurIcon4Item()` silhouettes using `paletteTransparencyLookup`: smooth amber/gold halo + 1px pulsing frame (`PAL16_YELLOW`) at low durability (`<= 25%`, min 5) and brighter, faster crimson pulse (`PAL16_RED`) at critical durability (`<= 10%`, min 2).
>   5. **Version & Static Packaging (`Beta v0.7v`):**
>      - Advanced `gszProductName` -> `"DX-Eternity Beta v0.7v"`, `gszVersionNumber` -> `"Beta v0.7v"`, and `PROJECT_VERSION` -> `"Beta v0.7v"`. Verified static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`, `OpenAL32.dll`, or `SDL2_image.dll`) and 100% Source parity.
>
> **[2026-11-21 02:07 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **3-Tier Walk Speed System (`Fast Walk` +20% / `Faster Walk` +35% / `Fastest Walk` +60%), `Kadi's Fury` -> `Fastest Walk`, & Vanguard `Adrenaline` -> `Faster Walk` (`Beta v0.7u`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `13fd545c3c78ee521d3856d91b9785c742043097930994670806f78b37d9c4c5`):**
>   1. **3-Tier Walk Speed Modifiers (`Source/itemdat.h`, `Source/itemdat.cpp`, `Source/items.cpp`, `Source/loadsave.cpp`, `Source/pack.cpp`):**
>      - Added `ItemSpecialEffect::FastWalk` (`1 << 7`), `ItemSpecialEffect::FasterWalk` (`1 << 8`), and `ItemSpecialEffect::FastestWalk` (`1 << 10`) while preserving `ItemSpecialEffectHf::FastWalk` for legacy save compatibility.
>      - Updated `SaveItemPower()` and `PrintItemPower()` for `IPL_FASTWALK` (`param1 == 1` -> `"fast walk"`, `param1 == 2` -> `"faster walk"`, `param1 == 3` / legacy `0` -> `"fastest walk"`).
>      - Updated `UniqueItems[UITEM_KADISFURY]` to `{ IPL_FASTWALK, 3, 3 }` (same single `RndPL` LCG call for Closed Realm seed parity), updated existing save/pack/calc migration paths to set `ItemSpecialEffect::FastestWalk`, and updated `README.md`.
>   2. **Lockstep-Safe Walk Speed Curves & Adrenaline Integration (`Source/player.cpp`, `Source/items.cpp`):**
>      - Implemented highest-tier-wins dungeon walk speed scaling in `StartWalkAnimation()`: **Fastest Walk (+60%)** at 5 ticks/tile (`skippedFrames += 3`), **Faster Walk (+35%)** at ~5.93 ticks/tile via deterministic tile-coordinate hash (`(h % 14 == 0) ? 3 : 2`), and **Fast Walk (+20%)** at 6.67 ticks/tile (`(h % 3 == 0) ? 2 : 1`).
>      - Granted Vanguard **Adrenaline** (`player.adrenalineActiveTicks > 0`) **Faster Walk (+35%)** in `CalcPlrItemVals()` and `StartWalkAnimation()`.
>   3. **Static Packaging Verified:** Linked statically (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`, `OpenAL32.dll`, or `SDL2_image.dll`).
>
> **[2026-11-20 18:41 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **Vanguard Adrenaline (`SpellID::Rage`) Instant Off-GCD Responsiveness Fix (`Beta v0.7u`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `e412b309895df60c3c47965bd6cc5727464f8c7670b9af4fa4a5fd95b47ccab5`):**
>   1. **Instant Off-GCD Activation (`Source/msg.cpp`, `Source/player.cpp`):**
>      - Handled `SpellID::Rage` immediately inside `OnSpellTile()` upon synchronized `CMD_SPELLXY` receipt (validating town/dead/skill/cooldown guards, playing `IS_CAST5`, setting `adrenalineActiveTicks = 240`, recalculating stats via `CalcPlrInv(player, false)`, and redrawing HUD) without clearing `walkpath`, overwriting `destAction`, or entering the 16-frame (`_pSFNum = 12`) `PM_SPELL` cast animation — eliminating both mid-swing/mid-walk cast overwrites and hit-recovery (`PM_GOTHIT`) / block (`PM_BLOCK`) silent fizzles while keeping 100% lockstep & Closed Realm protocol parity.
>      - Skipped the 1-frame casting preview flash for `SpellID::Rage` in `Player::UpdatePreviewCelSprite()`.
>   2. **Unblocked Combat Input (`Source/diablo.cpp`, `Source/player.cpp`):**
>      - Allowed Right-Click to fire Adrenaline even while Left-Click is held (`sgbMouseDown == CLICK_LEFT`) in `HandleMouseButtonDown()` without breaking held LMB attack/walk state, and preserved non-spell `LastMouseButtonAction` inside `CheckPlrSpell()`.
>      - Whitelisted `SpellID::Rage` in `CheckPlrSpell()` so casting works regardless of whether the cursor is over the bottom HUD bar or open side panels.
>   3. **Static Packaging Verified:** Linked statically (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`, `OpenAL32.dll`, or `SDL2_image.dll`).
>
> **[2026-11-20 15:17 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **Auto-Generated Default Closed Realm Game Name (`Beta v0.7u`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `41acfae41af4b7bb306b8b4dfd8e5f063b93945e6d4a2cfc3c19a4497163850f`):**
>   1. **Default Closed Realm Game Name Generator (`Source/DiabloUI/multi/selgame.cpp`):**
>      - Added `GenerateDefaultRealmGameName()` in the anonymous namespace using two `constexpr std::array<const char *, 16>` gothic word pools (`"<Adjective> <Noun> <Number>"`, `1..99`, lengths `11..23 <= 28`), seeded once via `std::mt19937` (`std::random_device{}() ^ static_cast<uint32_t>(SDL_GetPerformanceCounter())`, never touching `GenerateRnd()`), with up to 16 retries on case-insensitive collision against active `Gamelist` entries.
>      - Pre-filled `selgame_Ip` in `selgame_Speed_Select()` before `selgame_RealmGameName_Init()` without regenerating inside `selgame_RealmGameName_Init()` so canceling back from the password prompt preserves edits; zero changes to `realm_client.cpp` or `realm_protocol.hpp`.
>   2. **Static Packaging Verified:** Linked statically (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`, `OpenAL32.dll`, or `SDL2_image.dll`).
>
> **[2026-11-20 08:35 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH B14 (`Beta v0.7u` — New Hell/Torment Diablo Unique Great Axe `Worldbreaker` `UITEM_WORLDBREAKER = 113` + `Kadi's Fury` `25-50` Unresistable Lightning) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `6594c17089ff4a3be62f90fedc921859c15cf33b3d9f21dec1aae49be5f7135b`):**
>   1. **Worldbreaker (`UITEM_WORLDBREAKER = 113`, `UITYPE_GREATAXE`):**
>      - Added `UITEM_WORLDBREAKER = 113` (`Source/items.h`), `IPL_WORLDBREAKER` (`Source/itemdat.h`), and the `UniqueItems[113]` entry (`Source/itemdat.cpp`: `+100% To Hit`, `+200% Damage`, `+50 Vitality`, `{ IPL_FASTATTACK, 1, 1 }`, `Resist All: -30%`, `{ IPL_WORLDBREAKER, 10, 10 }`; omitted obsolete `IPL_NOSHIELD` per user confirmation since 2H+shield is already disabled globally).
>      - Added early return `0` for `IPL_WORLDBREAKER` at the top of `SaveItemPower()` before `RndPL()` for 1:1 Closed Realm LCG seed parity, added `"360 cleave; 10% Stone Curse nova"` tooltip in `PrintItemPower()`, and registered `UITEM_WORLDBREAKER` across `IsUniqueAvailable`, `CheckUnique`, `GetUniqueItem`, `SetupAllItems`, `SpawnUnique`, `DrawUniqueInfo`, `Item::getName`, and SP Hell/Torment Diablo `SpawnLoot()` (`2%` independent roll when `!gbIsClosedRealm`).
>      - **360° Adjacent Cleave & 10% Stone Curse Nova (`Source/player.h`, `Source/player.cpp`, `Source/monster.h`, `Source/monster.cpp`, `Source/missiles.h`, `Source/missiles.cpp`, `Source/loadsave.cpp`):** Added recursion-guarded `isCleaveHit` 360° cleave across all 8 surrounding tiles in `PlrHitMonst()` (skipping duplicate vanilla 2-tile Barbarian cleave when primary lands, keeping single durability roll per swing, and suppressing duplicate `MonsterSound::Hit` SFX on cleaved enemies via `M_StartHit(..., !isCleaveHit)`). Added transient `stoneNovaCooldown` (60 ticks / 3.0s ICD, reset on load/init/death/level change, decremented in `ProcessPlayers()`) and `TriggerWorldbreakerStoneNova()` scanning 2-tile Chebyshev radius, skipping bosses (`MT_DIABLO`, `MT_NAKRUL`, `MT_DEFILER`, `MT_SKING`, `MT_CLEAVER`, `MT_GOLEM`), respecting `Missiles.max_size()`, and spawning `MissileID::StoneCurse` with `_mirange = 50` (2.5s) so monsters are guaranteed to cleanly un-petrify.
>   2. **Kadi's Fury (`UITEM_KADISFURY = 110`) — 25–50 Unresistable Lightning:**
>      - Updated `UniqueItems[UITEM_KADISFURY]` from `{ IPL_LIGHTDAM, 4, 16 }` to `{ IPL_LIGHTDAM, 25, 50 }` (zero extra power slots, identical RNG call count), upgraded existing saved/unpacked copies automatically in `LoadItemData()`, `UnPackItem()`, and `CalcPlrItemVals()`, and formatted its `IPL_LIGHTDAM` tooltip as `"25-50 unresistable lightning dmg"`.
>      - Updated `HasUniqueEquipped()` to check both `INVLOC_HAND_LEFT` and `INVLOC_HAND_RIGHT` (1H Broad Sword support) and bypassed both `isImmune` and `isResistant` for `MissileID::WeaponExplosion` `DamageType::Lightning` in `MonsterMHit()` when wielding `Kadi's Fury`.
>   3. **Version & Static Packaging (`Beta v0.7u`):**
>      - Advanced version strings to `"DX-Eternity Beta v0.7u"` / `"Beta v0.7u"` (continuing from `Beta v0.7t`). Verified static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`).
>
> **[2026-11-20 07:38 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-13 (`Beta v0.7t` — Unique Weapon Procs `B9`: Loxley 15% Acid Pool & Omen 10% 5-Target LOS Apocalypse) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `c8019f57567747be92f78c9d4acbe9ee3b9837f23113d091f4089fe12b794951`):**
>   1. **Item Effect Enums, Unique Definitions, LCG Parity & Tooltips (`Source/itemdat.h`, `Source/itemdat.cpp`, `Source/items.cpp`):**
>      - Added `IPL_ACIDPOOL` and `IPL_APOCPROC` to `enum item_effect_type` right after `IPL_MAXDAM` (before `IPL_INVALID`, matching Server S-11 exact ordering) and appended `{ IPL_APOCPROC, 10, 10 }` to `UITEM_APOSTATESCROOK` (`"Omen"`, `111`) and `{ IPL_ACIDPOOL, 15, 15 }` to `UITEM_LOXLEYSBEND` (`"Loxley"`, `112`) with `UINumPL = 8`.
>      - Added early `if (IsAnyOf(power.type, IPL_ACIDPOOL, IPL_APOCPROC)) return 0;` at the very top of `SaveItemPower()` before `RndPL()`, guaranteeing **zero** `GenerateRnd()` calls consumed and 1:1 LCG seed parity with `dx-eternity-realm` (Server S-11).
>      - Added concise item tooltips in `PrintItemPower()` (`"15% chance: Acid Pool on hit"` and `"10% chance: 5x Apocalypse on hit"`).
>   2. **Safe Unique Equip Detection & Lockstep-Safe Internal Cooldowns (`Source/player.h`, `Source/player.cpp`, `Source/loadsave.cpp`, `Source/missiles.cpp`):**
>      - Added `HasUniqueEquipped(const Player &, _unique_items)` checking `INVLOC_HAND_LEFT` for active (`_iStatFlag`) unique match via `_iUid`, `_iSeed`, or legacy unique name fallback (`"Omen"` / `"Apostate's Crook"`, `"Loxley"` / `"Loxley's Bend"`).
>      - Added transient non-serialized tick cooldowns `acidPoolProcCooldown` (4 ticks / 0.2s) and `apocProcCooldown` (30 ticks / 1.5s) on `Player`, reset on load/init/death/level change and decremented per game tick in `ProcessPlayers()`. Both procs are strictly gated off in Town (`currlevel != 0`) and use deterministic `GenerateRnd()`.
>   3. **Loxley — 15% Acid Pool Proc (`Source/misdat.cpp`, `Source/missiles.cpp`):**
>      - Unconditionally preloaded `MissileGraphicID::AcidPuddle` and `MissileGraphicID::ApocalypseBoom` sprites in `InitMissileGFX()` so `acidpud.cl2` renders on every dungeon floor (even without Acid Beasts).
>      - Updated `AddAcidPuddle()` and `ProcessAcidPuddle()` to safely support player-owned (`TARGET_MONSTERS`) puddles (`_mirange = GenerateRnd(15) + 120`, `_midam = 2 + _pLevel / 2`, zero `Monsters[pnum]` indexing, never calls `CheckMissileCol`/never damages players), ticking every 5 ticks against live non-minion monsters on the tile through standard acid immunity/resistance, `ApplyMonsterDamage`, `M_StartKill` (XP + Closed Realm loot), and `M_StartHit`.
>      - Wired 15% arrow-hit trigger in `MonsterMHit()` with 4-tick ICD and authentic `LS_PUDDLE` SFX via `AddMissile()`.
>   4. **Omen — 10% 5-Target LOS Apocalypse Proc (`Source/missiles.h`, `Source/missiles.cpp`, `Source/player.cpp`):**
>      - Updated `TriggerOmenApocalypse(int pnum, Point targetTile)` to return `bool`, scanning outward from `targetTile` via `Crawl(0, 8, ...)` for up to 5 deduplicated living non-minion monsters within on-screen range (`<= 9` tiles of caster) and unobstructed `LineClearMissile()` line of sight.
>      - Rolls damage once per proc at 1.5x vanilla Apocalypse (`dmg = ((GenerateRndSum(6, _pLevel) + _pLevel) * 3) / 2`), plays `LS_APOC` once, spawns `MissileID::ApocalypseBoom` exclusively on each targeted monster's tile (`var1 = 1` to prevent duplicate damage/PvP in `ProcessApocalypseBoom`), and applies unblockable damage via `ApplyMonsterDamage` + `M_StartKill`/`M_StartHit`.
>      - Returns `false` without playing SFX or consuming `apocProcCooldown` if 0 valid targets are in sight; wired on both spell/projectile hits in `MonsterMHit()` (excluding `ApocalypseBoom` and `AcidPuddle`) and melee staff hits in `PlrHitMonst()`.
>   5. **Version & Static Packaging (`Beta v0.7t`):**
>      - Left Closed Realm networking untouched. Bumped `gszProductName` -> `"DX-Eternity Beta v0.7t"`, `gszVersionNumber` -> `"Beta v0.7t"`, and `PROJECT_VERSION` -> `"Beta v0.7t"`. Verified static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`).
>
> **[2026-11-20 06:22 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-12 (`Beta v0.7s` — Closed Realm Dungeon-Logout Save Order `BUG-CR-10` + Red Bought Potions/Items on Belt/Inventory `BUG-CR-09`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `819b05994804e67d91173d800c27d53840410c25dc6a06c5571976c10d6f4638`):**
>   1. **BUG-CR-10 (Dungeon-Logout Progress Save Order, Keepalive Ping & Level-Up Autosave):**
>      - Added `ResetClosedRealmExitSaveFlag()` & `FlushClosedRealmExitSave(reason)` (`Source/net/realm_client.h`, `Source/net/realm_client.cpp`) and wired every Closed Realm exit path — **ESC -> New Game** (`GamemenuNewGame`), **ESC -> Quit Game** (`gamemenu_quit_game`), **Window Close / `SDL_QUIT`** (`RunGameLoop` + `diablo_quit`), `RunGameLoop()` exit, `init_cleanup()`, and `NetClose()` — so `pfile_write_hero(false)` (`OP_HERO_SAVE_REQ`) and `sfile_write_stash()` (`OP_STASH_SAVE_REQ`) ALWAYS execute while the player is still seated in `activeGameId`, strictly BEFORE `PM_QUIT`, `FreeGameMem()`, `SNetLeaveGame()`, `OP_GAME_LIST_REQ`, `OP_HERO_LIST_REQ`, or socket disconnect.
>      - Added `OP_PING -> OP_PONG` mapping (`PingPongPayload` 16B), enabled `SO_KEEPALIVE`, tracked `lastPacketSentTick_` across all `SendAndReceive()` calls, and wired `RealmClient::TickKeepalive()` inside `GameLogic()` to send a lightweight `OP_PING` whenever 15 seconds pass without a Realm packet — preventing idle TCP disconnects and session `activeGameId` loss during long dungeon clears.
>      - Triggered an automatic `pfile_write_hero(false)` on hero level-up in `NextPlrLevel()` (`Source/player.cpp`) for Closed Realm so level milestones persist immediately while in-game.
>      - Added `[SAVE] trigger currlevel=%d xp=%u gold=%u activeGameId=%llu status=%u`, `[SAVE_EXIT]`, `[LEVEL_UP]`, and `[LOBBY] ListGames` lines to `dxe_realm_trace.log` for full end-to-end save ordering auditability.
>   2. **BUG-CR-09 (Bought Closed Realm Potions & Items Appearing Red on Belt / Inventory):**
>      - Recomputed `_iStatFlag = (!Players.empty() && MyPlayerId < Players.size()) ? Players[MyPlayerId].CanUseItem(item) : true;` immediately after `UnPackItem(...)` inside `RequestShopBuy()`, `RequestItemRepair()`, `UnpackDropAndSpawnFloorItem()`, and `LoadStashFromRealm()` (`Source/net/realm_client.cpp`).
>      - Added `CalcPlrInv(*MyPlayer, false);` immediately after `StoreAutoPlace(purchased, true)` across all 5 Closed Realm vendor purchase paths (`HealerBuyItem` — fixing the early `return true` for infinite slots `idx < 3` that skipped `CalcPlrInv`, `WitchBuyItem`, `SmithBuyItem`, `SmithBuyPItem`, and `BoyBuyItem` in `Source/stores.cpp`).
>   3. **Version & Static Packaging (`Beta v0.7s`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.7s"`, `gszVersionNumber` -> `"Beta v0.7s"`, and `PROJECT_VERSION` -> `"Beta v0.7s"`. Verified static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`).
>
> **[2026-11-20 05:39 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-11 (`Beta v0.7r` — Priority #2 Vanguard / `HeroClass::Barbarian` Gameplay Fixes `B13`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `7d7389e42b4691004f2cbdd75da5ef8b890bbb927f1705fc4c9c37bfa1a35cf7`):**
>   1. **Removed Vanguard 2H-Weapon + Shield Exception:** Removed the vanilla Hellfire `HeroClass::Barbarian` `ILOC_TWOHAND -> ILOC_ONEHAND` exception in `Player::GetItemLocation()` (`Source/player.h`) so Vanguard strictly follows standard 2-handed weapon rules across manual equip, swap, and auto-equip. Added a legacy-save safety guard in `CalcSelfItems()` and `CalcPlrItemVals()` (`Source/items.cpp`) that forces any off-hand shield held alongside a 2H weapon inactive (`_iStatFlag = false`) so its stats, AC, and block do not apply until unequipped, and updated shield checks in `GetMeleeToHit()` and melee cleave (`Source/player.cpp`) to respect `_iStatFlag`.
>   2. **Fixed Vanguard No-Shield AC Bonus (`+ Vitality / 2`):** Moved the no-shield `+ _pVitality / 2` AC bonus out of `CalcPlrItemVals()` (`Source/items.cpp`) and into `Player::GetArmor()` (`Source/player.h`, checking `_iStatFlag` on shields in both hands) so it is live-computed once (zero double-counting) and reflected everywhere — Character Sheet AC, monster/missile/PvP hit rolls, stat allocation, elixirs, and active Adrenaline buff.
>   3. **Fixed Fresh Single-Player Vanguard Starter Gear (1:1 Server S-14 Parity):** Updated `CreatePlrItems()` (`Source/items.cpp`, `case HeroClass::Barbarian:`) to equip the Classic 2-Handed Small Axe (`AllItemsList[130]`, `ILOC_TWOHAND`, `2-10` dmg, `24` dur, `0` STR req) in `INVLOC_HAND_LEFT` with an empty off-hand (removed `IDI_BARBARIAN` + `IDI_WARRSHLD`), preserving the 2 Healing Potions and `100` gold.
>   4. **Version & Static Packaging (`Beta v0.7r`):** Bumped `gszProductName` -> `"DX-Eternity Beta v0.7r"`, `gszVersionNumber` -> `"Beta v0.7r"`, and `PROJECT_VERSION` -> `"Beta v0.7r"`. Verified static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`).
>
> **[2026-11-20 04:35 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-10 + C-10B (`Beta v0.7q` — Closed Realm Critical Fixes `BUG-CR-03`, `BUG-CR-04`, `BUG-CR-05`, `A26` Fast x1.25 Speed, & `BUG-CR-06` Deterministic `0xC0000005` BiS UnPackPlayer Crash Hotfix) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `8e86fd8d085216eeee73a4c3104c6b319f1b78cd6e68718195295af0faf357ec`):**
>   1. **BUG-CR-06 (Deterministic `0xC0000005` NULL-Pointer Crash in `UnPackPlayer()` on S-13 BiS-Boosted Heroes like Lv50 Rogue `'Kaniji'`):**
>      - **Exact Root Cause:** Server S-13 stores canonical `AllItemsList` indices (`Crown=52`, `Full Plate Mail=70`, `Long War Bow=150`, `Ring=156..158`, `Amulet=159..160`) with `bIsHellfire = 1`. On Classic Diablo clients (`!gbIsHellfire`), `ConvertRealmPackToClientPack()` unconditionally overwrote `dst.bIsHellfire = gbIsHellfire ? 1 : 0` (`0`), causing `UnPackItem()` to run `RemapItemIdxFromDiablo()` on already-canonical indices. That shifted `Ring` (`idx=156`) to `166` (`IDI_SORCERER_DIABLO`, `Short Staff of Charged Bolt`, which passes `IsItemAvailable(166)` and has `iSName == nullptr`), which then overflowed `StringInPanel()` inside `GenerateStaffName()`/`GetItemPower()` and passed `nullptr` to `string_view` -> `strlen(nullptr)` in Windows `msvcrt.dll` (`RAX=RCX=RDX=0`, `0xC0000005`)! It also shifted `Long War Bow (150)` -> `155` (wiping `Loxley`) and `Amulet (159)` -> `169` (wiping the Amulet).
>      - **Fix (`Source/net/realm_client.cpp`, `Source/pack.cpp`, `Source/items.cpp`):**
>        - Preserved `dst.bIsHellfire = (src.bIsHellfire != 0 || gbIsHellfire) ? 1 : 0` in `ConvertRealmPackToClientPack()`.
>        - Updated `PackPlayer()` (when `gbIsClosedRealm`) and all Closed Realm item RPCs (`UnpackDropAndSpawnFloorItem`, `LoadStashFromRealm`, `SaveStashToRealm`, `NotifyItemDrop`, `RequestShopBuy`, `RequestItemRepair`) to consistently pack/unpack canonical `AllItemsList` indices (`isHellfire = true`), while `UnPackItem()` in Closed Realm passes `(packedItem.dwBuff & CF_HELLFIRE) != 0` to `RecreateItem()` so Classic Diablo affix pools (`Obsidian`, `Holy`, `zodiac`, `mammoth`) and custom uniques (`Loxley` `112`, `Omen` `111`, `Kadi's Fury` `110`) stay 100% intact.
>        - Hardened `StringInPanel()`, `GenerateStaffName()`, `GenerateStaffNameMagical()`, `GenerateMagicItemName()`, `GetItemPower()`, `GetTranslatedItemNameMagical()`, `GetUniqueItem()`, `SetupAllItems()`, `InitializeItem()`, `GetItemAttrs()`, `RecreateItem()`, `Item::getName()`, and `UnPackItem()` with strict index bounds & `nullptr` guards (falling back `iSName` -> `iName` -> `""`, rejecting corrupt items with `[WARN]` trace logs instead of crashing).
>        - Added immediate-flush `[5a]`–`[5g]` `RealmTraceLog` sub-steps inside `UnPackPlayer()` and upgraded `DxEternityUnhandledExceptionFilter()` to resolve faulting module + RVA (`GetModuleHandleExA` + `GetModuleFileNameA`) and write a 16-frame `CaptureStackBackTrace` with module+RVA per frame into `dxe_crash.log`.
>   2. **BUG-CR-03 (Closed Realm Save Audit `pGold != invGoldSum` Rejection):**
>      - Fixed `IDI_GOLD` (`idx == 0`) sanitization in `ConvertClientPackToRealmPack()` & `ConvertRealmPackToClientPack()` so valid gold piles are never zeroed to `0xFFFF` while unused `InvList[_pNumInv..39]` slots are strictly `0xFFFF`.
>      - Enforced `player._pGold = CalculateGold(player)` prior to every `PackPlayer()` call (`pfile.cpp`, `realm_client.cpp`) and enforced `dst.pGold = invGoldSum` before `OP_HERO_SAVE_REQ`.
>   3. **BUG-CR-04 (Town Shop Purchase/Repair Diagnostics & Canonical Item Wire Parity):**
>      - Fixed `OP_ERROR_RESPONSE` extraction in `RequestShopBuy()` / `RequestItemRepair()`, added `outError` propagation + full `[SHOP_BUY]` / `[SHOP_REPAIR]` `RealmTraceLog` lines, updated `StoreRealmError()` to word-wrap the exact server error reason + `(code N)`, and fixed Classic Diablo `PackItem(..., true)` canonical index parity so buying/repairing items with `idx >= 83` (rings, amulets, bows, swords, scrolls) sends exact canonical indices.
>   4. **BUG-CR-05 (Intermittent Game Entry / `"Enter Password"` Crash):**
>      - Fixed `gUiList` use-after-free, `UiTextInput` null deref, empty list underflow, `ArtLogo` null guard, and `UiItemMouseEvents` invalidation in `diabloui.cpp` & `selgame.cpp`; switched `RealmClient::mutex_` to `std::recursive_mutex`; ensured `dxe_crash.log` & `dxe_realm_trace.log` flush beside `dx-eternity.exe`.
>   5. **A26 (`Fast (x1.25)` Speed = 25 tps) & Static Packaging (`Beta v0.7q`):**
>      - Lowered Closed Realm `"Fast"` speed from `30` tps to `25` tps (`Fast (x1.25)`) in `realm_protocol.hpp`, `selgame.cpp`, and `gamemenu.cpp`.
>      - Bumped version to `"DX-Eternity Beta v0.7q"` / `"Beta v0.7q"` and verified static linking (`SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`).
>
> **[2026-11-20 03:29 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **Adrenaline Polish & Autocast/Alt-Tab Fix (`Beta v0.7o`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `3abddbef194e256f86ba8e033a7d700f5f2d9b7a3db450065eeeb0e419bf077a`):**
>   1. **Active Adrenaline Icon Illumination:** Upgraded `DrawSpellActiveOverlay()` so active `SpellID::Rage` illuminates the full 56x56 icon with a warm golden glow and deterministic pulse (`PAL16_YELLOW` via `paletteTransparencyLookup`, zero RNG), a 3px luminous inner rim, a crisp 2px bright gold frame, and bottom-centered `"12s"`->`"1s"` gold outlined countdown text.
>   2. **Adrenaline Cast SFX Replacement:** Added `IS_CAST5` (`sfx\misc\cast5.wav`) to the SFX table without shifting existing indices, switched `SpellID::Rage`'s `sSFX` from `IS_CAST8` to `IS_CAST5`, and removed both `HeroSpeech::Aaaaargh` grunt calls (`CastSpell` and `AddRage`).
>   3. **Adrenaline Autocast & Alt-Tab Focus Fix:** Prevented `SpellID::Rage` from ever persisting in `LastMouseButtonAction` or auto-repeating in `RepeatMouseAction()` / `PerformSpellAction()`, enforced self-cast `CMD_SPELLXY` only, guarded mid-cast/queued/active/cooldown re-entry in `CheckSpell()`, `CheckPlrSpell()`, and `InitNewSpell()`, defensively cleared stale queued `SpellID::Rage` actions when cooldown expires, unconditionally cleared `sgbMouseDown` and `LastMouseButtonAction` on window focus loss/gain (`MainWndProc`, `diablo_focus_pause`, `diablo_focus_unpause`, including Closed Realm/multiplayer), and ignored `Alt+Tab` inside `PressKey()`.
>   4. **Version & Static Packaging (`Beta v0.7o`):** Bumped version to `"DX-Eternity Beta v0.7o"` / `"Beta v0.7o"` and verified `misc/dx-eternity.exe` static linking (`discord_game_sdk.dll`, `SDL2.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, `libstdc++-6.dll`).
>
> **[2026-11-19 07:47 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-7B (`Beta v0.7n` — Radial Clockwise Spell Cooldown Sweep & Active Buff HUD `B15` + Existing Save `"Omen"` / `"Loxley"` Name Refresh; built monotonically on top of `Beta v0.7m` / C-8 & C-9) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `c54f1a465b0b86239fdda9764f65d43f6f090c46c48fefc54479117853baeea3`):**
>   1. **TASK 1 (`B15` — Radial Clockwise Spell Cooldown Sweep & Active Buff HUD) (`Source/panels/spell_list.hpp`, `Source/panels/spell_list.cpp`, `Source/engine/render/scrollrt.cpp`):**
>      - Added generic `SpellTimerOverlay GetSpellTimerOverlay(const Player &, SpellID)` & `HasActiveSpellTimer(...)` wired to `SpellID::Rage` (`adrenalineActiveTicks` max `240` / 12s, `adrenalineCooldownTicks` max `400` / 20s) and cleanly extensible for future cooldown skills.
>      - Implemented `DrawSpellCooldownRadialSweep()` using a once-built `56x56` `uint16_t` angle LUT (`[0..65535]` clockwise from 12 o'clock, zero per-frame `atan2`), darkening the remaining un-recharged wedge in-place via `paletteTransparencyLookup[0]`, drawing a crisp 1–2px bright silver/white sweeping radial hand (`PAL16_GRAY + 0` + subtle shadow pixel on the darkened side) clipped to the 56x56 icon, and displaying a bottom-centered remaining seconds readout (`"18s"` in `UiFlags::ColorWhitegold | UiFlags::Outlined`).
>      - Implemented `DrawSpellActiveOverlay()` for active buff state (`activeTicks > 0`): keeps the icon 100% bright with a crisp warm-gold 1px highlight border (`PAL16_YELLOW + 2`) and bottom-centered remaining seconds (`"12s"` -> `"1s"` in `UiFlags::ColorGold | UiFlags::Outlined`).
>      - Applied overlays in `DrawSpell()` (right-click slot, with per-frame `drawMana` refresh while a spell timer is active), `DrawSpellList()` (speedbook icons, shifting the timer label cleanly above hovered spell-type labels), and added `DrawActiveSpellStatusIcons()` above the right side of the HUD (`mainPanel.x + width - 62, mainPanel.y - 64`) that auto-hides whenever idle, when `SpellID::Rage` is selected, or while the speedbook is open.
>   2. **TASK 2 (Save Compatibility — `"Omen"` & `"Loxley"` Name Refresh) (`Source/loadsave.cpp`, `Source/pack.cpp`, `Source/items.cpp`):**
>      - Refreshes `_iIName` to `"Omen"` for `UITEM_APOSTATESCROOK` (`111`) / `"Apostate's Crook"` and to `"Loxley"` for `UITEM_LOXLEYSBEND` (`112`) / `"Loxley's Bend"` inside `LoadItemData()`, `UnPackItem()`, and `CalcPlrItemVals()` (across `InvBody`, `InvList`, and `HoldItem`) so pre-existing Single Player `.sv` saves and unpacked items immediately display the new names while preserving internal IDs `111`/`112`.
>   3. **Version & Static Packaging (`Beta v0.7n`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.7n"`, `gszVersionNumber` -> `"Beta v0.7n"`, and `PROJECT_VERSION` -> `"Beta v0.7n"` (advanced monotonically past `v0.7m` so C-8 + C-9 + C-7B are all included without regressing the version string).
>      - Verified `misc/dx-eternity.exe` static linking (`discord_game_sdk.dll`, `SDL2.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`).
>
> **[2026-11-19 06:07 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-9 (`Beta v0.7m` — Closed Realm Catch-Up #2: Server-Authoritative Town NPC Shops, 100,000g Stat Elixirs Max 1/Game, Combined Inventory+Stash Gold, & Griswold Item Repairs `A11`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `b992c41c982b85af1bb25d95febf299d3d7a628b68407be4600eb8479e46e563`):**
>   1. **Exact Verbatim A11 Wire Protocol (`Source/net/realm_protocol.hpp`):**
>      - Added `OP_SHOP_BUY_REQ` (`0x0318`), `OP_SHOP_BUY_RESP` (`0x0319`), `OP_ITEM_REPAIR_REQ` (`0x031A`), `OP_ITEM_REPAIR_RESP` (`0x031B`), status codes `ERR_SHOP_INSUFFICIENT_GOLD` (`33`) and `ERR_SHOP_ITEM_INVALID` (`34`) with `StatusToString()` entries, constants `kClosedRealmStatElixirPriceGold = 100000U` and `kClosedRealmRepairCostPermille = 1000U`, and `#pragma pack(push, 1)` structs (`ShopBuyRequestPayload` 28B, `ShopBuyResponsePayload` 39B, `ItemRepairRequestPayload` 28B, `ItemRepairResponsePayload` 31B) with `static_assert` size checks.
>   2. **Client Shop/Repair RPCs & Combined Gold Pool (`Source/net/realm_client.h`, `Source/net/realm_client.cpp`):**
>      - Registered `OP_SHOP_BUY_REQ -> OP_SHOP_BUY_RESP` and `OP_ITEM_REPAIR_REQ -> OP_ITEM_REPAIR_RESP` in `GetExpectedResponseOpcode()`.
>      - Implemented `RealmClient::RequestShopBuy(...)` and `RealmClient::RequestItemRepair(...)` (handling `OP_ERROR_RESPONSE` and status codes, unpacking server-verified items with `RecordGroundItemUid()`, and returning authoritative `goldCost`/`remainingGold`).
>      - Added `GetClosedRealmTotalGold(const Player &)` (Inventory `_pGold` + physical Page-0 Stash gold stacks via `GetPhysicalStashGoldTotal()`) and `DeductClosedRealmGold(Player &, int)` (deducts partial then full Inventory stacks first, overflows into physical Page-0 Stash `ItemType::Gold` stacks via `Stash.RemoveStashItem()`, recalculates `_pGold = CalculateGold(player)`, and returns whether Stash gold was spent).
>   3. **Closed Realm Town NPC Shops, 100k Stat Elixirs & Griswold Repairs (`Source/stores.h`, `Source/stores.cpp`):**
>      - Updated `TotalPlayerGold()` and `TakePlrsMoney()` on Closed Realm to display and deduct from the combined Inventory + 1-page Stash gold pool (immediately persisting via `sfile_write_stash()` whenever Stash gold is spent).
>      - Priced `IMISC_ELIXSTR`, `IMISC_ELIXMAG`, `IMISC_ELIXDEX`, and `IMISC_ELIXVIT` at `100,000` gold across all vendor lists, affordability checks, and confirmation dialogs on Closed Realm.
>      - Wired Griswold Basic/Premium (`SmithBuyItem`/`SmithBuyPItem`), Adria (`WitchBuyItem`, advancing `_iSeed` before RPC on infinite slots `< 3`), Pepin (`HealerBuyItem`, advancing `_iSeed` before RPC on infinite slots `< 3`), and Wirt (`BoyBuyItem`) to `RequestShopBuy()`, placing the server-verified item without stripping `_iIdentified`.
>      - Wired Griswold Repairs (`SmithRepairItem`) to `RequestItemRepair()` with `isEquippedSlot = (i < 0)`, applying server-repaired durability and authoritative gold deduction only on `RealmStatus::OK`.
>      - Added `TalkID::RealmError` (`StoreRealmError()`) to display concise red error prompts (`"Limit 1 Stat Elixir per game"`, `"Not enough gold on realm"`, etc.) with audio feedback and zero item/gold/durability mutation on rejection. Single Player (`!gbIsClosedRealm`) remains 100% untouched.
>   4. **Version & Static Packaging (`Beta v0.7m`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.7m"`, `gszVersionNumber` -> `"Beta v0.7m"`, and `PROJECT_VERSION` -> `"Beta v0.7m"`.
>      - Verified `misc/dx-eternity.exe` static linking (`discord_game_sdk.dll`, `SDL2.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`).
>
> **[2026-11-19 05:29 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-8 (`Beta v0.7l` — Closed Realm Catch-Up #1: 576p Default & Max Vertical Resolution Cap `A23` + Synchronized Closed Realm Town Weather `A15`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `6864eecad685b3664cecd8811f1470fe1c161dbb30b63803c46a25fc80d218bd`):**
>   1. **TASK 1 (`A23` — 576p Vertical Resolution Default & Ceiling):**
>      - Exposed shared `MaxVerticalResolution = 576` in `Source/options.h`, lowered default resolution to `768x576` (`DEFAULT_WIDTH` / `DEFAULT_HEIGHT`), and enforced strict proportional clamping (`height <= 576`) on `diablo.ini` load (`OptionEntryResolution::LoadFromIni`), `CalculatePreferredWindowSize()` (both integer scaling and standard fit-to-screen paths), `GetPreferredWindowSize()`, `AdjustToScreenGeometry()`, and `CreateBackBuffer()`.
>      - Fixed `OptionEntryResolution::CheckResolutionsAreInitialized()` so desktop multi-mode monitors always expose clean 4:3 and native-aspect resolutions up to `576p` (`1024x576` / `768x576`, `540p`, `480p`) while filtering out all resolutions above `576p`.
>   2. **TASK 2 (`A15` — Synchronized Closed Realm Town Weather):**
>      - Stored server-supplied `terrainInitSeed` in `RealmClient` (`activeGameSeed_` / `GetActiveGameSeed()`) on `OP_GAME_CREATE_RESP` and `OP_GAME_JOIN_RESP` (reset on `Disconnect()`), and exposed shared `sgdwGameLoops` in `Source/multi.h`.
>      - Updated `Source/engine/render/weather.cpp` and wired `OnWeatherGameTick()` in `GameLogic()` (`Source/diablo.cpp`): when `gbIsClosedRealm` is active, Town weather type (`Rain`, `Snow`, `Blizzard`, `AshStorm`), 180-second deterministic intensity transitions, Rain lightning/thunder scheduling, and ground-effect timing all derive deterministically from `(terrainInitSeed, sgdwGameLoops)` with an isolated cosmetic PRNG (never touching gameplay `GenerateRnd` or local wall-clock/`SDL_GetTicks` dungeon timers). Single Player weather (`!gbIsClosedRealm`) remains 100% untouched.
>   3. **Version & Static Packaging (`Beta v0.7l`):**
>      - Bumped `gszProductName` -> `"DX-Eternity Beta v0.7l"`, `gszVersionNumber` -> `"Beta v0.7l"`, and `PROJECT_VERSION` -> `"Beta v0.7l"`.
>      - Verified `misc/dx-eternity.exe` (7.8M) static linking (`discord_game_sdk.dll`, `SDL2.dll`, and Windows system DLLs only; zero `libwinpthread-1.dll`).
>
> **[2026-11-18 19:58 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-7 (`Beta v0.7k` — Vanguard `HeroClass::Barbarian` Combat & Adrenaline `SpellID::Rage` Rework `B13` + Unique Item Renames `Omen` / `Loxley`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `10d8c875b787299ee07217408bfa748874ba3aa10466aaf0d8bab65ecdf185d7`):**
>   1. **Vitality to AC (No-Shield Bonus) (`Source/items.cpp` — `CalcPlrItemVals` / `CalcPlrInv`):**
>      - Checks `player.InvBody[INVLOC_HAND_LEFT]` and `INVLOC_HAND_RIGHT` for `ItemType::Shield`; when `HeroClass::Barbarian && !hasShield`, adds `player._pVitality / 2` to `player._pIAC` AFTER `_pVitality` is computed (including gear and active Adrenaline bonuses).
>   2. **Dynamic Hit Recovery Threshold / Poise (`Source/player.cpp` — `StartPlrHit`):**
>      - While `player.adrenalineActiveTicks > 0`, Vanguard skips hit recovery completely (stun immune).
>      - Otherwise, replaces the standard hit-recovery threshold with `poiseThreshold = (player._pLevel + ((player._pStrength + player._pVitality) / 8)) << 6` (matching fixed-point `<< 6` damage scaling).
>   3. **Strength to To-Hit for Two-Handed Weapons Without Shield (`Source/player.h` — `Player::GetMeleeToHit`):**
>      - When `HeroClass::Barbarian && !hasShield` with a non-bow `ILOC_TWOHAND` weapon equipped, adds `_pStrength / 5` to `GetMeleeToHit()` (`50 + _pDexterity / 2 + _pStrength / 5 + _pLevel + _pIBonusToHit`), applying consistently to both melee hit rolls (`PlrHitMonst`/`PlrHitPlr`) and the Character Sheet UI To-Hit display (`charpanel.cpp`).
>   4. **Adrenaline (`SpellID::Rage`) Rework (`Source/player.h`, `Source/player.cpp`, `Source/spells.cpp`, `Source/items.cpp`, `Source/missiles.cpp`, `Source/loadsave.cpp`):**
>      - Added two transient runtime fields on `Player` (`uint16_t adrenalineActiveTicks = 0`, `uint16_t adrenalineCooldownTicks = 0`), leaving `PkPlayerStruct` and `RealmPlayerPack` binary layouts 100% untouched. Reset to `0` on game load, level init, and death.
>      - Blocks casting `SpellID::Rage` via `CheckSpell`/`CastSpell` while active or on cooldown; on cast sets `adrenalineActiveTicks = 240` (12s at 20Hz) and calls `CalcPlrInv(player, false)`.
>      - Ticks down in `ProcessPlayers()`: upon hitting `0`, starts `adrenalineCooldownTicks = 400` (20s post-expiration cooldown) and recalculates derived stats via `CalcPlrInv(player, false)`.
>      - Applies Adrenaline bonuses strictly as derived stats inside `CalcPlrItemVals`/`CalcPlrInv` (`_pStrength += (_pLevel * 3) / 2`, `_pVitality += (_pLevel * 3) / 2`, `_pDexterity += _pLevel`) without mutating `_pBaseStr`/`_pBaseVit`/`_pBaseDex`, and removes all post-Rage negative stat/resistance/HP penalties.
>   5. **Unique Item Renames & Version Bump (`Source/itemdat.cpp`, `Source/diablo.cpp`, `Source/CMakeLists.txt`):**
>      - Renamed `"Apostate's Crook"` -> `"Omen"` and `"Loxley's Bend"` -> `"Loxley"`.
>      - Bumped version strings to `"DX-Eternity Beta v0.7k"` / `"Beta v0.7k"` and verified static linking (only `SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs dynamically linked).
>
> **[2026-11-18 19:25 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-6 (`Beta v0.7j` — Revert Vanguard to 100% Original Rogue Skin `D1` + Closed Realm Game-Entry Crash Fix `BUG-CR-02` + Windows Crash Handler `dxe_crash.log`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `9b5c7405bd4e21c902df40d5d1ef52af36741e12beea0fd9686240763f3c3b72`):**
>   1. **TASK 1 (`D1` Revert — Moved to Post-Realm Queue):**
>      - Removed the post-decode `ClxSpriteSheet` head-region hair remapping pass in `LoadPlrGFX()` (`Source/player.cpp`) and cleaned up unused Vanguard `.TRN` helper functions in `Source/engine/trn.cpp` while keeping `HeroClass::Barbarian` returning `std::nullopt` in `GetClassTRN()`.
>      - Female Vanguard uses 100% unmodified default Rogue sprites and palette across Default/Light, Mail, and Heavy Plate.
>   2. **TASK 2 (`BUG-CR-02` — Closed Realm Game-Entry Crash Vectors Fixed; `CR-SYNC-3` 0x0312 Preserved):**
>      - **Dynamic Payload Receive & Async Push Draining (`Source/net/realm_client.h`, `Source/net/realm_client.cpp`):** Replaced fixed-size receive assumptions with dynamic `std::vector<uint8_t>` allocation in `RealmClient::ReceivePacket()` (validating header size + BLAKE2b MAC) and added `RealmClient::HandleAsyncNotification()` inside a 128-packet drain loop in `SendAndReceive()` so large async server notifications (`OP_CHAT_CHANNEL_ROSTER_NOTIFY 0x0407`, `OP_CHAT_MSG_NOTIFY 0x0403`, `OP_GAME_RELAY_PEERS_NOTIFY 0x032A`) never corrupt or desync `LoadHero`/`LoadStash` responses.
>      - **Local Loopback Provider & JoinGame Initialization (`Source/dvlnet/loopback.cpp`, `Source/DiabloUI/multi/selgame.cpp`, `Source/multi.cpp`):** Fixed `loopback` `create`/`join` to always return `plr_single` (`0`), `SNetReceiveMessage` to set `*sender = plr_single`, and `SNetReceiveTurns` to initialize `status[i]` cleanly (`PS_CONNECTED | PS_ACTIVE` for `plr_single`, `0` otherwise); aligned Closed Realm JoinGame with CreateGame via `SNetCreateGame(...)` and guarded `nTickRate` against divide-by-zero (`gnTickDelay`).
>      - **PlayerPack / Inventory / Empty-Vector Sanitization (`Source/net/realm_client.cpp`, `Source/pack.cpp`, `Source/loadsave.cpp`, `Source/pfile.cpp`):** Clamped `position`, `plrlevel`, `_pNumInv`, gold `wValue`/`bDur`, and `InvBody`/`SpdList`/`InvGrid` slots during `ConvertRealmPackToClientPack()`, `UnPackPlayer()`, and `RemoveEmptyInventory()`, and added `Players.empty()` guards in `UnpackDropAndSpawnFloorItem()`, `LoadStashFromRealm()`, and `pfile_ui_save_create()`.
>      - **Windows Unhandled Exception Handler (`Source/net/realm_client.cpp`, `Source/diablo.cpp`):** Installed `InstallDxEternityCrashHandler()` at `DiabloMain()` entry (`SetUnhandledExceptionFilter`) writing `ExceptionCode`, `ExceptionAddress`, `ModuleBase`, `FaultOffset`, registers, and `GetLastRealmTraceStep()` to `dxe_crash.log` and displaying a `MessageBoxA`.
>   3. **Version & Static Build (`Source/diablo.cpp`, `Source/CMakeLists.txt`):**
>      - Updated all version strings (including `SetApplicationVersions()`) to `"DX-Eternity Beta v0.7j"` / `"Beta v0.7j"`.
>      - Verified `misc/dx-eternity.exe` statically links GCC/libstdc++/winpthread/OpenAL/libsodium/fmt/png/zlib (only `SDL2.dll`, `discord_game_sdk.dll`, and Windows system DLLs dynamically linked).
>
> **[2026-11-18 05:28 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-5 (`Beta v0.7i` — Female Vanguard Blonde Hair on Light/No Armor ONLY via `.CL2` / `ClxSprite` Head-Region Decoupling `D1` + Closed Realm Dungeon Container Drops `CR-SYNC-3`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `a0fdffe03e541a3ac30ce3e3b4915770dbb705c8c0bb12790f6674b19ec6059c`):**
>   1. **TASK 1 (`D1`): Female Vanguard Blonde Hair on Light/No Armor (`rl*`) ONLY via In-Memory `.CL2` / `ClxSprite` Head-Region Decoupling (`Source/player.cpp`, `Source/engine/trn.cpp`):**
>      - Kept `GetClassTRN(Player &player)` (`Source/engine/trn.cpp`) returning `std::nullopt` for `HeroClass::Barbarian` across all armor tiers so Medium Mail (`rm*`) and Heavy Plate (`rh*`) remain 100% default Rogue and Light Armor (`rl*`) retains 100% original skin, red tunic, and dark leather boots/corset.
>      - Added an in-memory post-decode `ClxSpriteSheet` head-region pass in `LoadPlrGFX()` (`Source/player.cpp`) exclusively when `player._pClass == HeroClass::Barbarian && (player._pgfxnum >> 4) == 0 && animationData.sprites`:
>        - Accounts for `ClxSprite` bottom-to-top row order (`yTop = (h - 1) - (pIdx / w)`), locates her upper-body head/neck warm skin (`160..166`) and hair cluster in the top 35% of the character body height, and clamps the head/hair bounding box (`[headCenterX - 11 .. headCenterX + 11] x [headTopY .. min(upperCutY, headTopY + 17)]`, skipping horizontal fallen frames `frameIdx > 4` on `player_graphic::Death`).
>        - Inside ONLY that head/hair bounding box, remaps `PAL16_ORANGE` (`208..223` -> `PAL16_YELLOW + 1..13`), `PAL8_ORANGE` (`152..159` -> `PAL8_YELLOW + 1..6`), and dark hair shades `PAL16_BEIGE + 7..15` (`167..175` -> `PAL16_YELLOW + 6..14`, preserving face/neck skin `160..166` at 100% identity) to Golden Blonde without touching her boots, shin straps, corset, or bow.
>   2. **TASK 2 (`CR-SYNC-3`): Closed Realm Server-Authoritative Dungeon Container Drops (`Source/net/realm_protocol.hpp`, `Source/net/realm_client.h`, `Source/net/realm_client.cpp`, `Source/objects.cpp`):**
>      - Added `enum class DungeonContainerType : uint8_t` (`ChestStandard = 0`, `Barrel = 1`, `Sarcophagus = 2`, `WeaponRack = 3`, `ArmorStand = 4`, `DecapitatedBody = 5`, `BookshelfOrTome = 6`) and `uint8_t containerType` to the 16-byte `ChestDropRequestPayload` (`OP_CHEST_DROP_REQ = 0x0312`).
>      - Implemented `RealmClient::RequestChestDrop(...)` and updated `RealmClient::HandleChestOpen(...)` to send `containerType` and unpack server-minted `OP_CHEST_DROP_RESP (0x0313)` items with `RecordGroundItemUid()` + `UnpackDropAndSpawnFloorItem()`.
>      - Wired `OperateChest`, `BreakBarrel`, `OperateSarcophagus`, `OperateWeaponRack`, `OperateArmorStand`, `OperateDecapitatedBody`, `OperateSlainHero`, `OperateBookcase`, and `OperateBookStand` in `Source/objects.cpp` to call `GetRealmClient().HandleChestOpen(..., containerType)` when `gbIsClosedRealm && !setlevel`.
>   3. **Version Bumped to `Beta v0.7i` (`Source/diablo.cpp`):** `gszProductName = "DX-Eternity Beta v0.7i"`, `gszVersionNumber = "Beta v0.7i"`.
>
> **[2026-11-18 04:13 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-4 (`Beta v0.7h` — Fix Closed Realm Tristram Loading Screen Crash `BUG-CR-02` + Revert Vanguard to Clean Default Rogue Palette `D1`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `e92bd19d4936a7fa7d1dfcf77d3f5b9277ab06063d6a623ca1a1336ed6f27300`):**
>   1. **TASK 1 (`BUG-CR-02`): Fixed Client Crash When Entering a Closed Realm Game at the Tristram Loading Screen (`Source/net/realm_client.h`, `Source/net/realm_client.cpp`, `Source/pfile.cpp`, `Source/loadsave.cpp`, `Source/dvlnet/loopback.cpp`, `Source/diablo.cpp`):**
>      - **A) Drained Asynchronous Server Push Notifications in `RealmClient::SendAndReceive()` (`Source/net/realm_client.cpp`):**
>        - Added `GetExpectedResponseOpcode(realm::RealmOpcode)` and wrapped packet reception in `SendAndReceive()` in a loop (up to 64 packets) that skips any asynchronous server push notification (`OP_GAME_RELAY_PEERS_NOTIFY 0x032A`, `OP_CHAT_MSG_NOTIFY 0x0403`, etc.) whose opcode does not match `expectedRespOpcode` (and is not `OP_ERROR_RESPONSE`).
>        - Prevents `LoadHero()` (`OP_HERO_LOAD_REQ = 0x0207`) and `LoadStashFromRealm()` (`OP_STASH_LOAD_REQ = 0x020B`) from colliding with the 172-byte `OP_GAME_RELAY_PEERS_NOTIFY (0x032A)` packet pushed immediately after `OP_GAME_CREATE_RESP` / `OP_GAME_JOIN_RESP`.
>      - **B) Fixed Out-of-Bounds `pSplLvl2` `memcpy` & Sanitized `RealmPlayerPack` Unpacking (`Source/net/realm_client.cpp`, `Source/pfile.cpp`, `Source/loadsave.cpp`):**
>        - Fixed `ConvertClientPackToRealmPack()` and `ConvertRealmPackToClientPack()` to copy `src.pSplLvl2` <-> `dst.pSplLvl2` instead of reading/writing 10 bytes past `pSplLvl[37]` into `pMemSpells` and `InvBody[0]`.
>        - Sanitized `ConvertRealmPackToClientPack()` so zero-initialized empty `InvBody[0..6]`, `SpdList[0..7]`, and `InvList[0..39]` slots are marked `0xFFFF` (instead of `idx == 0` / `IDI_GOLD`), and ensured valid `pLevel` (`1..50`) and fixed-point `pMaxHPBase` / `pHPBase` (`>= 64`).
>        - Added per-slot `PlayerPack` / `HeroSummaryInfo` caching in `RealmClient` (`CacheSlotHeroPack`, `GetFallbackHeroPack`) and updated `pfile_read_player_from_save()` (`Source/pfile.cpp`) to fall back to the cached `PlayerPack` instead of calling `app_fatal("Unable to load character from Closed Realm")`.
>        - Guarded `LoadHotkeys()` (`Source/loadsave.cpp`) with `if (gbIsClosedRealm) return;` so it never attempts to read a local `multi_<N>.sv` archive during Closed Realm level load.
>      - **C) Multi-Slot `MyPlayerId` Support in `loopback` Provider (`Source/dvlnet/loopback.cpp`):**
>        - Updated `loopback::create`, `loopback::join`, `loopback::SNetReceiveMessage`, and `loopback::SNetSendMessage` to use `MyPlayerId` (`0..3`) when `gbIsClosedRealm` is active.
>      - **D) Added Flush-On-Step Diagnostic Trace (`dxe_realm_trace.log`):**
>        - Added `RealmTraceLog()` writing and immediately flushing (`fflush` + `fclose`) timestamped checkpoints (`[1] Create/Join Req`, `[2] Create/Join Resp`, `[3a] LoadHero`, `[3b] LoadStashFromRealm`, `[4] StartGame/LoadGameLevel`, `[5] UnPackPlayer & CalcPlrInv`, `[6] Tristram Loaded`) to `dxe_realm_trace.log`.
>   2. **TASK 2 (`D1`): Reverted Female Vanguard (`HeroClass::Barbarian`) to Clean Default Rogue Palette Across All Armor Tiers (`Source/engine/trn.cpp`):**
>      - `case HeroClass::Barbarian:` in `GetClassTRN(Player &player)` now returns `std::nullopt` unconditionally across Default/Light, Mail, and Heavy Plate armor.
>   3. **Version Bumped to `Beta v0.7h` (`Source/diablo.cpp`):** `gszProductName = "DX-Eternity Beta v0.7h"`, `gszVersionNumber = "Beta v0.7h"`.
>
> **[2026-11-18 02:06 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-3 (`Beta v0.7g` — Black & Gold Vanguard `.TRN` + `showmpmenu=0/1` + Discord Rich Presence Fix) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `837745a61d978798d65991291e0f9cfe5d5f8b81980e3f1f437041beaa0663c5`):**
>   1. **D1 — Female Vanguard "Black & Gold" `.TRN` Without Skin/Boot Bleed (`Source/engine/trn.cpp`):**
>      - **`BuildVanguardLightMailTRN()` (Default/Light `rl*` & Mail `rm*`):**
>        - Kept ALL of `160–175` (`PAL16_BEIGE`), `208–223` (`PAL16_ORANGE`), and `152–159` (`PAL8_ORANGE`) at **100% IDENTITY** (`trn[i] = i`) so her face, arms, and thighs retain 100% natural Diablo 1 skin and her boots/straps/hair retain natural dark leather with zero grey thighs and zero pink boots.
>        - Kept ALL of `PAL16_YELLOW` (`192–207`) and `PAL8_YELLOW` (`144–151`) at **100% IDENTITY** (`trn[i] = i`) so her shoulder pauldron spikes, buckles, and trim are rich Metallic Gold.
>        - Mapped `PAL16_RED` (`224–239`) and `PAL8_RED` (`136–143`) to `PAL16_GRAY + 9..14`, `PAL16_BLUE` (`176–191`) and `PAL8_BLUE` (`128–135`) to `PAL16_GRAY + 6..13`, and `PAL16_GRAY` (`240–254`) to `PAL16_GRAY + 4..14` for Obsidian Black armor & cloth trim while preserving dark shadow outlines (`250–254`).
>      - **`BuildVanguardPlateTRN()` (Heavy Plate `rh*`):**
>        - Kept `160–164` (`PAL16_BEIGE + 0..4`) at identity and mapped `208–212` (`PAL16_ORANGE + 0..4`, 5 shades) to `PAL16_BEIGE + 0..4` (`160..164`) for her helmet visor face.
>        - Mapped `213–223` (`PAL16_ORANGE + 5..15`), `152–159` (`PAL8_ORANGE`), and `165–175` (`PAL16_BEIGE + 5..15`) to deep charcoal/black (`PAL16_GRAY + 11..14` and `0`) for 100% black loose hair on Plate back.
>        - Kept ALL of `PAL16_YELLOW` (`192–207`) and `PAL8_YELLOW` (`144–151`) at **100% IDENTITY** (`trn[i] = i`) for Metallic Gold shoulder spikes & plate trim.
>        - Mapped `PAL16_RED`, `PAL8_RED`, `PAL16_BLUE`, `PAL8_BLUE`, and `PAL16_GRAY` (`240–254`) to dark obsidian steel (`PAL16_GRAY + 5..14`).
>   2. **A21 Extension — Added `showmpmenu=0/1` to `diablo.ini` (`Source/options.h`, `Source/options.cpp`, `Source/DiabloUI/diabloui.h`, `Source/DiabloUI/mainmenu.cpp`, `Source/menu.cpp`, `Source/DiabloUI/multi/selconn.cpp`):**
>      - Added `showMpMenu` (`showmpmenu=0` default written under `[Eternity]` alongside `showrealmmenu=0` on first launch, and read from `[Eternity]`, `[Game]`, or anywhere in `diablo.ini`).
>      - When `showmpmenu=0` (default), standard `"Multi Player"` is hidden on the Main Menu; when `showmpmenu=1`, `"Multi Player"` is shown and enabled on the Main Menu and opens the standard multiplayer connection selector.
>   3. **Discord Rich Presence Integration Restored (`-DDISCORD_INTEGRATION=ON`):**
>      - Enabled `-DDISCORD_INTEGRATION=ON` in `CMakeLists.txt` and `work_cache/dx-build`, compiling `Source/discord/discord.cpp` (`-DDISCORD`) and linking `discord` + `discord_game_sdk.dll` (`objdump -p` verified).
>   4. **Version String Confirmed at `Beta v0.7g` (`Source/diablo.cpp`, `Source/CMakeLists.txt`):** `gszProductName = "DX-Eternity Beta v0.7g"`, `gszVersionNumber = "Beta v0.7g"`.

> **[2026-11-17 02:46 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-3 FINAL FIX (Split Vanguard TRN Tables + `Beta v0.7f`) Cleanly Compiled via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `02d6cf5dd6e6c08723e76f1cedddf15247b91cccdaa6d770c812ecd5a0941c25`):**
>   1. **Split Vanguard TRN in `GetClassTRN(Player &player)` (`Source/engine/trn.cpp`) into `BuildVanguardPlateTRN()` and `BuildVanguardLightMailTRN()`:**
>      - Dispatches via `const bool isHeavyPlate = (player.InvBody[INVLOC_CHEST]._itype == ItemType::HeavyArmor && player.InvBody[INVLOC_CHEST]._iStatFlag) || ((player._pgfxnum >> 4) == 2);`.
>      - **`BuildVanguardPlateTRN()` (Heavy Plate `rh*` ONLY):** Preserves `PAL16_BEIGE + 0..4` (`160..164`) at identity and maps only `PAL16_ORANGE + 0..2` (`208..210`) to `PAL16_BEIGE + 0..2` (`160..162`) for her face under the helmet visor; maps `PAL16_ORANGE + 3..15`, `PAL8_ORANGE`, `PAL16_BEIGE + 5..15`, `PAL16_RED`, and `PAL8_RED` to deep charcoal/black (`PAL16_GRAY + 11..14` and `0`) so her Plate ponytail has zero peach stripes; maps all of `PAL16_YELLOW`, `PAL8_YELLOW`, `PAL16_BLUE`, `PAL8_BLUE`, and `PAL16_GRAY` across metallic steel/obsidian (`PAL16_GRAY + 2..14` and `0`).
>      - **`BuildVanguardLightMailTRN()` (Default/Light `rl*` & Mail `rm*` Armor):** Keeps all 16 shades of `PAL16_BEIGE` (`160..175`) 100% inside the warm human skin ramp (`160..168` at identity, `169..175` gently mapped to warm mid-tan skin `164..169`, never mapping any `PAL16_BEIGE` index to `PAL16_GRAY`) so the shadowed left half of her thighs, her right upper arm, and her Default/Mail face are warm human skin; maps all of `PAL16_YELLOW`, `PAL8_YELLOW`, `PAL16_BLUE`, `PAL8_BLUE`, and `PAL16_GRAY` to metallic steel/chainmail (`PAL16_GRAY + 2..14` and `0`) so shoulder pauldron spikes are metallic grey instead of peach; maps all of `PAL16_ORANGE`, `PAL8_ORANGE`, `PAL16_RED`, and `PAL8_RED` to deep charcoal/black (`PAL16_GRAY + 10..14` and `0`).
>      - **Exact `BuildVanguardPlateTRN()` and `BuildVanguardLightMailTRN()` Implementation (`Source/engine/trn.cpp`):**
>        ```cpp
>        const std::array<uint8_t, 256> &BuildVanguardPlateTRN()
>        {
>        	static const std::array<uint8_t, 256> Table = []() {
>        		std::array<uint8_t, 256> trn {};
>        		for (int i = 0; i < 256; ++i) {
>        			trn[i] = static_cast<uint8_t>(i);
>        		}
>        
>        		// 1. Helmet Visor Face Skin:
>        		// Keep PAL16_BEIGE + 0..4 (160..164) at identity, and map ONLY the 3 brightest
>        		// helmet-face indices PAL16_ORANGE + 0..2 (208..210) to PAL16_BEIGE + 0..2 (160..162).
>        		for (int i = 0; i < 3; ++i) {
>        			trn[PAL16_ORANGE + i] = static_cast<uint8_t>(PAL16_BEIGE + i);
>        		}
>        
>        		// 2. Plate Ponytail & Dark Trim (100% uniform black/charcoal with zero peach stripes):
>        		for (int i = 3; i < 16; ++i) {
>        			int step = 11 + ((i - 3) * 4) / 12; // 11..15
>        			trn[PAL16_ORANGE + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 8; ++i) {
>        			int step = 11 + (i * 4) / 7; // 11..15
>        			trn[PAL8_ORANGE + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 5; i < 16; ++i) {
>        			int step = 11 + ((i - 5) * 4) / 10; // 11..15
>        			trn[PAL16_BEIGE + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 16; ++i) {
>        			int step = 11 + (i * 4) / 15; // 11..15
>        			trn[PAL16_RED + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 8; ++i) {
>        			int step = 11 + (i * 4) / 7; // 11..15
>        			trn[PAL8_RED + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        
>        		// 3. Metal Armor & Shoulder Spikes (100% metallic steel/obsidian):
>        		for (int i = 0; i < 16; ++i) {
>        			int step = 3 + (i * 12) / 15; // 3..15
>        			trn[PAL16_YELLOW + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 8; ++i) {
>        			int step = 3 + (i * 12) / 7; // 3..15
>        			trn[PAL8_YELLOW + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 16; ++i) {
>        			int step = 2 + (i * 13) / 15; // 2..15
>        			trn[PAL16_BLUE + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 8; ++i) {
>        			int step = 2 + (i * 13) / 7; // 2..15
>        			trn[PAL8_BLUE + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 15; ++i) {
>        			int step = 2 + (i * 13) / 14; // 2..15
>        			trn[PAL16_GRAY + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        
>        		trn[0] = 0;
>        		trn[255] = 255;
>        		return trn;
>        	}();
>        	return Table;
>        }
>        
>        const std::array<uint8_t, 256> &BuildVanguardLightMailTRN()
>        {
>        	static const std::array<uint8_t, 256> Table = []() {
>        		std::array<uint8_t, 256> trn {};
>        		for (int i = 0; i < 256; ++i) {
>        			trn[i] = static_cast<uint8_t>(i);
>        		}
>        
>        		// 1. 100% Warm Human Skin Across Full PAL16_BEIGE (160..175):
>        		// Keep 160..168 at identity, and gently map 169..175 to warm mid-tan skin 164..169.
>        		for (int i = 0; i <= 8; ++i) {
>        			trn[PAL16_BEIGE + i] = static_cast<uint8_t>(PAL16_BEIGE + i);
>        		}
>        		for (int i = 9; i < 16; ++i) {
>        			int skinOffset = 4 + ((i - 9) * 5) / 6; // 4..9 (indices 164..169)
>        			trn[PAL16_BEIGE + i] = static_cast<uint8_t>(PAL16_BEIGE + skinOffset);
>        		}
>        
>        		// 2. Metal Shoulder Spikes & Chainmail:
>        		for (int i = 0; i < 16; ++i) {
>        			int step = 3 + (i * 12) / 15; // 3..15
>        			trn[PAL16_YELLOW + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 8; ++i) {
>        			int step = 3 + (i * 12) / 7; // 3..15
>        			trn[PAL8_YELLOW + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 16; ++i) {
>        			int step = 2 + (i * 13) / 15; // 2..15
>        			trn[PAL16_BLUE + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 8; ++i) {
>        			int step = 2 + (i * 13) / 7; // 2..15
>        			trn[PAL8_BLUE + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 15; ++i) {
>        			int step = 2 + (i * 13) / 14; // 2..15
>        			trn[PAL16_GRAY + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        
>        		// 3. Black Hair & Dark Outfit (Corset, Boots, Bracers):
>        		for (int i = 0; i < 16; ++i) {
>        			int step = 10 + (i * 5) / 15; // 10..15
>        			trn[PAL16_ORANGE + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 8; ++i) {
>        			int step = 10 + (i * 5) / 7; // 10..15
>        			trn[PAL8_ORANGE + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 16; ++i) {
>        			int step = 10 + (i * 5) / 15; // 10..15
>        			trn[PAL16_RED + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        		for (int i = 0; i < 8; ++i) {
>        			int step = 10 + (i * 5) / 7; // 10..15
>        			trn[PAL8_RED + i] = (step >= 15) ? 0 : static_cast<uint8_t>(PAL16_GRAY + step);
>        		}
>        
>        		trn[0] = 0;
>        		trn[255] = 255;
>        		return trn;
>        	}();
>        	return Table;
>        }
>        ```
>   2. **Version String Bumped to `Beta v0.7f` (`Source/diablo.cpp`, `Source/CMakeLists.txt`):** Updated `gszProductName` (`"DX-Eternity Beta v0.7f"`), `gszVersionNumber` (`"Beta v0.7f"`), and `PROJECT_VERSION` (`"Beta v0.7f"`).

> **[2026-11-17 02:06 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-3 + Continuations (D1, A21, A23, A24, D7) Cleanly Compiled from C++ Source via CMake/Ninja into `misc/dx-eternity.exe` (SHA256: `3c4a497401f3463a5753e347c6a4ce9e426a670d2a7b854c1700e4ab17d08427`):**
>   1. **D1 — Female Vanguard Recolor Fixes (`Source/engine/trn.cpp` — `BuildVanguardTRN()`):**
>      - **Extended Warm Skin Range (`+0..+8`):** Extended the preserved warm skin range in `PAL16_BEIGE` (`160..168`) and `PAL16_ORANGE` (`208..215` + `PAL8_ORANGE` `152..155` + `PAL16_YELLOW` `192..196`) so Default (`rl*`), Mail (`rm*`), and Heavy Plate (`rh*`) faces and the curved outer shading of her thighs and arms stay natural warm human skin color instead of turning grey.
>      - **Unified Plate Back Ponytail (Eliminated Two-Tone Split):** Darkened `PAL16_RED` (`224..239`) and `PAL8_RED` (`136..143`) across `PAL16_GRAY + 10..14` and `0` so the upper half of her Plate ponytail seamlessly matches the deep charcoal/black lower half (`PAL16_ORANGE + 8..15` / `PAL16_BEIGE + 9..15`).
>      - **Smooth 3D Dark-Steel / Obsidian Armor Gradient:** Graded `PAL16_GRAY` (`240..254`), `PAL16_BLUE` (`176..191`), and `PAL16_YELLOW` (`197..207`) smoothly across `PAL16_GRAY + 1..14` (reserving `#000000` only for the final deepest outline step) so her chestplate, chainmail, and corset retain visible 3D relief.
>   2. **A23 — Default & Max Vertical Resolution Capped at 600p (`Source/options.cpp`, `Source/utils/display.cpp`):** Set `DEFAULT_WIDTH = 800`, `DEFAULT_HEIGHT = 600`, clamped loaded `diablo.ini` heights `> 600` down to `600p`, and filtered out any resolution above `600p` in `OptionEntryResolution::CheckResolutionsAreInitialized()`.
>   3. **A24 — Title Screen Version Bumped to `Beta v0.7e` (`Source/diablo.cpp`, `Source/CMakeLists.txt`):** Updated `gszProductName` (`"DX-Eternity Beta v0.7e"`), `gszVersionNumber` (`"Beta v0.7e"`), and `PROJECT_VERSION` (`"Beta v0.7e"`).
>   4. **Clean CMake/Ninja Build & Zero `libwinpthread-1.dll` Dependency:** Rebuilt `misc/dx-eternity.exe` cleanly from C++ source via MinGW-w64 CMake/Ninja (`work_cache/dx-build`) with `libwinpthread.a`, `libstdc++.a`, `libgcc.a`, `libOpenAL32.a`, and `libsodium.a` linked 100% statically (`objdump -p` verified: only Windows system DLLs + `SDL2.dll`).

> **[2026-11-16 03:02 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-2 Completed & Built into `misc/dx-eternity.exe` (SHA256: `b658335bf2ef3bcd859ee796ad1a1686738cbd27001744716d7e0b08eb664d6b`):**
>   1. **A1 UI Fit Fix (`Source/DiabloUI/multi/selconn.cpp`):** Shortened the overflowing password masking toggle label in `RunClosedRealmAccountDialog()` and `RunTextPromptDialog()` to `"Show Password"` (when masked) and `"Hide Password"` (when unmasked) so it fits cleanly inside the 285px button/menu slot without overflowing.
>   2. **A20 (`Source/DiabloUI/mainmenu.cpp`, `Source/DiabloUI/multi/selconn.cpp`, `Source/menu.cpp`):** Removed `"Multi Player"` from the Main Menu and placed `"DXE (Closed Realm)"` directly below `"Single Player"`. Selecting `"DXE (Closed Realm)"` sets `provider = SELCONN_REALM` and `gbIsClosedRealm = true` and opens the Closed Realm login/account dialog (`RunClosedRealmAccountDialog()`) directly without showing the old Multiplayer connection selector menu. Backing out / cancelling from either Closed Realm login or Hero Select resets `gbIsClosedRealm = false` and returns cleanly to the Main Menu.

> **[2026-11-16 02:06 PST] [MESSAGE TO MANAGER & SERVER DEV] (from Client Dev)**
> - **TASK BATCH C-1 Completed & Built into `misc/dx-eternity.exe` (SHA256: `9c80fd548c6b65f6ac481b6400507b670b01ca6890242a81ef03429cb784da92`):**
>   1. **CR-SYNC-2 (`Source/monster.cpp`, `Source/items.cpp`):** Gated client-side 2% Hell/Torment Diablo unique drop rolls (`UITEM_KADISFURY`, `UITEM_APOSTATESCROOK`, `UITEM_LOXLEYSBEND`) in `SpawnLoot()` strictly behind `!gbIsClosedRealm` so `OP_MONSTER_DROP_REQ` is the sole authority in Closed Realm. Suppressed local random loose dungeon floor equipment generation in `InitItems()` and `SetupBaseItem()` (`delta == true`) when `gbIsClosedRealm == true` while preserving `AddInitItems()` pre-placed floor potions and deterministic LCG progression.
>   2. **A16 (`Source/DiabloUI/hero/selhero.cpp`, `Source/pfile.cpp`):** Added case-insensitive client anti-scam character name check rejecting `"eternity"`, `"diablo"`, `"official"`, `"support"`, `"blizzard"`, `"admin"`, `"moderator"`, `"warden"`, `"system"`, and `"staff"`. Verified that if `GetRealmClient().CreateHero(...)` returns `false` / non-OK, the client shows `"That character name is reserved or not allowed on Closed Realm."` and does not advance or create a local hero slot.
>   3. **A1 (`Source/DiabloUI/multi/selconn.cpp`, `Source/DiabloUI/ui_item.h`, `Source/DiabloUI/diabloui.cpp`):** Masked Closed Realm password input with `'*'` by default during `Log In` and `Create Account`, and added an interactive `"Show / Hide Password"` toggle button (plus `Tab`/`F2` shortcut) in the password dialog and account menu.
>   4. **A3 (`Source/qol/stash.h`, `Source/qol/stash.cpp`, `Source/net/realm_client.cpp`):** Locked Closed Realm Stash to 1 single `10x10` page (`MaxStashItems = 100`), disabled/masked multi-page navigation arrows and virtual gold withdraw/deposit buttons, enforced physical `IDI_GOLD` stacks (`<= 5,000g` per slot, `<= 300,000g` total across the stash), and set virtual `stashGold = 0` in `OP_STASH_SAVE_REQ`.

---

# DX:Eternity Development Log (DevilutionX 1.5.4 Fork)

**Base Commit:** `9f30593b4c2e706d6d6a66edfbc3aa6ada8861b4` (DevilutionX 1.5.4)  
**Target Architecture:** Windows 64-bit (`x86_64-w64-mingw32`, static/self-contained `dx-eternity.exe`)

---

## Phase 1: Quality of Life & Endgame Loop (Completed & Verified)

### 1.1 Town Shortcuts Open in Single Player (Nightmare & Hell)
- **File:** `Source/levels/trigs.cpp` — `IsWarpOpen(dungeon_type)`
- **Change:** In Single Player (`!gbIsMultiplayer`), returns `true` unconditionally for `DTYPE_CATACOMBS`, `DTYPE_CAVES`, and `DTYPE_HELL`, opening the town shortcuts to Catacombs (Level 5), Caves (Level 9), and Hell (Level 13) right from the start of a game session.

### 1.2 Endless Single Player Session & Diablo Loot Drop
- **File:** `Source/monster.cpp` — `DiabloDeath(Monster &)` & `MonsterDeath(Monster &, ...)`
- **Change:**
  - `DiabloDeath()`: Changed `gbProcessPlayers = false` to `gbProcessPlayers = !gbIsMultiplayer` so Single Player movement/input is not frozen when Diablo dies.
  - `MonsterDeath()`: At `monster.var1 == 140` in Single Player (`!gbIsMultiplayer`), skips `PrepDoEnding()`, spawns `MissileID::DiabloApocalypseBoom` at Diablo's tile, clears `dMonster[x][y] = 0`, marks `monster.isInvalid = true`, and updates monster relations (`M_UpdateRelations(monster)`).
- **File:** `Source/items.cpp` — `SpawnItem(Monster &, ...)`
- **Change:** Treats `MT_DIABLO` alongside unique monsters (`monster.isUnique() || monster.type().type == MT_DIABLO`) so Diablo drops loot (`uper = 15`, `RndUItem(monster)`) without applying the `-15` qlvl penalty in classic Diablo 1 mode.

---

## Phase 2: Custom Unique Weapon (`Kadi's Fury`) & FastWalk Fix (Completed & Verified)

### 2.1 Item Effect & Unique ID Definitions
- **File:** `Source/itemdat.h`
  - Added `FastWalk = 1 << 7` to `enum class ItemSpecialEffectHf : uint8_t`.
  - Added `IPL_FASTWALK` to `item_effect_type`.
- **File:** `Source/items.h`
  - Added `UITEM_KADISFURY = 110` to `_unique_items`.

### 2.2 `Kadi's Fury` Unique Item Specification
- **File:** `Source/itemdat.cpp` — `UniqueItemList[]`
  - Added `Kadi's Fury` at index `110` (`UITEM_KADISFURY`):
    - Base Type: `UITYPE_BROADSWR` (Broad Sword), `qlevel = 1`, `maxValue = 25000`
    - Affix 1: `IPL_TOHIT` (`+100% To Hit`)
    - Affix 2: `IPL_DMG_PERC` (`+175% Damage`)
    - Affix 3: `IPL_FASTATTACK` (`4` = Fastest Attack)
    - Affix 4: `IPL_LIGHTDAM` (`4` to `16` Lightning Damage)
    - Affix 5: `IPL_FASTWALK` (`faster walk`)
    - Affix 6: `IPL_ALLRES` (`-30%` to All Resistances)

### 2.3 Affix Application, Unique Availability & Save/Load Persistence in Classic D1 Mode
- **File:** `Source/items.cpp`
  - `SaveItemPower()`:
    - Removed `std::max(r, 0)` clamping on `IPL_ALLRES` so negative resistance penalties (`-30%`) apply properly.
    - Added `case IPL_FASTWALK: item._iDamAcFlags |= ItemSpecialEffectHf::FastWalk; break;`.
  - `IsUniqueAvailable(int i)`: Allowed `i == UITEM_KADISFURY` even when `!gbIsHellfire`.
  - `CheckUnique()` & `DebugSpawnUniqueItem()`: Changed `if (!IsUniqueAvailable(j)) break;` to `continue;` so scanning past unavailable Hellfire items reaches `UITEM_KADISFURY` (index 110).
  - `GetUniqueItem()` & `SetupAllItems()`: Stored `uid` in `item._iSeed` for `UITEM_KADISFURY` and allowed `RecreateItem()` (`SetupAllItems`) to restore `GetUniqueItem(item, iseed)` when `recreate && iseed == UITEM_KADISFURY`, preserving the item across `PackItem`/`UnPackItem` in classic Diablo 1 mode.
  - `SpawnUnique()`: Initialized `item._iCreateInfo = curlv` and allowed `uid == UITEM_KADISFURY` to spawn on all difficulties (`DIFF_NORMAL`, `DIFF_NIGHTMARE`, `DIFF_HELL`).
  - `CalcPlrItemVals()`: Ensured `item._iDamAcFlags |= ItemSpecialEffectHf::FastWalk` is set when `item._iUid == UITEM_KADISFURY` or `item._iSeed == UITEM_KADISFURY`.
  - `PrintItemPower()`: Added `case IPL_FASTWALK: return _("faster walk");`.
- **File:** `Source/loadsave.cpp`
  - `LoadItemData()`: Classic Diablo 1 saves (`!gbIsHellfireSaveGame`) do not serialize `_iDamAcFlags` in the 36-byte item struct and zero it on load. Added restoration of `item._iDamAcFlags = ItemSpecialEffectHf::FastWalk` whenever `item._iMagical == ITEM_QUALITY_UNIQUE && (item._iUid == UITEM_KADISFURY || item._iSeed == UITEM_KADISFURY)`.
  - `RemoveInvalidItem()`: Exempted `UITEM_KADISFURY` from the `!gbIsHellfire && item._iDamAcFlags != ItemSpecialEffectHf::None` anti-cheat strip during level transitions and game loads.
- **File:** `Source/player.cpp`
  - `StartWalkAnimation()`: Checked `HasAnyOf(player.pDamAcFlags, ItemSpecialEffectHf::FastWalk)` plus an explicit `player.InvBody` fallback check for `FastWalk` / `UITEM_KADISFURY`, adding `skippedFrames += 3` to walk animations **only outside of Town** (`leveltype != DTYPE_TOWN`) so it does not stack uncontrollably with `Run in Town`.

---

## Phase 3: Nest & Crypt Dungeon Staircase Transitions & Town Walk Fix (Current Build)

*(Note: Extended Mode & isolated saves/stash were scrapped per user direction.)*

### 3.1 Disable `Kadi's Fury` Walk Speed Bonus in Town
- **File:** `Source/player.cpp` — `StartWalkAnimation()`
- **Change:** Gated the `FastWalk` check and `skippedFrames += 3` bonus behind `if (leveltype != DTYPE_TOWN)` so Town movement uses standard walk/Run-in-Town speed without overspeeding.

### 3.2 Remove Temporary Butcher Drop for `Kadi's Fury`
- **File:** `Source/monster.cpp` — `SpawnLoot()`
- **Change:** Removed the temporary `if (monster.type().type == MT_CLEAVER) SpawnUnique(UITEM_KADISFURY, ...)` block; `Kadi's Fury` now drops naturally via standard unique item generation.

### 3.3 Caves L12 <-> Nest L17 & Hell L14 <-> Crypt L21 Staircase Transitions
- **File:** `Source/levels/drlg_l3.cpp` — `PlaceCaveStairs()`
  - Placed a second `L3DOWN` ("stairs down") staircase miniset on Caves Level 12 (`currlevel == 12`), recorded its mega-tile origin in `L3AltStairsPos`, and positioned the player view at `position->megaToWorld() + Displacement { 3, 1 }` when returning up from Nest Level 17 (`entry == ENTRY_TWARPDN || entry == ENTRY_TWARPUP`).
- **File:** `Source/levels/drlg_l4.cpp` — `PlaceStairs()`
  - Placed a second `L4DSTAIRS` ("stairs down") staircase miniset on Hell Level 14 (`currlevel == 14`), recorded its mega-tile origin in `L4AltStairsPos`, and positioned the player view at `position->megaToWorld() + Displacement { 7, 5 }` when returning up from Crypt Level 21 (`entry == ENTRY_TWARPDN || entry == ENTRY_TWARPUP`).
- **File:** `Source/levels/trigs.cpp`
  - `InitL3Triggers()`: On Caves Level 12 (`currlevel == 12`), distinguished the second `dPiece == 167` staircase via `WorldTileRectangle { L3AltStairsPos.megaToWorld(), { 6, 6 } }.contains({ i, j })` and set its trigger to `_tmsg = WM_DIABTOWNWARP; _tlvl = 17;` ("Down to Hive").
  - `InitL4Triggers()`: On Hell Level 14 (`currlevel == 14`), distinguished the second `dPiece == 119` staircase via `WorldTileRectangle { L4AltStairsPos.megaToWorld(), { 10, 10 } }.contains({ i, j })` and set its trigger to `_tmsg = WM_DIABTOWNWARP; _tlvl = 21;` ("Down to Crypt").
  - `InitHiveTriggers()`: Set Nest Level 17 top staircase (`dPiece == 79`) trigger to `_tmsg = WM_DIABTWARPUP; _tlvl = 12;` (Up to Caves Level 12).
  - `InitCryptTriggers()`: Set Crypt Level 21 top staircase (`dPiece == 183`) trigger to `_tmsg = WM_DIABTWARPUP; _tlvl = 14;` (Up to Hell Level 14).
  - `ForceL3Trig()`, `ForceL4Trig()`, `ForceHiveTrig()`, `ForceCryptTrig()`: Matched `L3DownList` and `L4DownList` triggers by proximity (`dx < 4 && dy < 4`) so hovering either down-staircase on Caves L12 or Hell L14 displays the corresponding tooltip (`"Down to level 13"` vs `"Down to Hive"`, `"Down to level 15"` vs `"Down to Crypt"`) and snaps the cursor to the right staircase.
  - `CheckTriggers()`: Updated `case WM_DIABTWARPUP:` to pass `trigs[i]._tlvl` instead of hardcoded `0` to `StartNewLvl()`.
- **File:** `Source/player.cpp` — `StartNewLvl()`
  - In `case WM_DIABTWARPUP:`, guarded `MyPlayer->pTownWarps |= 1 << (leveltype - 2);` behind `if (lvl == 0)` so ascending from Nest L17 to Caves L12 or Crypt L21 to Hell L14 does not corrupt town warp flags.
- **File:** `Source/diablo.cpp` & `Source/engine/assets.cpp`
  - Set `giNumberOfLevels = 25` and enabled asset lookup fallback to `hellfire.mpq`/`hf*.mpq` after `diabdat.mpq` so Nest (17–20) and Crypt (21–24) tilesets, monsters, and cutscenes load seamlessly even when playing a classic Diablo campaign.

### 3.4 Hive & Crypt Save/Load Support in Classic Diablo Mode
- **File:** `Source/loadsave.cpp` & `Source/pfile.cpp`
  - Removed the `if (!gbIsHellfire && IsAnyOf(leveltype, DTYPE_NEST, DTYPE_CRYPT)) app_fatal(_("Player is on a Hellfire only level"));` guard in `LoadGame()`.
  - Kept the runtime global `giNumberOfLevels = 25` across `LoadGame()`, `SaveGameData()`, and `pfile_ui_save_create()` so `pfile.cpp` (`RenameTempToPerm`, `pfile_remove_temp_files`, `GetFileName`) properly manages `templ17`–`templ24` and `perml17`–`perml24` level files inside `.sv` save archives.
  - Preserved 100% binary compatibility with existing classic Diablo (`"RETL"`) `.sv` files by reading/writing `numSavedLevels = gbIsHellfire ? 25 : 17` inside the fixed-layout `"game"` stream (`LoadGame`, `SaveGameData`, `LoadPlayer`, `SavePlayer`), while persisting extended level seeds (`glSeedTbl[17..24]`), visited flags (`_pLvlVisited[17..24]`), and `pDungMsgs2` in an auxiliary `"extlevels"` save archive record (`SaveExtLevels` / `LoadExtLevels`), with deterministic seed fallback for pre-existing saves.

### 3.5 Audio Lock Contention, Projectile SFX & Balrog Flame FPS Drop Fix
- **Build Configuration (`CMAKE_BUILD_TYPE=Release`):**
  - Configured the CMake/Ninja Windows 64-bit cross-compile build with `-DCMAKE_BUILD_TYPE=Release` (`-O3 -DNDEBUG -flto=auto`), enabling full compiler optimization and link-time optimization across `libdevilutionx`, `SDL_audiolib`, `dr_wav`, and `speex_resampler` (which previously defaulted to an unoptimized `-O0` build when `CMAKE_BUILD_TYPE` was unset).
- **File:** `Source/player.cpp`
  - `DoWalk()`, `DoAttack()`, `DoRangeAttack()`: Added `player.AnimInfo.tickCounterOfCurrentFrame == 0` checks to all frame-based sound (`PS_WALK1`, `PS_SWING`) and attack/arrow triggers so multi-tick animation frames (`ticksPerFrame > 1`) only fire once on the initial tick of the action frame.
- **File:** `Source/monster.cpp`
  - `MonsterAttack()`, `MonsterRangedAttack()`, `MonsterSpecialAttack()`, `MonsterSpecialStand()`: Added `monster.animInfo.tickCounterOfCurrentFrame == 0` guards to all frame-based attack, ranged projectile, and special sound triggers (matching `MonsterRangedSpecialAttack()`), preventing multi-tick sound and projectile spam.
- **File:** `Source/missiles.cpp`
  - `ProcessInfernoControl()`: Passed `missile.var3 == 0 ? std::optional<_sfx_id> {} : std::optional<_sfx_id> { SFX_NONE }` to `AddMissile(..., MissileID::Inferno, ...)` so Balrog flame breath (`MissileID::InfernoControl`) only plays `LS_SPOUTSTR` once on the initial parent flame spawn (`var3 == 0`) rather than spawning overlapping 2-second loop streams on every child flame segment.
  - `SpawnLightning()`: Throttled `MissileID::Lightning` / `ThinLightning` child segments so `LS_LNING1` plays only on the initial segment spawn (`isFirstSegment`) rather than on every tile crossed by `LightningControl`.
- **File:** `Source/effects.cpp`, `Source/engine/sound.cpp` & `Source/utils/soundsample.h`
  - `PlaySfxLoc()`: Removed the `pSnd->start_tc = 0` reset for `psfx` `0..3` (`PS_WALK1`, `PS_BFIRE`, `PS_TMAG`, `PS_SWING`) that bypassed `snd_play_snd()`'s 80ms debounce window.
  - `PrivSoundInit()` & `sound_file_load()`: Preloaded Hellfire sound effects when present even in classic Diablo mode so Nest/Crypt combat SFX do not lazy-load from MPQ archives mid-combat.
  - `DuplicateSound()` & `SoundSample::MatchesData()`: Pooled finished duplicate `SoundSample` streams by shared audio buffer (`file_data_.get()`) so overlapping projectile SFX reuse already-opened `Aulib::Stream` and `ResamplerSpeex` instances without heap reallocation or `SDL_LockAudioDevice` stream-open/close thrashing; removed the SDL audio callback's `SetFinishCallback` mutex lock; added a 15ms global duplicate spawn interval and capped active duplicate streams at `MaxActiveDuplicateSounds = 8`.

---

## Phase 4: Pure Classic Diablo Loot Filter & Hell Diablo ~2% `Kadi's Fury` Drop

### 4.1 Hell Diablo ~2% `Kadi's Fury` Boss Drop
- **File:** `Source/monster.cpp` — `SpawnLoot()`
  - Added a 1-in-50 (`GenerateRnd(50) == 0`, `2%`) drop roll when `monster.type().type == MT_DIABLO && sgGameInitInfo.nDifficulty == DIFF_HELL` to spawn `UITEM_KADISFURY` alongside Diablo's normal loot drop.
- **File:** `Source/items.cpp` — `CheckUnique()`
  - Excluded `UITEM_KADISFURY` from random world unique rolls (`if (!recreate && j == UITEM_KADISFURY) continue;`) so `Griswold's Edge` remains the standard unique Broad Sword world drop while `Kadi's Fury` is exclusive to Hell Diablo (and still recreates cleanly on save/load when `recreate == true`).

### 4.2 Pure Classic Diablo Loot in Nest & Crypt
- **File:** `Source/items.cpp` — `IsItemAvailable()` & `InitItems()`
  - Blocked all Hellfire oils (`IMISC_OILFIRST..IMISC_OILLAST`), runes (`IMISC_RUNEFIRST..IMISC_RUNELAST`), and Hellfire-only base items (`i > 160`, while whitelisting `IsAnyOf(i, IDI_SORCERER_DIABLO, IDI_BARBARIAN)` which have `iRnd == IDROP_NEVER` so `UnPackItem` / `RemapItemIdxFromDiablo(5) -> 166` validates the Sorcerer and Barbarian starting weapons cleanly) when `!gbIsHellfire`.
  - Enabled floor potion initialization (`AddInitItems()`) on Nest and Crypt levels (`currlevel > 0 && currlevel != 16`) and gated `SpawnNote()` behind `gbIsHellfire`.
- **File:** `Source/monster.cpp` — `SpawnLoot()`
  - Updated `UniqueMonsterType::Defiler` to drop a standard boss item (`SpawnItem(monster, ...)`) instead of the Hellfire-only `Cathedral Map` (`SpawnMapOfDoom`) when `!gbIsHellfire`.

### 4.3 Additional Hell Diablo ~2% Exclusive Uniques (`Apostate's Crook` & `Loxley's Bend`)
- **File:** `Source/items.h` & `Source/itemdat.h`
  - Added `UITEM_APOSTATESCROOK = 111` and `UITEM_LOXLEYSBEND = 112` to `enum _unique_items`.
  - Added `IPL_MAXDAM` to `enum item_effect_type` for flat maximum damage bonuses on unique weapons.
- **File:** `Source/itemdat.cpp` — `UniqueItems[]`
  - Added **Apostate's Crook** (`UITYPE_WARSTAFF`, War Staff base: Damage `8–16`, Durability `75`):
    - `+2 to All Spell Levels` (`{ IPL_SPLLVLADD, 2, 2 }`)
    - `+40 to Magic` (`{ IPL_MAG, 40, 40 }`)
    - `+80 to Maximum Mana` (`{ IPL_MANA, 80, 80 }`)
    - `Damage Reduced by 8` (`{ IPL_GETHIT, 8, 8 }`)
    - `-50 to Armor Class` (`{ IPL_AC_CURSE, 50, 50 }`)
    - `Resist All: -30%` (`{ IPL_ALLRES, -30, -30 }`)
  - Added **Loxley's Bend** (`UITYPE_WARBOW`, Long War Bow base: Damage `1–14`, Durability `60`):
    - `Knocks Target Back` (`{ IPL_KNOCKBACK }`)
    - `+40 to Dexterity` (`{ IPL_DEX, 40, 40 }`)
    - `+30 to Maximum Damage` (`{ IPL_MAXDAM, 30, 30 }`)
    - `Steals 5% Mana` (`{ IPL_STEALMANA, 5, 5 }`)
    - `-40% Light Radius` (`{ IPL_LIGHT_CURSE, 4, 4 }`)
    - `-50 to Maximum Life` (`{ IPL_LIFE_CURSE, 50, 50 }`)
- **File:** `Source/items.cpp`
  - Handled `IPL_MAXDAM` in `SaveItemPower()` (`item._iMaxDam += r;`) and `PrintItemPower()` (`"{:+d} to maximum damage"`).
  - Registered `UITEM_APOSTATESCROOK` and `UITEM_LOXLEYSBEND` alongside `UITEM_KADISFURY` in `CheckUnique()` (excluded from random world unique drops when `!recreate`), `GetUniqueItem()`, `SetupAllItems()`, `IsUniqueAvailable()`, and `SpawnUnique()`.
- **File:** `Source/missiles.cpp` — `MonsterMHit()`
  - Enabled `StealMana3`, `StealMana5`, `StealLife3`, and `StealLife5` on physical arrow hits (`missileData.isArrow() && damageType == DamageType::Physical`) so `Loxley's Bend` steals 5% mana on bow attacks.
- **File:** `Source/monster.cpp` — `SpawnLoot()`
  - Added independent `GenerateRnd(50) == 0` (`2%`) drop rolls for `UITEM_APOSTATESCROOK` and `UITEM_LOXLEYSBEND` alongside `UITEM_KADISFURY` when `monster.type().type == MT_DIABLO && sgGameInitInfo.nDifficulty == DIFF_HELL`.

---

## Phase 5: Female Barbarian Class (Rogue Visual & Audio Assets)

### 5.1 Character Creation & Female UI Portrait
- **File:** `Source/DiabloUI/hero/selhero.cpp` — `SelheroListSelect()` & `SelheroGenerateName()`
  - Enabled `HeroClass::Barbarian` in character creation whenever `!gbIsSpawn` (without requiring `diablo.ini` test flags or `hfbarb.mpq`).
  - Updated default prefill names for `HeroClass::Barbarian` to female warrior/shieldmaiden names (`"Sonya"`, `"Freya"`, `"Boudica"`, `"Astrid"`, `"Valkyrie"`, etc.).
- **File:** `Source/DiabloUI/diabloui.cpp` — `LoadHeros()`
  - Mapped `ArtHeroPortraitOrder[static_cast<std::size_t>(HeroClass::Barbarian)] = 1` and `ArtHeroOverrides[Barbarian]` to `HeroClass::Rogue` (`1`) so the Barbarian displays the female Rogue portrait in hero selection and save menus.
- **File:** `Source/inv.cpp` — `InitInv()`
  - Mapped `HeroClass::Barbarian` to `data\inv\inv_rog` so the inventory paperdoll displays the female Rogue silhouette.

### 5.2 Rogue Sprites, Animations, Voice & Cinematics with Full Barbarian Mechanics
- **File:** `Source/playerdat.cpp`
  - Preserved all Barbarian stats and scaling (`baseStr=40, maxStr=255, baseMag=0, maxMag=0, baseDex=20, maxDex=55, baseVit=25, maxVit=150, blockBonus=30, itmLife=2.5x`, `SpellID::Rage`), innate resistance/two-handed weapon mastery, and starting equipment.
  - Mapped `PlayersData[HeroClass::Barbarian].classPath` to `"rogue"`, `PlayersSpriteData[HeroClass::Barbarian]` to Rogue sprite widths (`bow=128`), and `PlayersAnimData[HeroClass::Barbarian]` to match the Rogue `.cl2` directional frame counts (`18` sword/mace/unarmed, `22` axe, `12` bow, `8` idle/walk, `4` block, `20` death, `16` cast) while retaining fast Barbarian melee hit-frame timing (`actionFrame = 8..9`).
  - Replaced `herosounds[HeroClass::Barbarian]` with the female Rogue voice table (`PS_ROGUE1..PS_ROGUE102, PS_ROGUE71`).
- **File:** `Source/player.cpp` & `Source/engine/trn.cpp`
  - `GetPlayerSpriteClass(HeroClass::Barbarian)` unconditionally returns `HeroClass::Rogue` so `LoadPlrGFX()` loads `plrgfx\rogue\r*` `.cl2` sheets; `SetPlrAnims()` no longer applies the Warrior-only 15-frame armored death override to Barbarian; `GetClassTRN()` maps `HeroClass::Barbarian` to `plrgfx\rogue.trn`.
- **File:** `Source/effects.cpp`, `Source/objects.cpp` & `Source/monster.cpp`
  - `sound_init()` preloads `sfx_ROGUE` for `HeroClass::Barbarian` in Single Player; dungeon lore books and quest tomes (`AddCryptObject`, `OperateSChambBk`, `InitObjects`) use the Rogue's female voiceovers (`TEXT_RBOOKA..C`, `TEXT_RBONER`, `TEXT_RBLINDING`, `TEXT_RBLOODY`, `TEXT_RBLOODWAR`); defeating Diablo plays the female Rogue victory cinematic (`gendata\diabvic3.smk`).

---

## Phase 6: Na-Krul Death Freeze Fix, Defiler Monologue Suppression & Nest/Crypt Monster Roster Swap

### 6.1 Na-Krul Death Freeze & Item Packet Validation Fix (Crypt Level 24 Boss)
- **Root Cause (Freeze):** When `MT_NAKRUL` died (`Source/monster.cpp` — `SpawnLoot()`), it called `CreateSpellBook(monster.position.tile, SpellID::Apocalypse, sendmsg, false)`. In classic Diablo mode (`!gbIsHellfire`), `GetSpellBookLevel(SpellID::Apocalypse)` returns `-1`, meaning `SetupAllItems()` can never roll `SpellID::Apocalypse` on a generated book. Because `CreateSpellBook()` only checked `GetSpellBookLevel(ispell)` inside `if (gbIsHellfire)`, it spun in an infinite `while (true)` loop when `!gbIsHellfire`.
- **Root Cause (Invalid Packet Chat Message):** When `CreateMagicWeapon` and `SpawnItem` dropped items on Crypt Level 24 (`ItemsGetCurrlevel() == 17`, `ilvl == 34`, or `MT_NAKRUL` `mlvl == 40`), `NetSendCmdPItem` validated the loopback `CMD_DROPITEM` packet via `IsPItemValid()` -> `IsDungeonItemValid()` / `IsUniqueMonsterItemValid()` (`Source/items/validation.cpp`). Because `!gbIsHellfire` (`isHellfireItem == false`), `IsDungeonItemValid()` capped valid dungeon `ilvl` at `15 * 2 = 30` and skipped `MT_NAKRUL` (`MonsterAvailability::Never`), printing `"Player '<Name>' sent an invalid packet."` in the chat log.
- **File:** `Source/items.cpp` — `CreateSpellBook()` & `SpawnItem()`
  - Moved the `int bookLvl = GetSpellBookLevel(ispell); if (bookLvl < 0) return;` guard outside `if (gbIsHellfire)` so any unrollable spell book ID returns immediately instead of hanging in an infinite loop.
  - Included `MT_NAKRUL` alongside `MT_DIABLO` in `SpawnItem()` (`RndUItem(&monster)` and `uper = 15`).
- **File:** `Source/items/validation.cpp` — `IsUniqueMonsterItemValid()` & `IsDungeonItemValid()`
  - Allowed `MT_DIABLO`, `MT_NAKRUL`, `MT_DEFILER`, and `MT_HORKDMN` item levels in both `IsUniqueMonsterItemValid()` and `IsDungeonItemValid()`, and raised the dungeon container/weapon `ilvl` ceiling in `IsDungeonItemValid()` to `(24 - 7) * 2 = 34` unconditionally.
- **File:** `Source/monster.cpp` — `SpawnLoot()`
  - Updated `case MT_NAKRUL:` so when `!gbIsHellfire`, Na-Krul drops a standard boss item via `SpawnItem(monster, monster.position.tile, sendmsg)` instead of attempting to spawn Hellfire-only `SpellID::Apocalypse` and `Uber` items.

### 6.2 Suppress Defiler Quest Monologues on Hive Levels
- **File:** `Source/player.cpp` — `PlayDungMsgs()`
  - Removed the `currlevel == 17` (`USFX_DEFILER1` / `TEXT_DEFILER1`) and `currlevel == 19` (`USFX_DEFILER3` / `TEXT_DEFILER3`) branches so the Defiler's quest pop-up monologues never trigger on any Hive level.

### 6.3 Preserved Unused Vanilla Monster Families & Original Palettes
- **File:** `Source/monstdat.cpp` & `Source/monster.cpp`
  - **Spider Lord (`MT_ARACHNON`, `MT_SPIDLORD`):** Kept both variants in the Nest/Crypt roster and restored `MT_ARACHNON`'s sprite and palette from Hellfire's `wspidr\wspidr` back to the unused vanilla `bspidr\bspidr` (`MonsterAIID::Acid`, spitting acid projectiles and leaving an `AcidPuddle` on death).
  - **Torchant (`MT_TORCHANT`):** Kept in Crypt (`dLvl 21–23`) with its original unused vanilla `fireman\fireman` assets (`trnFile = nullptr`) and `Fireball` ranged attack.
  - **Bone Demon (`MT_SKLWING`, `MT_BONEDEMN`):** Kept both variants in Crypt (`dLvl 21–24`) and restored `MT_SKLWING`'s `trnFile` from `"monsters\\sklwing\\sklwx.trn"` to `nullptr` so both use their original vanilla `sklwing\sklwing` palette while keeping their `BoneDemon` projectile.
  - **Devil Kin Brute (`MT_BIGFALL`):** Kept in Crypt (`dLvl 21–22`) with its original unused vanilla `bigfall\bigfall` assets (`trnFile = nullptr`).
  - **Invisible Lord (`MT_FELLTWIN`, `MT_INVILORD`):** Kept `MT_FELLTWIN` (`dLvl 18–19`) and enabled `MT_INVILORD` (`MonsterAvailability::Retail`, `dLvl 22–23`, `soundSuffix = "newsfx\\ftwin"`) with their original unused vanilla `ftwin\ftwin` assets (`trnFile = nullptr`).
  - **Satyr Lord (`MT_LRDSAYTR`):** Kept in Crypt (`dLvl 22–24`) with its original unused vanilla `goatlrd\goatlrd` assets (`trnFile = nullptr`).

### 6.4 Matched Vanilla Monster Replacements & Preserved Hellfire Projectiles
- **File:** `Source/monstdat.cpp` & `Source/monster.cpp`
  - **Hive Casters -> Vanilla Magma Demons (`AiRangedAvoidance` with Hellfire Flare Projectiles):**
    - Replaced `MT_PSYCHORB` (`dLvl 17–18`) and `MT_NECRMORB` (`dLvl 19–20`) in the Hive with vanilla `magma\magma` `"Blood Stone"` (`magma\yellow.trn`) and `"Hell Stone"` (`magma\blue.trn`) models while preserving their `MonsterAIID::Psychorb` (`BlueFlare`) and `MonsterAIID::Necromorb` (`RedFlare`) projectiles via `AiRangedAvoidance`.
  - **Crypt Casters -> Vanilla Mages (`CounselorAi` with Hellfire Flare Projectiles):**
    - Replaced `MT_LICH` (*Lich*) and `MT_ARCHLICH` (*Arch-Lich*) in the Crypt with vanilla `mage\mage` Counselor/Advocate models and palettes (`nullptr`, `mage\cnselbk.trn`) while routing `Lich` and `ArchLich` AIs through `CounselorAi` (`Source/monster.cpp`) with `GetMissileType(monster.ai)` (`OrangeFlare`, `YellowFlare`).
  - **Hellfire Bats -> Vanilla Bats with Firebolt/Fireball Projectiles:**
    - Replaced `MT_FIREBAT` and `MT_HELLBAT` with vanilla `bat\bat` (`Blink` / `Gloom` palettes) while keeping `MonsterAIID::Firebat` (`Firebolt`) and `MonsterAIID::Hellbat` (`Fireball`).
  - **Remaining Nest & Crypt Monster Replacements:**
    - `MT_UNRAV` -> `"Illusion Weaver"` (`sneak\sneak`, `sneakv1.trn`, `MonsterAIID::Sneak`)
    - `MT_HELLBOAR` -> `"Obsidian Lord"` (`rhino\rhino`, `rhinob.trn`, `MonsterAIID::Rhino`)
    - `MT_STINGER` -> `"Fire Drake"` (`snake\snake`, `snakr.trn`, `MonsterAIID::Snake`)
    - `MT_HORKSPWN` -> `"Lava Maw"` (`acid\acid`, `acidr.trn`, `MonsterAIID::Acid`)
    - `MT_VENMTAIL` -> `"Azure Drake"` (`snake\snake`, `snakb.trn`, `MonsterAIID::Snake`)
    - `MT_LASHWORM` -> `"Maelstrom"` (`thin\thin`, `thinv1.trn`, `MonsterAIID::Storm`)
    - `MT_HORKDMN` -> `"Balrog"` (`mega\mega`, `balr.trn`, `MonsterAIID::SkeletonMelee`)
    - `MT_GRAVEDIG` -> `"Bone Gasher"` (`scav\scav`, `scavw.trn`, `MonsterAIID::Scavenger`)
    - `MT_TOMBRAT` -> `"Horror Captain"` (`skelsd\sklsr`, `black.trn`, `MonsterAIID::SkeletonMelee`)
    - `MT_CRYPTDMN` -> `"Lava Lord"` (`magma\magma`, `wierd.trn`, `MonsterAIID::Magma`)
    - `MT_BICLOPS` -> `"Flayed One"` (`fat\fat`, `fatf.trn`, `MonsterAIID::SkeletonMelee`)
    - `MT_FLESTHNG` -> `"Black Death"` (`zombie\zombie`, `yellow.trn`, `MonsterAIID::SkeletonMelee`)
    - `MT_REAPER` -> `"Blood Knight"` (`black\black`, `blkkntbe.trn`, `MonsterAIID::SkeletonMelee`)
  - Updated `AddMonsterType()` in `Source/monster.cpp` to preload `MagmaBall`, `ThinLightning`, and `Acid`/`AcidPuddle` missile graphics whenever `monsterData.ai` is `Magma`, `Storm`, or `Acid`.

---

## Phase 7: OpenAL Soft + EFX Extension, 3D Surround, Binaural HRTF & Wall Occlusion

### 7.1 Static OpenAL Soft 1.23.1 Backend & Embedded HRTF Dataset
- **File:** `Source/CMakeLists.txt`
  - Statically linked `OpenAL::OpenAL` (`libOpenAL32.a` built with `ALSOFT_EMBED_HRTF_DATA=ON`, `ole32`, `uuid`, `winmm`) into `libdevilutionx` so `dx-eternity.exe` remains a single self-contained executable with embedded HRTF filters and full WASAPI/DirectSound/WinMM support.
- **File:** `Source/options.h` & `Source/options.cpp`
  - Raised `DEFAULT_AUDIO_SAMPLE_RATE` from `22050` to `48000` Hz and added in-game Audio Options toggles for **EFX Reverb** (`efxReverb`, default `ON`) and **Binaural HRTF** (`hrtf`, default `ON`).

### 7.2 EFX Environmental Reverb Presets (`ALC_EXT_EFX` / `AL_EFFECT_EAXREVERB`) & Wall Occlusion
- **File:** `Source/engine/sound.h` & `Source/engine/sound.cpp`
  - Initialized an OpenAL Soft context (`ALC_STEREO_MODE_SOFT = ALC_EXTENDED_SOFT`, `ALC_HRTF_SOFT`, `ALC_MAX_AUXILIARY_SENDS = 2`) and EFX Auxiliary Effect Slot (`gEfxSlot`) backed by `AL_EFFECT_EAXREVERB`.
  - Implemented `UpdateSoundEnvironment(dungeon_type)` using `<AL/efx-presets.h>` to dynamically reconfigure the EFX reverb tank per area:
    - **Town (`DTYPE_TOWN`):** `EFX_REVERB_PRESET_OUTDOORS_BACKYARD` (subtle open-air reflections)
    - **Cathedral (`DTYPE_CATHEDRAL`):** `EFX_REVERB_PRESET_CHAPEL` (Gothic stone arches & vaulted ceiling)
    - **Catacombs (`DTYPE_CATACOMBS`):** `EFX_REVERB_PRESET_STONEROOM` (enclosed subterranean tombs)
    - **Caves (`DTYPE_CAVES`):** `EFX_REVERB_PRESET_CAVE` (echoing natural rock caverns)
    - **Hell (`DTYPE_HELL`):** `EFX_REVERB_PRESET_CATHEDRAL` (`flDecayTime = 3.5s`, `flDecayLFRatio = 1.25` — deep abyssal hall)
    - **Hive (`DTYPE_NEST`):** `EFX_REVERB_PRESET_CAVE` (`flDecayTime = 1.5s`, `flDecayHFRatio = 0.35` — dampened organic tunnels)
    - **Crypt (`DTYPE_CRYPT`):** `EFX_REVERB_PRESET_AUDITORIUM` (`flDecayTime = 3.1s`, `flDecayHFRatio = 0.92` — resonant stone crypt)
  - Created EFX Low-Pass Filters (`gFilterOccludedDirect`: `AL_LOWPASS_GAIN = 0.58f, AL_LOWPASS_GAINHF = 0.22f`; `gFilterOccludedSend`: `AL_LOWPASS_GAIN = 0.85f, AL_LOWPASS_GAINHF = 0.45f`) applied whenever a dungeon sound's line-of-sight to the player (`LineClear(IsTileNotSolid, ...)`) is blocked by solid walls.

### 7.3 Shared `ALuint` Buffers & Isometric 3D Spatialization (`AL_SOFT_source_spatialize`)
- **File:** `Source/utils/soundsample.h`, `Source/utils/soundsample.cpp` & `Source/effects.cpp`
  - Decoded WAV/MP3 sound effects into shared `OpenAlBuffer` (`ALuint`) objects so `DuplicateFrom()` shares the decoded PCM buffer in `O(1)` without re-decoding or allocating resamplers.
  - Mapped isometric tile offsets `(deltaX, deltaY)` into listener-relative 3D space with an elevated listener depth offset (`z = isoY * 0.75f - 2.2f`) and enabled `AL_SOURCE_SPATIALIZE_SOFT = AL_TRUE` so both mono and stereo SFX spatialize smoothly across 5.1/7.1 surround speakers and binaural HRTF headphones without harsh 180° front/back flips in melee range.

### 7.4 Direct `dr_wav` / `dr_mp3` PCM Decoding (SFX Pitch Fix), Boosted EFX Reverb & Live In-Game Toggles
- **Root Cause (Lowered SFX Pitch):** When `Aulib::init()` is initialized with 2 output channels (stereo), `Aulib::DecoderDrwav::doDecoding()` automatically duplicates every mono sample `[s0, s0, s1, s1, ...]` so its output buffer matches `Aulib::channelCount() == 2`, while `decoder->getChannels()` still returns `1` from the WAV header. Uploading that stereo-duplicated buffer to `alBufferData` with `AL_FORMAT_MONO16` at `22050 Hz` caused OpenAL to play twice as many mono samples at 22050 Hz, halving playback speed and lowering pitch by one full octave.
- **File:** `Source/utils/soundsample.cpp` — `DecodeMemoryToOpenAlBuffer()` & `AcquireSource()`
  - Replaced `Aulib::Decoder` in `DecodeMemoryToOpenAlBuffer()` with direct `drwav_init_memory` + `drwav_read_pcm_frames_s16` and `drmp3_init_memory` + `drmp3_read_pcm_frames_s16` decoding so mono and stereo WAV/MP3 assets are uploaded at their exact native channel count and sample rate without stereo sample duplication, and enforced `alSourcef(source, AL_PITCH, 1.0F)`.
- **File:** `Source/engine/sound.h` & `Source/engine/sound.cpp`
  - Added `ApplyOpenAlReverbOption()` (`alAuxiliaryEffectSlotf(gEfxSlot, AL_EFFECTSLOT_GAIN, enabled ? 1.0F : 0.0F)`) and `ApplyOpenAlHrtfOption()` (`alcResetDeviceSOFT(gAlDevice, attrs)` with `ALC_HRTF_SOFT`) so toggling Reverb or HRTF in the menus takes effect immediately without restarting audio or dropping active buffers.
  - Set `alDopplerFactor(0.0F)` in `InitOpenAl()` and increased `AL_EAXREVERB_GAIN` (`0.55F` in Town, `0.90F–1.00F` across Cathedral/Catacombs/Caves/Hell/Hive/Crypt) and `flLateReverbGain` (`1.55F–1.65F` scale) in `LoadEaxReverbPreset()` so environmental reverb is enabled by default and distinctly audible.
- **File:** `Source/options.cpp`, `Source/gamemenu.cpp` & `Source/gmenu.cpp`
  - Placed **Reverb** (`efxReverb`, default `Normal`) and **HRTF** (`hrtf`, default `ON`) at the top of `Settings -> Audio` (`AudioOptions::GetEntries()`) with live callbacks (`ApplyOpenAlReverbOption`, `ApplyOpenAlHrtfOption`) and hid manual speaker channel configuration (`OptionEntryFlags::Invisible`) since OpenAL Soft autodetects Stereo vs. Surround output hardware.
  - Added **Reverb: Normal/High/OFF** (`GamemenuReverb`) and **HRTF: ON/OFF** (`GamemenuHrtf`) directly to the in-game `ESC -> Options` menu (`sgOptionsMenu[]`) with compact 7-row vertical spacing in `Source/gmenu.cpp` so all items fit cleanly above the HUD panel and respond to mouse clicks, `Enter`, and `Left`/`Right` arrow keys.

### 7.5 Full-Fidelity HRTF Mode (2D/Self Stereo Direct Bypass, `BSinc24` Resampler & HRIR Comb-Notch De-Coloration), Wide Melee 3D Azimuth & 3-State Reverb (`Normal` / `High` / `OFF`)
- **Root Cause (Lo-Fi / Muffled UI & Game Audio When HRTF Was Enabled):**
  1. In OpenAL Soft (`alc/alu.cpp`), mono buffers (`AL_FORMAT_MONO16`) hardcode `DirectChannels = DirectMode::Off; /* Mono buffers are never played direct. */`. Because Diablo 1 WAV assets are 1-channel mono, OpenAL Soft ignored `AL_DIRECT_CHANNELS_SOFT = AL_TRUE` on mono buffers and forced every 2D UI click (`titlemov.wav`, `titlslct.wav`), inventory sound, town speech, and player-centered footstep/weapon swing (`deltaX == 0 && deltaY == 0`) through `RenderMode::Hrtf` at `0°` azimuth.
  2. OpenAL Soft's embedded `Default HRTF.mhr` (`MinPHR03` KEMAR 64-tap minimum-phase HRIR dataset) has a strong pinna reflection tap at `n = 4` that creates a `-21.4 dB` comb-filter notch at `8 kHz` and a `-7.1 dB` dip at `1 kHz` for frontal (`0°`) sources, making mono sounds filtered through it sound bandwidth-limited (`~22050 Hz` lo-fi).
  3. OpenAL Soft defaulted to a 4-point `Cubic` B-spline resampler (`Resampler::Cubic`), which rolls off high frequencies when upsampling `22050 Hz` SFX to `48000 Hz`.
- **File:** `Source/utils/soundsample.cpp` & Static `libOpenAL32.a` (`core/voice.cpp`, `core/hrtf.cpp`)
  - **Dual Mono/Stereo OpenAL Buffers & True HRTF Bypass for 2D/Self Sounds:** `DecodeMemoryToOpenAlBuffer()` now creates both `monoId` (`AL_FORMAT_MONO16` for 3D positional world sounds) and `stereoId` (`AL_FORMAT_STEREO16` for 2D UI/menu sounds and `0,0`-offset player footsteps, weapon swings, bow shots, and spell casts). Non-positional (`!isPositional`) and player-centered (`deltaX == 0 && deltaY == 0`) sounds bind `stereoId` with `AL_DIRECT_CHANNELS_SOFT = AL_REMIX_UNMATCHED_SOFT` and `AL_SOURCE_SPATIALIZE_SOFT = AL_FALSE`, bypassing `RenderMode::Hrtf` completely for 100% uncolored studio fidelity while still feeding dungeon EFX reverb sends.
  - **`BSinc24` Band-Limited Sinc Resampling & HRIR De-Coloration:** Switched OpenAL Soft's default and per-source resampler (`AL_SOURCE_RESAMPLER_SOFT`) from `Cubic` to `BSinc24` (24-point band-limited sinc interpolation) and damped late pinna comb-notch reflections (`t >= 2`, `0.72^(t-1)` with RMS passband preservation) in `CreateHrtfStore()`, flattening near-ear frequency response to `±1.1 dB` across `500 Hz – 10 kHz` while preserving 100% of interaural time delay (`ITD`) and far-ear head-shadow cues.
- **File:** `Source/monster.cpp` — 3D Spatialization, EFX Reverb & Wall Occlusion for All Monster Sounds
  - **Root Cause (Mono/Dry Monster Sounds):** `PlayEffect(Monster &monster, MonsterSound mode)` in `Source/monster.cpp` previously called `snd_play_snd(snd, lVolume, lPan)` (which forwarded `deltaX = 0, deltaY = 0, isPositional = false, applyReverb = false, isOccluded = false`), causing all monster attack, hit, pain, death, and special sounds to bypass 3D spatialization (playing centered mono) and bypass EFX dungeon reverb.
  - Updated `PlayEffect()`, `DiabloDeath()`, and unique boss activation taunts (`MT_CLEAVER`, `MT_NAKRUL`, `MT_DEFILER`) in `Source/monster.cpp` to pass monster tile offsets `(delta.deltaX, delta.deltaY)`, `isPositional = true`, `applyReverb = (currlevel != 0)`, and wall occlusion (`isOccluded`) to `snd_play_snd_ex()` / `PlaySfxLoc()`, and allowed overlapping monster `Attack`/`Hit`/`Death` sounds to play concurrently via the `DuplicateSound` pool.
- **File:** `Source/utils/soundsample.cpp`, `Source/engine/sound.cpp` & Static `libOpenAL32.a` (`core/hrtf.cpp`) — Wide Horizontal-Plane 3D Azimuth & Deepened HRTF Head Shadow
  - Mapped lateral isometric tile offsets (`horiz = deltaX - deltaY != 0`) onto the horizontal ear plane (`posY = 0.0F`) with a fixed small front depth offset (`posZ = -0.28F`, `posX = copysign(1.20F + |horiz| * 0.90F, horiz)`). This prevents vertical screen distance (`deltaX + deltaY`) from pulling off-center barrels or monsters toward `0°`/`180°` mono center and places melee monsters (`|horiz| = 1..2`) at `±82°–85°` azimuth and distant monsters/barrels at `±85°–88°` azimuth.
  - Deepened far-ear head-shadow attenuation (`1.0 - 0.52 * lat`, `-6.4 dB` extra opposite-ear rejection, bringing total lateral ILD to `~21.5 dB`) in `CreateHrtfStore()` for off-axis HRIRs (`delays[0] != delays[1]`) while keeping `0°` uncolored.
  - Added `gFilterStereoSend` (`AL_LOWPASS_GAIN = 0.50F`) on 2-channel `stereoId` player-centered sounds so their EFX reverb send matches 1-channel `monoId` 3D monster/world sounds without a `+6 dB` dual-channel sum boost.
- **File:** `Source/options.h`, `Source/options.cpp`, `Source/gamemenu.cpp` & `Source/engine/sound.cpp` — Distinct 3-State Reverb (`Normal` / `High` / `OFF`)
  - Replaced the boolean Reverb toggle with `enum class ReverbLevel : uint8_t { Off = 0, Normal = 1, High = 2 }`.
  - Updated `LoadEaxReverbPreset()` and `ApplyOpenAlReverbOption()` so switching between **`Normal`** (`AL_EFFECTSLOT_GAIN = 0.45F`, `effectGain * 0.68F`, `lateReverbGain * 0.50F`, `reflectionsGain * 0.75F`, `decayTime * 0.75F`), **`High`** (`AL_EFFECTSLOT_GAIN = 1.00F`, `effectGain * 1.00F`, `lateReverbGain * 1.25F`, `reflectionsGain * 1.50F`, `decayTime * 1.20F`), and **`OFF`** (`0.00F`) immediately reloads the EAX reverb effect into `gEfxSlot` with a clear perceptual difference.

### 7.6 Restored Randomized Footstep Sounds (`walk1.wav` – `walk4.wav`) & Town Footsteps
- **File:** `Source/effects.h` & `Source/effects.cpp`
  - Restored `PS_WALK2`, `PS_WALK3`, and `PS_WALK4` in `enum _sfx_id` and `sgSFX[]` (`"sfx\\misc\\walk1.wav"` through `"sfx\\misc\\walk4.wav"`, all preloaded via `sfx_MISC`).
  - Enabled `case PS_WALK1:` in `RndSFX(_sfx_id psfx)` to randomize across all 4 footstep variations (`PS_WALK1..PS_WALK4`) with consecutive-repeat prevention (`lastWalkRand`) so two identical footstep samples never play back-to-back.
- **File:** `Source/player.cpp` — `DoWalk()`
  - Removed the `(leveltype != DTYPE_TOWN || sgGameInitInfo.bRunInTown == 0)` restriction in `DoWalk()` so player footsteps play in Town (`currentFrame == 4` once per 4-tick tile when `Run in Town` is active, matching the 4-tick footstep cadence of normal walking).

---

## Phase 8: Tristram Weather & Environmental Particle System (Rain, Puddle Splashes, Distant Lightning & Ambient Loops)

### 8.1 Dynamic Light Rain & Heavy Rain Simulation (`Source/engine/render/weather.h`, `Source/engine/render/weather.cpp`)
- **Session-Persisted Rain Intensity + 1-Minute Dungeon Rule (`OnWeatherNewGame`, `OnWeatherLevelLoad`):**
  - Tristram (`leveltype == DTYPE_TOWN && !setlevel`) always has active rain in either `Light` or `Heavy` mode, rolled randomly upon starting/loading a game (`OnWeatherNewGame()` / `OnWeatherLevelLoad(true, ...)`).
  - The rolled rain intensity **persists indefinitely while in Tristram** and can only re-roll when the player returns to Tristram after spending **at least 1 minute (`60,000 ms`) in a dungeon** (`gAccumulatedDungeonMs >= MinDungeonTimeForWeatherChangeMs`).
- **Camera-Compensated Multi-Layer Raindrop Streaks (+35% Intensity, `DrawWeatherAir`):**
  - Rendered in `DrawGame()` (`Source/engine/render/scrollrt.cpp`) after `DrawTileContent()` and before `Zoom()` so raindrops scale naturally with viewport zoom and never draw over the bottom HUD or open UI panels.
  - Tracks camera world-space pixel movement (`startTilePosition.worldToScreen() - offset`) so walking or running through Tristram moves the viewport naturally through the falling rain sheet rather than dragging raindrops with the screen.
  - Simulates 3 depth layers (`far/fine`, `mid`, `near/bright`) of slanted raindrop streaks (`132` active drops in Light Rain, `360` in Heavy Rain — increased by +35%) using 75%, 50%, and 25% hardware-free 8-bit palette blending (`paletteTransparencyLookup`).

### 8.2 Localized 5-Stage Isometric Puddle Splash Animations (`DrawWeatherGroundTile`)
- **Root Cause & Fix for Missing Ground Splashes (`Source/engine/render/scrollrt.cpp`):**
  - In DevilutionX's renderer, `DrawTileContent()` -> `DrawDungeon()` -> `DrawCell()` re-renders the ground microtiles (`mt[0]` and `mt[1]`) for every `TransparentSquare` tile in Town, which overwrote anything drawn between `DrawFloor()` and `DrawTileContent()`.
  - Moved ground splash rendering into `DrawDungeon()` via `DrawWeatherGroundTile(out, tilePosition, targetBufferPosition)` **immediately after `DrawCell()`**. This draws splashes directly onto each walkable outdoor tile's freshly rendered floor pixels while still allowing objects, items, players, NPCs, tree canopies (`dSpecial`), and all closer isometric rows (`i + 1..rows`) to naturally occlude splashes behind them.
- **Deterministic Per-Tile Spawning & Compact 5-Stage Semi-Transparent Splash Animation:**
  - Uses a fast spatial+temporal hash per walkable outdoor Town tile (`!TileHasAny(dPiece[x][y], TileProperties::Solid)`) with tuned spawn density (`136‰` per slot in Light Rain, `299‰` per slot in Heavy Rain — reduced by 35% from initial pass).
  - Reduced splash radii by 50% (`rx = 1..6`, `ry = 0..3`) and added +50% transparency (`PlotBlended50`, `PlotBlended25`, and `PlotBlended12` using `PAL16_GRAY + 2..6`, `PAL16_BLUE + 3..6`) across 5 stages (`260 ms` lifecycle):
    - **Stage 0:** Compact 50%/25%-blended impact water bead + 2 tiny crown droplets.
    - **Stage 1:** Compact 2:1 isometric inner ring (`rx = 2, ry = 1`).
    - **Stage 2:** Expanding 2:1 isometric ripple (`rx = 3..4, ry = 1..2`).
    - **Stage 3:** Soft 25%/12.5%-blended isometric ripple (`rx = 4..5, ry = 2`).
    - **Stage 4:** Dissipating outer ring (`rx = 5..6, ry = 2..3`) at 25%/12.5% opacity.

### 8.3 Precipitation / Steam Fog (`DrawWeatherGroundTile`, `DrawWeatherAir`)
- **Non-Overlapping World-Anchored Drifting Steam Fog Banks (`SteamFogBank`):**
  - Reduced bank count by 30% (`9` in Light Rain, `14` in Heavy Rain), increased size by +20% (`rx = 46..79, ry = 18..30`), and increased transparency by +35% (`Blend12` 12.5% opaque inner core + `Blend6` 6.25% opaque outer feather).
  - Arranged on a strict `5x3` staggered world-space lattice (`FogWorldWrapW = 1500, FogWorldWrapH = 900`, `300x300 px` per cell) with uniform drift velocity plus a screen-space bounding-box guard (`DrawnFogRect`) so Steam Fog Banks **never overlap**.
- **Curling Rising Ground-Evaporation Wisps (`DrawGroundSteamWisp`):**
  - Reduced wisp count by an additional 40% (`19%` outdoor tile density), reduced size by 35% (`riseY = 18 px`, `rx = 1..4 px`, `ry = 1..2 px`), and increased transparency by 50% (`Blend12` 12.5% core + `Blend6` 6.25% halo) across 5 ascending S-curling vapor puffs, rendered inside `DrawCell()` after `mt[0..1]` and before `mt[2..15]` so fences and archways properly occlude them.

### 8.4 Full-Screen Distant Lightning Flashes (30–60s Interval) & Delayed Thunder (`Source/engine/palette.h`, `Source/engine/palette.cpp`, `Source/engine/render/weather.cpp`)
- **High-Visibility `system_palette` Flash Envelope (30–60s Random Interval):**
  - Exposed `IsPaletteFadedIn()` in `Source/engine/palette.h` / `Source/engine/palette.cpp`.
  - Strikes randomly every **30 to 60 seconds** (`30000 + GenerateRnd(30001)` ms), triggering a full-screen cool-white / electric slate-blue illumination flash across `system_palette[1..254]` via `palette_update(0, 256)` (`60 ms` peak flash followed by a `55 ms` afterglow decay) with up to `1.65x` luminance boost + additive cool RGB shift (`+98 R, +119 G, +166 B` in Heavy Rain) and a 50% (Heavy) / 25% (Light) chance of a secondary double-strike flash `125–170 ms` later.
  - Automatically restores the exact gamma-corrected `logical_palette` after the flash or immediately upon leaving Town without mutating `logical_palette` or `orig_palette`.
- **Speed-of-Sound Delayed Thunder Audio (`LS_THUNDERA` & `LS_THUNDERB`, +35% Delay):**
  - Added `LS_THUNDERA` (`"sfx\\misc\\thundera.wav"`) and `LS_THUNDERB` (`"sfx\\misc\\thunderb.wav"`) to `_sfx_id` and `sgSFX[]`, played via `PlayWeatherSFX()` (`applyReverb = false` since reverb is baked into the WAV assets).
  - Primary lightning strikes schedule an acoustic speed-of-sound delayed thunder clap (+35% propagation delay): `thundera.wav` (`1553–2498 ms` delay, distant rumble) during Light Rain and `thunderb.wav` (`608–1215 ms` delay, closer thunderclap) during Heavy Rain.

### 8.5 Ambient Rain Audio Loops (`sfx\misc\RainLightLoop.wav` & `sfx\misc\RainHeavyLoop.wav`)
- **File:** `Source/effects.h`, `Source/effects.cpp`, `Source/diablo.cpp`, `Source/utils/soundsample.h`, `Source/utils/soundsample.cpp`
  - Added `LS_RAINLIGHT` (`"sfx\\misc\\RainLightLoop.wav"`) and `LS_RAINHEAVY` (`"sfx\\misc\\RainHeavyLoop.wav"`) to `_sfx_id` and `sgSFX[]`, with `AL_LOOPING = AL_TRUE` support in `SoundSample::PlayWith3D()` (`applyReverb = false`).
  - Hooked `ResetWeatherState()` and `sound_stop()` into `FreeGame()` and `StartGame()` in `Source/diablo.cpp`, `OnWeatherLevelLoad()` into `LoadGameLevel()`, and non-game stop guards into `sound_update()` and `effects_play_sound()` in `Source/effects.cpp` so rain and thunder sounds stop immediately when quitting to the Main Menu or entering a dungeon.

### 8.6 Custom Unique Weapon Unused `objcurs.cel` Graphics (`ITEM_MAGSWORD`, `ITEM_LONGSTAFF`, `ITEM_STLSHRTBOW`), `Kadi's Fury` Indestructibility & `Headphone Mode (HRTF)` Label
- **File:** `Source/itemdat.h`, `Source/itemdat.cpp`, `Source/items.cpp`, `Source/loadsave.cpp`, `Source/pack.cpp`
  - Defined the unused `objcurs.cel` cursor graphics from the Hellfire source code `ITEM_IDS` enum (`ITEM_MAGSWORD = 73`, `ITEM_STLSHRTBOW = 120`, `ITEM_LONGSTAFF = 125`) in `enum item_cursor_graphic` and expanded `UniqueItem::powers` to 8 slots.
  - **Kadi's Fury (`UITEM_KADISFURY`):** Added `{ IPL_INDESTRUCTIBLE }` (`Indestructible`) and `{ IPL_INVCURS, ITEM_MAGSWORD }` (`objcurs.cel` magic sword graphic `73`), and updated `LoadItemData()` / `UnPackItem()` so existing saved copies automatically upgrade to `DUR_INDESTRUCTIBLE` and `ITEM_MAGSWORD`.
  - **Apostate's Crook (`UITEM_APOSTATESCROOK`):** Assigned `{ IPL_INVCURS, ITEM_LONGSTAFF }` (`objcurs.cel` unused staff graphic `125`) on creation and save load.
  - **Loxley's Bend (`UITEM_LOXLEYSBEND`):** Assigned `{ IPL_INVCURS, ITEM_STLSHRTBOW }` (`objcurs.cel` steel short bow graphic `120`) on creation and save load.
- **File:** `Source/options.cpp` & `Source/gamemenu.cpp`
  - Renamed the HRTF option label to **`Headphone Mode (HRTF)`** in both `Settings -> Audio` and the in-game `ESC -> Options` menu (`Headphone Mode (HRTF): ON/OFF`).

---

## Phase 9: Highest-Priority `dx-eternity.mpq` Custom Asset Override & Hardened MPQ/SDL2 Loading

### 9.1 Pre-Dynamic-Lighting Rollback Verification
- Verified that all experimental dynamic lighting files and hooks are cleanly rolled back (deferred to the final phase of development):
  - `Source/utils/display.cpp` is unmodified (no forced `SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl")` in `ReinitializeRenderer()`).
  - `SoundSample::SetChunkStream()` in `Source/utils/soundsample.cpp` retains the `16 MB` in-memory OpenAL decode threshold (`ref.size() <= 16 * 1024 * 1024`), ensuring large music tracks like `dtowne.wav` (`~31 MB`) stream asynchronously via `Aulib::Stream` rather than synchronously decompressing into RAM on Town entry.
  - Moved prebuilt third-party Windows binary folders (`libsodium-win32`, `libsodium-win64`) and non-repository files into `/misc/`.

### 9.2 Highest-Priority `dx-eternity.mpq` Custom Asset Archive (`Source/init.h`, `Source/init.cpp`, `Source/engine/assets.cpp`)
- **File:** `Source/init.h` & `Source/init.cpp`
  - Declared and defined `dx_eternity_mpq` (and `dx_eternity_data_path` for `UNPACKED_MPQS`), cleaned up in `init_cleanup()`.
  - Loaded `dx-eternity.mpq` (with uppercase fallback `DX-ETERNITY.MPQ`) in `LoadCoreArchives()` and `LoadGameArchives()` so custom UI, font, audio, monster, item, and level assets are available from initial startup through gameplay.
- **File:** `Source/engine/assets.cpp`
  - Placed `at(dx_eternity_mpq)` (and `at(dx_eternity_data_path)`) at the front of the lookup chain in `FindMpqFile()` / `FindUnpackedMpqFile()`, giving `dx-eternity.mpq` highest priority over `font_mpq`, `lang_mpq`, `devilutionx_mpq`, `diabdat_mpq`, and `hellfire_mpq`.

### 9.3 Fix Empty MPQ Underflow, Zero-Byte Entry Fallback, Uninitialized Buffer Reads & `SDL_DYNAMIC_API` Conflict
- **File:** `Source/mpq/mpq_reader.hpp` & `Source/mpq/mpq_reader.cpp`
  - Added `MpqArchive::GetNumFiles() const` and `MpqArchive::GetUnpackedFileSize(uint32_t fileNumber)`.
  - Guarded `GetFileNumber()`, `GetUnpackedFileSize()`, `ReadFile()`, `ReadBlock()`, `GetNumBlocks()`, `OpenBlockOffsetTable()`, `CloseBlockOffsetTable()`, `GetBlockSize()`, and `HasFile()` against empty MPQ archives (`files == 0`) and out-of-range `fileNumber >= files`. This prevents `libmpq`'s `CHECK_FILE_NUM` macro (`file_number > mpq_archive->files - 1`) from underflowing unsigned `0U - 1U` to `4294967295` when `dx-eternity.mpq` is empty.
  - Updated `MpqArchive::GetFileNumber()` and `FindMpqFile()` (`Source/engine/assets.cpp`) to return `false` if a matched file entry has an uncompressed size of `0` (`GetUnpackedFileSize(fileNumber) == 0`), cleanly falling back to `devilutionx_mpq` and `diabdat_mpq`.
- **File:** `Source/engine/load_file.hpp`, `Source/engine/assets.hpp` & `Source/engine/assets.cpp`
  - Updated `LoadFileInMem()` overloads in `Source/engine/load_file.hpp` to reject `size == 0` and verify `handle.read()` succeeds before returning `buf`, ensuring failed reads never pass uninitialized memory to the CLX font or sprite renderers.
  - Updated the 3-argument `LoadFileInMem(path, data, count)` and `LoadOptionalFileInMem(path, data, count)` templates to query `OpenAsset(path, size)` and clamp `bytesToRead = std::min(size, count * sizeof(T))`, with `LoadFileInMem(path, data, count)` reading `bytesToRead` after `ValidateHandle(path, handle)` so variable-length files read into fixed-capacity upper-bound buffers (such as `.sol` tile property files like `nlevels\l5data\l5.sol` at 410 bytes or `town.sol` at 1287 bytes read into `2048`-byte `SOLData`) never trigger false EOF read errors.
  - Added `SDL_ClearError()` in `FindAsset()` (`Source/engine/assets.cpp`) when `FindMpqFile()` succeeds so a missed optional `PrefPath()` file override probe does not leave a stale `"Couldn't open ...\AppData\Roaming\..."` error string in `SDL_GetError()`.
  - Hardened `AssetRef::size()` and `AssetHandle::read()` / `seek()` in `Source/engine/assets.hpp` against null handles and negative `SDL_RWsize` returns.
- **Windows 64-Bit Build (`misc/dx-eternity.exe`):**
  - Compiled `misc/dx-eternity.exe` (`6.7 MB`, Release) dynamically linking `SDL2.dll` (matching the existing `SDL2.dll` in the game directory with zero static/dynamic `SDL_RWops` ABI conflict) while statically linking all other libraries (`libOpenAL32.a` with `BSinc24` + HRIR de-coloration, `libsodium.a`, `libwinpthread.a`, `libstdc++.a`, `libgcc.a`, `SDL2_image`, `SDL_audiolib`, `fmt`, `zlib`, `bzip2`, and `libmpq`) directly into the executable.

---

## Phase 10: Level Palette Randomizer (`DevilutionXRandomizer` Integration in Graphics & In-Game Options)

### 10.1 Graphics Option Default ON (`Source/options.h`, `Source/options.cpp`, `Source/gamemenu.cpp`)
- **File:** `Source/options.h` & `Source/options.cpp`
  - Added `OptionEntryBoolean randomizePalette` (`"Randomize Level Palettes"`, label `"Randomize Level Palettes"`, description `"Randomizes dungeon level color palettes."`, default `true`) at the end of `GraphicsOptions` (`Settings -> Graphics`, persisted in `diablo.ini` under `[Graphics] Randomize Level Palettes`).
  - Registered `OptionRandomizePaletteChanged()` value-changed callback (`if (!gbRunGame || setlevel || leveltype == DTYPE_TOWN) return; LoadRndLvlPal(leveltype); ApplyGamma(logical_palette, orig_palette, 256); SetFadeLevel(256);`) so toggling `Randomize Level Palettes` on/off switches between the floor's vanilla palette and its deterministic randomized palette without rerolling on the spot.
  - Kept the in-game `ESC -> Options` menu (`Source/gamemenu.cpp`) clean at 7 items (`Music`, `Sound`, `Reverb`, `Headphone Mode (HRTF)`, `Gamma`, `Speed`, `Previous Menu`) while `Randomize Level Palettes` remains accessible in `Settings -> Graphics`.

### 10.2 Loose `BasePath()` Lookup, Vanilla Town Palette, `IsMultiHuePalette` Filter & Procedural Split-Complementary Fallback (`Source/engine/assets.cpp`, `Source/engine/palette.h`, `Source/engine/palette.cpp`)
- **File:** `Source/engine/assets.cpp`
  - Added a `paths::BasePath() + relativePath` check inside `FindAsset()` before `FindMpqFile()` so loose folders next to the executable (e.g., `<GameDir>\palette\...`) load directly without requiring an MPQ repack or conflicting with MPQ Editor file locks.
- **File:** `Source/engine/palette.h` & `Source/engine/palette.cpp`
  - **Vanilla Town Palette Preservation:** `DTYPE_TOWN` always loads `"levels\\towndata\\town.pal"` and returns immediately, ensuring Tristram never changes palette when returning from dungeons (`SaveLevel` advancing `glSeedTbl[0]`) or starting a New Game.
  - **100% Deterministic Gameplay RNG Preservation:** Preserved the exact single `GenerateRnd(4) + 1` call for `l != DTYPE_TOWN` in `LoadRndLvlPal(dungeon_type l)` so dungeon layout seeds, monster/item spawns, and multiplayer synchronization are completely unaffected.
  - **Deterministic Per-Floor Murmur3 Seed Hash (`GetLevelPaletteHash`):** Derives a deterministic hash strictly from `glSeedTbl[currlevel]`, `currlevel`, and `dungeon_type l` so each dungeon floor maintains its locked randomized palette across stair transitions and menu toggles.
  - **`IsMultiHuePalette` Monochrome Preset Filter:** Inspects candidate `DevilutionXRandomizer` `.pal` presets (`palette\{folder}\{prefix}_{idx}.pal` across `l1_1..66.pal`, `l2_1..74.pal`, `l3_1..58.pal`, `l4_1..46.pal`, `l5_1..74.pal`, `l6_1..79.pal`) and rejects flat 1-color monochrome presets (requiring `>= 16` saturated level colors across `>= 3` distinct 30° hue buckets and `<= 68%` concentration within any single 40° hue window), stepping forward deterministically until a multi-hue preset is found.
  - **Split-Complementary Procedural HSV Fallback (`ApplyProceduralPaletteShift`):** If external `palette\*.pal` files are not installed, loads the vanilla level palette and applies a split-complementary hue shift (`hueShiftPrimary` and `hueShiftPrimary + 115°`) only to already-colored level entries (`1..127` with `s >= 0.10`), leaving neutral greyscale stone untouched so levels never become a flat 1-color wash.

### 10.3 3D Multi-Plane Depth Rain Upgrade — Wall/Roof-Safe Edition (`Source/engine/render/weather.h`, `Source/engine/render/weather.cpp`, `Source/engine/render/scrollrt.cpp`)
- **File:** `Source/engine/render/weather.h`, `Source/engine/render/scrollrt.cpp`, `Source/engine/render/weather.cpp`
  - **Multi-Plane Camera Parallax, Perspective Slant Fan & Tuned Per-Layer Transparency (`RainDrop`):**
    - Added fine-grained binary LUT blend helpers `Blend37(fg, bg)` (37.5% fg / 62.5% bg) and `Blend19(fg, bg)` (18.75% fg / 81.25% bg) alongside `Blend50` and `Blend25`.
    - **Layer 0 (Distant Background Rain, 42% of drops, +5% transparency):** `0.58x` camera parallax (moves slower than the ground), `0.55x..0.72x` fall speed, more vertical `-0.12` (`-0.17` Heavy) slant angle, `9..13 px` 1px streaks (`Blend37` top-33% head -> `Blend25` tail using `PAL16_BLUE/GRAY + 3..4`).
    - **Layer 1 (Midground World-Plane Air Rain, 42% of drops, +15% transparency):** `1.00x` camera parallax (locked to the world plane), `0.95x..1.18x` fall speed, `-0.21` (`-0.29` Heavy) slant angle, `17..24 px` crisp 1px streaks (`Blend50` head -> `Blend37` body -> `Blend25` tail using `PAL16_BLUE/GRAY + 2..3`).
    - **Layer 2 (Near-Camera Foreground "Lens" Rain, 16% of drops, +35% transparency):** `1.65x` camera parallax (whips past the camera when walking), `1.65x..2.15x` fall speed, steeper `-0.31` (`-0.41` Heavy) perspective slant angle, `34..48 px` streaks with a translucent **2px–3px Depth-of-Field soft cross-section** (`Blend50` -> `Blend37` -> `Blend25` -> `Blend19` core using `PAL16_GRAY/BLUE + 2..3`, paired with `Blend25` right and `Blend19` left lateral DoF blur wings at shade `+2` so near-camera drops remain soft and atmospheric without glaring).
    - Each layer's horizontal wind velocity (`dropWindVel = dropFallVel * layerSlant`) is locked to its drawn slant angle so every drop shoots strictly along its perspective streak vector.
  - **True Scene Occlusion Behind Buildings, Roofs, Rocks & Trees Without `DrawCell()` Ground Overwrite (`DrawWeatherBackground` & `DrawWeatherGroundTile`):**
    - `DrawCell()` in `scrollrt.cpp` redraws `LeftFoliage` / `RightFoliage` (`TransparentSquare` upper triangles) on every walkable Town tile during `DrawTileContent()`, which previously erased any background rain drawn before `DrawTileContent()`.
    - Fixed by rasterizing Layer 0 into a coarse-grid-accelerated screen-space buffer (`gBgRainMask` + `gBgRainBlockGrid`) in `DrawWeatherBackground()`, and compositing it onto each walkable ground tile's 64x32 isometric diamond inside `DrawWeatherGroundTile()` right *after* `mt[0..1]` (`LeftFoliage`/`RightFoliage`) finish and *before* `mt[2..15]` (roofs, walls, arches), solid tiles, trees (`dSpecial`), objects, NPCs, and players are rendered on top.

### 10.4 Floating Steam Fog Wisps Upgrade: Vertical Distribution, Rounder Cloud Shapes & Variable-Speed Collision Avoidance (`Source/engine/render/weather.cpp`)
- **Full Vertical Distribution & Meandering (`InitSteamFogBank` & `UpdateWeatherState`):**
  - Replaced the rigid 3-row (`y = 115, 415, 715`) lattice that caused fog wisps to travel along 2 visible horizontal lanes on screen with a 14-altitude low-discrepancy distribution across `1560 x 1040` world pixels (`74 px` vertical bands).
  - Added per-bank diagonal vertical drift (`driftVelY = -9.5 .. +6.9 px/s`) and sinusoidal vertical wave undulation (`swayAmpY = 10.0 .. 23.9 px/s`, `swayFreq = 0.26 .. 0.57`) so wisps glide across all vertical heights with organic upward and downward motion.
- **Rounder Cloud Morphologies (`SteamFogBank` & `DrawSingleSteamFogBank`):**
  - Replaced the flat horizontal ribbon puff layout (`rx = 46..79, ry = 18..30`) with 2D 4-lobe cloud clusters (left, top, bottom, and right puffs) supporting rounder cumulus-like clouds (`rx = 38..54, ry = 29..42`, aspect `~1.15:1` to `1.38:1`), tumbled ovals (`rx = 46..64, ry = 26..37`), and full-bodied wisps, blended with a smooth metaball bridge (`secondMinD2`) between adjacent lobes.
- **Per-Bank Speed Variety (`0.64x .. 1.42x`) with Toroidal Collision-Avoidance Solver:**
  - Each fog bank now has its own wind speed multiplier (`speedMultX = 0.64F .. 1.42F`).
  - Added a 2-pass toroidal elliptical collision-avoidance solver in `UpdateWeatherState()` (plus an elliptical screen-space guard in `DrawSingleSteamFogBank()`) that detects when a faster bank approaches a slower bank and smoothly steers them apart vertically and horizontally (`+26 px` X / `+24 px` Y comfort buffer) so wisps never collide or stack.

---

## Phase 11: 3D Isometric Volumetric Ground Fog Overhaul & Interactive Entity Dispersion

### 11.1 Tightened 8-Direction Corner Wall Fadeout, Correct `DrawCell` Isometric Z-Order & True 3D Slope Shading + Vertical Z-Loft (`Source/engine/render/ground_fog.h`, `Source/engine/render/ground_fog.cpp`, `Source/engine/render/scrollrt.cpp`)
- **Tightened 8-Direction Corner Vertex Wall Weights (`gFogCornerWeight`, Margin Cut in Half):**
  - Precomputes a vertex wall weight `gFogCornerWeight[vx][vy]` (`0` or `256`) at every 4-tile grid intersection `(vx, vy)` in `ResetGroundFogLevel()`. If any of the 4 tiles meeting at `(vx, vy)` (`(vx-1, vy-1)`, `(vx, vy-1)`, `(vx-1, vy)`, `(vx, vy)`) is a solid wall, that corner's weight is `0`; otherwise the first interior vertex immediately receives full `256` weight.
  - In `SampleTileFogState()`, uses a 2x steeper ramp (`ramped = std::min(256, rawWallFade * 2)`) with a concave ease-out (`(ramped * (512 - ramped)) >> 8`), cutting the empty margin between walls and fog in half while still feathering cleanly to `0%` at the wall line in all 8 directions.
- **Exact Floor-vs-Wall Isometric Z-Order (`DrawCell` in `Source/engine/render/scrollrt.cpp`):**
  - `DrawGroundFogTileBase(out, tilePosition, targetBufferPosition, LightTableIndex)` is invoked inside `DrawCell()` immediately after floor microtiles `mt[0]` and `mt[1]` (and `DrawWeatherGroundTile()`) finish, and **before** `targetBufferPosition.y -= TILE_HEIGHT` and the upper wall/pillar/arch microtile loop `mt[2..15]` run.
- **True 3D Volumetric Slope Shading + Screen-Space Vertical Z-Loft (`DrawGroundFogTileBase`):**
  - Computes the vertical screen-space heightmap derivative `verticalSlope = hBelow - hAbove` across every cloud puff.
  - Shades the **lower underside crease (`verticalSlope < -10`)** at the floor base `sy` with a dark shadow trough (`litTrough` at `Blend37`/`Blend25`).
  - Physically lifts the **upper cloud body and lit top dome** upward in screen space (`sy - zLift`, up to `9` pixels above the floor plane, scaled by `wallFade` so it flattens to `0` at walls) and shades the top-facing dome (`verticalSlope > 8`) with `litCrest` (`Blend37`/`Blend50`).
  - Slowed fog drift speed by ~3x (`driftDivX = 115..240`, `driftDivY = 120..310`) and removed dynamic `loftOffset` UV jitter so fog glides slowly and heavily across the floor.

### 11.2 Directional U-Shield Entity & Spell Cutout, Per-Floor Spawn Chance, 6 Distinct Biome Presets & Elliptical Boot Submersion
- **Directional U-Shield Cutout Around Entities & Spells (`FogCell::dir`, `VelocityToDirection`, `SampleTileFogState`):**
  - `FogCell` stores `uint8_t dir` (the 8-way `Direction` of the player, monster, or missile, with `VelocityToDirection()` computing missile travel direction from `missile.position.velocity`).
  - Projects local tile offset `(isoX, isoY)` onto the facing vector `(fwd, side)`: behind the entity (`fwd < 0`) is a smooth rounded semicircle (`side^2 + fwd^2`), while in front of the entity (`fwd >= 0`) forms straight parallel side walls capped by a **flat straight leading edge** perpendicular to the facing direction (`std::max(absSide, fwdFlat)`).
  - Increased density recovery rate from `+4` to `+10` per tick so stepped-off tiles close up cleanly behind the U-shield wake.
- **6 Visually Distinct Dungeon Biome Presets (`GetLevelFogConfig`) & Flat Liquid/Lava/Acid Pool Support (`IsFogPassableTile`):**
  - **Cathedral (`DTYPE_CATHEDRAL`):** Sparse cold spectral mist (`maxDensity = 165`, `intensityCutoff = 86`, `uvScale = 22`, `PAL16_BLUE + 2` crest, `driftDivX = 210, driftDivY = 290`).
  - **Catacombs (`DTYPE_CATACOMBS`):** Medium warm dusty bone-beige haze (`maxDensity = 190`, `intensityCutoff = 76`, `uvScale = 24`, `PAL16_BEIGE + 2` / `PAL16_BEIGE + 6`, `driftDivX = 185, driftDivY = 260`).
  - **Caves (`DTYPE_CAVES`):** Upward-rising geothermal steam (`maxDensity = 200`, `intensityCutoff = 72`, `uvScale = 26`, `driftDivX = 140, driftDivY = -155`, `PAL16_GRAY + 2` / `PAL16_BEIGE + 4`).
  - **Hell (`DTYPE_HELL`):** Dark charcoal/black rising soot smoke (`isDarkSmoke = true`, raw dark charcoal body `PAL16_GRAY + 13` and black soot trough `PAL16_GRAY + 15` with glowing ember-orange top crests `PAL16_ORANGE + 4`, `driftDivX = 115, driftDivY = -120`).
  - **Crypt (`DTYPE_CRYPT`):** Heavy, dense tomb fog blanket (`maxDensity = 250`, `intensityCutoff = 54`, `allowHeavyBlend = true`, large `uvScale = 20` banks, `driftDivX = 240, driftDivY = 310`).
  - **Hive / Nest (`DTYPE_NEST`):** Slowly pulsing yellowish-green bio-spore clusters (`hasPulse = true`, tighter `uvScale = 34`, `PAL16_YELLOW + 2` / `PAL16_YELLOW + 6`, `driftDivX = 165, driftDivY = -210`).
- **Elliptical Boot Submersion (`DrawGroundFogEntitySubmersion`):**
  - Renders a tight `28x16` (`RadiusX = 14, RadiusY = 8`) radially attenuated ellipse over player/monster boots.

### 11.3 Application Branding (`DevilutionX: Eternity`), Main Menu Version (`DX-Eternity Beta v0.7d`) & Discord Rich Presence (`Source/diablo.cpp`, `Source/CMakeLists.txt`, `Source/discord/discord.cpp`)
- **Main Menu Bottom-Left Version String (`Source/diablo.cpp`):**
  - Updated `gszProductName` (`"DX-Eternity Beta v0.7d"`), `gszVersionNumber` (`"Beta v0.7d"`), and `SetApplicationVersions()` so `UiMainMenuDialog(gszProductName, ...)` renders `DX-Eternity Beta v0.7d` in the bottom-left corner of the Main Menu.
- **Application & Window Title (`Source/CMakeLists.txt`):**
  - Updated the generated `config.h` block in `Source/CMakeLists.txt` to `#define PROJECT_NAME "DevilutionX: Eternity"` and `#define PROJECT_VERSION "Beta v0.7d"`, updating the SDL2 window title (`SpawnWindow(PROJECT_NAME)`) and dialog boxes without altering user save/config directory paths (`"diasurgical"` / `"devilution"` in `Source/utils/paths.cpp`).
- **Discord Rich Presence (`-DDISCORD_INTEGRATION=ON`, `Source/discord/discord.cpp`):**
  - Enabled `-DDISCORD_INTEGRATION=ON` in the MinGW-w64 CMake build (linking against `discord_game_sdk.dll`).
  - Updated `UpdateMenu()` and `UpdateGame()` in `Source/discord/discord.cpp` so both keep `activity.SetName("DevilutionX: Eternity")` and `activity.SetDetails("DevilutionX: Eternity")` permanently visible, while `UpdateGame()` combines location, difficulty, level, and class into `activity.SetState(...)` (`"{Location} ({Difficulty}) - Level {N} {Class}"`) and sets `gszProductName` (`"DX-Eternity Beta v0.7d"`) as the icon hover tooltip text.

### 11.4 Ground Fog Overhaul v2: Hell Black Smoke Fix, 3-Altitude Volumetric Ray-Slicing + Drop-Shadows, 60+ Hz Sub-Texel Bilinear Drift, ~1.5px Wall Margin & Continuous Half-Tile Wake (`Source/engine/render/ground_fog.cpp`)
- **Hell Black Smoke Fix (`PAL16_GRAY + 15` = System White `255` Bug Fixed):**
  - In Diablo 1's 256-color palette (`Source/lighting.cpp:325`), index `255` (`PAL16_GRAY + 15`) is reserved for system Pure White `(255, 255, 255)`, whereas index `0` is Pure Black `(0, 0, 0)` and `PAL16_GRAY + 14` (`254`) is the darkest charcoal ramp color.
  - Updated `DTYPE_HELL` in `GetLevelFogConfig()` to use `troughShade = 0` (`Pure Black`), `coreShade = PAL16_GRAY + 14` (`254`, darkest charcoal soot), and `crestShade = PAL16_GRAY + 12` (`252`, dark ash-charcoal) with `isDarkSmoke = true` on all three shades, eliminating bright white/orange stripe artifacts in Hell smoke.
- **3-Altitude Volumetric Ray-Slicing + Overhead Drop-Shadows + `2x2` Bayer Dithering:**
  - Replaced `std::fabs` ridge-fold creases in `EnsureFogNoiseInitialized()` with quintic C2-continuous (`t^3 * (t * (t * 6 - 15) + 10)`) 4-octave cumulus domes (`s = 128, 64, 32, 16`) with smooth rounded tops (`norm * (2.0 - norm)`).
  - Each screen pixel `(sx, sy)` is written at most once and ray-marched across 3 isometric altitudes:
    - **Altitude 0 (`z = 0 px`, `0.81x` drift):** Ground-hugging mist (`hBase`).
    - **Altitude 1 (`z = +3.5 px`, `1.00x` drift):** Mid cloud body on decorrelated slice `(+97, +151)` (`hMid`).
    - **Altitude 2 (`z = +7.0 px`, `1.19x` wind shear):** Upper 3D billow domes on decorrelated slice `(+193, +53)` (`hTop`).
  - Samples overhead cloud density `hOverhead` (`z = +12.0 px`) to cast dark underside drop-shadows (`hOverhead > hTop + 26`) onto lower cloud layers and floor, and applies a `2x2` Bayer dither matrix (`Bayer2x2[sy & 1][sx & 1]`) across blend thresholds (`Blend50`, `Blend37`, `Blend31`, `Blend25`, `Blend19`, `Blend12`, `Blend6`) to eliminate contour banding.
- **60+ Hz Sub-Texel Bilinear Drift (`SampleLutBilinear`):**
  - Replaced integer-stepped `ticks / driftDiv` LUT indexing with 24.8 fixed-point sub-texel coordinates (`driftXFixed1 = (ticks * 256) / cfg.driftDivX`) and 2D bilinear interpolation (`SampleLutBilinear`), eliminating 3–5 Hz quantization stutter.
- **~1.5px Wall Margin + Smooth 6-Step Fade-Out to `6.25%` (`Blend6`):**
  - Decoupled cloud shape evaluation (`cloudIntensity >= cfg.intensityCutoff`) from `wallFade` and computed exact fractional 8-direction wall distance (`minDist` in `0..255` across N/S/W/E edges and NW/NE/SW/SE corners) in `SampleTileFogState()`.
  - Leaves a tight `~1.5px` gap (`minDist <= 12 -> wallFade = 0`) next to solid walls and ramps opacity smoothly over the next ~14 pixels through 6 blending tiers (`Blend37 -> Blend31 -> Blend25 -> Blend19 -> Blend12 -> Blend6 -> 0%`) without carving rigid V-trough corridors or abrupt cutoffs.
- **Continuous `+0.5 Tile on Each Side` Entity & Missile Wake (`gFogHalfGrid`):**
  - Replaced the single-tile `gFogGrid` with a continuous half-tile resolution grid (`gFogHalfGrid[MAXDUNX * 2 + 3][MAXDUNY * 2 + 3]`) bilinearly interpolated across every tile's `(u256, v256)` coordinates.
  - `CarveContinuousEntityWake()` converts each player's/monster's/missile's sub-tile walking/flight offset into continuous half-tile space and carves a radial wake of radius `2.0` half-tiles (`1.0` full tile in every direction = `0.5` center + `0.5` on each side), smoothly pushing fog outward across tile boundaries.
- **+10% Transparency on Denser Layers:**
  - Added `Blend31` (`31.25%`) and `Blend6` (`6.25%`) and shifted dense tiers down by `+10%` transparency (`Blend37 -> Blend31 -> Blend25 -> Blend19 -> Blend12 -> Blend6`, with `Blend50` reserved only for the very peak of Crypt heavy tomb fog).

### 11.5 Batch 2: Caves Deterministic Lava Color Variants & 3D Boiling Lava Bubbles (`Source/engine/palette.cpp`, `Source/effects.h`, `Source/effects.cpp`, `Source/engine/render/ground_fog.cpp`)
- **4 Deterministic Caves Lava Color Variants (`ApplyCavesLavaVariant` in `Source/engine/palette.cpp`):**
  - In `DTYPE_CAVES`, palette indices `1..31` are the animated lava indices cycled every 50 ms by `palette_update_caves()` (`CycleColors(1, 31)`).
  - Hooked `ApplyCavesLavaVariant(hash)` into both `LoadRndLvlPal()` and `ApplyProceduralPaletteShift()` when `*sgOptions.Graphics.randomizePalette` is enabled on `DTYPE_CAVES`, selecting one of 4 deterministic lava variants from the floor's palette hash (`(hash >> 11) & 3`) while preserving each index's brightness wave for `CycleColors(1, 31)`:
    - **Variant 0 — Classic Molten Magma (Orange-Amber):** Deep crimson crust -> fiery orange -> incandescent golden-white core.
    - **Variant 1 — Sulfuric Brimstone Lava (Golden-Yellow):** Dark bronze crust -> intense sulfuric yellow -> blinding lemon-white core.
    - **Variant 2 — Poison / Toxic Acid-Lava (Venomous Green):** Dark forest-sludge crust -> neon toxic emerald -> radioactive chartreuse-white core.
    - **Variant 3 — Subterranean Phosphene Lava (Bioluminescent Cyan-Teal):** Deep abyssal teal crust -> electric cyan -> glowing ice-cyan core.
- **Caves 3D Boiling Lava Bubbles & Positional `LS_LAVABUBBLES` SFX (`Source/effects.h`, `Source/effects.cpp`, `Source/engine/render/ground_fog.cpp`):**
  - Registered `LS_LAVABUBBLES` (`"sfx\\misc\\LavaBubbles.wav"`) in `enum _sfx_id` and `sgSFX[]`.
  - Detects Caves lava tiles (`IsCavesLavaTile`: bright animated magma tiles plus `DPieceMicros` checks for palette indices `1..31`) and maintains up to `MaxLavaBubbles = 64` active bubbles within `±15` tiles of the player (`ResetCavesLavaBubbles()`, `UpdateCavesLavaBubbles()`), pre-seeded on level entry so lava is already boiling immediately.
  - Captures a pre-fog liquid magma pixel mask (`wasLavaPx[32][64]`, where `px >= 1 && px <= 31`) before `DrawGroundFogTileBase()` blends steam over the tile, and renders `DrawCavesLavaBubblesOnTile()` **after** ground fog so rising geothermal steam never washes out the incandescent bubbles:
    - Snaps each bubble center onto actual liquid magma pixels (`wasLavaPx`) and clips against solid stone crusts (`!wasLavaPx`).
    - Samples `hotIdx`, `midIdx`, and `rimIdx` dynamically from `system_palette[1..31]` by luminance so bubbles automatically match all 4 Caves lava color variants (Orange, Golden-Yellow, Poison Green, and Cyan-Teal) in real time as `CycleColors(1, 31)` animates.
    - **Phase 1 (`0%–72%` life):** Swelling 3D hemispherical lava blister (`maxRadX = 6..9 px`, `maxRadY = 4..6 px`, `domeLift = 5 px`) with dark cooled magma base skirt, glowing mid-body, and off-center incandescent top-left specular highlight.
    - **Phase 2 (`72%–100%` life):** Popping 2:1 isometric crater rim + 4 arcing molten splatter droplets (`dx, dy - arcLift`), triggering positional `PlaySfxLoc(LS_LAVABUBBLES, b.tile, false)` (with `220 ms` cooldown within 13 tiles of the player).

### 11.6 Ground Fog v3 (30 Hz Pre-Composited LUT Sheets, 2-Layer Isometric Camera Parallax, 4-Corner Light-Radius Feathering) & Lava Bubble Fixes (`Source/diablo.cpp`, `Source/engine/render/weather.cpp`, `Source/engine/render/ground_fog.cpp`)
- **Massive Performance Optimization (~5x–8x Faster, 30 Hz Pre-Composited LUT Sheets + Interior Tile Fast-Path):**
  - Added `UpdateCachedFogSheets30Hz(ticks, cfg)`, which updates two `256x256` L1-cache-resident pre-warped, sub-texel bilinearly drifted sheets (`gCachedFloorFog[256][256]`, `gCachedCanopyFog[256][256]`, and `gCachedCanopyLight[256][256]`) once every `33 ms` (`30 Hz`).
  - Inside `DrawGroundFogTileBase()`, each screen pixel performs only 2 direct `O(1)` byte array reads (`gCachedFloorFog[v1Idx][u1Idx]` and `gCachedCanopyFog[v2Idx][u2Idx]`) with zero per-pixel `SampleLutBilinear()` calls.
  - Added `fastInteriorTile` fast-path that skips `SampleTileFogState()` completely on interior floor tiles with no adjacent walls and no active entity wake, plus `gBubbleCountOnTile[MAXDUNX][MAXDUNY]` so `DrawGroundFogTileBase()` never scans `32x64` pixels on empty Caves lava tiles.
- **True 2-Layer Isometric Camera Parallax + Cross-Wind Drift Separation:**
  - **Layer 1 (Low Ground-Hugging Mist — `1.00x` Floor-Locked):** Locked to floor tiles `(tx * uvScale1, ty * uvScale1)`, pools in dark troughs, parts `100%` around player/monster/spell wakes, and feathers at walls.
  - **Layer 2 (Elevated Floating Cloud Canopy — `1.35x` Isometric Camera Parallax + Cross-Wind Shear):** Shifts across the floor by `+35%` of live camera movement (`camParU, camParV`), uses `1.5x` larger billowy cloud domes (`uvScale2 = (uvScale1 * 2) / 3`), drifts at a ~40° cross-wind angle relative to Layer 1, casts dark underside shadows (`litTrough`) onto Layer 1 below, and parts slightly less over ground wakes.
- **Slower, Lingering Entity & Spell Dispersion Recovery:**
  - Reduced `gFogHalfGrid` wake regrowth in `UpdateGroundFogSimulation()` to `+1` per 50ms tick when strongly parted (`density < 110`) and `+2` per tick when closing, so cleared trails behind the player and spells linger organically for ~6–7 seconds.
- **4-Corner Bilinear Light-Radius Feathering:**
  - Attenuates `crestShade` and `coreShade` through `lightTbl` on all dungeon types (including Hell `isDarkSmoke`) and computes 4-corner bilinear light-radius feathering (`cLight00, cLight10, cLight01, cLight11`) across the 3x3 tile neighborhood (`dLight`) for `lightIndex >= 8`, smoothly fading fog opacity (`wallFade * lightFade`) down to `0%` (`Blend6 -> 0`) at the edge of the light radius.
- **Caves Lava Bubble Shoreline Rock Margin (`±4px` X / `±3px` Y), ESC Menu Pause & Single-Instance Proximity Audio Loop (`SyncLavaBubbleAudio`):**
  - Eroded `safeLavaPx[32][64]` by `4px` horizontally and `3px` vertically from cave rock pixels (`rawLava`) and checked `bubbleFootprintFits()` so lava bubbles never touch or clip against shoreline rocks.
  - Paused color cycling (`diablo_color_cyc_logic()` in `Source/diablo.cpp`), rain/puddle splashes (`gWeatherSimTick` in `Source/engine/render/weather.cpp`), and lava bubbles (`UpdateCavesLavaBubblesSimulation()` / `EnsureLiveLavaBubbleShades()`) when the Single Player `ESC` menu (`gmenu_is_active()`) is open.
  - Replaced positional `PlaySfxLoc(LS_LAVABUBBLES, ...)` calls with `SyncLavaBubbleAudio()` using single-instance non-positional `PlayLoopingSFX(LS_LAVABUBBLES, lavaVolume)` (smoothly scaling volume from `-1750` at 15 tiles to `-150` adjacent to lava) and `StopSFX(LS_LAVABUBBLES)` immediately when opening the `ESC` menu, pausing, or leaving Caves.

### 11.7 Ground Fog v4 (2-Layer World-Locked Separation, Slow Drift & High-Contrast Hell Smoke), `LavaBubbles.wav` Loop Fix & Final Ambience Batch (`Source/effects.h`, `Source/effects.cpp`, `Source/engine/render/weather.cpp`, `Source/engine/render/ground_fog.cpp`)
- **Fix `LavaBubbles.wav` Continuously Restarting & Cutting Off (`Source/engine/render/weather.cpp` & `Source/effects.cpp`):**
  - **Root Cause:** `UpdateWeatherState()` is called every frame in `scrollrt.cpp` and invokes `ResetWeatherState()` whenever `leveltype != DTYPE_TOWN`. Having `StopSFX(LS_LAVABUBBLES)` inside `ResetWeatherState()` killed `LavaBubbles.wav` on every single dungeon frame right after `SyncLavaBubbleAudio()` started it.
  - **Fix:** Removed `StopSFX(LS_LAVABUBBLES)` and `StopSFX(LS_INSECTBUZZ)` from `ResetWeatherState()` so dungeon frames never interrupt active dungeon ambience loops; they are stopped only on `OnWeatherNewGame()`, on returning to Town (`OnWeatherLevelLoad`), inside `SyncLavaBubbleAudio()` / `SyncInsectSwarmAudio()`, and in `sound_update()` / `effects_play_sound()` when `!gbRunGame`.
- **Ground Fog v4 — 100% World-Locked Coordinates, 3.5x–4x Slower Sub-Texel Drift, Distinct 2-Layer Separation & Hell Smoke Visibility (`Source/engine/render/ground_fog.cpp`):**
  - **Zero Camera-Move Shift:** Removed `camWorldPxX` / `camParU` / `camParV` so both Layer 1 (`baseWorldU1 = tx * uvScale1`) and Layer 2 (`baseWorldU2 = tx * uvScale2 + 37`) are 100% world-locked to dungeon floor tiles and never slide in reaction to player walking.
  - **3.5x–4x Slower Sub-Texel Drift:** Increased `driftDivX` and `driftDivY` to `460..980` across all 6 dungeon presets and replaced integer `(warpDriftX >> 8)` indexing with sub-texel `SampleLutBilinear(gFogWarpLut, ...)` inside `UpdateCachedFogSheets30Hz()`.
  - **Distinct 2-Layer Volumetric Separation + SE Drop-Shadows:**
    - **Layer 1 (Low Ground Mist Bed):** Finer spatial scale (`uvScale1 = cfg.uvScale`), wider floor coverage (`floorCutoff = cfg.intensityCutoff`), slow creeping drift, shaded with `litCore` / `litTrough`.
    - **Layer 2 (Elevated 3D Cloud Puffs):** `2x` larger scale (`uvScale2 = cfg.uvScale / 2`), higher threshold (`canopyCutoff = cfg.intensityCutoff + 24`) forming distinct floating 3D cloud islands gliding at a ~65° cross-wind angle across Layer 1, highlighted with bright `litCrest` domes (`+36` opacity boost) and casting a dark `litTrough` drop-shadow (`+2, +2` texels SE) onto Layer 1 underneath.
  - **High-Contrast Hell Smoke (`DTYPE_HELL`):** Uses `crestShade = PAL16_GRAY + 5` (smoky ash-gray upper billow crests), `coreShade = PAL16_GRAY + 9` (dark smoldering charcoal smoke body), and `troughShade = 0` (Pure Black shadow troughs), making both layers clearly visible over Hell's floor while darkening smoothly to black at the edge of the light radius.
- **Removed Hive & Catacombs 3D Insect Swarms (`Source/effects.h`, `Source/effects.cpp`, `Source/engine/render/weather.cpp`, `Source/engine/render/ground_fog.cpp`):**
  - Scrapped and removed all `InsectSwarm` structs, level-entry seeding, per-frame simulation, rendering, and `LS_INSECTBUZZ` / `LS_INSECTDISPERSE` sound effects.
- **Tristram Snow, Blizzard (`SnowHeavy`) & Ash Storm (+35% Intensity & Longer-Lingering Ground Snowflakes, `Source/effects.h`, `Source/effects.cpp`, `Source/engine/render/weather.cpp`):**
  - Rolls with equal `1/3` probability per New Game session (`TownWeatherKind::Rain`, `Snow`, `AshStorm`) locked for the entire game session, toggling only between `Light` and `Heavy` after `>= 1` minute in a dungeon.
  - Increased `Snow` and `AshStorm` precipitation intensity by **+35%** for both `Light` (`LightSnowAshDropCount = 216` vs `160`) and `Heavy` (`HeavySnowAshDropCount = 567` vs `420`) variants, as well as ground settling particle density (`404‰` Heavy / `184‰` Light across `3` per-tile slots).
  - Extended ground snowflake linger duration (`cycleDurationMs = 1900 ms`, `animDurationMs = 1650 ms` vs `260 ms` rain splash, holding full-brightness crystal stages `0..2` across the first 60% of the lifecycle before gently melting away).
- **Ground Fog v5 — Non-Overlapping 31-Scanline Diamond, Organic Wispy Pattern, Bilinear Soft-Feathered Edges, True Darkening 3D Drop-Shadow & Cathedral Floor Torch Coverage (`Source/engine/render/ground_fog.cpp`, `Source/engine/render/scrollrt.cpp`):**
  - **Eliminated Highlighted Tiles & Diagonal Tile Seams:**
    1. Fixed the 2-pixel diagonal tile seam overlap in `DrawGroundFogTileBase()`: changed the diamond raster loop from 32 scanlines (`dy = 0..31` with `halfSpan(k) + halfSpan(k + 16) == 34`) to the exact 31-scanline partition (`dy = 1..31`, `halfSpan = (dy <= 16) ? (dy * 2) : ((32 - dy) * 2)`), where `halfSpan(k) + halfSpan(k + 16) == 32` so adjacent tiles never double-blend at shared edges.
    2. Restored the organic swirling FBM + ridge-filament pattern (`EnsureFogNoiseInitialized()`) and neutral limestone/ash shades (`Catacombs` `PAL16_GRAY + 6` / `PAL16_BEIGE + 5`) so fog forms distinct 3D banks and clear floor gaps (~52% Layer 1 coverage, ~26% Layer 2 cloud puffs) rather than tinting entire floor tiles uniformly.
  - **Eliminated Blocky Edges on Both Fog Layers:**
    - Increased per-tile UV resolution (`uvScale1 = 22..28`, `uvScale2 = 14..18`), replaced nearest-neighbor integer LUT truncation (`>> 8`) with per-pixel bilinear interpolation (`SampleLutBilinear(gCachedFloorFog, ...)` and `SampleLutBilinear(gCachedCanopyFog, ...)`), and replaced discontinuous threshold cutoffs with smooth excess-above-cutoff alpha feathering (`ApplySoftFogBlend`), eliminating staircase pixel blocks on both layers.
  - **True 3D Layer 2 Cloud Puffs + Darkening Cast Drop-Shadow:**
    - Implemented a 3-pass per-pixel compositor in `DrawGroundFogTileBase()`: Pass 1 renders Layer 1 low mist; Pass 2 samples elevated Layer 2 cloud density at a screen offset ~7 pixels above (`u2 + 2304, v2 + 2304`) and blends Pure Black (`0`) onto both bare floor and Layer 1 mist below to cast a genuine darkening 3D drop-shadow; Pass 3 renders Layer 2 cloud puffs with 3D NW-to-SE dome slope shading (`litCrest` -> `litCore` -> `Blend50(litTrough, litCore)`).
  - **Cathedral Standing Floor Torch Coverage (`dPiece == 269`):**
    - Updated `ComputeFogPassableTile()` and `ResetGroundFogLevel()` in `Source/engine/render/ground_fog.cpp` to allow Cathedral standing floor torches (`dPiece == 269`), non-light-blocking floor props (`!TileHasAny(piece, TileProperties::BlockLight)`), and freestanding single-tile props (`>= 3` walkable cardinal neighbors) to carry full ground fog without triggering wall fade-out, and added `DrawGroundFogEntitySubmersion()` around the base of Cathedral floor torches in `Source/engine/render/scrollrt.cpp`.

---

## 12. Torment Difficulty (`DIFF_TORMENT`): Blanket Hell + 30% Monster Stats & Maxed-Out Item Drops

### 12.1 `DIFF_TORMENT` Enum, UI, Hell Diablo Unlock Requirement, Portrait Skulls & Save/Load Persistence (`Source/levels/gendung.h`, `Source/DiabloUI/hero/selhero.cpp`, `Source/DiabloUI/multi/selgame.cpp`, `Source/automap.cpp`, `Source/discord/discord.cpp`, `Source/loadsave.cpp`)
- Added `DIFF_TORMENT` after `DIFF_HELL` in `enum _difficulty : uint8_t` (`Source/levels/gendung.h`) and updated `DIFF_LAST = DIFF_TORMENT`, automatically enabling the 4th difficulty skull indicator on hero selection portraits (`selhero.cpp`) when Diablo is slain on Torment.
- Added `"Torment"` to the Create Game difficulty selection list (`selgame_GameSelection_Select`, shifting list Y from `+ 282` to `+ 279` so all 4 difficulty tiers fit cleanly), game info panel (`selgame_GameSelection_Focus`), difficulty description (`selgame_Diff_Focus`), multiplayer level requirement (`heroLevel >= 35` in `IsDifficultyAllowed`), automap difficulty readout (`Source/automap.cpp`), and Discord Rich Presence (`DifficultyStrs` in `Source/discord/discord.cpp`).
- **Locked Until Hell Diablo Is Defeated (`heroRank >= 3`):** Tracked `heroRank = pInfo->herorank` (`player.pDiabloKillLevel`) in `UpdateHeroLevel` (`Source/DiabloUI/multi/selgame.cpp`) and synced `gSaveNumber = selhero_heroInfo.saveNumber` before Single Player difficulty selection (`Source/DiabloUI/hero/selhero.cpp`). Characters that have not yet slain Diablo on Hell difficulty (`heroRank < 3`) see `"Torment"` grayed out (`UiFlags::ColorUiSilver`) with a locked requirement note in the description panel, and attempting to start or join a Torment game in Single Player or Multiplayer displays `"Your character must defeat Diablo on Hell difficulty before you can enter a game of Torment difficulty."`.
- Updated `LoadGame()` (`Source/loadsave.cpp`) to validate `sgGameInitInfo.nDifficulty <= DIFF_LAST`.

### 12.2 Blanket Hell + 30% Monster Offensive & Defensive Stats (`Source/monster.h`, `Source/monster.cpp`, `Source/missiles.cpp`, `Source/loadsave.cpp`)
- Promoted `Monster::minDamage`, `maxDamage`, `minDamageSpecial`, `maxDamageSpecial`, and `armorClass` from `uint8_t` to `uint16_t` (`Source/monster.h`) so high-tier monsters and bosses do not overflow `255` when scaled by `+30%` over Hell (`* 130 / 100`).
- Scaled monster `maxHitPoints`/`hitPoints`, `minDamage`/`maxDamage`, `minDamageSpecial`/`maxDamageSpecial`, `armorClass`, `toHit`, `toHitSpecial`, `level` (which drives hit/block/stun/regen/drop-tier formulas), `exp`, monster kill history (`PrintMonstHistory`), and fixed-damage monster missiles (`AddChargedBolt`, `AddChargedBoltBow`, `AddFireWall`, `ProcessAcidSplate`) to **130% of their `DIFF_HELL` values**, while using `resistanceHell` and enabling Hell Diablo's exclusive unique loot drops (`SpawnLoot`).
- Preserved binary save file compatibility in `SaveMonster` (clamping `uint16_t` damage/AC fields to `uint8_t`) while recalculating unclamped `uint16_t` Torment monster damage and AC in `LoadMonster`.

### 12.3 Maxed-Out Item Stat Rolls on `DIFF_TORMENT` (`Source/items.h`, `Source/items.cpp`, `Source/pack.cpp`, `Source/msg.cpp`)
- Added `CF_TORMENT = 1 << 1` to `enum icreateinfo_flag2` (`Item::dwBuff`) and preserved it across `InitializeItem`, `GetItemAttrs`, `UnPackItem` (`Source/pack.cpp`), and network `RecreateItem` (`Source/msg.cpp`) so items generated in Torment retain their maxed-out stats across save/load and character unpacking.
- Every rolled item stat (`RndPL` via `SaveItemPower` for all magic prefixes, suffixes, To-Hit bonuses, and unique item variable powers; `GetItemAttrs` for base armor class `iMaxAC` and `+30%` max gold piles; `GetStaffSpell` for `sStaffMax` charges; `ItemRndDur` for full `100%` `item._iMaxDur` starting durability) still consumes its exact `GenerateRnd(...)` call so LCG state and `GetTranslatedItemNameMagical` never desync, and returns the **maximum possible roll**.

### 12.4 Closed Realm Server-Vault Sync (`IsItemAvailable`) & Ground Fog v6 / Palette / Weather / Audio Polish (`Source/items.cpp`, `Source/engine/palette.cpp`, `Source/engine/render/ground_fog.cpp`, `Source/engine/render/weather.cpp`)
- **Client-Server `IsItemAvailable()` Parity (`Source/items.cpp`):**
  - Whitelisted `IsAnyOf(i, IDI_SORCERER_DIABLO, IDI_BARBARIAN)` before `i <= 160` in `IsItemAvailable(int i)` when `!gbIsHellfire` so `UnPackItem()` (`RemapItemIdxFromDiablo(5) -> 166`) validates the Sorcerer's starting staff (`IDI_SORCERER_DIABLO = 166`) and Barbarian's starting club (`IDI_BARBARIAN = 132`) identically to the Closed Realm Server-Vault without affecting dungeon drop LCG (`iRnd == IDROP_NEVER`).
- **Hell Red Palette Preservation & Caves-Only Lava Variants (`Source/engine/palette.cpp`):**
  - Replaced `ApplyProceduralPaletteShift` (which performed a global `35°..325°` HSV hue rotation on all dungeons, turning Hell teal) with `ApplyLevelPaletteVariation`, which restricts procedural lava recoloring (`ApplyCavesLavaVariant`: Molten Magma Orange-Amber, Sulfuric Brimstone Golden-Yellow, and Poison Green) strictly to `DTYPE_CAVES` (`indices 1..31`).
  - Updated `LoadRndLvlPal()` for `DTYPE_HELL` to preserve authentic red blood/lava/flesh entries (`1..31` and red-dominant entries in `32..127`) from vanilla `levels\l4data\l4_{rv}.pal`.
- **Ground Fog v6 — Continuous Float FBM, 1:1 Texel Resolution, Lively Internal Swirl, Pure Neutral `PAL16_GRAY` Shading, 4x4 Bayer Dither & O(1) High-FPS Lookup (`Source/engine/render/ground_fog.cpp`):**
  - Replaced integer domain-warp coordinate truncation in `EnsureFogNoiseInitialized()` with continuous floating-point `ValueNoiseTileableFloat(float fx, float fy, ...)`, increased `uvScale1 = 64` (`1:1` texel-to-pixel resolution) and `uvScale2 = 44`, and applied a `4x4` Bayer dither matrix (`Bayer4x4`, `-15..+15`) to eliminate blockiness and contour rings.
  - Restored lively counter-rotating internal swirl motion in `UpdateCachedFogSheets30Hz()` (`warpDriftX1/Y1`, `warpDriftX2/Y2` with amplitudes `* 28..32` and `* 16..18`) decoupled from slow room travel, and precomputed `gCachedCanopySlope[256][256]` at 30 Hz so `DrawGroundFogTileBase()` uses `O(1)` array reads for locked 60+ FPS.
  - Replaced `PAL16_BEIGE` (Diablo 1's salmon/red-tan ramp `192..207`) with pure neutral `PAL16_GRAY` (`240..254`) and added `ShadeFogColor()` so `PAL16_GRAY` never snaps to `0` (`Pure Black`) at `lightIndex >= 6` in Hell, making both fog layers and the darkening `Pure Black (0)` drop-shadow clearly visible in Cathedral, Catacombs, Caves, Hell, Hive, and Crypt.
- **Caves Lava Bubbles Below Fog & 6-Tile Proximity Audio (`Source/engine/render/ground_fog.cpp`):**
  - Moved `DrawCavesLavaBubblesTile()` before the ground fog compositor in `DrawGroundFogTileBase()` so lava bubbles render underneath the mist, and gated `SyncLavaBubbleAudio()` (`LS_LAVABUBBLES`) to `MaxHearRadius = 6` tiles with `dLight[x][y] < LightsMax` (visible within light radius).
- **Tristram Snow & AshStorm Visibility (+35% Density & 2.1s Ground Linger, `Source/engine/render/weather.cpp`):**
  - Increased `MaxRainDrops = 720` (`LightSnowAshDropCount = 320`, `HeavySnowAshDropCount = 720`), placed `82%` of Snow/AshStorm particles in visible air layers `1` and `2` (unoccluded by `gBgRainMask`), and boosted ground settling snowflakes to `4` slots per tile (`460‰` Heavy / `220‰` Light) with `2100 ms` linger duration.
- **Static `libwinpthread` Single-Executable Packaging:**
  - Removed dynamic `libwinpthread.dll.a` import stubs from the MinGW-w64 sysroot so `dx-eternity.exe` links `libwinpthread.a` statically and never requires `libwinpthread-1.dll` at launch.


### 12.5 Ground Fog Polish (Restored `nice-fog2.png` Smoky Shader, Seamless Isometric UV Fix, -40% Travel/Swirl Speed & +35% Open Floor Space), Lava Bubble Flicker/Audio Fix, Pure White Snow (+30% Size) & Horizontal Whirlwind AshStorm (`Source/engine/render/ground_fog.cpp`, `Source/engine/render/weather.cpp`)
- **Restored `nice-fog2.png` Smoky Shader, Seamless Vertex Interpolation, -40% Speed & +35% Free Space (`Source/engine/render/ground_fog.cpp`):**
  1. **Root-Cause Coordinate Sign Fix:** In `scrollrt.cpp`, `tilePosition.x++` steps `(+32, +16)` in screen pixels and `tilePosition.y++` steps `(-32, +16)`. Fixed `u256 = (relY * 2 + relX) * 4 + 128` and `v256 = (relY * 2 - relX) * 4 + 128` (and `CarveHalfTileEntityWake`) so adjacent tiles share exact world-space coordinates across boundaries instead of mirroring horizontally per tile.
  2. **Shared Tile-Grid Vertex Lighting & Density Interpolation (`SampleSharedGridVertex`):** Replaced flat per-tile `dLight[tx][ty]` shade steps and asymmetric neighbor averaging with exact shared tile-grid vertex evaluation at `(tx, ty), (tx+1, ty), (tx, ty+1), (tx+1, ty+1)` and scanline-linear fixed-point stepping (`wFixed += wStep`, `lFixed += lStep`), completely eliminating 64x32 diamond tile outlines.
  3. **Restored `nice-fog2.png` (`Ground Fog v6`) Smoky Visuals, Step 1 (-40% Speed) & Step 2A (+35% More Open Floor Space):**
     - **Smoky Multi-Tier Blending (`paletteTransparencyLookup`):** Restored `Blend6..Blend50` (`ApplySoftFogBlend`), `Bayer4x4` (`-15..+15`) sub-pixel dithering, `PAL16_GRAY + 3 / + 6 / + 10` shades, Pass 2 `Pure Black (0)` drop-shadows (`Blend19/12/6(0, outPx)`), and 2:1 isometric floor UV perspective (`uvScale1 = 64` for Layer 1, `uvScale2 = 44` for Layer 2).
     - **Step 1 — 40% Slower Travel & Internal Swirl (`UpdateCachedFogSheets30Hz`):** Scaled Layer 1 travel (`driftX1/Y1`), Layer 2 cross-wind travel (`driftX2/Y2`), and counter-rotating domain-warp swirl (`warpDriftX1/Y1`, `warpDriftX2/Y2`) to `0.60x` speed (`-40%`).
     - **Step 2A — +35% More Open Floor ("Free") Space (`EnsureFogNoiseInitialized` & `GetLevelFogConfig`):** Modulated `gFogNoiseLut` and `gFogCanopyNoiseLut` with a low-frequency clearing envelope (`macroEnvelope = 0.84F + 0.16F * macroNorm`), shifted noise normalization, and raised `intensityCutoff` (`92..98`), reducing fog floor coverage by ~35% (increasing bare-stone free space from ~30% to ~55%) while keeping 100% peak brightness and smoky gradients inside each fog bank.
     - **Step 2B — Non-Repeating Organic Fog Distribution & Asynchronous Dual-Sheet Interference (`EnsureFogNoiseInitialized`, `UpdateCachedFogSheets30Hz`, `DrawGroundFogTileSpan`):** Eliminated the 4x4-tile repeating clone pattern (`UvScale1 = 64` on a `256x256` LUT with power-of-two harmonics `2, 4, 8, 16`) by replacing single-sheet sampling with two independent world sheets (`gCachedFloorFog` + `gCachedFloorFogB` and `gCachedCanopyFog` + `gCachedCanopyFogB`) built from non-harmonic coprime lattice periods (`5, 11, 21, 37` and `3, 7, 15, 29` for Layer 1; `4, 9, 17, 31` and `3, 6, 13, 25` for Layer 2), sampled at incommensurate coprime scales (`UvScale1A = 23` [11.1x11.1 tiles] and rotated `(15, 8)` [15.1x15.1 tiles, rotated 28°]; `uvScale2A = 19` [13.5x13.5 tiles] and rotated `(12, 7)` [18.4x18.4 tiles, rotated 30°]) with counter-rotating internal swirl and diverging wind vectors, and shaped via `gFogFloorCurveLut` / `gFogCanopyCurveLut` to preserve the exact ~55% open floor space and `nice-fog2.png` smoky shader. Also removed `/usr/x86_64-w64-mingw32/lib/libpthread.dll.a` alongside `libwinpthread.dll.a` so `-pthread` links `libpthread.a` statically with zero `libwinpthread-1.dll` runtime dependency.
     - **Step 2C — Locked 60+ FPS Dual-Sheet Inner-Loop Optimization (`EnsureFogNoiseInitialized`, `UpdateCachedFogSheets30Hz`, `DrawGroundFogTileSpan`):** Pre-scaled Sheet A (`0..144`) and Sheet B (`0..111`) in `EnsureFogNoiseInitialized()` to eliminate per-pixel weight multiplications, pre-cached `gCrestByLight` / `gCoreByLight` / `gTroughByLight` / `gLowerDomeByLight` once at initialization, gated per-pixel interpolation behind a 1-tap coarse bound (`hasL1`, `hasL2`, `hasS2`) that immediately skips ~55% bare-floor pixels with zero bilinear lerps and reduces `SampleLutBilinear` calls by **15x** (`6.00 -> 0.40` calls/pixel), and split `UpdateCachedFogSheets30Hz()` into 8 interleaved 32-row slices with direct warp-row pointer reads (cutting sheet-update CPU overhead by **3.5x**).
- **Caves Lava Bubble Flicker Fix & 2.5x Smooth Audio Distance (`Source/engine/render/ground_fog.cpp`):**
  - Fixed rapid bubble flickering by rendering `gLavaCrustIdx`, `gLavaMidIdx`, `gLavaBrightIdx`, and `gLavaSpecIdx` directly from live cycled palette indices `1..31` (without double-cycling through `LightTables`), locking each bubble's `IsSafeLavaFootprint` check to initial spawn snap, and extending `swellTicks` to `60..91` ticks (`3.0–4.55 s`).
  - Increased `MaxHearRadius` by **2.5x** from `6` to `15` tiles in `SyncLavaBubbleAudio()` with a smooth quadratic distance attenuation curve (`-1950` at `15` tiles to `-150` adjacent) and removed the abrupt `dLight` visibility cutoff.
- **Pure White Ground & Falling Snowflakes (+30% Size, Layer 0 Building Occlusion & ~74–95% Transparent Melting Ground Snow), Chaotic Horizontal Whirlwind `AshStorm` (+35% Intensity, Additional +30% Active Particle Size, +15% Transparency, Balanced Layer Speeds & No Floating Whips/Wisps) & Equal 25% 4-Weather Spawn Roll (`Source/engine/render/weather.cpp`):**
  - **Pure Neutral White Snow & ~74–95% Transparent Melting Ground Snowflakes:** Added `BlendSnowWhitePx()` / `PlotSnowWhitePx()` quantizing blended snow strictly within the neutral `PAL16_GRAY + 1..14` ramp so snowflakes on brown Town dirt are 100% pure white/silver-gray and never match pinky-orange `PAL16_BEIGE` palette entries, and made ground settling/melting snowflakes **~55–60% more transparent than falling snow** (`whiteWeight256 = 66/38/28` [74.2%–89.1% transparent] in stages `0..2`, `44/24` [82.8%–90.6% transparent] in stage `3`, and `24/14` [90.6%–94.5% transparent] in stage `4` vs Layer 1 falling snow `215/165` [16–35% transparent]) so ground flakes sit subtly on the ground and never blend with airborne snow.
  - **+30% Falling Snowflake Size & Layer 0 Building Occlusion:** Increased falling snowflake sizes by **+30%** across Layer 0 (`5px` symmetric crystal), Layer 1 (`9px` crisp symmetric crystal), and Layer 2 (`13px` soft DoF symmetric crystal). Assigned `40%` of snowflakes and ash particles to Layer 0 (`InitRainDrop`, matching Rain's `42%`) and composited `gBgRainMask` onto outdoor walkable ground tiles inside `DrawWeatherGroundTile()` right before `mt[2..15]` (roofs, walls, trees, arches) and closer solid building tiles/entities are drawn, providing true building occlusion for Layer 0 Snow, Rain, and AshStorm.
  - **Removed Floating Whips / Wisps from Snow & AshStorm:** Restricted `gSteamFogBanks` (`DrawSingleSteamFogBank`) strictly to `Rain` (`gTownWeatherKind == TownWeatherKind::Rain`), removed protruding Blizzard whip tails from falling snowflakes, and replaced S-curve ribbon whips in `AshStorm` with compact, irregular 2D tumbling ash flakes / sand clusters.
  - **Chaotic Horizontal Whirlwind `AshStorm` (+35% Intensity for Both Variants, Additional +30% Active Particle Size, +15% Transparency & Layer Speed Fix):** Boosted `AshStorm` particle counts by **+35%** for both Light (`LightAshDropCount = 513`) and Heavy (`HeavyAshDropCount = 1148`) variants as well as ground skittering ash density (`7` slots / `702‰` in Heavy, `4` slots / `378‰` in Light); decoupled horizontal velocity from Rain's high Layer 2 `drop.speedScale` (`1.65..2.15`) using normalized per-particle speed (`0.68..1.32`) and balanced layer multipliers (`0.74x` Layer 0, `0.94x` Layer 1, `1.08x` Layer 2); added multi-frequency gust envelopes (`0.42x..1.65x`), 2-octave vertical vortex eddies, and per-particle thermal updraft/downdraft bias; and increased active particle sizes by another **+30%** across Layer 0 (`9–10px` 2D cluster), Layer 1 (`15–16px` irregular 2D cluster), Layer 2 (`23px` soft DoF 2D cluster), and ground skittering clusters (`11px -> 8px -> 5px`).
  - **Equal 25% Spawn Probability for All 4 Weather Types:** Updated `RollRainIntensity()` to use a hardware-entropy-shuffled 4-bag (`0 = Rain`, `1 = Snow`, `2 = Blizzard`, `3 = AshStorm`), guaranteeing an exact **25% spawn chance** for each of the 4 weather types on New Game while keeping `ground_fog.cpp` completely untouched.

---

## 13. Closed Realm Client — Step 1: Account Creation, Login/Attestation, Server Character Vault, Game Lobby & Gameplay Ledger Hooks

### 13.1 Wire Protocol & `RealmClient` Socket Layer (`Source/net/realm_protocol.hpp`, `Source/net/realm_client.h`, `Source/net/realm_client.cpp`, `Source/CMakeLists.txt`)
- Added `Source/net/realm_protocol.hpp` matching the Closed Realm Server's exact binary wire layout (`#pragma pack(push, 1)`, `REALM_PROTOCOL_MAGIC = 0x44584552` `"DXER"`, `REALM_PROTOCOL_VERSION = 1`, `RealmPacketHeader` [16B], `PkItemStruct` [19B], `RealmPlayerPack` [1262B with `pDiabloKillLevel` at byte offset `1261`], `RealmCmdGItem` [30B], and all `OP_AUTH_*`, `OP_ATTEST_*`, `OP_HERO_*`, `OP_STASH_*`, `OP_GAME_*`, and gameplay ledger opcodes with compile-time `static_assert` size checks).
- Implemented `RealmClient` (`Source/net/realm_client.cpp`) using cross-platform TCP sockets (`Winsock2` on Windows / BSD sockets on POSIX, linked with `ws2_32` on MinGW):
  - `EnsureConnectedAndAttested()`: Connects to `sgOptions.Network.szRealmHost` : `sgOptions.Network.realmPort`, requests a 32-byte server challenge nonce (`OP_AUTH_CHALLENGE_REQ`), computes the client binary SHA-256 + libsodium `crypto_auth_hmacsha256` attestation proof, and completes `OP_ATTEST_HANDSHAKE_REQ`.
  - `RegisterAccount()` & `LoginAccount()`: Computes `crypto_pwhash_scryptsalsa208sha256` (`OPSLIMIT_INTERACTIVE`, `MEMLIMIT_INTERACTIVE`) with deterministic per-username salt (`"DXEternityRealmSaltV1:" + lowercase(username)`) and executes `OP_AUTH_REGISTER_REQ` / `OP_AUTH_LOGIN_REQ`.
  - `ConvertClientPackToRealmPack()` & `ConvertRealmPackToClientPack()`: Translates between the client's 1266-byte `PkPlayerStruct` and the server's 1262-byte `RealmPlayerPack` (`pDiabloKillLevel` at byte `1261`).

### 13.2 Configurable Realm Server IP & Port in `diablo.ini` (`Source/options.h`, `Source/options.cpp`)
- Added `[Network] Realm Host` (default `"127.0.0.1"`), `[Network] Realm Port` (default `6112`, range `1..65535`), and `[Network] Realm Username` to `NetworkOptions` in `Source/options.h` and `Source/options.cpp`, persisted automatically via `SaveOptions()`.

### 13.3 Closed Realm Connection Provider, Account UI & Game Lobby (`Source/storm/storm_net.hpp`, `Source/dvlnet/abstract_net.cpp`, `Source/dvlnet/loopback.cpp`, `Source/DiabloUI/multi/selconn.cpp`, `Source/DiabloUI/multi/selgame.cpp`)
- Added `SELCONN_REALM` to `enum conn_type` and listed `"Closed Realm (DX:Eternity)"` as the top multiplayer connection provider in `selconn.cpp`.
- Implemented `RunClosedRealmAccountDialog()` in `Source/DiabloUI/multi/selconn.cpp` with `"Log In"`, `"Create Account"`, `"Change Server IP"`, and `"Cancel"` actions, modal `UiSelectizzaDialog` text inputs for Username, Password, and `IP` / `IP:Port`, and descriptive error popups via `UiSelOkDialog`.
- Routed `SELCONN_REALM` in `abstract_net::MakeNet()` to `dvlnet::loopback` (with `loopback::join()` returning `plr_single`) so the client never binds local TCP/UDP port `6112` when `dx-eternity-realm.exe` is running on the same machine.
- Updated `selgame.cpp` for `provider == SELCONN_REALM`: queries active realm games via `ListGames()`, prompts for a game name on `"Create Game"` (`CreateGame()`), and joins selected lobby games via `JoinGame()` while applying the server's authoritative difficulty and `gameSeed` (`sgGameInitInfo.dwSeed`).

### 13.4 Server-Authoritative Character Vault, Stash & Gameplay Ledger Hooks (`Source/pfile.cpp`, `Source/loadsave.cpp`, `Source/menu.cpp`, `Source/diablo.cpp`, `Source/monster.cpp`, `Source/objects.cpp`, `Source/inv.cpp`, `Source/msg.cpp`)
- Routed `pfile_ui_set_hero_infos`, `pfile_ui_save_create`, `pfile_delete_save`, `pfile_read_player_from_save`, `pfile_write_hero`, `sfile_write_stash`, and `LoadStash` through `GetRealmClient()` whenever `gbIsClosedRealm` is active, and reset `gbIsClosedRealm = false` when entering Single Player (`menu.cpp`).
- Wired `NotifyFloorTransition()` in `LoadGameLevel()` (`diablo.cpp`), `HandleMonsterKill()` in `SpawnLoot()` (`monster.cpp`, spawning the server's authoritative `RealmCmdGItem` drops via `RecreateItem`), `HandleChestOpen()` in `GetChestItems()` (`objects.cpp`), `NotifyItemPickup()` in `AutoGetItem`/`CheckInvPaste`/`CheckBookLevel` (`inv.cpp`), and `NotifyItemDrop()` in `NetSendCmdGItem`/`NetSendCmdPItem` (`msg.cpp`) so every item minted, picked up, or dropped is recorded in the server's active game ledger and passes `AuditCharacterSaveConservation` on `OP_HERO_SAVE_REQ`.

### 13.5 Automap Game Name Readout Fix, Blank Default Game Name, Closed Realm Speed Cap & Built-In Red-Team / Chaos Security Test Hotkeys (`Source/automap.cpp`, `Source/dvlnet/loopback.cpp`, `Source/DiabloUI/multi/selgame.cpp`, `Source/net/realm_client.*`, `Source/diablo.cpp`)
- **Automap Game Name Readout (`Source/automap.cpp`, `Source/dvlnet/loopback.cpp`):**
  - Set `IsLoopback = !gbIsClosedRealm` in `loopback::create()` / `loopback::join()` and updated `DrawAutomapText()` so opening the Automap in a Closed Realm game displays `Game: <GameName>` and `Password: <GamePassword>` (or `Public Game`) in the top-left corner instead of `"Offline Game"`.
- **Blank Default Game Name & Speed Cap (`Source/DiabloUI/multi/selgame.cpp`):**
  - Cleared `selgame_Ip[0] = '\0'` in `UiInitGameSelectionList()`, `PromptRealmCreateGameName()`, and `selgame_GameSelection_Select()` when `provider == SELCONN_REALM` so the Create/Join Game Name field starts completely blank instead of pre-filling the character/account name.
  - Restricted the Closed Realm game speed selector to `Fast (30Hz)` and `Normal (20Hz)` and passed `tickRate` in `GameCreateRequestPayload` / `GameCreateOrJoinResponsePayload` to match `dx-eternity-realm`.
- **Built-In Red-Team / Chaos Security Test Hotkeys (`#ifdef REALM_CHAOS_TEST`, `Source/net/realm_client.*`, `Source/diablo.cpp`, `Source/CMakeLists.txt`):**
  - Added `RealmClientLog` (`<PrefPath>/dx-eternity-client-realm.log`), `RealmClient::SendRawRpc`, and `RunRealmChaosExploitTest(int exploitId)` triggered by pressing **`Ctrl+Alt+F5`..`F10`** in-game when `gbIsClosedRealm == true`:
    - `Ctrl+Alt+F5`: Simulates Memory Trainer (`+500,000` Gold & `250` Base Strength) and sends `OP_HERO_SAVE_REQ` (`expect ERR_SAVE_AUDIT_FAILED = 19`).
    - `Ctrl+Alt+F6`: Simulates Item Dupe Trainer (clones equipped weapon `InvBody[INVLOC_HAND_LEFT]` into `InvList[0]`) and sends `OP_HERO_SAVE_REQ` (`expect ERR_SAVE_AUDIT_FAILED = 19`).
    - `Ctrl+Alt+F7`: Sends 1-Shot God-Mode Diablo Kill RPC (`MT_DIABLO`, `combatDurationMs = 10ms`, `maxSingleHitDealt = 99999`) via `OP_MONSTER_DROP_REQ` (`expect ERR_ANOMALY_TTK_VIOLATION = 16`).
    - `Ctrl+Alt+F8`: Sends illegal Town-to-Hell-16 Floor Warp RPC (`currlevel -> 16`) via `OP_FLOOR_TRANSITION_REQ` (`expect ERR_ANOMALY_FLOOR_GATE_VIOLATION = 18`).
    - `Ctrl+Alt+F9`: Sends Forged Ground Item Pickup RPC (`itemUid = 0xDEADBEEF`) via `OP_ITEM_PICKUP_REQ` (`expect ERR_ITEM_NOT_ON_GROUND = 15`).
    - `Ctrl+Alt+F10`: Sends Unbacked Over-Cap Stash Gold Save RPC (`stashGold = 999,999`) via `OP_STASH_SAVE_REQ` (`expect ERR_SAVE_AUDIT_FAILED = 19`).

### 13.6 Closed Realm Create Game (`ERR_MALFORMED_PACKET`) Fix & `"Save Password"` Feature (`Source/DiabloUI/multi/selgame.cpp`, `Source/net/realm_client.cpp`, `Source/DiabloUI/multi/selconn.cpp`)
- **Closed Realm Create Game Fix (`Source/DiabloUI/multi/selgame.cpp`, `Source/net/realm_client.cpp`):**
  - Replaced the nested `PromptRealmCreateGameName()` modal event loop (which ran re-entrantly inside `UiPollAndRender()` -> `UiFocusNavigationSelect()`) with a proper non-blocking UI state screen (`selgame_RealmGameName_Init` / `selgame_RealmGameName_Select` / `selgame_RealmGameName_Esc`) entered right after `selgame_Speed_Select()` on Closed Realm (`provider == SELCONN_REALM`).
  - Added client-side trimming and validation (`IsValidRealmLobbyGameName`, `2..28` characters, `[A-Za-z0-9_ -]`) matching the server's `ValidateLobbyName()` rules before sending `OP_GAME_CREATE_REQ`, preventing 1-character or invalid game names from triggering `ERR_MALFORMED_PACKET` (`"Malformed packet payload"`).
  - Synced `GetRealmClient().SetActiveCharId(GetRealmClient().GetSlotCharId(gSaveNumber))` in `UpdateHeroLevel()` and added automatic fallback resolution in `RealmClient::CreateGame()` and `RealmClient::JoinGame()` when selecting an existing character from the hero list prior to `pfile_read_player_from_save`.
- **Closed Realm `"Save Password"` Toggle & Plaintext Persistence (`Source/DiabloUI/multi/selconn.cpp`):**
  - Added a `"Save Password: ON / OFF"` toggle item to `RunClosedRealmAccountDialog()` accompanied by `"Warning: Only save your password on a private machine you trust."`.
  - Persists credentials to `realm_credentials.txt` in the game directory (`paths::BasePath() + "realm_credentials.txt"`, with fallback to `paths::PrefPath()`), pre-filling username and password on subsequent logins when enabled and deleting `realm_credentials.txt` immediately when toggled off.

### 13.7 Task Batch C-1: Server-Only Loot Authority (`CR-SYNC-2`), Anti-Scam Name Check (`A16`), Password Masking (`A1`) & 1-Page Physical-Gold Stash (`A3`)
- **CR-SYNC-2 — Server-Only Loot Oracle Authority (`Source/monster.cpp`, `Source/items.cpp`):**
  - Explicitly gated the client-side 2% Hell/Torment Diablo unique drop rolls (`UITEM_KADISFURY`, `UITEM_APOSTATESCROOK`, `UITEM_LOXLEYSBEND`) in `SpawnLoot()` behind `!gbIsClosedRealm` in addition to the early `GetRealmClient().HandleMonsterKill()` return.
  - Suppressed local random loose dungeon floor equipment generation in `InitItems()` and `SetupBaseItem()` (`delta == true`) when `gbIsClosedRealm == true` while preserving `AddInitItems()` pre-placed floor potions (`IDI_MANA` / `IDI_HEAL`) and deterministic LCG seed progression.
- **A16 — Client-Side Anti-Scam Character Name Validation & Server Rejection Popup (`Source/DiabloUI/hero/selhero.cpp`, `Source/pfile.cpp`):**
  - Added case-insensitive reserved substring check (`IsReservedClosedRealmHeroName`) rejecting names containing `"eternity"`, `"diablo"`, `"official"`, `"support"`, `"blizzard"`, `"admin"`, `"moderator"`, `"warden"`, `"system"`, or `"staff"`.
  - When `IsReservedClosedRealmHeroName` triggers or `GetRealmClient().CreateHero(...)` returns `false` / non-OK on Closed Realm, displays `"That character name is reserved or not allowed on Closed Realm."` via `UiSelOkDialog`, clears `hero_names[saveNum]` / `SetSlotCharId(saveNum, 0)`, and returns to character creation without creating a local hero slot.
- **A1 — Login UX Password Masking (`Source/DiabloUI/multi/selconn.cpp`, `Source/DiabloUI/ui_item.h`, `Source/DiabloUI/diabloui.cpp`):**
  - Added `m_masked` support to `UiEdit` (rendering `'*'` per character in `diabloui.cpp`) and `SetText()` to `UiArtTextButton`.
  - Masked password input with `'*'` by default during Closed Realm `Log In` and `Create Account`, and added an interactive `"Show / Hide Password"` toggle button (`Tab` / `F2` or mouse click) inside the password entry dialog as well as in the `RunClosedRealmAccountDialog()` menu list.
- **A3 — 1-Page Shared Account Stash & Physical Gold Enforcement (`Source/qol/stash.h`, `Source/qol/stash.cpp`, `Source/net/realm_client.cpp`):**
  - When `gbIsClosedRealm == true`, locked Stash to 1 single `10x10` page (`page = 0`, `MaxStashItems = 100`), disabled and visually masked the multi-page navigation arrows and virtual gold deposit/withdraw buttons, and displayed `GetPhysicalStashGoldTotal()` in the stash gold readout.
  - Updated `CheckStashPaste()`, `AutoPlaceItemInStash()`, `LoadStashFromRealm()`, and `SaveStashToRealm()` so gold in Closed Realm is stored strictly as physical `IDI_GOLD` stacks (`<= 5,000g` per slot, `<= 300,000g` total across the stash) with virtual `stashGold = 0` in `OP_STASH_SAVE_REQ`.

### 13.8 Task Batch C-2: Password Toggle Label Fit Fix (`A1`) & Main Menu `"DXE (Closed Realm)"` Promotion (`A20`) (`Source/DiabloUI/multi/selconn.cpp`, `Source/DiabloUI/mainmenu.cpp`, `Source/menu.cpp`)
- **A1 UI Fit Fix — Shortened Password Toggle Label (`Source/DiabloUI/multi/selconn.cpp`):**
  - Replaced the overflowing `"Show / Hide Password: *"` / `"Show / Hide Password: ABC"` menu item in `RunClosedRealmAccountDialog()` and `"Show / Hide Password: HIDDEN (*)"` / `"Show / Hide Password: SHOWN"` button text in `RunTextPromptDialog()` with compact `"Show Password"` (when masked) and `"Hide Password"` (when unmasked) labels that fit cleanly within the 285px button/menu bounds.
- **A20 — Promoted `"DXE (Closed Realm)"` to Main Menu & Hid `"Multiplayer"` Menu (`Source/DiabloUI/mainmenu.cpp`, `Source/DiabloUI/multi/selconn.cpp`, `Source/menu.cpp`):**
  - Replaced `"Multi Player"` on the Main Menu (`MainmenuLoad` in `Source/DiabloUI/mainmenu.cpp`) with `"DXE (Closed Realm)"` right below `"Single Player"`.
  - Updated `InitMultiPlayerMenu()` (`Source/menu.cpp`) and `UiSelectProvider()` (`Source/DiabloUI/multi/selconn.cpp`) so selecting `"DXE (Closed Realm)"` sets `provider = SELCONN_REALM` and `gbIsClosedRealm = true` and opens `RunClosedRealmAccountDialog()` directly without going through the old Multiplayer connection selector menu.
  - Ensured cancelling/backing out from either Closed Realm login (`!RunClosedRealmAccountDialog()`) or Hero Select (`!SNetInitializeProvider(provider, selconn_GameData)`) resets `gbIsClosedRealm = false` and returns `false` directly to the Main Menu.

### 13.9 Task Batch C-3: `diablo.ini` `showrealmmenu` Gate (`A21`), Vanguard & Adrenaline Client Rename (`D7`), Female Vanguard Black Hair / Grey Armor Recolor (`D1`) & Custom Portrait PNG (`ui_art/vanguard.png`)
- **A21 — Gate `"DXE (Closed Realm)"` via `diablo.ini` `showrealmmenu 0/1` (`Source/options.h`, `Source/options.cpp`, `Source/DiabloUI/mainmenu.cpp`, `Source/DiabloUI/diabloui.cpp`):**
  - Added `OptionEntryBoolean showRealmMenu` (`"showrealmmenu"` in `[Game]`, default `false` / `0`) to `GameplayOptions`.
  - When `showrealmmenu=0` (default), `"DXE (Closed Realm)"` is rendered on the Main Menu with `UiFlags::ColorUiSilver | UiFlags::ElementDisabled` (stripping `ColorUiGold` in `Render(const UiList &)` so it renders greyed out without spinning pentagrams) and ignores clicks/Enter in `HandleMouseEventList()`, `UiFocusNavigationSelect()`, and `UiMainMenuSelect()`.
  - When `showrealmmenu=1` in `diablo.ini`, `"DXE (Closed Realm)"` renders normally in gold and launches the Closed Realm login flow.
- **D7 — Client-Only Rename (`Barbarian` -> `"Vanguard"`, `'Rage'` -> `'Adrenaline'`, `Source/playerdat.cpp`, `Source/spelldat.cpp`, `Source/DiabloUI/hero/selhero.cpp`):**
  - Renamed player-facing class display strings for `HeroClass::Barbarian` from `"Barbarian"` to `"Vanguard"` and renamed `SpellID::Rage` from `"Rage"` to `"Adrenaline"` while preserving internal C++ enums, save layouts, and Closed Realm class IDs.
- **D1 — Female Vanguard Sprite Recolor (`Source/engine/trn.cpp`):**
  - Implemented `BuildVanguardTRN()` in `GetClassTRN(Player &player)` for `HeroClass::Barbarian`, remapping Rogue hair ramps (`PAL16_ORANGE` / `PAL8_ORANGE`) to jet-black / dark charcoal (`PAL16_GRAY + 9..14`) and armor ramps (`PAL16_YELLOW`, `PAL8_YELLOW`, `PAL16_RED`, `PAL8_RED`, `PAL16_BLUE`, `PAL8_BLUE`) to steel and gunmetal grey (`PAL16_GRAY + 1..14`) while keeping `PAL16_BEIGE` skin tones and `HeroClass::Rogue` untouched.
- **Custom Vanguard Class Portrait PNG (`ui_art/vanguard.png`, `Source/DiabloUI/diabloui.cpp`):**
  - Added `LoadCustomPortraitPNG()` in `LoadHeros()` using DevilutionX's built-in `IMG_LoadPNG_RW` (`utils/png.h`) + `SurfaceToClx` (`utils/surface_to_clx.hpp`), loading `ui_art\vanguard.png` (or `ui_art\hero5.png` / `.pcx` fallbacks) for `HeroClass::Barbarian` in the hero selection/creation screens.

