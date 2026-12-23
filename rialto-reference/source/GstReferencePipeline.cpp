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
 * @file GstReferencePipeline.cpp
 * @brief GStreamer reference implementation of firebolt::rialto::IMediaPipeline.
 *
 * One GstPipeline, one branch per attached source:
 *
 *   video:    appsrc ! decodebin ! queue ! videoconvert ! videobalance ! <video sink>
 *   audio:    appsrc ! decodebin ! queue ! audioconvert ! audioresample ! volume ! <audio sink>
 *   subtitle: appsrc ! fakesink (data is paced and accounted for, not rendered)
 *
 * Behaviour follows the Rialto server (media/server/gstplayer):
 *  - appsrc need-data/enough-data drive notifyNeedMediaData; segments staged
 *    by addSegment() are pushed when haveData() completes the request.
 *  - setPosition() is a flushing seek of every source: SEEKING, flush, a new
 *    segment at the position, SEEK_DONE, then fresh data requests.
 *  - setSourcePosition() queues a segment that is pushed ahead of the
 *    source's next buffers; flush() flushes one source.
 *  - Buffers carry the client's timestamps unchanged; segments map them to
 *    running time, so getPosition() reports on the client's timeline.
 *  - END_OF_STREAM is reported when every branch has drained (pipeline EOS).
 *
 * Threads: GStreamer streaming threads never take m_mutex; they post to
 * m_worker (bus messages, timers, need-data). Client callbacks are delivered
 * in order on m_events and never while m_mutex is held.
 */

#include "rialto-reference/GstReferencePipeline.h"

#include "Executor.h"
#include "MediaCaps.h"
#include "ReferenceLog.h"

