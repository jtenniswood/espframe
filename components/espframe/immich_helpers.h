#pragma once
#include "date_utils.h"
#include "esp_random.h"
#include "immich_filter_config.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef USE_JSON
#include "esphome/components/json/json_util.h"
#endif

static constexpr uint16_t ZOOM_IDENTITY = 256;
static constexpr uint16_t IMMICH_ALBUM_PAGE_SIZE = 16;
static constexpr uint16_t IMMICH_METADATA_PAGE_SIZE = 5;
static constexpr uint16_t IMMICH_RANDOM_POOL_SIZE = 6;
static constexpr uint16_t IMMICH_COMPANION_SEARCH_SIZE = 20;
static constexpr uint8_t IMMICH_CAPABILITY_DISCOVERY_MAX_ATTEMPTS = 3;
static constexpr uint8_t IMMICH_MEMORY_RETRY_LIMIT = 8;
// Refresh server-derived counts so album additions and removals become visible
// without sacrificing the request savings across normal slideshow advances.
static constexpr uint32_t IMMICH_METADATA_COUNT_CACHE_TTL_MS = 15UL * 60UL * 1000UL;
// Sixteen midpoint probes reduce a 10,000-page upper bound below one page,
// covering very sparse date-filtered albums without a first-page bias.
static constexpr uint8_t MAX_EMPTY_METADATA_PAGE_PROBES = 16;

inline std::vector<std::string> split_uuid_csv(const std::string &csv);
inline std::vector<std::string> split_valid_uuid_csv(const std::string &csv);
inline size_t count_valid_uuids_up_to(std::string_view csv, size_t limit);
inline bool has_valid_uuid(std::string_view csv) { return count_valid_uuids_up_to(csv, 1) != 0; }
inline std::string pick_one_uuid_from_csv(const std::string &csv);
inline std::string pick_album_id_for_metadata_search(const std::string &csv,
                                                     const std::string &album_order,
                                                     int &next_index);
inline std::string build_uuid_json_array(const std::string &csv);
inline std::string build_valid_uuid_json_array(const std::string &csv);
inline std::string valid_uuid_csv(const std::string &csv);

struct ImmichMetadataCountCacheEntry {
  std::string key;
  uint32_t total = 0;
  bool count_is_upper_bound = false;
  uint32_t cached_at_ms = 0;
};

enum class ImmichApiGeneration : uint8_t {
  V31_FLAT = 0,
  V32_STRUCTURED = 1,
};

inline bool immich_matching_is_all(const std::string &value) {
  return value.rfind("All selected", 0) == 0;
}

inline bool parse_immich_semver(const std::string &value, int *major, int *minor, int *patch) {
  if (major == nullptr || minor == nullptr || patch == nullptr) return false;
  int parsed_major = 0;
  int parsed_minor = 0;
  int parsed_patch = 0;
  char trailing = '\0';
  if (std::sscanf(value.c_str(), "%d.%d.%d%c", &parsed_major, &parsed_minor, &parsed_patch,
                  &trailing) != 3) {
    return false;
  }
  if (parsed_major < 0 || parsed_minor < 0 || parsed_patch < 0) return false;
  *major = parsed_major;
  *minor = parsed_minor;
  *patch = parsed_patch;
  return true;
}

inline ImmichApiGeneration immich_api_generation_for_version(const std::string &version) {
  int major = 0;
  int minor = 0;
  int patch = 0;
  if (!parse_immich_semver(version, &major, &minor, &patch)) {
    return ImmichApiGeneration::V31_FLAT;
  }
  if (major > 3 || (major == 3 && minor >= 2)) return ImmichApiGeneration::V32_STRUCTURED;
  return ImmichApiGeneration::V31_FLAT;
}

inline std::string immich_json_escape(const std::string &value) {
  static const char hex[] = "0123456789abcdef";
  std::string escaped;
  escaped.reserve(value.size() + 8);
  for (unsigned char c : value) {
    switch (c) {
      case '"': escaped += "\\\""; break;
      case '\\': escaped += "\\\\"; break;
      case '\b': escaped += "\\b"; break;
      case '\f': escaped += "\\f"; break;
      case '\n': escaped += "\\n"; break;
      case '\r': escaped += "\\r"; break;
      case '\t': escaped += "\\t"; break;
      default:
        if (c < 0x20) {
          escaped += "\\u00";
          escaped += hex[(c >> 4) & 0x0f];
          escaped += hex[c & 0x0f];
        } else {
          escaped.push_back(static_cast<char>(c));
        }
    }
  }
  return escaped;
}

inline bool immich_filter_requires_v32(const ImmichFilterConfig &config) {
  const auto albums = config.albums_enabled ? count_valid_uuids_up_to(config.album_ids, 2) : 0;
  const auto people = config.people_enabled ? count_valid_uuids_up_to(config.person_ids, 2) : 0;
  const auto tags = config.tags_enabled ? count_valid_uuids_up_to(config.tag_ids, 2) : 0;
  const bool all_albums_requires_structured = albums > 1 && immich_matching_is_all(config.album_matching);
  const uint8_t enabled_group_count = (albums != 0) + (people != 0) + (tags != 0);
  const bool intersects_enabled_groups =
      config.inclusion_matching != "Match any enabled group" && enabled_group_count > 1;
  // Flat search treats multiple person/tag IDs as all-of. A compound filter
  // therefore needs structured `any` predicates to preserve its configured
  // meaning instead of sampling an arbitrary cross-group combination.
  const bool compound_any_requires_structured = intersects_enabled_groups &&
      ((people > 1 && !immich_matching_is_all(config.person_matching)) ||
       (tags > 1 && !immich_matching_is_all(config.tag_matching)));
  return all_albums_requires_structured || compound_any_requires_structured ||
         (config.rating_enabled && config.minimum_rating > 0) ||
         (config.albums_enabled && has_valid_uuid(config.excluded_album_ids)) ||
         (config.people_enabled && has_valid_uuid(config.excluded_person_ids)) ||
         (config.tags_enabled && has_valid_uuid(config.excluded_tag_ids));
}

inline bool immich_filter_location_is_valid(const ImmichFilterConfig &config) {
  // Immich treats country, state, and city as independent exact predicates.
  // Do not impose a geographic hierarchy that the API does not require.
  (void) config;
  return true;
}

inline bool immich_filter_has_required_ids(const ImmichFilterConfig &config) {
  // Shared albums always require an inclusion list. An exclusion-only search
  // would otherwise display unshared and unfiled photos.
  if (config.shared_albums_only && !has_valid_uuid(config.album_ids)) return false;
  if (config.albums_enabled && !config.shared_albums_only && !has_valid_uuid(config.album_ids) &&
      !has_valid_uuid(config.excluded_album_ids)) return false;
  if (config.people_enabled && !has_valid_uuid(config.person_ids) &&
      !has_valid_uuid(config.excluded_person_ids)) return false;
  if (config.tags_enabled && !has_valid_uuid(config.tag_ids) &&
      !has_valid_uuid(config.excluded_tag_ids)) return false;
  return true;
}

inline bool immich_filter_has_missing_enabled_ids(const ImmichFilterConfig &config) {
  return !immich_filter_has_required_ids(config);
}

inline bool immich_filter_can_use_album_asset_count(
    const ImmichFilterConfig &config, const ImmichFilterBranch &branch) {
  // The album endpoint reports the whole album and cannot account for search
  // predicates. Its assetCount is therefore useful only when the active branch
  // is a single album with no additional server-side filters.
  return count_valid_uuids_up_to(branch.album_ids, 2) == 1 &&
         !has_valid_uuid(branch.person_ids) &&
         !has_valid_uuid(branch.tag_ids) &&
         (!config.favorites_enabled || config.favorite_mode == "Any") &&
         (!config.rating_enabled || config.minimum_rating == 0) &&
         config.taken_after.empty() && config.taken_before.empty() &&
         (!config.location_enabled ||
          (config.city.empty() && config.state.empty() && config.country.empty())) &&
         (!config.albums_enabled || !has_valid_uuid(config.excluded_album_ids)) &&
         (!config.people_enabled || !has_valid_uuid(config.excluded_person_ids)) &&
         (!config.tags_enabled || !has_valid_uuid(config.excluded_tag_ids));
}

inline std::vector<std::string> immich_enabled_inclusion_groups(const ImmichFilterConfig &config) {
  std::vector<std::string> groups;
  if (config.albums_enabled && has_valid_uuid(config.album_ids)) groups.push_back("Album");
  if (config.people_enabled && has_valid_uuid(config.person_ids)) groups.push_back("Person");
  if (config.tags_enabled && has_valid_uuid(config.tag_ids)) groups.push_back("Tag");
  return groups;
}

inline ImmichFilterBranch select_immich_filter_branch(const ImmichFilterConfig &config,
                                                       uint8_t &next_group_index,
                                                       int &next_album_index,
                                                       const std::string &album_order,
                                                       ImmichApiGeneration generation) {
  ImmichFilterBranch branch;
  auto groups = immich_enabled_inclusion_groups(config);
  if (groups.empty()) return branch;
  if (config.inclusion_matching != "Match any enabled group") {
    branch.group = "All";
  } else {
    if (next_group_index >= groups.size()) next_group_index = 0;
    branch.group = groups[next_group_index];
    next_group_index = static_cast<uint8_t>((next_group_index + 1) % groups.size());
  }

  const bool use_albums = branch.group == "All" || branch.group == "Album";
  const bool use_people = branch.group == "All" || branch.group == "Person";
  const bool use_tags = branch.group == "All" || branch.group == "Tag";
  // Structured search can represent complete "any" sets when several groups
  // must intersect. Keep the full people/tag predicates for that request, but
  // retain a single album choice so random album sampling remains balanced and
  // the exact album can be reused for portrait pairing.
  const bool preserve_any_ids = generation == ImmichApiGeneration::V32_STRUCTURED &&
      branch.group == "All";
  if (use_albums && config.albums_enabled) {
    if (immich_matching_is_all(config.album_matching)) {
      branch.album_ids = valid_uuid_csv(config.album_ids);
    } else {
      branch.album_ids = pick_album_id_for_metadata_search(valid_uuid_csv(config.album_ids), album_order,
                                                            next_album_index);
    }
  }
  if (use_people && config.people_enabled) {
    branch.person_ids = (immich_matching_is_all(config.person_matching) || preserve_any_ids)
      ? valid_uuid_csv(config.person_ids) : pick_one_uuid_from_csv(valid_uuid_csv(config.person_ids));
  }
  if (use_tags && config.tags_enabled) {
    branch.tag_ids = (immich_matching_is_all(config.tag_matching) || preserve_any_ids)
      ? valid_uuid_csv(config.tag_ids) : pick_one_uuid_from_csv(valid_uuid_csv(config.tag_ids));
  }
  return branch;
}

