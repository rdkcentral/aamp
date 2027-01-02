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
 * @file main_aamp.h
 * @brief Types and APIs exposed by the AAMP player.
 */

/**
 @mainpage Advanced Adaptive Micro Player (AAMP)

 <b>AAMP</b> is a native video engine build on top of gstreamer, optimized for
 performance, memory use, and code size.
 <br><b>AAMP</b> downloads and parses HLS/DASH manifests. <b>AAMP</b> has been
 integrated with Adobe Access, PlayReady, CONSEC agnostic, and Widevine DRM

 <b>AAMP</b> is fronted by JS PP (JavaScript Player Platform), which provides an
 additional layer of functionality including player analytics, configuration
 management, and ad insertion.
 */

#ifndef MAINAAMP_H
#define MAINAAMP_H

#include <memory>
#include <functional>
#include <vector>
#include <string>
#include <string.h>
#include <mutex>
#include <stddef.h>
#include <functional>
#include "Accessibility.hpp"
#include "AampEvent.h"
#include "AampEventListener.h"
#include "DrmSystems.h"
#include "AampMediaType.h"
#include "AampScheduler.h"
#include "AampConfig.h"

#include "LangCodePreference.h"
#include "StreamOutputFormat.h"
#include "VideoZoomMode.h"
#include "StreamSink.h"
#include "TimedMetadata.h"

/*! \mainpage
 *
 * \section intro_sec Introduction
 *
 * See PlayerInstanceAAMP for libaamp public C++ API's
 *
 */

#define PrivAAMPState AAMPPlayerState // backwards compatibility for apps using native interface

/**
 * @brief Performs a fake tune operation.
 * 
 * This function initiates a fake tune using a predefined manifest URL,
 * primarily used for testing and validation scenarios.
 * 
 * @return void
 */
void doFakeTune();
#define FAKE_TUNE_URL "file:///etc/manifest.mpd" /**< Fake tune URL for testing purposes */

/**
 * @class PlayerInstanceAAMP
 * @brief Player interface class for the JS plugin.
 */
class PlayerInstanceAAMP
{
public: // FIXME: this should be private, but some tests access it
	class PrivateInstanceAAMP *aamp;  		  /**< AAMP player's private instance */
	const std::vector<TimedMetadata> & GetTimedMetadata( void ) const;

private:
	std::shared_ptr<PrivateInstanceAAMP> sp_aamp; 	  /**< shared pointer for aamp resource */

public:
	AampConfig mConfig;

	/**
	 *   @fn PlayerInstanceAAMP
	 *   @brief PlayerInstanceAAMP Constructor.
	 *
	 *   @param  streamSink - custom stream sink, NULL for default.
	 *   @param  exportFrames - callback function to export video frames
	 *   @param  powerEvt - enable power event handling, false by default
	 */
	PlayerInstanceAAMP( StreamSink* streamSink = NULL, std::function< void(const unsigned char *, int, int, int) > exportFrames = nullptr, bool powerEvt = false);

	/**
	 *   @fn ~PlayerInstanceAAMP
	 */
	~PlayerInstanceAAMP();

	/**
	 *   @brief copy constructor
	 *
	 *   @param other object to copy
	 */
	PlayerInstanceAAMP(const PlayerInstanceAAMP& other) = delete;

	/**
	 *   @brief To overload = operator for copying
	 *
	 *   @param other object to copy
	 */
	PlayerInstanceAAMP& operator=(const PlayerInstanceAAMP& other) = delete;
    
	/**
	 *   @fn Tune
	 *   @brief older variant for backwards compatibility - to be deprecated.
	 *
	 *   @param[in]  mainManifestUrl - HTTP/HTTPS url to be played.
	 *   @param[in]  contentType - Content type of the asset
	 *   @param[in]  audioDecoderStreamSync - Enable or disable audio decoder stream sync,
	 *                set to 'false' if audio fragments come with additional padding at the end
	 *   @return void
	 */
	void Tune(const char *mainManifestUrl, const char *contentType, bool bFirstAttempt,
				bool bFinalAttempt,const char *traceUUID,bool audioDecoderStreamSync);

	/**
	 *   @fn Tune
	 *
	 *   @param[in]  mainManifestUrl - HTTP/HTTPS url to be played.
	 *   @param[in]  autoPlay - Start playback immediately or not
	 *   @param[in]  contentType - Content type of the asset
	 *   @param[in]  audioDecoderStreamSync - Enable or disable audio decoder stream sync,
	 *                set to 'false' if audio fragments come with additional padding at the end
	 *   @return void
	 */
	void Tune(const char *mainManifestUrl,
				bool autoPlay = true,
				const char *contentType = NULL,
				bool bFirstAttempt = true,
				bool bFinalAttempt = false,
				const char *traceUUID = NULL,
				bool audioDecoderStreamSync = true,
				const char *refreshManifestUrl = NULL,
				int mpdStitchingMode = 0,
				std::string sid = std::string{},
				const char *manifestData = NULL);

	/**
	 *   @brief Stop playback and release resources.
	 *   @param[in]  sendStateChangeEvent - true if state change events need to be sent for Stop operation
	 *   @param[in]  forceCleanup - true to force DRM handle cleanup for Deep Sleep scenarios (default false)
	 *   @return void
	 */
	void Stop(bool sendStateChangeEvent = true, bool forceCleanup = false);

	/**
	 *   @fn ResetConfiguration
	 *   @brief API to reset configuration across tunes for single player instance
	 *   @return void
	 */
	void ResetConfiguration();

	/**
	 *   @fn SetRate
	 *
	 *   @param[in]  rate - Rate of playback.
	 *   @param[in]  overshootcorrection - overshoot correction in milliseconds.
	 *   @return void
	 */
	void SetRate(float rate, int overshootcorrection=0);

	/**
	 * @brief Notify AAMP that ad reservation is complete for a given reservationId
	 * @param[in] reservationId The reservation identifier
	 */
	void NotifyReservationComplete(const std::string& reservationId);

	/**
	 * @brief Cancel ad reservation
	 *   @param[in]  cancelAtReservationId - Reservation Id at which the cancellation has to be done.
	 *   @return void
	 */
	void CancelReservation(const std::string& cancelAtReservationId);

