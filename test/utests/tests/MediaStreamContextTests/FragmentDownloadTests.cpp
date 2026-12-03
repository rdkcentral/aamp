/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2025 RDK Management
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
#include "MediaStreamContext.h"
#include "fragmentcollector_mpd.h"
#include "isobmff/isobmffbuffer.h"
#include "AampCacheHandler.h"
#include "AampUtils.h"
#include "priv_aamp.h"
#include "AampDRMLicPreFetcherInterface.h"
#include "AampConfig.h"
#include "MockAampConfig.h"
#include "MockMediaTrack.h"
#include "MockStreamAbstractionAAMP.h"
#include "MockPrivateInstanceAAMP.h"
#include "MockAampTimeBasedBufferManager.h"
#include "MockTSBSessionManager.h"
#include "MockTSBReader.h"
#include "MockAampUtils.h"
#include "MockStreamAbstractionAAMP_MPD.h"
#include "StreamAbstractionAAMP.h"
#include "AampDownloadInfo.hpp"
#include <functional>
#include <string_view>

/** Thin subclass that promotes protected members needed by unit tests. */
class TestableMediaStreamContext : public MediaStreamContext
{
public:
	using MediaStreamContext::MediaStreamContext;
	using MediaStreamContext::mStagingFragment;
};

using namespace testing;
using namespace std::literals;
// Named constants for clarity
static constexpr bool CHUNK_MODE_ENABLED{true};
static constexpr bool CHUNK_MODE_DISABLED{false};
static constexpr bool PTS_RESTAMP_ENABLED{true};
static constexpr bool PTS_RESTAMP_DISABLED{false};

/*
 * Test cases for FragmentDownloadTests
 * These tests are designed to validate the behavior of the MediaStreamContext class
 * when handling fragment downloads.
 */
class FragmentDownloadTests : public testing::Test
{
protected:
	void SetUp() override
	{
		if (gpGlobalConfig == nullptr)
		{
			gpGlobalConfig = new AampConfig();
		}
		mPrivateInstanceAAMP = new PrivateInstanceAAMP(gpGlobalConfig);
		mStreamAbstractionAAMP_MPD = new StreamAbstractionAAMP_MPD(mPrivateInstanceAAMP, 123.45, 12.34);
		mMediaStreamContext = new TestableMediaStreamContext(eTRACK_VIDEO, mStreamAbstractionAAMP_MPD, mPrivateInstanceAAMP, "SAMPLETEXT");
		g_mockAampConfig = std::make_shared<NiceMock<MockAampConfig>>();
		g_mockMediaTrack = std::make_shared<StrictMock<MockMediaTrack>>();
		g_mockStreamAbstractionAAMP = std::make_shared<NiceMock<MockStreamAbstractionAAMP>>(mPrivateInstanceAAMP);
		g_mockPrivateInstanceAAMP = std::make_shared<StrictMock<MockPrivateInstanceAAMP>>();
		g_mockAampTimeBasedBufferManager = std::make_shared<StrictMock<aamp::MockAampTimeBasedBufferManager>>();
		// GetVideo/AudioBufferedDurationSecs() are called for every fragment via
		// NotifyBufferLevelToLatencyMonitor.  Allow any number of calls so all tests
		// in this fixture pass without needing per-test EXPECT_CALL boilerplate.
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetVideoBufferedDurationSecs())
			.Times(AnyNumber()).WillRepeatedly(Return(5.0));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetAudioBufferedDurationSecs())
			.Times(AnyNumber()).WillRepeatedly(Return(5.0));
		// IsFragmentCacheFull() delegates to the mock after the fake was updated to
		// support TSB-aware testing.  Default to false so all pre-existing tests
		// are unaffected; individual tests can override this expectation.
		EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull())
			.WillRepeatedly(Return(false));
		// WaitForFreeFragmentAvailable() delegates to the mock.  Default to true so
		// the ring-buffer wait resolves immediately in tests that do not override it.
		EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_))
			.WillRepeatedly(Return(true));
		// Deterministic clock for the stall-detection timing; tests advance mNowMs.
		g_mockAampUtils = std::make_shared<NiceMock<MockAampUtils>>();
		ON_CALL(*g_mockAampUtils, aamp_GetCurrentTimeMS()).WillByDefault(Invoke([this]() { return mNowMs; }));
		mTsbSessionMgr = std::make_unique<AampTSBSessionManager>(mPrivateInstanceAAMP);
		mMockTSBSessionMgr = std::make_unique<NiceMock<MockTSBSessionManager>>(mPrivateInstanceAAMP);
		g_mockTSBSessionManager = std::shared_ptr<MockTSBSessionManager>(mMockTSBSessionMgr.get(), [](MockTSBSessionManager*){});
		mTsbReader = std::make_shared<AampTsbReader>(mPrivateInstanceAAMP, nullptr, eMEDIATYPE_VIDEO, "sessionId");
		g_mockTSBReader = std::make_shared<MockTSBReader>();
		mMockStreamAbstractionAAMP_MPD = std::make_unique<NiceMock<MockStreamAbstractionAAMP_MPD>>(mPrivateInstanceAAMP, 0, 0);
		g_mockStreamAbstractionAAMP_MPD = std::shared_ptr<MockStreamAbstractionAAMP_MPD>(mMockStreamAbstractionAAMP_MPD.get(), [](MockStreamAbstractionAAMP_MPD*){});
	}

	void TearDown() override
	{
		g_mockStreamAbstractionAAMP_MPD.reset();
		mMockStreamAbstractionAAMP_MPD.reset();
		g_mockTSBReader.reset();
		mTsbReader.reset();
		g_mockTSBSessionManager.reset();
		mMockTSBSessionMgr.reset();
		mTsbSessionMgr.reset();

		delete mPrivateInstanceAAMP;
		mPrivateInstanceAAMP = nullptr;

		delete mStreamAbstractionAAMP_MPD;
		mStreamAbstractionAAMP_MPD = nullptr;

		delete mMediaStreamContext;
		mMediaStreamContext = nullptr;

		g_mockAampConfig.reset();

		g_mockMediaTrack.reset();

		g_mockStreamAbstractionAAMP.reset();

		g_mockPrivateInstanceAAMP.reset();

		g_mockAampTimeBasedBufferManager.reset();

		g_mockAampUtils.reset();
	}

	/** Make every wait for a free injection cache slot fail after advancing the clock. */
	void AdvanceClockOnEachWait(long long stepMs)
	{
		EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_))
			.WillRepeatedly(Invoke([this, stepMs](int)
			{
				mNowMs += stepMs;
				return false;
			}));
	}

public:
	long long mNowMs{0};
	StreamAbstractionAAMP_MPD *mStreamAbstractionAAMP_MPD;
	PrivateInstanceAAMP *mPrivateInstanceAAMP;
	TestableMediaStreamContext *mMediaStreamContext;
	std::unique_ptr<AampTSBSessionManager> mTsbSessionMgr;
	std::unique_ptr<NiceMock<MockTSBSessionManager>> mMockTSBSessionMgr;
	std::shared_ptr<AampTsbReader> mTsbReader;
	std::unique_ptr<NiceMock<MockStreamAbstractionAAMP_MPD>> mMockStreamAbstractionAAMP_MPD;
};


/**
 * @brief Test case for OnFragmentDownloadSuccess with null active download info
 */
TEST_F(FragmentDownloadTests, OnFragmentDownloadSuccess_NullActiveDownloadInfo)
{
	mMediaStreamContext->mActiveDownloadInfo = nullptr;
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	// Allow DownloadsAreEnabled() to be called and return true to avoid uninteresting mock call failure
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	mMediaStreamContext->OnFragmentDownloadSuccess(dlInfo);
	// Expect no crash or exception
}

/**
 * @brief Struct to hold parameterized test data for download success scenarios
 */
struct DownloadSuccessTestData
{
	bool chunkMode;
	bool ptsRestampEnabled;
};

/**
 * @brief Parameterized test cases for OnFragmentDownloadSuccess
 */
DownloadSuccessTestData validDownloadTestData[] = {
	{CHUNK_MODE_DISABLED, PTS_RESTAMP_DISABLED},
	{CHUNK_MODE_DISABLED, PTS_RESTAMP_ENABLED},
	{CHUNK_MODE_ENABLED, PTS_RESTAMP_DISABLED},
	{CHUNK_MODE_ENABLED, PTS_RESTAMP_ENABLED}};

/**
 * @brief Parameterized test fixture for OnFragmentDownloadSuccess
 */
class FragmentDownloadSuccessParamTest
	: public FragmentDownloadTests,
	  public ::testing::WithParamInterface<DownloadSuccessTestData>
{
};

/**
 * @brief Test case for OnFragmentDownloadSuccess with various configurations
 *
 * After unifying DASH onto the chunk cache, OnFragmentDownloadSuccess no longer
 * uses the per-fragment ring buffer. Instead:
 *  - Non-LLD (chunkMode=false): CacheStagingFragmentForInjection() copies the
 *    staging fragment into a chunk-buffer slot via GetFetchBuffer /
 *    UpdateTSAfterFetch so the inject thread picks it up.
 *  - LLD (chunkMode=true): media data was already pushed during SSL callbacks;
 *    here only the time-based buffer counter is consumed.
 */
