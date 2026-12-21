/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2021 RDK Management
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
 * @file AampEventManager.h
 * @brief Event Handler for AAMP Player
 */

#ifndef AAMP_EVENT_MANAGER_H
#define AAMP_EVENT_MANAGER_H

#include "AampDefine.h"
#include "AampConfig.h"
#include "AampEvent.h"
#include "AampEventListener.h"
#include "AampLogManager.h"
#include "AampUtils.h"
#include <signal.h>
#include <mutex>
#include <queue>
#include <vector>
#include <glib.h>

/**
 * @class AampEventManager
 * @brief Class to Handle Aamp Events
 */ 

class AampEventManager
{

private:

	bool mIsFakeTune;			 		  /**< Flag indicating if fake tune enabled or not  */
	bool mAsyncTuneEnabled;			   		  /**< Flag indicating if Async tune enabled or not  */
	std::mutex mMutexVar ;        			  /**< Mutex variable to handle pending and dispatch operation */
	int mEventPriority;		    			  /**< Async Event task Priority  */
	// Separate registration for each event
	std::vector<std::shared_ptr<EventListener>> mEventListeners[AAMP_MAX_NUM_EVENTS];	  /**< Event listener registration, in registration order */
	int mEventStats[AAMP_MAX_NUM_EVENTS];			  /**< Event stats */
	/**
	 * @struct AsyncEventEntry
	 * @brief  Queue element pairing an event with its enqueue timestamp for dwell-time profiling.
	 *         enqueueTimeMs is 0 when profiling is disabled, avoiding unnecessary clock reads.
	 */
	struct AsyncEventEntry {
		AAMPEventPtr event;           /**< The event to dispatch */
		long long    enqueueTimeMs;   /**< Steady-clock ms at enqueue; 0 when profiling disabled */
	};
	typedef std::queue<AsyncEventEntry> EventWorkerDataQ;	  /**< Event Queue for Async processing  */
	EventWorkerDataQ mEventWorkerDataQue;
	typedef std::map<guint, bool> AsyncEventList;		  /**< Collection of Async tasks pending */
	typedef std::map<guint, bool>::iterator AsyncEventListIter;
	AsyncEventList	mPendingAsyncEvents;
	bool  mEventProfilingEnabled;		  /**< Runtime flag: enable event round-trip time profiling */
	int   mEventProfilingThresholdMs;	  /**< Log only when measured round-trip time exceeds this value (ms) */
	bool mIsFirstProgressSent;			  /**< Flag denotes if first progress event is sent */

protected:
	int mPlayerId;
	
	/**
	 * @fn AsyncEvent
	 * @return void
	 */
	void AsyncEvent();
	/**
	 * @fn GetSourceID
	 */
	guint GetSourceID();
	/**
	 * @fn SetCallbackAsDispatched
	 * @param id - CallbackId for the IdleEvent
	 * @return void
	 */
	void SetCallbackAsDispatched(guint id);
	/**
	 * @fn SetCallbackAsPending
	 * @param id - CallbackId for the IdleEvent
	 * @return void
	 */
	void SetCallbackAsPending(guint id);
	/**
	 * @brief Thread entry function for Async Event Processing
	 */
	static gboolean EventManagerThreadFunction(gpointer This)
	{
		guint callbackId =	g_source_get_id(g_main_current_source());
		AampEventManager *evtMgr = (AampEventManager *)This;
		UsingPlayerId playerId( evtMgr->mPlayerId );
		evtMgr->SetCallbackAsDispatched(callbackId);
		evtMgr->AsyncEvent();
		return G_SOURCE_REMOVE ;
	}
	/**
	 * @fn SendEventAsync
	 * @param eventData - Event data
	 * @return void
	 */
	void SendEventAsync(const AAMPEventPtr &eventData);
	/**
	 * @fn SendEventSync
	 * @param eventData     - Event data
	 * @param enqueueTimeMs - Steady-clock ms when event was enqueued (async path); 0 for direct sync sends.
	 *                        When non-zero and profiling is enabled, dwell time (enqueue→dispatch start)
	 *                        is combined with delivery time to form the full async round-trip measurement.
	 * @return void
	 */
	void SendEventSync(const AAMPEventPtr &eventData, long long enqueueTimeMs = 0);

public:

