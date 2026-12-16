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
 * @file Mp4DemuxFuzz.cpp
 * @brief libFuzzer target for mp4demux::Mp4Demux::Parse()
 *
 * The first input byte picks a split point, and the two parts are parsed as
 * consecutive segments by one demuxer, so state carried between segments
 * (e.g. init segment followed by a fragment) is exercised too.
 */
#include "MP4Demux.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 2)
	{
		return 0;
	}
	const size_t payloadSize = size - 1;
	const size_t split = (static_cast<size_t>(data[0]) * payloadSize) / 255;
	const uint8_t *payload = data + 1;

	mp4demux::Mp4Demux demux;
	for (const auto &part : { std::make_pair(payload, split), std::make_pair(payload + split, payloadSize - split) })
	{
		if (part.second == 0)
		{
			continue;
		}
		auto segment = std::make_shared<std::vector<uint8_t>>(part.first, part.first + part.second);
		if (demux.Parse(std::move(segment)))
		{
			for (const auto &sample : demux.GetSamples())
			{
				// Touch every payload byte so out-of-bounds samples are reported.
				volatile uint8_t sink = 0;
				for (size_t i = 0; i < sample.mDataSize; ++i)
				{
					sink = sink ^ sample.mData.get()[i];
				}
			}
			(void)demux.GetCodecInfo();
			(void)demux.GetProtectionEvents();
		}
	}
	return 0;
}
