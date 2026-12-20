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
#include <gmock/gmock.h>
#include "priv_aamp.h"
#include "AampTSBSessionManager.h"
#include "AampTsbReader.h"
#include "AampConfig.h"
#include "StreamAbstractionAAMP.h"
#include "MockAampConfig.h"
#include "MockPrivateInstanceAAMP.h"
#include "MockTSBReader.h"
#include "MockTSBStore.h"
#include "MockTSBDataManager.h"
#include "MockMediaStreamContext.h"
#include "AampTsbAdMetaData.h"
#include "MockTsbMetaDataManager.h"
#include <array>
#include <list>
#include <memory>
#include <string_view>
#include <vector>

using namespace std::literals;

using ::testing::_;
using ::testing::Return;
using ::testing::NiceMock;
using ::testing::StrictMock;

AampConfig *gpGlobalConfig{nullptr};

/**
 * @brief Expose metadata processing for fragment-driven readback tests.
 */
class TestAampTSBSessionManager : public AampTSBSessionManager
{
public:
	using AampTSBSessionManager::AampTSBSessionManager;
	using AampTSBSessionManager::ProcessAdMetadata;
};

/**
 * @brief Stored metadata seam with per-entry ordering and observable dispatch.
 */
class ReadbackAdMetaData : public AampTsbAdMetaData
{
public:
	/**
	 * @brief Describe an event already recorded on the playback timeline.
	 */
	ReadbackAdMetaData(AdType adType, EventType eventType,
		AampTime position, uint32_t order)
		: AampTsbAdMetaData(adType, eventType, position)
	{
		mOrderAdded = order;
	}

	Type GetType() const override
	{
		return mAdType == AdType::RESERVATION
			? Type::AD_RESERVATION_METADATA_TYPE
			: Type::AD_PLACEMENT_METADATA_TYPE;
	}

	uint32_t GetOrderAdded() const override
	{
		return mOrderAdded;
	}

	void Dump(const std::string &) const override
	{
	}

	MOCK_METHOD(void, SendEvent, (PrivateInstanceAAMP *), (const, override));
};

// Test fixture.  Set up mocks here.
class AampTsbSessionManagerTests : public ::testing::Test
{
protected:
	static constexpr const char *TEST_BASE_URL = "http://server/";
	static constexpr auto TEST_DATA = "This is a dummy data"sv;
	std::string TEST_PERIOD_ID = "1";

	void SetUp() override
	{
		if (gpGlobalConfig == nullptr)
		{
			gpGlobalConfig = new AampConfig();
		}
		g_mockAampConfig = std::make_shared<NiceMock<MockAampConfig>>();
		mAamp = std::make_shared<PrivateInstanceAAMP>(gpGlobalConfig);

		// Create mocks for the AAMP objects
		g_mockPrivateInstanceAAMP = std::make_shared<NiceMock<MockPrivateInstanceAAMP>>();
		g_mockTSBReader = std::make_shared<StrictMock<MockTSBReader>>();
		g_mockTSBDataManager = std::make_shared<NiceMock<MockTSBDataManager>>();
		g_mockTSBStore = std::make_shared<NiceMock<MockTSBStore>>();
		g_mockMediaStreamContext = std::make_shared<NiceMock<MockMediaStreamContext>>();

		// Create a TSBDataManager object with the mock data
		mTsbDataManager = std::make_shared<AampTsbDataManager>();

		TSB::Store::Config expectedTSBConfig;
		expectedTSBConfig.location = "/path/to/tsb/store";
		expectedTSBConfig.maxCapacity = 1024 * 1024 * 100;
		expectedTSBConfig.minFreePercentage = 10;

		mTsbStore = std::make_shared<TSB::Store>(expectedTSBConfig, TSB::LogFunction(), mAamp->mPlayerId, TSB::LogLevel::TRACE);

		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBStore(_, _, _)).WillRepeatedly(Return(mTsbStore));
		mAampTSBSessionManager = std::make_shared<TestAampTSBSessionManager>(mAamp.get());
		mAampTSBSessionManager->Init();

