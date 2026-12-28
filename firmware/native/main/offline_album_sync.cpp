#include "offline_album_sync.h"

#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace espframe::native {
namespace {

using Result = OfflineAlbumSync::Result;
constexpr size_t min_page_size = 4;
constexpr uint32_t rolling_page_limit = 8;

Result request_failed(int status) {
  return status == 401 || status == 403 ? Result::Unauthorized : Result::Retry;
}

struct PreviewSink {
  OfflinePreviewFiles &files;
  std::array<uint8_t, 12> header{};
  size_t header_bytes{};
  bool write_failed{};

  static bool write(void *context, std::span<const uint8_t> chunk) {
    auto &sink = *static_cast<PreviewSink *>(context);
    const auto header_part = std::min(chunk.size(), sink.header.size() - sink.header_bytes);
    std::copy_n(chunk.begin(), header_part, sink.header.begin() + sink.header_bytes);
    sink.header_bytes += header_part;
    sink.write_failed = !sink.files.write(chunk);
    return !sink.write_failed;
  }

  bool photo() const {
    return (header_bytes >= 2 && header[0] == 0xff && header[1] == 0xd8) ||
           (header_bytes == header.size() && std::memcmp(header.data(), "RIFF", 4) == 0 &&
            std::memcmp(header.data() + 8, "WEBP", 4) == 0);
  }
};

}  // namespace

bool OfflineAlbumSync::start(const OfflineScope &scope, const PhotoSource &source, std::string url, std::string key,
                             uint64_t byte_limit, PhotoFilters filters, CaptureDateRange dates,
                             std::optional<std::chrono::sys_days> memory_day) {
  if (this->running_ || (source.mode == PhotoSourceMode::Album && !is_immich_id(source.album_id)) ||
      (source.mode == PhotoSourceMode::Memories && !memory_day) ||
      url.empty() || key.empty() || byte_limit == 0 || !this->catalog_.begin(scope))
    return false;
  this->scope_ = scope;
  this->source_ = source;
  this->filters_ = std::move(filters);
  this->dates_ = dates;
  this->memory_day_ = memory_day;
  this->next_memory_date_ = 0;
  this->memory_fallback_ = false;
  const auto cached_bytes = this->catalog_.bytes();
  const auto cached_photos = this->catalog_.count();
  const bool near_limit = cached_bytes >= byte_limit - byte_limit / 4 || cached_photos == OfflineCatalog::max_photos;
  this->rolling_target_ = source.mode == PhotoSourceMode::Library && this->catalog_.limited() && near_limit
                              ? cached_photos : 0;
  this->keep_index_ = 0;
  this->excluded_ = 0;
  this->retaining_ = false;
  this->rolling_added_.clear();
  this->rolling_add_limit_ = std::min<uint32_t>(
      std::max<uint32_t>(1, this->rolling_target_ / 10), rolling_page_limit * photo_search_batch);
  const auto average_preview = cached_bytes / std::max<uint32_t>(1, cached_photos);
  this->rolling_byte_limit_ = std::min(byte_limit, std::max(2 * average_preview, cached_bytes / 10));
  this->url_ = std::move(url);
  this->key_ = std::move(key);
  this->api_ = ImmichSearchApi::Unknown;
  this->legacy_branch_ = 0;
  this->asset_seen_ = false;
  this->listing_ = {};
  this->next_asset_ = 0;
  this->page_size_ = photo_search_batch;
  this->pages_ = 0;
  this->photos_ = 0;
  this->downloaded_ = 0;
  this->skipped_ = 0;
  this->bytes_ = 0;
  this->byte_limit_ = byte_limit;
  this->matching_photos_ = 0;
  this->downloaded_bytes_ = 0;
  this->estimate_pending_ = !this->catalog_.has_snapshot() && source.mode != PhotoSourceMode::Memories;
  this->shared_albums_pending_ = source.mode == PhotoSourceMode::Custom && this->filters_.criteria.shared_albums_only;
  this->listing_started_ = false;
  this->running_ = true;
  if (this->observer_.started)
    this->observer_.started(this->observer_.context);
  return true;
}

