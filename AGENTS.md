# AAMP agent notes

Coding rules, testing rules and architecture notes live in
`.github/copilot-instructions.md` and `.github/instructions/`. Read the
relevant files there before changing code or tests; this file only adds
build and run notes.

## Build (macOS)
- aamp-cli and libaamp: `cd build && xcodebuild -scheme aamp-cli build`
  (output in `build/Debug/`).
- L1 unit tests: follow `.github/instructions/l1-build-run.instructions.md`.
  It also lists macOS-specific build failures and their fixes.

## Scripted aamp-cli runs
- Use a scratch config directory: `AAMP_CFG_DIR=/path` makes aamp-cli read
  `aamp.cfg` and `aampcli.csv` from it instead of `$HOME`.
- aamp-cli reads commands from stdin when it is not a TTY, for example:
  `(sleep 2; echo <url>; sleep 10; echo ff4; sleep 5; echo exit) | AAMP_CFG_DIR=... build/Debug/aamp-cli`
