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
 * @file GstReferencePipelineTests.cpp
 * @brief Headless tests of the GStreamer reference pipeline.
 *
 * Data flow is exercised through subtitle sources (appsrc ! fakesink), which
 * need no decoder, so the tests are deterministic on any GStreamer install.
 */

#include "rialto-reference/GstReferencePipeline.h"

#include <gtest/gtest.h>
#include <gst/gst.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

using namespace firebolt::rialto;

namespace
{

constexpr auto kTimeout = std::chrono::seconds(5);
constexpr int64_t kFrameNs = 40'000'000;

struct NeedData
{
	int32_t sourceId;
	uint32_t requestId;
};

class RecordingClient : public IMediaPipelineClient
{
public:
	void notifyDuration(int64_t) override {}
	void notifyPosition(int64_t) override {}
	void notifyNativeSize(uint32_t, uint32_t, double) override {}
	void notifyNetworkState(NetworkState) override {}
	void notifyPlaybackState(PlaybackState state) override
	{
		record([&] {
			m_states.push_back(state);
			// Requests issued before a seek completes are stale.
			if (state == PlaybackState::SEEK_DONE)
			{
				m_needData.clear();
			}
		});
	}
	void notifyVideoData(bool) override {}
	void notifyAudioData(bool) override {}
	void notifyNeedMediaData(int32_t sourceId, size_t, uint32_t needDataRequestId,
	                         const std::shared_ptr<MediaPlayerShmInfo> &) override
	{
		record([&] { m_needData.push_back(NeedData{sourceId, needDataRequestId}); });
	}
	void notifyCancelNeedMediaData(int32_t) override {}
	void notifyQos(int32_t, const QosInfo &) override {}
#if RIALTO_REF_HAS_NOTIFY_METRIC
	void notifyMetric(const MetricEvent &) override {}
#endif
	void notifyBufferUnderflow(int32_t) override {}
	void notifyFirstFrameReceived(int32_t) override {}
	void notifyPlaybackError(int32_t, PlaybackError) override {}
	void notifySourceFlushed(int32_t sourceId) override
	{
		record([&] { m_flushed.push_back(sourceId); });
	}
	void notifyPlaybackInfo(const PlaybackInfo &) override {}

	bool waitForState(PlaybackState state)
	{
		std::unique_lock<std::mutex> lock(m_mutex);
		return m_cv.wait_for(lock, kTimeout, [&] {
			for (PlaybackState seen : m_states)
			{
				if (seen == state)
				{
					return true;
				}
			}
			return false;
		});
	}

	/** Takes the oldest pending data request for the source. */
	bool takeNeedData(int32_t sourceId, uint32_t &requestId)
	{
		std::unique_lock<std::mutex> lock(m_mutex);
		bool found = m_cv.wait_for(lock, kTimeout, [&] {
			for (auto it = m_needData.begin(); it != m_needData.end(); ++it)
			{
				if (it->sourceId == sourceId)
				{
					requestId = it->requestId;
					m_needData.erase(it);
					return true;
				}
			}
			return false;
		});
		return found;
	}

	bool waitForFlushed(int32_t sourceId)
	{
		std::unique_lock<std::mutex> lock(m_mutex);
		return m_cv.wait_for(lock, kTimeout, [&] {
			for (int32_t id : m_flushed)
			{
				if (id == sourceId)
				{
					return true;
				}
			}
			return false;
		});
	}

	std::vector<PlaybackState> states()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_states;
	}

private:
	template <typename Fn> void record(Fn &&fn)
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			fn();
		}
		m_cv.notify_all();
	}

	std::mutex m_mutex;
	std::condition_variable m_cv;
	std::vector<PlaybackState> m_states;
	std::deque<NeedData> m_needData;
	std::vector<int32_t> m_flushed;
};

