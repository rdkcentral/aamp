/*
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
 * @file priv_aamp.h
 * @brief Private functions and types used internally by AAMP
 */

#ifndef PRIVAAMP_H
#define PRIVAAMP_H

#include "Accessibility.hpp"
#include "VideoZoomMode.h"
#include "AampScheduler.h"
#include "StreamSink.h"
#include "TimedMetadata.h"
#include "AampSpeedCache.h"
#include "AampProfiler.h"
#include "DrmHelper.h"
#include "DrmMediaFormat.h"
#include "DrmCallbacks.h"
#include <IPVideoStat.h>
#include "CCTrackInfo.h"
#include <signal.h>
#include <semaphore.h>
#include <curl/curl.h>
#include <string.h>
#include <vector>
#include <array>
#include <unordered_map>
#include <map>
#include <functional>
#include <set>
#include <list>
#include <sstream>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <algorithm>
#include <glib.h>
#include <cjson/cJSON.h>
#include <future>
#include "AampConfig.h"
#include <atomic>
#include <memory>
#include <inttypes.h>
#include <type_traits>
#include <chrono>
#include "AampEventManager.h"
#include "abr.h"
#include "AampCMCDCollector.h"
#include "AampDefine.h"
#include "AampCurlDefine.h"
#include "AampLLDASHData.h"
#include "AampMPDPeriodInfo.h"
#include "TsbApi.h"
#include "AampTrackWorkerManager.hpp"
#include "AudioTrackInfo.h"
#include "TextTrackInfo.h"
#include "AAMPAnomalyMessageType.h"
#include "AampDemuxDataTypes.h"
#include "AampTrickplayTransition.h"

#define FAKE_TUNE_URL "file:///etc/manifest.mpd" /**< Fake tune URL for testing purposes */

// forward declaration to avoid circular dependency
namespace mp4demux { class Mp4Demux; }
class AampMPDDownloader;
class AampLatencyMonitor;
struct LatencyConfig;

// forward declaration
struct CurlCallbackContext;

typedef struct _manifestDownloadConfig ManifestDownloadConfig;

/**
 * @struct PreCacheUrlData
 * @brief Pre cache the data information
 */
typedef struct PreCacheUrlData
{
    std::string url;
    AampMediaType type;
    PreCacheUrlData():url(""),type(eMEDIATYPE_VIDEO)
    {
    }
} PreCacheUrlStruct;

typedef std::vector < PreCacheUrlStruct> PreCacheUrlList;

class AampTSBSessionManager;

namespace aamp
{
	// Other declarations
	class AampTrackWorkerManager; // Forward declaration
}
#include "ID3Metadata.hpp"
#define AAMP_SEEK_TO_LIVE_POSITION (-1)

#define MANIFEST_TEMP_DATA_LENGTH 100			/**< Manifest temp data length */
#define  AAMP_LOW_BUFFER_BEFORE_RAMPDOWN_FOR_LLD 3	/**< 3sec buffer before rampdown for lld */
#define AAMP_HIGH_BUFFER_BEFORE_RAMPUP_FOR_LLD	 4	/**< 4sec buffer before rampup for lld */
#define TIMEOUT_FOR_LLD	3				/**< 3sec network timeout for lld */
#define MANIFEST_TIMEOUT_FOR_LLD 3      /**< 3 sec timeout for manifest refresh in case of LLD*/
#define ABR_BUFFER_COUNTER_FOR_LLD 3		/** Counter for steady state rampup/rampdown for lld */

#define SERVER_UTCTIME_DIRECT "urn:mpeg:dash:utc:direct:2014"
#define SERVER_UTCTIME_HTTP "urn:mpeg:dash:utc:http-xsdate:2014"
// MSO-specific VSS Service Zone identifier in URL
#define VSS_MARKER			"?sz="
#define VSS_MARKER_LEN			4
#define VSS_MARKER_FOG			"%3Fsz%3D"	/**<URI-encoded ?sz= */
#define VSS_VIRTUAL_STREAM_ID_KEY_STR "content:xcal:virtualStreamId"
#define VSS_VIRTUAL_STREAM_ID_PREFIX "urn:merlin:linear:stream:"
#define VSS_SERVICE_ZONE_KEY_STR "device:xcal:serviceZone"

//Low Latency DASH SERVICE PROFILE URL
#define LL_DASH_SERVICE_PROFILE "http://www.dashif.org/guidelines/low-latency-live-v5"
#define URN_UTC_HTTP_XSDATE "urn:mpeg:dash:utc:http-xsdate:2014"
#define URN_UTC_HTTP_ISO "urn:mpeg:dash:utc:http-iso:2014"
#define URN_UTC_HTTP_NTP "urn:mpeg:dash:utc:http-ntp:2014"
#define URN_UTC_HTTP_HEAD "urn:mpeg:dash:utc:http-head:2014"
#define MAX_LOW_LATENCY_DASH_CORRECTION_ALLOWED 100
#define MAX_LOW_LATENCY_DASH_RETUNE_ALLOWED 2

#define MAX_LOW_LATENCY_DASH_ABR_SPEEDSTORE_SIZE 10

/**
 * @brief Max URL log size
 */
#define MAX_URL_LOG_SIZE 960				/**< Considering "aamp_tune" and [AAMP-PLAYER] pretext */

#define CONVERT_SEC_TO_MS(_x_) (_x_ * 1000) 		/**< Convert value to sec to ms */
#define CONVERT_MS_TO_SEC(_x_) (_x_ / 1000)
#define DEFAULT_PRECACHE_WINDOW (10) 			/**< 10 mins for full precaching */
// These error codes are used internally to identify the cause of error from GetFile
#define PARTIAL_FILE_CONNECTIVITY_AAMP (130)
#define PARTIAL_FILE_DOWNLOAD_TIME_EXPIRED_AAMP (131)
#define OPERATION_TIMEOUT_CONNECTIVITY_AAMP (132)
#define PARTIAL_FILE_START_STALL_TIMEOUT_AAMP (133)
#define AAMP_MINIMUM_AUDIO_LEVEL (0) 			/**< minimum value for audio level supported */
#define AAMP_MAXIMUM_AUDIO_LEVEL (100) 			/**< maximum value for audio level supported */

#define STRBGPLAYER "BACKGROUND"
#define STRFGPLAYER "FOREGROUND"

#define MUTE_SUBTITLES_TRACKID (-1)
#define LOW_BW_TIMEOUT_FACTOR 0.4
#define DEFAULT_LOW_BW_TIMEOUT 4

/**
 * @brief Structure of X-Start HLS Tag
 */
struct HLSXStart
{
	double offset;      /**< Time offset from XStart */
	bool precise;       /**< Precise input */
};


/*
 * @brief Playback Error Type
 */
enum PlaybackErrorType
{
	eGST_ERROR_PTS,                           /**< PTS error from gstreamer */
	eGST_ERROR_UNDERFLOW,                     /**< Underflow error from gstreamer */
	eGST_ERROR_VIDEO_BUFFERING,     	  /**< Video buffering error */
	eGST_ERROR_OUTPUT_PROTECTION_ERROR,       /**< Output Protection error */
	eDASH_ERROR_STARTTIME_RESET,    	  /**< Start time reset of DASH */
	eSTALL_AFTER_DISCONTINUITY,		  /**< Playback stall after notifying discontinuity */
	eGST_ERROR_GST_PIPELINE_INTERNAL,	  /**< GstPipeline Internal Error */
	eDASH_LOW_LATENCY_MAX_CORRECTION_REACHED, /**< Low Latency Dash Max Correction Reached**/
	eDASH_LOW_LATENCY_INPUT_PROTECTION_ERROR,  /**< Low Latency Dash Input Protection error **/
	eDASH_RECONFIGURE_FOR_ENC_PERIOD /**< Retune to reconfigure pipeline for encrypted period **/
};

/**
 * @brief Tune Type
 */
enum TuneType
{
	eTUNETYPE_NEW_NORMAL,   /**< Play from live point for live streams, from start for VOD*/
	eTUNETYPE_NEW_SEEK,     /**< A new tune with valid seek position*/
	eTUNETYPE_SEEK,         /**< Seek to a position. Not a new channel, so resources can be reused*/
	eTUNETYPE_SEEKTOLIVE,   /**< Seek to live point. Not a new channel, so resources can be reused*/
	eTUNETYPE_RETUNE,       /**< Internal retune for error handling.*/
	eTUNETYPE_LAST,         /**< Use the tune mode used in last tune*/
	eTUNETYPE_NEW_END,      /**< Start playback from the end of the asset*/
	eTUNETYPE_SEEKTOEND     /**< Seek to live point. Not a new channel, so resources can be reused*/
};


/**
 * @brief Http Header Type
 */
/**
 * @brief Different reasons for bitrate change
 */
typedef enum
{
	eAAMP_BITRATE_CHANGE_BY_ABR = 0,
	eAAMP_BITRATE_CHANGE_BY_RAMPDOWN = 1,
	eAAMP_BITRATE_CHANGE_BY_TUNE = 2,
	eAAMP_BITRATE_CHANGE_BY_SEEK = 3,
	eAAMP_BITRATE_CHANGE_BY_TRICKPLAY = 4,
	eAAMP_BITRATE_CHANGE_BY_BUFFER_FULL = 5,
	eAAMP_BITRATE_CHANGE_BY_BUFFER_EMPTY = 6,
	eAAMP_BITRATE_CHANGE_BY_FOG_ABR = 7,
	eAAMP_BITRATE_CHANGE_BY_OTA = 8,
	eAAMP_BITRATE_CHANGE_BY_HDMIIN = 9,
	eAAMP_BITRATE_CHANGE_MAX = 10
} BitrateChangeReason;

/**
 * @struct AsyncEventDescriptor
 * @brief Used in asynchronous event notification logic
 */
struct AsyncEventDescriptor
{
	/**
	 * @brief AsyncEventDescriptor constructor
	 */
	AsyncEventDescriptor() : event(nullptr), aamp(nullptr)
	{
	}

	/**
	 * @brief AsyncEventDescriptor destructor
	 */
	virtual ~AsyncEventDescriptor()
	{
	}

	AsyncEventDescriptor(const AsyncEventDescriptor &other) = delete;
	AsyncEventDescriptor& operator=(const AsyncEventDescriptor& other) = delete;

	AAMPEventPtr event;
	std::shared_ptr<class PrivateInstanceAAMP> aamp;
};

/**
 *  @struct EventBreakInfo
 *  @brief Stores the detail about the Event break info
 */
struct EventBreakInfo
{
	std::string payload;
	std::string name;
	uint32_t duration;
	uint64_t presentationTime;
	bool isDAIEvent;     // true if the SCTE35 event is PA START or PPO START
	EventBreakInfo() : payload(), name(), duration(0), presentationTime(0), isDAIEvent(false)
	{}
	EventBreakInfo(std::string _data, std::string _name, uint64_t _presentationTime, uint32_t _dur, bool _isDAIEvent) : payload(std::move(_data)), name(std::move(_name)), presentationTime(_presentationTime), duration(_dur), isDAIEvent(_isDAIEvent)
	{}
};

struct DynamicDrmInfo {
	std::vector<uint8_t> keyID;
	std::map<std::string, std::string> licenseEndPoint;
	std::string customData;
	std::string authToken;
	std::string licenseResponse;
	DynamicDrmInfo() : keyID(), licenseEndPoint{}, customData(""),     authToken(""), licenseResponse()
	{
	}
};

class Id3CallbackData;


/**
 * @brief Class for Content gap information
 */
class ContentGapInfo
{
public:

	/**
	 * @brief ContentGapInfo Constructor
	 */
	ContentGapInfo() : _timeMS(0), _id(""), _durationMS(-1), _complete(false) {}

	/**
	 * @brief ContentGapInfo Constructor
	 *
	 * @param[in] timeMS - Time in milliseconds
	 * @param[in] id - Content gap ID
	 * @param[in] durMS - Total duration of gap identified
	 */
	ContentGapInfo(long long timeMS, std::string id, double durMS) : _timeMS(timeMS), _id(std::move(id)), _complete(false), _durationMS(durMS)
	{
		if(durMS > 0)
		{
			_complete = true;
		}
	}

public:
	long long _timeMS;       /**< Time in milliseconds */
	std::string _id;         /**< Id of the content gap information. (period ID of new dash period after gap) */
	double      _durationMS; /**< Duration in milliseconds */
	bool _complete;	         /**< Flag to indicate whether gap info is complete or not */
};


/**
 * @brief Function pointer for the idle task
 * @param[in] arg - Arguments
 * @return Idle task status
 */
typedef int(*IdleTask)(void* arg);

/**
 * @brief Function pointer for the destroy task
 *
 * @param[in] arg - Arguments
 *
 */
typedef void(*DestroyTask)(void * arg);

/**
 * @brief To store Set Cookie: headers and X-Reason headers in HTTP Response
 */
struct httpRespHeaderData {
	httpRespHeaderData() : type(0), data("")
	{
	}
	int type;             /**< Header type */
	std::string data;     /**< Header value */
};

struct TileLayout
{
	int numRows; 		/**< Number of Rows from Tile Inf */
	int numCols; 		/**< Number of Cols from Tile Inf */
	double posterDuration; 	/**< Duration of each Tile in Spritesheet */
	double tileSetDuration; /**< Duration of whole tile set */
	long long progStartDateTime; /**< Program start date time from manifest */
	TileLayout(): numRows(0), numCols(0), posterDuration(0.0f), tileSetDuration(0.0f), progStartDateTime(0)
	{
	}
};

/**
*	\struct	TileInfo
* 	\brief	TileInfo structure for Thumbnail data
*/
class TileInfo
{
public:
	TileInfo(): layout(), startTime(), url()
	{
	}

	~TileInfo()
	{
	}

	TileLayout layout;
	double startTime;
	std::string url;
};
/**
 * @struct ThumbnailData
 * @brief Holds the Thumbnail information
 */
struct ThumbnailData {
	ThumbnailData() : url(""), x(0), y(0), t(0.0), d(0.0)
	{
	}
	std::string url; /**<  url of tile image (may be relative or absolute path) */
	double t; /**<  presentation time for this thumbnail */
	double d; /**< time duration of this tile */
	int x;    /**< x coordinate of thumbnail within tile */
	int y;    /**< y coordinate of Thumbnail within tile */
};

/**
 * @brief To store video rectangle properties
 */
struct videoRect {
   int horizontalPos;
   int verticalPos;
   int width;
   int height;
};

/**
 * @class AudioTrackTuple
 * @brief Class to hold audio information like lang, codec, bitrate,etc
 */
class AudioTrackTuple
{
	public:
		std::string language;
		std::string rendition;
		std::string codec;
		BitsPerSecond bitrate;
		unsigned int channel;

	public:
		AudioTrackTuple(): language(""),rendition(""),codec(""),bitrate(0), channel(0){}

		void setAudioTrackTuple(std::string language="",  std::string rendition="", std::string codec="", unsigned int channel=0)
		{
			this->language = std::move(language);
			this->rendition = std::move(rendition);
			this->codec = std::move(codec);
			this->channel = channel;
			this->bitrate = 0;
		}

		void clear(void)
		{
			this->language = "";
			this->rendition = "";
			this->codec = "";
			this->bitrate = 0;
			this->channel = 0;
		}
};

/**
 *	\Class attrNameData
 * 	\brief	local class to hold DRM information
 */
class attrNameData
{
public:
	std::string attrName;
	bool isProcessed;
	attrNameData() : attrName(""),isProcessed(false)
	{
	}

	attrNameData(std::string argument) : attrName(std::move(argument)), isProcessed(false)
	{
	}

	bool operator==(const attrNameData& rhs) const { return (this->attrName == rhs.attrName); }
};

/**
 * @brief To have hostname mapped curl handles
 */
typedef struct eCurlHostMap
{
	CURL *curl;
	std::string hostname;
	bool isRemotehost;
	bool redirect;

	eCurlHostMap():curl(NULL),hostname(""),isRemotehost(true),redirect(true)
	{}

	//Disabled
	eCurlHostMap(const eCurlHostMap&) = delete;
	eCurlHostMap& operator=(const eCurlHostMap&) = delete;
}eCurlHostMapStruct;

/**
 * @brief Struct to store parsed url hostname & its type
 */
typedef struct AampUrlInfo
{
	std::string hostname;
	bool isRemotehost;

	AampUrlInfo():hostname(""),isRemotehost(true)
	{}

	//Disabled
	AampUrlInfo(const AampUrlInfo&) = delete;
	AampUrlInfo& operator=(const AampUrlInfo&) = delete;
}AampURLInfoStruct;

typedef enum
{
	PROFILE_BLACKLIST_DRM_FAILURE,
	PROFILE_BLACKLIST_INIT_FAILURE

} eBlacklistProfileReason;

typedef struct BlacklistProfileInfo_t
{
	// Extend for HLS and other stream formats
	std::string mPeriodId;
	uint32_t mAdaptationSetIdx;
	eBlacklistProfileReason mReason;
} StreamBlacklistProfileInfo;

/**
 * @}
 */

class AampCacheHandler;

class AampDRMLicenseManager;
class DrmSession;
/**
 * @brief
 *
 */
class SegmentInfo_t;

/**
 * @brief Class representing the AAMP player's private instance, which is not exposed to outside world.
 */
class PrivateInstanceAAMP : public DrmCallbacks
{
	friend class PrivateInstanceAAMPTestPeer;

	// Declared first so that it is destroyed last, after every member that may still read mConfig
	std::unique_ptr<AampConfig> mOwnedConfig; /**< Session configuration owned by this instance; null when the config is supplied by the caller */

	enum AAMP2ReceiverMsgType
	{
	    E_AAMP2Receiver_TUNETIME,   /**< Tune time Message */
	    E_AAMP2Receiver_EVENTS,	/**< Aamp Events to receiver */
	    E_AAMP2Receiver_MsgMAX	/**< Max message to receiver */
	};
	// needed to ensure matching structure alignment in receiver
	typedef struct __attribute__((__packed__)) _AAMP2ReceiverMsg
	{
	    unsigned int type;
	    unsigned int length;
	    char data[1];
	}AAMP2ReceiverMsg;

	#define AAMP2ReceiverMsgHdrSz (sizeof(AAMP2ReceiverMsg)-1)

	//The position previously reported by MonitorProgress() (i.e. the position really sent, using SendEvent())
	double mReportProgressPosn;
	long long mLastTelemetryTimeMS;
	// The time when buffering started (steady clock ms), used to calculate buffering duration
	// for telemetry. -1 means no episode is in progress. Declared atomic because
	// SendBufferChangeEvent() is reached concurrently from the underflow monitor thread and
	// from GStreamer error callbacks (via ScheduleRetune), with no common lock held at the
	// call site. The compound check-and-set operations in SendBufferChangeEvent use
	// compare_exchange_strong / exchange to keep the read-modify-write sequences race-free.
	std::atomic<long long> mBufferingStartTimeMS;
	std::chrono::system_clock::time_point m_lastSubClockSyncTime;
	std::shared_ptr<TSB::Store> mTSBStore; /**< Local TSB Store object */
	/**
	 * @brief Sanitize the given language list by normalizing the codes and removing duplicates.
	 *        Order is preserved.
	 *
	 *        NOTE: if AAMP langCodePreference config is ISO639_NO_LANGCODE_PREFERENCE (=0 the default value),
	 *        then "en", "eng" - or other 2/3-digit codes for the *same* language - will not be
	 *        normalized and deduplicated to a single value.
	 */
	void SanitizeLanguageList(std::vector<std::string>& languages) const;
	/**
 	*  @fn Process json object or language string and save the preferred selection to AampConfig
 	*  @param[in] param - language string or json object
 	*  @param[out] isSelectionChange - flag to indicate if accessibility has changed
 	*/
	void SavePreferredTextLanguages(const char *param, bool &isSelectionChange);

	/**
 	* @brief Set closed caption track with appropriate format from passed text track
 	* @param[in] track - Text track information
 	*/
	void SetClosedCaptionsFromTextTrack(TextTrackInfo &track);

	/**
	 * @brief  Find closed caption track index in list of text tracks
	 * @param[in] trackInfo - Text track information vector
	 * @return index of closed caption track otherwise -1 if not found
	 */
	int FindClosedCaptionTrackIndex(const std::vector<TextTrackInfo> &trackInfo) const;
	/**
	 * @fn CheckPreferredTextLanguages
	 * @brief Compare text track preferences vs manifest contents vs current selection
	 * @param[in] trackInfo - Text track information
	 * @param[out] isSelectionChange true if preferences now select a different track to the current selection
 	 * @param[out] isAvailableInManifest true if new selection is available in the manifest
	 * @param[out] closedCaptionTrackIdx - closed caption track index
	 */
	void CheckPreferredTextLanguages(const std::vector<TextTrackInfo> &trackInfo,bool &isInManifest, bool &isPresent, int &closedCaptionTrackIdx);

	/**
	 * @brief Find the index of a text track in a vector
	 * @param[in] tracks - Vector of text tracks to search
	 * @param[in] target - Track to find
	 * @return Index of track (0-based), or -1 if not found
	 */
	int FindTextTrackIndex(const std::vector<TextTrackInfo>& tracks, 
	                       const TextTrackInfo& target) const;

public:
	/**
	 * @class SetRateProtect
	 * @brief A helper class to manage mutex protection around SetRate
	 *        On construction this will acquire the stream mutex and set a
	 *        (protected) flag to indicate that a SetRate is active and block
	 *        MonitorProgress() from running concurrently.	
	 */
	class SetRateProtect
	{
		public:
			SetRateProtect(PrivateInstanceAAMP *aamp): mAamp(aamp)
			{
				mAamp->mSetRateActiveMutex.lock(); // protect the gap between setting the flag and the stream lock
				mAamp->mSetRateActive = true; // prevent MonitorProgress() running while doing trick mode
				mAamp->GetStreamLock().lock();
				mAamp->mSetRateActiveMutex.unlock();
			}
			~SetRateProtect()
			{
				mAamp->GetStreamLock().unlock();
				mAamp->mSetRateActive = false; // allow MonitorProgress() to run again
			}
		private:
			PrivateInstanceAAMP *mAamp;
	};
	/**
	 * @class SetRateMonitor
	 * @brief A helper class to check mutex state of SetRate
     */
	class SetRateMonitor
	{
		public:
			SetRateMonitor(PrivateInstanceAAMP *aamp)
				: mAamp(aamp), locked(false)
			{
				locked = mAamp->mSetRateActiveMutex.try_lock();
			}
			~SetRateMonitor()
			{
				if (locked)
				{
					mAamp->mSetRateActiveMutex.unlock();
				}
			}
			bool active()
			{
				if  (!locked)
				{
					return true; // could not acquire the mutex so a SetRate is starting
				}
				return mAamp->mSetRateActive.load();
			}

		private:
			PrivateInstanceAAMP *mAamp;
			bool locked;
	};


	/* @fn RecalculatePTS
	 * @param[in] mediaType stream type
	 * @param[in] ptr buffer pointer
	 * @param[in] len length of buffer
	 */
	double RecalculatePTS(AampMediaType mediaType, const void *ptr, size_t len);

