#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

cmake -S . -B build -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=cmake/aarch64-baremetal.cmake \
    -DCMAKE_BUILD_TYPE=Debug
cmake --build build
