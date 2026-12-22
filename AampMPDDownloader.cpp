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
* @file AampMPDDownloader.cpp
* @brief MPD Downloader for Aamp
**************************************/


#include "AampCurlDownloader.h"
#include "AampMPDDownloader.h"
#include "AampMPDTailTrim.h"
#include "AampUtils.h"
#include "AampLogManager.h"
#include <inttypes.h>
#include <cmath>
#include <limits>


#define DEFAULT_INTERVAL_BETWEEN_MPD_UPDATES_MS 3000

void _manifestDownloadResponse::show()
{
	mMPDDownloadResponse->show();
	AAMPLOG_INFO("IsLive : %d", mIsLiveManifest);
	AAMPLOG_INFO("MPD RetStatus : %d", mMPDStatus);
	if(mMPDInstance)
	{
		if(mMPDInstance->GetLocations().size())
		{
			 AAMPLOG_INFO("location: %s", mMPDInstance->GetLocations()[0].c_str());
		}
		AAMPLOG_INFO("type: %s", mMPDInstance->GetType().c_str());
		const auto& periods = mMPDInstance->GetPeriods();
		AAMPLOG_INFO("Size of 'periods': %zu", periods.size());
		AAMPLOG_INFO("Minimum Update Period:  %s", mMPDInstance->GetMinimumUpdatePeriod().c_str());
	}
}

 _manifestDownloadResponse::~_manifestDownloadResponse()
{
	if(mRootNode != NULL)
	{
		SAFE_DELETE(mRootNode);
	}

	mMPDDownloadResponse = NULL;
	mDashMpdDoc = NULL;

}

void _manifestDownloadResponse::parseMpdDocument()
{
	AAMPLOG_TRACE("Enter");
	if(mDashMpdDoc == nullptr)
	{
		mDashMpdDoc = std::make_shared<DashMPDDocument>(mMPDDownloadResponse->getString());
	}
	AAMPLOG_TRACE("Exit");
}

std::shared_ptr<_manifestDownloadResponse> _manifestDownloadResponse::clone()
{
	AAMPLOG_TRACE("Enter");
	std::shared_ptr<_manifestDownloadResponse> clonedDoc = std::make_shared<_manifestDownloadResponse>(*this);
	if(this->mDashMpdDoc)
	{
		clonedDoc->mDashMpdDoc = this->mDashMpdDoc->clone(true);
	}
	clonedDoc->mMPDDownloadResponse = std::make_shared<DownloadResponse>(*this->mMPDDownloadResponse);
	clonedDoc->mMPDDownloadResponse->mDownloadData = mMPDDownloadResponse->mDownloadData;
	clonedDoc->mMPDParseHelper = std::make_shared<AampMPDParseHelper>(*this->mMPDParseHelper);
	clonedDoc->mRootNode = NULL;

	// No reporting: this is a backup clone used for manifest refresh fallback.
	// The original manifest was already parsed and drops were reported.
	// Re-parsing the same timeline should not re-report the same segments.
	clonedDoc->mTailDropTracker = nullptr;
	clonedDoc->parseMPD();
	AAMPLOG_TRACE("Exit");
	return clonedDoc;
}

void _manifestDownloadResponse::trimPeriodTails()
{
	const std::vector<DroppedSegment> dropped = TrimPeriodTailSegments(mMPDInstance.get(), AAMP_DASH_PERIOD_TAIL_START_TOLERANCE_SEC, AAMP_DASH_PERIOD_TAIL_MIN_OVERHANG_SEC);
	if (mTailDropTracker)
	{
		for (const DroppedSegment &segment : mTailDropTracker->Update(dropped))
		{
			LogDroppedSegment(segment);
		}
	}
}

/**
*   @fn parseMPD
*   @brief parseMPD function to parse the downloaded MPD file
*/
void _manifestDownloadResponse::parseMPD()
{
	std::string manifestStr;
	xmlTextReaderPtr mXMLReader =   NULL; // Initialize to nullptr

	if(this->mMPDDownloadResponse)
	{
		manifestStr = mMPDDownloadResponse->getString();
	}

	if(!manifestStr.empty())
	{
		// Parse the MPD and create mpd object ;
		uint32_t fetchTime = Time::GetCurrentUTCTimeInSec();

		mXMLReader = xmlReaderForMemory( (char *)manifestStr.c_str(), (int) manifestStr.length(), NULL, NULL, 0);
		if (mXMLReader != NULL)
		{
			int retStatus = xmlTextReaderRead(mXMLReader);
			if (retStatus == 1)
			{
				if (mRootNode)
				{
					SAFE_DELETE(mRootNode);
				}

				mRootNode = MPDProcessNode(&mXMLReader, mMPDDownloadResponse->sEffectiveUrl);
				if(mRootNode != NULL)
				{
					MPD *mpd = mRootNode->ToMPD();
					if (mpd)
					{
						mpd->SetFetchTime(fetchTime);
						std::shared_ptr<dash::mpd::IMPD> tmp_ptr(mpd);
						mMPDInstance = std::move(tmp_ptr);
						if (mTrimPeriodTailSegments)
						{
							// Must precede Initialize(), which caches Period start/duration/end
							trimPeriodTails();
						}
						mMPDStatus = AAMPStatusType::eAAMPSTATUS_OK;
						mMPDParseHelper->Initialize(mpd);
					}
					else
					{
						mMPDStatus = AAMPStatusType::eAAMPSTATUS_MANIFEST_CONTENT_ERROR;
					}
				}
				else if (mRootNode == NULL)
				{
					mMPDStatus = AAMPStatusType::eAAMPSTATUS_MANIFEST_PARSE_ERROR;
				}
			}
			else if (retStatus == -1)
			{
				mMPDStatus = AAMPStatusType::eAAMPSTATUS_MANIFEST_PARSE_ERROR;
			}
		}
	}
	if(mXMLReader != NULL)
	{
		xmlFreeTextReader(mXMLReader);
		mXMLReader = NULL;
	}

	AAMPLOG_INFO("Parse MPD Completed ...");
}

/**
*   @fn AampMPDDownloader
*   @brief Default Constructor
*/
AampMPDDownloader::AampMPDDownloader() :  mMPDBufferQ(),mMPDBufferSize(1),mMPDBufferMutex(),mRefreshMtx(),mRefreshCondVar(),
	mMPDDnldMutex(),mRefreshInterval(DEFAULT_INTERVAL_BETWEEN_PLAYLIST_UPDATES_MS),mLatencyValue(-1),mReleaseCalled(true),
	mMPDDnldCfg(NULL),mDownloaderThread_t1(),mDownloaderThread_t2(),mDownloader1(),mDownloader2(),mMPDData(nullptr),mAppName(""),
	mManifestUpdateCb(NULL),mManifestUpdateCbArg(NULL),mDownloadNotifierThread(),mCachedMPDData(nullptr),
	mCheckedLLDData(false),mMPDNotifierCbMtx(),mMPDNotifierCondVar(),mManifestRefreshCount(0),mIsLowLatency(false),
	mMPDDnldDataCondVar(),
	mLLDashData(),mCurrentposDeltaToManifestEnd(-1),mPublishTime(0),mMinimalRefreshRetryCount(0),
	mMPDNotifyPending(false),mPreProcessErrorCode(CURLE_OPERATION_TIMEDOUT),
	mManifestRefreshErrorCode(0),mManifestRefreshErrorType(AAMPStatusType::eAAMPSTATUS_OK)
{
}

/**
*   @fn AampMPDDownloader
*   @brief Destructor
*/
AampMPDDownloader::~AampMPDDownloader()
{
	// Clear the queue and release all the objects
	Release();
	// reset the pointers , its shared pointer, it will released automatically
	mMPDData = nullptr;
	mMPDDnldCfg = nullptr;
	mCachedMPDData = nullptr;
}

/**
*   @fn Initialize
*   @brief Initialize with MPD Download Input
*/
void AampMPDDownloader::Initialize(ManifestDownloadConfigPtr mpdDnldCfg, std::string appName,std::function<std::pair<std::string,int>()> mpdPreProcessFuncptr)
{
	if(mpdDnldCfg == nullptr)
	{
		AAMPLOG_INFO("Need a valid MPD download config.");
		return;
	}

	mAppName = std::move(appName);

	// Release and reset and previously called values
	// Initialize to be called only once . If repeatedly called , then stored vars will be
	// reset
	Release();

	std::lock_guard<std::mutex> releaseLock(mReleaseMtx);
	std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
	mStopRequested = false;
	mReleaseCalled = false;
	mReleaseCompleted = false;
	mMPDDnldCfg = std::move(mpdDnldCfg);
	mTailDropTracker = std::make_shared<TailDropTracker>();
	mLastLiveFirstPeriodStart = 0.0;
	mLastLiveFirstSegmentStart = -1.0;

	if(mpdPreProcessFuncptr)
	{
		mMpdPreProcessFuncptr = std::move(mpdPreProcessFuncptr);
	}
}

