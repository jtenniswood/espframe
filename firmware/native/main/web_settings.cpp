#if NATIVE_OFFLINE_PHOTOS
#include "i18n.h"
#include "offline_album_cache.h"
#endif
#include "web_settings.h"
#include "c6_firmware_update.h"
#include "configuration_contract_generated.h"
#include "firmware_update.h"
#include "frame_identity.h"
#include "frame_status.h"
#include "immich_album_catalog.h"
#include "immich_http.h"
#include "immich_selection.h"
#include "native_configuration.h"
#include "native_network.h"
#include "native_release_updates.h"
#include "screen_capture.h"
#include "screen_control.h"
#include "web_log_json.h"
#include "native_wireguard.h"
#include "native_tailscale.h"

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_ap_get_sta_list.h"
#include "lwip/sockets.h"
#include "mbedtls/base64.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace espframe::native {
namespace {

constexpr const char *tag = "web-settings";
constexpr size_t auth_capacity = 120;
namespace contract = esphome::espframe::contract;
httpd_handle_t server{};
esp_timer_handle_t restart_timer{};
std::atomic<bool> guarded_restart{};
std::optional<ResetMode> resetting;
// Only the HTTP server task changes this cursor, after a successful settings write.
// No cursor means neither diagnostic endpoint is available.
std::optional<uint32_t> diagnostics_start;
std::string authorization;

extern const char admin_preview_start[] asm("_binary_admin_preview_html_start");
extern const char admin_preview_end[] asm("_binary_admin_preview_html_end");
extern const char admin_cards_start[] asm("_binary_admin_cards_js_gz_start");
extern const char admin_cards_end[] asm("_binary_admin_cards_js_gz_end");
extern const char admin_app_start[] asm("_binary_admin_app_js_gz_start");
extern const char admin_app_end[] asm("_binary_admin_app_js_gz_end");
extern const char shared_page_start[] asm("_binary_native_settings_html_start");
extern const char shared_page_end[] asm("_binary_native_settings_html_end");
extern const char shared_app_start[] asm("_binary_shared_settings_js_gz_start");
extern const char shared_app_end[] asm("_binary_shared_settings_js_gz_end");
extern const char shared_style_start[] asm("_binary_style_css_start");
extern const char shared_style_end[] asm("_binary_style_css_end");
extern const char native_style_start[] asm("_binary_native_settings_css_start");
extern const char native_style_end[] asm("_binary_native_settings_css_end");
extern const char style_start[] asm("_binary_setup_css_start");
extern const char style_end[] asm("_binary_setup_css_end");
extern const char recovery_start[] asm("_binary_recovery_html_start");
extern const char recovery_end[] asm("_binary_recovery_html_end");
extern const char recovery_style_start[] asm("_binary_recovery_css_start");
extern const char recovery_style_end[] asm("_binary_recovery_css_end");
extern const char recovery_script_start[] asm("_binary_recovery_js_start");
extern const char recovery_script_end[] asm("_binary_recovery_js_end");

constexpr auto default_content_policy = "default-src 'self'; frame-ancestors 'none'; form-action 'none'";
constexpr auto shared_admin_content_policy =
    "default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; form-action 'none'";

void set_response_headers(httpd_req_t *request, const char *content_policy = default_content_policy) {
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
  httpd_resp_set_hdr(request, "Content-Security-Policy", content_policy);
}

NativeNetwork &network(httpd_req_t *request) { return *static_cast<NativeNetwork *>(request->user_ctx); }

uint32_t socket_ipv4(const sockaddr_storage &address, socklen_t length) {
  if (address.ss_family == AF_INET && length >= sizeof(sockaddr_in))
    return reinterpret_cast<const sockaddr_in &>(address).sin_addr.s_addr;
#if CONFIG_LWIP_IPV6
  if (address.ss_family == AF_INET6 && length >= sizeof(sockaddr_in6)) {
    // The dual-stack HTTP listener represents IPv4 connections as ::ffff:a.b.c.d.
    constexpr uint8_t mapped_prefix[]{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    const auto &bytes = reinterpret_cast<const sockaddr_in6 &>(address).sin6_addr.s6_addr;
    if (std::memcmp(bytes, mapped_prefix, sizeof(mapped_prefix)) == 0) {
      uint32_t ipv4;
      std::memcpy(&ipv4, bytes + sizeof(mapped_prefix), sizeof(ipv4));
      return ipv4;
    }
  }
#endif
  return 0;
}

uint32_t local_address(httpd_req_t *request) {
  sockaddr_storage address{};
  socklen_t length = sizeof(address);
  if (getsockname(httpd_req_to_sockfd(request), reinterpret_cast<sockaddr *>(&address), &length) != 0)
    return 0;
  return socket_ipv4(address, length);
}

bool hotspot_socket(httpd_req_t *request) {
  return network(request).setup_hotspot_active() &&
         local_address(request) == inet_addr(recovery_host);
}

bool header_is(httpd_req_t *request, const char *name, std::string_view value) {
  char header[256]{};
  return httpd_req_get_hdr_value_str(request, name, header, sizeof(header)) == ESP_OK && value == header;
}

bool same_origin(httpd_req_t *request) {
  char host[248]{};
  return httpd_req_get_hdr_value_str(request, "Host", host, sizeof(host)) == ESP_OK && host[0] != '\0' &&
         header_is(request, "Origin", std::string("http://") + host);
}

bool matches_station_host(httpd_req_t *request, uint32_t station) {
  char header[80]{};
  if (httpd_req_get_hdr_value_str(request, "Host", header, sizeof(header)) != ESP_OK)
    return false;
  std::string_view host(header);
  if (host.ends_with(":80"))
    host.remove_suffix(3);
  char ipv4[INET_ADDRSTRLEN]{};
  const in_addr address{station};
  const auto &hostname = network(request).running_identity().hostname;
  return (inet_ntop(AF_INET, &address, ipv4, sizeof(ipv4)) && host == ipv4) ||
         (!hostname.empty() && host == hostname + ".local");
}

uint32_t peer_address(httpd_req_t *request) {
  sockaddr_storage peer{};
  socklen_t length = sizeof(peer);
  if (getpeername(httpd_req_to_sockfd(request), reinterpret_cast<sockaddr *>(&peer), &length) != 0)
    return 0;
  return socket_ipv4(peer, length);
}

bool from_hotspot_client(httpd_req_t *request) {
  const auto ipv4 = peer_address(request);
  if (!ipv4)
    return false;

  wifi_sta_list_t associated{};
  wifi_sta_mac_ip_list_t addresses{};
  if (esp_wifi_ap_get_sta_list(&associated) != ESP_OK || esp_wifi_ap_get_sta_list_with_ip(&associated, &addresses) != ESP_OK)
    return false;
  for (int i = 0; i < addresses.num; ++i) {
    if (addresses.sta[i].ip.addr == ipv4)
      return true;
  }
  return false;
}

bool authorize(httpd_req_t *request, const char *content_policy = default_content_policy,
               bool *via_wireguard = nullptr) {
  set_response_headers(request, content_policy);
  const auto station = network(request).address().ipv4;
  const auto local = local_address(request);
  const bool lan = station && local == station && !hotspot_socket(request) &&
                   (!authorization.empty() || matches_station_host(request, station));
  bool vpn = false;
  if (station && local != station && !hotspot_socket(request)) {
    char host[258]{};
    if (httpd_req_get_hdr_value_str(request, "Host", host, sizeof(host)) == ESP_OK) {
      const auto peer = ntohl(peer_address(request));
      vpn = wireguard_allows_admin(network(request).station_lease(), ntohl(local), peer, host);
      if (via_wireguard)
        *via_wireguard = vpn;
#if NATIVE_TAILSCALE
      vpn = vpn || tailscale_allows_admin(ntohl(local), peer, host);
#endif
    }
  }
  if (!lan && !vpn) {
    httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "Settings are unavailable on this connection.");
    return false;
  }
  if ((vpn || authorization.empty()) && request->method == HTTP_POST && !same_origin(request)) {
    httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Open settings on the frame to make changes.");
    return false;
  }
  if (authorization.empty())
    return true;
  std::array<char, auth_capacity> header{};
  if (httpd_req_get_hdr_value_str(request, "Authorization", header.data(), header.size()) == ESP_OK &&
      std::strlen(header.data()) == authorization.size()) {
    unsigned difference = 0;
    for (size_t index = 0; index < authorization.size(); ++index)
      difference |= header[index] ^ authorization[index];
    if (difference == 0)
      return true;
  }
  httpd_resp_set_status(request, "401 Unauthorized");
  httpd_resp_set_hdr(request, "WWW-Authenticate", "Basic realm=\"Espframe settings\", charset=\"UTF-8\"");
  httpd_resp_sendstr(request, "Enter the Espframe settings password.");
  return false;
}

esp_err_t asset(httpd_req_t *request, const char *type, const char *start, const char *end) {
  httpd_resp_set_type(request, type);
  return httpd_resp_send(request, start, end - start - 1);
}

esp_err_t serve(httpd_req_t *request, const char *type, const char *start, const char *end) {
  return authorize(request) ? asset(request, type, start, end) : ESP_OK;
}

esp_err_t recovery_asset(httpd_req_t *request, const char *type, const char *start, const char *end) {
  set_response_headers(request);
  if (!hotspot_socket(request) || !header_is(request, "Host", recovery_host))
    return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "Open Wi-Fi setup at http://192.168.4.1.");
  return asset(request, type, start, end);
}

