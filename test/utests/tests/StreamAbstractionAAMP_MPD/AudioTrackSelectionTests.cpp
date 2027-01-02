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

using ::testing::_;
using ::testing::An;
using ::testing::AnyNumber;
using ::testing::DoAll;
using ::testing::Invoke;
using ::testing::NiceMock;
using ::testing::Return;
using ::testing::SetArgReferee;
using ::testing::StrictMock;
using ::testing::WithArgs;
using ::testing::WithoutArgs;

/**
 * @brief Functional tests common base class.
 */
class SelectAudioTrackTests : public ::testing::Test
{
protected:
	PrivateInstanceAAMP *mPrivateInstanceAAMP;
	StreamAbstractionAAMP_MPD *mStreamAbstractionAAMP_MPD;
	CDAIObject *mCdaiObj;
	const char *mManifest;
	static constexpr const char *TEST_BASE_URL = "http://host/asset/";
	static constexpr const char *TEST_MANIFEST_URL = "http://host/asset/manifest.mpd";
	ManifestDownloadResponsePtr mResponse = MakeSharedManifestDownloadResponsePtr();
	using BoolConfigSettings = std::map<AAMPConfigSettingBool, bool>;

	/** @brief Boolean AAMP configuration settings. */
	const BoolConfigSettings mDefaultBoolConfigSettings =
	{
		{eAAMPConfig_EnableMediaProcessor, true},
		{eAAMPConfig_EnableCMCD, false},
		{eAAMPConfig_BulkTimedMetaReport, false},
		{eAAMPConfig_BulkTimedMetaReportLive, false},
		{eAAMPConfig_EnableSCTE35PresentationTime, false},
		{eAAMPConfig_EnableClientDai, false},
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
		{eAAMPConfig_DashParallelFragDownload, false},
		{eAAMPConfig_DisableATMOS, false},
		{eAAMPConfig_DisableEC3, false},
		{eAAMPConfig_DisableAC3, false},
		{eAAMPConfig_EnableLowLatencyDash, false},
		{eAAMPConfig_EnableIgnoreEosSmallFragment, false},
		{eAAMPConfig_EnablePTSReStamp, false},
		{eAAMPConfig_LocalTSBEnabled, false},
		{eAAMPConfig_EnableIFrameTrackExtract, false},
		{eAAMPConfig_SynthesizeIframeForVOD, false},
		{eAAMPConfig_useRialtoSink, false},
		{eAAMPConfig_useDirectRialto, false},
		{eAAMPConfig_UseMp4Demux, false},
		{eAAMPConfig_ProcessLicenseFromEAP, false},
	};

	BoolConfigSettings mBoolConfigSettings;

	void SetUp() override
	{
		if (gpGlobalConfig == nullptr)
		{
			gpGlobalConfig = new AampConfig();
		}

		mPrivateInstanceAAMP = new PrivateInstanceAAMP(gpGlobalConfig);

		g_mockAampConfig = std::make_shared<NiceMock<MockAampConfig>>();

		mPrivateInstanceAAMP->mIsDefaultOffset = true;

		g_mockPrivateInstanceAAMP = std::make_shared<NiceMock<MockPrivateInstanceAAMP>>();

		g_mockMediaStreamContext = std::make_shared<StrictMock<MockMediaStreamContext>>();

		g_mockAampMPDDownloader = std::make_shared<StrictMock<MockAampMPDDownloader>>();

		mStreamAbstractionAAMP_MPD = nullptr;

		mManifest = nullptr;
		mResponse = nullptr;
		mBoolConfigSettings = mDefaultBoolConfigSettings;
		mCdaiObj = nullptr;
	}

