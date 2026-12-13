#!/usr/bin/env bash
# Builds Scrolls on Linux (ADR-0021).
#   ./build.sh          cross-build Scrolls.exe with MinGW-w64 (sudo apt install g++-mingw-w64-x86-64-posix cmake ninja-build)
#   ./build.sh tests    native Linux build of the portable core and its tests, then runs them
set -euo pipefail
cd "$(dirname "$0")"
python3 tools/gen_strings.py > /dev/null
if [ "${1:-}" = "tests" ]; then
  cmake -S . -B build/native -G Ninja -DCMAKE_BUILD_TYPE=Release > /dev/null
  cmake --build build/native --target scrolls_tests
  (cd build/native && ./scrolls_tests)
  exit $?
fi
CFG="${1:-Release}"
cmake -S . -B build/mingw -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE="$CFG" > /dev/null
cmake --build build/mingw
c++ -O2 -std=c++20 tools/check_imports.cpp -o build/check_imports
build/check_imports build/mingw/Scrolls.exe
mkdir -p dist && cp build/mingw/Scrolls.exe dist/Scrolls.exe
ls -l dist/Scrolls.exe
