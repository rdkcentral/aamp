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
 * @file main_aamp.cpp
 * @brief Advanced Adaptive Media Player (AAMP)
 */


#include "main_aamp.h"
#include "AampConfig.h"
#include "AampCacheHandler.h"
#include "AampUtils.h"
#include "PlayerCCManager.h"
#include "DrmHelper.h"
#include "StreamAbstractionAAMP.h"
#include "AampStreamSinkManager.h"
#include "PlayerExternalsInterface.h"
#include "PlayerLogManager.h"
#include "PlayerMetadata.hpp"
#include "PlayerLogManager.h"
#include "AampDRMLicManager.h"
#include "AampMPDDownloader.h"
#include "AampEvent.h"

#include <dlfcn.h>
#include <termios.h>
#include <errno.h>
#include <regex>
#include <cctype>

AampConfig *gpGlobalConfig=NULL;

#include "ContentSecurityManager.h"

std::mutex PlayerInstanceAAMP::mPrvAampMtx;

#ifdef USE_PREINIT_DECODING

constexpr auto FAKE_TUNE_WAIT_DURATION = std::chrono::seconds(7);

void doFakeTune()
{
	if(PlayerExternalsInterface::IsDevicePropertiesPresent())
	{
			AAMPLOG_WARN("doFakeTune : Triggering fake tune");
			std::shared_ptr<PlayerInstanceAAMP> fakeTuneInstance = std::make_shared<PlayerInstanceAAMP>(nullptr, nullptr);
			std::string jsonStr = R"({
		    		"preferredDrm": 1,
		    		"licenseServerUrl": "https://dummy.com"
			})";
			fakeTuneInstance->InitAAMPConfig(jsonStr.c_str());
			fakeTuneInstance->Tune(
			FAKE_TUNE_URL,
			true,						  // autoPlay
			"VOD",						  // contentType
			true,						  // bFirstAttempt
			false,						  // bFinalAttempt
			"trace-id-123",				  // traceUUID
			false,						  // audioDecoderStreamSync
			nullptr,					  // refreshManifestUrl
			0,							  // mpdStichingMode
			"session-id"				  // sid
			);
			AAMPLOG_WARN("After Fake tune call ...");
			std::thread([fakeTuneInstance]() {
					AAMPLOG_WARN("Sleeping before calling stop");
					std::this_thread::sleep_for(FAKE_TUNE_WAIT_DURATION); // or your desired duration
					fakeTuneInstance->Stop();
					AAMPLOG_WARN("Fake tune instance stopped..");
					}).detach();
	}
}

#else
void doFakeTune()
{
	// No-op when preinit decoding is not enabled
}
#endif

/**
 * @brief Helper function to determine if input looks like JSON and attempt parsing
 * 
 * @param[in] input - Input string to check and parse
 * @return cJSON* - Parsed JSON object/array if successful, NULL otherwise
 * 
 * @note Only attempts JSON parsing if input starts with '{' or '[' after trimming whitespace.
 *       This prevents bare JSON primitives (numbers, strings, booleans) from being parsed as JSON.
 */
static cJSON* TryParseAsJson(const char* input)
{
	if (!input || input[0] == '\0')
	{
		return NULL;
	}

	// Skip leading whitespace to check first meaningful character
	// Include all standard whitespace characters: space, tab, newline, carriage return, form feed, vertical tab
	const char *trimmed = input;
	while (*trimmed && std::isspace(static_cast<unsigned char>(*trimmed)))
	{
		trimmed++;
	}

	// Only try JSON parsing if it looks like a JSON object or array
	// This prevents bare numbers, strings, booleans from being parsed as JSON
	if (trimmed[0] == '{' || trimmed[0] == '[')
	{
		return cJSON_Parse(input);
	}

	return NULL;
}

/**
 * @brief Set up the process-wide player state and return the configuration of a new player session.
 *
 * Runs before the PrivateInstanceAAMP base of a PlayerInstanceAAMP is constructed, because that base
 * needs the session configuration.
 *
 * @param[in] player   Player being constructed, for logging only (not yet usable)
 * @param[in] powerEvt Enable power event handling
 * @return Session configuration, a copy of the global configuration
 */
static std::unique_ptr<AampConfig> PrepareSessionConfig(const void *player, bool powerEvt)
{
	// Create very first instance of Aamp Config to read the cfg & Operator file .This is needed for very first
	// tune only . After that every tune will use the same config parameters
	if(gpGlobalConfig == NULL)
	{
		

		curl_global_init(CURL_GLOBAL_DEFAULT);
		auto vers = curl_version_info(CURLVERSION_NOW);
		printf( "curl version: %s\n", vers->version );

		gpGlobalConfig =  new AampConfig();
		gpGlobalConfig->Initialize();
		gpGlobalConfig->ApplyDeviceCapabilities();
		SetPlayerName(PLAYER_NAME);

		AAMPLOG_MIL("[AAMP_JS][%p]Creating GlobalConfig Instance[%p]",player,gpGlobalConfig);
		if(!gpGlobalConfig->ReadAampCfgTxtFile())
		{
			if(!gpGlobalConfig->ReadAampCfgJsonFile())
			{
				gpGlobalConfig->ReadAampCfgFromEnv();
			}			
			
		}

		PlayerLogManager::SetLoggerInfo(AampLogManager::disableLogRedirection, gpGlobalConfig->IsUsingRialto(), AampLogManager::aampLoglevel, AampLogManager::locked);

		//TR181 is not supported in firebolt
		std::shared_ptr<PlayerExternalsInterface> pExternalsInterface = PlayerExternalsInterface::GetPlayerExternalsInterfaceInstance();
		pExternalsInterface->SetUseFireBoltSDK(gpGlobalConfig->IsConfigSet(eAAMPConfig_UseFireboltSDK));
		pExternalsInterface->SetDoFakeTuneCallBack(doFakeTune);
		pExternalsInterface->SetPowerEvent(powerEvt);
		pExternalsInterface->Initialize();	
		
		gpGlobalConfig->ReadOperatorConfiguration();
		gpGlobalConfig->ShowDevCfgConfiguration();
		gpGlobalConfig->ShowOperatorSetConfiguration();
	}

	std::shared_ptr<PlayerExternalsInterface> pExternalsInterface = PlayerExternalsInterface::GetPlayerExternalsInterfaceInstance();
	pExternalsInterface->SetUseFireBoltSDK(gpGlobalConfig->IsConfigSet(eAAMPConfig_UseFireboltSDK));
	pExternalsInterface->SetDoFakeTuneCallBack(doFakeTune);
	pExternalsInterface->SetPowerEvent(powerEvt);
	pExternalsInterface->Initialize();

#ifdef AAMP_BUILD_INFO
		std::string tmpstr = MACRO_TO_STRING(AAMP_BUILD_INFO);
		AAMPLOG_MIL("AAMP_BUILD_INFO: %s",tmpstr.c_str());
#endif
	// Copy the default configuration to session configuration .
	// App can modify the configuration set
	auto config = std::make_unique<AampConfig>();
	*config = *gpGlobalConfig;

	// sd_journal logging doesn't work with AAMP/Rialto running in Container, so route to Ethan Logger instead
	AampLogManager::enableEthanLogRedirection = config->IsUsingRialto();

	PlayerLogManager::SetLoggerInfo(AampLogManager::disableLogRedirection, AampLogManager::enableEthanLogRedirection, AampLogManager::aampLoglevel, AampLogManager::locked);
	return config;
}

PlayerInstanceAAMP::PlayerInstanceAAMP(StreamSink* streamSink
	, std::function< void(const unsigned char *, int, int, int) > exportFrames
	, bool powerEvt) : PrivateInstanceAAMP(PrepareSessionConfig(this, powerEvt)), mReleased(false), mAsyncRunning(false),mAsyncTuneEnabled(false),mScheduler()
{
	UsingPlayerId playerId(mPlayerId);

	AAMPLOG_MIL("UseFireboltSDK=%d\n", mConfig->IsConfigSet(eAAMPConfig_UseFireboltSDK));

	// start Scheduler Worker for task handling
	mScheduler.StartScheduler(mPlayerId);
	if (NULL == streamSink)
	{
		auto id3_metadata_handler = std::bind(&PrivateInstanceAAMP::ID3MetadataHandler, static_cast<PrivateInstanceAAMP *>(this),
			std::placeholders::_1, std::placeholders::_2, std::placeholders::_3, std::placeholders::_4, std::placeholders::_5);

		AampStreamSinkManager::GetInstance().CreateStreamSink(this, id3_metadata_handler, std::move(exportFrames));
	}
	else
	{
		AampStreamSinkManager::GetInstance().SetStreamSink(this, streamSink);

		// Disable async tune in aamp as plugin mode, since it already called from aamp gst as async call
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING, eAAMPConfig_AsyncTune, false);
		mAsyncRunning = false;
	}
	if(FIRST_PLAYER_INSTANCE_ID ==  mPlayerId)
	{
		/** Create fake tsbStore and delete all the content if any*/
		TSB::Store::Config config;
		config.location			=	mConfig->GetConfigValue(eAAMPConfig_TsbLocation);
		config.minFreePercentage	=	mConfig->GetConfigValue(eAAMPConfig_TsbMinDiskFreePercentage);
		config.maxCapacity =  mConfig->GetConfigValue(eAAMPConfig_TsbMaxDiskStorage);
		TSB::LogLevel level = ConvertTsbLogLevel(mConfig->GetConfigValue(eAAMPConfig_TsbLogLevel)) ;
		try
		{
			std::shared_ptr<TSB::Store> tSBStore = std::make_shared<TSB::Store>(config, AampLogManager::aampLogger, mPlayerId, level);
			if(tSBStore)
			{
				/**< Creating new TSB store object will automatically flush the storage*/
				AAMPLOG_WARN("[AAMP_PLAYER] TSB with path : %s !!", config.location.c_str());
			}
		}
		catch (std::exception &e)
		{
			// This is expected if an AAMP TSB instance is currently alive in another process
			AAMPLOG_WARN("Failed to instantiate TSB Store object for flush, reason: %s", e.what());
		}
	}
	SetScheduler(&mScheduler);
	AsyncStartStop();
}


PlayerInstanceAAMP::~PlayerInstanceAAMP()
{
	{
		UsingPlayerId playerId(mPlayerId);
		AAMPPlayerState state = PrivateInstanceAAMP::GetState();
		// Acquire the lock , to prevent new entries into scheduler
		mScheduler.SuspendScheduler();
		// Remove all the tasks
		mScheduler.RemoveAllTasks();
		if (state != eSTATE_IDLE && state != eSTATE_RELEASED)
		{
			PrivateInstanceAAMP::Stop(false); // Don't send state change events during destruction
		}
		std::lock_guard<std::mutex> lock (mPrvAampMtx);
		mReleased = true;
	}

	// Stop the scheduler
	mAsyncRunning = false;
	mScheduler.StopScheduler();

	// The engine base of this player is still registered here, so this is never the last instance and the
	// global cleanup below does not run. Kept as is; fixing it changes the runtime behaviour.
	bool isLastPlayerInstance = !PrivateInstanceAAMP::IsActiveInstancePresent();

	if (isLastPlayerInstance)
	{
		PlayerCCManager::DestroyInstance();
	}
	if (isLastPlayerInstance)
	{
		ContentSecurityManager::DestroyInstance();
	}
	if (isLastPlayerInstance && gpGlobalConfig)
	{
		AAMPLOG_WARN("[%p] Release GlobalConfig(%p)",this,gpGlobalConfig);
		SAFE_DELETE(gpGlobalConfig);
	}
}

void PlayerInstanceAAMP::ResetConfiguration()
{
	UsingPlayerId playerId(mPlayerId);
	AAMPLOG_WARN("Resetting Configuration to default values ");
	// Copy the default configuration to session configuration .App can modify the configuration set
	*mConfig = *gpGlobalConfig;

	// Based on the default condition , reset the AsyncTune scheduler
	AsyncStartStop();
}

void PlayerInstanceAAMP::Stop(bool sendStateChangeEvent, bool forceCleanup)
{
	auto playerStopStartTime = NOW_STEADY_TS_MS;
	UsingPlayerId playerId(mPlayerId);
	auto suspendSchedulerStartTime = NOW_STEADY_TS_MS;

	// Block new tasks from being scheduled
	mScheduler.DisableScheduleTask();

	// Clear the scheduled task queue so that no new tasks will start executing
	mScheduler.RemoveAllTasks();

	// Signal that the player is now in stopping state to any tune. This may trigger an early end to any async tune
	SetEarlyAbortRequestFlag(true);

	// If we are already tuning in another async task thread then take any additional steps possible to terminate the tune early
	// 1. Terminate any manifest fetch in progress
	if (initialManifestFetchInProgress)
	{
		AampMPDDownloader *dnldInstance = GetMPDDownloader();
		if (dnldInstance)
		{
			AAMPLOG_INFO("An interruptible manifest download is in progress; requesting abort");
			auto manifestAbortStartTime = NOW_STEADY_TS_MS;
			dnldInstance->RequestStop();
			AAMPLOG_MIL("Manifest abort request took %u ms",
				(unsigned)(NOW_STEADY_TS_MS - manifestAbortStartTime));
		}
		else
		{
			AAMPLOG_WARN("Could not get a handle to dnldInstance to request a manifest abort");
		}
	}

	// now suspend the scheduler; this will block until any existing tune task exits
	mScheduler.SuspendScheduler();
	// allow new tasks to be queued
	mScheduler.EnableScheduleTask();

	auto suspendSchedulerEndTime = NOW_STEADY_TS_MS;
	//state will be eSTATE_IDLE or eSTATE_RELEASED, right after an init or post-processing of a Stop call
	AAMPPlayerState state = PrivateInstanceAAMP::GetState();
	if (state != eSTATE_IDLE && state != eSTATE_RELEASED)
	{
		StopInternal(sendStateChangeEvent, forceCleanup);
	}

	SetEarlyAbortRequestFlag(false);

	// Enhanced DRM cleanup for Deep Sleep scenarios
	// Must be done AFTER StopInternal() to ensure GStreamer pipeline is torn down
	// and all encrypted buffers are flushed before destroying DRM sessions
	if (forceCleanup && mDRMLicenseManager)
	{
		AAMPLOG_WARN("Force cleanup: Clearing DRM sessions and failed key IDs for Deep Sleep");
		mDRMLicenseManager->clearDrmSession(true);
		mDRMLicenseManager->clearFailedKeyIds();
	}
	//Release lock
	mScheduler.ResumeScheduler();
	auto resumeSchedulerEndTime = NOW_STEADY_TS_MS;
	AAMPLOG_WARN("Stop (player) ; SuspendScheduler took %u ms, Total %u ms",
			(unsigned)(suspendSchedulerEndTime - suspendSchedulerStartTime),
			(unsigned)(resumeSchedulerEndTime - playerStopStartTime));
}

