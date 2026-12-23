# Development roadmap

| Phase | Status |
|---|---|
| Open Screen build and toolchain | Done: `scripts/bootstrap_openscreen.sh` (pinned revision) |
| mDNS/DNS-SD discovery | Done: avahi plus built-in fallback; verified with `avahi-browse` |
| TLS, device auth, receiver status | Done (Open Screen) with the developer certificate |
| Mirroring launch, OFFER/ANSWER | Done (Open Screen); verified with `cast_sender` |
| RTP/RTCP, decryption, decode, playback | Done (Open Screen, FFmpeg + SDL2); verified with `cast_sender` |
| Titans Launcher IPC, tray, process manager | Done |
| Arch PKGBUILD, systemd unit | Done |
| **Chrome tab/desktop casting on real hardware** | **Next**: needs Chrome installed; see `TESTING.md` |
| Fullscreen / display selection for the Open Screen window | Not started: Open Screen's SDL player has no option for this; would need a patch or a wrapper |
| Android native mirroring | Blocked: needs a Google-certified device certificate |
| Long-running soak and memory checks | Not started |
