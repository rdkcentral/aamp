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
 * @file GstReferencePipelineTestCases.cpp
 * @brief Regression tests for GstReferencePipeline flushing seeks and rate
 *        changes, run against real GStreamer.
 *
 * Audio is raw PCM so no decoder plugin is needed. The audio sink is a test
 * element registered in-process (selected through RIALTO_REF_AUDIO_SINK) that
 * records what reaches it. Tests skip when GStreamer cannot be initialised
 * or a required element is missing.
 */

#include <gtest/gtest.h>

#include "IMediaPipeline.h"
#include "IMediaPipelineClient.h"
#include "rialto-reference/GstReferencePipeline.h"

#include <gst/base/gstbasesink.h>
#include <gst/gst.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace firebolt::rialto;

namespace
{

constexpr auto kTimeout = std::chrono::seconds(5);
constexpr int64_t kFrameNs = 20'000'000;
constexpr int kSampleRate = 48000;
constexpr int64_t kSeekTargetNs = 5'000'000'000;
constexpr int64_t kStalePtsNs = 1'000'000'000'000;
constexpr size_t kFramesPerAnswer = 5;

// ---------------------------------------------------------------------------
// Recording sink
// ---------------------------------------------------------------------------

struct SinkEntry
{
	enum Kind
	{
		BUFFER,
		PREROLL,
		FLUSH_STOP,
		CAPS,
		SEGMENT,
		INSTANT_RATE
	};
	Kind kind;
	int64_t value;
	double rate;
};

struct SinkRecorder
{
	std::mutex mutex;
	std::condition_variable cv;
	std::vector<SinkEntry> entries;
	bool holdPreroll{false};
	bool unlocked{false};
	GstElement *sink{nullptr}; // latest test sink instance, not owned

	void add(SinkEntry entry)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			entries.push_back(entry);
		}
		cv.notify_all();
	}

	void reset()
	{
		std::lock_guard<std::mutex> lock(mutex);
		entries.clear();
		holdPreroll = false;
		unlocked = false;
	}

	std::vector<SinkEntry> snapshot()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return entries;
	}

	template <typename Pred> bool waitFor(Pred pred)
	{
		std::unique_lock<std::mutex> lock(mutex);
		return cv.wait_for(lock, kTimeout, [&] { return pred(entries); });
	}
};

SinkRecorder &sinkRecorder()
{
	static SinkRecorder recorder;
	return recorder;
}

struct RrefTestSink
{
	GstBaseSink parent;
};

struct RrefTestSinkClass
{
	GstBaseSinkClass parent_class;
};

GType rref_test_sink_get_type();
G_DEFINE_TYPE(RrefTestSink, rref_test_sink, GST_TYPE_BASE_SINK)

GstStaticPadTemplate gSinkTemplate = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

GstFlowReturn rrefTestSinkPreroll(GstBaseSink *, GstBuffer *buffer)
{
	SinkRecorder &recorder = sinkRecorder();
	recorder.add({SinkEntry::PREROLL, static_cast<int64_t>(GST_BUFFER_PTS(buffer)), 0.0});
	std::unique_lock<std::mutex> lock(recorder.mutex);
	recorder.cv.wait(lock, [&] { return !recorder.holdPreroll || recorder.unlocked; });
	return recorder.unlocked ? GST_FLOW_FLUSHING : GST_FLOW_OK;
}

GstFlowReturn rrefTestSinkRender(GstBaseSink *, GstBuffer *)
{
	return GST_FLOW_OK;
}

GstPadProbeReturn rrefTestSinkBufferProbe(GstPad *, GstPadProbeInfo *info, gpointer)
{
	GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER(info);
	sinkRecorder().add({SinkEntry::BUFFER, static_cast<int64_t>(GST_BUFFER_PTS(buffer)), 0.0});
	return GST_PAD_PROBE_OK;
}

gboolean rrefTestSinkUnlock(GstBaseSink *)
{
	SinkRecorder &recorder = sinkRecorder();
	{
		std::lock_guard<std::mutex> lock(recorder.mutex);
		recorder.unlocked = true;
	}
	recorder.cv.notify_all();
	return TRUE;
}

gboolean rrefTestSinkUnlockStop(GstBaseSink *)
{
	std::lock_guard<std::mutex> lock(sinkRecorder().mutex);
	sinkRecorder().unlocked = false;
	return TRUE;
}