	/**
	 * @brief Register a VOD ad-break insertion point.
	 * @param[in] breakId           Unique break identifier (mirrors reservationId semantics)
	 * @param[in] insertionPointSec Position in VOD timeline in seconds
	 * @param[in] breakDurationSec  Advisory break duration in seconds
	 * @param[in] breakType         "preroll", "midroll", or "postroll"
	 */
	void RegisterVodAdBreak(const std::string &breakId, double insertionPointSec,
	                        double breakDurationSec, const std::string &breakType);

	/**
	 * @brief Cancel a registered VOD ad-break that has not yet started.
	 * @param[in] breakId Break identifier previously passed to RegisterVodAdBreak()
	 */
	void CancelVodAdBreak(const std::string &breakId);

	/**
	 *   @fn SetUserAgent
	 *
	 *   @param[in]  userAgent - userAgent value read from browser
	 *   @return bool
	 */

	bool SetUserAgent(std::string &userAgent);

	/**
	 *   @fn SetPlaybackSpeed
	 *
	 *   @param[in]  speed - rate to set playback speed.s
	 *   @return void
	 */
	void SetPlaybackSpeed(float speed);

	/**
	 *   @fn PauseAt
	 *
	 *       Any subsequent call to this method will override the previous call.
	 *
	 *   @param[in]  position - Absolute position within the asset for VOD or
	 *           relative position from first tune command for linear content;
	 *           a negative value would cancel any previous PauseAt call.
	 *   @return void
	 */
	void PauseAt(double position);

	/**
	 *   @fn Seek
	 *   @brief Seek to a time.
	 *
	 *   @param[in]  secondsRelativeToTuneTime - Seek position for VOD,
	 *           relative position from first tune command.
	 *   @param[in]  keepPaused - set true if want to keep paused state after seek
	 */
	void Seek(double secondsRelativeToTuneTime, bool keepPaused = false);

	/**
	 *   @fn SeekToLive
	 *   @brief Seek to live point.
	 *
	 *   @param[in]  keepPaused - set true if want to keep paused state after seek
	 *   @return void
	 */
	void SeekToLive(bool keepPaused = false);

	/**
	 *   @fn SetRateAndSeek
	 *   @brief Seek to a time and playback with a new rate.
	 *
	 *   @param[in]  rate - Rate of playback.
	 *   @param[in]  secondsRelativeToTuneTime - Seek position for VOD,
	 *           relative position from first tune command.
	 *   @return void
	 */
	void SetRateAndSeek(int rate, double secondsRelativeToTuneTime);

	/**
	 *   @brief Set slow motion player speed.
	 *
	 *   @param[in]  rate - Rate of playback.
	 */
	void SetSlowMotionPlayRate (float rate );

	/**
	 * @fn detach
	 * @brief Soft stop the player instance.
	 * @return void
	 */
	void detach();

	/**
	 *   @brief Registers the event with the corresponding listener
	 *
	 *   @param[in]  type - Event type
	 *   @param[in]  listener - pointer to implementation of EventListener to receive events.
	 *   @return void
	 */
	void RegisterEvent(AAMPEventType type, EventListener* listener);

	/**
	 *   @fn RegisterEvents
	 *   @brief Register event handler.
	 *
	 *   @param[in]  eventListener - pointer to implementation of EventListener to receive events.
	 *   @return void
	 */
	void RegisterEvents(EventListener* eventListener);
	/**
	 *   @fn UnRegisterEvents
	 *   @brief UnRegister event handler.
	 *
	 *   @param[in]  eventListener - pointer to implementation of EventListener to receive events.
	 *   @return void
	 */
	void UnRegisterEvents(EventListener* eventListener);

	/**
	 *   @fn SetVideoRectangle
	 *   @brief Set video rectangle.
	 *
	 *   @param[in]  x - horizontal start position.
	 *   @param[in]  y - vertical start position.
	 *   @param[in]  w - width.
	 *   @param[in]  h - height.
	 *   @return void
	 */
	void SetVideoRectangle(int x, int y, int w, int h);

	/**
	 *   @fn SetVideoZoom
	 *   @brief Set video zoom.
	 *
	 *   @param[in]  zoom - zoom mode.
	 *   @return void
	 */
	void SetVideoZoom(VideoZoomMode zoom);

	/**
	 *   @fn SetVideoMute
	 *
	 *   @param[in]  muted - true to disable video, false to enable video.
	 *   @return void
	 */
	void SetVideoMute(bool muted);

	/**
	 *   @brief Enable/ Disable Subtitle.
	 *
	 *   @param[in]  muted - true to disable subtitle, false to enable subtitle.
	 *   @return void
	 */
	void SetSubtitleMute(bool muted);

	/**
	 *   @brief Set Audio Volume.
	 *
	 *   @param[in]  volume - Minimum 0, maximum 100.
	 *   @return void
	 */
	void SetAudioVolume(int volume);

	/**
	 *   @fn SetLanguage
	 *
	 *   @param[in]  language - Language of audio track.
	 *   @return void
	 */
	void SetLanguage(const char* language);

	/**
	 *   @brief Set array of subscribed tags.
	 *
	 *   @param[in]  subscribedTags - Array of subscribed tags.
	 *   @return void
	 */
	void SetSubscribedTags(std::vector<std::string> subscribedTags);

	/**
		 *   @fn SubscribeResponseHeaders
		 *   @brief Subscribe array of http response headers.
		 *
		 *   @param  responseHeaders - Array of response headers.
	 *   @return void
	 */
	void SubscribeResponseHeaders(std::vector<std::string> responseHeaders);

	/**
	 *   @fn AddEventListener
	 *   @brief Support multiple listeners for multiple event type
	 *
	 *   @param[in]  eventType - type of event.
	 *   @param[in]  eventListener - listener for the eventType.
	 *   @return void
	 */
	void AddEventListener(AAMPEventType eventType, std::shared_ptr<EventListener> eventListener);

	/**
	 *   @fn AddEventListener
	 *   @brief Support multiple listeners for multiple event type - raw pointer version
	 *
	 *   @param[in]  eventType - type of event.
	 *   @param[in]  eventListener - listener for the eventType - raw pointer.
	 *   @return void
	 */
	void AddEventListener(AAMPEventType eventType, EventListener* eventListener);

