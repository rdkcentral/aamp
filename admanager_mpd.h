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
 * @file admanager_mpd.h
 * @brief Client side DAI manger for MPEG DASH
 */

#ifndef ADMANAGER_MPD_H_
#define ADMANAGER_MPD_H_

#include "AdManagerBase.h"
#include <string>
#include <mutex>
#include <condition_variable>
#include <vector>
#include "libdash/INode.h"
#include "libdash/IDASHManager.h"
#include "libdash/xml/Node.h"
#include "libdash/IMPD.h"
#include "dash/mpd/MPDModel.h"
#include "AampMPDParseHelper.h"
#include "AampEvent.h"

using namespace dash;
using namespace std;
using namespace dash::mpd;

/**
 * @class CDAIObjectMPD
 *
 * @brief Client Side DAI object implementation for DASH
 */
class CDAIObjectMPD: public CDAIObject
{
	class PrivateCDAIObjectMPD* mPrivObj;    /**< Private instance of Client Side DAI object for DASH */
public:

	/**
	 * @fn CDAIObjectMPD
	 *
	 * @param[in] aamp - Pointer to PrivateInstanceAAMP
	 */
	CDAIObjectMPD(PrivateInstanceAAMP* aamp);

	/**
	 * @fn ~CDAIObjectMPD
	 */
	virtual ~CDAIObjectMPD();

	/**
	* @brief CDAIObject Copy Constructor
	*/
	CDAIObjectMPD(const CDAIObjectMPD&) = delete;

	/**
	* @brief CDAIObject assignment operator overloading
	*/
	CDAIObjectMPD& operator= (const CDAIObjectMPD&) = delete;

	/**
	 * @brief Getter for the PrivateCDAIObjectMPD instance
	 *
	 * @return PrivateCDAIObjectMPD object pointer
	 */
	PrivateCDAIObjectMPD* GetPrivateCDAIObjectMPD()
	{
		return mPrivObj;
	}

	/**
	 * @fn SetAlternateContents
	 *
	 * @param[in] periodId - Adbreak's unique identifier; the first period id
	 * @param[in] adId - Individual Ad's id
	 * @param[in] url - Ad URL
	 * @param[in] startMS - Ad start time in milliseconds
	 * @param[in] breakdur - Adbreak's duration in MS
	 */
	virtual void SetAlternateContents(const std::string &periodId, const std::string &adId, const std::string &url, uint64_t startMS=0, uint32_t breakdur=0) override;

	/**
	 * @brief Mark reservation as complete for a given reservationId
	 * @param[in] reservationId The reservation identifier
	 */
	virtual void NotifyReservationComplete(const std::string& reservationId) override;

	/**
	 * @brief Request cancellation for the adbreak currently in progress
	 * @param[in] cancelAtReservationId The reservation identifier at which cancellation should occur; applied to the AdBreak (not individual ads)
	 */
	virtual void CancelReservation(const std::string& cancelAtReservationId) override;

	/**
	 * @brief Register a VOD ad-break insertion point
	 * @param[in] breakId           Unique break identifier
	 * @param[in] insertionPointSec VOD timeline position in seconds
	 * @param[in] breakDurationSec  Advisory break duration in seconds
	 * @param[in] breakType         "preroll", "midroll", or "postroll"
	 */
	virtual void RegisterVodAdBreak(const std::string &breakId, double insertionPointSec,
	                                double breakDurationSec, const std::string &breakType) override;

	/**
	 * @brief Cancel a registered VOD ad-break that has not yet started
	 * @param[in] breakId Break identifier previously passed to RegisterVodAdBreak()
	 */
	virtual void CancelVodAdBreak(const std::string &breakId) override;

	/**
	 * @brief Check if an ad is currently playing
	 * @return true if an ad is playing, false otherwise
	 */
	virtual bool IsAdPlaying() override;

	/**
	 * @brief Return the virtual-timeline position for a VOD asset with
	 *        inserted ad pods.  Accounts for all completed breaks and
	 *        the partially-elapsed current pod.
	 * @param[in] sourcePositionSec Playhead position in the source VOD
	 *        asset (seconds).
	 * @return Virtual position in the full assembled timeline (seconds).
	 */
	virtual double GetVirtualPosition(double sourcePositionSec) override;
};

#define OFFSET_ALIGN_FACTOR 2000 /**< Observed minor slacks in the ad durations. Align factor used to place the ads correctly. */

enum class AdEvent
{
	INIT,                       /**< Playback initialization */
	BASE_OFFSET_CHANGE,         /**< Base period's offset change */
	AD_FINISHED,                /**< Ad playback finished */
	AD_FAILED,                  /**< Ad playback failed */
	PERIOD_CHANGE,              /**< Period changed */
        DEFAULT = PERIOD_CHANGE,    /**< Default event */
        VOD_BREAK_START             /**< VOD insertion-point crossing detected;
                                     *   mCurAds/mCurAdIdx/mCurPlayingBreakId
                                     *   are pre-populated by CheckVodAdBreakCrossing() */
};

