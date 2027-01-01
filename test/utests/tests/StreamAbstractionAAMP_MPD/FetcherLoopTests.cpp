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
#include <chrono>
#include <atomic>
#include <functional>
#include <iterator>
#include <utility>
#include <vector>
#include "priv_aamp.h"
#include "AampConfig.h"
#include "AampScheduler.h"
#include "AampLogManager.h"
#include "fragmentcollector_mpd.h"
#include "MediaStreamContext.h"
#include "MockAampConfig.h"
#include "MockAampUtils.h"
#include "MockAampGstPlayer.h"
#include "MockPrivateInstanceAAMP.h"
#include "MockMediaStreamContext.h"
#include "MockAampMPDDownloader.h"
#include "MockAampStreamSinkManager.h"
#include "MockTSBSessionManager.h"
#include "MockAdManager.h"
#include "MockAampTimeBasedBufferManager.h"
#include "MockAampTrackWorkerManager.h"
#include "AampTrackWorker.hpp"

using ::testing::_;
using ::testing::AnyNumber;
using ::testing::Invoke;
using ::testing::NiceMock;
using ::testing::Return;
using ::testing::SetArgReferee;
using ::testing::StrictMock;
using ::testing::Invoke;
using ::testing::WithArg;
using ::testing::WithArgs;
using ::testing::WithoutArgs;

/**
 * @brief LinearTests tests common base class.
 */
class FetcherLoopTests : public ::testing::Test
{
protected:
	class TestableStreamAbstractionAAMP_MPD : public StreamAbstractionAAMP_MPD
	{
	public:
		// Constructor to pass parameters to the base class constructor
		TestableStreamAbstractionAAMP_MPD(PrivateInstanceAAMP *aamp,
										  double seekpos, float rate)
			: StreamAbstractionAAMP_MPD(aamp, seekpos, rate)
		{
		}

		AAMPStatusType InvokeUpdateTrackInfo(bool modifyDefaultBW, bool resetTimeLineIndex)
		{
			return UpdateTrackInfo(modifyDefaultBW, resetTimeLineIndex);
		}

		AAMPStatusType InvokeUpdateMPD(bool init)
		{
			return UpdateMPD(init);
		}

		void InvokeFetcherLoop()
		{
			FetcherLoop();
		}

		int GetCurrentPeriodIdx()
		{
			return mCurrentPeriodIdx;
		}

		int GetIteratorPeriodIdx()
		{
			return mIterPeriodIndex;
		}

		void IncrementIteratorPeriodIdx()
		{
			mIterPeriodIndex++;
		}

		void DecrementIteratorPeriodIdx()
		{
			mIterPeriodIndex--;
		}

		void IncrementCurrentPeriodIdx()
		{
			mCurrentPeriodIdx++;
		}

		void SetIteratorPeriodIdx(int idx)
		{
			mIterPeriodIndex = idx;
		}

		bool InvokeSelectSourceOrAdPeriod(bool &periodChanged, bool &mpdChanged, bool &adStateChanged, bool &waitForAdBreakCatchup, bool &requireStreamSelection, std::string &currentPeriodId)
		{
			return SelectSourceOrAdPeriod(periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup, requireStreamSelection, currentPeriodId);
		}

		bool InvokeIndexSelectedPeriod(bool &periodChanged, bool &adStateChanged, bool &requireStreamSelection, std::string &currentPeriodId)
		{
			return IndexSelectedPeriod(periodChanged, adStateChanged, requireStreamSelection, currentPeriodId);
		}

		bool InvokeCheckEndOfStream(bool &waitForAdBreakCatchup)
		{
			return CheckEndOfStream(waitForAdBreakCatchup);
		}

		void InvokeDetectDiscontinuityAndFetchInit(bool &periodChanged, uint64_t nextSegTime = 0)
		{
			DetectDiscontinuityAndFetchInit(periodChanged, nextSegTime);
		}

		AAMPStatusType InvokeIndexNewMPDDocument(bool updateTrackInfo = false)
		{
			return IndexNewMPDDocument(updateTrackInfo);
		}

		void SetCurrentPeriod(dash::mpd::IPeriod *period)
		{
			mCurrentPeriod = period;
		}

		dash::mpd::IPeriod *GetCurrentPeriod()
		{
			return mCurrentPeriod;
		}

		class PrivateCDAIObjectMPD *GetCDAIObject()
		{
			return mCdaiObject;
		}

		void SetNumberOfTracks(int numTracks)
		{
			// The first numTracks slots (video, audio, subtitle) become active
			mActiveTracks.Clear();
			for (int i = 0; i < numTracks; ++i)
			{
				mActiveTracks.Add(static_cast<AampMediaType>(i));
			}
		}

		void InvokeInitializeWorkers()
		{
			InitializeWorkers();
		}

		void SetIsFogTSB(bool value)
		{
			mIsFogTSB = value;
		}

		void SetPlayRate(float rate)
		{
			mPlayRate = rate;
		}

		void SetBasePeriodOffset(double offset)
		{
			mBasePeriodOffset = offset;
		}

		void SetBasePeriodId(const std::string &id)
		{
			mBasePeriodId = id;
		}

		bool InvokeHandleSeekEOSAndPeriodTransition(double remainingSeek, bool skipToEnd)
		{
			return HandleSeekEOSAndPeriodTransition(remainingSeek, skipToEnd);
		}

		void InvokeSeekInPeriod(double seekPositionSeconds, bool skipToEnd = false)
		{
			SeekInPeriod(seekPositionSeconds, skipToEnd);
		}

		int GetNumberOfTracks() const
		{
			return static_cast<int>(mActiveTracks.Load().Size());
		}

		MediaStreamContext* GetMediaStreamContextAt(int idx)
		{
			if ((idx < 0) || (idx >= AAMP_TRACK_COUNT) || !mActiveTracks.Load().Contains(static_cast<AampMediaType>(idx)))
			{
				return nullptr;
			}
			return mMediaStreamContext[idx].get();
		}

		void SetMediaStreamContextAt(int idx, MediaStreamContext *ctx)
		{
			mMediaStreamContext[idx].reset(ctx);
		}

		/**
		 * When set, the UpdateTrackInfo override returns
		 * eAAMPSTATUS_MANIFEST_CONTENT_ERROR immediately, simulating a
		 * period whose tracks cannot be initialised (e.g. incompatible codec
		 * or empty representation list).
		 */
		bool mForceUpdateTrackInfoFailure{false};

		void SetForceUpdateTrackInfoFailure(bool v)
		{
			mForceUpdateTrackInfoFailure = v;
		}

		AAMPStatusType UpdateTrackInfo(bool modifyDefaultBW,
									   bool resetTimeLineIndex = false,
									   bool isInit = false) override
		{
			if (mForceUpdateTrackInfoFailure)
			{
				return eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
			}
			return StreamAbstractionAAMP_MPD::UpdateTrackInfo(
					modifyDefaultBW, resetTimeLineIndex, isInit);
		}

		std::string GetBasePeriodId() const
		{
			return mBasePeriodId;
		}

		double GetPeriodStartTime() const
		{
			return mPeriodStartTime;
		}

		double GetPeriodDuration() const
		{
			return mPeriodDuration;
		}

		double GetPeriodEndTime() const
		{
			return mPeriodEndTime;
		}
	};

	PrivateInstanceAAMP *mPrivateInstanceAAMP;
	TestableStreamAbstractionAAMP_MPD *mTestableStreamAbstractionAAMP_MPD;
	CDAIObject *mCdaiObj;
	const char *mManifest;
	std::shared_ptr<MPD> mAdMPD;
	const char *mAdManifest;
	static constexpr const char *TEST_AD_MANIFEST_URL = "http://host/ad/manifest.mpd";
	static constexpr const char *TEST_BASE_URL = "http://host/asset/";
	static constexpr const char *TEST_MANIFEST_URL = "http://host/asset/manifest.mpd";
	static constexpr const char *mVodManifest = R"(<?xml version="1.0" encoding="utf-8"?>
			<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="static">
					<Period id="p0" start="PT0S">
							<AdaptationSet id="0" contentType="video">
									<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
											<SegmentTemplate timescale="2500" initialization="video_p0_init.mp4" media="video_p0_$Number$.m4s" startNumber="1">
													<SegmentTimeline>
															<S t="0" d="5000" r="14" />
													</SegmentTimeline>
											</SegmentTemplate>
									</Representation>
							</AdaptationSet>
					</Period>
					<Period id="p1" start="PT30S">
							<AdaptationSet id="1" contentType="video">
									<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
											<SegmentTemplate timescale="2500" initialization="video_p1_init.mp4" media="video_p1_$Number$.m4s" startNumber="16">
													<SegmentTimeline>
															<S t="0" d="5000" r="14" />
													</SegmentTimeline>
											</SegmentTemplate>
									</Representation>
							</AdaptationSet>
					</Period>
			</MPD>
			)";

	/**
	 * @brief Two-period VOD manifest with video and audio (no subtitle).
	 *
	 * Each period is 30 s long and contains 15 x 2 s segments (timescale 2500,
	 * d=5000).  Both periods use startNumber=1 so that, after a period
	 * transition, the video fragmentDescriptor.Number is reset to 1 before
	 * any carry-over seek is applied.
	 *
	 * Used by SeekInPeriod_SubtitleResultNotUsedForPeriodTransition to verify
	 * that the subtitle track's SkipFragments return value does not overwrite
	 * the A/V carry-over seek offset.
	 */
	static constexpr const char *mAVVodManifest = R"(<?xml version="1.0" encoding="utf-8"?>
			<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="static">
					<Period id="p0" start="PT0S">
							<AdaptationSet id="0" contentType="video">
									<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
											<SegmentTemplate timescale="2500" initialization="video_p0_init.mp4" media="video_p0_$Number$.m4s" startNumber="1">
													<SegmentTimeline>
															<S t="0" d="5000" r="14" />
													</SegmentTimeline>
											</SegmentTemplate>
									</Representation>
							</AdaptationSet>
							<AdaptationSet id="1" contentType="audio" lang="eng">
									<Representation id="0" mimeType="audio/mp4" codecs="mp4a.40.2" bandwidth="96000">
											<SegmentTemplate timescale="2500" initialization="audio_p0_init.mp4" media="audio_p0_$Number$.m4s" startNumber="1">
													<SegmentTimeline>
															<S t="0" d="5000" r="14" />
													</SegmentTimeline>
											</SegmentTemplate>
									</Representation>
							</AdaptationSet>
					</Period>
					<Period id="p1" start="PT30S">
							<AdaptationSet id="0" contentType="video">
									<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
											<SegmentTemplate timescale="2500" initialization="video_p1_init.mp4" media="video_p1_$Number$.m4s" startNumber="1">
													<SegmentTimeline>
															<S t="0" d="5000" r="14" />
													</SegmentTimeline>
											</SegmentTemplate>
									</Representation>
							</AdaptationSet>
							<AdaptationSet id="1" contentType="audio" lang="eng">
									<Representation id="0" mimeType="audio/mp4" codecs="mp4a.40.2" bandwidth="96000">
											<SegmentTemplate timescale="2500" initialization="audio_p1_init.mp4" media="audio_p1_$Number$.m4s" startNumber="1">
													<SegmentTimeline>
															<S t="0" d="5000" r="14" />
													</SegmentTimeline>
											</SegmentTemplate>
									</Representation>
							</AdaptationSet>
					</Period>
			</MPD>
			)";

	static constexpr const char *mLiveManifest = R"(<?xml version="1.0" encoding="utf-8"?>
				<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="dynamic">
						<Period id="p0" start="PT0S">
								<AdaptationSet id="0" contentType="video">
										<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
												<SegmentTemplate timescale="2500" initialization="video_p0_init.mp4" media="video_p0_$Number$.m4s" startNumber="1">
														<SegmentTimeline>
																<S t="0" d="5000" r="14" />
														</SegmentTimeline>
												</SegmentTemplate>
										</Representation>
								</AdaptationSet>
						</Period>
						<Period id="p1" start="PT30S">
								<AdaptationSet id="1" contentType="video">
										<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
												<SegmentTemplate timescale="2500" initialization="video_p1_init.mp4" media="video_p1_$Number$.m4s" startNumber="1">
														<SegmentTimeline>
																<S t="0" d="5000" r="14" />
														</SegmentTimeline>
												</SegmentTemplate>
										</Representation>
								</AdaptationSet>
						</Period>
				</MPD>
				)";

	ManifestDownloadResponsePtr mResponse;
	using BoolConfigSettings = std::map<AAMPConfigSettingBool, bool>;
	using IntConfigSettings = std::map<AAMPConfigSettingInt, int>;

	/** @brief Boolean AAMP configuration settings. */
	const BoolConfigSettings mDefaultBoolConfigSettings =
		{
			{eAAMPConfig_EnableMediaProcessor, true},
			{eAAMPConfig_EnableCMCD, false},
			{eAAMPConfig_BulkTimedMetaReport, false},
			{eAAMPConfig_BulkTimedMetaReportLive, false},
			{eAAMPConfig_EnableSCTE35PresentationTime, false},
			{eAAMPConfig_EnableClientDai, true},
			{eAAMPConfig_MatchBaseUrl, false},
			{eAAMPConfig_UseAbsoluteTimeline, false},
			{eAAMPConfig_DisableAC4, false},
			{eAAMPConfig_AudioOnlyPlayback, false},
			{eAAMPConfig_LimitResolution, false},
			{eAAMPConfig_Disable4K, false},
			{eAAMPConfig_DisableTTML, false},
			{eAAMPConfig_PersistHighNetworkBandwidth, false},
			{eAAMPConfig_PersistLowNetworkBandwidth, false},
			{eAAMPConfig_MidFragmentSeek, false},
			{eAAMPConfig_SetLicenseCaching, false},
			{eAAMPConfig_PropagateURIParam, true},
			{eAAMPConfig_DashParallelFragDownload, true},
			{eAAMPConfig_DisableATMOS, false},
			{eAAMPConfig_DisableEC3, false},
			{eAAMPConfig_DisableAC3, false},
			{eAAMPConfig_EnableLowLatencyDash, false},
			{eAAMPConfig_EnableIgnoreEosSmallFragment, false},
			{eAAMPConfig_EnablePTSReStamp, false},
			{eAAMPConfig_LocalTSBEnabled, false},
			{eAAMPConfig_EnableIFrameTrackExtract, false},
			{eAAMPConfig_SynthesizeIframeForVOD, false},
			{eAAMPConfig_EnableABR, true},
			{eAAMPConfig_MPDDiscontinuityHandling, true},
			{eAAMPConfig_MPDDiscontinuityHandlingCdvr, true},
			{eAAMPConfig_ForceMultiPeriodDiscontinuity, false},
			{eAAMPConfig_SuppressDecode, false},
			{eAAMPConfig_useRialtoSink, false},
			{eAAMPConfig_useDirectRialto, false},
			{eAAMPConfig_InterruptHandling, false},
			{eAAMPConfig_UseMp4Demux, false},
			{eAAMPConfig_ProcessLicenseFromEAP, false},
			{eAAMPConfig_EnableProducerReferenceDelay, true},
		};
	BoolConfigSettings mBoolConfigSettings;

	/** @brief Integer AAMP configuration settings. */
	const IntConfigSettings mDefaultIntConfigSettings =
		{
			{eAAMPConfig_ABRCacheLength, DEFAULT_ABR_CACHE_LENGTH},
			{eAAMPConfig_MaxABRNWBufferRampUp, AAMP_HIGH_BUFFER_BEFORE_RAMPUP},
			{eAAMPConfig_MinABRNWBufferRampDown, AAMP_LOW_BUFFER_BEFORE_RAMPDOWN},
			{eAAMPConfig_ABRNWConsistency, DEFAULT_ABR_NW_CONSISTENCY_CNT},
			{eAAMPConfig_RampDownLimit, -1},
			{eAAMPConfig_MaxFragmentCached, DEFAULT_CACHED_FRAGMENTS_PER_TRACK},
			{eAAMPConfig_PrePlayBufferCount, DEFAULT_PREBUFFER_COUNT},
			{eAAMPConfig_VODTrickPlayFPS, TRICKPLAY_VOD_PLAYBACK_FPS},
			{eAAMPConfig_ABRBufferCounter, DEFAULT_ABR_BUFFER_COUNTER},
			{eAAMPConfig_StallTimeoutMS, DEFAULT_STALL_DETECTION_TIMEOUT},
			{eAAMPConfig_AdFulfillmentTimeout, DEFAULT_AD_FULFILLMENT_TIMEOUT},
			{eAAMPConfig_AdFulfillmentTimeoutMax, MAX_AD_FULFILLMENT_TIMEOUT},
			{eAAMPConfig_MaxDownloadBuffer, DEFAULT_MAX_DOWNLOAD_BUFFER},
			{eAAMPConfig_MaxLLDFragmentCached, DEFAULT_LLD_CACHED_FRAGMENTS_PER_TRACK},
			{eAAMPConfig_VodAdBreakLookaheadSec, DEFAULT_VOD_ADBREAK_LOOKAHEAD_SEC}
		};

	IntConfigSettings mIntConfigSettings;

	void SetUp()
	{
		if (gpGlobalConfig == nullptr)
		{
			gpGlobalConfig = new AampConfig();
		}
		mPrivateInstanceAAMP = new PrivateInstanceAAMP(gpGlobalConfig);
		mPrivateInstanceAAMP->mIsDefaultOffset = true;
		g_mockAampConfig = std::make_shared<NiceMock<MockAampConfig>>();
		assert( g_mockAampUtils == nullptr );
		g_mockAampGstPlayer = std::make_shared<MockAAMPGstPlayer>(
			mPrivateInstanceAAMP);
		mPrivateInstanceAAMP->mIsDefaultOffset = true;
		g_mockPrivateInstanceAAMP =
			std::make_shared<NiceMock<MockPrivateInstanceAAMP>>();
		g_mockMediaStreamContext =
			std::make_shared<StrictMock<MockMediaStreamContext>>();
		g_mockAampMPDDownloader =
			std::make_shared<StrictMock<MockAampMPDDownloader>>();
		g_mockAampStreamSinkManager =
			std::make_shared<NiceMock<MockAampStreamSinkManager>>();
		g_MockPrivateCDAIObjectMPD =
			std::make_shared<NiceMock<MockPrivateCDAIObjectMPD>>();
		mTestableStreamAbstractionAAMP_MPD = nullptr;
		//assert( mTestableStreamAbstractionAAMP_MPD == nullptr );
		mManifest = NULL;
		assert( mManifest == nullptr );
		mBoolConfigSettings = mDefaultBoolConfigSettings;
		mIntConfigSettings = mDefaultIntConfigSettings;
		mResponse = MakeSharedManifestDownloadResponsePtr();
		mCdaiObj = NULL;
		mAdManifest = nullptr;
		mAdMPD = nullptr;
		assert( mCdaiObj == NULL );
	}

	void TearDown()
	{
		if (mTestableStreamAbstractionAAMP_MPD)
		{
			mPrivateInstanceAAMP->GetAampTrackWorkerManager()->RemoveWorkers();
			delete mTestableStreamAbstractionAAMP_MPD;
			mTestableStreamAbstractionAAMP_MPD = nullptr;
		}

		delete mPrivateInstanceAAMP;
		mPrivateInstanceAAMP = nullptr;

		delete mCdaiObj;
		mCdaiObj = nullptr;

		delete gpGlobalConfig;
		gpGlobalConfig = nullptr;

		if (g_mockAampUtils)
		{
			g_mockAampUtils.reset();
		}

		g_mockAampConfig.reset();

		g_mockAampGstPlayer.reset();

		g_mockPrivateInstanceAAMP.reset();

		g_mockMediaStreamContext.reset();

		g_mockAampMPDDownloader.reset();

		g_mockAampStreamSinkManager.reset();

		g_MockPrivateCDAIObjectMPD.reset();

		mManifest = nullptr;
		mResponse = nullptr;
		mAdMPD.reset();
	}

