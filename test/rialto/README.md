# Rialto Simulator

This directory contains a **Rialto server simulator** (`libRialtoClient.so`)
that replaces the real Rialto client library when building AAMP without the
`rialto` option.

## Purpose

The `direct-rialto/` code in AAMP depends on Rialto client symbols at link
time. On platforms where the real Rialto server is not available, this
simulator provides a functional in-process implementation that drives AAMP's
DirectRialto code path through its entire state machine without requiring a
real Rialto server or media decoder.

The simulator implements:
- **`IMediaPipelineFactory`** — creates simulator pipelines
- **`IMediaPipeline`** — accepts load/attachSource/play/stop, fires
  `notifyPlaybackState`, `notifyNeedMediaData`, and `notifyPosition`
  callbacks on the `IMediaPipelineClient`
- **`IControlFactory` / `IControl`** — immediately reports
  `ApplicationState::RUNNING` so `waitForRunning()` succeeds
- **`IClientLogControlFactory`** — no-op log control
- **`MediaSegment::copy()`** variants — non-inline member implementations

## When is it used?

- **`install-aamp.sh`** (without `rialto` option): The simulator is built and
  linked automatically. CMake detects that `libRialtoClient.so` is not
  present in `.libs/lib/` and falls back to building the simulator.

- **`install-aamp.sh rialto`**: The real Rialto libraries are built and
  installed to `.libs/lib/`. CMake finds the real library and uses it
  directly — the simulator is never built.

## Pipeline backends

With `useDirectRialto=true`, each AAMP player picks its backend from its own
`rialtoSimBackend` config through the simulator-only
`rialto_simulator::createMediaPipelineFactory()` (`RialtoSimulatorBackend.h`),
so players in one process can use different backends. When that config is
empty, and for other clients of `IMediaPipelineFactory::createFactory()`, each
pipeline uses the `RIALTO_SIM_BACKEND` environment variable:

| Value | Backend |
|-------|---------|
| unset or `sim` | `SimMediaPipeline`: no decoding, modelled clock (default, used by L2 tests) |
| `gst` | GStreamer reference pipeline from [`rialto-reference/`](../../rialto-reference/README.md): real decoding and rendering |

The `gst` backend is built in when GStreamer is available and the CMake option
`RIALTO_SIM_GST_REFERENCE` is on (the default). Otherwise a request for `gst`
logs a warning and uses `sim`. The rest of this document describes the `sim`
backend.

## Runtime behaviour

When linked against the simulator:

1. `IControl::registerClient()` immediately sets state to `RUNNING`
2. `IMediaPipeline::load()` / `attachSource()` / `allSourcesAttached()`
   succeed and fire `notifyNeedMediaData` for each attached source
3. `play()` fires `notifyPlaybackState(PLAYING)` and starts a position
   reporting thread that advances at wall-clock speed from the first
   known PTS
4. `addSegment()` captures the first segment PTS as the playback base
5. `haveData()` schedules further `notifyNeedMediaData` calls
6. `stop()` fires `notifyPlaybackState(STOPPED)` and stops threads

All actions are logged to stderr with a `[RialtoSim]` prefix so that L2
integration tests can match simulator events.

## L2 test usage

The L2 test `AAMP-RIALTO-10000_Tune` exercises the full DirectRialto code
path using this simulator, verifying state transitions from IDLE through
PLAYING and position reporting.
