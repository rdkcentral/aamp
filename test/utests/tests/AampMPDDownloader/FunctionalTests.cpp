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
#include <gmock/gmock.h>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include "downloader/AampCurlDownloader.h"
#include "AampMPDDownloader.h"
#include "AampDefine.h"
#include "AampConfig.h"
#include "AampLogManager.h"
#include "priv_aamp.h"
#include "MockCurl.h"
#include <thread>
#include <unistd.h>
#include <atomic>

using ::testing::_;
using ::testing::An;
using ::testing::DoAll;
using ::testing::Invoke;
using ::testing::Return;
using ::testing::SetArgReferee;
using ::testing::WithParamInterface;

AampConfig *gpGlobalConfig{nullptr};


std::string url1 = "https://example.com/VideoTestStream/xyz.mpd";
std::string url2 = "http://example.com/Content/CMAF_S2-CTR-4s-v2/Live/channel(exampleChannel)/60_master_2hr.m3u8?c3.ri=example-ri&audio=all&subtitle=all&forcedNarrative=true";
std::string url3 = "https://example-livesim.org/livesim/Manifest.mpd";
std::string url4 = "https://example.com/GOLFD_HD_NAT_16403_0_example.mpd";

static const char kLiveMpdManifest[] =
R"(<?xml version="1.0" encoding="UTF-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="dynamic" profiles="urn:mpeg:dash:profile:isoff-live:2011" minBufferTime="PT2.000S" maxSegmentDuration="PT0H0M1.92S" minimumUpdatePeriod="PT0.5S" availabilityStartTime="1977-05-25T18:00:00.000Z" timeShiftBufferDepth="PT0H0M30.000S" publishTime="2024-11-08T12:53:09.725Z">
    <Period id="901591170" start="PT416006H37M27.854S">
        <AdaptationSet id="2" contentType="video" mimeType="video/mp4" segmentAlignment="true" startWithSAP="1">
            <Role schemeIdUri="urn:mpeg:dash:role:2011" value="main"/>
            <SegmentTemplate initialization="init-$RepresentationID$.mp4" media="seg-$Number$.m4s" timescale="90000" startNumber="901599260" presentationTimeOffset="20213">
                <SegmentTimeline>
                    <S t="1377581813" d="172800" r="14"/>
                </SegmentTimeline>
            </SegmentTemplate>
            <Representation id="root_video4" bandwidth="562800" codecs="hvc1.1.6.L63.90" width="640" height="360" frameRate="25000/1000"/>
        </AdaptationSet>
    </Period>
</MPD>
)";

class FunctionalTests : public ::testing::Test
{
protected:
    AampMPDDownloader *mAampMPDDownloader = nullptr;
    std::string appName;
    ManifestDownloadConfigPtr mpdDnldCfg;
    ManifestDownloadResponsePtr dnldManifest;
    PrivateInstanceAAMP *mPrivateInstanceAAMP1{};
    std::unique_ptr<::testing::NiceMock<MockCurl>> mCurlMock;
    std::mutex mCurlMockMutex;
    std::condition_variable mCurlMockCond;
    bool mCurlPerformEntered = false;
    bool mReleaseCurlPerform = false;
    const void *mCurlProgressData = nullptr;
    curl_progress_callback_t mCurlProgressCallback = nullptr;
    int mCurlProgressResult = -1;

    void SetUp() override
    {
        mAampMPDDownloader = new AampMPDDownloader();
    }

    void TearDown() override
    {
        {
            std::lock_guard<std::mutex> lock(mCurlMockMutex);
            mReleaseCurlPerform = true;
        }
        mCurlMockCond.notify_all();
        delete mAampMPDDownloader;
        mAampMPDDownloader = nullptr;
        if(mCurlMock)
        {
            g_mockCurl = nullptr;
            mCurlMock.reset();
        }
    }

    void UseMockCurl()
    {
        mCurlMock = std::make_unique<::testing::NiceMock<MockCurl>>();
        g_mockCurl = mCurlMock.get();
    }

