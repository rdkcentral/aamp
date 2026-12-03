/*
* If not stated otherwise in this file or this component's license file the
* following copyright and licenses apply:
*
* Copyright 2024 RDK Management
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

#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <string>
#include <thread>
#include <vector>

#include "priv_aamp.h"

#include "AampConfig.h"
#include "AampScheduler.h"
#include "MockAampConfig.h"
#include "MockAampGstPlayer.h"
#include "MockStreamAbstractionAAMP_MPD.h"
#include "MockTSBSessionManager.h"
#include "MockAampScheduler.h"
#include "MockAampEventManager.h"
#include "MockAampStreamSinkManager.h"
#include "MockStreamAbstractionAAMP.h"

using ::testing::_;
using ::testing::Matcher;
using ::testing::WithParamInterface;
using ::testing::Return;
using ::testing::NiceMock;
using ::testing::Invoke;

class LocalTSBTests : public ::testing::Test
{
protected:
	PrivateInstanceAAMP *mPrivateInstanceAAMP{};

	void SetUp() override
	{
		if(gpGlobalConfig == nullptr)
		{
			gpGlobalConfig =  new AampConfig();
		}

		mPrivateInstanceAAMP = new PrivateInstanceAAMP(gpGlobalConfig);

		g_mockAampConfig = new NiceMock<MockAampConfig>();

		g_mockTSBSessionManager = new MockTSBSessionManager(mPrivateInstanceAAMP);

        g_mockAampGstPlayer = new MockAAMPGstPlayer( mPrivateInstanceAAMP);
        g_mockStreamAbstractionAAMP_MPD = new NiceMock<MockStreamAbstractionAAMP_MPD>(mPrivateInstanceAAMP, 0, 0);

        //mPrivateInstanceAAMP->mStreamSink = g_mockAampGstPlayer; //TODO fix
    }

	void TearDown() override
	{
		delete mPrivateInstanceAAMP;
		mPrivateInstanceAAMP = nullptr;

		delete g_mockStreamAbstractionAAMP_MPD;
		g_mockStreamAbstractionAAMP_MPD = nullptr;

		delete g_mockTSBSessionManager;
		g_mockTSBSessionManager = nullptr;

		delete g_mockAampGstPlayer;
		g_mockAampGstPlayer = nullptr;

		delete gpGlobalConfig;
		gpGlobalConfig = nullptr;

		delete g_mockAampConfig;
		g_mockAampConfig = nullptr;
	}
};

TEST_F(LocalTSBTests, TimeOut_Config_Based_On_Network)
{
	float networkTimeout = 2.0;
	float manifestTimeout = CURL_FRAGMENT_DL_TIMEOUT;
	float playlistTimeout = 0;
	// By default fake will return AAMP_DEFAULT_SETTING
	// EXPECT_CALL(*g_mockAampConfig, GetConfigOwner(_)).WillRepeatedly(Return(AAMP_DEFAULT_SETTING));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_PlaybackOffset)).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_LiveOffset)).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_LiveOffsetDriftCorrectionInterval)).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_LiveOffset4K)).WillRepeatedly(Return(0.0));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_NetworkTimeout)).WillRepeatedly(Return(networkTimeout));
	// Return the current value of the local variable
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_ManifestTimeout)).WillRepeatedly([&manifestTimeout] { return manifestTimeout; });
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_PlaylistTimeout)).WillRepeatedly([&playlistTimeout] { return playlistTimeout; });

	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_ManifestTimeout, networkTimeout)).WillOnce([&manifestTimeout, networkTimeout] { manifestTimeout = networkTimeout; });
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_PlaylistTimeout, networkTimeout)).WillOnce([&playlistTimeout, networkTimeout] { playlistTimeout = networkTimeout; });


	const char *lldUrl = "http://localhost:80/test/manifest.mpd";
	mPrivateInstanceAAMP->Tune(lldUrl, false, "LINEAR_TV");

	EXPECT_EQ(mPrivateInstanceAAMP->mNetworkTimeoutMs, networkTimeout * 1000);
	EXPECT_EQ(mPrivateInstanceAAMP->mManifestTimeoutMs, networkTimeout * 1000);
	EXPECT_EQ(mPrivateInstanceAAMP->mPlaylistTimeoutMs, networkTimeout * 1000);
}

TEST_F(LocalTSBTests, Chunked_With_LLD_And_Config_On)
{
	// Chunked key word should trigger TSBSessionManager creation
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_LocalTSBEnabled)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillRepeatedly(Return(true));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingString>(_)))
		.WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockTSBSessionManager, Init()).Times(1);
	const char *chunkedUrl = "http://localhost:80/low/manifest.mpd";

	// For low latency stream case
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(_))
		.WillOnce([this, &llData] {
					this->mPrivateInstanceAAMP->SetLLDashServiceData(llData);
					return eAAMPSTATUS_OK;
				});
	mPrivateInstanceAAMP->Tune(chunkedUrl, true, "LINEAR_TV");
	EXPECT_TRUE(mPrivateInstanceAAMP->IsLocalAAMPTsb());
	// IsLocalAAMPTsbInjection() is true when Local AAMP TSB is enabled and playing from TSB (not live)
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsbInjection());
}

TEST_F(LocalTSBTests, Config_On_And_PtsReStamp_Off)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_LocalTSBEnabled)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingString>(_)))
		.WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockTSBSessionManager, Init()).Times(0);
	const char *url = "http://localhost:80/manifest.mpd";

	mPrivateInstanceAAMP->Tune(url, true, "LINEAR_TV");
	// IsLocalAAMPTsb() is true if PTS Restamp is enabled and local TSB is enabled in configuration.
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsb());
	// IsLocalAAMPTsbInjection() is true when Local AAMP TSB is enabled and playing from TSB (not live)
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsbInjection());
}

TEST_F(LocalTSBTests, SLD_And_Config_On)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_LocalTSBEnabled)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillRepeatedly(Return(true));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingString>(_)))
		.WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockTSBSessionManager, Init()).Times(1);
	const char *url = "http://localhost:80/manifest.mpd";

	// For standard latency stream case
	AampLLDashServiceData llData;
	llData.lowLatencyMode = false;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(_))
		.WillOnce([this, &llData] {
					this->mPrivateInstanceAAMP->SetLLDashServiceData(llData);
					return eAAMPSTATUS_OK;
				});
	mPrivateInstanceAAMP->Tune(url, true, "LINEAR_TV");
	EXPECT_TRUE(mPrivateInstanceAAMP->IsLocalAAMPTsb());
	// IsLocalAAMPTsbInjection() is true when Local AAMP TSB is enabled and playing from TSB (not live)
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsbInjection());
}

TEST_F(LocalTSBTests, VOD_And_Config_On)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingString>(_)))
		.WillRepeatedly(Return(""));

	const char *url = "http://localhost:80/manifest.mpd";
	mPrivateInstanceAAMP->Tune(url, true, "VOD");
	// IsLocalAAMPTsb() is false for VOD content
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsb());
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsbInjection());
}

TEST_F(LocalTSBTests, Chunked_With_LLD_And_Config_Off)
{
	// All configs are turned off
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_LocalTSBEnabled)).WillOnce(Return(false));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(testing::Matcher<AAMPConfigSettingString>(_)))
		.WillRepeatedly(Return(""));

	// Not expecting creation of TSBSessionManager when config off
	EXPECT_CALL(*g_mockTSBSessionManager, Init()).Times(0);
	const char *chunkedUrl = "http://localhost:80/low/manifest.mpd";

	// For low latency stream case
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(_))
		.WillOnce([this, &llData] {
					this->mPrivateInstanceAAMP->SetLLDashServiceData(llData);
					return eAAMPSTATUS_OK;
				});
	mPrivateInstanceAAMP->Tune(chunkedUrl, true, "LINEAR_TV");
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsb());
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsbInjection());
}

TEST_F(LocalTSBTests, Chunked_Without_LLD_And_Config_On)
{
	// Chunked key word should trigger TSBSessionManager creation
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));

	//We cannot expect TSBSessionManager Init ,if keyword is not present 
//	EXPECT_CALL(*g_mockTSBSessionManager, Init()).Times(1);
	const char *chunkedUrl = "http://localhost:80/low/manifest.mpd";

	// For non low latency stream case, by default mLowLatencyMode is false
	AampLLDashServiceData llData;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(_))
		.WillOnce([this, &llData] {
					this->mPrivateInstanceAAMP->SetLLDashServiceData(llData);
					return eAAMPSTATUS_OK;
				});
	mPrivateInstanceAAMP->Tune(chunkedUrl, true, "LINEAR_TV");
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsb());
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsbInjection());
}

TEST_F(LocalTSBTests, VOD_With_Config_On)
{
	// We expect TSB session to be created and used if Live, DASH, and TSB is enabled.
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockTSBSessionManager, Init()).Times(0);
	// For non low latency stream case, by default mLowLatencyMode is false
	AampLLDashServiceData llData;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(_))
		.WillOnce([this, &llData] {
					this->mPrivateInstanceAAMP->SetLLDashServiceData(llData);
					return eAAMPSTATUS_OK;
				});

	const char *Url = "http://localhost:80/low/manifest.mpd";
	mPrivateInstanceAAMP->Tune(Url, true, "VOD");

	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsb());
	EXPECT_FALSE(mPrivateInstanceAAMP->IsLocalAAMPTsbInjection());
}

TEST_F(LocalTSBTests, IncreaseGSTBufferTest_1)
{
	const char *testUrl = "http://localhost:80/manifest.mpd";
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(_))
		.WillOnce([this, &llData] {
					this->mPrivateInstanceAAMP->SetLLDashServiceData(llData);
					return eAAMPSTATUS_OK;
				});
	mPrivateInstanceAAMP->Tune(testUrl, true, "LINEAR_TV");
    #define GETCFG(x) mPrivateInstanceAAMP->mConfig->GetConfigValue(x)
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_BWToGstBufferFactor)).WillRepeatedly(Return(0.8));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_GstVideoBufBytes)).WillRepeatedly(Return(GST_VIDEOBUFFER_SIZE_BYTES));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetMaxBitrate()).WillOnce(Return(8000000)); //8 Mbps
	int newBuffer = 8000000 * 0.8;
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_GstVideoBufBytes,newBuffer)).Times(0);	//UTest addressed, With CONTENT_4K_SUPPORTED is set default, newBuffer < minVideoBuffer, hence the buffer config shouldnt be modified.
	mPrivateInstanceAAMP->IncreaseGSTBufferSize();

	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetMaxBitrate()).WillOnce(Return(13000000)); //13 Mbps
	newBuffer = 13000000 * 0.8;
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_GstVideoBufBytes,newBuffer)).Times(0);
	mPrivateInstanceAAMP->IncreaseGSTBufferSize();

	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetMaxBitrate()).WillOnce(Return(18000000)); // 18 Mbps
	newBuffer = 18000000 * 0.8;
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_GstVideoBufBytes,newBuffer)).Times(0);
	mPrivateInstanceAAMP->IncreaseGSTBufferSize();

	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetMaxBitrate()).WillOnce(Return(30000000)); //30 Mbps
	newBuffer = 30000000 * 0.8;
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_GstVideoBufBytes,newBuffer));
	mPrivateInstanceAAMP->IncreaseGSTBufferSize();

	//GST_VIDEOBUFFER_SIZE_MAX_BYTES
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetMaxBitrate()).WillOnce(Return(100000000)); //100 Mbps should top out to 25 Mb
	newBuffer = GST_VIDEOBUFFER_SIZE_MAX_BYTES;
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_GstVideoBufBytes,newBuffer));
	mPrivateInstanceAAMP->IncreaseGSTBufferSize();
}

TEST_F(LocalTSBTests, IncreaseGSTBufferTest_2)
{
	const char *testUrl = "http://localhost:80/manifest.mpd";
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(_))
		.WillOnce([this, &llData] {
					this->mPrivateInstanceAAMP->SetLLDashServiceData(llData);
					return eAAMPSTATUS_OK;
				});
	mPrivateInstanceAAMP->Tune(testUrl, true, "LINEAR_TV");
    #define GETCFG(x) mPrivateInstanceAAMP->mConfig->GetConfigValue(x)
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_BWToGstBufferFactor)).WillRepeatedly(Return(0.8));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_GstVideoBufBytes)).WillRepeatedly(Return(GST_VIDEOBUFFER_SIZE_BYTES));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetMaxBitrate()).WillOnce(Return(1000000)); //1 Mbps - Negative case should default and change config value
	int newBuffer = GST_VIDEOBUFFER_SIZE_BYTES;
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_GstVideoBufBytes,0)).Times(0); // Should not be called
	mPrivateInstanceAAMP->IncreaseGSTBufferSize();
}

TEST_F(LocalTSBTests, ScheduleRetuneTest)
{
	//initializing scheduler for single test
	g_mockAampScheduler = new NiceMock<MockAampScheduler>();
	AampScheduler mScheduler{};
	mPrivateInstanceAAMP->SetScheduler(&mScheduler);

	std::string taskName;

	const char *testUrl = "http://localhost:80/manifest.mpd";
	AampLLDashServiceData llData;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(_))
		.WillOnce([this, &llData] {
					this->mPrivateInstanceAAMP->SetLLDashServiceData(llData);
					return eAAMPSTATUS_OK;
				});

	mPrivateInstanceAAMP->Tune(testUrl, true, "LINEAR_TV");
	mPrivateInstanceAAMP->SetState(eSTATE_PLAYING);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableCurlStore)).WillRepeatedly(Return(true));// uninteresting expect call

	//trickplay case
	mPrivateInstanceAAMP->rate=-30;
	EXPECT_CALL(*g_mockAampScheduler, ScheduleTask(_))
				.WillOnce(Invoke([&taskName](AsyncTaskObj obj) -> int {
					taskName = obj.mTaskName;
					return 1;
				}));
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_GST_PIPELINE_INTERNAL, eMEDIATYPE_VIDEO);
	EXPECT_EQ(taskName, "PrivateInstanceAAMP_Retune");

	//paused state
	mPrivateInstanceAAMP->rate=0;
	EXPECT_CALL(*g_mockAampScheduler, ScheduleTask(_)).Times(0); // should not be called
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_GST_PIPELINE_INTERNAL, eMEDIATYPE_VIDEO);

	//trickplay but not internal pipeline error
	mPrivateInstanceAAMP->rate=2;
	EXPECT_CALL(*g_mockAampScheduler, ScheduleTask(_)).Times(0);
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);

	//mContentType == ContentType_EAS -> should not trigger retune
	mPrivateInstanceAAMP->rate=4;
	mPrivateInstanceAAMP->SetContentType("EAS");
	EXPECT_CALL(*g_mockAampScheduler, ScheduleTask(_)).Times(0);
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_GST_PIPELINE_INTERNAL, eMEDIATYPE_VIDEO);

	delete g_mockAampScheduler;
	g_mockAampScheduler = nullptr;
}

/**
 * @brief Fixture for underflow handling in ScheduleRetune() and the tasks it queues.
 *        Tasks passed to the scheduler are captured in mTasks so that they can be run explicitly.
 */
