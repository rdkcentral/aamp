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
 * @file DrmSessionManager.cpp
 * @brief Source file for DrmSessionManager.
 */

#include "DrmSessionManager.h"
#include "_base64.h"
#include <iostream>
#include <memory>
#include "DrmHelper.h"
#include <inttypes.h>
#include "PlayerUtils.h"
#include "ContentSecurityManager.h"
#define DRM_METADATA_TAG_START "<ckm:policy xmlns:ckm=\"urn:ccp:ckm\">"
#define DRM_METADATA_TAG_END "</ckm:policy>"
#define SESSION_TOKEN_URL "http://localhost:50050/authService/getSessionToken"

#define INVALID_SESSION_SLOT -1
#define DEFAULT_CDM_WAIT_TIMEOUT_MS 2000

namespace
{
thread_local drm_session_detail::OperationContext* currentStorageOperation = nullptr;

bool HasStorageOperation(const std::mutex* lockKey)
{
	for (auto* operation = currentStorageOperation; operation != nullptr;
			operation = operation->previous)
	{
		if (operation->lockKey == lockKey)
		{
			return true;
		}
	}
	return false;
}

void PushStorageOperation(drm_session_detail::OperationContext& operation,
		const std::mutex* lockKey)
{
	operation.lockKey = lockKey;
	operation.previous = currentStorageOperation;
	currentStorageOperation = &operation;
}

void PopStorageOperation(drm_session_detail::OperationContext& operation)
{
	if (currentStorageOperation == &operation)
	{
		currentStorageOperation = operation.previous;
	}
	else
	{
		auto* current = currentStorageOperation;
		while (current != nullptr && current->previous != &operation)
		{
			current = current->previous;
		}
		if (current != nullptr)
		{
			current->previous = operation.previous;
		}
	}
	operation.lockKey = nullptr;
	operation.previous = nullptr;
}

class ScopedDrmSessionReservation
{
public:
	ScopedDrmSessionReservation(DrmSessionContext& sessionContext, std::mutex& managerMutex,
			std::condition_variable& managerCondition, const DrmSessionReservationToken& token)
		: mSessionContext(sessionContext)
		, mManagerMutex(managerMutex)
		, mManagerCondition(managerCondition)
		, mToken(token)
	{
	}

	~ScopedDrmSessionReservation()
	{
		std::lock_guard<std::mutex> lock(mManagerMutex);
		mSessionContext.CompleteReservation(mToken, mToken.slot);
		mManagerCondition.notify_all();
	}

	DrmSessionRequestContext GetRequestContext() const
	{
		DrmSessionRequestContext context;
		context.reservation = mToken;
		context.sessionIdentity = {INVALID_SESSION_SLOT, 0};
		context.hasSessionIdentity = false;
		context.securityManagerSessionLockHeld = false;
		return context;
	}

private:
	DrmSessionContext& mSessionContext;
	std::mutex& mManagerMutex;
	std::condition_variable& mManagerCondition;
	DrmSessionReservationToken mToken;
};

class ScopedCreateOperation
{
public:
	ScopedCreateOperation(std::mutex& mutex, std::condition_variable& condition, size_t& activeCount)
		: mMutex(mutex)
		, mCondition(condition)
		, mActiveCount(activeCount)
		, mOperationContext{nullptr, nullptr}
	{
		PushStorageOperation(mOperationContext, &mutex);
	}

	~ScopedCreateOperation()
	{
		{
			std::lock_guard<std::mutex> lock(mMutex);
			--mActiveCount;
			mCondition.notify_all();
		}
		PopStorageOperation(mOperationContext);
	}

private:
	std::mutex& mMutex;
	std::condition_variable& mCondition;
	size_t& mActiveCount;
	drm_session_detail::OperationContext mOperationContext;
};
}

DrmSessionManager::ScopedStorageOperation::ScopedStorageOperation(
		DrmSessionManager& manager, bool waitForResize)
	: mManager(manager)
	, mOperationContext{nullptr, nullptr}
	, mActive(mManager.BeginStorageOperation(waitForResize, mOperationContext))
{
}

DrmSessionManager::ScopedStorageOperation::~ScopedStorageOperation()
{
	if (mActive)
	{
		mManager.EndStorageOperation(mOperationContext);
	}
}

/**
 * @brief KeyIdEntries constructor.
 */
KeyIdEntries::KeyIdEntries() : creationTime(0), isFailedKeyEntries(false), isPrimaryKeyId(false), data()
{
}


/**
 *  @brief DrmSessionManager constructor.
 */
DrmSessionManager::DrmSessionManager(int maxDrmSessions, void *player, std::function<void(uint32_t, uint32_t, const std::string&)> watermarkSessionUpdateCallback) : drmSessionContexts(NULL),
		cachedKeyIDs(NULL), accessToken(NULL),
		accessTokenLen(0), sessionMgrState(SessionMgrState::eSESSIONMGR_ACTIVE), accessTokenMutex(),
		cachedKeyMutex()
		,mEnableAccessAttributes(true)
		,mDrmSessionLock()
		,mDrmSessionCondition()
		,mActiveCreateRequests(0)
		,mSessionStorageResizing(false)
		,mShuttingDown(false)
		,mSessionIdentitySequence(0)
		,mMaxDRMSessions(maxDrmSessions)
		,playerSecInstance(nullptr)
		,mContentSecurityManagerSession()
		,mIsVideoOnMute(false)
 		,mCurrentSpeed(0)
		,mFirstFrameSeen(false)
		,mPlayerSendWatermarkSessionUpdateEventCB(watermarkSessionUpdateCallback)
{
	drmSessionContexts	= new DrmSessionContext[mMaxDRMSessions];
	cachedKeyIDs		= new KeyIdEntries[mMaxDRMSessions];
	m_drmConfigParam = new configs();
	playerSecInstance = new PlayerSecInterface();

	registerCallback();

	MW_LOG_INFO("DrmSessionManager MaxSession:%d",mMaxDRMSessions);
}

/**
 *  @brief DrmSessionManager Destructor.
 */
DrmSessionManager::~DrmSessionManager()
{
	ShutdownAndDrain();
	clearAccessToken();
	clearSessionDataInternal();
	MW_SAFE_DELETE_ARRAY(drmSessionContexts);
	MW_SAFE_DELETE_ARRAY(cachedKeyIDs);
	MW_SAFE_DELETE(playerSecInstance);
	ContentSecurityManager::setWatermarkSessionEvent_CB(nullptr);
}

bool DrmSessionManager::WaitForStorageAdmission(
		std::unique_lock<std::mutex>& managerGuard, bool waitForResize)
{
	if (mShuttingDown)
	{
		return false;
	}
	if (HasStorageOperation(&mDrmSessionLock))
	{
		return true;
	}
	if (!waitForResize && mSessionStorageResizing)
	{
		return false;
	}
	if (waitForResize)
	{
		mDrmSessionCondition.wait(managerGuard, [this]()
		{
			return !mSessionStorageResizing || mShuttingDown;
		});
	}
	return !mShuttingDown && !mSessionStorageResizing;
}

bool DrmSessionManager::BeginStorageOperation(bool waitForResize,
		drm_session_detail::OperationContext& operationContext)
{
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, waitForResize))
	{
		return false;
	}
	++mActiveCreateRequests;
	PushStorageOperation(operationContext, &mDrmSessionLock);
	return true;
}

void DrmSessionManager::EndStorageOperation(
		drm_session_detail::OperationContext& operationContext)
{
	{
		std::lock_guard<std::mutex> managerGuard(mDrmSessionLock);
		--mActiveCreateRequests;
		mDrmSessionCondition.notify_all();
	}
	PopStorageOperation(operationContext);
}