	/**
	 * @brief Get profiler bucket type
	 *
	 * @param[in] mediaType - Media type. eg: Video, Audio, etc
	 * @param[in] isInitializationSegment - Initialization segment or not
	 * @return Bucket type
	 */
	ProfilerBucketType GetProfilerBucketForMedia(AampMediaType mediaType, bool isInitializationSegment)
	{
		switch (mediaType)
		{
		case eMEDIATYPE_SUBTITLE:
			return isInitializationSegment ? PROFILE_BUCKET_INIT_SUBTITLE : PROFILE_BUCKET_FRAGMENT_SUBTITLE;
		case eMEDIATYPE_VIDEO:
			return isInitializationSegment ? PROFILE_BUCKET_INIT_VIDEO : PROFILE_BUCKET_FRAGMENT_VIDEO;
		case eMEDIATYPE_AUDIO:
		default:
			return isInitializationSegment ? PROFILE_BUCKET_INIT_AUDIO : PROFILE_BUCKET_FRAGMENT_AUDIO;
		}
	}

	/**
	 * @fn Tune
	 *
	 * @param[in] url - Asset URL
	 * @param[in] autoPlay - Start playback immediately or not
	 * @param[in] contentType - Content Type
	 * @param[in] bFirstAttempt - External initiated tune
	 * @param[in] bFinalAttempt - Final retry/attempt.
	 * @param[in] audioDecoderStreamSync - Enable or disable audio decoder stream sync,
	 *                set to 'false' if audio fragments come with additional padding at the end
	 *
	 * @param[in] refreshManifestUrl -
	 * @param[in] mpdStitchingMode -
	 * @param[in] sid - Session ID defined by the player
	 * @param[in] manifestData - preprocessed manifest provided by application
	 * @return void
	 */
	void Tune(const char *url,
				bool autoPlay,
				const char *contentType = NULL,
				bool bFirstAttempt = true,
				bool bFinalAttempt = false,
				const char *sessionUUID = NULL,
				bool audioDecoderStreamSync = true,
				const char *refreshManifestUrl = NULL,
				int mpdStitchingMode = 0,
				std::string sid = {},
				const char *manifestData = NULL
				);

	/**
	 * @brief API Used to reload TSB with new session
	 *
	 * @return void
	 */
	void ReloadTSB();

	/**
	 * @fn TuneHelper
	 * @brief The helper function which perform tuning
	 * Common tune operations used on Tune, Seek, SetRate etc
	 * @param[in] tuneType - Type of tuning. eg: Normal, trick, seek to live, etc
	 * @param[in] seekWhilePaused - Set true if want to keep in Paused state after
	 *              seek for tuneType = eTUNETYPE_SEEK or eTUNETYPE_SEEKTOLIVE
	 * @return void
	 */
	void TuneHelper(TuneType tuneType, bool seekWhilePaused = false);

	/**
	 * @brief set a flag to request early abort during an async tune
	 *
	 * @fn SetEarlyAbortRequestFlag
	 * @param[in] enableAbort - True to signal that a stop is progress to a tune allowing early abort; false if not
	 */
	void SetEarlyAbortRequestFlag(bool enableAbort);

	/**
	 * @brief Determine whether the tune type allows us to terminate an async tune task early.
	 *        Uses stored mMediaFormat / mContentType (i.e. the currently active tune).
	 *
	 * @return bool  true if async abort is supported for the current media format and content type
	 */
	bool IsAsyncTuneAbortSupported();

	/**
	 * @brief Determine whether we can terminate the current async tune task early.
	 *        Checks abort support (stored type) AND the abort-request flag.
	 *
	 * @return bool true if SetEarlyAbortRequestFlag(true) has been called and the active
	 *              tune type supports early abort
	 */
	bool IsAsyncTuneAbortRequired();

	/**
	 * @brief Determine whether an incoming tune (identified by URL and content-type string)
	 *        should be aborted because a Stop is in progress.  Derives format/type from the
	 *        supplied parameters so it can be called before the new tune updates stored state.
	 *
	 * @param[in] manifestUrl       - manifest URL of the incoming tune
	 * @param[in] contentTypeString - content-type string of the incoming tune (e.g. "LINEAR_TV")
	 * @param[in] seek_pos           - seek position that is set of the incoming tune (e.g. "LINEAR_TV")
	 * @return bool  true if SetEarlyAbortRequestFlag(true) has been called and the incoming
	 *               tune type supports early abort
	 */
	bool IsAsyncTuneAbortRequired(const char* manifestUrl, const char* contentTypeString, const double seek_pos);
	/**
	 * @fn TeardownStream
	 * @brief Terminate the stream
	 *
	 * @param[in] newTune - true if operation is a new tune
	 * @param[in] disableDownloads - true if downloads need to be disabled
	 * @return void
	 */
	void TeardownStream( bool newTune, bool disableDownloads = false );

	/**
	 * @fn SendMessageOverPipe
	 * @brief Send messages to Receiver over PIPE
	 *
	 * @param[in] str - Pointer to the message
	 * @param[in] nToWrite - Number of bytes in the message
	 * @return void
	 */
	void SendMessageOverPipe(const char *str,int nToWrite);

	/**
	 *   @fn GetLangCodePreference
	 *   @brief Get Language preference from aamp.cfg.
	 *   @return enum type
	 */
	LangCodePreference GetLangCodePreference() const;

	/**
	 * @fn SetupPipeSession
	 * @brief Establish PIPE session with Receiver
	 *
	 * @return Success/Failure
	 */
	bool SetupPipeSession();

	/**
	 * @fn ClosePipeSession
	 * @brief Close PIPE session with Receiver
	 *
	 * @return void
	 */
	void ClosePipeSession();

	/**
	 * @fn SendMessage2Receiver
	 * @brief Send message to receiver over PIPE
	 *
	 * @param[in] type - Message type
	 * @param[in] data - Message data
	 * @return void
	 */
	void SendMessage2Receiver(AAMP2ReceiverMsgType type, const char *data);

	/**
	 * @fn PausePipeline
	 * @brief To change the the stream sink pipeline to pause/play
	 *
	 * @param[in] pause - true for pause and false for play
	 * @param[in] forceStopPreBuffering - true for disabling buffer-in-progress
	 * @return true on success
	 */
	bool PausePipeline(bool pause, bool forceStopPreBuffering);

	/**
	 * @fn SetBufferingState
	 * @brief Convenience API to toggle buffering state and handle pipeline pause/resume and events.
	 *        When buffering is true, sends buffer start event and pauses pipeline if not already paused.
	 *        When buffering is false, resumes pipeline if paused, updates subtitle timestamp, and sends buffer end event.
	 * @param[in] buffering - true to indicate buffering (underflow start), false to indicate buffering ended.
	 * @return void
	 */
	void SetBufferingState(bool buffering);

	/**
	 * @brief Convert media file type to profiler bucket type
	 * @param[in] mediaType - Media filetype
	 * @return Profiler bucket type
	 */
	ProfilerBucketType mediaType2Bucket(AampMediaType mediaType);

	/**
	 * @brief To set the vod-tune-event according to the player
	 *
	 * @param[in] tuneEventType
	 * @return void
	 */
	void SetTuneEventConfig( TunedEventConfig tuneEventType);

	/**
	 * @brief Get the value of tune event config
	 *
	 * @param[in] isLive - true for live, false for VOD
	 * @return current tune event config
	 */
	TunedEventConfig GetTuneEventConfig(bool isLive);

	/**
	 * @fn UpdatePreferredAudioList
	 * @brief to update the preferredaudio codec, rendition and languages  list
	 */
	void UpdatePreferredAudioList();

	/**
	 * @fn EnableMediaDownloads
	 * @brief Enable download activity for individual mediaType
	 *
	 * @param[in] AampMediaType - playlist type
	 * @return void
	 */
	void EnableMediaDownloads(AampMediaType type);

	/**
	 * @fn DisableMediaDownloads
	 * @brief Disable download activity for individual mediaType
	 *
	 * @param[in] AampMediaType - playlist type
	 * @return void
	 */
	void DisableMediaDownloads(AampMediaType type);

	/**
	 * @fn EnableAllMediaDownloads
	 * @brief Enable Download activity for all mediatypes
	 *
	 * @return void
	 */
	void EnableAllMediaDownloads();

	/**
	 * @fn ReplaceKeyIDPsshData
	 * @brief Replace KeyID from PsshData
	 * @param initialization data input
	 * @param initialization data input size
	 * @param [out] output data size
	 * @retval Output data pointer
	 */
	unsigned char* ReplaceKeyIDPsshData(const unsigned char *InputData, const size_t InputDataLength,  size_t & OutputDataLength);

	/**
	 * @fn UpdateBufferBasedOnLiveOffset - to modify Min/Max buffer based on liveoffset value
	 * @brief Modify maxbuffer and minbuffer based on liveoffset
	 *
	 * @return void
	 */
	void UpdateBufferBasedOnLiveOffset();

	/**
	 * @fn GetCustomHeaders - get CUrl headers for a media type request
	 *
	 * Free the returned list of CUrl headers using curl_slist_free_all.
	 *
	 * @param[in] mediaType Media type
	 * @return list of CUrl headers
	 */
	struct curl_slist* GetCustomHeaders(AampMediaType mediaType);

	/**
	 * @fn SetDiscontinuityParam - to mark the discontinuity and save the details
	 * @brief to mark the discontinuity switch and save the Parameters
	 * @return void
	 */
	void SetDiscontinuityParam();

	/**
	 * @fn SetLatencyParam - to mark the latency details
	 * @brief to mark the latency Parameters
	 * @param latency - latency value
	 * @param buffer - buffer
	 * @param playbackRate - playback Rate
	 * @param bw - bandwidth
	 * @return void
	 */
	void SetLatencyParam(double latency, double buffer, double playbackRate, double bw);

	/**
	 * @brief Set the PRT-derived clock offset used in live latency calculation
	 * @param offsetMs offset in milliseconds
	 */
	void SetPRTClockOffsetMs(long offsetMs) { mEncoderDelay = offsetMs; }

	/**
	 * @fn SetLLDLowBufferParam - to mark the lld low buff details
	 * @brief to mark the lld low buffer info
	 * @param latency - latency value
	 * @param buff - buffer
	 * @param rate - playback rate
	 * @param bw - bandwidth
	 * @param buffLowCount - Low buffer hit count
	 * @return void
	 */
	void SetLLDLowBufferParam(double latency, double buff, double rate, double bw, double buffLowCount);

	/**
	 * @fn GetTSBStore - Get the TSB Store Object
	 * @brief Get the singleton object of the TSB Store
	 * @param config - TSB config
	 * @param logger -  Logger function
	 * @param level - Log Level
	 * @return TSB::Store pointer
	 */
	std::shared_ptr<TSB::Store> GetTSBStore(const TSB::Store::Config& config, TSB::LogFunction logger, TSB::LogLevel level);

	/**
	 * @brief Get if pipeline reconfigure required for elementary stream type change status (from stream abstraction)
	 * @return true if audio codec has changed
	 */
	bool ReconfigureForElementaryStreamUpdate();

	/**
	 * @brief Get if an explicit StreamSink Flush() is guaranteed to follow a discontinuity (from stream abstraction)
	 * @return true if StreamSink::Flush() will be called explicitly for the pending discontinuity
	 */
	bool WillFlushOnDiscontinuity();

	/**
	* @brief Function pointer passed as argument to AampMPDDownloader class. This function is invoked to read the preprocessed manifest provided by application.
	*  Also it generate error event if preprocessed manifest is not available.
	*
	* @return modified manifest data
	*/
	std::pair<std::string,int> SendManifestPreProcessEvent();

	/**
	 * @brief This function is invoked by application with the available preprocessed manifest information
	 * This function is invoked continuously when ever there is an update in manifest
	 */
	void updateManifest(const char *manifestData);

	bool mDiscontinuityFound;
	int mTelemetryInterval;

	std::recursive_mutex mLock;
	std::recursive_mutex mParallelPlaylistFetchLock; 	/**< mutex lock for parallel fetch */

	class StreamAbstractionAAMP *mpStreamAbstractionAAMP; /**< HLS or MPD collector */
	class CDAIObject *mCdaiObject;      		/**< Client Side DAI Object */

	/** Pre-tune VOD ad-break registrations buffered before mCdaiObject is created */
	struct PendingVodAdBreak
	{
		std::string breakId;
		double      insertionPointSec;
		double      breakDurationSec;
		std::string breakType;
	};
	std::vector<PendingVodAdBreak> mPendingVodAdBreaks; /**< Breaks queued before mCdaiObject exists */

	/** Pre-tune SetAlternateContents calls buffered before mCdaiObject is created */
	struct PendingAlternateContents
	{
		std::string adBreakId;
		std::string adId;
		std::string url;
	};
	std::vector<PendingAlternateContents> mPendingAlternateContents; /**< SetAlternateContents calls queued before mCdaiObject exists */

	std::queue<AAMPEventPtr> mAdEventsQ;   		/**< A Queue of Ad events */
	std::mutex mAdEventQMtx;            		/**< Add events' queue protector */
	bool mInitSuccess;				/**< TODO: Need to replace with player state */
	StreamOutputFormat mVideoFormat;
	StreamOutputFormat mAudioFormat;
	StreamOutputFormat mPreviousAudioType; 		/**< Previous selected audio output format */
	StreamOutputFormat mSubtitleFormat{FORMAT_UNKNOWN};
	std::condition_variable_any mDownloadsDisabled;
	bool mDownloadsEnabled;
	std::map<AampMediaType, bool> mMediaDownloadsEnabled; /* Used to enable/Disable individual mediaType downloads */
	std::array<std::atomic<bool>, AAMP_TRACK_COUNT> mTrackEncrypted{false, false, false};
	ABRManager mhAbrManager;                 /**< Pointer to Hybrid abr manager*/
	ProfileEventAAMP profiler;
	bool licenceFromManifest;

	CURL *curl[eCURLINSTANCE_MAX];
	eCurlHostMapStruct *curlhost[eCURLINSTANCE_MAX];
	CURLSH* mCurlShared;

	// To store Set Cookie: headers and X-Reason headers in HTTP Response
	httpRespHeaderData httpRespHeaders[eCURLINSTANCE_MAX];
	//std::string cookieHeaders[MAX_CURL_INSTANCE_COUNT]; //To store Set-Cookie: headers in HTTP response
	std::atomic<bool> initialManifestFetchInProgress;	/**< flag indicating that the initial manifest download is in progress during stream abstraction Init() for a tune type that allows early abort */
	std::string  mManifestUrl;
	std::string mTunedManifestUrl;
	std::string mTsbSessionRequestUrl;
	std::string mSchemeIdUriDai;
	std::string mMPDStichRefreshUrl;
	std::string mProvidedManifestFile;              // provided manifest data
	MPDStichOptions	mMPDStichOption;
	AampURLInfoStruct mOrigManifestUrl;					/**< Original Manifest URl */

	bool isPreferredDRMConfigured;
	bool mIsWVKIDWorkaround;            			/**< Widevine KID workaround flag */
	int mPreCacheDnldTimeWindow;				/**< Stores PreCaching timewindow */
	bool mbDownloadsBlocked;
	bool streamerIsActive;
	bool mFogTSBEnabled;
	bool mIscDVR;
	double mLiveOffset;
	double mLiveOffsetDrift;               /**< allowed drift value from live offset configured **/
	int mNetworkTimeoutMs;
	int mManifestTimeoutMs;
	int mPlaylistTimeoutMs;
	bool mAsyncTuneEnabled;
	std::atomic<bool> mAsyncTaskAbortEnabled;
	/// Set true once this player's downloads are flushed into the network-persona
	/// fitter during Stop(), so a concurrently stopping sibling does not finalize
	/// the shared aggregate before this player's records arrive.
	std::atomic<bool> mNetPersonaFlushComplete{false};
	std::string mTsbType;
	int mTsbDepthMs;
	int mDownloadDelay;
	long long mThumbnailLastProgramDateTime;
	std::vector<TileInfo> mLastSleThumbnailInfo;
	/**
	 * @brief A readonly, validatable position value.
	 */
	template<typename TPOSITION> class PositionInfo
	{
		private:
		TPOSITION mPosition;
		long long mUpdateTime;
		double mSeekPosSeconds; //copy of seek_pos_seconds
		bool mIsPopulated;  //true if data is real, false if default values

		public:
		PositionInfo():mPosition(-1.0), mUpdateTime(0), mSeekPosSeconds(-1), mIsPopulated(false){}
		PositionInfo(TPOSITION Pos, double SeekPosSeconds):mPosition(Pos), mUpdateTime(aamp_GetCurrentTimeMS()), mSeekPosSeconds(SeekPosSeconds), mIsPopulated(true){}

		/**
		 * @brief The stored position value, may be invalid, check using isPositionValid()
		 */
		TPOSITION getPosition() const {return mPosition;}

		/**
		 * @brief The timestamp at which the position in this object was updated (0 by default)
		 */
		long long getUpdateTime() const {return mUpdateTime;};

		/**
		 * @brief For objects containing real data (check using isPopulated()) this
		 * returns the number of milliseconds since the object was created
		 */
		int getTimeSinceUpdateMs() const
		{
			return (int)(aamp_GetCurrentTimeMS() - getUpdateTime());
		}

		/**
		 * @brief seek_pos_seconds value supplied when this object was created (-1 default)
		 */
		double getSeekPositionSec() const {return mSeekPosSeconds;}

		/**
		 * @brief false if the object contains default data
		 */
		bool isPopulated() const {return mIsPopulated;}

		/**
		 * @brief Returns true if the value returned by Position() is valid
		 */
		bool isPositionValid(const double LatestSeekPosSeconds) const
		{
			constexpr double SEEK_POS_SECONDS_TOLERANCE = 0.01;
			return (
				isPopulated() &&
				((std::abs(getSeekPositionSec() - LatestSeekPosSeconds)<SEEK_POS_SECONDS_TOLERANCE)) &&
				(0.0<=getPosition())
			);
		}
	};

	/**
	 * @brief A standard way of storing positions with associated data for validation purposes
	 */
	template<typename TPOSITIONCACHE> class PositionCache
	{
		PositionInfo<TPOSITIONCACHE> mInfo;
		std::mutex mMutex;

		public:
		PositionCache():mInfo(), mMutex(){}

		/**
		 * @brief Update the stored position information
		 */
		void Update(TPOSITIONCACHE Pos, double SeekPosSeconds)
		{
			std::lock_guard<std::mutex>lock(mMutex);
			mInfo = PositionInfo<TPOSITIONCACHE>{Pos, SeekPosSeconds};
		}

		/**
		 * @brief Retrieve the stored position information
		 */
		PositionInfo<TPOSITIONCACHE> GetInfo()
		{
			std::lock_guard<std::mutex>lock(mMutex);
			return mInfo;
		}

		/**
		 * @brief Explicitly set the cache to an invalid state
		 */
		void Invalidate()
		{
			std::lock_guard<std::mutex>lock(mMutex);
			mInfo = PositionInfo<TPOSITIONCACHE>{};
		}
	};
	PositionCache<long long> mPrevPositionMilliseconds;
	std::mutex mGetPositionMillisecondsMutexHard;	//limit (with lock()) access to GetPositionMilliseconds(), & mGetPositionMillisecondsMutexSoft
	std::mutex mGetPositionMillisecondsMutexSoft;   //detect (with trylock()) where mGetPositionMillisecondsMutexHard would have deadlocked if it was the sole mutex
	volatile std::atomic <long long> mPausePositionMilliseconds;	/**< Requested pause position, can be 0 or more, or AAMP_PAUSE_POSITION_INVALID_POSITION */
	MediaFormat mMediaFormat;
	double seek_pos_seconds; 				/**< indicates the playback position at which most recent playback activity began */
	float rate; 						/**< most recent (non-zero) play rate for non-paused content */
	float playerrate;
	bool mSetPlayerRateAfterFirstframe;
	std::atomic<bool> mSinkPaused; 			/**< true if pipeline is paused - atomic for thread safety */
	bool mbNewSegmentEvtSent[AAMP_TRACK_COUNT];

	char mLanguageList[MAX_LANGUAGE_COUNT][MAX_LANGUAGE_TAG_LENGTH]; /**< list of languages in stream */
	int mCurrentLanguageIndex; 				/**< Index of current selected lang in mLanguageList, this is used for VideoStat event data collection */
	int  mMaxLanguageCount;
	std::string preferredLanguagesString;   		/**< unparsed string with preferred languages in format "lang1,lang2,.." */
	std::vector<std::string> preferredLanguagesList; 	/**< list of preferred languages from most-preferred to the least */
	std::string preferredRenditionString; 			/**< unparsed string with preferred renditions in format "rendition1,rendition2,.." */
	std::vector<std::string> preferredRenditionList;	/**< list of preferred rendition from most-preferred to the least */
	std::string preferredLabelsString; 			/**< unparsed string with preferred labels in format "lang1,lang2,.." */
	std::vector<std::string> preferredLabelList;	 	/**< list of preferred labels from most-preferred to the least */
	std::string preferredTypeString; 			/**< unparsed string with preferred accessibility type */
	std::string preferredCodecString; 			/**< unparsed string with preferred codecs in format "codec1,codec2,.." */
	std::vector<std::string> preferredCodecList;            /**<String array to store codec preference */
	std::string preferredNameString;			/**< unparsed string with preferred name of track */
	std::string preferredTextNameString; 		/**< unparsed string with preferred name of text track */
	std::string preferredTextLanguagesString; 		/**< unparsed string with preferred languages in format "lang1,lang2,.." */
	std::vector<std::string> preferredTextLanguagesList;	/**< list of preferred text languages from most-preferred to the least*/
	std::string preferredTextRenditionString; 		/**< String value for rendition */
	std::string preferredTextTypeString; 			/**< String value for text type */
	std::string preferredTextLabelString; 			/**< String value for label */
	std::string preferredTextSubTypeString; 		/**< String value for sub-type  (i.e. "SUBTITLES" or "CLOSED-CAPTIONS") */
	std::string preferredInstreamIdString;			/**< String value for instreamId */
	std::vector<struct DynamicDrmInfo> vDynamicDrmData;
	Accessibility  preferredTextAccessibilityNode; 		/**< Preferred Accessibility Node for Text */
	Accessibility  preferredAudioAccessibilityNode; 	/**< Preferred Accessibility Node for Audio  */
	AudioTrackTuple mAudioTuple;				/**< Deprecated **/
	VideoZoomMode zoom_mode;
	std::atomic<bool> video_muted; /**< true if video plane is logically muted */
	std::atomic<bool> subtitles_muted; /**< true if subtitle plane is logically muted */
	std::atomic<bool> mCCStatusSetByApp{false}; /**< true once an AAMP CC/subtitle API has been called,
												 * false while app talks to CCManager directly.
												 * Once set to true, this flag is never reset to false. */
	std::atomic<bool> mInVodStitchedAd{false}; /**< true while the playhead is in a VOD stitched ad; refreshed on each progress tick */
	int audio_volume;
	std::vector<std::string> subscribedTags;
	std::vector<TimedMetadata> timedMetadata;
	std::vector<TimedMetadata> timedMetadataNew;
	std::vector<ContentGapInfo> contentGaps;
	std::vector<std::string> manifestHeadersNeeded;
	std::vector<BitsPerSecond>bitrateList;
	std::map<std::string, std::string> httpHeaderResponses;
	bool mIsIframeTrackPresent;				/**< flag to check iframe track availability*/