class UnderflowRetuneTests : public LocalTSBTests
{
protected:
	AampScheduler mScheduler{};
	NiceMock<MockStreamAbstractionAAMP> *mStream{};
	std::vector<AsyncTaskObj> mTasks;

	void SetUp() override
	{
		LocalTSBTests::SetUp();

		g_mockAampScheduler = new NiceMock<MockAampScheduler>();
		ON_CALL(*g_mockAampScheduler, ScheduleTask(_)).WillByDefault(Invoke([this](AsyncTaskObj obj) -> int {
			mTasks.push_back(obj);
			return static_cast<int>(mTasks.size());
		}));
		mPrivateInstanceAAMP->SetScheduler(&mScheduler);

		mStream = new NiceMock<MockStreamAbstractionAAMP>(mPrivateInstanceAAMP);
		mStream->mIsPlaybackStalled = false;
		g_mockStreamAbstractionAAMP = mStream;
		mPrivateInstanceAAMP->mpStreamAbstractionAAMP = mStream;

		ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_InternalReTune)).WillByDefault(Return(true));
		ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_ReportBufferEvent)).WillByDefault(Return(true));
		// Keep the underflow spacing heuristic from scheduling a retune
		ON_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(eAAMPConfig_PTSErrorThreshold))).WillByDefault(Return(100));

		mPrivateInstanceAAMP->SetState(eSTATE_PLAYING);
		mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	}

	void TearDown() override
	{
		g_fakeMediaTrackBufferStatus = BUFFER_STATUS_GREEN;
		delete g_mockAampStreamSinkManager;
		g_mockAampStreamSinkManager = nullptr;
		delete g_mockAampEventManager;
		g_mockAampEventManager = nullptr;

		if (mPrivateInstanceAAMP->mpStreamAbstractionAAMP == mStream)
		{
			mPrivateInstanceAAMP->mpStreamAbstractionAAMP = nullptr;
			delete mStream;
		}
		mStream = nullptr;
		g_mockStreamAbstractionAAMP = nullptr;

		delete g_mockAampScheduler;
		g_mockAampScheduler = nullptr;

		LocalTSBTests::TearDown();
	}

	size_t CountTasks(const std::string &name) const
	{
		size_t count = 0;
		for (const auto &task : mTasks)
		{
			if (task.mTaskName == name)
			{
				count++;
			}
		}
		return count;
	}
};