void DrmSessionManager::ShutdownAndDrain()
{
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	mShuttingDown = true;
	sessionMgrState = SessionMgrState::eSESSIONMGR_INACTIVE;
	mDrmSessionCondition.notify_all();
	mDrmSessionCondition.wait(managerGuard, [this]()
	{
		return !mSessionStorageResizing;
	});
	if (drmSessionContexts != nullptr)
	{
		for (int i = 0; i < mMaxDRMSessions; ++i)
		{
			drmSessionContexts[i].InvalidateReservation();
			drmSessionContexts[i].sessionIdentityValid.store(false,
					std::memory_order_release);
		}
	}
	mDrmSessionCondition.notify_all();
	mDrmSessionCondition.wait(managerGuard, [this]()
	{
		return mActiveCreateRequests == 0;
	});
}
void DrmSessionManager::UpdateDRMConfig(
                bool useSecManager,
		bool enablePROutputProtection,
		bool propagateURIParam,
		bool isFakeTune,
		bool wideVineKIDWorkaround,
		bool useFireboltSDK)
{
        m_drmConfigParam->mUseSecManager = useSecManager;
	m_drmConfigParam->mUseFireboltSDK = useFireboltSDK;
	m_drmConfigParam->mEnablePROutputProtection = enablePROutputProtection;
	m_drmConfigParam->mPropagateURIParam = propagateURIParam;
	m_drmConfigParam->mIsFakeTune = isFakeTune;
	m_drmConfigParam->mIsWVKIDWorkaround = wideVineKIDWorkaround;

}

/**
 *  @brief  Clean up the memory used by session variables.
 */
void DrmSessionManager::clearSessionData()
{
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, true))
	{
		return;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);
	managerGuard.unlock();
	clearSessionDataInternal();
}

void DrmSessionManager::clearSessionDataInternal()
{
	MW_LOG_WARN(" DrmSessionManager:: Clearing session data");
	{
		std::lock_guard<std::mutex> managerGuard(mDrmSessionLock);
		if (drmSessionContexts != NULL)
		{
			for (int i = 0; i < mMaxDRMSessions; i++)
			{
				drmSessionContexts[i].InvalidateReservation();
				drmSessionContexts[i].sessionIdentityValid.store(false,
						std::memory_order_release);
				drmSessionContexts[i].sessionIdentityGeneration.store(
						NextSessionIdentityGeneration(), std::memory_order_release);
			}
		}
		mDrmSessionCondition.notify_all();
	}
	for(int i = 0 ; i < mMaxDRMSessions; i++)
	{
		if (drmSessionContexts != NULL)
		{
			DrmSession* session = nullptr;
			{
				std::lock_guard<std::mutex> sessionGuard(drmSessionContexts[i].sessionMutex);
				session = drmSessionContexts[i].drmSession;
				if (session != nullptr)
				{
					session->BeginDestruction();
					drmSessionContexts[i].drmSession = nullptr;
				}
				drmSessionContexts[i].data.clear();
			}
			if (session != nullptr)
			{
				/* DELIA-70726 fix: block until any in-flight use of this session has
				 * completed before freeing the object. */
				session->WaitForDestruction();
				delete session;
			}
		}

		{
			std::lock_guard<std::mutex> guard(cachedKeyMutex);
			if (cachedKeyIDs != NULL)
			{
				cachedKeyIDs[i] = KeyIdEntries();
			}
		}
	}
}

/**
 * @brief Set Session manager state
 */
void DrmSessionManager::setSessionMgrState(SessionMgrState state)
{
	std::unique_lock<std::mutex> guard(mDrmSessionLock);
	if (!WaitForStorageAdmission(guard, true))
	{
		return;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);
	sessionMgrState = state;
	if (state == SessionMgrState::eSESSIONMGR_INACTIVE && drmSessionContexts != nullptr)
	{
		for (int i = 0; i < mMaxDRMSessions; i++)
		{
			drmSessionContexts[i].InvalidateReservation();
			drmSessionContexts[i].sessionIdentityGeneration.store(
					NextSessionIdentityGeneration(), std::memory_order_release);
		}
	}
	mDrmSessionCondition.notify_all();
}

/**
 * @brief Get Session manager state
 */
SessionMgrState DrmSessionManager::getSessionMgrState()
{
	std::lock_guard<std::mutex> guard(mDrmSessionLock);
	return sessionMgrState;
}

/**
 * @brief Clean up the failed keyIds.
 */
void DrmSessionManager::clearFailedKeyIds()
{
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, true))
	{
		return;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);
	managerGuard.unlock();

	std::lock_guard<std::mutex> guard(cachedKeyMutex);
	for(int i = 0 ; i < mMaxDRMSessions; i++)
	{
		if(cachedKeyIDs[i].isFailedKeyEntries)
		{
			if(!cachedKeyIDs[i].data.empty())
			{
				cachedKeyIDs[i].data.clear();
			}
			cachedKeyIDs[i].isFailedKeyEntries = false;
			cachedKeyIDs[i].creationTime = 0;
		}
		cachedKeyIDs[i].isPrimaryKeyId = false;
	}
}

/**
 *  @brief Clean up the memory for accessToken.
 */
void DrmSessionManager::clearAccessToken()
{
	if(accessToken)
	{
		free(accessToken);
		accessToken = NULL;
		accessTokenLen = 0;
	}
}

/**
 * @brief Get the failed key ID status for a specific session
 */
bool DrmSessionManager::getFailedKeyIdStatus(int sessionIndex)
{
	bool rc = false;
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, true))
	{
		return false;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);
	managerGuard.unlock();
	std::lock_guard<std::mutex> guard(cachedKeyMutex);
	if (sessionIndex >= 0 && sessionIndex < mMaxDRMSessions && cachedKeyIDs)
	{
		rc = cachedKeyIDs[sessionIndex].isFailedKeyEntries;
	}
	return rc;
}

/**
 * @brief Clean up the Session Data if license key acquisition failed or if LicenseCaching is false.
 */
void DrmSessionManager::clearDrmSession(bool forceClearSession)
{
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, true))
	{
		return;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);
	managerGuard.unlock();

	for(int i = 0 ; i < mMaxDRMSessions; i++)
	{
		// Clear the session data if license key acquisition failed or if forceClearSession is true in the case of LicenseCaching is false.
		bool shouldClear = false;
		{
			std::lock_guard<std::mutex> cacheGuard(cachedKeyMutex);
			shouldClear = cachedKeyIDs != nullptr &&
					(cachedKeyIDs[i].isFailedKeyEntries || forceClearSession);
		}
		if(shouldClear && drmSessionContexts != NULL)
		{
			{
				std::lock_guard<std::mutex> reservationGuard(mDrmSessionLock);
				drmSessionContexts[i].InvalidateReservation();
				drmSessionContexts[i].sessionIdentityValid.store(false,
						std::memory_order_release);
				drmSessionContexts[i].sessionIdentityGeneration.store(
						NextSessionIdentityGeneration(), std::memory_order_release);
				mDrmSessionCondition.notify_all();
			}
			DrmSession* session = nullptr;
			{
				std::lock_guard<std::mutex> sessionGuard(drmSessionContexts[i].sessionMutex);
				session = drmSessionContexts[i].drmSession;
				if (session != nullptr)
				{
					session->BeginDestruction();
					drmSessionContexts[i].drmSession = nullptr;
					drmSessionContexts[i].data.clear();
				}
			}
			if (session != nullptr)
			{
				MW_LOG_WARN("DrmSessionManager:: Clearing failed Session Data Slot : %d", i);
				/* DELIA-70726 fix: see clearSessionData() for rationale. */
				session->WaitForDestruction();
				delete session;
			}
		}
	}
}


void DrmSessionManager::setVideoWindowSize(int width, int height)
{
	ContentSecurityManagerSession localSession;
	{
		std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
		localSession = mContentSecurityManagerSession;
	}
	int maxSessions = 0;
	{
		std::lock_guard<std::mutex> managerGuard(mDrmSessionLock);
		maxSessions = mMaxDRMSessions;
	}
	MW_LOG_WARN("In DrmSessionManager:: setting video window size w:%d x h:%d mMaxDRMSessions=%d sessionID=[%" PRId64 "]",width,height,maxSessions,localSession.getSessionID());
	if(localSession.isSessionValid())
	{
		MW_LOG_WARN("In DrmSessionManager:: valid session ID. Calling setVideoWindowSize().");
		ContentSecurityManager::GetInstance()->setVideoWindowSize(localSession.getSessionID(), width, height);
	}
}
/**
 * @brief Deactivate the session while video on mute and then activate it and update the speed once video is unmuted
 */
