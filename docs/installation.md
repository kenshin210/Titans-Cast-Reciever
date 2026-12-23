# Installation

## Arch package (recommended)

```bash
cd packaging/arch
makepkg -si          # builds Open Screen too; needs network the first time
systemctl --user enable --now titans-cast-receiver
```

This installs:
- `/usr/bin/titans-cast-receiver`, `titans-cast-ctl`, `titans-cast-tray`
- `/usr/lib/titans-cast-receiver/cast_receiver`
- the user unit `titans-cast-receiver.service`
- the desktop entry

The first run creates `~/.config/titans-cast-receiver/config.json`.

## From the source tree

`sudo cmake --install build --prefix /usr` installs the same files, provided
`scripts/bootstrap_openscreen.sh` ran before `cmake` was configured.

## Tray at login

```bash
mkdir -p ~/.config/autostart
cp /usr/share/applications/titans-cast-tray.desktop ~/.config/autostart/
```
GNOME needs a tray extension (for example *AppIndicator and KStatusNotifierItem Support*).