/**
 * @brief Repeated video underflows queue a single buffering task and never take mStreamLock on the calling thread
 */
TEST_F(UnderflowRetuneTests, UnderflowQueuesSingleBufferingTask)
{
	std::mutex completionMutex;
	std::condition_variable completion;
	bool completed = false;
	mPrivateInstanceAAMP->AcquireStreamLock();

	std::thread caller([&] {
		mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);
		mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);
		{
			std::lock_guard<std::mutex> lock(completionMutex);
			completed = true;
		}
		completion.notify_one();
	});
	bool completedWhileLocked;
	{
		std::unique_lock<std::mutex> lock(completionMutex);
		completedWhileLocked = completion.wait_for(lock, std::chrono::seconds(2), [&] { return completed; });
	}
	mPrivateInstanceAAMP->ReleaseStreamLock();
	caller.join();
	ASSERT_TRUE(completedWhileLocked) << "ScheduleRetune did not finish while mStreamLock was held";

	EXPECT_EQ(mTasks.size(), 1u);
	EXPECT_EQ(CountTasks("PrivateInstanceAAMP_UnderflowBuffering"), 1u);
	EXPECT_TRUE(mPrivateInstanceAAMP->mUnderflowBufferTaskPending.load());
}

/**
 * @brief No buffering task when the sink buffer is full, for audio, or when buffer events are not reported
 */
