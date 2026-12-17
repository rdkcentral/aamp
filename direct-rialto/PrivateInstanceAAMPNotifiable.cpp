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
 * @file PrivateInstanceAAMPNotifiable.cpp
 * @brief Forwards IStreamSinkNotifiable calls to PrivateInstanceAAMP.
 */

#include "PrivateInstanceAAMPNotifiable.h"
#include "priv_aamp.h"
#include "StreamAbstractionAAMP.h"
#include "AampStreamSinkManager.h"
#include "AampLogManager.h"
#include <cinttypes>
#include <memory>

// ---------------------------------------------------------------------------
// Parameter structures for async task dispatch.
//
// Each void IStreamSinkNotifiable method schedules its work on the AAMP
// scheduler thread via ScheduleAsyncTask rather than calling PrivateInstanceAAMP
// directly.  This breaks the potential AB/BA deadlock where the Rialto
// callback thread holds a Rialto lock and tries to acquire an AAMP lock
// (mLock / mStreamLock) while the AAMP thread holds the same AAMP lock and
// waits for a Rialto call to return.
//
// Methods with extra parameters beyond the AAMP pointer use a shared_ptr-owned
// struct carried through the void * arg.  Methods with no extra parameters
// pass m_aamp directly as the arg.
//
// The struct is owned by a shared_ptr handed to the scheduler, so it is freed
// even if the queued task is discarded without being executed.
// ---------------------------------------------------------------------------

namespace {

struct NotifyFirstFrameReceivedArgs
{
	PrivateInstanceAAMP *aamp;
	unsigned long ccDecoderHandle;
};

struct NotifyFirstBufferProcessedArgs
{
	PrivateInstanceAAMP *aamp;
	std::string videoRectangle;
};

struct MonitorProgressArgs
{
	PrivateInstanceAAMP *aamp;
	bool sync;
	bool beginningOfStream;
};

struct NotifySpeedChangedArgs
{
	PrivateInstanceAAMP *aamp;
	float rate;
	bool changeState;
};

struct NotifyBufferUnderflowArgs
{
	PrivateInstanceAAMP *aamp;
	AampMediaType type;
};

struct NotifyPlaybackErrorArgs
{
	PrivateInstanceAAMP *aamp;
	AAMPTuneFailure failure;
	std::string description;
	bool isRetryEnabled;
};

struct SendMonitorAvEventArgs
{
	PrivateInstanceAAMP *aamp;
	std::string status;
	int64_t videoPositionMs;
	int64_t audioPositionMs;
	uint64_t timeInStateMs;
	uint64_t droppedFrames;
};

} // namespace

PrivateInstanceAAMPNotifiable::PrivateInstanceAAMPNotifiable(
	PrivateInstanceAAMP *aamp) noexcept
	: m_aamp{aamp}
{
}

void PrivateInstanceAAMPNotifiable::ChangeAamp(
	PrivateInstanceAAMP *newAamp) noexcept
{
	AAMPLOG_TRACE("newAamp=%p", newAamp);
	m_aamp = newAamp;
}

void PrivateInstanceAAMPNotifiable::NotifyFirstFrameReceived(
	unsigned long ccDecoderHandle)
{
	AAMPLOG_TRACE("ccDecoderHandle=%lu", ccDecoderHandle);
	auto args = std::make_shared<NotifyFirstFrameReceivedArgs>(NotifyFirstFrameReceivedArgs{m_aamp, ccDecoderHandle});
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *a = static_cast<NotifyFirstFrameReceivedArgs *>(p);
		a->aamp->NotifyFirstFrameReceived(a->ccDecoderHandle);
		return 0;
	}, args.get(), "NotifyFirstFrameReceived", args);
}

void PrivateInstanceAAMPNotifiable::NotifyFirstBufferProcessed(
	const std::string &videoRectangle)
{
	AAMPLOG_TRACE("videoRectangle=%s", videoRectangle.c_str());
	auto args = std::make_shared<NotifyFirstBufferProcessedArgs>(NotifyFirstBufferProcessedArgs{m_aamp, videoRectangle});
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *a = static_cast<NotifyFirstBufferProcessedArgs *>(p);
		a->aamp->NotifyFirstBufferProcessed(a->videoRectangle);
		return 0;
	}, args.get(), "NotifyFirstBufferProcessed", args);
}

void PrivateInstanceAAMPNotifiable::NotifyFirstVideoFrameDisplayed()
{
	AAMPLOG_TRACE("NotifyFirstVideoFrameDisplayed");
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		static_cast<PrivateInstanceAAMP *>(p)->NotifyFirstVideoFrameDisplayed();
		return 0;
	}, m_aamp, "NotifyFirstVideoFrameDisplayed");
}

