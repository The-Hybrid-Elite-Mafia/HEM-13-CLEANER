#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
mkdir -p build-native
cxx=${CXX:-g++}
flags=(-std=c++23 -O2 -Wall -Wextra -Wpedantic -Wconversion -DENABLE_AI_WORKER=0 -pthread -Iinclude)
core=(src/dsp.cpp src/wav.cpp src/session.cpp)
"$cxx" --version | head -1
"$cxx" "${flags[@]}" "${core[@]}" tests/headless.cpp -o build-native/hem13_tests
./build-native/hem13_tests
"$cxx" "${flags[@]}" "${core[@]}" src/cli.cpp -o build-native/hem13_cli
python3 tools/make_layout.py --check
python3 tests/cli_wav.py build-native/hem13_cli
