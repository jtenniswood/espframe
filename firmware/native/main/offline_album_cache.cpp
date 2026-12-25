#include "offline_album_cache.h"
#include "offline_cache_maintenance.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "psa/crypto.h"

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <memory>
#include <sys/stat.h>

namespace espframe::native {
namespace {

constexpr char tag[] = "offline-album";
constexpr char root[] = "/sdcard/ESPFRAME";
constexpr uint64_t free_reserve = 32ull * 1024 * 1024;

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

bool derive_scope(const PhotoSource &album, std::string_view url, std::string_view key, uint32_t reset_epoch,
                  OfflineScope &scope) {
  psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
  if (psa_crypto_init() != PSA_SUCCESS || psa_hash_setup(&hash, PSA_ALG_SHA_256) != PSA_SUCCESS)
    return false;
  const auto field = [&](std::string_view part) {
    constexpr uint8_t separator = 0;
    return psa_hash_update(&hash, reinterpret_cast<const uint8_t *>(part.data()), part.size()) == PSA_SUCCESS &&
           psa_hash_update(&hash, &separator, 1) == PSA_SUCCESS;
  };
  size_t length = 0;
  const auto done = field(url) && field(key) && field(album.album_id) && field(std::to_string(reset_epoch)) &&
                    psa_hash_finish(&hash, scope.data(), scope.size(), &length) == PSA_SUCCESS;
  psa_hash_abort(&hash);
  return done && length == scope.size();
}

}  // namespace

void OfflineAlbumCache::configure(const PhotoSource &source, std::string_view url, std::string_view key,
                                  uint32_t reset_epoch) {
  if (source.mode == PhotoSourceMode::Album && source.album_id == this->album_.album_id &&
      url == this->url_ && key == this->key_ && reset_epoch == this->reset_epoch_)
    return;
  this->close_();
  offline_photo_album_selected = false;
  offline_photo_command = OfflinePhotoCommand::None;
  this->album_ = {};
  this->url_.clear();
  this->key_.clear();
  this->retry_mount_at_ = {};
  this->scheduler_ = {};
  this->next_photo_ = 0;
  if (source.mode != PhotoSourceMode::Album || !is_immich_id(source.album_id) || url.empty() || key.empty() ||
      !derive_scope(source, url, key, reset_epoch, this->scope_))
    return;
  this->album_ = source;
  offline_photo_album_selected = true;
  this->url_ = url;
  this->key_ = key;
  this->reset_epoch_ = reset_epoch;
}

bool OfflineAlbumCache::mount_(const OfflineCachePreferences &preferences) {
  if (this->card_.mount() != ESP_OK)
    return false;
  const auto path = scope_path(this->scope_);
  if (!make_directory(root) || !make_directory(path)) {
    this->card_.unmount();
    return false;
  }
  this->catalog_.emplace(path);
  this->catalog_->open(this->scope_);
  this->files_.emplace(path);
  this->sync_.emplace(*this->catalog_, *this->files_, this->interrupted_);
  if (const auto minute = this->catalog_->completed_minute(); minute != 0)
    this->scheduler_.restore_completed_slot(OfflineSyncSlot{std::chrono::minutes{minute}});
  if (!this->catalog_->has_snapshot() && preferences.schedule.frequency != OfflineSyncFrequency::Manual)
    this->scheduler_.request_manual();
  offline_photo_card_mounted = true;
  offline_photo_cached_count = this->catalog_->count();
  offline_photo_cached_mib = this->catalog_->bytes() / (1024 * 1024);
  ESP_LOGI(tag, "Card ready with %" PRIu32 " cached photos", this->catalog_->count());
  return true;
}

void OfflineAlbumCache::close_() {
  if (this->sync_)
    this->sync_->abort();
  this->sync_.reset();
  this->files_.reset();
  this->catalog_.reset();
  this->card_.unmount();
  this->syncing_ = false;
  this->cleanup_pending_ = false;
  this->clear_pending_ = false;
  offline_photo_sync_running = false;
  offline_photo_card_mounted = false;
  offline_photo_cached_count = 0;
  offline_photo_cached_mib = 0;
  offline_photo_downloaded_count = 0;
}

void OfflineAlbumCache::service(std::optional<OfflineSyncSlot> local, bool connected, bool screen_off,
                                std::span<uint8_t> scratch, const OfflineCachePreferences &preferences) {
  if (this->album_.mode != PhotoSourceMode::Album || this->interrupted_)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (!this->catalog_ && (now < this->retry_mount_at_ || !this->mount_(preferences))) {
    if (now >= this->retry_mount_at_)
      this->retry_mount_at_ = now + std::chrono::seconds{15};
    return;
  }
  using Finish = OfflineSyncScheduler::Result;
  switch (offline_photo_command.exchange(OfflinePhotoCommand::None)) {
    case OfflinePhotoCommand::Sync:
      this->scheduler_.request_manual();
      break;
    case OfflinePhotoCommand::Cancel:
      if (this->syncing_) {
        this->sync_->abort();
        this->syncing_ = false;
        offline_photo_sync_running = false;
      }
      this->scheduler_.cancel(now);
      break;
    case OfflinePhotoCommand::Clear: {
      this->sync_->abort();
      this->scheduler_.cancel(now);
      this->syncing_ = false;
      offline_photo_sync_running = false;
      const auto slot = local ? offline_sync_slot(*local, preferences.schedule) : std::nullopt;
      const auto minute = slot ? static_cast<uint32_t>(slot->time_since_epoch().count()) : 0;
      if (this->catalog_->begin(this->scope_) && this->catalog_->publish(minute)) {
        this->scheduler_.restore_completed_slot(slot);
        this->clear_pending_ = !this->catalog_->remove_backup();
        this->cleanup_pending_ = true;
        this->retry_cleanup_at_ = now;
        offline_photo_cached_count = 0;
        offline_photo_cached_mib = 0;
      }
      break;
    }
    case OfflinePhotoCommand::None:
      break;
  }
  if (this->clear_pending_) {
    if (now < this->retry_cleanup_at_)
      return;
    this->clear_pending_ = !this->catalog_->remove_backup();
    if (this->clear_pending_) {
      this->retry_cleanup_at_ = now + std::chrono::seconds{30};
      return;
    }
  }
  if (!scratch.empty() && (screen_off || this->catalog_->count() == 0) && !this->syncing_ && this->cleanup_pending_ && now >= this->retry_cleanup_at_) {
    constexpr size_t bitmap_size = 512 * 1024;
    std::unique_ptr<uint8_t, decltype(&heap_caps_free)> bitmap(
        static_cast<uint8_t *>(heap_caps_malloc(bitmap_size, MALLOC_CAP_SPIRAM)), heap_caps_free);
    if (bitmap) {
      const auto cleanup = prune_offline_previews(scope_path(this->scope_), *this->catalog_,
                                                  {bitmap.get(), bitmap_size}, this->interrupted_);
      this->cleanup_pending_ = !cleanup.complete;
      if (cleanup.removed)
        ESP_LOGI(tag, "Removed %" PRIu32 " unused previews (%" PRIu64 " bytes)", cleanup.removed, cleanup.reclaimed_bytes);
    }
    this->retry_cleanup_at_ = now + std::chrono::seconds{30};
    return;
  }
  if (!connected || scratch.empty())
    return;
  if (!this->syncing_) {
    if (!this->scheduler_.start(preferences.schedule, local, now, connected, screen_off))
      return;
    uint64_t total{}, free{};
    if (esp_vfs_fat_info(SdCard::mount_path, &total, &free) != ESP_OK || free <= free_reserve) {
      this->scheduler_.finish(Finish::Retry, now);
      return;
    }
    const auto limit = std::min(preferences.byte_limit(), free - free_reserve + this->catalog_->bytes());
    if (!this->sync_->start(this->scope_, this->album_, this->url_, this->key_, limit)) {
      this->scheduler_.finish(Finish::Retry, now);
      return;
    }
    this->syncing_ = true;
    offline_photo_downloaded_count = 0;
    offline_photo_sync_running = true;
  }

  using Step = OfflineAlbumSync::Result;
  const auto slot = this->scheduler_.running_slot();
  const auto completed_minute = slot ? static_cast<uint32_t>(slot->time_since_epoch().count()) : 0;
  uint64_t total{}, free{};
  const auto free_status = esp_vfs_fat_info(SdCard::mount_path, &total, &free);
  const auto writable = free_status == ESP_OK && free > free_reserve ? free - free_reserve : 0;
  const auto result = this->sync_->step(scratch, completed_minute, writable);
  offline_photo_downloaded_count = this->sync_->downloaded();
  if (result == Step::Progress || result == Step::Paused)
    return;
  this->syncing_ = false;
  offline_photo_sync_running = false;
  if (result == Step::Complete || result == Step::Limited) {
    this->scheduler_.finish(Finish::Completed, now);
    this->cleanup_pending_ = this->catalog_->has_snapshot();
    offline_photo_cached_count = this->catalog_->count();
    offline_photo_cached_mib = this->catalog_->bytes() / (1024 * 1024);
    ESP_LOGI(tag, "Album synced: %" PRIu32 " photos, %" PRIu32 " downloaded, %" PRIu32 " skipped",
             this->catalog_->count(), this->sync_->downloaded(), this->sync_->skipped());
  } else {
    this->scheduler_.finish(Finish::Retry, now);
    ESP_LOGW(tag, "Album sync stopped (%d)", static_cast<int>(result));
    if (result == Step::Unauthorized || result == Step::CardError) {
      this->close_();
      this->retry_mount_at_ = now + std::chrono::minutes{5};
    }
  }
}

std::optional<OfflinePhoto> OfflineAlbumCache::next(PhotoOrientation orientation, bool landscapes_only, CaptureDateRange dates) {
  const auto count = this->count();
  // A damaged or incompatible cache should give foreground work back to the
  // player promptly even during a long outage.
  for (uint32_t i = 0; i < std::min<uint32_t>(count, 32); ++i) {
    const auto photo = this->catalog_->photo(this->next_photo_++ % count);
    if (photo && dates.includes(photo->metadata.capture_day) && (!landscapes_only || photo->orientation == PhotoOrientation::Landscape) &&
        (photo->orientation == PhotoOrientation::Any || orientation == PhotoOrientation::Any ||
         photo->orientation == orientation))
      return photo;
  }
  return {};
}

size_t OfflineAlbumCache::read(const OfflinePhoto &photo, std::span<uint8_t> output) const {
  return this->files_ ? this->files_->read(photo, output) : 0;
}

}  // namespace espframe::native