TEST_F(UnderflowRetuneTests, UnderflowDoesNotQueueBufferingTask)
{
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO, true);
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_AUDIO);
	EXPECT_EQ(CountTasks("PrivateInstanceAAMP_UnderflowBuffering"), 0u);
	EXPECT_FALSE(mPrivateInstanceAAMP->mUnderflowBufferTaskPending.load());

	ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_ReportBufferEvent)).WillByDefault(Return(false));
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);
	EXPECT_EQ(CountTasks("PrivateInstanceAAMP_UnderflowBuffering"), 0u);
	EXPECT_FALSE(mPrivateInstanceAAMP->mUnderflowBufferTaskPending.load());
}

/**
 * @brief The queued task clears the pending flag and evaluates the video buffer
 */
TEST_F(UnderflowRetuneTests, BufferingTaskEvaluatesVideoBuffer)
{
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);
	ASSERT_EQ(mTasks.size(), 1u);

	EXPECT_CALL(*mStream, GetMediaTrack(eTRACK_VIDEO)).Times(1).WillOnce(Return(nullptr));
	mTasks[0].mTask(mTasks[0].mData);

	EXPECT_FALSE(mPrivateInstanceAAMP->mUnderflowBufferTaskPending.load());
}

/**
 * @brief With a red video buffer and an unpaused sink, the queued task reports buffering and pauses the pipeline
 */