struct AdNode {
	bool         invalid;          /**< Failed to playback failed once, no need to attempt later */
	bool         placed;           /**< Ad completely placed on the period */
	bool         resolved;         /**< Ad resolved status */
	bool         cancelled;        /**< Current Ad playback cancelled due to immediate resumption */
	std::string  adId;             /**< Ad's identifier */
	std::string  url;              /**< Ad's manifest URL */
	uint64_t     duration;         /**< Duration of the Ad in milliseconds*/
	uint32_t     placedDuration;   /**< Duration of the Ad placed so far in milliseconds */
	std::string  basePeriodId;     /**< Id of the base period at the beginning of the Ad */
	int          basePeriodOffset; /**< Offset of the base period at the beginning of the Ad in milliseconds */
	std::shared_ptr<MPD> mpd;      /**< Shared pointer to parsed AD manifest as a MPD object */

	/**
	* @brief AdNode default constructor
	*/
	AdNode() : invalid(false), placed(false), resolved(false), cancelled(false), adId(), url(), duration(0), placedDuration(0), basePeriodId(), basePeriodOffset(0), mpd()
	{

	}

	/**
	* @brief AdNode constructor
	*
	* @param[in] invalid - Is Ad valid
	* @param[in] placed - Is Ad completed placed over underlying period
	* @param[in] resolved - Is Ad resolved
	* @param[in] adId - Ad identifier
	* @param[in] url - Ad's manifest URL
	* @param[in] duration - Duration of the Ad
	* @param[in] basePeriodId - Base period id of the Ad
	* @param[in] basePeriodOffset - Base period offset of the Ad
	* @param[in] mpd - Shared pointer to the MPD object
	* @param[in] cancelled - Is Ad playback cancelled
	*/
	AdNode(bool invalid, bool placed, bool resolved, std::string adId, std::string url, uint64_t duration,
		std::string basePeriodId, int basePeriodOffset, std::shared_ptr<MPD> mpd, bool cancelled = false)
		: invalid(invalid), placed(placed), resolved(resolved), cancelled(cancelled), adId(std::move(adId)), url(std::move(url)), duration(duration), placedDuration(0), basePeriodId(std::move(basePeriodId)),
		basePeriodOffset(basePeriodOffset), mpd(std::move(mpd))
	{

	}

	/**
	* @brief AdNode Copy Constructor
	*
	* @param[in] adNode - Reference to the source AdNode
	*/
	AdNode(const AdNode& adNode)
		: invalid(adNode.invalid), placed(adNode.placed), resolved(adNode.resolved), cancelled(adNode.cancelled), adId(adNode.adId),
		url(adNode.url), duration(adNode.duration), placedDuration(adNode.placedDuration), basePeriodId(adNode.basePeriodId),
		basePeriodOffset(adNode.basePeriodOffset), mpd(adNode.mpd)
	{
	}

	/**
	* @brief AdNode assignment operator overloading
	*/
	AdNode& operator=(const AdNode&) = delete;
};

typedef std::shared_ptr<std::vector<AdNode>> AdNodeVectorPtr;

/**
 * @struct AdBreakObject
 *
 * @brief AdBreak's metadata object
 */
struct AdBreakObject{
	uint32_t                             brkDuration;     /**< Adbreak's duration in milliseconds*/
	AdNodeVectorPtr                      ads;             /**< Ads in the Adbreak in sequential order */
	std::string                          endPeriodId;     /**< Base period's id after the adbreak playback */
	uint64_t                             endPeriodOffset; /**< Base period's offset after the adbreak playback in milliseconds*/
	uint32_t                             adsDuration;     /**< Ads' duration in the Adbreak in milliseconds*/
	bool                                 adjustEndPeriodOffset;     /**< endPeriodOffset needs be re-adjusted or not */
	bool                                 mAdBreakPlaced;  /**< flag marks if the adbreak is completely placed */
	bool                                 mAdFailed;       /** Current Ad playback failed flag */
	bool                                 mSplitPeriod;    /**< To identify whether the ad is split period ad or not */
	bool                                 invalid;         /**< flag marks if the adbreak is invalid or not */
	bool                                 resolved;       /**< flag marks if the adbreak is resolved or not */
	bool                                 reservationComplete; /**< reservation-complete signal received for this adbreak */
	bool                                 mIsPostRollAdBreak; /**< Set in PlaceAds when this ad break is a post-roll on a static manifest */
	AampTime                             mAbsoluteAdBreakStartTime; /**< Period start time */
	AampTime                             mEventPositionOffset; /**< Overrun of earlier breaks, added to this break's reported event positions */
	bool                                 mEventPositionInitialized{false}; ///< Event origin captured, including a zero period start.
	std::string                          cancelAtPeriodId; /**< Period at which this adbreak should be cancelled (applies to the whole break) */
	/**
	* @brief AdBreakObject default constructor
	*/
	AdBreakObject()
		: brkDuration(0), ads(), endPeriodId(), endPeriodOffset(0), adsDuration(0), adjustEndPeriodOffset(false),
		mAdBreakPlaced(false), mAdFailed(false), mSplitPeriod(false), invalid(false), resolved(false), reservationComplete(false), mIsPostRollAdBreak(false), mAbsoluteAdBreakStartTime(0.0), mEventPositionOffset(0.0), cancelAtPeriodId()
	{
	}

