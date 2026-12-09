/*
 * If not stated otherwise in this file or this component's LICENSE file the
 * following copyright and licenses apply:
 *
 * Copyright 2024 RDK Management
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

/* AAMP config header file is needed for the log level configuration.
 * It also includes AAMP log manager header file. */
#include "AampConfig.h"
#include "isobmffbuffer.h"
#include "isobmffhelper.h"

#include <cinttypes>
#include <cstring>
#include <algorithm>


bool IsoBmffHelper::ConvertToKeyFrame(AampGrowableBuffer &buffer)
{
	AAMPLOG_TRACE("Function called with len = %zu", buffer.GetLen());

	bool retval{true};
	IsoBmffBuffer isoBmffBuffer{};

	isoBmffBuffer.setBuffer(reinterpret_cast<uint8_t*>(buffer.GetPtr()), buffer.GetLen() );

	if(isoBmffBuffer.parseBuffer())
	{
		isoBmffBuffer.truncate();
		buffer.SetLen(isoBmffBuffer.getSize());
		buffer.ShrinkToFit(); // Try to release excess capacity so avail matches len (helps avoid downstream code assuming capacity==size).
	}
	else
	{
		retval = false;
	}

	return retval;
}

bool IsoBmffHelper::RestampPts(AampGrowableBuffer &buffer, int64_t ptsOffset, std::string const &fragmentUrl, const char* trackName, uint32_t timeScale)
{
	bool retval{false};
	IsoBmffBuffer isoBmffBuffer{};

	// [MEMDBG] Snapshot buffer state so changes made during restamp can be detected.
	char *const dbgPtr = buffer.GetPtr();
	const size_t dbgLen = buffer.GetLen();
	const size_t dbgAvail = buffer.GetAvail();
	AAMPLOG_WARN("[MEMDBG] [%s] RestampPts enter buf[%p] len[%zu] avail[%zu] ptsOffset[%" PRId64 "] timeScale[%u]",
				 trackName, dbgPtr, dbgLen, dbgAvail, ptsOffset, timeScale);
	if (dbgPtr == nullptr || dbgLen == 0)
	{
		AAMPLOG_WARN("[MEMDBG] [%s] RestampPts called with empty buffer ptr[%p] len[%zu] url %s",
					trackName, dbgPtr, dbgLen, fragmentUrl.c_str());
	}
	if (dbgLen > dbgAvail)
	{
		AAMPLOG_WARN("[MEMDBG] [%s] RestampPts buffer len[%zu] > avail[%zu] - AampGrowableBuffer already corrupt",
					trackName, dbgLen, dbgAvail);
	}
	// Bytes between len and avail are allocated but unused; any change to them means an overrun past len.
	constexpr size_t kGuardBytes = 64;
	size_t guardLen = 0;
	uint8_t guardCopy[kGuardBytes];
	if (dbgPtr && dbgAvail > dbgLen)
	{
		guardLen = std::min(kGuardBytes, dbgAvail - dbgLen);
		memcpy(guardCopy, dbgPtr + dbgLen, guardLen);
	}

	isoBmffBuffer.setBuffer(reinterpret_cast<uint8_t*>(buffer.GetPtr()), buffer.GetLen() );

	if (!isoBmffBuffer.parseBuffer())
	{
		AAMPLOG_WARN("Failed to parse buffer");
		AAMPLOG_WARN("[MEMDBG] [%s] RestampPts parse failed buf[%p] len[%zu] url %s", trackName, dbgPtr, dbgLen, fragmentUrl.c_str());
	}
	else
	{
		uint32_t chunkOffset = 0;
		uint32_t chunkSize = 0;
		std::string chunkType;
		if (isoBmffBuffer.getChunkedfBoxMetaData(chunkOffset, chunkType, chunkSize))
		{
			AAMPLOG_WARN("[MEMDBG] [%s] RestampPts fragment has incomplete box[%s] offset[%u] size[%u] len[%zu] boxes[%zu] url %s",
						 trackName, chunkType.c_str(), chunkOffset, chunkSize, dbgLen, isoBmffBuffer.getParsedBoxesSize(), fragmentUrl.c_str());
		}
		const bool restampOk = isoBmffBuffer.restampPts(ptsOffset);
		if (buffer.GetPtr() != dbgPtr || buffer.GetLen() != dbgLen || buffer.GetAvail() != dbgAvail)
		{
			AAMPLOG_WARN("[MEMDBG] [%s] RestampPts buffer changed during restamp: ptr %p->%p len %zu->%zu avail %zu->%zu (concurrent access?)",
						trackName, dbgPtr, buffer.GetPtr(), dbgLen, buffer.GetLen(), dbgAvail, buffer.GetAvail());
		}
		else if (guardLen && memcmp(guardCopy, dbgPtr + dbgLen, guardLen) != 0)
		{
			AAMPLOG_WARN("[MEMDBG] [%s] RestampPts wrote past end of fragment (bytes after len[%zu] modified) buf[%p] url %s",
						trackName, dbgLen, dbgPtr, fragmentUrl.c_str());
		}
		if (!restampOk)
		{
			AAMPLOG_WARN("[MEMDBG] [%s] RestampPts restampPts() rejected fragment buf[%p] len[%zu] url %s",
						trackName, dbgPtr, dbgLen, fragmentUrl.c_str());
			return false;
		}
		// NOTE: This log line is used by the pts_restamp_check.py test tool,
		// and may be used by other tests for validation purposes (e.g. L2 tests).
		// Please check restamping tests and tools before modifying this log line.
		AAMPLOG_INFO("[%s] timeScale %u before %" PRIu64 " after %" PRIu64 " duration %" PRIu64 " %s",
					 trackName, timeScale, isoBmffBuffer.beforePTS, isoBmffBuffer.afterPTS,
					 isoBmffBuffer.getSegmentDuration(), fragmentUrl.c_str());
		retval = true;
	}

	return retval;
}

