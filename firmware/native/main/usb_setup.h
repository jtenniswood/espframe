#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace espframe::native {

class NativeNetwork;
void start_usb_setup(NativeNetwork &network);

// The UART waits for the entire requested length, even after a short command
// has arrived. Block for one byte, then drain only what's already buffered.
using UsbSetupChunk = std::array<char, 128>;
inline int read_usb_setup_chunk(UsbSetupChunk &chunk, uint32_t wait_ticks, auto read) {
  if (read(chunk.data(), 1, wait_ticks) != 1)
    return 0;
  return 1 + std::max(0, read(chunk.data() + 1, chunk.size() - 1, 0));
}

}  // namespace espframe::native