/**
*   @fn SetNetworkTimeout
*   @brief Set Network Timeout for Manifest download
*/
void AampMPDDownloader::SetNetworkTimeout(uint32_t iDurationSec)
{
	std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
	if(mMPDDnldCfg && iDurationSec > 0)
	{
		mMPDDnldCfg->mDnldConfig->iDownloadTimeout = iDurationSec;
	}
}
/**
*   @fn SetStallTimeout
*   @brief Set Stall Timeout for Manifest download
*/
void AampMPDDownloader::SetStallTimeout(uint32_t iDurationSec)
{
	std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
	if(mMPDDnldCfg)
	{
		mMPDDnldCfg->mDnldConfig->iStallTimeout = iDurationSec;
	}
}
/**
*   @fn SetStartTimeout
*   @brief Set Start Timeout for Manifest download
*/
void AampMPDDownloader::SetStartTimeout(uint32_t iDurationSec)
{
	std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
	if(mMPDDnldCfg)
	{
		mMPDDnldCfg->mDnldConfig->iStartTimeout = iDurationSec;
	}
}
/**
*   @fn SetBufferAvailability
*   @brief Set Buffer Value to calculate the manifest refresh rate
*/
void AampMPDDownloader::SetBufferAvailability(int iDurationMilliSec)
{
	std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
	mLatencyValue	=	iDurationMilliSec;
}

/**
*   @fn Release
*   @brief Release function to clear the allocation and join threads
*/
void AampMPDDownloader::Release()
{
	AAMPLOG_INFO("Release Called in MPD Downloader");

	// Serialise concurrent Release() calls so a worker thread is never joined twice.
	// mMPDDnldMutex is not used for this: the downloader thread takes it, so holding
	// it across the joins below could deadlock.
	std::lock_guard<std::mutex> releaseLock(mReleaseMtx);
	if(mReleaseCompleted)
	{
		return;
	}

	RequestStop();
	{
		if(!mReleaseCalled)
		{
			std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
			mReleaseCalled = true;
			NotifyAllSynchronised(mRefreshMtx, mRefreshCondVar);
			NotifyAllSynchronised(mMPDBufferMutex, mMPDDnldDataCondVar);
			NotifyAllSynchronised(mMPDNotifierWaitMtx, mMPDNotifierCondVar);
		}
		UnRegisterCallback();

		if(mDownloaderThread_t1.joinable())
			mDownloaderThread_t1.join();

		if(mDownloaderThread_t2.joinable())
			mDownloaderThread_t2.join();
		// Clear the headers only after the graceful exit of download threads.
		mDownloader1.CleanupCurlHeaderResources();
		mDownloader2.CleanupCurlHeaderResources();

		if(mDownloadNotifierThread.joinable())
			mDownloadNotifierThread.join();

		mDownloader1.Release();
		mDownloader2.Release();

		{
			// Swap under the lock so GetManifest never reads front() during the drain;
			// the drained entries are destroyed after the lock is released.
			std::queue<ManifestDownloadResponsePtr> drained;
			std::lock_guard<std::mutex> lock(mMPDBufferMutex);
			drained.swap(mMPDBufferQ);
		}

		/**< Reset LLD Data*/
		mLLDashData.clear();
		mMinimalRefreshRetryCount = 0; //Reset the refresh interval retry counter
		mManifestRefreshErrorType.store(AAMPStatusType::eAAMPSTATUS_OK);
		mManifestRefreshErrorCode.store(0);
		mManifestRefreshFailureStartMs.store(-1);
		mReleaseCompleted = true;
		resetManifestStallTracking();
		AAMPLOG_INFO("Release Called in MPD Downloader - Exit %ld %ld", mMPDData.use_count(),mMPDDnldCfg.use_count());
	}
}

/**
*   @fn Start
*   @brief Start the Manifest downloader
*/
void AampMPDDownloader::Start()
{
 	std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
	// Start the thread to initiate the download of manifest
	if(mMPDDnldCfg && !mMPDDnldCfg->mTuneUrl.empty() && !mStopRequested && !mReleaseCalled)
	{
		// start the download of tune url
		try
		{
			mDownloaderThread_t1 = std::thread(&AampMPDDownloader::downloadMPDThread1, this);
			AAMPLOG_INFO("Thread created for MPD Downloader1 [%zx]", GetPrintableThreadID(mDownloaderThread_t1));
		}
		catch(std::exception &e)
		{
			AAMPLOG_WARN("Thread create failed for MPD Downloader1 : %s", e.what());
		}
	}
	else
	{
		AAMPLOG_ERR("No Tune Url provided for download ");
	}
}

/**
*   @fn keepManifestTimeline
*   @brief Function to maintain the manifest timeline across live and static transitions
*/
bool AampMPDDownloader::keepManifestTimeline(const AampMPDParseHelperPtr& parseHelper, bool isLiveManifest,	uint64_t playlistDownloadTimeMs)
{
	if (isLiveManifest)
	{
		mLastLiveFirstPeriodStart = 0.0;
		mLastLiveFirstSegmentStart = -1.0;
		if (parseHelper && parseHelper->GetNumberOfPeriods() > 0)
		{
			mLastLiveFirstSegmentStart = parseHelper->GetFirstPeriodSegmentStart();
			if (mLastLiveFirstSegmentStart >= 0.0)
			{
				mLastLiveFirstPeriodStart =	parseHelper->GetPeriodStartTime(0, playlistDownloadTimeMs);
			}
			else
			{
				AAMPLOG_ERR("Unable to capture first video segment start from live manifest");
			}
		}
		return false;
	}

	if (parseHelper && mLastLiveFirstSegmentStart >= 0.0)
	{
		const double staticFirstSegmentStart = parseHelper->GetFirstPeriodSegmentStart();
		if (staticFirstSegmentStart >= 0.0)
		{
			const double timelineDelta = staticFirstSegmentStart - mLastLiveFirstSegmentStart;
			const double adjustedEpochStartTime = mLastLiveFirstPeriodStart + timelineDelta;
			AAMPLOG_WARN("Dynamic to static: setting adjusted timeline origin to %lf "
				"(segment start delta %lf)", adjustedEpochStartTime, timelineDelta);
			parseHelper->SetAvailabilityStartTime(adjustedEpochStartTime);
		}
		else
		{
			AAMPLOG_WARN("Unable to rebase static manifest without first video segment start");
		}
	}

	return true;
}

/**
*   @fn RequestStop
*   @brief Signal stop and cancel active work without waiting for callbacks or joining workers
*/
void AampMPDDownloader::RequestStop()
{
	{
		std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
		std::lock_guard<std::mutex> refreshLock(mRefreshMtx);
		mStopRequested = true;
		mRefreshCondVar.notify_all();
	}
	mDownloader1.CancelDownload();
	mDownloader2.CancelDownload();
	{
		std::lock_guard<std::mutex> lock(mMPDBufferMutex);
		mMPDDnldDataCondVar.notify_all();
	}
	{
		std::lock_guard<std::mutex> lock(mMPDNotifierWaitMtx);
		mMPDNotifierCondVar.notify_all();
	}
}