GstPadProbeReturn rrefTestSinkEventProbe(GstPad *, GstPadProbeInfo *info, gpointer)
{
	GstEvent *event = GST_PAD_PROBE_INFO_EVENT(info);
	SinkRecorder &recorder = sinkRecorder();
	switch (GST_EVENT_TYPE(event))
	{
		case GST_EVENT_FLUSH_STOP:
			recorder.add({SinkEntry::FLUSH_STOP, 0, 0.0});
			break;
		case GST_EVENT_CAPS:
		{
			GstCaps *caps = nullptr;
			gst_event_parse_caps(event, &caps);
			int rate = 0;
			if (caps && gst_caps_get_size(caps) > 0)
			{
				gst_structure_get_int(gst_caps_get_structure(caps, 0), "rate", &rate);
			}
			recorder.add({SinkEntry::CAPS, rate, 0.0});
			break;
		}
		case GST_EVENT_SEGMENT:
		{
			const GstSegment *segment = nullptr;
			gst_event_parse_segment(event, &segment);
			recorder.add({SinkEntry::SEGMENT, static_cast<int64_t>(segment->start), segment->rate});
			break;
		}
		case GST_EVENT_SEEK:
		{
			gdouble rate = 1.0;
			GstSeekFlags flags = GST_SEEK_FLAG_NONE;
			gst_event_parse_seek(event, &rate, nullptr, &flags, nullptr, nullptr, nullptr, nullptr);
			if (flags & GST_SEEK_FLAG_INSTANT_RATE_CHANGE)
			{
				recorder.add({SinkEntry::INSTANT_RATE, 0, rate});
			}
			break;
		}
		default:
			break;
	}
	return GST_PAD_PROBE_OK;
}

void rref_test_sink_class_init(RrefTestSinkClass *klass)
{
	GstElementClass *elementClass = GST_ELEMENT_CLASS(klass);
	gst_element_class_add_static_pad_template(elementClass, &gSinkTemplate);
	gst_element_class_set_static_metadata(elementClass, "Rialto reference test sink", "Sink",
	                                      "Records buffers and events for tests", "RDK");
	GstBaseSinkClass *baseClass = GST_BASE_SINK_CLASS(klass);
	baseClass->preroll = rrefTestSinkPreroll;
	baseClass->render = rrefTestSinkRender;
	baseClass->unlock = rrefTestSinkUnlock;
	baseClass->unlock_stop = rrefTestSinkUnlockStop;
}

void rref_test_sink_init(RrefTestSink *sink)
{
	sinkRecorder().sink = GST_ELEMENT(sink);
	gst_base_sink_set_sync(GST_BASE_SINK(sink), TRUE);
	gst_pad_add_probe(GST_BASE_SINK_PAD(sink),
	                  static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_UPSTREAM |
	                                               GST_PAD_PROBE_TYPE_EVENT_FLUSH),
	                  rrefTestSinkEventProbe, nullptr, nullptr);
	gst_pad_add_probe(GST_BASE_SINK_PAD(sink), GST_PAD_PROBE_TYPE_BUFFER, rrefTestSinkBufferProbe, nullptr, nullptr);
}

// ---------------------------------------------------------------------------
// Recording client
// ---------------------------------------------------------------------------

struct NeedData
{
	int32_t sourceId;
	uint32_t requestId;
};

