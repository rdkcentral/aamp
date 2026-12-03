/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2026 RDK Management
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
 * @file AampTrickplayTransition.h
 * @brief Helpers for rate change (trickplay) transitions.
 *
 * AampTrickplayTransitionProfiler records how long each stage of a SetRate() driven
 * transition takes, from the SetRate() call to the first frame of the new rate, so
 * the cost of entering trickplay can be measured from a regular device log.
 *
 * AampDeferredSpeedChange holds back AAMP_EVENT_SPEED_CHANGED for iframe trickplay
 * until the first fragment of the new rate has been injected.
 */
#ifndef AAMP_TRICKPLAY_TRANSITION_H
#define AAMP_TRICKPLAY_TRANSITION_H

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>

/**
 * @brief Stages of a rate change transition, in the order they are normally reached
 */
enum class TrickplayTransitionStage
{
	StreamStopped,         /**< StreamAbstraction stopped (fetchers/injectors joined) */
	TeardownDone,          /**< TeardownStream() completed, including the sink flush */
	InitDone,              /**< StreamAbstraction Init()/InitTsbReader() completed */
	Started,               /**< Sink configured and StreamAbstraction Start() returned */
	FirstFragmentCached,   /**< First video media fragment downloaded or read from the TSB */
	FirstFragmentInjected, /**< First video media fragment injected */
	FirstFrame,            /**< Sink reported the first frame after the first injection */
	Count
};

/**
 * @brief Records the timing of a rate change transition and builds a one line summary
 */
class AampTrickplayTransitionProfiler
{
public:
	/**
	 * @brief Start profiling a transition, discarding any transition in progress
	 * @param[in] fromRate rate before the transition
	 * @param[in] toRate rate after the transition
	 * @param[in] startMs time at which the rate change was requested
	 * @return summary of the superseded transition, empty if there was none
	 */
	std::string Start(float fromRate, float toRate, long long startMs)
	{
		std::lock_guard<std::mutex> lock(mMutex);
		std::string superseded = mActive ? BuildSummary("superseded") : std::string();
		mFromRate = fromRate;
		mToRate = toRate;
		mStartMs = startMs;
		for (auto &mark : mMarkMs)
		{
			mark = -1;
		}
		mActive = true;
		return superseded;
	}

	/**
	 * @brief Record a stage; only the first occurrence of each stage is kept
	 * @param[in] stage stage reached
	 * @param[in] nowMs current time
	 * @param[out] summary set to the transition summary when the transition completes
	 * @return true if the transition completed with this stage
	 */
	bool Mark(TrickplayTransitionStage stage, long long nowMs, std::string &summary)
	{
		if (!mActive.load(std::memory_order_relaxed))
		{
			return false;
		}
		std::lock_guard<std::mutex> lock(mMutex);
		const int idx = static_cast<int>(stage);
		// Media cached or injected before the teardown, and a first frame reported before any media of the
		// new rate was injected, belong to the previous rate
		const bool previousRate =
			(stage >= TrickplayTransitionStage::FirstFragmentCached &&
			 mMarkMs[static_cast<int>(TrickplayTransitionStage::TeardownDone)] < 0) ||
			(stage == TrickplayTransitionStage::FirstFrame &&
			 mMarkMs[static_cast<int>(TrickplayTransitionStage::FirstFragmentInjected)] < 0);
		if (!mActive || mMarkMs[idx] >= 0 || previousRate)
		{
			return false;
		}
		mMarkMs[idx] = nowMs - mStartMs;
		if (stage == TrickplayTransitionStage::FirstFrame)
		{
			summary = BuildSummary("complete");
			mActive = false;
			return true;
		}
		return false;
	}

	/**
	 * @brief Stop profiling
	 * @return summary of the abandoned transition, empty if there was none
	 */
	std::string Stop()
	{
		std::lock_guard<std::mutex> lock(mMutex);
		std::string abandoned = mActive ? BuildSummary("abandoned") : std::string();
		mActive = false;
		return abandoned;
	}

	/**
	 * @brief Elapsed time of a stage
	 * @return ms from the rate change request to the stage, -1 if not reached
	 */
	long long GetStageMs(TrickplayTransitionStage stage)
	{
		std::lock_guard<std::mutex> lock(mMutex);
		return mMarkMs[static_cast<int>(stage)];
	}

	bool IsActive() const { return mActive.load(std::memory_order_relaxed); }

private:
	std::string BuildSummary(const char *outcome) const
	{
		static const char *kStageNames[static_cast<int>(TrickplayTransitionStage::Count)] =
			{"stop", "teardown", "init", "start", "cached", "injected", "frame"};
		char buf[256];
		int len = snprintf(buf, sizeof(buf), "rate %.2f->%.2f %s, ms since SetRate:", mFromRate, mToRate, outcome);
		for (int i = 0; i < static_cast<int>(TrickplayTransitionStage::Count) && len > 0 && len < static_cast<int>(sizeof(buf)); i++)
		{
			len += snprintf(buf + len, sizeof(buf) - len, " %s=%lld", kStageNames[i], mMarkMs[i]);
		}
		return std::string(buf);
	}

	std::mutex mMutex;
	std::atomic<bool> mActive{false};
	float mFromRate{0};
	float mToRate{0};
	long long mStartMs{0};
	long long mMarkMs[static_cast<int>(TrickplayTransitionStage::Count)]{-1, -1, -1, -1, -1, -1, -1};
};

