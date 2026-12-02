#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

OUT_EXE="${1:-${ROOT}/misc/dx-eternity.exe}"

# Auto-recover after any container reset or missing build tree
if ! command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1 \
   || [[ "$(readlink -f "$(command -v x86_64-w64-mingw32-g++)")" != *-posix ]] \
   || ! command -v cmake >/dev/null 2>&1 \
   || ! command -v ninja >/dev/null 2>&1 \
   || [[ ! -f "${ROOT}/.deps/mingw-sysroot/lib/libOpenAL32.a" ]] \
   || [[ ! -f "${ROOT}/.deps/mingw-sysroot/.openal-eternity-1.23.1" ]] \
   || [[ ! -f "${ROOT}/work_cache/dx-build/build.ninja" ]] \
   || [[ -e /usr/x86_64-w64-mingw32/lib/libwinpthread.dll.a ]] \
   || [[ -e /usr/x86_64-w64-mingw32/lib/libpthread.dll.a ]]; then
  bash "${ROOT}/.tools/bootstrap-env.sh"
fi

# Sync overlay (mtime-preserving for fast incremental Ninja builds)
python3 "${ROOT}/.tools/sync-overlay.py"

# Build
ninja -C "${ROOT}/work_cache/dx-build" -j"$(nproc)" devilutionx

# Strip & package synchronously
x86_64-w64-mingw32-strip --strip-unneeded "${ROOT}/work_cache/dx-build/devilutionx.exe"
mkdir -p "$(dirname "${OUT_EXE}")"
cp -f "${ROOT}/work_cache/dx-build/devilutionx.exe" "${OUT_EXE}"

# Mandatory verification: SHA-256 match, DLL allowlist, embedded version, PE .text hash, parity
python3 "${ROOT}/.tools/verify-binary.py" "${ROOT}/work_cache/dx-build/devilutionx.exe" "${OUT_EXE}"
python3 "${ROOT}/.tools/sync-overlay.py" --check