/**
*   @fn downloadMPDThread1
*   @brief downloadMPDThread1 thread function to download the Manifest 1
*/
void AampMPDDownloader::downloadMPDThread1()
{
	UsingPlayerId playerId(mMPDDnldCfg->mPlayerId);
	bool refreshNeeded = false;
	std::string tuneUrl = mMPDDnldCfg->mTuneUrl;
	bool firstDownload	=	true;
	bool downloadFailed = false; // set when a refresh attempt fails; cleared on recovery to log the transition
	ManifestDownloadResponsePtr cachedBackupData = nullptr;
	do
	{
		std::unordered_map<std::string, std::vector<std::string>> Headers = mMPDDnldCfg->mDnldConfig->sCustomHeaders;
		bool doPush = true;
		long long tStartTime = NOW_STEADY_TS_MS;
		{
			std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
			if(mStopRequested || mReleaseCalled)
				break;
			if(mMPDDnldCfg->mCMCDCollector)
			{
				std::unordered_map<std::string, std::vector<std::string>> CMCDHeaders = getCMCDHeader();
				Headers.insert(CMCDHeaders.begin(), CMCDHeaders.end());
			}
			mMPDDnldCfg->mDnldConfig->sCustomHeaders = std::move(Headers);
			mMPDDnldCfg->mDnldConfig->iDownload502RetryCount = MANIFEST_DOWNLOAD_502_RETRY_COUNT;
			mDownloader1.Initialize(mMPDDnldCfg->mDnldConfig);
			refreshNeeded = false;
			//mDownloader1.Clear();
			AAMPLOG_INFO("aamp url:%d,%d,%d,%f,%s", eMEDIATYPE_TELEMETRY_MANIFEST, eMEDIATYPE_MANIFEST,eCURLINSTANCE_VIDEO,0.000000, tuneUrl.c_str());
			mMPDData = MakeSharedManifestDownloadResponsePtr();
			mMPDData->mTrimPeriodTailSegments = mMPDDnldCfg->mTrimPeriodTailSegments;
			mMPDData->mTailDropTracker = mTailDropTracker;
		}
		//If Manifest data already provided use it ,not required to download the Manifest
		if (!mMPDDnldCfg->mPreProcessedManifest.empty())
		{
			AAMPLOG_WARN("PreProcessed manifest provided");
			mMPDData->mMPDDownloadResponse->replaceDownloadData(mMPDDnldCfg->mPreProcessedManifest);
			mMPDData->mMPDDownloadResponse->iHttpRetValue = 200;
			mMPDData->mMPDDownloadResponse->sEffectiveUrl.assign(tuneUrl);
			mMPDDnldCfg->mPreProcessedManifest.clear();
		}
		else
		{
			if( NULL != mMpdPreProcessFuncptr)
			{
				auto [updatedManifest, httpCode] = mMpdPreProcessFuncptr();
				if(!updatedManifest.empty())
				{
					mMPDData->mMPDDownloadResponse->replaceDownloadData(updatedManifest);
					mMPDData->mMPDDownloadResponse->iHttpRetValue = 200;
				}
				else
				{
					mMPDData->mMPDDownloadResponse->iHttpRetValue = httpCode;
				}
			}
			else
			{
				{
					// Skip if stop was already requested. RequestStop() may still race
					// after this lock is released; CancelDownload() sets curl's cancel
					// flag, which prevents the transfer from starting or aborts it once
					// libcurl observes the cancellation.
					std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
					if(mStopRequested || mReleaseCalled)
					{
						AAMPLOG_INFO("Skipping manifest download since stop was requested");
						break;
					}
				}
				mDownloader1.Download(tuneUrl, mMPDData->mMPDDownloadResponse);
			}
		}

		// Skip processing if stop was requested before handling this response.
		if(mStopRequested || mReleaseCalled)
		{
			AAMPLOG_INFO("Discarding manifest result since stop was requested");
			break;
		}
		long long tEndTime = NOW_STEADY_TS_MS;

		if( IS_HTTP_SUCCESS(mMPDData->mMPDDownloadResponse->iHttpRetValue) )
		{
			if(!mMPDData->mMPDDownloadResponse->getString().empty())
			{
				mMPDData->mLastPlaylistDownloadTimeMs	=	aamp_GetCurrentTimeMS();
				mMPDData->parseMPD();
				if(firstDownload)
				{
					// Check for LLD Manifest for first manifest download only . This is needed to determine the refresh parameters
					mIsLowLatency = isMPDLowLatency(mMPDData, mLLDashData);
				}

				if(mMPDData->mMPDStatus == AAMPStatusType::eAAMPSTATUS_OK)
				{
					doPush = readMPDData(mMPDData);
				}
				AAMPLOG_INFO("Successfully parsed Manifest ...IsLive[%d]",mMPDData->mIsLiveManifest);

				// Update the effective url , so that next refresh uses the effective url
				tuneUrl = mMPDData->mMPDDownloadResponse->sEffectiveUrl;

				if(downloadFailed)
				{
					AAMPLOG_WARN("Manifest refresh recovered after previous download failure.");
					downloadFailed = false;
				}

				// first time download complete . Do what need to be done . ....
				if(firstDownload && mMPDData->mIsLiveManifest)
				{
					// For very first tune , if mpd need to be truncated ( Cloud TSB Support )
					if(mMPDDnldCfg->mCullManifestAtTuneStart)
					{
						// Cull mMPDData to mStartPosnToTSB
						//truncateMPDStartPosition();
					}

					if(!mMPDDnldCfg->mStichUrl.empty())
					{
						mCachedMPDData	=	mMPDData;
						tuneUrl	=	mMPDDnldCfg->mStichUrl;
						AAMPLOG_INFO("Update the Cached MPD Data. New URL:%s ", tuneUrl.c_str());
					}
					firstDownload	=	 false;
				}
				else
				{
					// Stich API to merge two manifest
					if(cachedBackupData != nullptr)
					{
						mCachedMPDData = cachedBackupData;
						stichToCachedManifest(mMPDData);
					}
				}
			}
			else
			{
				AAMPLOG_INFO("Ignoring MPD processing for empty manifest, Response Code : %d..!", mMPDData->mMPDDownloadResponse->iHttpRetValue);
			}
		} // IS_HTTP_SUCCESS
		else
		{
			// Failure in request
			std::string mEffectiveUrl = mMPDData->mMPDDownloadResponse->sEffectiveUrl;	//Effective URL could be different than tuneURL after redirection

			if(mEffectiveUrl.empty())
			{
				mEffectiveUrl = mMPDDnldCfg->mTuneUrl;
			}

			AAMPLOG_ERR("curl request %s %s Error Code [%u]",mEffectiveUrl.c_str(), (mMPDData->mMPDDownloadResponse->iHttpRetValue < 100) ? "Curl" : "HTTP", mMPDData->mMPDDownloadResponse->iHttpRetValue);

			mMPDData->mMPDStatus	=	AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR;

			if( mMPDData->mMPDDownloadResponse->iHttpRetValue == CURLE_OPERATION_TIMEDOUT )
			{
				mMPDData->mMPDDownloadResponse->iHttpRetValue = GetCurlTimeoutFailureReason(mDownloader1.GetCurlHandle());
				AampLogManager::LogNetworkError (mEffectiveUrl.c_str(), AAMPNetworkErrorTimeout, mMPDData->mMPDDownloadResponse->iHttpRetValue, eMEDIATYPE_MANIFEST);
			}
			else
			{
				AampLogManager::LogNetworkError (mEffectiveUrl.c_str(), AAMPNetworkErrorHttp, mMPDData->mMPDDownloadResponse->iHttpRetValue, eMEDIATYPE_MANIFEST);
			}
			//Use DownloadResponse Show call instead of printheaderresponse fn -since it is not scope
			mMPDData->mMPDDownloadResponse->show();
		}
		showDownloadMetrics(mMPDData->mMPDDownloadResponse, (int)(tEndTime - tStartTime));

		if(mMPDData->mMPDStatus == AAMPStatusType::eAAMPSTATUS_OK && mMPDData->mMPDInstance)
		{
			auto manifest = mCachedMPDData ? mCachedMPDData : mMPDData;
			auto parseHelper = manifest->GetMPDParseHelper();
			if(mMPDData->mIsLiveManifest)
			{
				// Save the start values from the dynamic manifest
				keepManifestTimeline(parseHelper, true,	mMPDData->mLastPlaylistDownloadTimeMs);
			}
			else if(!firstDownload)
			{
				// Recover the timeline for static manifest
				doPush = keepManifestTimeline(parseHelper, false, 0) || doPush;
			}
		}

		{
			// Serialize refresh-status and queue publication with RequestStop().
			std::lock_guard<std::recursive_mutex> lock(mMPDDnldMutex);
			if(mStopRequested || mReleaseCalled)
			{
				AAMPLOG_INFO("Skipping manifest publication since stop was requested");
				break;
			}

			if (!firstDownload)
			{
				int errorCode = 0;
				if (mMPDData->mMPDStatus == AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR)
				{
					errorCode = mMPDData->mMPDDownloadResponse->iHttpRetValue;
				}
				// Update the outage timer first so a reader never sees an OK status with a stale timer
				if (mMPDData->mMPDStatus == AAMPStatusType::eAAMPSTATUS_OK)
				{
					mManifestRefreshFailureStartMs.store(-1);
				}
				else if (mMPDData->mMPDDownloadResponse->iHttpRetValue == 404)
				{
					// HTTP 404 is not retried; the download loop exits after this attempt.
					// Force failingForMs >= MANIFEST_REFRESH_FAILURE_GRACE_MS so
					// HandleManifestRefreshFailureOnBuffering() sends the fatal error immediately
					// rather than waiting for a grace period that can never complete.
					mManifestRefreshFailureStartMs.store(tStartTime - MANIFEST_REFRESH_FAILURE_GRACE_MS);
				}
				else
				{
					// Outage starts when the first failed attempt began, so slow failures count their full duration
					long long expected = -1;
					mManifestRefreshFailureStartMs.compare_exchange_strong(expected, tStartTime);
				}
				mManifestRefreshErrorType.store(mMPDData->mMPDStatus);
				mManifestRefreshErrorCode.store(errorCode);
			}
			
			// Check on every completed refresh, including responses with unchanged publishTime.
			checkManifestUpdateStall();

			if(doPush)
			{
				// Push the output to Queue for Consumer to take
				pushDownloadDataToQueue();
			}
		}
		// harvest downloaded manifest
		harvestManifest();

		if(mCachedMPDData != nullptr)
		{
			// Create a backup before refresh; if refresh fails, this will be used for stitching.
			// Clear the tracker to avoid re-reporting drops that were already logged.
			cachedBackupData = mCachedMPDData->clone();
			AAMPLOG_TRACE("Created copy of cached:%p backup:%p", mCachedMPDData.get(), cachedBackupData.get());
			AAMPLOG_TRACE("Created copy of cachedMPD:%p backupMPD:%p", mCachedMPDData->mDashMpdDoc.get(), cachedBackupData->mDashMpdDoc.get());
			AAMPLOG_TRACE("Created copy of cachedDwnResp:%p backupDwnldResp:%p", mCachedMPDData->mMPDDownloadResponse.get(), cachedBackupData->mMPDDownloadResponse.get());
			AAMPLOG_TRACE("Created copy of cachedMPDInst:%p backupMPDInst:%p", mCachedMPDData->mMPDInstance.get(), cachedBackupData->mMPDInstance.get());
		}

		// Wait for duration before refresh if the manifest is proper, live and release not called
		if(mMPDData->mIsLiveManifest && !mStopRequested && !mReleaseCalled &&
		   mMPDData->mMPDStatus == AAMPStatusType::eAAMPSTATUS_OK)
		{
			// Subtract the time already spent downloading, parsing, and
			// post-processing from the target refresh interval so the total
			// cycle time matches the manifest's minimumUpdatePeriod.
			long long elapsed = NOW_STEADY_TS_MS - tStartTime;
			uint32_t waitMs = (elapsed < (long long)mRefreshInterval)
							  ? (uint32_t)((long long)mRefreshInterval - elapsed)
							  : 0;
			AAMPLOG_DEBUG("Manifest refresh: interval=%u elapsed=%lldms waitMs=%u",
						 mRefreshInterval, elapsed, waitMs);
			refreshNeeded = waitForRefreshInterval(waitMs);
		}

		// Fast retry strategy for manifest download failures and parse/content errors during live refresh.
		// After initial tune completes (firstDownload=false), any download error triggers
		// a 500ms fast-retry to recover quickly from transient network issues without
		// permanently affecting the normal refresh interval. This minimizes buffer impact
		// on low-latency streams while maintaining resilience during established playback.
		// Skipping HTTP 404 as its not likely to recover on retry
		if (!firstDownload &&
			mMPDData->mMPDStatus != AAMPStatusType::eAAMPSTATUS_OK &&
			mMPDData->mMPDDownloadResponse->iHttpRetValue != 404 &&
			!mStopRequested && !mReleaseCalled)
		{
			const uint32_t fastRetryMs = MIN_DELAY_BETWEEN_PLAYLIST_UPDATE_MS;
			bool isTimeoutOrConnectionFailure = IsCurlTimeoutFailure(mMPDData->mMPDDownloadResponse->iHttpRetValue)
												|| (CURLE_COULDNT_CONNECT == mMPDData->mMPDDownloadResponse->iHttpRetValue);
			AAMPLOG_WARN("Manifest %s [%d], fast retry after %ums.",
							 isTimeoutOrConnectionFailure ? "timeout/connection failure" : "download error",
							 mMPDData->mMPDDownloadResponse->iHttpRetValue, fastRetryMs);

			downloadFailed = true;
			refreshNeeded = waitForRefreshInterval(fastRetryMs);
			// Note: mRefreshInterval unchanged; normal refresh cadence resumes after recovery
		}

	} while(refreshNeeded && !mStopRequested && !mReleaseCalled);
	AAMPLOG_INFO("Out of Manifest Download loop ...");
}