esp_err_t admin_page(httpd_req_t *request) {
  if (!authorize(request, shared_admin_content_policy))
    return ESP_OK;
  return asset(request, "text/html; charset=utf-8", admin_preview_start, admin_preview_end);
}

esp_err_t serve_admin_script(httpd_req_t *request, const char *start, const char *end) {
  if (!authorize(request))
    return ESP_OK;
  httpd_resp_set_type(request, "text/javascript");
  httpd_resp_set_hdr(request, "Content-Encoding", "gzip");
  return httpd_resp_send(request, start, end - start);
}

esp_err_t admin_cards(httpd_req_t *request) {
  return serve_admin_script(request, admin_cards_start, admin_cards_end);
}

esp_err_t redirect_to_wifi_setup(httpd_req_t *request) {
  set_response_headers(request);
  httpd_resp_set_status(request, "302 Found");
  httpd_resp_set_hdr(request, "Location", recovery_url);
  return httpd_resp_send(request, nullptr, 0);
}

esp_err_t captive_not_found(httpd_req_t *request, httpd_err_code_t error) {
  auto &wifi = *static_cast<NativeNetwork *>(httpd_get_global_user_ctx(request->handle));
  if (wifi.setup_hotspot_active() && local_address(request) == inet_addr(recovery_host))
    return redirect_to_wifi_setup(request);
  return httpd_resp_send_err(request, error, nullptr);
}

esp_err_t home_page(httpd_req_t *request) {
  if (hotspot_socket(request)) {
    if (!header_is(request, "Host", recovery_host))
      return redirect_to_wifi_setup(request);
    return recovery_asset(request, "text/html; charset=utf-8", recovery_start, recovery_end);
  }
  return admin_page(request);
}

esp_err_t native_settings(httpd_req_t *request) {
  return serve(request, "text/html; charset=utf-8", shared_page_start, shared_page_end);
}

esp_err_t admin_app(httpd_req_t *request) {
  return serve_admin_script(request, admin_app_start, admin_app_end);
}

esp_err_t redirect_to_admin(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  httpd_resp_set_status(request, "302 Found");
  httpd_resp_set_hdr(request, "Location", "/admin");
  return httpd_resp_send(request, nullptr, 0);
}
esp_err_t shared_app(httpd_req_t *request) { return serve_admin_script(request, shared_app_start, shared_app_end); }
esp_err_t shared_style(httpd_req_t *request) {
  if (hotspot_socket(request))
    return recovery_asset(request, "text/css", shared_style_start, shared_style_end);
  return serve(request, "text/css", shared_style_start, shared_style_end);
}
esp_err_t native_style(httpd_req_t *request) { return serve(request, "text/css", native_style_start, native_style_end); }
esp_err_t style(httpd_req_t *request) {
  if (hotspot_socket(request))
    return recovery_asset(request, "text/css", style_start, style_end);
  return serve(request, "text/css", style_start, style_end);
}
esp_err_t recovery_style(httpd_req_t *request) {
  return recovery_asset(request, "text/css", recovery_style_start, recovery_style_end);
}
esp_err_t recovery_script(httpd_req_t *request) {
  return recovery_asset(request, "text/javascript", recovery_script_start, recovery_script_end);
}

esp_err_t recovery_status(httpd_req_t *request) {
  set_response_headers(request);
  if (!hotspot_socket(request) || !header_is(request, "Host", recovery_host))
    return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "The Wi-Fi setup hotspot is unavailable.");
  using Status = NativeNetwork::RecoveryStatus;
  auto &wifi = network(request);
  const auto status = wifi.recovery_status();
  const auto address = wifi.address();
  const auto ip = esp_ip4_addr_t{address.ipv4};
  httpd_resp_set_type(request, "application/json");
  if (status != Status::Joining && ip.addr) {
    char body[96]{};
    const char *web_settings = address.web == NativeNetwork::WebStatus::Disabled ? "false" : "true";
    std::snprintf(body, sizeof(body), "{\"status\":\"connected\",\"ipv4\":\"" IPSTR "\",\"web_settings\":%s}",
                  IP2STR(&ip), web_settings);
    return httpd_resp_sendstr(request, body);
  }
  if (status == Status::Saved)
    return httpd_resp_sendstr(request, "{\"status\":\"saved\"}");
  if (status == Status::Joining)
    return httpd_resp_sendstr(request, "{\"status\":\"joining\"}");
  if (status == Status::Failed)
    return httpd_resp_sendstr(request, "{\"status\":\"failed\"}");
  return httpd_resp_sendstr(request, "{\"status\":\"ready\"}");
}

esp_err_t send_wifi_networks(httpd_req_t *request, const NativeNetwork::Reply &scan, bool details, bool wrap = false) {
  std::unique_ptr<cJSON, decltype(&cJSON_Delete)> names(cJSON_CreateArray(), cJSON_Delete);
  if (!names)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, nullptr);
  for (uint8_t i = 0; i < scan.count; ++i) {
    const auto &entry = scan.networks[i];
    const auto *ssid = entry.ssid.data();
    bool duplicate = false;
    for (uint8_t j = 0; j < i; ++j)
      duplicate |= std::strcmp(ssid, scan.networks[j].ssid.data()) == 0;
    if (duplicate)
      continue;
    auto *name = details ? cJSON_CreateObject() : cJSON_CreateString(ssid);
    if (details && name && (!cJSON_AddStringToObject(name, "ssid", ssid) ||
                            !cJSON_AddNumberToObject(name, "rssi", entry.rssi) ||
                            !cJSON_AddBoolToObject(name, "secured", entry.secured))) {
      cJSON_Delete(name);
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, nullptr);
    }
    if (!name || !cJSON_AddItemToArray(names.get(), name)) {
      cJSON_Delete(name);
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, nullptr);
    }
  }
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> object(wrap ? cJSON_CreateObject() : nullptr, cJSON_Delete);
  if (wrap && (!object || !cJSON_AddItemToObject(object.get(), "networks", names.get())))
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, nullptr);
  if (wrap) names.release();
  const std::unique_ptr<char, decltype(&cJSON_free)> body(cJSON_PrintUnformatted(wrap ? object.get() : names.get()), cJSON_free);
  if (!body)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, nullptr);
  httpd_resp_set_type(request, "application/json");
  return httpd_resp_sendstr(request, body.get());
}

esp_err_t recovery_networks(httpd_req_t *request) {
  set_response_headers(request);
  auto &wifi = network(request);
  if (!hotspot_socket(request) || !header_is(request, "Host", recovery_host))
    return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "The Wi-Fi setup hotspot is unavailable.");

  const auto scan = wifi.setup_networks();
  if (!scan) {
    httpd_resp_set_status(request, "202 Accepted");
    return httpd_resp_send(request, nullptr, 0);
  }

  char query[16]{};
  const bool details = httpd_req_get_url_query_str(request, query, sizeof(query)) == ESP_OK &&
                       std::string_view(query) == "details=1";
  return send_wifi_networks(request, *scan, details);
}

esp_err_t scan_wifi_settings(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  if (!same_origin(request))
    return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Open the frame settings directly to look for Wi-Fi networks.");
  NativeNetwork::Reply scan{};
  if (esp_timer_is_active(restart_timer) || !network(request).scan_for_admin(scan)) {
    httpd_resp_set_status(request, "503 Service Unavailable");
    return httpd_resp_sendstr(request, "Could not scan for nearby networks.");
  }
  return send_wifi_networks(request, scan, false, true);
}

