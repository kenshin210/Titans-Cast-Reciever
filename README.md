# Titans Cast Receiver

A Google Cast receiver for Linux desktops. Cast a Chrome tab or your whole
desktop from Chrome to this machine and it plays in a window with sound. You
can also "cast this video": Titans runs its own version of the Cast **Default
Media Receiver** (app `CC1AD845`) and plays the video with mpv.

Titans is the Linux-side service around Google's open-source
[Open Screen](https://chromium.googlesource.com/openscreen) receiver: it builds
and supervises Open Screen's `cast_receiver`, manages the certificate Chrome
needs to trust it, advertises it on the network over mDNS, and gives you a
system-tray app, a `titans-cast-ctl` command and a JSON IPC socket for
integration with Titans Launcher.

## What works, and what doesn't

| Sender | Status |
|---|---|
| Open Screen `cast_sender` (local test) | **Works**: verified end-to-end by `scripts/e2e_openscreen.sh` (discovery, TLS, session, VP8/Opus decode, playback, teardown) |
| Chrome / Chromium tab and desktop casting | **Expected to work** when Chrome is started with `--cast-developer-certificate-path` (Open Screen's documented workflow). Not yet tested on this machine: no Chrome installed |
| Android phone: **Titans Cast app** (`android/titans-cast`) | **Built; phone test pending.** Share a link or gallery video → Titans Cast plays it on the PC, with a remote. Its Cast code was tested on the PC against a real Titans (launch, load, status, end, stop) and its file server against mpv; it hasn't run on a phone yet. See [android/titans-cast/README.md](android/titans-cast/README.md) |
| Android phone: VLC | **Works** (tested by the user): VLC's cast button lists Titans and plays videos with the Default Media Receiver |
| Android native screen mirroring | **Not possible.** Android only casts to receivers whose certificate chains to Google's Cast root. Google only gives that to certified devices |
| "Cast this video" (Default Media Receiver, `CC1AD845`) | **Works**: verified with a real CastV2 sender (`scripts/cast_media_sender.py`): load, pause, seek, volume, end-of-video and stop. Played by mpv. Works from any sender that trusts Titans: Chrome started with the developer certificate, or patched Castbridge in Firefox |
| YouTube phone app (DIAL, "smart TV" mode) | **Built; phone test pending.** Titans answers SSDP discovery and DIAL launch commands like a smart TV. When the YouTube app casts to it, Titans opens YouTube's TV interface full-screen in Firefox and the phone pairs to it. Tested on the PC with a simulated phone (multicast discovery, launch, YouTube TV page loading with the launch parameters, stop); not yet tried from the real YouTube app |
| Netflix, Disney+ and other apps | **Not supported.** Over Cast they need Google-certified receivers; over DIAL they need certified TV apps |
| Firefox (screen mirroring) | **Set up, final test pending**: via the Castbridge add-on, patched to trust Titans (`scripts/setup_firefox_casting.sh`). Its sender was verified streaming to Titans; the full Firefox click-through hasn't been done yet |

Chrome only lists receivers it trusts, and it only trusts Titans when it is
started with Titans' developer certificate (see
[START_GUIDE.md](START_GUIDE.md)). A plain Chrome window will not show Titans.

## Quick start (Arch Linux)

```bash
bash scripts/setup.sh       # everything: packages, Open Screen, Titans; then starts the receiver
bash scripts/run_tests.sh   # unit tests (only for development)
```

Setup asks nothing except the administrator password when packages are missing.
The first time it takes 5 to 30 minutes and about 7.5 GB. With
[Titans Shell](https://github.com/kenshin210/Titans_Shell) you don't need it: the
shell sets the receiver up by itself.

Then follow [START_GUIDE.md](START_GUIDE.md) to start Chrome so it trusts the
receiver, and cast.

Or build an Arch package: `cd packaging/arch && makepkg -si`, then
`systemctl --user enable --now titans-cast-receiver`.

## Layout

| Path | What |
|---|---|
| `src/cast/OpenScreenReceiver.*` | Runs Open Screen's `cast_receiver`, tracks its state, rotates it before its certificates expire |
| `src/cast/authentication/DeveloperRootCertificate.*` | Long-lived Cast developer root certificate for Chrome |
| `src/discovery/CastAdvertiser.*`, `DiscoveryService.*` | mDNS advertising via avahi-daemon, with a built-in responder fallback |
| `src/platform/process/ProcessManager.*` | Child-process supervisor (restart/backoff, clean shutdown) |
| `src/core/ReceiverController.*`, `src/main.cpp` | Daemon: chooses the backend, IPC, config |
| `src/integration/` | IPC server, `titans-cast-ctl`, PyQt6 tray |
| `src/cast/`, `src/streaming/`, `src/media/` (rest) | `native` backend: Titans' own experimental Cast stack. **Can't complete a session with a real sender.** Kept for development |
| `scripts/` | Bootstrap, build, test, end-to-end test |
| `packaging/arch/PKGBUILD`, `config/systemd/` | Packaging and the `systemd --user` unit |

More: [docs/architecture.md](docs/architecture.md),
[docs/compatibility.md](docs/compatibility.md),
[docs/troubleshooting.md](docs/troubleshooting.md),
[docs/security.md](docs/security.md), [HANDOFF.md](HANDOFF.md).