	/**
	 * @fn AampEventManager
	 * @return void
	 */
	AampEventManager(int playerId);
	/**
	 * @fn ~AampEventManager
	 */
	~AampEventManager();
	/**
	 * @fn SetFakeTuneFlag 
	 * @param isFakeTuneSetting - True for FakeTune
	 * @return void
	 */
	void SetFakeTuneFlag(bool isFakeTuneSetting);
	/**
	 * @fn SetAsyncTuneState
	 * @param isAsyncTuneSetting - True for Async tune
	 * @return void
	 */
	void SetAsyncTuneState(bool isAsyncTuneSetting);
	/**
	 * @fn SetEventProfilingConfig
	 * @brief Configure runtime event round-trip time profiling.
	 *        For async events the measured time is queue dwell time + sync delivery time.
	 *        For direct sync events only delivery time is measured.
	 *        A log at WARN level is emitted only when the measured time meets or exceeds thresholdMs.
	 * @param enabled     - true to enable profiling
	 * @param thresholdMs - latency threshold in milliseconds
	 * @return void
	 */
	void SetEventProfilingConfig(bool enabled, int thresholdMs);
	/**
	 * @fn SendEvent
	 * @param eventData - Event data
	 * @param eventMode - Aamp Event mode
	 * @return void
	 */
	void SendEvent(const AAMPEventPtr &eventData, AAMPEventMode eventMode=AAMP_EVENT_DEFAULT_MODE);
	/**
	 * @fn AddEventListener
	 * @param eventType - Aamp Event type (AAMP_EVENT_ALL_EVENTS for all events)
	 * @param eventListener - shared pointer to listener for events
	 * @return void
	 */
	void AddEventListener(AAMPEventType eventType, const std::shared_ptr<EventListener>& eventListener);
	/**
	 * @fn AddEventListener
	 * @brief Register a listener whose lifetime is managed by the caller
	 * @param eventType - Aamp Event type (AAMP_EVENT_ALL_EVENTS for all events)
	 * @param eventListener - listener for events, not owned
	 * @return void
	 */
	void AddEventListener(AAMPEventType eventType, EventListener* eventListener);

	/**
	 * @fn RemoveEventListener
	 * @brief Remove the most recent registration of eventListener for eventType
	 * @param eventType - Aamp Event type (AAMP_EVENT_ALL_EVENTS for all events)
	 * @param eventListener - listener for events
	 * @return void
	 */
	void RemoveEventListener(AAMPEventType eventType, EventListener* eventListener);
	/**
	 * @fn RemoveEventListener
	 * @param eventType - Aamp Event type (AAMP_EVENT_ALL_EVENTS for all events)
	 * @param eventListener - listener for events
	 * @return void
	 */
	void RemoveEventListener(AAMPEventType eventType, const std::shared_ptr<EventListener>& eventListener)
	{
		RemoveEventListener(eventType, eventListener.get());
	}

	/**
	 * @fn IsEventListenerAvailable - Check if any listeners present for this event
	 * @param eventType - Aamp Event Type
	 * @return True if listener present
	 */
	bool IsEventListenerAvailable(AAMPEventType eventType);
	/**
	 * @fn IsSpecificEventListenerAvailable
	 * @param eventType - Event Type
	 * @return True if listener present
	 */
	bool IsSpecificEventListenerAvailable(AAMPEventType eventType);
	/**
	 * @fn FlushPendingEvents
	 * @return void
	 */
	void FlushPendingEvents();
	/**
	 * @brief Copy constructor disabled
	 *
	 */
	AampEventManager(const AampEventManager&) = delete;
	/**
	 * @brief assignment operator disabled
	 *
	 */
	AampEventManager& operator=(const AampEventManager&) = delete;
};




#endif