		// Create a new MediaStreamContext object with dummy data
		mMediaStreamContext = std::make_shared<MediaStreamContext>(eTRACK_VIDEO, nullptr, mAamp.get(), "dummyName");
	}

	void TearDown() override
	{
		g_mockAampTsbMetaDataManager.reset();
		// reset all the shared pointers in Setup() in the reverse order they were created
		g_mockTSBReader.reset();
		g_mockTSBDataManager.reset();
		g_mockTSBDataManager.reset();
		mMediaStreamContext.reset();
		mAampTSBSessionManager.reset();
		mAamp.reset();
		g_mockTSBStore.reset();
		g_mockMediaStreamContext.reset();
		mTsbDataManager.reset();
		delete (gpGlobalConfig);
		gpGlobalConfig = nullptr;
		g_mockAampConfig.reset();
		g_mockPrivateInstanceAAMP.reset();
		mTsbStore.reset();
	}

	std::shared_ptr<PrivateInstanceAAMP> mAamp;
	std::shared_ptr<TestAampTSBSessionManager> mAampTSBSessionManager;
	std::shared_ptr<MediaStreamContext> mMediaStreamContext;
	std::shared_ptr<AampTsbDataManager> mTsbDataManager;
	std::shared_ptr<TSB::Store> mTsbStore;

	constexpr static double kDefaultBandwidth{1000000}; // 1Mbps
};

/**
 * @brief Unseen overlapping breaks retain event order at shared boundaries and
 *        replay with identical targets after re-invoking the TSB readers.
 */
TEST_F(AampTsbSessionManagerTests, AdMetadata_UnseenOverlapsAndRepeatedReadback)
{
	using AdType = AampTsbAdMetaData::AdType;
	using EventType = AampTsbAdMetaData::EventType;
	const std::array<AdType, 8> adTypes{
		AdType::RESERVATION, AdType::PLACEMENT,
		AdType::PLACEMENT, AdType::RESERVATION,
		AdType::RESERVATION, AdType::PLACEMENT,
		AdType::PLACEMENT, AdType::RESERVATION
	};
	const std::array<EventType, 8> eventTypes{
		EventType::START, EventType::START, EventType::END, EventType::END,
		EventType::START, EventType::START, EventType::END, EventType::END
	};
	const std::array<double, 8> targets{30, 30, 62, 62, 62, 62, 74, 74};
	std::list<std::shared_ptr<AampTsbMetaData>> reservations;
	std::list<std::shared_ptr<AampTsbMetaData>> placements;
	std::vector<uint32_t> dispatched;
	for (uint32_t index = 0; index < targets.size(); ++index)
	{
		auto metadata = std::make_shared<StrictMock<ReadbackAdMetaData>>(
			adTypes[index], eventTypes[index], AampTime(targets[index]),
			index + 1);
		EXPECT_CALL(*metadata, SendEvent(mAamp.get()))
			.Times(2)
			.WillRepeatedly([&dispatched, index](PrivateInstanceAAMP *)
			{
				dispatched.push_back(index);
			});
		auto &entries = adTypes[index] == AdType::RESERVATION
			? reservations : placements;
		entries.push_back(metadata);
	}
	g_mockAampTsbMetaDataManager =
		std::make_shared<NiceMock<MockAampTsbMetaDataManager>>();
	EXPECT_CALL(*g_mockAampTsbMetaDataManager,
		IsRegisteredType(
			AampTsbMetaData::Type::AD_RESERVATION_METADATA_TYPE, _, _))
		.WillRepeatedly(::testing::DoAll(
			::testing::SetArgReferee<1>(false),
			::testing::SetArgPointee<2>(&reservations), Return(true)));
	EXPECT_CALL(*g_mockAampTsbMetaDataManager,
		IsRegisteredType(
			AampTsbMetaData::Type::AD_PLACEMENT_METADATA_TYPE, _, _))
		.WillRepeatedly(::testing::DoAll(
			::testing::SetArgReferee<1>(true),
			::testing::SetArgPointee<2>(&placements), Return(true)));

	for (size_t pass = 0; pass < 2; ++pass)
	{
		double start = 28;
		ASSERT_EQ(mAampTSBSessionManager->InvokeTsbReaders(
			start, AAMP_NORMAL_PLAY_RATE, eTUNETYPE_SEEK), eAAMPSTATUS_OK);
		for (double position : {28.0, 30.0, 60.0, 62.0, 72.0, 74.0, 76.0})
		{
			auto fragment = std::make_shared<TsbFragmentData>(
				"fragment", eMEDIATYPE_VIDEO, AampTime(position),
				2.0, position, false, "period", nullptr, 1000, 0.0);
			mAampTSBSessionManager->ProcessAdMetadata(
				eMEDIATYPE_VIDEO, fragment, AAMP_NORMAL_PLAY_RATE);
			if (position == 28.0)
			{
				EXPECT_EQ(dispatched.size(), pass * 8);
			}
			if (position == 62.0)
			{
				EXPECT_EQ(dispatched.size(), pass * 8 + 6);
			}
		}
		ASSERT_EQ(dispatched.size(), (pass + 1) * 8);
		for (uint32_t index = 0; index < targets.size(); ++index)
		{
			EXPECT_EQ(dispatched[pass * 8 + index], index);
		}
	}
}

