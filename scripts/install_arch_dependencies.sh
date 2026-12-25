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

# Only what is missing: other programs may already provide some of these.
missing="$(pacman -T "${packages[@]}" || true)"
# Another sound server that works like PulseAudio is the user's choice.
if [[ -z "$(pacman -T pulse-native-provider || true)" ]]; then
    missing="$(grep -vx 'pipewire-pulse' <<< "$missing" || true)"
fi

# Administrator access: sudo in a terminal or without a password, else a password window.
as_root() {
    if (( EUID == 0 )); then
        "$@"
    elif command -v sudo >/dev/null 2>&1 && { [[ -t 0 ]] || sudo -n -l "$@" >/dev/null 2>&1; }; then
        sudo "$@"
    elif [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]] && command -v pkexec >/dev/null 2>&1; then
        pkexec "$@"
    else
        printf 'Administrator access is needed. Run this script in a terminal.\n' >&2
        return 1
    fi
}

if [[ -n "$missing" ]]; then
    mapfile -t missing_packages <<< "$missing"
    printf 'Installing build and runtime dependencies: %s\n' "${missing_packages[*]}"
    if ! as_root /usr/bin/pacman -S --needed --noconfirm -- "${missing_packages[@]}"; then
        printf '%s\n' 'The packages could not be installed; see the message above.' \
            'If a package was not found or a download failed, the package lists of this PC are out of date.' \
            'Update the system with "sudo pacman -Syu", restart the PC and run this again.' >&2
        exit 1
    fi
else
    printf 'All build and runtime dependencies are installed.\n'
fi

# avahi announces the receiver on the network. Titans has its own replacement,
# so the receiver also works when this does not succeed.
if ! systemctl is-active --quiet avahi-daemon; then
    printf 'Turning on avahi-daemon, which announces the receiver on the network...\n'
    as_root /usr/bin/systemctl enable --now avahi-daemon ||
        printf 'avahi-daemon could not be turned on; Titans announces the receiver itself.\n' >&2
fi

for firewall in ufw firewalld; do
    if systemctl is-active --quiet "$firewall"; then
        printf 'A firewall (%s) is active. If phones do not find the receiver, allow UDP 5353, 1900 and 2344 and TCP 8009 and 56789.\n' "$firewall"
    fi
done
