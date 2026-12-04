# Recreating the DX:Eternity Client Workspace (`Beta v0.9y`)

Unpack this archive directly into the workspace root (e.g. `/app/applet`).

## 1. Preview Web Server (Port 3000)
```bash
npm run dev   # runs: node server.cjs
```
Serves `index.html` and `/api/latest` + `/api/download/*` for `misc/` release artifacts.

## 2. Upstream DevilutionX Base Overlay
Clone DevilutionX 1.5.4 into `work_cache/devilutionx` (keep workspace root free of `3rdParty/` and `Packaging/`):
```bash
git clone https://github.com/diasurgical/devilutionX.git work_cache/devilutionx
git -C work_cache/devilutionx checkout 9f30593b4c2e706d6d6a66edfbc3aa6ada8861b4
mkdir -p work_cache/devilutionx/3rdParty/stb
cp -p work_cache/vendor_extras/stb/stb_image.h work_cache/vendor_extras/stb/stb_truetype.h work_cache/devilutionx/3rdParty/stb/
cp -p work_cache/vendor_extras/icon.ico work_cache/devilutionx/Packaging/windows/icon.ico
cp -p test/torment_yellow_items_test.cpp work_cache/devilutionx/test/
cp -p work_cache/gtest-tests/class_skills_rebalance_test.cpp work_cache/devilutionx/test/
python3 work_cache/tools/sync-overlay.py
```

## 3. System Tooling & Static OpenAL Soft Sysroot (MinGW-w64)
Required apt packages: `g++-mingw-w64-x86-64-posix`, `gcc-mingw-w64-x86-64-posix`, `mingw-w64-tools`, `cmake`, `ninja-build`, `pkg-config`, `patch`, `gettext`, `bzip2`, `xz-utils`, `python3-pil`.
Build static OpenAL Soft (`-DLIBTYPE=STATIC`) into `.deps/mingw-sysroot` so `OpenAL_DIR=.deps/mingw-sysroot/lib/cmake/OpenAL` resolves, and update `DX_MINGW_SYSROOT` in `work_cache/tools/toolchain-mingw64.cmake` if the workspace path differs from `/app/applet`.

## 4. Official Win64 Release Build (`Beta v0.9y`)
Official Guard archive is included at `work_cache/guard_private/libdx_eternity_guard-win64.a`
(SHA-256: `8f94266f556423380d0174a0fdf8754eeebeb3b6b2eaba52111fc9ca57871d5d`).
```bash
cmake -S work_cache/devilutionx -B work_cache/dx-build -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$(pwd)/work_cache/tools/toolchain-mingw64.cmake" \
  -DCPM_SOURCE_CACHE="$(pwd)/.deps/cpm-cache" \
  -DCMAKE_BUILD_TYPE=Release \
  -DDISCORD_INTEGRATION=ON \
  -DDX_USE_GUARD_STUB=OFF \
  -DREALM_CHAOS_TEST=OFF \
  -DPACKET_ENCRYPTION=ON \
  -DBUILD_TESTING=OFF
ninja -C work_cache/dx-build devilutionx
x86_64-w64-mingw32-strip --strip-unneeded work_cache/dx-build/devilutionx.exe
cp -f work_cache/dx-build/devilutionx.exe misc/dx-eternity-v0.9y.exe
python3 work_cache/tools/verify-binary.py misc/dx-eternity-v0.9y.exe
```

## 5. Tests
- Weather & clear ambience test:
  `g++ -std=c++17 -O2 -Wall -Wextra -Werror -ISource test/snow_world_space_test.cpp -o work_cache/snow_world_space_test && ./work_cache/snow_world_space_test`
- Standalone GoogleTest suites (`work_cache/gtest-tests/client_c14_test.cpp`, `client_c16_test.cpp`, `client_c17_test.cpp`):
  Clone GoogleTest (`f8d7d77c06936315286eb55f8de22cd23c188571`) into `work_cache/gtest-src` and compile with `-Iwork_cache/gtest-tests/trn_stubs -ISource`.
- Native Linux `liblibdevilutionx_so.so` tests (`torment_yellow_items_test`, `class_skills_rebalance_test`):
  Configure `work_cache/linux-test-build` with `-DNOSOUND=ON -DDX_USE_GUARD_STUB=ON -DBUILD_TESTING=ON` and link `work_cache/vendor_extras/nosound_dx_stubs.cpp` when linking test executables.
