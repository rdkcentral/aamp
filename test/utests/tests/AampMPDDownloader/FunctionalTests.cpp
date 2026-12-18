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
#include <condition_variable>
#include <future>
#include <mutex>
#include <vector>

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
    std::shared_ptr<::testing::NiceMock<MockCurl>> mCurlMock;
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
        mCurlMock = std::make_shared<::testing::NiceMock<MockCurl>>();
        g_mockCurl = mCurlMock;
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

TEST_F(FunctionalTests, AampMPDDownloader_ReleaseIsIdempotentAndAllowsReinitialize)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	mAampMPDDownloader->Initialize(inpData, appName);
	EXPECT_FALSE(mAampMPDDownloader->IsDownloaderDisabled());

	mAampMPDDownloader->Release();
	mAampMPDDownloader->Release();
	EXPECT_TRUE(mAampMPDDownloader->IsDownloaderDisabled());

	mAampMPDDownloader->Initialize(inpData, appName);
	EXPECT_FALSE(mAampMPDDownloader->IsDownloaderDisabled());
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

/**
 * Test that a request to stop the downloader wakes any thread waiting for a manifest.
 */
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
	EXPECT_EQ(AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR,
			  response->mMPDStatus);
	EXPECT_EQ(CURLE_ABORTED_BY_CALLBACK,
			  response->mMPDDownloadResponse->iHttpRetValue);

	mAampMPDDownloader->Release();
}

/**
 * Test that a request to stop the downloader does not wait for a notification callback to complete.
 */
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

/**
 * Test that RequestStop promptly cancels an active curl transfer.
 */
TEST_F(FunctionalTests, AampMPDDownloader_RequestStopCancelsActiveTransfer)
{
	UseMockCurl();
	CURL *curlHandle = reinterpret_cast<CURL *>(mAampMPDDownloader);
	CaptureCurlProgressCallback(curlHandle);
	EXPECT_CALL(*mCurlMock, curl_easy_setopt_ptr(curlHandle, CURLOPT_HEADERDATA, ::testing::_))
		.Times(::testing::AnyNumber())
		.WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*mCurlMock, curl_easy_setopt_ptr(curlHandle, CURLOPT_WRITEDATA, ::testing::_))
		.Times(::testing::AnyNumber())
		.WillRepeatedly(Return(CURLE_OK));
	EXPECT_CALL(*mCurlMock, curl_easy_setopt_str(curlHandle, CURLOPT_URL, ::testing::StrEq(url1)))
		.WillOnce(Return(CURLE_OK));
	// The preprocessed manifest supplies the initial tune without curl, so this
	// Times(1) expectation covers only the subsequent refresh.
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
	mAampMPDDownloader->SetBufferAvailability(0);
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
	// Curl is still blocked, so GetManifest reads the successful tune response
	// already queued before the refresh began.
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

	// Wait up to 2 seconds for the second manifest to become available.
	// Since GetManifest(false, ...) does not block for new data, poll
	// until the returned pointer differs from the first manifest or the
	// deadline is reached.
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
			std::this_thread::sleep_for(
				std::chrono::milliseconds(50));
		} while (std::chrono::steady_clock::now() < deadline);
	}
	ASSERT_TRUE(secondManifest != nullptr);
	ASSERT_TRUE(secondManifest.get() != firstManifest.get());
	ASSERT_TRUE(IsCurlTimeoutFailure(
		secondManifest->mMPDDownloadResponse->iHttpRetValue));

	// Wait up to 1.5 seconds for the next manifest refresh. As above,
	// poll until a different manifest pointer is observed or the
	// deadline expires.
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

/**
 * @brief The refresh status reports how long refreshes have been failing and clears on recovery.
 *
 * Refresh attempts 2 and 3 fail with curl 56 and attempt 4 succeeds. While attempt 4 is
 * starting, the status must still show the outage that began with attempt 2, so the player
 * can tell a one-off failure from a sustained one. After attempt 4 completes it must be clear.
 */
TEST_F(FunctionalTests, AampMPDDownloader_RefreshStatus_AccumulatesOutageAndClearsOnRecovery)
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

	std::atomic<int> attemptCount(0);
	std::atomic<int> statusTypeAtAttempt4(-1);
	std::atomic<int> errorCodeAtAttempt4(0);
	std::atomic<long long> failingForMsAtAttempt4(-1);
	const char *liveMpdManifestPtr = kLiveMpdManifest;
	auto preProcessCallback = [&]() -> std::pair<std::string,int>
	{
		const int attempt = attemptCount.fetch_add(1) + 1;
		if (attempt == 4)
		{
			ManifestRefreshStatus status = mAampMPDDownloader->GetManifestRefreshStatus();
			statusTypeAtAttempt4.store(static_cast<int>(status.type));
			errorCodeAtAttempt4.store(status.errorCode);
			failingForMsAtAttempt4.store(status.failingForMs);
		}
		if (attempt == 2 || attempt == 3)
		{
			return { std::string(), CURLE_RECV_ERROR };
		}
		return { std::string(liveMpdManifestPtr), 200 };
	};

	// Guard: joins the worker on any exit path (including failed ASSERTs) so the
	// worker thread never accesses expired captured locals during TearDown.
	struct ScopeRelease
	{
		AampMPDDownloader *d;
		~ScopeRelease() { d->Release(); }
	} releaseGuard{mAampMPDDownloader};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();

	ManifestDownloadResponsePtr firstManifest = mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_TRUE(firstManifest != nullptr);
	ASSERT_TRUE(IS_HTTP_SUCCESS(firstManifest->mMPDDownloadResponse->iHttpRetValue));
	EXPECT_EQ(mAampMPDDownloader->GetManifestRefreshStatus().failingForMs, 0);

	auto waitFor = [](const std::function<bool()> &condition, std::chrono::milliseconds timeout)
	{
		const auto deadline = std::chrono::steady_clock::now() + timeout;
		while (!condition() && std::chrono::steady_clock::now() < deadline)
		{
			std::this_thread::yield();
		}
		return condition();
	};

	// Wait for the attempt-4 snapshot to be fully stored; failingForMsAtAttempt4 is
	// initialised to -1 and written only after the stores for type and errorCode,
	// so waiting on it avoids the race where attemptCount reaches 4 before the
	// callback has written the captured status values.
	ASSERT_TRUE(waitFor([&]() { return failingForMsAtAttempt4.load() >= 0; }, std::chrono::milliseconds(4000)));

	// Attempt 4 started after two fast-retry waits, so the outage from attempt 2 is still counted.
	EXPECT_EQ(statusTypeAtAttempt4.load(), static_cast<int>(AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR));
	EXPECT_EQ(errorCodeAtAttempt4.load(), CURLE_RECV_ERROR);
	EXPECT_GE(failingForMsAtAttempt4.load(), 800);

	ASSERT_TRUE(waitFor([&]() { return mAampMPDDownloader->GetManifestRefreshStatus().type == AAMPStatusType::eAAMPSTATUS_OK; },
		std::chrono::milliseconds(2000)));
	EXPECT_EQ(mAampMPDDownloader->GetManifestRefreshStatus().failingForMs, 0);
}

/**
 * @brief After a live HTTP 404, the downloader sets failingForMs >= MANIFEST_REFRESH_FAILURE_GRACE_MS.
 *
 * HTTP 404 is excluded from the fast-retry loop, so the download thread exits after the
 * failing attempt. HandleManifestRefreshFailureOnBuffering() must be able to fire the fatal
 * error immediately on the next call, without waiting for a grace period that can never elapse.
 */