	void TearDown() override
	{
		if (mStreamAbstractionAAMP_MPD)
		{
			mPrivateInstanceAAMP->GetAampTrackWorkerManager()->RemoveWorkers();
			delete mStreamAbstractionAAMP_MPD;
			mStreamAbstractionAAMP_MPD = nullptr;
		}

		delete mPrivateInstanceAAMP;
		mPrivateInstanceAAMP = nullptr;

		delete mCdaiObj;
		mCdaiObj = nullptr;

		delete gpGlobalConfig;
		gpGlobalConfig = nullptr;

		g_mockAampConfig.reset();

		g_mockPrivateInstanceAAMP.reset();

		g_mockMediaStreamContext.reset();

		g_mockAampMPDDownloader.reset();

		mManifest = nullptr;
	}

public:
	void GetMPDFromManifest(ManifestDownloadResponsePtr response)
	{
		dash::mpd::MPD *mpd = nullptr;
		std::string manifestStr = std::string(response->mMPDDownloadResponse->mDownloadData.begin(), response->mMPDDownloadResponse->mDownloadData.end());

		xmlTextReaderPtr reader = xmlReaderForMemory((char *)manifestStr.c_str(), (int)manifestStr.length(), NULL, NULL, 0);
		if (reader != NULL)
		{
			if (xmlTextReaderRead(reader))
			{
				response->mRootNode = MPDProcessNode(&reader, TEST_MANIFEST_URL);
				if (response->mRootNode != NULL)
				{
					mpd = response->mRootNode->ToMPD();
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
		ManifestDownloadResponsePtr response = MakeSharedManifestDownloadResponsePtr();
		response->mMPDStatus = AAMPStatusType::eAAMPSTATUS_OK;
		response->mMPDDownloadResponse->iHttpRetValue = 200;
		response->mMPDDownloadResponse->sEffectiveUrl = std::string(TEST_MANIFEST_URL);
		response->mMPDDownloadResponse->mDownloadData.assign(mManifest, mManifest + strlen(mManifest));
		GetMPDFromManifest(response);
		mResponse = response;
		return response;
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
	AAMPStatusType InitializeMPD(const char *manifest, TuneType tuneType = TuneType::eTUNETYPE_NEW_NORMAL, double seekPos = 0.0, float rate = AAMP_NORMAL_PLAY_RATE)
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

		/* PrivateInstanceAAMP and the StreamAbstraction object should have the same rate. */
		mPrivateInstanceAAMP->rate = rate;
		/* Create MPD instance. */
		mStreamAbstractionAAMP_MPD = new StreamAbstractionAAMP_MPD(mPrivateInstanceAAMP, seekPos, rate);
		mCdaiObj = new CDAIObjectMPD(mPrivateInstanceAAMP);
		mStreamAbstractionAAMP_MPD->SetCDAIObject(mCdaiObj);

		mPrivateInstanceAAMP->SetManifestUrl(TEST_MANIFEST_URL);

		/* Initialize MPD. */
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, SetState(eSTATE_PREPARING, true));

		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState())
			.Times(AnyNumber())
			.WillRepeatedly(Return(eSTATE_PREPARING));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsLiveStream())
			.Times(AnyNumber())
			.WillRepeatedly(Return(false));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetLLDashChunkMode()).WillRepeatedly(Return(false));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, SetLLDashChunkMode(_));
		EXPECT_CALL(*g_mockAampMPDDownloader, GetManifest(_, _, _))
			.WillOnce(WithoutArgs(Invoke(this, &SelectAudioTrackTests::GetManifestForMPDDownloader)));

		status = mStreamAbstractionAAMP_MPD->Init(tuneType);
		return status;
	}
};

/**
 * @brief Test case to validate the correct audio track indices selection.
 * This test verifies that for a manifest containing a single audio track
 * with the 'opus' codec, the correct adaptation set and representation
 * indices are selected.
 */
TEST_F(SelectAudioTrackTests, ValidAudioIndicesTest)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	static const char *manifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-live:2011" type="static" mediaPresentationDuration="PT2M0.0S" minBufferTime="PT4.0S">
	<Period id="0" start="PT0.0S">
		<AdaptationSet id="3" contentType="audio">
			<Representation id="0" mimeType="audio/mp4" codecs="opus" bandwidth="64000" audioSamplingRate="48000">
				<SegmentTemplate timescale="48000" initialization="opus/audio_init.mp4" media="opus/audio_$Number$.mp3" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="96000" r="59" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