void PrivateInstanceAAMPNotifiable::LogFirstFrame()
{
	AAMPLOG_TRACE("LogFirstFrame");
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		static_cast<PrivateInstanceAAMP *>(p)->LogFirstFrame();
		return 0;
	}, m_aamp, "LogFirstFrame");
}

void PrivateInstanceAAMPNotifiable::LogFirstBuffer(long long steadyTsMs)
{
	AAMPLOG_TRACE("LogFirstBuffer");
	// The timestamp travels with the task so profiling keeps the time the
	// sample was accepted rather than the time the task runs.
	struct FirstBufferTask
	{
		PrivateInstanceAAMP *aamp;
		long long steadyTsMs;
	};
	auto data = std::make_shared<FirstBufferTask>(
		FirstBufferTask{m_aamp, steadyTsMs});
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *t = static_cast<FirstBufferTask *>(p);
		t->aamp->profiler.ProfilePerformed(
			PROFILE_BUCKET_FIRST_BUFFER, t->steadyTsMs);
		return 0;
	}, data.get(), "LogFirstBuffer", data);
}

void PrivateInstanceAAMPNotifiable::LogTuneComplete()
{
	AAMPLOG_TRACE("LogTuneComplete");
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		static_cast<PrivateInstanceAAMP *>(p)->LogTuneComplete();
		return 0;
	}, m_aamp, "LogTuneComplete");
}

void PrivateInstanceAAMPNotifiable::NotifyEOSReached()
{
	AAMPLOG_TRACE("NotifyEOSReached");
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		static_cast<PrivateInstanceAAMP *>(p)->NotifyEOSReached();
		return 0;
	}, m_aamp, "NotifyEOSReached");
}

void PrivateInstanceAAMPNotifiable::MonitorProgress(
	bool sync, bool beginningOfStream)
{
	AAMPLOG_TRACE("sync=%d beginningOfStream=%d", sync, beginningOfStream);
	auto args = std::make_shared<MonitorProgressArgs>(MonitorProgressArgs{m_aamp, sync, beginningOfStream});
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *a = static_cast<MonitorProgressArgs *>(p);
		a->aamp->MonitorProgress(a->sync, a->beginningOfStream);
		return 0;
	}, args.get(), "MonitorProgress", args);
}

double PrivateInstanceAAMPNotifiable::GetProgressReportIntervalSeconds()
{
	double intervalSeconds = 0.0;
	if (m_aamp == nullptr || m_aamp->mConfig == nullptr)
	{
		AAMPLOG_WARN("AAMP or config is null while reading progress interval");
	}
	else
	{
		intervalSeconds =
			m_aamp->mConfig->GetConfigValue(eAAMPConfig_ReportProgressInterval);
	}
	AAMPLOG_TRACE("intervalSeconds=%f", intervalSeconds);
	return intervalSeconds;
}

void PrivateInstanceAAMPNotifiable::NotifySpeedChanged(
	float rate, bool changeState)
{
	AAMPLOG_TRACE("rate=%f changeState=%d", rate, changeState);
	auto args = std::make_shared<NotifySpeedChangedArgs>(NotifySpeedChangedArgs{m_aamp, rate, changeState});
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *a = static_cast<NotifySpeedChangedArgs *>(p);
		a->aamp->NotifySpeedChanged(a->rate, a->changeState);
		return 0;
	}, args.get(), "NotifySpeedChanged", args);
}

AAMPPlayerState PrivateInstanceAAMPNotifiable::GetState()
{
	AAMPPlayerState state = m_aamp->GetState();
	AAMPLOG_TRACE("state=%d", static_cast<int>(state));
	return state;
}

void PrivateInstanceAAMPNotifiable::NotifyBufferUnderflow(AampMediaType type)
{
	AAMPLOG_TRACE("type=%d", static_cast<int>(type));
	auto args = std::make_shared<NotifyBufferUnderflowArgs>(NotifyBufferUnderflowArgs{m_aamp, type});
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *a = static_cast<NotifyBufferUnderflowArgs *>(p);
		if (a->aamp->mConfig && a->aamp->mConfig->IsConfigSet(eAAMPConfig_EnableAampUnderflowMonitor))
		{
			AAMPLOG_INFO(
				"Underflow will be handled by AampUnderflowMonitor, "
				"skipping retune for mediaType=%d",
				static_cast<int>(a->type));
		}
		else
		{
			a->aamp->ScheduleRetune(eGST_ERROR_UNDERFLOW, a->type);
		}
		return 0;
	}, args.get(), "NotifyBufferUnderflow", args);
}

