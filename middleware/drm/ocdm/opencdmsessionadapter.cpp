/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2020 RDK Management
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
 * @file opencdmsessionadapter.cpp
 * @brief Handles operation with OCDM session to handle DRM License data
 */
#include "opencdmsessionadapter.h"

#include "DrmHelper.h"
#include "PlayerUtils.h"

#include "ProcessHandler.h"
#include "PlayerExternalsInterface.h"
#include <assert.h>
#include <iostream>
#include <sstream>
#include <string>
#include <errno.h>
#include <string.h>
#include <vector>
#include <sys/utsname.h>
#include <unistd.h>
#include <sys/syscall.h>
#include "PlayerLogManager.h"
#include "DrmTiming.h"

#include <sys/time.h>
#include <set>
#include <chrono>
#define LICENSE_RENEWAL_MESSAGE_TYPE "1"

/**
 * @fn OCDMSessionAdapter
 * @brief OCDMSessionAdapter constructor
 */
OCDMSessionAdapter::OCDMSessionAdapter(DrmHelperPtr drmHelper, DrmCallbacks *callbacks) :
		OCDMSessionAdapter(drmHelper, callbacks, DrmTiming::CurrentRequestId())
{
}

OCDMSessionAdapter::OCDMSessionAdapter(DrmHelperPtr drmHelper, DrmCallbacks *callbacks,
		DrmTiming::RequestId drmRequestId) :
		DrmSession(drmHelper->ocdmSystemId(), drmRequestId),
		m_eKeyState(KEY_INIT),
		m_pOpenCDMSystem(NULL),
		m_pOpenCDMSession(NULL),
		m_pOutputProtection(NULL),
		decryptMutex(),
		m_sessionID(),
		m_challenge(),
		m_challengeReady(),
		m_challengeSize(0),
		m_keyStatus(InternalError),
		m_keyStateIndeterminate(false),
		m_keyStatusReady(),
		m_OCDMSessionCallbacks(),
		m_destUrl(),
		m_drmHelper(drmHelper),
		m_drmCallbacks(callbacks),
		m_keyStatusWait(),
		m_keyId(),
		m_keyStored(),
		m_usableKeys(),
		m_usableKeysMutex()
{
	MW_LOG_WARN("OCDMSessionAdapter :: enter ");
	MW_LOG_WARN("OCDMSessionAdapter :: key process timeout is %d", drmHelper->keyProcessTimeout());

	initDRMSystem();

	// Get output protection pointer
	m_pOutputProtection = PlayerExternalsInterface::GetPlayerExternalsInterfaceInstance();
	MW_LOG_WARN("OCDMSessionAdapter :: exit ");
}


void OCDMSessionAdapter::initDRMSystem()
{
	DrmTiming::RequestScope requestScope(mDrmRequestId);
	std::lock_guard<std::mutex> guard(decryptMutex);
	MW_LOG_WARN("initDRMSystem :: enter ");
	if (m_pOpenCDMSystem == nullptr) {
		const auto start = std::chrono::steady_clock::now();
#ifdef USE_THUNDER_OCDM_API_0_2
		m_pOpenCDMSystem = opencdm_create_system(m_keySystem.c_str());
#else
		m_pOpenCDMSystem = opencdm_create_system();
#endif
		const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - start).count();
		MW_LOG_INFO("DRM_TIMING stage=opencdm_create_system elapsed_us=%lld result=%d session_slot=%d"
				" drm_request_id=%llu thread_id=%llu",
				static_cast<long long>(elapsedUs), m_pOpenCDMSystem != nullptr,
				mDrmSessionSlot,
				static_cast<unsigned long long>(mDrmRequestId),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
		if (m_pOpenCDMSystem == nullptr) {
			MW_LOG_ERR("opencdm_create_system() FAILED");
		}
	}
	MW_LOG_WARN("initDRMSystem :: exit ");
}


OCDMSessionAdapter::~OCDMSessionAdapter()
{
	MW_LOG_WARN("[HHH]OCDMSessionAdapter destructor called! keySystem %s", m_keySystem.c_str());
	clearDecryptContext();

	if (m_pOpenCDMSystem) {
#ifdef USE_THUNDER_OCDM_API_0_2
		opencdm_destruct_system(m_pOpenCDMSystem);
#endif
		m_pOpenCDMSystem = NULL;
	}

}


