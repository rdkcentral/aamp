/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2023 RDK Management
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

#include <cstdlib>
#include <iostream>
#include <string>
#include <string.h>
#include <chrono>
#include <atomic>
#include <thread>
#include <cmath>

//Google test dependencies
#include <gtest/gtest.h>
#include <gmock/gmock.h>

// unit under test
#include "MockAampConfig.h"
#include "MockPrivateInstanceAAMP.h"
#include "MockIsoBmffBuffer.h"
#include "AampConfig.h"
#include "priv_aamp.h"
#include "AampLogManager.h"
#include "isobmff/isobmffprocessor.h"

using ::testing::_;
using ::testing::DoAll;
using ::testing::Return;
using ::testing::SetArgReferee;
using ::testing::TypedEq;
using ::testing::AnyNumber;

static constexpr float SLOWEST_TRICKPLAY_RATE{2};

AampConfig *gpGlobalConfig{nullptr};

class IsoBmffProcessorBaseTests : public ::testing::Test
{
	protected:
		IsoBmffProcessor *mIsoBmffProcessor{};
		IsoBmffProcessor *mAudIsoBmffProcessor{};
		IsoBmffProcessor *mSubIsoBmffProcessor{};
		PrivateInstanceAAMP *mPrivateInstanceAAMP{};
		MediaProcessor::process_fcn_t mProcessorFn{};
		std::thread asyncTask;
		// To be set by derived classes
		virtual bool IsPTSReStampEnabled() const = 0;
		virtual bool IsPTMEnabled() const = 0;

		void SetUp() override
		{
			mPrivateInstanceAAMP = new PrivateInstanceAAMP(gpGlobalConfig);
			g_mockPrivateInstanceAAMP = std::make_shared<MockPrivateInstanceAAMP>();
			g_mockAampConfig = std::make_shared<MockAampConfig>();
			g_mockIsoBmffBuffer = std::make_shared<MockIsoBmffBuffer>();
			EXPECT_CALL(*g_mockAampConfig, IsConfigSet(eAAMPConfig_EnablePTSReStamp)).WillRepeatedly(Return(IsPTSReStampEnabled()));
			EXPECT_CALL(*g_mockPrivateInstanceAAMP, GetMediaFormatTypeEnum()).WillRepeatedly(Return(eMEDIAFORMAT_HLS_MP4));
			EXPECT_CALL(*g_mockAampConfig, GetConfigValue(eAAMPConfig_FragmentDownloadFailThreshold)).WillRepeatedly(Return(10));
			EXPECT_CALL(*g_mockIsoBmffBuffer, parseBuffer(_,_)).WillRepeatedly(Return(true));
			EXPECT_CALL(*g_mockIsoBmffBuffer, setBuffer(testing::A<uint8_t*>(), testing::A<size_t>())).Times(AnyNumber());

			id3_callback_t id3Handler = nullptr;

			mAudIsoBmffProcessor = new IsoBmffProcessor(mPrivateInstanceAAMP, id3Handler, eBMFFPROCESSOR_TYPE_AUDIO, IsPTMEnabled(),nullptr, nullptr);
			mSubIsoBmffProcessor = new IsoBmffProcessor(mPrivateInstanceAAMP, id3Handler, eBMFFPROCESSOR_TYPE_SUBTITLE, IsPTMEnabled(),nullptr, nullptr);
			mIsoBmffProcessor = new IsoBmffProcessor(mPrivateInstanceAAMP, id3Handler, eBMFFPROCESSOR_TYPE_VIDEO, IsPTMEnabled(),mAudIsoBmffProcessor, mSubIsoBmffProcessor);
		}

		void TearDown() override
		{
			delete mIsoBmffProcessor;
			mIsoBmffProcessor = nullptr;
			delete mAudIsoBmffProcessor;
			mAudIsoBmffProcessor = nullptr;
			delete mSubIsoBmffProcessor;
			mSubIsoBmffProcessor = nullptr;
			delete gpGlobalConfig;
			gpGlobalConfig = nullptr;
			delete mPrivateInstanceAAMP;
			mPrivateInstanceAAMP = nullptr;
			g_mockPrivateInstanceAAMP.reset();
			g_mockIsoBmffBuffer.reset();
			g_mockAampConfig.reset();
		}
};
class IsoBmffProcessorTests : public IsoBmffProcessorBaseTests
{
	protected:
		bool IsPTSReStampEnabled() const override { return true; }
		bool IsPTMEnabled() const override { return false; }
};

class IsoBmffProcessorPTMTests : public IsoBmffProcessorBaseTests
{
	protected:
		bool IsPTSReStampEnabled() const override { return false; }
		bool IsPTMEnabled() const override { return true; }
};