	/**
	 *   @fn RemoveEventListener
	 *   @brief Remove event listener for eventType.
	 *
	 *   @param[in]  eventType - type of event.
	 *   @param[in]  eventListener - listener to be removed for the eventType.
	 *   @return void
	 */
	void RemoveEventListener(AAMPEventType eventType,std::shared_ptr<EventListener> eventListener);

	/**
	 *   @fn RemoveEventListener
	 *   @brief Remove event listener for eventType - raw pointer version
	 *
	 *   @param[in]  eventType - type of event.
	 *   @param[in]  eventListener - listener to be removed for the eventType - raw pointer.
	 *   @return void
	 */
	void RemoveEventListener(AAMPEventType eventType, EventListener* eventListener);
	/**
	 *   @fn IsLive
	 *   @brief To check whether the asset is live or not.
	 *
	 *   @return bool - True if live content, false otherwise
	 */
	bool IsLive();

	/**
	 *   @fn  IsJsInfoLoggingEnabled
	 *   @brief Get jsinfo config value (default false)
	 *
	 *   @return bool - True if jsinfo is enabled, false otherwise
	 */
	bool IsJsInfoLoggingEnabled();


	/**
	 *   @brief Schedule insertion of ad at given position.
	 *
	 *   @param[in]  url - HTTP/HTTPS url of the ad
	 *   @param[in]  positionSeconds - position at which ad shall be inserted
	 *   @return void
	 */
	void InsertAd(const char *url, double positionSeconds);

	/**
	 *   @fn GetAudioLanguage
	 *
	 *   @return const char* - current audio language
	 */
	std::string GetAudioLanguage();

	const char * GetCurrentAudioLanguage(); // stub for pxVideo.cpp backwards compatibility - TBR

	/**
	 *   @fn GetDRM
	 *
	 *   @return char* - current drm
	 */
	std::string GetDRM();
	/**
	 * @fn AddPageHeaders
	 * @brief Applies the custom http headers for page (Injector bundle) received from the js layer
	 * @param customHttpHeaders - customHttpHeaders map of custom http headers
	 * @return void
	 */
	void AddPageHeaders(std::map<std::string, std::string> customHttpHeaders);

	/**
	 *   @fn AddCustomHTTPHeader
	 *   @brief Add/Remove a custom HTTP header and value.
	 *
	 *   @param[in]  headerName - Name of custom HTTP header
	 *   @param[in]  headerValue - Value to be passed along with HTTP header.
	 *   @param[in]  isLicenseHeader - true if header is to be used for license HTTP requests
	 *   @return void
	 */
	void AddCustomHTTPHeader(std::string headerName, std::vector<std::string> headerValue, bool isLicenseHeader = false);

	/**
	 *   @fn SetLicenseServerURL
	 *
	 *   @param[in]  url - URL of the server to be used for license requests
	 *   @param[in]  type - DRM Type(PR/WV) for which the server URL should be used, global by default
	 *   @return void
	 */
	void SetLicenseServerURL(const char *url, DRMSystems type = eDRM_MAX_DRMSystems);

	/**
	 *   @fn SetPreferredDRM
	 *
	 *   @param[in] drmType - Preferred DRM type
	 *   @return void
	 */
	void SetPreferredDRM(DRMSystems drmType);

	/**
	 *   @fn GetPreferredDRM
	 *
	 *   @return Preferred DRM type
	 */
	DRMSystems GetPreferredDRM();

	/**
	 *   @fn  SetStereoOnlyPlayback
	 *   @brief Set Stereo Only Playback.
	 *   @param[in] bValue - disable EC3/ATMOS if the value is true
	 *
	 *   @return void
	 */
	void SetStereoOnlyPlayback(bool bValue);

	/**
	 *   @fn SetBulkTimedMetaReport
	 *   @brief Set Bulk TimedMetadata Reporting flag
	 *   @param[in] bValue - if true Bulk event reporting enabled
	 *
	 *   @return void
	 */
	void SetBulkTimedMetaReport(bool bValue);
	/**
	 *   @fn SetBulkTimedMetaReport for live
	 *   @brief Set the flag if live playback needs bulk timed metadata.
	 *   @param[in] bValue - if true Bulk event reporting enabled for live
	 *
	 *   @return void
	 */
	void SetBulkTimedMetaReportLive(bool bValue);

	/**
	 *   @fn SetRetuneForUnpairedDiscontinuity
	 *   @brief Set unpaired discontinuity retune flag
	 *   @param[in] bValue - true if unpaired discontinuity retune set
	 *
	 *   @return void
	 */
	void SetRetuneForUnpairedDiscontinuity(bool bValue);

	/**
	 *   @fn SetRetuneForGSTInternalError
	 *   @brief Set retune configuration for gstpipeline internal data stream error.
	 *   @param[in] bValue - true if gst internal error retune set
	 *
	 *   @return void
	 */
	void SetRetuneForGSTInternalError(bool bValue);

	/**
	 *   @fn SetAnonymousRequest
	 *   @brief Indicates if session token has to be used with license request or not.
	 *
	 *   @param[in]  isAnonymous - True if session token should be blank and false otherwise.
	 *   @return void
	 */
	void SetAnonymousRequest(bool isAnonymous);

	/**
	 *   @fn SetAvgBWForABR
	 *   @brief Indicates average BW to be used for ABR Profiling.
	 *
	 *   @param  useAvgBW - Flag for true / false
	 */
	void SetAvgBWForABR(bool useAvgBW);

	/**
	 *   @fn SetPreCacheTimeWindow
	 *
	 *   @param nTimeWindow Time in minutes - Max PreCache Time
	 *   @return void
	 */
	void SetPreCacheTimeWindow(int nTimeWindow);

	/**
	 *   @fn SetVODTrickplayFPS
	 *
	 *   @param[in]  vodTrickplayFPS - FPS to be used for VOD Trickplay
	 *   @return void
	 */
	void SetVODTrickplayFPS(int vodTrickplayFPS);

	/**
	 *   @fn SetLinearTrickplayFPS
	 *
	 *   @param[in]  linearTrickplayFPS - FPS to be used for Linear Trickplay
	 *   @return void
	 */
	void SetLinearTrickplayFPS(int linearTrickplayFPS);

	/**
	 *   @fn SetLiveOffset
	 *
	 *   @param[in]  liveoffset- Live Offset
	 *   @return void
	 */
	void SetLiveOffset(double liveoffset);