public:
	void GetMPDFromManifest(ManifestDownloadResponsePtr response)
	{
		std::string manifestStr = std::string(
											  response->mMPDDownloadResponse->mDownloadData.begin(),
											  response->mMPDDownloadResponse->mDownloadData.end() );
		xmlTextReaderPtr reader = xmlReaderForMemory(
													 (char *)manifestStr.c_str(),
													 (int)manifestStr.length(),
													 NULL, NULL, 0);
		assert( reader );
		if (reader != NULL)
		{
			assert( response->mRootNode == NULL );
			if (xmlTextReaderRead(reader))
			{
				response->mRootNode = MPDProcessNode(&reader, TEST_MANIFEST_URL);
				assert( response->mRootNode );
				if (response->mRootNode != NULL)
				{
					dash::mpd::MPD *mpd = response->mRootNode->ToMPD();
					if (mpd)
					{
						std::shared_ptr<dash::mpd::IMPD> tmp_ptr(mpd);
						response->mMPDInstance = tmp_ptr;
						response->GetMPDParseHelper()->Initialize(mpd);
					}
				}
			}
		}
		xmlFreeTextReader(reader);
	}

	/**
	 * @brief Get manifest helper method for MPDDownloader
	 *
	 * @param[in] remoteUrl Manifest url
	 * @param[out] buffer Buffer containing manifest data
	 * @retval true on success
	 */
	ManifestDownloadResponsePtr GetManifestForMPDDownloader()
	{
		//assert( !mResponse->mMPDInstance );
		if (!mResponse->mMPDInstance)
		{
			ManifestDownloadResponsePtr response = MakeSharedManifestDownloadResponsePtr();
			response->mMPDStatus = AAMPStatusType::eAAMPSTATUS_OK;
			response->mMPDDownloadResponse->iHttpRetValue = 200;
			response->mMPDDownloadResponse->sEffectiveUrl = std::string(TEST_MANIFEST_URL);
			assert( mManifest);
			response->mMPDDownloadResponse->mDownloadData.assign( (uint8_t *)mManifest, (uint8_t *)&mManifest[strlen(mManifest)] );
			GetMPDFromManifest(response);
			mResponse = response;
		}
		return mResponse;
	}

	/**
	 * @brief Initialize the MPD instance
	 *
	 * This will:
	 *  - Download the manifest.
	 *  - Parse the manifest.
	 *  - Cache the initialization fragments.
	 *
	 * @param[in] manifest Manifest data
	 * @param[in] tuneType Optional tune type
	 * @param[in] seekPos Optional seek position in seconds
	 * @param[in] rate Optional play rate
	 * @return eAAMPSTATUS_OK on success or another value on error
	 */
	AAMPStatusType InitializeMPD(const char *manifest, TuneType tuneType = TuneType::eTUNETYPE_NEW_NORMAL, double seekPos = 0.0, float rate = AAMP_NORMAL_PLAY_RATE, bool isLive = false)
	{
		AAMPStatusType status;

		mManifest = manifest;

		/* Setup configuration mock. */
		for (const auto &b : mBoolConfigSettings)
		{
			EXPECT_CALL(*g_mockAampConfig, IsConfigSet(b.first))
				.Times(AnyNumber())
				.WillRepeatedly(Return(b.second));
		}

		for (const auto &i : mIntConfigSettings)
		{
			EXPECT_CALL(*g_mockAampConfig, GetConfigValue(i.first))
				.Times(AnyNumber())
				.WillRepeatedly(Return(i.second));
		}

		/* PrivateInstanceAAMP and the StreamAbstraction object should have the same rate. */
		mPrivateInstanceAAMP->rate = rate;
		/* Create MPD instance. */
		mTestableStreamAbstractionAAMP_MPD = new TestableStreamAbstractionAAMP_MPD(mPrivateInstanceAAMP, seekPos, rate);
		mCdaiObj = new CDAIObjectMPD(mPrivateInstanceAAMP);
		mTestableStreamAbstractionAAMP_MPD->SetCDAIObject(mCdaiObj);

		mPrivateInstanceAAMP->SetManifestUrl(TEST_MANIFEST_URL);

		/* Initialize MPD. */
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, SetState(eSTATE_PREPARING, true));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLiveStream())
			.Times(AnyNumber())
			.WillRepeatedly(Return(false));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState())
			.Times(AnyNumber())
			.WillRepeatedly(Return(eSTATE_PREPARING));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, SetLLDashChunkMode(_));

		// For the time being return the same manifest again
		EXPECT_CALL(*g_mockAampMPDDownloader, GetManifest(_, _, _))
			.WillRepeatedly(WithoutArgs(Invoke(this, &FetcherLoopTests::GetManifestForMPDDownloader)));
		status = mTestableStreamAbstractionAAMP_MPD->Init(tuneType);
		return status;
	}

	/**
	 * @brief Initialize the Ad MPD instance
	 *
	 * This will:
	 *  - Parse the manifest.
	 *
	 * @param[in] manifest Manifest data
	 */
	void InitializeAdMPDObject(const char *manifest)
	{
		if (manifest)
		{
			mAdManifest = manifest;
			std::string manifestStr = mAdManifest;
			xmlTextReaderPtr reader = xmlReaderForMemory((char *)manifestStr.c_str(), (int)manifestStr.length(), NULL, NULL, 0);
			if (reader != NULL)
			{
				if (xmlTextReaderRead(reader))
				{
					Node *rootNode = MPDProcessNode(&reader, TEST_AD_MANIFEST_URL);
					if (rootNode != NULL)
					{
						mAdMPD.reset(rootNode->ToMPD());
						delete rootNode;
					}
				}
			}
			xmlFreeTextReader(reader);
		}
	}

	/**
	 * @brief Push next fragment helper method
	 *
	 * @param[in] trackType Media track type
	 */
	bool PushNextFragment(TrackType trackType)
	{
		MediaTrack *track = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(trackType);
		EXPECT_NE(track, nullptr);

		MediaStreamContext *pMediaStreamContext = static_cast<MediaStreamContext *>(track);

		return mTestableStreamAbstractionAAMP_MPD->PushNextFragment(pMediaStreamContext, 0);
	}

	/**
	 * @brief Call PushNextFragment() on a track whose Representation has no segment info
	 *
	 * Temporarily points the track's context at the first Representation of
	 * AdaptationSet[adaptationSetIdx] in altManifest (which must have no
	 * SegmentTemplate/SegmentBase/SegmentList), calls PushNextFragment() twice,
	 * then restores the original AdaptationSet/Representation.
	 *
	 * @param[in] altManifest MPD containing the Representation to use
	 * @param[in] trackType Media track type
	 * @param[in] expectedMediaType Expected media type of the track's context
	 * @param[in] adaptationSetIdx AdaptationSet index in altManifest
	 * @param[in] expectedBaseUrlCount Expected number of Representation-level BaseURLs
	 * @param[in] curlInstance Curl instance passed to PushNextFragment()
	 * @retval eos flag of the track after the calls
	 */
	bool PushNextFragmentWithoutSegmentInfo(const char *altManifest, TrackType trackType, AampMediaType expectedMediaType,
											size_t adaptationSetIdx, size_t expectedBaseUrlCount, unsigned int curlInstance)
	{
		MediaStreamContext *ctx = static_cast<MediaStreamContext *>(mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(trackType));
		EXPECT_NE(ctx, nullptr);
		if (ctx == nullptr)
		{
			return false;
		}
		EXPECT_EQ(ctx->mediaType, expectedMediaType);

		/* Keeps the alternate MPD (and so the swapped-in Representation) alive until restored. */
		ManifestDownloadResponsePtr altResponse = MakeSharedManifestDownloadResponsePtr();
		altResponse->mMPDDownloadResponse->mDownloadData.assign((uint8_t *)altManifest, (uint8_t *)&altManifest[strlen(altManifest)]);
		GetMPDFromManifest(altResponse);
		EXPECT_NE(altResponse->mMPDInstance, nullptr);
		if (altResponse->mMPDInstance == nullptr)
		{
			return false;
		}

		IAdaptationSet *altAdaptationSet = altResponse->mMPDInstance->GetPeriods().at(0)->GetAdaptationSets().at(adaptationSetIdx);
		IRepresentation *altRepresentation = altAdaptationSet->GetRepresentation().at(0);
		/* Sanity check the Representation really reaches the final fallback branch. */
		EXPECT_EQ(altRepresentation->GetSegmentTemplate(), nullptr);
		EXPECT_EQ(altRepresentation->GetSegmentBase(), nullptr);
		EXPECT_EQ(altRepresentation->GetSegmentList(), nullptr);
		EXPECT_EQ(altAdaptationSet->GetSegmentTemplate(), nullptr);
		EXPECT_EQ(altRepresentation->GetBaseURLs().size(), expectedBaseUrlCount);

		const IAdaptationSet *origAdaptationSet = ctx->adaptationSet;
		const IRepresentation *origRepresentation = ctx->representation;
		ctx->adaptationSet = altAdaptationSet;
		ctx->representation = altRepresentation;
		ctx->eos = false;

		/* This branch must never try to download anything. */
		EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _)).Times(0);

		bool ret = true;
		/* No BaseURL (expectedBaseUrlCount == 0): must not throw. */
		EXPECT_NO_THROW(ret = mTestableStreamAbstractionAAMP_MPD->PushNextFragment(ctx, curlInstance));
		EXPECT_FALSE(ret);
		bool eosAfterFirstCall = ctx->eos;

		/* FetcherLoop calls again on the next iteration while eos is false; state must be stable. */
		EXPECT_NO_THROW(ret = mTestableStreamAbstractionAAMP_MPD->PushNextFragment(ctx, curlInstance));
		EXPECT_FALSE(ret);
		EXPECT_EQ(ctx->eos, eosAfterFirstCall);

		bool eos = ctx->eos;
		ctx->adaptationSet = origAdaptationSet;
		ctx->representation = origRepresentation;
		ctx->eos = false;
		return eos;
	}
};

/**
 * @brief SelectSourceOrAdPeriod tests.
 *
 * The tests verify the SelectSourceOrAdPeriod method of StreamAbstractionAAMP_MPD in forward period
 * change scenarios.
 */
TEST_F(FetcherLoopTests, SelectSourceOrAdPeriodTests1)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	bool ret = false;
	/* InitializeMPD() immediately fetches each track's init segment before
	 * buffering any media fragments. Register this expectation before calling
	 * InitializeMPD() to prevent an "unexpected call" mock failure. The
	 * isInitSegment=true constraint (6th arg) verifies AAMP correctly flags
	 * this as an init-segment download. */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));
	status = InitializeMPD(mVodManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Index the first period
	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false); (void)status;
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 0);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx(), 0);

	// Index the next period
	mTestableStreamAbstractionAAMP_MPD->IncrementIteratorPeriodIdx();
	bool periodChanged = false;
	bool adStateChanged = false;
	bool waitForAdBreakCatchup = false;
	bool requireStreamSelection = false;
	bool mpdChanged = false;
	std::string currentPeriodId = "p0";

	/*
	 * Test the scenario where period change happens
	 * The period is changed and requireStreamSelection is set to true
	 */
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeSelectSourceOrAdPeriod(periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup, requireStreamSelection, currentPeriodId);
	EXPECT_EQ(ret, true);
	EXPECT_EQ(requireStreamSelection, true);
	EXPECT_EQ(periodChanged, true);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx());
}

/**
 * @brief SelectSourceOrAdPeriod tests.
 *
 * The tests verify the SelectSourceOrAdPeriod method of StreamAbstractionAAMP_MPD in end of period
 * change scenarios.
 */
TEST_F(FetcherLoopTests, SelectSourceOrAdPeriodTests2)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	bool ret = false;
	/* InitializeMPD() immediately fetches each track's init segment before
	 * buffering any media fragments. Register this expectation before calling
	 * InitializeMPD() to prevent an "unexpected call" mock failure. The
	 * isInitSegment=true constraint (6th arg) verifies AAMP correctly flags
	 * this as an init-segment download. */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p1_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));
	status = InitializeMPD(mVodManifest, eTUNETYPE_SEEK, 35);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Index the initial values
	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false); (void)status;
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 1);
	mTestableStreamAbstractionAAMP_MPD->SetIteratorPeriodIdx(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx());

	// Index the next period, wait for the selection
	mTestableStreamAbstractionAAMP_MPD->IncrementIteratorPeriodIdx();
	bool periodChanged = false;
	bool adStateChanged = false;
	bool waitForAdBreakCatchup = false;
	bool requireStreamSelection = false;
	bool mpdChanged = false;
	std::string currentPeriodId = "p1";

	/*
	 * Test the scenario where period change happens, it is already at the boundary
	 * so no change in period
	 */
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeSelectSourceOrAdPeriod(periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup, requireStreamSelection, currentPeriodId);
	EXPECT_EQ(ret, false);
	EXPECT_EQ(requireStreamSelection, false);
	EXPECT_EQ(periodChanged, false);
}

/**
 * @brief IndexSelectedPeriod tests.
 *
 * The tests verify the live behavior of IndexSelectedPeriod method of StreamAbstractionAAMP_MPD
 * when nothing selected.
 */
TEST_F(FetcherLoopTests, IndexSelectedPeriodTests1)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	bool ret = false;

	/* InitializeMPD() immediately fetches each track's init segment before
	 * buffering any media fragments. Register this expectation before calling
	 * InitializeMPD() to prevent an "unexpected call" mock failure. The
	 * isInitSegment=true constraint (6th arg) verifies AAMP correctly flags
	 * this as an init-segment download. */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p1_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));
	status = InitializeMPD(mLiveManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Testing Indexing behavior of the period
	MediaStreamContext *pMediaStreamContext = static_cast<MediaStreamContext *>(mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	bool periodChanged = true;
	bool adStateChanged = false;
	bool requireStreamSelection = true;
	std::string currentPeriodId = "p1";

	/*
	 * Test the scenario where period index happens
	 * All the values are reset to default
	 */
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeIndexSelectedPeriod(periodChanged, adStateChanged, requireStreamSelection, currentPeriodId);
	EXPECT_EQ(pMediaStreamContext->fragmentDescriptor.Time, 0);
	EXPECT_EQ(pMediaStreamContext->fragmentDescriptor.Number, 1);
	EXPECT_EQ(pMediaStreamContext->eos, false);
	EXPECT_EQ(pMediaStreamContext->fragmentOffset, 0);
	EXPECT_EQ(pMediaStreamContext->fragmentIndex, 0);
	EXPECT_EQ(ret, true);
}

/**
 * @brief IndexSelectedPeriod tests.
 *
 * The tests verify the IndexSelectedPeriod method of StreamAbstractionAAMP_MPD when period change happens.
 */
TEST_F(FetcherLoopTests, IndexSelectedPeriodTests2)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	bool ret = false;
	/* InitializeMPD() immediately fetches each track's init segment before
	 * buffering any media fragments. Register this expectation before calling
	 * InitializeMPD() to prevent an "unexpected call" mock failure. The
	 * isInitSegment=true constraint (6th arg) verifies AAMP correctly flags
	 * this as an init-segment download. */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));
	status = InitializeMPD(mVodManifest, eTUNETYPE_SEEK, 15);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false); (void)status;

	MediaStreamContext *pMediaStreamContext = static_cast<MediaStreamContext *>(mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 0);
	// seek to 15s ends up in segment starting at epoch 1672531214
	EXPECT_EQ(pMediaStreamContext->fragmentTime, 1672531214.0);
	mTestableStreamAbstractionAAMP_MPD->SetIteratorPeriodIdx(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx());

	// Set current period as next period
	mTestableStreamAbstractionAAMP_MPD->IncrementCurrentPeriodIdx();
	mTestableStreamAbstractionAAMP_MPD->SetCurrentPeriod(mTestableStreamAbstractionAAMP_MPD->GetMPD()->GetPeriods().at(1));
	bool periodChanged = true;
	bool adStateChanged = false;
	bool requireStreamSelection = true;
	std::string currentPeriodId = "p1";

	/*
	 * Test the scenario where period index happens
	 * New period start is indexed at 1672531230
	 */
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeIndexSelectedPeriod(periodChanged, adStateChanged, requireStreamSelection, currentPeriodId);
	EXPECT_EQ(pMediaStreamContext->fragmentTime, 1672531230.0);
	EXPECT_EQ(ret, true);
}

/**
 * @brief IndexSelectedPeriod test when Short Ad occurs and we return to play rest of base period
 *
 */
TEST_F(FetcherLoopTests, IndexSelectedPeriodTests3)
{

	bool periodChanged = false;
	bool adStateChanged = true;
	bool requireStreamSelection = false;
	std::string currentPeriodId = "p1";
	AAMPStatusType status;
	bool ret = false;
	/* important INFO from mLiveManifest2
	 * t="2816000" - presentationTimeOffset="1817600" = 998400
	 * 998400/12800 = 78.0 seconds
	 * i.e 78 seconds has been dropped from the beginning of the period
	 */
	static constexpr const char *liveManifest2 = R"(<?xml version="1.0" encoding="utf-8"?>
				<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT30S" type="dynamic">
						<Period id="p1" start="PT0S">
						<AdaptationSet id="0" contentType="video">
						<Representation id="1080p" mimeType="video/mp4" codecs="hvc1.1.6.L93.90" bandwidth="5000000" width="1920" height="1080" frameRate="25/1">
						<SegmentTemplate timescale="12800" initialization="dash/1080p_init.m4s" media="dash/1080p_$Number%03d$.m4s" startNumber="111" presentationTimeOffset="1817600">
						<SegmentTimeline>
						<S t="2816000" d="25600" r="14" />
						</SegmentTimeline>
						</SegmentTemplate>
						</Representation>
						</AdaptationSet>
						</Period>
				</MPD>
				)";
	/* InitializeMPD() triggers an immediate CacheFragment call for the video
	 * track's init segment before any media fragments are buffered.  The init
	 * segment URL is embedded in the inline manifest above and is not
	 * extracted into a variable here, so a wildcard matcher is used.
	 * Registering this expectation before InitializeMPD() is called is
	 * mandatory: without it the mock raises an "unexpected call" failure
	 * that aborts the test before it reaches the assertions under test.
	 * The isInitSegment=true constraint (6th arg) verifies AAMP correctly
	 * flags this fetch as an init-segment download. */
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));
	status = InitializeMPD(liveManifest2);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false);
	(void)status;

	MediaStreamContext *pMediaStreamContext = static_cast<MediaStreamContext *>(mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));

	const double seekPos = 88;	// We want to seek 88 from the period start
	const double ptoDelta = 78; // Value determined by manifest. See comments in liveManifest2 for details.

	/* Relative to the period start:
	 * we want to seek to position seekPos (88s)
	 * but ptoDelta (78s) has been dropped from the
	 * beginning of the period, so the actual move forward will be seekPos - ptoDelta (10s)
	 */
	double initialFragTime = pMediaStreamContext->fragmentTime;
	EXPECT_EQ(pMediaStreamContext->fragmentDescriptor.Number, 118);
	auto cdaiObj = mTestableStreamAbstractionAAMP_MPD->GetCDAIObject();
	cdaiObj->mContentSeekOffset = seekPos;

	ret = mTestableStreamAbstractionAAMP_MPD->InvokeIndexSelectedPeriod(periodChanged, adStateChanged, requireStreamSelection, currentPeriodId);
	double positionMove = pMediaStreamContext->fragmentTime - initialFragTime;
	AAMPLOG_INFO("fragmentTime %f initialFragTime  %f", pMediaStreamContext->fragmentTime, initialFragTime);
	EXPECT_TRUE((positionMove >= seekPos - ptoDelta) && (positionMove <= seekPos - ptoDelta + 1)); // Seems like it rounds to 11Sec
	EXPECT_EQ(pMediaStreamContext->fragmentDescriptor.Number, 123);								   // 123 -118 = 5 segments which is 10Sec
}

/**
 * @brief DetectDiscotinuityAndFetchInit tests.
 *
 * The tests verify the DetectDiscotinuityAndFetchInit method of StreamAbstractionAAMP_MPD without discontinuity detection.
 */
TEST_F(FetcherLoopTests, DetectDiscotinuityAndFetchInitTests1)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	/* InitializeMPD() fetches each track's init segment before buffering media.
	 * Two expectations are registered:
	 * (a) The wildcard catch-all (Times(AnyNumber)) absorbs any additional
	 *     init-segment calls (e.g. a repeat fetch or an audio track init) so
	 *     the mock does not raise an "unexpected call" failure.
	 * (b) The specific-URL expectation (Times(AtLeast(1))) asserts that the
	 *     video init segment URL derived from the manifest is fetched at least
	 *     once with isInitSegment=true (6th arg). */
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(::testing::AtLeast(1))
		.WillRepeatedly(Return(true));
	status = InitializeMPD(mVodManifest, eTUNETYPE_SEEK, 0);
	EXPECT_EQ(status, eAAMPSTATUS_OK);
	EXPECT_TRUE(::testing::Mock::VerifyAndClearExpectations(g_mockMediaStreamContext.get()));

	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false); (void)status;

	MediaStreamContext *pMediaStreamContext = static_cast<MediaStreamContext *>(mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 0);
	// seek to 0 ends up in segment starting at epoch 1672531200
	EXPECT_EQ(pMediaStreamContext->fragmentTime, 1672531200.0);

	// Change and index the next period,
	mTestableStreamAbstractionAAMP_MPD->IncrementCurrentPeriodIdx();
	mTestableStreamAbstractionAAMP_MPD->SetCurrentPeriod(mTestableStreamAbstractionAAMP_MPD->GetMPD()->GetPeriods().at(1));
	mPrivateInstanceAAMP->SetIsPeriodChangeMarked(true);
	bool periodChanged = true;
	std::string currentPeriodId = "p1";
	mTestableStreamAbstractionAAMP_MPD->InvokeUpdateTrackInfo(false, false);

	/* In the real code path, StreamSelection() resets enabled=false before
	 * UpdateTrackInfo is called, which causes UpdateTrackInfo to set
	 * profileChanged=true on the track. The test calls InvokeUpdateTrackInfo
	 * directly (skipping StreamSelection), so profileChanged stays false.
	 * Set it here to replicate the state that would exist when
	 * DetectDiscontinuityAndFetchInit is called after a real period transition. */
	pMediaStreamContext->profileChanged = true;

	/* Test API to detect discontinuity and fetch the initialization segment
	 * for the next period.
	 * Test the period change (discontinuity) is not marked.
	 * The next period's init segment is still fetched, but it must be
	 * requested without the discontinuity flag.
	 */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p1_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, false, _, _))
		.Times(1)
		.WillOnce(Return(true));
	mTestableStreamAbstractionAAMP_MPD->InvokeDetectDiscontinuityAndFetchInit(periodChanged);
	EXPECT_EQ(mPrivateInstanceAAMP->GetIsPeriodChangeMarked(), false);
}

/**
 * @brief DetectDiscotinuityAndFetchInit tests.
 *
 * The tests verify the DetectDiscotinuityAndFetchInit method  of StreamAbstractionAAMP_MPD with discontinuity process
 */
TEST_F(FetcherLoopTests, DetectDiscotinuityAndFetchInitTests2)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	/* InitializeMPD() fetches each track's init segment before buffering media.
	 * Two expectations are registered:
	 * (a) The wildcard catch-all (Times(AnyNumber)) absorbs any additional
	 *     init-segment calls (e.g. a repeat fetch or an audio track init) so
	 *     the mock does not raise an "unexpected call" failure.
	 * (b) The specific-URL expectation (Times(AtLeast(1))) asserts that the
	 *     video init segment URL derived from the manifest is fetched at least
	 *     once with isInitSegment=true (6th arg). */
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(::testing::AtLeast(1))
		.WillRepeatedly(Return(true));
	status = InitializeMPD(mVodManifest, eTUNETYPE_SEEK, 15);
	EXPECT_EQ(status, eAAMPSTATUS_OK);
	EXPECT_TRUE(::testing::Mock::VerifyAndClearExpectations(g_mockMediaStreamContext.get()));

	// Index the first period
	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false); (void)status;

	// Take MediaStreamContext for video track
	MediaStreamContext *pMediaStreamContext = static_cast<MediaStreamContext *>(mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 0);
	// seek to 15s ends up in segment starting at epoch 1672531214
	EXPECT_EQ(pMediaStreamContext->fragmentTime, 1672531214.0);

	// Index the next period
	mTestableStreamAbstractionAAMP_MPD->IncrementCurrentPeriodIdx();
	mTestableStreamAbstractionAAMP_MPD->SetCurrentPeriod(mTestableStreamAbstractionAAMP_MPD->GetMPD()->GetPeriods().at(1));
	mPrivateInstanceAAMP->SetIsPeriodChangeMarked(true);
	bool periodChanged = true;
	std::string currentPeriodId = "p1";
	uint64_t nextSegTime = 75000;
	mTestableStreamAbstractionAAMP_MPD->InvokeUpdateTrackInfo(false, true);

	/* Test API to detect discontinuity and fetch the initialization segment
	 * for the next period.
	 */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p1_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, true, _, _))
		.Times(1)
		.WillOnce(Return(true));

	mTestableStreamAbstractionAAMP_MPD->InvokeDetectDiscontinuityAndFetchInit(periodChanged, nextSegTime);
	EXPECT_EQ(mPrivateInstanceAAMP->GetIsPeriodChangeMarked(), true);
}

