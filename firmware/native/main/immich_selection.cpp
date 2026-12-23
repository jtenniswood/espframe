#include "immich_selection.h"
#include "immich_helpers.h"

#include "cJSON.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <memory>

namespace espframe::native {
namespace {

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

Json parse_json(std::string_view json) {
  const char *end{};
  Json result(cJSON_ParseWithLengthOpts(json.data(), json.size(), &end, false), cJSON_Delete);
  if (result && std::string_view(end, json.data() + json.size() - end).find_first_not_of(" \t\r\n") !=
                    std::string_view::npos)
    result.reset();
  return result;
}

std::optional<std::chrono::sys_days> read_day(const char *date) {
  return date ? parse_calendar_day(std::string_view(date).substr(0, 10)) : std::nullopt;
}

std::string iso_day(std::chrono::sys_days value) {
  const std::chrono::year_month_day day{value};
  char date[24]{};
  std::snprintf(date, sizeof(date), "%04u-%02u-%02u", static_cast<unsigned>(static_cast<int>(day.year())),
                static_cast<unsigned>(day.month()), static_cast<unsigned>(day.day()));
  return date;
}

const char *get_text(const cJSON *object, const char *key) {
  return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, key));
}

template <size_t Size>
void read_place(const cJSON *exif, const char *key, std::array<char, Size> &place) {
  if (const auto *value = get_text(exif, key)) {
    const std::string_view input(value, strnlen(value, Size));
    const auto first = input.find_first_not_of(" \t\r\n");
    if (input.size() < Size && first != input.npos) {
      const auto length = input.find_last_not_of(" \t\r\n") - first + 1;
      std::memcpy(place.data(), input.data() + first, length);
    }
  }
}

int get_integer(const cJSON *object, const char *key, int fallback) {
  const auto *value = cJSON_GetObjectItemCaseSensitive(object, key);
  return cJSON_IsNumber(value) && value->valueint == value->valuedouble ? value->valueint : fallback;
}

uint32_t next_metadata_page(const cJSON *assets) {
  const auto *field = cJSON_GetObjectItemCaseSensitive(assets, "nextPage");
  if (const auto *value = cJSON_GetStringValue(field)) {
    uint32_t page{};
    const auto *end = value + std::strlen(value);
    const auto parsed = std::from_chars(value, end, page);
    return parsed.ec == std::errc{} && parsed.ptr == end ? page : 0;
  }
  const int page = get_integer(assets, "nextPage", 0);
  return page > 0 ? static_cast<uint32_t>(page) : 0;
}

std::optional<std::chrono::sys_days> read_capture_day(const cJSON *record, const cJSON *exif) {
  if (const auto day = read_day(get_text(record, "localDateTime")))
    return day;
  return read_day(get_text(exif, "dateTimeOriginal"));
}

bool is_timeline_photo(const cJSON *record) {
  const auto *visibility = get_text(record, "visibility");
  return (!visibility || std::string_view(visibility) == "timeline") &&
         !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "isTrashed"));
}

std::optional<ImmichPhoto> read_asset(const cJSON *record) {
  const char *id = get_text(record, "id");
  if (!id || !is_immich_id(id))
    return {};
  ImmichPhoto photo;
  std::memcpy(photo.id.data(), id, photo.id.size());
  const auto *exif = cJSON_GetObjectItemCaseSensitive(record, "exifInfo");
  photo.metadata.location_known = cJSON_IsObject(exif);
  photo.metadata.capture_day = read_capture_day(record, exif);
  read_place(exif, "city", photo.metadata.city);
  read_place(exif, "country", photo.metadata.country);
  int width = get_integer(record, "width", 0);
  int height = get_integer(record, "height", 0);
  photo.orientation_known = width > 0 && height > 0;
  if (width <= 0 || height <= 0) {
    width = get_integer(exif, "exifImageWidth", 0);
    height = get_integer(exif, "exifImageHeight", 0);
    if (const char *orientation = get_text(exif, "orientation"); orientation != nullptr &&
        orientation[0] >= '1' && orientation[0] <= '8' && orientation[1] == '\0') {
      photo.orientation_known = width > 0 && height > 0;
      if (orientation[0] >= '5')
        std::swap(width, height);
    }
  }
  if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "isEdited")))
    photo.orientation_known = false;
  photo.portrait = width > 0 && height > width;
  // The server timestamp is a cache revision, not a photo's capture time.
  // Fold it to a fixed-size on-card field. Zero means the server supplied
  // no revision, so a sync must be able to refresh that preview explicitly.
  if (const auto *updated = get_text(record, "updatedAt"); updated && *updated) {
    photo.preview_revision = 14695981039346656037ull;
    for (const unsigned char part : std::string_view{updated})
      photo.preview_revision = (photo.preview_revision ^ part) * 1099511628211ull;
  }
  return photo;
}