void PrivateInstanceAAMPNotifiable::NotifyPlaybackError(
	AAMPTuneFailure failure, const std::string &description,
	bool isRetryEnabled)
{
	AAMPLOG_TRACE("failure=%d isRetryEnabled=%d description=%s",
		static_cast<int>(failure), isRetryEnabled, description.c_str());
	auto args = std::make_shared<NotifyPlaybackErrorArgs>(NotifyPlaybackErrorArgs{
		m_aamp, failure, description, isRetryEnabled});
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *a = static_cast<NotifyPlaybackErrorArgs *>(p);
		a->aamp->SendErrorEvent(
			a->failure, a->description.c_str(), a->isRetryEnabled);
		return 0;
	}, args.get(), "NotifyPlaybackError", args);
}

void PrivateInstanceAAMPNotifiable::NotifyOutputProtectionRecovered()
{
	AAMPLOG_TRACE("NotifyOutputProtectionRecovered");
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *aamp = static_cast<PrivateInstanceAAMP *>(p);
		// Mute the sink directly (transient, sink-scoped), not aamp's own
		// SetVideoMute() - that sets the persistent video_muted flag, which
		// TuneHelper() would then re-apply forever on the retuned pipeline.
		StreamSink *sink = AampStreamSinkManager::GetInstance().GetStreamSink(aamp);
		if (sink)
		{
			sink->SetVideoMute(true);
		}
		aamp->ScheduleRetune(eGST_ERROR_OUTPUT_PROTECTION_ERROR, eMEDIATYPE_VIDEO);
		return 0;
	}, m_aamp, "NotifyOutputProtectionRecovered");
}

void PrivateInstanceAAMPNotifiable::NotifyPipelineFailure()
{
	AAMPLOG_WARN("Rialto pipeline FAILURE - scheduling retune");
	if (m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *aamp = static_cast<PrivateInstanceAAMP *>(p);
		aamp->ScheduleRetune(eGST_ERROR_GST_PIPELINE_INTERNAL, eMEDIATYPE_VIDEO);
		return 0;
	}, m_aamp, "NotifyPipelineFailure") == AAMP_TASK_ID_INVALID)
	{
		AAMPLOG_ERR("Failed to schedule retune for Rialto pipeline FAILURE");
	}
}

// CompleteDiscontinuityDataDeliverForPTSRestamp() and
// NotifyPipelinePausedToUnderflowMonitor() are called synchronously, unlike
// the notifications above.  Those are deferred via ScheduleAsyncTask because
// they originate on a Rialto IPC callback thread that may be holding a
// Rialto-side lock while AAMP holds its own lock (AB/BA deadlock risk).
// These two instead run on AAMP's own fragment-injector thread, and the
// GStreamer reference (AAMPGstPlayer::Discontinuity()) makes the equivalent
// calls synchronously from the same call chain, so this adds no new hazard.
// Note PrivateInstanceAAMP::Discontinuity() still holds mLock across the
// sink call: re-entering AAMP here is safe because mLock is recursive and
// both targets are leaf operations that take only their own mutex
// (mDiscoCompleteLock / mUnderflowMonitorMutex) and never call back out.
void PrivateInstanceAAMPNotifiable::CompleteDiscontinuityDataDeliverForPTSRestamp(
	AampMediaType type)
{
	AAMPLOG_TRACE("type=%d", static_cast<int>(type));
	m_aamp->CompleteDiscontinuityDataDeliverForPTSRestamp(type);
}

void PrivateInstanceAAMPNotifiable::NotifyPipelinePausedToUnderflowMonitor()
{
	AAMPLOG_TRACE("NotifyPipelinePausedToUnderflowMonitor");
	// Read without mStreamLock, matching the GStreamer reference; the null
	// check guards the common teardown race, not object lifetime.
	if (m_aamp->mpStreamAbstractionAAMP)
	{
		m_aamp->mpStreamAbstractionAAMP->NotifyPipelinePausedToUnderflowMonitor();
	}
}

void PrivateInstanceAAMPNotifiable::SendMonitorAvEvent(
	const std::string &status,
	int64_t videoPositionMs,
	int64_t audioPositionMs,
	uint64_t timeInStateMs,
	uint64_t droppedFrames)
{
	AAMPLOG_TRACE("status=%s videoMs=%" PRId64 " audioMs=%" PRId64
		" timeInStateMs=%" PRIu64 " dropped=%" PRIu64,
		status.c_str(), videoPositionMs, audioPositionMs,
		timeInStateMs, droppedFrames);
	auto args = std::make_shared<SendMonitorAvEventArgs>(SendMonitorAvEventArgs{
		m_aamp, status, videoPositionMs, audioPositionMs,
		timeInStateMs, droppedFrames});
	m_aamp->ScheduleAsyncTask([](void *p) -> int {
		auto *a = static_cast<SendMonitorAvEventArgs *>(p);
		a->aamp->SendMonitorAvEvent(
			a->status, a->videoPositionMs, a->audioPositionMs,
			a->timeInStateMs, a->droppedFrames);
		return 0;
	}, args.get(), "SendMonitorAvEvent", args);
}