	bool IsTuneTypeNew; 					/**< Flag for the eTUNETYPE_NEW_NORMAL */
	std::condition_variable waitforplaystart;    			/**< Signaled after playback starts */
	std::mutex mMutexPlaystart;			/**< Mutex associated with playstart */
	bool mPlayStartSignalled{false};		/**< Predicate for waitforplaystart; set on first frame or Stop, reset by SetPreCacheDownloadList. Access only while holding mMutexPlaystart */
	long long trickStartUTCMS;
	double durationSeconds;
	double culledSeconds;
	double culledOffset;
        double mProgramDateTime;
	std::vector<PeriodInfo> mMPDPeriodsInfo;
	float maxRefreshPlaylistIntervalSecs;
	std::shared_ptr<EventListener> mEventListener;
	long long prevFirstPeriodStartTime;

	//updated by MonitorProgress() and used by PlayerInstanceAAMP::SetRateInternal() to update seek_pos_seconds
	PositionCache<double> mNewSeekInfo;

	long long mAdPrevProgressTime;
	uint32_t mAdCurOffset;					/**< Start position in percentage */
	uint32_t mAdDuration;
	uint64_t mAdAbsoluteStartTime;			/**< Start time of Ad */
	std::string mAdProgressId;
	bool discardEnteringLiveEvt;
	bool mIsRetuneInProgress;
	std::condition_variable_any mCondDiscontinuity;
	guint mDiscontinuityTuneOperationId;
	bool mIsVSS;       					/**< Indicates if stream is VSS, updated during Tune */
	long curlDLTimeout[eCURLINSTANCE_MAX]; 			/**< To store download timeout of each curl instance*/
	std::string mSubLanguage;
	std::vector<std::string> preferredSubtitleLanguageVctr;	/**< list of preferred text languages from most-preferred to the least*/
	bool mPlayerPreBuffered;	     			/**< Player changed from BG to FG */
	int mPlayerId;
	int mDrmDecryptFailCount;				/**< Sets retry count for DRM decryption failure */

	int mCurrentAudioTrackId;				/**< Current audio  track id read from trak box of init fragment */
	int mCurrentVideoTrackId;				/**< Current video track id read from trak box of init fragment */
	bool mIsTrackIdMismatch;				/**< Indicate track_id mismatch in the trak box between periods */

	bool mIsDefaultOffset; 					/**< Playback offset is not specified and we are using the default value/behavior */
	bool mIsOffsetNegativeOne;                     /**< Set to true when offset=-1 is passed from application to play IVOD/CDVR content from live edge */
	bool mEncryptedPeriodFound;				/**< Will be set if an encrypted pipeline is found while pipeline is clear*/
	bool mPipelineIsClear;					/**< To keep the status of pipeline (whether configured for clear or not)*/

	std::vector <attrNameData> aesCtrAttrDataList; 		/**< Queue to hold the values of DRM data parsed from manifest */
	std::mutex drmParserMutex; 			/**< Mutex to lock DRM parsing logic */
	bool fragmentCdmEncrypted; 				/**< Indicates CDM protection added in fragments **/
	std::thread mPreCachePlaylistThreadId;
	bool mbPlayEnabled;					/**< Send buffer to pipeline or just cache them */
	std::thread createDRMSessionThreadID; 			/**< thread ID for DRM session creation */
	AampDRMLicenseManager *mDRMLicenseManager;
	int mPlaylistFetchFailError;				/**< To store HTTP error code when playlist download fails */
	bool mAudioDecoderStreamSync; 				/**<  Flag to set or clear 'stream_sync_mode' property
	                                				in gst brcmaudiodecoder, default: True */
	std::string mSessionToken; 				/**< Field to set session token for player */
	bool midFragmentSeekCache;    				/**< To find if cache is updated when seeked to mid fragment boundary */
	bool mAutoResumeTaskPending;

	std::string mTsbRecordingId; 				/**< Recording ID of current TSB */
	int mthumbIndexValue;

	PausedBehavior mPausedBehavior;				/**< Player paused state behavior for linear */
	bool mJumpToLiveFromPause;				/**< Flag used to jump to live position from paused position */
	bool mSeekFromPausedState; 				/**< Flag used to seek to live/culled position from SetRate() */
	int mDisplayWidth; 					/**< Display resolution width */
	int mDisplayHeight; 					/**< Display resolution height */
	bool mProfileCappedStatus; 				/**< Profile capped status by resolution or bitrate */
	double mProgressReportOffset; 				/**< Offset time for progress reporting */
	double mProgressReportAvailabilityOffset; 	/**< Offset time for progress reporting from availability start */
	double mAbsoluteEndPosition; 				/**< Live Edge position for absolute reporting */
	AampConfig *mConfig;

	bool mbUsingExternalPlayer; 				/**<Playback using external players eg:OTA, HDMIIN,Composite*/

    bool mbDetached;					/**< Flag to denote setRate call if that called after detach */
	bool mbSeeked; 						/**< Flag to indicate play after seek */

	double mNextPeriodDuration; 				/**< Keep Next Period duration  */
	double mNextPeriodStartTime; 				/**< Keep Next Period Start Time  */
	double mNextPeriodScaledPtoStartTime; 			/**< Keep Next Period Start Time as per PTO  */

	bool mIsEventStreamFound;				/**< Flag to indicate event stream entry in any of period */

	bool mIsFakeTune;

	double mOffsetFromTunetimeForSAPWorkaround; 		/**< current playback position in epoch */
	bool mLanguageChangeInProgress;
	bool mAampTsbLanguageChangeInProgress;     /**< set during AAMP TSB language change */
	int mSupportedTLSVersion;    				/**< ssl/TLS default version */
	std::string mFailureReason;   				/**< String to hold the tune failure reason  */
	long long mTimedMetadataStartTime;			/**< Start time to report TimedMetadata   */
	long long mTimedMetadataDuration;
	bool playerStartedWithTrickPlay; 			/**< To indicate player switch happened in trickplay rate */
	bool userProfileStatus; 				/**< Select profile based on user list*/
	bool mApplyCachedVideoMute;				/**< To apply video mute() operations if it has been cached due to tune in progress */
	std::atomic_bool mApplyCachedCCStatus;				/**< To apply cached subtitle/CC operations if cached due to tune in progress */
	std::vector<uint8_t> mcurrent_keyIdArray;		/**< Current KeyID for DRM license */
	DynamicDrmInfo mDynamicDrmDefaultconfig;		/**< Init drmConfig stored as default config */
	std::vector<std::string> mDynamicDrmCache;
	std::recursive_mutex mDynamicDrmUpdateLock;
	std::condition_variable_any mWaitForDynamicDRMToUpdate;
	bool mAudioComponentCount;
	bool mVideoComponentCount;
	bool mAudioOnlyPb;
	double mSubtitleDelta;
	double mAudioDelta;					/** To indicate audio playlist delta */
	bool mVideoOnlyPb;					/**< To indicate Video Only Playback */
	int mCurrentAudioTrackIndex;				/**< Keep current selected audio track index */
	int mCurrentTextTrackIndex;				/**< Keep current selected text track index*/
	double mLLActualOffset;				/**< Actual Offset After Seeking in LL Mode*/
	bool mIsStream4K;                  /**< Identify whether live playing stream is 4K or not; reset on every retune*/
	bool mIsInbandCC;                   /** Indicate inband cc or out of band cc is selected*/
	std::string mFogDownloadFailReason; /** Identify Fog Manifest Download Failure Reason*/
	int mBufferFor4kRampup; 		    /** Max Buffer for rampup used for 4k stream */
	int mBufferFor4kRampdown; 	    /** Min Buffer for rampdown used for 4k Stream */
	bool mIsLoggingNeeded;               /** Enable/disable logging for LLD based on buffer */
	double mLiveEdgeDeltaFromCurrentTime;	/**< The delta between Live edge and current time (calculated at tune time after processing the manifest) */
	double mTrickModePositionEOS;			/**< Position at which EOS will be raised during trick mode playback */
	AampCMCDCollector *mCMCDCollector;

	std::string seiTimecode; /**< SEI Timestamp information from Westeros */

	static bool mSubtecCCEnabled;	/**< To identify SUBTEC_CC is enabled or not */
	// ID3 metadata
	aamp::id3_metadata::MetadataCache mId3MetadataCache; /**< Metadata cache object for the JS event */

	bool mIsFlushFdsInCurlStore;	/**< Mark to clear curl store instance in case of playback stopped due to download Error */
	bool mIsFlushOperationInProgress;		/**< Flag to indicate pipeline flush operation is going on */
	std::atomic<bool> mSetRateActive;
	std::mutex mSetRateActiveMutex;

	/**
	 * @fn ProcessID3Metadata
	 * @brief Process the ID3 metadata from segment
	 *
	 * @param[in] segment - fragment buffer (read-only; parsed but not modified)
	 * @param[in] type - AampMediaType
	 * @param[in] timestampOffset - optional timestamp offset
	 */
	void ProcessID3Metadata(const std::vector<uint8_t>& segment, AampMediaType type, uint64_t timestampOffset = 0);

	/**
	 * @fn ReportID3Metadata
	 * @brief Report ID3 metadata events
	 *
	 * @param[in] mediaType - Media type
	 * @param[in] ptr - ID3 metadata pointer
	 * @param[in] len - Metadata length
	 * @param[in] schemeIdURI - schemeID URI
	 * @param[in] id3Value - value from id3 metadata
	 * @param[in] presTime - presentationTime
	 * @param[in] id3ID - id from id3 metadata
	 * @param[in] eventDur - event duration
	 * @param[in] tScale - timeScale
	 * @param[in] tStampOffset - timestampOffset
	 * @return void
	 */
	void ReportID3Metadata(AampMediaType mediaType, const uint8_t* ptr, size_t len,
		const char* schemeIdURI = NULL, const char* id3Value = NULL, uint64_t presTime = 0,
		uint32_t id3ID = 0, uint32_t eventDur = 0, uint32_t tScale = 0, uint64_t tStampOffset = 0);

	/**
	 * @fn ReportID3Metadata
	 *
	 * @param[in] mediaType - Media type
	 * @param[in] data - Vector containing the metadata
	 * @param[in] schemeIdURI - schemeID URI
	 * @param[in] id3Value - value from id3 metadata
	 * @param[in] presTime - presentationTime
	 * @param[in] id3ID - id from id3 metadata
	 * @param[in] eventDur - event duration
	 * @param[in] tScale - timeScale
	 * @param[in] tStampOffset - timestampOffset
	 * @return void
	 */
	void ReportID3Metadata(AampMediaType mediaType, std::vector<uint8_t> data,
		const char* schemeIdURI = NULL, const char* id3Value = NULL, uint64_t presTime = 0,
		uint32_t id3ID = 0, uint32_t eventDur = 0, uint32_t tScale = 0, uint64_t tStampOffset = 0);

    /**
     * @brief Verifies the ID3 packet content and prepares the data for the JS event
     *
     * @param mediaType - Media type
     * @param[in] ptr - ID3 metadata pointer
     * @param[in] len - Metadata packet length
     * @param info - Stream current data
     */
    void ID3MetadataHandler(AampMediaType mediaType, const uint8_t* ptr, size_t len, const SegmentInfo_t & info, const char * scheme_uri);

	/**
	 * @fn CurlInit
	 * @brief Curl initialization function
	 *
	 * @param[in] startIdx - Start index of the curl instance
	 * @param[in] instanceCount - Instance count
	 * @param[in] proxyName - proxy to be applied for curl connection
	 * @return void
	 */
	void CurlInit(AampCurlInstance startIdx, unsigned int instanceCount=1, std::string proxyName="");

	/**
	 *   @fn SetTunedManifestUrl
	 *   @brief Sets Recorded URL from Manifest received form XRE
	 *   @param[in] isrecordedUrl - flag to check for recordedurl in Manifest
	 */
	void SetTunedManifestUrl(bool isrecordedUrl = false);

	/**
	 *   @fn GetTunedManifestUrl
	 *   @brief Gets Recorded URL from Manifest received form XRE.
	 *   @param[out] manifestUrl - for VOD and recordedUrl for FOG enabled
	 */
	const char *GetTunedManifestUrl();

	/**
	 * @fn SetCurlTimeout
	 * @brief Set curl timeout(CURLOPT_TIMEOUT)
	 *
	 * @param[in] timeoutMs - maximum time  in milliseconds curl request is allowed to take
	 * @param[in] instance - index of curl instance to which timeout to be set
	 * @return true if timeout changed, else false
	 */
	bool SetCurlTimeout(long timeoutMs, AampCurlInstance instance);

	/**
	 * @brief Set manifest curl timeout
	 *
	 * @param[in] timeout - Timeout value in ms
	 * @return void
	 */
	void SetManifestCurlTimeout(long timeout);

	/**
	 * @fn StoreLanguageList
	 * @brief Storing audio language list
	 *
	 * @param[in] langlist - Vector of languages
	 * @return void
	 */
	void StoreLanguageList(const std::set<std::string> &langlist);

	/**
	 * @fn IsAudioLanguageSupported
	 * @brief Checking whether audio language supported
	 *
	 * @param[in] checkLanguage - Language to be checked
	 * @return True or False
	 */
	bool IsAudioLanguageSupported (const char *checkLanguage);
	/**
	 * @fn LicenseRenewal
	 *
	 * @param[in] drmHelper - Current drm helper
	 * @param[in] userData - DrmSession data
	 * @return void
	 */
	void LicenseRenewal(DrmHelperPtr drmHelper,void* userData) final;
	/**
	 * @brief Handle an unusable DRM session reported by middleware.
	 *
	 * @param[in] session Session that reported the error.
	 * @param[in] message Error details supplied by middleware.
	 */
	void DrmSessionError(DrmSession* session, const std::string& message) final;
	/**
	 * @fn CurlTerm
	 * @brief Terminate curl contexts
	 *
	 * @param[in] startIdx - First index
	 * @param[in] instanceCount - Instance count
	 * @return void
	 */
	void CurlTerm(AampCurlInstance startIdx, unsigned int instanceCount=1);

	/**
	 * @fn GetPlaylistCurlInstance
	 * Considers parallel download to decide the curl instance
	 * @return AampCurlInstance - curl instance for download
	 * @param[in] AampMediaType  - type of playlist
	 * @param[in] IsInitDnld - Init or Refresh download
	 */
	AampCurlInstance GetPlaylistCurlInstance(AampMediaType type, bool IsInitDnld=true);

	/**
	 * @fn GetFile
	 *
	 * @brief Download a file from the CDN and store it in memory.
	 *
	 * @param[in]  remoteUrl           URL of the media resource to download.
	 * @param[in]  mediaType           Media type being downloaded.
	 * @param[out] buffer              Buffer that receives the downloaded bytes
	 *                                 on success.
	 * @param[out] effectiveUrl        Final URL after any HTTP redirects.
	 * @param[out] http_error          Reference that receives the HTTP response
	 *                                 code on return.
	 * @param[out] downloadTime        Optional pointer that receives the total
	 *                                 download time in seconds; may be NULL.
	 * @param[in]  range               Optional HTTP byte-range string; pass
	 *                                 NULL to request the full object.
	 * @param[in]  curlInstance        Curl instance index to use.
	 * @param[in]  resetBuffer         When true the output buffer is cleared
	 *                                 before the download begins.
	 * @param[in]  bitrate             Optional pointer that receives the
	 *                                 measured download bitrate; may be NULL.
	 * @param[out] fogError            Optional pointer that receives any FOG
	 *                                 error code; may be NULL.
	 * @param[in]  fragmentDurationS   Duration of the fragment in seconds
	 *                                 (0 if not applicable).
	 * @param[in]  bucketType          Profiling bucket type.
	 * @param[in]  maxInitDownloadTimeMS Max time (ms) to retry init-segment
	 *                                 downloads when AAMP TSB is enabled;
	 *                                 pass 0 otherwise.
	 * @param[in]  synthesizeIframeAbort    When true the CURL transfer is aborted
	 *                                 as soon as the first I-frame payload has
	 *                                 been received (VOD iframe synthesis mode).
	 *                                 The caller must subsequently invoke
	 *                                 IsoBmffHelper::ConvertToKeyFrame() to fix
	 *                                 the MOOF metadata.  Default: false.
	 * @return true on success, false on failure.
	 */
	bool GetFile( std::string remoteUrl, AampMediaType mediaType,
				std::vector<uint8_t> &buffer, std::string& effectiveUrl,
				int& http_error, double *downloadTime = NULL,
				const char *range = NULL, unsigned int curlInstance = 0,
				bool resetBuffer = true, BitsPerSecond *bitrate = NULL,
				int *fogError = NULL, double fragmentDurationS = 0,
				ProfilerBucketType bucketType=PROFILE_BUCKET_TYPE_COUNT,
				int maxInitDownloadTimeMS = 0, bool synthesizeIframeAbort = false);

	/**
	 * @fn CheckSegmentIntegrity
	 * @brief Parse a downloaded segment with a persistent Mp4Demux validator to
	 *        detect structural corruption (any condition reaching Mp4Demux::setParseError).
	 *        Logs every segment at INFO level. On parse failure logs a warning and
	 *        writes the raw bytes to harvestPath (or /tmp if unset).
	 *
	 * @param[in] buffer    Raw segment bytes; read-only, caller retains ownership.
	 * @param[in] mediaType Media type of the segment.
	 * @param[in] remoteUrl CDN URL of the segment, used as the dump filename.
	 */
	void CheckSegmentIntegrity(const std::vector<uint8_t>& buffer,
	                           AampMediaType mediaType,
	                           const std::string& remoteUrl);

	/**
	 * @fn getUUID
	 *
	 * @param[out] string - TraceUUID
	 */
	const std::string & GetTraceUUID() const { return mTraceUUID; }

	/**
	 * @fn SetSessionId
	 * @brief Sets the session id
	 * @param[in] sid - Session ID
	 *
	*/
	void SetSessionId(std::string sid);

	/**
	 * @fn GetSessionId
	 *
	 * @brief Returns the value of the current session id
	 *
	 * @returns The current session ID
	*/
	const std::string & GetSessionId() const
	{
		// AAMPLOG_INFO(" DBG :: Session ID is read.");
		return mSessionId;
	}

	/**
	 * @fn GetOnVideoEndSessionStatData
	 * @brief Download VideoEnd Session statistics from fog
	 *
	 * @return string tsbSessionEnd data from fog
	 *
	 * @param[out] buffer - Pointer to the output buffer
	 */
	void GetOnVideoEndSessionStatData(std::string &data);

	/**
	 * @fn LoadIDX
	 *
 	 * @brief Download an IDX resource and store it in memory.
 	 *
 	 * @param[in]  bucketType   Bucket type used for profiling the download.
 	 * @param[in]  fragmentUrl  URL of the IDX resource to download.
 	 * @param[out] effectiveUrl Final URL after redirects, if any.
 	 * @param[out] idx          Reference to the buffer that receives the
 	 *                          downloaded IDX bytes.
 	 * @param[in]  curlInstance Curl instance index to use for the download.
 	 * @param[in]  range        Optional HTTP byte range to request; pass NULL
 	 *                          to request the full object.
 	 * @param[out] http_code    Reference that receives the HTTP response code.
 	 * @param[out] downloadTime Optional pointer that receives the total
 	 *                          download time in seconds; may be NULL.
 	 * @param[in]  mediaType    Media type associated with the IDX resource.
 	 * @param[out] fogError     Optional pointer that receives any FOG error
 	 *                          code; may be NULL when FOG is not used.
 	 *
	 * @return void
	 */
	void LoadIDX( ProfilerBucketType bucketType, std::string fragmentUrl, std::string& effectiveUrl, std::vector<uint8_t>& idx, unsigned int curlInstance, const char *range, int& http_code, double *downloadTime = NULL, AampMediaType mediaType = eMEDIATYPE_MANIFEST, int *fogError = NULL);

	/**
	 * @fn EndOfStreamReached
	 * @brief End of stream reached
	 *
	 * @param[in] mediaType - Media type
	 * @return void
	 */
	void EndOfStreamReached(AampMediaType mediaType);

	/**
	 * @brief Clip ended
	 *
	 * @param[in] mediaType - Media type
	 * @return void
	 */
	void EndTimeReached(AampMediaType mediaType);

	/**
	 * @brief Insert ad content
	 *
	 * @param[in] url - Ad url
	 * @param[in] positionSeconds - Ad start position in seconds
	 * @return void
	 */
	void InsertAd(const char *url, double positionSeconds);

	/**
	 * @fn AddEventListener
	 * @brief Add listener to aamp events
	 *
	 * @param[in] eventType - Event type
	 * @param[in] eventListener - Event handler
	 * @return void
	 */
	void AddEventListener(AAMPEventType eventType, std::shared_ptr<EventListener>& eventListener);

	/**
	 * @fn RemoveEventListener
	 * @brief Deregister event lister, Remove listener to aamp events
	 *
	 * @param[in] eventType - Event type
	 * @param[in] eventListener - Event handler
	 * @return void
	 */
	void RemoveEventListener(AAMPEventType eventType, std::shared_ptr<EventListener>& eventListener);
	/**
	 * @fn IsEventListenerAvailable
	 * @brief IsEventListenerAvailable Check if Event is registered
	 *
	 * @param[in] eventType - Event type
	 * @return void
	 */
	bool IsEventListenerAvailable(AAMPEventType eventType);


	/**
	 * @fn SendErrorEvent
	 * @brief Handles errors and sends events to application if required.
	 * For download failures, use SendDownloadErrorEvent instead.
	 *
	 * @param[in] tuneFailure - Reason of error
	 * @param[in] description - Optional description of error
	 * @return void
	 */
	void SendErrorEvent(AAMPTuneFailure tuneFailure, const char *description = NULL, bool isRetryEnabled = true, int32_t secManagerClassCode = -1, int32_t secManagerReasonCode = -1, int32_t secClientBusinessStatus = -1,const std::string &responseData = "undefined");

	/**
	 * @fn SendDRMMetaData
	 * @brief Send DRM metadata event
	 * @param e DRM metadata event
	 */
	void SendDRMMetaData(DrmMetaDataEventPtr e);

	/**
	 * @fn SendDrmErrorEvent
	 * @brief Handles DRM errors and sends events to application if required.
	 * @param[in] event aamp event struck which holds the error details and error code(http, curl or secclient).
	 * @param[in] isRetryEnabled drm retry enabled
	 */
	void SendDrmErrorEvent(DrmMetaDataEventPtr event, bool isRetryEnabled);

	/**
	 * @fn SendDownloadErrorEvent
	 * @brief Handles download errors and sends events to application if required.
	 *
	 * @param[in] tuneFailure - Reason of error
	 * @param[in] error_code - HTTP error code/ CURLcode
	 * @return void
	 */
	void SendDownloadErrorEvent(AAMPTuneFailure tuneFailure,int error_code);