#include <gst/app/gstappsrc.h>
#include <gst/base/gstbasesink.h>
#include <gst/gst.h>
#if defined(__APPLE__)
#include <gst/gstmacos.h>
#endif
#if defined(__linux__)
// TEMPORARY DIAG: per-thread backtraces when stop() hangs.
#include <dirent.h>
#include <execinfo.h>
#include <signal.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rialto_reference
{

using namespace firebolt::rialto;

namespace
{

#if defined(__linux__)
// TEMPORARY DIAG: each thread prints its own stack from a SIGUSR2 handler,
// so a hung stop() can be diagnosed on CI without gdb or ptrace.
void diagBacktraceHandler(int)
{
	void *frames[64];
	const int count = backtrace(frames, 64);
	char header[64];
	const int len = snprintf(header, sizeof(header), "DIAG backtrace tid=%ld\n",
	                         static_cast<long>(syscall(SYS_gettid)));
	if (len > 0)
	{
		(void)!write(STDERR_FILENO, header, static_cast<size_t>(len));
	}
	backtrace_symbols_fd(frames, count, STDERR_FILENO);
}

void dumpAllThreadBacktraces()
{
	void *warmup[1];
	(void)backtrace(warmup, 1); // loads the unwinder outside the signal handler
	struct sigaction action
	{
	};
	action.sa_handler = &diagBacktraceHandler;
	sigemptyset(&action.sa_mask);
	action.sa_flags = SA_RESTART;
	sigaction(SIGUSR2, &action, nullptr);
	const long self = static_cast<long>(syscall(SYS_gettid));
	DIR *dir = opendir("/proc/self/task");
	if (!dir)
	{
		return;
	}
	while (struct dirent *entry = readdir(dir))
	{
		const long tid = std::strtol(entry->d_name, nullptr, 10);
		if (tid <= 0 || tid == self)
		{
			continue;
		}
		syscall(SYS_tgkill, static_cast<long>(getpid()), tid, SIGUSR2);
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	closedir(dir);
}
#else
void dumpAllThreadBacktraces() {}
#endif

constexpr uint32_t kFramesPerRequest = 24;
constexpr auto kPositionReportInterval = std::chrono::milliseconds(250);
constexpr auto kNeedDataRetryDelay = std::chrono::milliseconds(50);
constexpr guint64 kVideoAppSrcMaxBytes = 8 * 1024 * 1024;
constexpr guint64 kAudioAppSrcMaxBytes = 512 * 1024;
constexpr guint64 kSubtitleAppSrcMaxBytes = 256 * 1024;
constexpr guint kAppSrcMinPercent = 20;
constexpr guint64 kAppSrcMaxTime = 1 * GST_SECOND;
constexpr guint64 kAppSrcMaxBuffers = 250;
std::mutex gInitMutex;
std::string gInitOrigin;

const char *toString(MediaSourceType type)
{
	switch (type)
	{
		case MediaSourceType::AUDIO:
			return "audio";
		case MediaSourceType::VIDEO:
			return "video";
		case MediaSourceType::SUBTITLE:
			return "subtitle";
		default:
			return "unknown";
	}
}

const char *toString(PlaybackState state)
{
	switch (state)
	{
		case PlaybackState::IDLE:
			return "IDLE";
		case PlaybackState::PLAYING:
			return "PLAYING";
		case PlaybackState::PAUSED:
			return "PAUSED";
		case PlaybackState::SEEKING:
			return "SEEKING";
		case PlaybackState::SEEK_DONE:
			return "SEEK_DONE";
		case PlaybackState::STOPPED:
			return "STOPPED";
		case PlaybackState::END_OF_STREAM:
			return "END_OF_STREAM";
		case PlaybackState::FAILURE:
			return "FAILURE";
		default:
			return "UNKNOWN";
	}
}

const char *toString(MediaSourceStatus status)
{
	switch (status)
	{
		case MediaSourceStatus::OK:
			return "OK";
		case MediaSourceStatus::EOS:
			return "EOS";
		case MediaSourceStatus::ERROR:
			return "ERROR";
		case MediaSourceStatus::CODEC_CHANGED:
			return "CODEC_CHANGED";
		case MediaSourceStatus::NO_AVAILABLE_SAMPLES:
			return "NO_AVAILABLE_SAMPLES";
		default:
			return "UNKNOWN";
	}
}

template <typename Visit> void forEachBaseSink(GstElement *element, Visit visit)
{
	if (GST_IS_BASE_SINK(element))
	{
		visit(element);
		return;
	}
	if (!GST_IS_BIN(element))
	{
		return;
	}
	GstIterator *it = gst_bin_iterate_recurse(GST_BIN(element));
	GValue item = G_VALUE_INIT;
	while (gst_iterator_next(it, &item) == GST_ITERATOR_OK)
	{
		auto *child = GST_ELEMENT(g_value_get_object(&item));
		if (GST_IS_BASE_SINK(child))
		{
			visit(child);
		}
		g_value_reset(&item);
	}
	g_value_unset(&item);
	gst_iterator_free(it);
}

GstElement *makeElement(const char *factory)
{
	GstElement *element = gst_element_factory_make(factory, nullptr);
	if (!element)
	{
		RREF_LOG("missing GStreamer element '%s'", factory);
	}
	return element;
}

/**
 * Sink from the host's option, else the environment override (both gst-launch
 * syntax), else the default factory.
 */
GstElement *makeSink(const std::string &option, const char *envName, const char *defaultFactory)
{
	const char *source = "option";
	const char *description = option.empty() ? nullptr : option.c_str();
	if (!description)
	{
		source = envName;
		description = std::getenv(envName);
	}
	if (!description || !*description)
	{
		return makeElement(defaultFactory);
	}
	GError *error = nullptr;
	GstElement *sink = gst_parse_bin_from_description(description, TRUE, &error);
	if (!sink)
	{
		RREF_LOG("%s sink '%s' invalid: %s", source, description, error ? error->message : "unknown error");
		g_clear_error(&error);
		return makeElement(defaultFactory);
	}
	RREF_LOG("using %s sink '%s'", source, description);
	return sink;
}

void appendJsonString(std::string &out, const char *value)
{
	out += '"';
	for (const char *c = value ? value : ""; *c; ++c)
	{
		const unsigned char ch = static_cast<unsigned char>(*c);
		if (ch == '"' || ch == '\\')
		{
			out += '\\';
			out += *c;
		}
		else if (ch < 0x20)
		{
			char escaped[8];
			std::snprintf(escaped, sizeof(escaped), "\\u%04x", ch);
			out += escaped;
		}
		else
		{
			out += *c;
		}
	}
	out += '"';
}

/** Factory name of a sink, or of each base sink inside a sink bin. */
std::string sinkFactoryNames(GstElement *sink)
{
	std::string names;
	forEachBaseSink(sink, [&names](GstElement *element) {
		GstElementFactory *factory = gst_element_get_factory(element);
		if (!names.empty())
		{
			names += ',';
		}
		names += factory ? GST_OBJECT_NAME(factory) : GST_OBJECT_NAME(element);
	});
	return names;
}

/** Sync property of every base sink in a sink element or configured sink bin. */
std::string sinkSyncValues(GstElement *sink)
{
	std::string values = "[";
	bool first = true;
	forEachBaseSink(sink, [&values, &first](GstElement *element) {
		gboolean sync = TRUE;
		g_object_get(G_OBJECT(element), "sync", &sync, nullptr);
		values += first ? "" : ",";
		values += sync ? "true" : "false";
		first = false;
	});
	values += "]";
	return values;
}

struct SegmentData
{
	int64_t position;
	bool resetTime;
	double appliedRate;
	uint64_t stopPosition;
};

struct StagedSample
{
	GstBuffer *buffer;
	GstCaps *caps; // caps to apply before this buffer, or nullptr
};

class GstReferencePipeline;

struct Stream
{
	GstReferencePipeline *owner{nullptr};
	int32_t id{-1};
	MediaSourceType type{MediaSourceType::UNKNOWN};
	std::string mimeType;

	// Owned by the pipeline bin; playbin mode also holds an extra reference.
	std::atomic<GstElement *> appsrc{nullptr};
	GstElement *tailHead{nullptr}; // element decodebin's output links to
	GstElement *volume{nullptr};
	GstElement *balance{nullptr};
	GstElement *sink{nullptr};
	GstElement *playbin{nullptr};
	bool ownsAppsrcRef{false};
	std::string decoderName{"decodebin"};
	std::string sinkName;

	GstCaps *caps{nullptr}; // caps committed to appsrc, owned

	// Written by appsrc callbacks and pad probes on streaming threads.
	std::atomic<bool> needData{false};
	std::atomic<bool> firstFrameReported{false};
	std::atomic<int64_t> lastSinkTimestampNs{-1};
	std::atomic<int64_t> lastSinkMonotonicUs{-1}; // TEMPORARY DIAG

	// Guarded by GstReferencePipeline::m_mutex.
	uint32_t pendingRequestId{0};
	std::vector<StagedSample> staged;
	std::vector<SegmentData> initialPositions;
	bool segmentPushed{false};
	bool fedSinceFlush{false}; // a segment, buffer or EOS reached appsrc since attach or the last flush
	bool eos{false};
	bool removed{false};
	bool muted{false};
	bool encryptedWarned{false};

	~Stream()
	{
		dropStaged();
		if (ownsAppsrcRef && appsrc.load())
		{
			gst_object_unref(appsrc.load());
		}
		if (caps)
		{
			gst_caps_unref(caps);
		}
	}

	void dropStaged()
	{
		for (auto &sample : staged)
		{
			gst_buffer_unref(sample.buffer);
			if (sample.caps)
			{
				gst_caps_unref(sample.caps);
			}
		}
		staged.clear();
	}

	const GstCaps *latestCaps() const
	{
		for (auto it = staged.rbegin(); it != staged.rend(); ++it)
		{
			if (it->caps)
			{
				return it->caps;
			}
		}
		return caps;
	}
};

class GstReferencePipeline final : public IMediaPipeline, public IPipelineIntrospection
{
public:
	GstReferencePipeline(std::weak_ptr<IMediaPipelineClient> client, const VideoRequirements &requirements,
	                     const PipelineOptions &options)
		: m_client(std::move(client)), m_options(options), m_sync(options.sinkSync)
	{
		RREF_LOG("created (maxWidth=%u maxHeight=%u)", requirements.maxWidth, requirements.maxHeight);
	}

	~GstReferencePipeline() override
	{
		teardownPipeline();
		m_worker.stop();
		m_events.stop();
		RREF_LOG("destroyed");
	}

	std::weak_ptr<IMediaPipelineClient> getClient() override { return m_client; }

	bool load(MediaType type, const std::string &mimeType, const std::string &url, bool isLive) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		RREF_LOG("load: type=%d mime=%s url=%s isLive=%d", static_cast<int>(type), mimeType.c_str(), url.c_str(), isLive);
		if (m_pipeline)
		{
			return true;
		}
		m_pipeline = gst_pipeline_new("rialto-reference");
		if (!m_pipeline)
		{
			return false;
		}
		if (m_options.pipelineLatencyMs > 0)
		{
			gst_pipeline_set_latency(
				GST_PIPELINE(m_pipeline),
				static_cast<GstClockTime>(m_options.pipelineLatencyMs) * GST_MSECOND);
		}
		m_bus = gst_element_get_bus(m_pipeline);
		gst_bus_set_sync_handler(m_bus, &GstReferencePipeline::onBusSync, this, nullptr);
		return true;
	}

	bool attachSource(const std::unique_ptr<MediaSource> &source) override
	{
		if (!source)
		{
			return false;
		}
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_pipeline)
		{
			RREF_LOG("attachSource: not loaded");
			return false;
		}
		auto stream = std::make_unique<Stream>();
		stream->owner = this;
		stream->id = m_nextSourceId;
		stream->type = source->getType();
		stream->mimeType = source->getMimeType();
		stream->caps = buildSourceCaps(*source);
		if (!stream->caps)
		{
			if (stream->type != MediaSourceType::SUBTITLE)
			{
				RREF_LOG("attachSource: unsupported %s mime '%s'", toString(stream->type), stream->mimeType.c_str());
				return false;
			}
			stream->caps = gst_caps_new_empty_simple("application/x-unknown-subtitle");
		}
		if (!buildBranch(*stream))
		{
			return false;
		}

		const_cast<MediaSource &>(*source).setId(stream->id);
		gchar *capsText = gst_caps_to_string(stream->caps);
		RREF_LOG("attachSource: sourceId=%d type=%s caps=%s", stream->id, toString(stream->type), capsText);
		g_free(capsText);

		// A source attached after a pipeline-level seek starts at that position,
		// so every source shares one timeline.
		if (m_lastSeekPositionNs >= 0)
		{
			stream->initialPositions.push_back(SegmentData{m_lastSeekPositionNs, true, 1.0, kUndefinedPosition});
		}
		m_streams[m_nextSourceId++] = std::move(stream);
		return true;
	}

	bool removeSource(int32_t id) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(id);
		if (!stream)
		{
			return false;
		}
		RREF_LOG("removeSource: sourceId=%d", id);
		// The branch stays in the bin; it is ended so it no longer holds up EOS.
		stream->removed = true;
		stream->pendingRequestId = 0;
		stream->dropStaged();
		if (GstElement *appsrc = stream->appsrc.load())
		{
			gst_app_src_end_of_stream(GST_APP_SRC(appsrc));
			stream->fedSinceFlush = true;
		}
		return true;
	}

	bool allSourcesAttached() override
	{
		GstState target;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			RREF_LOG("allSourcesAttached: %zu sources", m_streams.size());
			if (!m_pipeline || m_allSourcesAttached)
			{
				return m_pipeline != nullptr;
			}
			m_allSourcesAttached = true;
			target = m_targetState;
		}
		notifyState(PlaybackState::IDLE);
		return changeState(target);
	}

	bool play(bool &async) override
	{
		async = true;
		RREF_LOG("play");
		return requestState(GST_STATE_PLAYING);
	}

	bool pause() override
	{
		RREF_LOG("pause");
		return requestState(GST_STATE_PAUSED);
	}

	bool stop() override
	{
		RREF_LOG("stop");
		GstElement *pipeline = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_targetState = GST_STATE_PAUSED;
			m_allSourcesAttached = false;
			m_isPlaying = false;
			++m_positionGeneration;
			for (auto &entry : m_streams)
			{
				entry.second->pendingRequestId = 0;
				entry.second->dropStaged();
				const int64_t lastSinkUs = entry.second->lastSinkMonotonicUs.load(); // TEMPORARY DIAG
				RREF_LOG("DIAG stop: sourceId=%d (%s) lastSinkPts=%lld lastSinkAgeMs=%lld", entry.second->id,
				         toString(entry.second->type),
				         static_cast<long long>(entry.second->lastSinkTimestampNs.load()),
				         static_cast<long long>(lastSinkUs < 0 ? -1 : (g_get_monotonic_time() - lastSinkUs) / 1000)); // TEMPORARY DIAG
			}
			pipeline = m_pipeline ? GST_ELEMENT(gst_object_ref(m_pipeline)) : nullptr;
		}
		if (pipeline)
		{
			if (m_options.stopStepMs > 0)
			{
				for (GstState state : {GST_STATE_PAUSED, GST_STATE_READY})
				{
					const GstStateChangeReturn result =
						gst_element_set_state(pipeline, state);
					gst_element_get_state(pipeline, nullptr, nullptr,
					                      5 * GST_SECOND);
					RREF_LOG("stop state=%s result=%s; waiting %" PRId64 " ms",
					         gst_element_state_get_name(state),
					         gst_element_state_change_return_get_name(result),
					         m_options.stopStepMs);
					std::this_thread::sleep_for(
						std::chrono::milliseconds(m_options.stopStepMs));
				}
			}
			const auto diagStart = std::chrono::steady_clock::now(); // TEMPORARY DIAG
			RREF_LOG("DIAG stop: set_state(NULL) from %s", gst_element_state_get_name(GST_STATE(pipeline)));
			// TEMPORARY DIAG: log state changes and task start/stop during
			// teardown, and dump element and pad-task states if set_state(NULL)
			// has not returned after 3 s.
			gst_debug_set_threshold_from_string("GST_STATES:5,task:5", FALSE);
			std::atomic<bool> diagDone{false};
			const bool diagForceDump = std::getenv("RIALTO_REF_DIAG_STOP_DUMP") != nullptr;
			std::thread diagWatchdog([pipeline, &diagDone, diagForceDump]() {
				for (int i = 0; i < 30 && !diagDone.load() && !diagForceDump; ++i)
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(100));
				}
				if (!diagDone.load() || diagForceDump)
				{
					RREF_LOG("DIAG stop: set_state(NULL) still running - dumping pipeline");
					dumpPipelineStates(pipeline);
					RREF_LOG("DIAG stop: per-thread backtraces follow");
					dumpAllThreadBacktraces();
					RREF_LOG("DIAG stop: backtraces done");
				}
			});
			const GstStateChangeReturn nullResult = gst_element_set_state(pipeline, GST_STATE_NULL);
			diagDone = true;
			diagWatchdog.join();
			RREF_LOG("DIAG stop: set_state(NULL)=%s after %lld ms", gst_element_state_change_return_get_name(nullResult),
			         static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
			                                    std::chrono::steady_clock::now() - diagStart)
			                                    .count()));
			gst_object_unref(pipeline);
		}
		notifyState(PlaybackState::STOPPED);
		RREF_LOG("DIAG stop: done"); // TEMPORARY DIAG
		return true;
	}

	bool setPlaybackRate(double rate) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		RREF_LOG("setPlaybackRate: rate=%f", rate);
		if (rate <= 0.0)
		{
			RREF_LOG("setPlaybackRate: only positive rates are supported");
			return false;
		}
		if (m_options.rateChange == "none")
		{
			RREF_LOG("setPlaybackRate: unsupported by configuration");
			return false;
		}
		if (rate == m_rate)
		{
			m_pendingRate = 0.0;
			return true;
		}
		if (!m_pipeline || GST_STATE(m_pipeline) < GST_STATE_PLAYING)
		{
			RREF_LOG("setPlaybackRate: postponed until PLAYING");
			m_pendingRate = rate;
			return true;
		}
		return applyRateLocked(rate);
	}

	bool setPosition(int64_t position) override
	{
		RREF_LOG("setPosition: position=%" PRId64, position);
		notifyState(PlaybackState::SEEKING);
		std::lock_guard<std::mutex> lock(m_mutex);
		m_lastSeekPositionNs = position;
		m_seekRenderPending = true;
		m_eosNotified = false;
		++m_requestGeneration;
		for (auto &entry : m_streams)
		{
			Stream &stream = *entry.second;
			if (stream.removed)
			{
				continue;
			}
			stream.pendingRequestId = 0;
			stream.dropStaged();
			stream.eos = false;
			stream.initialPositions = {SegmentData{position, true, 1.0, kUndefinedPosition}};
			flushAppSrcLocked(stream, true);
			// After the flush: no buffer from before the seek can reach the sink any more.
			stream.firstFrameReported = false;
			stream.lastSinkTimestampNs = -1;
		}
		++m_flushGeneration;
		// Posted under the lock so it precedes any data request issued after it.
		notifyState(PlaybackState::SEEK_DONE);
		for (auto &entry : m_streams)
		{
			issueRequestLocked(*entry.second);
		}
		return true;
	}

	bool getPosition(int64_t &position) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return getPositionLocked(position);
	}

	bool getStats(int32_t sourceId, uint64_t &renderedFrames, uint64_t &droppedFrames) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(sourceId);
		if (!stream || !stream->sink)
		{
			return false;
		}
		renderedFrames = 0;
		droppedFrames = 0;
		forEachBaseSink(stream->sink, [&](GstElement *sink) {
			GstStructure *stats = nullptr;
			g_object_get(sink, "stats", &stats, nullptr);
			if (!stats)
			{
				return;
			}
			guint64 rendered = 0;
			guint64 dropped = 0;
			gst_structure_get_uint64(stats, "rendered", &rendered);
			gst_structure_get_uint64(stats, "dropped", &dropped);
			renderedFrames += rendered;
			droppedFrames += dropped;
			gst_structure_free(stats);
		});
		return true;
	}

	bool setImmediateOutput(int32_t sourceId, bool immediateOutput) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_immediateOutput[sourceId] = immediateOutput;
		return true;
	}

	bool getImmediateOutput(int32_t sourceId, bool &immediateOutput) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_immediateOutput.find(sourceId);
		immediateOutput = it != m_immediateOutput.end() && it->second;
		return true;
	}

	bool setVideoWindow(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override
	{
		RREF_LOG("setVideoWindow: x=%u y=%u w=%u h=%u (not applied; the sink owns its window)", x, y, width, height);
		return true;
	}

	bool haveData(MediaSourceStatus status, uint32_t needDataRequestId) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamByRequestLocked(needDataRequestId);
		if (!stream)
		{
			RREF_VERBOSE("haveData: ignoring stale requestId=%u status=%s", needDataRequestId, toString(status));
			return true;
		}
		RREF_VERBOSE("haveData: sourceId=%d requestId=%u status=%s samples=%zu", stream->id, needDataRequestId,
		             toString(status), stream->staged.size());
		stream->pendingRequestId = 0;

		if (status != MediaSourceStatus::OK && status != MediaSourceStatus::EOS)
		{
			if (status != MediaSourceStatus::NO_AVAILABLE_SAMPLES)
			{
				RREF_LOG("haveData: sourceId=%d status=%s", stream->id, toString(status));
			}
			stream->dropStaged();
			scheduleRetryLocked(*stream);
			return true;
		}

		pushStagedLocked(*stream);
		if (status == MediaSourceStatus::EOS)
		{
			RREF_LOG("haveData: EOS for sourceId=%d (%s)", stream->id, toString(stream->type));
			stream->eos = true;
			if (GstElement *appsrc = stream->appsrc.load())
			{
				// TEMPORARY DIAG: appsrc fill level and EOS result.
				guint64 levelTime = 0;
				if (g_object_class_find_property(G_OBJECT_GET_CLASS(appsrc), "current-level-time"))
				{
					g_object_get(appsrc, "current-level-time", &levelTime, nullptr);
				}
				const GstFlowReturn eosResult = gst_app_src_end_of_stream(GST_APP_SRC(appsrc));
				stream->fedSinceFlush = true;
				RREF_LOG("DIAG sourceId=%d end_of_stream=%s level bytes=%" G_GUINT64_FORMAT
				         " time=%" GST_TIME_FORMAT " pipeline=%s",
				         stream->id, gst_flow_get_name(eosResult),
				         gst_app_src_get_current_level_bytes(GST_APP_SRC(appsrc)), GST_TIME_ARGS(levelTime),
				         m_pipeline ? gst_element_state_get_name(GST_STATE(m_pipeline)) : "null");
			}
			return true;
		}
		issueRequestLocked(*stream);
		return true;
	}

	AddSegmentStatus addSegment(uint32_t needDataRequestId, const std::unique_ptr<MediaSegment> &mediaSegment) override
	{
		if (!mediaSegment || !mediaSegment->getData() || mediaSegment->getDataLength() == 0)
		{
			return AddSegmentStatus::ERROR;
		}
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(mediaSegment->getId());
		if (!stream || stream->pendingRequestId != needDataRequestId)
		{
			RREF_VERBOSE("addSegment: discarding segment for stale requestId=%u", needDataRequestId);
			return AddSegmentStatus::OK;
		}
		if (stream->staged.size() >= kFramesPerRequest)
		{
			return AddSegmentStatus::NO_SPACE;
		}
		if (mediaSegment->isEncrypted() && !stream->encryptedWarned)
		{
			RREF_LOG("addSegment: sourceId=%d carries encrypted samples; decryption is not supported, output will "
			         "be corrupt",
			         stream->id);
			stream->encryptedWarned = true;
		}

		StagedSample sample{nullptr, updateCapsForSegment(stream->latestCaps(), *mediaSegment)};
		if (sample.caps)
		{
			gchar *capsText = gst_caps_to_string(sample.caps);
			RREF_LOG("sourceId=%d caps changed: %s", stream->id, capsText);
			g_free(capsText);
		}
		const uint32_t size = mediaSegment->getDataLength();
		sample.buffer = gst_buffer_new_allocate(nullptr, size, nullptr);
		gst_buffer_fill(sample.buffer, 0, mediaSegment->getData(), size);
		// TEMPORARY DIAG: the Rialto server makes the same int64 -> GstClockTime
		// conversion, so a negative timestamp reaches the sink as >= 2^63 ns.
		if (mediaSegment->getTimeStamp() < 0)
		{
			RREF_LOG("DIAG addSegment: sourceId=%d (%s) negative timestamp=%" PRId64 " ns", stream->id,
			         toString(stream->type), mediaSegment->getTimeStamp());
		}
		GST_BUFFER_PTS(sample.buffer) = static_cast<GstClockTime>(mediaSegment->getTimeStamp());
		GST_BUFFER_DURATION(sample.buffer) = mediaSegment->getDuration() > 0
		                                         ? static_cast<GstClockTime>(mediaSegment->getDuration())
		                                         : GST_CLOCK_TIME_NONE;
		stream->staged.push_back(sample);
		return AddSegmentStatus::OK;
	}

	bool renderFrame() override { return true; }

	bool setVolume(double targetVolume, uint32_t volumeDuration, EaseType easeType) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		RREF_LOG("setVolume: volume=%f duration=%u (applied immediately)", targetVolume, volumeDuration);
		m_volume = targetVolume;
		for (auto &entry : m_streams)
		{
			if (entry.second->volume)
			{
				g_object_set(entry.second->volume, "volume", m_volume, nullptr);
			}
		}
		return true;
	}

	bool getVolume(double &currentVolume) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		currentVolume = m_volume;
		return true;
	}

	bool setMute(int32_t sourceId, bool mute) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(sourceId);
		if (!stream)
		{
			return false;
		}
		RREF_LOG("setMute: sourceId=%d (%s) mute=%d", sourceId, toString(stream->type), mute);
		stream->muted = mute;
		applyMuteLocked(*stream);
		return true;
	}

	bool getMute(int32_t sourceId, bool &mute) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(sourceId);
		mute = stream && stream->muted;
		return stream != nullptr;
	}

	bool setTextTrackIdentifier(const std::string &textTrackIdentifier) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_textTrackIdentifier = textTrackIdentifier;
		return true;
	}

	bool getTextTrackIdentifier(std::string &textTrackIdentifier) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		textTrackIdentifier = m_textTrackIdentifier;
		return true;
	}

	bool setLowLatency(bool) override { return true; }
	bool setSync(bool sync) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_sync = sync;
		for (auto &entry : m_streams)
		{
			Stream &stream = *entry.second;
			if (stream.removed || stream.type == MediaSourceType::SUBTITLE || !stream.sink)
			{
				continue;
			}
			forEachBaseSink(stream.sink, [this](GstElement *sink) {
				applySinkProperties(sink);
			});
		}
		return true;
	}
	bool getSync(bool &sync) override
	{
		sync = m_sync;
		return true;
	}
	bool setSyncOff(bool) override { return true; }
	bool setStreamSyncMode(int32_t, int32_t streamSyncMode) override
	{
		m_streamSyncMode = streamSyncMode;
		return true;
	}
	bool getStreamSyncMode(int32_t &streamSyncMode) override
	{
		streamSyncMode = m_streamSyncMode;
		return true;
	}

	bool flush(int32_t sourceId, bool resetTime, bool &async) override
	{
		async = false;
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(sourceId);
		if (!stream)
		{
			return false;
		}
		RREF_LOG("flush: sourceId=%d resetTime=%d", sourceId, resetTime);
		stream->pendingRequestId = 0;
		stream->dropStaged();
		stream->initialPositions.clear();
		stream->eos = false;
		m_eosNotified = false;
		flushAppSrcLocked(*stream, resetTime);
		stream->firstFrameReported = false;
		stream->lastSinkTimestampNs = -1;
		++m_flushGeneration;
		notify([sourceId](IMediaPipelineClient &client) { client.notifySourceFlushed(sourceId); });
		issueRequestLocked(*stream);
		return true;
	}

	bool setSourcePosition(int32_t sourceId, int64_t position, bool resetTime, double appliedRate,
	                       uint64_t stopPosition) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(sourceId);
		if (!stream)
		{
			return false;
		}
		RREF_LOG("setSourcePosition: sourceId=%d position=%" PRId64 " resetTime=%d appliedRate=%f", sourceId, position,
		         resetTime, appliedRate);
		stream->initialPositions.push_back(SegmentData{position, resetTime, appliedRate, stopPosition});
		return true;
	}

	bool setSubtitleOffset(int32_t, int64_t) override { return true; }
	bool processAudioGap(int64_t, uint32_t, int64_t, bool) override { return true; }

	bool setBufferingLimit(uint32_t limitBufferingMs) override
	{
		m_bufferingLimitMs = limitBufferingMs;
		return true;
	}
	bool getBufferingLimit(uint32_t &limitBufferingMs) override
	{
		limitBufferingMs = m_bufferingLimitMs;
		return true;
	}
	bool setUseBuffering(bool useBuffering) override
	{
		m_useBuffering = useBuffering;
		return true;
	}
	bool getUseBuffering(bool &useBuffering) override
	{
		useBuffering = m_useBuffering;
		return true;
	}

	bool switchSource(const std::unique_ptr<MediaSource> &source) override
	{
		RREF_LOG("switchSource: not supported (type=%s)", source ? toString(source->getType()) : "null");
		return false;
	}

	bool getDuration(int64_t &duration) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		gint64 value = -1;
		if (!m_pipeline || !gst_element_query_duration(m_pipeline, GST_FORMAT_TIME, &value) || value < 0)
		{
			return false;
		}
		duration = value;
		return true;
	}

	// ---- Rialto API added after v0.22.1 (present per RIALTO_REF_HAS_*) ---

