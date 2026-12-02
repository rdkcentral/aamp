/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2025 RDK Management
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
 * @file ContentSecurityManager.cpp
 * @brief Class impl for ContentSecurityManager
 */

#include "ContentProtectionFirebolt.h"
#include "ContentSecurityManager.h"
#include "PlayerLogManager.h"
#include <string.h>
#include <chrono>
#include "_base64.h"
#include <inttypes.h> // For PRId64
#include <fstream>
#include <sstream>
#include <string>
#if defined(USE_SECMANAGER)
#include "SecManagerThunder.h"
#endif

#define SECMANAGER_CALL_SIGN "org.rdk.SecManager.1"
#define WATERMARK_PLUGIN_CALLSIGN "org.rdk.Watermark.1"
//#define RDKSHELL_CALLSIGN "org.rdk.RDKShell.1"   //need to be used instead of WATERMARK_PLUGIN_CALLSIGN if RDK Shell is used for rendering watermark

static ContentSecurityManager *Instance = nullptr; /**< singleton instance*/

std::function<void(uint32_t, uint32_t, const std::string&)> ContentSecurityManager::SendWatermarkSessionEvent_CB;

/* mutex GetInstance() & DestroyInstance() to improve thread safety
 * There is still a race between using the pointer returned from GetInstance() and calling DestroyInstance()*/
static std::mutex InstanceMutex;
static bool mUseFireboltSDK = false;

/**
 * @brief To get ContentSecurityManager instance
 */
ContentSecurityManager* ContentSecurityManager::GetInstance()
{
	std::lock_guard<std::mutex> lock{InstanceMutex};
	if(Instance == nullptr)
	{
/* Firebolt is applicable to all builds which uses either secmanager or secclient */
#if defined(USE_SECCLIENT) || defined(USE_SECMANAGER)
		if(mUseFireboltSDK)
		{
			Instance = new ContentProtectionFirebolt();
		}
		else
		{
#if defined(USE_SECMANAGER)
			Instance = new SecManagerThunder();
#endif
		}
#else
		Instance = new FakeSecManager();
#endif
	}
	return Instance;
}

/**
 * @brief To release ContentSecurityManager singelton instance
 */
void ContentSecurityManager::DestroyInstance()
{
	std::lock_guard<std::mutex> lock{InstanceMutex};
	if (Instance)
	{
		delete Instance;
		Instance = nullptr;
	}
}

/**
 * @brief To acquire an access token from auth service
 */
bool ContentSecurityManager::getSessionToken(std::string &token)
{
	return false;
}

/**
 * @brief To indicate whether application support firebolt capability
 */
void ContentSecurityManager::UseFireboltSDK(bool status)
{
	MW_LOG_INFO("Set Use Firebolt SDK as %d",status);
	mUseFireboltSDK = status;
}

std::size_t ContentSecurityManager::getInputSummaryHash(const char* moneyTraceMetadata[][2], const char* contentMetadata,
		size_t contMetaLen, const char* licenseRequest, const char* keySystemId,
		const char* mediaUsage, const char* accessToken, bool isVideoMuted)
{
	std::stringstream ss;
	ss<< moneyTraceMetadata[0][1]<<isVideoMuted<<//sessionConfiguration (only variables)
		//ignoring hard coded aspectDimensions 
		keySystemId<<mediaUsage<<accessToken<<contentMetadata<<licenseRequest;

	std::string InputSummary =  ss.str();

	auto returnHash = std::hash<std::string>{}(InputSummary);
	MW_LOG_INFO("SecManager input summary hash: %zu", returnHash);

	return returnHash;
}