</MPD>
)";
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("opus/audio_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.WillOnce(Return(true));

	status = InitializeMPD(manifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	std::vector<AudioTrackInfo> aTracks;
	std::string aTrackIdx;
	int audioRepresentationIndex = -1;
	int audioAdaptationSetIndex = -1;
	std::vector<AudioTrackInfo> audioTracks = mStreamAbstractionAAMP_MPD->GetAvailableAudioTracks();

	EXPECT_EQ(audioTracks[0].codec, "opus");
	EXPECT_EQ(audioTracks[0].bandwidth, 64000);

	mStreamAbstractionAAMP_MPD->SelectAudioTrack(aTracks, aTrackIdx, audioRepresentationIndex, audioAdaptationSetIndex);
	EXPECT_EQ(audioRepresentationIndex, 0);
	EXPECT_EQ(audioAdaptationSetIndex, 0);
}

/**
 * @brief Test case to validate behavior when no audio tracks are present.
 * This test checks the behavior when the manifest contains
 * no audio tracks. It ensures that the audio track vector remains empty
 * and the adaptation set and representation indices stay at their initial
 * invalid values.
 */
TEST_F(SelectAudioTrackTests, NoAudioTracks)
{
	AAMPStatusType status;
	std::string fragmentUrl;
	static const char *manifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-live:2011" type="static" mediaPresentationDuration="PT2M0.0S" minBufferTime="PT4.0S">
	<Period id="0" start="PT0.0S">
		<AdaptationSet id="1" contentType="video">
			<Representation id="0" mimeType="video/mp4" codecs="avc1.640028" bandwidth="800000" width="640" height="360" frameRate="25">
				<SegmentTemplate timescale="12800" initialization="h264/video_init.mp4" media="h264/video_$Number$.m4s" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="25600" r="59" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
</MPD>
)";
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("h264/video_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.WillOnce(Return(true));
	status = InitializeMPD(manifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	std::vector<AudioTrackInfo> aTracks;
	std::string aTrackIdx;
	int audioRepresentationIndex = -1;
	int audioAdaptationSetIndex = -1;

	mStreamAbstractionAAMP_MPD->SelectAudioTrack(aTracks, aTrackIdx, audioRepresentationIndex, audioAdaptationSetIndex);
	EXPECT_TRUE(aTracks.empty());
	EXPECT_EQ(audioRepresentationIndex, -1);
	EXPECT_EQ(audioAdaptationSetIndex, -1);
}

/**
 * @brief Test case to validate selection of multiple audio tracks.
 * This test verifies manifest containing multiple audio tracks are parsed properly.
 */
TEST_F(SelectAudioTrackTests, MultipleAudioTracks)
{
	std::string fragmentUrl;
	AAMPStatusType status;
	static const char *manifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-live:2011" type="static" mediaPresentationDuration="PT2M0.0S" minBufferTime="PT4.0S">
	<Period id="0" start="PT0.0S">
		<AdaptationSet id="3" contentType="audio">
			<Representation id="0" mimeType="audio/mp4" codecs="aac" bandwidth="64000" audioSamplingRate="48000">
				<SegmentTemplate timescale="48000" initialization="aac/audio_init.mp4" media="aac/audio_$Number$.mp3" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="96000" r="59" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
			<Representation id="1" mimeType="audio/mp4" codecs="opus" bandwidth="96000" audioSamplingRate="44100">
				<SegmentTemplate timescale="44100" initialization="opus/audio_init.mp4" media="opus/audio_$Number$.mp4" startNumber="1">
					<SegmentTimeline>
						<S t="0" d="88200" r="59" />
					</SegmentTimeline>
				</SegmentTemplate>
			</Representation>
		</AdaptationSet>
	</Period>
</MPD>
)";

	fragmentUrl = std::string(TEST_BASE_URL) + std::string("aac/audio_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.WillOnce(Return(true));

	status = InitializeMPD(manifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);
	std::vector<AudioTrackInfo> audioTracks = mStreamAbstractionAAMP_MPD->GetAvailableAudioTracks();
	bool hasOpus = false;
	bool hasAac = false;

	for (const auto &track : audioTracks)
	{
		if (track.codec == "opus")
		{
			hasOpus = true;
		}
		else if (track.codec == "aac")
		{
			hasAac = true;
		}
	}

	EXPECT_TRUE(hasOpus);
	EXPECT_TRUE(hasAac);
	std::vector<AudioTrackInfo> aTracks;
	std::string aTrackIdx;
	int audioRepresentationIndex = -1;
	int audioAdaptationSetIndex = -1;
	mStreamAbstractionAAMP_MPD->SelectAudioTrack(aTracks, aTrackIdx, audioRepresentationIndex, audioAdaptationSetIndex);
	EXPECT_EQ(audioRepresentationIndex, 0);
	EXPECT_EQ(audioAdaptationSetIndex, 0);
}

/**
 * @brief Test case to validate parsing and selection of AC-4 codec.
 * This test checks that the SelectAudioTrack correctly identifies and selects
 * an audio track with the 'ac-4' codec from the manifest.
 */
TEST_F(SelectAudioTrackTests, ParsesAC4CodecTest)
{
	AAMPStatusType status;
	std::string fragmentUrl;
	static const char *manifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-live:2011" type="static" mediaPresentationDuration="PT2M0.0S" minBufferTime="PT4.0S">
	<Period id="0" start="PT0.0S">
			<AdaptationSet id="3" contentType="audio">
					<Representation id="0" mimeType="audio/mp4" codecs="ac-4.02.01.00" bandwidth="64000" audioSamplingRate="48000">
							<SegmentTemplate timescale="48000" initialization="ac4/audio_init.mp4" media="ac4/audio_$Number$.mp4" startNumber="1">
									<SegmentTimeline>
											<S t="0" d="96000" r="59" />
									</SegmentTimeline>
							</SegmentTemplate>
					</Representation>
			</AdaptationSet>
	</Period>
</MPD>
)";
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("ac4/audio_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.WillOnce(Return(true));
	status = InitializeMPD(manifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);

	std::vector<AudioTrackInfo> audioTracks = mStreamAbstractionAAMP_MPD->GetAvailableAudioTracks();
	EXPECT_EQ(audioTracks.size(), 1);
	EXPECT_EQ(audioTracks[0].codec, "ac-4.02.01.00");
}

/**
 * @brief Verify DASH audio codec priority ordering.
 *
 * DASH selection must prefer AC4 over Atmos, EC3, AC3, and AAC. The
 * representations are intentionally listed in the reverse priority order so
 * the selected representation proves that codec priority is applied.
 */
TEST_F(SelectAudioTrackTests, PreferredAudioCodecPriorityFollowsDashSpec)
{
	static const char *manifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT2M0.0S" minBufferTime="PT4.0S">
	<Period id="0" start="PT0.0S">
		<AdaptationSet id="3" contentType="audio">
			<Representation id="aac" mimeType="audio/mp4" codecs="aac" bandwidth="64000">
				<SegmentTemplate timescale="48000" initialization="aac/audio_init.mp4" media="aac/audio_$Number$.mp4" startNumber="1"/>
			</Representation>
			<Representation id="ac3" mimeType="audio/mp4" codecs="ac-3" bandwidth="64000">
				<SegmentTemplate timescale="48000" initialization="ac3/audio_init.mp4" media="ac3/audio_$Number$.mp4" startNumber="1"/>
			</Representation>
			<Representation id="ec3" mimeType="audio/mp4" codecs="ec-3" bandwidth="64000">
				<SegmentTemplate timescale="48000" initialization="ec3/audio_init.mp4" media="ec3/audio_$Number$.mp4" startNumber="1"/>
			</Representation>
			<Representation id="atmos" mimeType="audio/mp4" codecs="ec+3" bandwidth="64000">
				<SegmentTemplate timescale="48000" initialization="atmos/audio_init.mp4" media="atmos/audio_$Number$.mp4" startNumber="1"/>
			</Representation>
			<Representation id="ac4" mimeType="audio/mp4" codecs="ac-4.02.01.00" bandwidth="64000">
				<SegmentTemplate timescale="48000" initialization="ac4/audio_init.mp4" media="ac4/audio_$Number$.mp4" startNumber="1"/>
			</Representation>
		</AdaptationSet>
	</Period>
</MPD>
)";

	const std::string fragmentUrl = std::string(TEST_BASE_URL) + "ac4/audio_init.mp4";
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.WillOnce(Return(true));

	ASSERT_EQ(InitializeMPD(manifest), eAAMPSTATUS_OK);

	std::vector<AudioTrackInfo> audioTracks;
	std::string audioTrackIndex;
	int audioAdaptationSetIndex = -1;
	int audioRepresentationIndex = -1;
	mStreamAbstractionAAMP_MPD->SelectAudioTrack(audioTracks, audioTrackIndex,
		audioAdaptationSetIndex, audioRepresentationIndex);

	EXPECT_EQ(audioAdaptationSetIndex, 0);
	EXPECT_EQ(audioRepresentationIndex, 4);
}

TEST_F(SelectAudioTrackTests, MultiAudio)
{
	AAMPStatusType status;
	std::string fragmentUrl;
	static const char *manifest =
R"(<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-live:2011" type="static" mediaPresentationDuration="PT2M0.0S" minBufferTime="PT4.0S">
  <Period id="0" start="PT0.0S">
	<AdaptationSet id="0" contentType="audio">
	  <Representation id="0" mimeType="audio/mp4" codecs="mp4a.40.2" bandwidth="64000" audioSamplingRate="48000">
		<SegmentTemplate timescale="48000" initialization="aac/audio_init.mp4" media="aac/audio_$Number$.mp4" startNumber="1">
		  <SegmentTimeline>
			<S t="0" d="96000" r="59"/>
		  </SegmentTimeline>
		</SegmentTemplate>
	  </Representation>
	</AdaptationSet>
	<AdaptationSet id="1" contentType="audio">
	  <Representation id="1" mimeType="audio/mp4" codecs="ac-3" bandwidth="64000" audioSamplingRate="48000">
		<SegmentTemplate timescale="48000" initialization="ac3/audio_init.mp4" media="ac3/audio_$Number$.mp4" startNumber="1">
		  <SegmentTimeline>
			<S t="0" d="96000" r="59"/>
		  </SegmentTimeline>
		</SegmentTemplate>
	  </Representation>
	</AdaptationSet>
	<AdaptationSet id="2" contentType="audio">
	  <Representation id="2" mimeType="audio/mp4" codecs="ec-3" bandwidth="64000" audioSamplingRate="48000">
		<SegmentTemplate timescale="48000" initialization="ec3/audio_init.mp4" media="ec3/audio_$Number$.mp4" startNumber="1">
		  <SegmentTimeline>
			<S t="0" d="96000" r="59"/>
		  </SegmentTimeline>
		</SegmentTemplate>
	  </Representation>
	</AdaptationSet>
	<AdaptationSet id="3" contentType="audio">
	  <Representation id="3" mimeType="audio/mp4" codecs="ec+3" bandwidth="64000" audioSamplingRate="48000">
		<SegmentTemplate timescale="48000" initialization="atmos/audio_init.mp4" media="atmos/audio_$Number$.mp4" startNumber="1">
		  <SegmentTimeline>
			<S t="0" d="96000" r="59"/>
		  </SegmentTimeline>
		</SegmentTemplate>
	  </Representation>
	</AdaptationSet>
	<AdaptationSet id="4" contentType="audio">
	  <Representation id="4" mimeType="audio/mp4" codecs="ac-4.02.01.00" bandwidth="64000" audioSamplingRate="48000">
		<SegmentTemplate timescale="48000" initialization="ac4/audio_init.mp4" media="ac4/audio_$Number$.mp4" startNumber="1">
		  <SegmentTimeline>
			<S t="0" d="96000" r="59"/>
		  </SegmentTimeline>
		</SegmentTemplate>
	  </Representation>
	</AdaptationSet>
  </Period>
</MPD>)";
	fragmentUrl = std::string(TEST_BASE_URL) + std::string("ac4/audio_init.mp4");
	EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(fragmentUrl, _, _, _, _, true, _, _, _))
		.WillOnce(Return(true));
	status = InitializeMPD(manifest);
	EXPECT_EQ(status, eAAMPSTATUS_OK);
	
	std::vector<AudioTrackInfo> audioTracks = mStreamAbstractionAAMP_MPD->GetAvailableAudioTracks();
	EXPECT_EQ(audioTracks.size(), 5);
	const char *expected_codec[5] =
	{
		"mp4a.40.2",
		"ac-3",
		"ec-3",
		"ec+3",
		"ac-4.02.01.00"
	};
	for( int i=0; i<audioTracks.size(); i++ )
	{
		EXPECT_EQ( audioTracks[i].codec, expected_codec[i] );
	}
}