#if RIALTO_REF_HAS_REPORT_DECODE_ERRORS
	bool setReportDecodeErrors(int32_t sourceId, bool reportDecodeErrors) override
	{
		RREF_LOG("setReportDecodeErrors: sourceId=%d report=%d (decode errors are reported as FAILURE)", sourceId,
		         reportDecodeErrors);
		return true;
	}
#endif

#if RIALTO_REF_HAS_QUEUED_FRAMES
	bool getQueuedFrames(int32_t sourceId, uint32_t &queuedFrames) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(sourceId);
		if (!stream || !stream->appsrc)
		{
			return false;
		}
		guint64 buffers = 0;
		// appsrc reports its buffer count from GStreamer 1.20.
		GstElement *appsrc = stream->appsrc.load();
		if (g_object_class_find_property(G_OBJECT_GET_CLASS(appsrc),
		                                 "current-level-buffers"))
		{
			g_object_get(appsrc, "current-level-buffers", &buffers, nullptr);
		}
		queuedFrames = static_cast<uint32_t>(buffers + stream->staged.size());
		return true;
	}
#endif

#if RIALTO_REF_HAS_FRAME_COUNTERS
	bool getFrameCounters(int32_t sourceId, VideoFrameCounters &out) const override
	{
		uint64_t rendered = 0;
		uint64_t dropped = 0;
		if (!const_cast<GstReferencePipeline *>(this)->getStats(sourceId, rendered, dropped))
		{
			return false;
		}
		out.renderedFrames = rendered;
		out.droppedFrames = dropped;
		out.corruptedFrames = 0;
		return true;
	}
#endif

#if RIALTO_REF_HAS_METRIC_SUBSCRIPTION
	bool setMetricSubscription(const std::vector<MetricType> &types) override
	{
		RREF_LOG("setMetricSubscription: %zu types (metrics are not reported)", types.size());
		return true;
	}
