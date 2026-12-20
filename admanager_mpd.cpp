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
 * @file admanager_mpd.cpp
 * @brief Client side DAI manger for MPEG DASH
 */

#include "admanager_mpd.h"
#include "AampUtils.h"
#include "fragmentcollector_mpd.h"
#include "AampCacheHandler.h"
#include "AampVodStitcher.h"
#include <inttypes.h>

#include <algorithm>
#include <cmath>
#include <limits>

/**
 * @brief CDAIObjectMPD Constructor
 */
CDAIObjectMPD::CDAIObjectMPD(PrivateInstanceAAMP* aamp): CDAIObject(aamp), mPrivObj(new PrivateCDAIObjectMPD(aamp))
{

}

/**
 * @brief CDAIObjectMPD destructor.
 */
CDAIObjectMPD::~CDAIObjectMPD()
{
	SAFE_DELETE(mPrivObj);
}

/**
 * @brief Setting the alternate contents' (Ads/blackouts) URL
 *
 */
void CDAIObjectMPD::SetAlternateContents(const std::string &periodId, const std::string &adId, const std::string &url,  uint64_t startMS, uint32_t breakdur)
{
	mPrivObj->SetAlternateContents(periodId, adId, url, startMS, breakdur);
}

/**
 * @brief Mark reservation as complete for a given reservationId
 * @param[in] reservationId The reservation identifier
 */
void CDAIObjectMPD::NotifyReservationComplete(const std::string& reservationId)
{
	if (mPrivObj)
	{
		mPrivObj->NotifyReservationComplete(reservationId);
	}
}

/**
 * @brief Cancel ad reservation
 * @param[in] cancelAtReservationId The reservation identifier which needs to be cancelled
 */
void CDAIObjectMPD::CancelReservation(const std::string& cancelAtReservationId)
{
	if (mPrivObj)
	{
		mPrivObj->CancelReservation(cancelAtReservationId);
	}
}

/**
 * @brief Check if an ad is currently playing
 * @return true if an ad is playing, false otherwise
 */
bool CDAIObjectMPD::IsAdPlaying()
{
	if (mPrivObj)
	{
		return mPrivObj->IsAdPlaying();
	}
	return false;
}

/**
 * @brief PrivateCDAIObjectMPD constructor
 */
PrivateCDAIObjectMPD::PrivateCDAIObjectMPD(PrivateInstanceAAMP* aamp) : mAamp(aamp), mDaiMtx(), mIsFogTSB(false), mAdBreaks(), mPeriodMap(), mCurPlayingBreakId(), mAdObjThreadID(), mCurAds(nullptr),
					mCurAdIdx(-1), mAdFulfillObj(), mPlacementObj(), mContentSeekOffset(0), mAdOverrun(0.0), mAdState(AdState::OUTSIDE_ADBREAK), currentAdPeriodClosed(false), mAdtoInsertInNextBreakVec(),
					mAdBrkVecMtx(), mAdFulfillMtx(), mAdFulfillCV(), mAdFulfillQ(), mExitFulfillAdLoop(false), mAdPlacementMtx(), mAdPlacementCV(),
					mWaitForManifestUpdate(0), mVodAdBreaks(), mVodAdBreakOrder(), mNextVodBreakToCheck(std::numeric_limits<double>::max()), mVodResumeOffset(0.0), mVodManifestStitched(false),
					mBaseMPDParseHelper(nullptr), mBaseMPDHelperMtx()
{
	StartFulfillAdLoop();
	mAamp->CurlInit(eCURLINSTANCE_DAI,1,mAamp->GetNetworkProxy());
}

/**
 * @brief PrivateCDAIObjectMPD destructor
 */
PrivateCDAIObjectMPD::~PrivateCDAIObjectMPD()
{
	AbortWaitForNextAdResolved();
	StopFulfillAdLoop();
	mAamp->CurlTerm(eCURLINSTANCE_DAI);
}

/**
 * @brief Method to insert period into period map
 */
void PrivateCDAIObjectMPD::InsertToPeriodMap(IPeriod * period)
{
	const std::string &prdId = period->GetId();
	if(!isPeriodExist(prdId))
	{
		mPeriodMap[prdId] = Period2AdData();
	}
}

/**
 * @brief Method to check the existence of period in the period map
 */
bool PrivateCDAIObjectMPD::isPeriodExist(const std::string &periodId)
{
	return (mPeriodMap.end() != mPeriodMap.find(periodId))?true:false;
}

/**
 * @brief Method to check the existence of Adbreak object in the AdbreakObject map
 */
bool PrivateCDAIObjectMPD::isAdBreakObjectExist(const std::string &adBrkId)
{
	return (mAdBreaks.end() != mAdBreaks.find(adBrkId))?true:false;
}

/**
 * @brief Method to lock mDaiMtx and check the existence of Adbreak object in the AdbreakObject map
 */
bool PrivateCDAIObjectMPD::isAdBreakObjectExistWithDaiMtx(const std::string &adBrkId)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	return isAdBreakObjectExist(adBrkId);
}

/**
 * @brief Method to remove expired periods from the period map
 */
void PrivateCDAIObjectMPD::PrunePeriodMaps(std::vector<std::string> &newPeriodIds)
{
	//Erase all adbreaks other than new adbreaks
	std::lock_guard<std::recursive_mutex> lock( mDaiMtx );
	for (auto it = mAdBreaks.begin(); it != mAdBreaks.end();)
	{
		/* We should not remove the adbreakObj that is currently getting placed (probably due to a bug in PlaceAds)
		 * and the adbreakObj which is currently playing whose mpd object will be in use
		 */
		if ((mPlacementObj.pendingAdbrkId != it->first) && (mCurPlayingBreakId != it->first) &&
				(newPeriodIds.end() == std::find(newPeriodIds.begin(), newPeriodIds.end(), it->first)))
		{
			// Erase the ad break object if it is not in the new period list
			auto &adBrkObj = *it;
			AAMPLOG_INFO("[CDAI] Removing the period[%s] from mAdBreaks.",adBrkObj.first.c_str());
			RemovePlacementObj(it->first);
			it = mAdBreaks.erase(it);
		}
		else
		{
			++it;
		}
	}

	//Erase all periods other than new periods
	for (auto it = mPeriodMap.begin(); it != mPeriodMap.end();)
	{
		if (newPeriodIds.end() == std::find(newPeriodIds.begin(), newPeriodIds.end(), it->first))
		{
			it = mPeriodMap.erase(it);
		}
		else
		{
			++it;
		}
	}
}

/**
 * @brief Clear current ad break tracking state
 */
void PrivateCDAIObjectMPD::ClearCurrentAdBreak()
{
	mCurPlayingBreakId = "";
	mCurAds = nullptr;
	mCurAdIdx = -1;
}

AampTime PrivateCDAIObjectMPD::GetAdBreakEventOffset(
	const std::string &breakId)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	return mAdBreakEventTiming.try_emplace(
		breakId, AdBreakEventTiming{mAdOverrun, false}).first->second.offset;
}

void PrivateCDAIObjectMPD::AccumulateAdOverrun(
	const std::string &breakId, uint32_t playedDurationMs)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	auto it = mAdBreaks.find(breakId);
	if (it == mAdBreaks.end())
	{
		AAMPLOG_ERR("[CDAI] Cannot account for missing ad break %s",
			breakId.c_str());
		return;
	}
	auto &adBreak = it->second;
	auto &timing = mAdBreakEventTiming.try_emplace(
		breakId, AdBreakEventTiming{mAdOverrun, false}).first->second;
	if (timing.accounted)
	{
		return;
	}
	timing.accounted = true;
	const int64_t diffMs = static_cast<int64_t>(playedDurationMs) -
		static_cast<int64_t>(adBreak.brkDuration);
	if (diffMs != 0 && std::abs(diffMs) <= OFFSET_ALIGN_FACTOR)
	{
		mAdOverrun += AampTime(diffMs / 1000.0);
		AAMPLOG_INFO("[CDAI] Ad break overran by %" PRId64 " ms, accumulated overrun %" PRId64 " ms",
			diffMs, mAdOverrun.milliseconds());
	}
}

/**
 * @brief Method to reset the state of the CDAI state machine
 */
void PrivateCDAIObjectMPD::ResetState()
{
	//TODO: Vinod, maybe we can move these playback state variables to PrivateStreamAbstractionMPD
	mIsFogTSB = false;
	ClearCurrentAdBreak();
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	mContentSeekOffset = 0;
	mAdState = AdState::OUTSIDE_ADBREAK;
	// Recording offsets and per-break accounting must survive playback seeks.
	// NOTE: mVodAdBreaks and mNextVodBreakToCheck are intentionally NOT cleared here.
	// They are populated by RegisterVodAdBreak() before Init() is called and must
	// survive the ResetState() call that Init() makes at startup.  They are cleared
	// in ClearMaps() (called on Stop/retune) instead.
}

/**
 * @brief Method to clear the maps in the CDAI object
 */
void PrivateCDAIObjectMPD::ClearMaps()
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	mAdOverrun = 0.0;
	mAdBreakEventTiming.clear();
	std::unordered_map<std::string, AdBreakObject> tmpMap;
	std::swap(mAdBreaks,tmpMap);
	for(auto &adBrkObj: tmpMap)
	{
		auto adNodes = adBrkObj.second.ads;
		if (adNodes)
		{
			for(AdNode &ad: *adNodes)
			{
				SAFE_DELETE(ad.mpd);
			}
		}
	}

	mPeriodMap.clear();
}

/**
 * @brief Places ads using the provided AampMPDParseHelper object.
 * This function is responsible for placing ads using the provided AampMPDParseHelper object.
 *
 * @param AampMPDParseHelperPtr shared_ptr to the AampMPDParseHelper object.
 */