/**
 * @brief Fixture for the audio description (AD) selection tests.
 *
 * The manifest has two English audio AdaptationSets (same codec, same language) that score the same on
 * language and role, so only the AD handling in GetBestAudioTrackByLanguage() tells them apart:
 *  - "ad": Accessibility description (when adAccessibility is true) and roles dub + alternate
 *  - "normal": role dub
 */
class AudioDescriptionSelectionTests : public SelectAudioTrackTests
{
protected:
	static std::string AudioSet(int id, const std::string &dir, const std::string &roles, const std::string &accessibility)
	{
		return "<AdaptationSet id=\"" + std::to_string(id) + "\" contentType=\"audio\" lang=\"eng\">"
			+ accessibility
			+ roles
			+ "<Representation id=\"" + std::to_string(id) + "\" mimeType=\"audio/mp4\" codecs=\"mp4a.40.2\" bandwidth=\"64000\" audioSamplingRate=\"48000\">"
			+ "<SegmentTemplate timescale=\"48000\" initialization=\"" + dir + "/audio_init.mp4\" media=\"" + dir + "/audio_$Number$.mp4\" startNumber=\"1\">"
			+ "<SegmentTimeline><S t=\"0\" d=\"96000\" r=\"59\"/></SegmentTimeline></SegmentTemplate></Representation></AdaptationSet>";
	}

