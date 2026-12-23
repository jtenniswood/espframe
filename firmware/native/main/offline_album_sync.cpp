#include "offline_album_sync.h"
#include "immich_memories.h"

#include "esp_random.h"
#include "esp_timer.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace espframe::native {
namespace {

using Result = OfflineAlbumSync::Result;
constexpr size_t min_page_size = 4;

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
  this->source_ = source;
  this->filters_ = std::move(filters);
  this->dates_ = dates;
  this->memory_day_ = memory_day;
  this->next_memory_date_ = 0;
  this->memory_fallback_ = false;
  const bool near_limit = this->catalog_.bytes() >= byte_limit - byte_limit / 4 ||
                          this->catalog_.count() == OfflineCatalog::max_photos;
  this->rolling_target_ = source.mode == PhotoSourceMode::Library && this->catalog_.limited() && near_limit
                              ? this->catalog_.count() : 0;
  this->keep_index_ = this->rolling_target_ ? std::max<uint32_t>(1, this->rolling_target_ / 10) : 0;
  this->keep_last_ = this->rolling_target_;
  this->url_ = std::move(url);
  this->key_ = std::move(key);
  this->api_ = ImmichSearchApi::Unknown;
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
  this->listing_started_ = false;
  this->running_ = true;
  return true;
}

Result OfflineAlbumSync::check_api_(std::span<uint8_t> work) {
  size_t received{};
  const auto status = this->http_.read(this->url_ + "/server/version", this->key_.c_str(), {}, work, received);
  if (status != 200)
    return request_failed(status);
  this->api_ = parse_search_api({reinterpret_cast<const char *>(work.data()), received});
  return this->api_ == ImmichSearchApi::Unknown ? Result::Retry : Result::Progress;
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

Result OfflineAlbumSync::list_(std::span<uint8_t> work) {
  if (this->pages_ >= OfflineCatalog::max_photos)
    return Result::Retry;
  const auto page = this->listing_started_ ? this->listing_.next_page : 1;
  const auto &cursor = this->listing_.next_cursor;
  const auto source = this->memory_fallback_ ? PhotoSource{} : this->source_;
  const auto request = this->rolling_target_
                           ? make_photo_search(this->page_size_, source, this->api_, {}, 1, true, this->dates_)
                           : make_offline_source_search(this->page_size_, source, this->filters_, this->api_, page, cursor,
                                                        this->dates_);
  if (request.path.empty())
    return Result::Retry;
  size_t received{};
  const auto status = this->http_.read(this->url_ + std::string{request.path}, this->key_.c_str(), request.body, work, received);
  if (status == 413 && !this->listing_started_ && this->page_size_ > min_page_size) {
    this->page_size_ = min_page_size;
    return Result::Progress;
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

Result OfflineAlbumSync::list_memories_(std::span<uint8_t> work) {
  const unsigned date_count = 1 + 2 * memory_window_days[this->source_.memory_window];
  if (this->next_memory_date_ >= date_count) {
    if (this->photos_ || !this->source_.memory_fallback)
      return Result::Complete;
    this->memory_fallback_ = true;
    this->listing_ = {};
    this->listing_started_ = false;
    return Result::Progress;
  }
  size_t received{};
  const auto path = memory_request_path(*this->memory_day_, this->next_memory_date_);
  const auto status = this->http_.read(this->url_ + path, this->key_.c_str(), {}, work, received);
  if (status != 200)
    return request_failed(status);
  auto photos = parse_memories({reinterpret_cast<const char *>(work.data()), received}, photo_search_batch);
  if (!photos)
    return Result::Retry;
  ++this->next_memory_date_;
  this->listing_.photos = std::move(*photos);
  this->next_asset_ = 0;
  return Result::Progress;
}

Result OfflineAlbumSync::keep_previous_() {
  // Leave a tenth of the previous selection available for fresh random
  // results. Reuse previews that still fit and can be read from the card.
  for (unsigned i = 0; i < 16 && this->keep_index_ < this->keep_last_ && !this->interrupted_; ++i) {
    const auto photo = this->catalog_.photo(this->keep_index_++);
    if (!photo || !this->dates_.includes(photo->metadata.capture_day) ||
        this->files_.size(*photo) != photo->bytes || photo->bytes > this->byte_limit_ - this->bytes_)
      continue;
    if (!this->catalog_.append(*photo))
      return Result::CardError;
    ++this->photos_;
    this->bytes_ += photo->bytes;
  }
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
  if (this->rolling_target_ && photo.bytes)
    return Result::Progress;

  const auto remaining = this->byte_limit_ - this->bytes_;
  if (photo.bytes > remaining)
    return Result::Limited;
  if (!photo.bytes) {
    const auto limit = std::min({remaining, writable, static_cast<uint64_t>(OfflineCatalog::max_preview_bytes)});
    if (limit == 0)
      return Result::Limited;
    const auto result = this->fetch_preview_(photo, this->url_, this->key_.c_str(), work, limit);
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
  ++this->photos_;
  this->bytes_ += photo.bytes;
  return Result::Progress;
}

Result OfflineAlbumSync::step(std::span<uint8_t> work, uint32_t completed_minute, uint64_t writable) {
  if (!this->running_)
    return Result::Cancelled;
  Result result;
  if (this->interrupted_)
    return Result::Paused;
  if (this->api_ == ImmichSearchApi::Unknown) {
    result = this->check_api_(work);
  } else if (this->estimate_pending_) {
    result = this->count_matches_(work);
  } else if (this->keep_index_ < this->keep_last_) {
    result = this->keep_previous_();
  } else if (this->rolling_target_ && this->photos_ >= this->rolling_target_) {
    result = Result::Limited;
  } else if (this->next_asset_ < this->listing_.photos.size()) {
    result = this->preview_(this->listing_.photos[this->next_asset_], work, writable);
    if (result == Result::Progress)
      ++this->next_asset_;
  } else if (this->rolling_target_) {
    result = this->pages_ < 8 ? this->list_(work) : Result::Limited;
  } else if (this->memory_day_ && !this->memory_fallback_) {
    result = this->list_memories_(work);
  } else if (!this->listing_started_ || this->listing_.next_page || !this->listing_.next_cursor.empty()) {
    result = this->list_(work);
  } else {
    result = Result::Complete;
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
  const bool empty_failure = (this->photos_ == 0 && (result == Result::Limited || this->skipped_ != 0)) ||
                             (this->rolling_target_ && this->downloaded_ == 0);
  if (result == Result::Complete && empty_failure)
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
  this->listing_ = {};
  this->key_.clear();
  this->running_ = false;
}

}  // namespace espframe::native
