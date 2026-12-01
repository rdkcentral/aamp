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
 * @file AampTrickplayTransitionTestCases.cpp
 * @brief L1 tests for AampTrickplayTransitionProfiler.
 *
 * AampTrickplayTransitionProfiler contract: records the first time each stage is reached,
 * relative to the start time, and completes on the first frame reported once injection of a
 * fragment has started (it need not have finished), producing a summary with every stage.
 * Media cached or injected before the teardown, and a first frame before the first injection
 * started, belong to the previous rate.
 */

#include <gtest/gtest.h>
#include "AampTrickplayTransition.h"

class AampTrickplayTransitionProfilerTests : public ::testing::Test
{
protected:
	AampTrickplayTransitionProfiler mProfiler;
	std::string mSummary;
};

TEST_F(AampTrickplayTransitionProfilerTests, NotStarted_MarkIgnored)
{
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::FirstFragmentInjected, 100, mSummary));
	EXPECT_FALSE(mProfiler.IsActive());
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFragmentInjected), -1);
}

TEST_F(AampTrickplayTransitionProfilerTests, FullTransition_RecordsStagesRelativeToStart)
{
	EXPECT_TRUE(mProfiler.Start(1.0f, 4.0f, 1000).empty());
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::StreamStopped, 1185, mSummary));
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::TeardownDone, 1190, mSummary));
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::InitDone, 1195, mSummary));
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::Started, 1260, mSummary));
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::FirstFragmentCached, 1262, mSummary));
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::FirstFragmentInjected, 1266, mSummary));
	EXPECT_TRUE(mProfiler.Mark(TrickplayTransitionStage::FirstFrame, 1327, mSummary));

	EXPECT_FALSE(mProfiler.IsActive());
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::StreamStopped), 185);
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFrame), 327);
	EXPECT_EQ(mSummary, "rate 1.00->4.00 complete, ms since SetRate: stop=185 teardown=190 init=195 start=260 cached=262 injected=266 frame=327");
}

TEST_F(AampTrickplayTransitionProfilerTests, RepeatedStage_KeepsFirstOccurrence)
{
	mProfiler.Start(1.0f, 4.0f, 1000);
	mProfiler.Mark(TrickplayTransitionStage::TeardownDone, 1010, mSummary);
	mProfiler.Mark(TrickplayTransitionStage::FirstFragmentCached, 1050, mSummary);
	mProfiler.Mark(TrickplayTransitionStage::FirstFragmentCached, 1100, mSummary);
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFragmentCached), 50);
}

TEST_F(AampTrickplayTransitionProfilerTests, MediaBeforeTeardown_IgnoredAsPreviousRate)
{
	mProfiler.Start(1.0f, -4.0f, 1000);
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::FirstFragmentCached, 1004, mSummary));
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::FirstFragmentInjected, 1005, mSummary));
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFragmentCached), -1);
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFragmentInjected), -1);

	mProfiler.Mark(TrickplayTransitionStage::TeardownDone, 1016, mSummary);
	mProfiler.Mark(TrickplayTransitionStage::FirstFragmentCached, 1071, mSummary);
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFragmentCached), 71);
}

TEST_F(AampTrickplayTransitionProfilerTests, FirstFrameBeforeInjectionStart_IgnoredAsPreviousRate)
{
	mProfiler.Start(1.0f, -4.0f, 1000);
	mProfiler.Mark(TrickplayTransitionStage::TeardownDone, 1050, mSummary);
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::FirstFrame, 1100, mSummary));
	EXPECT_TRUE(mProfiler.IsActive());
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFrame), -1);

	// First frame reported while the first fragment is still being injected is accepted
	mProfiler.Mark(TrickplayTransitionStage::FirstFragmentInjected, 1200, mSummary);
	EXPECT_TRUE(mProfiler.Mark(TrickplayTransitionStage::FirstFrame, 1300, mSummary));
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFrame), 300);
}

TEST_F(AampTrickplayTransitionProfilerTests, StartWhileActive_ReturnsSupersededSummaryAndResets)
{
	mProfiler.Start(1.0f, 4.0f, 1000);
	mProfiler.Mark(TrickplayTransitionStage::TeardownDone, 1100, mSummary);

	std::string superseded = mProfiler.Start(4.0f, 16.0f, 2000);
	EXPECT_EQ(superseded, "rate 1.00->4.00 superseded, ms since SetRate: stop=-1 teardown=100 init=-1 start=-1 cached=-1 injected=-1 frame=-1");
	EXPECT_TRUE(mProfiler.IsActive());
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::TeardownDone), -1);
}

TEST_F(AampTrickplayTransitionProfilerTests, Stop_ReturnsAbandonedSummaryOnlyWhenActive)
{
	EXPECT_TRUE(mProfiler.Stop().empty());
	mProfiler.Start(1.0f, 4.0f, 1000);
	mProfiler.Mark(TrickplayTransitionStage::TeardownDone, 1050, mSummary);
	EXPECT_FALSE(mProfiler.Stop().empty());
	EXPECT_FALSE(mProfiler.IsActive());
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::FirstFragmentInjected, 1100, mSummary));
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFragmentInjected), -1);
}
