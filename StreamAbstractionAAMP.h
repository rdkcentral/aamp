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
 * @file StreamAbstractionAAMP.h
 * @brief Base classes of HLS/MPD collectors. Implements common caching/injection logic.
 */

#ifndef STREAMABSTRACTIONAAMP_H
#define STREAMABSTRACTIONAAMP_H

#include "priv_aamp.h"
#include "AampJsonObject.h"
#include "mediaprocessor.h"
#include "AdManagerBase.h"
#include <map>
#include <iterator>
#include <vector>
#include <array>
#include <condition_variable>
#include <atomic>

#include <glib.h>
#include "subtitleParser.h"
#include <CMCDHeaders.h>
#include <AudioCMCDHeaders.h>
#include <VideoCMCDHeaders.h>
#include <ManifestCMCDHeaders.h>
#include <SubtitleCMCDHeaders.h>

#include "AampDRMLicPreFetcherInterface.h"
#include "AampTime.h"
#include "AampTimeBasedBufferManager.hpp"
#include "CachedFragment.h"

// Forward declaration to avoid including Underflow monitor header here
class AampUnderflowMonitor;

/**
 * @brief Media Track Types
 */
typedef enum
{ // note: MUST match first four enums of AampMediaType
	eTRACK_VIDEO,     /**< Video track */
	eTRACK_AUDIO,     /**< Audio track */
	eTRACK_SUBTITLE,  /**< Subtitle track */
} TrackType;

AampMediaType TrackTypeToMediaType( TrackType trackType );


/**
 * @brief Playlist Types
 */
typedef enum
{
	ePLAYLISTTYPE_UNDEFINED,    /**< Playlist type undefined */
	ePLAYLISTTYPE_EVENT,        /**< Playlist may grow via appended lines, but otherwise won't change */
	ePLAYLISTTYPE_VOD,          /**< Playlist will never change */
} PlaylistType;

/**
 * @brief Buffer health status
 */
enum BufferHealthStatus
{
	BUFFER_STATUS_GREEN,  /**< Healthy state, where buffering is close to being maxed out */
	BUFFER_STATUS_YELLOW, /**< Danger  state, where buffering is close to being exhausted */
	BUFFER_STATUS_RED     /**< Failed state, where buffers have run dry, and player experiences underrun/stalled video */
};

/**
 * @brief Media Discontinuity state
 */
typedef enum
{
	eDISCONTINUITY_FREE = 0,       /**< No Discontinuity */
	eDISCONTINUITY_IN_VIDEO = 1,   /**< Discontinuity in Video */
	eDISCONTINUITY_IN_AUDIO = 2,   /**< Discontinuity in audio */
	eDISCONTINUITY_IN_BOTH = 3     /**< Discontinuity in Both Audio and Video */
} MediaTrackDiscontinuityState;

class IsoBmffHelper;

/**
 * @brief Base Class for Media Track
 */
class MediaTrack
{
public:
	/**
	 * @fn MediaTrack
	 *
	 * @param[in] type - Media track type
	 * @param[in] aamp - Pointer to PrivateInstanceAAMP
	 * @param[in] name - Media track name
	 */
	MediaTrack(TrackType type, PrivateInstanceAAMP* aamp, const char* name);

	/**
	 * @fn ~MediaTrack
	 */
	virtual ~MediaTrack();

	/**
	* @brief MediaTrack Copy Constructor
	*/
	MediaTrack(const MediaTrack&) = delete;

	/**
	* @brief MediaTrack assignment operator overloading
	*/
	MediaTrack& operator=(const MediaTrack&) = delete;

	/**
	 * @fn StartInjectLoop
	 *
	 * @return void
	 */
	void StartInjectLoop();

	/**
	 * @fn StopInjectLoop
	 *
	 * @return void
	 */
	void StopInjectLoop();

	/**
	 * @fn StopPlaylistDownloaderThread
	 *
	 * @return void
	 */
	void StopPlaylistDownloaderThread();

	/**
	 * @fn StartPlaylistDownloaderThread
	 *
	 * @return void
	 */
	void StartPlaylistDownloaderThread();

	/**
	 * @fn AbortWaitForPlaylistDownload
	 *
	 * @return void
	 */
	void AbortWaitForPlaylistDownload();

	/**
	 * @fn AbortWaitForManifestUpdate
	 *
	 * @return void
	 */
	void AbortWaitForManifestUpdate();

	/**
	 * @fn GetManifestUpdateCounter
	 * @brief Returns the current manifest update counter.
	 *        Callers should snapshot this value BEFORE performing any
	 *        check or download work that leads to the decision to wait,
	 *        then pass it to WaitForManifestUpdate(snapshotCounter).
	 *        This closes the race window where AbortWaitForManifestUpdate()
	 *        fires between the caller's work and the wait call.
	 * @return Current counter value.
	 */
	uint32_t GetManifestUpdateCounter();

	/**
	 * @fn AbortWaitForCachedFragmentInjected
	 * @brief Releases every thread currently waiting in WaitForCachedFragmentInjected(), whoever the caller is.
	 *        A waiter released while the cache is still full returns false, so only call this when
	 *        stopping or tearing down. A thread that starts waiting after this call is not released;
	 *        pass a cancel flag to WaitForCachedFragmentInjected() to cover that case.
	 *
	 * @return void
	 */
	void AbortWaitForCachedFragmentInjected();

	/**
	 * @fn WaitForManifestUpdate
	 *
	 * @return void
	 */
	void WaitForManifestUpdate();

	/**
	 * @fn WaitForManifestUpdate
	 * @brief Overload that accepts a caller-supplied counter snapshot.
	 *        Blocks until the live counter differs from snapshotCounter.
	 *        If AbortWaitForManifestUpdate() already fired after the snapshot
	 *        was taken, the predicate is immediately true and no blocking
	 *        occurs — no lost-wakeup.
	 * @param[in] snapshotCounter Snapshot obtained from GetManifestUpdateCounter()
	 *            before the caller began its check or download work.
	 * @return void
	 */
	void WaitForManifestUpdate(uint32_t snapshotCounter);

	/**
	 * @fn PlaylistDownloader
	 *
	 * @return void
	 */
	void PlaylistDownloader();

	/**
	 * @fn WaitTimeBasedOnBufferAvailable
	 *
	 * @return minDelayBetweenPlaylistUpdates - wait time for playlist refresh
	 */
	int WaitTimeBasedOnBufferAvailable();

	/**
	 * @fn ProcessPlaylist
	 *
	 * @param[in] newPlaylist - newly downloaded playlist buffer
	 * @param[in] http_error - Download response code
	 *
	 * @return void
	 */
	virtual void ProcessPlaylist(std::vector<uint8_t>& newPlaylist, int http_error) = 0;
	/**
	 * @fn GetPlaylistUrl
	 *
	 * @return URL string
	 */
	virtual std::string& GetPlaylistUrl() = 0;

	/**
	 * @fn GetEffectivePlaylistUrl
	 *
	 * @return string - original playlist URL(redirected)
	 */
	virtual std::string& GetEffectivePlaylistUrl() = 0;

	/**
	 * @fn SetEffectivePlaylistUrl
	 *
	 * @param string - original playlist URL
	 */
	virtual void SetEffectivePlaylistUrl(std::string url) = 0;

	/**
	 * @fn GetLastPlaylistDownloadTime
	 *
	 * @return lastPlaylistDownloadTime
	 */
	virtual long long GetLastPlaylistDownloadTime() = 0;

	/**
	 * @fn GetMinUpdateDuration
	 *
	 * @return minimumUpdateDuration
	 */
	virtual long GetMinUpdateDuration() = 0;

	/**
	 * @fn GetDefaultDurationBetweenPlaylistUpdates
	 *
	 * @return maxIntervalBtwPlaylistUpdateMs
	 */
	virtual int GetDefaultDurationBetweenPlaylistUpdates() = 0;

	/**
	 * @fn SetLastPlaylistDownloadTime
	 *
	 * @param[in] time last playlist download time
	 * @return void
	 */
	virtual void SetLastPlaylistDownloadTime(long long time) = 0;

	/**
	 * @fn GetPlaylistMediaTypeFromTrack
	 *
	 * @param[in] type - track type
	 * @param[in] isIframe - Flag to indicate whether the track is iframe or not
	 *
	 * @return Mediatype
	 */
	AampMediaType GetPlaylistMediaTypeFromTrack(TrackType type, bool isIframe);

	/**
	 * @fn EnterTimedWaitForPlaylistRefresh
	 *
	 * @param[in] timeInMs timeout in milliseconds
	 * @return void
	 */
	void EnterTimedWaitForPlaylistRefresh(int timeInMs);

	/**
	 * @fn Enabled
	 * @retval true if enabled, false if disabled
	 */
	bool Enabled();

	/**
	 * @fn InjectFragment
	 *
	 * @return Success/Failure
	 */
	bool InjectFragment();

