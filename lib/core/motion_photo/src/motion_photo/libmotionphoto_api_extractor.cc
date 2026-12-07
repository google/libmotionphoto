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

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <ios>
#include <string>
#include <vector>

#include "image_io/base/data_range.h"
#include "image_io/base/data_segment.h"
#include "image_io/base/data_segment_data_source.h"
#include "image_io/base/data_source.h"
#include "image_io/base/message_handler.h"
#include "image_io/utils/string_outputter.h"
#include "libmotionphoto_api.h"
#include "motion_photo/motion_photo.h"
#include "motion_photo/motion_photo_utils.h"
#include "motion_photo/mpvd_box.h"
#include "motion_photo/src/motion_photo/libmotionphoto_api_internal.h"
#include "motion_photo_extractor/function.h"
#include "motion_photo_heif/motion_photo_heif_image_builder.h"
#include "motion_photo_mp4/motion_photo_mp4_file_builder.h"

namespace libmotionphoto {
namespace api {

namespace {

// Helper to write raw byte buffers to a disk file.
bool WriteBufferToFile(const std::string& path, const uint8_t* data,
                       size_t size) {
  std::ofstream out(path, std::ios::binary);
  if (!out.is_open()) return false;
  out.write(reinterpret_cast<const char*>(data), size);
  return out.good();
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

struct ExtractionLayout {
  bool is_motion_photo = false;
  bool is_heif = false;
  bool mpvd_is_trailing = false;
  size_t image_length = 0;
  size_t video_offset = 0;
  size_t video_length = 0;
  std::string metadata_xmp_bytes;
};

void ResolveExtractionLayoutFromSource(
    ::photos_editing_formats::image_io::DataSource* data_source, size_t size,
    ::libmotionphoto::motion_photo::FileType file_type, bool need_xmp_bytes,
    ::photos_editing_formats::image_io::MessageHandler* message_handler,
    ExtractionLayout* out) {
  MotionPhotoMetadata metadata;
  ::libmotionphoto::motion_photo::MpvdBox mpvd_box;
  const bool is_mp = api_internal::ParseMotionPhotoFromSource(
      data_source, size, file_type, &metadata, message_handler,
      HandlerOptions(), need_xmp_bytes ? &out->metadata_xmp_bytes : nullptr,
      &mpvd_box);
  out->is_motion_photo = is_mp;
  out->is_heif = ::libmotionphoto::motion_photo::IsHeif(file_type);
  if (!is_mp) {
    return;
  }
  if (out->is_heif) {
    if (mpvd_box.IsValid() && mpvd_box.GetStartIndex() > 0) {
      out->mpvd_is_trailing =
          (mpvd_box.GetStartIndex() + mpvd_box.GetLength() == size);
      out->image_length =
          out->mpvd_is_trailing ? mpvd_box.GetStartIndex() : size;
      if (mpvd_box.GetVideoLength() > 0) {
        out->video_offset =
            mpvd_box.GetStartIndex() + mpvd_box.GetHeaderLength();
        out->video_length = mpvd_box.GetVideoLength();
      }
    }
    return;
  }
  if (metadata.video_length >= 0 &&
      static_cast<size_t>(metadata.video_length) <= size) {
    out->video_length = static_cast<size_t>(metadata.video_length);
    out->image_length = size - out->video_length;
    out->video_offset = size - out->video_length;
  }
}

bool ExtractPrimaryWithLayoutFromFd(
    int fd, int64_t offset, size_t total_size, const ExtractionLayout& layout,
    const std::string& output_image_path,
    ::photos_editing_formats::image_io::MessageHandler* message_handler) {
  if (!layout.is_motion_photo || layout.image_length == 0 ||
      layout.image_length > total_size) {
    return false;
  }
  // Reads only [0, layout.image_length) so trailing 'mpvd' video bytes are
  // never loaded into RAM when rebuilding still HEIF/AVIF metadata.
  std::vector<uint8_t> buffer(layout.image_length);
  if (!PreadExact(fd, offset, layout.image_length, buffer.data())) {
    return false;
  }
  if (layout.is_heif) {
    return ::libmotionphoto::motion_photo::MotionPhotoHeifImageBuilder::
        StripToStillImageFromMemory(
            buffer.data(), buffer.size(),
            layout.mpvd_is_trailing ? buffer.size() : 0, "", output_image_path,
            message_handler);
  }
  return WriteBufferToFile(output_image_path, buffer.data(), buffer.size());
}

bool ExtractPrimaryWithLayoutFromMemory(
    const uint8_t* data, size_t size, const ExtractionLayout& layout,
    const std::string& output_image_path,
    ::photos_editing_formats::image_io::MessageHandler* message_handler) {
  if (!layout.is_motion_photo || layout.image_length == 0 ||
      layout.image_length > size) {
    return false;
  }
  if (layout.is_heif) {
    return ::libmotionphoto::motion_photo::MotionPhotoHeifImageBuilder::
        StripToStillImageFromMemory(
            data, size, layout.mpvd_is_trailing ? layout.image_length : 0, "",
            output_image_path, message_handler);
  }
  return WriteBufferToFile(output_image_path, data, layout.image_length);
}

bool ExtractVideoWithLayoutFromFd(int fd, int64_t offset, size_t total_size,
                                  const ExtractionLayout& layout,
                                  const std::string& output_video_path) {
  if (!layout.is_motion_photo || layout.video_length == 0 ||
      layout.video_offset >= total_size ||
      layout.video_length > total_size - layout.video_offset) {
    return false;
  }
  std::vector<uint8_t> buffer(layout.video_length);
  if (!PreadExact(fd, offset + static_cast<int64_t>(layout.video_offset),
                  layout.video_length, buffer.data())) {
    return false;
  }
  if (!WriteBufferToFile(output_video_path, buffer.data(), buffer.size())) {
    return false;
  }
  ::photos_editing_formats::image_io::MessageHandler message_handler;
  ::libmotionphoto::motion_photo::MotionPhotoMp4FileBuilder::StripMetadataTrack(
      output_video_path, &message_handler);
  return true;
}

bool ExtractVideoWithLayoutFromMemory(const uint8_t* data, size_t size,
                                      const ExtractionLayout& layout,
                                      const std::string& output_video_path) {
  if (!layout.is_motion_photo || layout.video_length == 0 ||
      layout.video_offset >= size ||
      layout.video_length > size - layout.video_offset) {
    return false;
  }
  if (!WriteBufferToFile(output_video_path, data + layout.video_offset,
                         layout.video_length)) {
    return false;
  }
  ::photos_editing_formats::image_io::MessageHandler message_handler;
  ::libmotionphoto::motion_photo::MotionPhotoMp4FileBuilder::StripMetadataTrack(
      output_video_path, &message_handler);
  return true;
}

bool WriteExtractedMetadata(const ExtractionLayout& layout,
                            const std::string& output_path) {
  if (layout.metadata_xmp_bytes.empty()) {
    return false;
  }
  return WriteBufferToFile(
      output_path,
      reinterpret_cast<const uint8_t*>(layout.metadata_xmp_bytes.data()),
      layout.metadata_xmp_bytes.size());
}

}  // namespace

// =========================================================================
// 3. Media & Metadata Extraction (File-Writing)
// =========================================================================

bool ExtractPrimaryImageFromFile(const std::string& input_filepath,
                                 const std::string& output_image_path,
                                 MessageCallback callback) {
  int fd = open(input_filepath.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size <= 0) {
    close(fd);
    return false;
  }
  bool res =
      ExtractPrimaryImageFromFd(fd, 0, st.st_size, output_image_path, callback);
  close(fd);
  return res;
}

bool ExtractPrimaryImageFromFd(int fd, int64_t offset, int64_t length,
                               const std::string& output_image_path,
                               MessageCallback callback) {
  if (!api_internal::ValidateFdSlice(fd, offset, length) ||
      output_image_path.empty()) {
    return false;
  }
  ::photos_editing_formats::image_io::MessageHandler message_handler;
  api_internal::ConfigureMessageHandler(callback, &message_handler);
  ::libmotionphoto::motion_photo::FileType file_type =
      api_internal::SniffFileTypeFromFd(fd, offset);
  ::libmotionphoto::motion_photo::FdDataSource data_source(
      fd, offset, length, /*owns_fd=*/false);
  ExtractionLayout layout;
  ResolveExtractionLayoutFromSource(
      &data_source, static_cast<size_t>(length), file_type,
      /*need_xmp_bytes=*/false, &message_handler, &layout);
  return ExtractPrimaryWithLayoutFromFd(fd, offset, static_cast<size_t>(length),
                                        layout, output_image_path,
                                        &message_handler);
}

bool ExtractPrimaryImageFromMemory(const uint8_t* data, size_t size,
                                   const std::string& output_image_path,
                                   MessageCallback callback) {
  if (data == nullptr || size == 0 || output_image_path.empty()) return false;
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
  ExtractionLayout layout;
  ResolveExtractionLayoutFromSource(&data_source, size, file_type,
                                    /*need_xmp_bytes=*/false, &message_handler,
                                    &layout);
  return ExtractPrimaryWithLayoutFromMemory(data, size, layout,
                                            output_image_path,
                                            &message_handler);
}

bool ExtractVideoTrackFromFile(const std::string& input_filepath,
                               const std::string& output_video_path,
                               MessageCallback callback) {
  int fd = open(input_filepath.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size <= 0) {
    close(fd);
    return false;
  }
  bool res =
      ExtractVideoTrackFromFd(fd, 0, st.st_size, output_video_path, callback);
  close(fd);
  return res;
}

bool ExtractVideoTrackFromFd(int fd, int64_t offset, int64_t length,
                             const std::string& output_video_path,
                             MessageCallback callback) {
  if (!api_internal::ValidateFdSlice(fd, offset, length) ||
      output_video_path.empty()) {
    return false;
  }
  ::photos_editing_formats::image_io::MessageHandler message_handler;
  api_internal::ConfigureMessageHandler(callback, &message_handler);
  ::libmotionphoto::motion_photo::FileType file_type =
      api_internal::SniffFileTypeFromFd(fd, offset);
  ::libmotionphoto::motion_photo::FdDataSource data_source(
      fd, offset, length, /*owns_fd=*/false);
  ExtractionLayout layout;
  ResolveExtractionLayoutFromSource(
      &data_source, static_cast<size_t>(length), file_type,
      /*need_xmp_bytes=*/false, &message_handler, &layout);
  return ExtractVideoWithLayoutFromFd(fd, offset, static_cast<size_t>(length),
                                      layout, output_video_path);
}

bool ExtractVideoTrackFromMemory(const uint8_t* data, size_t size,
                                 const std::string& output_video_path,
                                 MessageCallback callback) {
  if (data == nullptr || size == 0 || output_video_path.empty()) return false;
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
  ExtractionLayout layout;
  ResolveExtractionLayoutFromSource(&data_source, size, file_type,
                                    /*need_xmp_bytes=*/false, &message_handler,
                                    &layout);
  return ExtractVideoWithLayoutFromMemory(data, size, layout,
                                          output_video_path);
}

bool ExtractMotionPhotoFromFile(const ExtractorParams& params,
                                MessageCallback callback) {
  ::libmotionphoto::motion_photo::MotionPhotoExtractorParams internal_params;
  internal_params.motion_photo_file_name = params.motion_photo_filepath;
  internal_params.primary_image_file_name_output =
      params.primary_image_output_path;
  internal_params.video_file_name_output = params.video_output_path;
  internal_params.metadata_file_name_output = params.metadata_output_path;
  internal_params.strip_video_metadata_track_on_trailer = true;
  ::photos_editing_formats::image_io::StringOutputter outputter(
      [callback](const std::string& msg) {
        if (callback) callback(msg);
      });
  int status = ::libmotionphoto::motion_photo::ExtractMotionPhoto(
      internal_params, outputter);
  return status == 0;
}

bool ExtractMotionPhotoFromFd(int fd, int64_t offset, int64_t length,
                              const ExtractorParams& params,
                              MessageCallback callback) {
  if (!api_internal::ValidateFdSlice(fd, offset, length)) {
    return false;
  }
  if (params.primary_image_output_path.empty() &&
      params.video_output_path.empty() && params.metadata_output_path.empty()) {
    return false;
  }
  ::photos_editing_formats::image_io::MessageHandler message_handler;
  api_internal::ConfigureMessageHandler(callback, &message_handler);
  ::libmotionphoto::motion_photo::FileType file_type =
      api_internal::SniffFileTypeFromFd(fd, offset);
  ::libmotionphoto::motion_photo::FdDataSource data_source(
      fd, offset, length, /*owns_fd=*/false);
  ExtractionLayout layout;
  ResolveExtractionLayoutFromSource(
      &data_source, static_cast<size_t>(length), file_type,
      /*need_xmp_bytes=*/!params.metadata_output_path.empty(),
      &message_handler, &layout);

  const size_t total_size = static_cast<size_t>(length);
  bool success = true;
  if (!params.primary_image_output_path.empty()) {
    success = ExtractPrimaryWithLayoutFromFd(
        fd, offset, total_size, layout, params.primary_image_output_path,
        &message_handler);
  }
  if (success && !params.video_output_path.empty()) {
    success = ExtractVideoWithLayoutFromFd(fd, offset, total_size, layout,
                                           params.video_output_path);
  }
  if (success && !params.metadata_output_path.empty()) {
    success = WriteExtractedMetadata(layout, params.metadata_output_path);
  }
  return success;
}

bool ExtractMotionPhotoFromMemory(const uint8_t* data, size_t size,
                                  const ExtractorParams& params,
                                  MessageCallback callback) {
  if (data == nullptr || size == 0) {
    return false;
  }
  if (params.primary_image_output_path.empty() &&
      params.video_output_path.empty() && params.metadata_output_path.empty()) {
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
  ExtractionLayout layout;
  ResolveExtractionLayoutFromSource(
      &data_source, size, file_type,
      /*need_xmp_bytes=*/!params.metadata_output_path.empty(),
      &message_handler, &layout);

  bool success = true;
  if (!params.primary_image_output_path.empty()) {
    success = ExtractPrimaryWithLayoutFromMemory(
        data, size, layout, params.primary_image_output_path, &message_handler);
  }
  if (success && !params.video_output_path.empty()) {
    success = ExtractVideoWithLayoutFromMemory(data, size, layout,
                                               params.video_output_path);
  }
  if (success && !params.metadata_output_path.empty()) {
    success = WriteExtractedMetadata(layout, params.metadata_output_path);
  }
  return success;
}

}  // namespace api
}  // namespace libmotionphoto