inline bool retry_next_any_selected_id(const ImmichFilterConfig &config,
                                       ImmichApiGeneration generation,
                                       uint8_t &empty_id_attempts,
                                       ImmichFilterBranch &branch) {
  auto retry_group = [&](const std::string &configured, const std::string &matching,
                         std::string &selected) {
    if (immich_matching_is_all(matching)) return false;
    const auto ids = split_valid_uuid_csv(configured);
    const auto selected_ids = split_valid_uuid_csv(selected);
    if (ids.size() < 2 || selected_ids.size() != 1) return false;
    if (generation == ImmichApiGeneration::V32_STRUCTURED) {
      selected = valid_uuid_csv(configured);
      empty_id_attempts = 1;
      return true;
    }
    if (++empty_id_attempts >= ids.size()) {
      empty_id_attempts = 0;
      return false;
    }
    auto current = std::find(ids.begin(), ids.end(), selected_ids.front());
    const size_t current_index = current == ids.end()
      ? 0 : static_cast<size_t>(std::distance(ids.begin(), current));
    selected = ids[(current_index + 1) % ids.size()];
    return true;
  };
  if (retry_group(config.album_ids, config.album_matching, branch.album_ids)) return true;
  if (retry_group(config.person_ids, config.person_matching, branch.person_ids)) return true;
  if (retry_group(config.tag_ids, config.tag_matching, branch.tag_ids)) return true;
  empty_id_attempts = 0;
  return false;
}

inline bool immich_filter_branch_uses_album(const ImmichFilterBranch &branch) {
  return has_valid_uuid(branch.album_ids);
}

inline bool immich_filter_branch_uses_legacy_metadata_search(
    const ImmichFilterBranch &branch, ImmichApiGeneration generation) {
  return generation == ImmichApiGeneration::V31_FLAT &&
         immich_filter_branch_uses_album(branch);
}

inline bool immich_filter_branch_uses_metadata_search(
    const ImmichFilterBranch &branch, ImmichApiGeneration generation) {
  // Legacy album metadata search authorizes the album before returning assets,
  // so it includes shared-album contributors. Structured Immich random search
  // uses the same authorized scope and avoids walking cursor pages to reach a
  // randomly selected ordinal.
  return immich_filter_branch_uses_legacy_metadata_search(branch, generation);
}

inline void immich_append_json_field(std::string &body, bool &has_field,
                                     const std::string &key, const std::string &value) {
  if (has_field) body += ",";
  body += "\"" + key + "\":" + value;
  has_field = true;
}

inline std::string build_immich_filter_search_body(
    const ImmichFilterConfig &config, const ImmichFilterBranch &branch,
    ImmichApiGeneration generation, uint16_t size, bool with_people,
    bool metadata_search = false, uint32_t page = 1,
    const std::string &cursor = "", bool with_exif = true) {
  if (size == 0) size = 1;
  if (page == 0) page = 1;
  std::string body = "{";
  bool root_field = false;
  if (metadata_search && generation == ImmichApiGeneration::V31_FLAT) {
    immich_append_json_field(body, root_field, "page", std::to_string(page));
  } else if (metadata_search && generation == ImmichApiGeneration::V32_STRUCTURED && !cursor.empty()) {
    immich_append_json_field(body, root_field, "cursor", "\"" + immich_json_escape(cursor) + "\"");
  }
  immich_append_json_field(body, root_field, "size", std::to_string(size));
  if (with_exif) immich_append_json_field(body, root_field, "withExif", "true");
  if (with_people) immich_append_json_field(body, root_field, "withPeople", "true");

  if (generation == ImmichApiGeneration::V31_FLAT) {
    immich_append_json_field(body, root_field, "type", "\"IMAGE\"");
    immich_append_json_field(body, root_field, "visibility", "\"timeline\"");
    if (config.favorites_enabled && config.favorite_mode == "Favorites only") {
      immich_append_json_field(body, root_field, "isFavorite", "true");
    } else if (config.favorites_enabled && config.favorite_mode == "Exclude favorites") {
      immich_append_json_field(body, root_field, "isFavorite", "false");
    }
    if (!config.taken_after.empty()) immich_append_json_field(body, root_field, "takenAfter", "\"" + immich_json_escape(config.taken_after) + "\"");
    if (!config.taken_before.empty()) immich_append_json_field(body, root_field, "takenBefore", "\"" + immich_json_escape(config.taken_before) + "\"");
    if (config.location_enabled && !config.country.empty()) immich_append_json_field(body, root_field, "country", "\"" + immich_json_escape(config.country) + "\"");
    if (config.location_enabled && !config.state.empty()) immich_append_json_field(body, root_field, "state", "\"" + immich_json_escape(config.state) + "\"");
    if (config.location_enabled && !config.city.empty()) immich_append_json_field(body, root_field, "city", "\"" + immich_json_escape(config.city) + "\"");
    if (!branch.album_ids.empty()) immich_append_json_field(body, root_field, "albumIds", build_valid_uuid_json_array(branch.album_ids));
    if (!branch.person_ids.empty()) immich_append_json_field(body, root_field, "personIds", build_valid_uuid_json_array(branch.person_ids));
    if (!branch.tag_ids.empty()) immich_append_json_field(body, root_field, "tagIds", build_valid_uuid_json_array(branch.tag_ids));
  } else {
    std::string filter = "{";
    bool filter_field = false;
    auto eq_string = [](const std::string &value) { return "{\"eq\":\"" + immich_json_escape(value) + "\"}"; };
    immich_append_json_field(filter, filter_field, "type", eq_string("IMAGE"));
    immich_append_json_field(filter, filter_field, "visibility", eq_string("timeline"));
    if (config.favorites_enabled && config.favorite_mode == "Favorites only") immich_append_json_field(filter, filter_field, "isFavorite", "{\"eq\":true}");
    else if (config.favorites_enabled && config.favorite_mode == "Exclude favorites") immich_append_json_field(filter, filter_field, "isFavorite", "{\"eq\":false}");
    if (config.rating_enabled && config.minimum_rating > 0) immich_append_json_field(filter, filter_field, "rating", "{\"gte\":" + std::to_string(config.minimum_rating) + "}");
    if (!config.taken_after.empty() || !config.taken_before.empty()) {
      std::string range = "{";
      bool range_field = false;
      if (!config.taken_after.empty()) immich_append_json_field(range, range_field, "gte", "\"" + immich_json_escape(config.taken_after) + "\"");
      if (!config.taken_before.empty()) immich_append_json_field(range, range_field, "lte", "\"" + immich_json_escape(config.taken_before) + "\"");
      range += "}";
      immich_append_json_field(filter, filter_field, "takenAt", range);
    }
    if (config.location_enabled && !config.country.empty()) immich_append_json_field(filter, filter_field, "country", eq_string(config.country));
    if (config.location_enabled && !config.state.empty()) immich_append_json_field(filter, filter_field, "state", eq_string(config.state));
    if (config.location_enabled && !config.city.empty()) immich_append_json_field(filter, filter_field, "city", eq_string(config.city));
    auto append_ids = [&](const std::string &key, const std::string &included,
                          const std::string &excluded, bool enabled) {
      if (!enabled) return;
      std::string predicate = "{";
      bool predicate_field = false;
      if (!included.empty()) {
        const bool all = (key == "albumIds" && immich_matching_is_all(config.album_matching)) ||
                         (key == "personIds" && immich_matching_is_all(config.person_matching)) ||
                         (key == "tagIds" && immich_matching_is_all(config.tag_matching));
        immich_append_json_field(predicate, predicate_field, all ? "all" : "any",
                                 build_valid_uuid_json_array(included));
      }
      if (!excluded.empty()) immich_append_json_field(predicate, predicate_field, "none", build_valid_uuid_json_array(excluded));
      predicate += "}";
      if (predicate_field) immich_append_json_field(filter, filter_field, key, predicate);
    };
    append_ids("albumIds", branch.album_ids, config.excluded_album_ids, config.albums_enabled);
    append_ids("personIds", branch.person_ids, config.excluded_person_ids, config.people_enabled);
    append_ids("tagIds", branch.tag_ids, config.excluded_tag_ids, config.tags_enabled);
    filter += "}";
    immich_append_json_field(body, root_field, "filter", filter);
  }
  body += "}";
  return body;
}

inline std::string build_immich_filter_statistics_body(
    const ImmichFilterConfig &config, const ImmichFilterBranch &branch,
    ImmichApiGeneration generation) {
  std::string body = build_immich_filter_search_body(
      config, branch, generation, 1, false, false, 1);
  const std::string search_only = "\"size\":1,\"withExif\":true,";
  size_t position = body.find(search_only);
  if (position != std::string::npos) body.erase(position, search_only.size());
  return body;
}

// Owns the complete state of the Immich request pipeline. Keeping these values
// together makes reset, retry, and cooldown transitions atomic instead of
// relying on loosely related YAML globals being updated in the right order.
struct ImmichRequestState {
  int api_retries = 0;
  int last_http_status = 0;
  int consecutive_failures = 0;
  uint32_t failure_window_started_ms = 0;
  uint32_t retry_delay_ms = 2000;
  uint32_t retry_cooldown_until_ms = 0;

  bool memory_fallback = false;
  std::string memory_asset_id;
  std::vector<std::string> memory_rejected_asset_ids;
  int memory_window_offset = -2;
  int memory_window_radius = 2;
  int memory_image_count = 0;
  bool memory_waiting_for_time = false;
  bool memory_asset_loaded = false;
  bool memory_request_failed = false;

  std::string metadata_album_id;
  std::string metadata_person_id;
  std::string metadata_tag_ids;
  int metadata_page = 1;
  int metadata_page_size = 1;
  std::string metadata_cursor;
  uint32_t metadata_cursor_page = 1;
  uint32_t metadata_max_page = 1;
  uint8_t metadata_empty_page_probes = 0;
  bool metadata_page_bound_is_upper = false;
  bool metadata_page1_fallback_attempted = false;
  uint32_t metadata_bypass_until_ms = 0;
  int album_order_index = 0;
  std::string metadata_count_cache_key;
  bool metadata_count_cache_hit = false;
  std::vector<ImmichMetadataCountCacheEntry> metadata_count_cache;
  bool candidate_pool_hit = false;
  std::string candidate_pool_source_filter_id;
  std::string filter_scope_asset_id;
  std::string filter_scope_tag_ids;
  int filter_scope_slot = -1;
  uint32_t filter_scope_generation = 0;
  uint32_t photo_source_generation = 0;
  uint32_t random_request_generation = 0;
  uint32_t memory_request_generation = 0;
  uint32_t memory_source_generation = 0;
  std::string server_version;
  ImmichApiGeneration api_generation = ImmichApiGeneration::V31_FLAT;
  bool server_version_discovered = false;
  uint8_t capability_discovery_failures = 0;
  uint8_t inclusion_group_index = 0;
  uint8_t empty_branch_attempts = 0;
  uint8_t empty_id_attempts = 0;
  bool reuse_active_filter_branch = false;
  bool filter_apply_pending = false;
  ImmichFilterBranch active_filter_branch;

