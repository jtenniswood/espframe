#ifndef NATIVE_BOARD
#include "esphome/core/defines.h"
#endif

#if defined(NATIVE_BOARD) || (defined(USE_ESP32) && defined(USE_WIREGUARD))
#include "wireguard_helpers.h"

#ifdef NATIVE_BOARD
#include "esp_log.h"
#else
#include "esphome/core/log.h"
#endif
#include "lwip/dns.h"
#include "lwip/ip4.h"
#include "lwip/netif.h"

#include <atomic>

namespace {
// Native installs and removes the exact interface on the lwIP thread. ESPHome
// creates its own wg interface after boot and may replace it on reconnect.
netif *native_interface{};
std::atomic<const EspframeWireguardConfig *> active_routes{};

bool is_tunnel(const netif *candidate) {
  return candidate && (native_interface ? candidate == native_interface :
                       candidate->name[0] == 'w' && candidate->name[1] == 'g');
}
}

void espframe_set_wireguard_routes(const EspframeWireguardConfig *config, netif *interface) {
  native_interface = interface;
  active_routes.store(config, std::memory_order_release);
}

bool espframe_update_wireguard_dns(const EspframeWireguardConfig &config, bool connected) {
  if (!config.dns_servers[0]) return false;
  using Override = EspframeWireguardDnsOverride<ip_addr_t, DNS_MAX_SERVERS>;
  static Override state;
  static bool warned{};
  Override::Servers current{}, requested{};
  size_t count = 0;
  bool missing_route = false;
  if (connected) {
    for (auto server : config.dns_servers) {
      if (!server) break;
      ip_addr_t address{};
      ip_addr_set_ip4_u32_val(address, lwip_htonl(server));
      // A directly connected network wins over Allowed IPs. Skip a resolver
      // that would point at an unrelated device on an overlapping Wi-Fi LAN.
      if (!config.allows(server) || !is_tunnel(ip4_route(ip_2_ip4(&address)))) {
        missing_route = true;
        continue;
      }
      if (count < requested.size()) requested[count++] = address;
    }
  }
  if (missing_route && !warned)
    ESP_LOGW("wireguard-route", "Skipping DNS server outside the tunnel. Check Allowed IPs and Wi-Fi subnet overlap");
  warned = missing_route;
  for (size_t i = 0; i < current.size(); ++i)
    current[i] = *dns_getserver(i);
  const auto equal = [](const ip_addr_t &a, const ip_addr_t &b) { return ip_addr_cmp(&a, &b); };
  if (!state.update(current, count ? &requested : nullptr, equal)) return false;
  // Clear unused slots too, so lookup retries don't fall back to Wi-Fi DNS.
  for (size_t i = 0; i < current.size(); ++i)
    dns_setserver(i, &current[i]);
  dns_clear_cache();
  ESP_LOGI("wireguard-route", "Using %s DNS", count ? "WireGuard" : "Wi-Fi");
  return true;
}

extern "C" netif *__real_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest);
extern "C" netif *__wrap_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest) {
  // lwIP calls with a source before checking connected networks, then with
  // nullptr after checking them and before falling back to the default route.
  if (src != nullptr) return __real_ip4_route_src_hook(src, dest);
  const auto *config = active_routes.load(std::memory_order_acquire);
  if (!config || ip4_addr_isany(dest) || ip4_addr_ismulticast(dest) || ip4_addr_islinklocal(dest) ||
      ip4_addr_isloopback(dest) || dest->addr == IPADDR_BROADCAST || !config->allows(lwip_ntohl(dest->addr)))
    return nullptr;
  for (auto *candidate = netif_list; candidate; candidate = candidate->next) {
    if (is_tunnel(candidate) && netif_is_up(candidate) && netif_is_link_up(candidate))
      return candidate;
  }
  return nullptr;
}
#endif