TEST_F(FunctionalTests, AampMPDDownloader_RefreshStatus_404FailureExceedsGracePeriodImmediately)
{
	static const char *kLiveMpdManifest404 =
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

	std::atomic<int> attemptCount(0);
	const char *liveMpdManifestPtr = kLiveMpdManifest404;
	auto preProcessCallback = [&]() -> std::pair<std::string,int>
	{
		const int attempt = attemptCount.fetch_add(1) + 1;
		if (attempt == 2)
			return { std::string(), 404 };
		return { std::string(liveMpdManifestPtr), 200 };
	};

	// Guard: joins the worker on any exit path (including failed ASSERTs) so the
	// worker thread never accesses expired captured locals during TearDown.
	struct ScopeRelease
	{
		AampMPDDownloader *d;
		~ScopeRelease() { d->Release(); }
	} releaseGuard{mAampMPDDownloader};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();

	ManifestDownloadResponsePtr firstManifest = mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_TRUE(firstManifest != nullptr);
	ASSERT_TRUE(IS_HTTP_SUCCESS(firstManifest->mMPDDownloadResponse->iHttpRetValue));

	// Wait for the 404 attempt to complete: the status type changes to DOWNLOAD_ERROR.
	// The download loop exits after the 404 (no fast retry), so no further callbacks fire.
	auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
	while (mAampMPDDownloader->GetManifestRefreshStatus().type == AAMPStatusType::eAAMPSTATUS_OK
		&& std::chrono::steady_clock::now() < deadline)
	{
		std::this_thread::yield();
	}

	// The downloader must mark failingForMs >= MANIFEST_REFRESH_FAILURE_GRACE_MS for 404 so
	// HandleManifestRefreshFailureOnBuffering() fires the fatal error immediately without
	// waiting for a grace period that no further refresh callback can advance.
	ManifestRefreshStatus status = mAampMPDDownloader->GetManifestRefreshStatus();
	EXPECT_EQ(status.type, AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR);
	EXPECT_EQ(status.errorCode, 404);
	EXPECT_GE(status.failingForMs, static_cast<long long>(MANIFEST_REFRESH_FAILURE_GRACE_MS));
}

// p0 declares a 10s duration but its audio timeline ends with a 3.2s segment starting 0.2s before that end.
static const char *kTailOverhangManifest =
	"<?xml version=\"1.0\" encoding=\"utf-8\"?>"
	"<MPD xmlns=\"urn:mpeg:dash:schema:mpd:2011\" type=\"static\" mediaPresentationDuration=\"PT20S\">"
	"<Period id=\"p0\" start=\"PT0S\" duration=\"PT10S\"><AdaptationSet contentType=\"audio\" mimeType=\"audio/mp4\">"
	"<SegmentTemplate timescale=\"1000\" initialization=\"init.mp4\" media=\"$Time$.m4s\"><SegmentTimeline>"
	"<S t=\"0\" d=\"2000\" r=\"3\" /><S t=\"8000\" d=\"1800\" /><S t=\"9800\" d=\"3200\" />"
	"</SegmentTimeline></SegmentTemplate><Representation id=\"1\" bandwidth=\"1000\" codecs=\"x\"/></AdaptationSet></Period></MPD>";

static size_t AudioTimelineEntries(const _manifestDownloadResponse &response)
{
	return response.mMPDInstance->GetPeriods().at(0)->GetAdaptationSets().at(0)->GetSegmentTemplate()->GetSegmentTimeline()->GetTimelines().size();
}

static void LoadTailOverhangManifest(_manifestDownloadResponse &response, bool trimPeriodTailSegments)
{
	const std::string manifest = kTailOverhangManifest;
	response.mMPDDownloadResponse->mDownloadData.assign(manifest.begin(), manifest.end());
	response.mMPDDownloadResponse->sEffectiveUrl = "http://host/asset/manifest.mpd";
	response.mTrimPeriodTailSegments = trimPeriodTailSegments;
}