// Test the behaviour when reading the next fragment returns nullptr
TEST_F(AampTsbSessionManagerTests, FindNextNull)
{
	const uint32_t numFreeFragments = 2;

	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;
	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(nullptr));
	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillOnce(Return(AAMP_NORMAL_PLAY_RATE));
	EXPECT_CALL(*g_mockTSBReader, ReadNext(_)).Times(0);

	EXPECT_FALSE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test the behaviour when there are no free fragments in the cache
TEST_F(AampTsbSessionManagerTests, NoFreeFragments)
{
	const uint32_t numFreeFragments = 0;

	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;

	// When numFreeFragments is 0, PushNextTsbFragment should return false immediately
	// without calling FindNext or ReadNext on the TSB reader
	// The real implementation checks: if (numFreeFragments) before proceeding
	EXPECT_CALL(*g_mockTSBReader, FindNext()).Times(0);
	EXPECT_CALL(*g_mockTSBReader, ReadNext(_)).Times(0);

	EXPECT_FALSE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test the behaviour when reading the init fragment fails
TEST_F(AampTsbSessionManagerTests, ReadInitFragmentFailure)
{
	const uint32_t numFreeFragments = 2;

	// Create a dummy TsbInitData object (needed for the constructor)
	std::shared_ptr<TsbInitData> mockInitData = std::make_shared<TsbInitData>(
		"dummyInitUrl", eMEDIATYPE_VIDEO, 0.0, StreamInfo{}, "dummyPeriodId", 0
	);

	// Create dummy parameters
	std::string dummyUrl = "dummyUrl";
	AampMediaType dummyMediaType = eMEDIATYPE_VIDEO;
	double dummyPosition = 0.0;
	double dummyDuration = 1.0;
	double dummyPts = 0.0;
	bool dummyDisc = false;
	std::string dummyPrId = "dummyPeriodId";
	uint32_t dummyTimeScale = 1000;
	double dummyPTSOffsetSec = 0.0;


	// Create a TsbFragmentData object with the dummy parameters
	auto mockFragmentData{std::make_shared<TsbFragmentData>(
		dummyUrl, dummyMediaType, dummyPosition, dummyDuration, dummyPts, dummyDisc,
		dummyPrId, mockInitData, dummyTimeScale, dummyPTSOffsetSec)};

	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;

	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillRepeatedly(Return(AAMP_NORMAL_PLAY_RATE));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(mockFragmentData));

	EXPECT_CALL(*g_mockTSBReader, ReadNext(_)).Times(1);

	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).WillRepeatedly(Return(10));
	// Simulate Read failure for init fragment
	EXPECT_CALL(*g_mockTSBStore, Read(_, _, _)).WillOnce(Return(TSB::Status::FAILED));

	EXPECT_FALSE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test that the init fragment is not injected if it has not changed
