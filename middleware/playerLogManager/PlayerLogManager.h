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
#ifndef PLAYER_LOG_MANAGER_H
#define PLAYER_LOG_MANAGER_H

/**
 * @file PlayerLogManager.h
 * @brief Log manager for Player Interface
 */


#include <string>
#include <vector>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cstdint>

/**
 * Tune profile window.
 *
 * A window is open while PIIsTuneProfileActive() is true. It is opened either by
 * PITuneProfileBegin() (the application's tune-start marker, "aamp_tune") or by the
 * pipeline configure step, and closed by PITuneProfileEnd() (the application's "TuneEnd"
 * marker) or by first frame. Windows nest; when the last one closes, a report of all
 * time spent inside middleware during the window is logged with the "PI_PERF" prefix.
 */
void PIStartTuneProfile();
void PIStopTuneProfile();
bool PIIsTuneProfileActive();
bool PIIsProfileAlwaysOn();
void PISetProfileAlwaysOn(bool alwaysOn);

/** @brief Opens a tune window at the application's tune-start marker. Restarts an already open one. */
void PITuneProfileBegin(const char* label);
/** @brief Closes the window opened by PITuneProfileBegin() at the application's tune-end marker. */
void PITuneProfileEnd(const char* result);
/** @brief Logs a tune-relative event while a tune profile window is active. */
void PILogTuneProfileEvent(const char* event, const char* detail = "");
/**
 * @brief Adds one sample to a named per-tune counter (reported as COUNTER: calls, sum, avg, max).
 *        Use it for hot paths that must not log every call (decrypt, appsrc push, need-data).
 * @return the number of samples recorded so far in this tune window including this one, or 0 when no tune is being profiled
 */
unsigned PITuneProfileCount(const char* name, double value = 0.0);

/**
 * @brief Handle for one measured middleware scope, see PIProfileScopeEnter().
 */
struct PIScopeToken
{
	unsigned epoch = 0;
	long long startNs = 0;
	long long startCpuNs = 0;
	bool tracked = false;
	bool callout = false;
};
/**
 * @brief Starts timing a scope on the calling thread; name must outlive the scope (use a literal).
 * @param callout true when the scope runs application code called back from middleware; its time is
 *        listed in the report but excluded from the middleware total.
 */
PIScopeToken PIProfileScopeEnter(const char* name, bool callout = false);
/** @brief Ends the scope and adds it to the current tune window's call tree and API table. */
void PIProfileScopeExit(const PIScopeToken& token);

#ifdef ENABLE_RDKPERF
#include <optional>
#include <rdk_perf.h>
/**
 * @brief Scoped RDKPerf timer, recorded only while a tune is being profiled
 *        or when PLAYER_RDKPERF_ALWAYS=1 is set in the environment.
 *
 * Besides the RDKPerf node, every scope inside a tune window is accumulated by the
 * middleware tune profiler. The outermost scope on a thread is a middleware entry
 * point (API); its duration is the time middleware consumed for that call.
 */
class PIProfileScope
{
public:
	PIProfileScope(const char* name, bool active, bool callout = false)
	{
		if (active || PIIsProfileAlwaysOn())
		{
			mPerf.emplace(name);
		}
		mToken = PIProfileScopeEnter(name, callout);
	}
	explicit PIProfileScope(const char* name) : PIProfileScope(name, PIIsTuneProfileActive())
	{
	}
	~PIProfileScope()
	{
		PIProfileScopeExit(mToken);
	}
	PIProfileScope(const PIProfileScope&) = delete;
	PIProfileScope& operator=(const PIProfileScope&) = delete;

private:
	PIScopeToken mToken;
	std::optional<RDKPerf> mPerf;
};
#define PI_PROFILE_CONCAT_(a, b) a##b
#define PI_PROFILE_CONCAT(a, b) PI_PROFILE_CONCAT_(a, b)
#define PI_PROFILE_SCOPE(name) PIProfileScope PI_PROFILE_CONCAT(piProfileScope, __LINE__)(name)
#define PI_PROFILE_SCOPE_IF(name, active) PIProfileScope PI_PROFILE_CONCAT(piProfileScope, __LINE__)((name), (active))
#define PI_PROFILE_GST_CALL(name, ...) ([&]() { PIProfileScope PI_PROFILE_CONCAT(piProfileGstCall, __LINE__)("gst_api::" name); return __VA_ARGS__; }())
#define PI_PROFILE_GST_CALL_IF(name, active, ...) ([&]() { PIProfileScope PI_PROFILE_CONCAT(piProfileGstCall, __LINE__)("gst_api::" name, (active)); return __VA_ARGS__; }())
/* Application code called back from middleware: reported, but not counted as middleware time. */
#define PI_PROFILE_CALLOUT(name) PIProfileScope PI_PROFILE_CONCAT(piProfileScope, __LINE__)((name), PIIsTuneProfileActive(), true)
#else
#define PI_PROFILE_SCOPE(name) do {} while (0)
#define PI_PROFILE_SCOPE_IF(name, active) do {} while (0)
#define PI_PROFILE_GST_CALL(name, ...) (__VA_ARGS__)
#define PI_PROFILE_GST_CALL_IF(name, active, ...) (__VA_ARGS__)
#define PI_PROFILE_CALLOUT(name) do {} while (0)
#endif

/**
 * @brief Log level's of Middleware
 */