	/**
	 *   @fn SetLiveOffset4K
	 *
	 *   @param[in]  liveoffset- Live Offset
	 *   @return void
	 */
	void SetLiveOffset4K(double liveoffset);

	/**
	 *   @fn SetStallErrorCode
	 *   @brief To set the error code to be used for playback stalled error.
	 *
	 *   @param[in]  errorCode - error code for playback stall errors.
	 *   @return void
	 */
	void SetStallErrorCode(int errorCode);

	/**
	 *   @fn SetStallTimeout
	 *   @brief To set the timeout value to be used for playback stall detection.
	 *
	 *   @param[in]  timeoutMS - timeout in milliseconds for playback stall detection.
	 *   @return void
	 */
	void SetStallTimeout(int timeoutMS);

	/**
	 *   @fn SetReportInterval
	 *   @brief To set the Playback Position reporting interval.
	 *
	 *   @param  reportInterval - playback reporting interval in milliSeconds.
	 *   @return void
	 */
	void SetReportInterval(int reportInterval);

	/**
	 *   @fn SetInitFragTimeoutRetryCount
	 *   @brief To set the max retry attempts for init frag curl timeout failures
	 *
	 *   @param  count - max attempt for timeout retry count
	 *   @return void
	 */
	void SetInitFragTimeoutRetryCount(int count);

	/**
	 *   @fn GetPlaybackPosition
	 *
	 *   @return current playback position in seconds
	 */
	double GetPlaybackPosition(void);

	/**
	 *   @fn GetPlaybackDuration
	 *   @brief To get the current asset's duration.
	 *
	 *   @return duration in seconds
	 */
	double GetPlaybackDuration(void);

	/**
	 *  @fn GetId
	 *
	 *  @return returns unique id of player,
	 */
	int GetId(void);
	void SetId( int iPlayerId );


	/**
	 *   @fn GetState
	 *
	 *   @return current AAMP state
	 */
	AAMPPlayerState GetState(void);

	/**
	 *   @fn GetVideoBitrate
	 *   @brief To get the bitrate of current video profile.
	 *
	 *   @return bitrate of video profile
	 */
	BitsPerSecond GetVideoBitrate(void);

	/**
	 *   @fn SetVideoBitrate
	 *
	 *   @param[in] bitrate preferred bitrate for video profile
	 */
	void SetVideoBitrate(BitsPerSecond bitrate);

	/**
	 *   @fn GetAudioBitrate
	 *   @brief To get the bitrate of current audio profile.
	 *
	 *   @return bitrate of audio profile
	 */
	BitsPerSecond GetAudioBitrate(void);

	/**
	 *   @fn SetAudioBitrate
	 *
	 *   @param[in] bitrate preferred bitrate for audio profile
	 */
	void SetAudioBitrate(BitsPerSecond bitrate);

	/**
	 *   @fn GetVideoZoom
	 *
	 *   @return video zoom mode
	 */
	int GetVideoZoom(void);

	/**
	 *   @fn GetVideoMute
	 *
	 *   @return video mute status
	 *
	 */
	bool GetVideoMute(void);

	/**
	 *   @fn GetAudioVolume
	 *   @brief To get the current audio volume.
	 *
	 *   @return audio volume
	 */
	int GetAudioVolume(void);

	/**
	 *   @fn GetPlaybackRate
	 *
	 *   @return current playback rate
	 */
	int GetPlaybackRate(void);

	/**
	 *   @fn GetVideoBitrates
	 *
	 *   @return available video bitrates
	 */
	std::vector<BitsPerSecond> GetVideoBitrates(void);

	/**
	 *   @fn GetManifest
	 *
	 *   @return available manifest
	 */
	std::string GetManifest(void);

	/**
	 *   @fn GetAudioBitrates
	 *
	 *   @return available audio bitrates
	 */
	std::vector<BitsPerSecond> GetAudioBitrates(void);

	/**
	 *   @fn SetInitialBitrate
	 *
	 *   @param[in] bitrate initial bitrate to be selected
	 *   @return void
	 */
	void SetInitialBitrate(BitsPerSecond bitrate);

	/**
	 *   @fn GetInitialBitrate
	 *
	 *   @return initial bitrate value.
	 */
	BitsPerSecond GetInitialBitrate(void);

	/**
	 *   @fn SetInitialBitrate4K
	 *
	 *   @param[in] bitrate4K initial bitrate to be selected for 4K assets.
	 *   @return void
	 */
	void SetInitialBitrate4K(BitsPerSecond bitrate4K);

	/**
	 *   @fn GetInitialBitrate4k
	 *
	 *   @return initial bitrate value for 4k assets
	 */
	BitsPerSecond GetInitialBitrate4k(void);

	/**
	 *   @fn SetNetworkTimeout
	 *   @brief To override default curl timeout for playlist/fragment downloads
	 *
	 *   @param[in] timeout preferred timeout value
	 *   @return void
	 */
	void SetNetworkTimeout(double timeout);

	/**
	 *   @fn SetManifestTimeout
	 *   @brief Optionally override default HLS main manifest download timeout with app-specific value.
	 *
	 *   @param[in] timeout preferred timeout value
	 *   @return void
	 */
	void SetManifestTimeout(double timeout);

	/**
	 *   @fn SetPlaylistTimeout
	 *   @brief Optionally override default HLS main manifest download timeout with app-specific value.
	 *
	 *   @param[in] timeout preferred timeout value
	 *   @return void
	 */
	void SetPlaylistTimeout(double timeout);

	/**
	 *   @fn SetDownloadBufferSize
	 *
	 *   @param[in] bufferSize preferred download buffer size
	 *   @return void
	 */
	void SetDownloadBufferSize(int bufferSize);

	/**
	 *   @fn SetNetworkProxy
	 *
	 *   @param[in] proxy network proxy to use
	 *   @return void
	 */
	void SetNetworkProxy(const char * proxy);

	/**
	 *   @fn SetLicenseReqProxy
	 *   @param[in] licenseProxy proxy to use for license request
	 *   @return void
	 */
	void SetLicenseReqProxy(const char * licenseProxy);

	/**
	 *   @fn SetDownloadStallTimeout
	 *
	 *   @param[in] stallTimeout curl stall timeout value
	 *   @return void
	 */
	void SetDownloadStallTimeout(int stallTimeout);