	/**
	 * @fn SendAnomalyEvent
	 * @brief Sends Anomaly Error/warning messages
	 *
	 * @param[in] type - severity of message
	 * @param[in] format - format string
	 * args [in]  - multiple arguments based on format
	 * @return void
	 */
	void SendAnomalyEvent(AAMPAnomalyMessageType type, const char* format, ...);

	/**
	 * @fn SendMediaWarningEvent
	 * @brief Sends a non-fatal MediaWarningEvent (internal retune, failed
	 * manifest/fragment download, manifest refresh stall)
	 *
	 * @param[in] code        - major warning code, see AAMPMediaWarningCode
	 * @param[in] subCode     - warning sub-code; download failures use HTTP
	 *                          status or CURLcode
	 * @param[in] description - warning description
	 * @return void
	 */
	void SendMediaWarningEvent(AAMPMediaWarningCode code,
							   int subCode,
							   const std::string &description);

	/**
	 * @fn SendBufferChangeEvent
	 *
	 * @param[in] bufferingStarted True if buffering started, false if buffering ended.
	 */
	void SendBufferChangeEvent(bool bufferingStart=false);

	/**
	 * @fn HandleManifestRefreshFailureOnBuffering
	 * @brief Checks whether the buffer ran dry while manifest refresh has been failing for at
	 *        least MANIFEST_REFRESH_FAILURE_GRACE_MS. If so, sends the appropriate error event
	 *        (manifest request failed or invalid manifest) and returns true so the caller can
	 *        skip the normal BufferingChanged event. Shorter outages return false.
	 *        Called when buffering starts and again on each failed refresh while buffering.
	 * @return true if a fatal manifest error event was sent; false otherwise.
	 */
	bool HandleManifestRefreshFailureOnBuffering();

	/**
	 * @fn SendTuneMetricsEvent
	 * @brief Send tune metrics event to registered listeners
	 * @return void
	 */
	void SendTuneMetricsEvent();

	/* Buffer Under flow status flag, under flow Start(buffering stopped) is true and under flow end is false*/
	std::atomic<bool> mBufUnderFlowStatus{false};
	bool GetBufUnderFlowStatus() { return mBufUnderFlowStatus.load(); }
	void SetBufUnderFlowStatus(bool statusFlag) { mBufUnderFlowStatus.store(statusFlag); }
	void ResetBufUnderFlowStatus() { mBufUnderFlowStatus.store(false);}
	/**
	 * @brief Is the pipeline paused, other than for underflow? With AAMP TSB,
	 *        fragments downloaded in this state are written to the TSB only
	 *        and are not injected.
	 */
	bool IsSinkPausedWithoutUnderflow() { return mSinkPaused.load() && !mBufUnderFlowStatus.load(); }
	bool IsLocalAAMPTsbPausedWithoutUnderflow() { return IsLocalAAMPTsb() && IsSinkPausedWithoutUnderflow(); }
	/** Returns the steady-clock timestamp (ms) at which the current buffering episode began,
	 *  or -1 if no episode is in progress. Exposed for unit testing. */
	long long GetBufferingStartTimeMS() const { return mBufferingStartTimeMS.load(); }

	/**
	 * @fn SendEvent
	 * @brief Send event to listeners
	 *
	 * @param[in] eventData - Event data
	 * @param[in] eventMode - Sync/Async/Default mode(decided based on AsyncTuneEnabled/SourceId
	 * @return void
	 */

	void SendEvent(AAMPEventPtr eventData, AAMPEventMode eventMode=AAMP_EVENT_DEFAULT_MODE);

	/**
	 * @fn NotifySpeedChanged
	 * @brief Notify speed change event to listeners
	 *
	 * @param[in] rate - New speed
	 * @param[in] changeState - true if state change to be done, false otherwise (default = true)
	 * @return void
	 */
	void NotifySpeedChanged(float rate, bool changeState = true);

	/**
	 * @fn RejectUnsupportedTrickplayRate
	 * @brief Rejects a trick rate the content does not support, reporting the unchanged current speed
	 *
	 * Normal play, pause and slow motion are not trick play, and progressive content changes rate in the
	 * pipeline. Whether trick play is supported is decided by the stream abstraction (mIsIframeTrackPresent).
	 * A rejection reports the speed the player is still at (0 while paused) without changing state.
	 *
	 * @param[in] requestedRate - Requested rate
	 * @return true if the rate was rejected and must not be applied
	 */
	bool RejectUnsupportedTrickplayRate(float requestedRate);

	/**
	 * @fn NotifyVideoFragmentCached
	 * @brief Called when a video media fragment has been downloaded or read from the TSB and cached for injection
	 * @return void
	 */
	void NotifyVideoFragmentCached();

	/**
	 * @fn NotifyVideoFragmentInjected
	 * @brief Called when a video media fragment has been injected. Sends a deferred speed changed event.
	 * @return void
	 */
	void NotifyVideoFragmentInjected();

	/**
	 * @fn ArmDeferredSpeedChangedEvent
	 * @brief Called before a rate change is applied. For a fast forward/rewind rate change, when
	 *        eAAMPConfig_DeferTrickplaySpeedChangedEvent is set, the speed changed event is then held back
	 *        until the first fragment at the new rate is injected. Otherwise any event still held back for an
	 *        earlier rate change is dropped.
	 *
	 * @param[in] defer - true if the rate change is a candidate for deferral (fast forward/rewind)
	 * @return true if the event of this rate change will be deferred
	 */
	bool ArmDeferredSpeedChangedEvent(bool defer);

	/**
	 * @fn NotifySpeedChangedDeferred
	 * @brief Same as NotifySpeedChanged(), but the speed changed event is held back until the first fragment
	 *        at the new rate is injected, if ArmDeferredSpeedChangedEvent() was called and none has been yet.
	 *
	 * @param[in] rate - New speed
	 * @param[in] changeState - true if state change to be done, false otherwise
	 * @return void
	 */
	void NotifySpeedChangedDeferred(float rate, bool changeState);

	/**
	 * @fn SendDeferredSpeedChangedEventIfExpired
	 * @brief Send a held back speed changed event if it has waited longer than DEFERRED_SPEED_CHANGED_EVENT_TIMEOUT_MS.
	 *        Called on each progress report, so it relies on the sink reporting progress.
	 * @return void
	 */
	void SendDeferredSpeedChangedEventIfExpired();

	/**
	 * @fn SendSpeedChangedEvent
	 * @brief Send AAMP_EVENT_SPEED_CHANGED to listeners, without applying the speed change
	 *
	 * @param[in] rate - New speed
	 * @return void
	 */
	void SendSpeedChangedEvent(float rate);

	/**
	 * @fn StartTrickplayTransitionProfile
	 * @brief Start timing a SetRate() transition; the stage timings are logged once the first frame at the new rate is reported
	 *
	 * @param[in] fromRate - rate before the transition
	 * @param[in] toRate - rate after the transition
	 * @param[in] startMs - time of the SetRate() request
	 * @return void
	 */
	void StartTrickplayTransitionProfile(float fromRate, float toRate, long long startMs);

	/**
	 * @fn MarkTrickplayTransition
	 * @brief Record that a stage of the SetRate() transition in progress has been reached
	 *
	 * @param[in] stage - stage reached
	 * @return void
	 */
	void MarkTrickplayTransition(TrickplayTransitionStage stage);

	/**
	 * @fn ApplySpeedChangeEffects
	 * @brief Sidecar subtitle pause/resume and trickplay bookkeeping done by NotifySpeedChanged() when it changes
	 *        state. Can be used on its own when only the player state transition has to be deferred.
	 *
	 * @param[in] rate - New speed
	 * @return void
	 */
	void ApplySpeedChangeEffects(float rate);

	/**
	 * @fn NotifyBitRateChangeEvent
	 * @brief Notify bit rate change event to listeners
	 *
	 * @param[in] bitrate - New bitrate
	 * @param[in] reason - Bitrate change reason
	 * @param[in] width - Video width
	 * @param[in] height - Video height
 	 * @param[in] framerate - FRAME-RATE from manifest
	 * @param[in] GetBWIndex - Flag to get the bandwidth index
	 * @return void
	 */
	void NotifyBitRateChangeEvent(BitsPerSecond bitrate, BitrateChangeReason reason, int width, int height, double framerate, double position, bool GetBWIndex = false, VideoScanType scantype = eVIDEOSCAN_UNKNOWN, int aspectRatioWidth = 0, int aspectRatioHeight = 0);

	/**
	 * @fn NotifyEOSReached
	 * @brief Process EOS from Sink and notify listeners if required
	 *
	 * @return void
	 */
	void NotifyEOSReached();

	/**
	 * @fn NotifyOnEnteringLive
	 * @brief Notify when entering live point to listeners
	 *
	 * @return void
	 */
	void NotifyOnEnteringLive();

	/**
	 * @brief Notify AAMP that ad reservation is complete for a given reservationId
	 * @param[in] reservationId The reservation identifier
	 */
	void NotifyReservationComplete(const std::string& reservationId);

	/**
	 * @brief Cancel ad reservation
	 * @param[in] cancelAtReservationId The reservation identifier which needs to be cancelled
	 * @return void
	 */
	void CancelReservation(const std::string& cancelAtReservationId);

	/**
	 * @brief Register a VOD ad-break insertion point.
	 * @param[in] breakId           Unique break identifier
	 * @param[in] insertionPointSec Position in VOD timeline in seconds
	 * @param[in] breakDurationSec  Advisory break duration in seconds
	 * @param[in] breakType         "preroll", "midroll", or "postroll"
	 */
	void RegisterVodAdBreak(const std::string &breakId, double insertionPointSec,
	                        double breakDurationSec, const std::string &breakType);

	/**
	 * @brief Cancel a registered VOD ad-break that has not yet started.
	 * @param[in] breakId Break identifier previously passed to RegisterVodAdBreak()
	 */
	void CancelVodAdBreak(const std::string &breakId);

	/**
	 * @fn getLastInjectedPosition
	 * @brief get last injected position from video track
	 *
	 * @return last injected position
	 */
	double getLastInjectedPosition();
	/**
	 * @brief Get persisted profile index
	 *
	 * @return Profile index
	 */
	int  GetPersistedProfileIndex() {return mPersistedProfileIndex;}

	/**
	 * @brief Set persisted profile index
	 *
	 * @param[in] profile - Profile index
	 * @return void
	 */
	void SetPersistedProfileIndex(int profile){mPersistedProfileIndex = profile;}

	/**
	 * @brief Set persisted bandwidth
	 *
	 * @param[in] bandwidth - Bandwidth in bps
	 * @return void
	 */
	void SetPersistedBandwidth(BitsPerSecond bandwidth)
	{
		mhAbrManager.SetInitialBandwidthForProfile(bandwidth, false, 0);
	}

	/**
	 * @brief Get persisted bandwidth
	 *
	 * @return Bandwidth
	 */
	BitsPerSecond GetPersistedBandwidth()
	{
		return mhAbrManager.GetNetworkBandwidth();
	}

	/**
	 * @brief Update ABR persisted bandwidth/time (across tunes) if enabled.
	 *
	 * @param[in] bandwidth - Available bandwidth in bps
	 * @return void
	 */
	void UpdatePersistBandwidth(BitsPerSecond bandwidth);

	/**
	 * @fn UpdateDuration
	 * @brief Update playlist duration
	 *
	 * @param[in] seconds - Duration in seconds
	 * @return void
	 */
	void UpdateDuration(double seconds);

	/**
	 * @fn SetFlushCurlStoreFdToClose
	 *
	 * @param[in] isFlush - true if fds need to be deleted else false
	 * @return void
	 */
	void SetFlushFdsNeededInCurlStore(bool isFlush)
	{
		mIsFlushFdsInCurlStore=isFlush;
	}

	/**
	 * @fn UpdateCullingState
	 * @brief Update playlist culling
	 *
	 * @param[in] culledSeconds - Seconds to be culled
	 * @return void
	 */
	void UpdateCullingState(double culledSeconds);

	/**
	 *   @fn UpdateRefreshPlaylistInterval
	 *   @brief  Update playlist refresh interval
	 *
	 *   @param[in]  maxIntervalSecs - Interval in seconds
	 *   @return void
	 */
	void UpdateRefreshPlaylistInterval(float maxIntervalSecs);

	/**
	*   @fn GetVideoPTS
	*   @return long long - Video PTS
	*/
	long long GetVideoPTS();

	/**
	 *   @fn MonitorProgress
	 *   @brief Monitor playback progress and report position periodically, also take any necessary actions like
	 *          correcting the latency by adjusting rate of playback or
	 *          transitioning from rewind to play when the start of the TSB is reached.
	 *
 	 *   @param[in]  sync - Flag to indicate that event should be synchronous
	 *   @param[in]  beginningOfStream - Flag to indicate if the progress reporting is for the Beginning Of Stream
	 */
	void MonitorProgress(bool sync = true, bool beginningOfStream = false);

	/**
	 *   @fn ReportAdProgress
	 *   @brief Report Ad progress event to listeners
	 *          Sending Ad progress percentage to JSPP
	 *   @param[in]  positionMs - Position value in milliseconds
	 *   @return void
	 */
	void ReportAdProgress(double positionMs = -1);

	/**
	 *   @fn GetDurationMs
	 *   @brief Get asset duration in milliseconds
	 *
	 *   @return Duration in ms.
	 */
	long long GetDurationMs(void);

	/**
	 *   @fn DurationFromStartOfPlaybackMs
	 *   @brief Get asset duration in milliseconds
	 *   For VIDEO TAG Based playback, mainly when
	 *   aamp is used as plugin
	 *
	 *   @return Duration in ms.
	 */
	long long DurationFromStartOfPlaybackMs(void);

	/**
	 *   @fn GetPositionMs
	 *   @brief Get current stream position
	 *
	 *   @return Position in ms.
	 */
	long long GetPositionMs(void);

	/**
	 *   @brief Lock GetPositionMilliseconds() returns true if successful
	 */
	bool LockGetPositionMilliseconds();

	/**
	 *   @brief Unlock GetPositionMilliseconds()
	 */
	void UnlockGetPositionMilliseconds();

	long long GetPositionRelativeToSeekMilliseconds(long long rate, long long trickStartUTCMS);
	long long GetPositionRelativeToSeekMilliseconds(void){return GetPositionRelativeToSeekMilliseconds(rate, trickStartUTCMS);}
	double GetPositionRelativeToSeekSeconds(void){return static_cast<double>(GetPositionRelativeToSeekMilliseconds())/1000.0;}

	/**
	 *   @fn GetPositionMilliseconds
	 *   @brief Get current stream playback position in milliseconds
	 *
	 *   @return Position in ms.
	 */
	long long GetPositionMilliseconds(void);

	/**
	 *   @fn GetPositionSeconds
	 *
	 *   @return Position in seconds.
	 */
	double GetPositionSeconds(void)
	{
		return static_cast<double>(GetPositionMilliseconds())/1000.00;
	}

	/**
	 *   @fn SendStreamCopy
	 *   @brief  API to send audio/video stream into the sink.
	 *
	 *   @param[in]  mediaType - Type of the media.
	 *   @param[in]  buffer - Reference to the buffer vector.
	 *   @param[in]  fpts - Presentation Time Stamp.
	 *   @param[in]  fdts - Decode Time Stamp
	 *   @param[in]  fDuration - Buffer duration.
	 *   @return True if the fragment has been successfully injected into gstreamer pipeline
	 */
	bool SendStreamCopy(AampMediaType mediaType, const std::vector<uint8_t>& buffer, double fpts, double fdts, double fDuration);

	/**
	 *   @fn SendStreamCopy
	 *   @brief  API to send audio/video stream into the sink.
	 *
	 *   @param[in]  mediaType - Type of the media.
	 *   @param[in]  ptr - Pointer to the buffer.
	 *   @param[in]  len - Buffer length.
	 *   @param[in]  fpts - Presentation Time Stamp.
	 *   @param[in]  fdts - Decode Time Stamp
	 *   @param[in]  fDuration - Buffer duration.
	 *   @return True if the fragment has been successfully injected into gstreamer pipeline
	 */
	bool SendStreamCopy(AampMediaType mediaType, const void *ptr, size_t len, double fpts, double fdts, double fDuration);

	/**
	 *   @fn SendStreamTransfer
	 *   @brief  API to send audio/video stream into the sink.
	 *
	 *   @param[in]  mediaType - Type of the media.
	 *   @param[in,out]  buffer - Buffer containing the stream data (moved out and cleared).
	 *   @param[in]  fpts - Presentation Time Stamp.
	 *   @param[in]  fdts - Decode Time Stamp
	 *   @param[in]  fDuration - Buffer duration.
	 *   @param[in]  fragmentPTSoffset - Offset PTS
	 *   @param[in]  initFragment - flag for buffer type (init, data)
	 *   @param[in]  discontinuity - flag for discontinuity
	 *   @return void
	 */
	void SendStreamTransfer(AampMediaType mediaType, std::vector<uint8_t>& buffer, double fpts, double fdts, double fDuration, double fragmentPTSoffset, bool initFragment = false, bool discontinuity = false);

	/**
	 *   @fn SendStreamTransfer
	 *
	 *   @param[in]  mediaType - Type of the media.
	 *   @param[in]  sample - Media sample; ownership is transferred (consumed).
	 *                        Callers must pass via std::move() and must not
	 *                        access the sample after this call returns.
	 *   @param[in]  morePending - True if more samples are available to inject after this one (default: false).
	 *   @return void
	 */
	void SendStreamTransfer(AampMediaType mediaType, AampMediaSample&& sample, bool morePending = false);

	/**
	 * @fn IsLive
	 * @brief Checking if the stream is live or not
	 *
	 * @return True if stream is live, False if not
	 */
	bool IsLive(void);

	/**
         * @fn IsAudioPlayContextCreationSkipped
         * @brief Check if audio playcontext creation skipped for Demuxed HLS file.
         *
         * @return True or False
         */
	bool IsAudioPlayContextCreationSkipped(void);

	/**
	 * @fn IsLiveStream
	 * @brief Check if stream is live
	 *
	 * @return True if first tuned manifest is live, False otherwise
	 */
	bool IsLiveStream(void);

	/**
	 * @fn Stop
	 * @brief Stop playback and release resources.
	 *
	 * @param[in] sendStateChangeEvent - Whether to send state change event (default: true)
	 * @return void
	 */
	void Stop( bool sendStateChangeEvent = true );

	/**
	 * @brief Checking whether TSB enabled or not
	 *
	 * @return True or False
	 */
	bool IsFogTSBSupported() { return mFogTSBEnabled;}

	/**
	 * @brief Checking whether CDVR in progress
	 *
	 * @return True or False
	 */
	bool IsInProgressCDVR() {return (IsLive() && IsCDVRContent());}

	/**
	 * @brief Checking whether fog is giving uninterrupted TSB
	 *
	 * @return True or False
	 */
	bool IsUninterruptedTSB() {return (IsFogTSBSupported() && !IsLive());}

	/**
	 * @brief Checking whether CDVR Stream or not
	 *
	 * @return True or False
	 */
	bool IsCDVRContent() { return (mContentType==ContentType_CDVR || mIscDVR);}
	/**
	 * @brief Checking whether OTA content or not
 	 *
	 * @return True or False
	 */
	bool IsOTAContent() { return (mContentType==ContentType_OTA);}
	/**
	 * @brief Checking whether EAS content or not
	 *
	 * @return True or False
	 */
	bool IsEASContent() { return (mContentType==ContentType_EAS);}

	bool IsIVODContent() { return (mContentType==ContentType_IVOD);}
	/**
	 * @fn ReportTimedMetadata
	 * @brief Report timed metadata Function to send timedMetadata
	 */
	void ReportTimedMetadata(bool init=false);
	/**
	 * @fn ReportTimedMetadata
	 * @brief Report timed metadata Function to send timedMetadata events
	 *
	 * @param[in] timeMS - Time in milliseconds
	 * @param[in] szName - Metadata name
	 * @param[in] szContent - Metadata content
	 * @param[in] nb - ContentSize
	 * @param[in] bSyncCall - Sync /Async Event reporting
	 * @param[in] id - Identifier of the TimedMetadata
	 * @param[in] durationMS - Duration in milliseconds
	 * @return void
	 */
	void ReportTimedMetadata(long long timeMS, const char* szName, const char* szContent, int nb, bool bSyncCall=false,const char* id = "", double durationMS = -1);
	/**
	 * @fn SaveNewTimedMetadata
	 * @brief SaveNewTimedMetadata Function to store Metadata and reporting event one by one after DRM Initialization
	 * @param[in] timeMS - Time in milliseconds
	 * @param[in] szName - Metadata name
	 * @param[in] szContent - Metadata content
	 * @param[in] nb - ContentSize
	 * @param[in] id - Identifier of the TimedMetadata
	 * @param[in] durationMS - Duration in milliseconds
	 * @return void
	 */
	void SaveNewTimedMetadata(long long timeMS, const char* szName, const char* szContent, int nb, const char* id = "", double durationMS = -1);

	const std::vector<TimedMetadata> & GetTimedMetadata( void ) const;

	/**
	 * @fn SaveTimedMetadata
	 * @brief SaveTimedMetadata Function to store Metadata for bulk reporting during Initialization
	 *
	 * @param[in] timeMS - Time in milliseconds
	 * @param[in] szName - Metadata name
	 * @param[in] szContent - Metadata content
	 * @param[in] nb - ContentSize
	 * @param[in] id - Identifier of the TimedMetadata
	 * @param[in] durationMS - Duration in milliseconds
	 * @return void
	 */
	void SaveTimedMetadata(long long timeMS, const char* szName, const char* szContent, int nb, const char* id = "", double durationMS = -1);

	/**
	 * @fn ReportBulkTimedMetadata
	 * @brief Report bulk timedMetadata Function to send bulk timedMetadata in json format
	 *
	 * @return void
	 */
	void ReportBulkTimedMetadata();

	/**
	 * @fn ReportContentGap
	 * @brief Report content gap events
	 *
	 * @param[in] timeMS - Time in milliseconds
	 * @param[in] id - Identifier of the TimedMetadata
	 * @param[in] durationMS - Duration in milliseconds
	 * @return void
	 */
	void ReportContentGap(long long timeMS, std::string id, double durationMS = -1);

	/**
	 * @fn interruptibleMsSleep
	 * @brief Sleep until timeout is reached or interrupted
	 *
	 * @param[in] timeInMs timeout in milliseconds
	 * @return void
	 */
	void interruptibleMsSleep(int timeInMs);

	/**
	 * @brief Check if downloads are enabled
	 *
	 * @return true if downloads are enabled
	 */
	bool DownloadsAreEnabled(void);

	/**
	 * @fn StopDownloads
	 * @brief Stop downloads of all tracks.
	 * Used by aamp internally to manage states
	 * @return void
	 */
	void StopDownloads();

	/**
 	 * @fn ResumeDownloads
 	 * @brief Resume downloads of all tracks.
 	 * Used by aamp internally to manage states
	 *
	 * @return void
	 */
	void ResumeDownloads();

