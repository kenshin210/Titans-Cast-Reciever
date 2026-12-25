#!/usr/bin/env bash
# Fetches and builds Google's Open Screen cast_receiver (the default Titans
# receiver backend) into third_party/. No root needed: depot_tools and the
# Chromium clang/gn toolchain are downloaded into third_party/ too.
#
# Nobody has to watch it: it asks nothing, tries again when a download breaks
# off, repairs a copy that was left half finished, and ends at once when the
# receiver is already built and still works.
#
# Usage: scripts/bootstrap_openscreen.sh [--with-sender] [--update] [--force]
#   --with-sender  also build cast_sender (needs libopus + libvpx), used by
#                  scripts/e2e_openscreen.sh
#   --update       build the latest Open Screen instead of the pinned commit
#   --force        build again even when nothing changed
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
FORCE=0
for arg in "$@"; do
    case "$arg" in
        --with-sender) WITH_SENDER=1 ;;
        --update) UPDATE=1 ;;
        --force) FORCE=1 ;;
        -h|--help) sed -n '2,18p' "$0"; exit 0 ;;
        *) echo "[Titans] Unknown option: $arg" >&2; exit 2 ;;
    esac
done

TARGETS="cast_receiver"
[ "$WITH_SENDER" = 0 ] || TARGETS="cast_receiver cast_sender"

