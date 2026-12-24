#include "wireguard_admin.h"

#include <cassert>

using espframe::native::matches_wireguard_admin;

int main() {
  EspframeWireguardConfig config;
  std::string error;
  const auto key = std::string(43, 'A') + "=";
  assert(espframe_build_wireguard_config("vpn.example.test", 51820, "10.8.0.3", "255.255.255.0",
                                         "10.8.0.1/32, 172.16.1.0/24", key, key, config, error));

  constexpr uint32_t frame = 0x0a080003;
  constexpr uint32_t peer = 0x0a080001;
  assert(matches_wireguard_admin(frame, peer, frame, "10.8.0.3", config));
  assert(matches_wireguard_admin(frame, 0xac10010a, frame, "10.8.0.3:80", config));

  // The socket must be on the live tunnel. A valid Host alone is insufficient.
  assert(!matches_wireguard_admin(0xc0a80114, peer, frame, "10.8.0.3", config));
  assert(!matches_wireguard_admin(0, peer, 0, "0.0.0.0", config));
  assert(!matches_wireguard_admin(frame, 0x0a080002, frame, "10.8.0.3", config));
  assert(!matches_wireguard_admin(frame, 0xac100201, frame, "10.8.0.3", config));
  for (const auto *host : {"", "frame.local", "10.8.0.1", "10.8.0.3:8080", "10.8.0.3.example.test"})
    assert(!matches_wireguard_admin(frame, peer, frame, host, config));

  assert(espframe_build_wireguard_config("vpn.example.test", 51820, "10.8.0.3", "255.255.255.0",
                                         "0.0.0.0/0", key, key, config, error));
  assert(!matches_wireguard_admin(frame, 0, frame, "10.8.0.3", config));
  assert(!matches_wireguard_admin(frame, frame, frame, "10.8.0.3", config));
}