	static std::string Accessibility(const std::string &scheme, const std::string &value)
	{
		return "<Accessibility schemeIdUri=\"" + scheme + "\" value=\"" + value + "\"/>";
	}

	static std::string Role(const std::string &value)
	{
		return "<Role schemeIdUri=\"urn:mpeg:dash:role:2011\" value=\"" + value + "\"/>";
	}

	/**
	 * @brief Play a manifest with two English audio sets and check which one is selected.
	 *
	 * @param[in] first First AdaptationSet in the manifest (index 0)
	 * @param[in] second Second AdaptationSet in the manifest (index 1)
	 * @param[in] expectedIdx Index of the AdaptationSet expected to be selected
	 * @param[in] expectedDir Directory of the initialization fragment of the expected AdaptationSet
	 */
	void SelectAndVerify(const std::string &first, const std::string &second, int expectedIdx, const std::string &expectedDir)
	{
		mMpd = "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
			"<MPD xmlns=\"urn:mpeg:dash:schema:mpd:2011\" profiles=\"urn:mpeg:dash:profile:isoff-live:2011\" type=\"static\" mediaPresentationDuration=\"PT2M0.0S\" minBufferTime=\"PT4.0S\">"
			"<Period id=\"0\" start=\"PT0.0S\">" + first + second + "</Period></MPD>";
		if (mPrivateInstanceAAMP->preferredLanguagesList.empty())
		{
			mPrivateInstanceAAMP->preferredLanguagesList.push_back("eng");
		}

		EXPECT_CALL(*g_mockMediaStreamContext, CacheFragment(std::string(TEST_BASE_URL) + expectedDir + "/audio_init.mp4", _, _, _, _, true, _, _, _))
			.WillOnce(Return(true));
		EXPECT_EQ(InitializeMPD(mMpd.c_str()), eAAMPSTATUS_OK);

		MediaStreamContext *track = static_cast<MediaStreamContext *>(mStreamAbstractionAAMP_MPD->GetMediaTrack(eTRACK_AUDIO));
		ASSERT_NE(track, nullptr);
		EXPECT_EQ(track->adaptationSetIdx, expectedIdx);
	}