	/**
	 *   @fn SetDownloadStartTimeout
	 *
	 *   @param[in] startTimeout curl download start timeout
	 *   @return void
	 */
	void SetDownloadStartTimeout(int startTimeout);

	/**
	 *   @fn SetDownloadLowBWTimeout
	 *
	 *   @param[in] lowBWTimeout curl download low bandwidth timeout
	 *   @return void
	 */
	void SetDownloadLowBWTimeout(int lowBWTimeout);

	/**
	 *   @fn SetPreferredSubtitleLanguage
	 *   @brief Set preferred subtitle language.
	 *
	 *   @param[in]  language - Language of text track.
	 *   @return void
	 */
	void SetPreferredSubtitleLanguage(const char* language);

	/**
	 *   @fn SetAlternateContents
	 *   @brief Setting the alternate contents' (Ads/blackouts) URL
	 *
	 *   @param[in] adBreakId Adbreak's unique identifier.
	 *   @param[in] adId Individual Ad's id
	 *   @param[in] url Ad URL
	 *   @return void
	 */
	void SetAlternateContents(const std::string &adBreakId, const std::string &adId, const std::string &url);

	/**
	 *   @fn ManageAsyncTuneConfig
	 *   @brief Manage async tune configuration for specific contents
	 *   @param[in] url - main manifest url
	 *
	 *   @return void
	 */
	void ManageAsyncTuneConfig(const char* url);

	/**
	 *   @fn SetAsyncTuneConfig
	 *   @brief Set async tune configuration
	 *   @param[in] bValue - true if async tune enabled
	 *
	 *   @return void
	 */
	void SetAsyncTuneConfig(bool bValue);

	/**
	 *   @fn SetWesterosSinkConfig
	 *   @brief Set Westeros sink configuration
	 *   @param[in] bValue - true if westeros sink enabled
	 *
	 *   @return void
	 */
	void SetWesterosSinkConfig(bool bValue);

	/**
	 *	@fn SetLicenseCaching
	 *	@param[in] bValue - true/false to enable/disable license caching
	 *
	 *	@return void
	 */
	void SetLicenseCaching(bool bValue);

	/**
		 *      @fn SetOutputResolutionCheck
		 *      @brief Set Display resolution check for video profile filtering
		 *      @param[in] bValue - true/false to enable/disable profile filtering by display resolution
		 *
		 *      @return void
		 */
	void SetOutputResolutionCheck(bool bValue);

	/**
	 *   @fn SetMatchingBaseUrlConfig
	 *   @brief Set Matching BaseUrl Config Configuration
	 *
	 *   @param[in] bValue - true if Matching BaseUrl enabled
	 *   @return void
	 */
	void SetMatchingBaseUrlConfig(bool bValue);

		/**
		 *   @fn SetPropagateUriParameters
		 *   @brief to configure URI parameters for fragment downloads
		 *
		 *   @param[in] bValue - default value: true
		 *   @return void
		 */
	void SetPropagateUriParameters(bool bValue);

		/**
		 *   @fn ApplyArtificialDownloadDelay
		 *   @brief to optionally configure simulated per-download network latency for negative testing
		 *
		 *   @param[in] DownloadDelayInMs - default value: zero
		 *   @return void
		 */
		void ApplyArtificialDownloadDelay(unsigned int DownloadDelayInMs);

	/**
	 *   @fn SetSslVerifyPeerConfig
	 *   @brief Configure URI  parameters
	 *
	 *   @param[in] bValue - default value: false
	 *   @return void
	 */
	void SetSslVerifyPeerConfig(bool bValue);

	/**
	 *   @brief Configure New ABR Enable/Disable
	 *   @param[in] bValue - true if new ABR enabled
	 *
	 *   @return void
	 */
	void SetNewABRConfig(bool bValue);

	/**
	 *   @fn SetNewAdBreakerConfig
	 *   @brief Configure New AdBreaker Enable/Disable
	 *   @param[in] bValue - true if new AdBreaker enabled
	 *
	 *   @return void
	 */
	void SetNewAdBreakerConfig(bool bValue);

	/**
	 *   @fn SetBase64LicenseWrapping
	 *   @param[in] bValue - true if json formatted base64 license data payload is expected
	 *
	 *   @return void
	 */
	void SetBase64LicenseWrapping(bool bValue);

	/**
	 *   @fn GetAvailableVideoTracks
	 *   @brief Get available video tracks.
	 *
	 *   @return std::string JSON formatted list of video tracks
	 */
	std::string GetAvailableVideoTracks();

	/**
	 *   @fn SetVideoTracks
	 *   @brief Set video tracks.
	 *   @param[in] bitrate - video bitrate list
	 *
	 *   @return void
	 */
	void SetVideoTracks(std::vector<BitsPerSecond> bitrates);

	/**
	 *   @fn GetAvailableAudioTracks
	 *   @brief Get available audio tracks.
	 *
	 *   @return std::string JSON formatted list of audio tracks
	 */
	std::string GetAvailableAudioTracks(bool allTrack=false);

	/**
	 *   @fn GetAvailableTextTracks
	 *   @brief Get available text tracks.
	 *
	 *   @return std::string JSON formatted list of text tracks
	 */
	std::string GetAvailableTextTracks(bool allTrack = false);

	/**
	 *   @fn GetVideoRectangle
	 *   @brief Get the video window co-ordinates
	 *
	 *   @return current video co-ordinates in x,y,w,h format
	 */
	std::string GetVideoRectangle();

	/**
	 *   @fn SetAppName
	 *   @brief Set the application name which has created PlayerInstanceAAMP, for logging purposes
	 *
	 *   @return void
	 */
	void SetAppName(std::string name);
	/**
	 * @brief Return the associated application name
	 */
	std::string GetAppName();

	/**
	 *   @fn SetPreferredLanguages
	 *   @brief Set optional preferred language list
	 *   @param[in] languageList - string with comma-delimited language list in ISO-639
	 *             from most to least preferred: "lang1,lang2". Set NULL to clear current list.
	 	 *   @param[in] preferredRendition  - preferred rendition from role
	 	 *   @param[in] preferredType -  preferred accessibility type
	 *   @param[in] codecList - string with comma-delimited codec list
	 *             from most to least preferred: "codec1,codec2". Set NULL to clear current list.
	 *   @param[in] labelList - string with comma-delimited label list
	 *             from most to least preferred: "label1,label2". Set NULL to clear current list.
	 *   @param[in] accessibilityItem - preferred accessibilityNode with scheme id and value
	 *   @param[in] preferredName - preferred name of track
	 *   @return void
	 */
	void SetPreferredLanguages(const char* languageList, const char *preferredRendition = NULL, const char *preferredType = NULL, const char* codecList = NULL, const char* labelList = NULL, const Accessibility *accessibilityItem = NULL, const char *preferredName = NULL);


