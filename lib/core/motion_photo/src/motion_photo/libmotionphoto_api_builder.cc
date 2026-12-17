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

#include <sys/types.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "image_io/utils/string_outputter.h"
#include "libmotionphoto_api.h"
#include "motion_photo_builder/function.h"

namespace libmotionphoto {
namespace api {

// =========================================================================
// 4. Motion Photo Authoring & Building (Creation)
// =========================================================================

int BuildMotionPhotoFromFile(const std::string& image_path,
                             const std::string& video_path,
                             const std::string& output_path,
                             int64_t presentation_timestamp_us,
                             MessageCallback callback) {
  ::libmotionphoto::motion_photo::MotionPhotoBuilderParams params;
  params.primary_image_file_name = image_path;
  params.primary_video_file_name = video_path;
  params.output_image_file_name = output_path;
  params.presentation_timestamp_us = presentation_timestamp_us;
  ::photos_editing_formats::image_io::StringOutputter outputter(
      [callback](const std::string& msg) {
        if (callback) callback(msg);
      });
  return ::libmotionphoto::motion_photo::BuildMotionPhoto(params, outputter);
}

int BuildMotionPhotoFromFd(int image_fd, int64_t image_offset,
                           int64_t image_length, int video_fd,
                           int64_t video_offset, int64_t video_length,
                           const std::string& output_path,
                           int64_t presentation_timestamp_us,
                           MessageCallback callback) {
  if (image_fd < 0 || image_length <= 0 || video_fd < 0 || video_length <= 0) {
    if (callback) callback("Error: Invalid input file descriptor or length");
    return 1;
  }
  std::vector<uint8_t> image_bytes(image_length);
  if (lseek(image_fd, image_offset, SEEK_SET) < 0) return 1;
  if (read(image_fd, image_bytes.data(), image_length) !=
      static_cast<ssize_t>(image_length))
    return 1;

  std::vector<uint8_t> video_bytes(video_length);
  if (lseek(video_fd, video_offset, SEEK_SET) < 0) return 1;
  if (read(video_fd, video_bytes.data(), video_length) !=
      static_cast<ssize_t>(video_length))
    return 1;

  return BuildMotionPhotoFromMemory(
      image_bytes.data(), image_length, video_bytes.data(), video_length,
      output_path, presentation_timestamp_us, callback);
}

int BuildMotionPhotoFromMemory(const uint8_t* image_bytes, size_t image_size,
                               const uint8_t* video_bytes, size_t video_size,
                               const std::string& output_path,
                               int64_t presentation_timestamp_us,
                               MessageCallback callback) {
  ::libmotionphoto::motion_photo::MotionPhotoBuilderMemoryParams params;
  params.primary_image_bytes = image_bytes;
  params.primary_image_size = image_size;
  params.primary_video_bytes = video_bytes;
  params.primary_video_size = video_size;
  params.output_image_file_name = output_path;
  params.presentation_timestamp_us = presentation_timestamp_us;
  ::photos_editing_formats::image_io::StringOutputter outputter(
      [callback](const std::string& msg) {
        if (callback) callback(msg);
      });
  return ::libmotionphoto::motion_photo::BuildMotionPhotoFromMemory(params,
                                                                    outputter);
}

}  // namespace api
}  // namespace libmotionphoto
