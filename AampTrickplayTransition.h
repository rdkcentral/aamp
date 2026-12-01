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
	FirstFragmentInjected, /**< Injection of the first video media fragment started */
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
		// Media cached or injected before the teardown, and a first frame reported before injection of the
		// new rate's media started, belong to the previous rate. The first frame may be reported while
		// the first fragment is still being injected, so completing injection is not required.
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

#endif /* AAMP_TRICKPLAY_TRANSITION_H */
