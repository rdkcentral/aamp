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

/**************************************
* @file AampMPDDownloader.h
* @brief MPD Downloader for Aamp
**************************************/

#ifndef __AAMP_MPD_DOWNLOADER_H__
#define __AAMP_MPD_DOWNLOADER_H__

#include <stdint.h>
#include <unordered_map>
#include <vector>
#include <iterator>
#include <algorithm>
#include <map>
#include <string>
#include <mutex>
#include <queue>
#include <sys/time.h>
#include <iostream>
#include <string>
#include <curl/curl.h>
#include <chrono>
#include <functional>
#include <condition_variable> // std::condition_variable, std::cv_status
#include <memory>
#include <string>
#include <atomic>
#include <stdint.h>
#include "libdash/IMPD.h"
#include "libdash/INode.h"
#include "libdash/IDASHManager.h"
#include "libdash/IProducerReferenceTime.h"
#include "libdash/xml/Node.h"
#include "libdash/helpers/Time.h"
#include "libdash/xml/DOMParser.h"
#include <libxml/xmlreader.h>
#include <thread>
#include "AampCurlDefine.h"
#include "AampCurlDownloader.h"
#include "AampDefine.h"
#include "AampLogManager.h"
#include "AampMPDParseHelper.h"
#include "AampCMCDCollector.h"
#include "dash/mpd/MPDModel.h"
#include "dash/mpd/MPDSegmenter.h"
#include "AampLLDASHData.h"
#include "AampMPDUtils.h"

class TailDropTracker;

typedef void (*ManifestUpdateCallbackFunc)(void *);

/**
 * @brief Kinds of event the manifest downloader reports through ManifestEventCallbackFunc.
 */
enum class ManifestEventType
{
	Stall	///< A live manifest has not advanced for at least three segment durations; sent once per stale period
};

/**
 * @brief Manifest downloader event. The fields that apply depend on @ref type.
 */
struct ManifestEvent
{
	ManifestEventType type{ManifestEventType::Stall};	///< Which event this is
	long long stalledForMs{0};		///< Stall: time since the manifest publishTime last advanced (ms)
	uint64_t segmentDurationMs{0};	///< Stall: segment duration the threshold is based on (ms)
	uint64_t thresholdMs{0};		///< Stall: stall threshold, 3 x segment duration (ms)
	uint64_t publishTimeMs{0};		///< Stall: last observed manifest publishTime (ms since epoch)
};

/**
 * @brief Callback for manifest downloader events. Invoked on the downloader thread.
 */
typedef std::function<void(const ManifestEvent &)> ManifestEventCallbackFunc;

/**
 * @brief Manifest-refresh status shared between downloader and player private instance.
 */
struct ManifestRefreshStatus
{
	AAMPStatusType type;  /**< Refresh status from the latest manifest refresh */
	int errorCode;        /**< HTTP/curl code if manifest failed */
	long long failingForMs; /**< How long refreshes have been failing continuously; 0 when the latest refresh succeeded */

	ManifestRefreshStatus(
		AAMPStatusType retryType = AAMPStatusType::eAAMPSTATUS_OK,
		int code = 0,
		long long failingMs = 0)
		: type(retryType), errorCode(code), failingForMs(failingMs)
	{
	}
};

/**
 * @struct _manifestDownloadConfig
 * @brief structure to store the download configuration
 */