TEST_F(FunctionalTests, ParseMPD_TrimsPeriodTailWhenEnabled)
{
	_manifestDownloadResponse response;
	LoadTailOverhangManifest(response, true);

	response.parseMPD();

	ASSERT_EQ(response.mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	EXPECT_EQ(AudioTimelineEntries(response), 2u);
}

TEST_F(FunctionalTests, ParseMPD_LeavesPeriodTailWhenDisabled)
{
	_manifestDownloadResponse response;
	LoadTailOverhangManifest(response, false);

	response.parseMPD();

	ASSERT_EQ(response.mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	EXPECT_EQ(AudioTimelineEntries(response), 3u);
}

TEST_F(FunctionalTests, ParseMPD_CloneKeepsTrimSetting)
{
	_manifestDownloadResponse original;
	LoadTailOverhangManifest(original, true);

	std::shared_ptr<_manifestDownloadResponse> cloned = original.clone();

	EXPECT_TRUE(cloned->mTrimPeriodTailSegments);
	ASSERT_EQ(cloned->mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	EXPECT_EQ(AudioTimelineEntries(*cloned), 2u);
}

TEST_F(FunctionalTests, ManifestDownloadConfig_CopyKeepsTrimSetting)
{
	ManifestDownloadConfig config(-1);
	EXPECT_FALSE(config.mTrimPeriodTailSegments);
	config.mTrimPeriodTailSegments = true;

	ManifestDownloadConfig copy(config);

	EXPECT_TRUE(copy.mTrimPeriodTailSegments);
}

// Live manifest with a 30s minimumUpdatePeriod; the downloader caps its refresh wait at ~3s.
static const char *kLongRefreshLiveMpd =
	R"(<?xml version="1.0" encoding="UTF-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="dynamic" profiles="urn:mpeg:dash:profile:isoff-live:2011" minBufferTime="PT2.000S" maxSegmentDuration="PT0H0M1.92S" minimumUpdatePeriod="PT30S" availabilityStartTime="1977-05-25T18:00:00.000Z" timeShiftBufferDepth="PT0H0M30.000S" publishTime="2024-11-08T12:53:09.725Z">
    <Period id="901591170" start="PT416006H37M27.854S">
        <AdaptationSet id="2" contentType="video" mimeType="video/mp4" segmentAlignment="true" startWithSAP="1">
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

struct NotifyContext
{
	std::mutex mtx;
	std::condition_variable cv;
	int count{0};
};

static void CountingNotifyCallback(void *arg)
{
	auto *ctx = static_cast<NotifyContext *>(arg);
	{
		std::lock_guard<std::mutex> lock(ctx->mtx);
		++ctx->count;
	}
	ctx->cv.notify_all();
}

// Calls Release() on scope exit so downloader threads never outlive test locals.
struct DownloaderReleaseGuard
{
	AampMPDDownloader *downloader;
	~DownloaderReleaseGuard() { downloader->Release(); }
};

static std::function<std::pair<std::string,int>()> MakeLiveManifestPreProcess(std::shared_ptr<std::atomic<int>> calls)
{
	return [calls]() -> std::pair<std::string,int>
	{
		calls->fetch_add(1);
		return { std::string(kLongRefreshLiveMpd), 200 };
	};
}

// A GetManifest(wait) caller blocked on an empty queue must receive the first manifest pushed by the downloader.
TEST_F(FunctionalTests, GetManifest_WaitReceivesManifestPushedByDownloader)
{
	auto calls = std::make_shared<std::atomic<int>>(0);
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	mAampMPDDownloader->Initialize(inpData, appName, MakeLiveManifestPreProcess(calls));
	DownloaderReleaseGuard guard{mAampMPDDownloader};

	std::atomic<bool> waiterStarted(false);
	std::promise<ManifestDownloadResponsePtr> result;
	std::future<ManifestDownloadResponsePtr> resultFuture = result.get_future();
	std::thread waiter([&]()
	{
		waiterStarted = true;
		result.set_value(mAampMPDDownloader->GetManifest(true, 10000));
	});
	while (!waiterStarted)
	{
		std::this_thread::yield();
	}

	mAampMPDDownloader->Start();

	const bool delivered = resultFuture.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
	mAampMPDDownloader->Release();
	waiter.join();

	ASSERT_TRUE(delivered);
	ManifestDownloadResponsePtr manifest = resultFuture.get();
	ASSERT_TRUE(manifest != nullptr);
	EXPECT_EQ(manifest->mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	EXPECT_TRUE(IS_HTTP_SUCCESS(manifest->mMPDDownloadResponse->iHttpRetValue));
	EXPECT_TRUE(manifest->mIsLiveManifest);
}

// Verify timeout of GetManifest(wait) returns curl 28.
TEST_F(FunctionalTests, GetManifest_ManifestTimeout)
{
	auto calls = std::make_shared<std::atomic<int>>(0);
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	mAampMPDDownloader->Initialize(inpData, appName, MakeLiveManifestPreProcess(calls));
	DownloaderReleaseGuard guard{mAampMPDDownloader};

	std::atomic<bool> waiterStarted(false);
	std::promise<ManifestDownloadResponsePtr> result;
	std::future<ManifestDownloadResponsePtr> resultFuture = result.get_future();
	std::thread waiter([&]()
	{
		waiterStarted = true;
		result.set_value(mAampMPDDownloader->GetManifest(true, 1000));
	});
	while (!waiterStarted)
	{
		std::this_thread::yield();
	}

	const bool delivered = resultFuture.wait_for(std::chrono::seconds(10)) == std::future_status::ready;

	waiter.join();

	ASSERT_TRUE(delivered);
	ManifestDownloadResponsePtr manifest = resultFuture.get();
	ASSERT_TRUE(manifest != nullptr);
	EXPECT_EQ(manifest->mMPDStatus, AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR);
	EXPECT_EQ(manifest->mMPDDownloadResponse->iHttpRetValue,CURLE_OPERATION_TIMEDOUT);

}

// Release() must wake a GetManifest(wait) caller instead of leaving it to run out its full timeout.
TEST_F(FunctionalTests, GetManifest_WaitReturnsPromptlyWhenReleaseCalled)
{
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	mAampMPDDownloader->Initialize(inpData);

	const int waitMs = 30000;
	const long long maxElapsedMs = 5000;
	std::atomic<bool> waiterStarted(false);
	ManifestDownloadResponsePtr manifest;
	long long elapsedMs = -1;
	std::thread waiter([&]()
	{
		waiterStarted = true;
		const auto start = std::chrono::steady_clock::now();
		manifest = mAampMPDDownloader->GetManifest(true, waitMs);
		elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
	});
	while (!waiterStarted)
	{
		std::this_thread::yield();
	}

	mAampMPDDownloader->Release();
	waiter.join();

	ASSERT_TRUE(manifest != nullptr);
	EXPECT_LT(elapsedMs, maxElapsedMs);
	EXPECT_EQ(manifest->mMPDStatus, AAMPStatusType::eAAMPSTATUS_MANIFEST_DOWNLOAD_ERROR);
	EXPECT_FALSE(IS_HTTP_SUCCESS(manifest->mMPDDownloadResponse->iHttpRetValue));
	// A timeout result would mean the Release() wakeup was missed.
	EXPECT_NE(manifest->mMPDDownloadResponse->iHttpRetValue, CURLE_OPERATION_TIMEDOUT);
}

// Release() must interrupt the refresh-interval wait and stop the download loop without another refresh.
TEST_F(FunctionalTests, Release_InterruptsRefreshWaitWithoutFurtherRefresh)
{
	auto calls = std::make_shared<std::atomic<int>>(0);
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	mAampMPDDownloader->Initialize(inpData, appName, MakeLiveManifestPreProcess(calls));
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	mAampMPDDownloader->Start();

	ManifestDownloadResponsePtr first = mAampMPDDownloader->GetManifest(true, 5000);
	ASSERT_TRUE(first != nullptr);
	ASSERT_TRUE(IS_HTTP_SUCCESS(first->mMPDDownloadResponse->iHttpRetValue));
	ASSERT_TRUE(first->mIsLiveManifest);

	// The downloader now waits ~3s before its next refresh; Release() must not sit out that interval.
	const auto start = std::chrono::steady_clock::now();
	mAampMPDDownloader->Release();
	const long long releaseMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

	EXPECT_LT(releaseMs, 2000);
	EXPECT_EQ(calls->load(), 1);
	EXPECT_TRUE(mAampMPDDownloader->IsDownloaderDisabled());
}

// The notifier thread must invoke the registered callback when the downloader publishes a manifest.
TEST_F(FunctionalTests, RegisterCallback_InvokedWhenManifestPublished)
{
	NotifyContext ctx;
	auto calls = std::make_shared<std::atomic<int>>(0);
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	mAampMPDDownloader->Initialize(inpData, appName, MakeLiveManifestPreProcess(calls));
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	mAampMPDDownloader->RegisterCallback(CountingNotifyCallback, &ctx);
	mAampMPDDownloader->Start();

	bool notified;
	{
		std::unique_lock<std::mutex> lock(ctx.mtx);
		notified = ctx.cv.wait_for(lock, std::chrono::seconds(10), [&ctx] { return ctx.count >= 1; });
	}

	EXPECT_TRUE(notified);
	mAampMPDDownloader->UnRegisterCallback();
	mAampMPDDownloader->Release();
}

// The static timeline is anchored to the live first-period start and the
// download loop stops refreshing.
TEST_F(FunctionalTests, DynamicToStatic_PreservesAvailabilityStartTimeAndStopsRefresh)
{
	// Static (COLD) version of kLongRefreshLiveMpd: no availabilityStartTime and an unchanged publishTime.
	static const char *kStaticNoAstMpd =
	R"(<?xml version="1.0" encoding="UTF-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" profiles="urn:mpeg:dash:profile:isoff-live:2011" minBufferTime="PT2.000S" maxSegmentDuration="PT0H0M1.92S" mediaPresentationDuration="PT0H0M28.8S" publishTime="2024-11-08T12:53:09.725Z">
    <Period id="901591170" start="PT416006H37M27.854S">
        <AdaptationSet id="2" contentType="video" mimeType="video/mp4" segmentAlignment="true" startWithSAP="1">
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

	NotifyContext ctx;
	auto calls = std::make_shared<std::atomic<int>>(0);
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	mAampMPDDownloader->Initialize(inpData, appName, [calls, &ctx]() -> std::pair<std::string,int>
	{
		int n = calls->fetch_add(1) + 1;
		ctx.cv.notify_all();
		return { std::string(n == 1 ? kLongRefreshLiveMpd : kStaticNoAstMpd), 200 };
	});
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	mAampMPDDownloader->RegisterCallback(CountingNotifyCallback, &ctx);
	mAampMPDDownloader->Start();

	ManifestDownloadResponsePtr live = mAampMPDDownloader->GetManifest(true, 5000);
	ASSERT_TRUE(live != nullptr);
	ASSERT_TRUE(live->mIsLiveManifest);
	const double liveAst = live->GetMPDParseHelper()->GetAvailabilityStartTime();
	const double livePeriodStart = live->GetMPDParseHelper()->GetPeriodStartTime(
		0, live->mLastPlaylistDownloadTimeMs);
	const auto &livePeriods = live->mMPDInstance->GetPeriods();
	ASSERT_FALSE(livePeriods.empty());
	const double liveFirstSegmentStart =
		live->GetMPDParseHelper()->GetFirstSegmentScaledStartTime(
			livePeriods.front(), eMEDIATYPE_VIDEO);
	ASSERT_GE(liveFirstSegmentStart, 0.0);
	ASSERT_GT(liveAst, 0);

	bool staticPublished;
	{
		std::unique_lock<std::mutex> lock(ctx.mtx);
		staticPublished = ctx.cv.wait_for(lock, std::chrono::seconds(10), [&ctx] { return ctx.count >= 2; });
	}
	ASSERT_TRUE(staticPublished);

	ManifestDownloadResponsePtr cold = mAampMPDDownloader->GetManifest(true, 5000);
	ASSERT_TRUE(cold != nullptr);
	EXPECT_FALSE(cold->mIsLiveManifest);
	EXPECT_FALSE(cold->GetMPDParseHelper()->IsLiveManifest());
	const auto &staticPeriods = cold->mMPDInstance->GetPeriods();
	ASSERT_FALSE(staticPeriods.empty());
	const double staticFirstSegmentStart =
		cold->GetMPDParseHelper()->GetFirstSegmentScaledStartTime(
			staticPeriods.front(), eMEDIATYPE_VIDEO);
	ASSERT_GE(staticFirstSegmentStart, 0.0);
	EXPECT_DOUBLE_EQ(cold->GetMPDParseHelper()->GetAvailabilityStartTime(),
		livePeriodStart + staticFirstSegmentStart - liveFirstSegmentStart);

	// No refresh must follow the static manifest (a live refresh would come after ~3s).
	bool refreshedAgain;
	{
		std::unique_lock<std::mutex> lock(ctx.mtx);
		refreshedAgain = ctx.cv.wait_for(lock, std::chrono::seconds(4), [&calls] { return calls->load() > 2; });
	}
	EXPECT_FALSE(refreshedAgain);
	EXPECT_EQ(calls->load(), 2);

	mAampMPDDownloader->UnRegisterCallback();
	mAampMPDDownloader->Release();
}

struct TimelineRebaseCase
{
	const char *name;
	const char *liveStart;
	const char *staticStart;
	uint64_t livePto;
	uint64_t liveT0;
	uint64_t staticPto;
	uint64_t staticT0;
	double expectedAstDelta;
};

class TimelineRebaseTests :
	public FunctionalTests,
	public WithParamInterface<TimelineRebaseCase>
{
protected:
	/**
	 * @brief Build a video Period containing a single SegmentTemplate timeline.
	 * @param id Period identifier.
	 * @param start Optional Period start value; empty omits the start attribute.
	 * @param pto SegmentTemplate presentation time offset.
	 * @param firstTime First timestamp in the segment timeline.
	 * @return Serialized Period XML.
	 */
	std::string MakePeriod(const std::string &id, const std::string &start,
		uint64_t pto, uint64_t firstTime)
	{
		return "<Period id=\"" + id + "\"" +
			(start.empty() ? "" : " start=\"" + start + "\"") +
			" duration=\"PT30S\"><AdaptationSet contentType=\"video\" "
			"mimeType=\"video/mp4\"><SegmentTemplate timescale=\"1000\" "
			"presentationTimeOffset=\"" + std::to_string(pto) +
			"\" media=\"$Time$.m4s\" initialization=\"init.mp4\">"
			"<SegmentTimeline><S t=\"" + std::to_string(firstTime) +
			"\" d=\"10000" +
			"\" r=\"2\"/></SegmentTimeline></SegmentTemplate>"
			"<Representation id=\"r0\" bandwidth=\"100000\"/>"
			"</AdaptationSet></Period>";
	}

	/** @brief Build the dynamic or static MPD for the current test parameters.
	 * @param live True to build the dynamic MPD; false to build the static MPD.
	 * @return Serialized MPD XML.
	 */
	std::string MakeManifest(bool live)
	{
		const auto &param = GetParam();
		const uint64_t pto = live ? param.livePto : param.staticPto;
		const uint64_t firstTime = live ? param.liveT0 : param.staticT0;
		const std::string periodStart = live ? param.liveStart : param.staticStart;
		const std::string periods = MakePeriod("p0", periodStart,
			pto, firstTime);
		return "<MPD xmlns=\"urn:mpeg:dash:schema:mpd:2011\" type=\"" +
			std::string(live ? "dynamic" : "static") +
			"\" publishTime=\"2024-11-08T12:53:09Z\" " +
			(live ? "availabilityStartTime=\"2024-11-08T00:00:00Z\" "
				"minimumUpdatePeriod=\"PT0.1S\"" :
				"mediaPresentationDuration=\"PT30S\"") +
			">" + periods + "</MPD>";
	}
};

/**
 * @brief A dynamic-to-static transition rebases the effective AST according
 * to the periods' normalized first video segment start times.
 */
TEST_P(TimelineRebaseTests, DynamicToStatic_RebasesEffectiveAvailabilityStartTime)
{
	const auto liveMpd = MakeManifest(true);
	const auto staticMpd = MakeManifest(false);
	NotifyContext ctx;
	auto calls = std::make_shared<std::atomic<int>>(0);
	auto config = std::make_shared<ManifestDownloadConfig>(-1);
	config->mTuneUrl = url1;
	mAampMPDDownloader->Initialize(config, appName,
		[calls, liveMpd, staticMpd]() -> std::pair<std::string, int>
		{
			return {calls->fetch_add(1) == 0 ? liveMpd : staticMpd, 200};
		});
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	mAampMPDDownloader->RegisterCallback(CountingNotifyCallback, &ctx);
	mAampMPDDownloader->SetBufferAvailability(1);
	mAampMPDDownloader->Start();

	const auto live = mAampMPDDownloader->GetManifest(true, 5000);
	ASSERT_NE(live, nullptr);
	ASSERT_EQ(live->mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	ASSERT_TRUE(live->mIsLiveManifest);
	{
		std::unique_lock<std::mutex> lock(ctx.mtx);
		ASSERT_TRUE(ctx.cv.wait_for(lock, std::chrono::seconds(10),
			[&ctx] { return ctx.count >= 2; }));
	}
	const auto cold = mAampMPDDownloader->GetManifest(true, 5000);
	ASSERT_NE(cold, nullptr);
	ASSERT_EQ(cold->mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	EXPECT_FALSE(cold->mIsLiveManifest);
	const auto helper = cold->GetMPDParseHelper();
	EXPECT_DOUBLE_EQ(helper->GetAvailabilityStartTime(),
		live->GetMPDParseHelper()->GetAvailabilityStartTime() +
			GetParam().expectedAstDelta);
}

/**
 * @brief Instantiate the parameterized tests for timeline continuity.
 */
INSTANTIATE_TEST_SUITE_P(TimelineContinuity, TimelineRebaseTests,
	::testing::Values(
		// name, live Period@start, static Period@start, live PTO, live T0,
		// static PTO, static T0, expected availability-start delta (seconds).
		// PTO and T0 are ticks at timescale 1000.
		// Same period starts and segment timing; preserve the live 100-second anchor.
		TimelineRebaseCase{"UnchangedTiming", "PT100S", "PT100S",
				510000, 510000, 510000, 510000, 100.0},
		// An omitted static start follows a live period starting at zero.
		TimelineRebaseCase{"StaticStartOmitted", "PT0S", "",
				510000, 510000, 510000, 510000, 0.0},
		// An omitted live start and explicit static zero start have the same anchor.
		TimelineRebaseCase{"StaticStartZero", "PT100S", "PT0S",
				510000, 510000, 510000, 510000, 100.0},
		// Static T0 moves 20 seconds later; add that to the live 100-second anchor.
		TimelineRebaseCase{"StaticStartNonZeroAndT0Updated", "PT100S", "PT0S",
				510000, 510000, 530000, 530000, 120.0},
		// The static start resets to zero while the nonzero live anchor is retained.
		TimelineRebaseCase{"StaticStartZeroAndLiveNonZero", "PT100S", "PT0S",
				510000, 510000, 510000, 510000, 100.0},
		// Live T0 is 10 seconds ahead of PTO; static T0/PTO move 20 seconds.
		// Expected delta: 100-second period start + 10-second live offset
		// + 20-second first-segment shift.
		TimelineRebaseCase{
			"StaticStartNonZeroAndT0UpdatedLiveDifferentPTOStaticPTOtoT0WithT0Updated",
			"PT100S", "PT100S",
			500000, 510000, 530000, 530000, 130.0}),
	[](const ::testing::TestParamInfo<TimelineRebaseCase> &info)
	{
		return info.param.name;
	});

/**
 * @brief A fresh static tune has no previous live timeline to preserve.
 */
TEST_F(FunctionalTests, StaticFirstDownload_DoesNotRebaseTimeline)
{
	auto config = std::make_shared<ManifestDownloadConfig>(-1);
	config->mTuneUrl = url1;
	mAampMPDDownloader->Initialize(config, appName,
		[]() -> std::pair<std::string, int>
		{
			return {kTailOverhangManifest, 200};
		});
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	mAampMPDDownloader->Start();

	const auto manifest = mAampMPDDownloader->GetManifest(true, 5000);
	ASSERT_NE(manifest, nullptr);
	ASSERT_EQ(manifest->mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	EXPECT_FALSE(manifest->mIsLiveManifest);
	EXPECT_DOUBLE_EQ(manifest->GetMPDParseHelper()->GetAvailabilityStartTime(), 0.0);
}

// Waking the notifier thread for unregister/release must not be reported to the callback as a manifest update.
TEST_F(FunctionalTests, RegisterCallback_NotInvokedWhenNoManifestPublished)
{
	NotifyContext ctx;
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	mAampMPDDownloader->Initialize(inpData);
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	mAampMPDDownloader->RegisterCallback(CountingNotifyCallback, &ctx);

	mAampMPDDownloader->UnRegisterCallback();
	mAampMPDDownloader->Release();

	std::lock_guard<std::mutex> lock(ctx.mtx);
	EXPECT_EQ(ctx.count, 0);
}
namespace
{
// Defaults to 0.2s segments (18000/90000) => 600ms stall threshold; availabilityTimeOffset marks the stream as LL-DASH.
std::string MakeManifestStallMpd(bool lowLatency, const char *publishTime, const char *type = "dynamic",
								 const char *minimumUpdatePeriod = "PT0.5S",
								 const char *segmentDuration = "18000")
{
	std::string ato = lowLatency ? " availabilityTimeOffset=\"0.8\"" : "";
	return std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		"<MPD xmlns=\"urn:mpeg:dash:schema:mpd:2011\" type=\"") + type + "\" profiles=\"urn:mpeg:dash:profile:isoff-live:2011\" "
		"minBufferTime=\"PT2.000S\" minimumUpdatePeriod=\"" + minimumUpdatePeriod + "\" availabilityStartTime=\"1977-05-25T18:00:00.000Z\" "
		"timeShiftBufferDepth=\"PT0H0M30.000S\" publishTime=\"" + publishTime + "\">"
		"<Period id=\"1\" start=\"PT416006H37M27.854S\">"
		"<AdaptationSet id=\"2\" contentType=\"video\" mimeType=\"video/mp4\" segmentAlignment=\"true\" startWithSAP=\"1\">"
		"<SegmentTemplate initialization=\"init-$RepresentationID$.mp4\" media=\"seg-$Number$.m4s\" timescale=\"90000\" "
		"startNumber=\"901599260\" presentationTimeOffset=\"20213\"" + ato + ">"
		"<SegmentTimeline><S t=\"1377581813\" d=\"" + segmentDuration + "\" r=\"14\"/></SegmentTimeline></SegmentTemplate>"
		"<Representation id=\"root_video4\" bandwidth=\"562800\" codecs=\"hvc1.1.6.L63.90\" width=\"640\" height=\"360\" frameRate=\"25000/1000\"/>"
		"</AdaptationSet></Period></MPD>";
}
}

TEST_F(FunctionalTests, AampMPDDownloader_ManifestStallReportedOncePerStalePeriod)
{
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> stallCount(0);
	std::atomic<uint64_t> reportedThresholdMs(0);
	std::atomic<int> refreshCount(0);
	std::atomic<int> refreshCountAtStall(0);
	std::mutex stallMutex;
	std::condition_variable stallCondition;
	NotifyContext refreshNotifications;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &event)
	{
		reportedThresholdMs = event.thresholdMs;
		EXPECT_TRUE(event.type == ManifestEventType::Stall);
		EXPECT_GE(event.stalledForMs, static_cast<long long>(event.thresholdMs));
		EXPECT_EQ(event.segmentDurationMs * 3, event.thresholdMs);
		{
			std::lock_guard<std::mutex> lock(stallMutex);
			if (stallCount.fetch_add(1) == 0)
			{
				refreshCountAtStall = refreshCount.load();
			}
		}
		stallCondition.notify_one();
	});

	// publishTime never advances
	auto preProcessCallback = [&refreshCount]() -> std::pair<std::string,int>
	{
		refreshCount++;
		return { MakeManifestStallMpd(true, "2024-11-08T12:53:09.725Z", "dynamic", "PT0.5S", "9000"), 200 };
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	mAampMPDDownloader->RegisterCallback(CountingNotifyCallback, &refreshNotifications);
	mAampMPDDownloader->Start();
	const auto manifest = mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_NE(manifest, nullptr);
	ASSERT_EQ(manifest->mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	ASSERT_TRUE(manifest->mIsLiveManifest);

	bool stallReported = false;
	{
		std::unique_lock<std::mutex> lock(stallMutex);
		stallReported = stallCondition.wait_for(
			lock, std::chrono::seconds(3),
			[&stallCount]() { return stallCount.load() > 0; });
	}
	bool subsequentRefreshCompleted = false;
	if (stallReported)
	{
		// A notification beyond the refresh count at the first stall proves a later check completed.
		const int refreshesAtStall = refreshCountAtStall.load();
		std::unique_lock<std::mutex> lock(refreshNotifications.mtx);
		subsequentRefreshCompleted = refreshNotifications.cv.wait_for(
			lock, std::chrono::seconds(3),
			[&refreshNotifications, refreshesAtStall]()
			{
				return refreshNotifications.count > refreshesAtStall;
			});
	}
	mAampMPDDownloader->UnRegisterCallback();
	mAampMPDDownloader->Release();

	EXPECT_TRUE(stallReported);
	EXPECT_TRUE(subsequentRefreshCompleted);
	EXPECT_EQ(stallCount.load(), 1);
	EXPECT_EQ(reportedThresholdMs.load(), 300u);
}

TEST_F(FunctionalTests, AampMPDDownloader_ManifestStallReportedForNonLowLatencyLive) 
{
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> stallCount(0);
	std::atomic<uint64_t> reportedThresholdMs(0);
	std::mutex stallMutex;
	std::condition_variable stallCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &event)
	{
		reportedThresholdMs = event.thresholdMs;
		{
			std::lock_guard<std::mutex> lock(stallMutex);
			stallCount++;
		}
		stallCondition.notify_one();
	});

	// Live manifest without availabilityTimeOffset: segment duration comes from the SegmentTimeline
	auto preProcessCallback = []() -> std::pair<std::string,int>
	{
		return { MakeManifestStallMpd(false, "2024-11-08T12:53:09.725Z"), 200 };
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	// With the 500ms MUP and 1.5s buffer, non-LL refresh policy uses a 750ms interval.
	mAampMPDDownloader->SetBufferAvailability(1500);
	mAampMPDDownloader->Start();
	const auto manifest = mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_NE(manifest, nullptr);
	ASSERT_EQ(manifest->mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	ASSERT_TRUE(manifest->mIsLiveManifest);

	bool stallReported = false;
	{
		std::unique_lock<std::mutex> lock(stallMutex);
		stallReported = stallCondition.wait_for(
			lock, std::chrono::seconds(2),
			[&stallCount]() { return stallCount.load() > 0; });
	}
	mAampMPDDownloader->Release();

	EXPECT_TRUE(stallReported);
	EXPECT_EQ(stallCount.load(), 1);
	EXPECT_EQ(reportedThresholdMs.load(), 600u);
}

TEST_F(FunctionalTests, AampMPDDownloader_NoStallReportedWhenPublishTimeAdvances)
{
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> refreshCount(0);
	std::atomic<int> stallCount(0);
	std::mutex refreshMutex;
	std::condition_variable refreshCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &) { stallCount++; });

	auto preProcessCallback = [&]() -> std::pair<std::string, int>
	{
		int refreshIndex;
		{
			std::lock_guard<std::mutex> lock(refreshMutex);
			refreshIndex = refreshCount.fetch_add(1);
		}
		refreshCondition.notify_all();
		const int second = 9 + refreshIndex;
		const std::string publishTime = std::string("2024-11-08T12:53:")
			+ (second < 10 ? "0" : "") + std::to_string(second) + ".725Z";
		return {MakeManifestStallMpd(true, publishTime.c_str()), 200};
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();
	ASSERT_NE(mAampMPDDownloader->GetManifest(true, 2000), nullptr);

	{
		// Three downloads span 1s at the 500ms LL refresh, longer than the 600ms stall threshold.
		std::unique_lock<std::mutex> lock(refreshMutex);
		refreshCondition.wait_for(lock, std::chrono::seconds(5), [&refreshCount] { return refreshCount.load() >= 3; });
	}
	ManifestRefreshStatus refreshStatus = mAampMPDDownloader->GetManifestRefreshStatus();
	mAampMPDDownloader->Release();

	EXPECT_GE(refreshCount.load(), 3);
	EXPECT_EQ(refreshStatus.type, AAMPStatusType::eAAMPSTATUS_OK);
	EXPECT_EQ(refreshStatus.failingForMs, 0);
	EXPECT_EQ(stallCount.load(), 0);
}

TEST_F(FunctionalTests, AampMPDDownloader_NoStallReportedWhenNonLowLatencyPublishTimeAdvancesAtNormalRefreshInterval)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> refreshCount(0);
	std::atomic<int> stallCount(0);
	std::mutex refreshMutex;
	std::condition_variable refreshCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &) { stallCount++; });

	auto preProcessCallback = [&]() -> std::pair<std::string, int>
	{
		int refreshIndex;
		{
			std::lock_guard<std::mutex> lock(refreshMutex);
			refreshIndex = refreshCount.fetch_add(1);
		}
		refreshCondition.notify_all();
		const int second = 9 + refreshIndex;
		const std::string publishTime = std::string("2024-11-08T12:53:")
			+ (second < 10 ? "0" : "") + std::to_string(second) + ".725Z";
		return {MakeManifestStallMpd(false, publishTime.c_str(), "dynamic", "PT3.000S"), 200};
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	// A 3s MUP and 4s available buffer select a 1.5s non-LL refresh interval,
	// longer than the 600ms stall threshold.
	mAampMPDDownloader->SetBufferAvailability(4000);
	mAampMPDDownloader->Start();
	ASSERT_NE(mAampMPDDownloader->GetManifest(true, 2000), nullptr);

	bool gotTwoRefreshes = false;
	{
		std::unique_lock<std::mutex> lock(refreshMutex);
		gotTwoRefreshes = refreshCondition.wait_for(
			lock, std::chrono::seconds(3), [&refreshCount] { return refreshCount.load() >= 2; });
	}
	mAampMPDDownloader->Release();

	ASSERT_TRUE(gotTwoRefreshes);
	EXPECT_GE(refreshCount.load(), 2);
	EXPECT_EQ(stallCount.load(), 0);
}
	
TEST_F(FunctionalTests, AampMPDDownloader_ManifestStallNotReportedForStaticManifest)
{
	std::shared_ptr<ManifestDownloadConfig> inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> stallCount(0);
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &) { stallCount++; });

	auto preProcessCallback = []() -> std::pair<std::string,int>
	{
		return { MakeManifestStallMpd(false, "2024-11-08T12:53:09.725Z", "static"), 200 };
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	mAampMPDDownloader->Start();
	const auto manifest = mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_NE(manifest, nullptr);
	ASSERT_EQ(manifest->mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	ASSERT_FALSE(manifest->mIsLiveManifest);

	// Static manifests are not refreshed, so the initial parse is enough to verify no stall is reported.
	mAampMPDDownloader->Release();

	EXPECT_EQ(stallCount.load(), 0);
}

TEST_F(FunctionalTests, AampMPDDownloader_ManifestStallRearmedAfterPublishTimeAdvance)
{
	struct StallReport
	{
		long long stalledForMs;
		uint64_t segmentDurationMs;
		uint64_t thresholdMs;
		uint64_t publishTimeMs;
	};

	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::mutex reportsMutex;
	std::condition_variable reportsCondition;
	std::vector<StallReport> reports;
	std::atomic<int> stallCount{0};

	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &event)
	{
		{
			std::lock_guard<std::mutex> lock(reportsMutex);
			reports.push_back(
				{event.stalledForMs, event.segmentDurationMs, event.thresholdMs, event.publishTimeMs});
			stallCount.store(static_cast<int>(reports.size()));
		}
		reportsCondition.notify_one();
	});

	auto preProcessCallback = [&]() -> std::pair<std::string, int>
	{
		const char *publishTime = stallCount.load() == 0
			? "2024-11-08T12:53:09.725Z"
			: "2024-11-08T12:53:10.725Z";
		return {MakeManifestStallMpd(true, publishTime, "dynamic", "PT0.5S", "9000"), 200};
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();
	ASSERT_NE(mAampMPDDownloader->GetManifest(true, 2000), nullptr);

	bool gotTwoReports = false;
	{
		std::unique_lock<std::mutex> lock(reportsMutex);
		gotTwoReports = reportsCondition.wait_for(
			lock, std::chrono::seconds(4),
			[&reports]() { return reports.size() >= 2; });
	}

	mAampMPDDownloader->Release();
	ASSERT_TRUE(gotTwoReports);

	std::lock_guard<std::mutex> lock(reportsMutex);
	ASSERT_EQ(reports.size(), 2u);
	EXPECT_GE(reports[0].stalledForMs,
		static_cast<long long>(reports[0].thresholdMs));
	EXPECT_GE(reports[1].stalledForMs,
		static_cast<long long>(reports[1].thresholdMs));
	EXPECT_EQ(reports[0].segmentDurationMs * 3, reports[0].thresholdMs);
	EXPECT_EQ(reports[1].segmentDurationMs * 3, reports[1].thresholdMs);
	EXPECT_LT(reports[0].publishTimeMs, reports[1].publishTimeMs);
}

// Every refresh brings a newer publishTime, so nothing is stalled even though the refresh interval is longer than
// the stall threshold: elapsed time between refreshes is not time without a publishTime advance.
TEST_F(FunctionalTests, AampMPDDownloader_NoStallReportedWhenRefreshIntervalExceedsThreshold)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;

	std::atomic<int> refreshCount(0);
	std::atomic<int> stallCount(0);
	std::mutex refreshMutex;
	std::condition_variable refreshCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &) { stallCount++; });

	auto preProcessCallback = [&]() -> std::pair<std::string, int>
	{
		int refreshIndex;
		{
			std::lock_guard<std::mutex> lock(refreshMutex);
			refreshIndex = refreshCount.fetch_add(1);
		}
		refreshCondition.notify_all();
		const std::string publishTime = "2024-11-08T12:53:" + std::to_string(10 + refreshIndex) + ".725Z";
		// 0.1s segments => 300ms threshold, below the 500ms minimum refresh interval
		std::string mpd = MakeManifestStallMpd(false, publishTime.c_str());
		const std::string segmentDuration = "d=\"18000\"";
		mpd.replace(mpd.find(segmentDuration), segmentDuration.size(), "d=\"9000\"");
		return {mpd, 200};
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	// Non-LL refresh defaults to 3s; a low buffer shortens it to the 500ms minimum.
	mAampMPDDownloader->SetBufferAvailability(1500);
	mAampMPDDownloader->Start();
	ASSERT_NE(mAampMPDDownloader->GetManifest(true, 2000), nullptr);

	{
		std::unique_lock<std::mutex> lock(refreshMutex);
		refreshCondition.wait_for(lock, std::chrono::seconds(5), [&refreshCount] { return refreshCount.load() >= 3; });
	}
	mAampMPDDownloader->Release();

	EXPECT_GE(refreshCount.load(), 3);
	EXPECT_EQ(stallCount.load(), 0);
}

