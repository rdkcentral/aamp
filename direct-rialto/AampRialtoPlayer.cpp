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
 * @file AampRialtoPlayer.cpp
 * @brief Implementation of AampRialtoPlayer - all StreamSink calls are
 *        forwarded to the internally owned AAMPGstPlayer instance.
 */

#include "AampRialtoPlayer.h"
#include "AampRialtoMediaPipelineClient.h"
#include "AampRialtoMediaSource.h"
#include "AampDrmBridge.h"
#include "AampLogManager.h"
#include "PrivateInstanceAAMPNotifiable.h"
#include "priv_aamp.h"
#include "IControl.h"
#include "AampRialtoControlBackend.h"
#include "AampRialtoMonitorAV.h"
#include "PlayerCCManager.h"
#include "ID3Metadata.hpp"
#include "AampSegmentInfo.hpp"
#include <glib.h>
#include <chrono>
#include <cinttypes>
#include <algorithm>
#include <limits>

// Running with real Rialto on Ubuntu locks up intermittently
// due to no TextTrack sink on Rialto Server, this disables
// subtitle support
//#define RIALTO_PLAYER_DISABLE_SUBTITLES

// ---------------------------------------------------------------------------
// Rialto -> AAMP log bridge
// ---------------------------------------------------------------------------

void AampRialtoPlayer::RialtoLogHandler::log(
	Level level,
	const std::string &file,
	int line,
	const std::string &function,
	const std::string &message)
{
	const char *tag = "RialtoClient";
	switch (level)
	{
	case Level::Fatal:
	case Level::Error:
		AAMPLOG_ERR("%s [%s:%d %s] %s",
			tag, file.c_str(), line, function.c_str(), message.c_str());
		break;
	case Level::Warning:
		AAMPLOG_WARN("%s [%s:%d %s] %s",
			tag, file.c_str(), line, function.c_str(), message.c_str());
		break;
	case Level::Milestone:
		AAMPLOG_MIL("%s [%s:%d %s] %s",
			tag, file.c_str(), line, function.c_str(), message.c_str());
		break;
	case Level::Info:
		AAMPLOG_INFO("%s [%s:%d %s] %s",
			tag, file.c_str(), line, function.c_str(), message.c_str());
		break;
	case Level::Debug:
	case Level::External:
	default:
		AAMPLOG_TRACE("%s [%s:%d %s] %s",
			tag, file.c_str(), line, function.c_str(), message.c_str());
		break;
	}
}

// ---------------------------------------------------------------------------
// ProgressTimer implementation
// ---------------------------------------------------------------------------

AampRialtoPlayer::ProgressTimer::~ProgressTimer()
{
	stop();
}

void AampRialtoPlayer::ProgressTimer::start(guint interval_ms, Callback cb)
{
	if (started)
	{
		AAMPLOG_INFO("Progress timer already running");
		return;
	}

	if (interval_ms == 0)
	{
		AAMPLOG_WARN("Invalid interval=%u ms; timer not started", interval_ms);
		return;
	}

	interval = interval_ms;
	callback = std::move(cb);
	started = true;

	// Run immediately first
	runOnce();

	// Then schedule periodic timeout
	source_id = g_timeout_add(interval, &ProgressTimer::timeout_handler, this);

	if (source_id == 0)
	{
		AAMPLOG_WARN("Failed to schedule progress timer");
		started = false;
		callback = nullptr;
	}
	else
	{
		AAMPLOG_INFO("Started progress timer (interval=%u ms)", interval);
	}
}

void AampRialtoPlayer::ProgressTimer::kick()
{
	if (!started)
	{
		return;
	}

	// Remove the existing periodic source first so it cannot fire
	// concurrently with the immediate runOnce() call below.
	if (source_id != 0)
	{
 		if (!g_source_remove(source_id))
 		{
 			AAMPLOG_WARN("Failed to remove progress timer id=%u", source_id);
 		}
	}

	// Dispatch immediately.
	runOnce();

	// Reschedule the periodic timeout, resetting the interval from now.
	source_id = g_timeout_add(interval, &ProgressTimer::timeout_handler, this);
	if (source_id == 0)
	{
		AAMPLOG_WARN("Failed to reschedule progress timer after kick");
		started = false;
	}
	else
	{
		AAMPLOG_INFO("Progress timer kicked (rescheduled)");
	}
}

void AampRialtoPlayer::ProgressTimer::stop()
{
	if (!started)
	{
		return;
	}

	if (source_id != 0)
	{
 		if (!g_source_remove(source_id))
 		{
 			AAMPLOG_WARN("Failed to remove progress timer id=%u", source_id);
 		}
		source_id = 0;
	}

	started = false;
	callback = nullptr;
	AAMPLOG_INFO("Stopped progress timer");
}

gboolean AampRialtoPlayer::ProgressTimer::timeout_handler(gpointer data)
{
	auto *self = static_cast<ProgressTimer *>(data);
	self->runOnce();
	return G_SOURCE_CONTINUE;
}

void AampRialtoPlayer::ProgressTimer::runOnce()
{
	if (callback)
	{
		callback();
	}
}

namespace {
	/// Upper bound for the wait on Rialto's application state transitioning
	/// to RUNNING.  In practice the transition completes in a few milliseconds;
	/// the timeout exists only to avoid a permanent hang if the Rialto server
	/// never reports RUNNING.
	constexpr int kRialtoRunningTimeoutMs = 2000;

	constexpr unsigned int kMsPerSecond = 1000;

	/// Rialto timestamps are int64 ns and become an unsigned GstClockTime on
	/// the server, so a negative PTS turns into a huge value the sink never
	/// renders (GStreamer 1.20's system clock can spin on it and block
	/// teardown). Such samples lie before the segment start, so GStreamer's
	/// segment clipping would discard them on the legacy path. Values that
	/// do not fit in int64 ns (including NaN) are rejected too, as the
	/// conversion would be undefined.
	bool isInjectablePts(double pts)
	{
		constexpr double kMaxPtsSeconds =
			static_cast<double>(std::numeric_limits<int64_t>::max() / kNsPerSecond);
		return pts >= 0.0 && pts < kMaxPtsSeconds;
	}

	/// Deliberately no default: the compiler's switch-enum warning flags a
	/// new StreamOutputFormat enumerator here, so a new audio format is not
	/// missed.
	bool isAudioOutputFormat(StreamOutputFormat format)
	{
		switch (format)
		{
		case FORMAT_AUDIO_ES_MP3:
		case FORMAT_AUDIO_ES_AAC:
		case FORMAT_AUDIO_ES_AAC_RAW:
		case FORMAT_AUDIO_ES_AC3:
		case FORMAT_AUDIO_ES_EC3:
		case FORMAT_AUDIO_ES_ATMOS:
		case FORMAT_AUDIO_ES_AC4:
			return true;
		case FORMAT_INVALID:
		case FORMAT_MPEGTS:
		case FORMAT_ISO_BMFF:
		case FORMAT_VIDEO_ES_H264:
		case FORMAT_VIDEO_ES_HEVC:
		case FORMAT_VIDEO_ES_MPEG2:
		case FORMAT_SUBTITLE_WEBVTT:
		case FORMAT_SUBTITLE_TTML:
		case FORMAT_SUBTITLE_MP4:
		case FORMAT_UNKNOWN:
			return false;
		}
		return false;
	}
}

// ---------------------------------------------------------------------------
// Source lookup helpers
// ---------------------------------------------------------------------------

AampMediaType AampRialtoPlayer::toSourceSlot(AampMediaType aampTrack) const
{
	return (aampTrack == eMEDIATYPE_VIDEO &&
		m_audioInVideoSlot.load(std::memory_order_relaxed))
		? eMEDIATYPE_AUDIO : aampTrack;
}

AampMediaType AampRialtoPlayer::toAampTrack(AampMediaType sourceSlot) const
{
	return (sourceSlot == eMEDIATYPE_AUDIO &&
		m_audioInVideoSlot.load(std::memory_order_relaxed))
		? eMEDIATYPE_VIDEO : sourceSlot;
}

bool AampRialtoPlayer::isEosDuringTrickplay(
	const AampRialtoMediaSource *source) const
{
	return source &&
		((source == m_sources[eMEDIATYPE_AUDIO].get() &&
		  !m_audioInVideoSlot.load(std::memory_order_relaxed)) ||
		 source == m_sources[eMEDIATYPE_SUBTITLE].get());
}

AampRialtoMediaSource *AampRialtoPlayer::getSource(AampMediaType type)
{
	auto idx = static_cast<size_t>(toSourceSlot(type));
	if (idx < kMaxSourceTypes)
	{
		return m_sources[idx].get();
	}
	return nullptr;
}

AampRialtoMediaSource *AampRialtoPlayer::findSourceByRialtoId(
	int32_t rialtoSourceId)
{
	for (auto &source : m_sources)
	{
		if (source && source->sourceId() == rialtoSourceId)
		{
			return source.get();
		}
	}
	return nullptr;
}

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

// Defined in AampRialtoSourceCreators.cpp (production) or
// FakeAampRialtoSourceCreators.cpp (tests).
SourceCreator makeDefaultSourceCreator();

AampRialtoPlayer::AampRialtoPlayer(
	PrivateInstanceAAMP *aamp,
	id3_callback_t id3HandlerCallback,
	std::function<void(const unsigned char *, int, int, int)> exportFrames)
	: AampRialtoPlayer(
		aamp,
		/*notifiable=*/nullptr,
		/*controlBackend=*/nullptr,  // lazily created in Configure()
		id3HandlerCallback,
		std::move(exportFrames),
		makeDefaultSourceCreator())
{
}

AampRialtoPlayer::AampRialtoPlayer(
	PrivateInstanceAAMP *aamp,
	IStreamSinkNotifiable *notifiable,
	std::unique_ptr<IRialtoControlBackend> controlBackend,
	id3_callback_t id3HandlerCallback,
	std::function<void(const unsigned char *, int, int, int)> exportFrames,
	SourceCreator sourceCreator)
	: m_aamp(aamp)
	, m_controlBackend(std::move(controlBackend))
	, m_ID3MetadataHandler{std::move(id3HandlerCallback)}
	, m_sourceCreator(std::move(sourceCreator))
	, m_client(nullptr)
	, m_pipeline(nullptr)
{
	if (notifiable == nullptr)
	{
		m_notifiableAdapter = std::make_unique<PrivateInstanceAAMPNotifiable>(aamp);
		m_notifiable = m_notifiableAdapter.get();
	}
	else
	{
		m_notifiable = notifiable;
	}
	AAMPLOG_INFO("AampRialtoPlayer: constructed, aamp=%p", aamp);
}

AampRialtoPlayer::~AampRialtoPlayer()
{
	StopProgressTimer();
	for (auto &source : m_sources)
	{
		if (source)
		{
			source->unblockInjection(m_pipeline.get(), "~AampRialtoPlayer");
		}
	}
	// The CC manager singleton may still hold this object's IDirectRialtoCC*
	// (e.g. multi-pipeline mode, where its GetId()/Release() refcount is
	// shared with other, still-live AampRialtoPlayer instances). Clear it
	// now to avoid leaving a dangling handle. Cast explicitly - multiple
	// inheritance means the IDirectRialtoCC* subobject address can differ
	// from `this`, and it must match what GetCCHandle() originally stored.
	if (PlayerCCManager::HasInstance())
	{
		PlayerCCManager::GetInstance()->InvalidateHandle(
			static_cast<IDirectRialtoCC *>(this));
	}
	AAMPLOG_INFO("AampRialtoPlayer: destroyed");
}

// ---------------------------------------------------------------------------
// StreamSink overrides
// ---------------------------------------------------------------------------

bool AampRialtoPlayer::ShouldRecreatePipeline(
	StreamOutputFormat videoFormat,
	StreamOutputFormat audioFormat,
	StreamOutputFormat subFormat,
	bool bESChangeStatus,
	bool setReadyAfterPipelineCreation) const
{
	// No pipeline (never created, creation failed, or torn down by Stop())
	// and the explicit override flags always force a full recreation.
	if (!m_pipeline ||
	    bESChangeStatus ||
	    setReadyAfterPipelineCreation)
	{
		AAMPLOG_INFO("ShouldRecreatePipeline true ");
		return true;
	}

	const auto *videoSrc = m_sources[eMEDIATYPE_VIDEO].get();
	const auto *audioSrc = m_sources[eMEDIATYPE_AUDIO].get();
	const auto *subtitleSrc = m_sources[eMEDIATYPE_SUBTITLE].get();

	// Video track: any change  add, remove, or codec change - needs rebuild.
	if (videoSrc == nullptr)
	{
		if (videoFormat != FORMAT_INVALID)
		{
			AAMPLOG_INFO("Video: ShouldRecreatePipeline true");
			return true;  // Need to add video source.
		}
	}
	else if (videoFormat == FORMAT_INVALID)
	{
		AAMPLOG_INFO("Video source going away: ShouldRecreatePipeline true");
		return true;  // Video source going away.
	}
	// FORMAT_UNKNOWN on either side means the codec isn't known yet (e.g.
	// muxed HLS-TS before PMT parsing) - not a genuine codec change.
	else if (videoFormat != FORMAT_UNKNOWN &&
	         videoSrc->format() != FORMAT_UNKNOWN &&
	         videoSrc->format() != videoFormat)
	{
		AAMPLOG_INFO("Video codec changed (old=%d, new=%d): ShouldRecreatePipeline true",
			videoSrc->format(), videoFormat);
		return true;  // Video codec changed.
	}

	// Audio track: FORMAT_INVALID while a source exists is the trickplay-EOS
	// case.  That is handled separately in Configure() and does NOT require
	// a pipeline rebuild.
	if (audioSrc == nullptr)
	{
		if (audioFormat != FORMAT_INVALID)
		{
			AAMPLOG_INFO("Need to add audio source: ShouldRecreatePipeline true");
			return true;  // Need to add audio source.
		}
	}
	else if (audioFormat != FORMAT_INVALID &&
	         audioFormat != FORMAT_UNKNOWN &&
	         audioSrc->format() != FORMAT_UNKNOWN &&
	         audioSrc->format() != audioFormat)
	{
		AAMPLOG_INFO("Audio codec changed to a different valid format (old=%d, new=%d): ShouldRecreatePipeline true",
			audioSrc->format(), audioFormat);
		return true;  // Audio codec changed to a different valid format.
	}

	const int rate = m_rate.load(std::memory_order_relaxed);
	if(rate == AAMP_NORMAL_PLAY_RATE)
	{
		// A missing subtitle source only forces recreation when a sidecar
		// subtitle format is actually requested - e.g. an audio-only
		// pipeline has no subtitle source at all and subFormat stays
		// FORMAT_INVALID, which must not trigger a rebuild.
		if (subtitleSrc == nullptr)
		{
			if (subFormat == FORMAT_SUBTITLE_TTML ||
			    subFormat == FORMAT_SUBTITLE_MP4 ||
			    subFormat == FORMAT_SUBTITLE_WEBVTT)
			{
				AAMPLOG_INFO("Need to add subtitle source: ShouldRecreatePipeline true");
				return true;
			}
		}
		else if (subtitleSrc->format() != subFormat)
		{
			AAMPLOG_INFO("subFormat=%d, subtitleSrc->format()=%d. ShouldRecreatePipeline true", subFormat, subtitleSrc->format());
			return true;
		}
	}

	AAMPLOG_INFO("EXIT ShouldRecreatePipeline false");
	return false;
}

// ---------------------------------------------------------------------------
// WaitForFlushToComplete
// ---------------------------------------------------------------------------