#endif

#if RIALTO_REF_HAS_BATCH_DECRYPTION
	bool setBatchDecryption(bool batchDecryption) override
	{
		RREF_LOG("setBatchDecryption: %d (decryption is not supported)", batchDecryption);
		return true;
	}
#endif

	// ---- IPipelineIntrospection ---------------------------------------------

	bool getRenderedTimestamp(int32_t sourceId, int64_t &timeStampNs) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(sourceId);
		if (!stream)
		{
			return false;
		}
		const int64_t value = stream->lastSinkTimestampNs;
		if (value < 0)
		{
			return false;
		}
		timeStampNs = value;
		return true;
	}

	bool getQueuedBytes(int32_t sourceId, uint64_t &queuedBytes) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		Stream *stream = findStreamLocked(sourceId);
		if (!stream || !stream->appsrc)
		{
			return false;
		}
		uint64_t bytes = gst_app_src_get_current_level_bytes(GST_APP_SRC(stream->appsrc.load()));
		for (const auto &sample : stream->staged)
		{
			bytes += gst_buffer_get_size(sample.buffer);
		}
		queuedBytes = bytes;
		return true;
	}

	std::string describe() override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		std::string out = "{\"backend\":\"rialto-reference\",\"gst_version\":";
		gchar *version = gst_version_string();
		appendJsonString(out, version);
		g_free(version);
		out += ",\"pipeline_mode\":";
		appendJsonString(out,
		                 m_options.usePlaybin ? "playbin" : "direct");
		out += ",\"use_rialto_mse_sinks\":";
		out += m_options.useRialtoMseSinks ? "true" : "false";
		out += ",\"sink_sync\":";
		out += m_sync ? "true" : "false";
		out += ",\"appsrc_max_bytes\":" +
		       std::to_string(m_options.appsrcMaxBytes);
		out += ",\"pipeline_latency_ms\":" +
		       std::to_string(m_options.pipelineLatencyMs);
		out += ",\"processing_deadline_ms\":" +
		       std::to_string(m_options.sinkProcessingDeadlineMs);
		out += ",\"video_fastplayback\":";
		out += m_options.videoFastPlayback ? "true" : "false";
		out += ",\"rate_change\":";
		appendJsonString(out, m_options.rateChange.c_str());
		if (m_pipeline)
		{
			if (GstClock *clock = gst_element_get_clock(m_pipeline))
			{
				out += ",\"clock\":";
				appendJsonString(out, GST_OBJECT_NAME(clock));
				gst_object_unref(clock);
			}
		}
		out += ",\"sources\":[";
		bool first = true;
		for (auto &entry : m_streams)
		{
			const Stream &stream = *entry.second;
			out += first ? "" : ",";
			first = false;
			out += "{\"id\":" + std::to_string(stream.id) + ",\"type\":";
			appendJsonString(out, toString(stream.type));
			out += ",\"mime\":";
			appendJsonString(out, stream.mimeType.c_str());
			out += ",\"caps\":";
			gchar *caps = stream.caps ? gst_caps_to_string(stream.caps) : nullptr;
			appendJsonString(out, caps);
			g_free(caps);
			out += ",\"decoder\":";
			appendJsonString(out, stream.decoderName.c_str());
			out += ",\"configured_sink\":";
			appendJsonString(out, stream.sinkName.c_str());
			out += ",\"sink\":";
			appendJsonString(out, stream.sink ? sinkFactoryNames(stream.sink).c_str() : "");
			out += ",\"sink_sync\":";
			out += stream.sink ? sinkSyncValues(stream.sink) : "[]";
			out += ",\"removed\":";
			out += stream.removed ? "true" : "false";
			out += "}";
		}
		out += "]}";
		return out;
	}