	/**
	* @brief AdBreakObject constructor
	*
	* @param[in] _duration - Adbreak's duration in milliseconds
	* @param[in] _ads - Ads in the Adbreak
	* @param[in] _endPeriodId - Base period's id after the adbreak playback
	* @param[in] _endPeriodOffset - Base period's offset after the adbreak playback in milliseconds
	* @param[in] _adsDuration - Ads' duration in the Adbreak in milliseconds
	*/
	AdBreakObject(uint32_t _duration, AdNodeVectorPtr _ads, std::string _endPeriodId,
		uint64_t _endPeriodOffset, uint32_t _adsDuration)
		: brkDuration(_duration), ads(std::move(_ads)), endPeriodId(std::move(_endPeriodId)), endPeriodOffset(_endPeriodOffset),
		adsDuration(_adsDuration), adjustEndPeriodOffset(false), mAdBreakPlaced(false), mAdFailed(false), mSplitPeriod(false), invalid(false), resolved(false), 		reservationComplete(false), mIsPostRollAdBreak(false), mAbsoluteAdBreakStartTime(0.0), mEventPositionOffset(0.0), cancelAtPeriodId()
	{
	}
};

/**
 * @struct AdOnPeriod
 *
 * @brief Individual Ad's object placed over the period
 */
struct AdOnPeriod
{
	int32_t  adIdx;           /**< Ad's idx (of vector) */
	uint32_t adStartOffset;   /**< Ad's start offset in milliseconds*/

    /**
     * @brief AdOnPeriod constructor
     */
    AdOnPeriod() : adIdx(-1), adStartOffset(0)
    {
    }

    /**
     * @brief AdOnPeriod constructor
     *
     * @param[in] _adIdx - Ad's idx
     * @param[in] _adStartOffset - Ad's start offset
     */
    AdOnPeriod(int32_t _adIdx, uint32_t _adStartOffset)
        : adIdx(_adIdx), adStartOffset(_adStartOffset)
    {
    }
};

/**
 * @struct Period2AdData
 * @brief Meta info corresponding to each period.
 */
struct Period2AdData {
	bool                        filled;      /**< Period filled with ads or not */
	std::string                 adBreakId;   /**< Parent Adbreak */
	uint64_t                    duration;    /**< Period's Duration in milliseconds */
	std::map<int, AdOnPeriod>   offset2Ad;   /**< Mapping period's offset in milliseconds to individual Ads */

	/**
	* @brief Period2AdData constructor
	*/
	Period2AdData() : filled(false), adBreakId(), duration(0), offset2Ad()
	{
	}

	Period2AdData(bool _filled, std::string _adBreakId, uint64_t _duration, std::map<int, AdOnPeriod> _offset2Ad)
		: filled(_filled), adBreakId(_adBreakId), duration(_duration), offset2Ad(_offset2Ad)
	{
	}
};

/**
 * @struct AdFulfillObj
 *
 * @brief Temporary object representing currently fulfilling ad (given by setAlternateContent).
 */
struct AdFulfillObj {
	std::string periodId;      /**< Currently fulfilling adbreak id */
	std::string adId;          /**< Currently placing Ad id */
	std::string url;           /**< Current Ad's URL */

	/**
	* @brief AdFulfillObj constructor
	*/
	AdFulfillObj() : periodId(), adId(), url()
	{
	}

	/**
	* @brief AdFulfillObj constructor
	*/
	AdFulfillObj(std::string _periodId, std::string _adId, std::string _url)
		: periodId(std::move(_periodId)), adId(std::move(_adId)), url(std::move(_url))
	{
	}
};

/**
 * @struct PlacementObj
 *
 * @brief Currently placing Ad's object
 */
struct PlacementObj {
	std::string pendingAdbrkId;         /**< Only one Adbreak will be pending for replacement */
	std::string openPeriodId;           /**< The period in the adbreak that is progressing */
	uint64_t    curEndNumber;           /**< Current periods last fragment number */
	int         curAdIdx;               /**< Currently placing ad, during MPD progression */
	uint32_t    adNextOffset;           /**< Current Ad's offset to be placed in the next iteration of PlaceAds in milliseconds*/
	uint32_t    adStartOffset;          /**< Current Ad's start offset in milliseconds, this is the position from where ad is getting placed in current period*/
	bool        waitForNextPeriod;      /**< Flag denotes if we are waiting for the next period to be available in the current placement*/
	bool        pendingAdCancel;        /**< Flag denotes if ad cancellation is pending until next period with fragments*/

	/**
	* @brief PlacementObj constructor
	*/
	PlacementObj() : pendingAdbrkId(), openPeriodId(), curEndNumber(0), curAdIdx(-1), adNextOffset(0), adStartOffset(0), waitForNextPeriod(false), pendingAdCancel(false)
	{

	}

	/**
	* @brief PlacementObj parameterized constructor
	* @param pendingAdbrkId The pending adbreak ID
	* @param openPeriodId The open period ID
	* @param curEndNumber The current period's last fragment number
	* @param curAdIdx The index of the currently placing ad during MPD progression
	* @param adNextOffset The current ad's offset to be placed in the next iteration of PlaceAds in milliseconds
	* @param adStartOffset The current ad's start offset in milliseconds
	* @param waitForNextPeriod Flag denoting if waiting for next period
	*/
	PlacementObj(const std::string& pendingAdbrkId, const std::string& openPeriodId, uint64_t curEndNumber,
		int curAdIdx, uint32_t adNextOffset, uint32_t adStartOffset, bool waitForNextPeriod)
			: pendingAdbrkId(pendingAdbrkId), openPeriodId(openPeriodId), curEndNumber(curEndNumber),
			curAdIdx(curAdIdx), adNextOffset(adNextOffset), adStartOffset(adStartOffset), waitForNextPeriod(waitForNextPeriod), pendingAdCancel(false)
	{

	}
};