  void reset() {
    uint32_t next_photo_source_generation = this->photo_source_generation + 1;
    *this = ImmichRequestState{};
    this->photo_source_generation = next_photo_source_generation;
  }

  void invalidate_photo_source_requests() { this->photo_source_generation++; }

  void begin_random_request() {
    this->random_request_generation = this->photo_source_generation;
  }

  bool random_request_is_current() const {
    return this->random_request_generation == this->photo_source_generation;
  }

  void begin_memory_search(int window_radius_days = 2, bool reset_rejected = true) {
    this->memory_request_generation++;
    this->memory_source_generation = this->photo_source_generation;
    this->memory_fallback = false;
    this->memory_asset_id.clear();
    if (reset_rejected) this->memory_rejected_asset_ids.clear();
    this->memory_window_radius = std::max(0, std::min(window_radius_days, 7));
    this->memory_window_offset = -this->memory_window_radius;
    this->memory_image_count = 0;
    this->memory_waiting_for_time = false;
    this->memory_asset_loaded = false;
    this->memory_request_failed = false;
  }

  bool memory_request_is_current() const {
    return this->memory_source_generation == this->photo_source_generation;
  }

  bool memory_request_is_current(uint32_t request_generation) const {
    return request_generation == this->memory_request_generation &&
           this->memory_source_generation == this->photo_source_generation;
  }

  void begin_filter_scope_request(int slot, const std::string &asset_id,
                                  const std::string &tag_ids) {
    this->filter_scope_slot = slot;
    this->filter_scope_asset_id = asset_id;
    this->filter_scope_tag_ids = tag_ids;
    this->filter_scope_generation = this->photo_source_generation;
  }

  bool filter_scope_request_pending() const {
    return this->filter_scope_slot >= 0 && this->filter_scope_slot <= 2 &&
           !this->filter_scope_asset_id.empty();
  }

  bool filter_scope_request_is_current() const {
    return this->filter_scope_request_pending() &&
           this->filter_scope_generation == this->photo_source_generation;
  }

  void clear_filter_scope_request() {
    this->filter_scope_asset_id.clear();
    this->filter_scope_tag_ids.clear();
    this->filter_scope_slot = -1;
    this->filter_scope_generation = 0;
  }

  bool prepare_any_id_retry(const ImmichFilterConfig &config) {
    if (!retry_next_any_selected_id(
          config, this->api_generation, this->empty_id_attempts,
          this->active_filter_branch)) return false;
    this->reuse_active_filter_branch = true;
    return true;
  }

  void register_capability_discovery_success() {
    this->server_version_discovered = true;
    this->capability_discovery_failures = 0;
  }

  bool register_capability_discovery_failure() {
    if (this->capability_discovery_failures < IMMICH_CAPABILITY_DISCOVERY_MAX_ATTEMPTS) {
      this->capability_discovery_failures++;
    }
    const bool fallback_ready =
        this->capability_discovery_failures >= IMMICH_CAPABILITY_DISCOVERY_MAX_ATTEMPTS;
    // This flag means capability resolution is complete. A bounded fallback is
    // complete too, and prevents invalid photo settings from restarting version
    // discovery every time their readiness check retries.
    this->server_version_discovered = fallback_ready;
    return fallback_ready;
  }

  // Kept for the photo-source flush path. Album pagination no longer has a
  // statistics fallback cache, but applying a source must still clear its
  // in-progress page-bound probes.
  void reset_album_metadata_fallbacks() {
    this->metadata_cursor.clear();
    this->metadata_max_page = 1;
    this->metadata_empty_page_probes = 0;
    this->metadata_page_bound_is_upper = false;
    this->metadata_page1_fallback_attempted = false;
    this->metadata_count_cache.clear();
    this->metadata_count_cache_key.clear();
    this->metadata_count_cache_hit = false;
  }

  bool find_metadata_count(const std::string &key, uint32_t now_ms, uint32_t *total,
                           bool *count_is_upper_bound) const {
    if (total == nullptr || count_is_upper_bound == nullptr) return false;
    for (const auto &entry : this->metadata_count_cache) {
      if (entry.key != key) continue;
      if ((now_ms - entry.cached_at_ms) >= IMMICH_METADATA_COUNT_CACHE_TTL_MS) return false;
      *total = entry.total;
      *count_is_upper_bound = entry.count_is_upper_bound;
      return entry.total > 0;
    }
    return false;
  }

  void remember_metadata_count(const std::string &key, uint32_t total,
                               bool count_is_upper_bound, uint32_t now_ms) {
    if (key.empty() || total == 0) return;
    for (auto &entry : this->metadata_count_cache) {
      if (entry.key != key) continue;
      entry.total = total;
      entry.count_is_upper_bound = count_is_upper_bound;
      entry.cached_at_ms = now_ms;
      return;
    }
    // Keep this cache deliberately small and FIFO. A miss costs one count
    // request but never changes the selected photos.
    if (this->metadata_count_cache.size() >= 12) {
      this->metadata_count_cache.erase(this->metadata_count_cache.begin());
    }
    this->metadata_count_cache.push_back({key, total, count_is_upper_bound, now_ms});
  }

  bool advance_memory_window() {
    this->memory_window_offset++;
    return this->memory_window_offset <= this->memory_window_radius;
  }

  // Reservoir sampling (Algorithm R, k=1): keep one candidate and replace it with
  // probability 1/n as each asset is seen. Collecting every id first and indexing
  // into the collection afterwards needs memory proportional to the window size —
  // a five-day window can hold several hundred assets, which is a ~15kB string
  // grown by repeated reallocation, and each reallocation needs the old and new
  // buffers alive at the same time. That aborts on devices whose largest free
  // internal-DRAM block is smaller than the pair. This is O(1) and picks
  // uniformly, exactly as selecting a random index into the full list did.
  bool reject_memory_asset(const std::string &asset_id) {
    if (asset_id.empty()) return false;
    if (std::find(this->memory_rejected_asset_ids.begin(), this->memory_rejected_asset_ids.end(), asset_id) !=
        this->memory_rejected_asset_ids.end()) return false;
    if (this->memory_rejected_asset_ids.size() >= IMMICH_MEMORY_RETRY_LIMIT) return false;
    this->memory_rejected_asset_ids.push_back(asset_id);
    return true;
  }

  void add_memory_image(const std::string &asset_id, bool orientation_matches = true) {
    if (asset_id.empty()) return;
    if (!orientation_matches) return;
    if (std::find(this->memory_rejected_asset_ids.begin(), this->memory_rejected_asset_ids.end(), asset_id) !=
        this->memory_rejected_asset_ids.end()) return;
    this->memory_image_count++;
    if (esp_random() % static_cast<uint32_t>(this->memory_image_count) == 0) {
      this->memory_asset_id = asset_id;
    }
  }

  bool cooldown_active(uint32_t now_ms) const {
    return this->retry_cooldown_until_ms != 0 && now_ms < this->retry_cooldown_until_ms;
  }

  void pause_for(uint32_t now_ms, uint32_t duration_ms) {
    this->retry_cooldown_until_ms = now_ms + duration_ms;
  }

  uint32_t register_fetch_failure(uint32_t now_ms) {
    this->api_retries = 0;
    this->record_failure_(now_ms);
    uint32_t cooldown_ms = 3000;
    if (this->consecutive_failures >= 3) cooldown_ms = 7000;
    if (this->consecutive_failures >= 6) cooldown_ms = 15000;
    this->pause_for(now_ms, cooldown_ms);
    return cooldown_ms;
  }

  uint32_t register_download_failure(uint32_t now_ms) {
    this->record_failure_(now_ms);
    uint32_t cooldown_ms = 5000;
    if (this->consecutive_failures >= 4) cooldown_ms = 10000;
    if (this->consecutive_failures >= 8) cooldown_ms = 20000;
    this->pause_for(now_ms, cooldown_ms);
    return cooldown_ms;
  }

  void register_success() {
    this->api_retries = 0;
    this->clear_failures();
    this->retry_delay_ms = 2000;
    this->retry_cooldown_until_ms = 0;
    this->metadata_max_page = 1;
    this->metadata_cursor.clear();
    this->metadata_empty_page_probes = 0;
    this->metadata_page_bound_is_upper = false;
    this->metadata_page1_fallback_attempted = false;
  }

  int register_request_error() { return ++this->api_retries; }

  bool retry_available(int max_retries) const { return this->api_retries < max_retries; }

  void clear_http_status() { this->last_http_status = 0; }

  void clear_failures() {
    this->last_http_status = 0;
    this->consecutive_failures = 0;
    this->failure_window_started_ms = 0;
  }

  void note_http_failure(int status, uint32_t now_ms) {
    this->last_http_status = status;
    if (this->failure_window_started_ms == 0) this->failure_window_started_ms = now_ms;
  }

  void reset_retries_and_pause(uint32_t now_ms, uint32_t cooldown_ms = 30000) {
    this->api_retries = 0;
    this->pause_for(now_ms, cooldown_ms);
  }

  uint32_t prepare_retry_delay() {
    uint32_t delay_ms = 2000;
    if (this->api_retries >= 2) delay_ms = 5000;
    if (this->api_retries >= 3) delay_ms = 10000;
    if (this->consecutive_failures >= 5 && delay_ms < 10000) delay_ms = 10000;
    this->retry_delay_ms = delay_ms;
    return delay_ms;
  }

  void record_http_failure(int status, uint32_t now_ms, uint32_t cooldown_ms = 30000) {
    this->note_http_failure(status, now_ms);
    this->pause_for(now_ms, cooldown_ms);
  }

 private:
  void record_failure_(uint32_t now_ms) {
    this->consecutive_failures++;
    if (this->failure_window_started_ms == 0) this->failure_window_started_ms = now_ms;
  }
};

inline bool parse_immich_server_version(const std::string &body, std::string *version,
                                        ImmichApiGeneration *generation) {
  if (version == nullptr || generation == nullptr) return false;
  auto read_number = [&](const char *name) {
    std::string key = "\"" + std::string(name) + "\"";
    size_t position = body.find(key);
    if (position == std::string::npos) return -1;
    position = body.find(':', position + key.size());
    if (position == std::string::npos) return -1;
    position++;
    while (position < body.size() && (body[position] == ' ' || body[position] == '\t')) position++;
    if (position >= body.size() || body[position] < '0' || body[position] > '9') return -1;
    int result = 0;
    while (position < body.size() && body[position] >= '0' && body[position] <= '9') {
      result = result * 10 + (body[position] - '0');
      position++;
    }
    return result;
  };
  int major = read_number("major");
  int minor = read_number("minor");
  int patch = read_number("patch");
  if (major < 0 || minor < 0 || patch < 0) return false;
  *version = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
  *generation = immich_api_generation_for_version(*version);
  return true;
}