TEST_F(AampTsbSessionManagerTests, SameInitFragment)
{
	const uint32_t numFreeFragments = 2;
	std::string dummyUrl = "dummyUrl";
	AampMediaType dummyMediaType = eMEDIATYPE_VIDEO;
	double dummyPosition = 0.0;
	double dummyDuration = 1.0;
	double dummyPts = 0.0;
	bool dummyDisc = false;
	std::string dummyPrId = "dummyPeriodId";
	uint32_t dummyTimeScale = 1000;
	double dummyPTSOffsetSec = 0.0;

	auto mockInitData = std::make_shared<TsbInitData>("dummyInitUrl", eMEDIATYPE_VIDEO, 0.0, StreamInfo{}, "dummyPeriodId", 0);
	// Create a TsbFragmentData object with the dummy parameters
	auto mockFragmentData{std::make_shared<TsbFragmentData>(
		dummyUrl, dummyMediaType, dummyPosition, dummyDuration, dummyPts, dummyDisc,
		dummyPrId, mockInitData, dummyTimeScale, dummyPTSOffsetSec
	)};

	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;
	// Last init fragment data is set to the same value as the init fragment data for mockFragmentData
	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mLastInitFragmentData = mockInitData;

	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillRepeatedly(Return(AAMP_NORMAL_PLAY_RATE));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(mockFragmentData));

	EXPECT_CALL(*g_mockTSBReader, ReadNext(mockFragmentData)).Times(1);

	// Called by AampTSBSessionManager::Read(). It should be called only once
	// for the media fragment. It has to return a value > 0
	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).WillOnce(Return(10));

	// Called only once for the media fragment injection
	EXPECT_CALL(*g_mockMediaStreamContext, CacheTsbFragment(_)).WillOnce(Return(true));

	EXPECT_TRUE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test that the init fragment is injected if it has changed
TEST_F(AampTsbSessionManagerTests, FirstDownload_Success)
{
	const uint32_t numFreeFragments = 2;
	std::string dummyUrl = "dummyUrl";
	AampMediaType dummyMediaType = eMEDIATYPE_VIDEO;
	double dummyPosition = 0.0;
	double dummyDuration = 1.0;
	double dummyPts = 0.0;
	bool dummyDisc = false;
	std::string dummyPrId = "dummyPeriodId";
	uint32_t dummyTimeScale = 1000;
	double dummyPTSOffsetSec = 0.0;

	auto mockInitData = std::make_shared<TsbInitData>("dummyInitUrl", eMEDIATYPE_VIDEO, 0.0, StreamInfo{}, "dummyPeriodId", 0);
	// Create a TsbFragmentData object with the dummy parameters
	auto mockFragmentData{std::make_shared<TsbFragmentData>(
		dummyUrl, dummyMediaType, dummyPosition, dummyDuration, dummyPts, dummyDisc,
		dummyPrId, mockInitData, dummyTimeScale, dummyPTSOffsetSec
	)};

	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;

	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillRepeatedly(Return(AAMP_NORMAL_PLAY_RATE));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(mockFragmentData));

	EXPECT_CALL(*g_mockTSBReader, ReadNext(mockFragmentData)).Times(1);

	// Called by AampTSBSessionManager::Read(), once for the init fragment and
	// once for the first media fragment. It has to return a value > 0
	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).Times(2).WillRepeatedly(Return(10));

	// Called for the init fragment injection followed by the first media fragment
	EXPECT_CALL(*g_mockMediaStreamContext, CacheTsbFragment(_)).Times(2).WillRepeatedly(Return(true));

	EXPECT_TRUE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test that the init fragment is injected but the fragment is not
