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
 * @file lstring.cpp
 * @brief Implementation file for lightweight trivially‑copiable string utilities.
 *
 * This file contains the out‑of‑line definition of lstring::atof().  
 * All other lstring methods remain header‑only for performance and inlining.
 *
 * @note atof() is implemented here (instead of in lstring.hpp) to avoid pulling
 *       in heavy dependencies through AampLogManager.h. Including that header
 *       inside lstring.hpp would force every consumer of lstring.hpp
 *       (notably fragmentcollector_hls.h) to indirectly include large modules
 *       such as curl, increasing compile‑time coupling and reducing the
 *       lightweight, reusable nature of the lstring abstraction.
 *
 * @note lstring represents a simple (ptr, length) view similar to
 *       std::basic_string_view from <string_view>.
 */

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include "lstring.hpp"
#include "AampLogManager.h"

/**
 * @brief Converts a character buffer to a floating‑point value with robust,
 *        fault‑tolerant parsing tailored for HLS playlist fields.
 *
 * This function is designed for scenarios where malformed or unexpected input
 * is common (e.g., EXTINF durations in HLS playlists) and strict failure is
 * undesirable. It extracts a best‑effort numeric value while still providing
 * strong diagnostics for debugging malformed playlist data.
 *
 * Compared to std::atof() or std::strtod(), this parser:
 *   - Accepts partial numbers and stops cleanly at the first non‑numeric
 *     character (e.g., "3.25e-5" → 3.25, "12.5abc" → 12.5).
 *   - Rejects malformed formats that may indicate real authoring errors,
 *     such as multiple decimal points ("12.34.56") or a sign with no digits
 *     ("+", "-", "+  ").
 *   - Handles leading whitespace and an optional sign.
 *   - Avoids undefined behavior by safely casting characters before calling
 *     std::isspace() or std::isdigit().
 *   - Logs detailed error messages—including the failure reason, offending
 *     character, and input buffer—without throwing exceptions to the caller.
 *
 * @return The parsed floating‑point value, or a best‑effort approximation if
 *         the input is partially valid.
 */
double lstring::atof() const
{
    try
    {
        if (ptr == nullptr)
            throw std::runtime_error("null pointer input");

        if (len == 0)
            throw std::runtime_error("empty string at index 0");

        size_t i = 0;

        // Skip leading whitespace
        while (i < len && std::isspace(static_cast<unsigned char>(ptr[i])))
            i++;

        // If we reached the end, the string was only whitespace
        if (i >= len)
            throw std::runtime_error("empty string at index 0");

        // Optional sign
        int sign = 1;
        if (ptr[i] == '-' || ptr[i] == '+')
        {
            if (ptr[i] == '-')
                sign = -1;
            i++;
        }

        // First meaningful character must be digit or '.'
        if (i >= len)
        {
            throw std::runtime_error(
                std::string("unexpected end of string while expecting digit or '.' at index ") + std::to_string(i)
            );
        }

        // After optional sign, the first character MUST be digit or '.'
        if (!(std::isdigit(static_cast<unsigned char>(ptr[i])) || ptr[i] == '.'))
        {
            throw std::runtime_error( std::string("unexpected character '") + ptr[i] + "' at index " + std::to_string(i) );
        }

        long long ival = 0;     // integer part
        long long frac = 0;     // fractional part
        long long fracDiv = 1;  // divisor for fractional digits
        bool afterDecimal = false;

        // Main parsing loop
        for (; i < len; i++)
        {
            char c = ptr[i];

            if (c >= '0' && c <= '9')
            {
                if (!afterDecimal)
                    ival = ival * 10 + (c - '0');
                else
                {
                    frac = frac * 10 + (c - '0');
                    fracDiv *= 10;
                }
            }
            else if (c == '.')
            {
                if (afterDecimal)
                {
                    throw std::runtime_error( "multiple decimal points at index " + std::to_string(i) );
                }
                afterDecimal = true;
            }
            else
            {
                // Stop parsing on any non-numeric character
                break;
            }
        }

        double result = (double)ival + (double)frac / (double)fracDiv;
        return sign * result;
    }
    catch (const std::exception& e)
    {
        if (ptr != nullptr && len > 0)
        {
            AAMPLOG_ERR( "exception %s | input: \"%.*s\" len: %zu", e.what(), (int)len, ptr, (size_t)len );
        }
        else
        {
            AAMPLOG_ERR( "unknown exception | len: %zu", (size_t)len );
        }
        return 0.0;
    }
    catch (...)
    {
        if (ptr != nullptr && len > 0)
        {
            AAMPLOG_ERR( "unknown exception | input: \"%.*s\" len: %zu", (int)len, ptr, (size_t)len );
        }
        else
        {
            AAMPLOG_ERR( "unknown exception | len: %zu", (size_t)len );
        }
        return 0.0;
    }
}

