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

set(EXEC_NAME GstReferencePipelineTests)
set(AAMP_ROOT "../../../../")
set(UTESTS_ROOT "../../")

set(RREF_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../../rialto-reference)
set(RREF_RIALTO_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../../.libs/include/rialto)

pkg_check_modules(RREF_TEST_GST gstreamer-1.0>=1.18 gstreamer-base-1.0 gstreamer-app-1.0)
if(NOT RREF_TEST_GST_FOUND)
	message(STATUS "${EXEC_NAME}: GStreamer >= 1.18 (base, app) not found - not building")
	return()
endif()
if(NOT EXISTS "${RREF_RIALTO_INCLUDE_DIR}/IMediaPipeline.h")
	message(STATUS "${EXEC_NAME}: Rialto headers not found in ${RREF_RIALTO_INCLUDE_DIR} - not building")
	return()
endif()

include(${RREF_ROOT}/cmake/RialtoReferenceConfig.cmake)
set(RREF_GENERATED_INCLUDE_DIR ${CMAKE_CURRENT_BINARY_DIR}/include)
rialto_reference_generate_config("${RREF_RIALTO_INCLUDE_DIR}" ${RREF_GENERATED_INCLUDE_DIR})

set(TEST_SOURCES
	GstReferencePipelineTests.cpp
	GstReferencePipelineTestCases.cpp
)

set(RREF_SOURCES
	${RREF_ROOT}/source/GstReferencePipeline.cpp
	${RREF_ROOT}/source/MediaCaps.cpp
	${RREF_ROOT}/source/ReferenceLog.cpp
)

add_executable(${EXEC_NAME}
	${TEST_SOURCES}
	${RREF_SOURCES}
)

target_include_directories(${EXEC_NAME} PRIVATE
	${RREF_ROOT}/include
	${RREF_GENERATED_INCLUDE_DIR}
	${RREF_ROOT}/source
	${RREF_RIALTO_INCLUDE_DIR}
	${RREF_TEST_GST_INCLUDE_DIRS}
	${GTEST_INCLUDE_DIRS}
)

set_target_properties(${EXEC_NAME} PROPERTIES
	CXX_STANDARD 17
	CXX_STANDARD_REQUIRED ON
)

if(CMAKE_XCODE_BUILD_SYSTEM)
	xcode_define_schema(${EXEC_NAME})
endif()

if(COVERAGE_ENABLED)
	include(CodeCoverage)
	APPEND_COVERAGE_COMPILER_FLAGS()
endif()

target_link_directories(${EXEC_NAME} PRIVATE ${RREF_TEST_GST_LIBRARY_DIRS})
target_link_libraries(${EXEC_NAME}
	${RREF_TEST_GST_LIBRARIES}
	-pthread
	${OS_LD_FLAGS}
	${GTEST_LINK_LIBRARIES}
)

set_target_properties(${EXEC_NAME} PROPERTIES FOLDER "utests")

aamp_utest_run_add(${EXEC_NAME})
