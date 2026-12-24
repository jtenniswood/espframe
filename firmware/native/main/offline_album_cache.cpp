#include "offline_album_cache.h"
#include "offline_access.h"
#include "offline_cache_maintenance.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_vfs_fat.h"

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <memory>
#include <sys/stat.h>
#include <utility>

namespace espframe::native {
namespace {

constexpr char tag[] = "offline-album";
constexpr char root[] = "/sdcard/ESPFRAME";
constexpr uint64_t mib = 1024 * 1024;
constexpr uint64_t free_reserve = 32 * mib;
constexpr uint64_t max_refresh_workspace = 64 * mib;
constexpr uint32_t recent_limit = 128;
constexpr auto mount_retry = std::chrono::seconds{15};
constexpr auto card_check_interval = std::chrono::seconds{30};
constexpr auto awake_sync_gap = std::chrono::milliseconds{250};

bool make_directory(const std::string &path) {
  if (mkdir(path.c_str(), 0700) == 0)
    return true;
  struct stat info{};
  return errno == EEXIST && stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

std::string scope_path(const OfflineScope &value) {
  std::string path(root);
  path += '/';
  constexpr char digits[] = "0123456789abcdef";
  for (const auto byte : value) {
    path += digits[byte >> 4];
    path += digits[byte & 0xf];
  }
  return path;
}

}  // namespace

void OfflineAlbumCache::configure(const PhotoSource &source, const PhotoFilters &filters, const CaptureDateSettings &dates,
                                  std::string_view url, std::string_view key, uint32_t reset_epoch,
                                  uint32_t access_epoch) {
  if (url.empty() || key.empty()) {
    this->disable();
    return;
  }
  std::string selector;
  if (source.mode == PhotoSourceMode::Memories) {
    selector = "memories:" + std::to_string(source.memory_window) + ":" + std::to_string(source.memory_fallback);
  } else {
    const auto request = make_offline_source_search(16, source, filters, ImmichSearchApi::Structured, 1, {});
    if (request.path.empty()) {
      this->disable();
      return;
    }
    selector = source.mode == PhotoSourceMode::Album ? source.album_id : request.body;
  }
  OfflineScope scope{};
  if (!make_offline_scope(url, key, selector, reset_epoch, access_epoch, scope)) {
    this->disable();
    return;
  }
  if (this->configured_ && scope == this->scope_) {
    this->dates_ = dates;
    return;
  }

  this->disable();
  this->scope_ = scope;
  this->source_ = source;
  this->filters_ = filters;
  this->dates_ = dates;
  this->configured_ = true;
  offline_photo_source_selected = true;
  this->url_ = url;
  this->key_ = key;
}

void OfflineAlbumCache::disable() {
  this->close_();
  this->configured_ = false;
  offline_photo_source_selected = false;
  offline_photo_command = OfflinePhotoCommand::None;
  this->url_.clear();
  this->key_.clear();
  this->retry_mount_at_ = {};
  this->scheduler_ = {};
  this->next_photo_ = 0;
}

bool OfflineAlbumCache::take_key_revocation() { return std::exchange(this->key_revoked_, false); }

OfflineAlbumCache::CatalogueChange OfflineAlbumCache::take_catalogue_change() {
  return std::exchange(this->catalogue_change_, CatalogueChange::None);
}

bool OfflineAlbumCache::check_card_(OfflineSyncScheduler::Moment now) {
  if (this->card_.status() == ESP_OK) {
    this->next_card_check_at_ = now + card_check_interval;
    return true;
  }
  this->card_lost_(now);
  return false;
}

void OfflineAlbumCache::card_lost_(OfflineSyncScheduler::Moment now) {
  ESP_LOGW(tag, "Offline photo card unavailable; will retry mount");
  // The next card has its own completed slot and pending request.
  this->scheduler_ = {};
  offline_photo_command = OfflinePhotoCommand::None;
  this->next_photo_ = 0;
  this->close_();
  offline_card.invalidate();
  this->retry_mount_at_ = now + mount_retry;
}

bool OfflineAlbumCache::mount_(const OfflineCachePreferences &preferences) {
  if (this->card_.mount() != ESP_OK)
    return false;
  const auto path = scope_path(this->scope_);
  if (!make_directory(root) || !make_directory(path) || !make_directory(path + "/RECENT")) {
    this->card_.unmount();
    return false;
  }
  this->catalog_.emplace(path);
  this->catalog_->open(this->scope_);
  this->recent_.emplace(path + "/RECENT");
  this->recent_->open(this->scope_);
  this->files_.emplace(path);
  this->sync_.emplace(*this->catalog_, *this->files_, this->interrupted_, this->observer_);
  if (const auto minute = this->catalog_->completed_minute(); minute != 0) {
    this->scheduler_.restore_completed_slot(OfflineSyncSlot{std::chrono::minutes{minute}});
    offline_photo_last_sync_minute = this->catalog_->count() ? minute : 0;
  }
  const auto pending = pending_sync(path);
  this->resume_pending_ = pending != PendingSync::None;
  offline_resuming = this->resume_pending_;
  if (this->resume_pending_)
    this->scheduler_.request_manual(pending == PendingSync::ScreenOff);
  else if (!this->catalog_->has_snapshot() && preferences.schedule.frequency != OfflineSyncFrequency::Manual)
    this->scheduler_.request_manual();
  this->cleanup_pending_ = true;
  this->retry_cleanup_at_ = {};
  this->retry_space_reclaim_at_ = {};
  this->retry_inactive_reclaim_at_ = {};
  this->next_space_check_at_ = {};
  this->next_card_check_at_ = std::chrono::steady_clock::now() + card_check_interval;
  const auto previous = offline_card.report();
  if (!previous.busy && !previous.info.readable())
    offline_card.request(CardAction::Probe);
  offline_photo_card_mounted = true;
  this->publish_cache_status_();
  ESP_LOGI(tag, "Card ready with %" PRIu32 " cached photos", this->catalog_->count());
  return true;
}

esp_err_t OfflineAlbumCache::close_() {
  if (this->catalog_)
    this->catalogue_change_ = CatalogueChange::Withdrawn;
  if (this->sync_)
    this->sync_->abort();
  this->sync_.reset();
  this->files_.reset();
  this->catalog_.reset();
  this->recent_.reset();
  const auto unmounted = this->card_.unmount();
  this->syncing_ = false;
  this->repairs_ = {};
  this->next_repair_at_ = {};
  this->cleanup_pending_ = false;
  this->clear_pending_ = false;
  this->resume_pending_ = false;
  offline_resuming = false;
  offline_waiting_screen = false;
  offline_average_bytes = 0;
  offline_photo_sync_running = false;
  offline_photo_card_mounted = false;
  offline_photo_cached_count = 0;
  offline_photo_cached_mib = 0;
  this->publish_sync_status_();
  offline_photo_card_total_mib = 0;
  offline_photo_card_free_mib = 0;
  offline_photo_last_sync_minute = 0;
  return unmounted;
}

bool OfflineAlbumCache::service_card(bool allowed) {
  const auto action = offline_card.pending();
  if (action == CardAction::None || this->interrupted_)
    return false;
  CardInfo info;
  info.state = CardState::Error;
  if (allowed && action == CardAction::Format) {
    const auto expected = offline_card.report().info.identity;
    offline_photo_command = OfflinePhotoCommand::None;
    this->scheduler_ = {};
    this->next_photo_ = 0;
    this->retry_mount_at_ = {};
    if (this->close_() == ESP_OK)
      info = this->card_.inspect(action, expected);
  } else if (allowed) {
    info = this->card_.inspect(action);
    if (info.readable())
      this->retry_mount_at_ = {};
  }
  offline_card.finish(std::move(info), esp_random());
  return true;
}

std::optional<uint64_t> OfflineAlbumCache::read_space_(OfflineSyncScheduler::Moment now) {
  uint64_t total{}, free{};
  if (esp_vfs_fat_info(SdCard::mount_path, &total, &free) != ESP_OK) {
    this->card_lost_(now);
    return std::nullopt;
  }
  offline_photo_card_total_mib = total / (1024 * 1024);
  offline_photo_card_free_mib = free / (1024 * 1024);
  this->next_space_check_at_ = now + card_check_interval;
  return free;
}

void OfflineAlbumCache::cleanup_(OfflineSyncScheduler::Moment now, bool reclaim_backups) {
  constexpr size_t bitmap_size = 512 * 1024;
  std::unique_ptr<uint8_t, decltype(&heap_caps_free)> bitmap(
      static_cast<uint8_t *>(heap_caps_malloc(bitmap_size, MALLOC_CAP_SPIRAM)), heap_caps_free);
  if (bitmap) {
    const auto mode = reclaim_backups ? OfflineCleanupMode::ReclaimBackups : OfflineCleanupMode::PreserveBackups;
    const auto cleanup = prune_offline_previews(scope_path(this->scope_), *this->catalog_,
                                               {bitmap.get(), bitmap_size}, this->interrupted_, &*this->recent_, mode);
    this->cleanup_pending_ = !cleanup.complete;
    if (cleanup.removed) {
      this->next_space_check_at_ = {};
      ESP_LOGI(tag, "Removed %" PRIu32 " unused previews (%" PRIu64 " bytes)", cleanup.removed, cleanup.reclaimed_bytes);
    }
  }
  this->retry_cleanup_at_ = now + std::chrono::seconds{30};
}

bool OfflineAlbumCache::service(std::optional<OfflineSyncSlot> local, bool connected, bool screen_off, bool background,
                                std::span<uint8_t> scratch, const OfflineCachePreferences &preferences) {
  if (!this->configured_ || this->interrupted_)
    return false;
  const auto now = std::chrono::steady_clock::now();
  if (!this->catalog_) {
    // Allow a cold offline start, but don't delay a live slide to retry
    // a missing card. The idle worker handles subsequent attempts.
    if (now < this->retry_mount_at_ || (!background && this->retry_mount_at_ != OfflineSyncScheduler::Moment{}))
      return false;
    if (!this->mount_(preferences)) {
      this->retry_mount_at_ = now + mount_retry;
      return false;
    }
  }
  if (now >= this->next_card_check_at_ && !this->check_card_(now))
    return false;
  using Finish = OfflineSyncScheduler::Result;
  const auto command = offline_photo_command.exchange(OfflinePhotoCommand::None);
  if (command == OfflinePhotoCommand::Cancel || command == OfflinePhotoCommand::Clear) {
    set_pending_sync(this->catalog_->directory(), PendingSync::None);
    this->resume_pending_ = false;
    offline_resuming = false;
    this->cleanup_pending_ = true;
  }
  switch (command) {
    case OfflinePhotoCommand::ScreenOff:
      this->scheduler_.request_manual(true);
      set_pending_sync(this->catalog_->directory(), PendingSync::ScreenOff);
      break;
    case OfflinePhotoCommand::Sync:
      this->scheduler_.request_manual();
      set_pending_sync(this->catalog_->directory(), PendingSync::Immediate);
      break;
    case OfflinePhotoCommand::Cancel:
      if (this->syncing_) {
        this->sync_->abort();
        this->syncing_ = false;
        this->cleanup_pending_ = true;
        this->retry_cleanup_at_ = now;
        offline_photo_sync_running = false;
      }
      this->scheduler_.cancel(now);
      break;
    case OfflinePhotoCommand::Clear: {
      this->repairs_ = {};
      this->sync_->abort();
      this->scheduler_.cancel(now);
      this->syncing_ = false;
      offline_photo_sync_running = false;
      const auto slot = local ? offline_sync_slot(*local, preferences.schedule) : std::nullopt;
      const auto minute = slot ? static_cast<uint32_t>(slot->time_since_epoch().count()) : 0;
      const bool recent_cleared = this->recent_->begin(this->scope_) && this->recent_->publish(minute);
      if (recent_cleared)
        this->catalogue_change_ = CatalogueChange::Withdrawn;
      if (recent_cleared && this->catalog_->begin(this->scope_) && this->catalog_->publish(minute)) {
        this->scheduler_.restore_completed_slot(slot);
        this->clear_pending_ = !(this->catalog_->remove_backup() && this->recent_->remove_backup());
        this->cleanup_pending_ = true;
        this->retry_cleanup_at_ = now;
        offline_photo_cached_count = 0;
        offline_photo_cached_mib = 0;
        offline_photo_last_sync_minute = 0;
      }
      break;
    }
    case OfflinePhotoCommand::None:
      break;
  }
  offline_waiting_screen = this->scheduler_.waiting_for_screen() && !screen_off;
  if (offline_waiting_screen && this->syncing_)
    return false;
  if (this->clear_pending_) {
    if (now < this->retry_cleanup_at_)
      return false;
    this->clear_pending_ = !(this->catalog_->remove_backup() && this->recent_->remove_backup());
    if (this->clear_pending_) {
      this->retry_cleanup_at_ = now + std::chrono::seconds{30};
      return false;
    }
  }
  const bool can_cleanup = background && !this->resume_pending_ && !this->syncing_ && this->cleanup_pending_ && now >= this->retry_cleanup_at_;
  if (can_cleanup && (screen_off || this->count() == 0)) {
    this->cleanup_(now);
    return false;
  }
  std::optional<uint64_t> free;
  if (background && !this->syncing_ && now >= this->next_space_check_at_) {
    free = this->read_space_(now);
    if (!free)
      return false;
  }
  if (!background || !connected || scratch.empty())
    return false;
  if (this->syncing_ && !screen_off && now < this->next_awake_step_at_)
    return false;
  if (!this->syncing_ && this->scheduler_.state(preferences.schedule, local, now, connected, screen_off) !=
                             OfflineSyncScheduler::State::Ready) {
    this->repair_(now, scratch, free);
    return false;
  }
  if (!free)
    free = this->read_space_(now);
  if (!free)
    return false;
  const auto card_bytes = static_cast<uint64_t>(offline_photo_card_total_mib.load()) * mib;
  const auto workspace = std::min(max_refresh_workspace, card_bytes / 16);
  const auto fill_reserve = free_reserve + workspace;
  const auto reserve = this->catalog_->count() ? free_reserve : fill_reserve;
  if (!this->syncing_) {
    if (!this->resume_pending_ && *free < fill_reserve && this->catalog_->count() && now >= this->retry_space_reclaim_at_) {
      this->retry_space_reclaim_at_ = now + card_check_interval;
      this->cleanup_(now, true);
      free = this->read_space_(now);
      if (!free)
        return false;
    }
    // A full cache can leave some bytes above the reserve, but too little
    // for the first preview of a new scope. Try inactive caches in that
    // case as well. Sync can still use smaller previews if none are found.
    const auto reclaim_below = this->catalog_->count()
                                   ? reserve : reserve + OfflineCatalog::max_preview_bytes + OfflineCatalog::snapshot_bytes(1);
    if (*free <= reclaim_below && now >= this->retry_inactive_reclaim_at_ && !this->interrupted_) {
      const auto reclaimed = reclaim_inactive_offline_previews(root, this->scope_, this->interrupted_);
      if (reclaimed.removed)
        ESP_LOGI(tag, "Removed %" PRIu32 " previews from an inactive cache", reclaimed.removed);
      if (this->interrupted_)
        return false;
      if (!reclaimed.removed)
        this->retry_inactive_reclaim_at_ = now + card_check_interval;
      free = this->read_space_(now);
      if (!free || (reclaimed.removed && *free <= reclaim_below))
        return false;
    }
    if (this->interrupted_ || !this->scheduler_.start(preferences.schedule, local, now, connected, screen_off))
      return false;
    if ((!this->resume_pending_ && *free <= reserve) || this->interrupted_) {
      this->scheduler_.finish(Finish::Retry, now);
      return false;
    }
    const auto available_for_growth = *free > fill_reserve ? *free - fill_reserve : 0;
    // Finished downloads already occupy disk space. Re-enumerate the live
    // selection and reuse exact ID/revision matches before pruning orphans.
    const auto limit = this->resume_pending_ ? preferences.byte_limit() :
        std::min(preferences.byte_limit(), available_for_growth + this->catalog_->bytes());
    std::optional<std::chrono::sys_days> today;
    if (local)
      today = std::chrono::sys_days{std::chrono::floor<std::chrono::days>(*local).time_since_epoch()};
    const auto dates = this->source_.mode == PhotoSourceMode::Memories ? CaptureDateRange{} :
                                                                       this->dates_.resolve(today);
    if (!dates || !this->sync_->start(this->scope_, this->source_, this->url_, this->key_, limit, this->filters_,
                                      *dates, this->source_.mode == PhotoSourceMode::Memories ? today : std::nullopt)) {
      this->scheduler_.finish(Finish::Retry, now);
      return false;
    }
    set_pending_sync(this->catalog_->directory(), this->scheduler_.waiting_for_screen()
        ? PendingSync::ScreenOff : PendingSync::Immediate);
    this->sync_started_ = now;
    this->syncing_ = true;
    this->publish_sync_status_();
    offline_photo_sync_running = true;
  }

  using Step = OfflineAlbumSync::Result;
  const auto completed_minute = local ? static_cast<uint32_t>(local->time_since_epoch().count()) : 0;
  const auto writable = *free > reserve ? *free - reserve : 0;
  const auto result = this->sync_->step(scratch, completed_minute, writable);
  this->next_awake_step_at_ = std::chrono::steady_clock::now() + awake_sync_gap;
  this->publish_sync_status_();
  if (result == Step::Progress || result == Step::Paused)
    return result == Step::Progress && screen_off && !this->interrupted_;
  this->syncing_ = false;
  offline_photo_sync_running = false;
  this->cleanup_pending_ = true;
  if (result == Step::Complete || result == Step::Limited) {
    set_pending_sync(this->catalog_->directory(), PendingSync::None);
    this->resume_pending_ = false;
    offline_resuming = false;
    this->repairs_ = {};
    this->scheduler_.finish(Finish::Completed, now);
    offline_photo_last_sync_minute = this->catalog_->completed_minute();
    // Rebuild the recent list from live playback once a full or rolling
    // refresh has established the current offline selection.
    if ((result == Step::Complete || this->sync_->rolling_refresh()) && this->recent_->count() &&
        this->recent_->begin(this->scope_))
      this->recent_->publish();
    if (this->catalogue_change_ != CatalogueChange::Withdrawn)
      this->catalogue_change_ = this->recent_->count() ? CatalogueChange::RefreshedWithRecent : CatalogueChange::Refreshed;
    this->publish_cache_status_();
    ESP_LOGI(tag, "Album synced: %" PRIu32 " photos, %" PRIu32 " downloaded, %" PRIu32 " skipped",
             this->catalog_->count(), this->sync_->downloaded(), this->sync_->skipped());
  } else if (result == Step::CardError) {
    this->card_lost_(now);
  } else {
    // A retry may fail before listing the first page. Keep completed
    // downloads from the previous attempt out of orphan cleanup.
    this->resume_pending_ = result == Step::Retry && (this->resume_pending_ || this->sync_->photos() > 0);
    offline_resuming = this->resume_pending_;
    this->key_revoked_ = result == Step::KeyRevoked;
    this->scheduler_.finish(Finish::Retry, now);
    ESP_LOGW(tag, "Album sync stopped (%d)", static_cast<int>(result));
  }
  return false;
}

void OfflineAlbumCache::repair_(OfflineSyncScheduler::Moment now, std::span<uint8_t> scratch,
                                std::optional<uint64_t> free) {
  if (now < this->next_repair_at_)
    return;
  auto entry = std::ranges::find_if(this->repairs_, [now](const Repair &work) {
    return work.id[0] && now >= work.retry_at;
  });
  if (entry == this->repairs_.end())
    return;
  if (!free)
    free = this->read_space_(now);
  if (!free)
    return;
  const auto writable = *free > free_reserve ? *free - free_reserve : 0;
  if (!writable || writable < entry->bytes) {
    entry->retry_at = now + card_check_interval;
    return;
  }
  this->next_repair_at_ = now + std::chrono::seconds{1};
  const OfflinePhoto photo{.id = entry->id, .revision = entry->revision, .bytes = entry->bytes};
  using Result = OfflineAlbumSync::Result;
  const auto result = this->sync_->repair(photo, this->url_, this->key_.c_str(), scratch, writable);
  if (result == Result::Complete) {
    *entry = {};
  } else if (result == Result::Limited) {
    // The replacement has changed size. Refresh the catalogue so existing
    // readers only see a file with matching metadata.
    entry->retry_at = now + std::chrono::minutes{5};
    this->scheduler_.request_manual();
  } else if (result == Result::CardError) {
    this->card_lost_(now);
  } else if (result != Result::Paused) {
    this->key_revoked_ = result == Result::KeyRevoked;
    entry->retry_at = now + std::chrono::minutes{5};
  }
}

bool OfflineAlbumCache::repair_pending_(const OfflinePhoto &photo) const {
  return std::ranges::any_of(this->repairs_, [&](const Repair &work) {
    return work.id == photo.id && work.revision == photo.revision;
  });
}

void OfflineAlbumCache::report_bad_preview(const OfflinePhoto &photo) {
  if (!this->files_ || !photo.id[0] || this->repair_pending_(photo))
    return;
  auto entry = std::ranges::find_if(this->repairs_, [](const Repair &work) { return !work.id[0]; });
  if (entry != this->repairs_.end() && this->files_->discard(photo))
    *entry = {photo.id, photo.revision, photo.bytes};
}

uint32_t OfflineAlbumCache::count() const {
  return (this->catalog_ ? this->catalog_->count() : 0) + (this->recent_ ? this->recent_->count() : 0);
}

void OfflineAlbumCache::publish_cache_status_() const {
  offline_photo_cached_count = this->count();
  offline_average_bytes = this->count() ? (this->catalog_->bytes() + this->recent_->bytes()) / this->count() : 0;
  offline_photo_cached_mib = (this->catalog_->bytes() + this->recent_->bytes()) / (1024 * 1024);
}

void OfflineAlbumCache::publish_sync_status_() const {
  const auto estimate = this->sync_ ? this->sync_->estimate() : OfflineAlbumSync::Estimate{};
  offline_photo_estimated_count = estimate.photos;
  offline_photo_estimated_download_kib = (estimate.download_bytes + 1023) / 1024;
  offline_photo_downloaded_count = this->sync_ ? this->sync_->downloaded() : 0;
  const auto skipped = this->sync_ ? this->sync_->skipped() : 0;
  offline_photo_skipped_count = skipped;
  const auto processed = this->sync_ ? this->sync_->photos() + skipped : 0;
  offline_photo_processed_count = processed;
  offline_eta_seconds = 0;
  if (this->syncing_ && this->sync_->photos())
    offline_average_bytes = this->sync_->bytes() / this->sync_->photos();
  if (this->syncing_ && processed >= 3 && estimate.photos > processed) {
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - this->sync_started_).count();
    offline_eta_seconds = elapsed * (estimate.photos - processed) / processed / 1000;
  }
}

bool OfflineAlbumCache::remember(OfflinePhoto photo, std::span<const uint8_t> data,
                                 const OfflineCachePreferences &preferences, std::optional<OfflineSyncSlot> local) {
  if (!this->recent_ || !this->files_ || this->interrupted_ || data.empty() ||
      data.size() > OfflineCatalog::max_preview_bytes)
    return false;
  if (!photo.revision) {
    photo.revision = 14695981039346656037ull;
    for (const auto byte : data)
      photo.revision = (photo.revision ^ byte) * 1099511628211ull;
  }
  photo.bytes = data.size();
  const auto existing = this->files_->size(photo);
  if (existing && existing != photo.bytes)
    return false;
  const auto count = this->recent_->count();
  if (existing) {
    for (uint32_t index = 0; index < count; ++index) {
      const auto current = this->recent_->photo(index);
      if (current && current->id == photo.id && current->revision == photo.revision)
        return true;
    }
  }
  if (this->catalog_->bytes() + this->recent_->bytes() + data.size() > preferences.byte_limit())
    return false;
  if (!existing) {
    const auto free = this->read_space_(std::chrono::steady_clock::now());
    if (!free || *free < free_reserve + data.size())
      return false;
    if (!this->files_->begin(photo, photo.bytes))
      return false;
    while (!data.empty() && !this->interrupted_) {
      const auto chunk = data.first(std::min<size_t>(4096, data.size()));
      if (!this->files_->write(chunk))
        break;
      data = data.subspan(chunk.size());
    }
    if (!data.empty() || this->interrupted_) {
      this->files_->cancel();
      return false;
    }
    if (this->files_->finish() != photo.bytes)
      return false;
  }
  if (!this->recent_->begin(this->scope_))
    return false;
  const auto start = count >= recent_limit ? count - recent_limit + 1 : 0;
  for (auto index = start; index < count && !this->interrupted_; ++index) {
    const auto previous = this->recent_->photo(index);
    if (previous && previous->id != photo.id && !this->recent_->append(*previous)) {
      this->recent_->cancel();
      return false;
    }
  }
  if (this->interrupted_ || !this->recent_->append(photo)) {
    this->recent_->cancel();
    return false;
  }
  const auto minute = local ? static_cast<uint32_t>(local->time_since_epoch().count()) : this->recent_->completed_minute();
  const bool published = this->recent_->publish(minute);
  this->cleanup_pending_ |= count >= recent_limit - 1;
  this->publish_cache_status_();
  return published;
}

std::optional<CaptureDateRange> OfflineAlbumCache::playback_dates(std::optional<std::chrono::sys_days> today) const {
  if (this->source_.mode == PhotoSourceMode::Memories)
    return CaptureDateRange{};
  const uint32_t synced = this->catalog_ && this->catalog_->count() ? this->catalog_->completed_minute() : 0;
  const uint32_t recent = this->recent_ && this->recent_->count() ? this->recent_->completed_minute() : 0;
  return resolve_offline_dates(this->dates_, today, std::max(synced, recent));
}

std::optional<OfflinePhoto> OfflineAlbumCache::at_(uint32_t index) {
  const auto synced = this->catalog_->count();
  if (index < synced)
    return this->catalog_->photo(index);
  auto photo = this->recent_->photo(index - synced);
  if (photo)
    photo->recent = true;
  return photo;
}

std::optional<OfflinePhoto> OfflineAlbumCache::next(PhotoOrientation orientation, CaptureDateRange dates) {
  const auto count = this->count();
  for (uint32_t i = 0; i < std::min<uint32_t>(count, 32); ++i) {
    const auto photo = this->at_(this->next_photo_++ % count);
    if (!photo) {
      if (!this->check_card_(std::chrono::steady_clock::now()))
        return {};
      continue;
    }
    if (!this->repair_pending_(*photo) && dates.includes(photo->metadata.capture_day) &&
        (photo->orientation == PhotoOrientation::Any || orientation == PhotoOrientation::Any ||
         photo->orientation == orientation))
      return photo;
  }
  return {};
}

std::optional<OfflinePhoto> OfflineAlbumCache::companion(const OfflinePhoto &primary, int pairing_days,
                                                         CaptureDateRange dates) {
  const auto count = this->count();
  if (count < 2 || !this->next_photo_ || primary.orientation == PhotoOrientation::Landscape)
    return {};
  const auto start = (this->next_photo_ - 1) % count;

  // Album pages tend to contain photos near one another in capture order.
  // Bound the search so damaged entries and sparse dates cannot stall swipes.
  const ImmichPhoto portrait{.id = primary.id, .metadata = primary.metadata, .portrait = true,
                            .orientation_known = true};
  for (uint32_t offset = 1; offset <= std::min<uint32_t>(count - 1, 32); ++offset) {
    for (const auto index : {(start + count - offset) % count, (start + offset) % count}) {
      const auto candidate = this->at_(index);
      if (!candidate) {
        if (!this->check_card_(std::chrono::steady_clock::now()))
          return {};
        continue;
      }
      if (candidate->orientation != PhotoOrientation::Portrait || !dates.includes(candidate->metadata.capture_day) ||
          this->repair_pending_(*candidate))
        continue;
      const ImmichPhoto other{.id = candidate->id, .metadata = candidate->metadata, .portrait = true,
                              .orientation_known = true};
      if (is_portrait_companion(portrait, other, pairing_days))
        return candidate;
    }
    if (this->interrupted_)
      return {};
  }
  return {};
}

size_t OfflineAlbumCache::read(const OfflinePhoto &photo, std::span<uint8_t> output) {
  if (!this->files_ || this->repair_pending_(photo))
    return 0;
  const auto length = this->files_->read(photo, output);
  if (!length && this->check_card_(std::chrono::steady_clock::now()) && photo.bytes && photo.bytes <= output.size() &&
      this->files_->size(photo) != photo.bytes)
    this->report_bad_preview(photo);
  return length;
}

}  // namespace espframe::native
