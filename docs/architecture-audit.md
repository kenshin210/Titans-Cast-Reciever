# Architecture Audit, Dependency Map & Phased Implementation Plan

Prepared in accordance with **Section 10 (AI Coding Agent Instructions)** of the Titans Cast Receiver Development Specification.

## 1. Open Screen Reuse vs. Host Implementation Audit

| Subsystem | Supplied by Open Screen (`openscreen::cast`) | Host Implementation Required (`titans-cast-receiver`) | Rationale |
|---|---|---|---|
| **Core Lifecycle & Config** | `openscreen::TaskRunner` interface only | `StateMachine`, `ConfigManager`, `EventBus`, `Logger`, `Metrics`, `ReceiverController` | Application orchestration, schema migration, and IPC state telemetry are host-specific. |
| **Platform Abstraction** | Basic POSIX socket/clock wrappers inside Open Screen | `NetworkInterfaceProvider`, `SocketProvider`, `ThreadPool`, `MonotonicClock`, `DisplayManager`, `AudioOutput` | Arch Linux Wayland/X11 display management and PipeWire/PulseAudio routing are outside Open Screen's scope. |
| **Discovery (mDNS/DNS-SD)** | `osp::ServicePublisher` & Cast TXT record encoding | `DiscoveryService` adapter + Netlink interface-change monitor + standalone mDNS fallback | Must respond to dynamic Arch Linux link/IP changes and configurable friendly names. |
| **CastV2 Protocol & TLS** | `CastSocket`, `VirtualConnectionRouter`, protobuf framing | `CastServer` adapter, `CertManager`, `DeviceAuthHandler`, `SecurityPolicy` | Open Screen does not ship Google-signed device certs or host LAN/session-takeover policies. |
| **Receiver Applications** | `ReceiverSession` (Cast Streaming negotiation) | `ApplicationRegistry`, `SessionManager`, `MirroringApplication` (`0F5096E8`/`674A0243`), `MediaReceiverApplication` | Must isolate mirroring vs. ordinary media casting and bind sessions to the host state machine. |
| **Cast Streaming** | `Receiver`, RTP/RTCP reassembly, AES-128-CTR decryption | Encoded-frame bridge to host decoders + fallback `RtpReceiver` & `AvSyncClock` for unit/protocol testing | Reuses Open Screen streaming engine when `TITANS_USE_OPENSCREEN=ON` while keeping deterministic tests runnable offline. |
| **Media Pipeline** | None (delivers encoded frames only) | FFmpeg `VideoDecoder` (VA-API/software), `AudioDecoder`, `VideoRenderer` (SDL2), `AudioOutput` (PipeWire/PulseAudio), `MediaPipeline` | Full native Linux A/V decode, sync, and rendering pipeline. |
| **Titans Integration & Packaging** | None | Unix domain socket JSON `IpcServer` (`0600`), `ProcessManager`, PyQt6 client, `systemd --user` unit, Arch `PKGBUILD` | Decouples daemon from Titans Launcher PyQt6 main thread. |

## 2. Arch Linux Dependency Map

| Dependency | Arch Package | Purpose | Compile-Time Status |
|---|---|---|---|
| C++20 Toolchain | `gcc` / `clang`, `cmake`, `ninja`, `pkgconf` | Build system & C++20 compiler | Required |
| Open Screen | Upstream GN checkout (`scripts/bootstrap_openscreen.sh`) | CastV2 / Cast Streaming / mDNS library | Optional toggle (`TITANS_USE_OPENSCREEN`) |
| OpenSSL 3 | `openssl` | TLS server, X.509 certificate provisioning, AES-128-CTR | Required for full builds |
| FFmpeg | `ffmpeg` (`libavcodec`, `libswscale`, `libswresample`) | H.264/VP8/VP9 video & Opus/AAC audio decode | Required for full builds |
| SDL2 | `sdl2` | Wayland/X11 native window, fullscreen & scaling | Required for full builds |
| PipeWire / PulseAudio | `libpulse` + `pipewire-pulse` | System audio output without hardcoded ALSA devices | Required for full builds |
| PyQt6 | `python-pyqt6` | Titans Launcher IPC client UI widget | Optional (UI host only) |
| JSON Parser | Internal `titans::util::Json` (`src/utilities/Json.*`) | RFC-8259 JSON parsing/serialization for config & IPC | Zero external dependency |

## 3. Compatibility Risk Register (Native Android Screen Mirroring)

1. **HIGH — Device Attestation (`urn:x-cast:com.google.cast.tp.deviceauth`):** Stock Android Google Play Services verifies that the receiver's authentication response chains to Google's Cast Root CA. Open Screen provides the message schema and verifier logic, not Google's private signing keys. Verification on physical Android hardware is mandatory before claiming device compatibility.
2. **MEDIUM — Mirroring App ID & Offer Dialects:** Android devices initiate mirroring using App ID `0F5096E8` (and occasionally `674A0243`), sending Cast Streaming `OFFER` payloads over `urn:x-cast:com.google.cast.webrtc` with H.264/VP8 + Opus/AAC and AES-128-CTR keys.
3. **MEDIUM — Wayland & Systemd User Session Environment:** Running `titans-cast-receiver` as a `systemd --user` service requires importing `WAYLAND_DISPLAY`/`DISPLAY` and `XDG_RUNTIME_DIR` so SDL2 can open a fullscreen surface on the active compositor.
4. **LOW — Multicast & Firewall Rules:** Arch hosts running `ufw`/`nftables` must permit UDP 5353 (mDNS), TCP 8009 (CastV2 TLS), and the configured Cast Streaming UDP port.

## 4. Self-Contained Batch Implementation Plan

- **Batch 1 (Complete):** Architecture Audit, RFC-8259 JSON utility, Structured Logger, Typed EventBus, 11-State Deterministic StateMachine, Schema-Validated ConfigManager, Performance Metrics, and Unit Test Suite.
- **Batch 2 (Next):** Linux Platform Abstraction Layer (`NetworkInterfaceProvider`, `SocketProvider`, `ThreadPool`, `MonotonicClock`), `SecurityPolicy`, `CertManager`, and `_googlecast._tcp` `DiscoveryService`.
- **Batch 3:** CastV2 Wire Codec (`CastMessage`), TLS/TCP `CastServer`, `DeviceAuthHandler`, `ApplicationRegistry`, `SessionManager`, `MirroringApplication`, and `MediaReceiverApplication`.
- **Batch 4:** Cast Streaming `RtpReceiver`, AES-128-CTR decryptor, `AvSyncClock`, `StreamingSession`, FFmpeg `VideoDecoder`/`AudioDecoder`, SDL2 `VideoRenderer`/`DisplayManager`, PipeWire `AudioOutput`, and `MediaPipeline`.
- **Batch 5:** `ReceiverController`, Unix Socket JSON `IpcServer`, `ProcessManager`, `main.cpp`, PyQt6 `titans_cast_client.py`, `systemd` unit, Arch `PKGBUILD`, and end-to-end integration tests.