//Verifies getPTSRestampStatus returns false after switching to trickplay-only restamp mode.
TEST_F(IsoBmffProcessorTests, getPTSRestampStatus_UsesProcessorState)
{
	EXPECT_TRUE(mIsoBmffProcessor->getPTSRestampStatus());

	mIsoBmffProcessor->setRate(SLOWEST_TRICKPLAY_RATE,
		PlayMode_retimestamp_Ionly);
	EXPECT_FALSE(mIsoBmffProcessor->getPTSRestampStatus());
}

//Race condition between setTuneTimePTS and reset calls
TEST_F(IsoBmffProcessorTests, abortTests1)
{
	std::vector<uint8_t> buffer;
	bool ptsError = false;

	// Spawn thread to perform wait.
	std::thread t([this]{
		while(1){
			if (this->mIsoBmffProcessor->getBasePTS() == 10000) {
				this->mIsoBmffProcessor->abort();
				break;
			}
		}
	});
	mIsoBmffProcessor->setRate(AAMP_NORMAL_PLAY_RATE, PlayMode_normal);
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(1000), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, true, true, mProcessorFn, ptsError);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(10000), Return(true)));

	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, false, false, mProcessorFn, ptsError);

	t.join();
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendErrorEvent(_, _, _, _, _, _, _)).Times(0);
}

//Race condition between setTuneTimePTS and reset calls
TEST_F(IsoBmffProcessorTests, abortTests2)
{
	std::vector<uint8_t> buffer;
	bool ptsError = false;

	mIsoBmffProcessor->setRate(AAMP_NORMAL_PLAY_RATE, PlayMode_normal);
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce([this](uint32_t timescale) {
		timescale = 1000;
		// Call abort() in an async task to avoid mutex deadlock
		this->asyncTask = std::thread([this]{ this->mIsoBmffProcessor->abort(); });
		return true;
	});

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendErrorEvent(_, _, _, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamTransfer(_, _, _, _, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamCopy(_, _, _, _, _, _)).Times(0);

	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, true, true, mProcessorFn, ptsError);

	this->asyncTask.join();
}


//Scenario where audio and subtitle processors are waiting for videoPTS and abort gets called
TEST_F(IsoBmffProcessorTests, abortTests3)
{
	std::vector<uint8_t> buffer;
	bool ptsError = false;

	mAudIsoBmffProcessor->setRate(AAMP_NORMAL_PLAY_RATE, PlayMode_normal);
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(1000), Return(true)));
	mAudIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, true, true, mProcessorFn, ptsError);

	// Simulate scenario for fragment, since this will go into a cond_wait, start an asyncTask to call abort()
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly([this]() {
		// Call abort() (once) in an async task to avoid mutex deadlock
		if (!this->asyncTask.joinable())
			this->asyncTask = std::thread([this]{ this->mAudIsoBmffProcessor->abort(); });
		return false;
	});

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendErrorEvent(_, _, _, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamTransfer(_, _, _, _, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamCopy(_, _, _, _, _, _)).Times(0);

	(void)mAudIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, false, false, mProcessorFn, ptsError);

	this->asyncTask.join();
}

//Race condition between InjectorLoop and reset calls
//Call sendSegment after an abort was called
TEST_F(IsoBmffProcessorTests, abortTests4)
{
	std::vector<uint8_t> buffer;
	bool ptsError = false;

	mIsoBmffProcessor->setRate(AAMP_NORMAL_PLAY_RATE, PlayMode_normal);
	// Not expecting any calls to isInitSegment and getFirstPTS as its aborted at the beginning
	// EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(false));
	// EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillOnce(DoAll(SetArgReferee<0>(10000), Return(true)));

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendErrorEvent(_, _, _, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamTransfer(_, _, _, _, _, _, _, _)).Times(0);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamCopy(_, _, _, _, _, _)).Times(0);

	// Call sendSegment after an abort was called
	(void)mIsoBmffProcessor->abort();
	(void)mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, true, true, mProcessorFn, ptsError);

}

