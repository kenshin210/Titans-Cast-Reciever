#!/usr/bin/env bash
# Starts the receiver with its tray icon. Parts that are missing on this PC are
# installed and built first, so this also works on a new PC.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
    # The tray icon needs PyQt6. The packages for building are needed when something is not built.
    if ! python3 -c 'import PyQt6.QtWidgets' 2>/dev/null ||
        [ ! -x "${ROOT_DIR}/build/titans-cast-receiver" ] ||
        [ ! -x "${ROOT_DIR}/third_party/openscreen-src/openscreen/out/Release/cast_receiver" ]; then
        ! command -v pacman >/dev/null 2>&1 || bash "${ROOT_DIR}/scripts/install_arch_dependencies.sh"
    fi
    cd "${ROOT_DIR}"
    # The tray builds what is missing and shows the progress.
    exec python3 "${ROOT_DIR}/src/integration/titans_cast_tray.py"
fi

# No desktop: run the receiver in this terminal.
if [ ! -x "${ROOT_DIR}/build/titans-cast-receiver" ] ||
    [ ! -x "${ROOT_DIR}/third_party/openscreen-src/openscreen/out/Release/cast_receiver" ]; then
    bash "${ROOT_DIR}/scripts/setup.sh" --no-start
fi
exec "${ROOT_DIR}/build/titans-cast-receiver"