void PlayerInstanceAAMP::Tune(const char *mainManifestUrl, const char *contentType, bool bFirstAttempt, bool bFinalAttempt,const char *traceUUID,bool audioDecoderStreamSync)
{
	Tune(mainManifestUrl, /*autoPlay*/ true, contentType,bFirstAttempt,bFinalAttempt,traceUUID,audioDecoderStreamSync);
}

void PlayerInstanceAAMP::Tune(const char *mainManifestUrl,
								bool autoPlay,
								const char *contentType,
								bool bFirstAttempt,
								bool bFinalAttempt,
								const char *traceUUID,
								bool audioDecoderStreamSync,
								const char *refreshManifestUrl,
								int mpdStitchingMode,
								std::string sid,
								const char *manifestData
								)
{
	UsingPlayerId{mPlayerId};
	ManageAsyncTuneConfig(mainManifestUrl);
	
	// Set tuned flag before scheduling the tune task
	AampStreamSinkManager::GetInstance().SetTuned(this);

	if(mAsyncTuneEnabled)
	{
		const std::string manifest {mainManifestUrl};
		const std::string cType = (contentType != NULL) ? std::string(contentType) : std::string();
		const std::string sTraceUUID = (traceUUID != NULL)? std::string(traceUUID) : std::string();

		mScheduler.ScheduleTask(AsyncTaskObj(
			[manifest, autoPlay , cType, bFirstAttempt, bFinalAttempt, sTraceUUID, audioDecoderStreamSync, refreshManifestUrl, mpdStitchingMode, sid, manifestData](void *data)
			{
				PlayerInstanceAAMP *instance = static_cast<PlayerInstanceAAMP *>(data);
				const char * trace_uuid = sTraceUUID.empty() ? nullptr : sTraceUUID.c_str();

				instance->TuneInternal(manifest.c_str(), autoPlay, cType.c_str(), bFirstAttempt,
										bFinalAttempt, trace_uuid, audioDecoderStreamSync, refreshManifestUrl, mpdStitchingMode, std::move(sid),manifestData);
			},
			(void *) this,
			__FUNCTION__));
	}
	else
	{
		TuneInternal(mainManifestUrl, autoPlay , contentType, bFirstAttempt, bFinalAttempt,traceUUID,audioDecoderStreamSync, refreshManifestUrl, mpdStitchingMode, std::move(sid),manifestData);
	}
}

void PlayerInstanceAAMP::TuneInternal(const char *mainManifestUrl,
										bool autoPlay,
										const char *contentType,
										bool bFirstAttempt,
										bool bFinalAttempt,
										const char *traceUUID,
										bool audioDecoderStreamSync,
										const char *refreshManifestUrl,
										int mpdStitchingMode,
										std::string sid,
										const char* manifestData
										)
{
	UsingPlayerId playerId(mPlayerId);
	double seekPos=GETCONFIGVALUE_PRIV(eAAMPConfig_PlaybackOffset);
	if ( IsAsyncTuneAbortRequired(mainManifestUrl, contentType, seekPos) )
	{
			AAMPLOG_INFO("Aborting tune early");
			return;
	}
/* Set single pipeline according to the configuration */
	UpdateUseSinglePipeline();

	StopPausePositionMonitoring("Tune() called");

	AAMPPlayerState state = PrivateInstanceAAMP::GetState();
	bool IsOTAtoOTA =  false;

	if((IsOTAContent()) && (NULL != mainManifestUrl))
	{
		/* OTA to OTA tune does not need to call stop. */
		std::string urlStr(mainManifestUrl); // for convenience, convert to std::string
		if((urlStr.rfind("live:",0)==0) || (urlStr.rfind("tune:",0)==0))
		{
			IsOTAtoOTA = true;
		}
	}
	if ((state != eSTATE_IDLE) && (state != eSTATE_RELEASED) && (!IsOTAtoOTA) && (!(IsAsyncTuneAbortRequired(mainManifestUrl, contentType, seekPos))) )
	{
		//Calling tune without closing previous tune
		StopInternal(true, false);
	}
	else
	{
		AAMPLOG_INFO("Player is in state '%s'. Do not stop before tune", AAMPPlayerStateName(state));
	}

	if ( !IsAsyncTuneAbortRequired(mainManifestUrl, contentType, seekPos) )
	{
		getAampCacheHandler()->StartPlaylistCache();
		PrivateInstanceAAMP::Tune(mainManifestUrl, autoPlay, contentType, bFirstAttempt, bFinalAttempt, traceUUID, audioDecoderStreamSync, refreshManifestUrl, mpdStitchingMode, std::move(sid),manifestData);
	}
	else
	{
		AAMPLOG_MIL("Player is stopping, so do not continue with the tune");
	}
}

std::string PlayerInstanceAAMP::GetSessionId() const {
	return PrivateInstanceAAMP::GetSessionId();
}

void PlayerInstanceAAMP::detach()
{
	// detach is similar to Stop , need to run like stop in Sync mode
	UsingPlayerId playerId(mPlayerId);

//Acquire lock
mScheduler.SuspendScheduler();
StopPausePositionMonitoring("detach() called");
PrivateInstanceAAMP::detach();
//Release lock
mScheduler.ResumeScheduler();
}

void PlayerInstanceAAMP::RegisterEvents(EventListener* eventListener)
{
	RegisterAllEvents(eventListener);
}

void PlayerInstanceAAMP::SetSegmentInjectFailCount(int value)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_SegmentInjectThreshold,value);
}

void PlayerInstanceAAMP::SetSegmentDecryptFailCount(int value)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DRMDecryptThreshold,value);
}

void PlayerInstanceAAMP::SetInitialBufferDuration(int durationSec)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_InitialBuffer,durationSec);
}

int PlayerInstanceAAMP::GetInitialBufferDuration(void)
{
	return GETCONFIGVALUE_PRIV(eAAMPConfig_InitialBuffer);
}

void PlayerInstanceAAMP::SetMaxPlaylistCacheSize(int cacheSize)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_MaxPlaylistCacheSize,cacheSize);
}

void PlayerInstanceAAMP::SetRampDownLimit(int limit)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_RampDownLimit,limit);
}

int PlayerInstanceAAMP::GetRampDownLimit(void)
{
	return GETCONFIGVALUE_PRIV(eAAMPConfig_RampDownLimit);
}

void PlayerInstanceAAMP::SetLanguageFormat(LangCodePreference preferredFormat, bool useRole)
{
	UsingPlayerId playerId(mPlayerId);
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_LanguageCodePreference,(int)preferredFormat);
	if( useRole )
	{
		AAMPLOG_WARN("SetLanguageFormat bDescriptiveAudioTrack deprecated!" );
	}
	//gpGlobalConfig->bDescriptiveAudioTrack = useRole;
}

void PlayerInstanceAAMP::SetMinimumBitrate(BitsPerSecond bitrate)
{
	UsingPlayerId playerId(mPlayerId);
	if (bitrate > 0)
	{
		AAMPLOG_INFO("Setting minimum bitrate: %" BITSPERSECOND_FORMAT, bitrate);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_MinBitrate,(int)bitrate);
	}
	else
	{
		AAMPLOG_WARN("Invalid bitrate value %" BITSPERSECOND_FORMAT,  bitrate);
	}

}

void PlayerInstanceAAMP::SetMaximumBitrate(BitsPerSecond bitrate)
{
	UsingPlayerId playerId(mPlayerId);
	if (bitrate > 0)
	{
		AAMPLOG_INFO("Setting maximum bitrate : %" BITSPERSECOND_FORMAT, bitrate);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_MaxBitrate,(int)bitrate);
	}
	else
	{
		AAMPLOG_WARN("Invalid bitrate value %" BITSPERSECOND_FORMAT, bitrate);
	}
}

BitsPerSecond PlayerInstanceAAMP::GetMaximumBitrate(void)
{
	UsingPlayerId playerId(mPlayerId);
	return GETCONFIGVALUE_PRIV(eAAMPConfig_MaxBitrate);
}

void PlayerInstanceAAMP::SetRate(float rate,int overshootcorrection)
{
	UsingPlayerId playerId(mPlayerId);
	AAMPLOG_INFO("PLAYER[%d] rate=%f.", mPlayerId, rate);
	if(mAsyncTuneEnabled)
	{
		mScheduler.ScheduleTask(AsyncTaskObj([rate,overshootcorrection](void *data)
				{
					PlayerInstanceAAMP *instance = static_cast<PlayerInstanceAAMP *>(data);
					instance->SetRateInternal(rate,overshootcorrection);
				}, (void *) this,__FUNCTION__));
	}
	else
	{
		SetRateInternal(rate,overshootcorrection);
	}
}

bool PlayerInstanceAAMP::SetUserAgent(std::string &userAgent)
{
	UsingPlayerId playerId(mPlayerId);
	bool ret = false;
	if(!userAgent.empty())
	{
		std::string userAgentString = userAgent + AAMP_USERAGENT_SUFFIX;
		AAMPLOG_INFO("Setting userAgent : %s ",userAgentString.c_str());
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_UserAgent,userAgentString);
		ret = true;
	}
	return ret;
}

void PlayerInstanceAAMP::SetPlaybackSpeed (float speed)
{
	UsingPlayerId playerId(mPlayerId);
	AAMPLOG_INFO("PLAYER[%d] Change playback speed = %f", mPlayerId, speed);
	StreamSink *sink = AampStreamSinkManager::GetInstance().GetStreamSink(this);
	if (sink  && false == sink->SetPlayBackRate(speed))
	{
		AAMPLOG_WARN("PLAYER[%d] Change playback speed failed = %f", mPlayerId, speed);
	}
}

