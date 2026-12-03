#!/usr/bin/env bash
# Configure, build and run the engine test suite inside the dev container.
# Corpus tests (test_corpus / test_scene / test_audio / test_walk_corpus)
# self-skip unless JUNGLE_DATA points at a directory with the original
# JUNGLE/*.BIN files (see README).
set -euo pipefail

cd "$(dirname "$0")/.."

cmake -S engine -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