/**
 * @brief Harvest the manifest.
 *
 * This function is responsible for harvesting the manifest file to the specified harvest path
 *
 * return void
 */
void AampMPDDownloader::harvestManifest()
{
	if( IS_HTTP_SUCCESS(mMPDData->mMPDDownloadResponse->iHttpRetValue) )
	{
			AampMediaType mediaType	=	eMEDIATYPE_MANIFEST	;
			if((mMPDDnldCfg->mHarvestCountLimit > 0) && (mMPDDnldCfg->mHarvestConfig & getHarvestConfigForMedia(mediaType)))
			{
				/* Avoid chance of overwriting , in case of manifest and playlist, name will be always same */
				mManifestRefreshCount++;
				AAMPLOG_WARN("aamp harvestCountLimit: %d mManifestRefreshCount %d", mMPDDnldCfg->mHarvestCountLimit,mManifestRefreshCount);
				std::string harvestPath = mMPDDnldCfg->mHarvestPathConfigured;
				if(harvestPath.empty() )
				{
					getDefaultHarvestPath(harvestPath);
					AAMPLOG_WARN("Harvest path has not configured, taking default path %s", harvestPath.c_str());
				}
				std::string dataStr =  mMPDData->mMPDDownloadResponse->getString();
				if(!dataStr.empty() )
				{
					if(aamp_WriteFile(mMPDData->mMPDDownloadResponse->sEffectiveUrl, dataStr.c_str(),(int) dataStr.length(), mediaType, mManifestRefreshCount,harvestPath.c_str()))
					{
						mMPDDnldCfg->mHarvestCountLimit--;
					}
				}  //CID:168113 - forward null
			}
	}
}


void AampMPDDownloader::stichToCachedManifest(ManifestDownloadResponsePtr mpdToAppend)
{
	// check if any big manifest already downloaded ,
	// If downloaded only , stich the current one to that , if not ignore
	AAMPLOG_INFO("Stitching [%s] to [%s]",mMPDDnldCfg->mTuneUrl.c_str(), mMPDDnldCfg->mStichUrl.c_str());
	if(mCachedMPDData != nullptr)
	{
		// call API to Merge
		if(mCachedMPDData->mDashMpdDoc == nullptr)
		{
			mCachedMPDData->parseMpdDocument();
		}
		if(mpdToAppend->mDashMpdDoc == nullptr)
		{
			mpdToAppend->parseMpdDocument();
		}

		if(mCachedMPDData->mDashMpdDoc && mpdToAppend->mDashMpdDoc)
		{
			mCachedMPDData->mDashMpdDoc->mergeDocuments(mpdToAppend->mDashMpdDoc);
			std::string manifestData = mCachedMPDData->mDashMpdDoc->toString();
			mCachedMPDData->mMPDDownloadResponse->mDownloadData.clear();
			mCachedMPDData->mMPDDownloadResponse->mDownloadData = std::vector<uint8_t>(manifestData.begin(), manifestData.end());
			mCachedMPDData->parseMPD();
		}
	}
}

/**
* @fn showDownloadMetrics - fn to log downloadresponse
* @params DownloadResponse pointer ,totalPerformanceTime
* @return void
*/
void AampMPDDownloader::showDownloadMetrics(DownloadResponsePtr dnldPtr, int totalPerformanceTime)
{
	int http_code			=	dnldPtr->iHttpRetValue;
	double total			=	dnldPtr->downloadCompleteMetrics.total;
	double totalPerformRequest	= (double)(totalPerformanceTime)/1000;	// in sec
	AAMP_LogLevel reqEndLogLevel	=	eLOGLEVEL_INFO;

	std::string appName, timeoutClass;
	if (!mAppName.empty())
	{
		// append app name with class data
		appName = mAppName + ",";
	}

	switch( http_code )
	{
		case CURLE_OPERATION_TIMEDOUT:
		case CURLE_PARTIAL_FILE:
		case CURLE_COULDNT_CONNECT:
		case eCURL_TIMEOUT_DNS:
		case eCURL_TIMEOUT_CONNECT:
			// introduce  extra marker for connection status curl 7/18/28,
			// example 18(0) if connection failure with PARTIAL_FILE code
			timeoutClass = "(" + std::to_string(dnldPtr->downloadCompleteMetrics.reqSize > 0) + ")";
			break;
		default:
			break;
	}
	if( http_code < 200 || http_code >= 400 || totalPerformRequest > 2.0 /*seconds*/)
	{
		reqEndLogLevel = eLOGLEVEL_WARN;
	}
	AAMPLOG( reqEndLogLevel, "HttpRequestEnd: %s%d,%d,%d%s,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%g,%ld,%" BITSPERSECOND_FORMAT ",%d,%.500s",
			appName.c_str(),
			eMEDIATYPE_TELEMETRY_MANIFEST,
			eMEDIATYPE_MANIFEST,
			http_code,
			timeoutClass.c_str(),
			totalPerformRequest,
			total,
			dnldPtr->downloadCompleteMetrics.connect,
			dnldPtr->downloadCompleteMetrics.startTransfer,
			dnldPtr->downloadCompleteMetrics.resolve,
			dnldPtr->downloadCompleteMetrics.appConnect,
			dnldPtr->downloadCompleteMetrics.preTransfer,
			dnldPtr->downloadCompleteMetrics.redirect,
			dnldPtr->downloadCompleteMetrics.dlSize,
			dnldPtr->downloadCompleteMetrics.reqSize,
			dnldPtr->downloadCompleteMetrics.downloadbps,
			0,
			dnldPtr->sEffectiveUrl.c_str());
}

