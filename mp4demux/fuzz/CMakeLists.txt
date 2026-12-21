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

# libFuzzer target. Needs clang with libFuzzer (on macOS, Homebrew llvm, not
# Apple clang), e.g.:
#   cmake -S mp4demux -B build-fuzz -DMP4DEMUX_BUILD_FUZZ=ON \
#     -DCMAKE_CXX_COMPILER=$(brew --prefix llvm)/bin/clang++
#   cmake --build build-fuzz && build-fuzz/fuzz/mp4demux_fuzz -max_total_time=60 CORPUS_DIR
set(MP4DEMUX_FUZZ_FLAGS -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)

# The library is rebuilt with the sanitizers so the parser itself is instrumented.
add_library(mp4demux_instrumented STATIC ../MP4Demux.cpp)
target_include_directories(mp4demux_instrumented PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(mp4demux_instrumented PUBLIC cxx_std_17)
target_compile_options(mp4demux_instrumented PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g)

add_executable(mp4demux_fuzz Mp4DemuxFuzz.cpp)
target_compile_options(mp4demux_fuzz PRIVATE ${MP4DEMUX_FUZZ_FLAGS} -g)
target_link_options(mp4demux_fuzz PRIVATE ${MP4DEMUX_FUZZ_FLAGS})
target_link_libraries(mp4demux_fuzz PRIVATE mp4demux_instrumented)