TEST_P(FragmentDownloadSuccessParamTest, OnFragmentDownloadSuccess)
{
	const auto &param = GetParam();
	bool chunkMode = param.chunkMode;
	bool ptsRestampEnabled = param.ptsRestampEnabled;

	mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->pts = 123.45;
	dlInfo->fragmentDurationSec = 5.0;
	dlInfo->isDiscontinuity = false;
	dlInfo->ptsOffset = 1000;

	// Pre-populate the staging fragment so CacheStagingFragmentForInjection has data
	// to process on the non-LLD path.  Without this the fragment is empty and
	// CacheStagingFragmentForInjection is a no-op.
	static constexpr uint8_t kTestData[] = {0xAA, 0xBB, 0xCC, 0xDD};
	mMediaStreamContext->mStagingFragment.fragment.assign(kTestData, kTestData + sizeof(kTestData));

	// Mock necessary method calls and return values
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBSessionManager()).WillRepeatedly(Return(nullptr));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(chunkMode));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillRepeatedly(Return(ptsRestampEnabled));

	// LLD path: staging data was already pushed to the pipeline via SSL callbacks;
	// OnFragmentDownloadSuccess only consumes the time-based buffer entry.
	// Non-LLD path: time-based buffer consumption only happens when IsLocalAAMPTsb() is
	// true, which it is not in this test.
	EXPECT_CALL(*g_mockAampTimeBasedBufferManager, ConsumeBuffer(dlInfo->fragmentDurationSec)).Times(chunkMode ? 1 : 0);

	// For non-LLD DASH, CacheStagingFragmentForInjection writes the staging fragment
	// into a chunk buffer slot.  Verify the position is propagated correctly.
	auto chunkSlot = std::make_shared<CachedFragment>();
	if (!chunkMode)
	{
		EXPECT_CALL(*g_mockMediaTrack, GetFetchBuffer(true)).WillOnce(Return(chunkSlot.get()));
		EXPECT_CALL(*g_mockMediaTrack, UpdateTSAfterFetch());
	}

	EXPECT_NO_THROW(mMediaStreamContext->OnFragmentDownloadSuccess(dlInfo));

	// PTS restamp expectation — verified through the chunk slot that
	// CacheStagingFragmentForInjection populated (non-LLD only; in LLD mode data
	// is pre-injected via SSL callbacks).
	if (!chunkMode)
	{
		if (ptsRestampEnabled)
		{
			EXPECT_EQ(chunkSlot->position, dlInfo->pts + dlInfo->ptsOffset.inSeconds());
		}
		else
		{
			EXPECT_EQ(chunkSlot->position, dlInfo->pts);
		}
		aamp_utils::ClearAndRelease(chunkSlot->fragment);
	}
}

/**
 * @brief Instantiate parameterized tests for OnFragmentDownloadSuccess
 */
INSTANTIATE_TEST_SUITE_P(
	AllDownloadVariants,
	FragmentDownloadSuccessParamTest,
	::testing::ValuesIn(validDownloadTestData));

/**
 * @brief Test case for onFragmentDownloadFailed with null active download info
 */
TEST_F(FragmentDownloadTests, OnFragmentDownloadFailed_NullActiveDownloadInfo)
{
	mMediaStreamContext->mActiveDownloadInfo = nullptr;
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	EXPECT_NO_THROW(mMediaStreamContext->OnFragmentDownloadFailed(dlInfo));
}

/**
 * @brief Test case for onFragmentDownloadFailed with a ramp down attempt
 */
TEST_F(FragmentDownloadTests, OnFragmentDownloadFailed_RampDownAttempt)
{
	mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));

	// Set segDLFailCount to 0 and set the fail threshold as 10(default)
	mMediaStreamContext->segDLFailCount = 0;
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_FragmentDownloadFailThreshold)).WillRepeatedly(Return(10));

	// Return false for CheckForRampDownLimitReached to allow ramp down, and true for CheckForRampDownProfile
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, CheckForRampDownLimitReached())
		.WillOnce(Return(false));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, CheckForRampDownProfile(_))
		.WillOnce(Return(true));

	// Test the behavior of OnFragmentDownloadFailed
	EXPECT_NO_THROW({
		mMediaStreamContext->OnFragmentDownloadFailed(dlInfo);
		EXPECT_TRUE(mMediaStreamContext->mCheckForRampdown);
	});
}

TEST_F(FragmentDownloadTests, OnFragmentDownloadFailed_ValidDownloadInfoLowestProfile)
{
	mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));

	// Set segDLFailCount to 1 for showing the ramp down histiry and set the fail threshold as 10(default)
	mMediaStreamContext->segDLFailCount = 1;
	mMediaStreamContext->mSkipSegmentOnError = false;
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_FragmentDownloadFailThreshold)).WillRepeatedly(Return(10));

	// Return true for CheckForRampDownLimitReached to indicate that the limit is reached
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, CheckForRampDownLimitReached())
		.WillOnce(Return(true));

	// mCheckForRampdown can remain true from a previous rampdown attempt on the
	// same context instance; this path should still set mSkipSegmentOnError.
	mMediaStreamContext->mCheckForRampdown = true;
	// Test the behavior of OnFragmentDownloadFailed.
	EXPECT_NO_THROW({
		mMediaStreamContext->OnFragmentDownloadFailed(dlInfo);
		EXPECT_EQ(mMediaStreamContext->segDLFailCount, 1);
		EXPECT_TRUE(mMediaStreamContext->mCheckForRampdown);
		EXPECT_TRUE(mMediaStreamContext->mSkipSegmentOnError);
	});
}

/**
 * @brief Verify that when rampdown is not possible (lowest profile) and a
 *        segment is skipped, the time-based buffer is consumed.
 */
TEST_F(FragmentDownloadTests, OnFragmentDownloadFailed_LowestProfile_ConsumesTimeBasedBuffer)
{
	mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;
	dlInfo->isPlayingAd = false;
	dlInfo->pts = 123.45;
	dlInfo->fragmentDurationSec = 5.0;

	// Ensure we take the lowest-profile skip path.
	mMediaStreamContext->segDLFailCount = 0;
	mMediaStreamContext->mSkipSegmentOnError = true;
	mMediaStreamContext->httpErrorCode = 404;

	// Mock necessary method calls and return values
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampConfig,
		GetConfigValue(eAAMPConfig_FragmentDownloadFailThreshold))
		.WillRepeatedly(Return(10));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(_))
		.WillRepeatedly(Return(false));

	// Return false for CheckForRampDownLimitReached to indicate that the limit is reached
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, CheckForRampDownLimitReached())
		.WillOnce(Return(false));
	EXPECT_CALL(*g_mockStreamAbstractionAAMP, CheckForRampDownProfile(_))
		.WillOnce(Return(false));

	// Expect the time-based buffer to be consumed for the fragment duration
	EXPECT_CALL(*g_mockAampTimeBasedBufferManager,
		ConsumeBuffer(dlInfo->fragmentDurationSec))
		.Times(1);

	EXPECT_NO_THROW(mMediaStreamContext->OnFragmentDownloadFailed(dlInfo));
}

/**
 * @brief Test case for OnFragmentDownloadFailed with a retry attempt threshold
 */
TEST_F(FragmentDownloadTests, OnFragmentDownloadFailed_RetryAttemptThreshold)
{
	mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));

	// Set segDLFailCount to 10 and set the fail threshold as 10(default)
	// This should not trigger a ramp down
	mMediaStreamContext->segDLFailCount = 10;
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_FragmentDownloadFailThreshold)).WillRepeatedly(Return(10));

	//Ensure proper error event is sent
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendDownloadErrorEvent(AAMP_TUNE_FRAGMENT_DOWNLOAD_FAILURE, _))
		.Times(1);

	// mCheckForRampdown is not reset in this threshold path.
	mMediaStreamContext->mCheckForRampdown = true;
	// Test the behavior of OnFragmentDownloadFailed.
	EXPECT_NO_THROW({
		mMediaStreamContext->OnFragmentDownloadFailed(dlInfo);
		EXPECT_TRUE(mMediaStreamContext->mCheckForRampdown);
	});
}

/**
 * @brief Test case for DownloadFragment with null download info
 */
TEST_F(FragmentDownloadTests, DownloadFragment_NullDownloadInfo)
{
	DownloadInfoPtr dlInfo = nullptr;
	bool result = mMediaStreamContext->DownloadFragment(dlInfo);
	EXPECT_FALSE(result);
}

/**
 * @brief Test case for DownloadFragment with empty media URL
 */
TEST_F(FragmentDownloadTests, DownloadFragment_EmptyMediaUrl)
{
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "";
	bool result = mMediaStreamContext->DownloadFragment(dlInfo);
	EXPECT_FALSE(result);
}

/**
 * @brief Test case for DownloadFragment with valid DownloadInfo
 */
