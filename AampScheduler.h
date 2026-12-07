/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2020 RDK Management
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
 * @file AampScheduler.h
 * @brief Class to schedule commands for async execution
 */

#ifndef __AAMP_SCHEDULER_H__
#define __AAMP_SCHEDULER_H__

#include <functional>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <thread>
#include <utility>
#include <atomic>
#include "AampDefine.h"
#include "AampEvent.h"

#include "AampConfig.h"
#include "AampLogManager.h"
#define AAMP_SCHEDULER_ID_MAX_VALUE INT_MAX  // 10000
#define AAMP_SCHEDULER_ID_DEFAULT 1		//ID ranges from DEFAULT to MAX


typedef std::function<void (void *)> AsyncTask;

/**
 * @brief Async task operations
 */
struct AsyncTaskObj
{
	AsyncTask mTask;
	void * mData;
	int mId;
	std::string mTaskName;
	std::shared_ptr<void> mOwner; /**< Keeps mData alive until the task object is destroyed, even if never executed */

	AsyncTaskObj(AsyncTask task, void *data, std::string tskName="", int id = AAMP_TASK_ID_INVALID, std::shared_ptr<void> owner = nullptr) :
				mTask(std::move(task)), mData(data), mId(id),mTaskName(std::move(tskName)), mOwner(std::move(owner))
	{
	}

	AsyncTaskObj(const AsyncTaskObj &other) : mTask(other.mTask), mData(other.mData), mId(other.mId),mTaskName(other.mTaskName), mOwner(other.mOwner)
	{
	}

	AsyncTaskObj& operator=(const AsyncTaskObj& other)
	{
		mTask = other.mTask;
		mData = other.mData;
		mId = other.mId;
		mTaskName = other.mTaskName;
		mOwner = other.mOwner;
		return *this;
	}
};

/**
 * @brief Scheduler class for asynchronous operations
 */
class AampScheduler
{
private:
	int mPlayerId;
public:
	/**
	 * @fn AampScheduler
	 */
	AampScheduler();

	AampScheduler(const AampScheduler&) = delete;
	AampScheduler& operator=(const AampScheduler&) = delete;
	/**
	 * @fn ~AampScheduler
	 */
	virtual ~AampScheduler();

	/**
	 * @fn ScheduleTask
	 *
	 * @param[in] obj - object to be scheduled
	 * @return int - scheduled task id
	 */
	int ScheduleTask(AsyncTaskObj obj);

	/**
	 * @fn RemoveAllTasks
	 *
	 * @return void
	 */
	void RemoveAllTasks();

	/**
	 * @fn RemoveTask
	 *
	 * @param[in] id - ID of task to be removed
	 * @return bool true if removed, false otherwise
	 */
	bool RemoveTask(int id);

	/**
	 * @fn StartScheduler
	 *
	 * @return void
	 */
	void StartScheduler(int playerId);

	/**
	 * @fn StopScheduler
	 *
	 * @return void
	 */
	void StopScheduler();

	/**
	 * @fn SuspendScheduler
	 *
	 * @return void
	 */
	void SuspendScheduler();

	/**
	 * @fn ResumeScheduler
	 *
	 * @return void
	 */
	void ResumeScheduler();

	/**
	 * @fn EnableScheduleTask
	 *
	 * @return void
	 */
	void EnableScheduleTask();

	/**
	 * @fn DisableScheduleTask
	 *
	 * @return void
	 */
	void DisableScheduleTask();

	/**
	 * @fn SetState
	 *
	 * @return void
	 */
	void SetState(AAMPPlayerState state);

protected:
	/**
	 * @fn ExecuteAsyncTask
	 *
	 * @return void
	 */
	void ExecuteAsyncTask();

	std::deque<AsyncTaskObj> mTaskQueue;	/**< Queue for storing scheduled tasks */
	std::mutex mQMutex;			/**< Mutex for accessing mTaskQueue */
	std::condition_variable mQCond;		/**< To notify when a task is queued in mTaskQueue */
	std::atomic<bool> mSchedulerRunning;	/**< Flag denotes if scheduler thread is running; written under mQMutex, read lock-free by ScheduleTask */
	std::thread mSchedulerThread;		/**< Scheduler thread */
	std::mutex mExMutex;			/**< Execution mutex for synchronization */
	std::unique_lock<std::mutex> mExLock;	/**< Lock to be used by SuspendScheduler and ResumeScheduler */
	int mNextTaskId;			/**< counter that holds ID value of next task to be scheduled */
	int mCurrentTaskId;			/**< ID of current executed task */
	bool mLockOut;				/**< flag indicates if the queue is locked out or not */
	std::atomic<AAMPPlayerState> mState;	/**< Player State - atomic for thread safety */
};

#endif /* __AAMP_SCHEDULER_H__ */
