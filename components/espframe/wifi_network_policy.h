#pragma once

#include <algorithm>
#include <string_view>

namespace esphome::espframe {

inline constexpr char WIFI_BACKUP_PREFERENCE_KEY[] = "wifi_backup";

inline bool valid_wifi_credentials(std::string_view ssid, std::string_view password) {
  if (ssid.empty() || ssid.size() > 32 || ssid.find('\0') != ssid.npos ||
      password.find('\0') != password.npos) return false;
  if (password.empty() || (password.size() >= 8 && password.size() <= 63)) return true;
  return password.size() == 64 && std::all_of(password.begin(), password.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
  });
}

}  // namespace esphome::espframe