enum MW_LogLevel
{
        mLOGLEVEL_TRACE,    /**< Trace level */
        mLOGLEVEL_DEBUG,        /**< Debug level */
        mLOGLEVEL_INFO,     /**< Info level */
        mLOGLEVEL_WARN,     /**< Warn level */
        mLOGLEVEL_MIL,      /**< Milestone level */
        mLOGLEVEL_ERROR,    /**< Error level */
};

/**
 * @class PlayerLogManager 
 * @brief PlayerLogManager Class
 */
class PlayerLogManager 
{
public :
	static MW_LogLevel mwLoglevel;
	static bool locked;
	static bool disableLogRedirection;		/**<  disables log re-direction to journal or ethan log apis and uses vprintf - used by simulators */
	static bool enableEthanLogRedirection;  /**<  Enables Ethan log redirection which uses Ethan lib for logging */

	/**
	 * @brief Sets the externals logger information.
	 *
	 * @param[in] logRedirectStatus Status of log redirection.
	 * @param[in] ethanLogStatus Status of Ethan logging.
	 * @param[in] level Log level.
	 * @param[in] lock Lock status.
	 */	
	static void SetLoggerInfo(bool logRedirectStatus, bool ethanLogStatus, int level, bool lock)
	{
		PlayerLogManager::disableLogRedirection = logRedirectStatus;
		PlayerLogManager::enableEthanLogRedirection = ethanLogStatus;
		PlayerLogManager::setLogLevel(MW_LogLevel(level));
		PlayerLogManager::lockLogLevel(lock);
	}

	/**
	 * @fn isLogLevelAllowed
	 *
	 * @param[in] chkLevel - log level
	 * @retval true if the log level allowed for print mechanism
	 */
	static bool isLogLevelAllowed(MW_LogLevel chkLevel)
	{
		return (chkLevel>=mwLoglevel);
	}
	/**
	 * @fn setLogLevel
	 *
	 * @param[in] newLevel - log level new value
	 * @return void
	 */
	static void setLogLevel(MW_LogLevel newLevel)
	{
		if( !locked )
		{
			mwLoglevel = newLevel;
		}
	}
	/**
	 * @brief lock or unlock log level.  This allows (for example) logging to be locked to info or trace, so that "more verbose while tuning, less verbose after tune complete" behavior doesn't override desired log level used for debugging.  This is also used as part of aampcli "noisy" and "quiet" command handling.
	 * 
	 * @param lock if true, subsequent calls to setLogLevel will be ignored
	 */
	static void lockLogLevel( bool lock )
	{
		locked = lock;
	}
        /**     
         * @fn getHexDebugStr
         */     
        static std::string getHexDebugStr(const std::vector<uint8_t>& data)
        {  
                std::ostringstream hexSs;
                hexSs << "0x";
                hexSs << std::hex << std::uppercase << std::setfill('0');
                std::for_each(data.cbegin(), data.cend(), [&](int c) { hexSs << std::setw(2) << c; });
                return hexSs.str();
        }

};
/**
 * @fn DumpBinaryBlob
 *
 * @param[in] ptr to the buffer
 * @param[in] len length of buffer
 *
 * @return void
 */
void DumpBinaryBlob(const unsigned char *ptr, size_t len);
/**
 * @fn logprintf
 * @param[in] format - printf style string
 * @return void
 */
extern void logprintf(MW_LogLevel logLevelIndex, const char* func, int line, const char *format, ...) __attribute__ ((format (printf, 4, 5)));

#define MW_CLI_TIMESTAMP_PREFIX_MAX_CHARS 20
#define MW_CLI_TIMESTAMP_PREFIX_FORMAT "%u.%03u: "

#define MW_LOG( LEVEL, FORMAT, ... ) \
do{\
if( (LEVEL) >= PlayerLogManager::mwLoglevel ) \
{ \
 logprintf( LEVEL, __FUNCTION__, __LINE__, FORMAT, ##__VA_ARGS__); \
}\
}while(0)

#ifdef MW_LOG_TRACE
// avoid compile time macro redefinition warnings due to defines in SubtecChannel.cpp
#undef MW_LOG_TRACE
#undef MW_LOG_DEBUG
#undef MW_LOG_INFO
#undef MW_LOG_WARN
#undef MW_LOG_MIL
#undef MW_LOG_ERR
#endif

/**
 * @brief Middleware logging defines, this can be enabled through setLogLevel() as per the need
 */
#define MW_LOG_TRACE(FORMAT, ...) MW_LOG(mLOGLEVEL_TRACE, FORMAT, ##__VA_ARGS__)
#define MW_LOG_DEBUG(FORMAT, ...) MW_LOG(mLOGLEVEL_DEBUG, FORMAT, ##__VA_ARGS__)
#define MW_LOG_INFO(FORMAT, ...)  MW_LOG(mLOGLEVEL_INFO, FORMAT, ##__VA_ARGS__)
#define MW_LOG_WARN(FORMAT, ...)  MW_LOG(mLOGLEVEL_WARN, FORMAT, ##__VA_ARGS__)
#define MW_LOG_MIL(FORMAT, ...)   MW_LOG(mLOGLEVEL_MIL, FORMAT, ##__VA_ARGS__)
#define MW_LOG_ERR(FORMAT, ...)   MW_LOG(mLOGLEVEL_ERROR, FORMAT, ##__VA_ARGS__)

#endif /* PLAYER_LOG_MANAGER_H */
