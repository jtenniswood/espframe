#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace espframe::native {

class NativeNetwork;
void start_usb_setup(NativeNetwork &network);

inline constexpr std::string_view usb_setup_prefix = "ESPFRAME_SETUP 1 ";
using UsbSetupChunk = std::array<char, 128>;

// Build each reply in its own buffer. The challenge may be a slice of the
// command line, and the input chunk can already contain another command.
inline size_t format_usb_setup_reply(UsbSetupChunk &out, std::string_view status, std::string_view challenge,
                                     std::string_view detail = {}) {
  constexpr std::string_view crlf = "\r\n", space = " ";
  size_t used = 0;
  for (const auto part : {crlf, usb_setup_prefix, status, space, challenge,
                          detail.empty() ? std::string_view{} : space, detail, crlf}) {
    if (part.empty())
      continue;
    if (part.size() > out.size() - used)
      return 0;
    used += part.copy(out.data() + used, part.size());
  }
  return used;
}

// The UART waits for the entire requested length, even after a short command
// has arrived. Block for one byte, then drain only what's already buffered.
inline int read_usb_setup_chunk(UsbSetupChunk &chunk, uint32_t wait_ticks, auto read) {
  if (read(chunk.data(), 1, wait_ticks) != 1)
    return 0;
  return 1 + std::max(0, read(chunk.data() + 1, chunk.size() - 1, 0));
}

}  // namespace espframe::native
