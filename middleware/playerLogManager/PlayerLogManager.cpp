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

/**
 * @file PlayerLogManager.cpp
 * @brief Interface Player logging mechanism source file
 */

#include <thread>
#include <sys/time.h>
#include <ctime>
#include <stdio.h>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <climits>
#include <map>
#include <mutex>
#include <algorithm>
#include <set>
#include "PlayerLogManager.h"
#include "PlayerUtils.h"

#ifdef USE_ETHAN_LOG
#include <ethanlog.h>
#else
// stubs for use if USE_ETHAN_LOG not defined
static void vethanlog(int level, const char *filename, const char *function, int line, const char *format, va_list ap){}
#define ETHAN_LOG_INFO 0
#define ETHAN_LOG_DEBUG 1
#define ETHAN_LOG_WARNING 2
#define ETHAN_LOG_ERROR 3
#define ETHAN_LOG_FATAL 4
#define ETHAN_LOG_MILESTONE 5
#endif

#ifdef USE_SYSTEMD_JOURNAL_PRINT
#include <systemd/sd-journal.h>
#else
// stub for OSX, where sd_journal_print not available
#define LOG_NOTICE 0
static void sd_journal_printv(int priority, const char *format, va_list arg ){
	size_t fmt_len = strlen(format);
	char *fmt_with_newline = (char *)malloc(fmt_len+2);
	if( fmt_with_newline )
	{
		memcpy( fmt_with_newline, format, fmt_len );
		fmt_with_newline[fmt_len++] = '\n';
		fmt_with_newline[fmt_len++] = 0x00;
		vprintf(fmt_with_newline,arg);
		free( fmt_with_newline );
	}
}
#endif

using namespace std;

static const char *mLogLevelStr[mLOGLEVEL_ERROR+1] =
{
        "TRACE", // mLOGLEVEL_TRACE
        "DEBUG", // mLOGLEVEL_DEBUG
        "INFO",  // mLOGLEVEL_INFO
        "WARN",  // mLOGLEVEL_WARN
        "MIL",   // mLOGLEVEL_MIL
        "ERROR", // mLOGLEVEL_ERROR
};

MW_LogLevel PlayerLogManager::mwLoglevel = mLOGLEVEL_WARN;
bool PlayerLogManager::locked = false;
bool PlayerLogManager::disableLogRedirection = false;
bool PlayerLogManager::enableEthanLogRedirection = false;

static std::hash<std::thread::id> std_thread_hasher;

// Sequential log counter for tracking missing log lines
static std::atomic<uint32_t> gMwLogCounter(0);
static std::atomic<uint32_t> gActiveTuneProfileCount(0);

std::size_t GetPlayerPrintableThreadID( void );

/*
 * Middleware tune profiler.
 *
 * Every PI_PROFILE_SCOPE inside a tune window is accumulated here, keyed by its call path
 * (e.g. "stream_setup > pipeline_create"). The outermost scope on a thread is a middleware
 * entry point; the union of those intervals across threads is the wall-clock time the
 * middleware was busy during the tune, independent of any application-side timing.
 */
namespace
{
	using SteadyClock = std::chrono::steady_clock;
	constexpr char kPathSeparator = '\x1f';
	constexpr size_t kMaxIntervals = 50000;
	constexpr size_t kMaxReportRows = 250;
	constexpr size_t kNoCalloutIndex = static_cast<size_t>(-1);
	std::atomic<unsigned long long> gNextApiCallId{1};
	std::atomic<unsigned long long> gNextGstApiCallId{1};

