#pragma once

#include "offline_catalog.h"

#include <bitset>
#include <span>

namespace espframe::native {

// The cache owns its directory and is used on one worker. A transfer writes
// one temporary file, which is only published after the entire preview arrives.
class OfflinePreviewFiles {
 public:
  static constexpr char staging_name[] = "STAGING.TMP";

  explicit OfflinePreviewFiles(std::string directory);
  ~OfflinePreviewFiles();
  OfflinePreviewFiles(const OfflinePreviewFiles &) = delete;
  OfflinePreviewFiles &operator=(const OfflinePreviewFiles &) = delete;

  uint32_t size(const OfflinePhoto &photo) const;
  bool discard(const OfflinePhoto &photo);
  size_t read(const OfflinePhoto &photo, std::span<uint8_t> output) const;

  bool begin(const OfflinePhoto &photo, uint32_t byte_limit = OfflineCatalog::max_preview_bytes);
  bool write(std::span<const uint8_t> data);
  uint32_t finish();
  void cancel();

 private:
  std::string path_(const OfflinePhoto &photo) const;

  std::string directory_;
  std::string temporary_;
  std::string destination_;
  std::bitset<256> ready_buckets_;
  std::FILE *writing_{};
  uint32_t limit_{};
  uint32_t written_{};
  bool write_failed_{};
};

}  // namespace espframe::native
