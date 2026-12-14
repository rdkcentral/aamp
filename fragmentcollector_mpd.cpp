/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2018 RDK Management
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
 * @file fragmentcollector_mpd.cpp
 * @brief Fragment collector implementation of MPEG DASH
 */

#include "iso639map.h"
#include "fragmentcollector_mpd.h"
#include "AampStreamSinkManager.h"
#include "MediaStreamContext.h"
#include "priv_aamp.h"
#include "AampDRMLicManager.h"
#include "AampConstants.h"
#include "SubtecFactory.hpp"
#include "isobmffprocessor.h"
#include <stdlib.h>
#include <string.h>
#include "_base64.h"
#include <signal.h>
#include <assert.h>
#include <unistd.h>
#include <set>
#include <iomanip>
#include <ctime>
#include <inttypes.h>
#include <libxml/xmlreader.h>
#include <math.h>
#include <cmath> // For double abs(double)
#include <algorithm>
#include <cctype>
#include <tuple>
#include <regex>
#include "AampCacheHandler.h"
#include "AampUtils.h"
#include "AampMPDUtils.h"
#include <chrono>
#include "AampTSBSessionManager.h"
#include "AampVodStitcher.h"
#include "AampTelemetry2.hpp"
#include "MediaSegmentDownloadJob.hpp"
//#define DEBUG_TIMELINE
#include "PlayerCCManager.h"

/**
 * @addtogroup AAMP_COMMON_TYPES
 */
#define SEGMENT_COUNT_FOR_ABR_CHECK 5
#define TIMELINE_START_RESET_DIFF 4000000000
#define MIN_TSB_BUFFER_DEPTH 6 //6 seconds from 4.3.3.2.2 in https://dashif.org/docs/DASH-IF-IOP-v4.2-clean.htm
#define VSS_DASH_EARLY_AVAILABLE_PERIOD_PREFIX "vss-"
#define FOG_INSERTED_PERIOD_ID_PREFIX "FogPeriod"
#define INVALID_VOD_DURATION  (0)

/**
 * Macros for extended audio codec check as per ETSI-TS-103-420-V1.2.1
 */
#define SUPPLEMENTAL_PROPERTY_TAG "SupplementalProperty"
#define SCHEME_ID_URI_EC3_EXT_CODEC "tag:dolby.com,2018:dash:EC3_ExtensionType:2018"
#define EC3_EXT_VALUE_AUDIO_ATMOS "JOC"

/**
 * @class HeaderFetchParams
 * @brief Holds information regarding initialization fragment
 */
class HeaderFetchParams
{
public:
	HeaderFetchParams() : context(NULL), pMediaStreamContext(NULL), initialization(""), fragmentduration(0),
		isInitialization(false), discontinuity(false)
	{
	}
	HeaderFetchParams(const HeaderFetchParams&) = delete;
	HeaderFetchParams& operator=(const HeaderFetchParams&) = delete;
	class StreamAbstractionAAMP_MPD *context;
	class MediaStreamContext *pMediaStreamContext;
	string initialization;
	double fragmentduration;
	bool isInitialization;
	bool discontinuity;
};

/**
 * @class FragmentDownloadParams
 * @brief Holds data of fragment to be downloaded
 */
class FragmentDownloadParams
{
public:
	class StreamAbstractionAAMP_MPD *context;
	class MediaStreamContext *pMediaStreamContext;
	bool playingLastPeriod;
	long long lastPlaylistUpdateMS;
};

static bool IsIframeTrack(IAdaptationSet *adaptationSet);
static std::string NormalizeDASHTextFormat(std::string value);
static bool AddPreferredTextFormatScore(const std::string &format,
	const std::vector<std::string> &preferredFormats,
	unsigned long long &score);

/**
 * @brief Get the reason for ad reservation end.
 */
static constexpr const char* GetAdReservationEndReason(bool adFailed, bool adCancelled)
{
	constexpr const char* reasonMap[] =
	{
		"completed",
		"early_return",
		"error"
	};

	const size_t reasonIdx = adFailed ? 2 : (adCancelled ? 1 : 0);
	return reasonMap[reasonIdx];
}


/**
 * @brief StreamAbstractionAAMP_MPD Constructor
 */
StreamAbstractionAAMP_MPD::StreamAbstractionAAMP_MPD(class PrivateInstanceAAMP *aamp, double seek_pos, float rate, id3_callback_t id3Handler)
	: StreamAbstractionAAMP(aamp, std::move(id3Handler)),
	mLangList(), seekPosition(seek_pos), mPlayRate(rate), fragmentCollectorThreadID(),tsbReaderThreadID(),
	mpd(NULL), mCurrentPeriodIdx(0), mEndPosition(0), mIsLiveStream(true), mIsLiveManifest(true),mManifestDnldRespPtr(nullptr),mManifestUpdateHandleFlag(false), mUpdateManifestState(false),
	mStreamInfo(), mPrevStartTimeSeconds(0), mPrevLastSegurlMedia(""), mPrevLastSegurlOffset(0),
	mPeriodEndTime(0), mPeriodStartTime(0), mPeriodDuration(0), mMinUpdateDurationMs(DEFAULT_INTERVAL_BETWEEN_MPD_UPDATES_MS),
	mLastPlaylistDownloadTimeMs(0), mFirstPTS(0), mStartTimeOfFirstPTS(0), mAudioType(FORMAT_UNKNOWN),
	mPrevAdaptationSetCount(0), mBitrateIndexVector(), mProfileMaps(), mIsFogTSB(false),
	mCurrentPeriod(NULL), mBasePeriodId(""), mBasePeriodOffset(0), mCdaiObject(NULL), mLiveEndPosition(0), mCulledSeconds(0)
	,mAdPlayingFromCDN(false)
	,mPostRollAdPlaybackDone(false)
	,mMaxTSBBandwidth(0), mTSBDepth(0)
	,mVideoPosRemainder(0)
	,mPresentationOffsetDelay(0)
	,mUpdateStreamInfo(false)
	,mAvailabilityStartTime(0)
	,mFirstPeriodStartTime(0)
	,mDrmPrefs({{CLEARKEY_UUID, 1}, {WIDEVINE_UUID, 2}, {PLAYREADY_UUID, 3}})// Default values, may get changed due to config file
	,mCommonKeyDuration(0), mEarlyAvailablePeriodIds(), thumbnailtrack(), indexedTileInfo()
	,mMaxTracks(0)
	,mStreamLock()
	,mProfileCount(0)
	,mIterPeriodIndex(0), mNumberOfPeriods(0)
	,mSubtitleParser()
	,mMultiVideoAdaptationPresent(false)
	,prevTimeScale(0)
	,mMPDParseHelper(NULL)
	,mLowLatencyMode(false)
	,mABRMode(ABRMode::UNDEF)
	,mLastManifestFileSize(0)
	,mFirstVideoFragPTS(0)
	,mIsFcsRepresentation(false)
	,mFcsRepresentationId(-1)
	,mFcsSegments()
	,abortTsbReader(false)
	,mShortAdOffsetCalc(false)
	,mNextPts(0.0)
	,mVODSynthesisIframeActive(false)
	,mAudioSurplus(0)
	,mVideoSurplus(0)
	,mIsSegmentTimelineEnabled(false)
	,mSeekedInPeriod(false)
	,mIsFinalFirstPTS(false)
	,mMediaStreamContext{}
{
	this->aamp = aamp;
	if (aamp->mDRMLicenseManager)
	{
		AampDRMLicenseManager *licenseManager = aamp->mDRMLicenseManager;
		licenseManager->SetLicenseFetcher(this);
	}
	GetABRManager().clearProfiles();
	mLastPlaylistDownloadTimeMs = aamp_GetCurrentTimeMS();

	// setup DRM prefs from config
	int highestPref = 0;
	#if 0
	std::vector<std::string> values;
	if (gpGlobalConfig->getMatchingUnknownKeys("drm-preference.", values))
	{
		for(auto&& item : values)
		{
			int i = atoi(item.substr(item.find(".") + 1).c_str());
			mDrmPrefs[gpGlobalConfig->getUnknownValue(item)] = i;
			if (i > highestPref)
			{
				highestPref = i;
			}
		}
	}
	#endif

	// Get the highest number
	for (auto const& pair: mDrmPrefs)
	{
		if(pair.second > highestPref)
		{
			highestPref = pair.second;
		}
	}

	// Give preference based on GetPreferredDRM.
	switch (aamp->GetPreferredDRM())
	{
		case eDRM_WideVine:
		{
			AAMPLOG_INFO("DRM Selected: WideVine");
			mDrmPrefs[WIDEVINE_UUID] = highestPref+1;
		}
			break;

		case eDRM_ClearKey:
		{
			AAMPLOG_INFO("DRM Selected: ClearKey");
			mDrmPrefs[CLEARKEY_UUID] = highestPref+1;
		}
			break;

		case eDRM_PlayReady:
		default:
		{
			AAMPLOG_INFO("DRM Selected: PlayReady");
			mDrmPrefs[PLAYREADY_UUID] = highestPref+1;
		}
			break;
	}

	AAMPLOG_INFO("DRM prefs");
	for (auto const& pair: mDrmPrefs) {
		AAMPLOG_INFO("{ %s, %d }", pair.first.c_str(), pair.second);
	}

	trickplayMode = (mPlayRate != AAMP_NORMAL_PLAY_RATE);
}

/**
 * @brief Get Additional tag property value from any child node of MPD
 * @param nodePtr Pointer to MPD child node, Tag Name , Property Name,
 * 	  SchemeIdUri (if the property mapped against scheme Id , default value is empty)
 * @retval return the property name if found, if not found return empty string
 */
static bool IsAtmosAudio(const IMPDElement *nodePtr)
{
	bool isAtmos = false;

	if (!nodePtr){
		AAMPLOG_ERR("API Failed due to Invalid Arguments");
	}else{
		std::vector<INode*> childNodeList = nodePtr->GetAdditionalSubNodes();
		for (size_t j=0; j < childNodeList.size(); j++) {
			INode* childNode = childNodeList.at(j);
			const std::string& name = childNode->GetName();
			if (name == SUPPLEMENTAL_PROPERTY_TAG ) {
				if (childNode->HasAttribute("schemeIdUri")){
					const std::string& schemeIdUri = childNode->GetAttributeValue("schemeIdUri");
					if (schemeIdUri == SCHEME_ID_URI_EC3_EXT_CODEC ){
						if (childNode->HasAttribute("value")) {
							std::string value = childNode->GetAttributeValue("value");
							AAMPLOG_INFO("Received %s tag property value as %s ",
							SUPPLEMENTAL_PROPERTY_TAG, value.c_str());
							if (value == EC3_EXT_VALUE_AUDIO_ATMOS){
								isAtmos = true;
								break;
							}

						}
					}
					else
					{
						AAMPLOG_WARN("schemeIdUri is not equals to  SCHEME_ID_URI_EC3_EXT_CODEC ");  //CID:84346 - Null Returns
					}
				}
			}
		}
	}

	return isAtmos;
}

/**
 * @brief Get codec value from representation level
 * @param[out] codecValue - string value of codec as per manifest
 * @param[in] rep - representation node for atmos audio check
 * @retval audio type as per aamp code from string value
 */
static StreamOutputFormat getCodecType(string & codecValue, const IMPDElement *rep)
{
	StreamOutputFormat audioType = FORMAT_INVALID;
	if (codecValue == "ec+3")
	{
		audioType = FORMAT_AUDIO_ES_ATMOS;
	}
	else if ( codecValue.rfind("ac-4",0)==0 )
	{
		audioType = FORMAT_AUDIO_ES_AC4;
	}
	else if ((codecValue == "ac-3"))
	{
		audioType = FORMAT_AUDIO_ES_AC3;
	}
	else if ((codecValue == "ec-3"))
	{
		audioType = FORMAT_AUDIO_ES_EC3;
		/*
		* check whether ATMOS Flag is set as per ETSI TS 103 420
		*/
		if (IsAtmosAudio(rep))
		{
			AAMPLOG_INFO("Setting audio codec as FORMAT_AUDIO_ES_ATMOS as per ETSI TS 103 420");
			audioType = FORMAT_AUDIO_ES_ATMOS;
		}
	}
	else if( codecValue.find("vorbis") != std::string::npos )
	{
		//VORBIS is not supported in AudioFormatMap and also Middleware so treating it as UNKNOWN.
		audioType = FORMAT_UNKNOWN;
	}
	else if( codecValue == "opus" )
	{
		//OPUS is not supported in AudioFormatMap and also Middleware so treating it as UNKNOWN.
		audioType = FORMAT_UNKNOWN;
	}
	else if( codecValue == "aac" || codecValue.find("mp4") != std::string::npos )
	{
		audioType = FORMAT_AUDIO_ES_AAC;
	}
	return audioType;
}

/**
 * @brief Get representation index from preferred codec list
 * @retval whether track selected or not
 */
bool StreamAbstractionAAMP_MPD::GetPreferredCodecIndex(IAdaptationSet *adaptationSet, int &selectedRepIdx, StreamOutputFormat &selectedCodecType,
	uint32_t &selectedRepBandwidth, long &bestScore, bool disableEC3, bool disableATMOS, bool disableAC4, bool disableAC3, bool& disabled)
{
	bool isTrackSelected = false;
	if( aamp->preferredCodecList.size() > 0 )
	{
		selectedRepIdx = -1;
		if(adaptationSet != NULL)
		{
			long score = 0;
			const std::vector<IRepresentation *>& representation = adaptationSet->GetRepresentation();
			/* check for codec defined in Adaptation Set */
			const std::vector<string> adapCodecs = adaptationSet->GetCodecs();
			for (int representationIndex = 0; representationIndex < representation.size(); representationIndex++)
			{
				score = 0;
				const dash::mpd::IRepresentation *rep = representation.at(representationIndex);
				uint32_t bandwidth = rep->GetBandwidth();
				const std::vector<string> codecs = rep->GetCodecs();
				string codecValue="";

				/* check if Representation included codec */
				if(codecs.size())
				{
					codecValue=codecs.at(0);
				}
				else if(adapCodecs.size()) /* else check if Adaptation has codec defined */
				{
					codecValue = adapCodecs.at(0);
				}
				auto iter = std::find(aamp->preferredCodecList.begin(), aamp->preferredCodecList.end(), codecValue);
				if(iter != aamp->preferredCodecList.end())
				{  /* track is in preferred codec list */
					int distance = (int)std::distance(aamp->preferredCodecList.begin(),iter);
					score = ((aamp->preferredCodecList.size()-distance)) * AAMP_CODEC_SCORE; /* bonus for codec match */
				}
				StreamOutputFormat codecType = getCodecType(codecValue, rep);
				score += (uint32_t)codecType;
				if (((codecType == FORMAT_AUDIO_ES_ATMOS) && (disableATMOS || disableEC3)) || /*ATMOS audio disable by config */
					((codecType == FORMAT_AUDIO_ES_EC3) && disableEC3) || /* EC3 disable neglect it that case */
					((codecType == FORMAT_AUDIO_ES_AC4) && disableAC4) || /** Disable AC4 **/
					((codecType == FORMAT_AUDIO_ES_AC3) && disableAC3) ) /**< Disable AC3 **/
				{
					//Reduce score to 0 since ATMOS and/or DDPLUS is disabled;
					score = 0;
				}

				if(( score > bestScore ) || /* better matching codec */
				((score == bestScore ) && (bandwidth > selectedRepBandwidth) && isTrackSelected )) /* Same codec as selected track but better quality */
				{
					bestScore = score;
					selectedRepIdx = representationIndex;
					selectedRepBandwidth = bandwidth;
					selectedCodecType = codecType;
					isTrackSelected = true;
				}
			} //representation Loop
			if (score == 0)
			{
				/**< No valid representation found here */
				disabled = true;
			}
		} //If valid adaptation
	} // If preferred Codec Set
	return isTrackSelected;
}

/**
 * @brief Get representation index from preferred codec list
 * @retval whether track selected or not
 */
void StreamAbstractionAAMP_MPD::GetPreferredTextRepresentation(IAdaptationSet *adaptationSet, int &selectedRepIdx, uint32_t &selectedRepBandwidth, unsigned long long &score, std::string &name, std::string &codec, std::string &mimeType)
{
	if(adaptationSet != NULL)
	{
		selectedRepBandwidth = 0;
		selectedRepIdx = -1;
		name.clear();
		codec.clear();
		mimeType.clear();

		const std::vector<string> adapCodecs = adaptationSet->GetCodecs();
		const std::vector<IRepresentation *>& representation = adaptationSet->GetRepresentation();
		unsigned long long bestScore = 0;
		for (int representationIndex = 0; representationIndex < representation.size(); representationIndex++)
		{
			const dash::mpd::IRepresentation *rep = representation.at(representationIndex);
			uint32_t bandwidth = rep->GetBandwidth();
			const auto repCodecs = rep->GetCodecs();
			const std::string repCodec = !repCodecs.empty() ?
				repCodecs.front() :
				(!adapCodecs.empty() ? adapCodecs.front() : "");
			PeriodElement periodElement(adaptationSet, rep);
			const std::string repMimeType = periodElement.GetMimeType();
			if (!IsCompatibleMimeType(repMimeType, eMEDIATYPE_SUBTITLE))
			{
				continue;
			}
			const std::string selectionCodec =
				repCodec.empty() ? repMimeType : repCodec;
			unsigned long long repScore = 0;
			auto codecIter = std::find(aamp->preferredTextCodecsList.cbegin(),
				aamp->preferredTextCodecsList.cend(), selectionCodec);
			if (codecIter != aamp->preferredTextCodecsList.cend())
			{
				repScore += std::distance(codecIter,
					aamp->preferredTextCodecsList.cend()) * AAMP_CODEC_SCORE;
			}
			std::string format = NormalizeDASHTextFormat(repCodec);
			if (format.empty())
			{
				format = NormalizeDASHTextFormat(repMimeType);
			}
			AddPreferredTextFormatScore(format,
				aamp->preferredTextFormatsList, repScore);
			if (selectedRepIdx == -1 || repScore > bestScore ||
				(repScore == bestScore && bandwidth > selectedRepBandwidth))
			{
				bestScore = repScore;
				selectedRepIdx  = representationIndex;
				selectedRepBandwidth = bandwidth;
				name = rep->GetId();
				codec = selectionCodec;
				mimeType = repMimeType;
			}
		}
		score += bestScore;
	}
	AAMPLOG_INFO("StreamAbstractionAAMP_MPD: SelectedRepIndex : %d selectedRepBandwidth: %d", selectedRepIdx, selectedRepBandwidth);
}

static int GetDesiredCodecIndex(IAdaptationSet *adaptationSet, StreamOutputFormat &selectedCodecType, uint32_t &selectedRepBandwidth,
				bool disableEC3,bool disableATMOS, bool disableAC4,bool disableAC3,  bool &disabled)
{
	int selectedRepIdx = -1;
	if(adaptationSet != NULL)
	{
		const std::vector<IRepresentation *>& representation = adaptationSet->GetRepresentation();
		// check for codec defined in Adaptation Set
		const std::vector<string> adapCodecs = adaptationSet->GetCodecs();
		for (int representationIndex = 0; representationIndex < representation.size(); representationIndex++)
		{
			const dash::mpd::IRepresentation *rep = representation.at(representationIndex);
			uint32_t bandwidth = rep->GetBandwidth();
			const std::vector<string> codecs = rep->GetCodecs();
			StreamOutputFormat audioType = FORMAT_UNKNOWN;
			string codecValue="";
			// check if Representation included codec
			if(codecs.size())
				codecValue=codecs.at(0);
			else if(adapCodecs.size()) // else check if Adaptation has codec defn
				codecValue = adapCodecs.at(0);
			// else no codec defined , go with unknown
			audioType = getCodecType(codecValue, rep);

			/*
			* By default the audio profile selection priority is set as ATMOS then DD+ then AAC
			* Note that this check comes after the check of selected language.
			* disableATMOS: avoid use of ATMOS track
			* disableEC3: avoid use of DDPLUS and ATMOS tracks
			* disableAC4: avoid use if ATMOS AC4 tracks
			*/
			if ((selectedCodecType == FORMAT_UNKNOWN && (audioType != FORMAT_INVALID || selectedRepBandwidth == 0)) || // Select any profile for the first time, reject unsupported streams then
				(selectedCodecType == audioType && bandwidth>selectedRepBandwidth) || // same type but better quality
				(selectedCodecType < FORMAT_AUDIO_ES_AC4 && audioType == FORMAT_AUDIO_ES_AC4 && !disableAC4 ) || // promote to AC4
				(selectedCodecType < FORMAT_AUDIO_ES_ATMOS && audioType == FORMAT_AUDIO_ES_ATMOS && !disableATMOS && !disableEC3) || // promote to atmos
				(selectedCodecType < FORMAT_AUDIO_ES_EC3 && audioType == FORMAT_AUDIO_ES_EC3 && !disableEC3) || // promote to ddplus
				(selectedCodecType != FORMAT_AUDIO_ES_AAC && audioType == FORMAT_AUDIO_ES_AAC && disableEC3) || // force AAC
				(selectedCodecType == FORMAT_INVALID) // anything better than nothing
				)
			{
				selectedRepIdx = representationIndex;
				selectedCodecType = audioType;
				selectedRepBandwidth = bandwidth;
				AAMPLOG_INFO("StreamAbstractionAAMP_MPD: SelectedRepIndex : %d ,selectedCodecType : %d, selectedRepBandwidth: %d", selectedRepIdx, selectedCodecType, selectedRepBandwidth);
			}
		}
	}
	else
	{
		AAMPLOG_WARN("adaptationSet  is null");  //CID:85233 - Null Returns
	}
	return selectedRepIdx;
}

/**
 * @brief Get representation index of desired video codec
 * @param adaptationSet Adaptation set object
 * @param[out] selectedRepIdx index of desired representation
 * @retval index of desired representation
 */
static int GetDesiredVideoCodecIndex(IAdaptationSet *adaptationSet)
{
	const std::vector<IRepresentation *>& representation = adaptationSet->GetRepresentation();
	int selectedRepIdx = -1;
	for (int representationIndex = 0; representationIndex < representation.size(); representationIndex++)
	{
		const dash::mpd::IRepresentation *rep = representation.at(representationIndex);
		const std::vector<string> adapCodecs = adaptationSet->GetCodecs();
		const std::vector<string> codecs = rep->GetCodecs();
		string codecValue="";
		if(codecs.size())
			codecValue=codecs.at(0);
		else if(adapCodecs.size())
			codecValue = adapCodecs.at(0);
		selectedRepIdx = representationIndex;
	}
	return selectedRepIdx;
}


/**
 * @brief map canonical media type to corresponding playlist type
 */
static AampMediaType MediaTypeToPlaylist( AampMediaType mediaType )
{
	switch( mediaType )
	{
		case eMEDIATYPE_VIDEO:
			return eMEDIATYPE_PLAYLIST_VIDEO;
		case eMEDIATYPE_AUDIO:
			return eMEDIATYPE_PLAYLIST_AUDIO;
		case eMEDIATYPE_SUBTITLE:
			return eMEDIATYPE_PLAYLIST_SUBTITLE;
		case eMEDIATYPE_IFRAME:
			return eMEDIATYPE_PLAYLIST_IFRAME;
		default:
			assert(0);
			break;
	}
}

/**
 * @brief Gets a curlInstance index for a given AampMediaType
 * @param type the stream AampMediaType
 * @retval AampCurlInstance index to curl_easy_perform session
 */
static AampCurlInstance getCurlInstanceByMediaType(AampMediaType type)
{
	AampCurlInstance instance;

	switch (type)
	{
	case eMEDIATYPE_VIDEO:
		instance = eCURLINSTANCE_VIDEO;
		break;
	case eMEDIATYPE_AUDIO:
		instance = eCURLINSTANCE_AUDIO;
		break;
	case eMEDIATYPE_SUBTITLE:
		instance = eCURLINSTANCE_SUBTITLE;
		break;
	default:
		instance = eCURLINSTANCE_VIDEO;
		break;
	}

	return instance;
}

static void deIndexTileInfo(std::vector<TileInfo> &indexedTileInfo)
{
	if( !indexedTileInfo.empty() )
	{
		AAMPLOG_WARN("indexedTileInfo size=%zu",indexedTileInfo.size());
		indexedTileInfo.clear();
	}
}

/**
 * @brief Fetch and cache a fragment
 *
 * @param[in] pMediaStreamContext Media stream context
 * @param[in] mediaType Type of media
 * @param[in] fragmentDuration Duration of fragment
 * @param[in] isInitializationSegment True if fragment is initialization segment
 * @param[in] curlInstance Instance of curl to be used to fetch
 * @param[in] fcsContent True if fragment is FailOver Content Segment
 * @param[in] discontinuity True if fragment is discontinuous
 * @param[in] pto Presentation time offset
 * @param[in] timeScale Time scale
 * @param[in] range Range of fragment
 *
 * @retval true on fetch success
 */
bool StreamAbstractionAAMP_MPD::FetchFragment(MediaStreamContext *pMediaStreamContext, std::string media, double fragmentDuration, bool isInitializationSegment, unsigned int curlInstance, bool fcsContent, bool discontinuity, double pto, uint32_t timeScale, std::string range)
{ // given url, synchronously download and transmit associated fragment
	bool retval = true;

	URLBitrateMap uriList;
	if(pMediaStreamContext->mediaType == eMEDIATYPE_VIDEO && !ISCONFIGSET(eAAMPConfig_AudioOnlyPlayback))
	{
		GenerateFragmentURLList(uriList, pMediaStreamContext, isInitializationSegment);
	}

	// If uriList is empty, it means we are not able to generate the URL list,
	// so we need to construct the URL for the fragment descriptor
	// This is applicable for audio and subtitle tracks
	// And for audio only playback, video track slot is used, thus uriList will be empty
	if(uriList.empty())
	{
		std::string fragmentUrl;
		ConstructFragmentURL(fragmentUrl, &pMediaStreamContext->fragmentDescriptor, std::move(media), aamp->mConfig);
		uriList[pMediaStreamContext->fragmentDescriptor.Bandwidth] = fragmentUrl;
	}
	AampMediaType actualType = (AampMediaType)(isInitializationSegment?(eMEDIATYPE_INIT_VIDEO+pMediaStreamContext->type):pMediaStreamContext->type);
	// Log the fragment URLs submission for debugging purpose
	AAMPLOG_TRACE("JobRequestEnd: %d,%d,", isInitializationSegment? 2:0, actualType);
	for (const auto& url : uriList)
	{
		// All the possible URLs for the fragment are logged with trace level
		AAMPLOG_TRACE("[%" BITSPERSECOND_FORMAT "] : %s,",url.first, url.second.url.c_str());
	}

	double scaledPts = static_cast<double>(pMediaStreamContext->fragmentDescriptor.Time) / static_cast<double>(pMediaStreamContext->fragmentDescriptor.TimeScale);
	DownloadInfoPtr downloadInfo = std::make_shared<DownloadInfo>(
		static_cast<AampMediaType>(pMediaStreamContext->type),
		static_cast<AampCurlInstance>(curlInstance),
		static_cast<double>(pMediaStreamContext->fragmentTime),
		fragmentDuration,
		range,
		pMediaStreamContext->fragmentOffset,
		pMediaStreamContext->fragmentIndex,
		isInitializationSegment,
		discontinuity,
		(mCdaiObject->mAdState == AdState::IN_ADBREAK_AD_PLAYING),
		fcsContent,
		scaledPts,
		pMediaStreamContext->fragmentDescriptor.Number,
		pMediaStreamContext->fragmentDescriptor.TimeScale,
		pMediaStreamContext->fragmentDescriptor.Bandwidth,
		mPTSOffset,
		uriList);

	// Wrap the lambda in a JobWrapper
	auto downloadJob = std::make_shared<aamp::MediaSegmentDownloadJob>(downloadInfo, [this, pMediaStreamContext, downloadInfo]() {
			bool status = pMediaStreamContext->DownloadFragment(downloadInfo);
			this->OnFragmentDownloadComplete(status, downloadInfo);
		});


	// Populate the time based buffer manager with the fragment duration before
	// submitting the download job. The download job may complete and segment gets injected
	// before execution resumes on this thread. The buffer manager needs to have the
	// fragment duration populated before injection.
	auto timeBasedBufferManager = pMediaStreamContext->GetTimeBasedBufferManager();
	if (timeBasedBufferManager)
	{
		timeBasedBufferManager->PopulateBuffer(fragmentDuration);
	}

	// SegmentBase content (both init and media segments) uses byte-range requests
	// against a single file and requires strict ordering.  The FetcherLoop can
	// race ahead after SubmitJob returns, loading IDX and submitting subsequent
	// segments while async downloads are still in flight.  During ABR switches
	// the IDX is cleared and reloaded for the new profile; if a stale async job
	// then runs with the new profile's IDX it gets a start offset that matches
	// the new profile but an end offset from the old profile's range, producing
	// a partial fragment download that confuses the IsoBmff parser with a
	// declared box size exceeding the available bytes.  Run ALL
	// SegmentBase downloads synchronously so that each (URL, IDX, range) triple
	// is consistent at execution time.
	const auto* representation = pMediaStreamContext->representation;
	const bool segmentBaseContent =
		(representation != nullptr) &&
		(representation->GetSegmentBase() != nullptr) &&
		!range.empty();
	if (ISCONFIGSET(eAAMPConfig_DashParallelFragDownload) && !segmentBaseContent)
	{
		auto future = aamp->GetAampTrackWorkerManager()->SubmitJob(downloadInfo->mediaType, downloadJob, (isInitializationSegment && pMediaStreamContext->profileChanged));
		if (future.valid())
		{
			AAMPLOG_DEBUG("Submitted download job for fragment: %s", downloadInfo->uriList.begin()->second.url.c_str());
		}
		else
		{
			AAMPLOG_ERR("Failed to submit download job for fragment: %s", downloadInfo->uriList.begin()->second.url.c_str());
			retval = false;
		}
	}
	else
	{
		downloadJob->Execute();
		AAMPLOG_DEBUG("Executed download job for fragment: %s", downloadInfo->uriList.begin()->second.url.c_str());
		retval = true;
	}

	if (mPlayRate > AAMP_RATE_PAUSE)
	{
		pMediaStreamContext->fragmentTime += fragmentDuration;
		if (pMediaStreamContext->mediaType == PrimaryMediaType())
		{
			mBasePeriodOffset += fragmentDuration;
		}
	}
	else
	{
		pMediaStreamContext->fragmentTime -= fragmentDuration;
		if (pMediaStreamContext->mediaType == PrimaryMediaType())
		{
			mBasePeriodOffset -= fragmentDuration;
		}
		if (pMediaStreamContext->fragmentTime < 0)
		{
			pMediaStreamContext->fragmentTime = 0;
		}
	}
	return retval;
}

/*
* @brief Use lastSegmentTime to find position in segment timeline after manifest update
*
* @param[in] pMediaStreamContext->fragmentDescriptor.Time == 0
* @param[in] pMediaStreamContext->lastSegmentTime               Time of the last segment that was injected
* @param[in] pMediaStreamContext->fragmentDescriptor.Number     Set to the SegmentTemplate startNumber
* @param[in] pMediaStreamContext->fragmentRepeatCount == 0
* @param[in] pMediaStreamContext->lastSegmentDuration           Duration of the last segment injected

* @param[out] pMediaStreamContext->fragmentDescriptor.Number    Number of the last segment that was injected
* @param[out] pMediaStreamContext->fragmentDescriptor.nextfragmentNum
* @param[out] pMediaStreamContext->fragmentRepeatCount          0 base index into row of the SegmentTimeline
* @param[out] pMediaStreamContext->timeLineIndex                0 base index of row
* @param[out] pMediaStreamContext->fragmentDescriptor.Time      Start time of the last segment that was injected
*/
uint64_t StreamAbstractionAAMP_MPD::FindPositionInTimeline(class MediaStreamContext *pMediaStreamContext, const std::vector<ITimeline *>&timelines)
{
	uint32_t duration = 0;
	uint32_t repeatCount = 0;
	uint64_t nextStartTime = 0;
	uint64_t startTime = 0;
	int index = pMediaStreamContext->timeLineIndex;
	ITimeline *timeline = NULL;

#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
	AAMPLOG_INFO("Type[%d] timeLineIndex %d timelines.size %zu fragmentRepeatCount %d Number %" PRIu64 "lastSegmentTime %" PRIu64 " lastSegmentDuration %" PRIu64, pMediaStreamContext->type,
	pMediaStreamContext->timeLineIndex, timelines.size(), pMediaStreamContext->fragmentRepeatCount, pMediaStreamContext->fragmentDescriptor.Number,
	pMediaStreamContext->lastSegmentTime, pMediaStreamContext->lastSegmentDuration);
#endif

	for(;index<timelines.size();index++)
	{
		timeline = timelines.at(index);
		map<string, string> attributeMap = timeline->GetRawAttributes();
		if(attributeMap.find("t") != attributeMap.end())
		{
			startTime = timeline->GetStartTime();
		}
		else
		{
			startTime = pMediaStreamContext->fragmentDescriptor.Time;
		}

		duration = timeline->GetDuration();
		// For Dynamic segment timeline content
		if (0 == startTime && 0 != duration)
		{
			startTime = nextStartTime;
		}
		repeatCount = timeline->GetRepeatCount();

		nextStartTime = startTime+((uint64_t)(repeatCount+1)*duration);  //CID:98056 - Resolve overflow Before Widen

		/* For a timeline
		* <SegmentTimeline>
		*  <S d="109568" t="0"/>
		*  <S d="107520" r="4" t="109568"/>
		* and a manifest update after segment 1 has been sent. Ensure one cycle of the for loop so
		* timeLineIndex gets incremented.
		* Without this we get a segment dropped and another repeated in server side ads
		* Also check that this is not a special case (only 1 segment in timeline) as given below
		* which causes AAMP to land in a non-existent timeline when it forces one cycle of for loop.
		* <SegmentTimeline>
		*  <S d="109568" t="0"/>
		* </SegmentTimeline>
		*/

		bool isFirstSegment = pMediaStreamContext->lastSegmentTime == 0 && startTime == 0
									&& pMediaStreamContext->lastSegmentDuration != 0
									&& repeatCount == 0 && pMediaStreamContext->timeLineIndex == 0
									&& timelines.size() != 1;

#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
		AAMPLOG_INFO("Type[%d] nextStartTime=%" PRIu64 " startTime=%" PRIu64 " repeatCount=%u", pMediaStreamContext->type,
			nextStartTime,startTime,repeatCount);
#endif
		if(pMediaStreamContext->lastSegmentTime < nextStartTime && !isFirstSegment)
		{
			break;
		}
		pMediaStreamContext->fragmentDescriptor.Number += (repeatCount+1);
		pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number+(repeatCount+1);
	}// end of for

	/*
	*  Boundary check added to handle the edge case leading to crash,
	*/
	if(index == timelines.size())
	{
		AAMPLOG_WARN("Type[%d] Boundary Condition !!! Index(%d) reached Max.Start=%" PRIu64 " Last=%" PRIu64 " ",
			pMediaStreamContext->type,index,startTime,pMediaStreamContext->lastSegmentTime);
		index--;
		startTime = pMediaStreamContext->lastSegmentTime;
		pMediaStreamContext->fragmentRepeatCount = repeatCount+1;
	}

	pMediaStreamContext->timeLineIndex = index;
	// Now we reached the right row , need to traverse the repeat index to reach right node
	// Whenever new fragments arrive inside the same timeline update fragment number,repeat count and startNumber.
	// If first fragment start Number is zero, check lastSegmentDuration of period timeline for update.
	while((pMediaStreamContext->fragmentRepeatCount < repeatCount && startTime < pMediaStreamContext->lastSegmentTime) ||
		(startTime == 0 && pMediaStreamContext->lastSegmentTime == 0 && pMediaStreamContext->lastSegmentDuration != 0))
	{
		startTime += duration;
		pMediaStreamContext->fragmentDescriptor.Number++;
		pMediaStreamContext->fragmentRepeatCount++;
		pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number+1;
	}

#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
	AAMPLOG_INFO("Type[%d] timeLineIndex %d timelines.size %zu fragmentRepeatCount %d Number %" PRIu64 "lastSegmentTime %" PRIu64 " lastSegmentDuration %" PRIu64, pMediaStreamContext->type,
	pMediaStreamContext->timeLineIndex, timelines.size(), pMediaStreamContext->fragmentRepeatCount, pMediaStreamContext->fragmentDescriptor.Number,
	pMediaStreamContext->lastSegmentTime, pMediaStreamContext->lastSegmentDuration);
#endif
	return startTime;
}

/**
 * @brief Fetch and push next fragment
 * @param pMediaStreamContext Track object
 * @param curlInstance instance of curl to be used to fetch
 * @param skipFetch true if fragment fetch is to be skipped for seamlessaudio
 * @retval true if push is done successfully
 */
bool StreamAbstractionAAMP_MPD::PushNextFragment( class MediaStreamContext *pMediaStreamContext, unsigned int curlInstance, bool skipFetch)
{
	bool retval=false;
	bool fcsContent=false;
	SegmentTemplates segmentTemplates(pMediaStreamContext->representation->GetSegmentTemplate(),
					pMediaStreamContext->adaptationSet->GetSegmentTemplate() );
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
	AAMPLOG_INFO("Type[%d] timeLineIndex %d fragmentRepeatCount %u PeriodDuration:%f mCurrentPeriodIdx:%d mPeriodStartTime %f",pMediaStreamContext->type,
				pMediaStreamContext->timeLineIndex, pMediaStreamContext->fragmentRepeatCount,mPeriodDuration,mCurrentPeriodIdx,mPeriodStartTime );
#endif
//To fill the failover Content Vector for only once on every representation ,if it presents
	pMediaStreamContext->failAdjacentSegment = false;
	if(mFcsRepresentationId != pMediaStreamContext->representationIndex)
	{
		mIsFcsRepresentation=false;
		mFcsSegments.clear();
		fcsContent = false;
		ISegmentTemplate *segmentTemplate = pMediaStreamContext->representation->GetSegmentTemplate();
		if (segmentTemplate)
		{
			const IFailoverContent *failoverContent = segmentTemplate->GetFailoverContent();
			if(failoverContent)
			{
				mFcsSegments = failoverContent->GetFCS();
				bool valid = failoverContent->IsValid();
				//to indicate this representation contain failover tag or not
				mIsFcsRepresentation = valid ? false : true;
			}
		}
	}
	if( segmentTemplates.HasSegmentTemplate() )
	{
		std::string media = segmentTemplates.Getmedia();
		const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
		uint32_t timeScale = segmentTemplates.GetTimescale();

		if (segmentTimeline)
		{
			std::vector<ITimeline *>&timelines = segmentTimeline->GetTimelines();
			if(!timelines.empty())
			{
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
				AAMPLOG_INFO("Type[%d] timelineCnt=%zu timeLineIndex:%d FDTime=%f L=%" PRIu64 " [fragmentTime = %f,  mLiveEndPosition=%f]",
					pMediaStreamContext->type, timelines.size(), pMediaStreamContext->timeLineIndex, pMediaStreamContext->fragmentDescriptor.Time, pMediaStreamContext->lastSegmentTime, pMediaStreamContext->fragmentTime, mLiveEndPosition);
#endif
				if ((pMediaStreamContext->timeLineIndex >= timelines.size()) || (pMediaStreamContext->timeLineIndex < 0)
						||(AdState::IN_ADBREAK_AD_PLAYING == mCdaiObject->mAdState &&
							((mPlayRate > AAMP_NORMAL_PLAY_RATE && pMediaStreamContext->fragmentTime >= aamp->mAbsoluteEndPosition)
							 ||(mPlayRate < AAMP_RATE_PAUSE && pMediaStreamContext->fragmentTime <= mPeriodStartTime))))
				{
					AAMPLOG_INFO("Type[%d] EOS. timeLineIndex[%d] size [%zu]",pMediaStreamContext->type, pMediaStreamContext->timeLineIndex, timelines.size());
					pMediaStreamContext->eos = true;
				}
				else
				{
					// Presentation Offset handling - When period is splitted for Ads, additional segments
					// for last period will be added which are not required to play.Need to play based on
					// presentationTimeOffset attribute

					// When new period starts , need to check if PresentationOffset exists and its
					// different from startTime of first timeline
					// ->During refresh of manifest, fragmentDescriptor.Time != 0.Not to update PTSOffset
					// ->During period change or start of playback , fragmentDescriptor.Time=0. Need to
					//      update with PTSOffset
					uint64_t presentationTimeOffset = segmentTemplates.GetPresentationTimeOffset();
					uint32_t tScale = segmentTemplates.GetTimescale();
					uint64_t periodStart = 0;
					string startTimeStr = mpd->GetPeriods().at(mCurrentPeriodIdx)->GetStart();

					pMediaStreamContext->timeStampOffset = 0;

					if ((!startTimeStr.empty()) && (tScale != 0))
					{
						periodStart = (uint64_t)(ParseISO8601Duration(startTimeStr.c_str()) / 1000);
						int64_t timeStampOffset = (int64_t)(periodStart - (uint64_t)(presentationTimeOffset/tScale));

						if (timeStampOffset > 0)
						{
							pMediaStreamContext->timeStampOffset = timeStampOffset;
						}
					}

					if(pMediaStreamContext->mediaType == eMEDIATYPE_VIDEO && prevTimeScale != 0 && prevTimeScale != timeScale)
					{
						AAMPLOG_WARN("[!!! WARNING !!!] Inconsistent timescale detected within same adaptation sets - prevTimeScale %d currentTimeScale %d, which contradicts stream compliance, Applying workaround",prevTimeScale, timeScale);

						double timelineOffset  = (double)timeScale / (double)prevTimeScale;
						if(pMediaStreamContext->lastSegmentTime != 0)
						{
							pMediaStreamContext->lastSegmentTime = pMediaStreamContext->lastSegmentTime * timelineOffset;
						}
						if(pMediaStreamContext->lastSegmentDuration != 0)
						{
							pMediaStreamContext->lastSegmentDuration = pMediaStreamContext->lastSegmentDuration * timelineOffset;
						}

						//When manifest refresh, FD.Time will be 0 and updated based on start time later.
						if(pMediaStreamContext->fragmentDescriptor.Time != 0 )
						{
							pMediaStreamContext->fragmentDescriptor.Time = pMediaStreamContext->fragmentDescriptor.Time * timelineOffset;
						}

					}

					if (presentationTimeOffset > 0 && pMediaStreamContext->lastSegmentDuration ==  0
						&& pMediaStreamContext->fragmentDescriptor.Time == 0)
					{
						// Check the first timeline starttime.
						int index = 0;
						uint64_t segmentStartTime = 0;
						uint64_t startTime = 0;
						ITimeline *timeline = timelines.at(index);
						// Some timeline may not have attribute for timeline , check it .
						map<string, string> attributeMap = timeline->GetRawAttributes();
						if(attributeMap.find("t") != attributeMap.end())
						{
							segmentStartTime = timeline->GetStartTime();
							startTime = segmentStartTime;
						}
						else
						{
							segmentStartTime = 0;
							startTime = presentationTimeOffset;
						}

						// This logic comes into picture if startTime is different from
						// presentation Offset
						if(startTime != presentationTimeOffset)
						{
							// if startTime is 0 or if no timeline attribute "t"
							if(startTime == 0)
							{
								AAMPLOG_INFO("Type[%d] Setting start time with PTSOffset:%" PRIu64 "",pMediaStreamContext->type,presentationTimeOffset);
							}
							else
							{
								// Non zero startTime , need to traverse and find the right
								// line index and repeat number
								uint32_t duration =0;
								uint32_t repeatCount =0;
								uint64_t nextStartTime = 0;
								int offsetNumber = 0;
								// This loop is to go to the right index and segment number
								//based on presentationTimeOffset
								pMediaStreamContext->fragmentRepeatCount = 0;
								while(index<timelines.size())
								{
									timeline = timelines.at(index);
									map<string, string> attributeMap = timeline->GetRawAttributes();
									if(attributeMap.find("t") != attributeMap.end())
									{
										segmentStartTime = timeline->GetStartTime();
										startTime = segmentStartTime;
									}
									else
									{
										startTime = nextStartTime;
									}
									duration = timeline->GetDuration();
									// For Dynamic segment timeline content
									if (0 == startTime && 0 != duration)
									{
										startTime = nextStartTime;
									}
									repeatCount = timeline->GetRepeatCount();
									nextStartTime = startTime+((uint64_t)(repeatCount+1)*duration);
									// found the right index
									if(nextStartTime > (presentationTimeOffset+1))
									{
										// if timeline has repeat value ,go to correct offset
										if (repeatCount != 0)
										{
											for(int i=0; i<repeatCount; i++)
											{
												if((startTime + duration) > (presentationTimeOffset+1))
												{       // found the right offset
													break;
												}
												segmentStartTime += duration;
												startTime += duration;
												offsetNumber++;
												pMediaStreamContext->fragmentRepeatCount++;
											}
										}
										break; // break the while loop
									}
									// Add all the repeat count before going to next timeline
									segmentStartTime += ((uint64_t)(repeatCount+1))*((uint64_t)duration);
									offsetNumber += (repeatCount+1);
									index++;
								}
								// After exit of loop , update the fields
								if(index != timelines.size())
								{
									pMediaStreamContext->fragmentDescriptor.Number += offsetNumber;
									pMediaStreamContext->timeLineIndex = index;
									AAMPLOG_INFO("Type[%d] skipping fragments[%d] to Index:%d FNum=%" PRIu64 " Repeat:%d", pMediaStreamContext->type,offsetNumber,index,pMediaStreamContext->fragmentDescriptor.Number,pMediaStreamContext->fragmentRepeatCount);
								}
							}
						}
						// Modify the descriptor time to start download
						pMediaStreamContext->fragmentDescriptor.Time = segmentStartTime;
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
						AAMPLOG_INFO("Type[%d] timelineCnt %zu timeLineIndex %d FDTime %f fragmentTime %f mLiveEndPosition %f",
						pMediaStreamContext->type ,timelines.size(), pMediaStreamContext->timeLineIndex, pMediaStreamContext->fragmentDescriptor.Time,
						pMediaStreamContext->fragmentTime, mLiveEndPosition);

						AAMPLOG_INFO("Type[%d] lastSegmentTime %" PRIu64 " lastSegmentDuration %" PRIu64 " lastSegmentNumber %" PRIu64,pMediaStreamContext->type,
						pMediaStreamContext->lastSegmentTime, pMediaStreamContext->lastSegmentDuration, pMediaStreamContext->lastSegmentNumber);
#endif
					}
					else if (pMediaStreamContext->fragmentRepeatCount == 0 && !pMediaStreamContext->mReachedFirstFragOnRewind)
					{
						ITimeline *timeline = timelines.at(pMediaStreamContext->timeLineIndex);
						uint64_t startTime = 0;
						map<string, string> attributeMap = timeline->GetRawAttributes();
						if(attributeMap.find("t") != attributeMap.end())
						{
							// If there is a presentation offset time, update start time to that value.
							startTime = timeline->GetStartTime();
						}
						else
						{
							startTime = pMediaStreamContext->fragmentDescriptor.Time;
						}
						if(mIsLiveStream)
						{
							// After mpd refresh , Time will be 0. Need to traverse to the right fragment for playback
							if((0 == pMediaStreamContext->fragmentDescriptor.Time) || mPlayRate > AAMP_NORMAL_PLAY_RATE)
							{
								startTime = FindPositionInTimeline(pMediaStreamContext, timelines);
							}
						}// if starttime
						if(0 == pMediaStreamContext->timeLineIndex)
						{
							AAMPLOG_INFO("Type[%d] update startTime to %" PRIu64 ,pMediaStreamContext->type, startTime);
						}
						pMediaStreamContext->fragmentDescriptor.Time = startTime;
						//Some partner streams have timeline start variation(~1) under diff representation but on same adaptation with same startNumber. Reset lastSegmentTime, as FDT>lastSegmentTime, it leads to Fetch duplicate fragment, as fragment number remains same.
						if (pMediaStreamContext->mediaType == eMEDIATYPE_VIDEO &&
							(prevTimeScale != 0 && prevTimeScale != timeScale) && (pMediaStreamContext->lastSegmentTime != 0 && pMediaStreamContext->lastSegmentTime < pMediaStreamContext->fragmentDescriptor.Time) &&
							(pMediaStreamContext->lastSegmentNumber != 0 && pMediaStreamContext->lastSegmentNumber == pMediaStreamContext->fragmentDescriptor.Number))
						{
							pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time;
						}

#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
						AAMPLOG_INFO("Type[%d] Setting startTime to %" PRIu64, pMediaStreamContext->type, startTime);
#endif
					} // if fragRepeat == 0

					ITimeline *timeline = timelines.at(pMediaStreamContext->timeLineIndex);
					uint32_t repeatCount = timeline->GetRepeatCount();
					uint32_t duration = timeline->GetDuration();
					if (pMediaStreamContext->mediaType == eMEDIATYPE_VIDEO)
					{
						prevTimeScale = timeScale;
					}

					// Flag used to identify manifest refresh after fragment download (FetchFragment)
					pMediaStreamContext->freshManifest = false;
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
					AAMPLOG_INFO("Type[%d] FDt=%f L=%" PRIu64 " d=%d r=%d fragrep=%d x=%d num=%" PRIu64,
					pMediaStreamContext->type,pMediaStreamContext->fragmentDescriptor.Time,
					pMediaStreamContext->lastSegmentTime, duration, repeatCount,pMediaStreamContext->fragmentRepeatCount,
					pMediaStreamContext->timeLineIndex,pMediaStreamContext->fragmentDescriptor.Number);
#endif
				   /* While calling from SwitchAudioTrack(),no need to perform fragment download,requires only the parameters
					* updated, so avoiding FetchFragment() by using during Manifest refreshed case while AudioTrack Switching
					* Particularly during the MPD refresh scenario, wrong fragment position injection is happening due to not properly updating the
					* pMediaStreamContext params for audio during performing SeamlessAudioSwitch
					*/
					if (!skipFetch && ((pMediaStreamContext->fragmentDescriptor.Time > pMediaStreamContext->lastSegmentTime) || (0 == pMediaStreamContext->lastSegmentTime)))
					{
						double fragmentDuration = ComputeFragmentDuration(duration,timeScale);
						double endTime  = (mPeriodStartTime+(mPeriodDuration/1000));
						ITimeline *firstTimeline = timelines.at(0);
						double positionInPeriod = 0;
						uint64_t ret = pMediaStreamContext->lastSegmentDuration;
						double firstSegStartTime = mPeriodStartTime;
						uint64_t firstStartTime = firstTimeline->GetStartTime();
						// CID:186808 - Invalid iterator comparison
						map<string, string> attributeMap = firstTimeline->GetRawAttributes();
						if((attributeMap.find("t") != attributeMap.end()) && (ret > 0))
						{
							// 't' in first timeline is expected.
							positionInPeriod = (pMediaStreamContext->lastSegmentDuration - firstTimeline->GetStartTime()) / timeScale;
						}
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
						AAMPLOG_INFO("Type[%d] presenting FDt%f Number(%" PRIu64 ") Last=%" PRIu64 " Duration(%d) FTime(%f) endTime:%f",
							pMediaStreamContext->type,pMediaStreamContext->fragmentDescriptor.Time,pMediaStreamContext->fragmentDescriptor.Number,pMediaStreamContext->lastSegmentTime,duration,pMediaStreamContext->fragmentTime,endTime);
#endif
						retval = true;
						if (mIsFcsRepresentation)
						{
							fcsContent = false;
							for (int i = 0; i < mFcsSegments.size(); i++)
							{
								uint64_t starttime = mFcsSegments.at(i)->GetStartTime();
								uint64_t duration = mFcsSegments.at(i)->GetDuration();
								// Logic  to handle the duration option missing case
								if (!duration)
								{
									// If not present, the alternative content section lasts until the start of the next FCS _element_
									if (i + 1 < mFcsSegments.size())
									{
										duration =  mFcsSegments.at(i+1)->GetStartTime();
									}
									// until the end of the Period
									else if(mPeriodEndTime)
									{
										duration = mPeriodEndTime;
									}
									// or until the end of MPD duration
									else
									{
										duration	=	mMPDParseHelper->GetMediaPresentationDuration();
									}
								}
								// the value of this attribute minus the value of the @presentationTimeOffset specifies the MPD start time,
								uint64_t fcscontent_range = (starttime  + duration);
								if((starttime <= pMediaStreamContext->fragmentDescriptor.Time)&&(fcscontent_range > pMediaStreamContext->fragmentDescriptor.Time))
								{
									fcsContent = true;
								}
							}
						}

						uint64_t fragmentTimeBackUp = pMediaStreamContext->fragmentDescriptor.Time;
						pMediaStreamContext->fragmentDescriptor.nextfragmentTime = pMediaStreamContext->fragmentDescriptor.Time+duration;
						if(pMediaStreamContext->fragmentDescriptor.nextfragmentNum == -1)
						{
							pMediaStreamContext->fragmentDescriptor.nextfragmentNum  = pMediaStreamContext->fragmentDescriptor.Number+1;
						}
						bool liveEdgePeriodPlayback = mIsLiveManifest && (mCurrentPeriodIdx == mMPDParseHelper->mUpperBoundaryPeriod);
						uint64_t fragmentNumberBackUp = pMediaStreamContext->fragmentDescriptor.Number;
						if (mCdaiObject->mAdState == AdState::IN_ADBREAK_AD_PLAYING)
						{
							// For live stream, ad break scheduling fragment should be within source period.
							// Otherwise, it may be beyond control if ad break cancellation is requested by server.
							const bool baselineSourcePeriodCheck = ((pMediaStreamContext->fragmentTime - pMediaStreamContext->periodStartOffset) < (mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).placedDuration / 1000.0));

							bool isCurrentAdCancelled = false;
							if (mCdaiObject->mCurAds && mCdaiObject->mCurAdIdx >= 0 && mCdaiObject->mCurAdIdx < static_cast<int>(mCdaiObject->mCurAds->size()))
							{
								isCurrentAdCancelled = mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).cancelled;
							}
							// Check if the ad fragment is within source period for live stream or cancelled ad break is within source period.
							// If not, skip the fragment to avoid potential issues. CheckForAdTerminate() mark EOS for stream at boundaries.
							if (((liveEdgePeriodPlayback || isCurrentAdCancelled) && !baselineSourcePeriodCheck))
							{
								AAMPLOG_INFO("Ad break fragment is not within source period. fragment offset:%lf, placedDuration: %lf", (pMediaStreamContext->fragmentTime - pMediaStreamContext->periodStartOffset), (mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).placedDuration / 1000.0));
								return false;
							}
						}

						if (firstStartTime < presentationTimeOffset)
						{
							firstSegStartTime = (double)(firstStartTime / tScale);
							// Period end time also needs to be updated based on the PTO.
							// Otherwise, there is a chance to skip the last few fragments from the period if there is a large delta between the  start time available in the manifest and the PTO.
							endTime = (firstSegStartTime + (mPeriodDuration / 1000));

							AAMPLOG_INFO(" PTO ::(startTime < PTO) firstStartTime %" PRIu64 " tScale : %d presentationTimeOffset[%" PRIu64 "] positionInPeriod = %f  startTime = %f  endTime : %f mPeriodStartTime = %f mPeriodDuration = %f ",
										 firstStartTime, tScale, presentationTimeOffset, positionInPeriod, firstSegStartTime, endTime, mPeriodStartTime, mPeriodDuration);
						}

						if((mIsFogTSB ||
								((0 != mPeriodDuration) &&
									(((firstSegStartTime + positionInPeriod) < endTime) || liveEdgePeriodPlayback || mCdaiObject->mAdState == AdState::IN_ADBREAK_AD_PLAYING)))) //For split period ads, the position in the period doesn't need to be between the period's start and end
						{
							/*
							 * Avoid FetchFragment for following cases
							 *
							 *  1. Fail over content
							 *  2. Non-Fog(Linear OR VOD) with fragment position outside period end, except live final period.
							 */
							if(!mIsFogTSB)
							{
								setNextobjectrequestUrl(media,&pMediaStreamContext->fragmentDescriptor,AampMediaType(pMediaStreamContext->type));
							}
							retval = FetchFragment( pMediaStreamContext, std::move(media), fragmentDuration, false, curlInstance, fcsContent);
						}
						else
						{
							AAMPLOG_WARN("Type[%d] Skipping Fetchfragment, Number(%" PRIu64 ") fragment beyond duration. fragmentPosition: %lf  starttime:%lf periodEndTime : %lf ", pMediaStreamContext->type
								, pMediaStreamContext->fragmentDescriptor.Number, positionInPeriod ,  firstSegStartTime, endTime);
						}

						if (retval)
						{
							if(pMediaStreamContext->freshManifest)
							{
								// if manifest refreshed in between, take backup values
								pMediaStreamContext->lastSegmentTime = fragmentTimeBackUp;
								pMediaStreamContext->lastSegmentDuration = fragmentTimeBackUp + duration;
								pMediaStreamContext->lastSegmentNumber = fragmentNumberBackUp;
							}
							else
							{
								pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time;
								pMediaStreamContext->lastSegmentDuration = pMediaStreamContext->fragmentDescriptor.Time + duration;
								pMediaStreamContext->lastSegmentNumber = pMediaStreamContext->fragmentDescriptor.Number;
							}
						}
						else if( pMediaStreamContext->mCheckForRampdown && pMediaStreamContext->mediaType == eMEDIATYPE_VIDEO)
						{
							//  On audio fragment download failure (http500), rampdown was attempted .
							// rampdown is only needed for video fragments not for audio.
							// second issue : after rampdown lastSegmentTime was going into "0" . When this combined with mpd refresh immediately after rampdown ,
							// startTime is set to start of Period . This caused audio fragment download from "0" resulting in PTS mismatch and mute
							// Fix : Only do lastSegmentTime correction for video not for audio
							//	 lastSegmentTime to be corrected with duration of last segment attempted .
							return retval; /* Incase of fragment download fail, no need to increase the fragment number to download next fragment,
									 * instead check the same fragment in lower profile. */
						}
						else if((mIsFogTSB && (ISCONFIGSET(eAAMPConfig_InterruptHandling))) || (!pMediaStreamContext->mCheckForRampdown && pMediaStreamContext->mDownloadedFragment.capacity() == 0))
						{
							// Mark fragment fetched and save last segment time to avoid reattempt.
							if(pMediaStreamContext->freshManifest)
							{
								// if manifest refreshed in between, take backup values
								pMediaStreamContext->lastSegmentTime = fragmentTimeBackUp;
								pMediaStreamContext->lastSegmentDuration = fragmentTimeBackUp + duration;
							}
							else
							{
								pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time;
								pMediaStreamContext->lastSegmentDuration = pMediaStreamContext->fragmentDescriptor.Time + duration;
							}
						}
					}
					else if (!skipFetch && mPlayRate < AAMP_RATE_PAUSE)
					{
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
						AAMPLOG_INFO("Type[%d] presenting %f" ,pMediaStreamContext->type,pMediaStreamContext->fragmentDescriptor.Time);
#endif
						pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time;
						pMediaStreamContext->lastSegmentDuration = pMediaStreamContext->fragmentDescriptor.Time + duration;
						pMediaStreamContext->mReachedFirstFragOnRewind = false;
						double fragmentDuration = ComputeFragmentDuration(duration,timeScale);
						if(!mIsFogTSB)
						{
							setNextobjectrequestUrl(media,&pMediaStreamContext->fragmentDescriptor,AampMediaType(pMediaStreamContext->type));
						}
						retval = FetchFragment( pMediaStreamContext, std::move(media), fragmentDuration, false, curlInstance);
					}
					else if(pMediaStreamContext->mediaType == eMEDIATYPE_VIDEO &&
							((pMediaStreamContext->lastSegmentTime - pMediaStreamContext->fragmentDescriptor.Time) > TIMELINE_START_RESET_DIFF))
					{
						if(!mIsLiveStream || !aamp->IsLiveAdjustRequired())
						{
							pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time - 1;
							// CID:328774 - Data race condition
							return false;
						}
						AAMPLOG_WARN("Calling ScheduleRetune to handle start-time reset lastSegmentTime=%" PRIu64 " start-time=%f" , pMediaStreamContext->lastSegmentTime, pMediaStreamContext->fragmentDescriptor.Time);
						aamp->ScheduleRetune(eDASH_ERROR_STARTTIME_RESET, pMediaStreamContext->mediaType);
					}
					else
					{
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
						AAMPLOG_INFO("Type[%d] Before skipping. fragmentDescriptor.Time %f lastSegmentTime %" PRIu64 " Index=%d fragRep=%d,repMax=%d Number=%" PRIu64, pMediaStreamContext->type,
							pMediaStreamContext->fragmentDescriptor.Time, pMediaStreamContext->lastSegmentTime,pMediaStreamContext->timeLineIndex,
							pMediaStreamContext->fragmentRepeatCount , repeatCount,pMediaStreamContext->fragmentDescriptor.Number);
#endif
						if(!pMediaStreamContext->freshManifest)
						{
							while(pMediaStreamContext->fragmentDescriptor.Time < pMediaStreamContext->lastSegmentTime &&
									pMediaStreamContext->fragmentRepeatCount < repeatCount )
								{
									if(mPlayRate > AAMP_RATE_PAUSE)
									{
										pMediaStreamContext->fragmentDescriptor.Time += duration;
										pMediaStreamContext->fragmentDescriptor.Number++;
										pMediaStreamContext->fragmentRepeatCount++;
										pMediaStreamContext->fragmentDescriptor.nextfragmentTime = pMediaStreamContext->fragmentDescriptor.Time+duration;
										pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number+1;
									}
								}
						}
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
						AAMPLOG_INFO("Type[%d] After skipping. fragmentDescriptor.Time %f lastSegmentTime %" PRIu64 " Index=%d Number=%" PRIu64, pMediaStreamContext->type,
								pMediaStreamContext->fragmentDescriptor.Time, pMediaStreamContext->lastSegmentTime,pMediaStreamContext->timeLineIndex,pMediaStreamContext->fragmentDescriptor.Number);
#endif
					}
					if(!pMediaStreamContext->freshManifest)
					{
						if(mPlayRate > AAMP_RATE_PAUSE)
						{
							pMediaStreamContext->fragmentDescriptor.Time += duration;
							pMediaStreamContext->fragmentDescriptor.Number++;
							pMediaStreamContext->fragmentRepeatCount++;
							if( pMediaStreamContext->fragmentRepeatCount > repeatCount)
							{
								pMediaStreamContext->fragmentRepeatCount = 0;
								pMediaStreamContext->timeLineIndex++;
							}
							pMediaStreamContext->fragmentDescriptor.nextfragmentTime = pMediaStreamContext->fragmentDescriptor.Time+duration;
							pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number+1;
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
							AAMPLOG_INFO("Type[%d] After Incr. fragmentDescriptor.Time %f lastSegmentTime %" PRIu64 " Index=%d fragRep=%d,repMax=%d Number=%" PRIu64, pMediaStreamContext->type,
							pMediaStreamContext->fragmentDescriptor.Time, pMediaStreamContext->lastSegmentTime,pMediaStreamContext->timeLineIndex,
							pMediaStreamContext->fragmentRepeatCount , repeatCount,pMediaStreamContext->fragmentDescriptor.Number);
#endif
						}
						else
						{
							if (pMediaStreamContext->fragmentRepeatCount == 0 && pMediaStreamContext->timeLineIndex > 0)
							{
								//Going backwards and at the beginning of a timeline idx, get duration from preceding entry
								ITimeline *timeline = timelines.at(pMediaStreamContext->timeLineIndex - 1);
								duration = timeline->GetDuration();
							}
							pMediaStreamContext->fragmentDescriptor.Time -= duration;
							pMediaStreamContext->fragmentDescriptor.Number--;
							pMediaStreamContext->fragmentRepeatCount--;
							if( pMediaStreamContext->fragmentRepeatCount < 0)
							{
								pMediaStreamContext->timeLineIndex--;
								if(pMediaStreamContext->timeLineIndex >= 0)
								{
									// CID:306172 - Value not atomically updated
									pMediaStreamContext->fragmentRepeatCount = GetSegmentRepeatCount(pMediaStreamContext, pMediaStreamContext->timeLineIndex);
								}
							}
							pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number-1;
							pMediaStreamContext->fragmentDescriptor.nextfragmentTime = pMediaStreamContext->fragmentDescriptor.Time-duration;
						}
					}
					else
					{
						AAMPLOG_TRACE("Manifest refreshed during fragment download, type[%d]", pMediaStreamContext->type);
					}
				}
				 //< FailoverContent> can span more than one adjacent segment on a profile - in this case, client shall remain ramped down for the duration of the marked fragments (without re-injecting extra init header in-between)
				if((mFcsRepresentationId != pMediaStreamContext->representationIndex) && ( pMediaStreamContext->mediaType == eMEDIATYPE_VIDEO))
				{
					std::vector<IFCS *>mFcsSegments;
					if(mFcsRepresentationId != -1)
					{
						if(pMediaStreamContext->adaptationSet!=NULL){
							const std::vector<IRepresentation *>& representation = pMediaStreamContext->adaptationSet ->GetRepresentation();
							if(mFcsRepresentationId < (representation.size()-1)){
								const dash::mpd::IRepresentation *rep = representation.at(mFcsRepresentationId);
								if(rep){
									ISegmentTemplate *segmentTemplate = rep->GetSegmentTemplate();
									if (segmentTemplate)
									{
										const IFailoverContent *failoverContent = segmentTemplate->GetFailoverContent();
										if(failoverContent)
										{
											mFcsSegments = failoverContent->GetFCS();
											bool valid = failoverContent->IsValid();
											for(int i =0;i< mFcsSegments.size() && !valid;i++)
											{
												uint64_t starttime = mFcsSegments.at(i)->GetStartTime();
												uint64_t duration  =  mFcsSegments.at(i)->GetDuration();
												uint64_t fcscontent_range = starttime + duration ;
												if((starttime <= pMediaStreamContext->fragmentDescriptor.Time)&&(fcscontent_range > pMediaStreamContext->fragmentDescriptor.Time))
													pMediaStreamContext->failAdjacentSegment = true;
											}
										}
									}
								}}
						}}
					if(!pMediaStreamContext->failAdjacentSegment)
					{
						mFcsRepresentationId = pMediaStreamContext->representationIndex;
					}
				}
			}
			else
			{
				AAMPLOG_WARN("timelines is null");  //CID:81702 ,82851 - Null Returns
			}
		}
		else
		{
#if defined(DEBUG_TIMELINE) || defined(AAMP_SIMULATOR_BUILD)
			AAMPLOG_INFO("segmentTimeline not available");
#endif

			double currentTimeSeconds = (double)aamp_GetCurrentTimeMS() / 1000;

			uint32_t duration = segmentTemplates.GetDuration();
			double fragmentDuration =  ComputeFragmentDuration(duration,timeScale);
			long startNumber = segmentTemplates.GetStartNumber();

			if (mMPDParseHelper->GetLiveTimeFragmentSync())
			{
				startNumber += (long)((mPeriodStartTime - mAvailabilityStartTime) / fragmentDuration);
			}

			uint32_t scale = segmentTemplates.GetTimescale();
			double pto =  (double) segmentTemplates.GetPresentationTimeOffset();
			AAMPLOG_TRACE("Type[%d] currentTimeSeconds:%f duration:%d fragmentDuration:%f startNumber:%ld", pMediaStreamContext->type, currentTimeSeconds,duration,fragmentDuration,startNumber);
			if (0 == pMediaStreamContext->lastSegmentNumber)
			{
				if (mIsLiveStream)
				{
					if(mTimeSyncClient.HasServerUtcTime())
					{
						currentTimeSeconds+=mTimeSyncClient.GetDelta();
					}
					double liveTime = currentTimeSeconds - aamp->mLiveOffset;
					if(liveTime < mPeriodStartTime)
					{
						// Not to go beyond the period , as that is checked in skipfragments
						liveTime = mPeriodStartTime;
					}

					pMediaStreamContext->lastSegmentNumber = (long long)((liveTime - mPeriodStartTime) / fragmentDuration) + startNumber;
					pMediaStreamContext->fragmentDescriptor.Time = liveTime;
					AAMPLOG_INFO("Type[%d] Printing fragmentDescriptor.Number %" PRIu64 " Time=%f  ", pMediaStreamContext->type, pMediaStreamContext->lastSegmentNumber, pMediaStreamContext->fragmentDescriptor.Time);
				}
				else
				{
					if (mPlayRate < AAMP_RATE_PAUSE)
					{
						pMediaStreamContext->fragmentDescriptor.Time = mPeriodEndTime;
					}
					else
					{
						pMediaStreamContext->fragmentDescriptor.Time = mPeriodStartTime;
					}
					if(!aamp->IsLive()) pMediaStreamContext->lastSegmentNumber =  pMediaStreamContext->fragmentDescriptor.Number;
				}
			}

			// Recalculate the fragmentDescriptor.Time after periodic manifest updates
			if (mIsLiveStream && 0 == pMediaStreamContext->fragmentDescriptor.Time)
			{
				pMediaStreamContext->fragmentDescriptor.Time = mPeriodStartTime;

				if(pMediaStreamContext->lastSegmentNumber > startNumber )
				{
					pMediaStreamContext->fragmentDescriptor.Time += ((pMediaStreamContext->lastSegmentNumber - startNumber) * fragmentDuration);
				}
			}
			/**
			 *Find out if we reached end/beginning of period.
			 *First block in this 'if' is for VOD, where boundaries are 0 and PeriodEndTime
			 *Second block is for LIVE, where boundaries are
						 *  mPeriodStartTime and currentTime
			 */
			double fragmentRequestTime = 0.0f;
			double availabilityTimeOffset = 0.0f;
			if(mLowLatencyMode)
			{
				// Low Latency Mode will be pointing to edge of the fragment based on availablitystarttimeoffset,
				// and fragmentDescriptor time itself will be pointing to edge time when live offset is 0.
				// So adding the duration will cause the latency of fragment duration and sometime repeat the same content.
				availabilityTimeOffset =  aamp->GetLLDashServiceData()->availabilityTimeOffset;
				fragmentRequestTime = pMediaStreamContext->fragmentDescriptor.Time+(fragmentDuration-availabilityTimeOffset);
			}
			else
			{
				fragmentRequestTime = pMediaStreamContext->fragmentDescriptor.Time + fragmentDuration;
			}
			pMediaStreamContext->fragmentDescriptor.nextfragmentTime = pMediaStreamContext->fragmentDescriptor.Time + fragmentDuration;

			AAMPLOG_TRACE("fDesc.Time= %lf utcTime=%lf delta=%lf CTSeconds=%lf,FreqTime=%lf  nextfragTime : %lf",pMediaStreamContext->fragmentDescriptor.Time,
					mTimeSyncClient.GetServerUtcTime(),mTimeSyncClient.GetDelta(),currentTimeSeconds,fragmentRequestTime,pMediaStreamContext->fragmentDescriptor.nextfragmentTime);

			bool bProcessFragment = true;
			if(!mIsLiveStream)
			{
				if(ISCONFIGSET(eAAMPConfig_EnableIgnoreEosSmallFragment))
				{
					if(fragmentRequestTime >= mPeriodEndTime)
					{
						double fractionDuration = (mPeriodEndTime-pMediaStreamContext->fragmentDescriptor.Time)/fragmentDuration;
						bProcessFragment = (fractionDuration < MIN_SEG_DURATION_THRESHOLD)? false:true;
						AAMPLOG_TRACE("Type[%d] DIFF=%f Process Fragment=%d", pMediaStreamContext->type, fractionDuration, bProcessFragment);
					}
				}
				else
				{
					//Directly comparing two double values is unreliable because minor precision errors
					// here we introduce a 1ms epsilon to compensate and avoid injecting one segment too many at period boundary
					bProcessFragment = (pMediaStreamContext->fragmentDescriptor.Time+0.001 < mPeriodEndTime);
				}
			}
			if ((!mIsLiveStream && ((!bProcessFragment) || (mPlayRate < AAMP_RATE_PAUSE )))
			|| (mIsLiveStream && (
				(mLowLatencyMode? pMediaStreamContext->fragmentDescriptor.Time>mPeriodEndTime+availabilityTimeOffset:pMediaStreamContext->fragmentDescriptor.Time >= mPeriodEndTime)
			|| (pMediaStreamContext->fragmentDescriptor.Time < mPeriodStartTime))))  //CID:93022 - No effect
			{
				AAMPLOG_INFO("Type[%d] EOS. pMediaStreamContext->lastSegmentNumber %" PRIu64 " fragmentDescriptor.Time=%f mPeriodEndTime=%f mPeriodStartTime %f  currentTimeSeconds %f FTime=%f", pMediaStreamContext->type, pMediaStreamContext->lastSegmentNumber, pMediaStreamContext->fragmentDescriptor.Time, mPeriodEndTime, mPeriodStartTime, currentTimeSeconds, pMediaStreamContext->fragmentTime);
				pMediaStreamContext->eos = true;
			}
			else if( mIsLiveStream &&  mTimeSyncClient.HasServerUtcTime() && (fragmentRequestTime >= mTimeSyncClient.GetServerUtcTime()))
			{
				int sleepTime = MIN_DELAY_BETWEEN_MPD_UPDATE_MS;

				AAMPLOG_TRACE("With ServerUTCTime. Next fragment Not Available yet: fragmentDescriptor.Time %f fragmentDuration:%f currentTimeSeconds %f mServerUtcTime %f sleepTime %d ", pMediaStreamContext->fragmentDescriptor.Time, fragmentDuration, currentTimeSeconds, mTimeSyncClient.GetServerUtcTime(), sleepTime);
				aamp->interruptibleMsSleep(sleepTime);
				retval = false;
			}
			else if(mIsLiveStream && !mTimeSyncClient.HasServerUtcTime() &&
					(mLowLatencyMode?(fragmentRequestTime>=currentTimeSeconds):(fragmentRequestTime >= (currentTimeSeconds-mPresentationOffsetDelay))))
			{
				int sleepTime = MIN_DELAY_BETWEEN_MPD_UPDATE_MS;

				AAMPLOG_TRACE("Without ServerUTCTime. Next fragment Not Available yet: fragmentDescriptor.Time %f fragmentDuration:%f currentTimeSeconds %f mServerUtcTime %f sleepTime %d ", pMediaStreamContext->fragmentDescriptor.Time, fragmentDuration, currentTimeSeconds, mTimeSyncClient.GetServerUtcTime(), sleepTime);
				aamp->interruptibleMsSleep(sleepTime);
				retval = false;
			}
			else
			{
				if (mIsLiveStream)
				{
					pMediaStreamContext->fragmentDescriptor.Number = pMediaStreamContext->lastSegmentNumber;
				}
				uint64_t lastSegmentNumberBackup = pMediaStreamContext->fragmentDescriptor.Number;
				pMediaStreamContext->freshManifest = false;
				if(pMediaStreamContext->fragmentDescriptor.nextfragmentNum == -1)
				{
					pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number+1;
				}
				if(!mIsFogTSB)
				{
					setNextobjectrequestUrl(media,&pMediaStreamContext->fragmentDescriptor,AampMediaType(pMediaStreamContext->type));
				}
				retval = FetchFragment(pMediaStreamContext, std::move(media), fragmentDuration, false, curlInstance, false, false, pto, scale);
				string startTimeStringValue = mpd->GetPeriods().at(mCurrentPeriodIdx)->GetStart();

				if(!pMediaStreamContext->freshManifest)
				{
					if (mPlayRate > AAMP_RATE_PAUSE)
					{
						pMediaStreamContext->fragmentDescriptor.Number++;
						pMediaStreamContext->fragmentDescriptor.Time += fragmentDuration;
						pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number+1;
					}
					else
					{
						pMediaStreamContext->fragmentDescriptor.Number--;
						pMediaStreamContext->fragmentDescriptor.Time -= fragmentDuration;
						pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number-1;
					}
					pMediaStreamContext->lastSegmentNumber = pMediaStreamContext->fragmentDescriptor.Number;
				}
				else if(retval == true)
				{
					if (mPlayRate > AAMP_RATE_PAUSE)
					{
						lastSegmentNumberBackup++;
					}
					else
					{
						lastSegmentNumberBackup--;
					}
					// Manifest changed while successful fragment download, save te backup number as lastSegmentNumber
					pMediaStreamContext->lastSegmentNumber = lastSegmentNumberBackup;
				}
				AAMPLOG_TRACE("Type[%d] Printing fragmentDescriptor.Number %" PRIu64 " Time=%f  ", pMediaStreamContext->type, pMediaStreamContext->lastSegmentNumber, pMediaStreamContext->fragmentDescriptor.Time);
			}
			//if pipeline is currently clear and if encrypted period is found in the last updated mpd, then do an internal retune
			//to configure the pipeline the for encrypted content
			if(mIsLiveStream && aamp->mEncryptedPeriodFound && aamp->mPipelineIsClear)
			{
				AAMPLOG_WARN("Retuning as encrypted pipeline found when pipeline is configured as clear");
				aamp->ScheduleRetune(eDASH_RECONFIGURE_FOR_ENC_PERIOD,(AampMediaType) pMediaStreamContext->type);
				AAMPLOG_INFO("Retune (due to enc pipeline) done");
				aamp->mEncryptedPeriodFound = false;
				aamp->mPipelineIsClear = false;
			}
		}
	}
	else
	{
		ISegmentBase *segmentBase = pMediaStreamContext->representation->GetSegmentBase();
		if (segmentBase)
		{ // single-segment
			std::string fragmentUrl;
			ConstructFragmentURL(fragmentUrl, &pMediaStreamContext->fragmentDescriptor, "", aamp->mConfig);
			const bool shouldLoadIdx = pMediaStreamContext->IDX.Empty();
			if (shouldLoadIdx)
			{ // lazily load index
				std::string range = segmentBase->GetIndexRange();
				uint64_t start;
				sscanf(range.c_str(), "%" PRIu64 "-%" PRIu64 "", &start, &pMediaStreamContext->fragmentOffset);

				ProfilerBucketType bucketType = aamp->GetProfilerBucketForMedia(pMediaStreamContext->mediaType, true);
				AampMediaType actualType = MediaTypeToPlaylist(pMediaStreamContext->mediaType);
				std::string effectiveUrl;
				int http_code;
				double downloadTime;
				int iFogError = -1;
				int iCurrentRate = aamp->rate; //  Store it as back up, As sometimes by the time File is downloaded, rate might have changed due to user initiated Trick-Play
				AampCurlInstance curlInst = aamp->GetPlaylistCurlInstance(actualType, false);
				aamp->CurlInit(curlInst, 1, aamp->GetNetworkProxy());
				std::vector<uint8_t> loadedIdx;
				aamp->LoadIDX(bucketType, fragmentUrl, effectiveUrl, loadedIdx, curlInst, range.c_str(), http_code, &downloadTime, actualType, &iFogError);
				aamp->CurlTerm(curlInst);
				if (!loadedIdx.empty())
				{
					pMediaStreamContext->IDX.LoadIfEmpty(std::move(loadedIdx));
				}


				if (iCurrentRate != AAMP_NORMAL_PLAY_RATE)
				{
					if(actualType == eMEDIATYPE_VIDEO)
					{
						actualType = eMEDIATYPE_IFRAME;
					}
					//CID:101284 - To resolve  deadcode
					else if(actualType == eMEDIATYPE_INIT_VIDEO)
					{
						actualType = eMEDIATYPE_INIT_IFRAME;
					}
				}

				//update videoend info
				aamp->UpdateVideoEndMetrics( actualType,
										pMediaStreamContext->fragmentDescriptor.Bandwidth,
										(iFogError > 0 ? iFogError : http_code),effectiveUrl,pMediaStreamContext->fragmentDescriptor.Time, downloadTime);

				pMediaStreamContext->fragmentOffset++; // first byte following packed index
				if (pMediaStreamContext->fragmentIndex != 0)
				{
					AAMPLOG_INFO("current fragmentIndex = %d", pMediaStreamContext->fragmentIndex);
				}
				// Records the base offset (segment 0 start in the file) for DownloadFragment's
				// ABR-switch range and returns the offset of the current fragment.
				pMediaStreamContext->fragmentOffset = pMediaStreamContext->IDX.AnchorAndOffsetOf(pMediaStreamContext->fragmentOffset, pMediaStreamContext->fragmentIndex);
			}
			{
				// Parse a copy: the index can be cleared concurrently.
				std::vector<uint8_t> idxSnapshot = pMediaStreamContext->IDX.Snapshot();
				if (!idxSnapshot.empty())
				{
					unsigned int referenced_size;
					float fragmentDuration;
					if (ParseSegmentIndexBox(
											 idxSnapshot.data(),
											 idxSnapshot.size(),
											 pMediaStreamContext->fragmentIndex++,
											 &referenced_size,
											 &fragmentDuration,
											 NULL) )
					{
						char range[MAX_RANGE_STRING_CHARS];
						snprintf(range, sizeof(range), "%" PRIu64 "-%" PRIu64 "", pMediaStreamContext->fragmentOffset, pMediaStreamContext->fragmentOffset + referenced_size - 1);
						AAMPLOG_INFO("%s [%s]",GetMediaTypeName(pMediaStreamContext->mediaType), range);
						unsigned int nextReferencedSize;
						float nextfragmentDuration;
						uint64_t nextfragmentOffset;
						if (ParseSegmentIndexBox(
								idxSnapshot.data(),
								idxSnapshot.size(),
								pMediaStreamContext->fragmentIndex,
								&nextReferencedSize,
								&nextfragmentDuration,
								NULL))
						{
							char nextrange[MAX_RANGE_STRING_CHARS];
							nextfragmentOffset = pMediaStreamContext->fragmentOffset+referenced_size;
							snprintf(nextrange, sizeof(nextrange), "%" PRIu64 "-%" PRIu64 "",nextfragmentOffset, nextfragmentOffset+nextReferencedSize - 1);
							setNextRangeRequest(fragmentUrl,nextrange,(&pMediaStreamContext->fragmentDescriptor)->Bandwidth,AampMediaType(pMediaStreamContext->type));
						}

						if(FetchFragment(pMediaStreamContext, std::move(fragmentUrl), fragmentDuration, false, curlInstance, false, false, 0.0, pMediaStreamContext->fragmentDescriptor.TimeScale, range))
						{
							pMediaStreamContext->fragmentTime += fragmentDuration;
							pMediaStreamContext->fragmentOffset += referenced_size;
							pMediaStreamContext->fragmentDescriptor.Time +=
								static_cast<uint64_t>(std::llround(
									static_cast<double>(fragmentDuration) *
									static_cast<double>(pMediaStreamContext->fragmentDescriptor.TimeScale)));
							retval = true;
						}
					}
					else
					{ // done with index
						pMediaStreamContext->IDX.Clear();
						pMediaStreamContext->eos = true;
					}
				}
				else
				{
					pMediaStreamContext->eos = true;
				}
			}
		}
		else
		{
			ISegmentList *segmentList = pMediaStreamContext->representation->GetSegmentList();
			if(pMediaStreamContext->nextfragmentIndex == -1)
			{
				pMediaStreamContext->nextfragmentIndex = pMediaStreamContext->fragmentIndex +1;
			}
			if (segmentList)
			{
				const std::vector<ISegmentURL*>segmentURLs = segmentList->GetSegmentURLs();
				if (pMediaStreamContext->fragmentIndex >= segmentURLs.size() ||  pMediaStreamContext->fragmentIndex < 0)
				{
					pMediaStreamContext->eos = true;
				}
				else if(!segmentURLs.empty())
				{
					ISegmentURL *segmentURL = segmentURLs.at(pMediaStreamContext->fragmentIndex);
					ISegmentURL *nextsegmentURL = NULL;
					// Avoid setting the nextfragmentIndex url when it reaches the last fragmentIndex
					if(pMediaStreamContext->nextfragmentIndex < segmentURLs.size())
					{
						nextsegmentURL = segmentURLs.at(pMediaStreamContext->nextfragmentIndex);
					}
					if(segmentURL != NULL)
					{

						std::map<string,string> rawAttributes = segmentList->GetRawAttributes();
						if(rawAttributes.find("customlist") == rawAttributes.end()) //"CheckForFogSegmentList")
						{
							std::string fragmentUrl;
							ConstructFragmentURL(fragmentUrl, &pMediaStreamContext->fragmentDescriptor,  segmentURL->GetMediaURI(), aamp->mConfig);
							AAMPLOG_INFO("%s [%s]", GetMediaTypeName(pMediaStreamContext->mediaType), segmentURL->GetMediaRange().c_str());
							if(nextsegmentURL != NULL && (mIsFogTSB != true))
							{
								setNextobjectrequestUrl(nextsegmentURL->GetMediaURI(),&pMediaStreamContext->fragmentDescriptor,AampMediaType(pMediaStreamContext->type));
							}
							double fragmentDurationS = ComputeFragmentDuration(segmentList->GetDuration(), segmentList->GetTimescale());
							if(FetchFragment(pMediaStreamContext, fragmentUrl, fragmentDurationS, false, curlInstance, false, false, 0.0, segmentList->GetTimescale(), segmentURL->GetMediaRange().c_str()))
							{
								pMediaStreamContext->fragmentTime += fragmentDurationS;
							}
							else
							{
								AAMPLOG_WARN("StreamAbstractionAAMP_MPD: did not cache fragmentUrl %s fragmentTime %f", fragmentUrl.c_str(), pMediaStreamContext->fragmentTime);
							}
						}
						else //We are processing the custom segment list provided by Fog for DASH TSB
						{
							uint32_t timeScale = segmentList->GetTimescale();
							string durationStr = segmentURL->GetRawAttributes().at("d");
							string startTimestr = segmentURL->GetRawAttributes().at("s");
							uint32_t duration = (uint32_t)stoull(durationStr);
							long long startTime = stoll(startTimestr);
							// CID:337057 - Division or modulo by zero
							if (duration == 0)
							{
								AAMPLOG_WARN("Zero duration in TSB");
								return false;
							}
							else if(startTime > pMediaStreamContext->lastSegmentTime || 0 == pMediaStreamContext->lastSegmentTime || mPlayRate < AAMP_RATE_PAUSE )
							{
								/*
									Added to inject appropriate initialization header in
									the case of fog custom mpd
								*/
								if(eMEDIATYPE_VIDEO == pMediaStreamContext->mediaType)
								{
									BitsPerSecond bitrate = 0;
									std::map<string,string> rawAttributes =  segmentURL->GetRawAttributes();
									if(rawAttributes.find("bitrate") == rawAttributes.end()){
										bitrate = pMediaStreamContext->fragmentDescriptor.Bandwidth;
									}else{
										string bitrateStr = rawAttributes["bitrate"];
										bitrate = stoi(bitrateStr);
									}
									if(pMediaStreamContext->fragmentDescriptor.Bandwidth != bitrate || pMediaStreamContext->profileChanged)
									{
										pMediaStreamContext->fragmentDescriptor.Bandwidth = bitrate;
										pMediaStreamContext->profileChanged = true;
										profileIdxForBandwidthNotification = GetProfileIdxForBandwidthNotification(bitrate);
										// CID:306172 - Value not atomically updated
										FetchAndInjectInitialization(eMEDIATYPE_VIDEO);
										UpdateRampUpOrDownProfileReason();
										pMediaStreamContext->SetCurrentBandWidth(pMediaStreamContext->fragmentDescriptor.Bandwidth);
										return false; //Since we need to check WaitForFreeFragmentCache
									}
								}
								double fragmentDuration = ComputeFragmentDuration(duration,timeScale);
								pMediaStreamContext->lastSegmentTime = startTime;
								if(nextsegmentURL != NULL && (mIsFogTSB != true))
								{
									setNextobjectrequestUrl(nextsegmentURL->GetMediaURI(),&pMediaStreamContext->fragmentDescriptor,AampMediaType(pMediaStreamContext->type));
								}
								retval = FetchFragment(pMediaStreamContext, segmentURL->GetMediaURI(), fragmentDuration, false, curlInstance);
								if( pMediaStreamContext->mCheckForRampdown )
								{
									/* This case needs to be validated with the segmentList available stream */
									return retval;
								}
							}
							else if(pMediaStreamContext->mediaType == eMEDIATYPE_VIDEO && duration > 0 && ((pMediaStreamContext->lastSegmentTime - startTime) > TIMELINE_START_RESET_DIFF))
							{
								AAMPLOG_WARN("START-TIME RESET in TSB period, lastSegmentTime=%" PRIu64 " start-time=%lld duration=%u", pMediaStreamContext->lastSegmentTime, startTime, duration);
								pMediaStreamContext->lastSegmentTime = startTime - 1;
								return retval;
							}
							else
							{
								int index = pMediaStreamContext->fragmentIndex + 1;
								int listSize = (int)segmentURLs.size();

								/*Added this block to reduce the skip overhead for custom mpd after
								 *MPD refresh
								*/
								int nextIndex;
								if( duration==0 )
								{
									AAMPLOG_WARN( "zero duration" );
									nextIndex = -1;
								}
								else
								{
									nextIndex = (int)((pMediaStreamContext->lastSegmentTime - startTime) / duration) - 5;
								}
								while(nextIndex > 0 && nextIndex < listSize)
								{
									segmentURL = segmentURLs.at(nextIndex);
									string startTimestr = segmentURL->GetRawAttributes().at("s");
									startTime = stoll(startTimestr);
									if(startTime > pMediaStreamContext->lastSegmentTime)
									{
										nextIndex -= 5;
										continue;
									}
									else
									{
										index = nextIndex;
										break;
									}
								}

								while(startTime < pMediaStreamContext->lastSegmentTime && index < listSize)
								{
									segmentURL = segmentURLs.at(index);
									string startTimestr = segmentURL->GetRawAttributes().at("s");
									startTime = stoll(startTimestr);
									index++;
								}
								pMediaStreamContext->fragmentIndex = index - 1;
								 AAMPLOG_TRACE("PushNextFragment Exit : startTime %lld lastSegmentTime %" PRIu64 " index = %d", startTime, pMediaStreamContext->lastSegmentTime, pMediaStreamContext->fragmentIndex);
							}
						}
						if(mPlayRate > AAMP_RATE_PAUSE)
						{
							pMediaStreamContext->fragmentIndex++;
							pMediaStreamContext->nextfragmentIndex = pMediaStreamContext->fragmentIndex+1;
						}
						else
						{
							pMediaStreamContext->fragmentIndex--;
							pMediaStreamContext->nextfragmentIndex = pMediaStreamContext->fragmentIndex-1;
						}
					}
					else
					{
						AAMPLOG_WARN("segmentURL is null");  //CID:82493 ,86180 - Null Returns
					}
				}
				else
				{
					AAMPLOG_WARN("StreamAbstractionAAMP_MPD: SegmentUrl is empty");
				}
			}
			else
			{
				if((pMediaStreamContext->mediaType == eMEDIATYPE_SUBTITLE) && (!pMediaStreamContext->representation->GetBaseURLs().empty()))
				{
					pMediaStreamContext->eos = true;
				}
				else
				{
					AAMPLOG_ERR(" not-yet-supported mpd format");
				}
			}
		}
	}
	return retval;
}

/**
 * @brief If SkipFragments reaches EOS and an additional playable period is available, switch to the next period.
 */
bool StreamAbstractionAAMP_MPD::HandleSeekEOSAndPeriodTransition(double remainingSeek,
	bool skipToEnd)
{
	bool switchToNextPeriod = false;

	// Check whether any *enabled* track hit EOS during the seek.  Only enabled tracks
	// participate in period transition: a disabled track (e.g. an audio track deselected
	// mid-playback, or a subtitle track the app has not activated) cannot reliably signal
	// a period boundary and must not drive a forward switch on its own.
	// The mPlayRate and remainingSeek guards prevent false positives:
	//   - mPlayRate >= AAMP_RATE_PAUSE: for reverse playback (mPlayRate < 0), EOS means
	//     beginning-of-period, not end-of-period, so we must not advance to the next period.
	//   - remainingSeek >= 0: a negative remainder indicates the seek overshot backward
	//     rather than forward, so no forward period transition is appropriate.
	for (const AampMediaType mediaType : mActiveTracks.Load())
	{
		if (mMediaStreamContext[mediaType] != NULL && mMediaStreamContext[mediaType]->enabled && mMediaStreamContext[mediaType]->eos && (mPlayRate >= AAMP_RATE_PAUSE) && remainingSeek >= 0)
		{
			switchToNextPeriod = true;
			break;
		}
	}

	if (!switchToNextPeriod)
	{
		AAMPLOG_INFO("SeekInPeriod: Seek completed within current period with remaining seek %lf", remainingSeek);
		return false;
	}

	int nextPeriodIdx = mCurrentPeriodIdx + 1;
	while ((nextPeriodIdx < mMPDParseHelper->GetNumberOfPeriods()) && mMPDParseHelper->IsEmptyPeriod(nextPeriodIdx, (mPlayRate != AAMP_NORMAL_PLAY_RATE)))
	{
		nextPeriodIdx++;
	}

	if (nextPeriodIdx >= mMPDParseHelper->GetNumberOfPeriods())
	{
		AAMPLOG_INFO("SeekInPeriod: No next playable period available for seek remainder %lf", remainingSeek);
		return false;
	}

	// Snapshot period state before applying the switch.  UpdateTrackInfo may fail (e.g.
	// malformed or codec-incompatible period discovered during a live manifest refresh).
	// Without a rollback, the object is left in a partially-switched state: period index
	// and id advanced to nextPeriodIdx while the track contexts still reflect the old
	// period.  Subsequent fetcher-loop iterations would attempt to download fragments from
	// a period that was never successfully initialised.
	//
	// StreamSelection() and UpdateTrackInfo() are not atomic: they iterate over tracks in
	// order and mutate each context's adaptation/representation pointers, fragment number,
	// eos flag, and timeline index one track at a time.  If UpdateTrackInfo() returns an
	// error mid-way (e.g. a null context for a later track), earlier tracks already point
	// at the new period's data while the period identity fields are about to be restored to
	// the old period.  Snapshot and restore the full set of mutable per-track and ABR state
	// so that a failed transition leaves the object in its pre-attempt state.
	struct TrackSnapshot
	{
		bool                  enabled;
		int                   adaptationSetIdx;
		uint32_t              adaptationSetId;
		bool                  adaptationSetIdValid;
		int                   representationIndex;
		bool                  profileChanged;
		const IAdaptationSet  *adaptationSet;
		const IRepresentation *representation;
		BitsPerSecond         bandwidth;
		uint64_t              number;
		double                time;
		bool                  eos;
		int                   timeLineIndex;
		int                   fragmentRepeatCount;
		double                scaledPTO;
	};
	std::vector<TrackSnapshot> trackSnapshots(mMaxTracks);
	for (int i = 0; i < mMaxTracks; i++)
	{
		if (mMediaStreamContext[i])
		{
			const auto *ctx = mMediaStreamContext[i].get();
			trackSnapshots[i] = {
				ctx->enabled,
				ctx->adaptationSetIdx,
				ctx->adaptationSetId,
				ctx->adaptationSetIdValid,
				ctx->representationIndex,
				ctx->profileChanged,
				ctx->adaptationSet,
				ctx->representation,
				ctx->fragmentDescriptor.Bandwidth,
				ctx->fragmentDescriptor.Number,
				ctx->fragmentDescriptor.Time,
				ctx->eos,
				ctx->timeLineIndex,
				ctx->fragmentRepeatCount,
				ctx->scaledPTO
			};
		}
	}
	const AampTrackSet savedActiveTracks = mActiveTracks.Load();
	bool                       savedUpdateStreamInfo   = mUpdateStreamInfo;
	ABRMode                    savedABRMode             = mABRMode;
	std::vector<StreamInfo>    savedStreamInfo          = mStreamInfo;
	std::vector<BitsPerSecond> savedBitrateIndexVector  = mBitrateIndexVector;

	int         savedPeriodIdx       = mCurrentPeriodIdx;
	IPeriod    *savedCurrentPeriod   = mCurrentPeriod;
	std::string savedBasePeriodId    = mBasePeriodId;
	double      savedPeriodStartTime = mPeriodStartTime;
	double      savedPeriodDuration  = mPeriodDuration;
	double      savedPeriodEndTime   = mPeriodEndTime;

	mCurrentPeriodIdx = nextPeriodIdx;
	mCurrentPeriod = mpd->GetPeriods().at(mCurrentPeriodIdx);
	mBasePeriodId = mCurrentPeriod->GetId();
	AAMPLOG_INFO("SeekInPeriod: Switching to next period %d with id %s for seek remainder %lf", mCurrentPeriodIdx, mBasePeriodId.c_str(), remainingSeek);
	mPeriodStartTime = mMPDParseHelper->GetPeriodStartTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs);
	mPeriodDuration = mMPDParseHelper->GetPeriodDuration(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs, (mPlayRate != AAMP_NORMAL_PLAY_RATE), aamp->IsUninterruptedTSB());
	mPeriodEndTime = mMPDParseHelper->GetPeriodEndTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs, (mPlayRate != AAMP_NORMAL_PLAY_RATE), aamp->IsUninterruptedTSB());
	StreamSelection(true);
	mUpdateStreamInfo = true;
	AAMPStatusType ret = UpdateTrackInfo(true, true);
	if (ret != eAAMPSTATUS_OK)
	{
		AAMPLOG_ERR("HandleSeekEOSAndPeriodTransition: UpdateTrackInfo failed switching from period %d (%s) to period %d (%s); rolling back",
				savedPeriodIdx, savedBasePeriodId.c_str(), mCurrentPeriodIdx, mBasePeriodId.c_str());
#ifdef AAMP_TELEMETRY_SUPPORT
		AAMPTelemetry2 at2(aamp->GetAppName());
		std::map<std::string, int> intData;
		intData["from_period"] = savedPeriodIdx;
		intData["to_period"]   = mCurrentPeriodIdx;
		at2.send("PERIOD_SWITCH_FAILED", intData, {/*string data*/}, {/*float data*/});
#endif // AAMP_TELEMETRY_SUPPORT
		mCurrentPeriodIdx   = savedPeriodIdx;
		mCurrentPeriod      = savedCurrentPeriod;
		mBasePeriodId       = savedBasePeriodId;
		mPeriodStartTime    = savedPeriodStartTime;
		mPeriodDuration     = savedPeriodDuration;
		mPeriodEndTime      = savedPeriodEndTime;
		mActiveTracks.Store(savedActiveTracks);
		mUpdateStreamInfo   = savedUpdateStreamInfo;
		mABRMode            = savedABRMode;
		mStreamInfo         = std::move(savedStreamInfo);
		mBitrateIndexVector = std::move(savedBitrateIndexVector);
		for (int i = 0; i < mMaxTracks; i++)
		{
			if (mMediaStreamContext[i])
			{
				auto       *ctx  = mMediaStreamContext[i].get();
				const auto &snap = trackSnapshots[i];
				ctx->enabled             = snap.enabled;
				ctx->adaptationSetIdx    = snap.adaptationSetIdx;
				ctx->adaptationSetId     = snap.adaptationSetId;
				ctx->adaptationSetIdValid = snap.adaptationSetIdValid;
				ctx->representationIndex = snap.representationIndex;
				ctx->profileChanged      = snap.profileChanged;
				ctx->adaptationSet       = snap.adaptationSet;
				ctx->representation      = snap.representation;
				ctx->fragmentDescriptor.Bandwidth = snap.bandwidth;
				ctx->fragmentDescriptor.Number    = snap.number;
				ctx->fragmentDescriptor.Time      = snap.time;
				ctx->eos                 = snap.eos;
				ctx->timeLineIndex       = snap.timeLineIndex;
				ctx->fragmentRepeatCount = snap.fragmentRepeatCount;
				ctx->scaledPTO           = snap.scaledPTO;
			}
		}
		return false;
	}

	AAMPLOG_INFO("SeekInPeriod: Switched to period %d, calling SkipFragments with remaining seek %lf", mCurrentPeriodIdx, remainingSeek);

	// TODO: This recursive call works correctly for the expected case where remainingSeek
	// is fully absorbed by the next period (recursion depth = 1). On content with many
	// consecutive short periods it could theoretically recurse once per period. A future
	// refactor should convert SeekInPeriod into an iterative loop (driven by the bool
	// return value of this function) to eliminate the theoretical stack-growth risk.
	SeekInPeriod(remainingSeek, skipToEnd);
	return true;
}


/**
 * @brief Seek current period by a given time
 */
void StreamAbstractionAAMP_MPD::SeekInPeriod( double seekPositionSeconds, bool skipToEnd)
{
	double trackRemainingSeek = 0.0;
	for (const AampMediaType mediaType : mActiveTracks.Load())
	{
		if (!mMediaStreamContext[mediaType])
		{
			continue;
		}

		if (eMEDIATYPE_SUBTITLE == mediaType)
		{
			// Subtitle segment boundaries can differ from the A/V grid, so the subtitle
			// SkipFragments return value must not overwrite the A/V remaining-seek.
			// If it did, HandleSeekEOSAndPeriodTransition could receive a carry-over seek
			// offset (and the EOS sign check) from the subtitle rather than the primary
			// A/V track, which could suppress a valid period transition or set the wrong
			// seek position in the next period.  Discard the subtitle result here.
			double skipTime = seekPositionSeconds;
			SkipFragments(mMediaStreamContext[mediaType].get(), skipTime, true);
		}
		else
		{
			trackRemainingSeek = SkipFragments(mMediaStreamContext[mediaType].get(), seekPositionSeconds, true, skipToEnd);
		}

	}

	// After SkipFragments, check if tracks selected fragments in different periods
	// This can happen when seeking near a period boundary where audio/video fragments have
	// slightly different end times. Ensure both tracks start in the same period.
	bool videoEOS = false, audioEOS = false;

	if (mMediaStreamContext[eMEDIATYPE_VIDEO] && mMediaStreamContext[eMEDIATYPE_VIDEO]->enabled)
	{
		videoEOS = mMediaStreamContext[eMEDIATYPE_VIDEO]->eos;
	}
	if (mMediaStreamContext[eMEDIATYPE_AUDIO] && mMediaStreamContext[eMEDIATYPE_AUDIO]->enabled)
	{
		audioEOS = mMediaStreamContext[eMEDIATYPE_AUDIO]->eos;
	}

	// If any track hit EOS but the original seek position is within the current period,
	// this is a spurious EOS caused by seeking near the period boundary or tracks having
	// slightly different durations. Clear the EOS flags to prevent unwanted period transition.
	// For live streams, use < to allow seeks at period boundary to trigger manifest refresh.
	// For VOD, use <= to handle exact boundary seeks (e.g., 28.8s in 28.8s period).
	// If seeking BEYOND the period (e.g., 12s in 10s period), allow the EOS and
	// period transition to occur with the remaining seek value.
	double periodDurationSeconds = mPeriodDuration / 1000.0;
	bool seekWithinPeriod = mIsLiveStream ? (seekPositionSeconds < periodDurationSeconds)
	                                       : (seekPositionSeconds <= periodDurationSeconds);
	if ((videoEOS || audioEOS) && seekWithinPeriod)
	{
		AAMPLOG_INFO("Track(s) hit EOS during seek to %.3f, but seek target is within period (duration=%.3f) - clearing EOS to stay in current period",
			seekPositionSeconds, periodDurationSeconds);
		if (mMediaStreamContext[eMEDIATYPE_VIDEO])
			mMediaStreamContext[eMEDIATYPE_VIDEO]->eos = false;
		if (mMediaStreamContext[eMEDIATYPE_AUDIO])
			mMediaStreamContext[eMEDIATYPE_AUDIO]->eos = false;
		trackRemainingSeek = 0; // No remaining seek - we're done
	}

	// trackRemainingSeek is the SkipFragments remaining-seek value from the last A/V
	// (non-subtitle) track.  Subtitle seek result is intentionally excluded (see comment
	// above).  HandleSeekEOSAndPeriodTransition uses this value for a sign check (>= 0)
	// and as the carry-over seek offset into the next period.
	HandleSeekEOSAndPeriodTransition(trackRemainingSeek, skipToEnd);
}

/**
 * @brief Find the fragment based on the system clock after the SAP.
 */
void StreamAbstractionAAMP_MPD::ApplyLiveOffsetWorkaroundForSAP( double seekPositionSeconds)
{
	for (const AampMediaType mediaType : mActiveTracks.Load())
	{
		SegmentTemplates segmentTemplates(mMediaStreamContext[mediaType]->representation->GetSegmentTemplate(),
		mMediaStreamContext[mediaType]->adaptationSet->GetSegmentTemplate() );
		if( segmentTemplates.HasSegmentTemplate() )
		{
			const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
			if(segmentTimeline)
			{
				SeekInPeriod(seekPositionSeconds);
				break;
			}
			else
			{
				double currentplaybacktime = aamp->mOffsetFromTunetimeForSAPWorkaround;
				long startNumber = segmentTemplates.GetStartNumber();
				uint32_t duration = segmentTemplates.GetDuration();
				uint32_t timeScale = segmentTemplates.GetTimescale();
				double fragmentDuration =  ComputeFragmentDuration(duration,timeScale);
				if(currentplaybacktime < mPeriodStartTime)
				{
					currentplaybacktime = mPeriodStartTime;
				}
				mMediaStreamContext[mediaType]->fragmentDescriptor.Number = (long long)((currentplaybacktime - mPeriodStartTime) / fragmentDuration) + startNumber - 1;
				mMediaStreamContext[mediaType]->fragmentDescriptor.Time = currentplaybacktime - fragmentDuration;
				// This is incomplete workaround, need full API rework
				mMediaStreamContext[mediaType]->fragmentTime = mMediaStreamContext[mediaType]->fragmentDescriptor.Time = currentplaybacktime - fragmentDuration;
				mMediaStreamContext[mediaType]->lastSegmentNumber= mMediaStreamContext[mediaType]->fragmentDescriptor.Number;
				AAMPLOG_INFO("moffsetFromStart:%f startNumber:%ld mPeriodStartTime:%f fragmentDescriptor.Number:%" PRIu64 " >fragmentDescriptor.Time:%f  mLiveOffset:%f seekPositionSeconds:%f"
				,aamp->mOffsetFromTunetimeForSAPWorkaround,startNumber,mPeriodStartTime, mMediaStreamContext[mediaType]->fragmentDescriptor.Number,mMediaStreamContext[mediaType]->fragmentDescriptor.Time,aamp->mLiveOffset,seekPositionSeconds);
			}
		}
		else
		{
			SeekInPeriod(seekPositionSeconds);
			break;
		}
	}
}

/**
 * @brief Skip to end of track
 */
void StreamAbstractionAAMP_MPD::SkipToEnd( MediaStreamContext *pMediaStreamContext)
{
	SegmentTemplates segmentTemplates(pMediaStreamContext->representation->GetSegmentTemplate(),
					pMediaStreamContext->adaptationSet->GetSegmentTemplate() );
	if( segmentTemplates.HasSegmentTemplate() )
	{
		const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
		if (segmentTimeline)
		{
			std::vector<ITimeline *>&timelines = segmentTimeline->GetTimelines();
			if(!timelines.empty())
			{
				uint32_t repeatCount = 0;
				// Store the first 't' value in fragmentDescriptor.Time
				ITimeline *firstTimeline = timelines.at(0);
				map<string, string> attributeMap = firstTimeline->GetRawAttributes();
				if(attributeMap.find("t") != attributeMap.end())
				{
					pMediaStreamContext->fragmentDescriptor.Time = static_cast<double>(firstTimeline->GetStartTime());
				}
				else
				{
					pMediaStreamContext->fragmentDescriptor.Time = 0;
				}

				for(int i = 0; i < timelines.size(); i++)
				{
					ITimeline *timeline = timelines.at(i);
					repeatCount += (timeline->GetRepeatCount() + 1);
					pMediaStreamContext->fragmentDescriptor.Time += ((timeline->GetRepeatCount() + 1) * timeline->GetDuration());
				}
				pMediaStreamContext->fragmentDescriptor.Number = pMediaStreamContext->fragmentDescriptor.Number + repeatCount - 1;
				pMediaStreamContext->lastSegmentNumber = pMediaStreamContext->fragmentDescriptor.Number;
				pMediaStreamContext->timeLineIndex = (int)timelines.size() - 1;
				pMediaStreamContext->fragmentRepeatCount = timelines.at(pMediaStreamContext->timeLineIndex)->GetRepeatCount();
			}
			else
			{
				AAMPLOG_WARN("timelines is null");  //CID:82016,84031 - Null Returns
			}
		}
		else
		{
			double segmentDuration = ComputeFragmentDuration(segmentTemplates.GetDuration(), segmentTemplates.GetTimescale() );
			double startTime = mPeriodStartTime;
			int number = 0;
			while(startTime < mPeriodEndTime)
			{
				startTime += segmentDuration;
				number++;
			}
			pMediaStreamContext->fragmentDescriptor.Number = pMediaStreamContext->fragmentDescriptor.Number + number - 1;
		}
	}
	else
	{
		ISegmentList *segmentList = pMediaStreamContext->representation->GetSegmentList();
		if (segmentList)
		{
			const std::vector<ISegmentURL*> segmentURLs = segmentList->GetSegmentURLs();
			pMediaStreamContext->fragmentIndex = (int)segmentURLs.size() - 1;
		}
		else
		{
			AAMPLOG_ERR("not-yet-supported mpd format");
		}
	}
}


/**
 * @brief Skip fragments by given time
 */
double StreamAbstractionAAMP_MPD::SkipFragments( MediaStreamContext *pMediaStreamContext, double skipTime, bool updateFirstPTS, bool skipToEnd)
{
	if( !pMediaStreamContext->representation )
	{ // avoid crash with video-only content
		return 0.0;
	}
	SegmentTemplates segmentTemplates(pMediaStreamContext->representation->GetSegmentTemplate(),
					pMediaStreamContext->adaptationSet->GetSegmentTemplate() );
	if( segmentTemplates.HasSegmentTemplate() )
	{
		 AAMPLOG_INFO("Enter : Type[%d] timeLineIndex %d fragmentRepeatCount %d fragmentTime %f skipTime %f segNumber %" PRIu64" Ftime:%f" ,pMediaStreamContext->type,
								pMediaStreamContext->timeLineIndex, pMediaStreamContext->fragmentRepeatCount, pMediaStreamContext->fragmentTime, skipTime, pMediaStreamContext->fragmentDescriptor.Number,pMediaStreamContext->fragmentDescriptor.Time);

		gboolean firstFrag = true;

		std::string media = segmentTemplates.Getmedia();
		const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
		uint64_t pto = segmentTemplates.GetPresentationTimeOffset();
		// Align to PTO if present for segmentTimeline
		// For segment template, its handled in its own way
		// Only for updateFirstPTS, we need to align to PTO, for trickplay its not required
		if (segmentTimeline && (pto > 0) && updateFirstPTS)
		{
			uint64_t startTime = 0;
			const auto& timelines = segmentTimeline->GetTimelines();
			ITimeline *timeline = timelines.at(0);
			map<string, string> attributeMap = timeline->GetRawAttributes();
			if(attributeMap.find("t") != attributeMap.end())
			{
				startTime = timeline->GetStartTime();
			}
			// TODO: For cases where PTO is less than startTime, unclear what needs to be done.
			if (pto > startTime)
			{
				double offset = (double)(pto - startTime) / (double)segmentTemplates.GetTimescale();
				AAMPLOG_INFO("Adding PTO offset:%lf to skipTime: %lf", offset, skipTime);
				skipTime += offset;

				// fragmentTime is reduced from period offset to land on the right epoch value. Later fragmentTime is added with fragmentDuration, so the PTO gap is addressed here.
				pMediaStreamContext->fragmentTime -= offset;
			}
		}
		do
		{
			if (segmentTimeline)
			{
				uint32_t timeScale = segmentTemplates.GetTimescale();
				std::vector<ITimeline *>&timelines = segmentTimeline->GetTimelines();
				if (pMediaStreamContext->timeLineIndex >= timelines.size() || pMediaStreamContext->timeLineIndex < 0)
				{
					AAMPLOG_INFO("Type[%d] EOS triggered! timeLineIndex[%d] >= size[%zu] - This causes period transition",
						pMediaStreamContext->type, pMediaStreamContext->timeLineIndex, timelines.size());
					pMediaStreamContext->eos = true;
					break;
				}
				else
				{
					ITimeline *timeline = timelines.at(pMediaStreamContext->timeLineIndex);
					uint32_t repeatCount = timeline->GetRepeatCount();
					if (pMediaStreamContext->fragmentRepeatCount == 0)
					{
						map<string, string> attributeMap = timeline->GetRawAttributes();
						if(attributeMap.find("t") != attributeMap.end())
						{
							uint64_t startTime = timeline->GetStartTime();
							pMediaStreamContext->fragmentDescriptor.Time = startTime;
						}
					}

					/*
					The following variables point to the segment that will be the next to play/skip over when
					playing in a fwd direction
						pMediaStreamContext->fragmentRepeatCount
						pMediaStreamContext->timeLineIndex
					When going in reverse then the 'next' segment will be before these variables and if we are already
					pointing to the first entry in the timeLineIndex then the duration will come from the previous
					timeLineIndex
					<SegmentTimeline>
						  <S t="927972765613" d="336000" r="0" />     <-- the duration we want for rew
						  <S t="927973101613" d="326400" r="0" />     <------timeLineIndex
						  <S t="927973428013" d="460800" r="43" />
					</SegmentTimeline>
					*/
					uint32_t duration = timeline->GetDuration();
					if (skipTime < 0)
					{
						// rewind
						if (pMediaStreamContext->fragmentRepeatCount == 0 && pMediaStreamContext->timeLineIndex > 0)
						{
							ITimeline *timeline = timelines.at(pMediaStreamContext->timeLineIndex - 1);
							duration = timeline->GetDuration();
						}
					}

					double fragmentDuration = ComputeFragmentDuration(duration,timeScale);
					double nextPTS = (double)(pMediaStreamContext->fragmentDescriptor.Time + duration)/timeScale;
					double firstPTS = (double)pMediaStreamContext->fragmentDescriptor.Time/timeScale;
					if (firstFrag && updateFirstPTS)
					{
						if (skipToEnd)
						{
							AAMPLOG_INFO("Processing skipToEnd for track type %d", pMediaStreamContext->type);
						}
						else
						{
							//When player started with rewind mode during trickplay, make sure that the skip time calculation would not spill over the duration of the content
							if(aamp->playerStartedWithTrickPlay && aamp->rate < 0 && skipTime > fragmentDuration )
							{
								AAMPLOG_INFO("Player switched in rewind mode, adjusted skptime from %f to %f ", skipTime, skipTime - fragmentDuration);
								skipTime -= fragmentDuration;
							}
							if (pMediaStreamContext->type == eTRACK_AUDIO && (mFirstVideoFragPTS || mFirstPTS || mVideoPosRemainder) && ( !pMediaStreamContext->refreshAudio ))
							{
								/* In case of the Seamless Audio Switch enabled scenario, no need to adjust the skiptime, as the video fragment PTS alignment is not performed in this case
								* so if the skip time is adjusted wrong audio fragments downloaded, so Audio mute issue is observed if we switch the track, so we handled that the below case won't
								* execute during the seamless audio switch scenario
								*/
								/* need to adjust audio skipTime/seekPosition so 1st audio fragment sent matches start of 1st video fragment being sent */
								double newSkipTime = skipTime + (mFirstVideoFragPTS - firstPTS); /* adjust for audio/video frag start PTS differences */
								newSkipTime -= mVideoPosRemainder;   /* adjust for mVideoPosRemainder, which is (video seekposition/skipTime - mFirstPTS) */
								newSkipTime += fragmentDuration/4.0; /* adjust for case where video start is near end of current audio fragment by adding to the audio skipTime, pushing it into the next fragment, if close(within this adjustment) */
								skipTime = newSkipTime;
							}
						}
						firstFrag = false;
						// Save the first video fragment PTS for checking alignment with audio first PTS
						if (pMediaStreamContext->type == eTRACK_VIDEO)
						{
							mFirstVideoFragPTS = firstPTS;
						}
					}

					if (skipToEnd)
					{
						if ((pMediaStreamContext->fragmentRepeatCount == repeatCount) &&
							(pMediaStreamContext->timeLineIndex + 1 == timelines.size()))
						{
							skipTime = 0; // We have reached the last fragment
						}
						else
						{
							if (updateFirstPTS)
							{
								pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time;
								pMediaStreamContext->lastSegmentDuration = pMediaStreamContext->fragmentDescriptor.Time + duration;
							}
							pMediaStreamContext->fragmentTime += fragmentDuration;
							pMediaStreamContext->fragmentTime = ceil(pMediaStreamContext->fragmentTime * 1000.0) / 1000.0;
							pMediaStreamContext->fragmentDescriptor.Time += duration;
							pMediaStreamContext->fragmentDescriptor.Number++;
							pMediaStreamContext->fragmentRepeatCount++;
							if( pMediaStreamContext->fragmentRepeatCount > repeatCount)
							{
								pMediaStreamContext->fragmentRepeatCount= 0;
								pMediaStreamContext->timeLineIndex++;
							}

							continue;  /* continue to next fragment */
						}
					}
					//Content Audio and Video Played for 1-2 seconds when we seek after Ad break.
					//Even if skiptime is equal to fragmentduration(eg: skipTime = 1.190600 & fragmentDuration=1.190600 this is based on logs)
					//it is not entering the loop which is leading to go back to 2 seconds of previous period content and play,
					//then jump to next period. The issue here is compiler is optimizing the value to 1.18999 for skiptime where as
					//fragment duration is optimized to 1.190600. so adding floating point precision.
					else if (skipTime >= fragmentDuration - FLOATING_POINT_EPSILON)
					{
						// Check if this is the last fragment in the period AND remaining skipTime after
						// this fragment would be very small (< EPSILON). If so, select it to avoid invalid
						// fragment indices. But if skipTime is still significant, allow advancing past to
						// return proper remainingSeek for period transition.
						double skipTimeAfterFragment = skipTime - fragmentDuration;
						if ((pMediaStreamContext->fragmentRepeatCount == repeatCount) &&
							(pMediaStreamContext->timeLineIndex + 1 >= timelines.size()) &&
							(skipTimeAfterFragment < FLOATING_POINT_EPSILON))
						{
							AAMPLOG_INFO("Type[%d] Last fragment in period with small remaining skipTime %.3f - selecting",
								pMediaStreamContext->type, skipTimeAfterFragment);
							if (updateFirstPTS && pMediaStreamContext->type == GetPrimaryTrackType())
							{
								if ((mFirstPTS == 0) || (firstPTS < mFirstPTS))
								{
									AAMPLOG_INFO("[%s] mFirstPTS %f -> %f ", pMediaStreamContext->name, mFirstPTS, firstPTS);
									mFirstPTS = firstPTS;
									mIsFinalFirstPTS = true;
									mVideoPosRemainder = skipTime;
 									AAMPLOG_INFO("seekMidFragment=%d", ISCONFIGSET(eAAMPConfig_MidFragmentSeek));
									if(ISCONFIGSET(eAAMPConfig_MidFragmentSeek))
									{
										mFirstPTS += mVideoPosRemainder;
										if(mVideoPosRemainder > fragmentDuration/2)
										{
											if(aamp->GetInitialBufferDuration() == 0)
											{
												AAMPPlayerState state = aamp->GetState();
												if(state == eSTATE_SEEKING)
												{
													SETCONFIGVALUE(AAMP_STREAM_SETTING,eAAMPConfig_InitialBuffer,(int)fragmentDuration + 1);
													aamp->midFragmentSeekCache = true;
												}
											}
										}
										else if(aamp->midFragmentSeekCache)
										{
											SETCONFIGVALUE(AAMP_STREAM_SETTING,eAAMPConfig_InitialBuffer,0);
											aamp->midFragmentSeekCache = false;
										}
									}
									AAMPLOG_INFO("[%s] mFirstPTS %f  mVideoPosRemainder %f", pMediaStreamContext->name, mFirstPTS, mVideoPosRemainder);
								}
							}
							skipTime = 0;
							break;
						}

						if (updateFirstPTS)
						{
							pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time;
							pMediaStreamContext->lastSegmentDuration = pMediaStreamContext->fragmentDescriptor.Time + duration;
						}
						skipTime -= fragmentDuration;
						pMediaStreamContext->fragmentTime += fragmentDuration;
						pMediaStreamContext->fragmentDescriptor.Time += duration;
						pMediaStreamContext->fragmentDescriptor.Number++;
						pMediaStreamContext->fragmentRepeatCount++;
						if( pMediaStreamContext->fragmentRepeatCount > repeatCount)
						{
							pMediaStreamContext->fragmentRepeatCount= 0;
							pMediaStreamContext->timeLineIndex++;
						}
						continue;  /* continue to next fragment */
					}
					else if (-(skipTime) >= fragmentDuration)
					{
						if (updateFirstPTS)
						{
							pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time;
							pMediaStreamContext->lastSegmentDuration = pMediaStreamContext->fragmentDescriptor.Time + duration;
						}
						skipTime += fragmentDuration;
						pMediaStreamContext->fragmentTime -= fragmentDuration;
						pMediaStreamContext->fragmentDescriptor.Time -= duration;
						pMediaStreamContext->fragmentDescriptor.Number--;
						pMediaStreamContext->fragmentRepeatCount--;
						if( pMediaStreamContext->fragmentRepeatCount < 0)
						{
							pMediaStreamContext->timeLineIndex--;
							if(pMediaStreamContext->timeLineIndex >= 0)
							{
								pMediaStreamContext->fragmentRepeatCount = timelines.at(pMediaStreamContext->timeLineIndex)->GetRepeatCount();
							}
						}
						continue;  /* continue to next fragment */
					}
					if (abs(skipTime) < fragmentDuration)
					{ // last iteration
						AAMPLOG_INFO("[%s] firstPTS %f, nextPTS %f  skipTime %f  fragmentDuration %f ", pMediaStreamContext->name, firstPTS, nextPTS, skipTime, fragmentDuration);
						if (updateFirstPTS)
						{
							//If we land at the mid of a segment, the position reminder is added to fragment time. This corrects the epoch value to its original segment start time
							pMediaStreamContext->fragmentTime += mVideoPosRemainder;
							/*Keep the lower PTS */
							if ( ((mFirstPTS == 0) || (firstPTS < mFirstPTS)) && (pMediaStreamContext->type == GetPrimaryTrackType()))
							{
								AAMPLOG_INFO("[%s] mFirstPTS %f -> %f ", pMediaStreamContext->name, mFirstPTS, firstPTS);
								mFirstPTS = firstPTS;
								// Here, the firstPTS is known from timeline, so set it as final PTS
								mIsFinalFirstPTS = true;
								mVideoPosRemainder = skipTime;
								if(ISCONFIGSET(eAAMPConfig_MidFragmentSeek))
								{
									mFirstPTS += mVideoPosRemainder;
									if(mVideoPosRemainder > fragmentDuration/2)
									{
										if(aamp->GetInitialBufferDuration() == 0)
										{
											AAMPPlayerState state = aamp->GetState();
											if(state == eSTATE_SEEKING)
											{
												// To prevent underflow when seeked to end of fragment.
												// Added +1 to ensure next fragment is fetched.
												SETCONFIGVALUE(AAMP_STREAM_SETTING,eAAMPConfig_InitialBuffer,(int)fragmentDuration + 1);
												aamp->midFragmentSeekCache = true;
											}
										}
									}
									else if(aamp->midFragmentSeekCache)
									{
										// Resetting fragment cache when seeked to first half of the fragment duration.
										SETCONFIGVALUE(AAMP_STREAM_SETTING,eAAMPConfig_InitialBuffer,0);
										aamp->midFragmentSeekCache = false;
									}

								}
								AAMPLOG_INFO("[%s] mFirstPTS %f  mVideoPosRemainder %f", pMediaStreamContext->name, mFirstPTS, mVideoPosRemainder);
							}
						}
						skipTime = 0;
						// This is a special case, when we rewind to the first fragment in period, its hitting fragmentRepeatCount==0 login PushNextFragment
						// For now, avoid this
						if (mPlayRate < AAMP_RATE_PAUSE && pMediaStreamContext->timeLineIndex == 0 && pMediaStreamContext->fragmentRepeatCount == 0 &&
								pMediaStreamContext->fragmentDescriptor.Time == 0)
						{
							AAMPLOG_INFO("Reached last fragment in the period during rewind");
							pMediaStreamContext->mReachedFirstFragOnRewind = true;
						}
						if (pMediaStreamContext->type == eTRACK_AUDIO){
//							AAMPLOG_TRACE("audio/video PTS offset %f  audio %f video %f", firstPTS-mFirstPTS, firstPTS, mFirstPTS);
							if (abs(firstPTS - mFirstPTS)> 1.00){
								AAMPLOG_WARN("audio/video PTS offset Large %f  audio %f video %f",  firstPTS-mFirstPTS, firstPTS, mFirstPTS);
							}
						}
						break;
					}
				}
			}
			else
			{
				if(0 == pMediaStreamContext->fragmentDescriptor.Time)
				{
					if (mPlayRate < AAMP_RATE_PAUSE)
					{
						pMediaStreamContext->fragmentDescriptor.Time = mPeriodEndTime;
					}
					else
					{
						pMediaStreamContext->fragmentDescriptor.Time = mPeriodStartTime;
					}
				}

				if(pMediaStreamContext->fragmentDescriptor.Time > mPeriodEndTime || (mPlayRate < AAMP_RATE_PAUSE && pMediaStreamContext->fragmentDescriptor.Time <= 0))
				{
					AAMPLOG_INFO("Type[%d] EOS. fragmentDescriptor.Time=%f",pMediaStreamContext->type, pMediaStreamContext->fragmentDescriptor.Time);
					pMediaStreamContext->eos = true;
					break;
				}
				else
				{
					uint32_t timeScale = segmentTemplates.GetTimescale();
					double segmentDuration = ComputeFragmentDuration( segmentTemplates.GetDuration(), timeScale );

					if (skipToEnd)
					{
						skipTime = mPeriodEndTime - pMediaStreamContext->fragmentDescriptor.Time;
						if ( skipTime > segmentDuration )
						{
							skipTime -= segmentDuration;
						}
						else
						{
							skipTime = 0;
						}
					}

					if(!aamp->IsLive())
					{
						if( timeScale )
						{
							mFirstPTS = (double)segmentTemplates.GetPresentationTimeOffset() / (double)timeScale;
						}
						if( updateFirstPTS )
						{
							mFirstPTS += skipTime;
							// Here, PTO is known from manifest, so set it as final PTS
							mIsFinalFirstPTS = true;
							AAMPLOG_DEBUG("Type[%d] updateFirstPTS: %f SkipTime: %f",pMediaStreamContext->type, mFirstPTS, skipTime);
						}
					}
					if (skipTime >= segmentDuration)
					{ // seeking past more than one segment
						uint64_t number = skipTime / segmentDuration;
						double fragmentTimeFromNumber = segmentDuration * number;

						pMediaStreamContext->fragmentDescriptor.Number += number;
						pMediaStreamContext->fragmentDescriptor.Time += fragmentTimeFromNumber;
						pMediaStreamContext->fragmentTime = mPeriodStartTime + fragmentTimeFromNumber;

						pMediaStreamContext->lastSegmentNumber = pMediaStreamContext->fragmentDescriptor.Number;
						skipTime -= fragmentTimeFromNumber;
						if(ISCONFIGSET(eAAMPConfig_MidFragmentSeek))
						{
							mVideoPosRemainder = skipTime;
							AAMPLOG_INFO("[%s] mFirstPTS %f  mVideoPosRemainder %f", pMediaStreamContext->name, mFirstPTS, mVideoPosRemainder);
						}
						break;
					}
					else if (-(skipTime) >= segmentDuration)
					{
						pMediaStreamContext->fragmentDescriptor.Number--;
						pMediaStreamContext->fragmentTime -= segmentDuration;
						pMediaStreamContext->fragmentDescriptor.Time -= segmentDuration;
						pMediaStreamContext->lastSegmentNumber = pMediaStreamContext->fragmentDescriptor.Number;
						skipTime += segmentDuration;
					}
					else if(skipTime == 0)
					{
						// Linear or VOD in both the cases if offset is set to 0 then this code will execute.
						// if no offset set then there is back up code in PushNextFragment function
						// which will take care of setting fragmentDescriptor.Time
						// based on live offset(linear) or period start ( vod ) on (pMediaStreamContext->lastSegmentNumber ==0 ) condition
						pMediaStreamContext->lastSegmentNumber = pMediaStreamContext->fragmentDescriptor.Number;
						pMediaStreamContext->fragmentDescriptor.Time = mPeriodStartTime;
						break;
					}
					else if(abs(skipTime) < segmentDuration)
					{
						if(ISCONFIGSET(eAAMPConfig_MidFragmentSeek))
						{
							mVideoPosRemainder = skipTime;
							AAMPLOG_INFO("[%s] mFirstPTS %f  mVideoPosRemainder %f", pMediaStreamContext->name, mFirstPTS, mVideoPosRemainder);
						}
						break;
					}
				}
			}
			if( skipTime==0 ) AAMPLOG_WARN( "skipTime is 0" );
		} while(true);

		AAMPLOG_INFO("Exit :Type[%d] timeLineIndex %d fragmentRepeatCount %d fragmentDescriptor.Number %" PRIu64 " fragmentTime %f FTime:%f",pMediaStreamContext->type,
				pMediaStreamContext->timeLineIndex, pMediaStreamContext->fragmentRepeatCount, pMediaStreamContext->fragmentDescriptor.Number, pMediaStreamContext->fragmentTime,pMediaStreamContext->fragmentDescriptor.Time);
	}
	else
	{
		ISegmentBase *segmentBase = pMediaStreamContext->representation->GetSegmentBase();
		if (segmentBase)
		{ // single-segment
			//SETCONFIGVALUE(AAMP_STREAM_SETTING, eAAMPConfig_DashParallelFragDownload, false);
			std::string range = segmentBase->GetIndexRange();
			const bool shouldLoadIdx = pMediaStreamContext->IDX.Empty();

			if (shouldLoadIdx)
			{ // lazily load index
				std::string fragmentUrl;
				ConstructFragmentURL(fragmentUrl, &pMediaStreamContext->fragmentDescriptor, "", aamp->mConfig);

				//update the next segment for download

				ProfilerBucketType bucketType = aamp->GetProfilerBucketForMedia(pMediaStreamContext->mediaType, true);
				AampMediaType actualType = MediaTypeToPlaylist(pMediaStreamContext->mediaType);
				std::string effectiveUrl;
				int http_code;
				double downloadTime;
				int iFogError = -1;
				AampCurlInstance curlInstance = aamp->GetPlaylistCurlInstance(actualType, false);
				aamp->CurlInit(curlInstance, 1, aamp->GetNetworkProxy());
				std::vector<uint8_t> loadedIdx;
				aamp->LoadIDX(bucketType, std::move(fragmentUrl), effectiveUrl, loadedIdx, curlInstance, range.c_str(), http_code, &downloadTime, actualType, &iFogError);
				aamp->CurlTerm(curlInstance);
				if (!loadedIdx.empty())
				{
					pMediaStreamContext->IDX.LoadIfEmpty(std::move(loadedIdx));
				}
			}
			if (!pMediaStreamContext->IDX.Empty())
			{
				unsigned int referenced_size = 0;
				float fragmentDuration = 0.00;
				unsigned int lastReferencedSize = 0;
				float lastFragmentDuration = 0.00;
				double presentationTimeOffsetSec = segmentBase->GetPresentationTimeOffset();

				if(segmentBase->GetTimescale())
				{
					presentationTimeOffsetSec /= ((double)segmentBase->GetTimescale());
				}

				AAMPLOG_INFO("SegmentBase: Presentation time offset present:%lf", presentationTimeOffsetSec);

				// Start the skip from the current stream position, mirroring the SegmentList
				// incremental (delta-based) approach.  fragmentOffset is unconditionally
				// recomputed below from the sidx index range + walk to fragmentIndex so
				// that it is always correct regardless of external resets.
				int fragmentIndex = pMediaStreamContext->fragmentIndex;
				float fragmentTime = (float)(pMediaStreamContext->fragmentTime - mPeriodStartTime)
				                     + (float)presentationTimeOffsetSec;

				// Always (re)compute fragmentOffset from the sidx index range so
				// that it is correct even if external code (e.g.
				// FetchAndInjectInitialization) reset fragmentOffset / cleared IDX
				// after the initial SeekInPeriod.
				{
					uint64_t idxRangeStart = 0, idxRangeEnd = 0;
					if (sscanf(range.c_str(), "%" PRIu64 "-%" PRIu64 "", &idxRangeStart, &idxRangeEnd) != 2)
					{
						AAMPLOG_WARN("Type[%d] SegmentBase: malformed index range '%s', cannot compute fragmentOffset",
						             pMediaStreamContext->type, range.c_str());
						pMediaStreamContext->eos = true;
						return false;
					}
					pMediaStreamContext->fragmentOffset = pMediaStreamContext->IDX.AnchorAndOffsetOf(idxRangeEnd + 1, fragmentIndex);
				}

			if (fragmentIndex == 0)
				{
					// UpdateTrackInfo resets fragmentIndex to 0 for rate changes within the
					// same period, but does NOT reset fragmentTime (it only does so on a period
					// change).  If fragmentTime still carries the stale playback position (e.g.
					// 6s) and skipTime is the absolute seek target (also 6s from SeekInPeriod),
					// the forward skip below would treat skipTime as a delta and overshoot to
					// 12s.  Reset local fragmentTime to PTO so that skipTime is always
					// interpreted as an absolute position from the period start.
					fragmentTime = (float)presentationTimeOffsetSec;

					// Already at the first fragment and trying to rewind further —
					// signal beginning-of-stream so the player can bounce back to
					// normal playback instead of re-fetching fragment 0 forever.
					if (skipTime < 0)
					{
						AAMPLOG_INFO("Type[%d] SegmentBase rewind at fragmentIndex 0, signalling BOS",
						             pMediaStreamContext->type);
						mFirstPTS = presentationTimeOffsetSec;
						pMediaStreamContext->fragmentTime = mPeriodStartTime;
						pMediaStreamContext->mReachedFirstFragOnRewind = true;
						pMediaStreamContext->eos = true;
						skipTime = 0;
					}
				}
				else if (skipTime < 0)
				{
					// Rewind: compute the absolute sidx target and initialise fragmentOffset
					// from the beginning (same as the original code's rewind path).
					double targetTime = (pMediaStreamContext->fragmentTime - mPeriodStartTime
					                     + presentationTimeOffsetSec) + skipTime;
					if (targetTime <= presentationTimeOffsetSec)
					{
						// Rewound past the beginning of the period.
						AAMPLOG_INFO("Type[%d] SegmentBase rewind reached beginning of period, targetTime=%f",
						        pMediaStreamContext->type, targetTime);
						mFirstPTS = presentationTimeOffsetSec;
						pMediaStreamContext->fragmentIndex = 0;
						pMediaStreamContext->fragmentTime = mPeriodStartTime;
						pMediaStreamContext->mReachedFirstFragOnRewind = true;
						skipTime = 0;
					}
					else
					{
						// Re-initialise fragmentOffset from the beginning and walk to targetTime.
						uint64_t idxRangeStart = 0, idxRangeEnd = 0;
						if (sscanf(range.c_str(), "%" PRIu64 "-%" PRIu64 "", &idxRangeStart, &idxRangeEnd) != 2)
						{
							AAMPLOG_WARN("Type[%d] SegmentBase rewind: malformed index range '%s', cannot compute fragmentOffset",
							             pMediaStreamContext->type, range.c_str());
							pMediaStreamContext->eos = true;
							return false;
						}
						pMediaStreamContext->fragmentOffset = pMediaStreamContext->IDX.AnchorAndOffsetOf(idxRangeEnd + 1, 0);
						fragmentIndex = 0;
						fragmentTime = (float)presentationTimeOffsetSec;
						while (fragmentTime < targetTime)
						{
							if (pMediaStreamContext->IDX.Lookup(fragmentIndex++,
							                         &referenced_size,
							                         &fragmentDuration,
							                         NULL))
							{
								lastFragmentDuration = fragmentDuration;
								lastReferencedSize = referenced_size;
								fragmentTime += fragmentDuration;
								pMediaStreamContext->fragmentOffset += referenced_size;
							}
							else
							{
								pMediaStreamContext->IDX.Clear();
								pMediaStreamContext->eos = true;
								break;
							}
						}
						if (!pMediaStreamContext->eos)
						{
							// The walk exits when fragmentTime >= targetTime, meaning we
							// overshot: fragmentIndex and fragmentOffset already point to
							// the fragment AFTER the one containing targetTime.  Back off
							// one step so PushNextFragment fetches the correct fragment.
							if (fragmentTime > targetTime && fragmentIndex > 0)
							{
								fragmentIndex--;
								fragmentTime -= lastFragmentDuration;
								pMediaStreamContext->fragmentOffset -= lastReferencedSize;
							}
							mFirstPTS = fragmentTime;
							pMediaStreamContext->fragmentIndex = fragmentIndex;
							pMediaStreamContext->fragmentTime = mPeriodStartTime + (fragmentTime - presentationTimeOffsetSec);

							// Track when the rewind walk lands on fragment 0.
							// First landing: mark the flag so PushNextFragment can
							// still show the first frame.
							// Second landing: we already showed it — signal BOS.
							if (fragmentIndex == 0)
							{
								if (pMediaStreamContext->mReachedFirstFragOnRewind)
								{
									AAMPLOG_INFO("Type[%d] SegmentBase rewind walk returned to fragmentIndex 0 again, signalling BOS",
									             pMediaStreamContext->type);
									pMediaStreamContext->eos = true;
								}
								else
								{
									AAMPLOG_INFO("Type[%d] SegmentBase rewind walk reached fragmentIndex 0",
									             pMediaStreamContext->type);
									pMediaStreamContext->mReachedFirstFragOnRewind = true;
								}
							}
						}
						skipTime = 0;  // consumed by the rewind walk above
					}
				}

				if (skipTime != 0 || skipToEnd)
				{
					// Forward skip: advance one fragment at a time, consuming skipTime (delta).
					// This matches SegmentList: if skipTime < fragmentDuration no fragment
					// boundary is crossed and PushNextFragment handles sequential advancement.
					while ((skipTime != 0) || skipToEnd)
					{
						if (pMediaStreamContext->IDX.Lookup(fragmentIndex,
						                         &referenced_size,
						                         &fragmentDuration,
						                         NULL))
						{
							lastFragmentDuration = fragmentDuration;
							lastReferencedSize = referenced_size;

							if (skipToEnd)
							{
								// Advance until there is no next entry (this IS the last fragment).
								unsigned int nextSize; float nextDur;
								if (!pMediaStreamContext->IDX.Lookup(fragmentIndex + 1, &nextSize, &nextDur, NULL))
								{
									break;
								}
								fragmentIndex++;
								fragmentTime += fragmentDuration;
								pMediaStreamContext->fragmentOffset += referenced_size;
							}
							else if (skipTime >= fragmentDuration - FLOATING_POINT_EPSILON)
							{
								fragmentIndex++;
								skipTime -= fragmentDuration;
								fragmentTime += fragmentDuration;
								pMediaStreamContext->fragmentOffset += referenced_size;
							}
							else
							{
								// skipTime < fragmentDuration: cannot cross this fragment boundary;
								// stop here, same as SegmentList behaviour.
								skipTime = 0;
								break;
							}
						}
						else if (skipToEnd)
						{
							// Lookup returned false: back up to the last valid entry.
							fragmentTime -= lastFragmentDuration;
							pMediaStreamContext->fragmentOffset -= lastReferencedSize;
							fragmentIndex--;
							break;
						}
						else
						{
							// done with index
							pMediaStreamContext->IDX.Clear();
							pMediaStreamContext->eos = true;
							break;
						}
					}

					mFirstPTS = fragmentTime;
					if (!pMediaStreamContext->eos)
					{
						//updated seeked position
						pMediaStreamContext->fragmentIndex = fragmentIndex;
						pMediaStreamContext->fragmentTime = mPeriodStartTime + (fragmentTime - presentationTimeOffsetSec);
					}
				}
			}
			else
			{
				pMediaStreamContext->eos = true;
			}
		}
		else
		{
		ISegmentList *segmentList = pMediaStreamContext->representation->GetSegmentList();
		if (segmentList)
		{
			AAMPLOG_INFO("Enter : fragmentIndex %d skipTime %f",
					pMediaStreamContext->fragmentIndex, skipTime);
			const std::vector<ISegmentURL*> segmentURLs = segmentList->GetSegmentURLs();
			double segmentDuration = 0;
			if(!segmentURLs.empty())
			{
				std::map<string,string> rawAttributes = segmentList->GetRawAttributes();
				uint32_t timescale = segmentList->GetTimescale();
				bool isFogTsb = !(rawAttributes.find("customlist") == rawAttributes.end());
				if(!isFogTsb)
				{
					segmentDuration = ComputeFragmentDuration( segmentList->GetDuration() , timescale);
				}
				else if(pMediaStreamContext->type == eTRACK_AUDIO)
				{
					MediaStreamContext *videoContext = mMediaStreamContext[eMEDIATYPE_VIDEO].get();
					if(videoContext != NULL)
					{
						const std::vector<ISegmentURL*> vidSegmentURLs = videoContext->representation->GetSegmentList()->GetSegmentURLs();
						if(!vidSegmentURLs.empty())
						{
							string videoStartStr = vidSegmentURLs.at(0)->GetRawAttributes().at("s");
							string audioStartStr = segmentURLs.at(0)->GetRawAttributes().at("s");
							long long videoStart = stoll(videoStartStr);
							long long audioStart = stoll(audioStartStr);
							long long diff = audioStart - videoStart;
							AAMPLOG_WARN("Printing diff value for adjusting %lld",diff);
							if(diff > 0)
							{
								double diffSeconds = double(diff) / timescale;
								skipTime -= diffSeconds;
							}
						}
						else
						{
							AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Video SegmentUrl is empty");
						}
					}
					else
					{
						AAMPLOG_WARN("videoContext is null");  //CID:82361 - Null Returns
					}
				}

				while ((skipTime != 0) || skipToEnd)
				{
					if ((pMediaStreamContext->fragmentIndex >= segmentURLs.size()) || (pMediaStreamContext->fragmentIndex < 0))
					{
						pMediaStreamContext->eos = true;
						break;
					}
					else
					{
						//Calculate the individual segment duration for fog tsb
						if(isFogTsb)
						{
							ISegmentURL* segmentURL = segmentURLs.at(pMediaStreamContext->fragmentIndex);
							string durationStr = segmentURL->GetRawAttributes().at("d");
							uint32_t duration = (uint32_t)stoull(durationStr);
							segmentDuration = ComputeFragmentDuration(duration,timescale);
						}
						if (skipToEnd)
						{
							if ((pMediaStreamContext->fragmentIndex + 1) >= segmentURLs.size())
							{
								break;
							}

							pMediaStreamContext->fragmentIndex++;
							pMediaStreamContext->fragmentTime += segmentDuration;
						}
						else if (skipTime >= segmentDuration)
						{
							pMediaStreamContext->fragmentIndex++;
							skipTime -= segmentDuration;
							pMediaStreamContext->fragmentTime += segmentDuration;
						}
						else if (-(skipTime) >= segmentDuration)
						{
							pMediaStreamContext->fragmentIndex--;
							skipTime += segmentDuration;
							pMediaStreamContext->fragmentTime -= segmentDuration;
						}
						else
						{
							skipTime = 0;
							break;
						}
					}
				}
			}
			else
			{
				AAMPLOG_WARN("StreamAbstractionAAMP_MPD: SegmentUrl is empty");
			}

			AAMPLOG_INFO("Exit : fragmentIndex %d segmentDuration %f",
					pMediaStreamContext->fragmentIndex, segmentDuration);
		}
		else
		{
			if(pMediaStreamContext->mediaType == eMEDIATYPE_SUBTITLE)
			{
				//Updating fragmentTime and fragmentDescriptor.Time with firstPTS
				//CacheFragment is called with both fragmentTime and fragmentDescriptor.Time
				pMediaStreamContext->fragmentTime = GetFirstPTS();
				pMediaStreamContext->fragmentDescriptor.Time = GetFirstPTS();

			}
			else
				AAMPLOG_ERR("not-yet-supported mpd format");
		}
		}
	}
	return skipTime;
}


void StreamAbstractionAAMP_MPD::ProcessManifestHeaderResponse(ManifestDownloadResponsePtr mpdDnldResp,
			bool init)
{
	if(aamp->IsEventListenerAvailable(AAMP_EVENT_HTTP_RESPONSE_HEADER) && (aamp->manifestHeadersNeeded.size()))
	{
		std::vector<std::string> manifestResponseHeader	=	mpdDnldResp->GetManifestDownloadHeaders();
		if(manifestResponseHeader.size())
		{
			// clear the existing response header, to pack new response header
			aamp->httpHeaderResponses.clear();
			std::vector<std::string> headersNeeded 			=	aamp->manifestHeadersNeeded;

			for ( std::string header : headersNeeded )
			{
				header.erase(std::remove_if(header.begin(), header.end(), ::isspace),header.end()); // normalize - strip whitespace
				for ( std::string availHeader : manifestResponseHeader )
				{
					auto delim = availHeader.find(':');
					if (delim != std::string::npos)
					{
						std::string headerString = availHeader.substr(0, delim); // normalize - strip whitespace
						headerString.erase(std::remove_if(headerString.begin(), headerString.end(), ::isspace),headerString.end());
						if(headerString == header)
						{
							aamp->httpHeaderResponses[header] = availHeader.substr(header.length()+2);
							break;
						}
					}
				}
			}
			// HTTP Response header needs to be sent to app when:
			// 1. HTTP header response event listener is available
			// 2. HTTP header response values are present
			// 3. Manifest refresh has happened during Live
			// Sending response after ProcessPlaylist is done
			// send the http response header values if available
			// For Init , message need to be sent after changing the state to PREPARING
			if(!init && !aamp->httpHeaderResponses.empty()) {
				aamp->SendHTTPHeaderResponse();
			}
		}
	}
}

/**
 * @brief Process Metadata from the manifest
 * @retval None
*/
void StreamAbstractionAAMP_MPD::ProcessMetadataFromManifest( ManifestDownloadResponsePtr mpdDnldResp, bool init)
{
	vector<std::string> locationUrl;
	AampMPDParseHelperPtr respParseHelper = mpdDnldResp->GetMPDParseHelper();
	// Store the mpd pointer which is already parsed in the MPDDownloader
	dash::mpd::IMPD *tmpMPD			=	mpdDnldResp->mMPDInstance.get();

	if (tmpMPD)
	{
		Node *root			=	mpdDnldResp->mRootNode;
		//If bulk metadata is enabled for live, all metadata should be reported as bulkmetadata event
		//and player should not send the same  events again.
		bool bMetadata		=	ISCONFIGSET(eAAMPConfig_BulkTimedMetaReport) || ISCONFIGSET(eAAMPConfig_BulkTimedMetaReportLive);
		FindTimedMetadata((dash::mpd::MPD *)tmpMPD, root, respParseHelper, init, bMetadata);
		if(!init)
		{
			aamp->ReportTimedMetadata(false);
		}
		// get Network time
		respParseHelper->SetHasServerUtcTime(mTimeSyncClient.FindServerUTCTime(aamp,root));
		respParseHelper->SetLocalTimeDelta(mTimeSyncClient.GetDelta());
		// Find the gaps in the Period
		if(mIsFogTSB && ISCONFIGSET(eAAMPConfig_InterruptHandling))
		{
			FindPeriodGapsAndReport(respParseHelper);
		}

		if (ISCONFIGSET(eAAMPConfig_ProcessLicenseFromEAP) && mIsLiveManifest)
		{
			ProcessLicenseFromEAP(mpdDnldResp);
		}

		// Process VSS stream
		if(aamp->mIsVSS)
		{
			CheckForVssTags();
			if(!init)
			{
				ProcessVssLicenseRequest();
			}
		}
		// Process and send manifest http headers
		ProcessManifestHeaderResponse(std::move(mpdDnldResp), init);
	}
}

/**
 * @brief Function to process non-VSS early available periods and queue content protection for all adaptation sets
 */
void StreamAbstractionAAMP_MPD::ProcessLicenseFromEAP(ManifestDownloadResponsePtr mpdDnldResp)
{
	if (!mpdDnldResp)
	{
		return;
	}

	AampMPDParseHelperPtr mpdParseHelper = mpdDnldResp->GetMPDParseHelper();
	if (!mpdParseHelper)
	{
		AAMPLOG_WARN("Skipping early available period processing due to null MPD parse helper");
		return;
	}

	std::vector<IPeriod*> earlyPeriods;
	GetEarlyAvailablePeriods(earlyPeriods, mpdParseHelper);

	if (earlyPeriods.empty())
	{
		AAMPLOG_DEBUG("Early available period scan complete. detected=0");
		return;
	}

	IPeriod *period = earlyPeriods.front();
	if (!period)
	{
		AAMPLOG_WARN("Null period pointer in early available periods list");
		return;
	}
	const std::string& periodId = period->GetId();
	if (std::find(mEarlyAvailablePeriodIds.begin(), mEarlyAvailablePeriodIds.end(), periodId) == mEarlyAvailablePeriodIds.end())
	{
		mEarlyAvailablePeriodIds.push_back(periodId);
		AAMPLOG_INFO("Early available period detected: id=%s adaptationSets=%zu", periodId.c_str(), period->GetAdaptationSets().size());
	}
	else
	{
		AAMPLOG_DEBUG("Early available period scan complete. already detected id=%s", periodId.c_str());
	}
	const std::vector<IAdaptationSet *>& adaptationSets = period->GetAdaptationSets();
	for (size_t adaptationSetIdx = 0; adaptationSetIdx < adaptationSets.size(); adaptationSetIdx++)
	{
		IAdaptationSet *adaptationSet = adaptationSets.at(adaptationSetIdx);
		if (!adaptationSet)
		{
			continue;
		}
		AampMediaType mediaType = eMEDIATYPE_DEFAULT;
		if (mpdParseHelper->IsContentType(adaptationSet, eMEDIATYPE_VIDEO))
		{
			mediaType = eMEDIATYPE_VIDEO;
		}
		else if (mpdParseHelper->IsContentType(adaptationSet, eMEDIATYPE_AUDIO))
		{
			mediaType = eMEDIATYPE_AUDIO;
		}
		else if (mpdParseHelper->IsContentType(adaptationSet, eMEDIATYPE_SUBTITLE))
		{
			mediaType = eMEDIATYPE_SUBTITLE;
		}
		else
		{
			continue;
		}
		AAMPLOG_INFO("QueueContentProtection for early period id=%s adaptationSetIdx=%zu mediaType=%d", period->GetId().c_str(), adaptationSetIdx, mediaType);
		QueueContentProtection(period, static_cast<uint32_t>(adaptationSetIdx), mediaType, false, false);
	}
}


/**
 * @brief Get mpd object of manifest
 * @retval AAMPStatusType indicates if success or fail
*/
AAMPStatusType StreamAbstractionAAMP_MPD::GetMPDFromManifest( ManifestDownloadResponsePtr mpdDnldResp, bool init)
{
	AAMPStatusType ret = eAAMPSTATUS_MANIFEST_PARSE_ERROR;
	vector<std::string> locationUrl;
	// Store the mpd pointer which is already parsed in the MPDDownloader
	dash::mpd::IMPD *tmpMPD			=	mpdDnldResp->mMPDInstance.get();

	if (tmpMPD)
	{
		this->mpd	=	tmpMPD;
		// Parse for generic parameters
		mMPDParseHelper	=	mpdDnldResp->GetMPDParseHelper();

		// this flag for current state of manifest ( Linear to VOD can happen)
		if((mMPDParseHelper->IsLiveManifest() != mIsLiveManifest) && !init )
		{
			AAMPLOG_INFO("Linear to Vod transition , update the manifest state");
			mUpdateManifestState = true;
		}
		else
		{
			mUpdateManifestState = false;
		}
		mIsLiveManifest		=	mMPDParseHelper->IsLiveManifest();
		aamp->SetIsLive(mIsLiveManifest);

		if(init)
		{
			// to be updated only for Init , state of the stream when playback started
			mIsLiveStream	=	mIsLiveManifest;
		}

		/* All manifest requests after the first should
		* reference the url from the Location _element_. This is per MPEG
		* specification */
		locationUrl = this->mpd->GetLocations();
		if( !locationUrl.empty() )
		{
			aamp->SetManifestUrl(locationUrl[0].c_str());
		}

		mLastPlaylistDownloadTimeMs = mpdDnldResp->mLastPlaylistDownloadTimeMs;
		if(ISCONFIGSET(eAAMPConfig_EnableClientDai))
		{
			// Gate on mIsLiveManifest (refreshed every manifest download) rather than
			// mIsLiveStream (frozen at init-time) so that a CDVR dynamic→static
			// transition is detected correctly.
			if (!mIsLiveManifest)
			{
				AAMPLOG_INFO("Setting MPD helper for static manifest content");
				mCdaiObject->SetBaseMPDParseHelper(mMPDParseHelper);
			}
			else
			{
				// Manifest is currently live; clear any stale helper that may have
				// been set during a previous static playback on the same mCdaiObject
				// so it is not incorrectly used as the static-manifest gate.
				mCdaiObject->SetBaseMPDParseHelper(nullptr);
			}
			AAMPLOG_INFO("Placing ads for %s stream", mIsLiveManifest ? "live" : "static manifest");
			// Place only once any in-flight ad fulfilment has resolved, else the ad is missed for this break.
			mCdaiObject->WaitForAdFulfilmentIdle();
			mCdaiObject->PlaceAds(mMPDParseHelper);
		}

		ret = AAMPStatusType::eAAMPSTATUS_OK;
	}
	else
	{
		ret = AAMPStatusType::eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
	}
	return ret;
}


/**
 * @brief Parse XML NS
 * @param fullName full name of node
 * @param[out] ns namespace
 * @param[out] name name after :
 */
static void ParseXmlNS(const std::string& fullName, std::string& ns, std::string& name)
{
	size_t found = fullName.find(':');
	if (found != std::string::npos)
	{
		ns = fullName.substr(0, found);
		name = fullName.substr(found+1);
	}
	else
	{
		ns = "";
		name = fullName;
	}
}

/**
 * @brief Get the DRM preference value.
 * @return The preference level for the DRM type.
 */
int StreamAbstractionAAMP_MPD::GetDrmPrefs(const std::string& uuid)
{
	auto iter = mDrmPrefs.find(uuid);

	if (iter != mDrmPrefs.end())
	{
		return iter->second;
	}

	return 0; // Unknown DRM
}

/**
 * @brief Get the UUID of preferred DRM.
 * @return The UUID of preferred DRM
 */
std::string StreamAbstractionAAMP_MPD::GetPreferredDrmUUID()
{
	int selectedPref = 0;
	std::string selectedUuid = "";
	for (const auto& iter : mDrmPrefs)
	{
		if( iter.second > selectedPref){
			selectedPref = iter.second;
			selectedUuid = iter.first;
		}
	}
	return selectedUuid; // return uuid of preferred DRM
}

/**
 * @brief Create DRM helper from ContentProtection
 * @retval shared_ptr of DrmHelper
 */
DrmHelperPtr StreamAbstractionAAMP_MPD::CreateDrmHelper(const IAdaptationSet * adaptationSet,AampMediaType mediaType)
{
	const vector<IDescriptor*> contentProt = mMPDParseHelper->GetContentProtection(adaptationSet);
	unsigned char* data = NULL;
	unsigned char *outData = NULL;
	size_t outDataLen  = 0;
	size_t dataLength = 0;
	DrmHelperPtr tmpDrmHelper;
	DrmHelperPtr drmHelper = nullptr;
	DrmInfo drmInfo;
	std::string contentMetadata;
	std::string cencDefaultData;
	bool forceSelectDRM = false;
	const char *pMp4Protection = "mpeg:dash:mp4protection";

	AAMPLOG_TRACE("[HHH] contentProt.size=%zu", contentProt.size());
	for (unsigned iContentProt = 0; iContentProt < contentProt.size(); iContentProt++)
	{
		// extract the UUID
		std::string schemeIdUri = contentProt.at(iContentProt)->GetSchemeIdUri();
		if(schemeIdUri.find(pMp4Protection) != std::string::npos )
		{
			std::string Value = contentProt.at(iContentProt)->GetValue();
			//ToDo check the value key and use the same along with custom attribute such as default_KID
			auto attributesMap = contentProt.at(iContentProt)->GetRawAttributes();
			if(attributesMap.find("cenc:default_KID") != attributesMap.end())
			{
				cencDefaultData=attributesMap["cenc:default_KID"];
				AAMPLOG_INFO("cencDefaultData= %s", cencDefaultData.c_str());
			}
		}

		// Look for UUID in schemeIdUri by matching any UUID to maintain backwards compatibility
		std::regex rgx(".*([0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[1-5][0-9a-fA-F]{3}-[89abAB][0-9a-fA-F]{3}-[0-9a-fA-F]{12}).*");
		std::smatch uuid;
		if (!std::regex_search(schemeIdUri, uuid, rgx))
		{
			AAMPLOG_WARN("(%s) got schemeID empty at ContentProtection node-%d", GetMediaTypeName(mediaType), iContentProt);
			continue;
		}

		drmInfo.method = eMETHOD_AES_128;
		drmInfo.mediaFormat = eMEDIAFORMAT_DASH;
		drmInfo.systemUUID = uuid[1];
		drmInfo.bPropagateUriParams = ISCONFIGSET(eAAMPConfig_PropagateURIParam);
		drmInfo.bDecryptClearSamplesRequired = aamp->isDecryptClearSamplesRequired();

		//Convert UUID to all lowercase
		std::transform(drmInfo.systemUUID.begin(), drmInfo.systemUUID.end(), drmInfo.systemUUID.begin(), [](unsigned char ch){ return std::tolower(ch); });

		// Extract the PSSH data
		const vector<INode*> node = contentProt.at(iContentProt)->GetAdditionalSubNodes();
		if (!node.empty())
		{
			for(int i=0; i < node.size(); i++)
			{
				std::string tagName = node.at(i)->GetName();
				/**< PSSH Data can be represented in <mspr:pro> tag also in PR
				 * reference : https://docs.microsoft.com/en-us/playready/specifications/mpeg-dash-playready#2-playready-dash-content-protection-scheme
				*/
				/*** TODO: Enable the condition after OCDM support added  */
				/** if ((tagName.find("pssh") != std::string::npos) || (tagName.find("mspr:pro") != std::string::npos))*/
				if (tagName.find("pssh") != std::string::npos)
				{
					string psshData = node.at(i)->GetText();
					data = base64_Decode( psshData.c_str(), &dataLength, psshData.length() );
					if (0 == dataLength)
					{
						AAMPLOG_WARN("base64_Decode of pssh resulted in 0 length");
						if (data)
						{
							free(data);
							data = NULL;
						}
					}
					else
					{
						/**< Time being giving priority to cenc:ppsh if it is present */
						break;
					}
				}
				else if (tagName.find("mspr:pro") != std::string::npos)
				{
					AAMPLOG_WARN("Unsupported PSSH data format - MSPR found in manifest");
				}
			}
		}

		// A special PSSH is used to signal data to append to the widevine challenge request
		if (drmInfo.systemUUID == CONSEC_AGNOSTIC_UUID)
		{
			if (data)
			{
				contentMetadata = DrmUtils::extractWVContentMetadataFromPssh((const char*)data, (int)dataLength);
				free(data);
								data = NULL;
			}
			else
			{
				AAMPLOG_WARN("data is NULL");
			}
			continue;
		}

		if (aamp->mIsWVKIDWorkaround && drmInfo.systemUUID == CLEARKEY_UUID ){
			/* WideVine KeyID workaround present , UUID change from clear key to widevine **/
			AAMPLOG_INFO("WideVine KeyID workaround present, processing KeyID from clear key to WV Data");
			drmInfo.systemUUID = WIDEVINE_UUID;
			forceSelectDRM = true; /** Need this variable to understand widevine has chosen **/
			outData = aamp->ReplaceKeyIDPsshData(data, dataLength, outDataLen );
			if (outData){
				if(data) free(data);
				data = 	outData;
				dataLength = outDataLen;
			}
		}

		// Try and create a DRM helper
		if (!DrmHelperEngine::getInstance().hasDRM(drmInfo))
		{
			AAMPLOG_WARN("(%s) Failed to locate DRM helper for UUID %s", GetMediaTypeName(mediaType), drmInfo.systemUUID.c_str());
			/** Preferred DRM configured and it is failed hhen exit here */
			if(aamp->isPreferredDRMConfigured && (GetPreferredDrmUUID() == drmInfo.systemUUID) && !aamp->mIsWVKIDWorkaround){
				AAMPLOG_ERR("(%s) Preferred DRM Failed to locate with UUID %s", GetMediaTypeName(mediaType), drmInfo.systemUUID.c_str());
				if (data)
				{
					free(data);
					data = NULL;
				}
				break;
			}
		}
		else if (data && dataLength)
		{
			tmpDrmHelper = DrmHelperEngine::getInstance().createHelper(drmInfo);

			if (!tmpDrmHelper->parsePssh(data, (uint32_t)dataLength))
			{
				AAMPLOG_WARN("(%s) Failed to Parse PSSH from the DRM InitData", GetMediaTypeName(mediaType));
			}
			else
			{
				if (forceSelectDRM){
					AAMPLOG_INFO("(%s) If Widevine DRM Selected due to Widevine KeyID workaround",
						GetMediaTypeName(mediaType));
					drmHelper = std::move(tmpDrmHelper);
					/** No need to progress further**/
					free(data);
					data = NULL;
					break;
				}

				// Track the best DRM available to use
				else if ((!drmHelper) || (GetDrmPrefs(drmInfo.systemUUID) > GetDrmPrefs(drmHelper->getUuid())))
				{
					AAMPLOG_MIL("(%s) Created DRM helper for UUID %s and best to use", GetMediaTypeName(mediaType), drmInfo.systemUUID.c_str());
					drmHelper = tmpDrmHelper;
				}
			}
		}
		else
		{
			AAMPLOG_WARN("(%s) No PSSH data available from the stream for UUID %s", GetMediaTypeName(mediaType), drmInfo.systemUUID.c_str());
			/** Preferred DRM configured and it is failed then exit here */
			if(aamp->isPreferredDRMConfigured && (GetPreferredDrmUUID() == drmInfo.systemUUID)&& !aamp->mIsWVKIDWorkaround){
				AAMPLOG_ERR("(%s) No PSSH data available for Preferred DRM with UUID  %s", GetMediaTypeName(mediaType), drmInfo.systemUUID.c_str());
				if (data)
				{
					free(data);
					data = NULL;
				}
				break;
			}
		}

		if (data)
		{
			free(data);
			data = NULL;
		}
	}

	if(drmHelper)
	{
		drmHelper->setDrmMetaData(contentMetadata);
		drmHelper->setDefaultKeyID(cencDefaultData);
	}
	return drmHelper;
}

/**
* @brief Function to Process deferred VSS license requests
*/
void StreamAbstractionAAMP_MPD::ProcessVssLicenseRequest()
{
	std::vector<IPeriod*> vssPeriods;
	// Collect only new vss periods from manifest
	GetAvailableVSSPeriods(vssPeriods);
	for (auto tempPeriod : vssPeriods)
	{
		if (NULL != tempPeriod)
		{
			// Save new period ID and create DRM helper for that
			mEarlyAvailablePeriodIds.push_back(tempPeriod->GetId());
			DrmHelperPtr drmHelper = CreateDrmHelper(tempPeriod->GetAdaptationSets().at(0), eMEDIATYPE_VIDEO);
			// Identify key ID from parsed PSSH data
			std::vector<uint8_t> keyIdArray;
			drmHelper->getKey(keyIdArray);

			if (!keyIdArray.empty())
			{
				std::string keyIdDebugStr = AampLogManager::getHexDebugStr(keyIdArray);
				AAMPLOG_INFO("New VSS Period : %s Key ID: %s", tempPeriod->GetId().c_str(), keyIdDebugStr.c_str());
				QueueContentProtection(tempPeriod, 0, eMEDIATYPE_VIDEO, true, true);
			}
			else
			{
				AAMPLOG_WARN("Failed to get keyID for vss common key EAP");
			}
		}
	}
}

/**
 * @fn QueueContentProtection
 * @param[in] period - period
 * @param[in] adaptationSetIdx - adaptation set index
 * @param[in] mediaType - media type
 * @param[in] qGstProtectEvent - Flag denotes if GST protection event should be queued in sink
 * @brief queue content protection for the given adaptation set
 * @retval true on success
 */
void StreamAbstractionAAMP_MPD::QueueContentProtection(IPeriod* period, uint32_t adaptationSetIdx, AampMediaType mediaType, bool qGstProtectEvent, bool isVssPeriod)
{
	if (period)
	{
		if( adaptationSetIdx < period->GetAdaptationSets().size() )
		{
			IAdaptationSet *adaptationSet = period->GetAdaptationSets().at(adaptationSetIdx);
			if (adaptationSet)
			{
				DrmHelperPtr drmHelper = CreateDrmHelper(adaptationSet, mediaType);
				if (drmHelper)
				{
					if (aamp->mDRMLicenseManager)
					{
						AampDRMLicenseManager *licenseMgr = aamp->mDRMLicenseManager;
						if (qGstProtectEvent)
						{
							/** Queue protection event to the pipeline **/
							licenseMgr->QueueProtectionEvent(drmHelper, period->GetId(), adaptationSetIdx, mediaType);
						}
						/** Queue content protection in DRM license fetcher **/
						licenseMgr->QueueContentProtection(std::move(drmHelper), period->GetId(), adaptationSetIdx, mediaType, isVssPeriod);
					}
					AAMPLOG_DEBUG("Marking mediaType %d encrypted from MPD content protection", mediaType);
					aamp->SetTrackEncrypted(mediaType, true);
					hasDrm = true;
					aamp->licenceFromManifest = true;
				}
			}
		}
	}
}

/**
 * @brief Parse CC streamID and language from value
 *
 * @param[in] input - input value
 * @param[out] id - stream ID value
 * @param[out] lang - language value
 * @return void
 */
void ParseCCStreamIDAndLang(std::string input, std::string &id, std::string &lang)
{
	// Expected formats : 	eng;deu
	// 			CC1=eng;CC2=deu
	//			1=lang:eng;2=lang:deu
	//			1=lang:eng;2=lang:eng,war:1,er:1
		size_t delim = input.find('=');
		if (delim != std::string::npos)
		{
				id = input.substr(0, delim);
				lang = input.substr(delim + 1);

		//Parse for additional fields
				delim = lang.find(':');
				if (delim != std::string::npos)
				{
						size_t count = lang.find(',');
						if (count != std::string::npos)
						{
								count = (count - delim - 1);
						}
						lang = lang.substr(delim + 1, count);
				}
		}
		else
		{
				lang = std::move(input);
		}
}

/**
 *   @brief  Initialize TSB reader
 *   @retval true on success
 *   @retval false on failure
 */
AAMPStatusType StreamAbstractionAAMP_MPD::InitTsbReader(TuneType tuneType)
{
	AAMPStatusType retVal = eAAMPSTATUS_OK;
	mTuneType = tuneType;
	double livePlayPosition = aamp->GetLivePlayPosition();
	AAMPLOG_INFO("TuneType:%d seek position: %lfs, livePlayPos: %lfs, Offset: %lfs, culledSeconds from actual manifest: %lf", tuneType, seekPosition, livePlayPosition, aamp->mLiveOffset, mCulledSeconds);
	AampTSBSessionManager* tsbSessionManager = aamp->GetTSBSessionManager();
	if(NULL != tsbSessionManager)
	{
		double position = seekPosition;
		if((eTUNETYPE_SEEKTOLIVE == tuneType) || (seekPosition >= livePlayPosition))
		{
			position = livePlayPosition;
			AAMPLOG_INFO("Adjusting to live play position: %lfs, totalDuration: %lfs", position, aamp->durationSeconds);
			if(AAMP_NORMAL_PLAY_RATE == aamp->rate && !aamp->GetPauseOnFirstVideoFrameDisp())
			{
				mTuneType = eTUNETYPE_SEEKTOLIVE;
				mIsAtLivePoint = true;
			}
			aamp->NotifyOnEnteringLive();
		}

		retVal = tsbSessionManager->InvokeTsbReaders(position, aamp->rate, mTuneType);

		if(eAAMPSTATUS_OK == retVal)
		{
			seekPosition = position;
			mFirstPTS = tsbSessionManager->GetTsbReader(PrimaryMediaType())->GetFirstPTS();
			AAMPLOG_MIL("Updated position: %lfs, pts:%lfs", seekPosition, mFirstPTS);
			if (aamp->IsLocalAAMPTsbInjection())
			{
				for (const AampMediaType mediaType : mActiveTracks.Load())
				{
					if (mMediaStreamContext[mediaType] != NULL)
					{
						mMediaStreamContext[mediaType]->SetLocalTSBInjection(true);
					}
				}
			}
		}
		else
		{
			retVal = eAAMPSTATUS_SEEK_RANGE_ERROR;
		}
	}
	else
	{
		AAMPLOG_ERR("TSBSessionManager not found for seek/trickplay");
		retVal = eAAMPSTATUS_INVALID_PLAYLIST_ERROR;
	}
	return retVal;
}

/**
 *   @brief  Initialize a newly created object.
 *   @note   To be implemented by sub classes
 *   @retval true on success
 *   @retval false on failure
 */
AAMPStatusType StreamAbstractionAAMP_MPD::Init(TuneType tuneType)
{
	bool forceSpeedsChangedEvent = false;
	AAMPStatusType retval = eAAMPSTATUS_OK;
	float currentRate = aamp->rate;
	aamp->CurlInit(eCURLINSTANCE_VIDEO, DEFAULT_CURL_INSTANCE_COUNT, aamp->GetNetworkProxy());
	mCdaiObject->ResetState();
	aamp->SetLLDashChunkMode(false); //Reset ChunkMode
	StreamSink *sink = AampStreamSinkManager::GetInstance().GetStreamSink(aamp);
	if (sink)
	{
		sink->ClearProtectionEvent();
	}
	AampDRMLicenseManager *licenseManager = aamp->mDRMLicenseManager;
	bool forceClearSession = (!ISCONFIGSET(eAAMPConfig_SetLicenseCaching) && (tuneType == eTUNETYPE_NEW_NORMAL));
	licenseManager->clearDrmSession(forceClearSession);
	licenseManager->clearFailedKeyIds();
	licenseManager->setSessionMgrState(SessionMgrState::eSESSIONMGR_ACTIVE);
	licenseManager->setLicenseRequestAbort(false);
	aamp->licenceFromManifest = false;
	bool newTune = aamp->IsNewTune();

	if(newTune)
	{
		//Clear previously stored vss early period ids
		mEarlyAvailablePeriodIds.clear();
	}

	aamp->IsTuneTypeNew = newTune;

	bool pushEncInitFragment = newTune || (eTUNETYPE_RETUNE == tuneType) || aamp->mbDetached;
	if(aamp->mbDetached){
			/* No more needed reset it **/
			aamp->mbDetached = false;
	}

	for (int i = 0; i < AAMP_TRACK_COUNT; i++)
	{
		aamp->SetCurlTimeout(aamp->mNetworkTimeoutMs, (AampCurlInstance)i);
	}

	AAMPStatusType ret= eAAMPSTATUS_OK;
	if (aamp->IsAsyncTuneAbortSupported())
	{
		aamp->initialManifestFetchInProgress=true;	// Signal to any stop process that a manifest download can be aborted
	}
	if (aamp->IsAsyncTuneAbortRequired())
	{
		AAMPLOG_WARN("Manifest download will be skipped since we are already stopping");
		ret = eAAMPSTATUS_MANIFEST_DOWNLOAD_ABORTED;
	}
	else
	{
		// This may get terminated by Release from Stop(), returning eAAMPSTATUS_MANIFEST_DOWNLOAD_ABORTED
		// Note: if we abort then any fog tsb will not get deleted in SendErrorEvent (which is not called). We will do this in PrivateInstanceAAMP::Stop
		ret = FetchDashManifest();
	}
	aamp->initialManifestFetchInProgress=false;

	if (ret != eAAMPSTATUS_OK)
	{
		AAMPLOG_WARN("Manifest download failed or was aborted, code = %s", statusName(ret));
	}
	else
	{
		// If stop was called too late to abort in the progress callback then abort now
		if (aamp->IsAsyncTuneAbortRequired())
		{
			ret = eAAMPSTATUS_MANIFEST_DOWNLOAD_ABORTED;
			AAMPLOG_WARN("A stop has been requested during completed manifest download, so abort");
		}
	}

	if (ret == eAAMPSTATUS_OK)
	{
		std::string manifestUrl = aamp->GetManifestUrl();
		mMaxTracks = (currentRate == AAMP_NORMAL_PLAY_RATE) ? AAMP_TRACK_COUNT : 1;
		double offsetFromStart = seekPosition;
		uint64_t durationMs = 0;
		mActiveTracks.Clear();
		bool mpdDurationAvailable = false;
		std::string tempString;
		// Start the worker threads for each track
		InitializeWorkers();
		if(mpd == NULL)
		{
			AAMPLOG_WARN("mpd is null");  //CID:81139 , 81645 ,82315.83556- Null Returns
			return ret;
		}

		durationMs = mMPDParseHelper->GetMediaPresentationDuration();
		if(durationMs != 0)
		{
			mpdDurationAvailable = true;
		}

		mIsLiveStream = mMPDParseHelper->IsLiveManifest();
		aamp->SetIsLive(mIsLiveStream);
		if(newTune)
		{
			aamp->SetIsLiveStream(mIsLiveStream);
		}
		if(mMPDParseHelper->IsFogMPD())
		{
			mCdaiObject->mIsFogTSB = mIsFogTSB	=  true;
		}

		if(ContentType_UNKNOWN == aamp->GetContentType())
		{
			if(mIsLiveStream)
				aamp->SetContentType("LINEAR_TV");
			else
				aamp->SetContentType("VOD");
		}

		// Validate tune type
		// (need to find a better way to do this)
		if (tuneType == eTUNETYPE_NEW_NORMAL)
		{
			if(!mIsLiveStream && !aamp->mIsDefaultOffset)
			{
				tuneType = eTUNETYPE_NEW_END;
			}
		}

		if(mIsLiveStream)
		{
			/** Set preferred live Offset*/
			aamp->mIsStream4K = GetPreferredLiveOffsetFromConfig();
			/*LL DASH VERIFICATION START*/
			ret = EnableAndSetLiveOffsetForLLDashPlayback((MPD*)this->mpd);
			if(eAAMPSTATUS_OK != ret && ret == eAAMPSTATUS_MANIFEST_PARSE_ERROR)
			{
				aamp->SendErrorEvent(AAMP_TUNE_INVALID_MANIFEST_FAILURE);
				return ret;
			}

			if (aamp->mIsVSS)
			{
				std::string vssVirtualStreamId = GetVssVirtualStreamID();

				if (!vssVirtualStreamId.empty())
				{
					AAMPLOG_INFO("Virtual stream ID :%s", vssVirtualStreamId.c_str());
					aamp->SetVssVirtualStreamID(std::move(vssVirtualStreamId));
				}
			}


			mMinUpdateDurationMs		=	mMPDParseHelper->GetMinUpdateDurationMs();
			mAvailabilityStartTime		=	mMPDParseHelper->GetAvailabilityStartTime();
			mTSBDepth					=	mMPDParseHelper->GetTSBDepth();
			mPresentationOffsetDelay	=	mMPDParseHelper->GetPresentationOffsetDelay();
			AAMPLOG_MIL("StreamAbstractionAAMP_MPD: AvailabilityStartTime=%f", mAvailabilityStartTime);

			mFirstPeriodStartTime = mMPDParseHelper->GetPeriodStartTime(0,mLastPlaylistDownloadTimeMs);
			if(aamp->mProgressReportOffset < 0)
			{
				// Progress offset for relative position, default value will be -1, since 0 is a possible offset.
				aamp->mProgressReportOffset = mFirstPeriodStartTime;
				aamp->mProgressReportAvailabilityOffset = mAvailabilityStartTime;
			}

			AAMPLOG_MIL("StreamAbstractionAAMP_MPD: MPD minupdateduration val %" PRIu64 " seconds mTSBDepth %f mPresentationOffsetDelay :%f StartTimeFirstPeriod: %lf offsetStartTime: %lf",  mMinUpdateDurationMs/1000, mTSBDepth, mPresentationOffsetDelay, mFirstPeriodStartTime, aamp->mProgressReportOffset);

			aamp->mTsbDepthMs = CONVERT_SEC_TO_MS(mTSBDepth);

		}

		for (int i = 0; i < mMaxTracks; i++)
		{
			mMediaStreamContext[i] = std::make_unique<MediaStreamContext>((TrackType)i, this, aamp, GetMediaTypeName(AampMediaType(i)));
			mMediaStreamContext[i]->fragmentDescriptor.manifestUrl = manifestUrl;
			mMediaStreamContext[i]->mediaType = (AampMediaType)i;
			mMediaStreamContext[i]->representationIndex = -1;
		}

		std::vector<PeriodInfo> currMPDPeriodDetails;
		uint64_t durMs = 0;
		UpdateMPDPeriodDetails(currMPDPeriodDetails,durMs);
		mMPDParseHelper->SetMPDPeriodDetails(currMPDPeriodDetails);

		uint64_t nextPeriodStart = 0;
		double currentPeriodStart = 0;
		double prevPeriodEndMs = 0; // used to find gaps between periods
		int numPeriods = (int)mMPDParseHelper->GetNumberOfPeriods();
		bool seekPeriods = true;

		if (!aamp->IsUninterruptedTSB())
		{
			double culled = aamp->culledSeconds;
			UpdateCulledAndDurationFromPeriodInfo(currMPDPeriodDetails);
			culled = aamp->culledSeconds - culled;
			if (culled > 0 && !newTune)
			{
				// Adjust the additional culled seconds from offset
				offsetFromStart -= culled;
				if(offsetFromStart < 0)
				{
					offsetFromStart = 0;
					AAMPLOG_WARN("Resetting offset from start to 0");
				}
			}
		}
		if (eTUNETYPE_NEW_NORMAL == tuneType)
		{
			double currentTime = NOW_STEADY_TS_SECS_FP;
			aamp->mLiveEdgeDeltaFromCurrentTime = currentTime - aamp->mAbsoluteEndPosition;
			AAMPLOG_INFO("currentTime %lfs mAbsoluteEndPosition %lfs mLiveEdgeDeltaFromCurrentTime %lfs", currentTime, aamp->mAbsoluteEndPosition, aamp->mLiveEdgeDeltaFromCurrentTime );
		}
		for (unsigned iPeriod = 0; iPeriod < numPeriods; iPeriod++)
		{//TODO -  test with streams having multiple periods.
			IPeriod *period = mpd->GetPeriods().at(iPeriod);
			if(IsEmptyPeriod(iPeriod))
			{
				// Empty Period . Ignore processing, continue to next.
				continue;
			}
			std::string tempString = period->GetDuration();
			double  periodStartMs = 0;
			double periodDurationMs = 0;
			periodDurationMs =mMPDParseHelper->aamp_GetPeriodDuration(iPeriod, mLastPlaylistDownloadTimeMs);
			if (!mpdDurationAvailable)
			{
				durationMs += periodDurationMs;
				 AAMPLOG_INFO("Updated duration %lf seconds", ((double) durationMs/1000));
			 }

			if(offsetFromStart >= 0 && seekPeriods)
			{
				tempString = period->GetStart();
				if(!tempString.empty() && !aamp->IsUninterruptedTSB())
				{
					periodStartMs = ParseISO8601Duration( tempString.c_str() );
				}
				else if (periodDurationMs)
				{
					periodStartMs = nextPeriodStart;
				}

				if(aamp->IsLiveStream() && !aamp->IsUninterruptedTSB() && iPeriod == 0)
				{
					// Adjust start time wrt presentation time offset.
					if(!aamp->IsLive() && mAvailabilityStartTime > 0 )
					{
						periodStartMs += aamp->culledSeconds;
					}
					else
					{
						periodStartMs += (mMPDParseHelper->aamp_GetPeriodStartTimeDeltaRelativeToPTSOffset(period) * 1000);
					}
				}

				double periodStartSeconds = periodStartMs/1000;
				double periodDurationSeconds = (double)periodDurationMs / 1000;
				if (periodDurationMs != 0)
				{
					double periodEnd = periodStartMs + periodDurationMs;
					nextPeriodStart += periodDurationMs; // set the value here, nextPeriodStart is used below to identify "Multi period assets with no period duration" if it is set to ZERO.

					// check for gaps between periods
					if(prevPeriodEndMs > 0)
					{
						double periodGap = (periodStartMs - prevPeriodEndMs)/ 1000; // current period start - prev period end will give us GAP between period
						if(std::abs(periodGap) > 0 ) // ohh we have GAP between last and current period
						{
							offsetFromStart -= periodGap; // adjust offset to accommodate gap
							if(offsetFromStart < 0 ) // this means offset is between gap, set to start of currentPeriod
							{
								offsetFromStart = 0;
							}
							AAMPLOG_WARN("GAP between period found :GAP:%f  mCurrentPeriodIdx %d currentPeriodStart %f offsetFromStart %f",
								periodGap, mCurrentPeriodIdx, periodStartSeconds, offsetFromStart);
						}
						if(!mIsLiveStream && periodGap > 0 )
						{
							//increment period gaps to notify partner apps during manifest parsing for VOD assets
							aamp->IncrementGaps();
						}
					}
					prevPeriodEndMs = periodEnd; // store for future use
					currentPeriodStart = periodStartSeconds;
					mCurrentPeriodIdx = iPeriod;
					if (periodDurationSeconds <= offsetFromStart && iPeriod < (numPeriods - 1))
					{
						offsetFromStart -= periodDurationSeconds;
						AAMPLOG_WARN("Skipping period %d seekPosition %f periodEnd %f offsetFromStart %f", iPeriod, seekPosition, periodEnd, offsetFromStart);
						continue;
					}
					else
					{
						seekPeriods = false;
					}
				}
				else if(periodStartSeconds <= offsetFromStart)
				{
					mCurrentPeriodIdx = iPeriod;
					currentPeriodStart = periodStartSeconds;
				}
			}
		}

		//Check added to update offsetFromStart for
		//Multi period assets with no period duration
		if(0 == nextPeriodStart)
		{
			offsetFromStart -= currentPeriodStart;
		}
		bool segmentTagsPresent = true;
		//The OR condition is added to see if segment info is available in live MPD
		//else we need to calculate fragments based on time
		if (0 == durationMs || (mpdDurationAvailable && mIsLiveStream && !mIsFogTSB))
		{
			durationMs = mMPDParseHelper->GetDurationFromRepresentation();
			AAMPLOG_WARN("Duration after GetDurationFromRepresentation %" PRIu64 " seconds", durationMs/1000);
		}

		if(0 == durationMs)
		{
			segmentTagsPresent = false;
			for(int iPeriod = 0; iPeriod < numPeriods; iPeriod++)
			{
				if(IsEmptyPeriod(iPeriod))
				{
					continue;
				}
				durationMs += mMPDParseHelper->GetPeriodDuration(iPeriod,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());
			}
			AAMPLOG_WARN("Duration after adding up Period Duration %" PRIu64 " seconds", durationMs/1000);
		}
		/*Do live adjust on live streams on 1. eTUNETYPE_NEW_NORMAL, 2. eTUNETYPE_SEEKTOLIVE,
		 * 3. Seek to a point beyond duration*/
		bool notifyEnteringLive = false;
		if (mIsLiveStream)
		{
			double duration = (double) durationMs / 1000;
			mLiveEndPosition = aamp->mAbsoluteEndPosition;
			bool liveAdjust = (eTUNETYPE_NEW_NORMAL == tuneType) && aamp->IsLiveAdjustRequired();
			if (eTUNETYPE_SEEKTOLIVE == tuneType)
			{
				AAMPLOG_WARN("StreamAbstractionAAMP_MPD: eTUNETYPE_SEEKTOLIVE");
				liveAdjust = true;
				notifyEnteringLive = true;
			}
			else if (((eTUNETYPE_SEEK == tuneType) || (eTUNETYPE_RETUNE == tuneType || eTUNETYPE_NEW_SEEK == tuneType)) && (currentRate > AAMP_RATE_PAUSE))
			{
				double seekWindowEnd = duration - aamp->mLiveOffset;
				// check if seek beyond live point
				if (seekPosition > seekWindowEnd)
				{
					AAMPLOG_WARN( "StreamAbstractionAAMP_MPD: offSetFromStart[%f] seekWindowEnd[%f] ",
							seekPosition, seekWindowEnd);
					liveAdjust = true;
					if (eTUNETYPE_SEEK == tuneType)
					{
						notifyEnteringLive = true;
					}
					//Live Latency correction is handled by live adjust.
					AAMPLOG_INFO("StreamAbstractionAAMP_MPD: Live latency correction is enabled due to the seek (rate=%f) to live window!!", currentRate);
				}

				if (mLowLatencyMode && !liveAdjust)
				{
					float maxLatency = GETCONFIGVALUE(eAAMPConfig_LLMaxLatency);
					//Chunk mode is applied when the seek position is between the live edge and the maximum allowed latency from it
					if (seekPosition > (duration - maxLatency))
					{
						aamp->SetLLDashChunkMode(true);
						AAMPLOG_MIL("Chunk mode set: seekPosition (%f) not exceeded maxLatency (%f) threshold, enabling LLDashChunkMode", seekPosition, maxLatency);
					}
				}
			}

			if (liveAdjust)
			{
				if(mLowLatencyMode)
				{
					aamp->SetLLDashChunkMode(true);
					AAMPLOG_MIL("Chunk mode set: Enabling LLDashChunkMode due to liveadjust");
				}
				// After live adjust ( for Live or CDVR) , possibility of picking an empty last period exists.
				// Though its ignored in Period selection earlier , live adjust will end up picking last added empty period
				// Instead of picking blindly last period, pick the period the last period which contains some stream data
				mCurrentPeriodIdx = numPeriods;
				while( mCurrentPeriodIdx>0 )
				{
					mCurrentPeriodIdx--;
					if( !IsEmptyPeriod(mCurrentPeriodIdx))
					{ // found last non-empty period
						break;
					}
				}

				if(aamp->IsLiveAdjustRequired())
				{
					if(segmentTagsPresent)
					{
						duration = (mMPDParseHelper->GetPeriodDuration(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB())) / 1000;
						currentPeriodStart = ((double)durationMs / 1000) - duration;
						offsetFromStart = duration - aamp->mLiveOffset;

						// LL-DASH DRM pre-compensation for new encrypted live tune.
						// Apply exactly at the primary live-adjust offset derivation so
						// SkipFragments/SeekInPeriod start closer to live edge.
						if (mLowLatencyMode && newTune)
						{
							// Derive the relative live position from the absolute MPD period end.
							// The live time and period end are in the same UTC time domain;
							// compensate local time when a server UTC delta is available.
							double liveTime = static_cast<double>(NOW_SYSTEM_TS_MS) / 1000.0;
							double periodEndTime = mMPDParseHelper->GetPeriodEndTime(
								mCurrentPeriodIdx,
								mLastPlaylistDownloadTimeMs,
								ShouldCheckOnlyIframeAdaptation(),
								aamp->IsUninterruptedTSB());
							offsetFromStart = duration + (liveTime - aamp->mLiveOffset - periodEndTime);
							AAMPLOG_INFO("StreamAbstractionAAMP_MPD:[LL-DASH] liveTime %.3f liveOffset %.3f "
							            "periodEndTime %.3f duration %.3f offsetFromStart %.3f",
							            liveTime, aamp->mLiveOffset, periodEndTime, duration, offsetFromStart);

							double drmLatencyEstimate = GETCONFIGVALUE(eAAMPConfig_LLDrmLatencyEstimateSec);
							if (drmLatencyEstimate > 0.0 && IsVideoDRMLicenseRequired())
							{
								offsetFromStart += drmLatencyEstimate;
								if (offsetFromStart > duration)
								{
									AAMPLOG_WARN("StreamAbstractionAAMP_MPD:[LL-DASH] DRM pre-compensation "
									             "clamped to period end: offsetFromStart %.2f "
									             "(period duration %.2f, estimate %.2fs)",
									             offsetFromStart, duration, drmLatencyEstimate);
									offsetFromStart = duration;
								}
								else
								{
									AAMPLOG_MIL("StreamAbstractionAAMP_MPD:[LL-DASH] offsetFromStart "
									            "advanced to %.2f (+%.2fs DRM pre-compensation)",
									            offsetFromStart, drmLatencyEstimate);
								}
							}
						}
						while(offsetFromStart < 0 && mCurrentPeriodIdx > 0)
						{
							AAMPLOG_INFO("Adjusting to live offset offsetFromStart %f, mCurrentPeriodIdx %d", offsetFromStart, mCurrentPeriodIdx);
							mCurrentPeriodIdx--;
							while((mCurrentPeriodIdx > 0) && (IsEmptyPeriod(mCurrentPeriodIdx)))
							{
								mCurrentPeriodIdx--;
							}
							duration = (mMPDParseHelper->GetPeriodDuration(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB())) / 1000;
							currentPeriodStart = currentPeriodStart - duration;
							offsetFromStart = offsetFromStart + duration;
						}
					}
					else
					{
						//Calculate live offset based on time elements in the mpd
						double currTime = (double)aamp_GetCurrentTimeMS() / 1000;
						double liveoffset = aamp->mLiveOffset;
						if(mTSBDepth && mTSBDepth < liveoffset)
						{
							liveoffset = mTSBDepth;
						}

						double startTime = currTime - liveoffset;
						if(startTime < 0)
							startTime = 0;
						currentPeriodStart = ((double)durationMs / 1000);
						while(mCurrentPeriodIdx >= 0)
						{
							while((mCurrentPeriodIdx > 0) && (IsEmptyPeriod(mCurrentPeriodIdx)))
							{
								mCurrentPeriodIdx--;
							}
							mPeriodStartTime =  mMPDParseHelper->GetPeriodStartTime(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs);
							duration = (mMPDParseHelper->GetPeriodDuration(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB())) / 1000;
							currentPeriodStart -= duration;
							if(mPeriodStartTime < startTime)
							{
								offsetFromStart = startTime - mPeriodStartTime;
								break;
							}
							mCurrentPeriodIdx--;
						}
					}
					AAMPLOG_WARN("duration %f durationMs %f mCurrentPeriodIdx %d currentPeriodStart %f offsetFromStart %f",
				 duration, (double)durationMs / 1000, mCurrentPeriodIdx, currentPeriodStart, offsetFromStart);
				}
				else
				{
					IPeriod *period = mpd->GetPeriods().at(mCurrentPeriodIdx);
					uint64_t  periodStartMs = ParseISO8601Duration( period->GetStart().c_str() );
					currentPeriodStart = periodStartMs/(double)1000.0;
					offsetFromStart = duration - aamp->mLiveOffset - currentPeriodStart;
				}

				if (offsetFromStart < 0)
				{
					offsetFromStart = duration - aamp->mLiveOffset;
					if( offsetFromStart<0 )
					{ // clamp if negative
						offsetFromStart = 0;
					}
				}
				if(mCurrentPeriodIdx < 0)
				{
					AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Invalid currentPeriodIdx[%d], resetting to 0",mCurrentPeriodIdx);
					mCurrentPeriodIdx = 0;
				}
				mIsAtLivePoint = true;
				AAMPLOG_WARN( "StreamAbstractionAAMP_MPD: liveAdjust - Updated offSetFromStart[%f] duration [%f] currentPeriodStart[%f] MaxPeriodIdx[%d]",
						offsetFromStart, duration, currentPeriodStart,mCurrentPeriodIdx);
			}

		}
		else
		{
			// Non-live - VOD/CDVR(Completed)
			if(durationMs == INVALID_VOD_DURATION)
			{
				AAMPLOG_WARN("Duration of VOD content is 0");
				return eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
			}

			double seekWindowEnd = (double) durationMs / 1000;
			if(seekPosition > seekWindowEnd)
			{
				for (const AampMediaType mediaType : mActiveTracks.Load())
				{
					mMediaStreamContext[mediaType]->eosReached=true;
				}
				AAMPLOG_WARN("seek target out of range, mark EOS. playTarget:%f End:%f. ",
					seekPosition, seekWindowEnd);
				return eAAMPSTATUS_SEEK_RANGE_ERROR;
			}
		}
		mPeriodStartTime =  mMPDParseHelper->GetPeriodStartTime(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs);
		mPeriodDuration =  mMPDParseHelper->GetPeriodDuration(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());
		mPeriodEndTime = mMPDParseHelper->GetPeriodEndTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());
		int periodCnt = numPeriods;
		if(mCurrentPeriodIdx < periodCnt)
		{
			mCurrentPeriod = mpd->GetPeriods().at(mCurrentPeriodIdx);
		}

		if(!aamp->IsUninterruptedTSB())
		{
			mStartTimeOfFirstPTS = mPeriodStartTime * 1000;
		}

		if(mCurrentPeriod != NULL)
		{
			mBasePeriodId = mCurrentPeriod->GetId();
			mIsSegmentTimelineEnabled = mMPDParseHelper->aamp_HasSegmentTime(mCurrentPeriod);
		}
		else
		{
			AAMPLOG_WARN("mCurrentPeriod  is null");  //CID:84770 - Null Return
		}
		mBasePeriodOffset = offsetFromStart;
		//Avoid calling onAdEvent during a new tune to prevent ad processing at tune start.
		if ((tuneType != eTUNETYPE_NEW_NORMAL) &&
			(tuneType != eTUNETYPE_NEW_SEEK) &&
			(tuneType != eTUNETYPE_NEW_END))
		{
			onAdEvent(AdEvent::INIT, offsetFromStart);
		}

		UpdateLanguageList();

		if ((eTUNETYPE_SEEK == tuneType) ||
			(eTUNETYPE_SEEKTOEND == tuneType))
		{
			forceSpeedsChangedEvent = true; // Send speed change event if seek done from non-iframe period to iframe available period to inform XRE to allow trick operations.
		}

		StreamSelection(true, forceSpeedsChangedEvent);

		if(aamp->mIsFakeTune)
		{
			// Aborting init here after stream and DRM initialization.
			return eAAMPSTATUS_FAKE_TUNE_COMPLETE;
		}
		//calling ReportTimedMetadata function after drm creation in order
		//to reduce the delay caused
		aamp->ReportTimedMetadata(true);
		if(mAudioType == FORMAT_INVALID)
		{
			retval = eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
			aamp->SendErrorEvent(AAMP_TUNE_UNSUPPORTED_AUDIO_TYPE);
		}
		else if(!mActiveTracks.Load().Empty())
		{
			aamp->SendEvent(std::make_shared<AAMPEventObject>(AAMP_EVENT_PLAYLIST_INDEXED, aamp->GetSessionId()),AAMP_EVENT_ASYNC_MODE);
			if (eTUNED_EVENT_ON_PLAYLIST_INDEXED == aamp->GetTuneEventConfig(mIsLiveStream))
			{
				if (aamp->SendTunedEvent())
				{
					AAMPLOG_WARN("aamp: mpd - sent tune event after indexing playlist");
				}
			}
			// Update track with update in stream info
			mUpdateStreamInfo = true;
			ret = UpdateTrackInfo(!newTune, true, true);

			if(eAAMPSTATUS_OK != ret)
			{
				if (ret == eAAMPSTATUS_MANIFEST_CONTENT_ERROR)
				{
					AAMPLOG_ERR("ERROR: No playable profiles found");
				}
				return ret;
			}

			if(!newTune && mIsFogTSB)
			{
				double culled = 0;
				if(PrimaryMediaStreamContext()->enabled)
				{
					culled = GetCulledSeconds(currMPDPeriodDetails);
				}
				if(culled > 0)
				{
					AAMPLOG_INFO("Culled seconds = %f, Adjusting seekPos after considering new culled value", culled);
					aamp->UpdateCullingState(culled);
				}

				double durMs = 0;
				for(int periodIter = 0; periodIter < numPeriods; periodIter++)
				{
					if(!IsEmptyPeriod(periodIter))
					{
						durMs += mMPDParseHelper->GetPeriodDuration(periodIter,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());
					}
				}

				double duration = (double)durMs / 1000;
				aamp->UpdateDuration(duration);
			}

			if(notifyEnteringLive)
			{
				aamp->NotifyOnEnteringLive();
			}
			if(mIsLiveStream && aamp->mLanguageChangeInProgress)
			{
				aamp->mLanguageChangeInProgress = false;
				ApplyLiveOffsetWorkaroundForSAP(offsetFromStart);
			}
			else if ((tuneType == eTUNETYPE_SEEKTOEND) ||
				 (tuneType == eTUNETYPE_NEW_END))
			{
				SeekInPeriod( 0, true );
				seekPosition = PrimaryMediaStreamContext()->fragmentTime;
			}
			else
			{
				if( (mLowLatencyMode ) &&
					(!aamp->GetLLDashServiceData()->isSegTimeLineBased) && \
					( ( eTUNETYPE_SEEK != tuneType   ) &&
					( eTUNETYPE_NEW_SEEK != tuneType ) &&
					( eTUNETYPE_NEW_END != tuneType ) &&
					( eTUNETYPE_SEEKTOEND != tuneType ) &&
					( eTUNETYPE_RETUNE != tuneType ) ) )
				{
					offsetFromStart = offsetFromStart+(aamp->GetLLDashServiceData()->fragmentDuration - aamp->GetLLDashServiceData()->availabilityTimeOffset);
				}
				else if( (mLowLatencyMode ) &&
					(aamp->GetLLDashServiceData()->isSegTimeLineBased) && \
					( (eTUNETYPE_SEEK != tuneType   ) &&
					( eTUNETYPE_NEW_SEEK != tuneType ) &&
					( eTUNETYPE_NEW_END != tuneType ) &&
					( eTUNETYPE_SEEKTOEND != tuneType ) &&
					( eTUNETYPE_RETUNE != tuneType ) ) )
				{
					AAMPLOG_INFO("mLastPlaylistDownloadTimeMs %lf mPeriodEndTime = %lf offsetFromStart = %lf",
					(double)mLastPlaylistDownloadTimeMs/1000.0, mPeriodEndTime, offsetFromStart);
				}
				SeekInPeriod( offsetFromStart);
			}

			if(!ISCONFIGSET(eAAMPConfig_MidFragmentSeek))
			{
				seekPosition = PrimaryMediaStreamContext()->fragmentTime;
			}
			else
			{
				seekPosition = PrimaryMediaStreamContext()->fragmentTime + mVideoPosRemainder;
			}

			for (const AampMediaType mediaType : mActiveTracks.Load())
			{
				//The default fragment time has been updated to an absolute time format. Therefore,
				//the periodStartOffset should now be relative to the Availability Start Time.
				mMediaStreamContext[mediaType]->periodStartOffset = mPeriodStartTime;
				if (mCdaiObject != nullptr &&mCdaiObject->mAdState == AdState::IN_ADBREAK_AD_PLAYING && mCdaiObject->mCurAdIdx > 0)
				{
					//Ensuring basePeriodOffset has the proper value
					if (mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).basePeriodOffset != INVALID_BASE_PERIOD_OFFSET)
					{
						/*When multiple DAI ads are mapped to a single source period, the periodStartOffset
						needs to be updated with the basePeriodOffset for each ad. Otherwise,
						the CheckForAdTerminate() API will produce incorrect results. In this API,
						the offset is calculated as the difference between the fragment time and
						the basePeriodOffset.
						If not updated correctly, the offset will accumulate for each ad,
						leading to inaccuracies.*/
						mMediaStreamContext[mediaType]->periodStartOffset += ((double)mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).basePeriodOffset / 1000.0);
					}
				}
			}
			if(mLowLatencyMode)
			{
				aamp->mLLActualOffset = seekPosition;
			}
			AAMPLOG_INFO("offsetFromStart(%f) seekPosition(%lf) currentPeriodStart(%lf)", offsetFromStart,seekPosition, currentPeriodStart);

			if (newTune )
			{
				aamp->SetState(eSTATE_PREPARING);

				// send the http response header values if available
				if(!aamp->httpHeaderResponses.empty()) {
					aamp->SendHTTPHeaderResponse();
				}

				double durationSecond = (((double)durationMs)/1000);
				if (mMPDParseHelper->GetLiveTimeFragmentSync())
				{
					durationSecond = mPeriodDuration / 1000;
				}

				aamp->UpdateDuration(durationSecond);
				GetCulledSeconds(currMPDPeriodDetails);
				aamp->UpdateRefreshPlaylistInterval((float)mMinUpdateDurationMs / 1000);
				mProgramStartTime = mAvailabilityStartTime;
			}
			if(ISCONFIGSET(eAAMPConfig_EnableMediaProcessor))
			{
				// For segment timeline based streams, media processor is initialized in passthrough mode
				InitializeMediaProcessor(mIsSegmentTimelineEnabled);
			}
		}
		else
		{
			AAMPLOG_WARN("No adaptation sets could be selected");
			retval = eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
		}
	}
	else if(ret == eAAMPSTATUS_MANIFEST_CONTENT_ERROR)
	{
		retval = eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
	}
	else if(ret == eAAMPSTATUS_MANIFEST_DOWNLOAD_ABORTED)
	{
		retval = eAAMPSTATUS_MANIFEST_DOWNLOAD_ABORTED;
	}
	else
	{
		AAMPLOG_ERR("StreamAbstractionAAMP_MPD: corrupt/invalid manifest");
		retval = eAAMPSTATUS_MANIFEST_PARSE_ERROR;
	}

	if (ret == eAAMPSTATUS_OK)
	{
		//CheckForInitalClearPeriod() check if the current period is clear or encrypted
		if (pushEncInitFragment && CheckForInitalClearPeriod())
		{
			AAMPLOG_MIL("StreamAbstractionAAMP_MPD: Pushing EncryptedHeaders");
			std::map<int, std::string> headers;

			// Getting the headers alone will not cache the protectionEvent in sink which fails to select drmSession in decryptor
			// Hence reorder to get the encrypted init fragment from manifest and if not check for header urls in StreamSinkManager
			// Check if a period in a multi-period asset has an encrypted content
			if(GetEncryptedHeaders(headers))
			{
				PushEncryptedHeaders(headers);
				aamp->mPipelineIsClear = false;
				aamp->mEncryptedPeriodFound = false;
			}
			else
			{
				// Check if single pipeline has a main asset that has
				// encrypted content whose init header urls have been saved
				AampStreamSinkManager::GetInstance().GetEncryptedHeaders(headers);
				if (!headers.empty())
				{
					PushEncryptedHeaders(headers);
					aamp->mPipelineIsClear = false;
					aamp->mEncryptedPeriodFound = false;
				}
				else if (AampStreamSinkManager::GetInstance().IsEncryptedHeadersCached())
				{
					AAMPLOG_WARN("Encrypted headers were previously cached, forcing encrypted track state before init fetch");
					for (const AampMediaType mediaType : mActiveTracks.Load())
					{
						if (mMediaStreamContext[mediaType] != nullptr && mMediaStreamContext[mediaType]->enabled)
						{
							if (AampStreamSinkManager::GetInstance().IsEncryptedHeadersCached(mediaType))
							{
								aamp->SetTrackEncrypted(mediaType, true);
							}
						}
					}
					aamp->mPipelineIsClear = false;
					aamp->mEncryptedPeriodFound = false;
				}
				else if (mIsLiveStream)
				{
					AAMPLOG_INFO("Pipeline set as clear since no enc period found");
					//If no encrypted period is found, then update the pipeline status
					aamp->mPipelineIsClear = true;
				}
			}
		}
		else
		{
			AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Getting EncryptedHeaders");
			std::map<int, std::string> headers;

			if(GetEncryptedHeaders(headers))
			{
				AampStreamSinkManager::GetInstance().SetEncryptedHeaders(aamp, headers);
			}
		}

		// Rialto does not support dynamic streams, so we need to extract and save the
		// subtitle init fragment from the main vod asset, so that it can be injected
		// later if a pre-roll advert is played that does not contain subtitles.
		if (aamp->UsingRialto() && !ISCONFIGSET(eAAMPConfig_DisableTTML) &&
		   !mIsLiveStream &&
		   (!(AampStreamSinkManager::GetInstance().GetMediaHeader(eMEDIATYPE_SUBTITLE))))
		{
			AAMPLOG_MIL("StreamAbstractionAAMP_MPD: extract and add subtitleMedia header");
			ExtractAndAddSubtitleMediaHeader();
		}

		AAMPLOG_MIL("StreamAbstractionAAMP_MPD: fetch initialization fragments");
		// We have decided on the first period, calculate the PTSoffset to be applied to
		// all segments including the init segments for the GST buffer that goes with the init
		mPTSOffset = 0.0;
		mNextPts = 0.0;
		UpdatePtsOffset(true);
		FetchAndInjectInitFragments();
	}

	return retval;
}




/**
 * @fn Is4Kstream
 * @brief check if current stream have 4K content
 * @retval true on success
 */
bool StreamAbstractionAAMP_MPD::Is4KStream(int &height, BitsPerSecond &bandwidth)
{
	bool Stream4k = false;
	//2. Is this 4K stream? if so get height width information
	for (auto period : mpd->GetPeriods())
	{
		for (auto adaptationSet : period->GetAdaptationSets())
		{
			//Check for video adaptation
			if (!mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_VIDEO))
			{
				continue;
			}

			if (mIsFogTSB)
			{
				vector<Representation *> representations = mMPDParseHelper->GetBitrateInfoFromCustomMpd(adaptationSet);
				for (auto *representation : representations)
				{
					height =  representation->GetHeight();
					if (!Stream4k && height > AAMP_FHD_HEIGHT)
					{
						bandwidth = representation->GetBandwidth();
						Stream4k = true;
					}
					SAFE_DELETE(representation);
				}
			}
			else
			{
				//vector<IRepresentation *> representations = a
				for (auto representation : adaptationSet->GetRepresentation())
				{
					height = representation->GetHeight();
					if (height > AAMP_FHD_HEIGHT)
					{
						bandwidth = representation->GetBandwidth();
						Stream4k = true;
						break;
					}
				}
			}
			/**< If 4K stream found*/
			if (Stream4k)
			{
				AAMPLOG_INFO("4K profile found with resolution : height %d bandwidth %" BITSPERSECOND_FORMAT, height, bandwidth);
				break;
			}
		}
		/**< If 4K stream found*/
		if (Stream4k)
			break;
	}
	return Stream4k;
}

/**
* @brief Function to Parse/Index mpd document after being downloaded.
*/
AAMPStatusType StreamAbstractionAAMP_MPD::IndexNewMPDDocument(bool updateTrackInfo)
{
	AAMPStatusType ret = eAAMPSTATUS_OK;
	if( mpd )
	{
		int deltaInPeriodIndex = mCurrentPeriodIdx;
		mNumberOfPeriods = 	mMPDParseHelper->GetNumberOfPeriods();
		if(mIsLiveStream && updateTrackInfo)
		{
			//Periods could be added or removed, So select period based on periodID
			//If period ID not found in MPD that means it got culled, in that case select
			// first period
			AAMPLOG_INFO("Updating period index after mpd refresh, current periodId %s", mBasePeriodId.c_str());
			vector<IPeriod *> periods = mpd->GetPeriods();
			int iter = (int)periods.size() - 1;
			mCurrentPeriodIdx = 0;
			while(iter > 0)
			{
				if(aamp->mPipelineIsClear &&
				   mMPDParseHelper->IsPeriodEncrypted(iter))
				{
					AAMPLOG_WARN("Encrypted period found while pipeline is currently configured for clear streams");
					aamp->mEncryptedPeriodFound = true;
				}
				if(mBasePeriodId == periods.at(iter)->GetId())
				{
					mCurrentPeriodIdx = iter;
					break;
				}
				iter--;
			}
		}
		else
		{
			// looping of cdvr video - Issue happens with multiperiod content only
			// When playback is near live position (last period) or after eos in period
			// mCurrentPeriodIdx was reset to 0 . This caused fetch loop to continue from Period 0/fragment 1
			// Reset of mCurrentPeriodIdx to be done to max period if Period count changes after mpd refresh
			if(mCurrentPeriodIdx > (mNumberOfPeriods - 1))
			{
				mCurrentPeriodIdx = mNumberOfPeriods - 1;
			}
		}
		deltaInPeriodIndex -= mCurrentPeriodIdx;
		//Adjusting currently iterating period index based on delta
		mIterPeriodIndex -= deltaInPeriodIndex;
		if(AdState::IN_ADBREAK_AD_PLAYING != mCdaiObject->mAdState)
		{
			mCurrentPeriod = mpd->GetPeriods().at(mCurrentPeriodIdx);
		}
		std::vector<IPeriod*> availablePeriods = mpd->GetPeriods();
		mMPDParseHelper->UpdateBoundaryPeriod(ShouldCheckOnlyIframeAdaptation());
		// Update Track Information based on flag
		if (updateTrackInfo)
		{
			IPeriod *currentPeriod = availablePeriods.at(mCurrentPeriodIdx);
			AAMPLOG_INFO("MPD has %d periods current period index %u periodId %s", mNumberOfPeriods, mCurrentPeriodIdx, currentPeriod->GetId().c_str());
			if(mIsLiveStream)
			{
				// IsLive = 1 , resetTimeLineIndex = 1
				// InProgressCdvr (IsLive=1) , resetTimeLineIndex = 1
				// Vod/CDVR for PeriodChange(mUpdateStreamInfo will be true) , resetTimeLineIndex = 1
				if(((AdState::IN_ADBREAK_AD_PLAYING != mCdaiObject->mAdState) && (AdState::IN_ADBREAK_WAIT2CATCHUP != mCdaiObject->mAdState))
				   || (AdState::IN_ADBREAK_AD_PLAYING == mCdaiObject->mAdState && mUpdateStreamInfo))
				{
					ret = UpdateTrackInfo(true, true);
					if(ret != eAAMPSTATUS_OK)
					{
						AAMPLOG_WARN("manifest : %d error", ret);
						return ret;
					}
					for (const AampMediaType mediaType : mActiveTracks.Load())
					{
						mMediaStreamContext[mediaType]->freshManifest = true;
					}
				}
				// To store period duration in local reference to avoid duplicate mpd parsing to reduce processing delay
				std::vector<PeriodInfo> currMPDPeriodDetails;
				uint64_t durMs = 0;
				UpdateMPDPeriodDetails(currMPDPeriodDetails,durMs);
				mMPDParseHelper->SetMPDPeriodDetails(currMPDPeriodDetails);
				double culled = 0;

				if(PrimaryMediaStreamContext()->enabled)
				{
					culled = GetCulledSeconds(currMPDPeriodDetails);
				}
				if(culled > 0)
				{
					AAMPLOG_INFO("Culled seconds = %f", culled);
					if(!aamp->IsLocalAAMPTsb())
					{
						aamp->UpdateCullingState(culled);
					}
					mCulledSeconds += culled;
				}
				if(!aamp->IsUninterruptedTSB())
				{
					UpdateCulledAndDurationFromPeriodInfo(currMPDPeriodDetails);
				}

				mPeriodEndTime   = mMPDParseHelper->GetPeriodEndTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());
				mPeriodStartTime = mMPDParseHelper->GetPeriodStartTime(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs);
				mPeriodDuration = mMPDParseHelper->GetPeriodDuration(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());

				double duration = durMs /(double)1000;
				mLiveEndPosition = duration + mCulledSeconds;
				if(!aamp->IsLocalAAMPTsb())
				{
					aamp->UpdateDuration(duration);
				}
				else
				{
					AampTSBSessionManager *tsbSessionManager = aamp->GetTSBSessionManager();
					if(tsbSessionManager)
					{
						tsbSessionManager->UpdateProgress(duration, mCulledSeconds);
					}
				}
			}
		}
	}
	return ret;
}

/**
 * @brief Fetch MPD manifest
 */
AAMPStatusType StreamAbstractionAAMP_MPD::FetchDashManifest()
{
	AAMPStatusType ret = AAMPStatusType::eAAMPSTATUS_OK;
	std::string manifestUrl = aamp->GetManifestUrl();

	// take the original url before it gets changed in GetFile
	std::string origManifestUrl = manifestUrl;
	bool gotManifest = false;
	double downloadTime;
	bool updateVideoEndMetrics = false;
	int http_error = 0;
	{
		mManifestDnldRespPtr = MakeSharedManifestDownloadResponsePtr();
		aamp->profiler.ProfileBegin(PROFILE_BUCKET_MANIFEST);
		AampMPDDownloader *dnldInstance = aamp->GetMPDDownloader();
		// Get the Manifest with a wait of Manifest Timeout time
		mManifestDnldRespPtr = dnldInstance->GetManifest(true, aamp->mManifestTimeoutMs);
		gotManifest		=	(mManifestDnldRespPtr->mMPDStatus == AAMPStatusType::eAAMPSTATUS_OK);
		http_error		=	mManifestDnldRespPtr->mMPDDownloadResponse->iHttpRetValue;
		downloadTime	=	mManifestDnldRespPtr->mMPDDownloadResponse->downloadCompleteMetrics.total;
		//update videoend info
		updateVideoEndMetrics = true;
		if (gotManifest)
		{
			manifestUrl = aamp->mManifestUrl = mManifestDnldRespPtr->mMPDDownloadResponse->sEffectiveUrl;
			aamp->profiler.ProfileEnd(PROFILE_BUCKET_MANIFEST);
			mNetworkDownDetected = false;
		}
		else if ( CURLE_ABORTED_BY_CALLBACK == mManifestDnldRespPtr->mMPDDownloadResponse->iHttpRetValue && aamp->IsAsyncTuneAbortRequired() )
		{
			AAMPLOG_MIL("Manifest download successfully aborted during Stop (http_error=%d)", http_error);
			aamp->profiler.ProfileError(PROFILE_BUCKET_MANIFEST, http_error); // this will be tagged with CURLE_ABORTED_BY_CALLBACK in tune metrics
			aamp->profiler.ProfileEnd(PROFILE_BUCKET_MANIFEST);
			ret = AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ABORTED;
		}
		else if (aamp->DownloadsAreEnabled())
		{
			aamp->profiler.ProfileError(PROFILE_BUCKET_MANIFEST, http_error);
			aamp->profiler.ProfileEnd(PROFILE_BUCKET_MANIFEST);
			if (this->mpd != NULL &&
				((IsCurlTimeoutFailure(http_error)) ||
				 (CURLE_COULDNT_CONNECT == http_error)))
			{
				//Skip this for first ever update mpd request
				mNetworkDownDetected = true;
				AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Ignore transient curl failure");
				ret = AAMPStatusType::eAAMPSTATUS_OK;
			}
			else if (http_error == 512 )
			{
				// check if any response available to search
				if(mManifestDnldRespPtr->mMPDDownloadResponse->mResponseHeader.size() && aamp->mFogTSBEnabled)
				{
					for ( std::string header : mManifestDnldRespPtr->mMPDDownloadResponse->mResponseHeader )
					{
						if(STARTS_WITH_IGNORE_CASE(header.c_str(),FOG_REASON_STRING))
						{
							aamp->mFogDownloadFailReason.clear();
							aamp->mFogDownloadFailReason  =         header.substr(std::string(FOG_REASON_STRING).length());
							AAMPLOG_WARN("Received FOG-Reason header: %s",aamp->mFogDownloadFailReason.c_str());
							aamp->SendAnomalyEvent(ANOMALY_WARNING, "FOG-Reason:%s", aamp->mFogDownloadFailReason.c_str());
							break;
						}
					}
				}
				if(aamp->mFogDownloadFailReason.find("PROFILE_NONE") != std::string::npos)
				{
					aamp->mFogDownloadFailReason.clear();
					AAMPLOG_ERR("StreamAbstractionAAMP_MPD: No playable profiles found");
					ret = AAMPStatusType::eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
				}
			}
			//When Fog is having tsb write error , then it will respond back with 302 with direct CDN url,In this case alone TSB should be disabled
			else if (aamp->mFogTSBEnabled && http_error == 302)
			{
				aamp->mFogTSBEnabled = false;
			}
			else
			{
				aamp->UpdateDuration(0);
				switch( http_error )
				{
					case eCURL_TIMEOUT_DNS:
						aamp->SendDownloadErrorEvent(AAMP_TUNE_DNS_RESOLVE_TIMEOUT, http_error);
						break;
					case eCURL_TIMEOUT_CONNECT:
						aamp->SendDownloadErrorEvent(AAMP_TUNE_CURL_CONNECTION_TIMEOUT, http_error);
						break;
					case eCURL_TIMEOUT_DATA:
						aamp->SendDownloadErrorEvent(AAMP_TUNE_DATA_TRANSFER_TIMEOUT, http_error);
						break;
					default:
						aamp->SendDownloadErrorEvent(AAMP_TUNE_MANIFEST_REQ_FAILED, http_error);
						break;
				}

				AAMPLOG_ERR("StreamAbstractionAAMP_MPD: manifest download failed");
				ret = AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR;
			}
		}
		else // if downloads disabled
		{
			aamp->UpdateDuration(0);
			AAMPLOG_ERR("StreamAbstractionAAMP_MPD: manifest download failed");
			ret = AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR;
		}
	}

	long parseTimeMs = 0;
	if (gotManifest)
	{
		// VOD CDAI: if ad breaks are registered and resolved, stitch the MPD before parsing.
		// Skip if already stitched — prevents double-stitching on subsequent GetMPDFromManifest
		// calls triggered by PlaceAdsForStaticManifest after ad resolution.
		if (!mManifestDnldRespPtr->mIsLiveManifest &&
			ISCONFIGSET(eAAMPConfig_EnableClientDai) &&
			mCdaiObject)
		{
			PrivateCDAIObjectMPD *cdaiMpd = dynamic_cast<PrivateCDAIObjectMPD *>(mCdaiObject);
			if (cdaiMpd && !cdaiMpd->mVodManifestStitched)
			{
				std::string rawMpd = mManifestDnldRespPtr->mMPDDownloadResponse->getString();
				std::string stitched = BuildStitchedVodManifest(aamp, rawMpd, manifestUrl, cdaiMpd);
				if (!stitched.empty())
				{
					mManifestDnldRespPtr->mMPDDownloadResponse->replaceDownloadData(stitched);
					mManifestDnldRespPtr->parseMPD();
					cdaiMpd->mVodManifestStitched = true;
				}
			}
		}
		vector<std::string> locationUrl;
		long long tStartTime = NOW_STEADY_TS_MS;
		ret = GetMPDFromManifest(mManifestDnldRespPtr , true);
		if (AAMPStatusType::eAAMPSTATUS_OK == ret)
		{
			ProcessMetadataFromManifest(mManifestDnldRespPtr , true);
			if(mIsLiveManifest)
			{
				// Register for manifest update from downloader . No need for any poll
				AampMPDDownloader *dnldInstance = aamp->GetMPDDownloader();
				dnldInstance->RegisterCallback(MPDUpdateCallback,(void *)this);
				mManifestUpdateHandleFlag       =       true;
			}
		}
		// get parse time for playback stats, if required, parse error can be considered for a later point for statistics
		parseTimeMs = NOW_STEADY_TS_MS - tStartTime;
	}
	else if (AAMPStatusType::eAAMPSTATUS_OK != ret)
	{
		AAMPLOG_ERR("aamp: error on manifest fetch");
	}

	if(updateVideoEndMetrics)
	{
		ManifestData manifestData(downloadTime * 1000, mManifestDnldRespPtr->mMPDDownloadResponse->size(),
				parseTimeMs, mpd ? mpd->GetPeriods().size() : 0);
		aamp->UpdateVideoEndMetrics(eMEDIATYPE_MANIFEST,0,http_error,manifestUrl,downloadTime, &manifestData);
	}
	if( ret == eAAMPSTATUS_MANIFEST_PARSE_ERROR || ret == eAAMPSTATUS_MANIFEST_CONTENT_ERROR)
	{
		std::string downloadData =	std::string( mManifestDnldRespPtr->mMPDDownloadResponse->mDownloadData.begin(),
									 mManifestDnldRespPtr->mMPDDownloadResponse->mDownloadData.end());
		if(!downloadData.empty() && !manifestUrl.empty())
		{
			AAMPLOG_ERR("ERROR: Invalid Playlist URL: %s ret:%d", manifestUrl.c_str(),ret);
			AAMPLOG_ERR("ERROR: Invalid Playlist DATA: %s ", downloadData.c_str());
		}
		if(ret == eAAMPSTATUS_MANIFEST_CONTENT_ERROR && http_error == 512)
		{
			aamp->SendErrorEvent(AAMP_TUNE_INIT_FAILED_MANIFEST_CONTENT_ERROR);
		}
		else
		{
			aamp->SendErrorEvent(AAMP_TUNE_INVALID_MANIFEST_FAILURE);
		}
	}

	return ret;
}


void StreamAbstractionAAMP_MPD::MPDUpdateCallback(void *cbArg)
{
	// handle the response for the manifest download
	if(cbArg != NULL)
	{
		StreamAbstractionAAMP_MPD *myObj = (StreamAbstractionAAMP_MPD *)cbArg;
		if(myObj->mManifestUpdateHandleFlag)
		{
			myObj->MPDUpdateCallbackExec();
		}
	}
}

void StreamAbstractionAAMP_MPD::MPDUpdateCallbackExec()
{
	// Got callback from MPD Downloader for a new MPD File .
	// Inform Fetcher loop to proceed from the wait loop
	// Also parse and send events
	// Get the Manifest with a wait of Manifest Timeout time
	AAMPLOG_INFO("MPDUpdateCallbackExec .............");
	AampMPDDownloader *dnldInstance = aamp->GetMPDDownloader();
	ManifestDownloadResponsePtr tmpManifestDnldRespPtr;
	// No wait needed , pick the manifest from top of the Q
	tmpManifestDnldRespPtr	= dnldInstance->GetManifest(false, 0);
	// Need to check if same last Manifest is given or new refresh happened
	if(tmpManifestDnldRespPtr->mMPDStatus == AAMPStatusType::eAAMPSTATUS_OK)
	{
		mNetworkDownDetected = false;
		ProcessMetadataFromManifest(tmpManifestDnldRespPtr , false);
		AampMPDParseHelperPtr	mMPDParser = tmpManifestDnldRespPtr->GetMPDParseHelper();

		if(mMPDParser != NULL)
		{
			uint64_t manifestDuration = 0;
			if(mIsLiveManifest)
			{
				manifestDuration = mMPDParser->GetTSBDepth();
			}
			else
			{
				manifestDuration = mMPDParser->GetMediaPresentationDuration();
			}

			std::string manifestType = mMPDParser->IsLiveManifest() ? "dynamic" : "static";
			AAMPLOG_INFO( "Send RefreshNotify Dur[%" PRIu64 "] NoOfPeriods[%d] PubTime[%u] ManifestType[%s]", manifestDuration, mMPDParser->GetNumberOfPeriods(), tmpManifestDnldRespPtr->mMPDInstance->GetFetchTime(), manifestType.c_str());
			aamp->SendEvent(std::make_shared<ManifestRefreshEvent>(manifestDuration, mMPDParser->GetNumberOfPeriods(), tmpManifestDnldRespPtr->mMPDInstance->GetFetchTime(), manifestType, aamp->GetSessionId()), AAMP_EVENT_ASYNC_MODE);
		}
		// With MPD stitching a failed refresh pushes the last valid cached manifest (status OK)
		// so tmpManifestDnldRespPtr->mMPDStatus is OK even though the underlying refresh failed.
		// Re-check the grace policy now so a sustained failure is not silently swallowed.
		if (aamp->DownloadsAreEnabled() && aamp->GetBufUnderFlowStatus())
		{
			aamp->HandleManifestRefreshFailureOnBuffering();
		}
	}
	else
	{
		// Failure from the manifest download during refresh
		// 1. Check if its due to app-induced stop
		// 2. Log a FOG reason if available
		// 3. Move on with the old manifest. The error might recover on next try.
		// 4. Ultimately when buffer runs dry and manifest is not updated, send appropriate error event to app
		int http_error = tmpManifestDnldRespPtr->mMPDDownloadResponse->iHttpRetValue;
		if (aamp->DownloadsAreEnabled())
		{
			// if already mpd is available
			if (this->mpd != NULL &&
				(IsCurlTimeoutFailure(http_error) ||
				 CURLE_COULDNT_CONNECT == http_error))
			{
				//Skip this for first ever update mpd request
				mNetworkDownDetected = true;
				AAMPLOG_WARN("Ignore transient curl failure");
			}
			else if (http_error == 512 &&
					tmpManifestDnldRespPtr->mMPDDownloadResponse->mResponseHeader.size() &&
					aamp->mFogTSBEnabled)
			{
				for (const std::string& header : tmpManifestDnldRespPtr->mMPDDownloadResponse->mResponseHeader)
				{
					if(STARTS_WITH_IGNORE_CASE(header.c_str(),FOG_REASON_STRING))
					{
						aamp->mFogDownloadFailReason.clear();
						aamp->mFogDownloadFailReason  =         header.substr(std::string(FOG_REASON_STRING).length());
						AAMPLOG_WARN("Received FOG-Reason header: %s",aamp->mFogDownloadFailReason.c_str());
						aamp->SendAnomalyEvent(ANOMALY_WARNING, "FOG-Reason:%s", aamp->mFogDownloadFailReason.c_str());
						break;
					}
				}
			}
			AAMPLOG_ERR("manifest download failed [status:%d][http:%d], re-using old manifest", tmpManifestDnldRespPtr->mMPDStatus, http_error);
			if (aamp->GetBufUnderFlowStatus())
			{
				// The buffering-start check allows a grace period; re-check now that this refresh has also failed
				aamp->HandleManifestRefreshFailureOnBuffering();
			}
		}
		else
		{
			AAMPLOG_ERR("manifest download failed, due to downloads being disabled, re-using old manifest");
		}
	}
	// Inform fetch loop to proceed with the new manifest
	AbortWaitForManifestUpdate();
}

/**
 * @brief Check if Period is empty or not
 * @retval Return true on empty Period
 */
void StreamAbstractionAAMP_MPD::FindPeriodGapsAndReport(AampMPDParseHelperPtr mpdParseHelper)
{
	double prevPeriodEndMs = aamp->culledSeconds * 1000;
	double curPeriodStartMs = 0;
	int numPeriods =	mpdParseHelper->GetNumberOfPeriods();
	for(int i = 0; i< numPeriods; i++)
	{
		auto tempPeriod = mpd->GetPeriods().at(i);
		std::string curPeriodStartStr = tempPeriod->GetStart();
		if(!curPeriodStartStr.empty())
		{
			curPeriodStartMs = ParseISO8601Duration(curPeriodStartStr.c_str());
		}
		if (STARTS_WITH_IGNORE_CASE(tempPeriod->GetId().c_str(), FOG_INSERTED_PERIOD_ID_PREFIX))
		{
			if(mpdParseHelper->IsEmptyPeriod(i, ShouldCheckOnlyIframeAdaptation()))
			{
				// Empty period indicates that the gap is growing, report event without duration
				aamp->ReportContentGap((long long)(prevPeriodEndMs - (aamp->mProgressReportOffset*1000)), tempPeriod->GetId());
			}
			else
			{
				// Non empty  event indicates that the gap is complete.
				if(curPeriodStartMs > 0 && prevPeriodEndMs > 0)
				{
					double periodGapMS = (curPeriodStartMs - prevPeriodEndMs);
					aamp->ReportContentGap((long long)(prevPeriodEndMs - (aamp->mProgressReportOffset*1000)), tempPeriod->GetId(), periodGapMS);
				}
			}
		}
		else if (prevPeriodEndMs > 0 && (std::round((curPeriodStartMs - prevPeriodEndMs) / 1000) > 0))
		{
			// Gap in between periods, but period ID changed after interrupt
			// Fog skips duplicate period and inserts fragments in new period.
			double periodGapMS = (curPeriodStartMs - prevPeriodEndMs);
			aamp->ReportContentGap((long long)(prevPeriodEndMs - (aamp->mProgressReportOffset*1000)), tempPeriod->GetId(), periodGapMS);
		}
		if(mpdParseHelper->IsEmptyPeriod(i, ShouldCheckOnlyIframeAdaptation())) continue;
		double periodDuration = mpdParseHelper->aamp_GetPeriodDuration(i, mLastPlaylistDownloadTimeMs);
		prevPeriodEndMs = curPeriodStartMs + periodDuration;
	}
}

TimeSyncClient::TimeSyncClient() :
	mLastSync(aamp_GetCurrentTimeMS()),
	mHasSynced(false),
	mDeltaTime(0.0),
	mHasServerUtcTime(false),
	mServerUtcTime(0.0) {}

/**
 * @brief Read UTCTiming _element_
 * @retval Return true if UTC time was obtained from manifest specified time server or from
 * the manifest itself, false otherwise
 */
bool TimeSyncClient::FindServerUTCTime(PrivateInstanceAAMP* aamp, Node* root)
{
	mHasServerUtcTime = false;
	if( root )
	{
		mServerUtcTime = 0;
		for ( auto node :  root->GetSubNodes() )
		{
			if(node)
			{
				if( "UTCTiming" == node->GetName() && node->HasAttribute("schemeIdUri"))
				{
					std::string schemeIdUri = node->GetAttributeValue("schemeIdUri");
					long long currentTimeMS = aamp_GetCurrentTimeMS();
					if ( SERVER_UTCTIME_DIRECT == schemeIdUri && node->HasAttribute("value"))
					{
						const std::string &value = node->GetAttributeValue("value");
						mServerUtcTime = ISO8601DateTimeToUTCSeconds(value.c_str() );
						mDeltaTime =  mServerUtcTime - static_cast<double>(currentTimeMS) / 1000;
						mHasServerUtcTime = true;
						break;
					}
					else if((SERVER_UTCTIME_HTTP == schemeIdUri || (URN_UTC_HTTP_ISO == schemeIdUri) || (URN_UTC_HTTP_HEAD == schemeIdUri)) && node->HasAttribute("value"))
					{
						int http_error = -1;
						std::string ServerUrl = node->GetAttributeValue("value");
						if(!(ServerUrl.find("http") == 0))
						{
							std::string valueCopy = ServerUrl;
							// Do not add parameters to the Time Server URL, even if eAAMPConfig_PropagateURIParam is set
							aamp_ResolveURL(ServerUrl, aamp->GetManifestUrl(), valueCopy.c_str(), false);
						}

						bool shouldSyncOnStartup = !mHasSynced && ISCONFIGSET(eAAMPConfig_UTCSyncOnStartup);
						bool intervalElapsed = false;
						if( !shouldSyncOnStartup )
						{
							const double elapsed = static_cast<double>(currentTimeMS - mLastSync) / 1000;
							intervalElapsed = elapsed >= GETCONFIGVALUE(eAAMPConfig_UTCSyncMinIntervalSec);
						}
						if (shouldSyncOnStartup || intervalElapsed)
						{
							mServerUtcTime = GetNetworkTime(ServerUrl, &http_error, aamp->GetNetworkProxy());
							if(mServerUtcTime > 0)
							{
								//GetNetworkTime() may take some Ms so call aamp_GetCurrentTimeMS() again
								mLastSync = aamp_GetCurrentTimeMS();
								mDeltaTime =  mServerUtcTime - static_cast<double>(mLastSync) / 1000;
								mHasSynced = true;
								mHasServerUtcTime = true;
							}
							else
							{
								if (!mHasSynced)
								{
									AAMPLOG_ERR("Failed timeServer sync on startup [%s] RetCode[%d]", ServerUrl.c_str(), http_error);
								}
								else
								{
									AAMPLOG_WARN("Failed to refresh timeServer [%s] RetCode[%d]", ServerUrl.c_str(), http_error);
								}
							}
						}
						else if (mHasSynced)
						{
							//We have a valid time sync and the interval has not elapsed,
							//so use the previous mDeltaTime to update mServerUtcTime
							mServerUtcTime = static_cast<double>(currentTimeMS) / 1000 + mDeltaTime;
							mHasServerUtcTime = true;
						}
						break;
					}
				}
			}
		}
	}
	return mHasServerUtcTime;
}

/**
 * @brief Find timed metadata from mainifest
 */
void StreamAbstractionAAMP_MPD::FindTimedMetadata(MPD* mpd, Node* root, AampMPDParseHelperPtr mpdParseHelper, bool init, bool reportBulkMeta)
{
	std::vector<Node*> subNodes = root->GetSubNodes();


	if(!subNodes.empty())
	{
		uint64_t periodStartMS = 0;
		uint64_t periodDurationMS = 0;
		std::vector<std::string> newPeriods;
		int64_t firstSegmentStartTime = -1;

		// If we intend to use the PTS presentation time from the event to determine the event start time then
		// before parsing the events we will get the first segment time. If we do not have a valid first
		// segment time then we will get the event start time from the period start/duration
		if (ISCONFIGSET(eAAMPConfig_EnableSCTE35PresentationTime))
		{
			if (mpd != NULL)
			{
				int iPeriod = 0;
				int numPeriods	=	(int)mpd->GetPeriods().size();
				while (iPeriod < numPeriods)
				{
					IPeriod *period = mpd->GetPeriods().at(iPeriod);
					if (period == NULL)
					{
						break;
					}

					uint64_t segmentStartPTS = mpdParseHelper->GetFirstSegmentStartTime(period);
					if (segmentStartPTS)
					{
						// Got a segment start time so convert it to ms and quit
						uint64_t timescale = mpdParseHelper->GetPeriodSegmentTimeScale(period);
						if (timescale > 1)
						{
							// We have a first segment start time so we will use that
							firstSegmentStartTime = segmentStartPTS;

							firstSegmentStartTime *= 1000;
							firstSegmentStartTime /= timescale;
						}
						break;
					}
					iPeriod++;
				}
			}
			if (firstSegmentStartTime == -1)
			{
				AAMPLOG_ERR("SCTEDBG - failed to get firstSegmentStartTime");
			}
			else
			{
				AAMPLOG_INFO("SCTEDBG - firstSegmentStartTime %" PRId64 , firstSegmentStartTime);
			}
		}

		// Iterate through each of the MPD's Period nodes, and ProgramInformation.
		int periodCnt = 0;
		for (size_t i=0; i < subNodes.size(); i++) {
			Node* node = subNodes.at(i);
			if(node == NULL)  //CID:163928 - forward null
			{
				AAMPLOG_WARN("node is null");  //CID:80723 - Null Returns
				return;
			}
			const std::string& name = node->GetName();
			if (name == "Period") {
				std::string AdID;
				std::string AssetID;
				std::string ProviderID;
				periodCnt++;

				// Calculate period start time and duration
				periodStartMS += periodDurationMS;
				if (node->HasAttribute("start")) {
					const std::string& value = node->GetAttributeValue("start");
					uint64_t valueMS = 0;
					if (!value.empty())
						valueMS = ParseISO8601Duration(value.c_str() );
					if (periodStartMS < valueMS)
						periodStartMS = valueMS;
				}
				// Calculate startTime for Early Available Period (EAP) with no explicit start attribute.
				else if ((periodCnt > 1) && mpd && (periodCnt == (int)mpd->GetPeriods().size()) && mpdParseHelper && mpdParseHelper->IsEmptyPeriod(periodCnt-1, (mPlayRate != AAMP_NORMAL_PLAY_RATE)))
				{
					periodStartMS += mpdParseHelper->GetPeriodDuration(periodCnt-2, mLastPlaylistDownloadTimeMs, (mPlayRate != AAMP_NORMAL_PLAY_RATE), aamp->IsUninterruptedTSB());
					AAMPLOG_WARN("Early Available Period found, id=%s periodStartMS adjusted to %" PRIu64 " ms", node->GetAttributeValue("id").c_str(), periodStartMS);
				}
				periodDurationMS = 0;
				if (node->HasAttribute("duration")) {
					const std::string& value = node->GetAttributeValue("duration");
					uint64_t valueMS = 0;
					if (!value.empty())
						valueMS = ParseISO8601Duration(value.c_str() );
					periodDurationMS = valueMS;
				}
				IPeriod * period = NULL;
				if (mpd != NULL)
				{
						period = mpd->GetPeriods().at(periodCnt-1);
				}
				else
				{
					AAMPLOG_WARN("mpd is null");  //CID:80941 - Null Returns
				}
				std::string adBreakId("");
				if(period != NULL)
				{
					const std::string &prdId = period->GetId();
					// Iterate through children looking for SupplementProperty nodes
					std::vector<Node*> children = node->GetSubNodes();
					for (size_t j=0; j < children.size(); j++) {
						Node* child = children.at(j);
						const std::string& name = child->GetName();
						if(!name.empty())
						{
							if (name == "SupplementalProperty") {
								ProcessPeriodSupplementalProperty(child, AdID, periodStartMS, periodDurationMS, init, reportBulkMeta);
								continue;
							}
							if (name == "AssetIdentifier") {
								ProcessPeriodAssetIdentifier(child, periodStartMS, periodDurationMS, AssetID, ProviderID, init, reportBulkMeta);
								continue;
							}
							if((name == "EventStream") && ("" != prdId) && !mCdaiObject->isPeriodExist(prdId))
							{
								bool processEventsInPeriod = ((!init || (1 < periodCnt && 0 == period->GetAdaptationSets().size())) //Take last & empty period at the MPD init AND all new periods in the MPD refresh. (No empty periods will come the middle)
												  || (!mIsLiveManifest && init) || (mIsLiveManifest && ISCONFIGSET(eAAMPConfig_BulkTimedMetaReportLive) ));

								bool modifySCTEProcessing = ISCONFIGSET(eAAMPConfig_EnableSCTE35PresentationTime);
								if (modifySCTEProcessing)
								{
									// cdvr events that are currently recording are tagged as live - we still need to process
									// all the SCTE events for these manifests so we'll just rely on isPeriodExist() to prevent
									// repeated notifications and process all events in the manifest
									processEventsInPeriod = true;
								}

								if (processEventsInPeriod)
								{
									mCdaiObject->InsertToPeriodMap(period);	//Need to do it. Because the FulFill may finish quickly
									ProcessEventStream(periodStartMS, firstSegmentStartTime, period, reportBulkMeta);
									continue;
								}
							}
						}
						else
						{
							AAMPLOG_WARN("name is empty");  //CID:80526 - Null Returns
						}
					}
					if("" != prdId)
					{
						mCdaiObject->InsertToPeriodMap(period);
						newPeriods.emplace_back(prdId);
					}
					continue;
				}
			}
			if (name == "ProgramInformation") {
				std::vector<Node*> infoNodes = node->GetSubNodes();
				for (size_t i=0; i < infoNodes.size(); i++) {
					Node* infoNode = infoNodes.at(i);
					std::string name;
					std::string ns;
					ParseXmlNS(infoNode->GetName(), ns, name);
					const std::string& infoNodeType = infoNode->GetAttributeValue("type");
					if (name == "ContentIdentifier" && (infoNodeType == "URI" || infoNodeType == "URN")) {
						if (infoNode->HasAttribute("value")) {
							const std::string& content = infoNode->GetAttributeValue("value");

							AAMPLOG_TRACE("TimedMetadata: @%1.3f #EXT-X-CONTENT-IDENTIFIER:%s", 0.0f, content.c_str());

							for (int i = 0; i < aamp->subscribedTags.size(); i++)
							{
								const std::string& tag = aamp->subscribedTags.at(i);
								if (tag == "#EXT-X-CONTENT-IDENTIFIER") {

									if(reportBulkMeta)
									{
										aamp->SaveTimedMetadata(0, tag.c_str(), content.c_str(), (int)content.size());
									}
									else
									{
										aamp->SaveNewTimedMetadata(0, tag.c_str(), content.c_str(), (int)content.size());
									}
									break;
								}
							}
						}
						continue;
					}
				}
				continue;
			}
			if (name == "SupplementalProperty" && node->HasAttribute("schemeIdUri")) {
				const std::string& schemeIdUri = node->GetAttributeValue("schemeIdUri");
				if (schemeIdUri == aamp->mSchemeIdUriDai && node->HasAttribute("id")) {
					const std::string& ID = node->GetAttributeValue("id");
					if (ID == "identityADS" && node->HasAttribute("value")) {
						const std::string& content = node->GetAttributeValue("value");

						AAMPLOG_TRACE("TimedMetadata: @%1.3f #EXT-X-IDENTITY-ADS:%s", 0.0f, content.c_str());

						for (int i = 0; i < aamp->subscribedTags.size(); i++)
						{
							const std::string& tag = aamp->subscribedTags.at(i);
							if (tag == "#EXT-X-IDENTITY-ADS") {
								if (reportBulkMeta)
								{
									aamp->SaveTimedMetadata(0, tag.c_str(), content.c_str(), (int)content.size());
								}
								else
								{
									aamp->SaveNewTimedMetadata(0, tag.c_str(), content.c_str(), (int)content.size());
								}

								break;
							}
						}
						continue;
					}
					if (ID == "messageRef" && node->HasAttribute("value")) {
						const std::string& content = node->GetAttributeValue("value");

						AAMPLOG_TRACE("TimedMetadata: @%1.3f #EXT-X-MESSAGE-REF:%s", 0.0f, content.c_str());

						for (int i = 0; i < aamp->subscribedTags.size(); i++)
						{
							const std::string& tag = aamp->subscribedTags.at(i);
							if (tag == "#EXT-X-MESSAGE-REF") {
								if(reportBulkMeta)
								{
									aamp->SaveTimedMetadata(0, tag.c_str(), content.c_str(), (int)content.size());
								}
								else
								{
									aamp->SaveNewTimedMetadata(0, tag.c_str(), content.c_str(), (int)content.size());
								}
								break;
							}
						}
						continue;
					}
				}
				continue;
			}
		}
		mCdaiObject->PrunePeriodMaps(newPeriods);
	}
	else
	{
		AAMPLOG_WARN("SubNodes  is empty");  //CID:85449 - Null Returns
	}
}


/**
 * @brief Process supplemental property of a period
 */
void StreamAbstractionAAMP_MPD::ProcessPeriodSupplementalProperty(Node* node, std::string& AdID, uint64_t startMS, uint64_t durationMS, bool isInit, bool reportBulkMeta)
{
	if (node->HasAttribute("schemeIdUri")) {
		const std::string& schemeIdUri = node->GetAttributeValue("schemeIdUri");

		if(!schemeIdUri.empty())
		{
			if ((schemeIdUri == aamp->mSchemeIdUriDai) && node->HasAttribute("id")) {
				const std::string& ID = node->GetAttributeValue("id");
				if ((ID == "Tracking") && node->HasAttribute("value")) {
					const std::string& value = node->GetAttributeValue("value");
					if (!value.empty()) {
						AdID = value;

						// Check if we need to make AdID a quoted-string
						if (AdID.find(',') != std::string::npos) {
							AdID="\"" + AdID + "\"";
						}

						double duration = durationMS / 1000.0f;
						double start = startMS / 1000.0f;

						std::ostringstream s;
						s << "ID=" << AdID;
						s << ",DURATION=" << std::fixed << std::setprecision(3) << duration;
						s << ",PSN=true";

						std::string content = s.str();
						AAMPLOG_TRACE("TimedMetadata: @%1.3f #EXT-X-CUE:%s", start, content.c_str());

						for (int i = 0; i < aamp->subscribedTags.size(); i++)
						{
							const std::string& tag = aamp->subscribedTags.at(i);
							if (tag == "#EXT-X-CUE") {
								if(reportBulkMeta && isInit)
								{
									aamp->SaveTimedMetadata((long long)startMS, tag.c_str(), content.c_str(), (int)content.size());
								}
								else
								{
									aamp->SaveNewTimedMetadata((long long)startMS, tag.c_str(), content.c_str(), (int)content.size());
								}
								break;
							}
						}
					}
				}
			}
			if (!AdID.empty() && (schemeIdUri == "urn:scte:scte130-10:2014")) {
				std::vector<Node*> children = node->GetSubNodes();
				for (size_t i=0; i < children.size(); i++) {
					Node* child = children.at(i);
					std::string name;
					std::string ns;
					ParseXmlNS(child->GetName(), ns, name);
					if (name == "StreamRestrictionListType") {
						ProcessStreamRestrictionList(child, AdID, startMS, isInit, reportBulkMeta);
						continue;
					}
					if (name == "StreamRestrictionList") {
						ProcessStreamRestrictionList(child, AdID, startMS, isInit, reportBulkMeta);
						continue;
					}
					if (name == "StreamRestriction") {
						ProcessStreamRestriction(child, AdID, startMS, isInit, reportBulkMeta);
						continue;
					}
				}
			}
		}
		else
		{
			AAMPLOG_WARN("schemeIdUri  is empty");  //CID:83796 - Null Returns
		}
	}
}


/**
 * @brief Process Period AssetIdentifier
 */
void StreamAbstractionAAMP_MPD::ProcessPeriodAssetIdentifier(Node* node, uint64_t startMS, uint64_t durationMS, std::string& AssetID, std::string& ProviderID, bool isInit, bool reportBulkMeta)
{
	if (node->HasAttribute("schemeIdUri")) {
		const std::string& schemeIdUri = node->GetAttributeValue("schemeIdUri");
		if ((schemeIdUri == "urn:cablelabs:md:xsd:content:3.0") && node->HasAttribute("value")) {
			const std::string& value = node->GetAttributeValue("value");
			if (!value.empty()) {
				size_t pos = value.find("/Asset/");
				if (pos != std::string::npos) {
					std::string assetID = value.substr(pos+7);
					std::string providerID = value.substr(0, pos);
					double duration = durationMS / 1000.0f;
					double start = startMS / 1000.0f;

					AssetID = assetID;
					ProviderID = providerID;

					// Check if we need to make assetID a quoted-string
					if (assetID.find(',') != std::string::npos) {
						assetID="\"" + assetID + "\"";
					}

					// Check if we need to make providerID a quoted-string
					if (providerID.find(',') != std::string::npos) {
						providerID="\"" + providerID + "\"";
					}

					std::ostringstream s;
					s << "ID=" << assetID;
					s << ",PROVIDER=" << providerID;
					s << ",DURATION=" << std::fixed << std::setprecision(3) << duration;

					std::string content = s.str();
					AAMPLOG_TRACE("TimedMetadata: @%1.3f #EXT-X-ASSET-ID:%s", start, content.c_str());

					for (int i = 0; i < aamp->subscribedTags.size(); i++)
					{
						const std::string& tag = aamp->subscribedTags.at(i);
						if (tag == "#EXT-X-ASSET-ID") {
							if(reportBulkMeta && isInit)
							{
								aamp->SaveTimedMetadata((long long)startMS, tag.c_str(), content.c_str(), (int)content.size());
							}
							else
							{
								aamp->SaveNewTimedMetadata((long long)startMS, tag.c_str(), content.c_str(), (int)content.size());
							}
							break;
						}
					}
				}
			}
		}
		else if ((schemeIdUri == "urn:scte:dash:asset-id:upid:2015"))
		{
			double start = startMS / 1000.0f;
			std::ostringstream s;
			for(auto childNode : node->GetSubNodes())
			{
				if(childNode->GetAttributeValue("type") == "URI")
				{
					s << "ID=" << "\"" << childNode->GetAttributeValue("value") << "\"";
				}
				else if(childNode->GetAttributeValue("type") == "ADI")
				{
					s << ",SIGNAL=" << "\"" << childNode->GetAttributeValue("value") << "\"";
				}
			}
			std::string content = s.str();
			AAMPLOG_TRACE("TimedMetadata: @%1.3f #EXT-X-SOURCE-STREAM:%s", start, content.c_str());

			for (int i = 0; i < aamp->subscribedTags.size(); i++)
			{
				const std::string& tag = aamp->subscribedTags.at(i);
				if (tag == "#EXT-X-SOURCE-STREAM") {
					if(reportBulkMeta && isInit)
					{
						aamp->SaveTimedMetadata((long long)startMS, tag.c_str(), content.c_str(), (int)content.size());
					}
					else
					{
						aamp->SaveNewTimedMetadata((long long)startMS, tag.c_str(), content.c_str(), (int)content.size());
					}
					break;
				}
			}
		}

	}
}

/**
 *   @brief Process event stream.
 */
bool StreamAbstractionAAMP_MPD::ProcessEventStream(uint64_t startMS, int64_t startOffsetMS, IPeriod * period, bool reportBulkMeta)
{
	bool ret = false;

	const std::string &prdId = period->GetId();
	if(!prdId.empty())
	{
		uint64_t startMS1 = 0;
		//Vector of pair of scte35 binary data and corresponding duration
		std::vector<EventBreakInfo> eventBreakVec;
		if(isAdbreakStart(period, startMS1, eventBreakVec))
		{
			#define MAX_EVENT_STARTIME (24*60*60*1000)
			uint64_t maxPTSTime = ((uint64_t)0x1FFFFFFFF / (uint64_t)90); // 33 bit pts max converted to ms

			AAMPLOG_WARN("Found CDAI events for period %s ", prdId.c_str());
			for(EventBreakInfo &eventInfo : eventBreakVec)
			{
				uint64_t eventStartTime = startMS; // by default, use the time derived from the period start/duration

				// If we have a presentation time and a valid start time for the stream, then we will use the presentation
				// time to set / adjust the event start and duration relative to the start time of the stream
				if (eventInfo.presentationTime && (startOffsetMS > -1))
				{
					// Adjust for stream start offset and check for pts wrap
					eventStartTime = eventInfo.presentationTime;
					if (eventStartTime < startOffsetMS)
					{
						eventStartTime += (maxPTSTime - startOffsetMS);

						// If the difference is too large (>24hrs), assume this is not a pts wrap and the event is timed
						// to occur before the start - set it to start immediately and adjust the duration accordingly
						if (eventStartTime > MAX_EVENT_STARTIME)
						{
							uint64_t diff = startOffsetMS - eventInfo.presentationTime;
							if (eventInfo.duration > diff)
							{
								eventInfo.duration -= diff;
							}
							else
							{
								eventInfo.duration = 0;
							}
							eventStartTime = 0;
						}
					}
					else
					{
						eventStartTime -= startOffsetMS;
					}
					AAMPLOG_INFO("SCTEDBG adjust start time %" PRIu64 " -> %" PRIu64 " (duration %d)", eventInfo.presentationTime, eventStartTime, eventInfo.duration);
				}
				// Update event break to AAMP's CDAI object so that ad reservations can be processed later.
				aamp->FoundEventBreak(prdId, eventStartTime, eventInfo);

				// Report the event break info to application as timed metadata. This will be done for both live and recorded content.
				// Save the event for later reporting. De-duplication happens in ReportTimedMetadata() (non-bulk mode only).
				if(reportBulkMeta)
				{
					AAMPLOG_INFO("Saving timedMetadata event %s for the period, %s", eventInfo.name.c_str(), prdId.c_str());
					aamp->SaveTimedMetadata(eventStartTime, eventInfo.name.c_str() , eventInfo.payload.c_str(), (int)eventInfo.payload.size(), prdId.c_str(), eventInfo.duration);
				}
				else
				{
					aamp->SaveNewTimedMetadata(eventStartTime, eventInfo.name.c_str(), eventInfo.payload.c_str(), (int)eventInfo.payload.size(), prdId.c_str(), eventInfo.duration);
				}
			}
			ret = true;
		}
	}
	return ret;
}

/**
 * @brief Process Stream restriction list
 */
void StreamAbstractionAAMP_MPD::ProcessStreamRestrictionList(Node* node, const std::string& AdID, uint64_t startMS, bool isInit, bool reportBulkMeta)
{
	std::vector<Node*> children = node->GetSubNodes();
	if(!children.empty())
		{
		for (size_t i=0; i < children.size(); i++) {
			Node* child = children.at(i);
			std::string name;
			std::string ns;
			ParseXmlNS(child->GetName(), ns, name);
			if (name == "StreamRestriction") {
				ProcessStreamRestriction(child, AdID, startMS, isInit, reportBulkMeta);
				continue;
			}
		}
	}
	else
	{
		AAMPLOG_WARN("node is null");  //CID:84081 - Null Returns
	}
}


/**
 * @brief Process stream restriction
 */
void StreamAbstractionAAMP_MPD::ProcessStreamRestriction(Node* node, const std::string& AdID, uint64_t startMS, bool isInit, bool reportBulkMeta)
{
	std::vector<Node*> children = node->GetSubNodes();
	for (size_t i=0; i < children.size(); i++) {
		Node* child = children.at(i);
		if(child != NULL)
			{
			std::string name;
			std::string ns;
			ParseXmlNS(child->GetName(), ns, name);
			if (name == "Ext") {
				ProcessStreamRestrictionExt(child, AdID, startMS, isInit, reportBulkMeta);
				continue;
			}
		}
		else
		{
			AAMPLOG_WARN("child is null");  //CID:84810 - Null Returns
		}
	}
}


/**
 * @brief Process stream restriction extension
 */
void StreamAbstractionAAMP_MPD::ProcessStreamRestrictionExt(Node* node, const std::string& AdID, uint64_t startMS, bool isInit, bool reportBulkMeta)
{
	std::vector<Node*> children = node->GetSubNodes();
	for (size_t i=0; i < children.size(); i++) {
		Node* child = children.at(i);
		std::string name;
		std::string ns;
		ParseXmlNS(child->GetName(), ns, name);
		if (name == "TrickModeRestriction") {
			ProcessTrickModeRestriction(child, AdID, startMS, isInit, reportBulkMeta);
			continue;
		}
	}
}


/**
 * @brief Process trick mode restriction
 */
void StreamAbstractionAAMP_MPD::ProcessTrickModeRestriction(Node* node, const std::string& AdID, uint64_t startMS, bool isInit, bool reportBulkMeta)
{
	double start = startMS / 1000.0f;

	std::string trickMode;
	if (node->HasAttribute("trickMode")) {
		trickMode = node->GetAttributeValue("trickMode");
		if(!trickMode.length())
		{
			AAMPLOG_WARN("trickMode is null");  //CID:86122 - Null Returns
		}
	}

	std::string scale;
	if (node->HasAttribute("scale")) {
		scale = node->GetAttributeValue("scale");
	}

	std::string text = node->GetText();
	if (!trickMode.empty() && !text.empty()) {
		std::ostringstream s;
		s << "ADID=" << AdID
		  << ",MODE=" << trickMode
		  << ",LIMIT=" << text;

		if (!scale.empty()) {
			s << ",SCALE=" << scale;
		}

		std::string content = s.str();
		AAMPLOG_TRACE("TimedMetadata: @%1.3f #EXT-X-TRICKMODE-RESTRICTION:%s", start, content.c_str());

		for (int i = 0; i < aamp->subscribedTags.size(); i++)
		{
			const std::string& tag = aamp->subscribedTags.at(i);
			if (tag == "#EXT-X-TRICKMODE-RESTRICTION") {
				if(reportBulkMeta && isInit)
				{
					aamp->SaveTimedMetadata((long long)startMS, tag.c_str(), content.c_str(), (int)content.size());
				}
				else
				{
					aamp->SaveNewTimedMetadata((long long)startMS, tag.c_str(), content.c_str(), (int)content.size());
				}
				break;
			}
		}
	}
}

/**
 * @brief Check if adaptation set is iframe track
 * @param adaptationSet Pointer to adaptationSet
 * @retval true if iframe track
 */
static bool IsIframeTrack(IAdaptationSet *adaptationSet)
{
	const std::vector<INode *>& subnodes = adaptationSet->GetAdditionalSubNodes();
	for (unsigned i = 0; i < subnodes.size(); i++)
	{
		INode *xml = subnodes[i];
		if(xml != NULL)
		{
			if (xml->GetName() == "EssentialProperty")
			{
				if (xml->HasAttribute("schemeIdUri"))
				{
					const std::string& schemeUri = xml->GetAttributeValue("schemeIdUri");
					if (schemeUri == "http://dashif.org/guidelines/trickmode")
					{
						AAMPLOG_TRACE("AdaptationSet:%d is IframeTrack",adaptationSet->GetId());
						return true;
					}
				}
			}
		}
		else
		{
			AAMPLOG_WARN("xml is null");  //CID:81118 - Null Returns
		}
	}
	return false;
}


/**
 * @brief Get the language for an adaptation set
 */
std::string StreamAbstractionAAMP_MPD::GetLanguageForAdaptationSet(IAdaptationSet *adaptationSet)
{
	std::string lang = adaptationSet->GetLang();
	// If language from adaptation is undefined , retain the current player language
	// Not to change the language .

//	if(lang == "und")
//	{
//		lang = aamp->language;
//	}
	if(!lang.empty())
	{
		lang = Getiso639map_NormalizeLanguageCode(lang,aamp->GetLangCodePreference());
	}
	else
	{
		// set und+id as lang, this is required because sometimes lang is not present and stream has multiple audio track.
		// this unique lang string will help app to SetAudioTrack by index.
		// Attempt is made to make lang unique by picking ID of first representation under current adaptation
		// FIX: Guard against empty representation vector before calling .at(0).
		// Manifests with Early Available Period can contain audio
		// AdaptationSets that have no lang attribute and no Representation children.
		// Previously, calling adaptationSet->GetRepresentation().at(0) on such an empty
		// vector would throw std::out_of_range, causing a crash during tune in
		// StreamAbstractionAAMP_MPD::Init() -> UpdateLanguageList() -> GetLanguageForAdaptationSet().
		const std::vector<IRepresentation*>& representations = adaptationSet->GetRepresentation();
		if(!representations.empty())
		{
			IRepresentation* representation = representations.at(0);
			if(NULL != representation)
			{
				lang = "und_" + representation->GetId();
				if( lang.size() > (MAX_LANGUAGE_TAG_LENGTH-1))
				{
					// Lang string len  should not be more than "MAX_LANGUAGE_TAG_LENGTH" so trim from end
					// lang is sent to metadata event where len of char array  is limited to MAX_LANGUAGE_TAG_LENGTH
					lang = lang.substr(0,(MAX_LANGUAGE_TAG_LENGTH-1));
				}
			}
		}
	}
	return lang;
}

/**
 * @brief Get Adaptation Set at given index for the current period
 *
 * @retval Adaptation Set at given Index
 */
const IAdaptationSet* StreamAbstractionAAMP_MPD::GetAdaptationSetAtIndex(int idx)
{
	assert(idx < mCurrentPeriod->GetAdaptationSets().size());
	return mCurrentPeriod->GetAdaptationSets().at(idx);
}

/**
 * @brief Get Adaptation Set and Representation Index for given profile
 *
 * @retval Adaptation Set and Representation Index pair for given profile
 */
struct ProfileInfo StreamAbstractionAAMP_MPD::GetAdaptationSetAndRepresentationIndicesForProfile(int profileIndex)
{
	assert(profileIndex < GetProfileCount());
	return mProfileMaps.at(profileIndex);
}

/**
 * @brief Update language list state variables
 */
void StreamAbstractionAAMP_MPD::UpdateLanguageList()
{
	size_t numPeriods = mMPDParseHelper->GetNumberOfPeriods();
	for (unsigned iPeriod = 0; iPeriod < numPeriods; iPeriod++)
	{
		IPeriod *period = mpd->GetPeriods().at(iPeriod);
		if(period != NULL)
		{
			size_t numAdaptationSets = period->GetAdaptationSets().size();
			for (int iAdaptationSet = 0; iAdaptationSet < numAdaptationSets; iAdaptationSet++)
			{
				IAdaptationSet *adaptationSet = period->GetAdaptationSets().at(iAdaptationSet);
				if(adaptationSet != NULL)
				{
					if (mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_AUDIO ))
					{
						std::string lang = GetLanguageForAdaptationSet(adaptationSet);
						if(!lang.empty())
						{
							mLangList.insert(lang);
						}
					}
				}
				else
				{
					AAMPLOG_WARN("adaptationSet is null");  //CID:86317 - Null Returns
				}
			}
		}
		else
		{
			AAMPLOG_WARN("period is null");  //CID:83754 - Null Returns
		}
	}
	aamp->StoreLanguageList(mLangList);
}

/**
 * @brief Get the best Audio track by Language, role, and/or codec type
 * @return int selected representation index
 */
int StreamAbstractionAAMP_MPD::GetBestAudioTrackByLanguage( int &desiredRepIdx, StreamOutputFormat &CodecType,
std::vector<AudioTrackInfo> &ac4Tracks, std::string &audioTrackIndex)
{
	int bestTrack = -1;
	unsigned long long bestScore = 0;
	AudioTrackInfo selectedAudioTrack; /**< Selected Audio track information */
	IPeriod *period = mCurrentPeriod;
	bool isMuxedAudio = false; /** Flag to indicate muxed audio track , used by AC4 */
	if(!period)
	{
		AAMPLOG_WARN("period is null");
		return bestTrack;
	}

	size_t numAdaptationSets = period->GetAdaptationSets().size();
	for( int iAdaptationSet = 0; iAdaptationSet < numAdaptationSets; iAdaptationSet++)
	{
		IAdaptationSet *adaptationSet = period->GetAdaptationSets().at(iAdaptationSet);
		if( mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_AUDIO) )
		{
			unsigned long long score = 0;
			std::string trackLabel = adaptationSet->GetLabel();
			std::string trackLanguage = GetLanguageForAdaptationSet(adaptationSet);
			if(trackLanguage.empty())
			{
				isMuxedAudio = true;
				AAMPLOG_INFO("Found Audio Track with no language, look like muxed stream");
			}
			else if( aamp->preferredLanguagesList.size() > 0 )
			{
				auto iter = std::find(aamp->preferredLanguagesList.begin(), aamp->preferredLanguagesList.end(), trackLanguage);
				if(iter != aamp->preferredLanguagesList.end())
				{ // track is in preferred language list
					int distance = (int)std::distance(aamp->preferredLanguagesList.begin(),iter);
					score += ((aamp->preferredLanguagesList.size()-distance)) * AAMP_LANGUAGE_SCORE; // big bonus for language match
				}
			}

			if( aamp->preferredLabelList.size() > 0 )
			{
				auto iter = std::find(aamp->preferredLabelList.begin(), aamp->preferredLabelList.end(), trackLabel);
				if(iter != aamp->preferredLabelList.end())
				{ // track is in preferred language list
					int distance = (int)std::distance(aamp->preferredLabelList.begin(),iter);
					score += ((aamp->preferredLabelList.size()-distance)) * AAMP_LABEL_SCORE; // big bonus for language match
				}
			}

			auto role = adaptationSet->GetRole();
			for (unsigned iRole = 0; iRole < role.size(); iRole++)
			{
				auto rendition = role.at(iRole);
				if (rendition->GetSchemeIdUri().find("urn:mpeg:dash:role:2011") != std::string::npos)
				{
					const auto& trackRendition = rendition->GetValue();
					if (!aamp->preferredRenditionString.empty())
					{
						if (aamp->preferredRenditionString.compare(trackRendition) == 0)
						{
							score += AAMP_ROLE_SCORE;
						}
					}
					else if (trackRendition == "main")
					{
						AAMPLOG_INFO("prioritizing main track");
						score++; // tiebreaker - favor "main"
					}
				}
			}
			if( !aamp->preferredTypeString.empty() )
			{
				for( auto iter : adaptationSet->GetAccessibility() )
				{
					if (iter->GetSchemeIdUri().find("urn:mpeg:dash:role:2011") != string::npos)
					{
						std::string trackType = iter->GetValue();
						if (aamp->preferredTypeString.compare(trackType)==0 )
						{
							score += AAMP_TYPE_SCORE;
						}
					}
				}
			}

			Accessibility accessibilityNode = StreamAbstractionAAMP_MPD::getAccessibilityNode((void* )adaptationSet);
			if (accessibilityNode == aamp->preferredAudioAccessibilityNode)
			{
				if (!accessibilityNode.getSchemeId().empty())
				{
					score += AAMP_SCHEME_ID_SCORE;
				}
			}

			StreamOutputFormat selectedCodecType = FORMAT_UNKNOWN;
			unsigned int selRepBandwidth = 0;
			bool disableEC3 = ISCONFIGSET(eAAMPConfig_DisableEC3);
			// if EC3 disabled, implicitly disable ATMOS
			bool disableATMOS = (disableEC3) ? true : ISCONFIGSET(eAAMPConfig_DisableATMOS);
			bool disableAC3 = ISCONFIGSET(eAAMPConfig_DisableAC3);
			bool disableAC4 = ISCONFIGSET(eAAMPConfig_DisableAC4);
			int audioRepresentationIndex = -1;
			long codecScore = 0;
			bool disabled = false;
			if(!GetPreferredCodecIndex(adaptationSet, audioRepresentationIndex, selectedCodecType, selRepBandwidth, codecScore, disableEC3 , disableATMOS, disableAC4, disableAC3, disabled))
			{
				audioRepresentationIndex = GetDesiredCodecIndex(adaptationSet, selectedCodecType, selRepBandwidth, disableEC3 , disableATMOS, disableAC4, disableAC3, disabled);
				switch( selectedCodecType )
				{
					case FORMAT_AUDIO_ES_AC4:
						if( !disableAC4 )
						{
							score += 10;
						}
						break;

					case FORMAT_AUDIO_ES_ATMOS:
						if( !disableATMOS )
						{
							score += 8;
						}
						break;

					case FORMAT_AUDIO_ES_EC3:
						if( !disableEC3 )
						{
							score += 6;
						}
						break;

					case FORMAT_AUDIO_ES_AC3:
						if( !disableAC3 )
						{
							score += 4;
						}
						break;

					case FORMAT_AUDIO_ES_AAC:
						score += 2;
						break;
						
					case FORMAT_UNKNOWN:
						score += 1;
						break;

					default:
						break;
				}
			}
			else
			{
				score += codecScore;
			}

			/**Add score for language , role and type matching from preselection node for AC4 tracks */
			if ((selectedCodecType == FORMAT_AUDIO_ES_AC4) && isMuxedAudio)
			{
				AAMPLOG_INFO("AC4 Track Selected, get the priority based on language and role" );
				unsigned long long ac4CurrentScore = 0;
				unsigned long long ac4SelectedScore = 0;


				for(const auto& ac4Track:ac4Tracks)
				{
					if (ac4Track.codec.find("ac-4") != std::string::npos)
					{
						//TODO: Non AC4 codec in preselection node as per Dash spec
						//https://dashif.org/docs/DASH-IF-IOP-for-ATSC3-0-v1.0.pdf#page=63&zoom=100,92,113
						continue;
					}
					if( aamp->preferredLanguagesList.size() > 0 )
					{
						auto iter = std::find(aamp->preferredLanguagesList.begin(), aamp->preferredLanguagesList.end(), ac4Track.language);
						if(iter != aamp->preferredLanguagesList.end())
						{ // track is in preferred language list
							int distance = (int)std::distance(aamp->preferredLanguagesList.begin(),iter);
							ac4CurrentScore += ((aamp->preferredLanguagesList.size()-distance)) * AAMP_LANGUAGE_SCORE; // big bonus for language match
						}
					}
					if( !aamp->preferredRenditionString.empty() )
					{
						if( aamp->preferredRenditionString.compare(ac4Track.rendition)==0 )
						{
							ac4CurrentScore += AAMP_ROLE_SCORE;
						}
					}
					if( !aamp->preferredTypeString.empty() )
					{
						if (aamp->preferredTypeString.compare(ac4Track.contentType)==0 )
						{
							ac4CurrentScore += AAMP_TYPE_SCORE;
						}
					}
					if ((ac4CurrentScore > ac4SelectedScore) ||
					((ac4SelectedScore == ac4CurrentScore ) && (ac4Track.bandwidth > selectedAudioTrack.bandwidth)) /** Same track with best quality */
					)
					{
						selectedAudioTrack = ac4Track;
						audioTrackIndex = ac4Track.index; /**< for future reference **/
						ac4SelectedScore = ac4CurrentScore;

					}
				}
				score += ac4SelectedScore;
				//KC
				//PrasePreselection and found language match and add points for language role match type match
			}
			if (disabled || (audioRepresentationIndex < 0))
			{
				/**< No valid representation found in this Adaptation, discard this adaptation */
				score = 0;
			}
			AAMPLOG_INFO( "track#%d::%d -  score = %llu", iAdaptationSet, audioRepresentationIndex,  score );
			if( score > bestScore )
			{
				bestScore = score;
				bestTrack = iAdaptationSet;
				desiredRepIdx = audioRepresentationIndex;
				CodecType = selectedCodecType;
			}
		} // IsContentType(adaptationSet, eMEDIATYPE_AUDIO)
	} // next iAdaptationSet
	if (CodecType == FORMAT_AUDIO_ES_AC4)
	{
		/* TODO: Currently current Audio track is updating only for AC4 need mechanism to update for other tracks also */
		AAMPLOG_INFO( "Audio Track selected index - %s - language : %s rendition : %s - codec - %s  score = %llu", selectedAudioTrack.index.c_str(),
		selectedAudioTrack.language.c_str(), selectedAudioTrack.rendition.c_str(), selectedAudioTrack.codec.c_str(),  bestScore );
	}
	return bestTrack;
}


static std::string NormalizeDASHTextFormat(std::string value)
{
	std::transform(value.begin(), value.end(), value.begin(),
		[](unsigned char ch)
		{
			return static_cast<char>(std::tolower(ch));
		});

	if (value.find("cea-608") != std::string::npos ||
		value.find("cea608") != std::string::npos ||
		value.find("eia608") != std::string::npos)
	{
		return "cea-608";
	}
	if (value.find("cea-708") != std::string::npos ||
		value.find("cea708") != std::string::npos ||
		value.find("eia708") != std::string::npos)
	{
		return "cea-708";
	}
	if (value.find("webvtt") != std::string::npos ||
		value.find("wvtt") != std::string::npos ||
		value.find("text/vtt") != std::string::npos)
	{
		return "webvtt";
	}
	if (value.find("ttml") != std::string::npos ||
		value.find("stpp") != std::string::npos)
	{
		return "ttml";
	}

	return {};
}

static bool AddPreferredTextFormatScore(
	const std::string &format,
	const std::vector<std::string> &preferredFormats,
	unsigned long long &score)
{
	const std::string normalizedFormat = NormalizeDASHTextFormat(format);
	if (normalizedFormat.empty())
	{
		return false;
	}

	auto iter = std::find_if(
		preferredFormats.cbegin(), preferredFormats.cend(),
		[&normalizedFormat](const std::string &preferredFormat)
		{
			return NormalizeDASHTextFormat(preferredFormat) == normalizedFormat;
		});
	if (iter == preferredFormats.cend())
	{
		return false;
	}

	const auto position = std::distance(preferredFormats.cbegin(), iter);
	score += (preferredFormats.size() - position) * AAMP_FORMAT_SCORE;
	return true;
}

static bool IsDASHCaption(IAdaptationSet *adaptationSet)
{
	const auto isCaption = [](const auto &descriptors)
	{
		return std::any_of(descriptors.cbegin(), descriptors.cend(),
			[](const IDescriptor *descriptor)
			{
				return descriptor->GetSchemeIdUri() ==
					"urn:mpeg:dash:role:2011" &&
					descriptor->GetValue() == "caption";
			});
	};
	return isCaption(adaptationSet->GetAccessibility()) ||
		isCaption(adaptationSet->GetRole());
}

/**
 * @fn GetBestTextTrackByLanguage
 *
 * @brief Get the best Text track by Language, role, and schemeId
 * @return int selected representation index
 */
bool StreamAbstractionAAMP_MPD::GetBestTextTrackByLanguage(
	TextTrackInfo &selectedTextTrack,
	const std::vector<TextTrackInfo> &textTracks)
{
	bool bestTrack = false;
	unsigned long long bestScore = 0;
	selectedTextTrack = TextTrackInfo{};
	if (aamp->mTextLanguagePreferenceSet &&
		aamp->preferredTextLanguagesList.empty())
	{
		AAMPLOG_INFO("Empty preferred text languages: text disabled");
		return false;
	}
	const bool hasTextPreference = aamp->mTextLanguagePreferenceSet ||
		!aamp->preferredTextLanguagesList.empty() ||
		!aamp->preferredTextTrackType.empty();
	const bool preferClean = hasTextPreference &&
		aamp->preferredTextTrackType != "CAPTIONS" &&
		aamp->preferredTextRenditionString != "caption" &&
		aamp->preferredTextTypeString != "caption" &&
		!(aamp->preferredTextAccessibilityNode.getSchemeId() ==
			"urn:mpeg:dash:role:2011" &&
		  aamp->preferredTextAccessibilityNode.getStrValue() == "caption");
	std::tuple<size_t, bool, unsigned long long> bestRank{};
	IPeriod *period = mCurrentPeriod;
	if(!period)
	{
		AAMPLOG_WARN("period is null");
		return bestTrack;
	}
	size_t numAdaptationSets = period->GetAdaptationSets().size();
	for( int iAdaptationSet = 0; iAdaptationSet < numAdaptationSets; iAdaptationSet++)
	{
		bool labelFound = false;
		IAdaptationSet *adaptationSet = period->GetAdaptationSets().at(iAdaptationSet);
		if(mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_SUBTITLE) )
		{
			std::string trackLanguage;
			std::string trackRendition;
			std::string trackLabel;
			std::string trackType;
			Accessibility accessibilityNode;
			const bool isCaption = IsDASHCaption(adaptationSet);
			const auto &requestedType = aamp->preferredTextTrackType;
			if ((requestedType == "CAPTIONS" && !isCaption) ||
				(requestedType == "SUBTITLES" &&
				 (isCaption || adaptationSet->GetLabel() == "native")) ||
				(requestedType == "SUBTITLES-NATIVE" &&
				 (isCaption || adaptationSet->GetLabel() != "native")))
			{
				continue;
			}
			unsigned long long score = 1; /** Select first track by default **/
			size_t languagePriority = 0;
			trackLabel = adaptationSet->GetLabel();
			if (!trackLabel.empty())
			{
				if (!aamp->preferredTextLabelString.empty() && aamp->preferredTextLabelString.compare(trackLabel) == 0)
				{
					/**< Label matched **/
					score += AAMP_LABEL_SCORE;
				}
				labelFound = true;
			}
			trackLanguage = GetLanguageForAdaptationSet(adaptationSet);
			if( aamp->preferredTextLanguagesList.size() > 0 )
			{
				auto iter = std::find(aamp->preferredTextLanguagesList.begin(), aamp->preferredTextLanguagesList.end(), trackLanguage);
				if(iter != aamp->preferredTextLanguagesList.end())
				{ // track is in preferred language list
					int dist = (int)std::distance(aamp->preferredTextLanguagesList.begin(),iter);
					score += (aamp->preferredTextLanguagesList.size()-dist) * AAMP_LANGUAGE_SCORE; // big bonus for language match
					languagePriority = aamp->preferredTextLanguagesList.size() - dist;
				}
				else
				{
					continue;
				}
			}

			if( !aamp->preferredTextRenditionString.empty() )
			{
				std::vector<IDescriptor *> rendition = adaptationSet->GetRole();
				for (unsigned iRendition = 0; iRendition < rendition.size(); iRendition++)
				{
					if (rendition.at(iRendition)->GetSchemeIdUri().find("urn:mpeg:dash:role:2011") != string::npos)
					{
						if (!trackRendition.empty())
						{
							trackRendition += ",";
						}
						/**< Save for future use **/
						trackRendition += rendition.at(iRendition)->GetValue();
						/**< If any rendition matched add the score **/
						std::string rend = rendition.at(iRendition)->GetValue();
						if( aamp->preferredTextRenditionString.compare(rend)==0 )
						{
							score += AAMP_ROLE_SCORE;
						}
					}
				}
			}

			if( !aamp->preferredTextTypeString.empty() )
			{
				for( auto iter : adaptationSet->GetAccessibility() )
				{
					if (iter->GetSchemeIdUri().find("urn:mpeg:dash:role:2011") != string::npos)
					{
						if (!trackType.empty())
						{
							trackType += ",";
						}
						trackType += iter->GetValue();
						/**< If any type matched add the score **/
						std::string type = iter->GetValue();
						if (aamp->preferredTextTypeString.compare(type)==0 )
						{
							score += AAMP_TYPE_SCORE;
						}
					}
				}
			}

			accessibilityNode = StreamAbstractionAAMP_MPD::getAccessibilityNode((void *)adaptationSet);
			if (!aamp->preferredTextAccessibilityNode.getSchemeId().empty() &&
				accessibilityNode == aamp->preferredTextAccessibilityNode)
			{
				score += AAMP_SCHEME_ID_SCORE;
			}

			uint32_t selRepBandwidth = 0;
			int textRepresentationIndex = -1;
			std::string name;
			std::string codec;
			std::string mimeType;
			std::string empty;
			std::string type;
			if (isCaption)
			{
				type = "captions";
			}
			else if (labelFound)
			{
				type = "subtitle_" + trackLabel;
			}
			else
			{
				type = "subtitle";
			}

			GetPreferredTextRepresentation(adaptationSet, textRepresentationIndex,
				selRepBandwidth, score, name, codec, mimeType);
			if (textRepresentationIndex < 0)
			{
				continue;
			}
			if (codec.empty())
			{
				codec = mimeType;
			}

			AAMPLOG_INFO( "track#%d::%d - trackLanguage = %s bandwidth = %d score = %llu currentBestScore = %llu ", iAdaptationSet, textRepresentationIndex, trackLanguage.c_str(),
			selRepBandwidth, score, bestScore);
			const auto rank = std::make_tuple(languagePriority,
				preferClean && !isCaption, score);
			if (!bestTrack || rank > bestRank)
			{
				bestTrack = true;
				bestRank = rank;
				bestScore = score;
				std::string index =  std::to_string(iAdaptationSet) + "-" + std::to_string(textRepresentationIndex); //KC
				selectedTextTrack.set(std::move(index), trackLanguage, false, trackRendition, std::move(name), std::move(codec), std::move(empty), trackType, trackLabel, std::move(type), accessibilityNode);
			}
		} // IsContentType(adaptationSet, eMEDIATYPE_SUBTITLE)
	} // next iAdaptationSet

	for (const auto &track : textTracks)
	{
		if (!track.isCC || track.instreamId.empty() ||
			(!aamp->preferredTextTrackType.empty() &&
			 aamp->preferredTextTrackType != "CAPTIONS"))
		{
			continue;
		}

		unsigned long long score = 1;
		size_t languagePriority = 0;
		if (!aamp->preferredTextLanguagesList.empty())
		{
			const std::string trackLanguage =
				Getiso639map_NormalizeLanguageCode(
					track.language, aamp->GetLangCodePreference());
			auto languageIter = std::find(
				aamp->preferredTextLanguagesList.cbegin(),
				aamp->preferredTextLanguagesList.cend(), trackLanguage);
			if (languageIter != aamp->preferredTextLanguagesList.cend())
			{
				const auto position = std::distance(
					aamp->preferredTextLanguagesList.cbegin(), languageIter);
				score += (aamp->preferredTextLanguagesList.size() - position) *
					AAMP_LANGUAGE_SCORE;
				languagePriority =
					aamp->preferredTextLanguagesList.size() - position;
			}
			else
			{
				continue;
			}
		}

		const bool formatMatch = AddPreferredTextFormatScore(
			track.rendition, aamp->preferredTextFormatsList, score);
		if (!formatMatch && aamp->preferredTextTrackType != "CAPTIONS" &&
			aamp->preferredInstreamIdString.empty() &&
			!aamp->mTextLanguagePreferenceSet)
		{
			continue;
		}

		if (!aamp->preferredInstreamIdString.empty())
		{
			if (track.instreamId != aamp->preferredInstreamIdString)
			{
				continue;
			}
			score += AAMP_SCHEME_ID_SCORE;
		}
		if (track.accessibilityItem == aamp->preferredTextAccessibilityNode &&
			!aamp->preferredTextAccessibilityNode.getSchemeId().empty())
		{
			score += AAMP_SCHEME_ID_SCORE;
		}
		if (track.rendition == aamp->preferredTextRenditionString)
		{
			score += AAMP_ROLE_SCORE;
		}
		auto codecIter = std::find(aamp->preferredTextCodecsList.cbegin(),
			aamp->preferredTextCodecsList.cend(), track.codec);
		if (codecIter != aamp->preferredTextCodecsList.cend())
		{
			score += std::distance(codecIter,
				aamp->preferredTextCodecsList.cend()) * AAMP_CODEC_SCORE;
		}
		const auto rank = std::make_tuple(languagePriority, false, score);
		if (!bestTrack || rank > bestRank)
		{
			bestTrack = true;
			bestRank = rank;
			bestScore = score;
			selectedTextTrack = track;
		}
	}

	return bestTrack;
}

void StreamAbstractionAAMP_MPD::StartSubtitleParser()
{
	class MediaStreamContext *subtitle = mMediaStreamContext[eMEDIATYPE_SUBTITLE].get();
	if (subtitle && subtitle->enabled && subtitle->mSubtitleParser)
	{
		auto seekPoint = aamp->seek_pos_seconds;
		if(aamp->IsLive())
		{ // adjust subtitle presentation start to align with AV live offset
			seekPoint -= aamp->mLiveOffset;
		}
		else
		{ // absolute to relative correction for subtec synchronization within period
			seekPoint -= aamp->mNextPeriodStartTime;
		}

		SegmentTemplates segmentTemplates(subtitle->representation->GetSegmentTemplate(),
										  subtitle->adaptationSet->GetSegmentTemplate() );
		uint64_t presentationTimeOffset = segmentTemplates.GetPresentationTimeOffset();
		uint32_t tScale = segmentTemplates.GetTimescale();
		seekPoint += presentationTimeOffset/(double)tScale;

		// seekPoint can end up -0.088400000000000006 here
		// 0.1 seems too big an epsilon
		// need to check the math leading up to above value to see if precision can be improved

		if (seekPoint < -FLOATING_POINT_EPSILON )
		{
			AAMPLOG_INFO("Not reached start point yet - returning");
			return;
		}

		AAMPLOG_INFO("sending init seekPoint=%.3f", seekPoint);
		subtitle->mSubtitleParser->init(seekPoint, 0);
		subtitle->mSubtitleParser->mute(aamp->subtitles_muted);
		subtitle->mSubtitleParser->isLinear(mIsLiveStream);
	}
}

void StreamAbstractionAAMP_MPD::PauseSubtitleParser(bool pause)
{
	class MediaStreamContext *subtitle = mMediaStreamContext[eMEDIATYPE_SUBTITLE].get();
	if (subtitle && subtitle->enabled && subtitle->mSubtitleParser)
	{
		AAMPLOG_INFO("setting subtitles pause state = %d", pause);
		subtitle->mSubtitleParser->pause(pause);
	}
}

/** Static function Do not use aamp log function **/
Accessibility StreamAbstractionAAMP_MPD::getAccessibilityNode(AampJsonObject &accessNode)
{
	std::string strSchemeId;
	std::string strValue;
	int intValue = -1;
	Accessibility accessibilityNode;
	if (accessNode.get(std::string("scheme"), strSchemeId))
	{
		if (accessNode.get(std::string("string_value"), strValue) ||
			accessNode.get(std::string("value"), strValue))
		{
			accessibilityNode.setAccessibilityData(std::move(strSchemeId), strValue);
		}
		else if(accessNode.get(std::string("int_value"), intValue))
		{
			accessibilityNode.setAccessibilityData(std::move(strSchemeId), intValue);
		}
	}
	return accessibilityNode;
}

/** Static function Do not use aamp log function **/
Accessibility StreamAbstractionAAMP_MPD::getAccessibilityNode(void* adaptationSetShadow)
{
	IAdaptationSet *adaptationSet = (IAdaptationSet*) adaptationSetShadow;
	Accessibility accessibilityNode;
	if (adaptationSet)
	{
		for( auto iter : adaptationSet->GetAccessibility() )
		{
			std::string schemeId  = iter->GetSchemeIdUri();
			std::string strValue = iter->GetValue();
			if (schemeId == "urn:mpeg:dash:role:2011" &&
				strValue == "caption")
			{
				accessibilityNode.setAccessibilityData(std::move(schemeId), strValue);
				break;
			}
			if (accessibilityNode.getSchemeId().empty())
			{
				accessibilityNode.setAccessibilityData(std::move(schemeId), strValue);
			}
		}
	}
	return accessibilityNode;
}

/**
 * @fn AddIfUnique
 * @brief Adds a text track to the list if it is not already in list
 * @return true if the text track was added, false otherwise
 */
bool StreamAbstractionAAMP_MPD::AddIfUnique(std::vector<TextTrackInfo> &tTracks, TextTrackInfo value)
{
	if (std::find(tTracks.begin(), tTracks.end(), value) == tTracks.end())
	{
		tTracks.push_back(std::move(value));
		return true;
	}
	return false;
}

/**
 * @fn ParseTrackInformation
 *
 * @brief get the Label value from adaptation in Dash
 * @return void
 */
void StreamAbstractionAAMP_MPD::ParseTrackInformation(IAdaptationSet *adaptationSet, uint32_t iAdaptationIndex, AampMediaType media, std::vector<AudioTrackInfo> &aTracks, std::vector<TextTrackInfo> &tTracks)
{
	if(adaptationSet)
	{
		bool labelFound = false;
		bool schemeIdFound = false;
		std::string type = "";
		/** Populate Common for all tracks */

		Accessibility accessibilityNode = StreamAbstractionAAMP_MPD::getAccessibilityNode((void*)adaptationSet);
		if (!accessibilityNode.getSchemeId().empty())
		{
			schemeIdFound = true;
		}

		/**< Audio or Subtitle representations **/
		if (eMEDIATYPE_AUDIO == media || eMEDIATYPE_SUBTITLE == media)
		{
			std::string lang = GetLanguageForAdaptationSet(adaptationSet);
			const std::vector<IRepresentation *>& representation = adaptationSet->GetRepresentation();
			std::string codec;
			std::string group; // value of <Role>, empty if <Role> not present
			std::string accessibilityType; // value of <Accessibility> //KC
			std::string empty;
			std::string label = adaptationSet->GetLabel();
			if(!label.empty())
			{
				labelFound = true;
			}
			if (eMEDIATYPE_AUDIO == media)
			{
				if (schemeIdFound)
				{
					type = "audio_" + accessibilityNode.getStrValue();
				}
				else if (labelFound)
				{
					type = "audio_" + label;
				}
				else
				{
					type = "audio";
				}
			}
			else if (eMEDIATYPE_SUBTITLE == media)
			{
				if (IsDASHCaption(adaptationSet))
				{
					type = "captions";
				}
				else if (labelFound)
				{
					type = "subtitle_" + label;
				}
				else
				{
					type = "subtitle";
				}
			}

			std::vector<IDescriptor *> role = adaptationSet->GetRole();
			for (unsigned iRole = 0; iRole < role.size(); iRole++)
			{
				if (role.at(iRole)->GetSchemeIdUri().find("urn:mpeg:dash:role:2011") != string::npos)
				{
					if (!group.empty())
					{
						group += ",";
					}
					group += role.at(iRole)->GetValue();
				}
			}
			for( auto iter : adaptationSet->GetAccessibility() )
			{
				if (iter->GetSchemeIdUri().find("urn:mpeg:dash:role:2011") != string::npos)
				{
					if (!accessibilityType.empty())
					{
						accessibilityType += ",";
					}
					accessibilityType += iter->GetValue();
				}
			}
			// check for codec defined in Adaptation Set
			const std::vector<string> adapCodecs = adaptationSet->GetCodecs();
			for (int representationIndex = 0; representationIndex < representation.size(); representationIndex++)
			{
				std::string index = std::to_string(iAdaptationIndex) + "-" + std::to_string(representationIndex);
				const dash::mpd::IRepresentation *rep = representation.at(representationIndex);
				std::string name = rep->GetId();
				BitsPerSecond bandwidth = rep->GetBandwidth();
				const std::vector<std::string> repCodecs = rep->GetCodecs();
				bool isAvailable = !mMPDParseHelper->IsEmptyAdaptation(adaptationSet);
				// check if Representation includes codec
				if (repCodecs.size())
				{
					codec = repCodecs.at(0);
				}
				else if (adapCodecs.size()) // else check if Adaptation has codec
				{
					codec = adapCodecs.at(0);
				}
				else
				{
					// For subtitle, it might be vtt/ttml format
					PeriodElement periodElement(adaptationSet, rep);
					codec = periodElement.GetMimeType();
				}

				if (eMEDIATYPE_AUDIO == media)
				{
					if ((codec.find("ac-4") != std::string::npos) && lang.empty())
					{
						/* Incase of AC4 muxed audio track, track information is already provided by preselection node*/
						AAMPLOG_WARN("AC4 muxed audio track detected.. Skipping..");
					}
					else
					{
						AAMPLOG_MIL("StreamAbstractionAAMP_MPD: Audio Track - lang:%s, group:%s, name:%s, codec:%s, bandwidth:%" BITSPERSECOND_FORMAT ", AccessibilityType:%s label:%s type:%s availability:%d",
						lang.c_str(), group.c_str(), name.c_str(), codec.c_str(), bandwidth, accessibilityType.c_str(), label.c_str(), type.c_str(), isAvailable);
						aTracks.push_back(AudioTrackInfo(std::move(index), lang, group, std::move(name), codec, bandwidth, accessibilityType, false, label, type, accessibilityNode, isAvailable));
					}
				}
				else
				{
					AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Text Track - lang:%s, isCC:0, group:%s, name:%s, codec:%s, accessibilityType:%s label:%s type:%s availability:%d",
						lang.c_str(), group.c_str(), name.c_str(), codec.c_str(), accessibilityType.c_str(), label.c_str(), type.c_str(), isAvailable);
					tTracks.push_back(TextTrackInfo(std::move(index), lang, false, group, std::move(name), codec, empty, accessibilityType, label, type, accessibilityNode, isAvailable));
				}
			}
		}
		// Look in VIDEO adaptation for inband CC track related info
		else if ((eMEDIATYPE_VIDEO == media) && (!IsIframeTrack(adaptationSet)))
		{
			std::vector<IDescriptor *> adapAccessibility = adaptationSet->GetAccessibility();
			for (int index = 0 ; index < adapAccessibility.size(); index++)
			{
				std::string schemeId = adapAccessibility.at(index)->GetSchemeIdUri();
				if (schemeId.find("urn:scte:dash:cc:cea") != string::npos)
				{
					std::string lang, id;
					std::string value = adapAccessibility.at(index)->GetValue();
					Accessibility serviceAccessibility(schemeId, value);
					if (!value.empty())
					{
						// Expected formats : 	eng;deu
						// 			CC1=eng;CC2=deu
						//			1=lang:eng;2=lang:deu
						//			1=lang:eng;2=lang:eng,war:1,er:1
						size_t delim = value.find(';');
						while (delim != std::string::npos)
						{
							ParseCCStreamIDAndLang(value.substr(0, delim), id, lang);
							lang = Getiso639map_NormalizeLanguageCode(
								lang, aamp->GetLangCodePreference());

							TextTrackInfo textTrack = TextTrackInfo(true, schemeId);
							textTrack.setInstreamId(id);
							textTrack.setLanguage(lang);
							textTrack.setType("captions");
							textTrack.setCodec(id);
							textTrack.setAccessibilityItem(serviceAccessibility);
							if (AddIfUnique(tTracks, textTrack))
							{
								AAMPLOG_INFO("StreamAbstractionAAMP_MPD: CC Track - lang:%s, isCC:1, group:%s, id:%s",
											 lang.c_str(), schemeId.c_str(), id.c_str());
							}
							value = value.substr(delim + 1);
							delim = value.find(';');
						}
						ParseCCStreamIDAndLang(std::move(value), id, lang);
						lang = Getiso639map_NormalizeLanguageCode(lang,aamp->GetLangCodePreference());

						TextTrackInfo textTrack = TextTrackInfo(true, schemeId);
						textTrack.setInstreamId(id);
						textTrack.setLanguage(lang);
						textTrack.setType("captions");
						textTrack.setCodec(id);
						textTrack.setAccessibilityItem(serviceAccessibility);
						if (AddIfUnique(tTracks, textTrack))
						{
							AAMPLOG_INFO("StreamAbstractionAAMP_MPD: CC Track - lang:%s, isCC:1, group:%s, id:%s",
										 lang.c_str(), schemeId.c_str(), id.c_str());
						}
					}
					else
					{
						// value = empty is highly discouraged as per spec, just added as fallback

						TextTrackInfo textTrack = TextTrackInfo(true, schemeId);
						textTrack.setAccessibilityItem(accessibilityNode);
						textTrack.setAvailable(true);
						if (AddIfUnique(tTracks, textTrack))
						{
							AAMPLOG_INFO("StreamAbstractionAAMP_MPD: CC Track - group:%s, isCC:1", schemeId.c_str());
						}
					}
				}
			}
		}
	}//NULL Check
}
/**
 * @brief Switch to the corresponding subtitle track, Load new subtitle, flush the old subtitle fragments,
 * select the new subtitle track, set the new subtitle info, update the new subtitle track, then skip to the appropriate
 * path to download.
 */
void StreamAbstractionAAMP_MPD::SwitchSubtitleTrack(bool newTune)
{
	AAMPStatusType ret = eAAMPSTATUS_OK;
	uint32_t fragmentDuration = 0;
	uint64_t oldMediaSequenceNumber = 0;
	int diffFragmentsDownloaded = 0;
	double offsetFromStart;
	std::string tTrackIdx;
	double   oldPlaylistPosition,diffInFetchedDuration,diffInInjectedDuration,newInjectedPosition;

	class MediaStreamContext *pMediaStreamContext = mMediaStreamContext[eMEDIATYPE_SUBTITLE].get();
	if ((!pMediaStreamContext) || (!pMediaStreamContext->enabled))
	{
		AAMPLOG_WARN("pMediaStreamContext  is null");
		pMediaStreamContext->NotifyCachedSubtitleFragmentAvailable();
		return;
	}
	AbortWaitForAudioTrackCatchup(true);

	/* Flush Subtitle Fragments from worker and cache*/
	aamp->GetAampTrackWorkerManager()->ResetWorker(eMEDIATYPE_SUBTITLE);
	pMediaStreamContext->LoadNewSubtitle(true);
	/* Flush Subtitle Fragments */
	pMediaStreamContext->FlushFragments();
	auto timeBasedBuffer = pMediaStreamContext->GetTimeBasedBufferManager();
	if(timeBasedBuffer)
	{
		timeBasedBuffer->ClearBuffer();
	}
	if( pMediaStreamContext->freshManifest )
	{
		/*In Live scenario, the manifest refresh got happened frequently,so in the UpdateTrackinfo(), all the params
		* get reset lets say.., pMediaStreamContext->fragmentDescriptor.Number, fragmentTime.., so during that case, we are getting
		* totalfetchDuration, totalInjectedDuration as negative values once we subtract the OldPlaylistpositions with the Newplaylistpositions, for avoiding
		* this in the case if the manifest got updated, we have called the PushNextFragment(), for the proper update of the params like
		* pMediaStreamContext->fragmentTime, pMediaStreamContext->fragmentDescriptor.Number and pMediaStreamContext->fragmentDescriptor.Time
		*/
		AAMPLOG_INFO("Manifest got updated[%u]",pMediaStreamContext->freshManifest);
		PushNextFragment(pMediaStreamContext, getCurlInstanceByMediaType(static_cast<AampMediaType>(eMEDIATYPE_SUBTITLE)),true);
	}
	/* Switching to selected Subtitle Track */
	if (!ISCONFIGSET(eAAMPConfig_DisableTTML))
	{
		SelectSubtitleTrack(newTune,mTextTracks,tTrackIdx);
	}
	else
	{
		AAMPLOG_INFO("TTML is disabled");
	}
	SetTextTrackInfo(mTextTracks, tTrackIdx);
	printSelectedTrack(tTrackIdx, eMEDIATYPE_SUBTITLE);
	/* Caching the oldPlaylistPosition and oldMediaSequenceNumber */
	oldPlaylistPosition = pMediaStreamContext->fragmentTime;
	oldMediaSequenceNumber = pMediaStreamContext->fragmentDescriptor.Number;

	/* Getting Gstreamer Play position */
	offsetFromStart = aamp->GetPositionSeconds() - aamp->culledSeconds;
	AAMPLOG_INFO( "Playlist pos offsetFromStart[%lf] culledSeconds[%lf]",offsetFromStart,aamp->culledSeconds );

	UpdateSeekPeriodOffset(offsetFromStart);
	AAMPLOG_INFO( "Updated pos offsetFromStart[%lf] culledSeconds[%lf]",offsetFromStart,aamp->culledSeconds );

	/*Updating subtitle Tracks info*/
	ret = UpdateMediaTrackInfo(eMEDIATYPE_SUBTITLE);
	if (ret != eAAMPSTATUS_OK)
	{
		pMediaStreamContext->NotifyCachedSubtitleFragmentAvailable();
		return;
	}
	/* Skipping the subtitle fragments to reach the current position for fetching */
	SkipFragments(pMediaStreamContext, offsetFromStart, true);

	/* Getting current fragment duration, for calculating the injected duration timestamp, because the current injected time
	 * calculation requires the start time of the fragment which is downloaded, so subtracting the fragment duration for identification
	 * the starttime of the downloaded fragment.
	 */
	fragmentDuration = GetCurrentFragmentDuration( pMediaStreamContext );

	/* In the case, If the Skiptime is 0, In the Skipfragment the lastsegment related params were not updated.,
	* due to the cond (pMediaStreamContext->fragmentDescriptor.Time<pMediaStreamContext->lastSegmentTime),in the PushNextFragment()
	* loops untill the Fdt time reaches the last segment time and the wrong Audio fragment gets Pushed, so reseting all the
	* lastsegment related params here...
	*/
	pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time - fragmentDuration;
	pMediaStreamContext->lastSegmentDuration = pMediaStreamContext->fragmentDescriptor.Time;
	pMediaStreamContext->lastSegmentNumber = pMediaStreamContext->fragmentDescriptor.Number - 1;

	/* Calculating the start time of the downloaded fragment */
	newInjectedPosition = static_cast<double>(pMediaStreamContext->fragmentDescriptor.Time - fragmentDuration) / pMediaStreamContext->fragmentDescriptor.TimeScale;

	/*Calculating the difference in Fetched duration, injected duration and diff in Media Sequence number */
	diffInFetchedDuration = oldPlaylistPosition - pMediaStreamContext->fragmentTime;
	diffInInjectedDuration = ( pMediaStreamContext->GetLastInjectedPosition() - newInjectedPosition );
	diffFragmentsDownloaded = static_cast<int>(oldMediaSequenceNumber) - static_cast<int>(pMediaStreamContext->fragmentDescriptor.Number);

	AAMPLOG_INFO("Calculated diffInFetchedDuration[%lf] diffFragmentsDownloaded[%u] diffInInjectedDuration[%lf] LastInjectedDuration[%lf] Duration[%u], newInjectedPosition[%lf]",
		diffInFetchedDuration,diffFragmentsDownloaded, diffInInjectedDuration, pMediaStreamContext->GetLastInjectedPosition(), fragmentDuration, newInjectedPosition );

	pMediaStreamContext->resetAbort(false);
	pMediaStreamContext->OffsetTrackParams(diffInFetchedDuration, diffInInjectedDuration, diffFragmentsDownloaded);

	/*Fetch and injecting initialization params*/
	FetchAndInjectInitialization(eMEDIATYPE_SUBTITLE, false);
	if(!aamp->IsGstreamerSubsEnabled())
	{
		AAMPLOG_INFO("gstreamer not enabled");
		pMediaStreamContext->mSubtitleParser->init(aamp->GetPositionSeconds(), aamp->GetBasePTS());
	}
}
/**
 * @brief Selects the subtitle track based on the available audio tracks and updates the desired representation index.
 *
 */
void StreamAbstractionAAMP_MPD::SelectSubtitleTrack(bool newTune, std::vector<TextTrackInfo> &tTracks ,std::string &tTrackIdx)
{
	IPeriod *period = mCurrentPeriod;
	int  selAdaptationSetIndex = -1;
	int selRepresentationIndex = -1;
	TextTrackInfo preferredTextTrack;
	std::vector<AudioTrackInfo> aTracks;//aTracks is only used for calling ParseTrackInformation

	class MediaStreamContext *pMediaStreamContext = mMediaStreamContext[eMEDIATYPE_SUBTITLE].get();
	if (!pMediaStreamContext)
	{
		AAMPLOG_ERR("Missing subtitle media context");
		return;
	}
	pMediaStreamContext->enabled = false;

	if(!period)
	{
		AAMPLOG_WARN("period is null");  //CID:84742 - Null Returns
		return;
	}

	// Skip OOB subtitle scoring on seek/trickplay resume when the app
	// explicitly selected a CC track. Preserve the current text-track list
	// and selection so callers don't accidentally clear it.
	if (aamp->GetPreferredTextTrack().isCC &&
		(aamp->mTextTrackExplicitlySelected ||
		 (!aamp->mTextLanguagePreferenceSet &&
		  aamp->preferredTextTrackType.empty())))
	{
		tTracks = mTextTracks;
		tTrackIdx = mTextTrackIndex;
		AAMPLOG_INFO("SelectSubtitleTrack: CC track explicitly selected, skipping OOB subtitle selection");
		return;
	}

	size_t numAdaptationSets = period->GetAdaptationSets().size();
	std::vector<TextTrackInfo> parsedTracks;
	for (unsigned iAdaptationSet = 0;
		iAdaptationSet < numAdaptationSets; ++iAdaptationSet)
	{
		auto *adaptationSet = period->GetAdaptationSets().at(iAdaptationSet);
		if (mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_SUBTITLE))
		{
			ParseTrackInformation(adaptationSet, iAdaptationSet,
				eMEDIATYPE_SUBTITLE, aTracks, parsedTracks);
		}
		else if (mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_VIDEO))
		{
			ParseTrackInformation(adaptationSet, iAdaptationSet,
				eMEDIATYPE_VIDEO, aTracks, parsedTracks);
		}
	}
	for (auto &track : parsedTracks)
	{
		AddIfUnique(tTracks, std::move(track));
	}
	tTrackIdx.clear();
	if (AAMP_NORMAL_PLAY_RATE == mPlayRate)
	{
		if (!GetBestTextTrackByLanguage(preferredTextTrack, tTracks))
		{
			aamp->mTextTrackSelectionDisabled =
				aamp->mTextLanguagePreferenceSet ||
				!aamp->preferredTextLanguagesList.empty() ||
				!aamp->preferredTextTrackType.empty();
			if (aamp->mTextTrackSelectionDisabled)
			{
				aamp->SetPreferredTextTrack(TextTrackInfo{});
				PlayerCCManager::GetInstance()->SetStatus(false);
				aamp->mIsInbandCC = false;
				if (pMediaStreamContext->mSubtitleParser)
				{
					pMediaStreamContext->mSubtitleParser->mute(true);
				}
				aamp->SetCCStatus(aamp->GetCCStatus());
				AAMPLOG_INFO("No preferred text match: text presentation disabled");
			}
			return;
		}
		aamp->mTextTrackSelectionDisabled = false;
		if (preferredTextTrack.isCC &&
			!preferredTextTrack.instreamId.empty())
		{
			aamp->mIsInbandCC = true;
			aamp->SetPreferredTextTrack(preferredTextTrack);
			aamp->SetCCStatus(aamp->GetCCStatus());
			aamp->SetClosedCaptionsFromTextTrack(preferredTextTrack);
			tTrackIdx = preferredTextTrack.index;
			AAMPLOG_INFO(
				"Selected preferred in-band caption service: format=%s id=%s",
				NormalizeDASHTextFormat(
					preferredTextTrack.rendition).c_str(),
				preferredTextTrack.instreamId.c_str());
			return;
		}
		if (sscanf(preferredTextTrack.index.c_str(), "%d-%d",
				&selAdaptationSetIndex, &selRepresentationIndex) != 2 ||
			selAdaptationSetIndex < 0 ||
			static_cast<size_t>(selAdaptationSetIndex) >= numAdaptationSets ||
			selRepresentationIndex < 0 ||
			static_cast<size_t>(selRepresentationIndex) >=
				period->GetAdaptationSets().at(selAdaptationSetIndex)->
					GetRepresentation().size())
		{
			AAMPLOG_ERR("Invalid selected DASH text index: %s",
				preferredTextTrack.index.c_str());
			return;
		}
	}

	if (selAdaptationSetIndex != -1)
	{
		if (aamp->mIsInbandCC)
		{
			PlayerCCManager::GetInstance()->SetStatus(false);
		}
		aamp->mIsInbandCC = false;
		AAMPLOG_WARN("SDW config set %d", ISCONFIGSET(eAAMPConfig_GstSubtecEnabled));
		if (!ISCONFIGSET(eAAMPConfig_GstSubtecEnabled))
		{
			const IAdaptationSet *pAdaptationSet = period->GetAdaptationSets().at(selAdaptationSetIndex);
			PeriodElement periodElement(pAdaptationSet, pAdaptationSet->GetRepresentation().at(selRepresentationIndex));
			std::string mimeType = periodElement.GetMimeType();
			if (mimeType.empty())
			{
				if (!pMediaStreamContext->mSubtitleParser)
				{
					AAMPLOG_WARN("mSubtitleParser is NULL");
				}
				else if (pMediaStreamContext->mSubtitleParser->init(0.0, 0))
				{
					pMediaStreamContext->mSubtitleParser->mute(aamp->subtitles_muted);
				}
				else
				{
					pMediaStreamContext->mSubtitleParser.reset(nullptr);
					pMediaStreamContext->mSubtitleParser = NULL;
				}
			}
			bool isExpectedMimeType = !mimeType.compare("text/vtt");
			pMediaStreamContext->mSubtitleParser = this->RegisterSubtitleParser_CB( std::move(mimeType), isExpectedMimeType);
			if (!pMediaStreamContext->mSubtitleParser)
			{
				pMediaStreamContext->enabled = false;
				selAdaptationSetIndex = -1;
			}
		}
		if (-1 != selAdaptationSetIndex)
			tTrackIdx = std::to_string(selAdaptationSetIndex) + "-" + std::to_string(selRepresentationIndex);

		// direct-rialto's subtitle playContext (AampMp4Demuxer) is never torn down/recreated here,
		// unlike mSubtitleParser above, so pausing injection isn't needed.
		// It also needs the new period's init segment to keep flowing through
		// the (unblocked) injector to reach AttachSource/SetStreamCaps.
		if (!ISCONFIGSET(eAAMPConfig_useDirectRialto))
		{
			aamp->StopTrackDownloads(eMEDIATYPE_SUBTITLE);
		}
	}
	if ((AAMP_NORMAL_PLAY_RATE == mPlayRate) && (pMediaStreamContext->enabled == false) && (selAdaptationSetIndex >= 0))
	{
		pMediaStreamContext->enabled = true;
		pMediaStreamContext->adaptationSetIdx = selAdaptationSetIndex;
		pMediaStreamContext->representationIndex = selRepresentationIndex;
		pMediaStreamContext->profileChanged = true;

		AAMPLOG_MIL("StreamAbstractionAAMP_MPD: Media[%s] Adaptation set[%d] RepIdx[%d] TrackCnt[%zu]",
		GetMediaTypeName(eMEDIATYPE_SUBTITLE),selAdaptationSetIndex,selRepresentationIndex,mActiveTracks.Load().Size() + 1 );

		AAMPLOG_MIL("Queueing content protection from StreamSelection for type:%d", eMEDIATYPE_SUBTITLE);
		QueueContentProtection(period, selAdaptationSetIndex,eMEDIATYPE_SUBTITLE );
		// Check if the track was enabled mid-playback, eg - subtitles. Then we might need to start injection loop
		// For now, do this only for subtitles
		if (!newTune &&
			!pMediaStreamContext->isFragmentInjectorThreadStarted())
		{
			AAMPLOG_WARN("Subtitle track enabled, but fragmentInjection loop not yet started! Starting now..");
			aamp->ResumeTrackInjection(eMEDIATYPE_SUBTITLE);
			// TODO: This could be moved to StartInjectLoop, but due to lack of testing will keep it here for now
			if(pMediaStreamContext->playContext)
			{
				pMediaStreamContext->playContext->reset();
			}
			pMediaStreamContext->StartInjectLoop();
		}
	}
	if((selAdaptationSetIndex < 0) && (mPlayRate == AAMP_NORMAL_PLAY_RATE))
	{
		AAMPLOG_WARN("StreamAbstractionAAMP_MPD: No valid adaptation set found for Media[%s]",GetMediaTypeName(eMEDIATYPE_SUBTITLE));
	}

	AAMPLOG_MIL("StreamAbstractionAAMP_MPD: Media[%s] %s",
		GetMediaTypeName(eMEDIATYPE_SUBTITLE), pMediaStreamContext->enabled?"enabled":"disabled");

	// Enable/ disable subtitle mediastream context based on stream selection status
	if (ISCONFIGSET(eAAMPConfig_EnablePTSReStamp) && pMediaStreamContext->playContext)
	{
		pMediaStreamContext->playContext->enable(pMediaStreamContext->enabled);
	}
	if (pMediaStreamContext->enabled)
	{
		aamp->SetCCStatus(aamp->GetCCStatus());
	}
}
/**
 * @brief Selects the audio track based on the available audio tracks and updates the desired representation index.
 *
 * This function selects the audio track from the given vector of AC4 audio tracks based on audio track selection logic
 * It also updates the audioAdaptationSetIndex and audioRepresentationIndex variables accordingly.
 *
 * @param[in] aTracks The vector of available audio tracks. These are the parsed ac4 tracks
 * @param[out] aTrackIdx The selected audio track index.
 * @param[out] audioAdaptationSetIndex The index of the selected audio adaptation set.
 * @param[out] audioRepresentationIndex The index of the selected audio representation.
 */
void StreamAbstractionAAMP_MPD::SelectAudioTrack(std::vector<AudioTrackInfo> &aTracks, std::string &aTrackIdx, int &audioAdaptationSetIndex, int &audioRepresentationIndex)
{
	IPeriod *period = mCurrentPeriod;
	int desiredRepIdx = -1;
	StreamOutputFormat selectedCodecType = FORMAT_UNKNOWN;
	bool disableAC4 = ISCONFIGSET(eAAMPConfig_DisableAC4);

	if (!period)
	{
		AAMPLOG_WARN("period is null");
		return;
	}
	if (!disableAC4)
	{
		std::vector<AudioTrackInfo> ac4Tracks;
		ParseAvailablePreselections(period, ac4Tracks);
		aTracks.insert(aTracks.end(), ac4Tracks.begin(), ac4Tracks.end());
	}
	audioAdaptationSetIndex = GetBestAudioTrackByLanguage(desiredRepIdx, selectedCodecType, aTracks, aTrackIdx);
	IAdaptationSet *audioAdaptationSet = NULL;

	if (audioAdaptationSetIndex >= 0)
	{
		audioAdaptationSet = period->GetAdaptationSets().at(audioAdaptationSetIndex);
	}
	if (audioAdaptationSet)
	{
		std::string lang = GetLanguageForAdaptationSet(audioAdaptationSet);
		if (desiredRepIdx != -1)
		{
			audioRepresentationIndex = desiredRepIdx;
			mAudioType = selectedCodecType;
		}
		AAMPLOG_MIL("StreamAbstractionAAMP_MPD: lang[%s] AudioType[%d]", lang.c_str(), selectedCodecType);
	}
	else
	{
		AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Unable to get audioAdaptationSet.");
	}
	/* To solve a no audio issue - Force configure gst audio pipeline/playbin in the case of multi period
	* multi audio codec available for current decoding language on stream. For example, first period has AAC: no EC3,
	* so the player will choose AAC then start decoding, but in the forthcoming periods,
	* if the stream has AAC and EC3 for the current decoding language then as per the EC3(default priority)
	* the player will choose EC3 but the audio pipeline actually not configured in this case to affect this change.
	*/
	if (aamp->mPreviousAudioType != selectedCodecType)
	{
		AAMPLOG_MIL("StreamAbstractionAAMP_MPD: AudioType Changed %d -> %d", aamp->mPreviousAudioType, selectedCodecType);
		aamp->mPreviousAudioType = selectedCodecType;
		SetESChangeStatus();
	}
}

/**
 * @brief Stops the Track Injection,Restarts once the track has been changed
 */
void StreamAbstractionAAMP_MPD::RefreshTrack(AampMediaType type)
{
	MediaStreamContext *track = mMediaStreamContext[type].get();

	if (track && track->Enabled())
	{
		if(type == eMEDIATYPE_AUDIO)
		{
			track->refreshAudio = true;
		}
		else
		{
			track->refreshSubtitles = true;
		}
		track->AbortWaitForCachedAndFreeFragment(true);
		aamp->StopTrackInjection(type);
		// Save the latency monitor state before disabling - it will be restored after the switch only if it was active prior
		mSavedLatencyMonitorState  = aamp->IsLatencyMonitorEnabled();
		aamp->EnableLatencyMonitor(false);
	}
}

/**
 * @brief Updates the corresponding media track params like fragment time, fragment duration, fragment.descriptor number
 * fragment.descriptor time..etc, and also updates the corresponding urls.
 */
AAMPStatusType StreamAbstractionAAMP_MPD::UpdateMediaTrackInfo(AampMediaType type)
{
	class MediaStreamContext *pMediaStreamContext = mMediaStreamContext[type].get();

	IPeriod *period = mCurrentPeriod;

	if ((!pMediaStreamContext) || (!pMediaStreamContext->enabled))
	{
		AAMPLOG_WARN("pMediaStreamContext  is null");  //CID:82464,84186 - Null Returns
		return eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
	}
	AAMPLOG_INFO("Enter : Type[%d] timeLineIndex %d fragmentRepeatCount %d fragmentTime %f segNumber %" PRIu64 " Ftime:%f" ,pMediaStreamContext->type,
				pMediaStreamContext->timeLineIndex, pMediaStreamContext->fragmentRepeatCount, pMediaStreamContext->fragmentTime, pMediaStreamContext->fragmentDescriptor.Number, pMediaStreamContext->fragmentDescriptor.Time);

	pMediaStreamContext->adaptationSet = period->GetAdaptationSets().at(pMediaStreamContext->adaptationSetIdx);
	pMediaStreamContext->adaptationSetId = pMediaStreamContext->adaptationSet->GetId();

	if (pMediaStreamContext->representationIndex < pMediaStreamContext->adaptationSet->GetRepresentation().size())
	{
		pMediaStreamContext->representation = pMediaStreamContext->adaptationSet->GetRepresentation().at(pMediaStreamContext->representationIndex);
	}
	else
	{

		AAMPLOG_WARN("[WARN] representationIndex[%d] is out of range (size[%zu]), sending error event", pMediaStreamContext->representationIndex, pMediaStreamContext->adaptationSet->GetRepresentation().size());
		return ReportManifestContentError();
	}

	pMediaStreamContext->fragmentDescriptor.ClearMatchingBaseUrl();
	pMediaStreamContext->fragmentDescriptor.AppendMatchingBaseUrl( &mpd->GetBaseUrls() );
	pMediaStreamContext->fragmentDescriptor.AppendMatchingBaseUrl( &period->GetBaseURLs() );
	pMediaStreamContext->fragmentDescriptor.AppendMatchingBaseUrl( &pMediaStreamContext->adaptationSet->GetBaseURLs() );
	pMediaStreamContext->fragmentDescriptor.AppendMatchingBaseUrl( &pMediaStreamContext->representation->GetBaseURLs() );
	pMediaStreamContext->fragmentIndex = 0;
	pMediaStreamContext->fragmentRepeatCount = 0;
	pMediaStreamContext->fragmentOffset = 0;
	pMediaStreamContext->periodStartOffset = pMediaStreamContext->fragmentTime;
	if (0 == pMediaStreamContext->fragmentDescriptor.Bandwidth || !aamp->IsFogTSBSupported())
	{
		pMediaStreamContext->fragmentDescriptor.Bandwidth = pMediaStreamContext->representation->GetBandwidth();
	}
	pMediaStreamContext->fragmentDescriptor.RepresentationID.assign(pMediaStreamContext->representation->GetId());
	pMediaStreamContext->fragmentDescriptor.Time = 0;
	pMediaStreamContext->eos = false;
	pMediaStreamContext->mReachedFirstFragOnRewind = false;
	/* Resetting the timeline Index values, otherwise it will reach the max timelines.size, so undetermined issue might cause*/
	pMediaStreamContext->timeLineIndex = 0;

	pMediaStreamContext->fragmentTime = mPeriodStartTime;
	AAMPLOG_INFO("StreamAbstractionAAMP_MPD: Track %d changed, updating fragmentTime to %lf fragmentDescriptor.Number %" PRIu64,AampMediaType(type), pMediaStreamContext->fragmentTime, pMediaStreamContext->fragmentDescriptor.Number);


	SegmentTemplates segmentTemplates(pMediaStreamContext->representation->GetSegmentTemplate(),pMediaStreamContext->adaptationSet->GetSegmentTemplate());
	if( segmentTemplates.HasSegmentTemplate())
	{
		const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
		long int startNumber = segmentTemplates.GetStartNumber();
		double fragmentDuration = 0;
		bool timelineAvailable = true;
		pMediaStreamContext->fragmentDescriptor.TimeScale = segmentTemplates.GetTimescale();
		if(NULL == segmentTimeline)
		{
			uint32_t timeScale = segmentTemplates.GetTimescale();
			uint32_t duration = segmentTemplates.GetDuration();
			fragmentDuration =  ComputeFragmentDuration(duration,timeScale);
			timelineAvailable = false;
			if( timeScale )
			{
				pMediaStreamContext->scaledPTO = (double)segmentTemplates.GetPresentationTimeOffset() / (double)timeScale;
			}
			if(!aamp->IsLive())
			{
				if(segmentTemplates.GetPresentationTimeOffset())
				{
					uint64_t ptoFragmentNumber = 0;
					ptoFragmentNumber = (pMediaStreamContext->scaledPTO / fragmentDuration) + 1;
					AAMPLOG_DEBUG("StreamAbstractionAAMP_MPD: Track %d startnumber:%ld PTO specific fragment Number : %" PRIu64 ,AampMediaType(type),startNumber, ptoFragmentNumber);
					if(ptoFragmentNumber > startNumber)
					{
						startNumber = ptoFragmentNumber;
					}
				}
			}
		}
		pMediaStreamContext->fragmentDescriptor.Number = startNumber;
		if (mMPDParseHelper->GetLiveTimeFragmentSync() && !timelineAvailable)
		{
			pMediaStreamContext->fragmentDescriptor.Number += (long)((mMPDParseHelper->GetPeriodStartTime(0,mLastPlaylistDownloadTimeMs) - mAvailabilityStartTime) / fragmentDuration);
		}
		AAMPLOG_INFO("Exit : Type[%d] timeLineIndex %d fragmentRepeatCount %d fragmentTime %f segNumber %" PRIu64 " Ftime:%f" ,pMediaStreamContext->type,
				pMediaStreamContext->timeLineIndex, pMediaStreamContext->fragmentRepeatCount, pMediaStreamContext->fragmentTime, pMediaStreamContext->fragmentDescriptor.Number, pMediaStreamContext->fragmentDescriptor.Time);
		/*As the Init fragments download get happened only when the profile changed is true */
		pMediaStreamContext->profileChanged = true;
		return eAAMPSTATUS_OK;
	}
	else
	{
		AAMPLOG_TRACE("StreamAbstractionAAMP_MPD:: Segment template not available");
		return eAAMPSTATUS_MANIFEST_INVALID_TYPE;
	}

}
/**
 * @brief If Multiperiods exists then, this UpdateSeekPeriodOffset(), returns appropriate seek offset for skipping.
 * If mCurrentPeriodIdx moves ahead than the offsetFromStart index, then no fragments need to be skipped so the
 * offsetFromStart is updated as 0, otherwise the appropriate offsetFromStart returned for skipping in case if both exists
 * in same period.
 * @param[out] offsetFromStart offset in seconds to skip from beginning of the manifest
 */
void StreamAbstractionAAMP_MPD::UpdateSeekPeriodOffset( double &offsetFromStart )
{
	int currentSeekPeriodIdx = 0;
	std::string tempString;
	if (mpd == NULL || mMPDParseHelper == NULL)
	{
		AAMPLOG_WARN("Manifest is null mpd[%p] mMPDParseHelper[%p]", (void*)mpd, static_cast<AampMPDParseHelper*>(mMPDParseHelper.get()));
		return;
	}
	uint64_t nextPeriodStart = 0;
	double prevPeriodEndMs = 0; // used to find gaps between periods
	int numPeriods = (int)mMPDParseHelper->GetNumberOfPeriods();
	bool seekPeriods = true;

	for (unsigned iPeriod = 0; iPeriod < numPeriods; iPeriod++)
	{
		IPeriod *period = mpd->GetPeriods().at(iPeriod);
		if(IsEmptyPeriod(iPeriod))
		{
			// Empty Period . Ignore processing, continue to next.
			continue;
		}
		std::string tempString = period->GetDuration();
		double  periodStartMs = 0;
		double periodDurationMs = 0;
		periodDurationMs =mMPDParseHelper->aamp_GetPeriodDuration(iPeriod, mLastPlaylistDownloadTimeMs);

		if(offsetFromStart >= 0 && seekPeriods)
		{
			tempString = period->GetStart();
			if(!tempString.empty() && !aamp->IsUninterruptedTSB())
			{
				periodStartMs = ParseISO8601Duration( tempString.c_str() );
			}
			else if (periodDurationMs)
			{
				periodStartMs = nextPeriodStart;
			}

			if(aamp->IsLiveStream() && !aamp->IsUninterruptedTSB() && iPeriod == 0)
			{
				// Adjust start time wrt presentation time offset.
				if(!aamp->IsLive())
				{
					periodStartMs += aamp->culledSeconds;
				}
				else
				{
					periodStartMs += (mMPDParseHelper->aamp_GetPeriodStartTimeDeltaRelativeToPTSOffset(period) * 1000);
				}
			}

			double periodStartSeconds = (double)periodStartMs/1000.0;
			double periodDurationSeconds = (double)periodDurationMs / 1000.0;
			if (periodDurationMs != 0)
			{
				double periodEnd = periodStartMs + periodDurationMs;
				nextPeriodStart += periodDurationMs; // set the value here, nextPeriodStart is used below to identify "Multi period assets with no period duration" if it is set to ZERO.

				// check for gaps between periods
				if(prevPeriodEndMs > 0)
				{
					double periodGap = (periodStartMs - prevPeriodEndMs)/ 1000; // current period start - prev period end will give us GAP between period
					if(std::abs(periodGap) > 0 ) // ohh we have GAP between last and current period
					{
						offsetFromStart -= periodGap; // adjust offset to accommodate gap
						if(offsetFromStart < 0 ) // this means offset is between gap, set to start of currentPeriod
						{
							offsetFromStart = 0;
						}
						AAMPLOG_WARN("GAP between period found :GAP:%f currentSeekPeriodIdx %d currentPeriodStart %f offsetFromStart %f",
								periodGap, currentSeekPeriodIdx, periodStartSeconds, offsetFromStart);
					}
				}
				prevPeriodEndMs = periodEnd; // store for future use
				currentSeekPeriodIdx = iPeriod;
				if (periodDurationSeconds <= offsetFromStart && iPeriod < (numPeriods - 1))
				{
					offsetFromStart -= periodDurationSeconds;
					AAMPLOG_WARN("Skipping period %d seekPosition %f periodEnd %f offsetFromStart %f", iPeriod, seekPosition, periodEnd, offsetFromStart);
					continue;
				}
				else
				{
					seekPeriods = false;
				}
			}
			else if(periodStartSeconds <= offsetFromStart)
			{
				currentSeekPeriodIdx = iPeriod;
			}
		}
	}
	if( offsetFromStart < 0 )
	{
		offsetFromStart = 0;
	}
	if( currentSeekPeriodIdx < mCurrentPeriodIdx )
	{
		//No need to do any skip, just updating the period details alone, and make the offsetFromStart(seekposition) to 0
		AAMPLOG_INFO("Skip not required, as mCurrentPeriodIdx[%u] moved ahead of currentSeekPeriodIdx[%u]", mCurrentPeriodIdx, currentSeekPeriodIdx);
		offsetFromStart = 0;
	}
}

/**
 * @brief  For computing the current fragment duration.
 * @param  MediaStreamContext
 * @return current duration value
 */
uint32_t StreamAbstractionAAMP_MPD::GetCurrentFragmentDuration( MediaStreamContext *pMediaStreamContext )
{
	uint32_t duration = 0;
	if (!pMediaStreamContext)
	{
		AAMPLOG_WARN("pMediaStreamContext is null");
		return duration;
	}
	SegmentTemplates segmentTemplates(pMediaStreamContext->representation->GetSegmentTemplate(),
			pMediaStreamContext->adaptationSet->GetSegmentTemplate() );
	if (segmentTemplates.HasSegmentTemplate())
	{
		AAMPLOG_INFO("Enter : Type[%d] timeLineIndex %d fragmentRepeatCount %d fragmentTime %f segNumber %" PRIu64 " Ftime:%f" ,pMediaStreamContext->type,
				pMediaStreamContext->timeLineIndex, pMediaStreamContext->fragmentRepeatCount, pMediaStreamContext->fragmentTime, pMediaStreamContext->fragmentDescriptor.Number,pMediaStreamContext->fragmentDescriptor.Time);

		const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();

		if (NULL != segmentTimeline)
		{
			std::vector<ITimeline *>&timelines = segmentTimeline->GetTimelines();
			if (pMediaStreamContext->timeLineIndex >= timelines.size() || pMediaStreamContext->timeLineIndex < 0)
			{
				AAMPLOG_INFO("Type[%d] EOS. timeLineIndex[%d] size [%zu]",pMediaStreamContext->type, pMediaStreamContext->timeLineIndex, timelines.size());
				pMediaStreamContext->eos = true;
				return 0;
			}
			else
			{
				ITimeline *timeline = timelines.at(pMediaStreamContext->timeLineIndex);
				duration = timeline->GetDuration();
			}
		}
		else
		{
			AAMPLOG_TRACE("StreamAbstractionAAMP_MPD:: Segment template not available");
		}
	}
	return duration;
}

/**
 * @brief Switch to the corresponding audio track, Load new audio, flush the old audio fragments,
 * select the new audio track, set the new audio info, update the new audio track, then skip to the appropriate
 * path to download.
 */
void StreamAbstractionAAMP_MPD::SwitchAudioTrack()
{
	std::vector<AudioTrackInfo> aTracks;
	std::string aTrackIdx;
	int audioRepresentationIndex = -1;
	int audioAdaptationSetIndex = -1;
	IPeriod *period = mCurrentPeriod;
	int  selAdaptationSetIndex = -1;
	int selRepresentationIndex = -1;
	AAMPStatusType ret = eAAMPSTATUS_OK;
	uint64_t oldMediaSequenceNumber = 0;
	uint32_t fragmentDuration = 0;
	double   oldPlaylistPosition,diffInFetchedDuration,diffInInjectedDuration;
	int diffFragmentsDownloaded = 0;
	double offsetFromStart;

	class MediaStreamContext *pMediaStreamContext = mMediaStreamContext[eMEDIATYPE_AUDIO].get();
	if (!pMediaStreamContext)
	{
		AAMPLOG_WARN("pMediaStreamContext is null");
		return;
	}
	if (!pMediaStreamContext->enabled)
	{
		AAMPLOG_WARN("pMediaStreamContext is not enabled");
		pMediaStreamContext->NotifyCachedAudioFragmentAvailable();
		return;
	}
	/* Flush Audio Fragments from worker and cache*/
	aamp->GetAampTrackWorkerManager()->ResetWorker(eMEDIATYPE_AUDIO);
	pMediaStreamContext->LoadNewAudio(true);
	pMediaStreamContext->FlushFragments();
	auto timeBasedBuffer = pMediaStreamContext->GetTimeBasedBufferManager();
	if(timeBasedBuffer)
	{
		timeBasedBuffer->ClearBuffer();
	}
	if( pMediaStreamContext->freshManifest )
	{
		/*In Live scenario, the manifest refresh got happened frequently,so in the UpdateTrackinfo(), all the params
		* get reset lets say.., pMediaStreamContext->fragmentDescriptor.Number, fragmentTime.., so during that case, we are getting
		* totalfetchDuration, totalInjectedDuration as negative values once we subtract the OldPlaylistpositions with the Newplaylistpositions, for avoiding
		* this in the case if the manifest got updated, we have called the PushNextFragment(), for the proper update of the params like
		* pMediaStreamContext->fragmentTime, pMediaStreamContext->fragmentDescriptor.Number and pMediaStreamContext->fragmentDescriptor.Time
		*/
		AAMPLOG_INFO("Manifest got updated[%u]",pMediaStreamContext->freshManifest);
		PushNextFragment(pMediaStreamContext, getCurlInstanceByMediaType(static_cast<AampMediaType>(eMEDIATYPE_AUDIO)),true);
	}
	/* Switching to selected Audio Track */
	SelectAudioTrack(aTracks,aTrackIdx,audioAdaptationSetIndex,audioRepresentationIndex);

	selAdaptationSetIndex = audioAdaptationSetIndex;
	selRepresentationIndex = audioRepresentationIndex;
	aTrackIdx = std::to_string(selAdaptationSetIndex) + "-" + std::to_string(selRepresentationIndex);
	if (selAdaptationSetIndex >= 0)
	{
		pMediaStreamContext->adaptationSetIdx = selAdaptationSetIndex;
	}
	else
	{
		AAMPLOG_WARN("StreamAbstractionAAMP_MPD: No valid adaptation set found for Media[%s]",
				GetMediaTypeName(AampMediaType(eMEDIATYPE_AUDIO)));
	}
	if (selRepresentationIndex >= 0)
	{
		pMediaStreamContext->representationIndex = selRepresentationIndex;
	}
	else
	{
		AAMPLOG_WARN("StreamAbstractionAAMP_MPD: No valid RepresentationIndex found for Media[%s]",
				GetMediaTypeName(AampMediaType(eMEDIATYPE_AUDIO)));
	}
	// Skip processing content protection for multi video, since the right adaptation will be selected only after ABR
	// This might cause an unwanted content prot to be queued and delay playback start
	if ( !mMultiVideoAdaptationPresent)
	{
		AAMPLOG_MIL("Queueing content protection from StreamSelection for type:%d", eMEDIATYPE_AUDIO);
		QueueContentProtection(period, selAdaptationSetIndex, (AampMediaType)eMEDIATYPE_AUDIO);
	}
	AAMPLOG_MIL("StreamAbstractionAAMP_MPD: Media[%s] Adaptation set[%d] RepIdx[%d] TrackCnt[%zu]",
			GetMediaTypeName(AampMediaType(eMEDIATYPE_AUDIO)),selAdaptationSetIndex,selRepresentationIndex,mActiveTracks.Load().Size() + 1 );

	AAMPLOG_INFO("StreamAbstractionAAMP_MPD: Media[%s] %s",
			GetMediaTypeName(AampMediaType(eMEDIATYPE_AUDIO)), pMediaStreamContext->enabled?"enabled":"disabled");

	// Set audio/text track related structures
	SetAudioTrackInfo(mAudioTracks, aTrackIdx);
	/**< log selected track information to support triage **/
	printSelectedTrack(aTrackIdx, eMEDIATYPE_AUDIO);
	std::vector<BitsPerSecond> bitratelist;

	for (auto &audioTrack : mAudioTracks)
	{
		if (audioTrack.index == aTrackIdx)
		{
			pMediaStreamContext->SetCurrentBandWidth((int)audioTrack.bandwidth);
		}
	}
	/* Caching the oldPlaylistPosition and oldMediaSequenceNumber */
	oldPlaylistPosition = pMediaStreamContext->fragmentTime;
	oldMediaSequenceNumber = pMediaStreamContext->fragmentDescriptor.Number;

	if(!aamp->IsLocalAAMPTsb())
	{
		AAMPLOG_INFO("IsLocalAAMPTsb is false, calculating the offsetFromStart with GetPositionSeconds : %lf and culledSeconds : %lf", aamp->GetPositionSeconds(), aamp->culledSeconds);
		offsetFromStart = aamp->GetPositionSeconds() - aamp->culledSeconds;
	}
	else
	{
		AAMPLOG_INFO("IsLocalAAMPTsb is true, calculating the offsetFromStart with GetPositionSeconds : %lf and mCulledSeconds : %lf", aamp->GetPositionSeconds(), mCulledSeconds);
		offsetFromStart = aamp->GetPositionSeconds() - mCulledSeconds;
	}

	/* Getting Gstreamer Play position */
	AAMPLOG_INFO( "Playlist pos offsetFromStart[%lf] culledSeconds[%lf]",offsetFromStart,aamp->culledSeconds );

	UpdateSeekPeriodOffset(offsetFromStart);
	AAMPLOG_INFO( "Updated pos offsetFromStart[%lf] culledSeconds[%lf]",offsetFromStart,aamp->culledSeconds );

	/*Updating audio Tracks info*/
	ret = UpdateMediaTrackInfo(eMEDIATYPE_AUDIO);
	if (ret != eAAMPSTATUS_OK)
	{
		pMediaStreamContext->NotifyCachedAudioFragmentAvailable();
		return;
	}
	/* Skipping the old fragments and moving to the corresponding Audio playlist position
	* for fetching and injecting during seamless audio switch.
	* Skipping the audio fragments to reach the current position for fetching
	* */
	SkipFragments(pMediaStreamContext, offsetFromStart, true);
	/* Getting current fragment duration, for calculating the injected duration timestamp, because the current injected time
	 * calculation requires the start time of the fragment which is downloaded, so subtracting the fragment duration for identification
	 * the starttime of the downloaded fragment.
	 */
	fragmentDuration = GetCurrentFragmentDuration( pMediaStreamContext );

	/* In the case, If the Skiptime is 0, In the Skipfragment the lastsegment related params were not updated.,
	* due to the cond (pMediaStreamContext->fragmentDescriptor.Time<pMediaStreamContext->lastSegmentTime),in the PushNextFragment()
	* loops untill the Fdt time reaches the last segment time and the wrong Audio fragment gets Pushed, so reseting all the
	* lastsegment related params here...
	*/
	pMediaStreamContext->lastSegmentTime = pMediaStreamContext->fragmentDescriptor.Time - fragmentDuration;
	pMediaStreamContext->lastSegmentDuration = pMediaStreamContext->fragmentDescriptor.Time;
	pMediaStreamContext->lastSegmentNumber = pMediaStreamContext->fragmentDescriptor.Number - 1;

	/*Calculating the difference in Fetched duration, injected duration and diff in Media Sequence number */

	//Finding the fragment duration in seconds, for calculating the diff in injected duration.
	double fragmentDurationSec = 0.0;
	if (pMediaStreamContext->fragmentDescriptor.TimeScale == 0)
	{
		AAMPLOG_WARN("TimeScale is 0 while calculating fragmentDurationSec, treating fragmentDurationSec as 0");
	}
	else
	{
		fragmentDurationSec = static_cast<double>(fragmentDuration) / pMediaStreamContext->fragmentDescriptor.TimeScale;
	}
	diffInFetchedDuration = oldPlaylistPosition - pMediaStreamContext->fragmentTime;
	diffInInjectedDuration = ( pMediaStreamContext->GetLastInjectedPosition() - pMediaStreamContext->fragmentTime );
	// Add fragment duration offset to reduce from injected position for next fragment calculation
	diffInInjectedDuration += fragmentDurationSec;

	diffFragmentsDownloaded = static_cast<int>(static_cast<int64_t>(oldMediaSequenceNumber) - static_cast<int64_t>(pMediaStreamContext->fragmentDescriptor.Number));

	AAMPLOG_INFO("Calculated oldPlaylistPosition[%lf] newPlaylistPosition[%lf] diffInFetchedDuration[%lf] LastInjectedDuration[%lf] Duration[%u], diffInInjectedDuration[%lf] oldMediaSequenceNumber[%" PRIu64 "] newMediaSequenceNumber[%" PRIu64 "] diffFragmentsDownloaded[%d],fragmentDurationSec[%lf]",
			oldPlaylistPosition,pMediaStreamContext->fragmentTime,diffInFetchedDuration, pMediaStreamContext->GetLastInjectedPosition(),
			fragmentDuration, diffInInjectedDuration,oldMediaSequenceNumber, pMediaStreamContext->fragmentDescriptor.Number,diffFragmentsDownloaded, fragmentDurationSec);

	pMediaStreamContext->resetAbort(false);
	pMediaStreamContext->OffsetTrackParams(diffInFetchedDuration, diffInInjectedDuration, diffFragmentsDownloaded);
	/*Fetch and injecting initialization params*/
	FetchAndInjectInitialization(eMEDIATYPE_AUDIO, false);
}

/**
 * @brief Does stream selection
 */
void StreamAbstractionAAMP_MPD::StreamSelection( bool newTune, bool forceSpeedsChangedEvent)
{
	std::vector<AudioTrackInfo> aTracks;
	std::vector<TextTrackInfo> tTracks;
	std::string aTrackIdx;
	std::string tTrackIdx;
	mActiveTracks.Clear();
	mVODSynthesisIframeActive = false; // re-evaluated each StreamSelection call
	IPeriod *period = mCurrentPeriod;
	int audioRepresentationIndex = -1;
	int audioAdaptationSetIndex = -1;

	if(!period)
	{
		AAMPLOG_WARN("period is null");  //CID:84742 - Null Returns
		return;
	}
	AAMPLOG_INFO("Selected Period index %d, id %s", mCurrentPeriodIdx, period->GetId().c_str());
	for( int i = 0; i < mMaxTracks; i++ )
	{
		if( mMediaStreamContext[i] )
		{
			mMediaStreamContext[i]->enabled = false;
			// Intentional: this call re-picks adaptationSetIdx/representationIndex (new period, or reorder
			// detected in IndexSelectedPeriod), so the new index is authoritative. Keeping the old ID would
			// make ResolveAdaptationSetForTrack override it with a stale ID, mismatching representationIndex.
			// Same-period live refresh (no StreamSelection) keeps the ID, so relocation by ID still applies there.
			mMediaStreamContext[i]->adaptationSetIdValid = false;
		}
	}

	mMultiVideoAdaptationPresent = false;

	if (mPlayRate == AAMP_NORMAL_PLAY_RATE)
	{
		SelectAudioTrack(aTracks,aTrackIdx,audioAdaptationSetIndex,audioRepresentationIndex);
	}

	for (int i = 0; i < mMaxTracks; i++)
	{
		class MediaStreamContext *pMediaStreamContext = mMediaStreamContext[i].get();
		if (!pMediaStreamContext)
		{
			continue;
		}
		size_t numAdaptationSets = period->GetAdaptationSets().size();
		int  selAdaptationSetIndex = -1;
		int selRepresentationIndex = -1;
		bool isIframeAdaptationAvailable = false;
		bool encryptedIframeTrackPresent = false;
		int videoRepresentationIdx;   //CID:118900 - selRepBandwidth variable locally declared but not reflected

		if (eMEDIATYPE_SUBTITLE == i)
		{
			if (!ISCONFIGSET(eAAMPConfig_DisableTTML))
			{
				SelectSubtitleTrack(newTune,tTracks,tTrackIdx);
			}
			else
			{
				aamp->mIsInbandCC = true;
				AAMPLOG_WARN("TTML is disabled, so not selecting any subtitle track");
			}
			if(mMediaStreamContext[eMEDIATYPE_SUBTITLE]->enabled)
			{
				mActiveTracks.Add(eMEDIATYPE_SUBTITLE);
			}
		}
		if(eMEDIATYPE_SUBTITLE !=i)
		{
			for (unsigned iAdaptationSet = 0; iAdaptationSet < numAdaptationSets; iAdaptationSet++)
			{
				IAdaptationSet *adaptationSet = period->GetAdaptationSets().at(iAdaptationSet);
				AAMPLOG_DEBUG("StreamAbstractionAAMP_MPD: Content type [%s] AdapSet [%d] ",
						adaptationSet->GetContentType().c_str(), iAdaptationSet);
				if (mMPDParseHelper->IsContentType(adaptationSet, (AampMediaType)i ))
				{
					ParseTrackInformation(adaptationSet, iAdaptationSet, (AampMediaType)i,  aTracks, tTracks);
									//if isFrstAvailableTxtTrackSelected is true, we should look for the best option (aamp->mSubLanguage) among all the tracks
					if (AAMP_NORMAL_PLAY_RATE == mPlayRate)
					{
						if (eMEDIATYPE_AUDIO == i)
						{
							selAdaptationSetIndex = audioAdaptationSetIndex;
							selRepresentationIndex = audioRepresentationIndex;
							aTrackIdx = std::to_string(selAdaptationSetIndex) + "-" + std::to_string(selRepresentationIndex);
						}
						else if (eMEDIATYPE_VIDEO == i && !ISCONFIGSET(eAAMPConfig_AudioOnlyPlayback))
						{
							// Parse all the video adaptation sets except the iframe tracks
							// If the content contains multiple video adaptation, we should employ ABR to select the adaptation set
							if (!IsIframeTrack(adaptationSet))
							{
								// Got Video , confirmed its not iframe adaptation
								videoRepresentationIdx = GetDesiredVideoCodecIndex(adaptationSet);
								if (videoRepresentationIdx != -1)
								{
									if (selAdaptationSetIndex == -1)
									{
										selAdaptationSetIndex = iAdaptationSet;
										if(!newTune)
										{
											if((GetProfileCount() == adaptationSet->GetRepresentation().size()) &&
												(AdState::IN_ADBREAK_AD_PLAYING != mCdaiObject->mAdState))
											{
												selRepresentationIndex = pMediaStreamContext->representationIndex;
											}
											else
											{
												selRepresentationIndex = -1; // this will be set based on profile selection
											}
										}
									}
									else
									{
										// Multiple video adaptation identified
										mMultiVideoAdaptationPresent = true;
										if (isIframeAdaptationAvailable)
										{
											// We have confirmed that iframe track and multiple video adaptation are present
											// Already video adaptation index is set. Break from the loop
											break;
										}
									}
								}
							}
							else
							{
								isIframeAdaptationAvailable = true;
							}
						}
					}
					else if ((!ISCONFIGSET(eAAMPConfig_AudioOnlyPlayback)) && (eMEDIATYPE_VIDEO == i))
					{
						//iframe track
						if ( IsIframeTrack(adaptationSet) )
						{
							AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Got TrickMode track");
							pMediaStreamContext->enabled = true;
							pMediaStreamContext->profileChanged = true;
							pMediaStreamContext->adaptationSetIdx = iAdaptationSet;
							mActiveTracks.Store({eMEDIATYPE_VIDEO});
							isIframeAdaptationAvailable = true;
							if(!mMPDParseHelper->GetContentProtection(adaptationSet).empty())
							{
								encryptedIframeTrackPresent = true;
								AAMPLOG_WARN("PrivateStreamAbstractionMPD: Detected encrypted iframe track");
							}
							break;
						}
						else if (aamp->IsVODIframeSynthesisEnabled())
						{
							/* VOD synthesis mode: record the first usable non-iframe video adaptation.
							   A real iframe track discovered later in the loop will still take
							   precedence via the break above. */
							int reprIdx = GetDesiredVideoCodecIndex(adaptationSet);
							if (reprIdx != -1 && selAdaptationSetIndex < 0)
							{
								selAdaptationSetIndex = iAdaptationSet;
								AAMPLOG_INFO("StreamAbstractionAAMP_MPD: VOD iframe synthesis - video"
										 " adaptation [%d] recorded as trickplay source", iAdaptationSet);
							}
						}
					}
				}
			}// next iAdaptationSet
			
			if ((AAMP_NORMAL_PLAY_RATE == mPlayRate) && (pMediaStreamContext->enabled == false) && (selAdaptationSetIndex >= 0))
			{
				pMediaStreamContext->enabled = true;
				pMediaStreamContext->adaptationSetIdx = selAdaptationSetIndex;
				pMediaStreamContext->representationIndex = selRepresentationIndex;
				pMediaStreamContext->profileChanged = true;

				AAMPLOG_MIL("StreamAbstractionAAMP_MPD: Media[%s] Adaptation set[%d] RepIdx[%d] TrackCnt[%zu]",
					GetMediaTypeName(AampMediaType(i)),selAdaptationSetIndex,selRepresentationIndex,mActiveTracks.Load().Size() + 1 );

				// Skip processing content protection for multi video, since the right adaptation will be selected only after ABR
				// This might cause an unwanted content prot to be queued and delay playback start
				if (eMEDIATYPE_VIDEO != i || !mMultiVideoAdaptationPresent)
				{
					AAMPLOG_MIL("Queueing content protection from StreamSelection for type:%d", i);
					QueueContentProtection(period, selAdaptationSetIndex, (AampMediaType)i);
				}

				mActiveTracks.Add(static_cast<AampMediaType>(i));
			}
			else if (trickplayMode && aamp->IsVODIframeSynthesisEnabled()
					 && !pMediaStreamContext->enabled
					 && (selAdaptationSetIndex >= 0)
					 && (i == eMEDIATYPE_VIDEO))
			{
				/* VOD iframe synthesis: enable the video track for trickplay, mirroring
				   the iframe-track path but using the regular video adaptation.
				   Audio is intentionally excluded (only video is active). */
				pMediaStreamContext->enabled = true;
				pMediaStreamContext->adaptationSetIdx = selAdaptationSetIndex;
				pMediaStreamContext->representationIndex = -1; // ABR will select profile
				pMediaStreamContext->profileChanged = true;
				mActiveTracks.Store({eMEDIATYPE_VIDEO}); // video-only track during trickplay synthesis
				mVODSynthesisIframeActive = true;
				/* Queue content protection for the selected regular adaptation so that
				   the DRM license/protection event is raised for encrypted VOD assets
				   using synthesis trickplay (mirrors the encrypted-iframe path below). */
				QueueContentProtection(period, selAdaptationSetIndex, (AampMediaType)i);
				AAMPLOG_INFO("StreamAbstractionAAMP_MPD: VOD iframe synthesis - video-only"
						 " trickplay track enabled (adaptation [%d])", selAdaptationSetIndex);
			}
			else if (encryptedIframeTrackPresent) //Process content protection for encrypted Iframe
			{
				QueueContentProtection(period, pMediaStreamContext->adaptationSetIdx, (AampMediaType)i);
			}

			if((selAdaptationSetIndex < 0) && (mPlayRate == AAMP_NORMAL_PLAY_RATE))
			{
				AAMPLOG_WARN("StreamAbstractionAAMP_MPD: No valid adaptation set found for Media[%s]",
					GetMediaTypeName(AampMediaType(i)));
			}

			AAMPLOG_MIL("StreamAbstractionAAMP_MPD: Media[%s] %s",
				GetMediaTypeName(AampMediaType(i)), pMediaStreamContext->enabled?"enabled":"disabled");

			if (i == eMEDIATYPE_VIDEO)
			{
				UpdateTrickplaySupport(period, !newTune || forceSpeedsChangedEvent);
			}
		}

	} // next track
	if (aamp->mDRMLicenseManager)
	{
		AampDRMLicenseManager *licenseManager = aamp->mDRMLicenseManager;
		if (mMultiVideoAdaptationPresent)
		{
			// We have multiple video adaptations in the same period and
			// if one of them fails in license acquisition, we can skip error event
			licenseManager->SetSendErrorOnFailure(false);
		}
		else
		{
			licenseManager->SetSendErrorOnFailure(true);
		}
	}

	// mMediaStreamContext[eMEDIATYPE_AUDIO] is dereferenced inside this block.
	// At trick-play rate (mMaxTracks==1) the audio context is null, but the
	// condition here is logically unreachable in that case: only video is made
	// active at trick-play, and only when an iframe track is found, which also sets
	// mMediaStreamContext[eMEDIATYPE_VIDEO]->enabled=true, making !enabled false.
	// At normal play rate all contexts are allocated, so the dereference is safe.
	if(1 == mActiveTracks.Load().Size() && mMediaStreamContext[eMEDIATYPE_VIDEO] && !mMediaStreamContext[eMEDIATYPE_VIDEO]->enabled)
	{ // what about audio+subtitles?
		if(newTune)
		{
			AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Audio only period");
			// set audio only playback flag to true
			aamp->mAudioOnlyPb = true;
		}
		if(mMediaStreamContext[eMEDIATYPE_AUDIO])
		{
			mMediaStreamContext[eMEDIATYPE_VIDEO]->enabled = mMediaStreamContext[eMEDIATYPE_AUDIO]->enabled;
			mMediaStreamContext[eMEDIATYPE_VIDEO]->adaptationSetIdx = mMediaStreamContext[eMEDIATYPE_AUDIO]->adaptationSetIdx;
			mMediaStreamContext[eMEDIATYPE_VIDEO]->representationIndex = mMediaStreamContext[eMEDIATYPE_AUDIO]->representationIndex;
			mMediaStreamContext[eMEDIATYPE_VIDEO]->mediaType = eMEDIATYPE_VIDEO;
			mMediaStreamContext[eMEDIATYPE_VIDEO]->type = eTRACK_VIDEO;
			mMediaStreamContext[eMEDIATYPE_VIDEO]->profileChanged = true;
			mMediaStreamContext[eMEDIATYPE_AUDIO]->enabled = false;
			// The audio now lives in the video slot
			mActiveTracks.Store(mActiveTracks.Load().Without(eMEDIATYPE_AUDIO).With(eMEDIATYPE_VIDEO));
		}
	}
	// Set audio/text track related structures
	SetAudioTrackInfo(aTracks, aTrackIdx);

	/**< log selected track information to support triage **/
	printSelectedTrack(aTrackIdx, eMEDIATYPE_AUDIO);

	SetTextTrackInfo(tTracks, tTrackIdx);
	printSelectedTrack(tTrackIdx, eMEDIATYPE_SUBTITLE);
	std::vector<BitsPerSecond> bitratelist;
	for (auto &audioTrack : aTracks)
	{
		if(audioTrack.index == aTrackIdx)
		{
			// mMediaStreamContext[eMEDIATYPE_AUDIO] is null at trick-play rate, but
			// aTracks is always empty there (SelectAudioTrack is only called at
			// normal play rate), so this loop body is never entered at trick-play rate.
			mMediaStreamContext[eMEDIATYPE_AUDIO]->SetCurrentBandWidth(audioTrack.bandwidth);
		}
		bitratelist.push_back(audioTrack.bandwidth);
	}
	aamp->mCMCDCollector->SetBitrates(eMEDIATYPE_AUDIO, std::move(bitratelist));
}

bool StreamAbstractionAAMP_MPD::HasVideoAdaptationSet(IPeriod *period) const
{
	bool found = false;
	if (period && !ISCONFIGSET(eAAMPConfig_AudioOnlyPlayback))
	{
		for (IAdaptationSet *adaptationSet : period->GetAdaptationSets())
		{
			if (mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_VIDEO) &&
				!IsIframeTrack(adaptationSet) &&
				(GetDesiredVideoCodecIndex(adaptationSet) != -1))
			{
				found = true;
				break;
			}
		}
	}
	return found;
}

bool StreamAbstractionAAMP_MPD::HasIframeAdaptationSet(IPeriod *period) const
{
	bool found = false;
	if (period && !ISCONFIGSET(eAAMPConfig_AudioOnlyPlayback))
	{
		for (IAdaptationSet *adaptationSet : period->GetAdaptationSets())
		{
			if (mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_VIDEO) && IsIframeTrack(adaptationSet))
			{
				found = true;
				break;
			}
		}
	}
	return found;
}

bool StreamAbstractionAAMP_MPD::IsTrickplaySupported(IPeriod *period) const
{
	bool supported = HasIframeAdaptationSet(period);
	if (!supported)
	{
		// Local TSB extraction and VOD synthesis both derive iframes from the video track.
		// Extraction needs an active local TSB, as in UseIframeTrack(). Keep the IsLocalAAMPTsb()
		// check: a developer config (aamp.cfg) can force extraction on without TSB, and trick play
		// would then be advertised but fail to select a track.
		const bool derivesIframes = (aamp->IsLocalAAMPTsb() && aamp->IsIframeExtractionEnabled()) ||
			aamp->IsVODIframeSynthesisEnabled();
		supported = derivesIframes && HasVideoAdaptationSet(period);
	}
	return supported;
}

void StreamAbstractionAAMP_MPD::UpdateTrickplaySupport(IPeriod *period, bool notifyChange)
{
	const bool trickplaySupported = IsTrickplaySupported(period);
	if (aamp->mIsIframeTrackPresent != trickplaySupported)
	{
		aamp->mIsIframeTrackPresent = trickplaySupported;
		if (notifyChange)
		{
			aamp->SendSupportedSpeedsChangedEvent(aamp->mIsIframeTrackPresent);
		}
	}
}


/**
 * @brief Get profile index for bandwidth notification
 * @retval profile index of the current bandwidth
 */
int StreamAbstractionAAMP_MPD::GetProfileIdxForBandwidthNotification(BitsPerSecond bandwidth)
{
	int profileIndex = 0; // Keep default index as 0

	std::vector<BitsPerSecond>::iterator it = std::find(mBitrateIndexVector.begin(), mBitrateIndexVector.end(), (long)bandwidth);

	if (it != mBitrateIndexVector.end())
	{
		// Get index of _element_ from iterator
		profileIndex = (int)std::distance(mBitrateIndexVector.begin(), it);
	}

	return profileIndex;
}

/**
 * @brief GetCurrentMimeType
 * @param AampMediaType type of media
 * @retval mimeType
 */
std::string StreamAbstractionAAMP_MPD::GetCurrentMimeType(AampMediaType mediaType)
{
	std::string mimeType;
	if( mActiveTracks.Load().Contains(mediaType) )
	{
		auto pMediaStreamContext = mMediaStreamContext[mediaType].get();
		if( pMediaStreamContext )
		{
			// UpdateMPD() holds this lock and we do not want to access representation
			// at the same time as it is being updated by UpdateMPD()
			auto lock = LockAbrMediaStreamContext();
			if( pMediaStreamContext->representation )
			{
				mimeType = pMediaStreamContext->representation->GetMimeType();
			}
			if( mimeType.empty() )
			{
				if( pMediaStreamContext->adaptationSet )
				{
					mimeType = pMediaStreamContext->adaptationSet->GetMimeType();
				}
			}
		}
	}
	if( mimeType.empty() )
	{
		AAMPLOG_WARN( "unknown" );
	}
	else
	{
		AAMPLOG_DEBUG( "%s", mimeType.c_str() );
	}
	return mimeType;
}

/**
 * @brief GetCurrentCodec
 * @param mediaType type of media
 * @retval codec string declared by the current representation, falling back to the adaptation
 *         set when the representation does not declare one. Empty when neither does.
 */
std::string StreamAbstractionAAMP_MPD::GetCurrentCodec(AampMediaType mediaType)
{
	std::string codec;
	if( mActiveTracks.Load().Contains(mediaType) )
	{
		auto pMediaStreamContext = mMediaStreamContext[mediaType].get();
		if( pMediaStreamContext )
		{
			// UpdateMPD() holds this lock and we do not want to access representation
			// at the same time as it is being updated by UpdateMPD()
			auto lock = LockAbrMediaStreamContext();
			if( pMediaStreamContext->representation )
			{
				const auto& repCodecs = pMediaStreamContext->representation->GetCodecs();
				if( !repCodecs.empty() )
				{
					codec = repCodecs[0];
				}
			}
			if( codec.empty() && pMediaStreamContext->adaptationSet )
			{
				const auto& adapCodecs = pMediaStreamContext->adaptationSet->GetCodecs();
				if( !adapCodecs.empty() )
				{
					codec = adapCodecs[0];
				}
			}
		}
	}
	AAMPLOG_DEBUG( "type %d codec '%s'", mediaType, codec.c_str() );
	return codec;
}

/**
 * @brief Is this a Webvm video codec
 *
 * @param codec Name of codec
 * @return true if this a VPx codec, false otherwise
 */
static bool IsWebmVideoCodec(const std::string &codec )
{
	/* For example, "vp09.00.10.08". */
	return codec.rfind("vp", 0) == 0;
}

/**
 * @brief Is this an HEVC video codec (hvc1 or hev1)
 *
 * @param codec Codec string from MPD Representation
 * @return true if codec is HEVC, false otherwise
 */
static bool IsVideoCodecHEVC(const std::string &codec)
{
	return codec.rfind("hvc1.", 0) == 0 || codec.rfind("hev1.", 0) == 0 ||
	       codec == "hvc1" || codec == "hev1";
}

/**
 * @brief Is this an AVC/H.264 video codec (avc1)
 *
 * @param codec Codec string from MPD Representation
 * @return true if codec is AVC, false otherwise
 */
static bool IsVideoCodecAVC(const std::string &codec)
{
	return codec.rfind("avc1.", 0) == 0 || codec == "avc1";
}

/**
 * @brief Send the manifest content error event and return its status.
 */
AAMPStatusType StreamAbstractionAAMP_MPD::ReportManifestContentError()
{
	aamp->SendErrorEvent(AAMP_TUNE_INIT_FAILED_MANIFEST_CONTENT_ERROR);
	return eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
}

/**
 * @brief Resolve the track's AdaptationSet in the given period, tolerant of AdaptationSet reordering
 */
AAMPStatusType StreamAbstractionAAMP_MPD::ResolveAdaptationSetForTrack(MediaStreamContext *pMediaStreamContext, IPeriod *period)
{
	// AdaptationSet order/count can change across manifest refresh. Once an explicit ID has been
	// resolved (adaptationSetIdValid), detect reordering by id: if the retained index no
	// longer points to the previously selected AdaptationSet, locate the matching id and
	// use that index; if the id cannot be found, the selection is no longer valid.
	// On the first resolve the id is not yet established, so trust the index chosen by
	// StreamSelection and skip the reorder/error check. StreamSelection() clears
	// adaptationSetIdValid because it picks a fresh index/representation; do not "preserve" the
	// old id across it (a reused id in a new period would point at the wrong track).
	const auto &curAdaptationSets = period->GetAdaptationSets();
	const size_t numAdaptationSets = curAdaptationSets.size();

	// Does the retained index still point to a valid AdaptationSet?
	const bool indexInRange = pMediaStreamContext->adaptationSetIdx >= 0 &&
		static_cast<size_t>(pMediaStreamContext->adaptationSetIdx) < numAdaptationSets;
	// Has a real AdaptationSet id been established by a previous selection?
	const bool storedIdValid = pMediaStreamContext->adaptationSetIdValid &&
		pMediaStreamContext->adaptationSetId != UINT32_MAX;
	// Only read the id at the retained index when that index is in range; when it is
	// out of range the value is unused because !indexInRange already forces re-resolve.
	uint32_t currentId = pMediaStreamContext->adaptationSetId;
	if (indexInRange)
	{
		currentId = curAdaptationSets.at(pMediaStreamContext->adaptationSetIdx)->GetId();
	}
	// Re-resolve when the index is stale, or when it no longer points at the
	// previously selected id (AdaptationSets reordered across a manifest refresh).
	const bool needResolve = !indexInRange ||
		(storedIdValid && currentId != UINT32_MAX && currentId != pMediaStreamContext->adaptationSetId);
	if (needResolve)
	{
		bool relocated = false;
		// Find the AdaptationSet carrying the previously selected id and move to it.
		if (storedIdValid)
		{
			for (uint32_t adaptIdx = 0; adaptIdx < numAdaptationSets; adaptIdx++)
			{
				if (curAdaptationSets.at(adaptIdx)->GetId() == pMediaStreamContext->adaptationSetId)
				{
					AAMPLOG_WARN("AdaptationSet order changed; relocating adaptationSetIdx %d -> %u for id %u",
						pMediaStreamContext->adaptationSetIdx, adaptIdx, pMediaStreamContext->adaptationSetId);
					pMediaStreamContext->adaptationSetIdx = adaptIdx;
					relocated = true;
					break;
				}
			}
		}
		if (!relocated)
		{
			AAMPLOG_WARN("Unable to resolve AdaptationSet idx %d for id %u in period %s",
				pMediaStreamContext->adaptationSetIdx, pMediaStreamContext->adaptationSetId,
				period->GetId().c_str());
			return ReportManifestContentError();
		}
	}

	// On the first resolve the id is not yet established and the index is trusted as-is,
	// so guard it before access. Once the id is valid, the relocation logic above has
	// already produced a valid index (or returned an error).
	if (!pMediaStreamContext->adaptationSetIdValid &&
		(pMediaStreamContext->adaptationSetIdx < 0 ||
		 static_cast<size_t>(pMediaStreamContext->adaptationSetIdx) >= numAdaptationSets))
	{
		AAMPLOG_WARN("AdaptationSet index %d out of range after resolution", pMediaStreamContext->adaptationSetIdx);
		return ReportManifestContentError();
	}

	pMediaStreamContext->adaptationSet = curAdaptationSets.at(pMediaStreamContext->adaptationSetIdx);
	pMediaStreamContext->adaptationSetId = pMediaStreamContext->adaptationSet->GetId();
	pMediaStreamContext->adaptationSetIdValid = true;

	return eAAMPSTATUS_OK;
}

/**
 * @brief Updates track information based on current state
 */
AAMPStatusType StreamAbstractionAAMP_MPD::UpdateTrackInfo(bool modifyDefaultBW, bool resetTimeLineIndex, bool isInit)
{
	AAMPStatusType ret = eAAMPSTATUS_OK;
	BitsPerSecond defaultBitrate = aamp->GetDefaultBitrate();
	BitsPerSecond iframeBitrate = aamp->GetIframeBitrate();
	bool isFogTsb = mIsFogTSB && !mAdPlayingFromCDN;	/*Conveys whether the current playback from FOG or not.*/
	BitsPerSecond minBitrate = aamp->GetMinimumBitrate();
	BitsPerSecond maxBitrate = aamp->GetMaximumBitrate();
	bool periodChanged = false;
	std::set<uint32_t> chosenAdaptationIdxs;

	if(mUpdateStreamInfo)
	{
		periodChanged = true;
		mABRMode = ABRMode::UNDEF;
	}

	for (const AampMediaType mediaType : mActiveTracks.Load())
	{
		class MediaStreamContext *pMediaStreamContext = mMediaStreamContext[mediaType].get();
		if(!pMediaStreamContext)
		{
			AAMPLOG_WARN("pMediaStreamContext  is null");  //CID:82464,84186 - Null Returns
			return eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
		}
		if(mCdaiObject->mAdState == AdState::IN_ADBREAK_AD_PLAYING)
		{
			AdNode &adNode = mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx);
			if(adNode.mpd != NULL)
			{
				pMediaStreamContext->fragmentDescriptor.manifestUrl = adNode.url.c_str();
			}
		}
		if(pMediaStreamContext->enabled)
		{
			IPeriod *period = mCurrentPeriod;
			/**< Safe check to avoid wrong access on adaptation due to update track
			info called before stream selection in fragment downloader thread on period switching */
			auto numAdaptationSets = period->GetAdaptationSets().size();
			if( numAdaptationSets==0 )
			{
				AAMPLOG_WARN("empty period");
				pMediaStreamContext->adaptationSet = NULL;
				pMediaStreamContext->representation = NULL;
				continue;
			}
			// AdaptationSet order/count can change across periods. Resolve the track's
			// AdaptationSet by its selected id, tolerant of reordering.
			if (eAAMPSTATUS_OK != ResolveAdaptationSetForTrack(pMediaStreamContext, period))
			{
				return eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
			}
			std::string adapFrameRate = pMediaStreamContext->adaptationSet->GetFrameRate();
			/*Populate StreamInfo for ABR Processing*/
			if (mediaType == eMEDIATYPE_VIDEO)
			{
				if(isFogTsb && mUpdateStreamInfo)
				{
					mUpdateStreamInfo = false;
					vector<Representation *> representations = mMPDParseHelper->GetBitrateInfoFromCustomMpd(pMediaStreamContext->adaptationSet);
					size_t representationCount = representations.size();
					if (representationCount != mBitrateIndexVector.size())
					{
						mStreamInfo.clear();
					}
					if (mStreamInfo.empty())
					{
						mStreamInfo.resize(representationCount);
					}
					GetABRManager().clearProfiles();
					mBitrateIndexVector.clear();
					mMaxTSBBandwidth = 0;
					mABRMode = ABRMode::FOG_TSB;
					int idx = 0;
					for (idx = 0; idx < representationCount; idx++)
					{
						Representation* representation = representations.at(idx);
						if(representation != NULL)
						{
							mStreamInfo[idx].bandwidthBitsPerSecond = representation->GetBandwidth();
							mStreamInfo[idx].isIframeTrack = ShouldCheckOnlyIframeAdaptation();
							mStreamInfo[idx].resolution.height = representation->GetHeight();
							mStreamInfo[idx].resolution.width = representation->GetWidth();
							mStreamInfo[idx].resolution.framerate = 0;
							mStreamInfo[idx].enabled = false;
							mStreamInfo[idx].validity = false;
							//Get video codec details
							if (representation->GetCodecs().size())
							{
								mStreamInfo[idx].codecs = representation->GetCodecs().at(0);
							}
							else if (pMediaStreamContext->adaptationSet->GetCodecs().size())
							{
								mStreamInfo[idx].codecs = pMediaStreamContext->adaptationSet->GetCodecs().at(0);
							}
							else
							{
								mStreamInfo[idx].codecs.clear();
							}
							//Update profile resolution with VideoEnd Metrics object.
							aamp->UpdateVideoEndProfileResolution((mStreamInfo[idx].isIframeTrack ? eMEDIATYPE_IFRAME : eMEDIATYPE_VIDEO ),
													mStreamInfo[idx].bandwidthBitsPerSecond,
													mStreamInfo[idx].resolution.width,
													mStreamInfo[idx].resolution.height);

							std::string repFrameRate = representation->GetFrameRate();
							if(repFrameRate.empty())
								repFrameRate = adapFrameRate;
							if(!repFrameRate.empty())
							{
								int val1, val2;
								sscanf(repFrameRate.c_str(),"%d/%d",&val1,&val2);
								double frate = val2? ((double)val1/val2):val1;
								mStreamInfo[idx].resolution.framerate = frate;
							}

							SAFE_DELETE(representation);
							// Skip profile by resolution, if profile capping already applied in Fog
							if(ISCONFIGSET(eAAMPConfig_LimitResolution) && aamp->mProfileCappedStatus &&  aamp->mDisplayWidth > 0 && mStreamInfo[idx].resolution.width > aamp->mDisplayWidth)
							{
								AAMPLOG_INFO ("Video Profile Ignoring resolution=%d:%d display=%d:%d Bw=%" BITSPERSECOND_FORMAT, mStreamInfo[idx].resolution.width, mStreamInfo[idx].resolution.height, aamp->mDisplayWidth, aamp->mDisplayHeight, mStreamInfo[idx].bandwidthBitsPerSecond);
								continue;
							}
							AAMPLOG_INFO("Added Video Profile to ABR BW=%" BITSPERSECOND_FORMAT" to bitrate vector index:%d", mStreamInfo[idx].bandwidthBitsPerSecond, idx);
							mStreamInfo[idx].enabled = true;
							mBitrateIndexVector.push_back(mStreamInfo[idx].bandwidthBitsPerSecond);
							if(mStreamInfo[idx].bandwidthBitsPerSecond > mMaxTSBBandwidth)
							{
								mMaxTSBBandwidth = mStreamInfo[idx].bandwidthBitsPerSecond;
								mTsbMaxBitrateProfileIndex = idx;
							}
						}
						else
						{
							AAMPLOG_WARN("representation  is null");  //CID:82489 - Null Returns
						}
					}
					mProfileCount = idx;
					pMediaStreamContext->representationIndex = 0; //Fog custom mpd has a single representation
					IRepresentation* representation = pMediaStreamContext->adaptationSet->GetRepresentation().at(0);
					pMediaStreamContext->fragmentDescriptor.Bandwidth = representation->GetBandwidth();
					aamp->profiler.SetBandwidthBitsPerSecondVideo(pMediaStreamContext->fragmentDescriptor.Bandwidth);
					profileIdxForBandwidthNotification = GetProfileIdxForBandwidthNotification(pMediaStreamContext->fragmentDescriptor.Bandwidth);
					pMediaStreamContext->SetCurrentBandWidth(pMediaStreamContext->fragmentDescriptor.Bandwidth);
				}
				else if(!isFogTsb && mUpdateStreamInfo)
				{
					mUpdateStreamInfo = false;
					int representationCount = 0;
					std::set<uint32_t> blAdaptationIdxs;
					bool bSeenNonWebmCodec = false;
					bool bHasHEVC = false; /**< At least one HEVC representation is present */
					bool bHasAVC  = false; /**< At least one AVC representation is present */

					const auto &blacklistedProfiles = aamp->GetBlacklistedProfiles();
					// Filter the blacklisted profiles in the period
					for (auto &blProfile : blacklistedProfiles)
					{
						if (blProfile.mPeriodId == period->GetId())
						{
							blAdaptationIdxs.insert(blProfile.mAdaptationSetIdx);
						}
					}
					if( blAdaptationIdxs.size() > 0 )
					{
						AAMPLOG_WARN("Blacklisted adaptationSet in this period: %zu", blAdaptationIdxs.size());
					}
					const auto &adaptationSets = period->GetAdaptationSets();
					for (uint32_t idx = 0; idx < adaptationSets.size(); idx++ )
					{
						// If index is not present in blacklisted adaptation indexes, proceed further
						if (blAdaptationIdxs.find(idx) == blAdaptationIdxs.end() && mMPDParseHelper->IsContentType(adaptationSets[idx], eMEDIATYPE_VIDEO))
						{
							// count iframe/video representations based on trickplay for allocating streamInfo.
							bool selected = UseIframeTrack() ? IsIframeTrack(adaptationSets[idx]) : !IsIframeTrack(adaptationSets[idx]);
							if (selected)
							{
								representationCount += adaptationSets[idx]->GetRepresentation().size();
								chosenAdaptationIdxs.insert(idx);
							}
						}
					}
					if(adaptationSets.size() > 0)
					{
						IAdaptationSet* adaptationSet = adaptationSets.at(0);
						if ((1 == mActiveTracks.Load().Size()) && (mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_AUDIO)))
						{
							representationCount += adaptationSet->GetRepresentation().size();
							// Not to be done here, since its handled in a separate if condition below
							// chosenAdaptationIdxs.insert(0);
						}
					}
					if ( periodChanged && !mStreamInfo.empty() )
					{
						mStreamInfo.clear();
						// reset representationIndex to -1 to allow updating the currentProfileIndex for period change.
						pMediaStreamContext->representationIndex = -1;
						AAMPLOG_WARN("representationIndex set to (-1) to find currentProfileIndex");
					}
					if (mStreamInfo.empty())
					{
						mStreamInfo.resize(representationCount);
					}
					GetABRManager().clearProfiles();
					mBitrateIndexVector.clear();
					mABRMode = ABRMode::ABR_MANAGER;
					int addedProfiles = 0;
					int idx = 0;
					std::map<int, struct ProfileInfo> iProfileMaps;
					bool resolutionCheckEnabled = false;
					bool bVideoCapped = false;
					bool bIframeCapped = false;
					// Iterate through the chosen adaptation sets instead of whole
					for (const uint32_t &adaptIdx : chosenAdaptationIdxs)
					{
						IAdaptationSet* adaptationSet = adaptationSets.at(adaptIdx);
						const auto &representations = adaptationSet->GetRepresentation();
						for (int reprIdx = 0; reprIdx < representations.size(); reprIdx++)
						{
							IRepresentation *representation = representations.at(reprIdx);
							// Reset selection-state fields before (re-)populating this slot so that
							// stale values from a previous UpdateTrackInfo call cannot leak through
							// the filtering logic below (enabled/validity drive GetVideoBitrates()
							// and GetBWIndex()).
							mStreamInfo[idx].enabled = false;
							mStreamInfo[idx].validity = false;
							mStreamInfo[idx].bandwidthBitsPerSecond = representation->GetBandwidth();
							mStreamInfo[idx].isIframeTrack = ShouldCheckOnlyIframeAdaptation();
							mStreamInfo[idx].resolution.height = representation->GetHeight();
							mStreamInfo[idx].resolution.width = representation->GetWidth();
							mStreamInfo[idx].resolution.framerate = 0;
							std::string repFrameRate = representation->GetFrameRate();
							// Get codec details for video profile
							if (representation->GetCodecs().size())
							{
								mStreamInfo[idx].codecs = representation->GetCodecs().at(0);
							}
							else if (adaptationSet->GetCodecs().size())
							{
								mStreamInfo[idx].codecs = adaptationSet->GetCodecs().at(0);
							}
							else
							{
								mStreamInfo[idx].codecs.clear();
							}
							// See if a non Webm video code (i.e. not VP8 or VP9) is listed.
							// These will be used in preference to VP8 or VP9.
							if( !bSeenNonWebmCodec )
							{
								if( !IsWebmVideoCodec(mStreamInfo[idx].codecs) )
								{
									bSeenNonWebmCodec = true;
								}
							}
							// Track which codec families are present across all chosen AdaptationSets.
							// Used below to restrict the ABR pool to a single family and prevent
							// codec switches at runtime (e.g. AVC <-> HEVC).
							if (IsVideoCodecHEVC(mStreamInfo[idx].codecs))     bHasHEVC = true;
							else if (IsVideoCodecAVC(mStreamInfo[idx].codecs))  bHasAVC  = true;
							if(repFrameRate.empty())
								repFrameRate = adapFrameRate;
							if(!repFrameRate.empty())
							{
								int val1, val2;
								sscanf(repFrameRate.c_str(),"%d/%d",&val1,&val2);
								double frate = val2? ((double)val1/val2):val1;
								mStreamInfo[idx].resolution.framerate = frate;
							}
							// Map profile index to corresponding adaptationSet and representation index
							iProfileMaps[idx].adaptationSetIndex = (int)adaptIdx;
							iProfileMaps[idx].representationIndex = reprIdx;

							if (ISCONFIGSET(eAAMPConfig_LimitResolution) && aamp->mDisplayWidth > 0 && aamp->mDisplayHeight > 0)
							{
								if (representation->GetWidth() <= aamp->mDisplayWidth)
								{
									resolutionCheckEnabled = true;
								}
								else
								{
									if (mStreamInfo[idx].isIframeTrack)
										bIframeCapped = true;
									else
										bVideoCapped = true;
								}
							}
							idx++;
						}
					}
					// To select profiles bitrates nearer with user configured bitrate list
					if (aamp->userProfileStatus)
					{
						for (int i = 0; i < aamp->bitrateList.size(); i++)
						{
							int curIdx = 0;
							long curValue, diff;
							// traverse all profiles and select closer to user bitrate
							for (int pidx = 0; pidx < idx; pidx++)
							{
								diff = abs(mStreamInfo[pidx].bandwidthBitsPerSecond - aamp->bitrateList.at(i));
								if ((0 == pidx) || (diff < curValue))
								{
									curValue = diff;
									curIdx = pidx;
								}
							}

							mStreamInfo[curIdx].validity = true;
						}
					}
					mProfileCount = idx;
					// When both HEVC and AVC AdaptationSets are present, restrict the ABR pool
					// to representations from the preferred codec family only.  Mixing codec
					// families in the pool would cause GStreamer pipeline failures whenever ABR
					// crosses between them (different init segments, codec reconfiguration
					// required, no discontinuity signalled).
					StreamOutputFormat preferredVideoFormat = FORMAT_INVALID; // FORMAT_INVALID = no restriction
					if (bHasHEVC && bHasAVC)
					{
						bool preferHEVC = ISCONFIGSET(eAAMPConfig_PreferHEVC);
						preferredVideoFormat = preferHEVC ? FORMAT_VIDEO_ES_HEVC : FORMAT_VIDEO_ES_H264;
						AAMPLOG_WARN("Multiple video codec families present (HEVC+AVC); restricting ABR pool to %s codec family",
									 preferHEVC ? "HEVC" : "AVC");
					}
					for (int pidx = 0; pidx < idx; pidx++)
					{
						if (false == aamp->userProfileStatus && resolutionCheckEnabled && (mStreamInfo[pidx].resolution.width > aamp->mDisplayWidth) &&
							((mStreamInfo[pidx].isIframeTrack && bIframeCapped) ||
							(!mStreamInfo[pidx].isIframeTrack && bVideoCapped)))
						{
							AAMPLOG_INFO("Video Profile ignoring for resolution= %d:%d display= %d:%d BW=%" BITSPERSECOND_FORMAT, mStreamInfo[pidx].resolution.width, mStreamInfo[pidx].resolution.height, aamp->mDisplayWidth, aamp->mDisplayHeight, mStreamInfo[pidx].bandwidthBitsPerSecond);
						}
						else if( bSeenNonWebmCodec && IsWebmVideoCodec(mStreamInfo[pidx].codecs) )
						{
							// Don't use VP8 or VP9 codecs if others are listed.
							AAMPLOG_INFO("Video Profile ignoring for codec %s resolution= %d:%d display= %d:%d BW=%" BITSPERSECOND_FORMAT, mStreamInfo[pidx].codecs.c_str(), mStreamInfo[pidx].resolution.width, mStreamInfo[pidx].resolution.height, aamp->mDisplayWidth, aamp->mDisplayHeight, mStreamInfo[pidx].bandwidthBitsPerSecond);
						}
						else if (preferredVideoFormat != FORMAT_INVALID &&
								 !mStreamInfo[pidx].codecs.empty() &&
								 ((preferredVideoFormat == FORMAT_VIDEO_ES_HEVC && !IsVideoCodecHEVC(mStreamInfo[pidx].codecs)) ||
								  (preferredVideoFormat == FORMAT_VIDEO_ES_H264 && !IsVideoCodecAVC(mStreamInfo[pidx].codecs))))
						{
							// Exclude representations from the non-preferred codec family to prevent
							// cross-codec ABR switches (e.g. AVC<->HEVC) which require decoder
							// reconfiguration and are not supported at runtime.
							AAMPLOG_INFO("Video Profile ignoring codec %s (preferred %s family) res= %d:%d BW=%" BITSPERSECOND_FORMAT,
										 mStreamInfo[pidx].codecs.c_str(),
										 preferredVideoFormat == FORMAT_VIDEO_ES_HEVC ? "HEVC" : "AVC",
										 mStreamInfo[pidx].resolution.width, mStreamInfo[pidx].resolution.height,
										 mStreamInfo[pidx].bandwidthBitsPerSecond);
						}
						else
						{
							if (aamp->userProfileStatus || ((mStreamInfo[pidx].bandwidthBitsPerSecond > minBitrate) && (mStreamInfo[pidx].bandwidthBitsPerSecond < maxBitrate)))
							{
								if (aamp->userProfileStatus && false ==  mStreamInfo[pidx].validity)
								{
									AAMPLOG_INFO("Video Profile ignoring user profile range BW=%" BITSPERSECOND_FORMAT, mStreamInfo[pidx].bandwidthBitsPerSecond);
									continue;
								}
								else if (false == aamp->userProfileStatus && ISCONFIGSET(eAAMPConfig_Disable4K) &&
									(mStreamInfo[pidx].resolution.height > 1080 || mStreamInfo[pidx].resolution.width > 1920))
								{
									continue;
								}
								GetABRManager().addProfile({
									mStreamInfo[pidx].isIframeTrack,
									mStreamInfo[pidx].bandwidthBitsPerSecond,
									mStreamInfo[pidx].resolution.width,
									mStreamInfo[pidx].resolution.height,
									"",
									pidx
								});

								mProfileMaps[addedProfiles].adaptationSetIndex = iProfileMaps[pidx].adaptationSetIndex;
								mProfileMaps[addedProfiles].representationIndex = iProfileMaps[pidx].representationIndex;
								addedProfiles++;
								if (resolutionCheckEnabled &&
									((mStreamInfo[pidx].isIframeTrack && bIframeCapped) ||
									(!mStreamInfo[pidx].isIframeTrack && bVideoCapped)))
								{
									aamp->mProfileCappedStatus = true;
								}

								//Update profile resolution with VideoEnd Metrics object.
								aamp->UpdateVideoEndProfileResolution(
									(mStreamInfo[pidx].isIframeTrack ? eMEDIATYPE_IFRAME : eMEDIATYPE_VIDEO ),
								mStreamInfo[pidx].bandwidthBitsPerSecond,
								mStreamInfo[pidx].resolution.width,
								mStreamInfo[pidx].resolution.height);
								if(mStreamInfo[pidx].resolution.height > 1080
									|| mStreamInfo[pidx].resolution.width > 1920)
								{
									defaultBitrate = aamp->GetDefaultBitrate4K();
									iframeBitrate  = aamp->GetIframeBitrate4K();
								}
								mStreamInfo[pidx].enabled = true;
								AAMPLOG_INFO("Added Video Profile to ABR BW= %" BITSPERSECOND_FORMAT" res= %d:%d display= %d:%d pc:%d", mStreamInfo[pidx].bandwidthBitsPerSecond, mStreamInfo[pidx].resolution.width, mStreamInfo[pidx].resolution.height, aamp->mDisplayWidth, aamp->mDisplayHeight, aamp->mProfileCappedStatus);
							}
						}
					}
					if(adaptationSets.size() > 0)
					{
						// Skipping blacklist check for audio only track at the moment
						IAdaptationSet* adaptationSet = adaptationSets.at(0);
						if ((1 == mActiveTracks.Load().Size()) && (mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_AUDIO)))
						{
							const auto &representations = adaptationSet->GetRepresentation();
							for (int reprIdx = 0; reprIdx < representations.size(); reprIdx++)
							{
								IRepresentation *representation = representations.at(reprIdx);
								mStreamInfo[idx].bandwidthBitsPerSecond = representation->GetBandwidth();
								mStreamInfo[idx].isIframeTrack = false;
								mStreamInfo[idx].resolution.height = 0;
								mStreamInfo[idx].resolution.width = 0;
								mStreamInfo[idx].resolution.framerate = 0;
								mStreamInfo[idx].enabled = true;
								std::string repFrameRate = representation->GetFrameRate();

								if(repFrameRate.empty())
									repFrameRate = adapFrameRate;
								if(!repFrameRate.empty())
								{
									int val1, val2;
									sscanf(repFrameRate.c_str(),"%d/%d",&val1,&val2);
									double frate = val2? ((double)val1/val2):val1;
									mStreamInfo[idx].resolution.framerate = frate;
								}
								GetABRManager().addProfile({
									mStreamInfo[idx].isIframeTrack,
									mStreamInfo[idx].bandwidthBitsPerSecond,
									mStreamInfo[idx].resolution.width,
									mStreamInfo[idx].resolution.height,
									"",
									(int)idx
								});
								addedProfiles++;
								// Map profile index to corresponding adaptationSet and representation index
								mProfileMaps[idx].adaptationSetIndex = 0;
								mProfileMaps[idx].representationIndex = reprIdx;
								idx++;
							}
						}
					}
					if (0 == addedProfiles)
					{
						ret = eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
						AAMPLOG_WARN("No profiles found, minBitrate : %" BITSPERSECOND_FORMAT " maxBitrate: %" BITSPERSECOND_FORMAT, minBitrate, maxBitrate);
						return ret;
					}
					if (modifyDefaultBW)
					{	// Not for new tune ( for Seek / Trickplay)
						BitsPerSecond persistedBandwidth = aamp->mhAbrManager.GetNetworkBandwidth();
						// If Bitrate persisted over trickplay is true, set persisted BW as default init BW
						if (persistedBandwidth > 0 && (persistedBandwidth < defaultBitrate || aamp->IsBitRatePersistedOverSeek()))
						{
							defaultBitrate = persistedBandwidth;
						}
					}
					else
					{
						// For NewTune
						// Set Default init bitrate according to last PersistBandwidth
						if((ISCONFIGSET(eAAMPConfig_PersistLowNetworkBandwidth)|| ISCONFIGSET(eAAMPConfig_PersistHighNetworkBandwidth)) && !aamp->IsFogTSBSupported())
						{
							const auto persistData = ABRManager::getPersistBandwidth();
							BitsPerSecond persistbandwidth = persistData.bandwidth;
							int64_t TimeGap = aamp_GetCurrentTimeMS() - persistData.updatedTimeMs;
							//If current Network bandwidth is lower than current default bitrate ,use persistbw as default bandwidth when persistLowNetworkConfig exist
							if(ISCONFIGSET(eAAMPConfig_PersistLowNetworkBandwidth) && TimeGap < 10000 &&  persistbandwidth < aamp->GetDefaultBitrate() && persistbandwidth > 0)
							{
								AAMPLOG_WARN("PersistBitrate used as defaultBitrate. PersistBandwidth : %" BITSPERSECOND_FORMAT " TimeGap : %" PRId64, persistbandwidth, TimeGap);
								aamp->mhAbrManager.setDefaultInitBitrate(persistbandwidth);
							}
							//If current Network bandwidth is higher than current default bitrate and if config for PersistHighBandwidth is true , then network bandwidth will be applied as default bitrate for tune
							else if(ISCONFIGSET(eAAMPConfig_PersistHighNetworkBandwidth) && TimeGap < 10000 && persistbandwidth > 0)
							{
								AAMPLOG_WARN("PersistBitrate used as defaultBitrate. PersistBandwidth : %" BITSPERSECOND_FORMAT " TimeGap : %" PRId64, persistbandwidth,TimeGap);
								aamp->mhAbrManager.setDefaultInitBitrate(persistbandwidth);
							}
							// Set default init bitrate
							else
							{
								AAMPLOG_MIL("Using defaultBitrate %" BITSPERSECOND_FORMAT " . PersistBandwidth : %" BITSPERSECOND_FORMAT " TimeGap : %" PRId64, aamp->GetDefaultBitrate(),persistbandwidth,TimeGap);
								aamp->mhAbrManager.setDefaultInitBitrate(aamp->GetDefaultBitrate());

							}
						}
					}
				}

				if (defaultBitrate != aamp->GetDefaultBitrate())
				{
					GetABRManager().setDefaultInitBitrate(defaultBitrate);
				}
				if( aamp->mCMCDCollector )
				{
					aamp->mCMCDCollector->SetBitrates(eMEDIATYPE_VIDEO, GetVideoBitrates());
				}
			}

			if(-1 == pMediaStreamContext->representationIndex)
			{
				if(!isFogTsb)
				{
					if(mediaType == eMEDIATYPE_VIDEO)
					{
						if(UseIframeTrack())
						{
							if (iframeBitrate > 0)
							{
								GetABRManager().setDefaultIframeBitrate(iframeBitrate);
							}
							UpdateIframeTracks();
						}
						/* During initialization its better to call the GetDesiredProfile(), which picks up the
						* desired profile index corresponding to default bitrate.
						* During subsequent 'period' change its better to call the getClosestProfileIndexByBandwidth()
						* which picks up the profile index based on last bandwidth.
						*/
						if(isInit == true)
						{
							currentProfileIndex = GetDesiredProfile(false);
						}
						else
						{
							currentProfileIndex = GetABRManager().getClosestProfileIndexByBandwidth(pMediaStreamContext->fragmentDescriptor.Bandwidth);
							// Set profileIdxForBandwidthNotification to match the current profile index after stream switch or period change
							profileIdxForBandwidthNotification = currentProfileIndex;
						}
						AAMPLOG_INFO("Desired profile index updated [%d]",currentProfileIndex);
						// Adaptation Set Index corresponding to a particular profile
						pMediaStreamContext->adaptationSetIdx = mProfileMaps[currentProfileIndex].adaptationSetIndex;
						// Representation Index within a particular Adaptation Set
						pMediaStreamContext->representationIndex  = mProfileMaps[currentProfileIndex].representationIndex;
						pMediaStreamContext->adaptationSet = GetAdaptationSetAtIndex(pMediaStreamContext->adaptationSetIdx);
						pMediaStreamContext->adaptationSetId = pMediaStreamContext->adaptationSet->GetId();
						IRepresentation *selectedRepresentation = pMediaStreamContext->adaptationSet->GetRepresentation().at(pMediaStreamContext->representationIndex);
						// for the profile selected ,reset the abr values with default bandwidth values
						aamp->mhAbrManager.ResetCurrentlyAvailableBandwidth();
						aamp->profiler.SetBandwidthBitsPerSecondVideo(selectedRepresentation->GetBandwidth());
					}
					else
					{
						pMediaStreamContext->representationIndex = (int)( pMediaStreamContext->adaptationSet->GetRepresentation().size() / 2); //Select the medium profile on start
						if(mediaType == eMEDIATYPE_AUDIO)
						{
							IRepresentation *selectedRepresentation = pMediaStreamContext->adaptationSet->GetRepresentation().at(pMediaStreamContext->representationIndex);
							aamp->profiler.SetBandwidthBitsPerSecondAudio(selectedRepresentation->GetBandwidth());
						}
					}
				}
				else
				{
					AAMPLOG_WARN("[WARN] !! representationIndex is '-1' override with '0' since Custom MPD has single representation");
					pMediaStreamContext->representationIndex = 0; //Fog custom mpd has single representation
				}
			}
					  //The logic is added to avoid a crash in AAMP due to stream issue in HEVC stream.
					  //Player will be able to end the playback gracefully with the fix.
			if(pMediaStreamContext->representationIndex < pMediaStreamContext->adaptationSet->GetRepresentation().size())
			{
				pMediaStreamContext->representation = pMediaStreamContext->adaptationSet->GetRepresentation().at(pMediaStreamContext->representationIndex);
			}
			else
			{
				AAMPLOG_WARN("[WARN] representationIndex[%d] is out of range (size[%zu]), sending error event", pMediaStreamContext->representationIndex, pMediaStreamContext->adaptationSet->GetRepresentation().size());
				return ReportManifestContentError();
			}

			// Only process content protection when there is a period change.
			// On manifest refresh, the content protection is already processed during period change
			if (eMEDIATYPE_VIDEO == mediaType && mMultiVideoAdaptationPresent && periodChanged)
			{
				// Process content protection for the selected video and queue remaining CPs
				ProcessAllContentProtectionForMediaType(eMEDIATYPE_VIDEO, pMediaStreamContext->adaptationSetIdx, chosenAdaptationIdxs);
			}
			pMediaStreamContext->fragmentDescriptor.ClearMatchingBaseUrl();
			pMediaStreamContext->fragmentDescriptor.AppendMatchingBaseUrl( &mpd->GetBaseUrls() );
			pMediaStreamContext->fragmentDescriptor.AppendMatchingBaseUrl( &period->GetBaseURLs() );
			pMediaStreamContext->fragmentDescriptor.AppendMatchingBaseUrl( &pMediaStreamContext->adaptationSet->GetBaseURLs() );
			pMediaStreamContext->fragmentDescriptor.AppendMatchingBaseUrl( &pMediaStreamContext->representation->GetBaseURLs() );

			pMediaStreamContext->fragmentIndex = 0;

			pMediaStreamContext->fragmentRepeatCount = 0;
			pMediaStreamContext->fragmentOffset = 0;
			pMediaStreamContext->periodStartOffset = pMediaStreamContext->fragmentTime;
			if(0 == pMediaStreamContext->fragmentDescriptor.Bandwidth || !aamp->IsFogTSBSupported())
			{
				pMediaStreamContext->fragmentDescriptor.Bandwidth = pMediaStreamContext->representation->GetBandwidth();
				// Update current bandwidth to handle changes between periods
				pMediaStreamContext->SetCurrentBandWidth(pMediaStreamContext->fragmentDescriptor.Bandwidth);
			}
			pMediaStreamContext->fragmentDescriptor.RepresentationID.assign(pMediaStreamContext->representation->GetId());
			pMediaStreamContext->fragmentDescriptor.Time = 0;
			pMediaStreamContext->eos = false;
			pMediaStreamContext->mReachedFirstFragOnRewind = false;
			if(resetTimeLineIndex)
			{
				pMediaStreamContext->timeLineIndex = 0;
			}

			if(periodChanged)
			{
				//update period start and endtimes as period has changed.
				mPeriodEndTime = mMPDParseHelper->GetPeriodEndTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());
				mPeriodStartTime = mMPDParseHelper->GetPeriodStartTime(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs);
				mPeriodDuration = mMPDParseHelper->GetPeriodDuration(mCurrentPeriodIdx,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());
				aamp->mNextPeriodDuration = mPeriodDuration;
				aamp->mNextPeriodStartTime = mPeriodStartTime;
				pMediaStreamContext->fragmentTime = mPeriodStartTime;
				AAMPLOG_MIL("StreamAbstractionAAMP_MPD: Track %d PeriodId[%s] AdaptationSetId[%u] RepresentationId[%s] Codec[%s]",
					static_cast<int>(mediaType), mCurrentPeriod->GetId().c_str(), pMediaStreamContext->adaptationSet->GetId(),
					pMediaStreamContext->representation->GetId().c_str(),
					GetCurrentCodec(mediaType).c_str());
				// For playing an ad in an ad break, seed fragmentTime using absoluteAdBreakStartTime +
				// cumulative duration of all previously played ads. This is robust against
				// basePeriodOffset=0 being set incorrectly by the waitForNextPeriod path in
				// PlaceAds when a prior ad's overflow has already consumed part of the next period.
				// For split period, basePeriodId and AdbreakId might not match, so go with mCurPlayingBreakId
				double adFragmentTime = GetCurrentAdStartTimeSeconds();
				if (adFragmentTime >= 0)
				{
					pMediaStreamContext->fragmentTime = adFragmentTime;
					AAMPLOG_INFO("StreamAbstractionAAMP_MPD: Track %d Period changed, but within an adbreak, mPeriodStartTime:%lf FragmentTime: %lf basePeriodOffset:%d",
						static_cast<int>(mediaType), mPeriodStartTime, pMediaStreamContext->fragmentTime,
						mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).basePeriodOffset);
				}
				else
				{
					AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Track %d absoluteAdBreakStartTime is 0 or not in multi-ad pod", static_cast<int>(mediaType));
				}
				AAMPLOG_INFO("StreamAbstractionAAMP_MPD: Track %d Period changed, updating fragmentTime to %lf", static_cast<int>(mediaType), pMediaStreamContext->fragmentTime);
			}

			SegmentTemplates segmentTemplates(pMediaStreamContext->representation->GetSegmentTemplate(),pMediaStreamContext->adaptationSet->GetSegmentTemplate());
			if( segmentTemplates.HasSegmentTemplate())
			{
				// In SegmentTemplate case, configure mFirstPTS as per PTO
				// mFirstPTS is used during Flush() for configuring gst_element_seek start position
				const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
				long int startNumber = segmentTemplates.GetStartNumber();
				double fragmentDuration = 0;
				bool timelineAvailable = true;
				if (periodChanged)
				{
					pMediaStreamContext->fragmentDescriptor.TimeScale = segmentTemplates.GetTimescale();
				}
				if(NULL == segmentTimeline)
				{
					uint32_t timeScale = segmentTemplates.GetTimescale();
					uint32_t duration = segmentTemplates.GetDuration();
					fragmentDuration =  ComputeFragmentDuration(duration,timeScale);
					timelineAvailable = false;

					if( timeScale )
					{
						pMediaStreamContext->scaledPTO = (double)segmentTemplates.GetPresentationTimeOffset() / (double)timeScale;
					}
					if(!aamp->IsLive())
					{
						if(segmentTemplates.GetPresentationTimeOffset())
						{
							uint64_t ptoFragmentNumber = 0;
							ptoFragmentNumber = (pMediaStreamContext->scaledPTO / fragmentDuration) + 1;
							AAMPLOG_DEBUG("StreamAbstractionAAMP_MPD: Track %d startnumber:%ld PTO specific fragment Number : %" PRIu64 , static_cast<int>(mediaType),startNumber, ptoFragmentNumber);
							if(ptoFragmentNumber > startNumber)
							{
								startNumber = ptoFragmentNumber;
							}
						}

						if(mediaType == PrimaryMediaType())
						{
							mFirstPTS = pMediaStreamContext->scaledPTO;

							if(periodChanged)
							{
								aamp->mNextPeriodScaledPtoStartTime = pMediaStreamContext->scaledPTO;
								AAMPLOG_DEBUG("StreamAbstractionAAMP_MPD: Track %d Set mNextPeriodScaledPtoStartTime:%lf",static_cast<int>(mediaType),aamp->mNextPeriodScaledPtoStartTime);
							}
							AAMPLOG_DEBUG("StreamAbstractionAAMP_MPD: Track %d Set mFirstPTS:%lf",static_cast<int>(mediaType),mFirstPTS);
							AAMPLOG_DEBUG("PTO= %" PRIu64 " tScale= %u", segmentTemplates.GetPresentationTimeOffset(), timeScale );
						}
					}
				}
				pMediaStreamContext->fragmentDescriptor.Number = startNumber;
				if (mMPDParseHelper->GetLiveTimeFragmentSync() && !timelineAvailable)
				{
					pMediaStreamContext->fragmentDescriptor.Number += (long)((mMPDParseHelper->GetPeriodStartTime(0,mLastPlaylistDownloadTimeMs) - mAvailabilityStartTime) / fragmentDuration);
					// For LiveTimeSync cases, availability timeOffset and periodstart is same. So take first fragment time based on fragment number.
				}
				AAMPLOG_INFO("StreamAbstractionAAMP_MPD: Track %d timeLineIndex %d fragmentDescriptor.Number %" PRIu64 " mFirstPTS:%lf mPTSOffset:%lf", static_cast<int>(mediaType), pMediaStreamContext->timeLineIndex, pMediaStreamContext->fragmentDescriptor.Number, mFirstPTS, mPTSOffset.inSeconds());
			}
			else
			{
				ISegmentBase *segmentBase = pMediaStreamContext->representation->GetSegmentBase();
				if ((segmentBase) && (segmentBase->GetTimescale()))
				{
					uint32_t timeScale = segmentBase->GetTimescale();
					if (periodChanged)
					{
						pMediaStreamContext->fragmentDescriptor.TimeScale = timeScale;
					}
					if( timeScale )
					{
						pMediaStreamContext->scaledPTO = static_cast<double>(segmentBase->GetPresentationTimeOffset()) / static_cast<double>(timeScale);
					}
					if(!aamp->IsLive())
					{
						if(mediaType == PrimaryMediaType())
						{
							mFirstPTS = pMediaStreamContext->scaledPTO;

							if(periodChanged)
							{
								aamp->mNextPeriodScaledPtoStartTime = pMediaStreamContext->scaledPTO;
							}
						}
					}
					AAMPLOG_INFO("SegmentBase: Track %d timescale %u mFirstPTS %f PTO %" PRIu64, static_cast<int>(mediaType), timeScale, mFirstPTS, segmentBase->GetPresentationTimeOffset());
				}
			}
		}
	}
	return ret;
}

/**
 *   @brief  Get timescale from current period
 *   @retval timescale
 */
uint32_t StreamAbstractionAAMP_MPD::GetCurrPeriodTimeScale()
{
	IPeriod *currPeriod = mCurrentPeriod;
	if(!currPeriod)
	{
		AAMPLOG_WARN("currPeriod is null");  //CID:80891 - Null Returns
		return 0;
	}

	uint32_t timeScale = 0;
	timeScale = mMPDParseHelper->GetPeriodSegmentTimeScale(currPeriod);
	return timeScale;
}

dash::mpd::IMPD *StreamAbstractionAAMP_MPD::GetMPD( void )
{
	return mpd;
}

IPeriod *StreamAbstractionAAMP_MPD::GetPeriod( void )
{
	return mpd->GetPeriods().at(mCurrentPeriodIdx);
}

/**
 * @brief get the first valid (non-empty) period from the current mpd period details
 */
PeriodInfo StreamAbstractionAAMP_MPD::GetFirstValidCurrMPDPeriod(std::vector<PeriodInfo> currMPDPeriodDetails)
{
	/* The culled value of a particular period id is getting missed to add
	 * if the latest manifest refresh resulted in an MPD which contain the same period id with duration of 0 seconds.
	 * The fix is added to skip those empty periods and mark the first non-empty period as current MPD period start for culled value calculation
	 */
	PeriodInfo validPeriod;
	if(currMPDPeriodDetails.size() == 0)
	{
		AAMPLOG_WARN("No period found in the MPD");
	}
	else
	{
		validPeriod = currMPDPeriodDetails[0];
		for(const auto& iter : currMPDPeriodDetails)
		{
			if(iter.duration > 0 && !iter.isEmptyPeriod)
			{
				validPeriod = iter;
				break;
			}
		}
	}
	return validPeriod;
}

/**
 * @brief Update culling state for live manifests
 */
double StreamAbstractionAAMP_MPD::GetCulledSeconds(std::vector<PeriodInfo> &currMPDPeriodDetails)
{
	double newStartTimeSeconds = 0;
	double culled = 0;
	MediaStreamContext *pMediaStreamContext = PrimaryMediaStreamContext();
	if (pMediaStreamContext->adaptationSet || pMediaStreamContext->representation)
	{
		if(mCurrentPeriod && mMPDParseHelper->aamp_HasSegmentTemplate(mCurrentPeriod))
		{
			if (mCurrentPeriod && mMPDParseHelper->aamp_HasSegmentTime(mCurrentPeriod))
			{
				int iter1 = 0;
				PeriodInfo currFirstPeriodInfo = GetFirstValidCurrMPDPeriod(currMPDPeriodDetails);
				while (iter1 < aamp->mMPDPeriodsInfo.size())
				{
					PeriodInfo prevPeriodInfo = aamp->mMPDPeriodsInfo.at(iter1);
					if(prevPeriodInfo.periodId == currFirstPeriodInfo.periodId)
					{
						/* Update culled seconds if startTime of existing periods changes
						 * and exceeds previous start time. Updates culled value for ad periods
						 * with startTime = 0 on next refresh if fragments are removed.
						 */
						if(currFirstPeriodInfo.startTime > prevPeriodInfo.startTime)
						{
							uint64_t timeDiff = currFirstPeriodInfo.startTime - prevPeriodInfo.startTime;
							culled += ((double)timeDiff / (double)prevPeriodInfo.timeScale);
							AAMPLOG_INFO("PeriodId %s, prevStart %" PRIu64 " currStart %" PRIu64 " culled %f",
												prevPeriodInfo.periodId.c_str(), prevPeriodInfo.startTime, currFirstPeriodInfo.startTime, culled);
						}
						break;
					}
					else
					{
						double deltaStartTime = currFirstPeriodInfo.periodStartTime - prevPeriodInfo.periodStartTime;
						if (prevPeriodInfo.duration <= deltaStartTime)
						{
							culled += (prevPeriodInfo.duration / 1000);
						}
						else
						{
							culled += deltaStartTime;
						}
						iter1++;
						AAMPLOG_WARN("PeriodId %s , with last known duration %f seems to have got culled",
									 prevPeriodInfo.periodId.c_str(), (prevPeriodInfo.duration / 1000));
					}
				}
				aamp->mMPDPeriodsInfo = currMPDPeriodDetails;
			}
			else
			{
				AAMPLOG_INFO("StreamAbstractionAAMP_MPD: NULL segmentTimeline. Hence modifying culling logic based on MPD availabilityStartTime, periodStartTime, fragment number and current time");
				double newStartSegment = 0;
				std::shared_ptr<SegmentTemplates> firstSegTemplate = nullptr;
				int iter1 = 0;
				PeriodInfo currFirstPeriodInfo = currMPDPeriodDetails.at(0);

				// Recalculate the new start fragment after periodic manifest updates
				auto periods = mpd->GetPeriods();
				for (auto period : periods)
				{
					currMPDPeriodDetails.at(iter1).periodStartTime = mMPDParseHelper->GetPeriodStartTime(iter1,mLastPlaylistDownloadTimeMs);
					firstSegTemplate = mMPDParseHelper->GetSegmentTemplateForVideo(period);
					if(firstSegTemplate && firstSegTemplate->HasSegmentTemplate())
					{
						break;
					}
					iter1++;
				}

				if(firstSegTemplate)
				{
					newStartSegment = (double)firstSegTemplate->GetStartNumber();
					if(firstSegTemplate->GetDuration() != 0)
					{
						double fragmentDuration = 0.0;
						uint32_t timescale = firstSegTemplate->GetTimescale();
						if (timescale != 0)
						{
							fragmentDuration = ((double)firstSegTemplate->GetDuration()) / timescale;
						}
						else
						{
							AAMPLOG_WARN("firstSegTemplate->GetTimescale() is zero, cannot compute fragmentDuration");
						}
						if (mMPDParseHelper->GetLiveTimeFragmentSync() && fragmentDuration != 0)
						{
							 newStartSegment += (long)((mMPDParseHelper->GetPeriodStartTime(0,mLastPlaylistDownloadTimeMs) - mAvailabilityStartTime) / fragmentDuration);
						}
						if (newStartSegment && mPrevStartTimeSeconds)
						{
							culled = (newStartSegment - mPrevStartTimeSeconds) * fragmentDuration;
							AAMPLOG_TRACE("StreamAbstractionAAMP_MPD:: post-refresh %fs before %f (%f)",  newStartTimeSeconds, mPrevStartTimeSeconds, culled);
						}
						else
						{
							AAMPLOG_WARN("StreamAbstractionAAMP_MPD: newStartTimeSeconds %f mPrevStartTimeSeconds %F", newStartSegment, mPrevStartTimeSeconds);
						}
					}  //CID:163916 - divide by zero
					if(newStartSegment && mPrevStartTimeSeconds && (mPrevStartTimeSeconds > newStartSegment))
					{
						culled = currFirstPeriodInfo.periodStartTime - aamp->mMPDPeriodsInfo.at(0).periodStartTime;
						AAMPLOG_WARN("StreamAbstractionAAMP_MPD:: discontinuity post-refresh %fs before %f (%f)" ,newStartTimeSeconds, mPrevStartTimeSeconds, culled);
					}
					else
					{
						mPrevStartTimeSeconds = newStartSegment;
					}
				}
				aamp->mMPDPeriodsInfo = currMPDPeriodDetails;
			}
		}
		else
		{
			ISegmentList *segmentList = pMediaStreamContext->representation->GetSegmentList();
			if (segmentList)
			{
				std::map<string,string> rawAttributes = segmentList->GetRawAttributes();
				if(rawAttributes.find("customlist") != rawAttributes.end())
				{
					//Updated logic for culling,
					vector<IPeriod*> periods =  mpd->GetPeriods();
					long duration = 0;
					long prevLastSegUrlOffset = 0;
					long newOffset = 0;
					bool offsetFound = false;
					std::string newMedia;
					for(int iPeriod = (int)periods.size() - 1 ; iPeriod >= 0; iPeriod--)
					{
						IPeriod* period = periods.at(iPeriod);
						vector<IAdaptationSet *> adaptationSets = period->GetAdaptationSets();
						if (adaptationSets.empty())
						{
							continue;
						}
						IAdaptationSet * adaptationSet = adaptationSets.at(0);
						if(adaptationSet == NULL)
						{
							AAMPLOG_WARN("adaptationSet is null");  //CID:80968 - Null Returns
							return culled;
						}
						vector<IRepresentation *> representations = adaptationSet->GetRepresentation();


						if(representations.empty())
						{
							continue;
						}

						IRepresentation* representation = representations.at(0);
						ISegmentList *segmentList = representation->GetSegmentList();

						if(!segmentList)
						{
							continue;
						}

						duration += segmentList->GetDuration();
						vector<ISegmentURL*> segUrls = segmentList->GetSegmentURLs();
						if(!segUrls.empty())
						{
							for(int iSegurl = (int)segUrls.size() - 1; iSegurl >= 0 && !offsetFound; iSegurl--)
							{
								std::string media = segUrls.at(iSegurl)->GetMediaURI();
								std::string offsetStr = segUrls.at(iSegurl)->GetRawAttributes().at("d");
								uint32_t offset = (uint32_t)stol(offsetStr);
								if(0 == newOffset)
								{
									newOffset = offset;
									newMedia = media;
								}
								if(0 == mPrevLastSegurlOffset && !offsetFound)
								{
									offsetFound = true;
									break;
								}
								else if(mPrevLastSegurlMedia == media)
								{
									offsetFound = true;
									prevLastSegUrlOffset += offset;
									break;
								}
								else
								{
									prevLastSegUrlOffset += offset;
								}
							}//End of segurl for loop
						}
					} //End of Period for loop
					long offsetDiff = 0;
					long currOffset = duration - prevLastSegUrlOffset;
					if(mPrevLastSegurlOffset)
					{
						long timescale = segmentList->GetTimescale();
						offsetDiff = mPrevLastSegurlOffset - currOffset;
						if(offsetDiff > 0)
						{
							culled = (double)offsetDiff / timescale;
						}
					}
					AAMPLOG_INFO("StreamAbstractionAAMP_MPD: PrevOffset %ld CurrentOffset %ld culled (%f)", mPrevLastSegurlOffset, currOffset, culled);
					mPrevLastSegurlOffset = duration - newOffset;
					mPrevLastSegurlMedia = std::move(newMedia);
				}
			}
			else
			{
				AAMPLOG_INFO("StreamAbstractionAAMP_MPD: NULL segmentTemplate and segmentList");
			}
		}
	}
	else
	{
		AAMPLOG_WARN("StreamAbstractionAAMP_MPD: NULL adaptationSet");
	}
	return culled;
}

/**
 * @brief Update culled and duration value from periodinfo
 */
void StreamAbstractionAAMP_MPD::UpdateCulledAndDurationFromPeriodInfo(std::vector<PeriodInfo> &currMPDPeriodDetails)
{
	IPeriod* firstPeriod = NULL;
	unsigned firstPeriodIdx = 0;
	unsigned numPeriods	=	 (unsigned)mMPDParseHelper->GetNumberOfPeriods();
	for (unsigned iPeriod = 0; iPeriod < numPeriods; iPeriod++)
	{
		if(!IsEmptyPeriod((int)iPeriod))
		{
			firstPeriod = mpd->GetPeriods().at(iPeriod);
			firstPeriodIdx = iPeriod;
			break;
		}
	}
	if(firstPeriod)
	{
		int lastPeriodIdx = (int)numPeriods - 1;
		for(int iPeriod = (int)numPeriods - 1 ; iPeriod >= 0; iPeriod--)
		{
			if(IsEmptyPeriod((int)iPeriod))
			{
				// Empty Period . Ignore processing, continue to next.
				continue;
			}
			else
			{
				lastPeriodIdx = iPeriod;
				break;
			}
		}
		double firstPeriodStart = mMPDParseHelper->GetPeriodStartTime(firstPeriodIdx,mLastPlaylistDownloadTimeMs);
		double availStartTime = mMPDParseHelper->GetAvailabilityStartTime();
		double lastPeriodStart = 0;
		if (firstPeriodIdx == lastPeriodIdx)
		{
			lastPeriodStart = firstPeriodStart;
		}
		else
		{
			// Expecting no delta between final period PTSOffset and segment start if
			// first and last periods are different.
			lastPeriodStart = mMPDParseHelper->GetPeriodStartTime(lastPeriodIdx,mLastPlaylistDownloadTimeMs);
		}
		double culled = firstPeriodStart - aamp->culledSeconds;
		if (culled != 0)
		{
			if(!aamp->IsLocalAAMPTsb())
			{
				aamp->culledSeconds = firstPeriodStart;
			}
			mCulledSeconds = firstPeriodStart;
		}

		aamp->mAbsoluteEndPosition = lastPeriodStart + (mMPDParseHelper->GetPeriodDuration(lastPeriodIdx,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB()) / 1000.00);

		if(aamp->mAbsoluteEndPosition < aamp->culledSeconds)
		{
			// Handling edge case just before dynamic => static transition.
			// This is an edge case where manifest is still dynamic,
			// Start time remains the same, but PTS offset is reset to segment start time.
			// Updating duration as culled + total duration as manifest is changing to VOD
			AAMPLOG_WARN("Duration is less than culled seconds, updating it wrt actual fragment duration");
			aamp->mAbsoluteEndPosition = 0;
			int iter = 0;
			while (iter < aamp->mMPDPeriodsInfo.size())
			{
				PeriodInfo periodInfo = currMPDPeriodDetails.at(iter);
				if(!IsEmptyPeriod(iter))
				{
					aamp->mAbsoluteEndPosition += (periodInfo.duration / 1000.0);
				}
				iter++;
			}
			aamp->mAbsoluteEndPosition += aamp->culledSeconds;
		}
		if(mLowLatencyMode)
		{
			// Logging the stream issue if the latency adjusted end position is less than publish time.
			double latencyAdjustedEndPosition = aamp->mAbsoluteEndPosition + GETCONFIGVALUE(eAAMPConfig_LLTargetLatency);
			if(latencyAdjustedEndPosition < mMPDParseHelper->GetPublishTime())
			{
				AAMPLOG_ERR("latencyAdjustedEnd %lf < publishTime %lf, Bug in the stream!!", aamp->mAbsoluteEndPosition, mMPDParseHelper->GetPublishTime());
			}
		}
		AAMPLOG_INFO("Culled seconds: %f, Updated culledSeconds: %lf AbsoluteEndPosition: %lf", culled, mCulledSeconds, aamp->mAbsoluteEndPosition);
	}
}

/**
 * @brief Fetch and inject initialization fragment for all available tracks
 */
void StreamAbstractionAAMP_MPD::FetchAndInjectInitFragments(bool discontinuity)
{
	for (const AampMediaType mediaType : mActiveTracks.Load())
	{
		if (!discontinuity)
		{
			mMediaStreamContext[mediaType]->profileChanged = true;
		}

		FetchAndInjectInitialization(mediaType,discontinuity);
	}
}

/**
 * @brief Fetch and inject initialization fragment for media type
 */
void StreamAbstractionAAMP_MPD::FetchAndInjectInitialization(int trackIdx, bool discontinuity)
{
		class MediaStreamContext *pMediaStreamContext = mMediaStreamContext[trackIdx].get();

		if(discontinuity && pMediaStreamContext->enabled)
		{
			pMediaStreamContext->discontinuity = discontinuity;
		}
		if(pMediaStreamContext->enabled && (pMediaStreamContext->profileChanged || pMediaStreamContext->discontinuity))
		{
			if (pMediaStreamContext->adaptationSet)
			{
				SegmentTemplates segmentTemplates(pMediaStreamContext->representation->GetSegmentTemplate(),
								pMediaStreamContext->adaptationSet->GetSegmentTemplate() );
				if( segmentTemplates.HasSegmentTemplate() )
				{
					std::string initialization = segmentTemplates.Getinitialization();
					if (!initialization.empty())
					{
						std::string media = segmentTemplates.Getmedia();
						pMediaStreamContext->fragmentDescriptor.nextfragmentTime = pMediaStreamContext->fragmentDescriptor.Time;
						pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number;
						if(!mIsFogTSB)
						{
							setNextobjectrequestUrl(std::move(media), &pMediaStreamContext->fragmentDescriptor, AampMediaType(pMediaStreamContext->type));
						}
						pMediaStreamContext->fragmentDescriptor.nextfragmentNum = pMediaStreamContext->fragmentDescriptor.Number+1;
						FetchFragment(pMediaStreamContext, std::move(initialization), 0.0, true, getCurlInstanceByMediaType(pMediaStreamContext->mediaType), false, pMediaStreamContext->discontinuity);
						pMediaStreamContext->discontinuity = false;
						pMediaStreamContext->profileChanged = false;
					}
					else
					{
						AAMPLOG_WARN("initialization  is null");  //CID:84853 ,86291- Null Return
						pMediaStreamContext->profileChanged = false;
					}
				}
				else
				{
					ISegmentBase *segmentBase = pMediaStreamContext->representation->GetSegmentBase();
					if (segmentBase)
					{
						pMediaStreamContext->fragmentOffset = 0;
						pMediaStreamContext->IDX.Clear();
						std::string range;
						std::string nextrange; //CMCD get the next range
						const IURLType *urlType = segmentBase->GetInitialization();
						if (urlType)
						{
							range = urlType->GetRange();
							nextrange =segmentBase->GetIndexRange();
						}
						else
						{
							range = segmentBase->GetIndexRange();
							uint64_t s1,s2;
							sscanf(range.c_str(), "%" PRIu64 "-%" PRIu64 "", &s1,&s2);
							char temp[MAX_RANGE_STRING_CHARS];
							snprintf( temp, sizeof(temp), "0-%" PRIu64 , s1-1 );
							range = temp;
						}
						std::string fragmentUrl;
						ConstructFragmentURL(fragmentUrl, &pMediaStreamContext->fragmentDescriptor, "", aamp->mConfig);

						// AAMP TSB paused: init goes to TSB only, no cache slot needed.
						if(aamp->IsLocalAAMPTsbPausedWithoutUnderflow() || pMediaStreamContext->WaitForFreeFragmentAvailable(0))
						{
							if(!nextrange.empty())
							{
								setNextRangeRequest(fragmentUrl, std::move(nextrange), (&pMediaStreamContext->fragmentDescriptor)->Bandwidth, AampMediaType(pMediaStreamContext->type));
							}
							if (!FetchFragment(pMediaStreamContext, fragmentUrl, 0.0, true, getCurlInstanceByMediaType(pMediaStreamContext->mediaType), false, pMediaStreamContext->discontinuity, 0, pMediaStreamContext->fragmentDescriptor.TimeScale, std::move(range)))
							{
								AAMPLOG_TRACE("StreamAbstractionAAMP_MPD: did not cache fragmentUrl %s fragmentTime %f", fragmentUrl.c_str(), pMediaStreamContext->fragmentTime);
							}
						}
						// Consume profile change once SegmentBase init handling has run,
						// even when the free-fragment wait fails, to avoid re-trigger loops.
						pMediaStreamContext->profileChanged = false;
					}
					else
					{
						ISegmentList *segmentList = pMediaStreamContext->representation->GetSegmentList();
						if (segmentList)
						{
							const IURLType *urlType = segmentList->GetInitialization();
							if( !urlType )
							{
								segmentList = pMediaStreamContext->adaptationSet->GetSegmentList();
								urlType = segmentList->GetInitialization();
								if( !urlType )
								{
									AAMPLOG_WARN("initialization is null");
									return;
								}
							}
							std::string initialization = urlType->GetSourceURL();
							if (!initialization.empty())
							{
								/*
								 * This block is added to download the initialization tracks in parallel
								 * to reduce the tune time, especially when using DRM.
								 * Moving the fragment download of first AAMPTRACK to separate thread
								 */
									const std::vector<ISegmentURL*> segmentURLs = segmentList->GetSegmentURLs();
									ISegmentURL* nextsegmentURL = segmentURLs.at(pMediaStreamContext->fragmentIndex);
									pMediaStreamContext->fragmentDescriptor.nextfragmentTime = pMediaStreamContext->fragmentDescriptor.Time;
									if(nextsegmentURL != NULL && (mIsFogTSB != true))
									{
										setNextobjectrequestUrl(nextsegmentURL->GetMediaURI(),&pMediaStreamContext->fragmentDescriptor,AampMediaType(pMediaStreamContext->type));
									}
									FetchFragment(pMediaStreamContext, std::move(initialization), 0.0, true, getCurlInstanceByMediaType(pMediaStreamContext->mediaType), false, pMediaStreamContext->discontinuity);
									pMediaStreamContext->discontinuity = false;
									pMediaStreamContext->profileChanged = false;
							}
							else
							{
								string range;
								string nextrange;
#ifdef LIBDASH_SEGMENTLIST_GET_INIT_SUPPORT
								const ISegmentURL *segmentURL = NULL;
								segmentURL = segmentList->Getinitialization();

								if (segmentURL)
								{
									range = segmentURL->GetMediaRange();
								}
#else
								const std::vector<ISegmentURL*> segmentURLs = segmentList->GetSegmentURLs();
								ISegmentURL *nextsegurl = segmentURLs.at(pMediaStreamContext->fragmentIndex);
								if (segmentURLs.size() > 0)
								{
									ISegmentURL *firstSegmentURL = segmentURLs.at(0);
									int start, fin;
									if(firstSegmentURL != NULL)
									{
										const char *firstSegmentRange = firstSegmentURL->GetMediaRange().c_str();
										AAMPLOG_INFO("firstSegmentRange %s [%s]",
												GetMediaTypeName(pMediaStreamContext->mediaType), firstSegmentRange);
										if (sscanf(firstSegmentRange, "%d-%d", &start, &fin) == 2)
										{
											if (start > 1)
											{
												char range_c[MAX_RANGE_STRING_CHARS];
												snprintf(range_c, sizeof(range_c), "%d-%d", 0, start - 1);
												range = range_c;
											}
											else
											{
												AAMPLOG_WARN("StreamAbstractionAAMP_MPD: segmentList - cannot determine range for Initialization - first segment start %d",
														start);
											}
										}
									}
									else
									{
										AAMPLOG_WARN("firstSegmentURL is null");  //CID:80649 - Null Returns
									}
								}
#endif
								if (!range.empty())
								{
									std::string fragmentUrl;
									ConstructFragmentURL(fragmentUrl, &pMediaStreamContext->fragmentDescriptor, "", aamp->mConfig);

									AAMPLOG_INFO("%s [%s]", GetMediaTypeName(pMediaStreamContext->mediaType),
											range.c_str());

									// AAMP TSB paused: init goes to TSB only, no cache slot needed.
									if(aamp->IsLocalAAMPTsbPausedWithoutUnderflow() || pMediaStreamContext->WaitForFreeFragmentAvailable(0))
									{
										if(nextsegurl != NULL && (mIsFogTSB != true))
										{
											setNextobjectrequestUrl(nextsegurl->GetMediaURI(),&pMediaStreamContext->fragmentDescriptor,AampMediaType(pMediaStreamContext->type));
										}
										if(!FetchFragment(pMediaStreamContext, fragmentUrl, 0.0, true, getCurlInstanceByMediaType(pMediaStreamContext->mediaType), false, pMediaStreamContext->discontinuity, 0, pMediaStreamContext->fragmentDescriptor.TimeScale, std::move(range)))
										{
											AAMPLOG_TRACE("StreamAbstractionAAMP_MPD: did not cache fragmentUrl %s fragmentTime %f", fragmentUrl.c_str(), pMediaStreamContext->fragmentTime);
										}
									}
									// Consume profile change once SegmentList init handling has run,
									// even when the free-fragment wait fails, to avoid re-trigger loops.
									pMediaStreamContext->profileChanged = false;
								}
								else
								{
									AAMPLOG_WARN("StreamAbstractionAAMP_MPD: segmentList - empty range string for Initialization");
								}
							}
						}
						else
						{
							if( pMediaStreamContext->mediaType == eMEDIATYPE_SUBTITLE )
							{
								FetchFragment(pMediaStreamContext, "", 0.0, true, getCurlInstanceByMediaType(pMediaStreamContext->mediaType), false, pMediaStreamContext->discontinuity);
								pMediaStreamContext->discontinuity = false;
								pMediaStreamContext->profileChanged = false;
							}
							else
							{ // note: this risks flooding logs, as will get called repeatedly
								AAMPLOG_ERR("not-yet-supported mpd format");
							}
						}
					}
				}
			}
		}
}


/**
 * @brief Check if current period is clear
 * @retval true if clear period
 */
bool StreamAbstractionAAMP_MPD::CheckForInitalClearPeriod()
{
	bool ret = true;
	for (const AampMediaType mediaType : mActiveTracks.Load())
	{
		auto adaptSet = mMediaStreamContext[mediaType]->adaptationSet;
		if( adaptSet )
		{
			vector<IDescriptor*> contentProt = mMPDParseHelper->GetContentProtection(adaptSet);
			if(0 != contentProt.size())
			{
				ret = false;
				break;
			}
		}
	}
	if(ret)
	{
		AAMPLOG_WARN("Initial period is clear period, trying work around");
	}
	return ret;
}

/**
 * @brief Push encrypted headers if available
 * return true for a successful encrypted init fragment push
 */
void StreamAbstractionAAMP_MPD::PushEncryptedHeaders(std::map<int, std::string>& mappedHeaders)
{
	std::vector<std::shared_future<void>> futures;
	for (const auto& [track, header] : mappedHeaders)
	{
		if (track < 0 || track >= AAMP_TRACK_COUNT)
		{
			AAMPLOG_ERR("Invalid encrypted header track %d", track);
			continue;
		}
		AAMPLOG_DEBUG("Marking track %d encrypted before encrypted header injection", track);
		aamp->SetTrackEncrypted(static_cast<AampMediaType>(track), true);
		// L1 invokes this before track initialization; avoid dereferencing an unavailable media context.
		if (!mActiveTracks.Load().Contains(static_cast<AampMediaType>(track)) || mMediaStreamContext[track] == nullptr)
		{
			AAMPLOG_ERR("No media stream context for encrypted header track %d", track);
			continue;
		}
		if (ISCONFIGSET(eAAMPConfig_DashParallelFragDownload))
		{
			// Download the video, audio & subtitle fragments in a separate parallel thread.
			AAMPLOG_DEBUG("Submitting job for init encrypted header track %d", track);
			auto dashWorkerJob = std::make_shared<AampDashWorkerJob>([this, trackCopy = track, headerCopy = header]() { CacheEncryptedHeader(trackCopy, headerCopy); });
			auto future = aamp->GetAampTrackWorkerManager()->SubmitJob(static_cast<AampMediaType>(track), dashWorkerJob);
			futures.push_back(std::move(future));
		}
		else
		{
			AAMPLOG_INFO("Track %d worker not available, caching init encrypted header sequentially", track);
			CacheEncryptedHeader(track, header);
		}
	}
	// Wait for all submitted jobs to complete
	for (auto& f : futures)
	{
		try
		{
			f.get();
		}
		catch (const std::exception& e)
		{
			AAMPLOG_ERR("Exception while waiting for encrypted header job: %s", e.what());
		}
	}
}

void StreamAbstractionAAMP_MPD::CacheEncryptedHeader(int trackIdx, std::string headerUrl)
{
	//update the next segment for download
	//aamp->mCMCDCollector->CMCDSetNextObjectRequest( fragmentUrl , (long long)fragmentDescriptor->Number,
	//		fragmentDescriptor->Bandwidth,(AampMediaType)i);
	if (mMediaStreamContext[trackIdx]->WaitForFreeFragmentAvailable())
	{
		AAMPLOG_WARN("Pushing encrypted header for %s fragmentUrl %s", GetMediaTypeName(AampMediaType(trackIdx)), headerUrl.c_str());
		bool temp = false;
		try
		{
			DownloadInfoPtr downloadInfo = std::make_shared<DownloadInfo>();
			downloadInfo->absolutePosition = 0;
			downloadInfo->isInitSegment = true;
			downloadInfo->ptsOffset = 0;
			/* Stamp the download descriptor with the originating track type so that
			 * downstream consumers (DRM context, segment parser) can associate the
			 * fetched buffer with the correct media type.
			 * When UseMp4Demux is active the encrypted init segment must be fetched
			 * through DownloadFragment rather than CacheFragment: DownloadFragment
			 * owns its own curl connection slot (identified by curlInstance, which is
			 * offset from eCURLINSTANCE_VIDEO by the track's media-type ordinal so
			 * each track uses a dedicated slot), and it delivers the raw MP4 init box
			 * directly to the demuxer.  OnFragmentDownloadComplete is then called to
			 * drive any post-download bookkeeping (profile/discontinuity reset, etc.).
			 * Without UseMp4Demux the legacy CacheFragment path is taken instead. */
			downloadInfo->mediaType = static_cast<AampMediaType>(trackIdx);
			if(ISCONFIGSET(eAAMPConfig_UseMp4Demux))
			{
				downloadInfo->curlInstance = static_cast<AampCurlInstance>(eCURLINSTANCE_VIDEO + mMediaStreamContext[trackIdx]->mediaType);
				downloadInfo->uriList[0] = URIInfo(headerUrl);
				temp = mMediaStreamContext[trackIdx]->DownloadFragment(downloadInfo);
				this->OnFragmentDownloadComplete(temp, downloadInfo);
			}
			else
			{
				mMediaStreamContext[trackIdx]->mActiveDownloadInfo = std::move(downloadInfo);
				temp =  mMediaStreamContext[trackIdx]->CacheFragment(headerUrl, (eCURLINSTANCE_VIDEO + mMediaStreamContext[trackIdx]->mediaType), mMediaStreamContext[trackIdx]->fragmentTime, 0.0, NULL, true, false, false, 0);
			}
		}
		catch(const std::regex_error& e)
		{
			AAMPLOG_ERR("regex exception in Calling CacheFragment: %s", e.what());
		}
		catch (...)
		{
			AAMPLOG_ERR("unknown exception calling CacheFragment");
		}
		mMediaStreamContext[trackIdx]->mActiveDownloadInfo = nullptr;
		if(!temp)
		{
			AAMPLOG_TRACE("StreamAbstractionAAMP_MPD: did not cache fragmentUrl %s fragmentTime %f", headerUrl.c_str(), mMediaStreamContext[trackIdx]->fragmentTime); //CID:84438 - checked return
		}
	}
}

/**
 * @brief Push encrypted headers if available
 * return true for a successful encrypted init fragment push
 */
bool StreamAbstractionAAMP_MPD::GetEncryptedHeaders(std::map<int, std::string>& mappedHeaders)
{
	bool ret = false;
	//Find the first period with contentProtection
	size_t numPeriods = mMPDParseHelper->GetNumberOfPeriods();  //CID:96576 - Removed the  headerCount variable which is initialized but not used
	for (const AampMediaType mediaType : mActiveTracks.Load().Reversed())
	{
		bool encryptionFound = false;
		unsigned iPeriod = 0;
		while(iPeriod < numPeriods && !encryptionFound)
		{
			IPeriod *period = mpd->GetPeriods().at(iPeriod);
			if(period != NULL)
			{
				size_t numAdaptationSets = period->GetAdaptationSets().size();
				for(unsigned iAdaptationSet = 0; iAdaptationSet < numAdaptationSets && !encryptionFound; iAdaptationSet++)
				{
					IAdaptationSet *adaptationSet = period->GetAdaptationSets().at(iAdaptationSet);
					if(adaptationSet != NULL)
					{
						if (mMPDParseHelper->IsContentType(adaptationSet, mediaType))
						{
							vector<IDescriptor*> contentProt = mMPDParseHelper->GetContentProtection(adaptationSet);
							if(0 == contentProt.size())
							{
								continue;
							}
							else
							{
								IRepresentation *representation = NULL;
								size_t representationIndex = 0;
								if(mediaType == eMEDIATYPE_VIDEO)
								{
									size_t representationCount = adaptationSet->GetRepresentation().size();
									if(adaptationSet->GetRepresentation().at(representationIndex)->GetBandwidth() > adaptationSet->GetRepresentation().at(representationCount - 1)->GetBandwidth())
									{
										representationIndex = representationCount - 1;
									}
								}
								else if (mAudioType != FORMAT_UNKNOWN)
								{
									StreamOutputFormat selectedAudioType = FORMAT_UNKNOWN;
									uint32_t selectedRepBandwidth = 0;
									bool disableEC3 = ISCONFIGSET(eAAMPConfig_DisableEC3);
									// if EC3 disabled, implicitly disable ATMOS
									bool disableATMOS = (disableEC3) ? true : ISCONFIGSET(eAAMPConfig_DisableATMOS);
									bool disableAC3 = ISCONFIGSET(eAAMPConfig_DisableAC3);
									bool disableAC4 = ISCONFIGSET(eAAMPConfig_DisableAC4);
									bool disabled = false;
									representationIndex = GetDesiredCodecIndex(adaptationSet, selectedAudioType, selectedRepBandwidth,disableEC3 , disableATMOS, disableAC4, disableAC3, disabled);
									if(selectedAudioType != mAudioType)
									{
										continue;
									}
									AAMPLOG_WARN("Audio type %d", selectedAudioType);
								}
								else
								{
									AAMPLOG_WARN("Audio type FORMAT_UNKNOWN");
								}
								representation = adaptationSet->GetRepresentation().at(representationIndex);

								SegmentTemplates segmentTemplates(representation->GetSegmentTemplate(), adaptationSet->GetSegmentTemplate());
								if(segmentTemplates.HasSegmentTemplate())
								{
									std::string initialization = segmentTemplates.Getinitialization();
									if (!initialization.empty())
									{
										std::string fragmentUrl;
										FragmentDescriptor *fragmentDescriptor = new FragmentDescriptor();

										fragmentDescriptor->bUseMatchingBaseUrl	=	ISCONFIGSET(eAAMPConfig_MatchBaseUrl);
										if (AdState::IN_ADBREAK_AD_PLAYING == mCdaiObject->mAdState)
										{
											// For AD playback, replace with source manifest url, as we are parsing source manifest for init header
											fragmentDescriptor->manifestUrl = aamp->GetManifestUrl();
										}
										else
										{
											fragmentDescriptor->manifestUrl = PrimaryMediaStreamContext()->fragmentDescriptor.manifestUrl;
										}

										QueueContentProtection(period, iAdaptationSet, mediaType);

										fragmentDescriptor->Bandwidth = representation->GetBandwidth();

										fragmentDescriptor->ClearMatchingBaseUrl();
										fragmentDescriptor->AppendMatchingBaseUrl(&mpd->GetBaseUrls());
										fragmentDescriptor->AppendMatchingBaseUrl(&period->GetBaseURLs());
										fragmentDescriptor->AppendMatchingBaseUrl(&adaptationSet->GetBaseURLs());
										fragmentDescriptor->AppendMatchingBaseUrl(&representation->GetBaseURLs());

										fragmentDescriptor->RepresentationID.assign(representation->GetId());
										 FragmentDescriptor *fragmentDescriptorCMCD(fragmentDescriptor);
										ConstructFragmentURL(fragmentUrl,fragmentDescriptorCMCD , std::move(initialization), aamp->mConfig);

										mappedHeaders[mediaType] = std::move(fragmentUrl);

										SAFE_DELETE(fragmentDescriptor);
										ret = true;
										encryptionFound = true;
									}
								}
							}
						}
					}
					else
					{
						AAMPLOG_WARN("adaptationSet is null");  //CID:84361 - Null Returns
					}
				}
			}
			else
			{
				AAMPLOG_WARN("period    is null");  //CID:86137 - Null Returns
			}
			iPeriod++;
		}
	}
	return ret;
}

/**
 * @brief Find subtitle adaptationSet if available. This function assumes that
 * all subtitle adaptation sets use the same mimeType/codec and there are
 * no significant differences in the header fragments, so it looks only for the
 * first, not the one that gets selected according to configured language
 * or other criteria.
 * return true for a successful subtitle media header push
 */
bool StreamAbstractionAAMP_MPD::ExtractAndAddSubtitleMediaHeader()
{
	bool ret = false;
	bool subtitleFound = false;

	for (auto &period: mpd->GetPeriods())
	{
		if(period != nullptr)
		{
			for(auto &adaptationSet: period->GetAdaptationSets())
			{
				if(adaptationSet != nullptr)
				{
					if (mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_SUBTITLE ))
					{
						size_t representationIndex = 0;
						PeriodElement periodElement(adaptationSet, NULL);
						std::string subtitleMimeType = periodElement.GetMimeType();

						IRepresentation *representation = adaptationSet->GetRepresentation().at(representationIndex);
						SegmentTemplates segmentTemplates(representation->GetSegmentTemplate(), adaptationSet->GetSegmentTemplate());
						if( subtitleMimeType.empty() )
						{
							AAMPLOG_MIL("eMEDIATYPE_SUBTITLE:subtitleMimeType is empty. Try getting it from representation");
							PeriodElement periodElement(adaptationSet, representation);
							subtitleMimeType = periodElement.GetMimeType();
						}
						AAMPLOG_MIL("eMEDIATYPE_SUBTITLE:subtitleMimeType = %s", subtitleMimeType.c_str());

						if(segmentTemplates.HasSegmentTemplate())
						{
							std::string initialization = segmentTemplates.Getinitialization();
							if (!initialization.empty())
							{
								std::string fragmentUrl;
								FragmentDescriptor *fragmentDescriptor = new FragmentDescriptor();
								auto subtitleHeader = std::make_shared<AampStreamSinkManager::MediaHeader>();

								fragmentDescriptor->bUseMatchingBaseUrl = ISCONFIGSET(eAAMPConfig_MatchBaseUrl);
								fragmentDescriptor->manifestUrl = PrimaryMediaStreamContext()->fragmentDescriptor.manifestUrl;
								fragmentDescriptor->Bandwidth = representation->GetBandwidth();
								fragmentDescriptor->ClearMatchingBaseUrl();
								fragmentDescriptor->AppendMatchingBaseUrl(&mpd->GetBaseUrls());
								fragmentDescriptor->AppendMatchingBaseUrl(&period->GetBaseURLs());
								fragmentDescriptor->AppendMatchingBaseUrl(&adaptationSet->GetBaseURLs());
								fragmentDescriptor->AppendMatchingBaseUrl(&representation->GetBaseURLs());
								fragmentDescriptor->RepresentationID.assign(representation->GetId());
								FragmentDescriptor *fragmentDescriptorCMCD(fragmentDescriptor);

								ConstructFragmentURL(fragmentUrl,fragmentDescriptorCMCD , std::move(initialization), aamp->mConfig);
								AAMPLOG_MIL("[SUBTITLE]: mimeType:%s, init url %s", subtitleMimeType.c_str(), fragmentUrl.c_str());
								subtitleHeader->url = std::move(fragmentUrl);
								subtitleHeader->mimeType =  std::move(subtitleMimeType);
								AampStreamSinkManager::GetInstance().AddMediaHeader(eMEDIATYPE_SUBTITLE, std::move(subtitleHeader));
								AAMPLOG_MIL("Saved subtitleHeader");
								ret = true;
								SAFE_DELETE(fragmentDescriptor);
								subtitleFound = true;
								break;
							}
						}
					}
				}
				else
				{
					AAMPLOG_WARN("adaptationSet is null");  //CID:84361 - Null Returns
				}
			}
		}
		else
		{
			AAMPLOG_WARN("period    is null");  //CID:86137 - Null Returns
		}
		if(subtitleFound)
		{
			break;
		}
	}
	return ret;
}


/**
 * @fn AdvanceTrack
 * @brief Fetches and caches audio fragment parallelly for video fragment.
 * @param[in] trackIdx - track index
 * @param[in] trickPlay - flag indicates if its trickplay
 * @param[in, out] delta - delta for skipping fragments
 * @return void
 */
void StreamAbstractionAAMP_MPD::AdvanceTrack(int trackIdx, bool trickPlay, double &delta)
{
	UsingPlayerId playerId(aamp->mPlayerId);
	class MediaStreamContext *pMediaStreamContext = mMediaStreamContext[trackIdx].get();
	int vodTrickplayFPS = GETCONFIGVALUE(eAAMPConfig_VODTrickPlayFPS);

	if (pMediaStreamContext->adaptationSet)
	{
		if (!pMediaStreamContext->eos)
		{
			if (trickPlay && pMediaStreamContext->mDownloadedFragment.capacity() == 0 && !pMediaStreamContext->freshManifest)
			{
				double skipTime = 0;
				skipTime = delta;
				// When player started in trickplay rate during player switching, make sure that we are showing at least one frame (mainly to avoid cases where trickplay rate is so high that an ad could get skipped completely)
				// TODO: Check for this condition?? delta is always zero from FetcherLoop
				if (aamp->playerStartedWithTrickPlay)
				{
					AAMPLOG_WARN("Played switched in trickplay, delta set to zero");
					skipTime = 0;
					aamp->playerStartedWithTrickPlay = false;
				}
				else if ((mPlayRate > AAMP_RATE_PAUSE && skipTime <= 0) || (mPlayRate < AAMP_RATE_PAUSE && skipTime >= 0))
				{
					skipTime = mPlayRate / vodTrickplayFPS;
				}
				double currFragTime = pMediaStreamContext->fragmentTime;
				skipTime = SkipFragments(pMediaStreamContext, skipTime);
				if (pMediaStreamContext->eos)
				{
					// If we reached end of period, only the remaining delta should be skipped in new period
					// Otherwise we should skip based on formula rate/fps. This will also avoid any issues due to floating precision
					delta = skipTime;
				}
				else
				{
					delta = 0;
				}
				mBasePeriodOffset += (pMediaStreamContext->fragmentTime - currFragTime);
			}

			if (PushNextFragment(pMediaStreamContext, getCurlInstanceByMediaType(static_cast<AampMediaType>(trackIdx))))
			{
				AAMPLOG_TRACE("StreamAbstractionAAMP_MPD::Advancing track downloads" );
			}
			else if (pMediaStreamContext->eos == true && mIsLiveManifest && trackIdx == eMEDIATYPE_VIDEO && !(ISCONFIGSET(eAAMPConfig_InterruptHandling) && mIsFogTSB))
			{
				pMediaStreamContext->GetContext()->CheckForPlaybackStall(false);
			}
			// Determining the current position within the period by calculating the difference between
			// the fragmentTime and the periodStartOffset (both in absolute terms).
			// If this difference exceeds the total duration of the ad, the period is considered to have ended.
			if (AdState::IN_ADBREAK_AD_PLAYING == mCdaiObject->mAdState && mPlayRate > AAMP_RATE_PAUSE && !(pMediaStreamContext->eos) && mCdaiObject->CheckForAdTerminate(pMediaStreamContext->fragmentTime - pMediaStreamContext->periodStartOffset))
			{
				// Ensuring that Ad playback doesn't go beyond Adbreak
				AAMPLOG_WARN("[CDAI] Track[%d] Adbreak ended early. Terminating Ad playback. fragmentTime[%lf] periodStartOffset[%lf]",
							 trackIdx, pMediaStreamContext->fragmentTime, pMediaStreamContext->periodStartOffset);
				pMediaStreamContext->eos = true;
			}
		}
		else
		{
			AAMPLOG_TRACE("Track %s is EOS, not pushing next fragment", GetMediaTypeName((AampMediaType) trackIdx));
		}
	}
	else
	{
		AAMPLOG_ERR("AdaptationSet is NULL for %s", GetMediaTypeName((AampMediaType) trackIdx));
	}
}

void StreamAbstractionAAMP_MPD::GetStartAndDurationForPtsRestamping(AampTime &start, AampTime &duration)
{
	AampTime videoStart {0};
	AampTime audioStart {0};
	AampTime audioDuration {0};
	AampTime videoDuration {0};

	IPeriod *period = mCurrentPeriod;

	if (mMediaStreamContext[eMEDIATYPE_AUDIO])
	{
		mMPDParseHelper->GetStartAndDurationFromTimeline(period, mMediaStreamContext[eMEDIATYPE_AUDIO]->representationIndex,
														 mMediaStreamContext[eMEDIATYPE_AUDIO]->adaptationSetIdx, audioStart, audioDuration);
	}
	else
	{
		AAMPLOG_WARN("Cannot get details for AUDIO");
	}
	if (mMediaStreamContext[eMEDIATYPE_VIDEO])
	{
		mMPDParseHelper->GetStartAndDurationFromTimeline(period, mMediaStreamContext[eMEDIATYPE_VIDEO]->representationIndex,
														 mMediaStreamContext[eMEDIATYPE_VIDEO]->adaptationSetIdx, videoStart, videoDuration);
	}
	else
	{
		AAMPLOG_WARN("Cannot get details for VIDEO");
	}

	start = std::min(audioStart, videoStart);

	AAMPLOG_INFO("Idx %d Id %s aDur %f vDur %f aStart %f vStart %f",
				 mCurrentPeriodIdx, period->GetId().c_str(), audioDuration.inSeconds(), videoDuration.inSeconds(), audioStart.inSeconds(), videoStart.inSeconds());

	/* Should get here last manifest update before a period change
	 * On live manifests the duration of the current period can be increasing as more segments
	 * added to the timeline. We need the final duration of that period
	 */
	if ((audioDuration != 0.0) && (videoDuration != 0.0))
	{
		// for cases where 2 tracks have slightly different durations, take the maximum to avoid injecting overlapping media
		duration = std::max(audioDuration, videoDuration);
		mAudioSurplus = 0;
		mVideoSurplus = 0;
		if(audioStart == videoStart)
		{
			if(audioDuration > videoDuration)
			{
				mAudioSurplus = audioDuration - videoDuration;
				mVideoSurplus = 0;
			}
			else if(videoDuration > audioDuration)
			{
				mVideoSurplus = videoDuration - audioDuration;
				mAudioSurplus = 0;
			}
		}
	}
	else
	{
		// cannot get duration from timeline so use another algorithm
		duration = CONVERT_MS_TO_SEC(mMPDParseHelper->GetPeriodDuration(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs, false, aamp->IsUninterruptedTSB()));
		AAMPLOG_INFO("Idx %d Id %s duration %f", mCurrentPeriodIdx, period->GetId().c_str(), duration.inSeconds());
	}
}

/**
 * @brief Calculate PTS offset value at the start of each period.
 */
void StreamAbstractionAAMP_MPD::UpdatePtsOffset(bool isNewPeriod)
{
	AampTime timelineStart;
	AampTime duration;

	if (!mCurrentPeriod)
	{
		AAMPLOG_ERR("No current period");
		return;
	}

	IPeriod *period = mCurrentPeriod;
	GetStartAndDurationForPtsRestamping(timelineStart, duration);

	if (isNewPeriod)
	{

		if (mShortAdOffsetCalc && mMediaStreamContext[eMEDIATYPE_VIDEO])
		{
			/* This is for the case of a short ad that is not as long as the base period which
			 * it replaces. The ad has been 'played' and now we need to return and play out the remaining
			 * segments in the base period
			 */
			mShortAdOffsetCalc = false;
			// When not using AAMP TSB, mMediaStreamContext[eMEDIATYPE_AUDIO] is null when using trick modes.
			double audioStart = 0.0;
			if (mMediaStreamContext[eMEDIATYPE_AUDIO])
			{
				audioStart = mMediaStreamContext[eMEDIATYPE_AUDIO]->fragmentDescriptor.Time /
							 mMediaStreamContext[eMEDIATYPE_AUDIO]->fragmentDescriptor.TimeScale;
			}
			double videoStart = mMediaStreamContext[eMEDIATYPE_VIDEO]->fragmentDescriptor.Time /
								mMediaStreamContext[eMEDIATYPE_VIDEO]->fragmentDescriptor.TimeScale;

			AampTime newStart = std::max(audioStart, videoStart);

			mNextPts += timelineStart - newStart;
			AAMPLOG_INFO("newStart %f timelineStart %f", newStart.inSeconds(), timelineStart.inSeconds());
		}
		mPTSOffset += mNextPts - timelineStart;

		AAMPLOG_INFO("Idx %d Id %s mPTSOffsetSec %f mNextPts %f timelineStartSec %f",
					mCurrentPeriodIdx, period->GetId().c_str(), mPTSOffset.inSeconds(), mNextPts.inSeconds(), timelineStart.inSeconds());
	}

	mNextPts = duration + timelineStart;
}

void StreamAbstractionAAMP_MPD::RestorePtsOffsetCalculation(void)
{
	AampTime timelineStart;
	AampTime duration;

	// This variable still contains the period of the ad that failed
	IPeriod *period = mCurrentPeriod;
	GetStartAndDurationForPtsRestamping(timelineStart, duration);

	AAMPLOG_INFO("Idx %d Id %s restoring mNextPts from %f to %f",
				mCurrentPeriodIdx, period->GetId().c_str(), mNextPts.inSeconds(), (mNextPts.inSeconds() - duration.inSeconds()));
	mNextPts -= duration;
}

/*
 * @brief Adjust PTS offset calculation when an ad break is skipped due to program immediate resumption signal
 * This is to ensure that the content fragments are played with correct PTS values
 *
 */
void StreamAbstractionAAMP_MPD::AdjustPtsOffsetAfterAdCancellation(void)
{
	// Reset the mNextPts first to current ad start
	RestorePtsOffsetCalculation();
	AampTime periodStartTime = mCdaiObject->mAdBreaks[mBasePeriodId].mAbsoluteAdBreakStartTime + (mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).basePeriodOffset / 1000.0);

	// Calculate the difference between the current fragment time and the ad break start time for both audio and video tracks.
	// Take the maximum of the two differences to ensure that we are correctly aligned with the ad break start time.
	AampTime audioDifference = mMediaStreamContext[eMEDIATYPE_AUDIO]->fragmentTime - periodStartTime;
	AampTime videoDifference = mMediaStreamContext[eMEDIATYPE_VIDEO]->fragmentTime - periodStartTime;

	AampTime duration = std::max(audioDifference, videoDifference);

	AAMPLOG_INFO("Idx %d Id %s Adjusting mNextPts from %f to %f",
				 mCurrentPeriodIdx, mCurrentPeriod->GetId().c_str(), mNextPts.inSeconds(), (mNextPts.inSeconds() + duration.inSeconds()));
	mNextPts += duration;
}

/**
 * @fn CheckEndOfStream
 *
 * @param[in] waitForAdBreakCatchup flag
 * @return bool - true if end of stream reached, false otherwise
 */
bool StreamAbstractionAAMP_MPD::CheckEndOfStream(bool waitForAdBreakCatchup)
{
	bool ret = false;
	if ((mPlayRate < AAMP_NORMAL_PLAY_RATE && mIterPeriodIndex < 0) || (mPlayRate > AAMP_NORMAL_PLAY_RATE && mIterPeriodIndex >= mNumberOfPeriods) || (!mIsLiveManifest && waitForAdBreakCatchup != true))
	{
		// During rewind, due to miscalculations in fragmentTime, we could end up exiting collector loop without pushing EOS
		// For the time being, will check additionally here to push EOS
		if ((mPlayRate < AAMP_NORMAL_PLAY_RATE && mIterPeriodIndex < 0) &&
			(!mMediaStreamContext[eMEDIATYPE_VIDEO]->eosReached))
		{
			AAMPLOG_INFO("EOS Reached. mPlayRate=%f mIterPeriodIndex=%d", mPlayRate, mIterPeriodIndex);
			auto dashWorkerJob = std::make_shared<AampDashWorkerJob>([this]() {
				mMediaStreamContext[eMEDIATYPE_VIDEO]->eosReached = true;
				mMediaStreamContext[eMEDIATYPE_VIDEO]->AbortWaitForCachedAndFreeFragment(false);
				AAMPLOG_INFO("Video EOS Marked after checking EOS on manifest");
			});
			if(ISCONFIGSET(eAAMPConfig_DashParallelFragDownload))
			{
				aamp->GetAampTrackWorkerManager()->SubmitJob(eMEDIATYPE_VIDEO , dashWorkerJob);
			}
			else
			{
				dashWorkerJob->Execute();
			}
		}
		ret = true;
	}
	return ret;
}

/**
 * @fn SelectSourceOrAdPeriod
 *
 * @param[in,out] periodChanged flag
 * @param[in,out] mpdChanged flag
 * @param[in,out] AdStateChanged flag
 * @param[in,out] waitForAdBreakCatchup flag
 * @param[in,out] requireStreamSelection flag
 * @param[in,out] currentPeriodId string
 * @return bool - true if new period selected, false otherwise
 */
bool StreamAbstractionAAMP_MPD::SelectSourceOrAdPeriod(bool &periodChanged, bool &mpdChanged, bool &adStateChanged, bool &waitForAdBreakCatchup, bool &requireStreamSelection, std::string &currentPeriodId)
{
	bool ret = false;
	waitForAdBreakCatchup = false; // reset this flag
	while ((mIterPeriodIndex < mNumberOfPeriods) && (mIterPeriodIndex >= 0) && !ret) // CID:95090 - No effect
	{
		periodChanged = (mIterPeriodIndex != mCurrentPeriodIdx) || (mBasePeriodId != mpd->GetPeriods().at(mCurrentPeriodIdx)->GetId());
		if (periodChanged || adStateChanged || mpdChanged)
		{
			requireStreamSelection = false;
			if (mpdChanged)
			{
				// After waitForAdBreakCatchup, this mpdChanged flag will be set to true.
				// So, we need to check the period change again.
				mpdChanged = false;
			}
			if (periodChanged)
			{
				IPeriod *newPeriod = mpd->GetPeriods().at(mIterPeriodIndex);
				AAMPLOG_MIL("Period(%s - %d/%d) Offset[%lf] IsLive(%d) IsCdvr(%d)", mBasePeriodId.c_str(), mCurrentPeriodIdx, mNumberOfPeriods, mBasePeriodOffset, mIsLiveStream, aamp->IsInProgressCDVR());
				vector<IAdaptationSet *> adaptationSets = newPeriod->GetAdaptationSets();
				int adaptationSetCount = (int)adaptationSets.size();
				// skip tiny periods (used for audio codec changes) as workaround for soc-specific issue
				if (0 == adaptationSetCount || (IsEmptyPeriod(mIterPeriodIndex)) ||
					(mMPDParseHelper->GetPeriodDuration(mIterPeriodIndex, mLastPlaylistDownloadTimeMs, ShouldCheckOnlyIframeAdaptation(), aamp->IsUninterruptedTSB()) < THRESHOLD_TOIGNORE_TINYPERIOD))
				{
					/*To Handle non fog scenarios where empty periods are
					* present after mpd update causing issues
					*/
					AAMPLOG_INFO("Period %s skipped. Adaptation size:%d, isEmpty:%d duration %f (ms)", newPeriod->GetId().c_str(), adaptationSetCount, IsEmptyPeriod(mIterPeriodIndex), (mMPDParseHelper->GetPeriodDuration(mIterPeriodIndex, mLastPlaylistDownloadTimeMs, ShouldCheckOnlyIframeAdaptation(), aamp->IsUninterruptedTSB())));
					mIterPeriodIndex += (mPlayRate < AAMP_RATE_PAUSE) ? -1 : 1;
					// Skipping period completely, so exit from period selection
					ret = false;
					continue;
				}

				// This is bit controversial to simplify setting of mBasePeriodOffset.
				// But on a period change, would expect the periodOffset to align to either start or end of new period
				// This could have some regressions, need to test thoroughly
				mBasePeriodOffset = (mPlayRate > AAMP_RATE_PAUSE) ? 0 : (mMPDParseHelper->GetPeriodDuration(mIterPeriodIndex, mLastPlaylistDownloadTimeMs, ShouldCheckOnlyIframeAdaptation(), aamp->IsUninterruptedTSB()) / 1000.00);

				// Update period gaps for playback stats
				if (mIsLiveStream)
				{
					double periodGap = (mMPDParseHelper->GetPeriodEndTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs, ShouldCheckOnlyIframeAdaptation(), aamp->IsUninterruptedTSB()) - mMPDParseHelper->GetPeriodStartTime(mIterPeriodIndex, mLastPlaylistDownloadTimeMs)) * 1000;
					if (periodGap > 0)
					{
						// for livestream, period gaps are updated as playback progresses through the periods
						aamp->IncrementGaps();
					}
				}
				mCurrentPeriodIdx = mIterPeriodIndex;
				mBasePeriodId = newPeriod->GetId();
				// If the playing period changes, it will be detected below [if(currentPeriodId != mCurrentPeriod->GetId())]
				periodChanged = false;
			}
			// Calling the function to play ads from first ad break(existing logic).
			adStateChanged = onAdEvent(AdEvent::PERIOD_CHANGE);
			if(adStateChanged && AdState::OUTSIDE_ADBREAK_WAIT4ADS == mCdaiObject->mAdState)
			{
				// Adbreak was available, but ads were not available and waited for fulfillment. Now, check if ads are available.
				adStateChanged = onAdEvent(AdEvent::PERIOD_CHANGE);
			}
			// endPeriod for the ad break is not available, so wait for the ad break to complete
			if (AdState::IN_ADBREAK_WAIT2CATCHUP == mCdaiObject->mAdState)
			{
				waitForAdBreakCatchup = true;
				ret = false;
				break;
			}

			// Post-roll on static manifest (cold CDVR/iVOD): after the post-roll ad finishes
			// and state returns to OUTSIDE_ADBREAK, there is no more source content to play.
			// Break out so CheckEndOfStream can trigger EOS instead of refreshing the manifest.
			if (mPostRollAdPlaybackDone && adStateChanged && AdState::OUTSIDE_ADBREAK == mCdaiObject->mAdState)
			{
				AAMPLOG_INFO("[CDAI] Post-roll ad playback done on static manifest. Triggering EOS path.");
				mPostRollAdPlaybackDone = false;
				waitForAdBreakCatchup = false;
				ret = false;
				break;
			}

			// If adStateChanged is true with OUTSIDE_ADBREAK, it means the current ad break playback completed.
			// We need to check if the new period is also having ads.
			if (adStateChanged && AdState::OUTSIDE_ADBREAK == mCdaiObject->mAdState)
			{
				for (mIterPeriodIndex = 0; mIterPeriodIndex < mNumberOfPeriods; mIterPeriodIndex++)
				{
					if (mBasePeriodId == mpd->GetPeriods().at(mIterPeriodIndex)->GetId())
					{
						mCurrentPeriodIdx = GetValidPeriodIdx(mIterPeriodIndex);
						mIterPeriodIndex = mCurrentPeriodIdx;
						mBasePeriodId = mpd->GetPeriods().at(mCurrentPeriodIdx)->GetId();
						if (IsEmptyPeriod(mCurrentPeriodIdx))
						{
							AAMPLOG_WARN("Empty period(%s) at the end of manifest BasePeriodId (%s)", mpd->GetPeriods().at(mCurrentPeriodIdx)->GetId().c_str(), mpd->GetPeriods().at(mIterPeriodIndex)->GetId().c_str());
						}
						break;
					}
				}
				// Set the period offset to the boundaries of new period after ad playback
				mBasePeriodOffset = (mPlayRate > AAMP_RATE_PAUSE) ? 0 : (mMPDParseHelper->GetPeriodDuration(mIterPeriodIndex, mLastPlaylistDownloadTimeMs, ShouldCheckOnlyIframeAdaptation(), aamp->IsUninterruptedTSB()) / 1000.00);

				{
					std::lock_guard<std::recursive_mutex> lock(mCdaiObject->mDaiMtx);
					if (mCdaiObject->mContentSeekOffset > 0)
					{
						// Set mBasePeriodOffset as mContentSeekOffset to handle cases of partial ads.
						// mContentSeekOffset will be endPeriodOffset for partial ads and ensures the same ad is not selected again.
						mBasePeriodOffset = mCdaiObject->mContentSeekOffset;
					}
				}
				// Check if the new period is having ads
				adStateChanged = onAdEvent(AdEvent::PERIOD_CHANGE);
				if(adStateChanged && AdState::OUTSIDE_ADBREAK_WAIT4ADS == mCdaiObject->mAdState)
				{
					// Adbreak was available, but ads were not available and waited for fulfillment. Now, check if ads are available.
					adStateChanged = onAdEvent(AdEvent::PERIOD_CHANGE);
				}
			}

			if (AdState::IN_ADBREAK_AD_PLAYING != mCdaiObject->mAdState)
			{
				// Fallback to source period if not playing from ad period
				mCurrentPeriod = mpd->GetPeriods().at(mCurrentPeriodIdx);
			}

			vector<IAdaptationSet *> adaptationSets = mCurrentPeriod->GetAdaptationSets();
			int adaptationSetCount = (int)adaptationSets.size();
			if (currentPeriodId != mCurrentPeriod->GetId())
			{
				// If not: playing from aamp tsb, or paused on live before entering tsb
				// Then wait for ad discontinuity to be processed by stream injection before continuing
				if (aamp->GetIsPeriodChangeMarked() &&
					!PrimaryMediaStreamContext()->IsLocalTSBInjection() &&
					!(aamp->IsLocalAAMPTsb() && aamp->mSinkPaused.load()))
				{
					aamp->WaitForDiscontinuityProcessToComplete();
				}

				/*If next period is empty, period ID change is not processed.
				Will check the period change for the same period in the next iteration.*/
				if ((adaptationSetCount > 0 || !(IsEmptyPeriod(mCurrentPeriodIdx))) && (mMPDParseHelper->GetPeriodDuration(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs, ShouldCheckOnlyIframeAdaptation(), aamp->IsUninterruptedTSB()) >= THRESHOLD_TOIGNORE_TINYPERIOD))
				{
					AAMPLOG_MIL("Period ID changed from \'%s\' to \'%s\' [BasePeriodId=\'%s\']", currentPeriodId.c_str(), mCurrentPeriod->GetId().c_str(), mBasePeriodId.c_str());
					currentPeriodId = mCurrentPeriod->GetId();
					mPrevAdaptationSetCount = adaptationSetCount;
					periodChanged = true;
					if ((mPlayRate == AAMP_NORMAL_PLAY_RATE) &&
						!PrimaryMediaStreamContext()->IsLocalTSBInjection() &&
						!(aamp->IsLocalAAMPTsb() && aamp->mSinkPaused.load()))
					{
						aamp->SetIsPeriodChangeMarked(true);
					}
					requireStreamSelection = true;
					AAMPLOG_MIL("playing period %d/%d", mIterPeriodIndex, (int)mNumberOfPeriods);
					if (mPlayRate == AAMP_NORMAL_PLAY_RATE)
					{
						if(mAudioSurplus != 0 )
						{
							MediaTrack *audio = GetMediaTrack(eTRACK_AUDIO);
							audio->UpdateInjectedDuration((double)mAudioSurplus);
							mAudioSurplus = 0;
						}else if ( mVideoSurplus != 0 )
						{
							MediaTrack *video = GetMediaTrack(eTRACK_VIDEO);
							video->UpdateInjectedDuration((double)mVideoSurplus);
							mVideoSurplus = 0;
						}

					}
					// If DAI ad is available for the period and we are still not in AD playing state, log a warning
					if ((mCdaiObject->HasDaiAd(mBasePeriodId)) && (AdState::IN_ADBREAK_AD_PLAYING != mCdaiObject->mAdState) && (mBasePeriodOffset == 0))
					{
						AAMPLOG_WARN("Ad available but skipped!! periodID %s mAdState %s", mBasePeriodId.c_str(), ADSTATE_STR[static_cast<int>(mCdaiObject->mAdState)]);
					}
				}
				else
				{
					for (const AampMediaType mediaType : mActiveTracks.Load())
					{
						mMediaStreamContext[mediaType]->enabled = false;
					}
					AAMPLOG_WARN("Period ID not changed from \'%s\' to \'%s\',since period is empty [BasePeriodId=\'%s\'] mIterPeriodIndex[%d] mUpperBoundaryPeriod[%d]", currentPeriodId.c_str(), mCurrentPeriod->GetId().c_str(), mBasePeriodId.c_str(), mIterPeriodIndex, mMPDParseHelper->mUpperBoundaryPeriod);
					if (mIsLiveManifest && (mIterPeriodIndex > mMPDParseHelper->mUpperBoundaryPeriod) && aamp->DownloadsAreEnabled())
					{
						// Update manifest and check for period validity in the next iteration
						// For CDAI empty period at the end, we should re-iterate the loop
						AAMPLOG_WARN("Period ID not changed WaitForManifestUpdate");
						// Snapshot counter before UpdateMPD(); if AbortWaitForManifestUpdate()
						// fires inside UpdateMPD() the predicate will fire immediately.
						uint32_t snapshotCounter = GetManifestUpdateCounter();
						if (AAMPStatusType::eAAMPSTATUS_OK != UpdateMPD())
						{
							// Wait for manifest update and check for period change again
							WaitForManifestUpdate(snapshotCounter);
						}
						mpdChanged = true;
						ret = false;
						break;
					}
				}

				// We are moving to new period so reset the lastsegment time
				for (const AampMediaType mediaType : mActiveTracks.Load())
				{
					mMediaStreamContext[mediaType]->lastSegmentTime = 0;
					mMediaStreamContext[mediaType]->lastSegmentDuration = 0;
					mMediaStreamContext[mediaType]->lastSegmentNumber = 0; // looks like change in period may happen now. hence reset lastSegmentNumber
					prevTimeScale = 0;
				}
			}
			else if (mPrevAdaptationSetCount != adaptationSetCount)
			{
				AAMPLOG_WARN("Change in AdaptationSet count; adaptationSetCount %d  mPrevAdaptationSetCount %d,updating stream selection", adaptationSetCount, mPrevAdaptationSetCount);
				mPrevAdaptationSetCount = adaptationSetCount;
				requireStreamSelection = true;
			}
			else
			{
				for (const AampMediaType mediaType : mActiveTracks.Load())
				{
					if (mMediaStreamContext[mediaType]->adaptationSetId != adaptationSets.at(mMediaStreamContext[mediaType]->adaptationSetIdx)->GetId())
					{
						// StreamSelection() re-picks index and ID together; the stale ID is deliberately not kept.
						AAMPLOG_WARN("AdaptationSet index changed; updating stream selection, track = %d", static_cast<int>(mediaType));
						requireStreamSelection = true;
					}
				}
			}
			adStateChanged = false;
		}
		ret = true;
	}
	return ret;
}

/**
 * @fn IndexSelectedPeriod
 *
 * @param[in] periodChanged flag
 * @param[in] AdStateChanged flag
 * @param[in] requireStreamSelection flag
 * @param[in] currentPeriodId string
 * @return bool - true if new period indexed, false otherwise
 */
bool StreamAbstractionAAMP_MPD::IndexSelectedPeriod(bool periodChanged, bool adStateChanged, bool requireStreamSelection, std::string currentPeriodId)
{
	if (requireStreamSelection)
	{
		StreamSelection();
		mUpdateStreamInfo = true;
	}

	// UpdateTrackInfo from Fetcher thread if there is a periodChange
	// Else this will be called as a part of ProcessPlaylist
	// IsLive(), InProgressCdvr, Vod/CDVR for PeriodChange , resetTimeLineIndex = 1
	// If mUpdateStreamInfo is true, first thread which is reaching UpdateTrackInfo will be executed
	if (mUpdateStreamInfo && periodChanged)
	{
		bool resetTimeLineIndex = (mIsLiveStream || periodChanged);
		// Reset the video skip remainder to zero as this is a new period
		mVideoPosRemainder = 0;
		mIsFinalFirstPTS = false;
		AAMPStatusType ret = UpdateTrackInfo(true, resetTimeLineIndex);
		if (ret != eAAMPSTATUS_OK)
		{
			AAMPLOG_WARN("manifest : %d error", ret);
			aamp->DisableDownloads();
			//Exiting FetchLoop with content error
			return false;
		}
		if (ISCONFIGSET(eAAMPConfig_EnableMediaProcessor))
		{
			// For segment timeline based streams, media processor is initialized in passthrough mode
			InitializeMediaProcessor(mIsSegmentTimelineEnabled);
		}
		if (ISCONFIGSET(eAAMPConfig_EnablePTSReStamp) && (mPlayRate == AAMP_NORMAL_PLAY_RATE) && mMediaStreamContext[eMEDIATYPE_SUBTITLE]->enabled)
		{
			SetSubtitleTrackOffset();
		}
	}

	if (mIsLiveStream && (periodChanged || adStateChanged))
	{
		double seekPositionSeconds = 0.0;

		// CID:190371 - Data race condition
		// Get and clear mContentSeekOffset atomically.
		{
			std::lock_guard<std::recursive_mutex> lock(mCdaiObject->mDaiMtx);
			seekPositionSeconds = mCdaiObject->mContentSeekOffset;
			mCdaiObject->mContentSeekOffset = 0;
		}
		if (seekPositionSeconds)
		{
			/* seekPositionSeconds is relative to the start of the period but SeekInPeriod() takes a
			* value that is relative to the first segment currently present in the manifest.
			* adjust seekPositionSeconds to be relative to the first segment
			*/
			double startDelta = mMPDParseHelper->aamp_GetPeriodStartTimeDeltaRelativeToPTSOffset(mCurrentPeriod);
			if (seekPositionSeconds > startDelta )
			{
				seekPositionSeconds -= startDelta;
			}
			else
			{
				// Requested position is at or before the first available segment;
				// clamp to the earliest playable point (first segment).
				seekPositionSeconds = 0.0;
			}
			AAMPLOG_INFO("[CDAI]: Resuming channel playback at PeriodID[%s] at Position[%lf] startDelta [%f]", currentPeriodId.c_str(), seekPositionSeconds, startDelta);
			if (mPlayRate > AAMP_RATE_PAUSE)
			{
				SeekInPeriod(seekPositionSeconds);
				// Ad shorter than base period, set flag to adjust calculation on next call to UpdatePtsOffset()
				mShortAdOffsetCalc = true;
				mSeekedInPeriod = true;
			}
		}
	}
	// VOD CDAI: after an ad pod ends, seek back to the source content resume
	// position (mVodResumeOffset stored by CheckVodAdBreakCrossing).
	// mContentSeekOffset already holds insertionPointSec (set by onAdEvent);
	// apply the same startDelta adjustment used for live CDAI.
	// Skip entirely when manifest stitching was used — periods are already in order.
	if (!mIsLiveStream && ISCONFIGSET(eAAMPConfig_EnableClientDai) && adStateChanged &&
		!(mCdaiObject && dynamic_cast<PrivateCDAIObjectMPD*>(mCdaiObject) &&
		  dynamic_cast<PrivateCDAIObjectMPD*>(mCdaiObject)->mVodManifestStitched))
	{
		double vodSeekSec = 0.0;
		if( mCdaiObject )
		{
			std::lock_guard<std::recursive_mutex> lock(mCdaiObject->mDaiMtx);
			vodSeekSec = mCdaiObject->mContentSeekOffset;
			mCdaiObject->mContentSeekOffset = 0;
		}
		if (vodSeekSec > 0.0)
		{
			double startDelta = mMPDParseHelper->aamp_GetPeriodStartTimeDeltaRelativeToPTSOffset(mCurrentPeriod);
			if (vodSeekSec > startDelta)
				vodSeekSec -= startDelta;
			else
				vodSeekSec = 0.0;
			AAMPLOG_INFO("[CDAI-VOD]: Resuming source content at PeriodID[%s] Position[%lf]",
				currentPeriodId.c_str(), vodSeekSec);
			if (mPlayRate > AAMP_RATE_PAUSE)
			{
				SeekInPeriod(vodSeekSec);
				mShortAdOffsetCalc = true;
				mSeekedInPeriod    = true;
			}
		}
	}
	return true;
}

/**
 * @fn DetectDiscontinuityAndFetchInit
 *
 * @param[in] periodChanged flag
 * @param[in] nextSegmentTime
 *
 * @return void
 */
void StreamAbstractionAAMP_MPD::DetectDiscontinuityAndFetchInit(bool periodChanged, uint64_t nextSegmentTime)
{
	bool discontinuity = false;

	/*Discontinuity handling on period change*/
	if (periodChanged && ISCONFIGSET(eAAMPConfig_MPDDiscontinuityHandling) && PrimaryMediaStreamContext()->enabled &&
		(ISCONFIGSET(eAAMPConfig_MPDDiscontinuityHandlingCdvr) || (!aamp->IsInProgressCDVR())))
	{
		MediaStreamContext *pMediaStreamContext = PrimaryMediaStreamContext();
		SegmentTemplates segmentTemplates(pMediaStreamContext->representation->GetSegmentTemplate(),
										pMediaStreamContext->adaptationSet->GetSegmentTemplate());
		bool ignoreDiscontinuity = false;
		if (mPlayRate == AAMP_NORMAL_PLAY_RATE)
		{
			ignoreDiscontinuity = (mMediaStreamContext[eMEDIATYPE_AUDIO] && !mMediaStreamContext[eMEDIATYPE_AUDIO]->enabled && mMediaStreamContext[eMEDIATYPE_AUDIO]->isFragmentInjectorThreadStarted());
		}

		if (ignoreDiscontinuity)
		{
			AAMPLOG_WARN("Error! Audio or Video track missing in period, ignoring discontinuity");
			aamp->SetIsPeriodChangeMarked(false);
		}
		else
		{
			if (segmentTemplates.HasSegmentTemplate())
			{
				// Trying to maintain parity with GetFirstSegmentStartTime() logic, and get primary track start time
				uint64_t segmentStartTime = 0;
				bool usingPTO = false;
				const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
				if (segmentTimeline)
				{
					std::vector<ITimeline *> &timelines = segmentTimeline->GetTimelines();
					if (timelines.size() > 0)
					{
						segmentStartTime = timelines.at(0)->GetStartTime();
					}
				}
				uint64_t presentationTimeOffset = segmentTemplates.GetPresentationTimeOffset();
				if (presentationTimeOffset > segmentStartTime)
				{
					AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Presentation Time Offset %" PRIu64 " ahead of segment start Time %" PRIu64 ", Set PTO as segment start", presentationTimeOffset, segmentStartTime);
					segmentStartTime = presentationTimeOffset;
					SetPipelineFlushStatus();
					usingPTO = true;
				}

				/* Process the discontinuity,
				* 1. If the next segment time is not matching with the next period segment start time.
				* 2. To reconfigure the pipeline, if there is a change in the Audio Codec even if there is no change in segment start time in multi period content.
				*/
				if ((segmentTemplates.GetSegmentTimeline() != NULL && nextSegmentTime != segmentStartTime) || GetESChangeStatus() || ISCONFIGSET(eAAMPConfig_ForceMultiPeriodDiscontinuity))
				{
					AAMPLOG_WARN("StreamAbstractionAAMP_MPD: discontinuity detected nextSegmentTime %" PRIu64 " FirstSegmentStartTime %" PRIu64 " ", nextSegmentTime, segmentStartTime);
					discontinuity = true;
					// mFirstPTS should not be updated if we are coming out of partial ad playback mSeekedInPeriod = true
					if (segmentTemplates.GetTimescale() != 0 && !mSeekedInPeriod)
					{
						mFirstPTS = (double)segmentStartTime / (double)segmentTemplates.GetTimescale();
						mIsFinalFirstPTS = true;
					}
					else
					{
						AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Not updating mFirstPTS TimeScale(0) or mSeekedInPeriod(%d)", mSeekedInPeriod);
					}
					mSeekedInPeriod = false;
					if (!aamp->IsUninterruptedTSB())
					{
						UpdateStartTimeOfFirstPTS();
					}
				}
				else if (nextSegmentTime != segmentStartTime || ISCONFIGSET(eAAMPConfig_ForceMultiPeriodDiscontinuity))
				{
					discontinuity = true;
					if (usingPTO)
					{
						mFirstPTS = (double)segmentStartTime / (double)segmentTemplates.GetTimescale();
						mIsFinalFirstPTS = true;
					}
					if (!mIsFogTSB)
					{
						UpdateStartTimeOfFirstPTS();
					}
					AAMPLOG_WARN("StreamAbstractionAAMP_MPD: discontinuity detected nextSegmentTime %" PRIu64 " FirstSegmentStartTime %" PRIu64 " ", nextSegmentTime, segmentStartTime);
				}
				else
				{
					AAMPLOG_WARN("StreamAbstractionAAMP_MPD: No discontinuity detected nextSegmentTime %" PRIu64 " FirstSegmentStartTime %" PRIu64 " ", nextSegmentTime, segmentStartTime);
					aamp->SetIsPeriodChangeMarked(false);
				}
				if (mPlayRate < AAMP_RATE_PAUSE || mPlayRate > AAMP_NORMAL_PLAY_RATE)
				{
					discontinuity = true;
					AAMPLOG_INFO("Discontinuity set for trickplay");
				}
			}
			else
			{
				AAMPLOG_TRACE("StreamAbstractionAAMP_MPD:: Segment template not available");
				aamp->SetIsPeriodChangeMarked(false);
			}
		}
	}
	FetchAndInjectInitFragments(discontinuity);
}

/**
 * @brief Returns the fragment start time (seconds) for the current ad within a multi-ad pod.
 *
 * When the player is IN_ADBREAK_AD_PLAYING and mCurAdIdx > 0, the correct
 * fragmentTime is: absoluteAdBreakStartTime + cumulative duration of all
 * previously played ads.  This avoids relying on basePeriodOffset=0 being set
 * correctly by the waitForNextPeriod path in PlaceAds.
 *
 * @return Start time in seconds if in a multi-ad pod with a valid break start
 *         time, or -1.0 if the preconditions are not met.
 */
double StreamAbstractionAAMP_MPD::GetCurrentAdStartTimeSeconds() const
{
	if (!mCdaiObject ||
		mCdaiObject->mAdState != AdState::IN_ADBREAK_AD_PLAYING ||
		mCdaiObject->mCurAdIdx <= 0 ||
		mCdaiObject->mCurAdIdx >= static_cast<int>(mCdaiObject->mCurAds->size()) ||
		mCdaiObject->mCurPlayingBreakId.empty())
	{
		return -1.0;
	}

	auto it = mCdaiObject->mAdBreaks.find(mCdaiObject->mCurPlayingBreakId);
	if (it == mCdaiObject->mAdBreaks.end())
	{
		AAMPLOG_WARN("AdBreak not found for breakId=%s", mCdaiObject->mCurPlayingBreakId.c_str());
		return -1.0;
	}

	double absoluteAdBreakStartTime = it->second.mAbsoluteAdBreakStartTime.inSeconds();

	double cumulativeAdDurationMs = 0;
	for (int adIdx = 0; adIdx < mCdaiObject->mCurAdIdx; adIdx++)
	{
		cumulativeAdDurationMs += mCdaiObject->mCurAds->at(adIdx).duration;
	}
	AAMPLOG_INFO("AbsoluteAdBreakStartTime=%f cumulativeAdDuration=%.0f ms", absoluteAdBreakStartTime, cumulativeAdDurationMs);
	return absoluteAdBreakStartTime + (cumulativeAdDurationMs / 1000.0);
}

/**
 * @brief Update the start time of first PTS
 */
void StreamAbstractionAAMP_MPD::UpdateStartTimeOfFirstPTS()
{
	double startTime = (mMPDParseHelper->GetPeriodStartTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs) - mAvailabilityStartTime);
	if (startTime != 0)
	{
		mStartTimeOfFirstPTS = mMPDParseHelper->GetPeriodStartTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs) * 1000.0;
		double adStartTimeSec = GetCurrentAdStartTimeSeconds();
		if (adStartTimeSec >= 0)
		{
			mStartTimeOfFirstPTS = adStartTimeSec * 1000.0;
			AAMPLOG_MIL("mStartTimeOfFirstPTS=%.0f ms, landing at ad period", mStartTimeOfFirstPTS);
		}
		else
		{
			if (mBasePeriodOffset > 0)
			{
				mStartTimeOfFirstPTS += (mBasePeriodOffset * 1000.0);
				AAMPLOG_MIL("mStartTimeOfFirstPTS=%.0f ms, landing at period offset=%.0f ms", mStartTimeOfFirstPTS, mBasePeriodOffset * 1000.0);
			}
			else
			{
				AAMPLOG_MIL("mStartTimeOfFirstPTS=%.0f ms, landing at period start", mStartTimeOfFirstPTS);
			}
		}
	}
}

/**
 * @brief Fetches and caches fragments in a loop
 */
void StreamAbstractionAAMP_MPD::FetcherLoop()
{
	UsingPlayerId playerId(aamp->mPlayerId);
	aamp_setThreadName("aampFragDL");
	bool exitFetchLoop = false;
	bool trickPlay = (AAMP_NORMAL_PLAY_RATE != aamp->rate);
	double delta = 0;
	bool adStateChanged = false;
	bool resetIterator = true;
	bool mpdChanged = false;

	MediaStreamContext *playlistDownloaderContext = PrimaryMediaStreamContext();

	IPeriod *currPeriod = mCurrentPeriod;
	if (currPeriod == NULL)
	{
		AAMPLOG_WARN("currPeriod is null"); // CID:80891 - Null Returns
		return;
	}
	std::string currentPeriodId = currPeriod->GetId();
	mPrevAdaptationSetCount = (int)currPeriod->GetAdaptationSets().size();

	/*
	 * Initial indexing without updating trackInfo
	 */
	if (mpd)
	{
		IndexNewMPDDocument(false);
	}

	AAMPLOG_MIL("aamp: ready to read fragments");
	/*
	 * Ready to collect fragments
	 */
	do
	{
		AAMPLOG_INFO("inner loop start");
		bool waitForAdBreakCatchup = false;
		bool periodChanged = false;
		if (mpd)
		{
			/*
			 * Reset iterator after MPD update/ IndexMPDDocument
			 */
			if(resetIterator)
			{
				mIterPeriodIndex = mCurrentPeriodIdx;
			}
			else
			{
				resetIterator = true;
			}

			/*
			 * Select the period from ad or source content
			 */
			bool requireStreamSelection = false;
			if (!aamp->DownloadsAreEnabled())
			{
				break;
			}

			/*
			 * VOD CDAI: fire vodAdBreakOpportunity events for upcoming insertion points.
			 * Only runs when CDAI is enabled and content is VOD.
			 * Use the rendered playback position (not the downloader offset) so the
			 * lookahead window is measured against what the viewer has actually seen.
			 * Stalling and crossing logic lives in the inner segment-downloader loop below.
			 */
			if (!mIsLiveStream && ISCONFIGSET(eAAMPConfig_EnableClientDai) && mCdaiObject)
			{
				PrivateCDAIObjectMPD *lookaheadCdai = dynamic_cast<PrivateCDAIObjectMPD *>(mCdaiObject);
				if (!lookaheadCdai || !lookaheadCdai->mVodManifestStitched)
				{
					double lookahead = (double)GETCONFIGVALUE(eAAMPConfig_VodAdBreakLookaheadSec);
					if (lookahead < 0.0) lookahead = 0.0;
					mCdaiObject->CheckVodAdBreakLookahead(aamp->GetPositionSeconds(), lookahead);
				}
			}

			/*
			 * Appropriate error handling if period selection fails
			 */
			if (!SelectSourceOrAdPeriod(periodChanged, mpdChanged, adStateChanged, waitForAdBreakCatchup, requireStreamSelection, currentPeriodId))
			{
				if(waitForAdBreakCatchup)
				{
					if (!exitFetchLoop)
					{
						// Reset period info to go back to loop without UpdateTrackInfo.
						if (eAAMPSTATUS_OK != IndexNewMPDDocument(false))
						{
							aamp->DisableDownloads();
							AAMPLOG_WARN("Exit fetcher loop due to manifest error");
							break;
						}
					}
					// Adbreak placement needs to be completed before we can move to next period
					// so wait for manifest update and check for period change again.
					// Snapshot counter before UpdateMPD() so a concurrent AbortWaitForManifestUpdate()
					// inside UpdateMPD() is not missed.
					uint32_t snapshotCounter = GetManifestUpdateCounter();
					AAMPStatusType ret = UpdateMPD();
					if (eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR == ret)
					{
						// For download error, wait for manifest update to avoid unnecessary looping.
						AAMPLOG_TRACE("Wait for manifest refresh");
						WaitForManifestUpdate(snapshotCounter);
					}
					else if (eAAMPSTATUS_MANIFEST_CONTENT_ERROR == ret)
					{
						// For content error, disable downloads and exit fetcher loop.
						aamp->DisableDownloads();
						AAMPLOG_WARN("Exiting from fetcher loop due to manifest content error");
						break;
					}
					mpdChanged = true;
					continue; // Continue iteration with updated MPD
				}
				else if(CheckEndOfStream(waitForAdBreakCatchup))
				{
					// VOD CDAI postroll intercept: if a resolved postroll break is
					// registered at insertionPointSec >= VOD duration, play it now
					// instead of sending EOS.  The break was fired by the lookahead
					// check above; here we just need to cross it.
					//
					// Snapshot mAdState under the mutex to avoid a data race; do NOT
					// hold the lock across CheckVodAdBreakCrossing, which takes it
					// internally.
					bool outsideAdBreak = false;
					if (!mIsLiveStream && ISCONFIGSET(eAAMPConfig_EnableClientDai) && mCdaiObject)
					{
						std::lock_guard<std::recursive_mutex> snapLock(mCdaiObject->mDaiMtx);
						outsideAdBreak = (mCdaiObject->mAdState == AdState::OUTSIDE_ADBREAK);
					}
					PrivateCDAIObjectMPD *eosCheckCdai = dynamic_cast<PrivateCDAIObjectMPD *>(mCdaiObject);
					if (outsideAdBreak && !(eosCheckCdai && eosCheckCdai->mVodManifestStitched) &&
						mCdaiObject->CheckVodAdBreakCrossing(mBasePeriodOffset, mBasePeriodId))
					{
						AAMPLOG_INFO("[CDAI-VOD] EOS intercepted for postroll at pos=%.3f", mBasePeriodOffset);
						adStateChanged = onAdEvent(AdEvent::VOD_BREAK_START);
						continue; // re-enter loop to process the ad pod
					}
					break;
				}
				else if(mIterPeriodIndex >= mNumberOfPeriods)
				{
					// New period is not available yet, so wait for manifest update and check for period change again.
					// Snapshot counter before UpdateMPD() so a concurrent AbortWaitForManifestUpdate()
					// inside UpdateMPD() is not missed.
					uint32_t snapshotCounter = GetManifestUpdateCounter();
					AAMPStatusType ret = UpdateMPD();
					if (eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR == ret)
					{
						// For download error, wait for manifest update to avoid unnecessary looping.
						AAMPLOG_TRACE("Wait for manifest refresh");
						WaitForManifestUpdate(snapshotCounter);
					}
					else if (eAAMPSTATUS_MANIFEST_CONTENT_ERROR == ret)
					{
						// For content error, disable downloads and exit fetcher loop.
						aamp->DisableDownloads();
						AAMPLOG_WARN("Exiting from fetcher loop due to manifest content error");
						break;
					}
					mpdChanged = true;
					continue;
				}
				else
				{
					// Skip iterator reset and continue with same period
					resetIterator = false;
					continue;
				}
			}

			uint64_t nextSegmentTime = PrimaryMediaStreamContext()->fragmentDescriptor.Time;
			/*
			 * Index selected period from ad or source content
			 */
			if(!IndexSelectedPeriod(periodChanged, adStateChanged, requireStreamSelection, currentPeriodId))
			{
				// Indexing failed, break the fetcher loop
				CheckEndOfStream(waitForAdBreakCatchup);
				break;
			}
			else
			{
				// Call after StreamSelection() to get correct ->adaptationSetIdx ->representationIndex
				AAMPLOG_TRACE("Update PTS offset after StreamSelection, period changed %d", periodChanged);
				UpdatePtsOffset(periodChanged);
				// Indexing success case
				DetectDiscontinuityAndFetchInit(periodChanged, nextSegmentTime);
				if (AdState::IN_ADBREAK_AD_PLAYING == mCdaiObject->mAdState)
				{
					if (mCdaiObject->mAdBreaks[mBasePeriodId].mAdFailed)
					{
						// AdEvent::AD_FAILED, continue the iteration
						// Added for init failure cases
						adStateChanged = onAdEvent(AdEvent::AD_FAILED);
						mCdaiObject->mAdBreaks[mBasePeriodId].mAdFailed = false;
						// reset period change flag so that we can perform period change to source period
						aamp->SetIsPeriodChangeMarked(false);
						resetIterator = false;
						if(mPlayRate == AAMP_NORMAL_PLAY_RATE)
						{
							RestorePtsOffsetCalculation();
						}
						aamp->UnblockWaitForDiscontinuityProcessToComplete();
						continue;
					}
				}
				if (mPlayRate < AAMP_RATE_PAUSE && periodChanged)
				{
					SeekInPeriod(0, true);
				}
			}

			/*
			 * Segment downloader loop
			 */
			double lastPrdOffset = mBasePeriodOffset;
			// Track whether EOS jobs have been submitted for this period to avoid duplicate scheduling.
			bool videoEosSubmitted{false};
			bool audioEosSubmitted{false};
			while (!exitFetchLoop)
			{
				if (mIsLiveStream && !mIsLiveManifest && playlistDownloaderContext->isPlaylistDownloaderThreadStarted())
				{
					// CDVR moved from "dynamic" to "static"
					playlistDownloaderContext->StopPlaylistDownloaderThread();
				}
				/* Calling the Refresh audio track, in order to switch to the newly selected Audio Track */
				if(mPlayRate == AAMP_NORMAL_PLAY_RATE && mMediaStreamContext[eTRACK_AUDIO] && mMediaStreamContext[eTRACK_AUDIO]->refreshAudio )
				{
					SwitchAudioTrack();
					mMediaStreamContext[eTRACK_AUDIO]->refreshAudio = false;
				}
				if(mPlayRate == AAMP_NORMAL_PLAY_RATE && mMediaStreamContext[eTRACK_SUBTITLE] && mMediaStreamContext[eTRACK_SUBTITLE]->refreshSubtitles )
				{
					SwitchSubtitleTrack(true);
					mMediaStreamContext[eTRACK_SUBTITLE]->refreshSubtitles = false;
				}
				for (const AampMediaType mediaType : mActiveTracks.Load().Reversed())
				{
					auto timeBasedBuffer = mMediaStreamContext[mediaType]->GetTimeBasedBufferManager();
					// For live stream in ad break, avoid fetching next segment if current fragment time is exceeding the live edge
					// This is to avoid unnecessary fetch and also to avoid fetching segments which are not expected to be played
					const bool exceedsLiveEdge = mCdaiObject &&
							mIsLiveManifest &&
							(AdState::IN_ADBREAK_AD_PLAYING == mCdaiObject->mAdState) &&
							(mMediaStreamContext[mediaType]->fragmentTime >= aamp->mAbsoluteEndPosition);

						if (!mMediaStreamContext[mediaType]->eos && timeBasedBuffer && !timeBasedBuffer->IsFull() && !exceedsLiveEdge)
						{
							AdvanceTrack(mediaType, trickPlay, delta);
						}
						else
						{
							if (exceedsLiveEdge)
							{
								AAMPLOG_TRACE("Download skipped for trackIdx %d, eos %d, isFull %d, exceedsLiveEdge %d, fragmentTime %f, absoluteEndPos %f",
										static_cast<int>(mediaType), mMediaStreamContext[mediaType]->eos,
										timeBasedBuffer ? timeBasedBuffer->IsFull() : -1,
										exceedsLiveEdge, mMediaStreamContext[mediaType]->fragmentTime,
										aamp->mAbsoluteEndPosition);
							}
						}
					}

				// VOD CDAI: check for upcoming insertion points on every segment-loop iteration
				// using the rendered playback position so the opportunity event fires as soon
				// as the playhead enters the lookahead window.  mBasePeriodOffset is the
				// downloader position and plateaus at the buffer limit well before the
				// insertion point; aamp->GetPositionSeconds() tracks actual render progress.
				if (!mIsLiveStream && ISCONFIGSET(eAAMPConfig_EnableClientDai) && mCdaiObject)
				{
					double lookahead = (double)GETCONFIGVALUE(eAAMPConfig_VodAdBreakLookaheadSec);
					if (lookahead < 0.0) lookahead = 0.0;
					mCdaiObject->CheckVodAdBreakLookahead(aamp->GetPositionSeconds(), lookahead);
				}

				// If download status is disabled then need to exit from fetcher loop
				if (!aamp->DownloadsAreEnabled())
				{
					AAMPLOG_INFO("Downloads are disabled, so exit FetcherLoop");
					exitFetchLoop = true;
					break;
				}

				//   -- Exit from fetch loop for period to be done only after audio and video fetch
				// While playing CDVR with EAC3 audio, durations don't match and only video downloads are seen leaving audio behind
				// Audio cache is always full and need for data is not received for more fetch.
				// So after video downloads loop was exiting without audio fetch causing audio drop .
				// Now wait for both video and audio to reach EOS before moving to next period or exit.
				if (eAAMPSTATUS_MANIFEST_CONTENT_ERROR == UpdateMPD())
				{
					aamp->DisableDownloads();
					AAMPLOG_WARN("Exiting from fetcher loop due to manifest content error");
					break;
				}
				bool vEos = mMediaStreamContext[eMEDIATYPE_VIDEO]->eos;
				bool audioEnabled = (mMediaStreamContext[eMEDIATYPE_AUDIO] && mMediaStreamContext[eMEDIATYPE_AUDIO]->enabled);
				bool aEos = (audioEnabled && mMediaStreamContext[eMEDIATYPE_AUDIO]->eos);
				AAMPLOG_TRACE("vEos:%d aEos:%d audioEnabled:%d", vEos, aEos, audioEnabled);
				if (vEos || aEos)
				{
					bool eosOutSideAd = (AdState::IN_ADBREAK_AD_PLAYING != mCdaiObject->mAdState &&
											((mPlayRate > AAMP_RATE_PAUSE && mCurrentPeriodIdx >= mMPDParseHelper->mUpperBoundaryPeriod) || (mPlayRate < AAMP_RATE_PAUSE && mMPDParseHelper->mLowerBoundaryPeriod == mCurrentPeriodIdx)));

					bool eosAdPlayback = (AdState::IN_ADBREAK_AD_PLAYING == mCdaiObject->mAdState &&
											((mPlayRate > AAMP_RATE_PAUSE && mMediaStreamContext[eMEDIATYPE_VIDEO]->fragmentTime >= aamp->mAbsoluteEndPosition) || (mPlayRate < AAMP_RATE_PAUSE && mMediaStreamContext[eMEDIATYPE_VIDEO]->fragmentTime <= aamp->culledSeconds && (mMPDParseHelper->mLowerBoundaryPeriod == mCurrentPeriodIdx)))); // For rewinding, EOS does not need to be set unless the current period is a lower period.
					if ((!mIsLiveManifest || (mPlayRate != AAMP_NORMAL_PLAY_RATE)) && (eosOutSideAd || eosAdPlayback))
					{
						// Stream has reached the true end of playback for this period.
						// The EOS worker job sets eosReached on the track, which causes
						// MediaTrack::SignalIfEOSReached() to call EndOfStreamReached() on the
						// pipeline. Once both vEos and aEos are set the FetcherLoop exits below.
						if (vEos)
						{
							auto dashWorkerJob = std::make_shared<AampDashWorkerJob>([this]() {
								mMediaStreamContext[eMEDIATYPE_VIDEO]->eosReached = true;
								mMediaStreamContext[eMEDIATYPE_VIDEO]->AbortWaitForCachedAndFreeFragment(false);
								AAMPLOG_INFO("Video EOS Marked");
							});
							if (!videoEosSubmitted)
							{
								if (ISCONFIGSET(eAAMPConfig_DashParallelFragDownload))
								{
									aamp->GetAampTrackWorkerManager()->SubmitJob(eMEDIATYPE_VIDEO, dashWorkerJob);
								}
								else
								{
									dashWorkerJob->Execute();
								}
								videoEosSubmitted = true;
							}
							AAMPLOG_INFO("EOS Reached.eosOutSideAd:%d eosAdPlayback:%d", eosOutSideAd, eosAdPlayback);
						}
						if (audioEnabled)
						{
							if (mMediaStreamContext[eMEDIATYPE_AUDIO]->eos)
							{
								auto dashWorkerJob = std::make_shared<AampDashWorkerJob>([this]() {
									mMediaStreamContext[eMEDIATYPE_AUDIO]->eosReached = true;
									mMediaStreamContext[eMEDIATYPE_AUDIO]->AbortWaitForCachedAndFreeFragment(false);
									AAMPLOG_INFO("Audio EOS Marked");
								});
								if (!audioEosSubmitted)
								{
									if (ISCONFIGSET(eAAMPConfig_DashParallelFragDownload))
									{
										aamp->GetAampTrackWorkerManager()->SubmitJob(eMEDIATYPE_AUDIO, dashWorkerJob);
									}
									else
									{
										dashWorkerJob->Execute();
									}
									audioEosSubmitted = true;
								}
							}
						}
						else
						{ // No Audio enabled , fake the flag to true
							aEos = true;
						}
					}
					else
					{
						if (!audioEnabled)
						{
							aEos = true;
						}
					}

					// Helper lambdas for clarity
					auto IsAtLiveEdge = [this]() {
						return mIsLiveManifest &&
							(mPlayRate > AAMP_RATE_PAUSE) &&
							(mIterPeriodIndex == mMPDParseHelper->mUpperBoundaryPeriod);
					};

					auto ShouldWaitForFragments = [this, &IsAtLiveEdge]() {
						return (!IsAtLiveEdge() || mCdaiObject->mAdState == AdState::IN_ADBREAK_AD_PLAYING) &&
							(mIsLiveManifest ||
								(mPlayRate < AAMP_RATE_PAUSE && mIterPeriodIndex > mMPDParseHelper->mLowerBoundaryPeriod) ||
								(mPlayRate > AAMP_RATE_PAUSE && mIterPeriodIndex < mMPDParseHelper->mUpperBoundaryPeriod));
					};

					// Check for End Of Stream
					if (vEos && aEos)
					{
						AAMPLOG_DEBUG("EOS - Exit fetch loop");

						// TODO:	This is required now as we profile ABR from current period, after decoupling the ABR
						//			dependency by saving period based profile data, this wait can be removed.
						// Snapshot before ShouldWaitForFragments() which calls UpdateMPD() internally;
						uint32_t snapshotCounter = GetManifestUpdateCounter();
						// Wait for pending fragment downloads if necessary
						if (ShouldWaitForFragments())
						{
							aamp->GetAampTrackWorkerManager()->WaitForCompletionWithTimeout(MAX_WAIT_TIMEOUT_MS, [this]() {
								if (mIsLiveManifest)
								{
									if (eAAMPSTATUS_OK != UpdateMPD())
									{
										AAMPLOG_DEBUG("Failed to refresh MPD");
									}
								}
							});
						}

						// Handle ad end logic
						if (mCdaiObject->mAdState == AdState::IN_ADBREAK_AD_PLAYING)
						{
							adStateChanged = onAdEvent(AdEvent::AD_FINISHED);
						}

						// Decide whether to wait or exit
						if (IsAtLiveEdge() && mCdaiObject->mAdState != AdState::IN_ADBREAK_WAIT2CATCHUP)
						{
							// At live edge, wait for manifest update to get new segments or period.
							// Avoids tight looping.
							WaitForManifestUpdate(snapshotCounter);
						}
						else
						{
							AAMPLOG_INFO("Exiting from fetcher loop as EOS reached");
							break;
						}
					}
				}
				if (AdState::OUTSIDE_ADBREAK != mCdaiObject->mAdState)
				{
					Period2AdData &curPeriod = mCdaiObject->mPeriodMap[mBasePeriodId];
					bool breakInnerFetcherLoop = false;
					if ((mPlayRate < AAMP_RATE_PAUSE && mBasePeriodOffset <= 0) ||
						(mPlayRate > AAMP_RATE_PAUSE && curPeriod.filled && curPeriod.duration <= (uint64_t)(mBasePeriodOffset * 1000)))
					{
						AAMPLOG_INFO("[CDAI]: BasePeriod[%s] completed @%lf. Changing to next ", mBasePeriodId.c_str(), mBasePeriodOffset);
						breakInnerFetcherLoop = true;
					}
					else if (lastPrdOffset != mBasePeriodOffset && AdState::IN_ADBREAK_AD_NOT_PLAYING == mCdaiObject->mAdState)
					{
						// In adbreak, but somehow Ad is not playing. Need to check whether the position reached the next Ad start.
						adStateChanged = onAdEvent(AdEvent::BASE_OFFSET_CHANGE);
						if (adStateChanged)
							breakInnerFetcherLoop = true;
					}
					// We are in any ad-related state (IN_ADBREAK_AD_PLAYING, IN_ADBREAK_AD_NOT_PLAYING,
					// IN_ADBREAK_AD_READY2PLAY, IN_ADBREAK_WAIT2CATCHUP, or OUTSIDE_ADBREAK_WAIT4ADS).
					// Before transitioning to the next ad or base period, wait for any in-flight
					// fragment downloads to complete.
					if (breakInnerFetcherLoop)
					{
						aamp->GetAampTrackWorkerManager()->WaitForCompletionWithTimeout(MAX_WAIT_TIMEOUT_MS, [this]() {
							if (mIsLiveManifest)
							{
								if (eAAMPSTATUS_OK != UpdateMPD())
								{
									AAMPLOG_DEBUG("Failed to refresh MPD");
								}
							}
						});
						AAMPLOG_INFO("[CDAI]: In-flight downloads for period[%s] drained. Transitioning to next period.", mBasePeriodId.c_str());
						break;
					}
					lastPrdOffset = mBasePeriodOffset;
				}

				// This sleep will hit when there is no content to download and cache is not full
				// and refresh interval timeout not reached . To Avoid tight loop adding a min delay
				aamp->interruptibleMsSleep(50);
			} // Loop 2: end of while loop (!exitFetchLoop)
			if(exitFetchLoop)
			{
				break;
			}
			// Skip iterator reset and continue with appropriate period based on rate or ad state
			resetIterator = false;
			// If we moved into an ad within the period mostly happens during rewind on partial ads, advance without incrementing the iterator.
			// Added check for IN_ADBREAK_AD_PLAYING to confirm this particular case.
			if (AdState::IN_ADBREAK_WAIT2CATCHUP == mCdaiObject->mAdState ||
				(AdState::IN_ADBREAK_AD_PLAYING == mCdaiObject->mAdState && adStateChanged))
			{
				if (mCdaiObject && mCdaiObject->mCurAds && mCdaiObject->mCurAdIdx >= 0 &&
					mCdaiObject->mCurAdIdx < mCdaiObject->mCurAds->size() &&
					AdState::IN_ADBREAK_WAIT2CATCHUP == mCdaiObject->mAdState &&
					mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).cancelled)
				{
					// If last played ad got cancelled, re-align the pts offset
					AdjustPtsOffsetAfterAdCancellation();
				}
				continue; // Need to finish all the ads in current before period change
			}
			if (mPlayRate > AAMP_RATE_PAUSE)
			{
				mIterPeriodIndex++;
			}
			else
			{
				mIterPeriodIndex--;
			}
			// Finished segments in the current period. Get the duration of that period.
			// Needed for live playback where timeline can increase dynamically.
			UpdatePtsOffset(false);
		}
		else
		{
			AAMPLOG_WARN("StreamAbstractionAAMP_MPD: null mpd");
		}
	} // Loop 1
	while (!exitFetchLoop);
	AAMPLOG_MIL("FetcherLoop done");
}


/**
 * @fn AdvanceTsbFetch
 * @param[in] trackIdx - trackIndex
 * @param[in] trickPlay - trickplay flag
 * @param[in] delta - delta for skipping fragments
 * @param[out] waitForFreeFrag - waitForFreeFragmentAvailable flag
 * @param[out] bCacheFullState - cache status for track
 *
 * @return bool - true if a segment was found and cached, false otherwise
 */
bool StreamAbstractionAAMP_MPD::AdvanceTsbFetch(int trackIdx, bool trickPlay, double delta, bool &waitForFreeFrag, bool &bCacheFullState)
{
	class MediaStreamContext *pMediaStreamContext = mMediaStreamContext[trackIdx].get();
	AampMediaType mediaType = (AampMediaType) trackIdx;
	AampTSBSessionManager* tsbSessionManager = aamp->GetTSBSessionManager();
	std::shared_ptr<AampTsbReader> tsbReader;
	if(tsbSessionManager)
	{
		tsbReader = tsbSessionManager->GetTsbReader(mediaType);
	}
	bool isAllowNextFrag = true;
	bool fragmentCached {false};
	const int activeCacheSize = static_cast<int>(pMediaStreamContext->GetCachedFragmentSize());

	if (waitForFreeFrag && !trickPlay)
	{
		AAMPPlayerState state = aamp->GetState();
		if(ISCONFIGSET(eAAMPConfig_SuppressDecode))
		{
			state = eSTATE_PLAYING;
		}
		if(state == eSTATE_PLAYING)
		{
			waitForFreeFrag = false;
		}
		else
		{
			int timeoutMs = -1;
			if(bCacheFullState &&
				(pMediaStreamContext->numberOfFragmentsCached == activeCacheSize))
			{
				timeoutMs = MAX_WAIT_TIMEOUT_MS;
			}
			isAllowNextFrag = pMediaStreamContext->WaitForCachedFragmentInjected(timeoutMs, &abortTsbReader);
		}
	}

	if (isAllowNextFrag && tsbReader)
	{
			bool waitForInitFragmentSpace = false;
			// profile not changed and not at EOS
			if(!pMediaStreamContext->profileChanged && tsbReader->TrackEnabled() && !tsbReader->IsEos())
			{
				const int numFreeFragments = activeCacheSize - pMediaStreamContext->numberOfFragmentsCached;
				fragmentCached = tsbSessionManager->PushNextTsbFragment(pMediaStreamContext, numFreeFragments);
				AAMPLOG_TRACE("[%s] Fragment %s", GetMediaTypeName((AampMediaType)trackIdx), fragmentCached ? "cached" : "not cached");
				// A fragment that brings a new init fragment needs more than one free slot. Wait for the injector to
				// free one, rather than letting the TsbReader take the failure for the end of the TSB and wait for new content.
				waitForInitFragmentSpace = !fragmentCached && (eMEDIATYPE_VIDEO == mediaType) &&
					(numFreeFragments > 0) && (numFreeFragments < TSB_FRAGMENTS_NEEDED_WITH_INIT) &&
					(activeCacheSize >= TSB_FRAGMENTS_NEEDED_WITH_INIT);
			}
			if (waitForInitFragmentSpace)
			{
				AAMPLOG_TRACE("[%s] Waiting for cache space for init and media fragment", GetMediaTypeName(mediaType));
				(void)pMediaStreamContext->WaitForCachedFragmentInjected(MAX_WAIT_TIMEOUT_MS, &abortTsbReader, TSB_FRAGMENTS_NEEDED_WITH_INIT);
			}
			else if(pMediaStreamContext->numberOfFragmentsCached != activeCacheSize && bCacheFullState)
			{
				bCacheFullState = false;
			}
	}
	return fragmentCached;
}

/**
 * @brief Sleep in the TsbReader, returning early when the reader is aborted
 */
void StreamAbstractionAAMP_MPD::TsbReaderSleep(int timeMs)
{
	if (aamp->DownloadsAreEnabled())
	{
		std::unique_lock<std::mutex> lock(mTsbReaderAbortMutex);
		(void)mTsbReaderAbortCond.wait_for(lock, std::chrono::milliseconds(timeMs), [this] { return abortTsbReader.load(); });
	}
}

/**
 * @brief Ask the TsbReader to exit and wake it up if it is sleeping
 */
void StreamAbstractionAAMP_MPD::AbortTsbReader()
{
	{
		std::lock_guard<std::mutex> lock(mTsbReaderAbortMutex);
		abortTsbReader = true;
	}
	mTsbReaderAbortCond.notify_all();
}

/**
 * @brief Reads and caches fragments from AampTsbSessionManager
 */
void StreamAbstractionAAMP_MPD::TsbReader()
{
	aamp_setThreadName("aampTsbReader");
	bool exitLoop = false;
	bool trickPlay = (AAMP_NORMAL_PLAY_RATE != aamp->rate);
	bool waitForFreeFrag = true;
	//bool mpdChanged = false;
	//int direction = 1;
	double delta = 0;
	//bool adStateChanged = false;
	// Read the first trickplay fragments back to back, so the sink has the frames it needs to start presenting sooner
	int unpacedReads = trickPlay ? TSB_READER_TRICKPLAY_STARTUP_BURST : 0;

	AAMPLOG_MIL("aamp: ready to read fragments");
	/*
	 * Ready to collect fragments
	 */
	do
	{
		// playback
		std::array<bool, AAMP_TRACK_COUNT>cacheFullStatus;
		cacheFullStatus.fill(false);
		AampTSBSessionManager* tsbSessionManager = aamp->GetTSBSessionManager();
		if(NULL != tsbSessionManager)
		{
			while (!exitLoop)
			{
				if(abortTsbReader)
				{
					AAMPLOG_INFO("Exit TsbReader due to abort");
					exitLoop = true;
					break;
				}
				bool segmentFound {false};
				for (const AampMediaType mediaType : mActiveTracks.Load().Reversed())
				{
					cacheFullStatus[mediaType] = true;
					if (!tsbSessionManager->GetTsbReader(mediaType)->IsEos())
					{
						bool trackSegmentFound = AdvanceTsbFetch(mediaType, trickPlay, delta, waitForFreeFrag, cacheFullStatus[mediaType]);
						segmentFound = segmentFound || trackSegmentFound;
					}
				}

				if(abortTsbReader)
				{
					AAMPLOG_INFO("Exit TsbReader due to abort");
					exitLoop = true;
					break;
				}
				tsbSessionManager->LockReadMutex();
				bool vEOS = tsbSessionManager->GetTsbReader(eMEDIATYPE_VIDEO)->IsEos();
				bool aEOS = tsbSessionManager->GetTsbReader(eMEDIATYPE_AUDIO)->IsEos();
				tsbSessionManager->UnlockReadMutex();
				if(vEOS || aEOS)
				{
					bool breakLoop = false;
					// For Slow motion, its better to keep the playback in TSB mode, since chunk injection could get stalled
					// Hence slow motion will never hit EOS, once TSB data shows up, vEOS will be cleared
					if(AAMP_NORMAL_PLAY_RATE != aamp->rate && AAMP_SLOWMOTION_RATE != aamp->rate && vEOS)
					{
						// Mark trickplay EOS and inform injector to perform seek or seek to live
						AAMPLOG_INFO("Reader at EOS while trickplay");
						mMediaStreamContext[eMEDIATYPE_VIDEO]->eosReached = true;
						mMediaStreamContext[eMEDIATYPE_VIDEO]->AbortWaitForCachedAndFreeFragment(false);
						breakLoop = true;
					}
					if((vEOS && aEOS && (eTUNETYPE_SEEKTOLIVE == mTuneType)) || breakLoop)
					{

						// In the case of seeking to the Live edge, exit the reader and transfer control to the FetcherLoop.
						// For trick play scenarios, terminate the loop to proceed with end-of-stream processing.
						AAMPLOG_INFO("EOS - Exit TsbReader due to live edge seek");
						exitLoop = true;
						break;
					}
					AAMPLOG_INFO("EOS detected (video=%d, audio=%d) - Wait for next fragment", vEOS, aEOS);
					TsbReaderSleep(500);
				}
				if(cacheFullStatus[eMEDIATYPE_VIDEO] || (vEOS && !aEOS))
				{
					int trackIdx = (vEOS && !aEOS) ? eMEDIATYPE_AUDIO : eMEDIATYPE_VIDEO;
					// play cache is full , wait until cache is available to inject next, max wait of MAX_WAIT_TIMEOUT_MS
					(void)mMediaStreamContext[trackIdx]->WaitForCachedFragmentInjected(MAX_WAIT_TIMEOUT_MS, &abortTsbReader);
				}
				else
				{
					if (segmentFound)
					{
						if (unpacedReads > 0)
						{
							unpacedReads--;
						}
						else
						{
							TsbReaderSleep(50);				//To Avoid tight loop adding a small delay
						}
					}
					// AAMP could reach the end of the TSB only when doing FF (rate > AAMP_NORMAL_PLAY_RATE)
					else if (aamp->rate > AAMP_NORMAL_PLAY_RATE)
					{
						// All the segments in TSB have been sent to gstreamer, wait for new fragments to be available in TSB
						tsbSessionManager->WaitForVideoTsbContentOrAbort();
					}
					else
					{
						AAMPLOG_WARN("No segment found for rate <= AAMP_NORMAL_PLAY_RATE");
					}
				}
			} // Loop 2 : TSB FetchLoop
		}
	}
	while (!exitLoop);
	AAMPLOG_MIL("TsbReader done");
}

/**
 * @brief Check new early available periods
 */
void StreamAbstractionAAMP_MPD::GetAvailableVSSPeriods(std::vector<IPeriod*>& PeriodIds)
{
	//for(IPeriod* tempPeriod : mpd->GetPeriods())
	int numPeriods = (int)PeriodIds.size();
	for(int periodIter = 0; periodIter < numPeriods; periodIter++)
	{
		IPeriod *tempPeriod	=	PeriodIds.at(periodIter);
		if (STARTS_WITH_IGNORE_CASE(tempPeriod->GetId().c_str(), VSS_DASH_EARLY_AVAILABLE_PERIOD_PREFIX))
		{
			if((1 == tempPeriod->GetAdaptationSets().size()) && IsEmptyPeriod(periodIter))
			{
				if(std::find(mEarlyAvailablePeriodIds.begin(), mEarlyAvailablePeriodIds.end(), tempPeriod->GetId()) == mEarlyAvailablePeriodIds.end())
				{
					PeriodIds.push_back(tempPeriod);
				}
			}
		}
	}
}

/**
 * @brief Check new non-VSS early available periods from manifest
 */
void StreamAbstractionAAMP_MPD::GetEarlyAvailablePeriods(std::vector<IPeriod*>& PeriodIds, AampMPDParseHelperPtr mpdParseHelper)
{
   if (!mpdParseHelper)
   {
	   AAMPLOG_WARN("Skipping early available period detection due to null MPD parse helper");
	   return;
   }

	const IMPD *manifestMpd = mpdParseHelper->getMPD();
	if (!manifestMpd)
	{
		AAMPLOG_WARN("Skipping early available period detection due to null MPD");
		return;
	}

	const std::vector<IPeriod*> &allPeriods = manifestMpd->GetPeriods();
	if (allPeriods.empty())
	{
		return;
	}

	int periodIter = static_cast<int>(allPeriods.size()) - 1;
	IPeriod *tempPeriod = allPeriods.at(periodIter);
	if (!tempPeriod)
		return;
	if (STARTS_WITH_IGNORE_CASE(tempPeriod->GetId().c_str(), VSS_DASH_EARLY_AVAILABLE_PERIOD_PREFIX))
		return;
	if (!tempPeriod->GetAdaptationSets().empty() && mpdParseHelper->IsEmptyPeriod(periodIter, false))
	{
		if (std::find(mEarlyAvailablePeriodIds.begin(), mEarlyAvailablePeriodIds.end(), tempPeriod->GetId()) == mEarlyAvailablePeriodIds.end())
		{
			AAMPLOG_INFO("Found new non-VSS early available period candidate: id=%s index=%d", tempPeriod->GetId().c_str(), periodIter);
			PeriodIds.push_back(tempPeriod);
		}
	}
}

/**
 * @fn UpdateMPD
 * @param init flag to indicate whether call is from init\
 * @return AAMPStatusType
 */
AAMPStatusType StreamAbstractionAAMP_MPD::UpdateMPD(bool init)
{
	AAMPStatusType ret = AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR;

	if(mIsLiveManifest)
	{
		// let all the track threads to pause for manifest update
		AampMPDDownloader *dnldInstance = aamp->GetMPDDownloader();
		// Get the Manifest with a wait of Manifest Timeout time
		ManifestDownloadResponsePtr tmpManifestDnldRespPtr ;
		// No wait needed , pick the manifest from top of the Q
		tmpManifestDnldRespPtr  = dnldInstance->GetManifest(false, 0);
		// Need to check if same last Manifest is given or new refresh happened
		if( tmpManifestDnldRespPtr->mMPDStatus == AAMPStatusType::eAAMPSTATUS_OK )
		{
			if(tmpManifestDnldRespPtr->mMPDInstance != mManifestDnldRespPtr->mMPDInstance)
			{
				// Drain before taking the primary track mutex to keep it free during the ad download; GetMPDFromManifest waits again for any later fulfilment.
				if (ISCONFIGSET(eAAMPConfig_EnableClientDai) && mCdaiObject)
				{
					mCdaiObject->WaitForAdFulfilmentIdle();
				}
				// Exclude ABR profile changes while updating the current period.
				auto lock = LockAbrMediaStreamContext();
				mManifestDnldRespPtr = std::move(tmpManifestDnldRespPtr);
				ret = GetMPDFromManifest(mManifestDnldRespPtr , false);
				// if no parse error
				if(ret == AAMPStatusType::eAAMPSTATUS_OK)
				{
					AAMPLOG_INFO("Got Manifest Updated . Continue with Fetcherloop");
					// mCurrentPeriodIdx, mNumberOfPeriods based on mBasePeriodId
					ret = IndexNewMPDDocument();
					// A live to static transition (e.g. a finished recording) can enable VOD iframe synthesis
					// without a change of period or adaptation sets, so StreamSelection() is not rerun
					if ((ret == AAMPStatusType::eAAMPSTATUS_OK) && mUpdateManifestState)
					{
						UpdateTrickplaySupport(mCurrentPeriod, true);
					}
				}
			}
		}
	}
	return ret;
}

/**
 * @brief Check for VSS tags
 * @retval bool true if found, false otherwise
 */
bool StreamAbstractionAAMP_MPD::CheckForVssTags()
{
	bool isVss = false;
	IMPDElement* nodePtr = mpd;

	if (!nodePtr)
	{
		AAMPLOG_ERR("API Failed due to Invalid Arguments");
	}
	else
	{
		// get the VSS URI for comparison
		std::string schemeIdUriVss = GETCONFIGVALUE(eAAMPConfig_SchemeIdUriVssStream);
		for (INode* childNode : nodePtr->GetAdditionalSubNodes())
		{
			const std::string& name = childNode->GetName();
			if (name == SUPPLEMENTAL_PROPERTY_TAG)
			{
				if (childNode->HasAttribute("schemeIdUri"))
				{
					// VSS stream should read config independent of RFC availability and compare for URI
					const std::string& schemeIdUri = childNode->GetAttributeValue("schemeIdUri");
					if (schemeIdUri == schemeIdUriVss)
					{
						if (childNode->HasAttribute("value"))
						{
							std::string value = childNode->GetAttributeValue("value");
							mCommonKeyDuration = std::stoi(value);
							AAMPLOG_INFO("Received Common Key Duration : %d of VSS stream", mCommonKeyDuration);
							if (aamp->mDRMLicenseManager)
							{
								AampDRMLicenseManager *licenseManager = aamp->mDRMLicenseManager;
								licenseManager->SetCommonKeyDuration(mCommonKeyDuration);
							}
							isVss = true;
						}
					}
				}
			}
		}
	}

	return isVss;
}

/**
 * @brief GetVssVirtualStreamID from manifest
 * @retval return Virtual stream ID string
 */
std::string StreamAbstractionAAMP_MPD::GetVssVirtualStreamID()
{
	std::string ret;
	IMPDElement* nodePtr = mpd;

	if (!nodePtr)
	{
		AAMPLOG_ERR("API Failed due to Invalid Arguments");
	}
	else
	{
		for (auto* childNode : mpd->GetProgramInformations())
		{
				for (auto infoNode : childNode->GetAdditionalSubNodes())
				{
					std::string subNodeName;
					std::string ns;
					ParseXmlNS(infoNode->GetName(), ns, subNodeName);
					const std::string& infoNodeType = infoNode->GetAttributeValue("type");
					if ((subNodeName == "ContentIdentifier") && (infoNodeType == "URI" || infoNodeType == "URN"))
					{
						if (infoNode->HasAttribute("value"))
						{
							std::string value = infoNode->GetAttributeValue("value");
							if (value.find(VSS_VIRTUAL_STREAM_ID_PREFIX) != std::string::npos)
							{
								ret = value.substr(sizeof(VSS_VIRTUAL_STREAM_ID_PREFIX)-1);
								AAMPLOG_INFO("Parsed Virtual Stream ID from manifest:%s", ret.c_str());
								break;
							}
						}
					}
				}
			if (!ret.empty())
			{
				break;
			}
		}
	}
	return ret;
}

/**
 * @brief Init webvtt subtitle parser for sidecar caption support
 * @param webvtt data
 */
void StreamAbstractionAAMP_MPD::InitSubtitleParser(char *data)
{
	mSubtitleParser = this->RegisterSubtitleParser_CB(eSUB_TYPE_WEBVTT);
	if (mSubtitleParser)
	{
		double position = aamp->GetPositionSeconds();
		AAMPLOG_WARN("sending init to webvtt parser %.3f", position);
		mSubtitleParser->init(position,0);
		mSubtitleParser->mute(false);
		AAMPLOG_INFO("sending data");
		if (data != NULL)
			mSubtitleParser->processData(data,strlen(data),0,0);
	}

}

/**
 * @brief Reset subtitle parser created for sidecar caption support
 */
void StreamAbstractionAAMP_MPD::ResetSubtitle()
{
	if (mSubtitleParser)
	{
		mSubtitleParser->reset();
		mSubtitleParser = NULL;
	}
}

/**
 * @brief Mute subtitles on puase
 */
void StreamAbstractionAAMP_MPD::MuteSubtitleOnPause()
{
	if (mSubtitleParser)
	{
		mSubtitleParser->pause(true);
		mSubtitleParser->mute(true);
	}
}

/**
 * @brief Resume subtitle on play
 * @param mute status
 * @param webvtt data
 */
void StreamAbstractionAAMP_MPD::ResumeSubtitleOnPlay(bool mute, char *data)
{
	if (mSubtitleParser)
	{
		mSubtitleParser->pause(false);
		mSubtitleParser->mute(mute);
		if (data != NULL)
			mSubtitleParser->processData(data,strlen(data),0,0);
	}
}

/**
 * @brief Mute/unmute subtitles
 * @param mute/unmute
 */
void StreamAbstractionAAMP_MPD::MuteSidecarSubtitles(bool mute)
{
	if (mSubtitleParser)
		mSubtitleParser->mute(mute);
}

/**
 * @brief Resume subtitle after seek
 * @param mute status
 * @param webvtt data
 */
void  StreamAbstractionAAMP_MPD::ResumeSubtitleAfterSeek(bool mute, char *data)
{
	mSubtitleParser = this->RegisterSubtitleParser_CB(eSUB_TYPE_WEBVTT);
	if (mSubtitleParser)
	{
		mSubtitleParser->updateTimestamp(seekPosition*1000);
		mSubtitleParser->mute(mute);
		if (data != NULL)
			mSubtitleParser->processData(data,strlen(data),0,0);
	}

}

/**
 * @brief StreamAbstractionAAMP_MPD Destructor
 */
StreamAbstractionAAMP_MPD::~StreamAbstractionAAMP_MPD()
{
	aamp->initialManifestFetchInProgress=false;

	// Unregister the MPD download callback BEFORE destroying tracks so the
	// notifier thread cannot fire MPDUpdateCallbackExec() on a destroyed track.

	AampMPDDownloader *dnldInstance = aamp->GetMPDDownloader();
	mManifestUpdateHandleFlag       =       false;
	dnldInstance->UnRegisterCallback();

	// Do not reorder: destroy the contexts after UnRegisterCallback() and before CurlTerm().
	for (auto &context : mMediaStreamContext)
	{
		context.reset();
	}

	{
		auto syncLock = aamp->SyncLock();

		// mStreamInfo is now a vector and will be automatically destroyed
		deIndexTileInfo(indexedTileInfo);
		if(!thumbnailtrack.empty())
		{
			for(int i = 0; i < thumbnailtrack.size() ; i++)
			{
				StreamInfo *tmp = thumbnailtrack[i];
				SAFE_DELETE(tmp);
			}
		}

		aamp->CurlTerm(eCURLINSTANCE_VIDEO, DEFAULT_CURL_INSTANCE_COUNT);
		aamp->GetLLDashServiceData()->clear();
		aamp->SetLowLatencyServiceConfigured(false);
	}
	mManifestDnldRespPtr = nullptr;
}

void StreamAbstractionAAMP_MPD::StartFromOtherThanAampLocalTsb(void)
{
	aamp->mDRMLicenseManager->setSessionMgrState(SessionMgrState::eSESSIONMGR_ACTIVE);
	try
	{
		// Attempting to assign to a running thread will cause std::terminate(), not an exception
		if(!fragmentCollectorThreadID.joinable())
		{
			fragmentCollectorThreadID = std::thread(&StreamAbstractionAAMP_MPD::FetcherLoop, this);
			AAMPLOG_INFO("Thread created for FetcherLoop [%zx]", GetPrintableThreadID(fragmentCollectorThreadID));
		}
		else
		{
			AAMPLOG_INFO("FetcherLoop thread already running, not creating a new one");
		}
	}
	catch (std::exception &e)
	{
		AAMPLOG_ERR("Thread allocation failed for FetcherLoop : %s ", e.what());
	}

	if(aamp->IsPlayEnabled())
	{
		for (const AampMediaType mediaType : mActiveTracks.Load())
		{
			aamp->ResumeTrackInjection(mediaType);
			// TODO: This could be moved to StartInjectLoop, but due to lack of testing will keep it here for now
			if(mMediaStreamContext[mediaType]->playContext)
			{
				mMediaStreamContext[mediaType]->playContext->reset();
			}
			mMediaStreamContext[mediaType]->StartInjectLoop();
		}
	}
}

void StreamAbstractionAAMP_MPD::StartFromAampLocalTsb(void)
{
	aamp->ResetTrackDiscontinuityIgnoredStatus();
	aamp->UnblockWaitForDiscontinuityProcessToComplete();
	mTrackState = eDISCONTINUITY_FREE;
	for (const AampMediaType mediaType : mActiveTracks.Load())
	{
		// Flush fragments cached during Live SLD
		mMediaStreamContext[mediaType]->FlushFetchedFragments();

		// Flush fragments from mCachedFragment
		mMediaStreamContext[mediaType]->FlushFragments();

		// For seek to live, we will employ chunk cache and hence size has to be increased to max
		// For other tune types, we don't need chunks so revert to max cache fragment size

		if ((mTuneType == eTUNETYPE_SEEKTOLIVE) && (aamp->GetLLDashChunkMode()))
		{
			mMediaStreamContext[mediaType]->SetCachedFragmentSize(static_cast<size_t>(mMediaStreamContext[mediaType]->maxLLDCachedFragmentsPerTrack));
		}
		else
		{
			mMediaStreamContext[mediaType]->SetCachedFragmentSize(static_cast<size_t>(GETCONFIGVALUE(eAAMPConfig_MaxFragmentCached)));
		}

		mMediaStreamContext[mediaType]->eosReached = false;
		if(aamp->IsPlayEnabled())
		{
			aamp->ResumeTrackInjection(mediaType);
			// TODO: This could be moved to StartInjectLoop, but due to lack of testing will keep it here for now
			if(mMediaStreamContext[mediaType]->playContext)
			{
				mMediaStreamContext[mediaType]->playContext->reset();
			}
			mMediaStreamContext[mediaType]->StartInjectLoop(); ///TBD
		}
	}
	try
	{
		if (!tsbReaderThreadID.joinable())
		{
			{
				std::lock_guard<std::mutex> lock(mTsbReaderAbortMutex);
				abortTsbReader = false;
			}
			tsbReaderThreadID = std::thread(&StreamAbstractionAAMP_MPD::TsbReader, this);
			AAMPLOG_INFO("Thread created for TsbReader [%zx]", GetPrintableThreadID(tsbReaderThreadID));
		}
		else
		{
			AAMPLOG_WARN("Attempt to create TsbReader thread while thread is running");
		}
	}
	catch(const std::exception& e)
	{
		AAMPLOG_ERR("Thread allocation failed for TsbReader : %s ", e.what());
	}
}

void StreamAbstractionAAMP_MPD::Start(void)
{
	if (aamp->IsLocalAAMPTsbInjection())
	{
		StartFromAampLocalTsb();
	}
	else
	{
		StartFromOtherThanAampLocalTsb();
	}
}

/**
 *   @brief  Stops streaming.
 */
void StreamAbstractionAAMP_MPD::Stop(bool clearChannelData)
{

	if(aamp->initialManifestFetchInProgress)
	{
		AAMPLOG_WARN("Clearing initialManifestFetchInProgress flag since we are stopping stream abstraction");
	}
	aamp->initialManifestFetchInProgress = false;

	if (!aamp->IsLocalAAMPTsb() || aamp->mAampTsbLanguageChangeInProgress)
	{
		aamp->DisableDownloads();
		mCdaiObject->AbortWaitForNextAdResolved();
		aamp->mAampTsbLanguageChangeInProgress = false;
	}

	ReassessAndResumeAudioTrack(true);
	AbortWaitForAudioTrackCatchup(false);
	// Change order of stopping threads. Collector thread has to be stopped at the earliest
	// There is a chance fragment collector is processing StreamSelection() which can change mActiveTracks
	// and Enabled() status of MediaTrack momentarily.
	// Call AbortWaitForCachedAndFreeFragment() to unblock collector thread from WaitForFreeFragmentAvailable
	if (tsbReaderThreadID.joinable())
	{
		// Before the track waits are aborted below: the TsbReader checks this flag together with its cache waits,
		// so it exits instead of starting another wait that nothing would release
		AbortTsbReader();
	}
	for (int iTrack = 0; iTrack < mMaxTracks; iTrack++)
	{
		MediaStreamContext *track = mMediaStreamContext[iTrack].get();
		if(track)
		{
			if(track->playContext)
			{
				track->playContext->abort();
			}
			if(!aamp->IsLocalAAMPTsb())
			{
				track->AbortWaitForCachedAndFreeFragment(true);
			}
			else
			{
				track->AbortWaitForCachedFragment();
				if (track->IsLocalTSBInjection())
				{
					// TSBReader could be waiting indefinitely WaitForCachedFragmentInjected, this will unblock the same
					track->AbortWaitForCachedFragmentInjected();
				}
			}
		}
	}

	// Latency monitoring is disabled in PrivateInstanceAAMP::TeardownStream
	if (!aamp->DownloadsAreEnabled())
	{
		aamp->GetAampTrackWorkerManager()->StopWorkers();
		// Signal collector thread to exit wait for manifest update if waiting
		AbortWaitForManifestUpdate();
		if (fragmentCollectorThreadID.joinable())
		{
			fragmentCollectorThreadID.join();
		}
		ClearWorkers();
	}

	if(tsbReaderThreadID.joinable())
	{
		AAMPLOG_INFO("Abort TsbReader");
		// Unblock TsbReader if it is waiting for new video TSB content
		if (AampTSBSessionManager *tsbMgr = aamp->GetTSBSessionManager())
		{
			tsbMgr->NotifyVideoTsbWaiters();
		}
		// Signal TsbReader thread to exit wait for manifest update if waiting
		AbortWaitForManifestUpdate();
		tsbReaderThreadID.join();
		AAMPLOG_INFO("Joined tsbReaderThreadID");
	}

	for (int iTrack = 0; iTrack < mMaxTracks; iTrack++)
	{
		MediaStreamContext *track = mMediaStreamContext[iTrack].get();
		if(track)
		{
			aamp->StopTrackInjection((AampMediaType) iTrack, true);
			track->StopInjectLoop();
			if(!ISCONFIGSET(eAAMPConfig_GstSubtecEnabled))
			{
				if (iTrack == eMEDIATYPE_SUBTITLE && track->mSubtitleParser)
				{
					track->mSubtitleParser->reset();
				}
			}
			/* Once playing back from TSB we only stop on new tune / retune, or for
				LLD when returning to normal rate at the live edge (done in cacheFragment).
				So avoid clearing the flag unless we are stopping for a new tune / retune. */
			if (aamp->IsLocalAAMPTsb() && clearChannelData)
			{
				track->SetLocalTSBInjection(false);
			}
			track->IDX.Clear();
		}
	}

	if (!aamp->IsLocalAAMPTsb())
	{
		StreamSink *sink = AampStreamSinkManager::GetInstance().GetStreamSink(aamp);
		if (sink)
		{
			sink->ClearProtectionEvent();
		}
	}

	if (!aamp->DownloadsAreEnabled())
	{
		aamp->EnableDownloads();
	}

	if (clearChannelData)
	{
		// Stop the ad loop if it is running on player stop
		mCdaiObject->StopFulfillAdLoop();
	}
	else if (!aamp->IsLocalAAMPTsb())
	{
		// If we are at local TSB, we don't need to stop ad loop
		mCdaiObject->NotifyAdLoopWait();
	}
}

StreamOutputFormat GetSubtitleFormat(std::string mimeType)
{
	StreamOutputFormat format = FORMAT_SUBTITLE_MP4; // Should I default to INVALID?

	if (!mimeType.compare("application/mp4"))
		format = FORMAT_SUBTITLE_MP4;
	else if (!mimeType.compare("application/ttml+xml"))
		format = FORMAT_SUBTITLE_TTML;
	else if (!mimeType.compare("text/vtt"))
		format = FORMAT_SUBTITLE_WEBVTT;
	else
		AAMPLOG_INFO("Not found mimeType %s", mimeType.c_str());

	AAMPLOG_DEBUG("Returning format %d for mimeType %s", format, mimeType.c_str());

	return format;
}

/**
 * @brief Get output format of stream.
 *
 */
void StreamAbstractionAAMP_MPD::GetStreamFormat(StreamOutputFormat &primaryOutputFormat, StreamOutputFormat &audioOutputFormat, StreamOutputFormat &subtitleOutputFormat)
{
	StreamOutputFormat videoFormat = FORMAT_ISO_BMFF; // Default format
	StreamOutputFormat audioFormat = FORMAT_ISO_BMFF;
	if (ISCONFIGSET(eAAMPConfig_UseMp4Demux))
	{
		const std::string videoCodec = GetCurrentCodec(eMEDIATYPE_VIDEO);
		const std::string audioCodec = GetCurrentCodec(eMEDIATYPE_AUDIO);
		// AampMp4Demuxer consumes the container and feeds elementary streams, so the sink needs
		// the codec format rather than FORMAT_ISO_BMFF. Predict it from the manifest so the appsrc
		// is created with the correct caps and gstreamer autoplugs its decoder chain once, during
		// preroll - the same sequence the qtdemux path gets for free.
		//
		// Reporting FORMAT_UNKNOWN instead means the appsrc is created with no caps at all, and
		// the real caps only arrive from SetStreamCaps() after the init segment is parsed, on an
		// already-running pipeline. That forces gstreamer to re-link downstream while the first
		// data push is already in flight, and when the autoplug loses that race the push lands on
		// an unlinked pad and the pipeline dies with "not-linked (-1)".
		//
		// FORMAT_UNKNOWN is still the fallback for codecs AampMp4Demuxer does not recognise
		// (see the maps in AampUtils.cpp). DRM protection does not gate this lookup; clear and
		// protected assets use the same codec mapping.
		videoFormat = GetMp4DemuxVideoFormatForCodec(videoCodec.c_str());
		audioFormat = GetMp4DemuxAudioFormatForCodec(audioCodec.c_str());

		// Audio-only content is carried in the video slot.
		// If audio codec is absent on AUDIO slot, derive it from the video slot codec.
		if (audioCodec.empty() && !videoCodec.empty() && audioFormat == FORMAT_UNKNOWN)
		{
			const StreamOutputFormat videoSlotAsAudioFormat = GetMp4DemuxAudioFormatForCodec(videoCodec.c_str());
			if (videoSlotAsAudioFormat != FORMAT_UNKNOWN)
			{
				audioFormat = videoSlotAsAudioFormat;
				AAMPLOG_INFO("Audio-only fallback: derived audioFormat %d from video slot codec '%s'", audioFormat, videoCodec.c_str());
				if (videoFormat == FORMAT_UNKNOWN)
				{
					videoFormat = videoSlotAsAudioFormat;
					AAMPLOG_INFO("Audio-only MPD: remapped video slot output format to audio format %d", videoFormat);
				}
			}
		}
	}
	// primaryOutputFormat configures the video sink, so it follows the video slot
	if(mMediaStreamContext[eMEDIATYPE_VIDEO] && mMediaStreamContext[eMEDIATYPE_VIDEO]->enabled )
	{
		primaryOutputFormat = videoFormat;
	}
	else
	{
		primaryOutputFormat = FORMAT_INVALID;
	}
	if(mMediaStreamContext[eMEDIATYPE_AUDIO] && mMediaStreamContext[eMEDIATYPE_AUDIO]->enabled )
	{
		audioOutputFormat = audioFormat;
	}
	else
	{
		audioOutputFormat = FORMAT_INVALID;
	}

	// The check for PTS restamp enabled is a hack.
	// For cases where subtitles is enabled mid-playback, we need to configure the pipeline at the beginning. FORMAT_SUBTITLE_MP4 will be set
	// TODO: We need to remove this in future
	if (mMediaStreamContext[eMEDIATYPE_SUBTITLE])
	{
		if (mMediaStreamContext[eMEDIATYPE_SUBTITLE]->enabled || ISCONFIGSET(eAAMPConfig_EnablePTSReStamp))
		{
			AAMPLOG_WARN("Entering GetCurrentMimeType");
			auto mimeType = GetCurrentMimeType(eMEDIATYPE_SUBTITLE);
			if (!mimeType.empty())
			{
				subtitleOutputFormat = GetSubtitleFormat(std::move(mimeType));
			}
			// Ensure thatsubtitleOutputFormat is set to FORMAT_INVALID rather than FORMAT_SUBTITLE_MP4 when
			// presenting inband CC with PTS restamping enabled
			else if(isInBandCcAvailable())
			{
				subtitleOutputFormat = FORMAT_INVALID;
			}
			else
			{
				AAMPLOG_INFO("mimeType empty");
				// Mp4Demux is skipped for subtitles
				subtitleOutputFormat = FORMAT_SUBTITLE_MP4;
			}
		}
		else
		{
			subtitleOutputFormat = FORMAT_INVALID;
		}

		// If subtitles are not enabled, we need to have an init fragment to inject otherwise
		// a complete pipeline cannot be created; and Rialto will not start playing video
		if (!mMediaStreamContext[eMEDIATYPE_SUBTITLE]->enabled && aamp->UsingRialto())
		{
			auto subtitleHeader = AampStreamSinkManager::GetInstance().GetMediaHeader(eMEDIATYPE_SUBTITLE);
			if(subtitleHeader && !subtitleHeader->mimeType.empty())
			{
				subtitleOutputFormat = GetSubtitleFormat(subtitleHeader->mimeType);
				AAMPLOG_INFO("Using saved subtitle mime type, subtitleOutputFormat = %d", subtitleOutputFormat);
			}
			else
			{
				subtitleOutputFormat = FORMAT_INVALID;
			}
		}
	}
	else
	{
		subtitleOutputFormat = FORMAT_INVALID;
	}
}

/**
 *   @brief Return MediaTrack of requested type
 *
 *   @retval MediaTrack pointer.
 */
MediaTrack* StreamAbstractionAAMP_MPD::GetMediaTrack(TrackType type)
{
	return mMediaStreamContext[type].get();
}

TrackType StreamAbstractionAAMP_MPD::GetPrimaryTrackType() const
{
	// Audio-only content is carried in the video slot (see StreamSelection)
	return eTRACK_VIDEO;
}

AampMediaType StreamAbstractionAAMP_MPD::PrimaryMediaType() const
{
	// TrackType and AampMediaType share their first values, as GetMediaTrack() relies on
	return static_cast<AampMediaType>(GetPrimaryTrackType());
}

MediaStreamContext *StreamAbstractionAAMP_MPD::PrimaryMediaStreamContext() const
{
	return mMediaStreamContext[PrimaryMediaType()].get();
}

std::unique_lock<std::recursive_mutex> StreamAbstractionAAMP_MPD::LockAbrMediaStreamContext()
{
	std::unique_lock<std::recursive_mutex> lock;
	MediaStreamContext *abrContext = PrimaryMediaStreamContext();
	if (abrContext)
	{
		lock = std::unique_lock<std::recursive_mutex>(abrContext->mMediaStreamContextMutex);
	}
	return lock;
}

double StreamAbstractionAAMP_MPD::GetBufferedDuration()
{
	MediaTrack *primary = GetMediaTrack(GetPrimaryTrackType());
	double retval = -1.0;
	if (primary && primary->enabled)
	{
		retval = primary->GetBufferedDuration();
	}
	return retval;
}


/**
 * @brief Get current stream position.
 *
 * Note: The stream position is sometimes an absolute position (seconds from 1970)
 * and sometimes a relative position (seconds from tuning).
 *
 * @retval current position of stream.
 */
double StreamAbstractionAAMP_MPD::GetStreamPosition()
{
	return seekPosition;
}

/**
 * @brief Get Period Start Time.
 *
 * @retval Period Start Time.
 */
double StreamAbstractionAAMP_MPD::GetFirstPeriodStartTime(void)
{
	return mFirstPeriodStartTime;
}

/**
 * @brief Gets number of profiles
 * @retval number of profiles
 */
int StreamAbstractionAAMP_MPD::GetProfileCount()
{
	int ret = 0;
	bool isFogTsb = mIsFogTSB && !mAdPlayingFromCDN;

	if(isFogTsb)
	{
		ret = (int)mBitrateIndexVector.size();
	}
	else
	{
		ret = GetABRManager().getProfileCount();
	}
	return ret;
}


/**
 * @brief Get profile index for TsbBandwidth
 * @retval profile index of the current bandwidth
 */
int StreamAbstractionAAMP_MPD::GetProfileIndexForBandwidth( BitsPerSecond mTsbBandwidth)
{
	int profileIndex = 0;
	bool isFogTsb = mIsFogTSB && !mAdPlayingFromCDN;

	if(isFogTsb)
	{
			std::vector<BitsPerSecond>::iterator it = std::find(mBitrateIndexVector.begin(), mBitrateIndexVector.end(), mTsbBandwidth);

			if (it != mBitrateIndexVector.end())
			{
					// Get index of _element_ from iterator
					profileIndex = (int)std::distance(mBitrateIndexVector.begin(), it);
			}
	}
	else
	{
			profileIndex = GetABRManager().getBestMatchedProfileIndexByBandWidth((int)mTsbBandwidth);
	}
	return profileIndex;
}

/**
 *   @brief Get stream information of a profile from subclass.
 *
 *   @retval stream information corresponding to index.
 */
StreamInfo *StreamAbstractionAAMP_MPD::GetStreamInfo(int idx)
{
	StreamInfo *result = nullptr;
	bool isFogTsb = mIsFogTSB && !mAdPlayingFromCDN;
	if (isFogTsb)
	{
		// Direct index access for FOG TSB
		if (idx >= 0 && idx < static_cast<int>(mStreamInfo.size()))
		{
			result = &mStreamInfo[idx];
		}
		else
		{
			AAMPLOG_ERR("GetStreamInfo: Invalid index %d, available profiles: %zu",
						idx, mStreamInfo.size());
		}
	}
	else
	{
		// Non-FOG TSB: use ABR manager to get user data index
		int profileIndex = 0;

		if (GetProfileCount() && !aamp->IsFogTSBSupported())
		{
			profileIndex = GetABRManager().getUserDataOfProfile(idx);
		}

		if (profileIndex >= 0 && profileIndex < static_cast<int>(mStreamInfo.size()))
		{
			result = &mStreamInfo[profileIndex];
		}
		else
		{
			AAMPLOG_ERR("GetStreamInfo: Invalid userData index %d for profile %d, available profiles: %zu",
						profileIndex, idx, mStreamInfo.size());
		}
	}

	return result;
}

/**
 *   @brief  Get (restamped) PTS of first sample.
 *
 *   @retval PTS of first sample, restamped if PTS restamping is enabled.
 */
double StreamAbstractionAAMP_MPD::GetFirstPTS()
{
	AampTSBSessionManager* tsbSessionManager = aamp->GetTSBSessionManager();
	std::shared_ptr<AampTsbReader> reader = nullptr;
	double firstPTS = 0;
	double restampedPTS = 0;
	AampTime ptsOffset = 0;

	if (tsbSessionManager)
	{
		MediaTrack *primary = GetMediaTrack(GetPrimaryTrackType());
		if (!primary)
		{
			AAMPLOG_WARN("Primary track unavailable, cannot determine if local tsb injection");
		}
		else if (primary->IsLocalTSBInjection())
		{
			reader = tsbSessionManager->GetTsbReader(PrimaryMediaType());
		}
		else
		{
			AAMPLOG_TRACE("Not local TSB injection");
		}
	}

	if (reader)
	{
		firstPTS = reader->GetFirstPTS();
		// PTS restamping is always enabled for TSB
		ptsOffset = reader->GetFirstPTSOffset();
	}
	else
	{
		firstPTS = mFirstPTS;
		if (ISCONFIGSET(eAAMPConfig_EnablePTSReStamp))
		{
			ptsOffset = mPTSOffset;
		}
	}
	// AampMp4Demuxer restamps ALL trickplay PTS starting from 0.0 — applies to both TSB and
	// non-TSB paths. Override firstPTS (and clear any PTS offset) after both paths above.
	if (ISCONFIGSET(eAAMPConfig_UseMp4Demux) && (aamp->rate != AAMP_NORMAL_PLAY_RATE))
	{
		firstPTS = 0.0;
		ptsOffset = {};
		AAMPLOG_INFO("Mp4demux trickplay: overriding firstPTS to 0.0 (restamped by AampMp4Demuxer, rate=%.2f)", aamp->rate);
	}

	restampedPTS = firstPTS + ptsOffset.inSeconds();
	AAMPLOG_INFO("Restamped first pts:%lf, firstPTS:%lf, ptsOffsetSec:%lf", restampedPTS, firstPTS, ptsOffset.inSeconds());

	return restampedPTS;
}

/**
 *   @brief  Get PTS offset for MidFragment Seek
 *
 *   @return seek PTS offset for midfragment seek
 */
double StreamAbstractionAAMP_MPD::GetMidSeekPosOffset()
{
	return mVideoPosRemainder;
}

/**
 *   @brief  Get Start time PTS of first sample.
 *
 *   @retval start time of first sample
 */
double StreamAbstractionAAMP_MPD::GetStartTimeOfFirstPTS()
{
	AampTSBSessionManager* tsbSessionManager = aamp->GetTSBSessionManager();
	double startTime = mStartTimeOfFirstPTS;
	MediaTrack *primary = GetMediaTrack(GetPrimaryTrackType());
	if (tsbSessionManager && primary && primary->IsLocalTSBInjection())
	{
		startTime = 0;
	}
	return startTime;
}

/**
 * @brief Get index of profile corresponds to bandwidth
 * @retval profile index
 */
int StreamAbstractionAAMP_MPD::GetBWIndex(BitsPerSecond bitrate)
{
	int topBWIndex = 0;
	int profileCount = GetProfileCount();
	if (profileCount)
	{
		for (int i = 0; i < (int)profileCount; i++)
		{
			StreamInfo *streamInfo = &mStreamInfo[i];
			if (!streamInfo->isIframeTrack && streamInfo->enabled && streamInfo->bandwidthBitsPerSecond > bitrate)
			{
				--topBWIndex;
			}
		}
	}
	return topBWIndex;
}

/**
 * @brief To get the available video bitrates.
 * @ret available video bitrates
 */
std::vector<BitsPerSecond> StreamAbstractionAAMP_MPD::GetVideoBitrates(void)
{
	std::vector<BitsPerSecond> bitrates;
	int profileCount = GetProfileCount();
	bitrates.reserve(profileCount);
	if (profileCount)
	{
		for (int i = 0; i < mProfileCount; i++)
		{
			StreamInfo *streamInfo = &mStreamInfo[i];
			if (!streamInfo->isIframeTrack && streamInfo->enabled)
			{
				bitrates.push_back(streamInfo->bandwidthBitsPerSecond);
			}
		}
		if (bitrates.size() != profileCount)
		{
			AAMPLOG_WARN("Mismatch in bitrateList, list size:%zu and profileCount:%d", bitrates.size(), profileCount);
		}
	}
	return bitrates;
}

/*
* @brief Gets Max Bitrate available for current playback.
* @ret max video bitrate
*/
BitsPerSecond StreamAbstractionAAMP_MPD::GetMaxBitrate()
{
	BitsPerSecond maxBitrate = 0;
	if( mIsFogTSB )
	{
		maxBitrate = mMaxTSBBandwidth;
	}
	else
	{

		maxBitrate = StreamAbstractionAAMP::GetMaxBitrate();
	}
	return maxBitrate;
}


/**
 * @brief To get the available audio bitrates.
 * @ret available audio bitrates
 */
std::vector<BitsPerSecond> StreamAbstractionAAMP_MPD::GetAudioBitrates(void)
{
	std::vector<BitsPerSecond> audioBitrate;
	int trackSize = (int)mAudioTracks.size();
	if(trackSize)
	{
		audioBitrate.reserve(trackSize);
		std::vector<AudioTrackInfo>::iterator itr;

		for(itr = mAudioTracks.begin(); itr != mAudioTracks.end(); itr++)
		{
			audioBitrate.push_back(itr->bandwidth);
		}
	}
	return audioBitrate;
}

static void indexThumbnails(dash::mpd::IMPD *mpd, int thumbIndexValue, std::vector<TileInfo> &indexedTileInfo,std::vector<StreamInfo*> &thumbnailtrack,StreamAbstractionAAMP_MPD* mpdInstance)
{
	bool trackEmpty = thumbnailtrack.empty();
	AampMPDParseHelper *MPDParseHelper = nullptr;
	MPDParseHelper  = new AampMPDParseHelper();
	MPDParseHelper->Initialize(mpd);
	FragmentDescriptor fragmentDescriptor;

	if(trackEmpty || indexedTileInfo.empty())
	{
		int w = 1, h = 1, bandwidth = 0, periodIndex = 0;
		bool isAdPeriod = true, done = false;
		double adDuration = 0;
		long int prevStartNumber = -1;
		const std::vector<IBaseUrl *>& mpdBaseUrls = mpd->GetBaseUrls();
		{
			for(IPeriod* tempPeriod : mpd->GetPeriods())
			{
				const std::vector<IAdaptationSet *>& adaptationSets = tempPeriod->GetAdaptationSets();
				const std::vector<IBaseUrl *>& PeriodBaseUrls = tempPeriod->GetBaseURLs();
				int adSize = (int)adaptationSets.size();
				for(int j =0; j < adSize; j++)
				{
					if(MPDParseHelper->IsContentType(adaptationSets.at(j), eMEDIATYPE_IMAGE) )
					{
						isAdPeriod = false;
						const std::vector<IBaseUrl *>& adapBaseUrls = adaptationSets.at(j)->GetBaseURLs();
						const std::vector<IRepresentation *>& representation = adaptationSets.at(j)->GetRepresentation();
						for (int repIndex = 0; repIndex < representation.size(); repIndex++)
						{
							const dash::mpd::IRepresentation *rep = representation.at(repIndex);
							fragmentDescriptor.ClearMatchingBaseUrl();
							fragmentDescriptor.AppendMatchingBaseUrl(&mpdBaseUrls);
							fragmentDescriptor.AppendMatchingBaseUrl(&PeriodBaseUrls);
							fragmentDescriptor.AppendMatchingBaseUrl(&adapBaseUrls);
							fragmentDescriptor.AppendMatchingBaseUrl( &rep->GetBaseURLs() );
							const std::vector<INode *>& subnodes = rep->GetAdditionalSubNodes();
							PeriodElement periodElement(adaptationSets.at(j), rep);
							for (unsigned i = 0; i < subnodes.size() && !done; i++)
							{
								INode *xml = subnodes[i];
								if(xml != NULL)
								{
									if (xml->GetName() == "EssentialProperty")
									{
										if (xml->HasAttribute("schemeIdUri"))
										{
											const std::string& schemeUri = xml->GetAttributeValue("schemeIdUri");
											if (schemeUri == "http://dashif.org/guidelines/thumbnail_tile")
											{
												AAMPLOG_TRACE("schemeuri = thumbnail_tile");
											}
											else
											{
												AAMPLOG_WARN("skipping schemeUri %s", schemeUri.c_str());
											}
										}
										if(xml->HasAttribute("value"))
										{
											const std::string& value = xml->GetAttributeValue("value");
											if(!value.empty())
											{
												sscanf(value.c_str(), "%dx%d",&w,&h);
												AAMPLOG_WARN("value=%dx%d",w,h);
												done = true;
											}
										}
									}
									else
									{
										AAMPLOG_WARN("skipping name %s", xml->GetName().c_str());
									}
								}
								else
								{
									AAMPLOG_WARN("xml is null");  //CID:81118 - Null Returns
								}
							}	// end of sub node loop
							bandwidth = rep->GetBandwidth();
							if(thumbIndexValue < 0 || trackEmpty)
							{
								std::string mimeType = periodElement.GetMimeType();
								StreamInfo *tmp = new StreamInfo;
								tmp->bandwidthBitsPerSecond = (long) bandwidth;
								tmp->resolution.width = rep->GetWidth();
								tmp->resolution.height = rep->GetHeight();
								if((tmp->resolution.width == 0) && (tmp->resolution.height == 0))
								{
									IAdaptationSet *adaptationSet = adaptationSets.at(j);
									tmp->resolution.width = adaptationSet->GetWidth();
									tmp->resolution.height = adaptationSet->GetHeight();
								}
								tmp->resolution.width /= w;
								tmp->resolution.height /= h;
								tmp->baseUrl = fragmentDescriptor.GetMatchingBaseUrl();
								thumbnailtrack.push_back(tmp);
								AAMPLOG_TRACE("Thumbnailtrack bandwidth=%" BITSPERSECOND_FORMAT " width=%d height=%d", tmp->bandwidthBitsPerSecond, tmp->resolution.width, tmp->resolution.height);
							}
							if((thumbnailtrack.size() > thumbIndexValue) && thumbnailtrack[thumbIndexValue]->bandwidthBitsPerSecond == (long)bandwidth)
							{
								const ISegmentTemplate *segRep = NULL;
								const ISegmentTemplate *segAdap = NULL;
								segAdap = adaptationSets.at(j)->GetSegmentTemplate();
								segRep = representation.at(repIndex)->GetSegmentTemplate();
								SegmentTemplates segmentTemplates(segRep, segAdap);
								if( segmentTemplates.HasSegmentTemplate() )
								{
									const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
									uint32_t timeScale = segmentTemplates.GetTimescale();
									long int startNumber = segmentTemplates.GetStartNumber();
									std::string media = segmentTemplates.Getmedia();
									if (segmentTimeline)
									{
										AAMPLOG_TRACE("segment timeline");
										std::vector<ITimeline *>&timelines = segmentTimeline->GetTimelines();
										int timeLineIndex = 0;
										uint64_t durationMs = 0;
										std::string RepresentationID = rep->GetId();
										while (timeLineIndex < timelines.size())
										{
											if( prevStartNumber == startNumber )
											{
												/* TODO: This is temporary workaround for MT Ad streams which has redundant tile information
												   This entire condition has to be removed once the manifest is fixed. */
												timeLineIndex++;
												startNumber++;
												continue;
											}
											ITimeline *timeline = timelines.at(timeLineIndex);
											if(timeScale != 0)
											{
												double startTime = (timeline->GetStartTime() /(double)timeScale);  //CID:170361 - Unintended integer division
												int repeatCount = timeline->GetRepeatCount();
												uint32_t timelineDurationMs = ComputeFragmentDuration(timeline->GetDuration(),timeScale);
												while( repeatCount-- >= 0 )
												{
													std::string tmedia = media;
													TileInfo tileInfo;
													tileInfo.startTime = startTime + ( adDuration / timeScale) ;
													AAMPLOG_TRACE("timeLineIndex[%d] size [%zu] updated durationMs[%" PRIu64 "] startTime:%f adDuration:%f repeatCount:%d",  timeLineIndex, timelines.size(), durationMs, startTime, adDuration, repeatCount);

													startTime += ( timelineDurationMs );
													replace(tmedia,"RepresentationID",RepresentationID);
													replace(tmedia, "Number", startNumber);
													tileInfo.url = std::move(tmedia);
													tileInfo.layout.posterDuration = ((double)segmentTemplates.GetDuration()) / (timeScale * w * h);
													tileInfo.layout.tileSetDuration = ComputeFragmentDuration(timeline->GetDuration(), timeScale);
													tileInfo.layout.numRows = h;
													tileInfo.layout.numCols = w;
													AAMPLOG_TRACE("TileInfo - StartTime:%f posterDuration:%f tileSetDuration:%f numRows:%d numCols:%d",tileInfo.startTime,tileInfo.layout.posterDuration,tileInfo.layout.tileSetDuration,tileInfo.layout.numRows,tileInfo.layout.numCols);
													indexedTileInfo.push_back(tileInfo);
													startNumber++;
												}
												timeLineIndex++;
											}
										} // end of timeLine loop
										prevStartNumber = startNumber - 1;
									}
									else
									{
										// Segment base.
										AAMPLOG_TRACE("segment template");
										uint64_t tDuration = 0; //duration of 1 tile
										uint64_t duration = segmentTemplates.GetDuration();
										uint32_t imgTimeScale = timeScale ? timeScale : 1;
										long int tNumber = 1; //tile Number
										int totalTiles = 0; // total number of tiles in a period
										std::string RepresentationID = rep->GetId();
										double periodStartTime = MPDParseHelper->GetPeriodStartTime(periodIndex,mpdInstance->mLastPlaylistDownloadTimeMs);
										double periodDuration = MPDParseHelper->aamp_GetPeriodDuration(periodIndex,mpdInstance->mLastPlaylistDownloadTimeMs)/1000;
										tDuration = duration/imgTimeScale;//tile duration
										if(tDuration != 0)
										{
											if (MPDParseHelper->GetLiveTimeFragmentSync())
											{
												startNumber += (long)((periodStartTime - MPDParseHelper->GetAvailabilityStartTime()) / tDuration);
											}
											double tStartTime =  periodStartTime + (tNumber-1)*tDuration;
											totalTiles = periodDuration/tDuration;
											AAMPLOG_TRACE("Thumbnail track total tiles in period = %d , periodStartTime = %f periodDuration = %f ",totalTiles,periodStartTime,periodDuration);

											while(totalTiles-- > 0)
											{
												std::string tmedia = media;
												TileInfo tileInfo;
												tileInfo.startTime = tStartTime;
												tStartTime += tDuration; //increment the nextStartTime by TileDuration
												replace(tmedia,"RepresentationID",RepresentationID);
												replace(tmedia,"Number",startNumber);
												tileInfo.url = std::move(tmedia);
												tileInfo.layout.posterDuration = (tDuration/(w*h));
												tileInfo.layout.tileSetDuration = tDuration;
												tileInfo.layout.numRows = h;
												tileInfo.layout.numCols = w;
												AAMPLOG_TRACE("TileInfo - StartTime:%f posterDuration:%f tileSetDuration:%f numRows:%d numCols:%d url : %s",tileInfo.startTime,tileInfo.layout.posterDuration,tileInfo.layout.tileSetDuration,tileInfo.layout.numRows,tileInfo.layout.numCols,tileInfo.url.c_str());
												indexedTileInfo.push_back(tileInfo);
												startNumber++;
											}
										}
									}
								}
							}
						}// end of representation loop
					}// if content type is IMAGE
				}// end of adaptation set loop
				if((thumbIndexValue < 0) && done)
				{
					break;
				}
				if ( isAdPeriod )
				{
					adDuration += MPDParseHelper->aamp_GetPeriodDuration(periodIndex, 0);
				}
				isAdPeriod = true;
				periodIndex++;
			}	// end of Period loop
		}	// end of thumbnail track size
	}
	AAMPLOG_WARN("Exiting");
	SAFE_DELETE(MPDParseHelper);
}

/**
 * @brief To get the available thumbnail tracks.
 * @ret available thumbnail tracks.
 */
std::vector<StreamInfo*> StreamAbstractionAAMP_MPD::GetAvailableThumbnailTracks(void)
{
	if(thumbnailtrack.empty())
	{
		indexThumbnails(mpd, -1, indexedTileInfo, thumbnailtrack,this);
	}
	return thumbnailtrack;
}

/**
 * @fn SetThumbnailTrack
 * @brief Function to set thumbnail track for processing
 *
 * @return bool true on success.
 */
bool StreamAbstractionAAMP_MPD::SetThumbnailTrack(int thumbnailIndex)
{
	bool ret = false;
	if(aamp->mthumbIndexValue != thumbnailIndex)
	{
		if(thumbnailIndex < thumbnailtrack.size() || thumbnailtrack.empty())
		{
			deIndexTileInfo(indexedTileInfo);
			indexThumbnails(mpd, thumbnailIndex, indexedTileInfo, thumbnailtrack,this);
			if(!indexedTileInfo.empty())
			{
				aamp->mthumbIndexValue = thumbnailIndex;
				ret = true;
			}
		}
	}
	else
	{
		ret = true;
	}
	return ret;
}

/**
 * @fn GetThumbnailRangeData
 * @brief Function to fetch the thumbnail data.
 *
 * @return Updated vector of available thumbnail data.
 */
std::vector<ThumbnailData> StreamAbstractionAAMP_MPD::GetThumbnailRangeData(double tStart, double tEnd, std::string *baseurl, int *raw_w, int *raw_h, int *width, int *height)
{
	std::vector<ThumbnailData> data;
	if(indexedTileInfo.empty())
	{
		if(aamp->mthumbIndexValue >= 0)
		{
			AAMPLOG_WARN("calling indexthumbnail");
			deIndexTileInfo(indexedTileInfo);
			indexThumbnails(mpd, aamp->mthumbIndexValue, indexedTileInfo, thumbnailtrack,this);
		}
		else
		{
			AAMPLOG_WARN("Exiting. Thumbnail track not configured!!!.");
			return data;
		}
	}

	ThumbnailData tmpdata;
	double totalSetDuration = 0;
	bool updateBaseParam = true;
	for(int i = 0; i< indexedTileInfo.size(); i++)
	{
		TileInfo &tileInfo = indexedTileInfo[i];
		tmpdata.t = tileInfo.startTime;
		if( tmpdata.t > tEnd )
		{
			break;
		}
		double tileSetEndTime = tmpdata.t + tileInfo.layout.tileSetDuration;
		totalSetDuration += tileInfo.layout.tileSetDuration;
		if( tileSetEndTime < tStart )
		{
			continue;
		}
		tmpdata.url = tileInfo.url;
		tmpdata.d = tileInfo.layout.posterDuration;
		bool done = false;
		for( int row=0; row<tileInfo.layout.numRows && !done; row++ )
		{
			for( int col=0; col<tileInfo.layout.numCols && !done; col++ )
			{
				double tNext = tmpdata.t+tileInfo.layout.posterDuration;
				if( tNext >= tileSetEndTime )
				{
					tmpdata.d = tileSetEndTime - tmpdata.t;
					done = true;
				}
				if( tEnd >= tmpdata.t && tStart < tNext  )
				{
					tmpdata.x = col * thumbnailtrack[aamp->mthumbIndexValue]->resolution.width;
					tmpdata.y = row * thumbnailtrack[aamp->mthumbIndexValue]->resolution.height;
					data.push_back(tmpdata);
				}
				tmpdata.t = tNext;
			}
		}
		if(updateBaseParam)
		{
			updateBaseParam = false;
			std::string url = thumbnailtrack[aamp->mthumbIndexValue]->baseUrl;
			if(url.empty())
			{
				url = aamp->GetManifestUrl();
			}
			else
			{
				aamp_ResolveURL(url, aamp->GetManifestUrl(), thumbnailtrack[aamp->mthumbIndexValue]->baseUrl.c_str(), false);
			}
			*baseurl = url.substr(0,url.find_last_of("/\\")+1);
			*width = thumbnailtrack[aamp->mthumbIndexValue]->resolution.width;
			*height = thumbnailtrack[aamp->mthumbIndexValue]->resolution.height;
			*raw_w = thumbnailtrack[aamp->mthumbIndexValue]->resolution.width * tileInfo.layout.numCols;
			*raw_h = thumbnailtrack[aamp->mthumbIndexValue]->resolution.height * tileInfo.layout.numRows;
		}
	}
	return data;
}

/**
 *   @brief  Stops injecting fragments to StreamSink.
 */
void StreamAbstractionAAMP_MPD::StopInjection(void)
{
	//invoked at times of discontinuity. Audio injection loop might have already exited here
	ReassessAndResumeAudioTrack(true);
	for (int iTrack = 0; iTrack < mMaxTracks; iTrack++)
	{
		MediaStreamContext *track = mMediaStreamContext[iTrack].get();
		if(track)
		{
			if(track->playContext)
			{
				track->playContext->abort();
			}
			track->AbortWaitForCachedFragment();
			aamp->StopTrackInjection((AampMediaType) iTrack, true);
			track->StopInjectLoop();
		}
	}
}

/**
 * @brief Send any cached init fragments to be injected on disabled streams to generate the pipeline
 */
void StreamAbstractionAAMP_MPD::SendMediaHeaders()
{
	for (int iTrack = 0; iTrack < mMaxTracks; iTrack++)
	{
		MediaStreamContext *track = mMediaStreamContext[iTrack].get();
		if(track && !track->Enabled())
		{
			auto header = AampStreamSinkManager::GetInstance().GetMediaHeader(iTrack);
			if(header)
			{
				AAMPLOG_INFO("Track is disabled; url for init segment found: %s", header->url.c_str());
				std::vector<uint8_t> initSegment;
				std::string effectiveUrl;
				int http_error{};
				if (aamp->GetFile(header->url, (AampMediaType) iTrack, initSegment, effectiveUrl, http_error, NULL, NULL, eCURLINSTANCE_VIDEO + iTrack))
				{
					aamp->SendStreamTransfer((AampMediaType) iTrack, initSegment, 0, 0, 0, 0, true, false);
				}
				else
				{
					AAMPLOG_ERR("Failed to download init segment: %s", header->url.c_str());
				}
				AampStreamSinkManager::GetInstance().RemoveMediaHeader(iTrack);

				// Update the header with injected set
				header->injected = true;
				AampStreamSinkManager::GetInstance().AddMediaHeader(iTrack, std::move(header));
			}
		}
	}
}

/**
 *   @brief  Start injecting fragments to StreamSink.
 */
void StreamAbstractionAAMP_MPD::StartInjection(void)
{
	mTrackState = eDISCONTINUITY_FREE;

	SendMediaHeaders();
	for (const AampMediaType mediaType : mActiveTracks.Load())
	{
		MediaStreamContext *track = mMediaStreamContext[mediaType].get();
		if(track && track->Enabled())
		{
			aamp->ResumeTrackInjection(mediaType);
			// TODO: This could be moved to StartInjectLoop, but due to lack of testing will keep it here for now
			if(track->playContext)
			{
				track->playContext->reset();
			}
			track->StartInjectLoop();
		}
	}
}


void StreamAbstractionAAMP_MPD::SetCDAIObject(CDAIObject *cdaiObj)
{
	if(cdaiObj)
	{
		CDAIObjectMPD *cdaiObjMpd = static_cast<CDAIObjectMPD *>(cdaiObj);
		mCdaiObject = cdaiObjMpd->GetPrivateCDAIObjectMPD();
	}
}
/**
 *   @brief Check whether the period has any valid ad.
 *
 */
bool StreamAbstractionAAMP_MPD::isAdbreakStart(IPeriod *period, uint64_t &startMS, std::vector<EventBreakInfo> &eventBreakVec)
{
	const std::vector<IEventStream *> &eventStreams = period->GetEventStreams();
	bool ret = false;
	uint32_t duration = 0;
	bool isScteEvent = false;
	for(auto &eventStream: eventStreams)
	{
		cJSON* root = cJSON_CreateObject();
		if(root)
		{
			for(auto &attribute : eventStream->GetRawAttributes())
			{
				cJSON_AddStringToObject(root, attribute.first.c_str(), attribute.second.c_str());
			}
			cJSON *eventsRoot = cJSON_AddArrayToObject(root,"Event");
			for(auto &event: eventStream->GetEvents())
			{
				cJSON *item;
				cJSON_AddItemToArray(eventsRoot, item = cJSON_CreateObject() );
				//Currently for linear assets only the SCTE35 events having 'duration' tag present are considered for generating timedMetadata Events.
				//For VOD assets the events are generated irrespective of the 'duration' tag present or not
				if(event)
				{
					bool eventHasDuration = false;

					for(auto &attribute : event->GetRawAttributes())
					{
						cJSON_AddStringToObject(item, attribute.first.c_str(), attribute.second.c_str());
						if (attribute.first == "duration")
						{
							eventHasDuration = true;
						}
					}

					// Try and get the PTS presentation time from the event (and convert to ms)
					uint64_t presentationTime = event->GetPresentationTime();
					if (presentationTime)
					{
						presentationTime *= 1000;

						uint64_t ts = eventStream->GetTimescale();
						if (ts > 1)
						{
							presentationTime /= ts;
						}
					}

					for(auto &evtChild: event->GetAdditionalSubNodes())
					{
						std::string prefix = "scte35:";
						if(evtChild != NULL)
						{
							if(evtChild->HasAttribute("xmlns") && "http://www.scte.org/schemas/35/2016" == evtChild->GetAttributeValue("xmlns"))
							{
								//scte35 namespace defined here. Hence, this & children don't need the prefix 'scte35'
								prefix = "";
							}

							if(prefix+"Signal" == evtChild->GetName())
							{
								isScteEvent = true;

								bool processEvent = true;

								bool modifySCTEProcessing = ISCONFIGSET(eAAMPConfig_EnableSCTE35PresentationTime);
								if (modifySCTEProcessing)
								{
									// Assuming the comment above is correct then we should really check for a duration tag
									// rather than duration=0. We will do this to send all the SCTE events in
									// the manifest even ones with duration=0
									processEvent = (!mIsLiveManifest || eventHasDuration);
								}

								if(processEvent)
								{
									for(auto &signalChild: evtChild->GetNodes())
									{
										if(signalChild && prefix+"Binary" == signalChild->GetName())
										{
											uint32_t timeScale = 1;
											if(eventStream->GetTimescale() > 1)
											{
												timeScale = eventStream->GetTimescale();
											}
											//With the current implementation, ComputeFragmentDuration returns 2000 when the event->GetDuration() returns '0'
											//This is not desirable for VOD assets (for linear event->GetDuration() with 0 value will not bring the control to this point)
											if(0 != event->GetDuration())
											{
												duration = ComputeFragmentDuration(event->GetDuration(), timeScale) * 1000; //milliseconds
											}
											else
											{
												//Control gets here only for VOD with no duration data for the event, here set 0 as duration instead of the default 2000
												duration = 0;
											}
											std::string scte35 = signalChild->GetText();
											if(0 != scte35.length())
											{
												bool isValidDAIEvent = parseAndValidateSCTE35(scte35);
												bool isProgramImmediateResumption = parseAndValidateSCTE35ProgramResumption(scte35);
												processEvent = (!mIsLiveManifest || (mIsLiveManifest && ((0 != event->GetDuration()) || isProgramImmediateResumption)));
												if (processEvent)
												{
													EventBreakInfo scte35Event(std::move(scte35), "SCTE35", presentationTime, duration, isValidDAIEvent);
													eventBreakVec.push_back(std::move(scte35Event));
													AAMPLOG_INFO("[CDAI]: Added SCTE35 event with presentationTime: %" PRIu64 " ms, duration: %u ms, isValidDAIEvent: %d", presentationTime, duration, isValidDAIEvent);
													ret = true;
													continue;
												}
												else
												{
													break;
												}
											}
											else
											{
												AAMPLOG_WARN("[CDAI]: Found a scte35:Binary in manifest with empty binary data!!");
											}
										}
										else
										{
											AAMPLOG_WARN("[CDAI]: Found a scte35:Signal in manifest without scte35:Binary!!");
										}
									}
								}
							}
							else
							{
								if(!evtChild->GetName().empty())
								{
									cJSON* childItem;
									cJSON_AddItemToObject(item, evtChild->GetName().c_str(), childItem = cJSON_CreateObject());
									for (auto &signalChild: evtChild->GetNodes())
									{
										if(signalChild && !signalChild->GetName().empty())
										{
											std::string text = signalChild->GetText();
											if(!text.empty())
											{
												cJSON_AddStringToObject(childItem, signalChild->GetName().c_str(), text.c_str());
											}
											for(auto &attributes : signalChild->GetAttributes())
											{
												cJSON_AddStringToObject(childItem, attributes.first.c_str(), attributes.second.c_str());
											}
										}
									}
								}
								else
								{
									cJSON_AddStringToObject(item, "Event", evtChild->GetText().c_str());
								}
							}
						}
						else
						{
							AAMPLOG_WARN("evtChild is null");  //CID:85816 - Null Return
						}
					}
				}
			}
			if(!isScteEvent)
			{
				char* finalData = cJSON_PrintUnformatted(root);
				if(finalData)
				{
					std::string eventStreamStr(finalData);
					cJSON_free(finalData);
					EventBreakInfo eventBreak(std::move(eventStreamStr), "EventStream", 0, duration, false);
					eventBreakVec.push_back(std::move(eventBreak));
					ret = true;
				}
			}
			cJSON_Delete(root);
		}
	}
	return ret;
}

/*
 * @brief CheckAdResolvedStatus
 *
 * @param[in] ads - Ads vector (optional)
 * @param[in] adIdx - AdIndex (optional)
 * @param[in] periodId - periodId (optional)
 */
void StreamAbstractionAAMP_MPD::CheckAdResolvedStatus(AdNodeVectorPtr &ads, int adIdx, const std::string &periodId)
{
	auto waitForAdResolution = [this](int waitTimeMs, const std::string &id = "") -> bool
	{
		if (!id.empty())
		{
			return this->mCdaiObject->WaitForNextAdResolved(waitTimeMs, id);
		}
		return this->mCdaiObject->WaitForNextAdResolved(waitTimeMs);
	};

	// Wait for some time if the ad is not ready yet. The wait time is calculated based on the buffered duration
	// We will wait for the ad to be resolved before proceeding with the playback with a full timeout for backup buffer
	int waitTimeBasedOnBufferedDuration = std::max(0, (int)(GetBufferedDuration() * 1000) - GETCONFIGVALUE(eAAMPConfig_AdFulfillmentTimeout));
	int waitTimeMs = std::min(waitTimeBasedOnBufferedDuration, GETCONFIGVALUE(eAAMPConfig_AdFulfillmentTimeoutMax));
	AAMPLOG_TRACE("[CDAI]: CheckAdResolvedStatus waitTimeMs[%d] bufferedDuration[%f] AdFulfillmentTimeout[%d] AdFulfillmentTimeoutMax[%d]", waitTimeMs, GetBufferedDuration(), GETCONFIGVALUE(eAAMPConfig_AdFulfillmentTimeout), GETCONFIGVALUE(eAAMPConfig_AdFulfillmentTimeoutMax));
	if (ads && adIdx >= 0)
	{
		if (!ads->at(adIdx).resolved)
		{
			AAMPLOG_INFO("[CDAI]: AdIdx[%d] in the AdBreak[%s] is not resolved yet. Waiting for %d ms.", adIdx, ads->at(adIdx).basePeriodId.c_str(), waitTimeMs);
			if (!waitForAdResolution(waitTimeMs))
			{
				AAMPLOG_INFO("[CDAI]: AdIdx[%d] in the AdBreak[%s] wait timed out", adIdx, ads->at(adIdx).basePeriodId.c_str());
				ads->at(adIdx).invalid = true;
			}
		}
	}
	else if (!periodId.empty() && mCdaiObject->isAdBreakObjectExist(periodId))
	{
		AAMPLOG_INFO("[CDAI]: AdBreak[%s] is not resolved yet. Waiting for %d ms.", periodId.c_str(), waitTimeMs);
		if (!waitForAdResolution(waitTimeMs, periodId))
		{
			AAMPLOG_INFO("[CDAI]: AdBreak[%s] wait timed out", periodId.c_str());
		}
	}
}

/**
 * @brief Handling Ad event
 */
bool StreamAbstractionAAMP_MPD::onAdEvent(AdEvent evt)
{
	double adOffset  = 0.0;
	return onAdEvent(evt, adOffset);
}

bool StreamAbstractionAAMP_MPD::onAdEvent(AdEvent evt, double &adOffset)
{
	AAMPCDAIError adErrorCode = eCDAI_ERROR_NONE;
	if(!ISCONFIGSET(eAAMPConfig_EnableClientDai))
	{
		return false;
	}
	// Stitched VOD manifest: all periods are pre-arranged in the MPD.
	// The live-CDAI state machine must not interfere — just play through.
	{
		PrivateCDAIObjectMPD *cdaiMpd = dynamic_cast<PrivateCDAIObjectMPD *>(mCdaiObject);
		if (cdaiMpd && cdaiMpd->mVodManifestStitched)
			return false;
	}
	int basePeriodIdx = mMPDParseHelper->getPeriodIdx(mBasePeriodId);
	if(basePeriodIdx != -1)
	{
		if(IsEmptyPeriod(basePeriodIdx))
		{
			AAMPLOG_WARN("[CDAI] period [%s] is empty not processing adevents if any",mBasePeriodId.c_str());
			return false;
		}
	}
	if (!mCdaiObject)
	{
		return false;
	}
	// A live ad still being fulfilled must be resolved and placed before the break is evaluated.
	mCdaiObject->WaitForAdFulfilmentIdle();
	std::unique_lock<std::recursive_mutex> lock(mCdaiObject->mDaiMtx);
	bool stateChanged = false;
	AdState oldState = mCdaiObject->mAdState;
	AAMPEventType reservationEvt2Send = AAMP_MAX_NUM_EVENTS; //None
	/* Caching the currently playing breakId */
	std::string adbreakId2Send = mCdaiObject->mCurPlayingBreakId;
	AAMPEventType placementEvt2Send = AAMP_MAX_NUM_EVENTS; //None
	std::string adId2Send("");
	uint32_t adPos2Send = 0;
	bool sendImmediate = false;
	std::string reservationEndReason("");
	switch(mCdaiObject->mAdState)
	{
		case AdState::OUTSIDE_ADBREAK:
		case AdState::OUTSIDE_ADBREAK_WAIT4ADS:
			// Default event state or Idle event state is OUTSIDE_ADBREAK
			if(AdEvent::PERIOD_CHANGE == evt || AdEvent::INIT == evt)
			{
				// Getting called from StreamAbstractionAAMP_MPD::Init or from FetcherLoop
				std::string brkId = "";
				int adIdx = mCdaiObject->CheckForAdStart(mPlayRate, (AdEvent::INIT == evt), mBasePeriodId, mBasePeriodOffset, brkId, adOffset);
				// If an adbreak is found for period
				if(!brkId.empty())
				{
					AAMPLOG_INFO("[CDAI] CheckForAdStart found Adbreak[%s] adIdx[%d] mBasePeriodOffset[%lf] adOffset[%lf] SeekOffset:%f.", brkId.c_str(), adIdx, mBasePeriodOffset, adOffset,mCdaiObject->mContentSeekOffset);
					mCdaiObject->mCurPlayingBreakId = brkId;

					// If an ad is found, for the periodOffset
					if(-1 != adIdx && mCdaiObject->mAdBreaks[brkId].ads)
					{
						//Setting  mContentSeekOffset as 0 if player is going to play DAI ad.
						//Otherwise, player will skip initial fragments of DAI ad  sometimes due to the seekoffset.
						//Dai ad playback should start from first fragment.
						mCdaiObject->mContentSeekOffset = 0;

						AdNodeVectorPtr adsToCheck = mCdaiObject->mAdBreaks[brkId].ads;
						lock.unlock();
						// Check if ad is resolved, if not wait
						CheckAdResolvedStatus(adsToCheck, adIdx);
						lock.lock();

						// If the ad is not invalid (failed to reserve), start the ad playback
						if(!(mCdaiObject->mAdBreaks[brkId].ads->at(adIdx).invalid))
						{
							AAMPLOG_WARN("[CDAI]: STARTING ADBREAK[%s] AdIdx[%d] Found at Period[%s].", brkId.c_str(), adIdx, mBasePeriodId.c_str());
							mCdaiObject->mCurAds = mCdaiObject->mAdBreaks[brkId].ads;

							mCdaiObject->mCurAdIdx = adIdx;
							mCdaiObject->mAdState = AdState::IN_ADBREAK_AD_PLAYING;

							for(int i=0; i<adIdx; i++)
							{
								adPos2Send += mCdaiObject->mCurAds->at(i).duration;
							}
						}
						else
						{
							AAMPLOG_WARN("[CDAI]: AdIdx[%d] in the AdBreak[%s] is invalid. Skipping.", adIdx, brkId.c_str());
						}
						reservationEvt2Send = AAMP_EVENT_AD_RESERVATION_START;
						adbreakId2Send = brkId;
						if(AdEvent::INIT == evt)
						{
							sendImmediate = true;
						}
						if(AdState::IN_ADBREAK_AD_PLAYING != mCdaiObject->mAdState)
						{
							AAMPLOG_WARN("[CDAI]: BasePeriodId in Adbreak. But Ad not available. BasePeriodId[%s],Adbreak[%s]", mBasePeriodId.c_str(), brkId.c_str());
							mCdaiObject->mAdState = AdState::IN_ADBREAK_AD_NOT_PLAYING;
						}
						stateChanged = true;
					}
					else
					{
						// On rewind, if the ad is not found at the offset, it could also be a partial ads
						if (mPlayRate < AAMP_RATE_PAUSE && mCdaiObject->mAdBreaks[brkId].ads)
						{
							// This will ensure that we play the ads once the offset reaches a position where ad is available
							mCdaiObject->mAdState = AdState::IN_ADBREAK_AD_NOT_PLAYING;
							stateChanged = true;
						}
						// If an adbreak exists for this basePeriodId, then ads might become available.
						// Only for scenarios where mBasePeriodOffset is zero, we have to wait for the ads to be added by application.
						// Otherwise for partial ad fill, once the ads are played, we will get adIdx as -1 from CheckForAdStart().
						else if (mBasePeriodOffset == 0)
						{
							// If the adbreak is not invalidated, wait for ads to be added and resolved
							if ((mCdaiObject->mAdState != AdState::OUTSIDE_ADBREAK_WAIT4ADS) && !mCdaiObject->mAdBreaks[mBasePeriodId].invalid)
							{
								mCdaiObject->mAdState = AdState::OUTSIDE_ADBREAK_WAIT4ADS;
								stateChanged = true;
								if(mCdaiObject->mAdBreaks[brkId].ads && mCdaiObject->mAdBreaks[brkId].ads->size() > 0)
								{
									AAMPLOG_WARN("[CDAI] ads.size() = %zu breakId = %s mBasePeriodId = %s", mCdaiObject->mAdBreaks[brkId].ads->size(), brkId.c_str(), mBasePeriodId.c_str());
									// We failed to get an ad as its invalid, so we can switch to source content now
									if (mCdaiObject->mAdBreaks[brkId].ads->at(0).invalid)
									{
										mCdaiObject->mAdState = AdState::OUTSIDE_ADBREAK;
										mCdaiObject->ClearCurrentAdBreak();
									}
								}
								else
								{
									AdNodeVectorPtr noAds;	// Only the break id is needed for the wait
									lock.unlock();
									// Wait for some time for the ads to be added
									CheckAdResolvedStatus(noAds, -1, mBasePeriodId);
									lock.lock();
								}
							}
							else
							{
								// Ads are not added or ads failed to resolve, invalidate the adbreak
								AAMPLOG_WARN("[CDAI] AdBreak[%s] is invalidated. Skipping.", mBasePeriodId.c_str());
								mCdaiObject->ClearCurrentAdBreak();
								if(AdState::OUTSIDE_ADBREAK_WAIT4ADS == mCdaiObject->mAdState)
								{
									stateChanged = true;
									mCdaiObject->mAdState = AdState::OUTSIDE_ADBREAK;
								}
							}
						}
					}
				}
				else
				{
					AAMPLOG_INFO("[CDAI] No AdBreak found for period[%s] at offset:%lf", mBasePeriodId.c_str(), mBasePeriodOffset);
					mCdaiObject->ClearCurrentAdBreak();
					if (AdState::OUTSIDE_ADBREAK_WAIT4ADS == mCdaiObject->mAdState)
					{
						stateChanged = true;
						mCdaiObject->mAdState = AdState::OUTSIDE_ADBREAK;
					}
				}
			}
			break;
		case AdState::IN_ADBREAK_AD_NOT_PLAYING:
			if(AdEvent::BASE_OFFSET_CHANGE == evt || AdEvent::PERIOD_CHANGE == evt)
			{
				std::string brkId = "";
				int adIdx = mCdaiObject->CheckForAdStart(mPlayRate, false, mBasePeriodId, mBasePeriodOffset, brkId, adOffset);
				if(!brkId.empty() && (adIdx != -1) && mCdaiObject->mAdBreaks[brkId].ads)
				{
					mCdaiObject->mCurPlayingBreakId = brkId;
					if (mPlayRate >= AAMP_NORMAL_PLAY_RATE)
					{
						// Wait for some time if the ad is not ready yet.
						AdNodeVectorPtr adsToCheck = mCdaiObject->mAdBreaks[brkId].ads;
						lock.unlock();
						CheckAdResolvedStatus(adsToCheck, adIdx);
						lock.lock();
					}
					if(!(mCdaiObject->mAdBreaks[brkId].ads->at(adIdx).invalid))
					{
						AAMPLOG_WARN("[CDAI]: AdIdx[%d] Found at Period[%s].", adIdx, mBasePeriodId.c_str());
						mCdaiObject->mCurAds = mCdaiObject->mAdBreaks[brkId].ads;

						mCdaiObject->mCurAdIdx = adIdx;
						mCdaiObject->mAdState = AdState::IN_ADBREAK_AD_PLAYING;

						for(int i=0; i<adIdx; i++)
						{
							adPos2Send += mCdaiObject->mCurAds->at(i).duration;
						}
						stateChanged = true;
					}
					if(adIdx == (mCdaiObject->mAdBreaks[brkId].ads->size() -1))	//Rewind case only.
					{
						reservationEvt2Send = AAMP_EVENT_AD_RESERVATION_START;
						adbreakId2Send = brkId;
					}
				}
				else if(brkId.empty())
				{
					AAMPLOG_WARN("[CDAI]: ADBREAK[%s] ENDED. Playing the basePeriod[%s].", mCdaiObject->mCurPlayingBreakId.c_str(), mBasePeriodId.c_str());
					mCdaiObject->mAdBreaks[mCdaiObject->mCurPlayingBreakId].mAdFailed = false;
					mCdaiObject->ClearCurrentAdBreak();
					//Base content playing already. No need to jump to offset again.
					mCdaiObject->mAdState = AdState::OUTSIDE_ADBREAK;
					stateChanged = true;
				}
			}
			else
			{
				AAMPLOG_WARN("[CDAI]: Unsupported event[%d] in IN_ADBREAK_AD_NOT_PLAYING state. Ignoring.", static_cast<int>(evt));
			}
			break;
		case AdState::IN_ADBREAK_AD_PLAYING:
			if(AdEvent::AD_FINISHED == evt)
			{
				AAMPLOG_WARN("[CDAI]: Ad finished at Period. Waiting to catchup the base offset.[idx=%d] [period=%s]", mCdaiObject->mCurAdIdx, mBasePeriodId.c_str());
				mCdaiObject->mAdState = AdState::IN_ADBREAK_WAIT2CATCHUP;

				placementEvt2Send = AAMP_EVENT_AD_PLACEMENT_END;
				AdNode &adNode =  mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx);
				adId2Send = adNode.adId;
				for(int i=0; i <= mCdaiObject->mCurAdIdx; i++)
					adPos2Send += mCdaiObject->mCurAds->at(i).duration;
				stateChanged = true;
			}
			else if(AdEvent::AD_FAILED == evt)
			{
				mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).invalid = true;
				AAMPLOG_WARN("[CDAI]: Ad Playback failed. Going to the base period[%s] at offset[%lf].Ad[idx=%d]", mBasePeriodId.c_str(), mBasePeriodOffset,mCdaiObject->mCurAdIdx);
				mCdaiObject->mAdState = AdState::IN_ADBREAK_AD_NOT_PLAYING; //TODO: Vinod, It should be IN_ADBREAK_WAIT2CATCHUP, But you need to fix the catchup check logic.

				placementEvt2Send = AAMP_EVENT_AD_PLACEMENT_ERROR;	//Followed by AAMP_EVENT_AD_PLACEMENT_END
				AdNode &adNode =  mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx);
				adId2Send = adNode.adId;
				sendImmediate = true;
				adPos2Send = 0; //TODO: Vinod, Fix it
				stateChanged = true;
			}

			if(stateChanged)
			{
				for (int iTrack = 0; iTrack < mMaxTracks; iTrack++)
				{
					//after the ad placement, replacing ad manifest url to source manifest url for all the tracks in MediaStreamContext.
					MediaStreamContext *track = mMediaStreamContext[iTrack].get();
					if(track)
					{
						mMediaStreamContext[iTrack]->fragmentDescriptor.manifestUrl = aamp->GetManifestUrl();
					}
				}
			}
			break;
		case AdState::IN_ADBREAK_WAIT2CATCHUP:
			if(-1 == mCdaiObject->mCurAdIdx)
			{
				AAMPLOG_WARN("[CDAI]: BUG! BUG!! BUG!!! We should not come here.AdIdx[-1].");
				mCdaiObject->mAdBreaks[mCdaiObject->mCurPlayingBreakId].mAdFailed = false;
				mCdaiObject->ClearCurrentAdBreak();
				mCdaiObject->mContentSeekOffset = mBasePeriodOffset;
				mCdaiObject->mAdState = AdState::OUTSIDE_ADBREAK;
				stateChanged = true;
				break;
			}
			//In every event, we need to check this.But do it only on the beginning of the fetcher loop. Hence it is the default event
			if(AdEvent::PERIOD_CHANGE == evt)
			{
				// For rewind cases, we don't need to wait for the ad to get placed. The below TODO says otherwise,
				// but not seeing any use of base period offset for rewind in the below logic
				if ((mPlayRate > AAMP_RATE_PAUSE) &&
					!(mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).placed)) //TODO: Vinod, Need to wait till the base period offset is available. 'placed' won't help in case of rewind.
				{
					break;
				}
				//Wait till placement of current ad is completed
				AAMPLOG_WARN("[CDAI]: Current Ad placement Completed. Ready to play next Ad.");
				mCdaiObject->mAdState = AdState::IN_ADBREAK_AD_READY2PLAY;
			}
		case AdState::IN_ADBREAK_AD_READY2PLAY:
			if(AdEvent::PERIOD_CHANGE == evt)
			{
				bool curAdFailed = mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).invalid;	//TODO: Vinod, may need to check boundary.
				bool curAdCancelled = mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).cancelled;
				int prevAdIdx = mCdaiObject->mCurAdIdx;

				GetNextAdInBreak((mPlayRate >= AAMP_NORMAL_PLAY_RATE) ? 1 : -1);

				if(mCdaiObject->mCurAdIdx >= 0 && mCdaiObject->mCurAdIdx < mCdaiObject->mCurAds->size())
				{
					// Wait for some time if the ad is not ready yet.
					AdNodeVectorPtr adsToCheck = mCdaiObject->mCurAds;
					lock.unlock();
					CheckAdResolvedStatus(adsToCheck, mCdaiObject->mCurAdIdx);
					lock.lock();
					if(mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).invalid)
					{
						AAMPLOG_WARN("[CDAI]: AdIdx is invalid. Skipping. AdIdx[%d].", mCdaiObject->mCurAdIdx);
						mCdaiObject->mAdState = AdState::IN_ADBREAK_AD_NOT_PLAYING;
					}
					else
					{
						AAMPLOG_WARN("[CDAI]: Next AdIdx[%d] Found at Period[%s].", mCdaiObject->mCurAdIdx, mBasePeriodId.c_str());
						mCdaiObject->mAdState = AdState::IN_ADBREAK_AD_PLAYING;

						for(int i=0; i<mCdaiObject->mCurAdIdx; i++)
							adPos2Send += mCdaiObject->mCurAds->at(i).duration;
					}
					stateChanged = true;
				}
				else
				{
					if(mPlayRate > AAMP_RATE_PAUSE)
					{
						// For forward playback, we need to wait till the adbreak is placed. Then only we will know which period to change to
						if (!mCdaiObject->mAdBreaks[mCdaiObject->mCurPlayingBreakId].mAdBreakPlaced)
						{
							// This log might cause log flooding, hence changed to trace
							AAMPLOG_TRACE("[CDAI]: All Ads in the ADBREAK[%s] FINISHED. Waiting for the ADBREAK to place.", mCdaiObject->mCurPlayingBreakId.c_str());
							// Moving the state back to IN_ADBREAK_WAIT2CATCHUP, so that we can further wait till adbreak is placed
							mCdaiObject->mAdState = AdState::IN_ADBREAK_WAIT2CATCHUP;
							if (mCdaiObject->mCurAdIdx >= mCdaiObject->mCurAds->size())
							{
								// Change to index back to valid range
								mCdaiObject->mCurAdIdx = prevAdIdx;
							}
							stateChanged = false;
							break;
						}

						mBasePeriodId =	mCdaiObject->mAdBreaks[mCdaiObject->mCurPlayingBreakId].endPeriodId;
						mCdaiObject->mContentSeekOffset = (double)(mCdaiObject->mAdBreaks[mCdaiObject->mCurPlayingBreakId].endPeriodOffset)/ 1000;
					}
					else
					{
						// mCdaiObject->mCurPlayingBreakId is the first period in the Adbreak. Set the previous period as mBasePeriodId to play
						std::string prevPId = "";
						size_t mNumberOfPeriods = mMPDParseHelper->GetNumberOfPeriods();
						for(size_t mIterPeriodIndex=0;mIterPeriodIndex < mNumberOfPeriods;  mIterPeriodIndex++)
						{
							const std::string &pId = mpd->GetPeriods().at(mIterPeriodIndex)->GetId();
							if(mCdaiObject->mCurPlayingBreakId == pId)
							{
								break;
							}
							prevPId = pId;
						}
						if(!prevPId.empty())
						{
							mBasePeriodId = std::move(prevPId);
						} //else, it should play the mBasePeriodId
						mCdaiObject->mContentSeekOffset = 0; //Should continue tricking from the end of the previous period.
					}
					AAMPLOG_WARN("[CDAI]: All Ads in the ADBREAK[%s] FINISHED. Playing the basePeriod[%s] at Offset[%lf].", mCdaiObject->mCurPlayingBreakId.c_str(), mBasePeriodId.c_str(), mCdaiObject->mContentSeekOffset);
					mCdaiObject->mAdBreaks[mCdaiObject->mCurPlayingBreakId].mAdFailed = false;
					// VOD CDAI: mark the break as fully completed for virtual-position accounting.
					if (mCdaiObject->IsVodAdBreak(mCdaiObject->mCurPlayingBreakId))
					{
						mCdaiObject->MarkVodAdBreakCompleted(mCdaiObject->mCurPlayingBreakId);
					}
					reservationEvt2Send = AAMP_EVENT_AD_RESERVATION_END;
					reservationEndReason = GetAdReservationEndReason(curAdFailed, curAdCancelled);
					sendImmediate = curAdFailed;    //Current Ad failed. Hence may not get discontinuity from gstreamer.
					// For a post-roll on a static manifest (cold CDVR/iVOD), mark playback done
					// so SelectSourceOrAdPeriod triggers EOS instead of refreshing the manifest.
					// Must check before mCurPlayingBreakId is cleared below.
					if (mCdaiObject->mAdBreaks[mCdaiObject->mCurPlayingBreakId].mIsPostRollAdBreak)
					{
						mPostRollAdPlaybackDone = true;
						AAMPLOG_INFO("[CDAI] Post-roll ad playback complete. Will trigger EOS path in SelectSourceOrAdPeriod.");
					}
					mCdaiObject->ClearCurrentAdBreak();
					mCdaiObject->mAdState = AdState::OUTSIDE_ADBREAK;	//No more offset check needed. Hence, changing to OUTSIDE_ADBREAK
					stateChanged = true;
				}
			}
			break;
		default:
			break;
	}
	if(stateChanged)
	{
		mAdPlayingFromCDN = false;
		bool fogManifestFailed = false;
		if(AdState::IN_ADBREAK_AD_PLAYING == mCdaiObject->mAdState)
		{
			AdNode &adNode = mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx);
			if(NULL == adNode.mpd)
			{
				//Need to ensure that mpd is available, if not available, download it (mostly from FOG)
				bool finalManifest = false;
				int http_error = 0;
				double downloadTime = 0;
				adNode.mpd = mCdaiObject->GetAdMPD(adNode.url, finalManifest, http_error, downloadTime, adErrorCode, false);
				if(CURLE_ABORTED_BY_CALLBACK == http_error)
				{
					AAMPLOG_WARN("[CDAI]: Ad playback failed. Not able to download Ad manifest. Aborted by callback.");
				}
				if(NULL == adNode.mpd)
				{
					AAMPLOG_WARN("[CDAI]: Ad playback failed. Not able to download Ad manifest from FOG.");
					mCdaiObject->mAdState = AdState::IN_ADBREAK_AD_NOT_PLAYING;
					fogManifestFailed = true;
					if(AdState::IN_ADBREAK_AD_NOT_PLAYING == oldState)
					{
						stateChanged = false;
					}
				}
			}
			if(adNode.mpd)
			{
				mCurrentPeriod = adNode.mpd->GetPeriods().at(0);
				/* TODO: Fix redundancy from UpdateTrackInfo */
				for (const AampMediaType mediaType : mActiveTracks.Load())
				{
					mMediaStreamContext[mediaType]->fragmentDescriptor.manifestUrl = adNode.url.c_str();
				}

				placementEvt2Send = AAMP_EVENT_AD_PLACEMENT_START;
				adId2Send = adNode.adId;

				map<string, string> mpdAttributes = adNode.mpd->GetRawAttributes();
				if(mpdAttributes.find("fogtsb") == mpdAttributes.end())
				{
					//No attribute 'fogtsb' in MPD. Hence, current ad is from CDN
					mAdPlayingFromCDN = true;
				}
			}
		}

		if(stateChanged)
		{
			AAMPLOG_WARN("[CDAI]: State changed from [%s] => [%s].", ADSTATE_STR[static_cast<int>(oldState)],ADSTATE_STR[static_cast<int>(mCdaiObject->mAdState)]);
		}

		if(AAMP_NORMAL_PLAY_RATE == mPlayRate)
		{
			//Sending Ad events
			uint64_t resPosMS = 0;
			AampTime absReservationEventPosition;
			AampTime absPlacementEventPosition;
			// Check if the adbreakId is valid
			if (!adbreakId2Send.empty() && mCdaiObject->isAdBreakObjectExist(adbreakId2Send))
			{
				AdBreakObject *abObj = &mCdaiObject->mAdBreaks[adbreakId2Send];
				// Updating the adbreak start time for the first time when the adbreak starts in the current period
				if (abObj)
				{
					if (abObj->mAbsoluteAdBreakStartTime == 0.0)
					{
						abObj->mAbsoluteAdBreakStartTime = mMPDParseHelper->GetPeriodStartTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs);
						AAMPLOG_WARN("[CDAI] Updating AdBreak[%s] absolute start time to %lf", adbreakId2Send.c_str(), abObj->mAbsoluteAdBreakStartTime.inSeconds());
					}
					absReservationEventPosition = abObj->mAbsoluteAdBreakStartTime;
					absPlacementEventPosition = abObj->mAbsoluteAdBreakStartTime;
				}
			}
			if(AAMP_EVENT_AD_RESERVATION_START == reservationEvt2Send || AAMP_EVENT_AD_RESERVATION_END == reservationEvt2Send)
			{
				const std::string &startStr = mpd->GetPeriods().at(mCurrentPeriodIdx)->GetStart();
				if(!startStr.empty())
				{
					resPosMS = ParseISO8601Duration(startStr.c_str() );
				}
				resPosMS += (uint64_t)(mBasePeriodOffset * 1000);
				absReservationEventPosition += mBasePeriodOffset;
			}

			if(AAMP_EVENT_AD_RESERVATION_START == reservationEvt2Send)
			{
				SendAdReservationEvent(reservationEvt2Send, adbreakId2Send, resPosMS, absReservationEventPosition, sendImmediate);
				aamp->SendAnomalyEvent(ANOMALY_TRACE, "[CDAI] Adbreak of duration=%u sec starts.", (mCdaiObject->mAdBreaks[mCdaiObject->mCurPlayingBreakId].brkDuration)/1000);
			}

			if(AAMP_EVENT_AD_PLACEMENT_START == placementEvt2Send || AAMP_EVENT_AD_PLACEMENT_END == placementEvt2Send || AAMP_EVENT_AD_PLACEMENT_ERROR == placementEvt2Send)
			{
				uint32_t adDuration = 30000;
				std::string adUrl;
				// Capture current ad metadata once to avoid invalid dereference if current-ad state changes
				// while we are preparing placement events (end/error paths).
				if (mCdaiObject->mCurAds && mCdaiObject->mCurAdIdx >= 0 && mCdaiObject->mCurAdIdx < (int)mCdaiObject->mCurAds->size())
				{
					const auto &curAd = mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx);
					adDuration = (uint32_t)curAd.duration;
					adUrl = curAd.url;
				}
				if(AAMP_EVENT_AD_PLACEMENT_START == placementEvt2Send)
				{
					adPos2Send += adOffset;
					aamp->SendAnomalyEvent(ANOMALY_TRACE, "[CDAI] AdId=%s starts. Duration=%u sec URL=%s",
						adId2Send.c_str(),(adDuration/1000), adUrl.c_str());
				}
				absPlacementEventPosition += adPos2Send / 1000.0;

				SendAdPlacementEvent(placementEvt2Send, adId2Send, adPos2Send, absPlacementEventPosition, adOffset, adDuration, sendImmediate);

				if(fogManifestFailed)
				{
					SendAdPlacementEvent(AAMP_EVENT_AD_PLACEMENT_ERROR, adId2Send, adPos2Send, absPlacementEventPosition, adOffset, adDuration, true);
				}
				if(AAMP_EVENT_AD_PLACEMENT_ERROR == placementEvt2Send || fogManifestFailed)
				{
					SendAdPlacementEvent(AAMP_EVENT_AD_PLACEMENT_END, adId2Send, adPos2Send, absPlacementEventPosition, adOffset, adDuration, true);	//Ad ended with error
					aamp->SendAnomalyEvent(ANOMALY_ERROR, "[CDAI] AdId=%s encountered error.", adId2Send.c_str());
				}
			}

			if(AAMP_EVENT_AD_RESERVATION_END == reservationEvt2Send)
			{
				SendAdReservationEvent(reservationEvt2Send, adbreakId2Send, resPosMS,
					absReservationEventPosition, sendImmediate, reservationEndReason);
				aamp->SendAnomalyEvent(ANOMALY_TRACE, "%s", "[CDAI] Adbreak ends.");
			}

		}
	}
	return stateChanged;
}

/**
 * @brief Send Ad reservation event
 */
void StreamAbstractionAAMP_MPD::SendAdReservationEvent(AAMPEventType type, const std::string &adBreakId, uint64_t position, AampTime absolutePosition, bool sendImmediate, const std::string &reason)
{
	AampTSBSessionManager* tsbSessionManager = aamp->GetTSBSessionManager();
	bool isLocalAAMPTsbInjection = false;

	if (tsbSessionManager)
	{
		isLocalAAMPTsbInjection = aamp->IsLocalAAMPTsbInjection();

		if(AAMP_EVENT_AD_RESERVATION_START == type)
		{
			AAMPLOG_INFO("[CDAI]: Add to TSB, Ad Reservation Start Id %s AbsPos %" PRIu64 " Pos %" PRIu64 " SendImmediate %d", adBreakId.c_str(), absolutePosition.milliseconds(), position, sendImmediate);
			tsbSessionManager->StartAdReservation(adBreakId, position, absolutePosition);
		}
		if(AAMP_EVENT_AD_RESERVATION_END == type)
		{
			AAMPLOG_INFO("[CDAI]: Add to TSB, Ad Reservation End Id %s AbsPos %" PRIu64 " Pos %" PRIu64 " SendImmediate %d", adBreakId.c_str(), absolutePosition.milliseconds(), position, sendImmediate);
			tsbSessionManager->EndAdReservation(adBreakId, position, absolutePosition, reason);
		}
		if (sendImmediate)
		{
			tsbSessionManager->ShiftFutureAdEvents();
		}
	}

	AAMPLOG_INFO("tsbSessionManager %p isLocalAAMPTsbInjection %d", tsbSessionManager, isLocalAAMPTsbInjection);

	if(!isLocalAAMPTsbInjection)
	{
		if(AAMP_EVENT_AD_RESERVATION_START == type)
		{
			AAMPLOG_INFO("[CDAI]: Sending Ad Reservation Start Event. AdBreakId %s ResPos %" PRIu64 " AbsPos %" PRIu64 " SendImmediate %d", adBreakId.c_str(), position, absolutePosition.milliseconds(), sendImmediate);
		}
		if(AAMP_EVENT_AD_RESERVATION_END == type)
		{
			AAMPLOG_INFO("[CDAI]: AdBreak[%s] ended. resPosMS[%" PRIu64 "] absReservationEventPosition[%" PRIu64 "]", adBreakId.c_str(), position, absolutePosition.milliseconds());
		}
		aamp->SendAdReservationEvent(type, adBreakId, position, absolutePosition.milliseconds(), sendImmediate, reason);
	}
}

/**
 * @brief Send Ad placement event
 */
void StreamAbstractionAAMP_MPD::SendAdPlacementEvent(AAMPEventType type, const std::string &adId, uint32_t position, AampTime absolutePosition, uint32_t adOffset, uint32_t adDuration, bool sendImmediate)
{
	AampTSBSessionManager* tsbSessionManager = aamp->GetTSBSessionManager();
	bool isLocalAAMPTsbInjection = false;

	if (tsbSessionManager)
	{
		isLocalAAMPTsbInjection = aamp->IsLocalAAMPTsbInjection();

		if(AAMP_EVENT_AD_PLACEMENT_START == type)
		{
			AAMPLOG_INFO("[CDAI]: Add to TSB, Ad Placement Start Id %s AbsPos %" PRIu64 " Duration %u AdPos %" PRIu32 " adOffset %u sendImmediate %d", adId.c_str(), absolutePosition.milliseconds(), adDuration, position, adOffset, sendImmediate);
			tsbSessionManager->StartAdPlacement(adId, position, absolutePosition, adDuration, adOffset);
		}
		else if(AAMP_EVENT_AD_PLACEMENT_END == type)
		{
			AAMPLOG_INFO("[CDAI]: Add to TSB, Ad Placement End Id %s AbsPos %" PRIu64 " Duration %u AdPos %" PRIu32 " adOffset %u sendImmediate %d", adId.c_str(), absolutePosition.milliseconds(), adDuration, position, adOffset, sendImmediate);
			tsbSessionManager->EndAdPlacement(adId, position, absolutePosition, adDuration, adOffset);
		}
		else if(AAMP_EVENT_AD_PLACEMENT_ERROR == type)
		{
			AAMPLOG_INFO("[CDAI]: Add to TSB, Error during Ad Placement Id %s AbsPos %" PRIu64 " Duration %u AdPos %" PRIu32 " adOffset %u sendImmediate %d", adId.c_str(), absolutePosition.milliseconds(), adDuration, position, adOffset, sendImmediate);
			tsbSessionManager->EndAdPlacementWithError(adId, position, absolutePosition, adDuration, adOffset);
		}
		else
		{
			AAMPLOG_ERR("[CDAI]: Unrecognized type %d", type);
		}
		if (sendImmediate)
		{
			tsbSessionManager->ShiftFutureAdEvents();
		}
	}

	AAMPLOG_INFO("tsbSessionManager %p isLocalAAMPTsbInjection %d", tsbSessionManager, isLocalAAMPTsbInjection);

	if(!isLocalAAMPTsbInjection)
	{
		AAMPLOG_INFO("[CDAI]: AdId[%s] AdPos[ %" PRIu32 "] absPlacementEventPositionMs[%" PRIu64 "] adOffset[%u] adDuration[%u] sendImmediate[%d]", adId.c_str(), position, absolutePosition.milliseconds(), adOffset, adDuration, sendImmediate);
		aamp->SendAdPlacementEvent(type, adId, position, absolutePosition.milliseconds(), adOffset, adDuration, sendImmediate);
	}
}


/**
 * @brief Print the current the track information
 *
 * @return void
 */
void StreamAbstractionAAMP_MPD::printSelectedTrack(const std::string &trackIndex, AampMediaType media)
{
	if (!trackIndex.empty())
	{
		if (media == eMEDIATYPE_AUDIO)
		{
			for (auto &audioTrack : mAudioTracks)
			{
				if (audioTrack.index == trackIndex)
				{
					AAMPLOG_INFO("Selected Audio Track: Index:%s language:%s rendition:%s name:%s label:%s type:%s codec:%s bandwidth:%" BITSPERSECOND_FORMAT " Channel:%d Accessibility:%s ",
					audioTrack.index.c_str(), audioTrack.language.c_str(), audioTrack.rendition.c_str(), audioTrack.name.c_str(),
					audioTrack.label.c_str(), audioTrack.mType.c_str(), audioTrack.codec.c_str(),
					audioTrack.bandwidth, audioTrack.channels, audioTrack.accessibilityItem.print().c_str());
					break;
				}
			}
		}
		else if (media == eMEDIATYPE_SUBTITLE)
		{
			for (auto &textTrack : mTextTracks)
			{
				if (textTrack.index == trackIndex)
				{
					AAMPLOG_INFO("Selected Text Track: Index:%s language:%s rendition:%s name:%s label:%s type:%s codec:%s isCC:%d Accessibility:%s ",
					textTrack.index.c_str(), textTrack.language.c_str(), textTrack.rendition.c_str(), textTrack.name.c_str(),
					textTrack.label.c_str(), textTrack.mType.c_str(), textTrack.codec.c_str(), textTrack.isCC, textTrack.accessibilityItem.print().c_str());
					break;
				}
			}
		}
	}
}

/**
 * @brief To set the audio tracks of current period
 *
 * @return void
 */
void StreamAbstractionAAMP_MPD::SetAudioTrackInfo(const std::vector<AudioTrackInfo> &tracks, const std::string &trackIndex)
{
	bool tracksChanged = false;
	int audioIndex = -1;

	mAudioTracks = tracks;
	mAudioTrackIndex = trackIndex;
	audioIndex = GetAudioTrack();
	if (-1 != aamp->mCurrentAudioTrackIndex
			&& aamp->mCurrentAudioTrackIndex != audioIndex)
	{
		tracksChanged = true;
	}
	aamp->mCurrentAudioTrackIndex = audioIndex;

	if (tracksChanged)
	{
		aamp->NotifyAudioTracksChanged();
	}
}

/** TBD : Move to Dash Utils */
#define PRESELECTION_PROPERTY_TAG "Preselection"
#define ACCESSIBILITY_PROPERTY_TAG "Accessibility"

#define CHANNEL_PROPERTY_TAG "AudioChannelConfiguration"
#define CHANNEL_SCHEME_ID_TAG "urn:mpeg:mpegB:cicp:ChannelConfiguration"

#define ROLE_PROPERTY_TAG "Role"
#define ROLE_SCHEME_ID_TAG "urn:mpeg:dash:role:2011"

/** TBD : Move to Dash Utils */
/**
 * @brief Get the cannel number from preselection node
 * @param preselection ndoe as nodePtr
 * @return channel number
 */
static int getChannel(INode *nodePtr)
{
	int channel = 0;
	std::vector<INode*> childNodeList = nodePtr->GetNodes();
	for (auto &childNode : childNodeList)
	{
		const std::string& name = childNode->GetName();
		if (name == CHANNEL_PROPERTY_TAG )
		{
			if (childNode->HasAttribute("schemeIdUri"))
			{
				if (childNode->GetAttributeValue("schemeIdUri") == CHANNEL_SCHEME_ID_TAG )
				{
					if (childNode->HasAttribute("value"))
					{
						channel = std::stoi(childNode->GetAttributeValue("value"));
					}
				}
			}
		}
	}

	return channel;
}

/**
 * @fn getRole
 *
 * @brief Get the role from preselection node
 * @param preselection ndoe as nodePtr
 * @return role
 */
static std::string getRole(INode *nodePtr)
{
	std::string role = "";
	std::vector<INode*> childNodeList = nodePtr->GetNodes();
	for (auto &childNode : childNodeList)
	{
		const std::string& name = childNode->GetName();
		if (name == ROLE_PROPERTY_TAG )
		{
			if (childNode->HasAttribute("schemeIdUri"))
			{
				if (childNode->GetAttributeValue("schemeIdUri") == ROLE_SCHEME_ID_TAG )
				{
					if (childNode->HasAttribute("value"))
					{
						role = childNode->GetAttributeValue("value");
					}
				}
			}
		}
	}
	return role;
}

void StreamAbstractionAAMP_MPD::ParseAvailablePreselections(IMPDElement *period, std::vector<AudioTrackInfo> & audioAC4Tracks)
{
	std::vector<INode*> childNodeList = period->GetAdditionalSubNodes();
	if (childNodeList.size() > 0)
	{
		std::string id ;
		std::string codec;
		std::string lang;
		std::string tag ;
		BitsPerSecond bandwidth = 0;
		std::string role;
		int channel = 0;
		std::string label;
		std::string type = "audio";
		for (auto &childNode : childNodeList)
		{
			const std::string& name = childNode->GetName();
			if (name == PRESELECTION_PROPERTY_TAG )
			{
				/**
				 * <Preselection id="100" preselectionComponents="11"
				 * tag="10" codecs="ac-4.02.01.01" audioSamplingRate="48000" lang="en">
				 */
				if (childNode->HasAttribute("id")) {
					id = childNode->GetAttributeValue("id");
				}
				if (childNode->HasAttribute("tag")) {
					tag = childNode->GetAttributeValue("tag");
				}
				if (childNode->HasAttribute("lang")) {
					lang = childNode->GetAttributeValue("lang");
				}
				if (childNode->HasAttribute("codecs")) {
					codec = childNode->GetAttributeValue("codecs");
				}
				if (childNode->HasAttribute("audioSamplingRate")) {
					bandwidth = std::stol(childNode->GetAttributeValue("audioSamplingRate"));
				}

				role = getRole (childNode);
				channel = getChannel(childNode);
				/** Preselection node is used for representing muxed audio tracks **/
				AAMPLOG_INFO("Preselection node found with tag %s language %s role %s id %s codec %s bandwidth %" BITSPERSECOND_FORMAT " Channel %d ",
				tag.c_str(), lang.c_str(), role.c_str(), id.c_str(), codec.c_str(), bandwidth, channel);
				audioAC4Tracks.push_back(AudioTrackInfo(tag, lang, role, id, codec, bandwidth, channel, true, true));
			}
		}
	}
}

/**
 * @brief Get the audio track information from all period
 *        updated member variable mAudioTracksAll
 * @return void
 */
void StreamAbstractionAAMP_MPD::PopulateTrackInfo(AampMediaType media, bool reset)
{
	//Clear the current track info , if any
	if (reset && media == eMEDIATYPE_AUDIO)
	{
		mAudioTracksAll.clear();
	}
	/**< Subtitle can be muxed with video adaptation also **/
	else if (reset && ((media == eMEDIATYPE_SUBTITLE) || (media == eMEDIATYPE_VIDEO)))
	{
		mTextTracksAll.clear();
	}
	std::vector<dash::mpd::IPeriod*>  ptrPeriods =  mpd->GetPeriods();
	for (auto &period : ptrPeriods)
	{
		AAMPLOG_TRACE("Traversing Period [%s] ", period->GetId().c_str());

		std::vector<dash::mpd::IAdaptationSet*> adaptationSets = period->GetAdaptationSets();
		uint32_t adaptationIndex = 0;
		for (auto &adaptationSet : adaptationSets)
		{
			AAMPLOG_TRACE("Adaptation Set Content type [%s] ", adaptationSet->GetContentType().c_str());
			if (mMPDParseHelper->IsContentType(adaptationSet, (AampMediaType)media))
			{
				ParseTrackInformation(adaptationSet, adaptationIndex, (AampMediaType)media,  mAudioTracksAll, mTextTracksAll);
			} // Audio Adaptation
			adaptationIndex++;
		} // Adaptation Loop
		{
			std::vector<AudioTrackInfo> ac4Tracks;
			ParseAvailablePreselections(period, ac4Tracks);
			mAudioTracksAll.insert(mAudioTracksAll.end(), ac4Tracks.begin(), ac4Tracks.end());
		}
	}//Period loop
	if (media == eMEDIATYPE_AUDIO)
	{
		std::sort(mAudioTracksAll.begin(), mAudioTracksAll.end());
		auto last = std::unique(mAudioTracksAll.begin(), mAudioTracksAll.end());
		// Resizing the vector so as to remove the undefined terms
		mAudioTracksAll.resize(std::distance(mAudioTracksAll.begin(), last));
	}
	else
	{
		std::sort(mTextTracksAll.begin(), mTextTracksAll.end());
		auto last = std::unique(mTextTracksAll.begin(), mTextTracksAll.end());
		// Resizing the vector so as to remove the undefined terms
		mTextTracksAll.resize(std::distance(mTextTracksAll.begin(), last));
	}
}

/**
 * @brief To set the audio tracks of current period
 */
std::vector<AudioTrackInfo>& StreamAbstractionAAMP_MPD::GetAvailableAudioTracks(bool allTrack)
{
	if (!allTrack)
	{
		return mAudioTracks;
	}
	else
	{
		if (aamp->IsLive() || (mAudioTracksAll.size() == 0))
		{
			/** Audio Track not populated yet**/
			PopulateTrackInfo(eMEDIATYPE_AUDIO, true);
		}
		return mAudioTracksAll;
	}
}

/**
 * @brief To set the text tracks of current period
 *
 * @param[in] tracks - available text tracks in period
 * @param[in] trackIndex - index of current text track
 */
std::vector<TextTrackInfo>& StreamAbstractionAAMP_MPD::GetAvailableTextTracks(bool allTrack)
{
	if (!allTrack)
	{
		return mTextTracks;
	}
	else
	{
		if (aamp->IsLive() || (mTextTracksAll.size() == 0))
		{
			/** Text Track not populated yet**/
			PopulateTrackInfo(eMEDIATYPE_SUBTITLE, true);
			PopulateTrackInfo(eMEDIATYPE_VIDEO, false);
		}
		return mTextTracksAll;
	}
}

void StreamAbstractionAAMP_MPD::SetTextTrackInfo(const std::vector<TextTrackInfo> &tracks, const std::string &trackIndex)
{
	bool tracksChanged = false;
	int textTrack = -1;

	mTextTracks = tracks;
	mTextTrackIndex = trackIndex;

	textTrack = GetTextTrack();
	if (-1 != aamp->mCurrentTextTrackIndex
			&& aamp->mCurrentTextTrackIndex != textTrack)
	{
		tracksChanged = true;
	}

	aamp->mCurrentTextTrackIndex = textTrack;

	std::vector<TextTrackInfo> textTracksCopy;
	std::copy_if(begin(mTextTracks), end(mTextTracks), back_inserter(textTracksCopy), [](const TextTrackInfo& e){return e.isCC;});

	std::vector<CCTrackInfo> updatedTextTracks;
	aamp->UpdateCCTrackInfo(textTracksCopy,updatedTextTracks);
	PlayerCCManager::GetInstance()->updateLastTextTracks(updatedTextTracks);

	if (tracksChanged)
	{
		aamp->NotifyTextTracksChanged();
	}
}

/**
 * @brief To check if the adaptation set is having matching language and supported mime type
 *
 * @return bool true if the params are matching
 */
bool StreamAbstractionAAMP_MPD::IsMatchingLanguageAndMimeType(AampMediaType type, std::string lang, IAdaptationSet *adaptationSet, int &representationIndex)
{
	   bool ret = false;
	   std::string adapLang = GetLanguageForAdaptationSet(adaptationSet);
	   AAMPLOG_INFO("type %d inlang %s current lang %s", type, lang.c_str(), adapLang.c_str());
	   if (adapLang == lang)
	   {
			   PeriodElement periodElement(adaptationSet, NULL);
			   std::string adaptationMimeType = periodElement.GetMimeType();
			   if (!adaptationMimeType.empty())
			   {
					   if (IsCompatibleMimeType(adaptationMimeType, type))
					   {
							   ret = true;
							   representationIndex = 0;
					   }
			   }
			   else
			   {
					   const std::vector<IRepresentation *>& representation = adaptationSet->GetRepresentation();
					   for (int repIndex = 0; repIndex < representation.size(); repIndex++)
					   {
							   const dash::mpd::IRepresentation *rep = representation.at(repIndex);
							   PeriodElement periodElement(adaptationSet, rep);
							   std::string mimeType = periodElement.GetMimeType();
							   if (!mimeType.empty() && (IsCompatibleMimeType(mimeType, type)))
							   {
									   ret = true;
									   representationIndex = repIndex;
							   }
					   }
			   }
			   if (ret != true)
			   {
					   //Even though language matched, mimeType is missing or not supported right now. Log for now
					   AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Found matching track[%d] with language:%s but not supported mimeType and thus disabled!!",
											   type, lang.c_str());
			   }
	   }
	   return ret;
}

/**
 * @fn CalculateProducerReferenceTimeOffset
 * @brief Computes the encoder delay in milliseconds using
 *        ProducerReferenceTime (PRT) data from the current period's
 *        video AdaptationSet.
 *
 * The encoder delay is the difference (ms) between the ideal
 * DASH-timeline wall-clock time at which the first segment PTS
 * (firstSegmentPTS) should play and the actual wall-clock time at which the
 * encoder captured that PTS:
 *
 *   encoderDelayMs = (periodStartTime - actualWallClockAtFirstSegment) * 1000
 *
 * where:
 *   actualWallClockAtFirstSegment = ISO8601(PRT@wallClockTime)
 *                                + ((firstSegmentPTS - PRT@presentationTime) / timescale)
 *   periodStartTime       = GetPeriodStartTime() [absolute epoch seconds for first Segment]
 *
 * Returns 0.0 when PRT data is absent or the manifest is malformed.
 *
 * @retval Encoder delay in milliseconds (double).
 */
double StreamAbstractionAAMP_MPD::CalculateProducerReferenceTimeOffset()
{
	double encoderDelayMs = 0;

	if (!mMPDParseHelper || !mpd)
	{
		AAMPLOG_WARN("MPD or parse helper not available");
		return encoderDelayMs;
	}

	int numPeriods = mMPDParseHelper->GetNumberOfPeriods();
	if (!numPeriods)
	{
		return encoderDelayMs;
	}

	try
	{
		IPeriod *tempPeriod = mpd->GetPeriods().at(mCurrentPeriodIdx);
		if (!tempPeriod || tempPeriod->GetAdaptationSets().empty())
		{
			return encoderDelayMs;
		}

		IProducerReferenceTime *producerReferenceTime = nullptr;
		IAdaptationSet *videoAdaptationSet = nullptr;
		for (auto *adaptationSet : tempPeriod->GetAdaptationSets())
		{
			if (mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_VIDEO))
			{
				producerReferenceTime = GetProducerReferenceTimeForAdaptationSet(adaptationSet);
				videoAdaptationSet = adaptationSet;
				break;
			}
		}

		if (!producerReferenceTime || !videoAdaptationSet)
		{
			AAMPLOG_WARN("ProducerReferenceTime not found for period %d", mCurrentPeriodIdx);
			return encoderDelayMs;
		}

		const auto &attributeMap = producerReferenceTime->GetRawAttributes();

		const auto wctPos = attributeMap.find("wallClockTime");
		if (wctPos == attributeMap.end() || wctPos->second.empty())
		{
			AAMPLOG_WARN("ProducerReferenceTime@wallClockTime not found for period %d", mCurrentPeriodIdx);
			return encoderDelayMs;
		}

		const auto ptaPos = attributeMap.find("presentationTime");
		if (ptaPos == attributeMap.end() || ptaPos->second.empty())
		{
			AAMPLOG_WARN("ProducerReferenceTime@presentationTime not found for period %d", mCurrentPeriodIdx);
			return encoderDelayMs;
		}

		const double presentationTime = static_cast<double>(std::stoll(ptaPos->second));

		// Resolve timescale and first segment PTS (pts0) from the SegmentTimeline.
		// SegmentTemplates merges representation-level and adaptation-set-level templates,
		// matching the pattern used throughout this file.
		const ISegmentTemplate *repTemplate = nullptr;
		const auto &representations = videoAdaptationSet->GetRepresentation();
		if (!representations.empty())
		{
			repTemplate = representations.front()->GetSegmentTemplate();
		}
		SegmentTemplates segmentTemplates(repTemplate, videoAdaptationSet->GetSegmentTemplate());

		uint32_t timescale = segmentTemplates.HasSegmentTemplate() ? segmentTemplates.GetTimescale() : 0;
		if (!timescale)
		{
			timescale = aamp->GetVidTimeScale();
		}
		if (!timescale)
		{
			AAMPLOG_WARN("timescale is zero for period %d", mCurrentPeriodIdx);
			return encoderDelayMs;
		}

		double firstSegmentPTS = 0;
		if (segmentTemplates.HasSegmentTemplate())
		{
			const ISegmentTimeline *segTimeline = segmentTemplates.GetSegmentTimeline();
			if (segTimeline)
			{
				const auto &timelines = segTimeline->GetTimelines();
				if (!timelines.empty())
				{
					firstSegmentPTS = static_cast<double>(timelines.front()->GetStartTime());
				}
			}
		}

		// deltaWallClockTime is the offset (seconds) from the PRT anchor to the
		// first available segment: (firstSegmentPTS - PRT@presentationTime) / timescale
		const double deltaWallClockTime = (firstSegmentPTS - presentationTime) / static_cast<double>(timescale);

		// Actual wall-clock time at which firstSegmentPTS was captured by the encoder.
		const std::string &wallClockTime = wctPos->second;
		const double actualWallClockAtFirstSegment = ISO8601DateTimeToUTCSeconds(wallClockTime.c_str()) + deltaWallClockTime;

		// Ideal wall-clock time at which firstSegmentPTS should play according to the DASH timeline:
		//   AST + periodStartTime + (firstSegmentPTS - presentationTimeOffset) / timescale
		// where periodStartTime is the Period@start duration relative to AST.
		const double availabilityStartTime = mMPDParseHelper->GetAvailabilityStartTime();
		const double periodStartTime = mMPDParseHelper->GetPeriodStartTime(mCurrentPeriodIdx, mLastPlaylistDownloadTimeMs);

		encoderDelayMs = (periodStartTime - actualWallClockAtFirstSegment) * 1000.0;

		AAMPLOG_WARN("PRT encoder delay for period %d: %.2f ms (AST: %.2f, PeriodStart: %.2f, WCT@pts0: %.2f, PRT@PTS: %.2f, deltaWCT: %.2f)",
			mCurrentPeriodIdx, encoderDelayMs, availabilityStartTime, periodStartTime, actualWallClockAtFirstSegment, presentationTime / static_cast<double>(timescale), deltaWallClockTime);
	}
	catch (const std::exception &ex)
	{
		AAMPLOG_WARN("CalculateProducerReferenceTimeOffset failed for period %d: %s",
			mCurrentPeriodIdx, ex.what());
	}

	return encoderDelayMs;
}

/**
 * @brief Check if LLProfile is Available in MPD
 * @retval bool true if LL profile. Else false
 */
bool StreamAbstractionAAMP_MPD::CheckLLProfileAvailable(IMPD *mpd)
{
	std::vector<std::string> profiles;
	profiles = this->mpd->GetProfiles();
	size_t numOfProfiles = profiles.size();
	for (int iProfileCnt = 0; iProfileCnt < numOfProfiles; iProfileCnt++)
	{
		std::string profile = profiles.at(iProfileCnt);
		if(!strcmp(LL_DASH_SERVICE_PROFILE , profile.c_str()))
		{
			return true;
		}
	}
	return false;
}

/**
 * @brief Check if ProducerReferenceTime UTCTime type Matches with Other UTCtime type declaration
 * @retval bool true if Match exist. Else false
 */
bool StreamAbstractionAAMP_MPD::CheckProducerReferenceTimeUTCTimeMatch(IProducerReferenceTime *pRT)
{
	bool bMatch = false;
	//1. Check if UTC Time provider in <ProducerReferenceTime> _element_ is same as stored for MPD already

	if(pRT->GetUTCTimings().size())
	{
		IUTCTiming *utcTiming= pRT->GetUTCTimings().at(0);

		// Some timeline may not have attribute for target latency , check it .
		map<string, string> attributeMapTiming = utcTiming->GetRawAttributes();

		if(attributeMapTiming.find("schemeIdUri") == attributeMapTiming.end())
		{
			AAMPLOG_WARN("UTCTiming@schemeIdUri attribute not available");
		}
		else
		{
			UtcTiming utcTimingType = eUTC_HTTP_INVALID;
			AAMPLOG_TRACE("UTCTiming@schemeIdUri: %s", utcTiming->GetSchemeIdUri().c_str());

			if(!strcmp(URN_UTC_HTTP_XSDATE , utcTiming->GetSchemeIdUri().c_str()))
			{
				utcTimingType = eUTC_HTTP_XSDATE;
			}
			else if(!strcmp(URN_UTC_HTTP_ISO , utcTiming->GetSchemeIdUri().c_str()))
			{
				utcTimingType = eUTC_HTTP_ISO;
			}
			else if(!strcmp(URN_UTC_HTTP_NTP , utcTiming->GetSchemeIdUri().c_str()))
			{
				utcTimingType = eUTC_HTTP_NTP;
			}
			else
			{
				AAMPLOG_WARN("UTCTiming@schemeIdUri Value not proper");
			}
			//Check if it matches with MPD provided UTC timing
			if(utcTimingType == aamp->GetLLDashServiceData()->utcTiming)
			{
				bMatch = true;
			}

			//Adaptation set timing didnt match
			if(!bMatch)
			{
				AAMPLOG_WARN("UTCTiming did not Match. !!");
			}
		}
	}
	return bMatch;
}

/**
 * @brief Print ProducerReferenceTime parsed data
 * @retval void
 */
void StreamAbstractionAAMP_MPD::PrintProducerReferenceTimeAttributes(IProducerReferenceTime *pRT)
{
	AAMPLOG_TRACE("Id: %s", pRT->GetId().c_str());
	AAMPLOG_TRACE("Type: %s", pRT->GetType().c_str());
	AAMPLOG_TRACE("WallClockTime %s" , pRT->GetWallClockTime().c_str());
	AAMPLOG_TRACE("PresentationTime : %d" , pRT->GetPresentationTime());
	AAMPLOG_TRACE("Inband : %s" , pRT->GetInband()?"true":"false");
}

/**
 * @brief Check if ProducerReferenceTime available in AdaptationSet
 * @retval IProducerReferenceTime* pointer to parsed ProducerReferenceTime data
 */
IProducerReferenceTime *StreamAbstractionAAMP_MPD::GetProducerReferenceTimeForAdaptationSet(IAdaptationSet *adaptationSet)
{
	IProducerReferenceTime *pRT = NULL;

	if(adaptationSet != NULL)
	{
		const std::vector<IProducerReferenceTime *>& producerReferenceTime = adaptationSet->GetProducerReferenceTime();

		if(!producerReferenceTime.size())
			return pRT;

		pRT = producerReferenceTime.at(0);
	}
	else
	{
		AAMPLOG_WARN("adaptationSet  is null");  //CID:85233 - Null Returns
	}
	return pRT;
}

/**
 * @brief Returns true if an encrypted video adaptation set requires DRM licence
 *        acquisition because its key has not already been processed.
 */
bool StreamAbstractionAAMP_MPD::IsVideoDRMLicenseRequired()
{
	bool licenseRequired = false;
	const bool drmStateAvailable =
		mpd != nullptr &&
		mMPDParseHelper != nullptr &&
		aamp != nullptr &&
		aamp->mDRMLicenseManager != nullptr;

	/* Only inspect the manifest when all DRM state required for the check exists. */
	if (drmStateAvailable)
	{
		for (const auto* period : mpd->GetPeriods())
		{
			if (period == nullptr || licenseRequired)
			{
				continue;
			}

			for (const auto* adaptationSet : period->GetAdaptationSets())
			{
				/* Clear and non-video adaptation sets do not need a video DRM license. */
				if (adaptationSet == nullptr ||
					!mMPDParseHelper->IsContentType(adaptationSet, eMEDIATYPE_VIDEO) ||
					mMPDParseHelper->GetContentProtection(adaptationSet).empty())
				{
					continue;
				}

				/* Build the helper used to identify the key for this protected video. */
				DrmHelperPtr drmHelper = CreateDrmHelper(adaptationSet, eMEDIATYPE_VIDEO);
				if (drmHelper == nullptr)
				{
					continue;
				}

				std::vector<uint8_t> keyId;
				drmHelper->getKey(keyId);
				if (keyId.empty())
				{
					continue;
				}

				/* A license is required only when the DRM session has not processed the key. */
				bool keyStatus = false;
				licenseRequired = !aamp->mDRMLicenseManager->IsKeyIdProcessed(keyId, keyStatus);
			}
		}
	}

	return licenseRequired;
}

/**
 * @brief EnableAndSetLiveOffsetForLLDashPlayback based on playerconfig/LL-dash
 * profile/availabilityTimeOffset and set the LiveOffset
 */
AAMPStatusType  StreamAbstractionAAMP_MPD::EnableAndSetLiveOffsetForLLDashPlayback(const MPD* mpd)
{
	AAMPStatusType ret = eAAMPSTATUS_OK;
	mLowLatencyMode	=	false;

	if (aamp->IsNewTune() && mMPDParseHelper && ISCONFIGSET(eAAMPConfig_EnableProducerReferenceDelay))
	{
		// Calculate the encoder delay using ProducerReferenceTime and set it in AAMP
		// This will be used to adjust the live offset for low latency playback, only calculated once per tune.
		double latencyMs = CalculateProducerReferenceTimeOffset();
		aamp->SetPRTClockOffsetMs(static_cast<long>(std::lround(latencyMs)));
	}

	/*LL DASH VERIFICATION START*/
	//Check if LLD requested
	if (ISCONFIGSET(eAAMPConfig_EnableLowLatencyDash))
	{
		AampLLDashServiceData stLLServiceData;
		double currentOffset = 0;
		float maxLatency = 0, minLatency = 0, targetLatency = 0;
		AampMPDDownloader *dnldInstance = aamp->GetMPDDownloader();
		if((dnldInstance->IsMPDLowLatency(stLLServiceData))
			&&	(stLLServiceData.availabilityTimeComplete == false ))
		{
			stLLServiceData.lowLatencyMode = true;
			AAMPLOG_WARN("StreamAbstractionAAMP_MPD: LL-DASH playback enabled availabilityTimeOffset=%lf,fragmentDuration=%lf",
									stLLServiceData.availabilityTimeOffset,stLLServiceData.fragmentDuration);
		}
		else
		{
			if(ISCONFIGSET(eAAMPConfig_ForceLLDFlow))
			{
				stLLServiceData.lowLatencyMode = true;
				AAMPLOG_WARN("LL-DASH Mode Forced. Not an LL-DASH Stream");
			}
			else
			{
				stLLServiceData.lowLatencyMode = false;
				AAMPLOG_TRACE("LL-DASH Mode Disabled. Not a LL-DASH Stream");
			}
		}

		//If LLD enabled then check servicedescription requirements
		if( stLLServiceData.lowLatencyMode )
		{
			if(!ParseMPDLLData((MPD*)this->mpd, stLLServiceData))
			{
				ret = eAAMPSTATUS_MANIFEST_PARSE_ERROR;
				return ret;
			}

			if ( 0 == stLLServiceData.maxPlaybackRate )
			{
				stLLServiceData.maxPlaybackRate = GETCONFIGVALUE(eAAMPConfig_MaxLatencyCorrectionPlaybackRate);
			}

			if ( 0 == stLLServiceData.minPlaybackRate )
			{
				stLLServiceData.minPlaybackRate = GETCONFIGVALUE(eAAMPConfig_MinLatencyCorrectionPlaybackRate);
			}

			minLatency = GETCONFIGVALUE(eAAMPConfig_LLMinLatency);
			targetLatency = GETCONFIGVALUE(eAAMPConfig_LLTargetLatency);
			maxLatency = GETCONFIGVALUE(eAAMPConfig_LLMaxLatency);
			if (aamp->mIsStream4K)
			{
				currentOffset = GETCONFIGVALUE(eAAMPConfig_LiveOffset4K);
			}
			else
			{
				currentOffset = GETCONFIGVALUE(eAAMPConfig_LiveOffset);
			}

			AAMPLOG_INFO("StreamAbstractionAAMP_MPD: Current Offset(s): %ld",(long)currentOffset);

			// Use configured values (which incorporate manifest values via stream settings
			// and respect config priority). Fall back to defaults if invalid.
			if (minLatency > 0)
			{
				stLLServiceData.minLatency = minLatency * 1000;
			}
			else if (stLLServiceData.minLatency <= 0)
			{
				stLLServiceData.minLatency = DEFAULT_MIN_LOW_LATENCY * 1000;
			}

			if (targetLatency > 0)
			{
				stLLServiceData.targetLatency = targetLatency * 1000;
			}
			else if (stLLServiceData.targetLatency <= 0)
			{
				stLLServiceData.targetLatency = DEFAULT_TARGET_LOW_LATENCY * 1000;
			}

			if (maxLatency > 0)
			{
				stLLServiceData.maxLatency = maxLatency * 1000;
			}
			else if (stLLServiceData.maxLatency <= 0)
			{
				stLLServiceData.maxLatency = DEFAULT_MAX_LOW_LATENCY * 1000;
			}

			// Consistency check: ensure min <= target <= max, otherwise reset to defaults
			if (stLLServiceData.minLatency > stLLServiceData.targetLatency ||
				stLLServiceData.targetLatency > stLLServiceData.maxLatency ||
				stLLServiceData.maxLatency < stLLServiceData.minLatency)
			{
				AAMPLOG_WARN("Inconsistent LL-DASH latency values. Resetting to defaults (min: %d, target: %d, max: %d)",
					stLLServiceData.minLatency, stLLServiceData.targetLatency, stLLServiceData.maxLatency);
				stLLServiceData.targetLatency = DEFAULT_TARGET_LOW_LATENCY * 1000;
				stLLServiceData.maxLatency = DEFAULT_MAX_LOW_LATENCY * 1000;
				stLLServiceData.minLatency = DEFAULT_MIN_LOW_LATENCY * 1000;
			}
			double latencyOffsetMin = stLLServiceData.minLatency/(double)1000;
			double latencyOffsetMax = stLLServiceData.maxLatency/(double)1000;
			AAMPLOG_MIL("StreamAbstractionAAMP_MPD:[LL-Dash] Min Latency: %ld Max Latency: %ld Target Latency: %ld",(long)latencyOffsetMin,(long)latencyOffsetMax,(long)targetLatency);
			SETCONFIGVALUE(AAMP_STREAM_SETTING, eAAMPConfig_IgnoreAppLiveOffset, true);
			//Ignore Low latency setting
			if(!ISCONFIGSET(eAAMPConfig_ForceLLDFlow) && !ISCONFIGSET(eAAMPConfig_IgnoreAppLiveOffset) && (((AAMP_DEFAULT_SETTING != GETCONFIGOWNER(eAAMPConfig_LiveOffset4K)) && (currentOffset > latencyOffsetMax) && aamp->mIsStream4K) ||
			((AAMP_DEFAULT_SETTING != GETCONFIGOWNER(eAAMPConfig_LiveOffset)) && (currentOffset > latencyOffsetMax))))
			{
				AAMPLOG_WARN("StreamAbstractionAAMP_MPD: Switch off LL mode: App requested currentOffset > latencyOffsetMax");
				stLLServiceData.lowLatencyMode = false;
			}
			else
			{
				double latencyOffset = 0;
				if(!aamp->GetLowLatencyServiceConfigured())
				{
					latencyOffset =(double) (stLLServiceData.targetLatency/1000);
					if(!ISCONFIGSET(eAAMPConfig_ForceLLDFlow))
					{
						//Override Latency offset with Min Value if config enabled
						AAMPLOG_INFO("StreamAbstractionAAMP_MPD: currentOffset:%lf LL-DASH offset(s): %lf",currentOffset,latencyOffset);
						if(((AAMP_STREAM_SETTING >= GETCONFIGOWNER(eAAMPConfig_LiveOffset4K)) && aamp->mIsStream4K) ||
						((AAMP_STREAM_SETTING >= GETCONFIGOWNER(eAAMPConfig_LiveOffset))))
						{
							SETCONFIGVALUE(AAMP_STREAM_SETTING,eAAMPConfig_LiveOffset,latencyOffset);
							if (AAMP_STREAM_SETTING >= GETCONFIGOWNER(eAAMPConfig_LiveOffset))
							{
								aamp->UpdateLiveOffset();
							}
						}
						else
						{
							if(ISCONFIGSET(eAAMPConfig_IgnoreAppLiveOffset) && (GETCONFIGOWNER(eAAMPConfig_LiveOffset) == AAMP_APPLICATION_SETTING))
							{
								SETCONFIGVALUE(AAMP_TUNE_SETTING,eAAMPConfig_LiveOffset,latencyOffset);
								aamp->UpdateLiveOffset();
							}
						}
					}
					//Set LL Dash Service Configuration Data in Pvt AAMP instance
					aamp->SetLLDashServiceData(stLLServiceData);
					aamp->SetLowLatencyServiceConfigured(true);
				}
			}
		}
		mLowLatencyMode	=	stLLServiceData.lowLatencyMode;
	}
	else
	{
		AAMPLOG_INFO("StreamAbstractionAAMP_MPD: LL-DASH playback disabled in config");
	}
	return ret;
}
/**
 * @brief get Low Latency Parameters from segment template and timeline
 */
bool StreamAbstractionAAMP_MPD::GetLowLatencyParams(const MPD* mpd,AampLLDashServiceData &LLDashData)
{
	bool isSuccess=false;
	if(mpd != NULL)
	{
		size_t numPeriods = mpd->GetPeriods().size();

		for (unsigned iPeriod = 0; iPeriod < numPeriods; iPeriod++)
		{
			IPeriod *period = mpd->GetPeriods().at(iPeriod);
			if(NULL != period )
			{
				if(IsEmptyPeriod((int)iPeriod))
				{
					// Empty Period . Ignore processing, continue to next.
					continue;
				}
				const std::vector<IAdaptationSet *>& adaptationSets = period->GetAdaptationSets();
				if (adaptationSets.size() > 0)
				{
					IAdaptationSet * pFirstAdaptation = adaptationSets.at(0);
					if ( NULL != pFirstAdaptation )
					{
						ISegmentTemplate *pSegmentTemplate = NULL;
						pSegmentTemplate = pFirstAdaptation->GetSegmentTemplate();
						if( NULL != pSegmentTemplate )
						{
							map<string, string> attributeMap = pSegmentTemplate->GetRawAttributes();
							if(attributeMap.find("availabilityTimeOffset") == attributeMap.end())
							{
								AAMPLOG_WARN("Latency availabilityTimeOffset attribute not available");
							}
							else
							{
								LLDashData.availabilityTimeOffset = pSegmentTemplate->GetAvailabilityTimeOffset();
								LLDashData.availabilityTimeComplete = pSegmentTemplate->GetAvailabilityTimeComplete();
								AAMPLOG_INFO("AvailabilityTimeOffset=%lf AvailabilityTimeComplete=%d",
												pSegmentTemplate->GetAvailabilityTimeOffset(),pSegmentTemplate->GetAvailabilityTimeComplete());
								isSuccess=true;
								if( isSuccess )
								{
									uint32_t timeScale=0;
									uint32_t duration =0;
									const ISegmentTimeline *segmentTimeline = pSegmentTemplate->GetSegmentTimeline();
									if (segmentTimeline)
									{
										timeScale = pSegmentTemplate->GetTimescale();
										std::vector<ITimeline *>&timelines = segmentTimeline->GetTimelines();
										ITimeline *timeline = timelines.at(0);
										duration = timeline->GetDuration();
										LLDashData.fragmentDuration = ComputeFragmentDuration(duration,timeScale);
										LLDashData.isSegTimeLineBased = true;
									}
									else
									{
										timeScale = pSegmentTemplate->GetTimescale();
										duration = pSegmentTemplate->GetDuration();
										LLDashData.fragmentDuration = ComputeFragmentDuration(duration,timeScale);
										LLDashData.isSegTimeLineBased = false;
									}
									AAMPLOG_INFO("timeScale=%u duration=%u fragmentDuration=%lf",
												timeScale,duration,LLDashData.fragmentDuration);
								}
								break;
							}
						}
						else
						{
							AAMPLOG_ERR("NULL segmenttemplate");
						}
					}
					else
					{
						AAMPLOG_INFO("NULL adaptationSets");
					}
				}
				else
				{
					AAMPLOG_WARN("empty adaptationSets");
				}
			}
			else
			{
				AAMPLOG_WARN("empty period ");
			}
		}
	}
	else
	{
		AAMPLOG_WARN("NULL mpd");
	}
	return isSuccess;
}
/**
 * @brief Parse MPD LL elements
 */
bool StreamAbstractionAAMP_MPD::ParseMPDLLData(MPD* mpd, AampLLDashServiceData &stAampLLDashServiceData)
{
	//check if <ServiceDescription> available->raise error if not
	if(!mpd->GetServiceDescriptions().size())
	{
	   AAMPLOG_TRACE("GetServiceDescriptions not available");
	}
	else
	{
		//check if <scope> _element_ is available in <ServiceDescription> _element_->raise error if not
		if(!mpd->GetServiceDescriptions().at(0)->GetScopes().size())
		{
			AAMPLOG_TRACE("Scope _element_ not available");
		}
		//check if <Latency> _element_ is available in <ServiceDescription> _element_->raise error if not
		if(!mpd->GetServiceDescriptions().at(0)->GetLatencys().size())
		{
			AAMPLOG_TRACE("Latency _element_ not available");
		}
		else
		{
			//check if attribute @target is available in <latency> _element_->raise error if not
			ILatency *latency= mpd->GetServiceDescriptions().at(0)->GetLatencys().at(0);

			// Some timeline may not have attribute for target latency , check it .
			map<string, string> attributeMap = latency->GetRawAttributes();

			if(attributeMap.find("target") == attributeMap.end())
			{
				AAMPLOG_TRACE("target Latency attribute not available");
			}
			else
			{
				stAampLLDashServiceData.targetLatency = latency->GetTarget();
				AAMPLOG_INFO("targetLatency: %d", stAampLLDashServiceData.targetLatency);
				SETCONFIGVALUE(AAMP_STREAM_SETTING, eAAMPConfig_LLTargetLatency, stAampLLDashServiceData.targetLatency / 1000.0);
			}

			//check if attribute @max or @min is available in <Latency> element->raise info if not
			if(attributeMap.find("max") == attributeMap.end())
			{
				AAMPLOG_TRACE("Latency max attribute not available");
			}
			else
			{
				stAampLLDashServiceData.maxLatency = latency->GetMax();
				AAMPLOG_INFO("maxLatency: %d", stAampLLDashServiceData.maxLatency);
				SETCONFIGVALUE(AAMP_STREAM_SETTING, eAAMPConfig_LLMaxLatency, stAampLLDashServiceData.maxLatency / 1000.0);
			}
			if(attributeMap.find("min") == attributeMap.end())
			{
				AAMPLOG_TRACE("Latency min attribute not available");
			}
			else
			{
				stAampLLDashServiceData.minLatency = latency->GetMin();
				AAMPLOG_INFO("minLatency: %d", stAampLLDashServiceData.minLatency);
				SETCONFIGVALUE(AAMP_STREAM_SETTING, eAAMPConfig_LLMinLatency, stAampLLDashServiceData.minLatency / 1000.0);
			}
		}

		if(!mpd->GetServiceDescriptions().at(0)->GetPlaybackRates().size())
		{
			AAMPLOG_TRACE("Play Rate _element_ not available");
		}
		else
		{
			//check if attribute @max or @min is available in <PlaybackRate> element->raise info if not
			IPlaybackRate *playbackRate= mpd->GetServiceDescriptions().at(0)->GetPlaybackRates().at(0);

			// Some timeline may not have attribute for target latency , check it .
			map<string, string> attributeMapRate = playbackRate->GetRawAttributes();

			if(attributeMapRate.find("max") == attributeMapRate.end())
			{
				AAMPLOG_TRACE("Latency max attribute not available");
				stAampLLDashServiceData.maxPlaybackRate = GETCONFIGVALUE(eAAMPConfig_MaxLatencyCorrectionPlaybackRate);
			}
			else
			{
				stAampLLDashServiceData.maxPlaybackRate = playbackRate->GetMax();
				AAMPLOG_INFO("maxPlaybackRate: %0.2f",stAampLLDashServiceData.maxPlaybackRate);
			}
			if(attributeMapRate.find("min") == attributeMapRate.end())
			{
				AAMPLOG_TRACE("Latency min attribute not available");
				stAampLLDashServiceData.minPlaybackRate = GETCONFIGVALUE(eAAMPConfig_MinLatencyCorrectionPlaybackRate);
			}
			else
			{
				stAampLLDashServiceData.minPlaybackRate = playbackRate->GetMin();
				AAMPLOG_INFO("minPlaybackRate: %0.2f", stAampLLDashServiceData.minPlaybackRate);
			}
		}
	}
	//check if UTCTiming _element_ available
	if(!mpd->GetUTCTimings().size())
	{
		AAMPLOG_WARN("UTCTiming _element_ not available");
	}
	else
	{

		//check if attribute @max or @min is available in <PlaybackRate> element->raise info if not
		IUTCTiming *utcTiming= mpd->GetUTCTimings().at(0);

		// Some timeline may not have attribute for target latency , check it .
		map<string, string> attributeMapTiming = utcTiming->GetRawAttributes();

		if(attributeMapTiming.find("schemeIdUri") == attributeMapTiming.end())
		{
			AAMPLOG_WARN("UTCTiming@schemeIdUri attribute not available");
		}
		else
		{
			AAMPLOG_TRACE("UTCTiming@schemeIdUri: %s", utcTiming->GetSchemeIdUri().c_str());
			if(!strcmp(URN_UTC_HTTP_XSDATE , utcTiming->GetSchemeIdUri().c_str()))
			{
				stAampLLDashServiceData.utcTiming = eUTC_HTTP_XSDATE;
			}
			else if(!strcmp(URN_UTC_HTTP_ISO , utcTiming->GetSchemeIdUri().c_str()))
			{
				stAampLLDashServiceData.utcTiming = eUTC_HTTP_ISO;
			}
			else if(!strcmp(URN_UTC_HTTP_NTP , utcTiming->GetSchemeIdUri().c_str()))
			{
				stAampLLDashServiceData.utcTiming = eUTC_HTTP_NTP;
			}
			else
			{
				stAampLLDashServiceData.utcTiming = eUTC_HTTP_INVALID;
				AAMPLOG_WARN("UTCTiming@schemeIdUri Value not proper");
			}

		}
	}
	return true;
}

/***************************************************************************
 * @brief Function to get available video tracks
 *
 * @return vector of available video tracks.
 ***************************************************************************/
std::vector<StreamInfo*> StreamAbstractionAAMP_MPD::GetAvailableVideoTracks(void)
{
	std::vector<StreamInfo*> videoTracks;
	for( int i = 0; i < mProfileCount; i++ )
	{
		struct StreamInfo *streamInfo = &mStreamInfo[i];
		videoTracks.push_back(streamInfo);
	}
	return videoTracks;
}


bool StreamAbstractionAAMP_MPD::SetTextStyle(const std::string &options)
{
	bool retVal;
	// If sidecar subtitles
	if (mSubtitleParser)
	{
		AAMPLOG_INFO("Calling SubtitleParser::SetTextStyle(%s)", options.c_str());
		mSubtitleParser->setTextStyle(options);
		retVal = true;
	}
	else
	{
		retVal = StreamAbstractionAAMP::SetTextStyle(options);
	}
	return retVal;
}

/**
 * @fn ProcessAllContentProtectionForMediaType
 * @param[in] type - media type
 * @param[in] priorityAdaptationIdx - selected adaption index, to be processed with priority
 * @param[in] chosenAdaptationIdxs - selected adaption indexes, might be empty for certain playback cases
 * @brief process content protection of all the adaptation for the given media type
 * @retval true on success
 */
void StreamAbstractionAAMP_MPD::ProcessAllContentProtectionForMediaType(AampMediaType type, uint32_t priorityAdaptationIdx, std::set<uint32_t> &chosenAdaptationIdxs)
{
	// Select the current period
	IPeriod *period = mCurrentPeriod;
	bool chosenAdaptationPresent = !chosenAdaptationIdxs.empty();
	if (period)
	{
		const auto &adaptationSets = period->GetAdaptationSets();
		// Queue the priority adaptation, which is the one ABR selected to start initially
		// No need to check if priorityAdaptationIdx is in chosenAdaptationIdxs as its selected after filtering
		QueueContentProtection(period, priorityAdaptationIdx, type);

		for (uint32_t iAdaptationSet = 0; iAdaptationSet < adaptationSets.size(); iAdaptationSet++)
		{
			if (iAdaptationSet == priorityAdaptationIdx)
			{
				// This is already queued. Skip!
				continue;
			}
			// Split the conditions for better readability
			if (chosenAdaptationPresent && (chosenAdaptationIdxs.find(iAdaptationSet) == chosenAdaptationIdxs.end()))
			{
				// This is not chosen. Skip!
				continue;
			}
			IAdaptationSet *adaptationSet = adaptationSets.at(iAdaptationSet);
			if (adaptationSet && mMPDParseHelper->IsContentType(adaptationSet, type))
			{
				// Only enabled for video streams for now
				if (eMEDIATYPE_VIDEO == type && !IsIframeTrack(adaptationSet))
				{
					// No need to queue protection event in GetStreamSink() for remaining adaptation sets
					// For encrypted iframe, the contentprotection is already queued in StreamSelection
					QueueContentProtection(period, iAdaptationSet, type, false);
				}
			}
		}
	}
}

/**
 * @fn UpdateFailedDRMStatus
 * @brief Function to update the failed DRM status to mark the adaptation sets to be omitted
 * @param[in] object  - Prefetch object instance which failed
 */
 // TODO: Add implementation to mark the failed DRM's adaptation set as failed/un-usable
void StreamAbstractionAAMP_MPD::UpdateFailedDRMStatus(LicensePreFetchObject *object)
{
	IPeriod *period = nullptr;
	std::vector<BitsPerSecond> profilesToRemove;
	bool updateABR = false;

	if (object == nullptr)
	{
		AAMPLOG_ERR("LicensePreFetchObject received is NULL!");
		return;
	}

	AAMPLOG_WARN("Failed DRM license acquisition for periodId:%s and adaptationIdx:%u", object->mPeriodId.c_str(), object->mAdaptationIdx);
	if (mCurrentPeriod && (mCurrentPeriod->GetId() == object->mPeriodId))
	{
		period = mCurrentPeriod;
		// Update ABR profiles if the DRM response is for the current period
		// Otherwise, the period might be over and hence just persist the info
		updateABR = true;
	}

	if (updateABR && period != nullptr)
	{
		try
		{
			auto adaptationSetToRemove = period->GetAdaptationSets().at(object->mAdaptationIdx);
			for (auto representation : adaptationSetToRemove->GetRepresentation())
			{
				AAMPLOG_WARN("Remove ABR profile adaptationSetIdx:%d and BW:%u due to DRM failure", object->mAdaptationIdx, representation->GetBandwidth());
				profilesToRemove.push_back(representation->GetBandwidth());
			}
		}
		catch (const std::out_of_range& oor)
		{
			AAMPLOG_ERR("Failed to find the adaptationSetIdx:%u in the period ID:%s to update ABR! Out of Range error: %s", object->mAdaptationIdx, object->mPeriodId.c_str(), oor.what());
		}
	}
	AAMPLOG_INFO("Removing profile count:%zu from ABR list", profilesToRemove.size());
	if (profilesToRemove.size())
	{
		int profileIdx = currentProfileIndex;
		// Pass empty period Id as the same is used in addProfile
		profileIdx = GetABRManager().removeProfiles(std::move(profilesToRemove), profileIdx);
		if (profileIdx == ABRManager::INVALID_PROFILE)
		{
			AAMPLOG_WARN("After ABR profile update, profileIndex=INVALID_PROFILE and currentProfileIndex=%d, discard it", currentProfileIndex);
		}
		else if (profileIdx != currentProfileIndex)
		{
			AAMPLOG_WARN("After ABR profile update, currentProfileIndex changed from %d -> %d", currentProfileIndex, profileIdx);
			currentProfileIndex = profileIdx;
		}
	}

	// Blacklist the failed adaptationSet to prevent it from used again
	AAMPLOG_WARN("Add periodId:%s and adaptationSetIdx:%u to blacklist profiles", object->mPeriodId.c_str(), object->mAdaptationIdx);
	StreamBlacklistProfileInfo blProfileInfo = { object->mPeriodId, object->mAdaptationIdx, PROFILE_BLACKLIST_DRM_FAILURE };
	aamp->AddToBlacklistedProfiles(blProfileInfo);
}

static std::string getrelativenorurl(std::string media)
{
	if(!media.empty())
	{
		size_t urlpos = media.find_last_of('/');
		if (urlpos != std::string::npos) {
			media = media.substr(urlpos+1);
		}
	}
	return media;
}

void StreamAbstractionAAMP_MPD::setNextobjectrequestUrl(std::string media,const FragmentDescriptor *fragmentDescriptor,AampMediaType mediaType)
{
	if( !media.empty() )
	{
		replace(media, "Bandwidth", fragmentDescriptor->Bandwidth);
		replace(media, "RepresentationID", fragmentDescriptor->RepresentationID);
		replace(media, "Number", fragmentDescriptor->nextfragmentNum);
		replace(media, "Time", (uint64_t)fragmentDescriptor->nextfragmentTime );
	}
	AAMPLOG_DEBUG("Current Frag Number %" PRIu64 "  nextfragmentNum : %" PRIu64 ",Current fragstarttime : %f nextfragmentTime : %f",fragmentDescriptor->Number,fragmentDescriptor->nextfragmentNum,fragmentDescriptor->Time,fragmentDescriptor->nextfragmentTime);
	media = getrelativenorurl(media);
	aamp->mCMCDCollector->CMCDSetNextObjectRequest(std::move(media) ,(fragmentDescriptor)->Bandwidth, mediaType);
}

void StreamAbstractionAAMP_MPD::setNextRangeRequest(std::string fragmentUrl,std::string nextrange,BitsPerSecond bandwidth,AampMediaType mediaType)
{
	aamp->mCMCDCollector->CMCDSetNextRangeRequest(std::move(nextrange), bandwidth, mediaType);
}

/**
 * @brief Retrieves the index of a valid period based on the given period index.
 *
 * This function checks if the period at the given index is empty or has a duration below a threshold.
 * If the period is valid, the function returns the given period index.
 * If the period is empty or has a tiny duration, the function searches for the next or previous non-empty period
 * or a period with a duration greater than a threshold. If a valid period is found, its index is returned.
 * If no valid period is found, the function returns the given period index.
 * Any empty period followed by non-empty period will never be instantiated, will remain empty, and will eventually slide out of the live window.
 * These forever-empty periods must never be presented using alternate content, but should be skipped.
 *
 * @param periodIdx The index of the period to check.
 * @return The index of a valid period.
 */
int StreamAbstractionAAMP_MPD::GetValidPeriodIdx(int periodIdx)
{
	int periodIter = periodIdx;
	bool isPeriodEmpty = IsEmptyPeriod(periodIter);
	double periodDuration = mMPDParseHelper->GetPeriodDuration(periodIter, mLastPlaylistDownloadTimeMs, ShouldCheckOnlyIframeAdaptation(), aamp->IsUninterruptedTSB());
	if (!isPeriodEmpty && periodDuration >= THRESHOLD_TOIGNORE_TINYPERIOD)
	{
		AAMPLOG_WARN("[CDAI] Landed at period (%s) periodIdx: %d duration(ms):%f",mpd->GetPeriods().at(periodIter)->GetId().c_str(), periodIter, periodDuration);
		return periodIter;
	}

	if(periodIdx >= 0 && (periodIdx < mNumberOfPeriods))
	{
		AAMPLOG_WARN("[CDAI] current period [id:%s d:%f] is empty or tiny, check if the immediate next period is non-empty",
					mpd->GetPeriods().at(periodIter)->GetId().c_str(), periodDuration);
		// Find the next or prev non-empty period or period with duration greater than THRESHOLD_TOIGNORE_TINYPERIOD
		bool bvalidperiodfound = false;
		int direction = (mPlayRate < AAMP_RATE_PAUSE) ? -1 : 1;
		periodIter += direction; //point periodIter to next period
		while((periodIter < mNumberOfPeriods) && (periodIter >= 0))
		{
			//Is empty/tiny period followed by another empty or tiny period
			if ((!IsEmptyPeriod(periodIter)) &&
				(mMPDParseHelper->GetPeriodDuration(periodIter,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB()) >= THRESHOLD_TOIGNORE_TINYPERIOD))
			{
				AAMPLOG_WARN("[CDAI] valid period(%s) after non-empty period(%s) found at index (%d)",
							mpd->GetPeriods().at(periodIter)->GetId().c_str(), mpd->GetPeriods().at(periodIdx)->GetId().c_str(), periodIter);
				bvalidperiodfound = true;
				break;
			}
			periodIter += direction;
		}
		if(!bvalidperiodfound)
		{
			periodIter = periodIdx;
		}
	}
	return periodIter;
}

/**
 * @brief Function to update seek position
 *         Kept public as its called from outside StreamAbstraction class
 * @param[in] secondsRelativeToTuneTime - can be the offset (seconds from tune time) or absolute position (seconds from 1970)
 */
void StreamAbstractionAAMP_MPD::SeekPosUpdate(double secondsRelativeToTuneTime)
{
	if(secondsRelativeToTuneTime>=0.0)
	{
		seekPosition = secondsRelativeToTuneTime;
	}
	else
	{
		AAMPLOG_WARN("Invalid seek position %f, ignored", secondsRelativeToTuneTime);
	}
}

/**
 * @brief Function to notify first video pts value
 *
 * @param[in] pts
 * @param[in] timescale
 */
void StreamAbstractionAAMP_MPD::NotifyFirstVideoPTS(unsigned long long pts, unsigned long timeScale)
{
	double firstPTS = ((double)pts / (double)timeScale);
	if (!mIsFinalFirstPTS)
	{
		AAMPLOG_MIL("First PTS %lf -> %lf", mFirstPTS, firstPTS);
		mFirstPTS = firstPTS;
		mIsFinalFirstPTS = true;
	}
}

/**
 *  @brief Function to return return AvailabilityStartTime from the manifest
 *  @retval double . AvailabilityStartTime
 */
double StreamAbstractionAAMP_MPD::GetAvailabilityStartTime()
{
		return mMPDParseHelper?mMPDParseHelper->GetAvailabilityStartTime():0;
}

void StreamAbstractionAAMP_MPD::UpdateMPDPeriodDetails(std::vector<PeriodInfo>& currMPDPeriodDetails,uint64_t &durMs)
{
	auto periods = mpd->GetPeriods();
	for (int iter = 0; iter < periods.size(); iter++)
	{
		auto period = periods.at(iter);
		PeriodInfo periodInfo;
		periodInfo.periodId = period->GetId();
		periodInfo.duration = mMPDParseHelper->GetPeriodDuration(iter,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());
		periodInfo.startTime = mMPDParseHelper->GetFirstSegmentStartTime(period);
		periodInfo.timeScale = mMPDParseHelper->GetPeriodSegmentTimeScale(period);
		periodInfo.periodIndex = iter;
		periodInfo.periodStartTime = mMPDParseHelper->GetPeriodStartTime(iter,mLastPlaylistDownloadTimeMs);
		periodInfo.periodEndTime = mMPDParseHelper->GetPeriodEndTime(iter,mLastPlaylistDownloadTimeMs,ShouldCheckOnlyIframeAdaptation(),aamp->IsUninterruptedTSB());
		periodInfo.isEmptyPeriod = IsEmptyPeriod(iter);
		currMPDPeriodDetails.push_back(periodInfo);
		mMPDParseHelper->SetMPDPeriodDetails(currMPDPeriodDetails);
		if(!periodInfo.isEmptyPeriod)
		{
			durMs += periodInfo.duration;
		}
		if (mLowLatencyMode && iter == periods.size() - 1)
		{
			// Lets see how far behind the live edge is compared to wall clock time. Also lets compare against publish time
			double manifestEndDelta = ((double)mLastPlaylistDownloadTimeMs / 1000.00) - periodInfo.periodEndTime;
			AAMPLOG_DEBUG("LLD manifest publishTime:%lf periodEndTime:%lf wallClockTime:%lf manifestEndDelta:%lf",
					mMPDParseHelper->GetPublishTime(), periodInfo.periodEndTime,
					(double)mLastPlaylistDownloadTimeMs / 1000.00, manifestEndDelta);
		}
	}
}

/**
 * @brief Get a timeline segment repeat count
 * @param[in] pMediaStreamContext Media stream context
 * @param[in] timeLineIndex Timeline index
 * @return The timeline segment repeat count or zero
 */
uint32_t StreamAbstractionAAMP_MPD::GetSegmentRepeatCount(MediaStreamContext *pMediaStreamContext, int timeLineIndex)
{
	uint32_t repeatCount = 0;
	SegmentTemplates segmentTemplates(pMediaStreamContext->representation->GetSegmentTemplate(),
									  pMediaStreamContext->adaptationSet->GetSegmentTemplate());

	if (segmentTemplates.HasSegmentTemplate())
	{
		const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
		if (segmentTimeline)
		{
			std::vector<ITimeline *>&timelines = segmentTimeline->GetTimelines();

			if ((int)timelines.size() > timeLineIndex)
			{
				repeatCount = timelines.at(timeLineIndex)->GetRepeatCount();
			}
		}
	}

	return repeatCount;
}

/**
* @fn SetSubtitleTrackOffset
* @brief Function to calculate the start time offset between subtitle and primary tracks
*/
void StreamAbstractionAAMP_MPD::SetSubtitleTrackOffset()
{
	double primarySegmentStartTime = mMPDParseHelper->GetFirstSegmentScaledStartTime(mCurrentPeriod, PrimaryMediaType());
	double subtitleSegmentStartTime = mMPDParseHelper->GetFirstSegmentScaledStartTime(mCurrentPeriod, eMEDIATYPE_SUBTITLE);

	if (primarySegmentStartTime != -1 && subtitleSegmentStartTime != -1)
	{
		AAMPLOG_INFO("Calculating offset, primarySegmentStartTime=%lf, subtitleSegmentStartTime=%lf", primarySegmentStartTime, subtitleSegmentStartTime);
		double offsetInSecs = subtitleSegmentStartTime - primarySegmentStartTime;
		if (mMediaStreamContext[eMEDIATYPE_SUBTITLE]->playContext)
		{
			mMediaStreamContext[eMEDIATYPE_SUBTITLE]->playContext->setTrackOffset(offsetInSecs);
		}
	}
}

/**
 * @fn InitializeWorkers
 * @brief Initialize worker threads
 *
 * @return void
 */
void StreamAbstractionAAMP_MPD::InitializeWorkers()
{
	if (aamp->GetAampTrackWorkerManager()->IsEmpty())
	{
		try
		{
			for (int i = 0; i < mMaxTracks; i++)
			{
				if (aamp->GetAampTrackWorkerManager()->CreateWorker(aamp, static_cast<AampMediaType>(i)))
				{
					AAMPLOG_DEBUG("Created worker for %s", GetMediaTypeName(static_cast<AampMediaType>(i)));
				}
			}
			// Start the worker threads for each track
			aamp->GetAampTrackWorkerManager()->StartWorkers();
		}
		catch (const std::exception &e)
		{
			AAMPLOG_ERR("Exception caught in InitializeWorkers: %s", e.what());
		}
	}
}

/**
 * @fn ClearWorkers
 * @brief Remove each worker threads
 *
 * @return void
 */
void StreamAbstractionAAMP_MPD::ClearWorkers()
{
	try
	{
		aamp->GetAampTrackWorkerManager()->RemoveWorkers();
	}
	catch (const std::exception &e)
	{
		AAMPLOG_ERR("Exception caught in ClearWorkers: %s", e.what());
	}
}

/**
 * @fn OnFragmentDownloadComplete
 * @brief Callback function to be called after fragment download is complete
 * @param[in] status - download status, true if success
 * @param[in] downloadInfo - download information
 */
void StreamAbstractionAAMP_MPD::OnFragmentDownloadComplete(bool status, DownloadInfoPtr downloadInfo)
{
	auto pMediaStreamContext = mMediaStreamContext[downloadInfo->mediaType].get();
	if (pMediaStreamContext)
	{
		if ((downloadInfo->mediaType == eMEDIATYPE_VIDEO) && !downloadInfo->isInitSegment && (mIsFogTSB && !mAdPlayingFromCDN) && pMediaStreamContext->mDownloadedFragment.capacity() != 0)
		{
			pMediaStreamContext->profileChanged = true;
			profileIdxForBandwidthNotification = GetProfileIdxForBandwidthNotification(pMediaStreamContext->fragmentDescriptor.Bandwidth);
			UpdateRampUpOrDownProfileReason();
			pMediaStreamContext->SetCurrentBandWidth(pMediaStreamContext->fragmentDescriptor.Bandwidth);
			// Push the active job back to the queue
			aamp->GetAampTrackWorkerManager()->GetWorker(downloadInfo->mediaType)->RescheduleActiveJob();
		}
		else
		{
			if (status)
			{
				pMediaStreamContext->OnFragmentDownloadSuccess(downloadInfo);
			}
			else
			{
				pMediaStreamContext->OnFragmentDownloadFailed(downloadInfo);
			}
		}
		// Fetch init header for both audio and video ,after mpd refresh(stream selection) , profileChanged = true for both tracks .
		// Need to reset profileChanged flag which is done inside FetchAndInjectInitialization
		// Without resetting profileChanged flag , fetch of audio was stopped causing audio drop
		if (status && downloadInfo->isInitSegment)
		{
			pMediaStreamContext->profileChanged = false;
			pMediaStreamContext->discontinuity = false;
		}
		else if (pMediaStreamContext->profileChanged)
		{ // Profile changed case, reuse the same downloadInfo for init header fetch
			AAMPLOG_DEBUG("%s Profile changed, reuse downloadInfo for init header fetch", GetMediaTypeName(downloadInfo->mediaType));
			// Lock the media stream context while fetching and injecting initialization to avoid race conditions
			std::lock_guard<std::recursive_mutex> lock(pMediaStreamContext->mMediaStreamContextMutex);
			// The absolute position for init fragment will be taken from latest media stream context last injected duration
			// This is taken in DownloadFragment after scheduling new init fragment from here.
			FetchAndInjectInitialization(downloadInfo->mediaType, downloadInfo->isDiscontinuity);
		}
	}
	else
	{
		AAMPLOG_WARN("MediaStreamContext not found for mediaType %s", GetMediaTypeName(downloadInfo->mediaType));
	}
}

/**
 * @brief Generates fragment URL list for video representations across all adaptation sets
 *
 * This function iterates through all adaptation sets in the current period and generates
 * fragment URLs for video representations, while filtering out blacklisted adaptation sets.
 * It handles different segment types (SegmentTemplate, SegmentBase, SegmentList) and
 * supports both initialization and media fragments.
 *
 * @param[out] uriList Map of bandwidth to URI information for generated fragments
 * @param[in] pMediaStreamContext Media stream context containing fragment descriptor info
 * @param[in] isInit Flag indicating whether to generate initialization fragments (true)
 *                   or media fragments (false)
 *
 * @return void
 *
 * @note The function respects blacklisted adaptation set indexes and only processes
 *       video content types that match the current trickplay configuration
 */
void StreamAbstractionAAMP_MPD::GenerateFragmentURLList(URLBitrateMap &uriList, MediaStreamContext *pMediaStreamContext, bool isInit)
{
	if (!pMediaStreamContext)
	{
		AAMPLOG_ERR("pMediaStreamContext is NULL");
		return;
	}

	// set of blacklisted adaptation indexes for the current period
	std::set<uint32_t> blAdaptationIdxs;
	const auto &blacklistedProfiles = aamp->GetBlacklistedProfiles();
	// Filter the blacklisted profiles in the period
	for (auto &blProfile : blacklistedProfiles)
	{
		if (blProfile.mPeriodId == mCurrentPeriod->GetId())
		{
			blAdaptationIdxs.insert(blProfile.mAdaptationSetIdx);
		}
	}
	const auto &adaptationSets = mCurrentPeriod->GetAdaptationSets();
	for (uint32_t idx = 0; idx < adaptationSets.size(); idx++)
	{
		// If index is not present in blacklisted adaptation indexes, proceed further
		if (blAdaptationIdxs.find(idx) == blAdaptationIdxs.end() && adaptationSets[idx] && mMPDParseHelper->IsContentType(adaptationSets[idx], eMEDIATYPE_VIDEO))
		{
			// count iframe/video representations based on trickplay for allocating streamInfo.
			bool selected = UseIframeTrack() ? IsIframeTrack(adaptationSets[idx]) : !IsIframeTrack(adaptationSets[idx]);
			if (selected)
			{
				const auto &adaptationSet = adaptationSets[idx];
				auto appendBaseUrls = [&](FragmentDescriptor *desc, IRepresentation *repr)
				{
					desc->ClearMatchingBaseUrl();
					desc->AppendMatchingBaseUrl(&mpd->GetBaseUrls());
					desc->AppendMatchingBaseUrl(&mCurrentPeriod->GetBaseURLs());
					desc->AppendMatchingBaseUrl(&adaptationSet->GetBaseURLs());
					desc->AppendMatchingBaseUrl(&repr->GetBaseURLs());
				};

				for (auto &representation : adaptationSet->GetRepresentation())
				{
					URIInfo uriInfo;
					auto fragmentDescriptor = std::make_unique<FragmentDescriptor>();
					fragmentDescriptor->Bandwidth = representation->GetBandwidth();
					fragmentDescriptor->RepresentationID = representation->GetId();
					fragmentDescriptor->bUseMatchingBaseUrl = ISCONFIGSET(eAAMPConfig_MatchBaseUrl);
					fragmentDescriptor->manifestUrl = (mCdaiObject->mAdState == AdState::IN_ADBREAK_AD_PLAYING)
														  ? aamp->GetManifestUrl()
														  : pMediaStreamContext->fragmentDescriptor.manifestUrl;
					appendBaseUrls(fragmentDescriptor.get(), representation);

					SegmentTemplates segmentTemplates(representation->GetSegmentTemplate(), adaptationSet->GetSegmentTemplate());
					if (segmentTemplates.HasSegmentTemplate())
					{
						std::string urlTemplate = isInit ? segmentTemplates.Getinitialization() : segmentTemplates.Getmedia();
						if (urlTemplate.empty())
						{
							AAMPLOG_ERR("media is empty for representation %s", representation->GetId().c_str());
							continue;
						}

						fragmentDescriptor->Number = pMediaStreamContext->fragmentDescriptor.Number;
						fragmentDescriptor->Time = pMediaStreamContext->fragmentDescriptor.Time;
						fragmentDescriptor->TimeScale = pMediaStreamContext->fragmentDescriptor.TimeScale;

						if (mIsFogTSB && isInit)
						{
							// Separate handling for fog TSB init fragments
							// For fog TSB, we need to fetch init fragments from available bitrates
							auto reprFromAvailableBitrates = mMPDParseHelper->GetBitrateInfoFromCustomMpd(adaptationSet);
							if (reprFromAvailableBitrates.empty())
							{
								// Ad playing from CDN, use representation's bandwidth
								AAMPLOG_DEBUG("FOG_AD: No available bitrates found for init fragment");
								ConstructFragmentURL(uriInfo.url, fragmentDescriptor.get(), std::move(urlTemplate), aamp->mConfig);
								uriList[fragmentDescriptor->Bandwidth] = std::move(uriInfo);
								continue;
							}
							else
							{
								// Get init fragments from AvailableBitrates node
								for (auto *rep : reprFromAvailableBitrates)
								{
									URIInfo fogUriInfo;
									fragmentDescriptor->Bandwidth = rep->GetBandwidth();
									// Note : Don't use std::move on urlTemplate as its used multiple times in the loop
									ConstructFragmentURL(fogUriInfo.url, fragmentDescriptor.get(), urlTemplate, aamp->mConfig);
									uriList[fragmentDescriptor->Bandwidth] = std::move(fogUriInfo);
									SAFE_DELETE(rep);
								}
								break; // No need to process further representations for fog TSB init fragments
							}
						}
						else
						{
							// For non-fog TSB, we can use the representation's bandwidth
							// to construct the URL for init fragments
							ConstructFragmentURL(uriInfo.url, fragmentDescriptor.get(), std::move(urlTemplate), aamp->mConfig);
							uriList[fragmentDescriptor->Bandwidth] = std::move(uriInfo);
							continue;
						}
					}

					if (auto segmentBase = representation->GetSegmentBase())
					{
						if (isInit)
						{
							const IURLType *urlType = segmentBase->GetInitialization();
							uriInfo.range = urlType ? urlType->GetRange() : segmentBase->GetIndexRange();

							if (!urlType)
							{
								uint64_t s1, s2;
								sscanf(uriInfo.range.c_str(), "%" PRIu64 "-%" PRIu64 "", &s1, &s2);
								char temp[MAX_RANGE_STRING_CHARS];
								snprintf(temp, sizeof(temp), "0-%" PRIu64, s1 - 1);
								uriInfo.range = temp;
							}
						}
						// For segment base, we need to use the index range for the URL
						// The range is identified by parsing sidx box and it is done at downloader level
						ConstructFragmentURL(uriInfo.url, fragmentDescriptor.get(), "", aamp->mConfig);
						uriList[fragmentDescriptor->Bandwidth] = std::move(uriInfo);
						continue;
					}

					if (auto segmentList = representation->GetSegmentList())
					{
						if (isInit)
						{
							const IURLType *urlType = segmentList->GetInitialization();
							if (!urlType)
							{
								// Check if the segment list has an initialization URL at adaptation set level
								segmentList = adaptationSet->GetSegmentList();
								urlType = segmentList ? segmentList->GetInitialization() : nullptr;
								if (!urlType)
								{
									AAMPLOG_ERR("initialization is null in segmentList");
									return;
								}
							}

							std::string initUrl = urlType->GetSourceURL();
							if (!initUrl.empty())
							{
								ConstructFragmentURL(uriInfo.url, fragmentDescriptor.get(), std::move(initUrl), aamp->mConfig);
								uriList[fragmentDescriptor->Bandwidth] = std::move(uriInfo);
							}
							else
							{
								// Segment list uses range, so parse init from first segment URL
								const auto &segmentURLs = segmentList->GetSegmentURLs();
								if (!segmentURLs.empty() && segmentURLs[0])
								{
									const char *rangeStr = segmentURLs[0]->GetMediaRange().c_str();
									int start, end;
									if (sscanf(rangeStr, "%d-%d", &start, &end) == 2 && start > 1)
									{
										char temp[MAX_RANGE_STRING_CHARS];
										snprintf(temp, sizeof(temp), "0-%d", start - 1);
										uriInfo.range = temp;
										ConstructFragmentURL(uriInfo.url, fragmentDescriptor.get(), "", aamp->mConfig);
										uriList[fragmentDescriptor->Bandwidth] = std::move(uriInfo);
									}
									else
									{
										AAMPLOG_ERR("Cannot determine init range from segmentList");
									}
								}
							}
						}
						else
						{
							const auto &segmentURLs = segmentList->GetSegmentURLs();
							if (pMediaStreamContext->fragmentIndex < segmentURLs.size() && segmentURLs[pMediaStreamContext->fragmentIndex])
							{
								auto *segmentURL = segmentURLs[pMediaStreamContext->fragmentIndex];
								auto rawAttrs = segmentList->GetRawAttributes();
								if (rawAttrs.find("customlist") == rawAttrs.end())
								{
									ConstructFragmentURL(uriInfo.url, fragmentDescriptor.get(), segmentURL->GetMediaURI(), aamp->mConfig);
									uriInfo.range = segmentURL->GetMediaRange();
									uriList[fragmentDescriptor->Bandwidth] = std::move(uriInfo);
								}
								else
								{
									AAMPLOG_ERR("segmentList is unsupported (customlist)");
								}
							}
						}
					}
				}
			}
		}
	}
}

/**
 * @fn UseIframeTrack
 * @brief Check if AAMP is using an iframe track
 *
 * @return true if AAMP is using an iframe track, false otherwise
 */
bool StreamAbstractionAAMP_MPD::UseIframeTrack(void)
{
	bool useIframe = trickplayMode;
	/* If using AAMP Local TSB and IFrame track extraction is enabled, iframe are extracted from the video track stored
	in TSB instead of the iframe track. */
	if (aamp->IsLocalAAMPTsb() && aamp->IsIframeExtractionEnabled())
	{
		useIframe = false;
	}
	else if (aamp->IsVODIframeSynthesisEnabled() && mVODSynthesisIframeActive)
	{
		/* VOD iframe synthesis: download regular video segments and synthesize
		   I-frame via ConvertToKeyFrame(). No dedicated iframe track is used.
		   mVODSynthesisIframeActive ensures this path is skipped when a real
		   iframe adaptation was selected in StreamSelection, preventing a mismatch
		   between the adaptation context and the adaptations enumerated by
		   UpdateStreamInfo / GenerateFragmentURLList. */
		useIframe = false;
	}
	return useIframe;
}

/**
 * @fn GetNextAdInBreak
 * @brief Get the next valid ad in the ad break
 * @param[in] direction will be 1 or -1 depending on the playback rate
 */
void StreamAbstractionAAMP_MPD::GetNextAdInBreak(int direction)
{
	if (direction == 1 || direction == -1)
	{
		mCdaiObject->mCurAdIdx += direction;
		while( mCdaiObject->mCurAdIdx < mCdaiObject->mCurAds->size() && mCdaiObject->mCurAdIdx >= 0 )
		{
			if( mCdaiObject->mCurAds->at(mCdaiObject->mCurAdIdx).invalid )
			{
				AAMPLOG_INFO("Ad index to be played[%d] is invalid, moving to next one",mCdaiObject->mCurAdIdx);
				mCdaiObject->mCurAdIdx += direction;
			}
			else
			{
				AAMPLOG_INFO("Ad index to be played[%d] is valid",mCdaiObject->mCurAdIdx);
				break;
			}
		}
	}
	else
	{
		AAMPLOG_ERR("Invalid value[%d] for direction, not expected!", direction);
	}
}

/*
 * @fn DoEarlyStreamSinkFlush
 * @brief Checks if the stream need to be flushed or not
 *
 * @param newTune true if this is a new tune, false otherwise
 * @param rate playback rate
 * @return true if stream should be flushed, false otherwise
 */
bool StreamAbstractionAAMP_MPD::DoEarlyStreamSinkFlush(bool newTune, float rate)
{
	/* Determine if early stream sink flush is needed based on configuration and playback state
	 * Do flush to PTS position from manifest when:
	 * 1. EnableMediaProcessor is disabled or EnableMediaProcessor enabled but segment timeline enabled (media processor will not flush in this case), OR
	 * 2. EnablePTSReStamp is disabled, or play rate is normal (AAMP_NORMAL_PLAY_RATE). Here, we are using the flush(0) that occurs else where
	 */
	bool enableMediaProcessor = ISCONFIGSET(eAAMPConfig_EnableMediaProcessor);
	bool enablePTSReStamp = ISCONFIGSET(eAAMPConfig_EnablePTSReStamp);
	bool doFlush = ((!enableMediaProcessor || mIsSegmentTimelineEnabled) &&
					(!enablePTSReStamp || rate == AAMP_NORMAL_PLAY_RATE));
	AAMPLOG_INFO("doFlush=%d, newTune=%d, rate=%f, enablePTSReStamp=%d",
				 doFlush, newTune, rate, enablePTSReStamp);
	return doFlush;
}

/**
 * @brief Should flush the stream sink on discontinuity or not.
 * When segment timeline is enabled, media processor will be in pass-through mode
 * and will not do delayed flush.
 * @return true if stream should be flushed, false otherwise
 */
bool StreamAbstractionAAMP_MPD::DoStreamSinkFlushOnDiscontinuity()
{
	/*
	 * Truth table for DoStreamSinkFlushOnDiscontinuity:
	 * | enableMediaProcessor | mIsSegmentTimelineEnabled | Result |
	 * |----------------------|---------------------------|--------|
	 * | false                | false                     | true   | (there will be no delayed flush)
	 * | false                | true                      | true   |
	 * | true                 | false                     | false  | (media processor will do delayed flush)
	 * | true                 | true                      | true   | (media processor will not flush)
	 */
	bool doFlush = (!ISCONFIGSET(eAAMPConfig_EnableMediaProcessor) || mIsSegmentTimelineEnabled);
	AAMPLOG_INFO("doFlush=%d", doFlush);
	return doFlush;
}
/**
 * @fn clearFirstPTS
 * @brief Clears the mFirstPTS value to trigger update of first PTS
 */
void StreamAbstractionAAMP_MPD::clearFirstPTS(void)
{
	mFirstPTS = 0.0;
}

/**
 * @fn ShouldCheckOnlyIframeAdaptation
 * @brief Helper function to determine if only iframe adaptations should be checked
 * @retval Return true if only iframe adaptations should be checked, false otherwise
 */
bool StreamAbstractionAAMP_MPD::ShouldCheckOnlyIframeAdaptation() const
{
	// If playing at normal rate, check all adaptations.
	// For trick modes, check only iframe adaptations (unless using AAMP TSB)
	// The pipeline will be flushed if the rate changes. The rate will not
	// change while Init() or other methods are executing.
	bool checkOnlyIframeAdaptation = (aamp->rate != AAMP_NORMAL_PLAY_RATE);

	// When using local AAMP TSB, i/frame track is not used,
	// so check all adaptations regardless of playback rate.
	if (aamp->IsLocalAAMPTsb())
	{
		checkOnlyIframeAdaptation = false;
	}
	else if (aamp->IsVODIframeSynthesisEnabled() && mVODSynthesisIframeActive)
	{
		/* Synthesis mode: select regular video adaptation even during trickplay;
		   ConvertToKeyFrame() will strip it to an I-frame after download.
		   mVODSynthesisIframeActive prevents bypassing a real iframe adaptation
		   that StreamSelection may have selected for the current period. */
		checkOnlyIframeAdaptation = false;
	}

	return checkOnlyIframeAdaptation;
}

/**
 * @fn IsEmptyPeriod
 * @param[in] iPeriodIndex Index of the period to check whether it is empty
 * @retval Return true on empty Period
 */
bool StreamAbstractionAAMP_MPD::IsEmptyPeriod(int iPeriodIndex) const
{
	return mMPDParseHelper->IsEmptyPeriod(iPeriodIndex, ShouldCheckOnlyIframeAdaptation());
}

/**
 * @fn GetManifestUpdateCounter
 * @brief Returns the current manifest update counter from the primary track.
 *        Callers should snapshot this before performing any check or download work
 *        that leads to WaitForManifestUpdate(sinceGeneration).
 */
uint32_t StreamAbstractionAAMP_MPD::GetManifestUpdateCounter()
{
	MediaTrack *primary = GetMediaTrack(GetPrimaryTrackType());
	if (primary)
	{
		return primary->GetManifestUpdateCounter();
	}
	AAMPLOG_WARN("BUG! Primary track is not available to get manifest update counter");
	return 0;
}

/**
 * @fn WaitForManifestUpdate
 * @brief Waits for the manifest update to complete by waiting on the primary track's manifest update condition variable.
 */
void StreamAbstractionAAMP_MPD::WaitForManifestUpdate()
{
	// Compared to HLS, there is only one fetcher thread for DASH for video, audio and subtitle tracks,
	// so the primary track is used for synchronizing manifest updates.
	MediaTrack *primary = GetMediaTrack(GetPrimaryTrackType());
	if (primary)
	{
		primary->WaitForManifestUpdate();
	}
	else
	{
		AAMPLOG_WARN("BUG! Primary track is not available to wait for manifest update");
	}
}

/**
 * @fn WaitForManifestUpdate (sinceGeneration overload)
 * @brief Waits until the update counter advances past snapshotCounter.
 *        If AbortWaitForManifestUpdate() already ran after the snapshot was
 *        taken, the predicate fires immediately — no lost-wakeup.
 * @param[in] snapshotCounter The manifest update counter snapshot taken before the update that triggers this wait.
 */
void StreamAbstractionAAMP_MPD::WaitForManifestUpdate(uint32_t snapshotCounter)
{
	MediaTrack *primary = GetMediaTrack(GetPrimaryTrackType());
	if (primary)
	{
		primary->WaitForManifestUpdate(snapshotCounter);
	}
	else
	{
		AAMPLOG_WARN("BUG! Primary track is not available to wait for manifest update");
	}
}

/**
 * @fn AbortWaitForManifestUpdate
 * @brief Aborts waiting for the manifest update by signaling the primary track's manifest update condition variable.
 */
void StreamAbstractionAAMP_MPD::AbortWaitForManifestUpdate()
{
	MediaTrack *primary = GetMediaTrack(GetPrimaryTrackType());
	if (primary)
	{
		primary->AbortWaitForManifestUpdate();
	}
	else
	{
		AAMPLOG_WARN("BUG! Primary track is not available to abort wait for manifest update");
	}
}