/**
 * @brief BasicFetcherLoop tests.
 *
 * The tests verify the basic fetcher loop functionality for a VOD multi-period MPD.
 */
TEST_F(FetcherLoopTests, BasicFetcherLoop)
{
	std::string fragmentUrl;
	const double expectedFirstPTS = 0.0;
	const AampTime expectedFirstPTSOffset = 30.0;

	AAMPStatusType status;
	/* InitializeMPD() immediately fetches each track's init segment before
	 * buffering any media fragments. Register this expectation before calling
	 * InitializeMPD() to prevent an "unexpected call" mock failure. The
	 * isInitSegment=true constraint (6th arg) verifies AAMP correctly flags
	 * this as an init-segment download. */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(::testing::AtLeast(1))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, false, _, _, _))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	status = InitializeMPD(mVodManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	/* Push the first video segment to present.
	 * The segment starts at time 40.0s and has a duration of 2.0s.
	 */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p1_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(::testing::AtLeast(1))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, false, _, _, _))
		.WillRepeatedly(Return(true));

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));

	/* Invoke the fetcher loop. */
	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 1);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx(), 2);

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBSessionManager()).WillRepeatedly(Return(nullptr));
	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillOnce(Return(false));
	// GetFirstPTS should return the first PTS value if EnablePTSReStamp is not set */
	EXPECT_EQ(expectedFirstPTS, mTestableStreamAbstractionAAMP_MPD->GetFirstPTS());

	EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillOnce(Return(true));
	// GetFirstPTS should return the restamped first PTS value if EnablePTSReStamp is set */
	EXPECT_EQ(expectedFirstPTS + expectedFirstPTSOffset.inSeconds(), mTestableStreamAbstractionAAMP_MPD->GetFirstPTS());
}

/**
 * @brief BasicFetcherLoop tests.
 *
 * The tests verify the basic fetcher loop functionality for a Live multi-period MPD.
 */
TEST_F(FetcherLoopTests, BasicFetcherLoopLive)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	/* InitializeMPD() immediately fetches each track's init segment before
	 * buffering any media fragments. Register this expectation before calling
	 * InitializeMPD() to prevent an "unexpected call" mock failure. The
	 * isInitSegment=true constraint (6th arg) verifies AAMP correctly flags
	 * this as an init-segment download. */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(::testing::AtLeast(1))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));

	status = InitializeMPD(mLiveManifest, eTUNETYPE_SEEK, 27.0);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	/* Push the first video segment to present.
	 * The segment starts at time 40.0s and has a duration of 2.0s.
	 */
	// Add the new EXPECT_CALL for DownloadsAreEnabled
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([]()
						{
							static int counter = 0;
							return (++counter < 20); });
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p1_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(::testing::AtLeast(1))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, false, _, _, _))
		.WillRepeatedly(Return(true));

	/* Invoke the fetcher loop. */
	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 1);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx(), 1);
}

/**
 * @brief SelectSourceOrAdPeriod tests.
 *
 * The tests verify the SelectSourceOrAdPeriod method of StreamAbstractionAAMP_MPD when transitioning
 * from a CDAI ad period to a regular period
 */
TEST_F(FetcherLoopTests, SelectSourceOrAdPeriodTests3)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	bool ret = false;
	/* InitializeMPD() immediately fetches each track's init segment before
	 * buffering any media fragments. Register this expectation before calling
	 * InitializeMPD() to prevent an "unexpected call" mock failure. The
	 * isInitSegment=true constraint (6th arg) verifies AAMP correctly flags
	 * this as an init-segment download. */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));
	status = InitializeMPD(mLiveManifest, eTUNETYPE_SEEK, 10);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Index the initial values
	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false); (void)status;
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 0);
	mTestableStreamAbstractionAAMP_MPD->SetIteratorPeriodIdx(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx());

	// Index the next period, wait for the selection
	// mTestableStreamAbstractionAAMP_MPD->IncrementIteratorPeriodIdx();
	// Set the ad variables, we have finished ad playback and waiting for base period to catchup
	auto cdaiObj = mTestableStreamAbstractionAAMP_MPD->GetCDAIObject();
	cdaiObj->mAdState = AdState::IN_ADBREAK_WAIT2CATCHUP;
	std::string periodId = "p0";
	std::string endPeriodId = "p1"; // landing in p1
	// Add ads to the adBreak
	cdaiObj->mAdBreaks = {
		{periodId, AdBreakObject(30000, std::make_shared<std::vector<AdNode>>(), "", 0, 30000)}};
	// ad is currently not placed
	cdaiObj->mAdBreaks[periodId].ads->emplace_back(false /*invalid*/, false /*placed*/, true /*resolved*/,
												   "adId1" /*adId*/, "url" /*url*/, 30000 /*duration*/, periodId /*basePeriodId*/, 0 /*basePeriodOffset*/, nullptr /*mpd*/);
	cdaiObj->mCurAdIdx = 0;
	cdaiObj->mCurAds = cdaiObj->mAdBreaks[periodId].ads;
	cdaiObj->mCurPlayingBreakId = periodId;

	bool periodChanged = false;
	bool adStateChanged = true; // since we finished playing an ad
	bool waitForAdBreakCatchup = false;
	bool requireStreamSelection = false;
	bool mpdChanged = false;
	std::string currentPeriodId = "p0";


	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBSessionManager()).WillRepeatedly(Return(nullptr));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendAdReservationEvent(_, _, _, _, _, _)).Times(AnyNumber());

	/*
	 * Test the scenario where ad is not placed and we are waiting for base period to catchup
	 */
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeSelectSourceOrAdPeriod(periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup, requireStreamSelection, currentPeriodId);
	EXPECT_FALSE(ret);
	// Still in IN_ADBREAK_WAIT2CATCHUP
	EXPECT_FALSE(adStateChanged);
	EXPECT_TRUE(waitForAdBreakCatchup);
	EXPECT_EQ(cdaiObj->mAdState, AdState::IN_ADBREAK_WAIT2CATCHUP);

	/*
	 * Test the scenario where the manifest is refreshed, but ad is not placed and we are waiting for base period to catchup
	 */
	mpdChanged = true;
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeSelectSourceOrAdPeriod(periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup, requireStreamSelection, currentPeriodId);
	EXPECT_FALSE(ret);
	// Still in IN_ADBREAK_WAIT2CATCHUP
	EXPECT_FALSE(adStateChanged);
	EXPECT_TRUE(waitForAdBreakCatchup);
	EXPECT_EQ(cdaiObj->mAdState, AdState::IN_ADBREAK_WAIT2CATCHUP);

	/*
	 * Test the scenario where the manifest is refreshed, ad is placed but the next period is empty and hence adbreak is not placed
	 */
	mpdChanged = true;
	cdaiObj->mAdBreaks[periodId].ads->at(cdaiObj->mCurAdIdx).placed = true;
	cdaiObj->mAdBreaks[periodId].mAdBreakPlaced = false;
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeSelectSourceOrAdPeriod(periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup, requireStreamSelection, currentPeriodId);
	EXPECT_FALSE(ret);
	// Still in IN_ADBREAK_WAIT2CATCHUP
	EXPECT_FALSE(adStateChanged);
	EXPECT_TRUE(waitForAdBreakCatchup);
	EXPECT_EQ(cdaiObj->mAdState, AdState::IN_ADBREAK_WAIT2CATCHUP);

	/*
	 * Test the scenario where the manifest is refreshed, ad and adbreak are placed
	 */
	mpdChanged = true;
	cdaiObj->mAdBreaks[periodId].ads->at(cdaiObj->mCurAdIdx).placed = true;
	cdaiObj->mAdBreaks[periodId].endPeriodId = endPeriodId;
	cdaiObj->mAdBreaks[periodId].endPeriodOffset = 0; // aligned to boundary
	cdaiObj->mAdBreaks[periodId].mAdBreakPlaced = true;
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeSelectSourceOrAdPeriod(periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup, requireStreamSelection, currentPeriodId);
	EXPECT_TRUE(ret);
	// Now in OUTSIDE_ADBREAK
	EXPECT_FALSE(adStateChanged);
	// periodChanged is now true
	EXPECT_TRUE(periodChanged);
	EXPECT_FALSE(waitForAdBreakCatchup);
	EXPECT_EQ(cdaiObj->mAdState, AdState::OUTSIDE_ADBREAK);
	EXPECT_EQ(currentPeriodId, endPeriodId);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriod()->GetId(), endPeriodId);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx(), 1);
}

/**
 * @brief GenerateFragmentURLList tests.
 *
 * The tests verify the GenerateFragmentURLList method of StreamAbstractionAAMP_MPD for
 * video-only manifest scenarios. The function should generate URLs for all representations
 * in the adaptation set at a specific Number/Time specified in the MediaStreamContext.
 */
TEST_F(FetcherLoopTests, GenerateFragmentURLListVideoOnly)
{
	static const char *videoOnlyManifest = R"(<?xml version="1.0" encoding="utf-8"?>
		<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="static">
			<Period id="p0" start="PT0S">
				<AdaptationSet id="0" contentType="video">
					<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_p0_init.mp4" media="video_p0_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="9" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
			</Period>
		</MPD>
		)";

	std::string fragmentUrl;
	AAMPStatusType status;

	/* InitializeMPD() immediately fetches each track's init segment before
	 * buffering any media fragments. Register this expectation before calling
	 * InitializeMPD() to prevent an "unexpected call" mock failure. The
	 * isInitSegment=true constraint (6th arg) verifies AAMP correctly flags
	 * this as an init-segment download. */
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));

	status = InitializeMPD(videoOnlyManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Index the MPD document
	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	EXPECT_NE(videoTrack, nullptr);

	MediaStreamContext *pVideoContext = static_cast<MediaStreamContext *>(videoTrack);
	EXPECT_NE(pVideoContext, nullptr);

	// Test GenerateFragmentURLList for video track
	// Set fragment descriptor for segment 5 (Number=5, Time=20000 which is 5th segment at 5000 duration each)
	pVideoContext->fragmentDescriptor.Number = 5;
	pVideoContext->fragmentDescriptor.Time = 20000;  // 5th segment (4*5000 offset)
	pVideoContext->fragmentDescriptor.TimeScale = 2500;
	pVideoContext->fragmentDescriptor.Bandwidth = 800000;

	URLBitrateMap uriList;
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, pVideoContext, false);

	// Should generate URL for the single representation at the specified Number/Time
	EXPECT_EQ(uriList.size(), 1);
	EXPECT_NE(uriList.find(800000), uriList.end());

	// Verify URL format contains correct segment number
	const auto& url = uriList[800000].url;
	EXPECT_TRUE(url.find("video_p0_5.m4s") != std::string::npos);

	// Test with initialization segment
	URLBitrateMap initUriList;
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(initUriList, pVideoContext, true);

	EXPECT_EQ(initUriList.size(), 1);
	EXPECT_NE(initUriList.find(800000), initUriList.end());
	const auto& initUrl = initUriList[800000].url;
	EXPECT_TRUE(initUrl.find("video_p0_init.mp4") != std::string::npos);
}

/**
 * @brief GenerateFragmentURLList tests.
 *
 * The test verifies the GenerateFragmentURLList method behavior for a fog TSB
 * scenario spanning two periods:
 * - Period p0 contains a custom AvailableBitrates node.
 * - Period p1 contains normal representations (ad playing from CDN), with no
 *   AvailableBitrates node.
 *
 * Expected behavior:
 * - For p0 init fragment generation, URLs are generated keyed by the
 *   AvailableBitrates bandwidths.
 * - For p1 init fragment generation, URLs are generated keyed by the
 *   representation bandwidths.
 */
TEST_F(FetcherLoopTests, GenerateFragmentURLListFogPlayingAdFromCDN)
{
	static const char *fogTwoPeriodManifest = R"(<?xml version="1.0" encoding="utf-8"?>
		<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="static">
			<Period id="p0" start="PT0S">
				<AdaptationSet id="0" contentType="video">
					<AvailableBitrates>
						<Representation bandwidth="400000" width="640" height="360" />
						<Representation bandwidth="1200000" width="1280" height="720" />
					</AvailableBitrates>
					<Representation id="fog_video" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="fog_p0_init.mp4" media="fog_p0_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="1" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
			</Period>
			<Period id="p1" start="PT10S">
				<AdaptationSet id="1" contentType="video">
					<Representation id="cdn_low" mimeType="video/mp4" codecs="avc1.640028" bandwidth="700000" width="640" height="360" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="cdn_p1_low_init.mp4" media="cdn_p1_low_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="1" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
					<Representation id="cdn_high" mimeType="video/mp4" codecs="avc1.640028" bandwidth="1400000" width="1280" height="720" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="cdn_p1_high_init.mp4" media="cdn_p1_high_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="1" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
			</Period>
		</MPD>
		)";

	AAMPStatusType status;

	/* Allow Init() to cache any init fragments. */
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));

	status = InitializeMPD(fogTwoPeriodManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	ASSERT_NE(videoTrack, nullptr);

	MediaStreamContext *pVideoContext = static_cast<MediaStreamContext *>(videoTrack);
	ASSERT_NE(pVideoContext, nullptr);

	pVideoContext->fragmentDescriptor.Number = 1;
	pVideoContext->fragmentDescriptor.Time = 0;
	pVideoContext->fragmentDescriptor.TimeScale = 2500;

	/* Enable fog TSB path. */
	mTestableStreamAbstractionAAMP_MPD->SetIsFogTSB(true);

	/* Period p0: AvailableBitrates present -> keyed by AvailableBitrates bandwidths. */
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriod()->GetId(), std::string("p0"));
	URLBitrateMap initUriListP0;
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(initUriListP0, pVideoContext, true);

	EXPECT_EQ(initUriListP0.size(), 2);
	EXPECT_NE(initUriListP0.find(400000), initUriListP0.end());
	EXPECT_NE(initUriListP0.find(1200000), initUriListP0.end());
	EXPECT_EQ(initUriListP0.find(800000), initUriListP0.end());
	EXPECT_TRUE(initUriListP0[400000].url.find("fog_p0_init.mp4") != std::string::npos);
	EXPECT_TRUE(initUriListP0[1200000].url.find("fog_p0_init.mp4") != std::string::npos);

	/* Period p1: no AvailableBitrates -> keyed by representation bandwidths. */
	mTestableStreamAbstractionAAMP_MPD->IncrementCurrentPeriodIdx();
	mTestableStreamAbstractionAAMP_MPD->SetCurrentPeriod(mTestableStreamAbstractionAAMP_MPD->GetMPD()->GetPeriods().at(1));
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriod()->GetId(), std::string("p1"));
	URLBitrateMap initUriListP1;
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(initUriListP1, pVideoContext, true);

	EXPECT_EQ(initUriListP1.size(), 2);
	EXPECT_NE(initUriListP1.find(700000), initUriListP1.end());
	EXPECT_NE(initUriListP1.find(1400000), initUriListP1.end());
	EXPECT_TRUE(initUriListP1[700000].url.find("cdn_p1_low_init.mp4") != std::string::npos);
	EXPECT_TRUE(initUriListP1[1400000].url.find("cdn_p1_high_init.mp4") != std::string::npos);
}

/**
 * @brief GenerateFragmentURLList tests.
 *
 * The tests verify the GenerateFragmentURLList method of StreamAbstractionAAMP_MPD for
 * intra-asset content with representations split in multiple adaptations. Tests that
 * given a specific Number/Time in the MediaStreamContext, the function generates URLs
 * for ALL representations in the current adaptation set at that same Number/Time.
 */
TEST_F(FetcherLoopTests, GenerateFragmentURLListIntraAssetMultipleAdaptations)
{
	static const char *multiAdaptationManifest = R"(<?xml version="1.0" encoding="utf-8"?>
		<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="static">
			<Period id="p0" start="PT0S">
				<AdaptationSet id="0" contentType="video" intraAssetType="main">
					<Representation id="video_main_low" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_main_low_init.mp4" media="video_main_low_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
					<Representation id="video_main_high" mimeType="video/mp4" codecs="avc1.640028" bandwidth="2000000" width="1280" height="720" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_main_high_init.mp4" media="video_main_high_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="1" contentType="video" intraAssetType="commentary">
					<Representation id="video_commentary" mimeType="video/mp4" codecs="avc1.640028" bandwidth="400000" width="320" height="240" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_commentary_init.mp4" media="video_commentary_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="2" contentType="video" intraAssetType="alternate">
					<Representation id="video_alternate_1" mimeType="video/mp4" codecs="avc1.640028" bandwidth="1200000" width="960" height="540" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_alt1_init.mp4" media="video_alt1_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
					<Representation id="video_alternate_2" mimeType="video/mp4" codecs="avc1.640028" bandwidth="1600000" width="1024" height="576" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_alt2_init.mp4" media="video_alt2_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="3" contentType="audio" lang="eng">
					<Representation id="audio_eng" mimeType="audio/mp4" codecs="ec-3" bandwidth="128000">
						<SegmentTemplate timescale="2500" initialization="audio_eng_init.mp4" media="audio_eng_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
			</Period>
		</MPD>
		)";

	std::string fragmentUrl;
	AAMPStatusType status;

	/* Initialize MPD. The video and audio initialization segments are cached. */
	//fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_main_low_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));

	fragmentUrl = std::string(TEST_BASE_URL) + std::string("audio_eng_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));

	status = InitializeMPD(multiAdaptationManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Index the MPD document
	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	EXPECT_NE(videoTrack, nullptr);

	MediaStreamContext *pVideoContext = static_cast<MediaStreamContext *>(videoTrack);
	EXPECT_NE(pVideoContext, nullptr);

	// Test GenerateFragmentURLList for video adaptation with multiple representations
	// Set fragment descriptor for segment 3 at time 10000
	pVideoContext->fragmentDescriptor.Number = 3;
	pVideoContext->fragmentDescriptor.Time = 10000;
	pVideoContext->fragmentDescriptor.TimeScale = 2500;
	pVideoContext->fragmentDescriptor.Bandwidth = 800000;  // Current bitrate

	// Test media segments - should generate URLs for BOTH representations in the adaptation set
	URLBitrateMap uriList;
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, pVideoContext, false);

	// Should generate URLs for all unique representations (5) in the adaptation set
	EXPECT_EQ(uriList.size(), 5);

	// Verify low bitrate representation
	EXPECT_NE(uriList.find(800000), uriList.end());
	const auto& lowUrl = uriList[800000].url;
	EXPECT_TRUE(lowUrl.find("video_main_low_3.m4s") != std::string::npos);

	// Verify high bitrate representation
	EXPECT_NE(uriList.find(2000000), uriList.end());
	const auto& highUrl = uriList[2000000].url;
	EXPECT_TRUE(highUrl.find("video_main_high_3.m4s") != std::string::npos);

	// Test initialization segments - should also generate for both representations
	URLBitrateMap initUriList;
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(initUriList, pVideoContext, true);

	// Should generate init URLs for all unique representations (5) in the adaptation set
	EXPECT_EQ(initUriList.size(), 5);

	// Verify init segments
	EXPECT_NE(initUriList.find(800000), initUriList.end());
	EXPECT_TRUE(initUriList[800000].url.find("video_main_low_init.mp4") != std::string::npos);

	EXPECT_NE(initUriList.find(2000000), initUriList.end());
	EXPECT_TRUE(initUriList[2000000].url.find("video_main_high_init.mp4") != std::string::npos);
}

/**
 * @brief GenerateFragmentURLList tests.
 *
 * The tests verify the GenerateFragmentURLList method behavior with edge cases
 * such as null context. Tests that the function handles null input gracefully and
 * generates proper URLs when given valid MediaStreamContext with Number/Time set.
 */
TEST_F(FetcherLoopTests, GenerateFragmentURLListEdgeCases)
{
	static const char *simpleManifest = R"(<?xml version="1.0" encoding="utf-8"?>
		<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="static">
			<Period id="p0" start="PT0S">
				<AdaptationSet id="0" contentType="video">
					<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_init.mp4" media="video_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="4" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
			</Period>
		</MPD>
		)";

	std::string fragmentUrl;
	AAMPStatusType status;

	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));

	status = InitializeMPD(simpleManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	EXPECT_NE(videoTrack, nullptr);
	MediaStreamContext *pVideoContext = static_cast<MediaStreamContext *>(videoTrack);

	URLBitrateMap uriList;

	// Test with null context - should handle gracefully
	uriList.clear();
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, nullptr, false);
	EXPECT_TRUE(uriList.empty());

	// Test with valid context and proper fragment descriptor
	pVideoContext->fragmentDescriptor.Number = 2;
	pVideoContext->fragmentDescriptor.Time = 5000;
	pVideoContext->fragmentDescriptor.TimeScale = 2500;
	pVideoContext->fragmentDescriptor.Bandwidth = 800000;

	uriList.clear();
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, pVideoContext, false);

	// Should generate URL for the representation
	EXPECT_FALSE(uriList.empty());
	EXPECT_NE(uriList.find(800000), uriList.end());
	EXPECT_TRUE(uriList[800000].url.find("video_2.m4s") != std::string::npos);

	// Test init segment
	uriList.clear();
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, pVideoContext, true);
	EXPECT_FALSE(uriList.empty());
	EXPECT_TRUE(uriList[800000].url.find("video_init.mp4") != std::string::npos);
}

/**
 * @brief GenerateFragmentURLList tests.
 *
 * The tests verify the GenerateFragmentURLList method with SegmentList format
 * instead of SegmentTemplate. Tests that given a fragment index in MediaStreamContext,
 * the function generates URLs for all representations at that same fragment index.
 */
