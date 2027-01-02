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
 * @file SetRateInternalIframeGuardTests.cpp
 * @brief Tests that SetRateInternal() and SetRateAndSeek() obey the trickplay guard.
 *
 * Whether a rate is rejected is decided by PrivateInstanceAAMP::RejectUnsupportedTrickplayRate()
 * (tested in PrivAampTests); here it is mocked, and the tests check that a rejected rate is not
 * applied and an accepted one is.
 */

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "main_aamp.h"
#include "PlayerInstanceAAMPTestPeer.h"
#include "priv_aamp.h"
#include "AampConfig.h"
#include "AampDefine.h"
#include "MockAampConfig.h"
#include "MockPrivateInstanceAAMP.h"
#include "MockStreamAbstractionAAMP.h"

using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;

// ---------------------------------------------------------------------------
// Fixture
// ---------------------------------------------------------------------------

/**
 * @class SetRateInternalIframeGuardTests
 * @brief Tests that SetRateInternal() and SetRateAndSeek() obey the trickplay guard.
 *
 * Oracle: aamp->rate after the call. A rejected rate returns early, leaving the rate at
 * AAMP_NORMAL_PLAY_RATE (1.0); an accepted rate runs the rate-change path, which sets it.
 */
class SetRateInternalIframeGuardTests : public ::testing::Test
{
protected:
    /**
     * @brief Exposes SetRateInternal() and the internal PrivateInstanceAAMP
     *        pointer without breaking encapsulation in production code.
     */
    class TestablePIA : public PlayerInstanceAAMP
    {
    public:
        TestablePIA() : PlayerInstanceAAMP() {}

        void SetRate_Internal(float rate, int overshootcorrection)
        {
            SetRateInternal(rate, overshootcorrection);
        }

        ::PrivateInstanceAAMP *GetPrivAamp() { return &PlayerInstanceAAMPTestPeer::Engine(*this); }
    };

    TestablePIA         *mPlayer{};
    PrivateInstanceAAMP *mPriv{};   ///< Non-owning; lifetime owned by mPlayer.

    void SetUp() override
    {
        if (gpGlobalConfig == nullptr)
        {
            gpGlobalConfig = new AampConfig();
        }

        g_mockAampConfig          = std::make_shared<NiceMock<MockAampConfig>>();
        g_mockPrivateInstanceAAMP = std::make_shared<NiceMock<MockPrivateInstanceAAMP>>();

        mPlayer = new TestablePIA();
        mPriv   = mPlayer->GetPrivAamp();

        g_mockStreamAbstractionAAMP =
            std::make_shared<NiceMock<MockStreamAbstractionAAMP>>(mPriv);
        mPriv->mpStreamAbstractionAAMP = g_mockStreamAbstractionAAMP.get();

        // ---- Safe defaults (ON_CALL) ----------------------------------------
        // All IsConfigSet queries return false unless overridden in the test.
        // This prevents "unmatched expectation" failures when the component
        // queries config flags other than the one under test (e.g.
        // eAAMPConfig_RepairIframes, eAAMPConfig_EnableGstPositionQuery).
        ON_CALL(*g_mockAampConfig, IsConfigSet(_)).WillByDefault(Return(false));

        // All NotifySpeedChanged calls are silently consumed unless a test
        // adds a stricter EXPECT_CALL for a specific argument value.
        ON_CALL(*g_mockPrivateInstanceAAMP, NotifySpeedChanged(_, _))
            .WillByDefault(Return());

        // ---- Common stream preconditions ------------------------------------
        // Normal play (rate=1.0), pipeline running.
        mPriv->mbUsingExternalPlayer = false;
        mPriv->rate                  = AAMP_NORMAL_PLAY_RATE;
        mPriv->mSinkPaused           = false;
    }

    void TearDown() override
    {
        mPriv = nullptr;   ///< Non-owning; deleted via mPlayer below.

        delete mPlayer;
        mPlayer = nullptr;

        g_mockStreamAbstractionAAMP.reset();
        g_mockPrivateInstanceAAMP.reset();
        g_mockAampConfig.reset();

        delete gpGlobalConfig;
        gpGlobalConfig = nullptr;
    }
};

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

/**
 * @test SetRateInternal_RateRejected_RateNotApplied
 */
TEST_F(SetRateInternalIframeGuardTests, SetRateInternal_RateRejected_RateNotApplied)
{
    EXPECT_CALL(*g_mockPrivateInstanceAAMP, RejectUnsupportedTrickplayRate(4.0f))
        .WillOnce(Return(true));

    mPlayer->SetRate_Internal(4.0f, 0);

    EXPECT_FLOAT_EQ(mPriv->rate, AAMP_NORMAL_PLAY_RATE);
}

/**
 * @test SetRateInternal_RateAccepted_RateApplied
 */
TEST_F(SetRateInternalIframeGuardTests, SetRateInternal_RateAccepted_RateApplied)
{
    EXPECT_CALL(*g_mockPrivateInstanceAAMP, RejectUnsupportedTrickplayRate(4.0f))
        .WillOnce(Return(false));

    mPlayer->SetRate_Internal(4.0f, 0);

    EXPECT_FLOAT_EQ(mPriv->rate, 4.0f);
}

/**
 * @test SetRateAndSeek_RateRejected_RateNotApplied
 */
TEST_F(SetRateInternalIframeGuardTests, SetRateAndSeek_RateRejected_RateNotApplied)
{
    EXPECT_CALL(*g_mockPrivateInstanceAAMP, RejectUnsupportedTrickplayRate(4.0f))
        .WillOnce(Return(true));

    mPlayer->SetRateAndSeek(4, 10.0);

    EXPECT_FLOAT_EQ(mPriv->rate, AAMP_NORMAL_PLAY_RATE);
}

/**
 * @test SetRateAndSeek_RateAccepted_RateApplied
 */
TEST_F(SetRateInternalIframeGuardTests, SetRateAndSeek_RateAccepted_RateApplied)
{
    EXPECT_CALL(*g_mockPrivateInstanceAAMP, RejectUnsupportedTrickplayRate(4.0f))
        .WillOnce(Return(false));

    mPlayer->SetRateAndSeek(4, 10.0);

    EXPECT_FLOAT_EQ(mPriv->rate, 4.0f);
}
