#include "native_wireguard.h"

#include "clock_settings.h"
#include "settings.h"
#include "wireguard_admin.h"
#include "wireguard_runtime.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wireguard.h"
#include "lwip/dns.h"
#include "lwip/ip4.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <ctime>
#include <limits>
#include <mutex>

namespace espframe::native {
namespace {

// Keep application diagnostics separate from the library's private "wireguard" logs.
constexpr char tag[] = "wireguard-route";
constexpr int64_t diagnostics_interval = 30'000'000;
EspframeWireguardConfig settings;
std::string photo_host;
std::array<char, IP4ADDR_STRLEN_MAX> endpoint{};
wireguard_config_t config = ESP_WIREGUARD_CONFIG_DEFAULT();
wireguard_ctx_t context = ESP_WIREGUARD_CONTEXT_DEFAULT();
std::atomic<uint32_t> desired_lease{};
std::atomic<bool> callback_pending{};
std::atomic<bool> stopped_live{};
std::atomic<uint32_t> dns_revision{};
std::atomic<bool> reply_pending{};
uint32_t active_lease{};
bool connected_interface{};
int64_t next_diagnostic{};
int64_t next_attempt{};
std::mutex status_mutex;
WireguardStatus status;

void publish(WireguardStatus next) {
  const std::lock_guard lock(status_mutex);
  status = next;
}

void update_dns(bool connected) {
  if (espframe_update_wireguard_dns(settings, connected)) {
    dns_revision.fetch_add(1, std::memory_order_release);
    next_diagnostic = 0;
  }
}

void reset_interface(bool running = true) {
  update_dns(false);
  espframe_set_wireguard_routes(nullptr, nullptr);
  if (context.netif)
    esp_wireguard_disconnect(&context);
  context = {};
  connected_interface = false;
  next_attempt = 0;
  next_diagnostic = 0;
  publish({.running = running, .connected = false, .handshake_age = {}});
}

void stop_on_core(void *) {
  if (stopped_live.load(std::memory_order_relaxed))
    return;
  reset_interface(false);
  active_lease = 0;
  stopped_live.store(true, std::memory_order_release);
  ESP_LOGI(tag, "Tunnel disabled");
}

err_t resolve_ipv4(const std::string &host, ip_addr_t &address) {
  return dns_gethostbyname_addrtype(host.c_str(), &address, [](const char *, const ip_addr_t *, void *) {},
                                   nullptr, LWIP_DNS_ADDRTYPE_IPV4);
}

void log_photo_route(bool connected) {
  const auto now = esp_timer_get_time();
  if (now < next_diagnostic)
    return;
  next_diagnostic = now + diagnostics_interval;
  std::string host;
  {
    const std::lock_guard lock(status_mutex);
    host = photo_host;
  }
  if (host.empty())
    return;
  ip_addr_t address{};
  if (resolve_ipv4(host, address) != ERR_OK) {
    ESP_LOGI(tag, "Tunnel %s; Immich host %s is not resolved yet", connected ? "up" : "down", host.c_str());
    return;
  }
  const auto *route = ip4_route(ip_2_ip4(&address));
  const auto target = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&address)));
  ESP_LOGI(tag, "Tunnel %s; Immich host %s -> %s via %c%c; %s", connected ? "up" : "down",
           host.c_str(), espframe_format_ipv4(target).c_str(),
           route ? route->name[0] : '-', route ? route->name[1] : '-',
           espframe_wireguard_coverage(settings, target).c_str());
}

bool start_interface() {
  ip_addr_t resolved{};
  if (resolve_ipv4(settings.endpoint, resolved) != ERR_OK ||
      !ip4addr_ntoa_r(ip_2_ip4(&resolved), endpoint.data(), endpoint.size()))
    return false;

  config.endpoint = endpoint.data();
  if (esp_wireguard_init(&config, &context) != ESP_OK)
    return false;
  if (esp_wireguard_connect(&context) != ESP_OK)
    return false;

  // Apply the same local-network priority as the ESPHome frame. This runs
  // on the lwIP thread with all other interface work.
  bool moved = false;
  netif_list = espframe_move_to_tail(netif_list, [](const netif *entry) { return entry == context.netif; }, moved);
  for (const auto &[address, mask] : settings.allowed_ips) {
    if (esp_wireguard_add_allowed_ip(&context, address.c_str(), mask.c_str()) != ESP_OK) {
      ESP_LOGW(tag, "Could not configure the allowed networks");
      return false;
    }
  }
  espframe_set_wireguard_routes(&settings, context.netif);
  ESP_LOGI(tag, "Tunnel started");
  return true;
}

