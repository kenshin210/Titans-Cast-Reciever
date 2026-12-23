# Titans Cast Receiver: handoff

**State as of 2026-12-16 (v0.2.0).** Previous handoff notes (Batch 1–5 plan, escape-corruption fixes) are in git history (`git show caa8831:HANDOFF.md`).

## 1. Where things stand

Titans is now a supervisor and integration layer around Google's **Open Screen** `cast_receiver`. Open Screen does all the actual casting. Titans does the following:

- builds it (`scripts/bootstrap_openscreen.sh`, pinned to Open Screen `3075f6686e3f`);
- runs it as a supervised child process, with restart and backoff;
- creates and renews the Cast **developer root certificate** Chrome must be told to trust;
- advertises the receiver over **mDNS** (via avahi, or a built-in responder). Open Screen's own mDNS is a stub at this revision;
- exposes status and control over the Unix-socket JSON IPC, `titans-cast-ctl`, and the PyQt6 tray;
- runs its own **Default Media Receiver** (`CC1AD845`, "cast this video"). An Open Screen patch (`packaging/openscreen/0001-…`) registers the app and relays its media messages over `$TITANS_MEDIA_SOCKET`. Titans answers them (`CastMediaSession`) and plays the video with mpv over mpv's JSON IPC (`MpvPlayer`);
- ships a `systemd --user` unit and an Arch `PKGBUILD`.

### Verified on the dev machine (Arch, OpenSSL 4.1, FFmpeg libavcodec 63, SDL 2.32)

- Unit tests: `scripts/run_tests.sh` runs 6 suites, all passing. Timing-sensitive suites were rerun 12–30 times with no flakes.
- End-to-end: `scripts/e2e_openscreen.sh` passed 4 consecutive runs. In each run:
  1. Titans starts `cast_receiver` on the LAN interface.
  2. `avahi-browse` resolves the advertisement.
  3. Open Screen's `cast_sender` connects via TLS and its developer-certificate chain is accepted.
  4. The session is negotiated and VP8 + Opus are decoded and rendered (SDL offscreen driver).
  5. Titans' IPC status goes `ready → streaming → ready`.
  6. Shutdown leaves no child processes.
- Default Media Receiver end-to-end, against a real patched `cast_receiver` and mpv, using `scripts/cast_media_sender.py`. Verified: LAUNCH; `file://` refused; LOAD; PAUSE; SET_VOLUME; SEEK + resume; GET_STATUS position; FINISHED at the end; app STOP leaves no mpv. Also: killing mpv mid-video sends CANCELLED, and the next LOAD restarts mpv.
- The built-in mDNS responder resolves fully in `avahi-browse` (`TITANS_MDNS_BACKEND=builtin`).
- `makepkg` builds a package. The installed layout finds `/usr/lib/titans-cast-receiver/cast_receiver` relative to the binary.
- Tray: tested offscreen against a live receiver (status labels, Chrome command, stop/start via IPC).

### Not verified