	/**
	 * @fn StopTrackDownloads
	 * @brief Stop downloads for a track.
	 * Called from StreamSink to control flow
	 *
	 * @param[in] type Media type
	 * @return void
	 */
	void StopTrackDownloads(AampMediaType type);

	/**
	 *   @fn NotifySinkBufferFull
	 *   @brief Tell the video track the sink buffer is full (ends initial
	 *          fragment caching once AAMP's cache is full too).
	 *
	 *   @return void
	 */
	void NotifySinkBufferFull(AampMediaType type);

	/**
 	 * @fn ResumeTrackDownloads
 	 * @brief Resume downloads for a track.
 	 * Called from StreamSink to control flow
	 *
	 * @param[in] type Media type
	 * @return void
	 */
	void ResumeTrackDownloads(AampMediaType type);

	/**
	 *   @fn BlockUntilGstreamerWantsData
	 *   @brief Block the injector thread until gstreamer needs buffer/more data.
	 *
	 *   @param[in] cb - Callback helping to perform additional tasks, if gst doesn't need extra data
	 *   @param[in] periodMs - Delay between callbacks
	 *   @param[in] track - Track id
	 *   @return void
	 */
	void BlockUntilGstreamerWantsData(void(*cb)(void), int periodMs, int track);

	/**
	 *   @fn LogTuneComplete
	 *   @brief Notify tune end for profiling/logging
	 *
	 *   @return void
	 */
	void LogTuneComplete(void);

	/**
	*   @brief Additional log entries to assist with tune failure diagnostics
	*
	*   @return void
	*/
	void AdditionalTuneFailLogEntries();

	/**
     	 *   @fn TuneFail
     	 *   @brief Profiler for failure tune
         *
	 *   @param[in] Fail - Tune fail status
         *   @return void
         */
    	void TuneFail(bool fail);

	/**
	 *   @fn LogFirstFrame
	 *   @brief Notifies profiler that first frame is presented
	 *
	 *   @return void
	 */
	void LogFirstFrame(void);

	/**
	 *   @fn ResetProfileCache
	 *   @brief Profile Player changed from background to foreground i.e prebuffered
	 *
	 *   @return void
	 */
	void ResetProfileCache(void);

	void ActivatePlayer();

	/**
	 *   @fn LogPlayerPreBuffered
	 *   @brief Profile Player changed from background to foreground i.e prebuffered
	 *
	 *   @return void
	 */
       void LogPlayerPreBuffered(void);

	/**
	 *   @fn LogDrmInitComplete
	 *   @brief Notifies profiler that drm initialization is complete
	 *
	 *   @return void
	 */
	void LogDrmInitComplete(void);

	/**
	 *   @fn LogDrmDecryptBegin
	 *   @brief Notifies profiler that decryption has started
	 *
	 *   @param[in] bucketType - Bucket Id
	 *   @return void
	 */
	void LogDrmDecryptBegin( ProfilerBucketType bucketType );

	/**
	 *   @fn LogDrmDecryptEnd
	 *   @brief Notifies profiler that decryption has ended
	 *
	 *   @param[in] bucketType profiler bucket type
	 *   @return void
	 */
	void LogDrmDecryptEnd( int bucketType );

	/**
	 *   @brief Get manifest URL
	 *
	 *   @return Manifest URL
	 */
	std::string& GetManifestUrl(void)
	{
		return mManifestUrl;
	}

	/**
	 *   @brief Get DRM init data obtained from manifest URL (if present)
	 *
	 *   @return DRM init data
	 */
	std::string& GetDrmInitData(void)
	{
		return mDrmInitData;
	}

	/**
	 *   @brief Set manifest URL
	 *
	 *   @param[in] url - Manifest URL
	 *   @return void
	 */
	void SetManifestUrl(const char *url)
	{
		mManifestUrl.assign(url);
	}

	/**
	 *   @fn NotifyFirstFrameReceived
	 *   @brief Notify first frame is displayed. Sends CC handle event to listeners.
	 *
	 *   @param[in] ccDecoderHandle - handle for closed caption decoder
	 *   @return void
	 */
	void NotifyFirstFrameReceived(unsigned long ccDecoderHandle);

	/**
	 *   @fn InitializeCC
	 *   @brief Initialize CC after first frame received
	 *          Sends CC handle event to listeners when first frame receives or video_dec handle rests
	 *
	 *   @param[in] decoderHandle - handle for closed caption decoder
	 *   @return void
	 */
	void InitializeCC(unsigned long decoderHandle);

	/**
	 * @brief Acquire the GStreamer operation lock (RAII).
	 *
	 * The lock is released automatically when the returned guard goes
	 * out of scope, guaranteeing exception safety. The [[nodiscard]]
	 * attribute causes a compile-time warning if the guard is discarded
	 * immediately (which would release the lock at once, not at scope end).
	 *
	 * @return std::unique_lock<std::recursive_mutex> holding mLock.
	 */
	[[nodiscard]] std::unique_lock<std::recursive_mutex> SyncLock();

	/**
	 * @fn GetSeekBase
	 * @brief Get seek base position
	 *
	 * @return Position in seconds
	 */
	double GetSeekBase(void);

	/**
	 * @fn DisableDownloads
	 * @brief abort ongoing downloads and returns error on future downloads
	 * called while stopping fragment collector thread
	 *
	 * @return void
	 */
	void DisableDownloads(void);

	/**
	 * @fn EnableDownloads
	 * @brief Enable downloads after aamp_DisableDownloads.
	 * Called after stopping fragment collector thread
	 *
	 * @return void
	 */
	void EnableDownloads(void);

	/**
	 *   @brief Register event listener
	 *
	 *   @param[in] type - Event type
	 *   @param[in] listener - Handle to event listener
	 *   @return void
	 */
	void RegisterEvent(AAMPEventType type, EventListener* listener)
	{
		mEventManager->AddEventListener(type, listener);
	}

	/**
	 *   @brief Register all event listeners
	 *
	 *   @param[in] eventListener - Handle to event listener
	 *   @return void
	 */
	void RegisterAllEvents(EventListener* eventListener)
	{
		mEventManager->AddEventListener(AAMP_EVENT_ALL_EVENTS, eventListener);
	}

	/**
	 *   @brief UnRegister event listener
	 *
	 *   @param[in] eventListener - Handle to event listener
	 *   @return void
	 */
	void UnRegisterEvents(EventListener* eventListener)
	{
		mEventManager->RemoveEventListener(AAMP_EVENT_ALL_EVENTS, eventListener);
	}

	/**
	 *   @fn ScheduleRetune
	 *   @brief Schedules retune or discontinuity processing based on state.
	 *
	 *   @param[in] errorType - Current error type
	 *   @param[in] trackType - Video/Audio
	 *   @return void
	 */
	void ScheduleRetune(PlaybackErrorType errorType, AampMediaType trackType);

	/**
	 * @brief PrivateInstanceAAMP Constructor
	 */
	PrivateInstanceAAMP(AampConfig *config=NULL);

	/**
	 * @fn ~PrivateInstanceAAMP
	 */
	~PrivateInstanceAAMP();

	/**
 	 * @brief Copy constructor disabled
	 *
	 */
	PrivateInstanceAAMP(const PrivateInstanceAAMP&) = delete;

	/**
 	 * @brief assignment operator disabled
	 *
	 */
	PrivateInstanceAAMP& operator=(const PrivateInstanceAAMP&) = delete;

	/**
	 *   @fn UpdateVideoRectangle
	 *   @brief Set video rectangle
     	 *   @param[in] x - Left
     	 *   @param[in] y - Top
     	 *   @param[in] w - Width
     	 *   @param[in] h - Height
     	 *   @return void
	 */
	void UpdateVideoRectangle(int x, int y, int w, int h);
	/**
	 *   @fn SetVideoRectangle
	 *   @brief Set video rectangle
	 *
	 *   @param[in] x - Left
	 *   @param[in] y - Top
	 *   @param[in] w - Width
	 *   @param[in] h - Height
	 *   @return void
	 */
	void SetVideoRectangle(int x, int y, int w, int h);

	/**
	 *   @fn Discontinuity
	 *   @brief Signal discontinuity of track.
	 *   Called from StreamAbstractionAAMP to signal discontinuity
	 *
	 *   @param[in] track - Media type
	 *   @param[in] setDiscontinuityFlag if true then no need to call mStreamSink->Discontinuity(), set only the discontinuity processing flag.
	 *   @return true if discontinuity is handled.
	 */
	bool Discontinuity(AampMediaType track, bool setDiscontinuityFlag = false);

	/**
	 *    @fn SetTrackDiscontinuityIgnoredStatus
	 *    @brief Set discontinuity ignored flag for given track
	 *
	 *    @return void
	 */
	void SetTrackDiscontinuityIgnoredStatus(AampMediaType track);

	/**
	 *    @fn IsDiscontinuityIgnoredForOtherTrack
	 *    @brief Check whether the given track discontinuity ignored earlier.
	 *
	 *    @return true - if the discontinuity already ignored.
	 */
	bool IsDiscontinuityIgnoredForOtherTrack(AampMediaType track);

	/**
	 *    @fn IsDiscontinuityIgnoredForCurrentTrack
	 *    @brief Check whether the given track discontinuity ignored for current track.
	 *
	 *    @return true - if the discontinuity already ignored.
	 */
	bool IsDiscontinuityIgnoredForCurrentTrack(AampMediaType track);

	/**
	 *    @fn ResetTrackDiscontinuityIgnoredStatus
	 *    @brief Reset discontinuity ignored flag for audio and video tracks
	 *
	 *    @return void
	 */
	void ResetTrackDiscontinuityIgnoredStatus(void);

	/**
	 *    @fn ResetTrackDiscontinuityIgnoredStatusForTrack
	 *    @brief Reset discontinuity ignored flag for current track
	 *
	 *    @return void
	 */
	void ResetTrackDiscontinuityIgnoredStatusForTrack(AampMediaType track);

	/**
	 *   @fn ResetDiscontinuityInTracks
	 *   @brief Reset discontinuity flag for all tracks
	 *
	 *   @return void
	 */
	void ResetDiscontinuityInTracks();

	/**
	 *   @fn SetVideoZoom
	 *
	 *   @param[in] zoom - Video zoom mode
	 *   @return void
	 */
	void SetVideoZoom(VideoZoomMode zoom);

	/**
	 *   @fn SetVideoMute
	 *   @brief Enable/ Disable Video.
	 *
	 *   @param[in] muted - muted or unmuted
	 *   @return void
	 */
	void SetVideoMute(bool muted);

	/**
	 *   @brief Mark that the application has called an external CC/subtitle API.
	 *
	 *   Sets mCCStatusSetByApp to true.
	 */
	void SetCCStatusSetByApp();

	/**
	 *   @brief Set subtitle mute state
	 *
	 *   @param[in] muted - muted or unmuted
	 *   @return void
	 */
	void SetSubtitleMute(bool muted);

	/**
	 *   @brief Set audio volume
	 *
	 *   @param[in] volume - Volume level Minimum 0, maximum 100
	 *   @return void
	 */
	void SetAudioVolume(int volume);

	/**
	 *   @fn SetState
	 *
	 *   @param[in] state - New state
	 *   @param[in] sendStateChangeEvent - Whether to send state change event (default: true)
	 *   @return void
	 */
	void SetState(AAMPPlayerState state, bool sendStateChangeEvent = true);

	/**
	 *   @fn GetState
	 *
	 *  @return current logical player state, i.e. eSTATE_PLAYING, eSTATE_IDLE
	 */
	AAMPPlayerState GetState();

	/**
     	 *   @fn AddHighIdleTask
     	 *   @brief Add high priority idle task to the gstreamer
     	 *
     	 *   @note task shall return 0 to be removed, 1 to be repeated
 	 *   @param[in] task - Task function pointer
	 *   @param[in] arg - passed as parameter during idle task execution
	 *
	 *   @return void
	 */
	static gint AddHighIdleTask(IdleTask task, void* arg,DestroyTask dtask=NULL);

	/**
	 *   @fn IsSinkCacheEmpty
	 *   @brief Check sink cache empty
	 *
	 *   @param[in] mediaType - Audio/Video
	 *   @return true: empty, false: not empty
	 */
	bool IsSinkCacheEmpty(AampMediaType mediaType);

	/**
	 * @fn ResetEOSSignalledFlag
	 * @brief Reset EOS SignalledFlag
	 */
	void ResetEOSSignalledFlag();

	/**
	 *   @fn NotifyFragmentCachingComplete
	 *   @brief Notify fragment caching complete
	 *
	 *   @return void
	 */
	void NotifyFragmentCachingComplete();

	/**
	 *   @fn SendTunedEvent
	 *   @brief Send tuned event to listeners if required
	 *
	 *   @param[in] isSynchronous - send event synchronously or not
	 *   @return success or failure
     	 *   @retval true if event is scheduled, false if discarded
	 */
	bool SendTunedEvent(bool isSynchronous = true);

	/**
	 *   @fn SendVideoEndEvent
	 *   @brief Send VideoEndEvent
	 *
	 *   @return success or failure
	 */
	bool SendVideoEndEvent();

	/**
	 *   @fn IsFragmentCachingRequired
	 *   @brief Check if fragment caching is required
	 *
	 *   @return true if required or ongoing, false if not needed
	 */
	bool IsFragmentCachingRequired();

	/**
	 *   @fn GetPlayerVideoSize
	 *   @brief Get player video size
	 *
	 *   @param[out] w - Width
	 *   @param[out] h - Height
	 *   @return void
	 */
	void GetPlayerVideoSize(int &w, int &h);

	/**
	 *   @fn SetCallbackAsPending
	 *   @brief Set an idle callback as event pending state
	 *
	 *   @param[in] id - Callback id.
	 *   @return void
	 */
	void SetCallbackAsPending(guint id);

	/**
	 *   @fn SetCallbackAsDispatched
	 *   @brief Set an idle callback as event dispatched state
	 *
	 *   @param[in] id - Callback id.
	 *   @return void
	 */
	void SetCallbackAsDispatched(guint id);

	/**
	 *   @fn AddCustomHTTPHeader
	 *   @brief Add/Remove a custom HTTP header and value.
	 *
	 *   @param[in] headerName  - Header name
	 *   @param[in] headerValue - Header value
	 *   @param[in] isLicenseHeader - true if header is for a license request
	 *   @return void
	 */
	void AddCustomHTTPHeader(std::string headerName, std::vector<std::string> headerValue, bool isLicenseHeader);

	/**
	 *   @brief Set license server URL
	 *
	 *   @param[in] url - server URL
	 *   @param[in] drmType - DRM type (PR/WV) for which the URL has to be used, global by default
	 *   @return void
	 */
	void SetLicenseServerURL(const char* url, DRMSystems drmType = eDRM_MAX_DRMSystems);

	/**
	 *   @brief Set Preferred DRM.
	 *
	 *   @param[in] drmType - Preferred DRM type
	 *   @return void
	 */
	void SetPreferredDRM(DRMSystems drmType);

	/**
	 *   @fn GetPreferredDRM
	 *
	 *   @return Preferred DRM type
	 */
	DRMSystems GetPreferredDRM();

	/**
	 *   @fn FoundEventBreak
	 *   @brief Notification from the stream abstraction that a new SCTE35 event is found.
	 *
	 *   @param[in] adBreakId Adbreak's unique identifier.
	 *   @param[in] startMS Break start time in milliseconds.
	 *   @param[in] brInfo EventBreakInfo object.
	 */
	void FoundEventBreak(const std::string &adBreakId, uint64_t startMS, EventBreakInfo brInfo);

	/**
	 *   @fn SetAlternateContents
	 *   @brief Setting the alternate contents' (Ads/blackouts) URL
	 *
	 *   @param[in] adBreakId Adbreak's unique identifier.
	 *   @param[in] adId Individual Ad's id
	 *   @param[in] url Ad URL
	 */
	void SetAlternateContents(const std::string &adBreakId, const std::string &adId, const std::string &url);

	/**
	 *   @fn SendAdResolvedEvent
	 *   @brief Send status of Ad manifest downloading & parsing
	 *
	 *   @param[in] adId Ad's unique identifier.
	 *   @param[in] status Manifest status (success/Failure)
	 *   @param[in] startMS Ad playback start time in milliseconds
	 *   @param[in] durationMs Ad's duration in milliseconds
	 *   @param[in] errorCode Ad's error code
	 */
	void SendAdResolvedEvent(const std::string &adId, bool status, uint64_t startMS, uint64_t durationMs, AAMPCDAIError errorCode);

	/**
	 *   @fn SendAdReservationEvent
	 *   @brief Send Ad reservation event
	 *
	 *   @param[in] type - Event type
	 *   @param[in] adBreakId - Reservation Id
	 *   @param[in] position - Event position in terms of channel's timeline
	 *   @param[in] absolutePositionMs - Event absolute position
	 *   @param[in] immediate - Send it immediate or not
	 *   @param[in] reason - Reason for reservation end (optional, applicable to END events)
	 */
	void SendAdReservationEvent(AAMPEventType type, const std::string &adBreakId, uint64_t position, uint64_t absolutePositionMs, bool immediate=false, const std::string &reason = "");

	/**
	 *   @fn SendAdPlacementEvent
	 *
	 *   @param[in] type - Event type
	 *   @param[in] adId - Placement Id
	 *   @param[in] position - Event position wrt to the corresponding adbreak start
	 *   @param[in] absolutePositionMs - Event absolute position
	 *   @param[in] adOffset - Offset point of the current ad
	 *   @param[in] adDuration - Duration of the current ad
	 *   @param[in] immediate - Send it immediate or not
	 *   @param[in] error_code - Error code (in case of placement error)
	 */
	void SendAdPlacementEvent(AAMPEventType type, const std::string &adId, uint32_t position, uint64_t absolutePositionMs, uint32_t adOffset, uint32_t adDuration, bool immediate=false, long error_code=0);

	/**
	 *   @brief Send stalled events to listeners
	 *
	 *   @return void
	 */
	void SendStalledErrorEvent();

	/**
	 *   @fn IsDiscontinuityProcessPending
	 *   @brief Check if discontinuity processing is pending
	 *
	 *   @return true if discontinuity processing is pending
	 */
	bool IsDiscontinuityProcessPending();

	/**
	 *   @fn ProcessPendingDiscontinuity
	 *   @brief Process pending discontinuity and continue playback of stream after discontinuity
	 *
	 *   @return true if pending discontinuity was processed successful, false if interrupted
	 */
	bool ProcessPendingDiscontinuity();

	/**
	 *   @fn NotifyFirstBufferProcessed
	 *   @brief Notify if first buffer processed by gstreamer
	 *
	 *   @param[in] videoRectangle - video rectangle string in format "x,y,w,h";
	 *                               an empty string will be treated as "0,0,0,0".
	 *   @return void
	 */
	void NotifyFirstBufferProcessed(const std::string& videoRectangle);

	/**
	 * @fn UpdateSubtitleTimestamp
	 * @brief Sets up the timestamp sync for subtitle renderer
	 */
	void UpdateSubtitleTimestamp();

	/**
	 * @fn PauseSubtitleParser
	 * @brief pause/un-pause subtitles
	 *
	 */
	void PauseSubtitleParser(bool pause);

	/**
	 *  @fn ResetTrickStartUTCTime
	 *  @brief Reset trick start position
	 *
	 *  @return void
	 */
	void ResetTrickStartUTCTime();

	/**
	 *   @fn getStreamType
	 *
	 *   @return Stream type
	 */
	int getStreamType();

	/**
	 *   @fn GetMediaFormatTypeEnum
	 *   @brief Get Mediaformat type
	 *
	 *   @return eMEDIAFORMAT
	 */
	MediaFormat GetMediaFormatTypeEnum() const;

	/**
	 *   @fn getStreamTypeString
	 *   @brief Get stream type as printable format
	 *
	 *   @return Stream type as string
	 */
	std::string getStreamTypeString();

	/**
	 *   @fn GetCurrentDRM
	 *
	 *   @return current drm helper
	 */
	DrmHelperPtr  GetCurrentDRM();

	/**
	 *   @fn GetPreferredAudioProperties
	 *   @brief get the current audio preference set by user
	 *
	 *   @return json string with preference data
	 */
	std::string GetPreferredAudioProperties();

	/**
	 *   @fn GetPreferredTextProperties
	 *   @brief get the current text preference set by user
	 *
	 *   @return json string with preference data
	 */
	std::string GetPreferredTextProperties();

	/**
	 * @brief Set current DRM helper
	 *
	 * @param[in] drm - DRM helper instance
	 * @return void
	 */
	void setCurrentDrm(const DrmHelperPtr& drm) { mCurrentDrm = drm; }

	/**
	 * @fn GetMoneyTraceString
	 * @brief Extracts / Generates MoneyTrace string
	 * @param[out] customHeader - Generated moneytrace is stored
	 *
	 * @return void
	 */
	void GetMoneyTraceString(std::string &) const;

	/**
	 *   @fn NotifyFirstFragmentDecrypted
	 *   @brief Notify the decryption completion of the fist fragment.
	 *
	 *   @return void
	 */
	void NotifyFirstFragmentDecrypted();

	/**
	 *   @fn GetFirstPTS
	 *
	 *   @return PTS of first sample
	 */
	double GetFirstPTS();

	/**
	 *   @fn GetMidSeekPosOffset
	 *   @brief  Get PTS offset for MidFragment
	 *
	 *   @return PTS offset for mid fragment seek
	 */
	double GetMidSeekPosOffset();

	/**
	 *   @fn IsLiveAdjustRequired
	 *   @brief Check if Live Adjust is required for current content.
	 *   Returns true for live content (LINEAR_TV, SLE) and for IVOD/CDVR when playing from live edge (offset=-1 with dynamic manifest).
	 *   Returns false for VOD, IP-DVR, EAS, and completed IVOD/CDVR recordings.
	 *
	 *   @return True if live adjustment is required for the content.
	 *           Returns true for live content (LINEAR_TV, SLE) and for IVOD/CDVR content 
	 *           when playing from live edge (offset=-1 with dynamic manifest).
	 *           Returns false for VOD, IP-DVR, EAS, and completed IVOD/CDVR recordings.
	 */
	bool IsLiveAdjustRequired();

	/**
	 * @fn SendHTTPHeaderResponse
	 * @brief Generate http header response event
	 *
	 */
	void SendHTTPHeaderResponse();

	/**
	 *   @fn SendMediaMetadataEvent
	 *   @brief  Generate media metadata event based on parsed attribute values.
	 *
	 */
	void SendMediaMetadataEvent(void);

	/**
	 *   @fn SendSupportedSpeedsChangedEvent
	 *   @brief  Generate supported speeds changed event based on arg passed.
	 *
	 *   @param[in] isIframeTrackPresent - indicates if iframe tracks are available in asset
	 */
	void SendSupportedSpeedsChangedEvent(bool isIframeTrackPresent);

	/**
	 *   @fn SendBlockedEvent
	 *   @brief Generate Blocked event based on args passed.
	 *
	 *   @param[in] reason - Blocked Reason
	 */
	void SendBlockedEvent(const std::string & reason, const std::string currentLocator = "");