void PrivateCDAIObjectMPD::PlaceAds(AampMPDParseHelperPtr adMPDParseHelper)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	//Some Ad is still waiting for the placement
	const dash::mpd::IMPD* mpd = nullptr;
	if (adMPDParseHelper)
	{
		mpd = adMPDParseHelper->getMPD();
	}
	if(mpd && (-1 != mPlacementObj.curAdIdx) && "" != mPlacementObj.pendingAdbrkId && isAdBreakObjectExist(mPlacementObj.pendingAdbrkId))
	{
		AAMPLOG_DEBUG("[CDAI] PlaceAds started for adbreak:%s curAdIdx:%d", mPlacementObj.pendingAdbrkId.c_str(), mPlacementObj.curAdIdx);
		AdBreakObject &abObj = mAdBreaks[mPlacementObj.pendingAdbrkId];
		vector<IPeriod *> periods = mpd->GetPeriods();
		if(!abObj.adjustEndPeriodOffset) // not all ads are placed
		{
			AAMPLOG_DEBUG("[CDAI] Adjusting end period offset for adbreak:%s", mPlacementObj.pendingAdbrkId.c_str());
			bool openPrdFound = false;
			std::string prevOpenperiodId = mPlacementObj.openPeriodId;

			for(int iter = 0; iter < periods.size(); iter++)
			{
				if(abObj.adjustEndPeriodOffset)
				{
					// placement done no need to run for loop now
					break;
				}
				IPeriod* period = periods.at(iter);
				std::string periodId = period->GetId();
				//We need to check, open period is available in the manifest. Else, something wrong
				//While processing the current source period with DAI advertisement we saw multiple
				//open periods in the manifest.
				//So we need to make sure that the player processes only the very next open period
				//even it has multiple periods after the current ad period.
				if(mPlacementObj.openPeriodId == periodId)
				{
					openPrdFound = true;
					if(0 != (prevOpenperiodId.compare(mPlacementObj.openPeriodId)))
					{
						mPeriodMap[mPlacementObj.openPeriodId].filled = true;
						mPlacementObj.curEndNumber = 0;
					}
					prevOpenperiodId =mPlacementObj.openPeriodId;
				}
				else if(openPrdFound)
				{
					if(!currentAdPeriodClosed)
					{
						for(int iter = 0; iter < periods.size(); iter++)
						{
							if(mPlacementObj.openPeriodId == periodId)
							{
								// TODO:[VKB] Need to revisit this logic.
								period = periods.at(iter);
								periodId = period->GetId();
							}
						}
					}
					else if (currentAdPeriodClosed && adMPDParseHelper->aamp_GetPeriodDuration(iter, 0) > 0)
					{
						currentAdPeriodClosed = false;
						if(0 != (prevOpenperiodId.compare(mPlacementObj.openPeriodId)))
						{
							AAMPLOG_INFO("[CDAI]Previous openPeriod ended. New period(%s) in the adbreak will be the new open period",periodId.c_str());
							//Previous openPeriod ended. New period in the adbreak will be the new open period
							mPeriodMap[mPlacementObj.openPeriodId].filled = true;
							mPlacementObj.openPeriodId = periodId;
							prevOpenperiodId = periodId;
							mPlacementObj.curEndNumber = 0;
						}
					}
					else
					{
						// Empty period may come early; excluding them
						continue;
					}
				}

				if(openPrdFound && -1 != mPlacementObj.curAdIdx && (mPlacementObj.openPeriodId == periodId))
				{
					int64_t periodDelta = static_cast<int64_t>(adMPDParseHelper->GetPeriodNewContentDurationMs(period, mPlacementObj.curEndNumber));
					int64_t currPeriodDur = static_cast<int64_t>(adMPDParseHelper->aamp_GetPeriodDuration(iter, 0));
					if (periodDelta < 0)
					{
						periodDelta = 0;
					}
					if (currPeriodDur < 0)
					{
						currPeriodDur = 0;
					}
					int64_t nextPeriodDur = -1;
					int nextPeriodIter = iter+1;
					// Find the next non-empty period if available
					for (; nextPeriodIter < periods.size(); nextPeriodIter++)
					{
						int64_t duration = static_cast<int64_t>(adMPDParseHelper->aamp_GetPeriodDuration(nextPeriodIter, 0));
						if (duration > 0)
						{
							nextPeriodDur = duration;
							break;
						}
					}
					Period2AdData& p2AdData = mPeriodMap[periodId];

					if("" == p2AdData.adBreakId)
					{
						//New period opened
						p2AdData.adBreakId = mPlacementObj.pendingAdbrkId;
						p2AdData.offset2Ad[0] = AdOnPeriod{mPlacementObj.curAdIdx,mPlacementObj.adNextOffset};
					}
					p2AdData.duration += periodDelta;
					int64_t diffInDurationMs = currPeriodDur - p2AdData.duration;
					if(diffInDurationMs > 0)
					{
						AAMPLOG_WARN("[CDAI] Resetting p2AdData.duration!! periodId:%s diff: %" PRId64 " periodDuration:%" PRId64 " p2AdData.duration:%" PRIu64 ,
								periodId.c_str(), diffInDurationMs, currPeriodDur, p2AdData.duration);
						periodDelta += diffInDurationMs;
						p2AdData.duration += diffInDurationMs;
					}
					AAMPLOG_INFO("periodDelta = %" PRId64 " p2AdData.duration = [%" PRIu64 "] mPlacementObj.adNextOffset = %u periodId = %s",periodDelta,p2AdData.duration,mPlacementObj.adNextOffset, periodId.c_str());
					// Check if the immediate next period (even if empty) is the cancel target
					if (!abObj.cancelAtPeriodId.empty() && !mPlacementObj.pendingAdCancel && (iter + 1 < periods.size()))
					{
						IPeriod *immediateNextPeriod = periods.at(iter + 1);
						const std::string &immediateNextPeriodId = immediateNextPeriod->GetId();
						if (abObj.cancelAtPeriodId == immediateNextPeriodId)
						{
							AAMPLOG_INFO("[CDAI] CancelAtPeriodId:%s reached (next period). Setting pendingAdCancel flag.", immediateNextPeriodId.c_str());
							mPlacementObj.pendingAdCancel = true;
						}
					}
					bool sourceAdDurationMismatch = false;
					if ((periodDelta == 0) && (nextPeriodDur > 0))
					{
						IPeriod* nextPeriod = periods.at(nextPeriodIter);
						if (nextPeriod)
						{
							// Next period was not available earlier when the adIdx was incremented, now the next period is present
							// Move onto next period to be placed
							if (mPlacementObj.pendingAdCancel)
							{
								AAMPLOG_DEBUG("[CDAI] Next period with fragments found. Trimming current ad and invalidating remaining ads.");
								// Trim the current ad duration to what has been placed so far
								abObj.ads->at(mPlacementObj.curAdIdx).duration = mPlacementObj.adNextOffset;
								// Mark the ad as placed to stop further placement
								abObj.ads->at(mPlacementObj.curAdIdx).placed = true;
								abObj.ads->at(mPlacementObj.curAdIdx).cancelled = true;
								abObj.ads->at(mPlacementObj.curAdIdx).placedDuration = mPlacementObj.adNextOffset;
								mPlacementObj.adNextOffset = 0;

								// Invalidate all remaining ads in the break so playback state machine skips them
								for (int idx = mPlacementObj.curAdIdx + 1; idx < abObj.ads->size(); idx++)
								{
									abObj.ads->at(idx).placed = true;
									abObj.ads->at(idx).invalid = true;
								}

								// Player ready to process next period
								currentAdPeriodClosed = true;
								// Set ad break end markers at the period boundary
								setAdMarkers(p2AdData.duration, periodDelta);
								AAMPLOG_INFO("[CDAI] Ad truncated at period boundary with fragments. Ad duration adjusted to %" PRIu64 " ms", abObj.ads->at(mPlacementObj.curAdIdx).duration);
								// Clear the pending cancel flag
								mPlacementObj.pendingAdCancel = false;
								// Signal completion of ad break placement
								break;
							}
							else if (mPlacementObj.waitForNextPeriod)
							{
								// Confirm the current ad is completely placed otherwise log an error. AD should be completely placed at this point.
								if ((abObj.ads->at(mPlacementObj.curAdIdx).duration - mPlacementObj.adNextOffset) != 0)
								{
									AAMPLOG_ERR("[CDAI] Error while placing ad[id:%s dur:%" PRIu64 "], remaining:%d to place, but skipping to next ad",
										abObj.ads->at(mPlacementObj.curAdIdx).adId.c_str(), abObj.ads->at(mPlacementObj.curAdIdx).duration,
										static_cast<int>(abObj.ads->at(mPlacementObj.curAdIdx).duration - mPlacementObj.adNextOffset));
								}
								// Mark the current ad as placed.
								abObj.ads->at(mPlacementObj.curAdIdx).placed = true;
								// Player ready to process next period
								currentAdPeriodClosed = true;
								// Getting the next valid ad to get placed by iterating through the ad break
								if (true == GetNextAdInBreakToPlace())
								{
									// curAdIdx is updated in GetNextAdInBreakToPlace
									AdNode &currAd = abObj.ads->at(mPlacementObj.curAdIdx);
									const std::string &nextPeriodId = nextPeriod->GetId();
									UpdateNextPeriodAdPlacement(nextPeriod, 0);
									if("" == currAd.basePeriodId)
									{
										//This ad started placing from the beginning
										currAd.basePeriodId = nextPeriodId;
										currAd.basePeriodOffset = 0;
										AAMPLOG_INFO("[CDAI]currAd.basePeriodId:%s, currAd.basePeriodOffset:%d", currAd.basePeriodId.c_str(), currAd.basePeriodOffset);
									}
									// The ad placement has moved to the next period, set split period marker.
									abObj.mSplitPeriod = true;
								}
								else
								{
									AAMPLOG_ERR("[CDAI] Reached the end of ads[size:%zu] in adbreak[%s], not expected", abObj.ads->size(), mPlacementObj.pendingAdbrkId.c_str());
								}
								// Re-run the loop to start placing ad in the next period.
								continue;
							}
							AAMPLOG_INFO("nextPeriod:%s nextPeriodDur:%" PRId64 " currPeriodDur:%" PRId64 " adDuration:%" PRIu64 "", nextPeriod->GetId().c_str(), nextPeriodDur, currPeriodDur, abObj.ads->at(mPlacementObj.curAdIdx).duration);

							// Ad duration remaining to be placed for this ad break. adStartOffset signifies the starting offset of ad in the current period
							int64_t adDurationToPlaceInBreak = GetRemainingAdDurationInBreak(mPlacementObj.pendingAdbrkId, mPlacementObj.curAdIdx, mPlacementObj.adStartOffset);
							// This is the duration that is available in the current period, after deducting already placed duration of ads if any.
							// If periodDurationAvailable is not matching adDurationToPlaceInBreak, then its a split period case
							int64_t periodDurationAvailable = currPeriodDur;
							if( abObj.ads )
							{
								//Adjusting periodDurationAvailable only if ad's base periodId
								//matches the current periodId.This avoid incorrect calculation in split period cases
								//where an ad spans next into the next period which could otherwise result in a negative value.
								if( abObj.ads->at(mPlacementObj.curAdIdx).basePeriodId == periodId )
								{
									periodDurationAvailable -= abObj.ads->at(mPlacementObj.curAdIdx).basePeriodOffset;
									if (periodDurationAvailable < 0)
									{
										periodDurationAvailable = 0;
									}
								}
							}
							if((nextPeriodDur > 0) && ((periodDurationAvailable >= 0) && (periodDurationAvailable <= adDurationToPlaceInBreak)))
							{
								AAMPLOG_INFO("nextPeriodDur = %" PRId64 " currPeriodDur = %" PRId64 " curAd.duration = [%" PRIu64 "] periodDurationAvailable:%" PRId64" adDurationToPlaceInBreak:%" PRId64 "",
									nextPeriodDur,currPeriodDur,abObj.ads->at(mPlacementObj.curAdIdx).duration, periodDurationAvailable, adDurationToPlaceInBreak);
								sourceAdDurationMismatch = true;
								// An ad exceeding the current period duration by more than 2 seconds is considered a split period
								// Source period duration should be more than tiny period to be treated as split period
								// If the tiny period just happens to be within a split period, then split period marker will be set which is expected as of now
								if ((currPeriodDur > THRESHOLD_TOIGNORE_TINYPERIOD) && ((periodDurationAvailable + OFFSET_ALIGN_FACTOR) < adDurationToPlaceInBreak))
								{
									abObj.mSplitPeriod = true;
								}
							}
						}
					}
					while(periodDelta > 0 || sourceAdDurationMismatch)
					{
						if( !abObj.ads )
						{
							AAMPLOG_WARN("abObj.ads=nullptr");
							break;
						}
						AdNode &curAd = abObj.ads->at(mPlacementObj.curAdIdx);
						AAMPLOG_INFO("curAd.duration = [%" PRIu64 "]",curAd.duration);
						if(periodDelta < (curAd.duration - mPlacementObj.adNextOffset))
						{
							mPlacementObj.adNextOffset += periodDelta;
							curAd.placedDuration = mPlacementObj.adNextOffset;
							if(sourceAdDurationMismatch)
							{
								IPeriod* nextPeriod = periods.at(nextPeriodIter);
								// check if the current source period duration < current period ad duration and it is lest than offset factor
								AAMPLOG_INFO("nextperiod : %s with valid duration  available",nextPeriod->GetId().c_str());
								AAMPLOG_INFO("currPeriodDur : [%" PRId64 "] curAd.duration : %" PRIu64 " periodDelta : %" PRId64 " mPlacementObj.adNextOffset:%u diff : %" PRIu64 ,
									currPeriodDur, curAd.duration, periodDelta, mPlacementObj.adNextOffset, (curAd.duration - mPlacementObj.adNextOffset));
								//Player ready to  process next period
								currentAdPeriodClosed = true;
								// If this is a split period case, we need to update nextperiod as the open period, so that we can continue placement
								if(abObj.mSplitPeriod)
								{
									UpdateNextPeriodAdPlacement(nextPeriod, mPlacementObj.adNextOffset);
								}
								else
								{
									// this is the case where ad is greater than source period but within OFFSET_ALIGN_FACTOR, so place ad
									curAd.placed = true;
									//Place the end markers of adbreak
									setAdMarkers(p2AdData.duration,periodDelta);
									if (p2AdData.duration > THRESHOLD_TOIGNORE_TINYPERIOD)
									{
										AAMPLOG_INFO("[CDAI] Source period[%s] duration is less than CDAI Ad. Mark as placed, end period:%s end period offset:%" PRIu64 " adjustEndPeriodOffset:%d",
											periodId.c_str(), nextPeriod->GetId().c_str(), abObj.endPeriodOffset, abObj.adjustEndPeriodOffset);
									}
									else
									{
										AAMPLOG_WARN("[CDAI] Detected tiny period[id:%s dur:%" PRIu64 "] with ad[numads:%zu adsdur:%" PRIu32 "], not expected, setting ads to invalid",
											periodId.c_str(), p2AdData.duration, abObj.ads->size(), abObj.adsDuration);
										// Mark all the ads in the break as invalid, so that we don't play this break.
										// Split period case will not enter here!
										for (int idx = 0; idx < abObj.ads->size(); idx++)
										{
											// We need not invalidate the ad entries once we fix FetcherLoop to pick tiny period
											abObj.ads->at(idx).placed = true;
											abObj.ads->at(idx).invalid = true;
										}
									}
								}
								break;
							}
							else
							{
								periodDelta = 0;
							}
						}
						//Player should mark the ad as placed if delta is greater than or equal to the difference of the ad duration and offset.
						else if(periodDelta >= curAd.duration - mPlacementObj.adNextOffset)
						{
							// Find the duration to be placed for the current ad (not adbreaks duration)
							int64_t remainingAdDuration = (curAd.duration - mPlacementObj.adNextOffset);
							if (remainingAdDuration >= 0)
							{
								// Adjust the params for the current ad
								mPlacementObj.adNextOffset += remainingAdDuration;
								curAd.placedDuration = mPlacementObj.adNextOffset;
								periodDelta -= remainingAdDuration;
							}
							else
							{
								AAMPLOG_ERR("[CDAI] remainingAdDuration[%" PRId64 "] is -ve, not expected, adDuration:%" PRIu64 " nextOffset:%" PRIu32 ,
									remainingAdDuration, curAd.duration, mPlacementObj.adNextOffset);
							}
							sourceAdDurationMismatch = false;
							// If another ad exists in this ad break
							if(mPlacementObj.curAdIdx+1 < abObj.ads->size())
							{
								// This case is added as part of split period. If periodDelta reaches zero, after the current ad is placed
								// it could be a period end or not and this is not clear at this moment. So we will delay setting the placed flag
								// If periodDelta is greater than zero, we can definitely start placing next ad.
								if (periodDelta > 0)
								{
									// Current Ad completely placed. But more space available in the current period for next Ad
									// Once marked as placed, we need to update the basePeriodOffset of next ad.
									curAd.placed = true;
									// Getting the next valid ad to be placed by iterating through the ads
									if (true == GetNextAdInBreakToPlace())
									{
										AdNode &nextAd = abObj.ads->at(mPlacementObj.curAdIdx);
										if("" == nextAd.basePeriodId)
										{
											// Next ad started placing
											nextAd.basePeriodId = periodId;
											nextAd.basePeriodOffset = (int)(p2AdData.duration - periodDelta);
											AAMPLOG_INFO("[CDAI]nextAd.basePeriodId:%s, nextAd.basePeriodOffset:%d", nextAd.basePeriodId.c_str(), nextAd.basePeriodOffset);
											int offsetKey = nextAd.basePeriodOffset;
											offsetKey = offsetKey - (offsetKey%OFFSET_ALIGN_FACTOR);
											// At offsetKey of the period, new Ad starts placing
											p2AdData.offset2Ad[offsetKey] = AdOnPeriod{mPlacementObj.curAdIdx,0};
										}
										mPlacementObj.adStartOffset = 0;
									}
								}
								else if (periodDelta == 0)
								{
									// Next period is not available. Update flag to wait
									// If the current period updates in the next iteration we will be able to start placing the next ad
									// If the next period is available or updated in the next iteration, we need to change open period to next period
									mPlacementObj.waitForNextPeriod = true;
								}
							}
							else
							{
								curAd.placed = true;
								//Player ready to  process next period
								currentAdPeriodClosed = true;
								// basically a no-op
								mPlacementObj.curAdIdx++;
								mPlacementObj.adNextOffset = 0;
								// No ads left to place. lets mark the adbreak as complete
								setAdMarkers(p2AdData.duration,periodDelta);
								AAMPLOG_INFO("[CDAI] Current Ad completely placed.end period:%s end period offset:%" PRIu64 " adjustEndPeriodOffset:%d",periodId.c_str(),abObj.endPeriodOffset,abObj.adjustEndPeriodOffset);
								//Remember segment number when the Ad ends so we know when subsequent segments added
								mWaitForManifestUpdate = mPlacementObj.curEndNumber;
								break;
							}
						}
						else
						{
							//No more ads to place & No sufficient space to finalize. Wait for next period/next mpd refresh.
							break;
						}
					}
				}
			}
		}
		// Make endPeriodOffset adjustment
		if(abObj.adjustEndPeriodOffset)
		{
			bool endPeriodFound = false;
			int iter =0;

			for(iter = 0; iter < periods.size(); iter++)
			{
				const std::string &periodId = periods.at(iter)->GetId();
				//We need to check, end period is available in the manifest. Else, something wrong
				if(abObj.endPeriodId == periodId)
				{
					endPeriodFound = true;
					break;
				}
			}
			// something wrong keep the end-period positions same and proceed.
			if(false == endPeriodFound)
			{
				abObj.adjustEndPeriodOffset = false;
				abObj.mAdBreakPlaced = true;
				AAMPLOG_WARN("[CDAI] Couldn't adjust offset [endPeriodNotFound]");
			}
			else
			{
				//Inserted Ads finishes in < 4 seconds of new period (inside the adbreak) : Play-head goes to the period’s beginning.
				if(abObj.endPeriodOffset < 2*OFFSET_ALIGN_FACTOR)
				{
					// done with Adjustment
					abObj.adjustEndPeriodOffset = false;
					//Aligning the last period
					abObj.endPeriodOffset = 0;
					abObj.mAdBreakPlaced = true;
					//Resetting the period with small out-lier.
					mPeriodMap[abObj.endPeriodId] = Period2AdData();
					AAMPLOG_INFO("[CDAI] Adjusted endperiodOffset");
				}
				else
				{
					// get current period duration
					uint64_t currPeriodDuration = adMPDParseHelper->GetPeriodDurationFromStart(iter);
					int64_t diff = static_cast<int64_t>(currPeriodDuration) - static_cast<int64_t>(abObj.endPeriodOffset);
					//Take copy because we do not want to change the value of mWaitForManifestUpdate via pass by ref.
					uint64_t WaitForManifestUpdate_copy = mWaitForManifestUpdate;
					int64_t periodDelta = static_cast<int64_t>(adMPDParseHelper->GetPeriodNewContentDurationMs(periods.at(iter), WaitForManifestUpdate_copy));

					// Unfilled time remaining in the SCTE break after all ads are placed
					// (positive = break has leftover time, negative = ads exceeded the break).
					// brkDuration is the SCTE break duration; adsDuration is the cumulative
					// duration of ads placed so far (starts at 0, incremented per ad in SetAlternateContents).
					int64_t unfilledBreakTimeMs = static_cast<int64_t>(abObj.brkDuration) - static_cast<int64_t>(abObj.adsDuration);
					if ( currPeriodDuration == 0 && (periodDelta < OFFSET_ALIGN_FACTOR || (unfilledBreakTimeMs > 0 && unfilledBreakTimeMs < OFFSET_ALIGN_FACTOR)) )
					{
						// Cannot determine the duration of the period where the ads were inserted because the start time of
						// the following period is not available.
						// AND either:
						// a) less than 2Sec of segments has been added to the period since the AD finished, OR
						// b) between 0 and 2Sec of the SCTE break was left unfilled after ad placement (ad short by < 2s).
						//    When unfilledBreakTimeMs == 0 (exact fill) or negative (ad longer than break), fall through
						//    to the else branch so placement completes rather than waiting indefinitely.
						// This may be for a couple of reasons
						// 1) The current period duration is significantly longer that the inserted ADs
						// 2) Just closing the current period and the next period start not added to manifest.

						// For static manifests the last period has no following period, so
						// currPeriodDuration will always be 0 and periodDelta will always be 0.
						// In that case (post-roll ad), treat placement as complete immediately.
						if (iter == (int)periods.size() - 1 && !adMPDParseHelper->IsLiveManifest())
						{
							abObj.adjustEndPeriodOffset = false;
							abObj.mAdBreakPlaced = true;
							abObj.mIsPostRollAdBreak = true;
							AAMPLOG_INFO("[CDAI] Last period in static manifest (post-roll): placement done for period %s offset %" PRIu64,
								periods.at(iter)->GetId().c_str(), abObj.endPeriodOffset);
						}
						else
						{
							AAMPLOG_INFO("[CDAI] Next period start not available. Waiting at currentPeriod %s periodDelta %" PRIi64,
								periods.at(iter)->GetId().c_str(), periodDelta);
						}

					}
					else if (currPeriodDuration != 0 && diff < OFFSET_ALIGN_FACTOR )
					{
						// Ads have finished close to end of the period

						auto nextPeriod = periods.at(iter);
						// done with Adjustment
						abObj.adjustEndPeriodOffset = false;
						// Aligning to next period start
						abObj.endPeriodOffset = 0;
						abObj.endPeriodId = nextPeriod->GetId();
						abObj.mAdBreakPlaced = true;
						AAMPLOG_INFO("[CDAI] diff %" PRIi64 " close to period end duration %" PRIu64 ",Aligning to next-period:%s",
									 diff, currPeriodDuration, abObj.endPeriodId.c_str());
					}
					// --> Inserted Ads finishes >= 2 seconds in current period : Channel playback starts from that position in the current period.
					// OR we do not know when current period ends, have not established duration
					else
					{
						AAMPLOG_INFO("[CDAI] diff %" PRIi64 " NOT close to period end, endPeriodId:%s duration %" PRIu64 " periodDelta %" PRIi64,
							diff, abObj.endPeriodId.c_str(), currPeriodDuration, periodDelta);
						// done with Adjustment
						abObj.adjustEndPeriodOffset = false;
						// adbrk duration not equal to src period duration continue to play source period for remaining duration
						abObj.mAdBreakPlaced = true;
					}
				}
			}
			// Finished placing all ads, now print the placement data and update mPlacementObj.
			if(!abObj.adjustEndPeriodOffset)
			{
				mPlacementObj.curAdIdx = -1;
				if (abObj.mSplitPeriod)
				{
					std::stringstream splitStr;
					for(auto it = mPeriodMap.begin();it != mPeriodMap.end();it++)
					{
						if(it->second.adBreakId == mPlacementObj.pendingAdbrkId)
						{
							splitStr<<it->first<<"-"<<it->second.duration<<",";
						}
					}
					for(int k=0;k<abObj.ads->size();k++)
					{
						splitStr<<abObj.ads->at(k).adId<<"-"<<abObj.ads->at(k).duration;
						if (k != (abObj.ads->size() - 1))
						{
							splitStr<<",";
						}
					}
					AAMPLOG_MIL("[CDAI] Detected split period: %s", splitStr.str().c_str());
				}
				//Printing the placement positions. Long log lines get truncated
				std::stringstream ss;
				ss<<"{AdbreakId: "<<mPlacementObj.pendingAdbrkId;
				ss<<", duration: "<<abObj.adsDuration;
				ss<<", endPeriodId: "<<abObj.endPeriodId;
				ss<<", endPeriodOffset: "<<abObj.endPeriodOffset;
				ss<<", #Ads: "<<abObj.ads->size() << ",[";
				for(int k=0;k<abObj.ads->size();k++)
				{
					AdNode &ad = abObj.ads->at(k);
					ss<<"\n{AdIdx:"<<k <<",AdId:"<<ad.adId<<",duration:"<<ad.duration<<",basePeriodId:"<<ad.basePeriodId<<", basePeriodOffset:"<<ad.basePeriodOffset<<"},";
				}
				ss<<"],\nUnderlyingPeriods:[ ";
				for(auto it = mPeriodMap.begin();it != mPeriodMap.end();it++)
				{
					if(it->second.adBreakId == mPlacementObj.pendingAdbrkId)
					{
						ss<<"\n{PeriodId:"<<it->first<<", duration:"<<it->second.duration;
						for(auto pit = it->second.offset2Ad.begin(); pit != it->second.offset2Ad.end() ;pit++)
						{
							ss<<", offset["<<pit->first<<"]=> Ad["<<pit->second.adIdx<<"@"<<pit->second.adStartOffset<<"]";
						}
					}
				}
				ss<<"]}";
				AAMPLOG_MIL("[CDAI] Placement Done: %s.",  ss.str().c_str());

			}
		}
		if(-1 == mPlacementObj.curAdIdx)
		{
			if(mAdtoInsertInNextBreakVec.empty())
			{
				mPlacementObj.pendingAdbrkId = "";
				mPlacementObj.openPeriodId = "";
				mPlacementObj.curEndNumber = 0;
				mPlacementObj.adNextOffset = 0;
			}
			else
			{
				// Current ad break finished and the next ad break is available.
				// Remove the placementObj, as it is completely placed
				std::string adBreakIdToRemove = mPlacementObj.pendingAdbrkId;
				if(!mAdtoInsertInNextBreakVec.empty())
				{
					mPlacementObj = UpdatePlacementObj(mPlacementObj.pendingAdbrkId, abObj.endPeriodId);
					// Remove the placement object that was placed completely
					RemovePlacementObj(std::move(adBreakIdToRemove));
				}
				AAMPLOG_INFO("[CDAI] num of adbrks avail: %zu", mAdtoInsertInNextBreakVec.size());
			}
		}
	}
	else
	{
		AAMPLOG_DEBUG("[CDAI] PlaceAds skipped. mpd:%p, curAdIdx:%d, pendingAdbrkId:%s, isAdBreakObjectExist:%d",
			mpd, mPlacementObj.curAdIdx, mPlacementObj.pendingAdbrkId.c_str(), isAdBreakObjectExist(mPlacementObj.pendingAdbrkId));
	}
}