/**
 * @struct VodAdBreakInfo
 * @brief Metadata for a single VOD ad-break insertion point registered via registerVodAdBreak().
 */
struct VodAdBreakInfo {
	std::string breakId;            /**< Unique break identifier (mirrors reservationId semantics) */
	double      insertionPointSec;  /**< Position in VOD timeline (seconds) where the ad break begins */
	double      breakDurationSec;   /**< Advisory break duration in seconds */
	std::string breakType;          /**< "preroll", "midroll", or "postroll" */
	bool        opportunityFired;   /**< true once the vodAdBreakOpportunity event has been sent */
	bool        cancelled;          /**< true if cancelVodAdBreak() was called for this break */
	bool        adPodStarted;       /**< true once the ad pod begins playing; prevents re-entry */
	bool        adPodCompleted;     /**< true once all ads in the pod have finished */
	std::string adId;               /**< Ad identifier supplied via SetAlternateContents() */
	std::string adUrl;              /**< Ad manifest URL supplied via SetAlternateContents(); used directly by the VOD stitcher */

	VodAdBreakInfo() : insertionPointSec(0.0), breakDurationSec(0.0), opportunityFired(false), cancelled(false),
				   adPodStarted(false), adPodCompleted(false) {}
	VodAdBreakInfo(const std::string &id, double ptSec, double durSec, const std::string &type)
		: breakId(id), insertionPointSec(ptSec), breakDurationSec(durSec), breakType(type),
		  opportunityFired(false), cancelled(false),
		  adPodStarted(false), adPodCompleted(false) {}
};

/**
 * @struct VodAdEventEntry
 * @brief Describes one ad-break insertion for stitched-VOD ad event tracking.
 *        Populated once by BuildStitchedVodManifest and consumed by
 *        PrivateCDAIObjectMPD::CheckVodStitchedAdEvents() on every progress tick.
 */
struct VodAdEventEntry {
	std::string breakId;              /**< Reservation ID — maps to VodAdBreakInfo::breakId */
	std::string adId;                 /**< Ad identifier — maps to VodAdBreakInfo::adId */
	double      breakStartSec;        /**< Absolute stitched-timeline start of the reservation (first ad of this breakId) */
	double      breakDurationSec;     /**< Duration of the reservation (the ads of this breakId, not every ad chained at the splice point) */
	double      adStartSec;           /**< Absolute stitched-timeline start of this specific ad */
	double      adDurationSec;        /**< Duration of this specific ad period */
	bool        reservationStartFired;/**< true once AD_RESERVATION_START has been sent */
	bool        reservationEndFired;  /**< true once AD_RESERVATION_END has been sent */
	bool        placementStartFired;  /**< true once AD_PLACEMENT_START has been sent */
	bool        placementEndFired;    /**< true once AD_PLACEMENT_END has been sent */

	VodAdEventEntry()
		: breakStartSec(0.0), breakDurationSec(0.0)
		, adStartSec(0.0), adDurationSec(0.0)
		, reservationStartFired(false), reservationEndFired(false)
		, placementStartFired(false), placementEndFired(false) {}
};

/**
 * @class PrivateCDAIObjectMPD
 *
 * @brief Private Client Side DAI object for DASH
 */
