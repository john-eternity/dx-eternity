#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

REBUILD_OPENAL=0
RECONFIGURE=0
for arg in "$@"; do
  case "${arg}" in
    --rebuild-openal) REBUILD_OPENAL=1 ;;
    --reconfigure) RECONFIGURE=1 ;;
    *) echo "Unknown argument: ${arg}" >&2; exit 2 ;;
  esac
done

APT_ARCHIVES="${ROOT}/.deps/apt-cache/archives"
SYSROOT="${ROOT}/.deps/mingw-sysroot"
CPM_CACHE="${ROOT}/.deps/cpm-cache"
DOWNLOADS="${ROOT}/.deps/downloads"
OPENAL_TAR="${DOWNLOADS}/openal-soft-1.23.1.tar.gz"
OPENAL_SRC="${ROOT}/.deps/src/openal-soft-1.23.1"
OPENAL_STAMP="${SYSROOT}/.openal-eternity-1.23.1"
DX_SRC="${ROOT}/work_cache/devilutionx"
DX_BUILD="${ROOT}/work_cache/dx-build"

mkdir -p "${APT_ARCHIVES}" "${SYSROOT}" "${CPM_CACHE}" "${DOWNLOADS}" "${ROOT}/.deps/src" "${ROOT}/work_cache"

has_host_tools() {
  command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 \
    && command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1 \
    && command -v x86_64-w64-mingw32-windres >/dev/null 2>&1 \
    && command -v x86_64-w64-mingw32-strip >/dev/null 2>&1 \
    && command -v x86_64-w64-mingw32-objdump >/dev/null 2>&1 \
    && command -v cmake >/dev/null 2>&1 \
    && command -v ninja >/dev/null 2>&1 \
    && command -v pkg-config >/dev/null 2>&1 \
    && command -v patch >/dev/null 2>&1 \
    && command -v msgmerge >/dev/null 2>&1 \
    && [[ -x /usr/bin/x86_64-w64-mingw32-g++-posix ]]
}

