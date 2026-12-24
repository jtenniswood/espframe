#include "offline_preview_files.h"

#include "photo_source.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cinttypes>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace espframe::native {
namespace {

uint32_t file_size(const std::string &path) {
  struct stat info{};
  if (path.empty() || stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) ||
      info.st_size <= 0 || info.st_size > OfflineCatalog::max_preview_bytes)
    return 0;
  return static_cast<uint32_t>(info.st_size);
}

}  // namespace

OfflinePreviewFiles::OfflinePreviewFiles(std::string directory)
    : directory_(std::move(directory)), temporary_(directory_ + "/" + staging_name) {}

OfflinePreviewFiles::~OfflinePreviewFiles() { this->cancel(); }

std::string OfflinePreviewFiles::path_(const OfflinePhoto &photo) const {
  if (photo.id.back() != '\0' || !is_immich_id({photo.id.data(), photo.id.size() - 1}))
    return {};
  char revision[17];
  std::snprintf(revision, sizeof(revision), "%016" PRIx64, photo.revision);
  return this->directory_ + "/" + std::string(photo.id.data(), 2) + "/" + photo.id.data() + "-" + revision + ".IMG";
}

uint32_t OfflinePreviewFiles::size(const OfflinePhoto &photo) const {
  return file_size(this->path_(photo));
}

bool OfflinePreviewFiles::discard(const OfflinePhoto &photo) {
  const auto path = this->path_(photo);
  return !path.empty() && (::unlink(path.c_str()) == 0 || errno == ENOENT);
}

size_t OfflinePreviewFiles::read(const OfflinePhoto &photo, std::span<uint8_t> output) const {
  const auto path = this->path_(photo);
  const auto length = file_size(path);
  if (!length || (photo.bytes && photo.bytes != length) || length > output.size())
    return 0;
  auto *file = std::fopen(path.c_str(), "rb");
  if (!file)
    return 0;
  const auto received = std::fread(output.data(), 1, length, file);
  return std::fclose(file) == 0 && received == length ? received : 0;
}

bool OfflinePreviewFiles::begin(const OfflinePhoto &photo, uint32_t byte_limit) {
  if (this->writing_ || byte_limit == 0)
    return false;
  this->destination_ = this->path_(photo);
  if (this->destination_.empty())
    return false;

  // An existing file belongs to a snapshot. Keep it intact while a newer
  // revision or a different preview is being downloaded.
  struct stat info{};
  if (stat(this->destination_.c_str(), &info) == 0 || errno != ENOENT)
    return false;

  // path_ validated the two hex digits. The worker owns these directories
  // for the lifetime of the mount, even when it prunes individual files.
  uint8_t index{};
  std::from_chars(photo.id.data(), photo.id.data() + 2, index, 16);
  if (!this->ready_buckets_[index]) {
    const auto bucket = this->directory_ + "/" + std::string(photo.id.data(), 2);
    if (mkdir(bucket.c_str(), 0700) != 0 &&
        (stat(bucket.c_str(), &info) != 0 || !S_ISDIR(info.st_mode)))
      return false;
    this->ready_buckets_.set(index);
  }

  this->writing_ = std::fopen(this->temporary_.c_str(), "wb");
  this->limit_ = std::min(OfflineCatalog::max_preview_bytes, byte_limit);
  this->written_ = 0;
  this->write_failed_ = false;
  return this->writing_ != nullptr;
}

bool OfflinePreviewFiles::write(std::span<const uint8_t> data) {
  if (!this->writing_ || this->write_failed_)
    return false;
  this->write_failed_ = data.size() > this->limit_ - this->written_ ||
                        std::fwrite(data.data(), 1, data.size(), this->writing_) != data.size();
  if (this->write_failed_)
    return false;
  this->written_ += data.size();
  return true;
}

uint32_t OfflinePreviewFiles::finish() {
  if (!this->writing_)
    return 0;
  const bool synced = !this->write_failed_ && this->written_ && std::fflush(this->writing_) == 0 &&
                      fsync(fileno(this->writing_)) == 0;
  const bool closed = std::fclose(this->writing_) == 0;
  this->writing_ = nullptr;
  if (synced && closed) {
    if (std::rename(this->temporary_.c_str(), this->destination_.c_str()) == 0)
      return this->written_;
    this->ready_buckets_.reset();
  }
  std::remove(this->temporary_.c_str());
  return 0;
}

void OfflinePreviewFiles::cancel() {
  if (!this->writing_)
    return;
  std::fclose(this->writing_);
  this->writing_ = nullptr;
  std::remove(this->temporary_.c_str());
}

}  // namespace espframe::native