inline std::string legacy_source_for_filter(const ImmichFilterConfig &config) {
  if (config.favorites_enabled && config.favorite_mode == "Favorites only" && !config.albums_enabled &&
      !config.people_enabled && !config.tags_enabled && config.minimum_rating == 0 &&
      !config.rating_enabled && !config.location_enabled &&
      config.excluded_album_ids.empty() && config.excluded_person_ids.empty() &&
      config.excluded_tag_ids.empty()) return "Favorites";
  if ((config.favorites_enabled && config.favorite_mode != "Any") ||
      (config.rating_enabled && config.minimum_rating != 0) || config.location_enabled ||
      (config.albums_enabled && !config.excluded_album_ids.empty()) ||
      (config.people_enabled && !config.excluded_person_ids.empty()) ||
      (config.tags_enabled && !config.excluded_tag_ids.empty())) return "Custom";
  int enabled = static_cast<int>(config.albums_enabled) + static_cast<int>(config.people_enabled) +
                static_cast<int>(config.tags_enabled);
  if (enabled == 0) return "All Photos";
  if (enabled != 1 || config.inclusion_matching == "Match any enabled group") return "Custom";
  if (config.albums_enabled) return "Album";
  if (config.people_enabled) return "Person";
  if (config.tags_enabled) return "Tag";
  return "Custom";
}

inline void apply_legacy_source_to_filter(const std::string &source,
                                          ImmichFilterConfig *config,
                                          bool *memories_notice = nullptr) {
  if (config == nullptr) return;
  config->albums_enabled = source == "Album";
  config->people_enabled = source == "Person";
  config->tags_enabled = source == "Tag";
  config->favorites_enabled = source == "Favorites";
  config->rating_enabled = false;
  config->location_enabled = false;
  config->inclusion_matching = "Match all enabled groups";
  config->favorite_mode = source == "Favorites" ? "Favorites only" : "Any";
  config->minimum_rating = 0;
  config->city.clear();
  config->state.clear();
  config->country.clear();
  config->excluded_album_ids.clear();
  config->excluded_person_ids.clear();
  config->excluded_tag_ids.clear();
  if (memories_notice != nullptr && source == "Memories") *memories_notice = true;
}

struct ImmichAssetMeta {
  // Normalized subset of the Immich asset response used by the slideshow UI.
  // Keeping a compact struct avoids spreading JSON field names through YAML
  // lambdas.
  std::string asset_id, image_url, date, location, person;
  std::string datetime;  // localDateTime from asset, for slot display
  std::string filter_album_ids, filter_person_ids, filter_tag_ids;
  int year = 0, month = 0, day = 0;
  bool is_portrait = false;
  bool orientation_known = false;
  uint16_t zoom = ZOOM_IDENTITY;
};

// ============================================================================
// Immich search body builder
// ============================================================================
// Builds the JSON POST body for /api/search/random with optional filters
// for favorites, albums, people, and tags. The `extra` parameter allows injecting
// additional JSON fields (e.g. takenAfter/takenBefore for companion search).

struct ImmichDateRange {
  std::string from;
  std::string to;
  bool relative_skipped_for_invalid_time = false;
};

inline void apply_immich_date_range(ImmichFilterConfig &config,
                                    const ImmichDateRange &range) {
  config.taken_after = range.from.empty()
      ? "" : range.from + "T00:00:00.000Z";
  config.taken_before = range.to.empty()
      ? "" : range.to + "T23:59:59.999Z";
}

struct ImmichTimelineBucketChoice {
  std::string time_bucket;
  uint32_t count = 0;
  uint32_t page = 1;
};

struct ImmichTimelineBucketInfo {
  std::string time_bucket;
  uint32_t count = 0;
};

struct ImmichTimelineAssetCandidate {
  std::string asset_id;
  bool is_image = true;
  bool has_ratio = false;
  float ratio = 0.0f;
};

struct ImmichPortraitCompanionCandidate {
  std::string asset_id;
  std::string datetime;
  bool is_portrait = false;
};

inline int immich_days_in_month(int year, int month) {
  static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  if (month == 2) {
    bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
    return leap ? 29 : 28;
  }
  if (month < 1 || month > 12) return 31;
  return days[month - 1];
}

inline std::string immich_format_iso_date(int year, int month, int day) {
  char buf[40];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d", year, month, day);
  return std::string(buf);
}

inline std::string immich_format_iso_date_offset(int year, int month, int day, int offset_days) {
  int shifted_year = 0;
  int shifted_month = 0;
  int shifted_day = 0;
  civil_from_days(days_from_civil(year, month, day) + offset_days,
                  shifted_year, shifted_month, shifted_day);
  return immich_format_iso_date(shifted_year, shifted_month, shifted_day);
}

inline constexpr int IMMICH_PORTRAIT_PAIR_ANY_TIME = -1;

inline int portrait_pairing_range_days(const std::string &option) {
  if (option == "Within 1 Day") return 1;
  if (option == "Within 2 Days") return 2;
  if (option == "Within 3 Days") return 3;
  if (option == "Within 5 Days") return 5;
  if (option == "Within 7 Days") return 7;
  if (option == "Within 14 Days") return 14;
  if (option == "Within 30 Days") return 30;
  if (option == "Any Time") return IMMICH_PORTRAIT_PAIR_ANY_TIME;
  return 0;
}

inline void append_csv_value(std::string &csv, const std::string &value) {
  if (value.empty()) return;
  if (!csv.empty()) csv += ",";
  csv += value;
}

inline std::string csv_value_at(const std::string &csv, int index) {
  if (index < 0) return "";
  size_t start = 0;
  for (int i = 0; i < index; i++) {
    start = csv.find(',', start);
    if (start == std::string::npos) return "";
    start++;
  }
  size_t end = csv.find(',', start);
  if (end == std::string::npos) end = csv.size();
  return csv.substr(start, end - start);
}

inline ImmichDateRange resolve_immich_date_filter(bool enabled,
                                                  const std::string &mode,
                                                  int amount,
                                                  const std::string &unit,
                                                  bool now_valid,
                                                  int now_year,
                                                  int now_month,
                                                  int now_day,
                                                  const std::string &fixed_from,
                                                  const std::string &fixed_to) {
  ImmichDateRange range;
  if (!enabled) return range;

  if (mode == "Relative Range") {
    if (!now_valid) {
      range.relative_skipped_for_invalid_time = true;
      return range;
    }
    if (amount < 1) amount = 1;
    int year = now_year;
    int month = now_month;
    int day = now_day;
    if (unit == "Years") {
      year -= amount;
    } else {
      int total_months = year * 12 + (month - 1) - amount;
      year = total_months / 12;
      month = (total_months % 12) + 1;
    }
    int max_day = immich_days_in_month(year, month);
    if (day > max_day) day = max_day;
    range.from = immich_format_iso_date(year, month, day);
    range.to = immich_format_iso_date(now_year, now_month, now_day);
    return range;
  }

  range.from = fixed_from;
  range.to = fixed_to;
  return range;
}

inline void append_immich_taken_range(std::string &extra,
                                      const std::string &from,
                                      const std::string &to) {
  if (!from.empty()) {
    extra += "\"takenAfter\":\"" + from + "T00:00:00.000Z\"";
  }
  if (!to.empty()) {
    if (!extra.empty()) extra += ",";
    extra += "\"takenBefore\":\"" + to + "T23:59:59.999Z\"";
  }
}

inline std::string build_immich_date_filter_extra(const ImmichDateRange &range) {
  std::string extra;
  append_immich_taken_range(extra, range.from, range.to);
  return extra;
}

inline std::string build_immich_companion_date_filter_extra(const std::string &day,
                                                           const ImmichDateRange &range,
                                                           int range_days = 0) {
  if (range_days == IMMICH_PORTRAIT_PAIR_ANY_TIME) return build_immich_date_filter_extra(range);
  int year = day.size() >= 10 ? atoi(day.substr(0, 4).c_str()) : 0;
  int month = day.size() >= 10 ? atoi(day.substr(5, 2).c_str()) : 0;
  int day_of_month = day.size() >= 10 ? atoi(day.substr(8, 2).c_str()) : 0;
  std::string from_day = day;
  std::string to_day = day;
  if (is_valid_date_parts(year, month, day_of_month) && range_days > 0) {
    from_day = immich_format_iso_date_offset(year, month, day_of_month, -range_days);
    to_day = immich_format_iso_date_offset(year, month, day_of_month, range_days);
  }
  if (!range.from.empty() && range.from > from_day) from_day = range.from;
  if (!range.to.empty() && range.to < to_day) to_day = range.to;
  std::string after = from_day + "T00:00:00.000Z";
  std::string before = to_day + "T23:59:59.999Z";
  return "\"takenAfter\":\"" + after + "\",\"takenBefore\":\"" + before + "\"";
}

inline std::pair<std::string, std::string> resolve_immich_companion_filter_dates(
    const std::string &day, const ImmichDateRange &range, int range_days = 0) {
  std::string extra = build_immich_companion_date_filter_extra(day, range, range_days);
  const std::string after_key = "\"takenAfter\":\"";
  const std::string before_key = "\"takenBefore\":\"";
  size_t after_start = extra.find(after_key);
  size_t before_start = extra.find(before_key);
  std::string after;
  std::string before;
  if (after_start != std::string::npos) {
    after_start += after_key.size();
    size_t end = extra.find('"', after_start);
    if (end != std::string::npos) after = extra.substr(after_start, end - after_start);
  }
  if (before_start != std::string::npos) {
    before_start += before_key.size();
    size_t end = extra.find('"', before_start);
    if (end != std::string::npos) before = extra.substr(before_start, end - before_start);
  }
  return {after, before};
}

inline bool immich_datetime_sort_value(const std::string &raw, int64_t &value) {
  if (raw.size() < 10) return false;
  int year = atoi(raw.substr(0, 4).c_str());
  int month = atoi(raw.substr(5, 2).c_str());
  int day = atoi(raw.substr(8, 2).c_str());
  if (!is_valid_date_parts(year, month, day)) return false;
  int hour = raw.size() >= 13 ? atoi(raw.substr(11, 2).c_str()) : 0;
  int minute = raw.size() >= 16 ? atoi(raw.substr(14, 2).c_str()) : 0;
  int second = raw.size() >= 19 ? atoi(raw.substr(17, 2).c_str()) : 0;
  value = static_cast<int64_t>(days_from_civil(year, month, day)) * 86400 +
          hour * 3600 + minute * 60 + second;
  return true;
}

