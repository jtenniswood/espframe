#pragma once

#include "esphome/core/defines.h"

#ifdef USE_HTTP_REQUEST_RESPONSE
#include "esphome/components/http_request/http_request.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

#include "immich_helpers.h"

namespace esphome::espframe {

// Stream the potentially large On This Day response and retain only one
// reservoir-sampled photo, regardless of the number of returned assets.
inline bool sample_immich_memories(http_request::HttpContainer *response,
                                    uint32_t timeout,
                                    ImmichRequestState &state,
                                    const std::string &orientation_filter) {
  struct MemoriesStreamReader {
    esphome::http_request::HttpContainer *container;
    uint32_t last_data_time;
    uint32_t read_timeout;
    uint8_t buf[512];
    size_t buf_len{0};
    size_t buf_pos{0};
    bool eof{false};

    bool fill() {
      if (this->buf_pos < this->buf_len) return true;
      if (this->eof) return false;
      this->buf_pos = 0;
      this->buf_len = 0;
      while (true) {
        int r = this->container->read(this->buf, sizeof(this->buf));
        esphome::App.feed_wdt();
        esphome::yield();
        auto res = esphome::http_request::http_read_loop_result(
          r, this->last_data_time, this->read_timeout,
          this->container->is_read_complete());
        if (res == esphome::http_request::HttpReadLoopResult::RETRY) continue;
        if (res != esphome::http_request::HttpReadLoopResult::DATA) {
          this->eof = true;
          return false;
        }
        this->buf_len = (size_t) r;
        return true;
      }
    }

    int read() {
      if (!this->fill()) return -1;
      return this->buf[this->buf_pos++];
    }
  };

  struct MemoriesJsonParser {
    MemoriesStreamReader *reader;
    ImmichRequestState *state;
    std::string orientation_filter;
    int pending = -1;

    int read() {
      if (this->pending >= 0) {
        int value = this->pending;
        this->pending = -1;
        return value;
      }
      return this->reader->read();
    }

    void unread(int value) {
      this->pending = value;
    }

    int next_non_whitespace() {
      int value;
      do {
        value = this->read();
      } while (value >= 0 && value <= ' ');
      return value;
    }

    bool expect(char expected) {
      return this->next_non_whitespace() == expected;
    }

    bool read_string_after_open(std::string *value) {
      if (value != nullptr) value->clear();
      while (true) {
        int ch = this->read();
        if (ch < 0) return false;
        if (ch == '"') return true;
        if (ch != '\\') {
          if (value != nullptr) value->push_back(static_cast<char>(ch));
          continue;
        }
        int escaped = this->read();
        if (escaped < 0) return false;
        if (escaped == 'u') {
          for (int i = 0; i < 4; i++) {
            if (this->read() < 0) return false;
          }
          if (value != nullptr) value->push_back('?');
          continue;
        }
        if (value == nullptr) continue;
        switch (escaped) {
          case 'b': value->push_back('\b'); break;
          case 'f': value->push_back('\f'); break;
          case 'n': value->push_back('\n'); break;
          case 'r': value->push_back('\r'); break;
          case 't': value->push_back('\t'); break;
          default: value->push_back(static_cast<char>(escaped)); break;
        }
      }
    }

    bool read_key(std::string *key) {
      if (this->next_non_whitespace() != '"') return false;
      return this->read_string_after_open(key);
    }

    bool skip_value_from(int first) {
      if (first < 0) return false;
      if (first == '"') return this->read_string_after_open(nullptr);
      if (first == '{') return this->skip_object();
      if (first == '[') return this->skip_array();
      while (true) {
        int ch = this->read();
        if (ch < 0) return true;
        if (ch == ',' || ch == ']' || ch == '}') {
          this->unread(ch);
          return true;
        }
      }
    }

    bool skip_value() {
      return this->skip_value_from(this->next_non_whitespace());
    }

    bool skip_object() {
      int ch = this->next_non_whitespace();
      if (ch == '}') return true;
      this->unread(ch);
      while (true) {
        if (!this->read_key(nullptr) || !this->expect(':') || !this->skip_value()) {
          return false;
        }
        ch = this->next_non_whitespace();
        if (ch == '}') return true;
        if (ch != ',') return false;
      }
    }

    bool skip_array() {
      int ch = this->next_non_whitespace();
      if (ch == ']') return true;
      this->unread(ch);
      while (true) {
        if (!this->skip_value()) return false;
        ch = this->next_non_whitespace();
        if (ch == ']') return true;
        if (ch != ',') return false;
      }
    }

    bool read_integer_from(int first, int *value) {
      if (first < 0) return false;
      if (first != '-' && (first < '0' || first > '9')) {
        return this->skip_value_from(first);
      }
      std::string raw(1, static_cast<char>(first));
      while (true) {
        int ch = this->read();
        if (ch < 0) break;
        if (ch == ',' || ch == ']' || ch == '}') {
          this->unread(ch);
          break;
        }
        if (ch <= ' ') continue;
        if (ch < '0' || ch > '9') return false;
        raw.push_back(static_cast<char>(ch));
      }
      if (value != nullptr) *value = atoi(raw.c_str());
      return true;
    }

    bool parse_exif_info(int first, int *width, int *height,
                         std::string *orientation) {
      if (first != '{') return this->skip_value_from(first);
      std::string key;
      int ch = this->next_non_whitespace();
      if (ch == '}') return true;
      this->unread(ch);
      while (true) {
        if (!this->read_key(&key) || !this->expect(':')) return false;
        ch = this->next_non_whitespace();
        if (key == "exifImageWidth" || key == "exifImageHeight") {
          int parsed = 0;
          if (!this->read_integer_from(ch, &parsed)) return false;
          if (key == "exifImageWidth") {
            if (width != nullptr) *width = parsed;
          } else if (height != nullptr) {
            *height = parsed;
          }
        } else if (key == "orientation" && ch == '"') {
          if (!this->read_string_after_open(orientation)) return false;
        } else if (!this->skip_value_from(ch)) {
          return false;
        }
        ch = this->next_non_whitespace();
        if (ch == '}') return true;
        if (ch != ',') return false;
      }
    }

    bool parse_asset_object() {
      std::string key;
      std::string asset_id;
      std::string asset_type;
      std::string orientation;
      int width = 0;
      int height = 0;
      int exif_width = 0;
      int exif_height = 0;
      int ch = this->next_non_whitespace();
      if (ch == '}') return true;
      this->unread(ch);
      while (true) {
        if (!this->read_key(&key) || !this->expect(':')) return false;
        if (key == "id" || key == "type") {
          ch = this->next_non_whitespace();
          if (ch == '"') {
            if (!this->read_string_after_open(
                  key == "id" ? &asset_id : &asset_type)) return false;
          } else if (!this->skip_value_from(ch)) {
            return false;
          }
        } else if (key == "width" || key == "height") {
          ch = this->next_non_whitespace();
          int parsed = 0;
          if (!this->read_integer_from(ch, &parsed)) return false;
          if (key == "width") width = parsed;
          else height = parsed;
        } else if (key == "exifInfo") {
          ch = this->next_non_whitespace();
          if (!this->parse_exif_info(ch, &exif_width, &exif_height, &orientation)) {
            return false;
          }
        } else if (!this->skip_value()) {
          return false;
        }
        ch = this->next_non_whitespace();
        if (ch == '}') break;
        if (ch != ',') return false;
      }
      if (!asset_id.empty() && (asset_type.empty() || asset_type == "IMAGE")) {
        const bool has_raw_exif_dimensions = exif_width > 0 && exif_height > 0;
        if (has_raw_exif_dimensions) {
          width = exif_width;
          height = exif_height;
        }
        const bool orientation_matches = immich_memory_asset_matches_orientation(
            width, height, orientation, has_raw_exif_dimensions,
            this->orientation_filter);
        this->state->add_memory_image(asset_id, orientation_matches);
      }
      return true;
    }

    bool parse_assets_array() {
      int ch = this->next_non_whitespace();
      if (ch == ']') return true;
      this->unread(ch);
      while (true) {
        ch = this->next_non_whitespace();
        if (ch == '{') {
          if (!this->parse_asset_object()) return false;
        } else if (!this->skip_value_from(ch)) {
          return false;
        }
        ch = this->next_non_whitespace();
        if (ch == ']') return true;
        if (ch != ',') return false;
      }
    }

    bool parse_memory_object() {
      std::string key;
      int ch = this->next_non_whitespace();
      if (ch == '}') return true;
      this->unread(ch);
      while (true) {
        if (!this->read_key(&key) || !this->expect(':')) return false;
        if (key == "assets") {
          ch = this->next_non_whitespace();
          if (ch != '[' || !this->parse_assets_array()) return false;
        } else if (!this->skip_value()) {
          return false;
        }
        ch = this->next_non_whitespace();
        if (ch == '}') return true;
        if (ch != ',') return false;
      }
    }

    bool parse() {
      if (!this->expect('[')) return false;
      int ch = this->next_non_whitespace();
      if (ch == ']') return true;
      this->unread(ch);
      while (true) {
        ch = this->next_non_whitespace();
        if (ch == '{') {
          if (!this->parse_memory_object()) return false;
        } else if (!this->skip_value_from(ch)) {
          return false;
        }
        ch = this->next_non_whitespace();
        if (ch == ']') return true;
        if (ch != ',') return false;
      }
    }
  };
  MemoriesStreamReader reader;
  reader.container = response;
  reader.last_data_time = millis();
  reader.read_timeout = timeout;
  MemoriesJsonParser parser{&reader, &state, orientation_filter};
  return parser.parse();
}

}  // namespace esphome::espframe
#endif  // USE_HTTP_REQUEST_RESPONSE