typedef struct _manifestDownloadConfig
{
	DownloadConfigPtr mDnldConfig;
	std::string mTuneUrl; 		// url used for tuning the stream
	std::string mStichUrl; 		// url mpd to be stitched before the tuneUrl
	MPDStichOptions	mMPDStichOption;
	bool mIsLLDConfigEnabled;
	bool mCullManifestAtTuneStart;	// Remove the Start of the Manifest to the liveOffset
	bool mTrimPeriodTailSegments;	// Drop Period-tail segments that overrun @duration
	int  mTSBDuration;			// pass the TSB duration of the manifest to be managed
	int  mStartPosnToTSB;		// Position where MPD has to be truncated at the start of playback

	int mHarvestCountLimit;			/**< Harvest count */
	int mHarvestConfig;				/**< Harvest config */
	std::string mHarvestPathConfigured;    // Harvest Path
	AampCMCDCollector* mCMCDCollector; // new variable for cmcd header collector
	std::string mPreProcessedManifest; // provided pre-processed manifest file
	int mPlayerId;

	_manifestDownloadConfig( int playerId ) :mDnldConfig(std::make_shared<DownloadConfig> ()),mTuneUrl(),mStichUrl(),
									mIsLLDConfigEnabled(false),	mCullManifestAtTuneStart(false),mTrimPeriodTailSegments(false),mTSBDuration(-1),
									mStartPosnToTSB(-1),mCMCDCollector(nullptr),mMPDStichOption(OPT_1_FULL_MANIFEST_TUNE),
									mHarvestCountLimit(0),mHarvestConfig(0),mHarvestPathConfigured(),mPreProcessedManifest(),mPlayerId(playerId) {}

	_manifestDownloadConfig(const _manifestDownloadConfig& other): mDnldConfig(other.mDnldConfig),mTuneUrl(other.mTuneUrl),
								mStichUrl(other.mStichUrl),mIsLLDConfigEnabled(other.mIsLLDConfigEnabled),
								mCullManifestAtTuneStart(other.mCullManifestAtTuneStart), mTrimPeriodTailSegments(other.mTrimPeriodTailSegments), mTSBDuration(other.mTSBDuration),
								mStartPosnToTSB(other.mStartPosnToTSB),mCMCDCollector(other.mCMCDCollector),
								mMPDStichOption(other.mMPDStichOption),mHarvestCountLimit(other.mHarvestCountLimit),
								mHarvestConfig(other.mHarvestConfig),mHarvestPathConfigured(other.mHarvestPathConfigured),mPreProcessedManifest(other.mPreProcessedManifest),mPlayerId(other.mPlayerId) {}


	_manifestDownloadConfig& operator=(const _manifestDownloadConfig& other)
	{
		_manifestDownloadConfig temp(other);
		std::swap(*this, temp);
		return *this;
	}
	~_manifestDownloadConfig()
	{
		mDnldConfig		=	NULL;
	}

public:
	void show();
}ManifestDownloadConfig;

/**
 * @struct _manifestDownloadResponse
 * @brief structure to store the downloaded ManifestData
 */
