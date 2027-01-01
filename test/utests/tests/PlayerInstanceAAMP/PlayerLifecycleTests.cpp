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
 * @file PlayerLifecycleTests.cpp
 * @brief Tests for the PlayerInstanceAAMP lifecycle: construction, Stop, detach,
 *        GetState and destruction, and their ordering against the engine and
 *        the task scheduler.
 *
 * Contract under test:
 * - The player binds the default stream sink to its own engine; an application
 *   supplied sink replaces it and turns async tune off (the sink owner already
 *   runs the player asynchronously).
 * - Stop() and the destructor first stop the scheduler from starting new tasks
 *   and wait for a running task, and only then stop the engine, so no queued
 *   tune can restart playback after the stop.
 * - The destructor stops an active engine without state change events (the
 *   application is tearing the player down) and asks whether other players
 *   remain only after that stop.
 * - Stop() always runs synchronously, also when async tune is on.
 * - An idle or released engine is not stopped again.
 * - Once the engine is gone, GetState() reports eSTATE_RELEASED and the other
 *   entry points do nothing.
 */

#include <memory>
#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "main_aamp.h"
#include "priv_aamp.h"
#include "AampConfig.h"
#include "MockAampConfig.h"
#include "MockAampScheduler.h"
#include "MockAampStreamSinkManager.h"
#include "MockPrivateInstanceAAMP.h"
#include "MockStreamSink.h"

using ::testing::_;
using ::testing::InSequence;
using ::testing::NiceMock;
using ::testing::NotNull;
using ::testing::Return;
using ::testing::SaveArg;

class PlayerLifecycleTests : public ::testing::Test
{
protected:
	std::unique_ptr<PlayerInstanceAAMP> mPlayer;

	void SetUp() override
	{
		if (gpGlobalConfig == nullptr)
		{
			gpGlobalConfig = new AampConfig();
		}
		g_mockAampConfig = std::make_shared<NiceMock<MockAampConfig>>();
		g_mockAampScheduler = std::make_shared<NiceMock<MockAampScheduler>>();
		g_mockPrivateInstanceAAMP = std::make_shared<NiceMock<MockPrivateInstanceAAMP>>();
		g_mockAampStreamSinkManager = std::make_shared<NiceMock<MockAampStreamSinkManager>>();
	}

	void TearDown() override
	{
		// Expectations of the test are checked before the player is destroyed here
		::testing::Mock::VerifyAndClearExpectations(g_mockAampScheduler.get());
		::testing::Mock::VerifyAndClearExpectations(g_mockPrivateInstanceAAMP.get());
		ON_CALL(*g_mockPrivateInstanceAAMP, IsActiveInstancePresent()).WillByDefault(Return(true));
		mPlayer.reset();
		g_mockAampStreamSinkManager.reset();
		g_mockPrivateInstanceAAMP.reset();
		g_mockAampScheduler.reset();
		g_mockAampConfig.reset();
		delete gpGlobalConfig;
		gpGlobalConfig = nullptr;
	}

	/**
	 * @brief Engine owned by mPlayer.
	 */
	PrivateInstanceAAMP *Engine()
	{
		return mPlayer->aamp;
	}

	/**
	 * @brief Make the engine unavailable, as it is once the player is being destroyed.
	 */
	void ReleaseEngine()
	{
		mPlayer->aamp = nullptr;
	}
};

/**
 * @brief Without an application sink, the player creates the default sink for its own engine.
 */
TEST_F(PlayerLifecycleTests, Constructor_NoSink_CreatesDefaultSinkForOwnEngine)
{
	PrivateInstanceAAMP *sinkOwner = nullptr;
	EXPECT_CALL(*g_mockAampStreamSinkManager, CreateStreamSink(NotNull(), _, _))
		.WillOnce(SaveArg<0>(&sinkOwner));
	EXPECT_CALL(*g_mockAampStreamSinkManager, SetStreamSink(_, _)).Times(0);

	mPlayer = std::make_unique<PlayerInstanceAAMP>();

	EXPECT_EQ(sinkOwner, Engine());
}

/**
 * @brief An application sink is attached to the player's engine and async tune is turned off.
 */
TEST_F(PlayerLifecycleTests, Constructor_ApplicationSink_SetsSinkAndDisablesAsyncTune)
{
	NiceMock<MockStreamSink> sink;
	PrivateInstanceAAMP *sinkOwner = nullptr;
	EXPECT_CALL(*g_mockAampStreamSinkManager, CreateStreamSink(_, _, _)).Times(0);
	EXPECT_CALL(*g_mockAampStreamSinkManager, SetStreamSink(NotNull(), &sink))
		.WillOnce(SaveArg<0>(&sinkOwner));
	EXPECT_CALL(*g_mockAampConfig, SetConfigValue(eAAMPConfig_AsyncTune, false)).Times(1);

	mPlayer = std::make_unique<PlayerInstanceAAMP>(&sink);

	EXPECT_EQ(sinkOwner, Engine());
}

/**
 * @brief Destroying an active player suspends the scheduler, then stops the engine
 *        without state change events, then checks for other players.
 */
