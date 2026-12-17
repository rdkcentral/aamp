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

#include <gtest/gtest.h>
#include "AampEventManager.h"
#include "AampEventListener.h"

#include "AampEvent.h"
using namespace testing;
using namespace std;

AampConfig *gpGlobalConfig{nullptr};

const std::string session_id {"6e3c49cb-6254-4324-9f5e-bddef465bdff"};

class AampEventManagerTest : public Test {
protected:
    class TestableAampEventManager : public AampEventManager{
        public:
            TestableAampEventManager() : AampEventManager(-1)
            {
            }
            void CallSetCallbackAsDispatched(guint id)
            {
                SetCallbackAsDispatched(id);
            }
            void CallSetCallbackAsPending(guint id)
            {
                SetCallbackAsPending(id);
            }
            guint CallGetSourceID()
            {
                return GetSourceID();
            }
            void CallSendEventASync(const AAMPEventPtr &eventData)
            {
                SendEventAsync(eventData);
            }
            void CallSendEventSync(const AAMPEventPtr &eventData)
            {
                SendEventSync(eventData);
            }
            void CallAsyncEvent()
            {
                AsyncEvent();
            }
    };
    void SetUp() override {
        handler = new TestableAampEventManager();
        eventListener = std::make_shared<AbstractEventListener>();
    }
    void TearDown() override {
    delete handler;
    handler = nullptr;
    }
public:
    std::shared_ptr<EventListener> eventListener;

    TestableAampEventManager *handler;

    class AbstractEventListener : public EventListener
    {
        public:
        void SendEvent(const AAMPEventPtr &event){
            
        }
    };
    AbstractEventListener abstractlistener; 
};
TEST_F(AampEventManagerTest, SetCallbackAsDispatchedTest)
{
    guint id = 10;
    handler->CallSetCallbackAsDispatched(id);
}
TEST_F(AampEventManagerTest, SetCallbackAsPendingTest)
{
    handler->CallSetCallbackAsPending(10);
}
TEST_F(AampEventManagerTest, CallGetSourceIDTest)
{
    EXPECT_EQ(handler->CallGetSourceID(),0);
}
TEST_F(AampEventManagerTest, CallSendEventAsyncTest1)
{
    AAMPEventPtr eventData;
    eventData = std::make_shared<AAMPEventObject>(AAMP_EVENT_TUNED, session_id);
    handler->CallSendEventASync(eventData);
}
TEST_F(AampEventManagerTest, CallSendEventsyncTest1)
{
    AAMPEventPtr eventData;
    eventData = std::make_shared<AAMPEventObject>(AAMP_EVENT_TUNED, session_id);
    handler->CallSendEventSync(eventData);
}

TEST_F(AampEventManagerTest, CallAsyncEventTest1)
{
    handler->CallAsyncEvent();
}
TEST_F(AampEventManagerTest, IsEventListenerAvailableTest)
{	
	//Arrange: varible declaration
	for(int i= AAMP_EVENT_ALL_EVENTS ; i<= AAMP_MAX_NUM_EVENTS ;i++)
	{
	//Act: call the IsEventListenerAvailable function
	bool val = handler->IsEventListenerAvailable(AAMPEventType(i));
	// Assert:check for the value
	EXPECT_FALSE(val);
	}
}

TEST_F(AampEventManagerTest, SetFakeTuneFlagTest1)
{
	//Arrange:variable declaration
	bool FakeTune=true;
	// Act:call the SetFakeTuneFlag function
	handler->SetFakeTuneFlag(FakeTune);
}
TEST_F(AampEventManagerTest, SetFakeTuneFlagTest2)
{
	//Arrange:variable declaration
	bool FakeTune=false;
	// Act:call the SetFakeTuneFlag function
	handler->SetFakeTuneFlag(FakeTune);
}
TEST_F(AampEventManagerTest, SetAsyncTuneStateTest1)
{
	// Act: call the SetAsyncTuneState function
	handler->SetAsyncTuneState(true);
}
TEST_F(AampEventManagerTest, SetAsyncTuneStateTest2)
{
	// Act: call the SetAsyncTuneState function
	handler->SetAsyncTuneState(false);
}
TEST_F(AampEventManagerTest,AddRawListenerForAllEventsTest1)
{
	//Arrange:declare the variable with size
	handler->AddEventListener(AAMP_EVENT_ALL_EVENTS, eventListener.get());
}
TEST_F(AampEventManagerTest,AddRawListenerForAllEventsTest2)
{
	handler->AddEventListener(AAMP_EVENT_ALL_EVENTS, &abstractlistener);
}
TEST_F(AampEventManagerTest,AddEventListenerTest)
{
	handler->AddEventListener(AAMP_EVENT_ALL_EVENTS,eventListener);
}

TEST_F(AampEventManagerTest, RemoveRawListenerForAllEventsTest1)
{
	//Act: call the removeEventlistener function
    eventListener = nullptr;
	handler->RemoveEventListener(AAMP_EVENT_ALL_EVENTS, eventListener.get());
}
TEST_F(AampEventManagerTest, RemoveRawListenerForAllEventsTest2)
{ 
	handler->RemoveEventListener(AAMP_EVENT_ALL_EVENTS, &abstractlistener);
}
TEST_F(AampEventManagerTest,FlushPendingEventsTest)
{

    //Arrange:declare the variable with size
    handler->AddEventListener(AAMP_EVENT_ALL_EVENTS, eventListener.get());

    for(int i= AAMP_EVENT_ALL_EVENTS ; i< AAMP_MAX_NUM_EVENTS ;i++)
    {
    handler->AddEventListener(AAMPEventType(i),eventListener);
    }
    // Act:call the FlushPendingEvents
    handler->FlushPendingEvents();
}