void PlayerInstanceAAMP::SetRateInternal(float rate,int overshootcorrection)
{
	const long long setRateStartMs = aamp_GetCurrentTimeMS();
	AAMPLOG_INFO("PLAYER[%d] rate=%f.", mPlayerId, rate);
	AAMPPlayerState state = GetState();

	if (state == eSTATE_ERROR)
	{
		AAMPLOG_WARN("operation is not allowed when player in eSTATE_ERROR state !");
		return;
	}

	//convert the incoming rates into acceptable rates
	if(ISCONFIGSET_PRIV(eAAMPConfig_RepairIframes))
	{
		AAMPLOG_WARN("mRepairIframes is true, setting actual rate %f for the received rate %f", getWorkingTrickplayRate(rate), rate);
		rate = getWorkingTrickplayRate(rate);
	}

	StopPausePositionMonitoring("SetRate() called");

	if (mpStreamAbstractionAAMP && !(mbUsingExternalPlayer))
	{
		if (RejectUnsupportedTrickplayRate(rate))
		{
			return;
		}
		// Special case where playback has not started due to autoplay being false and
		// first rate is paused, set to pause with first frame shown
		if ((AAMP_RATE_PAUSE == rate) && mSinkPaused.load() && !mbPlayEnabled && !mbDetached)
		{
			rate = AAMP_NORMAL_PLAY_RATE;
			SetPauseOnStartPlayback(true);
		}
		else
		{
			SetPauseOnStartPlayback(false);
		}

		if(!(mbPlayEnabled) && mSinkPaused.load() && (AAMP_RATE_PAUSE != rate) && (mbSeeked || !mbDetached))
		{
			AAMPLOG_WARN("PLAYER[%d] Player %s=>%s.", mPlayerId, STRBGPLAYER, STRFGPLAYER );
			mbPlayEnabled = true;
			if (AAMP_NORMAL_PLAY_RATE == rate)
			{
				ActivatePlayer();
				LogPlayerPreBuffered();
				StreamSink *sink = AampStreamSinkManager::GetInstance().GetStreamSink(this);
				if (sink)
				{
					sink->Configure(GetStreamCodecInfo(),
						mpStreamAbstractionAAMP->GetESChangeStatus());
					ResumeDownloads(); //To make sure that the playback resumes after a player switch if player was in paused state before being at background
					mpStreamAbstractionAAMP->StartInjection();
					sink->Stream();
				}
				mSinkPaused = false;
				mbSeeked = false;
				return;
			}
			else if(AAMP_RATE_PAUSE != rate)
			{
				AAMPLOG_INFO("Player switched at trickplay %f", rate);
				playerStartedWithTrickPlay = true; //to be used to show at least one frame
			}
		}
		bool retValue = true;
		bool firstFrameDeferral = false;
		float deferredNotifyRate = 0; // speed reported when the state transition is deferred; fixed while the caching lock is held
		bool deferSpeedChangedEvent = false; // speed changed event held back until the first fragment at the new rate is injected

		if (rate >= AAMP_NORMAL_PLAY_RATE &&
			IsAtLivePoint() &&
			!mbDetached && !mSinkPaused.load()
			&& !IsLatencyExceedingTrickplayThreshold())
		{
			AAMPLOG_WARN("Already at logical live point, hence skipping operation (rate=%.2f)", rate);
			NotifyOnEnteringLive();
			return;
		}

		// If input rate is same as current playback rate, skip duplicate operation
		// Additional check for mSinkPaused is because of 0(PAUSED) -> 1(PLAYING), where this->rate == 1.0 in PAUSED state
		bool isPipelinePaused = mSinkPaused.load();
		if ((!isPipelinePaused && rate == this->rate && !GetPauseOnFirstVideoFrameDisp()) || (rate == 0 && isPipelinePaused))
		{
			AAMPLOG_WARN("Already running at playback rate(%f) mSinkPaused(%d), hence skipping set rate for (%f)", this->rate, isPipelinePaused, rate);
			return;
		}

		// Not at live edge, so clear the flag
		mpStreamAbstractionAAMP->SetIsAtLivePoint(false);

		//-- Get the trick play to a closer position
		//Logic adapted
		// XRE gives fixed overshoot position , not suited for aamp . So ignoring overshoot correction value
		// instead use last reported posn vs the time player get play command
		// a. During trickplay , last XRE reported position is mNewSeekInfo.getInfo().Position()
		/// and last reported time is mNewSeekInfo.getInfo().UpdateTime()
		// b. Calculate the time delta	from last reported time
		// c. Using this diff , calculate the best/nearest match position (works out 70-80%)
		// d. If time delta is < 100ms ,still last video fragment rendering is not removed ,but position updated very recently
		// So switch last displayed position - NewPosn -= Posn - ((this->rate/4)*1000)
		// e. If time delta is > 950ms , possibility of next frame to come by the time play event is processed.
		//So go to next fragment which might get displayed
		// f. If none of above ,maintain the last displayed position .
		//
		// h. TODO (again trial n error) - for 3x/4x , within 1sec there might multiple frame displayed . Can use timedelta to calculate some more near,to be tried
		const auto SeekInfo = mNewSeekInfo.GetInfo();

		const int  timeDeltaFromProgReport = SeekInfo.getTimeSinceUpdateMs();

		//Skip this logic for either going to paused to coming out of paused scenarios with HLS
		//What we would like to avoid here is the update of seek_pos_seconds because gstreamer position will report proper position
		//Check for 1.0 -> 0.0 and 0.0 -> 1.0 usecase and avoid below logic
		if (!((this->rate == AAMP_NORMAL_PLAY_RATE && rate == 0) || (mSinkPaused.load() && rate == AAMP_NORMAL_PLAY_RATE)))
		{
			// when switching from trick to play mode only
			// only do this when overshootcorrection is specified by the application
			if ((overshootcorrection > 0) &&
				(this->rate && ( AAMP_SLOWMOTION_RATE == rate || rate == AAMP_NORMAL_PLAY_RATE) && !mSinkPaused.load()))
			{
				const auto seek_pos_seconds_copy = seek_pos_seconds;	//ensure the same value of seek_pos_seconds used in the check is logged
				if(!SeekInfo.isPositionValid(seek_pos_seconds_copy))
				{
					AAMPLOG_WARN("Cached seek position (%f) is invalid. seek_pos_seconds = %f, seek_pos_seconds @ last report = %f.",SeekInfo.getPosition(), seek_pos_seconds_copy, SeekInfo.getSeekPositionSec());
				}
				else
				{
					double newSeekPosInSec = -1;
					if (ISCONFIGSET_PRIV(eAAMPConfig_EnableGstPositionQuery))
					{
						// Get the last frame position when resume from the trick play.
						newSeekPosInSec = (SeekInfo.getPosition()/1000);
					}
					else
					{
						if(timeDeltaFromProgReport > 950) // diff > 950 mSec
						{
							// increment by 1x trickplay frame , next possible displayed frame
							newSeekPosInSec = (SeekInfo.getPosition()+(this->rate*1000))/1000;
						}
						else if(timeDeltaFromProgReport > 100) // diff > 100 mSec
						{
							// Get the last shown frame itself
							newSeekPosInSec = SeekInfo.getPosition()/1000;
						}
						else
						{
							// Go little back to last shown frame
							newSeekPosInSec = (SeekInfo.getPosition()-(this->rate*1000))/1000;
						}
					}

					if (newSeekPosInSec >= 0)
					{
						/* Note circular calculation:
						 * newSeekPosInSec is based on mNewSeekInfo
						 * mNewSeekInfo's position value is based on PrivateInstanceAAMP::GetPositionMilliseconds()
						 * PrivateInstanceAAMP::GetPositionMilliseconds() uses seek_pos_seconds
						 */
						seek_pos_seconds = newSeekPosInSec;
					}
					else
					{
						AAMPLOG_WARN("new seek_pos_seconds calculated is invalid(%f), discarding it!", newSeekPosInSec);
					}
				}
			}
			else
			{
				// Coming out of pause mode(this->rate=0) or when going into pause mode (rate=0)
				// Show the last position
				seek_pos_seconds = GetPositionSeconds();
			}

			trickStartUTCMS = -1;
		}
		else
		{
			// For 1.0->0.0 and 0.0->1.0 if eAAMPConfig_EnableGstPositionQuery is enabled, GStreamer position query will give proper value
			// Fallback case added for when eAAMPConfig_EnableGstPositionQuery is disabled, since we will be using elapsedTime to calculate position and
			// trickStartUTCMS has to be reset
			if (!ISCONFIGSET_PRIV(eAAMPConfig_EnableGstPositionQuery) && !mbDetached)
			{
				seek_pos_seconds = GetPositionSeconds();
				trickStartUTCMS = -1;
			}
		}

		if( AAMP_SLOWMOTION_RATE == rate )
		{
			/* Handling of fwd slowmotion playback */
			SetSlowMotionPlayRate(rate);
			NotifySpeedChanged(rate, false);
			return;
		}
		// Adjusting the play/pause position value
		double offset = GetFormatPositionOffsetInMSecs();
		double formattedCurrPos = GetPositionMilliseconds() - offset;
		double formattedSeekPos = (seek_pos_seconds * 1000.0) - offset;

		AAMPLOG_WARN("aamp_SetRate (%f)overshoot(%d) ProgressReportDelta:(%d) ", rate, overshootcorrection, timeDeltaFromProgReport);
		AAMPLOG_WARN("aamp_SetRate rate(%f)->(%f) cur pipeline: %s. Adj position: %f Play/Pause Position:%lld",
				this->rate, rate,mSinkPaused.load() ? "paused" : "playing", formattedSeekPos, (static_cast<long long int>(formattedCurrPos)));
		
		if (!mSeekFromPausedState && (rate == this->rate) && !mbDetached)
		{ // no change in desired play rate
			// no deferring for playback resume
			if (mSinkPaused.load() && rate != 0)
			{
				AAMPLOG_INFO("Resuming Playback at Position '%lld'.", GetPositionMilliseconds());
				// Resuming payback from pause
				// If have local TSB, but playing from Live then seek into the TSB
				// Otherwise unpause the pipeline
				if(IsLocalAAMPTsb() && !IsLocalAAMPTsbInjection())
				{
					retValue = false; // Skip common notification to prevent premature state change
					SetState(eSTATE_SEEKING);
					seek_pos_seconds = GetPositionSeconds();
					ArmDeferredSpeedChangedEvent(false);
					this->rate = AAMP_NORMAL_PLAY_RATE;
					mSinkPaused = false;
					{
						PrivateInstanceAAMP::SetRateProtect setRateLock(this);
						TuneHelper(eTUNETYPE_SEEK, false);
					}
					// Notify speed change without state transition (keeps eSTATE_SEEKING)
					// State will naturally transition to PLAYING when NotifyFirstBufferProcessed() is called after fragments arrive
					NotifySpeedChanged(this->rate, false);
					ResumeDownloads();
				}
				else
				{
					StreamSink *sink = nullptr;
					bool bufferingSet = false;
					{
						// Serialise with NotifyFirstVideoFrameDisplayed(): resolve the pending first-frame seek before
						// entering BUFFERING, then keep the cancellation and sink resume atomic.
						auto cachingLock = LockFragmentCaching();
						// A pending seek's callback must decide whether to enter BUFFERING or PLAYING after its first frame.
						firstFrameDeferral = CancelPauseOnFirstVideoFrame();
						deferredNotifyRate = this->rate;
						if (!firstFrameDeferral)
						{
							// No pending first-frame seek: check if unpausing in the middle of fragment caching.
							bufferingSet = SetStateBufferingIfRequired();
						}
						if(!bufferingSet)
						{
							mpStreamAbstractionAAMP->NotifyPlaybackPaused(false);
							sink = AampStreamSinkManager::GetInstance().GetStreamSink(this);
							if (sink)
							{
								retValue = sink->Pause(false, false);
							}
						}
						// Part of the same transaction: once the lock is released the first frame callback may publish PLAYING,
						// and a listener calling SetRate(0) must then not be dropped by the "already paused" check.
						mSinkPaused = false;
						ResumeDownloads();
					}
					if(!bufferingSet && !firstFrameDeferral)
					{
						// required since buffers are already cached in paused state
						NotifyFirstBufferProcessed(sink ? sink->GetVideoRectangle() : std::string());
					}
					// No first-buffer notification here when the seek's first frame is pending; the sink reports it
				}
			}
		}
		else if (rate == 0)
		{
			if (!mSinkPaused.load())
			{
				{
					// Re-arming the pause and committing mSinkPaused must be one transaction with respect to
					// NotifyFirstVideoFrameDisplayed(). Otherwise the callback can pause the sink, publish PAUSED and a
					// listener can resume before mSinkPaused = true is written, which would then be a stale value.
					auto cachingLock = LockFragmentCaching();
					// A resume may have cancelled the pause on first frame of a seek while paused; keep the latest pause intent.
					firstFrameDeferral = RearmPauseOnFirstVideoFrame();
					if (firstFrameDeferral)
					{
						deferredNotifyRate = 0;
						mSinkPaused = true;
					}
				}
				if (firstFrameDeferral)
				{
					// The seek's first frame has not been displayed yet. Stopping downloads would block injection and
					// the first frame would never arrive, so leave the player in SEEKING and let
					// NotifyFirstVideoFrameDisplayed() apply the paused download policy, pause the sink and report PAUSED.
					AAMPLOG_INFO("Pause deferred until the first video frame of the seek is displayed");
				}
				else
				{
					AAMPLOG_INFO("Latency correction is disabled due to the Pause operation!!");
					EnableLatencyMonitor(false);
					mpStreamAbstractionAAMP->NotifyPlaybackPaused(true);
					ApplyPausedDownloadPolicy();

					StreamSink *sink = AampStreamSinkManager::GetInstance().GetStreamSink(this);
					if (sink)
					{
						retValue = sink->Pause(true, false);
					}
					mSinkPaused = true;
					// Notify the underflow monitor that the pipeline is now intentionally
					// paused by the user. This disarms the deadline so that fragments
					// downloaded while paused (e.g. during seek-while-paused) do not
					// trigger a false underflow via NotifyVideoFragment.
					if (mpStreamAbstractionAAMP && retValue)
					{
						mpStreamAbstractionAAMP->NotifyPipelinePausedToUnderflowMonitor();
					}
				}
			}
		}
		else
		{
			//Enable playback if setRate call after detach
			if(mbDetached){
				mbPlayEnabled = true;
			}
			const float previousRate = mSinkPaused.load() ? AAMP_RATE_PAUSE : this->rate;

			// Set rate before ActivatePlayer so that GetFirstPTS (called inside
			// AampStreamSinkManager::ActivatePlayer) sees the new rate and correctly
			// overrides firstPTS to 0.0 for AampMp4Demuxer trickplay transitions.
			this->rate = rate;
			ActivatePlayer();
			LogPlayerPreBuffered();
			if (AAMP_NORMAL_PLAY_RATE != rate)
			{
				/** Rate is not in normal play so expect to clear the cache and redownload the
				 * iframe fragments; So clear the fragments downloaded (buffered data) time **/
				ResetProfileCache();
			}

			TuneType tuneTypePlay = eTUNETYPE_SEEK;
			if(mJumpToLiveFromPause)
			{
				tuneTypePlay = eTUNETYPE_SEEKTOLIVE;
				mJumpToLiveFromPause = false;
			}
			// Disable latency monitor immediately on trickplay to prevent
			// stale Run() logs between rate change and TeardownStream.
			EnableLatencyMonitor(false);
			// Notify the underflow monitor of the new rate immediately — before
			// TuneHelper starts downloading fragments at the new rate.  This
			// prevents a stale normal-play deadline from firing and declaring a
			// false underflow during the gap between the rate change and the first
			// trickplay fragment arriving (AAMP-TSB-5016, AAMP-CDAI-8003).
			if(mpStreamAbstractionAAMP)
			{
				mpStreamAbstractionAAMP->NotifyRateChangeToUnderflowMonitor(rate);
			}
			mSinkPaused = false;
			mSeekFromPausedState = false;
			/* Clear setting playerrate flag */
			mSetPlayerRateAfterFirstframe=false;
			CalculateTrickModePositionEOS();
			EnableDownloads();
			ResumeDownloads();

			StartTrickplayTransitionProfile(previousRate, rate, setRateStartMs);
			// Also called for a return to normal play, to drop an event still held back for the previous rate
			deferSpeedChangedEvent = ArmDeferredSpeedChangedEvent(AAMP_NORMAL_PLAY_RATE != rate && mMediaFormat != eMEDIAFORMAT_PROGRESSIVE);
			{
				PrivateInstanceAAMP::SetRateProtect setRateLock(this);
				TuneHelper(tuneTypePlay); // this unpauses pipeline as side effect
			}
			// Nothing will be injected if the tune failed, so report the speed change straight away
			deferSpeedChangedEvent = deferSpeedChangedEvent && mInitSuccess;
		}

		if(retValue)
		{
			// Do not update state if fragments caching is ongoing and pipeline not paused,
			// target state will be updated once caching completed.
			// Likewise leave the state to NotifyFirstVideoFrameDisplayed() if a seek while paused is still pre-rolling.
			const float notifyRate = firstFrameDeferral ? deferredNotifyRate : (mSinkPaused.load() ? 0 : this->rate);
			if (firstFrameDeferral)
			{
				// Only the player state transition is deferred; subtitle pause/resume must still follow the request
				ApplySpeedChangeEffects(notifyRate);
			}
			const bool changeState = !firstFrameDeferral && (!IsFragmentCachingRequired() || mSinkPaused.load());
			if (deferSpeedChangedEvent)
			{
				NotifySpeedChangedDeferred(notifyRate, changeState);
			}
			else
			{
				NotifySpeedChanged(notifyRate, changeState);
			}
		}
	}
	else
	{
		AAMPLOG_WARN("aamp_SetRate rate[%f] - mpStreamAbstractionAAMP[%p] state[%d]", this->rate, mpStreamAbstractionAAMP, state);
	}
}

