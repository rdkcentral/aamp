/*
 *
 *
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2018 RDK Management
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
 * @file Aes.cpp
 * @brief HLS AES drm decryptor
 */


#include "Aes.h"
#include "cstring"
#include <sys/time.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <mutex>
#include <chrono>
#include "PlayerLogManager.h"
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
#define OPEN_SSL_CONTEXT mOpensslCtx
#else
#define OPEN_SSL_CONTEXT &mOpensslCtx
#endif
#define AES_128_KEY_LEN_BYTES 16

static std::mutex instanceLock;

/**
 * @brief key acquisition thread
 * @retval NULL
 */
void AesDec::acquire_key()
{
	AcquireKey();
	return;
}

/**
 * @brief Notify drm error
 */
void AesDec::NotifyDRMError(DrmTuneFailure drmFailure)
{
	const auto callbackStart = std::chrono::steady_clock::now();
        this->NotifyDrmErrorCb((int)drmFailure);
	const auto callbackUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - callbackStart).count();
	MW_LOG_INFO("DRM_TIMING stage=hls_aes_notify_error_callback elapsed_us=%lld"
			" failure_reason=%d drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(callbackUs), static_cast<int>(drmFailure),
			static_cast<unsigned long long>(mDrmRequestId.load(std::memory_order_relaxed)),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	SignalDrmError();
	MW_LOG_ERR("AesDec::NotifyDRMError: drmState:%d", mDrmState );
}


/**
 * @brief Signal drm error
 */
void AesDec::SignalDrmError()
{
	std::unique_lock<std::mutex> lock(mMutex);
	mDrmState = eDRM_KEY_FAILED;
	mCond.notify_all();
}

/**
 * @brief Signal key acquired event
 */
void AesDec::SignalKeyAcquired()
{
	MW_LOG_WARN("AesDRMListener drmState:%d moving to KeyAcquired", mDrmState);
	{
		std::unique_lock<std::mutex> lock(mMutex);
		mDrmState = eDRM_KEY_ACQUIRED;
		mCond.notify_all();
	}
	this->ProfileUpdateDrmDecrypt(1, DRM_PROFILE_BUCKET_LA_TOTAL); 
}

/**
 * @brief Acquire drm key from URI 
 */
void AesDec::AcquireKey()
{
	const DrmTiming::RequestId requestId = mDrmRequestId.load(std::memory_order_relaxed);
	DrmTiming::RequestScope requestScope(requestId);
	std::string tempEffectiveUrl;
	std::string keyURI;
	int http_error = 0;  //CID:88814 - Initialization
	double downloadTime = 0.0;
	bool keyAcquisitionStatus = false;
	DrmTuneFailure failureReasonIn = MW_UNTRACKED_DRM_ERROR;

        if (drm_pthread_setname(pthread_self(), "aesDRM"))
	{
		MW_LOG_ERR("pthread_setname_np failed");
	}
        
       	ResolveURL(keyURI, mDrmInfo.manifestURL, mDrmInfo.keyURI.c_str(), mDrmInfo.bPropagateUriParams);
	MW_LOG_WARN("Key acquisition start uri = %s",  keyURI.c_str());
	int failureReason = (int)failureReasonIn;
	 
         char* ptr = NULL;
	const auto callbackStart = std::chrono::steady_clock::now();
	this->GetAccessKeyCb(keyURI,  tempEffectiveUrl, http_error, downloadTime, mCurlInstance, keyAcquisitionStatus, failureReason, &ptr);
	const auto callbackUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - callbackStart).count();
	MW_LOG_INFO("DRM_TIMING stage=hls_aes_get_access_key_callback elapsed_us=%lld"
			" result=%d http_error=%d download_time=%.3f drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(callbackUs), keyAcquisitionStatus, http_error, downloadTime,
			static_cast<unsigned long long>(requestId),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
        m_ptr = ( char*)ptr;
	if(keyAcquisitionStatus)
	{
		SignalKeyAcquired();
	}
	else
	{
		NotifyDRMError((DrmTuneFailure)failureReason);
	}
}

/**
 * @brief Set DRM meta-data. Stub implementation
 *
 */
DrmReturn AesDec::SetMetaData(void* metadata,int trackType)
{
	return eDRM_SUCCESS;
}

/**
 * @brief AcquireKey Function to acquire key . Stub implementation
 */
void AesDec::AcquireKey(void *metadata,int trackType)
{

}

/**
 * @brief GetState Function to get current DRM State
 *
 */