// The segment duration is not fixed for the whole stream: a later manifest with different segments must set the
// stall threshold of its own baseline, not keep the duration read from the first manifest.
TEST_F(FunctionalTests, AampMPDDownloader_ManifestStallThresholdFollowsSegmentDurationChange)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> refreshCount(0);
	std::atomic<uint64_t> reportedSegmentMs(0);
	std::atomic<uint64_t> reportedThresholdMs(0);
	std::atomic<int> stallCount(0);
	std::mutex stallMutex;
	std::condition_variable stallCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &event)
	{
		reportedSegmentMs = event.segmentDurationMs;
		reportedThresholdMs = event.thresholdMs;
		{
			std::lock_guard<std::mutex> lock(stallMutex);
			stallCount++;
		}
		stallCondition.notify_one();
	});

	auto preProcessCallback = [&]() -> std::pair<std::string, int>
	{
		const int refreshIndex = refreshCount.fetch_add(1);
		// The first manifest has 0.6s segments; every later one has 0.2s segments and a frozen, newer publishTime
		std::string mpd = MakeManifestStallMpd(true, refreshIndex == 0 ? "2024-11-08T12:53:09.725Z" : "2024-11-08T12:53:10.725Z");
		if (refreshIndex == 0)
		{
			const std::string segmentDuration = "d=\"18000\"";
			mpd.replace(mpd.find(segmentDuration), segmentDuration.size(), "d=\"54000\"");
		}
		return {mpd, 200};
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();
	ASSERT_NE(mAampMPDDownloader->GetManifest(true, 2000), nullptr);

	bool stallReported = false;
	{
		std::unique_lock<std::mutex> lock(stallMutex);
		stallReported = stallCondition.wait_for(
			lock, std::chrono::seconds(6),
			[&stallCount]() { return stallCount.load() > 0; });
	}
	mAampMPDDownloader->Release();

	ASSERT_TRUE(stallReported);
	EXPECT_EQ(stallCount.load(), 1);
	EXPECT_EQ(reportedSegmentMs.load(), 200u);
	EXPECT_EQ(reportedThresholdMs.load(), 600u);
}