/**
 * @brief Updates ad placement details for the next period in the MPD.
 * @param[in] nextPeriod next period pointer
 * @param[in] adStartOffset Starting offset for the ad in the next period.
 */
void PrivateCDAIObjectMPD::UpdateNextPeriodAdPlacement(IPeriod* nextPeriod, uint32_t adStartOffset)
{
	if (nextPeriod)
	{
		const std::string &nextPeriodId = nextPeriod->GetId();
		// In split period, if an adbreak object exist for next period with valid ad duration, log an error. This is not expected
		if (isAdBreakObjectExist(nextPeriodId) && mAdBreaks[nextPeriodId].adsDuration > 0)
		{
			// Lock the mutex, so we can delete this entry
			std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
			const auto& adBreakObj = mAdBreaks[nextPeriodId];
			AAMPLOG_ERR("[CDAI] Detected ads for next period[id:%s, breakdur:%" PRIu32 ", numads:%zu] in split periods, not expected",
				nextPeriodId.c_str(), adBreakObj.brkDuration, adBreakObj.ads->size());
			{
				std::stringstream ss;
				for(int k=0;k<adBreakObj.ads->size();k++)
				{
					AdNode &ad = adBreakObj.ads->at(k);
					ss<<"{AdIdx:"<<k <<",AdId:"<<ad.adId<<",duration:"<<ad.duration<<",basePeriodId:"<<ad.basePeriodId<<", basePeriodOffset:"<<ad.basePeriodOffset<<"},";
					AAMPLOG_ERR("[CDAI] Removing ad break %s", ss.str().c_str());
				}
			}
			mAdBreaks.erase(nextPeriodId);
		}
		InsertToPeriodMap(nextPeriod);
		// Update the period2AdData entries for nextPeriod
		Period2AdData& nextP2AdData = mPeriodMap[nextPeriodId];
		nextP2AdData.adBreakId = mPlacementObj.pendingAdbrkId;
		nextP2AdData.offset2Ad[0] = AdOnPeriod{mPlacementObj.curAdIdx,mPlacementObj.adNextOffset};

		// Update the placement object to nextPeriod
		mPlacementObj.openPeriodId = nextPeriod->GetId();
		mPlacementObj.curEndNumber = 0;
		mPlacementObj.adStartOffset = adStartOffset;
	}
}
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
int PrivateCDAIObjectMPD::CheckForAdStart(const float &rate, bool init, const std::string &periodId, double offSet, std::string &breakId, double &adOffset)
{
	int adIdx = -1;
	auto pit = mPeriodMap.find(periodId);
	if(mPeriodMap.end() != pit && !(pit->second.adBreakId.empty()) && !mAdBreaks[periodId].invalid)
	{
		Period2AdData &curP2Ad = pit->second;
		if(isAdBreakObjectExist(curP2Ad.adBreakId))
		{
			breakId = curP2Ad.adBreakId;
			AdBreakObject &abObj = mAdBreaks[breakId];
			// seamLess is a faster way to iterate through the offset2Ad map. In this case, the offSet will be exactly or closer to the adStartOffset
			// For discrete playback, we need to iterate through the offset2Ad map to find the right ad
			bool seamLess = init?false:(AAMP_NORMAL_PLAY_RATE == rate);
			if(seamLess)
			{
				int floorKey = (int)(offSet * 1000);
				floorKey = floorKey - (floorKey%OFFSET_ALIGN_FACTOR);
				auto adIt = curP2Ad.offset2Ad.find(floorKey);
				if(curP2Ad.offset2Ad.end() == adIt)
				{
					//Need in cases like the current offset=29.5sec, next adAdSart=30.0sec
					int ceilKey = floorKey + OFFSET_ALIGN_FACTOR;
					adIt = curP2Ad.offset2Ad.find(ceilKey);
				}

				if((curP2Ad.offset2Ad.end() != adIt) && (0 == adIt->second.adStartOffset))
				{
					//Considering only Ad start
					adIdx = adIt->second.adIdx;
					adOffset = 0;
				}
			}
			else	//Discrete playback
			{
				uint64_t key = (uint64_t)(offSet * 1000);
				uint64_t start = 0;
				uint64_t end = curP2Ad.duration;
				if(periodId ==  abObj.endPeriodId)
				{
					// This adbreak was placed completely, so endPeriodOffset can be used which will be more accurate than curP2Ad.duration
					end = abObj.endPeriodOffset;	//No need to look beyond the adbreakEnd
				}
				if( ( (key >= start) && (key < end) ) ||
				    ( (rate < AAMP_RATE_PAUSE) && (key == end) )
				  )
				{
					//Yes, Key is in Adbreak. Find which Ad.
					for(auto it = curP2Ad.offset2Ad.begin(); it != curP2Ad.offset2Ad.end(); it++)
					{
						if(key >= it->first)
						{
							adIdx = it->second.adIdx;
							adOffset = (double)(((key - it->first)/1000) + (it->second.adStartOffset/1000));
						}
						else
						{
							break;
						}
					}
				}
			}

			if(rate >= AAMP_NORMAL_PLAY_RATE && (-1 == adIdx) && (abObj.endPeriodId == periodId) && (uint64_t)(offSet*1000) >= abObj.endPeriodOffset)
			{
				//AdState should not stick to IN_ADBREAK after Adbreak ends.
				breakId = "";
			}
		}
		else
		{
			AAMPLOG_INFO("[CDAI] AdBreak not found for periodId:%s adBreakId:%s", periodId.c_str(), curP2Ad.adBreakId.c_str());
		}
		//reset the placementObj to current playing AdBreakId if it is not placed
		if((adIdx != -1 && !breakId.empty()) && (mPlacementObj.pendingAdbrkId != curP2Ad.adBreakId))
		{
			AAMPLOG_INFO("[CDAI] PlacementObj pendingAdbrkId(%s) and current period's(%s) adbreak(%s) not equal",
					mPlacementObj.pendingAdbrkId.c_str(), periodId.c_str(), curP2Ad.adBreakId.c_str());
			AdBreakObject &abObj = mAdBreaks[curP2Ad.adBreakId];
			AdNode &curAd = abObj.ads->at(adIdx);
			if(!curAd.placed)
			{
				for(const auto& placementObj: mAdtoInsertInNextBreakVec)
				{
					if(curP2Ad.adBreakId == placementObj.pendingAdbrkId)
					{
						mPlacementObj = placementObj;
						AAMPLOG_INFO("[CDAI] change in pending AdBrkId to (%s) ",mPlacementObj.pendingAdbrkId.c_str());
						break;
					}
				}
			}
		}
		AAMPLOG_INFO("[CDAI] CheckForAdStart for periodId:%s offset:%.2f found adIdx:%d breakId:%s adOffset:%.2f", periodId.c_str(), offSet, adIdx, breakId.c_str(), adOffset);
	}
	return adIdx;
}