class RecordingClient : public IMediaPipelineClient
{
public:
	void notifyPlaybackState(PlaybackState state) override
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_log.push_back(stateName(state));
		}
		m_cv.notify_all();
	}

	void notifyNeedMediaData(int32_t sourceId, size_t, uint32_t needDataRequestId,
	                         const std::shared_ptr<MediaPlayerShmInfo> &) override
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_log.push_back("NEED:" + std::to_string(needDataRequestId));
			m_requests.push_back({sourceId, needDataRequestId});
		}
		m_cv.notify_all();
	}

	void notifyDuration(int64_t) override {}
	void notifyPosition(int64_t) override {}
	void notifyNativeSize(uint32_t, uint32_t, double) override {}
	void notifyNetworkState(NetworkState) override {}
	void notifyVideoData(bool) override {}
	void notifyAudioData(bool) override {}
	void notifyCancelNeedMediaData(int32_t) override {}
	void notifyQos(int32_t, const QosInfo &) override {}
	void notifyBufferUnderflow(int32_t) override {}
	void notifyFirstFrameReceived(int32_t) override {}
	void notifyPlaybackError(int32_t, PlaybackError) override {}
	void notifySourceFlushed(int32_t) override {}
	void notifyPlaybackInfo(const PlaybackInfo &) override {}

	bool nextRequest(NeedData &request, std::chrono::milliseconds timeout)
	{
		std::unique_lock<std::mutex> lock(m_mutex);
		if (!m_cv.wait_for(lock, timeout, [this] { return !m_requests.empty(); }))
		{
			return false;
		}
		request = m_requests.front();
		m_requests.pop_front();
		return true;
	}

	void dropQueuedRequests()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_requests.clear();
	}

	bool waitForState(const std::string &state)
	{
		std::unique_lock<std::mutex> lock(m_mutex);
		return m_cv.wait_for(lock, kTimeout,
		                     [&] { return std::find(m_log.begin(), m_log.end(), state) != m_log.end(); });
	}

	std::vector<std::string> log()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_log;
	}

private:
	static std::string stateName(PlaybackState state)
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

	std::mutex m_mutex;
	std::condition_variable m_cv;
	std::vector<std::string> m_log;
	std::deque<NeedData> m_requests;
};

size_t indexOf(const std::vector<std::string> &log, const std::string &entry, size_t from = 0)
{
	const auto it = std::find(log.begin() + std::min(from, log.size()), log.end(), entry);
	return it == log.end() ? std::string::npos : static_cast<size_t>(it - log.begin());
}

size_t lastFlushStop(const std::vector<SinkEntry> &entries)
{
	for (size_t i = entries.size(); i > 0; --i)
	{
		if (entries[i - 1].kind == SinkEntry::FLUSH_STOP)
		{
			return i - 1;
		}
	}
	return std::string::npos;
}

// Counts FLUSH_STOP events leaving every appsrc in the pipeline that holds the
// test sink.
bool countAppSrcFlushStops(std::atomic<int> &count)
{
	GstElement *top = sinkRecorder().sink ? GST_ELEMENT(gst_object_ref(sinkRecorder().sink)) : nullptr;
	while (top)
	{
		GstElement *parent = GST_ELEMENT(gst_element_get_parent(top));
		if (!parent)
		{
			break;
		}
		gst_object_unref(top);
		top = parent;
	}
	if (!top || !GST_IS_BIN(top))
	{
		if (top)
		{
			gst_object_unref(top);
		}
		return false;
	}
	bool found = false;
	GstIterator *it = gst_bin_iterate_recurse(GST_BIN(top));
	GValue item = G_VALUE_INIT;
	while (gst_iterator_next(it, &item) == GST_ITERATOR_OK)
	{
		GstElement *element = GST_ELEMENT(g_value_get_object(&item));
		GstElementFactory *factory = gst_element_get_factory(element);
		if (factory && g_strcmp0(GST_OBJECT_NAME(factory), "appsrc") == 0)
		{
			GstPad *pad = gst_element_get_static_pad(element, "src");
			gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_EVENT_FLUSH,
			                  [](GstPad *, GstPadProbeInfo *info, gpointer user) {
				                  if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_FLUSH_STOP)
				                  {
					                  ++*static_cast<std::atomic<int> *>(user);
				                  }
				                  return GST_PAD_PROBE_OK;
			                  },
			                  &count, nullptr);
			gst_object_unref(pad);
			found = true;
		}
		g_value_reset(&item);
	}
	g_value_unset(&item);
	gst_iterator_free(it);
	gst_object_unref(top);
	return found;
}

size_t countAfter(const std::vector<SinkEntry> &entries, size_t from, SinkEntry::Kind kind)
{
	return std::count_if(entries.begin() + std::min(from + 1, entries.size()), entries.end(),
	                     [kind](const SinkEntry &entry) { return entry.kind == kind; });
}

} // namespace

// ---------------------------------------------------------------------------
// Fixture
// ---------------------------------------------------------------------------

class GstReferencePipelineTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		if (!gst_is_initialized())
		{
			GError *error = nullptr;
			if (!gst_init_check(nullptr, nullptr, &error))
			{
				const std::string reason = error ? error->message : "unknown";
				g_clear_error(&error);
				GTEST_SKIP() << "GStreamer unavailable: " << reason;
			}
		}
		for (const char *factory : {"appsrc", "decodebin", "queue", "audioconvert", "audioresample", "volume"})
		{
			GstElementFactory *found = gst_element_factory_find(factory);
			if (!found)
			{
				GTEST_SKIP() << "GStreamer element '" << factory << "' unavailable";
			}
			gst_object_unref(found);
		}
		static const bool registered =
			gst_element_register(nullptr, "rreftestsink", GST_RANK_NONE, rref_test_sink_get_type());
		ASSERT_TRUE(registered);
		setenv("RIALTO_REF_AUDIO_SINK", "rreftestsink", 1);
		sinkRecorder().reset();

		m_client = std::make_shared<RecordingClient>();
		m_pipeline = rialto_reference::createGstMediaPipeline(m_client, VideoRequirements{});
		ASSERT_NE(m_pipeline, nullptr);
		ASSERT_TRUE(m_pipeline->load(MediaType::MSE, "", "", false));

		AudioConfig config;
		config.numberOfChannels = 1;
		config.sampleRate = kSampleRate;
		config.format = Format::S16LE;
		config.layout = Layout::INTERLEAVED;
		std::unique_ptr<IMediaPipeline::MediaSource> source =
			std::make_unique<IMediaPipeline::MediaSourceAudio>("audio/x-raw", false, config);
		ASSERT_TRUE(m_pipeline->attachSource(source));
		m_sourceId = source->getId();
	}

	void TearDown() override
	{
		if (m_pipeline)
		{
			{
				std::lock_guard<std::mutex> lock(sinkRecorder().mutex);
				sinkRecorder().holdPreroll = false;
			}
			sinkRecorder().cv.notify_all();
			m_pipeline->stop();
			m_pipeline.reset();
		}
		m_client.reset();
	}

	void answer(const NeedData &request, int64_t &ptsNs, int sampleRate = 0, bool complete = true)
	{
		const size_t bytes = static_cast<size_t>((sampleRate ? sampleRate : kSampleRate) / 50) * 2;
		std::vector<uint8_t> pcm(bytes, 0);
		for (size_t i = 0; i < kFramesPerAnswer; ++i)
		{
			std::unique_ptr<IMediaPipeline::MediaSegment> segment =
				std::make_unique<IMediaPipeline::MediaSegmentAudio>(request.sourceId, ptsNs, kFrameNs, sampleRate,
				                                                    sampleRate ? 1 : 0);
			segment->setData(static_cast<uint32_t>(pcm.size()), pcm.data());
			ASSERT_EQ(m_pipeline->addSegment(request.requestId, segment), AddSegmentStatus::OK);
			ptsNs += kFrameNs;
		}
		if (complete)
		{
			ASSERT_TRUE(m_pipeline->haveData(MediaSourceStatus::OK, request.requestId));
		}
	}

	bool feedUntil(const std::function<bool(const std::vector<SinkEntry> &)> &done, int64_t &ptsNs,
	               int sampleRate = 0)
	{
		const auto deadline = std::chrono::steady_clock::now() + kTimeout;
		while (std::chrono::steady_clock::now() < deadline)
		{
			if (done(sinkRecorder().snapshot()))
			{
				return true;
			}
			NeedData request{};
			if (m_client->nextRequest(request, std::chrono::milliseconds(20)))
			{
				answer(request, ptsNs, sampleRate);
			}
		}
		return done(sinkRecorder().snapshot());
	}

	void startPlaying(int64_t &ptsNs)
	{
		ASSERT_TRUE(m_pipeline->allSourcesAttached());
		bool async = false;
		ASSERT_TRUE(m_pipeline->play(async));
		ASSERT_TRUE(feedUntil(
			[](const std::vector<SinkEntry> &entries) {
				return std::count_if(entries.begin(), entries.end(),
				                     [](const SinkEntry &entry) { return entry.kind == SinkEntry::BUFFER; }) >= 3;
			},
			ptsNs));
		ASSERT_TRUE(m_client->waitForState("PLAYING"));
	}

	std::shared_ptr<RecordingClient> m_client;
	std::unique_ptr<IMediaPipeline> m_pipeline;
	int32_t m_sourceId{-1};
};