bool restrict_pairing_dates(CaptureDateRange &dates, std::optional<std::chrono::sys_days> local_day,
                            int pairing_days) {
  if (!local_day)
    return true;
  if (!dates.includes(local_day))
    return false;
  if (pairing_days == portrait_pairing_any_time)
    return true;
  using namespace std::chrono;
  const auto window = days{pairing_days};
  const auto earliest = std::max(*local_day - window, sys_days{year{2} / January / 1});
  const auto latest = std::min(*local_day + window, sys_days{year{9998} / December / 31});
  dates = {std::max(earliest, dates.from.value_or(earliest)), std::min(latest, dates.through.value_or(latest))};
  return true;
}

ImmichApiGeneration filter_generation(ImmichSearchApi api) {
  return api == ImmichSearchApi::Structured ? ImmichApiGeneration::V32_STRUCTURED : ImmichApiGeneration::V31_FLAT;
}

}  // namespace

ImmichSearchApi parse_search_api(std::string_view json) {
  const auto version = parse_json(json);
  const int major = get_integer(version.get(), "major", -1);
  const int minor = get_integer(version.get(), "minor", -1);
  if (major < 2 || minor < 0)
    return ImmichSearchApi::Unknown;
  return major > 3 || (major == 3 && minor >= 2) ? ImmichSearchApi::Structured : ImmichSearchApi::Legacy;
}

PhotoSearchRequest make_photo_search(size_t count, const PhotoSource &source, ImmichSearchApi api,
                                     std::optional<std::chrono::sys_days> local_day, uint32_t page,
                                     bool with_location, CaptureDateRange dates, int pairing_days) {
  if (source.mode == PhotoSourceMode::Memories || source.mode == PhotoSourceMode::Custom)
    return {};
  const bool album = source.mode == PhotoSourceMode::Album;
  const bool favorites = source.mode == PhotoSourceMode::Favorites;
  if ((album || favorites) && api == ImmichSearchApi::Unknown)
    return {};
  if (album && !is_immich_id(source.album_id))
    return {};
  if (!restrict_pairing_dates(dates, local_day, pairing_days))
    return {};

  const bool structured = api == ImmichSearchApi::Structured;
  const bool paged = album && !structured;
  PhotoSearchRequest request{paged ? "/search/metadata" : "/search/random", "{", paged, dates};
  if (!structured)
    request.body += "\"type\":\"IMAGE\",\"visibility\":\"timeline\",";
  request.body += "\"size\":" + std::to_string(count);
  if (paged)
    request.body += ",\"page\":" + std::to_string(page);
  if (local_day || with_location)
    request.body += ",\"withExif\":true";
  if (structured) {
    request.body += ",\"filter\":{\"type\":{\"eq\":\"IMAGE\"},\"visibility\":{\"eq\":\"timeline\"}";
  }
  if (album) {
    request.body += ",\"albumIds\":";
    if (structured)
      request.body += "{\"any\":";
    request.body += "[\"" + source.album_id + "\"]";
    if (structured)
      request.body += "}";
  }
  if (favorites)
    request.body += structured ? ",\"isFavorite\":{\"eq\":true}" : ",\"isFavorite\":true";
  if (dates.active()) {
    // Immich searches UTC instants. Include adjacent days for timezone
    // offsets, then check the recorded local capture day after parsing.
    if (structured)
      request.body += ",\"takenAt\":{";
    if (dates.from) {
      request.body += structured ? "\"gte\":\"" : ",\"takenAfter\":\"";
      request.body += iso_day(*dates.from - std::chrono::days(1)) + "T00:00:00.000Z\"";
    }
    if (dates.through) {
      request.body += structured ? (dates.from ? ",\"lte\":\"" : "\"lte\":\"") : ",\"takenBefore\":\"";
      request.body += iso_day(*dates.through + std::chrono::days(1)) + "T23:59:59.999Z\"";
    }
    if (structured)
      request.body += "}";
  }
  if (structured)
    request.body += "}";
  request.body += "}";
  return request;
}