	long long NowNs()
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(SteadyClock::now().time_since_epoch()).count();
	}
	double ToMs(long long ns)
	{
		return static_cast<double>(ns) / 1e6;
	}

	struct ScopeStat
	{
		unsigned long long count = 0;
		long long totalNs = 0;
		long long maxNs = 0;
		long long minNs = LLONG_MAX;
		void Add(long long ns)
		{
			count++;
			totalNs += ns;
			maxNs = std::max(maxNs, ns);
			minNs = std::min(minNs, ns);
		}
	};

	struct ThreadStat
	{
		unsigned long long calls = 0;
		long long busyNs = 0;
	};

	using Intervals = std::vector<std::pair<long long, long long>>;

	struct ApiInterval
	{
		unsigned long long callId;
		std::string name;
		size_t threadId;
		long long startNs;
		long long endNs;
		bool clippedAtTuneEnd;
	};

	struct GstApiInterval
	{
		unsigned long long middlewareCallId;
		std::string middlewareApi;
		std::string parentScope;
		std::string gstApi;
		size_t threadId;
		long long startNs;
		long long endNs;
		bool clippedAtTuneEnd;
	};

	struct ActiveGstApiCall
	{
		unsigned long long middlewareCallId;
		std::string middlewareApi;
		std::string parentScope;
		std::string gstApi;
		size_t threadId;
		long long startNs;
	};

	struct ActiveApiCall
	{
		std::string name;
		size_t threadId;
		long long startNs;
		Intervals callouts;
	};

	struct StackEntry
	{
		const char* name;
		bool callout;
		unsigned long long apiCallId;
		size_t calloutIndex;
		unsigned long long gstApiCallId;
	};

	struct TuneProfileData
	{
		std::mutex mutex;
		std::atomic<unsigned> epoch{0};
		std::atomic<bool> beginMarkerOpen{false};
		std::string label;
		std::string result = "n/a";
		long long windowStartNs = 0;
		std::map<std::string, ScopeStat> paths;
		Intervals intervals;
		Intervals calloutIntervals;
		std::vector<ApiInterval> apiIntervals;
		std::vector<GstApiInterval> gstApiIntervals;
		std::map<unsigned long long, ActiveGstApiCall> activeGstApiCalls;
		std::map<unsigned long long, ActiveApiCall> activeApiCalls;
		std::map<size_t, ThreadStat> threads;
		bool intervalsTruncated = false;
	};

	TuneProfileData& Data()
	{
		static TuneProfileData data;
		return data;
	}

	/* Caller holds d.mutex. */
	void AppendInterval(TuneProfileData& d, Intervals& target, long long startNs, long long endNs)
	{
		if (target.size() < kMaxIntervals)
		{
			target.emplace_back(startNs, endNs);
		}
		else
		{
			d.intervalsTruncated = true;
		}
	}

	void AppendApiInterval(TuneProfileData& d, unsigned long long callId, const std::string& name,
		size_t threadId, long long startNs, long long endNs, bool clippedAtTuneEnd = false)
	{
		if (d.apiIntervals.size() < kMaxIntervals)
		{
			d.apiIntervals.push_back({callId, name, threadId, startNs, endNs, clippedAtTuneEnd});
		}
		else
		{
			d.intervalsTruncated = true;
		}
	}

	Intervals SubtractIntervals(long long startNs, long long endNs, Intervals excluded)
	{
		Intervals segments;
		std::sort(excluded.begin(), excluded.end());
		long long cursor = startNs;
		for (const auto& interval : excluded)
		{
			const long long excludedStart = std::max(startNs, interval.first);
			const long long excludedEnd = std::min(endNs, interval.second);
			if (excludedEnd <= cursor)
			{
				continue;
			}
			if (excludedStart > cursor)
			{
				segments.emplace_back(cursor, excludedStart);
			}
			cursor = std::max(cursor, excludedEnd);
		}
		if (endNs > cursor)
		{
			segments.emplace_back(cursor, endNs);
		}
		return segments;
	}

	std::vector<StackEntry>& ThreadScopeStack()
	{
		thread_local std::vector<StackEntry> stack;
		return stack;
	}

	/* Sorts and merges overlapping intervals. */
	Intervals MergeIntervals(Intervals v)
	{
		std::sort(v.begin(), v.end());
		Intervals merged;
		for (const auto& iv : v)
		{
			if (merged.empty() || iv.first > merged.back().second)
			{
				merged.push_back(iv);
			}
			else
			{
				merged.back().second = std::max(merged.back().second, iv.second);
			}
		}
		return merged;
	}

	long long TotalNs(const Intervals& merged)
	{
		long long sum = 0;
		for (const auto& iv : merged)
		{
			sum += iv.second - iv.first;
		}
		return sum;
	}

	struct TreeNode
	{
		ScopeStat stat;
		std::map<std::string, TreeNode> children;
	};

	struct FlatStat
	{
		ScopeStat stat;
		long long selfNs = 0;
		bool isEntryPoint = false;
	};

	void InsertPath(TreeNode& root, const std::string& path, const ScopeStat& stat)
	{
		TreeNode* node = &root;
		size_t begin = 0;
		while (begin <= path.size())
		{
			size_t end = path.find(kPathSeparator, begin);
			if (end == std::string::npos)
			{
				end = path.size();
			}
			node = &node->children[path.substr(begin, end - begin)];
			begin = end + 1;
		}
		node->stat = stat;
	}

	long long ChildrenTotalNs(const TreeNode& node)
	{
		long long sum = 0;
		for (const auto& child : node.children)
		{
			sum += child.second.stat.totalNs;
		}
		return sum;
	}

	void Flatten(const TreeNode& node, int depth, std::map<std::string, FlatStat>& flat)
	{
		for (const auto& child : node.children)
		{
			FlatStat& f = flat[child.first];
			const ScopeStat& s = child.second.stat;
			f.stat.count += s.count;
			f.stat.totalNs += s.totalNs;
			f.stat.maxNs = std::max(f.stat.maxNs, s.maxNs);
			f.stat.minNs = std::min(f.stat.minNs, s.minNs);
			f.selfNs += std::max(0LL, s.totalNs - ChildrenTotalNs(child.second));
			f.isEntryPoint = f.isEntryPoint || (depth == 0 && child.first.compare(0, 8, "(client)") != 0);
			Flatten(child.second, depth + 1, flat);
		}
	}

	size_t gRowsPrinted = 0;

	void PrintTree(const TreeNode& node, int depth, long long windowNs)
	{
		std::vector<const std::pair<const std::string, TreeNode>*> sorted;
		for (const auto& child : node.children)
		{
			sorted.push_back(&child);
		}
		std::sort(sorted.begin(), sorted.end(), [](const auto* a, const auto* b)
		{
			return a->second.stat.totalNs > b->second.stat.totalNs;
		});
		for (const auto* child : sorted)
		{
			if (gRowsPrinted >= kMaxReportRows)
			{
				return;
			}
			gRowsPrinted++;
			const ScopeStat& s = child->second.stat;
			const long long selfNs = std::max(0LL, s.totalNs - ChildrenTotalNs(child->second));
			MW_LOG_MIL("PI_PERF   %*s%s  calls=%llu total=%.2f self=%.2f avg=%.2f max=%.2f ms (%.1f%% of tune)",
				depth * 3, "", child->first.c_str(), s.count, ToMs(s.totalNs), ToMs(selfNs),
				s.count ? ToMs(s.totalNs) / s.count : 0.0, ToMs(s.maxNs),
				windowNs > 0 ? 100.0 * s.totalNs / windowNs : 0.0);
			PrintTree(child->second, depth + 1, windowNs);
		}
	}

	void ResetData(TuneProfileData& d, const char* label)
	{
		std::lock_guard<std::mutex> lock(d.mutex);
		d.paths.clear();
		d.intervals.clear();
		d.calloutIntervals.clear();
		d.apiIntervals.clear();
		d.gstApiIntervals.clear();
		d.activeGstApiCalls.clear();
		d.activeApiCalls.clear();
		d.threads.clear();
		d.intervalsTruncated = false;
		d.label = label ? label : "";
		d.result = "n/a";
		d.windowStartNs = NowNs();
		d.epoch.fetch_add(1, std::memory_order_acq_rel);
	}

	/* Logs the report and invalidates in-flight scopes, so late scope exits cannot leak into the next window. */
	void EmitReport(TuneProfileData& d)
	{
		std::map<std::string, ScopeStat> paths;
		Intervals intervals, calloutIntervals;
		std::vector<ApiInterval> apiIntervals;
		std::vector<GstApiInterval> gstApiIntervals;
		std::map<unsigned long long, ActiveGstApiCall> activeGstApiCalls;
		std::map<unsigned long long, ActiveApiCall> activeApiCalls;
		std::map<size_t, ThreadStat> threads;
		std::string label, result;
		long long windowNs, windowStartNs, windowEndNs;
		bool truncated;
		{
			std::lock_guard<std::mutex> lock(d.mutex);
			d.epoch.fetch_add(1, std::memory_order_acq_rel);
			windowEndNs = NowNs();
			windowStartNs = d.windowStartNs;
			windowNs = windowEndNs - d.windowStartNs;
			paths.swap(d.paths);
			intervals.swap(d.intervals);
			calloutIntervals.swap(d.calloutIntervals);
			apiIntervals.swap(d.apiIntervals);
			gstApiIntervals.swap(d.gstApiIntervals);
			activeGstApiCalls.swap(d.activeGstApiCalls);
			activeApiCalls.swap(d.activeApiCalls);
			threads.swap(d.threads);
			label = d.label;
			result = d.result;
			truncated = d.intervalsTruncated;
		}
		for (const auto& activeGstApi : activeGstApiCalls)
		{
			const ActiveGstApiCall& call = activeGstApi.second;
			if (gstApiIntervals.size() < kMaxIntervals)
			{
				gstApiIntervals.push_back({call.middlewareCallId, call.middlewareApi, call.parentScope,
					call.gstApi, call.threadId, call.startNs, windowEndNs, true});
			}
			else
			{
				truncated = true;
			}
		}
		for (const auto& active : activeApiCalls)
		{
			const ActiveApiCall& api = active.second;
			const long long clippedEndNs = windowEndNs;
			const Intervals segments = SubtractIntervals(api.startNs, clippedEndNs, api.callouts);
			paths[api.name].Add(clippedEndNs - api.startNs);
			ThreadStat& thread = threads[api.threadId];
			thread.calls++;
			for (const auto& segment : segments)
			{
				thread.busyNs += segment.second - segment.first;
				if (intervals.size() < kMaxIntervals)
				{
					intervals.push_back(segment);
				}
				else
				{
					truncated = true;
				}
				if (apiIntervals.size() < kMaxIntervals)
				{
					apiIntervals.push_back({active.first, api.name, api.threadId, segment.first, segment.second, true});
				}
				else
				{
					truncated = true;
				}
			}
			for (const auto& callout : api.callouts)
			{
				const long long calloutEndNs = std::min(windowEndNs, callout.second);
				if (callout.first < calloutEndNs)
				{
					calloutIntervals.push_back({callout.first, calloutEndNs});
				}
			}
		}
		if (paths.empty())
		{
			MW_LOG_INFO("PI_PERF no middleware API activity recorded in tune window (%.2f ms, %s)", ToMs(windowNs), label.c_str());
			return;
		}

		const Intervals entryUnion = MergeIntervals(intervals);
		const long long calloutInsideNs = TotalNs(MergeIntervals(calloutIntervals));
		const long long busyWallNs = TotalNs(entryUnion);

		struct ApiCallSummary
		{
			std::string name;
			size_t threadId = 0;
			long long startNs = LLONG_MAX;
			long long endNs = 0;
			long long activeNs = 0;
			long long sequentialNs = 0;
			long long overlappingNs = 0;
			bool clippedAtTuneEnd = false;
			std::map<std::string, long long> overlapPartners;
		};
		struct ApiEvent
		{
			long long timeNs;
			unsigned long long callId;
			bool begin;
		};
		std::map<unsigned long long, ApiCallSummary> apiCallsById;
		std::vector<ApiEvent> apiEvents;
		for (const auto& interval : apiIntervals)
		{
			ApiCallSummary& call = apiCallsById[interval.callId];
			call.name = interval.name;
			call.threadId = interval.threadId;
			call.startNs = std::min(call.startNs, interval.startNs);
			call.endNs = std::max(call.endNs, interval.endNs);
			call.activeNs += interval.endNs - interval.startNs;
			call.clippedAtTuneEnd = call.clippedAtTuneEnd || interval.clippedAtTuneEnd;
			apiEvents.push_back({interval.startNs, interval.callId, true});
			apiEvents.push_back({interval.endNs, interval.callId, false});
		}
		std::sort(apiEvents.begin(), apiEvents.end(), [](const ApiEvent& a, const ApiEvent& b)
		{
			if (a.timeNs != b.timeNs)
			{
				return a.timeNs < b.timeNs;
			}
			return a.begin < b.begin;
		});

		long long sequentialWallNs = 0;
		long long overlapWallNs = 0;
		std::map<std::pair<std::string, std::string>, long long> apiPairOverlapNs;
		std::set<unsigned long long> activeApiCallIds;
		long long lastEventNs = apiEvents.empty() ? 0 : apiEvents.front().timeNs;
		for (size_t i = 0; i < apiEvents.size(); )
		{
			const long long eventNs = apiEvents[i].timeNs;
			const long long deltaNs = eventNs - lastEventNs;
			if (deltaNs > 0 && activeApiCallIds.size() == 1)
			{
				sequentialWallNs += deltaNs;
				apiCallsById[*activeApiCallIds.begin()].sequentialNs += deltaNs;
			}
			else if (deltaNs > 0 && activeApiCallIds.size() > 1)
			{
				overlapWallNs += deltaNs;
				for (auto a = activeApiCallIds.begin(); a != activeApiCallIds.end(); ++a)
				{
					ApiCallSummary& callA = apiCallsById[*a];
					callA.overlappingNs += deltaNs;
					auto b = a;
					for (++b; b != activeApiCallIds.end(); ++b)
					{
						ApiCallSummary& callB = apiCallsById[*b];
						const auto pair = std::minmax(callA.name, callB.name);
						apiPairOverlapNs[{pair.first, pair.second}] += deltaNs;
						callA.overlapPartners[callB.name] += deltaNs;
						callB.overlapPartners[callA.name] += deltaNs;
					}
				}
			}

			while (i < apiEvents.size() && apiEvents[i].timeNs == eventNs && !apiEvents[i].begin)
			{
				activeApiCallIds.erase(apiEvents[i].callId);
				++i;
			}
			while (i < apiEvents.size() && apiEvents[i].timeNs == eventNs)
			{
				if (apiEvents[i].begin)
				{
					activeApiCallIds.insert(apiEvents[i].callId);
				}
				++i;
			}
			lastEventNs = eventNs;
		}

		struct ApiAggregate
		{
			unsigned long long calls = 0;
			long long activeNs = 0;
			long long sequentialNs = 0;
			long long overlappingNs = 0;
			long long maxCallNs = 0;
			std::map<std::string, long long> overlapPartners;
		};
		std::map<std::string, ApiAggregate> apiTotals;
		long long apiThreadSumNs = 0;
		for (const auto& item : apiCallsById)
		{
			const ApiCallSummary& call = item.second;
			ApiAggregate& total = apiTotals[call.name];
			total.calls++;
			total.activeNs += call.activeNs;
			total.sequentialNs += call.sequentialNs;
			total.overlappingNs += call.overlappingNs;
			total.maxCallNs = std::max(total.maxCallNs, call.activeNs);
			for (const auto& partner : call.overlapPartners)
			{
				total.overlapPartners[partner.first] += partner.second;
			}
			apiThreadSumNs += call.activeNs;
		}

		TreeNode root;
		for (const auto& p : paths)
		{
			InsertPath(root, p.first, p.second);
		}
		std::map<std::string, FlatStat> flat;
		Flatten(root, 0, flat);

		long long threadSumNs = 0;
		unsigned long long apiCalls = 0;
		for (const auto& t : threads)
		{
			threadSumNs += t.second.busyNs;
			apiCalls += t.second.calls;
		}
		size_t apiCount = 0;
		for (const auto& f : flat)
		{
			apiCount += f.second.isEntryPoint ? 1 : 0;
		}
		const double pct = windowNs > 0 ? 100.0 * busyWallNs / windowNs : 0.0;

		MW_LOG_MIL("PI_PERF ======== MIDDLEWARE TUNE PROFILE [%s] result=%s ========", label.c_str(), result.c_str());
		MW_LOG_MIL("PI_PERF tune_window_ms=%.2f (aamp_tune -> TuneEnd as marked by the application)", ToMs(windowNs));
		MW_LOG_MIL("PI_PERF middleware_total_ms=%.2f (%.1f%% of tune window, wall-clock union over all threads)", ToMs(busyWallNs), pct);
		MW_LOG_MIL("PI_PERF middleware_thread_sum_ms=%.2f (sum over threads, exceeds total when threads overlap)", ToMs(threadSumNs));
		MW_LOG_MIL("PI_PERF outside_middleware_ms=%.2f (network, application, waiting; includes client_callbacks_ms)", ToMs(std::max(0LL, windowNs - busyWallNs)));
		MW_LOG_MIL("PI_PERF client_callbacks_ms=%.2f (application code called back from middleware, excluded from middleware_total)", ToMs(calloutInsideNs));
		MW_LOG_MIL("PI_PERF middleware_entry_apis=%zu entry_calls=%llu distinct_scopes=%zu%s", apiCount, apiCalls, flat.size(),
			truncated ? " (interval list truncated, total is a lower bound)" : "");

		const double outsideMiddlewareMs = ToMs(std::max(0LL, windowNs - busyWallNs));
		MW_LOG_MIL("PI_PERF API_TIMELINE tune_ms=%.2f middleware_ms=%.2f sequential_wall_ms=%.2f overlap_wall_ms=%.2f api_thread_sum_ms=%.2f overlap_thread_excess_ms=%.2f outside_middleware_ms=%.2f api_calls=%llu interval_api_calls=%zu gst_api_calls=%zu",
			ToMs(windowNs), ToMs(busyWallNs), ToMs(sequentialWallNs), ToMs(overlapWallNs), ToMs(apiThreadSumNs),
			ToMs(std::max(0LL, apiThreadSumNs - busyWallNs)), outsideMiddlewareMs, apiCalls, apiCallsById.size(), gstApiIntervals.size());
		MW_LOG_MIL("PI_PERF API_TIMELINE_NOTE sequential_wall_ms + overlap_wall_ms = middleware_ms; per-API sequential/overlap values are thread-time and sum to api_thread_sum_ms");

		struct GstApiTotal
		{
			unsigned long long calls = 0;
			long long totalNs = 0;
			long long maxNs = 0;
		};
		std::map<std::pair<std::string, std::string>, GstApiTotal> gstApiTotals;
		for (const GstApiInterval& interval : gstApiIntervals)
		{
			GstApiTotal& total = gstApiTotals[{interval.middlewareApi, interval.gstApi}];
			const long long durationNs = interval.endNs - interval.startNs;
			total.calls++;
			total.totalNs += durationNs;
			total.maxNs = std::max(total.maxNs, durationNs);
		}
		std::vector<const std::pair<const std::pair<std::string, std::string>, GstApiTotal>*> sortedGstApiTotals;
		for (const auto& total : gstApiTotals)
		{
			sortedGstApiTotals.push_back(&total);
		}
		std::sort(sortedGstApiTotals.begin(), sortedGstApiTotals.end(), [](const auto* a, const auto* b)
		{
			return a->second.totalNs > b->second.totalNs;
		});
		MW_LOG_MIL("PI_PERF ---- GStreamer API totals by middleware entry API (elapsed wall-time) ----");
		for (const auto* item : sortedGstApiTotals)
		{
			MW_LOG_MIL("PI_PERF GST_API_TOTAL middleware_api=\"%s\" gst_api=\"%s\" calls=%llu elapsed_sum_ms=%.2f avg_ms=%.2f max_ms=%.2f",
				item->first.first.c_str(), item->first.second.c_str(), item->second.calls,
				ToMs(item->second.totalNs), ToMs(item->second.totalNs) / item->second.calls,
				ToMs(item->second.maxNs));
		}
		std::sort(gstApiIntervals.begin(), gstApiIntervals.end(), [](const GstApiInterval& a, const GstApiInterval& b)
		{
			return a.startNs < b.startNs;
		});
		MW_LOG_MIL("PI_PERF ---- GStreamer API calls in tune-relative order; elapsed is synchronous API-call wall-time ----");
		for (size_t i = 0; i < gstApiIntervals.size(); ++i)
		{
			const GstApiInterval& interval = gstApiIntervals[i];
			MW_LOG_MIL("PI_PERF GST_API_CALL seq=%zu middleware_api=\"%s\" middleware_call_id=%llu parent_scope=\"%s\" gst_api=\"%s\" thread=%zx start_ms=%.2f end_ms=%.2f elapsed_ms=%.2f clipped_at_tune_end=%d",
				i + 1, interval.middlewareApi.c_str(), interval.middlewareCallId, interval.parentScope.c_str(),
				interval.gstApi.c_str(), interval.threadId, ToMs(interval.startNs - windowStartNs),
				ToMs(interval.endNs - windowStartNs), ToMs(interval.endNs - interval.startNs), interval.clippedAtTuneEnd);
		}
		MW_LOG_MIL("PI_PERF GST_API_NOTE elapsed_ms measures time spent in the synchronous GStreamer API call; asynchronous downstream work is not included");
		MW_LOG_MIL("PI_PERF GST_API_TOTAL_NOTE elapsed_sum_ms adds individual calls; overlapping calls across threads are counted separately");

		std::vector<const std::pair<const std::string, ApiAggregate>*> sortedApiTotals;
		for (const auto& total : apiTotals)
		{
			sortedApiTotals.push_back(&total);
		}
		std::sort(sortedApiTotals.begin(), sortedApiTotals.end(), [](const auto* a, const auto* b)
		{
			return a->second.activeNs > b->second.activeNs;
		});
		MW_LOG_MIL("PI_PERF ---- entry API timeline totals (exclusive vs overlapping portions) ----");
		for (const auto* item : sortedApiTotals)
		{
			const ApiAggregate& total = item->second;
			std::string partners;
			for (const auto& partner : total.overlapPartners)
			{
				if (!partners.empty())
				{
					partners += ";";
				}
				partners += partner.first + ":" + std::to_string(ToMs(partner.second));
			}
			MW_LOG_MIL("PI_PERF API_TIME api=\"%s\" calls=%llu api_thread_ms=%.2f sequential_ms=%.2f overlapping_ms=%.2f avg_call_ms=%.2f max_call_ms=%.2f overlap_partners_ms=\"%s\"",
				item->first.c_str(), total.calls, ToMs(total.activeNs), ToMs(total.sequentialNs), ToMs(total.overlappingNs),
				total.calls ? ToMs(total.activeNs) / total.calls : 0.0, ToMs(total.maxCallNs), partners.c_str());
		}

		MW_LOG_MIL("PI_PERF ---- entry API pair overlaps (pairwise; triple-overlap time appears in each pair) ----");
		for (const auto& pair : apiPairOverlapNs)
		{
			MW_LOG_MIL("PI_PERF API_PAIR_OVERLAP api_a=\"%s\" api_b=\"%s\" pair_overlap_ms=%.2f",
				pair.first.first.c_str(), pair.first.second.c_str(), ToMs(pair.second));
		}

		std::vector<const std::pair<const unsigned long long, ApiCallSummary>*> sortedApiCalls;
		for (const auto& call : apiCallsById)
		{
			sortedApiCalls.push_back(&call);
		}
		std::sort(sortedApiCalls.begin(), sortedApiCalls.end(), [](const auto* a, const auto* b)
		{
			return a->second.startNs < b->second.startNs;
		});
		MW_LOG_MIL("PI_PERF ---- entry API calls in tune-relative order ----");
		for (const auto* item : sortedApiCalls)
		{
			const ApiCallSummary& call = item->second;
			std::string partners;
			for (const auto& partner : call.overlapPartners)
			{
				if (!partners.empty())
				{
					partners += ";";
				}
				partners += partner.first + ":" + std::to_string(ToMs(partner.second));
			}
			MW_LOG_MIL("PI_PERF API_INTERVAL call_id=%llu api=\"%s\" thread=%zx start_ms=%.2f end_ms=%.2f api_ms=%.2f sequential_ms=%.2f overlapping_ms=%.2f clipped_at_tune_end=%d overlap_partners_ms=\"%s\"",
				item->first, call.name.c_str(), call.threadId, ToMs(call.startNs - windowStartNs),
				ToMs(call.endNs - windowStartNs), ToMs(call.activeNs), ToMs(call.sequentialNs),
				ToMs(call.overlappingNs), call.clippedAtTuneEnd, partners.c_str());
		}

		MW_LOG_MIL("PI_PERF ---- per thread (entry-point time) ----");
		for (const auto& t : threads)
		{
			MW_LOG_MIL("PI_PERF   thread=%zx entry_calls=%llu busy_ms=%.2f", t.first, t.second.calls, ToMs(t.second.busyNs));
		}

		std::vector<const std::pair<const std::string, FlatStat>*> sorted;
		for (const auto& f : flat)
		{
			sorted.push_back(&f);
		}
		std::sort(sorted.begin(), sorted.end(), [](const auto* a, const auto* b)
		{
			return a->second.stat.totalNs > b->second.stat.totalNs;
		});
		MW_LOG_MIL("PI_PERF ---- per API / scope, by total time (E = middleware entry point; self excludes nested scopes) ----");
		size_t rows = 0;
		for (const auto* f : sorted)
		{
			if (rows++ >= kMaxReportRows)
			{
				break;
			}
			const ScopeStat& s = f->second.stat;
			MW_LOG_MIL("PI_PERF   %c %s  calls=%llu total=%.2f self=%.2f avg=%.2f max=%.2f min=%.2f ms (%.1f%% of tune)",
				f->second.isEntryPoint ? 'E' : ' ', f->first.c_str(), s.count, ToMs(s.totalNs), ToMs(f->second.selfNs),
				s.count ? ToMs(s.totalNs) / s.count : 0.0, ToMs(s.maxNs), ToMs(s.minNs == LLONG_MAX ? 0 : s.minNs),
				windowNs > 0 ? 100.0 * s.totalNs / windowNs : 0.0);
		}

		MW_LOG_MIL("PI_PERF ---- call tree (all threads merged) ----");
		gRowsPrinted = 0;
		PrintTree(root, 0, windowNs);
		MW_LOG_MIL("PI_PERF PI_PERF_SUMMARY window_ms=%.2f middleware_ms=%.2f middleware_pct=%.1f thread_sum_ms=%.2f apis=%zu calls=%llu result=%s",
			ToMs(windowNs), ToMs(busyWallNs), pct, ToMs(threadSumNs), apiCount, apiCalls, result.c_str());
	}
}