Result OfflineAlbumSync::resolve_shared_albums_(std::span<uint8_t> work) {
  size_t received{};
  const auto status = this->http_.read(this->url_ + "/albums?isShared=true", this->key_.c_str(), {}, work, received);
  if (status != 200)
    return request_failed(status);
  auto ids = parse_shared_album_ids({reinterpret_cast<const char *>(work.data()), received});
  if (!ids)
    return Result::Retry;
  if (ids->empty())
    return Result::Complete;
  apply_shared_album_ids(this->filters_, std::move(*ids));
  this->shared_albums_pending_ = false;
  return Result::Progress;
}

Result OfflineAlbumSync::check_api_(std::span<uint8_t> work) {
  size_t received{};
  const auto status = this->http_.read(this->url_ + "/server/version", this->key_.c_str(), {}, work, received);
  if (status != 200)
    return request_failed(status);
  this->api_ = parse_search_api({reinterpret_cast<const char *>(work.data()), received});
  if (this->api_ == ImmichSearchApi::Unknown)
    return Result::Retry;
  if (this->api_ == ImmichSearchApi::Legacy && this->source_.mode == PhotoSourceMode::Custom) {
    this->legacy_branches_ = offline_legacy_branches(this->filters_);
    if (this->legacy_branches_.empty())
      return Result::Retry;
    // Counts for flat queries overlap, so their sum is not a selection total.
    if (this->legacy_branches_.size() > 1)
      this->estimate_pending_ = false;
  }
  return Result::Progress;
}

Result OfflineAlbumSync::count_matches_(std::span<uint8_t> work) {
  const auto body = offline_source_statistics_body(this->source_, this->filters_, this->api_, this->dates_);
  if (!body.empty()) {
    size_t received{};
    const auto deadline = esp_timer_get_time() + 4'000'000;
    const auto status = this->http_.read(this->url_ + "/search/statistics", this->key_.c_str(), body, work, received, deadline);
    if (status == 200)
      this->matching_photos_ = parse_search_statistics({reinterpret_cast<const char *>(work.data()), received});
  }
  // Statistics may be unavailable to an API key that can still list and
  // download photos. The estimate is optional and cannot block a refresh.
  this->estimate_pending_ = false;
  return Result::Progress;
}

OfflineAlbumSync::Estimate OfflineAlbumSync::estimate() const {
  if (!this->matching_photos_)
    return {};
  const auto processed = this->photos_ + this->skipped_;
  const auto total = std::min(this->matching_photos_, OfflineCatalog::max_photos);
  if (!this->photos_)
    return {std::max(processed, total), 0};
  const auto average = this->bytes_ / this->photos_;
  const auto remaining = total > processed ? total - processed : 0;
  const auto fit = static_cast<uint32_t>(std::min<uint64_t>(remaining, (this->byte_limit_ - this->bytes_) / average));
  return {processed + fit, this->downloaded_bytes_ + fit * average};
}

