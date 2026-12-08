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
#include "mp4demux.hpp" 
#include <iostream>
#include "InterfacePlayerRDK.h"
#include "InterfacePlayerPriv.h"
#include <string.h>
#include <assert.h>
#include <stdlib.h>
#include <chrono>
#include <thread>
#include "PlayerLogManager.h"
#include "GstUtils.h"
#include <sys/time.h>
#include "PlayerExternalsInterface.h"						//ToDo: Replace once outputprotection moved to middleware
#include <inttypes.h>
#include "TextStyleAttributes.h"
#include <memory>
#include <gst/gst.h>
#ifdef USE_EXTERNAL_STATS
#include "player-xternal-stats.h"
#endif
#include "PlayerUtils.h"

#define DEFAULT_BUFFERING_TO_MS 10                       /**< TimeOut interval to check buffer fullness */
#define DEFAULT_BUFFERING_MAX_MS (1000)                  /**< max buffering time */
#define DEFAULT_BUFFERING_MAX_CNT (DEFAULT_BUFFERING_MAX_MS/DEFAULT_BUFFERING_TO_MS)   /**< max buffering timeout count */
#define NORMAL_PLAY_RATE 1
#define DEFAULT_TIMEOUT_FOR_SOURCE_SETUP (1000)          /**< Default timeout value in milliseconds */
#define DEFAULT_AVSYNC_FREERUN_THRESHOLD_SECS 12         /**< Currently MAX FRAG DURATION + 2*/
#define INVALID_RATE -9999


#if GLIB_CHECK_VERSION(2, 68, 0)
// avoid deprecated g_memdup when g_memdup2 available
#define PLAYER_G_MEMDUP(src, size) g_memdup2((src), (gsize)(size))
#else
#define PLAYER_G_MEMDUP(src, size) g_memdup((src), (guint)(size))
#endif
#define GST_DELAY_BETWEEN_PTS_CHECK_FOR_EOS_ON_UNDERFLOW 500    /**< A timeout interval in milliseconds to check pts in case of underflow */
#define GST_MIN_DECODE_ERROR_INTERVAL 10000                     /**< Minimum time interval in milliseconds between two decoder error CB to send anomaly error */
#define BUFFERING_TIMEOUT_PRIORITY -70                           /**< 0 is DEFAULT priority whereas -100 is the HIGH_PRIORITY */


// for now name is being kept as aamp should be changed when gst-plugins are migrated
static const char* GstPluginNamePR = "playreadydecryptor";
static const char* GstPluginNameWV = "widevinedecryptor";
static const char* GstPluginNameCK = "clearkeydecryptor";
static const char* GstPluginNameVMX = "verimatrixdecryptor";
#define GST_MIN_PTS_UPDATE_INTERVAL 4000                        /**< Time duration in milliseconds if exceeded and pts has not changed; it is concluded pts is not changing */

#include <assert.h>
#define GST_NORMAL_PLAY_RATE		1

/*InterfacePlayerRDK constructor*/
InterfacePlayerRDK::InterfacePlayerRDK(bool isRialto) :
mProtectionLock(), mPauseInjector(false), mSourceSetupMutex(), stopCallback(NULL), tearDownCb(NULL), notifyFirstFrameCallback(NULL),
mSourceSetupCV(), callbackMap(), setupStreamCallbackMap(), mDrmSystem(NULL), mEncrypt(NULL), mDRMSessionManager(NULL), idleCallbackControl()
{
	interfacePlayerPriv = new InterfacePlayerPriv(isRialto);
	m_gstConfigParam = new Configs();
	m_gstConfigParam->framesToQueue = SocUtils::RequiredQueuedFrames();
	pthread_mutex_init(&mProtectionLock, NULL);
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	pthread_mutex_init(&interfacePlayerPriv->gstPrivateContext->stream[i].sourceLock, NULL);
}

/* InterfacePlayerRDK destructor*/
InterfacePlayerRDK::~InterfacePlayerRDK()
{
	if (interfacePlayerPriv && interfacePlayerPriv->gstPrivateContext)
	{
		interfacePlayerPriv->gstPrivateContext->StopConfigureToFirstFrameProfile();
	}
	// Cancel any queued idle/timer callbacks before freeing player state, otherwise a
	// callback scheduled just before destruction can fire against freed memory.
	CancelPendingCallbacks();
	DestroyPipeline();
	if (mDrmSystem)
	{
		delete[] mDrmSystem;
	}
	/* safe delete configuration parameter */
	MW_SAFE_DELETE(m_gstConfigParam);
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		pthread_mutex_destroy(&interfacePlayerPriv->gstPrivateContext->stream[i].sourceLock);
	}
	pthread_mutex_destroy(&mProtectionLock);
	delete interfacePlayerPriv;
}

InterfacePlayerPriv::InterfacePlayerPriv(bool isRialto):mPlayerName()
{
	gstPrivateContext = new GstPlayerPriv();
	socInterface = SocInterface::CreateSocInterface(isRialto);

}

InterfacePlayerPriv::~InterfacePlayerPriv()
{
	delete gstPrivateContext;
	gstPrivateContext = nullptr;
}

/*GstPlayerPriv constructor*/
GstPlayerPriv::GstPlayerPriv() : monitorAVstate(), pipeline(NULL), bus(NULL),
total_bytes(0), n_audio(0), current_audio(0),
periodicProgressCallbackIdleTaskId(GST_TASK_ID_INVALID),
bufferingTimeoutTimerId(GST_TASK_ID_INVALID), video_dec(NULL), audio_dec(NULL), TaskControlMutex(), firstProgressCallbackIdleTask("FirstProgressCallback"),
video_sink(NULL), audio_sink(NULL), subtitle_sink(NULL), task_pool(NULL),
rate(GST_NORMAL_PLAY_RATE), zoom(GST_VIDEO_ZOOM_NONE), videoMuted(false), audioMuted(false), volumeMuteMutex(), subtitleMuted(false),
audioVolume(1.0), eosCallbackIdleTaskId(GST_TASK_ID_INVALID), eosCallbackIdleTaskPending(false),
firstFrameReceived(false), pendingPlayState(false), decoderHandleNotified(false),
firstFrameCallbackIdleTaskId(GST_TASK_ID_INVALID), firstFrameCallbackIdleTaskPending(false),
using_westerossink(false), usingRialtoSink(false), usingClosedCaptionsControl(false), pauseOnStartPlayback(false), eosSignalled(false),
buffering_enabled(FALSE), buffering_in_progress(FALSE), buffering_timeout_cnt(0),
buffering_target_state(GST_STATE_NULL),
lastKnownPTS(0), ptsUpdatedTimeMS(0), ptsCheckForEosOnUnderflowIdleTaskId(GST_TASK_ID_INVALID),
numberOfVideoBuffersSent(0), segmentStart(0), positionQuery(NULL),
paused(false), pipelineState(GST_STATE_NULL),
firstVideoFrameDisplayedCallbackTask("FirstVideoFrameDisplayedCallback"),
firstTuneWithWesterosSinkOff(false),
decodeErrorMsgTimeMS(0), decodeErrorCBCount(0),
progressiveBufferingEnabled(false), progressiveBufferingStatus(false), forwardAudioBuffers(false),
enableSEITimeCode(true), firstVideoFrameReceived(false), firstAudioFrameReceived(false), NumberOfTracks(0), playbackQuality{},
filterAudioDemuxBuffers(false),
aSyncControl(), syncControl(), callbackControl(), bufferingTimeoutControl(), seekPosition(0)
{
	memset(videoRectangle, '\0', VIDEO_COORDINATES_SIZE);
	/* default video scaling should take into account actual graphics
	 * resolution instead of assuming 1280x720.
	 * By default we where setting the resolution has 0,0,1280,720.
	 * For Full HD this default resolution will not scale to full size.
	 * So, we no need to set any default rectangle size here,
	 * since the video will display full screen, if a gstreamer pipeline is started
	 * using the westerossink connected using westeros compositor.
	 */
	strcpy(videoRectangle, "");
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		protectionEvent[i] = NULL;
	}
}
/*GstPlayerPriv destructor*/
GstPlayerPriv::~GstPlayerPriv()
{
	g_clear_object(&pipeline);
	g_clear_object(&bus);
	g_clear_object(&video_dec);
	g_clear_object(&audio_dec);
	g_clear_object(&video_sink);
	g_clear_object(&audio_sink);
	g_clear_object(&subtitle_sink);
	g_clear_object(&task_pool);
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		g_clear_object(&protectionEvent[i]);
	}
	g_clear_object(&positionQuery);
}

/**
 * @brief Callback for handling video samples in Player's GStreamer player.
 * @param[in] object The GStreamer element.
 * @param[in] _this The instance of the player.
 * @return The flow return status.
 */
static GstFlowReturn InterfacePlayerRDK_OnVideoSample(GstElement *object, void *_this);

InterfacePlayerPriv* InterfacePlayerRDK::GetPrivatePlayer()
{
	return interfacePlayerPriv;
}

/**
 * @brief Callback for handling video samples in Player's GStreamer player.
 * @param[in] object The GStreamer element.
 * @param[in] _this The instance of the player.
 * @return The flow return status.
 */
bool InterfacePlayerRDK::IsPipelinePaused()
{
	return interfacePlayerPriv->gstPrivateContext->paused;
}

/**
 * @brief Sets a flag indicating that pipeline transition to PLAYING state is pending
 */
void InterfacePlayerRDK::EnablePendingPlayState()
{
	interfacePlayerPriv->gstPrivateContext->pendingPlayState = true;
	PILogTuneProfileEvent("fragment_cache_hold_begin", "pending_play=1 target=PLAYING");
}

 /**
 * @brief Sets a flag indicating that pipeline transition to PLAYING state is pending
 */
const char *gstGetMediaTypeName(GstMediaType mediaType)
{
	static const char *name[] =
	{
		"video",//eMEDIATYPE_VIDEO
		"audio",//eMEDIATYPE_AUDIO
		"text",//eMEDIATYPE_SUBTITLE
		"aux_audio",//eMEDIATYPE_AUX_AUDIO
		"manifest",//eMEDIATYPE_MANIFEST
		"licence",//eMEDIATYPE_LICENCE
		"iframe",//eMEDIATYPE_IFRAME
		"init_video",//eMEDIATYPE_INIT_VIDEO
		"init_audio",//eMEDIATYPE_INIT_AUDIO
		"init_text",//eMEDIATYPE_INIT_SUBTITLE
		"init_aux_audio",//eMEDIATYPE_INIT_AUX_AUDIO
		"playlist_video",//eMEDIATYPE_PLAYLIST_VIDEO
		"playlist_audio",//eMEDIATYPE_PLAYLIST_AUDIO
		"playlist_text",//eMEDIATYPE_PLAYLIST_SUBTITLE
		"playlist_aux_audio",//eMEDIATYPE_PLAYLIST_AUX_AUDIO
		"playlist_iframe",//eMEDIATYPE_PLAYLIST_IFRAME
		"init_iframe",//eMEDIATYPE_INIT_IFRAME
		"dsm_cc",//eMEDIATYPE_DSM_CC
		"image",//eMEDIATYPE_IMAGE
	};
	if( mediaType < eGST_MEDIATYPE_DEFAULT )
	{
		return name[mediaType];
	}
	else
	{
		return "UNKNOWN";
	}
}


#define PI_PLAYER_PROFILE_ACTIVE() (interfacePlayerPriv->gstPrivateContext->IsConfigureToFirstFrameProfileActive())
#define PI_PLAYER_PROFILE_SCOPE(name) PI_PROFILE_SCOPE_IF(name, PI_PLAYER_PROFILE_ACTIVE())

static GstStateChangeReturn SetStateWithWarnings(GstElement *element, GstState targetState, bool profileActive);
/**
 * @brief Configures the GStreamer pipeline.
 * @param format Video format.
 * @param audioFormat Audio format.
 * @param auxFormat Auxiliary format.
 * @param subFormat Whether subtitle format is enabled.
 * @param bESChangeStatus Whether ES change status is enabled.
 * @param forwardAudioToAux Whether audio should be forwarded to the auxiliary output.
 * @param setReadyAfterPipelineCreation Whether to set the player as ready after pipeline creation.
 * @param isSubEnable Whether subtitles are enabled.
 * @param trackId Track ID.
 * @param rate Bitrate.
 * @param pipelineName Pipeline name.
 * @param PipelinePriority Pipeline priority.
 */
void InterfacePlayerRDK::ConfigurePipeline(int format, int audioFormat, int auxFormat,
										   int subFormat, bool bESChangeStatus, bool forwardAudioToAux, bool setReadyAfterPipelineCreation,
										   bool isSubEnable, int32_t trackId, gint rate, const char *pipelineName, int PipelinePriority, bool FirstFrameFlag, std::string manifestUrl)
{
#ifdef ENABLE_RDKPERF
	interfacePlayerPriv->gstPrivateContext->StartConfigureToFirstFrameProfile();
#endif
	PILogTuneProfileEvent("pipeline_configure_begin", pipelineName ? pipelineName : "unnamed");
	PI_PLAYER_PROFILE_SCOPE("configure_pipeline");
	for (int i = 0; i < GST_TRACK_COUNT; ++i)
	{
		gst_media_stream& stream = interfacePlayerPriv->gstPrivateContext->stream[i];
		stream.tuneTraceNeedDataLogged.store(false);
		stream.tuneTraceAppSrcFirstBufferLogged.store(false);
	}
	{
		/* Don't let a new tune start reconfiguring this shared pipeline object while a prior
		 * tune's TearDownStream() (on another thread) is still confirming resource release. */
		std::unique_lock<std::mutex> teardownLock(interfacePlayerPriv->gstPrivateContext->mTeardownMutex);
		if (!interfacePlayerPriv->gstPrivateContext->mTeardownCV.wait_for(teardownLock, std::chrono::milliseconds(3000),
			[this]{ return !interfacePlayerPriv->gstPrivateContext->mTeardownInProgress; }))
		{
			MW_LOG_ERR("InterfacePlayerRDK::ConfigurePipeline: timed out waiting for prior TearDownStream to complete");
		}
	}

	{
		std::lock_guard<std::mutex> bufferingLock(interfacePlayerPriv->gstPrivateContext->bufferingTimeoutMutex);
		interfacePlayerPriv->gstPrivateContext->bufferingTimeoutControl.enable();
	}
	mFirstFrameRequired = FirstFrameFlag;
	GstStreamOutputFormat gstFormat 	= static_cast<GstStreamOutputFormat>(format);
	GstStreamOutputFormat gstAudioFormat 	= static_cast<GstStreamOutputFormat>(audioFormat);
	GstStreamOutputFormat gstAuxFormat 	= static_cast<GstStreamOutputFormat>(auxFormat);
	GstStreamOutputFormat gstSubFormat 	= static_cast<GstStreamOutputFormat>(subFormat);

	GstStreamOutputFormat newFormat[GST_TRACK_COUNT];
	newFormat[eGST_MEDIATYPE_VIDEO] = gstFormat;
	newFormat[eGST_MEDIATYPE_AUDIO] = gstAudioFormat;

	bool newClosedCaptionsControl = false;

	if(isSubEnable)
	{
		MW_LOG_MIL("Gstreamer subs enabled");
		newFormat[eGST_MEDIATYPE_SUBTITLE] = gstSubFormat;
	}
	else
	{
		MW_LOG_MIL("Gstreamer subs disabled");
		newFormat[eGST_MEDIATYPE_SUBTITLE]=GST_FORMAT_INVALID;
	}

	/*Enable sending of audio data to the auxiliary output*/
	if(forwardAudioToAux)
	{
		MW_LOG_MIL("InterfacePlayerRDK: Override auxFormat %d -> %d", auxFormat, audioFormat);
		interfacePlayerPriv->gstPrivateContext->forwardAudioBuffers = true;
		newFormat[eGST_MEDIATYPE_AUX_AUDIO] = gstAudioFormat;
	}
	else
	{
		interfacePlayerPriv->gstPrivateContext->forwardAudioBuffers = false;
		newFormat[eGST_MEDIATYPE_AUX_AUDIO] = gstAuxFormat;
	}

	if(!(m_gstConfigParam->useWesterosSink))
	{
		interfacePlayerPriv->gstPrivateContext->using_westerossink = false;
		interfacePlayerPriv->gstPrivateContext->firstTuneWithWesterosSinkOff = interfacePlayerPriv->socInterface->IsFirstTuneWithWesteros();
	}

	else
	{
		interfacePlayerPriv->gstPrivateContext->using_westerossink = true;
		interfacePlayerPriv->socInterface->SetWesterosSinkState(true);
	}

	if(!(m_gstConfigParam->useRialtoSink))
	{
		interfacePlayerPriv->gstPrivateContext->usingRialtoSink = false;
		MW_LOG_MIL("Rialto disabled");
	}
	else
	{
		interfacePlayerPriv->gstPrivateContext->usingRialtoSink = true;

		// If no subtitles defined, then create a closed caption control stream
		newClosedCaptionsControl = (gstSubFormat == GST_FORMAT_INVALID);

		// To avoid out of band subtitles being removed during trickplay, 
		// check if they were previously configured, and don't enable Closed Caption Control.
		newClosedCaptionsControl &= (interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].format == GST_FORMAT_INVALID);

		if (interfacePlayerPriv->gstPrivateContext->using_westerossink)
		{
			MW_LOG_WARN("Rialto and Westeros Sink enabled");
		}
		else
		{
			MW_LOG_MIL("Rialto enabled");
		}
		if (newClosedCaptionsControl)
		{
			MW_LOG_MIL("Using CC Control Stream");
		}
	}

	if(rate != INVALID_RATE)
	{
		interfacePlayerPriv->gstPrivateContext->rate = rate;
	}
	char startupConfig[320];
	snprintf(startupConfig, sizeof(startupConfig),
		"video_format=%d audio_format=%d aux_format=%d rate=%d rialto=%d pause_on_start=%d prebuffer_enabled=%d frames_to_queue=%d first_frame_required=%d",
		format, audioFormat, auxFormat, interfacePlayerPriv->gstPrivateContext->rate,
		interfacePlayerPriv->gstPrivateContext->usingRialtoSink,
		interfacePlayerPriv->gstPrivateContext->pauseOnStartPlayback,
		interfacePlayerPriv->gstPrivateContext->buffering_enabled,
		m_gstConfigParam->framesToQueue, mFirstFrameRequired);
	PILogTuneProfileEvent("pipeline_startup_config", startupConfig);

	if (interfacePlayerPriv->gstPrivateContext->pipeline == NULL || interfacePlayerPriv->gstPrivateContext->bus == NULL)
	{
		MW_LOG_MIL("Create pipeline %s (pipeline %p bus %p)", pipelineName, interfacePlayerPriv->gstPrivateContext->pipeline, interfacePlayerPriv->gstPrivateContext->bus);
		if (!CreatePipeline(pipelineName, PipelinePriority)) 		/*Create a new pipeline if pipeline or the message bus does not exist*/
		{
			MW_LOG_ERR("Failed to create pipeline %s", pipelineName);
			return;
		}
	}

	if(setReadyAfterPipelineCreation)
	{
		if(SetStateWithWarnings(interfacePlayerPriv->gstPrivateContext->pipeline, GST_STATE_READY, PI_PLAYER_PROFILE_ACTIVE()) == GST_STATE_CHANGE_FAILURE)
		{
			MW_LOG_ERR("InterfacePlayerRDK_Configure GST_STATE_READY failed on forceful set");
		}
		else
		{
			MW_LOG_INFO("Forcefully set pipeline to ready state due to track_id change");
			PipelineSetToReady = true;
		}
	}
	bool configureStream[GST_TRACK_COUNT] = {};
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[i];
		if(stream->format != newFormat[i])
		{
			if (newFormat[i] != GST_FORMAT_INVALID)
			{
				MW_LOG_MIL("Closing stream %d old format = %d, new format = %d",i, stream->format, newFormat[i]);
				configureStream[i] = true;
				interfacePlayerPriv->gstPrivateContext->NumberOfTracks++;
			}
		}
		if(interfacePlayerPriv->socInterface->ShouldTearDownForTrickplay())
		{
		if(interfacePlayerPriv->gstPrivateContext->rate > 1 || interfacePlayerPriv->gstPrivateContext->rate < 0)
		{
			if (eGST_MEDIATYPE_VIDEO == i)
				configureStream[i] = true;
			else
			{
				TearDownStream((int)i);
				configureStream[i] = false;
			}
		}
		}
		/* Force configure the bin for mid stream audio type change */
		if (!configureStream[i] && bESChangeStatus && (eGST_MEDIATYPE_AUDIO == i))
		{
			MW_LOG_MIL("AudioType Changed. Force configure pipeline");
			configureStream[i] = true;
		}

		stream->resetPosition = true;
		stream->eosReached = false;
		stream->firstBufferProcessed = false;
	}
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[i];

		if ((configureStream[i] && (newFormat[i] != GST_FORMAT_INVALID)) ||
			/* Allow to create audio pipeline along with video pipeline if trickplay initiated before the pipeline going to play/paused state to fix unthrottled trickplay */
			(trickTeardown && (eGST_MEDIATYPE_AUDIO == i))) // remove the trickTeardown api not required
		{
			trickTeardown = false;
			TearDownStream((int)i);
			stream->format = newFormat[i];
			stream->trackId = trackId;

			/* Sets up the stream for the given MediaType */
			if(0 != InterfacePlayer_SetupStream((GstMediaType)i, manifestUrl))
			{
				MW_LOG_ERR("InterfacePlayerRDK: track %d failed", i);
				//Don't kill the tune for subtitles
				if (eGST_MEDIATYPE_SUBTITLE != (GstMediaType)i)
				{
					return;
				}
			}
		}
		else if ((eGST_MEDIATYPE_SUBTITLE == i) &&
				 newClosedCaptionsControl &&
				 !interfacePlayerPriv->gstPrivateContext->usingClosedCaptionsControl)
		{
			TearDownStream(eGST_MEDIATYPE_SUBTITLE);
			interfacePlayerPriv->gstPrivateContext->usingClosedCaptionsControl = true;
			SetupClosedCaptionControlStream();
		}
	}
	if ((interfacePlayerPriv->gstPrivateContext->usingRialtoSink) && (m_gstConfigParam->media != eGST_MEDIAFORMAT_PROGRESSIVE))
	{
		/* Reconfigure the Rialto video sink to update the single path stream
		 * property. This enables rialtomsevideosink to call
		 * allSourcesAttached() at the right time to enable streaming on the
		 * server side.
		 * For progressive media, we don't know what tracks are used.
		 */
		GstElement* vidsink = NULL;
		g_object_get(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO].sinkbin, "video-sink", &vidsink, NULL);
		if(vidsink)
		{
			gboolean videoOnly = (audioFormat == GST_FORMAT_INVALID);
			MW_LOG_INFO("Setting single-path-stream to %d", videoOnly);
			g_object_set(vidsink, "single-path-stream", videoOnly, NULL);
			// RDKEMW-18286: Reinforce show-video-window before pipeline state change
			if (interfacePlayerPriv->gstPrivateContext->videoMuted)
			{
                            MW_LOG_MIL("InterfacePlayerRDK - ConfigurePipeline: reinforcing "
                                             "show-video-window=FALSE on %s (videoMuted=%d)",
                                              GST_ELEMENT_NAME(vidsink),
                                              interfacePlayerPriv->gstPrivateContext->videoMuted);
                            g_object_set(vidsink, "show-video-window", FALSE, NULL);
                        }
		}
		else
		{
			MW_LOG_WARN("Couldn't get video-sink");
		}
	}
	if (interfacePlayerPriv->gstPrivateContext->pauseOnStartPlayback && GST_NORMAL_PLAY_RATE == interfacePlayerPriv->gstPrivateContext->rate)
	{
		MW_LOG_INFO("Setting state to GST_STATE_PAUSED - pause on playback enabled");
		PILogTuneProfileEvent("gst_pipeline_state_request", "target=PAUSED reason=pause_on_start");
		interfacePlayerPriv->gstPrivateContext->paused = true;
		interfacePlayerPriv->gstPrivateContext->pendingPlayState = false;
		if (SetStateWithWarnings(interfacePlayerPriv->gstPrivateContext->pipeline, GST_STATE_PAUSED, PI_PLAYER_PROFILE_ACTIVE()) == GST_STATE_CHANGE_FAILURE)
		{
			MW_LOG_ERR("InterfacePlayerRDK: GST_STATE_PAUSED failed");
		}
	}
	/* If buffering is enabled, set the pipeline in Paused state, once sufficient content has been buffered the pipeline will be set to GST_STATE_PLAYING */
	else if (interfacePlayerPriv->gstPrivateContext->buffering_enabled && format != GST_FORMAT_INVALID && GST_NORMAL_PLAY_RATE == interfacePlayerPriv->gstPrivateContext->rate)
	{
		MW_LOG_INFO("Setting state to GST_STATE_PAUSED, target state to GST_STATE_PLAYING");
		char bufferingConfig[128];
		snprintf(bufferingConfig, sizeof(bufferingConfig),
			"target=PAUSED reason=gstreamer_prebuffering frames_to_queue=%d max_wait_ms=%d",
			m_gstConfigParam->framesToQueue, DEFAULT_BUFFERING_MAX_MS);
		PILogTuneProfileEvent("gst_pipeline_state_request", bufferingConfig);
		interfacePlayerPriv->gstPrivateContext->buffering_target_state = GST_STATE_PLAYING;
		interfacePlayerPriv->gstPrivateContext->buffering_in_progress = true;
		interfacePlayerPriv->gstPrivateContext->buffering_timeout_cnt = DEFAULT_BUFFERING_MAX_CNT;

		if (SetStateWithWarnings(interfacePlayerPriv->gstPrivateContext->pipeline, GST_STATE_PAUSED, PI_PLAYER_PROFILE_ACTIVE()) == GST_STATE_CHANGE_FAILURE)
		{
			MW_LOG_ERR("InterfacePlayerRDK_Configure GST_STATE_PAUSED failed");
		}
		interfacePlayerPriv->gstPrivateContext->pendingPlayState = false;
		interfacePlayerPriv->gstPrivateContext->paused = false;
	}
	else
	{
		MW_LOG_INFO("Setting state to GST_STATE_PLAYING");
		PILogTuneProfileEvent("gst_pipeline_state_request", "target=PLAYING reason=normal");
		if (SetStateWithWarnings(interfacePlayerPriv->gstPrivateContext->pipeline, GST_STATE_PLAYING, PI_PLAYER_PROFILE_ACTIVE()) == GST_STATE_CHANGE_FAILURE)
		{
			MW_LOG_ERR("InterfacePlayerRDK: GST_STATE_PLAYING failed");
		}
		interfacePlayerPriv->gstPrivateContext->pendingPlayState = false;
		interfacePlayerPriv->gstPrivateContext->paused = false;
	}
	interfacePlayerPriv->gstPrivateContext->eosSignalled = false;
	interfacePlayerPriv->gstPrivateContext->numberOfVideoBuffersSent = 0;
	interfacePlayerPriv->gstPrivateContext->decodeErrorMsgTimeMS = 0;
	interfacePlayerPriv->gstPrivateContext->decodeErrorCBCount = 0;
	if (interfacePlayerPriv->gstPrivateContext->usingRialtoSink)
	{
		MW_LOG_INFO("RialtoSink subtitle_sink = %p ",interfacePlayerPriv->gstPrivateContext->subtitle_sink);
		GstContext *context = gst_context_new("streams-info", false);
		GstStructure *contextStructure = gst_context_writable_structure(context);
		if( !interfacePlayerPriv->gstPrivateContext->subtitle_sink ) MW_LOG_WARN( "subtitle_sink==NULL" );
		gst_structure_set(
						  contextStructure,
						  "video-streams", G_TYPE_UINT, (interfacePlayerPriv->gstPrivateContext->video_sink)?0x1u:0x0u,
						  "audio-streams", G_TYPE_UINT, (interfacePlayerPriv->gstPrivateContext->audio_sink)?0x1u:0x0u,
						  "text-streams", G_TYPE_UINT, (interfacePlayerPriv->gstPrivateContext->subtitle_sink)?0x1u:0x0u,
						  nullptr );
		gst_element_set_context(GST_ELEMENT(interfacePlayerPriv->gstPrivateContext->pipeline), context);
		gst_context_unref(context);
	}
}

/**
 * @brief Invoked synchronously when a message is available on the bus
 * @param[in] bus the GstBus that sent the message
 * @param[in] msg the GstMessage
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 * @retval GST_BUS_PASS to pass the message to the async queue
 */
static GstBusSyncReply bus_sync_handler(GstBus * bus, GstMessage * msg, InterfacePlayerRDK * pInterfacePlayerRDK);

void InterfacePlayerRDK::SetPauseOnStartPlayback(bool enable)
{
	interfacePlayerPriv->gstPrivateContext->pauseOnStartPlayback = enable;
}

/**
 * @brief Idle callback to notify first frame rendered event
 * @param[in] user_data pointer to InterfacePlayerRDK instance
 * @retval G_SOURCE_REMOVE, if the source should be removed
 */
gboolean InterfacePlayerRDK::IdleCallbackOnFirstFrame(gpointer user_data)
{
	InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK *)user_data;
	InterfacePlayerPriv* privatePlayer = nullptr;
      
	if (pInterfacePlayerRDK)
	{
        privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
		HANDLER_CONTROL_HELPER(pInterfacePlayerRDK->idleCallbackControl, G_SOURCE_REMOVE);
		pInterfacePlayerRDK->TriggerEvent(InterfaceCB::firstVideoFrameReceived);
		privatePlayer->gstPrivateContext->firstFrameCallbackIdleTaskId = PLAYER_TASK_ID_INVALID;
		privatePlayer->gstPrivateContext->firstFrameCallbackIdleTaskPending = false;
	}
	return G_SOURCE_REMOVE;
}

/**
 * @brief Callback invoked after first video frame decoded
 * @param[in] object pointer to element raising the callback
 * @param[in] arg0 number of arguments
 * @param[in] arg1 array of arguments
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 */
static void GstPlayer_OnFirstVideoFrameCallback(GstElement* object, guint arg0, gpointer arg1,
												InterfacePlayerRDK * pInterfacePlayerRDK)

{
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	PILogTuneProfileEvent("gst_decoder_first_video_frame_callback",
		GST_OBJECT_NAME(object) ? GST_OBJECT_NAME(object) : "unknown");
	privatePlayer->gstPrivateContext->firstVideoFrameReceived = true;
	pInterfacePlayerRDK->NotifyFirstFrame(eGST_MEDIATYPE_VIDEO, "decoder_video_frame_callback");

}

/**Add commentMore actions
 * @brief Gets the monitor AV state.
 * @return A pointer to the MonitorAVState structure containing the AV status or nullptr.
 */
const MonitorAVState& InterfacePlayerRDK::GetMonitorAVState()
{
	return interfacePlayerPriv->gstPrivateContext->monitorAVstate;
}

/**
 * @brief Callback invoked after first audio buffer decoded
 * @param[in] object pointer to element raising the callback
 * @param[in] arg0 number of arguments
 * @param[in] arg1 array of arguments
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 */
static void GstPlayer_OnAudioFirstFrameAudDecoder(GstElement* object, guint arg0, gpointer arg1,
												  InterfacePlayerRDK * pInterfacePlayerRDK)
{
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	PILogTuneProfileEvent("gst_decoder_first_audio_frame_callback",
		GST_OBJECT_NAME(object) ? GST_OBJECT_NAME(object) : "unknown");
	privatePlayer->gstPrivateContext->firstAudioFrameReceived = true;
	pInterfacePlayerRDK->NotifyFirstFrame(eGST_MEDIATYPE_AUDIO, "decoder_audio_frame_callback");
}

/**
 * @brief Idle callback to notify end-of-stream event
 * @param[in] user_data pointer to InterfacePlayerRDK instance
 * @retval G_SOURCE_REMOVE, if the source should be removed
 */
gboolean InterfacePlayerRDK::IdleCallbackOnEOS(gpointer user_data)
{
	InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK *)user_data;

	InterfacePlayerPriv* privatePlayer = nullptr;

	if (pInterfacePlayerRDK)
	{
	        privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
		HANDLER_CONTROL_HELPER(pInterfacePlayerRDK->idleCallbackControl, G_SOURCE_REMOVE);
		MW_LOG_MIL("eosCallbackIdleTaskId %d", privatePlayer->gstPrivateContext->eosCallbackIdleTaskId);
		pInterfacePlayerRDK->TriggerEvent(InterfaceCB::notifyEOS);
		privatePlayer->gstPrivateContext->eosCallbackIdleTaskId = PLAYER_TASK_ID_INVALID;
		privatePlayer->gstPrivateContext->eosCallbackIdleTaskPending = false;
	}
	return G_SOURCE_REMOVE;
}

/**
 * @brief Updates the monitor AV status.
 *
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 */
void MonitorAV( InterfacePlayerRDK *pInterfacePlayerRDK )
{
	const int AVSYNC_POSITIVE_THRESHOLD_MS = pInterfacePlayerRDK->m_gstConfigParam->monitorAvsyncThresholdPositiveMs;
	const int AVSYNC_NEGATIVE_THRESHOLD_MS = pInterfacePlayerRDK->m_gstConfigParam->monitorAvsyncThresholdNegativeMs;
	const int JUMP_THRESHOLD_MS = pInterfacePlayerRDK->m_gstConfigParam->monitorAvJumpThresholdMs;

	GstState state = GST_STATE_VOID_PENDING;
	GstState pending = GST_STATE_VOID_PENDING;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	GstClockTime timeout = 0;
	gint64 av_position[2] = {0,0};
	gint rc = gst_element_get_state(privatePlayer->gstPrivateContext->pipeline, &state, &pending, timeout );
	if( rc == GST_STATE_CHANGE_SUCCESS )
	{
		if( state == GST_STATE_PLAYING )
		{
			struct MonitorAVState *monitorAVState = &privatePlayer->gstPrivateContext->monitorAVstate;
			const char *description = NULL;
			int numTracks = 0;
			bool bigJump = false;
			long long tNow = GetCurrentTimeMS();
			if( !monitorAVState->tLastReported )
			{
				monitorAVState->tLastReported = tNow;
			}
			// skip reading audio position when trickplay is active
			int maxTracks = (privatePlayer->gstPrivateContext->rate == GST_NORMAL_PLAY_RATE) ? 2 : 1;
			for( int i=0; i<maxTracks; i++ )
			{ // eMEDIATYPE_VIDEO=0, eMEDIATYPE_AUDIO=1
				auto sinkbin = privatePlayer->gstPrivateContext->stream[i].sinkbin;
				if( sinkbin && (privatePlayer->gstPrivateContext->stream[i].format != GST_FORMAT_INVALID))
				{
					gint64 position = GST_CLOCK_TIME_NONE;
					if( gst_element_query_position(sinkbin, GST_FORMAT_TIME, &position) )
					{
						long long ms = GST_TIME_AS_MSECONDS(position);
						if( ms == monitorAVState->av_position[i] )
						{
							if( description )
							{ // both tracks stalled
								description = "stall";
							}
							else
							{
								description = (i==eGST_MEDIATYPE_VIDEO)?"video freeze":"audio drop";
							}
						}
						else if( i == eGST_MEDIATYPE_VIDEO && monitorAVState->happy )
						{
							auto actualDelta = ms - monitorAVState->av_position[i];
							auto expectedDelta = tNow - monitorAVState->tLastSampled;
							if( actualDelta  > expectedDelta+JUMP_THRESHOLD_MS )
							{
								bigJump = true;
							}
						}
						av_position[i] = ms;
						numTracks++;
					}
				}
			}
			monitorAVState->tLastSampled = tNow;
			switch( numTracks )
			{
				case 0:
					description = "eos";
					break;
				case 1:
					description = "trickplay";
					break;
				case 2:
				{
					int delta = (int)(av_position[eGST_MEDIATYPE_VIDEO] - av_position[eGST_MEDIATYPE_AUDIO]);
					if( delta > AVSYNC_POSITIVE_THRESHOLD_MS  || delta < AVSYNC_NEGATIVE_THRESHOLD_MS )
					{
						if( !description )
						{ // both moving, but diverged
							description = "avsync";
						}
					}
					else if( bigJump )
					{ // workaround to detect decoders that jump over AV gaps without delay
						description = "jump";
					}
				}
					break;
				default:
					break;
			}
			if( !description )
			{ // fill in OK if nothing flagged
				description = "ok";
			}
			if( monitorAVState->description!=description )
			{ // log only when interpretation of AV state has changed
				if( monitorAVState->description )
				{ // avoid logging for initial NULL description
					MW_LOG_MIL( "MonitorAV_%s: %" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%d, %" G_GINT64_FORMAT "",
							   monitorAVState->description,
							   (gint64)monitorAVState->av_position[eGST_MEDIATYPE_VIDEO],
							   (gint64)monitorAVState->av_position[eGST_MEDIATYPE_AUDIO],
							   (int)(monitorAVState->av_position[eGST_MEDIATYPE_VIDEO] - monitorAVState->av_position[eGST_MEDIATYPE_AUDIO]),
							   (gint64)monitorAVState->tLastSampled - monitorAVState->tLastReported );
				}
				MW_LOG_MIL( "MonitorAV_%s: %" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%d,0",
							   description,
								av_position[eGST_MEDIATYPE_VIDEO],
								av_position[eGST_MEDIATYPE_AUDIO],
								(int)(av_position[eGST_MEDIATYPE_VIDEO] - av_position[eGST_MEDIATYPE_AUDIO]) );
				monitorAVState->tLastReported = monitorAVState->tLastSampled;
				monitorAVState->description = description;
			}
			// remember most recently sniffed pair of video and audio positions
			monitorAVState->av_position[eGST_MEDIATYPE_VIDEO] = av_position[eGST_MEDIATYPE_VIDEO];
			monitorAVState->av_position[eGST_MEDIATYPE_AUDIO] = av_position[eGST_MEDIATYPE_AUDIO];
		}
	}
	else
	{
		MW_LOG_WARN( "gst_element_get_state %d", state );
	}
}