void PlayerInstanceAAMP::PauseAt(double position)
{
	if( GetState() != eSTATE_ERROR )
	{
		UsingPlayerId playerId(mPlayerId);
		if(mAsyncTuneEnabled)
		{
			(void)mScheduler.ScheduleTask(AsyncTaskObj([position](void *data)
													   {
				PlayerInstanceAAMP *instance = static_cast<PlayerInstanceAAMP *>(data);
				instance->PauseAtInternal(position);
			}, (void *) this,__FUNCTION__));
		}
		else
		{
			PauseAtInternal(position);
		}
	}
}

void PlayerInstanceAAMP::PauseAtInternal(double position)
{
	AAMPLOG_WARN("PLAYER[%d] aamp_PauseAt position=%f", mPlayerId, position);
	StopPausePositionMonitoring("PauseAt() called");

	if (position >= 0)
	{
		if (!mSinkPaused.load())
		{
			StartPausePositionMonitoring(static_cast<long long>(position * 1000));
		}
		else
		{
			AAMPLOG_WARN("PauseAt called when already paused");
		}
	}
}

static gboolean SeekAfterPrepared(gpointer ptr)
{
	PrivateInstanceAAMP* aamp = (PrivateInstanceAAMP*) ptr;
	bool sentSpeedChangedEv = false;
	bool isSeekToLiveOrEnd = false;
	TuneType tuneType = eTUNETYPE_SEEK;
	AAMPPlayerState state = aamp->GetState();
	if( state == eSTATE_ERROR)
	{
		AAMPLOG_WARN("operation is not allowed when player in eSTATE_ERROR state !");\
		return false;
	}
	if (AAMP_SEEK_TO_LIVE_POSITION == aamp->seek_pos_seconds )
	{
		isSeekToLiveOrEnd = true;
	}

	AAMPLOG_WARN("aamp_Seek(%f) and seekToLiveOrEnd(%d)", aamp->seek_pos_seconds, isSeekToLiveOrEnd);

	if (isSeekToLiveOrEnd)
	{
		if (aamp->IsLive())
		{
			tuneType = eTUNETYPE_SEEKTOLIVE;
		}
		else
		{
			tuneType = eTUNETYPE_SEEKTOEND;
		}
	}

	if (aamp->IsLive() && aamp->mpStreamAbstractionAAMP && aamp->mpStreamAbstractionAAMP->IsStreamerAtLivePoint(aamp->seek_pos_seconds))
	{
		double currPositionSecs = aamp->GetPositionSeconds();
		if ((tuneType == eTUNETYPE_SEEKTOLIVE) || (aamp->seek_pos_seconds >= currPositionSecs))
		{
			AAMPLOG_WARN("Already at live point, skipping operation since requested position(%f) >= currPosition(%f) or seekToLive(%d)", aamp->seek_pos_seconds, currPositionSecs, isSeekToLiveOrEnd);
			aamp->NotifyOnEnteringLive();
			return false;
		}
	}

	if ((aamp->mbPlayEnabled) && aamp->mSinkPaused.load())
	{
		// resume downloads and clear paused flag for foreground instance. state change will be done
		// on streamSink configuration.
		AAMPLOG_WARN("paused state, so resume downloads");
		aamp->mSinkPaused = false;
		aamp->ResumeDownloads();
		sentSpeedChangedEv = true;
	}

	if (tuneType == eTUNETYPE_SEEK)
	{
		AAMPLOG_WARN("tune type is SEEK");
	}
	if (aamp->rate != AAMP_NORMAL_PLAY_RATE)
	{
		aamp->ArmDeferredSpeedChangedEvent(false);
		aamp->rate = AAMP_NORMAL_PLAY_RATE;
		sentSpeedChangedEv = true;
	}
	if (aamp->mpStreamAbstractionAAMP)
	{ // for seek while streaming

		 /* PositionMillisecondLock is intended to ensure both state and seek_pos_seconds (in TuneHelper)
		 * are updated before GetPositionMilliseconds() can be used*/
		auto PositionMillisecondLocked = aamp->LockGetPositionMilliseconds();
		aamp->SetState(eSTATE_SEEKING);
		/* Clear setting playerrate flag */
		aamp->mSetPlayerRateAfterFirstframe=false;
		{
			std::lock_guard<std::recursive_mutex> lock(aamp->GetStreamLock());
			aamp->TuneHelper(tuneType);
		}
		if(PositionMillisecondLocked)
		{
			aamp->UnlockGetPositionMilliseconds();
		}
		if (sentSpeedChangedEv)
		{
			aamp->NotifySpeedChanged(aamp->rate, false);
		}
	}
	return false;  // G_SOURCE_REMOVE = false , G_SOURCE_CONTINUE = true
}


void PlayerInstanceAAMP::Seek(double secondsRelativeToTuneTime, bool keepPaused)
{
	UsingPlayerId playerId(mPlayerId);
	AAMPPlayerState state = PrivateInstanceAAMP::GetState();
	if(mAsyncTuneEnabled && state != eSTATE_IDLE && state != eSTATE_RELEASED)
	{
		mScheduler.ScheduleTask(AsyncTaskObj([secondsRelativeToTuneTime,keepPaused](void *data)
				{
					PlayerInstanceAAMP *instance = static_cast<PlayerInstanceAAMP *>(data);
					instance->SeekInternal(secondsRelativeToTuneTime,keepPaused);
				}, (void *) this,__FUNCTION__));
	}
	else
	{
		SeekInternal(secondsRelativeToTuneTime,keepPaused);
	}
}


void PlayerInstanceAAMP::SeekInternal(double secondsRelativeToTuneTime, bool keepPaused)
{
	bool sentSpeedChangedEv = false;
	bool isSeekToLiveOrEnd = false;
	TuneType tuneType = eTUNETYPE_SEEK;
	AAMPPlayerState state = GetState();
	StopPausePositionMonitoring("Seek() called");

	if ((mMediaFormat == eMEDIAFORMAT_HLS || mMediaFormat == eMEDIAFORMAT_HLS_MP4) && (eSTATE_INITIALIZING == state)  && mpStreamAbstractionAAMP)
	{
		AAMPLOG_WARN("aamp_Seek(%f) at the middle of tune, no fragments downloaded yet.state(%d), keep paused(%d)", secondsRelativeToTuneTime, state, keepPaused);
		mpStreamAbstractionAAMP->SeekPosUpdate(secondsRelativeToTuneTime);
		SETCONFIGVALUE_PRIV(AAMP_TUNE_SETTING,eAAMPConfig_PlaybackOffset,secondsRelativeToTuneTime);
	}
	else if (eSTATE_INITIALIZED == state || eSTATE_PREPARING == state)
	{
		AAMPLOG_WARN("aamp_Seek(%f) will be called after preparing the content.state(%d), keep paused(%d)", secondsRelativeToTuneTime, state, keepPaused);
		seek_pos_seconds = secondsRelativeToTuneTime ;
		SETCONFIGVALUE_PRIV(AAMP_TUNE_SETTING,eAAMPConfig_PlaybackOffset,secondsRelativeToTuneTime);
		g_idle_add(SeekAfterPrepared, (gpointer)static_cast<PrivateInstanceAAMP *>(this));
	}
	else
	{
		if (secondsRelativeToTuneTime == AAMP_SEEK_TO_LIVE_POSITION)
		{
			isSeekToLiveOrEnd = true;
		}
		//This is workaround for partner app that is sometimes passing negative value for seek position,
		//when trying to seek to beginning of VOD content. Default aamp behavior has been to treat seek(-1) as a seek to live.
		//We have an explicit seek to live api that should be instead used.

		if(!PrivateInstanceAAMP::IsLive() && mMediaFormat != eMEDIAFORMAT_DASH && secondsRelativeToTuneTime < 0)
		{
			AAMPLOG_WARN("The seek value set to 0 because the seek value is negative");
			isSeekToLiveOrEnd = false;
			secondsRelativeToTuneTime = 0;
		}

		AAMPLOG_WARN("aamp_Seek(%f) and seekToLiveOrEnd(%d) state(%d), keep paused(%d)", secondsRelativeToTuneTime, isSeekToLiveOrEnd,state, keepPaused);

		if (isSeekToLiveOrEnd)
		{
			if (PrivateInstanceAAMP::IsLive())
			{
				tuneType = eTUNETYPE_SEEKTOLIVE;
			}
			else
			{
				// Rewind over AD using Seek(-1) is implemented only for DASH, so restoring old code for non DASH.
				if (mMediaFormat == eMEDIAFORMAT_DASH)
				{
					tuneType = eTUNETYPE_SEEKTOEND;
				}
				else
				{
					AAMPLOG_WARN("Not live, skipping seekToLive for MediaFormat %d", mMediaFormat);
					return;
				}
			}
		}

		if(ISCONFIGSET_PRIV(eAAMPConfig_UseAbsoluteTimeline) &&
		   (mProgressReportOffset > 0) &&
		   (eABSOLUTE_PROGRESS_WITHOUT_AVAILABILITY_START == GETCONFIGVALUE_PRIV(eAAMPConfig_PreferredAbsoluteProgressReporting)) &&
		   !isSeekToLiveOrEnd)
		{
			// Absolute timeline, but Preferred reporting is from availabilityStartTime
			// Culled seconds (tsbStart) is in epoch, so convert secondsRelativeToTuneTime to epoch number
			secondsRelativeToTuneTime += mProgressReportAvailabilityOffset;
			AAMPLOG_WARN("aamp_Seek position adjusted to absolute value: %lf", secondsRelativeToTuneTime);
		}
		else if ((!ISCONFIGSET_PRIV(eAAMPConfig_UseAbsoluteTimeline) || !IsLiveStream()) && mProgressReportOffset > 0)
		{
			// Relative reporting
			// Convert to epoch using offset for all VOD contents and live with relative positions
			secondsRelativeToTuneTime += mProgressReportOffset;
			AAMPLOG_WARN("aamp_Seek position adjusted to absolute value: %lf", secondsRelativeToTuneTime);
		}

		if(PrivateInstanceAAMP::IsLive() && mpStreamAbstractionAAMP)
		{
			//skip seektolive if already at livepoint and latency is within acceptable range
			//avoids hangup if user presses seektolive multiple times in quick succession
			if ((tuneType == eTUNETYPE_SEEKTOLIVE) && mpStreamAbstractionAAMP->mIsAtLivePoint && IsLocalAAMPTsb())
			{
				double endPos = culledSeconds+durationSeconds;			//calculate end position
				double currentLatency=endPos-GetPositionSeconds();					//calculate latency
				if(std::floor(currentLatency)<=GETCONFIGVALUE_PRIV(eAAMPConfig_LLMaxLatency))	//if floored latency value is within acceptable range skip seektolive
				{
					AAMPLOG_WARN("Skipping SeektoLive as already at livepoint and latency(%f)!!",currentLatency);
					NotifyOnEnteringLive();
					return;		//skip seektolive
				}
				else		//live latency is greater thus continue seektolive
				{
					AAMPLOG_WARN("SeektoLive as latency(%f) !!",currentLatency);
				}
			}
		}

		if (PrivateInstanceAAMP::IsLive() && mpStreamAbstractionAAMP && mpStreamAbstractionAAMP->IsStreamerAtLivePoint(secondsRelativeToTuneTime))
		{
			double currPositionSecs = GetPositionSeconds();

			if ((tuneType == eTUNETYPE_SEEKTOLIVE) || secondsRelativeToTuneTime >= currPositionSecs)
			{
				AAMPLOG_WARN("Already at live point, skipping operation since requested position(%f) >= currPosition(%f) or seekToLive(%d)", secondsRelativeToTuneTime, currPositionSecs, isSeekToLiveOrEnd);
				NotifyOnEnteringLive();
				return;
			}
		}

		bool seekWhilePause = false;
		// For autoplay false, mSinkPaused will be true, which denotes a non-playing state
		// as the GST pipeline is not yet created, avoid setting mSinkPaused to false here
		// which might mess up future SetRate call for BG->FG
		if (mbPlayEnabled && mSinkPaused.load())
		{

			if(keepPaused && mMediaFormat != eMEDIAFORMAT_PROGRESSIVE)
			{
				// Enable seek while paused if not Progressive stream
				seekWhilePause = true;
			}

			// Clear paused flag. state change will be done
			// on streamSink configuration.
			if (!seekWhilePause)
			{
				AAMPLOG_WARN("Clearing paused flag");
				mSinkPaused = false;
				sentSpeedChangedEv = true;
			}
			// Resume downloads
			AAMPLOG_INFO("Resuming downloads");
			ResumeDownloads();
		}

		// Add additional checks for BG playerInstance
		// If player is in background and only been in PREPARED state
		// and a seek is attempted to the same position it started, then ignore the seek
		if (!mbPlayEnabled && tuneType == eTUNETYPE_SEEK && state == eSTATE_PREPARED &&
			(GetPositionSeconds() == secondsRelativeToTuneTime))
		{
			AAMPLOG_WARN("Ignoring seek to same position as start position(%lf) for BG player", GetPositionSeconds());
			return;
		}
		/*
		 * PositionMillisecondLock is intended to ensure both state and seek_pos_seconds
		 * are updated before GetPositionMilliseconds() can be used*/
		auto PositionMillisecondLocked = LockGetPositionMilliseconds();

		if (tuneType == eTUNETYPE_SEEK)
		{
			SETCONFIGVALUE_PRIV(AAMP_TUNE_SETTING,eAAMPConfig_PlaybackOffset,secondsRelativeToTuneTime);
			seek_pos_seconds = secondsRelativeToTuneTime;
		}
		else if (tuneType == eTUNETYPE_SEEKTOEND)
		{
			SETCONFIGVALUE_PRIV(AAMP_TUNE_SETTING,eAAMPConfig_PlaybackOffset,-1);
			seek_pos_seconds = -1;
		}

		if (rate != AAMP_NORMAL_PLAY_RATE)
		{
			ArmDeferredSpeedChangedEvent(false);
			rate = AAMP_NORMAL_PLAY_RATE;
			sentSpeedChangedEv = true;
		}

		/**Set the flag true to indicate seeked **/
		mbSeeked = true;

		if (mpStreamAbstractionAAMP)
		{ // for seek while streaming
			SetState(eSTATE_SEEKING);
			if(PositionMillisecondLocked)
			{
				UnlockGetPositionMilliseconds();
			}
			/* Clear setting playerrate flag */
			mSetPlayerRateAfterFirstframe=false;
			{
				std::lock_guard<std::recursive_mutex> lock(GetStreamLock());
				TuneHelper(tuneType, seekWhilePause);
			}
			if (sentSpeedChangedEv && (!seekWhilePause) )
			{
				NotifySpeedChanged(rate, false);
			}
		}
		else if(PositionMillisecondLocked)
		{
			UnlockGetPositionMilliseconds();
		}
		if (mbPlayEnabled)
		{
			// Clear seeked flag for FG instance after SEEK
			mbSeeked = false;
		}
	}
}