DRMState AesDec::GetState()
{
	return mDrmState;
}

/**
 * @brief Set information required for decryption
 *
 */
DrmReturn AesDec::SetDecryptInfo(const struct DrmInfo *drmInfo, int acquireKeyWaitTime)
{
	DrmReturn err = eDRM_ERROR;
        std::unique_lock<std::mutex> lock(mMutex);

	mAcquireKeyWaitTime = acquireKeyWaitTime;
	if (mDrmState == eDRM_ACQUIRING_KEY)
	{
		MW_LOG_WARN("AesDec:: acquiring key in progress");
		WaitForKeyAcquireCompleteUnlocked(mAcquireKeyWaitTime, err, lock, "set_decrypt_info");
	}
	mDrmInfo = *drmInfo;

	if (!mDrmUrl.empty())
	{
		if ((eDRM_KEY_ACQUIRED == mDrmState) && (drmInfo->keyURI == mDrmUrl))
		{
			MW_LOG_TRACE("AesDec: same url:%s - not acquiring key", mDrmUrl.c_str());
			return eDRM_SUCCESS;
		}
	}
	mDrmUrl = drmInfo->keyURI;
	const DrmTiming::RequestId requestId = DrmTiming::NextHlsRequestId();
	mDrmRequestId.store(requestId, std::memory_order_relaxed);
	mFirstDecryptLogged.store(false, std::memory_order_relaxed);
	DrmTiming::RequestScope requestScope(requestId);
	mDrmState = eDRM_ACQUIRING_KEY;
	mPrevDrmState = eDRM_INITIALIZED;
	const auto curlInitStart = std::chrono::steady_clock::now();
	this->GetCurlInitCb(mCurlInstance);
	const auto curlInitUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - curlInitStart).count();
	MW_LOG_INFO("DRM_TIMING stage=hls_aes_get_curl_init_callback elapsed_us=%lld"
			" curl_instance=%d drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(curlInitUs), mCurlInstance,
			static_cast<unsigned long long>(requestId),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));

	if (licenseAcquisitionThreadId.joinable())
	{
		const auto joinStart = std::chrono::steady_clock::now();
		licenseAcquisitionThreadId.join();
		const auto joinUs = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - joinStart).count();
		MW_LOG_INFO("DRM_TIMING stage=hls_aes_acquire_thread_join elapsed_us=%lld"
				" reason=set_decrypt_info drm_request_id=%llu thread_id=%llu",
				static_cast<long long>(joinUs),
				static_cast<unsigned long long>(requestId),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	}

	try
	{
		licenseAcquisitionThreadId = std::thread(&AesDec::acquire_key, this);
		err = eDRM_SUCCESS;
//TODO		MW_LOG_INFO("Thread created for acquire_key [%zx]", GetPrintableThreadID(licenseAcquisitionThreadId));
	}
	catch(const std::exception& e)
	{
		MW_LOG_ERR("AesDec:: thread create failed for acquire_key : %s", e.what());
		mDrmState = eDRM_KEY_FAILED;
	}
	MW_LOG_INFO("AesDec: drmState:%d ", mDrmState);
	return err;
}

/**
 * @brief Wait for key acquisition completion
 */
void AesDec::WaitForKeyAcquireCompleteUnlocked(int timeInMs, DrmReturn &err,
		std::unique_lock<std::mutex>& lock, const char* waitStage)
{
	MW_LOG_INFO( "waiting for key acquisition to complete,wait time:%d",timeInMs );
	const auto waitStart = std::chrono::steady_clock::now();
	const std::cv_status waitStatus = mCond.wait_for(lock, std::chrono::milliseconds(timeInMs));
	const auto waitUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - waitStart).count();
	MW_LOG_INFO("DRM_TIMING stage=hls_aes_key_wait elapsed_us=%lld result=%s wait_reason=%s"
			" timeout_ms=%d drm_state=%d drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(waitUs),
			waitStatus == std::cv_status::timeout ? "timeout" : "signaled",
			waitStage, timeInMs, mDrmState,
			static_cast<unsigned long long>(mDrmRequestId.load(std::memory_order_relaxed)),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	if( waitStatus == std::cv_status::timeout )
	{
		MW_LOG_WARN("AesDec:: wait for key acquisition timed out");
		err = eDRM_KEY_ACQUISITION_TIMEOUT;
	}
}

/**
 * @brief Decrypts an encrypted buffer
 */