/**
 * @brief Checking to see if the position in a period corresponds to an end of Ad playback or not
 */
bool PrivateCDAIObjectMPD::CheckForAdTerminate(double currOffset)
{
	if (currOffset > 0)
	{
		uint64_t fragOffset = (uint64_t)(currOffset * 1000);
		if (mCurAds && (mCurAdIdx < mCurAds->size()))
		{
			if (fragOffset >= mCurAds->at(mCurAdIdx).duration + (mCurAds->at(mCurAdIdx).cancelled ? 0 : OFFSET_ALIGN_FACTOR))
			{
				//Current Ad is playing beyond the AdBreak + OFFSET_ALIGN_FACTOR
				return true;
			}
		}
	}
	return false;
}

/**
 * @brief Checking to see if a period has Adbreak
 */
bool PrivateCDAIObjectMPD::isPeriodInAdbreak(const std::string &periodId)
{
	return !(mPeriodMap[periodId].adBreakId.empty());
}

/**
 * @fn GetAdMPD
 *
 * @param[in]  url - Ad manifest's URL
 * @param[out] finalManifest - Is final MPD or the final MPD should be downloaded later
 * @param[out] http_error - http error code
 * @param[out] downloadTime - Time taken to download the manifest
 * @param[out] errorCode - AAMPCDAIError Error code if any.
 * @param[in]  tryFog - Attempt to download from FOG or not
 * @return shared_ptr to the MPD instance
 */
std::shared_ptr<MPD> PrivateCDAIObjectMPD::GetAdMPD(std::string &manifestUrl, bool &finalManifest, int &http_error, double &downloadTime, AAMPCDAIError &errorCode, bool tryFog)
{
	std::shared_ptr<MPD> adMpd;
	std::vector<uint8_t> manifest;
	bool gotManifest = false;
	std::string effectiveUrl;
	gotManifest = GetDaiFile(manifestUrl, eMEDIATYPE_MANIFEST, manifest, effectiveUrl, http_error, &downloadTime);
	if (gotManifest)
	{
		AAMPLOG_TRACE("PrivateCDAIObjectMPD:: manifest download success");
		// Propagate any 302 redirect back to the caller's URL so that all
		// downstream consumers (Period BaseURL injection, adNode.url,
		// fragmentDescriptor.manifestUrl) use the CDN hostname rather than
		// the origin, avoiding a fresh 302 redirect on every fragment request.
		// The FOG path overwrites manifestUrl again so this is safe.
		if (!effectiveUrl.empty() && effectiveUrl != manifestUrl)
		{
			AAMPLOG_INFO("PrivateCDAIObjectMPD:: Ad manifest redirected from [%s] to [%s]",
			             manifestUrl.c_str(), effectiveUrl.c_str());
			manifestUrl = effectiveUrl;
		}
	}
	else if (mAamp->DownloadsAreEnabled())
	{
		AAMPLOG_ERR("PrivateCDAIObjectMPD:: manifest download failed");
	}

	if (gotManifest)
	{
		if(mAamp->mConfig->IsConfigSet(eAAMPConfig_PlayAdFromCDN) && mAamp->mTsbType == "cloud")
		{
			finalManifest = false;
		}
		else
		{
			finalManifest = true;
		}
		std::string manifestStr(reinterpret_cast<const char*>(manifest.data()), manifest.size());
		xmlTextReaderPtr reader = xmlReaderForMemory(manifestStr.c_str(), (int) manifestStr.size(), NULL, NULL, 0);
		if(tryFog && !mAamp->mConfig->IsConfigSet(eAAMPConfig_PlayAdFromCDN) && reader && mIsFogTSB)	//Main content from FOG. Ad is expected from FOG.
		{
			std::string channelUrl = mAamp->GetManifestUrl();	//TODO: Get FOG URL from channel URL
			std::string encodedUrl;
			UrlEncode(effectiveUrl, encodedUrl);
			int ipend = 0;
			for(int slashcnt=0; ipend < channelUrl.length(); ipend++)
			{
				if(channelUrl[ipend] == '/')
				{
					slashcnt++;
					if(slashcnt >= 3)
					{
						break;
					}
				}
			}

			effectiveUrl.assign(channelUrl.c_str(), 0, ipend);
			effectiveUrl.append("/adrec?clientId=FOG_AAMP&recordedUrl=");
			effectiveUrl.append(encodedUrl.c_str());

			std::vector<uint8_t> fogManifest;
			http_error = 0;
			GetDaiFile(effectiveUrl, eMEDIATYPE_MANIFEST, fogManifest, effectiveUrl, http_error, &downloadTime);
			if(200 == http_error || 204 == http_error)
			{
				manifestUrl = std::move(effectiveUrl);
				if(200 == http_error)
				{
					//FOG already has the manifest. Releasing the one from CDN and using FOG's
					xmlFreeTextReader(reader);
					reader = xmlReaderForMemory(reinterpret_cast<const char*>(fogManifest.data()), (int) fogManifest.size(), NULL, NULL, 0);
					manifestStr.assign(reinterpret_cast<const char*>(fogManifest.data()), fogManifest.size());
					manifest = std::move(fogManifest);
				}
				else
				{
					finalManifest = false;
				}
			}
			else
			{
				AAMPLOG_ERR("PrivateCDAIObjectMPD:: FOG manifest download failed with http_error %d", http_error);
				// Optionally, return early or handle as needed
			}

		}
		if (reader != NULL)
		{
			// Cache the init headers before processing the manifest nodes
			if (FetchAndCacheInitHeaders(manifestStr, manifestUrl, errorCode))
			{
				if (xmlTextReaderRead(reader))
				{
					Node *root = MPDProcessNode(&reader, manifestUrl, true);
					if (NULL != root)
					{
						std::vector<Node *> children = root->GetSubNodes();
						for (size_t i = 0; i < children.size(); i++)
						{
							Node *child = children.at(i);
							const std::string &name = child->GetName();
							AAMPLOG_INFO("PrivateCDAIObjectMPD:: child->name %s", name.c_str());
							if (name == "Period")
							{
								AAMPLOG_INFO("PrivateCDAIObjectMPD:: found period");
								std::vector<Node *> children = child->GetSubNodes();
								bool hasBaseUrl = false;
								for (size_t i = 0; i < children.size(); i++)
								{
									if (children.at(i)->GetName() == "BaseURL")
									{
										hasBaseUrl = true;
									}
								}
								if (!hasBaseUrl)
								{
									// BaseUrl not found in the period. Get it from the root and put it in the period
									children = root->GetSubNodes();
									for (size_t i = 0; i < children.size(); i++)
									{
										if (children.at(i)->GetName() == "BaseURL")
										{
											Node *baseUrl = new Node(*children.at(i));
											child->AddSubNode(baseUrl);
											hasBaseUrl = true;
											break;
										}
									}
								}
								if (!hasBaseUrl)
								{
									std::string baseUrlStr = Path::GetDirectoryPath(manifestUrl);
									Node *baseUrl = new Node();
									baseUrl->SetName("BaseURL");
									baseUrl->SetType(Text);
									baseUrl->SetText(baseUrlStr);
									AAMPLOG_INFO("PrivateCDAIObjectMPD:: manual adding BaseURL Node [%p] text %s",
												 baseUrl, baseUrl->GetText().c_str());
									child->AddSubNode(baseUrl);
								}
								break;
							}
						}
						adMpd.reset(root->ToMPD());
						SAFE_DELETE(root);
					}
					else
					{
						AAMPLOG_ERR("Could not create root node");
						errorCode = eCDAI_ERROR_INVALID_MANIFEST;
				}
				}
				else
				{
					errorCode = eCDAI_ERROR_INVALID_MANIFEST;
				AAMPLOG_ERR("xmlTextReaderRead failed");
				}
			}
			xmlFreeTextReader(reader);
		}
		else
		{
			AAMPLOG_ERR("xmlReaderForMemory failed");
			errorCode = eCDAI_ERROR_INVALID_MANIFEST;
		}

		if (AampLogManager::isLogLevelAllowed(eLOGLEVEL_TRACE))
		{ // use printf to avoid 2048 char syslog limitation
			printf("***Ad manifest***:\n\n%.*s\n", (int)manifest.size(), reinterpret_cast<const char*>(manifest.data()) );
		}
	}
	else
	{
		AAMPLOG_ERR("[CDAI]: Error on manifest fetch");
		if (http_error != CURLE_ABORTED_BY_CALLBACK)
		{
			errorCode = (http_error<100)? eCDAI_ERROR_DELIVERY_ERROR : eCDAI_ERROR_DELIVERY_HTTP_ERROR;
		}
	}
	return adMpd;
}

/**
 * @brief Insert to the placement queue if not already present
 * @param[in] periodId Period ID for ad placement
 */
void PrivateCDAIObjectMPD::InsertToPlacementQueue(const std::string& periodId)
{
	if(isPeriodExist(periodId) && mPeriodMap[periodId].offset2Ad.empty())
	{
		//First Ad placement is doing now.
		mPeriodMap[periodId].offset2Ad[0] = AdOnPeriod{0,0};
	}

	// Add entry to mAdtoInsertInNextBreakVec if not already present
	auto placementIter = std::find_if(mAdtoInsertInNextBreakVec.begin(), mAdtoInsertInNextBreakVec.end(),
									[periodId] (const PlacementObj &obj) {
										return obj.pendingAdbrkId == periodId;
									});

	if (placementIter == mAdtoInsertInNextBreakVec.end())
	{
		if(mPlacementObj.curAdIdx == -1)
		{
			mPlacementObj.pendingAdbrkId = periodId;
			mPlacementObj.openPeriodId = periodId;
			mPlacementObj.curEndNumber = 0;
			mPlacementObj.curAdIdx = 0;
			mPlacementObj.adNextOffset = 0;
			mPlacementObj.adStartOffset = 0;
			mPlacementObj.waitForNextPeriod = false;
			mAdtoInsertInNextBreakVec.push_back(mPlacementObj);
			AAMPLOG_WARN("Next available DAI Ad break = %s", periodId.c_str());
		}
		else
		{
			// Add to an array of DAI ad's for B2B substitution
			mAdtoInsertInNextBreakVec.emplace_back(periodId, periodId, 0, 0, 0, 0, false);
		}
	}
}

/**
 * @brief Check if all ads in an adbreak are resolved.
 * @param[in] periodId Ad break ID
 * @return true if all ads in the break are resolved
 */
bool PrivateCDAIObjectMPD::AreAllAdsResolved(const std::string& periodId)
{
	if (!isAdBreakObjectExist(periodId))
	{
		return false;
	}

	const AdBreakObject &adbreakObj = mAdBreaks[periodId];
	if (!adbreakObj.ads || adbreakObj.ads->empty())
	{
		return true;
	}

	for (const auto &node : *adbreakObj.ads)
	{
		if (!node.resolved)
		{
			return false;
		}
	}

	return true;
}

/**
 * @brief Store the latest base-stream MPD parse helper.
 *        Called on every manifest refresh so that FulFillAdObject can call
 *        PlaceAds immediately for static manifest.
 * @param[in] helper Shared pointer to the current AampMPDParseHelper
 */
void PrivateCDAIObjectMPD::SetBaseMPDParseHelper(AampMPDParseHelperPtr helper)
{
	std::lock_guard<std::mutex> lock(mBaseMPDHelperMtx);
	mBaseMPDParseHelper = helper;
}

/**
 * @brief Trigger PlaceAds for static-manifest flow using cached base MPD helper.
 * @param[in] reservationId Reservation/ad break ID
 */
bool PrivateCDAIObjectMPD::AreAllVodAdsResolved()
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	if (mVodAdBreaks.empty())
		return false;
	for (const auto &kv : mVodAdBreaks)
	{
		if (kv.second.cancelled) continue;
		auto abIt = mAdBreaks.find(kv.first);
		bool done = (abIt != mAdBreaks.end() &&
		             abIt->second.ads && !abIt->second.ads->empty() &&
		             (abIt->second.ads->at(0).resolved ||
		              abIt->second.ads->at(0).invalid ||
		              abIt->second.invalid));
		if (!done)
			return false;
	}
	return true;
}

