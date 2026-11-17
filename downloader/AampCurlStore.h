/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2022 RDK Management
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
 * @file AampCurlStore.h
 * @brief Advanced Adaptive Media Player (AAMP) Curl store
 */

#ifndef AAMPCURLSTORE_H
#define AAMPCURLSTORE_H

#include "AampCurlDefine.h"
#include "priv_aamp.h"
#include <map>
#include <unordered_map>
#include <deque>
#include <iterator>
#include <vector>
#include <glib.h>
#include <mutex>
#include <utility> // std::pair
#include <cstdint> // uint64_t

namespace aamptrace {
	class NetTrace;
}

#define eCURL_MAX_AGE_TIME			( (300) * (1000) )			/**< 5 mins - 300 secs - Max age for a connection */

/**
 * @enum AampCurlStoreErrorCode
 * @brief Error codes returned by curlstore
 */
enum AampCurlStoreErrorCode
{
	eCURL_STORE_HOST_NOT_AVAILABLE,
	eCURL_STORE_SOCK_NOT_AVAILABLE,
	eCURL_STORE_HOST_SOCK_AVAILABLE
};

/**
 * @struct curldatasharelock
 * @brief locks used when lock/unlock callback occurs for different shared data
 */
typedef struct curldatasharelock
{
	std::mutex mCurlSharedlock;
	std::mutex mDnsCurlShareMutex;
	std::mutex mSslCurlShareMutex;

	curldatasharelock():mCurlSharedlock(), mDnsCurlShareMutex(),mSslCurlShareMutex(){}
}CurlDataShareLock;

/**
 * @struct curlstorestruct
 * @brief structure to store curl easy, shared handle & locks for a host
 *
 * mFreeQ (single mixed-curlId deque) has been replaced with mFreeSlots,
 * a per-curlId map of handle LIFO queues.  This eliminates the O(n) linear
 * scan that GetCurlHandleFromFreeQ previously required to find a handle for a
 * specific curlId, and removes the pathological case where a non-matching
 * front element blocked access to every subsequent lookup.
 *
 * mCurlStoreUserCount is now a signed int (was unsigned int) so that
 * mismatched Get/Keep calls produce a negative value that can be detected and
 * clamped, rather than silently wrapping to ~4 billion and making the entry
 * impossible to evict.
 *
 * mPendingFlush is set by FlushCurlSockForHost when live users prevent
 * immediate cleanup.  Handles returned while the flag is set are disposed
 * (curl_easy_cleanup) rather than re-pooled, and cleanup completes
 * automatically when the user count reaches zero.
 */
typedef struct curlstorestruct
{
	// Per-curlId free-handle pools.  Each slot holds a deque of
	// {CURL*, insertion-timestamp} pairs.  New entries are appended at the
	// back (push_back) so the oldest entries accumulate at the front.
	// Retrieval uses pop_back (LIFO) so the most-recently-returned — and
	// therefore most likely still-warm — connection is reused first.
	// Stale-entry eviction sweeps from the front (pop_front) where the
	// oldest handles live, independent of the LIFO retrieval order.
	// Using an unordered_map avoids the mixed-type accumulation that the
	// old single deque had: lookup is O(1) per slot.
	using CurlSlotEntry = std::pair<CURL *, long long>;
	std::unordered_map<int, std::deque<CurlSlotEntry>> mFreeSlots;

	CURLSH* mCurlShared;
	CurlDataShareLock mShareLock; // per-host lock; lifetime equals this struct

	int mCurlStoreUserCount; // signed so underflow is detectable (was: unsigned int)
	bool mPendingFlush;      // set when FlushCurlSockForHost cannot immediately clean up
	long long timestamp;

	// Telemetry — incremented under mCurlInstLock, logged by ShowCurlStoreData
	uint64_t mCacheHits;    // handle successfully retrieved from pool
	uint64_t mCacheMisses;  // slot empty; caller will create a new handle

	curlstorestruct()
		: mFreeSlots(), mCurlShared(nullptr), mShareLock(),
		  mCurlStoreUserCount(0), mPendingFlush(false), timestamp(0),
		  mCacheHits(0), mCacheMisses(0)
	{}

	//Disabled for now
	curlstorestruct(const curlstorestruct&) = delete;
	curlstorestruct& operator=(const curlstorestruct&) = delete;

}CurlSocketStoreStruct;