bool eventually(const std::function<bool()> &condition)
{
	const auto deadline = std::chrono::steady_clock::now() + kTimeout;
	while (std::chrono::steady_clock::now() < deadline)
	{
		if (condition())
		{
			return true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	return condition();
}

std::unique_ptr<IMediaPipeline::MediaSource> audioSource()
{
	AudioConfig config;
	config.numberOfChannels = 2;
	config.sampleRate = 48000;
	return std::make_unique<IMediaPipeline::MediaSourceAudio>(
		"audio/mp4", false, config, SegmentAlignment::UNDEFINED,
		StreamFormat::RAW);
}

std::unique_ptr<IMediaPipeline::MediaSegment> subtitleSegment(int32_t sourceId, int64_t timeStampNs)
{
	static const uint8_t kCue[] = "WEBVTT\n\n00:00.000 --> 00:00.040\ncue\n";
	auto segment = std::make_unique<IMediaPipeline::MediaSegment>(sourceId, MediaSourceType::SUBTITLE, timeStampNs,
	                                                                kFrameNs);
	segment->setData(sizeof(kCue) - 1, kCue);
	return segment;
}

class GstReferencePipelineTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		m_client = std::make_shared<RecordingClient>();
		m_pipeline = rialto_reference::createGstMediaPipeline(m_client, VideoRequirements{1920, 1080});
		ASSERT_NE(m_pipeline, nullptr);
		ASSERT_TRUE(m_pipeline->load(MediaType::MSE, "", "", true));
	}

	void TearDown() override { m_pipeline.reset(); }

	int32_t attachSubtitle()
	{
		std::unique_ptr<IMediaPipeline::MediaSource> source =
			std::make_unique<IMediaPipeline::MediaSourceSubtitle>("text/vtt", "");
		EXPECT_TRUE(m_pipeline->attachSource(source));
		return source->getId();
	}

	void startPlaying()
	{
		ASSERT_TRUE(m_pipeline->allSourcesAttached());
		bool async = false;
		ASSERT_TRUE(m_pipeline->play(async));
		ASSERT_TRUE(m_client->waitForState(PlaybackState::PLAYING));
	}

	/** Answers one data request for the source with frames starting at startNs. */
	void feed(int32_t sourceId, int64_t startNs, int frames)
	{
		uint32_t requestId = 0;
		ASSERT_TRUE(m_client->takeNeedData(sourceId, requestId));
		for (int i = 0; i < frames; ++i)
		{
			ASSERT_EQ(m_pipeline->addSegment(requestId, subtitleSegment(sourceId, startNs + i * kFrameNs)),
			          AddSegmentStatus::OK);
		}
		ASSERT_TRUE(m_pipeline->haveData(MediaSourceStatus::OK, requestId));
	}

	rialto_reference::IPipelineIntrospection *introspection()
	{
		return dynamic_cast<rialto_reference::IPipelineIntrospection *>(m_pipeline.get());
	}

	std::shared_ptr<RecordingClient> m_client;
	std::unique_ptr<IMediaPipeline> m_pipeline;
};

TEST_F(GstReferencePipelineTest, ReportsIdleThenPausedPlayingAndStopped)
{
	EXPECT_GT(attachSubtitle(), 0);
	startPlaying();
	ASSERT_TRUE(m_pipeline->stop());
	ASSERT_TRUE(m_client->waitForState(PlaybackState::STOPPED));

	std::vector<PlaybackState> states = m_client->states();
	ASSERT_GE(states.size(), 4u);
	std::vector<PlaybackState> startup(states.begin(), states.begin() + 3);
	std::vector<PlaybackState> expected{PlaybackState::IDLE, PlaybackState::PAUSED, PlaybackState::PLAYING};
	EXPECT_EQ(startup, expected);
	EXPECT_NE(std::find(states.begin() + 3, states.end(), PlaybackState::STOPPED), states.end());
}

TEST_F(GstReferencePipelineTest, SegmentsReachTheSinkOnTheClientTimeline)
{
	const int32_t sourceId = attachSubtitle();
	ASSERT_TRUE(m_pipeline->setPosition(10 * kFrameNs));
	startPlaying();
	feed(sourceId, 10 * kFrameNs, 3);

	auto *observer = introspection();
	ASSERT_NE(observer, nullptr);
	int64_t rendered = -1;
	EXPECT_TRUE(eventually([&] { return observer->getRenderedTimestamp(sourceId, rendered) && rendered >= 12 * kFrameNs; }))
		<< "rendered=" << rendered;
	EXPECT_EQ(rendered, 12 * kFrameNs);
}

TEST_F(GstReferencePipelineTest, StagedSamplesAreLimitedPerRequest)
{
	const int32_t sourceId = attachSubtitle();
	startPlaying();
	uint32_t requestId = 0;
	ASSERT_TRUE(m_client->takeNeedData(sourceId, requestId));

	AddSegmentStatus status = AddSegmentStatus::OK;
	int accepted = 0;
	while (status == AddSegmentStatus::OK && accepted < 100)
	{
		status = m_pipeline->addSegment(requestId, subtitleSegment(sourceId, accepted * kFrameNs));
		accepted += status == AddSegmentStatus::OK ? 1 : 0;
	}
	EXPECT_EQ(status, AddSegmentStatus::NO_SPACE);
	EXPECT_EQ(accepted, 24);

	uint64_t queuedBytes = 0;
	ASSERT_NE(introspection(), nullptr);
	ASSERT_TRUE(introspection()->getQueuedBytes(sourceId, queuedBytes));
	EXPECT_GT(queuedBytes, 0u);
}