// ---------------------------------------------------------------------------
// Flushing seek while PLAYING
// ---------------------------------------------------------------------------

/**
 * @test A seek while PLAYING reports SEEKING then SEEK_DONE, and the data
 *       requests that follow are issued after SEEK_DONE.
 */
TEST_F(GstReferencePipelineTest, SetPositionWhilePlaying_NotifiesSeekingThenSeekDoneBeforeNewRequests)
{
	int64_t ptsNs = 0;
	startPlaying(ptsNs);

	m_client->dropQueuedRequests();
	ASSERT_TRUE(m_pipeline->setPosition(kSeekTargetNs));
	NeedData request{};
	ASSERT_TRUE(m_client->nextRequest(request, std::chrono::duration_cast<std::chrono::milliseconds>(kTimeout)));

	const auto log = m_client->log();
	const size_t seeking = indexOf(log, "SEEKING");
	const size_t seekDone = indexOf(log, "SEEK_DONE");
	const size_t postSeekRequest = indexOf(log, "NEED:" + std::to_string(request.requestId));
	ASSERT_NE(seeking, std::string::npos);
	ASSERT_NE(seekDone, std::string::npos);
	EXPECT_LT(seeking, seekDone);
	EXPECT_LT(seekDone, postSeekRequest);
}

/**
 * @test After a seek while PLAYING only post-seek data reaches the sink: a
 *       late answer to a request issued before the seek is discarded (it is
 *       stamped far beyond the target so segment clipping cannot hide it),
 *       and every buffer after the seek's flush is at or after the target.
 */
TEST_F(GstReferencePipelineTest, SetPositionWhilePlaying_OnlyPostSeekDataReachesSink)
{
	int64_t ptsNs = 0;
	startPlaying(ptsNs);

	NeedData preSeek{};
	ASSERT_TRUE(m_client->nextRequest(preSeek, std::chrono::duration_cast<std::chrono::milliseconds>(kTimeout)));
	ASSERT_TRUE(m_pipeline->setPosition(kSeekTargetNs));

	int64_t stalePts = kStalePtsNs;
	answer(preSeek, stalePts);

	int64_t postSeekPts = kSeekTargetNs;
	ASSERT_TRUE(feedUntil(
		[](const std::vector<SinkEntry> &entries) {
			const size_t flush = lastFlushStop(entries);
			return flush != std::string::npos && countAfter(entries, flush, SinkEntry::BUFFER) >= 3;
		},
		postSeekPts));

	const auto entries = sinkRecorder().snapshot();
	const size_t flush = lastFlushStop(entries);
	ASSERT_NE(flush, std::string::npos);
	bool sawSegment = false;
	for (size_t i = flush + 1; i < entries.size(); ++i)
	{
		if (entries[i].kind == SinkEntry::SEGMENT)
		{
			EXPECT_EQ(entries[i].value, kSeekTargetNs);
			sawSegment = true;
		}
		if (entries[i].kind == SinkEntry::BUFFER || entries[i].kind == SinkEntry::PREROLL)
		{
			EXPECT_GE(entries[i].value, kSeekTargetNs) << "pre-seek buffer reached the sink after the seek";
			EXPECT_LT(entries[i].value, kStalePtsNs) << "answer to a pre-seek request reached the sink";
		}
	}
	EXPECT_TRUE(sawSegment);
}

// ---------------------------------------------------------------------------
// Flushing seek while prerolling
// ---------------------------------------------------------------------------

/**
 * @test A seek while the pipeline is still prerolling into PAUSED flushes
 *       the data already pushed, so the pipeline prerolls on post-seek data
 *       only.
 */