//Race condition between InjectorLoop and reset calls
//Call sendSegment after an abort and reset was called
TEST_F(IsoBmffProcessorTests, abortTests5)
{
	// Non-empty buffer is required so the sendStream empty-buffer guard does not
	// block injection before SendStreamCopy/SendStreamTransfer can be observed.
	std::vector<uint8_t> buffer{0xAA, 0xBB, 0xCC, 0xDD};
	bool ptsError = false;
	Box *box = (Box*)(0xdeadbeef);

	mIsoBmffProcessor->setRate(AAMP_NORMAL_PLAY_RATE, PlayMode_normal);
	// Call abort and reset
	(void)mIsoBmffProcessor->abort();
	(void)mIsoBmffProcessor->reset();

	// Expecting segments in order. 1. initfragment, 2. video fragment
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(1000), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, true, true, mProcessorFn, ptsError);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(10000), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(20000));

	//Called twice for init and fragment
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamTransfer(_, _, _, _, _, _, _, _)).Times(1);
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamCopy(_, _, _, _, _)).WillOnce(Return(true));

	// Repopulate after the previous std::move left buffer in a moved-from state.
	buffer = {0xAA, 0xBB, 0xCC, 0xDD};
	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, false, false, mProcessorFn, ptsError);

}

//Processing of Init followed by 2 continuous video fragments
TEST_F(IsoBmffProcessorTests, ptsTests)
{
	std::vector<uint8_t> buffer;
	Box *box = (Box*)(0xdeadbeef);

	double position = 0, duration = 0;
	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 0, vCurrTS = 24000, rslt = 0, restampedPTS = 0, vDuration = 48048;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(24000), Return(true)));

	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, true, mProcessorFn, ptsError);

	rslt = ceil((position) * vCurrTS);
	duration = (double) vDuration / (double)vCurrTS;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(0), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);

	position += duration;
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(48048), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	rslt = ceil((position) * vCurrTS);
	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt); //Both fragments are of same duration and timescale
}


//Init A/V followed by Fragment A/V
//eBMFFPROCESSOR_INIT_TIMESCALE, eBMFFPROCESSOR_CONTINUE_TIMESCALE
TEST_F(IsoBmffProcessorTests, timeScaleTests_1)
{
	std::vector<uint8_t> buffer;
	Box *box = (Box*)(0xdeadbeef);

	double vPosition = 0, aPosition = 0;
	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 0, vCurrTS = 24000, aCurrTS = 48000, rslt = 0, restampedPTS = 0, vDuration = 48048, aDuration = 95232;
	double vSegDuration = 0, aSegDuration = 0;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(aCurrTS), Return(true)));
	mAudIsoBmffProcessor->sendSegment(std::move(buffer), aPosition, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(vCurrTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	//eBMFFPROCESSOR_INIT_TIMESCALE
	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_INIT_TIMESCALE);

	vSegDuration = (double)vDuration / (double)vCurrTS;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(0), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((vPosition) * vCurrTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);
	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_TIMESCALE_COMPLETE);
	vPosition += vSegDuration;

	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(0), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(aDuration));
	aSegDuration = (double)aDuration / (double)aCurrTS;
	mAudIsoBmffProcessor->sendSegment(std::move(buffer), aPosition, aSegDuration, 0.0, discontinuous,false, mProcessorFn, ptsError);

	EXPECT_EQ(mAudIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((aPosition) * aCurrTS);
	restampedPTS = mAudIsoBmffProcessor->getSumPTS() - aDuration;
	EXPECT_EQ(restampedPTS, rslt);
	aPosition += aSegDuration;

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vCurrTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, 0, 0.0, discontinuous,true, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_CONTINUE_TIMESCALE);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vDuration), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, vSegDuration, 0.0, discontinuous,false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_TIMESCALE_COMPLETE);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((vPosition) * vCurrTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);
}

//eBMFFPROCESSOR_INIT_TIMESCALE, eBMFFPROCESSOR_CONTINUE_TIMESCALE
TEST_F(IsoBmffProcessorTests, timeScaleTests_2) {
	std::vector<uint8_t> buffer;
	Box *box = (Box*)(0xdeadbeef);

	double vPosition = 0, aPosition = 0;
	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 0, vCurrTS = 24000, aCurrTS = 48000, rslt = 0, restampedPTS = 0, vDuration = 48048, aDuration = 95232;
	double vSegDuration = 0, aSegDuration = 0;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(aCurrTS), Return(true)));
	mAudIsoBmffProcessor->sendSegment(std::move(buffer), aPosition, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(vCurrTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	//eBMFFPROCESSOR_INIT_TIMESCALE
	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_INIT_TIMESCALE);

	vSegDuration = (double)vDuration / (double)vCurrTS;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(0), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((vPosition) * vCurrTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);
	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_TIMESCALE_COMPLETE);
	vPosition += vSegDuration;

	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(0), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(aDuration));
	aSegDuration = (double)aDuration / (double)aCurrTS;
	mAudIsoBmffProcessor->sendSegment(std::move(buffer), aPosition, aSegDuration, 0.0, discontinuous,false, mProcessorFn, ptsError);

	EXPECT_EQ(mAudIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((aPosition) * aCurrTS);
	restampedPTS = mAudIsoBmffProcessor->getSumPTS() - aDuration;
	EXPECT_EQ(restampedPTS, rslt);
	aPosition += aSegDuration;

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vCurrTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, 0, 0.0, discontinuous,true, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_CONTINUE_TIMESCALE);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vDuration), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, vSegDuration, 0.0, discontinuous,false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_TIMESCALE_COMPLETE);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((vPosition) * vCurrTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);
}

