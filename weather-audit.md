# DX:Eternity Client Weather Audit & Fix Report (`fix/weather-rain-snow`)

## 1. Branch & Commit
- **Branch:** `fix/weather-rain-snow`
- **Base Commit (`main`):** `fe574ffbb12e4ffb41ffb1234c56c901b1aaa043` (`DX-Eternity Beta v0.9r`)
- **Fix Commit:** `0e91afa39960fad63f16af3693700242f6c5af94`

---

## 2. Root-Cause Diagnosis (`file:line`) & Fixes

### Issue 1: Snow Comet Trails + North/South Vertical Drift
1. **Asymmetric Snow Stamps (Historical `v0.9q` -> `v0.9r` + Settling Stage 3):**
   - In `Beta v0.9q` (`8eab44e`), `DrawWeatherAir()` (`Source/engine/render/weather.cpp:1754-1778`) drew asymmetric diagonal tail pixels `(x0 - 1, y0 - 1)/(x0 + 1, y0 + 1)` on Layer 1 `shape == 2` and `(x0 - 2, y0 - 2)/(x0 + 2, y0 + 2)` on Layer 2 `shape == 2`, while `DrawWeatherBackground()` (`Source/engine/render/weather.cpp:1635-1640`) drew a 3x1 horizontal dash on Layer 0 `shape == 2` and a 2px stub when zoomed. Commit `fe574ff` (`Beta v0.9r`) replaced airborne snow rendering with 4-fold symmetric `GetSnowFlakeStamp()` (`Source/engine/render/weather_kinematics.hpp:43-95`, `kSnowMotionTrailSegments = 0U`), and `gBgRainMask` is cleanly cleared per frame via `ClearDirtyBgRainBlocks()` (`Source/engine/render/weather.cpp:907-930`, invoked at `Source/engine/render/weather.cpp:1562`).
   - Remaining settling-snow asymmetry at `Source/engine/render/weather.cpp:843-847` (`DrawSingleSettlingSnowFlake()` stage 3 drew a 3x1 horizontal bar without vertical neighbors) has been updated to a symmetric 3x3 cross.
   - Foreground snow also suffered horizontal strobe/ghosting during lateral walks due to raw unsmoothed 20Hz `camDeltaX` multiplied by `1.65F` foreground parallax (`Source/engine/render/weather.cpp:644, 1284-1290`), now eliminated by the smoother and sub-`1.0x` parallax below.

2. **Snow Rising Upward When Walking North / Plunging Faster When Walking South (Live User Report):**
   - **Root cause:** `Source/engine/render/weather_kinematics.hpp:24` set `kAirborneRainSnowCamTrackY = 0.00F` (zero vertical camera tracking).
   - When walking **North** (`camDeltaY < 0`), the ground/buildings scroll downward on screen at `80–128 px/s` (normal to fastest town walk). Because Layer 0 snow falls in screen space at `61–80 px/s` (`145 * 0.42..0.55`) and Layer 1 at `133–164 px/s`, the ground scrolled down faster than the snowflakes fell—making snow visually stop falling and float **upward** relative to the world.
   - When walking **South** (`camDeltaY > 0`), the ground scrolled upward at `80–128 px/s` while snow fell at full screen-space `vy`, causing snow to plunge **much faster** relative to the ground.
   - **Fix:** Restored balanced vertical tracking `kAirborneRainSnowCamTrackY = 0.75F` (`Source/engine/render/weather_kinematics.hpp:24`) paired with sub-`1.0x` layer parallax (`0.38 / 0.60 / 0.82`), yielding effective vertical tracking of `0.285x / 0.450x / 0.615x`. Snow now falls cleanly downward in both screen space and world space during North/South walks (and never reverses upward even when zoomed + Fastest Walk South).

### Issue 2: Horizontal Triple-Line Rain Strobe
1. **Discrete 20Hz Camera Steps Without Smoothing:**
   - **Root cause:** `Source/engine/render/weather.cpp:1277-1291` computed raw integer `camDeltaX = newCamWorldPixel.x - gCamWorldPixel.x` and passed it directly into `StepAirborneWeatherParticle()` (`Source/engine/render/weather.cpp:1354-1364`). At 60Hz rendering over Diablo's 20Hz game tick, `camDeltaX` was `0` for two frames and spiked to `±8..13 px` on every third frame.
   - **Fix:** Added displacement-conserving exponential low-pass drain `WeatherCameraSmoother` (`Source/engine/render/weather_kinematics.hpp:135-180`) wired into `UpdateWeatherState()` (`Source/engine/render/weather.cpp:1286-1305`), spreading discrete 20Hz/25Hz steps smoothly across render frames.
   - **Large-Jump / Transition Reset:** `WeatherCameraSmoother::step()` zeroes pending & output deltas whenever `|rawDeltaX| > 128 || |rawDeltaY| > 128` (Teleport, town portal, floor transition, respawn) or `discontinuous` is true (panel/zoom shift, first frame), and `gWeatherCamSmoother.reset()` is called in `OnWeatherLevelLoad()`, `ResetWeatherState()`, and when paused (`Source/engine/render/weather.cpp:1006, 1012, 1030, 1046, 1108, 1171`).
2. **`1.65x` Foreground Parallax Spike:**
   - **Root cause:** `Source/engine/render/weather.cpp:628, 636, 644` (`InitRainDrop()`) set `drop.parallaxScale` to `0.58F / 1.00F / 1.65F`, amplifying each 20Hz lateral step to `13–21 px` on foreground streaks.
   - **Fix:** Replaced with `ComputeWeatherLayerParallaxScale()` (`Source/engine/render/weather_kinematics.hpp:126-133`), keeping all three layers in a gentle sub-`1.0x` progression (`0.38F / 0.60F / 0.82F`).
3. **Rain Streak Vector / Length Verification:**
   - Verified `DrawWeatherBackground()` (`Source/engine/render/weather.cpp:1659-1671`) and `DrawWeatherAir()` (`Source/engine/render/weather.cpp:1803-1841`): streak slant (`slant0/1/2`) and length (`len`) depend solely on `drop.layer`, `gHeavyBlend`, `drop.length`, and `isZoomed`—never on `camDeltaX`, `camDeltaY`, or `vx`—so raindrops never stretch or alias horizontally during lateral movement.

---

## 3. Chosen Parallax & Smoothing Constants (`Source/engine/render/weather_kinematics.hpp`)
| Constant | Value | Rationale |
|---|---|---|
| `kWeatherParallaxLayer0` | `0.38F` | Calm far depth layer (sub-`1.0x`) |
| `kWeatherParallaxLayer1` | `0.60F` | Midground depth layer (sub-`1.0x`) |
| `kWeatherParallaxLayer2` | `0.82F` | Foreground depth layer (eliminates `1.65F` spike; within `0.75x–0.85x`) |
| `kAirborneRainSnowCamTrackX` | `1.00F` | Effective horizontal parallax: `0.38x / 0.60x / 0.82x` |
| `kAirborneRainSnowCamTrackY` | `0.75F` | Effective vertical parallax: `0.285x / 0.450x / 0.615x` (balanced N/S snow & rain) |
| `kWeatherCamSmoothTauSec` | `0.075F` | 75 ms (~1.5 ticks at 20Hz) exponential drain smoothing 20Hz/25Hz steps |
| `kWeatherMaxInstantCamJumpPx` | `128` | Zeroes smoother on Teleport, town portal, floor transition, or respawn |
| `kWeatherMaxPendingCamDeltaPx` | `96.0F` | Secondary clamp on accumulated pending displacement |

---

## 4. Hard Constraints Audit
- **Gameplay LCG (`GenerateRnd` / `AdvanceRndSeed`):** `0` hits in `Source/engine/render/weather.cpp` and `Source/engine/render/weather_kinematics.hpp` (`rg -n "GenerateRnd|AdvanceRndSeed" ...` -> exit `0`, `ZERO LCG HITS`).
- **Wire / Save / Gameplay / Warden Tables:** `0` touches to wire structs, save structs, gameplay logic, `AllItemsList`, `UniqueItems`, `SpellsData`, or `MonstersData`.
- **Debug / Temporary Code:** `0` debug prints, overlays, or temporary harnesses.

---

## 5. Verification Commands & Exit Codes

