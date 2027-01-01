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
 * @file PrivAampOwnedConfigTests.cpp
 * @brief Tests for PrivateInstanceAAMP constructed with a configuration it owns.
 *
 * Contract: an instance given ownership of a configuration uses exactly that
 * object as its session configuration (mConfig).
 */

#include <memory>
#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "priv_aamp.h"
#include "AampConfig.h"
#include "MockAampConfig.h"
#include "MockAampStreamSinkManager.h"
#include "PrivateInstanceAAMPTestPeer.h"

using ::testing::NiceMock;

class PrivAampOwnedConfigTests : public ::testing::Test
{
protected:
	void SetUp() override
	{
		g_mockAampConfig = std::make_shared<NiceMock<MockAampConfig>>();
		g_mockAampStreamSinkManager = std::make_shared<NiceMock<MockAampStreamSinkManager>>();
	}

	void TearDown() override
	{
		g_mockAampStreamSinkManager.reset();
		g_mockAampConfig.reset();
	}
};

/**
 * @brief The owned configuration is the session configuration of the instance.
 */
TEST_F(PrivAampOwnedConfigTests, OwnedConfig_IsSessionConfig)
{
	auto config = std::make_unique<AampConfig>();
	AampConfig *expected = config.get();

	auto aamp = PrivateInstanceAAMPTestPeer::CreateWithOwnedConfig(std::move(config));

	EXPECT_EQ(aamp->mConfig, expected);
}