esp_err_t recover_wifi(httpd_req_t *request) {
  set_response_headers(request);
  if (!hotspot_socket(request) || !header_is(request, "Host", recovery_host) ||
      !header_is(request, "Origin", recovery_url) || !from_hotspot_client(request))
    return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Join the frame's Wi-Fi setup hotspot to continue.");

  std::array<uint8_t, 2 + 32 + 64> body{};
  if (!header_is(request, "Content-Type", "application/octet-stream") ||
      request->content_len == 0 || request->content_len > body.size())
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Enter a valid Wi-Fi network name and password.");
  size_t offset = 0;
  while (offset < request->content_len) {
    const int bytes = httpd_req_recv(request, reinterpret_cast<char *>(body.data() + offset), request->content_len - offset);
    if (bytes <= 0)
      return ESP_FAIL;
    offset += bytes;
  }
  const auto credentials = WifiCredentials::from_length_prefixed({body.data(), offset});
  if (!credentials)
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Enter a valid Wi-Fi network name and password.");
  if (esp_timer_is_active(restart_timer) || !network(request).submit_recovery(*credentials)) {
    httpd_resp_set_status(request, "409 Conflict");
    return httpd_resp_sendstr(request, "The frame is already connecting or restarting.");
  }
  httpd_resp_set_status(request, "202 Accepted");
  return httpd_resp_sendstr(request, "Connecting to Wi-Fi.");
}

esp_err_t current(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  Settings settings;
  std::unique_ptr<cJSON, decltype(&cJSON_Delete)> document(cJSON_CreateObject(), cJSON_Delete);
  if (!settings.read() || !document ||
      !settings.add_playback_fields(document.get()) ||
      !cJSON_AddNumberToObject(document.get(), "text_shadow_strength", settings.legacy_text_shadow_strength()) ||
      !settings.add_stock_update_preferences(document.get()) ||
      !cJSON_AddBoolToObject(document.get(), "live_photo_settings", true) ||
      !cJSON_AddBoolToObject(document.get(), "api_key_configured", settings.has_immich()) ||
      !cJSON_AddNumberToObject(document.get(), "reset_epoch", settings.reset_epoch) ||
      !cJSON_AddStringToObject(document.get(), "reset_path", contract::RESET_PATH) ||
      !cJSON_AddBoolToObject(document.get(), "factory_reset", true) ||
      !cJSON_AddBoolToObject(document.get(), "firmware_update", can_update_firmware()) ||
      !cJSON_AddStringToObject(document.get(), "board_revision", NATIVE_BOARD))
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Unable to load settings.");
  if (!add_clock_timezones(document.get()))
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Unable to load timezones.");
  std::unique_ptr<char, decltype(&cJSON_free)> body(cJSON_PrintUnformatted(document.get()), cJSON_free);
  if (!body)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Unable to load settings.");
  httpd_resp_set_type(request, "application/json");
  return httpd_resp_sendstr(request, body.get());
}

