# If not stated otherwise in this file or this component's license file the
# following copyright and licenses apply:
#
# Copyright 2026 RDK Management
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

# Generates <out_include_dir>/rialto-reference/Config.h for the Rialto headers
# in rialto_include_dirs. Shared by the library build and the AAMP L1 tests,
# which compile the reference pipeline sources directly.

include(CheckCXXSourceCompiles)

set(_RREF_CONFIG_TEMPLATE ${CMAKE_CURRENT_LIST_DIR}/../Config.h.in)

function(rialto_reference_generate_config rialto_include_dirs out_include_dir)
	# The Rialto IMediaPipeline interface gains pure virtual methods over time.
	# Probe the headers in use and implement each method they declare.
	set(CMAKE_REQUIRED_INCLUDES ${rialto_include_dirs})
	set(CMAKE_REQUIRED_FLAGS "-std=c++17")
	set(CMAKE_REQUIRED_QUIET ON)
	foreach(_rref_probe
	        "REPORT_DECODE_ERRORS:setReportDecodeErrors"
	        "QUEUED_FRAMES:getQueuedFrames"
	        "FRAME_COUNTERS:getFrameCounters"
	        "METRIC_SUBSCRIPTION:setMetricSubscription"
	        "BATCH_DECRYPTION:setBatchDecryption")
		string(REPLACE ":" ";" _rref_parts "${_rref_probe}")
		list(GET _rref_parts 0 _rref_feature)
		list(GET _rref_parts 1 _rref_method)
		# Not cached: the answer depends on the Rialto include dirs, which may change.
		unset(RIALTO_REF_HAS_${_rref_feature} CACHE)
		check_cxx_source_compiles("
			#include \"IMediaPipeline.h\"
			int main() { auto method = &firebolt::rialto::IMediaPipeline::${_rref_method}; (void)method; return 0; }"
			RIALTO_REF_HAS_${_rref_feature})
		if(RIALTO_REF_HAS_${_rref_feature})
			set(RIALTO_REF_HAS_${_rref_feature}_VALUE 1)
		else()
			set(RIALTO_REF_HAS_${_rref_feature}_VALUE 0)
		endif()
	endforeach()
	configure_file(${_RREF_CONFIG_TEMPLATE} ${out_include_dir}/rialto-reference/Config.h @ONLY)
endfunction()