void PrivateCDAIObjectMPD::PlaceAdsForStaticManifest(const std::string& reservationId)
{
	AampMPDParseHelperPtr baseMPDHelper;
	{
		std::lock_guard<std::mutex> helperLock(mBaseMPDHelperMtx);
		baseMPDHelper = mBaseMPDParseHelper;
	}

	if (baseMPDHelper)
	{
		AAMPLOG_INFO("[CDAI] triggering PlaceAds for reservation [%s]", reservationId.c_str());
		PlaceAds(baseMPDHelper);
	}
	else
	{
		AAMPLOG_WARN("[CDAI] deferred placement for reservation [%s] skipped: base MPD helper unavailable", reservationId.c_str());
	}
}

void PrivateCDAIObjectMPD::NotifyIfAllVodAdsResolved(const std::string& reservationId)
{
	if (AreAllVodAdsResolved())
	{
		AAMPLOG_INFO("[CDAI-VOD] All VOD ads resolved after reservation [%s] — signalling manifest thread",
			reservationId.c_str());
		NotifyVodAllAdsResolved();
	}
}

void PrivateCDAIObjectMPD::NotifyVodAllAdsResolved()
{
	std::lock_guard<std::mutex> lock(mVodAllAdsResolvedMtx);
	mVodAllAdsResolvedCV.notify_all();
}

bool PrivateCDAIObjectMPD::GetDaiFile(std::string remoteUrl, AampMediaType mediaType, std::vector<uint8_t> &buffer,
									  std::string &effectiveUrl, int &http_error, double *downloadTimeS)
{
	// remoteUrl is by value: callers pass the same string as effectiveUrl.
	std::lock_guard<std::mutex> lock(mDaiDownloadMtx);
	return mAamp->GetFile(std::move(remoteUrl), mediaType, buffer, effectiveUrl, http_error, downloadTimeS, NULL, eCURLINSTANCE_DAI);
}

/**
 * @fn ValidateAdManifest
 * @brief Validate the ad manifest for basic requirements
 * @param[in] adMPDParseHelper - AampMPDParseHelper reference of the ad manifest
 * @param[in] adErrorCode - Ad error code to be set in case of failure
 */
void PrivateCDAIObjectMPD::ValidateAdManifest(AampMPDParseHelper& adMPDParseHelper, AAMPCDAIError& adErrorCode)
{
	const auto& ad = adMPDParseHelper.getMPD();
	// Check if the ad has exactly one period
	if (ad->GetPeriods().size() != 1)
	{
		adErrorCode = eCDAI_ERROR_INVALID_MEDIA;
	}
	else
	{
		// Use adMPDParseHelper to check for audio and video
		const auto& period = ad->GetPeriods().front();
		if (period->GetAdaptationSets().size() == 0)
		{
			adErrorCode = eCDAI_ERROR_INVALID_MEDIA;
		}
		else
		{
			bool hasVideo = false;
			bool hasAudio = false;
			for (const auto& adaptation : period->GetAdaptationSets())
			{
				if (adMPDParseHelper.IsContentType(adaptation, eMEDIATYPE_VIDEO))
				{
					hasVideo = true;
				}
				if (adMPDParseHelper.IsContentType(adaptation, eMEDIATYPE_AUDIO))
				{
					hasAudio = true;
				}
			}
			if (!hasVideo || !hasAudio)
			{
				adErrorCode = eCDAI_ERROR_INVALID_MEDIA;
			}
		}
	}
}

/**
 * @brief Method for fulfilling the Ad
 *
 * @return bool - true if the Ad is fulfilled successfully
 */
bool PrivateCDAIObjectMPD::FulFillAdObject()
{
	UsingPlayerId playerId(mAamp->mPlayerId);
	bool ret = true;
	bool shouldTriggerPlacement = false;
	std::string placementPeriodId;
	AampMPDParseHelper adMPDParseHelper;
	AAMPCDAIError adErrorCode = eCDAI_ERROR_NONE;
	bool adStatus = false;
	uint64_t startMS = 0;
	uint32_t durationMs = 0;
	bool finalManifest = false;
	int http_error = 0;
	double downloadTime = 0;
	// Held for the whole run so WaitForAdFulfilmentIdle() can wait for this ad.
	std::lock_guard<std::mutex> inFlightLock(mAdFulfillInFlightMtx);
	// Downloads are serialised by mDaiDownloadMtx, not mDaiMtx, so waiters that read ad state under mDaiMtx are not stalled by them.
	std::shared_ptr<MPD> ad = GetAdMPD(mAdFulfillObj.url, finalManifest, http_error, downloadTime, adErrorCode, true);
	std::unique_lock<std::recursive_mutex> lock( mDaiMtx );
	if(ad)
	{
		adMPDParseHelper.Initialize(ad.get());
		ValidateAdManifest(adMPDParseHelper, adErrorCode);
		const auto &periodId = mAdFulfillObj.periodId;
		if(isAdBreakObjectExist(periodId))	// Ad has periods && ensuring that the adbreak still exists
		{
			auto &adbreakObj = mAdBreaks[periodId];
			AdNodeVectorPtr adBreakAssets = adbreakObj.ads;
			if (adErrorCode == eCDAI_ERROR_NONE)
			{
				durationMs = (uint32_t)adMPDParseHelper.GetDurationFromRepresentation();

				startMS = adbreakObj.adsDuration;
				uint32_t availSpace = (uint32_t)(adbreakObj.brkDuration - startMS);
				// Excess up to OFFSET_ALIGN_FACTOR is observed slack in the ad durations and plays in full.
				if(availSpace + OFFSET_ALIGN_FACTOR < durationMs)
				{
					AAMPLOG_MIL("Adbreak's available space[%u] < Ad's Duration[%u]. Trimming the Ad.",  availSpace, durationMs);
					durationMs = availSpace;
				}
				adbreakObj.adsDuration += durationMs;
			}

			if(!finalManifest)
			{
				AAMPLOG_INFO("Final manifest to be downloaded from the FOG later. Deleting the manifest got from CDN.");
				ad.reset();
				adMPDParseHelper.Clear();
			}
			if (!adBreakAssets->empty())
			{
				// Find the right AdNode from adBreakAssets based on mAdFulfillObj.adId
				for (int iter=0; iter<adBreakAssets->size(); iter++)
				{
					AdNode &node = adBreakAssets->at(iter);
					if (node.adId == mAdFulfillObj.adId)
					{
						// If ad marked invalid, sent ad resolved with error
						if (node.invalid)
						{
							adErrorCode = eCDAI_ERROR_DELIVERY_TIMEOUT;
							adStatus = false;
						}
						else
						{
							// If any error encountered during ad MPD validation, mark the ad as invalid
							if (adErrorCode != eCDAI_ERROR_NONE)
							{
								node.invalid = true;
							}
							else
							{
								// Insert to placement queue (live CDAI / TSB).
								// For VOD CDAI breaks there is no TSB: mark ad and break
								// as placed immediately so the state machine can proceed.
								if (IsVodAdBreak(periodId))
								{
									node.placed = true;
									adbreakObj.mAdBreakPlaced = true;
									AAMPLOG_INFO("[CDAI-VOD] Ad id=%s placed immediately (no TSB for VOD)",
										mAdFulfillObj.adId.c_str());
								}
								else
								{
									InsertToPlacementQueue(periodId);
								}
								adStatus = true;
							}
						}
						// Set node properties before calling PlaceAds so that
						// PlaceAds sees the correct ad duration.
						node.mpd = ad;
						node.duration = durationMs;
						if (iter == 0)
						{
							node.basePeriodId = periodId;
							node.basePeriodOffset = 0;
						}
						else
						{
							// For subsequent ads in an adbreak, basePeriodId and basePeriodOffset will be filled on placement
							node.basePeriodId = "";
							node.basePeriodOffset = -1;
						}
						node.url = mAdFulfillObj.url;
						node.resolved = true;
						break;
					}
				}
				// Resolve the full adbreak object, this is used for conditional wait if it was primarily waiting on this ad
				adbreakObj.resolved = true;
				if (adbreakObj.reservationComplete && AreAllAdsResolved(periodId))
				{
					shouldTriggerPlacement = true;
					placementPeriodId = periodId;
				}
			}
			else
			{
				adErrorCode = eCDAI_ERROR_UNKNOWN;
				AAMPLOG_WARN("AdBreakAssets is empty. Skip adding new ad, maybe a BUG in fulfill queue.");
			}
			AAMPLOG_MIL("New Ad successfully for periodId : %s added[Id=%s, url=%s, durationMs=%" PRIu32 "].",periodId.c_str(),mAdFulfillObj.adId.c_str(),mAdFulfillObj.url.c_str(), durationMs);
		}
		else
		{
			adErrorCode = eCDAI_ERROR_UNKNOWN;
			AAMPLOG_ERR("AdBreakId[%s] not existing. Dropping the Ad.", periodId.c_str());
			ad.reset();
		}
	}
	else
	{
		// If the error is CURLE_ABORTED_BY_CALLBACK, it means the ad fulfillment was aborted due to a seek/trickplay/tune away
		if(CURLE_ABORTED_BY_CALLBACK == http_error)
		{
			AAMPLOG_ERR("Ad MPD[%s] download aborted.", mAdFulfillObj.url.c_str());
			ret = false;
		}
		else
		{
			// Check if the ad break object exists for the given period ID
			if(isAdBreakObjectExist(mAdFulfillObj.periodId))
			{
				// Retrieve the ad break object
				const auto &adbreakObj = mAdBreaks[mAdFulfillObj.periodId];
				// Ensure the ad break object and its ads vector are valid
				if(adbreakObj.ads)
				{
					for (int iter=0; iter<adbreakObj.ads->size(); iter++)
					{
						AdNode &node = adbreakObj.ads->at(iter);
						// Check if the ad ID matches the one we are looking for
						if (node.adId == mAdFulfillObj.adId)
						{
							// Mark the ad node as resolved and invalid
							node.resolved = true;
							node.invalid = true;
							break;
						}
					}
				}
			}
			AAMPLOG_ERR("Failed to get Ad MPD[%s].", mAdFulfillObj.url.c_str());
		}
	}

	if (shouldTriggerPlacement)
	{
		PlaceAdsForStaticManifest(placementPeriodId);
	}

	// Waiters lock their own mutex and then mDaiMtx, so notify without holding mDaiMtx.
	lock.unlock();
	if (shouldTriggerPlacement)
	{
		NotifyIfAllVodAdsResolved(placementPeriodId);
	}
	if(ret)
	{
		// Send the resolved event to the player
		AbortWaitForNextAdResolved();
		if(!adStatus && adErrorCode == eCDAI_ERROR_NONE)
		{
			adErrorCode = eCDAI_ERROR_UNKNOWN;
		}
		mAamp->SendAdResolvedEvent(mAdFulfillObj.adId, adStatus, startMS, durationMs, adErrorCode);
	}
	return ret;
}

/**
 * @fn SetAlternateContents
 *
 * @param[in] periodId - Adbreak's unique identifier.
 * @param[in] adId - Individual Ad's id
 * @param[in] url - Ad URL
 * @param[in] startMS - Ad start time in milliseconds
 * @param[in] breakdur - Adbreak's duration in MS
 */
void PrivateCDAIObjectMPD::SetAlternateContents(const std::string &periodId, const std::string &adId, const std::string &url,  uint64_t startMS, uint32_t breakdur)
{
	if("" == adId || "" == url)
	{
		std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
		//Putting a place holder
		if(!(isAdBreakObjectExist(periodId)))
		{
			auto adBreakAssets = std::make_shared<std::vector<AdNode>>();
			mAdBreaks.emplace(periodId, AdBreakObject{breakdur, std::move(adBreakAssets), "", 0, 0});	//Fix the duration after getting the Ad
			Period2AdData &pData = mPeriodMap[periodId];
			pData.adBreakId = periodId;
		}
	}
	else if (IsVodAdBreak(periodId))
	{
		// VOD CDAI stitching path: store the ad URL directly on VodAdBreakInfo and
		// mark the AdNode resolved immediately.  The stitcher (BuildStitchedVodManifest /
		// FetchAdMPDsParallel) will download all ad manifests in parallel at tune time —
		// FulfillAdLoop is not involved for VOD breaks.
		{
			std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
			auto vodIt = mVodAdBreaks.find(periodId);
			if (vodIt != mVodAdBreaks.end() && !vodIt->second.cancelled)
			{
				VodAdBreakInfo &info = vodIt->second;
				info.adId  = adId;
				info.adUrl = url;

				// Ensure mAdBreaks entry exists so AreAllVodAdsResolved() can inspect it.
				if (!isAdBreakObjectExist(periodId))
				{
					uint32_t brkDurMs = (uint32_t)(info.breakDurationSec * 1000.0);
					auto adBreakAssets = std::make_shared<std::vector<AdNode>>();
					mAdBreaks.emplace(periodId,
						AdBreakObject{brkDurMs, std::move(adBreakAssets), "", 0, 0});
					AAMPLOG_INFO("[CDAI-VOD] Created AdBreakObject for VOD break id=%s (durMs=%u)",
						periodId.c_str(), brkDurMs);
				}

				auto &adbreakObj = mAdBreaks[periodId];
				// Add a pre-resolved AdNode so AreAllVodAdsResolved() sees it as done.
				// Duration is 0 here; the stitcher will determine real duration from the manifest.
				adbreakObj.ads->emplace_back(AdNode{false, false, true, adId, url, 0, "", 0, nullptr});
				adbreakObj.resolved = true;
				AAMPLOG_INFO("[CDAI-VOD] Queued ad id=%s url=%s for break=%s — stitcher will fetch at tune time",
					adId.c_str(), url.c_str(), periodId.c_str());
			}
			else
			{
				AAMPLOG_WARN("[CDAI-VOD] SetAlternateContents: no registered (or cancelled) VOD break for id=%s — dropping ad id=%s",
					periodId.c_str(), adId.c_str());
			}
		}

		// Signal the manifest thread if every registered VOD break now has a URL.
		NotifyIfAllVodAdsResolved(periodId);
	}
	else
	{
		bool adCached = false;
		AAMPCDAIError adErrorCode = eCDAI_ERROR_UNKNOWN;
		std::unique_lock<std::recursive_mutex> lock(mDaiMtx);
		// VOD CDAI: create the AdBreakObject on the first SetAlternateContents
		// call for a registered VOD break (live CDAI creates it via a prior
		// placeholder SetAlternateContents("","") call; VOD skips that step).
		if (!isAdBreakObjectExist(periodId))
		{
			auto posIt = mVodAdBreaks.find(periodId);
			if (posIt != mVodAdBreaks.end())
			{
				if (!posIt->second.cancelled)
				{
					uint32_t brkDurMs = (uint32_t)(posIt->second.breakDurationSec * 1000.0);
					auto adBreakAssets = std::make_shared<std::vector<AdNode>>();
					mAdBreaks.emplace(periodId,
						AdBreakObject{brkDurMs, std::move(adBreakAssets), "", 0, 0});
					AAMPLOG_INFO("[CDAI-VOD] Created AdBreakObject for VOD break id=%s (durMs=%u)",
						periodId.c_str(), brkDurMs);
				}
			}
		}
		if(isAdBreakObjectExist(periodId))
		{
			auto &adbreakObj = mAdBreaks[periodId];
			if (adbreakObj.invalid)
			{
				adErrorCode = eCDAI_ERROR_DECISIONING_TIMEOUT;
			}
			else if (adbreakObj.brkDuration <= adbreakObj.adsDuration)
			{
				AAMPLOG_WARN("No more space left in the Adbreak. Rejecting the promise.");
				adErrorCode = eCDAI_ERROR_INVALID_SPECIFICATION;
			}
			else
			{
				//Cache the Ad to be placed later
				CacheAdData(periodId, adId, url);
				adCached = true;
			}
		}
		lock.unlock();
		// Reject the promise as ad couldn't be resolved
		if(!adCached)
		{
			mAamp->SendAdResolvedEvent(adId, false, 0, 0, adErrorCode);
		}
	}
}