# What the finished programs were built from: the revision and our patches.
wanted_version() {
    printf '%s\n' "${OPENSCREEN_REVISION}"
    { cat "${PATCH_DIR}"/*.patch 2>/dev/null || true; } | sha256sum
}
VERSION_FILE="${OUT_DIR}/titans-built-version"

# A system update can replace a library (FFmpeg, SDL) the program was built with.
libraries_missing() {
    LC_ALL=C ldd "${OUT_DIR}/$1" 2>/dev/null | grep -q '=> not found'
}

already_built() {
    local target
    [ "$(cat "${VERSION_FILE}" 2>/dev/null)" = "$(wanted_version)" ] || return 1
    for target in ${TARGETS}; do
        [ -x "${OUT_DIR}/${target}" ] || return 1
        ! libraries_missing "${target}" || return 1
    done
}
# Only one at a time, for example when the tray and Titans Shell start together.
mkdir -p "${TP_DIR}"
exec 9>"${TP_DIR}/.titans-build-lock"
if ! flock -n 9; then
    echo "[Titans] Another build is running; waiting for it..."
    flock 9
fi
if [ "$FORCE" = 0 ] && [ "$UPDATE" = 0 ] && already_built; then
    echo "[Titans] Open Screen is already built: ${OUT_DIR}/cast_receiver"
    exit 0
fi

# Run a download, and try again when the connection breaks off.
retry() {
    local attempt
    for attempt in 1 2 3; do
        if "$@"; then
            return 0
        fi
        [ "$attempt" = 3 ] || { echo "[Titans] That did not work; trying again in $((attempt * 10)) seconds..." >&2
                                sleep $((attempt * 10)); }
    done
    return 1
}

# Clone into a temporary name first, so an interrupted clone never looks complete.
fetch_repository() {
    local url="$1" folder="$2"
    shift 2
    if git -C "${folder}" rev-parse --verify --quiet 'HEAD^{commit}' >/dev/null 2>&1 &&
        [ "$(git -C "${folder}" rev-parse --show-toplevel)" = "$(realpath "${folder}")" ]; then
        return 0
    fi
    clone_once() {
        rm -rf "${folder}.partial"
        git clone "$@" "${url}" "${folder}.partial"
    }
    retry clone_once "$@"
    rm -rf "${folder}"
    mv "${folder}.partial" "${folder}"
}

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

export DEPOT_TOOLS_UPDATE=0 DEPOT_TOOLS_METRICS=0
echo "[Titans] Fetching depot_tools..."
fetch_repository https://chromium.googlesource.com/chromium/tools/depot_tools.git "${DEPOT_TOOLS}" --depth 1
export PATH="${DEPOT_TOOLS}:${PATH}"

mkdir -p "${GCLIENT_ROOT}"
cd "${GCLIENT_ROOT}"
if [ ! -f .gclient ]; then
    gclient config --unmanaged https://chromium.googlesource.com/openscreen
fi
echo "[Titans] Fetching Open Screen..."
fetch_repository https://chromium.googlesource.com/openscreen "${OS_DIR}"
# Left behind when the PC was switched off during a download. Nothing else uses this folder.
find "${GCLIENT_ROOT}" -name '*.lock' -path '*/.git/*' -type f -delete

cd "${OS_DIR}"
# Take our patches off before switching revisions; re-applied below.
for patch in $(ls -r "${PATCH_DIR}"/*.patch 2>/dev/null); do
    if git apply --reverse --check "$patch" 2>/dev/null; then
        git apply --reverse "$patch"
    fi
done
if [ "$UPDATE" = 1 ]; then
    retry git fetch origin main
    git checkout --force --detach FETCH_HEAD
else
    if ! git cat-file -e "${OPENSCREEN_REVISION}^{commit}" 2>/dev/null; then
        retry git fetch origin "${OPENSCREEN_REVISION}" || git fetch --unshallow origin || git fetch origin
    fi
    # --force: an older version of our patches must not get in the way.
    git checkout --force --detach "${OPENSCREEN_REVISION}"
fi
echo "[Titans] Open Screen at $(git rev-parse --short HEAD)"
for patch in "${PATCH_DIR}"/*.patch; do
    [ -f "$patch" ] || continue
    echo "[Titans] Applying $(basename "$patch")"
    git apply "$patch"
done

echo "[Titans] Syncing Open Screen dependencies (clang, gn, boringssl, ...)..."
cd "${GCLIENT_ROOT}"
if ! retry gclient sync --no-history -j"$(nproc)"; then
    echo "[Titans] Repairing the downloaded dependencies..."
    gclient sync --no-history --force --reset -j"$(nproc)"
fi

cd "${OS_DIR}"
GN_ARGS='is_debug=false is_component_build=false use_sysroot=false have_ffmpeg=true have_libsdl2=true'
if [ "$WITH_SENDER" = 1 ]; then
    GN_ARGS="${GN_ARGS} have_libopus=true have_libvpx=true"
fi
# The build tools do not notice replaced system libraries by themselves.
if [ -x "${OUT_DIR}/cast_receiver" ] && libraries_missing cast_receiver; then
    echo "[Titans] System libraries changed; building again from the start."
    rm -rf "${OUT_DIR}"
fi
rm -f "${VERSION_FILE}"
echo "[Titans] Configuring: ${GN_ARGS}"
buildtools/linux64/gn gen out/Release --args="${GN_ARGS}"
# A compiler process can need 1.5 GB of memory: use fewer at once on small PCs.
JOBS="$(nproc)"
MEMORY_GB="$(awk '/^MemTotal:/ {print int($2 / 1048576)}' /proc/meminfo)"
MEMORY_JOBS=$(( MEMORY_GB * 2 / 3 ))
[ "$MEMORY_JOBS" -ge 1 ] || MEMORY_JOBS=1
[ "$JOBS" -le "$MEMORY_JOBS" ] || JOBS="$MEMORY_JOBS"
echo "[Titans] Building ${TARGETS} (${JOBS} at once)..."
# shellcheck disable=SC2086
"${NINJA}" -C out/Release -j"${JOBS}" ${TARGETS}
for target in ${TARGETS}; do
    [ -x "${OUT_DIR}/${target}" ] || { echo "[Titans] ERROR: ${target} was not built" >&2; exit 1; }
done
[ "$UPDATE" = 1 ] || wanted_version > "${VERSION_FILE}"

if ! ldd "${OUT_DIR}/cast_receiver" | grep -q libavcodec; then
    echo "[Titans] WARNING: cast_receiver was built without FFmpeg; it will only log frames." >&2
fi
echo
echo "[Titans] Open Screen build complete: ${OUT_DIR}/cast_receiver"
echo "[Titans] Titans finds it automatically. Next: scripts/build.sh"