DrmReturn AesDec::Decrypt( int bucketTypeIn, void *encryptedDataPtr, size_t encryptedDataLen,int timeInMs)
{
	const DrmTiming::RequestId requestId = mDrmRequestId.load(std::memory_order_relaxed);
	DrmTiming::RequestScope requestScope(requestId);
	const auto decryptStart = std::chrono::steady_clock::now();
	DrmProfilerBucketType bucketType = (DrmProfilerBucketType)bucketTypeIn;
	DrmReturn err = eDRM_ERROR;

	const auto mutexWaitStart = std::chrono::steady_clock::now();
	std::unique_lock<std::mutex> lock(mMutex);
	const auto mutexWaitUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - mutexWaitStart).count();
	MW_LOG_INFO("DRM_TIMING stage=hls_aes_mutex_wait elapsed_us=%lld operation=decrypt"
			" drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(mutexWaitUs),
			static_cast<unsigned long long>(requestId),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	if (mDrmState == eDRM_ACQUIRING_KEY)
	{
		WaitForKeyAcquireCompleteUnlocked(timeInMs, err, lock, "decrypt");
	}
	if (mDrmState == eDRM_KEY_ACQUIRED)
	{
		MW_LOG_INFO("AesDec: Starting decrypt");
		unsigned char *decryptedDataBuf = (unsigned char *)malloc(encryptedDataLen);
		int decryptedDataLen = 0;
		if (decryptedDataBuf)
		{
			int decLen = (int)encryptedDataLen;
			memset(decryptedDataBuf, 0, encryptedDataLen);
	               
			this->ProfileUpdateDrmDecrypt(0, bucketType);
			const auto cryptoStart = std::chrono::steady_clock::now();
		       if(!EVP_DecryptInit_ex(OPEN_SSL_CONTEXT, EVP_aes_128_cbc(), NULL, (unsigned char*)m_ptr, mDrmInfo.iv))
			{
				MW_LOG_ERR( "AesDec::EVP_DecryptInit_ex failed mDrmState = %d",(int)mDrmState);
			}
			else
			{
				if (!EVP_DecryptUpdate(OPEN_SSL_CONTEXT, decryptedDataBuf, &decLen, (const unsigned char*)encryptedDataPtr, (int)encryptedDataLen))
				{
					MW_LOG_ERR("AesDec::EVP_DecryptUpdate failed mDrmState = %d",(int) mDrmState);
				}
				else
				{
					decryptedDataLen = decLen;
					decLen = 0;
					MW_LOG_INFO("AesDec: EVP_DecryptUpdate success decryptedDataLen = %d encryptedDataLen %d", (int) decryptedDataLen, (int)encryptedDataLen);
					if (!EVP_DecryptFinal_ex(OPEN_SSL_CONTEXT, decryptedDataBuf + decryptedDataLen, &decLen))
					{
						MW_LOG_ERR("AesDec::EVP_DecryptFinal_ex failed mDrmState = %d", 
						        (int) mDrmState);
					}
					else
					{
						decryptedDataLen += decLen;
						MW_LOG_INFO("AesDec: decrypt success");
						err = eDRM_SUCCESS;
					}
				}
			}
			const auto cryptoUs = std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - cryptoStart).count();
			MW_LOG_INFO("DRM_TIMING stage=hls_aes_decrypt_crypto elapsed_us=%lld result=%d"
					" bytes=%zu drm_request_id=%llu thread_id=%llu",
					static_cast<long long>(cryptoUs), err, encryptedDataLen,
					static_cast<unsigned long long>(requestId),
					static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
                        this->ProfileUpdateDrmDecrypt(1, bucketType);
			memcpy(encryptedDataPtr, decryptedDataBuf, encryptedDataLen);
			free(decryptedDataBuf);
			(void)decryptedDataLen; // Avoid a warning as this is only used in a log.
		}
	}
	else
	{
		MW_LOG_ERR( "AesDec::key acquisition failure! mDrmState = %d",(int)mDrmState);
	}
	const auto decryptUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - decryptStart).count();
	MW_LOG_INFO("DRM_TIMING stage=hls_aes_decrypt_total elapsed_us=%lld result=%d"
			" drm_state=%d bytes=%zu drm_request_id=%llu thread_id=%llu",
			static_cast<long long>(decryptUs), err, mDrmState, encryptedDataLen,
			static_cast<unsigned long long>(requestId),
			static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	if (!mFirstDecryptLogged.exchange(true, std::memory_order_relaxed))
	{
		MW_LOG_INFO("DRM_TIMING stage=hls_aes_first_decrypt elapsed_us=%lld result=%d"
				" bytes=%zu drm_request_id=%llu thread_id=%llu",
				static_cast<long long>(decryptUs), err, encryptedDataLen,
				static_cast<unsigned long long>(requestId),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	}
	return err;
}


/**
 * @brief Release drm session
 */
void AesDec::Release()
{
	DrmReturn err = eDRM_ERROR;
	std::unique_lock<std::mutex> lock(mMutex);
	//We wait for license acquisition to complete. Once license acquisition is complete
	//the appropriate state will be set to mDrmState and hence RestoreKeyState will be a no-op.
	if ( ( mDrmState == eDRM_ACQUIRING_KEY || mPrevDrmState == eDRM_ACQUIRING_KEY ) && mDrmState != eDRM_KEY_FAILED )
	{
		WaitForKeyAcquireCompleteUnlocked(mAcquireKeyWaitTime, err, lock, "release");
	}
	if (licenseAcquisitionThreadId.joinable())
	{
		const auto joinStart = std::chrono::steady_clock::now();
		licenseAcquisitionThreadId.join();
		const auto joinUs = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - joinStart).count();
		MW_LOG_INFO("DRM_TIMING stage=hls_aes_acquire_thread_join elapsed_us=%lld"
				" reason=release drm_request_id=%llu thread_id=%llu",
				static_cast<long long>(joinUs),
				static_cast<unsigned long long>(mDrmRequestId.load(std::memory_order_relaxed)),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));
	}
	mCond.notify_all();
	if (-1 != mCurlInstance)
	{
		const auto terminateStart = std::chrono::steady_clock::now();
		this->TerminateCurlInstanceCb(mCurlInstance);
		const auto terminateUs = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - terminateStart).count();
		MW_LOG_INFO("DRM_TIMING stage=hls_aes_terminate_curl_callback elapsed_us=%lld"
				" drm_request_id=%llu thread_id=%llu",
				static_cast<long long>(terminateUs),
				static_cast<unsigned long long>(mDrmRequestId.load(std::memory_order_relaxed)),
				static_cast<unsigned long long>(DrmTiming::CurrentThreadId()));

		mCurlInstance = -1;
	}
}

