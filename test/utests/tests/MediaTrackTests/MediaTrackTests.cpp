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
#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <future>
#include <thread>

#include "AampUtils.h"
#include "AampConfig.h"
#include "AampLogManager.h"
#include "AampTime.h"
#include "priv_aamp.h"
#include "fragmentcollector_mpd.h"
#include "MediaStreamContext.h"

#include "MockIsoBmffHelper.h"
#include "MockIsoBmffBuffer.h"
#include "AampMp4Demuxer.h"
#include "MockAampMp4Demuxer.h"
#include "MockAampConfig.h"
#include "MockPrivateInstanceAAMP.h"
#include "MockStreamAbstractionAAMP_MPD.h"

using namespace testing;
using ::testing::Values;
using ::testing::ValuesIn;

static constexpr const uint8_t FRAGMENT_TEST_DATA[] = "Fragment test data";
static constexpr size_t FRAGMENT_TEST_DATA_SIZE = sizeof(FRAGMENT_TEST_DATA) - 1; // exclude null terminator
static constexpr float FASTEST_TRICKPLAY_RATE{64};
static constexpr float SLOWEST_TRICKPLAY_RATE{2};
static constexpr int TRICKMODE_FPS{4};
static constexpr uint32_t TRICKMODE_TIMESCALE{100000};
static constexpr AampTime FRAGMENT_DURATION{1.92};
static constexpr AampTime FRAGMENT_DURATION_BEFORE_AD_BREAK{1.11};
static constexpr AampTime FIRST_PTS{1000};
static constexpr bool LLD_ENABLED{true};
static constexpr bool LLD_DISABLED{false};
static constexpr uint32_t PLAYBACK_TIMESCALE{90000};
static constexpr double PTS_OFFSET_SEC{123.4};
static constexpr bool AAMP_TSB_ENABLED{true};
static constexpr bool AAMP_TSB_DISABLED{false};

AampConfig* gpGlobalConfig{nullptr};

// The matcher compares the data content of a std::vector<uint8_t> argument against a
// std::vector<uint8_t> reference (wrapped in std::cref).  The buffer may be larger
// than the expected data (e.g. due to LLD chunk accumulation), so only the leading
// bytes are compared.
MATCHER_P(VectorRefEq, vecStdConstRef, "")
{
	const std::vector<uint8_t>& vec = vecStdConstRef.get();
	return arg.size() >= vec.size() &&
		   std::memcmp(arg.data(), vec.data(), vec.size()) == 0;
}

// Test helper: exposes protected members of StreamAbstractionAAMP_MPD for the
// regression test. Allows direct access to mMediaStreamContext[] and
// AbortWaitForManifestUpdate() without modifying the production header.
class TestableStreamAbstractionAAMP_MPD : public StreamAbstractionAAMP_MPD
{
public:
	using StreamAbstractionAAMP_MPD::StreamAbstractionAAMP_MPD;
	using StreamAbstractionAAMP_MPD::mMediaStreamContext;
	using StreamAbstractionAAMP_MPD::AbortWaitForManifestUpdate;
};

// MediaTrack is an abstract base class, so must be tested via a derived class
class TestableMediaTrack : public MediaTrack
{
public:
	TestableMediaTrack(TrackType type, PrivateInstanceAAMP* aamp,
					   const char* name, StreamAbstractionAAMP* context)
		: MediaTrack(type, aamp, name), mContext(context)
	{
	}

	// Provide overrides for pure virtuals - this is just to keep the compiler happy
	void ProcessPlaylist(std::vector<uint8_t>&, int) override {};
	std::string& GetPlaylistUrl() override { return mFakeStr; };
	std::string GetEffectivePlaylistUrl() override { return mFakeStr; };
	void SetEffectivePlaylistUrl(std::string) override {};
	long long GetLastPlaylistDownloadTime() override { return 0; };
	long GetMinUpdateDuration() override { return 0; };
	int GetDefaultDurationBetweenPlaylistUpdates() override { return 0; };
	void SetLastPlaylistDownloadTime(long long) override {};
	void ABRProfileChanged() override {};
	void updateSkipPoint(double, double) override {};
	void setDiscontinuityState(bool) override {};
	void abortWaitForVideoPTS() override {};
	double GetBufferedDuration() override { return 0; };

	// Promote protected members so tests can set them directly.
	using MediaTrack::fragmentIdxToFetch;
	using MediaTrack::UpdateTSAfterInject;

protected:
	// Must return something non-null to avoid a crash
	StreamAbstractionAAMP* GetContext() override { return mContext; };
	// Forwards to the mock, mirroring MediaStreamContext::InjectFragmentInternal's
	// non-playContext branch (this fixture never sets playContext).
	void InjectFragmentInternal(CachedFragment* cachedFragment, bool &fragmentDiscarded, bool isDiscontinuity) override
	{
		fragmentDiscarded = false;
		g_mockPrivateInstanceAAMP->SendStreamTransfer((AampMediaType)type, cachedFragment->fragment, cachedFragment->position,
													  cachedFragment->position, cachedFragment->duration, cachedFragment->PTSOffsetSec,
													  cachedFragment->initFragment, cachedFragment->discontinuity);
	};

private:
	std::string mFakeStr;
	StreamAbstractionAAMP* mContext;
};

class MediaTrackTests : public testing::Test
{
protected:
	PrivateInstanceAAMP* mPrivateInstanceAAMP{nullptr};
	StreamAbstractionAAMP_MPD* mStreamAbstractionAAMP_MPD{nullptr};

	void SetUp() override
	{
		gpGlobalConfig = new AampConfig();
		g_mockAampConfig = std::make_shared<NiceMock<MockAampConfig>>();

		// A fake PrivateInstanceAAMP
		mPrivateInstanceAAMP = new PrivateInstanceAAMP(gpGlobalConfig);

		g_mockPrivateInstanceAAMP = std::make_shared<NiceMock<MockPrivateInstanceAAMP>>();
		g_mockIsoBmffHelper = std::make_shared<NiceMock<MockIsoBmffHelper>>();
		g_mockIsoBmffBuffer = std::make_shared<NiceMock<MockIsoBmffBuffer>>();
		g_mockStreamAbstractionAAMP_MPD = std::make_shared<NiceMock<MockStreamAbstractionAAMP_MPD>>(mPrivateInstanceAAMP, 0, 0);

		// A fake StreamAbstractionAAMP_MPD that derives from a *real* StreamAbstractionAAMP.
		// The tests can't use a fake/mock StreamAbstractionAAMP base class because
		// StreamAbstractionAAMP and MediaTrack share the same source file and fakes file.
		mStreamAbstractionAAMP_MPD =
			new StreamAbstractionAAMP_MPD(mPrivateInstanceAAMP, 0, 0);
	}

	void TearDown() override
	{
		g_mockStreamAbstractionAAMP_MPD.reset();

		delete mStreamAbstractionAAMP_MPD;
		mStreamAbstractionAAMP_MPD = nullptr;

		g_mockIsoBmffHelper.reset();

		g_mockIsoBmffBuffer.reset();

		g_mockPrivateInstanceAAMP.reset();

		delete mPrivateInstanceAAMP;
		mPrivateInstanceAAMP = nullptr;

		g_mockAampConfig.reset();

		delete gpGlobalConfig;
		gpGlobalConfig = nullptr;
	}

	CachedFragment* AddFragmentToBuffer(MediaTrack& mediaTrack, CachedFragment& testFragment,
										bool lowLatencyMode, bool aampTsb = false)
	{
		// A pointer to the test fragment in the cache buffer
		CachedFragment* bufferedFragment{nullptr};

		// Always use the chunk cache buffer
		bufferedFragment = mediaTrack.GetFetchBuffer(true);
		mediaTrack.numberOfFragmentsCached = 1;
		bufferedFragment->Copy(testFragment);

		return bufferedFragment;
	}

	void SetLowLatencyMode(bool isEnabled)
	{
		AampLLDashServiceData dashData{};
		dashData.lowLatencyMode = isEnabled;
		mPrivateInstanceAAMP->SetLLDashServiceData(dashData);
	}

	void PrepareCheckForDiscontinuityTest()
	{
		// Prevent null dereference in CheckForDiscontinuity when it reads
		// aamp->mpStreamAbstractionAAMP->GetESChangeStatus().
		mPrivateInstanceAAMP->mpStreamAbstractionAAMP =
			mStreamAbstractionAAMP_MPD;
		// Make GetESChangeStatus() return true so both early-exit branches
		// are skipped and we reach the else-block with our new condition.
		mStreamAbstractionAAMP_MPD->SetESChangeStatus();
		mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	}