// SegmentTemplate timing can be split: timescale on the AdaptationSet, SegmentTimeline on the Representation.
// The stall threshold must use the merged template, as the segment collector does.
TEST_F(FunctionalTests, AampMPDDownloader_ManifestStallThresholdUsesRepresentationSegmentTimeline)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> stallCount(0);
	std::atomic<uint64_t> reportedSegmentMs(0);
	std::atomic<uint64_t> reportedThresholdMs(0);
	std::mutex stallMutex;
	std::condition_variable stallCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &event)
	{
		reportedSegmentMs = event.segmentDurationMs;
		reportedThresholdMs = event.thresholdMs;
		{
			std::lock_guard<std::mutex> lock(stallMutex);
			stallCount++;
		}
		stallCondition.notify_one();
	});

	// Move the SegmentTimeline from the AdaptationSet's SegmentTemplate into the Representation's
	std::string mpd = MakeManifestStallMpd(false, "2024-11-08T12:53:09.725Z");
	const std::string segmentTimeline = "<SegmentTimeline><S t=\"1377581813\" d=\"18000\" r=\"14\"/></SegmentTimeline>";
	mpd.erase(mpd.find(segmentTimeline), segmentTimeline.size());
	const std::string representationEnd = "frameRate=\"25000/1000\"/>";
	mpd.replace(mpd.find(representationEnd), representationEnd.size(),
		"frameRate=\"25000/1000\"><SegmentTemplate>" + segmentTimeline + "</SegmentTemplate></Representation>");
	ASSERT_EQ(mpd.find("maxSegmentDuration"), std::string::npos);

	// publishTime never advances
	auto preProcessCallback = [mpd]() -> std::pair<std::string, int>
	{
		return {mpd, 200};
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	// Non-LL refresh defaults to 3s; a low buffer shortens it to the 500ms minimum.
	mAampMPDDownloader->SetBufferAvailability(1500);
	mAampMPDDownloader->Start();
	ASSERT_NE(mAampMPDDownloader->GetManifest(true, 2000), nullptr);

	bool stallReported = false;
	{
		std::unique_lock<std::mutex> lock(stallMutex);
		stallReported = stallCondition.wait_for(
			lock, std::chrono::seconds(4),
			[&stallCount]() { return stallCount.load() > 0; });
	}
	mAampMPDDownloader->Release();

	ASSERT_TRUE(stallReported);
	EXPECT_EQ(stallCount.load(), 1);
	EXPECT_EQ(reportedSegmentMs.load(), 200u);
	EXPECT_EQ(reportedThresholdMs.load(), 600u);
}

