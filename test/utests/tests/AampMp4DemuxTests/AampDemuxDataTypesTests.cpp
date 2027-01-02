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
 * @file AampDemuxDataTypesTests.cpp
 * @brief Tests for the conversions between mp4demux library types and the
 *        AAMP / middleware types (AampDemuxDataTypes.h). The conversions run
 *        per init segment or per sample, so they must map every value and
 *        move buffers rather than copy them.
 */

#include <gtest/gtest.h>
#include <memory>
#include <utility>
#include <vector>
#include "AampDemuxDataTypes.h"

/**
 * Every codec the library reports maps to the matching stream output format.
 */
TEST(AampDemuxDataTypesTests, ToGstStreamOutputFormat_MapsEveryCodec)
{
	const std::pair<mp4demux::Codec, GstStreamOutputFormat> cases[] = {
		{ mp4demux::Codec::Invalid, GST_FORMAT_INVALID },
		{ mp4demux::Codec::Unknown, GST_FORMAT_UNKNOWN },
		{ mp4demux::Codec::VideoH264, GST_FORMAT_VIDEO_ES_H264 },
		{ mp4demux::Codec::VideoHevc, GST_FORMAT_VIDEO_ES_HEVC },
		{ mp4demux::Codec::AudioAacRaw, GST_FORMAT_AUDIO_ES_AAC_RAW },
		{ mp4demux::Codec::AudioAc3, GST_FORMAT_AUDIO_ES_AC3 },
		{ mp4demux::Codec::AudioEc3, GST_FORMAT_AUDIO_ES_EC3 },
		{ mp4demux::Codec::AudioAc4, GST_FORMAT_AUDIO_ES_AC4 },
		{ mp4demux::Codec::SubtitleTtml, GST_FORMAT_SUBTITLE_TTML },
		{ mp4demux::Codec::SubtitleWebVtt, GST_FORMAT_SUBTITLE_WEBVTT },
	};
	for (const auto& c : cases)
	{
		EXPECT_EQ(ToGstStreamOutputFormat(c.first), c.second) << static_cast<int>(c.first);
	}
}

/**
 * Every cipher the library reports maps to the matching middleware cipher.
 */
TEST(AampDemuxDataTypesTests, ToCipherType_MapsEveryCipher)
{
	EXPECT_EQ(ToCipherType(mp4demux::Cipher::None), CIPHER_TYPE_NONE);
	EXPECT_EQ(ToCipherType(mp4demux::Cipher::Cenc), CIPHER_TYPE_CENC);
	EXPECT_EQ(ToCipherType(mp4demux::Cipher::Cbcs), CIPHER_TYPE_CBCS);
	EXPECT_EQ(ToCipherType(mp4demux::Cipher::Cbc1), CIPHER_TYPE_CBC1);
	EXPECT_EQ(ToCipherType(mp4demux::Cipher::Cens), CIPHER_TYPE_CENS);
}

/**
 * Video codec information keeps its format, flags and dimensions, and the
 * codec data buffer is moved (same storage), not copied.
 */
TEST(AampDemuxDataTypesTests, ToMediaCodecInfo_Video_MapsFieldsAndMovesCodecData)
{
	mp4demux::CodecInfo in(mp4demux::Codec::VideoHevc);
	in.mCodecData = { 0x01, 0x02, 0x03 };
	in.mIsEncrypted = true;
	in.mNaluLengthPrefixed = true;
	in.mInfo.video.mWidth = 1920;
	in.mInfo.video.mHeight = 1080;
	const uint8_t* codecData = in.mCodecData.data();

	MediaCodecInfo out = ToMediaCodecInfo(std::move(in));

	EXPECT_EQ(out.mCodecFormat, GST_FORMAT_VIDEO_ES_HEVC);
	EXPECT_TRUE(out.mIsEncrypted);
	EXPECT_TRUE(out.mNaluLengthPrefixed);
	EXPECT_EQ(out.mInfo.video.mWidth, 1920);
	EXPECT_EQ(out.mInfo.video.mHeight, 1080);
	EXPECT_EQ(out.mInfo.video.mFrameRateNumerator, 0u);
	EXPECT_EQ(out.mInfo.video.mFrameRateDenominator, 0u);
	ASSERT_EQ(out.mCodecData.size(), 3u);
	EXPECT_EQ(out.mCodecData.data(), codecData);
}

/**
 * Audio codec information keeps channel count and sample rate.
 */
TEST(AampDemuxDataTypesTests, ToMediaCodecInfo_Audio_MapsChannelsAndRate)
{
	mp4demux::CodecInfo in(mp4demux::Codec::AudioEc3);
	in.mInfo.audio.mChannelCount = 6;
	in.mInfo.audio.mSampleRate = 48000;

	MediaCodecInfo out = ToMediaCodecInfo(std::move(in));

	EXPECT_EQ(out.mCodecFormat, GST_FORMAT_AUDIO_ES_EC3);
	EXPECT_FALSE(out.mIsEncrypted);
	EXPECT_FALSE(out.mNaluLengthPrefixed);
	EXPECT_EQ(out.mInfo.audio.mChannelCount, 6);
	EXPECT_EQ(out.mInfo.audio.mSampleRate, 48000);
}