	/**
	 *   @fn SendWatermarkSessionUpdateEvent
	 *   @brief  Generate WatermarkSessionUpdate event based on args passed.
	 *
	 *   @param[in] sessionHandle - Handle used to track and manage session
	 *   @param[in] status - Status of the watermark session
	 *   @param[in] system - Watermarking protection provider
	 */
	void SendWatermarkSessionUpdateEvent(const std::string& sessionHandle, uint32_t status, const std::string &system);

	/**
	 *   @fn IsTuneCompleted
	 *   @brief  Check if tune completed or not.
	 *
	 *   @return true, if tune completed.
	 */
	bool IsTuneCompleted();

	/**
	 *   @brief Check if ABR enabled for this playback session.
	 *
	 *   @return true if ABR enabled.
	 */
	bool CheckABREnabled(void) { return ISCONFIGSET_PRIV(eAAMPConfig_EnableABR); }

	/**
 	 *    @fn GetThumbnails
 	 *    @brief Get the Thumbnail Tile data.
	 *
	 *    @return string with Thumbnail information.
	 */
	std::string GetThumbnails(double start, double end);

	/**
	 *   @brief Check if playback is going through Rialto, via either the
	 *          Rialto GStreamer sink or direct Rialto. Does not imply which.
	 *
	 *   @return true if either Rialto config is enabled.
	 */
	bool UsingRialto(void) const { return mConfig->IsUsingRialto(); }
	/**
	 *    @fn GetThumbnailTracks
	 *    @brief Get available thumbnail tracks.
	 *
	 *    @return string with thumbnail track information.
	 */
	std::string GetThumbnailTracks();
	/**
	 *   @brief Get preferred bitrate for video.
	 *
	 *   @return preferred bitrate.
	 */
	BitsPerSecond GetVideoBitrate();

	/**
	 *   @fn GetNetworkProxy
	 *
	 *   @return Network proxy URL, if exists.
	 */
	std::string GetNetworkProxy();

	/**
	 *   @fn GetLicenseReqProxy
	 *
	 *   @return proxy to use for license request
	 */
	std::string GetLicenseReqProxy();

	/**
	 *   @brief Set is Live flag, Current manifest type
	 *
	 *   @param[in] isLive - is Live flag
	 *   @return void
	 */
	void SetIsLive(bool isLive)  {mIsLive = isLive; }

	/**
	 *   @brief Set is Audio play context is skipped, due to Audio HLS file is ES Format type.
	 *
	 *   @param[in] isAudioContextSkipped - is audio context creation skipped.
	 *   @return void
	 */
	void SetAudioPlayContextCreationSkipped( bool isAudioContextSkipped ) { mIsAudioContextSkipped = isAudioContextSkipped; }

	/**
	 *   @brief Set isLiveStream flag, This keeps the history of first tuned manifest type
	 *
	 *   @param[in] isLiveStream - is Live stream flag
	 *   @return void
	 */
	void SetIsLiveStream(bool isLiveStream)  {mIsLiveStream = isLiveStream; }

	/**
	 *   @fn SignalTrickModeDiscontinuity
	 *   @brief Signal trick mode discontinuity to stream sink
	 *
	 *   @return void
	 */
	void SignalTrickModeDiscontinuity();

	/**
	 *   @brief  pass service zone, extracted from locator &sz URI parameter
	 *   @return std::string
	 */
	std::string GetServiceZone() const{ return mServiceZone; }

	/**
	 *   @brief  pass virtual stream ID
	 *   @return std::string
	 */
	std::string GetVssVirtualStreamID() const{ return mVssVirtualStreamId; }

	/**
	 *   @brief  set virtual stream ID, extracted from manifest
	 */
	void SetVssVirtualStreamID(std::string streamID) { mVssVirtualStreamId = std::move(streamID);}

	/**
	 *   @brief getTuneType Function to check what is the tuneType
	 *  @return Bool TuneType
	 */
	TuneType GetTuneType()  { return mTuneType; }

	/**
	 *   @brief IsNewTune Function to check if tune is New tune or retune
	 *
	 *   @return Bool True on new tune
	 */
	bool IsNewTune()  { return ((eTUNETYPE_NEW_NORMAL == mTuneType) || (eTUNETYPE_NEW_SEEK == mTuneType) || (eTUNETYPE_NEW_END == mTuneType)); }

	/**
	 *   @brief IsFirstRequestToFog Function to check first request to fog
	 *
	 *   @return true if first request to fog
	 */
	bool IsFirstRequestToFog()  { return mIsFirstRequestToFOG; }

	/**
	 *   @fn IsMuxedStream
	 *   @brief Check if current stream is muxed
	 *
	 *   @return true if current stream is muxed
	 */
	bool IsMuxedStream();

	/**
	 * @fn StopTrackInjection
	 * @brief Stop injection for a track.
	 * Called from StopInjection
	 *
	 * @param[in] type Media type
	 * @param[in] discard Unblock the injector thread so the caller can join it via StopInjectLoop
	 * @return void
	 */
	void StopTrackInjection(AampMediaType type, bool discard = false);

	/**
	 * @fn ResumeTrackInjection
	 * @brief Resume injection for a track.
	 * Called from StartInjection
	 *
	 * @param[in] type Media type
	 * @return void
	 */
	void ResumeTrackInjection(AampMediaType type);

	/**
	 *   @fn NotifyFirstVideoPTS
	 *   @brief Receives first video PTS of the current playback
	 *
	 *   @param[in]  pts - pts value
	 *   @param[in]  timeScale - time scale (default 90000)
	 */
	void NotifyFirstVideoPTS(unsigned long long pts, unsigned long timeScale = 90000);

	/**
	 *   @fn SendVTTCueDataAsEvent
	 *   @brief To send webvtt cue as an event
	 *
	 *   @param[in]  cue - vtt cue object
	 */
	void SendVTTCueDataAsEvent(VTTCue* cue);

	/**
	 *   @fn IsSubtitleEnabled
	 *   @brief To check if subtitles are enabled
	 *
	 *   @return bool - true if subtitles are enabled
	 */
	bool IsSubtitleEnabled(void);

	/**
	 *   @fn WebVTTCueListenersRegistered
	 *   @brief To check if JavaScript cue listeners are registered
	 *
	 *   @return bool - true if listeners are registered
	 */
	bool WebVTTCueListenersRegistered(void);

	/**   @fn UpdateVideoEndMetrics
	 * @brief updates download metrics to VideoStat object, this is used for VideoFragment as it takes duration for calculation purpose.
	 *
	 *   @param[in]  mediaType - AampMediaType ( Manifest/Audio/Video etc )
	 *   @param[in]  bitrate - bitrate ( bits per sec )
	 *   @param[in]  curlOrHTTPCode - download curl or http error
	 *   @param[in]  strUrl :  URL in case of failures
	 *   @param[in] manifestData : Manifest info to be updated to partner apps
	 *   @return void
	 */
	void UpdateVideoEndMetrics(AampMediaType mediaType, BitsPerSecond bitrate, int curlOrHTTPCode, const std::string& strUrl, double curlDownloadTime, ManifestData * manifestData = NULL);

	/**
	 *   @fn UpdateVideoEndProfileResolution
	 *   @brief updates profile Resolution to VideoStat object
	 *   @param[in]  mediaType - AampMediaType ( Manifest/Audio/Video etc )
	 *   @param[in]  bitrate - bitrate ( bits per sec )
	 *   @param[in]  width - Frame width
	 *   @param[in]  height - Frame Height
	 *   @return void
	 */
	void UpdateVideoEndProfileResolution(AampMediaType mediaType, BitsPerSecond bitrate, int width, int height);

	/**
	 *   @fn UpdateVideoEndTsbStatus
	 *   @brief updates time shift buffer status
	 *
	 *   @param[in]  btsbAvailable - true if TSB supported
	 *   @return void
	 */
	void UpdateVideoEndTsbStatus(bool btsbAvailable);

	/**
	 *   @fn UpdateProfileCappedStatus
	 *   @brief updates profile capped status
	 *
	 *   @return void
	 */
	void UpdateProfileCappedStatus(void);

	/**
	 *   @fn UpdateVideoEndMetrics
	 *   @brief updates download metrics to VideoStat object, this is used for VideoFragment as it takes duration for calculation purpose.
	 *
	 *   @param[in]  mediaType - AampMediaType ( Manifest/Audio/Video etc )
 	 *   @param[in]  bitrate - bitrate ( bits per sec )
	 *   @param[in]  curlOrHTTPCode - download curl or http error
	 *   @param[in]  strUrl :  URL in case of failures
	 *   @param[in] keyChanged : if DRM key changed then it is set to true
	 *   @param[in] isEncrypted : if fragment is encrypted then it is set to true
	 *   @param[in] manifestData : Manifest info to be updated to partner apps
	 *   @return void
	 */
	void UpdateVideoEndMetrics(AampMediaType mediaType, BitsPerSecond bitrate, int curlOrHTTPCode, const std::string& strUrl, double duration,double curlDownloadTime, bool keyChanged, bool isEncrypted, ManifestData * manifestData = NULL);

	/**
	 *   @fn UpdateVideoEndMetrics
	 *   @brief updates download metrics to VideoStat object, this is used for VideoFragment as it takes duration for calculation purpose.
	 *
	 *   @param[in]  mediaType - AampMediaType ( Manifest/Audio/Video etc )
	 *   @param[in]  bitrate - bitrate ( bits per sec )
	 *   @param[in]  curlOrHTTPCode - download curl or http error
	 *   @param[in]  strUrl - URL in case of failures
	 *   @return void
	 */
	void UpdateVideoEndMetrics(AampMediaType mediaType, BitsPerSecond bitrate, int curlOrHTTPCode, const std::string& strUrl, double duration, double curlDownloadTime);


	/**
	 *   @fn UpdateVideoEndMetrics
	 *   @brief updates abr metrics to VideoStat object,
	 *
	 *   @param[in] info - abr info
	 *   @return void
	 */
	void UpdateVideoEndMetrics(AAMPAbrInfo & info);

	/**
	 *   @fn UpdateVideoEndMetrics
	 *
	 *   @param[in] adjustedRate - new rate after correction
	 *   @return void
	 */
	void UpdateVideoEndMetrics(double adjustedRate);

	/**
	 *   @brief To check if current asset is DASH or not
	 *
	 *   @return bool - true if its DASH asset
	 */
	bool IsDashAsset(void) { return (mMediaFormat==eMEDIAFORMAT_DASH); }

	/**
	 *   @fn CheckForDiscontinuityStall
	 *   @brief Check if AAMP is in stalled state after it pushed EOS to
	 *   notify discontinuity
	 *   @param[in] mediaType stream type
	 */
	void CheckForDiscontinuityStall(AampMediaType mediaType);

	/**
	 *   @fn NotifyVideoBasePTS
	 *   @brief Notifies base PTS of the HLS video playback
	 *
	 *   @param[in]  pts - base pts value
	 */
	void NotifyVideoBasePTS(unsigned long long basepts, unsigned long timeScale = 90000);

	/**
	 *   @fn GetCustomLicenseHeaders
	 *   @brief To get any custom license HTTP headers that was set by application
	 *
	 *   @param[out] headers - map of headers
	 */
	void GetCustomLicenseHeaders(std::unordered_map<std::string, std::vector<std::string>>& customHeaders);

	/**
	 *   @brief Set async tune configuration for EventPriority
	 *
	 *   @param[in] bValue - true if async tune enabled
	 *   @return void
	 */
	void SetEventPriorityAsyncTune(bool bValue);

	/**
	 *   @fn GetAsyncTuneConfig
	 *   @brief Get async tune configuration
	 *
	 *   @return bool - true if async tune enabled
	 */
	bool GetAsyncTuneConfig();

	/**
	 * @brief Flush the stream sink
	 * @param[in]  position - playback position
	 */
	void FlushTrack(AampMediaType type,double pos);

	/**
	 *   @fn FlushStreamSink
	 *   @brief Sending a flushing seek to stream sink with given position
	 *
	 *   @param[in] position - position to which we seek after flush
	 *   @param[in] rate - playback rate
	 *   @return void
	 */
	void FlushStreamSink(double position, double rate);

	/**
	 *   @fn GetAvailableVideoTracks
	 *   @brief Get available video tracks.
	 *
	 *   @return std::string JSON formatted list of video tracks
	 */
	std::string GetAvailableVideoTracks();

	/**
	 *   @fn SetVideoTracks
	 *   @brief  set bitrate for video tracks selection
	 *   @param[in] bitrateList bitrate list
	 *
	 *   @return void
	 */
	void SetVideoTracks(std::vector<BitsPerSecond> bitrateList);

	/**
	 *   @fn GetAvailableAudioTracks
	 *   @brief Get available audio tracks.
	 *
	 *   @return std::string JSON formatted list of audio tracks
	 */
	std::string GetAvailableAudioTracks(bool allTrack=false);

	/**
	 *   @fn GetAvailableTextTracks
	 *   @brief Get available text tracks.
	 *
	 *   @return std::string JSON formatted list of text tracks
	 */
	std::string GetAvailableTextTracks(bool alltrack=false);

	/**
	 * @fn SetPreferredTextLanguages
	 *
	 * @brief set preferred Audio Language properties like language, rendition, type, codec, and Label
	 * @param - language list
	 * @return void
	 */
	void SetPreferredTextLanguages(const char *param );

	/*
	 *   @fn GetVideoRectangle
	 *   @brief Get the video window co-ordinates
	 *
	 *   @return current video co-ordinates in x,y,w,h format
	 */
	std::string GetVideoRectangle();

	/**
	 *   @fn SetPreCacheDownloadList
	 *   @brief SetPreCacheDownloadList - Function to assign the PreCaching file list
	 *   @param[in] dnldListInput Playlist Download list
	 *
	 *   @return void
	 */
	void SetPreCacheDownloadList(PreCacheUrlList &dnldListInput);
	/**
	 *   @fn PreCachePlaylistDownloadTask
	 *   @brief PreCachePlaylistDownloadTask Thread function for PreCaching Playlist
	 *
	 *   @return void
	 */
	void PreCachePlaylistDownloadTask();

	/**
	 *   @fn SetAppName
	 *   @brief Set the application name which has created PlayerInstanceAAMP, for logging purposes
	 *
	 *   @return void
	 */
	void SetAppName(std::string name);

	/**
	 *   @fn GetAppName
	 *
	 *   @return string application name
	 */
	std::string GetAppName();

	/**
	 *   @fn SendId3MetadataEvent
	 *   @brief Sends an ID3 metadata event.
	 *
	 *   @param[in] id3Metadata ID3 metadata
	 */
	void SendId3MetadataEvent(aamp::id3_metadata::CallbackData* id3Metadata);

	/**
	 * @fn TrackDownloadsAreEnabled
	 * @brief Check to media track downloads are enabled
	 *
	 * @param[in] type Media type
	 * @return bool true if track can inject data, false otherwise
	 */
	bool TrackDownloadsAreEnabled(AampMediaType type);

	/**
	 * @fn StopBuffering
	 * @brief Stop buffering in AAMP and un-pause pipeline.
	 *
	 * @param[in] forceStop - stop buffering forcefully
	 * @return void
	 */
	void StopBuffering(bool forceStop);
	/**
	 *   @fn IsPlayEnabled
	 *   @brief Check if autoplay enabled for current stream
	 *
	 *   @return true if autoplay enabled
	 */
	bool IsPlayEnabled();

	/**
	 * @fn detach
	 * @brief Soft stop the player instance.
	 *
	 */
	void detach();
	/*
	 *	 @brief Get Access Attribute flag for VSS
	 *
	 *	 @return true / false
	 */
	bool GetEnableAccessAttributesFlag() const { return ISCONFIGSET_PRIV(eAAMPConfig_EnableAccessAttributes); }

	/**
	 * @fn getAampCacheHandler
	 *
	 * @return Pointer to AampCacheHandler
	 */
	AampCacheHandler * getAampCacheHandler();

	/**
	 * @fn GetMaximumBitrate
	 * @return maximum bitrate value
	 */
	BitsPerSecond GetMaximumBitrate();

	/**
	 * @fn GetMinimumBitrate
	 * @return minimum bitrate value
	 */
	BitsPerSecond GetMinimumBitrate();

	/**
	 * @fn GetDefaultBitrate
	 * @return default bitrate value
	 */
	BitsPerSecond GetDefaultBitrate();

	/**
	* @fn GetDefaultBitrate4K
	* @return default bitrate 4K value
	*/
	BitsPerSecond GetDefaultBitrate4K();

	/**
	 * @fn GetIframeBitrate
	 * @return default iframe bitrate value
	 */
	BitsPerSecond GetIframeBitrate();

	/**
	 * @fn GetIframeBitrate4K
	 * @return default iframe bitrate 4K value
	 */
	BitsPerSecond GetIframeBitrate4K();

	/**
	 *   @fn GetInitialBufferDuration
	 *   @brief Get current initial buffer duration in seconds
	 *
	 *   @return void
	 */
	int GetInitialBufferDuration();

	/* DrmCallbacks implementation */
	/**
	 *   @fn individualization
	 *   @brief DRM individualization callback
	 *
	 *   @param[in] payload - individualization payload
	 *   @return void
	 */
	void Individualization(const std::string& payload) final;

	/* End DrmCallbacks implementation */

	/**
	 *   @fn SetContentType
	 *
	 *   @param[in]  contentType - Content type
	 *   @return void
	 */
	void SetContentType(const char *contentType);
	/**
	 *   @fn GetContentType
	 *   @brief Get Content Type
	 *   @return ContentType
	 */
	ContentType GetContentType() const;

	/**
	 *   @brief Assign the correct mediaFormat by parsing the url
	 *   @param[in] url - manifest url
	 *   @return MediaFormatType
	 */

	MediaFormat GetMediaFormatType(const char *url);

	/**
	 * @fn GetLicenseServerUrlForDrm
	 *
	 * @param[in] type DRM type
	 * @return license server url
	 */
	std::string GetLicenseServerUrlForDrm(DRMSystems type);

	/**
	 *   @fn SetStateBufferingIfRequired
	 *   @brief Set eSTATE_BUFFERING if required
	 *
	 *   @return bool - true if has been set
	 */
	bool SetStateBufferingIfRequired();

	/**
	 *   @fn IsFirstVideoFrameDisplayedRequired
	 *   @brief Check if First Video Frame Displayed Notification
	 *          is required.
	 *
	 *   @return bool - true if required
	 */
	bool IsFirstVideoFrameDisplayedRequired();

	/**
	 *   @fn CancelPauseOnFirstVideoFrame
	 *   @brief Cancel a pending "pause on first video frame" requested by a seek while paused, so that the
	 *          first video frame displayed notification moves the player out of SEEKING to PLAYING.
	 *          Locks mFragmentCachingLock (recursive).
	 *
	 *   @return bool - true if a seek while paused was still waiting for its first video frame
	 */
	bool CancelPauseOnFirstVideoFrame();

	/**
	 *   @fn LockFragmentCaching
	 *   @brief Take the lock that serialises the first video frame callback and the fragment caching state, so that a
	 *          caller can make several operations (e.g. cancel pause on first frame + resume the sink) atomic with
	 *          respect to NotifyFirstVideoFrameDisplayed(). The lock is recursive.
	 *          Do not call anything that needs mStreamLock while holding it: TuneHelper() takes mStreamLock first and
	 *          then this lock, and NotifyFirstVideoFrameDisplayed() sends state events (sync listeners) with it held.
	 *
	 *   @return std::unique_lock<std::recursive_mutex> - owning lock, released when it goes out of scope
	 */
	std::unique_lock<std::recursive_mutex> LockFragmentCaching()
	{
		return std::unique_lock<std::recursive_mutex>(mFragmentCachingLock);
	}

	/**
	 *   @fn TryLockFragmentCaching
	 *   @brief Non-blocking variant of LockFragmentCaching(). The returned lock owns the mutex (owns_lock()) only if it
	 *          could be taken immediately, e.g. it is not owned by another thread.
	 *
	 *   @return std::unique_lock<std::recursive_mutex> - lock, check owns_lock()
	 */
	std::unique_lock<std::recursive_mutex> TryLockFragmentCaching()
	{
		return std::unique_lock<std::recursive_mutex>(mFragmentCachingLock, std::try_to_lock);
	}

	/**
	 *   @fn ApplyPausedDownloadPolicy
	 *   @brief Download handling for a paused player. Used by SetRate(0) and when a seek while paused pauses on its
	 *          first video frame, so both follow the same rules:
	 *          - local TSB keeps downloading (the TSB must keep recording while paused)
	 *          - otherwise downloads are stopped and, for ePAUSED_BEHAVIOR_LIVE_DEFER, disabled until play() with
	 *            mSeekFromPausedState set so that the resume retunes to live
	 */
	void ApplyPausedDownloadPolicy();

	/**
	 *   @fn RearmPauseOnFirstVideoFrame
	 *   @brief Restore the pause on first video frame that CancelPauseOnFirstVideoFrame() cancelled, when a new
	 *          pause request arrives before that first frame is displayed, so the latest pause intent is kept.
	 *          Locks mFragmentCachingLock (recursive).
	 *
	 *   @return bool - true if the pause was re-armed
	 */
	bool RearmPauseOnFirstVideoFrame();

	/**
	 *   @fn NotifyFirstVideoFrameDisplayed
	 *   @brief Notify First Video Frame was displayed
	 *
	 *   @return void
	 */
	void NotifyFirstVideoFrameDisplayed();

	/**
	 *   @brief Set audio track
	 *
	 *   @param[in] trackId - index of audio track in available track list
	 *   @return void
	 */
	void SetAudioTrack(int trackId);

	/**
	 *   @fn GetAudioTrack
	 *
	 *   @return int - index of current audio track in available track list
	 */
	int GetAudioTrack();

	/**
	 *   @fn GetAudioTrackInfo
	 *
	 *   @return int - index of current audio track in available track list
	 */
	std::string GetAudioTrackInfo();

	/**
	 *   @fn SetTextTrack
	 *
	 *   @param[in] trackId - index of text track in available track list
	 *   @param[in] data - subtitle data from application
	 *   @return void
	 */
	void SetTextTrack(int trackId, char *data=NULL);

	/**
	 *   @fn GetTextTrack
	 *
	 *   @return int - index of current text track in available track list
	 */
	int GetTextTrack();

	/**
	 *   @fn GetTextTrackInfo
	 *   @brief Get current text track index
	 *
	 *   @return int - index of current audio track in available track list
	 */
	std::string GetTextTrackInfo();

	/**
	 *   @fn SetCCStatus
	 *   @brief Set CC visibility on/off
	 *
	 *   @param[in] enabled - true for CC on, false otherwise
	 */
	void SetCCStatus(bool enabled);

