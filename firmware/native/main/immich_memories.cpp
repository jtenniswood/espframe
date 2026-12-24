#include "immich_memories.h"

#include <algorithm>

namespace espframe::native {
namespace {

void skip_space(std::string_view &input) {
  const auto first = input.find_first_not_of(" \t\r\n");
  input.remove_prefix(first == input.npos ? input.size() : first);
}

bool take(std::string_view &input, char token) {
  skip_space(input);
  if (!input.starts_with(token))
    return false;
  input.remove_prefix(1);
  return true;
}

std::string_view value(std::string_view &input) {
  skip_space(input);
  std::array<char, 32> closures{};
  size_t depth = 0;
  bool in_string = false;
  size_t end = 0;
  for (; end < input.size(); ++end) {
    const char c = input[end];
    if (in_string) {
      if (c == '\\') {
        if (++end == input.size())
          return {};
      } else if (c == '"') {
        in_string = false;
        if (!depth) {
          ++end;
          break;
        }
      } else if (static_cast<unsigned char>(c) < 0x20) {
        return {};
      }
    } else if (c == '"') {
      if (end && !depth)
        return {};
      in_string = true;
    } else if (c == '[' || c == '{') {
      if ((!depth && end) || depth == closures.size())
        return {};
      closures[depth++] = c == '[' ? ']' : '}';
    } else if (c == ']' || c == '}') {
      if (!depth)
        break;
      if (c != closures[--depth])
        return {};
      if (!depth) {
        ++end;
        break;
      }
    } else if (!depth && (c == ',' || c == ':' || std::string_view(" \t\r\n").find(c) != input.npos)) {
      break;
    }
  }
  if (depth || in_string)
    return {};
  const auto result = input.substr(0, end);
  input.remove_prefix(end);
  return result;
}

std::optional<std::string_view> memory_assets(std::string_view group) {
  if (!take(group, '{'))
    return std::nullopt;
  std::string_view assets;
  bool on_this_day = false;
  if (!take(group, '}')) {
    do {
      const auto key = value(group);
      if (!key.starts_with('"') || !take(group, ':'))
        return std::nullopt;
      const auto field = value(group);
      if (field.empty())
        return std::nullopt;
      if (key == "\"assets\"")
        assets = field;
      else if (key == "\"type\"")
        on_this_day = field == "\"on_this_day\"";
    } while (take(group, ','));
    if (!take(group, '}'))
      return std::nullopt;
  }
  if (!group.empty())
    return std::nullopt;
  if (!on_this_day)
    return std::string_view{};
  return assets.empty() ? std::nullopt : std::optional{assets};
}

}  // namespace

ImmichMemoryReader::ImmichMemoryReader(std::string_view json) : valid_(this->open_(this->groups_, json)) {}

bool ImmichMemoryReader::open_(Array &array, std::string_view input) {
  if (!take(input, '['))
    return false;
  const bool empty = take(input, ']');
  skip_space(input);
  array = {input, empty};
  return !empty || input.empty();
}

std::string_view ImmichMemoryReader::next_(Array &array) {
  const auto entry = value(array.input);
  if (entry.empty()) {
    this->valid_ = false;
    return {};
  }
  if (take(array.input, ']')) {
    skip_space(array.input);
    array.done = true;
    this->valid_ = array.input.empty();
  } else {
    this->valid_ = take(array.input, ',');
  }
  return this->valid_ ? entry : std::string_view{};
}

std::optional<std::string_view> ImmichMemoryReader::next() {
  while (this->valid_) {
    if (!this->assets_.done) {
      const auto asset = this->next_(this->assets_);
      if (!asset.empty())
        return asset;
      break;
    }
    if (this->groups_.done)
      break;
    const auto group = this->next_(this->groups_);
    const auto assets = memory_assets(group);
    this->valid_ = assets && (assets->empty() || this->open_(this->assets_, *assets));
  }
  return {};
}

std::optional<ImmichPhoto> parse_memory_asset(std::string_view asset) {
  constexpr size_t max_asset_bytes = 16 * 1024;
  return asset.size() <= max_asset_bytes ? parse_photo_asset(asset) : std::nullopt;
}

std::optional<std::vector<ImmichPhoto>> parse_memories(std::string_view json, size_t limit, PhotoOrientation orientation) {
  std::vector<ImmichPhoto> photos;
  photos.reserve(limit);
  ImmichMemoryReader reader{json};
  while (const auto asset = reader.next()) {
    if (photos.size() >= limit)
      continue;
    const auto photo = parse_memory_asset(*asset);
    if (photo && photo->may_match_orientation(orientation) &&
        std::none_of(photos.begin(), photos.end(), [&](const ImmichPhoto &other) { return other.id == photo->id; }))
      photos.push_back(*photo);
  }
  if (!reader.valid())
    return {};
  return photos;
}

}  // namespace espframe::native