/**
*   @fn pushDownloadDataToQueue
*   @brief pushDownloadDataToQueue push the downloaded data to queue
*/
void AampMPDDownloader::pushDownloadDataToQueue()
{
	std::lock_guard<std::mutex> lock(mMPDBufferMutex);
	if (mMPDBufferQ.size() >= mMPDBufferSize)
	{
		// Replace the old instance in the queue with the new one
		mMPDBufferQ.pop();
	}
	// Add the new item to the end of the queue - 1st iteration
	// If Cached MPD ( Stitched MPD is present, then push that to Q) , else push single downloaded MPD
	if(mCachedMPDData != nullptr)
		mMPDBufferQ.push(mCachedMPDData);
	else
		mMPDBufferQ.push(mMPDData);

	// inform the consumers if anyone is waiting for the data
	mMPDDnldDataCondVar.notify_all(); //signal to getmanifest
	if(mManifestUpdateCbRegistered.load())
	{
		mMPDNotifyPending.store(true);
		std::lock_guard<std::mutex> waitLock(mMPDNotifierWaitMtx);
		mMPDNotifierCondVar.notify_all(); //signal Notifier Thread
	}
	AAMPLOG_INFO("Pushed new Manifest Data to Q...");
}

/**
*   @fn GetManifest
*   @brief GetManifest Application to read the Manifest stored in MPD Downloader
*/
ManifestDownloadResponsePtr AampMPDDownloader::GetManifest(bool bWait, int iWaitDurationMs,int errorSimulation)
{
	ManifestDownloadResponsePtr respPtr = MakeSharedManifestDownloadResponsePtr();
	respPtr->mMPDStatus = AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR;
	auto getAvailableManifest = [this]()
	{
		std::lock_guard<std::mutex> lock(mMPDBufferMutex);
		if(!mMPDBufferQ.empty())
		{
			return mMPDBufferQ.front();
		}
		return ManifestDownloadResponsePtr();
	};
	// Check if anything available in the Q to return
	// If last downloaded manifest present , return it to the application
	// if Q is empty (during tune) , if application asked for wait ( sync ) if so wait for download to complete and return
	// If Q is empty (during tune) and if application asked not to wait , then return failure .
	if(!mReleaseCalled)
	{
		if(errorSimulation != -1)
		{
			AAMPLOG_INFO("GetManifest Simulating Http Error:%d",errorSimulation);
			respPtr->mMPDDownloadResponse->iHttpRetValue	=	errorSimulation;
			return respPtr;
		}

		if(auto availableManifest = getAvailableManifest())
		{
			return availableManifest;
		}

		if(mStopRequested)
		{
			respPtr->mMPDDownloadResponse->iHttpRetValue = CURLE_ABORTED_BY_CALLBACK;
			return respPtr;
		}

		// If no manifest is available for the first tune, optionally wait for the worker.
		if(bWait)
		{
			std::unique_lock<std::mutex> lck(mMPDBufferMutex);
			bool dataReady = mMPDDnldDataCondVar.wait_for(lck, std::chrono::milliseconds(iWaitDurationMs), [this]()
			{
				if(mReleaseCalled || mStopRequested)
				{
					return true;
				}
				//Lock already held before calling the wait_for function.
				return !mMPDBufferQ.empty();
			});
			lck.unlock();

			if(mReleaseCalled)
			{
				respPtr->mMPDDownloadResponse->iHttpRetValue = CURLE_ABORTED_BY_CALLBACK;
				AAMPLOG_INFO("GetManifest timer exited after Release call ...");
				return respPtr;
			}
			if(auto availableManifest = getAvailableManifest())
			{
				return availableManifest;
			}
			if(mStopRequested)
			{
				respPtr->mMPDDownloadResponse->iHttpRetValue = CURLE_ABORTED_BY_CALLBACK;
				AAMPLOG_INFO("GetManifest timer exited after stop request ...");
				return respPtr;
			}
			if(!dataReady)
			{
				// Timed out
				respPtr->mMPDDownloadResponse->iHttpRetValue = CURLE_OPERATION_TIMEDOUT;

				CURL *curlHandle = mDownloader1.GetCurlHandle();

				// Optionally, log or use the handle
				if (curlHandle)
				{
					/*  As the curl being properly initialized and the nameLookupTime and connectTime are populated properly
						so we can safely assume that the timeout was due to a timeout error, we can able to get the reason through 
						curl_easy_getinfo() and can able to obtain the reason behind the timeout error,
					*/
					respPtr->mMPDDownloadResponse->iHttpRetValue = GetCurlTimeoutFailureReason(curlHandle);
				}
				else
				{
					AAMPLOG_WARN("GetManifest: CURL handle is null");
				}
				AAMPLOG_INFO("GetManifest timer exited after timeout ...%d",iWaitDurationMs);
				return respPtr;
			}
			respPtr->mMPDDownloadResponse->iHttpRetValue = CURLE_ABORTED_BY_CALLBACK;
			AAMPLOG_INFO("GetManifest timer exited without manifest data ...");
		}
		else
		{
			// No wait
			respPtr->mMPDDownloadResponse->iHttpRetValue = CURLE_OPERATION_TIMEDOUT;
			AAMPLOG_INFO("GetManifest exited with no wait call ...");
			return respPtr;
		}
	}

	return respPtr;
}


/**
 * @fn waitForRefreshInterval
 * @brief Wait function for the duration of refresh interval before next download.
 * The caller passes the already elapsed-adjusted wait duration so that
 * the full download + wait cycle equals the target update period.
 */
bool AampMPDDownloader::waitForRefreshInterval(uint32_t waitMs)
{
	if (waitMs == 0)
	{
		// Elapsed time already consumed the entire interval; refresh immediately.
		return true;
	}

	std::unique_lock<std::mutex> lck(mRefreshMtx);
	bool stopRequested = mRefreshCondVar.wait_for(lck, std::chrono::milliseconds(waitMs), [this]()
	{
		return mStopRequested || mReleaseCalled;
	});
	if (stopRequested)
		AAMPLOG_INFO("Manifest Refresh interval wait interrupted ...");
	return !stopRequested;
}


/**
*   @fn readMPDData
*   @brief readMPDData function to read the mpd and pull the parameters like isLive/Refresh Interval
*/
bool AampMPDDownloader::readMPDData(ManifestDownloadResponsePtr dnldManifest)
{
	bool retVal = true;
	dnldManifest->mIsLiveManifest   =       !(dnldManifest->mMPDInstance->GetType() == "static");
	uint64_t publishTimeMSec = 0;
	std::string publishTimeStr;
	auto attributesMap = dnldManifest->mMPDInstance->GetRawAttributes();
	if(attributesMap.find("publishTime") != attributesMap.end())
	{
		publishTimeStr = attributesMap["publishTime"];
	}
	if(!publishTimeStr.empty())
	{
		publishTimeMSec = static_cast<uint64_t>(ISO8601DateTimeToUTCSeconds(publishTimeStr.c_str()) * 1000.0);
	}
	AAMPLOG_TRACE("Publish Time of Updated manifest %" PRIu64 ", Previous manifest update time %" PRIu64, publishTimeMSec, mPublishTime);

	if (!dnldManifest->mIsLiveManifest || publishTimeMSec == 0)
	{
		// Static manifests and live manifests without publishTime cannot be tracked for stalls.
		resetManifestStallTracking();
	}
	else if (publishTimeMSec > mStallPublishTimeMs)
	{
		// Only a strictly newer publishTime (never 0, which is also the untracked value) ends the previous
		// stale period; a different but older one, e.g. a stale cached copy, does not. The time since the
		// last refresh is not evidence of a stall, as the refresh interval can exceed the threshold; only a
		// refresh that does not bring a newer publishTime is checked (after each refresh in downloadMPDThread1).
		mStallSegmentDurationSec = getManifestSegmentDurationSec(dnldManifest);
		mStallPublishTimeMs = publishTimeMSec;
		mStallPublishSeenAtMs = NOW_STEADY_TS_MS;
		mManifestStallReported = false;
	}

	/* If there is no update in the manifest and publish time is not zero, Set the refresh interval to a minimal value (500ms). This is done for a maximum of two times to avoid frequent manifest refresh.*/
	if (publishTimeMSec == mPublishTime && publishTimeMSec != 0)
	{
		if (mMinimalRefreshRetryCount < 2)
		{
			mRefreshInterval = (uint32_t)(MIN_DELAY_BETWEEN_MPD_UPDATE_MS);
			AAMPLOG_INFO("No update detected in manifest. Setting refresh interval to minimal refresh interval %u", mRefreshInterval);
			mMinimalRefreshRetryCount++;
			/* To avoid race condition when GetNetworkTime is executed ,meanwhile manifest refresh is done for next attempt */
			retVal = false;
		}
		else
		{
			mRefreshInterval = getMeNextManifestDownloadWaitTime(std::move(dnldManifest));
		}
	}
	else
	{
		mPublishTime = publishTimeMSec;
		mRefreshInterval = getMeNextManifestDownloadWaitTime(std::move(dnldManifest));
		mMinimalRefreshRetryCount = 0;  // Reset the retry count on detecting a new publish time
	}
	return retVal;
}