/**
 * @brief Timer's callback to notify playback progress event
 * @param[in] user_data pointer to InterfacePlayerRDK instance
 * @retval G_SOURCE_CONTINUE, this function to be called periodically
 */
gboolean InterfacePlayerRDK::ProgressCallbackOnTimeout(gpointer user_data)
{
	InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK *)user_data;
	InterfacePlayerPriv* privatePlayer = nullptr;
	if (pInterfacePlayerRDK)
	{
	        privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
		if (pInterfacePlayerRDK->m_gstConfigParam->monitorAV)
		{
			MonitorAV(pInterfacePlayerRDK);
		}
		pInterfacePlayerRDK->TriggerEvent(InterfaceCB::progressCb);
		MW_LOG_TRACE("current %d, stored %d ", g_source_get_id(g_main_current_source()), privatePlayer->gstPrivateContext->periodicProgressCallbackIdleTaskId);
	}
	return G_SOURCE_CONTINUE;
}

/**
 * @brief Idle callback to start progress notifier timer
 * @param[in] user_data pointer to InterfacePlayerRDK instance
 * @retval G_SOURCE_REMOVE, if the source should be removed
 */
gboolean InterfacePlayerRDK::IdleCallback(gpointer user_data)
{
	InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK *)user_data;
	InterfacePlayerPriv* privatePlayer = nullptr;
	if (pInterfacePlayerRDK)
	{
	        privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
		HANDLER_CONTROL_HELPER(pInterfacePlayerRDK->idleCallbackControl, G_SOURCE_REMOVE);
		pInterfacePlayerRDK->TriggerEvent(InterfaceCB::idleCb);
		pInterfacePlayerRDK->IdleTaskClearFlags(privatePlayer->gstPrivateContext->firstProgressCallbackIdleTask);

		if ( !(pInterfacePlayerRDK->TimerIsRunning( privatePlayer->gstPrivateContext->periodicProgressCallbackIdleTaskId)) && (pInterfacePlayerRDK->callbackMap[InterfaceCB::progressCb] != nullptr) )
		{
			double  reportProgressInterval = pInterfacePlayerRDK->m_gstConfigParam->progressTimer;
			reportProgressInterval *= 1000; //convert s to ms

			GSourceFunc timerFunc = ProgressCallbackOnTimeout;
			pInterfacePlayerRDK->TimerAdd(timerFunc, (int)reportProgressInterval, privatePlayer->gstPrivateContext->periodicProgressCallbackIdleTaskId, user_data, "periodicProgressCallbackIdleTask");
		}
		else
		{
			MW_LOG_INFO("Progress callback already available: periodicProgressCallbackIdleTaskId %d", privatePlayer->gstPrivateContext->periodicProgressCallbackIdleTaskId);
		}
	}
	return G_SOURCE_REMOVE;
}

/**
 * @brief Idle callback to notify first video frame was displayed
 * @param[in] user_data pointer to InterfacePlayerRDK instance
 * @retval G_SOURCE_REMOVE, if the source should be removed
 */
gboolean InterfacePlayerRDK::IdleCallbackFirstVideoFrameDisplayed(gpointer user_data)
{
	InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK *)user_data;
	InterfacePlayerPriv* privatePlayer = nullptr;
	if (pInterfacePlayerRDK)
	{
	    privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
		HANDLER_CONTROL_HELPER(pInterfacePlayerRDK->idleCallbackControl, G_SOURCE_REMOVE);
		pInterfacePlayerRDK->TriggerEvent(InterfaceCB::firstVideoFrameDisplayed);
		pInterfacePlayerRDK->IdleTaskRemove(privatePlayer->gstPrivateContext->firstVideoFrameDisplayedCallbackTask);
	}
	return G_SOURCE_REMOVE;
}

bool gst_StartsWith( const char *inputStr, const char *prefix );
/**
 *@brief set the encrypted content, should be used by playready plugin
 */
void InterfacePlayerRDK::setEncryption(void *Encrypt, void *DRMSessionManager)
{
	mEncrypt = Encrypt;
	mDRMSessionManager = DRMSessionManager;
}

/**
 *@brief sets the preferred drm by app
 *@param[in] drmID preferred drm
 */
void InterfacePlayerRDK::SetPreferredDRM(const char *drmID)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::SetPreferredDRM");
	if (drmID != NULL)
	{
		if (mDrmSystem != NULL)
		{
			delete[] mDrmSystem;
		}
		mDrmSystem = new char[strlen(drmID) + 1];
		if (mDrmSystem != NULL)
		{
			strcpy(mDrmSystem, drmID);
		}
		else
		{
			MW_LOG_ERR("Memory allocation failed for mDrmSystem\n");
		}
	}
}

/**
 * @brief Called from the mainloop when a message is available on the bus
 * @param[in] bus the GstBus that sent the message
 * @param[in] msg the GstMessage
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 * @retval FALSE if the event source should be removed.
 */
static gboolean bus_message(GstBus * bus, GstMessage * msg, InterfacePlayerRDK * pInterfacePlayerRDK);

/**
 * @brief check if element is instance
 */
static void type_check_instance( const char * str, GstElement * elem);

/**
 * @fn InterfacePlayerRDK_SignalEOS
 * @brief Signal EOS to the appsrc associated with the supplied media stream
 * @param[in] media_stream the media stream to inject EOS into
 */
static void GstPlayer_SignalEOS(gst_media_stream& stream, bool profileActive)
{
	(void)profileActive;
	if (stream.source)
	{
		GstFlowReturn ret;
		{
			PI_PROFILE_SCOPE_IF("gst_app_src_end_of_stream", profileActive);
			ret = gst_app_src_end_of_stream(GST_APP_SRC_CAST(stream.source));
		}
		//GST_FLOW_OK is expected in PAUSED or PLAYING states; GST_FLOW_FLUSHING is expected in other states.
		if (ret != GST_FLOW_OK)
		{
			MW_LOG_WARN("gst_app_src_push_buffer  error: %d", ret);
		}
	}
}

static void GstPlayer_SignalEOS(gst_media_stream* stream, bool profileActive)
{
	if(stream)
	{
		GstPlayer_SignalEOS(*stream, profileActive);
	}
}

/**
 *  @brief inject EOS for all media types to ensure the pipeline can be set to NULL quickly*/
static void GstPlayer_SignalEOS(GstPlayerPriv* gstPrivateContext, bool profileActive)
{
	MW_LOG_MIL(" InterfacePlayer: Inject EOS into all streams.");

	if(gstPrivateContext && gstPrivateContext->pipeline)
	{
		for(int mediaType=eGST_MEDIATYPE_VIDEO; mediaType<=eGST_MEDIATYPE_AUX_AUDIO; mediaType++)
		{
			GstPlayer_SignalEOS(gstPrivateContext->stream[mediaType], profileActive);
		}
	}
	else
	{
		MW_LOG_WARN(" InterfacePlayer: null pointer check failed");
	}
}

/**
 * @fn SetSeekPosition
 * @param[in] positionSecs - the start position to seek the pipeline to in seconds
 */
void InterfacePlayerRDK::SetSeekPosition(double positionSecs)
{
	interfacePlayerPriv->gstPrivateContext->seekPosition = positionSecs;
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		interfacePlayerPriv->gstPrivateContext->stream[i].pendingSeek = true;
	}
}


static constexpr int RECURSION_LIMIT = 10;

/**
 *  @brief GetElementPointers adds the supplied element/bin and any child elements up to RECURSION_LIMIT depth to elements
 */
static void GetElementPointers(gpointer pElementOrBin, std::set<gpointer>& elements, int& recursionCount)
{
	recursionCount++;
	if(RECURSION_LIMIT < recursionCount)
	{
		MW_LOG_ERR(" Interface recursion limit exceeded");
	}
	else if(GST_IS_ELEMENT(pElementOrBin))
	{
		elements.insert(pElementOrBin);
		if(GST_IS_BIN(pElementOrBin))
		{
			for (auto currentListItem = GST_BIN_CHILDREN(reinterpret_cast<_GstElement*>(pElementOrBin));
				 currentListItem;
				 currentListItem = currentListItem->next)
			{
				auto currentChildElement = currentListItem->data;
				if (nullptr != currentChildElement)
				{
					//Recursive function call to support nesting of gst elements up RECURSION_LIMIT
					GetElementPointers(currentChildElement, elements, recursionCount);
				}
			}
		}
	}

	recursionCount--;
}

/**
 *  @brief GetElementPointers returns a set of pointers to the supplied element/bin and any child elements up to RECURSION_LIMIT depth
 */
static std::set<gpointer>  GetElementPointers(gpointer pElementOrBin)
{
	int recursionCount = 0;
	std::set<gpointer> elements;
	GetElementPointers(pElementOrBin, elements, recursionCount);
	return elements;
}

void InterfacePlayerRDK::DisconnectSignals()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::DisconnectSignals");
	const std::lock_guard<std::mutex> lock(interfacePlayerPriv->gstPrivateContext->mSignalVectorAccessMutex);
	if(m_gstConfigParam->enableDisconnectSignals)
	{
		std::set<gpointer> elements = GetElementPointers(interfacePlayerPriv->gstPrivateContext->pipeline);

		for(const auto& data: interfacePlayerPriv->gstPrivateContext->mCallBackIdentifiers)
		{
			if (data.instance == nullptr)
			{
				MW_LOG_ERR(" InterfacePlayerRDK: %s signal handler, connected instance pointer is null", data.name.c_str());
			}
			else if(data.id == 0)
			{
				MW_LOG_ERR(" InterfacePlayerRDK: %s signal handler id is 0", data.name.c_str());
			}
			else if(!elements.count(data.instance))
			{
				// This is expected following some tune failures
				MW_LOG_WARN(" InterfacePlayerRDK: %s signal handler, connected instance is not in the pipeline", data.name.c_str());
			}
			else if(!g_signal_handler_is_connected(data.instance, data.id))
			{
				MW_LOG_ERR("InterfacePlayerRDK: %s signal handler not connected", data.name.c_str());
			}
			else
			{
				MW_LOG_WARN("InterfacePlayerRDK: disconnecting %s signal handler", data.name.c_str());
				g_signal_handler_disconnect(data.instance, data.id);
			}
		}
	}
	else
	{
		MW_LOG_WARN("Interface enableDisconnectSignals==false. Signals have not been disconnected.");
	}
	interfacePlayerPriv->gstPrivateContext->mCallBackIdentifiers.clear();
}
/**
 *  @brief TimerRemove - remove a glib timer in thread safe manner, if it exists
 */
void InterfacePlayerRDK::TimerRemove(guint& taskId, const char* timerName)
{
	std::lock_guard<std::mutex> lock(interfacePlayerPriv->gstPrivateContext->TaskControlMutex);
	if ( 0 != taskId )
	{
		MW_LOG_INFO("InterfacePlayerRDK: Remove timer '%.50s', %d", (nullptr!=timerName) ? timerName : "unknown", taskId);
		g_source_remove(taskId);                                        /* Removes the source as per the taskId */
		taskId = 0;
	}
	else
	{
		MW_LOG_TRACE("Interface Timer '%.50s' with taskId = %d already removed.", (nullptr!=timerName) ? timerName : "unknown", taskId);
	}
}
/**
 * @fn RemoveProbes
 * @brief Remove probes from the pipeline
 */
void InterfacePlayerRDK::RemoveProbes()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::RemoveProbes");
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		RemoveProbe((int)i);
	}
}

/**
 * @fn RemoveProbe
 * @brief Remove probe for a particular media type
 * @param[in] mediaType The media type for which the probe should be removed
 */
void InterfacePlayerRDK::RemoveProbe(int type)
{
	GstMediaType mediaType = static_cast<GstMediaType>(type);
	gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[mediaType];
	if (stream->tuneTraceProbeId.load() && stream->demuxPad)
	{
		gst_pad_remove_probe(stream->demuxPad, stream->tuneTraceProbeId.exchange(0));
	}
	if (stream->demuxProbeId && stream->demuxPad)
	{
		MW_LOG_WARN("InterfacePlayerRDK: Removing probe for media type %d, probe id %lu", mediaType, stream->demuxProbeId);
		gst_pad_remove_probe(stream->demuxPad, stream->demuxProbeId);
		stream->demuxProbeId = 0;
		stream->demuxPad = NULL;
	}
}

/**
 *  @brief Cleanup an existing Gstreamer pipeline and associated resources
 */
void InterfacePlayerRDK::DestroyPipeline()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::DestroyPipeline");
	if (interfacePlayerPriv->gstPrivateContext->pipeline)
	{
		/*"Destroying gstreamer pipeline" should only be logged when there is a pipeline to destroy
		 and each "Destroying gstreamer pipeline" log entry should have one, prior "Creating gstreamer pipeline" log entry*/
		MW_LOG_MIL("Interface Destroying gstreamer pipeline");
		gst_object_unref(interfacePlayerPriv->gstPrivateContext->pipeline);         /* Decreases the reference count on gstPrivateContext->pipeline, in this case it will become zero,
																the reference to gstPrivateContext->pipeline will be freed in gstreamer */
		interfacePlayerPriv->gstPrivateContext->pipeline = NULL;
	}
	if (interfacePlayerPriv->gstPrivateContext->bus)
	{
		gst_bus_remove_watch(interfacePlayerPriv->gstPrivateContext->bus);
		gst_object_unref(interfacePlayerPriv->gstPrivateContext->bus);              /* Decreases the reference count on gstPrivateContext->bus, in this case it will become zero,
																the reference to gstPrivateContext->bus will be freed in gstreamer */
		interfacePlayerPriv->gstPrivateContext->bus = NULL;
	}
	if(interfacePlayerPriv->gstPrivateContext->task_pool)
	{
		gst_object_unref(interfacePlayerPriv->gstPrivateContext->task_pool);
		interfacePlayerPriv->gstPrivateContext->task_pool = NULL;
	}

	if (interfacePlayerPriv->gstPrivateContext->positionQuery)
	{
		/* Decrease the refcount of the query. If the refcount reaches 0, the query will be freed */
		gst_query_unref(interfacePlayerPriv->gstPrivateContext->positionQuery);
		interfacePlayerPriv->gstPrivateContext->positionQuery = NULL;
	}

	//video decoder handle will change with new pipeline
	interfacePlayerPriv->gstPrivateContext->decoderHandleNotified = false;
	interfacePlayerPriv->gstPrivateContext->NumberOfTracks = 0;
}

/**
 * @brief wraps gst_element_get_name handling unnamed elements and resource freeing
 * @param[in] element a GstElement
 * @retval The name of element or "unnamed element" as a std::string
 */
static std::string SafeName(GstElement *element)
{
	std::string name;
	auto elementName = gst_element_get_name(element);
	if(elementName)
	{
		name = elementName;
		g_free((void *)elementName);
	}
	else
	{
		name = "unnamed element";
	}
	return name;
}

/**
 * @brief Generates a state description for gst target, next and pending state i.e. **not current state**.
 * @param[in] state  - the state of the current element
 * @param[in] start - a  char to place before the state text e.g. on open bracket
 * @param[in] end  - a char to place after the state text e.g. a close bracket
 * @param[in] currentState - the current state from the same element as 'state'
 * @param[in] parentState - the state of the parent, if there is one
 * @return  - "" unless state is 'interesting' otherwise *start* *state description* *end* e.g. {GST_STATE_READY}
 */
static std::string StateText(GstState state, char start, char end, GstState currentState, GstState parentState = GST_STATE_VOID_PENDING)
{
	if((state == GST_STATE_VOID_PENDING) || ((state == currentState) && ((state == parentState) || (parentState == GST_STATE_VOID_PENDING))))
	{
		return "";
	}
	else
	{
		std::string returnStringBuilder(1, start);
		returnStringBuilder += gst_element_state_get_name(state);
		returnStringBuilder += end;
		return returnStringBuilder;
	}
}

/**
 * @brief - returns a string describing pElementOrBin and its children (if any).
 * The top level elements name:state are shown along with any child elements in () separated by ,
 * State information is displayed as GST_STATE[GST_STATE_TARGET]{GST_STATE_NEXT}<GST_STATE_PENDING>
 * Target state, next state and pending state are not always shown.
 * Where GST_STATE_CHANGE for the element is not GST_STATE_CHANGE_SUCCESS an additional character is appended to the element name:
 GST_STATE_CHANGE_FAILURE: "!", GST_STATE_CHANGE_ASYNC:"~", GST_STATE_CHANGE_NO_PREROLL:"*"
 * @param[in] pElementOrBin - pointer to a gst element or bin
 * @param[in] pParent - parent (optional)
 * @param recursionCount - variable shared with self calls to limit recursion depth
 * @return - description string
 */
static std::string GetStatus(gpointer pElementOrBin, int& recursionCount, gpointer pParent = nullptr)
{
	recursionCount++;
	constexpr int RECURSION_LIMIT = 10;
	if(RECURSION_LIMIT < recursionCount)
	{
		return "recursion limit exceeded";
	}

	std::string returnStringBuilder("");
	if(nullptr !=pElementOrBin)
	{
		if(GST_IS_ELEMENT(pElementOrBin))
		{
			auto pElement = reinterpret_cast<_GstElement*>(pElementOrBin);

			bool validParent = (pParent != nullptr) && GST_IS_ELEMENT(pParent);

			returnStringBuilder += SafeName(pElement);
			GstState state;
			GstState statePending;
			auto changeStatus = gst_element_get_state(pElement, &state, &statePending, 0);
			switch(changeStatus)
			{
				case  GST_STATE_CHANGE_FAILURE:
					returnStringBuilder +="!";
					break;

				case  GST_STATE_CHANGE_SUCCESS:
					//no annotation
					break;

				case  GST_STATE_CHANGE_ASYNC:
					returnStringBuilder +="~";
					break;

				case  GST_STATE_CHANGE_NO_PREROLL:
					returnStringBuilder +="*";
					break;

				default:
					returnStringBuilder +="?";
					break;
			}

			returnStringBuilder += ":";

			returnStringBuilder += gst_element_state_get_name(state);

			returnStringBuilder += StateText(statePending, '<', '>', state,
											 validParent?GST_STATE_PENDING(pParent):GST_STATE_VOID_PENDING);
			returnStringBuilder += StateText(GST_STATE_TARGET(pElement), '[', ']', state,
											 validParent?GST_STATE_TARGET(pParent):GST_STATE_VOID_PENDING);
			returnStringBuilder += StateText(GST_STATE_NEXT(pElement), '{', '}', state,
											 validParent?GST_STATE_NEXT(pParent):GST_STATE_VOID_PENDING);
		}

		//note bin inherits from element so name bin name is also printed above, with state info where applicable
		if(GST_IS_BIN(pElementOrBin))
		{
			returnStringBuilder += " (";

			auto pBin = reinterpret_cast<_GstElement*>(pElementOrBin);
			bool first = true;
			for (auto currentListItem = GST_BIN_CHILDREN(pBin);
				 currentListItem;
				 currentListItem = currentListItem->next)
			{
				if(first)
				{
					first = false;
				}
				else
				{
					returnStringBuilder += ", ";
				}

				auto currentChildElement = currentListItem->data;
				if (nullptr != currentChildElement)
				{
					//Recursive function call to support nesting of gst elements up RECURSION_LIMIT
					returnStringBuilder += GetStatus(currentChildElement, recursionCount, pBin);
				}
			}
			returnStringBuilder += ")";
		}
	}
	recursionCount--;
	return returnStringBuilder;
}

static void LogStatus(GstElement* pElementOrBin)
{
	int recursionCount = 0;
	MW_LOG_MIL("InterfacePlayerRDK: %s Status: %s",SafeName(pElementOrBin).c_str(), GetStatus(pElementOrBin, recursionCount).c_str());
}


/**
 * @brief wraps gst_element_set_state and adds log messages where applicable
 * @param[in] element the GstElement whose state is to be changed
 * @param[in] targetState the GstState to apply to element
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 * @retval Result of the state change (from inner gst_element_set_state())
 */
static GstStateChangeReturn SetStateWithWarnings(GstElement *element, GstState targetState, bool profileActive)
{
	(void)profileActive;
	PI_PROFILE_SCOPE_IF("pipeline_set_state", profileActive);
	GstStateChangeReturn rc = GST_STATE_CHANGE_FAILURE;
	if(element)
	{
		//in a synchronous only transition gst_element_set_state can lockup if there are pipeline errors
		bool syncOnlyTransition = (targetState==GST_STATE_NULL)||(targetState==GST_STATE_READY);

		GstState current;																	/* To hold the current state of the element */
		GstState pending;																	/* Pending state, used in printing the pending state of the element */

		GstStateChangeReturn stateChangeReturn;
		stateChangeReturn = PI_PROFILE_GST_CALL_IF("gst_element_get_state", profileActive,
			gst_element_get_state(element, &current, &pending, 0));		/* Get the current playing state of the element with no blocking timeout,  this function is MT-safe */
		switch(stateChangeReturn)
		{
			case GST_STATE_CHANGE_FAILURE:
				MW_LOG_ERR("InterfacePlayerRDK: %s is in FAILURE state : current %s  pending %s", SafeName(element).c_str(),gst_element_state_get_name(current), gst_element_state_get_name(pending));
				LogStatus(element);
				break;
			case GST_STATE_CHANGE_SUCCESS:
				MW_LOG_DEBUG("InterfacePlayerRDK: %s is in success state : current %s  pending %s", SafeName(element).c_str(),gst_element_state_get_name(current), gst_element_state_get_name(pending));
				break;
			case GST_STATE_CHANGE_ASYNC:
				if(syncOnlyTransition)
				{
					MW_LOG_MIL("InterfacePlayerRDK: %s state is changing asynchronously : current %s  pending %s", SafeName(element).c_str(),gst_element_state_get_name(current), gst_element_state_get_name(pending));
					LogStatus(element);
				}
				break;
			default:
				MW_LOG_ERR("InterfacePlayerRDK: %s is in an unknown state", SafeName(element).c_str());
				break;
		}

		if(syncOnlyTransition)
		{
			MW_LOG_MIL("InterfacePlayerRDK: Attempting to set %s state to %s", SafeName(element).c_str(), gst_element_state_get_name(targetState));
		}
		else
		{
			MW_LOG_DEBUG("InterfacePlayerRDK: Attempting to set %s state to %s", SafeName(element).c_str(), gst_element_state_get_name(targetState));
		}
		rc = PI_PROFILE_GST_CALL_IF("gst_element_set_state", profileActive,
			gst_element_set_state(element, targetState));					/* Set the state of the element to the targetState, this function is MT-safe*/
		if(syncOnlyTransition)
		{
			MW_LOG_MIL("InterfacePlayerRDK: %s state set to %s",  SafeName(element).c_str(), gst_element_state_get_name(targetState));
		}
		else
		{
			MW_LOG_DEBUG(" InterfacePlayerRDK: %s state set to %s, rc:%d",  SafeName(element).c_str(), gst_element_state_get_name(targetState), rc);
		}
	}
	else
	{
		MW_LOG_ERR("InterfacePlayerRDK: Attempted to set the state of a null pointer");
	}
	return rc;
}


void InterfacePlayerRDK::TearDownStream(int type)
{
	PI_PLAYER_PROFILE_SCOPE("stream_teardown");
	{
		std::lock_guard<std::mutex> teardownLock(interfacePlayerPriv->gstPrivateContext->mTeardownMutex);
		interfacePlayerPriv->gstPrivateContext->mTeardownInProgress = true;
	}
	{
		PI_PROFILE_CALLOUT("client_callback::TearDown");
		tearDownCb(true, type);
	}
	gst_media_stream* stream = &interfacePlayerPriv->gstPrivateContext->stream[type];
	RemoveProbe(type);
	stream->bufferUnderrun = false;
	stream->eosReached = false;

	GstMediaType mediaType = static_cast<GstMediaType>(type);

	pthread_mutex_lock(&stream->sourceLock);
	if ((stream->format != GST_FORMAT_INVALID) ||
		(mediaType == eGST_MEDIATYPE_SUBTITLE && interfacePlayerPriv->gstPrivateContext->usingClosedCaptionsControl))
	{
		if (interfacePlayerPriv->gstPrivateContext->pipeline)
		{
			interfacePlayerPriv->gstPrivateContext->buffering_in_progress = false;   /* stopping pipeline, don't want to change state if GST_MESSAGE_ASYNC_DONE message comes in */
			/* set the playbin state to NULL before detach it */
			if (stream->sinkbin)
			{
				GstStateChangeReturn nullRc = SetStateWithWarnings(GST_ELEMENT(stream->sinkbin), GST_STATE_NULL, PI_PLAYER_PROFILE_ACTIVE());
				if (GST_STATE_CHANGE_FAILURE == nullRc)
				{
					MW_LOG_ERR("InterfacePlayerRDK::TearDownStream: Failed to set NULL state for sinkbin");
				}
				else
				{
					/* A SUCCESS/ASYNC return here only reflects local GStreamer bookkeeping; for
					 * server-backed sinks (e.g. Rialto) the decoder/session release happens over IPC
					 * and is not guaranteed to be complete when this call returns. Always confirm
					 * NULL is actually reached (bounded) before a new decoder tries to acquire the
					 * same resource, instead of only doing so when the return is ASYNC. */
					GstState current, pending;
					gint retryCnt = GST_ELEMENT_GET_STATE_RETRY_CNT_MAX;
					do
					{
						(void)gst_element_get_state(GST_ELEMENT(stream->sinkbin), &current, &pending, 100 * GST_MSECOND);
					}
					while ((current != GST_STATE_NULL) && (--retryCnt > 0));
					if (current != GST_STATE_NULL)
					{
						MW_LOG_ERR("InterfacePlayerRDK::TearDownStream: sinkbin stopped abruptly, did not reach NULL (current=%s) - forcing synchronous reset before next decoder configuration", gst_element_state_get_name(current));
						gst_element_set_state(GST_ELEMENT(stream->sinkbin), GST_STATE_NULL);
					}
				}
				if (!gst_bin_remove(GST_BIN(interfacePlayerPriv->gstPrivateContext->pipeline), GST_ELEMENT(stream->sinkbin)))			/* Removes the sinkbin element from the pipeline */
				{
					MW_LOG_ERR("InterfacePlayerRDK::TearDownStream:  Unable to remove sinkbin from pipeline");
				}
			}
			else
			{
				MW_LOG_WARN("InterfacePlayerRDK::TearDownStream:  sinkbin = NULL, skip remove sinkbin from pipeline");
			}
		}
		//After sinkbin is removed from pipeline, a new decoder handle may be generated
		if (((mediaType == eGST_MEDIATYPE_VIDEO) && !interfacePlayerPriv->gstPrivateContext->usingClosedCaptionsControl) ||
			((mediaType == eGST_MEDIATYPE_SUBTITLE) && interfacePlayerPriv->gstPrivateContext->usingClosedCaptionsControl))
		{
			interfacePlayerPriv->gstPrivateContext->decoderHandleNotified = false;
		}
		stream->format = GST_FORMAT_INVALID;
		interfacePlayerPriv->gstPrivateContext->usingClosedCaptionsControl = false;
		g_clear_object(&stream->sinkbin);
		g_clear_object(&stream->source);
		stream->sourceConfigured = false;
	}
	pthread_mutex_unlock(&stream->sourceLock);
	if (mediaType == eGST_MEDIATYPE_VIDEO)
	{
		g_clear_object(&interfacePlayerPriv->gstPrivateContext->video_dec);
		g_clear_object(&interfacePlayerPriv->gstPrivateContext->video_sink);
	}
	else if (mediaType == eGST_MEDIATYPE_AUDIO)
	{
		g_clear_object(&interfacePlayerPriv->gstPrivateContext->audio_dec);
		g_clear_object(&interfacePlayerPriv->gstPrivateContext->audio_sink);
	}
	else if (mediaType == eGST_MEDIATYPE_SUBTITLE)
	{
		g_clear_object(&interfacePlayerPriv->gstPrivateContext->subtitle_sink);
		pthread_mutex_lock(&stream->sourceLock);
		if (stream->sinkbin)
		{
			/* This sinkbin was skipped by the main teardown block above (format was already
			 * INVALID, or usingClosedCaptionsControl was already cleared by another media
			 * type's teardown in this same call sequence) - clearing the reference without
			 * first requesting GST_STATE_NULL never runs the Rialto sink's teardown handler,
			 * so the underlying RialtoServer session for it is leaked. Tear it down properly
			 * before dropping the reference. */
			MW_LOG_WARN("InterfacePlayerRDK::TearDownStream: CC sinkbin still assigned, tearing down before clearing");
			if (interfacePlayerPriv->gstPrivateContext->pipeline)
			{
				GstStateChangeReturn nullRc = SetStateWithWarnings(GST_ELEMENT(stream->sinkbin), GST_STATE_NULL, PI_PLAYER_PROFILE_ACTIVE());
				if (GST_STATE_CHANGE_FAILURE != nullRc)
				{
					GstState current, pending;
					gint retryCnt = GST_ELEMENT_GET_STATE_RETRY_CNT_MAX;
					do
					{
						gst_element_get_state(GST_ELEMENT(stream->sinkbin), &current, &pending, 100 * GST_MSECOND);
					}
					while ((current != GST_STATE_NULL) && (--retryCnt > 0));

					if (current != GST_STATE_NULL)
					{
						MW_LOG_ERR("InterfacePlayerRDK::TearDownStream: CC sinkbin did not reach NULL (current=%s), forcing", gst_element_state_get_name(current));
						gst_element_set_state(GST_ELEMENT(stream->sinkbin), GST_STATE_NULL);
					}
				}
				if (!gst_bin_remove(GST_BIN(interfacePlayerPriv->gstPrivateContext->pipeline), GST_ELEMENT(stream->sinkbin)))
				{
					MW_LOG_INFO("InterfacePlayerRDK::TearDownStream: Unable to remove CC sinkbin from pipeline");
				}
			}
			g_clear_object(&stream->sinkbin);
		}
		if (stream->source)
		{
			MW_LOG_WARN("InterfacePlayerRDK::TearDownStream: CC source still assigned, clearing");
			g_clear_object(&stream->source);
		}
		pthread_mutex_unlock(&stream->sourceLock);
	}
	{
		PI_PROFILE_CALLOUT("client_callback::TearDown");
		tearDownCb(false, mediaType);
	}
	{
		std::lock_guard<std::mutex> teardownLock(interfacePlayerPriv->gstPrivateContext->mTeardownMutex);
		interfacePlayerPriv->gstPrivateContext->mTeardownInProgress = false;
	}
	interfacePlayerPriv->gstPrivateContext->mTeardownCV.notify_all();

	MW_LOG_MIL("InterfacePlayerRDK::TearDownStream: exit mediaType = %d", mediaType);
}

void InterfacePlayerRDK::Stop(bool keepLastFrame)
{
	std::lock_guard<std::mutex> lock(mMutex);
	PI_PLAYER_PROFILE_SCOPE("player_stop");
	interfacePlayerPriv->gstPrivateContext->StopConfigureToFirstFrameProfile();
	/*  make the execution of this function more deterministic and
	 *  reduce scope for potential pipeline lockups*/

	{
		std::lock_guard<std::mutex> bufferingLock(interfacePlayerPriv->gstPrivateContext->bufferingTimeoutMutex);
		interfacePlayerPriv->gstPrivateContext->bufferingTimeoutControl.disable();
	}
	interfacePlayerPriv->gstPrivateContext->syncControl.disable();
	interfacePlayerPriv->gstPrivateContext->aSyncControl.disable();
	std::unique_lock<std::mutex> sourceSetupLock(mSourceSetupMutex);
	mSourceSetupCV.notify_all();
	if(interfacePlayerPriv->gstPrivateContext->bus)
	{
		gst_bus_remove_watch(interfacePlayerPriv->gstPrivateContext->bus);           /* Remove the watch from bus so that gstreamer no longer sends messages to it */
	}

	if(!keepLastFrame)
	{
		interfacePlayerPriv->gstPrivateContext->firstFrameReceived = false;
		interfacePlayerPriv->gstPrivateContext->firstVideoFrameReceived = false;
		interfacePlayerPriv->gstPrivateContext->firstAudioFrameReceived = false ;
	}
	CancelPendingCallbacks();
	/* Prevent potential side effects of injecting EOS and
	 * make the stop process more deterministic by:
	 1) Confirming that bus handlers (disabled above) have completed
	 2) disabling and disconnecting signals
	 3) confirming that all signal handlers have completed.
	 * This should complete very quickly and
	 * should not have a significant performance impact.*/
	interfacePlayerPriv->gstPrivateContext->syncControl.waitForDone(50, "bus_sync_handler");
	interfacePlayerPriv->gstPrivateContext->aSyncControl.waitForDone(50, "bus_message");
	interfacePlayerPriv->gstPrivateContext->bufferingTimeoutControl.waitForDone(50, "buffering_timeout");
	interfacePlayerPriv->gstPrivateContext->callbackControl.disable();
	DisconnectSignals();
	interfacePlayerPriv->gstPrivateContext->aSyncControl.waitForDone(100, "callback handler");

	// Remove probes before setting the pipeline to NULL
	RemoveProbes();

	if (interfacePlayerPriv->gstPrivateContext->pipeline)
	{
		const auto EOSMode = m_gstConfigParam->eosInjectionMode;
		if(GstEOS_INJECTION_MODE_STOP_ONLY == EOSMode)
		{
			//Ensure prompt transition to GST_STATE_NULL
			GstPlayer_SignalEOS(interfacePlayerPriv->gstPrivateContext, PI_PLAYER_PROFILE_ACTIVE());
		}

		interfacePlayerPriv->gstPrivateContext->buffering_in_progress = false;   /* stopping pipeline, don't want to change state if GST_MESSAGE_ASYNC_DONE message comes in */
		SetStateWithWarnings(interfacePlayerPriv->gstPrivateContext->pipeline, GST_STATE_NULL, PI_PLAYER_PROFILE_ACTIVE());
		MW_LOG_MIL(" InterfacePlayerRDK: Pipeline state set to null");
	}
	if(PlayerExternalsInterface::IsPlayerExternalsInterfaceInstanceActive())
	{
		std::shared_ptr<PlayerExternalsInterface> pInstance = PlayerExternalsInterface::GetPlayerExternalsInterfaceInstance();
		pInstance->setGstElement((GstElement *)(NULL));
	}
	for(int i = 0; i<GST_TRACK_COUNT;i++)
	{
		TearDownStream((int(i)));
	}
	DestroyPipeline();
	interfacePlayerPriv->gstPrivateContext->rate = GST_NORMAL_PLAY_RATE;
	interfacePlayerPriv->gstPrivateContext->lastKnownPTS = 0;
	interfacePlayerPriv->gstPrivateContext->segmentStart = 0;
	interfacePlayerPriv->gstPrivateContext->paused = false;
	interfacePlayerPriv->gstPrivateContext->pipelineState = GST_STATE_NULL;
	// Reset mute and volume params
	interfacePlayerPriv->gstPrivateContext->audioMuted = false;
	interfacePlayerPriv->gstPrivateContext->videoMuted = false;
	interfacePlayerPriv->gstPrivateContext->subtitleMuted = false;
	interfacePlayerPriv->gstPrivateContext->audioVolume = 1.0;
}


/**
 *  @brief CancelPendingCallbacks - cancel idle/timer callbacks scheduled against this instance
 */