void DrmSessionManager::setVideoMute(bool live, double currentLatency, bool livepoint , double liveOffsetMs,bool isVideoOnMute, double positionMs)
{
	MW_LOG_WARN("Video mute status (new): %d, state changed: %.1s, pos: %f", isVideoOnMute, (isVideoOnMute == mIsVideoOnMute) ? "N":"Y", positionMs);

	mIsVideoOnMute.store(isVideoOnMute);
	ContentSecurityManagerSession localSession;
	{
		std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
		localSession = mContentSecurityManagerSession;
	}
	if(localSession.isSessionValid())
	{
		ContentSecurityManager::GetInstance()->UpdateSessionState(localSession.getSessionID(), !mIsVideoOnMute.load());
		if(!mIsVideoOnMute.load())
		{
			//this is required as secmanager waits for speed update to show wm once session is active
			int speed=mCurrentSpeed.load();
			MW_LOG_INFO("Setting speed after video unmute %d ", speed);
			setPlaybackSpeedState(live, currentLatency, livepoint, liveOffsetMs, speed, positionMs);
		}
	}
}

/**
 * @brief De-activate watermark and prevent it from being re-enabled until we get a new first video frame at normal play speed
 */
void DrmSessionManager::hideWatermarkOnDetach(void)
{
	MW_LOG_WARN("Clearing first frame flag and de-activating watermark.");
	ContentSecurityManagerSession localSession;
	{
		std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
		localSession = mContentSecurityManagerSession;
	}
	if(localSession.isSessionValid())
	{
		ContentSecurityManager::GetInstance()->UpdateSessionState(localSession.getSessionID(), false);
	}
	mFirstFrameSeen.store(false);
}


void DrmSessionManager::setPlaybackSpeedState(bool live, double currentLatency, bool livepoint , double liveOffsetMs, int speed, double positionMs, bool firstFrameSeen)
{
	bool isVideoOnMute=mIsVideoOnMute.load();
	ContentSecurityManagerSession localSession;
	{
		std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
		localSession = mContentSecurityManagerSession;
	}
	MW_LOG_WARN("In DrmSessionManager::after calling setPlaybackSpeedState speed=%d position=%f sessionID=[%" PRId64 "], mute: %d",speed, positionMs, localSession.getSessionID(), isVideoOnMute);
	mCurrentSpeed.store(speed);
	if(firstFrameSeen)
	{
		MW_LOG_INFO("First frame seen - latched");
		mFirstFrameSeen.store(true);
	}
	else if (mFirstFrameSeen.load())
	{
		MW_LOG_INFO("First frame has previously been seen, we will send speed updates");
	}

	if(localSession.isSessionValid() && !mIsVideoOnMute.load() && mFirstFrameSeen.load())
	{
		MW_LOG_INFO("calling ContentSecurityManager::setPlaybackSpeedState()");

		double adjustedPos;
	        if(live)
		{ 
			// Live (not VOD) playback: SecManager expects zero for live, negative position if playhead in past
			// This is relative to the broadcast live so we can just return the latency here
		 	adjustedPos = -currentLatency;
		 	MW_LOG_INFO("setPlaybackSpeedState for live playback: position=%fms (at live %d, live offset %fms))", 
		 		adjustedPos, livepoint,liveOffsetMs);
		}
		else
		{ 
			// VOD - report position relative to start of VOD asset
			adjustedPos = positionMs;
		}

		MW_LOG_INFO("setPlaybackSpeedState pos=%fs speed=%d", adjustedPos/1000, speed );
		ContentSecurityManager::GetInstance()->setPlaybackSpeedState(localSession.getSessionID(), speed, adjustedPos);
	}
	else
	{
		bool firstFrameSeenCopy=mFirstFrameSeen.load();
		isVideoOnMute=mIsVideoOnMute.load();
		MW_LOG_INFO("Not calling ContentSecurityManager::setPlaybackSpeedState(), sessionID=[%" PRId64 "], mIsVideoOnMute=%d, firstFrameSeen=%d", localSession.getSessionID(), isVideoOnMute, firstFrameSeenCopy);
	}
}


/**
 *  @brief	Extract substring between (excluding) two string delimiters.
 *
 *  @param[in]	parentStr - Parent string from which substring is extracted.
 *  @param[in]	startStr, endStr - String delimiters.
 *  @return	Returns the extracted substring; Empty string if delimiters not found.
 */
string _extractSubstring(string parentStr, string startStr, string endStr)
{
	string ret = "";
	auto startPos = parentStr.find(startStr);
	if(string::npos != startPos)
	{
		auto offset = strlen(startStr.c_str());
		auto endPos = parentStr.find(endStr, startPos + offset + 1);
		if(string::npos != endPos)
		{
			ret = parentStr.substr(startPos + offset, endPos - (startPos + offset));
		}
	}
	return ret;
}


/**
 *  @fn		IsKeyIdProcessed
 *  @param[in]	keyIdArray - key Id extracted from pssh data
 *  @param[out]	status - processed status of the key id success/fail
 *  @return		bool - true if keyId is already marked as failed or cached,
 * 				false if key is not cached
 */
bool DrmSessionManager::IsKeyIdProcessed(std::vector<uint8_t> keyIdArray, bool &status)
{
	bool ret = false;
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, true))
	{
		return false;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);
	managerGuard.unlock();
	std::lock_guard<std::mutex> guard(cachedKeyMutex);
	for (int sessionSlot = 0; sessionSlot < mMaxDRMSessions; sessionSlot++)
	{
		auto keyIDSlot = cachedKeyIDs[sessionSlot].data;
		// Check if keyId is already cached or marked as failed
		auto it = std::find_if(keyIDSlot.begin(), keyIDSlot.end(),
			[&](const KeyIdEntry &entry)
			{
				return entry.keyId == keyIdArray;
			});
		if (it != keyIDSlot.end())
		{
			std::string debugStr = PlayerLogManager::getHexDebugStr(keyIdArray);
			status = !it->isFailedKeyId;
			MW_LOG_INFO("Session created/in progress with same keyID %s at slot %d, status=%d", debugStr.c_str(), sessionSlot, status);
			ret = true;
			break;
		}
	}
	return ret;
}


int DrmSessionManager::getSlotIdForSession(DrmSession* session)
{
	int slot = -1;
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, true))
	{
		return -1;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);
	managerGuard.unlock();

	if (drmSessionContexts != NULL)
	{
		for (int i = 0; i < mMaxDRMSessions; i++)
		{
			std::lock_guard<std::mutex> sessionGuard(drmSessionContexts[i].sessionMutex);
			if (drmSessionContexts[i].drmSession == session)
			{
				MW_LOG_INFO("DRM Session found at slot:%d", i);
				slot = i;
				break;
			}
		}
	}

	if (slot == -1)
	{
		MW_LOG_WARN("DRM Session not found");
	}

	return slot;
}

bool DrmSessionManager::GetSessionIdentity(DrmSession* session,
		DrmSessionIdentityToken& identity)
{
	if (session == nullptr)
	{
		return false;
	}

	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, false))
	{
		return false;
	}
	if (sessionMgrState == SessionMgrState::eSESSIONMGR_INACTIVE ||
			drmSessionContexts == nullptr)
	{
		return false;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);

	bool found = false;
	for (int slot = 0; slot < mMaxDRMSessions; ++slot)
	{
		std::lock_guard<std::mutex> sessionGuard(drmSessionContexts[slot].sessionMutex);
		auto& context = drmSessionContexts[slot];
		if (context.drmSession == session &&
				context.sessionIdentityValid.load(std::memory_order_acquire))
		{
			identity = {slot,
					context.sessionIdentityGeneration.load(std::memory_order_acquire)};
			found = true;
			break;
		}
	}
	managerGuard.unlock();
	return found;
}

bool DrmSessionManager::IsSessionIdentityCurrent(
		const DrmSessionIdentityToken& identity)
{
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, false))
	{
		return false;
	}
	if (sessionMgrState == SessionMgrState::eSESSIONMGR_INACTIVE ||
			drmSessionContexts == nullptr ||
			identity.slot < 0 || identity.slot >= mMaxDRMSessions)
	{
		return false;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);

	bool current = false;
	{
		std::lock_guard<std::mutex> sessionGuard(
				drmSessionContexts[identity.slot].sessionMutex);
		const auto& context = drmSessionContexts[identity.slot];
		current = context.drmSession != nullptr &&
				context.sessionIdentityValid.load(std::memory_order_acquire) &&
				context.sessionIdentityGeneration.load(std::memory_order_acquire) ==
						identity.generation;
	}
	managerGuard.unlock();
	return current;
}