// Retains only the best match, so JSON parsing does not duplicate every
// candidate's ID and timestamp alongside the response document. Equal-distance
// matches keep the first candidate, including the existing invalid-date fallback.
class ImmichPortraitCompanionSelector {
 public:
  ImmichPortraitCompanionSelector(const std::string &primary_asset_id,
                                  const std::string &primary_datetime)
      : primary_asset_id_(primary_asset_id),
        primary_has_sort_value_(immich_datetime_sort_value(primary_datetime, primary_sort_value_)) {}

  void consider(const std::string &asset_id, const std::string &datetime, bool is_portrait) {
    if (asset_id.empty() || asset_id == primary_asset_id_ || !is_portrait) return;
    int64_t candidate_sort_value = 0;
    bool has_distance = primary_has_sort_value_ &&
                        immich_datetime_sort_value(datetime, candidate_sort_value);
    int64_t distance = has_distance
        ? (candidate_sort_value >= primary_sort_value_
            ? candidate_sort_value - primary_sort_value_ : primary_sort_value_ - candidate_sort_value)
        : std::numeric_limits<int64_t>::max();
    if (best_asset_id_.empty() || (has_distance && (!best_has_distance_ || distance < best_distance_))) {
      best_has_distance_ = has_distance;
      best_distance_ = distance;
      best_asset_id_ = asset_id;
    }
  }

  const std::string &asset_id() const { return best_asset_id_; }

 private:
  std::string primary_asset_id_;
  int64_t primary_sort_value_ = 0;
  bool primary_has_sort_value_;
  bool best_has_distance_ = false;
  int64_t best_distance_ = std::numeric_limits<int64_t>::max();
  std::string best_asset_id_;
};

inline std::string pick_closest_immich_portrait_companion_asset_id(
    const std::vector<ImmichPortraitCompanionCandidate> &candidates,
    const std::string &primary_asset_id,
    const std::string &primary_datetime) {
  ImmichPortraitCompanionSelector selector(primary_asset_id, primary_datetime);
  for (const auto &candidate : candidates)
    selector.consider(candidate.asset_id, candidate.datetime, candidate.is_portrait);
  return selector.asset_id();
}

// Home Assistant stores IDs as comma-separated text. Consume one non-empty
// field at a time, preserving the existing space-only trimming rules.
inline std::string_view next_uuid_field(std::string_view &csv) {
  while (!csv.empty()) {
    const auto comma = csv.find(',');
    auto field = csv.substr(0, comma);
    csv.remove_prefix(comma == csv.npos ? csv.size() : comma + 1);
    const auto first = field.find_first_not_of(' ');
    if (first != field.npos)
      return field.substr(first, field.find_last_not_of(' ') - first + 1);
  }
  return {};
}

inline std::vector<std::string> split_uuid_csv(const std::string &csv) {
  std::vector<std::string> out;
  std::string_view remaining(csv);
  while (!remaining.empty()) {
    const auto field = next_uuid_field(remaining);
    if (!field.empty()) out.emplace_back(field);
  }
  return out;
}

inline bool is_valid_immich_uuid(std::string_view value) {
  if (value.size() != 36) return false;
  for (size_t i = 0; i < value.size(); i++) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (value[i] != '-') return false;
      continue;
    }
    const char c = value[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
          (c >= 'A' && c <= 'F'))) return false;
  }
  return true;
}

inline size_t count_valid_uuids_up_to(std::string_view csv, size_t limit) {
  size_t count = 0;
  while (!csv.empty() && count < limit) {
    if (is_valid_immich_uuid(next_uuid_field(csv))) ++count;
  }
  return count;
}

inline std::vector<std::string> split_valid_uuid_csv(const std::string &csv) {
  std::vector<std::string> valid;
  std::string_view remaining(csv);
  while (!remaining.empty()) {
    const auto value = next_uuid_field(remaining);
    if (is_valid_immich_uuid(value)) valid.emplace_back(value);
  }
  return valid;
}

// Both JSON parsers visit albums in Immich's response order. Stop when the
// next name no longer fits the native caption line, including its separator.
inline bool append_immich_album_name(std::string &caption, std::string_view selected_ids,
                                     const char *id, const char *name) {
  constexpr size_t max_caption_bytes = 130;
  if (!id || !name || !is_valid_immich_uuid(id)) return true;
  const std::string_view album_id(id);
  while (!selected_ids.empty()) {
    const auto selected = next_uuid_field(selected_ids);
    if (!std::equal(selected.begin(), selected.end(), album_id.begin(), album_id.end(),
                    [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }))
      continue;

    std::string_view text(name);
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == text.npos) return true;
    text = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
    const size_t offset = caption.size() + (caption.empty() ? 0 : 2);
    if (offset >= max_caption_bytes) return false;
    size_t length = std::min(text.size(), max_caption_bytes - offset);
    // Back up over UTF-8 continuation bytes before taking a partial name.
    while (length && length < text.size() && (text[length] & 0xc0) == 0x80) --length;
    if (!length) return false;
    if (!caption.empty()) caption += ", ";
    caption.append(text.data(), length);
    return length == text.size() && caption.size() < max_caption_bytes;
  }
  return true;
}

inline bool immich_filter_branch_requires_tag_scope_resolution(
    const ImmichFilterConfig &config, const ImmichFilterBranch &branch,
    ImmichApiGeneration generation) {
  // Structured searches can apply an any-of tag predicate, but their result
  // items do not include tag relations. Resolve the selected asset through its
  // detail endpoint before reusing tag scope for portrait pairing.
  return generation == ImmichApiGeneration::V32_STRUCTURED &&
         branch.group == "All" && !immich_matching_is_all(config.tag_matching) &&
         count_valid_uuids_up_to(branch.tag_ids, 2) > 1;
}

inline std::string valid_uuid_csv(const std::string &csv) {
  auto ids = split_valid_uuid_csv(csv);
  std::string result;
  for (size_t i = 0; i < ids.size(); i++) {
    if (i) result += ",";
    result += ids[i];
  }
  return result;
}

// Immich treats multiple personIds as AND (asset must include every person).
// For Person source we send one UUID per request so results are any-of over time.
inline std::string pick_one_person_id_for_random_search(const std::string &csv) {
  std::vector<std::string> ids = split_uuid_csv(csv);
  if (ids.empty())
    return "";
  if (ids.size() == 1)
    return ids[0];
  return ids[esp_random() % ids.size()];
}

inline std::string pick_one_uuid_from_csv(const std::string &csv) {
  std::vector<std::string> ids = split_uuid_csv(csv);
  if (ids.empty())
    return "";
  if (ids.size() == 1)
    return ids[0];
  return ids[esp_random() % ids.size()];
}

inline std::string select_immich_tag_ids(const std::string &csv,
                                         const std::string &matching_mode) {
  if (matching_mode == "All selected tags") return csv;
  return pick_one_uuid_from_csv(csv);
}

inline std::string build_immich_metadata_count_cache_key(
    const std::string &photo_source, const std::string &album_id,
    const std::string &person_id, const std::string &tag_ids,
    const std::string &filter_extra) {
  return photo_source + "|" + album_id + "|" + person_id + "|" +
         tag_ids + "|" + filter_extra;
}

inline std::string pick_album_id_for_metadata_search(const std::string &csv,
                                                     const std::string &album_order,
                                                     int &next_index) {
  std::vector<std::string> ids = split_uuid_csv(csv);
  if (ids.empty()) {
    next_index = 0;
    return "";
  }

  if (album_order != "Album list order") {
    return pick_one_uuid_from_csv(csv);
  }

  if (next_index < 0 || next_index >= static_cast<int>(ids.size())) {
    next_index = 0;
  }
  std::string selected = ids[next_index];
  next_index = (next_index + 1) % static_cast<int>(ids.size());
  return selected;
}

inline std::string build_uuid_json_array(const std::string &csv) {
  std::vector<std::string> ids = split_uuid_csv(csv);
  std::string result = "[";
  for (size_t i = 0; i < ids.size(); i++) {
    if (i)
      result += ",";
    result += "\"" + ids[i] + "\"";
  }
  result += "]";
  return result;
}

inline std::string build_valid_uuid_json_array(const std::string &csv) {
  return build_uuid_json_array(valid_uuid_csv(csv));
}

inline bool immich_source_has_required_ids(const std::string &photo_source,
                                           const std::string &album_ids,
                                           const std::string &person_ids,
                                           const std::string &tag_ids) {
  if (photo_source == "Album")
    return !split_uuid_csv(album_ids).empty();
  if (photo_source == "Person")
    return !split_uuid_csv(person_ids).empty();
  if (photo_source == "Tag")
    return !split_uuid_csv(tag_ids).empty();
  return true;
}

inline bool immich_memories_source_active(const std::string &photo_source) {
  return photo_source == "Memories";
}

inline int immich_memories_window_days(const std::string &option) {
  if (option.find('7') != std::string::npos) return 7;
  if (option.find('3') != std::string::npos) return 3;
  if (option.find('2') != std::string::npos) return 2;
  if (option.find('1') != std::string::npos) return 1;
  return 0;
}

inline std::string immich_source_setup_title(const std::string &photo_source) {
  if (photo_source == "Album") return espframe_i18n_key("album_needs_setup");
  if (photo_source == "Person") return espframe_i18n_key("person_needs_setup");
  if (photo_source == "Tag") return espframe_i18n_key("tag_needs_setup");
  if (photo_source == "Memories") return espframe_i18n_key("no_memories");
  return espframe_i18n_key("source_needs_setup");
}

inline std::string immich_source_setup_message(const std::string &photo_source) {
  if (photo_source == "Memories") return espframe_i18n_key("memories_empty_message");
  if (photo_source == "Custom") return espframe_i18n_key("custom_setup_message");
  if (photo_source == "Album") return espframe_i18n_key("album_setup_message");
  if (photo_source == "Person") return espframe_i18n_key("person_setup_message");
  if (photo_source == "Tag") return espframe_i18n_key("tag_setup_message");
  return espframe_i18n_key("source_setup_message");
}

inline bool immich_use_exif_dimensions(bool edited, int width, int height,
                                       int exif_width, int exif_height) {
  // Edits change the display dimensions, while EXIF describes the original.
  // Keep the existing EXIF fallback when the display size is incomplete.
  return exif_width > 0 && exif_height > 0 && !(edited && width > 0 && height > 0);
}