    void CaptureCurlProgressCallback(CURL *curlHandle)
    {
        EXPECT_CALL(*mCurlMock, curl_easy_setopt_ptr(curlHandle, CURLOPT_PROGRESSDATA, ::testing::_))
            .Times(::testing::AnyNumber())
            .WillRepeatedly(::testing::Invoke([this](CURL *, CURLoption, const void *data)
            {
                mCurlProgressData = data;
                return CURLE_OK;
            }));
        EXPECT_CALL(*mCurlMock, curl_easy_setopt_func_xferinfo(curlHandle, CURLOPT_XFERINFOFUNCTION, ::testing::_))
            .Times(::testing::AnyNumber())
            .WillRepeatedly(::testing::Invoke([this](CURL *, CURLoption, curl_progress_callback_t callback)
            {
                mCurlProgressCallback = callback;
                return CURLE_OK;
            }));
    }

public:
    int mLatencyValue;
};

TEST_F(FunctionalTests, AampMPDDownloader_PreInitTest_1)
{
    EXPECT_NO_THROW(mAampMPDDownloader->SetNetworkTimeout(5));
    EXPECT_NO_THROW(mAampMPDDownloader->SetStallTimeout(5));
    EXPECT_NO_THROW(mAampMPDDownloader->SetStartTimeout(5));
    EXPECT_NO_THROW(mAampMPDDownloader->Release());
    EXPECT_NO_THROW(mAampMPDDownloader->Start());
}

TEST_F(FunctionalTests, AampMPDDownloader_PreInitTest_2)
{
    // EXPECT_NO_THROW(mAampMPDDownloader->Initialize(nullptr));
    std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
    EXPECT_NO_THROW(mAampMPDDownloader->Initialize(inpData));
    EXPECT_NO_THROW(mAampMPDDownloader->Start());

    inpData->mTuneUrl = url1;
    inpData->mDnldConfig->bNeedDownloadMetrics = true;
    EXPECT_NO_THROW(mAampMPDDownloader->Initialize(inpData));
    EXPECT_NO_THROW(mAampMPDDownloader->Start());
    EXPECT_NO_THROW(mAampMPDDownloader->Release());
}

TEST_F(FunctionalTests, AampMPDDownloader_PreInitTest_3)
{
    // VOD Test
    std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
    inpData->mTuneUrl = url2;
    inpData->mDnldConfig->bNeedDownloadMetrics = true;
    EXPECT_NO_THROW(mAampMPDDownloader->Initialize(inpData));
    EXPECT_NO_THROW(mAampMPDDownloader->Start());
    EXPECT_NO_THROW(mAampMPDDownloader->Release());
}
// Commented below tests to avoid more wait duaration
#if 0
TEST_F(FunctionalTests, AampMPDDownloader_PreInitTest_4)
{
	ManifestDownloadResponsePtr respData = MakeSharedManifestDownloadResponsePtr();
	// Live Test
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig> (-1);
	inpData->mTuneUrl = url1;
	inpData->mDnldConfig->bNeedDownloadMetrics = true;
	EXPECT_NO_THROW(mAampMPDDownloader->Initialize(inpData));
	EXPECT_NO_THROW(mAampMPDDownloader->Start());
	sleep(20);
        AAMPStatusType errVal = AAMPStatusType::eAAMPSTATUS_OK;
        bool bWait = true;
        int iWaitDuration = 50;
        respData = mAampMPDDownloader->GetManifest(bWait, iWaitDuration);
        EXPECT_NE(respData->mMPDInstance, nullptr);
        EXPECT_NO_THROW(mAampMPDDownloader->Release());

}

TEST_F(FunctionalTests, AampMPDDownloader_PreInitTest_5)
{
	ManifestDownloadResponsePtr respData = MakeSharedManifestDownloadResponsePtr();
        // Live Test
        std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig> (-1);
        inpData->mTuneUrl = url3;
        inpData->mDnldConfig->bNeedDownloadMetrics = true;
        EXPECT_NO_THROW(mAampMPDDownloader->Initialize(inpData));
        EXPECT_NO_THROW(mAampMPDDownloader->Start());
        sleep(5);
        // Call GetManifest function
        AAMPStatusType errVal = AAMPStatusType::eAAMPSTATUS_OK;
        bool bWait = true;
        int iWaitDuration = 50;
        respData = mAampMPDDownloader->GetManifest(bWait, iWaitDuration);

        // Check if manifest is valid
        EXPECT_NE(respData->mMPDInstance, nullptr);

        EXPECT_NO_THROW(mAampMPDDownloader->Release());
}


