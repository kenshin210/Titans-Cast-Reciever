# Titans Cast (Android app)

A small Android sender for Titans Cast Receiver. It finds Titans on your Wi-Fi
and casts videos to it through the Cast "Default Media Receiver" app
(`CC1AD845`), which Titans plays with mpv.

Android's own Cast button only lists Google-certified devices, so it can't
show Titans. Like VLC, this app has its own Cast sender that doesn't require
Google's certificate.

## What it does

- **Share → Titans Cast** from Firefox or any app: a video link plays on the PC.
- **Share a video from your gallery** (or **Pick a video…** in the app): the app
  serves the file to the PC over your Wi-Fi, the way VLC does.
- **Open in app** for video links and files.
- Remote control: play/pause, seek, ±10/30 s, volume (also the phone's volume
  buttons while the app is open), stop. Also in the notification.
- Remembers the last receiver, so sharing casts in one tap.
- **Add a receiver by IP address…** if your network blocks discovery (mDNS).

Direct video links work (`.mp4`, `.webm`, `.mkv`, `.m3u8`, `.mpd`, audio files).
Most web pages (YouTube, Netflix…) don't: they aren't video files.

## Build and install

```bash
scripts/setup_android_sdk.sh          # once: ~140 MB of Google's SDK tools into third_party/
scripts/build_android_app.sh          # -> build/android/titans-cast.apk
scripts/test_android_app.sh           # desktop tests (codec, links, file server)
```

Install on the phone, either way:

- **Copy the file**: send `build/android/titans-cast.apk` to the phone (USB, KDE
  Connect, cloud drive), open it, and allow "Install unknown apps" for the app
  you opened it from when Android asks.
- **USB**: enable *Developer options → USB debugging* on the phone, plug it in,
  then `scripts/build_android_app.sh --install`.

The APK is signed with a key created on the first build in
`third_party/android-keystore/`. Keep that folder: Android only installs
updates signed with the same key.

## Layout

```
AndroidManifest.xml
res/                          icon, theme, strings
src/com/titans/cast/
  MainActivity.java           screen, share handling, remote
  CastService.java            foreground service: session, launch, LOAD, controls
  CastConnection.java         TLS connection to port 8009, heartbeat
  CastMessage.java            CastV2 protobuf codec
  DeviceDiscovery.java        _googlecast._tcp discovery (NsdManager)
  LocalMediaServer.java       HTTP server for phone files (Range support)
  Links.java                  finds the link in shared text
test/                         JVM tests with stub android.* classes
```