private:
	// ---- client notifications ------------------------------------------

	template <typename Fn> void notify(Fn &&fn)
	{
		m_events.post([client = m_client, fn = std::forward<Fn>(fn)]() {
			if (auto locked = client.lock())
			{
				fn(*locked);
			}
		});
	}

	void notifyState(PlaybackState state)
	{
		RREF_LOG("notifyPlaybackState(%s)", toString(state));
		notify([state](IMediaPipelineClient &client) { client.notifyPlaybackState(state); });
	}

	// ---- branch construction --------------------------------------------

	bool buildBranch(Stream &stream)
	{
		const bool isVideo = stream.type == MediaSourceType::VIDEO;
		const bool isAudio = stream.type == MediaSourceType::AUDIO;
		if (isVideo && m_options.videoFastPlayback)
		{
			gst_caps_set_simple(stream.caps, "enable-fastplayback", G_TYPE_STRING, "true", nullptr);
		}
		if (m_options.usePlaybin && (isVideo || isAudio))
		{
			return buildPlaybinBranch(stream);
		}
		return buildDirectBranch(stream);
	}

	GstElement *createSink(const Stream &stream)
	{
		const bool isVideo = stream.type == MediaSourceType::VIDEO;
		const std::string &option = isVideo ? m_options.videoSink : m_options.audioSink;
		if (m_options.usePlaybin && m_options.useRialtoMseSinks)
		{
			const char *factory =
				isVideo ? "rialtomsevideosink" : "rialtomseaudiosink";
			if (GstElementFactory *available = gst_element_factory_find(factory))
			{
				gst_object_unref(available);
				RREF_LOG("using Rialto MSE sink '%s'", factory);
				return makeElement(factory);
			}
			RREF_LOG("%s not installed; using configured sink", factory);
		}
		return makeSink(option,
		               isVideo ? "RIALTO_REF_VIDEO_SINK" : "RIALTO_REF_AUDIO_SINK",
		               isVideo ? "autovideosink" : "autoaudiosink");
	}

	void applySinkProperties(GstElement *sink) const
	{
		if (!GST_IS_BASE_SINK(sink))
		{
			return;
		}
		GObjectClass *klass = G_OBJECT_GET_CLASS(sink);
		if (g_object_class_find_property(klass, "sync"))
		{
			g_object_set(sink, "sync", m_sync ? TRUE : FALSE, nullptr);
		}
		if (m_options.sinkProcessingDeadlineMs > 0 &&
		    g_object_class_find_property(klass, "processing-deadline"))
		{
			g_object_set(sink, "processing-deadline",
			             static_cast<guint64>(
							 m_options.sinkProcessingDeadlineMs) *
						 GST_MSECOND,
			             nullptr);
		}
	}

	void configureSink(GstElement *sink)
	{
		applySinkProperties(sink);
		if (!GST_IS_BIN(sink))
		{
			return;
		}
		g_signal_connect(
			sink, "deep-element-added",
			G_CALLBACK(+[](GstBin *, GstBin *, GstElement *element,
			               gpointer user) {
				if (GST_IS_BASE_SINK(element))
				{
					static_cast<GstReferencePipeline *>(user)
						->applySinkProperties(element);
				}
			}),
			this);
		forEachBaseSink(sink, [this](GstElement *child) {
			applySinkProperties(child);
		});
	}

	void configureAppSrc(Stream &stream, GstElement *appsrc)
	{
		g_object_set(appsrc, "caps", stream.caps, "format", GST_FORMAT_TIME,
		             "stream-type", GST_APP_STREAM_TYPE_SEEKABLE, "block", FALSE,
		             "min-percent", kAppSrcMinPercent, "emit-signals", FALSE,
		             nullptr);
		GObjectClass *klass = G_OBJECT_GET_CLASS(appsrc);
		if (g_object_class_find_property(klass, "handle-segment-change"))
		{
			g_object_set(appsrc, "handle-segment-change", TRUE, nullptr);
		}

		const guint64 defaultMax = stream.type == MediaSourceType::VIDEO
		                               ? kVideoAppSrcMaxBytes
		                           : stream.type == MediaSourceType::AUDIO
		                               ? kAudioAppSrcMaxBytes
		                               : kSubtitleAppSrcMaxBytes;
		const guint64 maxBytes = m_options.appsrcMaxBytes
		                             ? m_options.appsrcMaxBytes
		                             : defaultMax;
		gst_app_src_set_max_bytes(GST_APP_SRC(appsrc), maxBytes);
		if (stream.type != MediaSourceType::SUBTITLE &&
		    g_object_class_find_property(klass, "max-time"))
		{
			g_object_set(appsrc, "max-time", kAppSrcMaxTime, nullptr);
		}
		else if (stream.type != MediaSourceType::SUBTITLE &&
		         g_object_class_find_property(klass, "max-buffers"))
		{
			g_object_set(appsrc, "max-buffers", kAppSrcMaxBuffers, nullptr);
		}

		GstAppSrcCallbacks callbacks{};
		callbacks.need_data = &GstReferencePipeline::onNeedData;
		callbacks.enough_data = &GstReferencePipeline::onEnoughData;
		callbacks.seek_data = &GstReferencePipeline::onSeekData;
		gst_app_src_set_callbacks(GST_APP_SRC(appsrc), &callbacks, &stream,
		                          nullptr);
	}

	static void setIfPresent(GstElement *element, const char *property,
	                         gboolean value)
	{
		if (g_object_class_find_property(G_OBJECT_GET_CLASS(element),
		                                 property))
		{
			g_object_set(element, property, value, nullptr);
		}
	}

	static const char *parserFor(const Stream &stream)
	{
		if (stream.mimeType == "video/h264")
		{
			return "h264parse";
		}
		if (stream.mimeType == "video/h265")
		{
			return "h265parse";
		}
		if (stream.mimeType == "audio/mp4" ||
		    stream.mimeType == "audio/aac")
		{
			return "aacparse";
		}
		return nullptr;
	}

	struct DecoderTag
	{
		int32_t id;
		MediaSourceType type;
	};

	// libav video decoders default to frame threading when upstream is not
	// live (appsrc is not), which holds back about one frame per thread (up to
	// 16) before the first output. Sparse trick-mode I-frames then reach the
	// sink only when EOS drains the decoder. Device decoders have no such
	// latency, so use slice threading, which outputs each frame as decoded.
	static void configureDecoder(int32_t sourceId, GstElement *element)
	{
		GstElementFactory *factory = gst_element_get_factory(element);
		const char *klass = factory ? gst_element_factory_get_metadata(factory, GST_ELEMENT_METADATA_KLASS) : nullptr;
		if (!klass || !strstr(klass, "Decoder") || !strstr(klass, "Video") ||
		    !g_object_class_find_property(G_OBJECT_GET_CLASS(element), "thread-type"))
		{
			return;
		}
		constexpr guint kLibavThreadTypeSlice = 0x2;
		g_object_set(element, "thread-type", kLibavThreadTypeSlice, nullptr);
		RREF_LOG("sourceId=%d %s thread-type=slice (cpus=%u)", sourceId, GST_ELEMENT_NAME(element),
		         g_get_num_processors());
	}

	bool buildDirectBranch(Stream &stream)
	{
		const bool isVideo = stream.type == MediaSourceType::VIDEO;
		const bool isAudio = stream.type == MediaSourceType::AUDIO;
		const std::string &configuredDecoder =
			isVideo ? m_options.videoDecoder : m_options.audioDecoder;
		const bool explicitDecoder =
			(isVideo || isAudio) && !configuredDecoder.empty();

		std::vector<GstElement *> elements;
		auto add = [&elements](GstElement *element) {
			elements.push_back(element);
			return element != nullptr;
		};
		auto discard = [&elements]() {
			for (GstElement *element : elements)
			{
				if (element)
				{
					gst_object_unref(gst_object_ref_sink(element));
				}
			}
			return false;
		};

		GstElement *appsrc = makeElement("appsrc");
		if (!add(appsrc))
		{
			return discard();
		}
		GstElement *parser = nullptr;
		if (explicitDecoder)
		{
			const char *parserName = parserFor(stream);
			parser = parserName ? makeElement(parserName) : nullptr;
			if (parserName && !add(parser))
			{
				return discard();
			}
		}
		GstElement *decoder =
			(isVideo || isAudio)
				? makeElement(explicitDecoder ? configuredDecoder.c_str()
				                             : "decodebin")
				: nullptr;
		stream.decoderName = decoder ? GST_OBJECT_NAME(
										   gst_element_get_factory(decoder))
		                             : "none";
		if ((isVideo || isAudio) && !add(decoder))
		{
			return discard();
		}
		if (explicitDecoder && m_options.decoderSettleMs > 0)
		{
			std::this_thread::sleep_for(
				std::chrono::milliseconds(m_options.decoderSettleMs));
		}

		std::vector<GstElement *> tail;
		auto addTail = [&tail](GstElement *element) {
			tail.push_back(element);
			return element != nullptr;
		};
		if (isVideo)
		{
			if (!addTail(makeElement("queue")))
			{
				elements.insert(elements.end(), tail.begin(), tail.end());
				return discard();
			}
			if (m_options.videoConvert && !addTail(makeElement("videoconvert")))
			{
				elements.insert(elements.end(), tail.begin(), tail.end());
				return discard();
			}
			GstElement *balance = gst_element_factory_make("videobalance",
			                                               nullptr);
			if (balance)
			{
				stream.balance = balance;
				tail.push_back(balance);
			}
			stream.sink = createSink(stream);
			stream.sinkName = stream.sink
			                      ? sinkFactoryNames(stream.sink)
			                      : std::string{};
			if (!addTail(stream.sink))
			{
				elements.insert(elements.end(), tail.begin(), tail.end());
				return discard();
			}
		}
		else if (isAudio)
		{
			if (!addTail(makeElement("queue")) ||
			    !addTail(makeElement("audioconvert")) ||
			    !addTail(makeElement("audioresample")))
			{
				elements.insert(elements.end(), tail.begin(), tail.end());
				return discard();
			}
			stream.volume = makeElement("volume");
			if (!addTail(stream.volume))
			{
				elements.insert(elements.end(), tail.begin(), tail.end());
				return discard();
			}
			stream.sink = createSink(stream);
			stream.sinkName = stream.sink
			                      ? sinkFactoryNames(stream.sink)
			                      : std::string{};
			if (!addTail(stream.sink))
			{
				elements.insert(elements.end(), tail.begin(), tail.end());
				return discard();
			}
		}
		else
		{
			stream.sink = makeElement("fakesink");
			stream.sinkName = "fakesink";
			if (!addTail(stream.sink))
			{
				elements.insert(elements.end(), tail.begin(), tail.end());
				return discard();
			}
			g_object_set(stream.sink, "sync", TRUE, "async", FALSE, nullptr);
		}
		elements.insert(elements.end(), tail.begin(), tail.end());

		configureAppSrc(stream, appsrc);
		configureSink(stream.sink);
		stream.appsrc = appsrc;
		stream.tailHead = tail.front();

		for (GstElement *element : elements)
		{
			gst_bin_add(GST_BIN(m_pipeline), element);
		}
		GstElement *inputTail = parser ? parser : decoder;
		bool linked = gst_element_link(appsrc, inputTail ? inputTail
		                                                  : tail.front());
		if (linked && parser && decoder)
		{
			linked = gst_element_link(parser, decoder);
		}
		if (linked && explicitDecoder)
		{
			configureDecoder(stream.id, decoder);
			linked = gst_element_link(decoder, tail.front());
		}
		else if (linked && decoder && !explicitDecoder)
		{
			g_signal_connect(decoder, "pad-added",
			                 G_CALLBACK(
								 &GstReferencePipeline::onDecodedPad),
			                 &stream);
			// The handlers keep their own copy of the source identity: decodebin
			// also emits deep-element-removed while the pipeline is disposed,
			// after the Stream is gone.
			auto deleteTag = [](gpointer tag, GClosure *) { delete static_cast<DecoderTag *>(tag); };
			g_signal_connect_data(decoder, "deep-element-added",
			                      G_CALLBACK(+[](GstBin *, GstBin *, GstElement *element, gpointer user) {
				                      const auto *tag = static_cast<DecoderTag *>(user);
				                      RREF_LOG("DIAG sourceId=%d (%s) decodebin added %s", tag->id,
				                               toString(tag->type), GST_ELEMENT_NAME(element)); // TEMPORARY DIAG
				                      configureDecoder(tag->id, element);
			                      }),
			                      new DecoderTag{stream.id, stream.type}, deleteTag, GConnectFlags{});
			// TEMPORARY DIAG: decodebin removes an element when plugging it fails.
			g_signal_connect_data(decoder, "deep-element-removed",
			                      G_CALLBACK(+[](GstBin *, GstBin *, GstElement *element, gpointer user) {
				                      const auto *tag = static_cast<DecoderTag *>(user);
				                      RREF_LOG("DIAG sourceId=%d (%s) decodebin removed %s", tag->id,
				                               toString(tag->type), GST_ELEMENT_NAME(element));
			                      }),
			                      new DecoderTag{stream.id, stream.type}, deleteTag, GConnectFlags{});
		}
		for (size_t i = 0; linked && i + 1 < tail.size(); ++i)
		{
			linked = gst_element_link(tail[i], tail[i + 1]);
		}
		if (!linked)
		{
			RREF_LOG("attachSource: failed to link %s branch",
			         toString(stream.type));
			for (GstElement *element : elements)
			{
				gst_bin_remove(GST_BIN(m_pipeline), element);
			}
			stream.appsrc = nullptr;
			stream.tailHead = nullptr;
			stream.volume = nullptr;
			stream.balance = nullptr;
			stream.sink = nullptr;
			return false;
		}

		addSinkProbes(stream);
		applyMuteLocked(stream);
		if (stream.volume)
		{
			g_object_set(stream.volume, "volume", m_volume, nullptr);
		}
		if (GST_STATE(m_pipeline) > GST_STATE_NULL)
		{
			for (GstElement *element : elements)
			{
				gst_element_sync_state_with_parent(element);
			}
		}
		return true;
	}

	bool buildPlaybinBranch(Stream &stream)
	{
		const bool isVideo = stream.type == MediaSourceType::VIDEO;
		GstElement *playbin =
			gst_element_factory_make("playbin",
			                         isVideo ? "rialto-ref-video"
			                                 : "rialto-ref-audio");
		stream.sink = createSink(stream);
		if (!playbin || !stream.sink)
		{
			RREF_LOG("playbin or sink unavailable for %s branch",
			         toString(stream.type));
			if (playbin)
			{
				gst_object_unref(playbin);
			}
			if (stream.sink)
			{
				gst_object_unref(stream.sink);
			}
			return false;
		}
		stream.sinkName = sinkFactoryNames(stream.sink);
		stream.decoderName = "playbin";
		stream.playbin = playbin;
		configureSink(stream.sink);
		if (m_options.useRialtoMseSinks && isVideo)
		{
			setIfPresent(stream.sink, "has-drm", FALSE);
		}

		constexpr gint kPlaybinFlags =
			0x01 | 0x02 | 0x10 | 0x20 | 0x40;
		g_object_set(playbin, isVideo ? "video-sink" : "audio-sink",
		             stream.sink, "flags", kPlaybinFlags, "uri", "appsrc://",
		             nullptr);
		// playbin takes its own reference to the sink; drop our floating
		// construction reference (or the final non-floating reference).
		gst_object_unref(gst_object_ref_sink(stream.sink));
		g_signal_connect(
			playbin, "source-setup",
			G_CALLBACK(&GstReferencePipeline::onSourceSetup), &stream);
		gst_bin_add(GST_BIN(m_pipeline), playbin);
		addSinkProbes(stream);

		if (GST_STATE(m_pipeline) > GST_STATE_NULL)
		{
			gst_element_sync_state_with_parent(playbin);
		}
		return true;
	}

	void addSinkProbes(Stream &stream)
	{
		GstPad *pad = gst_element_get_static_pad(stream.sink, "sink");
		if (!pad)
		{
			RREF_LOG("sourceId=%d sink has no static sink pad; rendered "
			         "timestamp probes disabled",
			         stream.id);
			return;
		}
		gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER,
		                  &GstReferencePipeline::onSinkBuffer, &stream,
		                  nullptr);
		if (stream.type == MediaSourceType::VIDEO)
		{
			gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
			                  &GstReferencePipeline::onSinkEvent, &stream,
			                  nullptr);
		}
		// TEMPORARY DIAG: trace EOS/segment/flush at each sink.
		gst_pad_add_probe(pad,
		                  static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM |
		                                               GST_PAD_PROBE_TYPE_EVENT_FLUSH),
		                  &GstReferencePipeline::onDiagEvent, &stream, nullptr);
		gst_object_unref(pad);
		if (GstElement *appsrc = stream.appsrc.load())
		{
			addAppSrcDiagProbe(stream, appsrc);
		}
	}

	// TEMPORARY DIAG: element states and pad task states, read without taking
	// element locks so it cannot block behind a stuck state change.
	static void dumpPipelineStates(GstElement *pipeline)
	{
		GstIterator *it = gst_bin_iterate_recurse(GST_BIN(pipeline));
		GValue item = G_VALUE_INIT;
		bool done = false;
		while (!done)
		{
			switch (gst_iterator_next(it, &item))
			{
				case GST_ITERATOR_OK:
				{
					GstElement *element = GST_ELEMENT(g_value_get_object(&item));
					RREF_LOG("DIAG dump element %s (%s) state=%s pending=%s next=%s return=%s",
					         GST_ELEMENT_NAME(element), G_OBJECT_TYPE_NAME(element),
					         gst_element_state_get_name(GST_STATE(element)),
					         gst_element_state_get_name(GST_STATE_PENDING(element)),
					         gst_element_state_get_name(GST_STATE_NEXT(element)),
					         gst_element_state_change_return_get_name(GST_STATE_RETURN(element)));
					for (GList *l = GST_ELEMENT_PADS(element); l; l = l->next)
					{
						GstPad *pad = GST_PAD(l->data);
						GstTask *task = GST_PAD_TASK(pad);
						GstPad *peer = GST_PAD_PEER(pad);
						GstObject *peerParent = peer ? GST_OBJECT_PARENT(peer) : nullptr;
						RREF_LOG("DIAG dump   pad %s:%s flushing=%d eos=%d task=%s peer=%s:%s", GST_ELEMENT_NAME(element),
						         GST_PAD_NAME(pad), GST_PAD_IS_FLUSHING(pad) ? 1 : 0, GST_PAD_IS_EOS(pad) ? 1 : 0,
						         !task ? "none"
						               : GST_TASK_STATE(task) == GST_TASK_STARTED ? "started"
						               : GST_TASK_STATE(task) == GST_TASK_PAUSED  ? "paused"
						                                                          : "stopped",
						         peerParent ? GST_OBJECT_NAME(peerParent) : "-", peer ? GST_PAD_NAME(peer) : "-");
					}
					if (GST_IS_BASE_SINK(element))
					{
						// Fields read directly (no locks): the clock entry the
						// streaming thread waits on and the time it targets.
						GstBaseSink *sink = GST_BASE_SINK(element);
						GstClockID clockId = sink->clock_id;
						GstClock *clock = GST_ELEMENT_CLOCK(element);
						const GstClockTime target = clockId ? gst_clock_id_get_time(clockId) : GST_CLOCK_TIME_NONE;
						const GstClockTime now = clock ? gst_clock_get_time(clock) : GST_CLOCK_TIME_NONE;
						// Entry status (GstClockReturn: 0 OK, 1 EARLY, 2 UNSCHEDULED,
						// 3 BUSY, ...) and signed target-now show whether the
						// streaming thread waits on a past target or a far-future one.
						const int status = clockId ? static_cast<int>(GST_CLOCK_ENTRY_STATUS(GST_CLOCK_ENTRY(clockId))) : -1;
						const double targetMinusNowS =
							(clockId && clock)
								? static_cast<double>(static_cast<int64_t>(target - now)) / GST_SECOND
								: 0.0;
						RREF_LOG("DIAG dump   sink %s clock_id=%p status=%d target-now=%.3fs target=%" G_GUINT64_FORMAT
						         " now=%" G_GUINT64_FORMAT " base_time=%" G_GUINT64_FORMAT " segment start=%" G_GUINT64_FORMAT
						         " stop=%" G_GUINT64_FORMAT " base=%" G_GUINT64_FORMAT " position=%" G_GUINT64_FORMAT
						         " sync=%d max-lateness=%" G_GINT64_FORMAT " clock=%s",
						         GST_ELEMENT_NAME(element), static_cast<void *>(clockId), status, targetMinusNowS, target,
						         now, GST_ELEMENT_CAST(element)->base_time, sink->segment.start, sink->segment.stop,
						         sink->segment.base, sink->segment.position, sink->sync ? 1 : 0,
						         sink->max_lateness, clock ? GST_OBJECT_NAME(clock) : "none");
					}
					g_value_reset(&item);
					break;
				}
				case GST_ITERATOR_RESYNC:
					gst_iterator_resync(it);
					break;
				default:
					done = true;
					break;
			}
		}
		g_value_unset(&item);
		gst_iterator_free(it);
	}

	// TEMPORARY DIAG: trace EOS/segment/flush leaving each appsrc.
	static void addAppSrcDiagProbe(Stream &stream, GstElement *appsrc)
	{
		GstPad *srcPad = gst_element_get_static_pad(appsrc, "src");
		if (!srcPad)
		{
			return;
		}
		gst_pad_add_probe(srcPad,
		                  static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM |
		                                               GST_PAD_PROBE_TYPE_EVENT_FLUSH),
		                  &GstReferencePipeline::onDiagEvent, &stream, nullptr);
		gst_object_unref(srcPad);
	}

	// TEMPORARY DIAG.
	static GstPadProbeReturn onDiagEvent(GstPad *pad, GstPadProbeInfo *info, gpointer user)
	{
		GstEvent *event = GST_PAD_PROBE_INFO_EVENT(info);
		if (!event)
		{
			return GST_PAD_PROBE_OK;
		}
		auto *stream = static_cast<Stream *>(user);
		GstElement *parent = GST_ELEMENT(gst_pad_get_parent(pad));
		const char *where = parent ? GST_ELEMENT_NAME(parent) : "?";
		switch (GST_EVENT_TYPE(event))
		{
			case GST_EVENT_EOS:
			case GST_EVENT_FLUSH_START:
			case GST_EVENT_STREAM_START:
				RREF_LOG("DIAG sourceId=%d (%s) %s at %s:%s", stream->id, toString(stream->type),
				         GST_EVENT_TYPE_NAME(event), where, GST_PAD_NAME(pad));
				break;
			case GST_EVENT_FLUSH_STOP:
			{
				gboolean resetTime = FALSE;
				gst_event_parse_flush_stop(event, &resetTime);
				RREF_LOG("DIAG sourceId=%d (%s) flush-stop reset=%d at %s:%s", stream->id,
				         toString(stream->type), resetTime, where, GST_PAD_NAME(pad));
				break;
			}
			case GST_EVENT_SEGMENT:
			{
				const GstSegment *segment = nullptr;
				gst_event_parse_segment(event, &segment);
				if (segment)
				{
					RREF_LOG("DIAG sourceId=%d (%s) segment start=%" GST_TIME_FORMAT
					         " time=%" GST_TIME_FORMAT " stop=%" GST_TIME_FORMAT
					         " rate=%f applied=%f at %s:%s",
					         stream->id, toString(stream->type), GST_TIME_ARGS(segment->start),
					         GST_TIME_ARGS(segment->time), GST_TIME_ARGS(segment->stop), segment->rate,
					         segment->applied_rate, where, GST_PAD_NAME(pad));
				}
				break;
			}
			default:
				break;
		}
		if (parent)
		{
			gst_object_unref(parent);
		}
		return GST_PAD_PROBE_OK;
	}

	void applyMuteLocked(Stream &stream)
	{
		if (stream.volume)
		{
			g_object_set(stream.volume, "mute", stream.muted ? TRUE : FALSE, nullptr);
		}
		if (stream.balance)
		{
			g_object_set(stream.balance, "brightness", stream.muted ? -1.0 : 0.0, "contrast", stream.muted ? 0.0 : 1.0,
			             nullptr);
		}
	}

	// ---- data flow --------------------------------------------------------

	Stream *findStreamLocked(int32_t id)
	{
		auto it = m_streams.find(id);
		return it == m_streams.end() ? nullptr : it->second.get();
	}

	Stream *findStreamByRequestLocked(uint32_t requestId)
	{
		for (auto &entry : m_streams)
		{
			if (requestId != 0 && entry.second->pendingRequestId == requestId)
			{
				return entry.second.get();
			}
		}
		return nullptr;
	}

	void issueRequestLocked(Stream &stream)
	{
		if (!m_allSourcesAttached || stream.removed || stream.eos || stream.pendingRequestId != 0 || !stream.needData)
		{
			return;
		}
		stream.pendingRequestId = m_nextRequestId++;
		if (m_nextRequestId == 0)
		{
			m_nextRequestId = 1;
		}
		const int32_t sourceId = stream.id;
		const uint32_t requestId = stream.pendingRequestId;
		RREF_VERBOSE("notifyNeedMediaData: sourceId=%d requestId=%u frames=%u", sourceId, requestId, kFramesPerRequest);
		notify([sourceId, requestId](IMediaPipelineClient &client) {
			client.notifyNeedMediaData(sourceId, kFramesPerRequest, requestId, nullptr);
		});
	}

	void scheduleRetryLocked(Stream &stream)
	{
		const int32_t sourceId = stream.id;
		const uint64_t generation = m_requestGeneration;
		m_worker.postDelayed(kNeedDataRetryDelay, [this, sourceId, generation]() {
			std::lock_guard<std::mutex> lock(m_mutex);
			Stream *retry = findStreamLocked(sourceId);
			if (retry && generation == m_requestGeneration)
			{
				issueRequestLocked(*retry);
			}
		});
	}

	void pushStagedLocked(Stream &stream)
	{
		// A source that never got a position would start its segment at 0 and
		// wait until its first PTS before presenting; anchor at the first PTS
		// seen instead, shared by all sources.
		static const bool strictPosition = [] {
			const char *value = std::getenv("RIALTO_REF_STRICT_POSITION");
			return value && std::strcmp(value, "1") == 0;
		}();
		if (!stream.segmentPushed && stream.initialPositions.empty() && !stream.staged.empty() && strictPosition)
		{
			RREF_LOG("sourceId=%d (%s): no position set before data (strict); segment starts at 0, first PTS %" PRId64,
			         stream.id, toString(stream.type), static_cast<int64_t>(GST_BUFFER_PTS(stream.staged.front().buffer)));
			stream.segmentPushed = true;
		}
		else if (!stream.segmentPushed && stream.initialPositions.empty() && !stream.staged.empty())
		{
			if (m_autoAnchorNs < 0)
			{
				m_autoAnchorNs = static_cast<int64_t>(GST_BUFFER_PTS(stream.staged.front().buffer));
				RREF_LOG("no position set before data; anchoring all sources at first PTS %" PRId64, m_autoAnchorNs);
			}
			stream.initialPositions.push_back(SegmentData{m_autoAnchorNs, true, 1.0, kUndefinedPosition});
		}

		for (const SegmentData &data : stream.initialPositions)
		{
			GstSegment segment;
			gst_segment_init(&segment, GST_FORMAT_TIME);
			if (!gst_segment_do_seek(&segment, m_rate, GST_FORMAT_TIME,
			                         data.resetTime ? GST_SEEK_FLAG_FLUSH : GST_SEEK_FLAG_NONE, GST_SEEK_TYPE_SET,
			                         static_cast<guint64>(data.position), GST_SEEK_TYPE_SET, data.stopPosition, nullptr))
			{
				RREF_LOG("sourceId=%d: invalid segment position %" PRId64, stream.id, data.position);
				continue;
			}
			segment.applied_rate = data.appliedRate;
			RREF_LOG("sourceId=%d (%s) new segment start=%" PRId64 " appliedRate=%f resetTime=%d", stream.id,
			         toString(stream.type), data.position, data.appliedRate, data.resetTime);
			GstCaps *caps = gst_app_src_get_caps(GST_APP_SRC(stream.appsrc.load()));
			GstSample *sample = gst_sample_new(nullptr, caps, &segment, nullptr);
			gst_app_src_push_sample(GST_APP_SRC(stream.appsrc.load()), sample);
			gst_sample_unref(sample);
			if (caps)
			{
				gst_caps_unref(caps);
			}
			stream.segmentPushed = true;
			stream.fedSinceFlush = true;
		}
		stream.initialPositions.clear();

		for (auto &sample : stream.staged)
		{
			stream.fedSinceFlush = true;
			if (sample.caps)
			{
				gst_app_src_set_caps(GST_APP_SRC(stream.appsrc.load()), sample.caps);
				gst_caps_take(&stream.caps, sample.caps);
			}
			gst_app_src_push_buffer(GST_APP_SRC(stream.appsrc.load()), sample.buffer);
		}
		stream.staged.clear();
	}

	void flushAppSrcLocked(Stream &stream, bool resetTime)
	{
		// Below PAUSED nothing is streaming, so there is nothing to flush. Unlike
		// the server, a pipeline still prerolling into PAUSED is flushed too, so
		// data pushed before the seek cannot be presented after it.
		if (!m_pipeline ||
		    (GST_STATE(m_pipeline) < GST_STATE_PAUSED && GST_STATE_PENDING(m_pipeline) < GST_STATE_PAUSED))
		{
			return;
		}
		GstElement *appsrc = stream.appsrc.load();
		if (!appsrc)
		{
			return;
		}
		// Like the server, which sends flush events only from PAUSED up: while
		// the pipeline prerolls, decodebin may still be autoplugging this
		// branch (it starts on the caps appsrc negotiates when its task
		// starts). A flush in that window fails the sticky events to the new
		// parser, so decodebin drops it, links the decoder straight to typefind
		// and never links the decoder output: the first push stops
		// "not-linked". With nothing fed since attach or the last flush there
		// is nothing to discard, so skip the flush.
		if (GST_STATE(m_pipeline) < GST_STATE_PAUSED && !stream.fedSinceFlush)
		{
			RREF_LOG("sourceId=%d (%s): nothing fed while prerolling; flush events skipped", stream.id,
			         toString(stream.type));
			stream.needData = true;
			return;
		}
		stream.fedSinceFlush = false;
		gst_element_send_event(appsrc, gst_event_new_flush_start());
		// Before GStreamer 1.24 appsrc clears its EOS flag only on a
		// FLUSH_STOP that reaches it through its pad, not one sent to the
		// element, so a source that had ended would end again as soon as it
		// restarted (the server's flushing pipeline seek clears it in
		// do_seek). Deliver one through the pad while the source is still
		// flushing and its task is paused; the element FLUSH_STOP below then
		// flushes downstream and restarts the task as before.
		if (GstPad *pad = gst_element_get_static_pad(appsrc, "src"))
		{
			gst_pad_send_event(pad, gst_event_new_flush_stop(FALSE));
			gst_object_unref(pad);
		}
		gst_element_send_event(appsrc,
		                       gst_event_new_flush_stop(resetTime ? TRUE
		                                                         : FALSE));
		// The appsrc queue is now empty, so it wants data again.
		stream.needData = true;
	}

	bool getPositionLocked(int64_t &position)
	{
		if (!m_pipeline)
		{
			return false;
		}
		// Until the first frame after a seek is presented, report the seek target.
		if (m_seekRenderPending && m_lastSeekPositionNs >= 0)
		{
			position = m_lastSeekPositionNs;
			return true;
		}
		gint64 value = -1;
		if (!gst_element_query_position(m_pipeline, GST_FORMAT_TIME, &value) || value < 0)
		{
			return false;
		}
		position = value;
		return true;
	}

	bool applyRateLocked(double rate)
	{
		if (m_options.rateChange == "instant_seek")
		{
			// The seek can wait on a streaming thread that needs m_mutex to
			// deliver data to the client, so execute it asynchronously.
			m_rate = rate;
			gst_element_call_async(
				m_pipeline,
				[](GstElement *pipeline, gpointer data) {
					const double requested = *static_cast<double *>(data);
					const bool ok = gst_element_seek(
						pipeline, requested, GST_FORMAT_TIME,
						GST_SEEK_FLAG_INSTANT_RATE_CHANGE,
						GST_SEEK_TYPE_NONE, 0, GST_SEEK_TYPE_NONE, 0);
					RREF_LOG("playback rate to %f via instant_seek: %s",
					         requested, ok ? "applied" : "failed");
				},
				new double(rate),
				[](gpointer data) {
					delete static_cast<double *>(data);
				});
			return true;
		}
		else if (m_options.rateChange == "custom_event")
		{
			GstStructure *structure =
				gst_structure_new("custom-instant-rate-change", "rate",
				                  G_TYPE_DOUBLE, rate, nullptr);
			const bool ok = gst_element_send_event(
				m_pipeline, gst_event_new_custom(
								GST_EVENT_CUSTOM_DOWNSTREAM_OOB, structure));
			RREF_LOG("playback rate to %f via custom_event: %s", rate,
			         ok ? "applied" : "failed");
			if (ok)
			{
				m_rate = rate;
			}
			return ok;
		}
		else
		{
			RREF_LOG("playback rate %.3f not applied (rateChange=none)",
			         rate);
			return false;
		}
	}

	// ---- state ------------------------------------------------------------

	bool requestState(GstState state)
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_targetState = state;
			if (state != GST_STATE_PLAYING)
			{
				m_isPlaying = false;
				++m_positionGeneration;
			}
			if (!m_allSourcesAttached)
			{
				// Applied by allSourcesAttached().
				return m_pipeline != nullptr;
			}
		}
		return changeState(state);
	}

	bool changeState(GstState state)
	{
		GstElement *pipeline = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			pipeline = m_pipeline ? GST_ELEMENT(gst_object_ref(m_pipeline)) : nullptr;
		}
		if (!pipeline)
		{
			return false;
		}
		const GstStateChangeReturn result = gst_element_set_state(pipeline, state);
		gst_object_unref(pipeline);
		if (result == GST_STATE_CHANGE_FAILURE)
		{
			RREF_LOG("state change to %s failed", gst_element_state_get_name(state));
			notifyState(PlaybackState::FAILURE);
			return false;
		}
		return true;
	}

	void teardownPipeline()
	{
		GstElement *pipeline = nullptr;
		GstBus *bus = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			pipeline = m_pipeline;
			bus = m_bus;
			m_pipeline = nullptr;
			m_bus = nullptr;
		}
		RREF_LOG("DIAG teardown: begin"); // TEMPORARY DIAG
		if (pipeline)
		{
			gst_element_set_state(pipeline, GST_STATE_NULL);
		}
		RREF_LOG("DIAG teardown: pipeline NULL"); // TEMPORARY DIAG
		if (bus)
		{
			gst_bus_set_sync_handler(bus, nullptr, nullptr, nullptr);
			gst_object_unref(bus);
		}
		// The worker may still hold queued tasks that touch streams; stop it
		// before the streams go.
		m_worker.stop();
		RREF_LOG("DIAG teardown: worker stopped"); // TEMPORARY DIAG
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_streams.clear();
		}
		if (pipeline)
		{
			gst_object_unref(pipeline);
		}
	}

	// ---- bus --------------------------------------------------------------

	static GstBusSyncReply onBusSync(GstBus *, GstMessage *message, gpointer user)
	{
		auto *self = static_cast<GstReferencePipeline *>(user);
		if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS)
		{
			RREF_LOG("DIAG bus EOS from %s (queued to worker)", GST_OBJECT_NAME(GST_MESSAGE_SRC(message))); // TEMPORARY DIAG
		}
		std::shared_ptr<GstMessage> held(message, [](GstMessage *m) { gst_message_unref(m); });
		self->m_worker.post([self, held]() { self->handleMessage(held.get()); });
		return GST_BUS_DROP;
	}

	void handleMessage(GstMessage *message)
	{
		switch (GST_MESSAGE_TYPE(message))
		{
			case GST_MESSAGE_STATE_CHANGED:
				handleStateChanged(message);
				break;
			case GST_MESSAGE_EOS:
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				RREF_LOG("DIAG handling bus EOS notified=%d", m_eosNotified); // TEMPORARY DIAG
				if (!m_eosNotified)
				{
					m_eosNotified = true;
					notifyState(PlaybackState::END_OF_STREAM);
				}
				break;
			}
			case GST_MESSAGE_ERROR:
				handleError(message);
				break;
			case GST_MESSAGE_WARNING:
			{
				GError *error = nullptr;
				gchar *debug = nullptr;
				gst_message_parse_warning(message, &error, &debug);
				RREF_LOG("warning from %s: %s", GST_OBJECT_NAME(GST_MESSAGE_SRC(message)),
				         error ? error->message : "unknown");
				g_clear_error(&error);
				g_free(debug);
				break;
			}
			case GST_MESSAGE_QOS:
			{
				guint64 processed = 0;
				guint64 dropped = 0;
				GstFormat format;
				gst_message_parse_qos_stats(message, &format, &processed, &dropped);
				int32_t sourceId = -1;
				{
					std::lock_guard<std::mutex> lock(m_mutex);
					sourceId = sourceOfLocked(GST_MESSAGE_SRC(message));
				}
				if (sourceId >= 0)
				{
					notify([sourceId, processed, dropped](IMediaPipelineClient &client) {
						client.notifyQos(sourceId, QosInfo{processed, dropped});
					});
				}
				break;
			}
			case GST_MESSAGE_LATENCY:
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				if (m_pipeline)
				{
					gst_bin_recalculate_latency(GST_BIN(m_pipeline));
				}
				break;
			}
			default:
				break;
		}
	}

	void handleStateChanged(GstMessage *message)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_pipeline || GST_MESSAGE_SRC(message) != GST_OBJECT(m_pipeline))
		{
			return;
		}
		GstState oldState;
		GstState newState;
		GstState pending;
		gst_message_parse_state_changed(message, &oldState, &newState, &pending);
		RREF_LOG("pipeline state %s -> %s (pending %s)", gst_element_state_get_name(oldState),
		         gst_element_state_get_name(newState), gst_element_state_get_name(pending));
		if (newState == GST_STATE_PAUSED && pending != GST_STATE_PAUSED)
		{
			// As the server: a PAUSED with PAUSED pending is a re-preroll after a flush.
			m_isPlaying = false;
			++m_positionGeneration;
			notifyState(PlaybackState::PAUSED);
		}
		else if (newState == GST_STATE_PLAYING)
		{
			m_isPlaying = true;
			notifyState(PlaybackState::PLAYING);
			if (m_pendingRate > 0.0)
			{
				const double rate = m_pendingRate;
				m_pendingRate = 0.0;
				if (rate != m_rate)
				{
					applyRateLocked(rate);
				}
			}
			schedulePositionReportLocked(++m_positionGeneration);
		}
	}

	void handleError(GstMessage *message)
	{
		GError *error = nullptr;
		gchar *debug = nullptr;
		gst_message_parse_error(message, &error, &debug);
		const bool streamError = error && error->domain == GST_STREAM_ERROR;
		RREF_LOG("error from %s: %s (%s)", GST_OBJECT_NAME(GST_MESSAGE_SRC(message)), error ? error->message : "unknown",
		         debug ? debug : "");
		g_clear_error(&error);
		g_free(debug);
		if (m_pipeline)
		{
			dumpPipelineStates(m_pipeline); // TEMPORARY DIAG: pad links at the time of the error
		}

		std::lock_guard<std::mutex> lock(m_mutex);
		bool allEos = !m_streams.empty();
		for (auto &entry : m_streams)
		{
			if (!entry.second->removed && entry.second->type != MediaSourceType::SUBTITLE && !entry.second->eos)
			{
				allEos = false;
			}
		}
		// As the server: a stream error once every source has ended is reported as EOS.
		if (streamError && allEos)
		{
			if (!m_eosNotified)
			{
				m_eosNotified = true;
				notifyState(PlaybackState::END_OF_STREAM);
			}
			return;
		}
		notifyState(PlaybackState::FAILURE);
	}

	int32_t sourceOfLocked(GstObject *object)
	{
		for (auto &entry : m_streams)
		{
			for (GstObject *o = object; o; o = GST_OBJECT_PARENT(o))
			{
				if (o == GST_OBJECT(entry.second->sink))
				{
					return entry.first;
				}
			}
		}
		return -1;
	}

	void schedulePositionReportLocked(uint64_t generation)
	{
		m_worker.postDelayed(kPositionReportInterval, [this, generation]() {
			std::lock_guard<std::mutex> lock(m_mutex);
			if (generation != m_positionGeneration || !m_isPlaying)
			{
				return;
			}
			int64_t position = 0;
			if (getPositionLocked(position))
			{
				notify([position](IMediaPipelineClient &client) { client.notifyPosition(position); });
			}
			schedulePositionReportLocked(generation);
		});
	}

	// ---- streaming-thread callbacks (must not take m_mutex) ---------------

	static void onSourceSetup(GstElement *, GstElement *source, gpointer user)
	{
		auto *stream = static_cast<Stream *>(user);
		if (!GST_IS_APP_SRC(source))
		{
			RREF_LOG("playbin source is %s, not appsrc",
			         GST_OBJECT_NAME(source));
			return;
		}
		stream->owner->configureAppSrc(*stream, source);
		GstElement *held = GST_ELEMENT(gst_object_ref(source));
		GstElement *old = stream->appsrc.exchange(held);
		if (old)
		{
			gst_object_unref(old);
		}
		stream->ownsAppsrcRef = true;
		addAppSrcDiagProbe(*stream, source); // TEMPORARY DIAG
		RREF_LOG("source-setup %s for sourceId=%d",
		         GST_OBJECT_NAME(source), stream->id);
	}

	static void onNeedData(GstAppSrc *, guint, gpointer user)
	{
		auto *stream = static_cast<Stream *>(user);
		if (stream->needData.exchange(true))
		{
			return;
		}
		GstReferencePipeline *self = stream->owner;
		self->m_worker.post([self, stream]() {
			std::lock_guard<std::mutex> lock(self->m_mutex);
			self->issueRequestLocked(*stream);
		});
	}

	static void onEnoughData(GstAppSrc *, gpointer user) { static_cast<Stream *>(user)->needData = false; }

	static gboolean onSeekData(GstAppSrc *, guint64, gpointer)
	{
		// Seeks are driven through setPosition(); accept so upstream events
		// such as an instant rate change are not refused.
		return TRUE;
	}

	static void onDecodedPad(GstElement *, GstPad *pad, gpointer user)
	{
		auto *stream = static_cast<Stream *>(user);
		// TEMPORARY DIAG: L2 5010_4 (run 51130289606) failed with appsrc
		// "not-linked" and no "decoder output" line for the audio source.
		GstCaps *padCaps = gst_pad_get_current_caps(pad);
		gchar *capsText = padCaps ? gst_caps_to_string(padCaps) : nullptr;
		RREF_LOG("DIAG sourceId=%d (%s) decoder pad-added %s caps=%s", stream->id, toString(stream->type),
		         GST_PAD_NAME(pad), capsText ? capsText : "(none)");
		g_free(capsText);
		if (padCaps)
		{
			gst_caps_unref(padCaps);
		}
		GstPad *sinkPad = gst_element_get_static_pad(stream->tailHead, "sink");
		if (!sinkPad)
		{
			RREF_LOG("DIAG sourceId=%d decoder output not linked: tail has no sink pad", stream->id); // TEMPORARY DIAG
			return;
		}
		if (!gst_pad_is_linked(sinkPad))
		{
			const GstPadLinkReturn result = gst_pad_link(pad, sinkPad);
			RREF_LOG("sourceId=%d decoder output %s", stream->id,
			         result == GST_PAD_LINK_OK ? "linked" : gst_pad_link_get_name(result));
		}
		else
		{
			RREF_LOG("DIAG sourceId=%d decoder output not linked: tail sink pad already linked", stream->id); // TEMPORARY DIAG
		}
		gst_object_unref(sinkPad);
	}

	static GstPadProbeReturn onSinkBuffer(GstPad *, GstPadProbeInfo *info, gpointer user)
	{
		auto *stream = static_cast<Stream *>(user);
		if (GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER(info); buffer && GST_BUFFER_PTS_IS_VALID(buffer))
		{
			stream->lastSinkTimestampNs = static_cast<int64_t>(GST_BUFFER_PTS(buffer));
		}
		stream->lastSinkMonotonicUs = g_get_monotonic_time(); // TEMPORARY DIAG
		if (stream->type == MediaSourceType::SUBTITLE)
		{
			GstReferencePipeline *self = stream->owner;
			const uint64_t generation = self->m_flushGeneration;
			self->m_worker.post([self, generation]() {
				std::lock_guard<std::mutex> lock(self->m_mutex);
				if (generation != self->m_flushGeneration)
				{
					return;
				}
				const bool hasAudioVideo = std::any_of(
					self->m_streams.begin(), self->m_streams.end(), [](const auto &entry) {
						const Stream &candidate = *entry.second;
						return !candidate.removed && candidate.type != MediaSourceType::SUBTITLE;
					});
				if (!hasAudioVideo)
				{
					self->m_seekRenderPending = false;
				}
			});
			return GST_PAD_PROBE_OK;
		}
		if (stream->type != MediaSourceType::SUBTITLE && !stream->firstFrameReported.exchange(true))
		{
			GstReferencePipeline *self = stream->owner;
			const int32_t sourceId = stream->id;
			const uint64_t generation = self->m_flushGeneration;
			self->m_worker.post([self, generation]() {
				std::lock_guard<std::mutex> lock(self->m_mutex);
				// A frame from before a later seek does not end that seek.
				if (generation == self->m_flushGeneration)
				{
					self->m_seekRenderPending = false;
				}
			});
			RREF_LOG("first frame at sink for sourceId=%d", sourceId);
			self->notify([sourceId](IMediaPipelineClient &client) { client.notifyFirstFrameReceived(sourceId); });
		}
		return GST_PAD_PROBE_OK;
	}

	static GstPadProbeReturn onSinkEvent(GstPad *, GstPadProbeInfo *info, gpointer user)
	{
		GstEvent *event = GST_PAD_PROBE_INFO_EVENT(info);
		if (!event || GST_EVENT_TYPE(event) != GST_EVENT_CAPS)
		{
			return GST_PAD_PROBE_OK;
		}
		GstCaps *caps = nullptr;
		gst_event_parse_caps(event, &caps);
		const GstStructure *structure = caps ? gst_caps_get_structure(caps, 0) : nullptr;
		int width = 0;
		int height = 0;
		if (structure && gst_structure_get_int(structure, "width", &width) &&
		    gst_structure_get_int(structure, "height", &height))
		{
			int parN = 1;
			int parD = 1;
			gst_structure_get_fraction(structure, "pixel-aspect-ratio", &parN, &parD);
			const double aspect = parD ? static_cast<double>(parN) / parD : 1.0;
			auto *stream = static_cast<Stream *>(user);
			stream->owner->notify([width, height, aspect](IMediaPipelineClient &client) {
				client.notifyNativeSize(static_cast<uint32_t>(width), static_cast<uint32_t>(height), aspect);
			});
		}
		return GST_PAD_PROBE_OK;
	}

	// ---- members ------------------------------------------------------------

	std::weak_ptr<IMediaPipelineClient> m_client;
	const PipelineOptions m_options;

	std::mutex m_mutex;
	GstElement *m_pipeline{nullptr};
	GstBus *m_bus{nullptr};
	std::map<int32_t, std::unique_ptr<Stream>> m_streams;
	int32_t m_nextSourceId{1};
	uint32_t m_nextRequestId{1};
	uint64_t m_requestGeneration{0};
	bool m_allSourcesAttached{false};
	GstState m_targetState{GST_STATE_PAUSED};
	bool m_isPlaying{false};
	uint64_t m_positionGeneration{0};
	bool m_eosNotified{false};
	double m_rate{1.0};
	double m_pendingRate{0.0};
	double m_volume{1.0};
	int64_t m_lastSeekPositionNs{-1};
	bool m_seekRenderPending{false};
	// Bumped after every flush; read by streaming threads.
	std::atomic<uint64_t> m_flushGeneration{0};
	int64_t m_autoAnchorNs{-1};
	std::map<int32_t, bool> m_immediateOutput;
	std::string m_textTrackIdentifier;
	std::atomic<bool> m_sync{true};
	std::atomic<int32_t> m_streamSyncMode{0};
	std::atomic<uint32_t> m_bufferingLimitMs{kInvalidLimitBuffering};
	std::atomic<bool> m_useBuffering{false};

	// Declared last: destroyed first, after their threads are stopped.
	Executor m_events;
	Executor m_worker;
};