void AampRialtoPlayer::WaitForFlushToComplete()
{
	std::unique_lock<std::mutex> lock(m_flushMutex);
	// Block until the state machine leaves FLUSHING.  Holds m_flushMutex
	// while the predicate is evaluated so that the optional claim below is
	// atomic with the check: no concurrent caller can pass the predicate
	// and also claim FLUSHING before us.
	m_flushCv.wait(lock, [this]()
	{
		return m_stateMachine.currentState() != PlayerStateId::FLUSHING;
	});
}

void AampRialtoPlayer::Configure(
	StreamCodecInfo&& codecInfo,
	bool bESChangeStatus,
	bool setReadyAfterPipelineCreation)
{
	// GstStreamOutputFormat and StreamOutputFormat share the same
	// enumerator order (see PrivateInstanceAAMP::GetMediaCodecInfo()).
	const StreamOutputFormat reportedVideoFormat =
		static_cast<StreamOutputFormat>(codecInfo.video.mCodecFormat);
	const StreamOutputFormat reportedAudioFormat =
		static_cast<StreamOutputFormat>(codecInfo.audio.mCodecFormat);
	const StreamOutputFormat subFormat =
		static_cast<StreamOutputFormat>(codecInfo.subtitle.mCodecFormat);

	// Audio-only content can arrive as an audio codec on the video slot
	// with no audio track.  Rialto needs an audio source for it, so treat
	// it as audio-only on the audio slot; getSource() redirects the VIDEO
	// track to that source.
	const bool audioInVideoSlot =
		isAudioOutputFormat(reportedVideoFormat) &&
		reportedAudioFormat == FORMAT_INVALID;
	const StreamOutputFormat videoFormat =
		audioInVideoSlot ? FORMAT_INVALID : reportedVideoFormat;
	const StreamOutputFormat audioFormat =
		audioInVideoSlot ? reportedVideoFormat : reportedAudioFormat;

	AAMPLOG_INFO("videoFormat=%d videoEncrypted=%d audioFormat=%d audioEncrypted=%d subFormat=%d subtitleEncrypted=%d bESChangeStatus=%d setReadyAfterPipelineCreation=%d audioInVideoSlot=%d",
		static_cast<int>(reportedVideoFormat), static_cast<int>(codecInfo.video.mIsEncrypted),
		static_cast<int>(reportedAudioFormat), static_cast<int>(codecInfo.audio.mIsEncrypted),
		static_cast<int>(subFormat), static_cast<int>(codecInfo.subtitle.mIsEncrypted),
		bESChangeStatus, setReadyAfterPipelineCreation, audioInVideoSlot);

	// If a flush cycle is in progress, block until all sources finish
	// flushing so m_rate is committed before ShouldRecreatePipeline reads it.
	WaitForFlushToComplete();

	StopProgressTimer();

	// Configure() cannot tell whether the caller will follow up with an
	// explicit Flush() carrying the real position (e.g. DASH, or HLS TS)
	// or not at all (HLS MP4: DoEarlyStreamSinkFlush()/
	// DoStreamSinkFlushOnDiscontinuity() are both false for ISO BMFF, since
	// that format historically relied on a media-processor-level delayed
	// flush that AampMp4Demuxer does not implement). So every Configure()
	// unconditionally arms the deferred-flush mechanism and gates existing
	// sources: whichever of Flush() or MaybeFlushForPendingPosition() (via
	// the first post-Configure() sample) resolves the real position first
	// clears it. AttachSource() also clears it directly when a fresh
	// NEWLY_ATTACHED already establishes a definitive baseline, so an
	// ordinary tune's first sample does not trigger a redundant flush.
	//
	// Exception: a same-session teardown flush to a placeholder position
	// (e.g. TeardownStream()'s Flush(0, rate) ahead of an ordinary seek)
	// also lands in FLUSHED, but its position is NOT authoritative - the
	// real target position is only resolved once Configure()'s subsequent
	// first sample runs MaybeFlushForPendingPosition(), so that case must
	// still arm normally. Only skip when the Flush() that reached FLUSHED
	// was called with positionIsAuthoritative=true (e.g.
	// AampStreamSinkManager::SetActive() driving a single-pipeline ad
	// transition): that position IS authoritative, and playRequested may
	// still be false at that point, so re-arming here would leave Stream()
	// deferring play() forever waiting on a sample that can never be
	// injected while sources stay gated.
	const bool skipArm =
		m_lastFlushPositionAuthoritative.exchange(false, std::memory_order_relaxed) &&
		m_stateMachine.currentState() == PlayerStateId::FLUSHED;
	if (!skipArm)
	{
		ArmPositionPending("Configure");
		for (auto &source : m_sources)
		{
			if (source)
			{
				source->gateInjection(m_pipeline.get(), true,
					"Configure(position-pending)");
			}
		}
	}

	// Guard: skip teardown and recreation when the pipeline can be reused.
	// Rialto does not support dynamic source management, so any change to
	// the source set requires a full rebuild.  The exception is audio going
	// FORMAT_INVALID (trickplay entry): that is handled by signalling EOS on
	// the audio source so video continues without interruption.
	{
		const bool audioGoingInvalid =
			m_sources[eMEDIATYPE_AUDIO] != nullptr &&
			audioFormat == FORMAT_INVALID;

		if (!ShouldRecreatePipeline(videoFormat, audioFormat, subFormat,
		        bESChangeStatus, setReadyAfterPipelineCreation))
		{
			// Must precede the ResumeTrackDownloads() loop below.
			m_audioInVideoSlot.store(audioInVideoSlot, std::memory_order_relaxed);

			// Codec was unknown when the source was created (e.g. muxed
			// HLS-TS before PMT parsing) and has since been identified -
			// record it so later stream-caps computation (SendCopy's
			// muxed-TS path) uses the real codec instead of FORMAT_UNKNOWN.
			if (m_sources[eMEDIATYPE_VIDEO] &&
			    m_sources[eMEDIATYPE_VIDEO]->format() == FORMAT_UNKNOWN &&
			    videoFormat != FORMAT_UNKNOWN)
			{
				m_sources[eMEDIATYPE_VIDEO]->setFormat(videoFormat);
			}
			if (m_sources[eMEDIATYPE_AUDIO] &&
			    m_sources[eMEDIATYPE_AUDIO]->format() == FORMAT_UNKNOWN &&
			    audioFormat != FORMAT_UNKNOWN &&
			    audioFormat != FORMAT_INVALID)
			{
				m_sources[eMEDIATYPE_AUDIO]->setFormat(audioFormat);
			}

			if (audioGoingInvalid)
			{
				AAMPLOG_INFO("Audio going FORMAT_INVALID (trickplay) - "
					"signalling EOS on audio source, no pipeline recreation");
				EndOfStreamReached(eMEDIATYPE_AUDIO);
				EndOfStreamReached(eMEDIATYPE_SUBTITLE);
			}
			else if (m_sources[eMEDIATYPE_AUDIO] &&
			         audioFormat != FORMAT_INVALID)
			{
				// Trickplay exit: if audio was EOS'd (trickplay), clear it
				// so the injection path can resume.
				m_sources[eMEDIATYPE_AUDIO]->setEos(false,
					"Configure trickplay-exit");
			}

			// Resume downloads for all existing sources so AAMP's track
			// worker threads are unblocked even when the pipeline is reused.
			for (size_t i = 0; i < kMaxSourceTypes; ++i)
			{
				if (m_sources[i])
				{
					m_aamp->ResumeTrackDownloads(
						toAampTrack(static_cast<AampMediaType>(i)));
				}
			}

			AAMPLOG_INFO("EXIT - source set unchanged, skipping pipeline recreation");
			return;
		}
	}

	// Signal the state machine that Configure() is starting a new session
	// (re-tune or first tune).  This resets to IDLE from whatever previous
	// state the player was in.
	m_stateMachine.onReconfigure();

	// Reset first-frame flag so the new tune session forwards the initial
	// PLAYING notification correctly.
	m_firstFrameNotified.store(false, std::memory_order_relaxed);

	if (!m_client)
	{
		m_client = std::make_shared<AampRialtoMediaPipelineClient>();
	}

	// Reset per-source state for a fresh session.
	for (auto &source : m_sources)
	{
		if (source)
		{
			source->reset();
		}
	}

	// NOTE: m_videoProt / m_audioProt are intentionally NOT reset here.
	// QueueProtectionEvent() is called by AAMP before Configure() in the
	// normal playback flow; clearing the stored protection params here would
	// discard them before AttachVideoSource / AttachAudioSource can use them
	// to call createSession().  ClearProtectionEvent() handles teardown.
	// NOTE: m_pendingPositionNs is intentionally NOT reset here.
	// Flush() may be called before Configure() to pre-stage the seek position;
	// clearing it here would discard that staged value before sources attach.
	// NOTE: m_playRequested is intentionally NOT reset here.
	// Configure() may be called mid-session from the injection thread when a
	// TS demuxer identifies the actual codec (e.g. muxed HLS-TS).  In that
	// case Stream() has already set m_playRequested=true for this tune
	// session, and resetting it here would prevent CheckAllSourcesAttached()
	// from issuing play() after the new pipeline attaches its sources.
	// m_playRequested is reset by Stop(), which marks the end of a session.
	m_allSourcesAttachedFlag.store(false, std::memory_order_relaxed);
	m_seekDoneWithNoDataSince.store(false, std::memory_order_relaxed);
	for (auto &pa : m_pendingAttach)
	{
		pa.reset();
	}

	// Register Rialto -> AAMP log bridge once.
	if (!m_rialtoLogHandler)
	{
		m_rialtoLogHandler = std::make_shared<RialtoLogHandler>();
		auto logControlFactory =
			firebolt::rialto::IClientLogControlFactory::createFactory();
		if (logControlFactory)
		{
			logControlFactory->createClientLogControl()
				.registerLogHandler(m_rialtoLogHandler,
					/*ignoreLogLevels=*/true);
		}
		else
		{
			AAMPLOG_WARN("Failed to create IClientLogControlFactory - Rialto logs suppressed");
		}
	}

	// Registering with Rialto's IControl is deferred to the first Configure()
	// call (mirrors rialto-gstreamer's PullModePlaybackDelegate, which creates
	// its ControlBackend on the NULL->READY state change) rather than at
	// construction time, so a player instance that is created but never
	// tuned does not register a client with the Rialto server.
	if (!m_controlBackend)
	{
		m_controlBackend = std::make_unique<AampRialtoControlBackend>();
	}
	if (!m_pipelineFactory)
	{
		m_pipelineFactory = firebolt::rialto::IMediaPipelineFactory::createFactory();
	}
	if (!m_pipelineCapabilities)
	{
		auto capFactory =
			firebolt::rialto::IMediaPipelineCapabilitiesFactory::createFactory();
		if (capFactory)
		{
			m_pipelineCapabilities = capFactory->createMediaPipelineCapabilities();
		}
		else
		{
			AAMPLOG_WARN("Failed to create IMediaPipelineCapabilitiesFactory");
		}
	}
	auto &factory = m_pipelineFactory;
	if (!factory)
	{
		AAMPLOG_ERR("Failed to create IMediaPipelineFactory - is the Rialto server running?");
	}
	else
	{
		// Wait for the Rialto server to report ApplicationState::RUNNING before
		// creating the media pipeline - ensures the proxy ctor sees RUNNING from
		// its internal registerClient() call, preventing NeedMediaData events
		// from being silently dropped.
		if (m_controlBackend && !m_controlBackend->waitForRunning(kRialtoRunningTimeoutMs))
		{
			AAMPLOG_WARN(
				"Proceeding to createMediaPipeline despite Rialto state not RUNNING");
		}

		constexpr std::uint32_t kWidth{3840};
		constexpr std::uint32_t kHeight{2160};
		firebolt::rialto::VideoRequirements kRequirements{kWidth, kHeight};
		m_pipeline = factory->createMediaPipeline(
			std::weak_ptr<firebolt::rialto::IMediaPipelineClient>(m_client),
			kRequirements);
		if (!m_pipeline)
		{
			AAMPLOG_ERR("createMediaPipeline returned nullptr - check Rialto server logs (syslog) for details");
		}
		else
		{
			AAMPLOG_INFO("Created pipeline %p", m_pipeline.get());

			// TODO: How do we determine value for isLive
			std::string utf8url = "mse://1";
			if (!m_pipeline->load(
					firebolt::rialto::MediaType::MSE,
					"",
					/*url=*/utf8url,
					/*isLive*/false))
			{
				AAMPLOG_ERR("load() failed - Rialto will reject attachSource calls");
			}
			else
			{
				AAMPLOG_INFO("load() succeeded");

				m_client->SetNeedDataCallback(
					[this](int32_t sid, size_t fc, uint32_t rid) {
						OnNeedMediaData(sid, fc, rid);
					});
				m_client->SetCancelNeedDataCallback(
					[this](int32_t sid) {
						OnCancelNeedMediaData(sid);
					});
				m_client->SetPlaybackStateCallback(
					[this](firebolt::rialto::PlaybackState state) {
						OnPlaybackState(state);
					});
				m_client->SetPositionCallback(
					[this](int64_t posNs) {
						OnPosition(posNs);
					});
				m_client->SetDurationCallback(
					[this](int64_t durNs) {
						OnDuration(durNs);
					});
				m_client->SetBufferUnderflowCallback(
					[this](int32_t sid) {
						OnBufferUnderflow(sid);
					});
				m_client->SetPlaybackErrorCallback(
					[this](int32_t sid, firebolt::rialto::PlaybackError error) {
						OnPlaybackError(sid, error);
					});

				// Advance state machine: pipeline is now created and loaded.
				m_stateMachine.onPipelineLoaded();

				// Re-apply cached audio volume/mute - a freshly created
				// pipeline defaults to full volume, so any previously
				// requested value must be re-sent here.
				applyAudioVolume();

				// Create the AV health monitor when the feature is enabled.
				if (m_aamp->mConfig->IsConfigSet(eAAMPConfig_MonitorAV))
				{
					const double progressSec =
						m_aamp->mConfig->GetConfigValue(
							eAAMPConfig_ReportProgressInterval);
					AampRialtoMonitorAV::Config monCfg{};
					monCfg.sampleIntervalMs =
						static_cast<int>(progressSec * 1000.0);
					monCfg.reportIntervalMs =
						m_aamp->mConfig->GetConfigValue(
							eAAMPConfig_MonitorAVReportingInterval);
					monCfg.syncThresholdPositiveMs =
						m_aamp->mConfig->GetConfigValue(
							eAAMPConfig_MonitorAVSyncThresholdPositive);
					monCfg.syncThresholdNegativeMs =
						m_aamp->mConfig->GetConfigValue(
							eAAMPConfig_MonitorAVSyncThresholdNegative);
					monCfg.jumpThresholdMs =
						m_aamp->mConfig->GetConfigValue(
							eAAMPConfig_MonitorAVJumpThreshold);

					m_monitorAV = std::make_unique<AampRialtoMonitorAV>(
						m_pipeline,
						m_notifiable,
						[this]() -> int32_t
						{
							auto &src = m_sources[eMEDIATYPE_VIDEO];
							return src ? src->sourceId() : -1;
						},
						[this]() -> int { return m_rate.load(); },
						[this]() -> bool
						{
							return m_stateMachine.currentState()
								== PlayerStateId::PLAYING;
						},
						monCfg);

					AAMPLOG_MIL("AampRialtoMonitorAV created");
				}
			}
		}
	}

	if (!m_pipeline)
	{
		AAMPLOG_INFO("EXIT - no pipeline created");
		return;
	}

	// Must precede source creation: ResumeTrackDownloads() below maps slot to
	// track via toAampTrack().
	m_audioInVideoSlot.store(audioInVideoSlot, std::memory_order_relaxed);

	// Create per-source objects based on configured formats.
	// FORMAT_ISO_BMFF: AampRialtoPlayer demuxes via SendTransfer; the demuxer
	//                  is created lazily on the first SendTransfer call.
	// FORMAT_UNKNOWN:  streamabstraction demuxes externally (SetStreamCaps path).

	if (videoFormat != FORMAT_INVALID)
	{
		auto src = m_sourceCreator(eMEDIATYPE_VIDEO);
		if (src)
		{
			src->setFormat(videoFormat);
			// Resolve m_aamp when the callback fires: in single-pipeline mode
			// ChangeAamp() rebinds this sink to the active player, and the
			// player that configured it may since have been deleted.
			src->setSinkFullCallback([this]() {
				if (PrivateInstanceAAMP *aamp = m_aamp)
				{
					aamp->NotifySinkBufferFull(eMEDIATYPE_VIDEO);
				}
			});
			m_sources[eMEDIATYPE_VIDEO] = std::move(src);
			// Hold (rather than drop) genuinely-wanted data for this new
			// session until Stream()/CheckAllSourcesAttached() confirms
			// play() and clears the gate via UngateAllSources() — prevents
			// an early needData from slipping samples through before the
			// pipeline is genuinely ready (e.g. before a subsequent Flush()
			// in a multi-step trickplay sequence has staged the correct
			// position).  Must be set before AttachSource() is ever called
			// for this source.
			m_sources[eMEDIATYPE_VIDEO]->gateInjection(
				m_pipeline.get(), true, "Configure");
			m_aamp->ResumeTrackDownloads(eMEDIATYPE_VIDEO);
			AAMPLOG_INFO("Created video source (format=%d)", static_cast<int>(videoFormat));
		}
	}
	else
	{
		// A reused-pipeline check above only skips teardown/recreation when
		// the source set is unchanged; reaching here means at least one
		// track changed, so a stale video source from the previous pipeline
		// must not survive into this one - otherwise
		// CheckAllSourcesAttached() would wait forever on it.
		m_sources[eMEDIATYPE_VIDEO].reset();
	}
	if (audioFormat != FORMAT_INVALID)
	{
		auto src = m_sourceCreator(eMEDIATYPE_AUDIO);
		if (src)
		{
			src->setFormat(audioFormat);
			m_sources[eMEDIATYPE_AUDIO] = std::move(src);
			m_sources[eMEDIATYPE_AUDIO]->gateInjection(
				m_pipeline.get(), true, "Configure");
			m_aamp->ResumeTrackDownloads(toAampTrack(eMEDIATYPE_AUDIO));
			AAMPLOG_INFO("Created audio source (format=%d)", static_cast<int>(audioFormat));
		}
	}
	else
	{
		m_sources[eMEDIATYPE_AUDIO].reset();
	}
#if !defined(RIALTO_PLAYER_DISABLE_SUBTITLES)
	if (subFormat == FORMAT_SUBTITLE_TTML || subFormat == FORMAT_SUBTITLE_MP4 || subFormat == FORMAT_SUBTITLE_WEBVTT)
	{
		auto src = m_sourceCreator(eMEDIATYPE_SUBTITLE);
		if (src)
		{
			src->setFormat(subFormat);
			m_sources[eMEDIATYPE_SUBTITLE] = std::move(src);
			m_sources[eMEDIATYPE_SUBTITLE]->gateInjection(
				m_pipeline.get(), true, "Configure");
			m_aamp->ResumeTrackDownloads(eMEDIATYPE_SUBTITLE);
			AAMPLOG_INFO("Created subtitle source (format=%d)", static_cast<int>(subFormat));

			// For raw subtitle formats (TTML/WebVTT) there is no MP4 init
			// segment, so no AampMp4Demuxer is created and SetStreamCaps
			// is never called for subtitle.  Queue the source attachment
			// here so it fires once video attaches (same deferred path as
			// audio).  FORMAT_SUBTITLE_MP4 is also handled via the demuxer
			// updateCachedMetadata → SetStreamCaps path.
			MediaCodecInfo ci{};
			ci.mCodecFormat = (subFormat == FORMAT_SUBTITLE_WEBVTT)
						? GST_FORMAT_SUBTITLE_WEBVTT
						: GST_FORMAT_SUBTITLE_TTML;
			AAMPLOG_INFO("Queueing subtitle attachment for format=%d",
				static_cast<int>(subFormat));
			AttachSource(*m_sources[eMEDIATYPE_SUBTITLE], ci);
		}
	}
	else if (videoFormat != FORMAT_INVALID)
	{
		// No sidecar subtitle track — create an inband CC source that uses
		// the "application/x-subtitle-cc" MIME type so the Rialto pipeline
		// can deliver closed-caption data from the video stream.
		auto src = m_sourceCreator(eMEDIATYPE_SUBTITLE);
		if (src)
		{
			src->setFormat(FORMAT_INVALID);
			m_sources[eMEDIATYPE_SUBTITLE] = std::move(src);
			m_sources[eMEDIATYPE_SUBTITLE]->gateInjection(
				m_pipeline.get(), true, "Configure");
			MediaCodecInfo ci{};
			ci.mCodecFormat = GST_FORMAT_UNKNOWN;
			AttachSource(*m_sources[eMEDIATYPE_SUBTITLE], ci);
			AAMPLOG_INFO("Created inband CC subtitle source");
		}
	}
	else
	{
		// No video means no inband-CC subtitle either, and no sidecar
		// format was requested - drop any stale subtitle source left over
		// from the previous pipeline.
		m_sources[eMEDIATYPE_SUBTITLE].reset();
	}
#endif
	AAMPLOG_INFO("EXIT");
}