void PlayerInstanceAAMP::SeekToLive(bool keepPaused)
{
	UsingPlayerId playerId(mPlayerId);
	if(mAsyncTuneEnabled)
	{

		mScheduler.ScheduleTask(AsyncTaskObj([keepPaused](void *data)
				{
					PlayerInstanceAAMP *instance = static_cast<PlayerInstanceAAMP *>(data);
					instance->SeekInternal(AAMP_SEEK_TO_LIVE_POSITION, keepPaused);
				}, (void *) this,__FUNCTION__));
	}
	else
	{
		SeekInternal(AAMP_SEEK_TO_LIVE_POSITION, keepPaused);
	}
}

void PlayerInstanceAAMP::SetSlowMotionPlayRate( float rate )
{
	UsingPlayerId playerId(mPlayerId);
	AAMPPlayerState state = GetState();
	AAMPLOG_WARN("SetSlowMotionPlay(%f)", rate );

	if (mpStreamAbstractionAAMP)
	{
		if (mbPlayEnabled && mSinkPaused.load())
		{
			//Clear pause state flag & resume download
			mSinkPaused.store(false);
			ResumeDownloads();
		}

		if(AAMP_SLOWMOTION_RATE == rate)
		{
			mSetPlayerRateAfterFirstframe=true;
			playerrate=rate;
		}
		AAMPLOG_WARN("SetSlowMotionPlay(%f) %lf", rate, seek_pos_seconds );
		ArmDeferredSpeedChangedEvent(false);
		{
			std::lock_guard<std::recursive_mutex> lock(GetStreamLock());
			TeardownStream(false);
			this->rate = AAMP_NORMAL_PLAY_RATE;
			TuneHelper(eTUNETYPE_SEEK);
		}
	}
	else
	{
		AAMPLOG_WARN("SetSlowMotionPlay rate[%f] - mpStreamAbstractionAAMP[%p] state[%d]", this->rate, mpStreamAbstractionAAMP, state);
	}
}

void PlayerInstanceAAMP::SetRateAndSeek(int rate, double secondsRelativeToTuneTime)
{
	UsingPlayerId playerId(mPlayerId);
	AAMPPlayerState state = GetState();
	TuneType tuneType = eTUNETYPE_SEEK;
	AAMPLOG_WARN("aamp_SetRateAndSeek(%d)(%f)", rate, secondsRelativeToTuneTime);

	//convert the incoming rates into acceptable rates
	if(ISCONFIGSET_PRIV(eAAMPConfig_RepairIframes))
	{
		AAMPLOG_WARN("mRepairIframes is true, setting actual rate %f for the received rate %d", getWorkingTrickplayRate(rate), rate);
		rate = getWorkingTrickplayRate(rate);
	}

	if (secondsRelativeToTuneTime == AAMP_SEEK_TO_LIVE_POSITION)
	{
		if (PrivateInstanceAAMP::IsLive())
		{
			tuneType = eTUNETYPE_SEEKTOLIVE;
		}
		else
		{
			tuneType = eTUNETYPE_SEEKTOEND;
		}
	}

	if (mpStreamAbstractionAAMP)
	{
		if (RejectUnsupportedTrickplayRate(static_cast<float>(rate)))
		{
			return;
		}
		/* Clear setting playerrate flag */
		mSetPlayerRateAfterFirstframe=false;
		ArmDeferredSpeedChangedEvent(false);
		{
			std::lock_guard<std::recursive_mutex> lock(GetStreamLock());
			TeardownStream(false);
			seek_pos_seconds = secondsRelativeToTuneTime;
			this->rate = rate;
			TuneHelper(tuneType);
		}
		if(rate == 0)
		{
			if (!mSinkPaused.load())
			{
				AAMPLOG_WARN("Pausing Playback at Position '%lld'.", GetPositionMilliseconds());
				mpStreamAbstractionAAMP->NotifyPlaybackPaused(true);
				StopDownloads();
				StreamSink *sink = AampStreamSinkManager::GetInstance().GetStreamSink(this);
				if (sink)
				{
					(void)sink->Pause(true, false);
				}
				mSinkPaused = true;
			}
		}
	}
	else
	{
		AAMPLOG_WARN("aamp_SetRateAndSeek rate[%f] - mpStreamAbstractionAAMP[%p] state[%d]", this->rate, mpStreamAbstractionAAMP, state);
	}
}

void PlayerInstanceAAMP::SetVideoRectangle(int x, int y, int w, int h)
{
	UsingPlayerId playerId(mPlayerId);
	PrivateInstanceAAMP::SetVideoRectangle(x, y, w, h);
}

void PlayerInstanceAAMP::SetVideoZoom(VideoZoomMode zoom)
{
	UsingPlayerId playerId(mPlayerId);
	zoom_mode = zoom;
	{
		std::lock_guard<std::recursive_mutex> lock(GetStreamLock());
		if (mpStreamAbstractionAAMP )
		{
			PrivateInstanceAAMP::SetVideoZoom(zoom);
		}
		else
		{
			AAMPLOG_WARN("Player is in state (eSTATE_IDLE), value has been cached");
		}
	}
}

void PlayerInstanceAAMP::SetVideoMute(bool muted)
{
	AAMPLOG_MIL("mute %s", muted?"true":"false");
	PrivateInstanceAAMP::SetVideoMute(muted);
}

void PlayerInstanceAAMP::SetSubtitleMute(bool muted)
{
	AAMPLOG_MIL("mute %s", muted?"true":"false");
	SetCCStatusSetByApp();
	PrivateInstanceAAMP::SetSubtitleMute(muted);
}

void PlayerInstanceAAMP::SetAudioVolume(int volume)
{
	UsingPlayerId playerId(mPlayerId);
	AAMPLOG_WARN(" volume == %d", volume);
	if (volume < AAMP_MINIMUM_AUDIO_LEVEL || volume > AAMP_MAXIMUM_AUDIO_LEVEL)
	{
		AAMPLOG_WARN("Audio level (%d) is outside the range supported.. discarding it..",
					 volume);
	}
	audio_volume = volume;
	if (mpStreamAbstractionAAMP)
	{
		PrivateInstanceAAMP::SetAudioVolume(volume);
	}
	else
	{
		AAMPLOG_WARN("Player is in state eSTATE_IDLE, value has been cached");
	}
}

void PlayerInstanceAAMP::SetLanguage(const char* language)
{
	UsingPlayerId playerId(mPlayerId);
	AAMPPlayerState state = PrivateInstanceAAMP::GetState();
	if (mAsyncTuneEnabled && state != eSTATE_IDLE && state != eSTATE_RELEASED)
	{
		std::string sLanguage = std::string(language);
		mScheduler.ScheduleTask(AsyncTaskObj(
											 [sLanguage](void *data)
											 {
												 PlayerInstanceAAMP *instance = static_cast<PlayerInstanceAAMP *>(data);
												 instance->SetPreferredLanguages(sLanguage.c_str());
											 }, (void *) this,__FUNCTION__));
	}
	else
	{
		SetPreferredLanguages(language);
	}
}

void PlayerInstanceAAMP::SetSubscribedTags(std::vector<std::string> subscribedTags)
{
	UsingPlayerId playerId(mPlayerId);
	this->subscribedTags = subscribedTags;

	for (int i=0; i < this->subscribedTags.size(); i++) {
		AAMPLOG_WARN("    subscribedTags[%d] = '%s'", i, subscribedTags.at(i).data());
	}
}

void PlayerInstanceAAMP::SubscribeResponseHeaders(std::vector<std::string> responseHeaders)
{
	UsingPlayerId playerId(mPlayerId);
	manifestHeadersNeeded  = responseHeaders;

	for (int header=0; header < responseHeaders.size(); header++) {
		AAMPLOG_INFO("    responseHeaders[%d] = '%s'", header, responseHeaders.at(header).data());
	}
}

void PlayerInstanceAAMP::AddEventListener(AAMPEventType eventType, std::shared_ptr<EventListener> eventListener)
{
	PrivateInstanceAAMP::AddEventListener(eventType, eventListener);
}

void PlayerInstanceAAMP::AddEventListener(AAMPEventType eventType, EventListener* eventListener)
{
	std::shared_ptr<EventListener> sharedListener(eventListener, [](EventListener* ptr) { /* do nothing, non-owning */ });
	PrivateInstanceAAMP::AddEventListener(eventType, sharedListener);
}

void PlayerInstanceAAMP::RemoveEventListener(AAMPEventType eventType, std::shared_ptr<EventListener> eventListener)
{
	PrivateInstanceAAMP::RemoveEventListener(eventType, eventListener);
}

void PlayerInstanceAAMP::RemoveEventListener(AAMPEventType eventType, EventListener* eventListener)
{
	std::shared_ptr<EventListener> sharedListener(eventListener, [](EventListener* ptr) { /* do nothing, non-owning */ });
	PrivateInstanceAAMP::RemoveEventListener(eventType, sharedListener);
}

bool PlayerInstanceAAMP::IsLive()
{
	bool isLive = false;
	isLive = PrivateInstanceAAMP::IsLive();

	return isLive;
}
bool PlayerInstanceAAMP::IsJsInfoLoggingEnabled(void)

 {
	 return  ISCONFIGSET_PRIV(eAAMPConfig_JsInfoLogging);
 }

std::string PlayerInstanceAAMP::GetAudioLanguage(void)
{
	static char lang[MAX_LANGUAGE_TAG_LENGTH];
	lang[0] = 0;
	if(mpStreamAbstractionAAMP)
	{
		int trackIndex = GetAudioTrack();
		if( trackIndex>=0 )
		{
			std::vector<AudioTrackInfo> trackInfo = mpStreamAbstractionAAMP->GetAvailableAudioTracks();
			if (!trackInfo.empty())
			{
				strncpy(lang, trackInfo[trackIndex].language.c_str(), sizeof(lang));
				lang[sizeof(lang)-1] = '\0';  //CID:173324 - Buffer size warning
			}
		}
	}
	return lang;
}

const char * PlayerInstanceAAMP::GetCurrentAudioLanguage(void)
{
	static std::string temp = GetAudioLanguage();
	return temp.c_str();
}

std::string PlayerInstanceAAMP::GetDRM(void)
{
	std::string ret;
	{
		DrmHelperPtr helper = GetCurrentDRM();
		if (helper)
		{
			ret = helper->friendlyName();
		}
		else
		{
			ret = "NONE";
		}
	}
	return ret;
}