TEST_F(FetcherLoopTests, GenerateFragmentURLListSegmentList)
{
	static const char *segmentListManifest = R"(<?xml version="1.0" encoding="utf-8"?>
		<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="static">
			<Period id="p0" start="PT0S">
				<AdaptationSet id="0" contentType="video">
					<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
						<SegmentList timescale="2500" duration="5000">
							<Initialization sourceURL="video_init.mp4"/>
							<SegmentURL media="video_seg1.m4s"/>
							<SegmentURL media="video_seg2.m4s"/>
							<SegmentURL media="video_seg3.m4s"/>
							<SegmentURL media="video_seg4.m4s"/>
							<SegmentURL media="video_seg5.m4s"/>
						</SegmentList>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="1" contentType="video" intraAssetType="alternate">
					<Representation id="1" mimeType="video/mp4" codecs="avc1.640028" bandwidth="1200000" width="960" height="540" frameRate="25">
						<SegmentList timescale="2500" duration="5000">
							<Initialization sourceURL="video_alt_init.mp4"/>
							<SegmentURL media="video_alt_seg1.m4s"/>
							<SegmentURL media="video_alt_seg2.m4s"/>
							<SegmentURL media="video_alt_seg3.m4s"/>
							<SegmentURL media="video_alt_seg4.m4s"/>
							<SegmentURL media="video_alt_seg5.m4s"/>
						</SegmentList>
					</Representation>
				</AdaptationSet>
			</Period>
		</MPD>
		)";

	std::string fragmentUrl;
	AAMPStatusType status;

	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));

	status = InitializeMPD(segmentListManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	EXPECT_NE(videoTrack, nullptr);
	MediaStreamContext *pVideoContext = static_cast<MediaStreamContext *>(videoTrack);

	URLBitrateMap uriList;

	// Set fragment index to 2 (3rd segment - 0-indexed)
	pVideoContext->fragmentIndex = 2;
	pVideoContext->fragmentDescriptor.Bandwidth = 800000;

	// Test media segment from SegmentList - should generate URLs for all representations
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, pVideoContext, false);

	// Should generate URLs for both representations (main and alternate) at the same fragment index
	EXPECT_EQ(uriList.size(), 2);

	// Verify main representation (800kbps)
	EXPECT_NE(uriList.find(800000), uriList.end());
	const auto& mainUrl = uriList[800000].url;
	EXPECT_TRUE(mainUrl.find("video_seg3.m4s") != std::string::npos);

	// Verify alternate representation (1200kbps)
	EXPECT_NE(uriList.find(1200000), uriList.end());
	const auto& altUrl = uriList[1200000].url;
	EXPECT_TRUE(altUrl.find("video_alt_seg3.m4s") != std::string::npos);

	// Test initialization segments
	uriList.clear();
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, pVideoContext, true);

	EXPECT_EQ(uriList.size(), 2);

	// Verify init URLs for both representations
	EXPECT_NE(uriList.find(800000), uriList.end());
	EXPECT_TRUE(uriList[800000].url.find("video_init.mp4") != std::string::npos);

	EXPECT_NE(uriList.find(1200000), uriList.end());
	EXPECT_TRUE(uriList[1200000].url.find("video_alt_init.mp4") != std::string::npos);

	// Test with different fragment index
	pVideoContext->fragmentIndex = 0;
	uriList.clear();
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, pVideoContext, false);

	EXPECT_EQ(uriList.size(), 2);
	EXPECT_TRUE(uriList[800000].url.find("video_seg1.m4s") != std::string::npos);
	EXPECT_TRUE(uriList[1200000].url.find("video_alt_seg1.m4s") != std::string::npos);
}

/**
 * @brief GenerateFragmentURLList tests with blacklisted adaptations.
 *
 * The tests verify that GenerateFragmentURLList correctly filters out blacklisted
 * adaptation sets and only generates URLs for non-blacklisted adaptations.
 */
TEST_F(FetcherLoopTests, GenerateFragmentURLListWithBlacklistedAdaptations)
{
	static const char *multiAdaptationManifest = R"(<?xml version="1.0" encoding="utf-8"?>
		<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="static">
			<Period id="p0" start="PT0S">
				<AdaptationSet id="0" contentType="video">
					<Representation id="video_low" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_low_init.mp4" media="video_low_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
					<Representation id="video_high" mimeType="video/mp4" codecs="avc1.640028" bandwidth="2000000" width="1280" height="720" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_high_init.mp4" media="video_high_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="1" contentType="video" intraAssetType="alternate">
					<Representation id="video_alt1" mimeType="video/mp4" codecs="avc1.640028" bandwidth="1200000" width="960" height="540" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_alt1_init.mp4" media="video_alt1_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
					<Representation id="video_alt2" mimeType="video/mp4" codecs="avc1.640028" bandwidth="1600000" width="1024" height="576" frameRate="25">
						<SegmentTemplate timescale="2500" initialization="video_alt2_init.mp4" media="video_alt2_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="2" contentType="video" intraAssetType="alternate2">
					<Representation id="video_alt3" mimeType="video/mp4" codecs="avc1.640028" bandwidth="3000000" width="1920" height="1080" frameRate="30">
						<SegmentTemplate timescale="2500" initialization="video_alt3_init.mp4" media="video_alt3_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="3" contentType="audio" lang="eng">
					<Representation id="audio_eng" mimeType="audio/mp4" codecs="ec-3" bandwidth="128000">
						<SegmentTemplate timescale="2500" initialization="audio_eng_init.mp4" media="audio_eng_$Number$.m4s" startNumber="1">
							<SegmentTimeline>
								<S t="0" d="5000" r="14" />
							</SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
			</Period>
		</MPD>
		)";

	std::string fragmentUrl;
	AAMPStatusType status;

	// Setup blacklist: Adaptation set 1 is blacklisted
	StreamBlacklistProfileInfo blInfo;
	blInfo.mPeriodId = "p0";
	blInfo.mAdaptationSetIdx = 1; // Blacklist adaptation set 1
	blInfo.mReason = PROFILE_BLACKLIST_DRM_FAILURE;
	mPrivateInstanceAAMP->AddToBlacklistedProfiles(blInfo);

	/* Initialize MPD */
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));

	fragmentUrl = std::string(TEST_BASE_URL) + std::string("audio_eng_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));

	status = InitializeMPD(multiAdaptationManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Index the MPD document
	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	EXPECT_NE(videoTrack, nullptr);

	MediaStreamContext *pVideoContext = static_cast<MediaStreamContext *>(videoTrack);
	EXPECT_NE(pVideoContext, nullptr);

	// Set fragment descriptor
	pVideoContext->fragmentDescriptor.Number = 5;
	pVideoContext->fragmentDescriptor.Time = 20000;
	pVideoContext->fragmentDescriptor.TimeScale = 2500;
	pVideoContext->fragmentDescriptor.Bandwidth = 800000;

	// Test GenerateFragmentURLList - should only include non-blacklisted adaptations
	URLBitrateMap uriList;
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, pVideoContext, false);

	// Should generate URLs for 4 representations (2 from adaptation 0 + 1 from adaptation 2)
	// Adaptation 1 is blacklisted, so its 2 representations should be excluded
	EXPECT_EQ(uriList.size(), 3);

	// Verify adaptation 0 representations are included
	EXPECT_NE(uriList.find(800000), uriList.end());
	EXPECT_TRUE(uriList[800000].url.find("video_low_5.m4s") != std::string::npos);

	EXPECT_NE(uriList.find(2000000), uriList.end());
	EXPECT_TRUE(uriList[2000000].url.find("video_high_5.m4s") != std::string::npos);

	// Verify adaptation 1 representations are NOT included (blacklisted)
	EXPECT_EQ(uriList.find(1200000), uriList.end());
	EXPECT_EQ(uriList.find(1600000), uriList.end());

	// Verify adaptation 2 representation is included
	EXPECT_NE(uriList.find(3000000), uriList.end());
	EXPECT_TRUE(uriList[3000000].url.find("video_alt3_5.m4s") != std::string::npos);

	// Test with init segments
	URLBitrateMap initUriList;
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(initUriList, pVideoContext, true);

	EXPECT_EQ(initUriList.size(), 3);
	EXPECT_NE(initUriList.find(800000), initUriList.end());
	EXPECT_NE(initUriList.find(2000000), initUriList.end());
	EXPECT_NE(initUriList.find(3000000), initUriList.end());

	// Blacklisted adaptations should not be in init list
	EXPECT_EQ(initUriList.find(1200000), initUriList.end());
	EXPECT_EQ(initUriList.find(1600000), initUriList.end());
}

/**
 * @brief GenerateFragmentURLList tests with multiple blacklisted adaptations.
 *
 * Verifies that when multiple adaptation sets are blacklisted, only
 * non-blacklisted adaptations generate URLs.
 */
TEST_F(FetcherLoopTests, GenerateFragmentURLListWithMultipleBlacklistedAdaptations)
{
	static const char *manifest = R"(<?xml version="1.0" encoding="utf-8"?>
		<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" type="static">
			<Period id="p0" start="PT0S">
				<AdaptationSet id="0" contentType="video">
					<Representation id="v0" bandwidth="500000">
						<SegmentTemplate timescale="1000" initialization="v0_init.mp4" media="v0_$Number$.m4s" startNumber="1">
							<SegmentTimeline><S t="0" d="2000" r="9" /></SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="1" contentType="video">
					<Representation id="v1" bandwidth="1000000">
						<SegmentTemplate timescale="1000" initialization="v1_init.mp4" media="v1_$Number$.m4s" startNumber="1">
							<SegmentTimeline><S t="0" d="2000" r="9" /></SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="2" contentType="video">
					<Representation id="v2" bandwidth="1500000">
						<SegmentTemplate timescale="1000" initialization="v2_init.mp4" media="v2_$Number$.m4s" startNumber="1">
							<SegmentTimeline><S t="0" d="2000" r="9" /></SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
				<AdaptationSet id="3" contentType="audio">
					<Representation id="a0" bandwidth="128000">
						<SegmentTemplate timescale="1000" initialization="a0_init.mp4" media="a0_$Number$.m4s" startNumber="1">
							<SegmentTimeline><S t="0" d="2000" r="9" /></SegmentTimeline>
						</SegmentTemplate>
					</Representation>
				</AdaptationSet>
			</Period>
		</MPD>
		)";

	// Blacklist adaptation sets 0 and 2
	StreamBlacklistProfileInfo blInfo1;
	blInfo1.mPeriodId = "p0";
	blInfo1.mAdaptationSetIdx = 0;
	blInfo1.mReason = PROFILE_BLACKLIST_DRM_FAILURE;
	mPrivateInstanceAAMP->AddToBlacklistedProfiles(blInfo1);

	StreamBlacklistProfileInfo blInfo2;
	blInfo2.mPeriodId = "p0";
	blInfo2.mAdaptationSetIdx = 2;
	blInfo2.mReason = PROFILE_BLACKLIST_DRM_FAILURE;
	mPrivateInstanceAAMP->AddToBlacklistedProfiles(blInfo2);

	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.Times(::testing::AtLeast(1))
		.WillRepeatedly(Return(true));

	AAMPStatusType status = InitializeMPD(manifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	ASSERT_NE(videoTrack, nullptr);

	MediaStreamContext *pVideoContext = static_cast<MediaStreamContext *>(videoTrack);
	pVideoContext->fragmentDescriptor.Number = 3;
	pVideoContext->fragmentDescriptor.Time = 4000;
	pVideoContext->fragmentDescriptor.TimeScale = 1000;
	pVideoContext->fragmentDescriptor.Bandwidth = 1000000;

	URLBitrateMap uriList;
	mTestableStreamAbstractionAAMP_MPD->GenerateFragmentURLList(uriList, pVideoContext, false);

	// Only adaptation 1 should be included (adaptations 0 and 2 are blacklisted)
	EXPECT_EQ(uriList.size(), 1);
	EXPECT_NE(uriList.find(1000000), uriList.end());
	EXPECT_TRUE(uriList[1000000].url.find("v1_3.m4s") != std::string::npos);

	// Blacklisted adaptations should not appear
	EXPECT_EQ(uriList.find(500000), uriList.end());
	EXPECT_EQ(uriList.find(1500000), uriList.end());
}

TEST_F(FetcherLoopTests, SkipFetchAudioTests)
{
	static const char *manifest =
R"(<?xml version="1.0" encoding="UTF-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" xmlns:scte35="urn:scte:scte35:2014:xml+bin" xmlns:scte214="scte214" xmlns:cenc="urn:mpeg:cenc:2013" xmlns:mspr="mspr" type="dynamic" id="0000000000000018163" profiles="urn:mpeg:dash:profile:isoff-live:2011" minBufferTime="PT2.000S" maxSegmentDuration="PT0H0M1.92S" minimumUpdatePeriod="PT0H0M1.920S" availabilityStartTime="1977-05-25T18:00:00.000Z" timeShiftBufferDepth="PT0H0M30.000S" publishTime="2024-11-08T12:53:09.725Z">
	<Period id="901591170" start="PT416006H37M27.854S">
		<AdaptationSet id="2" contentType="video" mimeType="video/mp4" segmentAlignment="true" startWithSAP="1">
			<EssentialProperty schemeIdUri="urn:mpeg:mpegB:cicp:ColourPrimaries" value="1"/>
			<EssentialProperty schemeIdUri="urn:mpeg:mpegB:cicp:MatrixCoefficients" value="1"/>
			<EssentialProperty schemeIdUri="urn:mpeg:mpegB:cicp:TransferCharacteristics" value="1"/>
			<Role schemeIdUri="urn:mpeg:dash:role:2011" value="main"/>
			<SegmentTemplate initialization="SKYNEHD_HD_SUD_SKYUKD_4050_18_0000000000000018163/track-video-repid-$RepresentationID$-tc--enc--header.mp4" media="SKYNEHD_HD_SUD_SKYUKD_4050_18_0000000000000018163/track-video-repid-$RepresentationID$-tc--enc--frag-$Number$.mp4" timescale="90000" startNumber="901599260" presentationTimeOffset="20213">
				<SegmentTimeline>
					<S t="1377581813" d="172800" r="14"/>
				</SegmentTimeline>
			</SegmentTemplate>
			<Representation id="root_video4" bandwidth="562800" codecs="hvc1.1.6.L63.90" width="640" height="360" frameRate="25000/1000"/>
			<Representation id="root_video3" bandwidth="1328400" codecs="hvc1.1.6.L93.90" width="960" height="540" frameRate="50000/1000"/>
			<Representation id="root_video2" bandwidth="1996000" codecs="hvc1.1.6.L93.90" width="960" height="540" frameRate="50000/1000"/>
			<Representation id="root_video1" bandwidth="4461200" codecs="hvc1.1.6.L120.90" width="1280" height="720" frameRate="50000/1000"/>
			<Representation id="root_video0" bandwidth="6052400" codecs="hvc1.1.6.L123.90" width="1920" height="1080" frameRate="50000/1000"/>
		</AdaptationSet>
		<AdaptationSet id="3" contentType="audio" mimeType="audio/mp4" lang="en">
			<AudioChannelConfiguration schemeIdUri="tag:dolby.com,2014:dash:audio_channel_configuration:2011" value="a000"/>
			<Role schemeIdUri="urn:mpeg:dash:role:2011" value="main"/>
			<SegmentTemplate initialization="SKYNEHD_HD_SUD_SKYUKD_4050_18_0000000000000018163-eac3/track-audio-repid-$RepresentationID$-tc--enc--header.mp4" media="SKYNEHD_HD_SUD_SKYUKD_4050_18_0000000000000018163-eac3/track-audio-repid-$RepresentationID$-tc--enc--frag-$Number$.mp4" timescale="90000" startNumber="901599260" presentationTimeOffset="20213">
				<SegmentTimeline>
					<S t="1377583936" d="172800" r="14"/>
				</SegmentTimeline>
			</SegmentTemplate>
			<Representation id="root_audio110" bandwidth="215200" codecs="ec-3" audioSamplingRate="48000"/>
		</AdaptationSet>
	</Period>
	<SupplementalProperty schemeIdUri="urn:scte:dash:powered-by" value="example-mod_super8-4.4.0-1"/>
</MPD>
)";
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
				.WillRepeatedly(Return(true));

	AAMPStatusType status = InitializeMPD(manifest, eTUNETYPE_NEW_NORMAL, 10.0);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	MediaTrack *track = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_AUDIO);
	EXPECT_NE(track, nullptr);
	MediaStreamContext *pMediaStreamContext = static_cast<MediaStreamContext *>(track);
	mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(true);
	mTestableStreamAbstractionAAMP_MPD->PushNextFragment(pMediaStreamContext,eCURLINSTANCE_AUDIO);
	pMediaStreamContext->freshManifest=true;
	//when skipfetch sets to true, fetchfragment will be avoided
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, eCURLINSTANCE_AUDIO, _,_, _, false, _, _, _))
				.Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetPositionMilliseconds()).WillRepeatedly(Return(0.0));

	mTestableStreamAbstractionAAMP_MPD->SwitchAudioTrack();


}

/**
 * @brief FetcherLoop tests.
 *
 * Verifies that when playing ad content at the live edge, AdvanceTrack is skipped
 * if the fragment time exceeds the live edge.
 */
TEST_F(FetcherLoopTests, FetcherLoopSkipsAdvanceTrackWhenExceedsLiveEdge)
{
	std::string videoInitFragmentUrl;
	AAMPStatusType status;

	videoInitFragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(videoInitFragmentUrl, _, _, _, _, true, _, _, _))
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, false, _, _, _))
		.Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection())
		.WillRepeatedly(Return(false));

	status = InitializeMPD(mLiveManifest, eTUNETYPE_SEEK, 0.0);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Override: this test exercises the live-edge suppression path, so IsLiveStream() must return true.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLiveStream())
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));

	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();

	auto *cdaiObj = mTestableStreamAbstractionAAMP_MPD->GetCDAIObject();
	ASSERT_NE(cdaiObj, nullptr);
	cdaiObj->mAdState = AdState::IN_ADBREAK_AD_PLAYING;

	mPrivateInstanceAAMP->mAbsoluteEndPosition = 10.0;
	MediaTrack *track = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	ASSERT_NE(track, nullptr);
	auto *pMediaStreamContext = static_cast<MediaStreamContext *>(track);
	pMediaStreamContext->fragmentTime = 11.0;

	int downloadsCounter = 0;
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([&downloadsCounter]()
			{
				return (++downloadsCounter < 3);
			});

	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();
}

/**
 * @brief Fixture for rewinding through an ad whose break started in an earlier period.
 *
 * mVodManifest is tuned at 40 s, so p1 (start 30 s) is the current period. The ad is
 * set up as the first ad of break "p0" starting 10 s before p1 (a split period), or of
 * break "p1" when the base period is the period of the ad break. In the "p1" case the
 * break start 10 s before mPeriodStartTime models a rewind that crossed back from the
 * split part of the ad into the period of the break: the ad period does not change, so
 * mPeriodStartTime still holds the start of the later period.
 */
class AdRewindEosTests : public FetcherLoopTests
{
protected:
	MediaStreamContext *mCtx{nullptr};
	double mPeriodStart{0};

	void SetUpAd(const std::string &breakId, bool breakStartKnown = true)
	{
		EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _))
			.WillRepeatedly(Return(true));
		ASSERT_EQ(InitializeMPD(mVodManifest, eTUNETYPE_SEEK, 40.0), eAAMPSTATUS_OK);
		mCtx = static_cast<MediaStreamContext *>(mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
		ASSERT_NE(mCtx, nullptr);
		mPeriodStart = mCtx->periodStartOffset;

		auto *cdai = mTestableStreamAbstractionAAMP_MPD->GetCDAIObject();
		ASSERT_NE(cdai, nullptr);
		auto ads = std::make_shared<std::vector<AdNode>>(1);
		ads->at(0).duration = 15000;
		AdBreakObject adBreak;
		adBreak.mAbsoluteAdBreakStartTime = breakStartKnown ? (mPeriodStart - 10.0) : 0.0;
		cdai->mAdBreaks[breakId] = adBreak;
		cdai->mCurPlayingBreakId = breakId;
		cdai->mCurAds = ads;
		cdai->mCurAdIdx = 0;
		cdai->mAdState = AdState::IN_ADBREAK_AD_PLAYING;
		mTestableStreamAbstractionAAMP_MPD->SetBasePeriodId("p1");
		mTestableStreamAbstractionAAMP_MPD->SetPlayRate(-2.0);
		mCtx->eos = false;
	}
};

/**
 * @brief Rewinding the part of a split-period ad that lies before the current period
 *        start must continue: the ad ends at its own start, not at the period start.
 */
TEST_F(AdRewindEosTests, SplitPeriodAd_BeforePeriodStart_NotEos)
{
	SetUpAd("p0");
	mCtx->fragmentTime = mPeriodStart - 5.0;
	PushNextFragment(eTRACK_VIDEO);
	EXPECT_FALSE(mCtx->eos);
}

/**
 * @brief Rewinding a split-period ad ends once it reaches the start of the ad.
 */
TEST_F(AdRewindEosTests, SplitPeriodAd_AtAdStart_Eos)
{
	SetUpAd("p0");
	mCtx->fragmentTime = mPeriodStart - 10.0;
	PushNextFragment(eTRACK_VIDEO);
	EXPECT_TRUE(mCtx->eos);
}

/**
 * @brief After the rewind crosses back into the period of the ad break, the ad must
 *        continue past the stale period start down to the start of the break.
 */
TEST_F(AdRewindEosTests, AdInBreakPeriod_BeforeStalePeriodStart_NotEos)
{
	SetUpAd("p1");
	mCtx->fragmentTime = mPeriodStart - 2.0;
	PushNextFragment(eTRACK_VIDEO);
	EXPECT_FALSE(mCtx->eos);
}

/**
 * @brief An ad in the period of its ad break ends at the start of the break.
 */
TEST_F(AdRewindEosTests, AdInBreakPeriod_AtBreakStart_Eos)
{
	SetUpAd("p1");
	mCtx->fragmentTime = mPeriodStart - 10.0;
	PushNextFragment(eTRACK_VIDEO);
	EXPECT_TRUE(mCtx->eos);
}

/**
 * @brief When the start of the ad break is not known, the ad ends at the period start.
 */
TEST_F(AdRewindEosTests, AdBreakStartUnknown_AtPeriodStart_Eos)
{
	SetUpAd("p1", false);
	mCtx->fragmentTime = mPeriodStart;
	PushNextFragment(eTRACK_VIDEO);
	EXPECT_TRUE(mCtx->eos);
}

/**
 * @brief BasicFetcherLoop tests.
 *
 * The tests verify the basic fetcher loop functionality for a Live multi-period MPD.
 */
