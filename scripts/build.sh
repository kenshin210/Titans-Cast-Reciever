#!/usr/bin/env bash
# Builds Titans into build/. When Open Screen (third_party/, the part that
# receives the cast) is missing, it is fetched and built first.
#
# Usage: scripts/build.sh [Release|Debug] [--no-openscreen]
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_TYPE=Release
OPENSCREEN=1
for arg in "$@"; do
    case "$arg" in
        --no-openscreen) OPENSCREEN=0 ;;
        -h|--help) sed -n '2,5p' "$0"; exit 0 ;;
        *) BUILD_TYPE="$arg" ;;
    esac
done

if [ "$OPENSCREEN" = 1 ]; then
    bash "${ROOT_DIR}/scripts/bootstrap_openscreen.sh"
fi

TESTS=OFF
[ ! -d "${ROOT_DIR}/tests/unit" ] || TESTS=ON

# A build folder copied from another place or PC does not work here.
CACHE="${ROOT_DIR}/build/CMakeCache.txt"
if [ -f "${CACHE}" ] && ! grep -qxF "CMAKE_HOME_DIRECTORY:INTERNAL=${ROOT_DIR}" "${CACHE}"; then
    echo "[Titans] The build folder was made somewhere else; starting it again."
    rm -rf "${CACHE}" "${ROOT_DIR}/build/CMakeFiles"
fi

cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build" \
    -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
    -DBUILD_TESTS="${TESTS}"

cmake --build "${ROOT_DIR}/build" -j"$(nproc)"
echo "[Titans] Build succeeded: ${ROOT_DIR}/build"
if [ ! -x "${ROOT_DIR}/third_party/openscreen-src/openscreen/out/Release/cast_receiver" ]; then
    echo "[Titans] Note: Open Screen cast_receiver not built yet; run scripts/bootstrap_openscreen.sh"
fi