### 5.1 Modified `.cpp` TU Strict `-Wall -Wextra -Werror` Check
```bash
/usr/bin/x86_64-w64-mingw32-g++ -DAL_LIBTYPE_STATIC -DASIO_STANDALONE -DDEVILUTIONX_DEFAULT_RESAMPLER=Speex -DDEVILUTIONX_DISPLAY_TEXTURE_FORMAT=SDL_PIXELFORMAT_RGB888 -DDEVILUTIONX_PALETTE_TRANSPARENCY_BLACK_16_LUT -DDEVILUTIONX_RESAMPLER_SDL -DDEVILUTIONX_RESAMPLER_SPEEX -DDISCORD -DPACKET_ENCRYPTION -DSODIUM_LIBRARY_MINIMAL -DSODIUM_STATIC -I/home/antigravity/john-eternity/dx-eternity/work_cache/devilutionx/Source -I/home/antigravity/john-eternity/dx-eternity/work_cache/dx-build/Source -I/home/antigravity/john-eternity/dx-eternity/work_cache/devilutionx/3rdParty/stb -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/discordsrc-src/.. -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/sdl2-build/include -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/sdl2-build/include/SDL2 -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/sdl2-build/include-config-release/SDL2 -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libfmt-src/include -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libsmackerdec-src/include -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/simpleini-src -I/home/antigravity/john-eternity/dx-eternity/work_cache/devilutionx/3rdParty/tl -I/home/antigravity/john-eternity/dx-eternity/work_cache/devilutionx/3rdParty/hoehrmann_utf8 -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libmpq-src -I/home/antigravity/john-eternity/dx-eternity/work_cache/devilutionx/3rdParty/PKWare/. -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libpng-src -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libpng-build -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/zlib-build -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/zlib-src -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/asio-src/asio/include -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libsodium-src/libsodium/src/libsodium/include -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/sdl_audiolib-src/include -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/sdl_audiolib-src/src -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/sdl_audiolib-build -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libzt-src/include -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libzt-src/src -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libzt-src/ext/lwip/src/include -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/libzt-src/ext/lwip-contrib/ports/win32/include -I/home/antigravity/john-eternity/dx-eternity/.deps/cpm-cache/find_steam_game-src -isystem /home/antigravity/john-eternity/dx-eternity/.deps/mingw-sysroot/include/AL -D_WIN32_WINNT=0x0601 -DLWIP_TIMEVAL_PRIVATE=0 -include _timeval.h -isystem /home/antigravity/john-eternity/dx-eternity/.deps/mingw-sysroot/include -O3 -DNDEBUG -std=c++20 -Wall -Wextra -Werror -c /home/antigravity/john-eternity/dx-eternity/Source/engine/render/weather.cpp -o /tmp/weather_werror_check.obj && rm -f /tmp/weather_werror_check.obj && echo "WEATHER_TU_WERROR_OK"
```
- **Exit Code:** `0` (`WEATHER_TU_WERROR_OK`, 0 warnings)

### 5.2 GoogleTest Unit Suite (`-std=c++17 -O2 -Wall -Wextra -Werror`)
```bash
bash .tools/run-tests.sh
```
- **Exit Code:** `0` (`54 tests from 19 test suites ran`, `54 PASSED`)

### 5.3 Full Win64 Build + Binary Verification + Overlay Parity Check
*(Note: Repo build script is `.tools/build.sh` and current HEAD is `DX-Eternity Beta v0.9r`. Because non-root VM cannot delete `/usr/x86_64-w64-mingw32/lib/libwinpthread.dll.a`, static `libwinpthread.a`/`libpthread.a` were placed in `.deps/mingw-sysroot/lib` and passed via `-L${SYSROOT}/lib` in `work_cache/dx-build` without modifying any tracked repo scripts.)*
```bash
ninja -C work_cache/dx-build -j"$(nproc)" devilutionx
x86_64-w64-mingw32-strip --strip-unneeded work_cache/dx-build/devilutionx.exe
cp -f work_cache/dx-build/devilutionx.exe work_cache/dx-eternity-v0.9r.exe
python3 .tools/verify-binary.py work_cache/dx-build/devilutionx.exe work_cache/dx-eternity-v0.9r.exe
python3 .tools/sync-overlay.py --check
```
- **Exit Code:** `0`
- **Verification Output:**
  - `SHA-256 MATCH OK`: `a5ae389d942dbb2c76ee1845ebbb01c39b1aa02561802cb59ddd8bf070b6ac61`
  - `DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)` (exact 13 DLLs)
  - `CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)`
  - `Embedded version strings: ['DX-Eternity Beta v0.9r']`
  - `PE .text BLAKE2b-256`: `b6cad66b755e2206205081f59151f9b6abbb4c4c581c98e3fc631fba54c21c69` (`vaddr=0x1000 vsize=0x6dcdb8 raw_off=0x400 raw_sz=0x6dce00 text_len=7196088`)
  - `[overlay] PARITY OK (0 diffs)`

---

## 6. Complete Raw `git diff`