/**
 * @fn UpdatePlacementObj
 * @brief Function to update the PlacementObj with the new available DAI ad
 * @param[in] adBrkId : currentPlaying DAI AdId
 * @param[in] endPeriodId : nextperiod to play(after DAI playback)
 * @return new PlacementObj to be placed
 */
PlacementObj PrivateCDAIObjectMPD::UpdatePlacementObj(std::string adBrkId, std::string endPeriodId)
{
	PlacementObj nxtPlacementObj = PlacementObj();
	std::lock_guard<std::mutex> guard(mAdBrkVecMtx);
	if(adBrkId == endPeriodId)
	{
		// If adBrkId and endPeriodId are same, then the current ad break is completely placed but the period is not filled.
		// So we are searching for any other ad breaks with the same period id to place next.
		AAMPLOG_INFO("[CDAI] Period %s playback remained endPeriodId : %s",adBrkId.c_str(),endPeriodId.c_str());
		if(mAdtoInsertInNextBreakVec.size() > 1)
		{
			for(auto itr = mAdtoInsertInNextBreakVec.begin();itr != mAdtoInsertInNextBreakVec.end();itr++)
			{
				if(adBrkId == itr->pendingAdbrkId)
				{
					if(++itr != mAdtoInsertInNextBreakVec.end())
					{
						// Move to the next placementObj in the vector
						nxtPlacementObj = (*itr);
						AAMPLOG_INFO("[CDAI] PeriodId [%s] has source content next placementObj [%s]",adBrkId.c_str(),nxtPlacementObj.pendingAdbrkId.c_str());
					}
					break;
				}
			}
		}
		else if (mAdtoInsertInNextBreakVec.size() == 1 && mAdtoInsertInNextBreakVec[0].pendingAdbrkId != adBrkId)
		{
			nxtPlacementObj = mAdtoInsertInNextBreakVec[0];
			AAMPLOG_INFO("[CDAI]  PeriodId [%s] has source content next placementObj [%s]  first element of adbrkVec",adBrkId.c_str(),nxtPlacementObj.pendingAdbrkId.c_str());
		}
	}
	else
	{
		// If adBrkId and endPeriodId are different, then the current ad break is completely placed and the period is filled.
		// So we are searching if the next period has DAI ad to place or not.
		int adBrkIdx = -1;
		for(int i = 0;i < mAdtoInsertInNextBreakVec.size();i++)
		{
			if( mAdtoInsertInNextBreakVec[i].pendingAdbrkId ==  endPeriodId)
			{
				//DAI Ad available,point nxtPlacementObj to the endPeriod
				nxtPlacementObj = mAdtoInsertInNextBreakVec[i];
				AAMPLOG_INFO("[CDAI] Placed AdBrkId = %s ",nxtPlacementObj.pendingAdbrkId.c_str());
				break;
			}
			else if(mAdtoInsertInNextBreakVec[i].pendingAdbrkId == adBrkId)  // get the current PlaceAd Break Index
			{
				adBrkIdx = i;
			}
		}
		// We didn't find any DAI ad in the next period (nxtPlacementObj.curAdIdx == -1). So we are checking if there is a next available DAI ad to place.
		if(nxtPlacementObj.curAdIdx == -1 && (adBrkIdx != -1 && ++adBrkIdx < mAdtoInsertInNextBreakVec.size()))
		{
			AAMPLOG_INFO("[CDAI] endPeriodId[%s] is not an DAI AD assign the placementObj with next available CDAI Ad[%s]",endPeriodId.c_str(),mAdtoInsertInNextBreakVec[adBrkIdx].pendingAdbrkId.c_str());
			nxtPlacementObj = mAdtoInsertInNextBreakVec[adBrkIdx];
		}
	}
	AAMPLOG_INFO("[CDAI] Placed AdBrkId = %s curAdIx = %d",nxtPlacementObj.pendingAdbrkId.c_str(),nxtPlacementObj.curAdIdx);
	return nxtPlacementObj;
}

/**
 * @fn RemovePlacementObj
 * @brief Function to erase the PlacementObj matching the adBreakId from mAdtoInsertInNextBreakVec Vector
 * @param[in] adBrkId Ad break id to be erased
 */
void PrivateCDAIObjectMPD::RemovePlacementObj(const std::string adBreakId)
{
	std::lock_guard<std::mutex> guard(mAdBrkVecMtx);
	for(auto it = mAdtoInsertInNextBreakVec.begin();it != mAdtoInsertInNextBreakVec.end();)
	{
		if(it->pendingAdbrkId == adBreakId)
		{
			AAMPLOG_WARN("Period Id: %s state : %s processed remove from the mAdtoInsertInNextBreakVec list ",it->pendingAdbrkId.c_str(),ADSTATE_STR[static_cast<int>(mAdState)]);
			it = mAdtoInsertInNextBreakVec.erase(it);
			break;
		}
		else
		{
			++it;
		}
	}
}

/**
 * @fn HasDaiAd
 * @brief Function Verify if the current period has a possibility that it might have DAI Ad
 * mPeriodMap[periodId].adBreakId is not empty, means that the period has a valid SCTE35 signal
 * It could be filled or not, depending on the ad schedule
 * @param[in] periodId Base period ID
 * @return true if DAI Ad is present
 */
bool PrivateCDAIObjectMPD::HasDaiAd(const std::string periodId)
{
	bool adFound = false;
	if (isPeriodExist(periodId))
	{
		Period2AdData &curP2Ad = mPeriodMap[periodId];
		if (!curP2Ad.adBreakId.empty())
		{
			adFound = true;
		}
	}
	return adFound;
}


/**
 * @fn setAdMarkers
 * @brief Update ad markers for the current ad break being placed
 * @param[in] p2AdDataduration Duration of the ad break
 * @param[in] periodDelta Period delta
 */
void PrivateCDAIObjectMPD::setAdMarkers(uint64_t p2AdDataduration,int64_t periodDelta)
{
	AdBreakObject &abObj = mAdBreaks[mPlacementObj.pendingAdbrkId];
	abObj.endPeriodOffset = p2AdDataduration - periodDelta;
	// If it is the exact period boundary, end period will be the next one
	abObj.endPeriodId = mPlacementObj.openPeriodId;
	// Marked for later adjustment
	abObj.adjustEndPeriodOffset = true;
}

/**
 * @fn FulfillAdLoop
 */
void PrivateCDAIObjectMPD::FulfillAdLoop()
{
	AAMPLOG_INFO("Enter");
	// Start thread
	do
	{
		std::unique_lock<std::mutex> lock(mAdFulfillMtx);
		// Wait for the condition variable to be notified
		// It goes into wait state if the queue is empty or if the downloads are disabled
		mAdFulfillCV.wait(lock, [this] {
			return (mAamp->DownloadsAreEnabled() && !mAdFulfillQ.empty()) || mExitFulfillAdLoop;});
		AAMPLOG_INFO("AdFulfillQ size[%zu]", mAdFulfillQ.size());
		// Check if the queue is not empty and downloads are enabled
		if(!mAdFulfillQ.empty() && mAamp->DownloadsAreEnabled() && !mExitFulfillAdLoop)
		{
			AdFulfillObj adFulfillObj = mAdFulfillQ.front();
			lock.unlock();
			mAdFulfillObj = std::move(adFulfillObj);
			AAMPLOG_INFO("Fulfilling Ad[%s] with URL[%s]", mAdFulfillObj.adId.c_str(), mAdFulfillObj.url.c_str());
			if(FulFillAdObject())
			{
				// Remove the fulfilled Ad from the queue,
				// if the Ad is successfully placed
				// otherwise, it will be retried in the next iteration
				mAdFulfillQ.pop();
			}
		}
	}
	while(!mExitFulfillAdLoop);
	AAMPLOG_INFO("Exit");
}

/**
 * @fn StartFulfillAdLoop
 */
void PrivateCDAIObjectMPD::StartFulfillAdLoop()
{
	if(!mAdObjThreadID.joinable())
	{
		mAdObjThreadID = std::thread(&PrivateCDAIObjectMPD::FulfillAdLoop, this);
		AAMPLOG_INFO("Thread created mAdObjThreadID[%zx]", GetPrintableThreadID(mAdObjThreadID));
	}
}

/**
 * @fn StopFulfillAdLoop
 */
void PrivateCDAIObjectMPD::StopFulfillAdLoop()
{
	if(mAdObjThreadID.joinable())
	{
		mExitFulfillAdLoop = true;
		NotifyAdLoopWait();
		mAdObjThreadID.join();
		AAMPLOG_INFO("mAdObjThreadID joined.");
	}
}

/**
 * @fn NotifyAdLoopWait
 */
void PrivateCDAIObjectMPD::NotifyAdLoopWait()
{
	std::lock_guard<std::mutex> lock(mAdFulfillMtx);
	AAMPLOG_INFO("Aborting fulfill ad loop wait.");
	mAdFulfillCV.notify_one();
}

/**
 * @fn CacheAdData
 * @brief Function to cache the Ad data to be placed later
 * @param[in] periodId Base period ID
 * @param[in] adId Ad ID
 * @param[in] url Ad URL
 */
void PrivateCDAIObjectMPD::CacheAdData(const std::string &periodId, const std::string &adId, const std::string &url)
{
	bool notify = false;
	{
		std::lock_guard<std::mutex> guard(mAdFulfillMtx);
		if(isAdBreakObjectExist(periodId))
		{
			mAdBreaks[periodId].ads->emplace_back(AdNode{false, false, false, adId, url, 0, "", 0, NULL});
			mAdFulfillQ.push(AdFulfillObj(periodId, adId, url));
			notify = true;
		}
		else
		{
			AAMPLOG_WARN("[CDAI] AdBreakId[%s] not existing. Dropping the Ad.", periodId.c_str());
		}
	}
	if(notify)
	{
		NotifyAdLoopWait();
	}
}

bool PrivateCDAIObjectMPD::TryGetAdResolved(const std::string &periodId, const std::string &adId, bool &resolved)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	auto brkIt = mAdBreaks.find(periodId);
	if (brkIt == mAdBreaks.end() || !brkIt->second.ads)
	{
		return false;
	}
	const auto &ads = *brkIt->second.ads;
	auto it = std::find_if(ads.begin(), ads.end(), [&adId](const AdNode &node) {
		return node.adId == adId;
	});
	if (it == ads.end())
	{
		return false;
	}
	resolved = it->resolved;
	return true;
}

bool PrivateCDAIObjectMPD::IsAdBreakResolved(const std::string &periodId)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	auto brkIt = mAdBreaks.find(periodId);
	return brkIt != mAdBreaks.end() && brkIt->second.resolved;
}

/**
 * @fn WaitForNextAdResolved for ad fulfillment
 * @brief Wait for the next ad placement to complete with a timeout
 * @param[in] timeoutMs Timeout value in milliseconds
 * @return true if the ad placement completed within the timeout, false otherwise
 */
bool PrivateCDAIObjectMPD::WaitForNextAdResolved(int timeoutMs)
{
	std::unique_lock<std::mutex> lock(mAdPlacementMtx);
	bool completed = false;
	const std::string periodId = mAdFulfillObj.periodId;
	const std::string adId = mAdFulfillObj.adId;
	bool resolved = false;
	if (!periodId.empty() && TryGetAdResolved(periodId, adId, resolved))
	{
		if (!resolved)
		{
			AAMPLOG_INFO("Waiting for next ad placement to complete with timeout %d ms.", timeoutMs);
			completed = mAdPlacementCV.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this, &periodId, &adId] {
				bool adResolved = false;
				// An ad that has vanished counts as unresolved.
				static_cast<void>(TryGetAdResolved(periodId, adId, adResolved));
				return adResolved || !mAamp->DownloadsAreEnabled();
			});
		}
		else
		{
			completed = true;
		}
		AAMPLOG_INFO("Wait for next ad placement of ad[%s] in AdBreakId[%s] %s.", adId.c_str(), periodId.c_str(),
			completed ? "finished (resolved or aborted)" : "timed out");
	}
	return completed;
}

/**
 * @fn WaitForNextAdResolved (with periodId parameter for initial ad placement)
 * @brief Wait for the next ad placement to complete with a timeout
 * @param[in] timeoutMs Timeout value in milliseconds
 * @return true if the ad placement completed within the timeout, false otherwise
 */