bool DrmSessionManager::AcquireSessionForIdentity(
		const DrmSessionIdentityToken& identity, DrmSession*& session)
{
	session = nullptr;
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, false))
	{
		return false;
	}
	if (sessionMgrState == SessionMgrState::eSESSIONMGR_INACTIVE ||
			drmSessionContexts == nullptr ||
			identity.slot < 0 || identity.slot >= mMaxDRMSessions)
	{
		return false;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);

	bool acquired = false;
	{
		std::lock_guard<std::mutex> sessionGuard(
				drmSessionContexts[identity.slot].sessionMutex);
		auto& context = drmSessionContexts[identity.slot];
		if (context.drmSession != nullptr &&
				context.sessionIdentityValid.load(std::memory_order_acquire) &&
				context.sessionIdentityGeneration.load(std::memory_order_acquire) ==
						identity.generation &&
				context.drmSession->AcquireForUse())
		{
			session = context.drmSession;
			acquired = true;
		}
	}
	managerGuard.unlock();
	return acquired;
}

uint64_t DrmSessionManager::NextSessionIdentityGeneration()
{
	return mSessionIdentitySequence.fetch_add(1, std::memory_order_acq_rel) + 1;
}

bool DrmSessionManager::IsReservationCurrent(const DrmSessionReservationToken& token) const
{
	return token.slot >= 0 && token.slot < mMaxDRMSessions &&
			drmSessionContexts != nullptr &&
			drmSessionContexts[token.slot].IsReservationCurrent(token, token.slot);
}

bool DrmSessionManager::MarkFailedKeyEntriesIfCurrent(
		const DrmSessionReservationToken& token)
{
	std::lock_guard<std::mutex> managerGuard(mDrmSessionLock);
	if (!IsReservationCurrent(token))
	{
		return false;
	}

	std::lock_guard<std::mutex> cacheGuard(cachedKeyMutex);
	if (cachedKeyIDs == nullptr)
	{
		return false;
	}
	cachedKeyIDs[token.slot].isFailedKeyEntries = true;
	return true;
}

KeyState DrmSessionManager::InvokeLicenseDataCb(int& responseCode, DrmHelperPtr drmHelper,
		const DrmSessionRequestContext& requestContext, int& cdmError,
		GstMediaType streamType, void *metaDataPtr, bool isLicenseRenewal)
{
	if (AcquireLicenseRequestCb)
	{
		return AcquireLicenseRequestCb(responseCode, std::move(drmHelper), requestContext,
				cdmError, streamType, metaDataPtr, isLicenseRenewal);
	}
	if (AcquireLicenseCb)
	{
		return AcquireLicenseCb(responseCode, std::move(drmHelper),
				requestContext.reservation.slot, cdmError, streamType,
				metaDataPtr, isLicenseRenewal);
	}

	MW_LOG_ERR("No DRM license callback is registered");
	return KEY_ERROR;
}

/**
 *  @brief      Creates and/or returns the DRM session corresponding to keyId (Present in initDataPtr)
 *              DRMSession manager has two static DrmSession objects.
 *              This method will return the existing DRM session pointer if any one of these static
 *              DRM session objects are created against requested keyId. Binds the oldest DRM Session
 *              with new keyId if no matching keyId is found in existing sessions.
 *  @return     Pointer to DrmSession for the given PSSH data; NULL if session creation/mapping fails.
 */
DrmSession * DrmSessionManager::createDrmSession( int& responseCode,
		int &err, const char* systemId, MediaFormat mediaFormat, const unsigned char * initDataPtr,
		uint16_t initDataLen, int streamType,
		DrmCallbacks* player, void *metaDataPtr, const unsigned char* contentMetadataPtr,
		 bool isPrimarySession)
{
	DrmInfo drmInfo;
	std::shared_ptr<DrmHelper> drmHelper;
	DrmSession *drmSession = NULL;

	drmInfo.method = eMETHOD_AES_128;
	drmInfo.mediaFormat = mediaFormat;
	drmInfo.systemUUID = systemId;
	drmInfo.bPropagateUriParams = m_drmConfigParam->mPropagateURIParam;

	if (!DrmHelperEngine::getInstance().hasDRM(drmInfo))
	{
		MW_LOG_ERR(" Failed to locate DRM helper");
	}
	else
	{
		drmHelper = DrmHelperEngine::getInstance().createHelper(drmInfo);

		if(contentMetadataPtr)
		{
			std::string contentMetadataPtrString = reinterpret_cast<const char*>(contentMetadataPtr);
			drmHelper->setDrmMetaData(contentMetadataPtrString);
		}

		if (!drmHelper->parsePssh(initDataPtr, initDataLen))
		{
			MW_LOG_ERR(" Failed to Parse PSSH from the DRM InitData");
			err = MW_CORRUPT_DRM_METADATA;
		}
		else
		{
			drmSession = DrmSessionManager::createDrmSession(responseCode, err,std::move(drmHelper), player, streamType, metaDataPtr);
		}
	}

	return drmSession;
}
/**
 *  @brief Create DrmSession by using the DrmHelper object
 */