Result OfflineAlbumSync::list_(std::span<uint8_t> work, uint64_t writable) {
  if (this->legacy_branches_.size() > 1 && !this->seen_.is_open())
    return this->start_seen_(writable);
  if (this->pages_ >= OfflineCatalog::max_photos)
    return Result::Retry;
  const auto page = this->listing_started_ ? this->listing_.next_page : 1;
  const auto &cursor = this->listing_.next_cursor;
  const auto source = this->memory_fallback_ ? PhotoSource{} : this->source_;
  const auto *legacy = this->legacy_branches_.empty() ? nullptr : &this->legacy_branches_[this->legacy_branch_];
  const auto request = this->rolling_target_
                           ? make_photo_search(this->page_size_, source, this->api_, {}, 1, true, this->dates_)
                           : make_offline_source_search(this->page_size_, source, this->filters_, this->api_, page, cursor,
                                                        this->dates_, legacy);
  if (request.path.empty())
    return Result::Retry;
  size_t received{};
  const auto status = this->http_.read(this->url_ + std::string{request.path}, this->key_.c_str(), request.body, work, received);
  if (status == 413 && this->page_size_ > 1) {
    this->page_size_ = this->page_size_ > min_page_size ? min_page_size : this->page_size_ / 2;
    // Changing the size changes the meaning of a numeric page. Start a
    // fresh replacement and reuse its staged previews at the smaller size.
    return this->listing_started_ && !this->rolling_target_ ? this->restart_listing_() : Result::Progress;
  }
  if (status != 200)
    return request_failed(status);
  auto listing = parse_photo_search({reinterpret_cast<const char *>(work.data()), received}, this->page_size_,
                                    request.paged, false, request.dates, false, PhotoOrientation::Any,
                                    request.paged ? this->api_ : ImmichSearchApi::Unknown);
  if (!listing.valid || (!listing.next_cursor.empty() && listing.next_cursor == cursor) ||
      (listing.next_page && listing.next_page <= page))
    return Result::Retry;
  this->listing_ = std::move(listing);
  this->next_asset_ = 0;
  this->listing_started_ = true;
  ++this->pages_;
  return Result::Progress;
}

Result OfflineAlbumSync::restart_listing_() {
  this->catalog_.cancel();
  if (!this->catalog_.begin(this->scope_))
    return Result::CardError;
  this->seen_.close();
  this->legacy_branch_ = 0;
  this->asset_seen_ = false;
  this->listing_ = {};
  this->next_asset_ = 0;
  this->pages_ = 0;
  this->photos_ = 0;
  this->skipped_ = 0;
  this->bytes_ = 0;
  this->listing_started_ = false;
  if (this->observer_.started)
    this->observer_.started(this->observer_.context);
  return Result::Progress;
}

Result OfflineAlbumSync::start_seen_(uint64_t writable) {
  if (writable < OfflineUnionIndex::initial_bytes)
    return Result::Limited;
  const auto created = this->seen_.begin(this->interrupted_);
  if (created == OfflineUnionIndex::Result::Interrupted)
    return Result::Paused;
  return created == OfflineUnionIndex::Result::Added ? Result::Progress : Result::CardError;
}

Result OfflineAlbumSync::list_memories_(std::span<uint8_t> work, uint64_t writable) {
  if (this->memory_reader_) {
    this->listing_.photos.clear();
    this->next_asset_ = 0;
    while (this->listing_.photos.size() < photo_search_batch && !this->interrupted_) {
      const auto asset = this->memory_reader_->next();
      if (!asset) {
        if (!this->memory_reader_->valid())
          return Result::Retry;
        this->memory_reader_.reset();
        this->memory_json_.reset();
        ++this->next_memory_date_;
        break;
      }
      if (const auto photo = parse_memory_asset(*asset))
        this->listing_.photos.push_back(*photo);
    }
    return Result::Progress;
  }

  const unsigned date_count = 1 + 2 * memory_window_days[this->source_.memory_window];
  if (this->next_memory_date_ >= date_count) {
    if (this->photos_ || !this->source_.memory_fallback)
      return Result::Complete;
    this->memory_fallback_ = true;
    this->seen_.close();
    this->listing_ = {};
    this->listing_started_ = false;
    return Result::Progress;
  }
  if (!this->seen_.is_open())
    return this->start_seen_(writable);

  size_t received{};
  const auto path = memory_request_path(*this->memory_day_, this->next_memory_date_);
  const auto status = this->http_.read(this->url_ + path, this->key_.c_str(), {}, work, received);
  if (status != 200)
    return request_failed(status);
  if (!received)
    return Result::Retry;
  // Foreground playback and preview downloads can overwrite the work
  // buffer before this date is finished. Keep just this response in PSRAM.
  this->memory_json_.reset(static_cast<char *>(heap_caps_malloc(received, MALLOC_CAP_SPIRAM)));
  if (!this->memory_json_)
    return Result::Retry;
  std::memcpy(this->memory_json_.get(), work.data(), received);
  this->memory_reader_.emplace(std::string_view{this->memory_json_.get(), received});
  return Result::Progress;
}