void PlayerInstanceAAMP::AddPageHeaders(std::map<std::string, std::string> pageHeaders)
{
	if( ISCONFIGSET_PRIV(eAAMPConfig_AllowPageHeaders))
	{
		UsingPlayerId playerId(mPlayerId);
		for(auto &header : pageHeaders)
		{
			AAMPLOG_INFO("PrivateInstanceAAMP: applying the http header key: %s, value: %s", header.first.c_str(), header.second.c_str());
			PrivateInstanceAAMP::AddCustomHTTPHeader(header.first, std::vector<std::string>{header.second}, false);
		}
	}
}

void PlayerInstanceAAMP::AddCustomHTTPHeader(std::string headerName, std::vector<std::string> headerValue, bool isLicenseHeader)
{
	UsingPlayerId playerId(mPlayerId);
	PrivateInstanceAAMP::AddCustomHTTPHeader(std::move(headerName), std::move(headerValue), isLicenseHeader);
}

void PlayerInstanceAAMP::SetLicenseServerURL(const char *url, DRMSystems type)
{
	UsingPlayerId playerId(mPlayerId);
	switch( type )
	{
		case eDRM_PlayReady:
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_PRLicenseServerUrl,std::string(url));
			break;
		case eDRM_WideVine:
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_WVLicenseServerUrl,std::string(url));
			break;
		case eDRM_ClearKey:
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_CKLicenseServerUrl,std::string(url));
			break;
		case eDRM_MAX_DRMSystems:
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_LicenseServerUrl,std::string(url));
			break;
		default:
			AAMPLOG_ERR("PlayerInstanceAAMP:: invalid drm type(%d) received.", type);
			break;
	}
}

void PlayerInstanceAAMP::SetAnonymousRequest(bool isAnonymous)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_AnonymousLicenseRequest,isAnonymous);
}

void PlayerInstanceAAMP::SetAvgBWForABR(bool useAvgBW)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_AvgBWForABR,useAvgBW);
}

void PlayerInstanceAAMP::SetPreCacheTimeWindow(int nTimeWindow)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_PreCachePlaylistTime,nTimeWindow);
}

void PlayerInstanceAAMP::SetVODTrickplayFPS(int vodTrickplayFPS)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_VODTrickPlayFPS,vodTrickplayFPS);
}

void PlayerInstanceAAMP::SetLinearTrickplayFPS(int linearTrickplayFPS)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_LinearTrickPlayFPS,linearTrickplayFPS);
}

void PlayerInstanceAAMP::SetLiveOffset(double liveoffset)
{
	SetLiveOffsetAppRequest(true);
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_LiveOffset, liveoffset);
}

void PlayerInstanceAAMP::SetLiveOffset4K(double liveoffset)
{
	SetLiveOffsetAppRequest(true);
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_LiveOffset4K, liveoffset);
}

void PlayerInstanceAAMP::SetStallErrorCode(int errorCode)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_StallErrorCode,errorCode);
}

void PlayerInstanceAAMP::SetStallTimeout(int timeoutMS)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_StallTimeoutMS,timeoutMS);
}

void PlayerInstanceAAMP::SetReportInterval(int reportIntervalMs)
{
	if(reportIntervalMs > 0)
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_ReportProgressInterval,reportIntervalMs/1000.0);
	}
}

void PlayerInstanceAAMP::SetInitFragTimeoutRetryCount(int count)
{
	if(count >= 0)
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_InitFragmentRetryCount,count);
	}
}

double PlayerInstanceAAMP::GetPlaybackPosition()
{
	double ret = 0;
	ret = GetPositionSeconds();
	if ((!ISCONFIGSET_PRIV(eAAMPConfig_UseAbsoluteTimeline) || !IsLiveStream()) && mProgressReportOffset > 0)
	{
		// Adjust progress positions for VOD, Linear without absolute timeline
		ret -= mProgressReportOffset;
	}
	else if(ISCONFIGSET_PRIV(eAAMPConfig_UseAbsoluteTimeline) &&
			mProgressReportOffset > 0 && IsLiveStream() &&
			eABSOLUTE_PROGRESS_WITHOUT_AVAILABILITY_START == GETCONFIGVALUE_PRIV(eAAMPConfig_PreferredAbsoluteProgressReporting))
	{
		// Adjust progress positions for linear stream with absolute timeline config from AST
		ret -= mProgressReportAvailabilityOffset;
	}

	return ret;
}

double PlayerInstanceAAMP::GetPlaybackDuration()
{
	double ret = 0;
	//ERROR_OR_IDLE_STATE_CHECK_VAL(0.00);
	ret = GetDurationMs() / 1000.00;

	return ret;
}


int PlayerInstanceAAMP::GetId(void)
{
	int iPlayerId = -1;
	iPlayerId = mPlayerId;

	return iPlayerId;
}

void PlayerInstanceAAMP::SetId(int iPlayerId)
{
	mPlayerId = iPlayerId;
}

AAMPPlayerState PlayerInstanceAAMP::GetState(void)
{
	AAMPPlayerState currentState = eSTATE_RELEASED;
	try
	{
		std::lock_guard<std::mutex> lock (mPrvAampMtx);
		if(mReleased)
		{
			throw std::invalid_argument("NULL reference");
		}
		currentState = PrivateInstanceAAMP::GetState();
	}
	catch (std::exception &e)
	{
		AAMPLOG_WARN("Invalid access to the instance of PrivateInstanceAAMP (%s), returning %s as current state",  e.what(),"eSTATE_RELEASED");
	}
	return currentState;
}

BitsPerSecond PlayerInstanceAAMP::GetVideoBitrate(void)
{
	BitsPerSecond bitrate = 0;
	{
		std::lock_guard<std::recursive_mutex> lock(GetStreamLock());
		if (mpStreamAbstractionAAMP)
		{
			bitrate = mpStreamAbstractionAAMP->GetVideoBitrate();
		}
	}
	return bitrate;
}

void PlayerInstanceAAMP::SetVideoBitrate(BitsPerSecond bitrate)
{
	UsingPlayerId playerId(mPlayerId);
	if (bitrate != 0)
	{
		// Single bitrate profile selection , with abr disabled
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_EnableABR,false);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DefaultBitrate,(int)bitrate);
	}
	else
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_EnableABR,true);
		int gpDefaultBitRate = gpGlobalConfig->GetConfigValue( eAAMPConfig_DefaultBitrate);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DefaultBitrate,gpDefaultBitRate);
		AAMPLOG_WARN("Resetting default bitrate to  %d", gpDefaultBitRate);
	}
}

BitsPerSecond PlayerInstanceAAMP::GetAudioBitrate(void)
{
	//ERROR_OR_IDLE_STATE_CHECK_VAL(0);
	BitsPerSecond bitrate = 0;
	{
		std::lock_guard<std::recursive_mutex> lock(GetStreamLock());
		if (mpStreamAbstractionAAMP)
		{
			bitrate = mpStreamAbstractionAAMP->GetAudioBitrate();
		}
	}
	return bitrate;
}

void PlayerInstanceAAMP::SetAudioBitrate(BitsPerSecond bitrate)
{
	//no-op for now
}

int PlayerInstanceAAMP::GetVideoZoom(void)
{
	int ret = 0;
	ret = zoom_mode;

	return ret;
}

bool PlayerInstanceAAMP::GetVideoMute(void)
{
	bool ret = false;
	ret = video_muted;

	return ret;
}

int PlayerInstanceAAMP::GetAudioVolume(void)
{
	int ret = 0;
	{
		UsingPlayerId playerId(mPlayerId);
		AAMPPlayerState state = GetState();
		if (eSTATE_IDLE == state)
		{
			AAMPLOG_WARN(" GetAudioVolume is returning cached value since player is at %s",
						 "eSTATE_IDLE");
		}
		ret = audio_volume;
	}
	return ret;
}

int PlayerInstanceAAMP::GetPlaybackRate(void)
{
	int ret = 0;
	if( !mSinkPaused.load() )
	{
		ret = rate;
	}
	return ret;
}

std::vector<BitsPerSecond> PlayerInstanceAAMP::GetVideoBitrates(void)
{
	//ERROR_OR_IDLE_STATE_CHECK_VAL(std::vector<BitsPerSecond>());
	std::vector<BitsPerSecond> bitrates;
	{
		UsingPlayerId playerId(mPlayerId);
		std::lock_guard<std::recursive_mutex> lock(GetStreamLock());
		if (mpStreamAbstractionAAMP)
		{
			bitrates = mpStreamAbstractionAAMP->GetVideoBitrates();
		}
	}
	return bitrates;
}

std::string PlayerInstanceAAMP::GetManifest(void)
{
	std::string ret;
	{
		UsingPlayerId playerId(mPlayerId);
		AAMPPlayerState state = PrivateInstanceAAMP::GetState();
		switch( state )
		{
			case eSTATE_ERROR:
			case eSTATE_IDLE:
			case eSTATE_RELEASED:
			case eSTATE_STOPPED:
				AAMPLOG_WARN( "PlayerState=%d",state );
				break;
			default:
				if( mMediaFormat == eMEDIAFORMAT_DASH)
				{
					GetLastDownloadedManifest(ret);
					AAMPLOG_INFO("PlayerInstanceAAMP: Retrieved manifest [len:%zu]",ret.length());
				}
				else
				{
					AAMPLOG_WARN( "mediaFormat=%d", mMediaFormat );
				}
				break;
		}
	}
	return ret;
}

std::vector<BitsPerSecond> PlayerInstanceAAMP::GetAudioBitrates(void)
{
	//ERROR_OR_IDLE_STATE_CHECK_VAL(std::vector<BitsPerSecond>());
	std::vector<BitsPerSecond> bitrates;
	{
		UsingPlayerId playerId(mPlayerId);
		std::lock_guard<std::recursive_mutex> lock(GetStreamLock());
		if (mpStreamAbstractionAAMP)
		{
			bitrates = mpStreamAbstractionAAMP->GetAudioBitrates();
		}
	}
	return bitrates;
}

void PlayerInstanceAAMP::SetInitialBitrate(BitsPerSecond bitrate)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DefaultBitrate,(int)bitrate);
}

BitsPerSecond PlayerInstanceAAMP::GetInitialBitrate(void)
{
	return GETCONFIGVALUE_PRIV(eAAMPConfig_DefaultBitrate);
}

void PlayerInstanceAAMP::SetInitialBitrate4K(BitsPerSecond bitrate4K)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DefaultBitrate4K,(int)bitrate4K);
}

BitsPerSecond PlayerInstanceAAMP::GetInitialBitrate4k(void)
{
	return GETCONFIGVALUE_PRIV(eAAMPConfig_DefaultBitrate4K);
}

void PlayerInstanceAAMP::SetNetworkTimeout(double timeout)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_NetworkTimeout,timeout);
}

void PlayerInstanceAAMP::SetManifestTimeout(double timeout)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_ManifestTimeout,timeout);
}

void PlayerInstanceAAMP::SetPlaylistTimeout(double timeout)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_PlaylistTimeout,timeout);
}

void PlayerInstanceAAMP::SetDownloadBufferSize(int bufferSize)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_MaxFragmentCached,bufferSize);
}

void PlayerInstanceAAMP::SetPreferredDRM(DRMSystems drmType)
{
	if(drmType != eDRM_NONE)
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_PreferredDRM,(int)drmType);
		isPreferredDRMConfigured = true;
	}
	else
	{
		isPreferredDRMConfigured = false;
	}
}

void PlayerInstanceAAMP::SetStereoOnlyPlayback(bool bValue)
{
	if(bValue)
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DisableEC3,true);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DisableAC3,true);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DisableAC4,true);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DisableATMOS,true);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_StereoOnly,true);
	}
	else
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DisableEC3,false);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DisableAC3,false);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DisableAC4,false);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DisableATMOS,false);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_StereoOnly,false);
	}
}

void PlayerInstanceAAMP::SetDisable4K(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_Disable4K,bValue);
}


void PlayerInstanceAAMP::SetBulkTimedMetaReport(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_BulkTimedMetaReport,bValue);
}

void PlayerInstanceAAMP::SetBulkTimedMetaReportLive(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_BulkTimedMetaReportLive,bValue);
}

void PlayerInstanceAAMP::SetRetuneForUnpairedDiscontinuity(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_RetuneForUnpairDiscontinuity,bValue);
}

void PlayerInstanceAAMP::SetRetuneForGSTInternalError(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_RetuneForGSTError,bValue);
}

void PlayerInstanceAAMP::SetNetworkProxy(const char * proxy)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_NetworkProxy ,(std::string)proxy);
}

void PlayerInstanceAAMP::SetLicenseReqProxy(const char * licenseProxy)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_LicenseProxy ,(std::string)licenseProxy);
}

void PlayerInstanceAAMP::SetDownloadStallTimeout(int stallTimeout)
{
	if( stallTimeout >= 0 )
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_CurlStallTimeout,stallTimeout);
	}
}

void PlayerInstanceAAMP::SetDownloadStartTimeout(int startTimeout)
{
	if( startTimeout >= 0 )
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_CurlDownloadStartTimeout,startTimeout);
	}
}

void PlayerInstanceAAMP::SetDownloadLowBWTimeout(int lowBWTimeout)
{
	if( lowBWTimeout >= 0 )
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_CurlDownloadLowBWTimeout,lowBWTimeout);
	}
}