// A different publishTime is not necessarily a newer one. When cached responses alternate between two old copies of
// the manifest, the stream is stuck although every refresh differs from the last; it must still be reported.
TEST_F(FunctionalTests, AampMPDDownloader_ManifestStallReportedWhenPublishTimeAlternatesBetweenStaleCopies)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	const char *newerCopy = "2024-11-08T12:53:10.725Z";
	const char *olderCopy = "2024-11-08T12:53:09.725Z";

	std::atomic<int> refreshCount(0);
	std::atomic<int> stallCount(0);
	std::atomic<long long> reportedStalledMs(0);
	std::atomic<uint64_t> reportedThresholdMs(0);
	std::atomic<uint64_t> reportedPublishTimeMs(0);
	std::mutex stallMutex;
	std::condition_variable stallCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &event)
	{
		reportedStalledMs = event.stalledForMs;
		reportedThresholdMs = event.thresholdMs;
		reportedPublishTimeMs = event.publishTimeMs;
		{
			std::lock_guard<std::mutex> lock(stallMutex);
			stallCount++;
		}
		stallCondition.notify_one();
	});

	// Every download differs from the previous one (newer, older, newer, ...) but never moves past the newer copy
	auto preProcessCallback = [&]() -> std::pair<std::string, int>
	{
		return {MakeManifestStallMpd(true, refreshCount++ % 2 == 0 ? newerCopy : olderCopy), 200};
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();
	ASSERT_NE(mAampMPDDownloader->GetManifest(true, 2000), nullptr);

	bool stallReported = false;
	{
		std::unique_lock<std::mutex> lock(stallMutex);
		stallReported = stallCondition.wait_for(
			lock, std::chrono::seconds(4),
			[&stallCount]() { return stallCount.load() > 0; });
	}
	mAampMPDDownloader->Release();

	ASSERT_TRUE(stallReported);
	EXPECT_EQ(stallCount.load(), 1);
	EXPECT_GE(reportedStalledMs.load(), 600);
	EXPECT_EQ(reportedThresholdMs.load(), 600u);
	// The stall is for the newest publishTime that was ever seen, not for the older copy
	EXPECT_EQ(reportedPublishTimeMs.load(), static_cast<uint64_t>(ISO8601DateTimeToUTCSeconds(newerCopy) * 1000.0));
}