TEST_F(UnderflowRetuneTests, BufferingTaskNotifiesAndPausesOnRedVideoBuffer)
{
	NiceMock<MockMediaTrack> videoTrack(eTRACK_VIDEO, mPrivateInstanceAAMP, "video");
	g_mockAampEventManager = new NiceMock<MockAampEventManager>();
	g_mockAampStreamSinkManager = new NiceMock<MockAampStreamSinkManager>();
	ON_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillByDefault(Return(g_mockAampGstPlayer));
	g_fakeMediaTrackBufferStatus = BUFFER_STATUS_RED;
	mPrivateInstanceAAMP->mSinkPaused = false;

	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);
	ASSERT_EQ(mTasks.size(), 1u);

	EXPECT_CALL(*mStream, GetMediaTrack(eTRACK_VIDEO)).WillOnce(Return(&videoTrack));
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_BUFFERING_CHANGED), _)).Times(1);
	EXPECT_CALL(*g_mockAampGstPlayer, Pause(true, true)).WillOnce(Return(true));
	mTasks[0].mTask(mTasks[0].mData);

	EXPECT_TRUE(mPrivateInstanceAAMP->mSinkPaused.load());
}

/**
 * @brief A task queued behind a tune/seek is dropped, as the buffer it would inspect was flushed
 */
TEST_F(UnderflowRetuneTests, BufferingTaskDroppedAfterTuneHelper)
{
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);
	ASSERT_EQ(mTasks.size(), 1u);

	mPrivateInstanceAAMP->mTuneHelperCount++; // a seek ran before the queued task

	EXPECT_CALL(*mStream, GetMediaTrack(_)).Times(0);
	mTasks[0].mTask(mTasks[0].mData);

	EXPECT_FALSE(mPrivateInstanceAAMP->mUnderflowBufferTaskPending.load());
}

/**
 * @brief An underflow reported after the seek must still be handled by the already queued task
 */
