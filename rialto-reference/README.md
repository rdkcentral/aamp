# Rialto reference pipeline (GStreamer)

A GStreamer implementation of the Rialto client API
`firebolt::rialto::IMediaPipeline`. It runs in-process, decoding and rendering
with a local GStreamer pipeline, and follows Rialto server behaviour. Any client
written against the Rialto API can then play real audio and video where no
Rialto server exists.

Uses:

- **Direct Rialto on the simulator.** AAMP's `AampRialtoPlayer` plays real A/V
  on macOS or Ubuntu without a Rialto server (see [Selecting the backend](#selecting-the-backend)).
- **A/B testing against real Rialto.** The same client binary runs against real
  Rialto or this simpler reference, which helps separate client bugs from Rialto
  bugs.
- **Other Rialto clients.** The library depends only on the public Rialto
  headers and GStreamer, so other players (for example
  native-media-over-quic-engine) can link it as their pipeline backend. See
  [Using it from another project](#using-it-from-another-project).

## Layout

| Path | Content |
|------|---------|
| `include/rialto-reference/GstReferencePipeline.h` | Public API: `createGstMediaPipeline()`, `createGstMediaPipelineFactory()`, `PipelineOptions`, `IPipelineIntrospection`, `setLogHandler()` |
| `source/GstReferencePipeline.cpp` | The pipeline |
| `source/MediaCaps.cpp` | Rialto MIME type / source / segment to GStreamer caps (one table) |
| `source/Executor.h` | Serial task thread (bus/timers, client callbacks) |
| `source/ReferenceLog.cpp` | `[RialtoRef]` logging (stderr, or the host's handler) |
| `test/` | Headless GoogleTest suite |

The library is static (target `RialtoReferencePipeline`, alias
`rialto-reference::rialto-reference`, file `librialto-reference.a`) and needs
GStreamer 1.18 or later with `gstreamer-app`. As a sub-project, if GStreamer or
the Rialto headers are missing, CMake defines no target; built on its own, that
is an error.

## Pipeline

```
video:    appsrc ! decodebin ! queue ! videoconvert ! videobalance ! <video sink>
audio:    appsrc ! decodebin ! queue ! audioconvert ! audioresample ! volume ! <audio sink>
subtitle: appsrc ! fakesink        (paced and counted for EOS, not rendered)
```

The direct pipeline is the default and preserves the behaviour of
VPAAMP-1754. Hosts that set `PipelineOptions::usePlaybin` get the NMQE/AAMP
shape instead: one `playbin(uri=appsrc://)` per A/V source. In that mode
`useRialtoMseSinks` prefers `rialtomsevideosink` and
`rialtomseaudiosink` when installed. Subtitle still uses the direct
`appsrc ! fakesink` branch.

Rialto server behaviour that is reproduced (`media/server/gstplayer` in the
Rialto repository):

- **Data requests.** appsrc `need-data`/`enough-data` drive `notifyNeedMediaData`
  (24 frames per request). Segments staged by `addSegment()` are pushed when
  `haveData()` completes the request. A request that ends with
  `NO_AVAILABLE_SAMPLES` is re-issued after 50 ms.
- **appsrc limits** are the server's: `max-time` 1 s for audio and video (falling
  back to `max-buffers`, then bytes), and `min-percent` 20.
- **Caps.** Caps come from the server's MIME mapping, segment alignment, stream
  format, codec data, video size, and audio rate and channels. Codec data, size,
  rate and channels carried on segments update the caps.
- **Seek.** `setPosition()` sends `SEEKING`, flushes every source, queues a new
  segment at the position, sends `SEEK_DONE`, then issues fresh data requests.
- **Per-source position and flush.** `setSourcePosition()` queues a segment that
  is pushed ahead of the source's next buffers. `flush()` flushes one source and
  sends `notifySourceFlushed`.
- **Timestamps.** Buffers keep the client's timestamps; segments map them to
  running time, so `getPosition()` is on the client's timeline.
- **States.** `IDLE` follows `allSourcesAttached()`. `PAUSED` is sent on
  reaching PAUSED, except for the re-preroll after a flush. `PLAYING` is sent on
  reaching PLAYING. `END_OF_STREAM` follows pipeline EOS. An error is reported as
  `FAILURE`, unless it is a stream error after every source ended, which is
  reported as EOS.
- **Rate.** `setPlaybackRate()` is applied once PLAYING. The default
  `instant_seek` uses `GST_SEEK_FLAG_INSTANT_RATE_CHANGE`;
  `custom_event` sends Rialto's `custom-instant-rate-change` OOB event, and
  `none` reports unsupported.

Where it intentionally differs from the server:

- A source attached after a pipeline-level `setPosition()` starts at that
  position.
- If no position was ever set, every source is anchored at the first PTS seen,
  unless `RIALTO_REF_STRICT_POSITION=1`.
- The flush on seek also applies while the pipeline is still prerolling.
- `audio/x-ac3` and `audio/x-ac4` are in the MIME table.

## Codecs

The direct pipeline uses `decodebin`, so any codec in the MIME table plays if a
decoder plugin is installed. `videoDecoder` and `audioDecoder` can select an
explicit factory; the known AAC/H.264/H.265 parser is inserted before it.
Playbin chooses decoders from the GStreamer registry.
To add a codec, add a row to `mimeTable()` in `source/MediaCaps.cpp`. Tested so
far: H.264 (avc) and AAC (raw).

## Environment

| Variable | Effect |
|----------|--------|
| `RIALTO_REF_VIDEO_SINK` | Video sink as a gst-launch description, e.g. `fakesink sync=true` for headless runs. Used when `PipelineOptions::videoSink` is empty. Default `autovideosink` |
| `RIALTO_REF_AUDIO_SINK` | Audio sink, likewise (`PipelineOptions::audioSink`). Default `autoaudiosink` |
| `RIALTO_REF_VERBOSE=1` | Log every data request and `haveData()` |
| `RIALTO_REF_STRICT_POSITION=1` | Don't anchor at the first PTS: a source that gets data before any position starts its segment at 0, as on the server, so a missing `setSourcePosition()`/`setPosition()` shows up as a startup delay of the first PTS (logged per source) |

`GST_DEBUG` works as usual.

## Using it from another project

Add the directory and link the alias target, giving the Rialto public headers:

```cmake
set(RIALTO_INCLUDE_DIRS <rialto>/media/public/include)
add_subdirectory(<aamp>/rialto-reference ${CMAKE_BINARY_DIR}/rialto-reference EXCLUDE_FROM_ALL)
target_link_libraries(my_player PRIVATE rialto-reference::rialto-reference)
```

Built on its own (`cmake -S rialto-reference -B build -DRIALTO_INCLUDE_DIRS=...`)
it also installs the library, header and `rialto-reference.pc`
(`RIALTO_REFERENCE_INSTALL`) and builds the tests (`RIALTO_REFERENCE_BUILD_TESTS`;
run with `ctest`).

```cpp
rialto_reference::PipelineOptions options;
options.videoSink = "fakesink sync=true";
options.videoFastPlayback = false;
options.sinkSync = true;
std::shared_ptr<firebolt::rialto::IMediaPipelineFactory> factory =
    rialto_reference::createGstMediaPipelineFactory(options);
```

`PipelineOptions` also maps NMQE's working platform controls without putting
NMQE types in the library:

| Option | Behaviour |
|--------|-----------|
| `usePlaybin`, `useRialtoMseSinks` | A playbin per A/V source and optional Rialto MSE sinks |
| `videoDecoder`, `audioDecoder` | Explicit decoder factories in direct mode |
| `videoConvert`, `videoFastPlayback` | Direct video conversion and the RDK fast-playback caps field |
| `sinkSync`, `sinkProcessingDeadlineMs` | Sink clock and processing-deadline tuning, including auto-sink children created later |
| `appsrcMaxBytes`, `pipelineLatencyMs` | Feed-ahead and overall pipeline latency bounds |
| `stopStepMs`, `decoderSettleMs` | Opt-in platform bring-up diagnostics |
| `rateChange` | `instant_seek`, `custom_event`, or `none` |

A client written against `IMediaPipelineFactory` can use this factory or real
Rialto's (`IMediaPipelineFactory::createFactory()`) without other changes.

Standalone applications can call `ensureGstInitialized()` to adopt or
initialise the process-global GStreamer instance. `runPlatformMain()` additionally
installs the macOS `NSApplication` loop required by desktop video sinks.

Extras that real Rialto does not offer are on `IPipelineIntrospection`, reached
with `dynamic_cast` (null for real Rialto):

| Method | Returns |
|--------|---------|
| `getRenderedTimestamp(sourceId, ns)` | Timestamp of the latest buffer to reach the source's sink input |
| `getQueuedBytes(sourceId, bytes)` | Bytes accepted by `addSegment()` and not yet taken from the appsrc |
| `describe()` | JSON: backend, GStreamer version, and per source the type, MIME type, caps, sink and each base sink's `sync` value |

`setLogHandler()` routes `[RialtoRef]` lines to the host's logger.

### Rialto versions

Rialto adds pure virtual methods to `IMediaPipeline` over time. CMake probes the
headers in `RIALTO_INCLUDE_DIRS` and implements those that are declared:
`setReportDecodeErrors` and `getQueuedFrames` (Rialto v0.24), `getFrameCounters`,
`setMetricSubscription` and `setBatchDecryption` (v1.2). Built and tested against
v0.22.1 (AAMP's pinned version) and Rialto master.

The probe results are written to the generated, installed header
`rialto-reference/Config.h`. Because the pipeline's virtual methods follow the headers
it was built with, `GstReferencePipeline.h` fails to compile (`static_assert`)
when a consumer's Rialto headers declare a different set of these methods.
Build the library and its consumers with the same Rialto headers;
`rialto-reference.pc` points at the directory used for the build
(`RIALTO_REFERENCE_PC_RIALTO_INCLUDEDIR` to override).

## Selecting the backend

In AAMP simulator builds, the Rialto simulator (`test/rialto/`) links this
library and picks a backend for each pipeline it creates:

| Setting | Backend |
|---------|---------|
| `RIALTO_SIM_BACKEND` unset or `sim` | Existing simulator: no decoding, modelled clock (default; L2 tests) |
| `RIALTO_SIM_BACKEND=gst` | This reference pipeline |

With `useDirectRialto=true`, the AAMP config `rialtoSimBackend=gst` sets the
environment variable for you. The real Rialto client ignores it.

The variable is process-wide: AAMP sets it when a player's sink is created,
and the simulator reads it when that player creates its pipeline. Players in
one process with different `rialtoSimBackend` values can therefore pick up
each other's choice. This is accepted for a simulator-only debug setting;
use the same backend for every player in a process.

The CMake option `RIALTO_SIM_GST_REFERENCE` (default `ON`) builds the library
into the simulator.

Example, headless:

```bash
mkdir -p /tmp/cfg && printf 'useDirectRialto=true\nrialtoSimBackend=gst\nprogress=true\n' > /tmp/cfg/aamp.cfg
AAMP_CFG_DIR=/tmp/cfg RIALTO_REF_VIDEO_SINK="fakesink sync=true" RIALTO_REF_AUDIO_SINK="fakesink sync=true" \
    ./build/Debug/aamp-cli <clear H.264/AAC DASH or HLS URL>
```

Drop the two sink variables to get a video window and audio output.

## Not yet supported

- Decryption. Encrypted samples are pushed as-is, with a warning.
- Rendering subtitles and closed captions.
- Negative rates, `switchSource()`, volume ramps, video window placement.
- `notifyBufferUnderflow`, `notifyPlaybackInfo`, metrics (`setMetricSubscription()` is accepted; no metrics are sent).