	/**
	 *   @fn SetPreferredTextLanguages
	 *   @brief Set optional preferred language list
	 *   @param[in] languageList - string with comma-delimited language list in ISO-639
	 *   @return void
	 */
	void SetPreferredTextLanguages(const char* param);

	/**
	 *   @fn SetAudioTrack
	 *   @brief Set audio track
	 *   @param[in] language - Language to set
	 *   @param[in] rendition - Role/rendition to set
	 *   @param[in] codec - Codec to set
	 *   @param[in] channel - Channel number to set
	 *   @param[in] label - Label to set
	 *
	 *   @return void
	 */
	void SetAudioTrack(std::string language="", std::string rendition="", std::string type="", std::string codec="", unsigned int channel=0, std::string label="");
	/**
	 *   @fn SetPreferredCodec
	 *   @brief Set optional preferred codec list
	 *   @param[in] codecList - string with array with codec list
	 *
	 *   @return void
	 */
	void SetPreferredCodec(const char *codecList);

	/**
	 *   @fn SetPreferredLabels
	 *   @brief Set optional preferred label list
	 *   @param[in] labelList - string with array with label list
	 *
	 *   @return void
	 */
	void SetPreferredLabels(const char *labelList);

	/**
	 *   @fn SetPreferredRenditions
	 *   @brief Set optional preferred rendition list
	 *   @param[in] renditionList - string with comma-delimited rendition list in ISO-639
	 *             from most to least preferred. Set NULL to clear current list.
	 *
	 *   @return void
	 */
	void SetPreferredRenditions(const char *renditionList);

	/**
	 *   @fn GetPreferredLanguages
	 *   @brief Get current preferred language list
	 *
	 *   @return const char* - current comma-delimited language list or NULL if not set
	 */
	 std::string GetPreferredLanguages();

	/**
	 *   @fn SetTuneEventConfig
	 *   @brief To set the vod-tune-event according to the player.
	 *
	 *   @param[in] tuneEventType preferred tune event type
	 */
	void SetTuneEventConfig(int tuneEventType);

	/**
	 *   @fn EnableVideoRectangle
	 *
	 *   @param[in] rectProperty video rectangle property
	 */
	void EnableVideoRectangle(bool rectProperty);

	/**
	 *   @fn SetRampDownLimit
	 *   @brief Set profile ramp down limit.
	 *   @return void
	 */
	void SetRampDownLimit(int limit);

	/**
	 * @fn GetRampDownLimit
	 * @brief Get profile ramp down limit.
	 * @return rampdownlimit config value
	 */
	int GetRampDownLimit(void);

	/**
	 * @fn SetInitRampdownLimit
	 * @brief Set Initial profile ramp down limit.
	 * @return void
	 */
	void SetInitRampdownLimit(int limit);

	/**
	 * @fn SetMinimumBitrate
	 * @brief Set minimum bitrate value.
	 * @return void
	 */
	void SetMinimumBitrate(BitsPerSecond bitrate);

	/**
	 * @fn GetMinimumBitrate
	 * @return Minimum bitrate value
	 *
	 */
	BitsPerSecond GetMinimumBitrate(void);

	/**
	 * @fn SetMaximumBitrate
	 * @brief Set maximum bitrate value.
	 * @return void
	 */
	void SetMaximumBitrate(BitsPerSecond bitrate);

	/**
	 * @fn GetMaximumBitrate
	 * @brief Get maximum bitrate value.
	 * @return Max bit rate value
	 */
	BitsPerSecond GetMaximumBitrate(void);

	/**
	 * @fn SetSegmentInjectFailCount
	 * @brief Set retry limit on Segment injection failure.
	 * @return void
	 */
	void SetSegmentInjectFailCount(int value);

	/**
	 * @fn SetSegmentDecryptFailCount
	 * @brief Set retry limit on Segment drm decryption failure.
	 * @return void
	 */
	void SetSegmentDecryptFailCount(int value);

	/**
	 * @fn SetInitialBufferDuration
	 * @brief Set initial buffer duration in seconds
	 * @return void
	 */
	void SetInitialBufferDuration(int durationSec);

	/**
	 * @fn GetInitialBufferDuration
	 * @brief Get initial buffer duration in seconds
	 *
	 * @return int - Initial Buffer Duration
	 */
	int GetInitialBufferDuration(void);

	/**
	 *   @fn SetNativeCCRendering
	 *   @brief Enable or disable AAMP-managed CC rendering.
	 *
	 *   When enable is true, AAMP takes ownership of the CC rendering lifecycle
	 *   via PlayerCCManager: initialization on first frame, trickplay muting,
	 *   parental control gating (SERVICE_PIN_LOCKED events), CEA-608/708 track
	 *   selection, and session teardown on stop.
	 *
	 *   When enable is false (the default), AAMP does not drive CC rendering
	 *   behaviour or policy decisions (e.g. trickplay muting, parental-control
	 *   integration, or CC-specific teardown). Internal components such as
	 *   PlayerCCManager may still be initialised but internally it will be
	 *   using PlayerFakeCCManager.
	 *
	 *   This is the correct setting for X1 platforms where XREReceiver controls
	 *   CC independently of AAMP. Enabling it on X1 would cause AAMP to overlap
	 *   with XREReceiver's CC management responsibilities.
	 *
	 *   Must be called before Tune() to take effect for a given session.
	 *
	 *   @param[in] enable - true for native CC rendering on
	 *   @return void
	 */
	void SetNativeCCRendering(bool enable);

	/**
	 *   @fn SetAudioTrack
	 *
	 *   @param[in] trackId - index of audio track in available track list
	 *   @return void
	 */
	void SetAudioTrack(int trackId);

	/**
	 *   @fn SetAudioOnlyPlayback
	 *
	 *   @param[in] audioOnlyPlayback - true if audio only playback
	 */
	void SetAudioOnlyPlayback(bool audioOnlyPlayback);