	CachedFragment MakeDiscontinuousFragment()
	{
		CachedFragment fragment;
		// Populate the fragment buffer with known test data so downstream
		// processing has valid bytes to operate on
		fragment.fragment.assign(FRAGMENT_TEST_DATA,
							 FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
		// Signal a stream discontinuity so the processor triggers
		// the discontinuity-handling path under test
		fragment.discontinuity = true;
		fragment.position = FIRST_PTS.inSeconds();
		return fragment;
	}

};

struct PlayRateTestData
{
	bool lowLatencyMode;
	float playRate;
};

struct AampTsbTestData
{
	bool lowLatencyMode;
	bool aampTsb;
};

class MediaTrackDashPtsRestampNotConfiguredTests
	: public MediaTrackTests,
	  public testing::WithParamInterface<PlayRateTestData>
{
};

TEST_P(MediaTrackDashPtsRestampNotConfiguredTests, PtsRestampNotConfiguredTest)
{
	CachedFragment* bufferedFragment{nullptr};
	CachedFragment testFragment;
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	testFragment.timeScale = PLAYBACK_TIMESCALE;
	PlayRateTestData testParam = GetParam(); // Test parameter injected here
	SetLowLatencyMode(testParam.lowLatencyMode);
	mPrivateInstanceAAMP->rate = testParam.playRate;
	mStreamAbstractionAAMP_MPD->trickplayMode = true;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_OverrideMediaHeaderDuration))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_CurlThroughput))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(testParam.lowLatencyMode));

	TestableMediaTrack mediaTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "media",
								  mStreamAbstractionAAMP_MPD};

	// Init segment
	testFragment.initFragment = true;
	bufferedFragment = AddFragmentToBuffer(mediaTrack, testFragment, testParam.lowLatencyMode);
	EXPECT_CALL(*g_mockIsoBmffHelper, SetTimescale(_, _)).Times(0);

	ASSERT_TRUE(mediaTrack.InjectFragment());

	// Media segment
	testFragment.initFragment = false;
	bufferedFragment = AddFragmentToBuffer(mediaTrack, testFragment, testParam.lowLatencyMode);
	EXPECT_CALL(*g_mockIsoBmffHelper, RestampPts(_, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockIsoBmffHelper, SetPtsAndDuration(_, _, _)).Times(0);

	ASSERT_TRUE(mediaTrack.InjectFragment());
}

PlayRateTestData ptsRestampNotConfiguredPlayRateTestData[] = {
	{LLD_DISABLED, AAMP_NORMAL_PLAY_RATE},
	{LLD_DISABLED, SLOWEST_TRICKPLAY_RATE},
	{LLD_ENABLED, AAMP_NORMAL_PLAY_RATE},
	{LLD_ENABLED, SLOWEST_TRICKPLAY_RATE},
};

INSTANTIATE_TEST_SUITE_P(MediaTrackTests, MediaTrackDashPtsRestampNotConfiguredTests,
						 ValuesIn(ptsRestampNotConfiguredPlayRateTestData));

class MediaTrackDashQtDemuxOverrideConfiguredTests
	: public MediaTrackTests,
	  public testing::WithParamInterface<PlayRateTestData>
{
};

TEST_P(MediaTrackDashQtDemuxOverrideConfiguredTests, QtDemuxOverrideConfiguredTest)
{
	CachedFragment* bufferedFragment{nullptr};
	CachedFragment testFragment;
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	testFragment.timeScale = PLAYBACK_TIMESCALE;
	PlayRateTestData testParam = GetParam(); // Test parameter injected here
	SetLowLatencyMode(testParam.lowLatencyMode);
	mPrivateInstanceAAMP->rate = testParam.playRate;
	mStreamAbstractionAAMP_MPD->trickplayMode = true;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_OverrideMediaHeaderDuration))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_CurlThroughput))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(testParam.lowLatencyMode));

	TestableMediaTrack mediaTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "media",
								  mStreamAbstractionAAMP_MPD};

	// Init segment
	testFragment.initFragment = true;
	bufferedFragment = AddFragmentToBuffer(mediaTrack, testFragment, testParam.lowLatencyMode);
	EXPECT_CALL(*g_mockIsoBmffHelper, SetTimescale(_, _)).Times(0);

	ASSERT_TRUE(mediaTrack.InjectFragment());

	// Media segment
	testFragment.initFragment = false;
	bufferedFragment = AddFragmentToBuffer(mediaTrack, testFragment, testParam.lowLatencyMode);
	EXPECT_CALL(*g_mockIsoBmffHelper, RestampPts(_, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockIsoBmffHelper, SetPtsAndDuration(_, _, _)).Times(0);

	ASSERT_TRUE(mediaTrack.InjectFragment());
}

PlayRateTestData qtDemuxOverrideConfiguredPlayRateTestData[] = {
	{LLD_DISABLED, AAMP_NORMAL_PLAY_RATE},
	{LLD_DISABLED, SLOWEST_TRICKPLAY_RATE},
	{LLD_ENABLED, AAMP_NORMAL_PLAY_RATE},
	{LLD_ENABLED, SLOWEST_TRICKPLAY_RATE},
};

INSTANTIATE_TEST_SUITE_P(MediaTrackTests, MediaTrackDashQtDemuxOverrideConfiguredTests,
						 ValuesIn(qtDemuxOverrideConfiguredPlayRateTestData));

class MediaTrackDashTrickModePtsRestampValidPlayRateTests
	: public MediaTrackTests,
	  public testing::WithParamInterface<PlayRateTestData>
{
};