class GstReferencePipelineFactory final : public IMediaPipelineFactory
{
public:
	explicit GstReferencePipelineFactory(const PipelineOptions &options) : m_options(options) {}

	std::unique_ptr<IMediaPipeline> createMediaPipeline(std::weak_ptr<IMediaPipelineClient> client,
	                                                    const VideoRequirements &videoRequirements) const override
	{
		return createGstMediaPipeline(std::move(client), videoRequirements, m_options);
	}

private:
	const PipelineOptions m_options;
};

} // namespace

bool ensureGstInitialized(int *argc, char ***argv, std::string &error)
{
	std::lock_guard<std::mutex> lock(gInitMutex);
	if (!gInitOrigin.empty())
	{
		return true;
	}
	// An embedding host such as WPE may already own process-global GStreamer.
	if (gst_is_initialized())
	{
		gInitOrigin = "host";
		error.clear();
		return true;
	}
	GError *gerror = nullptr;
	if (!gst_init_check(argc, argv, &gerror))
	{
		error = std::string("GStreamer initialisation failed: ") +
		        (gerror && gerror->message ? gerror->message : "unknown error");
		g_clear_error(&gerror);
		RREF_LOG("%s", error.c_str());
		return false;
	}
	// GStreamer is shared by all pipelines and the host; never deinitialise it.
	gInitOrigin = "rialto-reference";
	error.clear();
	RREF_LOG("GStreamer initialised by rialto-reference");
	return true;
}

