# AAMP agent notes

Coding rules, testing rules and architecture notes live in
`.github/copilot-instructions.md` and `.github/instructions/`. Read the
relevant files there before changing code or tests; this file only adds
build and run notes.

## Build (macOS)
- aamp-cli and libaamp: `cd build && xcodebuild -scheme aamp-cli build`
  (output in `build/Debug/`).
- L1 unit tests: follow `.github/skills/aamp-l1-testing/build-run.md`.
  It also lists macOS-specific build failures and their fixes.
- Xcode re-runs CMake (ZERO_CHECK) when CMake files change; export the same
  `PKG_CONFIG_PATH` that `scripts/install_aampcli.sh` uses before
  `xcodebuild`, or the reconfigure fails on `pkg_check_modules`.

## mp4demux library
- `mp4demux/` builds the `mp4demux` static library (`MP4Demux.cpp`,
  `MP4Demux.h`, `Mp4DemuxTypes.h`, `Mp4DemuxLog.h`), linked into libaamp and
  also used by native-media-over-quic-engine. It must depend only on the C++
  standard library: no AAMP, middleware-player-interface or GStreamer headers.
  `AampMp4Demuxer.*` in the same directory is AAMP glue, not library code;
  conversions to AAMP/middleware types live in `AampDemuxDataTypes.h`.
- Standalone build: `cmake -S mp4demux -B build-mp4demux && cmake --build build-mp4demux`.
- Fuzzing (needs Homebrew llvm): `cmake -S mp4demux -B build-fuzz -DMP4DEMUX_BUILD_FUZZ=ON
  -DCMAKE_CXX_COMPILER=$(brew --prefix llvm)/bin/clang++ && cmake --build build-fuzz`,
  then `build-fuzz/fuzz/mp4demux_fuzz -max_total_time=60 CORPUS_DIR`.

## Scripted aamp-cli runs
- Use a scratch config directory: `AAMP_CFG_DIR=/path` makes aamp-cli read
  `aamp.cfg` and `aampcli.csv` from it instead of `$HOME`.
- aamp-cli reads commands from stdin when it is not a TTY, for example:
  `(sleep 2; echo '<url>'; sleep 10; echo ff4; sleep 5; echo exit) | AAMP_CFG_DIR=... build/Debug/aamp-cli`
