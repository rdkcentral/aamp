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

#include "StreamAbstractionAAMP.h"
#include "AampUnderflowMonitor.h"
#include "MockStreamAbstractionAAMP.h"
#include "MockMediaTrack.h"
#include <functional>
#include <memory>

std::shared_ptr<MockStreamAbstractionAAMP> g_mockStreamAbstractionAAMP{};
std::shared_ptr<MockMediaTrack> g_mockMediaTrack{};

// Optional callback invoked inside NotifyVideoFragmentToUnderflowMonitor.
// Tests that need to simulate the underflow-recovery race (mBufUnderFlowStatus
// cleared inside the notify, then mSinkPaused re-set before the discard check)
// can set this before calling OnFragmentDownloadSuccess and clear it afterwards.
std::function<void()> g_notifyVideoFragmentSideEffect;

StreamAbstractionAAMP::StreamAbstractionAAMP(PrivateInstanceAAMP* aamp, id3_callback_t mID3Handler) : aamp(nullptr), mAudiostateChangeCount(0), mESChangeStatus(false)
{
}

StreamAbstractionAAMP::~StreamAbstractionAAMP()
{
}

void StreamAbstractionAAMP::StartUnderflowMonitor()
{
}

void StreamAbstractionAAMP::StopUnderflowMonitor()
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		g_mockStreamAbstractionAAMP->StopUnderflowMonitor();
	}

}

bool StreamAbstractionAAMP::IsUnderflowMonitorRunning() const
{
	return false;
}

void StreamAbstractionAAMP::NotifyVideoFragmentToUnderflowMonitor(double endPosition, float playRate)
{
	if (g_notifyVideoFragmentSideEffect)
	{
		g_notifyVideoFragmentSideEffect();
	}
}

void StreamAbstractionAAMP::NotifyBufferLevelToLatencyMonitor(AampMediaType mediaType, double bufferMs)
{
}

void StreamAbstractionAAMP::NotifyPipelinePausedToUnderflowMonitor()
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		g_mockStreamAbstractionAAMP->NotifyPipelinePausedToUnderflowMonitor();
	}
}

void StreamAbstractionAAMP::NotifyPipelineResumedToUnderflowMonitor(float playRate)
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		g_mockStreamAbstractionAAMP->NotifyPipelineResumedToUnderflowMonitor(playRate);
	}
}

void StreamAbstractionAAMP::NotifyRateChangeToUnderflowMonitor(float rate)
{
}

void StreamAbstractionAAMP::DisablePlaylistDownloads()
{
}

bool StreamAbstractionAAMP::IsMuxedStream()
{
	return false;
}

double StreamAbstractionAAMP::GetLastInjectedFragmentPosition()
{
	return 0.0;
}

double StreamAbstractionAAMP::GetBufferedVideoDurationSec()
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		return g_mockStreamAbstractionAAMP->GetBufferedVideoDurationSec();
	}
	return 0.0;
}

double StreamAbstractionAAMP::GetBufferedAudioDurationSec()
{
	return 0.0;
}

void StreamAbstractionAAMP::MuteSubtitles(bool mute)
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		g_mockStreamAbstractionAAMP->MuteSubtitles(mute);
	}
}

void StreamAbstractionAAMP::ResetTrickModePtsRestamping()
{
}

void StreamAbstractionAAMP::RefreshSubtitles()
{
}

void StreamAbstractionAAMP::UnblockWaitForCachedFragmentInjected()
{
}

long StreamAbstractionAAMP::GetVideoBitrate(void)
{
	return 0;
}

void StreamAbstractionAAMP::SetAudioTrackInfoFromMuxedStream(std::vector<AudioTrackInfo>& vector)
{
}

long StreamAbstractionAAMP::GetAudioBitrate(void)
{
	return 0;
}

int StreamAbstractionAAMP::GetAudioTrack()
{
	return 0;
}

