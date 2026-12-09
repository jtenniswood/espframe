#pragma once

#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "configuration_contract_generated.h"
#include "esphome/components/json/json_util.h"
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text/text.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "reset_coordinator.h"
#include "settings_policy.h"

namespace esphome::espframe {

class ConfigurationUpdateScheduler {
 public:
  virtual ~ConfigurationUpdateScheduler() = default;
  virtual void schedule_configuration_update(std::function<void()> &&update) = 0;
};

class ConfigurationApiHandler final : public AsyncWebHandler {
 public:
  explicit ConfigurationApiHandler(ConfigurationUpdateScheduler *scheduler, ResetCoordinator *reset)
      : scheduler_(scheduler), reset_(reset) {}

  void set_display_kind(const char *kind) { this->display_kind_ = kind; }

  bool canHandle(AsyncWebServerRequest *request) const override {
    if (this->find_secret_text_get_(request) != nullptr) return true;
#ifdef USE_ESP32
    char url_buffer[AsyncWebServerRequest::URL_BUF_SIZE];
    StringRef url = request->url_to(url_buffer);
#else
    const auto &url = request->url();
#endif
    if (url == contract::CAPABILITIES_PATH) return request->method() == HTTP_GET;
    return url == contract::CONFIGURATION_PATH &&
           (request->method() == HTTP_GET || request->method() == HTTP_POST);
  }

  void handleRequest(AsyncWebServerRequest *request) override {
    if (const auto *secret = this->find_secret_text_get_(request)) {
      this->send_secret_text_(request, *secret);
      return;
    }
#ifdef USE_ESP32
    char url_buffer[AsyncWebServerRequest::URL_BUF_SIZE];
    StringRef url = request->url_to(url_buffer);
#else
    const auto &url = request->url();
#endif
    if (url == contract::CAPABILITIES_PATH) {
      request->send(200, "application/json", contract::CAPABILITIES_JSON);
      return;
    }

    if (request->method() == HTTP_POST) {
      this->handle_update_(request);
      return;
    }

    this->send_configuration_(request);
  }

  static bool write_public_field(JsonObject values, const contract::ConfigurationField &field) {
    return !field.secret && write_field_value_(values, field);
  }

 protected:
  enum class PendingDomain : uint8_t { SELECT, NUMBER, SWITCH, TEXT };

  struct PendingValue {
    PendingDomain domain;
    void *entity;
    std::string string_value;
    float number_value{0.0f};
    bool bool_value{false};
  };

  const contract::ConfigurationField *find_secret_text_get_(AsyncWebServerRequest *request) const {
    if (request->method() != HTTP_GET) return nullptr;
#ifdef USE_ESP32
    char url_buffer[AsyncWebServerRequest::URL_BUF_SIZE];
    StringRef url = request->url_to(url_buffer);
#else
    const auto &url = request->url();
#endif
    for (const auto &field : contract::CONFIGURATION_FIELDS) {
      if (!field.secret || std::strcmp(field.domain, "text") != 0) continue;
      std::string path = "/text/";
      path += field.entity_name;
      const auto encoded_path = this->encode_url_path_(path);
      if (url == path.c_str() || url == encoded_path.c_str()) return &field;
    }
    return nullptr;
  }

