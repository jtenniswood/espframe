#pragma once

#include "immich_helpers.h"

#include <cstring>
#include <string_view>

namespace esphome::espframe {

inline constexpr char immich_albums_path[] = "/espframe/api/v1/immich/albums";
inline constexpr size_t immich_album_input_capacity = 1024 * 1024;
inline constexpr size_t immich_album_output_capacity = 128 * 1024;

// The caller supplies PSRAM for the response. Only the two fields needed by
// the picker are copied out of Immich's album records.
class ImmichAlbumCatalog {
 public:
  ImmichAlbumCatalog(char *data, size_t capacity) : data_(data), capacity_(capacity) {}

  void add(const char *id, const char *name) {
    if (!id || !name || !is_valid_immich_uuid(id) || this->full_) return;
    const size_t name_size = std::strlen(name);
    std::string_view label(name, name_size);
    // Keep unusually long names browsable without splitting a UTF-8 character.
    if (label.size() > 255) {
      size_t end = 255;
      while ((static_cast<unsigned char>(label[end]) & 0xC0) == 0x80) --end;
      label = label.substr(0, end);
    }
    const auto escaped = immich_json_escape(std::string(label));
    constexpr std::string_view id_prefix = "{\"id\":\"";
    constexpr std::string_view name_prefix = "\",\"name\":\"";
    constexpr std::string_view suffix = "\"}";
    const std::string_view uuid(id);
    const size_t length = 2 + id_prefix.size() + uuid.size() + name_prefix.size() + escaped.size() + suffix.size();
    if (length > this->capacity_ - this->size_) {
      this->full_ = true;
      return;
    }
    this->append_(this->size_ == 0 ? "[" : ",");
    this->append_(id_prefix);
    this->append_(uuid);
    this->append_(name_prefix);
    this->append_(escaped);
    this->append_(suffix);
  }

  bool finish() {
    if (this->full_ || this->capacity_ - this->size_ < (this->size_ == 0 ? 2u : 1u)) return false;
    if (this->size_ == 0) this->append_("[");
    this->append_("]");
    return true;
  }

  size_t size() const { return this->size_; }

 private:
  void append_(std::string_view text) {
    std::memcpy(this->data_ + this->size_, text.data(), text.size());
    this->size_ += text.size();
  }

  char *data_;
  size_t capacity_;
  size_t size_{0};
  bool full_{false};
};

inline const char *immich_album_error_status(int status) {
  switch (status) {
    case 403: return "403 Forbidden";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 503: return "503 Service Unavailable";
    default: return "502 Bad Gateway";
  }
}

inline const char *immich_album_error(int status) {
  switch (status) {
    case 401:
    case 403:
      return "Check that the Immich API key is valid and has album.read permission.";
    case 409:
      return "Save the Immich server URL and API key before browsing albums.";
    case 413:
      return "The Immich album list is too large for the frame. Enter the album ID manually.";
    default:
      return "Could not load albums from Immich. Try again or enter the album ID manually.";
  }
}

}  // namespace esphome::espframe