esp_err_t update(httpd_req_t *request) {
  bool via_wireguard = false;
  if (!authorize(request, default_content_policy, &via_wireguard))
    return ESP_OK;
  char mime[40]{};
  if (httpd_req_get_hdr_value_str(request, "Content-Type", mime, sizeof(mime)) != ESP_OK ||
      std::string_view(mime) != "application/json" ||
      request->content_len == 0 || request->content_len > Settings::max_json_size)
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Expected playback settings as JSON.");
  if (esp_timer_is_active(restart_timer)) {
    httpd_resp_set_status(request, "409 Conflict");
    return httpd_resp_sendstr(request, "The frame is restarting.");
  }

  auto body = std::make_unique<char[]>(request->content_len + 1);
  size_t received = 0;
  while (received < request->content_len) {
    const int bytes = httpd_req_recv(request, body.get() + received, request->content_len - received);
    if (bytes <= 0)
      return ESP_FAIL;
    received += bytes;
  }
  body[received] = '\0';
  const WireguardSettingsReply reply(via_wireguard ? httpd_req_to_sockfd(request) : -1);
  const auto previous_ntp_revision = ntp_settings_revision.load(std::memory_order_relaxed);
  bool restart_required = false;
  if (std::memchr(body.get(), '\0', received) || !Settings::save_playback(body.get(), &restart_required))
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Check the Immich connection and playback settings.");
  if (restart_required && esp_timer_start_once(restart_timer, 800'000) != ESP_OK)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Saved. Restart the frame to apply settings.");
  if (!restart_required && previous_ntp_revision != ntp_settings_revision.load(std::memory_order_relaxed))
    static_cast<NativeNetwork *>(request->user_ctx)->request_time_sync();
  httpd_resp_set_type(request, "application/json");
  return httpd_resp_sendstr(request, restart_required ? "{\"saved\":true,\"restart_required\":true}"
                                                     : "{\"saved\":true,\"restart_required\":false}");
}

esp_err_t send_configuration(httpd_req_t *request, const cJSON *document, const char *status = "200 OK") {
  const std::unique_ptr<char, decltype(&cJSON_free)> body(document ? cJSON_PrintUnformatted(document) : nullptr, cJSON_free);
  if (!body)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Unable to load configuration.");
  httpd_resp_set_status(request, status);
  httpd_resp_set_type(request, "application/json");
  return httpd_resp_sendstr(request, body.get());
}

esp_err_t immich_albums(httpd_req_t *request) {
  using namespace esphome::espframe;
  if (!authorize(request)) return ESP_OK;
  if (!same_origin(request))
    return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Open the frame settings directly to browse Immich albums.");

  const auto send_error = [&](int status) {
    httpd_resp_set_status(request, immich_album_error_status(status));
    httpd_resp_set_type(request, "text/plain");
    return httpd_resp_sendstr(request, immich_album_error(status));
  };
  Settings settings;
  if (!settings.read() || !settings.has_immich()) return send_error(409);

  using Buffer = std::unique_ptr<char, decltype(&heap_caps_free)>;
  const Buffer input(static_cast<char *>(heap_caps_malloc(immich_album_input_capacity, MALLOC_CAP_SPIRAM)), heap_caps_free);
  const Buffer output(static_cast<char *>(heap_caps_malloc(immich_album_output_capacity, MALLOC_CAP_SPIRAM)), heap_caps_free);
  if (!input || !output) return send_error(503);
  size_t size = 0;
  const std::atomic<bool> cancelled{false};
  {
    ImmichHttp http(cancelled);
    const int status = http.read(settings.immich_url + "/albums", settings.immich_key.c_str(), {},
        {reinterpret_cast<uint8_t *>(input.get()), immich_album_input_capacity}, size, esp_timer_get_time() + 4'000'000);
    if (status != 200) return send_error(status == 401 ? 403 : status);
  }
  ImmichAlbumCatalog catalog(output.get(), immich_album_output_capacity);
  if (!read_album_catalog({input.get(), size}, catalog)) return send_error(502);
  if (!catalog.finish()) return send_error(413);
  httpd_resp_set_type(request, "application/json");
  return httpd_resp_send(request, output.get(), catalog.size());
}

esp_err_t capabilities(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> document(configuration_capabilities(), cJSON_Delete);
  return send_configuration(request, document.get());
}

esp_err_t wireguard_state(httpd_req_t *request) {
  bool via_wireguard = false;
  if (!authorize(request, default_content_policy, &via_wireguard))
    return ESP_OK;
  static std::optional<uint32_t> wireguard_revision;
  static bool restart_required{};
  const auto revision = Settings::storage_revision();
  if (wireguard_revision != revision) {
    Settings saved;
    if (saved.read()) {
      restart_required = network(request).wireguard_restart_required(saved);
      wireguard_revision = revision;
    }
  }
  const auto state = wireguard_status();
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> body(cJSON_CreateObject(), cJSON_Delete);
  if (!body || !cJSON_AddBoolToObject(body.get(), "running", state.running) ||
      !cJSON_AddBoolToObject(body.get(), "connected", state.connected) ||
      !cJSON_AddBoolToObject(body.get(), "via_wireguard", via_wireguard) ||
      (wireguard_revision == revision && !cJSON_AddBoolToObject(body.get(), "restart_required", restart_required)) ||
      (state.handshake_age && !cJSON_AddNumberToObject(body.get(), "handshake_age", *state.handshake_age)))
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Unable to read WireGuard status.");
  return send_configuration(request, body.get());
}

#if NATIVE_TAILSCALE
esp_err_t tailscale_configuration(httpd_req_t *request) {
  // HTTP handlers run on the same server task. Tie the bearer login URL to
  // the browser tab that started enrollment, even on a passwordless LAN.
  static std::string login_viewer;
  if (!authorize(request))
    return ESP_OK;
  if (wireguard_stopped_live())
    resume_tailscale_after_wireguard();
  const bool wireguard_active = tailscale_blocked_by_wireguard();
  if (request->method == HTTP_GET) {
    const auto status = tailscale_status();
    if (std::string_view(status.state) == "connected")
      login_viewer.clear();
    const bool show_login = !login_viewer.empty() && header_is(request, "X-Espframe-Enrollment", login_viewer);
    const auto &net = network(request);
    const auto photos = frame_status.read();
    const char *immich = !photos.configured || !net.photo_uses_tailscale() ? "needs_url" :
        net.photo_connection() == 0 || photos.contact == ImmichResponse::Pending ? "checking" :
        photos.contact == ImmichResponse::Responding ? "reachable" :
        photos.contact == ImmichResponse::Rejected ? "rejected" : "unreachable";
    const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> body(cJSON_CreateObject(), cJSON_Delete);
    if (!body || !cJSON_AddStringToObject(body.get(), "state", wireguard_active ? "wireguard" : status.state) ||
        !cJSON_AddBoolToObject(body.get(), "enabled", !wireguard_active && status.enabled) ||
        !cJSON_AddStringToObject(body.get(), "immich", immich) ||
        (!status.address.empty() && !cJSON_AddStringToObject(body.get(), "address", status.address.c_str())) ||
        (show_login && !status.login_url.empty() &&
         !cJSON_AddStringToObject(body.get(), "login_url", status.login_url.c_str())))
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Unable to read Tailscale status.");
    return send_configuration(request, body.get());
  }
  if (!same_origin(request))
    return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Open settings on the frame to make changes.");
  std::array<char, 10> data{};
  if (!header_is(request, "Content-Type", "text/plain") || !request->content_len || request->content_len > data.size())
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Choose connect or disconnect.");
  size_t offset = 0;
  while (offset < request->content_len) {
    const int bytes = httpd_req_recv(request, data.data() + offset, request->content_len - offset);
    if (bytes <= 0)
      return ESP_FAIL;
    offset += bytes;
  }
  const std::string_view action(data.data(), offset);
  if (action != "connect" && action != "disconnect")
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Choose connect or disconnect.");
  std::array<char, 33> viewer{};
  if (httpd_req_get_hdr_value_str(request, "X-Espframe-Enrollment", viewer.data(), viewer.size()) != ESP_OK ||
      std::strlen(viewer.data()) != viewer.size() - 1 ||
      std::string_view(viewer.data()).find_first_not_of("0123456789abcdef") != std::string_view::npos)
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Reload the page and try again.");
  Settings saved;
  const bool wireguard_selected = action == "connect" && (!saved.read() || saved.wireguard.enabled);
  if (wireguard_active || wireguard_selected || !request_tailscale(action == "connect" ? TailscaleAction::Connect : TailscaleAction::Disconnect)) {
    httpd_resp_set_status(request, "409 Conflict");
    return httpd_resp_sendstr(request, wireguard_active || wireguard_selected ? "Turn off WireGuard to use Tailscale." :
                              "Tailscale is busy.");
  }
  httpd_resp_set_status(request, "202 Accepted");
  if (action == "connect")
    network(request).request_time_sync();
  login_viewer = action == "connect" ? viewer.data() : "";
  return httpd_resp_sendstr(request, "Tailscale request accepted.");
}
#endif

esp_err_t wifi_firmware(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  if (request->method == HTTP_GET) {
    const auto status = c6_firmware_status();
    const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> body(cJSON_CreateObject(), cJSON_Delete);
    if (!body || !cJSON_AddStringToObject(body.get(), "current", status.current.c_str()) ||
        !cJSON_AddStringToObject(body.get(), "latest", status.latest.c_str()) ||
        !cJSON_AddStringToObject(body.get(), "status", status.state))
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Unable to read Wi-Fi firmware status.");
    return send_configuration(request, body.get());
  }
  if (!same_origin(request))
    return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Open settings on the frame to make changes.");
  if (!header_is(request, "Content-Type", "text/plain") ||
      (request->content_len != 5 && request->content_len != 7))
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Choose check or install.");
  std::array<char, 7> data{};
  size_t offset = 0;
  while (offset < request->content_len) {
    const auto bytes = httpd_req_recv(request, data.data() + offset, request->content_len - offset);
    if (bytes <= 0)
      return ESP_FAIL;
    offset += bytes;
  }
  const std::string_view action(data.data(), offset);
  if (action != "check" && action != "install")
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Choose check or install.");
  if (esp_timer_is_active(restart_timer) || network(request).busy() ||
      !request_c6_firmware_update(action == "install")) {
    httpd_resp_set_status(request, "409 Conflict");
    return httpd_resp_sendstr(request, "The frame is busy.");
  }
  httpd_resp_set_status(request, "202 Accepted");
  return httpd_resp_sendstr(request, "Wi-Fi firmware request accepted.");
}

esp_err_t configuration(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  static const auto boot = esp_random();
  const auto revision = Settings::storage_revision();
  const auto search_api = active_immich_search_api.load(std::memory_order_relaxed);
  const auto solar_times = frame_status.solar_times();
  char etag[44]{};
  std::snprintf(etag, sizeof(etag), "W/\"%08" PRIx32 "-%08" PRIx32 "-%u-%d-%d\"", boot, revision,
                static_cast<unsigned>(search_api), solar_times ? solar_times->sunrise : -1,
                solar_times ? solar_times->sunset : -1);
  if (header_is(request, "If-None-Match", etag)) {
    httpd_resp_set_hdr(request, "ETag", etag);
    httpd_resp_set_status(request, "304 Not Modified");
    return httpd_resp_send(request, nullptr, 0);
  }
  Settings settings;
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> document(
      settings.read() ? configuration_snapshot(settings, solar_times) : nullptr, cJSON_Delete);
  if (document)
    httpd_resp_set_hdr(request, "ETag", etag);
  return send_configuration(request, document.get());
}

esp_err_t status(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  // Observe completion before reading the state the player published for it.
  const bool screen_pending = screen_control.pending();
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> document(
      frame_status_snapshot(frame_status.read(), network(request).photo_connection() != 0,
                            esp_timer_is_active(restart_timer), screen_pending), cJSON_Delete);
  return send_configuration(request, document.get());
}

esp_err_t diagnostic_error(httpd_req_t *request, const char *status, const char *message) {
  httpd_resp_set_status(request, status);
  httpd_resp_set_type(request, "text/plain; charset=utf-8");
  return httpd_resp_sendstr(request, message);
}

bool authorize_diagnostics(httpd_req_t *request) {
  if (!authorize(request))
    return false;
  if (!diagnostics_start) {
    diagnostic_error(request, "403 Forbidden", "Enable Diagnostics on the frame first.");
    return false;
  }
  if (esp_timer_is_active(restart_timer)) {
    diagnostic_error(request, "409 Conflict", "Wait for the frame to restart and try again.");
    return false;
  }
  return true;
}

esp_err_t diagnostic_frame(httpd_req_t *request) {
  if (!authorize_diagnostics(request))
    return ESP_OK;
  ScreenCapture capture;
  switch (capture_screen(capture)) {
    case CaptureResult::Asleep:
      return diagnostic_error(request, "409 Conflict", "Wake the frame to capture the screen.");
    case CaptureResult::Busy:
      return diagnostic_error(request, "409 Conflict", "Wait for a photo to appear, then capture again.");
    case CaptureResult::NoMemory:
      return diagnostic_error(request, "503 Service Unavailable", "Not enough free memory to capture. Try again shortly.");
    case CaptureResult::Ready:
      break;
  }
  // The browser converts the little-endian RGB565 snapshot to PNG. The
  // player is free to draw the next frame throughout the network transfer.
  char geometry[24]{};
  std::snprintf(geometry, sizeof(geometry), "%d,%d", capture.width, capture.height);
  httpd_resp_set_hdr(request, "X-Frame-Geometry", geometry);
  httpd_resp_set_type(request, "application/octet-stream");
  // A slow reader must not keep the single settings server busy indefinitely.
  const auto deadline = esp_timer_get_time() + 15'000'000;
  const auto *bytes = reinterpret_cast<const char *>(capture.pixels.get());
  constexpr size_t size = pixel_count * sizeof(uint16_t);
  constexpr size_t chunk = 16 * 1024;
  for (size_t offset = 0; offset < size; offset += chunk) {
    if (esp_timer_get_time() >= deadline ||
        httpd_resp_send_chunk(request, bytes + offset, std::min(chunk, size - offset)) != ESP_OK)
      return ESP_FAIL;
  }
  return httpd_resp_send_chunk(request, nullptr, 0);
}

esp_err_t diagnostic_logs(httpd_req_t *request) {
  if (!authorize_diagnostics(request))
    return ESP_OK;
  constexpr size_t capacity = WebLogBuffer::export_capacity;
  std::unique_ptr<char[], decltype(&std::free)> buffer(
      static_cast<char *>(heap_caps_malloc(capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)), std::free);
  if (!buffer)
    return diagnostic_error(request, "503 Service Unavailable", "Not enough free memory to export logs. Try again shortly.");
  const auto size = export_web_logs(*diagnostics_start, std::span<char, capacity>(buffer.get(), capacity));
  if (!size)
    return diagnostic_error(request, "503 Service Unavailable", "The log buffer is unavailable. Restart the frame and try again.");
  if (*size == 0)
    return diagnostic_error(request, "409 Conflict", "No new log entries yet. Reproduce the issue and try again.");
  httpd_resp_set_type(request, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(request, "Content-Disposition", "attachment; filename=espframe-device-logs.txt");
  return httpd_resp_send(request, buffer.get(), *size);
}

esp_err_t logs(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;

  uint32_t after = 0;
  if (const auto length = httpd_req_get_url_query_len(request)) {
    constexpr std::string_view prefix = "after=";
    std::array<char, prefix.size() + 10 + 1> query{};
    if (length >= query.size() || httpd_req_get_url_query_str(request, query.data(), query.size()) != ESP_OK ||
        !std::string_view(query.data(), length).starts_with(prefix))
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid log position.");
    const auto end = query.data() + length;
    const auto parsed = std::from_chars(query.data() + prefix.size(), end, after);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid log position.");
  }

  std::array<WebLogLine, 12> lines{};
  const auto page = read_web_logs(after, lines);
  if (!page.count) {
    const auto response = empty_web_log_response(page.boot);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, response.data());
  }
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> body(cJSON_CreateObject(), cJSON_Delete);
  auto *entries = start_web_log_page(body.get(), page);
  if (!entries)
    return send_configuration(request, nullptr);
  for (size_t i = 0; i < page.count; ++i) {
    if (!append_web_log_entry(entries, lines[i]))
      return send_configuration(request, nullptr);
  }
  return send_configuration(request, body.get());
}

esp_err_t configuration_reply(httpd_req_t *request, const ConfigurationUpdate &result) {
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> body(cJSON_CreateObject(), cJSON_Delete);
  if (!body ||
      (result.error && (!cJSON_AddStringToObject(body.get(), "error", result.error) ||
                        (!result.field.empty() && !cJSON_AddStringToObject(body.get(), "field", result.field.c_str())))) ||
      (!result.error && (!cJSON_AddNumberToObject(body.get(), "api_version", contract::API_VERSION) ||
                         !cJSON_AddStringToObject(body.get(), "status", "accepted") ||
                         !cJSON_AddNumberToObject(body.get(), "updated", result.updated) ||
                         !cJSON_AddBoolToObject(body.get(), "restart_required", result.restart_required))))
    return send_configuration(request, nullptr);
  if (result.frame_name && !cJSON_AddStringToObject(body.get(), "frame_hostname",
                                                   network(request).identity_for(*result.frame_name).hostname.c_str()))
    return send_configuration(request, nullptr);
  return send_configuration(request, body.get(), result.status);
}

#if NATIVE_OFFLINE_PHOTOS
constexpr char offline_photo_path[] = "/espframe/api/v1/offline-photos";

const char *card_state_name(CardState state) {
  switch (state) {
    case CardState::NoResponse: return "no_response";
    case CardState::Unformatted: return "unformatted";
    case CardState::Ready: return "ready";
    case CardState::Full: return "full";
    case CardState::Changed: return "changed";
    case CardState::Error: return "error";
    case CardState::Unknown: return "unknown";
  }
  return "unknown";
}

bool add_card_status(cJSON *result) {
  const auto report = offline_card.report();
  const auto &card = report.info;
  const auto format = report.action == CardAction::Format;
  const auto test = report.action == CardAction::Test;
  const auto status = report.busy ? "formatting" : card.readable() ? "complete" : "failed";
  const bool mounted = offline_photo_card_mounted.load() && offline_photo_card_total_mib.load();
  return cJSON_AddStringToObject(result, "format_status", format ? status : "idle") &&
         cJSON_AddStringToObject(result, "card_state", card_state_name(card.state)) &&
         cJSON_AddStringToObject(result, "card_action", format ? "format" : test ? "test" : "probe") &&
         cJSON_AddBoolToObject(result, "card_busy", report.busy) &&
         cJSON_AddStringToObject(result, "format_token", report.token.c_str()) &&
         cJSON_AddStringToObject(result, "card_model", card.model.c_str()) &&
         cJSON_AddStringToObject(result, "filesystem", card.filesystem) &&
         cJSON_AddNumberToObject(result, "card_capacity_mib", card.capacity_mib) &&
         cJSON_AddNumberToObject(result, "card_total_mib", mounted ? offline_photo_card_total_mib.load() : card.total_mib) &&
         cJSON_AddNumberToObject(result, "card_free_mib", mounted ? offline_photo_card_free_mib.load() : card.free_mib) &&
         cJSON_AddNumberToObject(result, "read_kib_s", card.read_kib_s) &&
         cJSON_AddNumberToObject(result, "write_kib_s", card.write_kib_s);
}

esp_err_t offline_photos(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  if (!active_offline_developer_features.load())
    return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, nullptr);
  const char *response_status = "200 OK";
  if (request->method == HTTP_POST) {
    if (!same_origin(request))
      return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, nullptr);
    std::array<char, 384> command{};
    if (request->content_len == 0 || request->content_len >= command.size())
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, nullptr);
    size_t received = 0;
    while (received < request->content_len) {
      const auto bytes = httpd_req_recv(request, command.data() + received, request->content_len - received);
      if (bytes <= 0)
        return ESP_FAIL;
      received += bytes;
    }
    const std::string_view body{command.data(), received};
    if (body == "probe" || body == "test" || body.starts_with("format:")) {
      const auto action = body == "probe" ? CardAction::Probe : body == "test" ? CardAction::Test : CardAction::Format;
      const auto token = action == CardAction::Format ? body.substr(7) : std::string_view{};
      if (!offline_card.request(action, token)) {
        httpd_resp_set_status(request, "409 Conflict");
        return httpd_resp_sendstr(request, "Check the card again before continuing.");
      }
      response_status = "202 Accepted";
    } else if (offline_card.pending() != CardAction::None) {
      httpd_resp_set_status(request, "409 Conflict");
      return httpd_resp_sendstr(request, "Wait for the SD card operation to finish.");
    } else if (body == "sync" || body == "screen_off" || body == "cancel" || body == "clear") {
      if (!offline_photo_source_selected.load() || !offline_photo_card_mounted.load())
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Set up a photo source and insert an SD card.");
      if ((body == "sync" || body == "screen_off") && offline_photo_sync_running.load()) {
        httpd_resp_set_status(request, "409 Conflict");
        return httpd_resp_sendstr(request, "A sync is already running.");
      }
      offline_photo_command = body == "sync" ? OfflinePhotoCommand::Sync :
                              body == "screen_off" ? OfflinePhotoCommand::ScreenOff :
                              body == "cancel" ? OfflinePhotoCommand::Cancel : OfflinePhotoCommand::Clear;
    } else {
      const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> update(cJSON_ParseWithOpts(command.data(), nullptr, true),
                                                                cJSON_Delete);
      constexpr std::array settings_keys{
          "offline_cache_enabled", "offline_cache_limit_gib", "offline_album_id", "offline_sync_frequency",
          "offline_sync_minute", "offline_sync_screen_off"};
      if (!cJSON_IsObject(update.get()) || !update->child)
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, nullptr);
      const cJSON *field;
      cJSON_ArrayForEach(field, update.get()) {
        if (std::ranges::find(settings_keys, std::string_view{field->string}) == settings_keys.end())
          return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, nullptr);
      }
      const auto saved = Settings::update_playback(update.get());
      if (saved == Settings::UpdateResult::Invalid)
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, nullptr);
      if (saved != Settings::UpdateResult::Saved && saved != Settings::UpdateResult::SavedLive &&
          saved != Settings::UpdateResult::Unchanged)
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, nullptr);
    }
  }
  const auto preferences = OfflineCachePreferences::unpack(active_offline_preferences.load());
  Settings saved;
  if (!saved.read())
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, nullptr);
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> result(cJSON_CreateObject(), cJSON_Delete);
  if (!result ||
      !cJSON_AddBoolToObject(result.get(), "enabled", preferences.enabled) ||
      !cJSON_AddStringToObject(result.get(), "album_id", saved.offline_album_id.c_str()) ||
      !cJSON_AddNumberToObject(result.get(), "limit_gib", preferences.gib_limit) ||
      !cJSON_AddNumberToObject(result.get(), "frequency", static_cast<uint8_t>(preferences.schedule.frequency)) ||
      !cJSON_AddNumberToObject(result.get(), "minute", preferences.schedule.minute_of_day) ||
      !cJSON_AddBoolToObject(result.get(), "prefer_screen_off", preferences.schedule.prefer_screen_off) ||
      !cJSON_AddBoolToObject(result.get(), "source_selected", offline_photo_source_selected.load()) ||
      !cJSON_AddBoolToObject(result.get(), "card_mounted", offline_photo_card_mounted.load()) ||
      !add_card_status(result.get()) ||
      !cJSON_AddBoolToObject(result.get(), "waiting_screen", offline_waiting_screen.load()) ||
      !cJSON_AddBoolToObject(result.get(), "resuming", offline_resuming.load()) ||
      !cJSON_AddNumberToObject(result.get(), "eta_seconds", offline_eta_seconds.load()) ||
      !cJSON_AddNumberToObject(result.get(), "average_bytes", offline_average_bytes.load()) ||
      !cJSON_AddBoolToObject(result.get(), "syncing", offline_photo_sync_running.load()) ||
      !cJSON_AddBoolToObject(result.get(), "playing_offline", offline_photo_playing.load()) ||
      !cJSON_AddNumberToObject(result.get(), "last_sync_minute", offline_photo_last_sync_minute.load()) ||
      !cJSON_AddNumberToObject(result.get(), "cached_photos", offline_photo_cached_count.load()) ||
      !cJSON_AddNumberToObject(result.get(), "cached_mib", offline_photo_cached_mib.load()) ||
      !cJSON_AddNumberToObject(result.get(), "downloaded_photos", offline_photo_downloaded_count.load()) ||
      !cJSON_AddNumberToObject(result.get(), "skipped_photos", offline_photo_skipped_count.load()) ||
      !cJSON_AddNumberToObject(result.get(), "processed_photos", offline_photo_processed_count.load()) ||
      !cJSON_AddNumberToObject(result.get(), "estimated_photos", offline_photo_estimated_count.load()) ||
      !cJSON_AddNumberToObject(result.get(), "estimated_download_kib", offline_photo_estimated_download_kib.load()) ||
      !cJSON_AddNumberToObject(result.get(), "card_total_mib", offline_photo_card_total_mib.load()) ||
      !cJSON_AddNumberToObject(result.get(), "card_free_mib", offline_photo_card_free_mib.load()))
    return send_configuration(request, nullptr);
  const auto language = saved.metadata.language < espframe_i18n_catalogue::LANGUAGE_COUNT ? saved.metadata.language : 0;
  const auto *code = espframe_i18n_catalogue::LANGUAGES[language];
  if (!cJSON_AddStringToObject(result.get(), "language", code))
    return send_configuration(request, nullptr);
  // The settings panel polls every two seconds. Only build the label
  // catalogue for clients that don't already have the current language.
  if (!header_is(request, "X-Espframe-Offline-Labels", code)) {
    auto *labels = cJSON_AddObjectToObject(result.get(), "labels");
    if (!labels)
      return send_configuration(request, nullptr);
    for (const auto &entry : espframe_i18n_catalogue::OFFLINE_ADMIN_STRINGS) {
      if (!cJSON_AddStringToObject(labels, entry.key, entry.values[language]))
        return send_configuration(request, nullptr);
    }
  }
  return send_configuration(request, result.get(), response_status);
}
#endif