void InterfacePlayerRDK::CancelPendingCallbacks()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::CancelPendingCallbacks");
	IdleTaskRemove(interfacePlayerPriv->gstPrivateContext->firstProgressCallbackIdleTask);

	this->TimerRemove(interfacePlayerPriv->gstPrivateContext->periodicProgressCallbackIdleTaskId, "periodicProgressCallbackIdleTaskId");
	if (interfacePlayerPriv->gstPrivateContext->bufferingTimeoutTimerId)
	{
		MW_LOG_MIL("InterfacePlayerRDK: Remove bufferingTimeoutTimerId %d", interfacePlayerPriv->gstPrivateContext->bufferingTimeoutTimerId);
		g_source_remove(interfacePlayerPriv->gstPrivateContext->bufferingTimeoutTimerId);
		interfacePlayerPriv->gstPrivateContext->bufferingTimeoutTimerId = PLAYER_TASK_ID_INVALID;
	}
	if (interfacePlayerPriv->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId)
	{
		MW_LOG_MIL("InterfacePlayerRDK: Remove ptsCheckForEosCallbackIdleTaskId %d",interfacePlayerPriv->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId);
		g_source_remove(interfacePlayerPriv->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId);
		interfacePlayerPriv->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId = PLAYER_TASK_ID_INVALID;
	}
	if (interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending)
	{
		MW_LOG_MIL("InterfacePlayerRDK: Remove eosCallbackIdleTaskId %d",interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId);
		g_source_remove(interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId);
		interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending = false;
		interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId = PLAYER_TASK_ID_INVALID;
	}
	if (interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskPending)
	{
		MW_LOG_MIL("InterfacePlayerRDK: Remove firstFrameCallbackIdleTaskId %d",interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskId);
		g_source_remove(interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskId);
		interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskPending = false;
		interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskId = PLAYER_TASK_ID_INVALID;
	}
	IdleTaskRemove(interfacePlayerPriv->gstPrivateContext->firstVideoFrameDisplayedCallbackTask);
	// Wait for any idle callback already running on the main loop thread to finish
	// before the caller frees player state (g_source_remove alone won't wait for it).
	idleCallbackControl.waitForDone(100, "idle callback handler");
}

void InterfacePlayerRDK::ResetGstEvents()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::ResetGstEvents");
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		interfacePlayerPriv->gstPrivateContext->stream[i].resetPosition = true;
		// Pipeline is already flushed, no need to send seek event again
		interfacePlayerPriv->gstPrivateContext->stream[i].pendingSeek = false;
		interfacePlayerPriv->gstPrivateContext->stream[i].eosReached = false;
		interfacePlayerPriv->gstPrivateContext->stream[i].firstBufferProcessed = false;
	}

}

void InterfacePlayerRDK::SetPendingSeek(bool state)
{
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		interfacePlayerPriv->gstPrivateContext->stream[i].pendingSeek = state;
	}
}

bool InterfacePlayerRDK::GetTrickTeardown()
{
	return trickTeardown;
}

void InterfacePlayerRDK::SetTrickTearDown(bool state)
{
	trickTeardown = state;
}

/**
 *  @brief IdleTaskRemove - remove an async task in a thread safe manner, if it is queued
 */
bool InterfacePlayerRDK::IdleTaskRemove(GstTaskControlData& taskDetails)
{
	bool ret = false;
	std::lock_guard<std::mutex> lock(interfacePlayerPriv->gstPrivateContext->TaskControlMutex);

	if (0 != taskDetails.taskID)
	{
		MW_LOG_INFO("InterfacePlayerRDK: Remove task <%.50s> with ID %d", taskDetails.taskName.c_str(), taskDetails.taskID);
		g_source_remove(taskDetails.taskID);
		taskDetails.taskID = 0;
		ret = true;
	}
	else
	{
		MW_LOG_TRACE("InterfacePlayerRDK: Task already removed <%.50s>, with ID %d", taskDetails.taskName.c_str(), taskDetails.taskID);
	}
	taskDetails.taskIsPending = false;
	return ret;
}

bool InterfacePlayerRDK::IsUsingRialtoSink()
{
	if (interfacePlayerPriv->gstPrivateContext)
	{
		return interfacePlayerPriv->gstPrivateContext->usingRialtoSink;
	}
	return false;
}

/**
 *  @brief Flush cached GstBuffers and set seek position & rate
 */
bool InterfacePlayerRDK::Flush(double position, int rate, bool shouldTearDown, bool isAppSeek)
{
	PI_PLAYER_PROFILE_SCOPE("player_flush");
	const gint64 flushStartUs = g_get_monotonic_time();
	GstState aud_current;
	GstState aud_pending;
	GstState current = GST_STATE_VOID_PENDING;
	GstState pending = GST_STATE_VOID_PENDING;

	gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO];
	bool pipelineSeekRan = false;
	gboolean seekSucceeded = FALSE;
	bool bAsyncModify = false;
	double playRate = 1.0;
	auto logFlushExit = [&](const char *outcome, bool result)
	{
		GstElement *pipeline = interfacePlayerPriv->gstPrivateContext->pipeline;
		const char *currentState = pipeline ? gst_element_state_get_name(GST_STATE(pipeline)) : "NULL";
		const char *pendingState = pipeline ? gst_element_state_get_name(GST_STATE_PENDING(pipeline)) : "NULL";
		const char *seekResult = !pipelineSeekRan ? "not-run" : (seekSucceeded ? "success" : "failure");
		MW_LOG_MIL("InterfacePlayerRDK: Flush exit elapsed_ms=%" G_GINT64_FORMAT
				   " outcome=%s result=%d current=%s pending=%s pipelineSeek=%s"
				   " position=%f rate=%d playRate=%f shouldTearDown=%d isAppSeek=%d"
				   " usingRialtoSink=%d bAsyncModify=%d videoPendingSeek=%d audioPendingSeek=%d",
				   (g_get_monotonic_time() - flushStartUs) / G_TIME_SPAN_MILLISECOND,
				   outcome, result, currentState, pendingState, seekResult, position, rate,
				   playRate, shouldTearDown, isAppSeek, interfacePlayerPriv->gstPrivateContext->usingRialtoSink,
				   bAsyncModify, interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO].pendingSeek,
				   interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].pendingSeek);
		return result;
	};
	GstElement *pipelineAtEntry = interfacePlayerPriv->gstPrivateContext->pipeline;
	MW_LOG_MIL("InterfacePlayerRDK: Flush entry elapsed_ms=0 current=%s pending=%s position=%f rate=%d"
			   " shouldTearDown=%d isAppSeek=%d usingRialtoSink=%d seekFlags=GST_SEEK_FLAG_FLUSH"
			   " videoPendingSeek=%d audioPendingSeek=%d",
			   pipelineAtEntry ? gst_element_state_get_name(GST_STATE(pipelineAtEntry)) : "NULL",
			   pipelineAtEntry ? gst_element_state_get_name(GST_STATE_PENDING(pipelineAtEntry)) : "NULL",
			   position, rate, shouldTearDown, isAppSeek, interfacePlayerPriv->gstPrivateContext->usingRialtoSink,
			   interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO].pendingSeek,
			   interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].pendingSeek);
	interfacePlayerPriv->gstPrivateContext->rate = rate;
	interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO].bufferUnderrun = false;
	interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].bufferUnderrun = false;
	if (interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending)
	{
		MW_LOG_MIL("InterfacePlayerRDK: Remove eosCallbackIdleTaskId %d", interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId);
		g_source_remove(interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId);
		interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId = PLAYER_TASK_ID_INVALID;
		interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending = false;

	}
	if (interfacePlayerPriv->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId)
	{
		MW_LOG_MIL("InterfacePlayerRDK: Remove ptsCheckForEosCallbackIdleTaskId %d", interfacePlayerPriv->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId);
		g_source_remove(interfacePlayerPriv->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId);
		interfacePlayerPriv->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId = PLAYER_TASK_ID_INVALID;

	}
	if (interfacePlayerPriv->gstPrivateContext->bufferingTimeoutTimerId)
	{
		MW_LOG_MIL("InterfacePlayerRDK: Remove bufferingTimeoutTimerId %d", interfacePlayerPriv->gstPrivateContext->bufferingTimeoutTimerId);
		g_source_remove(interfacePlayerPriv->gstPrivateContext->bufferingTimeoutTimerId);
		interfacePlayerPriv->gstPrivateContext->bufferingTimeoutTimerId = PLAYER_TASK_ID_INVALID;

	}

	// If the pipeline is not setup, we will cache the value for later
	SetSeekPosition(position);

	if (interfacePlayerPriv->gstPrivateContext->pipeline == NULL)
	{
		MW_LOG_WARN("InterfacePlayerRDK: Pipeline is NULL");
		return logFlushExit("pipeline-null", false);
	}
	if (!interfacePlayerPriv->gstPrivateContext->usingRialtoSink)
	{
		bAsyncModify = interfacePlayerPriv->socInterface->DisableAsyncAudio(interfacePlayerPriv->gstPrivateContext->audio_sink, rate, isAppSeek);
		// Send EOS to audio sink to prevent flush getting blocked waiting for preroll
		if (interfacePlayerPriv->gstPrivateContext->audio_sink)
		{
			GstPlayer_SignalEOS(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO], PI_PLAYER_PROFILE_ACTIVE());
		}
	}
	GstStateChangeReturn ret;
	ret = PI_PROFILE_GST_CALL("gst_element_get_state",
		gst_element_get_state(interfacePlayerPriv->gstPrivateContext->pipeline, &current, &pending, 100 * GST_MSECOND));
	if ((current != GST_STATE_PLAYING && current != GST_STATE_PAUSED) || ret == GST_STATE_CHANGE_FAILURE)
	{
		MW_LOG_WARN("InterfacePlayerRDK: Pipeline state %s, ret %u", gst_element_state_get_name(current), ret);
		if (shouldTearDown)
		{
			MW_LOG_WARN("InterfacePlayerRDK: Pipeline is not in playing/paused state, hence resetting it");
			if (rate > GST_NORMAL_PLAY_RATE)
			{
				SetTrickTearDown(true);
			}

			{
				PI_PROFILE_CALLOUT("client_callback::Stop");
				stopCallback(true);
			}
			// Set the rate back to the original value if it was an recovery Stop() call
			interfacePlayerPriv->gstPrivateContext->rate = rate;
		}
		return logFlushExit("pipeline-state-invalid", false);
	}

	else
	{
		/* pipeline may enter paused state even when audio decoder is not ready, check again */
		if (interfacePlayerPriv->gstPrivateContext->audio_dec)
		{
			ret = PI_PROFILE_GST_CALL("gst_element_get_state",
				gst_element_get_state(interfacePlayerPriv->gstPrivateContext->audio_dec, &aud_current, &aud_pending, 0));
			if ((aud_current != GST_STATE_PLAYING && aud_current != GST_STATE_PAUSED) || ret == GST_STATE_CHANGE_FAILURE)
			{
				if (shouldTearDown)
				{
					MW_LOG_WARN("InterfacePlayerRDK: Pipeline is in playing/paused state, but audio_dec is in %s state, resetting it ret %u",
								gst_element_state_get_name(aud_current), ret);
					stopCallback(true);
					// Set the rate back to the original value if it was an recovery Stop() call
					interfacePlayerPriv->gstPrivateContext->rate = rate;
					return logFlushExit("audio-decoder-state-invalid", false);
				}
			}
		}
		MW_LOG_MIL("InterfacePlayerRDK: Pipeline is in %s state position %f ret %d", gst_element_state_get_name(current), position, ret);
	}
	/* Disabling the flush flag to avoid */
	/* flush call again (which may cause freeze sometimes)      */
	/* from SendGstEvents() API.
	 */
	ResetGstEvents();
	MW_LOG_MIL("InterfacePlayerRDK: Pipeline flush seek - start = %f rate = %d", position, rate);
	if (eGST_MEDIAFORMAT_PROGRESSIVE == static_cast<GstMediaFormat>(m_gstConfigParam->media))
	{
		playRate = rate;
	}

	if ((stream->format == GST_FORMAT_ISO_BMFF) && (eGST_MEDIAFORMAT_PROGRESSIVE != static_cast<GstMediaFormat>(m_gstConfigParam->media)))
	{
		if ((interfacePlayerPriv->socInterface->IsSimulatorSink() || interfacePlayerPriv->gstPrivateContext->usingRialtoSink) && rate != GST_NORMAL_PLAY_RATE)
		{
			MW_LOG_INFO("Resetting seek position to zero");
			position = 0;
		}
	}
	pipelineSeekRan = true;
	seekSucceeded = PI_PROFILE_GST_CALL("gst_element_seek",
		gst_element_seek(interfacePlayerPriv->gstPrivateContext->pipeline, playRate, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH, GST_SEEK_TYPE_SET,
						 position * GST_SECOND, GST_SEEK_TYPE_NONE, GST_CLOCK_TIME_NONE));
	if (!seekSucceeded)
	{
		MW_LOG_ERR("Seek failed");
		SetPendingSeek(true);
		//Save the updated seek position
		SetSeekPosition(position);
	}

	if ((interfacePlayerPriv->gstPrivateContext->usingRialtoSink) &&
		(interfacePlayerPriv->gstPrivateContext->audio_sink) &&
		(rate != GST_NORMAL_PLAY_RATE))
	{
		/* 
		 * If trickplay, avoid tearing down the pipeline in ConfigurePipeline(),
		 * by bringing the audio pipeline out of pre-roll which would block streaming.
		 */
		MW_LOG_INFO("Trickplay rate %d - send eos to audio sink", rate);
		GstPlayer_SignalEOS(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO], PI_PLAYER_PROFILE_ACTIVE());
	}

	if(bAsyncModify)
	{
		interfacePlayerPriv->socInterface->SetSinkAsync(interfacePlayerPriv->gstPrivateContext->audio_sink, (gboolean)TRUE);
	}
	interfacePlayerPriv->gstPrivateContext->eosSignalled = false;
	interfacePlayerPriv->gstPrivateContext->numberOfVideoBuffersSent = 0;
	return logFlushExit("complete", true);
}
void InterfacePlayerPriv::SignalConnect(gpointer instance, const gchar *detailed_signal, GCallback c_handler, gpointer data)
{
	{
		const std::lock_guard<std::mutex> lock(gstPrivateContext->mSignalVectorAccessMutex);
		auto id = g_signal_connect(instance, detailed_signal, c_handler, data);
		if(0<id)
		{
			MW_LOG_MIL("InterfacePlayerRDK: Connected %s", detailed_signal);
			GstPlayerPriv::CallbackData Identifier{instance, id, detailed_signal};
			gstPrivateContext->mCallBackIdentifiers.push_back(std::move(Identifier));
		}
		else
		{
			MW_LOG_WARN("InterfacePlayerRDK: Could not connect %s", detailed_signal);
		}
	}
	gstPrivateContext->callbackControl.enable();
}

static gboolean gstappsrc_seek(void *src, guint64 offset, void* _this)
{
	InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK*)_this;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER(privatePlayer->gstPrivateContext->callbackControl, TRUE);
	MW_LOG_TRACE("appsrc %p seek-signal - offset %" G_GUINT64_FORMAT, src, offset);
	return TRUE;
}
/* ---------------------------------------------------------------------------------------------
 * Tune profiling helpers.
 * Observation only: they add pad probes, signal loggers and log lines and never change pipeline
 * behaviour. Everything is reported through PILogTuneProfileEvent / PITuneProfileCount, which are
 * silent unless a tune profile window is open. Probes and handlers capture no player pointer, so
 * they stay safe if they fire while the pipeline is being torn down.
 * --------------------------------------------------------------------------------------------- */
static const unsigned kGstProfileMaxEventsPerPad = 12;
static const unsigned kGstProfileBuffersLoggedIndividually = 8;
static const unsigned kGstProfileMaxBuffersPerPad = 48;
static const unsigned kGstProfileMaxBusStreamStatus = 60;
static const unsigned kGstProfileMaxTopologyElements = 150;

static const char* GstProfileObjectName(GstObject* object)
{
	const gchar* name = object ? GST_OBJECT_NAME(object) : nullptr;
	return name ? name : "unknown";
}

struct GstProfileFlowTrace
{
	explicit GstProfileFlowTrace(const char* traceLabel) : label(traceLabel ? traceLabel : ""), buffers(0), events(0), bytes(0) {}
	std::string label;
	std::atomic<unsigned> buffers;
	std::atomic<unsigned> events;
	std::atomic<guint64> bytes;
};

static void GstProfileFlowTraceDestroy(gpointer data)
{
	delete static_cast<GstProfileFlowTrace*>(data);
}

/* Logs serialized events and the first buffers crossing a pad, then removes itself. */
static GstPadProbeReturn GstProfileFlowProbeCallback(GstPad* pad, GstPadProbeInfo* info, gpointer data)
{
	auto* trace = static_cast<GstProfileFlowTrace*>(data);
	if (!trace || !PIIsTuneProfileActive())
	{
		return GST_PAD_PROBE_REMOVE;
	}
	char detail[256];
	if (info->type & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM)
	{
		GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
		if (event && trace->events.fetch_add(1) < kGstProfileMaxEventsPerPad)
		{
			char extra[96] = "";
			if (GST_EVENT_TYPE(event) == GST_EVENT_CAPS)
			{
				GstCaps* caps = nullptr;
				gst_event_parse_caps(event, &caps);
				if (caps && gst_caps_get_size(caps) > 0)
				{
					snprintf(extra, sizeof(extra), " caps=%s", gst_structure_get_name(gst_caps_get_structure(caps, 0)));
				}
			}
			snprintf(detail, sizeof(detail), "pad=%s event=%s%s", trace->label.c_str(), GST_EVENT_TYPE_NAME(event), extra);
			PILogTuneProfileEvent("gst_pad_event", detail);
		}
	}
	else if (info->type & GST_PAD_PROBE_TYPE_BUFFER_LIST)
	{
		GstBufferList* list = GST_PAD_PROBE_INFO_BUFFER_LIST(info);
		if (list && trace->buffers.fetch_add(gst_buffer_list_length(list)) == 0)
		{
			snprintf(detail, sizeof(detail), "pad=%s buffer_list_length=%u", trace->label.c_str(), gst_buffer_list_length(list));
			PILogTuneProfileEvent("gst_pad_buffer", detail);
		}
	}
	else if (info->type & GST_PAD_PROBE_TYPE_BUFFER)
	{
		GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
		if (buffer)
		{
			const unsigned count = trace->buffers.fetch_add(1) + 1;
			const gsize size = gst_buffer_get_size(buffer);
			const guint64 totalBytes = trace->bytes.fetch_add(size) + size;
			if (count <= kGstProfileBuffersLoggedIndividually || count == 16 || count == 32)
			{
				snprintf(detail, sizeof(detail),
					"pad=%s n=%u size=%" G_GSIZE_FORMAT " total_bytes=%" G_GUINT64_FORMAT " pts_ms=%" G_GUINT64_FORMAT " key=%d",
					trace->label.c_str(), count, size, totalBytes,
					GST_BUFFER_PTS_IS_VALID(buffer) ? static_cast<guint64>(GST_BUFFER_PTS(buffer) / GST_MSECOND) : G_MAXUINT64,
					GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_DELTA_UNIT) ? 0 : 1);
				PILogTuneProfileEvent("gst_pad_buffer", detail);
			}
			if (count >= kGstProfileMaxBuffersPerPad)
			{
				return GST_PAD_PROBE_REMOVE;
			}
		}
	}
	return GST_PAD_PROBE_OK;
}

static void GstProfileAttachFlowProbe(GstElement* element, const char* padName, const char* label)
{
	if (!element || !PIIsTuneProfileActive())
	{
		return;
	}
	GstPad* pad = gst_element_get_static_pad(element, padName);
	if (!pad)
	{
		return;
	}
	auto* trace = new GstProfileFlowTrace(label);
	const GstPadProbeType mask = static_cast<GstPadProbeType>(
		GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM);
	if (!gst_pad_add_probe(pad, mask, GstProfileFlowProbeCallback, trace, GstProfileFlowTraceDestroy))
	{
		delete trace;
	}
	gst_object_unref(pad);
}

static void GstProfileOnElementPadAdded(GstElement* element, GstPad* pad, gpointer)
{
	char detail[160];
	snprintf(detail, sizeof(detail), "element=%s pad=%s",
		GstProfileObjectName(GST_OBJECT(element)), GstProfileObjectName(GST_OBJECT(pad)));
	PILogTuneProfileEvent("gst_element_pad_added", detail);
}

static void GstProfileOnElementNoMorePads(GstElement* element, gpointer)
{
	PILogTuneProfileEvent("gst_element_no_more_pads", GstProfileObjectName(GST_OBJECT(element)));
}

/* Logs creation of every element decodebin builds inside a per-track playbin, plus its pad/no-more-pads
 * signals, and attaches flow probes to the DRM decryptor (the element that blocks on the license). */
static void GstProfileOnElementSetup(void* playbin, GstElement* element)
{
	if (!element || !PIIsTuneProfileActive())
	{
		return;
	}
	GstElementFactory* factory = gst_element_get_factory(element);
	const char* elementName = GstProfileObjectName(GST_OBJECT(element));
	const char* playbinName = GstProfileObjectName(static_cast<GstObject*>(playbin));
	char detail[256];
	snprintf(detail, sizeof(detail), "playbin=%s element=%s factory=%s",
		playbinName, elementName, factory ? GST_OBJECT_NAME(factory) : "none");
	PILogTuneProfileEvent("gst_element_setup", detail);
	g_signal_connect(element, "pad-added", G_CALLBACK(GstProfileOnElementPadAdded), nullptr);
	g_signal_connect(element, "no-more-pads", G_CALLBACK(GstProfileOnElementNoMorePads), nullptr);
	if (gst_StartsWith(elementName, GstPluginNamePR) || gst_StartsWith(elementName, GstPluginNameWV) ||
		gst_StartsWith(elementName, GstPluginNameCK) || gst_StartsWith(elementName, GstPluginNameVMX))
	{
		char label[128];
		snprintf(label, sizeof(label), "%s/%s.sink", playbinName, elementName);
		GstProfileAttachFlowProbe(element, "sink", label);
		snprintf(label, sizeof(label), "%s/%s.src", playbinName, elementName);
		GstProfileAttachFlowProbe(element, "src", label);
	}
}

/* Logs bus messages the player does not otherwise record: they explain async state changes, latency,
 * buffering and any warning raised by an element while the pipeline prerolls. */
static void GstProfileLogBusMessage(GstMessage* msg)
{
	if (!msg || !PIIsTuneProfileActive())
	{
		return;
	}
	const GstMessageType type = GST_MESSAGE_TYPE(msg);
	const char* source = GstProfileObjectName(GST_MESSAGE_SRC(msg));
	char detail[256];
	switch (type)
	{
		case GST_MESSAGE_ERROR:
		case GST_MESSAGE_WARNING:
		case GST_MESSAGE_INFO:
		{
			GError* error = nullptr;
			gchar* debug = nullptr;
			if (type == GST_MESSAGE_ERROR)
			{
				gst_message_parse_error(msg, &error, &debug);
			}
			else if (type == GST_MESSAGE_WARNING)
			{
				gst_message_parse_warning(msg, &error, &debug);
			}
			else
			{
				gst_message_parse_info(msg, &error, &debug);
			}
			snprintf(detail, sizeof(detail), "type=%s src=%s text=%.150s",
				GST_MESSAGE_TYPE_NAME(msg), source, (error && error->message) ? error->message : "none");
			PILogTuneProfileEvent("gst_bus_message", detail);
			if (error)
			{
				g_error_free(error);
			}
			g_free(debug);
			break;
		}
		case GST_MESSAGE_BUFFERING:
		{
			gint percent = 0;
			gst_message_parse_buffering(msg, &percent);
			snprintf(detail, sizeof(detail), "type=BUFFERING src=%s percent=%d", source, percent);
			PILogTuneProfileEvent("gst_bus_message", detail);
			break;
		}
		case GST_MESSAGE_STREAM_STATUS:
		{
			if (PITuneProfileCount("bus_stream_status") <= kGstProfileMaxBusStreamStatus)
			{
				GstStreamStatusType status = GST_STREAM_STATUS_TYPE_CREATE;
				GstElement* owner = nullptr;
				gst_message_parse_stream_status(msg, &status, &owner);
				snprintf(detail, sizeof(detail), "type=STREAM_STATUS src=%s owner=%s status=%d",
					source, GstProfileObjectName(GST_OBJECT(owner)), static_cast<int>(status));
				PILogTuneProfileEvent("gst_bus_message", detail);
			}
			break;
		}
		case GST_MESSAGE_ELEMENT:
		{
			if (!gst_StartsWith(source, "rialtomse"))
			{
				const GstStructure* structure = gst_message_get_structure(msg);
				snprintf(detail, sizeof(detail), "type=ELEMENT src=%s structure=%s",
					source, structure ? gst_structure_get_name(structure) : "none");
				PILogTuneProfileEvent("gst_bus_message", detail);
			}
			break;
		}
		case GST_MESSAGE_ASYNC_START:
		case GST_MESSAGE_LATENCY:
		case GST_MESSAGE_NEW_CLOCK:
		case GST_MESSAGE_STREAM_START:
		case GST_MESSAGE_REQUEST_STATE:
		case GST_MESSAGE_RESET_TIME:
		{
			snprintf(detail, sizeof(detail), "type=%s src=%s", GST_MESSAGE_TYPE_NAME(msg), source);
			PILogTuneProfileEvent("gst_bus_message", detail);
			break;
		}
		default:
			break;
	}
}

/* Logs every readable scalar property of an element in chunks that fit one log line. */
static void GstProfileLogObjectProperties(const char* event, const char* prefix, GObject* object)
{
	if (!object)
	{
		return;
	}
	guint propertyCount = 0;
	GParamSpec** properties = g_object_class_list_properties(G_OBJECT_GET_CLASS(object), &propertyCount);
	if (!properties)
	{
		return;
	}
	const std::string header = std::string(prefix) + " ";
	std::string line = header;
	for (guint i = 0; i < propertyCount; ++i)
	{
		GParamSpec* spec = properties[i];
		const GType valueType = G_PARAM_SPEC_VALUE_TYPE(spec);
		if (!(spec->flags & G_PARAM_READABLE) || G_TYPE_IS_OBJECT(valueType) || valueType == G_TYPE_POINTER ||
			!g_strcmp0(spec->name, "last-sample") || !g_strcmp0(spec->name, "name") || !g_strcmp0(spec->name, "parent"))
		{
			continue;
		}
		GValue value = G_VALUE_INIT;
		g_value_init(&value, valueType);
		g_object_get_property(object, spec->name, &value);
		gchar* text = g_strdup_value_contents(&value);
		std::string item = std::string(spec->name) + "=" + (text ? text : "null") + " ";
		if (item.size() > 300)
		{
			item.resize(300);
		}
		if (line.size() + item.size() > 380 && line.size() > header.size())
		{
			PILogTuneProfileEvent(event, line.c_str());
			line = header;
		}
		line += item;
		g_free(text);
		g_value_unset(&value);
	}
	if (line.size() > header.size())
	{
		PILogTuneProfileEvent(event, line.c_str());
	}
	g_free(properties);
}

/* One-shot snapshot at first frame: every element in the pipeline with its factory, parent and state,
 * and the full property set of the Rialto sinks (async/sync/ts-offset/... decide preroll behaviour).
 * Its own cost is logged so the small perturbation it adds to the measured tune is known. */
static void GstProfileDumpPipelineState(GstElement* pipeline)
{
	if (!pipeline || !PIIsTuneProfileActive() || PITuneProfileCount("pipeline_state_dump") != 1)
	{
		return;
	}
	const gint64 startUs = g_get_monotonic_time();
	GstIterator* iterator = gst_bin_iterate_recurse(GST_BIN(pipeline));
	if (iterator)
	{
		GValue item = G_VALUE_INIT;
		gboolean done = FALSE;
		while (!done)
		{
			switch (gst_iterator_next(iterator, &item))
			{
				case GST_ITERATOR_OK:
				{
					GstElement* element = GST_ELEMENT(g_value_get_object(&item));
					GstState current = GST_STATE_VOID_PENDING;
					GstState pending = GST_STATE_VOID_PENDING;
					gst_element_get_state(element, &current, &pending, 0);
					GstElementFactory* factory = gst_element_get_factory(element);
					const char* elementName = GstProfileObjectName(GST_OBJECT(element));
					if (PITuneProfileCount("pipeline_topology_elements") <= kGstProfileMaxTopologyElements)
					{
						char detail[256];
						snprintf(detail, sizeof(detail), "element=%s factory=%s parent=%s state=%s pending=%s",
							elementName, factory ? GST_OBJECT_NAME(factory) : "none",
							GstProfileObjectName(GST_OBJECT_PARENT(GST_OBJECT(element))),
							gst_element_state_get_name(current), gst_element_state_get_name(pending));
						PILogTuneProfileEvent("gst_topology_element", detail);
					}
					if (gst_StartsWith(elementName, "rialtomse"))
					{
						GstProfileLogObjectProperties("gst_sink_properties", elementName, G_OBJECT(element));
					}
					g_value_reset(&item);
					break;
				}
				case GST_ITERATOR_RESYNC:
					gst_iterator_resync(iterator);
					break;
				default:
					done = TRUE;
					break;
			}
		}
		g_value_unset(&item);
		gst_iterator_free(iterator);
	}
	char detail[64];
	snprintf(detail, sizeof(detail), "cost_ms=%.2f", (g_get_monotonic_time() - startUs) / 1000.0);
	PILogTuneProfileEvent("gst_pipeline_state_dump_cost", detail);
}

static GstMediaType gstGetMediaTypeForSource(const void  *source, const void *_this)
{
	if (source && _this)
	{
		InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK*)_this;
		InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
		for (int i = 0; i < GST_TRACK_COUNT; i++)
		{
			/* eMEDIATYPE_VIDEO, eMEDIATYPE_AUDIO, eMEDIATYPE_SUBTITLE, eMEDIATYPE_AUX_AUDIO */
			if (source == privatePlayer->gstPrivateContext->stream[i].source)
			{
				return static_cast<GstMediaType>(i);
			}
		}
		MW_LOG_WARN("unmapped source!");
	}
	else
	{
		MW_LOG_ERR("Null check failed.");
	}

	return eGST_MEDIATYPE_DEFAULT;
}
/**
 * @brief Callback for appsrc "need-data" signal
 * @param[in] source pointer to appsrc instance triggering "need-data" signal
 * @param[in] size size of data required
 * @param[in] _this pointer to InterfacePlayerRDK instance associated with the playback
 */
static void gst_need_data(void *source, guint size, void *_this)
{
	PI_PROFILE_SCOPE("gst_cb::need_data");
	InterfacePlayerRDK* pInterfacePlayerRDK = static_cast<InterfacePlayerRDK*>(_this);
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	GstMediaType mediaType = gstGetMediaTypeForSource(source, pInterfacePlayerRDK);
	if (mediaType != eGST_MEDIATYPE_DEFAULT)
	{
		struct gst_media_stream *stream = &privatePlayer->gstPrivateContext->stream[mediaType];
		if(stream)
		{
			if (PIIsTuneProfileActive() && !stream->tuneTraceNeedDataLogged.exchange(true))
			{
				char detail[96];
				snprintf(detail, sizeof(detail), "media=%s requested_bytes=%u",
					gstGetMediaTypeName(mediaType), size);
				PILogTuneProfileEvent("gst_appsrc_first_need_data", detail);
			}
			else if (PIIsTuneProfileActive())
			{
				/* need-data cadence: shows whether appsrc is being fed as fast as it asks */
				char counterName[48];
				snprintf(counterName, sizeof(counterName), "appsrc_need_data_%s", gstGetMediaTypeName(mediaType));
				const unsigned calls = PITuneProfileCount(counterName, size);
				if (calls <= 8)
				{
					char detail[96];
					snprintf(detail, sizeof(detail), "media=%s n=%u requested_bytes=%u",
						gstGetMediaTypeName(mediaType), calls + 1, size);
					PILogTuneProfileEvent("gst_appsrc_need_data", detail);
				}
			}
			int media = static_cast<int>(mediaType);
			{
				PI_PROFILE_CALLOUT("client_callback::NeedData");
				pInterfacePlayerRDK->NeedDataCb(media);
			}
		}
		else
		{
			MW_LOG_ERR( "Null check failed." );
		}
	}
}
static void gst_enough_data(GstElement *source, void *_this)
{
	PI_PROFILE_SCOPE("gst_cb::enough_data");
	InterfacePlayerRDK* pInterfacePlayerRDK = (InterfacePlayerRDK*)_this;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	if(pInterfacePlayerRDK)
	{
		if (!pInterfacePlayerRDK->mPauseInjector) // avoid processing enough data if the downloads are already disabled.
		{
			GstMediaType mediaType = gstGetMediaTypeForSource(source, pInterfacePlayerRDK);
			if (mediaType != eGST_MEDIATYPE_DEFAULT)
			{
				struct gst_media_stream *stream = &privatePlayer->gstPrivateContext->stream[mediaType];
				if(stream)
				{
					if (PIIsTuneProfileActive())
					{
						char counterName[48];
						snprintf(counterName, sizeof(counterName), "appsrc_enough_data_%s", gstGetMediaTypeName(mediaType));
						const unsigned calls = PITuneProfileCount(counterName);
						if (calls <= 4)
						{
							char detail[64];
							snprintf(detail, sizeof(detail), "media=%s n=%u", gstGetMediaTypeName(mediaType), calls);
							PILogTuneProfileEvent("gst_appsrc_enough_data", detail);
						}
					}
					int media = static_cast<int>(mediaType);
					{
						PI_PROFILE_CALLOUT("client_callback::EnoughData");
						pInterfacePlayerRDK->EnoughDataCb(media);
					}
				}
				else
				{
					MW_LOG_ERR( "%s Null check failed.", gstGetMediaTypeName(mediaType));
				}
			}
		}
	}
	else
	{
		MW_LOG_ERR( "Null check failed." );
	}
}
void InterfacePlayerRDK::InitializeSourceForPlayer(void *PlayerInstance, void * source, int type)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::InitializeSourceForPlayer");
	InterfacePlayerRDK* _this = (InterfacePlayerRDK*)PlayerInstance;
	InterfacePlayerPriv* privatePlayer = _this->GetPrivatePlayer();
	GstCaps * caps = NULL;
	GstMediaType mediaType = static_cast<GstMediaType>(type);
	gst_media_stream *stream = &privatePlayer->gstPrivateContext->stream[mediaType];
	privatePlayer->SignalConnect(source, "need-data", G_CALLBACK(gst_need_data), _this);
	privatePlayer->SignalConnect(source, "enough-data", G_CALLBACK(gst_enough_data), _this);	/* Sets up the call back function for enough data event */
	privatePlayer->SignalConnect(source, "seek-data", G_CALLBACK(gstappsrc_seek), _this);		/* Sets up the call back function for seek data event */
	if (PIIsTuneProfileActive())
	{
		char probeLabel[64];
		snprintf(probeLabel, sizeof(probeLabel), "appsrc_%s.src", gstGetMediaTypeName(mediaType));
		GstProfileAttachFlowProbe(GST_ELEMENT(source), "src", probeLabel);
	}
	PI_PROFILE_GST_CALL("gst_app_src_set_stream_type", gst_app_src_set_stream_type(GST_APP_SRC(source), GST_APP_STREAM_TYPE_SEEKABLE));
	if (eGST_MEDIATYPE_VIDEO == mediaType )
	{
		int MaxGstVideoBufBytes = m_gstConfigParam->videoBufBytes;
		MW_LOG_INFO("Setting gst Video buffer max bytes to %d", MaxGstVideoBufBytes);
		g_object_set(source, "max-bytes", (guint64)MaxGstVideoBufBytes, NULL);			/* Sets the maximum video buffer bytes as per configuration*/
		
		if( privatePlayer->gstPrivateContext->usingRialtoSink &&
		   !privatePlayer->socInterface->IsVideoMaster(privatePlayer->gstPrivateContext->video_sink) )
		{
			// This property is required so that the segment event sent via gst_app_src_push_sample
			MW_LOG_INFO("Setting handle-segment-change to 1");
			g_object_set(source, "handle-segment-change", TRUE, NULL);
		}
	}
	else if (eGST_MEDIATYPE_AUDIO == mediaType || eGST_MEDIATYPE_AUX_AUDIO == mediaType)
	{

		int MaxGstAudioBufBytes = m_gstConfigParam->audioBufBytes;
		MW_LOG_INFO("Setting gst Audio buffer max bytes to %d", MaxGstAudioBufBytes);
		g_object_set(source, "max-bytes", (guint64)MaxGstAudioBufBytes, NULL);			/* Sets the maximum audio buffer bytes as per configuration*/
	}
	g_object_set(source, "min-percent", 50, NULL);								/* Trigger the need data event when the queued bytes fall below 50% */
	/* "format" can be used to perform seek or query/conversion operation*/
	/* gstreamer.freedesktop.org recommends to use GST_FORMAT_TIME 'if you don't have a good reason to query for samples/frames' */
	g_object_set(source, "format", GST_FORMAT_TIME, NULL);

	// If using Closed Caption Control subtitle stream, set the caps to application/x-subtitle-cc
	if ((eGST_MEDIATYPE_SUBTITLE == mediaType) && (privatePlayer->gstPrivateContext->usingClosedCaptionsControl))
	{
		caps = gst_caps_new_simple("application/x-subtitle-cc", NULL, NULL);
	}
	else if( stream->format!=GST_FORMAT_ISO_BMFF || !m_gstConfigParam->useMp4Demux )
	{
		caps = GetCaps(static_cast<GstStreamOutputFormat>(stream->format));
	}
	else
	{
		MW_LOG_MIL("Skipping caps for now, will be set from mp4Demux later");
	}

	if (caps != NULL)
	{
		PI_PROFILE_GST_CALL("gst_app_src_set_caps", gst_app_src_set_caps(GST_APP_SRC(source), caps));
		gst_caps_unref(caps);
	}
	else
	{
		/* If capabilities can not be established, set typefind TRUE. typefind determines the media-type of a stream and once type has been
		 * detected it sets its src pad caps to the found media type
		 */
		g_object_set(source, "typefind", TRUE, NULL);
	}
	stream->sourceConfigured = true;
}