bool StreamAbstractionAAMP::GetCurrentAudioTrack(AudioTrackInfo &audioTrack)
{
	return false;
}

int StreamAbstractionAAMP::GetTextTrack()
{
	return 0;
}

bool StreamAbstractionAAMP::GetCurrentTextTrack(TextTrackInfo &textTrack)
{
	return 0;
}

void StreamAbstractionAAMP::SetCurrentTextTrackIndex(const std::string& index)
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		g_mockStreamAbstractionAAMP->SetCurrentTextTrackIndex(index);
	}
}

bool StreamAbstractionAAMP::isInBandCcAvailable()
{
	return 0;
}

bool StreamAbstractionAAMP::IsInitialCachingSupported()
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		return g_mockStreamAbstractionAAMP->IsInitialCachingSupported();
	}
	return false;
}

void StreamAbstractionAAMP::NotifyPlaybackPaused(bool paused)
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		g_mockStreamAbstractionAAMP->NotifyPlaybackPaused(paused);
	}
}

bool StreamAbstractionAAMP::IsEOSReached()
{
	bool eos = false;
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		eos = g_mockStreamAbstractionAAMP->IsEOSReached();
	}
	return eos;
}

bool StreamAbstractionAAMP::GetPreferredLiveOffsetFromConfig()
{
	return false;
}

void MediaTrack::OnSinkBufferFull()
{
}

bool MediaTrack::CompleteInitialCachingIfTargetMet(int minInitialCacheSeconds)
{
	if (g_mockMediaTrack != nullptr)
	{
		return g_mockMediaTrack->CompleteInitialCachingIfTargetMet(minInitialCacheSeconds);
	}
	return false;
}

BufferHealthStatus MediaTrack::GetBufferStatus()
{
	return BUFFER_STATUS_GREEN;
}

bool StreamAbstractionAAMP::SetTextStyle(const std::string &options)
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		return g_mockStreamAbstractionAAMP->SetTextStyle(options);
	}
	return false;
}

void MediaTrack::AbortWaitForCachedAndFreeFragment(bool immediate)
{
}

void MediaTrack::AbortWaitForCachedFragment()
{
}

void MediaTrack::AbortWaitForPlaylistDownload()
{
}

bool MediaTrack::Enabled()
{
	bool enabled = true;

	// When using mock, delegate to mock implementation
	if (auto* mock = dynamic_cast<MockMediaTrack*>(this)) {
		enabled = mock->Enabled();
	}

	return enabled;
}

void MediaTrack::FlushFragments()
{
}

void MediaTrack::FlushFragmentsLocked()
{
}

BitsPerSecond MediaTrack::GetCurrentBandWidth()
{
	return 0;
}

AampMediaType MediaTrack::GetPlaylistMediaTypeFromTrack(TrackType type, bool isIframe)
{
	return eMEDIATYPE_DEFAULT;
}

void MediaTrack::PlaylistDownloader()
{
}

void MediaTrack::SetCurrentBandWidth(BitsPerSecond bandwidthBps)
{
}

void MediaTrack::StartInjectLoop()
{
}

void MediaTrack::StartPlaylistDownloaderThread()
{
}

bool MediaTrack::isFragmentInjectorThreadStarted()
{
	return true;
}

bool MediaTrack::isPlaylistDownloaderThreadStarted()
{
	return true;
}

MediaTrack::MediaTrack(TrackType type, PrivateInstanceAAMP* aamp, const char* name) :
	name(name), type(type), aamp(aamp)
{
}

MediaTrack::~MediaTrack()
{
}

void MediaTrack::StopInjectLoop()
{
}

void MediaTrack::StopPlaylistDownloaderThread()
{
}

void MediaTrack::UpdateTSAfterFetchStats(CachedFragment* cachedFragment, bool isInitSegment)
{
}