/**
* @fn getManifestSegmentDurationSec
* @brief Stall duration for the current live manifest: a valid minimumUpdatePeriod first, otherwise
*        the latest valid
*        SegmentTimeline entry (or fixed duration) of the last Period's first usable SegmentTemplate,
*        merging Representation and AdaptationSet levels, or SegmentList duration/timescale from
*        Representation, AdaptationSet, or Period. Falls back to earlier Periods and then
*        MPD@maxSegmentDuration. The oldest timeline entry is not used: a retained boundary segment can
*        be shorter than the cadence, and older Periods can differ. Read each manifest because duration
*        can change during the stream (mLLDashData is only a snapshot of the first manifest). 0 if unknown.
*/
double AampMPDDownloader::getManifestSegmentDurationSec(const ManifestDownloadResponsePtr& dnldManifest) const
{
	dash::mpd::IMPD *mpd = dnldManifest->mMPDInstance.get();
	if (mpd == nullptr)
	{
		AAMPLOG_DEBUG("Cannot determine manifest segment duration: parsed MPD is null");
		return 0.0;
	}
	const std::string minimumUpdatePeriod = mpd->GetMinimumUpdatePeriod();
	if (!minimumUpdatePeriod.empty())
	{
		const uint32_t durationMs = ParseISO8601Duration(minimumUpdatePeriod.c_str());
		if (durationMs > 0)
		{
			const double durationSec = durationMs / 1000.0;
			AAMPLOG_INFO("Manifest stall duration %.3fs from minimumUpdatePeriod", durationSec);
			return durationSec;
		}
	}

	const auto getSegmentListDurationSec = [](const ISegmentList *segmentList)
	{
		if (segmentList == nullptr)
		{
			return 0.0;
		}
		const uint32_t duration = segmentList->GetDuration();
		const uint32_t timeScale = segmentList->GetTimescale();
		if (duration == 0 || timeScale == 0)
		{
			return 0.0;
		}
		return ComputeFragmentDuration(duration, timeScale);
	};

	const auto &periods = mpd->GetPeriods();
	for (auto periodIt = periods.rbegin(); periodIt != periods.rend(); ++periodIt)
	{
		IPeriod *period = *periodIt;
		if (period == nullptr)
		{
			continue;
		}
		for (IAdaptationSet *adaptationSet : period->GetAdaptationSets())
		{
			if (adaptationSet == nullptr)
			{
				continue;
			}
			// SegmentTemplate timing can be split between the Representation and the AdaptationSet
			const auto &representations = adaptationSet->GetRepresentation();
			const ISegmentTemplate *representationTemplate = nullptr;
			IRepresentation *representation = nullptr;
			if (!representations.empty())
			{
				representation = representations.front();
				if (representation != nullptr)
				{
					representationTemplate = representation->GetSegmentTemplate();
				}
			}
			SegmentTemplates segmentTemplates(representationTemplate, adaptationSet->GetSegmentTemplate());
			if (!segmentTemplates.HasSegmentTemplate())
			{
				// SegmentList timing can be declared at any of these MPD levels.
				double durationSec = getSegmentListDurationSec(
					representation != nullptr ? representation->GetSegmentList() : nullptr);
				if (durationSec == 0.0)
				{
					durationSec = getSegmentListDurationSec(adaptationSet->GetSegmentList());
				}
				if (durationSec == 0.0)
				{
					durationSec = getSegmentListDurationSec(period->GetSegmentList());
				}
				if (durationSec > 0.0)
				{
					AAMPLOG_INFO("Manifest segment duration %.3fs from SegmentList", durationSec);
					return durationSec;
				}
				continue;
			}
			uint32_t duration = segmentTemplates.GetDuration();
			const ISegmentTimeline *segmentTimeline = segmentTemplates.GetSegmentTimeline();
			if (segmentTimeline != nullptr && !segmentTimeline->GetTimelines().empty())
			{
				// The latest entry with a duration is the live-edge cadence; without one, keep the template's duration
				const auto &timelines = segmentTimeline->GetTimelines();
				for (auto timelineIt = timelines.rbegin(); timelineIt != timelines.rend(); ++timelineIt)
				{
					if (*timelineIt != nullptr && (*timelineIt)->GetDuration() > 0)
					{
						duration = (*timelineIt)->GetDuration();
						break;
					}
				}
			}
			const uint32_t timeScale = segmentTemplates.GetTimescale();
			if (duration > 0 && timeScale > 0)
			{
				AAMPLOG_INFO("Manifest segment duration %.3fs from SegmentTemplate", ComputeFragmentDuration(duration, timeScale));
				return ComputeFragmentDuration(duration, timeScale);
			}
		}
	}

	const std::string maxSegmentDuration = mpd->GetMaxSegmentDuration();
	if (!maxSegmentDuration.empty())
	{
		const double durationSec = ParseISO8601Duration(maxSegmentDuration.c_str()) / 1000.0;
		AAMPLOG_INFO("Manifest segment duration %.3fs from MPD@maxSegmentDuration", durationSec);
		AAMPLOG_DEBUG("MPD@maxSegmentDuration=%s", maxSegmentDuration.c_str());
		return durationSec;
	}
	AAMPLOG_INFO("Manifest segment duration ended..! No valid segment duration found in MPD");
	return 0.0;
}

/**
* @fn getManifestStallThresholdMs
* @brief Stall threshold of 3 x segment duration; 0 when stall detection does not apply
*/
uint64_t AampMPDDownloader::getManifestStallThresholdMs() const
{
	if (!std::isfinite(mStallSegmentDurationSec) || mStallSegmentDurationSec <= 0.0)
	{
		AAMPLOG_DEBUG("Manifest stall threshold unavailable: segment duration=%.3fs", mStallSegmentDurationSec);
		return 0;
	}
	const double thresholdMs = mStallSegmentDurationSec * 3000.0;
	if (!std::isfinite(thresholdMs) || thresholdMs >= static_cast<double>(std::numeric_limits<long long>::max()))
	{
		AAMPLOG_DEBUG("Manifest stall threshold out of range: segment duration=%.3fs", mStallSegmentDurationSec);
		return 0;
	}
	const uint64_t threshold = static_cast<uint64_t>(std::ceil(thresholdMs));
	AAMPLOG_DEBUG("Manifest stall threshold=%" PRIu64 "ms from segment duration=%.3fs", threshold, mStallSegmentDurationSec);
	return threshold;
}

/**
* @fn resetManifestStallTracking
* @brief Clear the stall baseline and the reported latch
*/
void AampMPDDownloader::resetManifestStallTracking()
{
	AAMPLOG_DEBUG("Resetting manifest stall tracking");
	mStallPublishTimeMs = 0;
	mStallPublishSeenAtMs = -1;
	mStallSegmentDurationSec = 0.0;
	mManifestStallReported = false;
}

/**
* @fn checkManifestUpdateStall
* @brief Report once per stale period when publishTime has not advanced for >= 3 segment durations
*/
void AampMPDDownloader::checkManifestUpdateStall()
{
	const uint64_t thresholdMs = getManifestStallThresholdMs();
	if (thresholdMs == 0 || mManifestStallReported || mStallPublishTimeMs == 0 || mStallPublishSeenAtMs < 0)
	{
		AAMPLOG_DEBUG("Skipping manifest stall check: threshold=%" PRIu64 "ms reported=%d publishTime=%" PRIu64 " baseline=%lld",
					  thresholdMs, mManifestStallReported, mStallPublishTimeMs, mStallPublishSeenAtMs);
		return;
	}

	const long long stalledForMs = NOW_STEADY_TS_MS - mStallPublishSeenAtMs;
	if (stalledForMs < static_cast<long long>(thresholdMs))
	{
		AAMPLOG_DEBUG("Manifest stall check not reached: elapsed=%lldms threshold=%" PRIu64 "ms",
					  stalledForMs, thresholdMs);
		return;
	}

	mManifestStallReported = true;
	const uint64_t segmentDurationMs = static_cast<uint64_t>(std::ceil(mStallSegmentDurationSec * 1000.0));
	AAMPLOG_WARN("Manifest not updated for %lldms (segment=%" PRIu64 "ms threshold=%" PRIu64 "ms publishTime=%" PRIu64 ")",
				 stalledForMs, segmentDurationMs, thresholdMs, mStallPublishTimeMs);

	ManifestEvent event;
	event.type = ManifestEventType::Stall;
	event.stalledForMs = stalledForMs;
	event.segmentDurationMs = segmentDurationMs;
	event.thresholdMs = thresholdMs;
	event.publishTimeMs = mStallPublishTimeMs;
	dispatchManifestEvent(event);
}