static GstPadProbeReturn InterfacePlayerRDK_DemuxPadProbeCallback(GstPad * pad, GstPadProbeInfo * info, void* _this)
{
	GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER(info);
	if (_this)
	{
		auto* player = static_cast<InterfacePlayerRDK*>(_this);
		 InterfacePlayerPriv* privatePlayer = player->GetPrivatePlayer();
		// Filter audio buffers until video PTS is reached
		if (privatePlayer->gstPrivateContext->filterAudioDemuxBuffers &&
			pad == privatePlayer->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].demuxPad)
		{
			// PTS in nanoseconds
			gint64 currentPTS = (((double)((InterfacePlayerRDK*)_this)->GetVideoPTS() / (double)90000) * GST_SECOND);
			if (GST_BUFFER_PTS(buffer) < currentPTS)
			{
				MW_LOG_INFO("Dropping buffer: currentPTS=%" G_GINT64_FORMAT " buffer pts=%" G_GINT64_FORMAT, currentPTS, GST_BUFFER_PTS(buffer));
				return GST_PAD_PROBE_DROP;
			}
			else
			{
				MW_LOG_WARN("Resetting filterAudioDemuxBuffers buffer pts=%" G_GINT64_FORMAT, GST_BUFFER_PTS(buffer));
				privatePlayer->gstPrivateContext->filterAudioDemuxBuffers = false;
			}
		}
	}
	return GST_PAD_PROBE_OK;
}

struct GstTuneTraceProbeData
{
	InterfacePlayerRDK* player;
	gst_media_stream* stream;
	int mediaType;
	bool capsLogged;
	bool bufferLogged;
};

static void GstTuneTraceProbeDataDestroy(gpointer data)
{
	delete static_cast<GstTuneTraceProbeData*>(data);
}

static GstPadProbeReturn GstTuneTraceProbeCallback(GstPad* pad, GstPadProbeInfo* info, gpointer data)
{
	auto* trace = static_cast<GstTuneTraceProbeData*>(data);
	if (!trace || !trace->player)
	{
		return GST_PAD_PROBE_REMOVE;
	}

	const auto* privatePlayer = trace->player->GetPrivatePlayer();
	auto* gstContext = privatePlayer ? privatePlayer->gstPrivateContext : nullptr;
	if (!gstContext || !gstContext->IsConfigureToFirstFrameProfileActive())
	{
		return GST_PAD_PROBE_OK;
	}

	if ((info->type & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) && !trace->capsLogged)
	{
		GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
		if (event && GST_EVENT_TYPE(event) == GST_EVENT_CAPS)
		{
			GstCaps* caps = nullptr;
			gst_event_parse_caps(event, &caps);
			gchar* capsText = caps ? gst_caps_to_string(caps) : nullptr;
			char detail[512];
			snprintf(detail, sizeof(detail), "media=%s pad=%s caps=%s",
				gstGetMediaTypeName(static_cast<GstMediaType>(trace->mediaType)),
				GST_PAD_NAME(pad) ? GST_PAD_NAME(pad) : "unknown",
				capsText ? capsText : "unknown");
			PILogTuneProfileEvent("gst_demux_first_caps", detail);
			g_free(capsText);
			trace->capsLogged = true;
		}
	}

	if ((info->type & GST_PAD_PROBE_TYPE_BUFFER) && !trace->bufferLogged)
	{
		GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
		if (buffer)
		{
			char detail[256];
			snprintf(detail, sizeof(detail),
				"media=%s pad=%s size=%" G_GSIZE_FORMAT " pts_ms=%" G_GUINT64_FORMAT " dts_ms=%" G_GUINT64_FORMAT,
				gstGetMediaTypeName(static_cast<GstMediaType>(trace->mediaType)),
				GST_PAD_NAME(pad) ? GST_PAD_NAME(pad) : "unknown",
				gst_buffer_get_size(buffer),
				GST_BUFFER_PTS_IS_VALID(buffer) ? GST_BUFFER_PTS(buffer) / GST_MSECOND : G_MAXUINT64,
				GST_BUFFER_DTS_IS_VALID(buffer) ? GST_BUFFER_DTS(buffer) / GST_MSECOND : G_MAXUINT64);
			PILogTuneProfileEvent("gst_demux_first_buffer", detail);
			trace->bufferLogged = true;
		}
	}

	if (trace->capsLogged && trace->bufferLogged)
	{
		trace->stream->tuneTraceProbeId.store(0);
		return GST_PAD_PROBE_REMOVE;
	}
	return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn InterfacePlayerRDK_DemuxPadProbeCallbackAny(GstPad *pad, GstPadProbeInfo *info, void *_this)
{
	GstPadProbeReturn rtn = GST_PAD_PROBE_OK;
	MW_LOG_TRACE("type %u",info->type);
	if (info->type & GST_PAD_PROBE_TYPE_BUFFER)
	{
		rtn = InterfacePlayerRDK_DemuxPadProbeCallback(pad, info, _this);
	}
	return rtn;
}
static void GstPlayer_OnDemuxPadAddedCb(GstElement* demux, GstPad* newPad, void* _this)
{
	PI_PROFILE_SCOPE("gst_cb::demux_pad_added");
	InterfacePlayerRDK* pInterfacePlayerRDK = (InterfacePlayerRDK *)_this;
	InterfacePlayerPriv* privatePlayer = nullptr;
	if (pInterfacePlayerRDK)
	{
	        privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
		GstPadProbeType mask = GST_PAD_PROBE_TYPE_INVALID;

		if (pInterfacePlayerRDK->m_gstConfigParam->seamlessAudioSwitch)
		{
			mask = GST_PAD_PROBE_TYPE_BUFFER;
		}
		if (pInterfacePlayerRDK->m_gstConfigParam->enablePTSReStamp)
		{
			//cast to Keep compiler happy
			mask = static_cast<GstPadProbeType>(static_cast<int>(mask) | static_cast<int>(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM));
		}
		MW_LOG_TRACE("mask %u",mask);
		// We need to identify which stream the demux belongs to.
		// We can't use a CAPS based check, for use-cases such as aux-audio
		GstElement *parent = GST_ELEMENT_PARENT(demux);
		bool found = false;
		while (parent)
		{
			if (gst_StartsWith(GST_ELEMENT_NAME(parent), "playbin"))
			{
				for (int i = 0; i < GST_TRACK_COUNT; i++)
				{
					gst_media_stream *stream = &privatePlayer->gstPrivateContext->stream[i];
					if (parent == stream->sinkbin)
					{
						if (stream->demuxPad == NULL)
						{
							stream->demuxPad = newPad;
							char padDetail[160];
							snprintf(padDetail, sizeof(padDetail), "media=%s playbin=%s pad=%s",
								gstGetMediaTypeName(static_cast<GstMediaType>(i)),
								GST_OBJECT_NAME(parent) ? GST_OBJECT_NAME(parent) : "unknown",
								GST_PAD_NAME(newPad) ? GST_PAD_NAME(newPad) : "unknown");
							PILogTuneProfileEvent("gst_demux_pad_attached", padDetail);
							stream->demuxProbeId = gst_pad_add_probe(newPad,
																	 mask,
																	 (GstPadProbeCallback)InterfacePlayerRDK_DemuxPadProbeCallbackAny,
																	 pInterfacePlayerRDK,
																	 NULL);
							if (privatePlayer->gstPrivateContext->IsConfigureToFirstFrameProfileActive())
							{
								auto* traceData = new GstTuneTraceProbeData{pInterfacePlayerRDK, stream, i, false, false};
								stream->tuneTraceProbeId = gst_pad_add_probe(newPad,
									static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM),
									GstTuneTraceProbeCallback, traceData, GstTuneTraceProbeDataDestroy);
								if (!stream->tuneTraceProbeId)
								{
									delete traceData;
									MW_LOG_WARN("Unable to add tune trace probe for media type %d", i);
								}
							}
							MW_LOG_WARN("Added probe to qtdemux type[%d] src pad: %s", i, GST_PAD_NAME(newPad));
						}
						else
						{
							MW_LOG_WARN("Ignoring additional pad");
						}
						found = true;
					}
				}
				break;
			}
			MW_LOG_TRACE("Got Parent: %s", GST_ELEMENT_NAME(parent));
			parent = GST_ELEMENT_PARENT(parent);
		}
		if (!found)
		{
			GstCaps* caps = gst_pad_get_current_caps(newPad);
			gchar *capsStr = gst_caps_to_string(caps);
			MW_LOG_WARN("No matching stream found for demux: %s and caps: %s", GST_ELEMENT_NAME(demux), capsStr);
			g_free(capsStr);
			if (caps)
			{
				gst_caps_unref(caps);
			}
		}
	}
}
static void element_setup_cb(void *playbin, void *element, void *instance)
{
	PI_PROFILE_SCOPE("gst_cb::element_setup");
	GstProfileOnElementSetup(playbin, static_cast<GstElement*>(element));
	gchar* elemName = gst_element_get_name((GstElement*)element);
	if (elemName && gst_StartsWith(elemName, "qtdemux"))
	{
		MW_LOG_WARN( "Add pad-added callback to demux:%s", elemName);
		g_signal_connect(element, "pad-added", G_CALLBACK(GstPlayer_OnDemuxPadAddedCb), instance);
	}
	g_free(elemName);
}

/**
 * @brief Initialize properties/callback of appsrc
 * @param[in] _this pointer to InterfacePlayerRDK instance associated with the playback
 * @param[in] source pointer to appsrc instance to be initialized
 * @param[in] mediaType stream type
 */
static void gstInitializeSource(void *_this, GObject *source, int iMediaType = eGST_MEDIATYPE_VIDEO)
{

	InterfacePlayerRDK* pInterfacePlayerRDK = (InterfacePlayerRDK*)_this;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	GstMediaType mediaType = (GstMediaType)iMediaType;

	gst_media_stream *stream = &privatePlayer->gstPrivateContext->stream[mediaType];

	pInterfacePlayerRDK->InitializeSourceForPlayer(pInterfacePlayerRDK,source, (int)mediaType);
	stream->sourceConfigured = true;
}
/**
 * @brief Callback when source is added by playbin
 * @param[in] object a GstObject
 * @param[in] orig the object that originated the signal
 * @param[in] pspec the property that changed
 * @param[in] _this pointer to InterfacePlayerRDK instance associated with the playback
 */
static void gst_found_source(GObject * object, GObject * orig, GParamSpec * pspec, void* data )
{
	PI_PROFILE_SCOPE("gst_cb::found_source");
	InterfacePlayerRDK* pInterfacePlayerRDK = (InterfacePlayerRDK*)data;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	GstMediaType mediaType = eGST_MEDIATYPE_DEFAULT;
	if (object == G_OBJECT(privatePlayer->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO].sinkbin))
	{
		MW_LOG_MIL("Found source for video");
		mediaType = eGST_MEDIATYPE_VIDEO;
	}
	else if (object == G_OBJECT(privatePlayer->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].sinkbin))
	{
		MW_LOG_MIL("Found source for audio");
		mediaType = eGST_MEDIATYPE_AUDIO;
	}
	else if (object == G_OBJECT(privatePlayer->gstPrivateContext->stream[eGST_MEDIATYPE_AUX_AUDIO].sinkbin))
	{
		MW_LOG_MIL("Found source for auxiliary audio");
		mediaType = eGST_MEDIATYPE_AUX_AUDIO;
	}
	else if(object == G_OBJECT(privatePlayer->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].sinkbin))
	{
		MW_LOG_MIL("Found source for subtitle");
		mediaType = eGST_MEDIATYPE_SUBTITLE;
	}
	else
	{
		MW_LOG_WARN("found_source didn't find a valid source");
	}
	if( mediaType != eGST_MEDIATYPE_DEFAULT)
	{
		gst_media_stream *stream;
		stream = &privatePlayer->gstPrivateContext->stream[mediaType];
		g_object_get(orig, pspec->name, &stream->source, NULL);
		if (!stream->source || !GST_IS_APP_SRC(stream->source))
		{
			MW_LOG_ERR("Invalid source element[%p] for track[%d]", stream->source, mediaType);
			g_clear_object(&stream->source);
			return;
		}
		gstInitializeSource(pInterfacePlayerRDK, G_OBJECT(stream->source), mediaType);
		pInterfacePlayerRDK->mSourceSetupCV.notify_all();
	}
}
static void callback_element_added (GstElement * element, GstElement * source, gpointer data)
{
	InterfacePlayerRDK * pInterfacePlayerRDK = (InterfacePlayerRDK*)data;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	MW_LOG_INFO("callback_element_added: %s",GST_ELEMENT_NAME(source));
	if (element == privatePlayer->gstPrivateContext->stream[eGST_MEDIATYPE_AUX_AUDIO].sinkbin)
	{
		privatePlayer->socInterface->SetAudioRoutingProperties(source);
	}
}
/**
 * @brief callback when the source has been created
 * @param[in] element is the pipeline
 * @param[in] source the creation of source triggered this callback
 * @param[in] data pointer to data associated with the playback
 */
static void httpsoup_source_setup (GstElement * element, GstElement * source, gpointer data)
{
	InterfacePlayerRDK * pInterfacePlayerRDK = (InterfacePlayerRDK*)data;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	if (!strcmp(GST_ELEMENT_NAME(source), "source"))
	{
		std::string networkProxyValue = pInterfacePlayerRDK->m_gstConfigParam->networkProxy;		/* Get the proxy network setting from configuration*/
		if(!networkProxyValue.empty())
		{
			g_object_set(source, "proxy", networkProxyValue.c_str(), NULL);
			MW_LOG_MIL("httpsoup -> Set network proxy '%s'", networkProxyValue.c_str());
		}
	}
	if (pInterfacePlayerRDK->m_gstConfigParam->media == eGST_MEDIAFORMAT_PROGRESSIVE)		//Setting souphttpsrc priority back to GST_RANK_PRIMARY
	{
		GstPluginFeature* pluginFeature = gst_registry_lookup_feature (gst_registry_get (), "souphttpsrc");
		if (pluginFeature == NULL)
		{
			MW_LOG_ERR("InterfacePlayerRDK: souphttpsrc plugin feature not available;");
		}
		else
		{
			MW_LOG_INFO("InterfacePlayerRDK: souphttpsrc plugin priority set to GST_RANK_PRIMARY");
			gst_plugin_feature_set_rank(pluginFeature, GST_RANK_PRIMARY );
			gst_object_unref(pluginFeature);
		}
	}
}
static GstElement* InterfacePlayerRDK_GetAppSrc(void *_this, GstMediaType mediaType)
{
	GstElement *source;
	source = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("appsrc", NULL));
	if (NULL == source)
	{
		MW_LOG_WARN("InterfacePlayerRDK_GetAppSrc Cannot create source");
		return NULL;
	}
	gstInitializeSource(_this, G_OBJECT(source), mediaType);
	return source;
}

/**
 *  @brief Callback function to get video frames
 */
GstFlowReturn InterfacePlayerRDK_OnVideoSample(GstElement* object, void *_this)
{
	InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK*)_this;
    InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
#if defined(__APPLE__)
	HANDLER_CONTROL_HELPER(privatePlayer->gstPrivateContext->callbackControl, GST_FLOW_OK);
	if(pInterfacePlayerRDK && pInterfacePlayerRDK->gstCbExportYUVFrame)
	{
		GstSample *sample = gst_app_sink_pull_sample (GST_APP_SINK (object));
		if (sample)
		{
			int width, height;
			GstCaps *caps = gst_sample_get_caps(sample);
			GstStructure *capsStruct = gst_caps_get_structure(caps,0);
			gst_structure_get_int(capsStruct,"width",&width);
			gst_structure_get_int(capsStruct,"height",&height);
			GstBuffer *buffer = gst_sample_get_buffer(sample);
			if (buffer)
			{
				GstMapInfo map;
				if (gst_buffer_map(buffer, &map, GST_MAP_READ))
				{
					pInterfacePlayerRDK->gstCbExportYUVFrame(map.data, (int)map.size, width, height);
					gst_buffer_unmap(buffer, &map);
				}
				else
				{
					MW_LOG_ERR("buffer map failed");
				}
			}
			else
			{
				MW_LOG_ERR("buffer NULL");
			}
			gst_sample_unref(sample);
		}
		else
		{
			MW_LOG_WARN("sample NULL");
		}
	}
#endif
	return GST_FLOW_OK;
}

/**
 * @fn SetupClosedCaptionControlStream
 */
void InterfacePlayerRDK::SetupClosedCaptionControlStream()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::SetupClosedCaptionControlStream");
	GstElement *subtitlebin = nullptr, *appsrc = nullptr, *textsink = nullptr;

	InterfacePlayerRDK* pInterfacePlayerRDK = (InterfacePlayerRDK*)this;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	gst_media_stream* stream = &privatePlayer->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE];

	// Check elements are not already assigned
	if (stream->sinkbin)
	{
		/* A stale sinkbin here means a previous TearDownStream()/teardown path left this
		 * element attached to the pipeline without requesting GST_STATE_NULL first - clearing
		 * the reference alone would leak the underlying RialtoServer session and leave a
		 * dangling child element in the pipeline bin. Tear it down properly before clearing. */
		MW_LOG_WARN("Sinkbin already assigned, tearing down before clearing");
		if (privatePlayer->gstPrivateContext->pipeline)
		{
			GstStateChangeReturn nullRc = SetStateWithWarnings(GST_ELEMENT(stream->sinkbin), GST_STATE_NULL, PI_PLAYER_PROFILE_ACTIVE());
			if (GST_STATE_CHANGE_FAILURE != nullRc)
			{
				GstState current, pending;
				gint retryCnt = GST_ELEMENT_GET_STATE_RETRY_CNT_MAX;
				do
				{
					gst_element_get_state(GST_ELEMENT(stream->sinkbin), &current, &pending, 100 * GST_MSECOND);
				}
				while ((current != GST_STATE_NULL) && (--retryCnt > 0));

				if (current != GST_STATE_NULL)
				{
					MW_LOG_ERR("Sinkbin did not reach NULL (current=%s), forcing", gst_element_state_get_name(current));
					gst_element_set_state(GST_ELEMENT(stream->sinkbin), GST_STATE_NULL);
				}
			}
			if (!gst_bin_remove(GST_BIN(privatePlayer->gstPrivateContext->pipeline), GST_ELEMENT(stream->sinkbin)))
			{
				MW_LOG_INFO("Unable to remove stale sinkbin from pipeline");
			}
		}
		g_clear_object(&stream->sinkbin);
	}
	if (privatePlayer->gstPrivateContext->subtitle_sink)
	{
		MW_LOG_ERR("subtitle_sink already assigned");
		g_clear_object(&privatePlayer->gstPrivateContext->subtitle_sink);
	}
	if (stream->source)
	{
		MW_LOG_ERR("source already assigned");
		g_clear_object(&stream->source);
	}

	// Create elements
	// Note: rialtomsesubtitlesink is a custom sink that handles CC command data
	if (!(appsrc = InterfacePlayerRDK_GetAppSrc(pInterfacePlayerRDK, eGST_MEDIATYPE_SUBTITLE)))
	{
		MW_LOG_ERR("Failed to create subtitle appsrc");
	}
	else if (!(textsink = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("rialtomsesubtitlesink", NULL))))
	{
		MW_LOG_ERR("Failed to create subtitle sink");
	}
	else if (!(subtitlebin = PI_PROFILE_GST_CALL("gst_bin_new", gst_bin_new("subtitlebin"))))
	{
		MW_LOG_ERR("Failed to create subtitle bin");
	}
	else
	{
		// Add created elements to bin and link, then add to pipeline
		// Note: appsrc caps are set in InitializeSourceForPlayer()
		PI_PROFILE_GST_CALL("gst_bin_add_many", gst_bin_add_many(GST_BIN(subtitlebin), appsrc, textsink, NULL));
		if (!PI_PROFILE_GST_CALL("gst_element_link", gst_element_link(appsrc, textsink)))
		{
			MW_LOG_ERR("Failed to link subtitle elements");
		}
		else if (!PI_PROFILE_GST_CALL("gst_bin_add", gst_bin_add(GST_BIN(privatePlayer->gstPrivateContext->pipeline), subtitlebin)))
		{
			MW_LOG_ERR("Failed to add subtitle bin to pipeline");
		}
		else
		{
			// Everything succeeded, retain references to the elements
			stream->source = GST_ELEMENT(gst_object_ref_sink(appsrc));
			privatePlayer->gstPrivateContext->subtitle_sink = GST_ELEMENT(gst_object_ref_sink(textsink));
			stream->sinkbin = GST_ELEMENT(gst_object_ref_sink(subtitlebin));

			MW_LOG_INFO("Added subtitle bin with %s %p to pipeline", 
						GST_ELEMENT_NAME(privatePlayer->gstPrivateContext->subtitle_sink), 
						privatePlayer->gstPrivateContext->subtitle_sink);

			privatePlayer->SignalConnect(stream->sinkbin, "deep-notify::source", G_CALLBACK(gst_found_source), this);
			if (!PI_PROFILE_GST_CALL("gst_element_sync_state_with_parent", gst_element_sync_state_with_parent(stream->sinkbin)))
			{
				MW_LOG_ERR("Failed to sync subtitle bin to parent");
			}

			// Set initial mute state, will be updated by PlayerCCManager
			g_object_set(privatePlayer->gstPrivateContext->subtitle_sink, "mute", TRUE, NULL);
		}
	}

	// If any of the above failed, clear all the elements
	if (!stream->sinkbin)
	{
		g_clear_object(&appsrc);
		g_clear_object(&textsink);
		g_clear_object(&subtitlebin);
	}
}

int InterfacePlayerRDK::SetupStream(int streamId,  void *playerInstance, std::string manifest)
{
	PI_PLAYER_PROFILE_SCOPE("stream_setup");
	InterfacePlayerRDK* pInterfacePlayerRDK = (InterfacePlayerRDK*)playerInstance;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	gst_media_stream* stream = &pInterfacePlayerRDK->interfacePlayerPriv->gstPrivateContext->stream[streamId];
	if (eGST_MEDIATYPE_SUBTITLE == streamId)
	{
		if(m_gstConfigParam->gstreamerSubsEnabled)
		{
			if (interfacePlayerPriv->gstPrivateContext->usingRialtoSink)
			{MW_LOG_INFO("subs using rialto subtitle sink (direct link)");
                GstElement* textsink = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("rialtomsesubtitlesink", NULL));
                if (!textsink)
                {
                    MW_LOG_WARN("Failed to create rialtomsesubtitlesink");
                    return -1;
                }
                MW_LOG_INFO("Created rialtomsesubtitlesink: %s", GST_ELEMENT_NAME(textsink));

                GstElement* vipertransform = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("vipertransform", NULL));
                if (!vipertransform)
                {
                    MW_LOG_WARN("Failed to create vipertransform");
                    gst_object_unref(textsink);
                    return -1;
                }

                GstElement* subtitlebin = PI_PROFILE_GST_CALL("gst_bin_new", gst_bin_new("subtitlebin"));
                if (!subtitlebin)
                {
                    MW_LOG_WARN("Failed to create subtitlebin");
                    gst_object_unref(textsink);
                    gst_object_unref(vipertransform);
                    return -1;
                }
                GstElement* mp4transform = NULL;

                if (stream->format == GST_FORMAT_SUBTITLE_MP4)
                {
                    mp4transform = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("subtecmp4transform", NULL));
                    if (!mp4transform)
                    {
                        MW_LOG_WARN("Failed to create subtecmp4transform");
                        gst_object_unref(textsink);
                        gst_object_unref(vipertransform);
                        gst_object_unref(subtitlebin);
                        return -1;
                    }
                    PI_PROFILE_GST_CALL("gst_bin_add_many", gst_bin_add_many(GST_BIN(subtitlebin), mp4transform, vipertransform, textsink, NULL));
                    PI_PROFILE_GST_CALL("gst_element_link_many", gst_element_link_many(mp4transform, vipertransform, textsink, NULL));
                }
                else
                {
                    PI_PROFILE_GST_CALL("gst_bin_add_many", gst_bin_add_many(GST_BIN(subtitlebin), vipertransform, textsink, NULL));
                    PI_PROFILE_GST_CALL("gst_element_link", gst_element_link(vipertransform, textsink));
                }

                /* Ghost pad exposes the first element's sink as the bin's sink */
                GstElement* firstElement = mp4transform ? mp4transform : vipertransform;
                GstPad* targetPad = gst_element_get_static_pad(firstElement, "sink");
                PI_PROFILE_GST_CALL("gst_element_add_pad", gst_element_add_pad(subtitlebin, gst_ghost_pad_new("sink", targetPad)));
                gst_object_unref(targetPad);

                stream->sinkbin = GST_ELEMENT(gst_object_ref_sink(subtitlebin));
                stream->source = GST_ELEMENT(gst_object_ref_sink(InterfacePlayerRDK_GetAppSrc(pInterfacePlayerRDK, eGST_MEDIATYPE_SUBTITLE)));

                PI_PROFILE_GST_CALL("gst_bin_add_many", gst_bin_add_many(GST_BIN(interfacePlayerPriv->gstPrivateContext->pipeline), stream->source, stream->sinkbin, NULL));

                if (!PI_PROFILE_GST_CALL("gst_element_link", gst_element_link(stream->source, stream->sinkbin)))
                {
                    MW_LOG_ERR("Failed to link rialto subtitle elements");
                    return -1;
                }

                PI_PROFILE_GST_CALL("gst_element_sync_state_with_parent", gst_element_sync_state_with_parent(stream->source));
                PI_PROFILE_GST_CALL("gst_element_sync_state_with_parent", gst_element_sync_state_with_parent(stream->sinkbin));

                interfacePlayerPriv->gstPrivateContext->subtitle_sink = GST_ELEMENT(gst_object_ref_sink(textsink));
                MW_LOG_MIL("using rialtomsesubtitlesink muted=%d sink=%p", interfacePlayerPriv->gstPrivateContext->subtitleMuted, interfacePlayerPriv->gstPrivateContext->subtitle_sink);
                g_object_set(textsink, "mute", interfacePlayerPriv->gstPrivateContext->subtitleMuted ? TRUE : FALSE, NULL);
                return 0;
            }
			else
			{
				MW_LOG_INFO("subs using subtecbin");
				stream->sinkbin = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("subtecbin", NULL));			/* Creates a new element of "subtecbin" type and returns a new GstElement */
				if (!stream->sinkbin)													/* When a new element can not be created a NULL is returned */
				{
					MW_LOG_WARN("Cannot set up subtitle subtecbin");
					return -1;
				}
				stream->sinkbin = GST_ELEMENT(gst_object_ref_sink(stream->sinkbin));	/* Retain a counted reference to sinkbin. */
				g_object_set(G_OBJECT(stream->sinkbin), "sync", FALSE, NULL);

				stream->source = GST_ELEMENT(gst_object_ref_sink(InterfacePlayerRDK_GetAppSrc(pInterfacePlayerRDK, eGST_MEDIATYPE_SUBTITLE)));
				PI_PROFILE_GST_CALL("gst_bin_add_many", gst_bin_add_many(GST_BIN(interfacePlayerPriv->gstPrivateContext->pipeline), stream->source, stream->sinkbin, NULL));		/* Add source and sink to the current pipeline */

				if (!PI_PROFILE_GST_CALL("gst_element_link_many", gst_element_link_many(stream->source, stream->sinkbin, NULL)))			/* forms a GstElement link chain; linking stream->source to stream->sinkbin */
				{
					MW_LOG_ERR("Failed to link subtitle elements");
					return -1;
				}

				PI_PROFILE_GST_CALL("gst_element_sync_state_with_parent", gst_element_sync_state_with_parent(stream->source));
				PI_PROFILE_GST_CALL("gst_element_sync_state_with_parent", gst_element_sync_state_with_parent(stream->sinkbin));
				interfacePlayerPriv->gstPrivateContext->subtitle_sink = GST_ELEMENT(gst_object_ref(stream->sinkbin));
				g_object_set(stream->sinkbin, "mute", interfacePlayerPriv->gstPrivateContext->subtitleMuted ? TRUE : FALSE, NULL);
				return 0;
			}
		}
	}
	else
	{
		MW_LOG_INFO("using playbin");						/* Media is not subtitle, use the generic playbin */
		GstElement *playbin = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("playbin", NULL));
		if (!playbin)
		{
			MW_LOG_ERR("Failed to create playbin for track[%d]", streamId);
			return -1;
		}
		stream->sinkbin = GST_ELEMENT(gst_object_ref_sink(playbin));	/* Retain a counted reference to the playbin. */

		if (m_gstConfigParam->tcpServerSink)
		{
			MW_LOG_INFO("using tcpserversink");
			GstElement* sink = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("tcpserversink", NULL));
			int tcp_port = m_gstConfigParam->tcpPort;
			// TCPServerSinkPort of 0 is treated specially and should not be incremented for audio
			if (eGST_MEDIATYPE_VIDEO == streamId)
			{
				g_object_set (G_OBJECT (sink), "port", tcp_port,"host","127.0.0.1",NULL);
				g_object_set(stream->sinkbin, "video-sink", sink, NULL);
			}
			else if (eGST_MEDIATYPE_AUDIO == streamId)
			{
				g_object_set (G_OBJECT (sink), "port", (tcp_port>0)?tcp_port+1:tcp_port,"host","127.0.0.1",NULL);
				g_object_set(stream->sinkbin, "audio-sink", sink, NULL);
			}
		}
		else if (interfacePlayerPriv->gstPrivateContext->usingRialtoSink && eGST_MEDIATYPE_VIDEO == streamId)
		{
			MW_LOG_INFO("using rialtomsevideosink");
			GstElement* vidsink = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("rialtomsevideosink", NULL));
			if (vidsink)
			{
				MW_LOG_INFO("Created rialtomsevideosink: %s", GST_ELEMENT_NAME(vidsink));
				g_object_set(stream->sinkbin, "video-sink", vidsink, NULL);				/* In the stream->sinkbin, set the video-sink property to vidsink */
				GstMediaFormat mediaFormat = (GstMediaFormat)m_gstConfigParam->media;
				if(eGST_MEDIAFORMAT_HLS == mediaFormat)
				{
					MW_LOG_INFO("setting has-drm=false for clear HLS/TS playback");
					g_object_set(vidsink, "has-drm", FALSE, NULL);
				}
				interfacePlayerPriv->gstPrivateContext->video_sink = GST_ELEMENT(gst_object_ref(vidsink));

                                // RDKEMW-18286: Set show-video-window=FALSE at sink creation time.
                                // This is the EARLIEST possible point. The Rialto delegate will queue
                                // this (m_videoMuteQueued=true) and apply it server-side when the
                                // source attaches — which happens BEFORE the pipeline goes to PLAYING
                                // and BEFORE any frame can be decoded.
                                if (interfacePlayerPriv->gstPrivateContext->videoMuted)
                                {
                                    MW_LOG_MIL("InterfacePlayerRDK - %s: setting show-video-window=FALSE "
                                                 "at creation time (videoMuted=%d)",
                                                 GST_ELEMENT_NAME(vidsink),
                                                 interfacePlayerPriv->gstPrivateContext->videoMuted);
                                    g_object_set(vidsink, "show-video-window", FALSE, NULL);
                                }

			}
			else
			{
				MW_LOG_ERR("Failed to create rialtomsevideosink");
				g_clear_object(&stream->sinkbin);
				return -1;
			}
		}
		else if (interfacePlayerPriv->gstPrivateContext->usingRialtoSink && eGST_MEDIATYPE_AUDIO == streamId)
		{
			MW_LOG_INFO("using rialtomseaudiosink");
			GstElement* audSink = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("rialtomseaudiosink",NULL));
			if(audSink)
			{
				MW_LOG_INFO("Created rialtomseaudiosink : %s",GST_ELEMENT_NAME(audSink));
				g_object_set(stream->sinkbin, "audio-sink", audSink, NULL);
				interfacePlayerPriv->gstPrivateContext->audio_sink = GST_ELEMENT(gst_object_ref(audSink));
			}
			else
			{
				MW_LOG_ERR("Failed to create rialtomseaudiosink");
				g_clear_object(&stream->sinkbin);
				return -1;
			}
		}
		else if (interfacePlayerPriv->gstPrivateContext->using_westerossink && eGST_MEDIATYPE_VIDEO == streamId)
		{
			GstElement* vidsink = interfacePlayerPriv->socInterface->GetVideoSink(stream->sinkbin);
			(void)vidsink;
		}

#if defined(__APPLE__)
		if( pInterfacePlayerRDK->gstCbExportYUVFrame )
		{
			if (eGST_MEDIATYPE_VIDEO == streamId)
			{
				MW_LOG_MIL("using appsink");
				GstElement* appsink = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("appsink", NULL));
				assert(appsink);
				GstCaps *caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "I420", NULL);
				gst_app_sink_set_caps (GST_APP_SINK(appsink), caps);
				g_object_set (G_OBJECT(appsink), "emit-signals", TRUE, "sync", TRUE, NULL);
				privatePlayer->SignalConnect(appsink, "new-sample", G_CALLBACK (InterfacePlayerRDK_OnVideoSample), this);
				g_object_set(stream->sinkbin, "video-sink", appsink, NULL);
				GstObject **oldobj = (GstObject **)&interfacePlayerPriv->gstPrivateContext->video_sink;
				GstObject *newobj = (GstObject *)appsink;
				gst_object_replace( oldobj, newobj );
			}
		}