class PrivateCDAIObjectMPD
{
public:
	PrivateInstanceAAMP*                           mAamp;               /**< AAMP player's private instance */
	std::recursive_mutex                           mDaiMtx;             /**< Mutex protecting DAI critical section (recursive to allow PlaceAds to lock from within a caller already holding mDaiMtx) */
	bool                                           mIsFogTSB;           /**< Channel playing from TSB or not */
	std::unordered_map<std::string, AdBreakObject> mAdBreaks;           /**< Periodid to adbreakobject map*/
	std::unordered_map<std::string, Period2AdData> mPeriodMap;          /**< periodId to Ad map */
	std::string                                    mCurPlayingBreakId;  /**< Currently playing Ad */
	std::thread                                    mAdObjThreadID;      /**< ThreadId of Ad fulfillment */
	AdNodeVectorPtr                                mCurAds;             /**< Vector of ads from the current Adbreak */
	int                                            mCurAdIdx;           /**< Currently playing Ad index */
	AdFulfillObj                                   mAdFulfillObj;       /**< Temporary object for Ad fulfillment (to pass to the fulfillment thread) */
	PlacementObj                                   mPlacementObj;       /**< Temporary object for Ad placement over period */
	double                                         mContentSeekOffset;  /**< Seek offset after the Ad playback */
	AampTime                                       mAdOverrun;          /**< Played ad time minus manifest time consumed, accumulated over finished breaks */
	AdState                                        mAdState;            /**< Current state of the CDAI state machine */
	bool                                           currentAdPeriodClosed;/**< The very next open period should be processed only when the flag is true*/
	std::vector<PlacementObj>                      mAdtoInsertInNextBreakVec;/**<Stores the PlacementObj yet to be placed*/
	std::mutex                                     mAdBrkVecMtx;        /**< Mutex protecting DAI critical section */
	std::mutex                                     mAdFulfillMtx;        /**< Mutex protecting mAdFulfillQ and mAdFulfillCV; not held while FulFillAdObject() runs (see mAdFulfillInFlightMtx) */
	std::mutex                                     mAdFulfillInFlightMtx;/**< Held by FulFillAdObject() for its whole run; taken before mDaiMtx */
	std::condition_variable                        mAdFulfillCV;         /**< Condition variable for AdBreak vector */
	std::queue<AdFulfillObj>                       mAdFulfillQ;            /**< Queue for Ad events */
	bool                                           mExitFulfillAdLoop;    /**< Flag to exit the Ad fulfillment loop */
	std::mutex                                     mAdPlacementMtx;       /**< Mutex protecting Ad placement */
	std::condition_variable                        mAdPlacementCV;        /**< Condition variable for Ad placement */
	uint64_t                                       mWaitForManifestUpdate;/**< segment position in manifest at end of Ad */
	std::map<std::string, VodAdBreakInfo>          mVodAdBreaks;          /**< VOD breaks keyed by breakId; populated by RegisterVodAdBreak() */
	std::vector<std::string>                       mVodAdBreakOrder;      /**< breakIds in registration order for deterministic stitching */
	double                                         mNextVodBreakToCheck;  /**< Smallest insertion point not yet fired; updated when breaks are added or fired */
	double                                         mVodResumeOffset;      /**< Source-period offset to seek to after a VOD ad pod ends; 0 when not active */
	bool                                           mVodManifestStitched;  /**< true when BuildStitchedVodManifest succeeded; disables VOD CDAI state machine during playback */
	std::vector<VodAdEventEntry>                   mVodAdEventTracker;    /**< Per-ad event tracking table for stitched-VOD; populated at stitch time, consumed by CheckVodStitchedAdEvents() */
	std::mutex                                     mVodAllAdsResolvedMtx; /**< Mutex for mVodAllAdsResolvedCV */
	std::condition_variable                        mVodAllAdsResolvedCV;  /**< Signalled when all registered VOD ads are resolved/failed; manifest thread waits on this */
	AampMPDParseHelperPtr                          mBaseMPDParseHelper;   /**< Latest base-stream MPD parse helper; used by FulFillAdObject to call PlaceAds immediately for static manifest */
	std::mutex                                     mBaseMPDHelperMtx;     /**< Mutex protecting mBaseMPDParseHelper */
	std::mutex                                     mDaiDownloadMtx;       /**< Serialises GetFile on eCURLINSTANCE_DAI; taken only in GetDaiFile, never held while taking mDaiMtx or a waiter mutex */

	/**
	 * @fn PrivateCDAIObjectMPD
	 *
	 * @param[in] aamp - Pointer to PrivateInstanceAAMP
	 */
	PrivateCDAIObjectMPD(PrivateInstanceAAMP* aamp);

	/**
	 * @fn ~PrivateCDAIObjectMPD
	 */
	~PrivateCDAIObjectMPD();

	/**
	* @brief PrivateCDAIObjectMPD copy constructor
	*/
	PrivateCDAIObjectMPD(const PrivateCDAIObjectMPD&) = delete;

	/**
	* @brief PrivateCDAIObjectMPD assignment operator
	*/
	PrivateCDAIObjectMPD& operator= (const PrivateCDAIObjectMPD&) = delete;

	/**
	 * @fn SetAlternateContents
	 *
	 * @param[in] periodId - Adbreak's unique identifier.
	 * @param[in] adId - Individual Ad's id
	 * @param[in] url - Ad URL
	 * @param[in] startMS - Ad start time in milliseconds
	 * @param[in] breakdur - Adbreak's duration in MS
	 */
	void SetAlternateContents(const std::string &periodId, const std::string &adId, const std::string &url,  uint64_t startMS, uint32_t breakdur=0);

	/**
	 * @brief Mark reservation as complete for a given reservationId
	 * @param[in] reservationId The reservation identifier
	 */
	void NotifyReservationComplete(const std::string& reservationId);

	/**
	 * @brief Cancel ad reservation
	 * @param[in] cancelAtReservationId The reservation identifier which needs to be cancelled
	 */
	void CancelReservation(const std::string& cancelAtReservationId);

	/**
	 * @brief Register a VOD ad-break insertion point.
	 * @param[in] info VodAdBreakInfo describing the break
	 */
	void RegisterVodAdBreak(const VodAdBreakInfo &info);

	/**
	 * @brief Cancel a registered VOD ad-break that has not yet started.
	 * @param[in] breakId The break identifier to cancel
	 */
	void CancelVodAdBreak(const std::string &breakId);

	/**
	 * @brief Check whether the playhead is within the lookahead window for any unannounced VOD break,
	 *        and if so fire the vodAdBreakOpportunity event.
	 * @param[in] positionSec Current VOD playhead position in seconds
	 * @param[in] lookaheadSec Lookahead window in seconds (from config)
	 */
	void CheckVodAdBreakLookahead(double positionSec, double lookaheadSec);