TEST_F(UnderflowRetuneTests, UnderflowAfterTuneHelperIsNotSwallowed)
{
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);
	ASSERT_EQ(mTasks.size(), 1u);

	mPrivateInstanceAAMP->mTuneHelperCount++;
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);
	EXPECT_EQ(CountTasks("PrivateInstanceAAMP_UnderflowBuffering"), 1u); // coalesced

	EXPECT_CALL(*mStream, GetMediaTrack(eTRACK_VIDEO)).Times(1).WillOnce(Return(nullptr));
	mTasks[0].mTask(mTasks[0].mData);
}

/**
 * @brief The buffering task does nothing when playback is not in the PLAYING state
 */
TEST_F(UnderflowRetuneTests, BufferingTaskIgnoredWhenNotPlaying)
{
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_UNDERFLOW, eMEDIATYPE_VIDEO);
	ASSERT_EQ(mTasks.size(), 1u);

	mPrivateInstanceAAMP->SetState(eSTATE_SEEKING);

	EXPECT_CALL(*mStream, GetMediaTrack(_)).Times(0);
	mTasks[0].mTask(mTasks[0].mData);

	EXPECT_FALSE(mPrivateInstanceAAMP->mUnderflowBufferTaskPending.load());
}

/**
 * @brief The stall veto is applied by the retune task, which must not retune and must allow a later retune
 */
TEST_F(UnderflowRetuneTests, RetuneTaskVetoedWhenStreamerStalled)
{
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_VIDEO_BUFFERING, eMEDIATYPE_VIDEO);
	ASSERT_EQ(CountTasks("PrivateInstanceAAMP_Retune"), 1u);

	mStream->mIsPlaybackStalled = true;
	const uint32_t tuneCount = mPrivateInstanceAAMP->mTuneHelperCount;
	mTasks[0].mTask(mTasks[0].mData);

	EXPECT_EQ(mPrivateInstanceAAMP->mTuneHelperCount, tuneCount); // TuneHelper() not called
	EXPECT_FALSE(mPrivateInstanceAAMP->mIsRetuneInProgress);

	// reTune flag was cleared, so another error can schedule a retune
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_VIDEO_BUFFERING, eMEDIATYPE_VIDEO);
	EXPECT_EQ(CountTasks("PrivateInstanceAAMP_Retune"), 2u);
}

/**
 * @brief A trick-play pipeline error bypasses the deferred streamer-stall veto
 */
TEST_F(UnderflowRetuneTests, TrickPlayPipelineErrorNotVetoedWhenStreamerStalled)
{
	mPrivateInstanceAAMP->rate = -30;
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_GST_PIPELINE_INTERNAL, eMEDIATYPE_VIDEO);
	ASSERT_EQ(CountTasks("PrivateInstanceAAMP_Retune"), 1u);

	mStream->mIsPlaybackStalled = true;
	const uint32_t tuneCount = mPrivateInstanceAAMP->mTuneHelperCount;
	mStream = nullptr;
	g_mockStreamAbstractionAAMP = nullptr;
	mTasks[0].mTask(mTasks[0].mData);

	EXPECT_EQ(mPrivateInstanceAAMP->mTuneHelperCount, tuneCount + 1);
	EXPECT_FALSE(mPrivateInstanceAAMP->mIsRetuneInProgress);
	mPrivateInstanceAAMP->Stop(true);
}

/**
 * @brief A retune task queued for an old tune is dropped and its scheduling flags are cleared
 */
TEST_F(UnderflowRetuneTests, RetuneTaskDroppedAfterTuneHelper)
{
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_VIDEO_BUFFERING, eMEDIATYPE_VIDEO);
	ASSERT_EQ(CountTasks("PrivateInstanceAAMP_Retune"), 1u);

	mPrivateInstanceAAMP->mTuneHelperCount++; // A seek or track switch replaced the pipeline
	const uint32_t tuneCount = mPrivateInstanceAAMP->mTuneHelperCount;
	mTasks[0].mTask(mTasks[0].mData);

	EXPECT_EQ(mPrivateInstanceAAMP->mTuneHelperCount, tuneCount); // TuneHelper() not called
	EXPECT_FALSE(mPrivateInstanceAAMP->mIsRetuneInProgress);

	// The stale task cleared reTune, allowing an error from the new tune to queue another retune.
	mPrivateInstanceAAMP->ScheduleRetune(eGST_ERROR_VIDEO_BUFFERING, eMEDIATYPE_VIDEO);
	EXPECT_EQ(CountTasks("PrivateInstanceAAMP_Retune"), 2u);
}












