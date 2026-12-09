#include "wifi_settings.h"

#include <cstring>

#include <nvs.h>

#include "esphome/components/json/json_util.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/components/wifi/scan_list.h"
#include "reset_coordinator.h"
#include "wifi_network_policy.h"

namespace esphome::espframe {
namespace {
constexpr char WIFI_PATH[] = "/espframe/api/v1/wifi";
constexpr char WIFI_NETWORKS_PATH[] = "/espframe/api/v1/wifi/networks";
constexpr char WIFI_NAMESPACE[] = "esphome";

// The primary uses ESPHome's existing NVS key and struct so captive portal
// and Improv provisioning can still replace it independently of this UI.
wifi::SavedWifiSettings load_network(const char *key) {
  wifi::SavedWifiSettings station{};
  nvs_handle_t handle;
  if (nvs_open(WIFI_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return station;
  size_t length = sizeof(station);
  const auto result = nvs_get_blob(handle, key, &station, &length);
  nvs_close(handle);
  if (result != ESP_OK || length != sizeof(station) ||
      station.ssid[32] != '\0' || station.password[64] != '\0') return {};
  return station;
}

bool store_network(const char *key, const wifi::SavedWifiSettings &station) {
  nvs_handle_t handle;
  if (nvs_open(WIFI_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
  auto result = station.ssid[0] ? nvs_set_blob(handle, key, &station, sizeof(station)) : nvs_erase_key(handle, key);
  if (result == ESP_OK) result = nvs_commit(handle);
  nvs_close(handle);
  return result == ESP_OK || result == ESP_ERR_NVS_NOT_FOUND;
}

bool same_origin(AsyncWebServerRequest *request) {
  const auto origin = request->get_header("Origin");
  const auto host = request->get_header("Host");
  return origin.has_value() && host.has_value() &&
         (origin.value() == "http://" + host.value() || origin.value() == "https://" + host.value());
}
void send_wifi_networks(AsyncWebServerRequest *request) {
  json::JsonBuilder data;
  auto networks = data.root()["networks"].to<JsonArray>();
  auto *component = wifi::global_wifi_component;
  if (component != nullptr) {
    wifi::ScanResultsLock lock(component);
    const auto &results = component->get_scan_result();
    for (const auto &entry : results) {
      bool secured = false;
      if (!entry.get_ssid().empty() && wifi::should_show_scan_entry(results, entry, secured)) {
        networks.add(std::string(entry.get_ssid().c_str()));
        if (networks.size() == 12) break;
      }
    }
  }
  const auto payload = data.serialize();
  request->send(200, "application/json", payload.c_str());
}
}  // namespace

void WifiSettingsHandler::setup() { this->primary_key_ = std::to_string(wifi_preference_id()); }

void WifiSettingsHandler::load_backup_network() {
  auto *wifi_component = wifi::global_wifi_component;
  if (wifi_component == nullptr || !wifi_component->has_sta()) return;
  const auto backup = load_network(WIFI_BACKUP_PREFERENCE_KEY);
  if (!backup.ssid[0]) return;
  // A persisted primary replaces the compiled station list in WiFi::start().
  // Leave manually configured YAML stations alone if no primary was saved.
  const auto primary = load_network(this->primary_key_.c_str());
  if (!primary.ssid[0] || std::strcmp(primary.ssid, backup.ssid) == 0) return;
  auto primary_ap = wifi_component->get_sta();
  if (primary_ap.get_ssid() != primary.ssid) return;
  wifi::WiFiAP backup_ap;
  backup_ap.set_ssid(backup.ssid);
  backup_ap.set_password(backup.password);
  backup_ap.set_priority(-1);
  // Keep the primary at index zero while the first connection scan is pending.
  wifi_component->init_sta(2);
  wifi_component->add_sta(primary_ap);
  wifi_component->add_sta(backup_ap);
}

bool WifiSettingsHandler::canHandle(AsyncWebServerRequest *request) const {
  char path[AsyncWebServerRequest::URL_BUF_SIZE];
  const auto url = request->url_to(path);
  return (url == WIFI_PATH && (request->method() == HTTP_GET || request->method() == HTTP_POST)) ||
         (url == WIFI_NETWORKS_PATH && request->method() == HTTP_POST);
}

void WifiSettingsHandler::handleRequest(AsyncWebServerRequest *request) {
  if (request->method() == HTTP_POST) {
    if (!same_origin(request)) {
      request->send(403, "text/plain", "Open the frame settings directly to change Wi-Fi.");
      return;
    }
    if (this->reset_->pending() || this->reset_->failed() || this->reset_->firmware_update_in_progress() ||
        this->reset_->c6_update_in_progress()) {
      request->send(409, "text/plain", "Wait for the frame to finish updating or restarting.");
      return;
    }
    char path[AsyncWebServerRequest::URL_BUF_SIZE];
    if (request->url_to(path) == WIFI_NETWORKS_PATH) {
      send_wifi_networks(request);
      return;
    }
    const auto profile = request->arg("profile");
    const bool backup = profile == "backup";
    const bool remove = profile == "remove_backup";
    const auto ssid = request->arg("ssid");
    const bool keep_password = request->arg("keep_password") == "1";
    const char *key = backup || remove ? WIFI_BACKUP_PREFERENCE_KEY : this->primary_key_.c_str();
    const auto previous = load_network(key);
    if (keep_password && (remove || ssid != previous.ssid)) {
      request->send(400, "text/plain", "Enter the password for this Wi-Fi network.");
      return;
    }
    const std::string password = keep_password ? previous.password : request->arg("password");
    if (!remove && ((profile != "primary" && !backup) || (!keep_password && !request->hasArg("password")) ||
                    !valid_wifi_credentials(ssid, password))) {
      request->send(400, "text/plain", "Enter a Wi-Fi name and a valid password, or leave the password empty for an open network.");
      return;
    }
    if (backup && !load_network(this->primary_key_.c_str()).ssid[0]) {
      request->send(409, "text/plain", "Save a primary network before adding a backup network.");
      return;
    }
    if (!remove && ssid == load_network(backup ? this->primary_key_.c_str() : WIFI_BACKUP_PREFERENCE_KEY).ssid) {
      request->send(400, "text/plain", "Use a different Wi-Fi name for each network.");
      return;
    }
    wifi::SavedWifiSettings station{};
    if (!remove) {
      std::memcpy(station.ssid, ssid.data(), ssid.size());
      std::memcpy(station.password, password.data(), password.size());
    }
    if (!store_network(key, station)) {
      request->send(500, "text/plain", "Could not save Wi-Fi settings. Please retry.");
      return;
    }
  }

  json::JsonBuilder data;
  auto root = data.root();
  const auto primary = load_network(this->primary_key_.c_str());
  const auto backup = load_network(WIFI_BACKUP_PREFERENCE_KEY);
  root["primary_ssid"] = primary.ssid;
  root["backup_ssid"] = backup.ssid;
  root["primary_password_saved"] = primary.password[0] != '\0';
  root["backup_password_saved"] = backup.password[0] != '\0';
  const auto payload = data.serialize();
  auto *response = request->beginResponse(200, "application/json", payload.c_str());
  response->addHeader("Cache-Control", "no-store");
  request->send(response);
}

}  // namespace esphome::espframe
