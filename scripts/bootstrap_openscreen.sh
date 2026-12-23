#!/usr/bin/env bash
# Fetches and builds Google's Open Screen cast_receiver (the default Titans
# receiver backend) into third_party/. No root needed: depot_tools and the
# Chromium clang/gn toolchain are downloaded into third_party/ too.
#
# Usage: scripts/bootstrap_openscreen.sh [--with-sender] [--update]
#   --with-sender  also build cast_sender (needs libopus + libvpx), used by
#                  scripts/e2e_openscreen.sh
#   --update       build the latest Open Screen instead of the pinned commit
#
# System packages (Arch): sudo pacman -S --needed git python ninja ffmpeg sdl2
#                         [opus libvpx for --with-sender]
set -euo pipefail

# Open Screen revision Titans was tested against (Section 19: pin versions).
OPENSCREEN_REVISION="3075f6686e3fa54657fe0fdb6f28ce5dd057d596"

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TP_DIR="${ROOT_DIR}/third_party"
DEPOT_TOOLS="${TP_DIR}/depot_tools"
GCLIENT_ROOT="${TP_DIR}/openscreen-src"
OS_DIR="${GCLIENT_ROOT}/openscreen"
OUT_DIR="${OS_DIR}/out/Release"
# Titans patches applied on top of the pinned revision (Default Media Receiver relay).
PATCH_DIR="${ROOT_DIR}/packaging/openscreen"

WITH_SENDER=0
UPDATE=0
for arg in "$@"; do
    case "$arg" in
        --with-sender) WITH_SENDER=1 ;;
        --update) UPDATE=1 ;;
        -h|--help) sed -n '2,13p' "$0"; exit 0 ;;
        *) echo "[Titans] Unknown option: $arg" >&2; exit 2 ;;
    esac
done

for tool in git python3 ninja pkg-config; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "[Titans] ERROR: '$tool' is required. On Arch: sudo pacman -S --needed git python ninja pkgconf" >&2
        exit 1
    fi
done
for lib in libavcodec libavformat libavutil libswresample sdl2; do
    if ! pkg-config --exists "$lib"; then
        echo "[Titans] ERROR: missing $lib development files. On Arch: sudo pacman -S --needed ffmpeg sdl2" >&2
        exit 1
    fi
done
if [ "$WITH_SENDER" = 1 ]; then
    for lib in opus vpx; do
        if ! pkg-config --exists "$lib"; then
            echo "[Titans] ERROR: --with-sender needs $lib. On Arch: sudo pacman -S --needed opus libvpx" >&2
            exit 1
        fi
    done
fi

# Resolve the system ninja now: depot_tools (added to PATH below) ships a
# ninja wrapper that fails without a full depot_tools bootstrap.
NINJA="$(command -v ninja)"

mkdir -p "${TP_DIR}"
export DEPOT_TOOLS_UPDATE=0 DEPOT_TOOLS_METRICS=0
if [ ! -d "${DEPOT_TOOLS}" ]; then
    echo "[Titans] Fetching depot_tools..."
    git clone --depth 1 https://chromium.googlesource.com/chromium/tools/depot_tools.git "${DEPOT_TOOLS}"
fi
export PATH="${DEPOT_TOOLS}:${PATH}"

mkdir -p "${GCLIENT_ROOT}"
cd "${GCLIENT_ROOT}"
if [ ! -f .gclient ]; then
    gclient config --unmanaged https://chromium.googlesource.com/openscreen
fi
if [ ! -d "${OS_DIR}/.git" ]; then
    git clone https://chromium.googlesource.com/openscreen "${OS_DIR}"
fi

cd "${OS_DIR}"
# Take our patches off before switching revisions; re-applied below.
for patch in $(ls -r "${PATCH_DIR}"/*.patch 2>/dev/null); do
    if git apply --reverse --check "$patch" 2>/dev/null; then
        git apply --reverse "$patch"
    fi
done
if [ "$UPDATE" = 1 ]; then
    git fetch origin main
    git checkout --detach FETCH_HEAD
else
    if ! git cat-file -e "${OPENSCREEN_REVISION}^{commit}" 2>/dev/null; then
        git fetch origin "${OPENSCREEN_REVISION}" || git fetch --unshallow origin || git fetch origin
    fi
    git checkout --detach "${OPENSCREEN_REVISION}"
fi
echo "[Titans] Open Screen at $(git rev-parse --short HEAD)"
for patch in "${PATCH_DIR}"/*.patch; do
    [ -f "$patch" ] || continue
    echo "[Titans] Applying $(basename "$patch")"
    git apply "$patch"
done

echo "[Titans] Syncing Open Screen dependencies (clang, gn, boringssl, ...)..."
cd "${GCLIENT_ROOT}"
gclient sync --no-history -j"$(nproc)"

cd "${OS_DIR}"
GN_ARGS='is_debug=false is_component_build=false use_sysroot=false have_ffmpeg=true have_libsdl2=true'
TARGETS="cast_receiver"
if [ "$WITH_SENDER" = 1 ]; then
    GN_ARGS="${GN_ARGS} have_libopus=true have_libvpx=true"
    TARGETS="cast_receiver cast_sender"
fi
echo "[Titans] Configuring: ${GN_ARGS}"
buildtools/linux64/gn gen out/Release --args="${GN_ARGS}"
echo "[Titans] Building ${TARGETS}..."
# shellcheck disable=SC2086
"${NINJA}" -C out/Release ${TARGETS}
for target in ${TARGETS}; do
    [ -x "${OUT_DIR}/${target}" ] || { echo "[Titans] ERROR: ${target} was not built" >&2; exit 1; }
done

if ! ldd "${OUT_DIR}/cast_receiver" | grep -q libavcodec; then
    echo "[Titans] WARNING: cast_receiver was built without FFmpeg; it will only log frames." >&2
fi
echo
echo "[Titans] Open Screen build complete: ${OUT_DIR}/cast_receiver"
echo "[Titans] Titans finds it automatically. Next: scripts/build.sh"