esp_err_t identity(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  if (request->method == HTTP_POST) {
    if (!same_origin(request))
      return configuration_reply(request, {"403 Forbidden", "invalid_origin", {}});
    if (esp_timer_is_active(restart_timer))
      return configuration_reply(request, {"409 Conflict", "operation_in_progress", {}});
    std::array<char, 3 * 256 + sizeof("name=") - 1> form{};
    if (!header_is(request, "Content-Type", "application/x-www-form-urlencoded") ||
        request->content_len == 0 || request->content_len > form.size())
      return configuration_reply(request, {"400 Bad Request", "invalid_name", {}});
    size_t received = 0;
    while (received < request->content_len) {
      const int bytes = httpd_req_recv(request, form.data() + received, request->content_len - received);
      if (bytes <= 0)
        return ESP_FAIL;
      received += bytes;
    }
    const auto name = decode_identity_form({form.data(), received});
    if (!name)
      return configuration_reply(request, {"400 Bad Request", "invalid_name", {}});
    const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> update(cJSON_CreateObject(), cJSON_Delete);
    if (!update || !cJSON_AddStringToObject(update.get(), "frame_name", name->c_str()))
      return configuration_reply(request, {"500 Internal Server Error", "settings_unavailable", {}});
    const auto result = Settings::update_playback(update.get());
    if (result != Settings::UpdateResult::Saved && result != Settings::UpdateResult::Unchanged)
      return configuration_reply(request, {"500 Internal Server Error", "settings_unavailable", {}});
  }
  Settings settings;
  if (!settings.read())
    return send_configuration(request, nullptr);
  auto &wifi = network(request);
  const auto saved = wifi.identity_for(settings.frame_name);
  const esp_ip4_addr_t ip{wifi.address().ipv4};
  char address[16]{};
  if (ip.addr)
    std::snprintf(address, sizeof(address), IPSTR, IP2STR(&ip));
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> body(cJSON_CreateObject(), cJSON_Delete);
  if (!body || !cJSON_AddStringToObject(body.get(), "name", saved.name.c_str()) ||
      !cJSON_AddStringToObject(body.get(), "friendly_name", saved.friendly_name.c_str()) ||
      !cJSON_AddStringToObject(body.get(), "hostname", saved.hostname.c_str()) ||
      (!saved.mac_suffix.empty() && !cJSON_AddStringToObject(body.get(), "mac_suffix", saved.mac_suffix.c_str())) ||
      !cJSON_AddStringToObject(body.get(), "ip_address", address) ||
      !cJSON_AddBoolToObject(body.get(), "restart_required", saved.name != wifi.running_identity().name))
    return send_configuration(request, nullptr);
  return send_configuration(request, body.get());
}

