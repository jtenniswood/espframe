#pragma once

#include "wireguard_helpers.h"

#include <string_view>

namespace espframe::native {

// Socket and interface addresses are in host byte order. The interface subnet
// alone doesn't grant access, even when it supplies a directly connected route.
inline bool matches_wireguard_admin(uint32_t local, uint32_t peer, uint32_t frame, std::string_view host,
                                    const EspframeWireguardConfig &config) {
  if (!frame || local != frame || !peer || peer == frame || !config.allows(peer))
    return false;
  if (host.ends_with(":80"))
    host.remove_suffix(3);
  return host == espframe_format_ipv4(frame);
}

}  // namespace espframe::native