/**
* @fn dispatchManifestEvent
* @brief Hands an event to the registered callback; dropped if none is registered
*/
void AampMPDDownloader::dispatchManifestEvent(const ManifestEvent &event)
{
	// Copy under the lock and call outside it, so a callback may itself register or unregister
	ManifestEventCallbackFunc callback;
	{
		std::lock_guard<std::mutex> lock(mEventCallbackMutex);
		callback = mEventCallback;
	}

	if (callback)
	{
		AAMPLOG_DEBUG("Dispatching manifest event type=%d elapsed=%lldms segment=%" PRIu64 "ms threshold=%" PRIu64 "ms publishTime=%" PRIu64,
					  static_cast<int>(event.type), event.stalledForMs, event.segmentDurationMs, event.thresholdMs, event.publishTimeMs);
		callback(event);
	}
	else
	{
		AAMPLOG_DEBUG("Manifest event type=%d dropped: no callback registered", static_cast<int>(event.type));
	}
}

/**
* @fn RegisterEventCallback
* @brief Registers the callback notified of manifest events
*/
void AampMPDDownloader::RegisterEventCallback(ManifestEventCallbackFunc callback)
{
	std::lock_guard<std::mutex> lock(mEventCallbackMutex);
	AAMPLOG_DEBUG("RegisterEventCallback: replacing existing callback=%d with new callback=%d",
				  static_cast<bool>(mEventCallback), static_cast<bool>(callback));
	mEventCallback = std::move(callback);
}

/**
* @fn UnRegisterEventCallback
* @brief Removes the manifest event callback
*/
void AampMPDDownloader::UnRegisterEventCallback()
{
	std::lock_guard<std::mutex> lock(mEventCallbackMutex);
		AAMPLOG_DEBUG("UnRegisterEventCallback: replacing existing callback=%d with new callback=%d",
				  static_cast<bool>(mEventCallback), static_cast<bool>(nullptr));
	mEventCallback = nullptr;
}

/**
* @fn IsMPDLowLatency
* @brief Checks if the MPD has low latency mode enabled.
* @param LLDashData Reference to AampLLDashServiceData object
* @return True if low latency mode is enabled in the MPD, false otherwise.
*/
bool AampMPDDownloader::IsMPDLowLatency(AampLLDashServiceData &LLDashData)
{
	bool retVal = false;
	if(mMPDData != nullptr)
	{
		retVal 		= 	mLLDashData.lowLatencyMode;
		LLDashData	=	mLLDashData;
	}
	return retVal;
}


