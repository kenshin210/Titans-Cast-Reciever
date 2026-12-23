#!/usr/bin/env bash
set -euo pipefail

if [[ "${1:-}" == "--help" || "${1:-}" == "-h" ]]; then
    printf 'Install build and runtime dependencies for Titans Cast Receiver on Arch Linux.\n'
    printf 'Usage: %s\n' "$0"
    exit 0
fi

if [[ ! -f /etc/arch-release ]] || ! command -v pacman >/dev/null 2>&1; then
    printf 'This installer is intended for Arch Linux and requires pacman.\n' >&2
    exit 1
fi

if ! command -v sudo >/dev/null 2>&1; then
    printf 'sudo is required to install system packages.\n' >&2
    exit 1
fi

packages=(
    base-devel
    git
    cmake
    ninja
    pkgconf
    openssl
    ffmpeg
    sdl2
    libpulse
    pipewire-pulse
    avahi
    python
    python-pyqt6
    # plays videos cast to the Default Media Receiver
    mpv
    # cast_sender for scripts/e2e_openscreen.sh
    opus
    libvpx
)

printf 'Installing build and runtime dependencies: %s\n' "${packages[*]}"
sudo pacman -S --needed "${packages[@]}"
if ! systemctl is-active --quiet avahi-daemon; then
    printf '\navahi-daemon is not running; Titans uses it to advertise the receiver.\n'
    printf 'Enable it with: sudo systemctl enable --now avahi-daemon\n'
fi