typedef struct _manifestDownloadResponse
{
	DownloadResponsePtr mMPDDownloadResponse;
	std::shared_ptr<dash::mpd::IMPD> mMPDInstance;
	bool mIsLiveManifest;
	bool mRefreshRequired;
	bool mTrimPeriodTailSegments; /**< Enables TrimPeriodTailSegments() in parseMPD() */
	std::shared_ptr<TailDropTracker> mTailDropTracker; /**< Shared with the downloader; null means dropped segments are not reported */
	AAMPStatusType mMPDStatus;
	Node *mRootNode;
	std::shared_ptr<DashMPDDocument> mDashMpdDoc;
	uint64_t mLastPlaylistDownloadTimeMs; // Last playlist refresh time
private:
	AampMPDParseHelperPtr	mMPDParseHelper;

	void trimPeriodTails();

public:
	_manifestDownloadResponse() : mMPDDownloadResponse(std::make_shared<DownloadResponse>()), mMPDInstance(nullptr), mIsLiveManifest(false), mRefreshRequired(false), mTrimPeriodTailSegments(false), mMPDStatus(AAMPStatusType::eAAMPSTATUS_OK), mRootNode(NULL), mDashMpdDoc(nullptr), mLastPlaylistDownloadTimeMs(0), mMPDParseHelper(std::make_shared<AampMPDParseHelper>()) {}

	_manifestDownloadResponse& operator=(const _manifestDownloadResponse& other)
	{
		_manifestDownloadResponse temp(other);
		std::swap(*this, temp);
		return *this;
	}

	~_manifestDownloadResponse();

	_manifestDownloadResponse(const _manifestDownloadResponse& other)
	: mMPDDownloadResponse(other.mMPDDownloadResponse),
	  mMPDInstance(other.mMPDInstance),
	  mIsLiveManifest(other.mIsLiveManifest),
	  mRefreshRequired(other.mRefreshRequired),
	  mTrimPeriodTailSegments(other.mTrimPeriodTailSegments),
	  mTailDropTracker(other.mTailDropTracker),
	  mMPDStatus(other.mMPDStatus),
	  mRootNode(other.mRootNode),
	  mDashMpdDoc(other.mDashMpdDoc),
	  mLastPlaylistDownloadTimeMs(other.mLastPlaylistDownloadTimeMs),
	  mMPDParseHelper(std::make_shared<AampMPDParseHelper>(*(other.mMPDParseHelper))){} // Copy the content


public:
	/**
	 * @brief Displays the manifest download response.
	 */
	void show();
	/**
	 * @brief Retrieves the headers from the manifest download response.
	 */
	std::vector<std::string> GetManifestDownloadHeaders() { return mMPDDownloadResponse->mResponseHeader;	}
	/**
	 * @brief Parses the MPD document.
	 */
	void parseMpdDocument();
	/**
	 *   @fn parseMPD
	 *   @brief parseMPD function to parse the downloaded MPD file
	 */
	void parseMPD();
	/**
	 * @brief Creates a clone of the manifest download response.
	 *
	 * @return A shared pointer to the cloned manifest download response.
	 */
	std::shared_ptr<_manifestDownloadResponse> clone();
	/**
	 * @brief Retrieves the MPD parse helper.
	 *
	 * @return A shared pointer to the AampMPDParseHelper.
	 */
	AampMPDParseHelperPtr 	GetMPDParseHelper() { return mMPDParseHelper;}
	void 					SetMPDParseHelper(AampMPDParseHelperPtr helper) { mMPDParseHelper = helper; }
}ManifestDownloadResponse;

typedef std::shared_ptr<ManifestDownloadResponse> ManifestDownloadResponsePtr;
#define MakeSharedManifestDownloadResponsePtr std::make_shared<ManifestDownloadResponse>

typedef std::shared_ptr<ManifestDownloadConfig> ManifestDownloadConfigPtr;


class AampMPDDownloader
{
public:
	/**
	*   @fn AampMPDDownloader
	*   @brief Default Constructor
	*/
	AampMPDDownloader();
	/**
	*   @fn ~AampMPDDownloader
	*   @brief  Destructor
	*/
	~AampMPDDownloader();

	/**
	*	@fn Initialize
	*	@brief Function to initialize MPD Downloader
	*/
	void Initialize(ManifestDownloadConfigPtr mpdDnldCfg, std::string appName="",std::function<std::pair<std::string,int>()> mpdPreProcessFuncptr = nullptr);

	/**
	 *	@fn SetMpdPreProcessErrorCode
	 *	@brief Override the error code emitted when mMpdPreProcessFuncptr returns an
	 *	       empty string.  Intended for unit-test injection of non-timeout errors.
	 */
	void SetMpdPreProcessErrorCode(int errorCode) { mPreProcessErrorCode = errorCode; }

	/**
	*	@fn Release
	*	@brief Function to clear/release all the allocation for MPD Downloader
	*/
	void Release();

	/**
	*	@fn RequestStop
	*	@brief Signal stop, cancel active work, and preserve the last manifest without waiting.
	*/
	void RequestStop();

	/**
	*	@fn Start
	*	@brief Function to start the download based on the Initialization set
	*/
	void Start();