namespace
{
	constexpr double VOD_PERIOD_ALIGN_TOLERANCE_SEC = 0.1;

	/** Summary of the segments between two #EXT-X-DISCONTINUITY tags */
	struct VodPeriodInfo
	{
		size_t endLine{0};			/**< Line of the closing discontinuity tag (or line count for the last period) */
		double duration{0.0};		/**< Sum of #EXTINF durations */
		size_t firstInfLine{std::string::npos};	/**< Line of the first #EXTINF */
		size_t firstUriLine{std::string::npos};	/**< Line of the first segment URI */
		double firstDuration{0.0};	/**< Duration of the first segment */
		size_t lastInfLine{std::string::npos};	/**< Line of the last #EXTINF */
		bool scteAfterFirst{false};	/**< An SCTE35 tag follows the first segment, before the second one */
	};

	/** The first segment of period "from" belongs at the end of the earlier period "to" */
	struct VodSegmentMove
	{
		size_t from{0};			/**< Period currently holding the segment */
		size_t to{0};			/**< Period that should hold the segment */
	};

	bool HasTag(const std::string &line, const char *tag)
	{
		return line.rfind(tag, 0) == 0;
	}

	bool IsDiscontinuityTag(const std::string &line)
	{
		return HasTag(line, "#EXT-X-DISCONTINUITY") && !HasTag(line, "#EXT-X-DISCONTINUITY-SEQUENCE");
	}

	std::vector<std::string> SplitPlaylistLines(const std::vector<uint8_t> &playlist)
	{
		std::vector<std::string> lines;
		const std::string text(playlist.begin(), playlist.end());
		size_t start = 0;
		while (start < text.size())
		{
			size_t end = text.find('\n', start);
			if (end == std::string::npos)
			{
				end = text.size();
			}
			lines.emplace_back(text, start, end - start);
			start = end + 1;
		}
		return lines;
	}

	std::vector<VodPeriodInfo> ScanVodPeriods(const std::vector<std::string> &lines)
	{
		std::vector<VodPeriodInfo> periods;
		VodPeriodInfo current;
		for (size_t i = 0; i < lines.size(); i++)
		{
			const std::string &line = lines[i];
			if (IsDiscontinuityTag(line))
			{
				current.endLine = i;
				periods.push_back(current);
				current = VodPeriodInfo();
			}
			else if (HasTag(line, "#EXT-X-SCTE35"))
			{
				if (current.firstInfLine != std::string::npos && current.lastInfLine == current.firstInfLine)
				{
					current.scteAfterFirst = true;
				}
			}
			else if (HasTag(line, "#EXTINF:"))
			{
				const double duration = std::atof(line.c_str() + strlen("#EXTINF:"));
				current.duration += duration;
				size_t uri = i + 1;
				while (uri < lines.size() && (lines[uri].empty() || lines[uri][0] == '#' || lines[uri][0] == '\r'))
				{
					uri++;
				}
				if (uri < lines.size())
				{
					if (current.firstInfLine == std::string::npos)
					{
						current.firstInfLine = i;
						current.firstUriLine = uri;
						current.firstDuration = duration;
					}
					current.lastInfLine = i;
				}
			}
		}
		current.endLine = lines.size();
		periods.push_back(current);
		return periods;
	}

	bool IsVodPlaylist(const std::vector<std::string> &lines)
	{
		return std::any_of(lines.begin(), lines.end(), [](const std::string &line) { return HasTag(line, "#EXT-X-ENDLIST"); });
	}

