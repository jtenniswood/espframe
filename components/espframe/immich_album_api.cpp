#include "immich_album_api.h"
#include "immich_album_catalog.h"

#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_timer.h>
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include <esp_crt_bundle.h>
#endif

#include <algorithm>
#include <memory>

#include "esphome/components/json/json_util.h"

namespace esphome::espframe {
namespace {

// This request runs on the web server task independently of the slideshow.
int fetch_album_list(const std::string &url, const std::string &key, bool verify_ssl,
                     char *buffer, size_t &size) {
  constexpr int64_t budget_us = 4'000'000;
  constexpr int wait_ms = 500;
  const auto deadline = esp_timer_get_time() + budget_us;
  esp_http_client_config_t config{};
  config.url = url.c_str();
  config.timeout_ms = wait_ms;
  config.disable_auto_redirect = true;
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
  if (verify_ssl) config.crt_bundle_attach = esp_crt_bundle_attach;
#else
  if (verify_ssl) return 502;
#endif
  const auto close = [](esp_http_client_handle_t client) { esp_http_client_cleanup(client); };
  const std::unique_ptr<std::remove_pointer_t<esp_http_client_handle_t>, decltype(close)> client(
      esp_http_client_init(&config), close);
  if (!client || esp_http_client_set_header(client.get(), "x-api-key", key.c_str()) != ESP_OK ||
      esp_http_client_set_header(client.get(), "Accept", "application/json") != ESP_OK ||
      esp_http_client_open(client.get(), 0) != ESP_OK) return 502;

  int64_t length;
  do {
    length = esp_http_client_fetch_headers(client.get());
  } while (length == -ESP_ERR_HTTP_EAGAIN && esp_timer_get_time() < deadline);
  if (length < 0) return 502;
  const int status = esp_http_client_get_status_code(client.get());
  if (status == 401 || status == 403) return 403;
  if (status != 200) return 502;
  if (length > static_cast<int64_t>(immich_album_input_capacity)) return 413;

  while (esp_timer_get_time() < deadline) {
    const bool full = size == immich_album_input_capacity;
    char overflow;
    const int read = esp_http_client_read(client.get(), full ? &overflow : buffer + size,
        full ? 1 : std::min<size_t>(4096, immich_album_input_capacity - size));
    if (read == -ESP_ERR_HTTP_EAGAIN) continue;
    if (read < 0) return 502;
    if (read > 0 && full) return 413;
    size += read;
    if ((read == 0 || (length > 0 && size == static_cast<size_t>(length))) &&
        esp_http_client_is_complete_data_received(client.get())) return 200;
    if (read == 0) return 502;
  }
  return 502;
}

bool read_album_catalog(const char *buffer, size_t size, ImmichAlbumCatalog &catalog) {
  JsonDocument filter;
  filter[0]["id"] = true;
  filter[0]["albumName"] = true;
  JsonDocument albums(json::heap_json_allocator());
  if (deserializeJson(albums, buffer, size, DeserializationOption::Filter(filter)) || !albums.is<JsonArray>())
    return false;
  for (JsonObjectConst album : albums.as<JsonArrayConst>())
    catalog.add(album["id"].as<const char *>(), album["albumName"].as<const char *>());
  return true;
}

}  // namespace

void ImmichAlbumApiHandler::set_connection(const std::string &url, const std::string &key, bool verify_ssl) {
  const std::lock_guard lock(this->connection_mutex_);
  this->url_ = url;
  this->key_ = key;
  this->verify_ssl_ = verify_ssl;
}

bool ImmichAlbumApiHandler::canHandle(AsyncWebServerRequest *request) const {
  char path[AsyncWebServerRequest::URL_BUF_SIZE];
  return request->method() == HTTP_POST && request->url_to(path) == immich_albums_path;
}

void ImmichAlbumApiHandler::handleRequest(AsyncWebServerRequest *request) {
  const auto origin = request->get_header("Origin");
  const auto host = request->get_header("Host");
  if (!origin.has_value() || !host.has_value() ||
      (origin.value() != "http://" + host.value() && origin.value() != "https://" + host.value())) {
    request->send(403, "text/plain", "Open the frame settings directly to browse Immich albums.");
    return;
  }
  std::string url, key;
  bool verify_ssl;
  {
    const std::lock_guard lock(this->connection_mutex_);
    url = this->url_;
    key = this->key_;
    verify_ssl = this->verify_ssl_;
  }
  if (!is_valid_http_url(url) || key.empty()) {
    request->send(409, "text/plain", immich_album_error(409));
    return;
  }

  using Buffer = std::unique_ptr<char, decltype(&heap_caps_free)>;
  const Buffer input(static_cast<char *>(heap_caps_malloc(immich_album_input_capacity, MALLOC_CAP_SPIRAM)), heap_caps_free);
  const Buffer output(static_cast<char *>(heap_caps_malloc(immich_album_output_capacity, MALLOC_CAP_SPIRAM)), heap_caps_free);
  size_t size = 0;
  int status = input && output ? fetch_album_list(url + "/api/albums", key, verify_ssl, input.get(), size) : 503;
  ImmichAlbumCatalog catalog(output.get(), immich_album_output_capacity);
  if (status == 200) {
    if (!read_album_catalog(input.get(), size, catalog)) status = 502;
    else if (!catalog.finish()) status = 413;
  }
  if (status != 200) {
    httpd_resp_set_status(*request, immich_album_error_status(status));
    httpd_resp_set_type(*request, "text/plain");
    httpd_resp_sendstr(*request, immich_album_error(status));
    return;
  }
  auto *response = request->beginResponse(200, "application/json",
      reinterpret_cast<const uint8_t *>(output.get()), catalog.size());
  response->addHeader("Cache-Control", "no-store");
  request->send(response);
}

}  // namespace esphome::espframe
