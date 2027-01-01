/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2026 RDK Management
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/**
 * @file GstReferencePipeline.h
 * @brief GStreamer reference implementation of firebolt::rialto::IMediaPipeline.
 *
 * An in-process implementation of the Rialto media pipeline API that decodes
 * and renders with a local GStreamer pipeline instead of talking to a Rialto
 * server. It follows Rialto server semantics (need-data handshake, flushing
 * seek with SEEKING/SEEK_DONE, per-source segments, EOS accounting) so that a
 * Rialto client such as AAMP's Direct Rialto player, or any other consumer
 * written against the Rialto API, can play real A/V where no Rialto server
 * exists, and so that it can be A/B tested against real Rialto.
 *
 * Only the public Rialto client headers are needed; no Rialto library is
 * linked.
 */

#ifndef RIALTO_REFERENCE_GST_REFERENCE_PIPELINE_H
#define RIALTO_REFERENCE_GST_REFERENCE_PIPELINE_H

#include "IMediaPipeline.h"
#include "rialto-reference/Config.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>

namespace rialto_reference
{

namespace detail
{
#define RIALTO_REF_DECLARES(Trait, method)                                                                              \
	template <typename T, typename = void> struct Trait : std::false_type                                              \
	{                                                                                                                  \
	};                                                                                                                 \
	template <typename T> struct Trait<T, std::void_t<decltype(&T::method)>> : std::true_type                          \
	{                                                                                                                  \
	};
RIALTO_REF_DECLARES(DeclaresReportDecodeErrors, setReportDecodeErrors)
RIALTO_REF_DECLARES(DeclaresQueuedFrames, getQueuedFrames)
RIALTO_REF_DECLARES(DeclaresFrameCounters, getFrameCounters)
RIALTO_REF_DECLARES(DeclaresMetricSubscription, setMetricSubscription)
RIALTO_REF_DECLARES(DeclaresBatchDecryption, setBatchDecryption)
#undef RIALTO_REF_DECLARES

using Pipeline = firebolt::rialto::IMediaPipeline;
static_assert(DeclaresReportDecodeErrors<Pipeline>::value == bool(RIALTO_REF_HAS_REPORT_DECODE_ERRORS),
              "rialto-reference: Rialto header mismatch (setReportDecodeErrors); rebuild with these headers");
static_assert(DeclaresQueuedFrames<Pipeline>::value == bool(RIALTO_REF_HAS_QUEUED_FRAMES),
              "rialto-reference: Rialto header mismatch (getQueuedFrames); rebuild with these headers");
static_assert(DeclaresFrameCounters<Pipeline>::value == bool(RIALTO_REF_HAS_FRAME_COUNTERS),
              "rialto-reference: Rialto header mismatch (getFrameCounters); rebuild with these headers");
static_assert(DeclaresMetricSubscription<Pipeline>::value == bool(RIALTO_REF_HAS_METRIC_SUBSCRIPTION),
              "rialto-reference: Rialto header mismatch (setMetricSubscription); rebuild with these headers");
static_assert(DeclaresBatchDecryption<Pipeline>::value == bool(RIALTO_REF_HAS_BATCH_DECRYPTION),
              "rialto-reference: Rialto header mismatch (setBatchDecryption); rebuild with these headers");
} // namespace detail

/**
 * @brief Per-pipeline settings chosen by the host.
 *
 * Empty sink fields fall back to the matching environment variable and then
 * to an auto sink. Other fields have the documented built-in default.
 */
struct PipelineOptions
{
	/** Use one playbin per A/V source, as AAMP's GStreamer player does. */
	bool usePlaybin = false;
	/** Prefer rialtomse*sink in playbin mode when those plugins are installed. */
	bool useRialtoMseSinks = false;
	/** Video sink description. Env RIALTO_REF_VIDEO_SINK; default autovideosink. */
	std::string videoSink;
	/** Audio sink description. Env RIALTO_REF_AUDIO_SINK; default autoaudiosink. */
	std::string audioSink;
	/** Explicit decoder factory in direct mode; empty uses decodebin. */
	std::string videoDecoder;
	/** Explicit decoder factory in direct mode; empty uses decodebin. */
	std::string audioDecoder;
	/** Add videoconvert to the direct video branch. */
	bool videoConvert = true;
	/** Set the enable-fastplayback caps field for video. */
	bool videoFastPlayback = false;
	/** Synchronise sinks to the pipeline clock. */
	bool sinkSync = true;
	/** Maximum appsrc level in bytes; 0 selects the Rialto server defaults. */
	uint64_t appsrcMaxBytes = 0;
	/** Sink processing deadline in ms; 0 leaves the sink unchanged. */
	int64_t sinkProcessingDeadlineMs = 0;
	/** Pipeline latency in ms; 0 lets GStreamer calculate it. */
	int64_t pipelineLatencyMs = 0;
	/** Optional delay between teardown states in ms; intended for diagnostics. */
	int64_t stopStepMs = 0;
	/** Optional delay after constructing an explicit decoder, for bring-up. */
	int64_t decoderSettleMs = 0;
	/** "instant_seek", "custom_event", or "none". */
	std::string rateChange = "instant_seek";
};

/**
 * @brief Optional observations beyond the Rialto API.
 *
 * Pipelines created by this library implement it; real Rialto does not. Reach
 * it with dynamic_cast from the IMediaPipeline and fall back when it is absent.
 */
class IPipelineIntrospection
{
public:
	virtual ~IPipelineIntrospection() = default;

