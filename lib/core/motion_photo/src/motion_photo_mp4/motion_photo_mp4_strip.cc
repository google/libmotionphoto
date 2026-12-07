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

// MotionPhotoMp4FileBuilder::StripMetadataTrack does not use mp4v2, so it lives
// in motion_photo_mp4 (read/strip) rather than motion_photo_mp4_muxer.

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "image_io/base/message.h"
#include "image_io/base/message_handler.h"
#include "motion_photo/motion_photo_source.h"
#include "motion_photo_mp4/motion_photo_mp4_file_builder.h"
#include "motion_photo_mp4/mp4_mett_box_injector.h"

namespace libmotionphoto {
namespace motion_photo {

using image_io::Message;
using image_io::MessageHandler;
using std::string;
using std::vector;

namespace {

bool PreadAll(int fd, uint8_t* dest, size_t size, off_t offset) {
  size_t total_read = 0;
  while (total_read < size) {
    ssize_t n = pread(fd, dest + total_read, size - total_read,
                      offset + static_cast<off_t>(total_read));
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      return false;
    }
    total_read += static_cast<size_t>(n);
  }
  return true;
}

bool PwriteAll(int fd, const uint8_t* data, size_t size, off_t offset) {
  size_t total_written = 0;
  while (total_written < size) {
    ssize_t n = pwrite(fd, data + total_written, size - total_written,
                       offset + static_cast<off_t>(total_written));
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      return false;
    }
    total_written += static_cast<size_t>(n);
  }
  return true;
}

}  // namespace

bool MotionPhotoMp4FileBuilder::StripMetadataTrack(
    const string& file_name, MessageHandler* message_handler) {
  auto report_error = [&](const string& msg) {
    if (message_handler != nullptr) {
      message_handler->ReportMessage(Message::kStdLibError, msg);
    }
  };

  class LocalFdMediaSource : public MediaSource {
   public:
    LocalFdMediaSource(int fd, size_t size) : fd_(fd), size_(size) {}
    size_t GetSize() const override { return size_; }
    bool ReadAt(size_t offset, size_t length, uint8_t* dest) const override {
      if (fd_ < 0 || offset > size_ || length > size_ - offset ||
          offset > static_cast<size_t>(std::numeric_limits<off_t>::max())) {
        return false;
      }
      if (length == 0) {
        return true;
      }
      if (dest == nullptr) {
        return false;
      }
      return PreadAll(fd_, dest, length, static_cast<off_t>(offset));
    }
    int GetFd() const override { return fd_; }

   private:
    int fd_;
    size_t size_;
  };

  int fd = open(file_name.c_str(), O_RDWR);
  if (fd < 0) {
    report_error("Failed to open MP4 file: " + file_name);
    return false;
  }
  struct ScopedFd {
    int fd;
    ~ScopedFd() {
      if (fd >= 0) {
        close(fd);
      }
    }
  } fd_guard{fd};

  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size < 0) {
    report_error("Failed to stat MP4 file: " + file_name);
    return false;
  }
  const size_t source_size = static_cast<size_t>(st.st_size);
  LocalFdMediaSource source(fd, source_size);

  PreparedMp4MettStrip prepared;
  if (!PrepareMp4MettStrip(source, &prepared)) {
    errno = EIO;
    report_error("Failed to parse MP4 metadata tracks: " + file_name);
    return false;
  }

  if (!prepared.has_changes) {
    return true;
  }

  if (prepared.rebuilt_moov.size() > prepared.moov_size ||
      prepared.output_video_size >
          static_cast<size_t>(std::numeric_limits<off_t>::max())) {
    errno = EIO;
    report_error("Invalid stripped moov size for file: " + file_name);
    return false;
  }

  // Back up the original moov bytes covered by rebuilt_moov when sliding
  // trailing mdat bytes, so an immediate read failure before any mdat write can
  // cleanly restore the original moov header.
  constexpr size_t kMaxMoovRollbackBytes = 16 * 1024 * 1024;
  vector<uint8_t> original_moov_backup;
  if (!prepared.moov_at_end &&
      prepared.rebuilt_moov.size() <= kMaxMoovRollbackBytes) {
    original_moov_backup.resize(prepared.rebuilt_moov.size());
    if (!PreadAll(fd, original_moov_backup.data(), original_moov_backup.size(),
                  static_cast<off_t>(prepared.moov_offset))) {
      original_moov_backup.clear();
    }
  }

  if (!PwriteAll(fd, prepared.rebuilt_moov.data(),
                 prepared.rebuilt_moov.size(),
                 static_cast<off_t>(prepared.moov_offset))) {
    report_error("Failed to write rebuilt moov box: " + file_name);
    return false;
  }

  if (!prepared.moov_at_end) {
    constexpr size_t kSlideChunkSize = 64 * 1024;
    vector<uint8_t> chunk(kSlideChunkSize);
    size_t read_pos = prepared.moov_offset + prepared.moov_size;
    size_t write_pos = prepared.moov_offset + prepared.rebuilt_moov.size();
    bool mdat_modified = false;
    while (read_pos < source_size) {
      size_t to_move = std::min(kSlideChunkSize, source_size - read_pos);
      if (!PreadAll(fd, chunk.data(), to_move, static_cast<off_t>(read_pos))) {
        if (!mdat_modified && !original_moov_backup.empty()) {
          PwriteAll(fd, original_moov_backup.data(), original_moov_backup.size(),
                    static_cast<off_t>(prepared.moov_offset));
        }
        report_error("Failed to shift MP4 payload after stripping moov: " +
                     file_name);
        return false;
      }
      if (!PwriteAll(fd, chunk.data(), to_move,
                     static_cast<off_t>(write_pos))) {
        report_error("Failed to shift MP4 payload after stripping moov: " +
                     file_name);
        return false;
      }
      mdat_modified = true;
      read_pos += to_move;
      write_pos += to_move;
    }
  }

  if (ftruncate(fd, static_cast<off_t>(prepared.output_video_size)) != 0) {
    report_error("Failed to truncate MP4 file after stripping moov: " +
                 file_name);
    return false;
  }

  if (fsync(fd) != 0 && errno != EINVAL) {
    report_error("Failed to sync MP4 file after stripping moov: " + file_name);
    return false;
  }

  return true;
}

}  // namespace motion_photo
}  // namespace libmotionphoto
