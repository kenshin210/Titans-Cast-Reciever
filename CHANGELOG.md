# Changelog

All notable changes to **Titans Cast Receiver** will be documented in this file.

## [Unreleased]
### Added
- **Setup without any steps by hand:** `scripts/setup.sh` installs the packages, builds Open Screen and Titans, and starts the receiver. `Start-Titans-Cast-Receiver.desktop` (through the new `scripts/start.sh`) and `scripts/build.sh` fetch and build the third-party part when it is missing, instead of only saying so.
- `scripts/bootstrap_openscreen.sh` tries broken-off downloads again, repairs half-finished ones, uses fewer compiler processes on PCs with little memory, builds again when a system update replaced FFmpeg or SDL, and ends at once when nothing has to be done (`--force` builds anyway).
- Firefox screen mirroring via a patched Castbridge (`scripts/setup_firefox_casting.sh`, `packaging/castbridge/`).
- Default Media Receiver (`CC1AD845`, "cast this video"). A small Open Screen patch (`packaging/openscreen/`, applied by `bootstrap_openscreen.sh`) relays the media namespace to Titans over a Unix socket, and Titans plays the video with mpv (`src/media/CastMediaSession`, `MpvPlayer`, `MediaPlayerService`). Only http(s) URLs are accepted. New config keys: `media_player`, `mpv_path`. `fullscreen`, `display_index`, `audio_device` and `hardware_decode` now apply to cast videos.
- Castbridge patch 0002: its "cast this video" client trusts Titans too.
- `scripts/cast_media_sender.py`: a test sender for the media receiver.
- **Titans Cast Android app** (`android/titans-cast`): Share → Titans Cast for links and gallery videos, with a remote and notification controls. It has its own Cast sender (like VLC), since Android's Cast button only lists Google-certified devices. Built without Gradle by `scripts/build_android_app.sh`, after `scripts/setup_android_sdk.sh` fetches a pinned minimal SDK. Desktop tests in `scripts/test_android_app.sh`.
- `titans-cast-ctl status` and the tray show what is playing.
- **DIAL server (smart-TV mode)** (`src/discovery/DialServer`, `src/media/YouTubeTvApp`): SSDP discovery and the DIAL 2.1 launch API, so the YouTube phone app can cast to Titans. A launch opens YouTube's TV interface full-screen in a dedicated Firefox profile that identifies as a TV. Requests from web pages need an allow-listed `Origin`, `dial_data` is accepted only from this machine, and SSDP replies only go to the local subnet. New config keys: `dial_enabled`, `dial_port`, `browser_path`. Tests in `tests/unit/test_dial.cpp`.
### Fixed
- The first run wrote the socket and certificate paths of the current user and session into the config. They are now looked up at every start, so a config also works for another user or on another PC; such paths in existing configs are replaced.
- A source folder that was moved or renamed after building finds its Open Screen receiver.
### Changed
- `scripts/install_arch_dependencies.sh` installs only what is missing, without questions, keeps an existing PulseAudio, and turns on avahi-daemon.
- The idle certificate rotation no longer restarts `cast_receiver` while a video is playing.

## [0.2.0] - 2026-12-16
### Added
- **Open Screen backend (default):** Titans runs Google's Open Screen `cast_receiver` as a supervised child process. Verified end-to-end with Open Screen's `cast_sender`: discovery, TLS/device auth, session, VP8/Opus decode, SDL playback, teardown.
- `ProcessManager`: child-process supervision with output capture, restart backoff with a budget, SIGTERM→SIGKILL stop, `PR_SET_PDEATHSIG`, and no fd inheritance.
- Cast developer root certificate (1-year validity, auto-renewed) for Chrome's `--cast-developer-certificate-path`. Idle receiver restart every 48 h, because derived device certificates expire after 3 days.
- `CastAdvertiser`: `_googlecast._tcp` advertising via avahi-daemon, with the built-in responder as fallback (`TITANS_MDNS_BACKEND` overrides).
- `titans-cast-ctl` command (`status` / `start` / `stop` / `chrome`). Tray actions: **Launch Chrome for Casting…** and **Copy Chrome Command**, plus state labels.
- `scripts/e2e_openscreen.sh` end-to-end test, Arch `PKGBUILD`, a pinned and root-free `scripts/bootstrap_openscreen.sh`.
- Config keys `backend` (`openscreen` | `native`) and `openscreen_receiver_path`. With no `--config`, the receiver uses (and creates) `~/.config/titans-cast-receiver/config.json`.
- Unit tests for the process manager, the Open Screen backend and the mDNS responder.