	/**
	 * @brief Check whether the playhead has crossed a VOD insertion point
	 *        that has a resolved ad pod waiting.  If so, sets up mCurAds,
	 *        mCurAdIdx, mCurPlayingBreakId and marks the break as started.
	 *        Caller must follow this with onAdEvent(VOD_BREAK_START).
	 * @param[in] positionSec     Current VOD playhead position (seconds)
	 * @param[in] currentPeriodId mBasePeriodId at the call site; stored in
	 *        mAdBreaks[breakId].endPeriodId for post-pod restoration.
	 * @return true if a crossing was detected and state was set up.
	 */
	bool CheckVodAdBreakCrossing(double positionSec, const std::string &currentPeriodId);

	/**
	 * @brief Return true if positionSec has crossed a registered VOD
	 *        insertion point whose opportunity has fired but whose ad has
	 *        not yet been resolved (preroll stall guard).
	 */
	bool HasPendingVodBreakAtPosition(double positionSec);

	/**
	 * @brief Mark a VOD ad-break pod as fully completed.  Caller must hold mDaiMtx.
	 * @param[in] breakId The break identifier
	 */
	void MarkVodAdBreakCompleted(const std::string &breakId);

	/**
	 * @brief Return true if breakId was registered via RegisterVodAdBreak().
	 */
	bool IsVodAdBreak(const std::string &breakId) const;

	/**
	 * @brief Compute the virtual-timeline position for the VOD asset.
	 *        Sums durations of all completed breaks with insertionPointSec <=
	 *        sourcePositionSec, then adds partial elapsed time for the current pod.
	 * @param[in] sourcePositionSec Playhead position in the source VOD asset
	 * @return Virtual position (seconds) in the full assembled timeline
	 */
	double GetVirtualPosition(double sourcePositionSec);

	/**
	 * @fn FulFillAdObject
	 *
	 * @return bool true or false
	 */
	bool FulFillAdObject();

	/**
	 * @fn GetAdMPD
	 *
	 * @param[in]  url - Ad manifest's URL
	 * @param[out] finalManifest - Is final MPD or the final MPD should be downloaded later
	 * @param[out] http_error - http error code
	 * @param[out] downloadTime - Time taken to download the manifest
	 * @param[in]  tryFog - Attempt to download from FOG or not
	 * @return Shared pointer to the MPD instance
	 */
	std::shared_ptr<MPD> GetAdMPD(std::string &url, bool &finalManifest, int &http_error, double &downloadTime, AAMPCDAIError &adErrorCode, bool tryFog = false);

	/**
	 * @fn InsertToPeriodMap
	 *
	 * @param[in]  period - Pointer of the period to be inserted
	 */
	void InsertToPeriodMap(IPeriod *period);

	/**
	 * @fn isPeriodExist
	 *
	 * @param[in]  periodId - Period id to be checked.
	 * @return bool true or false
	 */
	bool isPeriodExist(const std::string &periodId);

	/**
	 * @brief Method to check the existence of Adbreak object in the AdbreakObject map
	 *
	 * @param[in]  adBrkId - Adbreak id to be checked.
	 * @return bool true or false
	 */
	bool isAdBreakObjectExist(const std::string &adBrkId);

	/**
	 * @brief Lock mDaiMtx and check the existence of Adbreak object in the AdbreakObject map.
	 *        Safe to call with or without mDaiMtx already held.
	 *
	 * @param[in]  adBrkId - Adbreak id to be checked.
	 * @return bool true or false
	 */
	bool isAdBreakObjectExistWithDaiMtx(const std::string &adBrkId);

	/**
	 * @fn PrunePeriodMaps
	 *
	 * @param[in]  newPeriodIds - Period ids from the latest manifest
	 */
	void PrunePeriodMaps(std::vector<std::string> &newPeriodIds);

	/**
	 * @fn ResetState
	 */
	void ResetState();

	/**
	 * @brief Places ads using the provided AampMPDParseHelper object.
	 * This function is responsible for placing ads using the provided AampMPDParseHelper object.
	 *
	 * @param AampMPDParseHelperPtr shared_ptr to the AampMPDParseHelper object.
	 */
	void PlaceAds(AampMPDParseHelperPtr adMPDParseHelper);

	/**
	 * @brief Updates ad placement details for the next period in the MPD.
	 * @param[in] nextPeriod next period pointer
	 * @param[in] adStartOffset Starting offset for the ad in the next period.
	 */
	void UpdateNextPeriodAdPlacement(IPeriod* nextPeriod, uint32_t adStartOffset);

	/**
	 * @fn CheckForAdStart
	 *
	 * @param[in]  rate - Playback rate
	 * @param[in]  periodId - Period id to be checked
	 * @param[in]  offSet - Period offset in seconds
	 * @param[out] breakId - Id of the Adbreak, if the period & offset falls in an Adbreak
	 * @param[out] adOffset - Offset of the Ad for that point of the period in seconds
	 * @return int Ad index, if the period has an ad over it. Else -1
	 */
	int CheckForAdStart(const float &rate, bool init, const std::string &periodId, double offSet, std::string &breakId, double &adOffset);

	/**
	 * @fn CheckForAdTerminate
	 *
	 * @param[in]  fragmentTime - Current offset in the period
	 *
	 * @return True or false
	 */
	bool CheckForAdTerminate(double fragmentTime);

	/**
	 * @fn isPeriodInAdbreak
	 *
	 * @param[in]  periodId - Period id
	 *
	 * @return True or false
	 */
	inline bool isPeriodInAdbreak(const std::string &periodId);