TEST_F(AampTsbSessionManagerTests, OnlyFreeFragmentForInit)
{
	const uint32_t numFreeFragments = 2;
	std::string dummyUrl = "dummyUrl";
	AampMediaType dummyMediaType = eMEDIATYPE_VIDEO;
	double dummyPosition = 0.0;
	double dummyDuration = 1.0;
	double dummyPts = 0.0;
	bool dummyDisc = false;
	std::string dummyPrId = "dummyPeriodId";
	uint32_t dummyTimeScale = 1000;
	double dummyPTSOffsetSec = 0.0;

	auto mockInitData = std::make_shared<TsbInitData>("dummyInitUrl", eMEDIATYPE_VIDEO, dummyPosition, StreamInfo{}, "dummyPeriodId", 0);
	// Create a TsbFragmentData object with the dummy parameters
	auto mockFragmentData{std::make_shared<TsbFragmentData>(
		dummyUrl, dummyMediaType, dummyPosition, dummyDuration, dummyPts, dummyDisc,
		dummyPrId, mockInitData, dummyTimeScale, dummyPTSOffsetSec
	)};

	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;

	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillRepeatedly(Return(AAMP_NORMAL_PLAY_RATE));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(mockFragmentData));
	EXPECT_CALL(*g_mockTSBReader, ReadNext(_)).Times(0);
	// CacheFragment not called because need space for both init and media fragments
	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).Times(0);
	EXPECT_CALL(*g_mockMediaStreamContext, CacheTsbFragment(_)).Times(0);
	EXPECT_FALSE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), 1));

	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(mockFragmentData));
	EXPECT_CALL(*g_mockTSBReader, ReadNext(_)).Times(1);
	// Called twice for init and media fragments
	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).Times(2).WillRepeatedly(Return(10));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheTsbFragment(_)).Times(2).WillRepeatedly(Return(true));
	EXPECT_TRUE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test that when skip fragments is called, the next fragment is read
// and the init fragment for the 2nd test fragment is injected
TEST_F(AampTsbSessionManagerTests, SkipFragments)
{
	const uint32_t numFreeFragments = 2;
	std::string dummyUrl = "dummyUrl";
	AampMediaType dummyMediaType = eMEDIATYPE_VIDEO;
	AampTime dummyPosition = 0.0;
	AampTime dummyDuration = 1.0;
	AampTime dummyPts = 0.0;
	bool dummyDisc = false;
	std::string dummyPrId = "dummyPeriodId";
	uint32_t dummyTimeScale = 1000;
	AampTime dummyPTSOffsetSec = 0.0;
	StreamInfo dummyStreamInfo;
	dummyStreamInfo.bandwidthBitsPerSecond = kDefaultBandwidth;

	auto mockInitData = std::make_shared<TsbInitData>("dummyInitUrl", eMEDIATYPE_VIDEO, 0.0, dummyStreamInfo, "dummyPeriodId", 0);

	std::shared_ptr<AampTsbReader> tsbReader = mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO);
	// Set the bandwidth of the reader to the same value as the init fragment to ensure that the new init fragment is
	// injected, even if the bandwidth does not change.
	tsbReader->mCurrentBandwidth = kDefaultBandwidth;
	tsbReader->mTrackEnabled = true;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_VODTrickPlayFPS)).WillRepeatedly(Return(4));

	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillRepeatedly(Return(30.0));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillRepeatedly([=]() mutable {
		static AampTime currentPosition = dummyPosition;
		TsbFragmentDataPtr fragmentData = std::make_shared<TsbFragmentData>(
			dummyUrl, dummyMediaType, currentPosition, dummyDuration, dummyPts, dummyDisc,
			dummyPrId, mockInitData, dummyTimeScale, dummyPTSOffsetSec
		);
		currentPosition += dummyDuration;
		return fragmentData;
	});

	EXPECT_CALL(*g_mockTSBReader, ReadNext(_)).Times(1);

	// Called by AampTSBSessionManager::Read(), once for the init fragment and
	// once for the first media fragment. It has to return a value > 0
	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).Times(2).WillRepeatedly(Return(10));

	// Called for the init fragment injection followed by the first media fragment
	EXPECT_CALL(*g_mockMediaStreamContext, CacheTsbFragment(_)).Times(2).WillRepeatedly(Return(true));

	// Call PushNextTsbFragment, expect the init fragment to be read and injected
	EXPECT_TRUE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test that EnqueueWrite does not call RecalculatePTS when TSBWrite is called with the wrong media type