//eBMFFPROCESSOR_SCALE_TO_NEW_TIMESCALE - BasePTS will change after discontinuity
TEST_F(IsoBmffProcessorTests, timeScaleTests_3)
{
	std::vector<uint8_t> buffer;
	Box *box = (Box*)(0xdeadbeef);

	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 0, vDuration = 60060, vDurationAfterABR = 48048, currTS = 30000, rslt = 0, restampedPTS = 0;
	double position = 0, vSegDuration = (double)vDuration / (double)currTS;

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(currTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, discontinuous, true, mProcessorFn, ptsError); //fragmentPTSoffset = 0.0

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_INIT_TIMESCALE);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(basePts), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError); //fragmentPTSoffset = 0.0

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((position) * currTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);
	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_TIMESCALE_COMPLETE);

	//eBMFFPROCESSOR_SCALE_TO_NEW_TIMESCALE
	discontinuous = true;
	position += vSegDuration;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(24000), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, discontinuous, true, mProcessorFn, ptsError); //fragmentPTSoffset = 0.0

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_SCALE_TO_NEW_TIMESCALE);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(0), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDurationAfterABR));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError); //fragmentPTSoffset = 0.0

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_TIMESCALE_COMPLETE);
	uint64_t newTS = mIsoBmffProcessor->getCurrentTimeScale();
	rslt = ceil((position) * newTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDurationAfterABR;
	EXPECT_EQ(restampedPTS, rslt);
	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), rslt);
	EXPECT_NE(mIsoBmffProcessor->getBasePTS(), basePts);
}

//eBMFFPROCESSOR_AFTER_ABR_SCALE_TO_NEW_TIMESCALE - Discontinuity (ad->content) and again rampup/down due to curl errors, hence 2 inits will be pushed back to back, BasePTS will be updated
TEST_F(IsoBmffProcessorTests, timeScaleTests_4) {
	std::vector<uint8_t> buffer;
	Box *box = (Box*)(0xdeadbeef);

	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 0, vDuration = 60060, vDurationAfterABR = 48048, currTS = 30000, rslt = 0, restampedPTS = 0;
	double position = 0, vSegDuration = (double)vDuration / (double)currTS;

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(currTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, discontinuous, true, mProcessorFn, ptsError); //fragmentPTSoffset = 0.0

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_INIT_TIMESCALE);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(basePts), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError); //fragmentPTSoffset = 0.0

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((position) * currTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);
	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_TIMESCALE_COMPLETE);

	position += vSegDuration;
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vDuration), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((position) * currTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);
	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_TIMESCALE_COMPLETE);

	discontinuous = true;
	position += vSegDuration;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(24000), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_SCALE_TO_NEW_TIMESCALE);

	//eBMFFPROCESSOR_AFTER_ABR_SCALE_TO_NEW_TIMESCALE
	discontinuous = false;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(24000), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_AFTER_ABR_SCALE_TO_NEW_TIMESCALE);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(0), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDurationAfterABR));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getTimeScaleChangeState(), eBMFFPROCESSOR_TIMESCALE_COMPLETE);
	uint64_t newTS = mIsoBmffProcessor->getCurrentTimeScale();
	rslt = ceil((position) * newTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDurationAfterABR;
	EXPECT_EQ(restampedPTS, rslt);
	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), rslt);
	EXPECT_NE(mIsoBmffProcessor->getBasePTS(), basePts);
}

//Difference in manifest duration vs buffer duration. Player should process the buffer one.
TEST_F(IsoBmffProcessorTests, ptsTests_2)
{
	std::vector<uint8_t> buffer;
	Box *box = (Box*)(0xdeadbeef);

	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 0, vDuration = 60060, /*vDurationAfterABR = 48048,*/ currTS = 30000, rslt = 0, restampedPTS = 0;
	double position = 0, vSegDuration = (double)vDuration / (double)currTS;

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(currTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(basePts), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((position) * currTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);

	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vDuration), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	position += vSegDuration;
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, vSegDuration-1, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((position) * currTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);
}