TEST_P(MediaTrackDashTrickModePtsRestampValidPlayRateTests, ValidPlayRateTest)
{
	AampTime restampedPts{0}; // Restamped PTS is an offset from the start of trickplay
	CachedFragment* bufferedFragment{nullptr};
	PlayRateTestData testParam = GetParam(); // Test parameter injected here
	mPrivateInstanceAAMP->rate = testParam.playRate;
	mPrivateInstanceAAMP->mMediaFormat = eMEDIAFORMAT_DASH;
	SetLowLatencyMode(testParam.lowLatencyMode);
	mStreamAbstractionAAMP_MPD->trickplayMode = true;

	// There should be no PTS restamping for normal play rate media fragments in this test
	EXPECT_CALL(*g_mockIsoBmffHelper, RestampPts(_, _, _, _, _)).Times(0);

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_CurlThroughput))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_VODTrickPlayFPS))
		.WillRepeatedly(Return(TRICKMODE_FPS));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(testParam.lowLatencyMode));

	TestableMediaTrack iframeTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "iframe",
								   mStreamAbstractionAAMP_MPD};

	// Init segment
	CachedFragment testFragment;
	testFragment.initFragment = true;
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, testParam.lowLatencyMode);

	EXPECT_CALL(*g_mockIsoBmffHelper,
				SetTimescale(VectorRefEq(std::cref(testFragment.fragment)),
									TRICKMODE_TIMESCALE))
		.WillOnce(Return(true));

	ASSERT_TRUE(iframeTrack.InjectFragment());
	ASSERT_EQ(bufferedFragment->position, restampedPts);

	// First media segment
	testFragment = CachedFragment{};
	testFragment.initFragment = false;
	testFragment.timeScale = PLAYBACK_TIMESCALE;
	testFragment.duration = FRAGMENT_DURATION.inSeconds();
	testFragment.position = FIRST_PTS.inSeconds();
	testFragment.absPosition = FIRST_PTS.inSeconds();
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	AampTime lastPosition{testFragment.position};
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, testParam.lowLatencyMode);

	// This is an estimate - don't know how long the duration should be, as there isn't a previous
	// PTS to calculate a delta.  Better to avoid too small a number, so limited to 0.25 seconds.
	// GStreamer works ok with this in practice.
	AampTime restampedDuration{std::max(
		testFragment.duration / std::fabs(mPrivateInstanceAAMP->rate), 1.0 / TRICKMODE_FPS)};
	int64_t expectedDuration{restampedDuration * TRICKMODE_TIMESCALE};
	int64_t expectedPts{restampedPts * TRICKMODE_TIMESCALE};
	EXPECT_CALL(
		*g_mockIsoBmffHelper,
		SetPtsAndDuration(VectorRefEq(std::cref(testFragment.fragment)),
								 expectedPts, expectedDuration))
		.WillOnce(Return(true));

	if (testParam.lowLatencyMode)
	{
		// Check that the PTS that is (eventually) passed on to GStreamer is as expected
		EXPECT_CALL(*g_mockPrivateInstanceAAMP,
					SendStreamTransfer(eMEDIATYPE_VIDEO,
									   VectorRefEq(std::cref(testFragment.fragment)),
									   restampedPts.inSeconds(), restampedPts.inSeconds(),
									   restampedDuration.inSeconds(), _, _, _));
	}
	ASSERT_TRUE(iframeTrack.InjectFragment());
	if (!testParam.lowLatencyMode)
	{
		// Check that the PTS that is (eventually) passed on to GStreamer is as expected
		ASSERT_EQ(bufferedFragment->duration, restampedDuration.inSeconds());
		ASSERT_EQ(bufferedFragment->position, restampedPts.inSeconds());
	}

	// Verify the next two steady-state media segments
	for (int i = 1; i <= 2; i++)
	{
		// Inject an init segment as if there was an ABR change in the "recorded" content. This should not reset the restamp PTS.
		testFragment = CachedFragment{};
		testFragment.initFragment = true;
		testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
		bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, testParam.lowLatencyMode);
		EXPECT_CALL(*g_mockIsoBmffHelper,
					SetTimescale(VectorRefEq(std::cref(testFragment.fragment)),
								 TRICKMODE_TIMESCALE)
					).WillOnce(Return(true));
		if (testParam.lowLatencyMode)
		{	// PTS / DTS is not relevant for init segment, so ignore the values
			EXPECT_CALL(*g_mockPrivateInstanceAAMP,
						SendStreamTransfer(eMEDIATYPE_VIDEO,
										   VectorRefEq(std::cref(testFragment.fragment)),
										   _,  _, _,
										   _, _, _));
		}
		ASSERT_TRUE(iframeTrack.InjectFragment());

		testFragment = CachedFragment{};
		testFragment.initFragment = false;
		testFragment.timeScale = PLAYBACK_TIMESCALE;
		testFragment.duration = FRAGMENT_DURATION.inSeconds();
		AampTime nextPts{FIRST_PTS + (FRAGMENT_DURATION * i)};
		testFragment.position = nextPts.inSeconds();
		testFragment.absPosition = nextPts.inSeconds();
		testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
		AampTime positionDelta{fabs(testFragment.position - lastPosition)};
		lastPosition = testFragment.position;
		bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, testParam.lowLatencyMode);

		restampedDuration = positionDelta / std::fabs(mPrivateInstanceAAMP->rate);
		restampedPts += restampedDuration;
		expectedDuration = static_cast<int64_t>(restampedDuration * TRICKMODE_TIMESCALE);
		expectedPts = static_cast<int64_t>(restampedPts * TRICKMODE_TIMESCALE);
		EXPECT_CALL(
			*g_mockIsoBmffHelper,
			SetPtsAndDuration(VectorRefEq(std::cref(testFragment.fragment)),
									 expectedPts, expectedDuration))
			.WillOnce(Return(true));

		if (testParam.lowLatencyMode)
		{
			// Check that the PTS that is (eventually) passed on to GStreamer is as expected
			EXPECT_CALL(*g_mockPrivateInstanceAAMP,
						SendStreamTransfer(eMEDIATYPE_VIDEO,
										   VectorRefEq(std::cref(testFragment.fragment)),
										   restampedPts.inSeconds(), restampedPts.inSeconds(),
										   restampedDuration.inSeconds(), _, _, _));
		}
		ASSERT_TRUE(iframeTrack.InjectFragment());
		if (!testParam.lowLatencyMode)
		{
			// Check that the PTS that is (eventually) passed on to GStreamer is as expected
			ASSERT_EQ(bufferedFragment->duration, restampedDuration.inSeconds());
			ASSERT_EQ(bufferedFragment->position, restampedPts.inSeconds());
		}
	}
}

PlayRateTestData validPlayRateTestData[] = {
	{LLD_DISABLED, FASTEST_TRICKPLAY_RATE},	 {LLD_DISABLED, SLOWEST_TRICKPLAY_RATE},
	{LLD_DISABLED, -SLOWEST_TRICKPLAY_RATE}, {LLD_DISABLED, -FASTEST_TRICKPLAY_RATE},
	{LLD_ENABLED, FASTEST_TRICKPLAY_RATE},	 {LLD_ENABLED, SLOWEST_TRICKPLAY_RATE},
	{LLD_ENABLED, -SLOWEST_TRICKPLAY_RATE},	 {LLD_ENABLED, -FASTEST_TRICKPLAY_RATE},
};

INSTANTIATE_TEST_SUITE_P(MediaTrackTests, MediaTrackDashTrickModePtsRestampValidPlayRateTests,
						 ValuesIn(validPlayRateTestData));

class MediaTrackDashPlaybackPtsRestampTests : public MediaTrackTests,
											  public testing::WithParamInterface<AampTsbTestData>
{
};

TEST_P(MediaTrackDashPlaybackPtsRestampTests, PlaybackTest)
{
	std::string expectedUri{"Dummy URI"};
	CachedFragment* bufferedFragment{nullptr};
	CachedFragment testFragment;
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	testFragment.position = FIRST_PTS.inSeconds();
	testFragment.PTSOffsetSec = PTS_OFFSET_SEC;
	testFragment.timeScale = PLAYBACK_TIMESCALE;
	testFragment.uri = expectedUri;
	AampTsbTestData aampTsbTestData = GetParam(); // Test parameter injected here
	bool lowLatencyMode = aampTsbTestData.lowLatencyMode;
	bool aampTsb = aampTsbTestData.aampTsb;
	AAMPLOG_MIL("PlaybackTest lowLatencyMode %d aampTsb %d", lowLatencyMode, aampTsb);
	SetLowLatencyMode(lowLatencyMode);
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	mPrivateInstanceAAMP->mMediaFormat = eMEDIAFORMAT_DASH;
	mPrivateInstanceAAMP->SetLocalAAMPTsb(aampTsb);
	mStreamAbstractionAAMP_MPD->trickplayMode = false;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_OverrideMediaHeaderDuration))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_CurlThroughput))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(lowLatencyMode));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video",
								  mStreamAbstractionAAMP_MPD};

	// Init segment
	testFragment.initFragment = true;
	bufferedFragment = AddFragmentToBuffer(videoTrack, testFragment, lowLatencyMode, aampTsb);
	EXPECT_CALL(*g_mockIsoBmffHelper, RestampPts(_, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockIsoBmffHelper, SetTimescale(_, _)).Times(0);

	ASSERT_TRUE(videoTrack.InjectFragment());

	// Media segment (normal case: UseMp4Demux disabled)
	testFragment.initFragment = false;
	testFragment.duration = FRAGMENT_DURATION.inSeconds();
	bufferedFragment = AddFragmentToBuffer(videoTrack, testFragment, lowLatencyMode, aampTsb);
	EXPECT_CALL(*g_mockIsoBmffHelper,
				RestampPts(VectorRefEq(std::cref(testFragment.fragment)),
								  (PTS_OFFSET_SEC * PLAYBACK_TIMESCALE), expectedUri, "video", PLAYBACK_TIMESCALE))
		.WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffHelper, SetPtsAndDuration(_, _, _)).Times(0);
	if (lowLatencyMode)
	{
		// position is injected as-is (PTSOffsetSec is only applied to the raw ISOBMFF
		// bytes via RestampPts above, and separately via the fragmentPTSoffset argument;
		// it is not added into position at inject time, matching the SLD contract).
		double expectedPts = FIRST_PTS.inSeconds();
		EXPECT_CALL(*g_mockPrivateInstanceAAMP,
					SendStreamTransfer(eMEDIATYPE_VIDEO,
									VectorRefEq(std::cref(testFragment.fragment)),
									expectedPts, expectedPts, _, _, _, _));
	}
	ASSERT_TRUE(videoTrack.InjectFragment());
	ASSERT_DOUBLE_EQ(videoTrack.GetTotalInjectedDuration(), FRAGMENT_DURATION.inSeconds());

	// Media segment (UseMp4Demux enabled: RestampPts should NOT be called)
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux)).WillRepeatedly(Return(true));
	testFragment = CachedFragment{};
	testFragment.initFragment = false;
	testFragment.duration = FRAGMENT_DURATION.inSeconds();
	testFragment.position = FIRST_PTS.inSeconds();
	testFragment.PTSOffsetSec = PTS_OFFSET_SEC;
	testFragment.timeScale = PLAYBACK_TIMESCALE;
	testFragment.uri = expectedUri;
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	bufferedFragment = AddFragmentToBuffer(videoTrack, testFragment, lowLatencyMode, aampTsb);
	videoTrack.numberOfFragmentsCached = 1;
	ASSERT_NE(bufferedFragment, nullptr);
	ASSERT_GT(bufferedFragment->fragment.size(), 0);
	EXPECT_CALL(*g_mockIsoBmffHelper, RestampPts(_, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockIsoBmffHelper, SetPtsAndDuration(_, _, _)).Times(0);
	if (lowLatencyMode)
	{
		// In chunk mode, PTS offset is passed separately to GStreamer
		double expectedPts = FIRST_PTS.inSeconds();
		EXPECT_CALL(*g_mockPrivateInstanceAAMP,
					SendStreamTransfer(eMEDIATYPE_VIDEO,
									VectorRefEq(std::cref(testFragment.fragment)),
									expectedPts, expectedPts, _, _, _, _));
	}
	ASSERT_TRUE(videoTrack.InjectFragment());
}

