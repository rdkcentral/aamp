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
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cerrno>
#include <algorithm>
#include <atomic>
#include <vector>
#include <utility>
#include <unistd.h>
#include <sys/stat.h>

namespace
{
	// [MEMDBG] Before/after buffer dumps written when RestampPts modifies bytes other than TFDT PTS fields.
	// Location: corruptedSegmentDumpLocation config (default DEFAULT_CORRUPTED_SEGMENT_DUMP_LOCATION).
	const char *const kRestampDumpFallbackDir = "/tmp";
	constexpr unsigned int kMaxRestampDumps = 20; // cap the number of dump pairs to protect storage space
	std::atomic<unsigned int> gRestampDumpCount{0};

	/** Create dir and any missing parents (like mkdir -p). */
	bool EnsureDumpDirectory(const std::string &dir)
	{
		size_t pos = 0;
		while (pos != std::string::npos)
		{
			pos = dir.find('/', pos + 1);
			const std::string path = dir.substr(0, pos);
			if (path.empty())
			{
				continue;
			}
			if (mkdir(path.c_str(), 0755) != 0 && errno != EEXIST)
			{
				AAMPLOG_WARN("[MEMDBG] RestampPts dump: mkdir(%s) failed errno[%d] %s", path.c_str(), errno, strerror(errno));
				return false;
			}
		}
		return true;
	}

	std::string GetRestampDumpDirectory(const std::string &configuredDir)
	{
		std::string dir = configuredDir.empty() ? std::string(kRestampDumpFallbackDir) : configuredDir;
		while (dir.size() > 1 && dir.back() == '/')
		{
			dir.pop_back();
		}
		return dir;
	}

	bool DumpRestampBuffer(const std::string &path, const uint8_t *data, size_t len)
	{
		FILE *fp = fopen(path.c_str(), "wb");
		if (fp == nullptr)
		{
			AAMPLOG_WARN("[MEMDBG] RestampPts dump: fopen(%s) failed errno[%d] %s", path.c_str(), errno, strerror(errno));
			return false;
		}
		const size_t written = (len > 0) ? fwrite(data, 1, len, fp) : 0;
		fclose(fp);
		if (written != len)
		{
			AAMPLOG_WARN("[MEMDBG] RestampPts dump: wrote %zu of %zu bytes to %s", written, len, path.c_str());
			return false;
		}
		return true;
	}

	void DumpRestampBuffers(const std::string &configuredDir, const char *trackName, const std::string &fragmentUrl,
							const uint8_t *before, size_t beforeLen, const uint8_t *after, size_t afterLen, size_t fragmentLen)
	{
		const unsigned int dumpIndex = ++gRestampDumpCount;
		if (dumpIndex > kMaxRestampDumps)
		{
			AAMPLOG_WARN("[MEMDBG] [%s] RestampPts dump skipped - limit of %u dumps reached", trackName, kMaxRestampDumps);
			return;
		}
		const std::string dumpDir = GetRestampDumpDirectory(configuredDir);
		if (!EnsureDumpDirectory(dumpDir))
		{
			AAMPLOG_WARN("[MEMDBG] [%s] RestampPts dump skipped - cannot create directory %s", trackName, dumpDir.c_str());
			return;
		}
		char prefix[512];
		snprintf(prefix, sizeof(prefix), "%s/restamp_%s_pid%d_%u_len%zu", dumpDir.c_str(),
				 trackName ? trackName : "unknown", static_cast<int>(getpid()), dumpIndex, fragmentLen);
		const std::string beforePath = std::string(prefix) + "_before.txt";
		const std::string afterPath = std::string(prefix) + "_after.txt";
		const bool okBefore = DumpRestampBuffer(beforePath, before, beforeLen);
		const bool okAfter = DumpRestampBuffer(afterPath, after, afterLen);
		AAMPLOG_WARN("[MEMDBG] [%s] RestampPts dumped buffers (fragment len %zu, dumped before %zu / after %zu bytes incl. unused capacity): %s[%s] %s[%s] url %s",
					 trackName, fragmentLen, beforeLen, afterLen, beforePath.c_str(), okBefore ? "ok" : "FAILED",
					 afterPath.c_str(), okAfter ? "ok" : "FAILED", fragmentUrl.c_str());
	}
}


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
	// [MEMDBG] Snapshot the whole allocation [0, avail) - fragment data plus unused capacity - so that
	// after restamping every byte except the TFDT PTS fields can be verified as unchanged.
	std::vector<uint8_t> dbgBefore;
	if (dbgPtr && dbgAvail > 0)
	{
		dbgBefore.assign(reinterpret_cast<const uint8_t*>(dbgPtr), reinterpret_cast<const uint8_t*>(dbgPtr) + dbgAvail);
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
			// The old allocation may already be freed, so compare is not possible; dump the snapshot and the current contents.
			DumpRestampBuffers(mCorruptedSegmentDumpDir, trackName, fragmentUrl, dbgBefore.data(), dbgBefore.size(),
							   reinterpret_cast<const uint8_t*>(buffer.GetPtr()), buffer.GetPtr() ? buffer.GetAvail() : 0, dbgLen);
		}
		else if (!dbgBefore.empty())
		{
			// Bytes restampPts() is allowed to change: the TFDT baseMediaDecodeTime fields.
			std::vector<std::pair<size_t, size_t>> ptsRanges;
			isoBmffBuffer.getPtsWriteRanges(ptsRanges);
			std::sort(ptsRanges.begin(), ptsRanges.end());

			const uint8_t *after = reinterpret_cast<const uint8_t*>(dbgPtr);
			size_t rangeIdx = 0;
			size_t changedOutside = 0;
			size_t changedInPts = 0;
			size_t firstChanged = SIZE_MAX;
			size_t lastChanged = 0;
			for (size_t i = 0; i < dbgAvail; i++)
			{
				while (rangeIdx < ptsRanges.size() && i >= ptsRanges[rangeIdx].first + ptsRanges[rangeIdx].second)
				{
					rangeIdx++;
				}
				const bool inPtsField = (rangeIdx < ptsRanges.size() && i >= ptsRanges[rangeIdx].first);
				if (dbgBefore[i] != after[i])
				{
					if (inPtsField)
					{
						changedInPts++;
					}
					else
					{
						if (firstChanged == SIZE_MAX)
						{
							firstChanged = i;
						}
						lastChanged = i;
						changedOutside++;
					}
				}
			}

			if (changedOutside > 0)
			{
				AAMPLOG_WARN("[MEMDBG] [%s] RestampPts modified %zu byte(s) OUTSIDE the TFDT PTS fields: first offset[%zu] last offset[%zu] (%s) len[%zu] avail[%zu] ptsFields[%zu] ptsBytesChanged[%zu] buf[%p] url %s",
							trackName, changedOutside, firstChanged, lastChanged,
							(lastChanged >= dbgLen) ? "includes bytes past fragment end" : "within fragment",
							dbgLen, dbgAvail, ptsRanges.size(), changedInPts, dbgPtr, fragmentUrl.c_str());
				DumpRestampBuffers(mCorruptedSegmentDumpDir, trackName, fragmentUrl, dbgBefore.data(), dbgBefore.size(), after, dbgAvail, dbgLen);
			}
			else
			{
				AAMPLOG_WARN("[MEMDBG] [%s] RestampPts buffer verified: only TFDT PTS bytes changed (ptsFields[%zu] ptsBytesChanged[%zu] len[%zu] avail[%zu])",
							trackName, ptsRanges.size(), changedInPts, dbgLen, dbgAvail);
			}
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