bool MediaTrack::WaitForFreeFragmentAvailable(int timeoutMs)
{
	if (g_mockMediaTrack != nullptr)
	{
		return g_mockMediaTrack->WaitForFreeFragmentAvailable(timeoutMs);
	}
	return true;
}

void MediaTrack::WaitForManifestUpdate()
{
}

void MediaTrack::WaitForManifestUpdate(uint32_t counter)
{
}

void MediaTrack::AbortWaitForManifestUpdate()
{
}

uint32_t MediaTrack::GetManifestUpdateCounter()
{
	return 0;
}

bool MediaTrack::WaitForCachedFragmentInjected(int timeoutMs, const std::atomic<bool> *cancel, uint32_t minFreeFragments)
{
	if (g_mockMediaTrack != nullptr)
	{
		return g_mockMediaTrack->WaitForCachedFragmentInjected(timeoutMs, cancel, minFreeFragments);
	}
	return true;
}
bool MediaTrack::CheckForDiscontinuity(CachedFragment* cachedFragment, bool& fragmentDiscarded, bool& isDiscontinuity, bool &ret)
{
	return false;
}

void MediaTrack::ProcessAndInjectFragment(CachedFragment *cachedFragment, bool fragmentDiscarded, bool isDiscontinuity, bool &ret)
{
	return;
}

double MediaTrack::GetTotalInjectedDuration()
{
	return 0.0;
}

bool MediaTrack::SignalIfEOSReached()
{
	return false;
}

void MediaTrack::SetLocalTSBInjection(bool value)
{
	if (g_mockMediaTrack != nullptr)
	{
		g_mockMediaTrack->SetLocalTSBInjection(value);
	}
}

bool MediaTrack::IsLocalTSBInjection()
{
	bool localTsbInjection = false;

	if (auto* mockObj = dynamic_cast<MockMediaTrack*>(this))
	{
		localTsbInjection = mockObj->IsLocalTSBInjection();
	}

	if (g_mockMediaTrack != nullptr)
	{
		localTsbInjection = g_mockMediaTrack->IsLocalTSBInjection();
	}

	return localTsbInjection;
}

bool StreamAbstractionAAMP::CheckForRampDownLimitReached()
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		return g_mockStreamAbstractionAAMP->CheckForRampDownLimitReached();
	}
	else
	{
		return false;
	}
}

bool StreamAbstractionAAMP::CheckForRampDownProfile(int http_error)
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		return g_mockStreamAbstractionAAMP->CheckForRampDownProfile(http_error);
	}
	else
	{
		return false;
	}
}

double StreamAbstractionAAMP::LastVideoFragParsedTimeMS(void)
{
	return 0;
}

int StreamAbstractionAAMP::GetDesiredProfile(bool getMidProfile)
{
	return 0;
}

int StreamAbstractionAAMP::GetDesiredProfileBasedOnCache(void)
{
	return 0;
}

int StreamAbstractionAAMP::GetIframeTrack()
{
	return 0;
}

int StreamAbstractionAAMP::GetMaxBWProfile()
{
	return 0;
}

int StreamAbstractionAAMP::getOriginalCurlError(int http_error)
{
	return 0;
}

void StreamAbstractionAAMP::AbortWaitForAudioTrackCatchup(bool force)
{
}

void StreamAbstractionAAMP::CheckForPlaybackStall(bool fragmentParsed)
{
}

void StreamAbstractionAAMP::CheckForProfileChange(void)
{
}

void StreamAbstractionAAMP::GetDesiredProfileOnBuffer(int currProfileIndex, int &newProfileIndex)
{
}

void StreamAbstractionAAMP::GetDesiredProfileOnSteadyState(int currProfileIndex, int &newProfileIndex, long nwBandwidth)
{
}

void StreamAbstractionAAMP::ReassessAndResumeAudioTrack(bool abort)
{
}
bool StreamAbstractionAAMP::IsStreamerAtLivePoint(double seekPosition)
{
	return false;
}