DrmSession* DrmSessionManager::createDrmSession(int &responseCode, int &err, std::shared_ptr<DrmHelper> drmHelper,  DrmCallbacks* Instance, int streamType,void* metaDataPtr)
{
	if (!drmHelper || !Instance)
	{
		/* This should never happen, since the caller should have already
		ensure the provided DRMInfo is supported using hasDRM */
		MW_LOG_ERR(" Failed to create DRM Session invalid parameters ");
		return nullptr;
	}

	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, true))
	{
		return nullptr;
	}
	if (SessionMgrState::eSESSIONMGR_INACTIVE == sessionMgrState)
	{
		MW_LOG_ERR(" SessionManager state inactive, aborting request");
		return nullptr;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation createOperation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);

	int cdmError = -1;
	KeyState code = KEY_ERROR;

	int selectedSlot = INVALID_SESSION_SLOT;
	DrmSessionReservationToken reservationToken{INVALID_SESSION_SLOT, 0};

	MW_LOG_INFO("StreamType :%d keySystem is %s",streamType, drmHelper->ocdmSystemId().c_str());

	/**
	 * Create drm session without primaryKeyId markup OR retrieve old DRM session.
	 */
	code = getDrmSession(err, drmHelper, selectedSlot, Instance, managerGuard,
			reservationToken);
	std::unique_ptr<ScopedDrmSessionReservation> reservation;
	if (reservationToken.slot >= 0 && reservationToken.slot < mMaxDRMSessions)
	{
		reservation.reset(new ScopedDrmSessionReservation(drmSessionContexts[reservationToken.slot],
				mDrmSessionLock, mDrmSessionCondition, reservationToken));
	}
	if (managerGuard.owns_lock())
	{
		managerGuard.unlock();
	}
	if (reservationToken.slot >= 0 && !IsReservationCurrent(reservationToken))
	{
		MW_LOG_WARN("DRM session reservation was invalidated during lookup");
		return nullptr;
	}
	DrmSessionRequestContext requestContext;
	requestContext.reservation = reservationToken;
	requestContext.sessionIdentity = {INVALID_SESSION_SLOT, 0};
	requestContext.hasSessionIdentity = false;
	requestContext.securityManagerSessionLockHeld = false;

	/**
	 * KEY_READY code indicates that a previously created session is being reused.
	 */
	int isContentProcess = -1;
	if((code == KEY_READY) || ((code != KEY_INIT) || (selectedSlot == INVALID_SESSION_SLOT)))
	{
		isContentProcess =0;
	}
	std::vector<uint8_t> keyId;
	drmHelper->getKey(keyId);
	/* callback to initiate content protection data update */
	std::string customData = ContentUpdateCb(drmHelper, streamType, keyId, isContentProcess);
	if (code == KEY_READY)
	{
		std::lock_guard<std::mutex> sessionGuard(drmSessionContexts[selectedSlot].sessionMutex);
		if (!drmSessionContexts[selectedSlot].IsReservationCurrent(reservationToken, selectedSlot))
		{
			MW_LOG_WARN("DRM session reservation was invalidated before reuse for slot %d",
					selectedSlot);
			return nullptr;
		}
		return drmSessionContexts[selectedSlot].drmSession;
	}

	if ((code != KEY_INIT) || (selectedSlot == INVALID_SESSION_SLOT))
	{
		MW_LOG_WARN(" Unable to get DrmSession : Key State %d ", code);
		if (selectedSlot >= 0 && code != KEY_READY &&
				!MarkFailedKeyEntriesIfCurrent(reservationToken))
		{
			MW_LOG_DEBUG("Skipping failure update for stale DRM reservation in slot %d",
					selectedSlot);
		}
		return nullptr;
	}

	code = initializeDrmSession(drmHelper, selectedSlot, err, customData, reservationToken);
	if (code != KEY_INIT)
	{
		MW_LOG_WARN(" Unable to initialize DrmSession : Key State %d ", code);
		MarkFailedKeyEntriesIfCurrent(reservationToken);
		return nullptr;
	}

	if(m_drmConfigParam->mIsFakeTune)
	{
		MW_LOG_MIL( "Exiting fake tune after DRM initialization.");
		MarkFailedKeyEntriesIfCurrent(reservationToken);
		return nullptr;
	}
	/*
	 * Capture whether this license request will run on a pooled (re-used)
	 * SecManager session before the call is made. A pooled session may still be
	 * bound to input data from previous content; a license delivered on it can
	 * leave the required keyIds unusable even though the call reported success
	 * (RDKEMW-24407). Keep a DrmHelper copy for the potential retry, since
	 * AcquireLicenseCb consumes drmHelper.
	 */
	std::unique_lock<std::mutex> secOperationGuard(mContentSecurityManagerSessionMutex,
			std::defer_lock);
	if (m_drmConfigParam->mUseSecManager || m_drmConfigParam->mUseFireboltSDK)
	{
		secOperationGuard.lock();
		requestContext.securityManagerSessionLockHeld = true;
	}
	bool reusingPooledSession = false;
	if (secOperationGuard.owns_lock())
	{
		reusingPooledSession = mContentSecurityManagerSession.isSessionValid();
	}
	else
	{
		std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
		reusingPooledSession = mContentSecurityManagerSession.isSessionValid();
	}
	auto licenseRetryHelper = drmHelper;
	code = InvokeLicenseDataCb(responseCode, std::move(drmHelper), requestContext,
			cdmError, (GstMediaType)streamType, metaDataPtr, false);
	if (!IsReservationCurrent(reservationToken))
	{
		MW_LOG_WARN("Ignoring license result for stale DRM reservation in slot %d",
				selectedSlot);
		return nullptr;
	}
	if (code != KEY_READY && reusingPooledSession &&
			getSessionMgrState() != SessionMgrState::eSESSIONMGR_INACTIVE)
	{
		/*
		 * The license ran against a pooled SecManager session and did not yield
		 * usable keys. Detach the stale session so it is never picked again and
		 * release it server-side, then retry the license once via a fresh
		 * session (openDrmSession/openPlaybackSession path). Bounded to a single
		 * retry; the original failure handling below still applies if the retry
		 * also fails.
		 */
		ContentSecurityManagerSession localSession;
		if (secOperationGuard.owns_lock())
		{
			localSession = mContentSecurityManagerSession;
			if (localSession.isSessionValid())
			{
				mContentSecurityManagerSession.setSessionInvalid();
			}
		}
		else
		{
			std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
			localSession = mContentSecurityManagerSession;
			if (localSession.isSessionValid())
			{
				mContentSecurityManagerSession.setSessionInvalid();
			}
		}
		if (localSession.isSessionValid())
		{
			MW_LOG_ERR("License on pooled SecManager session failed (Key State %d) for keyId %s slot %d, releasing stale sessionId[%" PRId64 "] and retrying with fresh session",
					code, PlayerLogManager::getHexDebugStr(keyId).c_str(), selectedSlot, localSession.getSessionID());
			ContentSecurityManager::GetInstance()->ReleaseSession(localSession.getSessionID());
		}
		code = InvokeLicenseDataCb(responseCode, std::move(licenseRetryHelper),
				requestContext, cdmError, (GstMediaType)streamType,
				metaDataPtr, false);
		if (!IsReservationCurrent(reservationToken))
		{
			MW_LOG_WARN("Ignoring retry result for stale DRM reservation in slot %d",
					selectedSlot);
			return nullptr;
		}
	}
	if (code != KEY_READY)
	{
		MW_LOG_WARN(" Unable to get Ready Status DrmSession : Key State %d ", code);
		MarkFailedKeyEntriesIfCurrent(reservationToken);
		return nullptr;
	}

	bool isMultiKeySession = false;
	{
		std::lock_guard<std::mutex> managerGuard(mDrmSessionLock);
		if (!IsReservationCurrent(reservationToken))
		{
			MW_LOG_WARN("Ignoring multi-key state for stale DRM reservation in slot %d",
					selectedSlot);
			return nullptr;
		}
		std::lock_guard<std::mutex> guard(cachedKeyMutex);
		isMultiKeySession = (cachedKeyIDs[selectedSlot].data.size() > 1);
	}
	if (code == KEY_READY && isMultiKeySession)
	{
		// Multiple KeyIDs present for this session, validate them
		if(!ValidateMultiKeySlot(keyId, selectedSlot, &reservationToken))
		{
			// Validation failed as current keyId is marked as failed
			MarkFailedKeyEntriesIfCurrent(reservationToken);
			MW_LOG_WARN("ValidateMultiKeySlot failed for slot %d", selectedSlot);
			return nullptr;
		}
	}

	// License acquisition was done, so mContentSecurityManagerSession will be populated now
	ContentSecurityManagerSession localSession;
	if (secOperationGuard.owns_lock())
	{
		localSession = mContentSecurityManagerSession;
	}
	else
	{
		std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
		localSession = mContentSecurityManagerSession;
	}
	std::lock_guard<std::mutex> managerGuard(mDrmSessionLock);
	if (!IsReservationCurrent(reservationToken))
	{
		MW_LOG_WARN("DRM session reservation was invalidated before return for slot %d",
				selectedSlot);
		return nullptr;
	}
	std::lock_guard<std::mutex> sessionGuard(drmSessionContexts[selectedSlot].sessionMutex);
	if (drmSessionContexts[selectedSlot].drmSession == nullptr ||
			!drmSessionContexts[selectedSlot].IsReservationCurrent(reservationToken, selectedSlot))
	{
		MW_LOG_WARN("DRM session changed before return for slot %d", selectedSlot);
		return nullptr;
	}
	if (localSession.isSessionValid())
	{
		MW_LOG_WARN(" Setting sessionId[%" PRId64 "] to current drmSession", localSession.getSessionID());
		drmSessionContexts[selectedSlot].drmSession->setSecManagerSession(localSession);
	}
	return drmSessionContexts[selectedSlot].drmSession;
}

/**
 * @fn Validate multiple key IDs for a given DRM session slot using the usable keys from the DrmSession
 *
 * @param[in] keyId The key ID to validate
 * @param[in] selectedSlot The DRM session slot to validate
 *
 * @return true if validation is successful, false otherwise
 */