TEST_F(FunctionalTests, AampMPDDownloader_PushDownloadDataToQueue)
{
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig> (-1);
	ManifestDownloadResponsePtr respData = nullptr;
	ManifestDownloadResponsePtr respData1 = nullptr;
	//1st mMPDData
	inpData->mTuneUrl = url4;
	inpData->mDnldConfig->bNeedDownloadMetrics = true;
        mAampMPDDownloader->Initialize(inpData);
        mAampMPDDownloader->Start();
	sleep(2);
	AAMPStatusType errVal = AAMPStatusType::eAAMPSTATUS_OK;
        bool bWait = true;
        int iWaitDuration = 50;
        respData = mAampMPDDownloader->GetManifest(bWait, iWaitDuration);
	printf("After First GetManifest\n");
        // Check if manifest is valid
        EXPECT_NE(respData->mMPDInstance, nullptr);

	iWaitDuration = 3000;
        respData1 = mAampMPDDownloader->GetManifest(bWait, iWaitDuration);

        // Check if manifest is valid
        //EXPECT_NE(respData->mMPDInstance, respData1->mMPDInstance);

	mAampMPDDownloader->Release();
}
#endif
TEST_F(FunctionalTests, InitializeWithValidConfig)
{
    EXPECT_NO_THROW(mAampMPDDownloader->Initialize(mpdDnldCfg, appName));
}

TEST_F(FunctionalTests, InitializeWithNullConfig)
{
    ManifestDownloadConfigPtr nullCfg = nullptr;
    mAampMPDDownloader->Initialize(nullCfg, appName);
}

TEST_F(FunctionalTests, SetBufferAvailabilityTest)
{
    int expectedLatency = 100;
    EXPECT_NO_THROW(mAampMPDDownloader->SetBufferAvailability(expectedLatency));
}

TEST_F(FunctionalTests, SetBufferAvailability)
{
    int durationMilliSec = 1000;
    mAampMPDDownloader->SetBufferAvailability(durationMilliSec);
}

TEST_F(FunctionalTests, GetManifestWhenNotReleased)
{
    ManifestDownloadResponsePtr response = mAampMPDDownloader->GetManifest(false, 1000, -1);
    ASSERT_EQ(response->mMPDStatus, AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR);
}

TEST_F(FunctionalTests, GetManifestWithHttpErrorSimulation)
{
    ManifestDownloadResponsePtr respPtr = mAampMPDDownloader->GetManifest(false, 1000, 404);
    ASSERT_EQ(respPtr->mMPDDownloadResponse->iHttpRetValue, 0);
}

TEST_F(FunctionalTests, GetManifestWithWaitTimeout)
{
    ManifestDownloadResponsePtr response = mAampMPDDownloader->GetManifest(true, 1000, -1);
    ASSERT_EQ(response->mMPDDownloadResponse->iHttpRetValue, 0);
}

TEST_F(FunctionalTests, IsMPDLowLatencyWithData)
{
    AampLLDashServiceData llDashData;
    llDashData.lowLatencyMode = true;
    AampLLDashServiceData resultLLDashData;
    bool retVal = mAampMPDDownloader->IsMPDLowLatency(resultLLDashData);
}

TEST_F(FunctionalTests, IsMPDLowLatencyWithoutData)
{
    AampLLDashServiceData resultLLDashData;
    bool retVal = mAampMPDDownloader->IsMPDLowLatency(resultLLDashData);
    ASSERT_FALSE(retVal);
    ASSERT_EQ(resultLLDashData.lowLatencyMode, false);
}

TEST_F(FunctionalTests, ParseMpdDocumentTest)
{
    _manifestDownloadResponse response;
    std::string sampleMpdString = "<MPD>...</MPD>";
    response.parseMpdDocument();
}

