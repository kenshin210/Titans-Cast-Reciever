#!/usr/bin/env bash
# Sets up Firefox -> Titans casting with Castbridge (github.com/gianlucamazza/cast,
# BSD-3-Clause): a Firefox add-on plus a native daemon built on Open Screen.
#
# Stock Castbridge only trusts Google-certified receivers. This applies the
# patches in packaging/castbridge/ so that, for Titans receivers only, both its
# screen-mirroring sender (0001) and its "cast this video" client (0002) trust
# Titans' developer certificate.
#
# Everything is per-user (no sudo):
#   third_party/castbridge/            Castbridge source (pinned) + patch
#   third_party/castbridge-openscreen/ its Open Screen fork build (~3 GB)
#   ~/.local/bin/castbridge-nm-host    wrapper Firefox launches
#   ~/.mozilla/native-messaging-hosts/it.gianlucamazza.castbridge.json
# Then install the signed add-on it downloads (printed at the end).
#
# Usage: scripts/setup_firefox_casting.sh
set -euo pipefail

CASTBRIDGE_COMMIT="27f8c1f0e6e29d6f8d6eed279a0fa57374efda14" # after v0.4.4
XPI_VERSION="0.4.4"
XPI_URL="https://github.com/gianlucamazza/cast/releases/download/v${XPI_VERSION}/castbridge_cast-${XPI_VERSION}.xpi"

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TP="${ROOT_DIR}/third_party"
SRC="${TP}/castbridge"
PATCH_DIR="${ROOT_DIR}/packaging/castbridge"
export OPENSCREEN_DIR="${TP}/castbridge-openscreen/openscreen"
export DEPOT_TOOLS="${TP}/depot_tools"

for tool in git python3 curl unzip; do
    command -v "$tool" >/dev/null || { echo "[Titans] '$tool' is required" >&2; exit 1; }
done
for lib in libavcodec opus vpx sdl2 libva libpipewire-0.3; do
    pkg-config --exists "$lib" || {
        echo "[Titans] missing $lib. On Arch: sudo pacman -S --needed ffmpeg opus libvpx sdl2 libva pipewire" >&2
        exit 1
    }
done

mkdir -p "${TP}"
if [ ! -d "${DEPOT_TOOLS}" ]; then
    git clone --depth 1 https://chromium.googlesource.com/chromium/tools/depot_tools.git "${DEPOT_TOOLS}"
fi
if [ ! -d "${SRC}/.git" ]; then
    git clone https://github.com/gianlucamazza/cast.git "${SRC}"
fi
if ! git -C "${SRC}" diff --quiet; then
    git -C "${SRC}" checkout -- .   # reset so the patch applies cleanly
fi
git -C "${SRC}" fetch -q origin
git -C "${SRC}" checkout -q --detach "${CASTBRIDGE_COMMIT}"
for patch in "${PATCH_DIR}"/*.patch; do
    git -C "${SRC}" apply "${patch}"
done
echo "[Titans] Castbridge $(git -C "${SRC}" rev-parse --short HEAD) + Titans developer-cert patches"

bash "${SRC}/native/integration/setup-openscreen.sh" --from-upstream
bash "${SRC}/native/integration/build.sh"
NINJA="${OPENSCREEN_DIR}/third_party/ninja/ninja"
[ -x "${NINJA}" ] || NINJA="$(command -v ninja)"
"${NINJA}" -C "${OPENSCREEN_DIR}/out/Default" cast_sender
[ -x "${OPENSCREEN_DIR}/out/Default/cast_sender" ] || { echo "[Titans] cast_sender not built" >&2; exit 1; }

CASTBRIDGE_BIN="${OPENSCREEN_DIR}/out/Default/castbridge" bash "${SRC}/install/install-host.sh"

XPI_DIR="${TP}/castbridge-xpi"
XPI="${XPI_DIR}/castbridge_cast-${XPI_VERSION}.xpi"
mkdir -p "${XPI_DIR}"
[ -f "${XPI}" ] || curl -fsSL -o "${XPI}" "${XPI_URL}"
unzip -l "${XPI}" | grep -q "META-INF/mozilla.rsa" || { echo "[Titans] ${XPI} is not Mozilla-signed" >&2; exit 1; }

echo
echo "[Titans] Native side installed. Last step, in Firefox:"
echo "  open about:addons -> gear icon -> Install Add-on From File... -> ${XPI}"
echo "Then start Titans, click the Castbridge toolbar icon, pick Titans Cast, Mirror screen."