/**
 * @class CurlStore
 * @brief Singleton curlstore to save/reuse curl handles
 */
class CurlStore
{
private:
	std::mutex mCurlInstLock{};
	int MaxCurlSockStore;
	// mSharedCurlLock removed : each curlstorestruct now embeds its own
	// CurlDataShareLock (mShareLock), restoring per-host DNS/SSL lock granularity.

	typedef std::unordered_map <std::string, CurlSocketStoreStruct*> CurlSockData ;
	typedef std::unordered_map <std::string, CurlSocketStoreStruct*>::iterator CurlSockDataIter;
	CurlSockData umCurlSockDataStore;

	/**
	 * @param[in] hostname - hostname part from url
	 */
	void FlushCurlSockForHost(const std::string &hostname);

protected:
	CurlStore(PrivateInstanceAAMP *pAamp);
	~CurlStore();

public:
	/**
	 * @param[in] hostname - hostname part from url
	 * @param[in] CurlIndex - Index of Curl instance
	 * @param[out] curl - curl easy handle from curl store.
	 * @return AampCurlStoreErrorCode enum type
	 */
	AampCurlStoreErrorCode GetFromCurlStore ( const std::string &hostname, AampCurlInstance CurlIndex, CURL **curl );

	/**
	 * @param[in] hostname - hostname part from url
	 * @param[in] CurlIndex - Index of Curl instance
	 * @param[in] count - No of curl handles
	 * @param[out] priv - curl easy handle from curl store will get stored in priv instance
	 * @return AampCurlStoreErrorCode enum type
	 */
	AampCurlStoreErrorCode GetFromCurlStoreBulk ( const std::string &hostname, AampCurlInstance CurlIndex, int count, PrivateInstanceAAMP *pAamp, bool HostCurlFd );

	/**
	 * @param[in] hostname - hostname part from url
	 * @param[in] CurlIndex - Index of Curl instance
	 * @param[in] curl - curl easy handle to save in curl store.
	 * @return void
	 */
	void KeepInCurlStore ( const std::string &hostname, AampCurlInstance CurlIndex, CURL *curl );

	/**
	 * @param[in] hostname - hostname part from url
	 * @param[in] CurlIndex - Index of Curl instance
	 * @param[in] count - No of curl handles
	 * @param[out] priv - curl easy handles in priv instance, saved in curl store
	 * @return void
	 */
	void KeepInCurlStoreBulk ( const std::string &hostname, AampCurlInstance CurlIndex, int count, PrivateInstanceAAMP *pAamp, bool HostCurlFd );

	/**
	 * @param void
	 * @return void
	 */
	void RemoveCurlSock ( void );

	/**
	 * @param trace - true to print curl store data, otherwise false.
	 * @return void
	 */
	void ShowCurlStoreData ( bool trace = true );

	/**
	 * @param[out] privContext - priv aamp instance in which created curl handles will be assigned
	 * @param[in] startIdx - Index of Curl instance
	 * @param[in] instanceCount - No of curl handles
	 * @param[in] proxyName - proxy name
	 * @return void
	 */
	void CurlInit(PrivateInstanceAAMP *pAamp, AampCurlInstance startIdx, unsigned int instanceCount, std::string proxyName, const std::string &remotehost=std::string("") );

	/**
	 * @param[out] privContext - priv aamp instance from which curl handles will be terminated or stored
	 * @param[in] startIdx - Index of Curl instance
	 * @param[in] instanceCount - No of curl handles
	 * @param[in] isFlushFds - indicates to flush the fds corresponding to remotehost
	 * @param[in] remotehost - remote host address
	 * @return void
	 */
	void CurlTerm(PrivateInstanceAAMP *pAamp, AampCurlInstance startIdx, unsigned int instanceCount, bool isFlushFds=false, const std::string &remotehost=std::string(""));

