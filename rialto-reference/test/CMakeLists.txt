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


find_package(GTest REQUIRED)

if(TARGET GTest::gtest_main)
    set(RIALTO_REF_GTEST_MAIN GTest::gtest_main)
elseif(TARGET GTest::Main)
    set(RIALTO_REF_GTEST_MAIN GTest::Main)
else()
    message(FATAL_ERROR "rialto-reference tests require a GTest main target")
endif()

# The test client implements IMediaPipelineClient, which also grows over time.
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_INCLUDES ${RIALTO_REF_RIALTO_INCLUDE_DIRS})
set(CMAKE_REQUIRED_FLAGS "-std=c++17")
set(CMAKE_REQUIRED_QUIET ON)
unset(RIALTO_REF_HAS_NOTIFY_METRIC CACHE)
check_cxx_source_compiles("
    #include \"IMediaPipelineClient.h\"
    int main() { auto method = &firebolt::rialto::IMediaPipelineClient::notifyMetric; (void)method; return 0; }"
    RIALTO_REF_HAS_NOTIFY_METRIC)
unset(CMAKE_REQUIRED_INCLUDES)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_QUIET)

add_executable(RialtoReferenceTests GstReferencePipelineTests.cpp)
set_target_properties(RialtoReferenceTests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_compile_definitions(RialtoReferenceTests PRIVATE
    RIALTO_REF_HAS_NOTIFY_METRIC=$<BOOL:${RIALTO_REF_HAS_NOTIFY_METRIC}>)
target_link_libraries(RialtoReferenceTests PRIVATE RialtoReferencePipeline ${RIALTO_REF_GTEST_MAIN})

include(GoogleTest)
gtest_discover_tests(RialtoReferenceTests DISCOVERY_TIMEOUT 30 PROPERTIES TIMEOUT 60)