TEST_F(FragmentDownloadTests, DownloadFragment_ValidDownloadInfo)
{
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/fragment";
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _)).WillOnce(Return(true));

	EXPECT_NO_THROW({
		bool result = mMediaStreamContext->DownloadFragment(dlInfo);
		EXPECT_TRUE(result);
	});
}

/**
 * @brief Verify DownloadFragment never caches when track downloads are disabled in low latency mode
 */
TEST_F(FragmentDownloadTests, DownloadFragment_LLD_TrackDownloadsDisabled_DoesNotCache)
{
	// This test validates that in Low Latency DASH mode, when track downloads
	// are disabled, DownloadFragment should not attempt to cache/download the
	// fragment (i.e., it should not call GetFile). The function
	// should still return true because the "download loop" can exit cleanly.
	constexpr int maxCache = 5;

	// Enable low-latency mode so the wait loop path is exercised.
	mPrivateInstanceAAMP->GetLLDashServiceData()->lowLatencyMode = true;

	// Ensure there is cache capacity so only the "track downloads disabled"
	// condition prevents caching.
	mMediaStreamContext->numberOfFragmentsCached = 0;

	// Configure the max fragment cache size (not full).
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(maxCache));

	// Simulate that track downloads are disabled for the video track.
	// This should prevent any caching attempt in the LLD path.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, TrackDownloadsAreEnabled(eMEDIATYPE_VIDEO))
		.WillRepeatedly(Return(false));

	// Ensure we are not injecting from local TSB; otherwise the wait loop is
	// skipped and caching could proceed.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection())
		.WillRepeatedly(Return(false));

	// Verify no caching/download is attempted.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.Times(0);

	// Force the low-latency wait loop to execute once and then stop:
	// - The function checks DownloadsAreEnabled() before entering the loop.
	// - WaitForLowLatencyDashDownloads() typically checks DownloadsAreEnabled()
	//   while waiting.
	// - We return false after the first iteration to stop the loop and prevent
	//   any caching work from continuing.
	{
		InSequence seq;
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
			.WillOnce(Return(true));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
			.WillOnce(Return(true));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
			.WillRepeatedly(Return(false));
	}

	// Build a minimal valid download request.
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/fragment";
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;

	// Expect success (clean early-exit behavior) and no caching side effects.
	const bool result = mMediaStreamContext->DownloadFragment(dlInfo);
	EXPECT_TRUE(result);
}

/**
 * @brief Verify DownloadFragment never caches when fragment cache is full
 */
TEST_F(FragmentDownloadTests, DownloadFragment_CacheFull_DoesNotCache)
{
	// This test validates that when the fragment cache is already full,
	// DownloadFragment returns without attempting to cache/download.
	constexpr int maxCache = 1;

	// Simulate cache already at capacity.
	mMediaStreamContext->numberOfFragmentsCached = maxCache;

	// Configure the cache size so "full" condition is true.
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(maxCache));

	// Verify no caching/download is attempted because cache is full.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.Times(0);

	// Allow the initial entry check to proceed, then disable downloads to
	// ensure we do not loop and accidentally attempt any caching path.
	{
		InSequence seq;
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
			.WillOnce(Return(true));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
			.WillRepeatedly(Return(false));
	}

	// Build a minimal valid download request.
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/fragment";
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;

	// Expect success (clean early-exit) and no caching.
	const bool result = mMediaStreamContext->DownloadFragment(dlInfo);
	EXPECT_TRUE(result);
}

/**
 * @brief Build a minimal valid media-segment download request.
 */
static DownloadInfoPtr MakeMediaDownloadInfo()
{
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/fragment";
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;
	return dlInfo;
}

/**
 * @brief AAMP TSB enabled, injecting from the live edge, injection cache never
 *        drains while PLAYING: the download must not be blocked by the stalled
 *        injector. Live injection is declared stalled and a retune (which resumes
 *        from the AAMP TSB) is scheduled exactly once.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbLiveInjectionStalled_DownloadsAndSchedulesRetune)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(10000));
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	AdvanceClockOnEachWait(1000);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleRetune(eSTALL_LIVE_INJECTION_WITH_TSB, eMEDIATYPE_VIDEO)).Times(1);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
		.WillOnce([](IdleTask task, void *arg, std::string) -> int {
			task(arg);
			return 1;
		});
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.Times(2)
		.WillRepeatedly(Return(true));

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());

	// Still stalled: the next download proceeds and no second retune is scheduled.
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());
}

/**
 * @brief ScheduleRetune() can decline silently, so while the injection cache is
 *        still full the retune is rescheduled once per stall timeout, and not
 *        before.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbStalledRetuneDeclined_RescheduledAfterStallTimeout)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(10000));
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	AdvanceClockOnEachWait(1000);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	int retunesScheduled = 0;
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
		.WillRepeatedly(Invoke([&retunesScheduled](IdleTask, void *, std::string) -> int {
			return ++retunesScheduled;
		}));
	// The earlier task is cancelled if still queued, so at most one retune is pending.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, RemoveAsyncTask(1)).WillOnce(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.WillRepeatedly(Return(true));

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_EQ(retunesScheduled, 1);

	mNowMs += 9000;
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_EQ(retunesScheduled, 1);

	mNowMs += 1000;
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_EQ(retunesScheduled, 2);
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());
}

/**
 * @brief If the retune task cannot be scheduled the stall stays latched, so
 *        downloads keep going to the TSB only and are never blocked on the
 *        injection cache. The retune is attempted again after the stall timeout.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbStallRetuneNotScheduled_StaysLatchedAndRetried)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(10000));
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	AdvanceClockOnEachWait(1000);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
		.WillOnce(Return(AAMP_TASK_ID_INVALID))
		.WillOnce(Return(1));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.WillRepeatedly(Return(true));

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());

	// Still within the stall timeout: no further attempt
	mNowMs += 9000;
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());

	mNowMs += 1000;
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());
}

/**
 * @brief The stall is declared once the cache has been full for the larger of
 *        eAAMPConfig_StallTimeoutMS and two media fragment durations, measured
 *        from the start of the wait. The duration comes from the last media
 *        fragment even when the pending request is an initialization segment
 *        (duration 0).
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbStallThreshold_TwoMediaFragmentDurations)
{
	constexpr long long kStallTimeoutMs = 10000;
	constexpr double kMediaDurationSec = 6.0;
	constexpr long long kWaitStepMs = 1000;
	// max(10s, 2 * 6s) in 1s steps
	constexpr int kExpectedWaits = 12;

	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	long long nowMs = 0;
	int waits = 0;
	g_mockAampUtils = std::make_shared<NiceMock<MockAampUtils>>();
	ON_CALL(*g_mockAampUtils, aamp_GetCurrentTimeMS()).WillByDefault(Invoke([&nowMs]() { return nowMs; }));

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(kStallTimeoutMs));
	// The media fragment finds room in the cache; the following init segment does not.
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull())
		.WillOnce(Return(false))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_))
		.WillRepeatedly(Invoke([&](int)
		{
			++waits;
			nowMs += kWaitStepMs;
			return false;
		}));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleRetune(eSTALL_LIVE_INJECTION_WITH_TSB, eMEDIATYPE_VIDEO)).Times(1);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
		.WillOnce([&](IdleTask task, void *arg, std::string) -> int {
			EXPECT_EQ(waits, kExpectedWaits);
			task(arg);
			return 1;
		});
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.Times(2)
		.WillRepeatedly(Return(true));

	DownloadInfoPtr mediaInfo = MakeMediaDownloadInfo();
	mediaInfo->fragmentDurationSec = kMediaDurationSec;
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(mediaInfo));
	EXPECT_FALSE(mMediaStreamContext->IsLiveInjectionStalled());

	DownloadInfoPtr initInfo = MakeMediaDownloadInfo();
	initInfo->isInitSegment = true;
	initInfo->fragmentDurationSec = 0;
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(initInfo));
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());
	EXPECT_EQ(waits, kExpectedWaits);

	g_mockAampUtils.reset();
}

/**
 * @brief Low-latency mode with live injection stalled: the download must not
 *        wait for the sink to enable track downloads (enoughData), which would
 *        block the TSB write.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_LLD_TsbLiveInjectionStalled_DoesNotWaitForTrackDownloads)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);
	mPrivateInstanceAAMP->GetLLDashServiceData()->lowLatencyMode = true;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	// If the stall is ignored the wait loop would never end; let it end so the test fails instead of hanging.
	ON_CALL(*g_mockPrivateInstanceAAMP, TrackDownloadsAreEnabled(_)).WillByDefault(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, TrackDownloadsAreEnabled(_)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
		.WillOnce(Return(1));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.WillOnce(Return(true));

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());
}

/**
 * @brief AAMP TSB enabled but player not PLAYING (e.g. prepared/prebuffering):
 *        a full injection cache is expected, so no stall is declared and the
 *        download keeps waiting for a free slot as before.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbCacheFullNotPlaying_KeepsWaiting)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PREPARED));
	{
		// Entry check + three wait iterations, then downloads are disabled.
		InSequence seq;
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
			.Times(4).WillRepeatedly(Return(true));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
			.WillRepeatedly(Return(false));
	}
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, ScheduleAsyncTask(_, _, _)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.Times(0);

	mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo());
	EXPECT_FALSE(mMediaStreamContext->IsLiveInjectionStalled());
}

/**
 * @brief AAMP TSB enabled and paused by the user: the fragment is written to the
 *        TSB only, so the download must not wait for the injection cache and no
 *        stall is declared.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbCacheFullPaused_DownloadsWithoutWaiting)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(true);

	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	// If the pause check regresses, let the unexpected wait return instead of hanging.
	ON_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).WillByDefault(Return(true));
	EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, ScheduleAsyncTask(_, _, _)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.WillOnce(Return(true));

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_FALSE(mMediaStreamContext->IsLiveInjectionStalled());
}

/**
 * @brief Fallback when no retune happened: once the injector drains the cache
 *        again, live injection resumes (stall latch cleared).
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbStalledThenCacheDrains_ResumesLiveInjection)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull())
		.WillOnce(Return(true))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	// The retune task runs, but the fake ScheduleRetune is a no-op, so no
	// retune happens - the same as a retune declined by ScheduleRetune().
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleRetune(eSTALL_LIVE_INJECTION_WITH_TSB, eMEDIATYPE_VIDEO)).Times(1);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
		.WillOnce([](IdleTask task, void *arg, std::string) -> int {
			task(arg);
			return 1;
		});
	// The task has already run, so there is nothing left to cancel.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, RemoveAsyncTask(1)).WillOnce(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.Times(2)
		.WillRepeatedly(Return(true));

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	ASSERT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_FALSE(mMediaStreamContext->IsLiveInjectionStalled());
}

/**
 * @brief The injector drains the cache before the queued retune task runs: the
 *        pending task is cancelled, so recovered playback is not interrupted.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbStalledCacheDrainsBeforeRetuneRuns_CancelsRetune)
{
	constexpr int kRetuneTaskId = 7;
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull())
		.WillOnce(Return(true))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	// Model the scheduler queue: the task runs later, unless removed first.
	IdleTask queuedTask = nullptr;
	void *queuedArg = nullptr;
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
		.WillOnce([&](IdleTask task, void *arg, std::string) -> int {
			queuedTask = task;
			queuedArg = arg;
			return kRetuneTaskId;
		});
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, RemoveAsyncTask(kRetuneTaskId))
		.WillOnce([&](int) -> bool {
			queuedTask = nullptr;
			return true;
		});
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, ScheduleRetune(_, _)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.Times(2)
		.WillRepeatedly(Return(true));

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	ASSERT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_FALSE(mMediaStreamContext->IsLiveInjectionStalled());

	if (queuedTask)
	{
		queuedTask(queuedArg);
	}
}

/**
 * @brief AAMP TSB disabled and paused: fragments are injected, so the download
 *        must still wait for a free injection cache slot.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_NoTsbCacheFullPaused_WaitsForFreeFragment)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(false);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(true);

	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	{
		InSequence seq;
		EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).WillOnce(Return(true));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
			.WillOnce(Return(true));
	}

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
}

/**
 * @brief AAMP TSB enabled and paused due to underflow: the fragment is injected,
 *        so the download must still wait for a free injection cache slot.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbCacheFullPausedUnderflow_WaitsForFreeFragment)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(true);
	mPrivateInstanceAAMP->SetBufUnderFlowStatus(true);

	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	{
		InSequence seq;
		EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).WillOnce(Return(true));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
			.WillOnce(Return(true));
	}

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
}

/**
 * @brief AAMP TSB enabled, cache full and the pipeline is paused while the downloader is
 *        already waiting for a free slot: the wait must end without a free slot.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_TsbCacheFullPauseDuringWait_DownloadsWithoutFreeSlot)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(60000));
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, ScheduleAsyncTask(_, _, _)).Times(0);
	// Let unexpected waits finish so a regression fails without hanging.
	ON_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).WillByDefault(Return(true));
	{
		InSequence seq;
		// The wait returns no slot and pauses the pipeline.
		EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_))
			.WillOnce(Invoke([this](int)
			{
				mPrivateInstanceAAMP->mSinkPaused.store(true);
				return false;
			}));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
			.WillOnce(Return(true));
	}

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
}

/**
 * @brief AAMP TSB enabled and paused in low-latency mode: the fragment
 *        is written to the TSB only, so the download must not wait for the
 *        track downloads to be enabled (enoughData).
 */
