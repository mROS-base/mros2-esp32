#!/usr/bin/env bash
# Host-side tests: need only a C++ compiler and the mros2 submodule
# (git submodule update --init --recursive).
#   ./tests/host/run.sh
set -eu
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${ROOT}/build/host_tests"
CXX="${CXX:-g++}"
mkdir -p "${OUT}"
"${CXX}" -std=c++17 -Wall -Wextra -I"${ROOT}/platform" -I"${ROOT}/mros2/include" \
  -I"${ROOT}/mros2/embeddedRTPS/include" -I"${ROOT}/tests/host/stubs" \
  "${ROOT}/tests/host/test_qos_presets.cpp" \
  -o "${OUT}/test_qos_presets"
"${OUT}/test_qos_presets"