Result OfflineAlbumSync::keep_previous_(std::span<uint8_t> work) {
  // Only retain previews that still belong to All Photos. The flat search
  // API accepts one ID per request. The structured API can check a batch.
  std::array<AssetId, photo_search_batch> ids;
  std::array<uint32_t, photo_search_batch> ordinals;
  size_t count = 0;
  const size_t batch = this->api_ == ImmichSearchApi::Structured ? this->page_size_ : 1;
  auto next = this->keep_index_;
  const auto end = std::min<uint32_t>(this->rolling_target_, next + photo_search_batch);
  for (; next < end && count < batch && !this->interrupted_; ++next) {
    const auto photo = this->catalog_.photo(next);
    if (!photo)
      return Result::CardError;
    if (std::ranges::find(this->rolling_added_, photo->id) != this->rolling_added_.end())
      continue;
    ids[count] = photo->id;
    ordinals[count++] = next;
  }
  if (this->interrupted_)
    return Result::Paused;
  if (!count) {
    this->keep_index_ = next;
    return Result::Progress;
  }

  const auto requested = std::span(ids).first(count);
  const auto body = offline_membership_body(requested, this->api_, this->dates_.active());
  size_t received{};
  const auto status = this->http_.read(this->url_ + "/search/metadata", this->key_.c_str(), body, work, received);
  if (status == 413 && count > 1) {
    this->page_size_ = count / 2;
    return Result::Progress;
  }
  if (status != 200)
    return request_failed(status);
  const auto matches = parse_offline_membership({reinterpret_cast<const char *>(work.data()), received}, requested,
                                                this->api_);
  if (!matches)
    return Result::Retry;

  for (size_t i = 0; i < count && this->photos_ < this->rolling_target_; ++i) {
    if (this->interrupted_)
      return Result::Paused;
    this->keep_index_ = ordinals[i] + 1;
    const auto &match = (*matches)[i];
    if (!match.eligible || !this->dates_.includes(match.capture_day)) {
      ++this->excluded_;
      continue;
    }
    auto photo = this->catalog_.photo(ordinals[i]);
    if (!photo)
      return Result::CardError;
    if (this->files_.size(*photo) != photo->bytes || photo->bytes > this->byte_limit_ - this->bytes_)
      continue;
    if (match.capture_day)
      photo->metadata.capture_day = match.capture_day;
    if (!this->catalog_.append(*photo))
      return Result::CardError;
    if (this->observer_.appended)
      this->observer_.appended(this->observer_.context, *photo);
    ++this->photos_;
    this->bytes_ += photo->bytes;
  }
  this->keep_index_ = next;
  return Result::Progress;
}

Result OfflineAlbumSync::fetch_preview_(OfflinePhoto &photo, std::string_view url, const char *key,
                                         std::span<uint8_t> work, uint32_t limit) {
  const auto expected = photo.bytes;
  photo.bytes = 0;
  if (!this->files_.begin(photo, limit))
    return Result::CardError;
  PreviewSink sink{this->files_};
  size_t received{};
  const auto path = std::string(url) + "/assets/" + photo.id.data() + "/thumbnail?size=preview";
  const auto status = this->http_.stream(path, key, work, limit, {&sink, PreviewSink::write}, received);
  if (this->http_.key_revoked())
    return Result::KeyRevoked;
  if (this->interrupted_)
    return Result::Paused;
  if (status == 413 && limit < OfflineCatalog::max_preview_bytes)
    return Result::Limited;
  if (sink.write_failed)
    return Result::CardError;
  if (status == 404 || status == 410 || status == 413 || (status == 200 && !sink.photo())) {
    this->files_.cancel();
    return Result::Progress;
  }
  if (status != 200)
    return request_failed(status);
  // A published record still describes the old size. A full refresh must
  // publish new metadata before a differently sized preview can be used.
  if (expected && received != expected)
    return Result::Limited;
  photo.bytes = this->files_.finish();
  return photo.bytes == received ? Result::Progress : Result::CardError;
}

