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
 * @file AampTrickplayTransitionTests.cpp
 * @brief L1 tests for AampDeferredSpeedChange and AampTrickplayTransitionProfiler.
 *
 * AampDeferredSpeedChange contract: once armed, the speed changed event of a rate change is
 * released exactly once - when the rate change completes if a fragment at the new rate was
 * already injected, otherwise on the first injected fragment, or when it times out. Fragments
 * injected before ClearInjected() (previous rate) do not count. Cancel() drops the event.
 *
 * AampTrickplayTransitionProfiler contract: records the first time each stage is reached,
 * relative to the start time, and completes on the first frame reported after a fragment
 * was injected, producing a summary with every stage. Media cached or injected before the
 * teardown, and a first frame before the first injection, belong to the previous rate.
 */

#include <gtest/gtest.h>
#include "AampTrickplayTransition.h"

class AampDeferredSpeedChangeTests : public ::testing::Test
{
protected:
	AampDeferredSpeedChange mDeferred;
};

TEST_F(AampDeferredSpeedChangeTests, NotArmed_DeferSendsNow)
{
	EXPECT_TRUE(mDeferred.Defer(4.0f, 1000));
	EXPECT_FALSE(mDeferred.IsArmed());
}

TEST_F(AampDeferredSpeedChangeTests, Armed_NoInjection_DeferHoldsEventUntilFirstInjection)
{
	float rate = 0;
	mDeferred.Arm();
	mDeferred.ClearInjected();
	EXPECT_FALSE(mDeferred.Defer(4.0f, 1000));

	EXPECT_TRUE(mDeferred.OnFragmentInjected(rate));
	EXPECT_FLOAT_EQ(rate, 4.0f);

	// Released once only
	EXPECT_FALSE(mDeferred.OnFragmentInjected(rate));
	EXPECT_FALSE(mDeferred.IsArmed());
}

TEST_F(AampDeferredSpeedChangeTests, Armed_InjectedBeforeRateChangeCompletes_DeferSendsNow)
{
	float rate = 0;
	mDeferred.Arm();
	mDeferred.ClearInjected();
	EXPECT_FALSE(mDeferred.OnFragmentInjected(rate));

	EXPECT_TRUE(mDeferred.Defer(-4.0f, 1000));
	EXPECT_FALSE(mDeferred.OnFragmentInjected(rate));
}

TEST_F(AampDeferredSpeedChangeTests, InjectionAtPreviousRate_ClearedByTeardown_DoesNotCount)
{
	float rate = 0;
	mDeferred.Arm();
	// Fragment injected at the previous rate before its injectors were stopped
	EXPECT_FALSE(mDeferred.OnFragmentInjected(rate));
	mDeferred.ClearInjected();

	EXPECT_FALSE(mDeferred.Defer(4.0f, 1000));
	EXPECT_TRUE(mDeferred.OnFragmentInjected(rate));
	EXPECT_FLOAT_EQ(rate, 4.0f);
}

TEST_F(AampDeferredSpeedChangeTests, Pending_ExpireBeforeTimeout_KeepsEvent)
{
	float rate = 0;
	mDeferred.Arm();
	mDeferred.ClearInjected();
	EXPECT_FALSE(mDeferred.Defer(4.0f, 1000));

	EXPECT_FALSE(mDeferred.Expire(2999, 2000, rate));
	EXPECT_TRUE(mDeferred.OnFragmentInjected(rate));
	EXPECT_FLOAT_EQ(rate, 4.0f);
}

TEST_F(AampDeferredSpeedChangeTests, Pending_ExpireAtTimeout_ReleasesEventOnce)
{
	float rate = 0;
	mDeferred.Arm();
	mDeferred.ClearInjected();
	EXPECT_FALSE(mDeferred.Defer(16.0f, 1000));

	EXPECT_TRUE(mDeferred.Expire(3000, 2000, rate));
	EXPECT_FLOAT_EQ(rate, 16.0f);
	EXPECT_FALSE(mDeferred.OnFragmentInjected(rate));
	EXPECT_FALSE(mDeferred.Expire(9000, 2000, rate));
}

TEST_F(AampDeferredSpeedChangeTests, ArmedButRateChangeNotComplete_ExpireDoesNothing)
{
	float rate = 0;
	mDeferred.Arm();
	EXPECT_FALSE(mDeferred.Expire(1000000, 2000, rate));
	EXPECT_TRUE(mDeferred.IsArmed());
}

TEST_F(AampDeferredSpeedChangeTests, Cancel_DropsPendingEvent)
{
	float rate = 0;
	mDeferred.Arm();
	mDeferred.ClearInjected();
	EXPECT_FALSE(mDeferred.Defer(4.0f, 1000));

	mDeferred.Cancel();
	EXPECT_FALSE(mDeferred.IsArmed());
	EXPECT_FALSE(mDeferred.OnFragmentInjected(rate));
	EXPECT_FALSE(mDeferred.Expire(1000000, 2000, rate));
}

TEST_F(AampDeferredSpeedChangeTests, RearmWhilePending_DropsEarlierEvent)
{
	float rate = 0;
	mDeferred.Arm();
	mDeferred.ClearInjected();
	EXPECT_FALSE(mDeferred.Defer(4.0f, 1000));

	// A newer trickplay rate change starts before anything was injected
	mDeferred.Arm();
	mDeferred.ClearInjected();
	EXPECT_FALSE(mDeferred.OnFragmentInjected(rate));
	EXPECT_TRUE(mDeferred.Defer(16.0f, 1100));
}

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

TEST_F(AampTrickplayTransitionProfilerTests, FirstFrameBeforeInjection_IgnoredAsPreviousRate)
{
	mProfiler.Start(1.0f, -4.0f, 1000);
	mProfiler.Mark(TrickplayTransitionStage::TeardownDone, 1050, mSummary);
	EXPECT_FALSE(mProfiler.Mark(TrickplayTransitionStage::FirstFrame, 1100, mSummary));
	EXPECT_TRUE(mProfiler.IsActive());
	EXPECT_EQ(mProfiler.GetStageMs(TrickplayTransitionStage::FirstFrame), -1);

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

int main(int argc, char **argv)
{
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
