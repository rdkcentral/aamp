/*
* If not stated otherwise in this file or this component's license file the
* following copyright and licenses apply:
*
* Copyright 2023 RDK Management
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

#include <chrono>
#include <cstdlib>
#include <functional>
#include <future>
#include <mutex>
#include <vector>
#include <thread>
#include <atomic>
#include <iostream>
#include <string>
#include <string.h>
#include <string_view>
#include <thread>
#include <type_traits>

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "priv_aamp.h"
#include "AampProfiler.h"
#include "AampUtils.h"

#include "MockPrivateInstanceAAMP.h"
#include "main_aamp.h"
#include "AampConfig.h"
#include "AampTSBSessionManager.h"
#include "MediaStreamContext.h"
#include "MockAampConfig.h"
#include "MockAampGstPlayer.h"
#include "MockStreamAbstractionAAMP.h"
#include "MockStreamAbstractionAAMP_MPD.h"
#include "MockAampStreamSinkManager.h"
#include "MockAampEventManager.h"
#include "MockAampLicManager.h"
#include "MockAampDRMSessionManager.h"
#include "DrmSession.h"
#include "MockAampConfig.h"
#include "MockCurl.h"
#include "MockAampCurlStore.h"
#include "MockAampJsonObject.h"
#include "MockAampUtils.h"
#include "MockAampMPDDownloader.h"
#include "MockTSBSessionManager.h"
#include "MockTSBStore.h"
#include "fragmentcollector_mpd.h"
#include "MockAdManager.h"
#include "MockPlayerCCManager.h"
#include "MockMediaStreamContext.h"
#include "MockMediaTrack.h"
#include "MockIsoBmffBuffer.h"
#include "MockAampLatencyMonitor.h"
#include "AampDefine.h"
#include "MockAampLatencyMonitor.h"

using ::testing::An;
using ::testing::DoAll;
using ::testing::InvokeWithoutArgs;
using ::testing::Invoke;
using ::testing::Matcher;
using ::testing::NiceMock;
using ::testing::Return;
using ::testing::ReturnRef;
using ::testing::SetArgPointee;
using ::testing::SetArgReferee;
using ::testing::ValuesIn;
using ::testing::WithParamInterface;
using ::testing::_;

AampConfig *gpGlobalConfig{nullptr};

const std::string session_id {"0259343c-cffc-4659-bcd8-97f9dd36f6b1"};
const char SAMPLE_URL[] = "https://sampleUrl";
const char SAMPLE_DEFOGGED_URL[] = "https://sampleDeFoggedUrl";
const char SAMPLE_FOG_URL[] = "http://127.0.0.1:9080/tsb?clientId=\"FOG_AAMP\"&recordedUrl=https://sampleDeFoggedUrl";

class TestablePrivateInstanceAAMP : public PrivateInstanceAAMP
{
public:
	explicit TestablePrivateInstanceAAMP(AampConfig *config)
		: PrivateInstanceAAMP(config)
	{
	}

	~TestablePrivateInstanceAAMP()
	{
		if (mMPDDownloaderInstance != nullptr)
		{
			delete mMPDDownloaderInstance;
			mMPDDownloaderInstance = nullptr;
		}
	}

	void SetFragmentCachingRequiredForTest(bool required)
	{
		mFragmentCachingRequired = required;
	}

	void EnsureMPDDownloaderForTest()
	{
		if (mMPDDownloaderInstance != nullptr)
		{
			delete mMPDDownloaderInstance;
			mMPDDownloaderInstance = nullptr;
		}
		mMPDDownloaderInstance = new AampMPDDownloader();
	}
};

// Class to test class PrivateInstanceAAMP public interface
class PrivAampTests : public ::testing::Test
{
public:
	static constexpr double kAbsErrorLivePlayPosition = 0.1;
	TestablePrivateInstanceAAMP *p_aamp{nullptr};
	AampConfig *config{nullptr};
	CURL *mCurlEasyHandle{nullptr};
	MediaStreamContext *mVideoStreamContext{nullptr};

protected:
	void SetUp() override
	{
		// Ensure PlayerCCManager starts in a clean state for each test
		// This prevents order-dependent failures where mEnabled state persists
		PlayerCCManager::DestroyInstance();

		config=new AampConfig();
		p_aamp = new TestablePrivateInstanceAAMP(config);
		mCurlEasyHandle = new int(1); // Valid ptr, though not used.
		g_mockAampGstPlayer = std::make_shared<NiceMock<MockAAMPGstPlayer>>(p_aamp);
		g_mockAampStreamSinkManager = std::make_shared<NiceMock<MockAampStreamSinkManager>>();
		g_mockAampEventManager = std::make_shared<NiceMock<MockAampEventManager>>();
		g_mockAampLicenseManager = std::make_shared<NiceMock<MockAampLicenseManager>>();
		g_mockDRMSessionManager = std::make_shared<NiceMock<MockDRMSessionManager>>();
		g_mockAampConfig = std::make_shared<NiceMock<MockAampConfig>>();
		g_mockStreamAbstractionAAMP_MPD = std::make_shared<NiceMock<MockStreamAbstractionAAMP_MPD>>(p_aamp, 0, 0);
		g_mockStreamAbstractionAAMP = std::make_shared<NiceMock<MockStreamAbstractionAAMP>>(p_aamp);
		g_mockCurl = std::make_shared<NiceMock<MockCurl>>();
		g_mockAampCurlStore = std::make_shared<NiceMock<MockAampCurlStore>>();
		g_MockPrivateCDAIObjectMPD = std::make_shared<MockPrivateCDAIObjectMPD>();
		g_mockPlayerCCManager = std::make_shared<NiceMock<MockPlayerCCManager>>();
		g_mockMediaStreamContext = std::make_shared<NiceMock<MockMediaStreamContext>>();
		g_mockIsoBmffBuffer = std::make_shared<NiceMock<MockIsoBmffBuffer>>();
		g_mockAampUtils = std::make_shared<NiceMock<MockAampUtils>>();
		g_mockAampLatencyMonitor = std::make_shared<NiceMock<MockAampLatencyMonitor>>();
		g_mockAampMPDDownloader = std::make_shared<NiceMock<MockAampMPDDownloader>>();
		ON_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
			.WillByDefault(Return(ManifestRefreshStatus()));
		p_aamp->EnsureMPDDownloaderForTest();
		// Create real MediaStreamContext for tests that need chunk injection
		// FakeMediaStreamContext.cpp forwards CacheFragmentChunk() to g_mockMediaStreamContext
		mVideoStreamContext = new MediaStreamContext(eTRACK_VIDEO, g_mockStreamAbstractionAAMP_MPD.get(), p_aamp, "video");
	}

	void TearDown() override
	{
		g_MockPrivateCDAIObjectMPD.reset();
		
		g_mockAampCurlStore.reset();

		g_mockCurl.reset();
		g_mockMediaStreamContext.reset();

		g_mockStreamAbstractionAAMP.reset();

		g_mockStreamAbstractionAAMP_MPD.reset();

		g_mockAampConfig.reset();

		g_mockDRMSessionManager.reset();

		g_mockAampEventManager.reset();

		g_mockAampLicenseManager.reset();

		g_mockAampStreamSinkManager.reset();

		g_mockAampGstPlayer.reset();

		g_mockIsoBmffBuffer.reset();

		g_mockAampUtils.reset();

		g_mockAampLatencyMonitor.reset();

		g_mockAampMPDDownloader.reset();

		delete mVideoStreamContext;
		mVideoStreamContext = nullptr;

		delete (int*)mCurlEasyHandle;
		mCurlEasyHandle = nullptr;

		delete p_aamp;
		p_aamp = nullptr;

		PlayerCCManager::DestroyInstance();
		g_mockPlayerCCManager.reset();

		delete config;
		config = nullptr;
	}
};

// Class to test class PrivateInstanceAAMP protected members and variables
class PrivAampPrivTests : public ::testing::Test
{
	public:
	PrivateInstanceAAMP *aamp{nullptr};
	AampConfig *config{nullptr};
	protected:
	void SetUp() override
	{
		config=new AampConfig();
		aamp = new PrivateInstanceAAMP(config);
		aamp->SetSessionId(session_id);
		testp_aamp = new TestablePrivAamp(config);
		g_mockAampConfig = std::make_shared<NiceMock<MockAampConfig>>();
		g_mockStreamAbstractionAAMP_MPD = std::make_shared<NiceMock<MockStreamAbstractionAAMP_MPD>>(testp_aamp, 0, 0);
		g_mockStreamAbstractionAAMP = std::make_shared<NiceMock<MockStreamAbstractionAAMP>>(testp_aamp);
		g_mockAampEventManager = std::make_shared<NiceMock<MockAampEventManager>>();
		g_mockAampStreamSinkManager = std::make_shared<NiceMock<MockAampStreamSinkManager>>();
		g_mockAampGstPlayer = std::make_shared<NiceMock<MockAAMPGstPlayer>>(testp_aamp);
		g_mockAampJsonObject = std::make_shared<NiceMock<MockAampJsonObject>>();
		g_mockTSBSessionManager = std::make_shared<NiceMock<MockTSBSessionManager>>(testp_aamp);
		g_mockTSBStore = std::make_shared<NiceMock<MockTSBStore>>();
		g_mockAampCurlStore = std::make_shared<NiceMock<MockAampCurlStore>>();
		g_mockAampLatencyMonitor = std::make_shared<NiceMock<MockAampLatencyMonitor>>();
	}

	void TearDown() override
	{
		g_mockAampCurlStore.reset();
		g_mockTSBStore.reset();

		g_mockTSBSessionManager.reset();

		g_mockAampJsonObject.reset();

		g_mockAampGstPlayer.reset();

		g_mockAampStreamSinkManager.reset();

		g_mockAampEventManager.reset();

		g_mockStreamAbstractionAAMP.reset();
		g_mockStreamAbstractionAAMP_MPD.reset();

		g_mockAampConfig.reset();

		delete config;
		config = nullptr;

		delete aamp;
		aamp = nullptr;

		delete testp_aamp;
		testp_aamp = nullptr;

		g_mockAampLatencyMonitor.reset();
	}

	class TestablePrivAamp : public PrivateInstanceAAMP
	{
public:
	TestablePrivAamp(AampConfig *config):PrivateInstanceAAMP(config)
	{
	}
	bool callIsWideVineKIDWorkaround(const std::string url)
	{
		return IsWideVineKIDWorkaround(url);
	}
	void callExtractServiceZone(std::string url)
	{
		ExtractServiceZone(url);
	}
	void callDeliverAdEvents(bool immediate)
	{
		 DeliverAdEvents(true);
	}

	bool callDiscontinuitySeenInAllTracks()
	{
	 return DiscontinuitySeenInAllTracks();
	}

	bool callDiscontinuitySeenInAnyTracks()
	{
		return DiscontinuitySeenInAnyTracks();
	}
	bool callHasSidecarData()
	{
		return HasSidecarData();
	}
	void callUpdatePTSOffsetFromTune(double value, bool is_set)
	{
		UpdatePTSOffsetFromTune(value,is_set = false);
	}
	bool CallSetStateBufferingIfRequired()
	{
		 TestablePrivAamp::mPauseOnFirstVideoFrameDisp = false;
		 TestablePrivAamp::mFragmentCachingRequired = true;
		IsFragmentCachingRequired();
		return SetStateBufferingIfRequired();
	}
	void CallNotifyFirstBufferProcessed()
	{
		bool mFirstVideoFrameDisplayedEnabled = false;
		SetState(eSTATE_SEEKING, true);
		NotifyFirstBufferProcessed(std::string());
	}
	bool CallCancelPauseOnFirstVideoFrame(bool firstFrameEnabled, bool pauseOnFirstFrame, bool &pauseOnFirstFrameAfter)
	{
		TestablePrivAamp::mFirstVideoFrameDisplayedEnabled = firstFrameEnabled;
		TestablePrivAamp::mPauseOnFirstVideoFrameDisp = pauseOnFirstFrame;
		bool pending = CancelPauseOnFirstVideoFrame();
		pauseOnFirstFrameAfter = TestablePrivAamp::mPauseOnFirstVideoFrameDisp;
		return pending;
	}
	void CallSpeedChangeWithSidecar(float rate, bool changeState, bool effectsOnly, StreamAbstractionAAMP *streamAbstraction)
	{
		mData = std::make_unique<char[]>(1); // makes HasSidecarData() true
		auto *previous = mpStreamAbstractionAAMP;
		mpStreamAbstractionAAMP = streamAbstraction;
		if (effectsOnly)
		{
			ApplySpeedChangeEffects(rate);
		}
		else
		{
			NotifySpeedChanged(rate, changeState);
		}
		mpStreamAbstractionAAMP = previous;
		mData.reset();
	}
	void SetSeekWhilePausedFramePendingWithInitialCaching()
	{
		SetSeekWhilePausedFramePending();
		TestablePrivAamp::mFragmentCachingRequired = true;
	}
	void SetSeekWhilePausedFramePending()
	{
		TestablePrivAamp::mFirstVideoFrameDisplayedEnabled = true;
		TestablePrivAamp::mPauseOnFirstVideoFrameDisp = true;
		SetState(eSTATE_SEEKING);
	}
	void CallNotifyFirstVideoFrameDisplayed()
	{
		TestablePrivAamp::mPauseOnFirstVideoFrameDisp = true;
		TuneHelper(eTUNETYPE_SEEKTOLIVE,true);
		SetState(eSTATE_PAUSED, true);
		NotifyFirstVideoFrameDisplayed();
	}
	void CallNotifyFirstVideoFrameDisplayed_1()
	{
		TestablePrivAamp::mPauseOnFirstVideoFrameDisp = true;
		TuneHelper(eTUNETYPE_SEEKTOLIVE,true);
		SetState(eSTATE_SEEKING, true);
		NotifyFirstVideoFrameDisplayed();
	}
	void CallGetContentTypString()
	{
		for (int i = ContentType_UNKNOWN; i < ContentType_MAX; i++)
		{
			TestablePrivAamp::mContentType = static_cast<ContentType>(i);
			GetContentTypString();
		}
	}
	void CallProcessPendingDiscontinuity()
	{
		TestablePrivAamp::mDiscontinuityTuneOperationInProgress = true;
		bool result =  DiscontinuitySeenInAllTracks();
		ProcessPendingDiscontinuity();
	}
	void CallDiscontinuitySeenInAllTracks()
	{
		TestablePrivAamp::mDiscontinuityTuneOperationInProgress = false;
		TestablePrivAamp::mVideoFormat = FORMAT_MPEGTS;
		bool result = DiscontinuitySeenInAllTracks();
		ProcessPendingDiscontinuity();
	}
	void CallDiscontinuitySeenInAllTracks_1()
	{
		double playlistSeekPos = seek_pos_seconds - culledSeconds;
		mpStreamAbstractionAAMP = new StreamAbstractionAAMP_MPD(this, playlistSeekPos, TestablePrivAamp::rate);
		TestablePrivAamp::mDiscontinuityTuneOperationInProgress = false;
		bool result = DiscontinuitySeenInAllTracks();
		ProcessPendingDiscontinuity();
	}
	void CallGetPlaybackStats()
	{
		TestablePrivAamp::mTimeAtTopProfile = 10;
		SendVideoEndEvent();
		std::string str = GetPlaybackStats();
	}
	void CallEnableContentRestrictions()
	{
		double playlistSeekPos = seek_pos_seconds - culledSeconds;
		mpStreamAbstractionAAMP = new StreamAbstractionAAMP_MPD(this, playlistSeekPos, TestablePrivAamp::rate);
		EnableContentRestrictions();
	}
	void GetCurrentAudioTrackId_2()
	{
		double playlistSeekPos = seek_pos_seconds - culledSeconds;
		mpStreamAbstractionAAMP = new StreamAbstractionAAMP_MPD(this, playlistSeekPos, TestablePrivAamp::rate);
		GetCurrentAudioTrackId();
	}
	void SetTextTrack_obj(int trackId, char *data)
	{
		double playlistSeekPos = seek_pos_seconds - culledSeconds;
		mpStreamAbstractionAAMP = new StreamAbstractionAAMP_MPD(this, playlistSeekPos, TestablePrivAamp::rate);

		SetTextTrack(trackId,data);
	}
	void CallNotifyEOSReached()
	{
		double playlistSeekPos = seek_pos_seconds - culledSeconds;
		mpStreamAbstractionAAMP = new StreamAbstractionAAMP_MPD(this, playlistSeekPos, TestablePrivAamp::rate);

		IsDiscontinuityProcessPending();
		NotifyEOSReached();
	}
	void CallGetStreamFormat(StreamOutputFormat &primaryOutputFormat, StreamOutputFormat &audioOutputFormat, StreamOutputFormat &subtitleOutputFormat)
	{
		GetStreamFormat(primaryOutputFormat, audioOutputFormat, subtitleOutputFormat);
	}
	void GetAvailableTracks_obj()
	{
		static std::vector<AudioTrackInfo> mockAudio;
		EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetAvailableAudioTracks(_))
			.WillRepeatedly(ReturnRef(mockAudio));

		GetAvailableAudioTracks(true);
	}
	void InitStreamAbstraction()
	{
		double playlistSeekPos = seek_pos_seconds - culledSeconds;
		mpStreamAbstractionAAMP = new StreamAbstractionAAMP_MPD(this, playlistSeekPos, TestablePrivAamp::rate);
	}
	std::unordered_map<std::string, std::vector<std::string>> GetCustomHeaders()
	{
		return mCustomHeaders;
	}
	std::unordered_map<std::string, std::vector<std::string>> GetCustomLicenseHeaders()
	{
		return mCustomLicenseHeaders;
	}
	void SetTsbSessionManager()
	{
		AampTSBSessionManager *aampTsbSessionManager = new AampTSBSessionManager(this);
		mTSBSessionManager = aampTsbSessionManager;
	}
	void SetTsbStore()
	{
		TSB::Store::Config config;
		// This call creates the TSB Store if it doesn't exist.
		(void)GetTSBStore(config, AampLogManager::aampLogger, TSB::LogLevel::TRACE);
	}
	void SetLocalAAMPTsbFromConfig(bool value)
	{
		mLocalAAMPTsbFromConfig = value;
	}
	bool GetLocalAAMPTsbFromConfig(void)
	{
		return mLocalAAMPTsbFromConfig;
	}
	bool CallCheckForChunkEarlyAbort(CurlCallbackContext *context)
	{
		return CheckForChunkEarlyAbort(context);
	}
	void CallStartLatencyMonitor()
	{
		StartLatencyMonitor();
	}
	// Helpers for accessing protected tune-metrics members from tests.
	void SetTuneTimeMetricData(const std::string& data)
	{
		mTuneTimeMetricData = data;
		mTuneMetricDataPending.store(true);
	}
	bool GetTuneMetricDataPending() const
	{
		return mTuneMetricDataPending.load();
	}
	void SetFirstProgress(bool value)
	{
		mFirstProgress = value;
	}
	};
	TestablePrivAamp *testp_aamp{nullptr};
};

TEST_F(PrivAampPrivTests,GetAvailableTracksTest_1)
{
	testp_aamp->GetAvailableTracks_obj();
}

TEST_F(PrivAampPrivTests,NotifyEOSReachedTest_2)
{
	testp_aamp->CallNotifyEOSReached();
}

TEST_F(PrivAampPrivTests, NotifyEOSReachedFastForwardAampTsbTest)
{
	constexpr float kRate = 2.0;
	testp_aamp->rate = kRate;
	testp_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	testp_aamp->InitStreamAbstraction();
	testp_aamp->SetIsLive(true);
	testp_aamp->SetTsbSessionManager();
	testp_aamp->SetLocalAAMPTsb(true);

	// NotifyEOSReached() calls IsEOSReached(). There is no implementation for that method in class
	// StreamAbstractionAAMP_MPD, so the method from base class StreamAbstractionAAMP is called.
	// The fake implementation is called, which calls the method in StreamAbstractionAAMP mock class.
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, IsEOSReached()).WillOnce(Return(true));
	// NotifyEOSReached() calls TuneHelper(), which calls StreamAbstractionAAMP_MPD::Init().
	// The fake implementation is called, which calls the method in StreamAbstractionAAMP_MPD mock class.
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(eTUNETYPE_SEEKTOLIVE)).WillOnce(Return(eAAMPSTATUS_OK));
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(AAMP_NORMAL_PLAY_RATE), _)).Times(1);

	testp_aamp->NotifyEOSReached();
}

/**
 * @brief A deferred speed changed event is sent once, when the first video fragment at the new rate is injected.
 */
TEST_F(PrivAampPrivTests, DeferredSpeedChanged_SentOnFirstFragmentInjected)
{
	constexpr float kRate = 4.0;
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_DeferTrickplaySpeedChangedEvent)).WillRepeatedly(Return(true));

	EXPECT_TRUE(testp_aamp->ArmDeferredSpeedChangedEvent(true));
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(kRate), _)).Times(0);
	testp_aamp->NotifySpeedChangedDeferred(kRate, false);
	::testing::Mock::VerifyAndClearExpectations(g_mockAampEventManager.get());

	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(kRate), _)).Times(1);
	testp_aamp->NotifyVideoFragmentInjected();
	// Only the first fragment releases the event
	testp_aamp->NotifyVideoFragmentInjected();
}

/**
 * @brief The deferral is not armed when the config is not set.
 */
TEST_F(PrivAampPrivTests, DeferredSpeedChanged_ConfigNotSet_NotDeferred)
{
	constexpr float kRate = 4.0;
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));

	EXPECT_FALSE(testp_aamp->ArmDeferredSpeedChangedEvent(true));
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(kRate), _)).Times(1);
	testp_aamp->NotifySpeedChanged(kRate, false);
}

/**
 * @brief Returning to normal play before the first trickplay fragment is injected drops the pending event.
 *
 * The first fragment injected after the return to normal play must not release the event of the
 * rate that was left; only the speed changed event of the new rate is sent.
 */
TEST_F(PrivAampPrivTests, DeferredSpeedChanged_ReturnToNormalPlayBeforeInjection_DropsPendingEvent)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_DeferTrickplaySpeedChangedEvent)).WillRepeatedly(Return(true));

	EXPECT_TRUE(testp_aamp->ArmDeferredSpeedChangedEvent(true));
	testp_aamp->NotifySpeedChangedDeferred(4.0, false);

	// SetRate(1): not a deferred rate change, but it still has to drop the event pending for 4x
	EXPECT_FALSE(testp_aamp->ArmDeferredSpeedChangedEvent(false));
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(4.0), _)).Times(0);
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(AAMP_NORMAL_PLAY_RATE), _)).Times(1);
	testp_aamp->NotifyVideoFragmentInjected();
	testp_aamp->NotifySpeedChanged(AAMP_NORMAL_PLAY_RATE, false);
}

/**
 * @brief A newer speed change supersedes a pending deferred event.
 */
TEST_F(PrivAampPrivTests, DeferredSpeedChanged_NewerSpeedChange_DropsPendingEvent)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_DeferTrickplaySpeedChangedEvent)).WillRepeatedly(Return(true));

	EXPECT_TRUE(testp_aamp->ArmDeferredSpeedChangedEvent(true));
	testp_aamp->NotifySpeedChangedDeferred(4.0, false);

	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(4.0), _)).Times(0);
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(0.0), _)).Times(1);
	testp_aamp->NotifySpeedChanged(0, false);
	testp_aamp->NotifyVideoFragmentInjected();
}

/**
 * @brief A state changed listener can call back into the player while a speed change is being notified.
 *
 * NotifySpeedChanged() changes the state, which delivers AAMP_EVENT_STATE_CHANGED synchronously on the
 * caller's (main) thread. An application handling it may change the rate or stop playback, which arms or
 * cancels the deferred speed changed event. That must not deadlock on the deferral's lock.
 */
TEST_F(PrivAampPrivTests, DeferredSpeedChanged_StateChangedListenerReentersPlayer_DoesNotDeadlock)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	testp_aamp->SetState(eSTATE_PAUSED, false);

	EXPECT_CALL(*g_mockAampEventManager, IsEventListenerAvailable(AAMP_EVENT_STATE_CHANGED)).WillRepeatedly(Return(true));
	TestablePrivAamp *player = testp_aamp;
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_STATE_CHANGED), AAMP_EVENT_SYNC_MODE))
		.WillOnce([player](const AAMPEventPtr &, AAMPEventMode) {
			// What a rate change or stop requested from the listener does first
			(void)player->ArmDeferredSpeedChangedEvent(false);
		});
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(AAMP_NORMAL_PLAY_RATE), _)).Times(1);

	auto done = std::make_shared<std::promise<void>>();
	std::future<void> finished = done->get_future();
	std::thread([player, done] {
		player->NotifySpeedChanged(AAMP_NORMAL_PLAY_RATE, true);
		done->set_value();
	}).detach();

	if (finished.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
	{
		// The notifying thread is stuck holding the player; leak it rather than delete it under that thread
		testp_aamp = nullptr;
		FAIL() << "NotifySpeedChanged() deadlocked when the state changed listener re-entered the player";
	}
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PLAYING);
}

/**
 * @brief Change the language while playing live with AAMP TSB enabled.
 */
TEST_F(PrivAampPrivTests, SetPreferredLanguagesPlayingLiveAampTsbTest)
{
	std::vector<AudioTrackInfo> tracks;

	tracks.push_back(AudioTrackInfo("idx0", "lang0", "rend0", "trackName0", "codec0", 0, "type0", false, "label0", "type0", true));
	tracks.push_back(AudioTrackInfo("idx1", "lang1", "rend1", "trackName1", "codec1", 0, "type1", false, "label1", "type1", true));
	testp_aamp->SetLocalAAMPTsb(true);
	testp_aamp->SetLocalAAMPTsbFromConfig(true);
	testp_aamp->SetTsbSessionManager();
	testp_aamp->SetTsbStore();
	testp_aamp->preferredLanguagesString = "lang0";
	testp_aamp->preferredLanguagesList.clear();
	testp_aamp->preferredLanguagesList.push_back("lang0");

	testp_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	testp_aamp->SetContentType("LINEAR_TV");
	testp_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	testp_aamp->SetState(eSTATE_PLAYING, true);

	EXPECT_CALL(*g_mockAampJsonObject, isString(_)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampJsonObject, get("languages", An<std::string&>())).WillOnce(DoAll(testing::SetArgReferee<1>("lang1"), Return(true)));
	EXPECT_CALL(*g_mockAampJsonObject, get("rendition", An<std::string&>())).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampJsonObject, get("codec", An<std::string&>())).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampJsonObject, get("name", An<std::string&>())).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampJsonObject, get("label", An<std::string&>())).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillRepeatedly(Return(true));

	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	/* Call SetPreferredLanguages() changing the preferred languages list.
	 * There should be a retune.
	 */
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetAvailableAudioTracks(_))
		.WillOnce(ReturnRef(tracks));
	/* mpStreamAbstractionAAMP->Stop() is called from TeardownStream(). That function is
	 * called twice, once directly from SetPreferredLanguages() and once from TuneHelper()
	 */
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, Stop(_)).Times(2);
	EXPECT_CALL(*g_mockAampGstPlayer, Flush(_,_,_,_)).Times(1);
	/* TSB Session Manager should be recreated and the TSB store flushed. */
	EXPECT_CALL(*g_mockTSBSessionManager, Init()).Times(1);
	EXPECT_CALL(*g_mockTSBStore, Flush()).Times(1);
	{
		::testing::InSequence sequence;
		EXPECT_CALL(*g_mockAampCurlStore,
			CurlTerm(testp_aamp, eCURLINSTANCE_VIDEO,
				DEFAULT_CURL_INSTANCE_COUNT, _, _)).Times(1);
		EXPECT_CALL(*g_mockStreamAbstractionAAMP, Init(eTUNETYPE_SEEKTOLIVE))
			.WillOnce(Return(eAAMPSTATUS_OK));
	}

	testp_aamp->SetPreferredLanguages("lang1", NULL, NULL, NULL, NULL);

	/* Verify the preferred languages list. */
	EXPECT_STREQ(testp_aamp->preferredLanguagesString.c_str(), "lang1");
	EXPECT_EQ(testp_aamp->preferredLanguagesList.size(), 1);
	EXPECT_STREQ(testp_aamp->preferredLanguagesList.at(0).c_str(), "lang1");
}

/**
 * @brief Change the language while playing from AAMP TSB.
 */
TEST_F(PrivAampPrivTests, SetPreferredLanguagesPlayingFromAampTsbTest)
{
	std::vector<AudioTrackInfo> tracks;

	tracks.push_back(AudioTrackInfo("idx0", "lang0", "rend0", "trackName0", "codec0", 0, "type0", false, "label0", "type0", true));
	tracks.push_back(AudioTrackInfo("idx1", "lang1", "rend1", "trackName1", "codec1", 0, "type1", false, "label1", "type1", true));
	testp_aamp->SetLocalAAMPTsb(true);
	/* Simulate playing from AAMP TSB by setting the injection flag to true */
	testp_aamp->SetLocalAAMPTsbInjection(true);
	testp_aamp->SetLocalAAMPTsbFromConfig(true);
	testp_aamp->SetTsbSessionManager();
	testp_aamp->SetTsbStore();
	testp_aamp->preferredLanguagesString = "lang0";
	testp_aamp->preferredLanguagesList.clear();
	testp_aamp->preferredLanguagesList.push_back("lang0");

	testp_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	testp_aamp->SetContentType("LINEAR_TV");
	testp_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	testp_aamp->SetState(eSTATE_PLAYING, true);

	EXPECT_CALL(*g_mockAampJsonObject, isString(_)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampJsonObject, get("languages", An<std::string&>())).WillOnce(DoAll(testing::SetArgReferee<1>("lang1"), Return(true)));
	EXPECT_CALL(*g_mockAampJsonObject, get("rendition", An<std::string&>())).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampJsonObject, get("codec", An<std::string&>())).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampJsonObject, get("name", An<std::string&>())).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampJsonObject, get("label", An<std::string&>())).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillRepeatedly(Return(true));

	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	/* Call SetPreferredLanguages() changing the preferred languages list.
	 * There should be a retune.
	 */
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetAvailableAudioTracks(_))
		.WillOnce(ReturnRef(tracks));
	/* mpStreamAbstractionAAMP->Stop() is called from TeardownStream(). That function is
	 * called twice, once directly from SetPreferredLanguages() and once from TuneHelper()
	 */
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, Stop(_)).Times(2);
	/* TSB Session Manager should be recreated and the TSB store flushed. */
	EXPECT_CALL(*g_mockTSBSessionManager, Init()).Times(1);
	EXPECT_CALL(*g_mockTSBStore, Flush()).Times(1);
	{
		::testing::InSequence sequence;
		EXPECT_CALL(*g_mockAampCurlStore,
			CurlTerm(testp_aamp, eCURLINSTANCE_VIDEO,
				DEFAULT_CURL_INSTANCE_COUNT, _, _)).Times(1);
		EXPECT_CALL(*g_mockStreamAbstractionAAMP, Init(eTUNETYPE_SEEKTOLIVE))
			.WillOnce(Return(eAAMPSTATUS_OK));
	}

	testp_aamp->SetPreferredLanguages("lang1", NULL, NULL, NULL, NULL);

	/* Verify the preferred languages list. */
	EXPECT_STREQ(testp_aamp->preferredLanguagesString.c_str(), "lang1");
	EXPECT_EQ(testp_aamp->preferredLanguagesList.size(), 1);
	EXPECT_STREQ(testp_aamp->preferredLanguagesList.at(0).c_str(), "lang1");
}

TEST_F(PrivAampPrivTests, SetPreferredTextLanguagesLocalTsbReleasesCurlBeforeRetune)
{
	std::vector<TextTrackInfo> tracks;
	tracks.emplace_back("0", "en", false, "subtitle", "English", "", "", 0);
	tracks.emplace_back("1", "fr", false, "subtitle", "French", "", "", 0);
	testp_aamp->SetLocalAAMPTsb(true);
	testp_aamp->SetLocalAAMPTsbInjection(true);
	testp_aamp->SetLocalAAMPTsbFromConfig(true);
	testp_aamp->SetTsbSessionManager();
	testp_aamp->SetTsbStore();
	testp_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	testp_aamp->SetContentType("LINEAR_TV");
	testp_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	testp_aamp->SetState(eSTATE_PLAYING, true);

	EXPECT_CALL(*g_mockAampJsonObject, isString(_))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampJsonObject, isString("languages"))
		.WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampJsonObject, get("languages", An<std::string&>()))
		.WillOnce(DoAll(SetArgReferee<1>("fr"), Return(true)));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_))
		.WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetAvailableTextTracks(_))
		.WillRepeatedly(ReturnRef(tracks));
	EXPECT_CALL(*g_mockTSBSessionManager, Init()).Times(1);
	EXPECT_CALL(*g_mockTSBStore, Flush()).Times(1);
	{
		::testing::InSequence sequence;
		EXPECT_CALL(*g_mockAampCurlStore,
			CurlTerm(testp_aamp, eCURLINSTANCE_VIDEO,
				DEFAULT_CURL_INSTANCE_COUNT, _, _)).Times(1);
		EXPECT_CALL(*g_mockStreamAbstractionAAMP, Init(eTUNETYPE_SEEKTOLIVE))
			.WillOnce(Return(eAAMPSTATUS_OK));
	}

	testp_aamp->SetPreferredTextLanguages("{\"languages\":\"fr\"}");

	EXPECT_EQ(testp_aamp->preferredTextLanguagesString, "fr");
}

TEST_F(PrivAampTests,IsAudioLanguageSupportedTest_12)
{
	int cnt = 0;
	strcpy(p_aamp->mLanguageList[0], "en");
	strcpy(p_aamp->mLanguageList[1], "sp");
	strcpy(p_aamp->mLanguageList[2], "fr");
	p_aamp->mMaxLanguageCount = 3;
	bool flag = p_aamp->IsAudioLanguageSupported("en");
	EXPECT_TRUE(flag);

	bool flag_1 = p_aamp->IsAudioLanguageSupported("sp");
	EXPECT_TRUE(flag_1);

	bool flag_2 = p_aamp->IsAudioLanguageSupported("fr");
	EXPECT_TRUE(flag_2);
}
TEST_F(PrivAampTests,IsAudioLanguageSupportedTest_13)
{
	int cnt = 0;
	p_aamp->mMaxLanguageCount = 3;
	bool flag = p_aamp->IsAudioLanguageSupported("english");
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampPrivTests,SetTextTrackTest_2)
{
	//covering if condition where MUTE_SUBTITLES_TRACKID == trackId
	char* data = new char[10];
	int trackId = -1;
	testp_aamp->SetTextTrack_obj(trackId,data);
}
TEST_F(PrivAampPrivTests,SetTextTrackTest_3)
{
	//if condition where data == NULL
	testp_aamp->SetTextTrack_obj(1,NULL);
}
TEST_F(PrivAampPrivTests,SetTextTrackTest_4)
{
	//if condition where data != NULL
	char* data = new char[10];
	int trackId = 1;
	testp_aamp->SetTextTrack_obj(trackId,data);
}

TEST_F(PrivAampPrivTests,SetTextTrackTest_5)
{
	testp_aamp->SetTextTrack_obj(0,NULL);
}

TEST_F(PrivAampPrivTests, GetCurrentAudioTrackId_2)
{
	testp_aamp->GetCurrentAudioTrackId_2();
}
TEST_F(PrivAampPrivTests,GetMediaStreamContextTest_1)
{
	testp_aamp->CallEnableContentRestrictions();
}
TEST_F(PrivAampPrivTests,GetPeriodDurationTimeValueTest_1)
{
	testp_aamp->CallGetPlaybackStats();
}
TEST_F(PrivAampPrivTests,CallDiscontinuitySeenInAllTracks_1Test)
{
	testp_aamp->CallDiscontinuitySeenInAllTracks_1();
}
TEST_F(PrivAampPrivTests,CallDiscontinuitySeenInAllTracksTest12)
{
	testp_aamp->CallDiscontinuitySeenInAllTracks();
}
TEST_F(PrivAampPrivTests,ProcessPendingDiscontinuityTest11)
{
	 testp_aamp->CallProcessPendingDiscontinuity();
}
TEST_F(PrivAampPrivTests,GetContentTypStringTest)
{
	testp_aamp->CallGetContentTypString();
}
TEST_F(PrivAampPrivTests,IsWideVineKIDWorkaroundTest)
{
	bool enable;
	std::string url = "sampleString";
		enable = testp_aamp->callIsWideVineKIDWorkaround(url);
	EXPECT_FALSE(enable);
}

TEST_F(PrivAampPrivTests,ExtractServiceZoneTest)
{
	std::string url = "sampleString";
	testp_aamp->callExtractServiceZone(url);
	EXPECT_FALSE(testp_aamp->mFogTSBEnabled);
}

TEST_F(PrivAampPrivTests,ExtractServiceZoneTest_1)
{
	testp_aamp->mFogTSBEnabled = true;
	std::string url = "sampleString";
	testp_aamp->callExtractServiceZone(url);
	EXPECT_TRUE(testp_aamp->mFogTSBEnabled);
}

TEST_F(PrivAampPrivTests,ExtractServiceZoneTest_2)
{
	testp_aamp->mIsVSS = true;
	testp_aamp->mFogTSBEnabled = true;
	std::string url = "sampleString";
	testp_aamp->callExtractServiceZone(url);
	EXPECT_TRUE(testp_aamp->mFogTSBEnabled);
}

TEST_F(PrivAampPrivTests,DeliverAdEventsTest)
{
	testp_aamp->callDeliverAdEvents(true);
}

TEST_F(PrivAampPrivTests,DeliverAdEventsTest_1)
{
	testp_aamp->callDeliverAdEvents(false);
}

TEST_F(PrivAampPrivTests,DeliverAdEventsTest_2)
{
	AAMPEventObject event(AAMP_EVENT_AD_PLACEMENT_START, session_id);
	testp_aamp->callDeliverAdEvents(true);
}

TEST_F(PrivAampPrivTests,DeliverAdEventsTest_3)
{
	AAMPEventObject event(AAMP_EVENT_AD_PLACEMENT_END, session_id);
	testp_aamp->callDeliverAdEvents(true);
}

TEST_F(PrivAampPrivTests,DiscontinuitySeenInAllTracksTest1)
{
	//for true condition
	bool result = testp_aamp->callDiscontinuitySeenInAllTracks();

	EXPECT_TRUE(result);
}
TEST_F(PrivAampPrivTests,DiscontinuitySeenInAllTracksTest2)
{
	//for false condition
	testp_aamp->mVideoFormat = FORMAT_MPEGTS;
	bool result = testp_aamp->callDiscontinuitySeenInAllTracks();

	EXPECT_FALSE(result);
}

TEST_F(PrivAampPrivTests,DiscontinuitySeenInAnyTracksTest)
{
	testp_aamp->callDiscontinuitySeenInAnyTracks();
}

TEST_F(PrivAampPrivTests,HasSidecarDataTest)
{
	bool flag = testp_aamp->callHasSidecarData();
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampPrivTests,UpdatePTSOffsetFromTuneTest)
{
	double value = 19.0988;
	bool is_set = true;
	testp_aamp->callUpdatePTSOffsetFromTune(value,is_set);
}

TEST_F(PrivAampPrivTests,UpdatePTSOffsetFromTuneTest_1)
{
	double value = 19.0988;
	bool is_set = false;
	testp_aamp->callUpdatePTSOffsetFromTune(value,is_set);
}

TEST_F(PrivAampPrivTests,RemoveCustomHTTPHeaderTest)
{
	std::vector<std::string> headerValue;
	headerValue.push_back("sample");
	headerValue.push_back("sample:text");
	headerValue.push_back("");
	headerValue.push_back("sampletext&&&&S&&&&&&&&&&&&&&&&&&*&&&&&&&&&&&&&&&&&&&&&&&@$#^^^^^^^^^^^^^^^^^^^^^^^");

	std::unordered_map<std::string, std::vector<std::string>> result;

	// Check is in License, but not Custom header
	testp_aamp->AddCustomHTTPHeader("string:",headerValue,true);

	result = testp_aamp->GetCustomHeaders();
	EXPECT_TRUE (result.find("string:") == result.end());

	result = testp_aamp->GetCustomLicenseHeaders();
	EXPECT_FALSE (result.find("string:") == result.end());

	testp_aamp->AddCustomHTTPHeader("string:",headerValue,false);

	// See if present in both now
	result = testp_aamp->GetCustomHeaders();
	EXPECT_FALSE (result.find("string:") == result.end());

	result = testp_aamp->GetCustomLicenseHeaders();
	EXPECT_FALSE (result.find("string:") == result.end());

	// Now remove it from License
	headerValue.clear();
	testp_aamp->AddCustomHTTPHeader("string:",headerValue,true);

	result = testp_aamp->GetCustomHeaders();
	EXPECT_FALSE (result.find("string:") == result.end());

	result = testp_aamp->GetCustomLicenseHeaders();
	EXPECT_TRUE (result.find("string:") == result.end());

	// Remove from Custom
	testp_aamp->AddCustomHTTPHeader("string:",headerValue,false);

	result = testp_aamp->GetCustomHeaders();
	EXPECT_TRUE (result.find("string:") == result.end());

	result = testp_aamp->GetCustomLicenseHeaders();
	EXPECT_TRUE (result.find("string:") == result.end());
}

/**
 * Verify that SendTuneMetricsEvent is no-op when there is no mTuneTimeMetricData.
 */
TEST_F(PrivAampPrivTests,SendTuneMetricsEventTest1)
{
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_TUNE_TIME_METRICS), AAMP_EVENT_ASYNC_MODE))
		.Times(0);
	testp_aamp->SendTuneMetricsEvent();

	// Data is consumed exactly once; a second call must be a no-op.
	EXPECT_FALSE(testp_aamp->GetTuneMetricDataPending());
}

/**
 * Verify that SendTuneMetricsEvent dispatches AAMP_EVENT_TUNE_TIME_METRICS and consumes the pending data exactly once.
 */
TEST_F(PrivAampPrivTests,SendTuneMetricsEventTest2)
{
	// Populate the pending data and flag that LogTuneComplete/Failure would normally set.
	testp_aamp->SetTuneTimeMetricData("{\"metric\":\"test\"}");

	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_TUNE_TIME_METRICS), AAMP_EVENT_ASYNC_MODE))
		.Times(1);
	testp_aamp->SendTuneMetricsEvent();

	// Data is consumed exactly once; a second call must be a no-op.
	EXPECT_FALSE(testp_aamp->GetTuneMetricDataPending());
}

/**
 * Verify that MonitorProgress dispatches AAMP_EVENT_PROGRESS strictly after the
 * state-changed-to-PLAYING event and AAMP_EVENT_TUNE_TIME_METRICS strictly after
 * AAMP_EVENT_PROGRESS.
 */
TEST_F(PrivAampPrivTests, MonitorProgressTuneMetricsAfterPlayingStateChange)
{
	// Simulate the pending metrics JSON that LogTuneComplete/LogTuneFailure populates.
	testp_aamp->SetTuneTimeMetricData("{\"metric\":\"test\"}");
	testp_aamp->mDownloadsEnabled = true;
	testp_aamp->mSinkPaused = false;
	// Must be non-negative, otherwise MonitorProgress() suppresses AAMP_EVENT_PROGRESS.
	testp_aamp->trickStartUTCMS = 1;
	// Position is unchanged from mReportProgressPosn (0) on the first tick; as on a real tune, mFirstProgress bypasses that de-dupe.
	testp_aamp->SetFirstProgress(true);

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));

	// Allow SetState to fire the state-changed event.
	EXPECT_CALL(*g_mockAampEventManager, IsEventListenerAvailable(AAMP_EVENT_STATE_CHANGED))
		.WillOnce(Return(true));

	// Ordering assertion: STATE_CHANGED(PLAYING) -> PROGRESS -> TUNE_TIME_METRICS.
	// Any other SendEvent calls are absorbed by NiceMock.
	{
		testing::InSequence seq;
		EXPECT_CALL(*g_mockAampEventManager,
			SendEvent(AnEventOfType(AAMP_EVENT_STATE_CHANGED), AAMP_EVENT_SYNC_MODE)).Times(1);
		EXPECT_CALL(*g_mockAampEventManager,
			SendEvent(AnEventOfType(AAMP_EVENT_PROGRESS), _)).Times(1);
		EXPECT_CALL(*g_mockAampEventManager,
			SendEvent(AnEventOfType(AAMP_EVENT_TUNE_TIME_METRICS), AAMP_EVENT_ASYNC_MODE)).Times(1);
	}

	// Step 1: transition to PLAYING — fires AAMP_EVENT_STATE_CHANGED synchronously.
	testp_aamp->SetState(eSTATE_PLAYING, true);
	// Step 2: first progress tick — fires AAMP_EVENT_PROGRESS, then AAMP_EVENT_TUNE_TIME_METRICS.
	testp_aamp->MonitorProgress(true, false);

	// Data is consumed exactly once; subsequent MonitorProgress ticks are no-ops.
	EXPECT_FALSE(testp_aamp->GetTuneMetricDataPending());
}

/**
 * Verify tune metrics stay pending when MonitorProgress cannot emit progress.
 */
TEST_F(PrivAampPrivTests, MonitorProgressDefersTuneMetricsUntilProgressEvent)
{
	testp_aamp->SetTuneTimeMetricData("{\"metric\":\"test\"}");
	testp_aamp->SetState(eSTATE_PLAYING, true);
	testp_aamp->mDownloadsEnabled = true;
	testp_aamp->SetFirstProgress(true);
	// Negative trickStartUTCMS suppresses AAMP_EVENT_PROGRESS for this tick.
	testp_aamp->trickStartUTCMS = -1;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(AnEventOfType(AAMP_EVENT_TUNE_TIME_METRICS), AAMP_EVENT_ASYNC_MODE)).Times(0);

	testp_aamp->MonitorProgress(true, false);
	EXPECT_TRUE(testp_aamp->GetTuneMetricDataPending());

	testing::Mock::VerifyAndClearExpectations(g_mockAampEventManager.get());
	testp_aamp->trickStartUTCMS = 1;
	{
		testing::InSequence seq;
		EXPECT_CALL(*g_mockAampEventManager,
			SendEvent(AnEventOfType(AAMP_EVENT_PROGRESS), _)).Times(1);
		EXPECT_CALL(*g_mockAampEventManager,
			SendEvent(AnEventOfType(AAMP_EVENT_TUNE_TIME_METRICS), AAMP_EVENT_ASYNC_MODE)).Times(1);
	}
	testp_aamp->MonitorProgress(true, false);

	EXPECT_FALSE(testp_aamp->GetTuneMetricDataPending());
}

/**
 * Verify progress keeps being reported while paused even though trickStartUTCMS is invalid.
 *
 * Pausing from a trick mode clears trickStartUTCMS and nothing re-arms it while paused,
 * so the paused pipeline must not depend on it to report its frozen position.
 */
TEST_F(PrivAampPrivTests, MonitorProgressReportsWhilePausedWithoutTrickStartTime)
{
	testp_aamp->mDownloadsEnabled = true;
	testp_aamp->SetState(eSTATE_PAUSED, true);
	testp_aamp->mSinkPaused = true;
	testp_aamp->rate = 0;
	testp_aamp->trickStartUTCMS = -1;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(AnEventOfType(AAMP_EVENT_PROGRESS), _)).Times(1);

	testp_aamp->MonitorProgress(true, false);
	EXPECT_TRUE(testing::Mock::VerifyAndClearExpectations(g_mockAampEventManager.get()));
}

/**
 * Verify progress is still suppressed while playing before trickStartUTCMS is set,
 * i.e. the paused exception does not open the gate for a running pipeline.
 */
TEST_F(PrivAampPrivTests, MonitorProgressSuppressedWhenPlayingWithoutTrickStartTime)
{
	testp_aamp->mDownloadsEnabled = true;
	testp_aamp->SetState(eSTATE_PLAYING, true);
	testp_aamp->mSinkPaused = false;
	testp_aamp->SetFirstProgress(true);
	testp_aamp->trickStartUTCMS = -1;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(AnEventOfType(AAMP_EVENT_PROGRESS), _)).Times(0);

	testp_aamp->MonitorProgress(true, false);
	EXPECT_TRUE(testing::Mock::VerifyAndClearExpectations(g_mockAampEventManager.get()));
}

/**
 * Verify that TuneFail explicitly calls SendTuneMetricsEvent — dispatching
 * AAMP_EVENT_TUNE_TIME_METRICS — when a listener is registered and the
 * manifest URL is not the fake-tune sentinel.
 *
 * Contract: TuneFail must synchronously send the tune-metrics event because
 * no future MonitorProgress tick will fire after a tune failure.
 */
TEST_F(PrivAampPrivTests, TuneFailSendsTuneMetricsEvent)
{
	// Arrange: use a real manifest URL so TuneFail does not skip the
	// metrics path (which it guards with mManifestUrl != FAKE_TUNE_URL).
	testp_aamp->mManifestUrl = SAMPLE_URL;
	// Simulate the pending metrics JSON that LogTuneComplete/LogTuneFailure populates.
	testp_aamp->SetTuneTimeMetricData("{\"metric\":\"test\"}");

	// IsEventListenerAvailable gates both TuneEnd metric population and
	// the subsequent SendTuneMetricsEvent call.
	EXPECT_CALL(*g_mockAampEventManager,
		IsEventListenerAvailable(AAMP_EVENT_TUNE_TIME_METRICS))
		.WillOnce(Return(true));

	// SendTuneMetricsEvent must fire exactly once from within TuneFail.
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(AnEventOfType(AAMP_EVENT_TUNE_TIME_METRICS), AAMP_EVENT_ASYNC_MODE))
		.Times(1);

	testp_aamp->TuneFail(true);

	// Pending flag must be cleared after the event is dispatched.
	EXPECT_FALSE(testp_aamp->GetTuneMetricDataPending());
}

struct TsbConfigurationData
{
	const char *url;		// Foggy URL contains "tsb?"
	bool isAampTsbEnabled;	// Is AAMP TSB enabled in the configuration
	bool isFogEnabled;		// Is FOG enabled in the configuration
	std::string tsbType;	// Should be set to "local" for local TSB configuration
	bool aampTsbExpected;	// Is AAMP TSB expected to be enabled after Tune
	bool fogExpected;		// Is FOG expected to be enabled after Tune
};
TsbConfigurationData tsbConfigData[] =
{
	{ SAMPLE_URL, false, false, "", false, false },			// Expected configuration when local TSB is not used
	{ SAMPLE_FOG_URL, false, false, "", false, false },
	{ SAMPLE_URL, true, false, "", true, false },
	{ SAMPLE_FOG_URL, true, false, "", true, false },
	{ SAMPLE_URL, false, true, "", false, false },
	{ SAMPLE_FOG_URL, false, true, "", false, true },
	{ SAMPLE_URL, true, true, "", true, false },
	{ SAMPLE_FOG_URL, true, true, "", true, false },
	{ SAMPLE_URL, false, false, "local", true, false },		// Expected configuration when AAMP TSB is used
	{ SAMPLE_FOG_URL, false, false, "local", true, false },
	{ SAMPLE_URL, true, false, "local", true, false },		// Expected configuration when AAMP TSB is used
	{ SAMPLE_FOG_URL, true, false, "local", true, false },
	{ SAMPLE_URL, false, true, "local", true, false },
	{ SAMPLE_FOG_URL, false, true, "local", false, true },	// Expected configuration when FOG is used
	{ SAMPLE_URL, true, true, "local", true, false },
	{ SAMPLE_FOG_URL, true, true, "local", true, false }	// Both AAMP and FOG enabled: AAMP takes precedence over FOG
};

class TsbConfigurationTest : public PrivAampPrivTests,
							public WithParamInterface<TsbConfigurationData>
{
};

TEST_P(TsbConfigurationTest, TuneTests)
{
	TsbConfigurationData testParam = GetParam();
	AAMPLOG_MIL("TuneTests url '%s' isAampTsbEnabled %d isFogEnabled %d tsbType '%s' aampTsbExpected %d fogExpected %d",
				testParam.url,
				testParam.isAampTsbEnabled,
				testParam.isFogEnabled,
				testParam.tsbType.c_str(),
				testParam.aampTsbExpected,
				testParam.fogExpected);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_LocalTSBEnabled)).WillOnce(Return(testParam.isAampTsbEnabled));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_Fog)).WillRepeatedly(Return(testParam.isFogEnabled));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_TsbType)).WillOnce(Return(testParam.tsbType));
	std::string urlExpected {testParam.url};
	// If FOG is not enabled, AAMP will 'defog' the URL
	if (!testParam.fogExpected && (testParam.url == SAMPLE_FOG_URL))
	{
		urlExpected = SAMPLE_DEFOGGED_URL;
	}

	testp_aamp->Tune(testParam.url, false);
	EXPECT_EQ(testp_aamp->GetLocalAAMPTsbFromConfig(), testParam.aampTsbExpected);
	EXPECT_EQ(testp_aamp->mFogTSBEnabled, testParam.fogExpected);
	EXPECT_EQ(testp_aamp->mManifestUrl, urlExpected);
}

INSTANTIATE_TEST_SUITE_P(PrivAampPrivTests, TsbConfigurationTest,
						 ValuesIn(tsbConfigData));

TEST_F(PrivAampTests, HandleSSLWriteCallbackTest)
{
	size_t val = p_aamp->HandleSSLWriteCallback(NULL,10,20,NULL);
	EXPECT_EQ(val,0);

	size_t val1 = p_aamp->HandleSSLWriteCallback(NULL,1000,2000,NULL);
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests, HandleSSLWriteCallbackPipelinePausedNoUnderflow)
{
	// Test HandleSSLWriteCallback when pipeline is paused and no underflow
	// CacheFragmentChunk() should NOT be called

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackPipelinePausedNoUnderflow - Setting up");

	// Enable AAMP TSB for this test
	p_aamp->SetLocalAAMPTsb(true);

	// Enable LL DASH chunk mode to trigger CacheFragmentChunk calls
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	p_aamp->SetLLDashServiceData(llData);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->SetLLDashChunkMode(true);

	// Set up stream abstraction to return our real MediaStreamContext
	// which forwards CacheFragmentChunk() to g_mockMediaStreamContext
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(mVideoStreamContext));

	p_aamp->mSinkPaused = true;
	p_aamp->mBufUnderFlowStatus = false;
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mMediaDownloadsEnabled[eMEDIATYPE_VIDEO] = true;

	// Create a buffer for the context
	std::vector<uint8_t> buffer;
	buffer.reserve(1024);

	// Create a valid curl context
	CurlCallbackContext context(p_aamp, buffer);
	context.mediaType = eMEDIATYPE_VIDEO;
	context.contentLength = 1024;
	context.remoteUrl = "http://example.com/video.m3u8";
	context.downloadStartTime = 0;

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackPipelinePausedNoUnderflow - Setup complete, mSinkPaused=%d, mBufUnderFlowStatus=%d",
		p_aamp->mSinkPaused.load(), p_aamp->mBufUnderFlowStatus.load());

	// Simulate paused from live, not AAMP TSB
	EXPECT_CALL(*g_mockMediaStreamContext, IsLocalTSBInjection())
		.WillRepeatedly(Return(false));

	// Check that AAMP is NOT injecting segments if playback is paused by the user
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragmentChunk(_, _, _, _, _, _))
		.Times(0);

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackPipelinePausedNoUnderflow - Calling HandleSSLWriteCallback");

	// Call with valid context - ptr is not NULL, so data processing happens
	char testData[] = "test data";
	size_t result = p_aamp->HandleSSLWriteCallback(testData, strlen(testData), 1, &context);

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackPipelinePausedNoUnderflow - Result: %zu", result);
	// Result should be size*nmemb = strlen(testData)*1
	EXPECT_EQ(result, strlen(testData));
}

TEST_F(PrivAampTests, HandleSSLWriteCallbackPipelinePausedWithUnderflow)
{
	// Test HandleSSLWriteCallback when pipeline is paused and there is underflow
	// injection should not be paused and CacheFragmentChunk() should be called

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackPipelinePausedWithUnderflow - Setting up");

	// Enable AAMP TSB for this test
	p_aamp->SetLocalAAMPTsb(true);

	// Enable LL DASH chunk mode to trigger CacheFragmentChunk calls
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	p_aamp->SetLLDashServiceData(llData);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->SetLLDashChunkMode(true);

	// Set up stream abstraction to return our real MediaStreamContext
	// which forwards CacheFragmentChunk() to g_mockMediaStreamContext
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(mVideoStreamContext));

	p_aamp->mSinkPaused = true;
	p_aamp->mBufUnderFlowStatus = true;
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mMediaDownloadsEnabled[eMEDIATYPE_VIDEO] = true;

	// Create a buffer for the context
	std::vector<uint8_t> buffer;
	const char* dummyData = "dummy data";
	buffer.assign(dummyData, dummyData + strlen(dummyData));

	// Create a valid curl context
	CurlCallbackContext context(p_aamp, buffer);
	context.mediaType = eMEDIATYPE_VIDEO;
	context.contentLength = 1024;
	context.remoteUrl = "http://example.com/video.m3u8";
	context.downloadStartTime = 0;
	context.chunkBoundary = buffer.size(); // Simulate end of chunk

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackPipelinePausedWithUnderflow - Setup complete, mSinkPaused=%d, mBufUnderFlowStatus=%d",
		p_aamp->mSinkPaused.load(), p_aamp->mBufUnderFlowStatus.load());

	// Simulate paused from live, not AAMP TSB
	EXPECT_CALL(*g_mockMediaStreamContext, IsLocalTSBInjection())
		.WillRepeatedly(Return(false));

	// Check that AAMP is injecting segments if playback is paused due to underflow
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragmentChunk(_, _, _, _, _, _))
		.WillOnce(Return(true));

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackPipelinePausedWithUnderflow - Calling HandleSSLWriteCallback");

	// Call with valid context - ptr is not NULL, so data processing happens
	char testData[] = "test data with underflow";
	size_t result = p_aamp->HandleSSLWriteCallback(testData, strlen(testData), 1, &context);

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackPipelinePausedWithUnderflow - Result: %zu", result);
	// Result should be size*nmemb = strlen(testData)*1
	EXPECT_EQ(result, strlen(testData));
}

// Test HandleSSLWriteCallback when ParseBuffer API call fails in chunkInjection mode
TEST_F(PrivAampTests, HandleSSLWriteCallbackWithParseBufferFailure)
{
	// Enable LL DASH chunk mode to trigger CacheFragmentChunk calls
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	p_aamp->SetLLDashServiceData(llData);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->SetLLDashChunkMode(true);

	// Set up stream abstraction to return our real MediaStreamContext
	// which forwards CacheFragmentChunk() to g_mockMediaStreamContext
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(mVideoStreamContext));
	EXPECT_CALL(*g_mockMediaStreamContext, IsLocalTSBInjection())
		.WillRepeatedly(Return(false));
	// In this test, parseBuffer() fails, so no mdat box is detected and CacheFragmentChunk() should not be called
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragmentChunk(_, _, _, _, _, _))
		.Times(0);

	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _))
		.WillOnce(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getMdatBoxCount(_))
		.Times(0);
	EXPECT_CALL(*g_mockIsoBmffBuffer, getChunkedMdatBoxInfo(_, _))
		.Times(0);
	EXPECT_CALL(*g_mockIsoBmffBuffer, getLastMdatBoxIndex())
		.Times(0);
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mMediaDownloadsEnabled[eMEDIATYPE_VIDEO] = true;

	// Create a buffer for the context
	std::vector<uint8_t> buffer;
	buffer.reserve(1024);

	// Create a valid curl context
	CurlCallbackContext context(p_aamp, buffer);
	context.mediaType = eMEDIATYPE_VIDEO;
	context.contentLength = 1024;
	context.remoteUrl = "http://example.com/video.m3u8";
	context.downloadStartTime = 0;
	context.bufferOffset = 0;
	context.chunkBoundary = 0;

	// Call with valid context - ptr is not NULL, so data processing happens
	char testData[] = "test data with parse failure";
	size_t result = p_aamp->HandleSSLWriteCallback(testData, strlen(testData), 1, &context);
	// Result should be size*nmemb
	EXPECT_EQ(result, strlen(testData));
	// Verify that bufferOffset and chunkBoundary remain unchanged
	EXPECT_EQ(context.bufferOffset, 0);
	EXPECT_EQ(context.chunkBoundary, 0);
	EXPECT_FALSE(context.chunkInjectionUsed); // Since CacheFragmentChunk is not called
}

// Test HandleSSLWriteCallback when no mdat detected in chunkInjection mode
TEST_F(PrivAampTests, HandleSSLWriteCallbackWithoutMdat)
{
	// Enable LL DASH chunk mode to trigger CacheFragmentChunk calls
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	p_aamp->SetLLDashServiceData(llData);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->SetLLDashChunkMode(true);

	// Set up stream abstraction to return our real MediaStreamContext
	// which forwards CacheFragmentChunk() to g_mockMediaStreamContext
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(mVideoStreamContext));
	EXPECT_CALL(*g_mockMediaStreamContext, IsLocalTSBInjection())
		.WillRepeatedly(Return(false));
	// In this test, complete mdat is not detected, so CacheFragmentChunk() should not be called
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragmentChunk(_, _, _, _, _, _))
		.Times(0);

	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _))
		.WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getMdatBoxCount(_))
		.WillOnce(Return(false)); // return no mdat for now
	EXPECT_CALL(*g_mockIsoBmffBuffer, getChunkedMdatBoxInfo(_, _))
		.WillOnce(Return(false)); // return no mdat info
	EXPECT_CALL(*g_mockIsoBmffBuffer, getLastMdatBoxIndex())
		.Times(0);
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mMediaDownloadsEnabled[eMEDIATYPE_VIDEO] = true;

	// Create a buffer for the context
	std::vector<uint8_t> buffer;
	buffer.reserve(1024);

	// Create a valid curl context
	CurlCallbackContext context(p_aamp, buffer);
	context.mediaType = eMEDIATYPE_VIDEO;
	context.contentLength = 1024;
	context.remoteUrl = "http://example.com/video.m3u8";
	context.downloadStartTime = 0;
	context.bufferOffset = 0;
	context.chunkBoundary = 0;

	// Call with valid context - ptr is not NULL, so data processing happens
	char testData[] = "test data with zero mdat";
	size_t result = p_aamp->HandleSSLWriteCallback(testData, strlen(testData), 1, &context);
	// Result should be size*nmemb
	EXPECT_EQ(result, strlen(testData));
	// Verify that bufferOffset and chunkBoundary remain unchanged
	EXPECT_EQ(context.bufferOffset, 0);
	EXPECT_EQ(context.chunkBoundary, 0);
	EXPECT_FALSE(context.chunkInjectionUsed); // Since CacheFragmentChunk is not called
}

// Test HandleSSLWriteCallback when a chunked (incomplete) MDAT box is received
// in chunkInjection mode and detected via getChunkedMdatBoxInfo() rather than
// as a complete MDAT counted by getMdatBoxCount(). The 2 iterations simulate
// the chunked MDAT data arriving over multiple callbacks.
TEST_F(PrivAampTests, HandleSSLWriteCallbackWithPartialMp4Chunk)
{
	// Enable LL DASH chunk mode to trigger CacheFragmentChunk calls
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	p_aamp->SetLLDashServiceData(llData);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->SetLLDashChunkMode(true);

	// Set up stream abstraction to return our real MediaStreamContext
	// which forwards CacheFragmentChunk() to g_mockMediaStreamContext
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(mVideoStreamContext));
	EXPECT_CALL(*g_mockMediaStreamContext, IsLocalTSBInjection())
		.WillRepeatedly(Return(false));

	p_aamp->mDownloadsEnabled = true;
	p_aamp->mMediaDownloadsEnabled[eMEDIATYPE_VIDEO] = true;

	// Create a buffer for the context
	std::vector<uint8_t> buffer;
	buffer.reserve(1024);
	const uint8_t initialData[] = "dummy data";
	constexpr size_t initialDataLen = sizeof(initialData) - 1; // Exclude null terminator
	buffer.assign(initialData, initialData + initialDataLen);

	size_t startBufferOffset = buffer.size();
	// Create a valid curl context
	CurlCallbackContext context(p_aamp, buffer);
	context.mediaType = eMEDIATYPE_VIDEO;
	context.contentLength = 1024;
	context.remoteUrl = "http://example.com/video.m3u8";
	context.downloadStartTime = 0;
	// Lets also simulate existing buffer data scenario
	context.bufferOffset = startBufferOffset;
	context.chunkBoundary = 0;

	// Call HandleSSLWriteCallback twice with incremental data to simulate partial (chunked) mdat reception
	char testDataPart1[] = "test data with partial mdat chunk part 1";
	char testDataPart2[] = "test data with partial mdat chunk part 2";
	size_t totalBufSize = strlen(testDataPart1) + strlen(testDataPart2);
	// Lets assume mdat starts from offset 20 to end of buffer
	size_t mdatStart = 20;
	size_t mdatSize = totalBufSize - mdatStart;
	size_t chunkBoundary = startBufferOffset + mdatStart + mdatSize;
	int mdatIndex = 10;
	uint64_t mdatDuration = 90000; // 1 second duration at 90kHz timescale

	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _))
		.WillOnce(Return(true));
	// Return mdat count as 1
	EXPECT_CALL(*g_mockIsoBmffBuffer, getMdatBoxCount(_))
		.WillOnce(Return(false));
	// Return chunked mdat info
	EXPECT_CALL(*g_mockIsoBmffBuffer, getChunkedMdatBoxInfo(_, _))
		.WillOnce(DoAll(
			SetArgReferee<0>(static_cast<size_t>(mdatStart)), // mdat start
			SetArgReferee<1>(static_cast<size_t>(mdatSize)), // mdat size
			Return(true)
		));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getLastMdatBoxIndex())
		.WillOnce(Return(mdatIndex));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTotalChunkDurationInTicks(mdatIndex))
		.WillOnce(Return(mdatDuration)); // 1 second duration at 90kHz timescale

	size_t result1 = p_aamp->HandleSSLWriteCallback(testDataPart1, strlen(testDataPart1), 1, &context);
	// Result should be size*nmemb
	EXPECT_EQ(result1, strlen(testDataPart1));
	// bufferOffset should still be startBufferOffset
	EXPECT_EQ(context.bufferOffset, startBufferOffset);
	// chunkBoundary should be updated to mdat start + mdat size
	EXPECT_EQ(context.chunkBoundary, chunkBoundary);
	EXPECT_EQ(buffer.size(), startBufferOffset + strlen(testDataPart1));
	EXPECT_FALSE(context.chunkInjectionUsed); // Since CacheFragmentChunk is not called

	// In this test, CacheFragmentChunk() should be called exactly once when buffer reaches chunk boundary.
	// This happens in the second call to HandleSSLWriteCallback when the complete chunked mdat is received in the buffer. The first call should not trigger CacheFragmentChunk() as the chunk is not complete yet.
	// Lets make this a strict check using expected values
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragmentChunk(eMEDIATYPE_VIDEO, buffer.data() + startBufferOffset, chunkBoundary - startBufferOffset, _, _, mdatDuration))
		.WillOnce(Return(true));

	size_t result = p_aamp->HandleSSLWriteCallback(testDataPart2, strlen(testDataPart2), 1, &context);
	// Result should be size*nmemb
	EXPECT_EQ(result, strlen(testDataPart2));
	// Verify that bufferOffset is updated to total mdat size
	EXPECT_EQ(context.bufferOffset, chunkBoundary);
	// chunkBoundary should be reset
	EXPECT_EQ(context.chunkBoundary, 0);
	EXPECT_EQ(buffer.size(), startBufferOffset + totalBufSize);
	EXPECT_TRUE(context.chunkInjectionUsed); // Since CacheFragmentChunk is invoked now
}

// Test HandleSSLWriteCallback when multiple mdat boxes are received
TEST_F(PrivAampTests, HandleSSLWriteCallbackWithMultipleMdatBoxes)
{
	// Enable LL DASH chunk mode
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	p_aamp->SetLLDashServiceData(llData);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->SetLLDashChunkMode(true);

	// Set up stream abstraction to return our real MediaStreamContext
	// which forwards CacheFragmentChunk() to g_mockMediaStreamContext
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(mVideoStreamContext));
	EXPECT_CALL(*g_mockMediaStreamContext, IsLocalTSBInjection())
		.WillRepeatedly(Return(false));

	p_aamp->mDownloadsEnabled = true;
	p_aamp->mMediaDownloadsEnabled[eMEDIATYPE_VIDEO] = true;

	// Create a buffer for the context
	std::vector<uint8_t> buffer;
	buffer.reserve(2048);

	// Create a valid curl context
	CurlCallbackContext context(p_aamp, buffer);
	context.mediaType = eMEDIATYPE_VIDEO;
	context.contentLength = 2048;
	context.remoteUrl = "http://example.com/video.m3u8";
	context.downloadStartTime = 0;
	context.bufferOffset = 0;
	context.chunkBoundary = 0;

	// Simulate receiving data with multiple mdat boxes
	// First mdat: offset 10, size 100 (boundary at 110)
	// Second mdat: offset 150, size 120 (boundary at 270)
	// Third mdat: offset 300, size 150 (boundary at 450)
	char testData[] = "test data with multiple mdat boxes in fragmented MP4 format";
	size_t thirdMdatStart = 300;
	size_t thirdMdatSize = 150;
	size_t lastMdatBoundary = thirdMdatStart + thirdMdatSize; // Should use the last mdat
	uint64_t totalChunkDuration = 90000; // 1 second duration at 90kHz timescale

	// First return true, so that boundary detection logic in HandleSSLWriteCallback can proceed
	// Second return false, as its not the scope of this test. This call will be made to check if a new
	// boundary can be detected in the remaining buffer.
	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _))
		.WillOnce(Return(true))
		.WillOnce(Return(false));

	// Return mdat count as 3 (multiple fragments in buffer)
	EXPECT_CALL(*g_mockIsoBmffBuffer, getMdatBoxCount(_))
		.WillOnce(DoAll(
			SetArgReferee<0>(static_cast<size_t>(3)),
			Return(true)
		));

	// getMdatBoxInfo will be called with index 2 (count - 1) to get the last mdat
	EXPECT_CALL(*g_mockIsoBmffBuffer, getMdatBoxInfo(2, _, _))
		.WillOnce(DoAll(
			SetArgReferee<1>(static_cast<size_t>(thirdMdatStart)),
			SetArgReferee<2>(static_cast<size_t>(thirdMdatSize)),
			Return(true)
		));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getChunkedMdatBoxInfo(_, _))
		.Times(0); // Not expected to be called in this test
	EXPECT_CALL(*g_mockIsoBmffBuffer, getLastMdatBoxIndex())
		.WillOnce(Return(2));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTotalChunkDurationInTicks(2))
		.WillOnce(Return(totalChunkDuration)); // 1 second duration at 90kHz timescale

	size_t result = p_aamp->HandleSSLWriteCallback(testData, strlen(testData), 1, &context);
	EXPECT_EQ(result, strlen(testData));

	// Verify that chunkBoundary was identified as the last mdat boundary
	EXPECT_EQ(context.chunkBoundary, lastMdatBoundary);

	// Now send more data to complete the chunk
	std::vector<char> additionalData(500, 'X');

	// CacheFragmentChunk should be called once with data up to the last mdat boundary
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragmentChunk(eMEDIATYPE_VIDEO, _, lastMdatBoundary, _, _, totalChunkDuration))
		.WillOnce(Return(true));

	size_t result2 = p_aamp->HandleSSLWriteCallback(additionalData.data(), additionalData.size(), 1, &context);
	EXPECT_EQ(result2, additionalData.size());

	// After receiving enough data, bufferOffset should be updated to the boundary
	EXPECT_EQ(context.bufferOffset, lastMdatBoundary);
	// chunkBoundary should be reset
	EXPECT_EQ(context.chunkBoundary, 0);
	EXPECT_EQ(buffer.size(), strlen(testData) + additionalData.size());
	EXPECT_TRUE(context.chunkInjectionUsed); // Since CacheFragmentChunk is invoked
}

// Test HandleSSLWriteCallback when CheckForChunkEarlyAbort returns true
TEST_F(PrivAampTests, HandleSSLWriteCallbackWithChunkEarlyAbort)
{
	AAMPLOG_INFO("Test: HandleSSLWriteCallbackWithChunkEarlyAbort - Setting up");

	// Enable LL DASH chunk mode to trigger CacheFragmentChunk calls
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	p_aamp->SetLLDashServiceData(llData);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->SetLLDashChunkMode(true);

	// Set up stream abstraction to return our real MediaStreamContext
	// which forwards CacheFragmentChunk() to g_mockMediaStreamContext
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(mVideoStreamContext));
	EXPECT_CALL(*g_mockMediaStreamContext, IsLocalTSBInjection())
		.WillRepeatedly(Return(false));
	// In this test, CheckForChunkEarlyAbort() returns true, so CacheFragmentChunk() should not be called
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragmentChunk(_, _, _, _, _, _))
		.Times(0);

	// No need to mock IsoBmffBuffer APIs
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mMediaDownloadsEnabled[eMEDIATYPE_VIDEO] = true;

	// Create a buffer for the context
	std::vector<uint8_t> buffer;
	const uint8_t testData[] = "dummy data";
	constexpr size_t testDataLen = sizeof(testData) - 1; // Exclude null terminator
	buffer.assign(testData, testData + testDataLen);
	char inputData[] = "test data with chunk early abort";
	constexpr size_t inputDataLen = sizeof(inputData) - 1; // Exclude null terminator
	buffer.reserve(1024);

	// Create a valid curl context
	CurlCallbackContext context(p_aamp, buffer);
	context.mediaType = eMEDIATYPE_VIDEO;
	context.contentLength = 1024;
	context.remoteUrl = "http://example.com/video.m3u8";
	context.downloadStartTime = NOW_STEADY_TS_MS - 1000;
	context.bufferOffset = 0; // CheckForChunkEarlyAbort() is called when bufferOffset == 0
	context.chunkBoundary = testDataLen + inputDataLen; // simulates first chunk fully downloaded
	context.dataTransferStartTime = NOW_STEADY_TS_MS - 10; //10ms - shorter time reduces sensitivity to scheduling jitter
	context.earlyAbortEnabled = true;
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
		.WillOnce(Return(80));
	// bps = 42 bytes * 8000 / 10ms = 33600
	context.profileBps = 50000; // 50000*0.8 = 40000 is greater than bps, triggering early abort

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackWithChunkEarlyAbort - Calling HandleSSLWriteCallback");

	size_t result = p_aamp->HandleSSLWriteCallback(inputData, inputDataLen, 1, &context);

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackWithChunkEarlyAbort - Result: %zu", result);
	// Result should be 0 as callback was aborted
	EXPECT_EQ(result, 0);
	// Verify that bufferOffset remain unchanged and abortReason updated
	EXPECT_EQ(context.bufferOffset, 0);
	EXPECT_EQ(context.abortReason, eCURL_ABORT_REASON_FIRST_CHUNK_SLOW);
	EXPECT_FALSE(context.chunkInjectionUsed); // Since CacheFragmentChunk is not called
}

// Test HandleSSLWriteCallback when CacheFragmentChunk fails
// Validates that bufferOffset, chunkBoundary, and chunkDurationInTicks are not updated when caching fails
TEST_F(PrivAampTests, HandleSSLWriteCallbackCacheFragmentChunkFailure)
{
	AAMPLOG_INFO("Test: HandleSSLWriteCallbackCacheFragmentChunkFailure - Setting up");

	// Enable LL DASH chunk mode to trigger CacheFragmentChunk calls
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	p_aamp->SetLLDashServiceData(llData);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->SetLLDashChunkMode(true);

	// Set up stream abstraction to return our real MediaStreamContext
	// which forwards CacheFragmentChunk() to g_mockMediaStreamContext
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(mVideoStreamContext));
	EXPECT_CALL(*g_mockMediaStreamContext, IsLocalTSBInjection())
		.WillRepeatedly(Return(false));

	p_aamp->mDownloadsEnabled = true;
	p_aamp->mMediaDownloadsEnabled[eMEDIATYPE_VIDEO] = true;

	// Create a buffer for the context
	std::vector<uint8_t> buffer;
	const uint8_t initialData[] = "initial buffer data";
	constexpr size_t initialDataLen = sizeof(initialData) - 1;
	buffer.assign(initialData, initialData + initialDataLen);
	buffer.reserve(1024);

	size_t startBufferOffset = buffer.size();

	// Create a valid curl context
	CurlCallbackContext context(p_aamp, buffer);
	context.mediaType = eMEDIATYPE_VIDEO;
	context.contentLength = 1024;
	context.remoteUrl = "http://example.com/video.m3u8";
	context.downloadStartTime = 0;
	context.bufferOffset = startBufferOffset;
	context.chunkBoundary = 0;

	// Simulate receiving chunk data
	char testData[] = "test data with mdat chunk";
	size_t mdatStart = 10;
	size_t mdatSize = 50;
	size_t expectedChunkBoundary = startBufferOffset + mdatStart + mdatSize;
	int mdatIndex = 5;
	uint64_t expectedChunkDuration = 180000; // 2 seconds at 90kHz timescale

	// First callback - identify chunk boundary
	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _))
		.WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getMdatBoxCount(_))
		.WillOnce(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getChunkedMdatBoxInfo(_, _))
		.WillOnce(DoAll(
			SetArgReferee<0>(static_cast<size_t>(mdatStart)),
			SetArgReferee<1>(static_cast<size_t>(mdatSize)),
			Return(true)
		));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getLastMdatBoxIndex())
		.WillOnce(Return(mdatIndex));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTotalChunkDurationInTicks(mdatIndex))
		.WillOnce(Return(expectedChunkDuration));

	size_t result1 = p_aamp->HandleSSLWriteCallback(testData, strlen(testData), 1, &context);
	EXPECT_EQ(result1, strlen(testData));
	EXPECT_EQ(context.bufferOffset, startBufferOffset);
	EXPECT_EQ(context.chunkBoundary, expectedChunkBoundary);
	EXPECT_EQ(context.chunkDurationInTicks, expectedChunkDuration);
	EXPECT_FALSE(context.chunkInjectionUsed);

	// Save the state before the failing CacheFragmentChunk call
	size_t savedBufferOffset = context.bufferOffset;
	size_t savedChunkBoundary = context.chunkBoundary;
	uint64_t savedChunkDuration = context.chunkDurationInTicks;

	// Second callback - enough data to trigger caching, but CacheFragmentChunk will fail
	char additionalData[] = "additional data to complete the chunk and trigger caching";
	
	// Mock CacheFragmentChunk to return false (failure scenario)
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragmentChunk(eMEDIATYPE_VIDEO, _, _, _, _, expectedChunkDuration))
		.WillOnce(Return(false));

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackCacheFragmentChunkFailure - Calling with additional data");

	size_t result2 = p_aamp->HandleSSLWriteCallback(additionalData, strlen(additionalData), 1, &context);

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackCacheFragmentChunkFailure - Result: %zu", result2);

	// Result should be the bytes written (callback continues despite cache failure)
	EXPECT_EQ(result2, strlen(additionalData));

	// Critical assertions: When CacheFragmentChunk fails, bufferOffset and chunk state must NOT be updated
	EXPECT_EQ(context.bufferOffset, savedBufferOffset)
		<< "bufferOffset should not advance when CacheFragmentChunk fails";
	EXPECT_EQ(context.chunkBoundary, savedChunkBoundary)
		<< "chunkBoundary should not be reset when CacheFragmentChunk fails";
	EXPECT_EQ(context.chunkDurationInTicks, savedChunkDuration)
		<< "chunkDurationInTicks should not be reset when CacheFragmentChunk fails";
	EXPECT_FALSE(context.chunkInjectionUsed)
		<< "chunkInjectionUsed should remain false when CacheFragmentChunk fails";

	AAMPLOG_INFO("Test: HandleSSLWriteCallbackCacheFragmentChunkFailure - Completed successfully");
}

// Test when a chunk boundary is identified in first iteration and then we receive the full chunk
// and another full chunk in the next iteration. This tests that CacheFragmentChunk() is called for both chunks.
// 1. Chunked MDAT with size, chunkBoundary is updated
// 2. Full MDAT + Another Full MDAT, CacheFragmentChunk() should be called for both chunks.
TEST_F(PrivAampTests, HandleSSLWriteCallbackWithMultipleChunks)
{
	// Enable LL DASH chunk mode to trigger CacheFragmentChunk calls
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	p_aamp->SetLLDashServiceData(llData);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->SetLLDashChunkMode(true);

	// Set up stream abstraction to return our real MediaStreamContext
	// which forwards CacheFragmentChunk() to g_mockMediaStreamContext
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(mVideoStreamContext));
	EXPECT_CALL(*g_mockMediaStreamContext, IsLocalTSBInjection())
		.WillRepeatedly(Return(false));

	p_aamp->mDownloadsEnabled = true;
	p_aamp->mMediaDownloadsEnabled[eMEDIATYPE_VIDEO] = true;

	// Create a buffer for the context
	std::vector<uint8_t> buffer;
	buffer.reserve(1024);
	const uint8_t initialData[] = "dummy data";
	constexpr size_t initialDataLen = sizeof(initialData) - 1; // Exclude null terminator
	buffer.assign(initialData, initialData + initialDataLen);

	size_t startBufferOffset = buffer.size();
	// Create a valid curl context
	CurlCallbackContext context(p_aamp, buffer);
	context.mediaType = eMEDIATYPE_VIDEO;
	context.contentLength = 1024;
	context.remoteUrl = "http://example.com/video.m3u8";
	context.downloadStartTime = 0;
	// Lets also simulate existing buffer data scenario
	context.bufferOffset = startBufferOffset;
	context.chunkBoundary = 0;

	// Call HandleSSLWriteCallback twice with incremental data to simulate partial (chunked) mdat reception
	char testDataPart1[] = "test data with partial mdat chunk 1 part 1";
	char testDataPart2[] = "test data with partial mdat chunk 1 part 2 + full mdat chunk 2";
	size_t totalBufSize = strlen(testDataPart1) + strlen(testDataPart2);
	size_t chunk1OffsetInBuffer2 = 10;
	size_t chunk1Size = strlen(testDataPart1) + chunk1OffsetInBuffer2; // second buffer includes remaining chunk 1 and full chunk 2
	// Lets assume mdat starts from offset 20 to end of buffer
	size_t chunk1MdatStart = 20;
	size_t chunk1MdatSize = chunk1Size - chunk1MdatStart;
	size_t chunk1Boundary = startBufferOffset + chunk1MdatStart + chunk1MdatSize;
	size_t chunk2MdatStart = 20;
	// Lets assume chunk2 occupies the full testDataPart2 after chunk1
	size_t chunk2MdatSize = strlen(testDataPart2) - (chunk2MdatStart + chunk1OffsetInBuffer2);
	size_t chunk2Boundary = startBufferOffset + chunk1Size + chunk2MdatStart + chunk2MdatSize;
	int mdatIndex = 1;
	uint64_t mdatDuration = 90000; // 1 second duration at 90kHz timescale

	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _))
		.WillOnce(Return(true));
	// Return mdat parse as false, since its chunked mdat
	EXPECT_CALL(*g_mockIsoBmffBuffer, getMdatBoxCount(_))
		.WillOnce(Return(false));
	// Return chunked mdat info
	EXPECT_CALL(*g_mockIsoBmffBuffer, getChunkedMdatBoxInfo(_, _))
		.WillOnce(DoAll(
			SetArgReferee<0>(static_cast<size_t>(chunk1MdatStart)), // mdat start
			SetArgReferee<1>(static_cast<size_t>(chunk1MdatSize)), // mdat size
			Return(true)
		));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getLastMdatBoxIndex())
		.WillOnce(Return(mdatIndex));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTotalChunkDurationInTicks(mdatIndex))
		.WillOnce(Return(mdatDuration)); // 1 second duration at 90kHz timescale

	size_t result1 = p_aamp->HandleSSLWriteCallback(testDataPart1, strlen(testDataPart1), 1, &context);
	// Result should be size*nmemb
	EXPECT_EQ(result1, strlen(testDataPart1));
	// bufferOffset should still be startBufferOffset
	EXPECT_EQ(context.bufferOffset, startBufferOffset);
	// chunkBoundary should be updated to chunk 1 mdat start + chunk 1 mdat size
	EXPECT_EQ(context.chunkBoundary, chunk1Boundary);
	EXPECT_EQ(buffer.size(), startBufferOffset + strlen(testDataPart1));
	EXPECT_FALSE(context.chunkInjectionUsed); // Since CacheFragmentChunk is not called

	// ==================================== Second call to HandleSSLWriteCallback with testDataPart2 =======================
	// Expecting IdentifyMp4ChunkBoundary call for detecting chunk2 in the remaining buffer after chunk1 is cached
	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _))
		.WillOnce(Return(true));
	// Return mdat parse as false, since its chunked mdat
	EXPECT_CALL(*g_mockIsoBmffBuffer, getMdatBoxCount(_))
		.WillOnce(Return(false));
	// Return chunked mdat info
	EXPECT_CALL(*g_mockIsoBmffBuffer, getChunkedMdatBoxInfo(_, _))
		.WillOnce(DoAll(
			SetArgReferee<0>(static_cast<size_t>(chunk2MdatStart)), // mdat start
			SetArgReferee<1>(static_cast<size_t>(chunk2MdatSize)), // mdat size
			Return(true)
		));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getLastMdatBoxIndex())
		.WillOnce(Return(mdatIndex));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTotalChunkDurationInTicks(mdatIndex))
		.WillOnce(Return(mdatDuration)); // 1 second duration at 90kHz timescale

	// In this test, CacheFragmentChunk() should be called twice. Once when buffer reaches chunk boundary and second for the new chunk 2.
	// This happens in the second call to HandleSSLWriteCallback when the complete chunked mdat is received in the buffer. The first call should not trigger CacheFragmentChunk() as the chunk is not complete yet.
	// Lets make this a strict check using expected values
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragmentChunk(eMEDIATYPE_VIDEO, buffer.data() + startBufferOffset, chunk1Boundary - startBufferOffset, _, _, mdatDuration))
		.WillOnce(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragmentChunk(eMEDIATYPE_VIDEO, buffer.data() + chunk1Boundary, chunk2Boundary - chunk1Boundary, _, _, mdatDuration))
		.WillOnce(Return(true));

	size_t result = p_aamp->HandleSSLWriteCallback(testDataPart2, strlen(testDataPart2), 1, &context);
	// Result should be size*nmemb
	EXPECT_EQ(result, strlen(testDataPart2));
	// Verify that bufferOffset is updated to total mdat size
	EXPECT_EQ(context.bufferOffset, chunk2Boundary);
	EXPECT_EQ(context.bufferOffset, buffer.size());
	// chunkBoundary should be reset
	EXPECT_EQ(context.chunkBoundary, 0);
	EXPECT_EQ(buffer.size(), startBufferOffset + totalBufSize);
	EXPECT_TRUE(context.chunkInjectionUsed); // Since CacheFragmentChunk is called
}

TEST_F(PrivAampTests, RunPausePositionMonitoringTest)
{
	p_aamp->RunPausePositionMonitoring();

	EXPECT_NE(p_aamp->rate,1);
	EXPECT_FALSE(p_aamp->mSinkPaused.load());
}

TEST_F(PrivAampTests, StartPausePositionMonitoringTest1)
{
	p_aamp->StartPausePositionMonitoring(12347865293656786);

	p_aamp->StartPausePositionMonitoring(-10);

	p_aamp->StartPausePositionMonitoring(0);

	p_aamp->StartPausePositionMonitoring(1000);
	p_aamp->StartPausePositionMonitoring(100.0 * 1000);

	p_aamp->StartPausePositionMonitoring(200.0 * 1000);
	p_aamp->StartPausePositionMonitoring(-100.0 * 1000);

	p_aamp->StartPausePositionMonitoring(LLONG_MIN);
	p_aamp->StartPausePositionMonitoring(LLONG_MAX);
}

TEST_F(PrivAampTests, StopPausePositionMonitoringTest)
{
	p_aamp->StopPausePositionMonitoring("sampleString");
	EXPECT_EQ(p_aamp->mPausePositionMilliseconds,-1);
}

TEST_F(PrivAampTests,WaitForDiscontinuityProcessToCompleteTest)
{
	p_aamp->WaitForDiscontinuityProcessToComplete();
	p_aamp->UnblockWaitForDiscontinuityProcessToComplete();
}

TEST_F(PrivAampTests,CompleteDiscontinuityDataDeliverForPTSRestamp)
{
	p_aamp->CompleteDiscontinuityDataDeliverForPTSRestamp(eMEDIATYPE_VIDEO);
	p_aamp->CompleteDiscontinuityDataDeliverForPTSRestamp(eMEDIATYPE_AUDIO);
}

TEST_F(PrivAampTests,SetIsPeriodChangeMarkedTest)
{
	p_aamp->SetIsPeriodChangeMarked(true);
	bool flag = p_aamp->GetIsPeriodChangeMarked();
	p_aamp->SetIsPeriodChangeMarked(false);
	EXPECT_FALSE(p_aamp->GetIsPeriodChangeMarked());
}

TEST_F(PrivAampTests,SyncLockTest)
{
	auto lock = p_aamp->SyncLock();
	// lock released automatically at end of scope
}
TEST_F(PrivAampTests,GetVideoPTSTest)
{
	uint64_t videoPTS = p_aamp->GetVideoPTS();

	EXPECT_EQ(videoPTS,0);
}

TEST_F(PrivAampTests,MonitorProgressTest1)
{
	//checking different boolean values
	p_aamp->MonitorProgress(TRUE,TRUE);

	p_aamp->ReportAdProgress(TRUE);
}
TEST_F(PrivAampTests,MonitorProgressTest2)
{
	//checking different boolean values
	p_aamp->MonitorProgress(TRUE,FALSE);

	p_aamp->ReportAdProgress(FALSE);
}
TEST_F(PrivAampTests,MonitorProgressTest3)
{
	//checking different boolean values
	p_aamp->MonitorProgress(FALSE,TRUE);

	p_aamp->ReportAdProgress(TRUE);
}
TEST_F(PrivAampTests,MonitorProgressTest4)
{
	//checking different boolean values
	p_aamp->MonitorProgress(FALSE,FALSE);

	p_aamp->ReportAdProgress(FALSE);
}
TEST_F(PrivAampTests,MonitorProgressTest5)
{
	bool sync = true;
	bool beginningOfStream = true;
	p_aamp->SetState(eSTATE_SEEKING, true);
	p_aamp->MonitorProgress(sync,beginningOfStream);
}
TEST_F(PrivAampTests,MonitorProgressTest6)
{
	bool sync = true;
	bool beginningOfStream = true;

	bool mDownloadsEnabled = true;
	p_aamp->SetState(eSTATE_PAUSED, true);

	p_aamp->ReportAdProgress(sync);

	p_aamp->MonitorProgress(sync,beginningOfStream);
}

/**
 * @brief Test MonitorProgress when rewinding reaches the beginning of the TSB.
 * Verifies that PlayFromTsbStart() is called and rate is reset to normal play.
 */
TEST_F(PrivAampTests, MonitorProgressRewindToBeginningOfTSB)
{
	constexpr double REWIND_RATE = -4.0;
	constexpr double CULLED_SECONDS = 10.0;
	constexpr double DURATION_SECONDS = 100.0;

	// Setup: Configure player for rewind scenario reaching BOS
	p_aamp->rate = REWIND_RATE;
	p_aamp->seek_pos_seconds = 0.0;
	p_aamp->culledSeconds = CULLED_SECONDS;
	p_aamp->durationSeconds = DURATION_SECONDS;
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mSinkPaused = false;
	p_aamp->SetState(eSTATE_PLAYING, true);
	p_aamp->SetLocalAAMPTsb(true);
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;

	// Mock StreamAbstraction - Set it up before calling MonitorProgress
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();

	// Setup mocks for the flow
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	// Expect NotifySpeedChanged to be called with AAMP_NORMAL_PLAY_RATE
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(AAMP_NORMAL_PLAY_RATE), _)).Times(1);

	// Call MonitorProgress - position will be less than start (culledSeconds * 1000)
	// This triggers PlayFromTsbStart()
	p_aamp->MonitorProgress(true, false);

	// Verify rate was reset to normal play rate
	EXPECT_FLOAT_EQ(p_aamp->rate, AAMP_NORMAL_PLAY_RATE);

	// Note: seek_pos_seconds gets modified by TuneHelper()
	EXPECT_DOUBLE_EQ(p_aamp->seek_pos_seconds, 0.0);
}

/**
 * @brief Test MonitorProgress with parameter beginningOfStream set to true.
 * Verifies that PlayFromTsbStart() is called and rate is reset to normal play.
 */
TEST_F(PrivAampTests, MonitorProgressBeginningOfTSBDetected)
{
	constexpr double REWIND_RATE = -4.0;
	constexpr double CULLED_SECONDS = 0.0;
	constexpr double DURATION_SECONDS = 100.0;

	// Setup: Configure player for rewind scenario reaching BOS
	p_aamp->rate = REWIND_RATE;
	p_aamp->seek_pos_seconds = 0.0;
	p_aamp->culledSeconds = CULLED_SECONDS;
	p_aamp->durationSeconds = DURATION_SECONDS;
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mSinkPaused = false;
	p_aamp->SetState(eSTATE_PLAYING, true);
	p_aamp->SetLocalAAMPTsb(true);
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;

	// Mock StreamAbstraction - Set it up before calling MonitorProgress
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();

	// Setup mocks for the flow
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	// Expect NotifySpeedChanged to be called with AAMP_NORMAL_PLAY_RATE
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(AAMP_NORMAL_PLAY_RATE), _)).Times(1);

	// Call MonitorProgress() with beginningOfStream set to true, this triggers PlayFromTsbStart()
	p_aamp->MonitorProgress(true, true);

	// Verify rate was reset to normal play rate
	EXPECT_FLOAT_EQ(p_aamp->rate, AAMP_NORMAL_PLAY_RATE);

	// Note: seek_pos_seconds gets modified by TuneHelper()
	EXPECT_DOUBLE_EQ(p_aamp->seek_pos_seconds, 0.0);
}

/**
 * @brief Regression test for PR #1345.
 *
 * When rewinding reaches BoS during VoD ad playback, JSPP relies on the order
 * of the events. This test guarantees that the order is not altered.
 */
TEST_F(PrivAampTests, MonitorProgressRewindToBoS_ProgressBeforeSpeedChange)
{
	constexpr double REWIND_RATE = -4.0;
	constexpr double CULLED_SECONDS = 10.0;
	constexpr double DURATION_SECONDS = 100.0;

	// Setup: configure player for rewind scenario reaching BoS.
	p_aamp->rate = REWIND_RATE;
	p_aamp->seek_pos_seconds = 0.0;
	p_aamp->culledSeconds = CULLED_SECONDS;
	p_aamp->durationSeconds = DURATION_SECONDS;
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mSinkPaused = false;
	p_aamp->SetState(eSTATE_PLAYING, true);
	p_aamp->SetLocalAAMPTsb(true);
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();

	// Pretend a CDAI ad placement is in progress on this player. This is
	// what makes ReportAdProgress() actually emit an
	// AAMP_EVENT_AD_PLACEMENT_PROGRESS event; with an empty mAdProgressId
	// it would early-return and the ordering bug would be invisible.
	// trickStartUTCMS must be non-negative to enable ProgressEvent
	// emission inside MonitorProgress(); without this the regular
	// AAMP_EVENT_PROGRESS for this tick would be suppressed.
	p_aamp->trickStartUTCMS = 1;
	p_aamp->mAdProgressId = "ad-1";
	p_aamp->mAdAbsoluteStartTime = 0;
	p_aamp->mAdDuration = 1000;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_))
		.WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	// Ordering assertion: in the BoS branch MonitorProgress() emits, in
	// order, AAMP_EVENT_AD_PLACEMENT_PROGRESS (from ReportAdProgress),
	// AAMP_EVENT_PROGRESS (the regular ProgressEvent for this tick), and
	// finally AAMP_EVENT_SPEED_CHANGED (from PlayFromTsbStart resetting
	// the rate). InSequence enforces the relative order.
	testing::InSequence seq;
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(AnEventOfType(AAMP_EVENT_AD_PLACEMENT_PROGRESS), _)).Times(1);
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(AnEventOfType(AAMP_EVENT_PROGRESS), _)).Times(1);
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(SpeedChanged(AAMP_NORMAL_PLAY_RATE), _)).Times(1);

	// Trigger BoS handling. position < start (culledSeconds*1000) ensures
	// the reachedStart branch is taken in MonitorProgress().
	p_aamp->MonitorProgress(true, false);
}

/**
 * @brief Regression test for the de-dupe edge case (Copilot review on PR #1345).
 *
 * When the previous tick already reported position == start, the de-dupe logic
 * (mReportProgressPosn == position) would normally suppress AAMP_EVENT_PROGRESS.
 * This test verifies that the progress event is still emitted before the speed
 * change when reachedStart bypasses the de-dupe.
 */
TEST_F(PrivAampTests, MonitorProgressRewindToBoS_DeDupeBypassedOnReachedStart)
{
	constexpr double REWIND_RATE = -4.0;
	constexpr double CULLED_SECONDS = 10.0;
	constexpr double DURATION_SECONDS = 100.0;

	// Setup: configure player for rewind scenario.
	p_aamp->rate = REWIND_RATE;
	p_aamp->seek_pos_seconds = CULLED_SECONDS; // position == start on first call
	p_aamp->culledSeconds = CULLED_SECONDS;
	p_aamp->durationSeconds = DURATION_SECONDS;
	p_aamp->mAbsoluteEndPosition = CULLED_SECONDS + DURATION_SECONDS;
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mSinkPaused = false;
	p_aamp->SetState(eSTATE_PLAYING, true);
	p_aamp->SetLocalAAMPTsb(true);
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();

	p_aamp->trickStartUTCMS = 1;
	p_aamp->mAdProgressId = "ad-1";
	p_aamp->mAdAbsoluteStartTime = 0;
	p_aamp->mAdDuration = 1000;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));
	// Enable GstPositionQuery so we control position via mock sink rather
	// than the elapsed-time calculation which is non-deterministic.
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableGstPositionQuery))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_))
		.WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	// Sink reports 0 relative position; final position = seek_pos_seconds * 1000.
	EXPECT_CALL(*g_mockAampGstPlayer, GetPositionMilliseconds())
		.WillRepeatedly(Return(0));

	// First call: position = seek_pos_seconds*1000 = 10000 = start.
	// No reachedStart triggered; progress event is sent, setting
	// mReportProgressPosn = start internally (the de-dupe anchor).
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(_, _)).Times(testing::AnyNumber());
	p_aamp->MonitorProgress(true, false);

	// Now set seek_pos_seconds = 0 so that position < start on the next call.
	p_aamp->seek_pos_seconds = 0.0;

	// Clear generic expectations and set ordering requirements for the
	// second call: progress must still be emitted despite de-dupe match.
	testing::Mock::VerifyAndClearExpectations(g_mockAampEventManager.get());

	testing::InSequence seq;
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(AnEventOfType(AAMP_EVENT_AD_PLACEMENT_PROGRESS), _)).Times(1);
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(AnEventOfType(AAMP_EVENT_PROGRESS), _)).Times(1);
	EXPECT_CALL(*g_mockAampEventManager,
		SendEvent(SpeedChanged(AAMP_NORMAL_PLAY_RATE), _)).Times(1);

	// Second call: position (0) < start (10000) → reachedStart = true.
	// De-dupe (mReportProgressPosn == position after clamping) is bypassed.
	p_aamp->MonitorProgress(true, false);
}

/**
 * @brief Regression test for Positive Live latency value.
 *
 * Verifies that live latency is never negative during TSB-less linear HLS
 * playback. Before the fix, start/end were overwritten to -1 (XRE sentinel)
 * before HLS latency was calculated (latency = end - position), producing a
 * large negative latency value. The fix moves the sentinel assignment to after
 * the latency calculation.
 */
TEST_F(PrivAampTests, MonitorProgress_TsbLessLinearHLS_LatencyNonNegative)
{
	constexpr double CULLED_SECONDS = 0.0;
	constexpr double DURATION_SECONDS = 1000.0;
	constexpr double SEEK_POS_SECONDS = 100.0;

	// Setup: TSB-less linear HLS live playback
	p_aamp->SetState(eSTATE_PLAYING, true);
	p_aamp->mDownloadsEnabled = true;
	p_aamp->rate = AAMP_NORMAL_PLAY_RATE;
	p_aamp->mSinkPaused = false;
	p_aamp->mMediaFormat = eMEDIAFORMAT_HLS;
	p_aamp->SetIsLiveStream(true);
	p_aamp->SetContentType("LINEAR_TV");
	p_aamp->mFogTSBEnabled = false;
	p_aamp->SetLocalAAMPTsb(false);
	p_aamp->durationSeconds = DURATION_SECONDS;
	p_aamp->culledSeconds = CULLED_SECONDS;
	p_aamp->seek_pos_seconds = SEEK_POS_SECONDS;
	p_aamp->trickStartUTCMS = -1;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	p_aamp->MonitorProgress(true, false);

	// Live latency must be non-negative after the fix.
	EXPECT_GE(p_aamp->GetCurrentLatencyMs(), 0L);
}

TEST_F(PrivAampTests,UpdateDurationTest)
{
	p_aamp->UpdateDuration(232.436);

	p_aamp->UpdateDuration(0);
	p_aamp->UpdateDuration(232436.232436);
	p_aamp->UpdateCullingState(232436.232436);

	p_aamp->UpdateDuration(232.1234567891234567890);
	p_aamp->UpdateDuration(232.12345678912345678901323254);
	p_aamp->UpdateDuration(232.12345678901234567890123456789);
	EXPECT_EQ(p_aamp->durationSeconds,232.12345678901234567890123456789);

	p_aamp->UpdateDuration(-10.00);
	EXPECT_EQ(p_aamp->durationSeconds,-10.00);
}

TEST_F(PrivAampTests,UpdateCullingStateTest)
{
	p_aamp->UpdateCullingState(0);
	p_aamp->UpdateCullingState(232.1234567891234567890);
	p_aamp->UpdateCullingState(232.123456789123456789035345);
	p_aamp->UpdateCullingState(232.12345678901234567890123456789);

	EXPECT_NE(p_aamp->culledSeconds,232.12345678901234567890123456789);
	p_aamp->UpdateCullingState(-10.00);
	EXPECT_NE(p_aamp->culledSeconds,-10.00);

	p_aamp->mSinkPaused=true;
	p_aamp->rate=4;
	p_aamp->mPausedBehavior = ePAUSED_BEHAVIOR_LIVE_IMMEDIATE;
	EXPECT_FALSE(p_aamp->mSeekFromPausedState);

	p_aamp->mAutoResumeTaskPending = false;
	EXPECT_FALSE(p_aamp->mAutoResumeTaskPending);
}

/**
 * @class TestEventListener
 * @brief Test implementation of EventListener for unit tests
 */
class TestEventListener : public EventListener
{
public:
	void SendEvent(const AAMPEventPtr &event) override
	{
		// Empty implementation for testing
	}
};

TEST_F(PrivAampTests,AddEventListenerTest)
{
	std::shared_ptr<EventListener> eventListener = std::make_shared<TestEventListener>();
	p_aamp->AddEventListener(AAMP_EVENT_CONTENT_PROTECTION_DATA_UPDATE,eventListener);
	p_aamp->RemoveEventListener(AAMP_EVENT_CONTENT_PROTECTION_DATA_UPDATE,eventListener);

	EXPECT_FALSE(p_aamp->IsEventListenerAvailable(AAMP_EVENT_CONTENT_PROTECTION_DATA_UPDATE));


	AAMPEventType eventType=AAMP_EVENT_HTTP_RESPONSE_HEADER;
	bool flag = p_aamp->IsEventListenerAvailable(eventType);
	EXPECT_FALSE(flag);


	flag = p_aamp->IsEventListenerAvailable(AAMP_EVENT_TUNED);
	EXPECT_FALSE(flag);

	flag = p_aamp->IsEventListenerAvailable(AAMP_EVENT_REPORT_ANOMALY);
	EXPECT_FALSE(flag);

	flag = p_aamp->IsEventListenerAvailable(AAMP_EVENT_BITRATE_CHANGED);
	EXPECT_FALSE(flag);

	flag = p_aamp->IsEventListenerAvailable(AAMP_MAX_NUM_EVENTS);
	EXPECT_FALSE(flag);

	flag = p_aamp->IsEventListenerAvailable((AAMPEventType(39)));
	EXPECT_FALSE(flag);

	flag = p_aamp->IsEventListenerAvailable((AAMPEventType(45)));
	EXPECT_FALSE(flag);

	flag = p_aamp->IsEventListenerAvailable((AAMPEventType(100)));
	EXPECT_FALSE(flag);

	flag = p_aamp->IsEventListenerAvailable((AAMPEventType(-1)));
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampTests,SendDrmErrorEventTest)
{
	DrmMetaDataEventPtr event = std::make_shared<DrmMetaDataEvent>(AAMP_TUNE_FAILURE_UNKNOWN, "", 0, 0, true, session_id);
	p_aamp->SendDrmErrorEvent(event,true);
	p_aamp->SendDrmErrorEvent(event,false);
}

TEST_F(PrivAampTests,SendDrmErrorEventTest_1)
{
	DrmMetaDataEventPtr event = std::make_shared<DrmMetaDataEvent>(AAMP_TUNE_FAILURE_UNKNOWN, "", 0, 0, true, session_id);
	p_aamp->SendDrmErrorEvent(event,true);
}

TEST_F(PrivAampTests,SendDrmErrorEventTest_2)
{
	DrmMetaDataEventPtr event = std::make_shared<DrmMetaDataEvent>(AAMP_TUNE_FAILURE_UNKNOWN, "", 0, 0, true, session_id);
	p_aamp->SendDrmErrorEvent(event,true);
}

TEST_F(PrivAampTests,SendAnomalyEventTest)
{
	p_aamp->SendAnomalyEvent(ANOMALY_ERROR,"error event");

	p_aamp->IsEventListenerAvailable(AAMP_EVENT_REPORT_ANOMALY);
	p_aamp->SendAnomalyEvent(ANOMALY_ERROR,"error event");

	p_aamp->IsEventListenerAvailable(AAMP_MAX_NUM_EVENTS);

	p_aamp->IsEventListenerAvailable(AAMP_EVENT_REPORT_ANOMALY);
	p_aamp->SendAnomalyEvent(ANOMALY_WARNING,"error event");

	p_aamp->IsEventListenerAvailable(AAMP_EVENT_REPORT_ANOMALY);
	p_aamp->SendAnomalyEvent(ANOMALY_TRACE,"error event");
}

/**
 * @brief Sends warning events asynchronously with their payload and session ID.
 */
TEST_F(PrivAampTests, SendMediaWarningEvent_WithListener_SendsWarning)
{
	const AAMPMediaWarningCode code = AAMP_WARN_FRAGMENT_DOWNLOAD_FAILED;
	const int subCode = 404;
	const std::string description = "Fragment request failed";
	p_aamp->SetSessionId(session_id);

	AAMPEventPtr sentEvent;
	EXPECT_CALL(*g_mockAampEventManager,
				IsEventListenerAvailable(AAMP_EVENT_WARNING))
		.WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampEventManager,
				SendEvent(_, AAMP_EVENT_ASYNC_MODE))
		.WillOnce(::testing::SaveArg<0>(&sentEvent));

	p_aamp->SendMediaWarningEvent(code, subCode, description);

	ASSERT_NE(sentEvent, nullptr);
	EXPECT_EQ(sentEvent->getType(), AAMP_EVENT_WARNING);
	const auto warningEvent =
		std::dynamic_pointer_cast<MediaWarningEvent>(sentEvent);
	ASSERT_NE(warningEvent, nullptr);
	EXPECT_EQ(warningEvent->getCode(), static_cast<int>(code));
	EXPECT_EQ(warningEvent->getSubCode(), subCode);
	EXPECT_EQ(warningEvent->getDescription(), description);
	EXPECT_EQ(warningEvent->GetSessionId(), session_id);
}

/**
 * @brief Does not send a warning when no warning listener is registered.
 */
TEST_F(PrivAampTests, SendMediaWarningEvent_WithoutListener_DoesNotSend)
{
	EXPECT_CALL(*g_mockAampEventManager,
				IsEventListenerAvailable(AAMP_EVENT_WARNING))
		.WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(_, _)).Times(0);

	p_aamp->SendMediaWarningEvent(AAMP_WARN_RETUNE,
								  AAMP_WARN_RETUNE_PTS_ERROR,
								  "Retune requested");
}

TEST_F(PrivAampTests,UpdateRefreshPlaylistIntervalTest)
{
	p_aamp->UpdateRefreshPlaylistInterval(12.43265);

	p_aamp->UpdateRefreshPlaylistInterval(12.12f);
	p_aamp->UpdateRefreshPlaylistInterval(12.123456789999);
	p_aamp->UpdateRefreshPlaylistInterval(12.123456789123456789);
	p_aamp->UpdateRefreshPlaylistInterval(0);

	p_aamp->UpdateRefreshPlaylistInterval(-12.43265);
}

// --- Buffering duration tracking tests ---

// mBufferingStartTimeMS is initialised to -1 in the constructor; no episode in flight yet.
TEST_F(PrivAampTests, SendBufferChangeEvent_InitialTimestampIsUnset)
{
	EXPECT_EQ(p_aamp->GetBufferingStartTimeMS(), -1LL);
}

// Start event must capture a plausible steady-clock timestamp (>= before, <= after).
TEST_F(PrivAampTests, SendBufferChangeEvent_StartSetsTimestamp)
{
	long long beforeMs = NOW_STEADY_TS_MS;
	p_aamp->SendBufferChangeEvent(true);
	long long afterMs = NOW_STEADY_TS_MS;

	long long recorded = p_aamp->GetBufferingStartTimeMS();
	EXPECT_GE(recorded, beforeMs);
	EXPECT_LE(recorded, afterMs);
}

// End event must reset mBufferingStartTimeMS back to -1.
TEST_F(PrivAampTests, SendBufferChangeEvent_EndResetsTimestamp)
{
	p_aamp->SendBufferChangeEvent(true);
	EXPECT_GE(p_aamp->GetBufferingStartTimeMS(), 0LL);

	p_aamp->SendBufferChangeEvent(false);
	EXPECT_EQ(p_aamp->GetBufferingStartTimeMS(), -1LL);
}

// End call without a preceding start is a no-op: no crash, state stays -1.
TEST_F(PrivAampTests, SendBufferChangeEvent_EndWithoutStartIsNoOp)
{
	ASSERT_EQ(p_aamp->GetBufferingStartTimeMS(), -1LL);
	p_aamp->SendBufferChangeEvent(false);
	EXPECT_EQ(p_aamp->GetBufferingStartTimeMS(), -1LL);
}

// Duplicate start events must not reset the timestamp; only the first call wins.
// Verified by sleeping briefly so a second capture would produce a strictly later value.
TEST_F(PrivAampTests, SendBufferChangeEvent_DuplicateStartDoesNotResetTimestamp)
{
	p_aamp->SendBufferChangeEvent(true);
	long long firstTimestamp = p_aamp->GetBufferingStartTimeMS();
	ASSERT_GE(firstTimestamp, 0LL);

	std::this_thread::sleep_for(std::chrono::milliseconds(5));
	p_aamp->SendBufferChangeEvent(true);

	EXPECT_EQ(p_aamp->GetBufferingStartTimeMS(), firstTimestamp);
}

// The duration that would be reported to telemetry is bounded by the elapsed real time.
// We verify this indirectly: capture the steady-clock window around the end call and
// confirm it brackets (end_clock - startTime), then confirm the episode is closed out.
TEST_F(PrivAampTests, SendBufferChangeEvent_DurationBoundedByElapsedRealTime)
{
	p_aamp->SendBufferChangeEvent(true);
	long long startTime = p_aamp->GetBufferingStartTimeMS();
	ASSERT_GE(startTime, 0LL);

	std::this_thread::sleep_for(std::chrono::milliseconds(5));

	long long beforeEnd = NOW_STEADY_TS_MS;
	p_aamp->SendBufferChangeEvent(false);
	long long afterEnd  = NOW_STEADY_TS_MS;

	// The internal duration = (steady_clock at end) - startTime.
	// It must be >= (beforeEnd - startTime) and <= (afterEnd - startTime).
	long long minDuration = beforeEnd - startTime;
	long long maxDuration = afterEnd  - startTime;
	EXPECT_GE(minDuration, 0LL);
	EXPECT_LE(minDuration, maxDuration);

	// Episode must be closed out.
	EXPECT_EQ(p_aamp->GetBufferingStartTimeMS(), -1LL);
}

// BufUnderFlowStatus flag must follow start/end transitions.
TEST_F(PrivAampTests, SendBufferChangeEvent_UnderflowStatusTracksTransitions)
{
	EXPECT_FALSE(p_aamp->GetBufUnderFlowStatus());

	p_aamp->SendBufferChangeEvent(true);
	EXPECT_TRUE(p_aamp->GetBufUnderFlowStatus());

	p_aamp->SendBufferChangeEvent(false);
	EXPECT_FALSE(p_aamp->GetBufUnderFlowStatus());
}

// Stop() while a buffering episode is in-flight must clear mBufferingStartTimeMS
// stale start time would cause the next session to report a bogus
// buffering duration derived from the previous session's clock).
TEST_F(PrivAampTests, Stop_ClearsInFlightBufferingStartTime)
{
	// Start a buffering episode so mBufferingStartTimeMS is set.
	p_aamp->SendBufferChangeEvent(true);
	ASSERT_GE(p_aamp->GetBufferingStartTimeMS(), 0LL) << "Precondition: buffering start time must be set";

	// Stop without a matching BufferChangeEvent(false) — simulates the race
	// (channel change / error path during underflow).
	p_aamp->Stop(false);

	// The sentinel value -1 must be restored so the next tune starts clean.
	EXPECT_EQ(p_aamp->GetBufferingStartTimeMS(), -1LL)
		<< "Stop() must reset mBufferingStartTimeMS to -1 to prevent stale "
		   "buffering duration being reported in the next session";
}

// ---------------------------------------------------------------------------
// HandleManifestRefreshFailureOnBuffering tests
// ---------------------------------------------------------------------------

// When no manifest retry error is pending, the function must
// return false and leave underflow status untouched.
TEST_F(PrivAampTests, HandleManifestRefreshFailureOnBuffering_NoError_ReturnsFalse)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus()));
	EXPECT_FALSE(p_aamp->HandleManifestRefreshFailureOnBuffering());
	// No underflow status change expected.
	EXPECT_FALSE(p_aamp->GetBufUnderFlowStatus());
}

// When manifest refresh reports a content error that has persisted for the grace period,
// the function must return true to signal that an error event was sent and the normal
// buffering path should be skipped.
TEST_F(PrivAampTests, HandleManifestRefreshFailureOnBuffering_ContentError_ReturnsTrue)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus(
			AAMPStatusType::eAAMPSTATUS_MANIFEST_CONTENT_ERROR, 0, MANIFEST_REFRESH_FAILURE_GRACE_MS)));
	EXPECT_TRUE(p_aamp->HandleManifestRefreshFailureOnBuffering());
}

// When the error code is a real HTTP/curl transport error (e.g. 408) that has persisted for the
// grace period, the function must return true (manifest-req-failed event path).
TEST_F(PrivAampTests, HandleManifestRefreshFailureOnBuffering_TransportError_ReturnsTrue)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus(
			AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR, 408, MANIFEST_REFRESH_FAILURE_GRACE_MS)));
	EXPECT_TRUE(p_aamp->HandleManifestRefreshFailureOnBuffering());
}

// A refresh that only just started failing must not end playback: the downloader's retries
// get the grace period to recover before a fatal error is sent.
TEST_F(PrivAampTests, HandleManifestRefreshFailureOnBuffering_RecentFailure_WaitsForRecovery)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus(
			AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR, CURLE_RECV_ERROR, MANIFEST_REFRESH_FAILURE_GRACE_MS - 1)));
	EXPECT_FALSE(p_aamp->HandleManifestRefreshFailureOnBuffering());
}

// Content and parse errors get the same grace period as transport errors.
TEST_F(PrivAampTests, HandleManifestRefreshFailureOnBuffering_RecentContentError_WaitsForRecovery)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus(
			AAMPStatusType::eAAMPSTATUS_MANIFEST_CONTENT_ERROR, 0, 0)));
	EXPECT_FALSE(p_aamp->HandleManifestRefreshFailureOnBuffering());
}

// The same outage becomes fatal once re-checked after the grace period has elapsed.
TEST_F(PrivAampTests, HandleManifestRefreshFailureOnBuffering_FailureOutlastsGrace_BecomesFatal)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus(
			AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR, CURLE_RECV_ERROR, MANIFEST_REFRESH_FAILURE_GRACE_MS - 1)))
		.WillOnce(Return(ManifestRefreshStatus(
			AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR, CURLE_RECV_ERROR, MANIFEST_REFRESH_FAILURE_GRACE_MS)));
	EXPECT_FALSE(p_aamp->HandleManifestRefreshFailureOnBuffering());
	EXPECT_TRUE(p_aamp->HandleManifestRefreshFailureOnBuffering());
}

// After clearing the retry state, subsequent calls must
// return false — confirming the latch is properly cleared on recovery.
TEST_F(PrivAampTests, HandleManifestRefreshFailureOnBuffering_AfterRecovery_ReturnsFalse)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus(
			AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR, 503, MANIFEST_REFRESH_FAILURE_GRACE_MS)))
		.WillOnce(Return(ManifestRefreshStatus()));
	ASSERT_TRUE(p_aamp->HandleManifestRefreshFailureOnBuffering());

	EXPECT_FALSE(p_aamp->HandleManifestRefreshFailureOnBuffering());
}

// When a manifest refresh outage has lasted the grace period, SendBufferChangeEvent(true) must take
// the early-return path: underflow status must NOT be set (player tears down via
// the error event; the normal buffering path is skipped entirely).
TEST_F(PrivAampTests, SendBufferChangeEvent_ManifestRetryPending_SkipsUnderflowStatus)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus(
			AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR, 408, MANIFEST_REFRESH_FAILURE_GRACE_MS)));
	ASSERT_FALSE(p_aamp->GetBufUnderFlowStatus());

	p_aamp->SendBufferChangeEvent(true);

	// Early return was taken — SetBufUnderFlowStatus(true) must NOT have been called.
	EXPECT_FALSE(p_aamp->GetBufUnderFlowStatus());
}

// A refresh failure shorter than the grace period must not skip the normal buffering path:
// underflow status is set so the failed-refresh re-check can run while buffering.
TEST_F(PrivAampTests, SendBufferChangeEvent_RecentManifestFailure_SetsUnderflowStatus)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus(
			AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR, CURLE_RECV_ERROR, 0)));
	ASSERT_FALSE(p_aamp->GetBufUnderFlowStatus());

	p_aamp->SendBufferChangeEvent(true);

	EXPECT_TRUE(p_aamp->GetBufUnderFlowStatus());
}

// When no manifest retry error is pending, SendBufferChangeEvent(true) must follow
// the normal path and set the underflow status flag.
TEST_F(PrivAampTests, SendBufferChangeEvent_NoManifestRetry_SetsUnderflowStatus)
{
	EXPECT_CALL(*g_mockAampMPDDownloader, GetManifestRefreshStatus())
		.WillOnce(Return(ManifestRefreshStatus()));
	ASSERT_FALSE(p_aamp->GetBufUnderFlowStatus());

	p_aamp->SendBufferChangeEvent(true);

	EXPECT_TRUE(p_aamp->GetBufUnderFlowStatus());
}

// Back-to-back episodes must each be tracked independently: the second start time
// must be strictly later than the first (monotonic clock), and each episode closes cleanly.
TEST_F(PrivAampTests, SendBufferChangeEvent_SequentialEpisodesTrackedIndependently)
{
	// First episode
	p_aamp->SendBufferChangeEvent(true);
	long long t1 = p_aamp->GetBufferingStartTimeMS();
	ASSERT_GE(t1, 0LL);

	std::this_thread::sleep_for(std::chrono::milliseconds(2));
	p_aamp->SendBufferChangeEvent(false);
	EXPECT_EQ(p_aamp->GetBufferingStartTimeMS(), -1LL);

	// Second episode
	std::this_thread::sleep_for(std::chrono::milliseconds(2));
	p_aamp->SendBufferChangeEvent(true);
	long long t2 = p_aamp->GetBufferingStartTimeMS();
	ASSERT_GE(t2, 0LL);
	EXPECT_GT(t2, t1); // monotonic: second start must be later than first

	p_aamp->SendBufferChangeEvent(false);
	EXPECT_EQ(p_aamp->GetBufferingStartTimeMS(), -1LL);
}

TEST_F(PrivAampTests,PausePipelineTest)
{
	EXPECT_TRUE(p_aamp->PausePipeline(true,true));
	EXPECT_TRUE(p_aamp->PausePipeline(true,false));
	EXPECT_TRUE(p_aamp->PausePipeline(false,true));
	EXPECT_TRUE(p_aamp->PausePipeline(false,false));

	EXPECT_FALSE(p_aamp->mSinkPaused.load());
}

TEST_F(PrivAampTests,SendErrorEventTest)
{
	p_aamp->SendErrorEvent(AAMP_TUNE_FAILURE_UNKNOWN,"DESCRIPTION",true,11,12,13,"responseString");

	EXPECT_EQ(p_aamp->rate,0);

	p_aamp->SendErrorEvent(AAMP_TUNE_PLAYBACK_STALLED,"DESCRIPTION",true,11,12,13,"responseString");
	p_aamp->SendErrorEvent(((AAMPTuneFailure)(-1)),"DESCRIPTION",true,11,12,13,"responseString");
	p_aamp->SendErrorEvent(((AAMPTuneFailure)(50)),"DESCRIPTION",true,11,12,13,"responseString");
	p_aamp->rate=4;
	p_aamp->SendErrorEvent(((AAMPTuneFailure)(0)),"DESCRIPTION",true,11,12,13,"responseString");
}

TEST_F(PrivAampTests,SendErrorEventTest_1)
{
	p_aamp->SetState(eSTATE_PREPARED, true);
	p_aamp->ReloadTSB();

	p_aamp->SetState(eSTATE_PREPARED, true);

	p_aamp->SendErrorEvent(AAMP_TUNE_PLAYBACK_STALLED, "UNKNOWNString");
	p_aamp->SendErrorEvent(AAMP_TUNE_FAILURE_UNKNOWN);

	p_aamp->SendErrorEvent(AAMP_TUNE_PLAYBACK_STALLED,NULL,true,-1,-1,-1,"UNKNOWNString");
}


TEST_F(PrivAampTests,LicenseRenewalTest)
{
	DrmHelperPtr drmHelper;
	p_aamp->LicenseRenewal(drmHelper,NULL);
}

TEST_F(PrivAampTests,SendEventTest)
{
	AAMPEventPtr eventData;
	p_aamp->SendEvent(eventData,AAMP_EVENT_DEFAULT_MODE);
}

TEST_F(PrivAampTests,SendEventTest_1)
{
	AAMPEventPtr eventData;
	eventData = std::make_shared<AAMPEventObject>(AAMP_EVENT_TUNED, session_id);
	p_aamp->SendEvent(eventData,AAMP_EVENT_SYNC_MODE);

	eventData = std::make_shared<AAMPEventObject>(AAMP_EVENT_TUNED, session_id);
	p_aamp->SendEvent(eventData,AAMP_EVENT_ASYNC_MODE);

	eventData = std::make_shared<AAMPEventObject>(AAMP_MAX_NUM_EVENTS, session_id);
	p_aamp->SendEvent(eventData,AAMP_EVENT_SYNC_MODE);

	eventData = std::make_shared<AAMPEventObject>(AAMP_MAX_NUM_EVENTS, session_id);
	p_aamp->SendEvent(eventData,AAMP_EVENT_ASYNC_MODE);
}

TEST_F(PrivAampTests,NotifyBitRateChangeEventTest)
{
	p_aamp->IsEventListenerAvailable(AAMP_EVENT_BITRATE_CHANGED);
	p_aamp->NotifyBitRateChangeEvent(2,eAAMP_BITRATE_CHANGE_BY_ABR,10,12,10.00,15.00,false,eVIDEOSCAN_INTERLACED,30,15);
}

TEST_F(PrivAampTests,NotifyBitRateChangeEventTest_1)
{
	p_aamp->IsEventListenerAvailable(AAMP_EVENT_BITRATE_CHANGED);
	p_aamp->NotifyBitRateChangeEvent(4,eAAMP_BITRATE_CHANGE_BY_ABR,10,12,10.00,15.00,false,eVIDEOSCAN_PROGRESSIVE,30,15);
}

TEST_F(PrivAampTests,NotifyBitRateChangeEventTest_2)
{
	p_aamp->IsEventListenerAvailable(AAMP_EVENT_BITRATE_CHANGED);
	p_aamp->NotifyBitRateChangeEvent(2,eAAMP_BITRATE_CHANGE_BY_ABR,10,12,10.00,15.00,false,eVIDEOSCAN_UNKNOWN,30,15);
}

TEST_F(PrivAampTests,NotifyBitRateChangeEventTest_3)
{
	p_aamp->IsEventListenerAvailable(AAMP_EVENT_BITRATE_CHANGED);
	p_aamp->NotifyBitRateChangeEvent(0,eAAMP_BITRATE_CHANGE_BY_HDMIIN,10,12,10.00,0.00,false,eVIDEOSCAN_UNKNOWN,0,0);
}

TEST_F(PrivAampTests,NotifyBitRateChangeEventTest_4)
{
	p_aamp->IsEventListenerAvailable(AAMP_EVENT_BITRATE_CHANGED);
	p_aamp->NotifyBitRateChangeEvent(10,eAAMP_BITRATE_CHANGE_BY_HDMIIN,10,12,10.00,0.00,false,eVIDEOSCAN_UNKNOWN,100,50);
}

TEST_F(PrivAampTests,NotifySpeedChangedTest)
{
	p_aamp->NotifySpeedChanged(10.243,true);
	p_aamp->NotifySpeedChanged(10.243,false);
}

TEST_F(PrivAampTests,NotifySpeedChangedTest_1)
{
	p_aamp->NotifySpeedChanged(0,true);
	p_aamp->NotifySpeedChanged(1,true);
	p_aamp->NotifySpeedChanged(8,true);
	p_aamp->NotifySpeedChanged(64,true);
}

TEST_F(PrivAampTests,NotifySpeedChangedTest_2)
{
	p_aamp->NotifySpeedChanged(0,false);
	p_aamp->NotifySpeedChanged(1,false);
	p_aamp->NotifySpeedChanged(8,false);
	p_aamp->NotifySpeedChanged(64,false);
}

TEST_F(PrivAampTests,NotifySpeedChangedTest_3)
{
	p_aamp->NotifySpeedChanged(0.5,false);
	p_aamp->NotifySpeedChanged(-1,false);
	p_aamp->NotifySpeedChanged(-1.5,false);

	p_aamp->NotifySpeedChanged(-1,true);
}

TEST_F(PrivAampTests,SendDRMMetaDataTest)
{
	DrmMetaDataEventPtr drm = std::make_shared<DrmMetaDataEvent>(AAMP_TUNE_FAILURE_UNKNOWN, "", 0, 0, true, session_id);
	p_aamp->SendDRMMetaData(drm);
}

TEST_F(PrivAampTests,SendDRMMetaDataTest_1)
{
	DrmMetaDataEventPtr drm = std::make_shared<DrmMetaDataEvent>(AAMP_TUNE_INIT_FAILED, "", 0, 0, true, session_id);
	p_aamp->SendDRMMetaData(drm);
}
TEST_F(PrivAampTests,SendDRMMetaDataTest_2)
{
	DrmMetaDataEventPtr drm = std::make_shared<DrmMetaDataEvent>(AAMP_TUNE_FAILURE_UNKNOWN, "", 0, 0, false, session_id);
	p_aamp->SendDRMMetaData(drm);

	drm = std::make_shared<DrmMetaDataEvent>(AAMP_TUNE_LICENCE_REQUEST_FAILED, "", 0, 0, false, session_id);
	p_aamp->SendDRMMetaData(drm);
}

TEST_F(PrivAampTests,SendDrmErrorEventTest_3)
{
	DrmMetaDataEventPtr event = std::make_shared<DrmMetaDataEvent>(AAMP_TUNE_FAILURE_UNKNOWN, "", 0, 0, true, session_id);
	p_aamp->SendDrmErrorEvent(event,true);

	event = std::make_shared<DrmMetaDataEvent>(AAMP_TUNE_FAILURE_UNKNOWN, "", 0, 0, false, session_id);
	p_aamp->SendDrmErrorEvent(event,true);
}

TEST_F(PrivAampTests,IsDiscontinuityProcessPendingTest)
{
	EXPECT_FALSE(p_aamp->IsDiscontinuityProcessPending());
}

TEST_F(PrivAampTests,IsDiscontinuityProcessPendingTest_1)
{
	p_aamp->SetStreamFormat(FORMAT_INVALID,FORMAT_INVALID);
	EXPECT_FALSE(p_aamp->IsDiscontinuityProcessPending());

	p_aamp->SetStreamFormat(FORMAT_UNKNOWN,FORMAT_UNKNOWN);
	EXPECT_FALSE(p_aamp->IsDiscontinuityProcessPending());

	p_aamp->SetStreamFormat(FORMAT_UNKNOWN,FORMAT_INVALID);
	EXPECT_FALSE(p_aamp->IsDiscontinuityProcessPending());

	p_aamp->SetStreamFormat(FORMAT_INVALID,FORMAT_UNKNOWN);
	EXPECT_FALSE(p_aamp->IsDiscontinuityProcessPending());

	p_aamp->SetStreamFormat(FORMAT_INVALID,FORMAT_UNKNOWN);
	EXPECT_FALSE(p_aamp->IsDiscontinuityProcessPending());
}

TEST_F(PrivAampTests,IsDiscontinuityProcessPendingTest_2)
{
	p_aamp->SetStreamFormat(FORMAT_VIDEO_ES_H264,FORMAT_AUDIO_ES_AC3);
	EXPECT_FALSE(p_aamp->IsDiscontinuityProcessPending());

	p_aamp->SetStreamFormat(FORMAT_VIDEO_ES_HEVC,FORMAT_AUDIO_ES_ATMOS);
	EXPECT_FALSE(p_aamp->IsDiscontinuityProcessPending());

	p_aamp->SetStreamFormat(FORMAT_VIDEO_ES_MPEG2,FORMAT_AUDIO_ES_AAC);
	EXPECT_FALSE(p_aamp->IsDiscontinuityProcessPending());
}

TEST_F(PrivAampTests,getLastInjectedPositionTest)
{
	double val = p_aamp->getLastInjectedPosition();
}

TEST_F(PrivAampTests,NotifyEOSReachedTest)
{
	p_aamp->rate=0;
	p_aamp->NotifyEOSReached();

	p_aamp->rate=8;
	p_aamp->NotifyEOSReached();

	p_aamp->IsDiscontinuityProcessPending();
	p_aamp->NotifyEOSReached();
}

TEST_F(PrivAampTests,NotifyEOSReachedTest_1)
{

	p_aamp->rate=-1;
	p_aamp->NotifyEOSReached();

	p_aamp->rate=1;
	p_aamp->NotifyEOSReached();
}

TEST_F(PrivAampTests, NotifyEOSReachedFastForwardTest)
{
	constexpr float kRate = 2.0;
	StreamAbstractionAAMP_MPD *streamAbstractionMpd = new StreamAbstractionAAMP_MPD(p_aamp, 0, kRate, nullptr);
	p_aamp->rate = kRate;
	p_aamp->mpStreamAbstractionAAMP = streamAbstractionMpd;
	p_aamp->SetIsLive(true);
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, IsEOSReached()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, Init(_)).Times(1);
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(AAMP_NORMAL_PLAY_RATE), _)).Times(1);

	p_aamp->NotifyEOSReached();
}

TEST_F(PrivAampTests,NotifyOnEnteringLiveTest1)
{
	p_aamp->discardEnteringLiveEvt = false;
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_ENTERING_LIVE), _)).Times(1);
	p_aamp->NotifyOnEnteringLive();
}

TEST_F(PrivAampTests,NotifyOnEnteringLiveTest2)
{
	p_aamp->discardEnteringLiveEvt = true;
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(_, _)).Times(0);
	p_aamp->NotifyOnEnteringLive();
}

TEST_F(PrivAampTests,AdditionalTuneFailLogEntriesTest)
{
	p_aamp->AdditionalTuneFailLogEntries();
	bool flag = p_aamp->mbDownloadsBlocked;
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampTests,AdditionalTuneFailLogEntriesTest_1)
{
	p_aamp->TuneHelper(eTUNETYPE_SEEKTOLIVE,true);
	p_aamp->AdditionalTuneFailLogEntries();
	bool flag = p_aamp->mbDownloadsBlocked;
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampTests,TuneFailTest)
{
	p_aamp->TuneFail(true);
	p_aamp->TuneFail(false);
}

TEST_F(PrivAampTests,LogTuneCompleteTest)
{
	p_aamp->LogTuneComplete();
	p_aamp->LogFirstFrame();
}

TEST_F(PrivAampTests,LogTuneCompleteTest_1)
{
	p_aamp->SetContentType("LINEAR_TV");
	p_aamp->LogTuneComplete();
}

TEST_F(PrivAampTests,ResetProfileCacheTest)
{
	ProfileEventAAMP profiler;
	profiler.ProfileReset(PROFILE_BUCKET_INIT_VIDEO);
	p_aamp->ResetProfileCache();
}

TEST_F(PrivAampTests,LogPlayerTest)
{
	p_aamp->LogPlayerPreBuffered();
	p_aamp->LogDrmInitComplete();

	ProfilerBucketType bucketType;
	p_aamp->LogDrmDecryptBegin(bucketType);
	p_aamp->LogDrmDecryptEnd(bucketType);
}

TEST_F(PrivAampTests,ActivatePlayerTest)
{
	p_aamp->ActivatePlayer();
}

TEST_F(PrivAampTests,StopDownloadsTest)
{
	p_aamp->StopDownloads();
	EXPECT_TRUE(p_aamp->mbDownloadsBlocked);
}

TEST_F(PrivAampTests,ResumeDownloadsTest)
{
	p_aamp->ResumeDownloads();
	EXPECT_FALSE(p_aamp->mbDownloadsBlocked);
}

TEST_F(PrivAampTests,ResumeDownloadsTest_1)
{
	EXPECT_FALSE(p_aamp->mbDownloadsBlocked);

	p_aamp->StopDownloads();
	EXPECT_TRUE(p_aamp->mbDownloadsBlocked);

	p_aamp->ResumeDownloads();
	EXPECT_FALSE(p_aamp->mbDownloadsBlocked);
}

TEST_F(PrivAampTests,TrackDownloadsTest)
{
	p_aamp->StopTrackDownloads(eMEDIATYPE_VIDEO);
	p_aamp->ResumeTrackDownloads(eMEDIATYPE_VIDEO);
}

TEST_F(PrivAampTests,BlockUntilGstreamerWantsDataTest)
{
	p_aamp->BlockUntilGstreamerWantsData(NULL,10,20);
	p_aamp->BlockUntilGstreamerWantsData(NULL,0,0);

	EXPECT_TRUE(p_aamp->mDownloadsEnabled);
	EXPECT_FALSE(p_aamp->mbDownloadsBlocked);
}

TEST_F(PrivAampTests,BlockUntilGstreamerWantsDataTest_1)
{
	p_aamp->BlockUntilGstreamerWantsData(NULL,-110,-220);
	p_aamp->BlockUntilGstreamerWantsData(NULL,0,0);

	EXPECT_FALSE(p_aamp->mbDownloadsBlocked);
}

TEST_F(PrivAampTests,CurlInitTest)
{
	p_aamp->CurlInit(eCURLINSTANCE_PLAYLISTPRECACHE, 1, "ProxyName");
}

TEST_F(PrivAampTests,CurlInitTest_1)
{
	std::string string;
	string = p_aamp->mConfig->GetUserAgentString();
	EXPECT_STRNE("testString",string.c_str());

	p_aamp->CurlInit(eCURLINSTANCE_PLAYLISTPRECACHE, 1, "");
}

TEST_F(PrivAampTests,StoreLanguageListTest)
{
	p_aamp->StoreLanguageList(std::set<std::string>());
	EXPECT_EQ(p_aamp->mMaxLanguageCount,0);
}

TEST_F(PrivAampTests,StoreLanguageListTest_1)
{
	std::set<std::string> list;
	list.insert("English");
	list.insert("spanish");
	list.insert("greece");
	p_aamp->StoreLanguageList(list);
	EXPECT_EQ(p_aamp->mMaxLanguageCount,3);
}

TEST_F(PrivAampTests,StoreLanguageListTest_2)
{
	std::set<std::string> list;
	list.insert("English");
	list.insert("spanish");
	list.insert("greece");

	list.insert("turkish");
	list.insert("aaaa");
	list.insert("bbbbbb");

	list.insert("sssss");
	list.insert("rrrrr");
	list.insert("tttt");

	list.insert("Engtttlish");
	list.insert("qqqqq");
	list.insert("wwwwww");

	list.insert("eeeee");
	list.insert("eeerrrr");
	list.insert("yyyyyyyy");

	list.insert("uuuuuuu");
	list.insert("iiiiiiiiii");
	list.insert("oooooooo");

	list.insert("pppppppp");
	list.insert("aaaaaaaaaaasdsfss");
	list.insert("zxczvbcbv");

	p_aamp->StoreLanguageList(list);
	EXPECT_EQ(p_aamp->mMaxLanguageCount,16);
}

TEST_F(PrivAampTests,IsAudioLanguageSupportedTest)
{
	bool flag = p_aamp->IsAudioLanguageSupported("LanguageName");
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampTests,IsAudioLanguageSupportedTest_1)
{
	bool flag = p_aamp->IsAudioLanguageSupported("English");
	EXPECT_FALSE(flag);

	flag = p_aamp->IsAudioLanguageSupported("Spanish");
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampTests,SetCurlTimeoutTest)
{
	p_aamp->SetCurlTimeout(12234325,eCURLINSTANCE_PLAYLISTPRECACHE);
}

TEST_F(PrivAampTests,SetCurlTimeoutTest_1)
{
	p_aamp->SetContentType("EAS");
	bool flag = p_aamp->SetCurlTimeout(12234325,eCURLINSTANCE_AUDIO);
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampTests,SetCurlTimeoutTest_2)
{
	p_aamp->SetCurlTimeout(12234325,eCURLINSTANCE_MANIFEST_MAIN);

	p_aamp->SetCurlTimeout(12234325,eCURLINSTANCE_MAX);

	p_aamp->SetCurlTimeout(12234325,AampCurlInstance(13));
}

TEST_F(PrivAampTests,SetCurlTimeoutTest_3)
{
	bool flag = p_aamp->SetCurlTimeout(3000,eCURLINSTANCE_MAX);
	EXPECT_FALSE(flag); // expect false if invalid instance
	
	p_aamp->curl[eCURLINSTANCE_AUDIO] = nullptr;
	p_aamp->curlDLTimeout[eCURLINSTANCE_AUDIO] = 2000;

	flag = p_aamp->SetCurlTimeout(3000,eCURLINSTANCE_AUDIO);
	EXPECT_FALSE(flag); // expect false if curl not set up

	p_aamp->curl[eCURLINSTANCE_AUDIO] = mCurlEasyHandle;

	flag = p_aamp->SetCurlTimeout(3000,eCURLINSTANCE_AUDIO);
	EXPECT_TRUE(flag); // expect true if curl set up and value changed

	flag = p_aamp->SetCurlTimeout(3000,eCURLINSTANCE_AUDIO);
	EXPECT_FALSE(flag); // expect false if curl set up and value not changed
}

TEST_F(PrivAampTests,CurlTermTest)
{
	p_aamp->CurlTerm(eCURLINSTANCE_AUDIO,9);
}

TEST_F(PrivAampTests,CurlTermTest_1)
{
	p_aamp->CurlTerm(eCURLINSTANCE_AUDIO,6);

	p_aamp->CurlTerm(eCURLINSTANCE_VIDEO,5);
}

TEST_F(PrivAampTests,GetPlaylistCurlInstanceTest)
{
	AampCurlInstance retVar = p_aamp->GetPlaylistCurlInstance(eMEDIATYPE_PLAYLIST_VIDEO,true);
	EXPECT_EQ(3,retVar);
}

TEST_F(PrivAampTests,GetPlaylistCurlInstanceTest_1)
{
	AampCurlInstance retVar = p_aamp->GetPlaylistCurlInstance(eMEDIATYPE_PLAYLIST_VIDEO,false);
	EXPECT_EQ(4,retVar);

	retVar = p_aamp->GetPlaylistCurlInstance(eMEDIATYPE_PLAYLIST_IFRAME,false);
	EXPECT_EQ(4,retVar);
}

TEST_F(PrivAampTests,GetPlaylistCurlInstanceTest_2)
{
	AampCurlInstance retVar = p_aamp->GetPlaylistCurlInstance(eMEDIATYPE_PLAYLIST_AUDIO,false);
	EXPECT_EQ(5,retVar);

	retVar = p_aamp->GetPlaylistCurlInstance(eMEDIATYPE_PLAYLIST_SUBTITLE,false);
	EXPECT_EQ(6,retVar);
}

TEST_F(PrivAampTests,GetFileTest)
{
	const char *url;
	std::string effectiveUrl;
	int http_error;
	std::vector<uint8_t> gBuff{};
	double downloadTime;BitsPerSecond bitrate;
	int fogError;
	EXPECT_FALSE(p_aamp->GetFile("remoteurl", eMEDIATYPE_VIDEO, gBuff, effectiveUrl, http_error, &downloadTime, "0-150", eCURLINSTANCE_MANIFEST_MAIN, false,
								 &bitrate, &fogError, 0.0));
}

TEST_F(PrivAampTests,GetFileTest_1)
{
	const char *url;
	std::string effectiveUrl;
	int http_error;
	std::vector<uint8_t> gBuff{};
	double downloadTime;
	AampMediaType mType = eMEDIATYPE_VIDEO;
	BitsPerSecond bitrate;
	int fogError;
	EXPECT_FALSE(p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error, &downloadTime, "0-150", eCURLINSTANCE_MANIFEST_MAIN, false,
								 &bitrate, &fogError, 0.0));
}

TEST_F(PrivAampTests,GetFileTest_2)
{
	const char *url;
	std::string effectiveUrl;
	int http_error;
	std::vector<uint8_t> gBuff{};
	double downloadTime;
	bool resetBuffer = true;
	AampMediaType mType = eMEDIATYPE_VIDEO;
	BitsPerSecond bitrate;
	int fogError;
	EXPECT_FALSE(p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error, &downloadTime, "0-150", eCURLINSTANCE_MANIFEST_MAIN, resetBuffer,
								 &bitrate, &fogError, 0.0));
}
TEST_F(PrivAampTests, GetFileTest_3)
{
	const char *url;
	std::string effectiveUrl;
	int http_error;
	std::vector<uint8_t> gBuff{};
	double downloadTime;
	bool resetBuffer = true;
	AampMediaType mType = eMEDIATYPE_VIDEO;
	BitsPerSecond bitrate;
	int fogError;

	p_aamp->EnableDownloads();

	EXPECT_FALSE(p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error, &downloadTime, "0-150", eCURLINSTANCE_MANIFEST_MAIN, resetBuffer,
								 &bitrate, &fogError, 0.0));
}

TEST_F(PrivAampTests, GetFileTest_4)
{
	const char *url;
	std::string effectiveUrl;
	int http_error;
	std::vector<uint8_t> gBuff{};
	double downloadTime;
	bool resetBuffer = true;
	AampMediaType mType = eMEDIATYPE_INIT_VIDEO;
	BitsPerSecond bitrate;
	int fogError;

	p_aamp->EnableDownloads();

	EXPECT_FALSE(p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error, &downloadTime, "0-150", eCURLINSTANCE_MANIFEST_MAIN, resetBuffer,
								 &bitrate, &fogError, 0.0));
}

class PrivAampInitMediaTypeTest : public PrivAampTests,
								  public WithParamInterface<AampMediaType> {
};

TEST_P(PrivAampInitMediaTypeTest, GetFileTest_RetryInitWhilstBufferDepthTest)
{
	std::string effectiveUrl;
	int http_error;
	std::vector<uint8_t> gBuff{};
	double downloadTime;
	bool resetBuffer = true;
	AampMediaType mType = GetParam(); // Get the current media type parameter
	BitsPerSecond bitrate;
	int fogError;
	const int initFragmentRetryCount = 2;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_MANIFEST_MAIN] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_MANIFEST_MAIN] = 2000; // 2000ms timeout

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_InitFragmentRetryCount))
		.WillOnce(Return(initFragmentRetryCount));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockAampCurlStore, GetCurlResponseCode( mCurlEasyHandle )).Times(0);

	EXPECT_CALL(*g_mockCurl, curl_easy_perform(mCurlEasyHandle))
		.Times(initFragmentRetryCount + 5) // 1 + initFragmentRetryCount + getBufferedDuration calls with enough depth (4)
		.WillRepeatedly(Return(CURLE_OPERATION_TIMEDOUT));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetBufferedDuration())
		.WillOnce(Return(10.0))
		.WillOnce(Return(8.0))
		.WillOnce(Return(6.0))
		.WillOnce(Return(4.0))
		.WillOnce(Return(2.0))
		.WillRepeatedly(Return(0.0));

	EXPECT_FALSE(p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error, &downloadTime, "0-150",
								eCURLINSTANCE_MANIFEST_MAIN, resetBuffer, &bitrate, &fogError, 0.0));
}

// Instantiate the test case with all initialization media types
INSTANTIATE_TEST_SUITE_P(
	InitMediaTypes,
	PrivAampInitMediaTypeTest,
	::testing::Values(
		eMEDIATYPE_INIT_VIDEO,
		eMEDIATYPE_INIT_AUDIO,
		eMEDIATYPE_INIT_SUBTITLE,
		eMEDIATYPE_INIT_IFRAME
	),
	[](const ::testing::TestParamInfo<AampMediaType>& info) {
		switch (info.param) {
			case eMEDIATYPE_INIT_VIDEO: return "InitVideo";
			case eMEDIATYPE_INIT_AUDIO: return "InitAudio";
			case eMEDIATYPE_INIT_SUBTITLE: return "InitSubtitle";
			default: return "Unknown";
		}
	}
);

TEST_F(PrivAampTests, GetFileTest_RetryInitWhilstBufferDepthTsbTest)
{
	std::string effectiveUrl;
	int http_error;
	std::vector<uint8_t> gBuff{};
	double downloadTime;
	bool resetBuffer = true;
	AampMediaType mType = eMEDIATYPE_INIT_VIDEO;
	BitsPerSecond bitrate;
	int fogError;

	// expected_curl_calls = (maxInitTimeoutDuration - curlTimeout) / how long does each request take
	// Each request sleeps for 100ms (requestSleep), but can take a little longer due to scheduling etc.
	constexpr std::chrono::milliseconds requestSleep {100};
	constexpr int initFragmentRetryCount = 2;
	constexpr int curlTimeout = 200;
	constexpr int maxInitTimeoutDuration = 600;
	constexpr int expected_curl_calls = 4;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_MANIFEST_MAIN] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_MANIFEST_MAIN] = curlTimeout;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_InitFragmentRetryCount))
		.WillOnce(Return(initFragmentRetryCount));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockAampCurlStore, GetCurlResponseCode( mCurlEasyHandle )).Times(0);

	EXPECT_CALL(*g_mockCurl, curl_easy_perform(mCurlEasyHandle))
		.Times(expected_curl_calls)
		.WillRepeatedly(DoAll(InvokeWithoutArgs([requestSleep]()
												{ std::this_thread::sleep_for(requestSleep); }),
							  Return(CURLE_OPERATION_TIMEDOUT)));

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetBufferedDuration())
		.WillRepeatedly(Return(3000.0));

	EXPECT_FALSE(p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error, &downloadTime, "0-150",
								 eCURLINSTANCE_MANIFEST_MAIN, resetBuffer, &bitrate, &fogError, 0.0, PROFILE_BUCKET_TYPE_COUNT,
								 maxInitTimeoutDuration));
}

TEST_F(PrivAampTests,GetFileTest_RetryInitWhilstBufferDepthBeforeSuccessTest)
{
	std::string effectiveUrl;
	int http_error;
	std::vector<uint8_t> gBuff{};
	double downloadTime;
	bool resetBuffer = true;
	AampMediaType mType = eMEDIATYPE_INIT_SUBTITLE;
	BitsPerSecond bitrate;
	int fogError;
	const int initFragmentRetryCount = 2;
	using namespace std::string_view_literals;
	constexpr auto dummyData = "0x0a"sv;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_MANIFEST_MAIN] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_MANIFEST_MAIN] = 2000; // 2000ms timeout

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_InitFragmentRetryCount))
		.WillOnce(Return(initFragmentRetryCount));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockAampCurlStore, GetCurlResponseCode( mCurlEasyHandle )).WillOnce(Return(200));

	EXPECT_CALL(*g_mockCurl, curl_easy_perform(mCurlEasyHandle))
		.Times(initFragmentRetryCount + 3)
		.WillOnce(Return(CURLE_OPERATION_TIMEDOUT))
		.WillOnce(Return(CURLE_OPERATION_TIMEDOUT))
		.WillOnce(Return(CURLE_OPERATION_TIMEDOUT))
		.WillOnce(Return(CURLE_OPERATION_TIMEDOUT))
		// add dummy buffer in gBuff to simulate a successful request
		.WillOnce([&gBuff, dummyData]() -> CURLcode
				{
					gBuff.assign(dummyData.begin(), dummyData.end());
					return CURLE_OK;
				});
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetBufferedDuration())
		.WillOnce(Return(10.0))
		.WillOnce(Return(8.0));

	EXPECT_TRUE(p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error, &downloadTime, "0-150",
								eCURLINSTANCE_MANIFEST_MAIN, resetBuffer, &bitrate, &fogError, 0.0));
}

/**
 * @brief GetFile() must discard response headers left by a failed attempt before retrying.
 *
 * The first attempt fails with CURLE_RECV_ERROR after an X-Reason header was parsed;
 * the retry succeeds without that header, so it must not be reported.
 */
TEST_F(PrivAampTests, GetFileTest_RetryAfterRecvErrorDiscardsStaleResponseHeaders)
{
	std::string effectiveUrl;
	int http_error = 0;
	std::vector<uint8_t> gBuff{};
	double downloadTime;
	BitsPerSecond bitrate;
	int fogError;
	using namespace std::string_view_literals;
	constexpr auto dummyData = "0x0a"sv;
	constexpr auto curlInstance = eCURLINSTANCE_MANIFEST_MAIN;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();
	p_aamp->curl[curlInstance] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[curlInstance] = 2000;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockAampCurlStore, GetCurlResponseCode(mCurlEasyHandle)).WillOnce(Return(200));

	EXPECT_CALL(*g_mockCurl, curl_easy_perform(mCurlEasyHandle))
		.WillOnce([this, curlInstance]() -> CURLcode
				{
					// Stands in for HandleSSLHeaderCallback() running before the connection reset
					p_aamp->httpRespHeaders[curlInstance].type = eHTTPHEADERTYPE_XREASON;
					p_aamp->httpRespHeaders[curlInstance].data = "stale reason;";
					return CURLE_RECV_ERROR;
				})
		.WillOnce([&gBuff, dummyData]() -> CURLcode
				{
					gBuff.assign(dummyData.begin(), dummyData.end());
					return CURLE_OK;
				});

	EXPECT_TRUE(p_aamp->GetFile("remoteurl", eMEDIATYPE_MANIFEST, gBuff, effectiveUrl, http_error, &downloadTime, nullptr,
								curlInstance, true, &bitrate, &fogError, 0.0));
	EXPECT_EQ(p_aamp->httpRespHeaders[curlInstance].type, eHTTPHEADERTYPE_UNKNOWN);
	EXPECT_TRUE(p_aamp->httpRespHeaders[curlInstance].data.empty());
}

TEST_F(PrivAampTests,GetOnVideoEndSessionStatDataTest)
{
	std::string stringData= "sampleStringdata";
	p_aamp->GetOnVideoEndSessionStatData(stringData);
}

TEST_F(PrivAampTests,TeardownStreamTest)
{
	bool newTune = true;

	p_aamp->TeardownStream(newTune);
	EXPECT_EQ(0,p_aamp->mDiscontinuityTuneOperationId);

	// The first call to TeardownStream on a PrivateInstanceAamp will not stop the AAMPGstPlayer, so call it again
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStoppingStreamSink(p_aamp)).WillOnce(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, Stop(!newTune));
	p_aamp->TeardownStream(newTune);
}

TEST_F(PrivAampTests,TeardownStreamTest_1)
{
	p_aamp->TeardownStream(false);
	EXPECT_EQ(0,p_aamp->mDiscontinuityTuneOperationId);
	
	p_aamp->TeardownStream(true,true);
	EXPECT_EQ(0,p_aamp->mDiscontinuityTuneOperationId);
}

// Verify notifyCleanup is called on full teardown (newTune=true) with SecManager enabled
TEST_F(PrivAampTests, TeardownStream_DRMCleanup_CalledOnNewTune)
{
	// First call makes streamerIsActive = true
	p_aamp->TeardownStream(false);

	// Configure conditions for DRM cleanup path
	p_aamp->SetLocalAAMPTsb(false);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseSecManager))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseFireboltSDK))
		.WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStoppingStreamSink(p_aamp))
		.WillOnce(Return(nullptr));
	EXPECT_CALL(*g_mockAampLicenseManager, notifyCleanup()).Times(1);

	p_aamp->TeardownStream(true);
}

// Verify notifyCleanup is NOT called on seek/temporary teardown (newTune=false)
TEST_F(PrivAampTests, TeardownStream_DRMCleanup_NotCalledOnSeek)
{
	// First call makes streamerIsActive = true
	p_aamp->TeardownStream(false);

	p_aamp->SetLocalAAMPTsb(false);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseSecManager))
		.WillRepeatedly(Return(true));

	// notifyCleanup must NOT be called for seek teardown
	EXPECT_CALL(*g_mockAampLicenseManager, notifyCleanup()).Times(0);

	p_aamp->TeardownStream(false);
}

// Verify notifyCleanup is NOT called when IsLocalAAMPTsb() is true
TEST_F(PrivAampTests, TeardownStream_DRMCleanup_NotCalledForLocalTsb)
{
	// First call makes streamerIsActive = true
	p_aamp->TeardownStream(false);

	p_aamp->SetLocalAAMPTsb(true);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseSecManager))
		.WillRepeatedly(Return(true));

	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStoppingStreamSink(p_aamp))
		.WillOnce(Return(nullptr));
	EXPECT_CALL(*g_mockAampLicenseManager, notifyCleanup()).Times(0);

	p_aamp->TeardownStream(true);
}

// Verify notifyCleanup is NOT called when neither SecManager nor FireboltSDK is configured
TEST_F(PrivAampTests, TeardownStream_DRMCleanup_NotCalledWithoutDrmConfig)
{
	// First call makes streamerIsActive = true
	p_aamp->TeardownStream(false);

	p_aamp->SetLocalAAMPTsb(false);
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseSecManager))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseFireboltSDK))
		.WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStoppingStreamSink(p_aamp))
		.WillOnce(Return(nullptr));
	EXPECT_CALL(*g_mockAampLicenseManager, notifyCleanup()).Times(0);

	p_aamp->TeardownStream(true);
}

TEST_F(PrivAampTests,TeardownStreamTest_2)
{
	EXPECT_EQ(0,p_aamp->rate);
	p_aamp->Stop();
	EXPECT_EQ(1,p_aamp->rate);
	bool flag = p_aamp->IsDiscontinuityProcessPending();
	EXPECT_FALSE(flag);
	p_aamp->SetContentType("VOD");
	PlaybackErrorType errorType = eGST_ERROR_UNDERFLOW;
	AampMediaType trackType = eMEDIATYPE_VIDEO;

	EXPECT_EQ(0,p_aamp->mDiscontinuityTuneOperationId);
	AAMPPlayerState state = eSTATE_IDLE;
	p_aamp->SetState(state, true);
	p_aamp->ScheduleRetune(errorType,trackType);

	EXPECT_EQ(0,p_aamp->mDiscontinuityTuneOperationId);

	p_aamp->TeardownStream(false);
	EXPECT_EQ(0,p_aamp->mDiscontinuityTuneOperationId);
}

TEST_F(PrivAampTests,SetupPipeSessionTest)
{
	EXPECT_TRUE(p_aamp->SetupPipeSession());
}

TEST_F(PrivAampTests,ClosePipeSessionTest)
{
	p_aamp->ClosePipeSession();
}

TEST_F(PrivAampTests,SendMessageOverPipeTest)
{
	const char *str;
	p_aamp->SendMessageOverPipe(str,25);
}


TEST_F(PrivAampTests, TuneHelperTest_2)
{
	TuneType tuneType=eTUNETYPE_LAST;
	bool flag = p_aamp->IsNewTune();
	EXPECT_TRUE(flag);

	p_aamp->Tune("sampleUrl",true,NULL,true,false,NULL,true,NULL,0, session_id,NULL);

	p_aamp->mMediaFormat=eMEDIAFORMAT_HDMI;
	p_aamp->TuneHelper(tuneType,true);

	p_aamp->mMediaFormat=eMEDIAFORMAT_DASH;
	p_aamp->TuneHelper(tuneType,true);
}

TEST_F(PrivAampTests, TuneHelperTest_3)
{
	TuneType tuneType=eTUNETYPE_NEW_NORMAL;
	p_aamp->TuneHelper(tuneType,true);
	bool flag = p_aamp->IsNewTune();
	EXPECT_TRUE(flag);
}

TEST_F(PrivAampTests, ReloadTSBTest)
{
	p_aamp->mFogTSBEnabled=true;
	p_aamp->mMediaFormat=eMEDIAFORMAT_HLS;
	p_aamp->ReloadTSB();

	p_aamp->mMediaFormat=eMEDIAFORMAT_DASH;
	p_aamp->ReloadTSB();

	EXPECT_NE(0,p_aamp->mMediaFormat);
}

TEST_F(PrivAampTests, TuneTest)
{
	EXPECT_CALL(*g_mockAampStreamSinkManager, ActivatePlayer(p_aamp));
	p_aamp->Tune("sampleUrl",true,NULL,true,false,NULL,true,NULL,0, session_id,NULL);
}

TEST_F(PrivAampTests, TuneTest_1)
{
	EXPECT_CALL(*g_mockAampStreamSinkManager, UpdateTuningPlayer(p_aamp));
	p_aamp->Tune("sampleUrl",false,NULL,true,false,NULL,true,NULL,0, session_id,NULL);
}

TEST_F(PrivAampTests, TuneTest_2)
{
	EXPECT_CALL(*g_mockAampStreamSinkManager, ActivatePlayer(p_aamp));
	const char* manifestData = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<MPD xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"";
	p_aamp->Tune("sampleUrl",true,NULL,true,false,NULL,true,NULL,0, session_id,manifestData);
}

TEST_F(PrivAampTests, GetLangCodePreferenceTest)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_LanguageCodePreference))
		.WillOnce(Return(ISO639_PREFER_3_CHAR_BIBLIOGRAPHIC_LANGCODE));
	ASSERT_EQ(p_aamp->GetLangCodePreference(), ISO639_PREFER_3_CHAR_BIBLIOGRAPHIC_LANGCODE);
}

TEST_F(PrivAampTests, GetMediaFormatTypeTest)
{
	MediaFormat  type = p_aamp->GetMediaFormatType("hdmiin:");
	EXPECT_EQ(5,type);

	type = p_aamp->GetMediaFormatType("cvbsin:");
	EXPECT_EQ(6,type);

	type = p_aamp->GetMediaFormatType("live:");
	EXPECT_EQ(4,type);

	type = p_aamp->GetMediaFormatType("ocap://");
	EXPECT_EQ(8,type);

	type = p_aamp->GetMediaFormatType("http://127.0.0.1");
	EXPECT_EQ(9,type);

	type = p_aamp->GetMediaFormatType("m3u8");
	EXPECT_EQ(9,type);

	type = p_aamp->GetMediaFormatType("mpd");
	EXPECT_EQ(9,type);

	type = p_aamp->GetMediaFormatType("abc");
	EXPECT_EQ(9,type);

	type = p_aamp->GetMediaFormatType("abcpppppppppppppppppppppppppppasadsafadxyz");
	EXPECT_EQ(9,type);

	type = p_aamp->GetMediaFormatType("abcpppppppppppppppppppppppppppasadsafadxyzqwertyuippadsghjkl");
	EXPECT_EQ(9,type);

	type = p_aamp->GetMediaFormatType("abc!!!!!@@@@@@@@@@@#############$$$$$5%^^^ppppppppasadsafadxyzqwertyuippadsghjkl");
	EXPECT_EQ(9,type);
}

TEST_F(PrivAampTests, CheckForDiscontinuityStallTest)
{
	p_aamp->CheckForDiscontinuityStall(eMEDIATYPE_VIDEO);
	EXPECT_EQ(p_aamp->mDiscontinuityTuneOperationId,0);
}

TEST_F(PrivAampTests, GetContentTypeTest)
{
	ContentType type;
	const char *ctype[]= {"Unknown","CDVR","VOD","LINEAR_TV","IVOD","EAS","xfinityhome","DVR","MDVR","IPDVR","PPV","OTT","OTA","HDMI_IN","COMPOSITE_IN","SLE"};
	for (int i= ContentType_UNKNOWN ; i< ContentType_MAX ;i++)
	{
	p_aamp->SetContentType(ctype[i]);
	type=p_aamp->GetContentType();
	EXPECT_EQ(type,i);
	}

	p_aamp->SetContentType("SLE");
	type=p_aamp->GetContentType();
	EXPECT_EQ(type,15);


	p_aamp->SetContentType("QWERTY");
	type=p_aamp->GetContentType();
	EXPECT_EQ(type,0);

	p_aamp->SetContentType("");
	type=p_aamp->GetContentType();
	EXPECT_EQ(type,0);

	p_aamp->SetContentType(NULL);
	type=p_aamp->GetContentType();
	EXPECT_EQ(type,0);
}

TEST_F(PrivAampTests,IsPlayEnabledTest)
{
	bool val = p_aamp->IsPlayEnabled();
	EXPECT_TRUE(val);
}

TEST_F(PrivAampTests,detachTest)
{
	p_aamp->mbPlayEnabled=true;
	p_aamp->detach();

	p_aamp->mbPlayEnabled=false;
	p_aamp->detach();

	EXPECT_FALSE(p_aamp->mSinkPaused.load());
	EXPECT_NE(p_aamp->seek_pos_seconds,0);
}

TEST_F(PrivAampTests,getAampCacheHandlerTest)
{
	AampCacheHandler *cHandler = p_aamp->getAampCacheHandler();
}

TEST_F(PrivAampTests,GetMaximumBitrateTest)
{
	long val = p_aamp->GetMaximumBitrate();
	EXPECT_NE(val,110987);

	val = p_aamp->GetMinimumBitrate();
	EXPECT_NE(val,110987);

	val = p_aamp->GetDefaultBitrate();
	EXPECT_NE(val,110987);

	val = p_aamp->GetDefaultBitrate4K();
	EXPECT_NE(val,110987);

	val = p_aamp->GetIframeBitrate();
	EXPECT_NE(val,110987);

	val = p_aamp->GetIframeBitrate4K();
	EXPECT_NE(val,110987);
}

TEST_F(PrivAampTests,EndOfStreamReachedTest)
{
	p_aamp->EndOfStreamReached(eMEDIATYPE_SUBTITLE);
}

TEST_F(PrivAampTests,EndOfStreamReachedTest_1)
{
	p_aamp->SetState(eSTATE_BUFFERING, true);
	p_aamp->EndOfStreamReached(eMEDIATYPE_VIDEO);
}

TEST_F(PrivAampTests,GetSeekBaseTest)
{
	double val = p_aamp->GetSeekBase();
	EXPECT_NE(val,110.987);
}

TEST_F(PrivAampTests,GetCurrentDRMTest)
{
	DrmHelperPtr var = p_aamp->GetCurrentDRM();
}

TEST_F(PrivAampTests,GetThumbnailTracksTest)
{
	std::string str = p_aamp->GetThumbnailTracks();
}

TEST_F(PrivAampTests,GetThumbnailsTest)
{
	std::string str = p_aamp->GetThumbnails(10.987676,45.465472);
}

TEST_F(PrivAampTests,GetTuneEventConfigTest)
{
	int val = p_aamp->GetTuneEventConfig(true);
	EXPECT_NE(val,10);

	val = p_aamp->GetTuneEventConfig(false);
	EXPECT_NE(val,10);
}
TEST_F(PrivAampTests,UpdatePreferredAudioListTest)
{
	p_aamp->preferredRenditionString="redention1,";
	p_aamp->preferredRenditionString="redention2,";
	p_aamp->preferredRenditionString="redention3";
	p_aamp->UpdatePreferredAudioList();

	EXPECT_FALSE(p_aamp->preferredRenditionString.empty());
	EXPECT_NE(p_aamp->preferredRenditionList.size(),0);
}

TEST_F(PrivAampTests,UpdatePreferredAudioListTest_1)
{
	p_aamp->preferredCodecString="codec1,";
	p_aamp->preferredCodecString="codec2,";
	p_aamp->preferredCodecString="codec3,";

	p_aamp->UpdatePreferredAudioList();

	EXPECT_FALSE(p_aamp->preferredCodecString.empty());
	EXPECT_NE(p_aamp->preferredCodecList.size(),0);
}

TEST_F(PrivAampTests,UpdatePreferredAudioListTest_2)
{
	p_aamp->preferredLanguagesString="language1,";
	p_aamp->preferredLanguagesString="language2,";
	p_aamp->preferredLanguagesString="language3";

	p_aamp->UpdatePreferredAudioList();

	EXPECT_FALSE(p_aamp->preferredLanguagesString.empty());
	EXPECT_NE(p_aamp->preferredLanguagesList.size(),10);
}

TEST_F(PrivAampTests,UpdatePreferredAudioListTest_3)
{
	p_aamp->preferredLabelsString="label1,";
	p_aamp->preferredLabelsString="label2,";
	p_aamp->preferredLabelsString="label3";

	p_aamp->UpdatePreferredAudioList();

	EXPECT_FALSE(p_aamp->preferredLabelsString.empty());
	EXPECT_NE(p_aamp->preferredLabelList.size(),10);
}


TEST_F(PrivAampTests,SetEventPriorityAsyncTuneTest)
{
	p_aamp->SetEventPriorityAsyncTune(true);
}

TEST_F(PrivAampTests,SetEventPriorityAsyncTuneTest_1)
{
	p_aamp->SetEventPriorityAsyncTune(false);
}

TEST_F(PrivAampTests,GetAsyncTuneConfigTest)
{
	p_aamp->GetAsyncTuneConfig();
	EXPECT_FALSE(p_aamp->mAsyncTuneEnabled);
}

TEST_F(PrivAampTests,UpdateVideoRectangleTest)
{
	p_aamp->UpdateVideoRectangle(100,200,300,400);
}

TEST_F(PrivAampTests,UpdateVideoRectangleTest_1)
{
	p_aamp->UpdateVideoRectangle(100,200,1000,4000);
}
TEST_F(PrivAampTests,UpdateVideoRectangleTest_2)
{
	p_aamp->UpdateVideoRectangle(0,0,0,0);
}

TEST_F(PrivAampTests,SetVideoRectangleTest)
{
	p_aamp->SetVideoRectangle(100,200,300,400);
}

TEST_F(PrivAampTests,SetVideoRectangleTest_1)
{
	p_aamp->SetVideoRectangle(100,200,3000,4000);

	p_aamp->SetVideoRectangle(0,0,0,0);
}

TEST_F(PrivAampTests,SetVideoRectangleTest_2)
{
	p_aamp->SetState(eSTATE_PAUSED, true);

	p_aamp->mMediaFormat = eMEDIAFORMAT_OTA;
	p_aamp->SetVideoRectangle(100,200,300,400);

	p_aamp->mMediaFormat = eMEDIAFORMAT_HLS;
	p_aamp->SetVideoRectangle(100,200,300,400);

	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	p_aamp->SetVideoRectangle(100,200,300,400);
}

TEST_F(PrivAampTests,SetVideoZoomTest)
{
	p_aamp->SetVideoZoom(VIDEO_ZOOM_FULL);

	p_aamp->SetVideoZoom(VIDEO_ZOOM_NONE);
}

TEST_F(PrivAampTests,SetVideoMuteTest)
{
	p_aamp->SetVideoMute(true);

	p_aamp->SetVideoMute(false);
}

TEST_F(PrivAampTests,SetSubtitleMuteTest)
{
	p_aamp->SetSubtitleMute(true);

	p_aamp->SetSubtitleMute(false);
}

TEST_F(PrivAampTests,SetAudioVolumeTest)
{
	p_aamp->SetAudioVolume(0);

	p_aamp->SetAudioVolume(10);
	p_aamp->SetAudioVolume(100);
	p_aamp->SetAudioVolume(1000);
	p_aamp->SetAudioVolume(10000);
}

TEST_F(PrivAampTests,SetAudioVolumeTest_1)
{
	p_aamp->SetAudioVolume(-10);
	p_aamp->SetAudioVolume(-100);
}

TEST_F(PrivAampTests,DisableDownloadsTest)
{
	p_aamp->DisableDownloads();
	EXPECT_FALSE(p_aamp->mDownloadsEnabled);
}

TEST_F(PrivAampTests,DownloadsAreEnabledTest)
{
	p_aamp->DownloadsAreEnabled();
	EXPECT_TRUE(p_aamp->mDownloadsEnabled);
}

TEST_F(PrivAampTests,EnableDownloadsTest)
{
	p_aamp->EnableDownloads();
	EXPECT_TRUE(p_aamp->mDownloadsEnabled);
}

TEST_F(PrivAampTests,interruptibleMsSleepTest)
{
	p_aamp->interruptibleMsSleep(0);
	EXPECT_TRUE(p_aamp->mDownloadsEnabled);
}


TEST_F(PrivAampTests,GetDurationMsTest)
{
	long long val = p_aamp->GetDurationMs();
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests,GetDurationMsTest_1)
{
	p_aamp->mMediaFormat = eMEDIAFORMAT_PROGRESSIVE;
	long long val = p_aamp->GetDurationMs();
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests,DurationFromStartOfPlaybackMsTest)
{
	long long val = p_aamp->DurationFromStartOfPlaybackMs();
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests,DurationFromStartOfPlaybackMsTest_1)
{
	p_aamp->mMediaFormat = eMEDIAFORMAT_PROGRESSIVE;
	long long val = p_aamp->DurationFromStartOfPlaybackMs();
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests,GetPositionMsTest)
{
	p_aamp->seek_pos_seconds = 0;
	long long val = p_aamp->GetPositionMs();
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests,GetPositionMsTest_1)
{
	p_aamp->seek_pos_seconds = 10109;
	long long val = p_aamp->GetPositionMs();
	EXPECT_NE(val,0);
}

TEST_F(PrivAampTests,LockGetPositionMsTest)
{
	bool flag = p_aamp->LockGetPositionMilliseconds();
	EXPECT_TRUE(flag);
}

TEST_F(PrivAampTests,UnlockGetPositionMsTest)
{
	p_aamp->UnlockGetPositionMilliseconds();
}

TEST_F(PrivAampTests,GetPositionRelativeToSeekMillisecondsTest)
{
	p_aamp->SetState(eSTATE_SEEKING, true);
	long long val  = p_aamp->GetPositionRelativeToSeekMilliseconds();
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests,GetPositionRelativeToSeekMillisecondsTest_1)
{
	p_aamp->seek_pos_seconds = 123450;
	p_aamp->SetState(eSTATE_SEEKING, true);
	long long val  = p_aamp->GetPositionRelativeToSeekMilliseconds();
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests,GetPositionMillisecondsTest)
{
	p_aamp->trickStartUTCMS=123456789;
	long long val  = p_aamp->GetPositionMilliseconds();
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests,SendStreamCopyTest)
{
	std::vector<uint8_t> emptyBuffer;
	EXPECT_FALSE(p_aamp->SendStreamCopy(eMEDIATYPE_VIDEO, emptyBuffer, 12.34, 34.567, 465.7696));
}

// DISABLED - this is not actually testing anything, just calling the method to ensure no crash
// needs a better test implementation
TEST_F(PrivAampTests, DISABLED_SendStreamTransferTest)
{
	std::vector<uint8_t> buf;
	p_aamp->SendStreamTransfer(eMEDIATYPE_VIDEO,buf,182.34,374.567,465.7696,true,true);
	p_aamp->SendStreamTransfer(eMEDIATYPE_VIDEO,buf,182.34,374.567,465.7696,false,false);
	p_aamp->SendStreamTransfer(eMEDIATYPE_VIDEO,buf,182.34,374.567,465.7696,true,false);
	p_aamp->SendStreamTransfer(eMEDIATYPE_VIDEO,buf,182.34,374.567,465.7696,false,true);
}

TEST_F(PrivAampTests,IsLiveTest)
{
	EXPECT_FALSE(p_aamp->IsLive());
	EXPECT_FALSE(p_aamp->IsLiveStream());
}

TEST_F(PrivAampTests,IsAudioPlayContextCreationSkippedTest)
{
	p_aamp->IsAudioPlayContextCreationSkipped();
	EXPECT_FALSE(p_aamp->IsAudioPlayContextCreationSkipped());
}

TEST_F(PrivAampTests,DISABLED_stopTest)
{
	constexpr long long POS = 1234;
	p_aamp->rate = AAMP_NORMAL_PLAY_RATE;
	p_aamp->StartPausePositionMonitoring(POS);
	// Give some time for the PausePositionMonitoring thread to start
	std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_EQ(POS, p_aamp->mPausePositionMilliseconds);
	//EXPECT_TRUE(p_aamp->mPausePositionMonitoringThreadStarted);

	p_aamp->Stop();
	// Give some time for the PausePositionMonitoring thread to be destroyed
	std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_FALSE(p_aamp->mAutoResumeTaskPending);

	// StopPausePositionMonitoring() should have been called
	EXPECT_EQ(-1, p_aamp->mPausePositionMilliseconds);
	//EXPECT_FALSE(p_aamp->mPausePositionMonitoringThreadStarted);
}

TEST_F(PrivAampTests,stopTest_1)
{
	EXPECT_CALL(*g_mockAampLicenseManager, setSessionMgrState(SessionMgrState::eSESSIONMGR_INACTIVE));
	p_aamp->Stop();
	EXPECT_FALSE(p_aamp->mAutoResumeTaskPending);
	EXPECT_FALSE(p_aamp->IsFogTSBSupported());
}

TEST_F(PrivAampTests,SaveTimedMetadateTest)
{
	const char *szContent = "savemetadatacontent";
	int nb = (int)strlen(szContent);

	p_aamp->SaveTimedMetadata(0, "somesampleString#@$##@",szContent, nb );
	p_aamp->SaveTimedMetadata(0, "somesampleString#@$##@",szContent, nb,NULL,10);
	p_aamp->SaveTimedMetadata(0, "somesampleString#@$##@",szContent, nb,NULL,0);

	EXPECT_NE(p_aamp->timedMetadata.size(),0);
}

TEST_F(PrivAampTests,SaveNewTimedMetadataTest)
{
	const char *szContent = "savemetadatacontent";
	int nb = (int)strlen(szContent);

	p_aamp->SaveNewTimedMetadata(0, "somesampleString#@$##@", szContent, nb);
	p_aamp->SaveNewTimedMetadata(0, "somesampleString#@$##@", szContent, nb, NULL,10);
	p_aamp->SaveNewTimedMetadata(0, "somesampleString#@$##@", szContent, nb, NULL,0);

	EXPECT_NE(p_aamp->timedMetadataNew.size(),0);
}

TEST_F(PrivAampTests,ReportTimedMetadataTest)
{
	p_aamp->ReportTimedMetadata(false);
	EXPECT_NE(p_aamp->mTimedMetadataStartTime,0);

	p_aamp->ReportTimedMetadata(12325454,"sample","sample1",7,true,"sample2",21.332);
}

TEST_F(PrivAampTests,ReportTimedMetadataTest_1)
{
	EXPECT_TRUE(p_aamp->IsNewTune());
	p_aamp->ReportTimedMetadata(true);
	EXPECT_NE(p_aamp->mTimedMetadataStartTime,0);

	p_aamp->ReportTimedMetadata(12325454,"sample","sample1",7,false,"sample2",21.332);
}

TEST_F(PrivAampTests,ReportBulkTimedMetadataTest)
{
	p_aamp->ReportBulkTimedMetadata();

	EXPECT_NE(p_aamp->mTimedMetadataStartTime,0);

	EXPECT_EQ(p_aamp->mTimedMetadataDuration,0);
}

TEST_F(PrivAampTests,ReportContentGapTest)
{
	p_aamp->ReportContentGap(132322356,"sample",1232424415);
	p_aamp->ReportContentGap(0,"sample",0);
	p_aamp->ReportContentGap(10,"sample",100);
	p_aamp->ReportContentGap(-10987610,"sample",10.0388755555555);
}

MATCHER_P2(OfTypeWithCCHandle, type, handle, "")
{
	return (type == arg->getType()) &&
		   (handle == dynamic_pointer_cast<CCHandleEvent>(arg)->getCCHandle());
}

TEST_F(PrivAampTests, InitializeCCTest)
{
	// Must not call StreamSinkManager due to risk of deadlock taking the StreamSink mutex.
	// This applies because InitializeCC is currently called on a GStreamer thread.
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).Times(0);

	p_aamp->InitializeCC(999);
}

TEST_F(PrivAampTests, NotifyFirstFrameReceivedTest)
{
	// Must not call StreamSinkManager due to risk of deadlock taking the StreamSink mutex.
	// This applies because NotifyFirstFrameReceived is currently called on a GStreamer thread.
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).Times(0);

	p_aamp->NotifyFirstFrameReceived(999);
}

TEST_F(PrivAampTests,NotifyFirstFrameReceivedTest_1)
{
	p_aamp->SetState(eSTATE_IDLE, true);
	p_aamp->NotifyFirstFrameReceived(0);
}

TEST_F(PrivAampTests,NotifyFirstFrameReceivedTest_2)
{
	TuneType tuneType = eTUNETYPE_NEW_NORMAL;
	p_aamp->TuneHelper(tuneType, false);
	p_aamp->NotifyFirstFrameReceived(0);

	AAMPPlayerState state = p_aamp->GetState();
	EXPECT_EQ(state,8);
}

TEST_F(PrivAampTests,NotifyFirstFrameReceivedTest_3)
{
	p_aamp->SetState(eSTATE_PLAYING, true);

	TuneType tuneType = eTUNETYPE_NEW_NORMAL;
	p_aamp->TuneHelper(tuneType, true);
	p_aamp->NotifyFirstFrameReceived(0);

	AAMPPlayerState state = p_aamp->GetState();
	EXPECT_NE(state,8);
}

TEST_F(PrivAampTests,DiscontinuityTest)
{
	bool flag = p_aamp->Discontinuity(eMEDIATYPE_VIDEO,true);
	EXPECT_TRUE(flag);

	flag = p_aamp->Discontinuity(eMEDIATYPE_VIDEO,false);
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampTests,ScheduleRetuneTest)
{
	p_aamp->ScheduleRetune(eGST_ERROR_PTS,eMEDIATYPE_VIDEO);
	EXPECT_EQ(p_aamp->mDiscontinuityTuneOperationId,0);
}

TEST_F(PrivAampTests,ScheduleRetuneTest_1)
{
	p_aamp->SetState(eSTATE_IDLE, true);
	TuneType tuneType = eTUNETYPE_SEEKTOLIVE;
	p_aamp->TuneHelper(tuneType, true);
		p_aamp->ScheduleRetune(eGST_ERROR_PTS,eMEDIATYPE_VIDEO);

	EXPECT_EQ(p_aamp->mDiscontinuityTuneOperationId,0);
}

TEST_F(PrivAampTests,ScheduleRetuneTest_2)
{
	p_aamp->SetState(eSTATE_PLAYING, true);
	p_aamp->ScheduleRetune(eGST_ERROR_VIDEO_BUFFERING,eMEDIATYPE_VIDEO);
	EXPECT_EQ(p_aamp->mDiscontinuityTuneOperationId,0);
}

TEST_F(PrivAampTests,GetStateTest)
{
	p_aamp->SetState(eSTATE_IDLE, true);

	AAMPPlayerState state = p_aamp->GetState();

	state = p_aamp->GetState();
	p_aamp->SetState(eSTATE_PLAYING, true);

	state = p_aamp->GetState();
}

TEST_F(PrivAampTests,IsSinkCacheEmptyTest)
{
	bool flag =	p_aamp->IsSinkCacheEmpty(eMEDIATYPE_VIDEO);
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampTests,ResetEOSSignalledFlagTest)
{
	p_aamp->ResetEOSSignalledFlag();
}

TEST_F(PrivAampTests,NotifyFragmentCachingCompleteTest)
{
	p_aamp->NotifyFragmentCachingComplete();
}

TEST_F(PrivAampTests,NotifyFragmentCachingCompleteTest_1)
{
	p_aamp->SetState(eSTATE_BUFFERING, true);

	AAMPPlayerState state = p_aamp->GetState();
	EXPECT_EQ(state,5);

	p_aamp->NotifyFragmentCachingComplete();
	EXPECT_NE(state,8);
}

TEST_F(PrivAampTests,SendTunedEventTest)
{
	EXPECT_FALSE(p_aamp->SendTunedEvent(true));

	EXPECT_FALSE(p_aamp->SendTunedEvent(false));
}

TEST_F(PrivAampTests,SendTunedEventTest_1)
{
	TuneType tuneType = eTUNETYPE_NEW_NORMAL;
	p_aamp->TuneHelper(tuneType, true);

	EXPECT_TRUE(p_aamp->SendTunedEvent(true));
}

TEST_F(PrivAampTests,SendVideoEndEventTest)
{
	EXPECT_FALSE(p_aamp->SendVideoEndEvent());
	CVideoStat * mVideoEnd;
	if( mVideoEnd == NULL)
	{
	mVideoEnd = new CVideoStat("DASH");
	}
	EXPECT_FALSE(p_aamp->SendVideoEndEvent());
}

TEST_F(PrivAampTests,UpdateVideoEndProfileResolutionTest)
{
	p_aamp->UpdateVideoEndProfileResolution(eMEDIATYPE_VIDEO,12345,15,30);

	p_aamp->UpdateVideoEndTsbStatus(TRUE);
	p_aamp->UpdateVideoEndTsbStatus(FALSE);

	p_aamp->UpdateProfileCappedStatus();
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest)
{
	p_aamp->UpdateVideoEndMetrics(12.34567);

	std::string strUrl = "strUrl";
	p_aamp->UpdateVideoEndMetrics(eMEDIATYPE_VIDEO, 12345, 123, strUrl, 10.98, 99.99);
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest_1)
{
	std::string strUrl = "strUrl";
	p_aamp->UpdateVideoEndMetrics(eMEDIATYPE_VIDEO, 12345, 123, strUrl, 10.98, 99.99,true,true,NULL);
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest_2)
{
	std::string strUrl = "strUrl";
	p_aamp->UpdateVideoEndMetrics(eMEDIATYPE_VIDEO, 12345, 123, strUrl, 10.98, 99.99,false,true,NULL);
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest_3)
{
	std::string strUrl = "strUrl";
	p_aamp->UpdateVideoEndMetrics(eMEDIATYPE_VIDEO, 12345, 123, strUrl, 10.98, 99.99,false,false,NULL);
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest_4)
{
	std::string strUrl = "strUrl";
	p_aamp->UpdateVideoEndMetrics(eMEDIATYPE_VIDEO, 12345, CURLE_ABORTED_BY_CALLBACK, strUrl, 10.98, 99.99,false,false,NULL);
}

TEST_F(PrivAampTests,IsFragmentCachingRequiredTest)
{
	EXPECT_FALSE(p_aamp->IsFragmentCachingRequired());
}

TEST_F(PrivAampTests,GetPlayerVideoSizeTest)
{
	int width  = 1280;
	int height = 720;
	p_aamp->GetPlayerVideoSize(width, height);

	width  = 938710;
	height = 932410;
	p_aamp->GetPlayerVideoSize(width, height);
}

TEST_F(PrivAampTests,SetCallbackAsDispatchedTest)
{
	p_aamp->SetCallbackAsDispatched(56);
	p_aamp->SetCallbackAsDispatched(0);
	p_aamp->SetCallbackAsDispatched(989989);

	p_aamp->SetCallbackAsPending(56);
	p_aamp->SetCallbackAsPending(0);
	p_aamp->SetCallbackAsPending(9999999);
}

TEST_F(PrivAampTests,AddCustomHTTPHeaderTest)
{
	std::vector<std::string> headerValue;
	headerValue.push_back("sample");
	headerValue.push_back("sample:text");
	headerValue.push_back("");
	headerValue.push_back("sampletext&&&&S&&&&&&&&&&&&&&&&&&*&&&&&&&&&&&&&&&&&&&&&&&@$#^^^^^^^^^^^^^^^^^^^^^^^");
	p_aamp->AddCustomHTTPHeader("string",headerValue,false);
}

TEST_F(PrivAampTests,UpdateLiveOffsetTest)
{
	p_aamp->SetContentType("EAS");

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_CDVRLiveOffset))
		.WillOnce(Return(1.1));
	p_aamp->UpdateLiveOffset();

	ASSERT_EQ(p_aamp->mLiveOffset, 1.1);
}

TEST_F(PrivAampTests,UpdateLiveOffsetTest_1)
{
	p_aamp->SetContentType("SLE");

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_LiveOffset))
		.WillOnce(Return(2.2));
	p_aamp->UpdateLiveOffset();

	ASSERT_EQ(p_aamp->mLiveOffset, 2.2);
}

TEST_F(PrivAampTests,SendStalledErrorEventTest)
{
	p_aamp->SendStalledErrorEvent();
}

TEST_F(PrivAampTests,UpdateSubtitleTimestampTest)
{
	p_aamp->UpdateSubtitleTimestamp();

	p_aamp->PauseSubtitleParser(true);
	p_aamp->PauseSubtitleParser(false);
}

TEST_F(PrivAampTests, NotifyFirstBufferProcessedTest)
{
	// Must not call StreamSinkManager due to risk of deadlock taking the StreamSink mutex.
	// This applies because NotifyFirstBufferProcessed is currently called on a GStreamer thread.
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).Times(0);

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableGstPositionQuery)).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseSecManager)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampLicenseManager, setVideoWindowSize(1024, 768));
//PECT_CALL(*g_mockDRMSessionManager, setVideoWindowSize(1024, 768));
	p_aamp->NotifyFirstBufferProcessed(std::string("0,0,1024,768"));
}

TEST_F(PrivAampTests, NotifyFirstBufferProcessedTest_VideoRectangleEmpty)
{
	// Must not call StreamSinkManager due to risk of deadlock taking the StreamSink mutex.
	// This applies because NotifyFirstBufferProcessed is currently called on a GStreamer thread.
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).Times(0);

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableGstPositionQuery)).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseSecManager)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampLicenseManager, setVideoWindowSize(0, 0));
//	EXPECT_CALL(*g_mockDRMSessionManager, setVideoWindowSize(0, 0));
	p_aamp->NotifyFirstBufferProcessed(std::string());
}

TEST_F(PrivAampTests,NotifyFirstBufferProcessedTest_1)
{
	p_aamp->SetState(eSTATE_IDLE, true);

	AAMPPlayerState state = p_aamp->GetState();
	EXPECT_EQ(state,0);
}

TEST_F(PrivAampTests,NotifyFirstBufferProcessedTest_2)
{
	p_aamp->SetState(eSTATE_SEEKING, true);

	TuneType tuneType = eTUNETYPE_NEW_NORMAL;
	p_aamp->TuneHelper(tuneType, false);//true

	AAMPPlayerState state = p_aamp->GetState();
	EXPECT_EQ(state,4);//8 nov8
}

TEST_F(PrivAampTests,NotifyFirstBufferProcessedTest_3)
{
	p_aamp->SetState(eSTATE_SEEKING, true);

	TuneType tuneType = eTUNETYPE_NEW_NORMAL;
	p_aamp->TuneHelper(tuneType, true);

	AAMPPlayerState state = p_aamp->GetState();
	EXPECT_EQ(state,4);//8 nov8
}

TEST_F(PrivAampTests,ResetTrickStartUTCTimeTest)
{
	p_aamp->ResetTrickStartUTCTime();
	EXPECT_EQ(p_aamp->trickStartUTCMS,0);
}


TEST_F(PrivAampTests,getStreamTypeTest)
{
	int val = p_aamp->getStreamType();
	EXPECT_EQ(10,val);
}


TEST_F(PrivAampTests,GetMediaFormatTypeEnumTest)
{
	int val = p_aamp->GetMediaFormatTypeEnum();
	EXPECT_EQ(0,val);
}


TEST_F(PrivAampTests,NotifyFirstFragmentDecryptedTest)
{
	p_aamp->NotifyFirstFragmentDecrypted();
	EXPECT_TRUE(p_aamp->IsNewTune());
}

TEST_F(PrivAampTests,NotifyFirstFragmentDecryptedTest_1)
{
	EXPECT_TRUE(p_aamp->IsNewTune());
	TuneType tuneType = eTUNETYPE_NEW_NORMAL;
	p_aamp->TuneHelper(tuneType, true);
	p_aamp->NotifyFirstFragmentDecrypted();

	EXPECT_TRUE(p_aamp->IsNewTune());
}

TEST_F(PrivAampTests,IsLiveAdjustRequiredTest)
{
	EXPECT_TRUE(p_aamp->IsLiveAdjustRequired());
}

TEST_F(PrivAampTests,IsLiveAdjustRequiredTest_1)
{
	p_aamp->SetContentType("EAS");
	EXPECT_FALSE(p_aamp->IsLiveAdjustRequired());
}


TEST_F(PrivAampTests,SendHTTPHeaderResponseTest)
{
	p_aamp->SendHTTPHeaderResponse();
}

TEST_F(PrivAampTests,SendSupportedSpeedsChangedEventTest)
{
	p_aamp->SendSupportedSpeedsChangedEvent(TRUE);
	p_aamp->SendSupportedSpeedsChangedEvent(FALSE);
}

/**
 * @brief Rates that are not trick play are never rejected, even without trickplay support.
 *
 * Oracle: normal play, pause and slow motion are not trick play, and progressive content changes rate
 * in the pipeline, so none of them is rejected and no speed is reported.
 */
TEST_F(PrivAampTests, RejectUnsupportedTrickplayRate_NotTrickPlay_NotRejected)
{
	p_aamp->mIsIframeTrackPresent = false;
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_SPEED_CHANGED), _)).Times(0);

	EXPECT_FALSE(p_aamp->RejectUnsupportedTrickplayRate(AAMP_NORMAL_PLAY_RATE));
	EXPECT_FALSE(p_aamp->RejectUnsupportedTrickplayRate(AAMP_RATE_PAUSE));
	EXPECT_FALSE(p_aamp->RejectUnsupportedTrickplayRate(AAMP_SLOWMOTION_RATE));

	p_aamp->mMediaFormat = eMEDIAFORMAT_PROGRESSIVE;
	EXPECT_FALSE(p_aamp->RejectUnsupportedTrickplayRate(4.0f));
}

/**
 * @brief A trick rate is accepted when the stream abstraction reports trickplay support.
 */
TEST_F(PrivAampTests, RejectUnsupportedTrickplayRate_TrickplaySupported_NotRejected)
{
	p_aamp->mIsIframeTrackPresent = true;
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_SPEED_CHANGED), _)).Times(0);

	EXPECT_FALSE(p_aamp->RejectUnsupportedTrickplayRate(4.0f));
	EXPECT_FALSE(p_aamp->RejectUnsupportedTrickplayRate(-16.0f));
}

/**
 * @brief An unsupported trick rate is rejected and the unchanged speed is reported without a state change.
 *
 * Oracle: the application is told the speed the player is still at (the current rate while playing,
 * 0 while paused), and the player state is not changed, since the requested rate was not applied.
 */
TEST_F(PrivAampTests, RejectUnsupportedTrickplayRate_Unsupported_ReportsUnchangedSpeedWithoutStateChange)
{
	p_aamp->mIsIframeTrackPresent = false;
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	p_aamp->rate = AAMP_NORMAL_PLAY_RATE;
	const AAMPPlayerState stateBefore = p_aamp->GetState();

	p_aamp->mSinkPaused = false;
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(AAMP_NORMAL_PLAY_RATE), _)).Times(1);
	EXPECT_TRUE(p_aamp->RejectUnsupportedTrickplayRate(4.0f));

	p_aamp->mSinkPaused = true;
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(SpeedChanged(AAMP_RATE_PAUSE), _)).Times(1);
	EXPECT_TRUE(p_aamp->RejectUnsupportedTrickplayRate(4.0f));

	EXPECT_EQ(p_aamp->GetState(), stateBefore);
	EXPECT_FLOAT_EQ(p_aamp->rate, AAMP_NORMAL_PLAY_RATE);
}

TEST_F(PrivAampTests,SendBlockedEventTest)
{
	p_aamp->SendBlockedEvent("SAMPLE","streamCheck");
}

TEST_F(PrivAampTests,SendWatermarkSessionUpdateEventTest)
{
	const std::string sessionHandle = "4d1cb20e-48f0-4b81-9dd9-7d82ab9ba12f";
	WatermarkSessionUpdateEventPtr sentEvent;
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_WATERMARK_SESSION_UPDATE), AAMP_EVENT_ASYNC_MODE))
		.WillOnce([&sentEvent](const AAMPEventPtr &event, AAMPEventMode) {
			sentEvent = std::dynamic_pointer_cast<WatermarkSessionUpdateEvent>(event);
		});

	p_aamp->SendWatermarkSessionUpdateEvent(sessionHandle, 200, "SystemString");

	ASSERT_NE(sentEvent, nullptr);
	EXPECT_EQ(sentEvent->getSessionHandle(), sessionHandle);
	EXPECT_EQ(sentEvent->getStatus(), 200u);
	EXPECT_EQ(sentEvent->getSystem(), "SystemString");
}

TEST_F(PrivAampTests,IsTuneCompletedTest)
{
	EXPECT_FALSE(p_aamp->IsTuneCompleted());
}

TEST_F(PrivAampTests,GetPreferredDRMTest)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_PreferredDRM))
		.WillOnce(Return(eDRM_WideVine));
	ASSERT_EQ(p_aamp->GetPreferredDRM(), eDRM_WideVine);
}

TEST_F(PrivAampTests,FoundEventBreakTest)
{
	EventBreakInfo info;
	info.payload="payload";
	info.name="sampleTest";
	info.duration=250;
	info.presentationTime=12345;
	p_aamp->FoundEventBreak("adBraeakId",25,info);
	EXPECT_FALSE(p_aamp->mFogTSBEnabled);
}

// FoundEventBreak with CDAI enabled and isDAIEvent=true must call SetAlternateContents to register the ad break.
TEST_F(PrivAampTests, FoundEventBreak_CdaiEnabled_IsDAIEvent_CallsSetAlternateContents)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableClientDai))
		.WillRepeatedly(Return(true));

	CDAIObjectMPD *cdaiObj = new CDAIObjectMPD(p_aamp);
	p_aamp->mCdaiObject = cdaiObj;

	EventBreakInfo info;
	info.payload = "payload";
	info.name = "sampleTest";
	info.duration = 15000;
	info.presentationTime = 0;
	info.isDAIEvent = true;

	EXPECT_CALL(*g_MockPrivateCDAIObjectMPD, SetAlternateContents(_, _, _)).Times(1);
	p_aamp->FoundEventBreak("Period-1", 0, info);

	// mCdaiObject ownership transferred to p_aamp; cleaned up in destructor.
}
 
// FoundEventBreak with CDAI enabled but isDAIEvent=false must not register an ad break — SetAlternateContents not called.
TEST_F(PrivAampTests, FoundEventBreak_CdaiEnabled_NotDAIEvent_NoSetAlternateContents)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableClientDai))
		.WillRepeatedly(Return(true));

	CDAIObjectMPD *cdaiObj = new CDAIObjectMPD(p_aamp);
	p_aamp->mCdaiObject = cdaiObj;

	EventBreakInfo info;
	info.payload = "payload";
	info.name = "sampleTest";
	info.duration = 15000;
	info.presentationTime = 0;
	info.isDAIEvent = false;

	EXPECT_CALL(*g_MockPrivateCDAIObjectMPD, SetAlternateContents(_, _, _)).Times(0);
	p_aamp->FoundEventBreak("Period-1", 0, info);

	// mCdaiObject ownership transferred to p_aamp; cleaned up in destructor.
}
 
// FoundEventBreak with CDAI disabled must take no action — SetAlternateContents must not be called.
TEST_F(PrivAampTests, FoundEventBreak_CdaiDisabled_NoSetAlternateContents)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableClientDai))
		.WillRepeatedly(Return(false));
	EventBreakInfo info;
	info.payload = "payload";
	info.name = "sampleTest";
	info.duration = 15000;
	info.presentationTime = 0;
	info.isDAIEvent = true;

	EXPECT_CALL(*g_MockPrivateCDAIObjectMPD, SetAlternateContents(_, _, _)).Times(0);
	p_aamp->FoundEventBreak("Period-1", 0, info);
}

TEST_F(PrivAampTests,SetAlternateContentsTest)
{
	EXPECT_CALL(*g_MockPrivateCDAIObjectMPD, SetAlternateContents(_, _, _)).Times(0);
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AdResolved(false, "adstringId", "1051-2", "A configuration issue prevents player from handling ads"), _));
	p_aamp->SetAlternateContents("adBraeakId","adstringId","http://sampleurl.com");
}

// Before tune (no CDAI object yet), cancelling a VOD break must drop both its queued
// registration and its queued alternate content, so the replay at tune neither registers
// nor resolves it.  The other break is left queued for replay.
TEST_F(PrivAampTests, CancelVodAdBreak_PreTune_RemovesQueuedBreakAndAlternateContent)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableClientDai))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(_, _)).Times(0);
	ASSERT_EQ(p_aamp->mCdaiObject, nullptr);

	p_aamp->RegisterVodAdBreak("brkA", 30.0, 15.0, "midroll");
	p_aamp->RegisterVodAdBreak("brkB", 30.0, 20.0, "midroll");
	p_aamp->SetAlternateContents("brkA", "brkA:ad", "http://ads.example.com/a.mpd");
	p_aamp->SetAlternateContents("brkB", "brkB:ad", "http://ads.example.com/b.mpd");

	p_aamp->CancelVodAdBreak("brkA");

	ASSERT_EQ(p_aamp->mPendingVodAdBreaks.size(), 1u);
	EXPECT_EQ(p_aamp->mPendingVodAdBreaks[0].breakId, "brkB");
	ASSERT_EQ(p_aamp->mPendingAlternateContents.size(), 1u);
	EXPECT_EQ(p_aamp->mPendingAlternateContents[0].adBreakId, "brkB");
	EXPECT_EQ(p_aamp->mPendingAlternateContents[0].adId, "brkB:ad");
	EXPECT_EQ(p_aamp->mPendingAlternateContents[0].url, "http://ads.example.com/b.mpd");
}

// Alternate content queued before the break is registered (PPJS calls setAlternateContent
// first) is also dropped when the break is cancelled before tune.
TEST_F(PrivAampTests, CancelVodAdBreak_PreTune_AlternateContentQueuedBeforeRegistration)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableClientDai))
		.WillRepeatedly(Return(true));

	p_aamp->SetAlternateContents("brkA", "brkA:ad", "http://ads.example.com/a.mpd");
	p_aamp->RegisterVodAdBreak("brkA", 0.0, 15.0, "preroll");

	p_aamp->CancelVodAdBreak("brkA");

	EXPECT_TRUE(p_aamp->mPendingVodAdBreaks.empty());
	EXPECT_TRUE(p_aamp->mPendingAlternateContents.empty());
}

// Cancelling an unknown break before tune leaves both pending queues untouched.
TEST_F(PrivAampTests, CancelVodAdBreak_PreTune_UnknownBreak_QueuesUntouched)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableClientDai))
		.WillRepeatedly(Return(true));

	p_aamp->RegisterVodAdBreak("brkA", 30.0, 15.0, "midroll");
	p_aamp->SetAlternateContents("brkA", "brkA:ad", "http://ads.example.com/a.mpd");

	p_aamp->CancelVodAdBreak("brkUnknown");

	ASSERT_EQ(p_aamp->mPendingVodAdBreaks.size(), 1u);
	EXPECT_EQ(p_aamp->mPendingVodAdBreaks[0].breakId, "brkA");
	ASSERT_EQ(p_aamp->mPendingAlternateContents.size(), 1u);
	EXPECT_EQ(p_aamp->mPendingAlternateContents[0].adBreakId, "brkA");
}


TEST_F(PrivAampTests,SendAdResolvedEventTest_1)
{
	p_aamp->SendAdResolvedEvent("adBreakId", true, 10, 123445, eCDAI_ERROR_NONE);
	EXPECT_TRUE(p_aamp->mDownloadsEnabled);
}

TEST_F(PrivAampTests,SendAdReservationEventTest)
{
	uint64_t absolutePositionMs = 123456789;
	p_aamp->SendAdReservationEvent(AAMP_EVENT_AD_RESERVATION_START, "adbreakId", 123445, absolutePositionMs, true);
	p_aamp->SendAdReservationEvent(AAMP_EVENT_AD_RESERVATION_START, "adbreakId", 123445, absolutePositionMs, false);
	p_aamp->SendAdReservationEvent(AAMP_EVENT_AD_RESERVATION_END, "adbreakId", 123445, absolutePositionMs, true);
	EXPECT_EQ(p_aamp->mAdEventsQ.size(),0);
}

TEST_F(PrivAampTests,SendAdPlacementEventTest)
{
	uint32_t position = 234;
	uint64_t absolutePositionMs = 123456789;
	uint32_t adOffset = 5678;
	uint32_t adDuration = 0;
	long error_code = 0;

	p_aamp->SendAdPlacementEvent(AAMP_EVENT_AD_PLACEMENT_START,"adStringid", position, absolutePositionMs, adOffset, adDuration, true, error_code);
	p_aamp->SendAdPlacementEvent(AAMP_EVENT_AD_PLACEMENT_START,"adStringid", position, absolutePositionMs, adOffset, adDuration, false, error_code);
	p_aamp->SendAdPlacementEvent(AAMP_EVENT_AD_PLACEMENT_ERROR,"adStringid", position,  absolutePositionMs, adOffset, adDuration, true, error_code);
	EXPECT_EQ(p_aamp->mAdEventsQ.size(),0);
}

TEST_F(PrivAampTests,getStreamTypeStringTest)
{
	std::string str = p_aamp->getStreamTypeString();
	EXPECT_STRNE("samplestring",str.c_str());
}

TEST_F(PrivAampTests,mediaType2BucketTest)
{
	EXPECT_EQ(7,p_aamp->mediaType2Bucket(eMEDIATYPE_VIDEO));
}

TEST_F(PrivAampTests,mediaType2BucketTest_1)
{
	EXPECT_EQ(7,p_aamp->mediaType2Bucket(eMEDIATYPE_VIDEO));
	EXPECT_EQ(8,p_aamp->mediaType2Bucket(eMEDIATYPE_AUDIO));
	EXPECT_EQ(5,p_aamp->mediaType2Bucket(eMEDIATYPE_LICENCE));
	EXPECT_EQ(6,p_aamp->mediaType2Bucket(eMEDIATYPE_IFRAME));

	EXPECT_EQ(20,p_aamp->mediaType2Bucket((AampMediaType)20));
}

TEST_F(PrivAampTests,SetTunedManifestUrlTest)
{
	p_aamp->SetTunedManifestUrl(TRUE);
	p_aamp->SetTunedManifestUrl(FALSE);

	std::string str = p_aamp->GetTunedManifestUrl();
	EXPECT_TRUE(str.find("_fog"));
}

TEST_F(PrivAampTests,GetNetworkProxyTest)
{
	std::string str = p_aamp->GetNetworkProxy();

	str = p_aamp->GetLicenseReqProxy();
}

TEST_F(PrivAampTests,SignalTrickModeDiscontinuityTest)
{
	p_aamp->SignalTrickModeDiscontinuity();
}

TEST_F(PrivAampTests,IsMuxedStreamTest)
{
	EXPECT_FALSE(p_aamp->IsMuxedStream());
}

TEST_F(PrivAampTests,StopTrackInjectionTest)
{
	p_aamp->StopTrackInjection(eMEDIATYPE_VIDEO);
	p_aamp->StopTrackInjection(eMEDIATYPE_AUDIO);
}

TEST_F(PrivAampTests,StopTrackInjectionTest_DiscardFalse_DoesNotUnblockInjector)
{
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, UnblockTrackInjection(_)).Times(0);
	p_aamp->StopTrackInjection(eMEDIATYPE_VIDEO);
}

TEST_F(PrivAampTests,StopTrackInjectionTest_DiscardTrue_UnblocksInjectorEachCall)
{
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	// UnblockTrackInjection() is idempotent, so a repeated discard call must still unblock,
	// regardless of whether the track was already marked blocked.
	EXPECT_CALL(*g_mockAampGstPlayer, UnblockTrackInjection(eMEDIATYPE_VIDEO)).Times(2);
	p_aamp->StopTrackInjection(eMEDIATYPE_VIDEO, true);
	p_aamp->StopTrackInjection(eMEDIATYPE_VIDEO, true);
}

// Regression test: e.g. StreamAbstractionAAMP_MPD::RefreshTrack() blocks a track with
// discard=false (no unblock) during a seamless track switch; if Stop()/StopInjection()
// later calls StopTrackInjection(type, true) for that still-blocked track, the sink
// must still be unblocked so StopInjectLoop()'s thread join cannot hang.
TEST_F(PrivAampTests,StopTrackInjectionTest_DiscardTrueAfterNonDiscard_StillUnblocksInjector)
{
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, UnblockTrackInjection(eMEDIATYPE_VIDEO)).Times(1);
	p_aamp->StopTrackInjection(eMEDIATYPE_VIDEO, false);
	p_aamp->StopTrackInjection(eMEDIATYPE_VIDEO, true);
}

TEST_F(PrivAampTests,ResumeTrackInjectionTest)
{
	p_aamp->ResumeTrackInjection(eMEDIATYPE_VIDEO);
	p_aamp->ResumeTrackInjection(eMEDIATYPE_AUDIO);
}

TEST_F(PrivAampTests,NotifyFirstVideoPTSTest)
{
	p_aamp->NotifyFirstVideoPTS(1234567,345667);
	p_aamp->NotifyFirstVideoPTS(123456723545365,3456678964374);

	p_aamp->NotifyVideoBasePTS(1234567,34566789);
	p_aamp->NotifyVideoBasePTS(123456723545365,3456678964);
}

TEST_F(PrivAampTests,SendVTTCueDataAsEventTest)
{
	p_aamp->SendVTTCueDataAsEvent(NULL);
}

TEST_F(PrivAampTests,IsSubtitleEnabledTest)
{
	EXPECT_FALSE(p_aamp->IsSubtitleEnabled());
}

TEST_F(PrivAampTests,WebVTTCueListenersRegisteredTest)
{
	EXPECT_FALSE(p_aamp->WebVTTCueListenersRegistered());
}

TEST_F(PrivAampTests,SendId3MetadataEventTest)
{
  uint mData[4] = {1,2,3,4};
  aamp::id3_metadata::CallbackData id3Metadata((const uint8_t*) &mData, (uint32_t) 4,
						 (const char*) "schemeIdURI", (const char*) "id3Value", (uint64_t) 12334566,
						 (uint32_t) 5555, (uint32_t) 1234, (uint32_t) 2, (uint64_t) 98765);
  p_aamp->SendId3MetadataEvent(&id3Metadata);
}

TEST_F(PrivAampTests,FlushStreamSinkTest)
{
	const double POSITION = 10.0;
	const double MID_SEEK = 5.0;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();

	//Test with MidFragmentSeek enabled
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillOnce(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_MidFragmentSeek)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetMidSeekPosOffset()).WillOnce(Return(MID_SEEK));
	EXPECT_CALL(*g_mockAampGstPlayer, SeekStreamSink(POSITION+MID_SEEK,2.0)).Times(1);
	p_aamp->FlushStreamSink(POSITION,2.0);

	//Test with MidFragmentSeek disabled
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillOnce(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_MidFragmentSeek)).WillOnce(Return(false));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetMidSeekPosOffset()).Times(0);
	EXPECT_CALL(*g_mockAampGstPlayer, SeekStreamSink(POSITION,2.0)).Times(1); //Here is different from above
	p_aamp->FlushStreamSink(POSITION,2.0);

}

TEST_F(PrivAampTests,PreCachePlaylistDownloadTaskTest)
{
	p_aamp->PreCachePlaylistDownloadTask();
}

/**
 * @brief Release a PreCachePlaylistDownloadTask() blocked on waitforplaystart so that a
 *        failing test does not hang when its std::future is destroyed.
 */
static void ReleasePreCacheTask(PrivateInstanceAAMP *aamp)
{
	{
		std::lock_guard<std::mutex> guard(aamp->mMutexPlaystart);
		aamp->mPlayStartSignalled = true;
	}
	aamp->waitforplaystart.notify_all();
}

static PreCacheUrlList MakePreCacheList()
{
	PreCacheUrlStruct entry;
	entry.url = "http://host/precache/video.m3u8";
	entry.type = eMEDIATYPE_PLAYLIST_VIDEO;
	return PreCacheUrlList{entry};
}

/**
 * @brief Play start signalled before the pre-cache thread reaches its wait.
 *
 * The first-frame notification runs on a different thread from the pre-cache thread and
 * can happen first. The pre-cache thread must still observe it and continue.
 * State is set to IDLE after play start so the task returns without downloading.
 */
TEST_F(PrivAampTests, PreCachePlaylistDownloadTask_PlayStartBeforeWait_DoesNotBlock)
{
	PreCacheUrlList list = MakePreCacheList();
	p_aamp->SetPreCacheDownloadList(list);

	// Play start happens before the pre-cache thread runs
	p_aamp->NotifyFirstFrameReceived(0);
	p_aamp->SetState(eSTATE_IDLE, false);

	auto task = std::async(std::launch::async, [this]() { p_aamp->PreCachePlaylistDownloadTask(); });
	std::future_status status = task.wait_for(std::chrono::seconds(2));
	if (status != std::future_status::ready)
	{
		ReleasePreCacheTask(p_aamp);
	}
	task.wait();

	EXPECT_EQ(status, std::future_status::ready)
		<< "PreCachePlaylistDownloadTask() missed a play start signalled before it waited";
}

/**
 * @brief Pre-cache must not start until play start has been signalled for this tune.
 */
TEST_F(PrivAampTests, PreCachePlaylistDownloadTask_NoPlayStart_WaitsUntilSignalled)
{
	PreCacheUrlList list = MakePreCacheList();
	p_aamp->SetPreCacheDownloadList(list);
	p_aamp->SetState(eSTATE_IDLE, false);

	auto task = std::async(std::launch::async, [this]() { p_aamp->PreCachePlaylistDownloadTask(); });
	std::future_status beforeSignal = task.wait_for(std::chrono::milliseconds(20));

	ReleasePreCacheTask(p_aamp);
	std::future_status afterSignal = task.wait_for(std::chrono::seconds(2));
	task.wait();

	EXPECT_EQ(beforeSignal, std::future_status::timeout);
	EXPECT_EQ(afterSignal, std::future_status::ready);
}

/**
 * @brief SetPreCacheDownloadList() starts a new tune's pre-cache: a play start from a
 *        previous tune must not release the new pre-cache thread.
 */
TEST_F(PrivAampTests, SetPreCacheDownloadList_PreviousTunePlayStart_DoesNotReleaseTask)
{
	// Play start of the previous tune
	p_aamp->NotifyFirstFrameReceived(0);

	PreCacheUrlList list = MakePreCacheList();
	p_aamp->SetPreCacheDownloadList(list);
	p_aamp->SetState(eSTATE_IDLE, false);

	auto task = std::async(std::launch::async, [this]() { p_aamp->PreCachePlaylistDownloadTask(); });
	std::future_status beforeSignal = task.wait_for(std::chrono::milliseconds(20));

	ReleasePreCacheTask(p_aamp);
	std::future_status afterSignal = task.wait_for(std::chrono::seconds(2));
	task.wait();

	EXPECT_EQ(beforeSignal, std::future_status::timeout)
		<< "Play start from the previous tune released the new pre-cache task";
	EXPECT_EQ(afterSignal, std::future_status::ready);
}

/**
 * @brief Stop() must release a pre-cache thread still waiting for play start.
 *
 * Stop() signals mPlayStartSignalled and then joins mPreCachePlaylistThreadId. Without the
 * signal the worker stays blocked on the predicate and the join never returns.
 * Stop() runs on a helper thread so a regression fails on the deadline rather than hanging.
 */
TEST_F(PrivAampTests, Stop_PreCacheThreadWaitingForPlayStart_JoinsWithinDeadline)
{
	PreCacheUrlList list = MakePreCacheList();
	p_aamp->SetPreCacheDownloadList(list);
	p_aamp->mPreCachePlaylistThreadId =
		std::thread(&PrivateInstanceAAMP::PreCachePlaylistDownloadTask, p_aamp);

	auto stopTask = std::async(std::launch::async, [this]() { p_aamp->Stop(false); });
	std::future_status status = stopTask.wait_for(std::chrono::seconds(2));
	if (status != std::future_status::ready)
	{
		// Timeout cleanup only, so a regression fails instead of hanging CI
		ReleasePreCacheTask(p_aamp);
	}
	stopTask.wait();

	EXPECT_EQ(status, std::future_status::ready)
		<< "Stop() did not release and join the pre-cache thread";
	EXPECT_FALSE(p_aamp->mPreCachePlaylistThreadId.joinable());
}

TEST_F(PrivAampTests,GetPreferredTextPropertiesTest)
{
	std::vector<BitsPerSecond> bitrateList;
	p_aamp->SetVideoTracks(bitrateList);

	std::string str = p_aamp->GetAvailableVideoTracks();
}

TEST_F(PrivAampTests,GetAvailableTracksTest)
{
	std::string str1 = p_aamp->GetAvailableAudioTracks(true);
	std::string  str2 = p_aamp->GetAvailableTextTracks();

	str1 = p_aamp->GetAvailableAudioTracks(false);
}

TEST_F(PrivAampTests,SetPreferredTextLanguages)
{
	p_aamp->SetPreferredTextLanguages( "{\"sub-type\":\"CLOSED-CAPTIONS\",\"language\":\"en\",\"rendition\":\"urn:scte:dash:cc:cea-708:2015\",\"instreamId\":\"2\",\"availability\":true}" );
}

TEST_F(PrivAampTests,SetPreferredTextLanguages1)
{
	p_aamp->SetPreferredTextLanguages( "{\"sub-type\":\"CLOSED-CAPTIONS\",\"language\":\"en\",\"rendition\":\"urn:scte:dash:cc:cea-708:2015\",\"instreamId\":\"1\",\"type\":\"captions\",\"availability\":true}" );
}

TEST_F(PrivAampTests,GetVideoRectangleTest)
{
	std::string str = p_aamp->GetVideoRectangle();
}

TEST_F(PrivAampTests,SetAppNameTest)
{
	p_aamp->SetAppName("sampleAppName");
	std::string str = p_aamp->GetAppName();
	EXPECT_STREQ("sampleAppName",str.c_str());
}

TEST_F(PrivAampTests,individualizationTest)
{
	p_aamp->Individualization("sampleAppName");
}

TEST_F(PrivAampTests,GetInitialBufferDurationTest)
{
	int val = p_aamp->GetInitialBufferDuration();
	EXPECT_NE(12,val);
}

TEST_F(PrivAampTests,IsFirstVideoFrameDisplayedRequiredTest)
{
	EXPECT_FALSE(p_aamp->IsFirstVideoFrameDisplayedRequired());
}

TEST_F(PrivAampTests,NotifyFirstVideoFrameDisplayedTest)
{
	p_aamp->NotifyFirstVideoFrameDisplayed();
}

TEST_F(PrivAampTests,SetStateBufferingIfRequiredTest)
{
	EXPECT_FALSE(p_aamp->SetStateBufferingIfRequired());
}

/*
 * Resume must not enter BUFFERING (which would wait for a download that may
 * never come) and the requirement must be cleared.
 */
TEST_F(PrivAampTests,SetStateBufferingIfRequired_TargetAlreadyMet_DoesNotBuffer)
{
	g_mockMediaTrack = std::make_shared<NiceMock<MockMediaTrack>>();
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(g_mockMediaTrack.get()));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_InitialBuffer))
		.WillRepeatedly(Return(6));
	EXPECT_CALL(*g_mockMediaTrack, CompleteInitialCachingIfTargetMet(6))
		.WillOnce(Return(true));

	p_aamp->SetState(eSTATE_PAUSED, true);
	p_aamp->SetFragmentCachingRequiredForTest(true);
	ASSERT_TRUE(p_aamp->IsFragmentCachingRequired());

	EXPECT_FALSE(p_aamp->SetStateBufferingIfRequired());
	EXPECT_NE(eSTATE_BUFFERING, p_aamp->GetState());
	EXPECT_FALSE(p_aamp->IsFragmentCachingRequired());

	p_aamp->mpStreamAbstractionAAMP = nullptr;
	g_mockMediaTrack.reset();
}

TEST_F(PrivAampTests,SetStateBufferingIfRequired_TargetNotMet_Buffers)
{
	g_mockMediaTrack = std::make_shared<NiceMock<MockMediaTrack>>();
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(g_mockMediaTrack.get()));
	EXPECT_CALL(*g_mockMediaTrack, CompleteInitialCachingIfTargetMet(_))
		.WillOnce(Return(false));

	p_aamp->SetState(eSTATE_PAUSED, true);
	p_aamp->SetFragmentCachingRequiredForTest(true);

	EXPECT_TRUE(p_aamp->SetStateBufferingIfRequired());
	EXPECT_EQ(eSTATE_BUFFERING, p_aamp->GetState());
	EXPECT_TRUE(p_aamp->IsFragmentCachingRequired());

	p_aamp->mpStreamAbstractionAAMP = nullptr;
	g_mockMediaTrack.reset();
}

TEST_F(PrivAampTests,SetStateBufferingIfRequired_NoVideoTrack_Buffers)
{
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(nullptr));

	p_aamp->SetState(eSTATE_PAUSED, true);
	p_aamp->SetFragmentCachingRequiredForTest(true);

	EXPECT_TRUE(p_aamp->SetStateBufferingIfRequired());
	EXPECT_EQ(eSTATE_BUFFERING, p_aamp->GetState());

	p_aamp->mpStreamAbstractionAAMP = nullptr;
}

TEST_F(PrivAampTests,SetStateBufferingIfRequired_NoStreamAbstraction_Buffers)
{
	p_aamp->mpStreamAbstractionAAMP = nullptr;
	p_aamp->SetState(eSTATE_PAUSED, true);
	p_aamp->SetFragmentCachingRequiredForTest(true);

	EXPECT_TRUE(p_aamp->SetStateBufferingIfRequired());
	EXPECT_EQ(eSTATE_BUFFERING, p_aamp->GetState());
}

TEST_F(PrivAampTests,TrackDownloadsAreEnabledTest)
{
	EXPECT_FALSE(p_aamp->TrackDownloadsAreEnabled(eMEDIATYPE_INIT_VIDEO));
	EXPECT_FALSE(p_aamp->TrackDownloadsAreEnabled(eMEDIATYPE_LICENCE));
	EXPECT_FALSE(p_aamp->TrackDownloadsAreEnabled(eMEDIATYPE_DEFAULT));

	EXPECT_TRUE(p_aamp->TrackDownloadsAreEnabled(eMEDIATYPE_VIDEO));
}


TEST_F(PrivAampTests,StopBufferingTest)
{
	p_aamp->StopBuffering(true);
	p_aamp->StopBuffering(false);
}


TEST_F(PrivAampTests,GetLicenseServerUrlForDrmTest)
{
	std::string str = p_aamp->GetLicenseServerUrlForDrm(eDRM_PlayReady);
	EXPECT_STRNE("sample",str.c_str());
}

TEST_F(PrivAampTests,GetAudioTrackTest)
{
	int val = p_aamp->GetAudioTrack();
	EXPECT_EQ(-1,val);
}

TEST_F(PrivAampTests,GetAudioTrackInfoTest)
{
	std::string str = p_aamp->GetAudioTrackInfo();
	EXPECT_STRNE("sample",str.c_str());
}

TEST_F(PrivAampTests,GetTextTrackInfoTest)
{
	std::string str = p_aamp->GetTextTrackInfo();
	EXPECT_STRNE("sample",str.c_str());
}

TEST_F(PrivAampTests,RefreshSubtitlesTest)
{
	p_aamp->RefreshSubtitles();
}

TEST_F(PrivAampTests,SetTextTrackTest)
{
	p_aamp->SetTextTrack(-1,NULL);
	int val = p_aamp->GetTextTrack();
	EXPECT_EQ(-1,val);

	p_aamp->SetTextTrack(1,NULL);
	val = p_aamp->GetTextTrack();
	EXPECT_EQ(-1,val);
}

TEST_F(PrivAampTests,SetTextTrackTest_1)
{
	p_aamp->SetTextTrack(-1,NULL);
	int val = p_aamp->GetTextTrack();
	EXPECT_EQ(-1,val);

	p_aamp->SetTextTrack(0,NULL);
	val = p_aamp->GetTextTrack();
	EXPECT_EQ(-1,val);
}

// Verify that selecting a CC track via SetTextTrack:
//   - stores the track in mPreferredTextTrack (arming the SelectSubtitleTrack guard), and
//   - enables PlayerCCManager via SetCCStatusInternal before calling SetTrack.
TEST_F(PrivAampTests, SetTextTrack_CCTrack_ArmsGuardAndEnablesCCManager)
{
	TextTrackInfo ccTrack;
	ccTrack.index      = "0-0";
	ccTrack.language   = "eng";
	ccTrack.isCC       = true;
	ccTrack.instreamId = "CC1";

	std::vector<TextTrackInfo> tracks = { ccTrack };

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mIsInbandCC = false;
	p_aamp->subtitles_muted = false; // app has already enabled CC display

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetAvailableTextTracks(false))
		.WillOnce(ReturnRef(tracks));
	// SetCCStatusInternal must enable PlayerCCManager before SetTrack is called
	// (mEnabled must be true when SetTrack runs). InSequence is scoped to these
	// two expectations only.
	{
		::testing::InSequence seq;
		EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).WillOnce(Return(0));
		EXPECT_CALL(*g_mockPlayerCCManager, SetTrack("CC1", _)).WillOnce(Return(0));
	}

	p_aamp->SetTextTrack(0, nullptr);

	EXPECT_TRUE(p_aamp->mIsInbandCC);
	EXPECT_TRUE(p_aamp->GetPreferredTextTrack().isCC);
	EXPECT_EQ(p_aamp->GetPreferredTextTrack().instreamId, "CC1");
}

TEST_F(PrivAampTests,SetCCStatusPreTune)
{
	// Test basic CC status functionality
	p_aamp->mIsInbandCC = true;

	// Initial state - CC should be disabled by default (subtitles_muted=true)
	EXPECT_FALSE(p_aamp->GetCCStatus());

	// Enable CC and check that status is stored,
	// but neither SetStatus() nor SetSubtitleMute() are called since we are not yet tuned
	EXPECT_CALL(*g_mockAampGstPlayer, SetSubtitleMute(_)).Times(0);
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(_)).Times(0);
	p_aamp->SetCCStatusSetByApp();
	p_aamp->SetCCStatus(true);
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Now call TuneHelper - subtitles_muted is false (from SetCCStatus(true) above)
	// SetCCStatusInternal sees mute_subtitles_applied=false, calls SetStatus(true)
	// RestoreCC(false) reflects the CC manager state was false before this tune
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).WillOnce(Return(0));
	EXPECT_CALL(*g_mockPlayerCCManager, RestoreCC(false)).Times(1);
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);

	// Disable CC and check that status is stored,
	// and SetStatus(false) is called since we are now tuned
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(false)).WillOnce(Return(0));
	p_aamp->SetCCStatus(false);
	EXPECT_FALSE(p_aamp->GetCCStatus()); // Preference is stored
}

TEST_F(PrivAampTests,SetCCStatusPreTuneOOB)
{
	ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_GstSubtecEnabled)).WillByDefault(Return(true));

	//Set OOB path before SetCCStatus() is called - order matters
	p_aamp->mIsInbandCC = false;

	// Initial state - CC should be disabled by default (subtitles_muted=true)
	EXPECT_FALSE(p_aamp->GetCCStatus());

	// Enable CCStatus and check that status is stored, 
	// but neither SetStatus() nor SetSubtitleMute() are called since we are not yet tuned
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(_)).Times(0);
	EXPECT_CALL(*g_mockAampGstPlayer, SetSubtitleMute(_)).Times(0);
	p_aamp->SetCCStatusSetByApp();
	p_aamp->SetCCStatus(true);
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Clear pre-tune expectations before entering tune phase
	::testing::Mock::VerifyAndClearExpectations(g_mockPlayerCCManager.get());
	::testing::Mock::VerifyAndClearExpectations(g_mockAampGstPlayer.get());

	// During TuneHelper: OOB path calls SetSubtitleMute(false) since
	// subtitles_muted=false from the pre-tune SetCCStatus(true) call
	EXPECT_CALL(*g_mockAampGstPlayer, SetSubtitleMute(false)).Times(1);
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);

	// Clear tune phase expectations before post-tune phase
	::testing::Mock::VerifyAndClearExpectations(g_mockAampGstPlayer.get());

	// Post-tune: disabling CC calls SetSubtitleMute(true) since OOB path uses GstPlayer directly
	EXPECT_CALL(*g_mockAampGstPlayer, SetSubtitleMute(true)).Times(1);
	p_aamp->SetCCStatus(false);
	EXPECT_FALSE(p_aamp->GetCCStatus()); // Preference is stored
}

TEST_F(PrivAampTests,SetCCStatusPreTuneWithVideoMute01)
{
	// Test basic CC status functionality
	p_aamp->mIsInbandCC = true;

	// Initial state - CC should be disabled by default (subtitles_muted=true)
	EXPECT_FALSE(p_aamp->GetCCStatus());

	// Enable CC and check that status is stored, 
	// but neither SetStatus() nor SetSubtitleMute() are called since we are not yet tuned
	EXPECT_CALL(*g_mockAampGstPlayer, SetSubtitleMute(_)).Times(0);
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(_)).Times(0);
	p_aamp->SetCCStatusSetByApp();
	p_aamp->SetCCStatus(true);
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Set video mute - should not call SetStatus() since we are not yet tuned
	p_aamp->SetVideoMute(true);
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Clear pre-tune expectations before entering tune phase
	::testing::Mock::VerifyAndClearExpectations(g_mockPlayerCCManager.get());
	::testing::Mock::VerifyAndClearExpectations(g_mockAampGstPlayer.get());

	// During TuneHelper: video is muted so CC is forced off via SetStatus(false)
	// RestoreCC(false) is called because CC manager internal state was false before this tune
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(false)).WillOnce(Return(0));
	EXPECT_CALL(*g_mockPlayerCCManager, RestoreCC(false)).Times(1);
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);

	// After tune with video muted: app's CC preference is preserved (subtitles_muted not overwritten)
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Clear tune phase expectations before post-tune phase
	::testing::Mock::VerifyAndClearExpectations(g_mockPlayerCCManager.get());

	// Post-tune: unmuting video calls SetCCStatusInternal which calls SetStatus(true)
	// because stored CC preference was preserved during tune
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).WillOnce(Return(0));
	p_aamp->SetVideoMute(false);
	EXPECT_TRUE(p_aamp->GetCCStatus());
}

// Same as previous test but video mute is set before CC enable
TEST_F(PrivAampTests,SetCCStatusPreTuneWithVideoMute02)
{
	// Test basic CC status functionality
	p_aamp->mIsInbandCC = true;

	// Initial state - CC should be disabled by default (subtitles_muted=true)
	EXPECT_FALSE(p_aamp->GetCCStatus());

	// Set video mute - should not call SetStatus() since we are not yet tuned
	EXPECT_CALL(*g_mockAampGstPlayer, SetSubtitleMute(_)).Times(0);
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(_)).Times(0);
	p_aamp->SetVideoMute(true);
	EXPECT_FALSE(p_aamp->GetCCStatus());

	// Enable CC and check that status is stored, 
	p_aamp->SetCCStatusSetByApp();
	p_aamp->SetCCStatus(true);
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Clear pre-tune expectations before entering tune phase
	::testing::Mock::VerifyAndClearExpectations(g_mockPlayerCCManager.get());
	::testing::Mock::VerifyAndClearExpectations(g_mockAampGstPlayer.get());

	// During TuneHelper: video is muted so CC is forced off via SetStatus(false)
	// RestoreCC(false) is called because CC manager internal state was false before this tune
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(false)).WillOnce(Return(0));
	EXPECT_CALL(*g_mockPlayerCCManager, RestoreCC(false)).Times(1);
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);

	// After tune with video muted: app's CC preference is preserved (subtitles_muted not overwritten)
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Clear tune phase expectations before post-tune phase
	::testing::Mock::VerifyAndClearExpectations(g_mockPlayerCCManager.get());

	// Post-tune: unmuting video calls SetCCStatusInternal which calls SetStatus(true)
	// because stored CC preference was preserved during tune
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).WillOnce(Return(0));
	p_aamp->SetVideoMute(false);
	EXPECT_TRUE(p_aamp->GetCCStatus());
}

TEST_F(PrivAampTests,SetCCStatusPostTuneWithVideoMute)
{
	// Test basic CC status functionality
	p_aamp->mIsInbandCC = true;

	// Initial state - CC should be disabled by default (subtitles_muted=true)
	EXPECT_FALSE(p_aamp->GetCCStatus());

	// Set video mute - should not call SetStatus() since we are not yet tuned
	EXPECT_CALL(*g_mockAampGstPlayer, SetSubtitleMute(_)).Times(0);
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(_)).Times(0);
	p_aamp->SetVideoMute(true);
	EXPECT_FALSE(p_aamp->GetCCStatus());

	// Now call TuneHelper to create the StreamAbstraction object
	// SetStatus(false) should be called due to video being muted
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(false)).WillOnce(Return(0));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);
	EXPECT_FALSE(p_aamp->GetCCStatus());

	// Enable CC and check that status is stored, however SetStatus(false) is called since video is still muted
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(false)).WillOnce(Return(0));
	p_aamp->SetCCStatusSetByApp();
	p_aamp->SetCCStatus(true);
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Disable video mute - SetVideoMute will trigger SetCCStatusInternal
	// and SetStatus(true) is called since we are now tuned and stored CC status is true
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).WillOnce(Return(0));
	p_aamp->SetVideoMute(false);
	EXPECT_TRUE(p_aamp->GetCCStatus());
}

TEST_F(PrivAampTests,RestoreCCWhenCCWasEnabledBeforeTune)
{
	// Test that RestoreCC(true) is called when CC was enabled before tune
	p_aamp->mIsInbandCC = true;

	// Initial tune - SetStatus(false) is called in SetCCStatusInternal during TuneHelper
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(false)).WillOnce(Return(0));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);

	// Enable CC after tune - SetStatus(true) should be called
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).WillOnce(Return(0));
	p_aamp->SetCCStatusSetByApp();
	p_aamp->SetCCStatus(true);
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Now tune again (simulating a new content tune)
	// RestoreCC(true) should be called based on the tracked state
	// SetCCStatusInternal is called during tune setup which calls SetStatus(true)
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).WillOnce(Return(0));
	EXPECT_CALL(*g_mockPlayerCCManager, RestoreCC(true)).Times(1);
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);
}

TEST_F(PrivAampTests,RestoreCCWhenCCWasDisabledBeforeTune)
{
	// Test that RestoreCC(false) is called when CC was disabled before tune
	p_aamp->mIsInbandCC = true;

	// Initial state - CC is disabled by default
	EXPECT_FALSE(p_aamp->GetCCStatus());

	// Call TuneHelper - SetStatus(false) is called first, then RestoreCC(false) should be called since CC is disabled
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(false)).Times(1);
	EXPECT_CALL(*g_mockPlayerCCManager, RestoreCC(false)).Times(1);
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);
	
	EXPECT_FALSE(p_aamp->GetCCStatus());
}

TEST_F(PrivAampTests,RestoreCCPreservesStateAcrossMultipleTunes)
{
	// Test that CC state is preserved and RestoreCC is called on consecutive tunes
	p_aamp->mIsInbandCC = true;

	// Initial tune - SetStatus(false) is called
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(false)).WillOnce(Return(0));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);
	
	// Enable CC - SetStatus(true) should be called
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).WillOnce(Return(0));
	p_aamp->SetCCStatusSetByApp();
	p_aamp->SetCCStatus(true);
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Second tune - SetStatus(true) and RestoreCC(true) should be called
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).Times(1);
	EXPECT_CALL(*g_mockPlayerCCManager, RestoreCC(true)).Times(1);
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);
	
	// CC should still be enabled after second tune
	EXPECT_TRUE(p_aamp->GetCCStatus());

	// Third tune - SetStatus(true) and RestoreCC(true) should be called again
	EXPECT_CALL(*g_mockPlayerCCManager, SetStatus(true)).Times(1);
	EXPECT_CALL(*g_mockPlayerCCManager, RestoreCC(true)).Times(1);
	p_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL, false);
	
	// CC should still be enabled after third tune
	EXPECT_TRUE(p_aamp->GetCCStatus());
}

TEST_F(PrivAampTests,NotifyAudioTracksChangedTest)
{
	p_aamp->NotifyAudioTracksChanged();
	p_aamp->NotifyTextTracksChanged();
}

TEST_F(PrivAampTests,SetTextStyleTest)
{
	std::string text = p_aamp->GetTextStyle();
	EXPECT_EQ(text.length(),0);
	EXPECT_STRNE("sample",text.c_str());
}

TEST_F(PrivAampTests,IsActiveInstancePresentTest)
{
	EXPECT_TRUE(p_aamp->IsActiveInstancePresent());
}

TEST_F(PrivAampTests,SetTrackDiscontinuityIgnoredStatusTest)
{
	p_aamp->SetTrackDiscontinuityIgnoredStatus(eMEDIATYPE_VIDEO);
	EXPECT_TRUE(p_aamp->IsDiscontinuityIgnoredForOtherTrack(eMEDIATYPE_VIDEO));

	p_aamp->ResetTrackDiscontinuityIgnoredStatus();
}

TEST_F(PrivAampTests,IsDiscontinuityIgnoredForCurrentTrackTest)
{
	p_aamp->SetTrackDiscontinuityIgnoredStatus(eMEDIATYPE_VIDEO);
	EXPECT_TRUE(p_aamp->IsDiscontinuityIgnoredForCurrentTrack(eMEDIATYPE_VIDEO));

	p_aamp->ResetTrackDiscontinuityIgnoredStatusForTrack(eMEDIATYPE_VIDEO);
}

TEST_F(PrivAampTests,IsAudioOrVideoOnlyTest)
{
	EXPECT_FALSE(p_aamp->IsAudioOrVideoOnly(FORMAT_INVALID,FORMAT_INVALID));
	EXPECT_FALSE(p_aamp->IsAudioOrVideoOnly(FORMAT_VIDEO_ES_MPEG2,FORMAT_AUDIO_ES_AAC));

}

TEST_F(PrivAampTests,DisableContentRestrictionsTest)
{
	p_aamp->DisableContentRestrictions(10,45,true);
	p_aamp->DisableContentRestrictions();

	p_aamp->DisableContentRestrictions(10,45,false);
}

TEST_F(PrivAampTests,EnableContentRestrictionsTest)
{
	p_aamp->EnableContentRestrictions();
}

TEST_F(PrivAampTests,EnableContentRestrictionsTest_1)
{

	p_aamp->GetMediaFormatType("live:");
	p_aamp->EnableContentRestrictions();


	p_aamp->GetMediaFormatType("mpd");
	p_aamp->EnableContentRestrictions();

	p_aamp->GetMediaFormatType("m3u8");
	p_aamp->EnableContentRestrictions();
}

TEST_F(PrivAampTests,ScheduleAsyncTaskTest)
{
	IdleTask task;void *arg;
	p_aamp->ScheduleAsyncTask(task,arg,"taskName");
}

TEST_F(PrivAampTests,RemoveAsyncTaskTest)
{
	bool flag = p_aamp->RemoveAsyncTask(10);
	EXPECT_FALSE(flag);
}

TEST_F(PrivAampTests,ResetDiscontinuityInTracksTest)
{
	p_aamp->ResetDiscontinuityInTracks();
}

TEST_F(PrivAampTests,SetPreferredLanguagesTest)
{
	Accessibility *accessibilityItem;
	p_aamp->SetPreferredLanguages("LangList","PreferredRedention","preferredType","codeList","LabelList", accessibilityItem);
}

TEST_F(PrivAampTests,EnableMediaDownloadsTest)
{
	for (int i = 0; i <= 19; i++)
	{
		p_aamp->EnableMediaDownloads((AampMediaType)i);
	}
}

TEST_F(PrivAampTests,EnableAllMediaDownloadsTest)
{
	p_aamp->EnableAllMediaDownloads();
}

TEST_F(PrivAampTests,UpdateBufferBasedOnLiveOffsetTest)
{
	p_aamp->UpdateBufferBasedOnLiveOffset();
}

TEST_F(PrivAampTests,GetCustomHeadersTest)
{
	struct curl_slist* headers = p_aamp->GetCustomHeaders(eMEDIATYPE_MANIFEST);
	curl_slist_free_all(headers);
}

TEST_F(PrivAampTests,ProcessID3MetadataTest)
{
	std::vector<uint8_t> emptyBuffer;
	p_aamp->ProcessID3Metadata(emptyBuffer, eMEDIATYPE_VIDEO, 12431);
}

TEST_F(PrivAampTests,GetPauseOnFirstVideoFrameDispTest)
{
	EXPECT_FALSE(p_aamp->GetPauseOnFirstVideoFrameDisp());
}

TEST_F(PrivAampTests,SetLLDashServiceDataTest)
{
	AampLLDashServiceData *data;
 	data = p_aamp->GetLLDashServiceData();
}

TEST_F(PrivAampTests,SetVidTimeScaleTest)
{
 	uint32_t val = 12346;
 	p_aamp->SetVidTimeScale(val);
 	uint32_t val1 = p_aamp->GetVidTimeScale();
 	EXPECT_EQ(val,val1);
}

TEST_F(PrivAampTests,SetAudTimeScaleTest)
{
 	uint32_t val = 12346;
 	p_aamp->SetAudTimeScale(val);
 	uint32_t val1 = p_aamp->GetAudTimeScale();
 	EXPECT_EQ(val,val1);
}

TEST_F(PrivAampTests,GetLLDashSpeedCacheTest)
{
	// Test that GetLLDashSpeedCache returns a valid pointer and can be modified
	struct SpeedCache *pCache = p_aamp->GetLLDashSpeedCache();
	
	ASSERT_NE(pCache, nullptr);
	
	pCache->last_sample_time_val = 12345;
	pCache->speed_now = 5000000; // 5 Mbps
	pCache->totalDownloaded = 1024000;
	pCache->bStart = true;
	pCache->mChunkSpeedData.push_back(std::make_pair(1.5, 4000000));
	
	struct SpeedCache *pCache2 = p_aamp->GetLLDashSpeedCache();
	EXPECT_EQ(pCache2->last_sample_time_val, 12345);
	EXPECT_EQ(pCache2->speed_now, 5000000);
	EXPECT_EQ(pCache2->totalDownloaded, 1024000);
	EXPECT_TRUE(pCache2->bStart);
	EXPECT_EQ(pCache2->mChunkSpeedData.size(), 1);
	
	// Test resetting the cache 
	*pCache = SpeedCache();
	
	// Verify reset worked
	EXPECT_EQ(pCache->last_sample_time_val, 0);
	EXPECT_EQ(pCache->speed_now, 0);
	EXPECT_EQ(pCache->totalDownloaded, 0);
	EXPECT_FALSE(pCache->bStart);
	EXPECT_TRUE(pCache->mChunkSpeedData.empty());
}

TEST_F(PrivAampTests,SetLiveOffsetAppRequestTest)
{
	p_aamp->SetLiveOffsetAppRequest(true);
	EXPECT_TRUE(p_aamp->GetLiveOffsetAppRequest());
}

TEST_F(PrivAampTests,SetLowLatencyServiceConfiguredTest)
{
	p_aamp->SetLowLatencyServiceConfigured(true);
	EXPECT_TRUE(p_aamp->GetLowLatencyServiceConfigured());
}

TEST_F(PrivAampTests,SetLowLatencyServiceConfiguredTest_1)
{
	p_aamp->SetLowLatencyServiceConfigured(false);
	EXPECT_FALSE(p_aamp->GetLowLatencyServiceConfigured());
}

TEST_F(PrivAampTests,SetCurrentLatencyTest)
{
	p_aamp->SetCurrentLatencyMs(123456);
	long val = p_aamp->GetCurrentLatencyMs();
	EXPECT_EQ(val,123456);
}

/** @brief GetMediaStreamContext returns the collector's track for DASH. */
TEST_F(PrivAampTests,GetMediaStreamContext_Dash_ReturnsTrack)
{
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillOnce(Return(mVideoStreamContext));

	EXPECT_EQ(p_aamp->GetMediaStreamContext(eMEDIATYPE_VIDEO), mVideoStreamContext);
}

/** @brief GetMediaStreamContext returns null for a non-DASH format without querying the collector. */
TEST_F(PrivAampTests,GetMediaStreamContext_Hls_ReturnsNull)
{
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_HLS;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(_)).Times(0);

	EXPECT_EQ(p_aamp->GetMediaStreamContext(eMEDIATYPE_VIDEO), nullptr);
}

/** @brief GetMediaStreamContext returns null for a media type that has no track. */
TEST_F(PrivAampTests,GetMediaStreamContext_NonTrackType_ReturnsNull)
{
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(_)).Times(0);

	EXPECT_EQ(p_aamp->GetMediaStreamContext(eMEDIATYPE_MANIFEST), nullptr);
}

TEST_F(PrivAampTests,GetPeriodDurationTimeValueTest)
{
	double val = p_aamp->GetPeriodDurationTimeValue();
 	double val1 = p_aamp->GetPeriodStartTimeValue();
 	double val2 = p_aamp->GetPeriodScaledPtoStartTime();

 	std::string str = p_aamp->GetPlaybackStats();

	EXPECT_EQ(val,0);
	EXPECT_EQ(val1,0);
	EXPECT_EQ(val2,0);

	EXPECT_STRNE("sample",str.c_str());
}

TEST_F(PrivAampTests,LoadFogConfigTest)
{
	long val = p_aamp->LoadFogConfig();
	EXPECT_EQ(val,0);

	p_aamp->LoadAampAbrConfig();
}

TEST_F(PrivAampTests,GetLicenseCustomDataTest)
{
	std::string str = p_aamp->GetLicenseCustomData();
}

TEST_F(PrivAampTests,UpdateUseSinglePipelineTest1)
{
	p_aamp->UpdateUseSinglePipeline();
}
TEST_F(PrivAampTests,UpdateMaxDRMSessionsTest1)
{
	p_aamp->UpdateMaxDRMSessions();
}
TEST_F(PrivAampTests,UpdateMaxDRMSessionsTest2)
{
	p_aamp->SetState(eSTATE_SEEKING, true);
	p_aamp->UpdateMaxDRMSessions();
}
TEST_F(PrivAampTests,GetVideoPlaybackQualityTest)
{
	std::string str = p_aamp->GetVideoPlaybackQuality();
	EXPECT_STRNE("sample",str.c_str());
}

TEST_F(PrivAampTests,IsGstreamerSubsEnabledTest)
{
	EXPECT_FALSE(p_aamp->IsGstreamerSubsEnabled());
}

TEST_F(PrivAampTests,GetLastDownloadedManifestTest)
{
	std::string manifest;
	p_aamp->GetLastDownloadedManifest(manifest);
}
TEST_F(PrivAampTests,ID3MetadataHandlerTest)
{
	AampMediaType mediaType = eMEDIATYPE_AUDIO;
	const uint8_t* ptr = reinterpret_cast<const uint8_t*>("ID3 Metadata");
	size_t pkt_len = strlen(reinterpret_cast<const char*>(ptr));
	SegmentInfo_t info(100.0,90.0,5.0);

	const char * scheme_uri = "";
	p_aamp->ID3MetadataHandler(mediaType,ptr, pkt_len, info, scheme_uri);
}
TEST_F(PrivAampTests,ReportID3MetadataTest)
{
	AampMediaType mediaType = eMEDIATYPE_AUDIO;
	const uint8_t* ptr = reinterpret_cast<const uint8_t*>("ID3 Metadata");
	size_t len = strlen(reinterpret_cast<const char*>(ptr));
	const char* schemeIdURI = "testSchemeIdURI";
	const char* id3Value = "testID3Value";
	uint64_t presTime = 123456789;
	uint32_t id3ID = 123;
	uint32_t eventDur = 456;
	uint32_t tScale = 1000;
	uint64_t tStampOffset = 789012345;


	p_aamp->ReportID3Metadata(mediaType, ptr, len, schemeIdURI, id3Value, presTime, id3ID, eventDur, tScale, tStampOffset);
}
TEST_F(PrivAampTests,SetLLDashServiceDataTest1)
{
	AampLLDashServiceData testData;
	p_aamp->SetLLDashServiceData(testData);

}

TEST_F(PrivAampTests,DisableMediaDownloadsTest)
{
	AampMediaType type = eMEDIATYPE_VIDEO;
	p_aamp->DisableMediaDownloads(type);
}
TEST_F(PrivAampTests,ReplaceKeyIDPsshValidDataTest)
{
	unsigned char inputPsshData[] = {
	0x00, 0x00, 0x00, 0x3c, 0x70, 0x73, 0x73, 0x68, 0x00, 0x00, 0x00, 0x00,
	0xed, 0xef, 0x8b, 0xa9, 0x79, 0xd6, 0x4a, 0xce, 0xa3, 0xc8, 0x27, 0xdc,
	0xd5, 0x1d, 0x21, 0xed, 0x00, 0x00, 0x00, 0x1c, 0x08, 0x01, 0x12, 0x10,
	0x00, 0x00, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
	0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0xff, 0x22, 0x06, 0x74, 0x65,
	0x73, 0x74, 0x5f, 0x37
	};
	size_t inputLength = sizeof(inputPsshData);
	size_t outputLength = 0;
	unsigned char* outputPsshData = p_aamp->ReplaceKeyIDPsshData(inputPsshData, inputLength, outputLength);

	EXPECT_GT(outputLength,0);
}
TEST_F(PrivAampTests,ReplaceKeyIDPsshInValidDataTest)
{
	size_t outputLength = 0;
	unsigned char* outputPsshData = p_aamp->ReplaceKeyIDPsshData(nullptr,0, outputLength);

	EXPECT_EQ(outputPsshData,nullptr);
	EXPECT_EQ(outputLength,0);
}
TEST_F(PrivAampTests,IsAudioOrVideoOnlyTest1)
{
	p_aamp->mVideoComponentCount = 0;
	StreamOutputFormat mVideoFormat_result= p_aamp->mVideoFormat = FORMAT_VIDEO_ES_MPEG2;

	StreamOutputFormat videoFormat_result = FORMAT_INVALID;

	StreamOutputFormat audioFormat_result=  FORMAT_INVALID;

	bool result = p_aamp->IsAudioOrVideoOnly(videoFormat_result,audioFormat_result);

	EXPECT_TRUE(result);
}
TEST_F(PrivAampTests,IsAudioOrVideoOnlyTest2)
{
	p_aamp->mAudioComponentCount = 0;

	StreamOutputFormat videoFormat_result = FORMAT_INVALID;

	StreamOutputFormat mAudioFormat_result= p_aamp->mAudioFormat = FORMAT_AUDIO_ES_MP3;

	StreamOutputFormat audioFormat_result=  FORMAT_INVALID;

	bool result = p_aamp->IsAudioOrVideoOnly(videoFormat_result,audioFormat_result);

	EXPECT_TRUE(result);
}
TEST_F(PrivAampTests,IsAudioOrVideoOnlyTest3)
{
	p_aamp->mAudioComponentCount = 0;

	StreamOutputFormat videoFormat_result = FORMAT_INVALID;

	StreamOutputFormat mAudioFormat_result= FORMAT_UNKNOWN;

	StreamOutputFormat audioFormat_result=  FORMAT_INVALID;

	bool result = p_aamp->IsAudioOrVideoOnly(videoFormat_result,audioFormat_result);
	EXPECT_TRUE(result);
}

TEST_F(PrivAampTests,GetLicenseServerUrlForDrmTest1)
{
	std::string str = p_aamp->GetLicenseServerUrlForDrm(eDRM_WideVine);
	EXPECT_STRNE("sample",str.c_str());
}
TEST_F(PrivAampTests,GetLicenseServerUrlForDrmTest2)
{
	std::string str = p_aamp->GetLicenseServerUrlForDrm(eDRM_ClearKey);
	EXPECT_STRNE("sample",str.c_str());
}

TEST_F(PrivAampTests,mediaType2BucketTest_122)
{
	EXPECT_EQ(9,p_aamp->mediaType2Bucket(eMEDIATYPE_SUBTITLE));
	EXPECT_EQ(0,p_aamp->mediaType2Bucket(eMEDIATYPE_MANIFEST));
	EXPECT_EQ(4,p_aamp->mediaType2Bucket(eMEDIATYPE_INIT_VIDEO));
	EXPECT_EQ(5,p_aamp->mediaType2Bucket(eMEDIATYPE_INIT_AUDIO));
	EXPECT_EQ(6,p_aamp->mediaType2Bucket(eMEDIATYPE_INIT_SUBTITLE));
	EXPECT_EQ(1,p_aamp->mediaType2Bucket(eMEDIATYPE_PLAYLIST_VIDEO));
	EXPECT_EQ(2,p_aamp->mediaType2Bucket(eMEDIATYPE_PLAYLIST_AUDIO));
	EXPECT_EQ(3,p_aamp->mediaType2Bucket(eMEDIATYPE_PLAYLIST_SUBTITLE));
	EXPECT_EQ(20,p_aamp->mediaType2Bucket((AampMediaType)20));
}

TEST_F(PrivAampTests, GetCustomLicenseHeaders_EmptyMap)
{
	auto config=new AampConfig();
	PrivateInstanceAAMP aamp(config);
	std::unordered_map<std::string, std::vector<std::string>> customHeaders;
	aamp.GetCustomLicenseHeaders(customHeaders);
	EXPECT_TRUE(customHeaders.empty());
}
TEST_F(PrivAampTests,SetDiscontinuityParamTest1)
{
	 p_aamp->SetDiscontinuityParam();
}
TEST_F(PrivAampTests,SetLatencyParamTest1)
{
	p_aamp->SetLatencyParam(2.223, 1.6, 1.0, 16300);
}
TEST_F(PrivAampTests, SetLatencyParamTest2)
{
	double testVal = DBL_MAX;
	p_aamp->SetLatencyParam(testVal, testVal, testVal, testVal);
}

TEST_F(PrivAampTests, SetLatencyParamTest3)
{
	double testVal = DBL_MIN;
	p_aamp->SetLatencyParam(testVal, testVal, testVal, testVal);
}

TEST_F(PrivAampTests, SetLatencyParamTest4)
{
	p_aamp->SetLatencyParam(-5.5, -1.6, -1.0, -16300);
}


TEST_F(PrivAampTests, UpdateVideoEndMetricsTest_12)
{
	AAMPAbrInfo info;

	info.abrCalledFor = AAMPAbrType::AAMPAbrBandwidthUpdate;
	info.currentProfileIndex = 6;
	info.desiredProfileIndex = 5;
	info.currentBandwidth = 1024;
	info.desiredBandwidth = 2028;
	info.networkBandwidth = 5120;
	info.errorType = AAMPNetworkErrorType::AAMPNetworkErrorNone;
	info.errorCode = 0;

	p_aamp->UpdateVideoEndMetrics(info);

}
TEST_F(PrivAampTests, UpdateVideoEndMetricsTest_13)
{
	AAMPAbrInfo info;

	info.abrCalledFor = AAMPAbrType::AAMPAbrFragmentDownloadFailed;
	info.currentProfileIndex = 6;
	info.desiredProfileIndex = 5;
	info.currentBandwidth = 1024;
	info.desiredBandwidth = 2028;
	info.networkBandwidth = 5120;
	info.errorType = AAMPNetworkErrorType::AAMPNetworkErrorNone;
	info.errorCode = 0;

	p_aamp->UpdateVideoEndMetrics(info);

}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest1)
{
	// covering eMEDIATYPE_MANIFEST switch case
	p_aamp->UpdateVideoEndMetrics(12.34567);

	AampMediaType mediaType = eMEDIATYPE_MANIFEST;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = DBL_MAX;
	double curlDownloadTime = DBL_MAX;
	bool keyChanged = true;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest2)
{
	// covering eMEDIATYPE_PLAYLIST_VIDEO switch case

	AampMediaType mediaType = eMEDIATYPE_PLAYLIST_VIDEO;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = DBL_MIN;
	double curlDownloadTime = DBL_MIN;
	bool keyChanged = true;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}
TEST_F(PrivAampTests,UpdateVideoEndMetricsTest3)
{
	// covering eMEDIATYPE_PLAYLIST_AUDIO switch case

	AampMediaType mediaType = eMEDIATYPE_PLAYLIST_AUDIO;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = 20.15;
	double curlDownloadTime = 10.98;
	bool keyChanged = true;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest5)
{
	// covering eMEDIATYPE_PLAYLIST_IFRAME switch case

	AampMediaType mediaType = eMEDIATYPE_PLAYLIST_IFRAME;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = 20.15;
	double curlDownloadTime = 10.98;
	bool keyChanged = true;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}
TEST_F(PrivAampTests,UpdateVideoEndMetricsTest6)
{
	// covering eMEDIATYPE_VIDEO switch case

	AampMediaType mediaType = eMEDIATYPE_VIDEO;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = 20.15;
	double curlDownloadTime = 10.98;
	bool keyChanged = true;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}
TEST_F(PrivAampTests,UpdateVideoEndMetricsTest7)
{
	// covering eMEDIATYPE_AUDIO switch case

	AampMediaType mediaType = eMEDIATYPE_AUDIO;
	BitsPerSecond bitrate = 100000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = 20.15;
	double curlDownloadTime = 10.98;
	bool keyChanged = true;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest9)
{
	// covering eMEDIATYPE_IFRAME switch case

	AampMediaType mediaType = eMEDIATYPE_IFRAME;
	BitsPerSecond bitrate = 2500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = DBL_MIN;
	double curlDownloadTime = DBL_MAX;
	bool keyChanged = true;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}
TEST_F(PrivAampTests,UpdateVideoEndMetricsTest10)
{
	// covering eMEDIATYPE_INIT_IFRAME switch case

	AampMediaType mediaType = eMEDIATYPE_INIT_IFRAME;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = 10.15;
	double curlDownloadTime = 8.98;
	bool keyChanged = true;
	bool isEncrypted = false;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest11)
{
	// covering eMEDIATYPE_INIT_VIDEO switch case

	AampMediaType mediaType = eMEDIATYPE_INIT_VIDEO;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = 20.15;
	double curlDownloadTime = 10.98;
	bool keyChanged = false;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}
TEST_F(PrivAampTests,UpdateVideoEndMetricsTest12)
{
	// covering eMEDIATYPE_INIT_AUDIO switch case

	AampMediaType mediaType = eMEDIATYPE_INIT_AUDIO;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = 20.15;
	double curlDownloadTime = 10.98;
	bool keyChanged = true;
	bool isEncrypted = false;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}

TEST_F(PrivAampTests,UpdateVideoEndMetricsTest14)
{
	// covering eMEDIATYPE_SUBTITLE switch case
	AampMediaType mediaType = eMEDIATYPE_SUBTITLE;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = 20.15;
	double curlDownloadTime = 8.98;
	bool keyChanged = false;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}
TEST_F(PrivAampTests,UpdateVideoEndMetricsTest15)
{
	// covering eMEDIATYPE_DEFAULT switch case

	AampMediaType mediaType = eMEDIATYPE_DEFAULT;
	BitsPerSecond bitrate = 500000;
	int curlOrHTTPCode = CURLcode::CURLE_FUNCTION_NOT_FOUND;
	std::string strUrl = "strUrl";
	double duration = 20.15;
	double curlDownloadTime = 8.98;
	bool keyChanged = false;
	bool isEncrypted = true;

	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, duration, curlDownloadTime);
}
TEST_F(PrivAampTests,NotifyFirstBufferProcessedTest1)
{
	//covering if condition when state == eSTATE_IDLE
	p_aamp->SetState(eSTATE_IDLE, true);
	p_aamp->NotifyFirstBufferProcessed(std::string());
}
TEST_F(PrivAampPrivTests,NotifyFirstBufferProcessedTest2)
{
	testp_aamp->CallNotifyFirstBufferProcessed();
}
TEST_F(PrivAampPrivTests,SetStateBufferingIfRequiredTest1)
{
	bool result1 = testp_aamp->CallSetStateBufferingIfRequired();
}
TEST_F(PrivAampTests,getStreamTypeTest0)
{
	//checking if condition MediaFormat == eMEDIAFORMAT_DASH`
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	int val = p_aamp->getStreamType();
	EXPECT_EQ(val,20);
}

TEST_F(PrivAampTests,getStreamTypeTest1)
{
	//checking if condition MediaFormat == eMEDIAFORMAT_HLS
	p_aamp->mMediaFormat = eMEDIAFORMAT_HLS;
	int val = p_aamp->getStreamType();
	EXPECT_EQ(val,10);
}
TEST_F(PrivAampTests,getStreamTypeTest2)
{
	//checking if condition MediaFormat == eMEDIAFORMAT_PROGRESSIVE
	p_aamp->mMediaFormat = eMEDIAFORMAT_PROGRESSIVE;
	int val = p_aamp->getStreamType();
	EXPECT_EQ(val,30);
}
TEST_F(PrivAampTests,getStreamTypeTest3)
{
	//checking if condition MediaFormat == eMEDIAFORMAT_HLS_MP4
	p_aamp->mMediaFormat = eMEDIAFORMAT_HLS_MP4;
	int val = p_aamp->getStreamType();
	EXPECT_EQ(val,40);
}

TEST_F(PrivAampTests,getStreamTypeTest4)
{
	//checking else condition
	p_aamp->mMediaFormat = eMEDIAFORMAT_UNKNOWN;
	int val = p_aamp->getStreamType();
	EXPECT_EQ(val,0);
}

TEST_F(PrivAampTests,IsFirstVideoFrameDisplayedRequiredTest1)
{
	bool result = p_aamp->IsFirstVideoFrameDisplayedRequired();

	EXPECT_FALSE(result);
}
TEST_F(PrivAampTests,NotifyFirstVideoFrameDisplayedTest1)
{
	p_aamp->TuneHelper(eTUNETYPE_SEEKTOLIVE,true);
	p_aamp->SetState(eSTATE_IDLE, true);
	p_aamp->NotifyFirstVideoFrameDisplayed();
}
/**
 * @brief A seek while paused still waiting for its first frame: the pause is cancelled and the first frame wait is kept.
 */
TEST_F(PrivAampPrivTests,CancelPauseOnFirstVideoFrame_SeekWhilePausedPending_CancelsPauseAndKeepsFirstFrameWait)
{
	bool pauseFlag = true;
	EXPECT_TRUE(testp_aamp->CallCancelPauseOnFirstVideoFrame(true, true, pauseFlag));
	EXPECT_FALSE(pauseFlag);
	EXPECT_TRUE(testp_aamp->IsFirstVideoFrameDisplayedRequired());

	// Nothing pending: first frame already handled, or not a seek while paused
	EXPECT_FALSE(testp_aamp->CallCancelPauseOnFirstVideoFrame(false, true, pauseFlag));
	EXPECT_FALSE(testp_aamp->CallCancelPauseOnFirstVideoFrame(true, false, pauseFlag));
}

/**
 * @brief The first frame callback holds the fragment caching lock while it pauses the sink.
 *
 * A resume (CancelPauseOnFirstVideoFrame) arriving meanwhile must therefore wait for the pause to complete and then
 * find nothing pending, so that it performs a normal un-pause instead of being overridden by the pause.
 * Lock ownership is checked with a non-blocking try-lock, so the test does not depend on timing.
 */
TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayed_PauseInProgress_HoldsCachingLockUntilPauseCompletes)
{
	using namespace std::chrono_literals;
	testp_aamp->SetSeekWhilePausedFramePending();
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	std::promise<void> pauseEntered;
	std::promise<void> pauseRelease;
	std::shared_future<void> pauseReleaseFuture = pauseRelease.get_future().share();
	bool pauseReleased = false;
	EXPECT_CALL(*g_mockAampGstPlayer, Pause(true, _))
		.WillOnce(::testing::Invoke([&](bool, bool)
		{
			pauseEntered.set_value();
			// Bounded so that a failing run cannot hang the callback thread forever
			pauseReleaseFuture.wait_for(10s);
			return true;
		}));

	bool pending = true;
	std::thread callbackThread([this]() { testp_aamp->NotifyFirstVideoFrameDisplayed(); });
	std::thread resumeThread;
	// Releases the blocked sink pause and joins the threads on every exit path, including a failed ASSERT
	struct Cleanup
	{
		std::function<void()> action;
		~Cleanup() { action(); }
	} cleanup{[&]()
	{
		if (!pauseReleased)
		{
			pauseRelease.set_value();
			pauseReleased = true;
		}
		if (callbackThread.joinable())
		{
			callbackThread.join();
		}
		if (resumeThread.joinable())
		{
			resumeThread.join();
		}
	}};

	ASSERT_EQ(pauseEntered.get_future().wait_for(10s), std::future_status::ready) << "first frame callback never reached the sink pause";

	// The callback is inside the sink pause: it must own the caching lock
	{
		auto lock = testp_aamp->TryLockFragmentCaching();
		EXPECT_FALSE(lock.owns_lock());
	}

	resumeThread = std::thread([&]() { pending = testp_aamp->CancelPauseOnFirstVideoFrame(); });

	pauseRelease.set_value();
	pauseReleased = true;
	callbackThread.join();
	resumeThread.join();

	EXPECT_FALSE(pending);
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PAUSED);
}

/**
 * @brief Resume wins the race: the first frame callback must not pause, it moves SEEKING to PLAYING.
 */
TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayed_PauseCancelled_MovesSeekingToPlaying)
{
	testp_aamp->SetSeekWhilePausedFramePending();
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, Pause(_, _)).Times(0);

	EXPECT_TRUE(testp_aamp->CancelPauseOnFirstVideoFrame());
	testp_aamp->NotifyFirstVideoFrameDisplayed();
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PLAYING);
}

/**
 * @brief Resume then pause before the first frame: the pause is re-armed and the callback pauses and reports PAUSED.
 */
TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayed_PauseRearmedAfterResume_PausesSinkAndReportsPaused)
{
	testp_aamp->SetSeekWhilePausedFramePending();
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, Pause(true, _)).WillOnce(Return(true));

	EXPECT_TRUE(testp_aamp->CancelPauseOnFirstVideoFrame());
	EXPECT_TRUE(testp_aamp->RearmPauseOnFirstVideoFrame());
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_SEEKING);

	testp_aamp->NotifyFirstVideoFrameDisplayed();
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PAUSED);
	EXPECT_FALSE(testp_aamp->IsFirstVideoFrameDisplayedRequired());
}

/**
 * @brief If the state is already PAUSED when the callback runs, it must not turn it into PLAYING.
 */
TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayed_PauseRearmedAndAlreadyPaused_DoesNotOverrideState)
{
	testp_aamp->SetSeekWhilePausedFramePending();
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, Pause(_, _)).Times(0);

	EXPECT_TRUE(testp_aamp->CancelPauseOnFirstVideoFrame());
	EXPECT_TRUE(testp_aamp->RearmPauseOnFirstVideoFrame());
	testp_aamp->SetState(eSTATE_PAUSED);

	testp_aamp->NotifyFirstVideoFrameDisplayed();
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PAUSED);
}

/**
 * @brief Nothing was cancelled, or the first frame was already handled: there is nothing to re-arm.
 */
TEST_F(PrivAampPrivTests,RearmPauseOnFirstVideoFrame_NothingCancelled_ReturnsFalse)
{
	EXPECT_FALSE(testp_aamp->RearmPauseOnFirstVideoFrame());

	testp_aamp->SetSeekWhilePausedFramePending();
	EXPECT_FALSE(testp_aamp->RearmPauseOnFirstVideoFrame());

	EXPECT_TRUE(testp_aamp->CancelPauseOnFirstVideoFrame());
	testp_aamp->NotifyFirstVideoFrameDisplayed();
	EXPECT_FALSE(testp_aamp->RearmPauseOnFirstVideoFrame());
}

/**
 * @brief Used when only the player state transition is deferred (seek while paused still pre-rolling).
 */
TEST_F(PrivAampPrivTests,ApplySpeedChangeEffects_SidecarData_MutesAndResumesWithoutStateChange)
{
	testp_aamp->SetState(eSTATE_SEEKING);

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, MuteSubtitleOnPause()).Times(1);
	testp_aamp->CallSpeedChangeWithSidecar(0, false, true, g_mockStreamAbstractionAAMP.get());
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_SEEKING);

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, ResumeSubtitleOnPlay(_, _)).Times(1);
	testp_aamp->CallSpeedChangeWithSidecar(AAMP_NORMAL_PLAY_RATE, false, true, g_mockStreamAbstractionAAMP.get());
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_SEEKING);
}

/**
 * @brief NotifySpeedChanged with a state change still applies the sidecar subtitle handling, and without one touches nothing.
 */
TEST_F(PrivAampPrivTests,NotifySpeedChanged_SidecarData_ChangesStateAndAppliesEffects)
{
	testp_aamp->SetState(eSTATE_SEEKING);

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, MuteSubtitleOnPause()).Times(1);
	testp_aamp->CallSpeedChangeWithSidecar(0, true, false, g_mockStreamAbstractionAAMP.get());
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PAUSED);

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, ResumeSubtitleOnPlay(_, _)).Times(1);
	testp_aamp->CallSpeedChangeWithSidecar(AAMP_NORMAL_PLAY_RATE, true, false, g_mockStreamAbstractionAAMP.get());
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PLAYING);

	// No state change requested: neither subtitles nor state are touched
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, MuteSubtitleOnPause()).Times(0);
	testp_aamp->CallSpeedChangeWithSidecar(0, false, false, g_mockStreamAbstractionAAMP.get());
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PLAYING);
}

/**
 * @brief Cancelling a pending pause skips initial caching so the first-frame callback can resume playback.
 */
TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayed_CancelledPauseWithInitialCaching_MovesToPlaying)
{
	testp_aamp->SetSeekWhilePausedFramePendingWithInitialCaching();
	EXPECT_CALL(*g_mockAampGstPlayer, Pause(_, _)).Times(0);

	EXPECT_TRUE(testp_aamp->CancelPauseOnFirstVideoFrame());
	EXPECT_FALSE(testp_aamp->IsFragmentCachingRequired());
	testp_aamp->NotifyFirstVideoFrameDisplayed();
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PLAYING);
}

/**
 * @brief Pausing on the first frame of a seek while paused follows the paused download policy: downloads are stopped.
 */
TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayed_PauseOnFirstFrame_StopsDownloads)
{
	testp_aamp->SetSeekWhilePausedFramePending();
	testp_aamp->SetLocalAAMPTsb(false);
	testp_aamp->mPausedBehavior = ePAUSED_BEHAVIOR_AUTOPLAY_IMMEDIATE;
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, Pause(true, _)).WillOnce(Return(true));

	testp_aamp->NotifyFirstVideoFrameDisplayed();
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PAUSED);
	EXPECT_TRUE(testp_aamp->mbDownloadsBlocked);
	EXPECT_TRUE(testp_aamp->mDownloadsEnabled);
	EXPECT_FALSE(testp_aamp->mSeekFromPausedState);
}

/**
 * @brief With local TSB downloads keep running while paused, as for a normal pause (the TSB must keep recording).
 */
TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayed_PauseOnFirstFrameWithLocalTsb_KeepsDownloadsRunning)
{
	testp_aamp->SetSeekWhilePausedFramePending();
	testp_aamp->SetLocalAAMPTsb(true);
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, Pause(true, _)).WillOnce(Return(true));

	testp_aamp->NotifyFirstVideoFrameDisplayed();
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PAUSED);
	EXPECT_FALSE(testp_aamp->mbDownloadsBlocked);
	EXPECT_TRUE(testp_aamp->mDownloadsEnabled);
	EXPECT_FALSE(testp_aamp->mSeekFromPausedState);
}

/**
 * @brief ePAUSED_BEHAVIOR_LIVE_DEFER: downloads are disabled and the resume is marked to retune from the paused state.
 */
TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayed_PauseOnFirstFrameWithLiveDefer_DisablesDownloadsAndMarksSeekFromPaused)
{
	testp_aamp->SetSeekWhilePausedFramePending();
	testp_aamp->SetLocalAAMPTsb(false);
	testp_aamp->mPausedBehavior = ePAUSED_BEHAVIOR_LIVE_DEFER;
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, Pause(true, _)).WillOnce(Return(true));

	testp_aamp->NotifyFirstVideoFrameDisplayed();
	EXPECT_EQ(testp_aamp->GetState(), eSTATE_PAUSED);
	EXPECT_TRUE(testp_aamp->mbDownloadsBlocked);
	EXPECT_FALSE(testp_aamp->mDownloadsEnabled);
	EXPECT_TRUE(testp_aamp->mSeekFromPausedState);
}

TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayedTest2)
{
	testp_aamp->CallNotifyFirstVideoFrameDisplayed();
}
TEST_F(PrivAampPrivTests,NotifyFirstVideoFrameDisplayedTest3)
{
	testp_aamp->CallNotifyFirstVideoFrameDisplayed_1();
}

TEST_F(PrivAampTests,NotifyFirstVideoFrameDisplayedTest3)
{
	p_aamp->TuneHelper(eTUNETYPE_SEEKTOLIVE,true);
	p_aamp->SetState(eSTATE_PAUSED, true);
	p_aamp->SetStateBufferingIfRequired();
	p_aamp->NotifyFirstVideoFrameDisplayed();
}

TEST_F(PrivAampTests, ForceHttpConversionForFogTest)
{
	std::string url = "http://example.com";
	std::string from = "http://ForceHttpConversionForFog/from.com";
	std::string to = "http://ForceHttpConversionForFog/to.com";

	void ForceHttpConversionForFog(std::string& url,const std::string& from, const std::string& to);

	ForceHttpConversionForFog(url,from,to);
}
TEST_F(PrivAampTests, getCurrentContentDownloadSpeedTest)
{
	PrivateInstanceAAMP *aamp;
	AampMediaType mediaType = eMEDIATYPE_VIDEO;
	bool bDownloadStart = true;
	long start = 12345;
	double dlnow = 10.50;

	long getCurrentContentDownloadSpeed(PrivateInstanceAAMP *aamp,AampMediaType mediaType,bool bDownloadStart,long start,double dlnow);

	long result = getCurrentContentDownloadSpeed(p_aamp,mediaType,bDownloadStart,start,dlnow);

}
TEST_F(PrivAampTests, HandleSSLHeaderCallback_ValidHeader_1)
{
	const char *ptr = "Header: Value\r\n";
	size_t size = 1;
	size_t nmemb = 1;
	void* user_data = NULL;
	size_t result = p_aamp->HandleSSLHeaderCallback(ptr, size, nmemb, user_data);
}
TEST_F(PrivAampTests, AddHighIdleTaskTest)
{
	IdleTask task;
	void* arg = nullptr;
	DestroyTask dtask;

	p_aamp->AddHighIdleTask(task,&arg,dtask);
}

TEST_F(PrivAampTests, TuneHelperTest_11)
{
	TuneType tuneType=eTUNETYPE_LAST;
	bool flag = p_aamp->IsNewTune();
	EXPECT_TRUE(flag);

	p_aamp->Tune("sampleUrl",true,NULL,true,false,NULL,true,NULL,0, session_id,NULL);

	//covering if condition for mMediaFormat=eMEDIAFORMAT_PROGRESSIVE
	p_aamp->mMediaFormat=eMEDIAFORMAT_PROGRESSIVE;
	p_aamp->TuneHelper(tuneType,true);

	//covering if condition for mMediaFormat=eMEDIAFORMAT_OTA
	p_aamp->mMediaFormat=eMEDIAFORMAT_OTA;
	p_aamp->TuneHelper(tuneType,true);

	//covering if condition for mMediaFormat=eMEDIAFORMAT_COMPOSITE
	p_aamp->mMediaFormat=eMEDIAFORMAT_COMPOSITE;
	p_aamp->TuneHelper(tuneType,true);

	//covering if condition for mMediaFormat=eMEDIAFORMAT_SMOOTHSTREAMINGMEDIA
	p_aamp->mMediaFormat=eMEDIAFORMAT_SMOOTHSTREAMINGMEDIA;
	p_aamp->TuneHelper(tuneType,true);

}
TEST_F(PrivAampTests, UpdateVideoEndMetricsDelegatesCorrectly) {
	// Setup test data
	AampMediaType mediaType = eMEDIATYPE_VIDEO;
	BitsPerSecond bitrate = 12;
	int curlOrHTTPCode = 34;
	std::string strUrl = "strUrl";
	double curlDownloadTime = 2.22;
	ManifestData* manifestData;
	// Call UpdateVideoEndMetrics
	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, curlDownloadTime, manifestData);
}
TEST_F(PrivAampTests, UpdateVideoEndMetricsDelegatesCorrectly2) {
	// Setup test data
	AampMediaType mediaType = eMEDIATYPE_VIDEO;
	BitsPerSecond bitrate = 12;
	int curlOrHTTPCode = INT_MAX;
	std::string strUrl = "strUrl";
	double curlDownloadTime = DBL_MAX;
	ManifestData* manifestData;
	// Call UpdateVideoEndMetrics
	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, curlDownloadTime, manifestData);
}
TEST_F(PrivAampTests, UpdateVideoEndMetricsDelegatesCorrectly3) {
	// Setup test data
	AampMediaType mediaType = eMEDIATYPE_VIDEO;
	BitsPerSecond bitrate = 12;
	int curlOrHTTPCode = INT_MIN;
	std::string strUrl = "strUrl";
	double curlDownloadTime = DBL_MIN;
	ManifestData* manifestData;
	// Call UpdateVideoEndMetrics
	p_aamp->UpdateVideoEndMetrics(mediaType, bitrate, curlOrHTTPCode, strUrl, curlDownloadTime, manifestData);
}

TEST_F(PrivAampTests,SendErrorEventTest11)
{
	p_aamp->mFogTSBEnabled = true;
	p_aamp->IsFogTSBSupported();
	p_aamp->SetState(eSTATE_INITIALIZED, true);
	p_aamp->SendErrorEvent(AAMP_TUNE_FAILURE_UNKNOWN,"DESCRIPTION",true,11,12,13,"responseString");
}

TEST_F(PrivAampTests,BlockUntilGstreamerWantsDataTest11)
{
	p_aamp->mbDownloadsBlocked = true;
	p_aamp->mDownloadsEnabled = false;
	p_aamp->BlockUntilGstreamerWantsData(NULL,10,20);
}

TEST_F(PrivAampTests, Stop_ActualImplementation_SetsPlayerStateToIdle)
{
	p_aamp->SetState(eSTATE_PLAYING, false);

	ASSERT_EQ(p_aamp->GetState(), eSTATE_PLAYING);

	p_aamp->Stop(false);

	EXPECT_EQ(p_aamp->GetState(), eSTATE_IDLE);
}

TEST_F(PrivAampTests, Stop_StateTransition_WithStateChangeEvent)
{
	// Setup: Register for AAMP_EVENT_STATE_CHANGED event
	EXPECT_CALL(*g_mockAampEventManager, IsEventListenerAvailable(AAMP_EVENT_STATE_CHANGED))
		.WillRepeatedly(Return(true));

	// Expect: AAMP_EVENT_STATE_CHANGED should be sent for both STOPPING and IDLE states
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_STATE_CHANGED), _))
		.Times(2);

	// Action: Call Stop with sendStateChangeEvent = true
	p_aamp->Stop(true);

	// Verify: Final state should be IDLE after Stop() completes
	AAMPPlayerState finalState = p_aamp->GetState();
	EXPECT_EQ(finalState, eSTATE_IDLE);
}

TEST_F(PrivAampTests, Stop_StateTransition_WithoutStateChangeEvent)
{
	// Setup: Register for AAMP_EVENT_STATE_CHANGED event
	EXPECT_CALL(*g_mockAampEventManager, IsEventListenerAvailable(AAMP_EVENT_STATE_CHANGED))
		.WillRepeatedly(Return(true));

	// Expect: AAMP_EVENT_STATE_CHANGED should NOT be sent when sendStateChangeEvent = false
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(AnEventOfType(AAMP_EVENT_STATE_CHANGED), _)).Times(0);

	// Action: Call Stop with sendStateChangeEvent = false
	p_aamp->Stop(false);

	// Verify: Final state should be IDLE even without sending events
	AAMPPlayerState finalState = p_aamp->GetState();
	EXPECT_EQ(finalState, eSTATE_IDLE);
}

/**
 * @test Stop_MPDDownloaderReleasedBeforeStreamAbstractionStop
 * @brief Regression test (crash fix): AampMPDDownloader::Release()
 *        must be called before StreamAbstractionAAMP::Stop() (triggered by
 *        TeardownStream) during PrivateInstanceAAMP::Stop().
 *
 *        The original bug called Release() after TeardownStream(), allowing the
 *        downloader thread to access the already-deleted StreamAbstraction object,
 *        causing a use-after-free crash. This test will fail if that ordering is
 *        ever regressed.
 */
TEST_F(PrivAampTests, Stop_MPDDownloaderReleasedBeforeStreamAbstractionStop)
{
	// Create a heap-allocated stream abstraction mock; TeardownStream owns and deletes it
	// via SAFE_DELETE(mpStreamAbstractionAAMP). Using a raw pointer here is intentional —
	// wrapping it in a shared_ptr would cause a double-free.
	auto* streamMock = new NiceMock<MockStreamAbstractionAAMP>(p_aamp);
	p_aamp->mpStreamAbstractionAAMP = streamMock;

	// Enforce call ordering: Release() must fire before StreamAbstractionAAMP::Stop().
	// InSequence causes an immediate test failure if Stop() is called first.
	{
		testing::InSequence releaseBeforeStop;
		EXPECT_CALL(*g_mockAampMPDDownloader, Release()).Times(1);
		EXPECT_CALL(*streamMock, Stop(_)).Times(1);
	}

	p_aamp->Stop(false);

	// TeardownStream nulled mpStreamAbstractionAAMP via SAFE_DELETE; confirm it is null.
	EXPECT_EQ(p_aamp->mpStreamAbstractionAAMP, nullptr);
}

TEST_F(PrivAampTests,GetLastDownloadedManifestTest1)
{
	std::string manifest;
	p_aamp->mMediaFormat=eMEDIAFORMAT_DASH;
	p_aamp->GetLastDownloadedManifest(manifest);
}

TEST_F(PrivAampPrivTests,ReconfigureForElementaryStreamUpdateTest1)
{
	testp_aamp->InitStreamAbstraction();

	//codec change and reconfigpipeline enabled -> false
	testp_aamp->mpStreamAbstractionAAMP->SetESChangeStatus();
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_ReconfigPipelineOnDiscontinuity)).WillOnce(Return(true));
	EXPECT_FALSE(testp_aamp->ReconfigureForElementaryStreamUpdate());

	//codec change and reconfigpipeline disabled -> true
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_ReconfigPipelineOnDiscontinuity)).WillOnce(Return(false));
	EXPECT_TRUE(testp_aamp->ReconfigureForElementaryStreamUpdate());

	//no codec change -> false
	testp_aamp->mpStreamAbstractionAAMP->ResetESChangeStatus();
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_ReconfigPipelineOnDiscontinuity)).WillOnce(Return(false));
	EXPECT_FALSE(testp_aamp->ReconfigureForElementaryStreamUpdate());
}

TEST_F(PrivAampTests,isDecryptClearSamplesRequired)
{
	// IsUsingRialto() short-circuits: useDirectRialto is only checked when useRialtoSink is false.
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_useRialtoSink)).WillOnce(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_useDirectRialto)).WillOnce(Return(false));
	EXPECT_TRUE(p_aamp->isDecryptClearSamplesRequired());

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_useRialtoSink)).WillOnce(Return(true));
	EXPECT_FALSE(p_aamp->isDecryptClearSamplesRequired());
}

TEST_F(PrivAampTests,AccessibilityParsing)
{
	Accessibility accessibilityItem;

	// numeric value
	accessibilityItem = Accessibility("schemeId","1234");
	EXPECT_EQ(1234,accessibilityItem.getIntValue());
	EXPECT_STREQ(accessibilityItem.getTypeName(),"int_value");
	EXPECT_STREQ( accessibilityItem.print().c_str(), "{ scheme:schemeId, int_value:1234 }" );

	// equality operators
	EXPECT_TRUE( Accessibility("schemeId","2345") != accessibilityItem );
	EXPECT_TRUE( Accessibility("schemeId","1234") == accessibilityItem );

	// setAccessibilityData( int )
	accessibilityItem.setAccessibilityData("altSchemeId1",5);
	EXPECT_STREQ("altSchemeId1",accessibilityItem.getSchemeId().c_str() );
	EXPECT_EQ(5,accessibilityItem.getIntValue());

	// setAccessibilityData( string )
	accessibilityItem.setAccessibilityData("altSchemeId2","x");
	EXPECT_STREQ("altSchemeId2",accessibilityItem.getSchemeId().c_str() );
	EXPECT_EQ(-1,accessibilityItem.getIntValue());
	EXPECT_STREQ("x",accessibilityItem.getStrValue().c_str());

	// string value
	accessibilityItem = Accessibility("schemeId","Foo");
	EXPECT_EQ(-1,accessibilityItem.getIntValue());
	EXPECT_STREQ(accessibilityItem.getTypeName(),"string_value");
	EXPECT_STREQ( accessibilityItem.print().c_str(), "{ scheme:schemeId, string_value:Foo }" );

	//Exception cases:
	accessibilityItem = Accessibility("schemeId","12340000000000000000000000000000");
	EXPECT_EQ(-1,accessibilityItem.getIntValue());

	// empty string
	accessibilityItem = Accessibility("schemeId","");
	EXPECT_EQ(-1,accessibilityItem.getIntValue());
	EXPECT_STREQ(accessibilityItem.getStrValue().c_str(),"");
	EXPECT_STREQ(accessibilityItem.getTypeName(),"string_value");

	accessibilityItem = Accessibility("schemeId","123q4");
	EXPECT_EQ(-1,accessibilityItem.getIntValue());
	EXPECT_STREQ(accessibilityItem.getStrValue().c_str(),"123q4");
	EXPECT_STREQ(accessibilityItem.getTypeName(),"string_value");

	// starts with non-numeric character, should be considered as string
	accessibilityItem = Accessibility("schemeId","q2341");
	EXPECT_EQ(-1,accessibilityItem.getIntValue());
	EXPECT_STREQ(accessibilityItem.getStrValue().c_str(),"q2341");
	EXPECT_STREQ(accessibilityItem.getTypeName(),"string_value");

	//negative value should not be considered
	accessibilityItem = Accessibility("schemeId","-1234");
	EXPECT_EQ(-1,accessibilityItem.getIntValue());
	EXPECT_STREQ(accessibilityItem.getStrValue().c_str(),"-1234");
	EXPECT_STREQ(accessibilityItem.getTypeName(),"string_value");
}

TEST_F(PrivAampPrivTests,SetLLDashChunkModeTrueTest)
{
	testp_aamp->InitStreamAbstraction();
	int fragment_duration = 0;

	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_ManifestTimeout,MANIFEST_TIMEOUT_FOR_LLD)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_MinABRNWBufferRampDown,AAMP_LOW_BUFFER_BEFORE_RAMPDOWN_FOR_LLD)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_MaxABRNWBufferRampUp,AAMP_HIGH_BUFFER_BEFORE_RAMPUP_FOR_LLD)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_CurlDownloadStartTimeout,fragment_duration)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_CurlStallTimeout,fragment_duration)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_CurlDownloadLowBWTimeout,fragment_duration)).WillOnce(Return(true));
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_NetworkTimeout,TIMEOUT_FOR_LLD)).WillOnce(Return(true));

	testp_aamp->SetLLDashChunkMode(true);
}

TEST_F(PrivAampPrivTests,SetLLDashChunkModeFalseTest)
{
	testp_aamp->InitStreamAbstraction();

	EXPECT_CALL(*g_mockAampConfig, GetConfigOwner(eAAMPConfig_MinABRNWBufferRampDown)).WillRepeatedly(Return(AAMP_DEFAULT_SETTING));
	EXPECT_CALL(*g_mockAampConfig, GetConfigOwner(eAAMPConfig_MaxABRNWBufferRampUp)).WillRepeatedly(Return(AAMP_DEFAULT_SETTING));
	EXPECT_CALL(*g_mockAampConfig, GetConfigOwner(eAAMPConfig_CurlDownloadStartTimeout)).WillRepeatedly(Return(AAMP_DEFAULT_SETTING));
	EXPECT_CALL(*g_mockAampConfig, GetConfigOwner(eAAMPConfig_CurlStallTimeout)).WillRepeatedly(Return(AAMP_DEFAULT_SETTING));
	EXPECT_CALL(*g_mockAampConfig, GetConfigOwner(eAAMPConfig_CurlDownloadLowBWTimeout)).WillRepeatedly(Return(AAMP_DEFAULT_SETTING));
	EXPECT_CALL(*g_mockAampConfig, GetConfigOwner(eAAMPConfig_NetworkTimeout)).WillRepeatedly(Return(AAMP_DEFAULT_SETTING));

	EXPECT_CALL(*g_mockAampConfig, RestoreConfiguration(AAMP_TUNE_SETTING, eAAMPConfig_MinABRNWBufferRampDown)).Times(1);
	EXPECT_CALL(*g_mockAampConfig, RestoreConfiguration(AAMP_TUNE_SETTING, eAAMPConfig_MaxABRNWBufferRampUp)).Times(1);
	EXPECT_CALL(*g_mockAampConfig, RestoreConfiguration(AAMP_TUNE_SETTING, eAAMPConfig_CurlDownloadStartTimeout)).Times(1);
	EXPECT_CALL(*g_mockAampConfig, RestoreConfiguration(AAMP_TUNE_SETTING, eAAMPConfig_CurlStallTimeout)).Times(1);
	EXPECT_CALL(*g_mockAampConfig, RestoreConfiguration(AAMP_TUNE_SETTING, eAAMPConfig_CurlDownloadLowBWTimeout)).Times(1);
	EXPECT_CALL(*g_mockAampConfig, RestoreConfiguration(AAMP_TUNE_SETTING, eAAMPConfig_NetworkTimeout)).Times(1);
	testp_aamp->SetLLDashChunkMode(false);
}

TEST_F(PrivAampTests, GetStringForPlaybackErrorTest)
{
	EXPECT_STREQ(p_aamp->getStringForPlaybackError(eGST_ERROR_PTS), "PTS ERROR");
	EXPECT_STREQ(p_aamp->getStringForPlaybackError(eGST_ERROR_UNDERFLOW), "Underflow");
	EXPECT_STREQ(p_aamp->getStringForPlaybackError(eSTALL_AFTER_DISCONTINUITY), "Stall After Discontinuity");
	EXPECT_STREQ(p_aamp->getStringForPlaybackError(eDASH_LOW_LATENCY_MAX_CORRECTION_REACHED), "LL DASH Max Correction Reached");
	EXPECT_STREQ(p_aamp->getStringForPlaybackError(eDASH_LOW_LATENCY_INPUT_PROTECTION_ERROR), "LL DASH Input Protection Error");
	EXPECT_STREQ(p_aamp->getStringForPlaybackError(eDASH_RECONFIGURE_FOR_ENC_PERIOD), "Encrypted period found");
	EXPECT_STREQ(p_aamp->getStringForPlaybackError(eGST_ERROR_GST_PIPELINE_INTERNAL), "GstPipeline Internal Error");
	EXPECT_STREQ(p_aamp->getStringForPlaybackError(static_cast<PlaybackErrorType>(-1)), "STARTTIME RESET");
}

/**
 * @test PrivAampTests::TuneHelperWithAampTsbInjection
 * @brief Test the method TuneHelper with AAMP TSB and Tsb injection enabled
 *
 * When AAMP TSB is enabled, the StreamAbstraction object is only created when tuning to a new channel, and not every
 * time TuneHelper is called (i.e. not when called due to seek or set rate). This test verifies that the trickplayMode
 * flag is updated when the StreamAbstraction object had been created.
 */
TEST_F(PrivAampTests, TuneHelperWithAampTsbInjection)
{
	constexpr double SEEK_POS = 123.0;
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();
	StreamAbstractionAAMP *savedStreamAbstractionAAMP = p_aamp->mpStreamAbstractionAAMP;
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableChunkInjection)).WillRepeatedly(Return(true));
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	p_aamp->rate = AAMP_RATE_PAUSE;
	p_aamp->seek_pos_seconds = SEEK_POS;
	p_aamp->SetLLDashChunkMode(false);
	p_aamp->SetLocalAAMPTsb(true);
	p_aamp->SetLocalAAMPTsbInjection(true);
	EXPECT_FALSE(p_aamp->mpStreamAbstractionAAMP->trickplayMode);
	// Verify that the StreamAbstraction seek position is updated to the expected value
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, SeekPosUpdate(SEEK_POS)).Times(2);

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, ReinitializeInjection(AAMP_RATE_PAUSE)).Times(2);
	p_aamp->TuneHelper(eTUNETYPE_SEEK);

	// Verify that the StreamAbstraction object is not recreated
	EXPECT_EQ(savedStreamAbstractionAAMP, p_aamp->mpStreamAbstractionAAMP);

	p_aamp->seek_pos_seconds = SEEK_POS;
	p_aamp->SetLLDashChunkMode(true);
	p_aamp->TuneHelper(eTUNETYPE_SEEK);
}

/**
 * @test PrivAampTests::TuneHelperWithAampTsbLive
 * @brief Test the method TuneHelper with AAMP TSB enabled and Tsb injection disabled
 *
 * This test verifies that the 'durationSeconds' value set by  TuneHelper function
 * is correct when AAMP TSB is enabled and Tsb injection disabled.
 */
TEST_F(PrivAampTests, TuneHelperWithAampTsbLive)
{
	constexpr double SEEK_POS = 123;
	constexpr double ABS_END_POS = 150.0;
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	p_aamp->rate = AAMP_RATE_PAUSE;
	p_aamp->seek_pos_seconds = SEEK_POS;
	p_aamp->SetLLDashChunkMode(false);
	p_aamp->SetLocalAAMPTsb(true);
	p_aamp->SetLocalAAMPTsbInjection(false);
	p_aamp->mAbsoluteEndPosition = ABS_END_POS;
	p_aamp->culledSeconds = SEEK_POS;

	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetStreamPosition()).WillOnce(Return(SEEK_POS));
	p_aamp->TuneHelper(eTUNETYPE_SEEKTOLIVE);

	EXPECT_DOUBLE_EQ(p_aamp->durationSeconds, (ABS_END_POS - SEEK_POS));
}

/**
 * @test PrivAampTests::TuneHelperWithAampTsbSeekToLiveWhenTsbIsEmpty
 * @brief Test the method TuneHelper with AAMP TSB enabled, Tsb injection disabled
 * not newTune with TuneType eTUNETYPE_SEEKTOLIVE when TSB is empty.
 *
 * This test verifies that when TuneHelper function is called with
 * above parameters, it is not setting LocalAAMPTsbInjection flag.
 */
TEST_F(PrivAampTests, TuneHelperWithAampTsbSeekToLiveWhenTsbIsEmpty)
{
	constexpr double SEEK_POS = 123;
	constexpr double ABS_END_POS = 150.0;
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();
	p_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	p_aamp->rate = AAMP_RATE_PAUSE;
	p_aamp->seek_pos_seconds = SEEK_POS;
	p_aamp->SetLLDashChunkMode(false);
	p_aamp->SetLocalAAMPTsb(true);
	p_aamp->SetLocalAAMPTsbInjection(false);
	p_aamp->mAbsoluteEndPosition = ABS_END_POS;
	p_aamp->culledSeconds = SEEK_POS;

	// Empty TSB is represented by a null session manager in this test context
	// (no manager created = no TSB data, equivalent to GetTotalStoreDuration() == 0)
	EXPECT_EQ(p_aamp->GetTSBSessionManager(), nullptr);
	p_aamp->TuneHelper(eTUNETYPE_SEEKTOLIVE);
	EXPECT_FALSE(p_aamp->IsLocalAAMPTsbInjection());
}

/**
 * @test PrivAampPrivTests::TuneHelperWithAampTsbSeekToLiveWhenTsbIsNotEmpty
 * @brief Test the method TuneHelper with AAMP TSB enabled, Tsb injection disabled
 * not newTune with TuneType eTUNETYPE_SEEKTOLIVE when TSB has data.
 *
 * This test verifies that when TuneHelper function is called with
 * above parameters, it is able to initiaize TsbReader is TSB has data.
 */
TEST_F(PrivAampPrivTests, TuneHelperWithAampTsbSeekToLiveWhenTsbIsNotEmpty)
{
	constexpr double SEEK_POS = 123;
	constexpr double ABS_END_POS = 150.0;
	testp_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();
	testp_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	testp_aamp->rate = AAMP_RATE_PAUSE;
	testp_aamp->seek_pos_seconds = SEEK_POS;
	testp_aamp->SetLLDashChunkMode(false);
	testp_aamp->SetLocalAAMPTsb(true);
	testp_aamp->SetLocalAAMPTsbInjection(false);
	testp_aamp->mAbsoluteEndPosition = ABS_END_POS;
	testp_aamp->culledSeconds = SEEK_POS;
	testp_aamp->SetTsbSessionManager();
	testp_aamp->SetTsbStore();

	EXPECT_CALL(*g_mockTSBSessionManager, GetTotalStoreDuration(eMEDIATYPE_VIDEO)).WillRepeatedly(Return(ABS_END_POS));
	testp_aamp->TuneHelper(eTUNETYPE_SEEKTOLIVE);
	EXPECT_TRUE(testp_aamp->IsLocalAAMPTsbInjection());
}

/**
 * @test PrivAampPrivTests::TuneHelperWithAampTsbConfigureFlushSequence
 * @brief Test the method TuneHelper for the order of Configure and Flush calls.
 *
 * This test verifies that Flush is called after Configure in TuneHelper
 * function.
 */
TEST_F(PrivAampPrivTests, TuneHelperWithAampTsbConfigureFlushSequence)
{
	constexpr double SEEK_POS = 123;
	constexpr double ABS_END_POS = 150.0;
	testp_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();
	testp_aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	testp_aamp->rate = AAMP_NORMAL_PLAY_RATE;
	testp_aamp->seek_pos_seconds = SEEK_POS;
	testp_aamp->SetLLDashChunkMode(true);
	testp_aamp->SetLocalAAMPTsb(true);
	testp_aamp->SetLocalAAMPTsbInjection(true);
	testp_aamp->mAbsoluteEndPosition = ABS_END_POS;
	testp_aamp->culledSeconds = SEEK_POS;
	testp_aamp->SetState(eSTATE_PLAYING, true);
	::testing::Sequence s;
	AampLLDashServiceData stAampLLDashServiceData;
	stAampLLDashServiceData.lowLatencyMode = true;
	testp_aamp->SetLLDashServiceData(stAampLLDashServiceData);

	//Verify the sequence for SeekToLive
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, DoEarlyStreamSinkFlush(false, AAMP_NORMAL_PLAY_RATE)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampGstPlayer, Configure(_,_,_)).InSequence(s);
	EXPECT_CALL(*g_mockAampGstPlayer, Flush(_,_,_,_)).InSequence(s);
	testp_aamp->TuneHelper(eTUNETYPE_SEEKTOLIVE);

	//Verify the sequence for newTune
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, DoEarlyStreamSinkFlush(true, AAMP_NORMAL_PLAY_RATE)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampGstPlayer, Configure(_,_,_)).InSequence(s);
	EXPECT_CALL(*g_mockAampGstPlayer, Flush(_,_,_,_)).InSequence(s);
	testp_aamp->TuneHelper(eTUNETYPE_NEW_NORMAL);

	//Verify the sequence for eTUNETYPE_SEEK
	testp_aamp->SetLocalAAMPTsb(true);
	EXPECT_CALL(*g_mockAampGstPlayer, Flush(_,_,_,_)).InSequence(s);
	EXPECT_CALL(*g_mockAampGstPlayer, Configure(_,_,_)).InSequence(s);
	EXPECT_CALL(*g_mockAampGstPlayer, Flush(_,_,_,_)).InSequence(s);
	testp_aamp->TuneHelper(eTUNETYPE_SEEK);
}

/**
 * @test PrivAampTests::NotifyEOSReached
 * @brief Test the method NotifyEOSReached with AAMP TSB enabled, Rate a negative value and SetIsLive true.
 *
 * Verifies that the seek position is calculated correctly when BOS is reached while performing REW.
*/
TEST_F(PrivAampTests, NotifyBOSReachedREWSeekPositionCalculation)
{
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->SetIsLive(true);
	p_aamp->SetLLDashChunkMode(false);
	p_aamp->SetLocalAAMPTsb(true);
	constexpr double kLiveEdgeDeltaFromCurrentTime = 10.0;
	constexpr double kLiveOffset = 15.0;
	p_aamp->mLiveEdgeDeltaFromCurrentTime = kLiveEdgeDeltaFromCurrentTime;
	p_aamp->mLiveOffset= kLiveOffset;
	p_aamp->rate = -2;

	// Setup required for MonitorProgress() to execute properly
	p_aamp->mDownloadsEnabled = true;
	p_aamp->SetState(eSTATE_PLAYING, true);

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, IsEOSReached()).WillOnce(Return(true));
	p_aamp->NotifyEOSReached();
	EXPECT_EQ(p_aamp->GetTuneType(), eTUNETYPE_SEEK);
}

/**
 * @test PrivAampTests::NotifyEOSReached
 * @brief Test the method NotifyEOSReached with AAMP TSB enabled, Rate > 1 and SetIsLive true.
 *
 * Verifies that the seek position is calculated correctly when EOS is reached while performing FF.
 */
TEST_F(PrivAampTests, NotifyEOSReachedFFSeekPositionCalculation)
{
	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->SetIsLive(true);
	p_aamp->SetLLDashChunkMode(false);
	p_aamp->SetLocalAAMPTsb(true);
	constexpr double kLiveEdgeDeltaFromCurrentTime = 10.0;
	constexpr double kLiveOffset = 15.0;
	p_aamp->mLiveEdgeDeltaFromCurrentTime = kLiveEdgeDeltaFromCurrentTime;
	p_aamp->mLiveOffset= kLiveOffset;
	p_aamp->rate = 2;

	EXPECT_CALL(*g_mockStreamAbstractionAAMP, IsEOSReached()).WillOnce(Return(true));
	p_aamp->NotifyEOSReached();
	EXPECT_EQ(p_aamp->GetTuneType(), eTUNETYPE_SEEKTOLIVE);
}

TEST_F(PrivAampTests, GetLivePlayPositionTest)
{
	constexpr double kLiveEdgeDeltaFromCurrentTime = 10.0;
	constexpr double kLiveOffset = 15.0;
	p_aamp->mLiveEdgeDeltaFromCurrentTime = kLiveEdgeDeltaFromCurrentTime;
	p_aamp->mLiveOffset= kLiveOffset;

	/* The calculation uses the current system time, not mocked, so the value from GetLivePlayPostion() and the
	calculated value will differ slightly hence using EXPECT_NEAR */
	EXPECT_NEAR(p_aamp->GetLivePlayPosition(), NOW_STEADY_TS_SECS_FP - kLiveEdgeDeltaFromCurrentTime - kLiveOffset, kAbsErrorLivePlayPosition);
}

TEST_F(PrivAampTests, VerifyTrickModePositionEOS)
{
	constexpr double kPositionNow = 100.00;
	constexpr double kLiveEdgeDeltaFromCurrentTime = 10.0;
	constexpr double kLiveOffset = 15.0;
	constexpr double kRate = 6.0;
	p_aamp->rate = kRate;
	p_aamp->mLiveEdgeDeltaFromCurrentTime = kLiveEdgeDeltaFromCurrentTime;
	p_aamp->mLiveOffset= kLiveOffset;
	p_aamp->mAudioOnlyPb = false;
	p_aamp->trickStartUTCMS = 1;

	// Setup mock objects and expectations
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableGstPositionQuery)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_AudioOnlyPlayback)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_)).WillRepeatedly(Return(g_mockAampGstPlayer.get()));
	EXPECT_CALL(*g_mockAampGstPlayer, GetPositionMilliseconds()).WillRepeatedly(Return(kPositionNow*1000.00));

	p_aamp->CalculateTrickModePositionEOS();

	double livePlayPosition =  NOW_STEADY_TS_SECS_FP - kLiveEdgeDeltaFromCurrentTime - kLiveOffset;
	double calculatedTrickModeEosPos = livePlayPosition + (livePlayPosition - kPositionNow)/(kRate-1);
	/*The calculation involves NOW_STEADY_TS_SECS_FP, in SetRate and calculatedTrickModeEosPos, which will differ a bit, hence using EXPECT_NEAR */
	EXPECT_NEAR(p_aamp->mTrickModePositionEOS, calculatedTrickModeEosPos, kAbsErrorLivePlayPosition);
}
TEST_F(PrivAampTests,GetFormatPositionOffsetTest)
{
	double offset = 0.0;
	p_aamp->mProgressReportOffset = 1.2; // Set a valid progress report offset
	p_aamp->mProgressReportAvailabilityOffset = 2.5; // Set availability offset

	// Case 1: eAAMPConfig_UseAbsoluteTimeline is false
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseAbsoluteTimeline)).WillRepeatedly(Return(false));
	offset = p_aamp->GetFormatPositionOffsetInMSecs();
	EXPECT_EQ(offset, 1.2 * 1000); // Expect offset to be calculated based on mProgressReportOffset

	// Case 2: eAAMPConfig_UseAbsoluteTimeline is true and IsLiveStream() is true
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseAbsoluteTimeline)).WillRepeatedly(Return(true));
	p_aamp->SetIsLiveStream(true);
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_PreferredAbsoluteProgressReporting))
		.WillRepeatedly(Return(eABSOLUTE_PROGRESS_WITHOUT_AVAILABILITY_START));	
	offset = p_aamp->GetFormatPositionOffsetInMSecs();
	EXPECT_EQ(offset, 2.5 * 1000); // Expect offset to be calculated based on mProgressReportAvailabilityOffset

	// Case 3: If IsLiveStream() is false
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseAbsoluteTimeline)).WillRepeatedly(Return(true));
	p_aamp->SetIsLiveStream(false); // Set live stream to false
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_PreferredAbsoluteProgressReporting))
		.WillRepeatedly(Return(eABSOLUTE_PROGRESS_WITHOUT_AVAILABILITY_START));
	offset = p_aamp->GetFormatPositionOffsetInMSecs();
	EXPECT_EQ(offset, 1.2 * 1000); // Expect offset to be 0 since IsLiveStream() is false
}

/**
 * @test PrivAampTests::SetStreamCapsForcesEncryptedWithInjectedHeaders
 * @brief when MP4 demux is enabled and encrypted headers
 *        were already cached for the specific media type, clear codec caps are forced to encrypted to avoid
 *        encrypted->clear pipeline reconfiguration.
 */
TEST_F(PrivAampTests, SetStreamCapsForcesEncryptedWithInjectedHeaders)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, IsEncryptedHeadersCached(eMEDIATYPE_VIDEO))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_))
		.WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	MediaCodecInfo codecInfo(GST_FORMAT_VIDEO_ES_H264);
	codecInfo.mIsEncrypted = false;

	p_aamp->SetStreamCaps(eMEDIATYPE_VIDEO, std::move(codecInfo));

	MediaCodecInfo updated = p_aamp->GetMediaCodecInfo(eMEDIATYPE_VIDEO);
	EXPECT_TRUE(updated.mIsEncrypted);
}

/**
 * @test PrivAampTests::SetStreamCapsKeepsClearWhenHeadersNotInjected
 * @brief Verify that clear codec caps remain clear when the cached-header guard is false for the specific media type.
 */
TEST_F(PrivAampTests, SetStreamCapsKeepsClearWhenHeadersNotInjected)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, IsEncryptedHeadersCached(eMEDIATYPE_VIDEO))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_))
		.WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	MediaCodecInfo codecInfo(GST_FORMAT_VIDEO_ES_H264);
	codecInfo.mIsEncrypted = false;

	p_aamp->SetStreamCaps(eMEDIATYPE_VIDEO, std::move(codecInfo));

	MediaCodecInfo updated = p_aamp->GetMediaCodecInfo(eMEDIATYPE_VIDEO);
	EXPECT_FALSE(updated.mIsEncrypted);
}

/**
 * @test PrivAampTests::SetStreamCapsPerTrackEncryptedVideoClearAudio
 * @brief Verify that when only video has encrypted headers cached, video is forced encrypted but audio remains clear.
 */
TEST_F(PrivAampTests, SetStreamCapsPerTrackEncryptedVideoClearAudio)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_))
		.WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	// Video has encrypted headers, audio does not
	EXPECT_CALL(*g_mockAampStreamSinkManager, IsEncryptedHeadersCached(eMEDIATYPE_VIDEO))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, IsEncryptedHeadersCached(eMEDIATYPE_AUDIO))
		.WillRepeatedly(Return(false));

	// Test video - should be forced encrypted
	MediaCodecInfo videoCodecInfo(GST_FORMAT_VIDEO_ES_H264);
	videoCodecInfo.mIsEncrypted = false;
	p_aamp->SetStreamCaps(eMEDIATYPE_VIDEO, std::move(videoCodecInfo));
	MediaCodecInfo updatedVideo = p_aamp->GetMediaCodecInfo(eMEDIATYPE_VIDEO);
	EXPECT_TRUE(updatedVideo.mIsEncrypted);

	// Test audio - should remain clear
	MediaCodecInfo audioCodecInfo(GST_FORMAT_AUDIO_ES_AAC);
	audioCodecInfo.mIsEncrypted = false;
	p_aamp->SetStreamCaps(eMEDIATYPE_AUDIO, std::move(audioCodecInfo));
	MediaCodecInfo updatedAudio = p_aamp->GetMediaCodecInfo(eMEDIATYPE_AUDIO);
	EXPECT_FALSE(updatedAudio.mIsEncrypted);
}

/**
 * @test PrivAampTests::SetStreamCapsPerTrackEncryptedAudioClearVideo
 * @brief Verify that when only audio has encrypted headers cached, audio is forced encrypted but video remains clear.
 */
TEST_F(PrivAampTests, SetStreamCapsPerTrackEncryptedAudioClearVideo)
{
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampStreamSinkManager, GetStreamSink(_))
		.WillRepeatedly(Return(g_mockAampGstPlayer.get()));

	// Audio has encrypted headers, video does not
	EXPECT_CALL(*g_mockAampStreamSinkManager, IsEncryptedHeadersCached(eMEDIATYPE_VIDEO))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampStreamSinkManager, IsEncryptedHeadersCached(eMEDIATYPE_AUDIO))
		.WillRepeatedly(Return(true));

	// Test video - should remain clear
	MediaCodecInfo videoCodecInfo(GST_FORMAT_VIDEO_ES_H264);
	videoCodecInfo.mIsEncrypted = false;
	p_aamp->SetStreamCaps(eMEDIATYPE_VIDEO, std::move(videoCodecInfo));
	MediaCodecInfo updatedVideo = p_aamp->GetMediaCodecInfo(eMEDIATYPE_VIDEO);
	EXPECT_FALSE(updatedVideo.mIsEncrypted);

	// Test audio - should be forced encrypted
	MediaCodecInfo audioCodecInfo(GST_FORMAT_AUDIO_ES_AAC);
	audioCodecInfo.mIsEncrypted = false;
	p_aamp->SetStreamCaps(eMEDIATYPE_AUDIO, std::move(audioCodecInfo));
	MediaCodecInfo updatedAudio = p_aamp->GetMediaCodecInfo(eMEDIATYPE_AUDIO);
	EXPECT_TRUE(updatedAudio.mIsEncrypted);
}

TEST_F(PrivAampTests,VerifyPausedBehavior)
{
        StreamAbstractionAAMP_MPD *streamAbstractionMpd = new StreamAbstractionAAMP_MPD(p_aamp, 0, 1, nullptr);     
        p_aamp->mpStreamAbstractionAAMP = streamAbstractionMpd;
        p_aamp->mSinkPaused=true;
        p_aamp->rate=1;
        p_aamp->mPausedBehavior = ePAUSED_BEHAVIOR_AUTOPLAY_DEFER;
        p_aamp->UpdateCullingState(232.123);
        EXPECT_TRUE(p_aamp->mSeekFromPausedState);
        p_aamp->mPausedBehavior = ePAUSED_BEHAVIOR_AUTOPLAY_IMMEDIATE;
        p_aamp->Tune("sampleUrl",false,NULL,true,false,NULL,true,NULL,0, session_id,NULL);
        EXPECT_FALSE(p_aamp->mSeekFromPausedState);
}

// Validates that low bandwidth timeout is enabled if the video is not at the lowest profile
TEST_F(PrivAampTests, GetFileTest_EnableLowBWTimeoutOnNotLowestProfile)
{
	std::string effectiveUrl;
	std::vector<uint8_t> gBuff{};
	AampMediaType mType = eMEDIATYPE_VIDEO;
	const int lowBWTimeoutValue = 2; // 2 seconds

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_VIDEO] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_VIDEO] = 2000; // 2000ms timeout

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));

	// By default lets, return 2s for lowBWTimeout
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_CurlDownloadLowBWTimeout)).WillRepeatedly(Return(lowBWTimeoutValue));
	// Set IsCurrentProfileLowest to false
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, IsCurrentProfileLowest()).WillOnce(Return(false));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr( mCurlEasyHandle, CURLOPT_PROGRESSDATA, _))
		.WillOnce(Invoke([lowBWTimeoutValue](void* handle, CURLoption option, const void* param) -> CURLcode {
			const CurlCallbackContext* ctx = static_cast<const CurlCallbackContext*>(param);
			EXPECT_EQ(ctx->lowBWTimeout, lowBWTimeoutValue);
			return CURLE_OK;
		}));

	int http_error{-1};
	p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error);
}

// Validates that low bandwidth timeout is disabled if the video is at the lowest profile
TEST_F(PrivAampTests, GetFileTest_DisableLowBWTimeoutOnLowestProfile)
{
	std::string effectiveUrl;
	std::vector<uint8_t> gBuff{};
	AampMediaType mType = eMEDIATYPE_VIDEO;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_VIDEO] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_VIDEO] = 2000; // 2000ms timeout

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long( mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));

	// By default lets, return 2s for lowBWTimeout
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_CurlDownloadLowBWTimeout)).WillRepeatedly(Return(2));
	// Set IsCurrentProfileLowest to true
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, IsCurrentProfileLowest()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr( mCurlEasyHandle, CURLOPT_PROGRESSDATA, _))
		.WillOnce(Invoke([](void* handle, CURLoption option, const void* param) -> CURLcode {
			const CurlCallbackContext* ctx = static_cast<const CurlCallbackContext*>(param);
			EXPECT_EQ(ctx->lowBWTimeout, 0);
			return CURLE_OK;
		}));

	int http_error{-1};
	p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error);
}

/**
 * @brief Capture the shared callback data pointer configured by GetFile.
 */
struct GetFileCallbackDataCapture
{
	const void *sharedData = nullptr;
	bool sawWriteData = false;
	bool sawHeaderData = false;
	bool sawProgressData = false;
	bool allCallbackDataMatches = true;

	void Capture(CURLoption option, const void *data)
	{
		switch (option)
		{
			case CURLOPT_WRITEDATA:
				sawWriteData = true;
				break;
			case CURLOPT_HEADERDATA:
				sawHeaderData = true;
				break;
			case CURLOPT_PROGRESSDATA:
				sawProgressData = true;
				break;
			default:
				return;
		}

		if (!data)
		{
			allCallbackDataMatches = false;
		}
		if (!sharedData)
		{
			sharedData = data;
		}
		else if (sharedData != data)
		{
			allCallbackDataMatches = false;
		}
	}

	CurlCallbackContext *GetContext() const
	{
		return const_cast<CurlCallbackContext *>(
			static_cast<const CurlCallbackContext *>(sharedData));
	}
};

static void SetUpGetFileAudioTest(PrivateInstanceAAMP *aamp, CURL *curlHandle)
{
	// These GetFile tests deliberately do not assert the http_error output. In L1 the fakes report a
	// connect time of 0 and IsCurlTimeoutFailure() is always true, so GetFile ends up mapping the final
	// code to OPERATION_TIMEOUT_CONNECTIVITY_AAMP whatever the attempt returned. They assert the return
	// value, the number of curl_easy_perform calls and the shared context state instead.
	aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	aamp->EnableDownloads();
	aamp->curl[eCURLINSTANCE_AUDIO] = curlHandle;
	aamp->curlDLTimeout[eCURLINSTANCE_AUDIO] = 2000;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_)))
		.WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_)))
		.WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_)))
		.WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str(curlHandle, _, _))
		.WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(curlHandle, _, _))
		.WillRepeatedly(Return(CURLE_OK));
}

/**
 * @brief Verify GetFile registers one non-null context for all curl callbacks.
 */
TEST_F(PrivAampTests, GetFileTest_UsesSharedContextForCurlCallbacks)
{
	SetUpGetFileAudioTest(p_aamp, mCurlEasyHandle);

	std::vector<uint8_t> buffer;
	GetFileCallbackDataCapture callbackData;
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _))
		.WillRepeatedly(Invoke([&callbackData](CURL *, CURLoption option, const void *data) {
			callbackData.Capture(option, data);
			return CURLE_OK;
		}));
	EXPECT_CALL(*g_mockCurl, curl_easy_perform(mCurlEasyHandle))
		.WillOnce(Invoke([&buffer](CURL *) {
			buffer.push_back(0x41);
			return CURLE_OK;
		}));
	EXPECT_CALL(*g_mockAampCurlStore, GetCurlResponseCode(mCurlEasyHandle))
		.WillOnce(Return(200));

	std::string effectiveUrl;
	int http_error{-1};
	const bool result = p_aamp->GetFile("https://example.com/audio", eMEDIATYPE_AUDIO,
		buffer, effectiveUrl, http_error, nullptr, nullptr, eCURLINSTANCE_AUDIO);

	EXPECT_TRUE(result);
	EXPECT_TRUE(callbackData.sawWriteData);
	EXPECT_TRUE(callbackData.sawHeaderData);
	EXPECT_TRUE(callbackData.sawProgressData);
	EXPECT_TRUE(callbackData.allCallbackDataMatches);
}

/**
 * @brief Verify a stalled audio attempt retries with clean shared progress state.
 */
TEST_F(PrivAampTests, GetFileTest_StallRetryResetsSharedProgressContext)
{
	SetUpGetFileAudioTest(p_aamp, mCurlEasyHandle);

	GetFileCallbackDataCapture callbackData;
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _))
		.WillRepeatedly(Invoke([&callbackData](CURL *, CURLoption option, const void *data) {
			callbackData.Capture(option, data);
			return CURLE_OK;
		}));
	EXPECT_CALL(*g_mockAampCurlStore, GetCurlResponseCode(mCurlEasyHandle))
		.WillOnce(Return(200));

	std::vector<uint8_t> buffer;
	int performCalls = 0;
	int firstProgressResult = 0;
	bool retryStateWasClean = false;
	EXPECT_CALL(*g_mockCurl, curl_easy_perform(mCurlEasyHandle))
		.Times(2)
		.WillOnce(Invoke([&](CURL *) {
			++performCalls;
			CurlCallbackContext *context = callbackData.GetContext();
			EXPECT_NE(context, nullptr);
			if (!context)
			{
				return CURLE_ABORTED_BY_CALLBACK;
			}

			context->stallTimeout = 1;
			context->downloadSize = 16.0;
			context->downloadUpdatedTime = NOW_STEADY_TS_MS - 2000;
			firstProgressResult = p_aamp->HandleSSLProgressCallback(
				context, 16.0, 16.0, 0.0, 0.0);
			EXPECT_EQ(firstProgressResult, 1);
			EXPECT_EQ(context->abortReason, eCURL_ABORT_REASON_STALL_TIMEDOUT);

			context->downloadNow = 123.0;
			context->downloadNowUpdatedTime = NOW_STEADY_TS_MS - 1000;
			context->dlStarted = false;
			return CURLE_ABORTED_BY_CALLBACK;
		}))
		.WillOnce(Invoke([&](CURL *) {
			++performCalls;
			CurlCallbackContext *context = callbackData.GetContext();
			EXPECT_NE(context, nullptr);
			if (!context)
			{
				return CURLE_WRITE_ERROR;
			}

			retryStateWasClean =
				context->abortReason == eCURL_ABORT_REASON_NONE &&
				context->downloadSize == -1.0 &&
				context->downloadUpdatedTime == -1 &&
				context->downloadNow == -1.0 &&
				context->downloadNowUpdatedTime == -1 &&
				context->dlStarted;
			buffer.push_back(0x41);
			return CURLE_OK;
		}));

	std::string effectiveUrl;
	int http_error{-1};
	const bool result = p_aamp->GetFile("https://example.com/audio", eMEDIATYPE_AUDIO,
		buffer, effectiveUrl, http_error, nullptr, nullptr, eCURLINSTANCE_AUDIO);

	EXPECT_TRUE(result);
	EXPECT_EQ(performCalls, 2);
	EXPECT_EQ(firstProgressResult, 1);
	EXPECT_TRUE(retryStateWasClean);
}

/**
 * @brief Preserve a write-callback error instead of retrying it as a progress timeout.
 */
TEST_F(PrivAampTests, GetFileTest_PreservesWriteCallbackFailureWithoutRetry)
{
	SetUpGetFileAudioTest(p_aamp, mCurlEasyHandle);

	GetFileCallbackDataCapture callbackData;
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _))
		.WillRepeatedly(Invoke([&callbackData](CURL *, CURLoption option, const void *data) {
			callbackData.Capture(option, data);
			return CURLE_OK;
		}));

	int performCalls = 0;
	EXPECT_CALL(*g_mockCurl, curl_easy_perform(mCurlEasyHandle))
		.Times(1)
		.WillOnce(Invoke([&](CURL *) {
			++performCalls;
			CurlCallbackContext *context = callbackData.GetContext();
			EXPECT_NE(context, nullptr);
			if (context)
			{
				context->abortReason = eCURL_ABORT_REASON_CHUNKED_PARSER_ERROR;
			}
			return CURLE_WRITE_ERROR;
		}));

	std::vector<uint8_t> buffer;
	std::string effectiveUrl;
	int http_error{-1};
	const bool result = p_aamp->GetFile("https://example.com/audio", eMEDIATYPE_AUDIO,
		buffer, effectiveUrl, http_error, nullptr, nullptr, eCURLINSTANCE_AUDIO);

	// Not retried: with the fakes every code is a "timeout", so a retry would show up as extra perform calls
	EXPECT_FALSE(result);
	EXPECT_EQ(performCalls, 1);
}

/**
 * @brief Treat a stall after chunk injection as partial success without replaying chunks.
 */
TEST_F(PrivAampTests, GetFileTest_StallAfterChunkInjectionReturnsPartialSuccess)
{
	SetUpGetFileAudioTest(p_aamp, mCurlEasyHandle);

	GetFileCallbackDataCapture callbackData;
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _))
		.WillRepeatedly(Invoke([&callbackData](CURL *, CURLoption option, const void *data) {
			callbackData.Capture(option, data);
			return CURLE_OK;
		}));

	int performCalls = 0;
	int progressResult = 0;
	EXPECT_CALL(*g_mockCurl, curl_easy_perform(mCurlEasyHandle))
		.Times(1)
		.WillOnce(Invoke([&](CURL *) {
			++performCalls;
			CurlCallbackContext *context = callbackData.GetContext();
			EXPECT_NE(context, nullptr);
			if (!context)
			{
				return CURLE_ABORTED_BY_CALLBACK;
			}

			context->stallTimeout = 1;
			context->downloadSize = 8.0;
			context->downloadUpdatedTime = NOW_STEADY_TS_MS - 2000;
			progressResult = p_aamp->HandleSSLProgressCallback(
				context, 8.0, 8.0, 0.0, 0.0);
			EXPECT_EQ(progressResult, 1);
			EXPECT_EQ(context->abortReason, eCURL_ABORT_REASON_STALL_TIMEDOUT);

			context->chunkInjectionUsed = true;
			context->bufferOffset = 1;
			context->buffer.push_back(0x42);
			return CURLE_ABORTED_BY_CALLBACK;
		}));

	std::vector<uint8_t> buffer;
	std::string effectiveUrl;
	int http_error{-1};
	const bool result = p_aamp->GetFile("https://example.com/audio", eMEDIATYPE_AUDIO,
		buffer, effectiveUrl, http_error, nullptr, nullptr, eCURLINSTANCE_AUDIO);

	EXPECT_TRUE(result);
	EXPECT_EQ(performCalls, 1);
	EXPECT_EQ(progressResult, 1);
	EXPECT_EQ(buffer.size(), 1u);
}

/**
 * @brief Prepare a video download context that is past its low bandwidth timeout.
 * @param setupMs Time from request start to the first body byte (DNS, TCP, TLS, TTFB)
 * @param transferMs Time since the first body byte
 */
static void SetUpLowBWContext(CurlCallbackContext &context, long long setupMs, long long transferMs)
{
	const long long now = NOW_STEADY_TS_MS;
	context.mediaType = eMEDIATYPE_VIDEO;
	context.lowBWTimeout = 4;
	context.fragmentDurationMs = 2000;
	context.firstDataBytes = 1000;
	context.dataTransferStartTime = now - transferMs;
	context.downloadStartTime = now - transferMs - setupMs;
}

/**
 * @brief A slow request setup followed by a fast payload must not be projected as a slow download.
 */
TEST_F(PrivAampTests, HandleSSLProgressCallback_LowBW_SlowSetupFastPayload_DoesNotAbort)
{
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mNetworkTimeoutMs = 10000;
	std::vector<uint8_t> buffer;
	CurlCallbackContext context(p_aamp, buffer);
	SetUpLowBWContext(context, 4900, 100);

	// Including the setup time, 40% in 5s projects 12.5s > 10s; the payload alone needs ~0.15s more
	EXPECT_EQ(p_aamp->HandleSSLProgressCallback(&context, 100000.0, 40000.0, 0.0, 0.0), 0);
	EXPECT_EQ(context.abortReason, eCURL_ABORT_REASON_NONE);
	EXPECT_EQ(p_aamp->mBailoutBandwidth.load(), 0);
}

/**
 * @brief A slow payload projected past the network timeout bails out and records the bail out bandwidth.
 */
TEST_F(PrivAampTests, HandleSSLProgressCallback_LowBW_SlowPayload_AbortsWithBailoutBandwidth)
{
	p_aamp->mDownloadsEnabled = true;
	p_aamp->mNetworkTimeoutMs = 10000;
	std::vector<uint8_t> buffer;
	CurlCallbackContext context(p_aamp, buffer);
	SetUpLowBWContext(context, 500, 4000);

	// payload 9000 bytes in 4s = 18kbps; remaining 90000 bytes need 40s
	EXPECT_EQ(p_aamp->HandleSSLProgressCallback(&context, 100000.0, 10000.0, 0.0, 0.0), 1);
	EXPECT_EQ(context.abortReason, eCURL_ABORT_REASON_LOW_BANDWIDTH_TIMEDOUT);
	// The retry pays the setup time again: 18kbps * (2000 - 500) / 2000, whatever the video buffer level
	EXPECT_NEAR((double)p_aamp->mBailoutBandwidth.load(), 13500.0, 500.0);
}

/**
 * @brief Prepare LL-DASH state for the low bandwidth check of a download without content length.
 */
static void SetUpLowBWLLDash(TestablePrivateInstanceAAMP *aamp, MediaStreamContext *videoContext)
{
	AampLLDashServiceData llData;
	llData.lowLatencyMode = true;
	aamp->SetLLDashServiceData(llData);
	aamp->mDownloadsEnabled = true;
	aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	aamp->mMediaFormat = eMEDIAFORMAT_DASH;
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, GetMediaTrack(eTRACK_VIDEO))
		.WillRepeatedly(Return(videoContext));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
		.WillRepeatedly(Return(50));
}

/**
 * @brief LL-DASH payload at 60% of the profile bitrate is not a really slow download.
 */
TEST_F(PrivAampTests, HandleSSLProgressCallback_LowBW_LLDashModeratePayload_DoesNotAbort)
{
	SetUpLowBWLLDash(p_aamp, mVideoStreamContext);
	std::vector<uint8_t> buffer;
	CurlCallbackContext context(p_aamp, buffer);
	SetUpLowBWContext(context, 2000, 2000);
	context.profileBps = 4000000;

	// payload 600000 bytes in 2s = 2.4Mbps, 60% of the profile
	EXPECT_EQ(p_aamp->HandleSSLProgressCallback(&context, 0.0, 601000.0, 0.0, 0.0), 0);
	EXPECT_EQ(context.abortReason, eCURL_ABORT_REASON_NONE);
	p_aamp->mpStreamAbstractionAAMP = nullptr;
}

/**
 * @brief LL-DASH payload below earlyAbortProfileBandwidthPercent of the profile bitrate bails out.
 */
TEST_F(PrivAampTests, HandleSSLProgressCallback_LowBW_LLDashSlowPayload_Aborts)
{
	SetUpLowBWLLDash(p_aamp, mVideoStreamContext);
	std::vector<uint8_t> buffer;
	CurlCallbackContext context(p_aamp, buffer);
	SetUpLowBWContext(context, 2000, 2000);
	context.profileBps = 4000000;

	// payload 250000 bytes in 2s = 1Mbps, 25% of the profile
	EXPECT_EQ(p_aamp->HandleSSLProgressCallback(&context, 0.0, 251000.0, 0.0, 0.0), 1);
	EXPECT_EQ(context.abortReason, eCURL_ABORT_REASON_LOW_BANDWIDTH_TIMEDOUT);
	// setup time equals the fragment duration, so the retry needs the lowest profile
	EXPECT_EQ(p_aamp->mBailoutBandwidth.load(), 1);
	p_aamp->mpStreamAbstractionAAMP = nullptr;
}

#if defined(CURL_HTTP_VERSION_3ONLY) || defined(AAMP_HTTP3_SUPPORTED)

/**
 * @brief Verify CURLOPT_HTTP_VERSION is set to HTTP/3 for video fragments when enabled
 */
TEST_F(PrivAampTests, GetFileTest_HTTP3EnabledSetsHTTP3ForVideoFragment)
{
	std::string effectiveUrl;
	std::vector<uint8_t> gBuff{};
	AampMediaType mType = eMEDIATYPE_VIDEO;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_VIDEO] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_VIDEO] = 2000;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));

	// Catch-all for other bool configs, then enable HTTP/3
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableHTTP3)).WillRepeatedly(Return(true));

	// Expect CURLOPT_HTTP_VERSION set to CURL_HTTP_VERSION_3ONLY
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_3ONLY))
		.Times(1)
		.WillOnce(Return(CURLE_OK));

	int http_error{-1};
	p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error);
}

/**
 * @brief Verify CURLOPT_HTTP_VERSION is set to HTTP/3 for manifest downloads when enabled
 */
TEST_F(PrivAampTests, GetFileTest_HTTP3EnabledSetsHTTP3ForManifest)
{
	std::string effectiveUrl;
	std::vector<uint8_t> gBuff{};
	AampMediaType mType = eMEDIATYPE_MANIFEST;

	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_MANIFEST_MAIN] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_MANIFEST_MAIN] = 2000;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableHTTP3)).WillRepeatedly(Return(true));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_3ONLY))
		.Times(1)
		.WillOnce(Return(CURLE_OK));

	int http_error{-1};
	p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error,
		NULL, NULL, eCURLINSTANCE_MANIFEST_MAIN);
}

/**
 * @brief Verify CURLOPT_HTTP_VERSION is NOT set to HTTP/3 for DRM licence downloads
 */
TEST_F(PrivAampTests, GetFileTest_HTTP3EnabledDoesNotApplyToLicence)
{
	std::string effectiveUrl;
	std::vector<uint8_t> gBuff{};
	AampMediaType mType = eMEDIATYPE_LICENCE;

	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_VIDEO] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_VIDEO] = 2000;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableHTTP3)).WillRepeatedly(Return(true));

	// HTTP/3 should NOT be set for licence type
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_3ONLY))
		.Times(0);

	int http_error{-1};
	p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error);
}

/**
 * @brief Verify CURLOPT_HTTP_VERSION is set to HTTP/3 for audio fragments when enabled
 */
TEST_F(PrivAampTests, GetFileTest_HTTP3EnabledSetsHTTP3ForAudioFragment)
{
	std::string effectiveUrl;
	std::vector<uint8_t> gBuff{};
	AampMediaType mType = eMEDIATYPE_AUDIO;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_AUDIO] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_AUDIO] = 2000;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableHTTP3)).WillRepeatedly(Return(true));

	// Expect CURLOPT_HTTP_VERSION set to CURL_HTTP_VERSION_3ONLY for audio
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_3ONLY))
		.Times(1)
		.WillOnce(Return(CURLE_OK));

	int http_error{-1};
	p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error,
		NULL, NULL, eCURLINSTANCE_AUDIO);
}

/**
 * @brief Verify HTTP/3 is not applied when config is disabled (default)
 */
TEST_F(PrivAampTests, GetFileTest_HTTP3DisabledDoesNotSetHTTPVersion)
{
	std::string effectiveUrl;
	std::vector<uint8_t> gBuff{};
	AampMediaType mType = eMEDIATYPE_VIDEO;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_VIDEO] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_VIDEO] = 2000;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));

	// HTTP/3 is NOT enabled
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));

	// CURLOPT_HTTP_VERSION should NOT be set to HTTP/3
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_3ONLY))
		.Times(0);

	int http_error{-1};
	p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error);
}

/**
 * @brief Verify HTTP/3 applies to subtitle downloads (subtitle is not excluded like licence)
 */
TEST_F(PrivAampTests, GetFileTest_HTTP3EnabledAppliesToSubtitle)
{
	std::string effectiveUrl;
	std::vector<uint8_t> gBuff{};
	AampMediaType mType = eMEDIATYPE_SUBTITLE;

	p_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	p_aamp->EnableDownloads();

	p_aamp->curl[eCURLINSTANCE_SUBTITLE] = mCurlEasyHandle;
	p_aamp->curlDLTimeout[eCURLINSTANCE_SUBTITLE] = 2000;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingInt>(_))).WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingFloat>(_))).WillRepeatedly(Return(0.0));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(Matcher<AAMPConfigSettingString>(_))).WillRepeatedly(Return(""));

	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_ptr(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_str(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, _, _)).WillRepeatedly(Return(CURLE_OK));

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableHTTP3)).WillRepeatedly(Return(true));

	// Subtitle is not licence, so HTTP/3 should be applied
	EXPECT_CALL(*g_mockCurl, curl_easy_setopt_long(mCurlEasyHandle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_3ONLY))
		.Times(1)
		.WillOnce(Return(CURLE_OK));

	int http_error{-1};
	p_aamp->GetFile("remoteurl", mType, gBuff, effectiveUrl, http_error,
		NULL, NULL, eCURLINSTANCE_SUBTITLE);
}
#endif // CURL_HTTP_VERSION_3ONLY || AAMP_HTTP3_SUPPORTED

// Pass null pointer as CurlCallbackContext and abort should be false
TEST_F(PrivAampPrivTests, CheckForChunkEarlyAbort_Test1)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.Times(0);
	EXPECT_FALSE(testp_aamp->CallCheckForChunkEarlyAbort(nullptr));
}

// Pass CurlCallbackContext with dataTransferTime = -1 or earlyAbortEnabled = false
TEST_F(PrivAampPrivTests, CheckForChunkEarlyAbort_Test2)
{
	std::vector<uint8_t> buffer;
	CurlCallbackContext context(aamp, buffer);
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.Times(0);

	context.dataTransferStartTime = -1;
	context.earlyAbortEnabled = true;
	EXPECT_FALSE(testp_aamp->CallCheckForChunkEarlyAbort(&context));

	context.dataTransferStartTime = 10000;
	context.earlyAbortEnabled = false;
	EXPECT_FALSE(testp_aamp->CallCheckForChunkEarlyAbort(&context));
	// Can't simulate dataTransferTime = 0, since we are using NOW_STEADY_TS_MS which is not mockable
}

// Pass valid CurlCallbackContext with profileBps = 0 or coeff = 0
TEST_F(PrivAampPrivTests, CheckForChunkEarlyAbort_Test3)
{
	std::vector<uint8_t> buffer;
	CurlCallbackContext context(aamp, buffer);
	const uint8_t testData[] = "dummy data";
	constexpr size_t testDataLen = sizeof(testData) - 1; // Exclude null terminator
	context.buffer.assign(testData, testData + testDataLen);
	context.earlyAbortEnabled = true;
	context.profileBps = 0;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.WillOnce(Return(80)); // 80% as profileBps coefficient
	// 10ms - shorter time reduces sensitivity to scheduling jitter
	context.dataTransferStartTime = NOW_STEADY_TS_MS - 10;
	EXPECT_FALSE(testp_aamp->CallCheckForChunkEarlyAbort(&context));

	context.profileBps = 10000;
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.WillOnce(Return(0)); // 0% as profileBps coefficient
	// 10ms - shorter time reduces sensitivity to scheduling jitter
	context.dataTransferStartTime = NOW_STEADY_TS_MS - 10;
	EXPECT_FALSE(testp_aamp->CallCheckForChunkEarlyAbort(&context));
}

// Pass valid CurlCallbackContext with different params
TEST_F(PrivAampPrivTests, CheckForChunkEarlyAbort_Test4)
{
	std::vector<uint8_t> buffer;
	CurlCallbackContext context(aamp, buffer);
	const uint8_t testData[] = "dummy data";
	constexpr size_t testDataLen = sizeof(testData) - 1; // Exclude null terminator
	context.buffer.assign(testData, testData + testDataLen);
	context.earlyAbortEnabled = true;
	context.profileBps = 12000;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.WillOnce(Return(80)); // 80% as profileBps coefficient
	// 10ms - shorter time reduces sensitivity to scheduling jitter
	context.dataTransferStartTime = NOW_STEADY_TS_MS - 10;
	// bps = 8000bps (10bytes * 8000 / 10ms) and profileBps*coeff = 9600bps
	EXPECT_TRUE(testp_aamp->CallCheckForChunkEarlyAbort(&context));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.WillOnce(Return(50)); // 50% as profileBps coefficient
	// 10ms - shorter time reduces sensitivity to scheduling jitter
	context.dataTransferStartTime = NOW_STEADY_TS_MS - 10;
	// bps = 8000bps (10bytes * 8000 / 10ms) and profileBps*coeff = 6000bps
	EXPECT_FALSE(testp_aamp->CallCheckForChunkEarlyAbort(&context));
}

// The first body block arrives at dataTransferStartTime, so it gives no evidence of the transfer speed
TEST_F(PrivAampPrivTests, CheckForChunkEarlyAbort_NoDataAfterFirstBlock_DoesNotAbort)
{
	std::vector<uint8_t> buffer(1000, 0);
	CurlCallbackContext context(aamp, buffer);
	context.earlyAbortEnabled = true;
	context.profileBps = 100000000;
	context.firstDataBytes = buffer.size();
	context.dataTransferStartTime = NOW_STEADY_TS_MS - 100;
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.Times(0);

	EXPECT_FALSE(testp_aamp->CallCheckForChunkEarlyAbort(&context));
	EXPECT_EQ(testp_aamp->mBailoutBandwidth.load(), 0);
}

// The request setup time before the first byte must not lower the measured speed
TEST_F(PrivAampPrivTests, CheckForChunkEarlyAbort_SlowSetupFastPayload_DoesNotAbort)
{
	std::vector<uint8_t> buffer(10000, 0);
	CurlCallbackContext context(aamp, buffer);
	context.earlyAbortEnabled = true;
	context.profileBps = 1000000;
	context.firstDataBytes = 1000;
	context.downloadStartTime = NOW_STEADY_TS_MS - 3000; // 2.9s DNS/TCP/TLS/TTFB
	context.dataTransferStartTime = NOW_STEADY_TS_MS - 100;
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.WillOnce(Return(50));

	// payload 9000 bytes in ~100ms = ~720kbps, above 50% of 1Mbps
	EXPECT_FALSE(testp_aamp->CallCheckForChunkEarlyAbort(&context));
	EXPECT_EQ(testp_aamp->mBailoutBandwidth.load(), 0);
}

// On a bail out, the retry pays the setup time again; the bail out bandwidth is reduced by its share of the fragment duration
TEST_F(PrivAampPrivTests, CheckForChunkEarlyAbort_Abort_RecordsBailoutBandwidthForRetry)
{
	std::vector<uint8_t> buffer(1010, 0);
	CurlCallbackContext context(aamp, buffer);
	context.earlyAbortEnabled = true;
	context.profileBps = 1000000;
	context.firstDataBytes = 10;
	context.fragmentDurationMs = 2000;
	const long long now = NOW_STEADY_TS_MS;
	context.dataTransferStartTime = now - 100;
	context.downloadStartTime = now - 600; // 500ms setup, 25% of the fragment duration
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.WillOnce(Return(50));

	// payload 1000 bytes in ~100ms = ~80kbps, below 50% of 1Mbps
	EXPECT_TRUE(testp_aamp->CallCheckForChunkEarlyAbort(&context));
	// 80kbps * (2000 - 500) / 2000 = 60kbps, whatever the video buffer level; tolerance for the elapsed time growing while the test runs
	EXPECT_NEAR((double)testp_aamp->mBailoutBandwidth.load(), 60000.0, 6000.0);
}

// When the setup time alone exceeds the fragment duration, the bail out bandwidth selects the lowest profile
TEST_F(PrivAampPrivTests, CheckForChunkEarlyAbort_SetupLongerThanFragment_BailoutBandwidthMinimal)
{
	std::vector<uint8_t> buffer(1010, 0);
	CurlCallbackContext context(aamp, buffer);
	context.earlyAbortEnabled = true;
	context.profileBps = 1000000;
	context.firstDataBytes = 10;
	context.fragmentDurationMs = 2000;
	const long long now = NOW_STEADY_TS_MS;
	context.dataTransferStartTime = now - 100;
	context.downloadStartTime = now - 3100;
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_EarlyAbortProfileBandwidthPercent))
			.WillOnce(Return(50));

	EXPECT_TRUE(testp_aamp->CallCheckForChunkEarlyAbort(&context));
	EXPECT_EQ(testp_aamp->mBailoutBandwidth.load(), 1);
}

// Test parameters structure for GetStreamFormat tests
struct GetStreamFormatTestParams {
	double rate;
	bool hasTsbInjection;
	bool useRialtoSink;
	StreamOutputFormat mockPrimary;
	StreamOutputFormat mockAudio;
	StreamOutputFormat mockSubtitle;
	StreamOutputFormat expectedPrimary;
	StreamOutputFormat expectedAudio;
	StreamOutputFormat expectedSubtitle;

	// For test name generation
	std::string ToString() const
	{
		std::stringstream ss;
		ss << "Rate" << rate
		   << "_HasTsbInjection" << hasTsbInjection
		   << "_UseRialtoSink" << useRialtoSink;
		return ss.str();
	}
};


/**
 * @brief Validate UpdatePersistBandwidth updates ABR statics when enabled.
 */
TEST_F(PrivAampTests, UpdatePersistBandwidth_ConfigEnabledAndPlayEnabled_UpdatesAbrStatics)
{
	ABRManager::setPersistBandwidth(0, 0);

	ON_CALL(*g_mockAampConfig, IsConfigSet(_)).WillByDefault(Return(false));
	ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_PersistLowNetworkBandwidth))
		.WillByDefault(Return(true));

	EXPECT_CALL(*g_mockAampUtils, aamp_GetCurrentTimeMS())
		.WillOnce(Return(1234));

	p_aamp->mbPlayEnabled = true;
	p_aamp->UpdatePersistBandwidth(5000);

	auto data = ABRManager::getPersistBandwidth();
	EXPECT_EQ(data.bandwidth, 5000);
	EXPECT_EQ(data.updatedTimeMs, 1234);
}

/**
 * @brief Validate UpdatePersistBandwidth does nothing when config disabled.
 */
TEST_F(PrivAampTests, UpdatePersistBandwidth_ConfigDisabled_DoesNotUpdateAbrStatics)
{
	ABRManager::setPersistBandwidth(123, 999);

	ON_CALL(*g_mockAampConfig, IsConfigSet(_)).WillByDefault(Return(false));
	ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_PersistLowNetworkBandwidth))
		.WillByDefault(Return(false));
	ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_PersistHighNetworkBandwidth))
		.WillByDefault(Return(false));

	EXPECT_CALL(*g_mockAampUtils, aamp_GetCurrentTimeMS()).Times(0);

	p_aamp->mbPlayEnabled = true;
	p_aamp->UpdatePersistBandwidth(5000);

	auto data = ABRManager::getPersistBandwidth();
	EXPECT_EQ(data.bandwidth, 123);
	EXPECT_EQ(data.updatedTimeMs, 999);
}

/**
 * @brief Validate UpdatePersistBandwidth does nothing when playback disabled.
 */
TEST_F(PrivAampTests, UpdatePersistBandwidth_PlaybackDisabled_DoesNotUpdateAbrStatics)
{
	ABRManager::setPersistBandwidth(123, 999);

	ON_CALL(*g_mockAampConfig, IsConfigSet(_)).WillByDefault(Return(false));
	ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_PersistLowNetworkBandwidth))
		.WillByDefault(Return(true));

	EXPECT_CALL(*g_mockAampUtils, aamp_GetCurrentTimeMS()).Times(0);

	p_aamp->mbPlayEnabled = false;
	p_aamp->UpdatePersistBandwidth(5000);

	auto data = ABRManager::getPersistBandwidth();
	EXPECT_EQ(data.bandwidth, 123);
	EXPECT_EQ(data.updatedTimeMs, 999);
}

/**
 * @brief Validate the fix in detach().
 */

TEST_F(PrivAampTests, DetachFlushesAndBlocksAsyncEvents)
{
	// Simulate async event sent before detach (crash scenario)
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(_, AAMP_EVENT_ASYNC_MODE)).Times(1);
	p_aamp->SendEvent(std::make_shared<AAMPEventObject>(AAMP_EVENT_TUNED, "test-session"), AAMP_EVENT_ASYNC_MODE);

	EXPECT_CALL(*g_mockAampEventManager, FlushPendingEvents()).Times(1);
	p_aamp->detach();

	// After detach, sync events should not be called
	EXPECT_CALL(*g_mockAampEventManager, SendEvent(_, AAMP_EVENT_SYNC_MODE)).Times(0);
	std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

/**
 * @brief Validate UpdatePersistBandwidth does nothing when bandwidth invalid.
 */
TEST_F(PrivAampTests, UpdatePersistBandwidth_ZeroBandwidth_DoesNotUpdateAbrStatics)
{
	ABRManager::setPersistBandwidth(123, 999);

	ON_CALL(*g_mockAampConfig, IsConfigSet(_)).WillByDefault(Return(false));
	ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_PersistLowNetworkBandwidth))
		.WillByDefault(Return(true));

	EXPECT_CALL(*g_mockAampUtils, aamp_GetCurrentTimeMS()).Times(0);

	p_aamp->mbPlayEnabled = true;
	p_aamp->UpdatePersistBandwidth(0);

	auto data = ABRManager::getPersistBandwidth();
	EXPECT_EQ(data.bandwidth, 123);
	EXPECT_EQ(data.updatedTimeMs, 999);
}

// This function is used by Google Test to print the parameter value.
void PrintTo(const GetStreamFormatTestParams& params, ::std::ostream* os)
{
	*os << params.ToString();
}

class GetStreamFormatTests : public PrivAampPrivTests,
							 public ::testing::WithParamInterface<GetStreamFormatTestParams> {
};

TEST_P(GetStreamFormatTests, GetStreamFormatParameterizedTest)
{
	auto params = GetParam();

	StreamOutputFormat primaryOutputFormat, audioOutputFormat, subtitleOutputFormat;
	testp_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP_MPD.get();
	testp_aamp->rate = params.rate;

	testp_aamp->SetLocalAAMPTsbInjection(params.hasTsbInjection);

	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetStreamFormat(_,_,_))
		.Times(1)
		.WillOnce(DoAll(
			SetArgReferee<0>(params.mockPrimary),
			SetArgReferee<1>(params.mockAudio),
			SetArgReferee<2>(params.mockSubtitle)
		));

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_useRialtoSink)).WillOnce(Return(params.useRialtoSink));
	if (!params.useRialtoSink)
	{
		// IsUsingRialto() short-circuits: useDirectRialto is only checked when useRialtoSink is false.
		EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_useDirectRialto)).WillOnce(Return(false));
	}

	testp_aamp->CallGetStreamFormat(primaryOutputFormat, audioOutputFormat, subtitleOutputFormat);

	EXPECT_EQ(primaryOutputFormat, params.expectedPrimary);
	EXPECT_EQ(audioOutputFormat, params.expectedAudio);
	EXPECT_EQ(subtitleOutputFormat, params.expectedSubtitle);
}

INSTANTIATE_TEST_SUITE_P(
	GetStreamFormatVariations,
	GetStreamFormatTests,
	::testing::Values(
		GetStreamFormatTestParams{
			AAMP_NORMAL_PLAY_RATE,          // rate
			false,                          // hasTsbInjection
			false,                          // useRialtoSink
			FORMAT_VIDEO_ES_H264,           // mockPrimary
			FORMAT_AUDIO_ES_AC3,            // mockAudio
			FORMAT_SUBTITLE_WEBVTT,         // mockSubtitle
			FORMAT_VIDEO_ES_H264,           // expectedPrimary
			FORMAT_AUDIO_ES_AC3,            // expectedAudio
			FORMAT_SUBTITLE_WEBVTT          // expectedSubtitle
		},
		GetStreamFormatTestParams{
			AAMP_NORMAL_PLAY_RATE,          // rate
			false,                          // hasTsbInjection
			true,                           // useRialtoSink
			FORMAT_VIDEO_ES_H264,           // mockPrimary
			FORMAT_AUDIO_ES_AC3,            // mockAudio
			FORMAT_SUBTITLE_WEBVTT,         // mockSubtitle
			FORMAT_VIDEO_ES_H264,           // expectedPrimary
			FORMAT_AUDIO_ES_AC3,            // expectedAudio
			FORMAT_SUBTITLE_WEBVTT          // expectedSubtitle
		},
		GetStreamFormatTestParams{
			AAMP_NORMAL_PLAY_RATE,          // rate
			true,                           // hasTsbInjection
			true,                           // useRialtoSink
			FORMAT_VIDEO_ES_H264,           // mockPrimary
			FORMAT_AUDIO_ES_AC3,            // mockAudio
			FORMAT_SUBTITLE_WEBVTT,         // mockSubtitle
			FORMAT_VIDEO_ES_H264,           // expectedPrimary
			FORMAT_AUDIO_ES_AC3,            // expectedAudio
			FORMAT_SUBTITLE_WEBVTT          // expectedSubtitle
		},
		GetStreamFormatTestParams{
			2.0,                            // rate
			true,                           // hasTsbInjection
			true,                           // useRialtoSink
			FORMAT_VIDEO_ES_H264,           // mockPrimary
			FORMAT_AUDIO_ES_AC3,            // mockAudio
			FORMAT_SUBTITLE_WEBVTT,         // mockSubtitle
			FORMAT_VIDEO_ES_H264,           // expectedPrimary
			FORMAT_INVALID,                 // expectedAudio
			FORMAT_INVALID                  // expectedSubtitle
		}
	)
);

/**
 * @brief Threshold check returns false when no latency has accumulated.
 *
 * Contract: After construction (or reset), accumulated latency is 0 ms.
 * IsLatencyExceedingTrickplayThreshold() must return false.
 */
TEST_F(PrivAampTests, IsLatencyExceedingTrickplayThreshold_ReturnsFalse_WhenAccumulatedIsZero)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_RebufferLatencyMaxIncrementSec))
		.WillOnce(Return(DEFAULT_REBUFFER_LATENCY_MAX_INCREMENT_SEC));
	EXPECT_CALL(*g_mockAampLatencyMonitor, GetAccumulatedLatencyIncrementMs())
		.WillOnce(testing::Return(0.0));

	EXPECT_FALSE(p_aamp->IsLatencyExceedingTrickplayThreshold());
}

/**
 * @brief Threshold check returns false when accumulated latency is strictly
 * below the configured maximum increment (DEFAULT_REBUFFER_LATENCY_MAX_INCREMENT_SEC * 1000 ms).
 *
 * Contract: threshold - 0.1 ms < threshold → result must be false.
 */
TEST_F(PrivAampTests, IsLatencyExceedingTrickplayThreshold_ReturnsFalse_WhenBelowThreshold)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_RebufferLatencyMaxIncrementSec))
		.WillOnce(Return(DEFAULT_REBUFFER_LATENCY_MAX_INCREMENT_SEC));
	EXPECT_CALL(*g_mockAampLatencyMonitor, GetAccumulatedLatencyIncrementMs())
		.WillOnce(testing::Return(DEFAULT_REBUFFER_LATENCY_MAX_INCREMENT_SEC * 1000.0 - 0.1));

	EXPECT_FALSE(p_aamp->IsLatencyExceedingTrickplayThreshold());
}

/**
 * @brief Threshold check returns true when accumulated latency equals the
 * configured maximum increment exactly (DEFAULT_REBUFFER_LATENCY_MAX_INCREMENT_SEC * 1000 ms).
 *
 * Contract: threshold >= threshold → result must be true.
 */
TEST_F(PrivAampTests, IsLatencyExceedingTrickplayThreshold_ReturnsTrue_WhenAtThreshold)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_RebufferLatencyMaxIncrementSec))
		.WillOnce(Return(DEFAULT_REBUFFER_LATENCY_MAX_INCREMENT_SEC));
	EXPECT_CALL(*g_mockAampLatencyMonitor, GetAccumulatedLatencyIncrementMs())
		.WillOnce(testing::Return(DEFAULT_REBUFFER_LATENCY_MAX_INCREMENT_SEC * 1000.0));

	EXPECT_TRUE(p_aamp->IsLatencyExceedingTrickplayThreshold());
}

/**
 * @brief Threshold check returns true when accumulated latency exceeds the
 * configured maximum increment.
 *
 * Contract: A heavily buffered/rebuffered stream can accumulate well beyond
 * the threshold.  The check must return true for any value above it.
 */
TEST_F(PrivAampTests, IsLatencyExceedingTrickplayThreshold_ReturnsTrue_WhenAboveThreshold)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_RebufferLatencyMaxIncrementSec))
		.WillOnce(Return(DEFAULT_REBUFFER_LATENCY_MAX_INCREMENT_SEC));
	EXPECT_CALL(*g_mockAampLatencyMonitor, GetAccumulatedLatencyIncrementMs())
		.WillOnce(testing::Return(DEFAULT_REBUFFER_LATENCY_MAX_INCREMENT_SEC * 1000.0 + 5000.0));

	EXPECT_TRUE(p_aamp->IsLatencyExceedingTrickplayThreshold());
}

/**
 * @brief Verify StartLatencyMonitor() starts the monitor when
 *        enableLiveLatencyCorrection is true.
 */
TEST_F(PrivAampPrivTests, StartLatencyMonitor_LiveLatencyCorrection_StartsMonitor)
{
	// We are dealing with live manifest, so set the appropriate flags.
	testp_aamp->SetIsLive(true);
	testp_aamp->SetIsLiveStream(true);

	// Wire up stream abstraction so IsAtLivePoint() returns true.
	testp_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	g_mockStreamAbstractionAAMP->mIsAtLivePoint = true;

	// Ensure normal play rate (should be the default, but set explicitly).
	testp_aamp->rate = AAMP_NORMAL_PLAY_RATE;

	// eAAMPConfig_EnableLiveLatencyRateCorrection returns true → liveLatencyCorrection = true.
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableLiveLatencyRateCorrection))
		.WillRepeatedly(Return(true));

	// Expect the latency monitor Start() to be called exactly once.
	EXPECT_CALL(*g_mockAampLatencyMonitor, Start(_)).Times(1);

	testp_aamp->CallStartLatencyMonitor();
	testp_aamp->mpStreamAbstractionAAMP = nullptr;
}

/**
 * @brief Verify StartLatencyMonitor() does not start the monitor when
 *        enableLiveLatencyCorrection is false.
 */
TEST_F(PrivAampPrivTests, StartLatencyMonitor_LiveLatencyCorrectionDisabled_DoesNotStartMonitor)
{
	testp_aamp->SetIsLive(true);
	testp_aamp->SetIsLiveStream(true);
	testp_aamp->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();
	g_mockStreamAbstractionAAMP->mIsAtLivePoint = true;
	testp_aamp->rate = AAMP_NORMAL_PLAY_RATE;

	// live-latency correction disabled.
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnableLiveLatencyRateCorrection))
		.WillRepeatedly(Return(false));

	// Start() must NOT be called since the config flag is off.
	EXPECT_CALL(*g_mockAampLatencyMonitor, Start(_)).Times(0);

	testp_aamp->CallStartLatencyMonitor();
	testp_aamp->mpStreamAbstractionAAMP = nullptr;
}

/**
 * @brief Minimal concrete DrmSession, so tests pass a real object that the
 *        code under test can safely dereference.
 */
class StubDrmSession : public DrmSession
{
public:
	StubDrmSession() : DrmSession("stub-key-system") {}
	void generateDRMSession(const uint8_t *, uint32_t, std::string &) override {}
	DrmData *generateKeyRequest(std::string &, uint32_t) override { return nullptr; }
	int processDRMKey(DrmData *, uint32_t) override { return -1; }
	KeyState getState() override { return KEY_ERROR; }
	void clearDecryptContext() override {}
};

/**
 * @brief Forward the session through the DRM callback interface,
 *        regardless of whether the manager accepts cleanup.
 */
TEST_F(PrivAampTests, DrmSessionError_ForwardsSessionThroughCallback)
{
	StubDrmSession session;
	DrmCallbacks *callbacks = p_aamp;

	for (bool accepted : {true, false})
	{
		EXPECT_CALL(*g_mockAampLicenseManager, scheduleDrmSessionCleanup(&session))
			.Times(1)
			.WillOnce(Return(accepted));

		callbacks->DrmSessionError(&session, "Session unusable");
	}
}

/**
 * @brief An unavailable license manager causes no cleanup call or crash.
 */
TEST_F(PrivAampTests, DrmSessionError_NoManager_SkipsCleanup)
{
	std::unique_ptr<AampDRMLicenseManager> manager{p_aamp->mDRMLicenseManager};
	p_aamp->mDRMLicenseManager = nullptr;

	EXPECT_CALL(*g_mockAampLicenseManager, scheduleDrmSessionCleanup(_)).Times(0);

	DrmCallbacks *callbacks = p_aamp;
	callbacks->DrmSessionError(nullptr, "");
}