namespace {
ImmichFilterBranch offline_inclusion(const ImmichFilterConfig &criteria) {
  ImmichFilterBranch branch;
  branch.album_ids = criteria.albums_enabled ? valid_uuid_csv(criteria.album_ids) : std::string{};
  branch.person_ids = criteria.people_enabled ? valid_uuid_csv(criteria.person_ids) : std::string{};
  branch.tag_ids = criteria.tags_enabled ? valid_uuid_csv(criteria.tag_ids) : std::string{};
  return branch;
}
}  // namespace

std::vector<ImmichFilterBranch> offline_legacy_branches(const PhotoFilters &filters) {
  if (photo_filter_status(filters, ImmichSearchApi::Legacy) != PhotoFilterStatus::Ready)
    return {};
  const auto &criteria = filters.criteria;
  const auto branch = offline_inclusion(criteria);
  const auto groups = !branch.album_ids.empty() + !branch.person_ids.empty() + !branch.tag_ids.empty();
  const bool joined = groups > 1 && criteria.inclusion_matching == "Match any enabled group";
  // Every ID in a flat album, person or tag predicate is required.
  // Expand "any" one ID at a time, retaining other configured predicates.
  const auto choices = [](const std::string &ids, const std::string &matching) {
    if (ids.empty() || immich_matching_is_all(matching))
      return std::vector{ids};
    return split_valid_uuid_csv(ids);
  };
  const auto albums = choices(branch.album_ids, criteria.album_matching);
  const auto people = choices(branch.person_ids, criteria.person_matching);
  const auto tags = choices(branch.tag_ids, criteria.tag_matching);

  std::vector<ImmichFilterBranch> branches;
  if (joined) {
    const auto add = [&](const std::vector<std::string> &ids, std::string ImmichFilterBranch::*field) {
      for (const auto &id : ids) {
        if (!id.empty())
          branches.emplace_back().*field = id;
      }
    };
    add(albums, &ImmichFilterBranch::album_ids);
    add(people, &ImmichFilterBranch::person_ids);
    add(tags, &ImmichFilterBranch::tag_ids);
  } else {
    for (const auto &album : albums) {
      for (const auto &person : people) {
        for (const auto &tag : tags)
          branches.push_back({.group = {}, .album_ids = album, .person_ids = person, .tag_ids = tag});
      }
    }
  }
  return branches;
}

