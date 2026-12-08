// Copyright 2026 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Public C++ Lite API test linked solely against libmotion_photo_lite shared
// library (no internal headers, no protobuf, no Abseil, no JNI).

#include <fcntl.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#include "libmotionphoto_api.h"
#include "test_framework.h"

namespace libmotionphoto {
namespace api {
namespace {

namespace fs = std::filesystem;

std::vector<uint8_t> ReadFileBytes(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  EXPECT_TRUE(file.is_open());
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());
}

TEST(CppLiteApiTest, Version) {
  EXPECT_EQ(GetLibMotionPhotoVersion(), "1.0.0");
}

TEST(CppLiteApiTest, ParseJpegFileFdMemory) {
  const std::string path =
      "lib/core/motion_photo/testdata/motion_photo_single_video_track.MP.jpg";
  MotionPhotoMetadata file_meta;
  EXPECT_TRUE(ParseMotionPhotoFromFile(path, &file_meta));
  EXPECT_TRUE(file_meta.is_motion_photo);
  EXPECT_EQ(file_meta.presentation_timestamp_us, 500000);
  EXPECT_EQ(file_meta.primary_image_mime, "image/jpeg");
  EXPECT_EQ(file_meta.video_mime, "video/mp4");
  EXPECT_TRUE(file_meta.video_length > 0);
  EXPECT_TRUE(file_meta.container.items.size() >= 2u);

  const int fd = open(path.c_str(), O_RDONLY);
  ASSERT_TRUE(fd >= 0);
  const auto file_size = static_cast<int64_t>(fs::file_size(path));
  MotionPhotoMetadata fd_meta;
  EXPECT_TRUE(ParseMotionPhotoFromFd(fd, 0, file_size, &fd_meta));
  // Overflow and out-of-bounds guards.
  EXPECT_FALSE(ParseMotionPhotoFromFd(
      fd, std::numeric_limits<int64_t>::max() - 10, 100, &fd_meta));
  EXPECT_FALSE(ParseMotionPhotoFromFd(fd, 0, file_size + 4096, &fd_meta));
  close(fd);

  EXPECT_EQ(fd_meta.is_motion_photo, file_meta.is_motion_photo);
  EXPECT_EQ(fd_meta.presentation_timestamp_us,
            file_meta.presentation_timestamp_us);
  EXPECT_EQ(fd_meta.video_length, file_meta.video_length);

  std::vector<uint8_t> bytes = ReadFileBytes(path);
  MotionPhotoMetadata mem_meta;
  EXPECT_TRUE(ParseMotionPhotoFromMemory(bytes.data(), bytes.size(), &mem_meta));
  EXPECT_EQ(mem_meta.is_motion_photo, file_meta.is_motion_photo);
  EXPECT_EQ(mem_meta.presentation_timestamp_us,
            file_meta.presentation_timestamp_us);
  EXPECT_EQ(mem_meta.video_length, file_meta.video_length);
}

TEST(CppLiteApiTest, ParseHeicAndNonMotionPhoto) {
  const std::string heic_mp =
      "lib/core/motion_photo/testdata/motion_photo_single_video_track.MP.heic";
  MotionPhotoMetadata heic_meta;
  EXPECT_TRUE(ParseMotionPhotoFromFile(heic_mp, &heic_meta));
  EXPECT_TRUE(heic_meta.is_motion_photo);
  EXPECT_EQ(heic_meta.presentation_timestamp_us, 500000);
  EXPECT_EQ(heic_meta.primary_image_mime, "image/heic");
  EXPECT_TRUE(heic_meta.video_length > 0);

  const std::string heic_still =
      "lib/core/motion_photo/testdata/motion_photo_photo_only.heic";
  MotionPhotoMetadata still_meta;
  EXPECT_FALSE(ParseMotionPhotoFromFile(heic_still, &still_meta));
  EXPECT_FALSE(still_meta.is_motion_photo);

  EXPECT_FALSE(ParseMotionPhotoFromMemory(nullptr, 0, &still_meta));
  EXPECT_FALSE(ParseMotionPhotoFromFile("/nonexistent/motion_photo.jpg",
                                        &still_meta));
}

TEST(CppLiteApiTest, Parse3pPluginOptions) {
  const std::string xmp_content =
      "<x:xmpmeta xmlns:x='adobe:ns:meta/'><rdf:RDF "
      "xmlns:rdf='http://www.w3.org/1999/02/22-rdf-syntax-ns#'><rdf:"
      "Description xmlns:GCamera='http://ns.google.com/photos/1.0/camera/' "
      "GCamera:MicroVideo='1' GCamera:MicroVideoVersion='1' "
      "GCamera:MicroVideoOffset='16' "
      "GCamera:MicroVideoPresentationTimestampUs='1500000'/></rdf:RDF></"
      "x:xmpmeta>";

  std::string jpeg_data;
  jpeg_data.push_back(static_cast<char>(0xFF));
  jpeg_data.push_back(static_cast<char>(0xD8));
  jpeg_data.push_back(static_cast<char>(0xFF));
  jpeg_data.push_back(static_cast<char>(0xE1));
  const uint16_t app1_len = static_cast<uint16_t>(2 + 29 + xmp_content.size());
  jpeg_data.push_back(static_cast<char>(app1_len >> 8));
  jpeg_data.push_back(static_cast<char>(app1_len & 0xFF));
  jpeg_data.append("http://ns.adobe.com/xap/1.0/\0", 29);
  jpeg_data.append(xmp_content);
  jpeg_data.push_back(static_cast<char>(0xFF));
  jpeg_data.push_back(static_cast<char>(0xD9));
  jpeg_data.append("....ftypmp42....");

  const auto* raw_ptr = reinterpret_cast<const uint8_t*>(jpeg_data.data());
  const size_t raw_size = jpeg_data.size();

  MotionPhotoMetadata meta;
  EXPECT_TRUE(ParseMotionPhotoFromMemory(raw_ptr, raw_size, &meta));
  EXPECT_TRUE(meta.is_motion_photo);
  EXPECT_EQ(meta.video_length, 16);

  HandlerOptions disabled;
  disabled.disable_3p_plugins = true;
  MotionPhotoMetadata disabled_meta;
  EXPECT_FALSE(ParseMotionPhotoFromMemory(raw_ptr, raw_size, &disabled_meta,
                                          nullptr, disabled));
  EXPECT_FALSE(disabled_meta.is_motion_photo);

  HandlerOptions only_legacy;
  only_legacy.enabled_3p_plugins = {"legacy_micro_video"};
  MotionPhotoMetadata legacy_meta;
  EXPECT_TRUE(ParseMotionPhotoFromMemory(raw_ptr, raw_size, &legacy_meta,
                                         nullptr, only_legacy));
  EXPECT_TRUE(legacy_meta.is_motion_photo);

  HandlerOptions unmatched;
  unmatched.enabled_3p_plugins = {"other_plugin"};
  MotionPhotoMetadata unmatched_meta;
  EXPECT_FALSE(ParseMotionPhotoFromMemory(raw_ptr, raw_size, &unmatched_meta,
                                          nullptr, unmatched));
  EXPECT_FALSE(unmatched_meta.is_motion_photo);
}

TEST(CppLiteApiTest, CheckFileFdMemoryWithCallback) {
  const std::string path =
      "lib/core/motion_photo/testdata/motion_photo_single_video_track.MP.jpg";
  std::vector<std::string> messages;
  EXPECT_EQ(CheckMotionPhotoFromFile(
                path, [&](const std::string& msg) { messages.push_back(msg); }),
            0);
  EXPECT_FALSE(messages.empty());
  EXPECT_EQ(CheckMotionPhotoFile(path), 0);

  const int fd = open(path.c_str(), O_RDONLY);
  ASSERT_TRUE(fd >= 0);
  const auto file_size = static_cast<int64_t>(fs::file_size(path));
  EXPECT_EQ(CheckMotionPhotoFromFd(fd, 0, file_size), 0);
  EXPECT_NE(CheckMotionPhotoFromFd(fd, 0, 0), 0);
  close(fd);

  std::vector<uint8_t> bytes = ReadFileBytes(path);
  EXPECT_EQ(CheckMotionPhotoFromMemory(bytes.data(), bytes.size()), 0);
  EXPECT_NE(CheckMotionPhotoFromMemory(nullptr, 0), 0);
}

TEST(CppLiteApiTest, InvalidAndClosedFdSafe) {
  const std::string path =
      "lib/core/motion_photo/testdata/motion_photo_single_video_track.MP.jpg";
  const int closed_fd = open(path.c_str(), O_RDONLY);
  ASSERT_TRUE(closed_fd >= 0);
  const auto file_size = static_cast<int64_t>(fs::file_size(path));
  close(closed_fd);

  // Closed non-negative FD (EBADF) must return clean failure without crashing.
  MotionPhotoMetadata meta;
  EXPECT_FALSE(ParseMotionPhotoFromFd(closed_fd, 0, file_size, &meta));
  EXPECT_NE(CheckMotionPhotoFromFd(closed_fd, 0, file_size), 0);
  EXPECT_NE(ExtractAgtmFromFd(closed_fd, 0, file_size), 0);

  // Non-seekable pipe FD (S_ISFIFO) must be rejected cleanly.
  int pipe_fds[2] = {-1, -1};
  ASSERT_EQ(pipe(pipe_fds), 0);
  EXPECT_FALSE(ParseMotionPhotoFromFd(pipe_fds[0], 0, 16, &meta));
  EXPECT_NE(CheckMotionPhotoFromFd(pipe_fds[0], 0, 16), 0);
  EXPECT_NE(ExtractAgtmFromFd(pipe_fds[0], 0, 16), 0);
  close(pipe_fds[0]);
  close(pipe_fds[1]);
}

TEST(CppLiteApiTest, ExtractAgtmFileFdMemory) {
  const std::string path =
      "lib/core/motion_photo/testdata/motion_photo_agtm.MP.jpg";
  std::string file_json;
  EXPECT_EQ(
      ExtractAgtmFromFile(path, [&](const std::string& s) { file_json += s; }),
      0);
  EXPECT_NE(file_json.find("hdrReferenceWhite"), std::string::npos);

  const int fd = open(path.c_str(), O_RDONLY);
  ASSERT_TRUE(fd >= 0);
  const auto file_size = static_cast<int64_t>(fs::file_size(path));
  // Advance caller FD cursor and verify ExtractAgtmFromFd preserves it.
  ASSERT_EQ(lseek(fd, 123, SEEK_SET), 123);
  std::string fd_json;
  EXPECT_EQ(ExtractAgtmFromFd(fd, 0, file_size,
                              [&](const std::string& s) { fd_json += s; }),
            0);
  EXPECT_EQ(lseek(fd, 0, SEEK_CUR), 123);
  close(fd);
  EXPECT_NE(ExtractAgtmFromFd(-1, 0, 10), 0);

  std::vector<uint8_t> bytes = ReadFileBytes(path);
  std::string mem_json;
  EXPECT_EQ(ExtractAgtmFromMemory(bytes.data(), bytes.size(),
                                  [&](const std::string& s) { mem_json += s; }),
            0);
  EXPECT_NE(ExtractAgtmFromMemory(nullptr, 0), 0);

  // All three entry points must emit identical AGTM JSON (no stray newline).
  EXPECT_EQ(file_json, fd_json);
  EXPECT_EQ(fd_json, mem_json);

  // Non-AGTM Motion Photo must emit empty callback output consistently.
  const std::string no_agtm_path =
      "lib/core/motion_photo/testdata/motion_photo_single_video_track.MP.jpg";
  std::string no_agtm_file, no_agtm_fd, no_agtm_mem;
  EXPECT_EQ(ExtractAgtmFromFile(
                no_agtm_path, [&](const std::string& s) { no_agtm_file += s; }),
            0);
  const int no_agtm_raw_fd = open(no_agtm_path.c_str(), O_RDONLY);
  ASSERT_TRUE(no_agtm_raw_fd >= 0);
  const auto no_agtm_size = static_cast<int64_t>(fs::file_size(no_agtm_path));
  EXPECT_EQ(
      ExtractAgtmFromFd(no_agtm_raw_fd, 0, no_agtm_size,
                        [&](const std::string& s) { no_agtm_fd += s; }),
      0);
  close(no_agtm_raw_fd);
  std::vector<uint8_t> no_agtm_bytes = ReadFileBytes(no_agtm_path);
  EXPECT_EQ(ExtractAgtmFromMemory(
                no_agtm_bytes.data(), no_agtm_bytes.size(),
                [&](const std::string& s) { no_agtm_mem += s; }),
            0);
  EXPECT_TRUE(no_agtm_file.empty());
  EXPECT_TRUE(no_agtm_fd.empty());
  EXPECT_TRUE(no_agtm_mem.empty());
}

}  // namespace
}  // namespace api
}  // namespace libmotionphoto
