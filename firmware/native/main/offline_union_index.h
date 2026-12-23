#pragma once

#include "offline_catalog.h"

#include <atomic>

namespace espframe::native {

// Exact IDs already visited while refreshing a union. Bucket heads and
// linked records live on the card, so RAM usage does not grow with the album.
class OfflineUnionIndex {
 public:
  static constexpr char staging_name[] = "UNION.TMP";
  static constexpr uint32_t bucket_count = 16'384;
  static constexpr uint32_t initial_bytes = bucket_count * sizeof(uint32_t);
  enum class Result { Added, Duplicate, Interrupted, Full, Error };

  explicit OfflineUnionIndex(const std::string &directory) : path_(directory + "/" + staging_name) {}
  ~OfflineUnionIndex();
  OfflineUnionIndex(const OfflineUnionIndex &) = delete;
  OfflineUnionIndex &operator=(const OfflineUnionIndex &) = delete;

  bool is_open() const { return this->file_ != nullptr; }
  Result begin(const std::atomic<bool> &interrupted);
  Result add(AssetId id, const std::atomic<bool> &interrupted);
  void close();

 private:
  struct Entry {
    AssetId id;
    uint32_t previous;
  };

  std::string path_;
  std::FILE *file_{};
  uint32_t end_{initial_bytes};
  uint32_t count_{};
};

}  // namespace espframe::native
