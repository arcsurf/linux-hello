#!/usr/bin/env bash
# Compiles inside the build container: scripts/compile.sh <build dir> [cmake options]
set -euo pipefail
cd "$(dirname "$0")/.."
out=$1; shift
scripts/build-opencv.sh "build/opencv-$(uname -m)"
cmake -S . -B "$out" -G Ninja -DCMAKE_INSTALL_PREFIX=/usr \
    -DOpenCV_DIR="$PWD/build/opencv-$(uname -m)/lib/cmake/opencv4" "$@"
cmake --build "$out"