TEST_F(AampTsbSessionManagerTests, TSBWriteTests_WrongMediaType)
{
	std::shared_ptr<CachedFragment> cachedFragment = std::make_shared<CachedFragment>();
	double FRAG_DURATION = 3.0;

	cachedFragment->initFragment = true;
	cachedFragment->duration = 0;
	cachedFragment->position = 0;
	cachedFragment->fragment.assign(TEST_DATA.begin(), TEST_DATA.end());
	// Valid media types are only VIDEO, AUDIO, SUBTITLE and INIT fragments
	cachedFragment->type = eMEDIATYPE_DEFAULT;

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, RecalculatePTS(_,_,_)).Times(0);
	mAampTSBSessionManager->EnqueueWrite(TEST_BASE_URL, cachedFragment, TEST_PERIOD_ID);
}

// Test EnqueueWrite behaviour for a video init fragment
TEST_F(AampTsbSessionManagerTests, TSBWriteTests_InitFragmentSuccess)
{
	std::shared_ptr<CachedFragment> cachedFragment = std::make_shared<CachedFragment>();
	double FRAG_DURATION = 3.0;

	cachedFragment->initFragment = true;
	cachedFragment->duration = 0;
	cachedFragment->position = 0;
	cachedFragment->fragment.assign(TEST_DATA.begin(), TEST_DATA.end());
	cachedFragment->type = eMEDIATYPE_INIT_VIDEO;

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, RecalculatePTS(eMEDIATYPE_INIT_VIDEO, _, _)).Times(1).WillOnce(Return(0.0));
	mAampTSBSessionManager->EnqueueWrite(TEST_BASE_URL, cachedFragment, TEST_PERIOD_ID);
}

// Test the behaviour when reading from TSB at high rates
// and skipping fragments is required
// This test uses fragments of 2 seconds duration, maximum 4 frames per second and rate of 20.0
// 20 / 4 = 5 seconds, so we expect 2 fragments to be skipped
TEST_F(AampTsbSessionManagerTests, PushNextTsbFragment_SkipFragment)
{
	const uint32_t numFreeFragments = 2;
	int trickplayFPS = 4;
	std::string url = "http://example.com";
	AampMediaType media = eMEDIATYPE_VIDEO;
	double position = 1000.0;
	double duration = 2.0;
	double pts = 0.0;
	bool discont = false;
	std::string periodId = "testPeriodId";
	StreamInfo streamInfo;
	int profileIdx = 0;
	uint32_t timeScale = 240000;
	double PTSOffsetSec = 0.0;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_VODTrickPlayFPS))
		.WillRepeatedly(Return(trickplayFPS));

	// Create init data and fragments
	TsbInitDataPtr initFragment = std::make_shared<TsbInitData>(url, media, position, streamInfo, periodId, profileIdx);
	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;
	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mLastInitFragmentData = initFragment;

	// Mock data manager
	TsbFragmentDataPtr firstFragment = std::make_shared<TsbFragmentData>(url, media, position, duration, pts, discont, periodId, initFragment, timeScale, PTSOffsetSec);
	TsbFragmentDataPtr secondFragment = std::make_shared<TsbFragmentData>(url, media, position + duration, duration, pts + duration, discont, periodId, initFragment, timeScale, PTSOffsetSec);
	secondFragment->prev = firstFragment;
	firstFragment->next = secondFragment;
	TsbFragmentDataPtr thirdFragment = std::make_shared<TsbFragmentData>(url, media, position + 2 * duration, duration, pts + 2 * duration, discont, periodId, initFragment, timeScale, PTSOffsetSec);
	secondFragment->next = thirdFragment;
	thirdFragment->prev = secondFragment;
	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(firstFragment));
	EXPECT_CALL(*g_mockTSBReader, ReadNext(thirdFragment));

	// Set live play position after the third fragment
	mAamp->mTrickModePositionEOS = position + 3 * duration;

	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillRepeatedly(Return(20.0f));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).WillRepeatedly(Return(sizeof(url)));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheTsbFragment(_)).WillOnce(Return(true));

	EXPECT_TRUE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test the behaviour when reading from TSB at high positive rates,