Result OfflineAlbumSync::repair(OfflinePhoto photo, std::string_view url, const char *key,
                                std::span<uint8_t> work, uint64_t writable) {
  if (this->running_ || this->interrupted_ || !writable || writable < photo.bytes)
    return Result::Paused;
  if (const auto existing = this->files_.size(photo); existing)
    return photo.bytes && existing != photo.bytes ? Result::Limited : Result::Complete;
  const auto limit = std::min<uint64_t>(writable, OfflineCatalog::max_preview_bytes);
  const auto result = this->fetch_preview_(photo, url, key, work, limit);
  this->files_.cancel();
  if (result == Result::Paused)
    this->http_.disconnect();
  if (result == Result::Progress)
    return photo.bytes ? Result::Complete : Result::Retry;
  return result;
}

Result OfflineAlbumSync::preview_(const ImmichPhoto &asset, std::span<uint8_t> work, uint64_t writable) {
  OfflinePhoto photo{.id = asset.id, .metadata = asset.metadata, .revision = asset.preview_revision};
  if (asset.orientation_known)
    photo.orientation = asset.portrait ? PhotoOrientation::Portrait : PhotoOrientation::Landscape;
  if (!photo.revision)
    photo.revision = (static_cast<uint64_t>(esp_random()) << 32) | esp_random();
  photo.bytes = this->files_.size(photo);
  if (this->rolling_target_ && std::ranges::find(this->rolling_added_, asset.id) != this->rolling_added_.end())
    return Result::Progress;

  const auto limit_bytes = this->rolling_target_ ? this->rolling_byte_limit_ : this->byte_limit_;
  const auto remaining = limit_bytes - this->bytes_;
  if (photo.bytes > remaining) {
    if (!this->rolling_target_)
      return Result::Limited;
    ++this->skipped_;
    return Result::Progress;
  }
  if (!photo.bytes) {
    const auto limit = std::min({remaining, writable, static_cast<uint64_t>(OfflineCatalog::max_preview_bytes)});
    if (limit == 0)
      return Result::Limited;
    const auto result = this->fetch_preview_(photo, this->url_, this->key_.c_str(), work, limit);
    if (result == Result::Limited && this->rolling_target_) {
      // One candidate can be larger than the rotation allowance. Try the
      // other candidates while there is still room for a smaller preview.
      this->files_.cancel();
      ++this->skipped_;
      return Result::Progress;
    }
    if (result != Result::Progress)
      return result;
    if (!photo.bytes) {
      ++this->skipped_;
      return Result::Progress;
    }
    ++this->downloaded_;
    this->downloaded_bytes_ += photo.bytes;
  }

  if (!this->catalog_.append(photo))
    return Result::CardError;
  if (this->observer_.appended)
    this->observer_.appended(this->observer_.context, photo);
  if (this->rolling_target_)
    this->rolling_added_.push_back(photo.id);
  ++this->photos_;
  this->bytes_ += photo.bytes;
  return Result::Progress;
}

Result OfflineAlbumSync::next_preview_(std::span<uint8_t> work, uint64_t writable) {
  const auto &asset = this->listing_.photos[this->next_asset_];
  if (this->seen_.is_open() && !this->asset_seen_) {
    using Seen = OfflineUnionIndex::Result;
    switch (this->seen_.add(asset.id, this->interrupted_)) {
      case Seen::Added:
        this->asset_seen_ = true;
        break;
      case Seen::Duplicate:
        ++this->next_asset_;
        return Result::Progress;
      case Seen::Interrupted:
        return Result::Paused;
      case Seen::Full:
        return Result::Limited;
      case Seen::Error:
        return Result::CardError;
    }
  }
  const auto result = this->preview_(asset, work, writable);
  if (result == Result::Progress) {
    ++this->next_asset_;
    this->asset_seen_ = false;
  }
  return result;
}