	/**
	 *   @fn GetAudioTrack
	 *
	 *   @return int - index of current audio track in available track list
	 */
	int GetAudioTrack();

	/**
	 *   @fn GetAudioTrackInfo
	 *
	 *   @return int - index of current audio track in available track list
	 */
	std::string GetAudioTrackInfo();

	/**
	 *   @fn GetTextTrackInfo
	 *
	 *   @return int - index of current audio track in available track list
	 */
	std::string GetTextTrackInfo();

	/**
	 *   @fn GetPreferredAudioProperties
	 *   @brief Get preferred audio properties
	 *
	 *   @return json string
	 */
	std::string GetPreferredAudioProperties();

	/**
	 *   @fn GetPreferredTextProperties
	 *   @brief Get preferred text properties
	 *
	 *   @return text preferred properties in json format
	 */
	std::string GetPreferredTextProperties();

	/**
	 *   @fn SetTextTrack
	 *
	 *   @param[in] trackId - index of text track in available track list
	 *   @param[in] ccData - subtitle data from application.
	 *   @return void
	 */
	void SetTextTrack(int trackId, char *ccData=NULL);

	/**
	 *   @fn GetTextTrack
	 *
	 *   @return int - index of current text track in available track list
	 */
	int GetTextTrack();

	/**
	 *   @fn SetCCStatus
	 *   @brief Set CC visibility on/off
	 *
	 *   @param[in] enabled - true for CC on, false otherwise
	 *   @return void
	 */
	void SetCCStatus(bool enabled);

	/**
	 *   @fn GetCCStatus
	 *   @brief Get CC visibility on/off
	 *
	 *   @return bool true (enabled) else false(disabled)
	 */
	bool GetCCStatus(void);

	/**
	 *   @fn SetTextStyle
	 *   @brief Set style options for text track rendering
	 *
	 *   @param[in] options - JSON formatted style options
	 *   @return void
	 */
	void SetTextStyle(const std::string &options);

	/**
	 *   @fn GetTextStyle
	 *   @brief Get style options for text track rendering
	 *
	 *   @return std::string - JSON formatted style options
	 */
	std::string GetTextStyle();
	/**
	 * @fn SetLanguageFormat
	 * @brief Set Language preferred Format
	 * @param[in] preferredFormat - one of \ref LangCodePreference
	 * @param[in] useRole - if enabled, the language in format <lang>-<role>
	 *                      if <role> attribute available in stream
	 *
	 * @return void
	 */
	void SetLanguageFormat(LangCodePreference preferredFormat, bool useRole = false);

	/**
	 *   @brief Set the session token for player
	 *
	 *   @param[in]string -  sessionToken
	 *   @return void
	 */
	void SetSessionToken(std::string sessionToken);

	/**
	 *   @fn SetMaxPlaylistCacheSize
	 *   @brief Set Maximum Cache Size for storing playlist
	 *   @param cacheSize size of cache to store
	 *   @return void
	 */
	void SetMaxPlaylistCacheSize(int cacheSize);

	/**
	 *   @fn EnableSeekableRange
	 *   @brief Enable seekable range values in progress event
	 *
	 *   @param[in] enabled - true if enabled
	 */
	void EnableSeekableRange(bool enabled);

	/**
	 *   @fn SetReportVideoPTS
	 *   @brief Enable video PTS reporting in progress event
	 *
	 *   @param[in] enabled - true if enabled
	 */
	void SetReportVideoPTS(bool enabled);

	/**
	 *   @fn SetDisable4K
	 *   @brief Disable 4K Support in player
	 *
	 *   @param[in] value - disabled if true
	 *   @return void
	 */
	void SetDisable4K(bool value);

	/**
	 *   @fn DisableContentRestrictions
	 *   @brief Disable Content Restrictions - unlock
	 *   @param[in] grace - seconds from current time, grace period, grace = -1 will allow an unlimited grace period
	 *   @param[in] time - seconds from current time,time till which the channel need to be kept unlocked
	 *   @param[in] eventChange - disable restriction handling till next program event boundary
	 *
	 *   @return void
	 */
	void DisableContentRestrictions(long grace, long time, bool eventChange);

	/**
	 *   @fn EnableContentRestrictions
	 *   @brief Enable Content Restrictions - lock
	 *   @return void
	 */
	void EnableContentRestrictions();

	/**
	 *   @fn AsyncStartStop
	 *   @brief Enable/Disable async operation
	 *
	 *   @return void
	 */
	void AsyncStartStop();

	/**
	 *   @fn PersistBitRateOverSeek
	 *   @brief Enable/disable configuration to persist ABR profile over seek/SAP
	 *
	 *   @param[in] value - To enable/disable configuration
	 *   @return void
	 */
	void PersistBitRateOverSeek(bool value);

	/**
	 *   @fn GetAvailableThumbnailTracks
	 *   @brief To get the available bitrates for thumbnails.
	 *
	 *   @return bitrate of thumbnail track.
	 */
	std::string GetAvailableThumbnailTracks(void);

	/**
	 *   @fn SetThumbnailTrack
	 *
	 *   @param[in] thumbIndex preferred bitrate for thumbnail profile
	 */
	bool SetThumbnailTrack(int thumbIndex);

	/**
	 *   @fn GetThumbnails
	 *   @brief To get preferred thumbnails for the duration.
	 *
	 *   @param[in] tStart range start for thumbnails
	 *   @param[in] tEnd range end for thumbnails
	 */
	std::string GetThumbnails(double tStart, double tEnd);

	/**
	 *   @fn SetPausedBehavior
	 *   @brief To set preferred paused state behavior
	 *
	 *   @param[in]  behavior paused behavior
	 */
	void SetPausedBehavior(int behavior);

