#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace espframe::native {

#if NATIVE_TAILSCALE
struct TailscaleStatus {
  const char *state{"off"};
  std::string address;
  std::string login_url;
  bool enabled{};
};

enum class TailscaleAction : uint8_t { Connect, Disconnect };

struct TailscaleRoute {
  bool required{};
  uint32_t generation{};
  std::string address;
};

bool request_tailscale(TailscaleAction action);
bool start_tailscale(std::string_view hostname, std::string_view immich_url, bool wireguard_active,
                     uint32_t settings_reset_epoch);
bool tailscale_blocked_by_wireguard();
void resume_tailscale_after_wireguard();
void update_tailscale_network(uint32_t station_lease);
void set_tailscale_photo_url(std::string_view url);
uint32_t tailscale_generation();
bool tailscale_allows_admin(uint32_t local, uint32_t peer, std::string_view host);
bool use_tailscale_for(std::string_view url);
TailscaleRoute tailscale_route_for(std::string_view url);
TailscaleStatus tailscale_status();
#endif

}  // namespace espframe::native