bool PrivateCDAIObjectMPD::WaitForNextAdResolved(int timeoutMs, std::string periodId)
{
	std::unique_lock<std::mutex> lock(mAdPlacementMtx);
	bool completed = false;
	AAMPLOG_INFO("Attempting to wait for next ad placement in %s to complete with timeout %d ms.", periodId.c_str(), timeoutMs);
	if (isAdBreakObjectExistWithDaiMtx(periodId))
	{
		if (mAdPlacementCV.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this, &periodId] {
			return !mAamp->DownloadsAreEnabled() || IsAdBreakResolved(periodId);
		}))
		{
			AAMPLOG_INFO("Ad placement wait for AdBreakId[%s] finished (resolved or aborted).", periodId.c_str());
			completed = true;
		}
		else
		{
			AAMPLOG_INFO("Timed out waiting for next ad placement.");
			// Mark the ad break as invalid
			std::lock_guard<std::recursive_mutex> daiLock(mDaiMtx);
			auto brkIt = mAdBreaks.find(periodId);
			if (brkIt != mAdBreaks.end())
			{
				brkIt->second.invalid = true;
			}
		}
	}
	else
	{
		AAMPLOG_INFO("AdBreakId[%s] not existing while waiting. Returning false.", periodId.c_str());
	}
	return completed;
}

/**
 * @fn AbortWaitForNextAdResolved
 */
void PrivateCDAIObjectMPD::AbortWaitForNextAdResolved()
{
	std::lock_guard<std::mutex> lock(mAdPlacementMtx);
	AAMPLOG_INFO("Aborting wait for next ad placement.");
	mAdPlacementCV.notify_one();
}

/**
 * @fn WaitForAdFulfilmentIdle
 */
void PrivateCDAIObjectMPD::WaitForAdFulfilmentIdle()
{
	std::lock_guard<std::mutex> lock(mAdFulfillInFlightMtx);
}

/**
 * @brief Get the ad duration of remaining ads to be placed in an adbreak
 * @param[in] breakId - adbreak id
 * @param[in] adIdx - current ad index
 * @param[in] startOffset - start offset of current ad
 */
uint64_t PrivateCDAIObjectMPD::GetRemainingAdDurationInBreak(const std::string &breakId, int adIdx, uint32_t startOffset)
{
	uint64_t duration = 0;
	if (!breakId.empty() )
	{
		AdBreakObject &abObj = mAdBreaks[breakId];
		if( abObj.ads!=nullptr )
		{
			for (int idx = adIdx; idx < abObj.ads->size(); idx++)
			{
				duration += abObj.ads->at(idx).duration;
			}
			if (duration > startOffset)
			{
				duration -= startOffset;
			}
		}
	}
	return duration;
}

/**
 * @brief Getting the next valid ad in the break to be placed
 * @return true if the next ad is available, false otherwise
 */
bool PrivateCDAIObjectMPD::GetNextAdInBreakToPlace()
{
	AdBreakObject &abObj = mAdBreaks[mPlacementObj.pendingAdbrkId];
	bool ret = false;
	// Move to next ad and reset adNextOffset
	mPlacementObj.curAdIdx++;
	while (mPlacementObj.curAdIdx < abObj.ads->size())
	{
		if (abObj.ads->at(mPlacementObj.curAdIdx).invalid)
		{
			AAMPLOG_INFO("[CDAI] Current ad index to be placed[%d] is invalid", mPlacementObj.curAdIdx);
			mPlacementObj.curAdIdx++;
		}
		else
		{
			AAMPLOG_INFO("[CDAI] Current ad index to be placed[%d] is valid", mPlacementObj.curAdIdx);
			// Valid ad is found so return true
			ret = true;
			break;
		}
	}
	// New Ad's offset
	mPlacementObj.adNextOffset = 0;
	return ret;
}

/**
 * @brief Getting all init headers for the Ad
 * @param[in] manifestStr - Manifest string
 * @param[in] manifestUrl - Manifest URL
 * @param[out] errorCode - AAMPCDAIError Error code if any.
 * @return true if all init headers are fetched and cached successfully, false otherwise
 */
bool PrivateCDAIObjectMPD::FetchAndCacheInitHeaders(std::string& manifestStr, std::string& manifestUrl, AAMPCDAIError &errorCode)
{
	bool ret = true;
	std::shared_ptr<DashMPDDocument> mpdDoc = std::make_shared<DashMPDDocument>(manifestStr);
	if (!mpdDoc || !mpdDoc->getRoot())
	{
		ret = false;
		errorCode = eCDAI_ERROR_INVALID_MANIFEST;
		AAMPLOG_ERR("Failed to parse MPD document or root is null");
	}
	else
	{
		auto periods = mpdDoc->getRoot()->getPeriods();
		if (periods.empty())
		{
			ret = false;
			errorCode = eCDAI_ERROR_INVALID_MANIFEST;
			AAMPLOG_ERR("No periods found in the MPD document");
		}
		else
		{
			const auto& period = periods.at(0);
			if (!period)
			{
				ret = false;
				errorCode = eCDAI_ERROR_INVALID_MEDIA;
				AAMPLOG_ERR("Period is null in the MPD document");
			}
			else
			{
				const auto& adaptationSets = period->getAdaptationSets();
				for (AampMediaType track = eMEDIATYPE_VIDEO; track < eMEDIATYPE_SUBTITLE; track = static_cast<AampMediaType>(static_cast<int>(track) + 1))
				{
					bool initFragmentFetched = false;
					for (const auto& adaptationSet : adaptationSets)
					{
						std::string mediaType = adaptationSet->getMediaType();
						AAMPLOG_INFO("AdaptationSet mediaType[%s] track[%s]", mediaType.c_str(), GetMediaTypeName(track));
						if (!(mediaType.empty() || strcasecmp(mediaType.c_str(), GetMediaTypeName(track)) == 0 || IsCompatibleMimeType(mediaType, track)))
						{
							continue;
						}
						if (track == eMEDIATYPE_VIDEO && adaptationSet->isIframeTrack())
						{
							continue;
						}
						const auto& representations = adaptationSet->getRepresentations();
						if (representations.empty())
						{
							continue;
						}
						const auto& representation = representations.at(0);
						if (!representation)
						{
							continue;
						}
						auto segmentTemplate = representation->getSegmentTemplate();
						if (!segmentTemplate)
						{
							AAMPLOG_ERR("No segment template available for ad representation");
							continue;
						}
						std::string fragmentUrl;
						auto fragmentDescriptor = std::make_unique<FragmentDescriptor>();
						fragmentDescriptor->manifestUrl = manifestUrl;
						fragmentDescriptor->Bandwidth = static_cast<uint32_t>(representation->getBandwidth());
						fragmentDescriptor->RepresentationID = representation->getId();
						fragmentDescriptor->ClearMatchingBaseUrl();
						if (!representation->getBaseUrls().empty())
						{
							fragmentDescriptor->AppendMatchingBaseUrl(representation->getBaseUrls());
						}
						else
						{
							fragmentDescriptor->AppendMatchingBaseUrl({Path::GetDirectoryPath(manifestUrl)});
						}
						AampMediaType actualMediaType = static_cast<AampMediaType>(eMEDIATYPE_INIT_VIDEO + track);
						ConstructFragmentURL(fragmentUrl, fragmentDescriptor.get(), segmentTemplate->getInitializationAttr(), mAamp->mConfig);
						if (fragmentUrl.empty())
						{
							continue;
						}
						std::vector<uint8_t> adInit{};
						int segment_http_error = 0;
						double segment_downloadTime = 0;
						AAMPLOG_INFO("Fetching init header %s for %s adId:%s periodId:%s", fragmentUrl.c_str(), GetMediaTypeName(actualMediaType), mAdFulfillObj.adId.c_str(), mAdFulfillObj.periodId.c_str());
						bool gotInit = mAamp->getAampCacheHandler()->RetrieveFromInitFragmentCache(fragmentUrl, adInit, fragmentUrl);
						if(!gotInit)
						{
							gotInit = GetDaiFile(fragmentUrl, actualMediaType, adInit, fragmentUrl, segment_http_error, &segment_downloadTime);
							mAamp->UpdateVideoEndMetrics(actualMediaType, fragmentDescriptor->Bandwidth, segment_http_error, fragmentUrl, 0, segment_downloadTime);
						}
						if (gotInit)
						{
							AAMPLOG_INFO("Init header fetched successfully for %s adId:%s periodId:%s", GetMediaTypeName(actualMediaType), mAdFulfillObj.adId.c_str(), mAdFulfillObj.periodId.c_str());
							mAamp->getAampCacheHandler()->InsertToInitFragCache(fragmentUrl, adInit, fragmentUrl, actualMediaType);
							initFragmentFetched = true;
							break;
						}
						else
						{
							AAMPLOG_ERR("Error on %s fragment fetch, error code: %d", GetMediaTypeName(actualMediaType), segment_http_error);
							if (track == eMEDIATYPE_VIDEO)
							{
								break;
							}
						}
					}
					if (!initFragmentFetched)
					{
						{
							std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
							if (isAdBreakObjectExist(mAdFulfillObj.periodId))
							{
								auto& adbreakObj = mAdBreaks[mAdFulfillObj.periodId];
								if (adbreakObj.ads)
								{
									for (auto& node : *adbreakObj.ads)
									{
										if (node.adId == mAdFulfillObj.adId)
										{
											AAMPLOG_ERR("Failed to fetch init fragment for %s adId:%s periodId:%s", GetMediaTypeName(track), mAdFulfillObj.adId.c_str(), mAdFulfillObj.periodId.c_str());
											node.resolved = true;
											node.invalid = true;
											errorCode = eCDAI_ERROR_INVALID_MEDIA;
											ret = false;
										}
									}
								}
							}
						}
						if (track == eMEDIATYPE_VIDEO)
						{
							break;
						}
					}
				}
			}
		}
	}
	return ret;
}

/**
 * @brief Mark the reservation as complete for the ad break
 * @param[in] reservationId Ad break ID
 * @param[in] time Time to mark the reservation complete
 */
void PrivateCDAIObjectMPD::NotifyReservationComplete(const std::string& reservationId)
{
	bool abortWait = false;
	bool placed = false;
	{
		std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
		if (isAdBreakObjectExist(reservationId))
		{
			AdBreakObject& abObj = mAdBreaks[reservationId];
			abObj.resolved = true;
			abObj.reservationComplete = true;
			AAMPLOG_INFO("[CDAI] Marked reservation complete for adBreakId: %s", reservationId.c_str());
			//We are Aborting the wait when the AdBreakObject is empty. Not for the each ad to be resolved.
			if (!abObj.ads || abObj.ads->empty())
			{
				AAMPLOG_INFO("[CDAI] Ad break %s is empty. No ads to play. Marking reservation invalid", reservationId.c_str());
				abObj.invalid = true;
				abortWait = true;
			}
			else
			{
				// For static manifest content, trigger PlaceAds only after all ads in the
				// reservation are resolved. This avoids a race where ad duration isn't known yet.
				if (AreAllAdsResolved(reservationId))
				{
					PlaceAdsForStaticManifest(reservationId);
					placed = true;
				}
				else
				{
					AAMPLOG_INFO("[CDAI] Reservation [%s] marked complete; waiting for all ads to resolve before PlaceAds", reservationId.c_str());
				}
			}
		}
		else
		{
			AAMPLOG_WARN("[CDAI] NotifyReservationComplete: adBreakId %s not found", reservationId.c_str());
		}
	}

	// Waiters lock their own mutex and then mDaiMtx, so notify without holding mDaiMtx.
	if (abortWait)
	{
		AbortWaitForNextAdResolved();
	}
	if (placed)
	{
		NotifyIfAllVodAdsResolved(reservationId);
	}
}

/**
 * @brief Cancel the reservation for the ad break
 * @param[in] cancelAtReservationId The reservation identifier which needs to be cancelled
 */
void PrivateCDAIObjectMPD::CancelReservation(const std::string& cancelAtReservationId)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx); // Ensure thread safety if ad state is shared

	if (cancelAtReservationId.empty())
	{
		AAMPLOG_WARN("[CDAI] CancelReservation ignored: empty cancelAtReservationId");
		return;
	}

	if (mPlacementObj.pendingAdbrkId.empty())
	{
		AAMPLOG_WARN("[CDAI] CancelReservation ignored: no active placement");
		return;
	}

	AAMPLOG_WARN("[CDAI] cancelAtReservationId=%s, placementBreakId=%s",
		cancelAtReservationId.c_str(), mPlacementObj.pendingAdbrkId.c_str());

	if (isAdBreakObjectExist(mPlacementObj.pendingAdbrkId))
	{
		AdBreakObject &abObj = mAdBreaks[mPlacementObj.pendingAdbrkId];
		abObj.cancelAtPeriodId = cancelAtReservationId;
		AAMPLOG_INFO("[CDAI] CancelReservation applied: breakId=%s will truncate at %s.",
			mPlacementObj.pendingAdbrkId.c_str(), cancelAtReservationId.c_str());
	}
	else
	{
		AAMPLOG_WARN("[CDAI] CancelReservation: adBreakId %s not found; no state updated",
			mPlacementObj.pendingAdbrkId.c_str());
	}
}

/**
 * @brief Check if an ad is currently playing
 * @return true if an ad is playing, false otherwise
 */
bool PrivateCDAIObjectMPD::IsAdPlaying()
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	return (mAdState == AdState::IN_ADBREAK_AD_PLAYING || mAdState == AdState::IN_ADBREAK_WAIT2CATCHUP);
}

// ---------------------------------------------------------------------------
// VOD CDAI -- insertion-point management
// ---------------------------------------------------------------------------

/**
 * @brief Register (or update) a VOD ad-break insertion point.
 * Thread-safe: acquires mDaiMtx.
 */
void PrivateCDAIObjectMPD::RegisterVodAdBreak(const VodAdBreakInfo &info)
{
	std::lock_guard<std::recursive_mutex> guard(mDaiMtx);
	bool isNew = (mVodAdBreaks.find(info.breakId) == mVodAdBreaks.end());
	mVodAdBreaks[info.breakId] = info;
	if (isNew)
		mVodAdBreakOrder.push_back(info.breakId);
	// Recompute sentinel so it stays accurate even on an update.
	if (info.insertionPointSec < mNextVodBreakToCheck)
	{
		mNextVodBreakToCheck = info.insertionPointSec;
	}
	AAMPLOG_INFO("[CDAI-VOD] Registered break id=%s type=%s at %.3f s (duration %.3f s)",
		info.breakId.c_str(), info.breakType.c_str(),
		info.insertionPointSec, info.breakDurationSec);
}

/**
 * @brief Cancel a registered VOD ad-break that has not yet started.
 * Thread-safe: acquires mDaiMtx.
 */