// skipping fragments is required but the next fragment is not available.
// This is a normal scenario when fast-forwarding to live.
// This test uses fragments of 2 seconds duration, maximum 4 frames per second and rate of 20.0
// 20 / 4 = 5 seconds, so we expect 2 fragments to be skipped
TEST_F(AampTsbSessionManagerTests, PushNextTsbFragment_SkipFragment_NotAvailable)
{
	const uint32_t numFreeFragments = 2;
	int trickplayFPS = 4;
	std::string url = "http://example.com";
	AampMediaType media = eMEDIATYPE_VIDEO;
	double position = 1000.0;
	double duration = 2.0;
	double pts = 0.0;
	bool discont = false;
	std::string periodId = "testPeriodId";
	StreamInfo streamInfo;
	int profileIdx = 0;
	uint32_t timeScale = 240000;
	double PTSOffsetSec = 0.0;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_VODTrickPlayFPS))
		.WillRepeatedly(Return(trickplayFPS));

	// Create init data and fragments
	TsbInitDataPtr initFragment = std::make_shared<TsbInitData>(url, media, position, streamInfo, periodId, profileIdx);
	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;
	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mLastInitFragmentData = initFragment;

	// Mock data manager
	TsbFragmentDataPtr firstFragment = std::make_shared<TsbFragmentData>(url, media, position, duration, pts, discont, periodId, initFragment, timeScale, PTSOffsetSec);
	firstFragment->next = nullptr;

	// Set live play position after the fragment
	mAamp->mTrickModePositionEOS = position + duration;

	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(firstFragment));
	EXPECT_CALL(*g_mockTSBReader, ReadNext(_)).Times(0);

	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillRepeatedly(Return(20.0f));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).Times(0);
	EXPECT_CALL(*g_mockMediaStreamContext, CacheTsbFragment(_)).Times(0);

	EXPECT_FALSE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test the behaviour when reading from TSB at high positive rates and reaching the live play position.
// If a fragment position is greater than or equal to the live play position, it should not be skipped.
// This is a normal scenario when fast-forwarding to live.
// This test uses fragments of 2 seconds duration, maximum 4 frames per second and rate of 20.0
// 20 / 4 = 5 seconds, so we expect 2 fragments to be skipped
TEST_F(AampTsbSessionManagerTests, PushNextTsbFragment_SkipFragment_LivePlayPosition)
{
	const uint32_t numFreeFragments = 2;
	int trickplayFPS = 4;
	std::string url = "http://example.com";
	AampMediaType media = eMEDIATYPE_VIDEO;
	double position = 1000.0;
	double duration = 2.0;
	double pts = 0.0;
	bool discont = false;
	std::string periodId = "testPeriodId";
	StreamInfo streamInfo;
	int profileIdx = 0;
	uint32_t timeScale = 240000;
	double PTSOffsetSec = 0.0;

	EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_VODTrickPlayFPS))
		.WillRepeatedly(Return(trickplayFPS));

	// Create init data and fragments
	TsbInitDataPtr initFragment = std::make_shared<TsbInitData>(url, media, position, streamInfo, periodId, profileIdx);
	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;
	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mLastInitFragmentData = initFragment;

	// Mock data manager
	TsbFragmentDataPtr firstFragment = std::make_shared<TsbFragmentData>(url, media, position, duration, pts, discont, periodId, initFragment, timeScale, PTSOffsetSec);
	firstFragment->next = nullptr;
	mAamp->mTrickModePositionEOS = position;	// Live play position matches the position of the first fragment
	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(firstFragment));
	EXPECT_CALL(*g_mockTSBReader, ReadNext(firstFragment));

	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillRepeatedly(Return(20.0f));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).WillRepeatedly(Return(sizeof(url)));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheTsbFragment(_)).WillOnce(Return(true));

	EXPECT_TRUE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test the behaviour when reading from TSB at high negative rates,
