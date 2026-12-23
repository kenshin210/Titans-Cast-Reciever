#!/usr/bin/env bash
# Runs the Titans Cast app's desktop tests (CastV2 codec, link parsing, local
# media server) on the JVM, using stub android.* classes. No phone needed.
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP="${ROOT_DIR}/android/titans-cast"
OUT="${ROOT_DIR}/build/android-tests"
rm -rf "${OUT}" && mkdir -p "${OUT}"
javac -encoding UTF-8 -Xlint:all,-options -Werror -d "${OUT}" \
    "${APP}"/src/com/titans/cast/{CastMessage,CastConnection,Links,LocalMediaServer}.java \
    $(find "${APP}/test" -name '*.java')
java -cp "${OUT}" com.titans.cast.DesktopTests