  static std::string encode_url_path_(const std::string &path) {
    static constexpr char HEX[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(path.size());
    for (const unsigned char character : path) {
      const bool unreserved = (character >= 'a' && character <= 'z') ||
                              (character >= 'A' && character <= 'Z') ||
                              (character >= '0' && character <= '9') ||
                              character == '-' || character == '_' || character == '.' || character == '~';
      if (unreserved) {
        encoded += static_cast<char>(character);
      } else {
        encoded += '%';
        encoded += HEX[character >> 4];
        encoded += HEX[character & 0x0F];
      }
    }
    return encoded;
  }

  void send_secret_text_(AsyncWebServerRequest *request, const contract::ConfigurationField &field) const {
    json::JsonBuilder builder;
    JsonObject root = builder.root();
    const bool configured = this->secret_configured_(field);
    root["value"] = "";
    root["state"] = configured ? "********" : "";
    root["configured"] = configured;
    // Older web clients read this flag for the Immich API key only.
    if (std::strcmp(field.key, "api_key") == 0) root["api_key_configured"] = configured;
    const auto payload = builder.serialize();
    auto *response = request->beginResponse(200, "application/json", payload.c_str());
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
  }

  void send_configuration_(AsyncWebServerRequest *request) const {
    json::JsonBuilder builder;
    JsonObject root = builder.root();
    root["api_version"] = contract::API_VERSION;
    root["reset_epoch"] = this->reset_->epoch();
    root["api_key_configured"] = this->secret_configured_("api_key");
    JsonObject secrets = root["secrets_configured"].to<JsonObject>();
    // Only secrets whose entity exists on this firmware are listed, so the web
    // UI can tell a build without that feature from an unset secret.
    for (const auto &field : contract::CONFIGURATION_FIELDS) {
      if (!field.secret || std::strcmp(field.domain, "text") != 0) continue;
      if (find_entity_<text::Text>(App.get_texts(), field.entity_name) == nullptr) continue;
      secrets[field.key] = this->secret_configured_(field);
    }
    JsonObject values = root["values"].to<JsonObject>();
    if (this->display_kind_ != nullptr) values["display_kind"] = this->display_kind_;
    JsonArray unavailable = root["unavailable"].to<JsonArray>();
    for (const auto &field : contract::CONFIGURATION_FIELDS) {
      if (!this->write_field_value_(values, field)) unavailable.add(field.key);
    }
    auto payload = builder.serialize();
    request->send(200, "application/json", payload.c_str());
  }

  template<typename T, typename Collection> static T *find_entity_(const Collection &entities, const char *name) {
    for (auto *entity : entities) {
      if (entity != nullptr && std::strcmp(entity->get_name().c_str(), name) == 0) return entity;
    }
    return nullptr;
  }

  static bool write_field_value_(JsonObject values, const contract::ConfigurationField &field) {
    // Secret fields remain writable through the versioned API but are never
    // serialized into its response.
    if (field.secret) {
      if (std::strcmp(field.domain, "text") != 0) return false;
      return find_entity_<text::Text>(App.get_texts(), field.entity_name) != nullptr;
    }
    if (std::strcmp(field.domain, "select") == 0) {
      auto *entity = find_entity_<select::Select>(App.get_selects(), field.entity_name);
      if (entity == nullptr) return false;
      values[field.key] = entity->current_option().c_str();
      return true;
    }
#ifdef USE_NUMBER
    if (std::strcmp(field.domain, "number") == 0) {
      auto *entity = find_entity_<number::Number>(App.get_numbers(), field.entity_name);
      if (entity == nullptr) return false;
      values[field.key] = entity->state;
      return true;
    }
#endif
    if (std::strcmp(field.domain, "switch") == 0) {
      auto *entity = find_entity_<switch_::Switch>(App.get_switches(), field.entity_name);
      if (entity == nullptr) return false;
      values[field.key] = entity->state;
      return true;
    }
    if (std::strcmp(field.domain, "text") == 0) {
      auto *entity = find_entity_<text::Text>(App.get_texts(), field.entity_name);
      if (entity == nullptr) return false;
      values[field.key] = entity->state;
      return true;
    }
    return false;
  }

  bool secret_configured_(const contract::ConfigurationField &field) const {
    if (!field.secret || std::strcmp(field.domain, "text") != 0) return false;
    auto *entity = find_entity_<text::Text>(App.get_texts(), field.entity_name);
    return entity != nullptr && !entity->state.empty();
  }

  bool secret_configured_(const char *key) const {
    const auto *field = find_field_(key);
    return field != nullptr && this->secret_configured_(*field);
  }

  static const contract::ConfigurationField *find_field_(const char *key) {
    for (const auto &field : contract::CONFIGURATION_FIELDS) {
      if (std::strcmp(field.key, key) == 0) return &field;
    }
    return nullptr;
  }

  static void send_error_(AsyncWebServerRequest *request, int status, const char *code, const char *field = nullptr) {
    json::JsonBuilder builder;
    JsonObject root = builder.root();
    root["api_version"] = contract::API_VERSION;
    root["status"] = "rejected";
    root["error"] = code;
    if (field != nullptr) root["field"] = field;
    // Field validation can reject a request while its parsed document is
    // still live on the HTTP task. Keep the response buffer off that stack.
    std::string payload;
    serializeJson(root, payload);
    request->send(status, "application/json", payload.c_str());
  }

  static bool validate_field_(const contract::ConfigurationField &field, JsonVariantConst value,
                              PendingValue &pending, const char *&error) {
    if (std::strcmp(field.domain, "select") == 0) {
      if (!value.is<const char *>()) {
        error = "invalid_type";
        return false;
      }
      auto *entity = find_entity_<select::Select>(App.get_selects(), field.entity_name);
      const char *option = value.as<const char *>();
      if (entity == nullptr) {
        error = "unavailable";
        return false;
      }
      if (!entity->has_option(option)) {
        error = "invalid_option";
        return false;
      }
      pending.domain = PendingDomain::SELECT;
      pending.entity = entity;
      pending.string_value = option;
      return true;
    }

    if (std::strcmp(field.domain, "number") == 0) {
#ifdef USE_NUMBER
      if (!value.is<float>() || value.is<bool>()) {
        error = "invalid_type";
        return false;
      }
      auto *entity = find_entity_<number::Number>(App.get_numbers(), field.entity_name);
      const float number_value = value.as<float>();
      if (entity == nullptr) {
        error = "unavailable";
        return false;
      }
      const auto &traits = entity->traits;
      if (!std::isfinite(number_value) || number_value < traits.get_min_value() ||
          number_value > traits.get_max_value()) {
        error = "out_of_range";
        return false;
      }
      const float step = traits.get_step();
      const float minimum = traits.get_min_value();
      if (std::isfinite(step) && step > 0.0f && std::isfinite(minimum)) {
        const float steps = (number_value - minimum) / step;
        if (std::fabs(steps - std::round(steps)) > 0.001f) {
          error = "invalid_step";
          return false;
        }
      }
      pending.domain = PendingDomain::NUMBER;
      pending.entity = entity;
      pending.number_value = number_value;
      return true;
#else
      error = "unavailable";
      return false;
#endif
    }

    if (std::strcmp(field.domain, "switch") == 0) {
      if (!value.is<bool>()) {
        error = "invalid_type";
        return false;
      }
      auto *entity = find_entity_<switch_::Switch>(App.get_switches(), field.entity_name);
      if (entity == nullptr) {
        error = "unavailable";
        return false;
      }
      pending.domain = PendingDomain::SWITCH;
      pending.entity = entity;
      pending.bool_value = value.as<bool>();
      return true;
    }

    if (std::strcmp(field.domain, "text") == 0) {
      if (!value.is<const char *>()) {
        error = "invalid_type";
        return false;
      }
      auto *entity = find_entity_<text::Text>(App.get_texts(), field.entity_name);
      const char *text_value = value.as<const char *>();
      if (entity == nullptr) {
        error = "unavailable";
        return false;
      }
      const size_t length = std::strlen(text_value);
      if (length < static_cast<size_t>(entity->traits.get_min_length()) ||
          length > static_cast<size_t>(entity->traits.get_max_length())) {
        error = "invalid_length";
        return false;
      }
      pending.domain = PendingDomain::TEXT;
      pending.entity = entity;
      pending.string_value = text_value;
      if (!validate_configuration_text(field.key, pending.string_value)) {
        error = "invalid_value";
        return false;
      }
      return true;
    }

    error = "unsupported_domain";
    return false;
  }

  void handle_update_(AsyncWebServerRequest *request) {
    if (this->reset_->pending() || this->reset_->failed()) {
      send_error_(request, 409, "reset_pending");
      return;
    }
    if (this->update_pending_.load()) {
      send_error_(request, 409, "update_in_progress");
      return;
    }
    // ESPHome's IDF request wrapper searches the captured form body before the
    // URL query when hasArg()/arg() are used.
    if (!request->hasArg("configuration")) {
      send_error_(request, 400, "missing_configuration");
      return;
    }
    std::string configuration = request->arg("configuration");

    JsonDocument document = json::parse_json(configuration);
    if (!document.is<JsonObject>()) {
      send_error_(request, 400, "invalid_json");
      return;
    }
    JsonObject root = document.as<JsonObject>();
    if (root["api_version"].is<unsigned int>() && root["api_version"].as<unsigned int>() != contract::API_VERSION) {
      send_error_(request, 409, "unsupported_api_version");
      return;
    }
    if (!root["values"].is<JsonObject>()) {
      send_error_(request, 400, "missing_values");
      return;
    }
    const bool has_reset_epoch = root["reset_epoch"].is<uint32_t>();
    // API v1 clients predating reset epochs remain valid after a reset. Clients
    // that send an epoch get stale-session protection from this comparison.
    if (has_reset_epoch && root["reset_epoch"].as<uint32_t>() != this->reset_->epoch()) {
      send_error_(request, 409, "reset_epoch_mismatch");
      return;
    }

    std::vector<PendingValue> pending_values;
    JsonObject values = root["values"].as<JsonObject>();
    pending_values.reserve(values.size());
    size_t developer_index = values.size();
    size_t rotation_index = values.size();
    size_t pairing_index = values.size();
    for (JsonPair pair : values) {
      const char *key = pair.key().c_str();
      const auto *field = find_field_(key);
      if (field == nullptr) {
        send_error_(request, 422, "unknown_field", key);
        return;
      }
      PendingValue pending{};
      const char *error = nullptr;
      if (!validate_field_(*field, pair.value(), pending, error)) {
        send_error_(request, 422, error, key);
        return;
      }
      if (std::strcmp(key, "developer_features_enabled") == 0) developer_index = pending_values.size();
      if (std::strcmp(key, "screen_rotation") == 0) rotation_index = pending_values.size();
      if (std::strcmp(key, "portrait_pairing") == 0) pairing_index = pending_values.size();
      pending_values.push_back(std::move(pending));
    }

    order_rotation_settings(pending_values, developer_index, rotation_index, pairing_index);

    this->update_pending_.store(true);
    this->reset_->set_settings_update_in_progress(true);
    const size_t updated = pending_values.size();
    this->scheduler_->schedule_configuration_update([this, pending_values = std::move(pending_values)]() mutable {
      for (auto &pending : pending_values) this->apply_pending_(pending);
      this->update_pending_.store(false);
      this->reset_->set_settings_update_in_progress(false);
    });

    json::JsonBuilder builder;
    JsonObject response = builder.root();
    response["api_version"] = contract::API_VERSION;
    response["status"] = "accepted";
    response["updated"] = updated;
    auto payload = builder.serialize();
    // ESPHome's IDF web server currently maps unrecognized response codes to
    // 500; its built-in status table does not include 202. The update is still
    // asynchronous and the JSON status remains "accepted", while 200 keeps the
    // browser from treating a successfully queued update as a failure.
    request->send(200, "application/json", payload.c_str());
  }

  static void apply_pending_(PendingValue &pending) {
    switch (pending.domain) {
      case PendingDomain::SELECT: {
        auto *entity = static_cast<select::Select *>(pending.entity);
        // Avoid firing on_value automations for idempotent saves. In
        // particular, re-saving the active photo filter must not flush image
        // slots while firmware-update display recovery is still in flight.
        if (entity->current_option() == pending.string_value) break;
        auto call = entity->make_call();
        call.set_option(pending.string_value.c_str(), pending.string_value.size());
        call.perform();
        break;
      }
      case PendingDomain::NUMBER: {
#ifdef USE_NUMBER
        auto call = static_cast<number::Number *>(pending.entity)->make_call();
        call.set_value(pending.number_value);
        call.perform();
#endif
        break;
      }
      case PendingDomain::SWITCH:
        static_cast<switch_::Switch *>(pending.entity)->control(pending.bool_value);
        break;
      case PendingDomain::TEXT: {
        auto call = static_cast<text::Text *>(pending.entity)->make_call();
        call.set_value(pending.string_value);
        call.perform();
        break;
      }
    }
  }

  const char *display_kind_{nullptr};
  ConfigurationUpdateScheduler *scheduler_;
  ResetCoordinator *reset_;
  std::atomic<bool> update_pending_{false};
};

}  // namespace esphome::espframe
