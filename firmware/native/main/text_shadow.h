#pragma once

#include <algorithm>

namespace espframe::native {

// Keep the original glyph shadow at the default level, with room to increase it.
inline constexpr int default_text_shadow_level = 70;

inline constexpr unsigned text_alpha(unsigned coverage, unsigned opacity, unsigned opaque, unsigned level) {
  const unsigned scaled_coverage = std::min(coverage * level, 15u * default_text_shadow_level);
  const unsigned full_opacity = opaque * default_text_shadow_level;
  return (scaled_coverage * opacity + full_opacity / 2) / full_opacity;
}

}  // namespace espframe::native
