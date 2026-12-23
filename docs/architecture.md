# Architecture

```
 Chrome ──mDNS──▶ avahi-daemon ◀── avahi-publish ◀──┐
   │                                                │ supervised
   └──TLS :8009 / RTP :2344──▶ cast_receiver ◀──────┤ (ProcessManager)
                              (Open Screen)          │
                                                     │
 titans-cast-tray / titans-cast-ctl ──Unix socket──▶ titans-cast-receiver
                                   (JSON, 0600)       (ReceiverController)
```

`titans-cast-receiver` is the daemon. With `backend: "openscreen"` (the default):

1. **ReceiverController** (`src/core/`) picks the network interface and finds the `cast_receiver` binary. It starts the parts below and answers IPC `status` / `start` / `stop`.
2. **DeveloperRootCertificateManager** (`src/cast/authentication/`) makes sure a Cast developer root CA plus RSA key exists in `cert_dir`. It is valid for 1 year and renewed when less than 30 days remain. The key is created 0600.
3. **OpenScreenReceiver** (`src/cast/`) runs `cast_receiver -d <root> -p <key> -f <name> -r <port> -x <iface>` under **ProcessManager**:
   - it reads the child's output for state (`ready` / `streaming`) and errors;
   - it restarts the child with backoff if it crashes;
   - after 48 h it restarts the child once idle, because the device certificates Open Screen derives at launch expire after 3 days.
4. **CastAdvertiser** (`src/discovery/`) advertises `_googlecast._tcp` with the TXT keys Open Screen uses (`id ve ca st fn md`). It does this via `avahi-publish`, or via the built-in **DiscoveryService** responder when avahi isn't available. Open Screen's own mDNS is disabled (`-x`): at the pinned revision it's a stub that fails with `NotImplemented`.

Open Screen does the Cast work itself: TLS, device auth, mirroring and remoting session negotiation, RTP/RTCP, decryption, FFmpeg decoding and SDL2 playback.

`backend: "native"` instead runs Titans' own Cast stack (`src/cast/CastServer`, `src/streaming/`, `src/media/`). It is incomplete. It doesn't answer device-auth challenges, its OFFER/ANSWER doesn't follow the Cast Streaming spec, and it doesn't decrypt or parse Cast RTP framing before decoding. It is kept only as a development base.