	/**
	*	@fn Pause
	*	@brief Function to Pause the live refresh / MPD downloader
	*/
	void Pause();
	/**
	*	@fn GetManifest
	*	@brief Function to Get the Manifest data from MPD Downloader
	*/
	ManifestDownloadResponsePtr GetManifest(bool bWait=true , int iWaitDuration=50, int errorSimulation=-1);
	/**
	*	@fn SetNetworkTimeout
	*	@brief Function to Set NetworkTimeout in Sec
	*/
	void SetNetworkTimeout(uint32_t iDurationSec);
	/**
	*	@fn SetStallTimeout
	*	@brief Function to Set SetStallTimeout in Sec
	*/
	void SetStallTimeout(uint32_t iDurationSec);
	/**
	*	@fn SetStartTimeout
	*	@brief Function to Set StartTimeout in Sec
	*/
	void SetStartTimeout(uint32_t iDurationSec);
	/**
	*	@fn SetBufferAvailability
	*	@brief Function to Set Buffer Value ( needed for Manifest refresh)
	*/
	void SetBufferAvailability(int iLatencyVal);
	/**
	*	@fn GetEffectiveUrl
	*	@brief Function to Get Effective Url
	*/
	std::string GetEffectiveUrl();
	/**
	*	@fn GetManifestError
	*	@brief Function to Get Manifest Download/Parse error in String format
	*/
	std::string GetManifestError();
	/**
	 * @fn RegisterCallback
	 * @brief Registers a callback function for manifest update notifications.
	 */
	void RegisterCallback(ManifestUpdateCallbackFunc fnPtr, void *);
	/**
	 * @fn GetManifestRefreshStatus
	 * @brief Return latest manifest-refresh state.
	 */
	ManifestRefreshStatus GetManifestRefreshStatus() const;
	/**
	 * @fn UnRegisterCallback
	 * @brief Unregister the callback function for manifest update notifications.
	 */
	void UnRegisterCallback();
	/**
	 * @fn RegisterEventCallback
	 * @brief Registers the callback notified of manifest events, e.g. a stalled live manifest.
	 *        Replaces any previously registered callback. The callback runs on the downloader
	 *        thread and stays registered across Initialize()/Release() until replaced or
	 *        UnRegisterEventCallback() is called. Release() joins the downloader thread, so no
	 *        call is made after it returns.
	 * @param[in] callback Function to invoke for each event
	 */
	void RegisterEventCallback(ManifestEventCallbackFunc callback);
	/**
	 * @fn UnRegisterEventCallback
	 * @brief Removes the manifest event callback; later events are dropped.
	 */
	void UnRegisterEventCallback();
	/**
	 * @fn IsMPDLowLatency
	 * @brief Checks if the MPD has low latency mode enabled.
	 */
	bool IsMPDLowLatency(AampLLDashServiceData &LLDashData);
	/**
	 * @fn IsDownloaderDisabled
	 * @brief Return the Downloader disabled status
	 */
	bool IsDownloaderDisabled() {return mReleaseCalled || mStopRequested;}
	/**
	 * @fn GetLastDownloadMPDSize
	 * @brief Function to last downloaded manifest data
	 */
	void GetLastDownloadedManifest(std::string& manifestBuffer);

	//copy constructor
	AampMPDDownloader(const AampMPDDownloader&)=delete;
	//copy assignment operator
	AampMPDDownloader& operator=(const AampMPDDownloader&) = delete;

	/**
	 * @fn SetCurrentPositionDeltaToManifestEnd
	 * @brief function to set the delta between current position and manifestEnd
	 */
	void SetCurrentPositionDeltaToManifestEnd(int delta) {mCurrentposDeltaToManifestEnd = delta;}

	/*
	 * @fn GetPublishTime
	 * @brief function to get the manifest publish time
	 * @return publish time in milliseconds
	 */
	uint64_t GetPublishTime() { return mPublishTime;}

private:

	/**
	*	@fn getManifestRefreshWait
	*	@brief Function to calculate manifest refresh rate
	*/
	int getManifestRefreshWait();
	/**
	*	@fn sleepForTimeBeforeNextRefresh
	*	@brief Function to sleep for the duration passed and get interrupted based on the
	*	cond variable trigger
	*/
	void sleepForTimeBeforeNextRefresh(int iWaitIntervalSec);
	/**
	*	@fn decodeManifestError
	*	@brief Function to decode Manifest Error to String
	*/
	void decodeManifestError(AAMPStatusType eMPDErr);
	/**
	*	@fn downloadMPD
	*	@brief Function to download manifest file
	*/
	void downloadMPD();
	/**
	*	@fn downloadMPDThread1
	*	@brief Thread Function to download manifest file and refresh it if live
	*/
	void downloadMPDThread1();