	/**
	 * @fn CheckForDiscontinuity
	 *
	 * @return true/false
	 */
	bool CheckForDiscontinuity(CachedFragment* cachedFragment, bool& fragmentDiscarded, bool& isDiscontinuity, bool &ret);

	/**
	 * @fn ProcessAndInjectFragment
	 *
	 * @return true/false
	 */
	void ProcessAndInjectFragment(CachedFragment *cachedFragment, bool fragmentDiscarded, bool isDiscontinuity, bool &ret);

	/**
	 * @brief Get total fragment injected duration
	 *
	 * @return Total duration in seconds
	 */
	virtual double GetTotalInjectedDuration();

	/**
 	* @brief update total fragment injected duration
	*
 	* @return void
	*/
	void UpdateInjectedDuration(double surplusDuration);

	/**
	 * @fn RunInjectLoop
	 *
	 * @return void
	 */
	void RunInjectLoop();

	/**
	 * @fn UpdateTSAfterFetchStats
	 * @brief Updates fetch statistics using a caller-supplied fragment.
	 * @param[in] cachedFragment - Fragment supplying duration and metadata
	 * @param[in] isInitSegment  - true for initialization segments
	 */
	void UpdateTSAfterFetchStats(CachedFragment* cachedFragment, bool isInitSegment);

	/**
	 * @fn UpdateTSAfterFetch
	 *
	 * @return void
	 */
	void UpdateTSAfterFetch();

	/**
	 * @fn WaitForFreeFragmentAvailable
	 * @param timeoutMs - timeout in milliseconds. -1 for infinite wait
	 * @retval true if fragment available, false on abort.
	 */
	bool WaitForFreeFragmentAvailable( int timeoutMs = -1);

	/**
	 * @fn WaitForCachedFragmentInjected
	 * @param timeoutMs - timeout in milliseconds. -1 for infinite wait
	 * @param cancel - optional flag, checked under the track lock before and on each wake-up. Setting it does not
	 *                 wake a waiter by itself: set it, then call AbortWaitForCachedFragmentInjected(). The wait
	 *                 then ends whether it started before or after the abort.
	 * @param minFreeFragments - number of free cache slots to wait for
	 * @retval true if at least minFreeFragments slots are free, false on abort or timeout.
	 */
	bool WaitForCachedFragmentInjected(int timeoutMs = -1, const std::atomic<bool> *cancel = nullptr, uint32_t minFreeFragments = 1);

	/**
	 * @fn AbortWaitForCachedAndFreeFragment
	 *
	 * @param[in] immediate - Forced or lazy abort as in a seek/ stop
	 * @return void
	 */
	void AbortWaitForCachedAndFreeFragment(bool immediate);
	/**
	 * @brief Notifies profile changes to subclasses
	 *
	 * @return void
	 */
	virtual void ABRProfileChanged(void) = 0;

	/**
	 * @brief Function to update skip duration on PTS restamp
	 *
	 * @param position point to which fragment need to be skipped
	 * @param duration fragment duration to be skipped
	 * @return void
	 */
	virtual void updateSkipPoint(double position, double duration ) = 0 ;

	 /**
	 * @fn setDiscontinuityState
	 *
	 * @param isDiscontinuity - true if discontinuity false otherwise
	 * @return void
	 */
	virtual void setDiscontinuityState(bool isDiscontinuity) = 0;

	/**
	 * @fn abortWaitForVideoPTS
	 * @return void
	 */
	virtual void abortWaitForVideoPTS() = 0;

	/**
	 * @fn resetPTSOnAudioSwitch
	 * @return void
	 */
	virtual void resetPTSOnAudioSwitch(CachedFragment* cachedFragment = nullptr) {};

	/**
	 *   @brief Function to get the buffer duration
	 *
	 *   @return buffer value
	 */
	virtual double GetBufferedDuration (void) = 0;

	/**
	 *   @brief Get the absolute end position of the last downloaded fragment
	 *          (position + duration). Overridden by tracks that track download
	 *          progress; base implementation returns 0.
	 *
	 *   @return last downloaded fragment end position in seconds
	 */
	virtual double GetLastDownloadedPosition (void) { return 0.0; }

	/**
	 *   @brief Get the manifest-declared timescale for this track (e.g. DASH
	 *          SegmentTemplate\@timescale), used by demuxers as a fallback when
	 *          a track has no init segment to establish a timescale from.
	 *          Overridden by tracks that expose manifest timing info; base
	 *          implementation returns 0 (no manifest timescale available).
	 *
	 *   @return manifest-declared timescale, or 0 if not applicable/known
	 */
	virtual uint32_t GetManifestTimeScale (void) const { return 0; }

	/**
	 * @fn GetFetchBuffer
	 * @param[in] initialize true to initialize the fragment slot
	 * @retval Pointer to the next fragment fetch slot.
	 */
	CachedFragment *GetFetchBuffer(bool initialize);

	/**
	 * @brief Check if the fragment cache buffer is full
	 * @return true if the fragment cache buffer is full, false otherwise
	 */
	bool IsFragmentCacheFull();

	/**
	 * @fn SetCurrentBandWidth
	 *
	 * @param[in] bandwidthBps - Bandwidth in bps
	 * @return void
	 */
	void SetCurrentBandWidth(BitsPerSecond bandwidthBps);

	/**
	 * @fn GetProfileIndexForBW
	 * @param mTsbBandwidth - bandwidth to identify profile index from list
	 * @retval profile index of the current bandwidth
	 */
	int GetProfileIndexForBW(BitsPerSecond mTsbBandwidth);

	/**
	 * @fn GetCurrentBandWidth
	 *
	 * @return Bandwidth in bps
	 */
	BitsPerSecond GetCurrentBandWidth();

	/**
	 * @brief Get total duration of fetched fragments
	 *
	 * @return Total duration in seconds
	 */
	double GetTotalFetchedDuration();

	/**
	 * @brief Check if discontinuity is being processed
	 *
	 * @return true if discontinuity is being processed
	 */
	bool IsDiscontinuityProcessed() { return discontinuityProcessed; }

	/**
	 * @brief Check whether PTS re-stamping should be applied for this track.
	 *
	 * @return true if PTS re-stamping is required for this track
	 */
	bool IsPTSRestampEnabled() const;

	bool isFragmentInjectorThreadStarted();
	bool isPlaylistDownloaderThreadStarted();
	void MonitorBufferHealth();

	/**
	 * @brief Stop and join the buffer monitor thread
	 *
	 */
	void StopBufferMonitor();
	/**
	 * @brief Signal the clock to subtitle module
	 */
	void UpdateSubtitleClockTask();

	void ScheduleBufferHealthMonitor();

	/**
	 * @fn GetBufferStatus
	 *
	 * @return BufferHealthStatus
	 */
	BufferHealthStatus GetBufferStatus();

	/**
	 * @brief Get buffer health status
	 *
	 * @return current buffer health status
	 */
	BufferHealthStatus GetBufferHealthStatus() { return bufferStatus; };

	/**
	 * @fn AbortWaitForCachedFragment
	 *
	 * @return void
	 */
	void AbortWaitForCachedFragment();

	/**
	 * @brief Check whether track data injection is aborted
	 *
	 * @return true if injection is aborted, false otherwise
	 */
	bool IsInjectionAborted() { return (abort || abortInject); }

	/**
	 * @brief Set local TSB injection flag
	 */
	void SetLocalTSBInjection(bool value);

	/**
	 * @brief Is injection from local AAMP TSB
	 *
	 * @return true if injection is from local AAMP TSB, false otherwise
	 */
	bool IsLocalTSBInjection();

	/**
	 * @brief Returns if the end of track reached.
	 */
	virtual bool IsAtEndOfTrack() { return eosReached;}

	/**
	 * @fn CheckForFutureDiscontinuity
	 *
	 * @param[out] cacheDuration - cached fragment duration in seconds
	 * @return bool - true if discontinuity present, false otherwise
	 */
	bool CheckForFutureDiscontinuity(double &cacheDuration);

	/**
	 * @fn OnSinkBufferFull
	 *
	 * @return void
	 */
	void OnSinkBufferFull();

	/**
	 * @fn CompleteInitialCachingIfTargetMet
	 * @brief Mark initial fragment caching complete if the duration already
	 *        cached meets the target.
	 * @param[in] minInitialCacheSeconds - target cached duration in seconds
	 * @return bool - true if caching is complete, false if more is needed
	 */
	bool CompleteInitialCachingIfTargetMet(int minInitialCacheSeconds);

	/**
	 * @fn FlushFetchedFragments
	 * @return void
 	 */
	void FlushFetchedFragments();

	/**
	 * @fn FlushFragments
	 * @return void
	 */
	void FlushFragments();

	/**
	 * @fn FlushFragmentsLocked
	 * @brief Same as FlushFragments(), but the caller must already hold the track mutex
	 * @return void
	 */
	void FlushFragmentsLocked();