/**
 * @brief Holds back the speed changed event of a trickplay transition until its first fragment is injected
 *
 * Expected use for one transition:
 *  - Arm() before the stream is torn down for the new rate, or Cancel() if the new rate is not deferred
 *  - ClearInjected() once the injectors of the previous rate have stopped
 *  - Defer() when the rate change completes; sends now if a fragment was already injected
 *  - OnFragmentInjected() from the injector; returns the deferred rate on the first media fragment
 *  - Expire() periodically, as a fallback if no fragment is ever injected
 *  - Cancel() when a newer speed change is notified or playback stops
 */
class AampDeferredSpeedChange
{
public:
	/**
	 * @brief Start waiting for the first fragment of a new rate, dropping any pending event
	 */
	void Arm()
	{
		std::lock_guard<std::mutex> lock(mMutex);
		mState = State::AwaitingInject;
		mInjected = false;
		mArmed = true;
	}

	/**
	 * @brief Forget fragments injected before this point, i.e. at the previous rate
	 */
	void ClearInjected()
	{
		std::lock_guard<std::mutex> lock(mMutex);
		mInjected = false;
	}

	/**
	 * @brief Defer the speed changed event for the armed transition
	 * @param[in] rate rate to report
	 * @param[in] nowMs current time
	 * @return true if the event must be sent now (not armed, or a fragment was already injected)
	 */
	bool Defer(float rate, long long nowMs)
	{
		return DeferAndRun(rate, nowMs, [](bool) {});
	}

	/**
	 * @brief Defer the event and run its notification while serialized with other transitions
	 * @param[in] rate rate to report
	 * @param[in] nowMs current time
	 * @param[in] notify called with true when the event must be sent now
	 * @return true if the event must be sent now
	 */
	template<typename Notify>
	bool DeferAndRun(float rate, long long nowMs, Notify notify)
	{
		std::lock_guard<std::mutex> lock(mMutex);
		const bool sendNow = mState != State::AwaitingInject || mInjected;
		if (sendNow)
		{
			ResetLocked();
		}
		else
		{
			mState = State::Pending;
			mRate = rate;
			mDeferredAtMs = nowMs;
		}
		notify(sendNow);
		return sendNow;
	}

	/**
	 * @brief Called when a video media fragment is injected
	 * @param[out] rate deferred rate to report
	 * @return true if the deferred event must be sent now
	 */
	bool OnFragmentInjected(float &rate)
	{
		return OnFragmentInjectedAndRun([&rate](float deferredRate) {
			rate = deferredRate;
		});
	}

	/**
	 * @brief Release a deferred event while serialized with cancellation and enqueueing
	 * @param[in] notify called with the deferred rate when an event is released
	 * @return true if a deferred event was released
	 */
	template<typename Notify>
	bool OnFragmentInjectedAndRun(Notify notify)
	{
		std::lock_guard<std::mutex> lock(mMutex);
		if (mState == State::Pending)
		{
			const float rate = mRate;
			ResetLocked();
			notify(rate);
			return true;
		}
		mInjected = (mState == State::AwaitingInject);
		return false;
	}

	/**
	 * @brief Release a deferred event that has waited too long
	 * @param[in] nowMs current time
	 * @param[in] timeoutMs maximum time to hold back the event
	 * @param[out] rate deferred rate to report
	 * @return true if the deferred event must be sent now
	 */
	bool Expire(long long nowMs, long long timeoutMs, float &rate)
	{
		return ExpireAndRun(nowMs, timeoutMs, [&rate](float deferredRate) {
			rate = deferredRate;
		});
	}

	/**
	 * @brief Release an expired event while serialized with cancellation and enqueueing
	 * @param[in] nowMs current time
	 * @param[in] timeoutMs maximum time to hold back the event
	 * @param[in] notify called with the deferred rate when the event expires
	 * @return true if a deferred event was released
	 */
	template<typename Notify>
	bool ExpireAndRun(long long nowMs, long long timeoutMs, Notify notify)
	{
		std::lock_guard<std::mutex> lock(mMutex);
		if (mState == State::Pending && (nowMs - mDeferredAtMs) >= timeoutMs)
		{
			const float rate = mRate;
			ResetLocked();
			notify(rate);
			return true;
		}
		return false;
	}

	/**
	 * @brief Drop any armed or pending event
	 */
	void Cancel()
	{
		CancelAndRun([] {});
	}

	/**
	 * @brief Cancel any deferred event and run its replacement notification atomically
	 * @param[in] notify called after pending state is cleared
	 */
	template<typename Notify>
	void CancelAndRun(Notify notify)
	{
		std::lock_guard<std::mutex> lock(mMutex);
		ResetLocked();
		notify();
	}

	bool IsArmed() const { return mArmed.load(std::memory_order_relaxed); }

private:
	enum class State
	{
		Idle,           /**< nothing deferred */
		AwaitingInject, /**< armed, rate change still in progress */
		Pending         /**< rate change done, event waiting for the first fragment */
	};

	void ResetLocked()
	{
		mState = State::Idle;
		mInjected = false;
		mArmed = false;
	}

	std::mutex mMutex;
	std::atomic<bool> mArmed{false};
	State mState{State::Idle};
	bool mInjected{false};
	float mRate{0};
	long long mDeferredAtMs{0};
};

#endif /* AAMP_TRICKPLAY_TRANSITION_H */