TEST_F(FetcherLoopTests, BasicFetcherLoopLiveWithParallelDownload)
{
	std::string videoFragmentUrl;
	std::string audioFragmentUrl;
	AAMPStatusType status;
	static const char *multiTrackManifest = R"(<?xml version="1.0" encoding="utf-8"?>
				<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="dynamic">
						<Period id="p0" start="PT0S">
							<AdaptationSet id="0" contentType="video">
								<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
									<SegmentTemplate timescale="2500" initialization="video_p0_init.mp4" media="video_p0_$Number$.m4s" startNumber="1">
										<SegmentTimeline>
											<S t="0" d="5000" r="14" />
										</SegmentTimeline>
									</SegmentTemplate>
								</Representation>
							</AdaptationSet>
							<AdaptationSet id="1" contentType="audio" lang="eng">
								<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
									<SegmentTemplate timescale="2500" initialization="audio_p0_init.mp4" media="audio_p0_$Number$.m4s" startNumber="1">
										<SegmentTimeline>
											<S t="0" d="5000" r="14" />
										</SegmentTimeline>
									</SegmentTemplate>
								</Representation>
							</AdaptationSet>
						</Period>
						<Period id="p1" start="PT30S">
							<AdaptationSet id="0" contentType="video">
								<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
									<SegmentTemplate timescale="2500" initialization="video_p1_init.mp4" media="video_p1_$Number$.m4s" startNumber="16">
										<SegmentTimeline>
											<S t="0" d="5000" r="14" />
										</SegmentTimeline>
									</SegmentTemplate>
								</Representation>
							</AdaptationSet>
							<AdaptationSet id="1" contentType="audio" lang="eng">
								<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
									<SegmentTemplate timescale="2500" initialization="audio_p1_init.mp4" media="audio_p1_$Number$.m4s" startNumber="16">
										<SegmentTimeline>
											<S t="0" d="5000" r="14" />
										</SegmentTimeline>
									</SegmentTemplate>
								</Representation>
							</AdaptationSet>
						</Period>
				</MPD>
				)";

	/* InitializeMPD() immediately fetches each track's init segment before
	 * buffering any media fragments. Register these expectations before calling
	 * InitializeMPD() to prevent "unexpected call" mock failures. The
	 * isInitSegment=true constraint (6th arg) verifies AAMP correctly flags
	 * each as an init-segment download. */
	videoFragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	audioFragmentUrl = std::string(TEST_BASE_URL) + std::string("audio_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(videoFragmentUrl, _, _, _, _, true, _, _, _)).Times(::testing::AtLeast(1)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(audioFragmentUrl, _, _, _, _, true, _, _, _)).Times(::testing::AtLeast(1)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));

	status = InitializeMPD(multiTrackManifest, eTUNETYPE_SEEK, 24.0);

	/* Invoke Worker threads */
	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();

	EXPECT_EQ(status, eAAMPSTATUS_OK);

	/* Push the first video segment to present.
	 * The segment starts at time 40.0s and has a duration of 2.0s.
	 */
	// Add the new EXPECT_CALL for DownloadsAreEnabled
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([]()
						{
							static int counter = 0;
							return (++counter < 20); });
	videoFragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p1_init.mp4");
	audioFragmentUrl = std::string(TEST_BASE_URL) + std::string("audio_p1_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(videoFragmentUrl, _, _, _, _, true, _, _, _)).Times(::testing::AtLeast(1)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(audioFragmentUrl, _, _, _, _, true, _, _, _)).Times(::testing::AtLeast(1)).WillRepeatedly(Return(true));
	// Expect the segments to be downloaded from track
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, false, _, _, _)).WillRepeatedly(Return(true));

	/* Invoke the fetcher loop. */
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 1);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx(), 1);
}

/**
 * @brief SelectSourceOrAdPeriod tests.
 *
 * The tests verify the SelectSourceOrAdPeriod method of StreamAbstractionAAMP_MPD in forward period
 * change scenarios with the next period and the next one being tiny periods which will be all skipped.
 */
TEST_F(FetcherLoopTests, SelectSourceOrAdPeriodTests4)
{
	std::string videoInitFragmentUrl;
	std::string audioInitFragmentUrl;
	AAMPStatusType status;
	static const char *mManifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="dynamic">
	<Period id="p0" start="PT0S">
		<AdaptationSet id="0" contentType="video">
			<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="video_p0_init.mp4" media="video_p0_$Number$.m4s" startNumber="1" presentationTimeOffset="0">
					<SegmentTimeline>
						<S t="0" d="5000" r="14" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="1" contentType="audio" lang="eng">
			<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="audio_p0_init.mp4" media="audio_p0_$Number$.m4s" startNumber="1" presentationTimeOffset="0">
					<SegmentTimeline>
						<S t="0" d="5000" r="14" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
	<Period id="p1" start="PT30S">
		<AdaptationSet id="0" contentType="video">
			<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="video_p1_init.mp4" media="video_p1_$Number$.m4s" startNumber="16" presentationTimeOffset="75000">
					<SegmentTimeline>
						<S t="75000" d="625"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="1" contentType="audio" lang="eng">
			<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="audio_p1_init.mp4" media="audio_p1_$Number$.m4s" startNumber="16" presentationTimeOffset="75000">
					<SegmentTimeline>
						<S t="75000" d="625"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
	<Period id="p2" start="PT30.250S">
		<AdaptationSet id="0" contentType="video">
			<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="video_p1_init.mp4" media="video_p1_$Number$.m4s" startNumber="16" presentationTimeOffset="75625">
					<SegmentTimeline>
						<S t="75625" d="625"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="1" contentType="audio" lang="eng">
			<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="audio_p1_init.mp4" media="audio_p1_$Number$.m4s" startNumber="16" presentationTimeOffset="75625">
					<SegmentTimeline>
						<S t="75625" d="625"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
	<Period id="p3" start="PT30.500S">
		<AdaptationSet id="0" contentType="video">
			<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="video_p1_init.mp4" media="video_p1_$Number$.m4s" startNumber="16" presentationTimeOffset="76250">
					<SegmentTimeline>
						<S t="76250" d="5000" r="14" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="1" contentType="audio" lang="eng">
			<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="audio_p1_init.mp4" media="audio_p1_$Number$.m4s" startNumber="16" presentationTimeOffset="76250">
					<SegmentTimeline>
						<S t="76250" d="5000" r="14" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
</MPD>
)";
	bool ret = false;
	/* Initialize MPD. The video/audio initialization segment is cached. */
	videoInitFragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	audioInitFragmentUrl = std::string(TEST_BASE_URL) + std::string("audio_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(videoInitFragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(audioInitFragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));
	// Seek to Period 1
	status = InitializeMPD(mManifest, eTUNETYPE_SEEK, 24.0);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Index the first period
	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false); (void)status;
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 0);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx(), 0);

	// Index the next period
	mTestableStreamAbstractionAAMP_MPD->IncrementIteratorPeriodIdx();
	bool periodChanged = false;
	bool adStateChanged = false;
	bool waitForAdBreakCatchup = false;
	bool requireStreamSelection = false;
	bool mpdChanged = false;
	std::string currentPeriodId = "p0";

	/*
	 * Test the scenario where period change happens
	 * The period is changed and requireStreamSelection is set to true
	 */
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeSelectSourceOrAdPeriod(periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup, requireStreamSelection, currentPeriodId);
	EXPECT_EQ(ret, true);
	EXPECT_EQ(requireStreamSelection, true);
	EXPECT_EQ(periodChanged, true);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx());
	EXPECT_EQ(currentPeriodId, "p3");
}

/**
 * @brief SelectSourceOrAdPeriod tests.
 *
 * The test verifies the scenario where the player transitions from an ad break (waiting to catch up)
 * to the next ad before the placement of that landing ad, validating state transitions and source selection logic.
 */
TEST_F(FetcherLoopTests, SelectSourceOrAdPeriodTests5)
{
	static const char *adManifest =
		R"(<?xml version="1.0" encoding="UTF-8"?>
<!-- A simple DASH manifest with a single ad period -->
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" profiles="urn:mpeg:dash:profile:isoff-on-demand:2011" minBufferTime="PT1.5S" mediaPresentationDuration="PT0M30S">
	<Period id="ad1" start="PT0H0M0.000S">
		<AdaptationSet id="0" contentType="video" mimeType="video/mp4" segmentAlignment="true" startWithSAP="1">
			<SegmentTemplate timescale="48000" initialization="video_init.mp4" media="video_$Number$.mp4" startNumber="1">
				<SegmentTimeline>
					<S t="0" d="96000" r="14"/>
				</SegmentTimeline>
			</SegmentTemplate>
			<Representation id="0" bandwidth="3000000" codecs="avc1.4d401f" width="1280" height="720" frameRate="30"/>
		</AdaptationSet>
		<AdaptationSet id="1" contentType="audio" lang="eng">
			<Representation id="1" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25"/>
			<SegmentTemplate timescale="48000" initialization="audio_init.mp4" media="audio_$Number$.m4s" startNumber="1">
				<SegmentTimeline>
					<S t="0" d="96000" r="14"/>
				</SegmentTimeline>
			</SegmentTemplate>
		</AdaptationSet>
	</Period>
</MPD>
)";

	std::string fragmentUrl;
	AAMPStatusType status;
	bool ret = false;

	// Expect initialization fragment to be cached
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.Times(1)
		.WillOnce(Return(true));

	// Initialize with live manifest and check status
	status = InitializeMPD(mLiveManifest, eTUNETYPE_SEEK, 0);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Initial indexing of MPD document
	status = mTestableStreamAbstractionAAMP_MPD->InvokeIndexNewMPDDocument(false);
	(void)status;
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 0);

	// Set the iterator to the current period
	mTestableStreamAbstractionAAMP_MPD->SetIteratorPeriodIdx(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx());

	// Prepare CDAI object to simulate the end of an ad break
	auto cdaiObj = mTestableStreamAbstractionAAMP_MPD->GetCDAIObject();
	cdaiObj->mAdState = AdState::IN_ADBREAK_WAIT2CATCHUP; // simulate waiting for base content after ad

	std::string periodId = "p0"; // ad period ID
	std::string endPeriodId = "p1"; // next period after the ad

	// Load ad manifest into a mock MPD object
	InitializeAdMPDObject(adManifest);

	// Set up ad breaks and ad metadata
	cdaiObj->mPeriodMap = {
		{periodId, Period2AdData()},
		{endPeriodId, Period2AdData()}};

	cdaiObj->mAdBreaks = {
		{periodId, AdBreakObject(30000, std::make_shared<std::vector<AdNode>>(), endPeriodId, 0, 30000)},
		{endPeriodId, AdBreakObject(30000, std::make_shared<std::vector<AdNode>>(), "", 0, 30000)}};

	// First ad is already placed and resolved; second is pending
	cdaiObj->mAdBreaks[periodId].ads->emplace_back(false, true, true, "adId1", "url", 30000, periodId, 0, nullptr);
	cdaiObj->mAdBreaks[endPeriodId].ads->emplace_back(false, false, false, "adId2", "url", 30000, endPeriodId, 0, mAdMPD);

	cdaiObj->mCurAdIdx = 0;
	cdaiObj->mCurAds = cdaiObj->mAdBreaks[periodId].ads;
	cdaiObj->mCurPlayingBreakId = periodId;
	cdaiObj->mAdBreaks[periodId].mAdBreakPlaced = true;

	// Move to next period for evaluation
	mTestableStreamAbstractionAAMP_MPD->IncrementIteratorPeriodIdx();

	// Track changes post invocation
	bool periodChanged = false;
	bool adStateChanged = false;
	bool waitForAdBreakCatchup = false;
	bool requireStreamSelection = false;
	bool mpdChanged = false;
	std::string currentPeriodId = "p0";

	// Set expectations for various AAMP and CDAI method calls
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBSessionManager()).WillRepeatedly(Return(nullptr));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendAdPlacementEvent(_, _, _, _, _, _, _, _)).Times(1);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendAdReservationEvent(_, _, _, _, _, _)).Times(2);

	EXPECT_CALL(*g_MockPrivateCDAIObjectMPD, CheckForAdStart(_, _, _, _, _, _))
		.Times(AnyNumber())
		.WillOnce(Invoke([](const float &rate, bool init, const std::string &periodId, double offSet, std::string &breakId, double &adOffset)
		{
			breakId = "p1";
			return -1; // no ad triggered on first check
		}))
		.WillOnce(Invoke([](const float &rate, bool init, const std::string &periodId, double offSet, std::string &breakId, double &adOffset)
		{
			breakId = "p1";
			return 0; // ad triggered on second check
		}));

	EXPECT_CALL(*g_MockPrivateCDAIObjectMPD, isAdBreakObjectExist(_)).WillRepeatedly(Return(true));

	EXPECT_CALL(*g_MockPrivateCDAIObjectMPD, WaitForNextAdResolved(_)).Times(1).WillRepeatedly(Invoke([cdaiObj, endPeriodId](int timeout)
		{
			// Simulate resolution of next ad
			cdaiObj->mAdBreaks[endPeriodId].ads->at(0).placed = true;
			cdaiObj->mAdBreaks[endPeriodId].ads->at(0).resolved = true;
			cdaiObj->mAdBreaks[endPeriodId].invalid = false;
			return true;
		}));
	/*
	 * Now test the scenario where the player transitions from an ad break (waiting to catch up)
	 * to the next ad, validating state transitions and source selection logic
	 */
	ret = mTestableStreamAbstractionAAMP_MPD->InvokeSelectSourceOrAdPeriod(
		periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup,
		requireStreamSelection, currentPeriodId);

	EXPECT_TRUE(ret);
	EXPECT_EQ(cdaiObj->mAdState, AdState::IN_ADBREAK_AD_PLAYING); // Validate expected state transition
}
// Structure to hold test parameters
struct TestParams
{
	const char *manifest;
	double seekPos;
	bool mockIDXDownload;
	const char *videoInitFragment;
	const char *audioInitFragment;
	const char *videoFragmentP1;
	const char *audioFragmentP1;
	const char *endVideoFragmentP1;
};

// Test cases
TestParams testCases[] = {
	{
		R"(<?xml version="1.0" encoding="utf-8"?>
			<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="dynamic">
				<Period id="p0" start="PT0S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<SegmentTemplate timescale="2500" initialization="video_p0_init.mp4" media="video_p0_$Number$.m4s" startNumber="1">
								<SegmentTimeline>
									<S t="0" d="5000" r="14" />
								</SegmentTimeline>
							</SegmentTemplate>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<SegmentTemplate timescale="2500" initialization="audio_p0_init.mp4" media="audio_p0_$Number$.m4s" startNumber="1">
								<SegmentTimeline>
									<S t="0" d="5000" r="14" />
								</SegmentTimeline>
							</SegmentTemplate>
						</Representation>
					</AdaptationSet>
				</Period>
				<Period id="p1" start="PT30S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<SegmentTemplate timescale="2500" initialization="video_p1_init.mp4" media="video_p1_$Number$.m4s" startNumber="16">
								<SegmentTimeline>
									<S t="0" d="5000" r="14" />
								</SegmentTimeline>
							</SegmentTemplate>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<SegmentTemplate timescale="2500" initialization="audio_p1_init.mp4" media="audio_p1_$Number$.m4s" startNumber="16">
								<SegmentTimeline>
									<S t="0" d="5000" r="14" />
								</SegmentTimeline>
							</SegmentTemplate>
						</Representation>
					</AdaptationSet>
				</Period>
			</MPD>
		)",
		24.0,
		false,
		"video_p0_init.mp4",
		"audio_p0_init.mp4",
		"video_p1_init.mp4",
		"audio_p1_init.mp4",
		"video_p1_18.m4s"},
	{
		R"(<?xml version="1.0" encoding="utf-8"?>
			<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="dynamic">
				<Period id="p0" start="PT0S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<SegmentList timescale="2500" duration="5000">
								<Initialization sourceURL="video_p0_init.m4s"/>
								<SegmentURL media="video_p0_1.m4s"/>
								<SegmentURL media="video_p0_2.m4s"/>
							</SegmentList>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<SegmentList timescale="2500" duration="5000">
								<Initialization sourceURL="audio_p0_init.m4s"/>
								<SegmentURL media="audio_p0_1.m4s"/>
								<SegmentURL media="audio_p0_2.m4s"/>
							</SegmentList>
						</Representation>
					</AdaptationSet>
				</Period>
				<Period id="p1" start="PT30S" duration="PT30S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<SegmentList timescale="2500" duration="5000">
								<Initialization sourceURL="video_p1_init.m4s"/>
								<SegmentURL media="video_p1_1.m4s"/>
								<SegmentURL media="video_p1_2.m4s"/>
							</SegmentList>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<SegmentList timescale="2500" duration="5000">
								<Initialization sourceURL="audio_p1_init.m4s"/>
								<SegmentURL media="audio_p1_1.m4s"/>
								<SegmentURL media="audio_p1_2.m4s"/>
							</SegmentList>
						</Representation>
					</AdaptationSet>
				</Period>
			</MPD>
		)",
		0,
		false,
		"video_p0_init.m4s",
		"audio_p0_init.m4s",
		"video_p1_init.m4s",
		"audio_p1_init.m4s",
		"video_p1_2.m4s"},
	{
		R"(<?xml version="1.0" encoding="utf-8"?>
			<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="dynamic">
				<Period id="p0" start="PT0S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/video_p0.m4s</BaseURL>
							<SegmentList timescale="2500" duration="5000">
								<Initialization range="0-496"/>
								<SegmentURL mediaRange="500-999"/>
								<SegmentURL mediaRange="1000-1499"/>
							</SegmentList>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/audio_p0.m4s</BaseURL>
							<SegmentList timescale="2500" duration="5000">
								<Initialization range="0-496"/>
								<SegmentURL mediaRange="500-999"/>
								<SegmentURL mediaRange="1000-1499"/>
							</SegmentList>
						</Representation>
					</AdaptationSet>
				</Period>
				<Period id="p1" start="PT30S" duration="PT30S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/video_p1.m4s</BaseURL>
							<SegmentList timescale="2500" duration="5000">
								<Initialization range="0-496"/>
								<SegmentURL mediaRange="500-999"/>
								<SegmentURL mediaRange="1000-1499"/>
							</SegmentList>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/audio_p1.m4s</BaseURL>
							<SegmentList timescale="2500" duration="5000">
								<Initialization range="0-496"/>
								<SegmentURL mediaRange="500-999"/>
								<SegmentURL mediaRange="1000-1499"/>
							</SegmentList>
						</Representation>
					</AdaptationSet>
				</Period>
			</MPD>
		)",
		0,
		false,
		"video_p0.m4s",
		"audio_p0.m4s",
		"video_p1.m4s",
		"audio_p1.m4s",
		"video_p1.m4s"},
	{
		R"(<?xml version="1.0" encoding="utf-8"?>
			<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="dynamic">
				<Period id="p0" start="PT0S" duration="PT30S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/video_p0.m4s</BaseURL>
							<SegmentBase indexRange="500-999"/>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/audio_p0.m4s</BaseURL>
							<SegmentBase indexRange="500-999"/>
						</Representation>
					</AdaptationSet>
				</Period>
				<Period id="p1" start="PT30S" duration="PT30S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/video_p1.m4s</BaseURL>
							<SegmentBase indexRange="500-999"/>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/audio_p1.m4s</BaseURL>
							<SegmentBase indexRange="500-999"/>
						</Representation>
					</AdaptationSet>
				</Period>
			</MPD>
		)",
		0,
		true,
		"video_p0.m4s",
		"audio_p0.m4s",
		"video_p1.m4s",
		"audio_p1.m4s",
		"video_p1.m4s"},
	{
		R"(<?xml version="1.0" encoding="utf-8"?>
			<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" availabilityStartTime="2023-01-01T00:00:00Z" maxSegmentDuration="PT2S" minBufferTime="PT4.000S" minimumUpdatePeriod="P100Y" profiles="urn:dvb:dash:profile:dvb-dash:2014,urn:dvb:dash:profile:dvb-dash:isoff-ext-live:2014" publishTime="2023-01-01T00:01:00Z" timeShiftBufferDepth="PT5M" type="dynamic">
				<Period id="p0" start="PT0S" duration="PT30S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/video_p0.m4s</BaseURL>
							<SegmentBase indexRange="500-1999">
								<Initialization range="0-499"/>
							</SegmentBase>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/audio_p0.m4s</BaseURL>
							<SegmentBase indexRange="500-1999">
								<Initialization range="0-499"/>
							</SegmentBase>
						</Representation>
					</AdaptationSet>
				</Period>
				<Period id="p1" start="PT30S" duration="PT30S">
					<AdaptationSet id="0" contentType="video">
						<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/video_p1.m4s</BaseURL>
							<SegmentBase indexRange="500-1999">
								<Initialization range="0-499"/>
							</SegmentBase>
						</Representation>
					</AdaptationSet>
					<AdaptationSet id="1" contentType="audio" lang="eng">
						<Representation id="0" mimeType="audio/mp4" codecs="ec-3" bandwidth="800000" width="640" height="360" frameRate="25">
							<BaseURL>http://host/asset/audio_p1.m4s</BaseURL>
							<SegmentBase indexRange="500-1999">
								<Initialization range="0-499"/>
							</SegmentBase>
						</Representation>
					</AdaptationSet>
				</Period>
			</MPD>
		)",
		0,
		true,
		"video_p0.m4s",
		"audio_p0.m4s",
		"video_p1.m4s",
		"audio_p1.m4s",
		"video_p1.m4s"}
};

// Sample SIDX box for testing IndexedSegment download scenarios.
// Contains 2 segment references with 2-second durations each.
// timescale=1000, total duration=4000ms (4 seconds)
static const uint8_t sidxBox[] = {
	// Box size = 56
	0x00, 0x00, 0x00, 0x38,
	// Type = 'sidx'
	0x73, 0x69, 0x64, 0x78,
	// version=0, flags=0
	0x00, 0x00, 0x00, 0x00,
	// reference_ID = 1
	0x00, 0x00, 0x00, 0x01,
	// timescale = 1000
	0x00, 0x00, 0x03, 0xE8,
	// earliest_presentation_time = 0 (32-bit, version 0)
	0x00, 0x00, 0x00, 0x00,
	// first_offset = 0
	0x00, 0x00, 0x00, 0x00,
	// reserved = 0
	0x00, 0x00,
	// reference_count = 2
	0x00, 0x02,
	// Reference 0: size=16384, duration=2000, flags
	0x00, 0x00, 0x40, 0x00,
	0x00, 0x00, 0x07, 0xD0,
	0x90, 0x00, 0x00, 0x00,
	// Reference 1: size=12288, duration=2000, flags
	0x00, 0x00, 0x30, 0x00,
	0x00, 0x00, 0x07, 0xD0,
	0x90, 0x00, 0x00, 0x00,
};

