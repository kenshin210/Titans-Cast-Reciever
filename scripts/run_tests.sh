#!/usr/bin/env bash
# Unit tests (ctest) plus Python syntax checks. For the full end-to-end cast
# test against Open Screen's sender, run scripts/e2e_openscreen.sh.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ ! -d "${ROOT_DIR}/build" ]; then
    bash "${ROOT_DIR}/scripts/build.sh" Debug --no-openscreen
else
    cmake --build "${ROOT_DIR}/build" -j"$(nproc)"
fi

ctest --test-dir "${ROOT_DIR}/build" --output-on-failure
for script in titans_cast_client.py titans_cast_tray.py; do
    python3 -m py_compile "${ROOT_DIR}/src/integration/${script}"
done
echo "[Titans] All unit tests passed."
