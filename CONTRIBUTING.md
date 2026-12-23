# Contributing to Titans Cast Receiver

## Coding Standards
- Target C++20 (`-std=c++20 -Wall -Wextra`).
- Keep modules focused on single responsibilities with explicit interfaces.
- Do not block the event loop or PyQt6 UI thread with network or media decode work.
- Validate all external network, Cast protocol, and IPC inputs before acting on them.
- Never log private keys, authentication blobs, or stream encryption keys.

## Testing Expectations
- Add unit tests under `tests/` for every new state transition, parser, policy rule, or IPC command.
- Run `./scripts/run_tests.sh` before submitting changes.
- Do not claim native Android screen-mirroring compatibility for a device model until verified on physical hardware.