//Before disc, video ends at x, audio ends at x-1, after disc, both should be in sync and resume from x
TEST_F(IsoBmffProcessorTests, ptsTests_3)
{
	std::vector<uint8_t> buffer;
	Box *box = (Box*)(0xdeadbeef);

	double vPosition = 0, aPosition = 0;
	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 0, vCurrTS = 24000, aCurrTS = 48000, rslt = 0, restampedPTS = 0, vDuration = 48048,  aDuration = 95232, aNewDuration = 96256;
	double vSegDuration = 0, aSegDuration = 0;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(aCurrTS), Return(true)));
	mAudIsoBmffProcessor->sendSegment(std::move(buffer), aPosition, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vCurrTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	vSegDuration = (double)vDuration / (double)vCurrTS;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(basePts), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((vPosition) * vCurrTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);

	aSegDuration = (double)aDuration / (double)aCurrTS;
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(basePts), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(aDuration));
	mAudIsoBmffProcessor->sendSegment(std::move(buffer), aPosition, aSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mAudIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((aPosition) * aCurrTS);
	restampedPTS = mAudIsoBmffProcessor->getSumPTS() - aDuration;
	EXPECT_EQ(restampedPTS, rslt);

	aPosition += aSegDuration;
	vPosition += vSegDuration;
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vDuration), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	rslt = ceil((vPosition) * vCurrTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);

	discontinuous = true;
	vPosition += vSegDuration;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(24000), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	discontinuous = true;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(48000), Return(true)));
	mAudIsoBmffProcessor->sendSegment(std::move(buffer), aPosition, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	discontinuous = false;
	vSegDuration = (double)vDuration / (double)vCurrTS;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(240240), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), vPosition, vSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	rslt = ceil((vPosition) * vCurrTS);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);
	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), rslt);

	aSegDuration = (double)aDuration / (double)aCurrTS;
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(481280), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(aNewDuration));
	mAudIsoBmffProcessor->sendSegment(std::move(buffer), aPosition, aSegDuration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	rslt = ceil((aPosition) * aCurrTS);
	restampedPTS = mAudIsoBmffProcessor->getSumPTS() - aNewDuration;
	EXPECT_NE(restampedPTS, rslt); //Sync the audio PTS with the video pts.
	EXPECT_EQ(mAudIsoBmffProcessor->getBasePTS(), restampedPTS);
}

//Before disc, audio extends ~2s past video. After disc, the new period starts at the video end
//(video is never pushed later, which would freeze it) and audio keeps the source A/V offset.
TEST_F(IsoBmffProcessorTests, ptsTests_AudioLongerThanVideoBeforeDiscontinuity)
{
	std::vector<uint8_t> buffer;
	Box *box = (Box*)(0xdeadbeef);
	bool ptsError = false;
	const uint64_t vTS = 24000, aTS = 48000, vDuration = 48048, aDuration = 96256;
	const uint64_t vSourcePts = 240240, aSourcePts = 481280; // new period source PTS: 10.010s and 10.0267s

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(aTS), Return(true)));
	mAudIsoBmffProcessor->sendSegment(std::vector<uint8_t>(buffer), 0, 0, 0.0, false, true, mProcessorFn, ptsError);
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::vector<uint8_t>(buffer), 0, 0, 0.0, false, true, mProcessorFn, ptsError);

	// Content: one video fragment (ends 2.002s), two audio fragments (end 4.0107s)
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillRepeatedly(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(0), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::vector<uint8_t>(buffer), 0, 2.002, 0.0, false, false, mProcessorFn, ptsError);
	for (uint64_t aPts : {(uint64_t)0, aDuration})
	{
		EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(aPts), Return(true)));
		EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(aDuration));
		mAudIsoBmffProcessor->sendSegment(std::vector<uint8_t>(buffer), (double)aPts / aTS, 2.0053, 0.0, false, false, mProcessorFn, ptsError);
	}
	// Discontinuity (content -> ad)
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::vector<uint8_t>(buffer), 2.002, 0, 0.0, true, true, mProcessorFn, ptsError);
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(aTS), Return(true)));
	mAudIsoBmffProcessor->sendSegment(std::vector<uint8_t>(buffer), 4.0107, 0, 0.0, true, true, mProcessorFn, ptsError);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vSourcePts), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::vector<uint8_t>(buffer), 2.002, 2.002, 0.0, false, false, mProcessorFn, ptsError);

	const uint64_t vRestamped = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(vRestamped, vDuration); // video continues from its own end
	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), vRestamped);

	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(aSourcePts), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(aDuration));
	mAudIsoBmffProcessor->sendSegment(std::vector<uint8_t>(buffer), 4.0107, 2.0053, 0.0, false, false, mProcessorFn, ptsError);

	const uint64_t aRestamped = mAudIsoBmffProcessor->getSumPTS() - aDuration;
	// Same offset applied to both tracks: restamped A/V delta equals source A/V delta
	const double sourceDelta = (double)aSourcePts / aTS - (double)vSourcePts / vTS;
	const double restampedDelta = (double)aRestamped / aTS - (double)vRestamped / vTS;
	EXPECT_NEAR(restampedDelta, sourceDelta, 1.0 / aTS);
}