#endif

		if (eGST_MEDIATYPE_AUX_AUDIO == streamId)
		{
			// We need to route audio through audsrvsink
			GstElement *audiosink = PI_PROFILE_GST_CALL("gst_element_factory_make", gst_element_factory_make("audsrvsink", NULL)); /* Creates a new element of "audsrvsink" type and returns a new GstElement */
			g_object_set(audiosink, "session-type", 2, NULL);
			g_object_set(audiosink, "session-name", "btSAP", NULL);
			g_object_set(audiosink, "session-private", TRUE, NULL);

			g_object_set(stream->sinkbin, "audio-sink", audiosink, NULL); /* In the stream->sinkbin, set the audio-sink property to audiosink */
			if (privatePlayer->socInterface->RequiredElementSetup())
			{
				privatePlayer->SignalConnect(stream->sinkbin, "element-setup", G_CALLBACK(callback_element_added), this);
			}

			MW_LOG_MIL("using audsrvsink");
		}
	}
	if (!PI_PROFILE_GST_CALL("gst_bin_add", gst_bin_add(GST_BIN(interfacePlayerPriv->gstPrivateContext->pipeline), stream->sinkbin)))
	{
		MW_LOG_ERR("Failed to add playbin for track[%d] to pipeline", streamId);
		g_clear_object(&stream->sinkbin);
		return -1;
	}

	gint flags;
	g_object_get(stream->sinkbin, "flags", &flags, NULL);									/* Read the state of the current flags */
	MW_LOG_MIL("playbin flags1: 0x%x", flags);

	bool isSub = (eGST_MEDIATYPE_SUBTITLE == streamId);
	privatePlayer->socInterface->SetPlaybackFlags(flags, isSub);
	g_object_set(stream->sinkbin, "flags", flags, NULL); // needed?
	
	GstMediaFormat mediaFormat = (GstMediaFormat)m_gstConfigParam->media;
	if((mediaFormat != eGST_MEDIAFORMAT_PROGRESSIVE) || ( m_gstConfigParam->appSrcForProgressivePlayback))
	{
		g_object_set(stream->sinkbin, "uri", "appsrc://", NULL);			/* Assign uri property to appsrc, this will enable data insertion into pipeline */
		privatePlayer->SignalConnect(stream->sinkbin, "deep-notify::source", G_CALLBACK(gst_found_source), this);
	}
	else
	{
		GstPluginFeature* pluginFeature = gst_registry_lookup_feature (gst_registry_get (), "souphttpsrc");		//increasing souphttpsrc priority
		if (pluginFeature == NULL)
		{
			MW_LOG_ERR("InterfacePlayerRDK: souphttpsrc plugin feature not available;");
		}
		else
		{
			MW_LOG_INFO("InterfacePlayerRDK: souphttpsrc plugin priority set to GST_RANK_PRIMARY + 111");
			gst_plugin_feature_set_rank(pluginFeature, GST_RANK_PRIMARY + 111);
			gst_object_unref(pluginFeature);
		}
		g_object_set(stream->sinkbin, "uri", manifest.c_str(), NULL);
		privatePlayer->SignalConnect(stream->sinkbin, "source-setup", G_CALLBACK(httpsoup_source_setup), this);
	}

	if (( ((mediaFormat == eGST_MEDIAFORMAT_DASH || mediaFormat == eGST_MEDIAFORMAT_HLS_MP4) &&
		   m_gstConfigParam->seamlessAudioSwitch))
		||
		(mediaFormat == eGST_MEDIAFORMAT_DASH && eGST_MEDIATYPE_VIDEO == streamId &&
		 m_gstConfigParam->enablePTSReStamp))
	{
		// Send the media_stream object so that qtdemux can be instantly mapped to media type without caps/parent check
		g_signal_connect(stream->sinkbin, "element_setup", G_CALLBACK(element_setup_cb), pInterfacePlayerRDK);
	}
	if (eGST_MEDIATYPE_VIDEO == streamId && (mediaFormat==eGST_MEDIAFORMAT_DASH || mediaFormat==eGST_MEDIAFORMAT_HLS_MP4))
	{
		// enable multiqueue
		int MaxGstVideoBufBytes = m_gstConfigParam->videoBufBytes;
		MW_LOG_INFO("Setting gst Video buffer size bytes to %d", MaxGstVideoBufBytes);
		privatePlayer->socInterface->SetVideoBufferSize(stream->sinkbin, MaxGstVideoBufBytes);
	}
	if (eGST_MEDIATYPE_AUDIO == streamId)
	{
		privatePlayer->socInterface->ConfigurePluginPriority();
	}
	if (!PI_PROFILE_GST_CALL("gst_element_sync_state_with_parent", gst_element_sync_state_with_parent(stream->sinkbin)))
	{
		MW_LOG_ERR("Failed to activate playbin for track[%d]", streamId);
		PI_PROFILE_GST_CALL("gst_bin_remove", gst_bin_remove(GST_BIN(interfacePlayerPriv->gstPrivateContext->pipeline), stream->sinkbin));
		g_clear_object(&stream->sinkbin);
		return -1;
	}
	return 0;
}

/**
 * @fn SendGstEvents
 * @param[in] mediaType stream type
 */
void InterfacePlayerPriv::SendGstEvents(int mediaType, GstClockTime pts, int enableGstPosQuery, bool enablePTSReStamp, int vodTrickModeFPS)
{
	gst_media_stream* stream = &gstPrivateContext->stream[mediaType];
	gboolean enableOverride = FALSE;
	GstPad* sourceEleSrcPad = gst_element_get_static_pad(GST_ELEMENT(stream->source), "src");       /* Retrieves the src pad */

	if(stream->pendingSeek)
	{
		bool pendingSeekRan = false;
		gboolean pendingSeekSucceeded = FALSE;
		if(gstPrivateContext->seekPosition >= 0)
		{
			MW_LOG_MIL("gst_element_seek_simple! mediaType:%d pts:%" GST_TIME_FORMAT " seekPosition:%" GST_TIME_FORMAT,
				mediaType, GST_TIME_ARGS(pts), GST_TIME_ARGS(gstPrivateContext->seekPosition * GST_SECOND));
			pendingSeekRan = true;
			pendingSeekSucceeded = PI_PROFILE_GST_CALL("gst_element_seek_simple",
				gst_element_seek_simple(GST_ELEMENT(stream->source), GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH,
										(gstPrivateContext->seekPosition * GST_SECOND)));
			if(!pendingSeekSucceeded)
			{
				MW_LOG_ERR("Seek failed");
			}

		}
		MW_LOG_MIL("InterfacePlayerRDK: Flush pending seek mediaType=%d ran=%d result=%s position=%f"
				   " seekFlags=GST_SEEK_FLAG_FLUSH",
				   mediaType, pendingSeekRan,
				   !pendingSeekRan ? "not-run" : (pendingSeekSucceeded ? "success" : "failure"),
				   gstPrivateContext->seekPosition);
		stream->pendingSeek = false;
	}

	enableOverride = SendQtDemuxOverrideEvent(mediaType, pts, enablePTSReStamp, vodTrickModeFPS); //need to change to priv
	GstMediaType type = static_cast<GstMediaType>(mediaType);

	if (type == eGST_MEDIATYPE_VIDEO)
	{
		// Westerossink gives position as an absolute value from segment.start. In Player's GStreamer pipeline
		// appsrc's base class - basesrc sends an additional segment event since we performed a flushing seek.
		// To figure out the new segment.start, we need to send a segment query which will be replied
		// by basesrc to get the updated segment event values.
		// When override is enabled qtdemux internally restamps and sends segment.start = 0 which is part of
		// Player's change in qtdemux so we don't need to query segment.start
		// Enabling position query based progress reporting for non-westerossink configurations.
		// Player will send a segment.start query if segmentStart is -1.
		if (enableGstPosQuery && (enableOverride == FALSE))
		{
			gstPrivateContext->segmentStart = -1;
		}
		else
		{
			gstPrivateContext->segmentStart = 0;
		}
	}

	if (stream->format == GST_FORMAT_ISO_BMFF)
	{
		// There is a possibility that only single protection event is queued for multiple type
		// since they are encrypted using same id. Hence check if protection event is queued for
		// other types
		GstEvent* event = gstPrivateContext->protectionEvent[mediaType];
		if (event == NULL)
		{
			// Check protection event for other types
			for (int i = 0; i < GST_TRACK_COUNT; i++)
			{
				if (i != mediaType && gstPrivateContext->protectionEvent[i] != NULL)
				{
					event = gstPrivateContext->protectionEvent[i];
					break;
				}
			}
		}
		if(event)
		{
			MW_LOG_MIL("pushing protection event! mediatype: %d", type);
			if (!gst_pad_push_event(sourceEleSrcPad, gst_event_ref(event)))
			{
				MW_LOG_ERR("push protection event failed!");
			}
		}
	}
	gst_object_unref(sourceEleSrcPad);
	stream->resetPosition = false;
}

/**
 * @fn SendQtDemuxOverrideEvent
 * @param[in] mediaType stream type
 * @param[in] pts position value of buffer
 * @param[in] ptr buffer pointer
 * @param[in] len length of buffer
 * @ret TRUE if override is enabled, FALSE otherwise
 */
gboolean InterfacePlayerPriv::SendQtDemuxOverrideEvent(int mediaType, GstClockTime pts, bool enablePTSReStamp, int vodTrickModeFPS, const void *ptr, size_t len)
{
	gst_media_stream* stream = &gstPrivateContext->stream[mediaType];
	gboolean enableOverride = false;
	GstMediaType type = static_cast<GstMediaType>(mediaType);

	if (!enablePTSReStamp)
	{
		enableOverride = (gstPrivateContext->rate != GST_NORMAL_PLAY_RATE);
	}
	GstPad* sourceEleSrcPad = gst_element_get_static_pad(GST_ELEMENT(stream->source), "src");       /* Retrieves the src pad */
	if (stream->format == GST_FORMAT_ISO_BMFF && type != eGST_MEDIATYPE_SUBTITLE)
	{
		/*      The below statement creates a new eventStruct with the player's name suffixed with '_override' and sets its three variables as follows:-
		 1) the variable 'enable' has datatype of G_TYPE_BOOLEAN and has value enableOverride.
		 2) the variable 'rate' has datatype of G_TYPE_FLOAT and is set to (float)playerInstance->gstPrivateContext->rate.
		 3) the variable playerName suffixed with 'player' has datatype of G_TYPE_BOOLEAN and a value of TRUE.
		 */
		std::string overrideName = mPlayerName + "_override";
		std::string player = mPlayerName + "player";	
		GstStructure * eventStruct = gst_structure_new(overrideName.c_str(), "enable", G_TYPE_BOOLEAN, enableOverride, "rate", G_TYPE_FLOAT, (float)gstPrivateContext->rate, player.c_str(), G_TYPE_BOOLEAN, TRUE, "fps", G_TYPE_UINT, (guint)vodTrickModeFPS, NULL);
		if (!gst_pad_push_event(sourceEleSrcPad, gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM, eventStruct)))
		{
			MW_LOG_ERR("Error on sending qtdemux override event");
		}
	}
	gst_object_unref(sourceEleSrcPad);
	return enableOverride;
}

/**
 *  @brief Check if audio buffers to be forwarded or not
 */
bool InterfacePlayerRDK::ForwardAudioBuffersToAux()
{
	return (interfacePlayerPriv->gstPrivateContext->forwardAudioBuffers && interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUX_AUDIO].format != GST_FORMAT_INVALID);
}

/**
 *  @brief Get the video rectangle co-ordinates
 */
std::string InterfacePlayerRDK::GetVideoRectangle()
{
	return std::string(interfacePlayerPriv->gstPrivateContext->videoRectangle);
}

void InterfacePlayerRDK::SetSubtitlePtsOffset(std::uint64_t pts_offset)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::SetSubtitlePtsOffset");
	if (interfacePlayerPriv->gstPrivateContext->usingRialtoSink)
	{
		if(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].source)
		{
			MW_LOG_INFO("usingRialtoSink pts_offset gst_seek_simple %" PRIu64 "", pts_offset);
			GstClockTime pts = ((double)pts_offset) * GST_SECOND;
			GstStructure *structure{gst_structure_new("set-pts-offset", "pts-offset", G_TYPE_UINT64, pts, nullptr)};
			if (!gst_element_send_event(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].source, gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM_OOB, structure)))
			{
				MW_LOG_WARN("usingRialtoSink Failed to seek text-sink element");
			}
		}
	}
	else if (interfacePlayerPriv->gstPrivateContext->subtitle_sink)
	{
		MW_LOG_INFO("pts_offset %" PRIu64 ", subtitle_sink =%p", pts_offset, interfacePlayerPriv->gstPrivateContext->subtitle_sink);
		//We use seek_pos_seconds as an offset during seek, so we subtract that here to get an offset from zero position
		g_object_set(interfacePlayerPriv->gstPrivateContext->subtitle_sink, "pts-offset", static_cast<std::uint64_t>(pts_offset*1000), NULL);
	}
	else
		MW_LOG_INFO("subtitle_sink is NULL");
}

/**
 * @brief Reset first frame
 */
void InterfacePlayerRDK::ResetFirstFrame(void)
{
	MW_LOG_WARN("Reset first frame");
	interfacePlayerPriv->gstPrivateContext->firstFrameReceived = false;
}

GstPlaybackQualityStruct* InterfacePlayerRDK::GetVideoPlaybackQuality(void)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::GetVideoPlaybackQuality");
	GstStructure *stats= 0;
	GstElement *element;
	if((interfacePlayerPriv->socInterface->IsPlaybackQualityFromSink()))
	{
		element = interfacePlayerPriv->gstPrivateContext->video_sink;
	}
	else
	{
		element = interfacePlayerPriv->gstPrivateContext->video_dec;
	}
	if( element )
	{
		g_object_get( G_OBJECT(element), "stats", &stats, NULL );
		if ( stats )
		{
			const GValue *value;
			value= gst_structure_get_value( stats, "rendered" );
			if ( value )
			{
				interfacePlayerPriv->gstPrivateContext->playbackQuality.rendered= g_value_get_uint64( value );
			}
			value= gst_structure_get_value( stats, "dropped" );
			if ( value )
			{
				interfacePlayerPriv->gstPrivateContext->playbackQuality.dropped= g_value_get_uint64( value );
			}
			MW_LOG_MIL("rendered %lld dropped %lld", interfacePlayerPriv->gstPrivateContext->playbackQuality.rendered, interfacePlayerPriv->gstPrivateContext->playbackQuality.dropped);
			gst_structure_free( stats );
			return &interfacePlayerPriv->gstPrivateContext->playbackQuality;
		}
		else
		{
			MW_LOG_ERR("Failed to get sink stats");
		}
	}
	return NULL;
}

/**
 *  @brief Get playback position in MS
 */
long long InterfacePlayerRDK::GetPositionMilliseconds(void)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::GetPositionMilliseconds");
	long long rc = 0;
	if (interfacePlayerPriv->gstPrivateContext->pipeline == NULL)
	{
		MW_LOG_ERR("Pipeline is NULL");
		return rc;
	}
	if (interfacePlayerPriv->gstPrivateContext->positionQuery == NULL)
	{
		MW_LOG_ERR("Position query is NULL");
		return rc;
	}
	// Perform gstreamer query and related operation only when pipeline is playing or if deliberately put in paused
	if (interfacePlayerPriv->gstPrivateContext->pipelineState != GST_STATE_PLAYING &&
		!(interfacePlayerPriv->gstPrivateContext->pipelineState == GST_STATE_PAUSED && interfacePlayerPriv->gstPrivateContext->paused) &&
		// The player should be (and probably soon will be) in the playing state so don't exit early.
		GST_STATE_TARGET(interfacePlayerPriv->gstPrivateContext->pipeline) != GST_STATE_PLAYING)
	{
		MW_LOG_INFO("Pipeline is in %s state %s target state, paused=%d returning position as %lld", gst_element_state_get_name(interfacePlayerPriv->gstPrivateContext->pipelineState), gst_element_state_get_name(GST_STATE_TARGET(interfacePlayerPriv->gstPrivateContext->pipeline)), interfacePlayerPriv->gstPrivateContext->paused, rc);
		return rc;
	}
	gst_media_stream* video = &interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO];
	// segment.start needs to be queried
	if (interfacePlayerPriv->gstPrivateContext->segmentStart == -1)
	{
		GstQuery *segmentQuery = gst_query_new_segment(GST_FORMAT_TIME);
		// Send query to video playbin in pipeline.
		// Special case include trickplay, where only video playbin is active
		// This is to get the actual start position from video decoder/sink. If these element doesn't support the query appsrc should respond
		if (gst_element_query(video->source, segmentQuery) == TRUE)
		{
			gint64 start;
			gst_query_parse_segment(segmentQuery, NULL, NULL, &start, NULL);
			interfacePlayerPriv->gstPrivateContext->segmentStart = GST_TIME_AS_MSECONDS(start);
			MW_LOG_MIL("InterfacePlayerRDK: Segment start: %" G_GINT64_FORMAT, interfacePlayerPriv->gstPrivateContext->segmentStart);
		}
		else
		{
			MW_LOG_ERR("InterfacePlayerRDK: segment query failed");
		}
		gst_query_unref(segmentQuery);
	}
	if (gst_element_query(video->sinkbin,interfacePlayerPriv->gstPrivateContext->positionQuery) == TRUE)
	{
		gint64 pos = 0;
		int rate = interfacePlayerPriv->gstPrivateContext->rate;
		gst_query_parse_position(interfacePlayerPriv->gstPrivateContext->positionQuery, NULL, &pos);
		if ( eGST_MEDIAFORMAT_PROGRESSIVE == static_cast<GstMediaFormat>(m_gstConfigParam->media))
		{
			rate = 1; // MP4 position query always return absolute value
		}
		if (interfacePlayerPriv->gstPrivateContext->segmentStart > 0)
		{
			// Deduct segment.start to find the actual time of media that's played.
			rc = (GST_TIME_AS_MSECONDS(pos) - interfacePlayerPriv->gstPrivateContext->segmentStart) * rate;
			MW_LOG_DEBUG("positionQuery pos - %" G_GINT64_FORMAT " rc - %lld SegStart -%" G_GINT64_FORMAT, GST_TIME_AS_MSECONDS(pos), rc,interfacePlayerPriv->gstPrivateContext->segmentStart);
		}
		else
		{
			rc = GST_TIME_AS_MSECONDS(pos) * rate;
			MW_LOG_DEBUG("positionQuery pos - %" G_GINT64_FORMAT " rc - %lld" , GST_TIME_AS_MSECONDS(pos), rc);
		}
		//MW_LOG_MIL("InterfacePlayerRDK: with positionQuery pos - %" G_GINT64_FORMAT " rc - %lld", GST_TIME_AS_MSECONDS(pos), rc);
		//positionQuery is not unref-ed here, because it could be reused for future position queries
	}
	return rc;
}

/**
 *  @brief Get playback duration in MS
 */
long InterfacePlayerRDK::GetDurationMilliseconds(void)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::GetDurationMilliseconds");
	long rc = 0;
	GstQuery *durationQuery = NULL;
	if( interfacePlayerPriv->gstPrivateContext->pipeline )
	{
		if( interfacePlayerPriv->gstPrivateContext->pipelineState == GST_STATE_PLAYING || // playing
		   (interfacePlayerPriv->gstPrivateContext->pipelineState == GST_STATE_PAUSED && interfacePlayerPriv->gstPrivateContext->paused) ) // paused by user
		{
			durationQuery = gst_query_new_duration(GST_FORMAT_TIME);	/*Constructs a new stream duration query object to query in the given format */
			if( durationQuery )
			{
				gboolean res = gst_element_query(interfacePlayerPriv->gstPrivateContext->pipeline,durationQuery);
				if( res )
				{
					gint64 duration;
					gst_query_parse_duration(durationQuery, NULL, &duration); /* parses the value into duration */
					rc = GST_TIME_AS_MSECONDS(duration);
				}
				else
				{
					MW_LOG_ERR("Duration query failed");
				}
				gst_query_unref(durationQuery);		/* Decreases the refcount of the durationQuery. In this case the count will be zero, so it will be freed*/
				durationQuery = NULL;
			}
			else
			{
				MW_LOG_WARN("Duration query is NULL");
			}
		}
		else
		{
			MW_LOG_WARN("Pipeline is in %s state", gst_element_state_get_name(interfacePlayerPriv->gstPrivateContext->pipelineState) );
		}
	}
	else
	{
		MW_LOG_WARN("Pipeline is null");
	}
	return rc;
}
/**
 *  @brief Get video display's width and height
 */
void InterfacePlayerRDK::GetVideoSize(int &width, int &height)
{
	int x;
	int y;
	int w = 0;
	int h = 0;
	if ((4 == sscanf(interfacePlayerPriv->gstPrivateContext->videoRectangle, "%d,%d,%d,%d", &x, &y, &w, &h)) && (w > 0) && (h > 0))
	{
		width = w;
		height = h;
	}
}

void InterfacePlayerRDK::SetSubtitleMute(bool muted)
{
	interfacePlayerPriv->gstPrivateContext->subtitleMuted = muted;
	if (interfacePlayerPriv->gstPrivateContext->subtitle_sink)
	{
		MW_LOG_INFO("muted %d, subtitle_sink =%p", muted, interfacePlayerPriv->gstPrivateContext->subtitle_sink);
		g_object_set(interfacePlayerPriv->gstPrivateContext->subtitle_sink, "mute", interfacePlayerPriv->gstPrivateContext->subtitleMuted ? TRUE : FALSE, NULL);		/* Update the 'mute' property of the sink */
	}
	else
		MW_LOG_INFO("subtitle_sink is NULL");
}

/**
 *  @brief Set video display rectangle co-ordinates
 */
void InterfacePlayerRDK::SetVideoRectangle(int x, int y, int w, int h)
{
	PI_PLAYER_PROFILE_SCOPE("player_set_video_rectangle");
	int currentX = 0, currentY = 0, currentW = 0, currentH = 0;
	if (strcmp(interfacePlayerPriv->gstPrivateContext->videoRectangle, "") != 0)
	{
		sscanf(interfacePlayerPriv->gstPrivateContext->videoRectangle,"%d,%d,%d,%d",&currentX,&currentY,&currentW,&currentH);
	}
	//check the existing VideoRectangle co-ordinates
	if ((currentX == x) && (currentY == y) && (currentW == w) && (currentH == h))
	{
		MW_LOG_TRACE("Ignoring new co-ordinates, same as current Rect (x:%d, y:%d, w:%d, h:%d)", currentX, currentY, currentW, currentH);
		//ignore setting same rectangle co-ordinates and return
		return;
	}
	snprintf(interfacePlayerPriv->gstPrivateContext->videoRectangle, sizeof(interfacePlayerPriv->gstPrivateContext->videoRectangle), "%d,%d,%d,%d", x,y,w,h);
	MW_LOG_MIL("Rect %s, video_sink =%p",
			   interfacePlayerPriv->gstPrivateContext->videoRectangle, interfacePlayerPriv->gstPrivateContext->video_sink);
	if (m_gstConfigParam->enableRectPropertyCfg)
	{
		if (interfacePlayerPriv->gstPrivateContext->video_sink)
		{
			g_object_set(interfacePlayerPriv->gstPrivateContext->video_sink, "rectangle", interfacePlayerPriv->gstPrivateContext->videoRectangle, NULL);
		}
		else
		{
			MW_LOG_WARN("Scaling not possible at this time");
		}
	}
	else
	{
		MW_LOG_WARN("New co-ordinates ignored since westerossink is used");
	}
}

/**
 *  @brief Un-pause pipeline and notify buffer end event to player
 */
bool InterfacePlayerRDK::StopBuffering(bool forceStop, bool &isPlaying)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::StopBuffering");
	bool sendEndEvent = false;
	if (interfacePlayerPriv->gstPrivateContext->video_dec)
	{
		int frames = -1;
		g_object_get(interfacePlayerPriv->gstPrivateContext->video_dec,"queued_frames",(uint*)&frames,NULL);
		bool stopBuffering = forceStop;
		if( !stopBuffering )
		{
			if (frames == -1 || frames >= m_gstConfigParam->framesToQueue)
			{
				stopBuffering = true;
			}
		}

		if (!stopBuffering)
		{
			static int bufferLogCount = 0;
			if (0 == (bufferLogCount++ % 10) )
			{
				MW_LOG_WARN("Not enough data available to stop buffering, frames %d !", frames);
			}
		}

		else
		{
			MW_LOG_MIL("Enough data available to stop buffering, frames %d !", frames);
			GstState current, pending;

			if(GST_STATE_CHANGE_FAILURE == gst_element_get_state(interfacePlayerPriv->gstPrivateContext->pipeline, &current, &pending, 0 * GST_MSECOND))
			{
				sendEndEvent = false;
			}
			else
			{
				isPlaying = true;
				if (current == GST_STATE_PLAYING)
				{
					sendEndEvent = true;
				}
			}
		}

	}
	return sendEndEvent;
}

/**
 *  @brief Retrieve the Closed Caption sink handle from pipeline
 */
unsigned long InterfacePlayerRDK::GetCCDecoderHandle()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::GetCCDecoderHandle");
	gpointer dec_handle = NULL;

	if (interfacePlayerPriv->gstPrivateContext->usingClosedCaptionsControl)
	{
		dec_handle = interfacePlayerPriv->gstPrivateContext->subtitle_sink;
		MW_LOG_INFO("CC Decoder handle %p", dec_handle);
	}
	else
	{
		if(interfacePlayerPriv->gstPrivateContext->video_dec != NULL)
		{
			interfacePlayerPriv->socInterface->GetCCDecoderHandle(&dec_handle, interfacePlayerPriv->gstPrivateContext->video_dec);
		}
		MW_LOG_INFO("CC Decoder handle received %p for video_dec %p", dec_handle, interfacePlayerPriv->gstPrivateContext->video_dec);
	}
	return (unsigned long)dec_handle;
}

/**
 * @brief Wait for source element to be configured.
 */
bool InterfacePlayerRDK::WaitForSourceSetup(int mediaType)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::WaitForSourceSetup");
	bool ret = false;
	GstMediaType type = static_cast<GstMediaType>(mediaType);
	gst_media_stream* stream = &interfacePlayerPriv->gstPrivateContext->stream[type];
	int timeRemaining = DEFAULT_TIMEOUT_FOR_SOURCE_SETUP;
	int waitInterval = 100;  // Polling interval (ms)

	std::unique_lock<std::mutex> lock(mSourceSetupMutex);
	MW_LOG_WARN("Source element[%p] for track[%d] not configured, waiting for setup!", stream->source, type);

	while (timeRemaining >= 0)
	{
		// Wait for either a notification or timeout
		auto timeout = std::chrono::milliseconds(waitInterval);
		mSourceSetupCV.wait_for(lock, timeout);
		if (mPauseInjector)
		{
			//Playback stopped by application
			break;
		}
		else
		{
			if (stream->sourceConfigured)
			{
				MW_LOG_MIL("Source element[%p] for track[%d] setup completed!", stream->source, type);
				ret = true;
				break;
			}
		}

		// Reduce remaining time
		timeRemaining -= waitInterval;
	}

	// If not successful, log timeout
	if (!ret)
	{
		MW_LOG_WARN("Wait for source element setup for track[%d] exited/timed out!", mediaType);
	}

	return ret;
}

/**
 *  @brief Forward buffer to aux pipeline
 */
void InterfacePlayerPriv::ForwardBuffersToAuxPipeline(GstBuffer *buffer, bool pauseInjector, void *user_data)
{
	gst_media_stream *stream = &gstPrivateContext->stream[eGST_MEDIATYPE_AUX_AUDIO];
	InterfacePlayerRDK *instance = static_cast<InterfacePlayerRDK*>(user_data);
	if (!stream->sourceConfigured && stream->format != GST_FORMAT_INVALID)
	{
		bool status = instance->WaitForSourceSetup((int)eGST_MEDIATYPE_AUX_AUDIO);
		if (pauseInjector && !status)
		{
			// Buffer is not owned by us, no need to free
			return;
		}
	}

	GstBuffer *fwdBuffer = gst_buffer_new();
	if (fwdBuffer != NULL)
	{
		if (FALSE == gst_buffer_copy_into(fwdBuffer, buffer, GST_BUFFER_COPY_ALL, 0, -1))
		{
			MW_LOG_ERR("Error while copying audio buffer to auxiliary buffer!!");
			gst_buffer_unref(fwdBuffer);
			return;
		}
		//MW_LOG_TRACE("Forward audio buffer to auxiliary pipeline!!");
		gsize fwdBufferSize = gst_buffer_get_size(fwdBuffer);
		GstFlowReturn ret = PI_PROFILE_GST_CALL("gst_app_src_push_buffer", gst_app_src_push_buffer(GST_APP_SRC(stream->source), fwdBuffer));
		if (ret != GST_FLOW_OK)
		{
			MW_LOG_ERR("gst_app_src_push_buffer error: %d[%s] mediaType %d", ret, gst_flow_get_name (ret), (int)eGST_MEDIATYPE_AUX_AUDIO);
			assert(false);
		}
		else if (PIIsTuneProfileActive() && !stream->tuneTraceAppSrcFirstBufferLogged.exchange(true))
		{
			char detail[96];
			snprintf(detail, sizeof(detail), "media=aux_audio size=%" G_GSIZE_FORMAT,
				fwdBufferSize);
			PILogTuneProfileEvent("gst_appsrc_first_buffer_pushed", detail);
		}
	}
}

bool InterfacePlayerRDK::HandleVideoBufferSent()
{
	bool isFirstBuffer = (interfacePlayerPriv->gstPrivateContext->numberOfVideoBuffersSent == 0);
	interfacePlayerPriv->gstPrivateContext->numberOfVideoBuffersSent++;
	return isFirstBuffer;
}

void InterfacePlayerRDK::SetPlayerName(std::string name)
{
	interfacePlayerPriv->mPlayerName = name;
}

/**
 *  @brief Inject stream buffer to gstreamer pipeline
 */
bool InterfacePlayerRDK::SendHelper(int type, const void *ptr, size_t len, double fpts, double fdts, double fDuration, double fragmentPTSoffset, bool copy, bool initFragment, bool &discontinuity, bool &notifyFirstBufferProcessed, bool &sendNewSegmentEvent, bool &resetTrickUTC, bool &firstBufferPushed)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::SendHelper");
	const gint64 sendHelperStartUs = g_get_monotonic_time();
	GstMediaType mediaType = static_cast<GstMediaType>(type);
	GstClockTime pts = (GstClockTime)(fpts * GST_SECOND);
	GstClockTime dts = (GstClockTime)(fdts * GST_SECOND);
	GstClockTime duration = (GstClockTime)(fDuration * 1000000000LL);
	gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[mediaType];
	if (eGST_MEDIATYPE_SUBTITLE == mediaType && discontinuity)
	{
		MW_LOG_WARN( "[%d] Discontinuity detected - setting subtitle clock to %" GST_TIME_FORMAT " dAR %d rP %d init %d sC %d",
					mediaType,
					GST_TIME_ARGS(pts),
					!mPauseInjector,
					stream->resetPosition,
					initFragment,
					stream->sourceConfigured );
		//gst_element_seek_simple(GST_ELEMENT(stream->source), GST_FORMAT_TIME, GST_SEEK_FLAG_NONE, pts);
	}

	bool segmentEventSent = false;
	bool isFirstBuffer = stream->resetPosition;
	bool firstAppSrcPushSucceeded = false;
	// Make sure source element is present before data is injected
	// If format is FORMAT_INVALID, we don't know what we are doing here
	{
		PI_PROFILE_SCOPE("SendHelper::source_lock_wait");
		pthread_mutex_lock(&stream->sourceLock);
	}

	if (!stream->sourceConfigured && stream->format != GST_FORMAT_INVALID)
	{
		bool status = WaitForSourceSetup(type);

		if (mPauseInjector || !status)
		{
			pthread_mutex_unlock(&stream->sourceLock);
			return false;
		}
	}
	if (isFirstBuffer)
	{
		//Send Gst Event when first buffer received after new tune, seek or period change
		int enableGstQuery = m_gstConfigParam->enableGstPosQuery;
		interfacePlayerPriv->SendGstEvents((int)mediaType, pts, enableGstQuery, m_gstConfigParam->enablePTSReStamp, m_gstConfigParam->vodTrickModeFPS);

		if (mediaType == eGST_MEDIATYPE_AUDIO && ForwardAudioBuffersToAux())
		{
			interfacePlayerPriv->SendGstEvents((int)eGST_MEDIATYPE_AUX_AUDIO, pts, enableGstQuery, m_gstConfigParam->enablePTSReStamp, m_gstConfigParam->vodTrickModeFPS);
		}

		// included to fix av sync / trickmode speed issues
		// Also add check for trick-play on 1st frame.
		if( interfacePlayerPriv->gstPrivateContext->video_sink &&
			sendNewSegmentEvent == true)
		{
			interfacePlayerPriv->SendNewSegmentEvent(mediaType, pts, 0);
			segmentEventSent = true;
		}
		MW_LOG_DEBUG("mediaType[%d] SendGstEvents - first buffer received !!! initFragment: %d, pts: %" G_GUINT64_FORMAT, mediaType, initFragment, pts);
	}

	sendNewSegmentEvent = segmentEventSent;
	bool bPushBuffer = !mPauseInjector;
	if(bPushBuffer)
	{
		GstBuffer *buffer;

		// If pts restamp is enabled in config
		// we need to set the pts offset used for subtitles else set it to 0
		gint64 pts_offset;

		if (m_gstConfigParam->enablePTSReStamp)
		{
			pts_offset = -(gint64)(fragmentPTSoffset * 1000L);
		}
		else
		{
			pts_offset = 0;
		}

		if(copy)
		{
			buffer = gst_buffer_new_and_alloc((guint)len);

			if (buffer)
			{
				GstMapInfo map;
				gst_buffer_map(buffer, &map, GST_MAP_WRITE);
				memcpy(map.data, ptr, len);
				gst_buffer_unmap(buffer, &map);
				GST_BUFFER_PTS(buffer) = pts;
				GST_BUFFER_DTS(buffer) = dts;
				GST_BUFFER_DURATION(buffer) = duration;
				if (mediaType == eGST_MEDIATYPE_SUBTITLE)
					GST_BUFFER_OFFSET(buffer) = pts_offset;

				MW_LOG_DEBUG("Sending segment for mediaType[%d]. pts %" G_GUINT64_FORMAT " dts %" G_GUINT64_FORMAT, mediaType, pts, dts);
				MW_LOG_DEBUG(" fragmentPTSoffset %" G_GINT64_FORMAT, pts_offset);
			}
			else
			{
				bPushBuffer = false;
			}
		}
		else
		{ // transfer
			buffer = gst_buffer_new_wrapped((gpointer)ptr,(gsize)len);

			if (buffer)
			{
				GST_BUFFER_PTS(buffer) = pts;
				GST_BUFFER_DTS(buffer) = dts;
				GST_BUFFER_DURATION(buffer) = duration;
				if (mediaType == eGST_MEDIATYPE_SUBTITLE)
					GST_BUFFER_OFFSET(buffer) = pts_offset;

				MW_LOG_INFO("Sending segment for mediaType[%d]. pts %" G_GUINT64_FORMAT " dts %" G_GUINT64_FORMAT" len:%zu init:%d discontinuity:%d dur:%" G_GUINT64_FORMAT,
							mediaType, pts, dts, len, initFragment, discontinuity,duration);

			}
			else
			{
				bPushBuffer = false;
			}
		}

		if (bPushBuffer)
		{
			if (mediaType == eGST_MEDIATYPE_AUDIO && ForwardAudioBuffersToAux())
			{
				interfacePlayerPriv->ForwardBuffersToAuxPipeline(buffer, mPauseInjector, this);
			}
			if( mediaType<2 && m_gstConfigParam->useMp4Demux &&
			   !copy /* avoid using this path for hls/ts */ )
			{
				static Mp4Demux *m_mp4Demux[2];
				Mp4Demux *mp4Demux = m_mp4Demux[mediaType];
				if( !mp4Demux )
				{
					mp4Demux = new Mp4Demux();
					m_mp4Demux[mediaType] = mp4Demux;
				}
				mp4Demux->Parse(ptr,len);
				int count = mp4Demux->count();
				if( count>0 )
				{ // media segment
					for( int i=0; i<count; i++ )
					{
						size_t sampleLen = mp4Demux->getLen(i);
						double pts = mp4Demux->getPts(i);
						double dts = mp4Demux->getDts(i);
						double dur = mp4Demux->getDuration(i);
						gpointer data = g_malloc(sampleLen);
						if( data )
						{
							memcpy( data, mp4Demux->getPtr(i), sampleLen );
							GstBuffer *gstBuffer = gst_buffer_new_wrapped( data, sampleLen);
							GST_BUFFER_PTS(gstBuffer) = (GstClockTime)(pts * GST_SECOND);
							GST_BUFFER_DTS(gstBuffer) = (GstClockTime)(dts * GST_SECOND);
							GST_BUFFER_DURATION(gstBuffer) = (GstClockTime)(dur * 1000000000LL);
							GstFlowReturn ret = PI_PROFILE_GST_CALL("gst_app_src_push_buffer", gst_app_src_push_buffer(GST_APP_SRC(stream->source),gstBuffer));
							if( ret == GST_FLOW_OK )
							{
								firstAppSrcPushSucceeded = true;
								stream->bufferUnderrun = false;
								if( isFirstBuffer )
								{
									firstBufferPushed = true;
									stream->firstBufferProcessed = true;
								}
							}
						}
					}
				}
				else
				{ // init header
					mp4Demux->setCaps( GST_APP_SRC(stream->source) );
				}
				if( !copy )
				{
					g_free((gpointer)ptr);
				}
			}
			else
			{
				GstFlowReturn ret = PI_PROFILE_GST_CALL("gst_app_src_push_buffer", gst_app_src_push_buffer(GST_APP_SRC(stream->source), buffer));
				
				if (ret != GST_FLOW_OK)
				{
					MW_LOG_ERR("gst_app_src_push_buffer error: %d[%s] mediaType %d", ret, gst_flow_get_name (ret), (int)mediaType);
					if (ret != GST_FLOW_EOS && ret !=  GST_FLOW_FLUSHING)
					{ // an unexpected error has occurred
						if (mediaType == eGST_MEDIATYPE_SUBTITLE)
						{ // occurs sometimes when injecting subtitle fragments
							if (!stream->source)
							{
								MW_LOG_ERR("subtitle appsrc is NULL");
							}
							else if (!GST_IS_APP_SRC(stream->source))
							{
								MW_LOG_ERR("subtitle appsrc is invalid");
							}
						}
						else
						{ // if we get here, something has gone terribly wrong
							assert(0);
						}
					}
				}
				else if (stream->bufferUnderrun)
				{
					stream->bufferUnderrun = false;
				}
				if (ret == GST_FLOW_OK)
				{
					firstAppSrcPushSucceeded = true;
				}
				
				// PROFILE_BUCKET_FIRST_BUFFER after successful push of first gst buffer
				if (isFirstBuffer == true && ret == GST_FLOW_OK)
					firstBufferPushed = true;
				if (!stream->firstBufferProcessed && !initFragment)
				{
					stream->firstBufferProcessed = true;
				}
			}
		}
	}
	discontinuity = isFirstBuffer || discontinuity;
	if (bPushBuffer && PIIsTuneProfileActive())
	{
		/* Every injected fragment until the tune ends: which track, how big, how long SendHelper took
		 * and how full appsrc already was. Shows whether preroll waits for AAMP's data or for the sinks. */
		char counterName[48];
		snprintf(counterName, sizeof(counterName), "sendhelper_%s", gstGetMediaTypeName(mediaType));
		const double callMs = (g_get_monotonic_time() - sendHelperStartUs) / 1000.0;
		const unsigned calls = PITuneProfileCount(counterName, callMs);
		if (calls <= 16)
		{
			guint64 queuedBytes = 0;
			if (stream->source && GST_IS_APP_SRC(stream->source))
			{
				g_object_get(stream->source, "current-level-bytes", &queuedBytes, NULL);
			}
			char detail[256];
			snprintf(detail, sizeof(detail),
				"media=%s n=%u init=%d ok=%d size=%zu pts_s=%.3f dts_s=%.3f dur_ms=%.0f first=%d discont=%d call_ms=%.2f appsrc_queued_bytes=%" G_GUINT64_FORMAT,
				gstGetMediaTypeName(mediaType), calls, initFragment, firstAppSrcPushSucceeded, len, fpts, fdts,
				fDuration * 1000.0, isFirstBuffer, discontinuity, callMs, queuedBytes);
			PILogTuneProfileEvent("gst_appsrc_push", detail);
		}
	}
	pthread_mutex_unlock(&stream->sourceLock);
	if (firstAppSrcPushSucceeded && PIIsTuneProfileActive() &&
		!stream->tuneTraceAppSrcFirstBufferLogged.exchange(true))
	{
		char detail[160];
		snprintf(detail, sizeof(detail),
				"media=%s size=%zu pts_s=%.3f dts_s=%.3f duration_ms=%" G_GUINT64_FORMAT " init=%d",
				gstGetMediaTypeName(mediaType), len, fpts, fdts,
				duration / GST_MSECOND, initFragment);
		PILogTuneProfileEvent("gst_appsrc_first_buffer_pushed", detail);
	}
	if (isFirstBuffer)
	{
		if (!interfacePlayerPriv->gstPrivateContext->using_westerossink && !interfacePlayerPriv->gstPrivateContext->usingRialtoSink)
		{
			notifyFirstBufferProcessed = true;
		}
		resetTrickUTC = interfacePlayerPriv->socInterface->ResetTrickUTC();
	}
	if (eGST_MEDIATYPE_VIDEO == mediaType)
	{
		interfacePlayerPriv->gstPrivateContext->numberOfVideoBuffersSent++;
	}
	return bPushBuffer;
}