static GstStreamOutputFormat toGstStreamOutputFormat(StreamOutputFormat fmt)
{
	struct FormatMapEntry
	{
		StreamOutputFormat source;
		GstStreamOutputFormat target;
	};

	GstStreamOutputFormat gstFmt = GST_FORMAT_UNKNOWN;
	static const FormatMapEntry kFormatMap[] = {
		{ FORMAT_INVALID, GST_FORMAT_INVALID },
		{ FORMAT_MPEGTS, GST_FORMAT_MPEGTS },
		{ FORMAT_ISO_BMFF, GST_FORMAT_ISO_BMFF },
		{ FORMAT_AUDIO_ES_MP3, GST_FORMAT_AUDIO_ES_MP3 },
		{ FORMAT_AUDIO_ES_AAC, GST_FORMAT_AUDIO_ES_AAC },
		{ FORMAT_AUDIO_ES_AAC_RAW, GST_FORMAT_AUDIO_ES_AAC_RAW },
		{ FORMAT_AUDIO_ES_AC3, GST_FORMAT_AUDIO_ES_AC3 },
		{ FORMAT_AUDIO_ES_EC3, GST_FORMAT_AUDIO_ES_EC3 },
		{ FORMAT_AUDIO_ES_ATMOS, GST_FORMAT_AUDIO_ES_ATMOS },
		{ FORMAT_AUDIO_ES_AC4, GST_FORMAT_AUDIO_ES_AC4 },
		{ FORMAT_VIDEO_ES_H264, GST_FORMAT_VIDEO_ES_H264 },
		{ FORMAT_VIDEO_ES_HEVC, GST_FORMAT_VIDEO_ES_HEVC },
		{ FORMAT_VIDEO_ES_MPEG2, GST_FORMAT_VIDEO_ES_MPEG2 },
		{ FORMAT_SUBTITLE_WEBVTT, GST_FORMAT_SUBTITLE_WEBVTT },
		{ FORMAT_SUBTITLE_TTML, GST_FORMAT_SUBTITLE_TTML },
		{ FORMAT_SUBTITLE_MP4, GST_FORMAT_SUBTITLE_MP4 },
		{ FORMAT_UNKNOWN, GST_FORMAT_UNKNOWN }
	};

	for (size_t i = 0; i < (sizeof(kFormatMap) / sizeof(kFormatMap[0])); ++i)
	{
		if (kFormatMap[i].source == fmt)
		{
			gstFmt = kFormatMap[i].target;
			break;
		}
	}
	return gstFmt;
}

void AampRialtoPlayer::NotifyId3IfPresent(
	AampMediaType mediaType, const std::vector<uint8_t> &buffer,
	double fpts, double fdts, double fDuration)
{
	namespace aih = aamp::id3_metadata::helpers;
	if (m_ID3MetadataHandler && aih::IsValidMediaType(mediaType) &&
		aih::IsValidHeader(buffer.data(), buffer.size()))
	{
		m_ID3MetadataHandler(mediaType, buffer.data(), buffer.size(),
			SegmentInfo_t(fpts, fdts, fDuration), nullptr);
	}
}

void AampRialtoPlayer::AttachAllSourcesForEs()
{
	// For HLS-TS, the codec format is all that Rialto requires to set the stream caps.
	for (const auto& source: m_sources)
	{
		if (source && !source->isAttached())
		{
			AAMPLOG_INFO("Setting stream caps for mediaType=%d", static_cast<int>(source->mediaType()));
			MediaCodecInfo codecInfo{};
			codecInfo.mCodecFormat = toGstStreamOutputFormat(source->format());
			SetStreamCaps(source->mediaType(), std::move(codecInfo));
		}
	}
}

bool AampRialtoPlayer::SendCopy(
	AampMediaType mediaType,
	std::vector<uint8_t> &&buffer,
	double fpts,
	double fdts,
	double fDuration)
{
	AAMPLOG_INFO("ENTRY mediaType=%d bufferSize=%zu fpts=%f fdts=%f fDuration=%f", static_cast<int>(mediaType), buffer.size(), fpts, fdts, fDuration);
	bool success = false;

	NotifyId3IfPresent(mediaType, buffer, fpts, fdts, fDuration);
	auto *source = getSource(mediaType);
	if (!source)
	{
		// No source for this track (e.g. subtitle not yet supported).
		AAMPLOG_WARN("No source for mediaType=%d",
			static_cast<int>(mediaType));
	}
	else if (buffer.empty())
	{
		AAMPLOG_WARN("Buffer is empty for mediaType=%d",
			static_cast<int>(mediaType));
	}
	else if (!m_pipeline)
	{
		AAMPLOG_WARN("No pipeline - cannot process data fragment");
	}
	else if (!isInjectablePts(fpts))
	{
		AAMPLOG_WARN("dropping mediaType=%d fragment with out-of-range pts=%f",
			static_cast<int>(mediaType), fpts);
		success = true;
	}
	else
	{
		if (!source->isAttached())
		{
			AttachAllSourcesForEs();
		}

		auto sharedBuffer =
			std::make_shared<std::vector<uint8_t>>(std::move(buffer));
		MaybeFlushForPendingPosition(mediaType, fpts);
		if (!source->processDataFragment(
					*m_pipeline, std::move(sharedBuffer),
					fpts, fdts, fDuration, 0.0))
		{
			AAMPLOG_WARN("processDataFragment failed for mediaType=%d",
				static_cast<int>(mediaType));
		}
		else
		{
			success = true;
		}
	}

	AAMPLOG_INFO("EXIT, success=%d", success);
	return success;
}

bool AampRialtoPlayer::SendTransfer(
	AampMediaType mediaType,
	std::vector<uint8_t> &&buffer,
	double fpts,
	double fdts,
	double fDuration,
	double fragmentPTSoffset,
	bool initFragment,
	bool discontinuity)
{
	AAMPLOG_INFO("ENTRY mediaType=%d bufferSize=%zu fpts=%f fdts=%f fDuration=%f fragmentPTSoffset=%f initFragment=%d discontinuity=%d",
				static_cast<int>(mediaType), buffer.size(),
				fpts, fdts, fDuration, fragmentPTSoffset,
				initFragment, discontinuity);

	if (!initFragment)
	{
		NotifyId3IfPresent(mediaType, buffer, fpts, fdts, fDuration);
	}
	auto *source = getSource(mediaType);
	if (!source)
	{
		// No source for this track (e.g. subtitle not yet supported).
		AAMPLOG_INFO("No source for mediaType=%d - ignoring transfer",
			static_cast<int>(mediaType));
		AAMPLOG_INFO("EXIT");
		return true;
	}

	if (buffer.empty())
	{
		AAMPLOG_INFO("EXIT");
		return true;
	}

	auto sharedBuffer =
		std::make_shared<std::vector<uint8_t>>(std::move(buffer));
	bool result = true;

	if (initFragment)
	{
		auto codecInfo = source->processInitFragment(std::move(sharedBuffer));
		if (!codecInfo)
		{
			AAMPLOG_ERR("processInitFragment failed mediaType=%d",
				static_cast<int>(mediaType));
			result = false;
		}
		else
		{
			std::lock_guard<std::mutex> lock(m_attachMutex);
			if (m_pipeline)
			{
				AttachSource(*source, *codecInfo);
			}
			else
			{
				AAMPLOG_ERR("pipeline not created");
			}
		}
	}
	else if (m_pipeline)
	{
		if (!source->hasDemuxer() && !source->isAttached())
		{
			// Unwrapped HLS-TS elementary stream (e.g. audio-only .aac)
			// has no init fragment; attach from the codec format.
			AttachAllSourcesForEs();
		}
		MaybeFlushForPendingPosition(mediaType, fpts);
		if (!source->processDataFragment(
				*m_pipeline, std::move(sharedBuffer),
				fpts, fdts, fDuration, fragmentPTSoffset))
		{
			result = false;
		}
	}

	AAMPLOG_INFO("EXIT");
	return result;
}

// ---------------------------------------------------------------------------
// AttachSource - unified attach via polymorphic source
// ---------------------------------------------------------------------------

