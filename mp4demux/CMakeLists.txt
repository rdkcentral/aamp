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

# mp4demux: ISO BMFF / CMAF demuxer with no dependencies beyond the C++ standard
# library. Built as part of aamp (add_subdirectory), by other projects the same
# way, or on its own: cmake -S mp4demux -B build-mp4demux
cmake_minimum_required(VERSION 3.13)
project(mp4demux VERSION 1.0.0 LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
	set(MP4DEMUX_TOP_LEVEL ON)
else()
	set(MP4DEMUX_TOP_LEVEL OFF)
endif()
option(MP4DEMUX_INSTALL "Install the mp4demux library, headers and pkg-config file" ${MP4DEMUX_TOP_LEVEL})
option(MP4DEMUX_BUILD_FUZZ "Build the libFuzzer target (needs clang with -fsanitize=fuzzer)" OFF)

set(MP4DEMUX_PUBLIC_HEADERS MP4Demux.h Mp4DemuxTypes.h Mp4DemuxLog.h)

add_library(mp4demux STATIC MP4Demux.cpp ${MP4DEMUX_PUBLIC_HEADERS})
add_library(mp4demux::mp4demux ALIAS mp4demux)
target_compile_features(mp4demux PUBLIC cxx_std_17)
target_include_directories(mp4demux PUBLIC
	$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
	$<INSTALL_INTERFACE:include/mp4demux>)
target_compile_options(mp4demux PRIVATE -Wall -Wextra)
# Linked into shared libraries such as libaamp.
set_target_properties(mp4demux PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	PUBLIC_HEADER "${MP4DEMUX_PUBLIC_HEADERS}")

if(MP4DEMUX_INSTALL)
	include(GNUInstallDirs)
	install(TARGETS mp4demux
		ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
		PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/mp4demux)
	configure_file(mp4demux.pc.in ${CMAKE_CURRENT_BINARY_DIR}/mp4demux.pc @ONLY)
	install(FILES ${CMAKE_CURRENT_BINARY_DIR}/mp4demux.pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
endif()

if(MP4DEMUX_BUILD_FUZZ)
	add_subdirectory(fuzz)
endif()