bool DrmSessionManager::ValidateMultiKeySlot(const std::vector<uint8_t> &keyId,
		int selectedSlot, const DrmSessionReservationToken* reservationToken)
{
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, true))
	{
		return false;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);
	managerGuard.unlock();

	if (selectedSlot < 0 || selectedSlot >= mMaxDRMSessions)
	{
		MW_LOG_ERR("invalid slot %d", selectedSlot);
		return false;
	}

	MW_LOG_INFO("Multiple KeyIDs present for the session at slot %d, validating each", selectedSlot);

	// Acquire usable keys from the DrmSession (under its mutex)
	std::vector<std::vector<uint8_t>> usableKeyIds;
	{
		std::lock_guard<std::mutex> sessionGuard(
				drmSessionContexts[selectedSlot].sessionMutex);
		auto& sessionContext = drmSessionContexts[selectedSlot];
		if ((reservationToken != nullptr &&
				!sessionContext.IsReservationCurrent(*reservationToken, selectedSlot)) ||
				sessionContext.drmSession == nullptr)
		{
			MW_LOG_ERR("No current drmSession present at slot %d", selectedSlot);
			return false;
		}
		usableKeyIds = sessionContext.drmSession->getUsableKeys();
	}

	// Normalize key to binary format (handles binary, hex string with/without dashes)
	auto normalizeKeyToBinary = [](const std::vector<uint8_t> &key) -> std::vector<uint8_t>
	{
		// Check if key is already binary or if it's a hex string
		bool isHexString = true;
		for (auto c : key)
		{
			if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || (c == '-')))
			{
				isHexString = false;
				break;
			}
		}

		// If not hex string, assume it's already binary
		if (!isHexString)
		{
			return key;
		}

		// Remove dashes (for UUID format: "abcdef1-2345-6789-abcd-ef01234567")
		std::string hexStr;
		hexStr.reserve(key.size());
		for (auto c : key)
		{
			if (c != '-')
			{
				hexStr.push_back(static_cast<char>(c));
			}
		}

		// Convert hex string to binary
		std::vector<uint8_t> binary;
		for (size_t i = 0; i + 1 < hexStr.length(); i += 2)
		{
			std::string byteStr = hexStr.substr(i, 2);
			uint8_t byte = static_cast<uint8_t>(std::stoul(byteStr, nullptr, 16));
			binary.push_back(byte);
		}
		return binary;
	};

	auto keysMatch = [&](const std::vector<uint8_t> &cachedKey, const std::vector<uint8_t> &usableKey) -> bool
	{
		MW_LOG_DEBUG("Comparing cachedKey: %s with usableKey: %s",
					 PlayerLogManager::getHexDebugStr(cachedKey).c_str(),
					 PlayerLogManager::getHexDebugStr(usableKey).c_str());

		return normalizeKeyToBinary(cachedKey) == normalizeKeyToBinary(usableKey);
	};

	std::vector<KeyIdEntry> cachedEntries;
	{
		std::lock_guard<std::mutex> cacheGuard(cachedKeyMutex);
		if (cachedKeyIDs == nullptr)
		{
			return false;
		}
		cachedEntries = cachedKeyIDs[selectedSlot].data;
	}

	std::vector<bool> failedKeyIds(cachedEntries.size(), false);
	bool primaryKeyFailed = false;
	for (size_t index = 0; index < cachedEntries.size(); ++index)
	{
		auto& keyIdEntry = cachedEntries[index];
		std::string debugStr = PlayerLogManager::getHexDebugStr(keyIdEntry.keyId);

		auto it = std::find_if(
			usableKeyIds.begin(),
			usableKeyIds.end(),
			[&](const std::vector<uint8_t> &usableKey)
			{
				return keysMatch(keyIdEntry.keyId, usableKey);
			});

		if (it == usableKeyIds.end())
		{
			MW_LOG_WARN("KeyID %s not found in usable keys, marking as failed for session at slot %d", debugStr.c_str(), selectedSlot);
			failedKeyIds[index] = true;
			if (keysMatch(keyId, keyIdEntry.keyId))
			{
				MW_LOG_ERR("KeyID %s matches primary key for session at slot %d, Exiting", debugStr.c_str(), selectedSlot);
				primaryKeyFailed = true;
			}
		}
		else
		{
			MW_LOG_INFO("KeyID %s is usable for session at slot %d", debugStr.c_str(), selectedSlot);
		}
	}

	std::lock_guard<std::mutex> managerCommitGuard(mDrmSessionLock);
	if (reservationToken != nullptr &&
			!IsReservationCurrent(*reservationToken))
	{
		MW_LOG_WARN("Discarding multi-key validation for stale reservation in slot %d",
				selectedSlot);
		return false;
	}
	std::lock_guard<std::mutex> cacheCommitGuard(cachedKeyMutex);
	auto& currentEntries = cachedKeyIDs[selectedSlot].data;
	if (currentEntries.size() != cachedEntries.size())
	{
		MW_LOG_WARN("Discarding multi-key validation after cache replacement in slot %d",
				selectedSlot);
		return false;
	}
	for (size_t index = 0; index < cachedEntries.size(); ++index)
	{
		if (currentEntries[index].keyId != cachedEntries[index].keyId)
		{
			MW_LOG_WARN("Discarding multi-key validation after key replacement in slot %d",
					selectedSlot);
			return false;
		}
		if (failedKeyIds[index])
		{
			currentEntries[index].isFailedKeyId = true;
		}
	}
	return !primaryKeyFailed;
}

/**
 * @brief Create a DRM Session using the Drm Helper
 *        Determine a slot in the drmSession Contexts which can be used
 */