void PrivateCDAIObjectMPD::CancelVodAdBreak(const std::string &breakId)
{
	std::lock_guard<std::recursive_mutex> guard(mDaiMtx);
	auto it = mVodAdBreaks.find(breakId);
	if (it != mVodAdBreaks.end())
	{
		it->second.cancelled = true;
		AAMPLOG_INFO("[CDAI-VOD] CancelVodAdBreak id=%s: cancelled", breakId.c_str());
		// Recompute fast-path sentinel
		mNextVodBreakToCheck = std::numeric_limits<double>::max();
		for (const auto &entry : mVodAdBreaks)
		{
			if (!entry.second.cancelled && !entry.second.opportunityFired)
			{
				if (entry.second.insertionPointSec < mNextVodBreakToCheck)
					mNextVodBreakToCheck = entry.second.insertionPointSec;
			}
		}
		return;
	}
	AAMPLOG_WARN("[CDAI-VOD] CancelVodAdBreak id=%s: break not found", breakId.c_str());
}

/**
 * @brief Fire vodAdBreakOpportunity for any registered break whose insertion point
 * is within the lookahead window.  Called from the FetcherLoop progress tick.
 * Thread-safe: acquires mDaiMtx.
 */
void PrivateCDAIObjectMPD::CheckVodAdBreakLookahead(double positionSec, double lookaheadSec)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	// Fast-path: nothing to check yet.
	if (positionSec + lookaheadSec < mNextVodBreakToCheck)
		return;
	double newNextBreak = std::numeric_limits<double>::max();
	for (auto &kv : mVodAdBreaks)
	{
		VodAdBreakInfo &brk = kv.second;
		if (brk.cancelled || brk.opportunityFired)
			continue;
		double triggerAt = brk.insertionPointSec - lookaheadSec;
		if (positionSec >= triggerAt)
		{
			brk.opportunityFired = true;
			AAMPLOG_INFO("[CDAI-VOD] Firing vodAdBreakOpportunity id=%s at pos=%.3f (insertionPt=%.3f)",
				brk.breakId.c_str(), positionSec, brk.insertionPointSec);
			auto evt = std::make_shared<VodAdBreakOpportunityEvent>(
				brk.breakId, brk.insertionPointSec, brk.breakDurationSec, brk.breakType,
				mAamp->GetSessionId());
			mAamp->SendEvent(evt, AAMP_EVENT_ASYNC_MODE);
		}
		else if (brk.insertionPointSec < newNextBreak)
		{
			newNextBreak = brk.insertionPointSec;
		}
	}
	mNextVodBreakToCheck = newNextBreak;
}

// ---------------------------------------------------------------------------
// CDAIObjectMPD public overrides for VOD CDAI
// ---------------------------------------------------------------------------

/**
 * @brief Register a VOD ad-break insertion point (CDAIObjectMPD public interface).
 */
void CDAIObjectMPD::RegisterVodAdBreak(const std::string &breakId, double insertionPointSec,
                                       double breakDurationSec, const std::string &breakType)
{
	if (mPrivObj)
	{
		VodAdBreakInfo info(breakId, insertionPointSec, breakDurationSec, breakType);
		mPrivObj->RegisterVodAdBreak(info);
	}
}

/**
 * @brief Cancel a registered VOD ad-break (CDAIObjectMPD public interface).
 */
void CDAIObjectMPD::CancelVodAdBreak(const std::string &breakId)
{
	if (mPrivObj)
	{
		mPrivObj->CancelVodAdBreak(breakId);
	}
}
// ---------------------------------------------------------------------------
// Phase 2 VOD CDAI implementations
// ---------------------------------------------------------------------------

/**
 * @brief Return true if breakId was registered via RegisterVodAdBreak().
 */
bool PrivateCDAIObjectMPD::IsVodAdBreak(const std::string &breakId) const
{
	return mVodAdBreaks.find(breakId) != mVodAdBreaks.end();
}

/**
 * @brief Check whether the playhead has crossed a VOD insertion point that has
 * a resolved ad pod ready.  Sets up mCurAds/mCurAdIdx/mCurPlayingBreakId and
 * marks the break as started.  Caller must follow with onAdEvent(VOD_BREAK_START).
 */
bool PrivateCDAIObjectMPD::CheckVodAdBreakCrossing(double positionSec, const std::string &currentPeriodId)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	for (const std::string &bid : mVodAdBreakOrder)
	{
		auto it = mVodAdBreaks.find(bid);
		if (it == mVodAdBreaks.end())
			continue;
		VodAdBreakInfo &info = it->second;
		if (info.cancelled || info.adPodStarted)
			continue;
		if (info.insertionPointSec > positionSec)
			continue;
		// Break crossed: check that at least the first ad is resolved.
		auto breakIt = mAdBreaks.find(info.breakId);
		if (breakIt == mAdBreaks.end())
			continue;
		AdBreakObject &abObj = breakIt->second;
		if (!abObj.ads || abObj.ads->empty())
			continue;
		if (!abObj.ads->at(0).resolved)
			continue;
		// Set up state for onAdEvent(VOD_BREAK_START).
		mCurPlayingBreakId = info.breakId;
		mCurAds            = abObj.ads;
		mCurAdIdx          = 0;
		abObj.endPeriodId     = currentPeriodId;
		abObj.endPeriodOffset = (uint64_t)(info.insertionPointSec * 1000.0);
		info.adPodStarted = true;
		mVodResumeOffset  = info.insertionPointSec;
		AAMPLOG_WARN("[CDAI-VOD] CheckVodAdBreakCrossing: break id=%s at %.3f s triggered at pos=%.3f",
			info.breakId.c_str(), info.insertionPointSec, positionSec);
		return true;
	}
	return false;
}

/**
 * @brief Return true if positionSec has reached a VOD break whose opportunity
 * has fired but whose ad has not yet been resolved (preroll / slow-server stall).
 */
bool PrivateCDAIObjectMPD::HasPendingVodBreakAtPosition(double positionSec)
{
	std::lock_guard<std::recursive_mutex> guard(mDaiMtx);
	for (const auto &kv : mVodAdBreaks)
	{
		const VodAdBreakInfo &info = kv.second;
		if (info.cancelled || info.adPodStarted)
			continue;
		if (info.insertionPointSec > positionSec)
			continue;
		if (!info.opportunityFired)
			continue;
		auto breakIt = mAdBreaks.find(info.breakId);
		if (breakIt == mAdBreaks.end())
			return true;  // SetAlternateContents not yet called
		const AdBreakObject &abObj = breakIt->second;
		if (!abObj.ads || abObj.ads->empty() || !abObj.ads->at(0).resolved)
			return true;  // Ad URL received but MPD not yet downloaded
	}
	return false;
}

/**
 * @brief Mark a VOD ad-break pod as fully completed.
 * Caller must hold mDaiMtx (called from within onAdEvent).
 */
void PrivateCDAIObjectMPD::MarkVodAdBreakCompleted(const std::string &breakId)
{
	auto posIt = mVodAdBreaks.find(breakId);
	if (posIt != mVodAdBreaks.end())
	{
		posIt->second.adPodCompleted = true;
		AAMPLOG_INFO("[CDAI-VOD] MarkVodAdBreakCompleted: break id=%s completed",
			breakId.c_str());
	}
	mVodResumeOffset = 0.0;
}

/**
 * @brief Compute the virtual-timeline position for the VOD asset.
 */
double PrivateCDAIObjectMPD::GetVirtualPosition(double sourcePositionSec)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	double virtualPos = sourcePositionSec;
	for (const auto &kv : mVodAdBreaks)
	{
		const VodAdBreakInfo &info = kv.second;
		if (info.cancelled)
			continue;
		if (!info.adPodStarted)
			continue;
		if (info.insertionPointSec > sourcePositionSec)
			continue;  // This break is past current source position
		if (info.adPodCompleted)
		{
			// Full pod has been played; add its whole duration.
			virtualPos += info.breakDurationSec;
		}
		else
		{
			// Pod is in progress: add elapsed time from completed ads in the pod.
			if (mCurAds && mCurAdIdx > 0)
			{
				uint64_t elapsedMs = 0;
				int limit = std::min(mCurAdIdx, (int)mCurAds->size());
				for (int i = 0; i < limit; ++i)
					elapsedMs += mCurAds->at(i).duration;
				virtualPos += (double)elapsedMs / 1000.0;
			}
		}
	}
	return virtualPos;
}

/**
 * @brief CDAIObjectMPD public wrapper for GetVirtualPosition.
 */
double CDAIObjectMPD::GetVirtualPosition(double sourcePositionSec)
{
	if (mPrivObj)
		return mPrivObj->GetVirtualPosition(sourcePositionSec);
	return sourcePositionSec;
}

/**
 * @brief Reset all fired-flags in mVodAdEventTracker.
 *        Called on seek so that events re-fire as the playhead crosses
 *        ad boundaries again, mirroring live-CDAI TSB behaviour.
 */
void PrivateCDAIObjectMPD::ResetVodAdEventTracker()
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);
	for (VodAdEventEntry &entry : mVodAdEventTracker)
	{
		entry.reservationStartFired = false;
		entry.reservationEndFired   = false;
		entry.placementStartFired   = false;
		entry.placementEndFired     = false;
	}
	AAMPLOG_INFO("[CDAI-VOD] VodAdEventTracker reset (%zu entries)", mVodAdEventTracker.size());
}

/**
 * @brief Fire position-triggered ad events for stitched-VOD CDAI.
 *        Called on every MonitorProgress tick when mVodManifestStitched is true.
 *
 * Event sequence per ad break (mirrors linear CDAI):
 *   AD_RESERVATION_START  -- first time positionMs >= breakStartSec * 1000
 *   AD_PLACEMENT_START    -- first time positionMs >= adStartSec * 1000
 *   AD_PLACEMENT_PROGRESS -- driven by existing ReportAdProgress() once mAdProgressId is armed
 *   AD_PLACEMENT_END      -- once positionMs >= (adStartSec + adDurationSec) * 1000
 *   AD_RESERVATION_END    -- once all placement ends for a breakId have fired
 */
void PrivateCDAIObjectMPD::CheckVodStitchedAdEvents(double positionMs)
{
	std::lock_guard<std::recursive_mutex> lock(mDaiMtx);

	if (mVodAdEventTracker.empty())
		return;

	for (VodAdEventEntry &entry : mVodAdEventTracker)
	{
		double breakStartMs  = entry.breakStartSec  * 1000.0;
		double adStartMs     = entry.adStartSec     * 1000.0;
		double adEndMs       = (entry.adStartSec + entry.adDurationSec) * 1000.0;

		// AD_RESERVATION_START: fire once per breakId when the playhead enters
		// the reservation window.  Mark all entries for the same breakId to
		// prevent duplicate events in multi-ad-per-break configurations.
		if (!entry.reservationStartFired && positionMs >= breakStartMs)
		{
			for (VodAdEventEntry &sibling : mVodAdEventTracker)
			{
				if (sibling.breakId == entry.breakId)
					sibling.reservationStartFired = true;
			}
			AAMPLOG_MIL("[CDAI-VOD] Sending AD_RESERVATION_START breakId=%s pos=%.3fs",
			            entry.breakId.c_str(), positionMs / 1000.0);
			mAamp->SendAdReservationEvent(AAMP_EVENT_AD_RESERVATION_START,
			                             entry.breakId,
			                             static_cast<uint64_t>(breakStartMs),
			                             static_cast<uint64_t>(breakStartMs),
			                             /*immediate=*/false);
		}

		// AD_PLACEMENT_START: arm progress tracking and enqueue event.
		if (!entry.placementStartFired && positionMs >= adStartMs)
		{
			entry.placementStartFired = true;
			uint32_t durMs    = static_cast<uint32_t>(entry.adDurationSec * 1000.0);
			AAMPLOG_MIL("[CDAI-VOD] Sending AD_PLACEMENT_START adId=%s pos=%.3fs dur=%.3fs",
			            entry.adId.c_str(), entry.adStartSec, entry.adDurationSec);
			// position (JS "time") is the stitched-timeline position in ms, matching reservation events
			mAamp->SendAdPlacementEvent(AAMP_EVENT_AD_PLACEMENT_START,
			                            entry.adId,
			                            static_cast<uint32_t>(std::llround(adStartMs)),
			                            static_cast<uint64_t>(adStartMs),
			                            /*adOffset=*/0,
			                            durMs,
			                            /*immediate=*/false);
		}

		// AD_PLACEMENT_END: fire once playhead has passed the ad.
		if (!entry.placementEndFired && entry.placementStartFired && positionMs >= adEndMs)
		{
			entry.placementEndFired = true;
			uint32_t durMs  = static_cast<uint32_t>(entry.adDurationSec * 1000.0);
			AAMPLOG_MIL("[CDAI-VOD] Sending AD_PLACEMENT_END adId=%s pos=%.3fs",
			            entry.adId.c_str(), positionMs / 1000.0);
			mAamp->SendAdPlacementEvent(AAMP_EVENT_AD_PLACEMENT_END,
			                            entry.adId,
			                            static_cast<uint32_t>(std::llround(adEndMs)),
			                            static_cast<uint64_t>(adEndMs),
			                            /*adOffset=*/0,
			                            durMs,
			                            /*immediate=*/false);
		}

		// AD_RESERVATION_END: fire once every ad in this break has had its
		// placement end fired.  Walk all entries for the same breakId.
		if (!entry.reservationEndFired && entry.placementEndFired)
		{
			bool allEnded = true;
			for (const VodAdEventEntry &other : mVodAdEventTracker)
			{
				if (other.breakId == entry.breakId && !other.placementEndFired)
				{
					allEnded = false;
					break;
				}
			}
			if (allEnded)
			{
				// Mark all entries for this break as reservation-end-fired to
				// prevent duplicate RESERVATION_END events.
				double breakEndMs = (entry.breakStartSec + entry.breakDurationSec) * 1000.0;
				for (VodAdEventEntry &sibling : mVodAdEventTracker)
				{
					if (sibling.breakId == entry.breakId)
						sibling.reservationEndFired = true;
				}
				AAMPLOG_MIL("[CDAI-VOD] Sending AD_RESERVATION_END breakId=%s pos=%.3fs",
				            entry.breakId.c_str(), positionMs / 1000.0);
				mAamp->SendAdReservationEvent(AAMP_EVENT_AD_RESERVATION_END,
				                             entry.breakId,
				                             static_cast<uint64_t>(breakEndMs),
				                             static_cast<uint64_t>(breakEndMs),
				                             /*immediate=*/false);
			}
		}
	}
}