	const std::string mAdFirst = AudioSet(1, "ad", Role("dub") + Role("alternate"), Accessibility("urn:mpeg:dash:role:2011", "description"));
	const std::string mNormal = AudioSet(2, "normal", Role("dub"), "");
	std::string mMpd; /**< Manifest storage, InitializeMPD() keeps a pointer to it. */
};

/**
 * @brief AD listed first, preference is eng + dub (AD OFF), AD not requested: the normal track must win the tie
 */
TEST_F(AudioDescriptionSelectionTests, AdNotRequestedRenditionDub)
{
	mPrivateInstanceAAMP->preferredRenditionString = "dub";
	SelectAndVerify(mAdFirst, mNormal, 1, "normal");
}

/**
 * @brief AD listed first, preference is eng + main (tune preference, no "main" role in the manifest):
 * the normal track must win the tie
 */
TEST_F(AudioDescriptionSelectionTests, AdNotRequestedRenditionMain)
{
	mPrivateInstanceAAMP->preferredRenditionString = "main";
	SelectAndVerify(mAdFirst, mNormal, 1, "normal");
}

/**
 * @brief AD listed first, no preference other than language: the normal track must win the tie
 */
TEST_F(AudioDescriptionSelectionTests, AdNotRequestedLanguageOnly)
{
	SelectAndVerify(mAdFirst, mNormal, 1, "normal");
}

