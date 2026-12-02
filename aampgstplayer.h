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
 * @file aampgstplayer.h
 * @brief Gstreamer based player for AAMP
 */

#ifndef AAMPGSTPLAYER_H
#define AAMPGSTPLAYER_H

#include "priv_aamp.h"
#include "ID3Metadata.hpp"

#include <stddef.h>
#include <functional>
#include <gst/gst.h>
#include "InterfacePlayerRDK.h"

/**
 * @struct AAMPGstPlayerPriv
 * @brief forward declaration of AAMPGstPlayerPriv
 */
struct AAMPGstPlayerPriv;

/**
 *
*/
class SegmentInfo_t;

/**
 * @struct TaskControlData
 * @brief data for scheduling and handling asynchronous tasks
 */
struct TaskControlData
{
	guint       taskID;
	bool        taskIsPending;
	std::string taskName;
	TaskControlData(const char* taskIdent) : taskID(0), taskIsPending(false), taskName(taskIdent ? taskIdent : "undefined") {};
};

/**
 * @brief Function pointer for the idle task
 * @param[in] arg - Arguments
 * @return Idle task status
 */
typedef int (*BackgroundTask)(void *arg);

/**
 * @struct BufferControlData
 * @brief data needed for buffer control purposes
 */
struct BufferControlData
{
	bool StreamReady = false;
	double ElapsedSeconds = 0;
	bool GstWaitingForData = false;
};

/**
 *@enum TaskType
 *@brief Enum for task type
 */
enum TaskType {
	FIRST_PROGRESS_CALLBACK,
	FIRST_VIDEO_FRAME_DISPLAYED
};

/**
 * @class AAMPGstPlayer
 * @brief Class declaration of Gstreamer based player
 */
class AAMPGstPlayer : public StreamSink
{
private:
	/**
	 * @fn SendHelper
	 * @param[in] mediaType stream type
	 * @param[in] sample media sample. Ownership is transferred
	 * @param[in] initFragment flag for buffer type (init, data)
	 * @param[in] discontinuity flag for discontinuity
	 */
	bool SendHelper(AampMediaType mediaType, MediaSample&& sample, bool initFragment = false, bool discontinuity = false);

public:
	class PrivateInstanceAAMP *aamp;
	class PrivateInstanceAAMP *mEncryptedAamp;
	int mEncryptedAampId;
	InterfacePlayerRDK* playerInterface;
	/**
		 * @fn Configure
		 * @param[in] codecInfo Stream codec information
		 * @param[in] bESChangeStatus flag to indicate if the audio type changed in mid stream
		 * @param[in] setReadyAfterPipelineCreation True/False for pipeline is created
		 */
	void Configure(StreamCodecInfo&& codecInfo, bool bESChangeStatus, bool setReadyAfterPipelineCreation=false) override;
	/**
		 * @fn SendCopy
		 * @param[in] mediaType stream type
		 * @param[in] buffer buffer data (moved, zero-copy)
		 * @param[in] fpts PTS of buffer (in sec)
		 * @param[in] fdts DTS of buffer (in sec)
		 * @param[in] fDuration duration of buffer (in sec)
		 */
	bool SendCopy(AampMediaType mediaType, std::vector<uint8_t>&& buffer, double fpts, double fdts, double fDuration) override;
	/**
		 * @fn SendTransfer
		 * @param[in] mediaType stream type
		 * @param[in] buffer buffer data (moved, zero-copy)
		 * @param[in] fpts PTS of buffer (in sec)
		 * @param[in] fdts DTS of buffer (in sec)
		 * @param[in] fDuration duration of buffer (in sec)
		 * @param[in] fragmentPTSoffset PTS offset
		 * @param[in] initFragment flag for buffer type (init, data)
		 * @param[in] discontinuity flag for discontinuity
		 */
	bool SendTransfer(AampMediaType mediaType, std::vector<uint8_t>&& buffer, double fpts, double fdts, double fDuration, double fragmentPTSoffset, bool initFragment = false, bool discontinuity = false) override;