PIScopeToken PIProfileScopeEnter(const char* name, bool callout)
{
	PIScopeToken token;
	TuneProfileData& d = Data();
	token.epoch = d.epoch.load(std::memory_order_acquire);
	if (PIIsTuneProfileActive())
	{
		token.tracked = true;
		token.callout = callout;
		token.startNs = NowNs();
		std::vector<StackEntry>& stack = ThreadScopeStack();
		const bool isRoot = stack.empty();
		const unsigned long long apiCallId = isRoot && !callout
			? gNextApiCallId.fetch_add(1, std::memory_order_relaxed)
			: (stack.empty() ? 0 : stack.front().apiCallId);
		size_t calloutIndex = kNoCalloutIndex;
		if (isRoot && !callout)
		{
			std::lock_guard<std::mutex> lock(d.mutex);
			if (token.epoch == d.epoch.load(std::memory_order_acquire))
			{
				d.activeApiCalls.emplace(apiCallId, ActiveApiCall{name, GetPlayerPrintableThreadID(), token.startNs, {}});
			}
		}
		else if (callout && apiCallId != 0)
		{
			std::lock_guard<std::mutex> lock(d.mutex);
			auto active = d.activeApiCalls.find(apiCallId);
			if (token.epoch == d.epoch.load(std::memory_order_acquire) && active != d.activeApiCalls.end())
			{
				calloutIndex = active->second.callouts.size();
				active->second.callouts.emplace_back(token.startNs, LLONG_MAX);
			}
		}
		unsigned long long gstApiCallId = 0;
		if (name && std::strncmp(name, "gst_api::", 9) == 0)
		{
			gstApiCallId = gNextGstApiCallId.fetch_add(1, std::memory_order_relaxed);
			std::string parentScope;
			for (const StackEntry& parent : stack)
			{
				if (!parentScope.empty())
				{
					parentScope += " > ";
				}
				if (parent.callout)
				{
					parentScope += "(client) ";
				}
				parentScope += parent.name;
			}
			std::lock_guard<std::mutex> lock(d.mutex);
			if (token.epoch == d.epoch.load(std::memory_order_acquire))
			{
				d.activeGstApiCalls.emplace(gstApiCallId, ActiveGstApiCall{
					apiCallId, stack.empty() ? name : stack.front().name, parentScope,
					name + 9, GetPlayerPrintableThreadID(), token.startNs});
			}
		}
		stack.push_back({name, callout, apiCallId, calloutIndex, gstApiCallId});
	}
	return token;
}