class AdvancedFetcherLoopTests : public FetcherLoopTests, public ::testing::WithParamInterface<TestParams>
{
public:
	void SetUp() override
	{
		shouldExitTest = false;
		FetcherLoopTests::SetUp();
	}

	void TearDown() override
	{
		FetcherLoopTests::TearDown();
	}
	bool shouldExitTest;
};

/**
 * @brief FetcherLoopTests
 * Verifies the fetcher loop with different formats of MPDs
 */
TEST_P(AdvancedFetcherLoopTests, FetcherLoopTestsWithDifferentMPD)
{
	std::string videoFragmentUrl;
	std::string audioFragmentUrl;
	AAMPStatusType status;
	mPrivateInstanceAAMP->rate = AAMP_NORMAL_PLAY_RATE;
	bool ret = false;

	// Access struct elements
	TestParams param = GetParam();
	const char *manifest = param.manifest;
	double seekPos = param.seekPos;
	bool mockIDXDownload = param.mockIDXDownload;
	const char *videoInitFragment = param.videoInitFragment;
	const char *audioInitFragment = param.audioInitFragment;
	const char *videoFragmentP1 = param.videoFragmentP1;
	const char *audioFragmentP1 = param.audioFragmentP1;
	std::string endVideoFragmentUrl = std::string(TEST_BASE_URL) + std::string(param.endVideoFragmentP1);

	/* Initialize MPD. The video/audio initialization segment is cached. */
	videoFragmentUrl = std::string(TEST_BASE_URL) + std::string(videoInitFragment);
	audioFragmentUrl = std::string(TEST_BASE_URL) + std::string(audioInitFragment);
	if (mockIDXDownload)
	{
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, LoadIDX(_, _, _, _, _, _, _, _, _, _))
			.WillRepeatedly(WithArg<3>(Invoke([](std::vector<uint8_t>& idxBuffer)
			{
				idxBuffer.insert(idxBuffer.end(), std::cbegin(sidxBox), std::cend(sidxBox));
			})));
	}
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(videoFragmentUrl, _, _, _, _, true, _, _, _)).Times(::testing::AtLeast(1)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(audioFragmentUrl, _, _, _, _, true, _, _, _)).Times(::testing::AtLeast(1)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));

	status = InitializeMPD(manifest, eTUNETYPE_SEEK, seekPos);

	/* Invoke Worker threads */
	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();

	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Run test until the end segment of the period is cached, then exit
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([this]() { return !shouldExitTest; });
	videoFragmentUrl = std::string(TEST_BASE_URL) + std::string(videoFragmentP1);
	audioFragmentUrl = std::string(TEST_BASE_URL) + std::string(audioFragmentP1);
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(videoFragmentUrl, _, _, _, _, true, _, _, _)).Times(::testing::AtLeast(1)).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(audioFragmentUrl, _, _, _, _, true, _, _, _)).Times(::testing::AtLeast(1)).WillRepeatedly(Return(true));

	// Default expect
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, false, _, _, _)).WillRepeatedly(Return(true));
	// Expect the last segment of the period to be cached, and then exit the test
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(endVideoFragmentUrl, _, _, _, _, false, _, _, _))
		.WillOnce([this]() { shouldExitTest = true; return true; });
	/* Invoke the fetcher loop. */
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 1);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx(), 1);
}

INSTANTIATE_TEST_SUITE_P(
	BasicFetcherLoopMPDTests,
	AdvancedFetcherLoopTests,
	::testing::ValuesIn(testCases));

/**
 * @brief HandleSeekEOSAndPeriodTransition must not trigger a forward period
 * transition when EOS is reported only on disabled tracks.
 *
 * Scenario: after init at period 0, mark all initialized non-NULL tracks disabled and set
 * their eos flags. Call HandleSeekEOSAndPeriodTransition with a non-negative remainingSeek.
 * Expected (post-fix): no period transition occurs (returns false, period index unchanged).
 * Pre-fix behaviour: the enabled check was absent, so eos on any non-NULL track drove
 * a transition even if that track was not active.
 */
TEST_F(FetcherLoopTests, HandleSeekEOS_DisabledTrack_NoPeriodTransition)
{
	AAMPStatusType status;

	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	status = InitializeMPD(mVodManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Mark all initialized tracks as disabled with eos set so that, without the enabled
	// guard, every non-NULL context would independently fire the period-transition path.
	for (int i = 0; i < mTestableStreamAbstractionAAMP_MPD->GetNumberOfTracks(); i++)
	{
		MediaStreamContext *ctx = mTestableStreamAbstractionAAMP_MPD->GetMediaStreamContextAt(i);
		if (ctx)
		{
			ctx->enabled = false;
			ctx->eos    = true;
		}
	}

	int periodBefore = mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx();
	bool transitioned = mTestableStreamAbstractionAAMP_MPD->InvokeHandleSeekEOSAndPeriodTransition(0.0, false);

	// Disabled tracks must not trigger a forward period transition.
	EXPECT_FALSE(transitioned);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), periodBefore);
}

/**
 * @brief Two-period VOD manifest without any iframe adaptation set.
 */
static const char *kTwoPeriodNoIframeManifest = R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" maxSegmentDuration="PT2S" minBufferTime="PT4S"
     profiles="urn:dvb:dash:profile:dvb-dash:2014" type="static">
  <Period id="p0" start="PT0S">
    <AdaptationSet id="0" contentType="video">
      <Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000">
        <SegmentTemplate timescale="2500" initialization="video_p0_init.mp4"
                         media="video_p0_$Number$.m4s" startNumber="1">
          <SegmentTimeline><S t="0" d="5000" r="14"/></SegmentTimeline>
        </SegmentTemplate>
      </Representation>
    </AdaptationSet>
  </Period>
  <Period id="p1" start="PT30S">
    <AdaptationSet id="0" contentType="video">
      <Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000">
        <SegmentTemplate timescale="2500" initialization="video_p1_init.mp4"
                         media="video_p1_$Number$.m4s" startNumber="16">
          <SegmentTimeline><S t="75000" d="5000" r="14"/></SegmentTimeline>
        </SegmentTemplate>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>)";

/**
 * @brief HandleSeekEOSAndPeriodTransition must use the current PrivateInstanceAAMP rate to decide
 * whether to look for iframe-only adaptations.
 *
 * The collector is created at normal rate but the player then switches to a trick play rate.
 * Without AAMP TSB, only iframe adaptations are considered, and the next period has none,
 * so there is no playable period to move to.
 */
TEST_F(FetcherLoopTests, HandleSeekEOS_TrickPlayNoIframe_NoPeriodTransition)
{
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	EXPECT_EQ(InitializeMPD(kTwoPeriodNoIframeManifest), eAAMPSTATUS_OK);

	MediaStreamContext *videoCtx = mTestableStreamAbstractionAAMP_MPD->GetMediaStreamContextAt(eMEDIATYPE_VIDEO);
	ASSERT_NE(videoCtx, nullptr);
	videoCtx->eos = true;
	videoCtx->enabled = true;

	mPrivateInstanceAAMP->rate = 4.0f;
	int periodBefore = mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx();
	bool transitioned = mTestableStreamAbstractionAAMP_MPD->InvokeHandleSeekEOSAndPeriodTransition(0.0, false);

	EXPECT_FALSE(transitioned);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), periodBefore);
}

/**
 * @brief With AAMP TSB, iframe adaptations are not used for trick play, so
 * HandleSeekEOSAndPeriodTransition must move to the next period even at a trick play rate.
 */
TEST_F(FetcherLoopTests, HandleSeekEOS_TrickPlayWithAampTsb_PeriodTransition)
{
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	EXPECT_EQ(InitializeMPD(kTwoPeriodNoIframeManifest), eAAMPSTATUS_OK);

	MediaStreamContext *videoCtx = mTestableStreamAbstractionAAMP_MPD->GetMediaStreamContextAt(eMEDIATYPE_VIDEO);
	ASSERT_NE(videoCtx, nullptr);
	videoCtx->eos = true;
	videoCtx->enabled = true;

	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = 4.0f;
	// mPlayRate stays at the rate used at construction under AAMP TSB; only aamp->rate follows trick play
	mTestableStreamAbstractionAAMP_MPD->SetPlayRate(AAMP_NORMAL_PLAY_RATE);
	bool transitioned = mTestableStreamAbstractionAAMP_MPD->InvokeHandleSeekEOSAndPeriodTransition(0.0, false);

	EXPECT_TRUE(transitioned);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 1);
}

/**
 * @brief SeekInPeriod must not let the subtitle track's SkipFragments
 * return value overwrite the A/V remaining-seek that drives period transition.
 *
 * Setup: two-period A/V VOD (mAVVodManifest — video + audio, 2 s segments,
 * 15 per period = 30 s each, startNumber=1 in both periods).  No subtitle
 * adaptation set is present, so mMediaStreamContext[eTRACK_SUBTITLE] is
 * allocated by the initialisation loop but its representation pointer remains
 * null.  SkipFragments returns 0.0 immediately when representation is null,
 * which is precisely the value that would corrupt the A/V carry-over on a
 * pre-fix build.
 *
 * SetNumberOfTracks(3) injects the subtitle slot into the SeekInPeriod loop
 * without requiring a real subtitle pipeline, giving direct regression coverage
 * of the subtitle-result-discard path.
 *
 * Seek to 35 s (5 s past the end of the 30 s period 0):
 *   - Video  SkipFragments(35 s): consumes all 15 x 2 s segments, eos=true,
 *     remaining = 5 s.
 *   - Audio  SkipFragments(35 s): same.
 *   - Subtitle SkipFragments(35 s): null representation guard fires immediately,
 *     returns 0.0, eos stays false.
 *
 * Pre-fix: subtitle's 0.0 overwrites the A/V carry-over, so period 1 is entered
 * with a 0 s offset — video stays at segment 1 (fragmentDescriptor.Number == 1).
 * Post-fix: subtitle result is discarded; carry-over = 5 s — SeekInPeriod(5 s)
 * in period 1 skips two 2 s segments, landing at segment 3
 * (fragmentDescriptor.Number == 3).
 *
 * The assertion on fragmentDescriptor.Number therefore FAILS on a pre-fix build
 * and PASSES on the fixed build, providing direct regression coverage.
 */
TEST_F(FetcherLoopTests, SeekInPeriod_SubtitleResultNotUsedForPeriodTransition)
{
	AAMPStatusType status;

	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	// Initialise with a two-period A/V manifest.  No subtitle adaptation set is
	// present, so mMediaStreamContext[eTRACK_SUBTITLE] is allocated but its
	// representation pointer is null.
	status = InitializeMPD(mAVVodManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	// Make video, audio and subtitle active so the SeekInPeriod loop reaches the
	// subtitle slot (index eTRACK_SUBTITLE == 2).  SkipFragments returns 0.0 immediately
	// because representation is null — this is the value a pre-fix build would
	// use as the period-1 carry-over seek offset, suppressing the correct 5 s
	// carry-over from the A/V tracks.
	mTestableStreamAbstractionAAMP_MPD->SetNumberOfTracks(3);

	// Seek to 35 s: 5 s past the end of the 30 s period 0.  Both A/V tracks
	// exhaust all segments and signal eos with a 5 s remainder; the subtitle
	// slot returns 0.0 (null representation guard).
	mTestableStreamAbstractionAAMP_MPD->InvokeSeekInPeriod(35.0, false);

	// A period transition must have occurred into period 1.
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 1);

	// Post-fix: carry-over = 5 s -> SeekInPeriod(5 s) in period 1 skips two
	// 2 s segments (4 s) before the remaining 1 s falls within segment 3.
	// fragmentDescriptor.Number == startNumber(1) + 2 consumed == 3.
	// Pre-fix: carry-over = 0 s -> no skipping -> fragmentDescriptor.Number == 1.
	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	ASSERT_NE(videoTrack, nullptr);
	MediaStreamContext *pVideoContext = static_cast<MediaStreamContext *>(videoTrack);
	EXPECT_EQ(pVideoContext->fragmentDescriptor.Number, 3);
}

/**
 * @brief HandleSeekEOSAndPeriodTransition must restore period state when
 * UpdateTrackInfo fails after a period switch attempt.
 *
 * Scenario:
 *   - Init a 2-period video+audio manifest at period 0.
 *   - Mark the video track enabled and eos=true to trigger a forward period switch.
 *   - Force UpdateTrackInfo to return eAAMPSTATUS_MANIFEST_CONTENT_ERROR via the
 *     SetForceUpdateTrackInfoFailure flag, simulating a period whose tracks cannot
 *     be initialised (e.g. incompatible codec, empty representation list).
 *   - Without the rollback, mCurrentPeriodIdx (and the other period members) remain
 *     set to period 1 even though the switch was not completed, leaving the object in
 *     a partially-switched state that will cause fragment-download failures on the
 *     next fetcher-loop iteration.
 *   - With the fix, all period members are restored to their pre-switch values.
 */
TEST_F(FetcherLoopTests, HandleSeekEOS_UpdateTrackInfoFails_PeriodStateRestored)
{
	AAMPStatusType status;

	static const char *kTwoPeriodVideoAudioManifest = R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" maxSegmentDuration="PT2S" minBufferTime="PT4S"
     profiles="urn:dvb:dash:profile:dvb-dash:2014" type="static">
  <Period id="p0" start="PT0S">
    <AdaptationSet id="0" contentType="video">
      <Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000">
        <SegmentTemplate timescale="2500" initialization="video_p0_init.mp4"
                         media="video_p0_$Number$.m4s" startNumber="1">
          <SegmentTimeline><S t="0" d="5000" r="14"/></SegmentTimeline>
        </SegmentTemplate>
      </Representation>
    </AdaptationSet>
    <AdaptationSet id="1" contentType="audio" lang="eng">
      <Representation id="0" mimeType="audio/mp4" codecs="mp4a.40.2" bandwidth="128000">
        <SegmentTemplate timescale="2500" initialization="audio_p0_init.mp4"
                         media="audio_p0_$Number$.m4s" startNumber="1">
          <SegmentTimeline><S t="0" d="5000" r="14"/></SegmentTimeline>
        </SegmentTemplate>
      </Representation>
    </AdaptationSet>
  </Period>
  <Period id="p1" start="PT30S">
    <AdaptationSet id="0" contentType="video">
      <Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000">
        <SegmentTemplate timescale="2500" initialization="video_p1_init.mp4"
                         media="video_p1_$Number$.m4s" startNumber="16">
          <SegmentTimeline><S t="75000" d="5000" r="14"/></SegmentTimeline>
        </SegmentTemplate>
      </Representation>
    </AdaptationSet>
    <AdaptationSet id="1" contentType="audio" lang="eng">
      <Representation id="0" mimeType="audio/mp4" codecs="mp4a.40.2" bandwidth="128000">
        <SegmentTemplate timescale="2500" initialization="audio_p1_init.mp4"
                         media="audio_p1_$Number$.m4s" startNumber="16">
          <SegmentTimeline><S t="75000" d="5000" r="14"/></SegmentTimeline>
        </SegmentTemplate>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>)";

	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	status = InitializeMPD(kTwoPeriodVideoAudioManifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	int periodBefore = mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx();

	// Snapshot all period-identity and video-track state that the rollback is
	// expected to restore.  These values characterise "in period 0 before the
	// attempted switch" and must be identical after the failed transition.
	dash::mpd::IPeriod *periodPtrBefore    = mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriod();
	std::string         basePeriodIdBefore = mTestableStreamAbstractionAAMP_MPD->GetBasePeriodId();
	double              periodStartBefore  = mTestableStreamAbstractionAAMP_MPD->GetPeriodStartTime();
	double              periodDurBefore    = mTestableStreamAbstractionAAMP_MPD->GetPeriodDuration();
	double              periodEndBefore    = mTestableStreamAbstractionAAMP_MPD->GetPeriodEndTime();

	// Set the video track eos=true (enabled should already be true after init) so the
	// EOS check in HandleSeekEOSAndPeriodTransition fires for period 1.
	MediaStreamContext *videoCtx = mTestableStreamAbstractionAAMP_MPD->GetMediaStreamContextAt(eMEDIATYPE_VIDEO);
	ASSERT_NE(videoCtx, nullptr);
	videoCtx->eos     = true;
	videoCtx->enabled = true;

	// Snapshot video-track fields that StreamSelection() will mutate when it sets
	// up period 1 — the rollback must restore them to these period-0 values.
	const IAdaptationSet  *videoAdaptSetBefore = videoCtx->adaptationSet;
	const IRepresentation *videoRepBefore      = videoCtx->representation;
	uint64_t               videoNumberBefore   = videoCtx->fragmentDescriptor.Number;

	// Force UpdateTrackInfo to return MANIFEST_CONTENT_ERROR for the period-1
	// switch attempt.  StreamSelection() runs first and is allowed to complete
	// normally; only UpdateTrackInfo() signals failure, triggering the rollback.
	mTestableStreamAbstractionAAMP_MPD->SetForceUpdateTrackInfoFailure(true);
	bool transitioned = mTestableStreamAbstractionAAMP_MPD->InvokeHandleSeekEOSAndPeriodTransition(0.0, false);
	mTestableStreamAbstractionAAMP_MPD->SetForceUpdateTrackInfoFailure(false);

	// UpdateTrackInfo failed: the period switch must have been rolled back.
	EXPECT_FALSE(transitioned);

	// Period-identity fields — any one of these left pointing at period 1 would cause
	// the fetcher loop to download from the wrong period on the next iteration.
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), periodBefore);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriod(),    periodPtrBefore);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetBasePeriodId(),     basePeriodIdBefore);
	EXPECT_DOUBLE_EQ(mTestableStreamAbstractionAAMP_MPD->GetPeriodStartTime(), periodStartBefore);
	EXPECT_DOUBLE_EQ(mTestableStreamAbstractionAAMP_MPD->GetPeriodDuration(),  periodDurBefore);
	EXPECT_DOUBLE_EQ(mTestableStreamAbstractionAAMP_MPD->GetPeriodEndTime(),   periodEndBefore);

	// Video track context — StreamSelection() switches adaptationSet and
	// representation to period 1's objects; rollback must restore period-0 values.
	EXPECT_EQ(videoCtx->adaptationSet,            videoAdaptSetBefore);
	EXPECT_EQ(videoCtx->representation,           videoRepBefore);
	EXPECT_EQ(videoCtx->fragmentDescriptor.Number, videoNumberBefore);

	// eos was set to true by the test (to trigger the period transition check) and
	// must be preserved by the rollback rather than left at the false that
	// UpdateTrackInfo writes for the new period.
	EXPECT_TRUE(videoCtx->eos);
}

// ===========================================================================
// SegmentBase regression tests
// ===========================================================================

// A minimal static 4-second VOD stream delivered via SegmentBase.
// The SIDX (sidxBox, defined earlier in this file) declares:
//   timescale=1000, reference_count=2
//   ref[0]: reference_size=16384, subsegment_duration=2000  → duration 2.0 s
//   ref[1]: reference_size=12288, subsegment_duration=2000  → duration 2.0 s
//
// indexRange="500-999":
//   init segment range          = "0-499"
//   first data-fragment offset  = 1000 (idxRangeEnd + 1 + first_offset(0))
//   ref[0] range = "1000-17383"   (1000 + 16384 - 1)
//   ref[1] range = "17384-29671"  (17384 + 12288 - 1)
//
// timescale="1000" on <SegmentBase> → fragmentDescriptor.TimeScale = 1000.
static constexpr const char *kSegmentBaseVodManifest = R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" minBufferTime="PT2S" type="static"
     mediaPresentationDuration="PT4S"
     profiles="urn:mpeg:dash:profile:isoff-on-demand:2011">
    <Period id="p0" start="PT0S" duration="PT4S">
        <AdaptationSet id="0" contentType="video">
            <Representation id="0" mimeType="video/mp4" codecs="avc1.640028"
                            bandwidth="800000" width="640" height="360">
                <BaseURL>http://host/asset/video.m4s</BaseURL>
                <SegmentBase indexRange="500-999" timescale="1000"/>
            </Representation>
        </AdaptationSet>
    </Period>
</MPD>)";

// Base URL for the single SegmentBase video resource.
static const std::string kSegBaseVideoUrl{"http://host/asset/video.m4s"};

/**
 * @brief PushNextFragment advances fragmentDescriptor.Time.
 *
 * Before the fix, the SegmentBase code path in PushNextFragment never updated
 * fragmentDescriptor.Time after downloading a data segment.  The fix adds:
 *   fragmentDescriptor.Time +=
 *       static_cast<uint64_t>(std::llround(fragmentDuration * TimeScale));
 *
 * Oracle:
 *   After each successful fetch fragmentDescriptor.Time must increase by
 *   round(2.0 s * 1000) = 2000 ticks.
 */
TEST_F(FetcherLoopTests, SegmentBase_PushNextFragment_AdvancesDescriptorTime)
{
	// LoadIDX is called once during Init (SeekInPeriod lazily loads the IDX).
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, LoadIDX(_, _, _, _, _, _, _, _, _, _))
		.WillRepeatedly(WithArg<3>(Invoke([](std::vector<uint8_t>& idxBuffer)
		{
			idxBuffer.insert(idxBuffer.end(), std::cbegin(sidxBox), std::cend(sidxBox));
		})));

	// Init segment (isInit=true, range "0-499" computed from indexRange "500-999").
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	AAMPStatusType status = InitializeMPD(kSegmentBaseVodManifest);
	ASSERT_EQ(status, eAAMPSTATUS_OK);

	MediaStreamContext *ctx = static_cast<MediaStreamContext *>(
		mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	ASSERT_NE(ctx, nullptr);

	ASSERT_EQ(ctx->fragmentDescriptor.TimeScale, 1000u);
	EXPECT_EQ(ctx->fragmentDescriptor.Time, 0u);

	// First push: reference 0 (bytes 1000-17383, duration 2.0 s).
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, false, _, _, _))
		.WillOnce(Return(true));
	ASSERT_TRUE(PushNextFragment(eTRACK_VIDEO));
	EXPECT_EQ(ctx->fragmentDescriptor.Time, 2000u);

	// Second push: reference 1 (bytes 17384-29671, duration 2.0 s).
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, false, _, _, _))
		.WillOnce(Return(true));
	ASSERT_TRUE(PushNextFragment(eTRACK_VIDEO));
	EXPECT_EQ(ctx->fragmentDescriptor.Time, 4000u);
}

