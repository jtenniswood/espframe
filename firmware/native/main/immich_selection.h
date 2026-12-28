#pragma once

#include "capture_date.h"
#include "photo_filters.h"
#include "photo_history.h"
#include "photo_orientation.h"
#include "photo_source.h"

#include <array>
#include <chrono>
#include <compare>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace esphome::espframe { class ImmichAlbumCatalog; }

namespace espframe::native {

struct ImmichPhoto {
  AssetId id{};
  PhotoMetadata metadata{};
  std::array<char, 25> file_created_at{};
  bool portrait{};
  bool orientation_known{};
  uint64_t preview_revision{};

  bool may_match_orientation(PhotoOrientation orientation) const {
    return !orientation_known || matches_photo_orientation(orientation, portrait);
  }

  bool can_stage_unpaired(PhotoOrientation orientation, bool pairs_portraits) const {
    return orientation_known && may_match_orientation(orientation) && (!portrait || !pairs_portraits);
  }
};

inline constexpr size_t photo_search_batch = 16;

struct PortraitCompanionRank {
  bool previous_slide;
  bool recent;
  std::chrono::days distance;
  auto operator<=>(const PortraitCompanionRank &) const = default;
};

enum class PhotoFilterStatus { Ready, Incomplete, Unsupported };

struct PhotoSearchRequest {
  std::string_view path;
  std::string body;
  bool paged{};
  CaptureDateRange dates;
  bool filters_albums{};
};

// "Any selected album" can alternate between inaccessible albums. Delay
// only rejected requests, never drop IDs or substitute the library.
class RejectedAlbumSearches {
 public:
  bool delayed(const PhotoSearchRequest &request, int64_t now) {
    std::erase_if(entries_, [now](const Entry &entry) { return now >= entry.retry_at; });
    for (const auto &entry : entries_) {
      if (request.filters_albums && request.path == entry.path && request.body == entry.body)
        return true;
    }
    return false;
  }

  bool remember(const PhotoSearchRequest &request, int status, int64_t now) {
    if (status != 400 || !request.filters_albums)
      return false;
    // Bound memory even if rapid swipes bypass the normal two-second retry.
    if (entries_.size() == 16)
      entries_.erase(entries_.begin());
    entries_.push_back({std::string(request.path), request.body, now + 30'000'000});
    return true;
  }

 private:
  struct Entry {
    std::string path;
    std::string body;
    int64_t retry_at;
  };
  std::vector<Entry> entries_;
};

struct PhotoSearchResult {
  std::vector<ImmichPhoto> photos;
  uint32_t next_page{};
  std::string next_cursor;
  bool valid{};

  bool has_next_page(uint32_t current_page) const { return valid && next_page > current_page; }
};

ImmichSearchApi parse_search_api(std::string_view json);
PhotoSearchRequest make_photo_search(size_t count, const PhotoSource &source, ImmichSearchApi api,
                                     std::optional<std::chrono::sys_days> local_day = {}, uint32_t page = 1,
                                     bool with_location = false, CaptureDateRange dates = {}, int pairing_days = 0,
                                     bool cycle = false, std::string_view cursor = {});
std::vector<ImmichFilterBranch> offline_legacy_branches(const PhotoFilters &filters);
PhotoSearchRequest make_offline_source_search(size_t count, const PhotoSource &source, const PhotoFilters &filters,
                                               ImmichSearchApi api, uint32_t page, const std::string &cursor,
                                               CaptureDateRange dates = {}, const ImmichFilterBranch *legacy_branch = nullptr);
struct OfflinePhotoMatch {
  bool returned{};
  bool eligible{};
  std::optional<std::chrono::sys_days> capture_day;
};

std::string offline_membership_body(std::span<const AssetId> ids, ImmichSearchApi api, bool with_exif);
std::optional<std::array<OfflinePhotoMatch, photo_search_batch>> parse_offline_membership(
    std::string_view json, std::span<const AssetId> ids, ImmichSearchApi api);
std::string offline_source_statistics_body(const PhotoSource &source, const PhotoFilters &filters,
                                           ImmichSearchApi api, CaptureDateRange dates);
uint32_t parse_search_statistics(std::string_view json);
std::optional<std::string> parse_shared_album_ids(std::string_view json);
void apply_shared_album_ids(PhotoFilters &filters, std::string ids);
std::string offline_source_selector(const PhotoSource &source, const PhotoFilters &filters);
PhotoFilterStatus photo_filter_status(const PhotoFilters &filters, ImmichSearchApi api);
ImmichFilterBranch next_photo_filter_branch(const PhotoFilters &filters, ImmichSearchApi api,
                                           uint8_t &next_group, int &next_album);
size_t cycle_photo_filter_count(const PhotoFilters &filters, ImmichSearchApi api);
ImmichFilterBranch cycle_photo_filter_branch(const PhotoFilters &filters, ImmichSearchApi api, size_t index);
bool photo_filter_uses_metadata(const ImmichFilterBranch &branch, ImmichSearchApi api);
PhotoSearchRequest make_filtered_photo_search(size_t count, const PhotoFilters &filters, const ImmichFilterBranch &branch,
                                              ImmichSearchApi api, std::optional<std::chrono::sys_days> local_day,
                                              uint32_t page, bool with_location, CaptureDateRange dates,
                                              int pairing_days, bool cycle = false, std::string_view cursor = {});
PhotoSearchResult parse_photo_search(std::string_view json, size_t limit, bool paged, bool favorites_only,
                                     CaptureDateRange dates = {}, bool exclude_favorites = false,
                                     PhotoOrientation orientation = PhotoOrientation::Any,
                                     ImmichSearchApi pagination_api = ImmichSearchApi::Unknown);
std::optional<ImmichPhoto> parse_photo_asset(std::string_view json);
bool read_album_catalog(std::string_view json, esphome::espframe::ImmichAlbumCatalog &catalog);
std::optional<std::string> parse_photo_album_names(std::string_view json, const std::string &album_ids);
void order_random_photos(std::span<ImmichPhoto> photos, const PhotoHistory &history);
std::string memory_request_path(std::chrono::sys_days date, unsigned index);
bool is_portrait_companion(const ImmichPhoto &primary, const ImmichPhoto &candidate, int pairing_days = 0);
PortraitCompanionRank portrait_companion_rank(const ImmichPhoto &primary, const ImmichPhoto &candidate,
                                             const PhotoHistory &history, bool paged);
bool can_start_portrait_pair(const ImmichPhoto &photo, int pairing_days = 0);
bool can_play_with_required_pairs(const ImmichPhoto &photo, PhotoOrientation orientation, int pairing_days = 0);
std::optional<size_t> find_pair_or_landscape_seed(std::span<const ImmichPhoto> photos, int pairing_days,
                                                  const AssetId &exclude, PhotoOrientation orientation);

}  // namespace espframe::native