	/**
	 * @brief API to wait thread until the fragment cached after audio reconfiguration
	 */
	void WaitForCachedAudioFragmentAvailable(void);
	/**
	 * @brief API to wait thread until the fragment cached after subtitle reconfiguration
	 */
	void WaitForCachedSubtitleFragmentAvailable(void);

	/**
	 * @brief To Load New Audio on seamless audio switch
	 */
	void LoadNewAudio(bool val);
	/**
	 * @brief To Load New subtitle on seamless subtitle switch
	 */
	void LoadNewSubtitle(bool val);
	/**
	 * @brief To set Track's Fetch and Inject duration after playlist update
	 */
	void OffsetTrackParams(double deltaFetchedDuration, double deltaInjectedDuration, int deltaFragmentsDownloaded);

	/**
	 *  @brief SignalIfEOSReached - Signal end-of-stream to pipeline if injector at EOS
	 *
	 * @return bool
	 */
	bool SignalIfEOSReached();

	/**
	 * @brief GetCachedFragmentSize - Getter for fragment cache active window size
	 *
	 * @return size_t
	 */
	std::size_t GetCachedFragmentSize() { return mCachedFragmentSize; }

	/**
	 * @brief SetCachedFragmentSize - Setter for fragment cache active window size
	 *
	 * @param[in] size Active window size (must be > 0 and <= MAX_CACHED_FRAGMENTS_PER_TRACK)
	 */
	void SetCachedFragmentSize(size_t size);

	void SourceFormat(StreamOutputFormat fmt) { mSourceFormat = fmt; }

	/**
	 * APi to set monitor buffer status; this is to avoid running it in L1 test;
	 */
	void SetMonitorBufferDisabled(bool isStartd)
	{
		bufferMonitorThreadDisabled = isStartd;
	}

	/**
	 * @brief API to notify the after Aamp Audio fragment cached
	 */
	void NotifyCachedAudioFragmentAvailable(void);
	/**
	 * @brief API to notify the after Aamp Audio fragment cached
	 */
	void  FlushAudioPositionDuringTrackSwitch(  CachedFragment* cachedFragment );
	/**
	 * @brief API to notify the after Aamp Subtitle fragment cached
	 */
	void NotifyCachedSubtitleFragmentAvailable(void);
	/**
	 * @brief  To flush the subtitle position even if the MediaProcessor is not not enabled.
	 */
	void  FlushSubtitlePositionDuringTrackSwitch(  CachedFragment* cachedFragment );

	/**
	 * @fn ResetTrickModePtsRestamping
	 * @brief Reset trick mode PTS restamping
	 */
	virtual void ResetTrickModePtsRestamping(void);

	/**
	 * @fn GetTimeBasedBufferManager
	 *
	 * @brief Get the time based buffer manager for this track
	 *
	 * @return AampTimeBasedBufferManager object
	 */
	std::shared_ptr<aamp::AampTimeBasedBufferManager> GetTimeBasedBufferManager() { return mTimeBasedBufferManager; }

protected:
	/**
	 * @brief Update segment cache and inject buffer to gstreamer
	 *
	 * @return void
	 */
	void UpdateTSAfterInject();

	/**
	 * @fn WaitForCachedFragmentAvailable
	 *
	 * @return TRUE if fragment available, FALSE if aborted or not available.
	 */
	bool WaitForCachedFragmentAvailable();

	/**
	 * @brief Get the context of media track. To be implemented by subclasses
	 *
	 * @return Pointer to StreamAbstractionAAMP object
	 */
	virtual class StreamAbstractionAAMP* GetContext() = 0;

	/**
	 * @brief To be implemented by derived classes to receive cached fragment.
	 *
	 * @param[in] cachedFragment - contains fragment to be processed and injected
	 * @param[out] fragmentDiscarded - true if fragment is discarded.
	 * @return void
	 */
	virtual void InjectFragmentInternal(CachedFragment* cachedFragment, bool &fragmentDiscarded,bool isDiscontinuity=false) = 0;

	static int GetDeferTimeMs(long maxTimeSeconds);


	/**
	 * @brief To be implemented by derived classes if discontinuity on trick-play is to be notified.
	 *
	 */
	virtual void SignalTrickModeDiscontinuity(){};

	double GetLastInjectedFragmentPosition() { return lastInjectedPosition; }

private:

	/**
	 * @fn GetBufferHealthStatusString
	 *
	 * @return string representation of buffer status
	 */
	static const char* GetBufferHealthStatusString(BufferHealthStatus status);

	/**
	 * @fn TrickModePtsRestamp
	 *
	 * @brief PTS restamp one i-frame cached segment for trick modes
	 *
	 * @param[in] cachedFragment - fragment to be restamped for trickmodes
	 */
	void TrickModePtsRestamp(CachedFragment* cachedFragment);

	/**
	 * @fn TrickModePtsRestamp
	 *
	 * @brief PTS restamp one fragment of an i-frame cached segment for trick
	 *        modes. Used for low-latency DASH content.
	 *
	 * @param[in,out] fragment - fragment to be restamped for trickmodes
	 * @param[in,out] position - PTS of the fragment; in original, out restamped
	 * @param[in,out] duration - fragment duration; in original, out restamped
	 * @param[in] initFragment - true for init fragments, false for media fragments
	 * @param[in] discontinuity - true if there is a discontinuity, false otherwise
	 */
	void TrickModePtsRestamp(std::vector<uint8_t> &fragment, double &position, double &duration,
							bool initFragment, bool  discontinuity);

	/**
	 * Handles the fragment position jump for the media track.
	 *
	 * This function is responsible for handling the fragment position jump for the media track.
	 * It calculates the delta between the last injected fragment end position and the current fragment position,
	 * and updates the total injected duration accordingly.
	 *
	 * @param cachedFragment pointer to the cached fragment.
	 */
	void HandleFragmentPositionJump(CachedFragment* cachedFragment);

	/**
	 * @brief Clear the media header duration in init fragment
	 *
	 * @param[in,out] cachedFragment - fragment whose media header duration to be cleared
	 * @return void
	 */
	void ClearMediaHeaderDuration(CachedFragment* cachedFragment);

public:
	bool eosReached{false};             /**< set to true when a vod asset has been played to completion */
	bool enabled{false};                /**< set to true if track is enabled */
	int numberOfFragmentsCached{0};     /**< Number of fragments cached in this track*/
	const char* name{nullptr};          /**< Track name used for debugging*/
	double fragmentDurationSeconds{0};  /**< duration in seconds for current fragment-of-interest */
	int segDLFailCount{0};              /**< Segment download fail count*/
	int segDrmDecryptFailCount{0};      /**< Segment decryption failure count*/
	int mSegInjectFailCount{0};         /**< Segment Inject/Decode fail count */
	TrackType type{eTRACK_VIDEO};       /**< Media type of the track*/
	std::unique_ptr<SubtitleParser> mSubtitleParser;    /**< Parser for subtitle data*/
	bool refreshSubtitles{false};       /**< Switch subtitle track in the FetchLoop */
	bool refreshAudio{false};           /** Switch audio track in the FetcherLoop */
	int maxLLDCachedFragmentsPerTrack{0};
	std::condition_variable fragmentFetched;/**< Signaled after a fragment is fetched*/
	double m_totalDurationForPtsRestamping{0.0};
	std::shared_ptr<MediaProcessor> playContext;		/**< state for s/w demuxer / pts/pcr restamper module */
	bool seamlessAudioSwitchInProgress{false}; /**< Flag to indicate seamless audio track switch in progress */
	bool seamlessSubtitleSwitchInProgress{false};
	bool mCheckForRampdown{false};       /**< flag to indicate if the track is undergoing rampdown or not */

protected:
	PrivateInstanceAAMP* aamp{nullptr}; /**< Pointer to the PrivateInstanceAAMP*/
	std::shared_ptr<IsoBmffHelper> mIsoBmffHelper; /**< Helper class for ISO BMFF parsing */
	/** Per-track ring buffer; capacity is MAX_CACHED_FRAGMENTS_PER_TRACK slots.
	 *  The active window is `mCachedFragmentSize` (set via SetCachedFragmentSize()),
	 *  which never exceeds MAX_CACHED_FRAGMENTS_PER_TRACK. */
	std::array<CachedFragment, MAX_CACHED_FRAGMENTS_PER_TRACK> mCachedFragment{};
	bool abort{false};                  /**< Abort all operations if flag is set*/
	std::mutex mutex;                   /**< protection of track variables accessed from multiple threads */
	bool ptsError{false};               /**< flag to indicate if last injected fragment has ptsError */
	bool abortInject{false};            /**< Abort inject operations if flag is set*/
	std::mutex audioMutex;              /**< protection of audio track reconfiguration */
	bool loadNewAudio{false};           /**< Flag to indicate new audio loading started on seamless audio switch */
	std::mutex subtitleMutex;
	bool loadNewSubtitle{false};
	int fragmentIdxToInject{0};       	/**< Write position */
	int fragmentIdxToFetch{0};        	/**< Read position */