TEST_F(FunctionalTests, CloneTest)
{
    _manifestDownloadResponse originalResponse;
    std::shared_ptr<_manifestDownloadResponse> clonedResponse = originalResponse.clone();
}

TEST_F(FunctionalTests, ShowFunctionTest)
{
    _manifestDownloadResponse originalResponse;
    originalResponse.show();
}

TEST_F(FunctionalTests, UnRegisterCallbackTest)
{
    mAampMPDDownloader->UnRegisterCallback();
}

TEST_F(FunctionalTests, RegisterCallbackTest)
{
    ManifestUpdateCallbackFunc callback = NULL;
    void *callbackArg = NULL;
    EXPECT_NO_THROW(mAampMPDDownloader->RegisterCallback(callback, callbackArg));
}

TEST_F(FunctionalTests, SetStallTimeout1)
{
    EXPECT_NO_THROW(mAampMPDDownloader->SetStallTimeout(5));
}

TEST_F(FunctionalTests, ParseMpdDocumentTest1)
{
    ManifestDownloadResponsePtr manifestResponse = std::make_shared<_manifestDownloadResponse>();
    EXPECT_NO_THROW(manifestResponse->parseMpdDocument());
}

TEST_F(FunctionalTests, AampMPDDownloader_PreInitTest_6)
{
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig> (-1);
	inpData->mPreProcessedManifest = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<MPD xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"";
	if(!inpData->mPreProcessedManifest.empty())
	{
		EXPECT_NO_THROW(mAampMPDDownloader->Initialize(inpData, appName, [this]() -> std::pair<std::string,int> {
			return mPrivateInstanceAAMP1->SendManifestPreProcessEvent();
		}));
	}
	else
	{
		EXPECT_NO_THROW(mAampMPDDownloader->Initialize(inpData));
	}
	EXPECT_NO_THROW(mAampMPDDownloader->Start());
	EXPECT_NO_THROW(mAampMPDDownloader->Release());
}

TEST_F(FunctionalTests, AampMPDDownloader_NotifyLockup)
{
    std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
    EXPECT_NO_THROW(mAampMPDDownloader->Initialize(inpData));
//    EXPECT_NO_THROW(mAampMPDDownloader->Start());
	
	EXPECT_NO_THROW(mAampMPDDownloader->RegisterCallback( [](void *arg){ ASSERT_TRUE(0); }, NULL));
	usleep(100000); // allow thread to start

	EXPECT_NO_THROW(mAampMPDDownloader->UnRegisterCallback());
	EXPECT_NO_THROW(mAampMPDDownloader->Release());
}

TEST_F(FunctionalTests, AampMPDDownloader_RequestStopPreservesLastManifest)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mPreProcessedManifest = kLiveMpdManifest;
	mAampMPDDownloader->Initialize(inpData, appName);
	mAampMPDDownloader->Start();

	auto firstManifest = mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_TRUE(firstManifest != nullptr);
	ASSERT_EQ(AAMPStatusType::eAAMPSTATUS_OK, firstManifest->mMPDStatus);

	mAampMPDDownloader->RequestStop();
	EXPECT_TRUE(mAampMPDDownloader->IsDownloaderDisabled());

	auto stoppedManifest = mAampMPDDownloader->GetManifest(false, 0);
	ASSERT_TRUE(stoppedManifest != nullptr);
	EXPECT_EQ(AAMPStatusType::eAAMPSTATUS_OK, stoppedManifest->mMPDStatus);
	EXPECT_EQ(std::string(kLiveMpdManifest),
			  stoppedManifest->mMPDDownloadResponse->getString());

	mAampMPDDownloader->Release();
}