TEST_F(FragmentDownloadTests, DownloadFragment_LLD_TsbPaused_DownloadsWithoutTrackDownloadsEnabled)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(true);
	mPrivateInstanceAAMP->GetLLDashServiceData()->lowLatencyMode = true;

	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	// ON_CALL ends the wait loop if the fix regresses, so the test fails instead of hanging
	ON_CALL(*g_mockPrivateInstanceAAMP, TrackDownloadsAreEnabled(_)).WillByDefault(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, TrackDownloadsAreEnabled(_)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.WillOnce(Return(true));

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
}

/**
 * @brief Verify low-latency mode skips the wait loop when injecting from local TSB
 */
TEST_F(FragmentDownloadTests, DownloadFragment_LLD_LocalTSBInjection_Caches)
{
	// This test validates that in Low Latency DASH mode, if we are injecting
	// from a local TSB, the wait loop is skipped and the fragment can be
	// cached even if TrackDownloadsAreEnabled() is false.
	constexpr int maxCache = 5;

	// Enable low-latency mode and leave cache capacity available.
	mPrivateInstanceAAMP->GetLLDashServiceData()->lowLatencyMode = true;
	mMediaStreamContext->numberOfFragmentsCached = 0;

	// Simulate local TSB injection; this should bypass the LLD wait loop.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection())
		.WillRepeatedly(Return(true));

	// Configure cache size so caching is allowed.
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(maxCache));

	// Even with track downloads disabled, local injection should allow caching.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, TrackDownloadsAreEnabled(eMEDIATYPE_VIDEO))
		.WillRepeatedly(Return(false));

	// Downloads enabled so the function proceeds through its normal flow.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.WillRepeatedly(Return(true));

	// Expect exactly one successful "download".
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.WillOnce(Return(true));

	// Build a minimal valid download request.
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/fragment";
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;

	// Expect caching to occur and the call to succeed.
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(dlInfo));
}

/**
 * @brief Verify DownloadFragment caches when not blocked
 */
TEST_F(FragmentDownloadTests, DownloadFragment_NotBlocked_CachesExpected)
{
	// This test validates the "happy path" in Low Latency DASH mode:
	// - Track downloads enabled
	// - Downloads enabled
	// - Not local TSB injection (so LLD logic is active)
	// Expect caching/download to be attempted for each call.
	constexpr int maxCache = 5;
	constexpr int numCalls = 5;

	// Enable low-latency mode and ensure cache has room.
	mPrivateInstanceAAMP->GetLLDashServiceData()->lowLatencyMode = true;
	mMediaStreamContext->numberOfFragmentsCached = 0;

	// Configure cache size to permit caching.
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(maxCache));

	// Allow track downloads and global downloads so caching can proceed.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, TrackDownloadsAreEnabled(eMEDIATYPE_VIDEO))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.WillRepeatedly(Return(true));

	// Not local injection, so the non-TSB path is used.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection())
		.WillRepeatedly(Return(false));

	// Expect one successful "download" per call.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
		.Times(numCalls)
		.WillRepeatedly(Return(true));

	// Build a minimal valid download request.
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/fragment";
	dlInfo->url = "http://example.com/fragment";
	dlInfo->isInitSegment = false;

	// Repeated calls should succeed and perform caching each time.
	for (int i = 0; i < numCalls; ++i)
	{
		EXPECT_TRUE(mMediaStreamContext->DownloadFragment(dlInfo));
	}
}

/**
 * @brief Minimal IPeriod stub for tests that call EnqueueWrite
 *        (which dereferences context->GetPeriod()->GetId()).
 */
namespace
{
class DummyPeriod : public IPeriod
{
public:
	DummyPeriod() = default;
	virtual ~DummyPeriod() = default;

	const std::string& GetId() const override { return mId; }
	const std::vector<IAdaptationSet*>& GetAdaptationSets() const override { static std::vector<IAdaptationSet*> v; return v; }
	const std::string& GetStart() const override { return mStart; }
	const std::string& GetDuration() const override { return mDuration; }
	bool GetBitstreamSwitching() const override { return false; }
	const std::vector<IBaseUrl*>& GetBaseURLs() const override { static std::vector<IBaseUrl*> v; return v; }
	ISegmentBase* GetSegmentBase() const override { return nullptr; }
	ISegmentList* GetSegmentList() const override { return nullptr; }
	ISegmentTemplate* GetSegmentTemplate() const override { return nullptr; }
	const std::vector<ISubset*>& GetSubsets() const override { static std::vector<ISubset*> v; return v; }
	const std::vector<IEventStream*>& GetEventStreams() const override { static std::vector<IEventStream*> v; return v; }
	const std::string& GetXlinkHref() const override { static std::string s; return s; }
	const std::vector<dash::xml::INode*> GetAdditionalSubNodes() const override { return {}; }
	const std::string& GetXlinkActuate() const override { static std::string s; return s; }
	const std::map<std::string, std::string, std::less<std::string>,
		std::allocator<std::pair<const std::string, std::string>>>
		GetRawAttributes() const override
	{
		return {};
	}

private:
	std::string mId{"dummyPeriodId"};
	std::string mStart{"0.0"};
	std::string mDuration{"0.0"};
};
} // anonymous namespace

