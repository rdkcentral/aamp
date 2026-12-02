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
 * @file AampVodStitcherReservationTests.cpp
 * @brief L1 tests for SetVodReservationWindows(): the reservation window the
 *        stitcher records for each ad event entry at a splice point.
 *
 * A breakId's RESERVATION_END is queued with the end of its reservation window
 * as its delivery target, and ad events are delivered strictly in order.  The
 * window must therefore end with the breakId's own last ad: a window spanning
 * every ad chained at the splice point holds back the events of the ads after it.
 */

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "AampVodStitcher.h"
#include "admanager_mpd.h"

static VodAdEventEntry MakeAd(const std::string &breakId, double adStartSec, double adDurationSec)
{
	VodAdEventEntry e;
	e.breakId       = breakId;
	e.adId          = breakId + ":ad";
	e.adStartSec    = adStartSec;
	e.adDurationSec = adDurationSec;
	return e;
}

TEST(AampVodStitcherReservationTests, SingleAd_WindowIsTheAd)
{
	std::vector<VodAdEventEntry> entries{ MakeAd("mid#0", 100.0, 30.0) };

	SetVodReservationWindows(entries);

	EXPECT_DOUBLE_EQ(entries[0].breakStartSec, 100.0);
	EXPECT_DOUBLE_EQ(entries[0].breakDurationSec, 30.0);
}

// A pod registered as one breakId per ad, as PPJS does: four breakIds chained at
// one splice point.  Each reservation covers only its own ad.
TEST(AampVodStitcherReservationTests, ChainedBreakIds_EachWindowIsItsOwnAd)
{
	std::vector<VodAdEventEntry> entries{
		MakeAd("mid#0", 100.0, 30.0),
		MakeAd("mid#1", 130.0, 15.0),
		MakeAd("mid#2", 145.0, 30.0),
		MakeAd("mid#3", 175.0, 20.0)
	};

	SetVodReservationWindows(entries);

	for (const VodAdEventEntry &e : entries)
	{
		SCOPED_TRACE(e.breakId);
		EXPECT_DOUBLE_EQ(e.breakStartSec, e.adStartSec);
		EXPECT_DOUBLE_EQ(e.breakDurationSec, e.adDurationSec);
	}
}

// Ads sharing a breakId share one window, from the start of the first to the end
// of the last; the other breakId at the same splice point keeps its own window.
TEST(AampVodStitcherReservationTests, SharedBreakId_WindowSpansOnlyItsAds)
{
	std::vector<VodAdEventEntry> entries{
		MakeAd("brkA", 100.0, 30.0),
		MakeAd("brkA", 130.0, 15.0),
		MakeAd("brkB", 145.0, 20.0)
	};

	SetVodReservationWindows(entries);

	EXPECT_DOUBLE_EQ(entries[0].breakStartSec, 100.0);
	EXPECT_DOUBLE_EQ(entries[0].breakDurationSec, 45.0);
	EXPECT_DOUBLE_EQ(entries[1].breakStartSec, 100.0);
	EXPECT_DOUBLE_EQ(entries[1].breakDurationSec, 45.0);
	EXPECT_DOUBLE_EQ(entries[2].breakStartSec, 145.0);
	EXPECT_DOUBLE_EQ(entries[2].breakDurationSec, 20.0);
}

// For a breakId with one ad, the reservation end equals the ad end exactly (no
// floating-point drift from end - start), so RESERVATION_END is due on the same
// tick as its PLACEMENT_END.
TEST(AampVodStitcherReservationTests, SingleAdPerBreakId_WindowEndsExactlyAtAdEnd)
{
	std::vector<VodAdEventEntry> entries{
		MakeAd("pre#0", 0.0, 30.04),
		MakeAd("pre#1", 30.04, 29.995),
		MakeAd("pre#2", 30.04 + 29.995, 0.1),
		MakeAd("pre#3", 30.04 + 29.995 + 0.1, 0.2)
	};

	SetVodReservationWindows(entries);

	for (const VodAdEventEntry &e : entries)
	{
		SCOPED_TRACE(e.breakId);
		// CheckVodStitchedAdEvents queues both targets as uint64_t milliseconds
		EXPECT_EQ(static_cast<uint64_t>((e.breakStartSec + e.breakDurationSec) * 1000.0),
		          static_cast<uint64_t>((e.adStartSec + e.adDurationSec) * 1000.0));
	}
}

TEST(AampVodStitcherReservationTests, Empty_NoCrash)
{
	std::vector<VodAdEventEntry> entries;
	EXPECT_NO_FATAL_FAILURE(SetVodReservationWindows(entries));
	EXPECT_TRUE(entries.empty());
}