TEST_F(FunctionalTests, AampMPDDownloader_RequestStopWakesManifestWaiter)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	mAampMPDDownloader->Initialize(inpData, appName);

	std::promise<void> waiterStarted;
	auto waiterStartedFuture = waiterStarted.get_future();
	auto waiter = std::async(std::launch::async, [this, &waiterStarted]()
	{
		waiterStarted.set_value();
		return mAampMPDDownloader->GetManifest(true, 2000);
	});
	waiterStartedFuture.wait();
	EXPECT_EQ(std::future_status::timeout,
			  waiter.wait_for(std::chrono::milliseconds(50)));

	mAampMPDDownloader->RequestStop();
	auto waiterStatus = waiter.wait_for(std::chrono::milliseconds(500));
	if(waiterStatus != std::future_status::ready)
	{
		mAampMPDDownloader->Release();
	}
	EXPECT_EQ(std::future_status::ready, waiterStatus);

	auto response = waiter.get();
	ASSERT_TRUE(response != nullptr);
	EXPECT_EQ(CURLE_ABORTED_BY_CALLBACK,
			  response->mMPDDownloadResponse->iHttpRetValue);

	mAampMPDDownloader->Release();
}

TEST_F(FunctionalTests, AampMPDDownloader_RequestStopDoesNotWaitForNotificationCallback)
{
	struct CallbackGate
	{
		std::mutex mutex;
		std::condition_variable condition;
		bool entered = false;
		bool release = false;
	} callbackGate;

	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mPreProcessedManifest = kLiveMpdManifest;
	mAampMPDDownloader->Initialize(inpData, appName);
	mAampMPDDownloader->RegisterCallback([](void *arg)
	{
		auto *gate = static_cast<CallbackGate *>(arg);
		std::unique_lock<std::mutex> lock(gate->mutex);
		gate->entered = true;
		gate->condition.notify_all();
		gate->condition.wait(lock, [gate]() { return gate->release; });
	}, &callbackGate);
	mAampMPDDownloader->Start();

	auto firstManifest = mAampMPDDownloader->GetManifest(true, 2000);
	if(!firstManifest || firstManifest->mMPDStatus != AAMPStatusType::eAAMPSTATUS_OK)
	{
		{
			std::lock_guard<std::mutex> lock(callbackGate.mutex);
			callbackGate.release = true;
		}
		callbackGate.condition.notify_all();
		mAampMPDDownloader->Release();
	}
	ASSERT_TRUE(firstManifest != nullptr);
	ASSERT_EQ(AAMPStatusType::eAAMPSTATUS_OK, firstManifest->mMPDStatus);

	bool callbackEntered;
	{
		std::unique_lock<std::mutex> lock(callbackGate.mutex);
		callbackEntered = callbackGate.condition.wait_for(
			lock, std::chrono::seconds(2), [&callbackGate]() { return callbackGate.entered; });
	}
	if(!callbackEntered)
	{
		{
			std::lock_guard<std::mutex> lock(callbackGate.mutex);
			callbackGate.release = true;
		}
		callbackGate.condition.notify_all();
		mAampMPDDownloader->Release();
		ADD_FAILURE() << "The manifest notification callback did not start";
		return;
	}

	std::atomic<bool> stopReturned{false};
	std::thread stopThread([this, &stopReturned]()
	{
		mAampMPDDownloader->RequestStop();
		stopReturned.store(true);
	});
	auto stopDeadline = std::chrono::steady_clock::now() +
		std::chrono::milliseconds(500);
	while(!stopReturned.load() && std::chrono::steady_clock::now() < stopDeadline)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	bool stopWasPrompt = stopReturned.load();
	if(!stopWasPrompt)
	{
		{
			std::lock_guard<std::mutex> lock(callbackGate.mutex);
			callbackGate.release = true;
		}
		callbackGate.condition.notify_all();
	}
	stopThread.join();
	EXPECT_TRUE(stopWasPrompt);

	std::promise<void> releaseStarted;
	std::promise<void> releaseDone;
	auto releaseDoneFuture = releaseDone.get_future();
	std::thread releaseThread([this, &releaseStarted, &releaseDone]()
	{
		releaseStarted.set_value();
		mAampMPDDownloader->Release();
		releaseDone.set_value();
	});
	releaseStarted.get_future().wait();
	bool releaseWaitedForCallback =
		releaseDoneFuture.wait_for(std::chrono::milliseconds(50)) ==
		std::future_status::timeout;
	{
		std::lock_guard<std::mutex> lock(callbackGate.mutex);
		callbackGate.release = true;
	}
	callbackGate.condition.notify_all();
	releaseThread.join();

	EXPECT_TRUE(releaseWaitedForCallback);
}

