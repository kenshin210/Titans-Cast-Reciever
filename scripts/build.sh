#!/usr/bin/env bash
# Builds Titans into build/. Run scripts/bootstrap_openscreen.sh first to get
# the Open Screen receiver backend (the default); Titans finds it in third_party/.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_TYPE="${1:-Release}"

cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build" \
    -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
    -DBUILD_TESTS=ON

cmake --build "${ROOT_DIR}/build" -j"$(nproc)"
echo "[Titans] Build succeeded: ${ROOT_DIR}/build"
if [ ! -x "${ROOT_DIR}/third_party/openscreen-src/openscreen/out/Release/cast_receiver" ]; then
    echo "[Titans] Note: Open Screen cast_receiver not built yet; run scripts/bootstrap_openscreen.sh"
fi