TEST_F(GstReferencePipelineTest, SegmentsForAStaleRequestAreDiscarded)
{
	const int32_t sourceId = attachSubtitle();
	startPlaying();
	uint32_t requestId = 0;
	ASSERT_TRUE(m_client->takeNeedData(sourceId, requestId));

	EXPECT_EQ(m_pipeline->addSegment(requestId + 1000, subtitleSegment(sourceId, 0)), AddSegmentStatus::OK);
	uint64_t queuedBytes = 1;
	ASSERT_TRUE(introspection()->getQueuedBytes(sourceId, queuedBytes));
	EXPECT_EQ(queuedBytes, 0u);
}

TEST_F(GstReferencePipelineTest, SeekReportsSeekingThenSeekDoneAndRequestsDataAgain)
{
	const int32_t sourceId = attachSubtitle();
	startPlaying();
	feed(sourceId, 0, 2);
	int64_t rendered = -1;
	ASSERT_TRUE(eventually([&] { return introspection()->getRenderedTimestamp(sourceId, rendered); }));

	ASSERT_TRUE(m_pipeline->setPosition(100 * kFrameNs));
	ASSERT_TRUE(m_client->waitForState(PlaybackState::SEEK_DONE));

	std::vector<PlaybackState> states = m_client->states();
	auto seeking = std::find(states.begin(), states.end(), PlaybackState::SEEKING);
	auto seekDone = std::find(states.begin(), states.end(), PlaybackState::SEEK_DONE);
	ASSERT_NE(seeking, states.end());
	EXPECT_LT(seeking, seekDone);

	feed(sourceId, 100 * kFrameNs, 1);
	EXPECT_TRUE(eventually([&] {
		return introspection()->getRenderedTimestamp(sourceId, rendered) && rendered == 100 * kFrameNs;
	})) << "rendered=" << rendered;
}

TEST_F(GstReferencePipelineTest, SeekAfterEndOfStreamDoesNotReportEndOfStreamAgain)
{
	const int32_t sourceId = attachSubtitle();
	startPlaying();
	feed(sourceId, 0, 1);
	uint32_t requestId = 0;
	ASSERT_TRUE(m_client->takeNeedData(sourceId, requestId));
	ASSERT_TRUE(m_pipeline->haveData(MediaSourceStatus::EOS, requestId));
	ASSERT_TRUE(m_client->waitForState(PlaybackState::END_OF_STREAM));

	auto endOfStreamCount = [&] {
		std::vector<PlaybackState> states = m_client->states();
		return std::count(states.begin(), states.end(), PlaybackState::END_OF_STREAM);
	};
	ASSERT_EQ(endOfStreamCount(), 1);

	// As with the server's flushing seek, the source is no longer at its end.
	ASSERT_TRUE(m_pipeline->setPosition(100 * kFrameNs));
	ASSERT_TRUE(m_client->waitForState(PlaybackState::SEEK_DONE));
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	EXPECT_EQ(endOfStreamCount(), 1);

	feed(sourceId, 100 * kFrameNs, 1);
	int64_t rendered = -1;
	EXPECT_TRUE(eventually([&] {
		return introspection()->getRenderedTimestamp(sourceId, rendered) && rendered == 100 * kFrameNs;
	})) << "rendered=" << rendered;
	EXPECT_EQ(endOfStreamCount(), 1);
}

TEST_F(GstReferencePipelineTest, SubtitleOnlySeekPositionAdvancesAfterSubtitleBuffer)
{
	const int32_t sourceId = attachSubtitle();
	startPlaying();
	const int64_t seekPosition = 100 * kFrameNs;
	ASSERT_TRUE(m_pipeline->setPosition(seekPosition));
	ASSERT_TRUE(m_client->waitForState(PlaybackState::SEEK_DONE));

	int64_t position = -1;
	ASSERT_TRUE(m_pipeline->getPosition(position));
	EXPECT_EQ(position, seekPosition);

	feed(sourceId, seekPosition, 3);
	EXPECT_TRUE(eventually([&] {
		return introspection()->getRenderedTimestamp(sourceId, position) &&
		       position >= seekPosition + 2 * kFrameNs;
	}));
	EXPECT_TRUE(eventually([&] {
		return m_pipeline->getPosition(position) && position > seekPosition;
	})) << "position remained at seek target " << seekPosition;
}