	/**
	 * @fn UpdatePlacementObj
	 * @brief Function to update the PlacementObj with the new available DAI ad
	 * @param[in] adBrkId : currentPlaying DAI AdId
	 * @param[in] endPeriodId : nextperiod to play(after DAI playback)
	 * @return new PlacementObj to be placed
	 */
	PlacementObj UpdatePlacementObj(const std::string adBrkId, const std::string endPeriodId);

	/**
	 * @fn RemovePlacementObj
	 * @brief Function to erase the PlacementObj matching the adBreakId from mAdtoInsertInNextBreakVec Vector
	 * @param[in] adBrkId Ad break id to be erased
	 */
	void RemovePlacementObj(const std::string adBrkId);

	/**
	 * @fn HasDaiAd
	 * @brief Function Verify if the current period has DAI Ad
	 * @param[in] periodId Base period ID
	 * @return true if DAI Ad is present
	 */
	bool HasDaiAd(const std::string periodId);

	/**
	 * @fn setAdMarkers
	 * @brief Update ad markers for the current ad break being placed
	 * @param[in] p2AdDataduration Duration of the ad break
	 * @param[in] periodDelta Period delta
	 */
	void setAdMarkers(uint64_t p2AdDataduration, int64_t periodDelta);

	/**
	 * @fn FulfillAdLoop
	 */
	void FulfillAdLoop();

	/**
	 * @fn NotifyAdLoopWait
	 */
	void NotifyAdLoopWait();

	/**
	 * @fn StartFulfillAdLoop
	 */
	void StartFulfillAdLoop();

	/**
	 * @fn StopFulfillAdLoop
	 */
	void StopFulfillAdLoop();

	/**
	 * @fn CacheAdData
	 * @param[in] periodId - Period id
	 * @param[in] adId - Ad id
	 * @param[in] url - Ad URL
	 */
	void CacheAdData(const std::string &periodId, const std::string &adId, const std::string &url);

	/**
	 * @fn WaitForNextAdResolved for ad fulfillment
	 * @brief Wait for the next ad placement to complete with a timeout
	 * @param[in] timeoutMs Timeout value in milliseconds
	 * @return true if the ad placement completed within the timeout, false otherwise
	 */
	bool WaitForNextAdResolved(int timeoutMs);

	/**
	 * @fn WaitForNextAdResolved (with periodId parameter for initial ad placement)
	 * @brief Wait for the next ad placement to complete with a timeout
	 * @param[in] timeoutMs Timeout value in milliseconds
	 * @return true if the ad placement completed within the timeout, false otherwise
	 */
	bool WaitForNextAdResolved(int timeoutMs, std::string periodId);

	/**
	 * @fn AbortWaitForNextAdResolved
	 *     Caller must NOT hold mDaiMtx (lock order is mAdPlacementMtx then mDaiMtx).
	 */
	void AbortWaitForNextAdResolved();

	/**
	 * @brief Block until any in-flight FulFillAdObject() has finished, so the caller
	 *        sees the resolved ad and its placement state. An ad queued but not yet started is not waited for.
	 *        Caller must NOT hold mDaiMtx, mAdPlacementMtx, mVodAllAdsResolvedMtx or mAdFulfillMtx.
	 *        The call in GetMPDFromManifest is the accepted exception for mMediaStreamContextMutex, held by UpdateMPD.
	 */
	void WaitForAdFulfilmentIdle();

	/**
	 * @brief Lock mDaiMtx and read an ad's resolved state.
	 *        Safe to call with or without mDaiMtx already held.
	 * @param[in] periodId Ad break id
	 * @param[in] adId Ad id
	 * @param[out] resolved Set to the ad's resolved flag when found
	 * @return true if the ad exists
	 */
	bool TryGetAdResolved(const std::string &periodId, const std::string &adId, bool &resolved);

	/**
	 * @brief Lock mDaiMtx and read an ad break's resolved state.
	 *        Safe to call with or without mDaiMtx already held.
	 * @param[in] periodId Ad break id
	 * @return true if the ad break exists and is resolved; false if unresolved or absent
	 */
	bool IsAdBreakResolved(const std::string &periodId);

	/**
	 * @brief Wake the VOD stitcher waiting on mVodAllAdsResolvedCV.
	 *        Caller must NOT hold mDaiMtx (lock order is mVodAllAdsResolvedMtx then mDaiMtx).
	 */
	void NotifyVodAllAdsResolved();

	/**
	 * @brief GetFile on the shared DAI curl handle, serialised against other DAI downloads.
	 * @param[in] remoteUrl URL to download
	 * @param[in] mediaType Media type of the download
	 * @param[out] buffer Downloaded data
	 * @param[out] effectiveUrl URL after redirects
	 * @param[out] http_error HTTP/curl error code
	 * @param[out] downloadTimeS Download time in seconds
	 * @return true on success
	 */
	bool GetDaiFile(std::string remoteUrl, AampMediaType mediaType, std::vector<uint8_t> &buffer,
					std::string &effectiveUrl, int &http_error, double *downloadTimeS);

	/**
	 * @brief Get the ad duration of remaining ads to be placed in an adbreak
	 * @param[in] breakId - adbreak id
	 * @param[in] adIdx - current ad index
	 * @param[in] startOffset - start offset of current ad
	 */
	uint64_t GetRemainingAdDurationInBreak(const std::string &breakId, int adIdx, uint32_t startOffset);