TEST_F(FunctionalTests, AampMPDDownloader_RequestStopCancelsActiveTransfer)
{
	UseMockCurl();
	CURL *curlHandle = reinterpret_cast<CURL *>(mAampMPDDownloader);
	CaptureCurlProgressCallback(curlHandle);
	EXPECT_CALL(*mCurlMock, curl_easy_setopt_ptr(curlHandle, CURLOPT_WRITEDATA, ::testing::_))
		.Times(::testing::AnyNumber())
		.WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*mCurlMock, curl_easy_setopt_str(curlHandle, CURLOPT_URL, ::testing::StrEq(url1)))
		.WillOnce(Return(CURLE_OK));
	EXPECT_CALL(*mCurlMock, curl_easy_perform(curlHandle))
		.Times(1)
		.WillOnce(::testing::Invoke([this](CURL *)
		{
			{
				std::unique_lock<std::mutex> lock(mCurlMockMutex);
				mCurlPerformEntered = true;
				mCurlMockCond.notify_all();
				mCurlMockCond.wait(lock, [this]() { return mReleaseCurlPerform; });
			}
			if(mCurlProgressCallback && mCurlProgressData)
			{
				mCurlProgressResult = mCurlProgressCallback(
					const_cast<void *>(mCurlProgressData), 0, 0, 0, 0);
			}
			return mCurlProgressResult == 1
				? CURLE_ABORTED_BY_CALLBACK
				: CURLE_RECV_ERROR;
		}));

	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mPreProcessedManifest = kLiveMpdManifest;
	inpData->mDnldConfig->pCurl = curlHandle;
	inpData->mDnldConfig->iDownloadRetryCount = 3;
	mAampMPDDownloader->Initialize(inpData, appName);
	mAampMPDDownloader->Start();

	auto firstManifest = mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_TRUE(firstManifest != nullptr);
	ASSERT_EQ(AAMPStatusType::eAAMPSTATUS_OK, firstManifest->mMPDStatus);

	bool performEntered;
	{
		std::unique_lock<std::mutex> lock(mCurlMockMutex);
		performEntered = mCurlMockCond.wait_for(
			lock, std::chrono::seconds(3), [this]() { return mCurlPerformEntered; });
	}
	if(!performEntered)
	{
		{
			std::lock_guard<std::mutex> lock(mCurlMockMutex);
			mReleaseCurlPerform = true;
		}
		mCurlMockCond.notify_all();
		mAampMPDDownloader->Release();
		ADD_FAILURE() << "The refresh transfer did not start";
		return;
	}

	std::atomic<bool> stopReturned{false};
	std::thread stopThread([this, &stopReturned]()
	{
		mAampMPDDownloader->RequestStop();
		stopReturned.store(true);
	});
	auto stopDeadline = std::chrono::steady_clock::now() +
		std::chrono::milliseconds(500);
	while(!stopReturned.load() && std::chrono::steady_clock::now() < stopDeadline)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	bool stopWasPrompt = stopReturned.load();
	auto stoppedManifest = stopWasPrompt
		? mAampMPDDownloader->GetManifest(false, 0)
		: ManifestDownloadResponsePtr();

	{
		std::lock_guard<std::mutex> lock(mCurlMockMutex);
		mReleaseCurlPerform = true;
	}
	mCurlMockCond.notify_all();
	stopThread.join();
	mAampMPDDownloader->Release();

	EXPECT_TRUE(stopWasPrompt);
	EXPECT_EQ(1, mCurlProgressResult);
	ASSERT_TRUE(stoppedManifest != nullptr);
	EXPECT_EQ(AAMPStatusType::eAAMPSTATUS_OK, stoppedManifest->mMPDStatus);
	EXPECT_EQ(std::string(kLiveMpdManifest),
			  stoppedManifest->mMPDDownloadResponse->getString());
}