bool ContentSecurityManager::AcquireLicense(std::string clientId, std::string appId, const char* licenseUrl, const char* moneyTraceMetadata[][2],
		const char* accessAttributes[][2], const char* contentMetadata, size_t contMetaLen,
		const char* licenseRequest, size_t licReqLen, const char* keySystemId,
		const char* mediaUsage, const char* accessToken, size_t accTokenLen,
		ContentSecurityManagerSession &session,
		char** licenseResponse, size_t* licenseResponseLength, int32_t* statusCode, int32_t* reasonCode, int32_t* businessStatus, bool isVideoMuted, int sleepTime)
{
	const auto acquireStart = std::chrono::steady_clock::now();
	const auto inputHashStart = std::chrono::steady_clock::now();
	bool success = false;
	auto inputSummaryHash = getInputSummaryHash(moneyTraceMetadata, contentMetadata,
			contMetaLen, licenseRequest, keySystemId,
			mediaUsage, accessToken, isVideoMuted);
	const auto inputHashUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - inputHashStart).count();
	long long sessionStateUs = 0;
	long long openUpdateUs = 0;
	bool sessionValid = false;
	bool inputMatches = false;

	if(!session.isSessionValid())
	{
		MW_LOG_INFO("%s, open new session.", session.ToString().c_str());
	}
	else if(inputSummaryHash==session.getInputSummaryHash())
	{
		sessionValid = true;
		inputMatches = true;
		MW_LOG_INFO("%s, & input data matches, set session to active.", session.ToString().c_str());
		const auto sessionStateStart = std::chrono::steady_clock::now();
		success = UpdateSessionState(session.getSessionID(), true);
		sessionStateUs = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - sessionStateStart).count();
	}
	else
	{
		sessionValid = true;
		MW_LOG_INFO("%s but the input data has changed, update session.", session.ToString().c_str());
	}

	if(!success)
	{
		/*old AcquireLicense() code used for open & update (expected operation) and
		 * if setPlaybackSessionState doesn't have the expected result*/
		const auto openUpdateStart = std::chrono::steady_clock::now();
		success = AcquireLicenseOpenOrUpdate( std::move(clientId), std::move(appId), licenseUrl, moneyTraceMetadata,
				accessAttributes, contentMetadata, contMetaLen,
				licenseRequest, licReqLen, keySystemId,
				mediaUsage, accessToken, accTokenLen,
				session,
				licenseResponse, licenseResponseLength, statusCode, reasonCode,
				businessStatus, isVideoMuted, sleepTime);
		openUpdateUs = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - openUpdateStart).count();
	}
	const auto totalUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - acquireStart).count();
	MW_LOG_INFO("DRM_TIMING stage=content_security_acquire total_us=%lld input_hash_us=%lld"
			" session_state_us=%lld open_update_us=%lld session_valid=%d input_match=%d result=%d",
			static_cast<long long>(totalUs), static_cast<long long>(inputHashUs),
			sessionStateUs, openUpdateUs, sessionValid, inputMatches, success);
	return success;
}

/**
 * @brief To update session state to SecManager
 */
bool ContentSecurityManager::UpdateSessionState(int64_t sessionId, bool active)
{
	const auto start = std::chrono::steady_clock::now();
	bool success = false;
	success = SetDrmSessionState(sessionId, active);
	const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - start).count();
	MW_LOG_INFO("DRM_TIMING stage=content_security_update_session_state elapsed_us=%lld active=%d result=%d",
			static_cast<long long>(elapsedUs), active, success);
	return success;
}

/**
 * @brief To notify SecManager to release a session
 */
void ContentSecurityManager::ReleaseSession(int64_t sessionId)
{
	const auto start = std::chrono::steady_clock::now();
	CloseDrmSession(sessionId);
	const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - start).count();
	MW_LOG_INFO("DRM_TIMING stage=content_security_release_session elapsed_us=%lld",
			static_cast<long long>(elapsedUs));
}

/**
 * @brief To update session state to SecManager
 */
bool ContentSecurityManager::setVideoWindowSize(int64_t sessionId, int64_t video_width, int64_t video_height)
{
	bool rpcResult = false;
	rpcResult = setWindowSize(sessionId, video_width, video_height);
	return rpcResult;
}

/**
 * @brief To set Playback Speed State to SecManager
 */
bool ContentSecurityManager::setPlaybackSpeedState(int64_t sessionId, int64_t playback_speed, int64_t playback_position)
{
	bool rpcResult = false;
	rpcResult = SetPlaybackPosition(sessionId, static_cast<float>(playback_speed), static_cast<int32_t>(playback_position));
	return rpcResult;
}

/**
 * @brief To set Watermark Session callback
 */
void ContentSecurityManager::setWatermarkSessionEvent_CB(const std::function<void(uint32_t, uint32_t, const std::string&)>& callback)
{
	SendWatermarkSessionEvent_CB = callback;
	return;
}

/**
 * @brief To set Watermark Session callback
 */
std::function<void(uint32_t, uint32_t, const std::string&)>& ContentSecurityManager::getWatermarkSessionEvent_CB( )
{
	return SendWatermarkSessionEvent_CB;
}