// Once MPD@publishTime disappears, the previous baseline must not trigger a later stall report.
TEST_F(FunctionalTests, AampMPDDownloader_ManifestStallTrackingClearedWhenPublishTimeDisappears)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> refreshCount(0);
	std::atomic<int> stallCount(0);
	std::mutex refreshMutex;
	std::condition_variable refreshCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &) { stallCount++; });

	const std::string publishTime = "2024-11-08T12:53:09.725Z";
	const std::string publishTimeAttribute = " publishTime=\"2024-11-08T12:53:09.725Z\"";
	std::string mpdWithoutPublishTime = MakeManifestStallMpd(true, publishTime.c_str());
	const size_t publishTimePosition = mpdWithoutPublishTime.find(publishTimeAttribute);
	ASSERT_NE(publishTimePosition, std::string::npos);
	mpdWithoutPublishTime.erase(publishTimePosition, publishTimeAttribute.size());
	ASSERT_EQ(mpdWithoutPublishTime.find("publishTime"), std::string::npos);
	const std::string timelineStart = "t=\"1377581813\"";
	ASSERT_NE(mpdWithoutPublishTime.find(timelineStart), std::string::npos);

	auto preProcessCallback = [&]() -> std::pair<std::string, int>
	{
		int refreshIndex;
		{
			std::lock_guard<std::mutex> lock(refreshMutex);
			refreshIndex = refreshCount.fetch_add(1);
		}
		refreshCondition.notify_all();
		if (refreshIndex == 0)
		{
			return {MakeManifestStallMpd(true, publishTime.c_str()), 200};
		}

		std::string mpd = mpdWithoutPublishTime;
		const uint64_t timelineStartTime = 1377581813ULL + static_cast<uint64_t>(refreshIndex) * 18000;
		const std::string updatedTimelineStart = "t=\"" + std::to_string(timelineStartTime) + "\"";
		mpd.replace(mpd.find(timelineStart), timelineStart.size(), updatedTimelineStart);
		return {mpd, 200};
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	DownloaderReleaseGuard guard{mAampMPDDownloader};
	mAampMPDDownloader->Start();
	const auto manifest = mAampMPDDownloader->GetManifest(true, 2000);
	ASSERT_NE(manifest, nullptr);
	ASSERT_EQ(manifest->mMPDStatus, AAMPStatusType::eAAMPSTATUS_OK);
	ASSERT_TRUE(manifest->mIsLiveManifest);

	{
		// The initial manifest has publishTime; then three advancing refreshes omit it.
		std::unique_lock<std::mutex> lock(refreshMutex);
		refreshCondition.wait_for(lock, std::chrono::seconds(5), [&refreshCount] { return refreshCount.load() >= 4; });
	}
	mAampMPDDownloader->Release();

	EXPECT_GE(refreshCount.load(), 4);
	EXPECT_EQ(stallCount.load(), 0);
}