	/**
	 * @brief Getting the next valid ad in the break to be placed
	 * @return true if the next ad is available, false otherwise
	 */
	bool GetNextAdInBreakToPlace();

	/**
	 * @brief Getting all init headers for the Ad
	 * @param[in] manifestStr - Manifest string
	 * @param[in] manifestUrl - Manifest URL
	 * @param[out] errorCode - AAMPCDAIError Error code if any.
	 * @return true if all init headers are fetched and cached successfully, false otherwise
	 */
	bool FetchAndCacheInitHeaders(std::string& manifestStr, std::string& manifestUrl, AAMPCDAIError &errorCode);

	/**
	 * @fn ValidateAdManifest
	 * @brief Validate the ad manifest for basic requirements
	 * @param[in] adMPDParseHelper - AampMPDParseHelper reference of the ad manifest
	 * @param[in] adErrorCode - Ad error code to be set in case of failure
	 */
	void ValidateAdManifest(AampMPDParseHelper& adMPDParseHelper, AAMPCDAIError &adErrorCode);

	/**
	 * @brief Insert to the placement queue if not already present
	 * @param[in] periodId Period ID for ad placement
	 */
	void InsertToPlacementQueue(const std::string& periodId);

	/**
	 * @brief Check if an ad is currently playing
	 * @return true if an ad is playing, false otherwise
	 */
	bool IsAdPlaying();

	/**
	 * @brief Clear current ad break tracking state
	 *
	 * Resets the current playing break ID, ads vector, and ad index to initial state.
	 * This is used when exiting an ad break or when ad playback is invalidated.
	 */
	void ClearCurrentAdBreak();

	/**
	 * @brief Capture a break's event offset, or reuse it during replay.
	 * @param[in] breakId Ad break ID
	 * @return Accumulated overrun before this break first started.
	 */
	AampTime GetAdBreakEventOffset(const std::string &breakId);

	/**
	 * @brief Account for a finished break's aligned duration difference once.
	 *
	 * Differences up to OFFSET_ALIGN_FACTOR are retained across playback resets
	 * and manifest pruning. ClearMaps starts a new recording timeline.
	 *
	 * @param[in] breakId Completed ad break ID
	 * @param[in] playedDurationMs Duration of the ads played in milliseconds
	 */
	void AccumulateAdOverrun(const std::string &breakId,
		uint32_t playedDurationMs);

	/**
	 * @brief Check if all ads in an adbreak are resolved.
	 * @param[in] periodId Ad break ID
	 * @return true if all ads in the break are resolved
	 */
	bool AreAllAdsResolved(const std::string& periodId);

	/**
	 * @brief Store the latest base-stream MPD parse helper so that PlaceAds
	 *        can be called immediately from FulFillAdObject for cold CDVR/IVOD.
	 * @param[in] helper Shared pointer to the current AampMPDParseHelper
	 */
	void SetBaseMPDParseHelper(AampMPDParseHelperPtr helper);

	/**
	 * @brief Trigger PlaceAds for static-manifest flow using cached base MPD helper.
	 * @param[in] reservationId Reservation/ad break ID
	 */
	void PlaceAdsForStaticManifest(const std::string& reservationId);

	/**
	 * @brief Wake the VOD stitcher if every registered VOD ad is now resolved/failed.
	 *        Caller must NOT hold mDaiMtx.
	 * @param[in] reservationId Reservation/ad break ID, for logging
	 */
	void NotifyIfAllVodAdsResolved(const std::string& reservationId);

	/**
	 * @brief Check whether every non-cancelled registered VOD break has a resolved or failed ad.
	 *        Caller must NOT hold mDaiMtx.
	 * @return true when all breaks are done (resolved or invalid/failed)
	 */
	bool AreAllVodAdsResolved();

	/**
	 * @brief Fire position-triggered ad events for stitched-VOD CDAI.
	 *        Called on every MonitorProgress tick when mVodManifestStitched is true.
	 *        Fires AD_RESERVATION_START/END and AD_PLACEMENT_START/END events as the
	 *        playhead crosses the corresponding stitched-timeline boundaries.
	 *        Also arms mAdProgressId/mAdDuration/mAdAbsoluteStartTime so that the
	 *        existing ReportAdProgress() path delivers PLACEMENT_PROGRESS unchanged.
	 * @param[in] positionMs Current playhead position in the stitched timeline (milliseconds)
	 */
	void CheckVodStitchedAdEvents(double positionMs);

	/**
	 * @brief Reset all fired-flags in mVodAdEventTracker.
	 *        Called on seek so that events re-fire as the playhead crosses
	 *        ad boundaries again (mirrors live-CDAI TSB behaviour).
	 */
	void ResetVodAdEventTracker();

private:
	/**
	 * @brief Timing retained after manifest pruning, without retaining media.
	 */
	struct AdBreakEventTiming
	{
		AampTime offset; ///< Accumulated overrun at the first encounter.
		bool accounted{false}; ///< Completion has updated the recording timeline.
	};
	std::unordered_map<std::string, AdBreakEventTiming> mAdBreakEventTiming{};
};

#endif /* ADMANAGER_MPD_H_ */