void PIProfileScopeExit(const PIScopeToken& token)
{
	if (!token.tracked)
	{
		return;
	}
	const long long endNs = NowNs();
	const long long durNs = endNs - token.startNs;
	std::vector<StackEntry>& stack = ThreadScopeStack();
	const StackEntry frame = stack.back();
	const bool isGstApiScope = frame.name && std::strncmp(frame.name, "gst_api::", 9) == 0;
	std::string path;
	bool insideCallout = false;
	for (size_t i = 0; i < stack.size(); i++)
	{
		if (i > 0)
		{
			path += kPathSeparator;
		}
		if (stack[i].callout)
		{
			path += "(client) ";
			insideCallout = insideCallout || (i + 1 < stack.size());
		}
		path += stack[i].name;
	}
	const bool isRoot = (stack.size() == 1);
	const bool rootIsEntryPoint = !stack.front().callout;
	stack.pop_back();

	static thread_local Intervals tlCallouts;
	Intervals segments;
	const bool isNestedCallout = token.callout && !isRoot && rootIsEntryPoint && !insideCallout;
	TuneProfileData& d = Data();
	std::lock_guard<std::mutex> lock(d.mutex);
	if (token.epoch != d.epoch.load(std::memory_order_acquire))
	{
		return;
	}

	if (isGstApiScope)
	{
		auto activeGstApi = d.activeGstApiCalls.find(frame.gstApiCallId);
		if (activeGstApi != d.activeGstApiCalls.end())
		{
			if (d.gstApiIntervals.size() < kMaxIntervals)
			{
				const ActiveGstApiCall& call = activeGstApi->second;
				d.gstApiIntervals.push_back({call.middlewareCallId, call.middlewareApi, call.parentScope,
					call.gstApi, call.threadId, call.startNs, endNs, false});
			}
			else
			{
				d.intervalsTruncated = true;
			}
			d.activeGstApiCalls.erase(activeGstApi);
		}
	}

	/* Time spent in client callbacks nested under an entry point is not middleware time:
	 * the entry point is recorded as the segments around its callbacks. */
	if (isNestedCallout)
	{
		tlCallouts.emplace_back(token.startNs, endNs);
	}
	else if (isRoot && !token.callout)
	{
		long long cursor = token.startNs;
		for (const auto& c : tlCallouts)
		{
			if (c.first > cursor)
			{
				segments.emplace_back(cursor, c.first);
			}
			cursor = std::max(cursor, c.second);
		}
		if (endNs > cursor)
		{
			segments.emplace_back(cursor, endNs);
		}
		tlCallouts.clear();
	}

	if (token.callout && frame.apiCallId != 0 && frame.calloutIndex != kNoCalloutIndex)
	{
		auto active = d.activeApiCalls.find(frame.apiCallId);
		if (active != d.activeApiCalls.end() && frame.calloutIndex < active->second.callouts.size())
		{
			active->second.callouts[frame.calloutIndex].second = endNs;
		}
	}
	d.paths[path].Add(durNs);
	if (isNestedCallout)
	{
		AppendInterval(d, d.calloutIntervals, token.startNs, endNs);
	}
	else if (isRoot && !token.callout)
	{
		ThreadStat& t = d.threads[GetPlayerPrintableThreadID()];
		t.calls++;
		for (const auto& s : segments)
		{
			t.busyNs += s.second - s.first;
			AppendInterval(d, d.intervals, s.first, s.second);
			AppendApiInterval(d, frame.apiCallId, frame.name, GetPlayerPrintableThreadID(), s.first, s.second);
		}
		d.activeApiCalls.erase(frame.apiCallId);
	}
}