	/**
	 * @fn SendSample
	 * @param[in] mediaType stream type
	 * @param[in] sample media sample
	 */
	bool SendSample(AampMediaType mediaType, AampMediaSample&& sample, bool morePending = false) override;


	/**
		 * @fn PipelineConfiguredForMedia
		 * @param[in] type stream type
		 */
	bool PipelineConfiguredForMedia(AampMediaType type) override;
	/**
		 * @fn EndOfStreamReached
		 * @param[in] type stream type
		 */
	void EndOfStreamReached(AampMediaType type) override;
	/**
		 * @fn Stream
		 */
	void Stream(void) override;

	/**
		 * @fn Stop
		 * @param[in] keepLastFrame denotes if last video frame should be kept
		 */
	void Stop(bool keepLastFrame) override;
	/**
		 * @fn Flush
		 * @param[in] position playback seek position
		 * @param[in] rate playback rate
		 * @param[in] shouldTearDown flag indicates if pipeline should be destroyed if in invalid state
		 * @param[in] positionIsAuthoritative true when position is the definitive resume position
		 */
	void Flush(double position, int rate, bool shouldTearDown, bool positionIsAuthoritative = false) override;
	/**
		 * @fn Pause
		 * @param[in] pause flag to pause/play the pipeline
		 * @param[in] forceStopPreBuffering - true for disabling buffer-in-progress
		 * @retval true if content successfully paused
		 */
	bool Pause(bool pause, bool forceStopPreBuffering) override;
	/**
		 * @fn GetPositionMilliseconds
		 * @retval playback position in MS
		 */
	long long GetPositionMilliseconds(void) override;
	/**
		 * @fn GetDurationMilliseconds
		 * @retval playback duration in MS
		 */
	long GetDurationMilliseconds(void) override;
	/**
		 * @fn GetVideoPTS
		 * @retval Video PTS value
		 */
	virtual long long GetVideoPTS(void) override;
	/**
		 * @fn SetVideoRectangle
		 * @param[in] x x co-ordinate of display rectangle
		 * @param[in] y y co-ordinate of display rectangle
		 * @param[in] w width of display rectangle
		 * @param[in] h height of display rectangle
		 */
	void SetVideoRectangle(int x, int y, int w, int h) override;
	/**
		 * @fn Discontinuity
		 * @param mediaType Media stream type
		 * @retval true if discontinuity processed
		 */
	bool Discontinuity( AampMediaType mediaType) override;
	/**
		 * @fn SetVideoZoom
		 * @param[in] zoom zoom setting to be set
		 */
	void SetVideoZoom(VideoZoomMode zoom) override;
	/**
		 * @fn ResetFirstFrame
		 */
	void ResetFirstFrame(void) override;
	/**
		 * @fn SetVideoMute
		 * @param[in] muted true to mute video otherwise false
		 */
	void SetVideoMute(bool muted) override;
	/**
		 * @fn SetAudioVolume
		 * @param[in] volume audio volume value (0-100)
		 */
	void SetAudioVolume(int volume) override;
	/**
		 * @fn SetSubtitleMute
		 * @param[in] muted true to mute subtitle otherwise false
		 */
	void SetSubtitleMute(bool mute) override;
	/**
		 * @fn SetSubtitlePtsOffset
		 * @param[in] pts_offset pts offset for subs
		 */
	void SetSubtitlePtsOffset(std::uint64_t pts_offset) override;
	/**
		 * @fn setVolumeOrMuteUnMute
		 * @note set privateContext->audioVolume before calling this function
		 */
	void setVolumeOrMuteUnMute(void);
	/**
		 * @fn IsCacheEmpty
		 * @param[in] mediaType stream type
		 * @retval true if cache empty
		 */
	bool IsCacheEmpty(AampMediaType mediaType) override;
	/**
		 * @fn ResetEOSSignalledFlag
		 */
	void ResetEOSSignalledFlag() override;
	/**
		 * @fn CheckForPTSChangeWithTimeout
		 *
		 * @param[in] timeout - to check if PTS hasn't changed within a time duration
		 */
	bool CheckForPTSChangeWithTimeout(long timeout) override;
	/**
		 * @fn NotifyFragmentCachingComplete
		 */
	void NotifyFragmentCachingComplete() override;
	/**
		 * @fn NotifyFragmentCachingOngoing
		 */
	void NotifyFragmentCachingOngoing() override;
	/**
		 * @fn GetVideoSize
		 * @param[out] w width video width
		 * @param[out] h height video height
		 */
	void GetVideoSize(int &w, int &h) override;
	/**
		 * @fn QueueProtectionEvent
		 * @param[in] protSystemId keysystem to be used
		 * @param[in] ptr initData DRM initialization data
		 * @param[in] len initDataSize DRM initialization data size
		 * @param[in] type Media type
		 */
	void QueueProtectionEvent(const char *protSystemId, const void *ptr, size_t len, AampMediaType type) override;
	/**
		 * @fn ClearProtectionEvent
		 */
	void ClearProtectionEvent() override;
	/**
		 * @fn StopBuffering
		 *
		 * @param[in] forceStop - true to force end buffering
		 */
	void StopBuffering(bool forceStop) override;