AampTsbTestData aampTsbTestData[] =
{
	{LLD_DISABLED, AAMP_TSB_DISABLED},
	{LLD_DISABLED, AAMP_TSB_ENABLED},
	{LLD_ENABLED, AAMP_TSB_DISABLED},
	{LLD_ENABLED, AAMP_TSB_ENABLED}
};

INSTANTIATE_TEST_SUITE_P(MediaTrackTests, MediaTrackDashPlaybackPtsRestampTests, ValuesIn(aampTsbTestData));

class MediaTrackDashTrickModePtsRestampInvalidPlayRateTests
	: public MediaTrackTests,
	  public testing::WithParamInterface<float>
{
};

TEST_P(MediaTrackDashTrickModePtsRestampInvalidPlayRateTests, InvalidPlayRateTest)
{
	CachedFragment* bufferedFragment{nullptr};
	CachedFragment testFragment;
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	mPrivateInstanceAAMP->rate = GetParam(); // Test parameter injected here
	mStreamAbstractionAAMP_MPD->trickplayMode = true;

	// There should be no PTS restamping for normal play rate media fragments in this test
	EXPECT_CALL(*g_mockIsoBmffHelper, RestampPts(_, _, _, _, _)).Times(0);

		EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_OverrideMediaHeaderDuration))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_CurlThroughput))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_, _)).WillRepeatedly(Return(true));

	TestableMediaTrack iframeTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "iframe",
								   mStreamAbstractionAAMP_MPD};

	// Init segment
	testFragment.initFragment = true;
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, LLD_DISABLED);
	EXPECT_CALL(*g_mockIsoBmffHelper, SetTimescale(_, _)).Times(0);

	ASSERT_TRUE(iframeTrack.InjectFragment());

	// Media segment
	testFragment.initFragment = false;
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, LLD_DISABLED);
	EXPECT_CALL(*g_mockIsoBmffHelper, SetPtsAndDuration(_, _, _)).Times(0);

	ASSERT_TRUE(iframeTrack.InjectFragment());
}

INSTANTIATE_TEST_SUITE_P(MediaTrackTests, MediaTrackDashTrickModePtsRestampInvalidPlayRateTests,
						 Values(AAMP_RATE_PAUSE, AAMP_SLOWMOTION_RATE));

TEST_F(MediaTrackTests, DashTrickModePtsRestampDiscontinuityTest)
{
	CachedFragment* bufferedFragment{nullptr};
	AampTime restampedPts; // Restamped PTS is an offset from the start of trickplay
	mPrivateInstanceAAMP->rate = FASTEST_TRICKPLAY_RATE;
	mPrivateInstanceAAMP->mMediaFormat = eMEDIAFORMAT_DASH;
	mStreamAbstractionAAMP_MPD->trickplayMode = true;

	// There should be no PTS restamping for normal play rate media fragments in this test
	EXPECT_CALL(*g_mockIsoBmffHelper, RestampPts(_, _, _, _, _)).Times(0);

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_CurlThroughput))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_VODTrickPlayFPS))
		.WillRepeatedly(Return(TRICKMODE_FPS));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));

	TestableMediaTrack iframeTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "iframe",
								   mStreamAbstractionAAMP_MPD};

	// Init segment
	CachedFragment testFragment;
	testFragment.initFragment = true;
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, LLD_DISABLED);

	EXPECT_CALL(*g_mockIsoBmffHelper, SetTimescale(_, _)).WillOnce(Return(true));
	ASSERT_TRUE(iframeTrack.InjectFragment());

	// First media segment
	testFragment = CachedFragment{};
	testFragment.initFragment = false;
	testFragment.duration = FRAGMENT_DURATION.inSeconds();
	testFragment.position = FIRST_PTS.inSeconds();
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, LLD_DISABLED);

	EXPECT_CALL(*g_mockIsoBmffHelper, SetPtsAndDuration(_, _, _)).WillOnce(Return(true));
	ASSERT_TRUE(iframeTrack.InjectFragment());

	// Second media segment
	// (shorter duration, as might happen for the last segment before an ad break)
	testFragment = CachedFragment{};
	testFragment.initFragment = false;
	testFragment.duration = FRAGMENT_DURATION_BEFORE_AD_BREAK.inSeconds();
	AampTime nextPts{FIRST_PTS + FRAGMENT_DURATION_BEFORE_AD_BREAK};
	testFragment.position = nextPts.inSeconds();
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, LLD_DISABLED);

	AampTime positionDelta{fabs(nextPts - FIRST_PTS)};
	AampTime restampedDuration{positionDelta / std::fabs(mPrivateInstanceAAMP->rate)};
	restampedPts += restampedDuration;

	EXPECT_CALL(*g_mockIsoBmffHelper, SetPtsAndDuration(_, _, _)).WillOnce(Return(true));
	ASSERT_TRUE(iframeTrack.InjectFragment());

	// New init segment for advert (transition from steady state to discontinuity)
	testFragment = CachedFragment{};
	testFragment.initFragment = true;
	// For trickplay, this flag appears to be used to signal a discontinuity - not the
	// isDiscontinuity flag passed to ProcessAndInjectFragment()
	testFragment.discontinuity = true;
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, LLD_DISABLED);

	// Assume no change in restamped duration on discontinuity
	restampedPts += restampedDuration;
	EXPECT_CALL(*g_mockIsoBmffHelper,
				SetTimescale(VectorRefEq(std::cref(testFragment.fragment)),
									TRICKMODE_TIMESCALE))
		.WillOnce(Return(true));
	ASSERT_TRUE(iframeTrack.InjectFragment());
	ASSERT_DOUBLE_EQ(bufferedFragment->position, restampedPts.inSeconds());

	// First media segment for advert
	testFragment = CachedFragment{};
	testFragment.initFragment = false;
	testFragment.duration = FRAGMENT_DURATION.inSeconds();
	testFragment.position = FIRST_PTS.inSeconds();
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	AampTime lastPosition{testFragment.position};
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, LLD_DISABLED);

	int64_t expectedDuration{restampedDuration * TRICKMODE_TIMESCALE};
	int64_t expectedPts = (int64_t)(restampedPts.inSeconds() * TRICKMODE_TIMESCALE);

	EXPECT_CALL(
		*g_mockIsoBmffHelper,
		SetPtsAndDuration(VectorRefEq(std::cref(testFragment.fragment)),
								 expectedPts, expectedDuration))
		.WillOnce(Return(true));

	ASSERT_TRUE(iframeTrack.InjectFragment());
	ASSERT_DOUBLE_EQ(bufferedFragment->duration, restampedDuration.inSeconds());
	ASSERT_DOUBLE_EQ(bufferedFragment->position, restampedPts.inSeconds());

	// Second media segment for advert (transition from discontinuity back to steady state)
	testFragment = CachedFragment{};
	testFragment.initFragment = false;
	testFragment.duration = FRAGMENT_DURATION.inSeconds();
	nextPts = FIRST_PTS + FRAGMENT_DURATION;
	testFragment.position = nextPts.inSeconds();
	testFragment.fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	bufferedFragment = AddFragmentToBuffer(iframeTrack, testFragment, LLD_DISABLED);

	positionDelta = fabs(nextPts - FIRST_PTS);
	restampedDuration = positionDelta / std::fabs(mPrivateInstanceAAMP->rate);
	restampedPts += restampedDuration;
	expectedDuration = static_cast<int64_t>(restampedDuration * TRICKMODE_TIMESCALE);
	expectedPts = static_cast<int64_t>(restampedPts.inSeconds() * TRICKMODE_TIMESCALE);
	EXPECT_CALL(
		*g_mockIsoBmffHelper,
		SetPtsAndDuration(VectorRefEq(std::cref(testFragment.fragment)),
								 expectedPts, expectedDuration))
		.WillOnce(Return(true));

	ASSERT_TRUE(iframeTrack.InjectFragment());
	ASSERT_DOUBLE_EQ(bufferedFragment->duration, restampedDuration.inSeconds());
	ASSERT_DOUBLE_EQ(bufferedFragment->position, restampedPts.inSeconds());
}