void PlayerInstanceAAMP::SetPreferredSubtitleLanguage(const char* language)
{
	UsingPlayerId playerId(mPlayerId);
	AAMPPlayerState state = GetState();
	AAMPLOG_WARN("PlayerInstanceAAMP::(%s)->(%s)",  mSubLanguage.c_str(), language);

	//Compare it with the first element and update it to the new preferred language if they don't match.
	if(1 == preferredSubtitleLanguageVctr.size() && preferredSubtitleLanguageVctr.front() == language )
	{
		return;
	}

	if (state == eSTATE_IDLE || state == eSTATE_RELEASED)
	{
		AAMPLOG_WARN("PlayerInstanceAAMP:: \"%s\" language set prior to tune start",  language);
	}
	else
	{
		AAMPLOG_WARN("PlayerInstanceAAMP:: \"%s\" language set - will take effect on next tune", language);
	}
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_SubTitleLanguage,(std::string)language);
}

void PlayerInstanceAAMP::SetWesterosSinkConfig(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_UseWesterosSink,bValue);
}

void PlayerInstanceAAMP::SetLicenseCaching(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_SetLicenseCaching,bValue);
}

void PlayerInstanceAAMP::SetOutputResolutionCheck(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_LimitResolution,bValue);
}

void PlayerInstanceAAMP::SetMatchingBaseUrlConfig(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_MatchBaseUrl,bValue);
}

void PlayerInstanceAAMP::SetNewABRConfig(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_ABRBufferCheckEnabled,bValue);
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_NewDiscontinuity,bValue);
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_HLSAVTrackSyncUsingStartTime,bValue);
}

void PlayerInstanceAAMP::SetPropagateUriParameters(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_PropagateURIParam,bValue);
}

void PlayerInstanceAAMP::ApplyArtificialDownloadDelay(unsigned int DownloadDelayInMs)
{
	if( DownloadDelayInMs <= MAX_DOWNLOAD_DELAY_LIMIT_MS )
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_DownloadDelay,(int)DownloadDelayInMs);
	}
}

void PlayerInstanceAAMP::SetSslVerifyPeerConfig(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_SslVerifyPeer,bValue);
}


void PlayerInstanceAAMP::SetAudioTrack(std::string language, std::string rendition, std::string type, std::string codec, unsigned int channel, std::string label)
{
	UsingPlayerId playerId(mPlayerId);

	if (mAsyncTuneEnabled)
	{
		mScheduler.ScheduleTask(AsyncTaskObj(
					[language, rendition, type, codec, channel, label](void *data)
					{
						PlayerInstanceAAMP *instance = static_cast<PlayerInstanceAAMP *>(data);
						instance->SetAudioTrackInternal(language,rendition,type,codec,channel, label);
					}, (void *) this,__FUNCTION__));
	}
	else
	{
		SetAudioTrackInternal(std::move(language), std::move(rendition), std::move(type), std::move(codec), channel, std::move(label));
	}
}

void PlayerInstanceAAMP::SetAudioOnlyPlayback(bool audioOnlyPlayback)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING, eAAMPConfig_AudioOnlyPlayback, audioOnlyPlayback);
}

void PlayerInstanceAAMP::SetAudioTrackInternal(std::string language,  std::string rendition, std::string type, std::string codec, unsigned int channel, std::string label)
{
	mAudioTuple.clear();
	mAudioTuple.setAudioTrackTuple(language, rendition, codec, channel);
	/* Now we have an option to set language and rendition only*/
	SetPreferredLanguages( language.empty()?NULL:language.c_str(),
							rendition.empty()?NULL:rendition.c_str(),
							type.empty()?NULL:type.c_str(),
							codec.empty()?NULL:codec.c_str(),
							label.empty()?NULL:label.c_str());
}

void PlayerInstanceAAMP::SetPreferredCodec(const char *codecList)
{
	PrivateInstanceAAMP::SetPreferredLanguages(NULL, NULL, NULL, codecList, NULL, NULL);
}

void PlayerInstanceAAMP::SetPreferredLabels(const char *labelList)
{
	PrivateInstanceAAMP::SetPreferredLanguages(NULL, NULL, NULL, NULL, labelList, NULL);
}

void PlayerInstanceAAMP::SetPreferredRenditions(const char *renditionList)
{
	PrivateInstanceAAMP::SetPreferredLanguages(NULL, renditionList, NULL, NULL, NULL, NULL);
}

void PlayerInstanceAAMP::SetPreferredLanguages(const char *languageList, const char *preferredRendition, const char *preferredType, const char* codecList, const char* labelList, const Accessibility *accessibilityItem, const char *preferredName)
{
	PrivateInstanceAAMP::SetPreferredLanguages(languageList, preferredRendition, preferredType, codecList, labelList, accessibilityItem, preferredName);
}

std::string PlayerInstanceAAMP::GetPreferredLanguages()
{
	return preferredLanguagesString;
}

void PlayerInstanceAAMP::SetNewAdBreakerConfig(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_NewDiscontinuity,bValue);
	// Piggyback the PDT based processing for new Adbreaker processing.
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_HLSAVTrackSyncUsingStartTime,bValue);
}

void PlayerInstanceAAMP::SetBase64LicenseWrapping(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING, eAAMPConfig_Base64LicenseWrapping, bValue);
}

std::string PlayerInstanceAAMP::GetAvailableVideoTracks()
{
	std::string ret;
	//ERROR_OR_IDLE_STATE_CHECK_VAL(std::string());
	ret = PrivateInstanceAAMP::GetAvailableVideoTracks();

	return ret;
}

std::string PlayerInstanceAAMP::GetAvailableAudioTracks(bool allTrack)
{
	std::string ret;
	{
		AAMPPlayerState state = PrivateInstanceAAMP::GetState();
		if (state != eSTATE_IDLE && state != eSTATE_ERROR)
		{
			ret = PrivateInstanceAAMP::GetAvailableAudioTracks(allTrack);
		}
		else
		{
			AAMPLOG_WARN("operation is not allowed when player in %d state !", state);
		}
	}
	return ret;
}

std::string PlayerInstanceAAMP::GetAudioTrackInfo()
{
	std::string ret;
	//ERROR_OR_IDLE_STATE_CHECK_VAL(std::string());
	ret = PrivateInstanceAAMP::GetAudioTrackInfo();

	return ret;
}

std::string PlayerInstanceAAMP::GetTextTrackInfo()
{
	std::string ret;
	//ERROR_OR_IDLE_STATE_CHECK_VAL(std::string());
	ret = PrivateInstanceAAMP::GetTextTrackInfo();

	return ret;
}

std::string PlayerInstanceAAMP::GetAvailableTextTracks(bool allTrack)
{
	std::string ret;
	ret = PrivateInstanceAAMP::GetAvailableTextTracks(allTrack);

	return ret;
}

std::string PlayerInstanceAAMP::GetVideoRectangle()
{
	std::string ret;
	ret = PrivateInstanceAAMP::GetVideoRectangle();

	return ret;
}

void PlayerInstanceAAMP::SetNativeCCRendering(bool enable)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_NativeCCRendering,enable);
}

void PlayerInstanceAAMP::SetTuneEventConfig(int tuneEventType)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_TuneEventConfig,tuneEventType);
}

void PlayerInstanceAAMP::EnableVideoRectangle(bool rectProperty)
{
	if(!rectProperty)
	{
		if(ISCONFIGSET_PRIV(eAAMPConfig_UseWesterosSink))
		{
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_EnableRectPropertyCfg,false);
		}
		else
		{
			AAMPLOG_WARN("Skipping the configuration value[%d], since westerossink is disabled",  rectProperty);
		}
	}
	else
	{
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_EnableRectPropertyCfg,true);
	}
}

void PlayerInstanceAAMP::SetAudioTrack(int trackId)
{
	UsingPlayerId playerId(mPlayerId);
	if( mpStreamAbstractionAAMP)
	{
		std::vector<AudioTrackInfo> tracks = mpStreamAbstractionAAMP->GetAvailableAudioTracks();
		if (!tracks.empty() && (trackId >= 0 && trackId < tracks.size()))
		{
			if (mAsyncTuneEnabled)
			{
				mScheduler.ScheduleTask(AsyncTaskObj(
													 [tracks , trackId](void *data)
													 {
														 PlayerInstanceAAMP *instance = static_cast<PlayerInstanceAAMP *>(data);
														 instance->SetPreferredLanguages(tracks[trackId].language.c_str(), tracks[trackId].rendition.c_str(), tracks[trackId].accessibilityType.c_str(), tracks[trackId].codec.c_str(), tracks[trackId].label.c_str(), &tracks[trackId].accessibilityItem, tracks[trackId].name.c_str());
													 }, (void *) this,__FUNCTION__));
			}
			else
			{
				SetPreferredLanguages(tracks[trackId].language.c_str(), tracks[trackId].rendition.c_str(), tracks[trackId].accessibilityType.c_str(), tracks[trackId].codec.c_str(), tracks[trackId].label.c_str(), &tracks[trackId].accessibilityItem, tracks[trackId].name.c_str());
			}
		}
	}
}

int PlayerInstanceAAMP::GetAudioTrack()
{
	int ret = -1;
	ret = PrivateInstanceAAMP::GetAudioTrack();

	return ret;
}

void PlayerInstanceAAMP::SetTextTrack(int trackId, char *ccData)
{
	UsingPlayerId playerId(mPlayerId);
	if( mpStreamAbstractionAAMP)
	{
		std::vector<TextTrackInfo> tracks = mpStreamAbstractionAAMP->GetAvailableTextTracks();
		AAMPLOG_INFO("trackId: %d tracks size %zu", trackId, tracks.size());
		if (!tracks.empty() && (MUTE_SUBTITLES_TRACKID == trackId || (trackId >= 0 && trackId < tracks.size())))
		{
			if (mAsyncTuneEnabled)
			{
				mScheduler.ScheduleTask(AsyncTaskObj(
													 [trackId, ccData ](void *data)
													 {
														 PlayerInstanceAAMP *instance = static_cast<PlayerInstanceAAMP *>(data);
														 instance->SetTextTrackInternal(trackId, ccData);
													 }, (void *) this,__FUNCTION__));
			}
			else
			{
				SetTextTrackInternal(trackId, ccData);
			}
		}
		else
		{
			SetTextTrackInternal(trackId, ccData);
		}
	}
	else
	{
		AAMPLOG_ERR("null aamp or Stream Abstraction AAMP");
		if (ccData != NULL)
		{
			SAFE_DELETE_ARRAY(ccData);
			ccData = NULL;
		}
	}
}

void PlayerInstanceAAMP::SetTextTrackInternal(int trackId, char *data)
{
	if(mpStreamAbstractionAAMP)
	{
		PrivateInstanceAAMP::SetTextTrack(trackId, data);
	}
}


int PlayerInstanceAAMP::GetTextTrack()
{
	int ret = -1;
	//ERROR_OR_IDLE_STATE_CHECK_VAL(-1);
	ret = PrivateInstanceAAMP::GetTextTrack();

	return ret;
}

void PlayerInstanceAAMP::SetCCStatus(bool enabled)
{
	AAMPLOG_MIL("enabled %s", enabled?"true":"false");
	SetCCStatusSetByApp();
	PrivateInstanceAAMP::SetCCStatus(enabled);
}

std::string PlayerInstanceAAMP::GetTextStyle()
{
	std::string ret;
	ret = PrivateInstanceAAMP::GetTextStyle();

	return ret;
}

void PlayerInstanceAAMP::SetInitRampdownLimit(int limit)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_InitRampDownLimit,limit);
}

std::string PlayerInstanceAAMP::GetAvailableThumbnailTracks(void)
{
	std::string ret;
	//ERROR_OR_IDLE_STATE_CHECK_VAL(std::string());
	ret = GetThumbnailTracks();

	return ret;
}

bool PlayerInstanceAAMP::SetThumbnailTrack(int thumbIndex)
{
	bool ret = false;
	{
		UsingPlayerId playerId(mPlayerId);
		{
			std::lock_guard<std::recursive_mutex> lock(GetStreamLock());
			if(thumbIndex >= 0 && mpStreamAbstractionAAMP)
			{
				ret = mpStreamAbstractionAAMP->SetThumbnailTrack(thumbIndex);
			}
		}

		AAMPLOG_INFO(" SetThumbnailTrack [%d] result: %s", thumbIndex, (ret ? "success" : "fail"));
	}
	return ret;
}

std::string PlayerInstanceAAMP::GetThumbnails(double tStart, double tEnd)
{
	std::string ret;
	ret = PrivateInstanceAAMP::GetThumbnails(tStart, tEnd);

	return ret;
}

void PlayerInstanceAAMP::SetSessionToken(std::string sessionToken)
{
 // Stored as tune setting , this will get cleared after one tune session
	SETCONFIGVALUE_PRIV(AAMP_TUNE_SETTING,eAAMPConfig_AuthToken,sessionToken);
	mDynamicDrmDefaultconfig.authToken = std::move(sessionToken);
}

void PlayerInstanceAAMP::EnableSeekableRange(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_EnableSeekRange,bValue);
}

void PlayerInstanceAAMP::SetReportVideoPTS(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_ReportVideoPTS,bValue);
}

void PlayerInstanceAAMP::DisableContentRestrictions(long grace, long time, bool eventChange)
{
	PrivateInstanceAAMP::DisableContentRestrictions(grace, time, eventChange);
}

void PlayerInstanceAAMP::ManageAsyncTuneConfig(const char* mainManifestUrl)
{
	MediaFormat mFormat = eMEDIAFORMAT_UNKNOWN;
	mFormat = GetMediaFormatType(mainManifestUrl);
	if(mFormat == eMEDIAFORMAT_HDMI || mFormat == eMEDIAFORMAT_COMPOSITE || mFormat == eMEDIAFORMAT_OTA)
	{
		SetAsyncTuneConfig(false);
	}
}