void PIStartTuneProfile()
{
	if (gActiveTuneProfileCount.fetch_add(1, std::memory_order_acq_rel) == 0)
	{
		ResetData(Data(), "");
	}
}

void PIStopTuneProfile()
{
	uint32_t activeCount = gActiveTuneProfileCount.load(std::memory_order_acquire);
	while (activeCount > 0)
	{
		if (gActiveTuneProfileCount.compare_exchange_weak(activeCount, activeCount - 1, std::memory_order_acq_rel))
		{
			if (activeCount == 1)
			{
				EmitReport(Data());
			}
			break;
		}
	}
}

void PITuneProfileBegin(const char* label)
{
	TuneProfileData& d = Data();
	if (d.beginMarkerOpen.exchange(true))
	{
		PITuneProfileEnd("restarted");
		d.beginMarkerOpen.store(true);
	}
	const bool firstWindow = !PIIsTuneProfileActive();
	PIStartTuneProfile();
	std::lock_guard<std::mutex> lock(d.mutex);
	d.label = label ? label : "";
	if (!firstWindow)
	{
		d.windowStartNs = NowNs();
	}
}

void PITuneProfileEnd(const char* result)
{
	TuneProfileData& d = Data();
	if (d.beginMarkerOpen.exchange(false))
	{
		{
			std::lock_guard<std::mutex> lock(d.mutex);
			d.result = result ? result : "n/a";
		}
		PIStopTuneProfile();
	}
}