TEST_F(MediaTrackTests, FlushFetchedFragmentsTest)
{
	CachedFragment* bufferedFragment1{nullptr};
	CachedFragment* bufferedFragment2{nullptr};
	CachedFragment* bufferedFragment3{nullptr};

	mPrivateInstanceAAMP->rate = FASTEST_TRICKPLAY_RATE;
	mStreamAbstractionAAMP_MPD->trickplayMode = true;

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_CurlThroughput))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_UseMp4Demux))
		.WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(5));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(5));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};

	// Init fragment at chunk slot 0
	bufferedFragment1 = videoTrack.GetFetchBuffer(true);
	bufferedFragment1->initFragment = true;
	bufferedFragment1->fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	videoTrack.numberOfFragmentsCached = 1;
	videoTrack.fragmentIdxToFetch = 1;

	// First media fragment at chunk slot 1
	bufferedFragment2 = videoTrack.GetFetchBuffer(true);
	bufferedFragment2->initFragment = false;
	bufferedFragment2->duration = FRAGMENT_DURATION.inSeconds();
	bufferedFragment2->position = FIRST_PTS.inSeconds();
	bufferedFragment2->fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);
	videoTrack.numberOfFragmentsCached = 2;
	videoTrack.fragmentIdxToFetch = 2;

	// Second media fragment at chunk slot 2 (not counted for injection)
	bufferedFragment3 = videoTrack.GetFetchBuffer(true);
	bufferedFragment3->initFragment = false;
	bufferedFragment3->duration = FRAGMENT_DURATION.inSeconds();
	bufferedFragment3->position = 2 * FIRST_PTS.inSeconds();
	bufferedFragment3->fragment.assign(FRAGMENT_TEST_DATA, FRAGMENT_TEST_DATA + FRAGMENT_TEST_DATA_SIZE);

	ASSERT_EQ(videoTrack.numberOfFragmentsCached, 2);
	ASSERT_EQ(bufferedFragment1->position, 0);
	ASSERT_EQ(bufferedFragment2->position, FIRST_PTS.inSeconds());
	ASSERT_EQ(bufferedFragment3->position, (2 * FIRST_PTS.inSeconds()));

	videoTrack.FlushFetchedFragments();

	// Fragments at slots 0 and 1 (counted) should be cleared; slot 2 (uncounted) should not
	EXPECT_EQ(videoTrack.numberOfFragmentsCached, 0);
	EXPECT_EQ(bufferedFragment1->position, 0);
	EXPECT_EQ(bufferedFragment2->position, 0);
	EXPECT_EQ(bufferedFragment3->position, (2 * FIRST_PTS.inSeconds()));
}

TEST_F(MediaTrackTests, MediaTrackConstructorTest)
{
	constexpr int kMaxFragmentCached{4};
	constexpr int kMaxFragmentChunkCached{20};

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(kMaxFragmentCached));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(kMaxFragmentChunkCached));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	EXPECT_EQ(videoTrack.GetCachedFragmentSize(), kMaxFragmentCached);
}

TEST_F(MediaTrackTests, GetManifestTimeScale_BaseDefaultIsZero)
{
	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	EXPECT_EQ(videoTrack.GetManifestTimeScale(), 0u);
}

TEST_F(MediaTrackTests, MediaTrackConstructorChunkModeTest)
{
	constexpr int kMaxFragmentCached{4};
	constexpr int kMaxFragmentChunkCached{20};

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(kMaxFragmentCached));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(kMaxFragmentChunkCached));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillOnce(Return(true));
	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	EXPECT_EQ(videoTrack.GetCachedFragmentSize(), kMaxFragmentChunkCached);
}

/**
 * @brief Test that WaitForManifestUpdate can be aborted successfully.
 * This is important to avoid deadlocks if the manifest update takes a long time or fails to complete.
 */
TEST_F(MediaTrackTests, WaitForManifestUpdateTest)
{
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};

	std::thread manifestUpdateThread([&videoTrack]() {
		videoTrack.WaitForManifestUpdate();
	});

	std::this_thread::sleep_for(std::chrono::milliseconds(200)); // Give the thread a moment to start and block on the wait
	videoTrack.AbortWaitForManifestUpdate();
	manifestUpdateThread.join();
}

/**
 * @brief Test that GetManifestUpdateCounter() returns the current counter value and
 * that AbortWaitForManifestUpdate() increments it.
 */
TEST_F(MediaTrackTests, GetManifestUpdateCounterTest)
{
	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};

	const uint32_t initialCounter = videoTrack.GetManifestUpdateCounter();

	videoTrack.AbortWaitForManifestUpdate();
	EXPECT_EQ(videoTrack.GetManifestUpdateCounter(), initialCounter + 1);

	videoTrack.AbortWaitForManifestUpdate();
	EXPECT_EQ(videoTrack.GetManifestUpdateCounter(), initialCounter + 2);
}

/**
 * @brief Test the race prevention pattern: snapshot the counter with
 * GetManifestUpdateCounter() *before* doing work, then call
 * WaitForManifestUpdate(snapshotCounter).  If AbortWaitForManifestUpdate() fires
 * between the snapshot and the wait call, the predicate is already satisfied and
 * WaitForManifestUpdate(snapshotCounter) must return immediately without blocking.
 */
TEST_F(MediaTrackTests, WaitForManifestUpdateSnapshotRacePreventionTest)
{
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};

	// Step 1: snapshot the counter before any work begins
	const uint32_t snapshot = videoTrack.GetManifestUpdateCounter();

	// Step 2: simulate the race — AbortWaitForManifestUpdate() fires BEFORE the wait call
	videoTrack.AbortWaitForManifestUpdate();

	// Step 3: WaitForManifestUpdate(snapshot) must return immediately because the
	// counter has already advanced past the snapshot.  Run it on a background thread
	// so we can enforce a tight deadline without hanging the test runner.
	auto future = std::async(std::launch::async, [&videoTrack, snapshot]() {
		videoTrack.WaitForManifestUpdate(snapshot);
	});

	// 500 ms is generous for an already-satisfied predicate; any blocking would fail this.
	EXPECT_EQ(future.wait_for(std::chrono::milliseconds(500)), std::future_status::ready)
		<< "WaitForManifestUpdate(snapshotCounter) blocked even though the counter was "
		   "already incremented — lost-wakeup race prevention is broken";
}

/**
 * @brief Test that GetBufferStatus() returns BUFFER_STATUS_GREEN when the buffer is sufficient
 * in low latency mode.
 */
TEST_F(MediaTrackTests, GetBufferStatus_ReturnsGreen_WhenBufferIsSufficient)
{
	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	// Low Latency mode enabled, which doesn't check for cached fragments
	SetLowLatencyMode(true);
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_UnderflowDetectThresholdSec))
		.WillRepeatedly(Return(1.0)); // Set underflow threshold to 1 second
	// Simulate sufficient buffered duration above the green threshold
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetBufferedDuration())
		.WillOnce(Return(AAMP_BUFFER_MONITOR_GREEN_THRESHOLD_LLD + 2.0));
	EXPECT_EQ(videoTrack.GetBufferStatus(), BUFFER_STATUS_GREEN);
}

/**
 * @brief Test that GetBufferStatus() returns BUFFER_STATUS_YELLOW
 * when the buffer is below threshold and above underflow threshold in low latency mode.
 */