class IsoBmffProcessorPeriodTests : public IsoBmffProcessorTests
{
	protected:
		static constexpr uint32_t CONTENT_VIDEO_TS{24000};
		static constexpr uint32_t AD_VIDEO_TS{96000};
		static constexpr uint32_t AUDIO_TS{48000};
		Box *mBox{reinterpret_cast<Box*>(0xdeadbeef)};

		void SendInit(IsoBmffProcessor *processor, uint32_t timeScale, double position, bool discontinuity)
		{
			bool ptsError = false;
			EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
			EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(timeScale), Return(true)));
			processor->sendSegment(std::vector<uint8_t>(), position, 0, 0.0, discontinuity, true, mProcessorFn, ptsError);
		}

		/**
		 * @brief Send a media fragment and return its restamped start PTS
		 */
		uint64_t SendMedia(IsoBmffProcessor *processor, uint64_t sourcePts, uint64_t duration, uint32_t timeScale, double position)
		{
			bool ptsError = false;
			EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
			EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillRepeatedly(DoAll(SetArgReferee<1>(0), Return(mBox)));
			EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(sourcePts), Return(true)));
			EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillRepeatedly(SetArgReferee<1>(duration));
			processor->sendSegment(std::vector<uint8_t>(), position, (double)duration / timeScale, 0.0, false, false, mProcessorFn, ptsError);
			return processor->getSumPTS() - duration;
		}

		/**
		 * @brief Content period before the ad break, PTS values from the reported asset:
		 *        video ends at source 1353.352 s, audio runs on to 1356.352 s
		 */
		void SendContentBeforeBreak()
		{
			SendInit(mAudIsoBmffProcessor, AUDIO_TS, 1427.904, false);
			SendInit(mIsoBmffProcessor, CONTENT_VIDEO_TS, 1426.425, false);
			SendMedia(mIsoBmffProcessor, 32432400, 48048, CONTENT_VIDEO_TS, 1426.425);
			SendMedia(mAudIsoBmffProcessor, 64931328, 96768, AUDIO_TS, 1427.904);
			SendMedia(mAudIsoBmffProcessor, 65028096, 76800, AUDIO_TS, 1429.920);
		}
};

//Reported asset: the content resumes after the ad with audio source PTS 3.000 s after video
//(1356.352 vs 1353.352). The same period offset must be applied to both tracks, however
//large the source offset is, so audio stays in sync with video after the break.
TEST_F(IsoBmffProcessorPeriodTests, SourceAVOffsetAfterAdBreakIsKept)
{
	SendContentBeforeBreak();

	// Ad: both tracks start at source PTS 0, video in a new timescale
	SendInit(mIsoBmffProcessor, AD_VIDEO_TS, 1428.427, true);
	SendInit(mAudIsoBmffProcessor, AUDIO_TS, 1431.520, true);
	const uint64_t adVideoStart = SendMedia(mIsoBmffProcessor, 0, 192192, AD_VIDEO_TS, 1428.427);
	const uint64_t adAudioStart = SendMedia(mAudIsoBmffProcessor, 0, 96768, AUDIO_TS, 1431.520);
	EXPECT_NEAR((double)adVideoStart / AD_VIDEO_TS, 1353.352, 1.0 / AD_VIDEO_TS); // video continues from its own end
	EXPECT_NEAR((double)adAudioStart / AUDIO_TS, (double)adVideoStart / AD_VIDEO_TS, 1.0 / AUDIO_TS);

	// Content resumes: each track continues where its own source left off
	SendInit(mIsoBmffProcessor, CONTENT_VIDEO_TS, 1430.429, true);
	SendInit(mAudIsoBmffProcessor, AUDIO_TS, 1433.536, true);
	const uint64_t videoStart = SendMedia(mIsoBmffProcessor, 32480448, 72072, CONTENT_VIDEO_TS, 1430.429);
	const uint64_t audioStart = SendMedia(mAudIsoBmffProcessor, 65104896, 116736, AUDIO_TS, 1433.536);
	EXPECT_NEAR((double)videoStart / CONTENT_VIDEO_TS, (double)adVideoStart / AD_VIDEO_TS + 2.002, 1.0 / CONTENT_VIDEO_TS);
	EXPECT_NEAR((double)audioStart / AUDIO_TS - (double)videoStart / CONTENT_VIDEO_TS, 3.000, 1.0 / AUDIO_TS);
}