bool PIIsTuneProfileActive()
{
	return gActiveTuneProfileCount.load(std::memory_order_acquire) > 0;
}

unsigned PIGetTuneProfileEpoch()
{
	return Data().epoch.load(std::memory_order_acquire);
}

void PILogTuneProfileEvent(const char* event, const char* detail)
{
	if (!event)
	{
		return;
	}

	TuneProfileData& d = Data();
	long long elapsedNs = 0;
	{
		std::lock_guard<std::mutex> lock(d.mutex);
		if (!PIIsTuneProfileActive() || d.windowStartNs == 0)
		{
			return;
		}
		elapsedNs = NowNs() - d.windowStartNs;
	}
	MW_LOG_MIL("PI_PERF MILESTONE event=%s tune_ms=%.2f thread=%zx detail=%s",
		event, ToMs(elapsedNs), GetPlayerPrintableThreadID(), detail ? detail : "");
}

static std::atomic<bool>& ProfileAlwaysOnFlag()
{
	static std::atomic<bool> alwaysOn([]()
	{
		const char* env = getenv("PLAYER_RDKPERF_ALWAYS");
		return (env != nullptr) && (strcmp(env, "1") == 0);
	}());
	return alwaysOn;
}

bool PIIsProfileAlwaysOn()
{
	return ProfileAlwaysOnFlag().load(std::memory_order_acquire);
}