void OCDMSessionAdapter::generateDRMSession(const uint8_t *f_pbInitData,
		uint32_t f_cbInitData, std::string &customData)
{
	DrmTiming::RequestScope requestScope(mDrmRequestId);
	MW_LOG_INFO("at %p, with %p, %p", this , m_pOpenCDMSystem, m_pOpenCDMSession);

	std::lock_guard<std::mutex> guard(decryptMutex);
	if (m_pOpenCDMSystem == nullptr)
	{
		MW_LOG_WARN("OpenCDM system not present, unable to generate DRM session");
		m_eKeyState = KEY_ERROR;
	}
	else
	{
		memset(&m_OCDMSessionCallbacks, 0, sizeof(m_OCDMSessionCallbacks));
		m_OCDMSessionCallbacks.process_challenge_callback = [](OpenCDMSession* session, void* userData, const char destUrl[], const uint8_t challenge[], const uint16_t challengeSize) {
			OCDMSessionAdapter* userSession = reinterpret_cast<OCDMSessionAdapter*>(userData);
			DrmTiming::RequestScope requestScope(userSession->mDrmRequestId);
			const auto callbackElapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now().time_since_epoch()).count() -
					userSession->mConstructSessionStartNs.load(std::memory_order_relaxed) / 1000;
			MW_LOG_INFO("DRM_TIMING stage=opencdm_challenge_callback_from_construct_start elapsed_us=%lld"
					" session_slot=%d drm_request_id=%llu thread_id=%llu",
					static_cast<long long>(callbackElapsedUs),
					userSession->mDrmSessionSlot,
					static_cast<unsigned long long>(userSession->mDrmRequestId),
					static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
			MW_LOG_WARN("Duration for process_challenge_callback %lld",
					static_cast<long long>(callbackElapsedUs / 1000));
			userSession->processOCDMChallenge(destUrl, challenge, challengeSize);
		};

		m_OCDMSessionCallbacks.key_update_callback = [](OpenCDMSession* session, void* userData, const uint8_t key[], const uint8_t keySize) {
			OCDMSessionAdapter* userSession = reinterpret_cast<OCDMSessionAdapter*>(userData);
			DrmTiming::RequestScope requestScope(userSession->mDrmRequestId);
			userSession->keyUpdateOCDM(key, keySize);
		};

		m_OCDMSessionCallbacks.error_message_callback = [](OpenCDMSession* session, void* userData, const char message[]) {
		};

		m_OCDMSessionCallbacks.keys_updated_callback = [](const OpenCDMSession* session, void* userData) {
			OCDMSessionAdapter* userSession = reinterpret_cast<OCDMSessionAdapter*>(userData);
			DrmTiming::RequestScope requestScope(userSession->mDrmRequestId);
			userSession->keysUpdatedOCDM();
		};
		const unsigned char *customDataMessage = customData.empty() ? nullptr:reinterpret_cast<const unsigned char *>(customData.c_str()) ;
		const uint16_t customDataMessageLength = customData.length();
		MW_LOG_INFO("data length : %d: ", customDataMessageLength);
		const auto constructStart = std::chrono::steady_clock::now();
		mConstructSessionStartNs.store(
				std::chrono::duration_cast<std::chrono::nanoseconds>(
						constructStart.time_since_epoch()).count(),
				std::memory_order_relaxed);
#ifdef USE_THUNDER_OCDM_API_0_2
	OpenCDMError ocdmRet = opencdm_construct_session(m_pOpenCDMSystem, LicenseType::Temporary, "cenc",
#else
    OpenCDMError ocdmRet = opencdm_construct_session(m_pOpenCDMSystem, m_keySystem.c_str(), LicenseType::Temporary, "cenc",
#endif
				  const_cast<unsigned char*>(f_pbInitData), f_cbInitData,
				  customDataMessage, customDataMessageLength,
				  &m_OCDMSessionCallbacks,
				  static_cast<void*>(this),
				  &m_pOpenCDMSession);
		const auto constructUs = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - constructStart).count();
		MW_LOG_INFO("DRM_TIMING stage=opencdm_construct_session elapsed_us=%lld result=%d session_slot=%d"
				" drm_request_id=%llu thread_id=%llu",
				static_cast<long long>(constructUs), static_cast<int>(ocdmRet),
				mDrmSessionSlot,
				static_cast<unsigned long long>(mDrmRequestId),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
		if (ocdmRet != ERROR_NONE)
		{
			MW_LOG_ERR("Error constructing OCDM session. OCDM err=0x%x", ocdmRet);
			m_eKeyState = KEY_ERROR;
		}
	}
}


void OCDMSessionAdapter::processOCDMChallenge(const char destUrl[], const uint8_t challenge[], const uint16_t challengeSize) {
	DrmTiming::RequestScope requestScope(mDrmRequestId);

	MW_LOG_INFO("at %p, with %p, %p", this , m_pOpenCDMSystem, m_pOpenCDMSession);

	const std::string challengeData(reinterpret_cast<const char *>(challenge), challengeSize);
	const std::set<std::string> individualisationTypes = {"individualization-request", "3"};
	const std::string delimiter(":Type:");
	const size_t delimiterPos = challengeData.find(delimiter);
	const std::string messageType = challengeData.substr(0, delimiterPos);

	// Check if this message should be forwarded using a DRM callback.
	// Example message: individualization-request:Type:(payload)
	if ((delimiterPos != std::string::npos) && (individualisationTypes.count(messageType) > 0))
	{
		MW_LOG_WARN("processOCDMChallenge received message with type=%s", messageType.c_str());

		if (m_drmCallbacks)
		{
			const auto callbackStart = std::chrono::steady_clock::now();
			m_drmCallbacks->Individualization(challengeData.substr(delimiterPos + delimiter.length()));
			const auto callbackUs = std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - callbackStart).count();
			MW_LOG_INFO("DRM_TIMING stage=host_individualization_callback elapsed_us=%lld session_slot=%d"
					" drm_request_id=%llu thread_id=%llu",
					static_cast<long long>(callbackUs),
					static_cast<int>(mDrmSessionSlot),
					static_cast<unsigned long long>(mDrmRequestId),
					static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
		}
	}
	else
	{
		// Assuming this is a standard challenge callback
		m_challenge = challengeData;
		MW_LOG_WARN("processOCDMChallenge challenge = %s", m_challenge.c_str());

		m_destUrl.assign(destUrl);
		MW_LOG_WARN("processOCDMChallenge destUrl = %s (default value used as drm server)", m_destUrl.c_str());

		m_challengeReady.signal();
		MW_LOG_INFO("DRM_TIMING stage=opencdm_challenge_ready session_slot=%d"
				" drm_request_id=%llu thread_id=%llu",
				mDrmSessionSlot,
				static_cast<unsigned long long>(mDrmRequestId),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	}

	if(messageType == LICENSE_RENEWAL_MESSAGE_TYPE)
	{
		if (m_drmCallbacks)
		{
			const auto callbackStart = std::chrono::steady_clock::now();
			m_drmCallbacks->LicenseRenewal(m_drmHelper,static_cast<DrmSession*> (this));
			const auto callbackUs = std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - callbackStart).count();
			MW_LOG_INFO("DRM_TIMING stage=host_license_renewal_callback elapsed_us=%lld session_slot=%d"
					" drm_request_id=%llu thread_id=%llu",
					static_cast<long long>(callbackUs),
					mDrmSessionSlot,
					static_cast<unsigned long long>(mDrmRequestId),
					static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
		}
	}
}

void OCDMSessionAdapter::keyUpdateOCDM(const uint8_t key[], const uint8_t keySize) {
	DrmTiming::RequestScope requestScope(mDrmRequestId);
	const auto callbackStart = std::chrono::steady_clock::now();
	MW_LOG_INFO("at %p, with %p, %p", this , m_pOpenCDMSystem, m_pOpenCDMSession);
	// Validate input parameters
	if (key != nullptr && keySize > 0)
	{
		// Convert key to keyId - common for both branches
		std::vector<uint8_t> keyData = RawKeyToKeyId(key, keySize);

		if (m_pOpenCDMSession)
		{
			const auto statusStart = std::chrono::steady_clock::now();
			m_keyStatus = opencdm_session_status(m_pOpenCDMSession, key, keySize);
			const auto statusUs = std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - statusStart).count();
			MW_LOG_INFO("DRM_TIMING stage=opencdm_key_update_status elapsed_us=%lld"
					" session_slot=%d drm_request_id=%llu thread_id=%llu",
					static_cast<long long>(statusUs), mDrmSessionSlot,
					static_cast<unsigned long long>(mDrmRequestId),
					static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
			m_keyStateIndeterminate = false;
		}
		else
		{
			m_keyStored.clear();
			m_keyStored.assign(key, key + keySize);
			m_keyStateIndeterminate = true;
		}

		// Update usable keys list (common for both branches)
		{
			std::lock_guard<std::mutex> lock(m_usableKeysMutex);
			// Check if this key already exists to avoid duplicates
			if (std::find(m_usableKeys.begin(), m_usableKeys.end(), keyData) == m_usableKeys.end())
			{
				m_usableKeys.push_back(keyData);
			}
		}
	}
	const auto callbackUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - callbackStart).count();
	MW_LOG_INFO("DRM_TIMING stage=opencdm_key_update_callback elapsed_us=%lld key_size=%u session_slot=%d"
			" drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(callbackUs), keySize,
			mDrmSessionSlot,
			static_cast<unsigned long long>(mDrmRequestId),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
}

void OCDMSessionAdapter::keysUpdatedOCDM() {
	DrmTiming::RequestScope requestScope(mDrmRequestId);
	MW_LOG_INFO("at %p, with %p, %p", this , m_pOpenCDMSystem, m_pOpenCDMSession);
	m_keyStatusReady.signal();
	MW_LOG_INFO("DRM_TIMING stage=opencdm_keys_updated_callback session_slot=%d"
			" drm_request_id=%llu thread_id=%llu",
			mDrmSessionSlot,
			static_cast<unsigned long long>(mDrmRequestId),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
}


DrmData * OCDMSessionAdapter::generateKeyRequest(string& destinationURL, uint32_t timeout)
{
	DrmTiming::RequestScope requestScope(mDrmRequestId);
	MW_LOG_INFO("at %p, with %p, %p", this , m_pOpenCDMSystem, m_pOpenCDMSession);
	DrmData * result = NULL;

	m_eKeyState = KEY_ERROR;

	const auto waitStart = std::chrono::steady_clock::now();
	const bool challengeReady = m_challengeReady.wait(timeout);
	const auto waitUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - waitStart).count();
	MW_LOG_INFO("DRM_TIMING stage=opencdm_challenge_wait elapsed_us=%lld result=%s timeout_ms=%u"
			" session_slot=%d drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(waitUs), challengeReady ? "ready" : "timeout", timeout,
			mDrmSessionSlot,
			static_cast<unsigned long long>(mDrmRequestId),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	if (challengeReady) {
		if (m_challenge.empty() != true) {
			std::string delimiter (":Type:");
			std::string requestType (m_challenge.substr(0, m_challenge.find(delimiter)));
			if ( (requestType.size() != 0) && (requestType.size() !=  m_challenge.size()) ) {
				(void) m_challenge.erase(0, m_challenge.find(delimiter) + delimiter.length());
			}

			result = new DrmData(m_challenge.c_str(), m_challenge.length());
			destinationURL.assign((m_destUrl.c_str()));
			MW_LOG_WARN("destinationURL is %s (default value used as drm server)", destinationURL.c_str());
			m_eKeyState = KEY_PENDING;
		}
		else {
			MW_LOG_WARN("Empty keyRequest");
		}
	} else {
		MW_LOG_WARN("Timed out waiting for keyRequest");
	}
	return result;
}


int OCDMSessionAdapter::processDRMKey(DrmData* key, uint32_t timeout)
{
	DrmTiming::RequestScope requestScope(mDrmRequestId);
	const auto processStart = std::chrono::steady_clock::now();
	MW_LOG_INFO("at %p, with %p, %p", this , m_pOpenCDMSystem, m_pOpenCDMSession);
	int retValue = -1;
	const uint8_t* keyMessage = NULL;
	uint16_t keyMessageLength = 0;

	OpenCDMError status = OpenCDMError::ERROR_NONE;

	if (key)
	{
		keyMessage = (const uint8_t *)key->getData().c_str();
		keyMessageLength = key->getDataLength();
	}

	if (keyMessage)
	{
		MW_LOG_INFO("Calling opencdm_session_update, key length=%u", keyMessageLength);
		const auto updateStart = std::chrono::steady_clock::now();
		status = opencdm_session_update(m_pOpenCDMSession, keyMessage, keyMessageLength);
		const auto updateUs = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - updateStart).count();
		MW_LOG_INFO("DRM_TIMING stage=opencdm_session_update elapsed_us=%lld result=%d session_slot=%d"
				" drm_request_id=%llu thread_id=%llu",
				static_cast<long long>(updateUs), static_cast<int>(status),
				mDrmSessionSlot,
				static_cast<unsigned long long>(mDrmRequestId),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	}
	else
	{
		// If no key data has been provided then this suggests the key acquisition
		// will be performed by the DRM implementation itself. Hence there is no
		// need to call opencdm_session_update
		MW_LOG_INFO("NULL key data provided, assuming external key acquisition");
	}

	if (status == OpenCDMError::ERROR_NONE) {
		const auto waitStart = std::chrono::steady_clock::now();
		const bool keyStatusReady = m_keyStatusReady.wait(timeout);
		const auto waitUs = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - waitStart).count();
		MW_LOG_INFO("DRM_TIMING stage=opencdm_key_status_wait elapsed_us=%lld result=%s timeout_ms=%u"
				" session_slot=%d drm_request_id=%llu thread_id=%llu",
				static_cast<long long>(waitUs), keyStatusReady ? "ready" : "timeout", timeout,
				mDrmSessionSlot,
				static_cast<unsigned long long>(mDrmRequestId),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
		if (keyStatusReady) {
			MW_LOG_WARN("Key Status updated");
		}
		// The key could be signalled ready before the session is even created, so we need to check we didn't miss it
		if (m_keyStateIndeterminate) {
			const auto statusStart = std::chrono::steady_clock::now();
			m_keyStatus = opencdm_session_status(m_pOpenCDMSession, m_keyStored.data(), m_keyStored.size());
			const auto statusUs = std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - statusStart).count();
			MW_LOG_INFO("DRM_TIMING stage=opencdm_early_key_status elapsed_us=%lld"
					" session_slot=%d drm_request_id=%llu thread_id=%llu",
					static_cast<long long>(statusUs), mDrmSessionSlot,
					static_cast<unsigned long long>(mDrmRequestId),
					static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
			m_keyStateIndeterminate = false;
			MW_LOG_WARN("Key arrived early, new state is %d", m_keyStatus);
		}
#ifdef USE_THUNDER_OCDM_API_0_2
		if (m_keyStatus == Usable) {
#else
		if (m_keyStatus == KeyStatus::Usable) {
#endif
			MW_LOG_WARN("processKey: Key Usable!");
			m_eKeyState = KEY_READY;
			retValue = 0;
		}
#ifdef USE_THUNDER_OCDM_API_0_2
		else if(m_keyStatus == HWError)
#else
		else if(m_keyStatus == KeyStatus::HWError)
#endif
		{
			//  SAGE Hang .. Need to restart the wpecdmi process and then self kill player to recover
			MW_LOG_WARN("processKey: Update() returned HWError.Restarting process...");
			ProcessHandler processHandler;
			// In Release another process handles opencdm which needs to be restarts .In Sprint this process is not available.
			// So check if process exists before killing it .
			if (processHandler.KillProcess("WPEFramework")) /** Current OCDM process **/
			{
				MW_LOG_WARN("OCDM HWError reported.. Killed the process WPEFramework for recovery..");
			}
			else 
			{
				if(processHandler.KillProcess("WPEcdmi")) /** Backword compatibility **/
				{
					MW_LOG_WARN("OCDM HWError reported.. Killed the process WPEcdmi for recovery..");
				}
			} 

			// wait for 5sec for all the logs to be flushed
			sleep(5);
			// Now kill self
			processHandler.SelfKill();
		}
		else {
#ifdef USE_THUNDER_OCDM_API_0_2
			if(m_keyStatus == OutputRestricted)
#else
			if(m_keyStatus == KeyStatus::OutputRestricted)
#endif
			{
				MW_LOG_WARN("processKey: Update() Output restricted keystatus: %d", (int) m_keyStatus);
				retValue = HDCP_OUTPUT_PROTECTION_FAILURE;
			}
#ifdef USE_THUNDER_OCDM_API_0_2
			else if(m_keyStatus == OutputRestrictedHDCP22)
#else
			else if(m_keyStatus == KeyStatus::OutputRestrictedHDCP22)
#endif
			{
				MW_LOG_WARN("processKey: Update() Output Compliance error keystatus: %d\n", (int) m_keyStatus);
				retValue = HDCP_COMPLIANCE_CHECK_FAILURE;
			}
			else
			{
				MW_LOG_WARN("processKey: Update() returned keystatus: %d\n", (int) m_keyStatus);
				retValue = (int) m_keyStatus;
			}
			m_eKeyState = KEY_ERROR;
		}
	}
	m_keyStatusWait.signal();
	const auto processUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - processStart).count();
	MW_LOG_INFO("DRM_TIMING stage=opencdm_process_drm_key elapsed_us=%lld result=%d key_state=%d"
			" session_slot=%d drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(processUs), retValue, m_eKeyState,
			mDrmSessionSlot,
			static_cast<unsigned long long>(mDrmRequestId),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	return retValue;
}


bool OCDMSessionAdapter::waitForState(KeyState state, const uint32_t timeout)
{
	DrmTiming::RequestScope requestScope(mDrmRequestId);
	if (m_eKeyState == state) {
		MW_LOG_INFO("DRM_TIMING stage=opencdm_wait_for_state elapsed_us=0 result=ready"
				" expected_state=%d session_slot=%d drm_request_id=%llu thread_id=%llu",
				state, mDrmSessionSlot, static_cast<unsigned long long>(mDrmRequestId),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
		return true;
	}
	const auto waitStart = std::chrono::steady_clock::now();
	const bool signaled = m_keyStatusWait.wait(timeout);
	const auto waitUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - waitStart).count();
	const bool ready = signaled && m_eKeyState == state;
	MW_LOG_INFO("DRM_TIMING stage=opencdm_wait_for_state elapsed_us=%lld result=%s"
			" expected_state=%d actual_state=%d timeout_ms=%u session_slot=%d"
			" drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(waitUs), ready ? "ready" : (signaled ? "state_mismatch" : "timeout"),
			state, m_eKeyState, timeout, mDrmSessionSlot,
			static_cast<unsigned long long>(mDrmRequestId),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	if (!signaled) {
		return false;
	}
	return ready;
}


KeyState OCDMSessionAdapter::getState()
{
	return m_eKeyState;
}


void OCDMSessionAdapter:: clearDecryptContext()
{
	MW_LOG_WARN("[HHH] clearDecryptContext.");

	std::lock_guard<std::mutex> guard(decryptMutex);

	if (m_pOpenCDMSession) {
		opencdm_session_close(m_pOpenCDMSession);
		opencdm_destruct_session(m_pOpenCDMSession);
		m_pOpenCDMSession = NULL;
	}

	// Clear usable keys when clearing the session
	{
		std::lock_guard<std::mutex> keyLock(m_usableKeysMutex);
		m_usableKeys.clear();
	}

	m_eKeyState = KEY_INIT;
}

void OCDMSessionAdapter::setKeyId(const std::vector<uint8_t>& keyId)
{
	m_keyId = keyId;
}

bool OCDMSessionAdapter::verifyOutputProtection()
{
	if (m_drmHelper->isHdcp22Required() && m_pOutputProtection->IsSourceUHD())
	{
		// Source material is UHD
		if (!m_pOutputProtection->isHDCPConnection2_2())
		{
			// UHD and not HDCP 2.2
			MW_LOG_WARN("UHD source but not HDCP 2.2. FAILING decrypt");
			return false;
		}
	}

	return true;
}

/**
 * @fn getUsableKeys
 * @brief Get the list of usable key IDs from the DRM session
 * @retval Reference to vector of usable key IDs
 */
const std::vector<std::vector<uint8_t>>& OCDMSessionAdapter::getUsableKeys() const
{
	std::lock_guard<std::mutex> lock(m_usableKeysMutex);
	return m_usableKeys;
}