//A wake-up of the audio processor that was not preceded by a fresh setRestampBasePTS() from
//video (abort, unpaired discontinuity) must not reuse the previous period's video reference.
TEST_F(IsoBmffProcessorPeriodTests, VideoReferenceIsSingleUse)
{
	SendContentBeforeBreak();

	SendInit(mIsoBmffProcessor, AD_VIDEO_TS, 1428.427, true);
	SendInit(mAudIsoBmffProcessor, AUDIO_TS, 1431.520, true);
	SendMedia(mIsoBmffProcessor, 0, 192192, AD_VIDEO_TS, 1428.427);
	SendMedia(mAudIsoBmffProcessor, 0, 96768, AUDIO_TS, 1431.520);
	const uint64_t audioBase = mAudIsoBmffProcessor->getBasePTS();

	// Audio reaches the next discontinuity first and is released without a new video reference.
	// Its source PTS is 5 s after the previous video reference: reusing it would shift audio by 5 s.
	SendInit(mAudIsoBmffProcessor, AUDIO_TS, 1433.536, true);
	std::atomic<bool> released{false};
	std::thread waker([this, &released] {
		while (!released)
		{
			mAudIsoBmffProcessor->abortWaitForVideoPTS();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	});
	const uint64_t audioStart = SendMedia(mAudIsoBmffProcessor, 5 * AUDIO_TS, 96768, AUDIO_TS, 1433.536);
	released = true;
	waker.join();

	const uint64_t expectedWithoutOffset = (uint64_t)ceil(((double)audioBase / AD_VIDEO_TS) * AUDIO_TS);
	EXPECT_EQ(audioStart, expectedWithoutOffset);
}


//Dup video fragments
TEST_F(IsoBmffProcessorTests, ptsTests_4)
{
	std::vector<uint8_t> buffer;
	Box *box = (Box*)(0xdeadbeef);

	double position = 0, duration = 0;
	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 0, vCurrTS = 24000, rslt = 0, restampedPTS = 0, vDuration = 48048;
	duration = (double) vDuration / (double)vCurrTS;
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vCurrTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	rslt = ceil((position) * vCurrTS);
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(basePts), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt);

	position += duration;
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vDuration), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	rslt = ceil((position) * vCurrTS);
	EXPECT_EQ(mIsoBmffProcessor->getBasePTS(), basePts);
	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt); //Both fragments are of same duration and timescale

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillRepeatedly(DoAll(SetArgReferee<0>(24000), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), 0, 0, 0.0, discontinuous, true, mProcessorFn, ptsError);

	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillRepeatedly(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillRepeatedly(DoAll(SetArgReferee<0>(vDuration), Return(true)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getBox(_, TypedEq<size_t&>(0))).WillOnce(DoAll(SetArgReferee<1>(0), Return(box)));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getSampleDuration(_,_)).WillOnce(SetArgReferee<1>(vDuration));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	restampedPTS = mIsoBmffProcessor->getSumPTS() - vDuration;
	EXPECT_EQ(restampedPTS, rslt); // Restamped PTS will not update on dup fragment
}
// Validates the scenario where PTM and Restamp are both on
TEST_F(IsoBmffProcessorTests, PTMOnRestampOnTest)
{
	// With restamp config enabled, PTM should be disabled
	IsoBmffProcessor *processor = new IsoBmffProcessor(mPrivateInstanceAAMP, nullptr, eBMFFPROCESSOR_TYPE_AUDIO, true /* passThrough */,nullptr,nullptr);
	EXPECT_EQ(processor->getPassThroughMode(), false);
	delete processor;
}

