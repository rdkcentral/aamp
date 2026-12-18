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

#ifndef RIALTO_SIMULATOR_BACKEND_H
#define RIALTO_SIMULATOR_BACKEND_H

/*
 * Simulator-only extension: AAMP simulator builds use it to choose the pipeline
 * backend per player. The real Rialto client has no equivalent.
 */

#include "IMediaPipeline.h"

#include <memory>
#include <string>

namespace rialto_simulator
{

/**
 * @brief A pipeline factory bound to one backend.
 *
 * @param backend "sim" (no decoding, modelled clock), "gst" (the GStreamer
 *        reference pipeline, when built in; otherwise sim) or empty for the
 *        RIALTO_SIM_BACKEND environment variable (default sim).
 */
std::shared_ptr<firebolt::rialto::IMediaPipelineFactory> createMediaPipelineFactory(const std::string &backend);

} // namespace rialto_simulator

#endif // RIALTO_SIMULATOR_BACKEND_H