Result OfflineAlbumSync::step(std::span<uint8_t> work, uint32_t completed_minute, uint64_t writable) {
  if (!this->running_)
    return Result::Cancelled;
  Result result;
  if (this->interrupted_)
    return Result::Paused;
  if (this->shared_albums_pending_) {
    result = this->resolve_shared_albums_(work);
  } else if (this->api_ == ImmichSearchApi::Unknown) {
    result = this->check_api_(work);
  } else if (this->estimate_pending_) {
    result = this->count_matches_(work);
  } else if (this->retaining_) {
    const auto needed = OfflineCatalog::snapshot_bytes(this->rolling_target_ - this->photos_);
    if (writable < needed)
      result = Result::Retry;
    else
      result = this->keep_index_ < this->rolling_target_ && this->photos_ < this->rolling_target_
                   ? this->keep_previous_(work) : Result::Limited;
  } else if (this->rolling_target_ && this->rolling_added_.size() >= this->rolling_add_limit_) {
    result = Result::Limited;
  } else if (this->next_asset_ < this->listing_.photos.size()) {
    if (this->rolling_target_) {
      const auto needed = OfflineCatalog::snapshot_bytes(this->rolling_target_ - this->photos_);
      writable = writable > needed ? writable - needed : 0;
    }
    result = this->next_preview_(work, writable);
  } else if (this->rolling_target_) {
    result = this->pages_ < rolling_page_limit ? this->list_(work, writable) : Result::Limited;
  } else if (this->memory_day_ && !this->memory_fallback_) {
    result = this->list_memories_(work, writable);
  } else if (!this->listing_started_ || this->listing_.next_page || !this->listing_.next_cursor.empty()) {
    result = this->list_(work, writable);
  } else if (this->legacy_branch_ + 1 < this->legacy_branches_.size()) {
    ++this->legacy_branch_;
    this->listing_ = {};
    this->listing_started_ = false;
    this->pages_ = 0;
    result = Result::Progress;
  } else {
    result = Result::Complete;
  }

  if (result == Result::KeyRevoked || this->http_.key_revoked()) {
    this->abort();
    return Result::KeyRevoked;
  }
  if (this->interrupted_ || result == Result::Paused) {
    this->http_.disconnect();
    this->files_.cancel();
    return Result::Paused;
  }
  if (result == Result::Progress && this->photos_ < OfflineCatalog::max_photos)
    return result;
  if (result == Result::Progress)
    result = Result::Limited;
  if (result == Result::Limited && this->rolling_target_ && !this->retaining_) {
    this->files_.cancel();
    this->retaining_ = true;
    return Result::Progress;
  }
  const bool confirmed_empty = this->retaining_ && this->excluded_ == this->rolling_target_;
  const bool empty_failure = this->photos_ == 0 && !confirmed_empty && (result == Result::Limited || this->skipped_ != 0);
  if ((result == Result::Complete || result == Result::Limited) && empty_failure)
    result = Result::Retry;
  if ((result == Result::Complete || result == Result::Limited) && !empty_failure &&
      !this->catalog_.publish(completed_minute, result == Result::Limited))
    result = Result::CardError;
  this->abort();
  return result;
}

void OfflineAlbumSync::abort() {
  if (!this->running_)
    return;
  this->http_.reset();
  this->files_.cancel();
  this->catalog_.cancel();
  this->seen_.close();
  this->memory_reader_.reset();
  this->memory_json_.reset();
  this->legacy_branches_.clear();
  this->listing_ = {};
  this->key_.clear();
  this->running_ = false;
}

}  // namespace espframe::native
