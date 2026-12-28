#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace espframe::native {

struct WireguardSettings;

struct WireguardStatus {
  bool running{};
  bool connected{};
  std::optional<uint32_t> handshake_age;
};

bool configure_wireguard(const WireguardSettings &settings, const std::string &immich_url);
void set_wireguard_photo_url(const std::string &immich_url);
void poll_wireguard(uint32_t station_lease);

// The HTTP server serializes writes. Keep a remote writer's route until the
// response has been sent, including on early returns and send failures.
class WireguardSettingsReply {
 public:
  explicit WireguardSettingsReply(int tunnel_socket);
  ~WireguardSettingsReply();
  WireguardSettingsReply(const WireguardSettingsReply &) = delete;
  WireguardSettingsReply &operator=(const WireguardSettingsReply &) = delete;
};

bool wireguard_stopped_live();
uint32_t wireguard_dns_revision();
bool wireguard_allows_admin(uint32_t station_lease, uint32_t local, uint32_t peer, std::string_view host);
WireguardStatus wireguard_status();

}  // namespace espframe::native