	/**
	 * @brief Timestamp of the latest buffer to reach the source's sink input,
	 *        on the client's timeline (not necessarily presented yet).
	 *
	 * @retval false if the source is unknown or nothing has reached its sink.
	 */
	virtual bool getRenderedTimestamp(int32_t sourceId, int64_t &timeStampNs) = 0;

	/**
	 * @brief Bytes accepted by addSegment() and not yet taken from the
	 *        source's appsrc by the pipeline.
	 */
	virtual bool getQueuedBytes(int32_t sourceId, uint64_t &queuedBytes) = 0;

	/** @brief Backend, GStreamer version and per-source elements, caps and sink sync state, as one JSON object. */
	virtual std::string describe() = 0;
};

/**
 * @brief Receives every log line ("[RialtoRef]..." without a trailing newline).
 *
 * Process-wide. An empty handler restores the default, which writes to stderr.
 */
using LogHandler = std::function<void(const std::string &line)>;
void setLogHandler(LogHandler handler);

/**
 * @brief Initialises process-global GStreamer once, adopting host ownership if
 *        another component initialised it first.
 *
 * The library never deinitialises GStreamer. argv and argc may be null.
 *
 * @retval false with a diagnostic in error when initialisation fails.
 */
bool ensureGstInitialized(int *argc, char ***argv, std::string &error);

/**
 * @brief Runs a standalone body's platform main loop after initialising GStreamer.
 *
 * On macOS this installs the NSApplication run loop required by video sinks.
 * Hosts which already own a main loop must call ensureGstInitialized() instead.
 */
int runPlatformMain(int argc, char **argv, int (*body)(int, char **, void *),
                    void *user);

/**
 * @brief Creates a GStreamer-backed media pipeline.
 *
 * Initialises GStreamer if the host process has not already done so.
 * RIALTO_REF_VERBOSE=1 in the environment adds per-request logging.
 *  - RIALTO_REF_STRICT_POSITION=1: do not anchor sources that never got a
 *    position at the first PTS; their segment starts at 0, as on the server.
 *
 * @retval the pipeline, or nullptr if GStreamer could not be initialised.
 */
std::unique_ptr<firebolt::rialto::IMediaPipeline>
createGstMediaPipeline(std::weak_ptr<firebolt::rialto::IMediaPipelineClient> client,
                       const firebolt::rialto::VideoRequirements &videoRequirements,
                       const PipelineOptions &options = PipelineOptions{});

/**
 * @brief Creates a factory producing GStreamer-backed media pipelines with the given options.
 */
std::shared_ptr<firebolt::rialto::IMediaPipelineFactory>
createGstMediaPipelineFactory(const PipelineOptions &options = PipelineOptions{});

} // namespace rialto_reference

#endif // RIALTO_REFERENCE_GST_REFERENCE_PIPELINE_H