// skipping fragments is required but the next fragment is not available.
// This is a normal scenario when rewinding to the beginning of the TSB.
// This test uses fragments of 2 seconds duration, maximum 4 frames per second and rate of 20.0
// 20 / 4 = 5 seconds, so we expect 2 fragments to be skipped
TEST_F(AampTsbSessionManagerTests, PushNextTsbFragment_SkipFragment_BoS)
{
	const uint32_t numFreeFragments = 2;
	int trickplayFPS = 4;
	std::string url = "http://example.com";
	AampMediaType media = eMEDIATYPE_VIDEO;
	double position = 1000.0;
	double duration = 2.0;
	double pts = 0.0;
	bool discont = false;
	std::string periodId = "testPeriodId";
	StreamInfo streamInfo;
	int profileIdx = 0;
	uint32_t timeScale = 240000;
	double PTSOffsetSec = 0.0;

    EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_VODTrickPlayFPS))
      .WillRepeatedly(Return(trickplayFPS));

	// Create init data and fragments
	TsbInitDataPtr initFragment = std::make_shared<TsbInitData>(url, media, position, streamInfo, periodId, profileIdx);
	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mTrackEnabled = true;
	mAampTSBSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->mLastInitFragmentData = initFragment;

	// Mock data manager
	TsbFragmentDataPtr firstFragment = std::make_shared<TsbFragmentData>(url, media, position, duration, pts, discont, periodId, initFragment, timeScale, PTSOffsetSec);
	firstFragment->prev.reset();
	EXPECT_CALL(*g_mockTSBReader, FindNext()).WillOnce(Return(firstFragment));
	EXPECT_CALL(*g_mockTSBReader, ReadNext(firstFragment));

	EXPECT_CALL(*g_mockTSBReader, GetPlaybackRate()).WillRepeatedly(Return(-20.0f));
	EXPECT_CALL(*g_mockTSBReader, IsEos()).WillRepeatedly(Return(false));

	EXPECT_CALL(*g_mockTSBStore, GetSize(_)).WillRepeatedly(Return(sizeof(url)));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheTsbFragment(_)).WillOnce(Return(true));

	EXPECT_TRUE(mAampTSBSessionManager->PushNextTsbFragment(mMediaStreamContext.get(), numFreeFragments));
}

// Test NotifyVideoTsbWaiters functionality
TEST_F(AampTsbSessionManagerTests, NotifyVideoTsbWaiters)
{
	// Spawn a thread that waits for and consume the notification
	std::thread consumerThread([this]() {
		mAampTSBSessionManager->WaitForVideoTsbContentOrAbort();
	});

	// Brief sleep to allow thread to enter waiting state
	// Note: This is a timing assumption, but std::thread provides no "is waiting" status check
	std::this_thread::sleep_for(std::chrono::milliseconds(10));

	mAampTSBSessionManager->NotifyVideoTsbWaiters();

	consumerThread.join();
}

// Test that WaitForVideoTsbContentOrAbort returns immediately when notification is already raised
TEST_F(AampTsbSessionManagerTests, NotifyVideoTsbWaiters_BeforeWait)
{
	mAampTSBSessionManager->NotifyVideoTsbWaiters();

	// Spawn a thread that waits for the notification
	std::thread consumerThread([this]() {
		mAampTSBSessionManager->WaitForVideoTsbContentOrAbort();
	});

	consumerThread.join();
}