/**
 * @brief Verify that when CheckEos() returns true with the pipeline paused
 *        due to underflow (mSinkPaused=true, GetBufUnderFlowStatus()=true),
 *        SetLocalTSBInjection(false) and UpdateLocalAAMPTsbInjection() are
 *        called.
 */
TEST_F(FragmentDownloadTests, OnFragmentDownloadSuccess_CheckEos_PausedDueToUnderflow)
{
	DummyPeriod dummyPeriod;

	// --- Prepare scenario conditions ---
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(true);
	mPrivateInstanceAAMP->SetBufUnderFlowStatus(true);
	mStreamAbstractionAAMP_MPD->mTuneType = eTUNETYPE_SEEKTOLIVE;

	// Populate staging fragment with data so the tsbSessionManager block is entered.
	constexpr std::string_view testData{"test_fragment_data"};
	mMediaStreamContext->mStagingFragment.fragment.assign(
		reinterpret_cast<const uint8_t*>(testData.data()),
		reinterpret_cast<const uint8_t*>(testData.data()) + testData.size());

	// A CachedFragment for CacheStagingFragmentForInjection's GetFetchBuffer call.
	auto chunkBuffer = std::make_shared<CachedFragment>();

	mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->pts = 100.0;
	dlInfo->fragmentDurationSec = 2.0;
	dlInfo->isDiscontinuity = false;
	dlInfo->isInitSegment = false;
	dlInfo->absolutePosition = 500.0;
	dlInfo->mediaType = eMEDIATYPE_VIDEO;

	// --- Mock expectations ---
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.WillRepeatedly(Return(true));

	// TSB session manager is non-null to trigger the CheckEos path.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBSessionManager())
		.WillOnce(Return(mTsbSessionMgr.get()));

	// IsLocalTSBInjection: true in CheckEos, false after SetLocalTSBInjection(false).
	{
		InSequence seq;
		EXPECT_CALL(*g_mockMediaTrack, IsLocalTSBInjection())
			.WillOnce(Return(true));   // CheckEos
		EXPECT_CALL(*g_mockMediaTrack, SetLocalTSBInjection(false))
			.Times(1);
		EXPECT_CALL(*g_mockMediaTrack, IsLocalTSBInjection())
			.WillRepeatedly(Return(false));   // Subsequent checks
	}

	// TSB reader returns EOS so CheckEos returns true.
	EXPECT_CALL(*g_mockTSBSessionManager, GetTsbReader(eMEDIATYPE_VIDEO))
		.WillRepeatedly(Return(mTsbReader));
	EXPECT_CALL(*g_mockTSBReader, IsEos())
		.WillRepeatedly(Return(true));

	// EnqueueWrite calls context->GetPeriod()->GetId().
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetPeriod())
		.WillOnce(Return(&dummyPeriod));

	// LLDash chunk mode off: the LLD CacheTsbFragment branch inside CheckEos is
	// skipped; the SLD re-cache path below runs via CacheStagingFragmentForInjection.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode())
		.WillRepeatedly(Return(false));

	// ** KEY EXPECTATION ** — the behaviour under test.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, UpdateLocalAAMPTsbInjection())
		.Times(1);

	// Else block: SLD re-cache via CacheStagingFragmentForInjection.
	EXPECT_CALL(*g_mockMediaTrack, GetFetchBuffer(true))
		.WillOnce(Return(chunkBuffer.get()));
	EXPECT_CALL(*g_mockMediaTrack, UpdateTSAfterFetch());

	// --- Execute ---
	EXPECT_NO_THROW(mMediaStreamContext->OnFragmentDownloadSuccess(dlInfo));
}

// ---------------------------------------------------------------------------
// CacheTsbFragment: move semantics transfer data without copying
// ---------------------------------------------------------------------------

/**
 * @brief Verify that CacheTsbFragment uses move semantics to transfer
 *        fragment data into the ring buffer slot, avoiding a deep copy.
 *
 * The source shared_ptr is passed by value (not moved at the call site) so
 * that sourceFragment still points to the same CachedFragment object after
 * the call.  The move assignment inside CacheTsbFragment empties that object,
 * which is then observable through sourceFragment.  If the implementation
 * were changed to Copy() instead of move, sourceFragment->fragment would
 * still hold the original data and the source-empty assertions below would
 * fail, catching the regression.
 */
TEST_F(FragmentDownloadTests, CacheTsbFragment_MoveSemantics_TransfersOwnership)
{
	// --- Arrange ---
	constexpr std::string_view testPayload{"MOVE_SEMANTICS_TEST_DATA"};
	auto sourceFragment = std::make_shared<CachedFragment>();
	sourceFragment->fragment.assign(
		reinterpret_cast<const uint8_t*>(testPayload.data()),
		reinterpret_cast<const uint8_t*>(testPayload.data()) + testPayload.size());
	sourceFragment->position = 42.0;
	sourceFragment->duration = 2.0;
	sourceFragment->initFragment = true;
	sourceFragment->discontinuity = true;

	// The ring buffer slot that GetFetchBuffer will return.
	auto ringBufferSlot = std::make_shared<CachedFragment>();

	// WaitForCachedFragmentInjected is handled by the fake (always returns true).
	EXPECT_CALL(*g_mockMediaTrack, GetFetchBuffer(true))
		.WillOnce(Return(ringBufferSlot.get()));
	EXPECT_CALL(*g_mockMediaTrack, UpdateTSAfterFetch());

	// --- Act ---
	// std::move transfers the shared_ptr into the && parameter without
	// decrementing the ref count, so sourceFragment still aliases the same
	// CachedFragment after the call.  The move assignment inside
	// CacheTsbFragment empties that object, observable through sourceFragment.
	bool result = mMediaStreamContext->CacheTsbFragment(std::move(sourceFragment));

	// --- Assert ---
	EXPECT_TRUE(result);

	// Destination ring buffer slot must own the data.
	EXPECT_EQ(ringBufferSlot->fragment.size(), testPayload.size());
	EXPECT_DOUBLE_EQ(ringBufferSlot->position, 42.0);
	EXPECT_DOUBLE_EQ(ringBufferSlot->duration, 2.0);
	EXPECT_TRUE(ringBufferSlot->initFragment);
	EXPECT_TRUE(ringBufferSlot->discontinuity);

	// Source CachedFragment must be in a moved-from (empty) state, proving
	// that a move — not a copy — transferred the payload.
	EXPECT_TRUE(sourceFragment->fragment.empty());
	EXPECT_DOUBLE_EQ(sourceFragment->position, 0.0);
	EXPECT_DOUBLE_EQ(sourceFragment->duration, 0.0);
	EXPECT_FALSE(sourceFragment->initFragment);
	EXPECT_FALSE(sourceFragment->discontinuity);
}

// ---------------------------------------------------------------------------
// Regression: wasUnderFlowActive guard prevents discarding the recovery fragment
// ---------------------------------------------------------------------------
// The hook defined in FakeStreamAbstractionAamp.cpp is called inside
// NotifyVideoFragmentToUnderflowMonitor. Tests in this binary can register a
// callback to simulate state changes that happen between the wasUnderFlowActive
// snapshot and the discard check.
extern std::function<void()> g_notifyVideoFragmentSideEffect;

/**
 * @brief Regression test for the wasUnderFlowActive guard in OnFragmentDownloadSuccess.
 *
 * The race this test replicates:
 *   1. wasUnderFlowActive is snapshotted as true (mBufUnderFlowStatus == true).
 *   2. NotifyVideoFragmentToUnderflowMonitor calls SetBufferingState(false), clearing
 *      mBufUnderFlowStatus and resuming the GStreamer pipeline.
 *   3. GStreamer fires a buffering(0) event on a separate thread, re-setting
 *      mSinkPaused = true before the discard check runs.
 *   4. At the discard check the state is:
 *        isPipelinePaused        = true   (mSinkPaused re-set by step 3)
 *        !GetBufUnderFlowStatus()= true   (cleared in step 2)
 *        !wasUnderFlowActive     = false  (captured as true in step 1)
 *
 * Without the guard the discard condition would be:
 *   tsbSessionManager && isPipelinePaused && !GetBufUnderFlowStatus()
 *   = true && true && true → fragment DISCARDED (stall bug)
 *
 * With the guard (!wasUnderFlowActive must also be true):
 *   condition = true && true && true && false → false → fragment INJECTED (correct)
 *
 * The g_notifyVideoFragmentSideEffect hook simulates steps 2+3 atomically
 * within the notify call so the discard check sees the post-race state.
 *
 * Using an empty cachedFragment avoids the EnqueueWrite/GetPeriod path while
 * still exercising the discard check with a non-null tsbSessionManager.
 */
