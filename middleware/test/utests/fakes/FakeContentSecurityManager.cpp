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
 * @file FakeContentSecurityManager.cpp
 * @brief Fake implementation for ContentSecurityManager
 */

#include "ContentSecurityManager.h"
#include <string.h>
#include "_base64.h"
#include <inttypes.h> // For PRId64
#include <uuid/uuid.h>
#include <type_traits>
#include <utility>

using SessionId = decltype(
	std::declval<ContentSecurityManagerSession>().getSessionID());
using SessionIdParam = std::conditional_t<
	std::is_arithmetic_v<SessionId>, SessionId, const SessionId&>;
using WatermarkCallback = std::remove_reference_t<
	decltype(ContentSecurityManager::getWatermarkSessionEvent_CB())>;

static ContentSecurityManager *Instance = nullptr; /**< singleton instance*/

/* mutex GetInstance() & DestroyInstance() to improve thread safety
 * There is still a race between using the pointer returned from GetInstance() and calling DestroyInstance()*/
static std::mutex InstanceMutex;

/**
 * @brief To get ContentSecurityManager instance
 */
ContentSecurityManager* ContentSecurityManager::GetInstance()
{
	return Instance;
}

/**
 * @brief To release ContentSecurityManager singelton instance
 */
void ContentSecurityManager::DestroyInstance()
{
}

bool ContentSecurityManager::AcquireLicense( std::string clientId, std::string appId, const char* licenseUrl, const char* moneyTraceMetdata[][2],
					const char* accessAttributes[][2], const char* contentMetdata, size_t contMetaLen,
					const char* licenseRequest, size_t licReqLen, const char* keySystemId,
					const char* mediaUsage, const char* accessToken, size_t accTokenLen,
					ContentSecurityManagerSession &session,
					char** licenseResponse, size_t* licenseResponseLength, int32_t* statusCode, int32_t* reasonCode, int32_t* businessStatus, bool isVideoMuted, int sleepTime)
{
	return false;
}

/**
 * @brief get session token
 */
bool ContentSecurityManager::getSessionToken(std::string &token)
{
	return false;
}

/**
 * @brief To update session state to SecManager
 */
bool ContentSecurityManager::UpdateSessionState(SessionIdParam sessionId, bool active)
{
	return false;
}

/**
 * @brief To update session state to SecManager
 */
bool ContentSecurityManager::setVideoWindowSize(SessionIdParam sessionId, int64_t video_width, int64_t video_height)
{
       return false;
}

/**
 * @brief To set Playback Speed State to SecManager
 */
bool ContentSecurityManager::setPlaybackSpeedState(SessionIdParam sessionId, int64_t playback_speed, int64_t playback_position)
{
       return false;
}

/**
 * @brief To notify SecManager to release a session
 */
void ContentSecurityManager::ReleaseSession(SessionIdParam sessionId)
{
	return;
}

/**
 * @brief To set Watermark Session callback
 */
void ContentSecurityManager::setWatermarkSessionEvent_CB(const WatermarkCallback& callback)
{
	return;
}

/**
 * @brief To set Watermark Session callback
 */
WatermarkCallback& ContentSecurityManager::getWatermarkSessionEvent_CB( )
{
	static WatermarkCallback callback = nullptr;
	return callback;
}

void ContentSecurityManager::UseFireboltSDK(bool status)
{
	return;
}

/**
 * @brief To generate UUID
 */
void uuid_generate(uuid_t out)
{
	return;
}

/**
 * @brief To parse UUID
 */
void uuid_unparse(const uuid_t uu, char *out)
{
	return;
}
