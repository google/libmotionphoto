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
find_package(Protobuf CONFIG QUIET)
if (NOT Protobuf_FOUND)
  find_package(Protobuf REQUIRED)
endif()
# Read-only non-JNI C++ Lite mode: builds motion_photo_api_lite (static) and
# libmotion_photo_lite.so/.dylib (shared) covering Parse/Check/ExtractAgtm/
# GetLibMotionPhotoVersion, omitting mp4v2, builder, extractor, CLIs, and JNI.
option(LIBMOTIONPHOTO_LITE
    "Build non-JNI read-only C++ Lite targets (no mp4v2/builder/extractor/JNI)" OFF)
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
  # Apply Lite codegen flags to non-IMPORTED modp_b64 (created in Dependencies.cmake).
  if (TARGET modp_b64)
    get_target_property(_modp_b64_imported modp_b64 IMPORTED)
    if (NOT _modp_b64_imported)
      target_compile_options(modp_b64 PRIVATE -Oz -fvisibility=hidden)
      if (ANDROID)
        target_compile_options(modp_b64 PRIVATE -flto=thin)
      elseif (NOT APPLE)
        target_compile_options(modp_b64 PRIVATE -ffunction-sections -fdata-sections)
      endif()
    endif()
  endif()
  # Size-oriented codegen for everything built below (not external deps above).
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

set(PROTO_IMPORT_DIRS ${CMAKE_CURRENT_SOURCE_DIR})
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../samples/android/external/install_arm64-v8a/include")
  list(APPEND PROTO_IMPORT_DIRS
      "${CMAKE_CURRENT_SOURCE_DIR}/../../samples/android/external/install_arm64-v8a/include")
endif()

