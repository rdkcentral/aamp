/*
* If not stated otherwise in this file or this component's license file the
* following copyright and licenses apply:
*
* Copyright 2024 RDK Management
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

#include "DrmSessionManager.h"
#include "DrmHelper.h"
#include "MockAampDRMSessionManager.h"
MockDRMSessionManager *g_mockDRMSessionManager = nullptr;

DrmSessionManager::DrmSessionManager(int maxDrmSessions, void *player, std::function<void(uint32_t, uint32_t, const std::string&)> watermarkSessionUpdateCallback) 
{
}

DrmSessionManager::~DrmSessionManager()
{
}


void DrmSessionManager::setPlaybackSpeedState(bool live, double currentLatency, bool livepoint , double liveOffsetMs, int speed, double positionMs, bool firstFrameSeen)
{
}

void DrmSessionManager::hideWatermarkOnDetach()
{
}

void DrmSessionManager::setVideoMute(bool live, double currentLatency, bool livepoint , double liveOffsetMs,bool isVideoOnMute, double positionMs)
{
}

void DrmSessionManager::setVideoWindowSize(int width, int height)
{
	if (g_mockDRMSessionManager)
	{
		g_mockDRMSessionManager->setVideoWindowSize(width, height);
	}
}

void DrmSessionManager::UpdateMaxDRMSessions(int maxSessions)
{
}

void DrmSessionManager::clearSessionData(void)
{
}

int DrmSessionManager::getSlotIdForSession(DrmSession* )
{
	return false;	
}

// DrmSession implementations
DrmSession::DrmSession(const string &keySystem) : m_keySystem(keySystem), m_OutputProtectionEnabled(false)
		, mContentSecurityManagerSession()
		, mLifecycleMutex()
		, mLifecycleCV()
		, mActiveOperations(0)
		, mMarkedForDestruction(false)
{
}

DrmSession::~DrmSession()
{
}

bool DrmSession::AcquireForUse()
{
	std::lock_guard<std::mutex> lock(mLifecycleMutex);
	if (mMarkedForDestruction)
	{
		return false;
	}
	mActiveOperations++;
	return true;
}

void DrmSession::ReleaseAfterUse()
{
	std::lock_guard<std::mutex> lock(mLifecycleMutex);
	if (mActiveOperations > 0)
	{
		mActiveOperations--;
	}
	if (mActiveOperations == 0)
	{
		mLifecycleCV.notify_all();
	}
}

string DrmSession::getKeySystem(void)
{
	return m_keySystem;
}

int DrmSession::decrypt(GstBuffer* keyIDBuffer, GstBuffer* ivBuffer, GstBuffer* buffer, unsigned subSampleCount, GstBuffer* subSamplesBuffer, GstCaps* caps)
{
	return -1;
}

int DrmSession::decrypt(const uint8_t *f_pbIV, uint32_t f_cbIV, const uint8_t *payloadData, uint32_t payloadDataSize, uint8_t **ppOpaqueData)
{
	return -1;
}

const std::vector<std::vector<uint8_t>>& DrmSession::getUsableKeys() const
{
	static const std::vector<std::vector<uint8_t>> emptyVector;
	return emptyVector;
}

void DrmSessionManager::UpdateDRMConfig( bool useSecManager, bool enablePROutputProtection, bool propagateURIParam, bool isFakeTune, bool wideVineKIDWorkaround)
{
}

DrmSession * DrmSessionManager::createDrmSession(int &responseCode,int& err,
		const char* systemId, MediaFormat mediaFormat, const unsigned char * initDataPtr,
		uint16_t initDataLen, int streamType, 
		DrmCallbacks* aamp, void *ptr , const unsigned char* contentMetadataPtr,
		bool isPrimarySession)
{
	return nullptr;
}

DrmSession* DrmSessionManager::createDrmSession(int &responseCode, int &err, std::shared_ptr<DrmHelper> drmHelper,  DrmCallbacks* Instance, int streamType,void* metaDataPtr)
{
	return nullptr;
}
		
SessionMgrState DrmSessionManager::getSessionMgrState()
{
	return SessionMgrState::eSESSIONMGR_INACTIVE;
}

void DrmSessionManager::notifyCleanup()
{
}

bool DrmSessionManager::IsKeyIdProcessed(std::vector<uint8_t> keyIdArray, bool &status)
{
	if (g_mockDRMSessionManager)
	{
		return g_mockDRMSessionManager->IsKeyIdProcessed(keyIdArray, status);
	}
	return false;
}

bool DrmSessionManager::getFailedKeyIdStatus(int sessionIndex)
{
	return false;
}

void DrmSessionManager::clearDrmSession(bool forceClearSession)
{
}

void DrmSessionManager::clearFailedKeyIds()
{
}

void DrmSessionManager::setSessionMgrState(SessionMgrState state)
{
}