	/**
	 * @brief Updates the provided vector of CCTrackInfo with data from a vector of TextTrackInfo.
	 * This function clears the provided `updatedTextTracks` vector and populates it with
	 * CCTrackInfo objects created from the data in the `textTracksCopy` vector.
	 *
	 * @param textTracksCopy A vector of TextTrackInfo objects to be processed.
	 * @param updatedTextTracks A vector of CCTrackInfo objects to be updated.
	 */
	void UpdateCCTrackInfo(const std::vector<TextTrackInfo>& textTracksCopy, std::vector<CCTrackInfo>& updatedTextTracks);

	/**
	 *   @fn GetCCStatus
	 *   @brief Get CC visibility on/off
	 *
	 *   @return bool- true/false(OFF/ON)
	 */
	bool GetCCStatus(void);

	/**
	 *   @fn RefreshSubtitles
	 *   @brief Switch the subtitle track following a change to the preferredTextTrack
	 *
	 *   @return void
	 */
	void RefreshSubtitles();

	/**
	 *   @fn NotifyAudioTracksChanged
	 *   @brief Function to notify available audio tracks changed
	 *
	 *   @return void
	 */
	void NotifyAudioTracksChanged();

	/**
	 *   @fn NotifyTextTracksChanged
	 *   @brief Function to notify available text tracks changed
	 *
	 *   @return void
	 */
	void NotifyTextTracksChanged();

	/**
	 *   @brief Set preferred text track
	 *   Required to persist across trickplay or other operations
	 *
	 *   @param[in] track - text track info object
	 *   @return void
	 */
	void SetPreferredTextTrack(const TextTrackInfo track) { mPreferredTextTrack = track; }

	/**
	 *   @brief Get preferred text track
	 *
	 *   @return TextTrackInfo - preferred text track object
	 */
	const TextTrackInfo &GetPreferredTextTrack() { return mPreferredTextTrack; }

	/**
	 *   @fn SetTextStyle
	 *   @brief Set style options for text track rendering
	 *
	 *   @param[in] options - JSON formatted style options
	 *   @return void
	 */
	void SetTextStyle(const std::string &options);

	/**
	 *   @fn GetTextStyle
	 *   @brief Get style options for text track rendering
	 *
	 *   @return std::string - JSON formatted style options
	 */
	std::string GetTextStyle();

	/**
	 *   @fn IsActiveInstancePresent
	 *   @brief Check if any active PrivateInstanceAAMP available
	 *
	 *   @return bool true if available
	 */
	static bool IsActiveInstancePresent();

	/**
	 *   @brief Return BasePTS - for non-HLS/TS streams this will be zero
	 *
	 *   @return unsigned long long mVideoBasePTS
	 */
	unsigned long long GetBasePTS() { return mVideoBasePTS; }

	/**
	 *   @brief Set the session Token for player
	 *
	 *   @param[in] sessionToken - sessionToken in string format
	 *   @return void
	 */
	void SetSessionToken(std::string &sessionToken);

	/**
	 *   @fn PipelineValid
	 *   @brief Check the pipeline is valid for the media type
	 *
	 *   @param[in] track - media type
	 *   @return bool
	 */
	bool PipelineValid(AampMediaType track);

	/**
	 *   @fn SetStreamFormat
	 *   @brief Set stream format for audio/video tracks
	 *
	 *   @param[in] videoFormat - video stream format
	 *   @param[in] audioFormat - audio stream format
	 *   @return void
	 */
	void SetStreamFormat(StreamOutputFormat videoFormat, StreamOutputFormat audioFormat);

	/**
	 *   @fn IsAudioOrVideoOnly
	 *   @brief To check for audio/video only Playback
	 *
	 *   @param[in] videoFormat - video stream format
	 *   @param[in] audioFormat - audio stream format
	 *   @return bool
	 */
	bool IsAudioOrVideoOnly(StreamOutputFormat videoFormat, StreamOutputFormat audioFormat);

	/**
	 *   @fn DisableContentRestrictions
	 *   @brief Disable Content Restrictions - unlock
	 *   @param[in] grace - seconds from current time, grace period, grace = -1 will allow an unlimited grace period
	 *   @param[in] time - seconds from current time,time till which the channel need to be kept unlocked
	 *   @param[in] eventChange - disable restriction handling till next program event boundary
	 */
	void DisableContentRestrictions(long grace=0, long time=-1, bool eventChange=false);

	/**
	 *   @fn EnableContentRestrictions
	 *   @brief Enable Content Restrictions - lock
	 *   @return void
	 */
	void EnableContentRestrictions();

	/**
	 *   @brief Get config for ABR profile persistence over Seek/Audio Chg
	 *
	 *   @return bool - true if enabled
	 */
	bool IsBitRatePersistedOverSeek() { return ISCONFIGSET_PRIV(eAAMPConfig_PersistentBitRateOverSeek); }

	/**
	 *   @fn SetPreferredLanguages
	 *   @brief set preferred Audio Language properties like language, rendition, type, name and codec
	 *   @param[in] languageList - string with comma-delimited language list in ISO-639
	 *             from most to least preferred. Set NULL to clear current list.
	 *   @param[in] preferredRendition  - preferred rendition from role
	 *   @param[in] preferredType -  preferred accessibility type
	 *   @param[in] codecList  - preferred codec list
	 *   @param[in] labelList  - preferred label list
	 *   @param[in] accessibilityItem - preferred accessibilityNode with scheme id and value
	 *   @param[in] preferredName - preferred name of track
	 *   @return void
	 */
	void SetPreferredLanguages(const char *languageList, const char *preferredRendition, const char *preferredType, const char *codecList, const char *labelList, const Accessibility *accessibilityItem = NULL, const char *preferredName = NULL);

	/**
	 *   @brief Set the scheduler instance to schedule tasks
	 *
	 *   @param[in] instance - schedule instance
	 */
	void SetScheduler(AampScheduler *instance) { mScheduler = instance; }

	/**
	 *   @fn ScheduleAsyncTask
	 *   @brief Add async task to scheduler
	 *
	 *   @param[in] task - Task
	 *   @param[in] arg - Arguments
	 *   @param[in] taskName - Task name
	 *   @param[in] owner - Optional owner of arg, kept alive until the task has run or been discarded
	 *   @return int - task id
	 */
	int ScheduleAsyncTask(IdleTask task, void *arg, std::string taskName="", std::shared_ptr<void> owner = nullptr);

	/**
	 *   @fn RemoveAsyncTask
	 *   @brief Remove async task scheduled earlier
	 *
	 *   @param[in] taskId - task id
	 *   @return bool - true if removed, false otherwise
	 */
	bool RemoveAsyncTask(int taskId);

	/**
	 *   @fn GetStreamLock
	 *   @brief Get reference to stream lock for RAII usage
	 *   @note Prefer: std::lock_guard<std::recursive_mutex> lock(aamp->GetStreamLock())
	 *   @return Reference to mStreamLock
	 */
	std::recursive_mutex& GetStreamLock() { return mStreamLock; }

	/**
	 *  @fn UpdateLiveOffset
	 *  @brief UpdateLiveOffset live offset [Sec]
	 *
	 */
	void UpdateLiveOffset();

	/**
	 *   @fn GetPauseOnFirstVideoFrameDisp
	 *   @brief GetPauseOnFirstVideoFrameDisplay
	 *   @return bool
	 */
	bool GetPauseOnFirstVideoFrameDisp(void);

	/**
	 *   @fn SetLLDashServiceData
	 *   @brief Sets  Low Latency Service Data
	 *   @param[in] stAampLLDashServiceData - Low Latency Service Data from MPD
	 *   @return void
	 */
	void SetLLDashServiceData(AampLLDashServiceData &stAampLLDashServiceData);

	/**
	 *   @fn GetLLDashServiceData
	 *   @brief Gets Low Latency Service Data
	 *
	 *   @return AampLLDashServiceData*
	 */
	AampLLDashServiceData* GetLLDashServiceData(void);

	/**
	 *   @fn SetVidTimeScale
	 *   @brief Sets Low Video TimeScale
	 *
	 *   @param[in] vidTimeScale - vidTimeScale value
	 *   @return void
	 */
	void SetVidTimeScale(uint32_t vidTimeScale);

	/**
	 *   @fn GetVidTimeScale
	 *   @brief Gets Video TimeScale
	 *
	 *   @return uint32_t
	 */
	uint32_t GetVidTimeScale(void);

	/**
	 *   @fn SetAudTimeScale
	 *   @brief Sets Low Audio TimeScale
	 *
	 *   @param[in] audTimeScale - audTimeScale Value
	 *   @return void
	 */
	void SetAudTimeScale(uint32_t audTimeScale);

	/**
	 *   @fn GetAudTimeScale
	 *   @brief Gets Audio TimeScale
	 *
	 *   @return uint32_t
	 */
	uint32_t  GetAudTimeScale(void);

	/**
	 * @brief Sets Subtitle TimeScale
	 * @param[in] subTimeScale - Subtitle TimeScale
	 */
	void SetSubTimeScale(uint32_t subTimeScale);

	/**
	 * @brief Gets Subtitle TimeScale
	 * @return uint32_t - Subtitle TimeScale
	 */
	uint32_t GetSubTimeScale(void);

	/**
	 *   @fn GetLLDashSpeedCache
	 *   @brief Gets Speed Cache
	 *
	 *   @return struct SpeedCache speedCache*
	 */
	struct SpeedCache * GetLLDashSpeedCache();

	/**
	 *   @brief Set iframe extraction enabled or not
	 *
	 *   @return void
	 */
	void SetIsIframeExtractionEnabled(bool enable)
	{
		SETCONFIGVALUE_PRIV(AAMP_TUNE_SETTING,eAAMPConfig_EnableIFrameTrackExtract,enable);
	}

	/**
	 *   @brief Set LL-DASH chunk mode enabled or not.
	 *
	 *   @param true for LL-DASH chunk mode, default false - which is non chunk mode
	 *
	 *   @return void
	 */
	void SetLLDashChunkMode(bool enable);

	/**
	 *   @brief Get the status of LL-DASH chunk mode.
	 *
	 *   @return true if LL-DASH chunk mode is enabled, false otherwise.
	 */
	bool GetLLDashChunkMode();

	/**
	 *   @brief Is iframe extraction enabled
	 *
	 *   @return bool
	 */
	bool IsIframeExtractionEnabled()
	{
		return ISCONFIGSET_PRIV(eAAMPConfig_EnableIFrameTrackExtract) ;
	}

	/**
	 *   @brief Is VOD iframe synthesis from video segments enabled.
	 *          When true, AAMP downloads the regular video segment during trickplay
	 *          and strips it to a single I-frame via IsoBmffHelper::ConvertToKeyFrame(),
	 *          providing trickplay even when no iframe AdaptationSet is advertised.
	 *          The feature is intentionally limited to VOD (non-live, non-local-TSB)
	 *          streams; calling this on a live or local-TSB session always returns false.
	 *
	 *   @return bool — true only when the config flag is set AND the stream is VOD/non-TSB.
	 */
	bool IsVODIframeSynthesisEnabled()
	{
		return ISCONFIGSET_PRIV(eAAMPConfig_SynthesizeIframeForVOD)
		       && !mIsLive
		       && !mLocalAAMPTsb;
	}

	/**
	 *   @fn GetLiveOffsetAppRequest
	 *   @return bool
	 */
	bool GetLiveOffsetAppRequest();

	/**
	 *     @fn SetLiveOffsetAppRequest
	 *     @brief set LiveOffset Request flag Status
	 *     @param[in] LiveOffsetAppRequest - flag
	 *     @return void
	 */
	void SetLiveOffsetAppRequest(bool LiveOffsetAppRequest);

	/**
	 *     @fn GetLowLatencyServiceConfigured
	 *     @brief Get Low Latency Service Configuration Status
	 *     @return bool
	 */
	bool GetLowLatencyServiceConfigured();

	/**
	 *     @fn SetLowLatencyServiceConfigured
	 *     @brief Set Low Latency Service Configuration Status
	 *     @param[in] bConfig - bool flag
	 *     @return void
	 */
	void SetLowLatencyServiceConfigured(bool bConfig);

	/**
	 * @fn GetCurrentLatencyMs
	 * @brief Get Current Latency in milliseconds
	 * @return latency in milliseconds
	 */
	long GetCurrentLatencyMs();

	/**
	 * @fn NotifyBufferLevelToLatencyMonitor
	 * @brief Forward the current buffer level to the latency monitor so it
	 *        can track buffer health and apply threshold restoration steps.
	 * @param[in] mediaType  Track type (eMEDIATYPE_VIDEO or eMEDIATYPE_AUDIO).
	 * @param[in] bufferMs  Current buffered duration in milliseconds.
	 */
	void NotifyBufferLevelToLatencyMonitor(AampMediaType mediaType, double bufferMs);

	/**
	 *     @fn SetCurrentLatency
	 *     @brief Set Current Latency in milliseconds
	 *     @param[in] currentLatency - Current latency to set
	 *     @return void
	 */
	void SetCurrentLatencyMs(long currentLatency);

	/**
	 *     @brief Get Media Stream Context
	 *     @param[in] type AampMediaType
	 *     @return MediaStreamContext*
	 */
	class MediaStreamContext* GetMediaStreamContext(AampMediaType type);

	/**
	 * @fn Run the thread loop monitoring for requested pause position
	 * @brief the PositionMonitoring thread used for PauseAt functionality
	 */
	void RunPausePositionMonitoring(void);

	/**
	 * @fn Start monitoring for requested pause position
	 * @brief start the PausePositionMonitoring thread used for PauseAt functionality
	 * @param[in] pausePositionMilliseconds - The position to pause at, must not be negative
	 */
	void StartPausePositionMonitoring(long long pausePositionMilliseconds);

	/**
	 * @fn Stop monitoring for requested pause position
	 * @brief stop the PausePositionMonitoring thread used for PauseAt functionality
	 * @param[in] reason - Reason why the pause position monitoring is stopped
	 */
	void StopPausePositionMonitoring(std::string reason);
	/**
	 * @brief cancel and always join the PausePositionMonitoring thread; caller holds mPausePositionLifecycleMutex
	 */
	void StopPausePositionMonitoringLocked(const std::string &reason);

	/**
	 * @fn WaitForDiscontinuityProcessToComplete
	 * @brief wait for Discontinuity handling complete
	 */
	void WaitForDiscontinuityProcessToComplete(void);

	/**
	 * @fn UnblockWaitForDiscontinuityProcessToComplete
	 * @brief unblock wait for Discontinuity handling complete
	 */
	void UnblockWaitForDiscontinuityProcessToComplete(void);

	/**
	 * @fn CompleteDiscontinuityDataDeliverForPTSRestamp
	 * @brief complete sending discontinuity data when PTS restamp enabled
	 */
	void CompleteDiscontinuityDataDeliverForPTSRestamp(AampMediaType type);

	/**
	 * @brief Set Discontinuity handling period change marked flag
	 * @param[in] value Period change marked flag
	 */
	void SetIsPeriodChangeMarked(bool value);

	/**
	 * @brief Get Discontinuity handling period change marked flag
	 * @return Period change marked flag
	 */
	bool GetIsPeriodChangeMarked();

	/**
	 * @fn GetLicenseCustomData
	 * @brief Get License Custom Data
	 *
	 * @return Custom data string
	 */
	std::string GetLicenseCustomData();

	/**
	*     @fn GetPeriodDurationTimeValue
	*     @return double
	*/
	double GetPeriodDurationTimeValue(void);

	/**
	 *     @fn GetPeriodStartTimeValue
	 *     @return double
	 */
	double GetPeriodStartTimeValue(void);

	/**
	 *     @fn GetPeriodScaledPtoStartTime
	 *     @return double
	 */
	double GetPeriodScaledPtoStartTime(void);

	/**
	 *    @fn LoadFogConfig
	 *    return long error code
	 * @brief LoadFogConfig - Load needed player Config to Fog
	 */
	long LoadFogConfig(void);

	/**
	* @brief To pass player config to aampabr
	* @fn LoadAampAbrConfig
	* return none
	*/
	void LoadAampAbrConfig(void);

	/**
	* @brief To pass player config to TSB Handler
	* @fn LoadLocalTSBConfig
	* return none
	*/
	void LoadLocalTSBConfig(void);

	/**
	 * @fn CreateTsbSessionManager
	 * @brief Create a new TSB Session Manager
	 * The new session manager will be created only for DASH linear content.
	 * If one already exists it will be destroyed (wiping the content of the TSB) and a new one created.
	 */
	void CreateTsbSessionManager();

	/**
	 *    @brief To increment gaps between periods for dash
	 *    return none
	 */
	void IncrementGaps();

	/**
 	 *     @fn GetPlaybackStats
 	 *     @brief Get playback stats for the session so far
 	 *     @return the json string representing the playback stats
 	 */
	std::string GetPlaybackStats();

	/**
	 *     @fn GetCurrentAudioTrackId
	 *     @brief Get the Current Audio Track Id
	 *     Currently it is implemented for AC4 track selection only
	 *
	 *     @return int return the index number of current audio track selected
	 */
	int GetCurrentAudioTrackId(void);

	/**
	 * @fn HandleSSLWriteCallback
	 * @brief HandleSSLWriteCallback - Handle write callback from CURL
	 *
	 * @param ptr pointer to buffer containing the data
	 * @param size size of the buffer
	 * @param nmemb number of bytes
	 * @param userdata CurlCallbackContext pointer
	 * @retval size consumed or 0 if interrupted
	 */
	size_t HandleSSLWriteCallback ( char *ptr, size_t size, size_t nmemb, void* userdata );
	
	/**
	 * @fn chunked_write_callback
	 *
	 * @brief Handle write callback for data received using chunked transfer encoding.
	 * This callback is invoked by the downloader whenever a new block of bytes is
	 * received for a request that uses HTTP/1.1 chunked transfer encoding.
	 *
	 * @note This code does not handle the HTTP/3 case, which uses a different
	 *       framing mechanism and is handled separately.
	 *
	 * It implements an incremental parser driven by a state machine stored in
	 * CurlCallbackContext::m_ChunkedTransferState. The parser consumes the input
	 * buffer, interpreting chunk-size lines, chunk payload, and the required CR/LF
	 * delimiters as defined by the HTTP/1.1 Chunked Transfer Protocol.
	 *
	 * The state machine transitions between:
	 * - READING_CHUNK_SIZE: parse the hexadecimal chunk size from the stream.
	 * - PENDING_CHUNK_START_LF: wait for the LF that terminates the chunk-size line.
	 * - READING_CHUNK_DATA: consume exactly the announced number of data bytes for the current chunk and deliver them to the underlying consumer.
	 * - PENDING_CHUNK_END_CR: wait for the CR after a chunk's payload.
	 * - PENDING_CHUNK_END_LF: wait for the LF that completes the CRLF sequence after a chunk.
	 *
	 * The function may be called multiple times with partial chunk boundaries; it
	 * maintains parsing progress across invocations via the transfer-state fields
	 * in the provided context.
	 *
	 * @param ptr pointer to buffer containing the received data
	 * @param numBytes number of valid bytes in the buffer
	 * @param userdata CurlCallbackContext pointer or user-defined data associated
	 *        with this transfer
	 *
	 * @return None
	 */
	void chunked_write_callback( const char *ptr, size_t numBytes, void *userdata );

	/**
	 * @fn HandleSSLProgressCallback
	 * @brief HandleSSLProgressCallback - Process progress callback from CURL
	 *
	 * @param clientp app-specific as optionally set with CURLOPT_PROGRESSDATA
	 * @param dltotal total bytes expected to download
	 * @param dlnow downloaded bytes so far
	 * @param ultotal total bytes expected to upload
	 * @param ulnow uploaded bytes so far
	 * @retval negative value to abort, zero otherwise
	 */
	int HandleSSLProgressCallback ( void *clientp, double dltotal, double dlnow, double ultotal, double ulnow );

	/**
	 * @fn HandleSSLHeaderCallback
	 * @brief HandleSSLHeaderCallback - Hanlde header callback from SSL
	 *
	 * @param ptr pointer to buffer containing the data
	 * @param size size of the buffer
	 * @param nmemb number of bytes
	 * @param user_data  CurlCallbackContext pointer
	 * @retval returns size * nmemb
	 */
	size_t HandleSSLHeaderCallback ( const char *ptr, size_t size, size_t nmemb, void* userdata );

	void UpdateUseSinglePipeline();

	/**
	 * @brief To update the max DASH DRM sessions supported in AAMP
	 */
	void UpdateMaxDRMSessions();

	/**
	 * @brief EnableEventProfiling - Apply the current event profiling config to AampEventManager.
	 *        Reads eAAMPConfig_EnableEventProfiling and eAAMPConfig_EventProfilingThresholdMs
	 *        from the active config and forwards them to the event manager.
	 *        Called on construction and whenever InitAAMPConfig updates these settings.
	 */
	void EnableEventProfiling();

	/**
	 * @brief To add profile to blacklisted profile list
	 */
	void AddToBlacklistedProfiles(const StreamBlacklistProfileInfo &info)
	{
		mBlacklistedProfiles.push_back(info);
	}

	/**
	 * @brief To get the blacklisted profiles
	 */
	const std::vector<StreamBlacklistProfileInfo>& GetBlacklistedProfiles()
	{
		return mBlacklistedProfiles;
	}

	/**
	 *     @fn GetHarvestRemainingFragmentCount
	 *     @return int of remaining fragments to be harvested. 0 when harvest is complete.
	 */
	int GetHarvestRemainingFragmentCount()
	{
		return mHarvestCountLimit;
	}

	AampMPDDownloader *GetMPDDownloader()
	{
		return mMPDDownloaderInstance;
	}

	/**
	 * @fn GetVideoPlaybackQuality
	 * @return video playback quality data string.
	 */
	std::string GetVideoPlaybackQuality(void);

	/**
	 * @brief Get last downloaded manifest file for DASH
	 * @return last downloaded manifest data
	 */
	void GetLastDownloadedManifest(std::string& manifestBuffer);

	 /**
	 * @fn IsGstreamerSubsEnabled
	 * @brief to check gstsubtec flag and vttcueventlistener
	 *
	 * @return bool - true if gstsubtec flag enabled and vttcueevent listener not registered.
	 */
	bool IsGstreamerSubsEnabled(void);

	/**
	 * @brief Signal the clock to subtitle module
	 * @return - true indicating successful operation in sending the clock update
	 */
	bool SignalSubtitleClock( void );

	/**
	  * @fn ReleaseDynamicDRMToUpdateWait
	  * @brief To release mWaitForDynamicDRMToUpdate condition wait.
	  *
	  * @param Void
	  */
	void ReleaseDynamicDRMToUpdateWait();

	/**
	  * @fn GetLiveOffsetMs
	  *
	  * @param Void
	  * @return double, live offset value in ms
	  */
	double GetLiveOffsetMs() { return mLiveOffset * 1000; }

	/**
	  * @fn GetStreamPositionMs
	  *
	  * @return double, current position in the stream
	  */
	double GetStreamPositionMs();

	/**
	  * @fn IsAtLivePoint
	  *
	  * @param Void
	  * @return bool, true if stream is playing at live point
	  */
	bool IsAtLivePoint();

	 /*
	  * @brief Get the TSB Session manager instance
	  * @return AampTSBSessionManager instance
	  */
	AampTSBSessionManager *GetTSBSessionManager();

