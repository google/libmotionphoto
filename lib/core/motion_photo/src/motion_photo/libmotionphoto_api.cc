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

#include "libmotionphoto_api.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "image_io/base/data_range.h"
#include "image_io/base/data_segment.h"
#include "image_io/base/data_segment_data_source.h"
#include "image_io/base/data_source.h"
#include "image_io/base/message_handler.h"
#include "image_io/base/message_writer.h"
#include "image_io/utils/string_outputter.h"
#include "image_io/utils/string_outputter_message_writer.h"
#include "motion_photo/camera_metadata.h"
#include "motion_photo/metadata_engine.h"
#include "motion_photo/metadata_value.h"
#include "motion_photo/motion_photo.h"
#include "motion_photo/motion_photo_parser.h"
#include "motion_photo/motion_photo_utils.h"
#include "motion_photo/mpvd_box.h"
#include "motion_photo/src/motion_photo/libmotionphoto_api_internal.h"
#include "motion_photo_checker/function.h"
#include "motion_photo_heif/motion_photo_heif_info_builder.h"

namespace libmotionphoto {

namespace {

// Internal helper copying nested image_io fields into clean native structs.
void PopulateNativeMetadata(
    const ::libmotionphoto::motion_photo::MotionPhoto& photo,
    api::MotionPhotoMetadata* out) {
  if (out == nullptr) return;
  const auto& camera = photo.GetCameraMetadata();
  if (camera.motion_photo_presentation_timestamp_us.WasAssigned() &&
      camera.motion_photo_presentation_timestamp_us.IsValid()) {
    out->presentation_timestamp_us =
        camera.motion_photo_presentation_timestamp_us.GetValue();
  }
  const auto& container = photo.GetContainerMetadata();
  if (!container.version.GetValue().empty()) {
    try {
      out->container.version = std::stoi(container.version.GetValue());
    } catch (...) {
      out->container.version = 1;
    }
  }
  out->container.items.clear();
  for (const auto& item : container.items) {
    api::ContainerItem native_item;
    native_item.mime = item.mime.GetValue();
    native_item.semantic = item.semantic.GetValue();
    native_item.length = item.length.GetValue();
    native_item.padding = item.padding.GetValue();
    out->container.items.push_back(native_item);
  }
  if (!out->container.items.empty()) {
    out->primary_image_mime = out->container.items[0].mime;
    out->image_padding = out->container.items[0].padding;
  }
  const api::ContainerItem* video_item = nullptr;
  for (size_t i = 1; i < out->container.items.size(); ++i) {
    if (::libmotionphoto::motion_photo::EqualsIgnoreCase(
            std::string_view(out->container.items[i].semantic),
            ::libmotionphoto::motion_photo::kContainerVideoItemSemantic)) {
      video_item = &out->container.items[i];
      break;
    }
  }
  if (video_item == nullptr && out->container.items.size() >= 2) {
    video_item = &out->container.items[1];
  }
  if (video_item != nullptr) {
    out->video_mime = video_item->mime;
    out->video_length = video_item->length;
  }
}

}  // namespace

namespace api_internal {

void ConfigureMessageHandler(
    api::MessageCallback callback,
    ::photos_editing_formats::image_io::MessageHandler* handler) {
  if (!callback || handler == nullptr) return;
  handler->SetMessageWriter(
      std::unique_ptr<::photos_editing_formats::image_io::MessageWriter>(
          new ::photos_editing_formats::image_io::StringOutputterMessageWriter(
              ::photos_editing_formats::image_io::StringOutputter(
                  [callback](const std::string& msg) { callback(msg); }))));
}

bool ValidateFdSlice(int fd, int64_t offset, int64_t length) {
  if (fd < 0 || offset < 0 || length <= 0) {
    return false;
  }
  if (static_cast<uint64_t>(length) > std::numeric_limits<size_t>::max()) {
    return false;
  }
  struct stat st;
  if (fstat(fd, &st) != 0 || S_ISDIR(st.st_mode) || S_ISFIFO(st.st_mode) ||
      S_ISSOCK(st.st_mode) || st.st_size < 0) {
    return false;
  }
  const int64_t file_size = static_cast<int64_t>(st.st_size);
  if (offset > file_size || length > file_size - offset) {
    return false;
  }
  return true;
}

bool PreadExact(int fd, int64_t offset, size_t size, uint8_t* out) {
  size_t total_read = 0;
  while (total_read < size) {
    ssize_t bytes =
        pread(fd, out + total_read, size - total_read,
              offset + static_cast<int64_t>(total_read));
    if (bytes <= 0) {
      if (bytes < 0 && errno == EINTR) continue;
      return false;
    }
    total_read += static_cast<size_t>(bytes);
  }
  return true;
}

::libmotionphoto::motion_photo::FileType SniffFileTypeFromFd(int fd,
                                                             int64_t offset) {
  uint8_t header_buf[64];
  ssize_t header_read = pread(fd, header_buf, sizeof(header_buf), offset);
  if (header_read <= 0) {
    return ::libmotionphoto::motion_photo::FileType::kJpeg;
  }
  return ::libmotionphoto::motion_photo::SniffFileTypeOrDefaultJpeg(
      header_buf, static_cast<size_t>(header_read));
}

bool ParseMotionPhotoFromSource(
    ::photos_editing_formats::image_io::DataSource* data_source, size_t size,
    ::libmotionphoto::motion_photo::FileType file_type,
    api::MotionPhotoMetadata* out_metadata,
    ::photos_editing_formats::image_io::MessageHandler* message_handler,
    const api::HandlerOptions& options, std::string* out_raw_xmp,
    ::libmotionphoto::motion_photo::MpvdBox* out_mpvd_box) {
  ::libmotionphoto::motion_photo::MetadataEngine engine(message_handler);
  ::libmotionphoto::motion_photo::HandlerOptions engine_options;
  engine_options.disable_3p_plugins = options.disable_3p_plugins;
  engine_options.enabled_3p_plugins = options.enabled_3p_plugins;
  ::libmotionphoto::motion_photo::MetadataCollection collection =
      engine.Parse(data_source, size, file_type, engine_options);
  bool is_mp = engine.IsMotionPhoto(collection, engine_options);

  if (out_raw_xmp != nullptr) {
    out_raw_xmp->clear();
    for (const auto& block : collection.blocks()) {
      if (block.type() == ::libmotionphoto::motion_photo::BLOCK_TYPE_XMP &&
          !block.raw_bytes().empty()) {
        *out_raw_xmp = block.raw_bytes();
        break;
      }
    }
  }

  api::MotionPhotoMetadata local_metadata;
  api::MotionPhotoMetadata* metadata =
      out_metadata != nullptr ? out_metadata : &local_metadata;
  if (out_metadata != nullptr) {
    out_metadata->is_motion_photo = is_mp;
  }

  ::libmotionphoto::motion_photo::MotionPhoto photo;
  ::libmotionphoto::motion_photo::MotionPhotoParser parser(message_handler);
  size_t bytes_parsed = 0;

  for (const auto& block : collection.blocks()) {
    if (is_mp && block.has_video_length() && block.video_length() > 0) {
      metadata->video_length = block.video_length();
    }
    if (block.type() == ::libmotionphoto::motion_photo::BLOCK_TYPE_XMP ||
        block.format_identifier() == "XMP") {
      std::string_view xml(block.raw_bytes().data(), block.raw_bytes().size());
      if (out_metadata != nullptr &&
          parser.ParseXmpString(xml, &photo, &bytes_parsed)) {
        PopulateNativeMetadata(photo, out_metadata);
      }
    }
  }

  if (::libmotionphoto::motion_photo::IsHeif(file_type)) {
    ::libmotionphoto::motion_photo::MotionPhotoHeifInfoBuilder heif_builder(
        message_handler);
    if (heif_builder.Build(data_source, size)) {
      const auto& xmp_ranges = heif_builder.GetXmpStringRanges();
      if (out_metadata != nullptr && !xmp_ranges.empty() &&
          parser.ParseXmpRanges(xmp_ranges, data_source, &photo,
                                &bytes_parsed)) {
        PopulateNativeMetadata(photo, out_metadata);
      }
      if (heif_builder.GetMpvdBox().IsValid()) {
        metadata->video_length = heif_builder.GetMpvdBox().GetVideoLength();
        is_mp = true;
      }
    }
    if (out_mpvd_box != nullptr && heif_builder.GetMpvdBox().IsValid()) {
      *out_mpvd_box = heif_builder.GetMpvdBox();
    }
  }

  if (out_metadata == nullptr) {
    return is_mp;
  }
  out_metadata->is_motion_photo = is_mp;
  if (out_metadata->primary_image_mime.empty()) {
    const char* fallback_mime =
        ::libmotionphoto::motion_photo::GetPrimaryImageMimeType(file_type);
    out_metadata->primary_image_mime =
        (fallback_mime[0] != '\0') ? fallback_mime : "image/jpeg";
  }
  if (out_metadata->video_mime.empty()) {
    out_metadata->video_mime = "video/mp4";
  }
  if (out_metadata->container.items.empty() && is_mp) {
    out_metadata->container.items.resize(2);
    out_metadata->container.items[0].mime = out_metadata->primary_image_mime;
    out_metadata->container.items[0].padding = out_metadata->image_padding;
    out_metadata->container.items[1].mime = out_metadata->video_mime;
    out_metadata->container.items[1].length = out_metadata->video_length;
  }

  return is_mp;
}

}  // namespace api_internal

namespace api {

// =========================================================================
// 1. Parsing & Inspection (Decoding / Metadata Extraction)
// =========================================================================

bool ParseMotionPhotoFromFile(const std::string& filepath,
                              MotionPhotoMetadata* out_metadata,
                              MessageCallback callback,
                              const HandlerOptions& options) {
  ::photos_editing_formats::image_io::MessageHandler message_handler;
  api_internal::ConfigureMessageHandler(callback, &message_handler);

  ::libmotionphoto::motion_photo::FileType file_type =
      ::libmotionphoto::motion_photo::GetFileTypeFromFileName(filepath);

  int fd = open(filepath.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size <= 0) {
    close(fd);
    return false;
  }
  int64_t file_size = st.st_size;

  ::libmotionphoto::motion_photo::FdDataSource data_source(
      fd, /*base_offset=*/0, file_size, /*owns_fd=*/true);
  return api_internal::ParseMotionPhotoFromSource(
      &data_source, static_cast<size_t>(file_size), file_type, out_metadata,
      &message_handler, options);
}

bool ParseMotionPhotoFromFd(int fd, int64_t offset, int64_t length,
                            MotionPhotoMetadata* out_metadata,
                            MessageCallback callback,
                            const HandlerOptions& options) {
  if (!api_internal::ValidateFdSlice(fd, offset, length)) {
    return false;
  }

  ::libmotionphoto::motion_photo::FileType file_type =
      api_internal::SniffFileTypeFromFd(fd, offset);

  ::photos_editing_formats::image_io::MessageHandler message_handler;
  api_internal::ConfigureMessageHandler(callback, &message_handler);

  ::libmotionphoto::motion_photo::FdDataSource data_source(
      fd, offset, length, /*owns_fd=*/false);
  return api_internal::ParseMotionPhotoFromSource(
      &data_source, static_cast<size_t>(length), file_type, out_metadata,
      &message_handler, options);
}

bool ParseMotionPhotoFromMemory(const uint8_t* data, size_t size,
                                MotionPhotoMetadata* out_metadata,
                                MessageCallback callback,
                                const HandlerOptions& options) {
  if (data == nullptr || size == 0) {
    return false;
  }

  ::photos_editing_formats::image_io::MessageHandler message_handler;
  api_internal::ConfigureMessageHandler(callback, &message_handler);

  ::libmotionphoto::motion_photo::FileType file_type =
      ::libmotionphoto::motion_photo::SniffFileTypeOrDefaultJpeg(data, size);

  auto data_segment = ::photos_editing_formats::image_io::DataSegment::Create(
      ::photos_editing_formats::image_io::DataRange(0, size), data,
      ::photos_editing_formats::image_io::DataSegment::BufferDispositionPolicy::
          kDontDelete);
  ::photos_editing_formats::image_io::DataSegmentDataSource data_source(
      data_segment);
  return api_internal::ParseMotionPhotoFromSource(
      &data_source, size, file_type, out_metadata, &message_handler, options);
}

// =========================================================================
// 2. Container Validation (Checking)
// =========================================================================

int CheckMotionPhotoFromFile(const std::string& filepath,
                             MessageCallback callback) {
  ::photos_editing_formats::image_io::StringOutputter outputter(
      [callback](const std::string& msg) {
        if (callback) callback(msg);
      });
  return ::libmotionphoto::motion_photo::CheckMotionPhoto(filepath, outputter);
}

int CheckMotionPhotoFromFd(int fd, int64_t offset, int64_t length,
                           MessageCallback callback) {
  if (!api_internal::ValidateFdSlice(fd, offset, length)) {
    return 1;
  }
  ::libmotionphoto::motion_photo::FileType file_type =
      api_internal::SniffFileTypeFromFd(fd, offset);
  ::photos_editing_formats::image_io::StringOutputter outputter(
      [callback](const std::string& msg) {
        if (callback) callback(msg);
      });
  ::libmotionphoto::motion_photo::FdDataSource data_source(
      fd, offset, length, /*owns_fd=*/false);
  return ::libmotionphoto::motion_photo::CheckMotionPhotoFromSource(
      &data_source, static_cast<size_t>(length), file_type, "", outputter);
}

int CheckMotionPhotoFromMemory(const uint8_t* data, size_t size,
                               MessageCallback callback) {
  if (data == nullptr || size == 0) {
    return 1;
  }
  ::libmotionphoto::motion_photo::FileType file_type =
      ::libmotionphoto::motion_photo::SniffFileTypeOrDefaultJpeg(data, size);
  ::photos_editing_formats::image_io::StringOutputter outputter(
      [callback](const std::string& msg) {
        if (callback) callback(msg);
      });
  auto data_segment = ::photos_editing_formats::image_io::DataSegment::Create(
      ::photos_editing_formats::image_io::DataRange(0, size), data,
      ::photos_editing_formats::image_io::DataSegment::BufferDispositionPolicy::
          kDontDelete);
  ::photos_editing_formats::image_io::DataSegmentDataSource data_source(
      data_segment);
  return ::libmotionphoto::motion_photo::CheckMotionPhotoFromSource(
      &data_source, size, file_type, "", outputter);
}

// =========================================================================
// 3. AGTM Metadata Extraction
// =========================================================================

int ExtractAgtmFromFile(const std::string& filepath, MessageCallback callback) {
  MotionPhotoMetadata metadata;
  if (!ParseMotionPhotoFromFile(filepath, &metadata, callback)) {
    if (callback)
      callback("Error: Failed to parse motion photo metadata from file: " +
               filepath);
    return 1;
  }
  int64_t target_ts = metadata.presentation_timestamp_us >= 0
                          ? metadata.presentation_timestamp_us
                          : 0;
  ::photos_editing_formats::image_io::MessageHandler message_handler;
  api_internal::ConfigureMessageHandler(callback, &message_handler);
  ::libmotionphoto::motion_photo::MetadataEngine engine(&message_handler);
  std::string agtm_json = engine.ExtractAgtmAtTimestamp(filepath, target_ts);
  if (callback && !agtm_json.empty()) {
    callback(agtm_json);
  }
  return 0;
}

int ExtractAgtmFromFd(int fd, int64_t offset, int64_t length,
                      MessageCallback callback) {
  if (!api_internal::ValidateFdSlice(fd, offset, length)) {
    if (callback) {
      callback("Error: Invalid file descriptor slice");
    }
    return 1;
  }
  const size_t slice_size = static_cast<size_t>(length);
  std::vector<uint8_t> buffer(slice_size);
  if (!api_internal::PreadExact(fd, offset, slice_size, buffer.data())) {
    if (callback) {
      callback("Error: Failed to read motion photo payload from fd");
    }
    return 1;
  }
  return ExtractAgtmFromMemory(buffer.data(), buffer.size(), callback);
}

int ExtractAgtmFromMemory(const uint8_t* data, size_t size,
                          MessageCallback callback) {
  if (data == nullptr || size == 0) {
    if (callback) callback("Error: Invalid memory buffer");
    return 1;
  }
  MotionPhotoMetadata metadata;
  if (!ParseMotionPhotoFromMemory(data, size, &metadata, callback)) {
    if (callback)
      callback(
          "Error: Failed to parse motion photo metadata from memory buffer");
    return 1;
  }
  int64_t target_ts = metadata.presentation_timestamp_us >= 0
                          ? metadata.presentation_timestamp_us
                          : 0;
  ::photos_editing_formats::image_io::MessageHandler message_handler;
  api_internal::ConfigureMessageHandler(callback, &message_handler);
  ::libmotionphoto::motion_photo::MetadataEngine engine(&message_handler);
  std::string json = engine.ExtractAgtmAtTimestampMemory(data, size, target_ts);
  if (callback && !json.empty()) {
    callback(json);
  }
  return 0;
}

// =========================================================================
// 5. Library Version
// =========================================================================

std::string GetLibMotionPhotoVersion() { return "1.0.0"; }

}  // namespace api
}  // namespace libmotionphoto