TEST_F(FunctionalTests,
    AampMPDDownloader_LiveRefreshRetriesWhenFailureIsTimeoutClass)
{
    static const char *kLiveMpdManifest =
    R"(<?xml version="1.0" encoding="UTF-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="dynamic" profiles="urn:mpeg:dash:profile:isoff-live:2011" minBufferTime="PT2.000S" maxSegmentDuration="PT0H0M1.92S" minimumUpdatePeriod="PT0H0M3.0S" availabilityStartTime="1977-05-25T18:00:00.000Z" timeShiftBufferDepth="PT0H0M30.000S" publishTime="2024-11-08T12:53:09.725Z">
    <Period id="901591170" start="PT416006H37M27.854S">
        <AdaptationSet id="2" contentType="video" mimeType="video/mp4" segmentAlignment="true" startWithSAP="1">
            <Role schemeIdUri="urn:mpeg:dash:role:2011" value="main"/>
            <SegmentTemplate initialization="init-$RepresentationID$.mp4" media="seg-$Number$.m4s" timescale="90000" startNumber="901599260" presentationTimeOffset="20213">
                <SegmentTimeline>
                    <S t="1377581813" d="172800" r="14"/>
                </SegmentTimeline>
            </SegmentTemplate>
            <Representation id="root_video4" bandwidth="562800" codecs="hvc1.1.6.L63.90" width="640" height="360" frameRate="25000/1000"/>
        </AdaptationSet>
    </Period>
</MPD>
)";

	std::shared_ptr<ManifestDownloadConfig> inpData =
		std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;

	std::atomic<int> preProcessCount(0);
	auto preProcessCallback = [&preProcessCount]() -> std::pair<std::string,int>
	{
		if (preProcessCount.fetch_add(1) == 0)
		{
			return { std::string(kLiveMpdManifest), 200 };
		}
		return { std::string(), CURLE_OPERATION_TIMEDOUT };
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();

	ManifestDownloadResponsePtr firstManifest =
		mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_TRUE(firstManifest != nullptr);
	ASSERT_TRUE(IS_HTTP_SUCCESS(firstManifest->mMPDDownloadResponse->iHttpRetValue));
	ASSERT_TRUE(firstManifest->mIsLiveManifest);

	// Wait up to 8 seconds for the second manifest to become available.
	// Since GetManifest(false, ...) does not block for new data, poll
	// until the returned pointer differs from the first manifest or the
	// deadline is reached.
	ManifestDownloadResponsePtr secondManifest;
	{
		auto deadline = std::chrono::steady_clock::now() +
			std::chrono::milliseconds(8000);
		do
		{
			secondManifest = mAampMPDDownloader->GetManifest(false, 0);
			if (!secondManifest ||
				secondManifest.get() != firstManifest.get())
			{
				break;
			}
			std::this_thread::sleep_for(
				std::chrono::milliseconds(50));
		} while (std::chrono::steady_clock::now() < deadline);
	}
	ASSERT_TRUE(secondManifest != nullptr);
	ASSERT_TRUE(secondManifest.get() != firstManifest.get());
	ASSERT_TRUE(IsCurlTimeoutFailure(
		secondManifest->mMPDDownloadResponse->iHttpRetValue));

	// Wait up to 1.8 seconds for the next manifest refresh. As above,
	// poll until a different manifest pointer is observed or the
	// deadline expires.
	ManifestDownloadResponsePtr thirdManifest;
	{
		auto deadline = std::chrono::steady_clock::now() +
			std::chrono::milliseconds(1800);
		do
		{
			thirdManifest = mAampMPDDownloader->GetManifest(false, 0);
			if (!thirdManifest ||
				thirdManifest.get() != secondManifest.get())
			{
				break;
			}
			std::this_thread::sleep_for(
				std::chrono::milliseconds(50));
		} while (std::chrono::steady_clock::now() < deadline);
	}

	EXPECT_TRUE(thirdManifest != nullptr);
	EXPECT_TRUE(thirdManifest.get() != secondManifest.get());
	EXPECT_TRUE(IsCurlTimeoutFailure(
		thirdManifest->mMPDDownloadResponse->iHttpRetValue));

	mAampMPDDownloader->Release();
}