PhotoSearchRequest make_offline_source_search(size_t count, const PhotoSource &source, const PhotoFilters &filters,
                                               ImmichSearchApi api, uint32_t page, const std::string &cursor,
                                               CaptureDateRange dates, const ImmichFilterBranch *legacy_branch) {
  if (api == ImmichSearchApi::Unknown || count == 0 || count > 1000)
    return {};

  ImmichFilterConfig criteria;
  ImmichFilterBranch branch;
  switch (source.mode) {
    case PhotoSourceMode::Library:
      break;
    case PhotoSourceMode::Album:
      if (!is_immich_id(source.album_id))
        return {};
      criteria.albums_enabled = true;
      branch.album_ids = source.album_id;
      break;
    case PhotoSourceMode::Favorites:
      criteria.favorites_enabled = true;
      criteria.favorite_mode = "Favorites only";
      break;
    case PhotoSourceMode::Custom:
      if (photo_filter_status(filters, api) != PhotoFilterStatus::Ready)
        return {};
      criteria = filters.criteria;
      branch = api == ImmichSearchApi::Legacy && legacy_branch ? *legacy_branch : offline_inclusion(criteria);
      break;
    case PhotoSourceMode::Memories:
      return {};
  }

  if (dates.from)
    criteria.taken_after = iso_day(*dates.from - std::chrono::days{1}) + "T00:00:00.000Z";
  if (dates.through)
    criteria.taken_before = iso_day(*dates.through + std::chrono::days{1}) + "T23:59:59.999Z";

  const auto generation = filter_generation(api);
  const auto body = [&](const ImmichFilterBranch &active) {
    return build_immich_filter_search_body(criteria, active, generation, count, false, true, page, cursor, true);
  };
  const auto groups = !branch.album_ids.empty() + !branch.person_ids.empty() + !branch.tag_ids.empty();
  const bool joined = groups > 1 && criteria.inclusion_matching == "Match any enabled group";
  if (api == ImmichSearchApi::Legacy &&
      (joined || (!immich_matching_is_all(criteria.album_matching) && count_valid_uuids_up_to(branch.album_ids, 2) > 1) ||
       (!immich_matching_is_all(criteria.person_matching) && count_valid_uuids_up_to(branch.person_ids, 2) > 1) ||
       (!immich_matching_is_all(criteria.tag_matching) && count_valid_uuids_up_to(branch.tag_ids, 2) > 1)))
    return {};

  if (!joined)
    return {"/search/metadata", body(branch), true, dates};

  // Preserve the full union in one cursor walk. Live playback samples one
  // inclusion branch per random request, which cannot enumerate the source.
  const auto root = parse_json(body({}));
  auto *predicate = cJSON_GetObjectItemCaseSensitive(root.get(), "filter");
  if (!cJSON_IsObject(predicate))
    return {};
  auto *choices = cJSON_AddArrayToObject(predicate, "or");
  if (!choices)
    return {};
  const auto add_choice = [&](const char *name, const ImmichFilterBranch &group) {
    const auto variant = parse_json(body(group));
    auto *variant_filter = cJSON_GetObjectItemCaseSensitive(variant.get(), "filter");
    Json choice{cJSON_CreateObject(), cJSON_Delete};
    Json value{cJSON_DetachItemFromObjectCaseSensitive(variant_filter, name), cJSON_Delete};
    if (!choice || !value || !cJSON_AddItemToObject(choice.get(), name, value.get()))
      return false;
    value.release();
    if (!cJSON_AddItemToArray(choices, choice.get()))
      return false;
    choice.release();
    return true;
  };
  ImmichFilterBranch album_group, person_group, tag_group;
  album_group.album_ids = branch.album_ids;
  person_group.person_ids = branch.person_ids;
  tag_group.tag_ids = branch.tag_ids;
  if ((!branch.album_ids.empty() && !add_choice("albumIds", album_group)) ||
      (!branch.person_ids.empty() && !add_choice("personIds", person_group)) ||
      (!branch.tag_ids.empty() && !add_choice("tagIds", tag_group)))
    return {};
  const std::unique_ptr<char, decltype(&cJSON_free)> result{cJSON_PrintUnformatted(root.get()), cJSON_free};
  return result ? PhotoSearchRequest{"/search/metadata", result.get(), true, dates} : PhotoSearchRequest{};
}

std::string offline_membership_body(std::span<const AssetId> ids, ImmichSearchApi api, bool with_exif) {
  if (ids.empty() || ids.size() > photo_search_batch || api == ImmichSearchApi::Unknown ||
      (api == ImmichSearchApi::Legacy && ids.size() != 1))
    return {};

  std::string body = "{\"size\":" + std::to_string(ids.size() + 1);
  if (with_exif)
    body += R"(,"withExif":true)";
  if (api == ImmichSearchApi::Legacy) {
    body += R"(,"page":1,"type":"IMAGE","visibility":"timeline","id":")";
    body += ids.front().data();
    body += R"("})";
    return body;
  }

  body += R"(,"filter":{"type":{"eq":"IMAGE"},"visibility":{"eq":"timeline"},"or":[)";
  for (size_t i = 0; i < ids.size(); ++i) {
    if (i)
      body += ',';
    body += R"({"id":{"eq":")";
    body += ids[i].data();
    body += R"("}})";
  }
  body += "]}}";
  return body;
}

