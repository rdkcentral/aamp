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
 * @file Mp4DemuxLibraryApiTests.cpp
 * @brief Tests for the standalone mp4demux library API: the log sink
 *        (Mp4DemuxLog.h) and the ownership contract of the returned types
 *        (Mp4DemuxTypes.h).
 */

#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>
#include "MP4Demux.h"
#include "Mp4DemuxTestData.h"

using namespace mp4demux;

namespace
{
struct LogRecord
{
	LogLevel level;
	std::string function;
	int line;
	std::string message;
};

std::vector<LogRecord> gLogRecords;
LogLevel gLogThreshold = LogLevel::Debug;

void RecordLog(LogLevel level, const char* /*file*/, const char* function, int line, const char* message)
{
	gLogRecords.push_back({ level, function ? function : "", line, message ? message : "" });
}

bool LogLevelEnabled(LogLevel level)
{
	return level >= gLogThreshold;
}

/** A single box with the given type, total size and zeroed payload. */
std::shared_ptr<std::vector<uint8_t>> MakeBox(const char (&type)[5], uint32_t size)
{
	auto box = std::make_shared<std::vector<uint8_t>>(size < 8 ? 8 : size, 0);
	(*box)[0] = static_cast<uint8_t>(size >> 24);
	(*box)[1] = static_cast<uint8_t>(size >> 16);
	(*box)[2] = static_cast<uint8_t>(size >> 8);
	(*box)[3] = static_cast<uint8_t>(size);
	for (int i = 0; i < 4; ++i)
	{
		(*box)[4 + i] = static_cast<uint8_t>(type[i]);
	}
	return box;
}

bool HasRecord(LogLevel level, const std::string& text)
{
	for (const auto& record : gLogRecords)
	{
		if (record.level == level && record.message.find(text) != std::string::npos)
		{
			return true;
		}
	}
	return false;
}
} // namespace

class Mp4DemuxLibraryApiTests : public ::testing::Test
{
protected:
	void SetUp() override
	{
		gLogRecords.clear();
		gLogThreshold = LogLevel::Debug;
		SetLogSink(RecordLog, LogLevelEnabled);
	}

	void TearDown() override
	{
		SetLogSink(nullptr);
		gLogRecords.clear();
	}
};

/**
 * A warning raised while parsing reaches the installed sink with its level,
 * source location and formatted text.
 */
TEST_F(Mp4DemuxLibraryApiTests, LogSink_ReceivesFormattedWarningWithLocation)
{
	Mp4Demux demux;
	EXPECT_TRUE(demux.Parse(MakeBox("abcd", 8)));

	const LogRecord* warning = nullptr;
	for (const auto& record : gLogRecords)
	{
		if (record.level == LogLevel::Warn && record.message.find("Skipping unknown box type: abcd") != std::string::npos)
		{
			warning = &record;
		}
	}
	ASSERT_NE(warning, nullptr);
	EXPECT_FALSE(warning->function.empty());
	EXPECT_GT(warning->line, 0);
}

/**
 * A parse failure is reported at error level.
 */
TEST_F(Mp4DemuxLibraryApiTests, LogSink_ReceivesParseErrorAtErrorLevel)
{
	Mp4Demux demux;
	EXPECT_FALSE(demux.Parse(MakeBox("abcd", 4))); // box size < 8
	EXPECT_EQ(demux.GetLastError(), MP4_PARSE_ERROR_INVALID_BOX);
	EXPECT_TRUE(HasRecord(LogLevel::Error, "INVALID_BOX"));
}

/**
 * Levels the sink reports as disabled are not written.
 */
TEST_F(Mp4DemuxLibraryApiTests, LogSink_LevelFilterSuppressesLowerLevels)
{
	gLogThreshold = LogLevel::Error;
	Mp4Demux demux;
	EXPECT_TRUE(demux.Parse(MakeBox("abcd", 8)));
	EXPECT_FALSE(demux.Parse(MakeBox("abcd", 4)));

	ASSERT_FALSE(gLogRecords.empty());
	for (const auto& record : gLogRecords)
	{
		EXPECT_EQ(record.level, LogLevel::Error) << record.message;
	}
}

/**
 * Without a writer the library logs nothing (the default for hosts that do
 * not install a sink).
 */
TEST_F(Mp4DemuxLibraryApiTests, LogSink_NullWriterDisablesLogging)
{
	SetLogSink(nullptr);
	Mp4Demux demux;
	EXPECT_TRUE(demux.Parse(MakeBox("abcd", 8)));
	EXPECT_FALSE(demux.Parse(MakeBox("abcd", 4)));
	EXPECT_TRUE(gLogRecords.empty());
}

/**
 * GetCodecInfo() hands the codec information over: a second call without a
 * new init segment reports Codec::Invalid, which AAMP uses to tell data
 * segments without samples from init segments.
 */
TEST_F(Mp4DemuxLibraryApiTests, GetCodecInfo_TransfersOwnershipAndResetsToInvalid)
{
	Mp4Demux demux;
	ASSERT_TRUE(demux.Parse(std::make_shared<std::vector<uint8_t>>(initSegmentWithAvcC, initSegmentWithAvcC + sizeof(initSegmentWithAvcC))));

	CodecInfo first = demux.GetCodecInfo();
	EXPECT_EQ(first.mCodecFormat, Codec::VideoH264);
	EXPECT_FALSE(first.mCodecData.empty());

	CodecInfo second = demux.GetCodecInfo();
	EXPECT_EQ(second.mCodecFormat, Codec::Invalid);
	EXPECT_TRUE(second.mCodecData.empty());
	EXPECT_FALSE(second.mNaluLengthPrefixed);
	EXPECT_EQ(second.mInfo.video.mWidth, 0);
	EXPECT_EQ(second.mInfo.video.mHeight, 0);
}

/**
 * Samples alias the segment buffer passed to Parse(): the payload is not
 * copied and stays valid after the caller drops its own reference.
 */
TEST_F(Mp4DemuxLibraryApiTests, Samples_AliasSegmentBufferAndKeepItAlive)
{
	Mp4Demux demux;
	auto segment = std::make_shared<std::vector<uint8_t>>(fragmentWithSamples, fragmentWithSamples + sizeof(fragmentWithSamples));
	const uint8_t* begin = segment->data();
	const uint8_t* end = begin + segment->size();
	std::weak_ptr<std::vector<uint8_t>> weakSegment = segment;

	ASSERT_TRUE(demux.Parse(std::move(segment)));
	std::vector<Sample> samples = demux.GetSamples();
	ASSERT_FALSE(samples.empty());
	EXPECT_FALSE(weakSegment.expired()) << "samples keep the segment buffer alive";
	for (const auto& sample : samples)
	{
		EXPECT_GE(sample.mData.get(), begin);
		EXPECT_LE(sample.mData.get() + sample.mDataSize, end);
	}
	samples.clear();
	EXPECT_TRUE(weakSegment.expired()) << "the segment buffer is released with the last sample";
}

/**
 * FourCC() produces the big-endian value used in box headers, and
 * FourCCToString() inverts it.
 */
TEST_F(Mp4DemuxLibraryApiTests, FourCC_RoundTrip)
{
	static_assert(FourCC("moof") == 0x6d6f6f66u, "FourCC is big-endian");
	EXPECT_EQ(FourCCToString(FourCC("mdat")), "mdat");
	EXPECT_EQ(FourCCToString(0x61766331u), "avc1");
}