inline bool immich_dimensions_are_portrait(int width, int height,
                                           const std::string &orientation,
                                           bool dimensions_are_raw_exif) {
  if (width <= 0 || height <= 0) return false;
  // Immich's top-level width/height are already normalized for display. Only
  // raw EXIF dimensions still need the orientation transform.
  if (dimensions_are_raw_exif &&
      (orientation == "5" || orientation == "6" ||
       orientation == "7" || orientation == "8")) {
    std::swap(width, height);
  }
  return height > width;
}

inline bool immich_memory_asset_matches_orientation(
    int width, int height, const std::string &orientation,
    bool dimensions_are_raw_exif, const std::string &orientation_filter) {
  if (orientation_filter == "Any") return true;
  if (width <= 0 || height <= 0) return false;
  const bool portrait = immich_dimensions_are_portrait(
      width, height, orientation, dimensions_are_raw_exif);
  if (orientation_filter == "Portrait Only") return portrait;
  if (orientation_filter == "Landscape Only") return !portrait;
  return true;
}

inline std::string build_immich_search_body(int size, bool with_people,
                                             const std::string &photo_source,
                                             const std::string &album_ids,
                                             const std::string &person_ids,
                                             const std::string &tag_ids,
                                             const std::string &extra = "") {
  // Construct the small JSON request body by hand to keep this header usable
  // from ESPHome lambdas without bringing in another JSON writer.
  std::string body = "{\"size\":" + std::to_string(size) +
                      ",\"type\":\"IMAGE\",\"visibility\":\"timeline\",\"withExif\":true";
  if (with_people) body += ",\"withPeople\":true";
  if (!extra.empty()) body += "," + extra;
  if (photo_source == "Favorites") {
    body += ",\"isFavorite\":true";
  } else if (photo_source == "Album" && !album_ids.empty()) {
    body += ",\"albumIds\":" + build_uuid_json_array(album_ids);
  } else if (photo_source == "Person" && !person_ids.empty()) {
    std::string one = pick_one_person_id_for_random_search(person_ids);
    if (!one.empty())
      body += ",\"personIds\":" + build_uuid_json_array(one);
  } else if (photo_source == "Tag" && !tag_ids.empty()) {
    body += ",\"tagIds\":" + build_uuid_json_array(tag_ids);
  }
  body += "}";
  return body;
}

inline uint32_t immich_metadata_page_for_total(uint32_t total,
                                               uint16_t page_size = IMMICH_METADATA_PAGE_SIZE) {
  if (page_size == 0) page_size = IMMICH_METADATA_PAGE_SIZE;
  if (total == 0) return 1;
  uint32_t pages = (total + page_size - 1) / page_size;
  if (pages == 0) pages = 1;
  return (esp_random() % pages) + 1;
}

inline uint32_t immich_metadata_page_count_for_total(uint32_t total,
                                                      uint16_t page_size = IMMICH_METADATA_PAGE_SIZE) {
  if (page_size == 0) page_size = IMMICH_METADATA_PAGE_SIZE;
  if (total == 0) return 1;
  uint32_t pages = (total + page_size - 1) / page_size;
  if (pages == 0) pages = 1;
  return pages;
}

inline void initialize_immich_metadata_page_range(ImmichRequestState &state,
                                                   uint32_t total,
                                                   uint16_t page_size,
                                                   bool count_is_upper_bound) {
  if (page_size == 0) page_size = IMMICH_METADATA_PAGE_SIZE;
  state.metadata_page_size = page_size;
  state.metadata_max_page = immich_metadata_page_count_for_total(total, page_size);
  state.metadata_page = (esp_random() % state.metadata_max_page) + 1;
  state.metadata_cursor_page = 1;
  state.metadata_empty_page_probes = 0;
  state.metadata_page_bound_is_upper = count_is_upper_bound;
  state.metadata_page1_fallback_attempted = false;
}

// Album assetCount includes videos plus assets hidden by Immich or excluded by
// Espframe's date filter. It is therefore an upper bound rather than an exact
// metadata-search total. An empty metadata page proves every later page is
// empty too, so reduce the range and probe its midpoint without changing
// albums. Midpoint probes converge on a selective filter's actual last page,
// whereas repeated random probes can keep landing above that boundary.
inline bool retry_empty_immich_metadata_page(ImmichRequestState &state) {
  if (!state.metadata_page_bound_is_upper) return false;

  if (state.metadata_page > 1 && state.metadata_empty_page_probes < MAX_EMPTY_METADATA_PAGE_PROBES) {
    uint32_t previous_page = static_cast<uint32_t>(state.metadata_page);
    state.metadata_max_page = std::min(state.metadata_max_page, previous_page - 1);
    if (state.metadata_max_page == 0) return false;
    state.metadata_page = static_cast<int>((state.metadata_max_page + 1) / 2);
    state.metadata_empty_page_probes++;
    return true;
  }

  if (!state.metadata_page1_fallback_attempted && state.metadata_page != 1) {
    state.metadata_page = 1;
    state.metadata_page1_fallback_attempted = true;
    return true;
  }

  return false;
}

inline bool immich_source_uses_metadata_search(const std::string &photo_source) {
  // Legacy flat album metadata search authorizes the album first and includes
  // other contributors. Structured 3.2+ random search uses the same authorized
  // search scope as structured metadata search; this legacy rule does not apply.
  return photo_source == "Album";
}

inline std::string build_immich_metadata_search_body(uint32_t page,
                                                     uint16_t size,
                                                     bool with_people,
                                                     const std::string &photo_source,
                                                     const std::string &album_id,
                                                     const std::string &person_id,
                                                     const std::string &tag_ids,
                                                     const std::string &extra = "") {
  if (page == 0) page = 1;
  if (size == 0) size = 1;
  std::string body = "{\"page\":" + std::to_string(page) +
                     ",\"size\":" + std::to_string(size) +
                     ",\"type\":\"IMAGE\",\"visibility\":\"timeline\",\"withExif\":true";
  if (with_people) body += ",\"withPeople\":true";
  if (!extra.empty()) body += "," + extra;
  if (photo_source == "Favorites") {
    body += ",\"isFavorite\":true";
  } else if (photo_source == "Album" && !album_id.empty()) {
    body += ",\"albumIds\":[\"" + album_id + "\"]";
  } else if (photo_source == "Person" && !person_id.empty()) {
    body += ",\"personIds\":[\"" + person_id + "\"]";
  } else if (photo_source == "Tag" && !tag_ids.empty()) {
    body += ",\"tagIds\":" + build_uuid_json_array(tag_ids);
  }
  body += "}";
  return body;
}

inline std::string build_immich_companion_search_body(
    uint16_t size, const std::string &photo_source,
    const std::string &source_filter_id, const std::string &extra = "") {
  std::string album_id = photo_source == "Album" ? source_filter_id : "";
  std::string person_id = photo_source == "Person" ? source_filter_id : "";
  std::string tag_ids = photo_source == "Tag" ? source_filter_id : "";
  // Random sampling covers the full date window without capturing a large,
  // chronologically ordered metadata page in the device's internal RAM. The
  // client evaluates every returned portrait by capture-time distance.
  return build_immich_search_body(
      size, false, photo_source, album_id, person_id, tag_ids, extra);
}

inline std::string build_immich_companion_metadata_search_body(
    uint32_t page, uint16_t size, const std::string &photo_source,
    const std::string &source_filter_id, const std::string &extra = "") {
  std::string album_id = photo_source == "Album" ? source_filter_id : "";
  std::string person_id = photo_source == "Person" ? source_filter_id : "";
  std::string tag_ids = photo_source == "Tag" ? source_filter_id : "";
  return build_immich_metadata_search_body(
      page, size, false, photo_source, album_id, person_id, tag_ids, extra);
}

inline std::string build_immich_statistics_search_body(const std::string &photo_source,
                                                       const std::string &album_id,
                                                       const std::string &person_id,
                                                       const std::string &tag_ids,
                                                       const std::string &extra = "") {
  std::string body = "{\"type\":\"IMAGE\",\"visibility\":\"timeline\"";
  if (!extra.empty()) body += "," + extra;
  if (photo_source == "Favorites") {
    body += ",\"isFavorite\":true";
  } else if (photo_source == "Album" && !album_id.empty()) {
    body += ",\"albumIds\":[\"" + album_id + "\"]";
  } else if (photo_source == "Person" && !person_id.empty()) {
    body += ",\"personIds\":[\"" + person_id + "\"]";
  } else if (photo_source == "Tag" && !tag_ids.empty()) {
    body += ",\"tagIds\":" + build_uuid_json_array(tag_ids);
  }
  body += "}";
  return body;
}

inline bool photo_orientation_matches(const ImmichAssetMeta &meta, const std::string &filter) {
  if (filter == "Any" || filter.empty()) return true;
  if (!meta.orientation_known) return false;
  if (filter == "Portrait Only") return meta.is_portrait;
  if (filter == "Landscape Only") return !meta.is_portrait;
  return true;
}

inline uint32_t immich_album_page_for_count(uint32_t count,
                                            uint16_t page_size = IMMICH_ALBUM_PAGE_SIZE) {
  if (page_size == 0) page_size = IMMICH_ALBUM_PAGE_SIZE;
  if (count == 0) count = 1;
  uint32_t pages = (count + page_size - 1) / page_size;
  if (pages == 0) pages = 1;
  return (esp_random() % pages) + 1;
}

inline ImmichTimelineBucketChoice pick_immich_timeline_bucket_from_choices(
    const std::vector<ImmichTimelineBucketInfo> &buckets,
    uint16_t page_size = IMMICH_ALBUM_PAGE_SIZE) {
  std::vector<ImmichTimelineBucketInfo> choices;
  uint32_t total = 0;

  for (const auto &bucket : buckets) {
    if (bucket.time_bucket.empty()) continue;
    uint32_t count = bucket.count == 0 ? 1 : bucket.count;
    choices.push_back({bucket.time_bucket, count});
    total += count;
  }

  if (choices.empty() || total == 0) return {};

  uint32_t pick = esp_random() % total;
  uint32_t seen = 0;
  for (const auto &choice : choices) {
    seen += choice.count;
    if (pick < seen) {
      return {choice.time_bucket, choice.count,
              immich_album_page_for_count(choice.count, page_size)};
    }
  }

  const auto &choice = choices.back();
  return {choice.time_bucket, choice.count,
          immich_album_page_for_count(choice.count, page_size)};
}

inline std::string pick_immich_timeline_asset_id_from_candidates(
    const std::vector<ImmichTimelineAssetCandidate> &assets,
    const std::string &orientation_filter = "Any") {
  std::vector<std::string> candidates;

  for (const auto &asset : assets) {
    if (asset.asset_id.empty() || !asset.is_image) continue;

    if (orientation_filter == "Portrait Only" || orientation_filter == "Landscape Only") {
      if (!asset.has_ratio || asset.ratio <= 0.0f) continue;
      bool portrait = asset.ratio < 1.0f;
      if (orientation_filter == "Portrait Only" && !portrait) continue;
      if (orientation_filter == "Landscape Only" && portrait) continue;
    }

    candidates.push_back(asset.asset_id);
  }

  if (candidates.empty()) return "";
  return candidates[esp_random() % candidates.size()];
}