std::optional<std::array<OfflinePhotoMatch, photo_search_batch>> parse_offline_membership(
    std::string_view json, std::span<const AssetId> ids, ImmichSearchApi api) {
  if (ids.empty() || ids.size() > photo_search_batch || api == ImmichSearchApi::Unknown)
    return {};
  const auto response = parse_json(json);
  const auto *assets = cJSON_GetObjectItemCaseSensitive(response.get(), "assets");
  const auto *items = cJSON_GetObjectItemCaseSensitive(assets, "items");
  const char *continuation = api == ImmichSearchApi::Structured ? "nextCursor" : "nextPage";
  // Only a complete answer to this exact query is evidence that an ID is absent.
  if (!cJSON_IsArray(items) || !cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(assets, continuation)) ||
      static_cast<size_t>(cJSON_GetArraySize(items)) > ids.size())
    return {};

  std::array<OfflinePhotoMatch, photo_search_batch> matches{};
  const cJSON *item;
  cJSON_ArrayForEach(item, items) {
    const char *id = get_text(item, "id");
    if (!id || !is_immich_id(id))
      return {};
    const auto index = std::ranges::find_if(ids, [id](const AssetId &requested) {
      return std::string_view(requested.data()) == id;
    });
    if (index == ids.end())
      return {};
    auto &match = matches[index - ids.begin()];
    if (match.returned)
      return {};
    match = {true, is_timeline_photo(item), read_capture_day(item, cJSON_GetObjectItemCaseSensitive(item, "exifInfo"))};
  }
  return matches;
}

std::string offline_source_statistics_body(const PhotoSource &source, const PhotoFilters &filters,
                                           ImmichSearchApi api, CaptureDateRange dates) {
  const auto search = make_offline_source_search(1, source, filters, api, 1, {}, dates);
  const auto request = parse_json(search.body);
  if (!request)
    return {};
  cJSON_DeleteItemFromObjectCaseSensitive(request.get(), "page");
  cJSON_DeleteItemFromObjectCaseSensitive(request.get(), "size");
  cJSON_DeleteItemFromObjectCaseSensitive(request.get(), "withExif");
  const std::unique_ptr<char, decltype(&cJSON_free)> body{cJSON_PrintUnformatted(request.get()), cJSON_free};
  return body ? std::string{body.get()} : std::string{};
}

uint32_t parse_search_statistics(std::string_view json) {
  const auto document = parse_json(json);
  const auto total = get_integer(document.get(), "total", 0);
  return total > 0 ? static_cast<uint32_t>(total) : 0;
}

PhotoFilterStatus photo_filter_status(const PhotoFilters &filters, ImmichSearchApi api) {
  if (!immich_filter_has_required_ids(filters.criteria))
    return PhotoFilterStatus::Incomplete;
  if (api == ImmichSearchApi::Unknown ||
      (api == ImmichSearchApi::Legacy && immich_filter_requires_v32(filters.criteria)))
    return PhotoFilterStatus::Unsupported;
  return PhotoFilterStatus::Ready;
}

ImmichFilterBranch next_photo_filter_branch(const PhotoFilters &filters, ImmichSearchApi api,
                                           uint8_t &next_group, int &next_album) {
  return select_immich_filter_branch(filters.criteria, next_group, next_album, filters.album_order, filter_generation(api));
}

bool photo_filter_uses_metadata(const ImmichFilterBranch &branch, ImmichSearchApi api) {
  return immich_filter_branch_uses_metadata_search(branch, filter_generation(api));
}

PhotoSearchRequest make_filtered_photo_search(size_t count, const PhotoFilters &filters, const ImmichFilterBranch &branch,
                                              ImmichSearchApi api, std::optional<std::chrono::sys_days> local_day,
                                              uint32_t page, bool with_location, CaptureDateRange dates,
                                              int pairing_days) {
  if (photo_filter_status(filters, api) != PhotoFilterStatus::Ready || !restrict_pairing_dates(dates, local_day, pairing_days))
    return {};
  auto criteria = filters.criteria;
  // Keep local capture-day matching exact after searching a wider UTC range.
  if (dates.from)
    criteria.taken_after = iso_day(*dates.from - std::chrono::days(1)) + "T00:00:00.000Z";
  if (dates.through)
    criteria.taken_before = iso_day(*dates.through + std::chrono::days(1)) + "T23:59:59.999Z";
  const bool paged = photo_filter_uses_metadata(branch, api);
  return {paged ? "/search/metadata" : "/search/random",
          build_immich_filter_search_body(criteria, branch, filter_generation(api), count, false, paged, page, {},
                                          local_day.has_value() || with_location),
          paged, dates};
}