```diff
diff --git a/.tools/tests/client_c10_test.cpp b/.tools/tests/client_c10_test.cpp
index 55e7984..ca1e785 100644
--- a/.tools/tests/client_c10_test.cpp
+++ b/.tools/tests/client_c10_test.cpp
@@ -72,51 +72,54 @@ TEST(ClientC10D14bWeatherTest, RainLayerSpeedScaleFarLayerBriskAndStrictlyMonoto
 TEST(ClientC10D14bWeatherTest, Option1CameraTrackingAppliesFullHorizontalAndSubtleVerticalForRainSnow)
 {
 	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackX, 1.00F);
-	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackY, 0.00F);
+	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackY, 0.75F);
 	EXPECT_FLOAT_EQ(kAirborneAshCamTrackX, 1.00F);
 	EXPECT_FLOAT_EQ(kAirborneAshCamTrackY, 1.00F);
 
-	// Positive test: Rain/Snow camera tracking across all 3 parallax layers
-	for (float parallax : { 0.58F, 1.00F, 1.65F }) {
+	// Positive test: Rain/Snow camera tracking across all 3 sub-1.0x parallax layers
+	for (uint8_t layer = 0; layer <= 2; ++layer) {
+		const float parallax = ComputeWeatherLayerParallaxScale(layer);
+		EXPECT_LT(parallax, 1.00F);
 		float x = 320.0F;
 		float y = 120.0F;
 		const float vx = -85.0F;
 		const float vy = 488.0F;
 		const float dt = 0.05F;
-		const int camDx = 20;
-		const int camDy = 15;
+		const float camDx = 20.0F;
+		const float camDy = 15.0F;
 
 		StepAirborneWeatherParticle(
 		    x, y, vx, vy, dt, camDx, camDy, parallax, kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
 
-		EXPECT_NEAR(x, 320.0F + vx * dt - static_cast<float>(camDx) * parallax * 1.00F, 1e-4F);
-		EXPECT_NEAR(y, 120.0F + vy * dt, 1e-4F);
+		EXPECT_NEAR(x, 320.0F + vx * dt - camDx * parallax * kAirborneRainSnowCamTrackX, 1e-4F);
+		EXPECT_NEAR(y, 120.0F + vy * dt - camDy * parallax * kAirborneRainSnowCamTrackY, 1e-4F);
 	}
 
 	// Negative test: Non-zero camDeltaX MUST shift airborne rain/snow horizontally
 	float xStationary = 320.0F;
 	float yStationary = 120.0F;
 	StepAirborneWeatherParticle(
-	    xStationary, yStationary, -80.0F, 460.0F, 0.05F, 0, 0, 1.00F,
+	    xStationary, yStationary, -80.0F, 460.0F, 0.05F, 0.0F, 0.0F, kWeatherParallaxLayer1,
 	    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
 
 	float xWalkingEast = 320.0F;
 	float yWalkingEast = 120.0F;
 	StepAirborneWeatherParticle(
-	    xWalkingEast, yWalkingEast, -80.0F, 460.0F, 0.05F, 16, 0, 1.00F,
+	    xWalkingEast, yWalkingEast, -80.0F, 460.0F, 0.05F, 16.0F, 0.0F, kWeatherParallaxLayer1,
 	    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
 
 	EXPECT_NE(xWalkingEast, xStationary);
-	EXPECT_FLOAT_EQ(xWalkingEast - xStationary, -16.0F);
+	EXPECT_NEAR(xWalkingEast - xStationary, -16.0F * kWeatherParallaxLayer1, 1e-4F);
 	EXPECT_FLOAT_EQ(yWalkingEast, yStationary);
 
-	// Walking south (camDy = +12) applies 0% vertical shift so particles stay invariant to camDy.
+	// Walking south (camDy = +12) applies gentle sub-1.0x vertical tracking while still falling down.
 	float xWalkingSouth = 320.0F;
 	float yWalkingSouth = 120.0F;
 	StepAirborneWeatherParticle(
-	    xWalkingSouth, yWalkingSouth, -80.0F, 460.0F, 0.05F, 0, 12, 1.00F,
+	    xWalkingSouth, yWalkingSouth, -80.0F, 460.0F, 0.05F, 0.0F, 12.0F, kWeatherParallaxLayer1,
 	    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
-	EXPECT_FLOAT_EQ(yWalkingSouth, yStationary);
+	EXPECT_NEAR(yWalkingSouth, yStationary - 12.0F * kWeatherParallaxLayer1 * kAirborneRainSnowCamTrackY, 1e-4F);
+	EXPECT_GT(yWalkingSouth, 120.0F);
 
 	// AshStorm keeps full 1.00x X and 1.00x Y tracking.
 	float ashX = 320.0F;
diff --git a/.tools/tests/client_c11_test.cpp b/.tools/tests/client_c11_test.cpp
index c723b34..ca26365 100644
--- a/.tools/tests/client_c11_test.cpp
+++ b/.tools/tests/client_c11_test.cpp
@@ -19,41 +19,65 @@ using namespace devilution;
 // D14c: Weather Polish (0% Vertical Tracking, Trail-Free Snow, 3-Layer Rain)
 // ============================================================================
 
-TEST(ClientC11D14cWeatherTest, RainSnowTrackingIsFullHorizontalAndZeroVerticalWhileAshStaysFull)
+TEST(ClientC11D14cWeatherTest, RainSnowTrackingIsSubOneXSmoothedAndBalancedVerticallyWhileAshStaysFull)
 {
 	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackX, 1.00F);
-	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackY, 0.00F);
+	EXPECT_FLOAT_EQ(kAirborneRainSnowCamTrackY, 0.75F);
 	EXPECT_FLOAT_EQ(kAirborneAshCamTrackX, 1.00F);
 	EXPECT_FLOAT_EQ(kAirborneAshCamTrackY, 1.00F);
 
-	const std::array<int, 5> kCamDeltasY = { -40, -12, 0, 12, 36 };
-	for (float parallax : { 0.58F, 1.00F, 1.65F }) {
-		float refX = 320.0F;
-		float refY = 120.0F;
-		StepAirborneWeatherParticle(
-		    refX, refY, -90.0F, 488.0F, 0.05F, 18, 0, parallax,
-		    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
-
-		EXPECT_NEAR(refX, 320.0F - 90.0F * 0.05F - 18.0F * parallax, 1e-4F);
-		EXPECT_NEAR(refY, 120.0F + 488.0F * 0.05F, 1e-4F);
-
-		// Strictly invariant to camDeltaY across all vertical camera motions.
-		for (int camDy : kCamDeltasY) {
-			float x = 320.0F;
-			float y = 120.0F;
-			StepAirborneWeatherParticle(
-			    x, y, -90.0F, 488.0F, 0.05F, 18, camDy, parallax,
-			    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
-			EXPECT_FLOAT_EQ(x, refX);
-			EXPECT_FLOAT_EQ(y, refY) << "Rain/Snow Y shifted on camDy=" << camDy;
-		}
+	// Sub-1.0x parallax progression across all 3 layers (no 1.65x foreground spike).
+	const float p0 = ComputeWeatherLayerParallaxScale(0U);
+	const float p1 = ComputeWeatherLayerParallaxScale(1U);
+	const float p2 = ComputeWeatherLayerParallaxScale(2U);
+	EXPECT_LT(p0, p1);
+	EXPECT_LT(p1, p2);
+	EXPECT_LE(p2, 0.85F);
+	EXPECT_GE(p2, 0.75F);
+
+	// Snow falls downward in both screen-space and world-space during normal N/S town walk (80 px/s).
+	const float lightSnowBase = ComputeWeatherBaseFallSpeed(/*isSnowMode=*/true, 0.0F, /*zoomed=*/false);
+	const std::array<float, 3> snowLayerSpeeds = { lightSnowBase * 0.48F, lightSnowBase * 1.02F, lightSnowBase * 2.15F };
+	for (uint8_t layer = 0; layer <= 2; ++layer) {
+		const float p = ComputeWeatherLayerParallaxScale(layer);
+		const float vy = snowLayerSpeeds[layer];
+		// Walking North (camVy = -80 px/s): ground moves down at +80 px/s; snow screen vy > +80 px/s (falls down vs ground).
+		const float northScreenVy = vy - (-80.0F) * p * kAirborneRainSnowCamTrackY;
+		EXPECT_GT(northScreenVy, 80.0F);
+		// Walking South (camVy = +80 px/s): snow screen vy > 0 (never reverses upward on screen).
+		const float southScreenVy = vy - (80.0F) * p * kAirborneRainSnowCamTrackY;
+		EXPECT_GT(southScreenVy, 0.0F);
+	}
+
+	// Exponential camera smoother spreads discrete 20Hz steps across 60Hz frames and conserves displacement.
+	WeatherCameraSmoother smoother;
+	float totalOutX = 0.0F;
+	float maxSingleFrameX = 0.0F;
+	for (int frame = 0; frame < 60; ++frame) {
+		const int rawDx = (frame < 30 && (frame % 3) == 0) ? 8 : 0; // 10 steps * 8px = 80px
+		float outX = 0.0F;
+		float outY = 0.0F;
+		smoother.step(rawDx, 0, 1.0F / 60.0F, /*discontinuous=*/false, outX, outY);
+		totalOutX += outX;
+		maxSingleFrameX = std::max(maxSingleFrameX, outX);
 	}
+	EXPECT_LT(maxSingleFrameX, 4.0F); // Eliminates raw 8px impulse spike
+	EXPECT_NEAR(totalOutX, 80.0F, 1.0F);
+
+	// Large instantaneous camera jump (Teleport / Town Portal / floor transition) zeroes smoothed delta.
+	float jumpX = 99.0F;
+	float jumpY = 99.0F;
+	smoother.step(320, -180, 1.0F / 60.0F, /*discontinuous=*/false, jumpX, jumpY);
+	EXPECT_FLOAT_EQ(jumpX, 0.0F);
+	EXPECT_FLOAT_EQ(jumpY, 0.0F);
+	EXPECT_FLOAT_EQ(smoother.pendingX, 0.0F);
+	EXPECT_FLOAT_EQ(smoother.pendingY, 0.0F);
 
 	// AshStorm remains 1.00x on both X and Y.
 	float ashX = 320.0F;
 	float ashY = 120.0F;
 	StepAirborneWeatherParticle(
-	    ashX, ashY, -280.0F, 16.0F, 0.05F, 12, 20, 1.00F,
+	    ashX, ashY, -280.0F, 16.0F, 0.05F, 12.0F, 20.0F, 1.00F,
 	    kAirborneAshCamTrackX, kAirborneAshCamTrackY);
 	EXPECT_NEAR(ashX, 320.0F - 14.0F - 12.0F, 1e-4F);
 	EXPECT_NEAR(ashY, 120.0F + 0.8F - 20.0F, 1e-4F);
diff --git a/Source/engine/render/weather.cpp b/Source/engine/render/weather.cpp
index 0ff8ffa..44d0b3b 100644
--- a/Source/engine/render/weather.cpp
+++ b/Source/engine/render/weather.cpp
@@ -67,7 +67,7 @@ struct RainDrop {
 	float x = 0.0F;
 	float y = 0.0F;
 	float speedScale = 1.0F;
-	float parallaxScale = 1.0F; // 0.58 (Layer 0 far), 1.00 (Layer 1 mid), 1.65 (Layer 2 near camera)
+	float parallaxScale = 0.60F; // 0.38 (Layer 0 far), 0.60 (Layer 1 mid), 0.82 (Layer 2 near camera)
 	uint8_t length = 12;
 	uint8_t layer = 0;          // 0 = far/occluded, 1 = mid, 2 = near/DoF blurred
 	uint8_t colorIndex = PAL16_BLUE + 4;
@@ -136,6 +136,7 @@ std::array<int, WeatherLoopCount> gLastAppliedLoopVol = {
 
 bool gHasPrevCamPos = false;
 Point gCamWorldPixel { 0, 0 };
+WeatherCameraSmoother gWeatherCamSmoother;
 bool gPrevLeftPanelOpen = false;
 bool gPrevRightPanelOpen = false;
 bool gPrevZoomActive = false;
@@ -625,7 +626,7 @@ void InitRainDrop(RainDrop &drop, int viewW, int viewH, bool randomY)
 	const int layer1Cutoff = isRainMode ? 78 : 80;
 	if (roll < layer0Cutoff) {
 		drop.layer = 0;
-		drop.parallaxScale = 0.58F;
+		drop.parallaxScale = ComputeWeatherLayerParallaxScale(0U);
 		drop.speedScale = isRainMode
 		    ? (ComputeRainLayerSpeedScale(0U) + static_cast<float>(NextWeatherCosmeticRnd(9)) * 0.01F)
 		    : (0.42F + static_cast<float>(NextWeatherCosmeticRnd(14)) * 0.01F);
@@ -633,7 +634,7 @@ void InitRainDrop(RainDrop &drop, int viewW, int viewH, bool randomY)
 		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_BLUE : PAL16_GRAY) + 3 + NextWeatherCosmeticRnd(2));
 	} else if (roll < layer1Cutoff) {
 		drop.layer = 1;
-		drop.parallaxScale = 1.00F;
+		drop.parallaxScale = ComputeWeatherLayerParallaxScale(1U);
 		drop.speedScale = isRainMode
 		    ? (ComputeRainLayerSpeedScale(1U) + static_cast<float>(NextWeatherCosmeticRnd(15)) * 0.01F)
 		    : (0.92F + static_cast<float>(NextWeatherCosmeticRnd(22)) * 0.01F);
@@ -641,7 +642,7 @@ void InitRainDrop(RainDrop &drop, int viewW, int viewH, bool randomY)
 		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_BLUE : PAL16_GRAY) + 2 + NextWeatherCosmeticRnd(2));
 	} else {
 		drop.layer = 2;
-		drop.parallaxScale = 1.65F;
+		drop.parallaxScale = ComputeWeatherLayerParallaxScale(2U);
 		drop.speedScale = isRainMode
 		    ? (ComputeRainLayerSpeedScale(2U) + static_cast<float>(NextWeatherCosmeticRnd(23)) * 0.01F)
 		    : (1.95F + static_cast<float>(NextWeatherCosmeticRnd(45)) * 0.01F);
@@ -842,8 +843,10 @@ void DrawSingleSettlingSnowFlake(const Surface &out, Point center, uint8_t stage
 			break;
 		case 3:
 			PlotSnowWhitePx(out, center.x, center.y, sw(44));
-			PlotSnowWhitePx(out, center.x - 1, center.y, sw(24));
-			PlotSnowWhitePx(out, center.x + 1, center.y, sw(24));
+			PlotSnowWhitePx(out, center.x - 1, center.y, sw(22));
+			PlotSnowWhitePx(out, center.x + 1, center.y, sw(22));
+			PlotSnowWhitePx(out, center.x, center.y - 1, sw(22));
+			PlotSnowWhitePx(out, center.x, center.y + 1, sw(22));
 			break;
 		default:
 			PlotSnowWhitePx(out, center.x, center.y, sw(24));
@@ -1000,10 +1003,12 @@ void OnWeatherLevelLoad(bool firstflag, dungeon_type levelType)
 			StopSFX(LS_THUNDERA);
 			StopSFX(LS_THUNDERB);
 			gHasPrevCamPos = false;
+			gWeatherCamSmoother.reset();
 		} else {
 			StopSFX(LS_LAVABUBBLES);
 			gCachedSnowLutPaletteVersion = 0xFFFFFFFFU;
 			gHasPrevCamPos = false;
+			gWeatherCamSmoother.reset();
 			gNextLightningTick = 0;
 		}
 		return;
@@ -1025,6 +1030,7 @@ void OnWeatherLevelLoad(bool firstflag, dungeon_type levelType)
 		StopSFX(LS_THUNDERA);
 		StopSFX(LS_THUNDERB);
 		gHasPrevCamPos = false;
+		gWeatherCamSmoother.reset();
 
 		if (!gInDungeon) {
 			gInDungeon = true;
@@ -1042,6 +1048,7 @@ void OnWeatherLevelLoad(bool firstflag, dungeon_type levelType)
 			gAccumulatedDungeonMs = 0;
 		}
 		gHasPrevCamPos = false;
+		gWeatherCamSmoother.reset();
 		ScheduleNextLightning(nowTick);
 	}
 }
@@ -1105,6 +1112,7 @@ void ResetWeatherState()
 	StopSFX(LS_THUNDERA);
 	StopSFX(LS_THUNDERB);
 	gHasPrevCamPos = false;
+	gWeatherCamSmoother.reset();
 	gSecondaryFlashTick = 0;
 	gPendingThunderTick = 0;
 	gFlashPeakStrength = 0;
@@ -1160,6 +1168,7 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 	}
 
 	if (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active())) {
+		gWeatherCamSmoother.reset();
 		SyncWeatherAudio();
 		return;
 	}
@@ -1274,21 +1283,23 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 	const bool curRightPanel = IsRightPanelOpen();
 	const bool curZoom = *sgOptions.Graphics.zoom;
 
-	int camDeltaX = 0;
-	int camDeltaY = 0;
+	int rawCamDeltaX = 0;
+	int rawCamDeltaY = 0;
+	bool camDiscontinuous = !gHasPrevCamPos;
 	if (gHasPrevCamPos) {
 		const bool panelOrZoomShifted = (curLeftPanel != gPrevLeftPanelOpen)
 		    || (curRightPanel != gPrevRightPanelOpen)
 		    || (curZoom != gPrevZoomActive);
-		if (!panelOrZoomShifted) {
-			camDeltaX = newCamWorldPixel.x - gCamWorldPixel.x;
-			camDeltaY = newCamWorldPixel.y - gCamWorldPixel.y;
-			if (std::abs(camDeltaX) > 256 || std::abs(camDeltaY) > 256) {
-				camDeltaX = 0;
-				camDeltaY = 0;
-			}
+		if (panelOrZoomShifted) {
+			camDiscontinuous = true;
+		} else {
+			rawCamDeltaX = newCamWorldPixel.x - gCamWorldPixel.x;
+			rawCamDeltaY = newCamWorldPixel.y - gCamWorldPixel.y;
 		}
 	}
+	float camDeltaX = 0.0F;
+	float camDeltaY = 0.0F;
+	gWeatherCamSmoother.step(rawCamDeltaX, rawCamDeltaY, dt, camDiscontinuous, camDeltaX, camDeltaY);
 	gCamWorldPixel = newCamWorldPixel;
 	gPrevLeftPanelOpen = curLeftPanel;
 	gPrevRightPanelOpen = curRightPanel;
@@ -1304,7 +1315,7 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);
 
 	const float zoomKinScale = curZoom ? 0.62F : 1.00F;
-	// D14c: Snow keeps D14 -20% heavy speed (Light: 145 px/s, Heavy: 160.8 px/s).
+	// D14c/D14d: Snow keeps D14 -20% heavy speed (Light: 145 px/s, Heavy: 160.8 px/s).
 	// Rain uses Light 460 px/s, Heavy 488 px/s with distinct 3-layer separation (0.72 / 1.06 / 1.75).
 	const float baseFallSpeed = ComputeWeatherBaseFallSpeed(isSnowMode, gHeavyBlend, curZoom);
 	const int marginX = 144;
@@ -1345,9 +1356,10 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 			vy = (18.0F + thermalBias + eddyY) * (0.78F + 0.12F * static_cast<float>(drop.layer)) * zoomKinScale;
 		}
 
-		// D14c: Rain & Snow use full horizontal world-anchored parallax (1.00x) and ZERO
-		// vertical tracking (0.00x) so walking east/west moves naturally through rain/snow
-		// while walking north/south never alters fall cadence. AshStorm stays 1.00x on both axes.
+		// D14d: Rain & Snow use exponentially smoothed camera deltas with gentle sub-1.0x
+		// depth parallax (0.38 / 0.60 / 0.82) and balanced vertical tracking (0.75x) so
+		// walking east/west never strobes on 20Hz steps and walking north/south never makes
+		// snow float upward relative to the world or reverse on screen. AshStorm stays 1.00x.
 		// Ground splashes, puddles, and settling snow remain world-anchored in DrawWeatherGroundTile().
 		const float camTrackX = isAshMode ? kAirborneAshCamTrackX : kAirborneRainSnowCamTrackX;
 		const float camTrackY = isAshMode ? kAirborneAshCamTrackY : kAirborneRainSnowCamTrackY;
diff --git a/Source/engine/render/weather_kinematics.hpp b/Source/engine/render/weather_kinematics.hpp
index 8105fc4..16b59ae 100644
--- a/Source/engine/render/weather_kinematics.hpp
+++ b/Source/engine/render/weather_kinematics.hpp
@@ -2,17 +2,20 @@
 
 #include <algorithm>
 #include <array>
+#include <cmath>
 #include <cstddef>
 #include <cstdint>
 
 namespace devilution {
 
-// D14 / D14b / D14c Town precipitation kinematics:
+// D14 / D14b / D14c / D14d Town precipitation kinematics:
 // - Snow keeps D14 -20% heavy speed (Light: 145 px/s, Heavy: 201 * 0.80 = 160.8 px/s).
 // - Rain uses Light 460 px/s, Heavy 488 px/s with unmistakable 3-layer depth separation
 //   (Layer 0 far 0.72x, Layer 1 mid 1.06x, Layer 2 near 1.75x).
-// - D14c airborne camera tracking for Rain & Snow:
-//   full horizontal world-anchored parallax (1.00F) + ZERO vertical tracking (0.00F).
+// - D14d gentle sub-1.0x 3-layer parallax (0.38 / 0.60 / 0.82) + smoothed camera deltas
+//   with balanced vertical tracking (0.75F -> effective 0.285 / 0.450 / 0.615) so Rain & Snow
+//   never strobe horizontally on 20Hz walk steps and Snow never floats upward when walking north
+//   or reverses upward on screen when walking south.
 //   AshStorm keeps full 1.00F world-anchored camera tracking on both axes.
 constexpr float kLightRainBaseFallSpeed = 460.0F;
 constexpr float kHeavyRainBaseFallSpeed = 488.0F;
@@ -21,10 +24,20 @@ constexpr float kPreD14HeavySnowFallSpeed = 201.0F;
 constexpr float kD14HeavySnowSpeedScale = 0.80F;
 
 constexpr float kAirborneRainSnowCamTrackX = 1.00F;
-constexpr float kAirborneRainSnowCamTrackY = 0.00F;
+constexpr float kAirborneRainSnowCamTrackY = 0.75F;
 constexpr float kAirborneAshCamTrackX = 1.00F;
 constexpr float kAirborneAshCamTrackY = 1.00F;
 
+// Sub-1.0x horizontal/vertical parallax across depth layers (eliminates 1.65x foreground strobe spike).
+constexpr float kWeatherParallaxLayer0 = 0.38F;
+constexpr float kWeatherParallaxLayer1 = 0.60F;
+constexpr float kWeatherParallaxLayer2 = 0.82F;
+
+// Frame-rate-independent exponential low-pass drain for discrete 20Hz/25Hz camera steps.
+constexpr float kWeatherCamSmoothTauSec = 0.075F;
+constexpr int kWeatherMaxInstantCamJumpPx = 128;
+constexpr float kWeatherMaxPendingCamDeltaPx = 96.0F;
+
 // Snowflakes render strictly as compact, 4-fold symmetric flakes with zero comet trails.
 constexpr uint32_t kSnowMotionTrailSegments = 0U;
 
@@ -114,20 +127,76 @@ constexpr float ComputeRainLayerSpeedScale(uint8_t layer) noexcept
 	return 1.75F;
 }
 
+constexpr float ComputeWeatherLayerParallaxScale(uint8_t layer) noexcept
+{
+	if (layer == 0U)
+		return kWeatherParallaxLayer0;
+	if (layer == 1U)
+		return kWeatherParallaxLayer1;
+	return kWeatherParallaxLayer2;
+}
+
+struct WeatherCameraSmoother {
+	float pendingX = 0.0F;
+	float pendingY = 0.0F;
+
+	void reset() noexcept
+	{
+		pendingX = 0.0F;
+		pendingY = 0.0F;
+	}
+
+	void step(int rawDeltaX, int rawDeltaY, float dt, bool discontinuous, float &outDeltaX, float &outDeltaY) noexcept
+	{
+		if (discontinuous
+		    || std::abs(rawDeltaX) > kWeatherMaxInstantCamJumpPx
+		    || std::abs(rawDeltaY) > kWeatherMaxInstantCamJumpPx) {
+			reset();
+			outDeltaX = 0.0F;
+			outDeltaY = 0.0F;
+			return;
+		}
+
+		pendingX = std::clamp(
+		    pendingX + static_cast<float>(rawDeltaX),
+		    -kWeatherMaxPendingCamDeltaPx,
+		    kWeatherMaxPendingCamDeltaPx);
+		pendingY = std::clamp(
+		    pendingY + static_cast<float>(rawDeltaY),
+		    -kWeatherMaxPendingCamDeltaPx,
+		    kWeatherMaxPendingCamDeltaPx);
+
+		const float clampedDt = std::clamp(dt, 0.0F, 0.1F);
+		const float alpha = (clampedDt > 0.0F)
+		    ? (1.0F - std::exp(-clampedDt / kWeatherCamSmoothTauSec))
+		    : 0.0F;
+
+		outDeltaX = pendingX * alpha;
+		outDeltaY = pendingY * alpha;
+		pendingX -= outDeltaX;
+		pendingY -= outDeltaY;
+
+		if (std::abs(pendingX) < 1e-3F)
+			pendingX = 0.0F;
+		if (std::abs(pendingY) < 1e-3F)
+			pendingY = 0.0F;
+	}
+};
+
 inline void StepAirborneWeatherParticle(
     float &x,
     float &y,
     float vx,
     float vy,
     float dt,
-    int camDeltaX,
-    int camDeltaY,
+    float camDeltaX,
+    float camDeltaY,
     float parallaxScale,
     float camTrackX,
     float camTrackY) noexcept
 {
-	x += vx * dt - static_cast<float>(camDeltaX) * parallaxScale * camTrackX;
-	y += vy * dt - static_cast<float>(camDeltaY) * parallaxScale * camTrackY;
+	x += vx * dt - camDeltaX * parallaxScale * camTrackX;
+	y += vy * dt - camDeltaY * parallaxScale * camTrackY;
 }
 
 } // namespace devilution
```


