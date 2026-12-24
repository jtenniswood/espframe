#pragma once

#include "firmware_update.h"

#include <array>
#include <cstdio>

namespace espframe::native {

inline const char *release_stage_error(FirmwareUpdateResult result, const char *read_error) {
  using Result = FirmwareUpdateResult;
  switch (result) {
    case Result::Staged: return nullptr;
    case Result::Unavailable: return "No inactive OTA partition available";
    case Result::RestartPending: return "Firmware busy or restart pending";
    case Result::Size: return "Invalid image size for OTA partition";
    case Result::WrongBoard: return "Invalid image header or wrong board";
    // A failed download callback and the overall staging deadline both
    // return Interrupted. Preserve the more specific callback failure.
    case Result::Interrupted: return read_error ? read_error : "Firmware transfer timed out";
    case Result::Invalid: return "Image failed validation after writing";
    case Result::WriteFailed: return "Could not write or select OTA image";
  }
  return "Unknown staging error";
}

// Only use the validated release version and local diagnostics. Keep room
// for the timestamp and native-release tag in the web log.
inline std::array<char, 144> release_stage_warning(const char *board, const char *version, const char *reason,
                                                  size_t received, size_t expected) {
  std::array<char, 144> message{};
  std::snprintf(message.data(), message.size(), "%s %s: %s (%zu/%zu bytes received)",
                board, version, reason, received, expected);
  return message;
}

}  // namespace espframe::native
