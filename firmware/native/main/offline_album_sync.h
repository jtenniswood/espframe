#pragma once

#include "immich_http.h"
#include "immich_memories.h"
#include "immich_selection.h"
#include "offline_catalog.h"
#include "offline_preview_files.h"
#include "offline_union_index.h"

#include <cstdlib>
#include <memory>

namespace espframe::native {

struct OfflineSyncObserver {
  void *context{};
  void (*started)(void *){};
  void (*appended)(void *, const OfflinePhoto &){};
};

// One call advances one request, one preview, or the catalogue commit.
// The worker can give playback priority between calls.
class OfflineAlbumSync {
 public:
  enum class Result { Progress, Paused, Complete, Limited, Retry, Unauthorized, KeyRevoked, CardError, Cancelled };

  OfflineAlbumSync(OfflineCatalog &catalog, OfflinePreviewFiles &files, const std::atomic<bool> &interrupted,
                   OfflineSyncObserver observer = {})
      : catalog_(catalog), files_(files), interrupted_(interrupted), http_(interrupted, "x-api-key", true),
        seen_(catalog.directory()), observer_(observer) {}

  bool start(const OfflineScope &scope, const PhotoSource &source, std::string url, std::string key,
             uint64_t byte_limit, PhotoFilters filters = {}, CaptureDateRange dates = {},
             std::optional<std::chrono::sys_days> memory_day = {});
  Result step(std::span<uint8_t> work, uint32_t completed_minute = 0,
              uint64_t writable = OfflineCatalog::max_preview_bytes);
  Result repair(OfflinePhoto photo, std::string_view url, const char *key, std::span<uint8_t> work, uint64_t writable);
  void abort();

  struct Estimate {
    uint32_t photos{};
    uint64_t download_bytes{};
  };

  Estimate estimate() const;
  uint32_t photos() const { return this->photos_; }
  uint32_t downloaded() const { return this->downloaded_; }
  uint32_t skipped() const { return this->skipped_; }
  uint64_t bytes() const { return this->bytes_; }
  bool rolling_refresh() const { return this->retaining_; }

 private:
  Result resolve_shared_albums_(std::span<uint8_t> work);
  Result check_api_(std::span<uint8_t> work);
  Result count_matches_(std::span<uint8_t> work);
  Result list_(std::span<uint8_t> work, uint64_t writable);
  Result restart_listing_();
  Result start_seen_(uint64_t writable);
  Result list_memories_(std::span<uint8_t> work, uint64_t writable);
  Result keep_previous_(std::span<uint8_t> work);
  Result fetch_preview_(OfflinePhoto &photo, std::string_view url, const char *key, std::span<uint8_t> work, uint32_t limit);
  Result next_preview_(std::span<uint8_t> work, uint64_t writable);
  Result preview_(const ImmichPhoto &asset, std::span<uint8_t> work, uint64_t writable);

  OfflineCatalog &catalog_;
  OfflinePreviewFiles &files_;
  const std::atomic<bool> &interrupted_;
  ImmichHttp http_;
  OfflineUnionIndex seen_;
  OfflineSyncObserver observer_;
  OfflineScope scope_{};
  PhotoSource source_;
  PhotoFilters filters_;
  CaptureDateRange dates_;
  std::optional<std::chrono::sys_days> memory_day_;
  std::unique_ptr<char, decltype(&std::free)> memory_json_{nullptr, &std::free};
  std::optional<ImmichMemoryReader> memory_reader_;
  uint32_t next_memory_date_{};
  bool memory_fallback_{};
  uint32_t rolling_target_{};
  uint32_t keep_index_{};
  uint32_t excluded_{};
  uint32_t rolling_add_limit_{};
  uint64_t rolling_byte_limit_{};
  std::vector<AssetId> rolling_added_;
  bool retaining_{};
  std::string url_;
  std::string key_;
  ImmichSearchApi api_{ImmichSearchApi::Unknown};
  PhotoSearchResult listing_;
  std::vector<ImmichFilterBranch> legacy_branches_;
  size_t legacy_branch_{};
  bool asset_seen_{};
  size_t next_asset_{};
  size_t page_size_{photo_search_batch};
  uint32_t pages_{};
  uint32_t photos_{};
  uint32_t downloaded_{};
  uint32_t skipped_{};
  uint64_t bytes_{};
  uint64_t byte_limit_{};
  uint32_t matching_photos_{};
  uint64_t downloaded_bytes_{};
  bool estimate_pending_{};
  bool shared_albums_pending_{};
  bool listing_started_{};
  bool running_{};
};

}  // namespace espframe::native