/**
 * @brief AD requested only with the Accessibility description node (no alternate rendition, no type): the AD track must be selected
 */
TEST_F(AudioDescriptionSelectionTests, AdRequestedByAccessibility)
{
	mPrivateInstanceAAMP->preferredRenditionString = "dub";
	mPrivateInstanceAAMP->preferredAudioAccessibilityNode.setAccessibilityData("urn:mpeg:dash:role:2011", std::string("description"));
	SelectAndVerify(mAdFirst, mNormal, 0, "ad");
}

/**
 * @brief AD requested by accessibility type, AD listed second: the AD track must still be selected
 */
TEST_F(AudioDescriptionSelectionTests, AdRequestedByTypeListedSecond)
{
	mPrivateInstanceAAMP->preferredTypeString = "description";
	SelectAndVerify(mNormal, mAdFirst, 1, "ad");
}

/**
 * @brief AD requested by role alternate: the AD track must be selected
 */
TEST_F(AudioDescriptionSelectionTests, AdRequestedByRoleAlternate)
{
	mPrivateInstanceAAMP->preferredRenditionString = "alternate";
	SelectAndVerify(mAdFirst, mNormal, 0, "ad");
}

/**
 * @brief A track with role alternate but without Accessibility description is not audio description,
 * so it must not be penalised and the first track (listed first) wins the tie
 */
TEST_F(AudioDescriptionSelectionTests, AlternateRoleWithoutDescriptionNotPenalised)
{
	mPrivateInstanceAAMP->preferredRenditionString = "dub";
	const std::string alternateTrack = AudioSet(1, "alternate", Role("dub") + Role("alternate"), "");
	SelectAndVerify(alternateTrack, mNormal, 0, "alternate");
}

/**
 * @brief Accessibility nodes that are not role description (other value or other scheme) do not
 * identify audio description, so the first track must not be penalised
 */
TEST_F(AudioDescriptionSelectionTests, OtherAccessibilityNotPenalised)
{
	mPrivateInstanceAAMP->preferredRenditionString = "dub";
	SelectAndVerify(AudioSet(1, "sign", Role("dub"), Accessibility("urn:mpeg:dash:role:2011", "sign")), mNormal, 0, "sign");
}

TEST_F(AudioDescriptionSelectionTests, DescriptionInOtherSchemeNotPenalised)
{
	mPrivateInstanceAAMP->preferredRenditionString = "dub";
	SelectAndVerify(AudioSet(1, "other", Role("dub"), Accessibility("urn:other:scheme", "description")), mNormal, 0, "other");
}

/**
 * @brief A preferred accessibility node that differs from the AD track's node is not a request for AD:
 * the AD track must still lose the tie
 */
TEST_F(AudioDescriptionSelectionTests, AdNotRequestedByDifferentAccessibilityNode)
{
	mPrivateInstanceAAMP->preferredRenditionString = "dub";
	mPrivateInstanceAAMP->preferredAudioAccessibilityNode.setAccessibilityData("urn:mpeg:dash:role:2011", std::string("sign"));
	SelectAndVerify(mAdFirst, mNormal, 1, "normal");
}

/**
 * @brief The penalty must not wrap around when the AD track score is lower than the penalty
 * (no preferred language matches, so both tracks only score the codec)
 */
TEST_F(AudioDescriptionSelectionTests, AdPenaltyDoesNotUnderflow)
{
	mPrivateInstanceAAMP->preferredLanguagesList.push_back("fra");
	SelectAndVerify(mAdFirst, mNormal, 1, "normal");
}
