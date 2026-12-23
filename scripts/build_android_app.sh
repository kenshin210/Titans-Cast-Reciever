#!/usr/bin/env bash
# Builds the Titans Cast phone app (android/titans-cast) into
# build/android/titans-cast.apk with the SDK's own tools (aapt2, javac, d8,
# zipalign, apksigner); no Gradle. Run scripts/setup_android_sdk.sh first.
#
# The APK is signed with a key made on first build and kept in
# third_party/android-keystore/ (git-ignored). Keep it: Android only accepts
# updates signed with the same key.
#
# Usage: scripts/build_android_app.sh [--install]   (--install: adb install -r)
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SDK="${ROOT_DIR}/third_party/android-sdk"
BT="${SDK}/build-tools/36.1.0"
ANDROID_JAR="${SDK}/platforms/android-36/android.jar"
APP="${ROOT_DIR}/android/titans-cast"
OUT="${ROOT_DIR}/build/android"
KEYSTORE_DIR="${ROOT_DIR}/third_party/android-keystore"
KEYSTORE="${KEYSTORE_DIR}/titans-cast.jks"
VERSION_NAME="0.3.0"
VERSION_CODE="3"
MIN_SDK=26
TARGET_SDK=36

INSTALL=0
for arg in "$@"; do
    case "$arg" in
        --install) INSTALL=1 ;;
        -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
        *) echo "[Titans] Unknown option: $arg" >&2; exit 2 ;;
    esac
done

[ -x "${BT}/aapt2" ] && [ -f "${ANDROID_JAR}" ] || {
    echo "[Titans] Android SDK missing: run scripts/setup_android_sdk.sh" >&2; exit 1; }
for tool in javac keytool python3; do
    command -v "$tool" >/dev/null || { echo "[Titans] '$tool' is required" >&2; exit 1; }
done

rm -rf "${OUT}"
mkdir -p "${OUT}/gen" "${OUT}/classes" "${OUT}/dex"

echo "[Titans] Compiling resources..."
"${BT}/aapt2" compile --dir "${APP}/res" -o "${OUT}/res.zip"
"${BT}/aapt2" link -I "${ANDROID_JAR}" \
    --manifest "${APP}/AndroidManifest.xml" \
    --min-sdk-version "${MIN_SDK}" --target-sdk-version "${TARGET_SDK}" \
    --version-code "${VERSION_CODE}" --version-name "${VERSION_NAME}" \
    --java "${OUT}/gen" -o "${OUT}/unsigned.apk" "${OUT}/res.zip"

echo "[Titans] Compiling Java..."
find "${APP}/src" "${OUT}/gen" -name '*.java' > "${OUT}/sources.txt"
javac -encoding UTF-8 --release 11 -Xlint:all,-options,-deprecation -Werror \
    -classpath "${ANDROID_JAR}" -d "${OUT}/classes" @"${OUT}/sources.txt"

echo "[Titans] Dexing..."
# shellcheck disable=SC2046
"${BT}/d8" --release --min-api "${MIN_SDK}" --lib "${ANDROID_JAR}" \
    --output "${OUT}/dex" $(find "${OUT}/classes" -name '*.class')
python3 -I -c 'import sys, zipfile
with zipfile.ZipFile(sys.argv[1], "a", zipfile.ZIP_DEFLATED) as z:
    z.write(sys.argv[2], "classes.dex")' "${OUT}/unsigned.apk" "${OUT}/dex/classes.dex"

echo "[Titans] Aligning and signing..."
"${BT}/zipalign" -f -p 4 "${OUT}/unsigned.apk" "${OUT}/aligned.apk"
if [ ! -f "${KEYSTORE}" ]; then
    mkdir -p "${KEYSTORE_DIR}"
    chmod 700 "${KEYSTORE_DIR}"
    head -c 24 /dev/urandom | base64 | tr -d '/+=' > "${KEYSTORE_DIR}/password"
    chmod 600 "${KEYSTORE_DIR}/password"
    keytool -genkeypair -keystore "${KEYSTORE}" -storetype PKCS12 \
        -storepass:file "${KEYSTORE_DIR}/password" \
        -alias titans-cast -keyalg RSA -keysize 3072 -validity 10000 \
        -dname "CN=Titans Cast" >/dev/null 2>&1
    chmod 600 "${KEYSTORE}"
    echo "[Titans] Created signing key ${KEYSTORE} (keep it to install updates)"
fi
"${BT}/apksigner" sign --ks "${KEYSTORE}" --ks-pass "file:${KEYSTORE_DIR}/password" \
    --ks-key-alias titans-cast --out "${OUT}/titans-cast.apk" "${OUT}/aligned.apk"
"${BT}/apksigner" verify "${OUT}/titans-cast.apk"
rm -f "${OUT}/unsigned.apk" "${OUT}/aligned.apk" "${OUT}/titans-cast.apk.idsig"
echo "[Titans] Built ${OUT}/titans-cast.apk ($(du -h "${OUT}/titans-cast.apk" | cut -f1))"

if [ "$INSTALL" = 1 ]; then
    "${SDK}/platform-tools/adb" install -r "${OUT}/titans-cast.apk"
fi
