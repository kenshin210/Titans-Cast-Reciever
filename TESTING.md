# Testing

| Command | What it checks | Needs |
|---|---|---|
| `./scripts/run_tests.sh` | All unit tests (ctest) plus Python syntax checks | a build |
| `./scripts/e2e_openscreen.sh [iface]` | Real cast on this machine: Titans + Open Screen `cast_receiver`, discovered via mDNS, then Open Screen `cast_sender` casts a generated video. Checks session start, decode, render, teardown and clean shutdown | `bootstrap_openscreen.sh --with-sender`, ffmpeg, a LAN interface |
| `scripts/cast_media_sender.py HOST PORT URL` | "Cast this video": launches the Default Media Receiver on a running Titans, loads `URL`, then pauses, sets volume, seeks, checks status, waits for the end and stops the app. Also checks that a `file://` URL is refused. Prints `PASS` | a running Titans with mpv; an http(s) video URL (e.g. `python3 -m http.server`) |
| `./scripts/test_android_app.sh` | Android app's portable parts on the JVM: CastV2 codec, shared-link parsing, the phone file server (full, Range, suffix, 416, bad token) | a JDK |
| YouTube app → Titans (DIAL) | On the phone, YouTube → cast button → Titans Cast; YouTube TV should open full-screen on the PC and pair; stop casting should close it | a phone with YouTube on the same Wi-Fi |
| Android app on a phone | Install `build/android/titans-cast.apk`; share a link and a gallery video to Titans Cast; try pause/seek/volume/stop and the notification | a phone on the same Wi-Fi |
| Manual Chrome test | See below | Chrome or Chromium |

## Unit test suites

- `test_batch1_core`: JSON, logger and redaction, EventBus, state machine, config.
- `test_batch2_platform_discovery`: sockets, interfaces, security policy, CastV2 framing, native-backend pieces, CertManager.
- `test_process_manager`: output capture, restart and backoff budget, SIGTERM→SIGKILL stop, no fd inheritance.
- `test_openscreen_backend`: developer certificate (validity, 0600 key, renewal, corruption), executable lookup, lifecycle and state tracking with a fake `cast_receiver`, crash reporting, idle rotation, config `backend` field.
- `test_media_player`: Cast media protocol (LOAD, PLAY/PAUSE/SEEK/SET_VOLUME/STOP, GET_STATUS, LOAD_FAILED, INVALID_REQUEST, FINISHED/ERROR/CANCELLED/INTERRUPTED), URL filtering, mpv arguments, and the relay socket service (0600 socket, single instance, receiver crash/reconnect) with a fake player.
- `test_discovery_responder`: mDNS packets from the built-in responder (PTR/SRV/TXT/A, legacy unicast, malformed input, goodbye), and the Cast TXT keys.

## Manual Chrome checklist

1. Start the receiver and run `titans-cast-ctl status`. It should show `State: ready` and `Discovery: avahi (advertised)`.
2. Quit Chrome fully, then start it with `titans-cast-ctl chrome`'s command.
3. In Chrome's Cast menu, **Titans Cast** should appear. Cast a tab with a video.
4. Record: the device appears, the session starts (`State: streaming`), video and audio play, A/V sync, latency, stopping from Chrome returns to `ready`, and recasting works.
5. Repeat with **Cast screen** (desktop mirroring).

Android native mirroring can't pass, because it needs a Google-signed device certificate. See `docs/compatibility.md`.