std::unique_ptr<IMediaPipeline> createGstMediaPipeline(std::weak_ptr<IMediaPipelineClient> client,
                                                       const VideoRequirements &videoRequirements,
                                                       const PipelineOptions &options)
{
	if (options.rateChange != "instant_seek" &&
	    options.rateChange != "custom_event" &&
	    options.rateChange != "none")
	{
		RREF_LOG("invalid rateChange '%s'", options.rateChange.c_str());
		return nullptr;
	}
	std::string error;
	if (!ensureGstInitialized(nullptr, nullptr, error))
	{
		return nullptr;
	}
	return std::make_unique<GstReferencePipeline>(std::move(client), videoRequirements, options);
}

std::shared_ptr<IMediaPipelineFactory> createGstMediaPipelineFactory(const PipelineOptions &options)
{
	return std::make_shared<GstReferencePipelineFactory>(options);
}

int runPlatformMain(int argc, char **argv,
                    int (*body)(int, char **, void *), void *user)
{
	std::string error;
	if (!ensureGstInitialized(&argc, &argv, error))
	{
		std::fprintf(stderr, "%s\n", error.c_str());
		return 1;
	}
	#if defined(__APPLE__)
	return gst_macos_main(reinterpret_cast<GstMainFunc>(body), argc, argv,
	                      user);
	#else
	return body(argc, argv, user);
	#endif
}

} // namespace rialto_reference