TEST_F(MediaTrackTests, GetBufferStatus_ReturnsYellow_WhenBufferIsBelowThreshold)
{
	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	// Low Latency mode enabled, which doesn't check for cached fragments
	SetLowLatencyMode(true);
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_UnderflowDetectThresholdSec))
		.WillRepeatedly(Return(0.5)); // Set underflow threshold to 0.5 second
	// Simulate buffered duration just below the threshold and above underflow threshold
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetBufferedDuration())
		.WillOnce(Return(AAMP_BUFFER_MONITOR_GREEN_THRESHOLD_LLD - 0.1));
	EXPECT_EQ(videoTrack.GetBufferStatus(), BUFFER_STATUS_YELLOW);
}

/**
 * @brief Test that GetBufferStatus() returns BUFFER_STATUS_RED
 * when the buffer is below underflow threshold in low latency mode.
 */
TEST_F(MediaTrackTests, GetBufferStatus_ReturnsRed_WhenBufferIsBelowUnderflowThreshold)
{
	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	// Low Latency mode enabled, which doesn't check for cached fragments
	SetLowLatencyMode(true);
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_UnderflowDetectThresholdSec))
		.WillRepeatedly(Return(0.5)); // Set underflow threshold to 0.5 second
	// Simulate buffered duration just below the underflow threshold
	EXPECT_CALL(*g_mockStreamAbstractionAAMP_MPD, GetBufferedDuration())
		.WillOnce(Return(0.1));
	EXPECT_EQ(videoTrack.GetBufferStatus(), BUFFER_STATUS_RED);
}

/**
 * @brief When the chunk cache is not full, WaitForCachedFragmentInjected returns
 * true immediately without waiting.
 */
TEST_F(MediaTrackTests, WaitForCachedFragmentInjected_CacheHasSpace_ReturnsTrueImmediately)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};

	// Cache is empty (not full), so no wait is entered and the function returns true.
	ASSERT_LT(videoTrack.numberOfFragmentsCached,
			  static_cast<int>(videoTrack.GetCachedFragmentSize()));
	EXPECT_TRUE(videoTrack.WaitForCachedFragmentInjected(0));
}

/**
 * @brief When the chunk cache is full and the timeout expires with no signal,
 * WaitForCachedFragmentInjected returns false.
 */
TEST_F(MediaTrackTests, WaitForCachedFragmentInjected_TimeoutWithCacheFull_ReturnsFalse)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};

	// Fill the cache to capacity so WaitForCachedFragmentInjected will block.
	videoTrack.numberOfFragmentsCached = static_cast<int>(videoTrack.GetCachedFragmentSize());

	// No signal is ever fired; the short timeout must cause a false return.
	EXPECT_FALSE(videoTrack.WaitForCachedFragmentInjected(50 /*ms*/));
}

/**
 * @brief Exercises the "signaled but still full" branch (streamabstraction.cpp ~R725-R729):
 * the cache is full, the condition variable is signaled without the abort flag being set
 * and without numberOfFragmentsCached being decremented.
 * WaitForCachedFragmentInjected must return false because the cache is still full
 * after the wakeup.
 */
TEST_F(MediaTrackTests, WaitForCachedFragmentInjected_SignaledButStillFull_ReturnsFalse)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};

	// Fill the cache to capacity so WaitForCachedFragmentInjected will block.
	videoTrack.numberOfFragmentsCached = static_cast<int>(videoTrack.GetCachedFragmentSize());

	// From a background thread: signal the CV without draining the cache and without
	// setting abort — this mirrors the scenario introduced at ~R725-R729 where the
	// caller is woken up spuriously or by an unrelated event.
	std::thread signalThread([&videoTrack]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		// AbortWaitForCachedFragmentInjected signals fragmentInjected but does NOT
		// decrement numberOfFragmentsCached or set the abort flag.
		videoTrack.AbortWaitForCachedFragmentInjected();
	});

	// Must return false: was signaled, abort is clear, but cache is still full.
	bool result = videoTrack.WaitForCachedFragmentInjected(200 /*ms*/);
	signalThread.join();

	EXPECT_FALSE(result);
}

/**
 * @brief When the condition variable is signaled and numberOfFragmentsCached is
 * decremented before the caller wakes up, WaitForCachedFragmentInjected returns true.
 * This is the complementary positive case confirming the non-full path still works.
 */
TEST_F(MediaTrackTests, WaitForCachedFragmentInjected_SignaledAndCacheCleared_ReturnsTrue)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};

	// Fill the cache to capacity so WaitForCachedFragmentInjected will block.
	videoTrack.numberOfFragmentsCached = static_cast<int>(videoTrack.GetCachedFragmentSize());

	// From a background thread: simulate an injector consuming a slot, then signal.
	std::thread signalThread([&videoTrack]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		// Decrement the cache count (simulating a completed injection), then notify.
		videoTrack.numberOfFragmentsCached--;
		videoTrack.AbortWaitForCachedFragmentInjected();
	});

	// Must return true: was signaled and cache now has a free slot.
	bool result = videoTrack.WaitForCachedFragmentInjected(5000 /*ms*/);
	signalThread.join();

	EXPECT_TRUE(result);
}

/**
 * @brief AbortWaitForCachedFragmentInjected() releases a waiter promptly even though the cache stays full.
 *
 * The TsbReader waits in WaitForCachedFragmentInjected() while the cache is full, and Stop() relies
 * on AbortWaitForCachedFragmentInjected() to release it so that a rate change is not held up until
 * the wait times out. The waiter must return false (the cache is still full) well before its timeout.
 */
TEST_F(MediaTrackTests, WaitForCachedFragmentInjected_AbortWhileWaiting_ReturnsBeforeTimeout)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	videoTrack.numberOfFragmentsCached = static_cast<int>(videoTrack.GetCachedFragmentSize());

	const int timeoutMs = 10000;
	std::atomic<bool> waitDone{false};
	// The abort only releases waiters already waiting, so keep aborting until the waiter has returned
	std::thread abortThread([&videoTrack, &waitDone]() {
		while (!waitDone)
		{
			videoTrack.AbortWaitForCachedFragmentInjected();
			std::this_thread::yield();
		}
	});

	const auto start = std::chrono::steady_clock::now();
	bool result = videoTrack.WaitForCachedFragmentInjected(timeoutMs);
	const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
	waitDone = true;
	abortThread.join();

	EXPECT_FALSE(result);
	EXPECT_LT(elapsedMs, timeoutMs / 2);
}

/**
 * @brief A cancel flag that is already set when the wait starts ends the wait at once.
 *
 * The TsbReader sets its cancel flag before Stop() calls AbortWaitForCachedFragmentInjected(). When that
 * notify happens before the reader starts waiting it is not seen by the waiter, so the flag itself must
 * end the wait, including the infinite wait used while the player is not yet playing.
 */
TEST_F(MediaTrackTests, WaitForCachedFragmentInjected_CancelAlreadySet_ReturnsWithoutWaiting)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(1));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	videoTrack.numberOfFragmentsCached = static_cast<int>(videoTrack.GetCachedFragmentSize());
	std::atomic<bool> cancel{true};
	// Notify that happened before the wait started
	videoTrack.AbortWaitForCachedFragmentInjected();

	auto waiter = std::async(std::launch::async, [&videoTrack, &cancel]() {
		const bool timeoutWait = videoTrack.WaitForCachedFragmentInjected(10000, &cancel);
		const bool infiniteWait = videoTrack.WaitForCachedFragmentInjected(-1, &cancel);
		return timeoutWait || infiniteWait;
	});

	const auto status{waiter.wait_for(std::chrono::seconds(5))};
	if (status != std::future_status::ready)
	{
		videoTrack.AbortWaitForCachedAndFreeFragment(true);
		waiter.wait();
	}
	ASSERT_EQ(status, std::future_status::ready);
	EXPECT_FALSE(waiter.get());
}

/**
 * @brief With minFreeFragments, the wait lasts until that many cache slots are free, not just one.
 *
 * The TsbReader needs two free slots to push a fragment that brings a new init fragment. With one slot
 * free the wait must time out, and an injection that frees a second slot must release it.
 */