	/**
	 * @param[in] pAamp - Private aamp instance
	 * @param[in] url - request url
	 * @param[in] startIdx - Index of curl instance.
	 * @return - curl easy handle
	 */
	CURL* GetCurlHandle(PrivateInstanceAAMP *pAamp, std::string url, AampCurlInstance startIdx );

	/**
	 * @param[in] pAamp - Private aamp instance
	 * @param[in] url - request url
	 * @param[in] startIdx - Index of curl instance.
	 * @param[in] curl - curl handle to be saved
	 * @return void
	 */
	void SaveCurlHandle ( PrivateInstanceAAMP *pAamp, std::string url, AampCurlInstance startIdx, CURL *curl );

	/**
	 * @param[in] hostname - Host name to create a curl store
	 * @return - Curl store struct pointer
	 */
	CurlSocketStoreStruct *CreateCurlStore ( const std::string &hostname );

	/**
	 * @param[in] privContext - Aamp context
	 * @param[in] proxyName - Network proxy Name
	 * @param[in] instId - Curl instance id
	 * @return - Curl easy handle
	 */
	CURL* CurlEasyInitWithOpt ( PrivateInstanceAAMP *pAamp, const std::string &proxyName, int instId );

	/**
	 * @param[in] CurlSock - Curl socket struct
	 * @param[in] curlId   - Curl instance id (slot key in mFreeSlots)
	 * @return - Curl easy handle, or nullptr if slot empty / all handles stale
	 *
	 * O(1) per-slot lookup.  Stale handles (older than eCURL_MAX_AGE_TIME) are
	 * evicted from the slot front before attempting retrieval.  The returned
	 * handle has CURLOPT_SHARE re-applied to the current mCurlShared pointer.
	 */
	CURL* GetCurlHandleFromSlot ( CurlSocketStoreStruct *CurlSock, int curlId );

	// Copy constructor and Copy assignment disabled
	CurlStore(const CurlStore&) = delete;
	CurlStore& operator=(const CurlStore&) = delete;

	/**
	 * @param[in] pContext - Private aamp instance
	 * @return CurlStore - Singleton instance object
	 */
	static CurlStore& GetCurlStoreInstance(PrivateInstanceAAMP *pAamp);
};

enum class ChunkedTransferState
{
	READING_CHUNK_SIZE,       // reading hexadecimal chunk size
	PENDING_CHUNK_START_LF,   // chunk size read, along with following CR delimiter - waiting for LF
	READING_CHUNK_DATA,       // collecting binary payload for chunk
	PENDING_CHUNK_END_CR,     // chunk payload has been read, next byte expected to be chunk-end CR
	PENDING_CHUNK_END_LF,     // chunk payload and first CR delimiter read; waiting for LF
	READING_EXTENSIONS,       // parsing extension data between ; and CR LF
	PENDING_EXTENSION_END_LF, // extension data complete and first CR delimiter read; waiting for LF
	DONE,                     // download complete; final empty chunk has been received
	ERROR
};

/**
 * @struct CurlCallbackContext
 * @brief context during curl callbacks
 */
struct CurlCallbackContext
{
	aamptrace::NetTrace* net = nullptr;
	
	// HTTP/1.1 Chunked Transfer Protocol
	
	size_t m_ChunkedBytesRemaining = 0;
	ChunkedTransferState m_ChunkedTransferState = ChunkedTransferState::READING_CHUNK_SIZE;
	