### Fixed
- Build failure with OpenSSL 4 (`X509_get_subject_name` now returns const).
- The built-in mDNS responder never received queries: it bound to a unicast address. It also answered only service-type queries, used the cache-flush bit on PTR records, and sent unicast replies.
- An IPC `start` hung the client: forked children inherited the client socket.
- Private keys were briefly world-readable before `chmod`. They're now created 0600.
- `device_id` was random on every start when left empty. It's now derived from a hash of `/etc/machine-id`.
- `logging_level` / `log_json` from the config weren't applied.

### Changed
- The Titans Cast stack is now the experimental `native` backend. It can't complete a session with real senders (see `docs/architecture.md`).
- The systemd user unit is tied to `graphical-session.target`, and stops child processes with it.

## [0.1.0] - 2026-12-07
### Added
- Initial architecture and C++20 implementation for Arch Linux Google Cast screen-mirroring receiver.
- Core lifecycle controller, 11-state deterministic `StateMachine`, typed `EventBus`, structured `Logger`, and schema-validated `ConfigManager` with migration support.
- Platform abstraction layer: POSIX network interface discovery, monotonic clock, worker `TaskRunner`, SDL2/Wayland/X11 display/video rendering, and PipeWire/PulseAudio audio output.
- Network discovery service supporting `_googlecast._tcp` mDNS/DNS-SD advertisement (with Open Screen publisher bridge and native multicast fallback).
- CastV2 TLS/TCP server, protobuf wire parser/serializer, virtual connection router, certificate provisioning (`CertManager`), and pluggable device authentication handler.
- Application registry, session manager, `MirroringApplication` (Cast Streaming OFFER/ANSWER negotiation), and `MediaReceiverApplication`.
- Cast Streaming RTP/RTCP receiver with AES-128-CTR decryption, frame reassembly, and A/V sync clock.
- FFmpeg-backed `VideoDecoder` (with VA-API/NVDEC fallback), `AudioDecoder`, and `MediaPipeline` controller.
- Unix domain socket JSON IPC server (`0600` permissions), process manager, and non-blocking PyQt6 Titans Launcher client (`titans_cast_client.py`).
- Systemd user unit, desktop entry, Arch Linux `PKGBUILD`, Open Screen GN bootstrap script, and automated unit/protocol/streaming/security/IPC tests.

## [0.1.x] - pre-release work
### Added
- Repaired Batch 1 JSON, logger, config, and unit-test escape corruption.
- Wired all Batch 2 platform modules into CMake.
- Added LAN security policy primitives, certificate provisioning, and discovery service scaffolding.
- Added Batch 2 platform/discovery unit coverage.
- Added CastV2 frame codec, TLS server, virtual connections, application registry, session manager, device-auth namespace handling, mirroring/media application adapters, RTP receiver, and runnable receiver daemon.
- Added Unix socket JSON IPC and a Python status client.
- Added AES-128-CTR streaming decryption, frame reassembly, FFmpeg H264/VP8/VP9 video decode, Opus/AAC audio decode, SDL2 rendering, PulseAudio output, A/V synchronization primitives, and media pipeline integration.
- Added launch/running-application status responses, sender session stop handling, media namespace status, mirroring OFFER/ANSWER handling, and RTP marker-based frame boundaries.
- Added a PyQt6 system-tray launcher, desktop application entry, and optional login autostart instructions.
- Added a tray action that stops the receiver and exits the tray app cleanly.
