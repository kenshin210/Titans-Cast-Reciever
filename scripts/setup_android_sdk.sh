#!/usr/bin/env bash
# Downloads the minimal Android SDK pieces needed to build the Titans Cast
# phone app (android/), straight from Google's SDK repository, pinned by
# version and SHA-1 (Section 19: pin versions). ~140 MB, per-user, no sudo:
#   third_party/android-sdk/build-tools/36.1.0   aapt2, d8, zipalign, apksigner
#   third_party/android-sdk/platforms/android-36 android.jar
#   third_party/android-sdk/platform-tools       adb (install over USB)
# These are covered by the Android Software Development Kit License
# Agreement: https://developer.android.com/studio/terms
# Needs: curl, unzip, sha1sum, a JDK 17+ (sudo pacman -S jdk-openjdk).
#
# Usage: scripts/setup_android_sdk.sh
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SDK="${ROOT_DIR}/third_party/android-sdk"
BASE="https://dl.google.com/android/repository"

# dir | archive | sha1 (from repository2-3.xml)
PACKAGES=(
    "build-tools/36.1.0|build-tools_r36.1_linux.zip|936a0d6bd5ae3e2118a7567dddbc95ff67ed46e9"
    "platforms/android-36|platform-36_r02.zip|2c1a80dd4d9f7d0e6dd336ec603d9b5c55a6f576"
    "platform-tools|platform-tools_r37.0.3-linux.zip|e1579b288a7ae4e9bc28dedec6a154d78b3c04ed"
)

for tool in curl unzip sha1sum javac; do
    command -v "$tool" >/dev/null || { echo "[Titans] '$tool' is required" >&2; exit 1; }
done

mkdir -p "${SDK}/.downloads"
for entry in "${PACKAGES[@]}"; do
    IFS='|' read -r dir archive sha1 <<<"$entry"
    if [ -f "${SDK}/${dir}/.titans-${sha1}" ]; then
        echo "[Titans] ${dir}: present"
        continue
    fi
    zip="${SDK}/.downloads/${archive}"
    if [ ! -f "$zip" ] || ! echo "${sha1}  ${zip}" | sha1sum -c --quiet - 2>/dev/null; then
        echo "[Titans] Downloading ${archive}..."
        curl -fL --progress-bar -o "$zip" "${BASE}/${archive}"
    fi
    echo "${sha1}  ${zip}" | sha1sum -c --quiet - || { echo "[Titans] checksum mismatch: ${archive}" >&2; exit 1; }
    tmp="$(mktemp -d "${SDK}/.unpack.XXXXXX")"
    unzip -q "$zip" -d "$tmp"
    # Each archive holds a single top-level folder.
    top="$(find "$tmp" -mindepth 1 -maxdepth 1 -type d | head -n1)"
    rm -rf "${SDK:?}/${dir}"
    mkdir -p "$(dirname "${SDK}/${dir}")"
    mv "$top" "${SDK}/${dir}"
    rm -rf "$tmp"
    touch "${SDK}/${dir}/.titans-${sha1}"
    echo "[Titans] ${dir}: installed"
done
rm -rf "${SDK}/.downloads"
echo "[Titans] Android SDK ready in ${SDK}"