	StreamOutputFormat mSourceFormat {StreamOutputFormat::FORMAT_INVALID};
	std::shared_ptr<aamp::AampTimeBasedBufferManager> mTimeBasedBufferManager; /**< Time based buffer for managing fragment download and playback */

private:
	enum class TrickmodeState
	{
		UNDEF,
		FIRST_FRAGMENT,
		DISCONTINUITY,
		STEADY
	};

	std::mutex injectorStartMutex;  		/**< Mutex to protect injector start */
	std::thread fragmentInjectorThreadID;  	/**< Fragment injector thread id*/
	std::condition_variable fragmentInjected;	/**< Signaled after a fragment is injected*/
	uint32_t fragmentInjectedWaitAbortCount{0};	/**< Incremented by AbortWaitForCachedFragmentInjected() to release current waiters, protected by mutex */
	std::thread bufferMonitorThreadID;    	/**< Buffer Monitor thread id */
	std::atomic_bool bufferMonitorStop{false};	/**< Set to request the Buffer Monitor thread to exit */
	std::thread subtitleClockThreadID;    	/**< subtitle clock synchronisation thread id */
	int totalFragmentsDownloaded{0};       	/**< Total fragments downloaded since start by track*/
	bool UpdateSubtitleClockTaskStarted{false}; /**< Subtitle clock synchronization thread started, or not */
	bool bufferMonitorThreadDisabled{false};    /**< Buffer Monitor thread Disabled or not */
	double totalInjectedDuration{0};       	/**< Total fragment injected duration*/
	int currentInitialCacheDurationSeconds{0}; /**< Current cached fragments duration before playing*/
	bool sinkBufferIsFull{false};           /**< True if sink buffer is full and do not want new fragments*/
	bool cachingCompleted{false};           /**< Fragment caching completed or not*/
	BitsPerSecond bandwidthBitsPerSecond{0};    /**< Bandwidth of last selected profile*/
	double totalFetchedDuration{0};         /**< Total fragment fetched duration*/
	bool discontinuityProcessed{false};
	BufferHealthStatus bufferStatus{BUFFER_STATUS_GREEN}; /**< Buffer status of the track*/
	BufferHealthStatus prevBufferStatus{BUFFER_STATUS_GREEN}; /**< Previous buffer status of the track*/

	std::thread *playlistDownloaderThread{nullptr}; /**< PlaylistDownloadThread of track*/
	bool abortPlaylistDownloader{true};     /**< Flag used to abort playlist downloader*/
	std::condition_variable plDownloadWait; /**< Conditional variable for signaling timed wait*/
	std::mutex dwnldMutex;                  /**< Download mutex for conditional timed wait, used for playlist and fragment downloads*/
	uint32_t mManifestUpdateCounter{0};     /**< Monotonically increasing counter incremented by AbortWaitForManifestUpdate. */
	std::condition_variable mManifestUpdateWait;  /**< Conditional variable for signaling manifest update */
	std::condition_variable audioFragmentCached;  /**< Signal after a audio fragment cached after reconfigure */
	bool audioFragmentCachedReady{false};   /**< Predicate flag for audioFragmentCached; set under audioMutex */
	double lastInjectedPosition{0};         /**< Last injected position */
	double lastInjectedDuration{0};         /**< Last injected fragment end position */
	std::condition_variable subtitleFragmentCached;
	bool subtitleFragmentCachedReady{false}; /**< Predicate flag for subtitleFragmentCached; set under subtitleMutex */
	std::atomic_bool mIsLocalTSBInjection{false};
	size_t mCachedFragmentSize{0};          /**< Active window size of the fragment ring buffer */
	AampTime mLastFragmentPts;              /**< pts of the previous fragment, used in trick modes */
	AampTime mRestampedPts;                 /**< Restamped Pts of the segment, used in trick modes */
	AampTime mRestampedDuration;            /**< Restamped segment duration, used in trick modes */
	TrickmodeState mTrickmodeState{TrickmodeState::UNDEF}; /**< Current trick mode state */
	std::mutex mTrackParamsMutex;           /**< Mutex for track parameters */
};

/**
 * @brief StreamAbstraction class of AAMP
 */
class StreamAbstractionAAMP : public AampLicenseFetcher
{
public:
	std::map<long long, double> mPtsOffsetMap; /** @brief map from period index to pts offset, used for hls/ts pts restamping */

	/** @brief ABR mode */
	enum class ABRMode
	{
		UNDEF,
		ABR_MANAGER,	/**< @brief ABR manager is used by AAMP. */
		FOG_TSB			/**< @brief Fog manages ABR. */
	};

	/**
	 * @fn StreamAbstractionAAMP
	 * @param[in] aamp pointer to PrivateInstanceAAMP object associated with stream
	 */
	StreamAbstractionAAMP(PrivateInstanceAAMP* aamp, id3_callback_t mID3Handler = nullptr);

	/**
	 * @fn ~StreamAbstractionAAMP
	 */
	virtual ~StreamAbstractionAAMP();

	/**
	 * @brief StreamAbstractionAAMP Copy Constructor
	 */
	StreamAbstractionAAMP(const StreamAbstractionAAMP&) = delete;

	/**
	 * @brief StreamAbstractionAAMP assignment operator overloading
	 */
	StreamAbstractionAAMP& operator=(const StreamAbstractionAAMP&) = delete;

	/**
	 *   @brief  Initialize a newly created object.
	 *           To be implemented by sub classes
	 *
	 *   @param[in]  tuneType - to set type of playback.
	 *   @return true on success, false failure
	 */
	virtual AAMPStatusType Init(TuneType tuneType) = 0;

	/**
	 *   @brief  Initialize TSB Reader
	 *
	 *   @param[in]  tuneType - to set type of playback.
	 *   @return true on success, false failure
	 */
	virtual AAMPStatusType InitTsbReader(TuneType tuneType)
	{
		return eAAMPSTATUS_GENERIC_ERROR;
	}

	/**
	 *   @brief  Start streaming.
	 *
 	 *   @return void
	 */
	virtual void Start() = 0;

	/**
	*   @brief  Stops streaming.
	*
	*   @param[in]  clearChannelData - clear channel /drm data on stop.
	*   @return void
	*/
	virtual void Stop(bool clearChannelData) = 0;

	/**
	 *   @brief Get output format of stream.
	 *
	 *   @param[out]  primaryOutputFormat - format of primary track
	 *   @param[out]  audioOutputFormat - format of audio track
	 *   @param[out]  subtitleOutputFormat - format of subtitle track
	 *   @return void
	 */
	virtual void GetStreamFormat(StreamOutputFormat &primaryOutputFormat, StreamOutputFormat &audioOutputFormat, StreamOutputFormat &subtitleOutputFormat) = 0;

	/**
	 *   @brief Get current stream position.
	 *
	 *   @return current position of stream.
	 */
	virtual double GetStreamPosition()
	{
		return 0.0;
	}

	/**
	 *   @brief  Get PTS of first sample.
	 *
	 *   @return PTS of first sample
	 */
	virtual double GetFirstPTS()
	{
		return 0.0;
	}

	/**
	 *   @brief  Get Start time PTS of first sample.
	 *
	 *   @retval start time of first sample
	 */
	virtual double GetStartTimeOfFirstPTS()
	{
		return 0.0;
	}

	/**
	 *   @brief  Returns AvailabilityStartTime from the manifest
	 *
	 *   @retval double . AvailabilityStartTime
	 */
	virtual double GetAvailabilityStartTime()
	{
		return 0.0;
	}

	/**
	 *   @brief Return MediaTrack of requested type
	 *
	 *   @param[in]  type - track type
	 *   @return MediaTrack pointer.
	 */
	virtual MediaTrack* GetMediaTrack(TrackType type)
	{
		(void)type;
		return nullptr;
	}

	/**
	 *   @brief Track whose timeline is the reference for position, first PTS and manifest updates
	 *
	 *   ABR selects this track's profiles. Only the DASH collector overrides it; the other collectors keep video.
	 *   Code that pairs audio against video (A/V alignment, EOS, muxed checks) reads the video slot directly.
	 *
	 *   @return Track type; video unless a derived class reports otherwise
	 */
	virtual TrackType GetPrimaryTrackType() const
	{
		return eTRACK_VIDEO;
	}

	/**
	*   @brief  Get PTS offset for MidFragment Seek
	*
	*   @return seek PTS offset for midfragment seek
	*/
	virtual double GetMidSeekPosOffset()
	{
		return 0.0;
	}
	/*
	*   @brief Should flush the stream sink on new tune or not.
	*
	*   @param[in] newTune - true if this is a new tune, false if it is a seek
	*   @param[in] rate - playback rate
	*   @return true if stream should be flushed, false otherwise
	*/
	virtual bool DoEarlyStreamSinkFlush(bool newTune, float rate) { return false; }

	/**
	 * @brief Should flush the stream sink on discontinuity or not.
	 *
	 * @return true if stream should be flushed, false otherwise
	 */
	virtual bool DoStreamSinkFlushOnDiscontinuity() { return false; }