// Registering again replaces the previous callback: only the latest one receives the stall.
TEST_F(FunctionalTests, AampMPDDownloader_RegisterEventCallbackReplacesPreviousCallback)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> replacedCount(0);
	std::atomic<int> latestCount(0);
	std::mutex stallMutex;
	std::condition_variable stallCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &) { replacedCount++; });
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &)
	{
		{
			std::lock_guard<std::mutex> lock(stallMutex);
			latestCount++;
		}
		stallCondition.notify_one();
	});

	// publishTime never advances
	auto preProcessCallback = []() -> std::pair<std::string,int>
	{
		return { MakeManifestStallMpd(true, "2024-11-08T12:53:09.725Z"), 200 };
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();
	ASSERT_NE(mAampMPDDownloader->GetManifest(true, 2000), nullptr);

	bool stallReported = false;
	{
		std::unique_lock<std::mutex> lock(stallMutex);
		stallReported = stallCondition.wait_for(
			lock, std::chrono::seconds(5),
			[&latestCount]() { return latestCount.load() > 0; });
	}
	mAampMPDDownloader->Release();

	EXPECT_TRUE(stallReported);
	EXPECT_EQ(latestCount.load(), 1);
	EXPECT_EQ(replacedCount.load(), 0);
}

// After UnRegisterEventCallback() a stall is dropped instead of reported.
TEST_F(FunctionalTests, AampMPDDownloader_UnRegisterEventCallbackStopsStallEvents)
{
	auto inpData = std::make_shared<ManifestDownloadConfig>(-1);
	inpData->mTuneUrl = url1;
	inpData->mIsLLDConfigEnabled = true;

	std::atomic<int> refreshCount(0);
	std::atomic<int> stallCount(0);
	std::mutex refreshMutex;
	std::condition_variable refreshCondition;
	mAampMPDDownloader->RegisterEventCallback([&](const ManifestEvent &) { stallCount++; });
	mAampMPDDownloader->UnRegisterEventCallback();

	// publishTime never advances, so a registered callback would be called by the third download
	auto preProcessCallback = [&]() -> std::pair<std::string,int>
	{
		{
			std::lock_guard<std::mutex> lock(refreshMutex);
			refreshCount++;
		}
		refreshCondition.notify_all();
		return { MakeManifestStallMpd(true, "2024-11-08T12:53:09.725Z"), 200 };
	};

	mAampMPDDownloader->Initialize(inpData, appName, preProcessCallback);
	mAampMPDDownloader->Start();
	ASSERT_NE(mAampMPDDownloader->GetManifest(true, 2000), nullptr);

	{
		// Three downloads span 1s at the 500ms LL refresh, longer than the 600ms stall threshold.
		std::unique_lock<std::mutex> lock(refreshMutex);
		refreshCondition.wait_for(lock, std::chrono::seconds(5), [&refreshCount] { return refreshCount.load() >= 3; });
	}
	mAampMPDDownloader->Release();

	EXPECT_GE(refreshCount.load(), 3);
	EXPECT_EQ(stallCount.load(), 0);
}