	/**
	*	@fn downloadNotifierThread
	*	@brief Thread Function to notify the registered user fo manifest refresh. This will avoid any delays in
	*			main loop function
	*/
	void downloadNotifierThread();
	/**
	*	@fn readMPDData
	*	@brief Function to parse the downloaded manifest response from curl downloader
	*/
	bool readMPDData(ManifestDownloadResponsePtr mMPD);
	/**
	 *	@fn waitForRefreshInterval
	 *	@brief Function to wait for refresh interval before next download
	 *
	 *	@param waitMs Actual duration to sleep in milliseconds. The caller
	 *	should subtract already-elapsed time from mRefreshInterval
	 *	so the total download + wait cycle matches the intended update period.
	 */
	bool waitForRefreshInterval(uint32_t waitMs);
	/**
	*	@fn keepManifestTimeline
	*	@brief Function to maintain the manifest timeline across live and static transitions
	*
	*	@param parseHelper Parse helper for the manifest
	*	@param isLiveManifest Boolean indicating if the manifest is live
	*	@param playlistDownloadTimeMs Download time of the playlist in milliseconds
	*
	*	@return true if static transition is detected, false otherwise
	*/
	bool keepManifestTimeline(const AampMPDParseHelperPtr& parseHelper,	bool isLiveManifest, uint64_t playlistDownloadTimeMs);
	/**
	*	@fn pushDownloadDataToQueue
	*	@brief Function to push the download MPD to Queue for collector to read it
	*/
	void pushDownloadDataToQueue();
	/**
	*	@fn showDownloadMetrics
	*	@brief Function to show download Metrics
	*/
	void showDownloadMetrics(DownloadResponsePtr dnldPtr, int totalPerformanceTime);
	/**
	*	@fn stichToCachedManifest
	*	@brief Function called to Stich the cached manifest with downloaded manifest
	*/
	void stichToCachedManifest(ManifestDownloadResponsePtr mpdToAppend);
	/**
	*	@fn isMPDLowLatency
	*	@brief Function to parse the manifest and check if DASH Low latency is supported in the manifest and read parameters
	*/
	bool isMPDLowLatency(ManifestDownloadResponsePtr mMPD, AampLLDashServiceData &LLDashData);
	/**
	*	@fn getMeNextManifestDownloadWaitTime
	*	@brief Function to calculate the download refresh interval
	*/
	uint32_t getMeNextManifestDownloadWaitTime(ManifestDownloadResponsePtr mMPD);
	/**
	*	@fn GetCMCDHeader
	*	@brief Function to get CMCD Headers to pack during download
	*/
	std::unordered_map<std::string, std::vector<std::string>> getCMCDHeader();
	/**
	*	@fn harvestManifest
	*	@brief Function to harvest the downloaded manifest
	*/
	void harvestManifest();
	/**
	*	@fn getManifestStallThresholdMs
	*	@brief Stall threshold (3 x segment duration) for live streams; 0 when not applicable
	*/
	uint64_t getManifestStallThresholdMs() const;
	/**
	*	@fn getManifestSegmentDurationSec
	*	@brief Segment duration (seconds) of a live manifest; 0 if it cannot be determined
	*/
	double getManifestSegmentDurationSec(const ManifestDownloadResponsePtr& dnldManifest) const;
	/**
	*	@fn checkManifestUpdateStall
	*	@brief Reports (once per stale period) a live manifest whose publishTime has not advanced for the threshold
	*/
	void checkManifestUpdateStall();
	/**
	*	@fn dispatchManifestEvent
	*	@brief Hands an event to the registered callback; dropped if none is registered
	*/
	void dispatchManifestEvent(const ManifestEvent &event);
	/**
	*	@fn resetManifestStallTracking
	*	@brief Clears the stall baseline and the reported latch
	*/
	void resetManifestStallTracking();
private:

	std::queue<ManifestDownloadResponsePtr> mMPDBufferQ;
	uint32_t mMPDBufferSize;
	std::mutex mMPDBufferMutex;

	std::recursive_mutex mMPDDnldMutex;
	// Download network configuration
	ManifestDownloadConfigPtr mMPDDnldCfg;
	// Remembers which tail-segment drops were already reported; reset by Initialize()
	std::shared_ptr<TailDropTracker> mTailDropTracker;
	// Download data
	ManifestDownloadResponsePtr mMPDData;
	ManifestDownloadResponsePtr mCachedMPDData;

	uint32_t mRefreshInterval ; 		// refresh interval in mSec
	int mLatencyValue;			// buffer value to be considered for manifest refresh

	std::thread mDownloaderThread_t1;
	std::thread mDownloaderThread_t2;
	std::thread mDownloadNotifierThread;

	AampCurlDownloader mDownloader1;
	AampCurlDownloader mDownloader2;

	std::mutex mRefreshMtx;
	std::condition_variable mRefreshCondVar;

	std::condition_variable mMPDDnldDataCondVar;

	std::mutex mMPDNotifierCbMtx;
	std::mutex mMPDNotifierWaitMtx;
	std::condition_variable mMPDNotifierCondVar;

	std::mutex mReleaseMtx; // Worker threads must not acquire this mutex.
	bool mReleaseCompleted{false};
	std::atomic<bool> mReleaseCalled;
	std::atomic<bool> mStopRequested{false};
	bool mCheckedLLDData;
	std::string mAppName;
	ManifestUpdateCallbackFunc mManifestUpdateCb;
	void *mManifestUpdateCbArg;
	std::atomic<bool> mManifestUpdateCbRegistered{false};

	unsigned int mManifestRefreshCount; 	/**< counter which keeps the count of manifest/Playlist success refresh */

	bool mIsLowLatency;  /**< Flag indicating whether it is a low latency stream or not.*/
	AampLLDashServiceData mLLDashData; /**< Parsed LLDash Data*/
	int mCurrentposDeltaToManifestEnd; /* Delta between current pos and ManifestEnd */
	uint64_t mPublishTime; 		   /* Publish time of updated manifest*/
	int mMinimalRefreshRetryCount;  /* A counter to checks if the publication time remains the same for 2 consecutive refresh*/
	std::atomic_bool mMPDNotifyPending ; /*To allow wait for downloadNotifier based on NotifyPending Status */
	std::function<std::pair<std::string,int>()> mMpdPreProcessFuncptr; /* function invoked to read the available preprocessed manifest data or to send event if manifest data is not available */
	int mPreProcessErrorCode; /**< curl/HTTP error injected when mMpdPreProcessFuncptr returns empty; default CURLE_OPERATION_TIMEDOUT */
	std::atomic<int> mManifestRefreshErrorCode;
	std::atomic<AAMPStatusType> mManifestRefreshErrorType;
	std::atomic<long long> mManifestRefreshFailureStartMs{-1}; /**< Steady-clock start of the current refresh outage; -1 when refreshes are succeeding */
	double mLastLiveFirstPeriodStart{0.0};
	double mLastLiveFirstSegmentStart{-1.0};
	uint64_t mStallPublishTimeMs{0};          /**< Last non-zero publishTime seen on a live DASH manifest */
	long long mStallPublishSeenAtMs{-1};      /**< Steady-clock time at which mStallPublishTimeMs was first observed; -1 if untracked */
	double mStallSegmentDurationSec{0.0};     /**< Segment duration used for the stall threshold; 0 if unknown */
	bool mManifestStallReported{false};       /**< Stall already reported for the current stale period */
	std::mutex mEventCallbackMutex;           /**< Guards mEventCallback; never held while the callback runs */
	ManifestEventCallbackFunc mEventCallback; /**< Registered manifest event callback; empty if none */
};

#endif /* __AAMP_MPD_DOWNLOADER_H__ */
