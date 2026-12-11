/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2025 RDK Management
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

#ifndef __AAMP_DEMUX_DATA_TYPES_H__
#define __AAMP_DEMUX_DATA_TYPES_H__

#include <vector>
#include <cstdint>
#include <memory>
#include <utility>
#include "DemuxDataTypes.h" // for MediaCodecInfo, MediaProtectionInfo, MediaDrmMetadata
#include "Mp4DemuxTypes.h"  // for mp4demux::Sample, CodecInfo, ProtectionInfo

/**
 * @struct AampMediaSample
 * @brief Media sample structure.
 *
 * An mp4demux::Sample plus the AAMP-specific display offset. mData is a
 * shared_ptr<const uint8_t> built with the aliasing constructor so that it
 * points at the raw sample bytes inside the owning segment buffer while the
 * segment buffer's reference count keeps that storage alive. mDataSize gives
 * the byte count of the payload.
 *
 * AampMediaSample is the demuxer-domain sample; MediaSample
 * (middleware/MediaSample.h) is the sink-domain sample.  Both now hold
 * shared_ptr<const uint8_t>, so AAMPGstPlayer::SendSample bridges between
 * them without any const_pointer_cast.
 */
struct AampMediaSample : mp4demux::Sample
{
	int64_t mDisplayOffsetMs{0};             /**< Display timing offset in milliseconds. Set by AampMp4Demuxer when PTS restamping is enabled; 0 otherwise. Used by AampRialtoPlayer for subtitle presentation timing. */

	AampMediaSample() = default;
	/** @brief Wraps a demuxed sample; moves only, the payload is not copied */
	AampMediaSample(mp4demux::Sample&& sample) : mp4demux::Sample(std::move(sample)) {}

	// Move constructor and move assignment (allow efficient transfers)
	AampMediaSample(AampMediaSample&&) = default;
	AampMediaSample& operator=(AampMediaSample&&) = default;

	// Delete copy constructor and copy assignment to prevent accidental copies
	AampMediaSample(const AampMediaSample&) = delete;
	AampMediaSample& operator=(const AampMediaSample&) = delete;
};

/**
 * @brief Map an mp4demux cipher to the middleware cipher type
 */
inline CipherType ToCipherType(mp4demux::Cipher cipher)
{
	switch (cipher)
	{
		case mp4demux::Cipher::Cenc: return CIPHER_TYPE_CENC;
		case mp4demux::Cipher::Cbcs: return CIPHER_TYPE_CBCS;
		case mp4demux::Cipher::Cbc1: return CIPHER_TYPE_CBC1;
		case mp4demux::Cipher::Cens: return CIPHER_TYPE_CENS;
		case mp4demux::Cipher::None: break;
	}
	return CIPHER_TYPE_NONE;
}

/**
 * @brief Map an mp4demux codec to the middleware stream output format
 */
inline GstStreamOutputFormat ToGstStreamOutputFormat(mp4demux::Codec codec)
{
	switch (codec)
	{
		case mp4demux::Codec::VideoH264: return GST_FORMAT_VIDEO_ES_H264;
		case mp4demux::Codec::VideoHevc: return GST_FORMAT_VIDEO_ES_HEVC;
		case mp4demux::Codec::AudioAacRaw: return GST_FORMAT_AUDIO_ES_AAC_RAW;
		case mp4demux::Codec::AudioAc3: return GST_FORMAT_AUDIO_ES_AC3;
		case mp4demux::Codec::AudioEc3: return GST_FORMAT_AUDIO_ES_EC3;
		case mp4demux::Codec::AudioAc4: return GST_FORMAT_AUDIO_ES_AC4;
		case mp4demux::Codec::SubtitleTtml: return GST_FORMAT_SUBTITLE_TTML;
		case mp4demux::Codec::SubtitleWebVtt: return GST_FORMAT_SUBTITLE_WEBVTT;
		case mp4demux::Codec::Unknown: return GST_FORMAT_UNKNOWN;
		case mp4demux::Codec::Invalid: break;
	}
	return GST_FORMAT_INVALID;
}

/**
 * @brief Convert demuxed codec information to the middleware type (moves the codec data)
 */
inline MediaCodecInfo ToMediaCodecInfo(mp4demux::CodecInfo&& info)
{
	MediaCodecInfo out(ToGstStreamOutputFormat(info.mCodecFormat));
	out.mCodecData = std::move(info.mCodecData);
	out.mIsEncrypted = info.mIsEncrypted;
	out.mNaluLengthPrefixed = info.mNaluLengthPrefixed;
	switch (info.mCodecFormat)
	{
		case mp4demux::Codec::VideoH264:
		case mp4demux::Codec::VideoHevc:
			out.mInfo.video.mWidth = info.mInfo.video.mWidth;
			out.mInfo.video.mHeight = info.mInfo.video.mHeight;
			out.mInfo.video.mFrameRateNumerator = 0;
			out.mInfo.video.mFrameRateDenominator = 0;
			break;
		case mp4demux::Codec::AudioAacRaw:
		case mp4demux::Codec::AudioAc3:
		case mp4demux::Codec::AudioEc3:
		case mp4demux::Codec::AudioAc4:
			out.mInfo.audio.mChannelCount = info.mInfo.audio.mChannelCount;
			out.mInfo.audio.mSampleRate = info.mInfo.audio.mSampleRate;
			break;
		case mp4demux::Codec::Invalid:
		case mp4demux::Codec::Unknown:
		case mp4demux::Codec::SubtitleTtml:
		case mp4demux::Codec::SubtitleWebVtt:
			break;
	}
	return out;
}

/**
 * @brief Convert demuxed protection events to the middleware type (moves the data)
 */
inline std::vector<MediaProtectionInfo> ToMediaProtectionInfo(std::vector<mp4demux::ProtectionInfo>&& events)
{
	std::vector<MediaProtectionInfo> out;
	out.reserve(events.size());
	for (auto& event : events)
	{
		out.emplace_back(std::move(event.systemID), std::move(event.pssh));
	}
	return out;
}

/**
 * @brief Convert sample DRM metadata to the middleware type (moves the key ID, IV and subsample data)
 */
inline MediaDrmMetadata ToMediaDrmMetadata(mp4demux::DrmMetadata&& drm)
{
	MediaDrmMetadata out;
	out.mIsEncrypted = drm.mIsEncrypted;
	out.mKeyId = std::move(drm.mKeyId);
	out.mIV = std::move(drm.mIV);
	out.mCipher = ToCipherType(drm.mCipher);
	out.mSubSamples = std::move(drm.mSubSamples);
	out.mNumSubSamples = drm.mNumSubSamples;
	out.mCryptByteBlock = drm.mCryptByteBlock;
	out.mSkipByteBlock = drm.mSkipByteBlock;
	return out;
}

#endif /* __AAMP_DEMUX_DATA_TYPES_H__ */