KeyState DrmSessionManager::getDrmSession(int &err, std::shared_ptr<DrmHelper> drmHelper,
		int &selectedSlot, DrmCallbacks* Instance,
		std::unique_lock<std::mutex>& managerLock,
		DrmSessionReservationToken& reservationToken, bool isPrimarySession)
{
	KeyState code = KEY_ERROR;
	if (!managerLock.owns_lock())
	{
		MW_LOG_ERR("Session manager lock must be held during slot reservation");
		return code;
	}

	std::vector<uint8_t> keyIdArray;
	std::map<int, std::vector<uint8_t>> keyIdArrays;
	drmHelper->getKeys(keyIdArrays);

	drmHelper->getKey(keyIdArray);

	//Need to Check , Are all Drm Schemes/Helpers capable of providing a non zero keyId?
	if (keyIdArray.empty())
	{
		err = MW_FAILED_TO_GET_KEYID;
		return code;
	}

	if (keyIdArrays.empty())
	{
		// Insert keyId into map
		keyIdArrays[0] = keyIdArray;
	}

	std::string keyIdDebugStr = PlayerLogManager::getHexDebugStr(keyIdArray);
	const std::string systemId = drmHelper->ocdmSystemId();

	int sessionSlot = INVALID_SESSION_SLOT;
	for (;;)
	{
		bool keySlotFound = false;
		bool isCachedKeyId = false;
		DrmSessionReservationToken pendingToken{INVALID_SESSION_SLOT, 0};

		{
			std::lock_guard<std::mutex> cacheGuard(cachedKeyMutex);
			for (int index = 0; index < mMaxDRMSessions; index++)
			{
				const auto& keyIDSlot = cachedKeyIDs[index].data;
				auto it = std::find_if(keyIDSlot.begin(), keyIDSlot.end(),
						[&](const KeyIdEntry& entry) { return entry.keyId == keyIdArray; });
				if (it == keyIDSlot.end())
				{
					continue;
				}

				auto& context = drmSessionContexts[index];
				if (context.reservationState.load(std::memory_order_acquire) ==
						DrmSessionReservationState::InProgress)
				{
					if (context.reservedKeyId == keyIdArray &&
							context.reservedSystemId == systemId)
					{
						pendingToken = {index,
							context.reservationGeneration.load(std::memory_order_acquire)};
						break;
					}
					continue;
				}

				if (cachedKeyIDs[index].isFailedKeyEntries)
				{
					MW_LOG_WARN(" Found FailedKeyId at sessionSlot:%d, return key error", index);
					return KEY_ERROR;
				}
				sessionSlot = index;
				keySlotFound = true;
				isCachedKeyId = true;
				break;
			}

			if (pendingToken.slot == INVALID_SESSION_SLOT && !keySlotFound)
			{
				for (int index = 0; index < mMaxDRMSessions; index++)
				{
					if (!cachedKeyIDs[index].isPrimaryKeyId &&
							drmSessionContexts[index].reservationState.load(std::memory_order_acquire) !=
									DrmSessionReservationState::InProgress)
					{
						sessionSlot = index;
						keySlotFound = true;
						break;
					}
				}

				if (!keySlotFound)
				{
					MW_LOG_WARN(" Unable to find keySlot for keyId %s ", keyIdDebugStr.c_str());
					return KEY_ERROR;
				}

				for (int index = sessionSlot + 1; index < mMaxDRMSessions; index++)
				{
					if (!cachedKeyIDs[index].isPrimaryKeyId &&
							drmSessionContexts[index].reservationState.load(std::memory_order_acquire) !=
									DrmSessionReservationState::InProgress &&
							cachedKeyIDs[index].creationTime < cachedKeyIDs[sessionSlot].creationTime)
					{
						sessionSlot = index;
					}
				}

				cachedKeyIDs[sessionSlot].data.clear();
				cachedKeyIDs[sessionSlot].isFailedKeyEntries = false;
				std::vector<KeyIdEntry> data;
				for (auto& keyId : keyIdArrays)
				{
					KeyIdEntry keyIdEntry;
					keyIdEntry.keyId = keyId.second;
					std::string debugStr = PlayerLogManager::getHexDebugStr(keyId.second);
					MW_LOG_INFO("Insert[%d] - slot:%d keyID %s", keyId.first, sessionSlot, debugStr.c_str());
					data.push_back(std::move(keyIdEntry));
				}
				cachedKeyIDs[sessionSlot].data = std::move(data);
				MW_LOG_WARN("  Selected slot %d for keyId %s", sessionSlot, keyIdDebugStr.c_str());
			}

			if (pendingToken.slot == INVALID_SESSION_SLOT)
			{
				cachedKeyIDs[sessionSlot].creationTime = GetCurrentTimeMS();
				cachedKeyIDs[sessionSlot].isPrimaryKeyId = isPrimarySession;
			}
		}

		if (pendingToken.slot != INVALID_SESSION_SLOT)
		{
			mDrmSessionCondition.wait(managerLock, [this, pendingToken]()
			{
				return !drmSessionContexts[pendingToken.slot].IsReservationCurrent(
						pendingToken, pendingToken.slot) ||
						sessionMgrState == SessionMgrState::eSESSIONMGR_INACTIVE;
			});
			if (sessionMgrState == SessionMgrState::eSESSIONMGR_INACTIVE)
			{
				return KEY_ERROR;
			}
			continue;
		}

		auto& selectedContext = drmSessionContexts[sessionSlot];
		bool sessionIdentityChanges = !isCachedKeyId;
		{
			std::lock_guard<std::mutex> slotGuard(selectedContext.sessionMutex);
			if (selectedContext.drmSession != nullptr &&
					systemId != selectedContext.drmSession->getKeySystem())
			{
				sessionIdentityChanges = true;
			}
		}
		if (sessionIdentityChanges)
		{
			selectedContext.sessionIdentityValid.store(false, std::memory_order_release);
			selectedContext.sessionIdentityGeneration.store(
					NextSessionIdentityGeneration(), std::memory_order_release);
		}

		reservationToken = selectedContext.BeginReservation(
				sessionSlot, keyIdArray, systemId);
		selectedSlot = sessionSlot;
		managerLock.unlock();
		break;
	}

	auto& sessionContext = drmSessionContexts[sessionSlot];
	std::unique_lock<std::mutex> slotGuard(sessionContext.sessionMutex);
	DrmSession* existingSession = sessionContext.drmSession;
	if (existingSession != nullptr)
	{
		if (systemId != existingSession->getKeySystem())
		{
			MW_LOG_WARN("changing DRM session for %s to %s", existingSession->getKeySystem().c_str(), systemId.c_str());
		}
		else
		{
			bool isKeyIdFound = false;
			{
				// Protect access to cachedKeyIDs
				std::lock_guard<std::mutex> guard(cachedKeyMutex);
				auto &keyIDSlot = cachedKeyIDs[sessionSlot].data;
				const auto &keyIdToFind = sessionContext.data;

				auto it = std::find_if(
					keyIDSlot.begin(),
					keyIDSlot.end(),
					[&](const KeyIdEntry &entry)
					{
						return entry.keyId == keyIdToFind;
					});
				isKeyIdFound = (it != keyIDSlot.end());
			}

			if (isKeyIdFound)
			{
				KeyState existingState = existingSession->getState();
				if (existingState == KEY_READY)
				{
					MW_LOG_INFO("Found drm session READY with same keyID %s - Reusing drm session", keyIdDebugStr.c_str());
					if (!existingSession->AcquireForUse())
					{
						return KEY_ERROR;
					}
					auto slotSession = existingSession->getSecManagerSession();
					existingSession->ReleaseAfterUse();
					slotGuard.unlock();

					bool activateSlotSession = false;
					{
						std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
						if (slotSession.isSessionValid() &&
								!mContentSecurityManagerSession.isSessionValid())
						{
							mContentSecurityManagerSession = slotSession;
							activateSlotSession = true;
						}
					}
					if (activateSlotSession)
					{
						bool videoMuteState = mIsVideoOnMute.load();
						MW_LOG_WARN("Activating re-used DRM, sessionId[%" PRId64 "], with video mute = %d", slotSession.getSessionID(), videoMuteState);
						ContentSecurityManager::GetInstance()->UpdateSessionState(slotSession.getSessionID(), true);
					}
					return KEY_READY;
				}
				if (existingState == KEY_INIT)
				{
					MW_LOG_WARN("Found drm session in INIT state with same keyID %s - Reusing drm session", keyIdDebugStr.c_str());
					return KEY_INIT;
				}
				else if (existingState <= KEY_READY)
				{
					if (!existingSession->AcquireForUse())
					{
						return KEY_ERROR;
					}
					if (slotGuard.owns_lock())
					{
						slotGuard.unlock();
					}
					bool isReady = existingSession->waitForState(KEY_READY,
							drmHelper->keyProcessTimeout());
					existingSession->ReleaseAfterUse();
					slotGuard.lock();
					if (sessionContext.drmSession != existingSession ||
							!sessionContext.IsReservationCurrent(reservationToken, sessionSlot))
					{
						MW_LOG_WARN("DRM session changed while waiting for key readiness in slot %d",
								sessionSlot);
						return KEY_ERROR;
					}
					if (isReady)
					{
						MW_LOG_WARN("Waited for drm session READY with same keyID %s - Reusing drm session", keyIdDebugStr.c_str());
						return KEY_READY;
					}
					MW_LOG_WARN("key was never ready for %s ", existingSession->getKeySystem().c_str());
					slotGuard.unlock();
					MarkFailedKeyEntriesIfCurrent(reservationToken);
					return KEY_ERROR;
				}
				else
				{
					MW_LOG_WARN("existing DRM session for %s has error state %d", existingSession->getKeySystem().c_str(), existingState);
					slotGuard.unlock();
					MarkFailedKeyEntriesIfCurrent(reservationToken);
					return KEY_ERROR;
				}
			}
			else
			{
				MW_LOG_WARN("existing DRM session for %s has different key in slot %d", existingSession->getKeySystem().c_str(), sessionSlot);
			}
		}
		MW_LOG_WARN("deleting existing DRM session for %s ", existingSession->getKeySystem().c_str());
		/* DELIA-70726 fix: this slot may still be referenced by a GStreamer
		 * decryptor element of a previous, not-yet-fully-torn-down pipeline
		 * (rapid/back-to-back channel change). Block here until any decrypt()
		 * call already in flight against this session finishes, so the delete
		 * below cannot race with OCDMSessionAdapter::verifyOutputProtection()/
		 * decrypt() running on the old pipeline's multiqueue thread. */
		existingSession->BeginDestruction();
		sessionContext.sessionIdentityGeneration.store(
				NextSessionIdentityGeneration(), std::memory_order_release);
		sessionContext.sessionIdentityValid.store(false, std::memory_order_release);
		sessionContext.drmSession = nullptr;
		sessionContext.data.clear();
		slotGuard.unlock();
		existingSession->WaitForDestruction();
		delete existingSession;
	}
	if (slotGuard.owns_lock())
	{
		slotGuard.unlock();
	}
	this->ProfileUpdateCb();

	DrmSession* createdSession = DrmSessionFactory::GetDrmSession(drmHelper, Instance);
	if (createdSession != nullptr)
	{
		code = createdSession->getState();
		// exception : by default for all types of drm , outputprotection is not handled in player
		// for playready , its configured within player
		if (systemId == PLAYREADY_KEY_SYSTEM_STRING && m_drmConfigParam->mEnablePROutputProtection)
		{
			createdSession->setOutputProtection(true);
			drmHelper->setOutputProtectionFlag(true);
		}
#if defined(USE_OPENCDM_ADAPTER)
		createdSession->setKeyId(keyIdArray);
#endif

		bool published = false;
		{
			std::lock_guard<std::mutex> managerGuard(mDrmSessionLock);
			if (sessionMgrState == SessionMgrState::eSESSIONMGR_ACTIVE &&
					sessionContext.IsReservationCurrent(reservationToken, sessionSlot))
			{
				std::lock_guard<std::mutex> slotGuard(sessionContext.sessionMutex);
				if (sessionContext.drmSession == nullptr &&
						sessionContext.IsReservationCurrent(reservationToken, sessionSlot))
				{
					MW_LOG_INFO("Created new DrmSession for DrmSystemId %s", systemId.c_str());
					sessionContext.drmSession = createdSession;
					sessionContext.data = keyIdArray;
					sessionContext.sessionIdentityGeneration.store(
							NextSessionIdentityGeneration(), std::memory_order_release);
					sessionContext.sessionIdentityValid.store(true, std::memory_order_release);
					createdSession = nullptr;
					published = true;
				}
			}
		}
		if (!published)
		{
			MW_LOG_WARN("Discarding DRM session created for stale reservation in slot %d", sessionSlot);
			createdSession->PrepareForDestruction();
			MW_SAFE_DELETE(createdSession);
			return KEY_ERROR;
		}
	}
	else
	{
		MW_LOG_WARN("Unable to Get DrmSession for DrmSystemId %s", systemId.c_str());
		err = MW_DRM_INIT_FAILED ;
	}

	return code;
}