TEST_F(GstReferencePipelineTest, FlushNotifiesTheClient)
{
	const int32_t sourceId = attachSubtitle();
	startPlaying();
	bool async = true;
	ASSERT_TRUE(m_pipeline->flush(sourceId, true, async));
	EXPECT_FALSE(async);
	EXPECT_TRUE(m_client->waitForFlushed(sourceId));
}

TEST_F(GstReferencePipelineTest, UnknownSourcesAreRejected)
{
	int64_t timeStamp = 0;
	uint64_t bytes = 0;
	bool async = false;
	EXPECT_FALSE(m_pipeline->flush(42, true, async));
	EXPECT_FALSE(introspection()->getRenderedTimestamp(42, timeStamp));
	EXPECT_FALSE(introspection()->getQueuedBytes(42, bytes));
}

TEST_F(GstReferencePipelineTest, DescribeListsSources)
{
	attachSubtitle();
	const std::string description = introspection()->describe();
	EXPECT_NE(description.find("\"backend\":\"rialto-reference\""), std::string::npos) << description;
	EXPECT_NE(description.find("\"type\":\"subtitle\""), std::string::npos) << description;
	EXPECT_NE(description.find("\"mime\":\"text/vtt\""), std::string::npos) << description;
}

TEST(GstReferencePipelineOptionsTest, AudioSinkOptionIsUsed)
{
	auto client = std::make_shared<RecordingClient>();
	rialto_reference::PipelineOptions options;
	options.audioSink = "fakesink sync=false";
	auto factory = rialto_reference::createGstMediaPipelineFactory(options);
	auto pipeline = factory->createMediaPipeline(client, VideoRequirements{1920, 1080});
	ASSERT_NE(pipeline, nullptr);
	ASSERT_TRUE(pipeline->load(MediaType::MSE, "", "", false));

	auto source = audioSource();
	ASSERT_TRUE(pipeline->attachSource(source));

	auto *observer = dynamic_cast<rialto_reference::IPipelineIntrospection *>(pipeline.get());
	ASSERT_NE(observer, nullptr);
	const std::string description = observer->describe();
	EXPECT_NE(description.find("\"sink\":\"fakesink\""), std::string::npos) << description;
}

TEST(GstReferencePipelineOptionsTest, SetSyncUpdatesAnAttachedSinkInsideAConfiguredBin)
{
	auto client = std::make_shared<RecordingClient>();
	rialto_reference::PipelineOptions options;
	options.audioSink = "identity ! fakesink sync=true";
	auto factory = rialto_reference::createGstMediaPipelineFactory(options);
	auto pipeline = factory->createMediaPipeline(client, VideoRequirements{1920, 1080});
	ASSERT_NE(pipeline, nullptr);
	ASSERT_TRUE(pipeline->load(MediaType::MSE, "", "", false));

	AudioConfig config;
	config.numberOfChannels = 2;
	config.sampleRate = 48000;
	std::unique_ptr<IMediaPipeline::MediaSource> source =
		std::make_unique<IMediaPipeline::MediaSourceAudio>("audio/mp4", false, config, SegmentAlignment::UNDEFINED,
		                                                   StreamFormat::RAW);
	ASSERT_TRUE(pipeline->attachSource(source));

	ASSERT_TRUE(pipeline->setSync(false));
	bool sync = true;
	ASSERT_TRUE(pipeline->getSync(sync));
	EXPECT_FALSE(sync);

	auto *observer = dynamic_cast<rialto_reference::IPipelineIntrospection *>(pipeline.get());
	ASSERT_NE(observer, nullptr);
	EXPECT_NE(observer->describe().find("\"sink_sync\":[false]"), std::string::npos);
}