	/**
	 * @brief After a segment was removed at "from", move the SCTE35 tags that followed it
	 *        (up to the next segment) to directly after the period's #EXT-X-DISCONTINUITY.
	 * @return number of tags moved
	 */
	size_t HoistScteTagsToPeriodStart(std::vector<std::string> &lines, size_t from)
	{
		if (from > lines.size())
		{
			return 0;
		}
		size_t disc = from;
		while (disc > 0 && !IsDiscontinuityTag(lines[disc - 1]))
		{
			disc--;
		}
		if (disc == 0)
		{
			return 0;
		}
		std::vector<std::string> tags;
		size_t i = from;
		while (i < lines.size() && !HasTag(lines[i], "#EXTINF:") && !IsDiscontinuityTag(lines[i]))
		{
			if (HasTag(lines[i], "#EXT-X-SCTE35"))
			{
				tags.push_back(lines[i]);
				lines.erase(lines.begin() + i);
			}
			else
			{
				i++;
			}
		}
		lines.insert(lines.begin() + disc, tags.begin(), tags.end());
		return tags.size();
	}

	/**
	 * @brief Find a segment of "target" that sits in the wrong period, using the
	 *        period durations of "ref".
	 *
	 * Period "from" holds more than the reference by about its first segment, that
	 * segment is followed by an SCTE35 tag, and an earlier period "to" holds the
	 * same amount less.
	 * @return true and the move if one is needed
	 */
	bool FindMisplacedSegment(const std::vector<VodPeriodInfo> &target, const std::vector<VodPeriodInfo> &ref, VodSegmentMove &move)
	{
		const auto matches = [](double surplus, double segDuration) { return std::fabs(surplus - segDuration) <= VOD_PERIOD_ALIGN_TOLERANCE_SEC; };
		for (size_t q = 1; q < target.size(); q++)
		{
			if (target[q].firstInfLine == std::string::npos
				|| !target[q].scteAfterFirst
				|| !matches(target[q].duration - ref[q].duration, target[q].firstDuration))
			{
				continue;
			}
			for (size_t p = q; p-- > 0; )
			{
				if (matches(ref[p].duration - target[p].duration, target[q].firstDuration))
				{
					move = {q, p};
					return true;
				}
			}
		}
		return false;
	}
}

bool RealignVodPeriodSegments(std::vector<uint8_t> &targetPlaylist, const std::vector<uint8_t> &refPlaylist)
{
	std::vector<std::string> targetLines = SplitPlaylistLines(targetPlaylist);
	const std::vector<std::string> refLines = SplitPlaylistLines(refPlaylist);
	if (!IsVodPlaylist(targetLines) || !IsVodPlaylist(refLines))
	{
		return false;
	}
	const std::vector<VodPeriodInfo> refPeriods = ScanVodPeriods(refLines);
	bool modified = false;
	// every pass moves one segment, so the pass count is bounded by the period count
	for (size_t pass = 0; pass < refPeriods.size(); pass++)
	{
		const std::vector<VodPeriodInfo> targetPeriods = ScanVodPeriods(targetLines);
		VodSegmentMove move;
		if (targetPeriods.size() != refPeriods.size()
			|| !FindMisplacedSegment(targetPeriods, refPeriods, move))
		{
			break;
		}
		const VodPeriodInfo &src = targetPeriods[move.from];
		const VodPeriodInfo &dst = targetPeriods[move.to];
		const size_t infLine = src.firstInfLine;
		const size_t uriLine = src.firstUriLine;
		if (infLine > uriLine || uriLine >= targetLines.size() || dst.endLine > infLine)
		{
			break;
		}
		AAMPLOG_WARN("Duration mismatch: period %zu %.3fs vs reference %.3fs, period %zu %.3fs vs reference %.3fs; moving first segment (%.3fs) of period %zu to end of period %zu",
			move.from, src.duration, refPeriods[move.from].duration,
			move.to, dst.duration, refPeriods[move.to].duration,
			src.firstDuration, move.from, move.to);
		const std::vector<std::string> segment(targetLines.begin() + infLine, targetLines.begin() + uriLine + 1);
		targetLines.erase(targetLines.begin() + infLine, targetLines.begin() + uriLine + 1);
		// tags that trailed the removed segment belong right after the period's discontinuity
		const size_t hoisted = HoistScteTagsToPeriodStart(targetLines, infLine);
		if (hoisted)
		{
			AAMPLOG_WARN("Moved %zu SCTE35 tag(s) of period %zu to directly after its discontinuity", hoisted, move.from);
		}
		// the destination precedes the source, so its end line is unaffected by the edits above
		targetLines.insert(targetLines.begin() + dst.endLine, segment.begin(), segment.end());
		modified = true;
	}
	if (modified)
	{
		std::string text;
		for (const std::string &line : targetLines)
		{
			text += line;
			text += '\n';
		}
		targetPlaylist.assign(text.begin(), text.end());
	}
	return modified;
}