TEST_F(PlayerLifecycleTests, Destructor_ActivePlayer_SuspendsSchedulerThenStopsEngineSilently)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ON_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillByDefault(Return(eSTATE_PLAYING));
	{
		InSequence order;
		EXPECT_CALL(*g_mockAampScheduler, SuspendScheduler());
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, Stop(false));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsActiveInstancePresent()).WillOnce(Return(true));
	}

	mPlayer.reset();
}

/**
 * @brief Destroying an idle player does not stop the engine again.
 */
TEST_F(PlayerLifecycleTests, Destructor_IdlePlayer_DoesNotStopEngine)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ON_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillByDefault(Return(eSTATE_IDLE));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, Stop(_)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, IsActiveInstancePresent()).Times(1);

	mPlayer.reset();
}

/**
 * @brief Destroying a released player does not stop the engine again.
 */
TEST_F(PlayerLifecycleTests, Destructor_ReleasedPlayer_DoesNotStopEngine)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ON_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillByDefault(Return(eSTATE_RELEASED));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, Stop(_)).Times(0);

	mPlayer.reset();
}

/**
 * @brief Stop() blocks new tasks and waits for a running one before it stops the engine.
 */
TEST_F(PlayerLifecycleTests, Stop_ActivePlayer_SuspendsSchedulerBeforeStoppingEngine)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ON_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillByDefault(Return(eSTATE_PLAYING));
	{
		InSequence order;
		EXPECT_CALL(*g_mockAampScheduler, DisableScheduleTask());
		EXPECT_CALL(*g_mockAampScheduler, SuspendScheduler());
		EXPECT_CALL(*g_mockAampScheduler, EnableScheduleTask());
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, StopPausePositionMonitoring("Stop() called"));
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, Stop(true));
	}

	mPlayer->Stop();
}

/**
 * @brief Stop(false) passes the request to suppress state change events to the engine.
 */
TEST_F(PlayerLifecycleTests, Stop_WithoutStateChangeEvent_StopsEngineSilently)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ON_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillByDefault(Return(eSTATE_PAUSED));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, Stop(false)).Times(1);

	mPlayer->Stop(false);
}

/**
 * @brief Stop() on an idle player leaves the engine alone.
 */
TEST_F(PlayerLifecycleTests, Stop_IdlePlayer_DoesNotStopEngine)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ON_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillByDefault(Return(eSTATE_IDLE));
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, Stop(_)).Times(0);

	mPlayer->Stop();
}

/**
 * @brief With async tune on, Stop() still stops the engine synchronously instead of queueing a task.
 */
TEST_F(PlayerLifecycleTests, Stop_AsyncTuneEnabled_StopsEngineSynchronously)
{
	ON_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_AsyncTune)).WillByDefault(Return(true));
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ON_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillByDefault(Return(eSTATE_PLAYING));
	EXPECT_CALL(*g_mockAampScheduler, ScheduleTask(_)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, Stop(true)).Times(1);

	mPlayer->Stop();
}

/**
 * @brief GetState() reports the engine state.
 */
TEST_F(PlayerLifecycleTests, GetState_ReturnsEngineState)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).WillRepeatedly(Return(eSTATE_BUFFERING));

	EXPECT_EQ(mPlayer->GetState(), eSTATE_BUFFERING);
}

/**
 * @brief Once the engine is gone, GetState() reports eSTATE_RELEASED without touching it.
 */
TEST_F(PlayerLifecycleTests, GetState_EngineReleased_ReturnsReleased)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ReleaseEngine();
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetState()).Times(0);

	EXPECT_EQ(mPlayer->GetState(), eSTATE_RELEASED);
}

/**
 * @brief Once the engine is gone, Stop() neither touches the scheduler nor stops anything.
 */
TEST_F(PlayerLifecycleTests, Stop_EngineReleased_DoesNothing)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ReleaseEngine();
	EXPECT_CALL(*g_mockAampScheduler, DisableScheduleTask()).Times(0);
	EXPECT_CALL(*g_mockAampScheduler, SuspendScheduler()).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, Stop(_)).Times(0);

	mPlayer->Stop();
}

/**
 * @brief detach() holds the scheduler while it ends pause position monitoring.
 */
TEST_F(PlayerLifecycleTests, Detach_SuspendsSchedulerAndStopsPausePositionMonitoring)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	{
		InSequence order;
		EXPECT_CALL(*g_mockAampScheduler, SuspendScheduler());
		EXPECT_CALL(*g_mockPrivateInstanceAAMP, StopPausePositionMonitoring("detach() called"));
	}

	mPlayer->detach();
}

/**
 * @brief Once the engine is gone, detach() does nothing.
 */
TEST_F(PlayerLifecycleTests, Detach_EngineReleased_DoesNothing)
{
	mPlayer = std::make_unique<PlayerInstanceAAMP>();
	ReleaseEngine();
	EXPECT_CALL(*g_mockAampScheduler, SuspendScheduler()).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, StopPausePositionMonitoring(_)).Times(0);

	mPlayer->detach();
}