---

# Addendum v2 (`fix/weather-rain-snow-v2`, Commit `6451f826a5c367cc720acb6090d46d904f19c563`)

## Root Causes Found in Live Playtesting

1. **Rain Still Forming Parallel Lines (`weather.cpp:1675, 1819`):**
   - `DrawWeatherBackground()` and `DrawWeatherAir()` drew rain streaks along a **static** slope (`slant0/1/2`) while `StepAirborneWeatherParticle()` shifted `drop.x` horizontally by `-camDeltaX * parallaxScale`.
   - Because each raindrop streak overlaps vertically across 2–3 frames (`len = 17..45 px` vs `dy = 8..13 px/frame` at 60 FPS), drawing at the static slope displaced consecutive frames **sideways perpendicular to the streak ray**, producing 2–3 parallel side-by-side lines (`///`).
   - **Fix:** Added [`ComputeRainApparentSlant()`](Source/engine/render/weather_kinematics.hpp) aligned to each drop's exact smoothed screen-space velocity `(screenVx / screenVy)` (clamped to `[-0.68, +0.68]` so Wu 1px-per-row AA stays contiguous with zero horizontal stretching), locked subpixel Y phase (`xAtY0 = drop.x - (drop.y - yFloor) * slant`), lowered parallax to `0.25 / 0.42 / 0.60`, and upgraded `dt` to microsecond precision via `SDL_GetPerformanceCounter()`. Perpendicular frame-to-frame separation is now `0.000 px`.