# 1. Restore host toolchain (fast offline .deb restore after container reset, with apt fallback)
if ! has_host_tools; then
  echo "[bootstrap] Restoring host MinGW-w64 / CMake / Ninja toolchain..."
  if compgen -G "${APT_ARCHIVES}/*.deb" >/dev/null 2>&1; then
    echo "[bootstrap] Installing cached .deb packages from ${APT_ARCHIVES}..."
    dpkg --force-confold -i "${APT_ARCHIVES}"/*.deb >/dev/null 2>&1 || true
  fi
  if ! has_host_tools; then
    echo "[bootstrap] Fetching/completing packages via apt-get..."
    apt-get update -qq
    DEBIAN_FRONTEND=noninteractive apt-get install -y -f \
      -o "Dir::Cache::Archives=${APT_ARCHIVES}" \
      -o APT::Keep-Downloaded-Packages=true \
      g++-mingw-w64-x86-64-posix \
      gcc-mingw-w64-x86-64-posix \
      mingw-w64-tools \
      cmake \
      ninja-build \
      pkg-config \
      patch \
      gettext \
      bzip2 \
      xz-utils
  fi
fi

# Always ensure POSIX thread model alternatives are active
if [[ -x /usr/bin/x86_64-w64-mingw32-gcc-posix ]]; then
  update-alternatives --set x86_64-w64-mingw32-gcc /usr/bin/x86_64-w64-mingw32-gcc-posix >/dev/null 2>&1 || true
fi
if [[ -x /usr/bin/x86_64-w64-mingw32-g++-posix ]]; then
  update-alternatives --set x86_64-w64-mingw32-g++ /usr/bin/x86_64-w64-mingw32-g++-posix >/dev/null 2>&1 || true
fi

# 2. Enforce static libwinpthread / libpthread linkage (survives container resets)
if [[ -e /usr/x86_64-w64-mingw32/lib/libwinpthread.dll.a || -e /usr/x86_64-w64-mingw32/lib/libpthread.dll.a ]]; then
  echo "[bootstrap] Removing dynamic winpthread import stubs to guarantee static linkage..."
  rm -f /usr/x86_64-w64-mingw32/lib/libwinpthread.dll.a /usr/x86_64-w64-mingw32/lib/libpthread.dll.a
fi

# 3. Ensure patched static OpenAL Soft 1.23.1 (BSinc24 + HRIR) is installed in .deps/mingw-sysroot
if [[ "${REBUILD_OPENAL}" -eq 1 || ! -f "${SYSROOT}/lib/libOpenAL32.a" || ! -f "${OPENAL_STAMP}" ]]; then
  echo "[bootstrap] Building patched static OpenAL Soft 1.23.1 into ${SYSROOT}..."
  if [[ ! -f "${OPENAL_TAR}" ]]; then
    curl -sSL -o "${OPENAL_TAR}" https://github.com/kcat/openal-soft/archive/refs/tags/1.23.1.tar.gz
  fi
  rm -rf "${OPENAL_SRC}" "${ROOT}/work_cache/openal-build"
  tar -xzf "${OPENAL_TAR}" -C "${ROOT}/.deps/src"
  patch -d "${OPENAL_SRC}" -p1 -N < "${ROOT}/.tools/patches/openal-soft-1.23.1-eternity.patch"
  cmake -S "${OPENAL_SRC}" -B "${ROOT}/work_cache/openal-build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="${ROOT}/.tools/toolchain-mingw64.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${SYSROOT}" \
    -DLIBTYPE=STATIC \
    -DALSOFT_UTILS=OFF \
    -DALSOFT_NO_CONFIG_UTIL=ON \
    -DALSOFT_EXAMPLES=OFF \
    -DALSOFT_TESTS=OFF \
    -DALSOFT_EMBED_HRTF_DATA=ON \
    -DALSOFT_BACKEND_WASAPI=ON \
    -DALSOFT_BACKEND_DSOUND=ON \
    -DALSOFT_BACKEND_WINMM=ON
  ninja -C "${ROOT}/work_cache/openal-build" -j"$(nproc)" install
  date -u +"%Y-%m-%dT%H:%M:%SZ" > "${OPENAL_STAMP}"
fi

# 4. Ensure DevilutionX 1.5.4 base source tree is present
if [[ ! -f "${DX_SRC}/CMakeLists.txt" ]]; then
  echo "[bootstrap] Cloning DevilutionX 1.5.4 base tree into ${DX_SRC}..."
  rm -rf "${DX_SRC}"
  git clone --depth 1 --branch 1.5.4 https://github.com/diasurgical/devilutionX.git "${DX_SRC}"
fi

# 5. Sync DX:Eternity overlay (Source/ and 3rdParty/stb/)
python3 "${ROOT}/.tools/sync-overlay.py"

# 6. Configure CMake + Ninja build tree (using persistent .deps/cpm-cache)
if [[ "${RECONFIGURE}" -eq 1 || ! -f "${DX_BUILD}/build.ninja" ]]; then
  echo "[bootstrap] Configuring CMake Ninja build in ${DX_BUILD}..."
  cmake -S "${DX_SRC}" -B "${DX_BUILD}" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="${ROOT}/.tools/toolchain-mingw64.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DFETCHCONTENT_BASE_DIR="${CPM_CACHE}" \
    -DCMAKE_FIND_PACKAGE_PREFER_CONFIG=ON \
    -DOPENAL_INCLUDE_DIR="${SYSROOT}/include" \
    -DDISCORD_INTEGRATION=ON \
    -DREALM_CHAOS_TEST=OFF \
    -DBUILD_TESTING=OFF \
    -DBUILD_ASSETS_MPQ=OFF \
    -DDEVILUTIONX_SYSTEM_SDL2=OFF -DDEVILUTIONX_STATIC_SDL2=OFF \
    -DDEVILUTIONX_SYSTEM_SDL_IMAGE=OFF -DDEVILUTIONX_STATIC_SDL_IMAGE=ON \
    -DDEVILUTIONX_SYSTEM_LIBPNG=OFF -DDEVILUTIONX_STATIC_LIBPNG=ON \
    -DDEVILUTIONX_SYSTEM_ZLIB=OFF -DDEVILUTIONX_STATIC_ZLIB=ON \
    -DDEVILUTIONX_SYSTEM_BZIP2=OFF -DDEVILUTIONX_STATIC_BZIP2=ON \
    -DDEVILUTIONX_SYSTEM_LIBFMT=OFF -DDEVILUTIONX_STATIC_LIBFMT=ON \
    -DDEVILUTIONX_SYSTEM_SDL_AUDIOLIB=OFF -DDEVILUTIONX_STATIC_SDL_AUDIOLIB=ON \
    -DDEVILUTIONX_SYSTEM_LIBSODIUM=OFF -DDEVILUTIONX_STATIC_LIBSODIUM=ON \
    -DDEVILUTIONX_SYSTEM_SIMPLEINI=OFF -DDEVILUTIONX_STATIC_SIMPLEINI=ON \
    -DDEVILUTIONX_STATIC_CXX_STDLIB=ON \
    -DDEVILUTIONX_DISABLE_STRIP=ON
fi

echo "[bootstrap] Environment ready."
