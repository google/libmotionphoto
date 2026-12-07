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

cmake_minimum_required(VERSION 3.14)

project (MotionPhoto)

SET(CMAKE_CXX_STANDARD 17)
include_directories(${CMAKE_SOURCE_DIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# Shared read-only Lite mode: omits mp4v2 and the Motion Photo builder.
# May be enabled directly or by target-specific Lite options.
option(LIBMOTIONPHOTO_LITE
    "Build internal/test targets in read-only Lite mode (no mp4v2/builder)" OFF)
# Lite JNI builds libmotion_photo_jni.so with only the read-only entry
# points (MetadataEngineJni + MotionPhotoJni.checker): no builder, no
# file-writing extractor, no mp4v2.
option(LIBMOTIONPHOTO_JNI_LITE
    "Build libmotion_photo_jni with detection + extraction entry points only" OFF)
if (LIBMOTIONPHOTO_JNI_LITE)
  set(LIBMOTIONPHOTO_LITE ON)
endif()
find_package(Protobuf CONFIG QUIET)
if (NOT Protobuf_FOUND)
  find_package(Protobuf REQUIRED)
endif()
include(cmake/Dependencies.cmake)

if (LIBMOTIONPHOTO_USE_SYSTEM_DEPS)
  find_package(absl CONFIG QUIET)
  if (NOT absl_FOUND)
    find_package(absl QUIET)
  endif()
endif()
if (NOT TARGET absl::strings)
  include(FetchContent)
  FetchContent_Declare(
    abseil_cpp
    GIT_REPOSITORY https://github.com/abseil/abseil-cpp.git
    GIT_TAG 20250512.1
    GIT_SHALLOW TRUE
  )
  set(ABSL_PROPAGATE_CXX_STANDARD ON CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(abseil_cpp)
endif()
if (LIBMOTIONPHOTO_LITE)
  # Size-oriented codegen for everything built below (not the deps above).
  add_compile_options(-Oz -fvisibility=hidden
      $<$<COMPILE_LANGUAGE:CXX>:-fvisibility-inlines-hidden>
      $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
  if (ANDROID)
    add_compile_options(-flto=thin)
  elseif (NOT APPLE)
    add_compile_options(-ffunction-sections -fdata-sections)
  endif()
endif()
if (NOT HOST_PROTOC_EXECUTABLE)
  find_program(PROTOC_BINARY NAMES protoc PATHS /usr/bin /usr/local/bin /opt/homebrew/bin "$ENV{HOME}/anaconda3/bin")
  if (PROTOC_BINARY)
    set(Protobuf_PROTOC_EXECUTABLE "${PROTOC_BINARY}" CACHE FILEPATH "The protoc compiler" FORCE)
    set(HOST_PROTOC_EXECUTABLE "${PROTOC_BINARY}")
  endif()
else()
  set(PROTOC_BINARY "${HOST_PROTOC_EXECUTABLE}")
  set(Protobuf_PROTOC_EXECUTABLE "${HOST_PROTOC_EXECUTABLE}" CACHE FILEPATH "The protoc compiler" FORCE)
endif()

if (NOT TARGET protobuf::protoc AND PROTOC_BINARY)
  add_executable(protobuf::protoc IMPORTED)
  set_target_properties(protobuf::protoc PROPERTIES
    IMPORTED_LOCATION "${PROTOC_BINARY}"
  )
endif()

include_directories(. third_party/image_io/includes ${PROTOBUF_INCLUDE_DIRS} ${CMAKE_CURRENT_BINARY_DIR})

protobuf_generate(
    OUT_VAR PROTO_FILES
    LANGUAGE cpp
    PROTOC_EXE ${HOST_PROTOC_EXECUTABLE}
    APPEND_PATH
    IMPORT_DIRS
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/../../samples/android/external/install_arm64-v8a/include
    PROTOS
        plugins/honor_live_photo/honor_live_photo_metadata.proto
        plugins/legacy_micro_video/legacy_micro_video_metadata.proto
        plugins/oplus_olive/oplus_olive_metadata.proto
        plugins/samsung_sef/samsung_sef_metadata.proto
        motion_photo/proto/metadata_collection.proto
        motion_photo/proto/motion_photo_metadata.proto
)
add_library(motion_photo_protos ${PROTO_FILES})
target_link_libraries(motion_photo_protos PUBLIC protobuf::libprotobuf-lite)
file(GLOB IMAGE_IO_BASE_SOURCES "third_party/image_io/src/base/*.cc")
add_library(image_io_base ${IMAGE_IO_BASE_SOURCES})

file(GLOB IMAGE_IO_ISO_SOURCES "third_party/image_io/src/iso/*.cc")
add_library(image_io_iso ${IMAGE_IO_ISO_SOURCES})
target_link_libraries(image_io_iso PUBLIC image_io_base)

file(GLOB IMAGE_IO_UTILS_SOURCES "third_party/image_io/src/utils/*.cc")
add_library(image_io_utils ${IMAGE_IO_UTILS_SOURCES})
target_link_libraries(image_io_utils PUBLIC image_io_base)

file(GLOB IMAGE_IO_XML_SOURCES "third_party/image_io/src/xml/*.cc")
add_library(image_io_xml ${IMAGE_IO_XML_SOURCES})
target_link_libraries(image_io_xml PUBLIC image_io_base)

file(GLOB IMAGE_IO_XMP_SOURCES "third_party/image_io/src/xmp/*.cc")
add_library(image_io_xmp ${IMAGE_IO_XMP_SOURCES})
target_link_libraries(image_io_xmp PUBLIC image_io_base image_io_xml)

file(GLOB IMAGE_IO_MPF_SOURCES "third_party/image_io/src/mpf/*.cc")
add_library(image_io_mpf ${IMAGE_IO_MPF_SOURCES})
target_link_libraries(image_io_mpf PUBLIC image_io_base image_io_xmp)

file(GLOB IMAGE_IO_BASE64_SOURCES "third_party/image_io/src/extras/base64*.cc")
add_library(image_io_base64 ${IMAGE_IO_BASE64_SOURCES})
target_include_directories(image_io_base64 PRIVATE ${MODP_B64_INCLUDE_DIRS})
target_link_libraries(image_io_base64 PUBLIC image_io_base PRIVATE modp_b64)

file(GLOB IMAGE_IO_JPEG_SOURCES "third_party/image_io/src/jpeg/*.cc")
add_library(image_io_jpeg ${IMAGE_IO_JPEG_SOURCES})
target_link_libraries(image_io_jpeg PUBLIC image_io_base image_io_base64)

# MP4 box reader, 'mett' injector and StripMetadataTrack (no mp4v2).
file(GLOB MOTION_PHOTO_MP4_SOURCES "motion_photo/src/motion_photo_mp4/*.cc")
list(FILTER MOTION_PHOTO_MP4_SOURCES EXCLUDE REGEX ".*motion_photo_mp4_file_builder\\.cc$")
add_library(motion_photo_mp4 ${MOTION_PHOTO_MP4_SOURCES})
target_include_directories(motion_photo_mp4 PUBLIC . third_party/image_io/includes motion_photo/includes ${MP4V2_INCLUDE_DIRS})
target_link_libraries(motion_photo_mp4 PUBLIC image_io_base image_io_utils)

include_directories(motion_photo/includes)
file(GLOB MOTION_PHOTO_SOURCES "motion_photo/src/motion_photo/*.cc")
list(FILTER MOTION_PHOTO_SOURCES EXCLUDE REGEX ".*libmotionphoto_api(_(builder|extractor))?\\.cc$")
file(GLOB PLUGINS_SOURCES "plugins/*/*.cc")
list(FILTER PLUGINS_SOURCES EXCLUDE REGEX ".*_test\\.cc$")
add_library(motion_photo ${MOTION_PHOTO_SOURCES} ${PLUGINS_SOURCES})
target_link_libraries(motion_photo PUBLIC image_io_base image_io_iso image_io_xml image_io_xmp image_io_jpeg image_io_utils motion_photo_protos motion_photo_mp4 absl::status absl::span)

file(GLOB MOTION_PHOTO_JPEG_SOURCES "motion_photo/src/motion_photo_jpeg/*.cc")
add_library(motion_photo_jpeg ${MOTION_PHOTO_JPEG_SOURCES})
target_link_libraries(motion_photo_jpeg PUBLIC motion_photo image_io_base image_io_jpeg image_io_utils image_io_mpf absl::algorithm_container)

file(GLOB MOTION_PHOTO_HEIF_SOURCES "motion_photo/src/motion_photo_heif/*.cc")
add_library(motion_photo_heif ${MOTION_PHOTO_HEIF_SOURCES})
target_include_directories(motion_photo_heif PUBLIC . third_party/image_io/includes motion_photo/includes)
target_link_libraries(motion_photo_heif PUBLIC motion_photo image_io_base image_io_iso image_io_utils)

file(GLOB MOTION_PHOTO_COMMON_SOURCES "motion_photo/src/motion_photo_checker_extractor_common/*.cc")
add_library(motion_photo_checker_extractor_common ${MOTION_PHOTO_COMMON_SOURCES})
target_include_directories(motion_photo_checker_extractor_common PUBLIC . motion_photo/src third_party/image_io/includes motion_photo/includes ${MP4V2_INCLUDE_DIRS})
target_link_libraries(motion_photo_checker_extractor_common PUBLIC motion_photo motion_photo_jpeg motion_photo_heif motion_photo_mp4 image_io_base image_io_utils)

# Checker Library
add_library(motion_photo_checker_lib motion_photo/src/motion_photo_checker/function.cc)
target_link_libraries(motion_photo_checker_lib PUBLIC motion_photo_checker_extractor_common motion_photo motion_photo_jpeg motion_photo_heif motion_photo_mp4 image_io_base image_io_jpeg image_io_utils image_io_xmp)

# Extractor Library
add_library(motion_photo_extractor_lib motion_photo/src/motion_photo_extractor/function.cc)
target_link_libraries(motion_photo_extractor_lib PUBLIC motion_photo_checker_extractor_common motion_photo motion_photo_jpeg motion_photo_heif motion_photo_mp4 image_io_base image_io_jpeg image_io_utils image_io_xmp)

# Metadata Engine CLI Library
add_library(motion_photo_metadata_engine_lib motion_photo/src/motion_photo_metadata_engine/function.cc)
target_include_directories(motion_photo_metadata_engine_lib PUBLIC motion_photo/includes/motion_photo_metadata_engine)
target_link_libraries(motion_photo_metadata_engine_lib PUBLIC motion_photo_checker_extractor_common motion_photo image_io_base image_io_utils)

# Shared helper for Lite shared libraries (Android/Linux ELF & macOS Mach-O):
# enforces symbol visibility via version script / export list, 16 KB page
# alignment on Android, ThinLTO + size linker flags, and __cxa_demangle stub
# when linking static libc++ on Android.
set(LIBMOTIONPHOTO_LITE_LINK_OPTIONS
    "-Wl,--icf=all;-Wl,--pack-dyn-relocs=android;-Wl,-Bsymbolic"
    CACHE STRING "Extra linker options for Android Lite shared libraries")

function(libmotionphoto_configure_lite_shared target elf_version_script)
  cmake_parse_arguments(ARG "" "APPLE_EXPORT_LIST" "ANDROID_LINK_OPTIONS" ${ARGN})
  if (ANDROID)
    target_link_options(${target} PRIVATE "-Wl,-z,max-page-size=16384")
    # Only stub __cxa_demangle when libc++abi is linked statically (c++_static).
    # With c++_shared, libc++abi lives in libc++_shared.so so no stub is needed.
    if (NOT ANDROID_STL STREQUAL "c++_shared" AND
        NOT CMAKE_ANDROID_STL_TYPE STREQUAL "c++_shared")
      target_sources(${target} PRIVATE
          motion_photo/src/motion_photo_lite/cxa_demangle_stub.cc)
    endif()
    # Size options, applied after CMAKE_SHARED_LINKER_FLAGS: override the cache
    # variable instead of passing conflicting flags there. No RELR packing: it
    # needs API 28+ and minSdk is 26. -z now is already the NDK default.
    target_link_options(${target} PRIVATE -Oz -flto=thin
        "-Wl,--version-script=${elf_version_script}"
        ${ARG_ANDROID_LINK_OPTIONS})
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${elf_version_script}")
  elseif (APPLE)
    target_link_options(${target} PRIVATE "-Wl,-dead_strip")
    if (ARG_APPLE_EXPORT_LIST)
      target_link_options(${target} PRIVATE
          "-Wl,-exported_symbols_list,${ARG_APPLE_EXPORT_LIST}")
      set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
          "${ARG_APPLE_EXPORT_LIST}")
    endif()
  elseif (UNIX)
    target_link_options(${target} PRIVATE
        "-Wl,--version-script=${elf_version_script}"
        "-Wl,--gc-sections")
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${elf_version_script}")
  endif()
endfunction()

# Public API, read-only core + file-writing extractor (no builder, no mp4v2).
add_library(motion_photo_api_core
    motion_photo/src/motion_photo/libmotionphoto_api.cc
    motion_photo/src/motion_photo/libmotionphoto_api_extractor.cc)
target_include_directories(motion_photo_api_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/includes>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/motion_photo/includes/libmotionphoto>
        $<INSTALL_INTERFACE:include/libmotionphoto>
    PRIVATE
        .
        includes
        motion_photo/includes
        third_party/image_io/includes
)
target_link_libraries(motion_photo_api_core
    PRIVATE
        motion_photo_checker_lib
        motion_photo_extractor_lib
        motion_photo_metadata_engine_lib
        motion_photo_checker_extractor_common
        motion_photo
        motion_photo_heif
        image_io_base
        image_io_utils
)

if (NOT LIBMOTIONPHOTO_LITE)
  # MP4 muxing (mp4v2), used only by the builder.
  add_library(motion_photo_mp4_muxer motion_photo/src/motion_photo_mp4/motion_photo_mp4_file_builder.cc)
  target_link_libraries(motion_photo_mp4_muxer PUBLIC motion_photo_mp4 PRIVATE mp4v2)

  # Builder Library
  add_library(motion_photo_builder_lib motion_photo/src/motion_photo_builder/function.cc)
  target_link_libraries(motion_photo_builder_lib PUBLIC motion_photo motion_photo_jpeg motion_photo_heif motion_photo_mp4_muxer image_io_base image_io_jpeg image_io_utils image_io_xmp)

  # Standalone Public API Library (read-only core + extractor + Motion Photo creation)
  add_library(motion_photo_api
      motion_photo/src/motion_photo/libmotionphoto_api.cc
      motion_photo/src/motion_photo/libmotionphoto_api_extractor.cc
      motion_photo/src/motion_photo/libmotionphoto_api_builder.cc)
  target_include_directories(motion_photo_api
      PUBLIC
          $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>
          $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/includes>
          $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/motion_photo/includes/libmotionphoto>
          $<INSTALL_INTERFACE:include/libmotionphoto>
      PRIVATE
          .
          includes
          motion_photo/includes
          third_party/image_io/includes
          ${MP4V2_INCLUDE_DIRS}
  )
  target_link_libraries(motion_photo_api
      PRIVATE
          motion_photo_builder_lib
          motion_photo_checker_lib
          motion_photo_extractor_lib
          motion_photo_metadata_engine_lib
          motion_photo_checker_extractor_common
          motion_photo
          motion_photo_heif
          image_io_base
          image_io_utils
  )
endif()

if (NOT ANDROID)
  if (NOT LIBMOTIONPHOTO_LITE)
    add_executable(motion_photo_builder motion_photo/src/motion_photo_builder/main.cc)
    target_link_libraries(motion_photo_builder motion_photo_builder_lib)
  endif()

  add_executable(motion_photo_checker motion_photo/src/motion_photo_checker/main.cc)
  target_link_libraries(motion_photo_checker motion_photo_checker_lib)

  add_executable(motion_photo_extractor motion_photo/src/motion_photo_extractor/main.cc)
  target_link_libraries(motion_photo_extractor motion_photo_extractor_lib)

  add_executable(motion_photo_metadata_engine motion_photo/src/motion_photo_metadata_engine/main.cc)
  target_link_libraries(motion_photo_metadata_engine motion_photo_metadata_engine_lib)

  # Tests
  set(MOTION_PHOTO_TEST_SOURCES
    motion_photo/tests/test_main.cc
    plugins/honor_live_photo/honor_live_photo_provider_test.cc
    plugins/legacy_micro_video/legacy_micro_video_provider_test.cc
    plugins/oplus_olive/oplus_olive_provider_test.cc
    plugins/samsung_sef/samsung_sef_provider_test.cc
    motion_photo/tests/motion_photo_builder_test.cc
    motion_photo/tests/motion_photo_checker_test.cc
    motion_photo/tests/motion_photo_extractor_test.cc
    motion_photo/tests/mp4_box_reader_test.cc
    motion_photo/tests/heif_container_splitter_test.cc
    motion_photo/tests/heif_iso_meta_editor_test.cc
    motion_photo/tests/libmotionphoto_api_test.cc
  )
  # Read-only tests: no builder, no muxer, no mp4v2 in the link closure.
  set(MOTION_PHOTO_LITE_TEST_SOURCES ${MOTION_PHOTO_TEST_SOURCES})
  list(REMOVE_ITEM MOTION_PHOTO_LITE_TEST_SOURCES motion_photo/tests/motion_photo_builder_test.cc)
  add_executable(motion_photo_lite_tests ${MOTION_PHOTO_LITE_TEST_SOURCES})
  target_compile_definitions(motion_photo_lite_tests PRIVATE LIBMOTIONPHOTO_LITE)
  target_include_directories(motion_photo_lite_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/.. motion_photo/includes ${CMAKE_CURRENT_BINARY_DIR})
  target_link_libraries(motion_photo_lite_tests
    PRIVATE
      motion_photo_api_core
      motion_photo_checker_lib
      motion_photo_extractor_lib
      motion_photo_metadata_engine_lib
      motion_photo
      protobuf::libprotobuf-lite
      absl::strings
  )
  if (NOT LIBMOTIONPHOTO_LITE)
    # Full: build motion_photo_lite_tests on demand only.
    set_target_properties(motion_photo_lite_tests PROPERTIES EXCLUDE_FROM_ALL ON)
    add_executable(motion_photo_tests ${MOTION_PHOTO_TEST_SOURCES})
    target_include_directories(motion_photo_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/.. motion_photo/includes ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(motion_photo_tests
      PRIVATE
        motion_photo_api
        motion_photo_builder_lib
        motion_photo_checker_lib
        motion_photo_extractor_lib
        motion_photo_metadata_engine_lib
        motion_photo
        protobuf::libprotobuf-lite
        absl::strings
    )
  endif()
endif()

# JNI Library (omitted in Base Lite mode unless LIBMOTIONPHOTO_JNI_LITE=ON)
if (NOT LIBMOTIONPHOTO_LITE OR LIBMOTIONPHOTO_JNI_LITE)
  if (LIBMOTIONPHOTO_JNI_LITE)
    set(MOTION_PHOTO_JNI_FEATURE_LIBS motion_photo_checker_lib)
  else()
    set(MOTION_PHOTO_JNI_FEATURE_LIBS motion_photo_builder_lib motion_photo_checker_lib motion_photo_extractor_lib)
  endif()
  if (ANDROID)
    add_library(motion_photo_jni SHARED motion_photo/src/motion_photo_jni/motion_photo_jni.cc)
    target_link_libraries(motion_photo_jni PRIVATE
        ${MOTION_PHOTO_JNI_FEATURE_LIBS}
        motion_photo
        protobuf::libprotobuf-lite
        $<$<TARGET_EXISTS:absl::log_internal_check_op>:absl::log_internal_check_op>
    )
    if (LIBMOTIONPHOTO_JNI_LITE)
      set(LIBMOTIONPHOTO_JNI_LITE_LINK_OPTIONS "${LIBMOTIONPHOTO_LITE_LINK_OPTIONS}"
          CACHE STRING "Extra linker options for the Android Lite libmotion_photo_jni")
      # Export only Java_* (JNI_OnLoad is not defined, so it must not be listed:
      # the NDK links with --no-undefined-version).
      libmotionphoto_configure_lite_shared(motion_photo_jni
          "${CMAKE_CURRENT_SOURCE_DIR}/motion_photo/src/motion_photo_jni/jni_exports.map"
          ANDROID_LINK_OPTIONS ${LIBMOTIONPHOTO_JNI_LITE_LINK_OPTIONS})
    else()
      target_link_options(motion_photo_jni PRIVATE "-Wl,-z,max-page-size=16384")
    endif()
  else()
    find_package(JNI REQUIRED)
    if (JNI_FOUND)
      add_library(motion_photo_jni SHARED motion_photo/src/motion_photo_jni/motion_photo_jni.cc)
      target_include_directories(motion_photo_jni PRIVATE ${JNI_INCLUDE_DIRS})
      target_link_libraries(motion_photo_jni PRIVATE
          ${MOTION_PHOTO_JNI_FEATURE_LIBS}
          motion_photo
          protobuf::libprotobuf-lite
          $<$<TARGET_EXISTS:absl::log_internal_check_op>:absl::log_internal_check_op>
          ${JNI_LIBRARIES}
      )
    endif()
  endif()

  if (TARGET motion_photo_jni)
    target_compile_definitions(motion_photo_jni PRIVATE $<$<BOOL:${LIBMOTIONPHOTO_JNI_LITE}>:LIBMOTIONPHOTO_JNI_LITE>)
  endif()
endif()

# Install Rules: Only export and install the public API facade header and library
if (NOT LIBMOTIONPHOTO_LITE)
  install(TARGETS motion_photo_api
      EXPORT libmotionphotoTargets
      LIBRARY DESTINATION lib
      ARCHIVE DESTINATION lib
      RUNTIME DESTINATION bin
      INCLUDES DESTINATION include/libmotionphoto
  )
  install(FILES
      ${CMAKE_CURRENT_SOURCE_DIR}/../../libmotionphoto_api.h
      DESTINATION include/libmotionphoto
  )
endif()
