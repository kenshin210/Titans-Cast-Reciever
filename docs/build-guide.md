# Build guide (Arch Linux)

`bash scripts/setup.sh` does all of this in one go. The single steps:

```bash
./scripts/install_arch_dependencies.sh     # packages, see the script for the list
./scripts/bootstrap_openscreen.sh          # Open Screen cast_receiver into third_party/
./scripts/build.sh [Release|Debug]         # Titans into build/
./scripts/run_tests.sh
```

- OpenSSL is required. FFmpeg, SDL2 and PulseAudio are optional for Titans itself; they only affect the `native` backend. The Open Screen build needs FFmpeg and SDL2 to play anything.
- `bootstrap_openscreen.sh` pins the tested Open Screen commit. Use `--update` to try the latest, and `--with-sender` to also build `cast_sender` for `scripts/e2e_openscreen.sh`.
- To use an Open Screen build somewhere else: `cmake -DTITANS_OPENSCREEN_RECEIVER=/path/to/cast_receiver`, or set `openscreen_receiver_path` in the config.