esp_err_t wifi_settings(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  if (request->method == HTTP_POST) {
    if (!same_origin(request))
      return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Open the frame settings directly to change Wi-Fi.");
    if (esp_timer_is_active(restart_timer) || network(request).busy()) {
      httpd_resp_set_status(request, "409 Conflict");
      return httpd_resp_sendstr(request, "Wait for the frame to finish connecting or restarting.");
    }
    std::array<char, 3 * (32 + 64) + sizeof("profile=primary&ssid=&keep_password=1")> form{};
    if (!header_is(request, "Content-Type", "application/x-www-form-urlencoded") ||
        request->content_len == 0 || request->content_len > form.size())
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Enter a valid Wi-Fi network name and password.");
    size_t received = 0;
    while (received < request->content_len) {
      const int bytes = httpd_req_recv(request, form.data() + received, request->content_len - received);
      if (bytes <= 0)
        return ESP_FAIL;
      received += bytes;
    }
    const auto update = decode_wifi_form({form.data(), received});
    if (!update)
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                 "Enter a Wi-Fi name and a valid password, or leave the password empty for an open network.");
    const auto result = Settings::update_wifi(update->credentials, update->keep_password);
    if (result == Settings::UpdateResult::Invalid)
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Enter the password for this Wi-Fi network.");
    if (result != Settings::UpdateResult::Saved)
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not save Wi-Fi settings. Please retry.");
  }
  Settings settings;
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> body(cJSON_CreateObject(), cJSON_Delete);
  if (!settings.read() || !body || !cJSON_AddStringToObject(body.get(), "primary_ssid", settings.ssid.c_str()) ||
      !cJSON_AddBoolToObject(body.get(), "primary_password_saved", !settings.password.empty()))
    return send_configuration(request, nullptr);
  return send_configuration(request, body.get());
}

esp_err_t change_screen(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  if (!same_origin(request))
    return configuration_reply(request, {"403 Forbidden", "invalid_origin", {}});
  std::array<char, sizeof("action=sleep") - 1> form{};
  if (!header_is(request, "Content-Type", "application/x-www-form-urlencoded") ||
      request->content_len == 0 || request->content_len > form.size())
    return configuration_reply(request, {"400 Bad Request", "invalid_action", {}});

  size_t received = 0;
  while (received < request->content_len) {
    const int bytes = httpd_req_recv(request, form.data() + received, request->content_len - received);
    if (bytes <= 0)
      return ESP_FAIL;
    received += bytes;
  }
  const auto action = screen_action({form.data(), received});
  if (action == ScreenAction::Idle)
    return configuration_reply(request, {"400 Bad Request", "invalid_action", {}});
  if (esp_timer_is_active(restart_timer) || frame_status.read().screen == ScreenState::Starting ||
      !screen_control.submit(action))
    return configuration_reply(request, {"409 Conflict", "operation_in_progress", {}});
  httpd_resp_set_status(request, "202 Accepted");
  httpd_resp_set_type(request, "application/json");
  return httpd_resp_sendstr(request, "{\"status\":\"accepted\"}");
}