TEST(GstReferencePipelineOptionsTest, ExplicitDecoderIsReported)
{
	std::string error;
	ASSERT_TRUE(rialto_reference::ensureGstInitialized(nullptr, nullptr,
	                                                   error));
	GstElementFactory *factory = gst_element_factory_find("faad");
	if (!factory)
	{
		GTEST_SKIP() << "faad decoder plugin is not installed";
	}
	gst_object_unref(factory);
	auto client = std::make_shared<RecordingClient>();
	rialto_reference::PipelineOptions options;
	options.audioDecoder = "faad";
	options.audioSink = "fakesink sync=true";
	options.sinkProcessingDeadlineMs = 7;
	auto pipeline = rialto_reference::createGstMediaPipeline(
		client, VideoRequirements{1920, 1080}, options);
	ASSERT_NE(pipeline, nullptr);
	ASSERT_TRUE(pipeline->load(MediaType::MSE, "", "", false));
	auto source = audioSource();
	ASSERT_TRUE(pipeline->attachSource(source));

	auto *observer = dynamic_cast<rialto_reference::IPipelineIntrospection *>(
		pipeline.get());
	ASSERT_NE(observer, nullptr);
	const std::string description = observer->describe();
	EXPECT_NE(description.find("\"decoder\":\"faad\""),
	          std::string::npos) << description;
	EXPECT_NE(description.find("\"processing_deadline_ms\":7"),
	          std::string::npos) << description;
	EXPECT_NE(description.find("\"configured_sink\":\"fakesink\""),
	          std::string::npos) << description;
}

TEST(GstReferencePipelineOptionsTest, PlaybinCreatesItsAppsrc)
{
	auto client = std::make_shared<RecordingClient>();
	rialto_reference::PipelineOptions options;
	options.usePlaybin = true;
	options.audioSink = "fakesink sync=false";
	options.sinkSync = false;
	options.appsrcMaxBytes = 2 * 1024 * 1024;
	options.rateChange = "none";
	auto pipeline = rialto_reference::createGstMediaPipeline(
		client, VideoRequirements{1920, 1080}, options);
	ASSERT_NE(pipeline, nullptr);
	ASSERT_TRUE(pipeline->load(MediaType::MSE, "", "", false));
	auto source = audioSource();
	ASSERT_TRUE(pipeline->attachSource(source));
	ASSERT_TRUE(pipeline->allSourcesAttached());
	ASSERT_TRUE(client->waitForState(PlaybackState::IDLE));

	auto *observer = dynamic_cast<rialto_reference::IPipelineIntrospection *>(
		pipeline.get());
	ASSERT_NE(observer, nullptr);
	uint64_t queued = 1;
	EXPECT_TRUE(eventually([&] {
		return observer->getQueuedBytes(source->getId(), queued);
	}));
	EXPECT_EQ(queued, 0u);
	const std::string description = observer->describe();
	EXPECT_NE(description.find("\"pipeline_mode\":\"playbin\""),
	          std::string::npos) << description;
	EXPECT_NE(description.find("\"decoder\":\"playbin\""),
	          std::string::npos) << description;
	EXPECT_NE(description.find("\"appsrc_max_bytes\":2097152"),
	          std::string::npos) << description;
	EXPECT_NE(description.find("\"rate_change\":\"none\""),
	          std::string::npos) << description;
	EXPECT_FALSE(pipeline->setPlaybackRate(1.1));
}

TEST(GstReferencePipelineOptionsTest, RejectsUnknownRateChange)
{
	auto client = std::make_shared<RecordingClient>();
	rialto_reference::PipelineOptions options;
	options.rateChange = "sometimes";
	EXPECT_EQ(rialto_reference::createGstMediaPipeline(
		client, VideoRequirements{1920, 1080}, options), nullptr);
}

TEST(GstReferencePipelineInitTest, AdoptsHostGStreamerInitialization)
{
	std::string error;
	ASSERT_TRUE(rialto_reference::ensureGstInitialized(nullptr, nullptr,
	                                                   error));
	EXPECT_TRUE(error.empty());
}

TEST(GstReferencePipelineLogTest, LogHandlerReceivesLines)
{
	std::vector<std::string> lines;
	std::mutex mutex;
	rialto_reference::setLogHandler([&](const std::string &line) {
		std::lock_guard<std::mutex> lock(mutex);
		lines.push_back(line);
	});
	{
		auto client = std::make_shared<RecordingClient>();
		auto pipeline = rialto_reference::createGstMediaPipeline(client, VideoRequirements{1920, 1080});
		ASSERT_NE(pipeline, nullptr);
	}
	rialto_reference::setLogHandler(nullptr);

	std::lock_guard<std::mutex> lock(mutex);
	ASSERT_FALSE(lines.empty());
	EXPECT_EQ(lines.front().rfind("[RialtoRef]", 0), 0u) << lines.front();
}

} // namespace