- **Real Chrome casting.** Chrome isn't installed on the dev machine. This is the main remaining test (`TESTING.md` → manual Chrome checklist). Open Screen documents `--cast-developer-certificate-path` as the way to cast from stock Chrome to its receiver.
- Long-running stability (the 48 h idle rotation has unit tests with short timers, not a real 48 h run).
- Audio output on real speakers (e2e uses SDL's dummy audio driver).
- **Titans Cast Android app on a real phone.** Its Cast classes were run on the PC against a real Titans (launch, LOAD, status, FINISHED, stop), and its file server was tested with curl and mpv (Range/seek). The UI, discovery (NsdManager), share intents, foreground service and notification haven't run on a device; no emulator is set up.
- Castbridge "cast this video" to Titans (patch 0002 builds, and Castbridge's unit tests pass; it was not run against Titans because Castbridge always connects to port 8009 and the user's own receiver was using it).

### Impossible by design

- **YouTube app over DIAL from a real phone.** `test_dial` covers the protocol, and a simulated phone on the LAN did multicast discovery, launch (YouTube TV loaded with the launch parameters), status and stop against an isolated Titans. Whether the real YouTube app lists Titans and pairs (YouTube's lounge pairing via `pairingCode`) has not been tried. If it lists Titans but doesn't pair, look at what it POSTs (debug logging) and at the TV page's `dial_data`.
- **Android native mirroring and Android apps.** They require a device certificate chained to Google's Cast root, which Google issues only to certified hardware. No code change fixes this.

## 2. Key decisions and why

| Decision | Reason |
|---|---|
| Use Open Screen instead of finishing the hand-written stack | The native stack (`src/cast/CastServer`, `src/streaming`, `src/media`) was a facade. It didn't answer device-auth, its ANSWER didn't follow the Cast Streaming spec (no ports/SSRCs/keys), RTP payloads went to the decoder still encrypted with no Cast RTP framing, and there was no RTCP. Open Screen is Chrome's own implementation, so finishing ours would mean re-implementing it. The user chose this option. |
| Titans makes the root cert, not `cast_receiver -g` | Open Screen's `-g` root expires after **3 days**, which would mean restarting Chrome with a new cert every 3 days. Ours lasts 1 year with the same extensions (CA:TRUE critical, digitalSignature + keyCertSign) and is renewed 30 days before expiry. |
| Restart the idle receiver every 48 h | Open Screen derives intermediate/device/TLS certs at launch, each valid 3 days from that moment. |
| `cast_receiver -x` plus Titans-side mDNS | `discovery/dnssd/impl/service_dispatcher.cc` at the pinned revision returns `kNotImplemented`, which kills the receiver (`OnFatalError` → `OSP_LOG_FATAL`). |
| avahi-publish first, built-in second | Coexists with the system mDNS stack, handles name conflicts and IPv6. The built-in responder covers systems without avahi. |
| TXT keys `id ve ca st fn md` with `ve=2 ca=5` | Identical to Open Screen's `ReceiverInfoToDnsSdInstance`, which is what Chrome works with. |
| `device_id` = FNV-1a of `/etc/machine-id` | Stable across restarts, so senders keep recognising the device, without broadcasting the machine id. |

## 3. Bugs found and fixed this session

- OpenSSL 4: `X509_get_subject_name` now returns const, so the build failed (`CertManager.cpp`).
- Built-in mDNS responder: bound to the unicast IP, so it never received multicast queries. It also answered only service-type queries, set the cache-flush bit on the shared PTR, and replied unicast. Rewritten.
- Children forked during an IPC request inherited the accepted client socket, so `titans-cast-ctl start` hung until timeout. Fixed with `accept4(SOCK_CLOEXEC)`, and `ProcessManager` now closes all fds in the child (with a regression test).
- Private keys were written before `chmod 0600`. They're now created 0600.
- `device_id` was random every start; `logging_level`/`log_json` were never applied.
- `bootstrap_openscreen.sh`: depot_tools' `ninja` wrapper shadowed the system ninja and exited 0 without building. The script now pins the system ninja and checks its outputs.

## 4. Configuration (`~/.config/titans-cast-receiver/config.json`)

New keys: `backend` (`"openscreen"` default, or `"native"`) and `openscreen_receiver_path` (empty means search: `$TITANS_OPENSCREEN_RECEIVER`, `/usr/lib/titans-cast-receiver/`, next to the binary, `third_party/…/out/Release/`, `PATH`).

`media_player` (default `true`) and `mpv_path` (default `"mpv"`) control the Default Media Receiver. `fullscreen`, `display_index`, `audio_device` and `hardware_decode` apply only to that player (mpv).

Under the Open Screen backend these keys have **no effect on mirroring**: `fullscreen`, `display_index`, `audio_device`, `max_resolution`, `max_frame_rate`, `hardware_decode`, `streaming_udp_port` (Open Screen always uses UDP 2344), `lan_only`, `max_connections`. Titans logs this at startup.

Environment variables: `TITANS_MDNS_BACKEND=avahi|builtin`, `TITANS_OPENSCREEN_RECEIVER=/path`.

## 5. Suggested next steps

1. **Chrome test on real hardware**: install `google-chrome` or `chromium`, then follow `TESTING.md`. Record the results in `docs/compatibility.md`.
2. **Fullscreen / display choice**: Open Screen's player creates a plain `SDL_WINDOW_RESIZABLE` window (`streaming_playback_controller.cc:44`). Options: a small patch applied by the bootstrap script, or rely on the window manager. Wire the existing `fullscreen` / `display_index` config through once it's possible.
3. **Firewall helper**: optionally detect firewalld/ufw and offer to open UDP 5353, TCP `cast_port`, UDP 2344 for the LAN zone.
4. **Decide the native backend's future**: delete it, or keep it as a learning base. It currently adds about 1,600 lines that can't work with real senders.
5. **Soak test**: leave a receiver running for more than 48 h and confirm the rotation, then cast again.
6. Firefox: Castbridge is set up (`scripts/setup_firefox_casting.sh`, patch in `packaging/castbridge/`). Verified so far:
   - its `cast_sender` streams to Titans with the patch, and is rejected without it;
   - its daemon lists Titans with model `Titans Cast Receiver`, which is what the patch keys on;
   - Castbridge's own unit tests pass (28).

   Still to do: the full click-through in Firefox (add-on → Mirror screen → KDE portal dialog). Upstream the patch, perhaps as a generic "developer certificate" option.

## 6. Repo map (new or changed this session)

```
src/platform/process/ProcessManager.*          child supervision
src/cast/OpenScreenReceiver.*                   Open Screen backend
src/cast/authentication/DeveloperRootCertificate.*
src/discovery/CastAdvertiser.*                  avahi / built-in selection
src/discovery/DiscoveryService.*                built-in responder (rewritten)
src/core/ReceiverController.*, src/main.cpp     backend switch, default user config
src/integration/titans_cast_client.py           titans-cast-ctl
src/integration/titans_cast_tray.py             Chrome actions, state labels
scripts/bootstrap_openscreen.sh                 pinned, root-free Open Screen build
scripts/e2e_openscreen.sh                       end-to-end test
packaging/arch/PKGBUILD                         Arch package
src/media/CastMediaSession.*, MpvPlayer.*, MediaPlayerService.*   Default Media Receiver
packaging/openscreen/                           Open Screen patch (media relay app)
packaging/castbridge/                           Castbridge patches (mirroring 0001, media 0002)
scripts/cast_media_sender.py                    test sender for "cast this video"
android/titans-cast/                            Android sender app (Share → Titans Cast)
scripts/setup_android_sdk.sh, build_android_app.sh, test_android_app.sh
tests/unit/test_process_manager.cpp, test_openscreen_backend.cpp, test_discovery_responder.cpp, test_media_player.cpp
third_party/                                    (git-ignored) depot_tools + Open Screen checkout and build
```
