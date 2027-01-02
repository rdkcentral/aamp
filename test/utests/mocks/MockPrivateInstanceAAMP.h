/*
* If not stated otherwise in this file or this component's license file the
* following copyright and licenses apply:
*
* Copyright 2022 RDK Management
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

#ifndef AAMP_MOCK_AAMP_PRIV_AAMP_H
#define AAMP_MOCK_AAMP_PRIV_AAMP_H

#include <gmock/gmock.h>
#include <memory>
#include "priv_aamp.h"

class MockPrivateInstanceAAMP
{
public:
	MockPrivateInstanceAAMP()
	{
		// Another player instance is assumed to be alive, so a destroyed player never releases the global state.
		ON_CALL(*this, IsActiveInstancePresent()).WillByDefault(::testing::Return(true));
	}

    MOCK_METHOD(double, RecalculatePTS, (AampMediaType mediaType, const void *ptr, size_t len));
    
	MOCK_METHOD(void, Stop, (bool sendStateChangeEvent));

	MOCK_METHOD(bool, IsActiveInstancePresent, ());

	MOCK_METHOD(void, StartPausePositionMonitoring, (long long pausePositionMilliseconds));

	MOCK_METHOD(void, StopPausePositionMonitoring, (std::string reason));

	MOCK_METHOD(AAMPPlayerState, GetState, ());

	MOCK_METHOD(void, SetState, (AAMPPlayerState state, bool sendStateChangeEvent));

	MOCK_METHOD(bool, GetFile, (std::string remoteUrl, AampMediaType mediaType, std::vector<uint8_t> &buffer, std::string& effectiveUrl,
				int& http_error, double *downloadTime, const char *range, unsigned int curlInstance,
				bool resetBuffer, BitsPerSecond *bitrate, int * fogError,
				double fragmentDurationSeconds, ProfilerBucketType bucketType, int maxInitDownloadTimeMS, bool synthesizeIframeAbort));
	MOCK_METHOD(void, SetStreamFormat, (StreamOutputFormat videoFormat, StreamOutputFormat audioFormat));

	MOCK_METHOD(std::string, GetAvailableAudioTracks, (bool allTrack));
	MOCK_METHOD(int,GetAudioTrack,());
	MOCK_METHOD(void, SendErrorEvent, (AAMPTuneFailure, const char *, bool, int32_t, int32_t, int32_t, const std::string &));
	MOCK_METHOD(void, SendDownloadErrorEvent, (AAMPTuneFailure, long));
	MOCK_METHOD(void, SendStalledErrorEvent, ());
	MOCK_METHOD(void, ScheduleRetune, (PlaybackErrorType errorType, AampMediaType trackType));
	MOCK_METHOD(void, SendStreamTransfer, (AampMediaType, std::vector<uint8_t>&, double, double, double, double, bool, bool));
	MOCK_METHOD(void, SendStreamTransfer, (AampMediaType, AampMediaSample&&, bool));
	MOCK_METHOD(void, SetStreamCaps, (AampMediaType, MediaCodecInfo&&));
	MOCK_METHOD(void, QueueProtectionEvent, (AampMediaType, const std::vector<MediaProtectionInfo>&));
	MOCK_METHOD(void, FlushStreamSink, (double position, double rate));
	MOCK_METHOD(void, SetTrackEncrypted, (AampMediaType, bool));
	MOCK_METHOD(MediaCodecInfo, GetMediaCodecInfo, (AampMediaType));
	MOCK_METHOD(bool, SendStreamCopy, (AampMediaType mediaType, const std::vector<uint8_t>& buffer, double fpts, double fdts, double fDuration));
	MOCK_METHOD(bool, SendStreamCopy, (AampMediaType mediaType, const void *ptr, size_t len, double fpts, double fdts, double fDuration));
	MOCK_METHOD(MediaFormat,GetMediaFormatTypeEnum,());
	MOCK_METHOD(long long, GetPositionMs, ());
	MOCK_METHOD(long long, GetPositionMilliseconds, ());
	MOCK_METHOD(int, ScheduleAsyncTask, (IdleTask task, void *arg, std::string taskName));
	MOCK_METHOD(bool, RemoveAsyncTask, (int taskId));
	MOCK_METHOD(const std::string &, GetSessionId, ());
	MOCK_METHOD(std::shared_ptr<TSB::Store>, GetTSBStore, (const TSB::Store::Config& config, TSB::LogFunction logger, TSB::LogLevel level));
	MOCK_METHOD(void, NotifyFirstFrameReceived, (unsigned long ccDecoderHandle));
	MOCK_METHOD(void, NotifyFirstVideoFrameDisplayed, ());
	MOCK_METHOD(void, FoundEventBreak, (const std::string &adBreakId, uint64_t startMS, EventBreakInfo brInfo));
	MOCK_METHOD(void, SaveNewTimedMetadata, (long long timeMS, const char* id, double durationMS));
	MOCK_METHOD(void, SaveTimedMetadata, (long long timeMS, const char* szName, const char* id, double durationMS));
	MOCK_METHOD(bool, DownloadsAreEnabled, ());
	MOCK_METHOD(void, SendAdResolvedEvent, (const std::string &adId, bool status, uint64_t startMS, uint64_t durationMs, AAMPCDAIError errorCode));
	MOCK_METHOD(uint32_t, GetAudTimeScale, ());
	MOCK_METHOD(uint32_t, GetVidTimeScale, ());
	MOCK_METHOD(void, SetVidTimeScale, (uint32_t));
	MOCK_METHOD(void, SetAudTimeScale, (uint32_t));
	MOCK_METHOD(void, SetSubTimeScale, (uint32_t));
	MOCK_METHOD(void, ProcessID3Metadata, (const std::vector<uint8_t>& segment, AampMediaType type, uint64_t timeStampOffset));
	MOCK_METHOD(void, SetPauseOnStartPlayback, (bool enable));
	MOCK_METHOD(bool, isDecryptClearSamplesRequired, ());
	MOCK_METHOD(long long, DurationFromStartOfPlaybackMs, ());
	MOCK_METHOD(bool, IsLocalAAMPTsbInjection, ());
	MOCK_METHOD(void, UpdateLocalAAMPTsbInjection, ());
	MOCK_METHOD(void, StopDownloads, ());
	MOCK_METHOD(void, ResumeDownloads, ());
	MOCK_METHOD(void, DisableDownloads, ());
	MOCK_METHOD(void, ApplyPausedDownloadPolicy, ());
	MOCK_METHOD(void, TuneHelper, (TuneType tuneType, bool seekWhilePaused));
	MOCK_METHOD(AampTSBSessionManager*, GetTSBSessionManager, ());
	MOCK_METHOD(void, NotifyOnEnteringLive, ());
	MOCK_METHOD(void, SendAdPlacementEvent, (AAMPEventType, const std::string &, uint32_t, uint64_t, uint32_t, uint32_t, bool, long));
	MOCK_METHOD(void, SendAdReservationEvent, (AAMPEventType, const std::string &, uint64_t, uint64_t, bool, const std::string &));
	MOCK_METHOD(void, CalculateTrickModePositionEOS, ());
	MOCK_METHOD(void, BlockUntilGstreamerWantsData, (void(*cb)(void), int , int ));
	MOCK_METHOD(void, WaitForDiscontinuityProcessToComplete, ());
	MOCK_METHOD(double, GetLivePlayPosition, ());
	MOCK_METHOD(bool, GetLLDashChunkMode, ());
	MOCK_METHOD(void, SetLLDashChunkMode, (bool enable));
	MOCK_METHOD(void, NotifySpeedChanged, (float rate, bool changeState));
	MOCK_METHOD(bool, RejectUnsupportedTrickplayRate, (float requestedRate));
	MOCK_METHOD(bool, ArmDeferredSpeedChangedEvent, (bool defer));
	MOCK_METHOD(void, NotifySpeedChangedDeferred, (float rate, bool changeState));
	MOCK_METHOD(bool, PausePipeline, (bool pause, bool forceStopPreBuffering));
	MOCK_METHOD(void, NotifyFirstBufferProcessed, (const std::string& videoRectangle));
	MOCK_METHOD(bool, SetStateBufferingIfRequired, ());
	MOCK_METHOD(bool, CancelPauseOnFirstVideoFrame, ());
	MOCK_METHOD(bool, RearmPauseOnFirstVideoFrame, ());
	MOCK_METHOD(void, ApplySpeedChangeEffects, (float rate));
	MOCK_METHOD(void, SetVideoMute, (bool muted));
	MOCK_METHOD(void, SetCCStatusSetByApp, ());
	MOCK_METHOD(bool, IsAtLivePoint, ());
	MOCK_METHOD(bool, IsLiveStream, ());
	MOCK_METHOD(bool, TrackDownloadsAreEnabled, (AampMediaType type));
	MOCK_METHOD(bool, WillFlushOnDiscontinuity, ());
	MOCK_METHOD(bool, ReconfigureForElementaryStreamUpdate, ());
	MOCK_METHOD(void, CompleteDiscontinuityDataDeliverForPTSRestamp, (AampMediaType type));
	MOCK_METHOD(long, GetCurrentLatencyMs, ());
	MOCK_METHOD(double, GetBufferedDurationSecs, ());
	MOCK_METHOD(double, GetVideoBufferedDurationSecs, ());
	MOCK_METHOD(double, GetAudioBufferedDurationSecs, ());
	MOCK_METHOD(bool, IsAdPlaying, ());
	MOCK_METHOD(bool, IsLatencyExceedingTrickplayThreshold, (), (const));
	MOCK_METHOD(void, EnableLatencyMonitor, (bool enabled));
	MOCK_METHOD(bool, IsLatencyMonitorEnabled, (), (const));
	MOCK_METHOD(void, UpdateVideoEndMetrics, (double adjustedRate));
	MOCK_METHOD(void, UpdateVideoEndMetrics, (AampMediaType mediaType, BitsPerSecond bitrate, int curlOrHTTPCode, const std::string& strUrl, double duration, double curlDownloadTime));
	MOCK_METHOD(void, NotifyReservationComplete, (const std::string& reservationId));
	MOCK_METHOD(void, LoadIDX, (ProfilerBucketType bucketType, std::string fragmentUrl, std::string& effectiveUrl, std::vector<uint8_t>& fragment, unsigned int curlInstance, const char *range, int& http_code, double *downloadTime, AampMediaType mediaType, int *fogError));
	MOCK_METHOD(void, UpdateUseSinglePipeline, ());
	MOCK_METHOD(void, ResumeTrackDownloads, (AampMediaType type));
	MOCK_METHOD(void, StopTrackDownloads, (AampMediaType type));
	MOCK_METHOD(void, NotifySinkBufferFull, (AampMediaType type));
	MOCK_METHOD(bool, HandleManifestRefreshFailureOnBuffering, ());
};

extern std::shared_ptr<MockPrivateInstanceAAMP> g_mockPrivateInstanceAAMP;

#endif /* AAMP_MOCK_AAMP_PRIV_AAMP_H */