void AampRialtoPlayer::AttachSource(
	AampRialtoMediaSource &source, MediaCodecInfo &codecInfo)
{
	const auto type = source.mediaType();

	// THEORY (unproven - revert this block if disproved):
	// In the failing first-tune log, audio attached first (id=1) and video
	// second (id=2); the Rialto server then reported:
	//   "audsrc: not-linked (-1)"
	// and transitioned SOURCES_ATTACHED -> ERROR.  In the passing second-tune
	// log, video happened to attach first and no error occurred.  The
	// hypothesis is that the Rialto server's internal pipeline construction
	// requires the video source to be attached before the audio source in
	// order to correctly link the audio sink pad.  This has NOT been
	// confirmed via Rialto documentation or a controlled experiment (e.g.
	// forcing audio-first on the second tune to reproduce the failure).
	// Alternative explanations: cold-start pipeline state, different DRM
	// latency (mksId=0 vs mksId=1), or a first-pipeline-after-boot race.
	if (type != eMEDIATYPE_VIDEO &&
	    m_sources[eMEDIATYPE_VIDEO] &&
	    !m_sources[eMEDIATYPE_VIDEO]->isAttached())
	{
		AAMPLOG_INFO("Deferring attachment of mediaType=%d until video is attached",
			static_cast<int>(type));
		// Signal inject threads to block rather than discard frames.
		// Without this, media fragments are silently dropped while the
		// source is unattached, leaving an audio gap that causes
		// GStreamer's A/V sync to skip video forward at startup.
		{
			auto &st = source.state();
			std::lock_guard<std::mutex> lock(st.mu);
			st.attachPending = true;
		}
		m_pendingAttach[type] = std::move(codecInfo);
		return;
	}

	if (!source.isAttached())
	{
		m_stateMachine.onSourceAttaching();
	}

	// Ensure m_drmBridge is initialized before attaching source.
	// Lazy initialization supports pre-roll ads: if SetEncryptedAamp was
	// called, use that player's DRM session manager; otherwise, use m_aamp.
	if (!m_drmBridge)
	{
		m_drmBridge = std::make_shared<AampDrmBridge>(m_aamp);
		AAMPLOG_INFO("Creating m_drmBridge with m_aamp=%p", m_aamp);
	}

	// HLS always queues content protection under eMEDIATYPE_VIDEO (see
	// StreamAbstractionAAMP_HLS::InitiateDrmProcess), even when the
	// EXT-X-KEY/EXT-X-SESSION-KEY applies to an audio-only track. Fall back
	// to the video slot so encrypted non-video sources still get a DRM
	// session in that case.
	// Take a value copy under lock so attachOrUpdate() (which may block on
	// DRM session creation) never runs concurrently with a QueueProtectionEvent
	// write to the same slot.
	std::optional<AampRialtoMediaSource::ProtectionParams> protectionCopy;
	{
		std::lock_guard<std::mutex> lock(m_pendingProtectionMutex);
		// AAMP queues protection under its own track type, which differs from
		// this source's slot when audio is carried in the video slot.  Prefer
		// the AAMP track's entry (kept current by the demuxer), then the
		// entry queued under this source's own slot (e.g. by manifest
		// stream selection).
		protectionCopy = m_pendingProtection[static_cast<size_t>(toAampTrack(type))];
		if (!protectionCopy.has_value())
		{
			protectionCopy = m_pendingProtection[static_cast<size_t>(type)];
		}
		if (codecInfo.mIsEncrypted && !protectionCopy.has_value() &&
		    type != eMEDIATYPE_VIDEO && m_pendingProtection[eMEDIATYPE_VIDEO].has_value())
		{
			AAMPLOG_WARN("mediaType=%d is encrypted but has no queued protection - "
				"falling back to eMEDIATYPE_VIDEO protection params (HLS convention)",
				static_cast<int>(type));
			protectionCopy = m_pendingProtection[eMEDIATYPE_VIDEO];
		}
	}

	const double appliedRate = computeAppliedRate(
		m_pendingFlushRate.load(std::memory_order_relaxed), type);

	const int64_t attachPositionNs =
		m_pendingPositionNs.load(std::memory_order_relaxed);

	const bool anchorVideoAtFirstSample =
		type == eMEDIATYPE_VIDEO && !source.isAttached() && attachPositionNs < 0;
	if (anchorVideoAtFirstSample)
	{
		m_anchorAtFirstSample.store(true, std::memory_order_release);
	}

	auto result = source.attachOrUpdate(
		*m_pipeline, codecInfo, m_drmBridge.get(),
		attachPositionNs,
		protectionCopy,
		appliedRate);

	if (anchorVideoAtFirstSample &&
	    result != AampRialtoMediaSource::AttachResult::NEWLY_ATTACHED)
	{
		m_anchorAtFirstSample.store(false, std::memory_order_relaxed);
	}

	if (result == AampRialtoMediaSource::AttachResult::NEWLY_ATTACHED ||
	    result == AampRialtoMediaSource::AttachResult::UPDATED)
	{
		// Clear attachPending and wake any inject thread that was blocking
		// because the source's attachment was deferred.
		//
		// gateMode is deliberately NOT cleared here.  AttachSource()
		// can run mid-Configure(), before a subsequent Flush() completes a
		// multi-step trickplay sequence (Flush(pos=0) -> Configure() ->
		// Flush(correctPos) -> Stream()); clearing the gate here would let
		// an early needData slip through with stale-position data. The gate
		// is cleared only via UngateAllSources(), called at the points that
		// actually issue play().
		{
			auto &st = source.state();
			std::lock_guard<std::mutex> lock(st.mu);
			st.attachPending = false;
			st.cv.notify_all();
		}
	}

	if (result == AampRialtoMediaSource::AttachResult::NEWLY_ATTACHED)
	{
		// This attach establishes the segment's actual start position -
		// -1 (no Flush() ever staged one) means the segment starts at 0.
		if (type == eMEDIATYPE_VIDEO)
		{
			m_segmentStartPositionNs.store(
				std::max<int64_t>(0, attachPositionNs),
				std::memory_order_relaxed);

			// A definitive baseline has just been established - clear the
			// gate Configure() armed unconditionally so an ordinary tune's
			// first sample does not trigger a redundant deferred flush.
			m_positionPending.store(false, std::memory_order_relaxed);
		}

		// After video attaches, drain any non-video sources that were deferred
		// by the video-before-audio ordering theory above.
		if (type == eMEDIATYPE_VIDEO)
		{
			for (size_t i = 0; i < kMaxSourceTypes; ++i)
			{
				if (i != eMEDIATYPE_VIDEO &&
				    m_pendingAttach[i].has_value() &&
				    m_sources[i])
				{
					AAMPLOG_INFO("Processing deferred attachment for mediaType=%zu", i);
					AttachSource(*m_sources[i], *m_pendingAttach[i]);
					m_pendingAttach[i].reset();
				}
			}
		}

		// Re-apply cached subtitle mute state when the subtitle source first
		// attaches.  SetSubtitleMute() may have been called before the source
		// was ready (e.g. user muted before playback started, or between period
		// transitions when the source is detached and re-attached).
		if (type == eMEDIATYPE_SUBTITLE && m_subtitleMuted)
		{
			AAMPLOG_INFO("Applying cached subtitle mute on attach sourceId=%d",
				source.sourceId());
			m_pipeline->setMute(source.sourceId(), true);
		}

		// Re-apply cached video mute state when the video source first attaches -
		// mirrors the subtitle mute re-apply above (SetVideoMute() may have been
		// called before the video source was ready).
		if (type == eMEDIATYPE_VIDEO && m_videoMuted)
		{
			AAMPLOG_INFO("Applying cached video mute on attach sourceId=%d",
				source.sourceId());
			m_pipeline->setMute(source.sourceId(), true);
		}

		// Re-apply cached audio volume/mute now that the audio source has
		// a valid Rialto sourceId - SetAudioVolume() may have been called
		// (e.g. muting to 0) before this source was attached.
		if (type == eMEDIATYPE_AUDIO)
		{
			applyAudioVolume();
		}

		CheckAllSourcesAttached();
	}
}

void AampRialtoPlayer::UngateAllSources(const char *reason)
{
	for (auto &source : m_sources)
	{
		if (source)
		{
			source->gateInjection(m_pipeline.get(), false, reason);
		}
	}
}

void AampRialtoPlayer::CheckAllSourcesAttached()
{
	if (!m_pipeline)
	{
		return;
	}

	// Guard: allSourcesAttached() must be called exactly once per pipeline
	// session.  The machine is in SOURCES_ATTACHING only while waiting for
	// all sources to register; once it advances past that state the call
	// has already been issued.
	if (m_stateMachine.currentState() != PlayerStateId::SOURCES_ATTACHING)
	{
		return;
	}

	for (auto &source : m_sources)
	{
		if (source && !source->isAttached())
		{
			return;
		}
	}

	AAMPLOG_INFO("All sources attached - calling allSourcesAttached()");

	if (!m_pipeline->allSourcesAttached())
	{
		AAMPLOG_ERR("allSourcesAttached() failed");
	}
	else
	{
		m_stateMachine.onAllSourcesAttached();
		// seq_cst store: pairs with the seq_cst load in Stream() so that
		// either Stream() sees the flag and calls play() itself, or this
		// function sees m_playRequested=true and calls it here.  The state
		// machine transition above uses a mutex (not seq_cst) so it cannot
		// substitute for this atomic rendezvous.
		m_allSourcesAttachedFlag.store(true, std::memory_order_seq_cst);

		if (m_playRequested.load(std::memory_order_seq_cst))
		{
			AAMPLOG_INFO("play() deferred by Stream() - issuing now");
			m_playRequested.store(false, std::memory_order_relaxed);
			UngateAllSources("CheckAllSourcesAttached");
			bool async = false;
			if (!m_pipeline->play(async))
			{
				AAMPLOG_ERR("play() failed");
			}
		}
	}
}

bool AampRialtoPlayer::SendSample(AampMediaType mediaType, AampMediaSample &&sample, bool morePending)
{
	AAMPLOG_TRACE("ENTRY mediaType=%d pts=%f dur=%f morePending=%d",
		static_cast<int>(mediaType), sample.mPts, sample.mDuration, morePending);

	bool result = false;

	auto *source = getSource(mediaType);
	if (!source)
	{
		AAMPLOG_WARN("unsupported mediaType=%d", static_cast<int>(mediaType));
		AAMPLOG_INFO("EXIT result=%d", result);
		return result;
	}

	if (m_pipeline)
	{
		if (!isInjectablePts(sample.mPts))
		{
			AAMPLOG_WARN("dropping mediaType=%d sample with out-of-range pts=%f",
				static_cast<int>(mediaType), sample.mPts);
			return true;
		}
		MaybeFlushForPendingPosition(mediaType, sample.mPts);
		result = source->injectSingleSample(*m_pipeline, std::move(sample), morePending);
	}

	AAMPLOG_TRACE("EXIT result=%d", result);
	return result;
}

void AampRialtoPlayer::ArmPositionPending(const char *reason)
{
	m_anchorAtFirstSample.store(false, std::memory_order_relaxed);
	m_pendingPositionFlushClaimed.store(false, std::memory_order_relaxed);
	m_positionPending.store(true, std::memory_order_relaxed);
	AAMPLOG_INFO("armed position-pending: %s", reason);
}

void AampRialtoPlayer::MaybeFlushForPendingPosition(
	AampMediaType mediaType, double position)
{
	const AampMediaType slot = toSourceSlot(mediaType);
	if (m_anchorAtFirstSample.load(std::memory_order_acquire) &&
	    (slot == eMEDIATYPE_VIDEO || slot == eMEDIATYPE_AUDIO))
	{
		AnchorSourcesAtFirstSample(position);
		return;
	}

	if (!m_positionPending.load(std::memory_order_relaxed))
	{
		return;
	}

	// Flush() clears m_positionPending as soon as it commits to a position,
	// so reaching here with it still true while FLUSHING means a concurrent
	// Discontinuity() re-armed it for a new period after that flush was
	// already claimed - its SEEK_DONE is for the earlier position, so avoid
	// issuing a second, overlapping Flush() for this one until it clears.
	if (m_stateMachine.currentState() == PlayerStateId::FLUSHING)
	{
		return;
	}

	// Video carries the reference timeline; fall back to audio only when there
	// is no attached video source to supply a PTS.
	const auto *videoSource = m_sources[eMEDIATYPE_VIDEO].get();
	const AampMediaType electedType =
		(videoSource && videoSource->isAttached()) ? eMEDIATYPE_VIDEO
		                                           : eMEDIATYPE_AUDIO;
	if (slot != electedType)
	{
		return;
	}

	// Video and audio inject on separate threads; only one may drive the flush.
	if (m_pendingPositionFlushClaimed.exchange(true, std::memory_order_acq_rel))
	{
		return;
	}

	const int rate = m_rate.load(std::memory_order_relaxed);
	AAMPLOG_MIL("pending position resolved by mediaType=%d first sample - "
		"flushing to position=%f rate=%d",
		static_cast<int>(electedType), position, rate);

	Flush(position, rate, false);

	// Flush() has just entered FLUSHING, so this only records intent; the
	// SEEK_DONE handler ungates every source and issues play().  Without it
	// the sources gated by Configure()/Flush() would never be released.
	Stream();
}

void AampRialtoPlayer::AnchorSourcesAtFirstSample(double position)
{
	std::lock_guard<std::mutex> lock(m_attachMutex);
	if (!m_anchorAtFirstSample.load(std::memory_order_relaxed) || !m_pipeline)
	{
		return;
	}

	const int64_t posNs = static_cast<int64_t>(position * kNsPerSecond);
	const int rate = m_pendingFlushRate.load(std::memory_order_relaxed);
	AAMPLOG_MIL("no position staged before first sample - anchoring sources "
		"at first PTS position=%f", position);
	m_pendingPositionNs.store(posNs, std::memory_order_relaxed);
	// The anchor only avoids a first-PTS startup delay; position stays on the
	// PTS timeline (seek_pos + PTS), as the GStreamer path reports it with a
	// segment start of 0.
	m_segmentStartPositionNs.store(0, std::memory_order_relaxed);
	for (auto &source : m_sources)
	{
		if (source && source->isAttached() &&
		    !m_pipeline->setSourcePosition(source->sourceId(), posNs,
		        /*resetTime=*/true,
		        computeAppliedRate(rate, source->mediaType())))
		{
			AAMPLOG_WARN("setSourcePosition(%" PRId64 ") failed for "
				"sourceId=%d", posNs, source->sourceId());
		}
	}
	m_anchorAtFirstSample.store(false, std::memory_order_release);
}

bool AampRialtoPlayer::PipelineConfiguredForMedia(AampMediaType type)
{
	AAMPLOG_INFO("ENTRY type=%d", static_cast<int>(type));
	auto *source = getSource(type);
	bool result = source && source->isAttached();
	AAMPLOG_INFO("EXIT result=%d", result);
	return result;
}

