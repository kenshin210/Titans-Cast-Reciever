# Troubleshooting

Start with `titans-cast-ctl status` (or **Show Status** in the tray). It shows the state, the last error and the certificate path. `titans-cast-ctl --json status` also shows the last 20 lines of `cast_receiver` output.

**`Open Screen cast_receiver not found`**: the third-party part was not built on this PC. Run `bash scripts/setup.sh`, or set `openscreen_receiver_path` in the config, or the `TITANS_OPENSCREEN_RECEIVER` environment variable.

**`No usable network interface`**: set `network_interface` in `~/.config/titans-cast-receiver/config.json` to the LAN interface shown by `ip -br addr`, for example `enp5s0` or `wlan0`.

**State `failed` with `Invalid interface ... specified`**: the interface name is wrong or has gone away (VPN or Wi-Fi changes). Fix `network_interface` and restart.

**Titans doesn't appear in Chrome's Cast menu**:
1. Was Chrome started with `--cast-developer-certificate-path=<absolute path>` while *no other Chrome process* was running? Check `chrome://version` for the flag under *Command Line*.
2. `avahi-browse -rt _googlecast._tcp` should list `Titans Cast`. If not, check that `avahi-daemon` is running, then check the firewall (UDP 5353).
3. Same subnet? Guest Wi-Fi and "AP isolation" block mDNS and casting.

**It shows up but casting fails or stops right away**: allow TCP 8009 and UDP 2344 through the firewall. After a certificate renewal (the log says *Cast developer root certificate was renewed*), restart Chrome with the flag.

**No video window when started from systemd**: the user service needs the desktop session's environment. Run `systemctl --user import-environment DISPLAY WAYLAND_DISPLAY XDG_RUNTIME_DIR`, then restart the service. Most desktops do this automatically.

**No audio**: check `pactl info`. SDL plays through PipeWire/PulseAudio. The `audio_device` setting does not apply to the Open Screen backend.

**Force a discovery method**: set `TITANS_MDNS_BACKEND=builtin` or `TITANS_MDNS_BACKEND=avahi` in the environment.