// ============================================================================
// Immich asset parser — parse JSON asset and fill meta
// ============================================================================
// body: JSON string (single asset object or array with one object).
// base_url: Immich server base URL (no trailing slash).
// out_meta: filled with asset_id, image_url, date, location, person, year,
//           month, day, is_portrait, zoom. Returns the image URL on success,
//           empty string on parse failure.

#ifdef USE_JSON
#include "esphome/components/json/json_util.h"

inline std::string parse_immich_asset_object(JsonObject asset,
                                             const std::string &base_url,
                                             ImmichAssetMeta *out_meta) {
  if (out_meta == nullptr) return "";
  if (asset.isNull() || !asset["id"].is<const char *>())
    return "";

  std::string asset_id = asset["id"].as<std::string>();
  std::string photo_date, photo_location, photo_person;
  int photo_year = 0, photo_month = 0, photo_day = 0;
  const int width = asset["width"].is<int>() ? asset["width"].as<int>() : 0;
  const int height = asset["height"].is<int>() ? asset["height"].as<int>() : 0;
  bool orientation_known = width > 0 && height > 0;
  bool is_portrait = orientation_known && height > width;
  auto read_date = [](const std::string &raw, int &year, int &month, int &day) {
    if (raw.size() < 10) return false;
    year = atoi(raw.substr(0, 4).c_str());
    month = atoi(raw.substr(5, 2).c_str());
    day = atoi(raw.substr(8, 2).c_str());
    return year > 0 && month >= 1 && month <= 12 && day >= 1 && day <= 31;
  };

  std::string local_datetime;
  if (asset["localDateTime"].is<const char *>()) {
    std::string raw = asset["localDateTime"].as<std::string>();
    local_datetime = raw;
    if (read_date(raw, photo_year, photo_month, photo_day))
      photo_date = format_photo_date_full(photo_year, photo_month, photo_day);
  }

  JsonObject exif = asset["exifInfo"].as<JsonObject>();
  if (!exif.isNull()) {
    // Prefer location and date from EXIF when available; Immich's localDateTime
    // remains the first choice because it already reflects the library's time
    // zone handling.
    std::string city, country;
    if (exif["city"].is<const char *>()) city = exif["city"].as<std::string>();
    if (exif["country"].is<const char *>()) country = exif["country"].as<std::string>();
    if (!city.empty() && !country.empty()) photo_location = city + ", " + country;
    else if (!city.empty()) photo_location = city;
    else if (!country.empty()) photo_location = country;

    if (photo_date.empty() && exif["dateTimeOriginal"].is<const char *>()) {
      std::string raw = exif["dateTimeOriginal"].as<std::string>();
      if (read_date(raw, photo_year, photo_month, photo_day))
        photo_date = format_photo_date_full(photo_year, photo_month, photo_day);
    }

    int exif_w = 0, exif_h = 0;
    if (exif["exifImageWidth"].is<int>()) exif_w = exif["exifImageWidth"].as<int>();
    if (exif["exifImageHeight"].is<int>()) exif_h = exif["exifImageHeight"].as<int>();
    std::string orientation;
    if (exif["orientation"].is<const char *>()) orientation = exif["orientation"].as<std::string>();
    if (immich_use_exif_dimensions(asset["isEdited"] | false, width, height, exif_w, exif_h)) {
      is_portrait = immich_dimensions_are_portrait(
        exif_w, exif_h, orientation, true);
      orientation_known = true;
    }
  }

  if (asset["people"].is<JsonArray>()) {
    JsonArray people = asset["people"].as<JsonArray>();
    if (people.size() > 0) {
      JsonObject person = people[0].as<JsonObject>();
      if (person["name"].is<const char *>())
        photo_person = person["name"].as<std::string>();
    }
  }

  std::string img_url = base_url + "/api/assets/" + asset_id + "/thumbnail?size=preview&edited=true";
  out_meta->asset_id = asset_id;
  out_meta->image_url = img_url;
  out_meta->date = photo_date;
  out_meta->location = photo_location;
  out_meta->year = photo_year;
  out_meta->month = photo_month;
  out_meta->day = photo_day;
  out_meta->person = photo_person;
  out_meta->datetime = local_datetime;
  out_meta->is_portrait = is_portrait;
  out_meta->orientation_known = orientation_known;
  out_meta->zoom = ZOOM_IDENTITY;
  return img_url;
}

inline std::string pick_immich_asset_from_array(JsonArray items,
                                              const std::string &base_url,
                                              ImmichAssetMeta *out_meta,
                                              const std::string &orientation_filter) {
  if (out_meta == nullptr || items.isNull()) return "";
  // Select among eligible photos using this frame's hardware randomness. The
  // server's response order must not determine which matching photo wins.
  size_t matching = 0;
  for (size_t i = 0; i < items.size(); i++) {
    ImmichAssetMeta candidate;
    if (parse_immich_asset_object(items[i].as<JsonObject>(), base_url, &candidate).empty()) continue;
    if (photo_orientation_matches(candidate, orientation_filter)) matching++;
  }
  if (matching == 0) return "";

  size_t pick = esp_random() % matching;
  size_t seen = 0;
  for (size_t i = 0; i < items.size(); i++) {
    ImmichAssetMeta candidate;
    std::string img_url = parse_immich_asset_object(items[i].as<JsonObject>(), base_url, &candidate);
    if (img_url.empty() || !photo_orientation_matches(candidate, orientation_filter)) continue;
    if (seen++ != pick) continue;
    *out_meta = std::move(candidate);
    return img_url;
  }
  return "";
}

inline std::string parse_immich_asset(const std::string &body,
                                      const std::string &base_url,
                                      ImmichAssetMeta *out_meta,
                                      const std::string &orientation_filter = "Any") {
  if (out_meta == nullptr) return "";
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull()) return "";

  if (doc.is<JsonArray>()) {
    return pick_immich_asset_from_array(doc.as<JsonArray>(), base_url, out_meta, orientation_filter);
  }

  if (doc.is<JsonObject>()) {
    ImmichAssetMeta candidate;
    std::string img_url = parse_immich_asset_object(doc.as<JsonObject>(), base_url, &candidate);
    if (img_url.empty() || !photo_orientation_matches(candidate, orientation_filter)) return "";
    *out_meta = candidate;
    return img_url;
  }

  return "";
}

inline JsonArray immich_asset_array_from_document(JsonDocument &doc) {
  if (doc.is<JsonArray>()) return doc.as<JsonArray>();
  if (!doc.is<JsonObject>()) return JsonArray();
  JsonObject assets = doc.as<JsonObject>()["assets"].as<JsonObject>();
  if (assets.isNull()) return JsonArray();
  JsonArray items = assets["items"].as<JsonArray>();
  if (items.isNull()) items = assets["assets"].as<JsonArray>();
  return items;
}

inline std::string immich_asset_filter_scope(const std::string &body,
                                             const std::string &asset_id,
                                             const std::string &configured_ids,
                                             const char *relation_key) {
  if (asset_id.empty() || configured_ids.empty() || relation_key == nullptr) return "";
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull()) return "";
  auto matching_scope = [&](JsonObject asset) {
    if (asset.isNull() || !asset["id"].is<const char *>() ||
        asset["id"].as<std::string>() != asset_id) return std::string();
    JsonArray related = asset[relation_key].as<JsonArray>();
    if (related.isNull()) return std::string();

    std::string result;
    std::string_view remaining(configured_ids);
    while (!remaining.empty()) {
      const auto id = next_uuid_field(remaining);
      if (!is_valid_immich_uuid(id)) continue;
      for (JsonObject relation : related) {
        if (id == relation["id"].as<std::string_view>()) {
          if (!result.empty()) result += ",";
          result += id;
          break;
        }
      }
    }
    return result;
  };

  // The asset-detail endpoint returns the asset object directly instead of
  // wrapping it in {"assets":{"items":...}} like search responses do.
  if (doc.is<JsonObject>()) {
    JsonObject root = doc.as<JsonObject>();
    if (root["id"].is<const char *>()) return matching_scope(root);
  }

  JsonArray assets = immich_asset_array_from_document(doc);
  if (assets.isNull()) return "";
  for (size_t i = 0; i < assets.size(); i++) {
    JsonObject asset = assets[i].as<JsonObject>();
    if (asset.isNull() || !asset["id"].is<const char *>() ||
        asset["id"].as<std::string>() != asset_id) continue;
    return matching_scope(asset);
  }
  return "";
}

// Extracts the comma-joined IDs of every album in a GET /api/albums response
// for the "Shared Albums Only" filter mode. It is used against an
// `?isShared=true` request, so every returned album already qualifies and there
// is no per-album flag to check. (The `shared` field of the plain list
// endpoint is computed from album_user/shared_link rows that endpoint does not
// always load, so it can read false for a genuinely shared album.)
// `ok` distinguishes "parsed fine, here are zero or more IDs" from "could not
// parse this response" (for example a truncated body). The caller must only
// replace its cached list when ok is true, otherwise one bad response wipes a
// previously good list.
inline std::string build_album_id_csv(const std::string &body, bool *ok = nullptr) {
  if (ok != nullptr) *ok = false;
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull()) return "";
  JsonArray albums = doc.as<JsonArray>();
  if (albums.isNull()) return "";
  if (ok != nullptr) *ok = true;

  std::string result;
  for (size_t i = 0; i < albums.size(); i++) {
    JsonObject album = albums[i].as<JsonObject>();
    if (album.isNull() || !album["id"].is<const char *>()) continue;
    const auto id = album["id"].as<std::string>();
    if (is_valid_immich_uuid(id)) append_csv_value(result, id);
  }
  return result;
}

// GET /api/albums?assetId={id} returns all memberships, including albums
// outside the current filter. Only show names from the selected albums.
inline std::string parse_immich_albums_response(const std::string &body,
                                               const std::string &configured_album_ids) {
  if (configured_album_ids.empty()) return "";
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull()) return "";
  JsonArray albums = doc.as<JsonArray>();
  if (albums.isNull()) return "";

  std::string result;
  for (JsonObject album : albums) {
    if (!append_immich_album_name(result, configured_album_ids, album["id"].as<const char *>(),
                                  album["albumName"].as<const char *>()))
      break;
  }
  return result;
}