void PISetProfileAlwaysOn(bool alwaysOn)
{
	ProfileAlwaysOnFlag().store(alwaysOn, std::memory_order_release);
}

std::size_t GetPlayerPrintableThreadID( void )
{
	return std_thread_hasher( std::this_thread::get_id() );
}
/**
 * @brief Print logs to console / log file
 */
void logprintf(MW_LogLevel logLevelIndex, const char* func, int line, const char *format, ...)
{
	// Increment log counter for each log line, wrap at 1000 for consistent 3-digit formatting
	uint32_t logSeqNum = gMwLogCounter.fetch_add(1, std::memory_order_relaxed) % 1000;
	
        char timestamp[MW_CLI_TIMESTAMP_PREFIX_MAX_CHARS];
        timestamp[0] = 0x00;
	if( PlayerLogManager::disableLogRedirection )
	{ // add timestamp if not using sd_journal_print
		struct timeval t;
		gettimeofday(&t, NULL);
		snprintf(timestamp, sizeof(timestamp), MW_CLI_TIMESTAMP_PREFIX_FORMAT, (unsigned int)t.tv_sec, (unsigned int)t.tv_usec / 1000 );
	}
	char *format_ptr = NULL;
        int format_bytes = 0;
        for( int pass=0; pass<2; pass++ )
        {
            format_bytes = snprintf(format_ptr, format_bytes,
                                                           "%s[PLAYER_IF][%03u][%s][%zx][%s][%d]%s\n",
                                                           timestamp,
                                                           logSeqNum,
                                                           mLogLevelStr[logLevelIndex],
							   GetPlayerPrintableThreadID(),
                                                           func, line,
                                                           format );
            if( format_bytes<=0 )
            { // should never happen!
                break;
            }
            if( pass==0 )
            {
                format_bytes++; // include nul terminator
                format_ptr = (char *)alloca(format_bytes); // allocate on stack
            }
            else
	    {
		    va_list args;
		    va_start(args, format);
		    if( PlayerLogManager::disableLogRedirection )
		    { // cli
			    vprintf( format_ptr, args );
		    }
		    else if ( PlayerLogManager::enableEthanLogRedirection )
		    { // remap MW log levels to Ethan log levels
			    int ethanLogLevel;
			    // Important: in production builds, Ethan logger filters out everything
			    // except ETHAN_LOG_MILESTONE and ETHAN_LOG_FATAL
			    switch (logLevelIndex)
			    {
				    case mLOGLEVEL_TRACE:
				    case mLOGLEVEL_DEBUG:
					    ethanLogLevel = ETHAN_LOG_DEBUG;
					    break;

				    case mLOGLEVEL_ERROR:
					    ethanLogLevel = ETHAN_LOG_FATAL;
					    break;

				    case mLOGLEVEL_INFO: // note: we rely on eLOGLEVEL_INFO at tune time for triage
				    case mLOGLEVEL_WARN:
				    case mLOGLEVEL_MIL:
				    default:
					    ethanLogLevel = ETHAN_LOG_MILESTONE;
					    break;
			    }
			    format_ptr[format_bytes-1] = 0x00; // strip explicit newline, since Ethen logger will add one and we don't want it doubled
			    vethanlog(ethanLogLevel,NULL,NULL,-1,format_ptr, args);
		    }
		    else
		    {
			    format_ptr[format_bytes-1] = 0x00; // strip not-needed newline (good for Ethan Logger, too?)
			    sd_journal_printv(LOG_NOTICE,format_ptr,args); // note: truncates to 2040 characters
		    }
		    va_end(args);
	    }
	}
}

/**
 * @brief Compactly log blobs of binary data
 *
 */
void DumpBinaryBlob(const unsigned char *ptr, size_t len)
{
#define FIT_CHARS 64
	char buf[FIT_CHARS + 1]; // pad for NUL
	char *dst = buf;
	const unsigned char *fin = ptr+len;
	int fit = FIT_CHARS;
	while (ptr < fin)
	{
		unsigned char c = *ptr++;
		if (c >= ' ' && c < 128)
		{ // printable ascii
			*dst++ = c;
			fit--;
		}
		else if( fit>=4 )
		{
			*dst++ = '[';
			WRITE_HASCII( dst, c );
			*dst++ = ']';
			fit -= 4;
		}
		else
		{
			fit = 0;
		}
		if (fit==0 || ptr==fin )
		{
			*dst++ = 0x00;

			MW_LOG_WARN("%s", buf);
			dst = buf;
			fit = FIT_CHARS;
		}
	}
}