void StreamAbstractionAAMP::SetIsAtLivePoint(bool isAtLivePoint)
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		g_mockStreamAbstractionAAMP->SetIsAtLivePoint(isAtLivePoint);
	}
}

CachedFragment* MediaTrack::GetFetchBuffer(bool initialize)
{
	if (g_mockMediaTrack != nullptr)
	{
		return g_mockMediaTrack->GetFetchBuffer(initialize);
	}
	else
	{
		return NULL;
	}
}

void MediaTrack::UpdateTSAfterFetch()
{
	if(g_mockMediaTrack != nullptr)
	{
		g_mockMediaTrack->UpdateTSAfterFetch();
	}
}

void StreamAbstractionAAMP::UpdateRampUpOrDownProfileReason(void)
{
}

void MediaTrack::WaitForCachedAudioFragmentAvailable()
{
}

void MediaTrack::LoadNewAudio(bool)
{
}

void MediaTrack::AbortWaitForCachedFragmentInjected()
{
}

double StreamAbstractionAAMP::GetBufferValue(MediaTrack *track)
{
	return 0;
}
void MediaTrack::SetCachedFragmentSize(size_t size)
{
	if (size > 0 && size <= MAX_CACHED_FRAGMENTS_PER_TRACK)
	{
		mCachedFragmentSize = size;
	}
}
void StreamAbstractionAAMP::UpdateStreamInfoBitrateData(int profileIndex, StreamInfo &cacheFragStreamInfo)
{
}

void StreamAbstractionAAMP::SetVideoPlaybackRate(float rate)
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		g_mockStreamAbstractionAAMP->SetVideoPlaybackRate(rate);
	}
}
void StreamAbstractionAAMP::InitializeMediaProcessor(bool passThroughMode)
{
}

void StreamAbstractionAAMP::UpdateIframeTracks()
{
}

void StreamAbstractionAAMP::ResumeTrackDownloadsHandler()
{
}

void StreamAbstractionAAMP::StopTrackDownloadsHandler()
{
}

void StreamAbstractionAAMP::GetPlayerPositionsHandler(long long& getPositionMS, double& seekPositionSeconds)
{
}

void StreamAbstractionAAMP::SendVTTCueDataHandler(VTTCue* cueData)
{
}

void MediaTrack::ClearMediaHeaderDuration(CachedFragment* cachedFragment)
{
}

void MediaTrack::ResetTrickModePtsRestamping()
{
}

void StreamAbstractionAAMP::ReinitializeInjection(double rate)
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		g_mockStreamAbstractionAAMP->ReinitializeInjection(rate);
	}
}

void MediaTrack::NotifyCachedSubtitleFragmentAvailable()
{
}

void MediaTrack::LoadNewSubtitle(bool initialize)
{
}

void MediaTrack::OffsetTrackParams(double offset, double seekPos, int trackType)
{
}

void MediaTrack::NotifyCachedAudioFragmentAvailable()
{
}

bool MediaTrack::IsFragmentCacheFull()
{
	if (g_mockMediaTrack != nullptr)
	{
		return g_mockMediaTrack->IsFragmentCacheFull();
	}
	return false;
}

void MediaTrack::UpdateInjectedDuration(double duration)
{
}

void MediaTrack::FlushFetchedFragments()
{
}

std::unique_ptr<SubtitleParser> StreamAbstractionAAMP::RegisterSubtitleParser_CB(std::string mimeType, bool isExpectedMimeType)
{
	return nullptr;
}

std::unique_ptr<SubtitleParser> StreamAbstractionAAMP::RegisterSubtitleParser_CB(SubtitleMimeType mimeType, bool isExpectedMimeType)
{
	return nullptr;
}

bool StreamAbstractionAAMP::IsCurrentProfileLowest()
{
	if (g_mockStreamAbstractionAAMP != nullptr)
	{
		return g_mockStreamAbstractionAAMP->IsCurrentProfileLowest();
	}
	else
	{
		return false;
	}
}