bool IsoBmffHelper::SetTimescale(AampGrowableBuffer &buffer, uint32_t timeScale)
{
	bool retval{false};
	IsoBmffBuffer isoBmffBuffer{};

	isoBmffBuffer.setBuffer(reinterpret_cast<uint8_t *>(buffer.GetPtr()), buffer.GetLen());

	if (!isoBmffBuffer.parseBuffer())
	{
		AAMPLOG_WARN("Failed to parse buffer");
	}
	else
	{
		retval = isoBmffBuffer.setTrickmodeTimescale(timeScale);
	}

	return retval;
}

bool IsoBmffHelper::SetPtsAndDuration(AampGrowableBuffer &buffer, uint64_t pts, uint64_t duration)
{
	bool retval{false};
	IsoBmffBuffer isoBmffBuffer{};

	isoBmffBuffer.setBuffer(reinterpret_cast<uint8_t *>(buffer.GetPtr()), buffer.GetLen());

	if (!isoBmffBuffer.parseBuffer())
	{
		AAMPLOG_WARN("Failed to parse buffer");
	}
	else
	{
		isoBmffBuffer.setPtsAndDuration(pts, duration);
		retval = true;
	}

	return retval;
}

bool IsoBmffHelper::ClearMediaHeaderDuration(AampGrowableBuffer &buffer)
{
	bool retval{false};
	IsoBmffBuffer isoBmffBuffer{};

	isoBmffBuffer.setBuffer(reinterpret_cast<uint8_t *>(buffer.GetPtr()), buffer.GetLen());

	if (!isoBmffBuffer.parseBuffer())
	{
		AAMPLOG_WARN("Failed to parse buffer");
	}
	else if (!isoBmffBuffer.isInitSegment())
	{
		AAMPLOG_DEBUG("Buffer is not an initialization segment");
	}
	else
	{
		retval = isoBmffBuffer.setMediaHeaderDuration(0);
	}

	return retval;
}