	PrivateInstanceAAMP *aamp = nullptr;
	AampMediaType mediaType = eMEDIATYPE_DEFAULT;
	std::vector<std::string> allResponseHeaders = {};
	std::vector<uint8_t> &buffer; /**< Reference to the download destination buffer */
	httpRespHeaderData *responseHeaderData = nullptr;
	BitsPerSecond bitrate = 0;
	bool downloadIsEncoded = false;
	//represents transfer-encoding based download
	bool chunkedDownload = false;
	std::string remoteUrl = {};
	size_t contentLength = 0;
	long long downloadStartTime = -1;
	long long processDelay = 0; /**< Indicate the external process delay in curl operation; especially for lld*/
	size_t bufferOffset = 0; // Used for chunked injection to keep track of start offset of the last mp4 chunk in buffer
	size_t chunkBoundary = 0; // Used for chunked injection to store the end offset of the last mp4 chunk in buffer
	bool chunkInjectionUsed = false; /**< True if at least one chunk was cached for this download */
	long long dataTransferStartTime = -1; /**< Indicate the time when data transfer starts */
	CurlAbortReason abortReason = eCURL_ABORT_REASON_NONE; /**< Reason for aborting the curl download  */
	bool earlyAbortEnabled = false; /**< Flag to enable early abort logic for chunk downloads */
	bool synthesizeIframeAbort = false;    /**< VOD iframe synthesis: abort after first I-frame bytes received */
	size_t synthesizeIframeByteCap = 0;    /**< Computed cap (moofSize+8+firstSampleSize); 0 until MOOF fully buffered */
	BitsPerSecond profileBps = 0; /**< Current video profile bits per second used for early abort calculation*/
	uint64_t chunkDurationInTicks = 0; /**< Duration of the current chunk in ticks, used while caching chunks */
	// Progress callback (XFERINFOFUNCTION) state, shared with the write/header callbacks through this single context
	long long downloadUpdatedTime = -1; /**< Time (ms) downloadSize last changed; stall detection compares it with stallTimeout */
	int startTimeout = -1; /**< Seconds to wait for the first byte before aborting with START_TIMEDOUT; 0 disables (manifests/playlists) */
	int stallTimeout = -1; /**< Seconds without new bytes before aborting with STALL_TIMEDOUT; <= 0 disables */
	int lowBWTimeout = -1; /**< Seconds after request start before low bandwidth checks apply (video only); <= 0 disables */
	double downloadSize = -1; /**< Bytes downloaded at the last observed change (-1 until first bytes arrive); stall detection baseline */
	double downloadNow = -1; /**< Bytes downloaded at the last LL-DASH ABR progress report; avoids reporting the same value twice */
	long long downloadNowUpdatedTime = -1; /**< Time (ms) of the last LL-DASH ABR progress report; recorded but not currently read */
	bool dlStarted = false; /**< True until the first LL-DASH speed sample; tells getCurrentContentDownloadSpeed to restart its byte counter */
	int fragmentDurationMs = -1; /**< Fragment duration (ms) of the request; recorded but not currently read */
	size_t firstDataBytes = 0; /**< Size of the first body data block, recorded by the write callback together with dataTransferStartTime */

	/**
	 * @brief Constructor to initialize CurlCallbackContext
	 * @param[in] _aamp - PrivateInstanceAAMP pointer
	 * @param[in] _buffer - Reference to the download destination vector
	 */
	CurlCallbackContext(PrivateInstanceAAMP *_aamp, std::vector<uint8_t> &_buffer)
		: aamp(_aamp), buffer(_buffer) {}

	~CurlCallbackContext() {}

	// Disable copy constructor and copy assignment to avoid multiple contexts
	// aliasing the same buffer and to keep ownership semantics explicit.
	CurlCallbackContext(const CurlCallbackContext &other) = delete;
	CurlCallbackContext& operator=(const CurlCallbackContext& other) = delete;

	/**
	 * @brief Reset the context variables specific to each download attempt
	 */
	void ResetForNewDownload()
	{
		chunkedDownload = false;
		m_ChunkedBytesRemaining = 0;
		m_ChunkedTransferState = ChunkedTransferState::READING_CHUNK_SIZE;
		bufferOffset = 0;
		chunkBoundary = 0;
		chunkInjectionUsed = false;
		abortReason = eCURL_ABORT_REASON_NONE;
		dataTransferStartTime = -1;
		chunkDurationInTicks = 0;
		downloadIsEncoded = false;
		contentLength = 0;
		bitrate = 0;
		// Progress state must not leak from a previous attempt: a stale downloadNow can suppress the first
		// ABR progress report, and dlStarted must be true again so the speed cache restarts its byte counter
		downloadUpdatedTime = -1;
		downloadSize = -1;
		firstDataBytes = 0;
		downloadNow = -1;
		downloadNowUpdatedTime = -1;
		dlStarted = true;
	}
};

int GetCurlResponseCode( CURL *curlhandle );

#endif //AAMPCURLSTORE_H
