#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

TEST_DIR="${ROOT}/.tools/tests"
GTEST_SRC="${ROOT}/work_cache/gtest-src"
OUT_DIR="${ROOT}/work_cache/gtest-tests"
OUT_BIN="${OUT_DIR}/client_gtest"

mkdir -p "${OUT_DIR}"

if [[ ! -f "${GTEST_SRC}/googletest/src/gtest-all.cc" ]]; then
  echo "[tests] Fetching GoogleTest v1.14.0 into ${GTEST_SRC}..."
  rm -rf "${GTEST_SRC}"
  git clone --depth 1 --branch v1.14.0 https://github.com/google/googletest.git "${GTEST_SRC}"
fi

g++ -std=c++17 -O2 -Wall -Wextra -Werror \
  -I"${GTEST_SRC}/googletest/include" \
  -I"${GTEST_SRC}/googletest" \
  -I"${TEST_DIR}/trn_stubs" \
  -I"${ROOT}/Source" \
  "${GTEST_SRC}/googletest/src/gtest-all.cc" \
  "${GTEST_SRC}/googletest/src/gtest_main.cc" \
  "${ROOT}/Source/engine/trn.cpp" \
  "${TEST_DIR}"/*_test.cpp \
  -pthread -o "${OUT_BIN}"

"${OUT_BIN}" "$@"
