/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2026 RDK Management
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
 * @file Mp4DemuxLog.h
 * @brief Logging hook of the mp4demux library
 *
 * The library does not log anywhere by itself. A host routes its messages to
 * its own logger by installing a sink once, before creating demuxers.
 */
#ifndef MP4DEMUX_LOG_H
#define MP4DEMUX_LOG_H

namespace mp4demux
{

enum class LogLevel
{
	Debug,
	Info,
	Warn,
	Error
};

/**
 * @brief Returns whether messages at @p level should be formatted and written.
 * Called before each message, so it should be cheap; it lets the host change
 * its log level at run time.
 */
using LogEnabledFn = bool (*)(LogLevel level);

/**
 * @brief Writes one formatted message (no trailing newline).
 * @param file, function, line Location of the log statement in the library
 */
using LogWriteFn = void (*)(LogLevel level, const char* file, const char* function, int line, const char* message);

/**
 * @brief Installs the process-wide log sink.
 * @param write Writer; nullptr disables logging (the default)
 * @param enabled Level filter; nullptr enables all levels
 */
void SetLogSink(LogWriteFn write, LogEnabledFn enabled = nullptr);

} // namespace mp4demux

#endif /* MP4DEMUX_LOG_H */