bool AampMPDDownloader::isMPDLowLatency(ManifestDownloadResponsePtr dnldManifest, AampLLDashServiceData &LLDashData)
{
	bool isSuccess=false;
	LLDashData.lowLatencyMode	=	 false;
	if(mMPDDnldCfg->mIsLLDConfigEnabled)
	{
		dash::mpd::IMPD *mpd			=	dnldManifest->mMPDInstance.get();
		if(mpd != NULL)
		{
			size_t numPeriods = mpd->GetPeriods().size();
			for (unsigned iPeriod = 0; iPeriod < numPeriods; iPeriod++)
			{
				IPeriod *period = mpd->GetPeriods().at(iPeriod);
				if(NULL != period )
				{
					const std::vector<IAdaptationSet *>& adaptationSets = period->GetAdaptationSets();
					if (adaptationSets.size() > 0)
					{
						const IAdaptationSet * pFirstAdaptation = adaptationSets.at(0);
						if ( NULL != pFirstAdaptation )
						{
							const ISegmentTemplate *pSegmentTemplate = pFirstAdaptation->GetSegmentTemplate();
							if(pSegmentTemplate == NULL)
							{
								const std::vector<IRepresentation *>& representations = pFirstAdaptation->GetRepresentation();
								if( representations.size()>0 )
								{
									const IRepresentation *representation = representations.at(0);
									pSegmentTemplate = representation->GetSegmentTemplate();
								}
							}
							if( NULL != pSegmentTemplate )
							{
								std::map<std::string, std::string> attributeMap = pSegmentTemplate->GetRawAttributes();
								if(attributeMap.find("availabilityTimeOffset") != attributeMap.end())
								{
									LLDashData.availabilityTimeOffset = pSegmentTemplate->GetAvailabilityTimeOffset();
									LLDashData.availabilityTimeComplete = pSegmentTemplate->GetAvailabilityTimeComplete();
									AAMPLOG_INFO("AvailabilityTimeOffset=%lf AvailabilityTimeComplete=%d",
										LLDashData.availabilityTimeOffset,LLDashData.availabilityTimeComplete);
									if (LLDashData.availabilityTimeOffset > 0.0)
									{
										LLDashData.lowLatencyMode	=	isSuccess	=	true;
									}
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

						}
					}
				}
			}

			if (!isSuccess)
			{
				AAMPLOG_INFO("Latency availabilityTimeOffset attribute not available");
			}
		}
	}
	return isSuccess;
}

uint32_t AampMPDDownloader::getMeNextManifestDownloadWaitTime(ManifestDownloadResponsePtr dnldManifest)
{
	uint32_t minUpdateDuration		=       DEFAULT_INTERVAL_BETWEEN_MPD_UPDATES_MS;
	uint32_t minDelayBetweenPlaylistUpdates = DEFAULT_INTERVAL_BETWEEN_MPD_UPDATES_MS;
	if(dnldManifest->mIsLiveManifest)
	{
		bool eventStreamFound	=	 false;
		dnldManifest->mRefreshRequired		=		true;
		std::string tempStr = dnldManifest->mMPDInstance->GetMinimumUpdatePeriod();
		if(!tempStr.empty())
		{
			minUpdateDuration = ParseISO8601Duration( tempStr.c_str() );
		}
		auto periods = dnldManifest->mMPDInstance->GetPeriods();
		for (int iter = 0; iter < periods.size(); iter++)
		{
			auto period = periods.at(iter);
			const auto& eventStream = period->GetEventStreams();
			if(!(eventStream.empty()))
			{
				eventStreamFound = true;
				break;
			}
		}
		AAMPLOG_INFO("Min Update Period from Manifest %u Latency Value %d lowLatencyMode %d",minUpdateDuration,mLatencyValue,mIsLowLatency);

		// playTarget value will vary if TSB is full and trickplay is attempted. Cant use for buffer calculation
		// So using the endposition in playlist - Current playing position to get the buffer availability
		int bufferAvailable = mLatencyValue;

		// when target duration is high value(>Max delay)  but buffer is available just above the max update interval,then go with max delay between playlist refresh.
		if(bufferAvailable != -1 && !mIsLowLatency)
		{
			if(bufferAvailable < (2* MAX_DELAY_BETWEEN_MPD_UPDATE_MS))
			{
				if ((minUpdateDuration > 0) && (bufferAvailable  > minUpdateDuration))
				{
					//1.If buffer Available is > 2*minUpdateDuration , may be 1.0 times also can be set ???
					//2.If buffer is between 2*target & mMinUpdateDurationMs
					float mFactor=0.0f;
					if (mIsLowLatency)
					{
						mFactor = (bufferAvailable  > (minUpdateDuration * 2)) ? 1.0 : 0.5;
					}
					else
					{
						mFactor = (bufferAvailable  > (minUpdateDuration * 2)) ? 1.5 : 0.5;
					}
					minDelayBetweenPlaylistUpdates = (int)(mFactor * minUpdateDuration);
				}
				// if buffer < targetDuration && buffer < MaxDelayInterval
				else
				{
					// if bufferAvailable is less than targetDuration ,its in RED alert . Close to freeze
					// need to refresh soon ..
					minDelayBetweenPlaylistUpdates = (bufferAvailable) ? (int)(bufferAvailable / 3) : MIN_DELAY_BETWEEN_MPD_UPDATE_MS; //500ms
					// limit the logs when buffer is low
					if(bufferAvailable < DEFAULT_INTERVAL_BETWEEN_MPD_UPDATES_MS)
					{
						static int bufferlowCnt;
						if((bufferlowCnt++ & 5) == 0)
						{
							AAMPLOG_WARN("Buffer is running low(%d).Refreshing playlist(%u)",bufferAvailable,minDelayBetweenPlaylistUpdates);
						}
					}
				}
			}
			else if(bufferAvailable > (2* MAX_DELAY_BETWEEN_PLAYLIST_UPDATE_MS))
			{
				minDelayBetweenPlaylistUpdates = MAX_DELAY_BETWEEN_MPD_UPDATE_MS;
			}
		}

		// If any CDAI entries present in playlist, then refresh with update duration specified in playlist
		// For lld ,honour min  update duration specified in manifest
		if ((eventStreamFound || mIsLowLatency) && minUpdateDuration >0 && minUpdateDuration < minDelayBetweenPlaylistUpdates)
		{
			minDelayBetweenPlaylistUpdates = (int)minUpdateDuration;
		}

		// restrict to Max delay interval
		if (minDelayBetweenPlaylistUpdates > MAX_DELAY_BETWEEN_MPD_UPDATE_MS)
		{
			minDelayBetweenPlaylistUpdates = MAX_DELAY_BETWEEN_MPD_UPDATE_MS;
		}

		if(minDelayBetweenPlaylistUpdates < MIN_DELAY_BETWEEN_MPD_UPDATE_MS)
		{
			if (mIsLowLatency)
			{
				long availTimeOffMs = (long)((mLLDashData.availabilityTimeOffset)*1000);
				long maxSegDuration = (long)((mLLDashData.fragmentDuration)*1000);
				if(minUpdateDuration > 0 && minUpdateDuration < maxSegDuration)
				{
					minDelayBetweenPlaylistUpdates = (uint32_t)minUpdateDuration;
				}
				else if(minUpdateDuration > 0 && minUpdateDuration > availTimeOffMs)
				{
					minDelayBetweenPlaylistUpdates = (uint32_t)(minUpdateDuration-availTimeOffMs);
				}
				else if (maxSegDuration > 0 && maxSegDuration > availTimeOffMs)
				{
					minDelayBetweenPlaylistUpdates = (uint32_t)(maxSegDuration-availTimeOffMs);
				}
				else
				{
					// minimum of 500 mSec needed to avoid too frequent download.
					minDelayBetweenPlaylistUpdates = (uint32_t)MIN_DELAY_BETWEEN_MPD_UPDATE_MS;
				}
				if(minDelayBetweenPlaylistUpdates < MIN_DELAY_BETWEEN_MPD_UPDATE_MS)
				{
						// minimum of 500 mSec needed to avoid too frequent download.
					minDelayBetweenPlaylistUpdates = (uint32_t)MIN_DELAY_BETWEEN_MPD_UPDATE_MS;
				}
			}
			else
			{
				// minimum of 500 mSec needed to avoid too frequent download.
				minDelayBetweenPlaylistUpdates = (uint32_t)MIN_DELAY_BETWEEN_MPD_UPDATE_MS;
			}
		}

		//When you have content to download in manifest ,no need to do frequent 500msec refresh
		if (mIsLowLatency && minDelayBetweenPlaylistUpdates <= (uint32_t)MIN_DELAY_BETWEEN_MPD_UPDATE_MS && mCurrentposDeltaToManifestEnd > (long)((mLLDashData.fragmentDuration)*1000)*2)
		{
			minDelayBetweenPlaylistUpdates = (uint32_t)minUpdateDuration;
		}
		// When the buffer hits zero, it is worth refreshing frequently in order to rebuild the buffer
		if (bufferAvailable <= 0.5 && mIsLowLatency)
		{
			// Set the minimum delay between playlist updates
			minDelayBetweenPlaylistUpdates = (uint32_t)(MIN_DELAY_BETWEEN_MPD_UPDATE_MS);
		}

		AAMPLOG_INFO("aamp playlist end refresh bufferMs(%d) delay(%u)", bufferAvailable,minDelayBetweenPlaylistUpdates);
	}
	return minDelayBetweenPlaylistUpdates;
}

/**
* @fn RegisterCallback
* @brief Registers a callback function for manifest update notifications.
* @param fnPtr Pointer to the callback function.
* @param cbArg Pointer to data passed to the callback function.
* return void
*/
void AampMPDDownloader::RegisterCallback(ManifestUpdateCallbackFunc fnPtr, void *cbArg)
{
	std::unique_lock<std::mutex> lck2(mMPDNotifierCbMtx);
	AAMPLOG_INFO("Register for Callback ");
	if(fnPtr != NULL && !mManifestUpdateCbRegistered.load() &&
		!mStopRequested && !mReleaseCalled)
	{
		lck2.unlock();
		if(mDownloadNotifierThread.joinable())
		{
			AAMPLOG_INFO("Joining MPD Download thread [%zx]", GetPrintableThreadID(mDownloadNotifierThread));
			mDownloadNotifierThread.join();
		}
		lck2.lock();

		if(!mManifestUpdateCbRegistered.load() &&
			!mStopRequested && !mReleaseCalled)
		{
			mManifestUpdateCb       =		fnPtr;
			mManifestUpdateCbArg	=		cbArg;
			mMPDNotifyPending.store(false);
			mManifestUpdateCbRegistered.store(true);
			// Start thread for sending manifest updates
			mDownloadNotifierThread = std::thread(&AampMPDDownloader::downloadNotifierThread, this);
			AAMPLOG_INFO("Thread created for MPD Download notification [%zx]", GetPrintableThreadID(mDownloadNotifierThread));
		}
	}
}

ManifestRefreshStatus AampMPDDownloader::GetManifestRefreshStatus() const
{
	const long long failureStartMs = mManifestRefreshFailureStartMs.load();
	const long long failingForMs = (failureStartMs >= 0) ? (NOW_STEADY_TS_MS - failureStartMs) : 0;
	return ManifestRefreshStatus(
		mManifestRefreshErrorType.load(),
		mManifestRefreshErrorCode.load(),
		failingForMs);
}

/**
* @fn UnRegisterCallback
* @brief Unregister the callback function for manifest update notifications.
*/
void AampMPDDownloader::UnRegisterCallback()
{
	{
		std::unique_lock<std::mutex> lck2(mMPDNotifierCbMtx);
		AAMPLOG_INFO("UnRegister for Callback ");
		mManifestUpdateCbRegistered.store(false);
		mMPDNotifyPending.store(false);
		mManifestUpdateCb = nullptr;
		mManifestUpdateCbArg = nullptr;
	}
	{
		std::lock_guard<std::mutex> waitLock(mMPDNotifierWaitMtx);
		mMPDNotifierCondVar.notify_all();
	}
}

/**
*   @fn downloadNotifier
*   @brief downloadNotifier thread function to notify Download
*/
void AampMPDDownloader::downloadNotifierThread()
{
	UsingPlayerId playerId(mMPDDnldCfg->mPlayerId);
	while (true)
	{
		{
			std::unique_lock<std::mutex> waitLock(mMPDNotifierWaitMtx);
			mMPDNotifierCondVar.wait(waitLock, [this]()
			{
				return mReleaseCalled || mStopRequested ||
					   !mManifestUpdateCbRegistered.load() || mMPDNotifyPending.load();
			});
		}

		if(mReleaseCalled || mStopRequested || !mManifestUpdateCbRegistered.load())
		{
			break;
		}

		std::unique_lock<std::mutex> callbackLock(mMPDNotifierCbMtx);
		if(mReleaseCalled || mStopRequested || !mManifestUpdateCbRegistered.load())
		{
			break;
		}
		if(!mMPDNotifyPending.exchange(false))
		{
			continue;
		}

		long long tStartTime = NOW_STEADY_TS_MS;
		mManifestUpdateCb(mManifestUpdateCbArg);
		long long tEndTime = NOW_STEADY_TS_MS;
		AAMPLOG_INFO("Time taken for MPD Download notification %u", (unsigned int)(tEndTime-tStartTime));
	}
	AAMPLOG_INFO("Exited Download Notifier Thread");
}

/**
* @fn GetCMCDHeader
* @brief Retrieves CMCD headers for manifest requests.
* @return Unordered map with header names as keys and vector of header values as values.
*/
std::unordered_map<std::string, std::vector<std::string>> AampMPDDownloader::getCMCDHeader()
{
	std::unordered_map<std::string, std::vector<std::string>> cmcd;
	{
		std::vector<std::string> cmcdCustomHeader;
		mMPDDnldCfg->mCMCDCollector->CMCDGetHeaders(eMEDIATYPE_MANIFEST, cmcdCustomHeader);
		for (const auto& header : cmcdCustomHeader) {
			size_t colon_pos = header.find(':');
			if (colon_pos != std::string::npos) {
				std::string header_name = header.substr(0, colon_pos + 1); // include the colon
				std::string header_value = header.substr(colon_pos + 1);
				trim(header_value); // remove any whitespace
				cmcd[header_name].push_back(std::move(header_value));
			}
		}
	}
	return cmcd;


}
/**
 * @fn 	GetLastDownloadMPDSize
 * @brief
 */
void AampMPDDownloader::GetLastDownloadedManifest(std::string& manifestBuffer)
{
	manifestBuffer = mMPDData->mMPDDownloadResponse->getString();
}