	/**
	 * @brief Sets the minimum buffer for ABR (Adaptive Bit Rate).
	 *
	 * @param minbuffer The minimum buffer value to be set for ABR.
	 * @return void
	 */
	void SetABRMinBuffer(int minbuffer) { if( minbuffer>=0 ) mABRMinBuffer = minbuffer;}

	/**
	 * @brief Sets the maximum buffer for ABR (Adaptive Bit Rate).
	 *
	 * @param maxbuffer The maximum buffer value to be set for ABR.
	 * @return void
	 */
	void SetABRMaxBuffer(int maxbuffer) { if( maxbuffer>=0 ) mABRMaxBuffer = maxbuffer;}

	/**
	 *   @brief Waits audio track injection until caught up with video track.
	 *          Used internally by injection logic
	 *
	 *   @param None
	 *   @return void
	 */
	void WaitForVideoTrackCatchup();

	/**
	 *   @fn ReassessAndResumeAudioTrack
	 *
	 *   @return void
	 */
	void ReassessAndResumeAudioTrack(bool abort);

	/**
	 *   @brief When TSB is involved, use this to set bandwidth to be reported.
	 *
	 *   @param[in]  tsbBandwidth - Bandwidth of the track.
	 *   @return void
	 */
	void SetTsbBandwidth(long tsbBandwidth){ if( tsbBandwidth >=0 ) mTsbBandwidth  = tsbBandwidth; }
	/**
	 *   @brief When TSB is involved, use this to get bandwidth to be reported.
	 *
	 *   @return Bandwidth of the track.
	 */
	long GetTsbBandwidth() { return mTsbBandwidth ;}

	/**
	 *   @brief Set elementary stream type change status for reconfigure the pipeline.
	 *
	 *   @return void
	 */
	void SetESChangeStatus(void){mAudiostateChangeCount++; mESChangeStatus = true;}

	/**
	 *   @brief Reset elementary stream type change status once the pipeline reconfigured.
	 *
	 *   @return void
	 */
	void ResetESChangeStatus(void){
		if( (mAudiostateChangeCount > 0) && !(--mAudiostateChangeCount) )
		{
			mESChangeStatus = false;
		}
	}

	/**
	 *   @brief Get elementary stream type change status for reconfigure the pipeline..
	 *
	 *   @retval mESChangeStatus flag value ( true or false )
	 */
	bool GetESChangeStatus(void){ return mESChangeStatus;}


	/**
	 *   @brief Set pipeline flush status.
	 *
	 *   @return void
	 */
	void SetPipelineFlushStatus(void){mPipelineFlushStatus = true;}

	/**
	 *   @brief Reset pipeline flush status once the pipeline reconfigured.
	 *
	 *   @return void
	 */
	void ReSetPipelineFlushStatus(void){mPipelineFlushStatus = false;}

	/**
	 *   @brief Get pipeline flush status.
	 *
	 *   @return true if pipeline flush is set, false otherwise
	 */
	bool GetPipelineFlushStatus(void){ return mPipelineFlushStatus; }

	PrivateInstanceAAMP* aamp;  /**< Pointer to PrivateInstanceAAMP object associated with stream*/

	/**
	 *   @fn RampDownProfile
	 *
	 *   @param[in] http_error - Http error code
	 *   @return True, if ramp down successful. Else false
	 */
	bool RampDownProfile(int http_error);
	/**
	 *   @fn GetDesiredProfileOnBuffer
	 *
	 *   @param [in] currProfileIndex
	 *   @param [in] newProfileIndex
	 *   @return None.
	 */
	void GetDesiredProfileOnBuffer(int currProfileIndex, int &newProfileIndex);
	/**
	 *   @fn GetDesiredProfileOnSteadyState
	 *
	 *   @param [in] currProfileIndex
	 *   @param [in] newProfileIndex
	 *   @param [in] nwBandwidth
	 *   @return None.
	 */
	void GetDesiredProfileOnSteadyState(int currProfileIndex, int &newProfileIndex, long nwBandwidth);
	/**
	 *   @fn ConfigureTimeoutOnBuffer
	 *
	 *   @return None.
	 */
	void ConfigureTimeoutOnBuffer();
	/**
	 *   @brief Function to get the buffer duration of stream
	 *
	 *   @return buffer value
	 */
	virtual double GetBufferedDuration (void)
	{
		return -1.0;
	}

	/**
	 *   @fn IsCurrentProfileLowest
	 *
	 *   @return true if the current selected profile is the lowest.
	 */
	bool IsCurrentProfileLowest();

	/**
	 *   @fn getOriginalCurlError
	 *
	 *   @param[in] http_error - Error code
	 *   @return error code
	 */
	int getOriginalCurlError(int http_error);

	/**
	 *   @fn CheckForRampDownProfile
	 *
	 *   @param http_error - Http error code
	 *   @return true if rampdown needed in the case of fragment not available in higher profile.
	 */
	bool CheckForRampDownProfile(int http_error);

	/**
	 *   @fn CheckForProfileChange
	 *
	 *   @return void
	 */
	void CheckForProfileChange(void);

	/**
	 *   @fn GetIframeTrack
	 *
	 *   @return iframe track index.
	 */
	int GetIframeTrack();

	/**
	 *   @fn UpdateIframeTracks
	 *
	 *   @return void
	 */
	void UpdateIframeTracks();

	/**
	 *   @fn LastVideoFragParsedTimeMS
	 *
	 *   @return Last video fragment parsed time.
	 */
	double LastVideoFragParsedTimeMS(void);

	/**
	 *   @fn GetDesiredProfile
	 *
	 *   @param getMidProfile - Get the middle profile(True/False)
	 *   @return profile index to be used for the track.
	 */
	int GetDesiredProfile(bool getMidProfile);

	/**
	 *   @fn UpdateRampUpOrDownProfileReason
	 *
	 *   @return void
	 */
	void UpdateRampUpOrDownProfileReason(void);

	/**
	 *   @fn NotifyBitRateUpdate
	 *   Used internally by injection logic
	 *
	 *   @param[in]  profileIndex - profile index of last injected fragment.
	 *   @param[in]  cacheFragStreamInfo - stream info for the last injected fragment.
	 *   @return void
	 */
	void NotifyBitRateUpdate(int profileIndex, const StreamInfo &cacheFragStreamInfo, double position);

	/**
	 *   @fn IsInitialCachingSupported
	 *
	 *   @return true if is supported
	 */
	virtual bool IsInitialCachingSupported();

	/**
	 *   @brief Whether we are playing at live point or not.
	 *
	 *   @return true if we are at live point.
	 */
	bool IsStreamerAtLivePoint(double seekPosition = 0 );

	/**
	 *   @brief Set whether we are playing at live point or not.
	 *
	 *   @param[in] isAtLivePoint true if at live point, false otherwise.
	 */
	void SetIsAtLivePoint(bool isAtLivePoint);

	/**
	 *   @brief Whether we seeked to live offset range or not.
	 *
	 *   @return true if we seeked to live.
	 */
	bool IsSeekedToLive(double seekPosition);

	/**
	 * @fn Is4KStream
	 * @brief check if current stream have 4K content
	 * @param height - resolution of 4K stream if found
	 * @param bandwidth - bandwidth of 4K stream if found
	 * @return true on success
	 */
	virtual bool Is4KStream(int &height, BitsPerSecond &bandwidth)
	{
		return false;
	}

	/**
	 * @fn GetPreferredLiveOffsetFromConfig
	 * @brief Set the offset value Live object
	 * @return none
	 */
	virtual bool GetPreferredLiveOffsetFromConfig();

	/**
	 *   @fn NotifyPlaybackPaused
	 *
	 *   @param[in] paused - true, if playback was paused
	 *   @return void
	 */
	virtual void NotifyPlaybackPaused(bool paused);

	/**
	 *   @fn CheckIfPlayerRunningDry
	 *
	 *   @return true if player caches are dry, false otherwise.
	 */
	bool CheckIfPlayerRunningDry(void);

	/**
	 *   @fn CheckForPlaybackStall
	 *
	 *   @param[in] fragmentParsed - true if next fragment was parsed, otherwise false
	 */
	void CheckForPlaybackStall(bool fragmentParsed);

	/**
	 *   @fn NotifyFirstFragmentInjected
	 *   @return void
	 */
	void NotifyFirstFragmentInjected(void);

	/**
	 *   @fn GetElapsedTime
	 *
	 *   @return elapsed time.
	 */
	double GetElapsedTime();

	virtual double GetFirstPeriodStartTime() { return 0; }
	virtual double GetFirstPeriodDynamicStartTime() { return 0; }
	virtual void RefreshTrack(AampMediaType type) {};
	virtual uint32_t GetCurrPeriodTimeScale()  { return 0; }
	/**
	 *   @fn CheckForRampDownLimitReached
	 *   @return true if limit reached, false otherwise
	 */
	bool CheckForRampDownLimitReached();

