#pragma once

#include "preview_decoder.h"

#include <array>
#include <cstdio>

namespace espframe::native {

// Leave room for the timestamp and tag in the web log. Never include the URL,
// asset ID or response body, since users often share screenshots of this log.
inline std::array<char, 144> preview_warning(int status, size_t bytes, const PreviewInfo &info) {
  std::array<char, 144> message{};
  auto *out = message.data();
  const auto size = message.size();
  if (status == 0) {
    std::snprintf(out, size, "Photo preview download did not complete. Check the connection to Immich.");
  } else if (status == 400) {
    std::snprintf(out, size, "Server or proxy rejected the photo preview request (HTTP 400). Check photo access and server logs.");
  } else if (status == 413) {
    // The HTTP client also returns 413 locally when the download buffer fills.
    std::snprintf(out, size, "Photo preview exceeds the frame or server download limit (413).");
  } else if (status != 200) {
    std::snprintf(out, size, "Photo preview request failed (HTTP %d).", status);
  } else if (!info.format) {
    std::snprintf(out, size, "Photo preview downloaded (HTTP 200, %zu bytes) but no JPEG or WebP header was found.", bytes);
  } else if (info.incomplete) {
    std::snprintf(out, size, "Photo preview downloaded (HTTP 200, %zu bytes) but the %s data is incomplete.",
                  bytes, info.format);
  } else if (info.animated) {
    std::snprintf(out, size, "Photo preview downloaded (HTTP 200) but animated WebP is unsupported.");
  } else if (info.exceeds_side_limit()) {
    std::snprintf(out, size, "Photo preview downloaded (HTTP 200) but %s %ux%u exceeds the %u-pixel limit per side.",
                  info.format, info.width, info.height, PreviewInfo::max_side);
  } else if (info.exceeds_pixel_limit()) {
    std::snprintf(out, size, "Photo preview downloaded (HTTP 200) but %s %ux%u exceeds the %u-megapixel limit.",
                  info.format, info.width, info.height, PreviewInfo::max_megapixels);
  } else {
    std::snprintf(out, size, "Photo preview downloaded (HTTP 200, %zu bytes) but the frame could not decode the %s image.",
                  bytes, info.format);
  }
  return message;
}

}  // namespace espframe::native