void InterfacePlayerRDK::PauseInjector()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::PauseInjector");
	std::unique_lock<std::mutex> lock(mSourceSetupMutex);
	mPauseInjector = true;
}

void InterfacePlayerRDK::ResumeInjector()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::ResumeInjector");
	std::unique_lock<std::mutex> lock(mSourceSetupMutex);
	mPauseInjector = false;
	mSourceSetupCV.notify_all();
}

/**
 *  @brief Send new segment event to pipeline
 */
void InterfacePlayerPriv::SendNewSegmentEvent(int type, GstClockTime startPts ,GstClockTime stopPts)
{
	GstMediaType mediaType = static_cast<GstMediaType>(type);
	gst_media_stream* stream = &gstPrivateContext->stream[mediaType];
	if (stream->format == GST_FORMAT_ISO_BMFF)
	{
		GstSegment segment;
		gst_segment_init(&segment, GST_FORMAT_TIME);

		segment.start = startPts;
		segment.position = 0;
		segment.rate = GST_NORMAL_PLAY_RATE;
		segment.applied_rate = GST_NORMAL_PLAY_RATE;

		if(stopPts)
		{
			segment.stop = stopPts;
		} 

		if( (GstMediaType)mediaType == eGST_MEDIATYPE_VIDEO )
		{
			bool isVideoMaster = socInterface->IsVideoMaster(gstPrivateContext->video_sink);
			if( !isVideoMaster )
			{
				// set applied_rate to trickplay rate if video sink doesn't use vmaster
				// so that it can correctly handle there being no audio
				segment.applied_rate = gstPrivateContext->rate;
			}
		}

		if (gstPrivateContext->usingRialtoSink)
		{
			GstCaps *currentCaps = gst_app_src_get_caps(GST_APP_SRC(stream->source));
			if (currentCaps != NULL)
			{
				GstSample *sample = gst_sample_new (nullptr, currentCaps, &segment, nullptr);
				if (sample != NULL)
				{
					MW_LOG_INFO("Pushing sample with segment for mediaType[%d]. start %" G_GUINT64_FORMAT " stop %" G_GUINT64_FORMAT" rate %f applied_rate %f", mediaType, segment.start, segment.stop, segment.rate, segment.applied_rate);
					if (GST_FLOW_OK != gst_app_src_push_sample(GST_APP_SRC(stream->source), sample))
					{
						MW_LOG_ERR("Failed to push sample with segment for mediaType[%d]", mediaType);
					}
					gst_sample_unref(sample);
				}
				else
				{
					MW_LOG_ERR("Failed to create sample for mediaType[%d]", mediaType);
				}
				gst_caps_unref(currentCaps);
			}
			else
			{
				MW_LOG_WARN("Cannot push segment for mediaType[%d] - caps not yet set on appsrc", mediaType);
			}
		}

		else
		{
			MW_LOG_INFO("Sending segment event for mediaType[%d]. start %" G_GUINT64_FORMAT " stop %" G_GUINT64_FORMAT" rate %f applied_rate %f", mediaType, segment.start, segment.stop, segment.rate, segment.applied_rate);
			GstPad* sourceEleSrcPad = gst_element_get_static_pad(GST_ELEMENT(stream->source), "src");
			GstEvent* event = gst_event_new_segment (&segment);
			if (!gst_pad_push_event(sourceEleSrcPad, event))
			{
				MW_LOG_ERR("Failed to push segment event for mediaType[%d]", mediaType);
			}
			gst_object_unref(sourceEleSrcPad);			

		}
	}
}

/**
 *  @brief Generate a protection event
 */
void InterfacePlayerRDK::QueueProtectionEvent(const std::string& formatType, const char *protSystemId, const void *initData, size_t initDataSize, int mediaType)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::QueueProtectionEvent");
	/* There is a possibility that only single protection event is queued for multiple type since they are encrypted using same id.
	 * Don't worry if you see only one protection event queued here.
	 */
	GstMediaType type = static_cast<GstMediaType>(mediaType);
	pthread_mutex_lock(&mProtectionLock);
	if (interfacePlayerPriv->gstPrivateContext->protectionEvent[type] != NULL)
	{
		MW_LOG_MIL("Previously cached protection event is present for type(%d), clearing!", type);
		gst_event_unref(interfacePlayerPriv->gstPrivateContext->protectionEvent[type]);
		interfacePlayerPriv->gstPrivateContext->protectionEvent[type] = NULL;
	}
	pthread_mutex_unlock(&mProtectionLock);

	MW_LOG_MIL("Queueing protection event for type(%d) keysystem(%s) initData(%p) initDataSize(%zu)", type, protSystemId, initData, initDataSize);

	/* Giving invalid initData into ProtectionEvent causing "GStreamer-CRITICAL" assertion error. So if the initData is valid then its good to call the ProtectionEvent further. */
	if (initData && initDataSize)
	{
		GstBuffer *pssi;

		pssi = gst_buffer_new_wrapped(PLAYER_G_MEMDUP (initData, initDataSize), (gsize)initDataSize);
		pthread_mutex_lock(&mProtectionLock);
		interfacePlayerPriv->gstPrivateContext->protectionEvent[type] = gst_event_new_protection (protSystemId, pssi, formatType.c_str());
		pthread_mutex_unlock(&mProtectionLock);

		gst_buffer_unref (pssi);
	}
}

/**
 *  @brief Cleanup generated protection event
 */
void InterfacePlayerRDK::ClearProtectionEvent()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::ClearProtectionEvent");
	pthread_mutex_lock(&mProtectionLock);
	for (int i = 0; i < GST_TRACK_COUNT; i++)
	{
		if(interfacePlayerPriv->gstPrivateContext->protectionEvent[i])
		{
			MW_LOG_MIL("removing protection event! ");
			gst_event_unref (interfacePlayerPriv->gstPrivateContext->protectionEvent[i]);
			interfacePlayerPriv->gstPrivateContext->protectionEvent[i] = NULL;
		}
	}
	pthread_mutex_unlock(&mProtectionLock);
}
/**
 * @brief Validate pipeline state transition within a max timeout
 * @param[in] _this pointer to InterfacePlayerRDK instance
 * @param[in] stateToValidate state to be validated
 * @param[in] msTimeOut max timeout in MS
 * @retval Current pipeline state
 */
static GstState validateStateWithMsTimeout( InterfacePlayerRDK *pInterfacePlayerRDK, GstState stateToValidate, guint msTimeOut)
{
	GstState gst_current;
	GstState gst_pending;
	float timeout = 100.0;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	gint gstGetStateCnt = GST_ELEMENT_GET_STATE_RETRY_CNT_MAX;

	do
	{
		if ((GST_STATE_CHANGE_SUCCESS
			 == gst_element_get_state(privatePlayer->gstPrivateContext->pipeline, &gst_current, &gst_pending, timeout * GST_MSECOND))
			&& (gst_current == stateToValidate))
		{
			GST_WARNING(
						"validateStateWithMsTimeout - PIPELINE gst_element_get_state - SUCCESS : State = %d, Pending = %d",
						gst_current, gst_pending);
			return gst_current;
		}
		g_usleep (msTimeOut * 1000); // Let pipeline safely transition to required state
	}
	while ((gst_current != stateToValidate) && (gstGetStateCnt-- != 0));

	MW_LOG_ERR("validateStateWithMsTimeout - PIPELINE gst_element_get_state - FAILURE : State = %d, Pending = %d",
			   gst_current, gst_pending);
	return gst_current;
}

/**
 *  @brief To pause/play pipeline
 */
bool InterfacePlayerRDK::Pause(bool pause , bool forceStopGstreamerPreBuffering)
{
	PI_PLAYER_PROFILE_SCOPE("player_pause");
	bool retValue = true;
	if (interfacePlayerPriv->gstPrivateContext->pipeline != NULL)
	{
		GstState nextState = pause ? GST_STATE_PAUSED : GST_STATE_PLAYING;
		interfacePlayerPriv->gstPrivateContext->buffering_target_state = nextState;

		if (GST_STATE_PAUSED == nextState && forceStopGstreamerPreBuffering)
		{
			/* maybe in a timing case during the playback start,
			 * gstreamer pre buffering and underflow buffering runs simultaneously and
			 * it will end up pausing the pipeline due to buffering_target_state has the value as GST_STATE_PAUSED.
			 * To avoid this case, stopping the gstreamer pre buffering logic by setting the buffering_in_progress to false
			 * and the resume play will be handled from StopBuffering once after getting enough buffer/frames.
			 */
			interfacePlayerPriv->gstPrivateContext->buffering_in_progress = false;
		}

		GstStateChangeReturn rc = SetStateWithWarnings(interfacePlayerPriv->gstPrivateContext->pipeline, nextState, PI_PLAYER_PROFILE_ACTIVE());
		if (GST_STATE_CHANGE_ASYNC == rc)
		{
			/* CID:330433 Waiting while holding lock. Sleep introduced in validateStateWithMsTimeout to prevent continuous polling when synchronizing pipeline state.
			 * Too risky to remove mutex lock. It may be replaced if approach is redesigned in future */
			/* wait a bit longer for the state change to conclude */
			if (nextState != validateStateWithMsTimeout(this,nextState, 100))
			{
				MW_LOG_ERR("InterfacePlayerRDK_Pause - validateStateWithMsTimeout - FAILED GstState %d", nextState);
			}
		}
		else if (GST_STATE_CHANGE_SUCCESS != rc)
		{
			MW_LOG_ERR("InterfacePlayerRDK_Pause - gst_element_set_state - FAILED rc %d", rc);
		}
		
		interfacePlayerPriv->gstPrivateContext->buffering_target_state = nextState;
		interfacePlayerPriv->gstPrivateContext->paused = pause;
		interfacePlayerPriv->gstPrivateContext->pendingPlayState = false;
	}
	else
	{
		MW_LOG_WARN("Pipeline is NULL");
		retValue = false;
	}
	return retValue;
}

/**
 *  @brief Check if PTS is changing
 *  @retval true if PTS changed from lastKnown PTS or timeout hasn't expired, will optimistically return true if video-pts attribute is not available from decoder
 */
bool InterfacePlayerRDK::CheckForPTSChangeWithTimeout(long timeout)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::CheckForPTSChangeWithTimeout");
	bool ret = true;
	gint64 currentPTS = GetVideoPTS();			/* Gets the currentPTS from the 'video-pts' property of the element */
	if (currentPTS != 0)
	{
		if (currentPTS != interfacePlayerPriv->gstPrivateContext->lastKnownPTS)
		{
			MW_LOG_MIL("InterfacePlayerRDK: There is an update in PTS prevPTS:%" G_GINT64_FORMAT " newPTS: %" G_GINT64_FORMAT ,
					   interfacePlayerPriv->gstPrivateContext->lastKnownPTS, currentPTS);
			interfacePlayerPriv->gstPrivateContext->ptsUpdatedTimeMS = NOW_STEADY_TS_MS;			/* save a copy of the current steady clock in milliseconds */
			interfacePlayerPriv->gstPrivateContext->lastKnownPTS = currentPTS;
		}
		else
		{
			long diff = NOW_STEADY_TS_MS - interfacePlayerPriv->gstPrivateContext->ptsUpdatedTimeMS;
			if (diff > timeout)
			{
				MW_LOG_WARN("InterfacePlayerRDK: Video PTS hasn't been updated for %ld ms and timeout - %ld ms", diff, timeout);
				ret = false;
			}
		}
	}
	else
	{
		MW_LOG_MIL("InterfacePlayerRDK: video-pts parsed is: %" G_GINT64_FORMAT ,
				   currentPTS);
	}
	return ret;
}
/**
 *  @brief Check if cache empty for a media type
 */
bool InterfacePlayerRDK::IsCacheEmpty(int Type)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::IsCacheEmpty");
	GstMediaType mediaType = (GstMediaType)Type;
	bool ret = true;
	gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[mediaType];
	if (stream->source)
	{
		guint64 cacheLevel = gst_app_src_get_current_level_bytes (GST_APP_SRC(stream->source));			/*Get the number of currently queued bytes inside stream->source)*/
		if(0 != cacheLevel)
		{
			MW_LOG_TRACE("InterfacePlayerRDK::Cache level  %" G_GUINT64_FORMAT "", cacheLevel);
			ret = false;
		}
		else
		{
			// Changed to MW_LOG_TRACE, to avoid log flooding
			// We're seeing this logged frequently during live linear playback, despite no user-facing problem.
			MW_LOG_TRACE("InterfacePlayerRDK::Cache level empty");
			if (interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO].bufferUnderrun == true ||
				interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].bufferUnderrun == true)				/* Interpret bufferUnderun as cachelevel being empty */
			{
				MW_LOG_WARN("InterfacePlayerRDK::Received buffer underrun signal for video(%d) or audio(%d) previously",interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO].bufferUnderrun,
							interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].bufferUnderrun);
			}
			else
			{
				bool ptsChanged = CheckForPTSChangeWithTimeout(GST_MIN_PTS_UPDATE_INTERVAL);
				if(!ptsChanged)
				{
					//PTS hasn't changed for the timeout value
					MW_LOG_WARN("InterfacePlayerRDK: Appsrc cache is empty and PTS hasn't been updated for more than %dms and ret(%d)",
								GST_MIN_PTS_UPDATE_INTERVAL, ret);
				}
				else
				{
					ret = false;		/* Pts changing, conclude that cache is not empty */
				}
			}
		}
	}
	return ret;
}

/**
 *  @brief Reset EOS SignalledFlag
 */
void InterfacePlayerRDK::ResetEOSSignalledFlag()
{
	interfacePlayerPriv->gstPrivateContext->eosSignalled = false;
}

/**
 *  @brief Checks to see if the pipeline is configured for specified media type
 */
bool InterfacePlayerRDK::PipelineConfiguredForMedia(int type)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::PipelineConfiguredForMedia");
	bool pipelineConfigured = true;

	gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[type];
	if (stream)
	{
		pipelineConfigured = stream->sourceConfigured;
	}
	return pipelineConfigured;
}

bool InterfacePlayerRDK::GetBufferControlData(int iMediaType)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::GetBufferControlData");
	bool GstWaitingForData = false;
	GstState current;
	GstState pending;
	GstMediaType mediaType = (GstMediaType)iMediaType;
	const gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[mediaType];
	gst_element_get_state(stream->sinkbin, &current, &pending, 0);

	/* Transitions to Paused can block due to lack of data
	 ** state should match player's target play/pause state*/
	bool pipelineShouldBePlaying = !interfacePlayerPriv->gstPrivateContext->paused;
	GstWaitingForData = ((pending == GST_STATE_PAUSED) ||
						 (pipelineShouldBePlaying && (current != GST_STATE_PLAYING)));
	if (GstWaitingForData)
	{
		MW_LOG_WARN("BufferControlExternalData %s GStreamer (current %s, %s, should be %s))",
					gstGetMediaTypeName(mediaType), gst_element_state_get_name(current),
					gst_element_state_get_name(pending),
					pipelineShouldBePlaying ? "GST_STATE_PLAYING" : "GST_STATE_PAUSED");
	}
	return GstWaitingForData;
}
bool InterfacePlayerRDK::IsStreamReady(int mediaType)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::IsStreamReady");
	bool StreamReady = false;

	const gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[mediaType];

	StreamReady = stream->sinkbin && stream->sourceConfigured;
	return StreamReady;
}
/**
 *  @brief Signal trick mode discontinuity to gstreamer pipeline
 */
void InterfacePlayerRDK::SignalTrickModeDiscontinuity()
{

	gst_media_stream* stream = &interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_VIDEO];
	if (stream && (interfacePlayerPriv->gstPrivateContext->rate != GST_NORMAL_PLAY_RATE) )
	{
		GstPad* sourceEleSrcPad = gst_element_get_static_pad(GST_ELEMENT(stream->source), "src");
		int vodTrickplayFPS = m_gstConfigParam->vodTrickModeFPS;
		GstStructure * eventStruct = gst_structure_new("aamp-tm-disc", "fps", G_TYPE_UINT, (guint)vodTrickplayFPS, NULL);
		if (!gst_pad_push_event(sourceEleSrcPad, gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM, eventStruct)))
		{
			MW_LOG_WARN("Error on sending player tm-disc");
		}
		else
		{
			MW_LOG_MIL("Sent player tm-disc event");
		}
		gst_object_unref(sourceEleSrcPad);
	}
}

void InterfacePlayerRDK::EnableGstDebugLogging(std::string debugLevel)
{
	if (!debugLevel.empty())
	{
		gst_debug_set_threshold_from_string(debugLevel.c_str(), 1);
	}
}

/**
 *  @brief Process discontinuity for a stream type
 */
bool InterfacePlayerRDK::CheckDiscontinuity(int mediaType, int streamFormat , bool codecChange, bool &unblockDiscProcess, bool &shouldHaltBuffering)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::CheckDiscontinuity");
	bool ret = false;
	GstMediaType type = (GstMediaType)mediaType;
	gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[type];

	GstStreamOutputFormat Format = (GstStreamOutputFormat)streamFormat;
	MW_LOG_MIL("Entering InterfacePlayerRDK: type(%d) format(%d) firstBufferProcessed(%d)", (int)type, stream->format, stream->firstBufferProcessed);

	/*Handle discontinuity only if at least one buffer is pushed*/
	if (stream->format != GST_FORMAT_INVALID && stream->firstBufferProcessed == false)
	{
		MW_LOG_WARN("Discontinuity received before first buffer - ignoring");
	}
	else
	{
		MW_LOG_DEBUG("stream->format %d, stream->firstBufferProcessed %d", stream->format , stream->firstBufferProcessed);
		if(m_gstConfigParam->enablePTSReStamp && (Format == GST_FORMAT_ISO_BMFF) && ( !codecChange ))
		{
			unblockDiscProcess = true;
			ret = true;
		}
		else
		{
			if (m_gstConfigParam->enablePTSReStamp && codecChange)
			{
				MW_LOG_WARN("PTS-RESTAMP ENABLED, but we have codec change, so Signal EOS (%s).",gstGetMediaTypeName(type));
			}
			// For a muxed audio/video discontinuity, only trigger EOS once BOTH tracks have
			// resumed data flow (firstBufferProcessed) after the reset. Signalling EOS for
			// only one side leaves its sibling's appsrc out of sync - causing audio loss /
			// video freeze. Codec-change always proceeds immediately since the decoder swap
			// can't wait on the sibling track's buffer flow.
			bool proceedWithEos = true;
			GstMediaType siblingType = (type == eGST_MEDIATYPE_AUDIO) ? eGST_MEDIATYPE_VIDEO :
						   (type == eGST_MEDIATYPE_VIDEO) ? eGST_MEDIATYPE_AUDIO : eGST_MEDIATYPE_DEFAULT;
			if (!codecChange && siblingType != eGST_MEDIATYPE_DEFAULT)
			{
				gst_media_stream *siblingStream = &interfacePlayerPriv->gstPrivateContext->stream[siblingType];
				if (siblingStream->format != GST_FORMAT_INVALID && !siblingStream->firstBufferProcessed)
				{
					proceedWithEos = false;
				}
			}

			if (proceedWithEos)
			{
				GstPlayer_SignalEOS(stream, PI_PLAYER_PROFILE_ACTIVE());
				// We are in buffering, but we received discontinuity, un-pause pipeline
				shouldHaltBuffering = true;
				ret = true;

				//If we have an audio discontinuity, signal subtec as well
				if (type == eGST_MEDIATYPE_AUDIO)
				{
					if (interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].source)
					{
						GstPlayer_SignalEOS(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE], PI_PLAYER_PROFILE_ACTIVE());
					}
					else
					{
						MW_LOG_INFO("Skipped EOS %s", gstGetMediaTypeName(type));
					}
				}
			}
			else
			{
				MW_LOG_INFO("Skipping appsrc EOS for %s discontinuity - sibling track not yet ready (firstBufferProcessed=0)", gstGetMediaTypeName(type));
			}
			
			//If we have an audio discontinuity, signal subtec as well
			if ((type == eGST_MEDIATYPE_AUDIO) && (interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].source))
			{
				GstPlayer_SignalEOS(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE], PI_PLAYER_PROFILE_ACTIVE());
			}
		}
	}
	return ret;
}

/**
 *  @brief TimerAdd - add a new glib timer in thread safe manner
 */
void InterfacePlayerRDK::TimerAdd(GSourceFunc funcPtr, int repeatTimeout, guint& taskId, gpointer user_data, const char* timerName)
{
	std::lock_guard<std::mutex> lock(interfacePlayerPriv->gstPrivateContext->TaskControlMutex);
	if (funcPtr && user_data)
	{
		if (0 == taskId)
		{
			/* Sets the function pointed by functPtr to be called at regular intervals of repeatTimeout, supplying user_data to the function */
			taskId = g_timeout_add(repeatTimeout, funcPtr, user_data);
			MW_LOG_INFO("InterfacePlayerRDK: Added timer '%.50s', %d", (nullptr!=timerName) ? timerName : "unknown" , taskId);
		}
		else
		{
			MW_LOG_INFO("InterfacePlayerRDK: Timer '%.50s' already added, taskId=%d", (nullptr!=timerName) ? timerName : "unknown", taskId);
		}
	}
	else
	{
		MW_LOG_ERR("Bad pointer. funcPtr = %p, user_data=%p",funcPtr,user_data);
	}
}

/*
 *  @brief TimerIsRunning - Check whether timer is currently running
 */
bool InterfacePlayerRDK::TimerIsRunning(guint& taskId)
{
	std::lock_guard<std::mutex> lock(interfacePlayerPriv->gstPrivateContext->TaskControlMutex);

	return (PLAYER_TASK_ID_INVALID != taskId);
}

/**
 * @brief IdleTaskClearFlags - clear async task id and pending flag in a thread safe manner
 *                             e.g. called when the task executes
 */
void InterfacePlayerRDK::IdleTaskClearFlags(GstTaskControlData& taskDetails)
{
	std::lock_guard<std::mutex> lock(interfacePlayerPriv->gstPrivateContext->TaskControlMutex);
	if ( 0 != taskDetails.taskID )
	{
		MW_LOG_INFO("InterfacePlayerRDK: Clear task control flags <%.50s> with ID %d", taskDetails.taskName.c_str(), taskDetails.taskID);
	}
	else
	{
		MW_LOG_TRACE("InterfacePlayerRDK: Task control flags were already cleared <%.50s> with ID %d", taskDetails.taskName.c_str(), taskDetails.taskID);
	}
	taskDetails.taskIsPending = false;
	taskDetails.taskID = 0;
}

/**
 *  @brief IdleTaskAdd - add an async/idle task in a thread safe manner, assuming it is not queued
 */
bool InterfacePlayerRDK::IdleTaskAdd(GstTaskControlData& taskDetails, BackgroundTask funcPtr)
{
	bool ret = false;
	std::lock_guard<std::mutex> lock(interfacePlayerPriv->gstPrivateContext->TaskControlMutex);

	if (0 == taskDetails.taskID)
	{
		taskDetails.taskIsPending = false;
		taskDetails.taskID = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, (GSourceFunc)funcPtr, (gpointer)this, NULL);
		// Wait for g_idle_add response , if failed to create task for wrong state , not to make pending flag as true
		if(0 != taskDetails.taskID)
		{
			taskDetails.taskIsPending = true;
			ret = true;
			MW_LOG_INFO("Task '%.50s' was added with ID = %d.", taskDetails.taskName.c_str(), taskDetails.taskID);
		}
		else
		{
			MW_LOG_INFO("Task '%.50s' was not added or already ran.", taskDetails.taskName.c_str());
		}
	}
	else
	{
		MW_LOG_WARN("Task '%.50s' was already pending.", taskDetails.taskName.c_str());
	}
	return ret;
}


void InterfacePlayerRDK::FirstFrameCallback(std::function<void(int, bool, bool, bool&, bool&)> callback)
{
	notifyFirstFrameCallback = std::move(callback);
}

void InterfacePlayerRDK::StopCallback(std::function<void(bool)> callback)
{
	stopCallback = std::move(callback);
}
void InterfacePlayerRDK::TearDownCallback(std::function<void(bool, int)> callback)
{
	tearDownCb = std::move(callback);
}

/**
 *  @brief Notify first Audio and Video frame through an idle function
 */
void InterfacePlayerRDK::NotifyFirstFrame(int mediaType, const char* trigger)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::NotifyFirstFrame");
	char firstFrameDetail[192];
	snprintf(firstFrameDetail, sizeof(firstFrameDetail),
		"media=%s trigger=%s rialto=%d pipeline_state=%s",
		gstGetMediaTypeName(static_cast<GstMediaType>(mediaType)),
		trigger ? trigger : "unspecified",
		interfacePlayerPriv->gstPrivateContext->usingRialtoSink,
		gst_element_state_get_name(interfacePlayerPriv->gstPrivateContext->pipelineState));
	PILogTuneProfileEvent("middleware_first_frame_notification", firstFrameDetail);
	bool notifyFirstBuffer = false;
	bool audioOnly = false;
	bool requireFirstVideoFrameDisplay = false;
	if (!interfacePlayerPriv->gstPrivateContext->firstFrameReceived && (interfacePlayerPriv->gstPrivateContext->firstVideoFrameReceived
												   || (1 == interfacePlayerPriv->gstPrivateContext->NumberOfTracks && (interfacePlayerPriv->gstPrivateContext->firstAudioFrameReceived || interfacePlayerPriv->gstPrivateContext->firstVideoFrameReceived))))
	{
		interfacePlayerPriv->gstPrivateContext->firstFrameReceived = true;
		notifyFirstBuffer = true;
		PlayerLogManager::setLogLevel(mLOGLEVEL_WARN);				//Align with player LogTuneComplete once the first frame starts, required for prod builds
	}
	interfacePlayerPriv->gstPrivateContext->RecordConfigureToFirstFrame();
	/* configure_to_first_frame is already recorded above, so this snapshot does not distort that metric;
	 * its own cost is logged as gst_pipeline_state_dump_cost. */
	GstProfileDumpPipelineState(interfacePlayerPriv->gstPrivateContext->pipeline);
	if(notifyFirstFrameCallback)
	{
		{
			PI_PROFILE_CALLOUT("first_frame_client_callback");
			notifyFirstFrameCallback(mediaType, notifyFirstBuffer, (!interfacePlayerPriv->gstPrivateContext->decoderHandleNotified && PipelineSetToReady), requireFirstVideoFrameDisplay, audioOnly);
		}
	}
	interfacePlayerPriv->gstPrivateContext->StopConfigureToFirstFrameProfile();

	if (eGST_MEDIATYPE_VIDEO == mediaType)
	{
		MW_LOG_MIL("OnFirstVideoFrame. got First Video Frame");

		if (!interfacePlayerPriv->gstPrivateContext->decoderHandleNotified)
		{
			interfacePlayerPriv->gstPrivateContext->decoderHandleNotified = true;
			interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskPending = false;
			interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskId = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, (GSourceFunc)IdleCallbackOnFirstFrame, (gpointer)this, NULL);
			if(interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskId != PLAYER_TASK_ID_INVALID)
			{
				interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskPending = true;
			}
		}

		IdleTaskAdd(interfacePlayerPriv->gstPrivateContext->firstProgressCallbackIdleTask, IdleCallback);

		if (requireFirstVideoFrameDisplay)
		{
			if ( !IdleTaskAdd(interfacePlayerPriv->gstPrivateContext->firstVideoFrameDisplayedCallbackTask, IdleCallbackFirstVideoFrameDisplayed))
			{
				MW_LOG_WARN("IdleCallbackFirstVideoFrameDisplayed was not added.");
			}
		}
		PipelineSetToReady = false;
	}
	else if (eGST_MEDIATYPE_AUDIO == mediaType)
	{
		MW_LOG_MIL("OnFirstAudioFrame. got First Audio Frame");
		if (audioOnly)
		{
			if (!interfacePlayerPriv->gstPrivateContext->decoderHandleNotified)
			{
				interfacePlayerPriv->gstPrivateContext->decoderHandleNotified = true;
				interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskPending = false;
				interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskId = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, (GSourceFunc)IdleCallbackOnFirstFrame, (gpointer)this, NULL);
				if(interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskId != PLAYER_TASK_ID_INVALID)
				{
					interfacePlayerPriv->gstPrivateContext->firstFrameCallbackIdleTaskPending = true;
				}
			}
			IdleTaskAdd(interfacePlayerPriv->gstPrivateContext->firstProgressCallbackIdleTask, IdleCallback);
		}
	}
}

void InterfacePlayerRDK::TriggerEvent(InterfaceCB event)
{
	PI_PROFILE_CALLOUT("TriggerEvent_callback");
	auto it = callbackMap.find(event);
	if (it != callbackMap.end())
	{
		it->second();
	}
	else
	{
		MW_LOG_ERR("Unknown event - No callback registered!");
	}
}
void InterfacePlayerRDK::TriggerEvent(InterfaceCB event, int data)
{
	PI_PROFILE_CALLOUT("TriggerEvent_callback");
	auto it = setupStreamCallbackMap.find(event);
	if (it != setupStreamCallbackMap.end())
	{
		it->second(data);
	}
	else
	{
		MW_LOG_ERR("Unknown event - No callback registered!");
	}
}
/* @brief Check if string start with a prefix
 *
 * @retval TRUE if substring is found in bigstring
 */
bool gst_StartsWith( const char *inputStr, const char *prefix )
{
	bool rc = true;
	while( *prefix )
	{
		if( *inputStr++ != *prefix++ )
		{
			rc = false;
			break;
		}
	}
	return rc;
}

/**
 * @brief Check if gstreamer element is audio decoder
 * @param[in] name Name of the element
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 * @retval TRUE if element name is that of audio or video decoder
 */
bool GstPlayer_isVideoOrAudioDecoder(const char *name, InterfacePlayerRDK *pInterfacePlayerRDK)
{
	// The idea is to identify video or audio decoder plugin created at runtime by playbin and register to its first-frame/pts-error callbacks
	// This support is available in plugins in RDK builds and hence checking only for such plugin instances here
	// For platforms that doesnt support callback, we use GST_STATE_PLAYING state change of playbin to notify first frame to app
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	return privatePlayer->socInterface->IsAudioOrVideoDecoder(name);
}

/**
 * @brief Check if gstreamer element is video decoder
 * @param[in] name Name of the element
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 * @retval TRUE if element name is that of the decoder
 */
bool GstPlayer_isVideoDecoder(const char* name, InterfacePlayerRDK * pInterfacePlayerRDK)
{
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	return privatePlayer->socInterface->IsVideoDecoder(name);
}

/**
 * @brief GstPlayer_HandleInstantRateChangeSeekProbe
 * @param[in] pad pad element
 * @param[in] info Pad information
 * @param[in] data pointer to data
 */
static GstPadProbeReturn GstPlayer_HandleInstantRateChangeSeekProbe(GstPad* pad, GstPadProbeInfo* info, gpointer data)
{
	GstEvent *event = GST_PAD_PROBE_INFO_EVENT(info);
	GstSegment *segment = reinterpret_cast<GstSegment*>(data);

	switch ( GST_EVENT_TYPE(event) )
	{
		case GST_EVENT_SEEK:
			break;
		case  GST_EVENT_SEGMENT:
			gst_event_copy_segment(event, segment); //intentional fall through as the variable segment is used to persist data
		default:
			MW_LOG_INFO("In default case of  GST_EVENT_TYPE in padprobeReturn");
			return GST_PAD_PROBE_OK;
	};

	gdouble rate = 1.0;
	GstSeekFlags flags = GST_SEEK_FLAG_NONE;
	gst_event_parse_seek (event, &rate, nullptr, &flags, nullptr, nullptr, nullptr, nullptr);
	MW_LOG_TRACE("rate %f segment->rate %f segment->format %d %d", rate, segment->rate, segment->format, GST_FORMAT_TIME);

	if (!!(flags & GST_SEEK_FLAG_INSTANT_RATE_CHANGE))
	{
		gdouble rateMultiplier = rate / segment->rate;
		GstEvent *rateChangeEvent =
		gst_event_new_instant_rate_change(rateMultiplier, static_cast<GstSegmentFlags>(flags));

		gst_event_set_seqnum (rateChangeEvent, gst_event_get_seqnum (event));
		GstPad *peerPad = gst_pad_get_peer(pad);

		if ( gst_pad_send_event (peerPad, rateChangeEvent) != TRUE )
			GST_PAD_PROBE_INFO_FLOW_RETURN(info) = GST_FLOW_NOT_SUPPORTED;

		gst_object_unref(peerPad);
		gst_event_unref(event);
		return GST_PAD_PROBE_HANDLED;
	}
	return GST_PAD_PROBE_OK;
}

/**
 * @brief Check if gstreamer element is video sink
 * @param[in] name Name of the element
 * @param[in] pInterfacePlayerRDK pointer to INterfacePlayerRDK instance
 * @retval TRUE if element name is that of video sink
 */
bool GstPlayer_isVideoSink(const char* name, InterfacePlayerRDK* pInterfacePlayerRDK)
{
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	return privatePlayer->socInterface->IsVideoSink(name);
}

/**
 * @brief Creates a GStreamer pipeline.

 * @param pipelineName Name of the pipeline.
 * @param PipelinePriority Priority of the pipeline.

 * @return True if the pipeline is created successfully, false otherwise.
 */