TEST_F(GstReferencePipelineTest, SetPositionWhilePrerolling_PrerollsOnPostSeekDataOnly)
{
	{
		std::lock_guard<std::mutex> lock(sinkRecorder().mutex);
		sinkRecorder().holdPreroll = true;
	}
	ASSERT_TRUE(m_pipeline->allSourcesAttached());

	int64_t ptsNs = 0;
	ASSERT_TRUE(feedUntil(
		[](const std::vector<SinkEntry> &entries) {
			return std::any_of(entries.begin(), entries.end(),
			                   [](const SinkEntry &entry) { return entry.kind == SinkEntry::PREROLL; });
		},
		ptsNs));
	EXPECT_EQ(indexOf(m_client->log(), "PAUSED"), std::string::npos) << "preroll was expected to be held";

	ASSERT_TRUE(m_pipeline->setPosition(kSeekTargetNs));
	{
		std::lock_guard<std::mutex> lock(sinkRecorder().mutex);
		sinkRecorder().holdPreroll = false;
	}
	sinkRecorder().cv.notify_all();

	int64_t postSeekPts = kSeekTargetNs;
	ASSERT_TRUE(feedUntil(
		[](const std::vector<SinkEntry> &entries) {
			const size_t flush = lastFlushStop(entries);
			return flush != std::string::npos && countAfter(entries, flush, SinkEntry::PREROLL) >= 1;
		},
		postSeekPts));
	ASSERT_TRUE(m_client->waitForState("PAUSED"));

	const auto entries = sinkRecorder().snapshot();
	const size_t flush = lastFlushStop(entries);
	for (size_t i = flush + 1; i < entries.size(); ++i)
	{
		if (entries[i].kind == SinkEntry::PREROLL || entries[i].kind == SinkEntry::BUFFER)
		{
			EXPECT_GE(entries[i].value, kSeekTargetNs) << "pre-seek buffer prerolled after the seek";
		}
	}
	const auto log = m_client->log();
	EXPECT_LT(indexOf(log, "SEEKING"), indexOf(log, "SEEK_DONE"));
}

/**
 * @test A source flush while the pipeline prerolls, before any data was fed,
 *       sends no flush downstream (the server flushes only from PAUSED), so
 *       it cannot disturb decodebin while it plugs the branch. The pipeline
 *       still requests data and prerolls.
 */
TEST_F(GstReferencePipelineTest, FlushWhilePrerollingBeforeData_SendsNoFlushDownstream)
{
	// Static: the probe stays on the appsrc until TearDown destroys the pipeline.
	static std::atomic<int> appSrcFlushStops{0};
	appSrcFlushStops = 0;
	ASSERT_TRUE(countAppSrcFlushStops(appSrcFlushStops));
	ASSERT_TRUE(m_pipeline->allSourcesAttached());
	bool async = true;
	ASSERT_TRUE(m_pipeline->flush(m_sourceId, true, async));
	EXPECT_FALSE(async);

	int64_t ptsNs = 0;
	ASSERT_TRUE(feedUntil(
		[](const std::vector<SinkEntry> &entries) {
			return std::any_of(entries.begin(), entries.end(),
			                   [](const SinkEntry &entry) { return entry.kind == SinkEntry::PREROLL; });
		},
		ptsNs));
	ASSERT_TRUE(m_client->waitForState("PAUSED"));
	EXPECT_EQ(appSrcFlushStops.load(), 0);
}

/**
 * @test A source flush while the pipeline prerolls, after data was fed,
 *       still flushes downstream, so the pipeline prerolls on post-flush
 *       data only.
 */
TEST_F(GstReferencePipelineTest, FlushWhilePrerollingAfterData_PrerollsOnPostFlushDataOnly)
{
	{
		std::lock_guard<std::mutex> lock(sinkRecorder().mutex);
		sinkRecorder().holdPreroll = true;
	}
	ASSERT_TRUE(m_pipeline->allSourcesAttached());

	int64_t ptsNs = 0;
	ASSERT_TRUE(feedUntil(
		[](const std::vector<SinkEntry> &entries) {
			return std::any_of(entries.begin(), entries.end(),
			                   [](const SinkEntry &entry) { return entry.kind == SinkEntry::PREROLL; });
		},
		ptsNs));

	bool async = false;
	ASSERT_TRUE(m_pipeline->flush(m_sourceId, true, async));
	ASSERT_TRUE(m_pipeline->setSourcePosition(m_sourceId, kSeekTargetNs, true, 1.0, GST_CLOCK_TIME_NONE));
	{
		std::lock_guard<std::mutex> lock(sinkRecorder().mutex);
		sinkRecorder().holdPreroll = false;
	}
	sinkRecorder().cv.notify_all();

	int64_t postFlushPts = kSeekTargetNs;
	ASSERT_TRUE(feedUntil(
		[](const std::vector<SinkEntry> &entries) {
			const size_t flush = lastFlushStop(entries);
			return flush != std::string::npos && countAfter(entries, flush, SinkEntry::PREROLL) >= 1;
		},
		postFlushPts));

	const auto entries = sinkRecorder().snapshot();
	const size_t flush = lastFlushStop(entries);
	for (size_t i = flush + 1; i < entries.size(); ++i)
	{
		if (entries[i].kind == SinkEntry::PREROLL || entries[i].kind == SinkEntry::BUFFER)
		{
			EXPECT_GE(entries[i].value, kSeekTargetNs) << "pre-flush buffer prerolled after the flush";
		}
	}
}

