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
 * @file MpiSessionIdCompat.h
 * @brief Content protection session ID types, deduced from the middleware headers.
 *
 * middleware-player-interface changed content protection session IDs from int64_t
 * (watermark handles: uint32_t) to UUID strings. The fakes define middleware member
 * functions out of line, so their signatures must match whichever headers are in use.
 * These aliases are deduced from the headers, so the fakes build against both versions
 * without a build option. Remove this file once no supported middleware uses numeric IDs.
 */

#ifndef MPI_SESSION_ID_COMPAT_H
#define MPI_SESSION_ID_COMPAT_H

#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include "ContentSecurityManager.h"
#include "ContentSecurityManagerSession.h"

/** @brief Session ID value type: std::string (current middleware) or int64_t (older). */
using MpiSessionId = std::decay_t<decltype(std::declval<const ContentSecurityManagerSession &>().getSessionID())>;

/** @brief Whether the middleware uses string session IDs. */
constexpr bool kMpiSessionIdIsString = std::is_same<MpiSessionId, std::string>::value;

/** @brief Session ID parameter type: const std::string& (current middleware) or int64_t (older). */
using MpiSessionIdArg = std::conditional_t<kMpiSessionIdIsString, const std::string &, MpiSessionId>;

/** @brief Watermark session update callback type taken by the middleware. */
using MpiWatermarkSessionCallback = decltype(ContentSecurityManager::SendWatermarkSessionEvent_CB);

#endif /* MPI_SESSION_ID_COMPAT_H */