TEST_F(FragmentDownloadTests, OnFragmentDownloadSuccess_UnderflowRecoveryRace_FragmentInjected)
{
	// --- Arrange ---
	// (1) Underflow is active when wasUnderFlowActive is snapshotted.
	mPrivateInstanceAAMP->SetBufUnderFlowStatus(true);
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	// (2+3) The side effect simulates SetBufferingState(false) + buffering(0) race.
	g_notifyVideoFragmentSideEffect = [this]()
	{
		mPrivateInstanceAAMP->ResetBufUnderFlowStatus(); // cleared by SetBufferingState(false)
		mPrivateInstanceAAMP->mSinkPaused.store(true);  // re-set by GStreamer buffering(0)
	};

	// Pre-populate the staging fragment so CacheStagingFragmentForInjection has
	// data to write.
	// An empty fragment would short-circuit through the "Empty cachedFragment ignored"
	// warning path, preventing GetFetchBuffer from ever being called.
	// EnqueueWrite (fake no-op) evaluates context->GetPeriod()->GetId() as an
	// argument, so GetPeriod() must be stubbed to return a valid period.
	static constexpr uint8_t kTestData[] = {0xAA, 0xBB, 0xCC, 0xDD};
	mMediaStreamContext->mStagingFragment.fragment.assign(
		kTestData, kTestData + sizeof(kTestData));

	DummyPeriod dummyPeriod;
	// A CachedFragment for CacheStagingFragmentForInjection's GetFetchBuffer call.
	auto chunkBuffer = std::make_shared<CachedFragment>();

	// --- Mock setup ---
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBSessionManager())
		.WillOnce(Return(mMockTSBSessionMgr.get())); // non-null → discard guard activates
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode())
		.WillRepeatedly(Return(false));
	// EnqueueWrite evaluates context->GetPeriod()->GetId() as an argument.
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetPeriod())
		.WillOnce(Return(&dummyPeriod));

	// KEY assertion: GetFetchBuffer + UpdateTSAfterFetch are called iff
	// the fragment is NOT discarded.  Without the !wasUnderFlowActive guard the
	// discard path would be taken and neither call would occur (stall bug).
	EXPECT_CALL(*g_mockMediaTrack, GetFetchBuffer(true))
		.WillOnce(Return(chunkBuffer.get()));
	EXPECT_CALL(*g_mockMediaTrack, UpdateTSAfterFetch()).Times(1);
	// IsLocalTSBInjection() is checked in the discard-guard condition;
	// must be non-blocking with StrictMock.
	EXPECT_CALL(*g_mockMediaTrack, IsLocalTSBInjection()).WillRepeatedly(Return(false));

	// --- Build dlInfo ---
	mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->pts                = 10.0;
	dlInfo->absolutePosition   = 10.0;
	dlInfo->fragmentDurationSec= 2.0;
	dlInfo->isDiscontinuity    = false;
	dlInfo->isInitSegment      = false;
	dlInfo->mediaType          = eMEDIATYPE_VIDEO;
	dlInfo->url                = "http://example.com/fragment";

	// --- Execute ---
	EXPECT_NO_THROW(mMediaStreamContext->OnFragmentDownloadSuccess(dlInfo));

	// --- Cleanup ---
	g_notifyVideoFragmentSideEffect = nullptr;
}

// ---------------------------------------------------------------------------
// Live injection stalled with AAMP TSB: completion and chunk caching
// ---------------------------------------------------------------------------

/**
 * @brief Fixture that latches "live injection stalled" through DownloadFragment()
 *        (injection cache full while PLAYING), then lets tests drive fragment
 *        completion and chunk caching in the stalled / resumed states.
 */
class TsbLiveInjectionStallTests : public FragmentDownloadTests
{
protected:
	static constexpr double kFragmentDurationSec = 2.0;
	static constexpr int kRetuneTaskId = 1;

	/**
	 * @brief Recovery removes the retune task that is still queued.
	 */
	void ExpectRetuneCancelled()
	{
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, RemoveAsyncTask(kRetuneTaskId)).WillOnce(Return(true));
	}

	void LatchLiveInjectionStall()
	{
		mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
		mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
		mPrivateInstanceAAMP->mSinkPaused.store(false);

		EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
			.WillRepeatedly(Return(10000));
		EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull())
			.WillRepeatedly(Invoke([this]() { return mCacheFull; }));
		AdvanceClockOnEachWait(1000);
		EXPECT_CALL(*g_mockMediaTrack, IsLocalTSBInjection()).WillRepeatedly(Return(false));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBSessionManager())
			.WillRepeatedly(Return(mMockTSBSessionMgr.get()));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP,
			ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
			.WillOnce(Return(kRetuneTaskId));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, _))
			.WillRepeatedly(Return(true));
		EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetPeriod()).WillRepeatedly(Return(&mPeriod));

		mCacheFull = true;
		ASSERT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
		ASSERT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());
	}

	DownloadInfoPtr PrepareCompletedFragment()
	{
		static constexpr uint8_t kTestData[] = {0xAA, 0xBB, 0xCC, 0xDD};
		mMediaStreamContext->mStagingFragment.fragment.assign(std::begin(kTestData), std::end(kTestData));
		mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
		DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
		dlInfo->pts = 10.0;
		dlInfo->absolutePosition = 10.0;
		dlInfo->fragmentDurationSec = kFragmentDurationSec;
		dlInfo->mediaType = eMEDIATYPE_VIDEO;
		dlInfo->url = "http://example.com/fragment";
		return dlInfo;
	}

	void PrepareChunkDownload()
	{
		mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
		mMediaStreamContext->mActiveDownloadInfo->timeScale = 90000;
	}

	bool CacheChunk()
	{
		static constexpr uint8_t kChunk[] = {0x01, 0x02, 0x03, 0x04};
		return mMediaStreamContext->CacheFragmentChunk(eMEDIATYPE_VIDEO, kChunk, sizeof(kChunk),
			"http://example.com/fragment", 0, 90000);
	}

	bool mCacheFull{true};
	DummyPeriod mPeriod;
};

/**
 * @brief While live injection is stalled, a completed fragment is written to the
 *        TSB and its buffer accounting is consumed, but it is not cached for
 *        injection; chunks are skipped without blocking on the injection cache.
 */
TEST_F(TsbLiveInjectionStallTests, Stalled_BypassesInjectionCacheAndWritesTsb)
{
	LatchLiveInjectionStall();

	// GetFetchBuffer() is not expected (StrictMock): nothing may be cached for injection.
	PrepareChunkDownload();
	EXPECT_TRUE(CacheChunk());

	DownloadInfoPtr dlInfo = PrepareCompletedFragment();
	EXPECT_CALL(*g_mockTSBSessionManager, EnqueueWrite(_, _, _)).Times(1);
	EXPECT_CALL(*g_mockAampTimeBasedBufferManager, ConsumeBuffer(kFragmentDurationSec)).Times(1);
	mMediaStreamContext->OnFragmentDownloadSuccess(dlInfo);
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());
}

/**
 * @brief Once the injection cache drains the stall latch clears and both chunks
 *        and completed fragments are cached for injection again.
 */
TEST_F(TsbLiveInjectionStallTests, StallCleared_ResumesInjectionCaching)
{
	LatchLiveInjectionStall();

	ExpectRetuneCancelled();
	mCacheFull = false;
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	ASSERT_FALSE(mMediaStreamContext->IsLiveInjectionStalled());

	CachedFragment chunkSlot;
	CachedFragment fragmentSlot;
	EXPECT_CALL(*g_mockMediaTrack, GetFetchBuffer(true))
		.WillOnce(Return(&chunkSlot))
		.WillOnce(Return(&fragmentSlot));
	EXPECT_CALL(*g_mockMediaTrack, UpdateTSAfterFetch()).Times(2);

	PrepareChunkDownload();
	EXPECT_TRUE(CacheChunk());
	EXPECT_FALSE(chunkSlot.fragment.empty());

	DownloadInfoPtr dlInfo = PrepareCompletedFragment();
	EXPECT_CALL(*g_mockTSBSessionManager, EnqueueWrite(_, _, _)).Times(1);
	EXPECT_CALL(*g_mockAampTimeBasedBufferManager, ConsumeBuffer(kFragmentDurationSec)).Times(1);
	mMediaStreamContext->OnFragmentDownloadSuccess(dlInfo);
	EXPECT_FALSE(fragmentSlot.fragment.empty());
	aamp_utils::ClearAndRelease(chunkSlot.fragment);
	aamp_utils::ClearAndRelease(fragmentSlot.fragment);
}

/**
 * @brief An init segment that completes while stalled is written to the TSB but
 *        not injected. If injection then resumes without a retune it is replayed
 *        into the injection cache, so later media has its init.
 */