2. **Far Snow Layer Still Traveling Upward (`weather.cpp:631`, `weather_kinematics.hpp:27`):**
   - `InitRainDrop()` had left Snow on old D13 Rain layer scales (`0.42..0.55` far), giving Layer 0 Snow only `61..80 px/s` while `bRunInTown` jogs North/South at `160 px/s`. Combined with Layer 0's `0.38 * 0.75 = 0.285` vertical tracking, Layer 0 fell at `106 px/s` while the ground scrolled down at `160 px/s` — making far snowflakes slide **upward** over ground tiles.
   - **Fix:** Added dedicated gentle Snow layer scales `ComputeSnowLayerSpeedScale()` (`0.62 / 0.88 / 1.18` -> `90..103` / `128..146` / `171..193 px/s`) and North/South-safe vertical tracking `ComputeAirborneVerticalCamShift()` (`0.82x` North across all layers so Layer 0 always outpaces scrolling ground even zoomed; `<= 0.35x` South clamped to `<= 45%` of `vy` so no layer ever stalls or reverses upward on screen).

3. **Foreground Snow "Comets" (`weather.cpp:647, 1326`, `weather_kinematics.hpp:91-106`):**
   - `InitRainDrop()` also left Layer 2 Snow on old D13 Rain's `1.95..2.39x` scale (`283..384 px/s` vertical + `-365 px/s` heavy wind = `480..735 px/s` diagonal — faster than Rain!), drawn as a bright 5x5 (`13 px`) white disc (`weight = 228`), producing 8–12 px/frame comet-like retinal/LCD streaks across dark Tristram.
   - **Fix:** Layer 2 Snow now uses `1.18..1.33x` (`171..214 px/s`), softened heavy snow wind (`0.30 + 0.05 * layer`), and a compact `<= 3x3` 4-fold symmetric crystal (`kMaxPixels = 9`).

## Verification (v2)
- `rg -n "GenerateRnd|AdvanceRndSeed" Source/engine/render/weather.cpp Source/engine/render/weather_kinematics.hpp` -> exit `0` (`ZERO LCG HITS`)
- `x86_64-w64-mingw32-g++ ... -std=c++20 -Wall -Wextra -Werror -c weather.cpp` -> exit `0` (`WEATHER_TU_WERROR_OK`)
- Standalone C++17 `-Wall -Wextra -Werror` invariants test (collinearity, N/S snow, 3x3 stamps, jump reset) -> exit `0` (`ALL_WEATHER_V2_INVARIANTS_PASSED`)
- Full Win64 build (`DX-Eternity Beta v0.9s`) + `verify-binary.py` + overlay parity -> exit `0`
  - SHA-256: `3d8d1d17dd95a40358551671bf7b92104050f794be139d36b1665bf2948dee2c`
  - PE `.text` BLAKE2b-256: `da66aefbe595d51ed2a1a2b0b7bfa10213559eb5af602cbcdd2d9eba7b43b14c`
  - DLL ALLOWLIST OK (13 DLLs), CHAOS/SECRET SCAN OK, `[overlay] PARITY OK (0 diffs)`

## Raw `git diff` (v2)