//Verifies getPTSRestampStatus returns false when PTS restamping is disabled at construction
TEST_F(IsoBmffProcessorPTMTests, getPTSRestampStatus_FalseWhenRestampDisabled)
{
	EXPECT_FALSE(mIsoBmffProcessor->getPTSRestampStatus());
}
// Validates the sendSegment calls with PTM enabled and restamp disabled
TEST_F(IsoBmffProcessorPTMTests, passThroughTests1)
{
	std::vector<uint8_t> buffer;
	const char* sampleData = "SampleData";
	buffer.assign(sampleData, sampleData + strlen(sampleData)); // Dummy data to simulate a buffer

	double position = 0, duration = 0;
	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 240000;
	uint32_t vCurrTS = 24000;

	// 3 sendSegment calls and configured with HLS_MP4 content type.
	// WillRepeatedly(Return(true)) is needed so that the bool result of
	// SendStreamCopy propagates correctly into sendSegment()'s return value.
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamCopy(_, _, _, _, _)).Times(3).WillRepeatedly(Return(true));

	// Expecting the timescale to be read first
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(vCurrTS), Return(true)));

	EXPECT_CALL(*g_mockPrivateInstanceAAMP,ProcessID3Metadata(_,_,_))
			.Times(3);
	bool ret = mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, true, mProcessorFn, ptsError);
	EXPECT_TRUE(ret);

	// Expecting the base PTS to be read
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillOnce(DoAll(SetArgReferee<0>(basePts), Return(true)));

	// Repopulate after the previous std::move left buffer in a moved-from state.
	buffer.assign(sampleData, sampleData + strlen(sampleData));
	ret = mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);
	EXPECT_TRUE(ret);

	// Not expecting any more calls to parse buffer
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).Times(0);

	buffer.assign(sampleData, sampleData + strlen(sampleData));
	ret = mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);
	EXPECT_TRUE(ret);

}

// sendSegment must return false when the sink rejects the buffer (SendStreamCopy returns false)
TEST_F(IsoBmffProcessorPTMTests, sendSegmentReturnsFalse_WhenSendStreamCopyFails)
{
	std::vector<uint8_t> buffer;
	const char* sampleData = "SampleData";
	buffer.assign(sampleData, sampleData + strlen(sampleData));

	double position = 0, duration = 2.0;
	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 240000;
	uint32_t vCurrTS = 24000;

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, ProcessID3Metadata(_, _, _)).Times(AnyNumber());

	// First two injections succeed; the third (the case under test) fails
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamCopy(_, _, _, _, _))
		.WillOnce(Return(true))   // init segment injection
		.WillOnce(Return(true))   // first data fragment injection
		.WillOnce(Return(false)); // negative case: sink unavailable / rejects buffer

	// Step 1: process init segment
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(vCurrTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, true, mProcessorFn, ptsError);

	// Step 2: first data fragment — advances initSegmentProcessComplete.
	// Repopulate after the previous std::move left buffer in a moved-from state.
	buffer.assign(sampleData, sampleData + strlen(sampleData));
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillOnce(DoAll(SetArgReferee<0>(basePts), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	// Step 3: injection fails — sendSegment must propagate the failure.
	// Repopulate so step 3 exercises the same non-empty input path as steps 1 and 2.
	buffer.assign(sampleData, sampleData + strlen(sampleData));
	bool ret = mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);
	EXPECT_FALSE(ret);
}

// sendSegment must return false and must not call into the sink when the buffer is empty
TEST_F(IsoBmffProcessorPTMTests, sendSegmentReturnsFalse_WhenBufferIsEmpty)
{
	std::vector<uint8_t> buffer;
	const char* sampleData = "SampleData";
	buffer.assign(sampleData, sampleData + strlen(sampleData));

	double position = 0, duration = 2.0;
	bool discontinuous = false, ptsError = false;
	uint64_t basePts = 240000;
	uint32_t vCurrTS = 24000;

	EXPECT_CALL(*g_mockPrivateInstanceAAMP, ProcessID3Metadata(_, _, _)).Times(AnyNumber());

	// Exactly two injections during setup; the empty-buffer call must not trigger a third
	EXPECT_CALL(*g_mockPrivateInstanceAAMP, SendStreamCopy(_, _, _, _, _))
		.WillOnce(Return(true))
		.WillOnce(Return(true));

	// Step 1: process init segment
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(true));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getTimeScale(_)).WillOnce(DoAll(SetArgReferee<0>(vCurrTS), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, true, mProcessorFn, ptsError);

	// Step 2: first data fragment — advances initSegmentProcessComplete
	EXPECT_CALL(*g_mockIsoBmffBuffer, isInitSegment()).WillOnce(Return(false));
	EXPECT_CALL(*g_mockIsoBmffBuffer, getFirstPTS(_)).WillOnce(DoAll(SetArgReferee<0>(basePts), Return(true)));
	mIsoBmffProcessor->sendSegment(std::move(buffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);

	// Step 3: empty buffer — sendStream must reject without calling SendStreamCopy
	std::vector<uint8_t> emptyBuffer{};
	bool ret = mIsoBmffProcessor->sendSegment(std::move(emptyBuffer), position, duration, 0.0, discontinuous, false, mProcessorFn, ptsError);
	EXPECT_FALSE(ret);
	// The Times(2) constraint on SendStreamCopy above verifies no extra injection occurred
}