TEST_F(TsbLiveInjectionStallTests, StalledInitSegment_ReplayedWhenInjectionResumes)
{
	LatchLiveInjectionStall();

	DownloadInfoPtr initInfo = PrepareCompletedFragment();
	initInfo->isInitSegment = true;
	mMediaStreamContext->mStagingFragment.initFragment = true;
	EXPECT_CALL(*g_mockTSBSessionManager, EnqueueWrite(_, _, _)).Times(1);
	EXPECT_CALL(*g_mockAampTimeBasedBufferManager, ConsumeBuffer(_)).Times(1);
	// GetFetchBuffer() is not expected yet (StrictMock): nothing is injected while stalled.
	mMediaStreamContext->OnFragmentDownloadSuccess(initInfo);
	ASSERT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());

	CachedFragment initSlot;
	EXPECT_CALL(*g_mockMediaTrack, GetFetchBuffer(true)).WillOnce(Return(&initSlot));
	EXPECT_CALL(*g_mockMediaTrack, UpdateTSAfterFetch()).Times(1);
	ExpectRetuneCancelled();
	mCacheFull = false;
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_FALSE(mMediaStreamContext->IsLiveInjectionStalled());
	EXPECT_FALSE(initSlot.fragment.empty());
	EXPECT_TRUE(initSlot.initFragment);
	aamp_utils::ClearAndRelease(initSlot.fragment);
}

/**
 * @brief Replaying the held init segment takes the last free cache slot and the
 *        injector stops again: the download must still use the bounded wait, so
 *        the stall is declared again instead of the cache blocking TSB writes.
 */
TEST_F(TsbLiveInjectionStallTests, StalledInitReplayFillsLastSlot_StallDeclaredAgain)
{
	constexpr int kSecondRetuneTaskId = 2;
	LatchLiveInjectionStall();

	DownloadInfoPtr initInfo = PrepareCompletedFragment();
	initInfo->isInitSegment = true;
	mMediaStreamContext->mStagingFragment.initFragment = true;
	EXPECT_CALL(*g_mockTSBSessionManager, EnqueueWrite(_, _, _)).Times(1);
	EXPECT_CALL(*g_mockAampTimeBasedBufferManager, ConsumeBuffer(_)).Times(1);
	mMediaStreamContext->OnFragmentDownloadSuccess(initInfo);
	ASSERT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());

	CachedFragment initSlot;
	EXPECT_CALL(*g_mockMediaTrack, GetFetchBuffer(true)).WillOnce(Invoke([&]() {
		mCacheFull = true;
		return &initSlot;
	}));
	EXPECT_CALL(*g_mockMediaTrack, UpdateTSAfterFetch()).Times(1);
	ExpectRetuneCancelled();
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
		.WillOnce(Return(kSecondRetuneTaskId));
	mCacheFull = false;
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
	EXPECT_TRUE(initSlot.initFragment);
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());
	aamp_utils::ClearAndRelease(initSlot.fragment);
}

/**
 * @brief A retune restarts injection from the TSB, which supplies its own init,
 *        so the init segment skipped while stalled is dropped, not replayed.
 */
TEST_F(TsbLiveInjectionStallTests, StalledInitSegment_DroppedWhenLatchCleared)
{
	LatchLiveInjectionStall();

	DownloadInfoPtr initInfo = PrepareCompletedFragment();
	initInfo->isInitSegment = true;
	mMediaStreamContext->mStagingFragment.initFragment = true;
	EXPECT_CALL(*g_mockTSBSessionManager, EnqueueWrite(_, _, _)).Times(1);
	EXPECT_CALL(*g_mockAampTimeBasedBufferManager, ConsumeBuffer(_)).Times(1);
	mMediaStreamContext->OnFragmentDownloadSuccess(initInfo);

	ExpectRetuneCancelled();
	mMediaStreamContext->ClearLiveInjectionStalled();
	mCacheFull = false;
	// GetFetchBuffer() is not expected (StrictMock): the held init was discarded.
	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(MakeMediaDownloadInfo()));
}

/**
 * @brief A retune restarts injection and clears the latch.
 */
TEST_F(TsbLiveInjectionStallTests, ClearLiveInjectionStalled_ResumesInjectionCaching)
{
	LatchLiveInjectionStall();

	// The retune restarted injection, so the injection cache is draining again.
	mCacheFull = false;
	ExpectRetuneCancelled();
	mMediaStreamContext->ClearLiveInjectionStalled();
	EXPECT_FALSE(mMediaStreamContext->IsLiveInjectionStalled());

	CachedFragment chunkSlot;
	EXPECT_CALL(*g_mockMediaTrack, GetFetchBuffer(true)).WillOnce(Return(&chunkSlot));
	EXPECT_CALL(*g_mockMediaTrack, UpdateTSAfterFetch()).Times(1);
	PrepareChunkDownload();
	EXPECT_TRUE(CacheChunk());
	EXPECT_FALSE(chunkSlot.fragment.empty());
	aamp_utils::ClearAndRelease(chunkSlot.fragment);
}

/**
 * @brief After a retune the latch may still be set when the TSB reader reaches the
 *        live edge. The hand-over must clear it so the live-edge fragment is cached
 *        for injection rather than discarded.
 */
TEST_F(TsbLiveInjectionStallTests, TsbToLiveHandover_ClearsLatchAndCachesLiveEdgeFragment)
{
	LatchLiveInjectionStall();

	mStreamAbstractionAAMP_MPD->mTuneType = eTUNETYPE_SEEKTOLIVE;
	{
		InSequence seq;
		EXPECT_CALL(*g_mockMediaTrack, IsLocalTSBInjection()).WillOnce(Return(true)); // CheckEos
		EXPECT_CALL(*g_mockMediaTrack, SetLocalTSBInjection(false)).Times(1);
		EXPECT_CALL(*g_mockMediaTrack, IsLocalTSBInjection()).WillRepeatedly(Return(false));
	}
	EXPECT_CALL(*g_mockTSBSessionManager, GetTsbReader(eMEDIATYPE_VIDEO)).WillRepeatedly(Return(mTsbReader));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, UpdateLocalAAMPTsbInjection()).Times(1);
	ExpectRetuneCancelled();

	CachedFragment fragmentSlot;
	EXPECT_CALL(*g_mockMediaTrack, GetFetchBuffer(true)).WillOnce(Return(&fragmentSlot));
	EXPECT_CALL(*g_mockMediaTrack, UpdateTSAfterFetch()).Times(1);
	EXPECT_CALL(*g_mockTSBSessionManager, EnqueueWrite(_, _, _)).Times(1);
	EXPECT_CALL(*g_mockAampTimeBasedBufferManager, ConsumeBuffer(_)).Times(1);

	mMediaStreamContext->OnFragmentDownloadSuccess(PrepareCompletedFragment());
	EXPECT_FALSE(mMediaStreamContext->IsLiveInjectionStalled());
	EXPECT_FALSE(fragmentSlot.fragment.empty());
	aamp_utils::ClearAndRelease(fragmentSlot.fragment);
}

/**
 * @brief The injection cache fills while a chunked transfer is in progress: the
 *        wait for a free slot is bounded, so the stall is declared from the chunk
 *        callback, the chunk is skipped (reported as handled) and a retune is
 *        scheduled.
 */
TEST_F(FragmentDownloadTests, CacheFragmentChunk_TsbCacheFullMidTransfer_DeclaresStallAndSkipsChunk)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mSinkPaused.store(false);

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_StallTimeoutMS))
		.WillRepeatedly(Return(0));
	EXPECT_CALL(*g_mockMediaTrack, IsFragmentCacheFull()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaTrack, WaitForFreeFragmentAvailable(_)).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		ScheduleAsyncTask(_, _, std::string("LiveInjectionStalledRetune")))
		.WillOnce(Return(1));

	mMediaStreamContext->mActiveDownloadInfo = std::make_shared<DownloadInfo>();
	static constexpr uint8_t kChunk[] = {0x01, 0x02, 0x03, 0x04};
	// GetFetchBuffer() is not expected (StrictMock): the chunk must not be cached.
	EXPECT_TRUE(mMediaStreamContext->CacheFragmentChunk(eMEDIATYPE_VIDEO, kChunk, sizeof(kChunk),
		"http://example.com/fragment", 0, 90000));
	EXPECT_TRUE(mMediaStreamContext->IsLiveInjectionStalled());
}