	/**
	 * @fn SetPlayBackRate
	 * @param[in] rate playback rate
	 * @return true if playrate adjusted
	 */
	bool SetPlayBackRate ( double rate ) override;

	bool PipelineSetToReady; /**< To indicate the pipeline is set to ready forcefully */
	bool trickTeardown;		/**< To indicate that the tear down is initiated in trick play */
	struct AAMPGstPlayerPriv *privateContext;

	/**
	 * Constructor
	 *
	 * @param[in] aamp Pointer to parent aamp instance
	 * @param[in] id3HandlerCallback Function to call to generate the JS event for in ID3 packet
	 */
	AAMPGstPlayer(PrivateInstanceAAMP *aamp, id3_callback_t id3HandlerCallback, std::function< void(const unsigned char *, int, int, int) > exportFrames = nullptr);
	AAMPGstPlayer(const AAMPGstPlayer&) = delete;
	AAMPGstPlayer& operator=(const AAMPGstPlayer&) = delete;
	/**
	* @fn ~AAMPGstPlayer
	*/
	~AAMPGstPlayer();
	/**
	 * @fn InitializeAAMPGstreamerPlugins
	 */
	static void InitializeAAMPGstreamerPlugins();
	/**
	 * @fn NotifyFirstFrame
	 * @param[in] type media type of the frame which is decoded, either audio or video.
	 */
	void NotifyFirstFrame(AampMediaType type);
	/**
	 	 *   @fn SignalTrickModeDiscontinuity
	 	 *   @return void
	 	 */
	void SignalTrickModeDiscontinuity() override;

	std::function< void(const unsigned char *, int, int, int) > cbExportYUVFrame;

		/**
	 	 * @fn SeekStreamSink
	 	 * @param position playback seek position
	 * @param rate play rate
	 	 */
	void SeekStreamSink(double position, double rate) override;

	/**
	 	 *   @fn GetVideoRectangle
		 *
	 	 */
	std::string GetVideoRectangle() override;

	/**
		* @brief Set the text style of the subtitle to the options passed
		* @fn SetTextStyle()
		* @param[in] options - reference to the Json string that contains the information
		* @return - true indicating successful operation in passing options to the parser
	 */
	bool SetTextStyle(const std::string &options) override;

	/**
	 * @fn GetVideoPlaybackQuality
	 * returns video playback quality data
	 */
	PlaybackQualityStruct* GetVideoPlaybackQuality(void) override;

	/**
	 * @fn FlushTrack
	 */
	void FlushTrack(AampMediaType mediaType,double pos) override;