bool InterfacePlayerRDK::CreatePipeline(const char *pipelineName, int PipelinePriority)
{
	PI_PLAYER_PROFILE_SCOPE("pipeline_create");
	bool ret = false;
	/* Destroy any existing pipeline before creating a new one */
	if (interfacePlayerPriv->gstPrivateContext->pipeline || interfacePlayerPriv->gstPrivateContext->bus)
	{
		DestroyPipeline();
	}
	MW_LOG_MIL("Creating gstreamer pipeline %s priority %d", pipelineName, PipelinePriority);
	interfacePlayerPriv->gstPrivateContext->pipeline = PI_PROFILE_GST_CALL("gst_pipeline_new", gst_pipeline_new(pipelineName)); //get it from app

	if (interfacePlayerPriv->gstPrivateContext->pipeline)
	{
		interfacePlayerPriv->gstPrivateContext->bus = PI_PROFILE_GST_CALL("gst_pipeline_get_bus",
			gst_pipeline_get_bus(GST_PIPELINE(interfacePlayerPriv->gstPrivateContext->pipeline)));
		if(PipelinePriority >= 0)
		{
			interfacePlayerPriv->gstPrivateContext->task_pool =  (GstTaskPool*)g_object_new (GST_TYPE_PLAYER_TASKPOOL, NULL);
		}
		if(interfacePlayerPriv->gstPrivateContext->bus)
		{
			interfacePlayerPriv->gstPrivateContext->aSyncControl.enable();
			guint busWatchId = PI_PROFILE_GST_CALL("gst_bus_add_watch",
				gst_bus_add_watch(interfacePlayerPriv->gstPrivateContext->bus, (GstBusFunc) bus_message, this));
			(void)busWatchId;
			interfacePlayerPriv->gstPrivateContext->syncControl.enable();
			PI_PROFILE_GST_CALL("gst_bus_set_sync_handler",
				gst_bus_set_sync_handler(interfacePlayerPriv->gstPrivateContext->bus, (GstBusSyncHandler) bus_sync_handler, this, NULL));

			// Re-arm idle callback guard for this pipeline's lifecycle (disabled by CancelPendingCallbacks() on Stop/destruction)
			idleCallbackControl.enable();
			interfacePlayerPriv->gstPrivateContext->buffering_enabled = m_gstConfigParam->gstreamerBufferingBeforePlay;
			interfacePlayerPriv->gstPrivateContext->buffering_in_progress = false;
			interfacePlayerPriv->gstPrivateContext->buffering_timeout_cnt = DEFAULT_BUFFERING_MAX_CNT;
			interfacePlayerPriv->gstPrivateContext->buffering_target_state = GST_STATE_NULL;
			MW_LOG_MIL("%s buffering_enabled %u", GST_ELEMENT_NAME(interfacePlayerPriv->gstPrivateContext->pipeline), interfacePlayerPriv->gstPrivateContext->buffering_enabled);
			if (interfacePlayerPriv->gstPrivateContext->positionQuery == NULL)
			{

				interfacePlayerPriv->gstPrivateContext->positionQuery = PI_PROFILE_GST_CALL("gst_query_new_position",
					gst_query_new_position(GST_FORMAT_TIME));
				/* Construct a new position query that will used to query the 'current playback position' when needed.
				 The time base specified is in nanoseconds */
			}
			/* Use to enable the timing synchronization with gstreamer */
			interfacePlayerPriv->gstPrivateContext->enableSEITimeCode = m_gstConfigParam->seiTimeCode;
			ret = true;
		}
		else
		{
			MW_LOG_ERR("InterfacePlayerRDK - gst_pipeline_get_bus failed");
		}
	}
	else
	{
		MW_LOG_ERR("InterfacePlayerRDK - gst_pipeline_new failed");
	}
	return ret;
}

/**
 *  @brief Gets Video PTS
 */
long long InterfacePlayerRDK::GetVideoPTS(void)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::GetVideoPTS");
	gint64 currentPTS = 0;
	currentPTS = interfacePlayerPriv->socInterface->GetVideoPts(interfacePlayerPriv->gstPrivateContext->video_sink, interfacePlayerPriv->gstPrivateContext->video_dec, interfacePlayerPriv->gstPrivateContext->using_westerossink);
	return (long long)currentPTS;
}

/**
 * @brief Notifies EOS if video decoder pts is stalled
 * @param[in] user_data pointer to InterfacePlayerRDK instance
 * @retval G_SOURCE_REMOVE, if the source should be removed
 */
static gboolean VideoDecoderPtsCheckerForEOS(gpointer user_data)
{
	InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK *) user_data;
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	gint64 currentPTS = pInterfacePlayerRDK->GetVideoPTS();                       /* Gets the currentPTS from the 'video-pts' property of the element */

	if (currentPTS <= 0)
	{
		MW_LOG_WARN("VideoDecoderPtsCheckerForEOS: invalid decoder PTS %" G_GINT64_FORMAT ", skipping EOS inference", currentPTS);
		privatePlayer->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId = GST_TASK_ID_INVALID;
		return G_SOURCE_REMOVE;
	}

	if (currentPTS == privatePlayer->gstPrivateContext->lastKnownPTS)
	{
		MW_LOG_MIL("PTS not changed");
		pInterfacePlayerRDK->NotifyEOS();                                                             /* Notify EOS if the PTS has not changed */
	}
	else
	{
		MW_LOG_MIL("Video PTS still moving lastKnownPTS %" G_GUINT64_FORMAT " currentPTS %" G_GUINT64_FORMAT " ##", privatePlayer->gstPrivateContext->lastKnownPTS, currentPTS);
	}
	privatePlayer->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId = GST_TASK_ID_INVALID;
	return G_SOURCE_REMOVE;
}

/**
 * @brief Check if gstreamer element is audio sink or audio decoder
 * @param[in] name Name of the element
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 * @retval TRUE if element name is that of audio sink or audio decoder
 */
bool GstPlayer_isAudioSinkOrAudioDecoder(const char* name, InterfacePlayerRDK * pInterfacePlayerRDK)
{
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	return privatePlayer->socInterface->IsAudioSinkOrAudioDecoder(name);
}


/**
 * @brief Callback invoked when facing an underflow
 * @param[in] object pointer to element raising the callback
 * @param[in] arg0 number of arguments
 * @param[in] arg1 array of arguments
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 */
static void GstPlayer_OnGstBufferUnderflowCb(GstElement* object, guint arg0, gpointer arg1,
											 InterfacePlayerRDK * pInterfacePlayerRDK)
{
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	if (pInterfacePlayerRDK->m_gstConfigParam->disableUnderflow)
	{ // optionally ignore underflow
		MW_LOG_WARN("##  [WARN] Ignored underflow, disableUnderflow config enabled ##");
	}
	else
	{
		//TODO - Handle underflow
		GstMediaType type = eGST_MEDIATYPE_DEFAULT;  //CID:89173 - Resolve Uninit
		bool isVideo = false;

		if (privatePlayer->socInterface->IsVideoSinkHandleErrors())
		{
			isVideo = GstPlayer_isVideoSink(GST_ELEMENT_NAME(object), pInterfacePlayerRDK);
		}
		else
		{
			isVideo = GstPlayer_isVideoDecoder(GST_ELEMENT_NAME(object), pInterfacePlayerRDK);
		}

		if (isVideo)
		{
			type = eGST_MEDIATYPE_VIDEO;
		}
		else if (GstPlayer_isAudioSinkOrAudioDecoder(GST_ELEMENT_NAME(object), pInterfacePlayerRDK))
		{
			type = eGST_MEDIATYPE_AUDIO;
		}
		else
		{
			MW_LOG_WARN("## WARNING!! Underflow message from %s not handled, unmapped underflow!", GST_ELEMENT_NAME(object));
			return;
		}

		MW_LOG_WARN("## Got Underflow message from %s type %d ##", GST_ELEMENT_NAME(object), type);
		privatePlayer->gstPrivateContext->stream[type].bufferUnderrun = true;

		if ((privatePlayer->gstPrivateContext->stream[type].eosReached) && (privatePlayer->gstPrivateContext->rate == GST_NORMAL_PLAY_RATE))
		{
			if (!privatePlayer->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId)
			{
				privatePlayer->gstPrivateContext->lastKnownPTS = pInterfacePlayerRDK->GetVideoPTS();			/* Gets the currentPTS from the 'video-pts' property of the element */
				privatePlayer->gstPrivateContext->ptsUpdatedTimeMS = NOW_STEADY_TS_MS;
				privatePlayer->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId = g_timeout_add(GST_DELAY_BETWEEN_PTS_CHECK_FOR_EOS_ON_UNDERFLOW, VideoDecoderPtsCheckerForEOS, pInterfacePlayerRDK);
				/*g_timeout_add - Sets the function VideoDecoderPtsCheckerForEOS to be called at regular intervals*/
			}
			else
			{
				MW_LOG_WARN("ptsCheckForEosOnUnderflowIdleTask ID %d already running, ignore underflow", (int)privatePlayer->gstPrivateContext->ptsCheckForEosOnUnderflowIdleTaskId);
			}
		}
		else
		{
			MW_LOG_WARN("Mediatype %d underrun, when eosReached is %d", type, privatePlayer->gstPrivateContext->stream[type].eosReached);
		}
		if(pInterfacePlayerRDK->OnGstBufferUnderflowCb)
		{
			pInterfacePlayerRDK->OnGstBufferUnderflowCb(static_cast<int>(type));
		}
		else
		{
			MW_LOG_ERR("underflow callback not registered");
		}
#ifdef USE_EXTERNAL_STATS
		INC_RETUNE_COUNT(type); // Increment the retune count for low level AV metric
#endif
	}
}

/**
 * @brief Callback invoked a PTS error is encountered
 * @param[in] object pointer to element raising the callback
 * @param[in] arg0 number of arguments
 * @param[in] arg1 array of arguments
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 */
static void GstPlayer_OnGstPtsErrorCb(GstElement *object, guint arg0, gpointer arg1,
									  InterfacePlayerRDK *pInterfacePlayerRDK)
{
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	MW_LOG_ERR("Got PTS error message from %s", GST_ELEMENT_NAME(object));
	bool isVideo = false;
	bool isAudioSink = false;
	if (privatePlayer->socInterface->IsVideoSinkHandleErrors())
	{
		isVideo = GstPlayer_isVideoSink(GST_ELEMENT_NAME(object), pInterfacePlayerRDK);
	}
	else
	{
		isVideo = GstPlayer_isVideoDecoder(GST_ELEMENT_NAME(object), pInterfacePlayerRDK);
	}
	if (GstPlayer_isAudioSinkOrAudioDecoder(GST_ELEMENT_NAME(object), pInterfacePlayerRDK))
	{
		isAudioSink = true;
	}
	pInterfacePlayerRDK->OnGstPtsErrorCb(isVideo, isAudioSink);
}

/**
 * @brief Callback invoked a Decode error is encountered
 * @param[in] object pointer to element raising the callback
 * @param[in] arg0 number of arguments
 * @param[in] arg1 array of arguments
 * @param[in] pInterfacePlayerRDK pointer to GstPlayer instance
 */
static void GstPlayer_OnGstDecodeErrorCb(GstElement* object, guint arg0, gpointer arg1,
										 InterfacePlayerRDK * pInterfacePlayerRDK)
{
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER_CALLBACK_VOID();
	long long deltaMS = NOW_STEADY_TS_MS - privatePlayer->gstPrivateContext->decodeErrorMsgTimeMS;
	privatePlayer->gstPrivateContext->decodeErrorCBCount += 1;
	if (deltaMS >= GST_MIN_DECODE_ERROR_INTERVAL)
	{
		pInterfacePlayerRDK->OnGstDecodeErrorCb(privatePlayer->gstPrivateContext->decodeErrorCBCount);
		privatePlayer->gstPrivateContext->decodeErrorMsgTimeMS = NOW_STEADY_TS_MS;
		MW_LOG_ERR("Got Decode Error message from %s total_cb=%d timeMs=%d", GST_ELEMENT_NAME(object),  privatePlayer->gstPrivateContext->decodeErrorCBCount, GST_MIN_DECODE_ERROR_INTERVAL);
		privatePlayer->gstPrivateContext->decodeErrorCBCount = 0;
#ifdef USE_EXTERNAL_STATS
		INC_DECODE_ERROR(); // Increment the decoder error for low level AV metric
#endif

	}
}


/**
 * @brief Called from the mainloop when a message is available on the bus
 * @param[in] bus the GstBus that sent the message
 * @param[in] msg the GstMessage
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 * @retval FALSE if the event source should be removed.
 */
static gboolean bus_message(GstBus * bus, GstMessage * msg, InterfacePlayerRDK * pInterfacePlayerRDK)
{
	PI_PROFILE_SCOPE("gst_cb::bus_message");
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER( privatePlayer->gstPrivateContext->aSyncControl, FALSE);
	GError *error;
	gchar *dbg_info;
	bool isPlaybinStateChangeEvent;
	BusEventData busEvent;
	busEvent.firstBufferProcessed = false;
	busEvent.setPlaybackRate = false;
	busEvent.receivedFirstFrame = false;
	switch (GST_MESSAGE_TYPE(msg))
	{
		case GST_MESSAGE_ERROR:
			gst_message_parse_error(msg, &error, &dbg_info);
			MW_LOG_ERR("GST_MESSAGE_ERROR %s: %s\n", GST_OBJECT_NAME(msg->src), error->message);
			busEvent.msgType = MESSAGE_ERROR;
			busEvent.msg = error->message;
			if(dbg_info)
			{
				busEvent.dbg_info = dbg_info;
			}
			else
			{
				busEvent.dbg_info[0] = '\0';
			}
			pInterfacePlayerRDK->busMessageCallback(std::move(busEvent));
			MW_LOG_ERR("Debug Info: %s\n", (dbg_info) ? dbg_info : "none");
			g_clear_error(&error);
			g_free(dbg_info);
			break;

		case GST_MESSAGE_WARNING:
			gst_message_parse_warning(msg, &error, &dbg_info);
			MW_LOG_ERR("GST_MESSAGE_WARNING %s: %s\n", GST_OBJECT_NAME(msg->src), error->message);
			busEvent.msgType = MESSAGE_WARNING;
			busEvent.msg = error->message;
			if(dbg_info)
			{
				busEvent.dbg_info = dbg_info;
			}
			else
			{
				busEvent.dbg_info[0] = '\0';
			}
			pInterfacePlayerRDK->busMessageCallback(std::move(busEvent));
			MW_LOG_ERR("Debug Info: %s\n", (dbg_info) ? dbg_info : "none");
			g_clear_error(&error);
			g_free(dbg_info);
			break;

		case GST_MESSAGE_STATE_CHANGED:
		{
			GstState old_state, new_state, pending_state;
			gst_message_parse_state_changed(msg, &old_state, &new_state, &pending_state);
			isPlaybinStateChangeEvent = (GST_MESSAGE_SRC(msg) == GST_OBJECT(privatePlayer->gstPrivateContext->pipeline));
			const gchar *srcName = GST_OBJECT_NAME(msg->src);

			busEvent.msg = srcName ? srcName : "Unknown source";
			busEvent.dbg_info = "N/A";
			busEvent.msgType = MESSAGE_STATE_CHANGE;

			if(isPlaybinStateChangeEvent || pInterfacePlayerRDK->m_gstConfigParam->gstLogging)
			{
				MW_LOG_MIL("%s %s -> %s (pending %s)",
						   GST_OBJECT_NAME(msg->src),
						   gst_element_state_get_name(old_state),
						   gst_element_state_get_name(new_state),
						   gst_element_state_get_name(pending_state));

				if(isPlaybinStateChangeEvent && privatePlayer->gstPrivateContext->pauseOnStartPlayback && (new_state == GST_STATE_PAUSED))
				{
					GstElement *video_sink = privatePlayer->gstPrivateContext->video_sink;
					const char *frame_step_on_preroll_prop = "frame-step-on-preroll";
					privatePlayer->gstPrivateContext->pauseOnStartPlayback = false;

					if(video_sink && (g_object_class_find_property(G_OBJECT_GET_CLASS(video_sink), frame_step_on_preroll_prop) != NULL))
					{
						MW_LOG_INFO("Setting %s property and sending step", frame_step_on_preroll_prop);
						g_object_set(G_OBJECT(video_sink), frame_step_on_preroll_prop,1, NULL);

						if(!gst_element_send_event(video_sink, gst_event_new_step(GST_FORMAT_BUFFERS, 1, 1.0, FALSE, FALSE)))
						{
							MW_LOG_ERR("error sending step event");
						}
						g_object_set(G_OBJECT(video_sink), frame_step_on_preroll_prop,0, NULL);

						if(privatePlayer->gstPrivateContext->usingRialtoSink)
						{
							PILogTuneProfileEvent("rialto_sink_playing_first_frame_proxy", "not_a_frame_callback");
							privatePlayer->gstPrivateContext->firstVideoFrameReceived = true;
							pInterfacePlayerRDK->NotifyFirstFrame(eGST_MEDIATYPE_VIDEO, "pause_on_start_preroll_step");
						}
					}
					else
					{
						MW_LOG_WARN("%s property not present on video_sink", frame_step_on_preroll_prop);
						privatePlayer->gstPrivateContext->firstVideoFrameReceived = true;
						pInterfacePlayerRDK->NotifyFirstFrame(eGST_MEDIATYPE_VIDEO, "pause_on_start_no_step_property");
					}
				}
				if(isPlaybinStateChangeEvent && new_state == GST_STATE_PLAYING)
				{
					privatePlayer->gstPrivateContext->pauseOnStartPlayback = false;

					busEvent.setPlaybackRate = privatePlayer->socInterface->SetPlatformPlaybackRate();
					if(pInterfacePlayerRDK->m_gstConfigParam->audioOnlyMode && !privatePlayer->gstPrivateContext->firstAudioFrameReceived && privatePlayer->gstPrivateContext->NumberOfTracks==1)
					{
						gst_media_stream *stream = &privatePlayer->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO];
						bool ret = privatePlayer->socInterface->AudioOnlyMode(stream->sinkbin);
						if(ret)
						{
							MW_LOG_MIL("Audio only playback detected, hence notify first frame");
							privatePlayer->gstPrivateContext->firstAudioFrameReceived = ret;
							pInterfacePlayerRDK->NotifyFirstFrame(eGST_MEDIATYPE_AUDIO, "audio_only_sink_ready");
						}
					}
					if(pInterfacePlayerRDK->m_gstConfigParam->media == eGST_MEDIAFORMAT_PROGRESSIVE)
					{
						pInterfacePlayerRDK->IdleTaskAdd(privatePlayer->gstPrivateContext->firstProgressCallbackIdleTask, pInterfacePlayerRDK->IdleCallback);
						// application needs to NotifyFirstBufferProcessed
						busEvent.firstBufferProcessed = true;

					}
					if(privatePlayer->gstPrivateContext->usingRialtoSink)
					{
						PILogTuneProfileEvent("rialto_sink_playing_first_frame_proxy", "not_a_frame_callback");
						privatePlayer->gstPrivateContext->firstVideoFrameReceived = true;
						privatePlayer->gstPrivateContext->firstAudioFrameReceived = true;
						pInterfacePlayerRDK->NotifyFirstFrame(eGST_MEDIATYPE_VIDEO, "rialto_pipeline_playing_proxy");
					}
					else if(privatePlayer->gstPrivateContext->firstTuneWithWesterosSinkOff && privatePlayer->socInterface->NotifyVideoFirstFrame())
					{
						privatePlayer->gstPrivateContext->firstTuneWithWesterosSinkOff = false;
						privatePlayer->gstPrivateContext->firstVideoFrameReceived = true;
						privatePlayer->gstPrivateContext->firstAudioFrameReceived = true;
						pInterfacePlayerRDK->NotifyFirstFrame(eGST_MEDIATYPE_VIDEO, "westeros_first_play_proxy");
					}
					else if(privatePlayer->socInterface->IsSimulatorFirstFrame())
					{
						if(!privatePlayer->gstPrivateContext->firstFrameReceived)
						{
							privatePlayer->gstPrivateContext->firstFrameReceived = true;
							busEvent.receivedFirstFrame = true;
						}
						pInterfacePlayerRDK->TriggerEvent(InterfaceCB::firstVideoFrameReceived);
						//Note: Progress event should be sent after the decoderAvailable event only.
						//BRCM platform sends progress event after InterfacePlayerRDK_OnFirstVideoFrameCallback.
						pInterfacePlayerRDK->IdleTaskAdd(privatePlayer->gstPrivateContext->firstProgressCallbackIdleTask, pInterfacePlayerRDK->IdleCallback);
					}
					if (pInterfacePlayerRDK->m_gstConfigParam->gstLogging)
					{
						GST_DEBUG_BIN_TO_DOT_FILE((GstBin *)privatePlayer->gstPrivateContext->pipeline, GST_DEBUG_GRAPH_SHOW_ALL, "myplayer");
						// output graph to .dot format which can be visualized with Graphviz tool if:
						// gstreamer is configured with --gst-enable-gst-debug
						// and "gst" is enabled in player cfg
						// and environment variable GST_DEBUG_DUMP_DOT_DIR is set to a basepath(e.g. /opt).
					}
					// First Video Frame Displayed callback for westeros-sink is initialized
					// via OnFirstVideoFrameCallback()->NotifyFirstFrame() which is more accurate
					if((!privatePlayer->gstPrivateContext->using_westerossink) && pInterfacePlayerRDK->mFirstFrameRequired)
					{
						pInterfacePlayerRDK->IdleTaskAdd(privatePlayer->gstPrivateContext->firstVideoFrameDisplayedCallbackTask, pInterfacePlayerRDK->IdleCallbackFirstVideoFrameDisplayed);
					}

				}
			}
			//this code should be handled as part of IARM modification
			if ((NULL != msg->src) && GstPlayer_isVideoOrAudioDecoder(GST_OBJECT_NAME(msg->src), pInterfacePlayerRDK))
			{
				// This is the video decoder, send this to the output protection module
				// so it can get the source width/height
				if (GstPlayer_isVideoDecoder(GST_OBJECT_NAME(msg->src), pInterfacePlayerRDK))
				{
					if(PlayerExternalsInterface::IsPlayerExternalsInterfaceInstanceActive())
					{
						std::shared_ptr<PlayerExternalsInterface> pInstance = PlayerExternalsInterface::GetPlayerExternalsInterfaceInstance();
						pInstance->setGstElement((GstElement *)(msg->src));
					}
				}
			}
			else if(NULL != msg->src)
			{
				if((old_state == GST_STATE_NULL && new_state == GST_STATE_READY))
				{
					if(gst_StartsWith(GST_OBJECT_NAME(msg->src), "source"))
					{
						GstPad* sourceEleSrcPad = privatePlayer->socInterface->GetSourcePad(GST_ELEMENT(msg->src));
						if(sourceEleSrcPad)
						{
							gst_pad_add_probe (
											   sourceEleSrcPad,
											   GST_PAD_PROBE_TYPE_EVENT_BOTH,
											   GstPlayer_HandleInstantRateChangeSeekProbe,
											   gst_segment_new(),
											   reinterpret_cast<GDestroyNotify>(gst_segment_free));
							gst_object_unref(sourceEleSrcPad);
						}
					}


				}

			}
			if((NULL != msg->src) && ((privatePlayer->socInterface->IsVideoSinkHandleErrors() && GstPlayer_isVideoSink(GST_OBJECT_NAME(msg->src), pInterfacePlayerRDK)) || (!privatePlayer->socInterface->IsVideoSinkHandleErrors() && GstPlayer_isVideoOrAudioDecoder(GST_OBJECT_NAME(msg->src),pInterfacePlayerRDK))) && (!privatePlayer->gstPrivateContext->usingRialtoSink))
			{
				if (old_state == GST_STATE_NULL && new_state == GST_STATE_READY)
				{
					privatePlayer->SignalConnect(msg->src, "buffer-underflow-callback",
						G_CALLBACK(GstPlayer_OnGstBufferUnderflowCb), pInterfacePlayerRDK);
						privatePlayer->SignalConnect(msg->src, "pts-error-callback",
													   G_CALLBACK(GstPlayer_OnGstPtsErrorCb), pInterfacePlayerRDK);
					if (!privatePlayer->socInterface->IsVideoSinkHandleErrors() && GstPlayer_isVideoDecoder(GST_OBJECT_NAME(msg->src), pInterfacePlayerRDK))
					{
						privatePlayer->SignalConnect(msg->src, "decode-error-callback",
														   G_CALLBACK(GstPlayer_OnGstDecodeErrorCb), pInterfacePlayerRDK);
					}
				}
			}
			if((NULL != msg->src) &&
			   ((gst_StartsWith(GST_OBJECT_NAME(msg->src), "rialtomsevideosink") == true) ||
				(gst_StartsWith(GST_OBJECT_NAME(msg->src), "rialtomseaudiosink") == true)))
			{
				if(old_state == GST_STATE_NULL && new_state == GST_STATE_READY)
				{
					privatePlayer->SignalConnect(msg->src, "buffer-underflow-callback",
													   G_CALLBACK(GstPlayer_OnGstBufferUnderflowCb), pInterfacePlayerRDK);
				}
			}
			{
				PI_PROFILE_CALLOUT("client_callback::BusMessage");
				pInterfacePlayerRDK->busMessageCallback(std::move(busEvent));
			}
		}

			break;

		case GST_MESSAGE_EOS:
			busEvent.msgType = MESSAGE_EOS;
			//strncpy(busEvent.dbg_info, "N/A", GST_ERROR_DESCRIPTION_LENGTH - 1);
			//busEvent.dbg_info[GST_ERROR_DESCRIPTION_LENGTH - 1] = '\0';
			//strncpy(busEvent.msg, "N/A", GST_ERROR_DESCRIPTION_LENGTH - 1);
			//busEvent.msg[GST_ERROR_DESCRIPTION_LENGTH - 1] = '\0';
			busEvent.msg = "N/A";
			busEvent.dbg_info = "N/A";
			{
				PI_PROFILE_CALLOUT("client_callback::BusMessage");
				pInterfacePlayerRDK->busMessageCallback(std::move(busEvent));
			}
			MW_LOG_MIL("GST_MESSAGE_EOS");
			pInterfacePlayerRDK->NotifyEOS();
			break;

		case GST_MESSAGE_QOS:
		{
			gboolean live;
			guint64 running_time;
			guint64 stream_time;
			guint64 timestamp;
			guint64 duration;
			gst_message_parse_qos(msg, &live, &running_time, &stream_time, &timestamp, &duration);
			break;

		}
		case GST_MESSAGE_CLOCK_LOST:
			/* In this case, the current clock as selected by the pipeline has become unusable. The pipeline will select a new clock on the next PLAYING state change.
			 As per the gstreamer.desktop org, the application should set the pipeline to PAUSED and back to PLAYING when GST_MESSAGE_CLOCK_LOST is received.
			 During DASH playback (e.g. when the pipeline is torn down on transition to trickplay), this is done elsewhere. */
			MW_LOG_WARN("GST_MESSAGE_CLOCK_LOST");
			if(eGST_MEDIAFORMAT_DASH != static_cast<GstMediaFormat>(pInterfacePlayerRDK->m_gstConfigParam->media))
			{
				SetStateWithWarnings(privatePlayer->gstPrivateContext->pipeline, GST_STATE_PAUSED, privatePlayer->gstPrivateContext->IsConfigureToFirstFrameProfileActive());
				SetStateWithWarnings(privatePlayer->gstPrivateContext->pipeline, GST_STATE_PLAYING, privatePlayer->gstPrivateContext->IsConfigureToFirstFrameProfileActive());
			}
			break;

		case GST_MESSAGE_TAG:
			break;

		case GST_MESSAGE_RESET_TIME:
			GstClockTime running_time;
			gst_message_parse_reset_time (msg, &running_time);
			MW_LOG_TRACE("GST_MESSAGE_RESET_TIME %llu\n", (unsigned long long)running_time);
			break;

		case GST_MESSAGE_STREAM_STATUS:
		case GST_MESSAGE_ELEMENT:	// can be used to collect pts, dts, pid
		case GST_MESSAGE_DURATION:
		case GST_MESSAGE_LATENCY:
			break;
		case GST_MESSAGE_NEW_CLOCK:
			MW_LOG_DEBUG("GST_MESSAGE_NEW_CLOCK element:%s", GST_OBJECT_NAME(msg->src));
			break;

		case GST_MESSAGE_APPLICATION:
		{
			const GstStructure *msgS;
			msgS = gst_message_get_structure (msg);
			gchar *structureStr = gst_structure_to_string(msgS);
			if(structureStr)
			{
				busEvent.msg = structureStr;
				g_free(structureStr);
			}
			else
			{
				busEvent.msg[0] = '\0';
			}
			busEvent.msgType = MESSAGE_APPLICATION;
			//strncpy(busEvent.dbg_info, "N/A", sizeof(busEvent.dbg_info) - 1);
			//busEvent.dbg_info[sizeof(busEvent.dbg_info) - 1] = '\0';
			busEvent.dbg_info = "N/A";
			{
				PI_PROFILE_CALLOUT("client_callback::BusMessage");
				pInterfacePlayerRDK->busMessageCallback(std::move(busEvent));
			}
		}
			break;
		default:
			MW_LOG_WARN("msg type %s not supported", gst_message_type_get_name(msg->type));
			break;
	}
	return TRUE;
}

/**
 *@brief Set playback rate to audio/video sinks
 */

bool InterfacePlayerRDK::SetPlayBackRate(double rate)
{
	PI_PLAYER_PROFILE_SCOPE("player_set_playback_rate");
	bool ret = false;
	std::vector<GstElement*> sources;
	MW_LOG_TRACE("InterfacePlayerRDK: gst_event_new_instant_rate_change: %f ...V6", rate);
	for (int iTrack = 0; iTrack < GST_TRACK_COUNT; iTrack++)
	{
		if (iTrack != static_cast<int>(eGST_MEDIATYPE_SUBTITLE) && interfacePlayerPriv->gstPrivateContext->stream[iTrack].source != nullptr)
		{
			sources.push_back(interfacePlayerPriv->gstPrivateContext->stream[iTrack].source);
		}
	}
	ret = interfacePlayerPriv->socInterface->SetPlaybackRate(sources, interfacePlayerPriv->gstPrivateContext->pipeline, rate, interfacePlayerPriv->gstPrivateContext->video_dec,interfacePlayerPriv->gstPrivateContext->audio_dec);
	return ret;
}

/**
 *  @brief Set audio volume
 */
void InterfacePlayerRDK::SetAudioVolume(int volume)
{
	interfacePlayerPriv->gstPrivateContext->audioVolume = static_cast<double>(volume) / 100.0;
}

/**
 *  @brief Set audio volume or mute
 */
void InterfacePlayerRDK::SetVolumeOrMuteUnMute(void)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::SetVolumeOrMuteUnMute");
	std::unique_lock<std::mutex> lock(interfacePlayerPriv->gstPrivateContext->volumeMuteMutex, std::defer_lock);
	{
		PI_PROFILE_SCOPE("SetVolumeOrMuteUnMute::lock_wait");
		lock.lock();
	}
	GstElement *gSource = nullptr;
	const char *mutePropertyName = nullptr;
	const char *volumePropertyName = nullptr;
	bool isSinkBinVolume = false;
	if (interfacePlayerPriv->gstPrivateContext->usingRialtoSink)
	{
		gSource = interfacePlayerPriv->gstPrivateContext->audio_sink;
		mutePropertyName = "mute";
		volumePropertyName = "volume";
	}

	else
	{
		{
			PI_PROFILE_SCOPE("SetVolumeOrMuteUnMute::resolve_audio_properties");
			interfacePlayerPriv->socInterface->SetAudioProperty(volumePropertyName, mutePropertyName, isSinkBinVolume);
		}
		if(isSinkBinVolume)
		{
			//some platforms sets volume/mute property on sinkbin rather then audio sink
			gSource = interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].sinkbin;
		}
		if (nullptr == gSource)
		{
			gSource = interfacePlayerPriv->gstPrivateContext->audio_sink;
		}
	}
	MW_LOG_MIL("volume == %lf muted == %s", interfacePlayerPriv->gstPrivateContext->audioVolume,interfacePlayerPriv->gstPrivateContext->audioMuted ? "true" : "false");
	if (nullptr != gSource)
	{
		if (nullptr != mutePropertyName)
		{
			/* Muting the audio decoder in general to avoid audio passthrough in expert mode for locked channel */
			if (0 == interfacePlayerPriv->gstPrivateContext->audioVolume)
			{
				MW_LOG_MIL("Audio Muted");
				{
					PI_PROFILE_SCOPE("SetVolumeOrMuteUnMute::set_mute_property");
					g_object_set(gSource, mutePropertyName, true, NULL);
				}
				interfacePlayerPriv->gstPrivateContext->audioMuted = true;
			}
			else if (interfacePlayerPriv->gstPrivateContext->audioMuted)
			{
				MW_LOG_MIL("Audio Unmuted after a Mute");
				{
					PI_PROFILE_SCOPE("SetVolumeOrMuteUnMute::set_mute_property");
					g_object_set(gSource, mutePropertyName, false, NULL);
				}
				interfacePlayerPriv->gstPrivateContext->audioMuted = false;
			}
			else
			{
				// Deliberately left empty
			}
		}
		if ((nullptr != volumePropertyName) && (false == interfacePlayerPriv->gstPrivateContext->audioMuted))
		{
			MW_LOG_MIL("Setting Volume %f using \"%s\" property",interfacePlayerPriv->gstPrivateContext->audioVolume, volumePropertyName);
			{
				PI_PROFILE_SCOPE("SetVolumeOrMuteUnMute::set_volume_property");
				g_object_set(gSource, volumePropertyName, interfacePlayerPriv->gstPrivateContext->audioVolume, NULL);
			}
		}
	}
	else
	{
		MW_LOG_WARN("No element to set volume/mute");
	}
}

void type_check_instance(const char * str, GstElement * elem)
{
	MW_LOG_MIL("%s %p type_check %d", str, elem, G_TYPE_CHECK_INSTANCE (elem));
}

static gboolean buffering_timeout (gpointer data)
{
	InterfacePlayerRDK * pInterfacePlayerRDK = (InterfacePlayerRDK *) data;
	InterfacePlayerPriv* privatePlayer = nullptr;
	if(pInterfacePlayerRDK)
	{
	     privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	}
	if (!privatePlayer || !privatePlayer->gstPrivateContext)
	{
		return G_SOURCE_REMOVE;
	}
	HANDLER_CONTROL_HELPER(privatePlayer->gstPrivateContext->bufferingTimeoutControl, G_SOURCE_REMOVE);
	bool isBufferingTimeoutConditionMet = false;
	bool isRateCorrectionDefaultOnPlaying = false;
	bool isPlayerReady = false;

	if(pInterfacePlayerRDK && privatePlayer->gstPrivateContext)
	{
		if (privatePlayer->gstPrivateContext->buffering_in_progress)
		{
			int frames = -1;
			if (privatePlayer->gstPrivateContext->video_dec)
			{
				g_object_get(privatePlayer->gstPrivateContext->video_dec,"queued_frames",(uint*)&frames,NULL);
				MW_LOG_DEBUG("queued_frames: %d", frames);
			}
			GstMediaFormat mediaFormatRet;
			mediaFormatRet = (GstMediaFormat)pInterfacePlayerRDK->m_gstConfigParam->media;
			/* Disable re-tune on buffering timeout for DASH as unlike HLS,
			 * DRM key acquisition can end after injection, and buffering is not expected
			 * to be completed by the 1 second timeout
			 */
			if (G_UNLIKELY(((mediaFormatRet != eGST_MEDIAFORMAT_DASH) && (mediaFormatRet != eGST_MEDIAFORMAT_PROGRESSIVE) && (mediaFormatRet != eGST_MEDIAFORMAT_HLS_MP4))
						   && (privatePlayer->gstPrivateContext->buffering_timeout_cnt == 0) && (privatePlayer->gstPrivateContext->numberOfVideoBuffersSent > 0)))
			{
				char releaseDetail[160];
				snprintf(releaseDetail, sizeof(releaseDetail),
					"reason=max_wait_timeout action=retune timeout_ms=%d media=%d queued_frames=%d required_frames=%d video_buffers=%d",
					DEFAULT_BUFFERING_MAX_MS,
					mediaFormatRet, frames, pInterfacePlayerRDK->m_gstConfigParam->framesToQueue,
					privatePlayer->gstPrivateContext->numberOfVideoBuffersSent);
				PILogTuneProfileEvent("gst_preplay_buffering_release", releaseDetail);
				MW_LOG_WARN("numberOfVideoBuffersSent %d frames %i", privatePlayer->gstPrivateContext->numberOfVideoBuffersSent, frames);
				isBufferingTimeoutConditionMet = true;
				privatePlayer->gstPrivateContext->buffering_in_progress = false;
				// application can schedule a retune based on isBufferingTimeoutConditionMet
			}
			else if (frames == -1 || frames >= pInterfacePlayerRDK->m_gstConfigParam->framesToQueue || privatePlayer->gstPrivateContext->buffering_timeout_cnt-- == 0)
			{
				const char* releaseReason = frames == -1 ? "queued_frames_unavailable" :
					frames >= pInterfacePlayerRDK->m_gstConfigParam->framesToQueue ? "frame_threshold" : "max_wait_timeout";
				char releaseDetail[192];
				snprintf(releaseDetail, sizeof(releaseDetail),
					"reason=%s action=set_target_state queued_frames=%d required_frames=%d video_buffers=%d",
					releaseReason, frames, pInterfacePlayerRDK->m_gstConfigParam->framesToQueue,
					privatePlayer->gstPrivateContext->numberOfVideoBuffersSent);
				PILogTuneProfileEvent("gst_preplay_buffering_release", releaseDetail);
				uint32_t original_buffering_timeout_cnt = privatePlayer->gstPrivateContext->buffering_timeout_cnt;
				{
					std::lock_guard<std::mutex> bufferingLock(privatePlayer->gstPrivateContext->bufferingTimeoutMutex);
					if (!privatePlayer->gstPrivateContext->bufferingTimeoutControl.isEnabled() ||
						!privatePlayer->gstPrivateContext->buffering_in_progress)
					{
						return G_SOURCE_REMOVE;
					}
					MW_LOG_MIL("Set pipeline state to %s - buffering_timeout_cnt %u  frames %i",
						gst_element_state_get_name(privatePlayer->gstPrivateContext->buffering_target_state), original_buffering_timeout_cnt, frames);
					SetStateWithWarnings(privatePlayer->gstPrivateContext->pipeline, privatePlayer->gstPrivateContext->buffering_target_state, privatePlayer->gstPrivateContext->IsConfigureToFirstFrameProfileActive());
				}
				isRateCorrectionDefaultOnPlaying =  privatePlayer->socInterface->SetRateCorrection();
				
				privatePlayer->gstPrivateContext->buffering_in_progress = false;
				isPlayerReady = true;
			}
		}
		if (!privatePlayer->gstPrivateContext->buffering_in_progress)
		{
			//reset timer id after buffering operation is completed
			privatePlayer->gstPrivateContext->bufferingTimeoutTimerId = GST_TASK_ID_INVALID;
		}

		if(pInterfacePlayerRDK->OnBuffering_timeoutCb)
		{
			pInterfacePlayerRDK->OnBuffering_timeoutCb(isBufferingTimeoutConditionMet, isRateCorrectionDefaultOnPlaying, isPlayerReady);
		}
		return privatePlayer->gstPrivateContext->buffering_in_progress;
	}
	else
	{
		return false;
	}
}