/**
 * @brief A SegmentBase index load is reported as a video playlist download in
 * the VideoEnd metrics, including during trick play.
 */
TEST_F(FetcherLoopTests, SegmentBase_IndexLoadInTrickPlay_ReportedAsVideoPlaylist)
{
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, LoadIDX(_, _, _, _, _, _, _, _, _, _))
		.WillRepeatedly(WithArg<3>(Invoke([](std::vector<uint8_t>& idxBuffer)
		{
			idxBuffer.insert(idxBuffer.end(), std::cbegin(sidxBox), std::cend(sidxBox));
		})));
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, _, _, _, _))
		.WillRepeatedly(Return(true));

	ASSERT_EQ(InitializeMPD(kSegmentBaseVodManifest), eAAMPSTATUS_OK);

	MediaStreamContext *ctx = static_cast<MediaStreamContext *>(
		mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	ASSERT_NE(ctx, nullptr);

	// Init() already loaded the index; drop it so PushNextFragment reloads it.
	ctx->IDX.Clear();
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	mPrivateInstanceAAMP->rate = 4.0f;

	EXPECT_CALL(*g_mockPrivateInstanceAAMP,
		UpdateVideoEndMetrics(eMEDIATYPE_PLAYLIST_VIDEO, _, _, _, _, _));
	EXPECT_TRUE(PushNextFragment(eTRACK_VIDEO));
}

/**
 * @brief SkipFragments resets stale fragmentTime before forward seek.
 *
 * After a rate change, UpdateTrackInfo resets fragmentIndex to 0 but leaves
 * fragmentTime at the current playback position.  SeekInPeriod then calls
 * SkipFragments with skipTime equal to the absolute seek target.  Without the
 * fix, fragmentTime starts at the stale position (2.0 s) and the 2.0 s skip
 * advances it to 4.0 s (overshoot).  The fix resets local fragmentTime to the
 * presentation-time offset (0 s) so skipTime is always treated as an absolute
 * distance from the period start.
 *
 * Oracle:
 *   fragmentIndex == 1, fragmentTime ~= 2.0 s.
 */
TEST_F(FetcherLoopTests, SegmentBase_SkipFragments_ForwardSeek_ResetsStaleFragmentTime)
{
	// LoadIDX is called during Init (SeekInPeriod lazily loads the IDX).
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, LoadIDX(_, _, _, _, _, _, _, _, _, _))
		.WillRepeatedly(WithArg<3>(Invoke([](std::vector<uint8_t>& idxBuffer)
		{
			idxBuffer.insert(idxBuffer.end(), std::cbegin(sidxBox), std::cend(sidxBox));
		})));

	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	AAMPStatusType status = InitializeMPD(kSegmentBaseVodManifest);
	ASSERT_EQ(status, eAAMPSTATUS_OK);

	MediaStreamContext *ctx = static_cast<MediaStreamContext *>(
		mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	ASSERT_NE(ctx, nullptr);

	// Simulate UpdateTrackInfo resetting fragmentIndex to 0 while leaving
	// fragmentTime at the stale playback position of 2.0 s (e.g. after a
	// rate change within the same period).
	ctx->fragmentIndex = 0;
	ctx->fragmentTime  = 2.0;

	// SkipFragments with the seek target (2.0 s from period start).
	// With the fix: local fragmentTime is reset to PTO (0), so the skip lands
	// correctly at 2.0 s.  Without the fix: it would advance to 4.0 s.
	mTestableStreamAbstractionAAMP_MPD->SkipFragments(ctx, 2.0);

	EXPECT_EQ(ctx->fragmentIndex, 1);
	EXPECT_NEAR(ctx->fragmentTime, 2.0, 0.001);
}

/**
 * @brief SkipFragments backs off to the correct fragment after rewind.
 *
 * The SIDX walk exits as soon as fragmentTime >= targetTime, meaning
 * fragmentIndex already points one entry past the fragment that contains the
 * target time.  The fix adds a back-off step:
 *   if (fragmentTime > targetTime && fragmentIndex > 0) {
 *       fragmentIndex--;
 *       fragmentTime -= lastFragmentDuration;
 *       fragmentOffset -= lastReferencedSize;
 *   }
 *
 * Scenario: stream at end (fragmentIndex=2, fragmentTime=4.0 s), rewind by
 * 3 s → targetTime = 1.0 s, inside ref[0] (spans 0–2 s).  Without the fix
 * the walk stops at fragmentIndex=1 (overshoot).  With the fix the back-off
 * step corrects to fragmentIndex=0 (fragmentTime=0.0 s).
 *
 * Oracle:
 *   fragmentIndex == 0, fragmentTime ~= 0.0 s.
 */
TEST_F(FetcherLoopTests, SegmentBase_SkipFragments_Rewind_BacksOffToCorrectFragment)
{
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, LoadIDX(_, _, _, _, _, _, _, _, _, _))
		.WillRepeatedly(WithArg<3>(Invoke([](std::vector<uint8_t>& idxBuffer)
		{
			idxBuffer.insert(idxBuffer.end(), std::cbegin(sidxBox), std::cend(sidxBox));
		})));

	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	AAMPStatusType status = InitializeMPD(kSegmentBaseVodManifest);
	ASSERT_EQ(status, eAAMPSTATUS_OK);

	MediaStreamContext *ctx = static_cast<MediaStreamContext *>(
		mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	ASSERT_NE(ctx, nullptr);

	// IDX was lazily loaded during InitializeMPD (via SeekInPeriod(0)).
	// Manually place the context at the logical end-of-stream position:
	//   fragmentIndex=2 (past both refs), fragmentTime=4.0 s (total stream
	//   duration), fragmentOffset=29672 (1000 + 16384 + 12288).
	// This avoids relying on PushNextFragment's double fragmentTime increment
	// (once in FetchFragment, once in the SegmentBase PushNextFragment path).
	ctx->fragmentIndex  = 2;
	ctx->fragmentTime   = 4.0;
	ctx->fragmentOffset = 29672;

	// Rewind 3 s → targetTime = 1.0 s, inside ref[0] (spans 0–2 s).
	// Walk overshoots to fragmentTime=2.0; back-off must correct to 0.0.
	mTestableStreamAbstractionAAMP_MPD->SkipFragments(ctx, -3.0);

	EXPECT_EQ(ctx->fragmentIndex, 0);
	EXPECT_NEAR(ctx->fragmentTime, 0.0, 0.001);
}

/**
 * @brief SkipFragments uses FLOATING_POINT_EPSILON for boundary check.
 *
 * The forward-skip loop condition was `skipTime >= fragmentDuration`, which
 * rejects values that are just below fragmentDuration due to floating-point
 * rounding.  The fix changes it to:
 *   skipTime >= fragmentDuration - FLOATING_POINT_EPSILON   (EPSILON = 0.1)
 *
 * Scenario: skipTime = 1.95 s, fragmentDuration = 2.0 s.
 *   1.95 <  2.0       → old condition false → would stay at fragmentIndex=0.
 *   1.95 >= 2.0 - 0.1 → new condition true  → advances to fragmentIndex=1.
 *
 * Oracle:
 *   fragmentIndex == 1, fragmentTime ~= 2.0 s.
 */
TEST_F(FetcherLoopTests, SegmentBase_SkipFragments_FloatingPointEpsilon_CrossesFragmentBoundary)
{
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, LoadIDX(_, _, _, _, _, _, _, _, _, _))
		.WillRepeatedly(WithArg<3>(Invoke([](std::vector<uint8_t>& idxBuffer)
		{
			idxBuffer.insert(idxBuffer.end(), std::cbegin(sidxBox), std::cend(sidxBox));
		})));

	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	AAMPStatusType status = InitializeMPD(kSegmentBaseVodManifest);
	ASSERT_EQ(status, eAAMPSTATUS_OK);

	MediaStreamContext *ctx = static_cast<MediaStreamContext *>(
		mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	ASSERT_NE(ctx, nullptr);

	// Ensure we start at the beginning of the stream.
	ctx->fragmentIndex = 0;
	ctx->fragmentTime  = 0.0;

	// skipTime = 1.95 s: below 2.0 s but within FLOATING_POINT_EPSILON (0.1).
	// Without the fix SkipFragments would leave fragmentIndex at 0.
	mTestableStreamAbstractionAAMP_MPD->SkipFragments(ctx, 1.95);

	EXPECT_EQ(ctx->fragmentIndex, 1);
	EXPECT_NEAR(ctx->fragmentTime, 2.0, 0.001);
}

// Declared in FakeAampTrackWorkerManager.cpp — incremented each time
// AampTrackWorkerManager::SubmitJob is called.
extern int g_submitJobCallCount;

/**
 * @brief SegmentBase init fragment must NOT be submitted via
 * AampTrackWorkerManager::SubmitJob when DashParallelFragDownload is enabled.
 *
 * The SegmentBase init segment is a byte-range request.  Submitting it
 * asynchronously with highPriority=true causes it to jump ahead of already-
 * queued old-profile media jobs on the worker queue.  The decoder then
 * receives old-profile media after the new moov, producing macroblocking.
 * The fix gates on segmentBaseFirstInit so the init executes inline
 * (Execute()) regardless of eAAMPConfig_DashParallelFragDownload.
 *
 * Oracle: g_submitJobCallCount == 0 after InitializeMPD with a SegmentBase
 * manifest and DashParallelFragDownload=true (default fixture setting),
 * because the init segment's non-empty byte range forces Execute().
 */
TEST_F(FetcherLoopTests, SegmentBase_InitFragment_NotSubmittedViaSubmitJob)
{
	// eAAMPConfig_DashParallelFragDownload=true is already the default.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, LoadIDX(_, _, _, _, _, _, _, _, _, _))
		.WillRepeatedly(WithArg<3>(Invoke([](std::vector<uint8_t> &idxBuffer)
		{
			idxBuffer.insert(idxBuffer.end(), std::cbegin(sidxBox), std::cend(sidxBox));
		})));

	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	// Reset immediately before the window under test.
	g_submitJobCallCount = 0;

	AAMPStatusType status = InitializeMPD(kSegmentBaseVodManifest);
	ASSERT_EQ(status, eAAMPSTATUS_OK);

	// The init segment range is derived from indexRange="500-999" (init = "0-499").
	// segmentBaseFirstInit=true -> Execute() path -> SubmitJob not called.
	// If the guard is accidentally removed, this count becomes >= 1.
	EXPECT_EQ(g_submitJobCallCount, 0)
		<< "SegmentBase init must execute inline via Execute(), not SubmitJob. "
		   "Submitting with highPriority=true jumps the worker queue and delivers "
		   "old-profile media after the new moov, causing macroblocking.";
}

/**
 * @brief SegmentBase media fragments must NOT be submitted via
 * AampTrackWorkerManager::SubmitJob when DashParallelFragDownload is enabled.
 *
 * All SegmentBase downloads (init and media) use byte-range requests against a
 * single file.  Submitting media segments asynchronously allows the FetcherLoop
 * to race ahead: it loads IDX and submits the next segment before the previous
 * download has completed.  During ABR switches this produces a stale (URL, IDX,
 * range) triple that confuses the IsoBmff parser with a bogus box-size error.
 * The segmentBaseContent guard forces all SegmentBase downloads
 * through the synchronous Execute() path regardless of
 * eAAMPConfig_DashParallelFragDownload.
 *
 * Oracle: g_submitJobCallCount == 0 after one PushNextFragment for a SegmentBase
 * media segment, confirming the synchronous Execute() path is taken.
 * If the guard is narrowed to init-only (segmentBaseInit), this count becomes 1,
 * re-exposing the race.
 */
TEST_F(FetcherLoopTests, SegmentBase_MediaFragment_ExecutesSynchronously)
{
	// eAAMPConfig_DashParallelFragDownload=true is already the default.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, LoadIDX(_, _, _, _, _, _, _, _, _, _))
		.WillRepeatedly(WithArg<3>(Invoke([](std::vector<uint8_t> &idxBuffer)
		{
			idxBuffer.insert(idxBuffer.end(), std::cbegin(sidxBox), std::cend(sidxBox));
		})));

	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	AAMPStatusType status = InitializeMPD(kSegmentBaseVodManifest);
	ASSERT_EQ(status, eAAMPSTATUS_OK);

	// Reset after init (init took Execute(), not SubmitJob) so the counter
	// reflects only the media-segment download that follows.
	g_submitJobCallCount = 0;

	// First media segment: ref[0] bytes "1000-17383", duration 2.0 s.
	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, false, _, _, _))
		.WillOnce(Return(true));

	ASSERT_TRUE(PushNextFragment(eTRACK_VIDEO));

	// A SegmentBase media fragment must go through Execute(), not SubmitJob, so
	// the FetcherLoop cannot race ahead and produce a stale (URL, IDX, range)
	// triple during ABR switches.  Narrowing the guard to init-only would leave
	// this at 1, re-exposing the old parse error.
	EXPECT_EQ(g_submitJobCallCount, 0)
		<< "SegmentBase media fragment must execute via Execute(), not SubmitJob. "
		   "Async submission allows the FetcherLoop to race ahead of IDX loading "
		   "during ABR switches, producing a stale byte-range and a bogus box-size error.";

}

/**
 * @brief Init segment fetch when the injection cache is full.
 *
 * FetchAndInjectInitialization() skips the SegmentBase / SegmentList init
 * fetch when WaitForFreeFragmentAvailable(0) reports no free slot, and then
 * clears profileChanged. With AAMP TSB paused (not for underflow) the init segment
 * is written to the TSB only, so it must be fetched regardless of the cache.
 */
class FullCacheInitSegmentTests : public FetcherLoopTests
{
protected:
	void SetUp() override
	{
		FetcherLoopTests::SetUp();
		// MediaTrack::SetCachedFragmentSize() rejects 0, so the cache size stays at its
		// default of 0 and, with nothing cached, IsFragmentCacheFull() is true and the
		// real WaitForFreeFragmentAvailable(0) reports no free slot. The NotPaused and
		// Underflow tests rely on this: they fail if the cache stops being full.
		mIntConfigSettings[eAAMPConfig_MaxFragmentCached] = 0;
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, LoadIDX(_, _, _, _, _, _, _, _, _, _))
			.WillRepeatedly(WithArg<3>(Invoke([](std::vector<uint8_t> &idxBuffer)
			{
				idxBuffer.insert(idxBuffer.end(), std::cbegin(sidxBox), std::cend(sidxBox));
			})));
	}

	void SetTsbPaused(bool underflow)
	{
		mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
		mPrivateInstanceAAMP->mSinkPaused.store(true);
		mPrivateInstanceAAMP->SetBufUnderFlowStatus(underflow);
	}

	/**
	 * @brief Init the MPD and check how often the init segment was cached.
	 */
	void InitAndExpectInitFetches(const char *manifest, int expectedInitFetches)
	{
		auto &expectation = EXPECT_CALL(*g_mockMediaStreamContext,
			CacheFragment(kSegBaseVideoUrl, _, _, _, _, true, _, _, _))
			.Times(expectedInitFetches);
		if (expectedInitFetches > 0)
		{
			expectation.WillRepeatedly(Return(true));
		}

		ASSERT_EQ(InitializeMPD(manifest), eAAMPSTATUS_OK);
	}
};

// Same stream as kSegmentBaseVodManifest, delivered via SegmentList.
// The first segment starts at byte 1000, so the derived init range is "0-999".
static constexpr const char *kSegmentListVodManifest = R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" minBufferTime="PT2S" type="static"
     mediaPresentationDuration="PT4S"
     profiles="urn:mpeg:dash:profile:isoff-on-demand:2011">
    <Period id="p0" start="PT0S" duration="PT4S">
        <AdaptationSet id="0" contentType="video">
            <Representation id="0" mimeType="video/mp4" codecs="avc1.640028"
                            bandwidth="800000" width="640" height="360">
                <BaseURL>http://host/asset/video.m4s</BaseURL>
                <SegmentList timescale="1000" duration="2000">
                    <Initialization range="0-999"/>
                    <SegmentURL mediaRange="1000-17383"/>
                    <SegmentURL mediaRange="17384-29671"/>
                </SegmentList>
            </Representation>
        </AdaptationSet>
    </Period>
</MPD>)";

/**
 * @brief SegmentBase init is fetched while paused with AAMP TSB,
 *        even though the injection cache is full.
 */
TEST_F(FullCacheInitSegmentTests, SegmentBase_TsbPaused_InitFetchedWithFullCache)
{
	SetTsbPaused(false);
	InitAndExpectInitFetches(kSegmentBaseVodManifest, 1);
}

/**
 * @brief Without a pause a full cache still skips the SegmentBase init.
 */
TEST_F(FullCacheInitSegmentTests, SegmentBase_NotPaused_InitSkippedWithFullCache)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	InitAndExpectInitFetches(kSegmentBaseVodManifest, 0);
}

/**
 * @brief A pause due to underflow does not count: the init segment is
 *        injected, so a full cache still skips it.
 */
TEST_F(FullCacheInitSegmentTests, SegmentBase_TsbPausedByUnderflow_InitSkippedWithFullCache)
{
	SetTsbPaused(true);
	InitAndExpectInitFetches(kSegmentBaseVodManifest, 0);
}

/**
 * @brief With a full cache and no pause, a SegmentBase media fetch is deferred
 *        rather than run (and waited on) on the fetcher thread, so the other
 *        tracks are not held up until this one is consumed. The fragment index
 *        must not advance, so the same fragment is fetched on a later iteration.
 */
TEST_F(FullCacheInitSegmentTests, SegmentBase_NotPaused_MediaFetchDeferredWithFullCache)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	InitAndExpectInitFetches(kSegmentBaseVodManifest, 0);
	MediaStreamContext *ctx = static_cast<MediaStreamContext *>(
		mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO));
	ASSERT_NE(ctx, nullptr);
	const int fragmentIndexBefore = ctx->fragmentIndex;

	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, false, _, _, _)).Times(0);

	EXPECT_FALSE(PushNextFragment(eTRACK_VIDEO));
	EXPECT_EQ(ctx->fragmentIndex, fragmentIndexBefore);
	EXPECT_FALSE(ctx->eos);
}

/**
 * @brief While paused with AAMP TSB the SegmentBase media fragment goes to the
 *        TSB only, so it is fetched even though the cache is full.
 */
TEST_F(FullCacheInitSegmentTests, SegmentBase_TsbPaused_MediaFetchedWithFullCache)
{
	SetTsbPaused(false);
	InitAndExpectInitFetches(kSegmentBaseVodManifest, 1);

	EXPECT_CALL(*g_mockMediaStreamContext,
		CacheFragment(kSegBaseVideoUrl, _, _, _, _, false, _, _, _)).WillOnce(Return(true));

	EXPECT_TRUE(PushNextFragment(eTRACK_VIDEO));
}

/**
 * @brief SegmentList init is fetched while paused with AAMP TSB,
 *        even though the injection cache is full.
 */
TEST_F(FullCacheInitSegmentTests, SegmentList_TsbPaused_InitFetchedWithFullCache)
{
	SetTsbPaused(false);
	InitAndExpectInitFetches(kSegmentListVodManifest, 1);
}

/**
 * @brief Without a pause a full cache still skips the SegmentList init.
 */
TEST_F(FullCacheInitSegmentTests, SegmentList_NotPaused_InitSkippedWithFullCache)
{
	mPrivateInstanceAAMP->SetLocalAAMPTsb(true);
	InitAndExpectInitFetches(kSegmentListVodManifest, 0);
}

// Verify that FetcherLoop calls WaitForCompletionWithTimeout() before breaking
// out of the inner loop on a CDAI ad-period completion (live manifest).

/**
 * @brief Verifies that FetcherLoop calls WaitForCompletionWithTimeout() before
 *        breaking out of the inner loop on a live rewind (rate < 0,
 *        mBasePeriodOffset ≤ 0) with CDAI state IN_ADBREAK_AD_PLAYING.
 */
TEST_F(FetcherLoopTests, CDAI_LiveRewindPeriodComplete_WaitsForWorkers)
{
	// mLiveManifest is type="dynamic" — sets mIsLiveManifest=true inside Init().
	// Seek to 10 s so Init places the playhead inside p0 (0–30 s), ensuring
	// mBasePeriodId="p0" and mCurrentPeriodIdx=0.  Without this, NEW_NORMAL on a
	// live manifest seeks to the live edge (p1), which would cause
	// SelectSourceOrAdPeriod to detect a period change and reset mBasePeriodOffset.
	std::string fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	AAMPStatusType status = InitializeMPD(mLiveManifest, eTUNETYPE_SEEK, 10.0, AAMP_NORMAL_PLAY_RATE);
	ASSERT_EQ(status, eAAMPSTATUS_OK);

	// Prevent AdvanceTrack from being called: reporting IsFull()=true makes the
	// inner loop skip the per-track download branch and jump straight to the CDAI
	// period check, avoiding an infinite spin calling PushNextFragment.
	g_mockAampTimeBasedBufferManager =
		std::make_shared<NiceMock<aamp::MockAampTimeBasedBufferManager>>();
	ON_CALL(*g_mockAampTimeBasedBufferManager, IsFull()).WillByDefault(Return(true));

	// Set CDAI state: inside an ad break, the ad is actively playing.
	auto cdaiObj = mTestableStreamAbstractionAAMP_MPD->GetCDAIObject();
	cdaiObj->mAdState = AdState::IN_ADBREAK_AD_PLAYING;
	// Provide a Period2AdData entry so the mPeriodMap lookup inside FetcherLoop
	// does not insert a default entry with undefined content.
	cdaiObj->mPeriodMap["p0"] = Period2AdData();

	// Switch to rewind; place the downloader position at ≤ 0 so the condition
	//   (mPlayRate < AAMP_RATE_PAUSE && mBasePeriodOffset <= 0)
	// is satisfied on the very first inner-loop iteration.
	mTestableStreamAbstractionAAMP_MPD->SetPlayRate(-2.0f);
	mTestableStreamAbstractionAAMP_MPD->SetBasePeriodOffset(-0.1);
	mTestableStreamAbstractionAAMP_MPD->SetBasePeriodId("p0");

	// DownloadsAreEnabled() call sequence:
	//   Call 1 – outer loop guard (iteration 1)    → true  (run inner loop)
	//   Call 2 – inner loop guard                  → true  (reach CDAI check,
	//                                                        WaitForCompletion fires,
	//                                                        break inner loop)
	//   After break: mIterPeriodIndex-- → -1 (rewind)
	//   Call 3 – outer loop guard (iteration 2)    → true  (SelectSourceOrAdPeriod
	//                                                        returns false immediately
	//                                                        because mIterPeriodIndex<0,
	//                                                        then CheckEndOfStream exits)
	int downloadsCounter = 0;
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([&downloadsCounter]() {
			return ++downloadsCounter <= 3;
		});
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBSessionManager()).WillRepeatedly(Return(nullptr));

	g_mockAampTrackWorkerManager = std::make_shared<StrictMock<aamp::MockAampTrackWorkerManager>>();
	EXPECT_CALL(*g_mockAampTrackWorkerManager, WaitForCompletionWithTimeout(_, _))
		.Times(testing::AtLeast(1));

	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();

	g_mockAampTrackWorkerManager.reset();
	g_mockAampTimeBasedBufferManager.reset();
}