	/**
	 * @fn UseIframeTrack
	 * @brief Check if AAMP is using an iframe track
	 *
	 * @return true if AAMP is using an iframe track, false otherwise
	 */
	virtual bool UseIframeTrack(void) { return trickplayMode; }

	/**
	 * @fn SetTrickplayMode
	 * @brief Set trickplay mode depending on rate
	 *
	 * @param rate - play rate
	 */
	void SetTrickplayMode(float rate) { trickplayMode = (rate != AAMP_NORMAL_PLAY_RATE); }

	/**
	 * @fn ResetTrickModePtsRestamping
	 * @brief Reset trick mode PTS restamping
	 */
	void ResetTrickModePtsRestamping(void);

	/**
	 * @fn SetVideoPlaybackRate
	 * @brief Set the Video playback rate
	 *
	 * @param[in] rate - play rate
	 */
	void SetVideoPlaybackRate(float rate);

	/**
	 * @fn ResumeTrackDownloadsHandler
	 *
	 * @return void
	 */
	void ResumeTrackDownloadsHandler();

	/**
	 * @fn ResumeTrackDownloadsHandler
	 *
	 * @return void
	 */
	void StopTrackDownloadsHandler();

	/**
	* @fn GetPlayerPositionsHandler
	*
	* @return seek & current position in seconds
	*/
	void GetPlayerPositionsHandler(long long& getPositionMS, double& seekPositionSeconds);

	/**
	* @fn SendVTTCueDataHandler
	*
	* @return void
	*/
	void SendVTTCueDataHandler(VTTCue* cueData);

	/**
	 * @fn InitializePlayerCallbacks
	 *
	 * @return void
	 */
	void InitializePlayerCallbacks(PlayerCallbacks& callbacks);

	/**
	 * @fn RegisterSubtitleParser_CB
	 * @brief Registers and initializes the subtitle parser based on the provided MIME type.
	 *
	 * @param[in] isExpectedMimeType - Indicates whether the expected MIME type.
	 * @param[in] mimeType - mime type as enum
	 * @param[out] SubtitleParser - Provides the created subtitle parser instance.
	 *
	 * @return SubtitleParser* - Pointer to the created subtitle parser instance.
	 */
	std::unique_ptr<SubtitleParser> RegisterSubtitleParser_CB( SubtitleMimeType mimeType, bool isExpectedMimeType = true);

	/**
	 * @fn RegisterSubtitleParser_CB
	 * @brief Registers and initializes the subtitle parser based on the provided MIME type.
	 *
	 * @param[in] isExpectedMimeType - Indicates whether the expected MIME type.
	 * @param[in] mimeType - mime type as string
	 * @param[out] SubtitleParser - Provides the created subtitle parser instance.
	 *
	 * @return SubtitleParser* - Pointer to the created subtitle parser instance.
	 */
	std::unique_ptr<SubtitleParser> RegisterSubtitleParser_CB(std::string mimeType, bool isExpectedMimeType = true);

	bool trickplayMode;                     /**< trick play flag to be updated by subclasses*/
	int currentProfileIndex;                /**< current Video profile index of the track*/
	int currentAudioProfileIndex;           /**< current Audio profile index of the track*/
	int currentTextTrackProfileIndex;       /**< current SubTitle profile index of the track*/
	int profileIdxForBandwidthNotification; /**< internal - profile index for bandwidth change notification*/
	bool hasDrm;                            /**< denotes if the current asset is DRM protected*/

	bool mIsAtLivePoint;                    /**< flag that denotes if playback is at live point*/
	bool mSavedLatencyMonitorState ; /**< Saved latency monitor state before audio/subtitle track switch; used to restore only if it was active prior to the switch */

	bool mIsPlaybackStalled;                /**< flag that denotes if playback was stalled or not*/
	bool mNetworkDownDetected;              /**< Network down status indicator */
	TuneType mTuneType;                     /**< Tune type of current playback, initialize by derived classes on Init()*/
	int mRampDownCount;		        /**< Total number of rampdowns */
	double mProgramStartTime;	        /**< Indicate program start time or availability start time */
	int mTsbMaxBitrateProfileIndex;		/**< Indicates the index of highest profile in the saved stream info */
	bool mUpdateReason;			/**< flag to update the bitrate change reason */
	AampTime mPTSOffset;				/*For PTS restamping*/

	/**
	 *   @brief Get profile index of highest bandwidth
	 *
	 *   @return Profile index
	 */
	int GetMaxBWProfile();

	/**
	 *   @brief Get profile index of given bandwidth.
	 *
	 *   @param[in]  bandwidth - Bandwidth
	 *   @return Profile index
	 */
	virtual int GetBWIndex( BitsPerSecond bandwidth) { (void)bandwidth; return 0;	}

	/**
	 *    @brief Get the ABRManager reference.
	 *
	 *    @return The ABRManager reference.
	 */
	ABRManager& GetABRManager() {
		return aamp->mhAbrManager;
	}

	/**
	 *   @brief Get number of profiles/ representations from subclass.
	 *
	 *   @return number of profiles.
	 */
	virtual int GetProfileCount() {
		return aamp->mhAbrManager.getProfileCount();
	}

	/**
	 * @brief Get profile index for TsbBandwidth
	 * @param mTsbBandwidth - bandwidth to identify profile index from list
	 * @retval profile index of the current bandwidth
	 */
	virtual int GetProfileIndexForBandwidth(BitsPerSecond mTsbBandwidth)
	{
		return aamp->mhAbrManager.getBestMatchedProfileIndexByBandWidth((int)mTsbBandwidth);
	}

	BitsPerSecond GetCurProfIdxBW(){
		return aamp->mhAbrManager.getBandwidthOfProfile(this->currentProfileIndex);
	}


	/**
	 *   @brief Gets Max bitrate supported
	 *
	 *   @return max bandwidth
	 */
	virtual BitsPerSecond GetMaxBitrate(){
		return aamp->mhAbrManager.getBandwidthOfProfile(aamp->mhAbrManager.getMaxBandwidthProfile());
	}

	/**
	 *   @fn GetVideoBitrate
	 *
	 *   @return bitrate of current video profile.
	 */
	BitsPerSecond GetVideoBitrate(void);

	/**
	 * @brief Get frame rate for the currently selected video profile.
	 * @return Frame rate in frames per second, or 0 when unavailable.
	 */
	double GetCurrentVideoFrameRate(void);

	/**
	 *   @fn GetAudioBitrate
	 *
	 *   @return bitrate of current audio profile.
	 */
	BitsPerSecond GetAudioBitrate(void);

	/**
	 *   @brief Set a preferred bitrate for video.
	 *
	 *   @param[in] bitrate preferred bitrate.
	 */
	void SetVideoBitrate(BitsPerSecond bitrate);

	/**
	 *   @brief Get available video bitrates.
	 *
	 *   @return available video bitrates.
	 */
	virtual std::vector<BitsPerSecond> GetVideoBitrates(void)
	{
		return std::vector<BitsPerSecond>();
	}

	/**
	 *   @brief Get available audio bitrates.
	 *
	 *   @return available audio bitrates.
	 */
	virtual std::vector<BitsPerSecond> GetAudioBitrates(void)
	{
		return std::vector<BitsPerSecond>();
	}

	/**
	 *   @brief Check if playback stalled in fragment collector side.
	 *
	 *   @return true if stalled, false otherwise.
	 */
	bool IsStreamerStalled(void) { return mIsPlaybackStalled; }

	/**
	 *   @brief Stop injection of fragments.
	 */
	virtual void StopInjection(void) { }

	/**
	 *   @brief Start injection of fragments.
	 */
	virtual void StartInjection(void) { }

	/**
	 *   @fn IsMuxedStream
	 *
	 *   @return true if current stream is muxed
	 */
	bool IsMuxedStream();

	/**
	 *   @brief Receives first video PTS for the current playback
	 *
	 *   @param[in] pts - pts value
	 *   @param[in] timeScale - time scale value
	 */
	virtual void NotifyFirstVideoPTS(unsigned long long pts, unsigned long timeScale) { };

	/**
	 * @brief Kicks off subtitle display - sent at start of video presentation
	 *
	 */
	virtual void StartSubtitleParser() { };

	/**
	 *   @brief Pause/unpause subtitles
	 *
	 *   @param pause - enable or disable pause
	 *   @return void
	 */
	virtual void PauseSubtitleParser(bool pause) { };

	/**
	 *   @fn WaitForAudioTrackCatchup
	 *
	 *   @return void
	 */
	void WaitForAudioTrackCatchup(void);

	/**
	 *   @fn AbortWaitForAudioTrackCatchup
	 *
	 *   @return void
	 */
	void AbortWaitForAudioTrackCatchup(bool force);

	/**
	 *   @brief Set Client Side DAI object instance
	 *
	 *   @param[in] cdaiObj - Pointer to Client Side DAI object.
	 */
	virtual void SetCDAIObject(CDAIObject *cdaiObj) {};