/**
 *  @brief Set video zoom
 */
void InterfacePlayerRDK::SetVideoZoom(int zoom_mode)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::SetVideoZoom");
	MW_LOG_MIL(" SetVideoZoom :: ZoomMode %d, video_sink =%p",zoom_mode, interfacePlayerPriv->gstPrivateContext->video_sink);

	interfacePlayerPriv->gstPrivateContext->zoom = static_cast<GstVideoZoomMode>(zoom_mode);
	if ((interfacePlayerPriv->gstPrivateContext->video_sink) && (!interfacePlayerPriv->gstPrivateContext->usingRialtoSink))
	{
		g_object_set(interfacePlayerPriv->gstPrivateContext->video_sink, "zoom-mode", zoom_mode, NULL);
	}
	else
	{
		MW_LOG_WARN("InterfacePlayerRDK not setting video zoom");
	}
}

/**
 * @brief Set video mute
 */
void InterfacePlayerRDK::SetVideoMute(bool muted)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::SetVideoMute");
	MW_LOG_INFO("muted=%d video_sink =%p", muted, interfacePlayerPriv->gstPrivateContext->video_sink);
	interfacePlayerPriv->gstPrivateContext->videoMuted = muted;
	if (interfacePlayerPriv->gstPrivateContext->video_sink)
	{
		g_object_set(interfacePlayerPriv->gstPrivateContext->video_sink, "show-video-window", !interfacePlayerPriv->gstPrivateContext->videoMuted, NULL);	/* videoMuted to true implies setting the 'show-video-window' to false */
	}
	else
	{
		MW_LOG_INFO("InterfacePlayerRDK not setting video mute");
	}
}

/**
 * @brief Set the text style of the subtitle to the options passed
 */
bool InterfacePlayerRDK::SetTextStyle(const std::string &options)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::SetTextStyle");
	bool ret = false;
	if (interfacePlayerPriv->gstPrivateContext->subtitle_sink)
	{
		TextStyleAttributes textStyleAttributes;
		uint32_t attributesMask = 0;
		attributesType attributesValues = {0};
		if (textStyleAttributes.getAttributes(options, attributesValues, attributesMask) == 0)
		{
			if (attributesMask)
			{
				GstStructure *attributes = gst_structure_new ("Attributes",
															  "font_color", G_TYPE_UINT, attributesValues[TextStyleAttributes::FONT_COLOR_ARR_POSITION],
															  "background_color", G_TYPE_UINT, attributesValues[TextStyleAttributes::BACKGROUND_COLOR_ARR_POSITION],
															  "font_opacity", G_TYPE_UINT, attributesValues[TextStyleAttributes::FONT_OPACITY_ARR_POSITION],
															  "background_opacity", G_TYPE_UINT, attributesValues[TextStyleAttributes::BACKGROUND_OPACITY_ARR_POSITION],
															  "font_style", G_TYPE_UINT, attributesValues[TextStyleAttributes::FONT_STYLE_ARR_POSITION],
															  "font_size", G_TYPE_UINT, attributesValues[TextStyleAttributes::FONT_SIZE_ARR_POSITION],
															  "window_color", G_TYPE_UINT, attributesValues[TextStyleAttributes::WIN_COLOR_ARR_POSITION],
															  "window_opacity", G_TYPE_UINT, attributesValues[TextStyleAttributes::WIN_OPACITY_ARR_POSITION],
															  "edge_type", G_TYPE_UINT, attributesValues[TextStyleAttributes::EDGE_TYPE_ARR_POSITION],
															  "edge_color", G_TYPE_UINT, attributesValues[TextStyleAttributes::EDGE_COLOR_ARR_POSITION],
															  "attribute_mask", G_TYPE_UINT, attributesMask,
															  NULL);
				g_object_set(interfacePlayerPriv->gstPrivateContext->subtitle_sink, "attribute-values", attributes, NULL);
				gst_structure_free (attributes);
			}
		}
		ret = true;
	}
	else
	{
		MW_LOG_INFO("InterfacePlayerRDK: subtitle sink not set");
	}
	return ret;
}

/**
 * @brief Callback invoked after receiving the SEI Time Code information
 * @param[in] object pointer to element raising the callback
 * @param[in] hours Hour value of the SEI Timecode
 * @param[in] minutes Minute value of the SEI Timecode
 * @param[in] seconds Second value of the SEI Timecode
 * @param[in] user_data pointer to InterfacePlayerRDK instance
 */
static void GstPlayer_redButtonCallback(GstElement* object, guint hours, guint minutes, guint seconds, gpointer user_data)
{
	InterfacePlayerRDK *pInterfacePlayerRDK = (InterfacePlayerRDK *)user_data;
	InterfacePlayerPriv* privatePlayer = nullptr;
	if (pInterfacePlayerRDK)
	{
	        privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
		HANDLER_CONTROL_HELPER_CALLBACK_VOID();
		char buffer[16];
		snprintf(buffer,16,"%d:%d:%d",hours,minutes,seconds);
		if(pInterfacePlayerRDK->OnHandleRedButtonCallback)
		{
			pInterfacePlayerRDK->OnHandleRedButtonCallback(buffer);
		}
	}
}

/**
 * @brief Invoked synchronously when a message is available on the bus
 * @param[in] bus the GstBus that sent the message
 * @param[in] msg the GstMessage
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 * @retval GST_BUS_PASS to pass the message to the async queue
 */
static GstBusSyncReply bus_sync_handler(GstBus * bus, GstMessage * msg, InterfacePlayerRDK * pInterfacePlayerRDK)
{
	PI_PROFILE_SCOPE("gst_cb::bus_sync_handler");
	InterfacePlayerPriv* privatePlayer = pInterfacePlayerRDK->GetPrivatePlayer();
	HANDLER_CONTROL_HELPER( privatePlayer->gstPrivateContext->syncControl, GST_BUS_PASS);
	GstProfileLogBusMessage(msg);
	switch(GST_MESSAGE_TYPE(msg))
	{
		case GST_MESSAGE_STATE_CHANGED:
		{
			GstState old_state, new_state, pending_state;
			gst_message_parse_state_changed(msg, &old_state, &new_state, &pending_state);

			if (GST_MESSAGE_SRC(msg) == GST_OBJECT(privatePlayer->gstPrivateContext->pipeline))
			{
				privatePlayer->gstPrivateContext->pipelineState = new_state;
			}
			const gchar* sourceName = GST_OBJECT_NAME(msg->src);
			const bool isPipeline = GST_MESSAGE_SRC(msg) == GST_OBJECT(privatePlayer->gstPrivateContext->pipeline);
			const bool isRialtoSink = sourceName &&
				(gst_StartsWith(sourceName, "rialtomsevideosink") || gst_StartsWith(sourceName, "rialtomseaudiosink"));
			if (isPipeline || isRialtoSink)
			{
				char stateDetail[256];
				snprintf(stateDetail, sizeof(stateDetail), "src=%s old=%s new=%s pending=%s",
					sourceName ? sourceName : "unknown",
					gst_element_state_get_name(old_state),
					gst_element_state_get_name(new_state),
					gst_element_state_get_name(pending_state));
				const char* event = isPipeline && old_state == GST_STATE_READY && new_state == GST_STATE_PAUSED
					? "gst_pipeline_preroll_state"
					: isPipeline ? "gst_pipeline_state_changed" : "gst_rialto_sink_state_changed";
				PILogTuneProfileEvent(event, stateDetail);
			}
			else if (PIIsTuneProfileActive())
			{
				/* every other element (playbins, demux, decryptor, queues, ...): shows which one is slow to preroll */
				char stateDetail[256];
				snprintf(stateDetail, sizeof(stateDetail), "src=%s old=%s new=%s pending=%s",
					sourceName ? sourceName : "unknown",
					gst_element_state_get_name(old_state),
					gst_element_state_get_name(new_state),
					gst_element_state_get_name(pending_state));
				PILogTuneProfileEvent("gst_element_state_changed", stateDetail);
			}
			/* Moved the below code block from bus_message() async handler to bus_sync_handler()
			 * to avoid a timing case crash when accessing wrong video_sink element after it got deleted during pipeline reconfigure on codec change in mid of playback.
			 */
			if (new_state == GST_STATE_PAUSED && old_state == GST_STATE_READY)
			{
				if (GstPlayer_isVideoSink(GST_OBJECT_NAME(msg->src), pInterfacePlayerRDK))
				{ // video scaling patch
					/*
					 brcmvideosink doesn't sets the rectangle property correct by default
					 gst-inspect-1.0 brcmvideosink
					 g_object_get(pInterfacePlayerRDK->privateContext->pipeline, "video-sink", &videoSink, NULL); - reports NULL
					 note: alternate "window-set" works as well
					 */
					gst_object_replace((GstObject **)&privatePlayer->gstPrivateContext->video_sink, msg->src);

					if (privatePlayer->gstPrivateContext->usingRialtoSink)
					{
						if (pInterfacePlayerRDK->m_gstConfigParam->enableRectPropertyCfg)
						{
							MW_LOG_MIL("InterfacePlayerRDK - using %s, setting cached rectangle(%s)",
								GST_OBJECT_NAME(msg->src), privatePlayer->gstPrivateContext->videoRectangle);
							PI_PROFILE_GST_CALL("g_object_set_rectangle", g_object_set(msg->src, "rectangle", privatePlayer->gstPrivateContext->videoRectangle, NULL));
						}
						MW_LOG_MIL("InterfacePlayerRDK - using %s, setting cached video mute(%d)",
							GST_OBJECT_NAME(msg->src), privatePlayer->gstPrivateContext->videoMuted);
						PI_PROFILE_GST_CALL("g_object_set_show_video_window", g_object_set(msg->src, "show-video-window", !privatePlayer->gstPrivateContext->videoMuted, NULL));
					}
					else if ((privatePlayer->gstPrivateContext->using_westerossink) && !(pInterfacePlayerRDK->m_gstConfigParam->enableRectPropertyCfg))
					{
						MW_LOG_MIL("InterfacePlayerRDK - using westerossink, setting cached video mute(%d) and zoom(%d)",
							privatePlayer->gstPrivateContext->videoMuted, privatePlayer->gstPrivateContext->zoom);
						g_object_set(msg->src, "zoom-mode", privatePlayer->gstPrivateContext->zoom, NULL );
						g_object_set(msg->src, "show-video-window", !privatePlayer->gstPrivateContext->videoMuted, NULL);
					}
					else
					{
						MW_LOG_MIL("InterfacePlayerRDK setting cached rectangle(%s), video mute(%d) and zoom(%d)",
							privatePlayer->gstPrivateContext->videoRectangle,
							privatePlayer->gstPrivateContext->videoMuted,
							privatePlayer->gstPrivateContext->zoom);
						g_object_set(msg->src, "rectangle", privatePlayer->gstPrivateContext->videoRectangle, NULL);
						g_object_set(msg->src, "zoom-mode", privatePlayer->gstPrivateContext->zoom, NULL );
						g_object_set(msg->src, "show-video-window", !privatePlayer->gstPrivateContext->videoMuted, NULL);
					}
				}
				else
				{
					if((gst_StartsWith(GST_OBJECT_NAME(msg->src), "rialtomseaudiosink")))
					{
						gst_object_replace((GstObject **)&privatePlayer->gstPrivateContext->audio_sink, msg->src);
						pInterfacePlayerRDK->SetVolumeOrMuteUnMute();
					}
					else
					{
						bool status = privatePlayer->socInterface->ConfigureAudioSink(&privatePlayer->gstPrivateContext->audio_sink, msg->src, pInterfacePlayerRDK->m_gstConfigParam->audioDecoderStreamSync);
						if(status)
						{
							pInterfacePlayerRDK->SetVolumeOrMuteUnMute();
						}
					}
				}

			}
			if (old_state == GST_STATE_NULL && new_state == GST_STATE_READY)
			{
				if (isRialtoSink && PIIsTuneProfileActive())
				{
					/* sees exactly when buffers and events reach each Rialto sink, independent of the sink's own state messages */
					char probeLabel[96];
					snprintf(probeLabel, sizeof(probeLabel), "%s.sink", sourceName);
					GstProfileAttachFlowProbe(GST_ELEMENT(msg->src), "sink", probeLabel);
				}
				if ((NULL != msg->src) && GstPlayer_isVideoOrAudioDecoder(GST_OBJECT_NAME(msg->src), pInterfacePlayerRDK))
				{
					if (GstPlayer_isVideoDecoder(GST_OBJECT_NAME(msg->src), pInterfacePlayerRDK))
					{ // video
						gst_object_replace((GstObject **)&privatePlayer->gstPrivateContext->video_dec, msg->src);
						type_check_instance("bus_sync_handle: video_dec ", privatePlayer->gstPrivateContext->video_dec);
						privatePlayer->SignalConnect(privatePlayer->gstPrivateContext->video_dec, "first-video-frame-callback",
									G_CALLBACK(GstPlayer_OnFirstVideoFrameCallback), pInterfacePlayerRDK);
						privatePlayer->socInterface->SetDecodeError(msg->src);
					}
					else
					{ // audio
						gst_object_replace((GstObject **)&privatePlayer->gstPrivateContext->audio_dec, msg->src);
						type_check_instance("bus_sync_handle: audio_dec ", privatePlayer->gstPrivateContext->audio_dec);

						if(privatePlayer->socInterface->HasFirstAudioFrameCallback())
						{
							privatePlayer->SignalConnect(msg->src, "first-audio-frame-callback",
															   G_CALLBACK(GstPlayer_OnAudioFirstFrameAudDecoder), pInterfacePlayerRDK);
						}
						int trackId = privatePlayer->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].trackId;
						if (trackId >= 0) /** AC4 track selected **/
						{
							privatePlayer->socInterface->SetAC4Tracks(GST_ELEMENT(msg->src), trackId);
						}

					}
				}
				if ((NULL != msg->src) && GstPlayer_isVideoSink(GST_OBJECT_NAME(msg->src), pInterfacePlayerRDK) && (!privatePlayer->gstPrivateContext->usingRialtoSink))
				{
					if(privatePlayer->gstPrivateContext->enableSEITimeCode)
					{
						g_object_set(msg->src, "enable-timecode", 1, NULL);
						privatePlayer->SignalConnect(msg->src, "timecode-callback",
														   G_CALLBACK(GstPlayer_redButtonCallback), pInterfacePlayerRDK);
					}
					privatePlayer->socInterface->SetFreerunThreshold(msg->src);
				}
				if(!privatePlayer->socInterface->HasFirstAudioFrameCallback())
				{
					if ((NULL != msg->src) && gst_StartsWith(GST_OBJECT_NAME(msg->src), "rtkaudiosink"))
					{
						privatePlayer->SignalConnect(msg->src, "first-audio-frame",
														   G_CALLBACK(GstPlayer_OnAudioFirstFrameAudDecoder), pInterfacePlayerRDK);
					}
				}
				if ((NULL != msg->src) &&
					(gst_StartsWith(GST_OBJECT_NAME(msg->src), GstPluginNamePR) == true ||
					 gst_StartsWith(GST_OBJECT_NAME(msg->src), GstPluginNameWV) == true ||
					 gst_StartsWith(GST_OBJECT_NAME(msg->src), GstPluginNameCK) == true ||
					 gst_StartsWith(GST_OBJECT_NAME(msg->src), GstPluginNameVMX) == true))
				{
 					MW_LOG_MIL("InterfacePlayerRDK setting encrypted player (%p) instance for %s decryptor", pInterfacePlayerRDK->mEncrypt, GST_OBJECT_NAME(msg->src));
 					GValue val = { 0, };
 					g_value_init(&val, G_TYPE_POINTER);

					g_value_set_pointer(&val, (gpointer) pInterfacePlayerRDK->mDRMSessionManager); // encryption is being passed by player

 					g_object_set_property(G_OBJECT(msg->src), privatePlayer->mPlayerName.c_str(), &val);
					GValue val_drm = { 0, };
					g_value_init(&val_drm, G_TYPE_POINTER);
					g_value_set_pointer(&val_drm, (gpointer) pInterfacePlayerRDK->mEncrypt);
					g_object_set_property(G_OBJECT(msg->src), "drm-session-manager", &val_drm);
				}
			}
			break;
		}

		case GST_MESSAGE_NEED_CONTEXT:

			const gchar* contextType;
			gst_message_parse_context_type(msg, &contextType);
			if (!g_strcmp0(contextType, "drm-preferred-decryption-system-id"))
			{
				MW_LOG_MIL("Setting %s as preferred drm",pInterfacePlayerRDK->mDrmSystem);
				GstContext* context = gst_context_new("drm-preferred-decryption-system-id", FALSE);
				GstStructure* contextStructure = gst_context_writable_structure(context);
				gst_structure_set(contextStructure, "decryption-system-id", G_TYPE_STRING, pInterfacePlayerRDK->mDrmSystem,  NULL);
				gst_element_set_context(GST_ELEMENT(GST_MESSAGE_SRC(msg)), context);
			}

			break;
		case GST_MESSAGE_ASYNC_DONE:

			PILogTuneProfileEvent("gst_async_done",
				GST_OBJECT_NAME(msg->src) ? GST_OBJECT_NAME(msg->src) : "unknown");
			MW_LOG_INFO("Received GST_MESSAGE_ASYNC_DONE message");
			if (privatePlayer->gstPrivateContext->buffering_in_progress)
			{
				privatePlayer->gstPrivateContext->bufferingTimeoutTimerId = g_timeout_add_full(BUFFERING_TIMEOUT_PRIORITY, DEFAULT_BUFFERING_TO_MS, buffering_timeout, pInterfacePlayerRDK, NULL);
			}

			break;

		case GST_MESSAGE_ELEMENT:
		{
			const gchar* sourceName = GST_OBJECT_NAME(msg->src);
			const GstStructure* structure = gst_message_get_structure(msg);
			if (sourceName &&
				(gst_StartsWith(sourceName, "rialtomsevideosink") || gst_StartsWith(sourceName, "rialtomseaudiosink")))
			{
				PILogTuneProfileEvent("gst_rialto_element_message",
					structure ? gst_structure_get_name(structure) : "no_structure");
			}
			break;
		}

		case GST_MESSAGE_STREAM_STATUS:

			if(privatePlayer->gstPrivateContext->task_pool)
			{
				GstStreamStatusType type;
				GstElement *owner;
				const GValue *val;
				GstTask *task = NULL;
				gst_message_parse_stream_status (msg, &type, &owner);
				val = gst_message_get_stream_status_object (msg);
				if (G_VALUE_TYPE (val) == GST_TYPE_TASK)
				{
					task =(GstTask*) g_value_get_object (val);
				}
				switch (type)
				{
					case GST_STREAM_STATUS_TYPE_CREATE:
						if (task && privatePlayer->gstPrivateContext->task_pool)
						{
							gst_task_set_pool(task, privatePlayer->gstPrivateContext->task_pool);
						}
						break;

					default:
						break;
				}
			}

			break;

		default:
			break;

	}
	return GST_BUS_PASS;							/* pass the message to the async queue */
}


/**
 * @brief Notify EOS to core player asynchronously if required.
 * @note Used internally by InterfacePlayer
 */
void InterfacePlayerRDK::NotifyEOS()
{
	if (!interfacePlayerPriv->gstPrivateContext->eosSignalled)
	{
		if (!interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending)
		{
			/*Scheduling and executed async task immediately without returing the task id.
			 Which is leading to set the task pending always true when SLE is reached END_OF_LIST.
			 Due to this 30 tick is reported. changing the logic to set task pending to true before adding the task in notifyEOS function
			 and making it pending task to false if task id is invalid and eoscallback is pending.*/
			interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending = true;
			// eosSignalled is reset once the async task is completed either in Configure/Flush/ResetEOSSignalled, so set the flag before scheduling the task
			interfacePlayerPriv->gstPrivateContext->eosSignalled = true;
			interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, (GSourceFunc)IdleCallbackOnEOS, (gpointer)this, NULL);
			if (interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId == PLAYER_TASK_ID_INVALID && true == interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending)
			{
				interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending = false;
				MW_LOG_MIL("eosCallbackIdleTaskPending(%d),eosCallbackIdleTaskId(%d)",
						   (interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending ? 1 : 0),interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId);
			}
			else
			{
				MW_LOG_MIL("eosCallbackIdleTask scheduled eosCallbackIdleTaskPending(%d),eosCallbackIdleTaskId(%d)",
						   (interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending ? 1 : 0),interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId);
			}
		}
		else
		{
			MW_LOG_WARN("IdleCallbackOnEOS already registered previously, hence skip! eosCallbackIdleTaskPending(%d),eosCallbackIdleTaskId(%d)",
						(interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending ? 1 : 0),interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId);
		}
	}
	else
	{
		MW_LOG_WARN("EOS already signaled, hence skip! eosCallbackIdleTaskPending(%d),eosCallbackIdleTaskId(%d)",
					(interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskPending ? 1 : 0),interfacePlayerPriv->gstPrivateContext->eosCallbackIdleTaskId);
	}
}

/**
 *  @brief Set pipeline to PLAYING state once fragment caching is complete
 */
void InterfacePlayerRDK::NotifyFragmentCachingComplete()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::NotifyFragmentCachingComplete");
	if (interfacePlayerPriv->gstPrivateContext->pendingPlayState)
	{
		PILogTuneProfileEvent("fragment_cache_hold_end", "pending_play=1 target=PLAYING");
	}
	if(interfacePlayerPriv->gstPrivateContext->pendingPlayState)
	{
		MW_LOG_MIL("InterfacePlayer: Setting pipeline to PLAYING state ");
		interfacePlayerPriv->gstPrivateContext->buffering_target_state = GST_STATE_PLAYING;
		if (SetStateWithWarnings(interfacePlayerPriv->gstPrivateContext->pipeline, GST_STATE_PLAYING, PI_PLAYER_PROFILE_ACTIVE()) == GST_STATE_CHANGE_FAILURE)
		{
			MW_LOG_ERR("InterfacePlayer_Configure GST_STATE_PLAYING failed");
		}
		interfacePlayerPriv->gstPrivateContext->pendingPlayState = false;
	}
	else
	{
		MW_LOG_MIL("InterfacePlayer: No pending PLAYING state");
	}
}

/**
 *  @brief Starts processing EOS for a particular stream type
 */
void InterfacePlayerRDK::EndOfStreamReached(int mediaType, bool &shouldHaltBuffering)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::EndOfStreamReached");
	MW_LOG_MIL("entering InterfacePlayer_EndOfStreamReached type %d", mediaType);
	GstMediaType type = static_cast<GstMediaType>(mediaType);

	gst_media_stream *stream = &interfacePlayerPriv->gstPrivateContext->stream[type];
	stream->eosReached = true;
	if ((stream->format != GST_FORMAT_INVALID) && stream->firstBufferProcessed == false)
	{
		MW_LOG_MIL("EOS received as first buffer ");
		NotifyEOS();
	}
	else
	{
		NotifyFragmentCachingComplete();                /*Set pipeline to PLAYING state once fragment caching is complete*/
		GstPlayer_SignalEOS(stream, PI_PLAYER_PROFILE_ACTIVE());

		/*For trickmodes, give EOS to audio source*/
		if (GST_NORMAL_PLAY_RATE != interfacePlayerPriv->gstPrivateContext->rate)
		{
			GstPlayer_SignalEOS(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO], PI_PLAYER_PROFILE_ACTIVE());
			if (interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].source)
			{
				GstPlayer_SignalEOS(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE], PI_PLAYER_PROFILE_ACTIVE());
			}
		}
		else
		{
			if ((interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_AUDIO].eosReached) &&
				(!interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].eosReached) &&
				(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].source))
			{
				interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE].eosReached = true;
				GstPlayer_SignalEOS(interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE], PI_PLAYER_PROFILE_ACTIVE());
			}
		}

		// We are in buffering, but we received end of stream, un-pause pipeline
		shouldHaltBuffering = true;
	}
}

/**
 * @brief Setup pipeline for a particular stream type
 * @param[in] pInterfacePlayerRDK pointer to InterfacePlayerRDK instance
 * @param[in] streamId stream type
 * @retval 0, if setup successfully. -1, for failure
 */
int InterfacePlayerRDK::InterfacePlayer_SetupStream(int streamId, std::string manifestUrl)
{
	PI_PLAYER_PROFILE_SCOPE("interface_setup_stream");
	int retvalue = 0;
	GstMediaType mediaType = static_cast<GstMediaType>(streamId);
	this->TriggerEvent(InterfaceCB::startNewSubtitleStream, mediaType);
	retvalue = this->SetupStream(mediaType, (void*)this, std::move(manifestUrl));

	return retvalue;
}

void InterfacePlayerRDK::DisableDecoderHandleNotified()
{
	interfacePlayerPriv->gstPrivateContext->decoderHandleNotified = false;
}

/**
 * @fn SignalSubtitleClock
 * @brief Signal the new clock to subtitle module
 * @return - true indicating successful operation in sending the clock update
 */
bool InterfacePlayerRDK::SignalSubtitleClock(gint64 vPTS, bool state)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::SignalSubtitleClock");
	bool signalSent=false;
	bool underflowState = state;
	gint64 videoPTS = vPTS;
	gst_media_stream* stream = &interfacePlayerPriv->gstPrivateContext->stream[eGST_MEDIATYPE_SUBTITLE];
	if ( stream && (stream->format != GST_FORMAT_INVALID) )
	{
		if (!stream->source)
		{
			MW_LOG_ERR("subtitle appsrc is NULL");
		}
		else if (!GST_IS_APP_SRC(stream->source))
		{
			MW_LOG_ERR("subtitle appsrc is invalid");
		}
		else
		{
			//Check if pipeline is in playing/paused state.
			GstState current, pending;
			GstStateChangeReturn ret;
			ret = gst_element_get_state(interfacePlayerPriv->gstPrivateContext->pipeline, &current, &pending, 0);
			if ( (current == GST_STATE_PLAYING) && (ret != GST_STATE_CHANGE_FAILURE) && (underflowState != true) )
			{
				GstPad* sourceEleSrcPad = gst_element_get_static_pad(GST_ELEMENT(stream->source), "src");	/* Retrieves the src pad */
				if (sourceEleSrcPad != NULL)
				{
					if (videoPTS > 0)
					{
						//GetVideoPTS returns PTS in 90KHz clock, convert it to nanoseconds for max precision
						GstClockTime pts = ((double)videoPTS / 90000.0) * GST_SECOND;
						GstStructure * eventStruct = gst_structure_new("sub_clock_sync", "current-pts", G_TYPE_UINT64, pts, NULL);
						if (!gst_pad_push_event(sourceEleSrcPad, gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM, eventStruct)))
						{
							MW_LOG_ERR("Error on sending sub_clock_sync event");
							MW_LOG_ERR("Got VideoPTS: %" G_GINT64_FORMAT " and converted pts: %" G_GUINT64_FORMAT " , state = %d, pending = %d", videoPTS, pts, current, pending);
						}
						else
						{
							MW_LOG_DEBUG("Sent sub_clock_sync event, pts = %" G_GUINT64_FORMAT ", pts from sink was %" G_GUINT64_FORMAT "", pts, videoPTS);
							signalSent=true;
						}
					}
					else
					{
						MW_LOG_INFO("Got invalid video PTS: %" G_GINT64_FORMAT ". Clock not sent.", videoPTS);
					}
					gst_object_unref(sourceEleSrcPad);
				}
				else
				{
					MW_LOG_ERR("sourceEleSrcPad is NULL. Failed to send subtec clock event");
				}
			}
			else
			{
				MW_LOG_TRACE("Not sending clock event in non-play state to avoid gstreamer lockup, state = %d, pending = %d, underflow = %d.",
							 current, pending, underflowState);
			}
		}
	}
	else
	{
		if (stream)
		{
			MW_LOG_WARN("Invalid stream->format = %d)", stream->format);
		}
		else
		{
			MW_LOG_ERR("stream invalid)");
		}
	}
	//MW_LOG_TRACE("Exit SignalSubtitleClock");
	return signalSent;
}
/**
 *  @brief Increase the rank of Player decryptor plugins
 */
void InterfacePlayerRDK::InitializePlayerGstreamerPlugins()
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::InitializePlayerGstreamerPlugins");
	// Ensure GST is initialized
	if (!gst_init_check(nullptr, nullptr, nullptr)) {
		MW_LOG_ERR("gst_init_check() failed");
	}
	SocUtils::Init();

	// Phase 2: Now that GStreamer is initialized, re-detect platform from plugin registry if needed
	SocInterface::InitializePlatformFromPlugins();


#define PLUGINS_TO_LOWER_RANK_MAX    2
	static const char *plugins_to_lower_rank[PLUGINS_TO_LOWER_RANK_MAX] = {
		"aacparse",
		"ac3parse",
	};
	GstRegistry* registry = gst_registry_get();

	GstPluginFeature* pluginFeature = gst_registry_lookup_feature(registry, GstPluginNamePR);

	if (pluginFeature == NULL)
	{
		MW_LOG_ERR("InterfacePlayerRDK: %s plugin feature not available; reloading player's plugin", GstPluginNamePR);
		GstPlugin * plugin = gst_plugin_load_by_name ("aamp");
		if(plugin)
		{
			gst_object_unref(plugin);
		}
		pluginFeature = gst_registry_lookup_feature(registry, GstPluginNamePR);
		if(pluginFeature == NULL)
			MW_LOG_ERR("InterfacePlayerRDK: %s plugin feature not available", GstPluginNamePR);
	}
	if(pluginFeature)
	{
		// CID:313773 gst_registry_remove_feature() will unref pluginFeature internally and
		// gst_registry_add_feature() will ref it again. So to maintain the refcount we do a ref and unref here
		// gst_registry_lookup_feature() will return pluginFeature after incrementing refcount which is unref at the end
		gst_object_ref(pluginFeature);
		gst_registry_remove_feature (registry, pluginFeature);
		gst_registry_add_feature (registry, pluginFeature);
		gst_object_unref(pluginFeature);

		MW_LOG_MIL("InterfacePlayerRDK: %s plugin priority set to GST_RANK_PRIMARY + 111", GstPluginNamePR);
		gst_plugin_feature_set_rank(pluginFeature, GST_RANK_PRIMARY + 111);
		gst_object_unref(pluginFeature);
	}

	pluginFeature = gst_registry_lookup_feature(registry, GstPluginNameWV);

	if (pluginFeature == NULL)
	{
		MW_LOG_ERR("InterfacePlayerRDK: %s plugin feature not available", GstPluginNameWV);
	}
	else
	{
		MW_LOG_MIL("InterfacePlayerRDK: %s plugin priority set to GST_RANK_PRIMARY + 111", GstPluginNameWV);
		gst_plugin_feature_set_rank(pluginFeature, GST_RANK_PRIMARY + 111);
		gst_object_unref(pluginFeature);
	}

	pluginFeature = gst_registry_lookup_feature(registry, GstPluginNameCK);

	if (pluginFeature == NULL)
	{
		MW_LOG_ERR("InterfacePlayerRDK: %s plugin feature not available", GstPluginNameCK);
	}
	else
	{
		MW_LOG_MIL("InterfacePlayerRDK: %s plugin priority set to GST_RANK_PRIMARY + 111", GstPluginNameCK);
		gst_plugin_feature_set_rank(pluginFeature, GST_RANK_PRIMARY + 111);
		gst_object_unref(pluginFeature);
	}

	pluginFeature = gst_registry_lookup_feature(registry, GstPluginNameVMX);

	if (pluginFeature == NULL)
	{
		MW_LOG_ERR("InterfacePlayerRDK %s plugin feature not available", GstPluginNameVMX);
	}
	else
	{
		MW_LOG_MIL("InterfacePlayerRDK %s plugin priority set to GST_RANK_PRIMARY + 111", GstPluginNameVMX);
		gst_plugin_feature_set_rank(pluginFeature, GST_RANK_PRIMARY + 111);
		gst_object_unref(pluginFeature);
	}
	for (int i=0; i<PLUGINS_TO_LOWER_RANK_MAX; i++)
	{
		pluginFeature = gst_registry_lookup_feature(registry, plugins_to_lower_rank[i]);
		if(pluginFeature)
		{
			gst_plugin_feature_set_rank(pluginFeature, GST_RANK_PRIMARY - 1);
			gst_object_unref(pluginFeature);
			MW_LOG_MIL("InterfacePlayerRDK: %s plugin priority set to GST_RANK_PRIMARY  - 1", plugins_to_lower_rank[i]);
		}
	}
}

/**
 * @brief Flush the track playbin
 * @param[in] pos - position to seek to after flush
 * @param[in] audioDelta - audio delta to be added to pos
 * @param[in] subDelta - subtitle delta to be added to pos
 */
double InterfacePlayerRDK::FlushTrack(int mediaType, double pos, double audioDelta, double subDelta)
{
	PI_PROFILE_SCOPE("InterfacePlayerRDK::FlushTrack");
	double startPosition = 0;
	GstMediaType type = static_cast<GstMediaType>(mediaType);

	MW_LOG_MIL("Entering InterfacePlayerRDK::FlushTrack() type[%d] pipeline state %s pos %lf",(int)type,
			   gst_element_state_get_name(GST_STATE(interfacePlayerPriv->gstPrivateContext->pipeline)), pos);
	gst_media_stream *stream = &this->interfacePlayerPriv->gstPrivateContext->stream[type];
	double rate = (double)GST_NORMAL_PLAY_RATE;

	if(eGST_MEDIATYPE_AUDIO == type)
	{
		interfacePlayerPriv->socInterface->SetSeamlessSwitch(this->interfacePlayerPriv->gstPrivateContext->audio_sink, TRUE);
		interfacePlayerPriv->gstPrivateContext->filterAudioDemuxBuffers = true;
		pos = pos + audioDelta;

	}
	else
	{
		pos = pos + subDelta;
	}
	gst_element_seek_simple (GST_ELEMENT(stream->source),
							 GST_FORMAT_TIME,
							 GST_SEEK_FLAG_FLUSH,
							 pos * GST_SECOND);

	startPosition = pos;
	MW_LOG_MIL("Exiting InterfacePlayerRDK::FlushTrack() type[%d] pipeline state: %s startPosition: %lf Delta %lf",(int)type, gst_element_state_get_name(GST_STATE(interfacePlayerPriv->gstPrivateContext->pipeline)), startPosition, (int)type==eGST_MEDIATYPE_AUDIO?audioDelta:subDelta);

	return rate;
}