void PlayerInstanceAAMP::SetAsyncTuneConfig(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_AsyncTune,bValue);
	// Start it for the playerinstance if default not started and App wants
	// Stop Async operation for the playerinstance if default started and App doesn't want
	AsyncStartStop();
}

void PlayerInstanceAAMP::AsyncStartStop()
{
	// Check if global configuration is set to false
	// Additional check added here, since this API can be called from jsbindings/native app
	mAsyncTuneEnabled = ISCONFIGSET_PRIV(eAAMPConfig_AsyncTune);
	if (mAsyncTuneEnabled && !mAsyncRunning)
	{
		AAMPLOG_WARN("Enable async tune operation!!" );
		mAsyncRunning = true;
		//mScheduler.StartScheduler();
		SetEventPriorityAsyncTune(true);
	}
	else if(!mAsyncTuneEnabled && mAsyncRunning)
	{
		AAMPLOG_WARN("Disable async tune operation!!");
		SetEventPriorityAsyncTune(false);
		//mScheduler.StopScheduler();
		mAsyncRunning = false;
	}
}

void PlayerInstanceAAMP::PersistBitRateOverSeek(bool bValue)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_PersistentBitRateOverSeek,bValue);
}


void PlayerInstanceAAMP::StopInternal(bool sendStateChangeEvent, bool forceCleanup)
{
	StopPausePositionMonitoring("Stop() called");
	AAMPPlayerState state = PrivateInstanceAAMP::GetState();
	if(!IsTuneCompleted())
	{
		TuneFail(true);
	}
	AAMPLOG_MIL("aamp_stop PlayerState=%d forceCleanup=%d", state, forceCleanup);
	
	// State change events won't be sent if sendStateChangeEvent is false.
	PrivateInstanceAAMP::Stop(sendStateChangeEvent);

	// Revert all custom specific setting, tune specific setting and stream specific setting , back to App/default setting
	mConfig->RestoreConfiguration(AAMP_CUSTOM_DEV_CFG_SETTING);
	mConfig->RestoreConfiguration(AAMP_TUNE_SETTING);
	mConfig->RestoreConfiguration(AAMP_STREAM_SETTING);
	mIsStream4K = false;
}

void PlayerInstanceAAMP::SetPausedBehavior(int behavior)
{
	UsingPlayerId playerId(mPlayerId);
	if(behavior >= 0 && behavior < ePAUSED_BEHAVIOR_MAX)
	{
		AAMPLOG_WARN("Player Paused behavior : %d", behavior);
		SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_LivePauseBehavior,behavior);
	}
}

void PlayerInstanceAAMP::SetUseAbsoluteTimeline(bool configState)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_UseAbsoluteTimeline,configState);
}

void PlayerInstanceAAMP::SetRepairIframes(bool configState)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_RepairIframes,configState);
}

bool PlayerInstanceAAMP::InitAAMPConfig(const char *jsonStr)
{
	bool retVal = false;
	cJSON *cfgdata = NULL;

	if(jsonStr && jsonStr[0] != '\0')
	{
		// Try parsing as JSON (only if it looks like JSON object/array)
		cfgdata = TryParseAsJson(jsonStr);

		if(cfgdata != NULL)
		{
			// Valid JSON object/array - process as JSON
			AAMPLOG_TRACE("Processing configuration as JSON");
			retVal = mConfig->ProcessConfigJson(cfgdata, AAMP_APPLICATION_SETTING);
		}
		else
		{
			// Not JSON object/array - process as config string
			AAMPLOG_TRACE("Processing configuration as config string: %s", jsonStr);
			std::string cfg(jsonStr);
			retVal = mConfig->ProcessConfigText(cfg, AAMP_APPLICATION_SETTING);
		}
	}

	// Common post-processing for both paths
	mConfig->DoCustomSetting(AAMP_APPLICATION_SETTING);
	if(GETCONFIGOWNER_PRIV(eAAMPConfig_AsyncTune) == AAMP_APPLICATION_SETTING)
	{
		AsyncStartStop();
	}

	if(GETCONFIGOWNER_PRIV(eAAMPConfig_MaxDASHDRMSessions) == AAMP_APPLICATION_SETTING)
	{
		UpdateMaxDRMSessions();
	}

	if(cfgdata != NULL)
	{
		cJSON *drmConfig = cJSON_GetObjectItem(cfgdata,"drmConfig");
		if(drmConfig)
		{
			std::string LicenseServerUrl = GETCONFIGVALUE_PRIV(eAAMPConfig_PRLicenseServerUrl);
			mDynamicDrmDefaultconfig.licenseEndPoint.insert(std::pair<std::string, std::string>("com.microsoft.playready", LicenseServerUrl.c_str()));
			LicenseServerUrl = GETCONFIGVALUE_PRIV(eAAMPConfig_WVLicenseServerUrl);
			mDynamicDrmDefaultconfig.licenseEndPoint.insert(std::pair<std::string, std::string>("com.widevine.alpha",LicenseServerUrl.c_str()));
			LicenseServerUrl = GETCONFIGVALUE_PRIV(eAAMPConfig_CKLicenseServerUrl);
			mDynamicDrmDefaultconfig.licenseEndPoint.insert(std::pair<std::string, std::string>("org.w3.clearkey",LicenseServerUrl.c_str()));
			std::string customData = GETCONFIGVALUE_PRIV(eAAMPConfig_CustomLicenseData);
			mDynamicDrmDefaultconfig.customData = std::move(customData);
		}
		cJSON_Delete(cfgdata);
	}

	if(NULL == curlhost[0] && mConfig->IsConfigSet(eAAMPConfig_EnableCurlStore))
	{
		for (int i = 0; i < eCURLINSTANCE_MAX; i++)
		{
			curlhost[i] = new eCurlHostMap();
		}
	}
	// also enable Ethan log redirection if Rialto is enabled using initconfig option.
	AampLogManager::enableEthanLogRedirection = UsingRialto();
	PlayerLogManager::SetLoggerInfo(AampLogManager::disableLogRedirection, AampLogManager::enableEthanLogRedirection, AampLogManager::aampLoglevel, AampLogManager::locked);

	// Reapply event profiling config to AampEventManager
	EnableEventProfiling();
	return retVal;
}

std::string PlayerInstanceAAMP::GetAAMPConfig()
{
	std::string jsonStr;
	mConfig->GetAampConfigJSONStr(jsonStr);
	return jsonStr;
}

void PlayerInstanceAAMP::SetLicenseCustomData(const char *customData)
{
    SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_CustomLicenseData,std::string(customData));
}

std::string PlayerInstanceAAMP::GetPlaybackStats()
{
	std::string stats;
	stats = PrivateInstanceAAMP::GetPlaybackStats();

	return stats;
}

void PlayerInstanceAAMP::ProcessContentProtectionDataConfig(const char *jsonbuffer)
{
	UsingPlayerId playerId(mPlayerId);
	AAMPLOG_INFO("ProcessContentProtectionDataConfig received DRM config data from app");
	//In case of tune failure, It is necessary to trigger the release of the mWaitForDynamicDRMToUpdate condition
	//wait before exiting the API.
	//Otherwise it may result in crash by the player attempting to access the cleared DRMSession after the timeout.
	//The timeout may happen in next tune.
	AAMPPlayerState state = GetState();
	if (eSTATE_ERROR == state)
	{
		ReleaseDynamicDRMToUpdateWait();
		return;
	}
	std::vector<uint8_t> tempKeyId;
	DynamicDrmInfo dynamicDrmCache;
	if(vDynamicDrmData.size()>9)
	{
		vDynamicDrmData.erase(vDynamicDrmData.begin());
	}
	int empty_config;
	cJSON *cfgdata = cJSON_Parse(jsonbuffer);
	empty_config = cJSON_GetArraySize(cfgdata);
	if(cfgdata)
	{
		cJSON *arrayItem = cJSON_GetObjectItem(cfgdata, "keyID" );
		if(arrayItem) {
			cJSON *iterator = NULL;
			cJSON_ArrayForEach(iterator, arrayItem) {
				if (cJSON_IsNumber(iterator)) {
					tempKeyId.push_back(iterator->valueint);
				}
			}
			dynamicDrmCache.keyID=tempKeyId;
		}
		else {
			AAMPLOG_WARN("Response message doesn't have keyID ignoring the message");
			ReleaseDynamicDRMToUpdateWait();
			return;
		}

		//Remove old config if response keyId already in cache
		int iter1 = 0;
		while (iter1 < vDynamicDrmData.size()) {
			DynamicDrmInfo dynamicDrmCache = vDynamicDrmData.at(iter1);
			if(tempKeyId == dynamicDrmCache.keyID) {
				AAMPLOG_WARN("Deleting old config and updating new config");
				vDynamicDrmData.erase(vDynamicDrmData.begin()+iter1);
				break;
			}
			iter1++;
		}
		cJSON *playReadyObject = cJSON_GetObjectItem(cfgdata, "com.microsoft.playready");
		std::string playreadyurl="";
		if(playReadyObject) {
			playreadyurl = playReadyObject->valuestring;
			AAMPLOG_TRACE("App configured Playready License server URL : %s",playreadyurl.c_str());

		}
		dynamicDrmCache.licenseEndPoint.insert(std::pair<std::string, std::string>("com.microsoft.playready",playreadyurl.c_str()));

		cJSON *wideVineObject = cJSON_GetObjectItem(cfgdata, "com.widevine.alpha");
		std::string widevineurl = "";
		if(wideVineObject) {
			widevineurl = wideVineObject->valuestring;
			AAMPLOG_TRACE("App configured widevine License server URL : %s",widevineurl.c_str());
		}
		dynamicDrmCache.licenseEndPoint.insert(std::pair<std::string, std::string>("com.widevine.alpha",widevineurl.c_str()));

		cJSON *clearKeyObject = cJSON_GetObjectItem(cfgdata, "org.w3.clearkey");
		std::string clearkeyurl = "";
		if(clearKeyObject) {
			clearkeyurl = clearKeyObject->valuestring;
			AAMPLOG_TRACE("App configured clearkey License server URL : %s",clearkeyurl.c_str());
		}
		dynamicDrmCache.licenseEndPoint.insert(std::pair<std::string, std::string>("org.w3.clearkey",clearkeyurl.c_str()));

		cJSON *customDataObject = cJSON_GetObjectItem(cfgdata, "customData");
		std::string customdata = "";
		if(customDataObject) {
			customdata = customDataObject->valuestring;
			AAMPLOG_TRACE("App configured customData : %s",customdata.c_str());
		}
		dynamicDrmCache.customData = customdata;

		cJSON *authTokenObject = cJSON_GetObjectItem(cfgdata, "authToken");
		std::string authToken = "";
		if(authTokenObject) {
			authToken = authTokenObject->valuestring;
			AAMPLOG_TRACE("App configured authToken : %s",authToken.c_str());
		}
		dynamicDrmCache.authToken = authToken;

		cJSON *licenseResponseObject = cJSON_GetObjectItem(cfgdata, "licenseResponse");
		if(licenseResponseObject) {
			std::string licenseResponse = licenseResponseObject->valuestring;
			if(!licenseResponse.empty()) {
				AAMPLOG_TRACE("App configured License Response");
			}
		}
		if(empty_config == 1){
			mDynamicDrmDefaultconfig.keyID=tempKeyId;
			AAMPLOG_WARN("Received empty config applying default config");
			vDynamicDrmData.push_back(mDynamicDrmDefaultconfig);
			DynamicDrmInfo dynamicDrmCache = mDynamicDrmDefaultconfig;
			std::map<std::string,std::string>::iterator itr;
			for(itr = dynamicDrmCache.licenseEndPoint.begin();itr!=dynamicDrmCache.licenseEndPoint.end();itr++) {
				if(strcasecmp("com.microsoft.playready",itr->first.c_str())==0) {
					playreadyurl = itr->second;
				}
				if(strcasecmp("com.widevine.alpha",itr->first.c_str())==0) {
					widevineurl = itr->second;
				}
				if(strcasecmp("org.w3.clearkey",itr->first.c_str())==0) {
					clearkeyurl = itr->second;
				}
			}
			authToken = dynamicDrmCache.authToken;
			customdata = dynamicDrmCache.customData;
		}
		else {
			vDynamicDrmData.push_back(std::move(dynamicDrmCache));
		}

		if(tempKeyId == mcurrent_keyIdArray){
			AAMPLOG_WARN("Player received the config for requested keyId applying the configs");
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_PRLicenseServerUrl,playreadyurl);
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_WVLicenseServerUrl,widevineurl);
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_CKLicenseServerUrl,clearkeyurl);
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_CustomLicenseData,customdata);
			SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_AuthToken,authToken);
			ReleaseDynamicDRMToUpdateWait();
			AAMPLOG_WARN("Updated new Content Protection Data Configuration");
		}

	}
	cJSON_Delete(cfgdata);
}

void PlayerInstanceAAMP::SetContentProtectionDataUpdateTimeout(int timeoutS)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_ContentProtectionDataUpdateTimeout,timeoutS*1000);
}

void PlayerInstanceAAMP::SetRuntimeDRMConfigSupport(bool DynamicDRMSupported)
{
	SETCONFIGVALUE_PRIV(AAMP_APPLICATION_SETTING,eAAMPConfig_RuntimeDRMConfig,DynamicDRMSupported);
}

bool PlayerInstanceAAMP::IsOOBCCRenderingSupported()
{
	return PlayerCCManager::GetInstance()->IsOOBCCRenderingSupported();
}

std::string PlayerInstanceAAMP::GetVideoPlaybackQuality(void)
{
	std::string ret;
	ret = PrivateInstanceAAMP::GetVideoPlaybackQuality();

	return ret;
}

