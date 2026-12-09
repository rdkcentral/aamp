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
* @file DrmSession.cpp
* @brief Source file for DrmSession.
*/

#include "DrmSession.h"
#include "PlayerLogManager.h"
#include <chrono>

/**
 * @brief Constructor for DrmSession.
 */
DrmSession::DrmSession(const string &keySystem) : m_keySystem(keySystem),m_OutputProtectionEnabled(false)
		, mContentSecurityManagerSession()
		, mLifecycleMutex()
		, mLifecycleCV()
		, mActiveOperations(0)
		, mMarkedForDestruction(false)
		, mDbgMagic(kDbgMagicAlive)
{
	MW_LOG_MIL("[MEMDBG] DrmSession[%p] created keySystem[%s]", this, m_keySystem.c_str());
}

/**
 * @brief Destructor for DrmSession..
 */
DrmSession::~DrmSession()
{
	MW_LOG_MIL("[MEMDBG] DrmSession[%p] destroyed keySystem[%s] activeOps[%d] markedForDestruction[%d]",
			   this, m_keySystem.c_str(), mActiveOperations, mMarkedForDestruction);
	mDbgMagic.store(kDbgMagicDead);
}

/**
 * @brief DELIA-70726 fix: Acquire lifecycle guard before use in decrypt().
 */
bool DrmSession::AcquireForUse()
{
	if (!DbgIsAlive())
	{
		MW_LOG_MIL("[MEMDBG] DrmSession[%p]::AcquireForUse on destroyed/corrupt session magic[0x%08x] - USE AFTER FREE", this, DbgMagic());
	}
	std::lock_guard<std::mutex> lock(mLifecycleMutex);
	if (mMarkedForDestruction)
	{
		MW_LOG_MIL("[MEMDBG] DrmSession[%p]::AcquireForUse rejected - marked for destruction", this);
		return false;
	}
	mActiveOperations++;
	return true;
}

/**
 * @brief DELIA-70726 fix: Release lifecycle guard after use in decrypt().
 */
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

/**
 * @brief DELIA-70726 fix: Block deletion of this session until any decrypt()
 *        call already in progress (having acquired the guard) has finished.
 */
void DrmSession::PrepareForDestruction(uint32_t timeoutMs)
{
	std::unique_lock<std::mutex> lock(mLifecycleMutex);
	MW_LOG_MIL("[MEMDBG] DrmSession[%p]::PrepareForDestruction activeOps[%d] keySystem[%s]", this, mActiveOperations, m_keySystem.c_str());
	mMarkedForDestruction = true;
	if (mActiveOperations > 0)
	{
		MW_LOG_WARN("DrmSession::PrepareForDestruction : waiting for %d in-flight decrypt operation(s) to complete before delete", mActiveOperations);
		mLifecycleCV.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this]() { return mActiveOperations == 0; });
		if (mActiveOperations > 0)
		{
			MW_LOG_ERR("DrmSession::PrepareForDestruction : timed out waiting for in-flight decrypt operation(s); proceeding with destruction");
		}
	}
}

/**
 * @brief Get the DRM System, ie, UUID for PlayReady WideVine etc..
 */
string DrmSession::getKeySystem()
{
	return m_keySystem;
}

/**
 * @brief Function to decrypt GStreamer stream  buffer.
 */
int DrmSession::decrypt(GstBuffer* keyIDBuffer, GstBuffer* ivBuffer, GstBuffer* buffer, unsigned subSampleCount, GstBuffer* subSamplesBuffer, GstCaps* caps)
{
	MW_LOG_ERR("GST decrypt method not implemented");
	return -1;
}

/**
 * @brief Function to decrypt stream  buffer.
 */
int DrmSession::decrypt(const uint8_t *f_pbIV, uint32_t f_cbIV, const uint8_t *payloadData, uint32_t payloadDataSize, uint8_t **ppOpaqueData)
{
	MW_LOG_ERR("Standard decrypt method not implemented");
	return -1;
}

/**
 * @brief Get the list of usable key IDs from the DRM session
 * @retval Reference to vector of usable key IDs
 * @note Default implementation returns the reference to an empty vector
 */
const std::vector<std::vector<uint8_t>>& DrmSession::getUsableKeys() const
{
	static const std::vector<std::vector<uint8_t>> emptyVector;
	return emptyVector;
}