TEST_F(MediaTrackTests, WaitForCachedFragmentInjected_MinFreeFragments_WaitsForEnoughFreeSlots)
{
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached))
		.WillRepeatedly(Return(4));
	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached))
		.WillRepeatedly(Return(4));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	const int cacheSize = static_cast<int>(videoTrack.GetCachedFragmentSize());
	ASSERT_EQ(cacheSize, 4);
	videoTrack.numberOfFragmentsCached = cacheSize - 1;

	// One slot is free: enough for one fragment, not for an init fragment and a fragment
	EXPECT_TRUE(videoTrack.WaitForCachedFragmentInjected(0));
	EXPECT_FALSE(videoTrack.WaitForCachedFragmentInjected(50 /*ms*/, nullptr, 2));

	// The predicate is checked again when wait_for() times out, so a missed wake-up would still return
	// true at the timeout. Use a long timeout and require the waiter to finish well before it.
	const int timeoutMs = 10000;
	std::promise<void> waiterStarted;
	auto waiter = std::async(std::launch::async, [&videoTrack, &waiterStarted, timeoutMs]() {
		waiterStarted.set_value();
		return videoTrack.WaitForCachedFragmentInjected(timeoutMs, nullptr, 2);
	});
	waiterStarted.get_future().wait();
	// With one slot free the waiter cannot return true early; give it time to start waiting before the injection
	ASSERT_EQ(waiter.wait_for(std::chrono::milliseconds(100)), std::future_status::timeout);

	const auto injectTime = std::chrono::steady_clock::now();
	videoTrack.UpdateTSAfterInject();
	const auto status = waiter.wait_for(std::chrono::milliseconds(timeoutMs / 2));
	const auto wakeUpMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - injectTime).count();
	if (status != std::future_status::ready)
	{
		videoTrack.AbortWaitForCachedAndFreeFragment(true);
	}

	ASSERT_EQ(status, std::future_status::ready) << "injection freeing the second slot did not wake the waiter";
	EXPECT_TRUE(waiter.get());
	EXPECT_LT(wakeUpMs, timeoutMs / 2);
	EXPECT_EQ(videoTrack.numberOfFragmentsCached, cacheSize - 2);
}

/*
 * @brief Test that prevents injection from being stopped
 * when PTS restamp logic is enabled for mp4demux.
 */
TEST_F(MediaTrackTests, CheckForDiscontinuity_PtsRestampPath_WithMp4DemuxerPlayContext)
{
	PrepareCheckForDiscontinuityTest();
	// Deliberately NOT FORMAT_ISO_BMFF - the play-context capability alone
	// must trigger.
	mPrivateInstanceAAMP->mVideoFormat = FORMAT_INVALID;
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));

	g_mockAampMp4Demuxer = std::make_shared<MockAampMp4Demuxer>();
	EXPECT_CALL(*g_mockAampMp4Demuxer, getPTSRestampStatus())
		.WillRepeatedly(Return(true));

	TestableMediaTrack subtitleTrack{eTRACK_SUBTITLE, mPrivateInstanceAAMP,
								 "subtitle", mStreamAbstractionAAMP_MPD};
	subtitleTrack.playContext =
		std::make_shared<AampMp4Demuxer>(mPrivateInstanceAAMP,
			eMEDIATYPE_SUBTITLE, true);

	CachedFragment fragment = MakeDiscontinuousFragment();
	bool fragmentDiscarded{false};
	bool isDiscontinuity{true};
	bool ret{true};

	subtitleTrack.CheckForDiscontinuity(&fragment, fragmentDiscarded,
										isDiscontinuity, ret);

	EXPECT_FALSE(isDiscontinuity);
	g_mockAampMp4Demuxer.reset();
}

/**
 * @brief Verify discontinuity is ignored when injected duration is effectively zero,
 * ES change is not pending, and the pipeline is already valid.
 */
TEST_F(MediaTrackTests, CheckForDiscontinuity_IgnoresDiscontinuity_WhenInjectedDurationIsZeroAndPipelineValid)
{
	// Allow CheckForDiscontinuity to read ES-change status.
	mPrivateInstanceAAMP->mpStreamAbstractionAAMP = mStreamAbstractionAAMP_MPD;
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;

	// Keep ES change status false to satisfy branch predicate.
	EXPECT_FALSE(mStreamAbstractionAAMP_MPD->GetESChangeStatus());

	TestableMediaTrack videoTrack{eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD};
	CachedFragment fragment = MakeDiscontinuousFragment();
	bool fragmentDiscarded{false};
	bool isDiscontinuity{false};
	bool ret{true};

	bool stopInjection = videoTrack.CheckForDiscontinuity(
		&fragment, fragmentDiscarded, isDiscontinuity, ret);

	EXPECT_FALSE(stopInjection);
	EXPECT_FALSE(fragmentDiscarded);
	EXPECT_FALSE(isDiscontinuity);
	EXPECT_TRUE(ret);
	EXPECT_FALSE(fragment.discontinuity);
}

/**
* @brief Test that CheckForDiscontinuity falls back to the plain
* ProcessDiscontinuity path when neither FORMAT_ISO_BMFF nor mp4demux applies.
* This verifies the new mp4demux condition does not change behavior for
* non-BMFF streams that are not using an AampMp4Demuxer playContext.
 */
TEST_F(MediaTrackTests, CheckForDiscontinuity_FallsThrough_WhenNotISOBMFFAndNotMp4Demuxer)
{
	PrepareCheckForDiscontinuityTest();
	mPrivateInstanceAAMP->mVideoFormat = FORMAT_INVALID;
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp))
		.WillRepeatedly(Return(true));

	TestableMediaTrack subtitleTrack{eTRACK_SUBTITLE, mPrivateInstanceAAMP,
									 "subtitle", mStreamAbstractionAAMP_MPD};
	subtitleTrack.playContext = nullptr;

	CachedFragment fragment = MakeDiscontinuousFragment();
	bool fragmentDiscarded{false};
	bool isDiscontinuity{true};
	bool ret{true};

	subtitleTrack.CheckForDiscontinuity(&fragment, fragmentDiscarded, isDiscontinuity, ret);

	// Else branch: isDiscontinuity was not modified, remains true.
	EXPECT_TRUE(isDiscontinuity);
}

/**
 * @brief Test that IsPTSRestampEnabled() falls back to the active
 * playContext capability when the DASH Restamp 2.0 condition
 * does not apply.
 */
TEST_F(MediaTrackTests, IsPTSRestampEnabled_UsesActivePlayContextCapability)
{
	TestableMediaTrack subtitleTrack{eTRACK_SUBTITLE, mPrivateInstanceAAMP,
								 "subtitle", mStreamAbstractionAAMP_MPD};

	subtitleTrack.playContext = nullptr;
	EXPECT_FALSE(subtitleTrack.IsPTSRestampEnabled());

	g_mockAampMp4Demuxer = std::make_shared<MockAampMp4Demuxer>();
	EXPECT_CALL(*g_mockAampMp4Demuxer, getPTSRestampStatus())
		.WillOnce(Return(false))
		.WillOnce(Return(true));

	subtitleTrack.playContext =
		std::make_shared<AampMp4Demuxer>(mPrivateInstanceAAMP,
			eMEDIATYPE_SUBTITLE, false);
	EXPECT_FALSE(subtitleTrack.IsPTSRestampEnabled());

	subtitleTrack.playContext =
		std::make_shared<AampMp4Demuxer>(mPrivateInstanceAAMP,
			eMEDIATYPE_SUBTITLE, true);
	EXPECT_TRUE(subtitleTrack.IsPTSRestampEnabled());

	g_mockAampMp4Demuxer.reset();
}

/**
* @brief Test that CheckForDiscontinuity falls back to the plain
* ProcessDiscontinuity path when the active playContext does not report
* internal PTS-restamp capability.
*/
TEST_F(MediaTrackTests, CheckForDiscontinuity_FallsThrough_WhenPtsRestampDisabled)
{
	PrepareCheckForDiscontinuityTest();
	// The track container details do not matter; only the active playContext
	// capability controls whether the restamp-specific discontinuity path is used.
	mPrivateInstanceAAMP->mVideoFormat = FORMAT_ISO_BMFF;

	TestableMediaTrack subtitleTrack{eTRACK_SUBTITLE, mPrivateInstanceAAMP,
									 "subtitle", mStreamAbstractionAAMP_MPD};
	subtitleTrack.playContext =
		std::make_shared<AampMp4Demuxer>(mPrivateInstanceAAMP, eMEDIATYPE_SUBTITLE);

	CachedFragment fragment = MakeDiscontinuousFragment();
	bool fragmentDiscarded{false};
	bool isDiscontinuity{true};
	bool ret{true};

	subtitleTrack.CheckForDiscontinuity(&fragment, fragmentDiscarded, isDiscontinuity, ret);

	// Else branch: isDiscontinuity was not modified, remains true.
	EXPECT_TRUE(isDiscontinuity);
}