/**
 * @brief Initialize the Drm System with InitData(PSSH)
 */
KeyState DrmSessionManager::initializeDrmSession(std::shared_ptr<DrmHelper> drmHelper,
		int sessionSlot, int &err, std::string& customData,
		const DrmSessionReservationToken& reservationToken)
{
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (!WaitForStorageAdmission(managerGuard, true))
	{
		return KEY_ERROR;
	}
	++mActiveCreateRequests;
	ScopedCreateOperation operation(mDrmSessionLock, mDrmSessionCondition,
			mActiveCreateRequests);
	managerGuard.unlock();

	KeyState code = KEY_ERROR;

	std::vector<uint8_t> drmInitData;
	drmHelper->createInitData(drmInitData);

	auto& sessionContext = drmSessionContexts[sessionSlot];
	std::unique_lock<std::mutex> sessionGuard(sessionContext.sessionMutex);
	DrmSession* drmSession = sessionContext.drmSession;
	if (!sessionContext.IsReservationCurrent(reservationToken, sessionSlot) ||
			drmSession == nullptr || !drmSession->AcquireForUse())
	{
		MW_LOG_WARN("DRM session reservation invalid before initialization for slot %d", sessionSlot);
		return KEY_ERROR;
	}
	sessionGuard.unlock();
	MW_LOG_INFO("DRM session Custom Data - %s ", customData.empty()?"NULL":customData.c_str());
	drmSession->generateDRMSession(drmInitData.data(), (uint32_t)drmInitData.size(), customData);

	code = drmSession->getState();
	drmSession->ReleaseAfterUse();
	sessionGuard.lock();
	if (sessionContext.drmSession != drmSession ||
			!sessionContext.IsReservationCurrent(reservationToken, sessionSlot))
	{
		MW_LOG_WARN("DRM session reservation invalidated during initialization for slot %d",
				sessionSlot);
		return KEY_ERROR;
	}
	if (code != KEY_INIT)
	{
		MW_LOG_ERR("DRM session was not initialized : Key State %d ", code);
		if (code == KEY_ERROR_EMPTY_SESSION_ID)
		{
			MW_LOG_ERR("DRM session ID is empty: Key State %d ", code);
			err = MW_DRM_SESSIONID_EMPTY;
		}
		else
		{
			err= MW_DRM_DATA_BIND_FAILED;
		}
	}

	return code;
}
/**
 * @brief Re-use the current seesion ID, watermarking variables and de-activate watermarking session status
 */
void DrmSessionManager::notifyCleanup()
{
	ContentSecurityManagerSession localSession;
	{
		std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
		localSession = mContentSecurityManagerSession;
	}
	if(localSession.isSessionValid())
	{
		// Set current session to inactive
		MW_LOG_WARN("De-activate DRM session [%" PRId64 "] and watermark", localSession.getSessionID() );
		ContentSecurityManager::GetInstance()->UpdateSessionState(localSession.getSessionID(), false);
		// Reset the session ID, the session ID is preserved within DrmSession instances
		{
			std::lock_guard<std::mutex> secGuard(mContentSecurityManagerSessionMutex);
			mContentSecurityManagerSession.setSessionInvalid();	//note this doesn't necessarily close the session as the session ID is also saved in the slot
		}
		mCurrentSpeed.store(0);
		mFirstFrameSeen.store(false);
	}
}

/**
 * @brief To update the max DRM sessions supported
 *
 * @param[in] maxSessions max DRM Sessions
 */
void DrmSessionManager::UpdateMaxDRMSessions(int maxSessions)
{
	UpdateMaxDRMSessions(maxSessions, std::function<void()>());
}

void DrmSessionManager::UpdateMaxDRMSessions(int maxSessions,
		const std::function<void()>& externalStorageUpdate)
{
	std::unique_lock<std::mutex> managerGuard(mDrmSessionLock);
	if (HasStorageOperation(&mDrmSessionLock) ||
			!WaitForStorageAdmission(managerGuard, true))
	{
		MW_LOG_ERR("Cannot resize DRM session storage from an active or shutting-down operation");
		return;
	}
	if (mMaxDRMSessions == maxSessions)
	{
		return;
	}

	std::unique_ptr<DrmSessionContext[]> newSessionContexts(
			new DrmSessionContext[maxSessions]);
	std::unique_ptr<KeyIdEntries[]> newCachedKeyIDs(new KeyIdEntries[maxSessions]);
	mSessionStorageResizing = true;
	mDrmSessionCondition.wait(managerGuard, [this]()
	{
		return mActiveCreateRequests == 0 || mShuttingDown;
	});
	if (mShuttingDown)
	{
		mSessionStorageResizing = false;
		managerGuard.unlock();
		mDrmSessionCondition.notify_all();
		return;
	}
	managerGuard.unlock();

	clearSessionDataInternal();
	MW_SAFE_DELETE_ARRAY(drmSessionContexts);
	MW_SAFE_DELETE_ARRAY(cachedKeyIDs);

	managerGuard.lock();
	mMaxDRMSessions = maxSessions;
	drmSessionContexts = newSessionContexts.release();
	cachedKeyIDs = newCachedKeyIDs.release();
	managerGuard.unlock();

	try
	{
		if (externalStorageUpdate)
		{
			externalStorageUpdate();
		}
	}
	catch (...)
	{
		managerGuard.lock();
		mSessionStorageResizing = false;
		managerGuard.unlock();
		mDrmSessionCondition.notify_all();
		throw;
	}

	managerGuard.lock();
	mSessionStorageResizing = false;
	MW_LOG_INFO("Updated DrmSessionManager MaxSession to:%d", mMaxDRMSessions);
	managerGuard.unlock();
	mDrmSessionCondition.notify_all();
}

/**
 * @brief To register the callback for watermark session update
 */
void DrmSessionManager::registerCallback()
{
	auto instance = this;

	 std::function<void(uint32_t, uint32_t, const std::string&)> watermarkCallBack =
	[instance](uint32_t sessionHandle, uint32_t status, const std::string& system)
       	{
            MW_LOG_INFO("[DrmSessionManager] Received WM callback: handle=%u, status=%u, system=%s",
                        sessionHandle, status, system.c_str());

            if (instance && instance->mPlayerSendWatermarkSessionUpdateEventCB)
            {
                MW_LOG_INFO("[DrmSessionManager] Forwarding WM callback -> aampInstance callback (%p)",
                            (void*)&(instance->mPlayerSendWatermarkSessionUpdateEventCB));

                // call the actual AAMP callback
                instance->mPlayerSendWatermarkSessionUpdateEventCB(sessionHandle, status, system);
            }
            else
            {
                MW_LOG_ERR("[DrmSessionManager] ERROR: mPlayerSendWatermarkSessionUpdateEventCB not set!");
            }
	};
	ContentSecurityManager::setWatermarkSessionEvent_CB(watermarkCallBack);
	MW_LOG_INFO("WatermarkSessionEvent Callback registered");
}

/**
 * @brief To wrap the callback for watermark session update
 * @param[in] sessionHandle session handle
 * @param[in] status status of the session
 * @param[in] systemData system data
 * @retval void
 */
void DrmSessionManager::watermarkSessionHandlerWrapper(uint32_t sessionHandle, uint32_t status, const std::string &systemData)
{
	if(NULL != mPlayerSendWatermarkSessionUpdateEventCB)
	{
		mPlayerSendWatermarkSessionUpdateEventCB( sessionHandle, status, systemData);
	}
}
