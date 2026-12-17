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

#ifndef MOTION_PHOTO_SRC_MOTION_PHOTO_LIBMOTIONPHOTO_API_INTERNAL_H_
#define MOTION_PHOTO_SRC_MOTION_PHOTO_LIBMOTIONPHOTO_API_INTERNAL_H_

#include <cstddef>
#include <cstdint>
#include <string>

#include "image_io/base/data_source.h"
#include "image_io/base/message_handler.h"
#include "libmotionphoto_api.h"
#include "motion_photo/motion_photo.h"
#include "motion_photo/mpvd_box.h"

namespace libmotionphoto {
namespace api_internal {

void ConfigureMessageHandler(
    api::MessageCallback callback,
    ::photos_editing_formats::image_io::MessageHandler* handler);

bool ValidateFdSlice(int fd, int64_t offset, int64_t length);

bool PreadExact(int fd, int64_t offset, size_t size, uint8_t* out);

motion_photo::FileType SniffFileTypeFromFd(int fd, int64_t offset);

// out_raw_xmp and out_mpvd_box are optional outputs used by the Full-only
// file-writing extractor (nullptr in Lite read-only calls).
bool ParseMotionPhotoFromSource(
    ::photos_editing_formats::image_io::DataSource* data_source, size_t size,
    motion_photo::FileType file_type, api::MotionPhotoMetadata* out_metadata,
    ::photos_editing_formats::image_io::MessageHandler* message_handler,
    const api::HandlerOptions& options, std::string* out_raw_xmp = nullptr,
    motion_photo::MpvdBox* out_mpvd_box = nullptr);

}  // namespace api_internal
}  // namespace libmotionphoto

#endif  // MOTION_PHOTO_SRC_MOTION_PHOTO_LIBMOTIONPHOTO_API_INTERNAL_H_