	/**
	 *   @fn IsEOSReached
	 *
	 *   @return true if end of stream reached, false otherwise
	 */
	virtual bool IsEOSReached();

	/**
	 *   @brief Get available audio tracks.
	 *
	 *   @return std::vector<AudioTrackInfo> list of audio tracks
	 */
	virtual std::vector<AudioTrackInfo> &GetAvailableAudioTracks(bool allTrack = false) { return mAudioTracks; };

	/**
	 *   @brief Get available text tracks.
	 *
	 *   @return std::vector<TextTrackInfo> list of text tracks
	 */
	virtual std::vector<TextTrackInfo> &GetAvailableTextTracks(bool allTrack = false) { return mTextTracks; };

	/**
	*   @brief Update seek position when player is initialized
	*
	*   @param[in] secondsRelativeToTuneTime can be the offset (seconds from tune time) or absolute position (seconds from 1970)
	*/
	virtual void SeekPosUpdate(double secondsRelativeToTuneTime) { (void) secondsRelativeToTuneTime ;}

	/**
	 *   @fn GetLastInjectedFragmentPosition
	 *
	 *   @return double last injected fragment position in seconds
	 */
	double GetLastInjectedFragmentPosition();

	/**
	 *   @fn resetDiscontinuityTrackState
	 *
	 *   @return void
	 */
	void resetDiscontinuityTrackState();

	/**
	 *   @fn ProcessDiscontinuity
	 *
	 *   @param[in] type - track type.
	 */
	bool ProcessDiscontinuity(TrackType type);

	/**
	 *   @fn AbortWaitForDiscontinuity
	 *   @return void
	 */
	void AbortWaitForDiscontinuity();

	/**
	 *   @fn CheckForMediaTrackInjectionStall
	 *
	 *   @param[in] type - track type.
	 */
	void CheckForMediaTrackInjectionStall(TrackType type);

	/**
	 *   @fn GetBufferedVideoDurationSec
	 *
	 *   @return duration of currently buffered video in seconds
	 */
	double GetBufferedVideoDurationSec();

	/**
	 * @fn StartUnderflowMonitor
	 * @brief Start UnderflowMonitor Thread.
	 * @return void
	 */
	void StartUnderflowMonitor();

	/**
	 * @fn StopUnderflowMonitor
	 * @brief Stop UnderflowMonitor Thread.
	 * @return void
	 */
	virtual void StopUnderflowMonitor();

	/**
	 * @fn IsUnderflowMonitorRunning
	 * @brief Check if UnderflowMonitor thread is currently running.
	 * @return true if running, false otherwise
	 */
	bool IsUnderflowMonitorRunning() const;

	/**
	 * @fn NotifyVideoFragmentToUnderflowMonitor
	 * @brief Notify the underflow monitor that a video fragment (or chunk) has
	 *        been queued for injection. Re-arms the underflow deadline.
	 *
	 *        If the pipeline is currently paused, this path forces an effective
	 *        rate of 0.0f under the underflow-monitor mutex so pause/disarm and
	 *        fragment notifications are serialized consistently.
	 * @param[in] endPosition  Absolute end position of the queued content (seconds).
	 * @param[in] playRate     Caller-provided play rate (used when not paused).
	 */
	void NotifyVideoFragmentToUnderflowMonitor(double endPosition, float playRate);

	/**
	 * @fn NotifyBufferLevelToLatencyMonitor
	 * @brief Notify the latency monitor of the current buffer level for one track.
	 *
	 * Call this whenever a video or audio fragment (or LL-DASH chunk) is
	 * successfully queued for injection so the latency monitor can track buffer
	 * health per track and wake promptly on buffer dips.
	 *
	 * @param[in] mediaType  Track type (eMEDIATYPE_VIDEO or eMEDIATYPE_AUDIO).
	 * @param[in] bufferMs   Current buffered duration for that track in milliseconds.
	 */
	void NotifyBufferLevelToLatencyMonitor(AampMediaType mediaType, double bufferMs);

	/**
	 * @fn NotifyPipelinePausedToUnderflowMonitor
	 * @brief Notify the underflow monitor that the pipeline has been paused for
	 *        buffering.  Disarms the deadline until resumption.
	 */
	void NotifyPipelinePausedToUnderflowMonitor();

	/**
	 * @fn NotifyPipelineResumedToUnderflowMonitor
	 * @brief Notify the underflow monitor that the pipeline has resumed after
	 *        buffering.  Re-arms the deadline using the current video buffer position.
	 * @param[in] playRate     Current play rate.
	 */
	void NotifyPipelineResumedToUnderflowMonitor(float playRate);

	/**
	 * @fn NotifyRateChangeToUnderflowMonitor
	 * @brief Notify the underflow monitor that the playback rate has changed.
	 *        Updates the cached rate and disarms the deadline when entering trickplay,
	 *        preventing a stale deadline from causing a false underflow before the
	 *        first fragment at the new rate is downloaded.
	 * @param[in] rate  New play rate.
	 */
	void NotifyRateChangeToUnderflowMonitor(float rate);

	/**
	 *   @fn GetBufferedAudioDurationSec
	 *
	 *   @return duration of currently buffered audio in seconds
	 */
	double GetBufferedAudioDurationSec();

	/**
	 *   @fn UpdateStreamInfoBitrateData
	 *
	 *   @param[in]  profileIndex - profile index of current fetched fragment
	 *   @param[out]  cacheFragStreamInfo - stream info of current fetched fragment
	 */
	void UpdateStreamInfoBitrateData(int profileIndex, StreamInfo &cacheFragStreamInfo);

	/**
	 *   @fn GetAudioTrack
	 *
	 *   @return int - index of current audio track
	 */
	virtual int GetAudioTrack();

	/**
	 *   @fn GetCurrentAudioTrack
	 *
	 *   @param[out] audioTrack - current audio track
	 *   @return found or not
	 */
	virtual bool GetCurrentAudioTrack(AudioTrackInfo &audioTrack);

	/**
	 *   @fn GetCurrentTextTrack
	 *
	 *   @param[out] TextTrack - current text track
	 *   @return found or not
	 */
	virtual bool GetCurrentTextTrack(TextTrackInfo &textTrack);

	/**
	 *   @fn API to verify in-band CC availability for a stream.
	 *
	 *   @return bool  - ture-if the stream has inband cc
	 */
	bool isInBandCcAvailable();
	/**
	 *   @fn GetTextTrack
	 *
	 *   @return int - index of current text track
	 */
	int GetTextTrack();

	/**
	 *   @fn RefreshSubtitles
	 *
	 *   @return void
	 */
	void RefreshSubtitles();
	/**
	 * @brief setVideoRectangle sets the position coordinates (x,y) & size (w,h) for OTA streams only
	 *
	 * @param[in] x,y - position coordinates of video rectangle
	 * @param[in] w,h - width & height of video rectangle
	 */
	virtual void SetVideoRectangle(int x, int y, int w, int h) {}

	virtual std::vector<StreamInfo*> GetAvailableVideoTracks(void)
	{ // STUB
		return std::vector<StreamInfo*>();
	}

	/**
	 *   @fn UnblockWaitForCachedFragmentInjected
	 *
	 *   @return void
	 */
	void UnblockWaitForCachedFragmentInjected();

	/**
	 *   @brief Get available thumbnail bitrates.
	 *
	 *   @return available thumbnail bitrates.
	 */
	virtual std::vector<StreamInfo *> GetAvailableThumbnailTracks(void)
	{ // STUB
		return std::vector<StreamInfo *>();
	}

	/**
	 *   @brief Set thumbnail bitrate.
	 *
	 *   @return none.
	 */
	virtual bool SetThumbnailTrack(int thumbnailIndex)
	{
		(void) thumbnailIndex;	/* unused */
		return false;
	}

	/**
	 *   @brief Get thumbnail data for duration value.
	 *
	 *   @return thumbnail data.
	 */
	virtual std::vector<ThumbnailData> GetThumbnailRangeData(double start, double end, std::string *baseurl, int *raw_w, int *raw_h, int *width, int *height)
	{
		(void)start;
		(void)end;
		(void)baseurl;
		(void)raw_w;
		(void)raw_h;
		(void)width;
		(void)height;

		return std::vector<ThumbnailData>();
	}

	/**
	 * @brief SetAudioTrack set the audio track using index value. [currently for OTA]
	 *
	 * @param[in] index -  Index of audio track
	 * @return void
	 */
	virtual void SetAudioTrack(int index) {}

	/**
	 * @brief SetAudioTrackByLanguage set the audio language. [currently for OTA]
	 *
	 * @param[in] lang Language to be set
	 * @param[in]
	 */
	virtual void SetAudioTrackByLanguage(const char *lang) {}

	/**
	 * @brief SetPreferredAudioLanguages set the preferred audio languages and rendition. [currently for OTA]
	 *
	 * @param[in]
	 * @param[in]
	 */
	virtual void SetPreferredAudioLanguages() {}