	/**
	 * @fn InitAAMPConfig
	 * @brief InitAAMPConfig - Initialize the media player session with configuration
	 *
	 * @param[in] jsonStr - Configuration string (JSON format or "key=value" format)
	 *
	 * @return true if configuration was processed successfully, false otherwise
	 *
	 * @note Automatically detects JSON vs simple config string format:
	 *       - JSON object/array: {"networkTimeout": 10.0} or [...]
	 *       - Config string: "networkTimeout=10.0" or "abr=true"
	 *       - Bare values (numbers, strings) are treated as config strings
	 *
	 * Detection logic:
	 *   - Strings starting with '{' or '[' are parsed as JSON
	 *   - All other strings are processed as config strings
	 *
	 * Examples:
	 *   player->InitAAMPConfig("{\"networkTimeout\": 10.0}");  // JSON format
	 *   player->InitAAMPConfig("networkTimeout=10.0");         // Config string format
	 *   player->InitAAMPConfig("abr=true");                    // Boolean config
	 *   player->InitAAMPConfig("userAgent=CustomAgent/1.0");   // String config
	 *   player->InitAAMPConfig("12345");                       // Treated as config string, not JSON
	 */
	bool InitAAMPConfig(const char *jsonStr);

	/**
	 * @fn GetAAMPConfig
	 * @brief GetAAMPConfig - GetAamp Config as JSON string
	 */
	std::string GetAAMPConfig();

	/**
	 *   @fn SetUseAbsoluteTimeline
	 *   @brief To set UseAbsoluteTimeline for DASH
	 *
	 *   @param[in] configState bool enable/disable configuration
	 */
	void SetUseAbsoluteTimeline(bool configState);

	/**
	 *   @brief Enable async operation and initialize resources
	 *
	 *   @return void
	 */
	void EnableAsyncOperation();

	/**
	 *   @fn SetRepairIframes
	 *   @brief To set the repairIframes flag
	 *
	 *   @param[in] configState bool enable/disable configuration
	 */
	void SetRepairIframes(bool configState);

	/**
	 *   @fn SetLicenseCustomData
	 *
	 *   @param[in]  customData - custom data string to be passed to the license server.
	 *   @return void
	 */
	void SetLicenseCustomData(const char *customData);

	/**
	 *   @brief To set default timeout for Dynamic ContentProtectionDataUpdate on Key Rotation.
	 *
	 *   @param[in] preferred timeout value in seconds
	 */
	void SetContentProtectionDataUpdateTimeout(int timeout);

	/**
	 * @fn ProcessContentProtectionDataConfig
	 *
	 * @param jsonbuffer Received DRM config for content protection data update event
	 */
	void ProcessContentProtectionDataConfig(const char *jsonbuffer);

	/**
	 * @fn EnableDynamicDRMConfigSupport
	 * @brief To set Dynamic DRM feature by Application
	 *
	 * @param[in] Enable/Disable Dynamic DRM config feature
	 */
	void SetRuntimeDRMConfigSupport(bool DynamicDRMSupported);

	/**
	 * @fn IsOOBCCRenderingSupported
	 *
	 * @return bool, True if Out of Band Closed caption/subtitle rendering supported
	 */
	bool IsOOBCCRenderingSupported();

	/**
	 *   @fn GetPlaybackStats
	 *   @brief Get playback statistics formated for partner apps
		 *
   	 *   @return json string representing the stats
  	 */
	std::string GetPlaybackStats();

	/**
	 *   @fn GetVideoPlaybackQuality
	 *
	 *   @return json string with video playback quality
	 */
	std::string GetVideoPlaybackQuality(void);

	/**
	 *  @brief Returns the session ID from the internal player, if present, or an empty string, if not.
	 */
	std::string GetSessionId() const;

	/**
	* @fn updateManifest
	*
	* @param Processed manifest data  from app
	*/
	void updateManifest(const char *manifestData);

protected:
		/**
		 *   @fn TuneInternal
		 *   @brief Tune to a URL.
		 *
		 *   @param  mainManifestUrl - HTTP/HTTPS url to be played.
		 *   @param[in] autoPlay - Start playback immediately or not
		 *   @param  contentType - content Type.
		 */
	void TuneInternal(const char *mainManifestUrl,
						bool autoPlay,
						const char *contentType,
						bool bFirstAttempt,
						bool bFinalAttempt,
						const char *traceUUID,
						bool audioDecoderStreamSync,
						const char *refreshManifestUrl = NULL,
						int mpdStitchingMode = 0,
						std::string sid = {},
						const char *manifestData = NULL );
	/**
		 *   @fn SetRateInternal
		 *   @brief Set playback rate - Internal function
		 *
		 *   @param  rate - Rate of playback.
		 *   @param  overshootcorrection - overshoot correction in milliseconds.
		 */
	void SetRateInternal(float rate,int overshootcorrection);
	/**
		 *   @fn PauseAtInternal
		 *   @brief Set PauseAt position - Internal function
		 *
		 *   @param[in]  secondsRelativeToTuneTime - Relative position from first tune command.
		 */
	void PauseAtInternal(double secondsRelativeToTuneTime);
	/**
		 *   @fn SeekInternal
		 *   @brief Seek to a time - Internal function
		 *
		 *   @param  secondsRelativeToTuneTime - Seek position for VOD,
		 *           relative position from first tune command.
		 *   @param  keepPaused - set true if want to keep paused state after seek
		 */

	void SeekInternal(double secondsRelativeToTuneTime, bool keepPaused);
	/**
	 *   @fn SetAudioTrackInternal
	 *   @brief Set audio track by audio parameters like language , rendition, codec etc..
	 *   @param[in] language, rendition, codec, channel
	 *   @return void
	 */
	void SetAudioTrackInternal(std::string language,  std::string rendition, std::string codec,  std::string type, unsigned int channel, std::string label);
	/**
	 *   @fn SetTextTrackInternal
	 *   @brief Set text track by Id
	 *   @param[in] trackId
	 *   @param[in] data
	 *   @return void
	 */
	void SetTextTrackInternal(int trackId, char *data);
	
private:

	/**
	 *   @fn StopInternal
	 *   @brief Stop playback and release resources.
	 *
	 *   @param[in]  sendStateChangeEvent - true if state change events need to be sent for Stop operation
	 *   @param[in]  forceCleanup - true to force DRM handle cleanup for Deep Sleep scenarios
	 *   @return void
	 */
	void StopInternal(bool sendStateChangeEvent, bool forceCleanup);

	static std::mutex mPrvAampMtx;      /**< Mutex to protect aamp instance in GetState() */
	bool mAsyncRunning;                 /**< Flag denotes if async mode is on or not */
	bool mAsyncTuneEnabled;		    /**< Flag indicating async tune status */
	AampScheduler mScheduler;
};

#endif // MAINAAMP_H