protobuf_generate(
    OUT_VAR PROTO_FILES
    LANGUAGE cpp
    PROTOC_EXE ${HOST_PROTOC_EXECUTABLE}
    APPEND_PATH
    IMPORT_DIRS ${PROTO_IMPORT_DIRS}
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

if (LIBMOTIONPHOTO_LITE)
  # Read-only MP4 box & metadata readers only (no mp4v2, no builder/injector).
  add_library(motion_photo_mp4
      motion_photo/src/motion_photo_mp4/motion_photo_mp4_file_reader.cc
      motion_photo/src/motion_photo_mp4/mp4_box_reader.cc)
  target_include_directories(motion_photo_mp4 PUBLIC . third_party/image_io/includes motion_photo/includes)
  target_link_libraries(motion_photo_mp4 PUBLIC image_io_base image_io_utils)
else()
  file(GLOB MOTION_PHOTO_MP4_SOURCES "motion_photo/src/motion_photo_mp4/*.cc")
  add_library(motion_photo_mp4 ${MOTION_PHOTO_MP4_SOURCES})
  target_include_directories(motion_photo_mp4 PUBLIC . third_party/image_io/includes motion_photo/includes ${MP4V2_INCLUDE_DIRS})
  target_link_libraries(motion_photo_mp4 PUBLIC image_io_base image_io_utils PRIVATE mp4v2)
endif()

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

function(libmotionphoto_set_api_includes target)
  target_include_directories(${target}
      PUBLIC
          $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>
          $<INSTALL_INTERFACE:include/libmotionphoto>
      PRIVATE
          .
          motion_photo/includes
          third_party/image_io/includes
  )
endfunction()

set(MOTION_PHOTO_BASE_TEST_SOURCES
    motion_photo/tests/test_main.cc
    plugins/honor_live_photo/honor_live_photo_provider_test.cc
    plugins/legacy_micro_video/legacy_micro_video_provider_test.cc
    plugins/oplus_olive/oplus_olive_provider_test.cc
    plugins/samsung_sef/samsung_sef_provider_test.cc
    motion_photo/tests/motion_photo_checker_test.cc
    motion_photo/tests/mp4_box_reader_test.cc
    motion_photo/tests/heif_container_splitter_test.cc
    motion_photo/tests/heif_iso_meta_editor_test.cc
    motion_photo/tests/libmotionphoto_api_test.cc
)

if (LIBMOTIONPHOTO_LITE)
  # Non-JNI C++ Lite Static Library (for in-tree / add_subdirectory consumers).
  add_library(motion_photo_api_lite motion_photo/src/motion_photo/libmotionphoto_api.cc)
  target_compile_definitions(motion_photo_api_lite PUBLIC LIBMOTIONPHOTO_LITE)
  libmotionphoto_set_api_includes(motion_photo_api_lite)
  target_link_libraries(motion_photo_api_lite PRIVATE
      motion_photo_checker_lib
      $<$<TARGET_EXISTS:absl::log_internal_check_op>:absl::log_internal_check_op>
  )

  # Non-JNI C++ Lite Shared Library (libmotion_photo_lite.so / .dylib).
  add_library(motion_photo_lite SHARED motion_photo/src/motion_photo/libmotionphoto_api.cc)
  target_compile_definitions(motion_photo_lite
      PUBLIC LIBMOTIONPHOTO_LITE
      PRIVATE LIBMOTIONPHOTO_SHARED_EXPORTS)
  libmotionphoto_set_api_includes(motion_photo_lite)
  target_link_libraries(motion_photo_lite PRIVATE
      motion_photo_checker_lib
      $<$<TARGET_EXISTS:absl::log_internal_check_op>:absl::log_internal_check_op>
  )

  set(_LITE_ELF_MAP "${CMAKE_CURRENT_SOURCE_DIR}/motion_photo/src/motion_photo_lite/cpp_lite_exports.map")
  set(_LITE_APPLE_MAP "${CMAKE_CURRENT_SOURCE_DIR}/motion_photo/src/motion_photo_lite/cpp_lite_exports_apple.txt")
  if (ANDROID)
    # Applied after CMAKE_SHARED_LINKER_FLAGS; override this cache variable instead
    # of passing conflicting flags there. No RELR packing: it needs API 28+ and
    # minSdk is 26. -Bsymbolic-functions avoids local RTTI/data-symbol splitting;
    # --icf=safe preserves C++ function-pointer identity semantics.
    set(LIBMOTIONPHOTO_LITE_LINK_OPTIONS
        "-Wl,--icf=safe;-Wl,--pack-dyn-relocs=android;-Wl,-Bsymbolic-functions"
        CACHE STRING "Extra linker options for Android libmotion_photo_lite")
    target_link_options(motion_photo_lite PRIVATE "-Wl,-z,max-page-size=16384")
    # Only stub __cxa_demangle when libc++abi is linked statically (c++_static).
    # With c++_shared, libc++abi lives in libc++_shared.so so no stub is needed.
    if (NOT ANDROID_STL STREQUAL "c++_shared" AND
        NOT CMAKE_ANDROID_STL_TYPE STREQUAL "c++_shared")
      target_sources(motion_photo_lite PRIVATE
          motion_photo/src/motion_photo_lite/cxa_demangle_stub.cc)
    endif()
    target_link_options(motion_photo_lite PRIVATE -Oz -flto=thin
        "-Wl,--version-script=${_LITE_ELF_MAP}"
        ${LIBMOTIONPHOTO_LITE_LINK_OPTIONS})
    set_property(TARGET motion_photo_lite APPEND PROPERTY LINK_DEPENDS "${_LITE_ELF_MAP}")
  elseif (APPLE)
    target_link_options(motion_photo_lite PRIVATE
        "-Wl,-dead_strip"
        "-Wl,-exported_symbols_list,${_LITE_APPLE_MAP}")
    set_property(TARGET motion_photo_lite APPEND PROPERTY LINK_DEPENDS "${_LITE_APPLE_MAP}")
  elseif (UNIX)
    target_link_options(motion_photo_lite PRIVATE
        "-Wl,--version-script=${_LITE_ELF_MAP}"
        "-Wl,--gc-sections")
    set_property(TARGET motion_photo_lite APPEND PROPERTY LINK_DEPENDS "${_LITE_ELF_MAP}")
  endif()

  if (NOT ANDROID)
    # Read-only C++ unit tests against the Lite static closure.
    add_executable(motion_photo_lite_tests ${MOTION_PHOTO_BASE_TEST_SOURCES})
    target_compile_options(motion_photo_lite_tests PRIVATE -frtti)
    target_include_directories(motion_photo_lite_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/.. motion_photo/includes ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(motion_photo_lite_tests PRIVATE
        motion_photo_api_lite
        motion_photo_checker_lib
        motion_photo
        protobuf::libprotobuf-lite
        absl::strings
    )

    # Public C++ Lite API test linking ONLY against libmotion_photo_lite shared lib.
    # Compiled with -frtti to validate default-RTTI callers calling into -fno-rtti .so.
    add_executable(motion_photo_cpp_lite_tests
        motion_photo/tests/test_main.cc
        motion_photo/tests/cpp_lite_api_test.cc)
    target_compile_options(motion_photo_cpp_lite_tests PRIVATE -frtti)
    target_include_directories(motion_photo_cpp_lite_tests PRIVATE motion_photo/tests)
    target_link_libraries(motion_photo_cpp_lite_tests PRIVATE motion_photo_lite)
  endif()

  # Install only the self-contained shared library and public header (static
  # motion_photo_api_lite is for in-tree/add_subdirectory CMake consumers).
  install(TARGETS motion_photo_lite
      LIBRARY DESTINATION lib
      RUNTIME DESTINATION bin
  )
  install(FILES
      ${CMAKE_CURRENT_SOURCE_DIR}/../../libmotionphoto_api.h
      DESTINATION include/libmotionphoto
  )
else()
  # Builder Library
  add_library(motion_photo_builder_lib motion_photo/src/motion_photo_builder/function.cc)
  target_link_libraries(motion_photo_builder_lib PUBLIC motion_photo motion_photo_jpeg motion_photo_heif motion_photo_mp4 image_io_base image_io_jpeg image_io_utils image_io_xmp)

  # Extractor Library
  add_library(motion_photo_extractor_lib motion_photo/src/motion_photo_extractor/function.cc)
  target_link_libraries(motion_photo_extractor_lib PUBLIC motion_photo_checker_extractor_common motion_photo motion_photo_jpeg motion_photo_heif motion_photo_mp4 image_io_base image_io_jpeg image_io_utils image_io_xmp)

  # Metadata Engine CLI Library
  add_library(motion_photo_metadata_engine_lib motion_photo/src/motion_photo_metadata_engine/function.cc)
  target_include_directories(motion_photo_metadata_engine_lib PUBLIC motion_photo/includes/motion_photo_metadata_engine)
  target_link_libraries(motion_photo_metadata_engine_lib PUBLIC motion_photo_checker_extractor_common motion_photo image_io_base image_io_utils)

  # Standalone Public API Library (read-only core + extractor + Motion Photo creation)
  add_library(motion_photo_api
      motion_photo/src/motion_photo/libmotionphoto_api.cc
      motion_photo/src/motion_photo/libmotionphoto_api_extractor.cc
      motion_photo/src/motion_photo/libmotionphoto_api_builder.cc)
  libmotionphoto_set_api_includes(motion_photo_api)
  target_include_directories(motion_photo_api PRIVATE ${MP4V2_INCLUDE_DIRS})
  target_link_libraries(motion_photo_api PRIVATE
      motion_photo_builder_lib
      motion_photo_checker_lib
      motion_photo_extractor_lib
      motion_photo_checker_extractor_common
      motion_photo
      motion_photo_heif
      image_io_base
      image_io_utils
  )

  if (NOT ANDROID)
    add_executable(motion_photo_builder motion_photo/src/motion_photo_builder/main.cc)
    target_link_libraries(motion_photo_builder motion_photo_builder_lib)

    add_executable(motion_photo_checker motion_photo/src/motion_photo_checker/main.cc)
    target_link_libraries(motion_photo_checker motion_photo_checker_lib)

    add_executable(motion_photo_extractor motion_photo/src/motion_photo_extractor/main.cc)
    target_link_libraries(motion_photo_extractor motion_photo_extractor_lib)

    add_executable(motion_photo_metadata_engine motion_photo/src/motion_photo_metadata_engine/main.cc)
    target_link_libraries(motion_photo_metadata_engine motion_photo_metadata_engine_lib)

    # Full unit test suite
    add_executable(motion_photo_tests
        ${MOTION_PHOTO_BASE_TEST_SOURCES}
        motion_photo/tests/motion_photo_builder_test.cc
        motion_photo/tests/motion_photo_extractor_test.cc
    )
    target_include_directories(motion_photo_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/.. motion_photo/includes ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(motion_photo_tests PRIVATE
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

  # JNI Library (Full build)
  if (ANDROID)
    add_library(motion_photo_jni SHARED motion_photo/src/motion_photo_jni/motion_photo_jni.cc)
    target_link_libraries(motion_photo_jni PRIVATE
        motion_photo_builder_lib
        motion_photo_checker_lib
        motion_photo_extractor_lib
        motion_photo
        protobuf::libprotobuf-lite
        $<$<TARGET_EXISTS:absl::log_internal_check_op>:absl::log_internal_check_op>
    )
    target_link_options(motion_photo_jni PRIVATE "-Wl,-z,max-page-size=16384")
  else()
    find_package(JNI REQUIRED)
    if (JNI_FOUND)
      add_library(motion_photo_jni SHARED motion_photo/src/motion_photo_jni/motion_photo_jni.cc)
      target_include_directories(motion_photo_jni PRIVATE ${JNI_INCLUDE_DIRS})
      target_link_libraries(motion_photo_jni PRIVATE
          motion_photo_builder_lib
          motion_photo_checker_lib
          motion_photo_extractor_lib
          motion_photo
          protobuf::libprotobuf-lite
          $<$<TARGET_EXISTS:absl::log_internal_check_op>:absl::log_internal_check_op>
          ${JNI_LIBRARIES}
      )
    endif()
  endif()

  # Install Rules: Only export and install the public API facade header and library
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