	/**
	 * @fn MuteSubtitles
	 *
	 * @param[in] mute mute/unmute
	 */
	void MuteSubtitles(bool mute);

	/**
	 *   @brief Set Content Restrictions
	 *   @param[in] restrictions - restrictions to be applied
	 *
	 *   @return void
	 */
	virtual void ApplyContentRestrictions(std::vector<std::string> restrictions){};

	/**
	 *   @brief Disable Content Restrictions - unlock
	 *   @param[in] grace - seconds from current time, grace period, grace = -1 will allow an unlimited grace period
	 *   @param[in] time - seconds from current time,time till which the channel need to be kept unlocked
	 *   @param[in] eventChange - disable restriction handling till next program event boundary
	 *   @return void
	 */
	virtual void DisableContentRestrictions(long grace, long time, bool eventChange){};

	/**
	 *   @brief Enable Content Restrictions - lock
	 *   @return void
	 */
	virtual void EnableContentRestrictions(){};

	/**
	 * @brief Notify playlist downloader threads of tracks
	 *
	 * @return void
	 */
	void DisablePlaylistDownloads();

	/**
	 *   @brief Set AudioTrack info from Muxed stream
	 *
	 *   @param[in] string index
	 *   @return void
	 */
	virtual void SetAudioTrackInfoFromMuxedStream(std::vector<AudioTrackInfo>& vector);

	/**
	 *   @brief Set current audio track index
	 *
	 *   @param[in] string index
	 *   @return void
	 */
	void SetCurrentAudioTrackIndex(std::string& index) { mAudioTrackIndex = index; }

	/**
	 *   @brief Set current text track index
	 *
	 *   @param[in] string index
	 *   @return void
	 */
	void SetCurrentTextTrackIndex(const std::string& index);

	/**
	 *   @brief Change muxed audio track index
	 *
	 *   @param[in] string index
	 *   @return void
	 */
	virtual void ChangeMuxedAudioTrackIndex(std::string& index){};

	//Apis for sidecar caption support

	/**
	 *   @brief Initialize subtitle parser for sidecar support
	 *
	 *   @param data - subtitle data received from application
	 *   @return void
	 */
	virtual void InitSubtitleParser(char *data) {};

	/**
	 *   @brief reset subtitle parser created for sidecar support
	 *
	 *   @return void
	 */
	virtual void ResetSubtitle() {};

	/**
	 *   @brief mute subtitles on pause
	 *
	 *   @return void
	 */
	virtual void MuteSubtitleOnPause() {};

	/**
	 *   @brief resume subtitles on play
	 *
	 *   @param mute - mute status
	 *   @param data - subtitle data received from application
	 *   @return void
	 */
	virtual void ResumeSubtitleOnPlay(bool mute, char *data) {};

	/**
	 *   @brief mute/unmute sidecar subtitles
	 *   @param mute - mute/unmute
	 *
	 *   @return void
	 */
	virtual void MuteSidecarSubtitles(bool mute) { };

	/**
	 *   @brief resume subtitles after trickplay
	 *
	 *   @param mute - mute status
	 *   @param data - subtitle data received from application
	 *   @return void
	 */
	virtual void ResumeSubtitleAfterSeek(bool mute, char *data) { };

	/**
	 *   @fn SetTextStyle
	 *   @brief Set the text style of the subtitle to the options passed
	 *   @param[in] options - reference to the Json string that contains the information
	 *   @return - true indicating successful operation in passing options to the parser
	 */
	virtual bool SetTextStyle(const std::string &options);

	/**
	 * @brief Get the ABR mode.
	 *
	 * @return the ABR mode.
	 */
	virtual ABRMode GetABRMode() { return ABRMode::UNDEF; };

	virtual bool SelectPreferredTextTrack(TextTrackInfo &selectedTextTrack) { return false; };

	/**
	 * @fn clearFirstPTS
	 * @brief Clears the mFirstPTS value to trigger update of first PTS
	 */
	virtual void clearFirstPTS(void) {};

	/**
	 *   @fn ReinitializeInjection
	 *   @brief Re-Initialize the injection logic
	 *   @param[in] rate - play rate
	 */
	void ReinitializeInjection(double rate);

protected:
	/**
	 * Mutex used to serialize UnderflowMonitor lifecycle in const methods.
	 * Declared mutable to allow locking within const functions such as
	 * IsUnderflowMonitorRunning().
	 */
	mutable std::mutex mUnderflowMonitorMutex;

	/**
	 * Underflow monitor instance owned by Stream; manages detection and
	 * handling of underflow conditions.
	 */
	std::unique_ptr<class AampUnderflowMonitor> mUnderflowMonitor;
	/**
	 *   @brief Get stream information of a profile from subclass.
	 *
	 *   @param[in]  idx - profile index.
	 *   @return stream information corresponding to index.
	 */
	virtual StreamInfo* GetStreamInfo(int idx)
	{
		(void)idx;
		return NULL;
	}

	/**
	 * @brief Initialize ISOBMFF Media Processor
	 * @brief This function is used to initialize the media processor for ISOBMFF streams.
	 *
	 * @param[in] passThroughMode - true if processor should skip parsing PTS and flush
	 */
	void InitializeMediaProcessor(bool passThroughMode = false);

//private:
protected:

	/**
	 *   @brief Get buffer value
	 *
	 *   @return buffer value based on Local TSB
	 */
	double GetBufferValue(MediaTrack *track);

	/**
	 *   @fn GetDesiredProfileBasedOnCache
	 *
	 *   @return Profile index based on cached duration
	 */
	int GetDesiredProfileBasedOnCache(void);

	/**
	 *   @fn UpdateProfileBasedOnFragmentDownloaded
	 *
	 *   @return void
	 */
	void UpdateProfileBasedOnFragmentDownloaded(void);

	/**
	 *   @fn UpdateProfileBasedOnFragmentCache
	 *
	 *   @return true if profile was changed, false otherwise
	 */
	bool UpdateProfileBasedOnFragmentCache(void);

	std::mutex mLock;              /**< lock for A/V track catchup logic*/
	std::condition_variable mCond;               /**< condition for A/V track catchup logic*/
	std::condition_variable mSubCond;            /**< condition for Audio/Subtitle track catchup logic*/

	// abr variables
	long mCurrentBandwidth;             /**< stores current bandwidth*/
	int mLastVideoFragCheckedForABR;    /**< Last video fragment for which ABR is checked*/
	long mTsbBandwidth;                 /**< stores bandwidth when TSB is involved*/
	bool mNwConsistencyBypass;          /**< Network consistency bypass**/
	int mABRHighBufferCounter;	    /**< ABR High buffer counter */
	int mABRLowBufferCounter;	    /**< ABR Low Buffer counter */
	int mMaxBufferCountCheck;
	int mABRMaxBuffer;	            /**< ABR ramp up buffer*/
	int mABRCacheLength;		    /**< ABR cache length*/
	int mABRBufferCounter;              /**< ABR Buffer Counter*/
	int mABRMinBuffer;		    /**< ABR ramp down buffer*/
	int mABRNwConsistency;		    /**< ABR Network consistency*/
	bool mESChangeStatus;               /**< flag value which is used to call pipeline configuration if the audio type changed in mid stream */
	bool mPipelineFlushStatus;			/**< flag value which is used to call pipeline flush on PTS jumps or PTO */
	unsigned int mAudiostateChangeCount;/**< variable to know how many times player need to reconfigure the pipeline for audio type change*/
	double mLastVideoFragParsedTimeMS;  /**< timestamp when last video fragment was parsed */

	bool mIsPaused;                     /**< paused state or not */
	long long mTotalPausedDurationMS;   /**< Total duration for which stream is paused */
	long long mStartTimeStamp;          /**< stores timestamp at which injection starts */
	long long mLastPausedTimeStamp;     /**< stores timestamp of last pause operation */
	std::mutex mStateLock;         /**< lock for A/V track discontinuity injection*/
	std::condition_variable mStateCond;          /**< condition for A/V track discontinuity injection*/
	int mRampDownLimit;                 /**< stores ramp down limit value */
	BitrateChangeReason mBitrateReason; /**< holds the reason for last bitrate change */
protected:
	std::vector<AudioTrackInfo> mAudioTracks;     /**< Available audio tracks */
	std::vector<AudioTrackInfo> mAudioTracksAll;  /**< Alternative variable to store audio track information from all period */
	std::vector<TextTrackInfo> mTextTracksAll;    /**< Alternative variable to store text track information from all period */
	std::vector<TextTrackInfo> mTextTracks;       /**< Available text tracks */
	MediaTrackDiscontinuityState mTrackState;     /**< stores the discontinuity status of tracks*/
	std::string mAudioTrackIndex;                 /**< Current audio track index in track list */
	std::string mTextTrackIndex;                  /**< Current text track index in track list */

	id3_callback_t mID3Handler;				/**< Function to be used to emit the ID3 event */

};

#endif // STREAMABSTRACTIONAAMP_H