/**
 * @brief Cancel timed_wait operation drm_Decrypt
 *
 */
void AesDec::CancelKeyWait()
{
	std::lock_guard<std::mutex> guard(mMutex);
	//save the current state in case required to restore later.
	if (mDrmState != eDRM_KEY_FLUSH)
	{
		mPrevDrmState = mDrmState;
	}
	//required for demuxed assets where the other track might be waiting on mMutex lock.
	mDrmState = eDRM_KEY_FLUSH;
	mCond.notify_all();
}

/**
 * @brief Restore key state post cleanup of
 * audio/video TrackState in case DRM data is persisted
 */
void AesDec::RestoreKeyState()
{
	std::lock_guard<std::mutex> guard(mMutex);
	//In case somebody overwritten mDrmState before restore operation, keep that state
	if (mDrmState == eDRM_KEY_FLUSH)
	{
		mDrmState = mPrevDrmState;
	}
}

std::shared_ptr<AesDec> AesDec::mInstance = nullptr;

/**
 * @brief Get singleton instance
 */
std::shared_ptr<AesDec> AesDec::GetInstance()
{
	std::lock_guard<std::mutex> guard(instanceLock);
	if (nullptr == mInstance)
	{
		mInstance = std::make_shared<AesDec>();
	}
	return mInstance;
}

/**
 * @brief AesDec Constructor
 * 
 */
AesDec::AesDec() :  mDrmState(eDRM_INITIALIZED),
		mPrevDrmState(eDRM_INITIALIZED), mDrmUrl(""),
		mCond(), mMutex(), mOpensslCtx(),
         	mDrmInfo(), mCurlInstance(-1),
		mAcquireKeyWaitTime(MAX_LICENSE_ACQ_WAIT_TIME),
		mDrmRequestId(0),
		mFirstDecryptLogged(false),
		licenseAcquisitionThreadId()
{
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
	OPEN_SSL_CONTEXT = EVP_CIPHER_CTX_new();
#else
	EVP_CIPHER_CTX_init(OPEN_SSL_CONTEXT);
#endif
}


/**
 * @brief AesDec Destructor
 */
AesDec::~AesDec()
{
	CancelKeyWait();
	Release();
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
	EVP_CIPHER_CTX_free(OPEN_SSL_CONTEXT);
#else
	EVP_CIPHER_CTX_cleanup(OPEN_SSL_CONTEXT);
#endif
}