TEST_F(AampEventManagerTest,AddEventListenerTest_1)
{
    for(int i= AAMP_EVENT_ALL_EVENTS ; i< AAMP_MAX_NUM_EVENTS ;i++)
    {
    handler->AddEventListener(AAMPEventType(i),eventListener);
    }
}

TEST_F(AampEventManagerTest, SendEventTest_1)
{
    //Arrange:variable declaration
    AAMPEventPtr evntPtr= std::make_shared<AAMPEventObject>(AAMP_EVENT_EOS, session_id);
    for(int i= AAMP_EVENT_DEFAULT_MODE ; i<= AAMP_EVENT_ASYNC_MODE ;i++)
    {
    // Act: call the SendEvent function
    handler->SendEvent(evntPtr,AAMPEventMode(i));
    }
}

TEST_F(AampEventManagerTest, SendEventTest_2)
{
    AAMPEventPtr evntPtr= std::make_shared<AAMPEventObject>(AAMP_EVENT_EOS, session_id);
    handler->SendEvent(evntPtr,(AAMPEventMode)4);
}

TEST_F(AampEventManagerTest, RemoveRawListenerForAllEventsTest_1)
{
    //Act: call the removeEventlistener function
    handler->RemoveEventListener(AAMP_EVENT_ALL_EVENTS, eventListener.get());

    for(int i= AAMP_EVENT_ALL_EVENTS ; i< AAMP_MAX_NUM_EVENTS ;i++)
    {
    //Act: call the removeEventlistener function
    handler->RemoveEventListener(AAMPEventType(i),eventListener);
    }
}

TEST_F(AampEventManagerTest, IsSpecificEventListenerAvailableTest_1)
{
    //Arrange: varible declaration
    for(int i= AAMP_EVENT_ALL_EVENTS ; i< AAMP_MAX_NUM_EVENTS ;i++)
    {
    //Act: call the IsSpecificEventListenerAvailable function
    bool val = handler->IsSpecificEventListenerAvailable(AAMPEventType(i));
    // Assert:check for the bool value
    EXPECT_FALSE(val);
    }
}

class RecordingEventListener : public EventListener
{
public:
    RecordingEventListener(int id, std::vector<int> &log) : mId(id), mLog(log) {}
    void SendEvent(const AAMPEventPtr &event) override { mLog.push_back(mId); }
private:
    int mId;
    std::vector<int> &mLog;
};

TEST_F(AampEventManagerTest, SendEventSyncDispatchOrderAndRemoval)
{
    std::vector<int> log;
    RecordingEventListener all1(1, log), all2(2, log), specific3(3, log), other4(4, log);
    auto specific5 = std::make_shared<RecordingEventListener>(5, log);

    handler->AddEventListener(AAMP_EVENT_ALL_EVENTS, &all1);
    handler->AddEventListener(AAMP_EVENT_EOS, &specific3);
    handler->AddEventListener(AAMP_EVENT_ALL_EVENTS, &all2);
    handler->AddEventListener(AAMP_EVENT_EOS, specific5);
    handler->AddEventListener(AAMP_EVENT_TUNED, &other4);
    EXPECT_TRUE(handler->IsSpecificEventListenerAvailable(AAMP_EVENT_EOS));
    EXPECT_FALSE(handler->IsSpecificEventListenerAvailable(AAMP_EVENT_PROGRESS));
    EXPECT_TRUE(handler->IsEventListenerAvailable(AAMP_EVENT_PROGRESS));

    AAMPEventPtr eos = std::make_shared<AAMPEventObject>(AAMP_EVENT_EOS, session_id);
    handler->CallSendEventSync(eos);
    // "all events" listeners first, then type-specific, each in registration order
    EXPECT_EQ(log, (std::vector<int>{1, 2, 3, 5}));

    // Removal only affects the given event type and removes one registration
    log.clear();
    handler->AddEventListener(AAMP_EVENT_EOS, &specific3);
    handler->RemoveEventListener(AAMP_EVENT_ALL_EVENTS, &specific3);
    handler->RemoveEventListener(AAMP_EVENT_EOS, &specific3);
    handler->RemoveEventListener(AAMP_EVENT_EOS, specific5);
    handler->RemoveEventListener(AAMP_EVENT_ALL_EVENTS, &all1);
    handler->CallSendEventSync(eos);
    EXPECT_EQ(log, (std::vector<int>{2, 3}));

    handler->RemoveEventListener(AAMP_EVENT_ALL_EVENTS, &all2);
    handler->RemoveEventListener(AAMP_EVENT_EOS, &specific3);
    handler->RemoveEventListener(AAMP_EVENT_TUNED, &other4);
    EXPECT_FALSE(handler->IsEventListenerAvailable(AAMP_EVENT_EOS));
}