// ---------------------------------------------------------------------------
// Shared SIDX test fixture data
// ---------------------------------------------------------------------------
// Minimal SIDX box with 2 references.
// Reference 0: referenced_size = 0x4000 = 16384 bytes, duration 2000 ticks
// Reference 1: referenced_size = 0x3000 = 12288 bytes, duration 2000 ticks
// timescale = 1000, first_offset = 0
static const uint8_t kSidxBoxForABRTest[] = {
	0x00, 0x00, 0x00, 0x38,  // Box size = 56
	0x73, 0x69, 0x64, 0x78,  // Type = 'sidx'
	0x00, 0x00, 0x00, 0x00,  // version=0, flags=0
	0x00, 0x00, 0x00, 0x01,  // reference_ID = 1
	0x00, 0x00, 0x03, 0xE8,  // timescale = 1000
	0x00, 0x00, 0x00, 0x00,  // earliest_presentation_time = 0
	0x00, 0x00, 0x00, 0x00,  // first_offset = 0
	0x00, 0x00,              // reserved
	0x00, 0x02,              // reference_count = 2
	0x00, 0x00, 0x40, 0x00,  // Ref 0: referenced_size = 16384
	0x00, 0x00, 0x07, 0xD0,  // Ref 0: referenced_duration = 2000
	0x90, 0x00, 0x00, 0x00,  // Ref 0: SAP info
	0x00, 0x00, 0x30, 0x00,  // Ref 1: referenced_size = 12288
	0x00, 0x00, 0x07, 0xD0,  // Ref 1: referenced_duration = 2000
	0x90, 0x00, 0x00, 0x00,  // Ref 1: SAP info
};

// ---------------------------------------------------------------------------
// SegmentBase ABR switch byte range
// ---------------------------------------------------------------------------

/**
 * @brief DownloadFragment's ABR-switch branch computes no byte range when the
 *        index has been cleared.
 */
TEST_F(FragmentDownloadTests, DownloadFragment_SegmentBase_ABRSwitch_ClearedIndex_NoRange)
{
	mMediaStreamContext->IDX.LoadIfEmpty(std::vector<uint8_t>(kSidxBoxForABRTest,
	                                                          kSidxBoxForABRTest + sizeof(kSidxBoxForABRTest)));
	mMediaStreamContext->IDX.AnchorAndOffsetOf(1000, 0);
	mMediaStreamContext->IDX.Clear();

	mMediaStreamContext->fragmentDescriptor.Bandwidth = 5000000;
	auto dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->bandwidth     = 1400000; // differs → ABR-switch branch
	dlInfo->fragmentIndex = 0;
	dlInfo->isInitSegment = false;
	// uriList empty → returns false before network I/O.
	EXPECT_FALSE(mMediaStreamContext->DownloadFragment(dlInfo));
	EXPECT_TRUE(dlInfo->range.empty());
}

/**
 * @brief DownloadFragment's ABR-switch branch computes the byte range from the
 *        index base offset.
 *
 * Segment 1 starts at base (1000) + ref[0].size (16384) = 17384 and ends
 * ref[1].size (12288) later, so the range is "17384-29671".
 */
TEST_F(FragmentDownloadTests, DownloadFragment_SegmentBase_ABRSwitch_UsesIdxBaseOffset)
{
	mMediaStreamContext->fragmentDescriptor.Bandwidth = 5000000;

	mMediaStreamContext->IDX.LoadIfEmpty(std::vector<uint8_t>(kSidxBoxForABRTest, kSidxBoxForABRTest + sizeof(kSidxBoxForABRTest)));
	mMediaStreamContext->IDX.AnchorAndOffsetOf(1000, 0);
	mMediaStreamContext->fragmentIndex = 1;

	auto dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->bandwidth     = 1400000;   // differs from fragmentDescriptor.Bandwidth
	dlInfo->fragmentIndex = 1;
	dlInfo->isInitSegment = false;

	// uriList is empty: the range is computed, then DownloadFragment returns
	// false before any network request.
	EXPECT_FALSE(mMediaStreamContext->DownloadFragment(dlInfo));
	EXPECT_EQ(dlInfo->range, "17384-29671");
	EXPECT_DOUBLE_EQ(dlInfo->fragmentDurationSec, 2.0);
}

// ============================================================================
// VOD iframe synthesis abort flag tests
// ============================================================================

/**
 * @brief Helper: set up the minimum mocks needed for a non-LLD DownloadFragment
 *        that reaches the GetFile call.
 *
 * The caller should set EXPECT_CALL for GetFile itself with whatever argument
 * matchers are needed for the specific test.
 */
static void SetupDownloadFragmentBaseMocks()
{
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection())
		.WillRepeatedly(Return(false));
}

/**
 * @brief Verify synthesizeIframeAbort=true when trickplay rate + synthesizeIframeForVOD is enabled.
 *
 * Conditions that should produce doSynthesizeAbort=true:
 *   - Non-init video segment
 *   - rate != AAMP_NORMAL_PLAY_RATE (trickplay, e.g. 4x)
 *   - rate != AAMP_RATE_PAUSE (not paused)
 *   - mediaType == eMEDIATYPE_VIDEO  (track is VIDEO)
 *   - IsVODIframeSynthesisEnabled() == true
 *       => eAAMPConfig_SynthesizeIframeForVOD set AND !mIsLive AND !mLocalAAMPTsb
 */
TEST_F(FragmentDownloadTests, SynthesizeAbort_TrickplayVOD_FlagIsTrue)
{
	// Trickplay at 4x forward — triggers synthesis abort.
	mPrivateInstanceAAMP->rate = 4;

	// IsVODSynthesisActive() must return true so doSynthesizeAbort=true.
	// The default mStreamAbstractionAAMP_MPD has mVODSynthesisIframeActive=false,
	// so rebuild mMediaStreamContext with the mock MPD as context and configure
	// the virtual override to return true.
	delete mMediaStreamContext;
	ON_CALL(*mMockStreamAbstractionAAMP_MPD, IsVODSynthesisActive())
		.WillByDefault(Return(true));
	mMediaStreamContext = new TestableMediaStreamContext(
		eTRACK_VIDEO, mMockStreamAbstractionAAMP_MPD.get(), mPrivateInstanceAAMP, "SAMPLETEXT");

	// mIsLive and mLocalAAMPTsb are both false by default in the fake, so
	// IsVODIframeSynthesisEnabled() will return true when the config flag is set.
	// NiceMock returns false for all IsConfigSet calls by default; override only
	// the synthesis flag so IsVODIframeSynthesisEnabled() returns true.
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_SynthesizeIframeForVOD))
		.WillRepeatedly(Return(true));

	SetupDownloadFragmentBaseMocks();

	// The 15th argument (synthesizeIframeAbort) must be true.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, true))
		.WillOnce(Return(true));

	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/segment.mp4";
	dlInfo->url            = "http://example.com/segment.mp4";
	dlInfo->isInitSegment  = false;

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(dlInfo));
}

/**
 * @brief Verify synthesizeIframeAbort=false at normal play rate even when the
 *        synthesizeIframeForVOD config flag is enabled.
 *
 * doSynthesizeAbort requires iCurrentRate != AAMP_NORMAL_PLAY_RATE.
 */
TEST_F(FragmentDownloadTests, SynthesizeAbort_NormalRate_FlagIsFalse)
{
	// Normal play rate — synthesis abort must not be requested.
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;

	// Even with the config flag set, normal rate must not trigger synthesis abort.
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_SynthesizeIframeForVOD))
		.WillRepeatedly(Return(true));

	SetupDownloadFragmentBaseMocks();

	// synthesizeIframeAbort must be false.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, false))
		.WillOnce(Return(true));

	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/segment.mp4";
	dlInfo->url            = "http://example.com/segment.mp4";
	dlInfo->isInitSegment  = false;

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(dlInfo));
}

/**
 * @brief Verify synthesizeIframeAbort=false when synthesizeIframeForVOD config is disabled,
 *        even when playing at a trickplay rate.
 */
TEST_F(FragmentDownloadTests, SynthesizeAbort_ConfigDisabled_FlagIsFalse)
{
	// Trickplay rate but feature disabled.
	mPrivateInstanceAAMP->rate = 4;

	// NiceMock default: all IsConfigSet calls return false — synthesis disabled.

	SetupDownloadFragmentBaseMocks();

	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, false))
		.WillOnce(Return(true));

	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/segment.mp4";
	dlInfo->url            = "http://example.com/segment.mp4";
	dlInfo->isInitSegment  = false;

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(dlInfo));
}

/**
 * @brief Verify synthesizeIframeAbort=false for init segments even at trickplay rate
 *        with synthesizeIframeForVOD enabled.
 *
 * doSynthesizeAbort has a !initSegment guard; init segments must never be aborted.
 */
TEST_F(FragmentDownloadTests, SynthesizeAbort_InitSegment_FlagIsFalse)
{
	mPrivateInstanceAAMP->rate = 4;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_SynthesizeIframeForVOD))
		.WillRepeatedly(Return(true));

	SetupDownloadFragmentBaseMocks();

	// synthesizeIframeAbort must be false for init segments.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		GetFile(_, _, _, _, _, _, _, _, _, _, _, _, _, _, false))
		.WillOnce(Return(true));

	DownloadInfoPtr dlInfo = std::make_shared<DownloadInfo>();
	dlInfo->uriList[0].url = "http://example.com/init.mp4";
	dlInfo->url            = "http://example.com/init.mp4";
	dlInfo->isInitSegment  = true;

	EXPECT_TRUE(mMediaStreamContext->DownloadFragment(dlInfo));
}

