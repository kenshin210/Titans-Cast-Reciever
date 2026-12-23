# Sender compatibility

Senders built on Google's Cast SDK (Chrome, Android) check the receiver's device certificate (the
`urn:x-cast:com.google.cast.tp.deviceauth` challenge). Real Chromecasts carry
a certificate chained to Google's Cast root CA, and Google doesn't issue those
outside its device certification program.

| Sender | Result | Why |
|---|---|---|
| Open Screen `cast_sender` | Works (tested, `scripts/e2e_openscreen.sh`) | Given the developer root with `-d` |
| Chrome / Chromium (tab, desktop) | Expected to work; still needs testing with a real browser | Started with `--cast-developer-certificate-path=<cast-developer-root.crt>`, Chrome trusts receivers chained to that root. This is Open Screen's documented workflow |
| Edge / Brave / other Chromium | Unknown | Brave turns its Media Router off by default. The flag only works if the browser keeps Chrome's Cast code |
| Android Quick Settings Cast / screen mirroring | Not possible | Google Play Services only accepts Google-rooted device certificates, and has no developer-certificate switch |
| Android apps using Google's Cast SDK (YouTube etc.) | Not possible over Cast | Same certificate check |
| YouTube phone app over DIAL (smart-TV mode) | Built; phone test pending | Titans answers SSDP M-SEARCH for `urn:dial-multiscreen-org:service:dial:1` and the DIAL REST API; `POST /apps/YouTube` opens `youtube.com/tv?<launch params>&launch=dial` in a Firefox profile with a TV (Cobalt) user agent. Verified on the PC with a simulated phone |
| Android VLC | Works (tested by the user, video casting) | VLC has its own Cast sender and doesn't check the device certificate; it launches `CC1AD845`, which Titans provides |
| Android Titans Cast app (`android/titans-cast`) | Built; phone test pending | Own Cast sender like VLC's (no certificate check); Share → Titans Cast for links and gallery videos. Protocol classes tested against a real Titans from the PC |
| Firefox (Castbridge, patched) | Screen mirroring: sender verified, full Firefox flow still needs testing | `scripts/setup_firefox_casting.sh` applies `packaging/castbridge/*.patch` so Castbridge passes `-d <developer root>` to its `cast_sender` for receivers whose model starts with "Titans". Stock Castbridge fails with `kCastV2CertNotSignedByTrustedCa` (verified). URL casting uses the Default Media Receiver (`CC1AD845`), which Titans now provides (patch 0002 makes Castbridge's media client trust Titans; built and unit-tested, not yet run against Titans). YouTube casting needs YouTube's own receiver and doesn't work. Window mirroring is Hyprland-only, so on KDE use **Mirror screen** |
| Firefox (fx_cast) | Unlikely | Its site casting launches `CC1AD845`, which Titans now supports, but fx_cast only trusts Google-certified receivers and the project is unmaintained |

Rule (spec section 18): never call a sender "supported" because the receiver
shows up in its list. It counts only after the full checklist in
`TESTING.md` passes on real hardware.