/**
 * @brief Verifies that FetcherLoop calls WaitForCompletionWithTimeout() before
 *        breaking out of the inner loop when the ad period duration is exhausted
 *        (filled=true, mBasePeriodOffset > period duration) with CDAI state
 *        IN_ADBREAK_AD_PLAYING during live forward play.
 */
TEST_F(FetcherLoopTests, CDAI_LiveForwardPlayPeriodComplete_WaitsForWorkers)
{
	// mLiveManifest is type="dynamic" — two periods p0 (0–30 s) and p1 (30 s+).
	// Seek to 10 s to land inside p0, so mBasePeriodId="p0" and
	// mCurrentPeriodIdx=0 after Init.  A eTUNETYPE_NEW_NORMAL on a live manifest
	// would jump to the live edge (p1) instead, conflicting with the "p0" state
	// we configure below and causing SelectSourceOrAdPeriod to reset the offset.
	std::string fragmentUrl = std::string(TEST_BASE_URL) + std::string("video_p0_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.WillRepeatedly(Return(true));

	AAMPStatusType status = InitializeMPD(mLiveManifest, eTUNETYPE_SEEK, 10.0, AAMP_NORMAL_PLAY_RATE);
	ASSERT_EQ(status, eAAMPSTATUS_OK);

	// Prevent AdvanceTrack from being called by making the time-based buffer
	// report full, so the inner loop reaches the CDAI check without downloading.
	g_mockAampTimeBasedBufferManager =
		std::make_shared<NiceMock<aamp::MockAampTimeBasedBufferManager>>();
	ON_CALL(*g_mockAampTimeBasedBufferManager, IsFull()).WillByDefault(Return(true));

	// Set CDAI state: inside an ad break, the ad is actively playing.
	auto cdaiObj = mTestableStreamAbstractionAAMP_MPD->GetCDAIObject();
	cdaiObj->mAdState = AdState::IN_ADBREAK_AD_PLAYING;

	// Mark period p0 as fully filled with a 30-second ad (30 000 ms).
	// Condition fired:
	//   curPeriod.filled (true) && curPeriod.duration (30000) <= 30.1*1000 (30100)
	cdaiObj->mPeriodMap["p0"] = Period2AdData(true /*filled*/, "p0", 30000 /*ms*/, {});

	// Downloader position is 100 ms past the end of the ad period.
	mTestableStreamAbstractionAAMP_MPD->SetBasePeriodOffset(30.1);
	mTestableStreamAbstractionAAMP_MPD->SetBasePeriodId("p0");

	// DownloadsAreEnabled() call sequence:
	//   Call 1 – outer loop guard (iteration 1)         → true  (run inner loop)
	//   Call 2 – inner loop guard                       → true  (reach CDAI check)
	//   Call 3 – outer loop guard (iteration 2, after   → false (exit cleanly before
	//             mIterPeriodIndex++ makes it 1 and           SelectSourceOrAdPeriod
	//             SelectSourceOrAdPeriod would try a          attempts a period change)
	//             live period change with IN_ADBREAK state)
	int downloadCallCount = 0;
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([&downloadCallCount]() {
			return ++downloadCallCount <= 2;
		});
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetTSBSessionManager()).WillRepeatedly(Return(nullptr));

	g_mockAampTrackWorkerManager = std::make_shared<StrictMock<aamp::MockAampTrackWorkerManager>>();
	EXPECT_CALL(*g_mockAampTrackWorkerManager, WaitForCompletionWithTimeout(_, _))
		.Times(testing::AtLeast(1));

	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();

	g_mockAampTrackWorkerManager.reset();
	g_mockAampTimeBasedBufferManager.reset();
}

/*
 * PushNextFragment() must not throw when a Representation has no
 * SegmentTemplate/SegmentBase/SegmentList and no Representation-level <BaseURL>,
 * for any media type.
 *
 * Each test initializes a normal SegmentTemplate stream (kNoSegmentInfoBaseManifest),
 * then uses PushNextFragmentWithoutSegmentInfo() to point one track at a
 * Representation from kNoSegmentInfoAltManifest and reach that branch.
 */
namespace
{
/* Base stream: video + subtitle, both SegmentTemplate (known-good init path). */
const char *kNoSegmentInfoBaseManifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-live:2011" type="static" mediaPresentationDuration="PT15M0.0S" minBufferTime="PT4.0S">
	<Period id="0" start="PT0.0S">
		<AdaptationSet id="0" contentType="video" segmentAlignment="true" bitstreamSwitching="true" lang="und">
			<Representation id="0" mimeType="video/mp4" codecs="avc1.4d4028" bandwidth="5000000" width="1920" height="1080" frameRate="25/1">
				<SegmentTemplate timescale="12800" initialization="dash/1080p_init.m4s" media="dash/1080p_$Number%03d$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="25600" r="449" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="12" contentType="text" segmentAlignment="true" lang="ger">
			<Role schemeIdUri="urn:mpeg:dash:role:2011" value="caption"/>
			<Representation id="Germany TTML captions" mimeType="application/mp4" codecs="stpp" bandwidth="400">
				<SegmentTemplate timescale="48000" media="dash/ttml_de_$Number%03d$.mp4" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="96000" r="449" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
</MPD>
)";

/*
 * Representations with no segment info. AdaptationSet index:
 *  0: subtitle, BaseURL only at AdaptationSet level (Representation list empty)
 *  1: video,    no BaseURL anywhere
 *  2: subtitle, Representation-level BaseURL (sidecar file)
 *  3: video,    Representation-level BaseURL
 */
const char *kNoSegmentInfoAltManifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-live:2011" type="static" mediaPresentationDuration="PT15M0.0S" minBufferTime="PT4.0S">
	<Period id="0" start="PT0.0S">
		<AdaptationSet id="20" contentType="text" lang="eng">
			<BaseURL>subs/</BaseURL>
			<Representation id="sub-no-baseurl" mimeType="application/ttml+xml" bandwidth="400"/>
		</AdaptationSet>
		<AdaptationSet id="21" contentType="video">
			<Representation id="video-no-baseurl" mimeType="video/mp4" codecs="avc1.4d4028" bandwidth="5000000" width="1920" height="1080"/>
		</AdaptationSet>
		<AdaptationSet id="22" contentType="text" lang="eng">
			<Representation id="sub-sidecar" mimeType="application/ttml+xml" bandwidth="400">
				<BaseURL>subs/eng.ttml</BaseURL>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="23" contentType="video">
			<Representation id="video-baseurl" mimeType="video/mp4" codecs="avc1.4d4028" bandwidth="5000000" width="1920" height="1080">
				<BaseURL>video/1080p.mp4</BaseURL>
			</Representation>
		</AdaptationSet>
	</Period>
</MPD>
)";
} // namespace

/**
 * @brief Subtitle Representation without segment info and without a
 * Representation-level BaseURL must not throw; track is not marked EOS.
 */
TEST_F(FetcherLoopTests, PushNextFragment_NoSegmentInfo_SubtitleWithoutRepresentationBaseUrl_NoThrow)
{
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _))
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));
	/* Read during subtitle track selection; not in this fixture's defaults. */
	mBoolConfigSettings[eAAMPConfig_GstSubtecEnabled] = false;
	ASSERT_EQ(InitializeMPD(kNoSegmentInfoBaseManifest), eAAMPSTATUS_OK);
	EXPECT_FALSE(PushNextFragmentWithoutSegmentInfo(kNoSegmentInfoAltManifest, eTRACK_SUBTITLE, eMEDIATYPE_SUBTITLE, 0, 0, eCURLINSTANCE_SUBTITLE));
}

/**
 * @brief Video Representation without segment info and without a
 * Representation-level BaseURL must not throw.
 */
TEST_F(FetcherLoopTests, PushNextFragment_NoSegmentInfo_VideoWithoutRepresentationBaseUrl_NoThrow)
{
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _))
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));
	/* Read during subtitle track selection; not in this fixture's defaults. */
	mBoolConfigSettings[eAAMPConfig_GstSubtecEnabled] = false;
	ASSERT_EQ(InitializeMPD(kNoSegmentInfoBaseManifest), eAAMPSTATUS_OK);
	EXPECT_FALSE(PushNextFragmentWithoutSegmentInfo(kNoSegmentInfoAltManifest, eTRACK_VIDEO, eMEDIATYPE_VIDEO, 1, 0, eCURLINSTANCE_VIDEO));
}

/**
 * @brief Regression guard: a sidecar subtitle (Representation-level BaseURL, no
 * segment info) is still marked EOS.
 */
TEST_F(FetcherLoopTests, PushNextFragment_NoSegmentInfo_SubtitleWithRepresentationBaseUrl_SetsEos)
{
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _))
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));
	/* Read during subtitle track selection; not in this fixture's defaults. */
	mBoolConfigSettings[eAAMPConfig_GstSubtecEnabled] = false;
	ASSERT_EQ(InitializeMPD(kNoSegmentInfoBaseManifest), eAAMPSTATUS_OK);
	EXPECT_TRUE(PushNextFragmentWithoutSegmentInfo(kNoSegmentInfoAltManifest, eTRACK_SUBTITLE, eMEDIATYPE_SUBTITLE, 2, 1, eCURLINSTANCE_SUBTITLE));
}

/**
 * @brief Regression guard: a non-subtitle Representation with only a BaseURL is an
 * unsupported format; it is not marked EOS.
 */
TEST_F(FetcherLoopTests, PushNextFragment_NoSegmentInfo_VideoWithRepresentationBaseUrl_NotEos)
{
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _))
		.Times(AnyNumber())
		.WillRepeatedly(Return(true));
	/* Read during subtitle track selection; not in this fixture's defaults. */
	mBoolConfigSettings[eAAMPConfig_GstSubtecEnabled] = false;
	ASSERT_EQ(InitializeMPD(kNoSegmentInfoBaseManifest), eAAMPSTATUS_OK);
	EXPECT_FALSE(PushNextFragmentWithoutSegmentInfo(kNoSegmentInfoAltManifest, eTRACK_VIDEO, eMEDIATYPE_VIDEO, 3, 1, eCURLINSTANCE_VIDEO));
}

// ===========================================================================
// End of period: which tracks gate the exit and how EOS is marked
// ===========================================================================

// Declared in FakeAampTrackWorkerManager.cpp - called with the media type of every
// job submitted to a track worker, after the job has run.
extern std::function<void(AampMediaType)> g_submitJobObserver;

namespace
{
/* Number of DownloadsAreEnabled() calls the bounded FetcherLoop tests allow before
 * the mock reports downloads disabled, so a regression ends the loop instead of hanging it. */
constexpr int kFetcherLoopDownloadsBudget = 400;

/* Two-period VOD with audio and subtitle adaptation sets and no video adaptation set.
 * Period durations are explicit because AAMP derives them from the video adaptation set otherwise. */
const char *kAudioSubtitleVodManifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-live:2011" type="static" minBufferTime="PT4.0S" maxSegmentDuration="PT2S">
	<Period id="p0" start="PT0S" duration="PT30S">
		<AdaptationSet id="1" contentType="audio" lang="eng">
			<Representation id="0" mimeType="audio/mp4" codecs="mp4a.40.2" bandwidth="96000">
				<SegmentTemplate timescale="2500" initialization="audio_p0_init.mp4" media="audio_p0_$Number$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="5000" r="14"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="2" contentType="text" lang="eng">
			<Representation id="0" mimeType="application/mp4" codecs="stpp" bandwidth="400">
				<SegmentTemplate timescale="2500" initialization="sub_p0_init.mp4" media="sub_p0_$Number$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="5000" r="14"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
	<Period id="p1" start="PT30S" duration="PT30S">
		<AdaptationSet id="1" contentType="audio" lang="eng">
			<Representation id="0" mimeType="audio/mp4" codecs="mp4a.40.2" bandwidth="96000">
				<SegmentTemplate timescale="2500" initialization="audio_p1_init.mp4" media="audio_p1_$Number$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="5000" r="14"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="2" contentType="text" lang="eng">
			<Representation id="0" mimeType="application/mp4" codecs="stpp" bandwidth="400">
				<SegmentTemplate timescale="2500" initialization="sub_p1_init.mp4" media="sub_p1_$Number$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="5000" r="14"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
</MPD>
)";

/* Same two-period A/V shape as mAVVodManifest, but period 0 audio has far more segments
 * than period 0 video, so audio is still downloading when video has reached EOS. */
const char *kAudioLagsVideoVodManifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-live:2011" type="static" minBufferTime="PT4.0S" maxSegmentDuration="PT2S">
	<Period id="p0" start="PT0S">
		<AdaptationSet id="0" contentType="video">
			<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="video_p0_init.mp4" media="video_p0_$Number$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="5000" r="14"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="1" contentType="audio" lang="eng">
			<Representation id="0" mimeType="audio/mp4" codecs="mp4a.40.2" bandwidth="96000">
				<SegmentTemplate timescale="2500" initialization="audio_p0_init.mp4" media="audio_p0_$Number$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="5000" r="999"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
	<Period id="p1" start="PT30S">
		<AdaptationSet id="0" contentType="video">
			<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="2500" initialization="video_p1_init.mp4" media="video_p1_$Number$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="5000" r="14"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
		<AdaptationSet id="1" contentType="audio" lang="eng">
			<Representation id="0" mimeType="audio/mp4" codecs="mp4a.40.2" bandwidth="96000">
				<SegmentTemplate timescale="2500" initialization="audio_p1_init.mp4" media="audio_p1_$Number$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="5000" r="14"/>
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
</MPD>
)";

/* Counts DownloadsAreEnabled() calls and reports downloads disabled once the budget is spent.
 * Atomic because the subtitle injector and buffer monitor threads may also call it. */
struct DownloadsBudget
{
	std::atomic<int> calls{0};

	bool Allow()
	{
		return ++calls <= kFetcherLoopDownloadsBudget;
	}

	bool Exhausted() const
	{
		return calls > kFetcherLoopDownloadsBudget;
	}
};

/* Clears the SubmitJob observer when a test ends, including on an early ASSERT return,
 * so the observer never outlives the locals it captures. */
struct SubmitJobObserverGuard
{
	~SubmitJobObserverGuard()
	{
		g_submitJobObserver = nullptr;
	}
};
} // namespace

/**
 * @brief FetcherLoop leaves the last period when the active tracks are at EOS, with audio and subtitle active and no video.
 *
 * Oracle: the loop completes and audio gets its EOS mark. Subtitle never gates the exit.
 */
TEST_F(FetcherLoopTests, FetcherLoop_VodAudioAndSubtitleWithoutVideo_LeavesLastPeriodAndMarksAudioEos)
{
	/* Read during subtitle track selection; not in this fixture's defaults. */
	mBoolConfigSettings[eAAMPConfig_GstSubtecEnabled] = false;
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));

	ASSERT_EQ(InitializeMPD(kAudioSubtitleVodManifest), eAAMPSTATUS_OK);

	// The shape under test: audio and subtitle active, video not
	ASSERT_NE(mTestableStreamAbstractionAAMP_MPD->GetMediaStreamContextAt(eMEDIATYPE_AUDIO), nullptr);
	MediaStreamContext *subtitleContext = mTestableStreamAbstractionAAMP_MPD->GetMediaStreamContextAt(eMEDIATYPE_SUBTITLE);
	ASSERT_NE(subtitleContext, nullptr);
	ASSERT_EQ(mTestableStreamAbstractionAAMP_MPD->GetMediaStreamContextAt(eMEDIATYPE_VIDEO), nullptr);
	// Entering period 1 starts the subtitle injector; keep its buffer monitor thread out of the test
	subtitleContext->SetMonitorBufferDisabled(true);

	DownloadsBudget downloads;
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([&downloads]()
						{ return downloads.Allow(); });

	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();

	const bool budgetExhausted = downloads.Exhausted();
	const int currentPeriodIdx = mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx();
	const int iteratorPeriodIdx = mTestableStreamAbstractionAAMP_MPD->GetIteratorPeriodIdx();
	MediaTrack *audioTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_AUDIO);
	const bool audioEosReached = audioTrack && audioTrack->eosReached;
	// Joins the subtitle injector thread started by the period change
	mTestableStreamAbstractionAAMP_MPD->Stop(false);

	EXPECT_FALSE(budgetExhausted) << "FetcherLoop did not complete by itself";
	EXPECT_EQ(currentPeriodIdx, 1);
	EXPECT_EQ(iteratorPeriodIdx, 2);
	EXPECT_TRUE(audioEosReached);
}

/**
 * @brief FetcherLoop stays in a period while only one of the two active tracks has EOS.
 *
 * Oracle: the loop leaves a period only when every active audio/video track is at EOS.
 * Period 0 audio has more segments than the download budget can fetch, so video reaches
 * EOS first and the loop stays in period 0 until the budget ends it.
 */
TEST_F(FetcherLoopTests, FetcherLoop_VodOnlyVideoAtEos_StaysInPeriod)
{
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));

	ASSERT_EQ(InitializeMPD(kAudioLagsVideoVodManifest), eAAMPSTATUS_OK);

	DownloadsBudget downloads;
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([&downloads]()
						{ return downloads.Allow(); });

	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();

	// The loop ran until the budget ended it, not because the period was finished
	EXPECT_TRUE(downloads.Exhausted());
	MediaStreamContext *videoContext = mTestableStreamAbstractionAAMP_MPD->GetMediaStreamContextAt(eMEDIATYPE_VIDEO);
	MediaStreamContext *audioContext = mTestableStreamAbstractionAAMP_MPD->GetMediaStreamContextAt(eMEDIATYPE_AUDIO);
	ASSERT_NE(videoContext, nullptr);
	ASSERT_NE(audioContext, nullptr);
	// Precondition: video is done and audio is not, otherwise the test proves nothing
	EXPECT_TRUE(videoContext->eos);
	EXPECT_FALSE(audioContext->eos);
	EXPECT_EQ(mTestableStreamAbstractionAAMP_MPD->GetCurrentPeriodIdx(), 0);
}

/**
 * @brief Each track's EOS job is keyed on that track's own media type.
 *
 * Oracle: at the end of an A/V VOD period with parallel download enabled, audio's EOS job
 * is submitted with eMEDIATYPE_AUDIO and video's with eMEDIATYPE_VIDEO, once each.
 */
TEST_F(FetcherLoopTests, FetcherLoop_VodParallelDownload_EosJobKeyedOnTrackMediaType)
{
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	mBoolConfigSettings[eAAMPConfig_DashParallelFragDownload] = true;

	ASSERT_EQ(InitializeMPD(mAVVodManifest), eAAMPSTATUS_OK);

	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	MediaTrack *audioTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_AUDIO);
	ASSERT_NE(videoTrack, nullptr);
	ASSERT_NE(audioTrack, nullptr);

	// Each entry: media type the job was submitted with, track whose eosReached it set
	std::vector<std::pair<AampMediaType, AampMediaType>> eosJobs;
	bool videoWasEos = false;
	bool audioWasEos = false;
	SubmitJobObserverGuard observerGuard;
	g_submitJobObserver = [&](AampMediaType submittedType)
	{
		if (videoTrack->eosReached && !videoWasEos)
		{
			eosJobs.emplace_back(submittedType, eMEDIATYPE_VIDEO);
		}
		if (audioTrack->eosReached && !audioWasEos)
		{
			eosJobs.emplace_back(submittedType, eMEDIATYPE_AUDIO);
		}
		videoWasEos = videoTrack->eosReached;
		audioWasEos = audioTrack->eosReached;
	};

	DownloadsBudget downloads;
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([&downloads]()
						{ return downloads.Allow(); });

	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();

	EXPECT_FALSE(downloads.Exhausted()) << "FetcherLoop did not complete by itself";
	EXPECT_THAT(eosJobs, ::testing::UnorderedElementsAre(
							 std::make_pair(eMEDIATYPE_VIDEO, eMEDIATYPE_VIDEO),
							 std::make_pair(eMEDIATYPE_AUDIO, eMEDIATYPE_AUDIO)));
}

/**
 * @brief Without parallel download the EOS marks are applied inline, not via a worker.
 *
 * Oracle: at the end of an A/V VOD period with parallel download disabled, both tracks get
 * eosReached and no job is submitted to a track worker.
 */
TEST_F(FetcherLoopTests, FetcherLoop_VodSequentialDownload_EosMarkedWithoutWorker)
{
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(_, _, _, _, _, _, _, _, _))
		.WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLocalAAMPTsbInjection()).WillRepeatedly(Return(false));
	mBoolConfigSettings[eAAMPConfig_DashParallelFragDownload] = false;

	ASSERT_EQ(InitializeMPD(mAVVodManifest), eAAMPSTATUS_OK);

	SubmitJobObserverGuard observerGuard;
	int submittedJobs = 0;
	g_submitJobObserver = [&submittedJobs](AampMediaType)
	{
		submittedJobs++;
	};

	DownloadsBudget downloads;
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, DownloadsAreEnabled())
		.Times(AnyNumber())
		.WillRepeatedly([&downloads]()
						{ return downloads.Allow(); });

	mTestableStreamAbstractionAAMP_MPD->InvokeInitializeWorkers();
	mTestableStreamAbstractionAAMP_MPD->InvokeFetcherLoop();

	EXPECT_FALSE(downloads.Exhausted()) << "FetcherLoop did not complete by itself";
	EXPECT_EQ(submittedJobs, 0);
	MediaTrack *videoTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_VIDEO);
	MediaTrack *audioTrack = mTestableStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_AUDIO);
	ASSERT_NE(videoTrack, nullptr);
	ASSERT_NE(audioTrack, nullptr);
	EXPECT_TRUE(videoTrack->eosReached);
	EXPECT_TRUE(audioTrack->eosReached);
}