	/**
	 * @fn ChangeAamp
	 * @brief Change the instance of PrivateInstanceAAMP that is using the gstreamer pipeline,
	 * when it is being used as a single pipeline shared among multiple instances of PrivateInstanceAAMP
   	 * @param[in] newAamp - pointer to new instance of PrivateInstanceAAMP
	 * @param[in] id3HandlerCallback - the id3 callback handle associated with this instance of PrivateInstanceAAMP
	 */
	void ChangeAamp(PrivateInstanceAAMP *newAamp, id3_callback_t id3HandlerCallback) override;

	/**
	 * @fn IsAssociatedAamp
	 * @brief Check if the specified player is associated with the pipeline
   	 * @param[in] aampInstance - pointer to new instance of PrivateInstanceAAMP
	 */
	bool IsAssociatedAamp(PrivateInstanceAAMP *aampInstance) override;

	/**
	 * @fn GetEncryptedAampId
	 * @brief Return encrypted player id
   	 * @return ID of encrypted player else -1
	 */
	const int GetEncryptedAampId(void) const override;

	/**
	 * @fn SetEncryptedAamp
   	 * @param[in] aamp - Pointer to the instance of PrivateInstanceAAMP that has the encrypted content
	 */
	void SetEncryptedAamp(PrivateInstanceAAMP *aamp) override;

	/**
	 * @fn SignalSubtitleClock
	 * @brief Signal the new clock to subtitle module
	 * @return - true indicating successful operation in sending the clock update
	 */
	bool SignalSubtitleClock( void ) override;

/**
	 * @fn GetBufferControlData
	 * @brief Gets the data needed for buffer control purposes
	 * @param[in] mediaType - Media stream type
	 * @param[out] data - Data needed for buffer control
	 */
	void GetBufferControlData(AampMediaType mediaType, BufferControlData &data) const;

	/**
	 * @fn SetPauseOnPlayback
	 * @brief Set to pause on next playback start
	 * @param[in] enable - Flag to set whether enabled
	 */
	void SetPauseOnStartPlayback(bool enable) override;
	void NotifyInjectorToPause() override;
	void NotifyInjectorToResume() override;
	void RegisterFirstFrameCallbacks();
	void NotifyFirstFrame(int mediatype, bool notifyFirstBuffer, bool initCC, bool &requireFirstVideoFrameDisplay, bool &audioOnly);
	void UnregisterBusCb();
	void UnregisterFirstFrameCallbacks();

	/**
	 * @brief Start the MonitorAV timer to report AV status
	 */
	void StartMonitorAvTimer();

	/**
	 * @brief Start the MonitorAV timer to report AV status
	 */
	void StopMonitorAvTimer();

	/**
	 * @brief Get the monitor AV interval in milliseconds
	 */
	int GetMonitorAVInterval() const { return mMonitorAVInterval; }

	/**
     * @brief Set stream capabilities based on codec info
     *
     * @param[in] type - Media type
     * @param[in] codecInfo - Codec information
     */
	void SetStreamCaps(AampMediaType type, MediaCodecInfo&& codecInfo) override;

private:
	/**
	 * @fn RecreatePipelineOnRialtoVideoCodecChange
	 * @brief With the Rialto GStreamer sink, fully stops the pipeline when the video codec changes
	 *        between two known formats, so that the next ConfigurePipeline() creates a new
	 *        pipeline and a new RialtoServer session.
	 * @param[in] newVideoFormat video format about to be configured
	 * @return true if the pipeline was stopped
	 */
	bool RecreatePipelineOnRialtoVideoCodecChange(GstStreamOutputFormat newVideoFormat);

	std::mutex mBufferingLock;
	GstStreamOutputFormat mConfiguredVideoFormat; /**< Video format of the last Configure(), GST_FORMAT_INVALID after Stop() */
	id3_callback_t m_ID3MetadataHandler; /**< Function to call to generate the JS event for in ID3 packet */
	guint monitorAvTimerId; /**< Timer ID for monitoring AV events */
	int mMonitorAVInterval; /**< Interval in milliseconds for monitoring AV events */

public:
	AampLogManager *mLogObj;
	InterfacePlayerRDK *playerInstance ;
};

#endif // AAMPGSTPLAYER_H
