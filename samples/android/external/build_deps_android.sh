#!/bin/bash
# Copyright 2026 Google LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

set -e

# Configure paths
if [ -n "${ANDROID_NDK_HOME}" ]; then
  NDK_PATH="${ANDROID_NDK_HOME}"
elif [ -n "${ANDROID_NDK_ROOT}" ]; then
  NDK_PATH="${ANDROID_NDK_ROOT}"
elif [ -n "${ANDROID_HOME}" ] && [ -d "${ANDROID_HOME}/ndk-bundle" ]; then
  NDK_PATH="${ANDROID_HOME}/ndk-bundle"
elif [ -n "${ANDROID_HOME}" ] && [ -d "${ANDROID_HOME}/ndk" ]; then
  NDK_PATH="$(find "${ANDROID_HOME}/ndk" -mindepth 1 -maxdepth 1 -type d | sort -V | tail -n 1)"
else
  echo "Error: ANDROID_NDK_HOME, ANDROID_NDK_ROOT, or ANDROID_HOME must be set." >&2
  exit 1
fi
ABI="${ANDROID_ABI:-arm64-v8a}"
MIN_SDK="${ANDROID_MIN_SDK:-26}"
STL="${ANDROID_STL:-c++_static}"
JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 8)"

# Usage: build_deps_android.sh [lite]
# "lite" builds size-optimized target deps (-Oz, ThinLTO, hidden visibility,
# -fno-rtti) for LIBMOTIONPHOTO_LITE=ON into a separate prefix, so the default
# (Full) deps are untouched. Static archives built here use the same libc++
# ABI headers for both ANDROID_STL=c++_static and c++_shared.
TARGET_PREFIX="install"
BUILD_SUFFIX=""
TARGET_FLAGS=()
if [ "${1:-}" = "lite" ]; then
  TARGET_PREFIX="install_lite"
  BUILD_SUFFIX="_lite"
  LITE_C_FLAGS="-flto=thin -fvisibility=hidden"
  LITE_CXX_FLAGS="${LITE_C_FLAGS} -fvisibility-inlines-hidden -fno-rtti"
  # -Oz goes in the Release flags, which would otherwise append -O3.
  TARGET_FLAGS=("-DCMAKE_C_FLAGS=${LITE_C_FLAGS}" "-DCMAKE_CXX_FLAGS=${LITE_CXX_FLAGS}"
                "-DCMAKE_C_FLAGS_RELEASE=-Oz -DNDEBUG" "-DCMAKE_CXX_FLAGS_RELEASE=-Oz -DNDEBUG")
  echo "Note: lite deps are ThinLTO bitcode; use an NDK no newer than lib/android/build.gradle's ndkVersion (NDK: ${NDK_PATH})."
fi

EXTERNAL_DIR="$(cd "$(dirname "$0")" && pwd)"
WORKSPACE_DIR="$(dirname "${EXTERNAL_DIR}")"
INSTALL_DIR="${EXTERNAL_DIR}/${TARGET_PREFIX}_${ABI}"
INSTALL_HOST_DIR="${EXTERNAL_DIR}/install_host"

if [ ! -f "${EXTERNAL_DIR}/protobuf/CMakeLists.txt" ] || \
   [ ! -f "${EXTERNAL_DIR}/protobuf/third_party/abseil-cpp/CMakeLists.txt" ]; then
  echo "Error: protobuf v25.1 (with abseil-cpp submodule) not found under ${EXTERNAL_DIR}/protobuf." >&2
  echo "Clone it first with:" >&2
  echo "  git clone --branch v25.1 --depth 1 --recurse-submodules https://github.com/protocolbuffers/protobuf.git \"${EXTERNAL_DIR}/protobuf\"" >&2
  exit 1
fi

echo "Workspace: ${WORKSPACE_DIR}"
echo "Install Dir: ${INSTALL_DIR}"
echo "Install Host Dir: ${INSTALL_HOST_DIR}"

