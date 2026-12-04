#!/usr/bin/env bash
set -euo pipefail

# Reproducible overlay-merge and headless Clang libFuzzer build script for dx-eternity.
# Clones pinned upstream diasurgical/devilutionX, overlays dx-eternity Source/ and fuzz/,
# configures headless Linux build (NOSOUND, DX_USE_GUARD_STUB, Clang + ASan + UBSan + libFuzzer),
# and builds ONLY the fuzz targets (never builds GUI release binaries or installers).

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
source "${SCRIPT_DIR}/UPSTREAM_PIN.env"

WORK_DIR="${1:-/tmp/dx-eternity-fuzz-work}"
MERGED_DIR="${WORK_DIR}/merged"
BUILD_DIR="${WORK_DIR}/build"

echo "=== [1/4] Preparing pinned upstream diasurgical/devilutionX ==="
echo "Upstream repo   : ${UPSTREAM_REPO}"
echo "Upstream tag    : ${UPSTREAM_TAG}"
echo "Upstream commit : ${UPSTREAM_COMMIT}"
echo "Work directory  : ${WORK_DIR}"

mkdir -p "${WORK_DIR}"

if [ -d "${MERGED_DIR}/.git" ]; then
  CURRENT_HEAD="$(git -C "${MERGED_DIR}" rev-parse HEAD 2>/dev/null || true)"
  if [ "${CURRENT_HEAD}" = "${UPSTREAM_COMMIT}" ]; then
    echo "Reusing existing upstream checkout at ${CURRENT_HEAD} (cleaning working tree)..."
    git -C "${MERGED_DIR}" reset --hard "${UPSTREAM_COMMIT}" >/dev/null
    git -C "${MERGED_DIR}" clean -fdx -e build >/dev/null
  else
    rm -rf "${MERGED_DIR}"
  fi
fi

if [ ! -d "${MERGED_DIR}/.git" ]; then
  rm -rf "${MERGED_DIR}"
  git clone --depth 1 --branch "${UPSTREAM_TAG}" "${UPSTREAM_REPO}" "${MERGED_DIR}"
fi

ACTUAL_COMMIT="$(git -C "${MERGED_DIR}" rev-parse HEAD)"
if [ "${ACTUAL_COMMIT}" != "${UPSTREAM_COMMIT}" ]; then
  echo "ERROR: Upstream commit mismatch! Expected ${UPSTREAM_COMMIT}, got ${ACTUAL_COMMIT}" >&2
  exit 1
fi
echo "Verified upstream HEAD: ${ACTUAL_COMMIT} (tag ${UPSTREAM_TAG})"

echo "=== [2/4] Applying dx-eternity overlay cleanly onto upstream ==="
OVERLAY_FILE_COUNT="$(find "${REPO_ROOT}/Source" -type f | wc -l)"
cp -a "${REPO_ROOT}/Source/." "${MERGED_DIR}/Source/"

# Provide stb headers from system libstb-dev for overlay files (animated_gif.cpp, eternity_lobby.cpp)
mkdir -p "${MERGED_DIR}/3rdParty/stb"
if [ -f /usr/include/stb/stb_image.h ] && [ -f /usr/include/stb/stb_truetype.h ]; then
  cp /usr/include/stb/*.h "${MERGED_DIR}/3rdParty/stb/"
else
  echo "ERROR: Missing /usr/include/stb/stb_image.h or stb_truetype.h (install libstb-dev)." >&2
  exit 1
fi

# Copy fuzz harnesses into merged tree and hook into top-level CMakeLists.txt (without touching Source/)
rm -rf "${MERGED_DIR}/fuzz"
cp -a "${REPO_ROOT}/fuzz" "${MERGED_DIR}/fuzz"
if ! grep -q "add_subdirectory(fuzz)" "${MERGED_DIR}/CMakeLists.txt"; then
  printf '\nadd_subdirectory(fuzz)\n' >> "${MERGED_DIR}/CMakeLists.txt"
fi

# Overlay merge verification summary
for req in \
  "Source/net/realm_client.cpp" \
  "Source/net/realm_protocol.hpp" \
  "Source/dvlnet/realm_relay.cpp" \
  "Source/pack.cpp" \
  "Source/loadsave.cpp" \
  "Source/pfile.cpp" \
  "Source/msg.cpp" \
  "Source/items/validation.cpp" \
  "Source/realm/dx_eternity_guard_stub.cpp" \
  "fuzz/fuzz_realm_protocol.cpp" \
  "fuzz/fuzz_pack_and_msg.cpp" \
  "fuzz/fuzz_icons_and_weather.cpp"; do
  if [ ! -f "${MERGED_DIR}/${req}" ]; then
    echo "ERROR: Expected overlaid file missing: ${req}" >&2
    exit 1
  fi
done
echo "Overlay merge confirmed: ${OVERLAY_FILE_COUNT} Source/ files applied cleanly over devilutionX ${UPSTREAM_TAG} (${ACTUAL_COMMIT})."

echo "=== [3/4] Configuring headless Clang + ASan + UBSan + libFuzzer build ==="
export CCACHE_BASEDIR="${MERGED_DIR}"
export CCACHE_NOHASHDIR=1
cmake -S "${MERGED_DIR}" -B "${BUILD_DIR}" -G Ninja \
  -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_FLAGS="-O1 -gline-tables-only -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_CXX_FLAGS="-O1 -gline-tables-only -include libintl.h -include netinet/tcp.h -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_C_FLAGS_RELWITHDEBINFO="-DNDEBUG" \
  -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="-DNDEBUG" \
  -DNOSOUND=ON \
  -DDX_USE_GUARD_STUB=ON \
  -DDISABLE_ZERO_TIER=ON \
  -DDISABLE_TCP=ON \
  -DDISABLE_LTO=ON \
  -DBUILD_TESTING=OFF \
  -DBUILD_ASSETS_MPQ=OFF \
  -DCPACK=OFF \
  -DASAN=OFF \
  -DUBSAN=OFF

echo "=== [4/4] Building fuzz targets ONLY (no GUI release binary) ==="
cmake --build "${BUILD_DIR}" --target fuzz_realm_protocol fuzz_pack_and_msg fuzz_icons_and_weather

ls -lh \
  "${BUILD_DIR}/fuzz/fuzz_realm_protocol" \
  "${BUILD_DIR}/fuzz/fuzz_pack_and_msg" \
  "${BUILD_DIR}/fuzz/fuzz_icons_and_weather"
echo "Fuzz build succeeded."