void AampRialtoPlayer::EndOfStreamReached(AampMediaType type)
{
	AAMPLOG_INFO("ENTRY type=%d", static_cast<int>(type));
	auto *source = getSource(type);
	if (source)
	{
		source->signalEos(m_pipeline.get());
	}

	// In direct-Rialto mode every attached source must receive haveData(EOS)
	// before the server emits END_OF_STREAM. Here we compensate in two scenarios:
	//
	// Audio EOS triggers subtitle EOS.  Covers:
	//    a. Content with no subtitle tracks (e.g. an ad): subtitle source was
	//       created from a saved header but will receive no data.

	if (type == eMEDIATYPE_VIDEO)
	{
		auto *subtitleSrc = m_sources[eMEDIATYPE_SUBTITLE].get();

		if (subtitleSrc
		    && subtitleSrc->isAttached()
		    && !subtitleSrc->state().eos)
		{
			AAMPLOG_INFO("auto-signaling subtitle EOS: video at EOS");
			subtitleSrc->signalEos(m_pipeline.get());
		}
	}

	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::Stream()
{
	AAMPLOG_INFO("ENTRY");
	if (m_pipeline)
	{
		// Signal that play() should be issued.  We use seq_cst ordering so
		// that CheckAllSourcesAttached() on the injection thread sees this
		// store before it reads m_playRequested (and vice-versa).
		m_playRequested.store(true, std::memory_order_seq_cst);

		// If a flush is in progress, play() will be issued by the SEEK_DONE
		// handler in OnPlaybackState() once onFlushComplete() restores state.
		// FLUSHING is set inside m_flushMutex in Flush() and cleared by
		// onFlushComplete() (both protected by the state machine mutex).
		// m_positionPending defers for the same reason: a position is still
		// owed (explicit Flush() not yet issued, or awaiting the implicit
		// one from MaybeFlushForPendingPosition()), so playing now would run
		// past the pending position at the old one.
		const PlayerStateId state = m_stateMachine.currentState();
		if (state == PlayerStateId::FLUSHING ||
		    m_positionPending.load(std::memory_order_relaxed))
		{
			AAMPLOG_INFO("deferring play() - state=%s positionPending=%d",
				m_stateMachine.currentStateName(),
				m_positionPending.load(std::memory_order_relaxed));
		}
		// seq_cst load: pairs with the seq_cst store in CheckAllSourcesAttached()
		// to guarantee one side always calls play().
		else if (m_allSourcesAttachedFlag.load(std::memory_order_seq_cst))
		{
			m_playRequested.store(false, std::memory_order_relaxed);
			// Ungate unconditionally - Stream() is the point at which
			// playback is genuinely about to (re)start, regardless of
			// whether the state machine already happens to report
			// PLAYING.  play() itself is also issued unconditionally
			// below, rather than relying on the state machine's view of
			// Rialto's state to decide whether a call is "redundant".
			UngateAllSources("Stream");

			// allSourcesAttached() already completed before this call -
			// promote to PLAYING immediately.
			bool async = false;
			if (!m_pipeline->play(async))
			{
				AAMPLOG_ERR("play() failed");
			}
		}
		else
		{
			// Sources are not yet attached; play() will be issued by
			// CheckAllSourcesAttached() once all sources are registered.
			AAMPLOG_INFO("deferring play() until allSourcesAttached()");
		}
	}
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::Stop(bool keepLastFrame)
{
	StopInternal(keepLastFrame, /*preservePendingPosition=*/false);
}

void AampRialtoPlayer::StopInternal(bool keepLastFrame, bool preservePendingPosition)
{
	AAMPLOG_INFO("ENTRY keepLastFrame=%d preservePendingPosition=%d",
		keepLastFrame, preservePendingPosition);

	// Wait for any in-progress flush cycle to complete before stopping.
	// This ensures the state machine has already exited FLUSHING so that
	// onStop() transitions from a well-defined state (PLAYING, PAUSED,
	// SOURCES_ATTACHED, etc.) and the FLUSHING → STOPPED arc is never
	// reached.
	WaitForFlushToComplete();

	StopProgressTimer();
	if (m_monitorAV)
	{
		m_monitorAV->stop();
		m_monitorAV.reset();
	}

	// Wake any in-flight data so it abandons the current batch.  No
	// follow-up gateInjection(true) here — Stop() ends the session, so
	// sources remain DROPPED (never blocking a caller thread) until the
	// next Configure()/Flush() explicitly re-gates them.
	for (auto &source : m_sources)
	{
		if (source)
		{
			source->unblockInjection(m_pipeline.get(), "Stop",
				/*newEosState=*/false);
		}
	}

	if (m_pipeline)
	{
		if (!m_pipeline->stop())
		{
			AAMPLOG_ERR("pipeline stop() failed");
		}
		// Release the pipeline now rather than waiting for the next
		// Configure() to overwrite it - all other call sites already
		// null-check m_pipeline before use.
		m_pipeline.reset();
	}
	// Deregister from Rialto's IControl now that the session has ended,
	// mirroring rialto-gstreamer's removeControlBackend() on READY->NULL.
	// Configure() lazily recreates it on the next tune.
	m_controlBackend.reset();
	// Reset play intent so a new tune's Configure() starts clean.
	// This is the canonical place to reset m_playRequested: Stop() ends the
	// current session, whereas Configure() may be called mid-session for a
	// codec change and must not discard a pending Stream() request.
	m_playRequested.store(false, std::memory_order_relaxed);
	if (!preservePendingPosition)
	{
		// A normal Stop() ends the session outright, so any staged seek
		// position/baseline from this session must not leak into the next
		// tune's AttachSource(). Flush()'s internal teardown-recovery call
		// (preservePendingPosition=true) is the one exception: it has just
		// staged m_pendingPositionNs for the caller's benefit and Stop()
		// here is only being used to recover from a non-flushable state,
		// not to end a session on the caller's behalf.
		m_pendingPositionNs.store(-1, std::memory_order_relaxed);
		m_segmentStartPositionNs.store(0, std::memory_order_relaxed);
		m_awaitingPostSeekPosition.store(false, std::memory_order_relaxed);
	}
	m_anchorAtFirstSample.store(false, std::memory_order_relaxed);
	{
		std::lock_guard<std::mutex> lock(m_ptsCheckMutex);
		m_lastKnownPts = 0;
		m_ptsUpdatedTimeMs = 0;
	}
	m_seekDoneWithNoDataSince.store(false, std::memory_order_relaxed);
	m_stateMachine.onStop();
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::Flush(double position, int rate, bool shouldTearDown, bool positionIsAuthoritative)
{
	AAMPLOG_INFO("ENTRY position=%f rate=%d shouldTearDown=%d positionIsAuthoritative=%d",
		position, rate, shouldTearDown, positionIsAuthoritative);

	// Step 1: Wait for any previous flush cycle to complete (no claim yet).
	// The teardown check below reads the current state AFTER any in-flight
	// flush has restored it (e.g. a seek from PLAYING restores to PLAYING).
	WaitForFlushToComplete();

	// Stage the requested position/rate unconditionally, before the
	// teardown/flushable branching below, so every exit path (including
	// the Stop(true) teardown path) records the caller's intent.
	int64_t posNs = static_cast<int64_t>(position * kNsPerSecond);
	m_pendingPositionNs.store(posNs, std::memory_order_relaxed);
	m_pendingFlushRate.store(rate, std::memory_order_relaxed);

	// The position this call was armed to resolve is now known (staged
	// above), regardless of which branch below is taken - clear it here,
	// synchronously, rather than waiting on an async SEEK_DONE that may not
	// even happen (teardown / non-flushable paths), so a sample injected
	// concurrently does not try to resolve an already-resolved position.
	m_positionPending.store(false, std::memory_order_relaxed);
	m_anchorAtFirstSample.store(false, std::memory_order_relaxed);

	// Caller-supplied signal for Configure() below, unconditionally mirrored
	// (not just set-if-true) so a later non-authoritative Flush() cannot
	// leave a stale true from an earlier authoritative one still pending.
	m_lastFlushPositionAuthoritative.store(positionIsAuthoritative, std::memory_order_relaxed);

	// Step 2: Decide whether to tear down or flush based on current state.
	// This check happens BEFORE claiming FLUSHING so that Stop() — which
	// also calls WaitForFlushToComplete() at its start — does not deadlock
	// on a FLUSHING state we have already claimed.
	//
	// FLUSHED is included as a flushable pre-state: it is reached when a
	// prior flush cycle's SEEK_DONE has arrived but Rialto's subsequent
	// PLAYING/PAUSED notification has not yet been delivered. A second
	// Flush() call (e.g. rapid trickplay seeks) must still be able to
	// re-enter FLUSHING from FLUSHED rather than falling through to the
	// non-flushable path below.
	const PlayerStateId preFlushState = m_stateMachine.currentState();
	const bool isFlushableState =
		(preFlushState == PlayerStateId::PLAYING ||
		 preFlushState == PlayerStateId::SOURCES_ATTACHED ||
		 preFlushState == PlayerStateId::PAUSED ||
		 preFlushState == PlayerStateId::FLUSHED);

	if (!isFlushableState && shouldTearDown)
	{
		// Player is not in a flushable state; recover by stopping.
		// Stop() will call WaitForFlushToComplete() which returns immediately
		// since we have not claimed FLUSHING.
		// preservePendingPosition=true: the position/rate staged above are
		// for the caller's benefit (typically a pre-Configure() seek
		// pre-stage) and must survive this recovery Stop(), unlike a normal
		// caller-initiated Stop() which ends the session outright.
		AAMPLOG_WARN("Player was not in PLAYING/PAUSED/SOURCES_ATTACHED/FLUSHED "
			"(pre-flush state=%d) and shouldTearDown=true - calling Stop(true)",
			static_cast<int>(preFlushState));
		StopInternal(true, /*preservePendingPosition=*/true);
		AAMPLOG_INFO("EXIT - teardown requested");
		return;
	}

	if (!isFlushableState)
	{
		// Not in a flushable state and no teardown requested.
		// Stage the parameters (covers the pre-Configure() seek-position
		// pre-staging path) and commit the rate, but do not attempt a full
		// flush cycle — onFlush() would be a no-op on the state machine.
		//
		// Still wake any blocked inject threads (sources may exist but not
		// yet be Rialto-attached in the deferred-attachment path) and, on
		// trickplay exit (rate == 1), clear any audio EOS set during trickplay
		// entry so injection can resume once the pipeline is ready.
		m_rate.store(rate, std::memory_order_relaxed);

		for (auto &source : m_sources)
		{
			if (source)
			{
				// Mirror the flushable-path semantics below: video/subtitle
				// are always cleared, audio keeps EOS during trickplay so
				// the pipeline clock is not stalled waiting for audio data
				// that will never arrive.
				const bool newEos = rate != AAMP_NORMAL_PLAY_RATE &&
				          isEosDuringTrickplay(source.get());
				source->unblockInjection(m_pipeline.get(),
					"Flush(non-flushable)", newEos);
				// Unlike the flushable path below, no Stream() will follow
				// to ungate — clear the gate immediately so any genuinely
				// new data is not held indefinitely.
				source->gateInjection(m_pipeline.get(), false,
					"Flush(non-flushable)");
			}
		}

		AAMPLOG_INFO("Flush() in non-flushable state %d (shouldTearDown=false): "
			"parameters staged, rate=%d committed, no flush cycle started",
			static_cast<int>(preFlushState), rate);
		AAMPLOG_INFO("EXIT");
		return;
	}

	if (CanRepositionWithoutSeek(rate))
	{
		RepositionSegmentWithoutSeek(posNs, rate);
		AAMPLOG_INFO("EXIT - segment repositioned without a seek");
		return;
	}
	m_seekDoneWithNoDataSince.store(false, std::memory_order_relaxed);

	// Step 3: Claim FLUSHING atomically while holding m_flushMutex so that
	// any concurrent WaitForFlushToComplete() caller (e.g. Configure()) sees
	// FLUSHING and blocks until onFlushComplete() signals completion.
	// Flush() and Stop()/Configure() are always on the AAMP control thread,
	// so no TOCTOU risk exists between step 2 and step 3.
	{
		std::lock_guard<std::mutex> lock(m_flushMutex);
		m_stateMachine.onFlush();
	}

	// Wake any in-flight data so it abandons the current batch.
	for (auto &source : m_sources)
	{
		if (source)
		{
			// During trickplay (rate != 1), keep audio EOS'd so the
			// Rialto/GStreamer pipeline clock is not stalled waiting
			// for audio data that will never arrive.
			const bool newEos = rate != AAMP_NORMAL_PLAY_RATE &&
					          isEosDuringTrickplay(source.get());
			source->unblockInjection(m_pipeline.get(), "Flush", newEos);
			// Post-seek data is genuinely wanted once it arrives — hold it
			// (rather than drop it) until Stream() ungates via
			// UngateAllSources().
			source->gateInjection(m_pipeline.get(), true, "Flush");
		}
	}

	if (m_pipeline)
	{
		// Perform a pipeline-level flushing seek.  Rialto will emit
		// PlaybackState::SEEK_DONE when the seek completes; OnPlaybackState()
		// handles rate commit, per-source segment position (for trickplay
		// applied_rate), state machine restoration, and flush-CV signalling.
		AAMPLOG_INFO("Issuing pipeline setPosition posNs=%" PRId64, posNs);
		if (!m_pipeline->setPosition(posNs))
		{
			AAMPLOG_WARN("setPosition failed for posNs=%" PRId64
				" - committing rate immediately and exiting FLUSHING", posNs);
			m_rate.store(
				m_pendingFlushRate.load(std::memory_order_relaxed),
				std::memory_order_relaxed);
			{
				std::lock_guard<std::mutex> lock(m_flushMutex);
				m_stateMachine.onFlushComplete();
			}
			m_flushCv.notify_all();
		}
	}
	else
	{
		// With no pipeline there can be no SEEK_DONE callback, so commit
		// the pending rate immediately and exit FLUSHING.
		m_rate.store(
			m_pendingFlushRate.load(std::memory_order_relaxed),
			std::memory_order_relaxed);
		AAMPLOG_INFO("No pipeline during flush - committed playback rate=%d",
			m_rate.load(std::memory_order_relaxed));
		{
			std::lock_guard<std::mutex> lock(m_flushMutex);
			m_stateMachine.onFlushComplete();
		}
		m_flushCv.notify_all();
	}

	AAMPLOG_INFO("EXIT");
}

bool AampRialtoPlayer::CanRepositionWithoutSeek(int rate) const
{
	if (!m_pipeline ||
	    !m_seekDoneWithNoDataSince.load(std::memory_order_relaxed) ||
	    rate != m_rate.load(std::memory_order_relaxed))
	{
		return false;
	}
	for (const auto &source : m_sources)
	{
		if (source && source->hasAddedSinceSeekDone())
		{
			return false;
		}
	}
	return true;
}

void AampRialtoPlayer::RepositionSegmentWithoutSeek(int64_t posNs, int rate)
{
	AAMPLOG_MIL("no data injected since the last SEEK_DONE - repositioning "
		"segment to posNs=%" PRId64 " rate=%d without a seek", posNs, rate);

	for (auto &source : m_sources)
	{
		if (source)
		{
			const bool newEos = rate != AAMP_NORMAL_PLAY_RATE &&
			          isEosDuringTrickplay(source.get());
			source->unblockInjection(m_pipeline.get(), "Flush(reposition)", newEos);
			source->gateInjection(m_pipeline.get(), true, "Flush(reposition)");
		}
	}

	{
		std::lock_guard<std::mutex> lock(m_attachMutex);
		for (const auto &source : m_sources)
		{
			if (source && source->isAttached() &&
			    !m_pipeline->setSourcePosition(source->sourceId(), posNs,
			        /*resetTime=*/true,
			        computeAppliedRate(rate, source->mediaType())))
			{
				AAMPLOG_WARN("setSourcePosition(%" PRId64 ") failed for "
					"sourceId=%d", posNs, source->sourceId());
			}
		}
	}
	m_segmentStartPositionNs.store(posNs, std::memory_order_relaxed);

	if (m_playRequested.load(std::memory_order_seq_cst) &&
	    !m_positionPending.load(std::memory_order_relaxed))
	{
		m_playRequested.store(false, std::memory_order_relaxed);
		UngateAllSources("Flush(reposition)");
		bool async = false;
		if (!m_pipeline->play(async))
		{
			AAMPLOG_ERR("play() failed after reposition");
		}
	}
}

void AampRialtoPlayer::FlushTrack(AampMediaType mediaType, double position)
{
	AAMPLOG_INFO("ENTRY mediaType=%d position=%f", static_cast<int>(mediaType), position);
	AAMPLOG_INFO("EXIT");
}

bool AampRialtoPlayer::SetPlayBackRate(double rate)
{
	AAMPLOG_INFO("ENTRY rate=%f", rate);
	bool result = false;
	if (!m_pipeline)
	{
		AAMPLOG_WARN("pipeline is null");
	}
	else
	{
		result = m_pipeline->setPlaybackRate(rate);
	}
	AAMPLOG_INFO("EXIT result=%d", result);
	return result;
}

bool AampRialtoPlayer::Pause(bool pause, bool forceStopGstreamerPreBuffering)
{
	AAMPLOG_INFO("ENTRY pause=%d forceStopGstreamerPreBuffering=%d", pause, forceStopGstreamerPreBuffering);
	bool result = false;
	if (!m_pipeline)
	{
		AAMPLOG_WARN("pipeline is null");
	}
	else
	{
		if (pause)
		{
			// Cancel any pending play-after-caching: an explicit pause takes precedence.
			m_pendingPlayOnFragCaching = false;
			result = m_pipeline->pause();
		}
		else
		{
			// Same rendezvous as Stream(): while the pipeline is being
			// (re)built - e.g. an elementary-stream change reconfigure, or
			// a retune - Rialto has no loaded player to play() yet. Record
			// the resume and let CheckAllSourcesAttached() issue play(), so
			// the caller (PausePipeline(false)) does not see a failure and
			// leave mSinkPaused set for a pipeline that does resume.
			m_playRequested.store(true, std::memory_order_seq_cst);
			if (!m_allSourcesAttachedFlag.load(std::memory_order_seq_cst))
			{
				AAMPLOG_INFO("sources not all attached - resume deferred to allSourcesAttached()");
				result = true;
			}
			else
			{
				m_playRequested.store(false, std::memory_order_relaxed);
				UngateAllSources("Pause(false)");
				bool async = false;
				result = m_pipeline->play(async);
			}
		}
	}
	AAMPLOG_INFO("EXIT result=%d", result);
	return result;
}

long AampRialtoPlayer::GetDurationMilliseconds()
{
	AAMPLOG_INFO("ENTRY");
	long result = static_cast<long>(m_durationMs.load(std::memory_order_relaxed));
	AAMPLOG_INFO("EXIT result=%ld", result);
	return result;
}

long long AampRialtoPlayer::GetPositionMilliseconds()
{
	AAMPLOG_INFO("ENTRY");

	constexpr int64_t kNsPerMs = 1'000'000LL;
	long long result = 0LL;

	if (m_stateMachine.currentState() == PlayerStateId::FLUSHING)
	{
		// The position reported here is relative to the segment start (the
		// caller adds it to its own seek position), so right after a flush
		// it is 0. Do not return the staged target: it is an absolute
		// value and would be double-counted by the caller. Until Rialto
		// sends PLAYING/PAUSED after SEEK_DONE the pipeline may still be
		// pre-rolling, so getPosition() can fail or return a stale value.
		AAMPLOG_INFO("EXIT %s - position not yet valid, reporting 0",
			m_stateMachine.currentStateName());
		return result;
	}

	if (m_positionPending.load(std::memory_order_relaxed))
	{
		// Gated awaiting the deferred Flush() from MaybeFlushForPendingPosition();
		// no reliable position is known yet.
		AAMPLOG_INFO("EXIT positionPending - reporting 0");
		return result;
	}

	if (m_pipeline)
	{
		int64_t queriedNs = 0;
		if (m_pipeline->getPosition(queriedNs))
		{
			// Segment-start: position (ns) the current segment actually
			// began at (attach-time stage or last SEEK_DONE) - may differ
			// from the first injected sample's own PTS when a flush/seek
			// lands mid-fragment.
			const int64_t startMs =
				m_segmentStartPositionNs.load(std::memory_order_relaxed) / kNsPerMs;
			const int64_t rawMs = queriedNs / kNsPerMs;
			const int rate = m_rate.load(std::memory_order_relaxed);
			if (IsStalePostSeekPosition(queriedNs, rate))
			{
				// Pre-seek position still reported after SEEK_DONE: report
				// the seek target until Rialto catches up, so the stale value
				// is never latched as the new player's progress baseline.
				AAMPLOG_WARN("Ignoring stale post-seek position %" PRId64
					" ms (seek target %" PRId64 " ms) - reporting seek target",
					rawMs, startMs);
				return result;
			}
			MaybeConfirmPostSeekPosition(queriedNs, rate);
			const int64_t elapsed = rawMs - startMs;
			// For forward play (rate > 0) clamp to zero to avoid a
			// negative blip caused by clock jitter at startup.  For
			// reverse trickplay (rate < 0) allow negative so the caller
			// observes a decrementing position - mirroring GStreamer's
			//   rc = (pos - segmentStart) * rate.
			result = (rate > 0)
				? std::max(int64_t{0}, elapsed) * rate
				: elapsed * rate;
			AAMPLOG_INFO("queried=%" PRId64 " ms  segmentStart=%" PRId64
				" ms  rate=%d  position=%lld ms", rawMs, startMs, rate, result);
		}
		else
		{
			AAMPLOG_WARN("getPosition() failed");
		}
	}
	else
	{
		AAMPLOG_WARN("pipeline is null");
	}

	AAMPLOG_INFO("EXIT result=%lld", result);
	return result;
}

// Rialto has no dedicated PTS API; derive it from the pipeline position.
long long AampRialtoPlayer::GetVideoPTS()
{
	// 90kHz PTS clock expressed as ticks per 100us unit of position, to
	// match the same integer conversion Rialto itself uses internally.
	constexpr int64_t kNsPerConversionUnit = 100000;
	constexpr int64_t kPtsTicksPerConversionUnit = 9;

	AAMPLOG_INFO("ENTRY");
	long long result = 0;

	if (m_pipeline)
	{
		int64_t positionNs = 0;
		if (m_pipeline->getPosition(positionNs))
		{
			result = static_cast<long long>(
				(positionNs / kNsPerConversionUnit) *
				kPtsTicksPerConversionUnit);
		}
		else
		{
			AAMPLOG_WARN("getPosition() failed");
		}
	}
	else
	{
		AAMPLOG_WARN("pipeline is null");
	}

	AAMPLOG_INFO("EXIT result=%lld", result);
	return result;
}

void AampRialtoPlayer::SetVideoRectangle(int x, int y, int w, int h)
{
	AAMPLOG_INFO("ENTRY x=%d y=%d w=%d h=%d", x, y, w, h);
	m_videoRectangle = std::to_string(x) + "," + std::to_string(y)
	                 + "," + std::to_string(w) + "," + std::to_string(h);
	if (m_pipeline)
	{
		m_pipeline->setVideoWindow(
			static_cast<uint32_t>(x), static_cast<uint32_t>(y),
			static_cast<uint32_t>(w), static_cast<uint32_t>(h));
	}
	AAMPLOG_INFO("EXIT");
}

// Rialto has no zoom-mode API, so there is nothing to call here.
void AampRialtoPlayer::SetVideoZoom(VideoZoomMode zoom)
{
	AAMPLOG_INFO("ENTRY zoom=%d", static_cast<int>(zoom));
	AAMPLOG_WARN("Video zoom is not supported by Rialto - ignoring");
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::SetVideoMute(bool muted)
{
	AAMPLOG_INFO("ENTRY muted=%d", muted);
	std::lock_guard<std::mutex> lock(m_attachMutex);
	m_videoMuted = muted;
	auto *videoSource = m_sources[eMEDIATYPE_VIDEO].get();
	if (m_pipeline && videoSource && videoSource->isAttached())
	{
		m_pipeline->setMute(videoSource->sourceId(), muted);
	}
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::SetSubtitleMute(bool muted)
{
	AAMPLOG_INFO("ENTRY muted=%d", muted);
	std::lock_guard<std::mutex> lock(m_attachMutex);
	m_subtitleMuted = muted;
	auto *subtitleSource = m_sources[eMEDIATYPE_SUBTITLE].get();
	if (m_pipeline && subtitleSource && subtitleSource->isAttached())
	{
		m_pipeline->setMute(subtitleSource->sourceId(), muted);
	}
	AAMPLOG_INFO("EXIT");
}

// ---------------------------------------------------------------------------
// IDirectRialtoCC
// ---------------------------------------------------------------------------

bool AampRialtoPlayer::setTextTrackIdentifier(const std::string &id)
{
	AAMPLOG_INFO("ENTRY id=%s", id.c_str());
	bool result = false;
	if (m_pipeline)
	{
		result = m_pipeline->setTextTrackIdentifier(id);
	}
	AAMPLOG_INFO("EXIT result=%d", result);
	return result;
}

bool AampRialtoPlayer::setCCMute(bool muted)
{
	AAMPLOG_INFO("ENTRY muted=%d", muted);
	bool result = false;
	std::lock_guard<std::mutex> lock(m_attachMutex);
	auto *sub = m_sources[eMEDIATYPE_SUBTITLE].get();
	if (m_pipeline && sub && sub->isAttached())
	{
		result = m_pipeline->setMute(sub->sourceId(), muted);
	}
	AAMPLOG_INFO("EXIT result=%d", result);
	return result;
}

void AampRialtoPlayer::SetSubtitlePtsOffset(std::uint64_t pts_offset)
{
	AAMPLOG_INFO("ENTRY pts_offset=%" PRIu64, pts_offset);
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::SetAudioVolume(int volume)
{
	AAMPLOG_INFO("ENTRY volume=%d", volume);
	m_audioVolume = volume;
	applyAudioVolume();
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::applyAudioVolume()
{
	if (!m_pipeline)
	{
		AAMPLOG_INFO("pipeline is null - volume/mute request cached, "
			"will be applied when the pipeline is created");
	}
	else
	{
		const auto *audioSource = m_sources[eMEDIATYPE_AUDIO].get();
		const int32_t audioSourceId = audioSource ? audioSource->sourceId() : -1;
		// Mute without touching volume - mirrors InterfacePlayerRDK's
		// SetVolumeOrMuteUnMute(), which skips the "volume" property write
		// while muted.
		const bool muted = (m_audioVolume == 0);

		if (audioSourceId < 0)
		{
			AAMPLOG_INFO("audio source not yet attached - mute request "
				"will be re-applied on attach");
		}
		else if (!m_pipeline->setMute(audioSourceId, muted))
		{
			AAMPLOG_WARN("setMute(%d) failed for sourceId=%d", muted, audioSourceId);
		}

		if (!muted && !m_pipeline->setVolume(static_cast<double>(m_audioVolume) / 100.0))
		{
			AAMPLOG_WARN("setVolume(%d) failed", m_audioVolume);
		}
	}
}

bool AampRialtoPlayer::Discontinuity(AampMediaType mediaType)
{
	AAMPLOG_INFO("ENTRY mediaType=%d", static_cast<int>(mediaType));

	// Mirrors InterfacePlayerRDK::CheckDiscontinuity() (middleware-player-
	// interface), reached via AAMPGstPlayer::Discontinuity():
	//  - a discontinuity that arrives before this track has ever injected
	//    a sample is ignored - there is no established playback state yet
	//    to disrupt (mirrors the stream->firstBufferProcessed guard).
	//  - PTS restamping (Restamp 2.0) enabled and no elementary-stream
	//    change pending: absorb the discontinuity without any pipeline
	//    disruption (mirrors the unblockDiscProcess/
	//    CompleteDiscontinuityDataDeliverForPTSRestamp path).
	//  - otherwise: treat it like a codec-reconfigure discontinuity -
	//    signal EOS on the track (mirrors GstPlayer_SignalEOS(), which
	//    lets the downstream pipeline flush/renegotiate for the new
	//    codec), resume buffering unconditionally, and disarm the
	//    underflow monitor while the transition completes.  The eos state
	//    this sets is cleared by AampRialtoMediaSource::reset() when the
	//    caller subsequently reconfigures the sink, or by
	//    unblockInjection() on the flush path; a discontinuity that leads
	//    to neither would leave the track latched at EOS.
	//
	// The reference additionally gates the restamp branch on the stream
	// being ISO-BMFF or mp4-demuxed.  That check is deliberately omitted:
	// direct Rialto is always fed demuxed ISO-BMFF.  The one divergence
	// this creates is audio-only content (mVideoFormat == FORMAT_INVALID),
	// where the reference would fall through to the EOS branch.
	auto *source = getSource(mediaType);
	if (!source)
	{
		AAMPLOG_WARN("unsupported mediaType=%d", static_cast<int>(mediaType));
		AAMPLOG_INFO("EXIT mediaType=%d result=false", static_cast<int>(mediaType));
		return false;
	}

	if (source->firstPtsMs() == AampRialtoMediaSource::kFirstPtsNotSet)
	{
		AAMPLOG_WARN("mediaType=%d discontinuity received before first "
			"sample - ignoring", static_cast<int>(mediaType));
		AAMPLOG_INFO("EXIT mediaType=%d result=false", static_cast<int>(mediaType));
		return false;
	}

	const bool esChangePending = m_aamp->ReconfigureForElementaryStreamUpdate();
	const bool ptsRestampActive =
		m_aamp->mConfig->IsConfigSet(eAAMPConfig_EnablePTSReStamp) &&
		!esChangePending;

	if (ptsRestampActive)
	{
		AAMPLOG_INFO("mediaType=%d PTS-restamp active, no ES change - "
			"completing discontinuity delivery without EOS",
			static_cast<int>(mediaType));
		m_notifiable->CompleteDiscontinuityDataDeliverForPTSRestamp(mediaType);
	}
	else
	{
		AAMPLOG_INFO("mediaType=%d esChangePending=%d - signalling EOS and "
			"resuming buffering across discontinuity",
			static_cast<int>(mediaType), esChangePending);
		source->signalEos(m_pipeline.get());

		// Rialto only reports END_OF_STREAM once every attached source has
		// delivered haveData(EOS), and AAMP drives the rest of the
		// discontinuity from that notification.  Subtitle is always
		// attached alongside video (sidecar track or inband CC) but is
		// never the track a discontinuity is reported on, so signal it
		// here - the reference does the same from its audio branch.  Keyed
		// off video because audio may be absent, matching
		// EndOfStreamReached().
		auto *subtitleSrc = m_sources[eMEDIATYPE_SUBTITLE].get();
		if (mediaType == eMEDIATYPE_VIDEO
		    && subtitleSrc
		    && subtitleSrc->isAttached()
		    && !subtitleSrc->state().eos)
		{
			AAMPLOG_INFO("auto-signaling subtitle EOS: video discontinuity");
			subtitleSrc->signalEos(m_pipeline.get());
		}

		StopBuffering(true);
		if (m_aamp->mConfig->IsConfigSet(eAAMPConfig_EnableAampUnderflowMonitor))
		{
			m_notifiable->NotifyPipelinePausedToUnderflowMonitor();
		}
	}

	// Returning true tells PrivateInstanceAAMP to set mProcessingDiscontinuity
	// for this track, so ProcessPendingDiscontinuity() is now guaranteed to run
	// once every track has discontinued.  Content where that guaranteed
	// explicit Flush() is not coming (e.g. HLS fMP4 - no manifest-known PTS)
	// needs the deferred window armed here, so SendSample() can supply the
	// Flush() itself.  Content that WILL get the explicit Flush() must NOT be
	// armed here: PTS-restamped samples keep flowing across this call, and
	// arming would let SendSample() race an early implicit Flush() ahead of
	// the guaranteed one, which would then redundantly re-flush and discard
	// whatever was buffered in between.
	if (!m_aamp->WillFlushOnDiscontinuity())
	{
		ArmPositionPending("Discontinuity");
	}

	AAMPLOG_INFO("EXIT mediaType=%d result=true", static_cast<int>(mediaType));
	return true;
}

bool AampRialtoPlayer::CheckForPTSChangeWithTimeout(long timeout)
{
	AAMPLOG_INFO("ENTRY timeout=%ld", timeout);

	// Mirrors InterfacePlayerRDK::CheckForPTSChangeWithTimeout(), reached via
	// AAMPGstPlayer::CheckForPTSChangeWithTimeout().  Called by
	// PrivateInstanceAAMP::CheckForDiscontinuityStall(): returning false
	// triggers a retune, so report a stall only when the PTS is genuinely
	// available and has not advanced for longer than the timeout.  A PTS of
	// 0 means the position is not queryable yet, in which case the reference
	// optimistically reports "still moving" rather than forcing a retune.
	bool ret = true;
	const long long currentPts = GetVideoPTS();

	if (currentPts == 0)
	{
		AAMPLOG_MIL("video PTS unavailable - assuming PTS is still moving");
	}
	else
	{
		const long long nowMs =
			std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now().time_since_epoch()).count();

		std::lock_guard<std::mutex> lock(m_ptsCheckMutex);
		if (currentPts != m_lastKnownPts)
		{
			AAMPLOG_MIL("PTS updated prevPTS=%lld newPTS=%lld",
				m_lastKnownPts, currentPts);
			m_lastKnownPts = currentPts;
			m_ptsUpdatedTimeMs = nowMs;
		}
		else
		{
			const long long diff = nowMs - m_ptsUpdatedTimeMs;
			if (diff > timeout)
			{
				AAMPLOG_WARN("video PTS has not been updated for %lld ms "
					"(timeout %ld ms)", diff, timeout);
				ret = false;
			}
		}
	}

	AAMPLOG_INFO("EXIT result=%d", ret);
	return ret;
}

bool AampRialtoPlayer::IsCacheEmpty(AampMediaType mediaType)
{
	AAMPLOG_INFO("ENTRY mediaType=%d", static_cast<int>(mediaType));
	AAMPLOG_INFO("EXIT");
	return false;
}

void AampRialtoPlayer::ResetEOSSignalledFlag()
{
	AAMPLOG_INFO("ENTRY");
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::NotifyFragmentCachingComplete()
{
	AAMPLOG_INFO("ENTRY");

	if (m_pendingPlayOnFragCaching)
	{
		AAMPLOG_MIL("Fragment caching complete — issuing play() to resume pipeline");
		m_pendingPlayOnFragCaching = false;
		if (m_pipeline)
		{
			bool async = false;
			m_pipeline->play(async);
		}
	}

	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::NotifyFragmentCachingOngoing()
{
	AAMPLOG_INFO("ENTRY");
	m_pendingPlayOnFragCaching = true;
	if (m_pipeline && m_stateMachine.currentState() != PlayerStateId::PAUSED)
	{
		AAMPLOG_MIL("Pipeline not paused during fragment caching — issuing pause()");
		m_pipeline->pause();
	}
	AAMPLOG_INFO("EXIT");
}

// Rialto has no video-size query; derive it from the last SetVideoRectangle().
void AampRialtoPlayer::GetVideoSize(int &w, int &h)
{
	AAMPLOG_INFO("ENTRY");
	int x = 0;
	int y = 0;
	int parsedW = 0;
	int parsedH = 0;
	if ((sscanf(m_videoRectangle.c_str(), "%d,%d,%d,%d",
			&x, &y, &parsedW, &parsedH) == 4) &&
		(parsedW > 0) && (parsedH > 0))
	{
		w = parsedW;
		h = parsedH;
	}
	AAMPLOG_INFO("EXIT w=%d h=%d", w, h);
}

void AampRialtoPlayer::QueueProtectionEvent(
	const char *protSystemId,
	const void *ptr,
	size_t len,
	AampMediaType type)
{
	AAMPLOG_INFO("ENTRY protSystemId=%s len=%zu type=%d", protSystemId ? protSystemId : "(null)", len, static_cast<int>(type));
	if (!ptr || len == 0 || !protSystemId)
	{
		AAMPLOG_INFO("EXIT - no init data");
	}
	else
	{
		AampRialtoMediaSource::ProtectionParams prot;
		prot.systemId = protSystemId;
		prot.initData.assign(
			static_cast<const uint8_t *>(ptr),
			static_cast<const uint8_t *>(ptr) + len);
		prot.type = type;

		// Always store at the player level so protection survives
		// regardless of whether sources exist yet.
		auto idx = static_cast<size_t>(type);
		if (idx < kMaxSourceTypes)
		{
			std::lock_guard<std::mutex> lock(m_pendingProtectionMutex);
			m_pendingProtection[idx] = prot;
		}

		AAMPLOG_INFO("EXIT - params stored for type=%d", static_cast<int>(type));
	}
}

void AampRialtoPlayer::ClearProtectionEvent()
{
	AAMPLOG_INFO("ENTRY");
	{
		std::lock_guard<std::mutex> lock(m_pendingProtectionMutex);
		for (auto &prot : m_pendingProtection)
		{
			prot.reset();
		}
	}
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::SignalTrickModeDiscontinuity()
{
	AAMPLOG_INFO("ENTRY");
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::SeekStreamSink(double position, double rate)
{
	AAMPLOG_INFO("ENTRY position=%f rate=%f", position, rate);

	// Delegate to the full flushing-seek path (gates every source, then
	// setPosition()) instead of a bare setPosition() - matches
	// AAMPGstPlayer::SeekStreamSink(), which is Flush() under the hood.
	// A bare setPosition() left other tracks (e.g. audio) completely
	// ungated while this call's video-demuxer-triggered flush was still
	// in flight, letting new-period samples race past the flush position.
	Flush(position, static_cast<int>(rate), false);

	// This call site is a mid-playback discontinuity, not a fresh Stream()
	// from ProcessPendingDiscontinuity() - nothing else will (re)request
	// playback for this flush cycle, so without this, SEEK_DONE would
	// leave every source gated forever. Flush() just entered FLUSHING
	// synchronously above, so Stream() defers play() until SEEK_DONE.
	Stream();

	AAMPLOG_INFO("EXIT");
}

std::string AampRialtoPlayer::GetVideoRectangle()
{
	AAMPLOG_INFO("ENTRY");
	AAMPLOG_INFO("EXIT");
	return m_videoRectangle;
}

void AampRialtoPlayer::StopBuffering(bool forceStop)
{
	// forceStop semantics (GStreamer reference: InterfacePlayerRDK::StopBuffering):
	//   true  - resume playback unconditionally, regardless of buffer level.
	//   false - resume only if enough decoded frames are queued in the decoder.
	//
	// The Rialto client API does not expose the server-side decoder's queued
	// frame count, so there is no condition to gate the non-forced path on.
	// Both cases therefore resume unconditionally via play().
	AAMPLOG_INFO("ENTRY forceStop=%d", forceStop);
	if (!m_pipeline)
	{
		AAMPLOG_WARN("pipeline is null");
	}
	else
	{
		UngateAllSources("StopBuffering");
		bool async = false;
		if (!m_pipeline->play(async))
		{
			AAMPLOG_ERR("play() failed while stopping buffering");
		}
	}
	AAMPLOG_INFO("EXIT");
}

// Rialto has no text style APIs, so there is nothing to call here.
bool AampRialtoPlayer::SetTextStyle(const std::string &options)
{
	AAMPLOG_INFO("ENTRY options=%s", options.c_str());
	AAMPLOG_WARN("Set text style is not supported by Rialto - ignoring");
	AAMPLOG_INFO("EXIT");
	return true;
}

PlaybackQualityStruct *AampRialtoPlayer::GetVideoPlaybackQuality()
{
	AAMPLOG_INFO("ENTRY");
	PlaybackQualityStruct *result = nullptr;

	const PlayerStateId state = m_stateMachine.currentState();
	if (state != PlayerStateId::PLAYING && state != PlayerStateId::PAUSED)
	{
		AAMPLOG_INFO("state=%d is not PLAYING or PAUSED - can't query playback quality now",
			static_cast<int>(state));
	}
	else
	{
		auto *videoSource = m_sources[eMEDIATYPE_VIDEO].get();
		uint64_t rendered = 0;
		uint64_t dropped = 0;
		if (m_pipeline && videoSource && videoSource->isAttached() &&
			m_pipeline->getStats(videoSource->sourceId(), rendered, dropped))
		{
			m_playbackQuality.rendered = static_cast<long long>(rendered);
			m_playbackQuality.dropped = static_cast<long long>(dropped);
			result = &m_playbackQuality;
		}
		else
		{
			AAMPLOG_ERR("Failed to get video sink stats");
		}
	}

	AAMPLOG_INFO("EXIT result=%p", result);
	return result;
}

bool AampRialtoPlayer::SignalSubtitleClock()
{
	AAMPLOG_INFO("ENTRY");
	bool result = false;
	auto *subtitleSource = m_sources[eMEDIATYPE_SUBTITLE].get();
	if (m_pipeline && subtitleSource && subtitleSource->isAttached())
	{
		int64_t position = 0;
		if (m_pipeline->getPosition(position))
		{
			result = m_pipeline->setSourcePosition(
				subtitleSource->sourceId(),
				position,
				/*resetTime=*/false);
		}
	}
	AAMPLOG_INFO("EXIT result=%d", result);
	return result;
}

void AampRialtoPlayer::SetPauseOnStartPlayback(bool enable)
{
	AAMPLOG_INFO("ENTRY enable=%d", enable);
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::NotifyInjectorToResume()
{
	AAMPLOG_INFO("ENTRY");
	// Mirror of NotifyInjectorToPause()'s unblockInjection(): clears the
	// gate it set so injectors blocked in injectOneSample() (or newly
	// submitted samples) may proceed.  Without this, a DisableDownloads() /
	// EnableDownloads() cycle occurring mid-playback (i.e. not followed by
	// one of the genuine play()-issuance points - Stream(), Pause(false),
	// StopBuffering(), etc.) would leave injection gated forever.
	UngateAllSources("NotifyInjectorToResume");
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::NotifyInjectorToPause()
{
	AAMPLOG_INFO("ENTRY");
	// Mirrors GStreamer's InterfacePlayerRDK::mPauseInjector: drop new
	// samples synchronously rather than blocking the caller thread.  No
	// follow-up gateInjection(true) here — unlike Flush()/Configure(), this
	// path has no guaranteed later ungate event, so blocking here risks
	// hanging the injector thread forever (e.g. during teardown).
	for (auto &source : m_sources)
	{
		if (source)
		{
			source->unblockInjection(m_pipeline.get(), "NotifyInjectorToPause");
		}
	}
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::UnblockTrackInjection(AampMediaType type)
{
	AAMPLOG_INFO("ENTRY type=%d", static_cast<int>(type));
	const auto slot = static_cast<size_t>(toSourceSlot(type));
	if (slot < m_sources.size() && m_sources[slot])
	{
		// This requires Stream to be called by AAMP to ungate the content
		m_sources[slot]->unblockInjection(m_pipeline.get(), "UnblockTrackInjection");
	}
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::SetStreamCaps(AampMediaType type, MediaCodecInfo &&codecInfo)
{
	AAMPLOG_INFO("ENTRY type=%d codecFormat=%d codecDataLen=%zu",
		static_cast<int>(type),
		static_cast<int>(codecInfo.mCodecFormat),
		codecInfo.mCodecData.size());
	if (AampLogManager::isLogLevelAllowed(eLOGLEVEL_TRACE))
	{
		DumpBlob(codecInfo.mCodecData.data(), codecInfo.mCodecData.size());
	}

	std::lock_guard<std::mutex> lock(m_attachMutex);
	if (!m_pipeline)
	{
		AAMPLOG_ERR("pipeline not created");
	}
	else
	{
		auto *source = getSource(type);
		if (source)
		{
			AttachSource(*source, codecInfo);

			// SelectSubtitleTrack() calls StopTrackDownloads(SUBTITLE) during
			// period transitions, setting mbTrackDownloadsBlocked[SUBTITLE]=true.
			// InjectFragment() calls BlockUntilGstreamerWantsData() which spins
			// while that flag is true.  For Rialto, subtitle backpressure is
			// managed via gateMode (not via NeedData/EnoughData), so
			// ResumeTrackDownloads is never triggered by a Rialto NeedData
			// callback after a caps update.  Clear the flag here so that the
			// inject loop is unblocked once the new period init has been accepted.
			if (type == eMEDIATYPE_SUBTITLE && m_aamp)
			{
				m_aamp->ResumeTrackDownloads(eMEDIATYPE_SUBTITLE);
			}
		}
		else
		{
			AAMPLOG_WARN("unsupported media type=%d", static_cast<int>(type));
		}
	}

	AAMPLOG_INFO("EXIT");
}

bool AampRialtoPlayer::IsAssociatedAamp(PrivateInstanceAAMP *aampInstance)
{
	bool ret = false;
	AAMPLOG_INFO("ENTRY aampInstance=%p", aampInstance);
	ret = (m_aamp == aampInstance);
	AAMPLOG_INFO("EXIT ret=%d", ret);
	return ret;
}

void AampRialtoPlayer::ChangeAamp(PrivateInstanceAAMP *newAamp, id3_callback_t id3HandlerCallback)
{
	AAMPLOG_INFO("ENTRY newAamp=%p", newAamp);
	m_ID3MetadataHandler = std::move(id3HandlerCallback);
	if (newAamp == nullptr)
	{
		AAMPLOG_WARN("newAamp is null in ChangeAamp; keeping current association");
	}
	else
	{
		m_aamp = newAamp;
		if (m_notifiableAdapter)
		{
			static_cast<PrivateInstanceAAMPNotifiable *>(
				m_notifiableAdapter.get())->ChangeAamp(newAamp);
		}
	}
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::SetEncryptedAamp(PrivateInstanceAAMP *aamp)
{
	AAMPLOG_INFO("ENTRY aamp=%p", aamp);
	// Create DRM bridge with the encrypted player's aamp to share its DRM
	// session manager.  Supports pre-roll ads: clear ad player calls this
	// with the encrypted VOD player so the pipeline is configured for DRM
	// even though the first asset is unencrypted.
	m_drmBridge = std::make_shared<AampDrmBridge>(aamp);
	AAMPLOG_INFO("EXIT");
}

void AampRialtoPlayer::ResetFirstFrame()
{
	AAMPLOG_INFO("ENTRY");
	// Mirrors Configure()'s own reset: ActivatePlayer() calls this to resume
	// an incomplete tune in single-pipeline mode, so a stale true here would
	// skip the first-frame/tune-complete notification for the resumed session.
	m_firstFrameNotified.store(false, std::memory_order_relaxed);
	AAMPLOG_INFO("EXIT");
}

// ---------------------------------------------------------------------------
// Callbacks invoked from AampRialtoMediaPipelineClient
// ---------------------------------------------------------------------------

void AampRialtoPlayer::OnNeedMediaData(
	int32_t sourceId, size_t frameCount, uint32_t requestId)
{
	AAMPLOG_INFO("sourceId=%d frameCount=%zu requestId=%u", sourceId, frameCount, requestId);
	auto *source = findSourceByRialtoId(sourceId);
	if (source)
	{
		source->handleNeedData(frameCount, requestId, m_pipeline.get());
	}
	else
	{
		AAMPLOG_WARN("unknown sourceId=%d", sourceId);
	}
}

void AampRialtoPlayer::OnCancelNeedMediaData(int32_t sourceId)
{
	AAMPLOG_INFO("sourceId=%d", sourceId);
	auto *source = findSourceByRialtoId(sourceId);
	if (source)
	{
		source->handleCancelNeedData();
	}
}

unsigned long AampRialtoPlayer::GetCCHandle() const
{
	auto *mediaSource = m_sources[eMEDIATYPE_SUBTITLE].get();
	// Build the CC decoder handle. In inband-CC mode pass the
	// IDirectRialtoCC pointer (as unsigned long) so that
	// priv_aamp::InitializeCC() initialises the CC manager with the
	// correct control interface.
	const unsigned long ccHandle = (mediaSource && mediaSource->isInbandCC())
		? reinterpret_cast<unsigned long>(
			static_cast<const IDirectRialtoCC *>(this))
		: 0UL;

	return ccHandle;
}

void AampRialtoPlayer::OnPlaybackState(firebolt::rialto::PlaybackState state)
{
	AAMPLOG_INFO("state=%d", static_cast<int>(state));

	switch (state)
	{
		case firebolt::rialto::PlaybackState::PLAYING:
		{
			m_stateMachine.onPlaybackStarted();
			// No m_flushCv.notify_all() needed here: Rialto is guaranteed to
			// send SEEK_DONE before PLAYING/PAUSED for the same flush cycle,
			// so onFlushComplete() (called from the SEEK_DONE handler above)
			// has already left FLUSHING and woken any waiter in
			// WaitForFlushToComplete() by the time this case runs.
			//
			// Deliberately no UngateAllSources() here.  The two genuine
			// ungate points are Stream() (fresh play(), all sources
			// attached) and the SEEK_DONE handler below (flush resolved);
			// a PLAYING notification can also be a late echo of the
			// play() issued by StopBuffering() inside Discontinuity(),
			// while m_positionPending is still true and Configure()'s gate
			// must hold until the deferred Flush() resolves the new
			// position.  Ungating here was a fail-safe with no identified
			// need; removing it avoids that race rather than guarding it.

			const bool firstFrame =
				!m_firstFrameNotified.exchange(true, std::memory_order_acq_rel);
			const unsigned long ccHandle = GetCCHandle();

			if (firstFrame)
			{
				m_notifiable->LogFirstFrame();
				m_notifiable->LogTuneComplete();
				m_notifiable->NotifyFirstBufferProcessed(GetVideoRectangle());
				m_notifiable->NotifyFirstFrameReceived(ccHandle);
				m_notifiable->NotifyFirstVideoFrameDisplayed();
			}
			else if (m_notifiable->GetState() == eSTATE_SEEKING)
			{
				m_notifiable->NotifyFirstBufferProcessed(GetVideoRectangle());
				m_notifiable->NotifyFirstFrameReceived(ccHandle);
				m_notifiable->NotifyFirstVideoFrameDisplayed();
			}
			else
			{
				m_notifiable->NotifyFirstBufferProcessed(GetVideoRectangle());
				m_notifiable->NotifyFirstFrameReceived(ccHandle);
			}
			StartProgressTimer();

			if (m_monitorAV)
			{
				m_monitorAV->start();
			}

			break;
		}
		case firebolt::rialto::PlaybackState::PAUSED:
			m_stateMachine.onPlaybackPaused();
			// Do NOT set paused=true on sources here.  PAUSED arrives for
			// buffering-pause (e.g. AampUnderflowMonitor) as well as for
			// user-initiated pause.  In both cases Rialto continues to
			// accept data (needData events keep arriving), so injection
			// threads should remain blocked on needData rather than
			// aborting and discarding the current batch of samples.
			// Injection is only aborted by unblockInjection() which is
			// called on flush / stop / seek - not on every pipeline pause.
			break;
		case firebolt::rialto::PlaybackState::END_OF_STREAM:
			m_notifiable->NotifyEOSReached();
			break;
		case firebolt::rialto::PlaybackState::FAILURE:
			// A failure can arrive while FLUSHING; wake any thread blocked in
			// WaitForFlushToComplete() so it does not hang indefinitely.
			{
				std::lock_guard<std::mutex> lock(m_flushMutex);
				m_stateMachine.onError();
			}
			m_flushCv.notify_all();
			// Rialto ignores all further NeedMediaData in FAILURE, so playback
			// stays frozen unless AAMP recreates the pipeline.
			m_notifiable->NotifyPipelineFailure();
			break;
		case firebolt::rialto::PlaybackState::SEEKING:
			AAMPLOG_INFO("SEEKING notification received (state=%s)",
				m_stateMachine.currentStateName());
			break;
		case firebolt::rialto::PlaybackState::SEEK_DONE:
		{
			// Ignore SEEK_DONE not originating from a Flush()-initiated seek.
			// SeekStreamSink() now also delegates to Flush(), so it enters
			// FLUSHING like any other caller; this guard only excludes
			// stray/duplicate SEEK_DONE notifications outside a flush cycle.
			if (m_stateMachine.currentState() != PlayerStateId::FLUSHING)
			{
				AAMPLOG_INFO("SEEK_DONE received outside FLUSHING (state=%s) - ignored",
					m_stateMachine.currentStateName());
				break;
			}

			const int64_t posNs =
				m_pendingPositionNs.load(std::memory_order_relaxed);
			const int pendingRate =
				m_pendingFlushRate.load(std::memory_order_relaxed);

			// Apply video-source segment position so the GStreamer
			// segment event carries the correct applied_rate for trickplay.
			// resetTime=false: the pipeline-level setPosition() already
			// flushed source buffers; we only update the segment rate.
			auto *videoSource = m_sources[eMEDIATYPE_VIDEO].get();
			if (videoSource)
			{
				const double appliedRate =
					computeAppliedRate(pendingRate, eMEDIATYPE_VIDEO);
				if (appliedRate != AAMP_NORMAL_PLAY_RATE)
				{
					if (!m_pipeline->setSourcePosition(
							videoSource->sourceId(), posNs,
							/*resetTime=*/false,
							appliedRate))
					{
						AAMPLOG_WARN("setSourcePosition failed for "
							"sourceId=%d after SEEK_DONE",
							videoSource->sourceId());
					}
				}
			}

			// Update the subtitle source position immediately after the
			// pipeline-level seek so that the Rialto server's text track
			// sink has the correct render position before the pipeline
			// transitions PLAYING.  Without this, the subtitle engine
			// only learns the position when SignalSubtitleClock() next
			// succeeds, which introduces a visible display delay.
			// This is a suspected Rialto issue; setPosition is called from
			// Flush, and additionally calling setSourcePosition here.
			{
				std::lock_guard<std::mutex> lock(m_attachMutex);
				auto *subtitleSrc = m_sources[eMEDIATYPE_SUBTITLE].get();
				if (subtitleSrc && subtitleSrc->isAttached())
				{
					if (!m_pipeline->setSourcePosition(
								subtitleSrc->sourceId(), posNs,
								/*resetTime=*/false))
					{
						AAMPLOG_WARN("setSourcePosition failed for subtitle "
							"sourceId=%d after SEEK_DONE",
							subtitleSrc->sourceId());
					}
					else
					{
						AAMPLOG_INFO("SEEK_DONE: updated subtitle position to "
							"%" PRId64 " ns", posNs);
					}
				}
			}

			m_rate.store(pendingRate, std::memory_order_relaxed);
			AAMPLOG_INFO("SEEK_DONE: committed playback rate=%d", pendingRate);

			// Commit this flush's target as the new segment-start baseline
			// for GetPositionMilliseconds() - the seek may have landed
			// mid-fragment, so the first sample's own PTS is not reliable.
			m_segmentStartPositionNs.store(posNs, std::memory_order_relaxed);
			for (const auto &source : m_sources)
			{
				if (source)
				{
					source->markSeekDone();
				}
			}
			m_seekDoneWithNoDataSince.store(true, std::memory_order_relaxed);

			// Until a position consistent with this seek target is observed,
			// GetPositionMilliseconds() must not trust a pre-seek value that
			// the pipeline may still report for a short time.
			m_seekDoneSteadyMs.store(
				std::chrono::duration_cast<std::chrono::milliseconds>(
					std::chrono::steady_clock::now().time_since_epoch()).count(),
				std::memory_order_relaxed);
			m_awaitingPostSeekPosition.store(true, std::memory_order_release);

			// m_positionPending was already cleared synchronously when
			// Flush() entered this cycle (not deferred to here) - clearing
			// it again on this SEEK_DONE would wrongly discard a re-arm
			// from a Discontinuity() that landed for a newer period while
			// this flush was still in flight.

			// Transition FLUSHING -> FLUSHED and wake any thread blocked in
			// WaitForFlushToComplete(). FLUSHED does not restore the
			// pre-flush PLAYING/PAUSED state: Rialto is guaranteed to send
			// its own PLAYING/PAUSED notification after this SEEK_DONE for
			// the same flush cycle, and that notification (handled above by
			// the PLAYING_TRANSITION / PAUSED cases of this switch) drives
			// the state machine the rest of the way via onPlaybackStarted()/
			// onPlaybackPaused().
			{
				std::lock_guard<std::mutex> lock(m_flushMutex);
				m_stateMachine.onFlushComplete();
			}
			m_flushCv.notify_all();

			// Ungate if Stream() was called while the flush was in progress,
			// regardless of what onFlushComplete() just restored.  For
			// seek-while-playing, the pre-flush (and thus restored) state is
			// already PLAYING, so this is the only guaranteed point that
			// ungates sources — waiting for a subsequent "redundant" Rialto
			// PLAYING notification is an assumption, not a guarantee, and
			// must not be relied on to avoid leaving sources gated forever.
			// seek-while-paused is handled correctly: Stream() is not called
			// in that path so m_playRequested stays false and the gate is
			// left for the later Pause(false)/StopBuffering() to clear.
			//
			// m_positionPending may already be true again here: a
			// Discontinuity() can re-arm it for a newer period while this
			// flush cycle was still in flight (see MaybeFlushForPendingPosition()).
			// In that case this SEEK_DONE only resolves the earlier,
			// now-stale position - playing now would run past the still-owed
			// newer one. Mirror Stream()'s own deferral: leave
			// m_playRequested set (do not consume it) so the SEEK_DONE of the
			// flush cycle that resolves the newer position ungates/plays
			// instead.
			const bool positionStillPending =
				m_positionPending.load(std::memory_order_relaxed);
			const bool playRequested =
				m_playRequested.load(std::memory_order_seq_cst);

			if (playRequested && !positionStillPending)
			{
				m_playRequested.store(false, std::memory_order_relaxed);
				UngateAllSources("OnPlaybackState(SEEK_DONE)");
				AAMPLOG_INFO("SEEK_DONE: issuing play() (state=%s)",
					m_stateMachine.currentStateName());
				bool async = false;
				if (!m_pipeline->play(async))
				{
					AAMPLOG_ERR("play() failed after SEEK_DONE");
				}
			}
			else if (playRequested)
			{
				AAMPLOG_INFO("SEEK_DONE: deferring play() - a newer position "
					"is still pending (state=%s)",
					m_stateMachine.currentStateName());
			}
			else
			{
				AAMPLOG_INFO("SEEK_DONE: not issuing play() (state=%s)",
					m_stateMachine.currentStateName());
			}

			break;
		}
		default:
			break;
	}
}

void AampRialtoPlayer::OnPosition(int64_t positionNs)
{
	MaybeConfirmPostSeekPosition(positionNs, m_rate.load(std::memory_order_relaxed));
}

bool AampRialtoPlayer::IsStalePostSeekPosition(int64_t positionNs, int rate) const
{
	if (rate <= 0 || !m_awaitingPostSeekPosition.load(std::memory_order_acquire))
	{
		return false;
	}
	constexpr int64_t kNsPerMs = 1'000'000LL;
	const int64_t nowMs =
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	const int64_t sinceSeekDoneMs =
		std::max<int64_t>(0, nowMs - m_seekDoneSteadyMs.load(std::memory_order_relaxed));
	const int64_t aheadMs = positionNs / kNsPerMs -
		m_segmentStartPositionNs.load(std::memory_order_relaxed) / kNsPerMs;
	return aheadMs > (kPostSeekPositionToleranceMs + sinceSeekDoneMs) * rate;
}

void AampRialtoPlayer::MaybeConfirmPostSeekPosition(int64_t positionNs, int rate)
{
	if (m_awaitingPostSeekPosition.load(std::memory_order_acquire) &&
		!IsStalePostSeekPosition(positionNs, rate))
	{
		m_awaitingPostSeekPosition.store(false, std::memory_order_release);
		AAMPLOG_INFO("post-seek position confirmed at %" PRId64 " ns", positionNs);
	}
}

void AampRialtoPlayer::OnDuration(int64_t durationNs)
{
	constexpr int64_t kNsPerMs = 1'000'000LL;
	m_durationMs.store(durationNs / kNsPerMs, std::memory_order_relaxed);
	AAMPLOG_INFO("duration updated: %" PRId64 " ms", m_durationMs.load());
}

void AampRialtoPlayer::OnBufferUnderflow(int32_t sourceId)
{
	AAMPLOG_INFO("sourceId=%d", sourceId);
	auto *source = findSourceByRialtoId(sourceId);
	if (!source)
	{
		AAMPLOG_WARN("unknown sourceId=%d - ignoring underflow notification",
			sourceId);
		return;
	}
	m_notifiable->NotifyBufferUnderflow(toAampTrack(source->mediaType()));
}

void AampRialtoPlayer::OnPlaybackError(
	int32_t sourceId, firebolt::rialto::PlaybackError error)
{
	AAMPLOG_WARN("sourceId=%d error=%d", sourceId, static_cast<int>(error));
	auto *source = findSourceByRialtoId(sourceId);
	std::string mediaDesc =
		source ? GetMediaTypeName(source->mediaType()) : "unknown";
	std::string errorDesc = "Rialto PlaybackError: sourceId=" +
		std::to_string(sourceId) + " mediaType=" + mediaDesc;

	// PlaybackError carries no message text (unlike GStreamer's GError),
	// so only a coarse category -> AAMPTuneFailure mapping is possible;
	// see the GST_MESSAGE_ERROR substring-matching in AAMPGstPlayer's
	// HandleBusMessage() for the richer reference behaviour.
	switch (error)
	{
		case firebolt::rialto::PlaybackError::DECRYPTION:
			m_notifiable->NotifyPlaybackError(
				AAMP_TUNE_DRM_DECRYPT_FAILED, errorDesc,
				/*isRetryEnabled=*/true);
			break;
		case firebolt::rialto::PlaybackError::OUTPUT_PROTECTION:
			// Non-fatal per Rialto's own PlaybackErrorCallback contract.
			// This fires once, exactly at HDCP recovery. Schedule a retune
			// to resynchronize A/V and recover cleanly, mirroring
			// AAMPGstPlayer's HandleBusMessage() HDCPProtectionFailure path -
			// do not escalate to SendErrorEvent(), which would put AAMP into
			// eSTATE_ERROR right as playback is recovering.
			AAMPLOG_WARN("%s - scheduling retune for HDCP recovery",
				errorDesc.c_str());
			m_notifiable->NotifyOutputProtectionRecovered();
			break;
		case firebolt::rialto::PlaybackError::UNKNOWN:
		default:
			m_notifiable->NotifyPlaybackError(
				AAMP_TUNE_GST_PIPELINE_ERROR, errorDesc,
				/*isRetryEnabled=*/true);
			break;
	}
}

double AampRialtoPlayer::computeAppliedRate(int candidateRate, AampMediaType type) const
{
	// Only the video segment's applied_rate matters for trickplay, and at
	// normal play rate the result is always 1.0 - skip the isVideoMaster
	// IPC round-trip entirely in both cases.
	if (type == eMEDIATYPE_VIDEO && candidateRate != AAMP_NORMAL_PLAY_RATE &&
		m_pipelineCapabilities)
	{
		bool videoMaster = false;
		if (m_pipelineCapabilities->isVideoMaster(videoMaster) && !videoMaster)
		{
			return static_cast<double>(candidateRate);
		}
	}
	return AAMP_NORMAL_PLAY_RATE;
}

void AampRialtoPlayer::OnSourceFlushed(int32_t sourceId)
{
	// Flush() now uses pipeline-level setPosition(); flush completion is
	// driven by PlaybackState::SEEK_DONE, not per-source SourceFlushedEvents.
	// This callback should not be reached.
	AAMPLOG_WARN("OnSourceFlushed called unexpectedly for sourceId=%d "
		"- flush is driven by setPosition/SEEK_DONE", sourceId);
}

void AampRialtoPlayer::StartProgressTimer()
{
	if (!m_progressTimer)
	{
		m_progressTimer = std::make_unique<ProgressTimer>();
	}

	if (m_progressTimer->isRunning())
	{
		AAMPLOG_INFO("Progress timer already running - kicking for immediate dispatch");
		m_progressTimer->kick();
		return;
	}

	double intervalSeconds = 0.0;
	if (m_notifiable == nullptr)
	{
		AAMPLOG_WARN("notifiable is null, progress timer not started");
		return;
	}

	intervalSeconds = m_notifiable->GetProgressReportIntervalSeconds();

	unsigned int intervalMs = 0;
	if (intervalSeconds > 0.0)
	{
		intervalMs = static_cast<unsigned int>(intervalSeconds * kMsPerSecond);
	}

	if (intervalMs == 0)
	{
		AAMPLOG_WARN("Invalid progress interval=%f seconds; timer disabled",
			intervalSeconds);
		return;
	}

	AAMPLOG_INFO("Starting progress timer %dms", intervalMs);
	m_progressTimer->start(intervalMs, [this]() {
		this->OnProgressTimerTick();
	});
}

void AampRialtoPlayer::StopProgressTimer()
{
	if (m_progressTimer)
	{
		AAMPLOG_INFO("Stopping progress timer");
		m_progressTimer->stop();
	}
}

void AampRialtoPlayer::OnProgressTimerTick()
{
	if (m_notifiable == nullptr)
	{
		AAMPLOG_WARN("notifiable is null on progress timer tick");
	}
	else
	{
		m_notifiable->MonitorProgress(/*sync=*/false,
			/*beginningOfStream=*/false);
	}
}