# 0. Build Abseil & Protobuf for Host (skip if host protoc is already installed)
if [ ! -x "${INSTALL_HOST_DIR}/bin/protoc" ]; then
  echo "Building Abseil for Host..."
  mkdir -p "${EXTERNAL_DIR}/build_absl_host"
  cmake \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${INSTALL_HOST_DIR}" \
    -DABSL_PROPAGATE_CXX_STD=ON \
    -DCMAKE_CXX_STANDARD=17 \
    -H"${EXTERNAL_DIR}/protobuf/third_party/abseil-cpp" \
    -B"${EXTERNAL_DIR}/build_absl_host"

  make -C "${EXTERNAL_DIR}/build_absl_host" -j"${JOBS}" install

  echo "Building Protobuf for Host..."
  mkdir -p "${EXTERNAL_DIR}/build_proto_host"
  cmake \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${INSTALL_HOST_DIR}" \
    -Dprotobuf_BUILD_TESTS=OFF \
    -Dprotobuf_ABSL_PROVIDER=package \
    -DCMAKE_PREFIX_PATH="${INSTALL_HOST_DIR}" \
    -Dprotobuf_WITH_ZLIB=OFF \
    -H"${EXTERNAL_DIR}/protobuf" \
    -B"${EXTERNAL_DIR}/build_proto_host"

  make -C "${EXTERNAL_DIR}/build_proto_host" -j"${JOBS}" install
else
  echo "Reusing existing host protoc at ${INSTALL_HOST_DIR}/bin/protoc"
fi

# 1. Build Abseil for Target
echo "Building Abseil for Target..."
mkdir -p "${EXTERNAL_DIR}/build_absl${BUILD_SUFFIX}"
cmake \
  -DCMAKE_TOOLCHAIN_FILE="${NDK_PATH}/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI="${ABI}" \
  -DANDROID_PLATFORM="android-${MIN_SDK}" \
  -DANDROID_STL="${STL}" \
  -DCMAKE_BUILD_TYPE=Release \
  "${TARGET_FLAGS[@]}" \
  -DCMAKE_INSTALL_PREFIX="${INSTALL_DIR}" \
  -DABSL_PROPAGATE_CXX_STD=ON \
  -DCMAKE_CXX_STANDARD=17 \
  -H"${EXTERNAL_DIR}/protobuf/third_party/abseil-cpp" \
  -B"${EXTERNAL_DIR}/build_absl${BUILD_SUFFIX}"

make -C "${EXTERNAL_DIR}/build_absl${BUILD_SUFFIX}" -j"${JOBS}" install

# 2. Build Protobuf for Target
echo "Building Protobuf for Target..."
mkdir -p "${EXTERNAL_DIR}/build_proto${BUILD_SUFFIX}"
cmake \
  -DCMAKE_TOOLCHAIN_FILE="${NDK_PATH}/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI="${ABI}" \
  -DANDROID_PLATFORM="android-${MIN_SDK}" \
  -DANDROID_STL="${STL}" \
  -DCMAKE_BUILD_TYPE=Release \
  "${TARGET_FLAGS[@]}" \
  -DCMAKE_INSTALL_PREFIX="${INSTALL_DIR}" \
  -Dprotobuf_BUILD_TESTS=OFF \
  -Dprotobuf_BUILD_PROTOC_BINARIES=OFF \
  -Dprotobuf_ABSL_PROVIDER=package \
  -DCMAKE_PREFIX_PATH="${INSTALL_DIR}" \
  -DCMAKE_FIND_ROOT_PATH="${INSTALL_DIR}" \
  -Dprotobuf_WITH_ZLIB=OFF \
  -H"${EXTERNAL_DIR}/protobuf" \
  -B"${EXTERNAL_DIR}/build_proto${BUILD_SUFFIX}"

make -C "${EXTERNAL_DIR}/build_proto${BUILD_SUFFIX}" -j"${JOBS}" install

echo "Dependencies built successfully in ${INSTALL_DIR}"
