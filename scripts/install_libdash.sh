#!/usr/bin/env bash
# If not stated otherwise in this file or this component's license file the
# following copyright and licenses apply:
#
# Copyright 2020 RDK Management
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

function install_build_libdash_fn()
{
    cd "$LOCAL_DEPS_BUILD_DIR" || { echo "Failed to change to LOCAL_DEPS_BUILD_DIR: ${LOCAL_DEPS_BUILD_DIR}"; return 1; }

    # Propagate sanitizer flags to libdash so it matches the ASAN
    # instrumentation level of libaamp. By default it is enabled on macOS
    # and disabled on Linux unless requested with -u or the long option.
    local SANITIZER_FLAGS=""
    local ADDRESS_SANITIZER="${OPTION_ADDRESS_SANITIZER:-}"
    if [[ -z "${ADDRESS_SANITIZER}" && "${PLATFORM}" == "darwin" ]]; then
        ADDRESS_SANITIZER=ON
    fi
    if [[ "${ADDRESS_SANITIZER}" == "ON" ]]; then
        SANITIZER_FLAGS="-fsanitize=address"
    fi

    # Xcode Debug builds of libaamp default to libc++ debug hardening
    # (CLANG_CXX_STANDARD_LIBRARY_HARDENING) and disable ASAN container
    # overflow annotations (CLANG_ADDRESS_SANITIZER_CONTAINER_OVERFLOW).
    # libdash shares inline std::vector code with libaamp, so it must use
    # the same settings or ASAN reports false container-overflow errors.
    local LIBCXX_FLAGS=""
    if [[ "${PLATFORM}" == "darwin" ]]; then
        LIBCXX_FLAGS="-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_DEBUG -D__SANITIZER_DISABLE_CONTAINER_OVERFLOW__"
    fi

    local EXTRA_C_FLAGS="${SANITIZER_FLAGS}"
    local EXTRA_CXX_FLAGS="${SANITIZER_FLAGS} ${LIBCXX_FLAGS}"
    local EXTRA_LINK_FLAGS="${SANITIZER_FLAGS}"
    # libaamp links the ASan runtime statically on Ubuntu (-static-libasan in
    # CMakeLists.txt). libdash must do the same, otherwise libaamp's static
    # runtime and libdash's dynamic libasan.so are both loaded and ASan aborts
    # with "incompatible ASan runtimes".
    if [[ "${PLATFORM}" != "darwin" && -n "${SANITIZER_FLAGS}" ]]; then
        EXTRA_LINK_FLAGS="${EXTRA_LINK_FLAGS} -static-libasan"
    fi

    # Record the flags libdash was built with so an existing install built
    # with different flags is rebuilt instead of being reused.
    local BUILD_FLAGS_STAMP="libdash/.aamp_build_flags"
    local BUILD_FLAGS="C_FLAGS=${EXTRA_C_FLAGS}
CXX_FLAGS=${EXTRA_CXX_FLAGS}
LINK_FLAGS=${EXTRA_LINK_FLAGS}"

    local REBUILD=false
    # $OPTION_CLEAN == true
    if [ "${1}" = true ] ; then
        echo "libdash clean"
        REBUILD=true
    elif [ -d libdash ] && [ "$(cat "${BUILD_FLAGS_STAMP}" 2>/dev/null)" != "${BUILD_FLAGS}" ] ; then
        echo "libdash build flags changed, rebuilding"
        REBUILD=true
    fi

    if [ "${REBUILD}" = true ] && [ -d libdash ] ; then
        rm -rf libdash
        # uninstall?
        rm -rf $LOCAL_DEPS_BUILD_DIR/include/libdash
    fi

    if [ -d "libdash" ]; then
        echo "libdash is already installed"
        INSTALL_STATUS_ARR+=("libdash was already installed.")
    else
        echo "Installing libdash..."
        git clone https://github.com/bitmovin/libdash.git || {
            echo "ERROR: Failed to clone libdash from bitmovin/libdash.git"
            return 1
        }

        cd libdash/libdash || { echo "ERROR: Failed to change to libdash/libdash directory"; return 1; }
        
        git checkout stable_3_0 || {
            echo "ERROR: Failed to checkout stable_3_0 branch"
            return 1
        }
        
        git clone https://code.rdkcentral.com/r/rdk/components/generic/rdk-oe/meta-rdk-ext -b rdk-next || {
            echo "ERROR: Failed to clone meta-rdk-ext repository"
            return 1
        }
        
        # Apply RDK patches - critical for AAMP compatibility
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0001-libdash-build.patch || { echo "ERROR: Failed to apply patch 0001"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0002-libdash-starttime-uint64.patch || { echo "ERROR: Failed to apply patch 0002"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0003-libdash-presentationTimeOffset-uint64.patch || { echo "ERROR: Failed to apply patch 0003"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0004-Support-of-EventStream.patch || { echo "ERROR: Failed to apply patch 0004"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0005-DELIA-39460-libdash-memleak.patch || { echo "ERROR: Failed to apply patch 0005"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0006-RDK-32003-LLD-Support.patch || { echo "ERROR: Failed to apply patch 0006"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0007-DELIA-51645-Event-Stream-RawAttributes-Support.patch || { echo "ERROR: Failed to apply patch 0007"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0008-DELIA-53263-Use-Label-TAG.patch || { echo "ERROR: Failed to apply patch 0008"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0009-RDK-35134-Support-for-FailoverContent.patch || { echo "ERROR: Failed to apply patch 0009"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0010-RDKAAMP-121-Failover-Tag-on-SegmentTemplate.patch || { echo "ERROR: Failed to apply patch 0010"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0011-RDKAAMP-61-AAMP-low-latency-dash-stream-evaluation.patch || { echo "ERROR: Failed to apply patch 0011"; return 1; }
        patch -p1 < meta-rdk-ext/recipes-multimedia/libdash/libdash/0012-To-retrieves-the-text-content-of-CDATA-section.patch || { echo "ERROR: Failed to apply patch 0012"; return 1; }
        # Apply compilation fix for missing standard library includes
        # Required on macOS (Clang) and newer GCC versions that no longer
        # implicitly include <vector>/<string>/<map> via other headers.
        patch -p1 < ../../../OSX/patches/0001-libdash-add-missing-std-includes.patch || { echo "ERROR: Failed to apply compilation fix patch"; return 1; }
        patch -p1 < ${AAMP_DIR}/OSX/patches/0002-libdash-enable-xcode-asan.patch
        patch -p1 < ${AAMP_DIR}/OSX/patches/0003-libdash-avoid-node-vector-copy.patch
        mkdir -p build
        cd build || { echo "ERROR: Failed to change to build directory"; return 1; }
        
        cmake .. \
            -DCMAKE_INSTALL_PREFIX="${LOCAL_DEPS_BUILD_DIR}" \
            -DCMAKE_MACOSX_RPATH=TRUE \
            -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
            -DCMAKE_C_FLAGS="${EXTRA_C_FLAGS}" \
            -DCMAKE_CXX_FLAGS="${EXTRA_CXX_FLAGS}" \
            -DCMAKE_SHARED_LINKER_FLAGS="${EXTRA_LINK_FLAGS}" || {
            echo "ERROR: CMake configuration failed"
            return 1
        }
        
        make || {
            echo "ERROR: Make build failed"
            return 1
        }
        
        make install || {
            echo "ERROR: Make install failed"
            return 1
        }

        # why doesn't make install do this for us
        cd .. || { echo "Failed to navigate to parent directory"; return 1; }
        mkdir -p "${LOCAL_DEPS_BUILD_DIR}/include/libdash"
        mkdir -p "${LOCAL_DEPS_BUILD_DIR}/include/libdash/xml"
        mkdir -p "${LOCAL_DEPS_BUILD_DIR}/include/libdash/mpd"
        mkdir -p "${LOCAL_DEPS_BUILD_DIR}/include/libdash/network"
        mkdir -p "${LOCAL_DEPS_BUILD_DIR}/include/libdash/portable"
        mkdir -p "${LOCAL_DEPS_BUILD_DIR}/include/libdash/helpers"
        mkdir -p "${LOCAL_DEPS_BUILD_DIR}/include/libdash/metrics"
        cp -p libdash/include/* "${LOCAL_DEPS_BUILD_DIR}/include/libdash"
        cp -p libdash/source/xml/*.h "${LOCAL_DEPS_BUILD_DIR}/include/libdash/xml"
        cp -p libdash/source/mpd/*.h "${LOCAL_DEPS_BUILD_DIR}/include/libdash/mpd"
        cp -p libdash/source/network/*.h "${LOCAL_DEPS_BUILD_DIR}/include/libdash/network"
        cp -p libdash/source/portable/*.h "${LOCAL_DEPS_BUILD_DIR}/include/libdash/portable"
        cp -p libdash/source/helpers/*.h "${LOCAL_DEPS_BUILD_DIR}/include/libdash/helpers"
        cp -p libdash/source/metrics/*.h "${LOCAL_DEPS_BUILD_DIR}/include/libdash/metrics"
        echo -e "prefix=${LOCAL_DEPS_BUILD_DIR}/lib \nexec_prefix=${LOCAL_DEPS_BUILD_DIR} \nlibdir=${LOCAL_DEPS_BUILD_DIR}/lib \nincludedir=${LOCAL_DEPS_BUILD_DIR}/include/libdash \n \nName: libdash \nDescription: ISO/IEC MPEG-DASH library \nVersion: 3.0 \nRequires: libxml-2.0 \nLibs: -L\${libdir} -ldash \nLibs.private: -lxml2 \nCflags: -I\${includedir}" > "${LOCAL_DEPS_BUILD_DIR}/lib/pkgconfig/libdash.pc"

        echo "${BUILD_FLAGS}" > "${LOCAL_DEPS_BUILD_DIR}/${BUILD_FLAGS_STAMP}"

        INSTALL_STATUS_ARR+=("libdash was successfully installed.")
    fi
}
