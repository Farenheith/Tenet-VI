#!/bin/bash
# Configure (if needed), build Release, and run every offline test.
set -e
cd "$(dirname "$0")"
CM=$(command -v cmake || ls "/c/Program Files/Microsoft Visual Studio/2022/"*/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe 2>/dev/null | head -1)
if [ -z "$CM" ]; then
  echo "cmake not found" >&2
  exit 1
fi
if [ ! -d build ]; then
  "$CM" -B build -A x64
fi
"$CM" --build build --config Release -- -m
"$(dirname "$CM")/ctest" --test-dir build -C Release -j5 --output-on-failure
