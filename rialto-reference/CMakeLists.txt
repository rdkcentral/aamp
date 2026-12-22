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

# GStreamer reference implementation of the Rialto IMediaPipeline API.
#
# Produces the static library RialtoReferencePipeline (alias
# rialto-reference::rialto-reference). Built as part of aamp (add_subdirectory),
# by other projects the same way, or on its own:
#   cmake -S rialto-reference -B build-rref -DRIALTO_INCLUDE_DIRS=<rialto>/media/public/include
#
# As a sub-project it configures nothing when GStreamer (>= 1.18, with
# gstreamer-app) or the Rialto public headers are missing, so consumers can test
# for the target; on its own that is an error.
#
# Inputs:
#   RIALTO_INCLUDE_DIRS  Rialto public headers (IMediaPipeline.h, ...). Defaults
#                        to <aamp>/.libs/include/rialto. Rialto v0.22.1 and later
#                        are supported; methods added since are implemented when
#                        the headers declare them.

cmake_minimum_required(VERSION 3.13)

project(RialtoReferencePipeline VERSION 1.1.0 LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(RIALTO_REFERENCE_TOP_LEVEL ON)
else()
    set(RIALTO_REFERENCE_TOP_LEVEL OFF)
endif()
option(RIALTO_REFERENCE_INSTALL "Install the rialto-reference library, headers and pkg-config file" ${RIALTO_REFERENCE_TOP_LEVEL})
option(RIALTO_REFERENCE_BUILD_TESTS "Build the rialto-reference tests (needs GTest)" ${RIALTO_REFERENCE_TOP_LEVEL})

if(RIALTO_REFERENCE_TOP_LEVEL)
    set(_RREF_MISSING FATAL_ERROR)
else()
    set(_RREF_MISSING STATUS)
endif()

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(RIALTO_REF_GST IMPORTED_TARGET gstreamer-1.0>=1.18 gstreamer-base-1.0 gstreamer-app-1.0)
if(NOT RIALTO_REF_GST_FOUND)
    message(${_RREF_MISSING} "rialto-reference: GStreamer (>= 1.18, app) not found - not building the GStreamer reference pipeline")
    return()
endif()

set(RIALTO_REF_RIALTO_INCLUDE_DIRS ${RIALTO_INCLUDE_DIRS})
if(NOT RIALTO_REF_RIALTO_INCLUDE_DIRS)
    set(RIALTO_REF_RIALTO_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/../.libs/include/rialto")
endif()
if(NOT EXISTS "${RIALTO_REF_RIALTO_INCLUDE_DIRS}/IMediaPipeline.h")
    message(${_RREF_MISSING} "rialto-reference: Rialto headers not found in ${RIALTO_REF_RIALTO_INCLUDE_DIRS} - not building")
    return()
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/RialtoReferenceConfig.cmake)
set(RIALTO_REF_GENERATED_INCLUDE_DIR ${CMAKE_CURRENT_BINARY_DIR}/include)
rialto_reference_generate_config("${RIALTO_REF_RIALTO_INCLUDE_DIRS}" ${RIALTO_REF_GENERATED_INCLUDE_DIR})

set(RIALTO_REF_PUBLIC_HEADERS
    include/rialto-reference/GstReferencePipeline.h
    ${RIALTO_REF_GENERATED_INCLUDE_DIR}/rialto-reference/Config.h)

add_library(RialtoReferencePipeline STATIC
    source/GstReferencePipeline.cpp
    source/MediaCaps.cpp
    source/ReferenceLog.cpp
    ${RIALTO_REF_PUBLIC_HEADERS}
)
add_library(rialto-reference::rialto-reference ALIAS RialtoReferencePipeline)

set_target_properties(RialtoReferencePipeline PROPERTIES
    OUTPUT_NAME rialto-reference
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    # Linked into shared libraries such as the Rialto simulator.
    POSITION_INDEPENDENT_CODE ON
    PUBLIC_HEADER "${RIALTO_REF_PUBLIC_HEADERS}"
)

target_include_directories(RialtoReferencePipeline
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${RIALTO_REF_GENERATED_INCLUDE_DIR}>
        $<BUILD_INTERFACE:${RIALTO_REF_RIALTO_INCLUDE_DIRS}>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/source
)

target_link_libraries(RialtoReferencePipeline
    PUBLIC
        PkgConfig::RIALTO_REF_GST
        Threads::Threads
)
target_compile_features(RialtoReferencePipeline PUBLIC cxx_std_17)

if(RIALTO_REFERENCE_INSTALL)
    include(GNUInstallDirs)
    # Consumers compile the public header against Rialto headers declaring the
    # same methods (checked at compile time), so the .pc points at them.
    set(RIALTO_REFERENCE_PC_RIALTO_INCLUDEDIR "${RIALTO_REF_RIALTO_INCLUDE_DIRS}" CACHE PATH
        "Rialto public header directory written to rialto-reference.pc")
    install(TARGETS RialtoReferencePipeline
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/rialto-reference)
    configure_file(rialto-reference.pc.in ${CMAKE_CURRENT_BINARY_DIR}/rialto-reference.pc @ONLY)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/rialto-reference.pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
endif()

if(RIALTO_REFERENCE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(test)
endif()

message(STATUS "rialto-reference: building GStreamer reference pipeline (GStreamer ${RIALTO_REF_GST_gstreamer-1.0_VERSION}; ${RIALTO_REF_API_DEFINITIONS})")
