#ifndef NATIVE_BOARD
#include "esphome/core/defines.h"
#endif

#if defined(NATIVE_BOARD) || (defined(USE_ESP32) && defined(USE_WIREGUARD))
#include "wireguard_helpers.h"

#include "lwip/netif.h"

#include <atomic>

namespace {
// Native installs and removes the exact interface on the lwIP thread. ESPHome
// creates its own wg interface after boot and may replace it on reconnect.
netif *native_interface{};
std::atomic<const EspframeWireguardConfig *> active_routes{};
}

void espframe_set_wireguard_routes(const EspframeWireguardConfig *config, netif *interface) {
  native_interface = interface;
  active_routes.store(config, std::memory_order_release);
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
    const bool tunnel = native_interface ? candidate == native_interface :
                        candidate->name[0] == 'w' && candidate->name[1] == 'g';
    if (tunnel && netif_is_up(candidate) && netif_is_link_up(candidate))
      return candidate;
  }
  return nullptr;
}
#endif