inline size_t append_immich_asset_candidates(
    const std::string &body, const std::string &base_url,
    std::vector<ImmichAssetMeta> &pool,
    const std::string &orientation_filter = "Any",
    size_t max_pool_size = IMMICH_RANDOM_POOL_SIZE) {
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull()) return 0;
  JsonArray assets = immich_asset_array_from_document(doc);
  if (assets.isNull()) return 0;

  size_t before = pool.size();
  if (pool.capacity() < max_pool_size) pool.reserve(max_pool_size);
  for (size_t i = 0; i < assets.size() && pool.size() < max_pool_size; i++) {
    ImmichAssetMeta candidate;
    if (parse_immich_asset_object(assets[i].as<JsonObject>(), base_url, &candidate).empty()) continue;
    if (!photo_orientation_matches(candidate, orientation_filter)) continue;
    bool duplicate = false;
    for (const auto &existing : pool) {
      if (existing.asset_id == candidate.asset_id) {
        duplicate = true;
        break;
      }
    }
    if (!duplicate) pool.push_back(std::move(candidate));
  }
  // The pool is consumed from the back. Shuffle each refill locally so frames
  // receiving the same batch do not inherit the same playback order.
  if (pool.size() > before) {
    for (size_t remaining = pool.size(); remaining > 1; --remaining) {
      size_t pick = esp_random() % remaining;
      std::swap(pool[remaining - 1], pool[pick]);
    }
  }
  return pool.size() - before;
}

inline uint32_t parse_immich_metadata_total(const std::string &body) {
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull() || !doc.is<JsonObject>()) return 0;

  JsonObject root = doc.as<JsonObject>();
  JsonObject assets = root["assets"].as<JsonObject>();
  if (assets.isNull()) return 0;

  int total = 0;
  if (assets["total"].is<int>()) total = assets["total"].as<int>();
  if (total <= 0 && assets["count"].is<int>()) total = assets["count"].as<int>();
  if (total <= 0 && assets["items"].is<JsonArray>()) {
    total = assets["items"].as<JsonArray>().size();
  }
  return total > 0 ? static_cast<uint32_t>(total) : 0;
}

inline std::string parse_immich_metadata_next_cursor(const std::string &body) {
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull() || !doc.is<JsonObject>()) return "";
  JsonObject assets = doc.as<JsonObject>()["assets"].as<JsonObject>();
  if (assets.isNull() || !assets["nextCursor"].is<const char *>()) return "";
  return assets["nextCursor"].as<std::string>();
}

inline uint32_t parse_immich_statistics_total(const std::string &body) {
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull() || !doc.is<JsonObject>()) return 0;

  JsonObject root = doc.as<JsonObject>();
  int total = 0;
  if (root["total"].is<int>()) total = root["total"].as<int>();
  if (total <= 0 && root["images"].is<int>()) total = root["images"].as<int>();
  return total > 0 ? static_cast<uint32_t>(total) : 0;
}

inline bool parse_immich_album_asset_count(const std::string &body, uint32_t *out_count) {
  if (out_count == nullptr) return false;
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull() || !doc.is<JsonObject>()) return false;

  JsonObject root = doc.as<JsonObject>();
  if (!root["assetCount"].is<int>()) return false;
  int count = root["assetCount"].as<int>();
  if (count < 0) return false;
  *out_count = static_cast<uint32_t>(count);
  return true;
}

// Return true only when the response has a recognised metadata result shape.
// This lets the caller distinguish an empty result page from malformed JSON or
// a page whose images simply do not match the requested orientation.
inline bool parse_immich_metadata_item_count(const std::string &body, size_t *out_count) {
  if (out_count == nullptr) return false;
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull()) return false;

  if (doc.is<JsonArray>()) {
    *out_count = doc.as<JsonArray>().size();
    return true;
  }
  if (!doc.is<JsonObject>()) return false;

  JsonObject root = doc.as<JsonObject>();
  JsonObject assets = root["assets"].as<JsonObject>();
  if (assets.isNull()) return false;

  JsonArray items = assets["items"].as<JsonArray>();
  if (items.isNull() && assets["assets"].is<JsonArray>()) {
    items = assets["assets"].as<JsonArray>();
  }
  if (items.isNull()) return false;
  *out_count = items.size();
  return true;
}

inline std::string parse_immich_metadata_asset(const std::string &body,
                                               const std::string &base_url,
                                               ImmichAssetMeta *out_meta,
                                               const std::string &orientation_filter = "Any") {
  if (out_meta == nullptr) return "";
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull()) return "";

  if (doc.is<JsonArray>()) {
    return pick_immich_asset_from_array(doc.as<JsonArray>(), base_url, out_meta, orientation_filter);
  }

  if (!doc.is<JsonObject>()) return "";

  JsonObject root = doc.as<JsonObject>();
  JsonObject assets = root["assets"].as<JsonObject>();
  if (assets.isNull()) return "";

  JsonArray items = assets["items"].as<JsonArray>();
  if (items.isNull() && assets["assets"].is<JsonArray>()) {
    items = assets["assets"].as<JsonArray>();
  }
  if (items.isNull()) return "";

  return pick_immich_asset_from_array(items, base_url, out_meta, orientation_filter);
}

inline ImmichTimelineBucketChoice pick_immich_timeline_bucket(
    const std::string &body,
    uint16_t page_size = IMMICH_ALBUM_PAGE_SIZE) {
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull() || !doc.is<JsonArray>()) return {};

  JsonArray buckets = doc.as<JsonArray>();
  std::vector<ImmichTimelineBucketInfo> choices;

  for (size_t i = 0; i < buckets.size(); i++) {
    JsonObject bucket = buckets[i].as<JsonObject>();
    if (bucket.isNull() || !bucket["timeBucket"].is<const char *>()) continue;
    int count = bucket["count"].is<int>() ? bucket["count"].as<int>() : 1;
    if (count <= 0) count = 1;
    choices.push_back({bucket["timeBucket"].as<std::string>(),
                       static_cast<uint32_t>(count)});
  }

  return pick_immich_timeline_bucket_from_choices(choices, page_size);
}

inline std::string pick_immich_time_bucket(const std::string &body) {
  return pick_immich_timeline_bucket(body).time_bucket;
}

inline std::string pick_immich_timeline_asset_id(const std::string &body,
                                                 const std::string &orientation_filter = "Any") {
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull() || !doc.is<JsonObject>()) return "";

  JsonObject bucket = doc.as<JsonObject>();
  JsonArray ids = bucket["id"].as<JsonArray>();
  if (ids.isNull() || ids.size() == 0) return "";

  JsonArray is_images = bucket["isImage"].as<JsonArray>();
  JsonArray ratios = bucket["ratio"].as<JsonArray>();
  std::vector<ImmichTimelineAssetCandidate> candidates;

  for (size_t i = 0; i < ids.size(); i++) {
    if (!ids[i].is<const char *>()) continue;

    ImmichTimelineAssetCandidate candidate;
    candidate.asset_id = ids[i].as<std::string>();
    if (!is_images.isNull() && is_images[i].is<bool>()) {
      candidate.is_image = is_images[i].as<bool>();
    }
    if (!ratios.isNull() &&
        (ratios[i].is<float>() || ratios[i].is<double>() || ratios[i].is<int>())) {
      candidate.has_ratio = true;
      candidate.ratio = ratios[i].as<float>();
    }
    candidates.push_back(candidate);
  }

  return pick_immich_timeline_asset_id_from_candidates(candidates, orientation_filter);
}

inline std::string find_immich_portrait_companion_url(const std::string &body,
                                                      const std::string &base_url,
                                                      const std::string &primary_asset_id,
                                                      const std::string &primary_datetime = "",
                                                      uint32_t *next_page = nullptr,
                                                      std::string *next_cursor = nullptr) {
  if (next_page != nullptr) *next_page = 0;
  if (next_cursor != nullptr) next_cursor->clear();
  auto doc = esphome::json::parse_json(body);
  if (doc.isNull()) return "";

  if ((next_page != nullptr || next_cursor != nullptr) && doc.is<JsonObject>()) {
    JsonObject assets = doc.as<JsonObject>()["assets"].as<JsonObject>();
    if (!assets.isNull()) {
      if (next_page != nullptr) {
        if (assets["nextPage"].is<const char *>()) {
          const std::string raw = assets["nextPage"].as<std::string>();
          *next_page = static_cast<uint32_t>(strtoul(raw.c_str(), nullptr, 10));
        } else if (assets["nextPage"].is<uint32_t>()) {
          *next_page = assets["nextPage"].as<uint32_t>();
        } else if (assets["nextPage"].is<int>()) {
          const int value = assets["nextPage"].as<int>();
          if (value > 0) *next_page = static_cast<uint32_t>(value);
        }
      }
      if (next_cursor != nullptr && assets["nextCursor"].is<const char *>()) {
        *next_cursor = assets["nextCursor"].as<std::string>();
      }
    }
  }

  ImmichPortraitCompanionSelector selector(primary_asset_id, primary_datetime);
  JsonArray arr = immich_asset_array_from_document(doc);
  if (arr.isNull()) return "";
  for (size_t i = 0; i < arr.size(); i++) {
    JsonObject asset = arr[i].as<JsonObject>();
    if (asset.isNull() || !asset["id"].is<const char *>()) continue;

    std::string asset_id = asset["id"].as<std::string>();
    JsonObject exif = asset["exifInfo"].as<JsonObject>();

    int width = asset["width"].is<int>() ? asset["width"].as<int>() : 0;
    int height = asset["height"].is<int>() ? asset["height"].as<int>() : 0;
    int exif_width = !exif.isNull() && exif["exifImageWidth"].is<int>()
      ? exif["exifImageWidth"].as<int>() : 0;
    int exif_height = !exif.isNull() && exif["exifImageHeight"].is<int>()
      ? exif["exifImageHeight"].as<int>() : 0;
    const bool dimensions_are_raw_exif = immich_use_exif_dimensions(
        asset["isEdited"] | false, width, height, exif_width, exif_height);
    if (dimensions_are_raw_exif) {
      width = exif_width;
      height = exif_height;
    }

    std::string orientation;
    if (!exif.isNull() && exif["orientation"].is<const char *>()) {
      orientation = exif["orientation"].as<std::string>();
    }

    std::string candidate_datetime;
    if (asset["localDateTime"].is<const char *>()) {
      candidate_datetime = asset["localDateTime"].as<std::string>();
    } else if (!exif.isNull() && exif["dateTimeOriginal"].is<const char *>()) {
      candidate_datetime = exif["dateTimeOriginal"].as<std::string>();
    }
    selector.consider(asset_id, candidate_datetime,
        immich_dimensions_are_portrait(width, height, orientation, dimensions_are_raw_exif));
  }

  const std::string &asset_id = selector.asset_id();
  if (asset_id.empty()) return "";
  return base_url + "/api/assets/" + asset_id + "/thumbnail?size=preview&edited=true";
}

#endif  // USE_JSON