// ---------------------------------------------------------------------------
// Caps staged in a discarded batch
// ---------------------------------------------------------------------------

/**
 * @test A caps change staged by addSegment() in a batch that a seek discards
 *       must not be treated as committed: when the post-seek batch carries
 *       the same change, the sink still receives the new caps.
 */
TEST_F(GstReferencePipelineTest, SetPosition_DiscardedBatchCapsChange_IsAppliedByNextBatch)
{
	constexpr int kNewRate = 44100;
	int64_t ptsNs = 0;
	startPlaying(ptsNs);

	NeedData preSeek{};
	ASSERT_TRUE(m_client->nextRequest(preSeek, std::chrono::duration_cast<std::chrono::milliseconds>(kTimeout)));
	answer(preSeek, ptsNs, kNewRate, /*complete=*/false);
	ASSERT_TRUE(m_pipeline->setPosition(kSeekTargetNs));

	int64_t postSeekPts = kSeekTargetNs;
	const bool sawNewCaps = feedUntil(
		[](const std::vector<SinkEntry> &entries) {
			const size_t flush = lastFlushStop(entries);
			if (flush == std::string::npos)
			{
				return false;
			}
			return std::any_of(entries.begin() + flush + 1, entries.end(), [](const SinkEntry &entry) {
				return entry.kind == SinkEntry::CAPS && entry.value == kNewRate;
			});
		},
		postSeekPts, kNewRate);
	EXPECT_TRUE(sawNewCaps) << "caps change from the post-seek batch never reached the sink";
}

// ---------------------------------------------------------------------------
// Rate postponed until PLAYING
// ---------------------------------------------------------------------------

/**
 * @test A rate requested before PLAYING is postponed, then issued as an
 *       instant-rate-change seek once PLAYING is reached.
 */
TEST_F(GstReferencePipelineTest, SetPlaybackRateBeforePlaying_IsAppliedOnPlaying)
{
	ASSERT_TRUE(m_pipeline->allSourcesAttached());
	ASSERT_TRUE(m_pipeline->setPlaybackRate(2.0));
	bool async = false;
	ASSERT_TRUE(m_pipeline->play(async));

	int64_t ptsNs = 0;
	EXPECT_TRUE(feedUntil(
		[](const std::vector<SinkEntry> &entries) {
			return std::any_of(entries.begin(), entries.end(), [](const SinkEntry &entry) {
				return entry.kind == SinkEntry::INSTANT_RATE && entry.rate == 2.0;
			});
		},
		ptsNs));
}

/**
 * @test A postponed rate cancelled by a request for the current rate before
 *       PLAYING is not issued when PLAYING is reached.
 */
TEST_F(GstReferencePipelineTest, SetPlaybackRatePostponedThenCancelled_IsNotAppliedOnPlaying)
{
	ASSERT_TRUE(m_pipeline->allSourcesAttached());
	ASSERT_TRUE(m_pipeline->setPlaybackRate(2.0));
	ASSERT_TRUE(m_pipeline->setPlaybackRate(1.0));

	int64_t ptsNs = 0;
	startPlaying(ptsNs);
	ASSERT_TRUE(feedUntil(
		[](const std::vector<SinkEntry> &entries) {
			return std::count_if(entries.begin(), entries.end(),
			                     [](const SinkEntry &entry) { return entry.kind == SinkEntry::BUFFER; }) >= 10;
		},
		ptsNs));

	const auto entries = sinkRecorder().snapshot();
	EXPECT_FALSE(std::any_of(entries.begin(), entries.end(),
	                         [](const SinkEntry &entry) { return entry.kind == SinkEntry::INSTANT_RATE; }))
		<< "cancelled rate change was applied";
}