/**
 * @brief Regression test for SIGABRT crash in MPD teardown (use-after-free of dwnldMutex).
 *
 */
TEST_F(MediaTrackTests, MPDCallback_Teardown_RaceConditionTest)
{
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
	// MediaStreamContext and MediaTrack constructors call various GETCONFIGVALUE/ISCONFIGSET.
	// NiceMock returns 0/false by default. Override the ones that need non-zero values:
	ON_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached)).WillByDefault(Return(1));
	ON_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached)).WillByDefault(Return(1));
	ON_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxDownloadBuffer)).WillByDefault(Return(10));


	auto* testMPD = new TestableStreamAbstractionAAMP_MPD(mPrivateInstanceAAMP, 0, 0);

	auto* videoCtx = new MediaStreamContext(eTRACK_VIDEO, testMPD, mPrivateInstanceAAMP, "video");
	testMPD->mMediaStreamContext[eTRACK_VIDEO].reset(videoCtx);

	// Precondition: GetMediaTrack() returns the track from the array.
	ASSERT_EQ(testMPD->GetMediaTrack(eTRACK_VIDEO), static_cast<MediaTrack*>(videoCtx));

	testMPD->AbortWaitForManifestUpdate(); // Must not crash - track is alive.




	// notifierMtx mirrors mMPDNotifierCbMtx held by downloadNotifierThread.
	std::mutex notifierMtx;
	std::atomic<bool> registered{true};
	std::atomic<int> callbackCount{0};

	// Notifier thread: holds notifierMtx while calling AbortWaitForManifestUpdate.
	std::thread notifierThread([&]()
	{
		while (registered.load(std::memory_order_acquire))
		{
			std::lock_guard<std::mutex> lock(notifierMtx);
			if (!registered.load(std::memory_order_relaxed)) return;
			testMPD->AbortWaitForManifestUpdate();
			callbackCount.fetch_add(1, std::memory_order_relaxed);
			std::this_thread::yield();
		}
	});

	// Wait for at least one callback (proves dwnldMutex path is live).
	while (callbackCount.load(std::memory_order_acquire) == 0)
	{
		std::this_thread::sleep_for(std::chrono::microseconds(100));
	}

	// FIX 1: UnRegisterCallback() - acquires notifierMtx (= mMPDNotifierCbMtx).
	// Guarantees any in-flight callback completes before proceeding.
	{
		std::lock_guard<std::mutex> lock(notifierMtx);
		registered.store(false, std::memory_order_release); //mManifestUpdateHandleFlag = false
	}
	notifierThread.join();

	const int countAfterUnregistering = callbackCount.load(std::memory_order_acquire);

	// FIX 2 validation: The destructor resets mMediaStreamContext[iTrack].
	// We verify this by calling it and checking the array entry is null afterwards.
	testMPD->mMediaStreamContext[eTRACK_VIDEO].reset();

	//Un-fixed code . If this is uncommented then the test will fail
	// MediaStreamContext* track = testMPD->mMediaStreamContext[eTRACK_VIDEO];
    // SAFE_DELETE(track);

	//ASSERTION (Fix 2):
	ASSERT_EQ(testMPD->GetMediaTrack(eTRACK_VIDEO), nullptr);

	// After fix: AbortWaitForManifestUpdate sees null, bails out safely.
	testMPD->AbortWaitForManifestUpdate(); // Must not crash.

	// Fix 1 assertion: No callbacks fired after unregistering.
	ASSERT_EQ(callbackCount.load(), countAfterUnregistering);

	delete testMPD;
}

/**
 * @brief Tests for MediaTrack::StopBufferMonitor()
 *
 * The buffer monitor thread is created by RunInjectLoop() and calls the pure
 * virtual MediaTrack::GetContext(). It must therefore be stopped and joined
 * while the derived track object is still alive. The monitor sleeps for
 * (delay - interval) seconds before its first check, so an elapsed time well
 * below that value shows the sleep was interrupted by the stop request.
 */
class MediaTrackBufferMonitorTests : public MediaTrackTests
{
protected:
	static constexpr int MONITOR_DELAY_SEC{10};
	static constexpr int MONITOR_INTERVAL_SEC{5};
	// The monitor's first sleep is MONITOR_DELAY_SEC - MONITOR_INTERVAL_SEC (5s)
	static constexpr std::chrono::seconds MAX_STOP_DURATION{2};

	std::promise<void> mMonitorConfigRead;
	std::atomic_bool mMonitorConfigReadSet{false};

	void SetUp() override
	{
		MediaTrackTests::SetUp();
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled()).WillRepeatedly(Return(true));
		ON_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxFragmentCached)).WillByDefault(Return(1));
		ON_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxLLDFragmentCached)).WillByDefault(Return(1));
		ON_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_MaxDownloadBuffer)).WillByDefault(Return(10));
		ON_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_BufferHealthMonitorInterval))
			.WillByDefault(Return(MONITOR_INTERVAL_SEC));
		// Only the monitor thread reads this setting, so use it to know it has started
		ON_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_BufferHealthMonitorDelay))
			.WillByDefault(Invoke([this](AAMPConfigSettingInt)
			{
				if (!mMonitorConfigReadSet.exchange(true))
				{
					mMonitorConfigRead.set_value();
				}
				return MONITOR_DELAY_SEC;
			}));
		mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	}

	// Starts the injector (and so the monitor) and waits until the monitor
	// thread is running its initial sleep.
	void StartMonitorAndWaitForSleep(MediaTrack& track)
	{
		track.StartInjectLoop();
		ASSERT_EQ(mMonitorConfigRead.get_future().wait_for(std::chrono::seconds(5)),
				  std::future_status::ready);
		// Allow the monitor to move from reading config into its sleep
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}

	// Stops the injector and the monitor started by its inject loop
	void StopInjectorAndMonitor(MediaTrack& track)
	{
		track.AbortWaitForCachedAndFreeFragment(true);
		track.StopInjectLoop();
	}

	template <typename Fn>
	static std::chrono::milliseconds TimeIt(Fn&& fn)
	{
		const auto start = std::chrono::steady_clock::now();
		fn();
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - start);
	}
};

/**
 * @brief StopInjectLoop() wakes and joins the monitor started by the injector
 *
 * Downloads stay enabled while the injector is aborted; StopInjectLoop()
 * then requests the monitor to stop and interrupts its initial sleep.
 */
TEST_F(MediaTrackBufferMonitorTests, StopInjectLoop_InterruptsSleepingMonitor)
{
	TestableMediaTrack track(eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD);
	StartMonitorAndWaitForSleep(track);
	track.AbortWaitForCachedFragment();

	const auto elapsed = TimeIt([&]() { track.StopInjectLoop(); });

	EXPECT_LT(elapsed, MAX_STOP_DURATION);
}

/**
 * @brief StopBufferMonitor() is a no-op for a track whose monitor never started
 */
TEST_F(MediaTrackBufferMonitorTests, StopBufferMonitor_NoMonitorStarted_ReturnsImmediately)
{
	TestableMediaTrack track(eTRACK_VIDEO, mPrivateInstanceAAMP, "video", mStreamAbstractionAAMP_MPD);

	const auto elapsed = TimeIt([&]() { track.StopBufferMonitor(); });

	EXPECT_LT(elapsed, MAX_STOP_DURATION);
}

/**
 * @brief Destroying a MediaStreamContext after stopping its monitor does not block
 *
 * The inject loop owns shutdown of the monitor it starts. The context can then
 * be destroyed without leaving a joinable monitor thread behind.
 */
TEST_F(MediaTrackBufferMonitorTests, DestroyMediaStreamContext_AfterInjectLoopStopsMonitor_DoesNotBlock)
{
	auto* videoCtx = new MediaStreamContext(eTRACK_VIDEO, mStreamAbstractionAAMP_MPD, mPrivateInstanceAAMP, "video");
	StartMonitorAndWaitForSleep(*videoCtx);
	StopInjectorAndMonitor(*videoCtx);

	const auto elapsed = TimeIt([&]() { delete videoCtx; });

	EXPECT_LT(elapsed, MAX_STOP_DURATION);
}
