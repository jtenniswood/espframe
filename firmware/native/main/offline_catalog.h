#pragma once

#include "photo_history.h"

#include <array>
#include <cstdio>
#include <optional>
#include <string>

namespace espframe::native {

struct OfflinePhoto {
  AssetId id{};
  PhotoMetadata metadata{};
  PhotoOrientation orientation{PhotoOrientation::Any};
  // The file name combines the asset ID and this content revision.
  uint64_t revision{};
  uint32_t bytes{};
  bool recent{};  // Runtime provenance; catalogue records do not store it.
};

using OfflineScope = std::array<uint8_t, 32>;

// Single worker owns the catalogue. A refresh writes the inactive file
// sequentially while the active file remains readable by ordinal.
class OfflineCatalog {
 public:
  static constexpr uint32_t max_photos = 200'000;
  static constexpr uint32_t max_preview_bytes = 2 * 1024 * 1024;
  static uint64_t snapshot_bytes(uint32_t count);

  explicit OfflineCatalog(std::string directory);
  ~OfflineCatalog();
  OfflineCatalog(const OfflineCatalog &) = delete;
  OfflineCatalog &operator=(const OfflineCatalog &) = delete;

  // Reopen after a card mount, and close before unmounting.
  void open(const OfflineScope &scope);
  void close();
  const std::string &directory() const { return this->directory_; }
  bool has_snapshot() const;
  uint32_t count() const;
  uint64_t bytes() const;
  uint32_t completed_minute() const;
  bool limited() const;
  // Validate the ownership header of each slot before replacing it. A
  // complete header is enough to recognize an interrupted first sync.
  bool files_match_scope(bool &found_header) const;
  std::optional<OfflinePhoto> photo(uint32_t index);

  // Visit both published generations so cleanup can preserve the previous
  // catalogue as a recovery point. An empty or interrupted first sync has
  // no published references. A failed visit must stop deletion.
  using Visitor = bool (*)(void *, const OfflinePhoto &);
  bool visit_references(void *context, Visitor visitor, bool include_backup = true);

  // Call only after the directory exists. Each appended preview must have
  // been synced to storage before the catalogue is published.
  bool begin(const OfflineScope &scope);
  bool append(const OfflinePhoto &photo);
  bool publish(uint32_t completed_minute = 0, bool limited = false);
  bool remove_backup();
  void cancel();

 private:
  struct Snapshot {
    OfflineScope scope{};
    uint32_t generation{};
    uint32_t count{};
    uint64_t bytes{};
    uint32_t completed_minute{};
    bool limited{};
  };

  std::string path_(int slot) const;
  static std::optional<Snapshot> inspect_(std::FILE *file);

  std::string directory_;
  OfflineScope scope_{};
  int active_slot_{-1};
  std::FILE *active_{};
  uint32_t next_record_{max_photos};  // Invalid until the first successful read.
  Snapshot published_{};
  std::FILE *writing_{};
  Snapshot pending_{};
  bool write_failed_{};
};

}  // namespace espframe::native