PhotoSearchResult parse_photo_search(std::string_view json, size_t limit, bool paged, bool favorites_only,
                                     CaptureDateRange dates, bool exclude_favorites, PhotoOrientation orientation,
                                     ImmichSearchApi pagination_api) {
  PhotoSearchResult result;
  const auto document = parse_json(json);
  const auto *assets = paged ? cJSON_GetObjectItemCaseSensitive(document.get(), "assets") : nullptr;
  const auto *items = paged ? cJSON_GetObjectItemCaseSensitive(assets, "items") : document.get();
  if (!cJSON_IsArray(items))
    return result;

  result.next_page = paged ? next_metadata_page(assets) : 0;
  if (pagination_api != ImmichSearchApi::Unknown) {
    // A missing or malformed continuation field must never turn a truncated
    // album listing into a successfully completed replacement.
    const bool structured = pagination_api == ImmichSearchApi::Structured;
    const auto *continuation = cJSON_GetObjectItemCaseSensitive(assets, structured ? "nextCursor" : "nextPage");
    if (!cJSON_IsNull(continuation)) {
      if (structured) {
        const auto *cursor = cJSON_GetStringValue(continuation);
        if (!cursor || !*cursor || strnlen(cursor, 1025) > 1024)
          return {};
        result.next_cursor = cursor;
      } else if (!result.next_page) {
        return {};
      }
    }
    if (static_cast<size_t>(cJSON_GetArraySize(items)) > limit)
      return {};
  }
  result.valid = true;
  auto &photos = result.photos;
  photos.reserve(limit);
  const cJSON *record;
  cJSON_ArrayForEach(record, items) {
    if (photos.size() == limit)
      break;
    if (favorites_only && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "isFavorite")))
      continue;
    if (exclude_favorites && !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(record, "isFavorite")))
      continue;
    if (!is_timeline_photo(record))
      continue;
    const auto photo = read_asset(record);
    if (photo && photo->may_match_orientation(orientation) && dates.includes(photo->metadata.capture_day) &&
        std::none_of(photos.begin(), photos.end(), [&](const ImmichPhoto &prev) { return prev.id == photo->id; }))
      photos.push_back(*photo);
  }
  return result;
}

std::optional<ImmichPhoto> parse_photo_asset(std::string_view json) {
  const auto record = parse_json(json);
  const auto *type = get_text(record.get(), "type");
  if (!type || std::string_view(type) != "IMAGE")
    return {};
  return read_asset(record.get());
}

std::string memory_request_path(std::chrono::sys_days date, unsigned index) {
  const int step = (index + 1) / 2;
  const auto offset = std::chrono::days(index % 2 ? -step : step);
  return "/memories?type=on_this_day&for=" + iso_day(date + offset);
}

bool is_portrait_companion(const ImmichPhoto &primary, const ImmichPhoto &candidate, int pairing_days) {
  return candidate.id != primary.id && candidate.portrait &&
         (pairing_days == portrait_pairing_any_time ||
          (primary.metadata.capture_day && candidate.metadata.capture_day &&
           std::chrono::abs(*candidate.metadata.capture_day - *primary.metadata.capture_day) <= std::chrono::days{pairing_days}));
}

bool can_start_portrait_pair(const ImmichPhoto &photo, int pairing_days) {
  return (photo.metadata.capture_day || pairing_days == portrait_pairing_any_time) &&
         (!photo.orientation_known || photo.portrait);
}

bool can_play_with_required_pairs(const ImmichPhoto &photo, PhotoOrientation orientation, int pairing_days) {
  return (orientation != PhotoOrientation::Portrait && photo.may_match_orientation(PhotoOrientation::Landscape)) ||
         (orientation != PhotoOrientation::Landscape && can_start_portrait_pair(photo, pairing_days));
}

std::optional<size_t> find_pair_or_landscape_seed(std::span<const ImmichPhoto> photos, int pairing_days,
                                                  const AssetId &exclude, PhotoOrientation orientation) {
  // Match the pending queue's back-to-front preference among photos that
  // can be tried with no additional metadata request.
  for (size_t i = photos.size(); i > 0; --i) {
    const auto &seed = photos[i - 1];
    if (seed.id == exclude)
      continue;
    if (orientation != PhotoOrientation::Portrait && seed.orientation_known && !seed.portrait)
      return i - 1;
    if (orientation != PhotoOrientation::Landscape && seed.portrait &&
        std::any_of(photos.begin(), photos.end(), [&](const ImmichPhoto &candidate) {
          return candidate.id != exclude && is_portrait_companion(seed, candidate, pairing_days);
        }))
      return i - 1;
  }
  return {};
}

}  // namespace espframe::native
