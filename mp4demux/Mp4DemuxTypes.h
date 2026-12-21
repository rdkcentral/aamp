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
 * @file Mp4DemuxTypes.h
 * @brief Data types produced by the mp4demux library
 *
 * Self-contained (C++ standard library only) so the library can be used
 * without libaamp, middleware-player-interface or GStreamer. All types are
 * move-only; sample payloads are zero-copy (see Sample::mData).
 */
#ifndef MP4DEMUX_TYPES_H
#define MP4DEMUX_TYPES_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mp4demux
{

/**
 * @brief Codec of a track, from its sample entry or codec configuration box
 */
enum class Codec
{
	Invalid,        /**< No codec information parsed yet */
	Unknown,        /**< Codec configuration box with an unsupported FourCC */
	VideoH264,      /**< 'avcC' */
	VideoHevc,      /**< 'hvcC' */
	AudioAacRaw,    /**< 'esds' (raw AAC, AudioSpecificConfig in mCodecData) */
	AudioAc3,       /**< 'dac3' */
	AudioEc3,       /**< 'dec3' */
	AudioAc4,       /**< 'dac4' */
	SubtitleTtml,   /**< 'stpp' */
	SubtitleWebVtt  /**< 'wvtt' */
};

/**
 * @brief Common Encryption scheme (ISO/IEC 23001-7)
 */
enum class Cipher
{
	None,
	Cenc,
	Cbcs,
	Cbc1,
	Cens
};

/**
 * @brief Protection system specific header ('pssh') found in the stream
 */
struct ProtectionInfo
{
	std::string systemID;      /**< Formatted UUID, e.g. "edef8ba9-79d6-4ace-a3c8-27dcd51d21ed" */
	std::vector<uint8_t> pssh; /**< The complete 'pssh' box, including its size and type header */

	ProtectionInfo() = default;
	ProtectionInfo(std::string id, std::vector<uint8_t> data) : systemID(std::move(id)), pssh(std::move(data)) {}
	ProtectionInfo(ProtectionInfo&&) = default;
	ProtectionInfo& operator=(ProtectionInfo&&) = default;
	ProtectionInfo(const ProtectionInfo&) = delete;
	ProtectionInfo& operator=(const ProtectionInfo&) = delete;
};

/**
 * @brief Codec information for a track
 *
 * Moving from a CodecInfo resets the source to its default (Invalid) state,
 * so a demuxer that has handed out its codec information reports Invalid
 * until the next init segment.
 */
struct CodecInfo
{
	Codec mCodecFormat{Codec::Invalid};
	std::vector<uint8_t> mCodecData; /**< Codec private data, e.g. avcC/hvcC payload or AudioSpecificConfig */
	bool mIsEncrypted{false};
	/** True when NAL units are length-prefixed (avcC/hvcC, ISO/IEC 14496-15); false otherwise */
	bool mNaluLengthPrefixed{false};
	union
	{
		struct
		{
			uint16_t mChannelCount;
			uint16_t mSampleRate;
		} audio;
		struct
		{
			uint16_t mWidth;
			uint16_t mHeight;
		} video;
	} mInfo{};

	CodecInfo() = default;
	explicit CodecInfo(Codec codec) : mCodecFormat(codec) {}
	CodecInfo(const CodecInfo&) = delete;
	CodecInfo& operator=(const CodecInfo&) = delete;
	CodecInfo(CodecInfo&& other) noexcept
		: mCodecFormat(std::exchange(other.mCodecFormat, Codec::Invalid))
		, mCodecData(std::exchange(other.mCodecData, {}))
		, mIsEncrypted(std::exchange(other.mIsEncrypted, false))
		, mNaluLengthPrefixed(std::exchange(other.mNaluLengthPrefixed, false))
		, mInfo(std::exchange(other.mInfo, {}))
	{
	}
	CodecInfo& operator=(CodecInfo&& other) noexcept
	{
		if (this != &other)
		{
			mCodecFormat = std::exchange(other.mCodecFormat, Codec::Invalid);
			mCodecData = std::exchange(other.mCodecData, {});
			mIsEncrypted = std::exchange(other.mIsEncrypted, false);
			mNaluLengthPrefixed = std::exchange(other.mNaluLengthPrefixed, false);
			mInfo = std::exchange(other.mInfo, {});
		}
		return *this;
	}
};

/**
 * @brief Encryption metadata of one sample
 */
struct DrmMetadata
{
	bool mIsEncrypted{false};
	std::vector<uint8_t> mKeyId;      /**< 16-byte key ID */
	std::vector<uint8_t> mIV;         /**< 8- or 16-byte initialization vector */
	Cipher mCipher{Cipher::None};
	std::vector<uint8_t> mSubSamples; /**< Subsample entries as in 'senc' (6 bytes each: clear u16, encrypted u32, big-endian) */
	uint16_t mNumSubSamples{0};
	uint8_t mCryptByteBlock{0};       /**< Pattern encryption (cbcs) */
	uint8_t mSkipByteBlock{0};        /**< Pattern encryption (cbcs) */

	DrmMetadata() = default;
	DrmMetadata(DrmMetadata&&) = default;
	DrmMetadata& operator=(DrmMetadata&&) = default;
	DrmMetadata(const DrmMetadata&) = delete;
	DrmMetadata& operator=(const DrmMetadata&) = delete;
};

/**
 * @brief One media sample (access unit)
 *
 * mData is a shared_ptr<const uint8_t> built with the aliasing constructor:
 * it points at the sample bytes inside the segment buffer passed to
 * Mp4Demux::Parse() and shares that buffer's ownership, so the payload is
 * never copied and stays valid for as long as the sample (or a copy of
 * mData) exists.
 */
struct Sample
{
	std::shared_ptr<const uint8_t> mData{}; /**< Payload, aliasing the segment buffer */
	size_t mDataSize{0};                    /**< Payload size in bytes */
	double mPts{0.0};                       /**< Presentation timestamp in seconds */
	double mDts{0.0};                       /**< Decode timestamp in seconds */
	double mDuration{0.0};                  /**< Duration in seconds */
	bool mIsKeyFrame{false};                /**< Sync sample */
	DrmMetadata mDrmMetadata{};             /**< Encryption metadata; mIsEncrypted is false for clear samples */

	Sample() = default;
	Sample(Sample&&) = default;
	Sample& operator=(Sample&&) = default;
	Sample(const Sample&) = delete;
	Sample& operator=(const Sample&) = delete;
};

} // namespace mp4demux

#endif /* MP4DEMUX_TYPES_H */
