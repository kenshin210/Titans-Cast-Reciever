#!/usr/bin/env bash
# Sets up everything on a new PC in one go: the system packages, Google's Open
# Screen (third_party/) and Titans itself, and then starts the receiver.
# Nothing is asked, except the administrator password when packages are missing.
# It can be run again at any time: finished parts are skipped, and an
# interrupted run carries on where it stopped.
#
# Usage: bash scripts/setup.sh [--no-start] [--autostart]
#   --no-start    only set up, do not start the receiver
#   --autostart   also start the receiver every time you log in to the desktop
#                 (not needed with Titans Shell, which starts it itself)
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
START=1
AUTOSTART=0
for arg in "$@"; do
    case "$arg" in
        --no-start) START=0 ;;
        --autostart) AUTOSTART=1 ;;
        -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
        *) echo "[Titans] Unknown option: $arg" >&2; exit 2 ;;
    esac
done
if [ "$(id -u)" = 0 ]; then
    echo "[Titans] Run this as your normal user, not as root." >&2
    exit 1
fi

if command -v pacman >/dev/null 2>&1; then
    bash "${ROOT_DIR}/scripts/install_arch_dependencies.sh"
else
    echo "[Titans] Not Arch Linux: install the packages in docs/requirements.md yourself."
fi
bash "${ROOT_DIR}/scripts/build.sh"

if [ "$AUTOSTART" = 1 ]; then
    folder="${XDG_CONFIG_HOME:-$HOME/.config}/autostart"
    mkdir -p "$folder"
    # Characters with a meaning in desktop files: \ " ` $ and %.
    quoted="$(printf '%s' "${ROOT_DIR}/scripts/start.sh" | sed -e 's/[\\"`$]/\\\\&/g' -e 's/%/%%/g')"
    cat > "$folder/titans-cast-receiver.desktop" <<ENTRY
[Desktop Entry]
Type=Application
Name=Titans Cast Receiver
Exec=bash "${quoted}"
Icon=video-display
Terminal=false
ENTRY
    echo "[Titans] The receiver starts when you log in."
fi

echo "[Titans] Setup complete."
if [ "$START" = 1 ]; then
    exec bash "${ROOT_DIR}/scripts/start.sh"
fi