	/**
	 * @brief Set AAMP local TSB flag
	 */
	void SetLocalAAMPTsb(bool value)
	{
		mLocalAAMPTsb = value;
		AAMPLOG_INFO("Local AAMP TSB %d", mLocalAAMPTsb);
	}

	/**
	 * @brief Is AAMP local TSB enabled/disabled
	 */
	bool IsLocalAAMPTsb()
	{
		return mLocalAAMPTsb;
	}

	/**
	 * @brief Is AAMP local TSB enabled/disabled from config
	 */
	bool IsLocalAAMPTsbFromConfig()
	{
		return mLocalAAMPTsbFromConfig;
	};

	/**
	 * @brief Set AAMP local TSB injection flag
	 */
	void SetLocalAAMPTsbInjection(bool value);

	/**
	 * @brief Is AAMP local TSB injection enabled/disabled
	 */
	bool IsLocalAAMPTsbInjection();

	/**
	 * @brief Clear Local AAMP TSB injection flag if there are no media tracks playing from TSB
	 */
	void UpdateLocalAAMPTsbInjection();

	/**
	 * @brief Increase Buffer value dynamically according to Max Profile Bandwidth to accommodate Larger Buffers
	 */
	void IncreaseGSTBufferSize();

	/**
	 * @brief Set to pause on next playback start
	 * @param[in] enable - Flag to set whether enabled
	 */
	void SetPauseOnStartPlayback(bool enable);

	/**
	 * @brief Send MonitorAvEvent
	 * @details This function sends a MonitorAVStatusEvent to the event manager.
	 * It is used to monitor the audio and video status during playback.
	 * It is called when the playback is enabled (mbPlayEnabled is true).
	 * @param[in] status - Current MonitorAV status
	 * @param[in] videoPositionMS - video position in milliseconds
	 * @param[in] audioPositionMS - audio position in milliseconds
	 * @param[in] timeInStateMS - time in state in milliseconds
	 * @param[in] droppedFrames - dropped frames count
	 */
	void SendMonitorAvEvent(const std::string &status, int64_t videoPositionMS, int64_t audioPositionMS, uint64_t timeInStateMS, uint64_t droppedFrames);

	/**
	 * @brief Determines if decrypt should be called on clear samples
	 * @return Flag to indicate if should decrypt
	 */
	bool isDecryptClearSamplesRequired();

	/**
	 * @fn getStringForErrorType
	 * @brief Retrieves a human-readable error string for a given playback error type.
	 *
	 * @param[in] errorType - Errortype of PlaybackErrorType enum.
	 * @return A constant character pointer to the error string corresponding to the provided error type.
	 */
	const char* getStringForPlaybackError(PlaybackErrorType errorType);

	/**
	 *	@fn CalculateTrickModePositionEOS
	 *		- this function only works for (rate > 1) - see priv_aamp.cpp
	 * @brief Calculates the trick mode EOS position
	 * This function only works for (rate > 1)
	 *	@return void
	 */
	void CalculateTrickModePositionEOS(void);

	/**
	 * @fn GetAampTrackWorkerManager
	 * @brief Get the AampTrackWorkerManager instance
	 *
	 * @return AampTrackWorkerManager instance
	 */
	std::shared_ptr<aamp::AampTrackWorkerManager> GetAampTrackWorkerManager() { return mAampTrackWorkerManager; }


	/**
	 * @fn GetLivePlayPosition
	 *
	 * @brief Get current live play stream position.
	 * This is the live edge of the stream minus a configurable offset.
	 *
	 * @retval current live play position of the stream in seconds.
	 */
	 double GetLivePlayPosition(void);

	/**
	 * @fn GetFormatPositionOffsetInMSecs
	 * @brief API to get the offset value in msecs for the position values to be reported.
	 * @return Offset value in msecs
	 */
	double GetFormatPositionOffsetInMSecs();

	/**
	 * @fn SetStreamCaps
	 * @brief Set stream capabilities based on codec info
	 *
	 * @param[in] type - Media type
	 * @param[in] codecInfo - Codec information
	 */
	void SetStreamCaps(AampMediaType type, MediaCodecInfo&& codecInfo);
	/**
	 * @brief Set encryption state for the specified media track
	 * @param[in] type - Media track type
	 * @param[in] isEncrypted - true if the track is encrypted
	 */
	void SetTrackEncrypted(AampMediaType type, bool isEncrypted);

	/**
	 * @fn GetMediaCodecInfo
	 * @brief Build codec information for pipeline configuration
	 *
	 * @param[in] type - Media track type
	 * @return Codec information including format and encryption state
	 */
	MediaCodecInfo GetMediaCodecInfo(AampMediaType type);

	/**
	 * @fn GetStreamCodecInfo
	 * @brief Build codec information for video/audio/subtitle tracks
	 *
	 * @return Stream codec information used for sink Configure calls
	 */
	StreamCodecInfo GetStreamCodecInfo();

	/**
	 * @fn QueueProtectionEvent
	 * @brief Forward in-band PSSH data (parsed from an MP4 container) to the stream sink
	 *
	 * @param[in] type - Media type
	 * @param[in] protectionEvents - Protection system data (systemID + pssh blob) extracted from the MP4 container
	 */
	void QueueProtectionEvent(AampMediaType type, const std::vector<MediaProtectionInfo>& protectionEvents);

	/**
	 * @fn GetBufferedDurationSecs
	 * @brief Get the buffered duration in seconds
	 * @return Buffered duration in seconds
	 */
	double GetBufferedDurationSecs();

	/**
	 * @fn GetVideoBufferedDurationSecs
	 * @brief Get video buffered duration in seconds
	 * @return Video buffered duration in seconds
	 */
	double GetVideoBufferedDurationSecs();

	/**
	 * @fn GetAudioBufferedDurationSecs
	 * @brief Get audio buffered duration in seconds
	 * @return Audio buffered duration in seconds
	 */
	double GetAudioBufferedDurationSecs();

	/**
	 * @brief Enable or disable rate correction in latency monitor
	 * @param enabled - true to enable rate correction, false to disable
	 */
	void EnableLatencyMonitor(bool enable);

	/**
	 * @brief Check whether the accumulated latency increment from rebuffering
	 * events exceeds the trickplay-unblock threshold
	 *
	 * When true, fast-forward trickplay should be permitted even at live point
	 * so the player can catch up to the live edge.
	 *
	 * @return true if accumulated latency exceeds the threshold, false otherwise.
	 */
	bool IsLatencyExceedingTrickplayThreshold() const;
	
	/**
	 * @brief Returns true if latency monitor rate correction is currently enabled
	 */
	bool IsLatencyMonitorEnabled() const;


	/**
	 * @brief Check if an ad is currently playing
	 * @return true if an ad is playing, false otherwise
	 */
	bool IsAdPlaying();


protected:
	/**
	 * @brief Construct an instance that owns its session configuration.
	 *
	 * For PlayerInstanceAAMP, which has to prepare the configuration before its engine base exists.
	 *
	 * @param[in] ownedConfig Session configuration, not null; this instance takes ownership
	 */
	explicit PrivateInstanceAAMP(std::unique_ptr<AampConfig> ownedConfig);

	/**
	 * @brief Check if chunk download should be aborted early based on transfer rate
	 * @param context Curl callback context
	 * @retval true if chunk download should be aborted
	 */
	bool CheckForChunkEarlyAbort(CurlCallbackContext *context);

	/**
	 *   @fn IsWideVineKIDWorkaround
	 *   @brief workaround for non-compliant partner content
	 *
	 *   @param[in] url - url info
	 *   @return true/false
	 */
	bool IsWideVineKIDWorkaround(const std::string url);

	/**
	 *   @brief Load the configuration lazily
	 *
	 *   @return void
	 */
	void LazilyLoadConfigIfNeeded(void);
	/**
	 *   @fn ExtractServiceZone
	 *   @brief updates mServiceZone (service zone) member with string extracted from locator &sz URI parameter
	 *   @param  url - stream url with vss service zone info as query string
	 *   @return std::string
	 */
	void ExtractServiceZone(std::string url);

	/**
	 *   @brief Schedule Event
	 *
	 *   @param[in]  e - Pointer to the event descriptor
	 *   @return void
	 */
	void ScheduleEvent(struct AsyncEventDescriptor* e);

	/**
	 * @fn DeliverAdEvents
	 * @brief Deliver all pending Ad events to JSPP
	 *
	 * @param[in] immediate - flag to deliver ad events immediately
	 * @param[in] positionMs - position in milliseconds
	 *
	 * @return void
	 */
	void DeliverAdEvents(bool immediate=false, double positionMs = -1);

	/**
	 *   @fn GetContentTypString
	 *   @brief Set Content Type
	 *
	 *   @return string
	 */
	std::string GetContentTypString();

	/**
	 * @fn ExtractDrmInitData
	 * @brief Extract DRM init data from the provided URL
	 *        If present, the init data will be removed from the returned URL
	 *        and provided as a separate string
	 *
	 * @return tuple containing the modified URL and DRM init data
	 */
	const std::tuple<std::string, std::string> ExtractDrmInitData(const char *url);

	/**
	 *   @brief Set local configurations to variables
	 *
	 *   @return void
	 */
	void ConfigureWithLocalOptions();

	/**
	 *   @brief Check if discontinuity processed in all tracks
	 *
	 *   @return true if discontinuity processed in all track
	 */
	bool DiscontinuitySeenInAllTracks();

	/**
	 *   @fn DiscontinuitySeenInAnyTracks
	 *   @brief Check if discontinuity processed in any track
	 *
	 *   @return true if discontinuity processed in any track
	 */
	bool DiscontinuitySeenInAnyTracks();

	/**
	 *   @fn HasSidecarData
	 *   @brief check if sidecar data available
	 *
	 *   @return true if sidecar data available
	 */
	bool HasSidecarData();

	/**
	 *   @fn GetCurlInstanceForURL
	 *
	 *   @return Get curl instance for the url from curlstore
	 */
	CURL *GetCurlInstanceForURL(std::string &remoteUrl,unsigned int curlInstance) ;

	/**
	 * @fn prepareManifestDownloadConfig
	 * @brief Prepare the manifest download configuration.
	 *
	 * This function prepares the configuration for downloading the manifest file.
	 *
	 * @return shared ptr of ManifestDownloadConfig
	 */
	std::shared_ptr<ManifestDownloadConfig> prepareManifestDownloadConfig();

	/**
	 * @brief  Updates the PTS offset with the given value
	 *
	 * @param value New value of the PTS offset
	 */
	void UpdatePTSOffsetFromTune(double value, bool is_set = false);

	/**
	 * @brief Provides the value of the currently cached PTS offset from tune
	 *
	 * @return The current value of the PTS cache
	 */
	double GetPTSOffsetFromTune() const { return m_PTSOffsetFromTune.load(); }

	/**
	 * @brief Notify reached paused when starting playback into paused state
	 *
	 */
	void NotifyPauseOnStartPlayback(void);

	/**
	 *   @brief Get output format of stream.
	 *
	 *   @param[out]  primaryOutputFormat - format of primary track
	 *   @param[out]  audioOutputFormat - format of audio track
	 *   @param[out]  subtitleOutputFormat - format of subtitle  track
	 *   @return void
	 */
	void GetStreamFormat(StreamOutputFormat &primaryOutputFormat, StreamOutputFormat &audioOutputFormat, StreamOutputFormat &subtitleOutputFormat);

	/**
	 * @brief Build the latency configuration for the latency monitor
	 * The configuration will be built based on the current stream and player state.
	 */
	void BuildLatencyConfig(LatencyConfig &config);

	/**
	 * @brief Start the latency monitor if conditions are met (live, at live point, normal rate, config enabled).
	 * If the latency monitor is already running, it will just enable the rate correction.
	 * If the conditions are not met, the latency monitor will not be started.
	 */
	void StartLatencyMonitor();

	/**
	 * @brief Stop the latency monitor.
	 * Safe to call when the monitor is already stopped.
	 */
	void StopLatencyMonitor();

	std::mutex mPausePositionLifecycleMutex;			// Serializes start/stop/join of the PausePositionMonitoring thread
	std::mutex mPausePositionMonitorMutex;				// Mutex lock for PausePosition condition variable
	std::condition_variable mPausePositionMonitorCV;	// Condition Variable to signal to stop PausePosition monitoring
    std::thread mPausePositionMonitoringThreadID;			// Thread Id of the PausePositionMonitoring thread
	TuneType mTuneType;
	int m_fd;
	bool mIsLive;				// Flag to indicate manifest type.
	bool mIsLiveStream;			// Flag to indicate stream type, keeps history if stream was live earlier.
	bool mIsAudioContextSkipped;		// Flag to indicate Audio playcontext creation is skipped.
	bool mLogTune;				//Guard to ensure sending tune  time info only once.
	bool mFirstProgress;				//Log first progress event.
	bool mTuneCompleted;
	bool mFirstTune;			//To identify the first tune after load.
	int mfirstTuneFmt;			//First Tune Format HLS(0) or DASH(1)
	int  mTuneAttempts;			//To distinguish between new tune & retries with redundant over urls.
	long long mPlayerLoadTime;
	std::atomic<AAMPPlayerState> mState;  //Changed to atomic as there are cross thread accesses.
	long long lastPtsErrorTimeMs[AAMP_TRACK_COUNT];
	bool mbTrackDownloadsBlocked[AAMP_TRACK_COUNT];
	DrmHelperPtr mCurrentDrm;
	int  mPersistedProfileIndex;
	bool mProcessingDiscontinuity[AAMP_TRACK_COUNT];
	bool mIsDiscontinuityIgnored[AAMP_TRACK_COUNT];
	bool mDiscontinuityTuneOperationInProgress;
	ContentType mContentType;
	bool mTunedEventPending;
	bool mSeekOperationInProgress;
	bool mTrickplayInProgress;
	AampTrickplayTransitionProfiler mTrickplayTransitionProfiler;	/**< stage timings of the SetRate() transition in progress */
	AampDeferredSpeedChange mDeferredSpeedChange;		/**< speed changed event held back until the first trickplay fragment is injected */

	/**
	 * @fn NotifySpeedChangedInternal
	 * @brief Apply a speed change (state, subtitles, CC, DRM) and send or defer the speed changed event
	 *
	 * @param[in] rate - New speed
	 * @param[in] changeState - true if state change to be done, false otherwise
	 * @param[in] sendEvent - called where AAMP_EVENT_SPEED_CHANGED is due, to send or defer it. Only this
	 *                        runs under the deferral lock: the state change delivers AAMP_EVENT_STATE_CHANGED
	 *                        synchronously, and a listener may call back into the player.
	 * @return void
	 */
	void NotifySpeedChangedInternal(float rate, bool changeState, const std::function<void()> &sendEvent);
	std::map<guint, bool> mPendingAsyncEvents;
	std::unordered_map<std::string, std::vector<std::string>> mCustomHeaders;
	bool mIsFirstRequestToFOG;
	// VSS license parameters
	std::string mServiceZone;         	/**< part of url */
	std::string  mVssVirtualStreamId; 	/**< part of manifest file */
	std::string mPlaybackMode;        	/**< linear or VOD or any other type */
	bool mTrackInjectionBlocked[AAMP_TRACK_COUNT];
	CVideoStat * mVideoEnd;
	std::string  mTraceUUID;          	/**< Trace ID unique to tune */
	double mTimeToTopProfile;
	double mTimeAtTopProfile;
	unsigned long long mVideoBasePTS;
	double mPlaybackDuration; 		/**< Stores Total of duration of VideoDownloaded, it is not accurate playback duration but best way to find playback duration */
	std::unordered_map<std::string, std::vector<std::string>> mCustomLicenseHeaders;
	std::string mAppName;
	PreCacheUrlList mPreCacheDnldList;
	bool mProgressReportFromProcessDiscontinuity; /** flag denotes if progress reporting is in execution from ProcessPendingDiscontinuity*/
	AampEventManager *mEventManager;
	AampCacheHandler *mAampCacheHandler;

	int mMinInitialCacheSeconds; 		/**< Minimum cached duration before playing in seconds*/
	std::string mDrmInitData; 		/**< DRM init data from main manifest URL (if present) */
	bool mFragmentCachingRequired; 		/**< True if fragment caching is required or ongoing */
	std::recursive_mutex mFragmentCachingLock; 	/**< To sync fragment initial caching operations */
	bool mPauseOnFirstVideoFrameDisp; 	/**< True if pause AAMP after displaying first video frame */
	bool mPauseOnFirstVideoFrameCancelled; /**< True if a resume cancelled mPauseOnFirstVideoFrameDisp before the first frame was displayed */
//	AudioTrackInfo mPreferredAudioTrack; 	/**< Preferred audio track from available tracks in asset */
	TextTrackInfo mPreferredTextTrack; 	/**< Preferred text track from available tracks in asset */
	bool mFirstVideoFrameDisplayedEnabled; 	/**< Set True to enable call to NotifyFirstVideoFrameDisplayed() from Sink */
	unsigned int mManifestRefreshCount; 	/**< counter which keeps the count of manifest/Playlist success refresh */

	guint mAutoResumeTaskId;		/**< handler id for auto resume idle callback */
	AampScheduler *mScheduler; 		/**< instance to schedule async tasks */
	std::recursive_mutex mEventLock; 		/**< lock for operation on mPendingAsyncEvents */
	int mEventPriority; 			/**< priority for async events */
	std::recursive_mutex mStreamLock; 		/**< Mutex for accessing mpStreamAbstractionAAMP */
	int mHarvestCountLimit;			/**< Harvest count */
	int mHarvestConfig;			/**< Harvest config */
	std::unique_ptr<mp4demux::Mp4Demux> mVideoIntegrityValidator; /**< Persistent Mp4Demux for video-track integrity monitoring */
	std::unique_ptr<mp4demux::Mp4Demux> mAudioIntegrityValidator; /**< Persistent Mp4Demux for audio-track integrity monitoring */
	int mCCId;
	AampLLDashServiceData mAampLLDashServiceData; /**< Low Latency Service Configuration Data */
	bool bLowLatencyServiceConfigured;
	bool bLLDashAdjustPlayerSpeed;
	double mLLDashCurrentPlayRate; 		/**<Low Latency Current play Rate */
	uint32_t vidTimeScale;
	uint32_t audTimeScale;
	uint32_t subTimeScale;
	struct SpeedCache speedCache;
	bool bLowLatencyStartABR;
	bool mLiveOffsetAppRequest;
	long mCurrentLatencyMs;         /**< Current latency in milliseconds */
	long mEncoderDelay;         /**< PRT-derived clock offset (ms) added to live latency */
	bool mApplyVideoRect; 			/**< Status to apply stored video rectangle */
	bool mApplyContentRestriction;		/**< Status to apply content restriction */
	videoRect mVideoRect;
	std::unique_ptr<char[]> mData;
	std::string mTextStyle;
	std::vector<StreamBlacklistProfileInfo> mBlacklistedProfiles;
	//std::vector<ProfilerBucketType> cachedMediaBucketTypes;
	AampMPDDownloader *mMPDDownloaderInstance;

	std::atomic<double> m_PTSOffsetFromTune {0.}; /**< PTS offset cache from Tune, is reset only on a `Stop` */

	std::mutex  mDiscoCompleteLock; 					/**< Lock the period jump if discontinuity already in progress */
	std::condition_variable mWaitForDiscoToComplete;	/**< Conditional wait for period jump */
	bool mIsPeriodChangeMarked; 						/**< Mark if a period change occurred */

	std::string mSessionId;		/**< ID of the current session as set by the player */
	AampTSBSessionManager *mTSBSessionManager;
	bool mLocalAAMPInjectionEnabled;					/**< Injecting segments from AAMP Local TSB */
	bool mLocalAAMPTsb;									/**< AAMP Local TSB enabled for the current channel
															(localTSBEnabled and enablePTSReStamp enabled, and playing linear DASH content) */
	bool mbPauseOnStartPlayback;						/**< Start playback in paused state */

	std::mutex mPreProcessLock;
	bool mIsChunkMode;		/** LLD ChunkMode */
	std::shared_ptr<aamp::AampTrackWorkerManager> mAampTrackWorkerManager;
	bool mLocalAAMPTsbFromConfig;						/**< AAMP TSB enabled in the configuration, regardless of the current channel */
	std::unique_ptr<AampLatencyMonitor> mLatencyMonitor; /**< Unified live latency monitor */
	std::atomic<bool> mTuneMetricDataPending{false}; /**< True when mTuneTimeMetricData has been populated and not yet consumed */
	std::string mTuneTimeMetricData{}; /**< JSON string containing data for tune time metrics */

private:
	/**
	 * @brief Single source of truth for which format/content-type combinations support
	 *        early async-tune abort.  Both IsAsyncTuneAbortSupported() and the
	 *        manifest-URL overload of IsAsyncTuneAbortRequired() delegate here so that
	 *        the criteria stay in sync automatically.
	 *
	 * @param[in] format  - media format to evaluate
	 * @param[in] type    - content type to evaluate
	 * @param[in] tuneType    - tune type to evaluate
	 * @return bool true if async abort is supported for the given format/type
	 */
	bool IsAsyncTuneSupportedForType(MediaFormat format, ContentType type, TuneType tuneType) const;

	/**
	 * @brief Play from the start of the TSB
	 */
	void PlayFromTsbStart();

	/**
	 * @brief Set track data for CMCD data collection
	 *
	 * @param mediaType Type of media track (video or audio)
	 */
	void SetCMCDTrackData(AampMediaType mediaType);
	/**
	 * @brief Get the current video bitrate without waiting for the stream lock.
	 * @return Current bitrate, or 0 if the lock or stream abstraction is unavailable.
	 */
	BitsPerSecond GetVideoBitrateNonBlocking();
	std::vector<float> getSupportedPlaybackSpeeds(void);
	bool IsFogUrl(const char *mainManifestUrl);

	/**
	 *   @fn SetVideoMuteInternal
	 *   @brief Set video mute state, internal method
	 *
	 *   @param[in] muted - muted or unmuted
	 *   @return void
	 */
	void SetVideoMuteInternal(bool muted);

	/**
	 *   @fn SetSubtitleMuteInternal
	 *   @brief Set subtitle mute state, internal method
	 *
	 *   @param[in] muted - muted or unmuted
	 *   @return void
	 */
	void SetSubtitleMuteInternal(bool muted);

	/**
	 *   @fn SubtitlesMuted
	 *   @brief Decide whether subtitles should currently be hidden: the app muted them, video is
	 *          muted, or a VOD stitched ad is playing. Ad periods carry no subtitles, so cues of a
	 *          content text segment that straddles the ad splice would otherwise display against the ad.
	 *          The stitched ad state is the one found by the latest progress tick, so this can be called
	 *          from tune and seek flows without querying the position.
	 *
	 *   @return true if subtitles should be muted
	 */
	bool SubtitlesMuted();

	/**
	 *   @fn SetCCStatusInternal
	 *   @brief Set CC visibility on/off according to the current values of
	 *          video_muted and subtitle_muted.
	 */
	void SetCCStatusInternal(void);
};
#endif // PRIVAAMP_H
