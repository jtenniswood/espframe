#pragma once

#include "offline_album_sync.h"
#include "offline_cache_preferences.h"
#include "sd_card.h"

namespace espframe::native {

enum class OfflinePhotoCommand : uint8_t { None, Sync, Cancel, Clear };
inline std::atomic<OfflinePhotoCommand> offline_photo_command{};
enum class OfflineCardFormat : uint8_t { Idle, Queued, Formatting, Complete, Failed };
inline std::atomic<OfflineCardFormat> offline_card_format{};

inline bool offline_card_format_busy(OfflineCardFormat state) {
  return state == OfflineCardFormat::Queued || state == OfflineCardFormat::Formatting;
}

inline bool request_offline_card_format() {
  auto state = offline_card_format.load();
  while (!offline_card_format_busy(state)) {
    if (offline_card_format.compare_exchange_weak(state, OfflineCardFormat::Queued))
      return true;
  }
  return false;
}
inline std::atomic<bool> offline_photo_source_selected{};
inline std::atomic<bool> offline_photo_card_mounted{};
inline std::atomic<bool> offline_photo_sync_running{};
inline std::atomic<bool> offline_photo_playing{};
inline std::atomic<uint32_t> offline_photo_last_sync_minute{};
inline std::atomic<uint32_t> offline_photo_cached_count{};
inline std::atomic<uint32_t> offline_photo_cached_mib{};
inline std::atomic<uint32_t> offline_photo_downloaded_count{};
inline std::atomic<uint32_t> offline_photo_skipped_count{};
inline std::atomic<uint32_t> offline_photo_processed_count{};
inline std::atomic<uint32_t> offline_photo_estimated_count{};
inline std::atomic<uint32_t> offline_photo_estimated_download_kib{};
inline std::atomic<uint32_t> offline_photo_card_total_mib{};
inline std::atomic<uint32_t> offline_photo_card_free_mib{};

// The slide worker owns card and file handles. The display task can
// interrupt a transfer through the load queue's shared atomic flag.
class OfflineAlbumCache {
 public:
  enum class CatalogueChange { None, Refreshed, RefreshedWithRecent, Withdrawn };

  explicit OfflineAlbumCache(const std::atomic<bool> &interrupted, OfflineSyncObserver observer = {})
      : interrupted_(interrupted), observer_(observer) {}

  void configure(const PhotoSource &source, const PhotoFilters &filters, const CaptureDateSettings &dates,
                 std::string_view url, std::string_view key, uint32_t reset_epoch, uint32_t access_epoch = 0);
  void disable();
  bool service_card_format(bool allowed);
  void service(std::optional<OfflineSyncSlot> local, bool connected, bool screen_off, bool background,
               std::span<uint8_t> scratch, const OfflineCachePreferences &preferences);
  std::optional<CaptureDateRange> playback_dates(std::optional<std::chrono::sys_days> today) const;
  std::optional<OfflinePhoto> next(PhotoOrientation orientation, CaptureDateRange dates);
  std::optional<OfflinePhoto> companion(const OfflinePhoto &primary, int pairing_days, CaptureDateRange dates);
  size_t read(const OfflinePhoto &photo, std::span<uint8_t> output);
  void report_bad_preview(const OfflinePhoto &photo);
  bool remember(OfflinePhoto photo, std::span<const uint8_t> data, const OfflineCachePreferences &preferences,
                std::optional<OfflineSyncSlot> local = {});
  uint32_t count() const;
  bool take_key_revocation();
  CatalogueChange take_catalogue_change();

 private:
  void publish_cache_status_() const;
  void publish_sync_status_() const;
  std::optional<uint64_t> read_space_(OfflineSyncScheduler::Moment now);
  std::optional<OfflinePhoto> at_(uint32_t index);
  struct Repair {
    AssetId id{};
    uint64_t revision{};
    uint32_t bytes{};
    OfflineSyncScheduler::Moment retry_at{};
  };
  bool repair_pending_(const OfflinePhoto &photo) const;
  void repair_(OfflineSyncScheduler::Moment now, std::span<uint8_t> scratch, std::optional<uint64_t> free);

  bool mount_(const OfflineCachePreferences &preferences);
  esp_err_t close_();
  void cleanup_(OfflineSyncScheduler::Moment now, bool reclaim_backups = false);
  bool check_card_(OfflineSyncScheduler::Moment now);
  void card_lost_(OfflineSyncScheduler::Moment now);

  const std::atomic<bool> &interrupted_;
  OfflineSyncObserver observer_;
  CatalogueChange catalogue_change_{};
  SdCard card_;
  std::optional<OfflineCatalog> catalog_;
  std::optional<OfflineCatalog> recent_;
  std::optional<OfflinePreviewFiles> files_;
  std::optional<OfflineAlbumSync> sync_;
  OfflineSyncScheduler scheduler_;
  std::array<Repair, 8> repairs_{};
  OfflineSyncScheduler::Moment next_repair_at_{};
  OfflineSyncScheduler::Moment next_awake_step_at_{};
  OfflineScope scope_{};
  PhotoSource source_;
  PhotoFilters filters_;
  CaptureDateSettings dates_;
  bool configured_{};
  std::string url_;
  std::string key_;
  uint32_t next_photo_{};
  bool syncing_{};
  bool key_revoked_{};
  bool cleanup_pending_{};
  bool clear_pending_{};
  OfflineSyncScheduler::Moment retry_cleanup_at_{};
  OfflineSyncScheduler::Moment retry_space_reclaim_at_{};
  OfflineSyncScheduler::Moment retry_inactive_reclaim_at_{};
  OfflineSyncScheduler::Moment retry_mount_at_{};
  OfflineSyncScheduler::Moment next_card_check_at_{};
  OfflineSyncScheduler::Moment next_space_check_at_{};
};

}  // namespace espframe::native