void poll_on_core(void *) {
  if (Settings::wireguard_disable_requested()) {
    if (!reply_pending.load(std::memory_order_acquire))
      stop_on_core(nullptr);
    callback_pending.store(false, std::memory_order_release);
    return;
  }
  const auto station = desired_lease.load(std::memory_order_acquire);
  if (station != active_lease) {
    reset_interface();
    active_lease = station;
  }
  if (station && !connected_interface && esp_timer_get_time() >= next_attempt) {
    connected_interface = start_interface();
    if (!connected_interface) {
      reset_interface();
      next_attempt = esp_timer_get_time() + 5'000'000;
    }
  }
  if (connected_interface) {
    const bool connected = esp_wireguard_peer_is_up(&context) == ESP_OK;
    update_dns(connected);
    WireguardStatus next{.running = true, .connected = connected, .handshake_age = {}};
    time_t handshake{};
    if (esp_wireguard_latest_handshake(&context, &handshake) == ESP_OK) {
      const auto age = std::max<time_t>(0, std::time(nullptr) - handshake);
      next.handshake_age = std::min<time_t>(age, std::numeric_limits<uint32_t>::max());
    }
    publish(next);
    log_photo_route(connected);
  }
  callback_pending.store(false, std::memory_order_release);
}

}  // namespace

bool configure_wireguard(const WireguardSettings &saved, const std::string &immich_url) {
  if (!saved.enabled)
    return false;
  std::string error;
  if (!espframe_build_wireguard_config(saved.endpoint, saved.port, saved.address, saved.netmask, saved.allowed_ips,
                                       saved.peer_public_key, saved.private_key, settings, error, saved.dns_servers)) {
    ESP_LOGW(tag, "Enabled, but %s is missing or invalid; tunnel stays off", error.c_str());
    return false;
  }
  set_wireguard_photo_url(immich_url);
  config.private_key = settings.private_key.c_str();
  config.public_key = settings.peer_public_key.c_str();
  config.address = settings.address.c_str();
  config.netmask = settings.netmask.c_str();
  config.port = settings.port;
  config.persistent_keepalive = 25;
  publish({.running = true, .connected = false, .handshake_age = {}});
  return true;
}

void set_wireguard_photo_url(const std::string &immich_url) {
  auto host = espframe_wireguard_url_host(immich_url);
  const std::lock_guard lock(status_mutex);
  photo_host = std::move(host);
}

void poll_wireguard(uint32_t station_lease) {
  desired_lease.store(station_lease, std::memory_order_release);
  if (!callback_pending.exchange(true, std::memory_order_acq_rel) &&
      tcpip_try_callback(poll_on_core, nullptr) != ERR_OK)
    callback_pending.store(false, std::memory_order_release);
}

WireguardSettingsReply::WireguardSettingsReply(int tunnel_socket) {
  if (tunnel_socket < 0)
    return;
  reply_pending.store(true, std::memory_order_release);
  // HTTPD sends the headers and body separately. Don't leave the small
  // response body waiting for an ACK when we take the route down.
  const int enabled = 1;
  setsockopt(tunnel_socket, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled));
}

WireguardSettingsReply::~WireguardSettingsReply() {
  reply_pending.store(false, std::memory_order_release);
  // The regular Wi-Fi poll retries if the lwIP callback queue is full.
  if (Settings::wireguard_disable_requested() && wireguard_status().running)
    tcpip_try_callback(stop_on_core, nullptr);
}

bool wireguard_stopped_live() {
  return stopped_live.load(std::memory_order_acquire);
}

uint32_t wireguard_dns_revision() {
  return dns_revision.load(std::memory_order_acquire);
}

bool wireguard_allows_admin(uint32_t station_lease, uint32_t local, uint32_t peer, std::string_view host) {
  if (!station_lease || station_lease != desired_lease.load(std::memory_order_acquire))
    return false;

  // Inspect the live interface on the lwIP thread, serialized with reconnects.
  // Wi-Fi wins overlapping routes, so also verify the return path to the client.
  struct Check {
    uint32_t lease, local, peer;
    std::string_view host;
    bool allowed{};
  } check{station_lease, local, peer, host};
  const auto on_core = [](void *arg) {
    auto &request = *static_cast<Check *>(arg);
    if (!connected_interface || request.lease != active_lease || Settings::wireguard_disable_requested() ||
        esp_wireguard_peer_is_up(&context) != ESP_OK)
      return;
    const auto frame = lwip_ntohl(netif_ip4_addr(context.netif)->addr);
    const ip4_addr_t client{lwip_htonl(request.peer)};
    request.allowed = matches_wireguard_admin(request.local, request.peer, frame, request.host, settings) &&
                      ip4_route(&client) == context.netif;
  };
  return tcpip_callback_wait(on_core, &check) == ERR_OK && check.allowed;
}

WireguardStatus wireguard_status() {
  const std::lock_guard lock(status_mutex);
  return status;
}

}  // namespace espframe::native