esp_err_t save_configuration(httpd_req_t *request) {
  bool via_wireguard = false;
  if (!authorize(request, default_content_policy, &via_wireguard))
    return ESP_OK;
  if (!same_origin(request))
    return configuration_reply(request, {"403 Forbidden", "invalid_origin", {}});
  if (esp_timer_is_active(restart_timer))
    return configuration_reply(request, {"409 Conflict", "update_in_progress", {}});
  if (!header_is(request, "Content-Type", "application/x-www-form-urlencoded") ||
      request->content_len == 0 || request->content_len > 3 * Settings::max_json_size + sizeof("configuration=") - 1)
    return configuration_reply(request, {"400 Bad Request", "missing_configuration", {}});

  std::string form(request->content_len, '\0');
  size_t received = 0;
  while (received < form.size()) {
    const int bytes = httpd_req_recv(request, form.data() + received, form.size() - received);
    if (bytes <= 0)
      return ESP_FAIL;
    received += bytes;
  }
  const auto json = decode_configuration_form(form);
  if (!json)
    return configuration_reply(request, {"400 Bad Request", "invalid_configuration", {}});
  const WireguardSettingsReply reply(via_wireguard ? httpd_req_to_sockfd(request) : -1);
  const auto previous_ntp_revision = ntp_settings_revision.load(std::memory_order_relaxed);
  const auto result = update_configuration(json->c_str());
  if (!result.error && result.diagnostics_enabled) {
    if (!*result.diagnostics_enabled)
      diagnostics_start.reset();
    else if (!diagnostics_start)
      diagnostics_start = web_log_position();
  }
  if (!result.error && result.restart_required && esp_timer_start_once(restart_timer, 800'000) != ESP_OK)
    return configuration_reply(request, {"500 Internal Server Error", "restart_required", {}});
  if (!result.error && !result.restart_required &&
      previous_ntp_revision != ntp_settings_revision.load(std::memory_order_relaxed))
    static_cast<NativeNetwork *>(request->user_ctx)->request_time_sync();
  return configuration_reply(request, result);
}

esp_err_t reset_status(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  Settings settings;
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> body(cJSON_CreateObject(), cJSON_Delete);
  if (!settings.read() || !body || !cJSON_AddNumberToObject(body.get(), "epoch", settings.reset_epoch) ||
      !cJSON_AddStringToObject(body.get(), "status", resetting ? "pending" : "ready") ||
      !cJSON_AddStringToObject(body.get(), "mode", resetting ? reset_mode_name(*resetting) : "none"))
    return send_configuration(request, nullptr);
  return send_configuration(request, body.get());
}

esp_err_t reset_settings(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  if (!same_origin(request))
    return configuration_reply(request, {"403 Forbidden", "invalid_origin", {}});
  if (esp_timer_is_active(restart_timer) || network(request).busy())
    return configuration_reply(request, {"409 Conflict", "operation_in_progress", {}});

  std::array<char, sizeof("mode=customization") - 1> form{};
  if (!header_is(request, "Content-Type", "application/x-www-form-urlencoded") ||
      request->content_len == 0 || request->content_len > form.size())
    return configuration_reply(request, {"400 Bad Request", "invalid_mode", {}});
  size_t received = 0;
  while (received < request->content_len) {
    const int bytes = httpd_req_recv(request, form.data() + received, request->content_len - received);
    if (bytes <= 0)
      return ESP_FAIL;
    received += bytes;
  }
  const auto mode = decode_reset_form({form.data(), received});
  if (!mode)
    return configuration_reply(request, {"400 Bad Request", "invalid_mode", {}});
  const auto result = reset_configuration(*mode);
  if (!result.error) {
    diagnostics_start.reset();
    if (esp_timer_start_once(restart_timer, 800'000) != ESP_OK)
      return configuration_reply(request, {"500 Internal Server Error", "restart_required", {}});
    resetting = mode;
  }
  return configuration_reply(request, result);
}

int receive_firmware(void *context, uint8_t *buffer, size_t length) {
  return httpd_req_recv(static_cast<httpd_req_t *>(context), reinterpret_cast<char *>(buffer), length);
}

esp_err_t reboot_device(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  if (!same_origin(request))
    return configuration_reply(request, {"403 Forbidden", "invalid_origin", {}});
  if (request->content_len != 0)
    return configuration_reply(request, {"400 Bad Request", "invalid_request", {}});
  if (esp_timer_is_active(restart_timer) || network(request).busy() || !frame_restart_available())
    return configuration_reply(request, {"409 Conflict", "operation_in_progress", {}});
  guarded_restart.store(true);
  if (esp_timer_start_once(restart_timer, 800'000) != ESP_OK) {
    guarded_restart.store(false);
    return configuration_reply(request, {"500 Internal Server Error", "restart_unavailable", {}});
  }
  return configuration_reply(request, {"202 Accepted", nullptr, {}, 0, {}, true});
}

std::array<char, 2 * FirmwareImage{}.elf_sha256.size() + 1> firmware_hash(const FirmwareImage &image) {
  constexpr char digits[] = "0123456789abcdef";
  std::array<char, 2 * FirmwareImage{}.elf_sha256.size() + 1> hash{};
  for (size_t index = 0; index < image.elf_sha256.size(); ++index) {
    const auto byte = image.elf_sha256[index];
    hash[2 * index] = digits[byte >> 4];
    hash[2 * index + 1] = digits[byte & 15];
  }
  return hash;
}

bool add_firmware_image(cJSON *document, const char *key, const FirmwareImage &image) {
  const auto hash = firmware_hash(image);
  auto *object = cJSON_AddObjectToObject(document, key);
  return object && cJSON_AddNumberToObject(object, "offset", image.offset) &&
         cJSON_AddStringToObject(object, "elf_sha256", hash.data());
}

esp_err_t firmware_status(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  const auto status = firmware_boot_status();
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> document(cJSON_CreateObject(), cJSON_Delete);
  if (!document || !cJSON_AddBoolToObject(document.get(), "boot_verified", status.boot_verified) ||
      !cJSON_AddStringToObject(document.get(), "reset_reason", last_reset_reason().data()) ||
      !cJSON_AddNumberToObject(document.get(), "uptime_seconds", esp_timer_get_time() / 1'000'000) ||
      (is_firmware_test_build() && !cJSON_AddBoolToObject(document.get(), "ota_test_build", true)) ||
      (status.running && !add_firmware_image(document.get(), "running", *status.running)) ||
      (status.rejected && !add_firmware_image(document.get(), "rejected", *status.rejected)))
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Unable to read firmware status.");
  return send_configuration(request, document.get());
}

esp_err_t release_firmware(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  if (request->method == HTTP_GET) {
    const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> document(native_release_status(), cJSON_Delete);
    return send_configuration(request, document.get());
  }
  if (!same_origin(request))
    return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Open the frame settings to update firmware.");
  std::array<char, 32> version{};
  if (!header_is(request, "Content-Type", "text/plain") || request->content_len >= version.size())
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Choose a published preview version.");
  size_t received = 0;
  while (received < request->content_len) {
    const auto count = httpd_req_recv(request, version.data() + received, request->content_len - received);
    if (count <= 0)
      return ESP_FAIL;
    received += count;
  }
  if (!request_native_release({version.data(), received})) {
    httpd_resp_set_status(request, "409 Conflict");
    return httpd_resp_sendstr(request, "A release update is unavailable or already in progress.");
  }
  httpd_resp_set_status(request, "202 Accepted");
  return httpd_resp_sendstr(request, "Accepted");
}

esp_err_t update_firmware(httpd_req_t *request) {
  if (!authorize(request))
    return ESP_OK;
  char mime[40]{};
  if (httpd_req_get_hdr_value_str(request, "Content-Type", mime, sizeof(mime)) != ESP_OK ||
      std::string_view(mime) != "application/octet-stream")
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Choose a native firmware update image.");
  if (esp_timer_is_active(restart_timer)) {
    httpd_resp_set_status(request, "409 Conflict");
    return httpd_resp_sendstr(request, "The frame is restarting.");
  }
  using Result = FirmwareUpdateResult;
  FirmwareImage staged;
  switch (stage_firmware(request->content_len, receive_firmware, request, &staged)) {
    case Result::Staged: {
      if (esp_timer_start_once(restart_timer, 800'000) != ESP_OK)
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "The update is ready. Restart the frame to boot it.");
      const auto hash = firmware_hash(staged);
      char body[128]{};
      std::snprintf(body, sizeof(body), "{\"staged\":true,\"target\":{\"offset\":%" PRIu32
                    ",\"elf_sha256\":\"%s\"}}", staged.offset, hash.data());
      httpd_resp_set_type(request, "application/json");
      return httpd_resp_sendstr(request, body);
    }
    case Result::Unavailable:
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Install an update-capable factory image over USB first.");
    case Result::RestartPending:
      httpd_resp_set_status(request, "409 Conflict");
      return httpd_resp_sendstr(request, "An update is waiting for restart or startup checks.");
    case Result::Size:
    case Result::WrongBoard:
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Choose the native OTA image for this Guition revision.");
    case Result::Interrupted:
      return httpd_resp_send_err(request, HTTPD_408_REQ_TIMEOUT, "The firmware transfer was interrupted.");
    case Result::Invalid:
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "The firmware image failed validation.");
    case Result::WriteFailed:
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not stage the firmware update.");
  }
  return ESP_FAIL;
}

void restart(void *) {
  if (guarded_restart.exchange(false))
    request_frame_restart();
  else
    esp_restart();
}

}  // namespace

bool start_web_settings(const Settings &settings, NativeNetwork &network) {
  if (server)
    return true;
  diagnostics_start = settings.diagnostics_enabled ? std::optional<uint32_t>{0} : std::nullopt;
  if (!settings.web_password.empty()) {
    const std::string credentials = "espframe:" + settings.web_password;
    std::array<unsigned char, auth_capacity> base64{};
    size_t size = 0;
    if (mbedtls_base64_encode(base64.data(), base64.size(), &size,
                              reinterpret_cast<const unsigned char *>(credentials.data()), credentials.size()) != 0)
      return false;
    authorization = "Basic ";
    authorization.append(reinterpret_cast<const char *>(base64.data()), size);
  }

  esp_timer_create_args_t timer{};
  timer.callback = restart;
  timer.name = "web-restart";
  if (esp_timer_create(&timer, &restart_timer) != ESP_OK)
    return false;
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.lru_purge_enable = true;
  config.global_user_ctx = &network;
  config.global_user_ctx_free_fn = [](void *) {};
  // Configuration writes validate and persist a full settings record on this task.
  config.stack_size = 12288;
  config.max_open_sockets = 4;
  config.recv_wait_timeout = 3;

  const httpd_uri_t routes[]{
      {.uri = "/", .method = HTTP_GET, .handler = home_page, .user_ctx = &network},
      {.uri = "/admin", .method = HTTP_GET, .handler = admin_page, .user_ctx = &network},
      {.uri = "/native-settings", .method = HTTP_GET, .handler = native_settings, .user_ctx = &network},
      {.uri = "/espframe/admin.js", .method = HTTP_GET, .handler = admin_app, .user_ctx = &network},
      {.uri = "/espframe/admin-cards.js", .method = HTTP_GET, .handler = admin_cards, .user_ctx = &network},
      {.uri = "/settings", .method = HTTP_GET, .handler = redirect_to_admin, .user_ctx = &network},
      {.uri = "/espframe/app.js", .method = HTTP_GET, .handler = shared_app, .user_ctx = &network},
      {.uri = "/espframe/style.css", .method = HTTP_GET, .handler = shared_style, .user_ctx = &network},
      {.uri = "/espframe/native.css", .method = HTTP_GET, .handler = native_style, .user_ctx = &network},
      {.uri = "/settings.css", .method = HTTP_GET, .handler = style, .user_ctx = &network},
      {.uri = "/api/playback", .method = HTTP_GET, .handler = current, .user_ctx = &network},
      {.uri = "/api/playback", .method = HTTP_POST, .handler = update, .user_ctx = &network},
      {.uri = esphome::espframe::immich_albums_path, .method = HTTP_POST, .handler = immich_albums, .user_ctx = &network},
      {.uri = contract::CAPABILITIES_PATH, .method = HTTP_GET, .handler = capabilities, .user_ctx = &network},
      {.uri = frame_status_path, .method = HTTP_GET, .handler = status, .user_ctx = &network},
#if NATIVE_OFFLINE_PHOTOS
      {.uri = offline_photo_path, .method = HTTP_GET, .handler = offline_photos, .user_ctx = &network},
      {.uri = offline_photo_path, .method = HTTP_POST, .handler = offline_photos, .user_ctx = &network},
#endif
      {.uri = "/espframe/api/v1/logs", .method = HTTP_GET, .handler = logs, .user_ctx = &network},
      {.uri = "/espframe/api/v1/diagnostics/frame", .method = HTTP_GET, .handler = diagnostic_frame, .user_ctx = &network},
      {.uri = "/espframe/api/v1/diagnostics/logs", .method = HTTP_GET, .handler = diagnostic_logs, .user_ctx = &network},
      {.uri = "/espframe/api/v1/wireguard", .method = HTTP_GET, .handler = wireguard_state, .user_ctx = &network},
#if NATIVE_TAILSCALE
      {.uri = "/espframe/api/v1/tailscale", .method = HTTP_GET, .handler = tailscale_configuration, .user_ctx = &network},
      {.uri = "/espframe/api/v1/tailscale", .method = HTTP_POST, .handler = tailscale_configuration, .user_ctx = &network},
#endif
      {.uri = "/api/firmware/wifi", .method = HTTP_GET, .handler = wifi_firmware, .user_ctx = &network},
      {.uri = "/api/firmware/wifi", .method = HTTP_POST, .handler = wifi_firmware, .user_ctx = &network},
      {.uri = "/espframe/api/v1/reboot", .method = HTTP_POST, .handler = reboot_device, .user_ctx = &network},
      {.uri = "/espframe/api/v1/wifi/networks", .method = HTTP_POST, .handler = scan_wifi_settings, .user_ctx = &network},
      {.uri = "/espframe/api/v1/wifi", .method = HTTP_GET, .handler = wifi_settings, .user_ctx = &network},
      {.uri = "/espframe/api/v1/wifi", .method = HTTP_POST, .handler = wifi_settings, .user_ctx = &network},
      {.uri = frame_identity_path, .method = HTTP_GET, .handler = identity, .user_ctx = &network},
      {.uri = frame_identity_path, .method = HTTP_POST, .handler = identity, .user_ctx = &network},
      {.uri = screen_control_path, .method = HTTP_POST, .handler = change_screen, .user_ctx = &network},
      {.uri = contract::CONFIGURATION_PATH, .method = HTTP_GET, .handler = configuration, .user_ctx = &network},
      {.uri = contract::CONFIGURATION_PATH, .method = HTTP_POST, .handler = save_configuration, .user_ctx = &network},
      {.uri = contract::RESET_PATH, .method = HTTP_GET, .handler = reset_status, .user_ctx = &network},
      {.uri = contract::RESET_PATH, .method = HTTP_POST, .handler = reset_settings, .user_ctx = &network},
      {.uri = "/api/firmware", .method = HTTP_GET, .handler = firmware_status, .user_ctx = &network},
      {.uri = "/api/firmware", .method = HTTP_POST, .handler = update_firmware, .user_ctx = &network},
      {.uri = "/api/firmware/releases", .method = HTTP_GET, .handler = release_firmware, .user_ctx = &network},
      {.uri = "/api/firmware/releases", .method = HTTP_POST, .handler = release_firmware, .user_ctx = &network},
      {.uri = "/recovery.css", .method = HTTP_GET, .handler = recovery_style, .user_ctx = &network},
      {.uri = "/recovery.js", .method = HTTP_GET, .handler = recovery_script, .user_ctx = &network},
      {.uri = "/api/recovery/networks", .method = HTTP_GET, .handler = recovery_networks, .user_ctx = &network},
      {.uri = "/api/recovery", .method = HTTP_GET, .handler = recovery_status, .user_ctx = &network},
      {.uri = "/api/recovery", .method = HTTP_POST, .handler = recover_wifi, .user_ctx = &network},
  };
  config.max_uri_handlers = std::size(routes);
  if (httpd_start(&server, &config) != ESP_OK) {
    esp_timer_delete(restart_timer);
    return false;
  }
  for (const auto &route : routes) {
    if (httpd_register_uri_handler(server, &route) != ESP_OK) {
      httpd_stop(server);
      server = nullptr;
      esp_timer_delete(restart_timer);
      return false;
    }
  }

  if (httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, captive_not_found) != ESP_OK)
    ESP_LOGW(tag, "Could not register the captive portal redirect");

  esp_netif_ip_info_t ip{};
  if (esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &ip) == ESP_OK && ip.ip.addr)
    ESP_LOGI(tag, "Settings page listening at http://" IPSTR "/", IP2STR(&ip.ip));
  return true;
}

}  // namespace espframe::native
