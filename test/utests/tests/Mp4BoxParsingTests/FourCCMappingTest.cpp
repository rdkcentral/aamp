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

#include <gtest/gtest.h>
#include <vector>
#include <utility>
#include "MP4Demux.h"

using namespace mp4demux;

class FourCCMappingTest : public ::testing::Test
{
	void SetUp() override
	{
		// Setup code if needed
	}

	void TearDown() override
	{
		// Teardown code if needed
	}
};

TEST_F(FourCCMappingTest, TestCodecMappings)
{
	std::vector< std::pair<uint32_t, Codec> > testCases = {
		{ FourCC("avcC"), Codec::VideoH264 },
		{ FourCC("hvcC"), Codec::VideoHevc },
		{ FourCC("esds"), Codec::AudioAacRaw },
		{ FourCC("dac3"), Codec::AudioAc3 },
		{ FourCC("dec3"), Codec::AudioEc3 },
		{ FourCC("dac4"), Codec::AudioAc4},
		{ FourCC("xvid"), Codec::Unknown } // Unknown FourCC
	};

	for (const auto& testCase : testCases)
	{
		Codec format = CodecFromFourCC(testCase.first);
		EXPECT_EQ(format, testCase.second) << "Failed for FourCC: " << FourCCToString(testCase.first);
	}
}

TEST_F(FourCCMappingTest, TestCipherTypeMappings)
{
	std::vector< std::pair<uint32_t, Cipher> > testCases = {
		{ FourCC("cenc"), Cipher::Cenc },
		{ FourCC("cbcs"), Cipher::Cbcs },
		{ FourCC("abcd"), Cipher::None } // Unknown FourCC
	};

	for (const auto& testCase : testCases)
	{
		Cipher cipher = CipherFromFourCC(testCase.first);
		EXPECT_EQ(cipher, testCase.second) << "Failed for FourCC: " << FourCCToString(testCase.first);
	}
}