/**
 * Protection events keep system ID and pssh box, moving the pssh buffer.
 */
TEST(AampDemuxDataTypesTests, ToMediaProtectionInfo_MovesEveryEvent)
{
	std::vector<mp4demux::ProtectionInfo> in;
	in.emplace_back("edef8ba9-79d6-4ace-a3c8-27dcd51d21ed", std::vector<uint8_t>{ 0x00, 0x00, 0x00, 0x20 });
	in.emplace_back("9a04f079-9840-4286-ab92-e65be0885f95", std::vector<uint8_t>{ 0x00, 0x00, 0x00, 0x30 });
	const uint8_t* firstPssh = in[0].pssh.data();

	std::vector<MediaProtectionInfo> out = ToMediaProtectionInfo(std::move(in));

	ASSERT_EQ(out.size(), 2u);
	EXPECT_EQ(out[0].systemID, "edef8ba9-79d6-4ace-a3c8-27dcd51d21ed");
	EXPECT_EQ(out[1].systemID, "9a04f079-9840-4286-ab92-e65be0885f95");
	EXPECT_EQ(out[0].pssh.data(), firstPssh);
	EXPECT_EQ(out[1].pssh, (std::vector<uint8_t>{ 0x00, 0x00, 0x00, 0x30 }));
}

/**
 * Sample DRM metadata keeps every field; key ID, IV and subsample buffers are
 * moved, so the per-sample conversion allocates nothing.
 */
TEST(AampDemuxDataTypesTests, ToMediaDrmMetadata_MapsFieldsAndMovesBuffers)
{
	mp4demux::DrmMetadata in;
	in.mIsEncrypted = true;
	in.mKeyId.assign(16, 0xAB);
	in.mIV.assign(16, 0xCD);
	in.mCipher = mp4demux::Cipher::Cbcs;
	in.mSubSamples.assign(12, 0xEF);
	in.mNumSubSamples = 2;
	in.mCryptByteBlock = 1;
	in.mSkipByteBlock = 9;
	const uint8_t* keyId = in.mKeyId.data();
	const uint8_t* iv = in.mIV.data();
	const uint8_t* subSamples = in.mSubSamples.data();

	MediaDrmMetadata out = ToMediaDrmMetadata(std::move(in));

	EXPECT_TRUE(out.mIsEncrypted);
	EXPECT_EQ(out.mCipher, CIPHER_TYPE_CBCS);
	EXPECT_EQ(out.mNumSubSamples, 2);
	EXPECT_EQ(out.mCryptByteBlock, 1);
	EXPECT_EQ(out.mSkipByteBlock, 9);
	EXPECT_EQ(out.mKeyId.data(), keyId);
	EXPECT_EQ(out.mIV.data(), iv);
	EXPECT_EQ(out.mSubSamples.data(), subSamples);
	EXPECT_EQ(out.mKeyId.size(), 16u);
	EXPECT_EQ(out.mSubSamples.size(), 12u);
}

/**
 * Wrapping a demuxed sample in an AampMediaSample keeps the payload pointer
 * (no copy), the timing and the DRM metadata, and starts with no display
 * offset.
 */
TEST(AampDemuxDataTypesTests, AampMediaSample_FromDemuxedSample_KeepsPayloadWithoutCopy)
{
	auto segment = std::make_shared<std::vector<uint8_t>>(64, 0x5A);
	mp4demux::Sample in;
	in.mData = std::shared_ptr<const uint8_t>(segment, segment->data() + 8);
	in.mDataSize = 32;
	in.mPts = 1.5;
	in.mDts = 1.25;
	in.mDuration = 0.04;
	in.mIsKeyFrame = true;
	in.mDrmMetadata.mIsEncrypted = true;
	in.mDrmMetadata.mKeyId.assign(16, 0x11);

	AampMediaSample out(std::move(in));

	EXPECT_EQ(out.mData.get(), segment->data() + 8);
	EXPECT_EQ(out.mDataSize, 32u);
	EXPECT_DOUBLE_EQ(out.mPts, 1.5);
	EXPECT_DOUBLE_EQ(out.mDts, 1.25);
	EXPECT_DOUBLE_EQ(out.mDuration, 0.04);
	EXPECT_TRUE(out.mIsKeyFrame);
	EXPECT_TRUE(out.mDrmMetadata.mIsEncrypted);
	EXPECT_EQ(out.mDrmMetadata.mKeyId.size(), 16u);
	EXPECT_EQ(out.mDisplayOffsetMs, 0);
}