TEST_F(FunctionalTests,
    AampMPDDownloader_LiveRefreshRetriesWhenFailureIsCurlRecvError)
{
    static const char *kLiveMpdManifest =
    R"(<?xml version="1.0" encoding="UTF-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="dynamic" profiles="urn:mpeg:dash:profile:isoff-live:2011" minBufferTime="PT2.000S" maxSegmentDuration="PT0H0M1.92S" minimumUpdatePeriod="PT0.5S" availabilityStartTime="1977-05-25T18:00:00.000Z" timeShiftBufferDepth="PT0H0M30.000S" publishTime="2024-11-08T12:53:09.725Z">
    <Period id="901591170" start="PT416006H37M27.854S">
        <EventStream schemeIdUri="urn:example:test:2024" timescale="1000"/>
        <AdaptationSet id="2" contentType="video" mimeType="video/mp4" segmentAlignment="true" startWithSAP="1">
            <Role schemeIdUri="urn:mpeg:dash:role:2011" value="main"/>
            <SegmentTemplate initialization="init-$RepresentationID$.mp4" media="seg-$Number$.m4s" timescale="90000" startNumber="901599260" presentationTimeOffset="20213">
                <SegmentTimeline>
                    <S t="1377581813" d="172800" r="14"/>
                </SegmentTimeline>
            </SegmentTemplate>
            <Representation id="root_video4" bandwidth="562800" codecs="hvc1.1.6.L63.90" width="640" height="360" frameRate="25000/1000"/>
        </AdaptationSet>
    </Period>
</MPD>
)";

	std::shared_ptr<ManifestDownloadConfig> inpData =
		std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;

	// First call returns a valid live manifest; all subsequent calls simulate
	// CURLE_RECV_ERROR (curl 56) — the regression being tested is that the
	// downloader loop must NOT exit on this error class.
	std::atomic<int> preProcessCount(0);
	const char *liveMpdManifestPtr = kLiveMpdManifest;
	auto preProcessCallback = [&preProcessCount, liveMpdManifestPtr]() -> std::pair<std::string,int>
	{
		if (preProcessCount.fetch_add(1) == 0)
		{
			return { std::string(liveMpdManifestPtr), 200 };
		}
		return { std::string(), CURLE_RECV_ERROR };
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();

	ManifestDownloadResponsePtr firstManifest =
		mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_TRUE(firstManifest != nullptr);
	ASSERT_TRUE(IS_HTTP_SUCCESS(firstManifest->mMPDDownloadResponse->iHttpRetValue));
	ASSERT_TRUE(firstManifest->mIsLiveManifest);

	// Wait up to 2 seconds for the second manifest attempt (the CURLE_RECV_ERROR one).
	ManifestDownloadResponsePtr secondManifest;
	{
		auto deadline = std::chrono::steady_clock::now() +
			std::chrono::milliseconds(2000);
		do
		{
			secondManifest = mAampMPDDownloader->GetManifest(false, 0);
			if (!secondManifest ||
				secondManifest.get() != firstManifest.get())
			{
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		} while (std::chrono::steady_clock::now() < deadline);
	}
	ASSERT_TRUE(secondManifest != nullptr);
	ASSERT_TRUE(secondManifest.get() != firstManifest.get());
	ASSERT_EQ(secondManifest->mMPDDownloadResponse->iHttpRetValue, CURLE_RECV_ERROR);

	// REGRESSION ASSERTION: the loop must have continued and produced a third
	// manifest attempt within 1.5 seconds (fast 500ms retry, not a full
	// mRefreshInterval stall).
	ManifestDownloadResponsePtr thirdManifest;
	{
		auto deadline = std::chrono::steady_clock::now() +
			std::chrono::milliseconds(1500);
		do
		{
			thirdManifest = mAampMPDDownloader->GetManifest(false, 0);
			if (!thirdManifest ||
				thirdManifest.get() != secondManifest.get())
			{
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		} while (std::chrono::steady_clock::now() < deadline);
	}

	EXPECT_TRUE(thirdManifest != nullptr);
	EXPECT_TRUE(thirdManifest.get() != secondManifest.get());
	EXPECT_EQ(thirdManifest->mMPDDownloadResponse->iHttpRetValue, CURLE_RECV_ERROR);

	mAampMPDDownloader->Release();
}
