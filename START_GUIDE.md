# Starting Titans Cast Receiver

## 1. One-time setup

**With Titans Shell** there is nothing to do: it downloads, builds and starts the
receiver by itself.

**Without it**, on Arch Linux, one command does everything on a new PC:

```bash
bash scripts/setup.sh              # add --autostart to start it at every login
```

It installs the missing packages (this is the only time it asks for your
password), turns on avahi-daemon, downloads and builds Google's Open Screen into
`third_party/`, builds Titans and starts it. The first time this takes 5 to 30
minutes and about 7.5 GB. If it is interrupted, run it again: it carries on where
it stopped, and finished parts are skipped.

Double-clicking `Start-Titans-Cast-Receiver.desktop` does the same when something
is missing. The single steps are `scripts/install_arch_dependencies.sh`,
`scripts/bootstrap_openscreen.sh` and `scripts/build.sh` (which runs the second one
when it is needed).

## 2. Start the receiver

Pick one:

- **Tray app:** `python3 src/integration/titans_cast_tray.py`, or double-click
  `Start-Titans-Cast-Receiver.desktop`. It starts the receiver and adds a tray
  icon.
- **Terminal:** `./build/titans-cast-receiver` (uses
  `~/.config/titans-cast-receiver/config.json`, creating it on first run).
- **Installed package:** `systemctl --user enable --now titans-cast-receiver`.

Check it with `python3 src/integration/titans_cast_client.py` (installed as
`titans-cast-ctl`):

```
State:      ready
Discovery:  avahi (advertised)
Cert:       /home/you/.config/titans-cast-receiver/certs/cast-developer-root.crt
Chrome:     google-chrome-stable --cast-developer-certificate-path=/home/you/...
```

## 3. Start Chrome so it trusts the receiver

Chrome only shows receivers signed by Google, or by a developer certificate
it was told to trust at startup. Titans creates that certificate for you.

1. **Quit Chrome completely.** The setting is ignored if any Chrome window
   or background process is still running.
2. Start Chrome using the command from the tray (**Launch Chrome for
   Casting…** or **Copy Chrome Command**), or from `titans-cast-ctl chrome`:
   ```bash
   google-chrome-stable --cast-developer-certificate-path=$HOME/.config/titans-cast-receiver/certs/cast-developer-root.crt
   ```
   Chromium works the same way (`chromium --cast-developer-certificate-path=...`).
   The path must be absolute.
3. In Chrome: **⋮ menu → Cast, save and share → Cast…**, pick
   **Titans Cast**, then choose **Cast tab** or **Cast screen** under
   *Sources*.

The certificate is valid for a year, and Titans renews it 30 days before it
expires. After a renewal, restart Chrome the same way.

## 3b. Casting from Firefox (screen mirroring)

Firefox has no built-in Cast support, so this uses the Castbridge add-on,
patched so it trusts Titans:

```bash
./scripts/setup_firefox_casting.sh   # per-user, no sudo; ~15 min first time
```

Then, in Firefox:
1. **about:addons → ⚙ → Install Add-on From File…** and pick
   `third_party/castbridge-xpi/castbridge_cast-0.4.4.xpi` (Mozilla-signed).
2. Restart Firefox so it picks up the native helper.
3. Click the Castbridge toolbar icon, choose **Titans Cast**, then **Mirror screen**.
4. Choose the screen to share in the KDE dialog that appears.

To cast a video instead, open a page with a video (or a direct `.mp4` / `.m3u8`
link) and use Castbridge's **Cast** button for it, choosing **Titans Cast**.
Titans plays it in an mpv window, and Castbridge's play, pause, seek and
volume controls work.

YouTube casting doesn't work with Titans (it needs YouTube's own receiver app).
Real Chromecasts and Cast TVs keep working normally in Castbridge.

## 3c. Casting from your Android phone

Android's Cast button never lists Titans (it only shows Google-certified
devices). Two apps cast to Titans anyway:

- **VLC**: open a video in VLC and tap its cast icon → **Titans Cast**.
- **Titans Cast app** (this project): build and install it once:

  ```bash
  ./scripts/setup_android_sdk.sh      # once: ~140 MB of Google's SDK tools
  ./scripts/build_android_app.sh      # -> build/android/titans-cast.apk
  ```

  Copy `build/android/titans-cast.apk` to the phone and open it to install
  (allow "Install unknown apps" when asked), or use USB debugging and
  `./scripts/build_android_app.sh --install`.

  Then in Firefox (or any app) use **Share → Titans Cast** on a video link, or
  share a video from your gallery. The first time, pick **Titans Cast** in the
  list; after that sharing casts straight away. Play/pause, seek and volume are
  in the app and its notification.

The phone and the PC must be on the same Wi-Fi/LAN. If the list stays empty,
use **Add a receiver by IP address…** with the PC's address
(`ip -4 addr` on the PC).

## 3d. Casting videos (Default Media Receiver)

Titans answers the Cast "Default Media Receiver" app, the one senders use for
"cast this video". It plays the video with **mpv**:

- Needs `mpv` (`sudo pacman -S mpv`). Without it, Titans logs a warning and
  only mirroring works.
- Only `http://` and `https://` links are played. Local files and other URL
  types sent by a sender are refused.
- `fullscreen`, `display_index`, `audio_device` and `hardware_decode` in the
  config apply to this player. Set `"media_player": false` to turn it off, or
  `"mpv_path"` to use a different mpv.
- Closing the mpv window stops the video and tells the sender.
- `titans-cast-ctl status` shows a `Media:` line with what is playing.

The receiver patch that adds this lives in `packaging/openscreen/` and is
applied by `scripts/bootstrap_openscreen.sh`. Re-run that script once after
updating Titans.

## 3e. YouTube app on your phone (smart-TV mode)

Titans also acts like a smart TV with YouTube on it, using **DIAL**: the
SSDP discovery and "launch app" commands phones send to TVs.

1. Phone and PC on the same Wi-Fi, Titans running (it starts DIAL itself).
2. In the **YouTube** app, tap the cast button. **Titans Cast** appears in the
   list (in the TV section, if the app splits it).
3. Pick it. YouTube's TV interface opens full-screen on the PC in Firefox, and
   the phone becomes the remote: play, queue, seek, volume.

Notes:
- Needs Firefox (`browser_path` in the config). It runs with its own profile
  in `~/.local/share/titans-cast/youtube-tv-profile` that tells YouTube it is
  a TV, so your normal Firefox profile is not touched. Signing in there is
  optional.
- To close it: stop casting on the phone, or press Alt+F4 on the PC.
- Turn it off with `"dial_enabled": false`. It uses UDP 1900 (SSDP) and TCP
  56789 (`dial_port`).
- Only YouTube. Netflix and the others need certified TV apps.
- `titans-cast-ctl status` shows a `YouTube:` line.

## 4. Check it end to end without Chrome

```bash
./scripts/bootstrap_openscreen.sh --with-sender   # also builds cast_sender
./scripts/e2e_openscreen.sh                       # casts a test video to Titans
```

It should finish with `[E2E] PASS`. Set `TITANS_E2E_SHOW=1` to watch the
video window.

## Network and firewall

The sender and this machine must be on the same LAN/subnet. If a firewall is
running, allow:

- UDP 5353 (mDNS discovery)
- TCP 8009 (Cast control, `cast_port` in the config)
- UDP 2344 (the media stream; Open Screen always uses this port)
- UDP 1900 and TCP 56789 (DIAL / YouTube app; `dial_port` in the config)

## If something goes wrong

See [docs/troubleshooting.md](docs/troubleshooting.md). Useful first steps:

- `titans-cast-ctl status`: state, last error, certificate path
- `titans-cast-ctl --json status`: also shows the last 20 lines of `cast_receiver` output
- `avahi-browse -rt _googlecast._tcp`: is the receiver visible on the network?