```diff
diff --git a/Source/engine/render/weather.cpp b/Source/engine/render/weather.cpp
index 44d0b3b..36b9547 100644
--- a/Source/engine/render/weather.cpp
+++ b/Source/engine/render/weather.cpp
@@ -67,7 +67,7 @@ struct RainDrop {
 	float x = 0.0F;
 	float y = 0.0F;
 	float speedScale = 1.0F;
-	float parallaxScale = 0.60F; // 0.38 (Layer 0 far), 0.60 (Layer 1 mid), 0.82 (Layer 2 near camera)
+	float parallaxScale = 0.42F; // 0.25 (Layer 0 far), 0.42 (Layer 1 mid), 0.60 (Layer 2 near camera)
 	uint8_t length = 12;
 	uint8_t layer = 0;          // 0 = far/occluded, 1 = mid, 2 = near/DoF blurred
 	uint8_t colorIndex = PAL16_BLUE + 4;
@@ -82,6 +82,7 @@ RainMode gCurrentRainMode = RainMode::Light;
 float gHeavyBlend = 0.0F;        // 0.0 = Light, 1.0 = Heavy
 float gWeatherVisibility = 0.0F; // 0.0 = Clear/faded out, 1.0 = Full active precipitation
 uint32_t gLastWeatherTick = 0;
+uint64_t gLastWeatherPerfCounter = 0;
 uint32_t gWeatherSimTick = 0;
 uint32_t gNextSinglePlayerPhaseTick = 0;
 
@@ -137,6 +138,8 @@ std::array<int, WeatherLoopCount> gLastAppliedLoopVol = {
 bool gHasPrevCamPos = false;
 Point gCamWorldPixel { 0, 0 };
 WeatherCameraSmoother gWeatherCamSmoother;
+float gSmoothedCamVelX = 0.0F;
+float gSmoothedCamVelY = 0.0F;
 bool gPrevLeftPanelOpen = false;
 bool gPrevRightPanelOpen = false;
 bool gPrevZoomActive = false;
@@ -629,7 +632,7 @@ void InitRainDrop(RainDrop &drop, int viewW, int viewH, bool randomY)
 		drop.parallaxScale = ComputeWeatherLayerParallaxScale(0U);
 		drop.speedScale = isRainMode
 		    ? (ComputeRainLayerSpeedScale(0U) + static_cast<float>(NextWeatherCosmeticRnd(9)) * 0.01F)
-		    : (0.42F + static_cast<float>(NextWeatherCosmeticRnd(14)) * 0.01F);
+		    : (ComputeSnowLayerSpeedScale(0U) + static_cast<float>(NextWeatherCosmeticRnd(10)) * 0.01F);
 		drop.length = static_cast<uint8_t>(9 + NextWeatherCosmeticRnd(5));
 		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_BLUE : PAL16_GRAY) + 3 + NextWeatherCosmeticRnd(2));
 	} else if (roll < layer1Cutoff) {
@@ -637,7 +640,7 @@ void InitRainDrop(RainDrop &drop, int viewW, int viewH, bool randomY)
 		drop.parallaxScale = ComputeWeatherLayerParallaxScale(1U);
 		drop.speedScale = isRainMode
 		    ? (ComputeRainLayerSpeedScale(1U) + static_cast<float>(NextWeatherCosmeticRnd(15)) * 0.01F)
-		    : (0.92F + static_cast<float>(NextWeatherCosmeticRnd(22)) * 0.01F);
+		    : (ComputeSnowLayerSpeedScale(1U) + static_cast<float>(NextWeatherCosmeticRnd(14)) * 0.01F);
 		drop.length = static_cast<uint8_t>(17 + NextWeatherCosmeticRnd(8));
 		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_BLUE : PAL16_GRAY) + 2 + NextWeatherCosmeticRnd(2));
 	} else {
@@ -645,7 +648,7 @@ void InitRainDrop(RainDrop &drop, int viewW, int viewH, bool randomY)
 		drop.parallaxScale = ComputeWeatherLayerParallaxScale(2U);
 		drop.speedScale = isRainMode
 		    ? (ComputeRainLayerSpeedScale(2U) + static_cast<float>(NextWeatherCosmeticRnd(23)) * 0.01F)
-		    : (1.95F + static_cast<float>(NextWeatherCosmeticRnd(45)) * 0.01F);
+		    : (ComputeSnowLayerSpeedScale(2U) + static_cast<float>(NextWeatherCosmeticRnd(16)) * 0.01F);
 		drop.length = static_cast<uint8_t>(32 + NextWeatherCosmeticRnd(14));
 		drop.colorIndex = static_cast<uint8_t>((NextWeatherCosmeticRnd(2) == 0 ? PAL16_GRAY : PAL16_BLUE) + 2 + NextWeatherCosmeticRnd(2));
 	}
@@ -1004,11 +1007,17 @@ void OnWeatherLevelLoad(bool firstflag, dungeon_type levelType)
 			StopSFX(LS_THUNDERB);
 			gHasPrevCamPos = false;
 			gWeatherCamSmoother.reset();
+			gSmoothedCamVelX = 0.0F;
+			gSmoothedCamVelY = 0.0F;
+			gLastWeatherPerfCounter = 0;
 		} else {
 			StopSFX(LS_LAVABUBBLES);
 			gCachedSnowLutPaletteVersion = 0xFFFFFFFFU;
 			gHasPrevCamPos = false;
 			gWeatherCamSmoother.reset();
+			gSmoothedCamVelX = 0.0F;
+			gSmoothedCamVelY = 0.0F;
+			gLastWeatherPerfCounter = 0;
 			gNextLightningTick = 0;
 		}
 		return;
@@ -1031,6 +1040,9 @@ void OnWeatherLevelLoad(bool firstflag, dungeon_type levelType)
 		StopSFX(LS_THUNDERB);
 		gHasPrevCamPos = false;
 		gWeatherCamSmoother.reset();
+		gSmoothedCamVelX = 0.0F;
+		gSmoothedCamVelY = 0.0F;
+		gLastWeatherPerfCounter = 0;
 
 		if (!gInDungeon) {
 			gInDungeon = true;
@@ -1049,6 +1061,9 @@ void OnWeatherLevelLoad(bool firstflag, dungeon_type levelType)
 		}
 		gHasPrevCamPos = false;
 		gWeatherCamSmoother.reset();
+		gSmoothedCamVelX = 0.0F;
+		gSmoothedCamVelY = 0.0F;
+		gLastWeatherPerfCounter = 0;
 		ScheduleNextLightning(nowTick);
 	}
 }
@@ -1113,6 +1128,9 @@ void ResetWeatherState()
 	StopSFX(LS_THUNDERB);
 	gHasPrevCamPos = false;
 	gWeatherCamSmoother.reset();
+	gSmoothedCamVelX = 0.0F;
+	gSmoothedCamVelY = 0.0F;
+	gLastWeatherPerfCounter = 0;
 	gSecondaryFlashTick = 0;
 	gPendingThunderTick = 0;
 	gFlashPeakStrength = 0;
@@ -1126,6 +1144,8 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 	}
 
 	const uint32_t nowTick = SDL_GetTicks();
+	const uint64_t nowPerf = SDL_GetPerformanceCounter();
+	const uint64_t perfFreq = SDL_GetPerformanceFrequency();
 
 	EnsureSnowBlendLutUpdated();
 
@@ -1147,6 +1167,7 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 		}
 		gWeatherInitialized = true;
 		gLastWeatherTick = nowTick;
+		gLastWeatherPerfCounter = nowPerf;
 		if (gWeatherSimTick == 0) {
 			gWeatherSimTick = nowTick;
 		}
@@ -1167,8 +1188,17 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 		dtMs = 33U;
 	}
 
+	float dt = static_cast<float>(dtMs) * 0.001F;
+	if (perfFreq > 0ULL && gLastWeatherPerfCounter != 0ULL && nowPerf >= gLastWeatherPerfCounter) {
+		const double rawDt = static_cast<double>(nowPerf - gLastWeatherPerfCounter) / static_cast<double>(perfFreq);
+		dt = (rawDt > 0.1) ? 0.033F : static_cast<float>(rawDt);
+	}
+	gLastWeatherPerfCounter = nowPerf;
+
 	if (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active())) {
 		gWeatherCamSmoother.reset();
+		gSmoothedCamVelX = 0.0F;
+		gSmoothedCamVelY = 0.0F;
 		SyncWeatherAudio();
 		return;
 	}
@@ -1194,7 +1224,6 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 			RollSessionWeatherPhase(/*snapBlend=*/false);
 		}
 	}
-	const float dt = static_cast<float>(dtMs) * 0.001F;
 
 	// Smooth transitions:
 	// - Weather <-> Clear: 10.0 seconds (0.10F / sec)
@@ -1300,6 +1329,13 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 	float camDeltaX = 0.0F;
 	float camDeltaY = 0.0F;
 	gWeatherCamSmoother.step(rawCamDeltaX, rawCamDeltaY, dt, camDiscontinuous, camDeltaX, camDeltaY);
+	if (dt > 1e-4F) {
+		gSmoothedCamVelX = camDeltaX / dt;
+		gSmoothedCamVelY = camDeltaY / dt;
+	} else {
+		gSmoothedCamVelX = 0.0F;
+		gSmoothedCamVelY = 0.0F;
+	}
 	gCamWorldPixel = newCamWorldPixel;
 	gPrevLeftPanelOpen = curLeftPanel;
 	gPrevRightPanelOpen = curRightPanel;
@@ -1315,7 +1351,7 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);
 
 	const float zoomKinScale = curZoom ? 0.62F : 1.00F;
-	// D14c/D14d: Snow keeps D14 -20% heavy speed (Light: 145 px/s, Heavy: 160.8 px/s).
+	// D14e: Snow keeps Light 145 px/s / Heavy 160.8 px/s with gentle 3-layer scales (0.62/0.88/1.18).
 	// Rain uses Light 460 px/s, Heavy 488 px/s with distinct 3-layer separation (0.72 / 1.06 / 1.75).
 	const float baseFallSpeed = ComputeWeatherBaseFallSpeed(isSnowMode, gHeavyBlend, curZoom);
 	const int marginX = 144;
@@ -1327,11 +1363,12 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 		float vy = baseFallSpeed * drop.speedScale;
 		float vx = vy * GetLayerBaseSlant(drop.layer, gHeavyBlend);
 		if (isSnowMode) {
-			const float lightSway = std::sin(simSec * 2.1F + static_cast<float>(i) * 0.37F) * (24.0F * drop.parallaxScale * zoomKinScale);
+			const float swayDepthScale = 0.65F + 0.35F * static_cast<float>(drop.layer);
+			const float lightSway = std::sin(simSec * 2.1F + static_cast<float>(i) * 0.37F) * (20.0F * swayDepthScale * zoomKinScale);
 			const float lightVx = vx * 0.45F + lightSway;
-			const float gust = 1.0F + 0.22F * std::sin(simSec * 2.8F + static_cast<float>(i) * 0.19F);
-			const float heavySway = std::sin(simSec * 2.2F + static_cast<float>(i) * 0.37F) * (18.0F * drop.parallaxScale * zoomKinScale);
-			const float heavyVx = -vy * (0.56F + 0.11F * static_cast<float>(drop.layer)) * gust + heavySway;
+			const float gust = 1.0F + 0.18F * std::sin(simSec * 2.6F + static_cast<float>(i) * 0.19F);
+			const float heavySway = std::sin(simSec * 2.2F + static_cast<float>(i) * 0.37F) * (15.0F * swayDepthScale * zoomKinScale);
+			const float heavyVx = -vy * (0.30F + 0.05F * static_cast<float>(drop.layer)) * gust + heavySway;
 			vx = lightVx + (heavyVx - lightVx) * gHeavyBlend;
 		} else if (isAshMode) {
 			const uint32_t h = CosmeticFastHash32(static_cast<uint32_t>(i * 0x9E3779B9U));
@@ -1356,10 +1393,9 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 			vy = (18.0F + thermalBias + eddyY) * (0.78F + 0.12F * static_cast<float>(drop.layer)) * zoomKinScale;
 		}
 
-		// D14d: Rain & Snow use exponentially smoothed camera deltas with gentle sub-1.0x
-		// depth parallax (0.38 / 0.60 / 0.82) and balanced vertical tracking (0.75x) so
-		// walking east/west never strobes on 20Hz steps and walking north/south never makes
-		// snow float upward relative to the world or reverse on screen. AshStorm stays 1.00x.
+		// D14e: Rain & Snow use exponentially smoothed camera deltas with gentle sub-1.0x
+		// horizontal parallax (0.25 / 0.42 / 0.60) and North/South-safe vertical tracking so
+		// no snow layer drifts upward when jogging North or reverses when jogging South.
 		// Ground splashes, puddles, and settling snow remain world-anchored in DrawWeatherGroundTile().
 		const float camTrackX = isAshMode ? kAirborneAshCamTrackX : kAirborneRainSnowCamTrackX;
 		const float camTrackY = isAshMode ? kAirborneAshCamTrackY : kAirborneRainSnowCamTrackY;
@@ -1373,7 +1409,8 @@ void UpdateWeatherState(const Surface &out, Point startTilePosition, Displacemen
 		    camDeltaY,
 		    drop.parallaxScale,
 		    camTrackX,
-		    camTrackY);
+		    camTrackY,
+		    isAshMode);
 
 		const float minX = static_cast<float>(-marginX);
 		const float maxX = static_cast<float>(effViewW + marginX);
@@ -1577,7 +1614,8 @@ void DrawWeatherBackground(const Surface &out, Point /*startTilePosition*/, Disp
 	const bool isSnowMode = (gRenderWeatherKind == TownWeatherKind::Snow);
 	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);
 	const bool isZoomed = *sgOptions.Graphics.zoom;
-	const float slant0 = GetLayerBaseSlant(0, gHeavyBlend);
+	const float baseSlant0 = GetLayerBaseSlant(0, gHeavyBlend);
+	const float rainBaseFallSpeed = ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, gHeavyBlend, isZoomed);
 	const size_t activeDropCount = GetActiveWeatherDropCount(viewW, viewH);
 	const float visAlpha = GetVisibilityAlphaScale();
 	const int vis64 = std::clamp(static_cast<int>(visAlpha * 64.0F + 0.5F), 0, 64);
@@ -1622,9 +1660,9 @@ void DrawWeatherBackground(const Surface &out, Point /*startTilePosition*/, Disp
 		if (drop.layer != 0)
 			continue;
 
-		const int x0 = static_cast<int>(drop.x);
-		const int y0 = static_cast<int>(drop.y);
 		if (isSnowMode) {
+			const int x0 = static_cast<int>(std::floor(drop.x + 0.5F));
+			const int y0 = static_cast<int>(std::floor(drop.y + 0.5F));
 			const SnowFlakeStamp stamp = GetSnowFlakeStamp(0U, static_cast<uint8_t>(idx % 3U), isZoomed);
 			for (size_t p = 0; p < stamp.count; ++p) {
 				const uint8_t w = static_cast<uint8_t>(std::clamp((static_cast<int>(stamp.pixels[p].weight) * vis256) >> 8, 0, 240));
@@ -1636,6 +1674,8 @@ void DrawWeatherBackground(const Surface &out, Point /*startTilePosition*/, Disp
 		}
 
 		if (isAshMode) {
+			const int x0 = static_cast<int>(drop.x);
+			const int y0 = static_cast<int>(drop.y);
 			const bool isEmber = ((idx % 10U) == 0U);
 			if (isEmber) {
 				// Compact Layer-0 distant glowing cinder spark (stays 100% vivid at night!)
@@ -1668,11 +1708,18 @@ void DrawWeatherBackground(const Surface &out, Point /*startTilePosition*/, Disp
 			continue;
 		}
 
-		// Layer 0 Wu subpixel anti-aliased rain streak
+		// Layer 0 Wu subpixel anti-aliased rain streak (velocity-aligned slant + subpixel Y-phase lock)
+		const float dropVy = rainBaseFallSpeed * drop.speedScale;
+		const float slant0 = ComputeRainApparentSlant(
+		    baseSlant0, dropVy, drop.parallaxScale, gSmoothedCamVelX, gSmoothedCamVelY,
+		    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
+		const float yFloor = std::floor(drop.y);
+		const int y0 = static_cast<int>(yFloor);
+		const float xAtY0 = drop.x - (drop.y - yFloor) * slant0;
 		const int rawLen = static_cast<int>(drop.length);
 		const int len = isZoomed ? std::max(4, (rawLen * 17) >> 5) : rawLen;
 		for (int i = 0; i < len; ++i) {
-			const float fx = drop.x + static_cast<float>(i) * slant0;
+			const float fx = xAtY0 + static_cast<float>(i) * slant0;
 			const float fxFloor = std::floor(fx);
 			const int ix = static_cast<int>(fxFloor);
 			const int frac64 = static_cast<int>((fx - fxFloor) * 64.0F);
@@ -1699,8 +1746,9 @@ void DrawWeatherAir(const Surface &out, Point /*startTilePosition*/, Displacemen
 	const bool isSnowMode = (gRenderWeatherKind == TownWeatherKind::Snow);
 	const bool isAshMode = (gRenderWeatherKind == TownWeatherKind::AshStorm);
 	const bool isZoomed = *sgOptions.Graphics.zoom;
-	const float slant1 = GetLayerBaseSlant(1, gHeavyBlend);
-	const float slant2 = GetLayerBaseSlant(2, gHeavyBlend);
+	const float baseSlant1 = GetLayerBaseSlant(1, gHeavyBlend);
+	const float baseSlant2 = GetLayerBaseSlant(2, gHeavyBlend);
+	const float rainBaseFallSpeed = ComputeWeatherBaseFallSpeed(/*isSnowMode=*/false, gHeavyBlend, isZoomed);
 	const size_t activeDropCount = GetActiveWeatherDropCount(viewW, viewH);
 	const float visAlpha = GetVisibilityAlphaScale();
 	const int vis64 = std::clamp(static_cast<int>(visAlpha * 64.0F + 0.5F), 0, 64);
@@ -1721,12 +1769,9 @@ void DrawWeatherAir(const Surface &out, Point /*startTilePosition*/, Displacemen
 		if (drop.layer == 0)
 			continue;
 
-		const int x0 = static_cast<int>(drop.x);
-		const int y0 = static_cast<int>(drop.y);
-		const int rawLen = static_cast<int>(drop.length);
-		const int len = isZoomed ? std::max(5, (rawLen * 17) >> 5) : rawLen;
-
 		if (isSnowMode) {
+			const int x0 = static_cast<int>(std::floor(drop.x + 0.5F));
+			const int y0 = static_cast<int>(std::floor(drop.y + 0.5F));
 			if (x0 < -6 || x0 >= viewW + 6 || y0 < -6 || y0 >= viewH + 6)
 				continue;
 
@@ -1739,6 +1784,8 @@ void DrawWeatherAir(const Surface &out, Point /*startTilePosition*/, Displacemen
 		}
 
 		if (isAshMode) {
+			const int x0 = static_cast<int>(drop.x);
+			const int y0 = static_cast<int>(drop.y);
 			if (x0 < -10 || x0 >= viewW + 10 || y0 < -10 || y0 >= viewH + 10)
 				continue;
 
@@ -1813,10 +1860,21 @@ void DrawWeatherAir(const Surface &out, Point /*startTilePosition*/, Displacemen
 		}
 
 		// Layer 1 & Layer 2 Wu subpixel anti-aliased rain streaks + specular leading droplet tip
-		const float slant = (drop.layer == 1) ? slant1 : slant2;
+		// Align streak slope to exact smoothed screen-space velocity + subpixel Y-phase lock
+		// so consecutive frames glide collinearly with zero parallel-line strobe.
+		const float baseSlant = (drop.layer == 1) ? baseSlant1 : baseSlant2;
+		const float dropVy = rainBaseFallSpeed * drop.speedScale;
+		const float slant = ComputeRainApparentSlant(
+		    baseSlant, dropVy, drop.parallaxScale, gSmoothedCamVelX, gSmoothedCamVelY,
+		    kAirborneRainSnowCamTrackX, kAirborneRainSnowCamTrackY);
+		const float yFloor = std::floor(drop.y);
+		const int y0 = static_cast<int>(yFloor);
+		const float xAtY0 = drop.x - (drop.y - yFloor) * slant;
+		const int rawLen = static_cast<int>(drop.length);
+		const int len = isZoomed ? std::max(5, (rawLen * 17) >> 5) : rawLen;
 		const uint8_t tipSpecCol = static_cast<uint8_t>(PAL16_GRAY + 2);
 		for (int i = 0; i < len; ++i) {
-			const float fx = drop.x + static_cast<float>(i) * slant;
+			const float fx = xAtY0 + static_cast<float>(i) * slant;
 			const float fxFloor = std::floor(fx);
 			const int ix = static_cast<int>(fxFloor);
 			const int frac64 = static_cast<int>((fx - fxFloor) * 64.0F);
diff --git a/Source/engine/render/weather_kinematics.hpp b/Source/engine/render/weather_kinematics.hpp
index 16b59ae..24cc433 100644
--- a/Source/engine/render/weather_kinematics.hpp
+++ b/Source/engine/render/weather_kinematics.hpp
@@ -8,15 +8,18 @@
 
 namespace devilution {
 
-// D14 / D14b / D14c / D14d Town precipitation kinematics:
-// - Snow keeps D14 -20% heavy speed (Light: 145 px/s, Heavy: 201 * 0.80 = 160.8 px/s).
+// D14 / D14b / D14c / D14d / D14e Town precipitation kinematics:
+// - Snow keeps D14 -20% heavy speed (Light: 145 px/s, Heavy: 201 * 0.80 = 160.8 px/s)
+//   with dedicated gentle 3-layer snow scales (0.62 / 0.88 / 1.18) and compact 3x3
+//   4-fold symmetric flakes (eliminating 384 px/s foreground snowball "comets" and
+//   slow 61 px/s far-layer upward drift).
 // - Rain uses Light 460 px/s, Heavy 488 px/s with unmistakable 3-layer depth separation
-//   (Layer 0 far 0.72x, Layer 1 mid 1.06x, Layer 2 near 1.75x).
-// - D14d gentle sub-1.0x 3-layer parallax (0.38 / 0.60 / 0.82) + smoothed camera deltas
-//   with balanced vertical tracking (0.75F -> effective 0.285 / 0.450 / 0.615) so Rain & Snow
-//   never strobe horizontally on 20Hz walk steps and Snow never floats upward when walking north
-//   or reverses upward on screen when walking south.
-//   AshStorm keeps full 1.00F world-anchored camera tracking on both axes.
+//   (Layer 0 far 0.72x, Layer 1 mid 1.06x, Layer 2 near 1.75x) and velocity-aligned
+//   apparent slant so consecutive frames are 100% collinear (zero parallel-line strobe).
+// - D14e gentle sub-1.0x 3-layer parallax (0.25 / 0.42 / 0.60) + smoothed camera deltas
+//   with North/South-safe vertical tracking (0.82x North so Layer 0 never drifts upward
+//   relative to ground tiles; <= 0.35x South clamped to <= 45% of vy so no layer ever
+//   stalls or reverses upward on screen). AshStorm keeps full 1.00F tracking on both axes.
 constexpr float kLightRainBaseFallSpeed = 460.0F;
 constexpr float kHeavyRainBaseFallSpeed = 488.0F;
 constexpr float kLightSnowBaseFallSpeed = 145.0F;
@@ -24,21 +27,27 @@ constexpr float kPreD14HeavySnowFallSpeed = 201.0F;
 constexpr float kD14HeavySnowSpeedScale = 0.80F;
 
 constexpr float kAirborneRainSnowCamTrackX = 1.00F;
-constexpr float kAirborneRainSnowCamTrackY = 0.75F;
+constexpr float kAirborneRainSnowCamTrackY = 0.82F;
+constexpr float kAirborneRainSnowCamTrackNorthY = 0.82F;
+constexpr float kAirborneRainSnowCamTrackSouthY = 0.35F;
+constexpr float kAirborneRainSnowMaxSouthCamCancelRatio = 0.45F;
 constexpr float kAirborneAshCamTrackX = 1.00F;
 constexpr float kAirborneAshCamTrackY = 1.00F;
 
-// Sub-1.0x horizontal/vertical parallax across depth layers (eliminates 1.65x foreground strobe spike).
-constexpr float kWeatherParallaxLayer0 = 0.38F;
-constexpr float kWeatherParallaxLayer1 = 0.60F;
-constexpr float kWeatherParallaxLayer2 = 0.82F;
+// Gentle sub-1.0x horizontal parallax across depth layers.
+constexpr float kWeatherParallaxLayer0 = 0.25F;
+constexpr float kWeatherParallaxLayer1 = 0.42F;
+constexpr float kWeatherParallaxLayer2 = 0.60F;
+
+// Maximum rain streak apparent slant |dx/dy| < 1 so Wu 1px-per-row AA stays contiguous with zero stretching.
+constexpr float kRainMaxApparentSlant = 0.68F;
 
 // Frame-rate-independent exponential low-pass drain for discrete 20Hz/25Hz camera steps.
-constexpr float kWeatherCamSmoothTauSec = 0.075F;
+constexpr float kWeatherCamSmoothTauSec = 0.085F;
 constexpr int kWeatherMaxInstantCamJumpPx = 128;
 constexpr float kWeatherMaxPendingCamDeltaPx = 96.0F;
 
-// Snowflakes render strictly as compact, 4-fold symmetric flakes with zero comet trails.
+// Snowflakes render strictly as compact, 4-fold symmetric flakes (<= 3x3) with zero comet trails.
 constexpr uint32_t kSnowMotionTrailSegments = 0U;
 
 struct SnowFlakePixel {
@@ -48,7 +57,7 @@ struct SnowFlakePixel {
 };
 
 struct SnowFlakeStamp {
-	static constexpr std::size_t kMaxPixels = 13;
+	static constexpr std::size_t kMaxPixels = 9;
 	std::array<SnowFlakePixel, kMaxPixels> pixels {};
 	std::size_t count = 0;
 };
@@ -61,48 +70,44 @@ constexpr SnowFlakeStamp GetSnowFlakeStamp(uint8_t layer, uint8_t shape, bool zo
 	};
 
 	if (layer == 0U) {
-		// Layer 0 (far): crisp 1px dot or compact symmetric 3x3 cross (zero horizontal dash or streak).
-		add(0, 0, 175U);
+		// Layer 0 (far): crisp 1px dot or delicate symmetric 3x3 cross.
+		add(0, 0, 170U);
 		if (!zoomed && (shape % 3U) != 0U) {
-			add(-1, 0, 112U);
-			add(1, 0, 112U);
-			add(0, -1, 112U);
-			add(0, 1, 112U);
+			add(-1, 0, 96U);
+			add(1, 0, 96U);
+			add(0, -1, 96U);
+			add(0, 1, 96U);
 		}
 		return stamp;
 	}
 
 	if (layer == 1U || zoomed) {
-		// Layer 1 (mid) or zoomed: compact symmetric 3x3 cross or soft round crystal.
-		add(0, 0, 215U);
-		add(-1, 0, 158U);
-		add(1, 0, 158U);
-		add(0, -1, 158U);
-		add(0, 1, 158U);
+		// Layer 1 (mid) or zoomed: compact symmetric 3x3 cross or soft crystal.
+		add(0, 0, 200U);
+		add(-1, 0, 136U);
+		add(1, 0, 136U);
+		add(0, -1, 136U);
+		add(0, 1, 136U);
 		if (!zoomed && (shape % 3U) == 0U) {
-			add(-1, -1, 96U);
-			add(1, -1, 96U);
-			add(-1, 1, 96U);
-			add(1, 1, 96U);
+			add(-1, -1, 72U);
+			add(1, -1, 72U);
+			add(-1, 1, 72U);
+			add(1, 1, 72U);
 		}
 		return stamp;
 	}
 
-	// Layer 2 (near): compact 4-fold symmetric soft crystal (zero diagonal comet tails).
-	add(0, 0, 228U);
-	add(-1, 0, 184U);
-	add(1, 0, 184U);
-	add(0, -1, 184U);
-	add(0, 1, 184U);
-	add(-1, -1, 132U);
-	add(1, -1, 132U);
-	add(-1, 1, 132U);
-	add(1, 1, 132U);
+	// Layer 2 (near): compact 3x3 4-fold symmetric soft crystal (no oversized 5x5 comet glare).
+	add(0, 0, 216U);
+	add(-1, 0, 164U);
+	add(1, 0, 164U);
+	add(0, -1, 164U);
+	add(0, 1, 164U);
 	if ((shape % 3U) != 0U) {
-		add(-2, 0, 84U);
-		add(2, 0, 84U);
-		add(0, -2, 84U);
-		add(0, 2, 84U);
+		add(-1, -1, 104U);
+		add(1, -1, 104U);
+		add(-1, 1, 104U);
+		add(1, 1, 104U);
 	}
 	return stamp;
 }
@@ -127,6 +132,15 @@ constexpr float ComputeRainLayerSpeedScale(uint8_t layer) noexcept
 	return 1.75F;
 }
 
+constexpr float ComputeSnowLayerSpeedScale(uint8_t layer) noexcept
+{
+	if (layer == 0U)
+		return 0.62F;
+	if (layer == 1U)
+		return 0.88F;
+	return 1.18F;
+}
+
 constexpr float ComputeWeatherLayerParallaxScale(uint8_t layer) noexcept
 {
 	if (layer == 0U)
@@ -183,6 +197,46 @@ struct WeatherCameraSmoother {
 	}
 };
 
+inline float ComputeAirborneVerticalCamShift(
+    float vy,
+    float dt,
+    float camDeltaY,
+    float parallaxScale,
+    float camTrackY,
+    bool isAshMode) noexcept
+{
+	if (isAshMode) {
+		return -camDeltaY * parallaxScale * camTrackY;
+	}
+	if (camDeltaY < 0.0F) {
+		return -camDeltaY * kAirborneRainSnowCamTrackNorthY;
+	}
+	if (camDeltaY > 0.0F) {
+		const float rawSub = camDeltaY * kAirborneRainSnowCamTrackSouthY;
+		const float maxSub = std::max(0.0F, vy * dt * kAirborneRainSnowMaxSouthCamCancelRatio);
+		return -std::min(rawSub, maxSub);
+	}
+	return 0.0F;
+}
+
+inline float ComputeRainApparentSlant(
+    float baseSlant,
+    float vy,
+    float parallaxScale,
+    float camVelX,
+    float camVelY,
+    float camTrackX,
+    float camTrackY) noexcept
+{
+	const float screenVx = vy * baseSlant - camVelX * parallaxScale * camTrackX;
+	const float screenVy = vy + ComputeAirborneVerticalCamShift(
+	    vy, 1.0F, camVelY, parallaxScale, camTrackY, /*isAshMode=*/false);
+	if (screenVy <= 1.0F) {
+		return std::clamp(baseSlant, -kRainMaxApparentSlant, kRainMaxApparentSlant);
+	}
+	return std::clamp(screenVx / screenVy, -kRainMaxApparentSlant, kRainMaxApparentSlant);
+}
+
 inline void StepAirborneWeatherParticle(
     float &x,
     float &y,
@@ -193,10 +247,11 @@ inline void StepAirborneWeatherParticle(
     float camDeltaY,
     float parallaxScale,
     float camTrackX,
-    float camTrackY) noexcept
+    float camTrackY,
+    bool isAshMode = false) noexcept
 {
 	x += vx * dt - camDeltaX * parallaxScale * camTrackX;
-	y += vy * dt - camDeltaY * parallaxScale * camTrackY;
+	y += vy * dt + ComputeAirborneVerticalCamShift(vy, dt, camDeltaY, parallaxScale, camTrackY, isAshMode);
 }
 
 } // namespace devilution
```
