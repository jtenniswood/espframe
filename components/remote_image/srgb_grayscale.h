#pragma once

#include <array>
#include <cstdint>

namespace esphome::remote_image {

// Assume sRGB previews. Convert to linear light before mixing channels,
// then encode the equivalent neutral gray for the existing tone curve.
// https://www.w3.org/TR/WCAG22/#dfn-relative-luminance
// Values are round(4095 * linear_sRGB(i / 255)). Both tables live in
// flash, so each pixel needs only integer arithmetic and table lookups.
inline constexpr uint16_t SRGB_TO_LINEAR[256] = {
       0,    1,    2,    4,    5,    6,    7,    9,   10,   11,   12,   14,   15,   16,   18,   20,
      21,   23,   25,   27,   29,   31,   33,   35,   37,   40,   42,   45,   48,   50,   53,   56,
      59,   62,   66,   69,   72,   76,   79,   83,   87,   91,   95,   99,  103,  107,  112,  116,
     121,  126,  131,  136,  141,  146,  151,  156,  162,  168,  173,  179,  185,  191,  197,  204,
     210,  216,  223,  230,  237,  244,  251,  258,  265,  273,  280,  288,  296,  304,  312,  320,
     329,  337,  346,  354,  363,  372,  381,  390,  400,  409,  419,  428,  438,  448,  458,  469,
     479,  490,  500,  511,  522,  533,  544,  555,  567,  578,  590,  602,  614,  626,  639,  651,
     664,  676,  689,  702,  715,  728,  742,  755,  769,  783,  797,  811,  825,  840,  854,  869,
     884,  899,  914,  929,  945,  960,  976,  992, 1008, 1024, 1041, 1057, 1074, 1091, 1108, 1125,
    1142, 1159, 1177, 1195, 1213, 1231, 1249, 1267, 1286, 1304, 1323, 1342, 1361, 1381, 1400, 1420,
    1440, 1459, 1480, 1500, 1520, 1541, 1562, 1582, 1603, 1625, 1646, 1668, 1689, 1711, 1733, 1755,
    1778, 1800, 1823, 1846, 1869, 1892, 1916, 1939, 1963, 1987, 2011, 2035, 2059, 2084, 2109, 2133,
    2159, 2184, 2209, 2235, 2260, 2286, 2312, 2339, 2365, 2392, 2419, 2446, 2473, 2500, 2527, 2555,
    2583, 2611, 2639, 2668, 2696, 2725, 2754, 2783, 2812, 2841, 2871, 2901, 2931, 2961, 2991, 3022,
    3052, 3083, 3114, 3146, 3177, 3209, 3240, 3272, 3304, 3337, 3369, 3402, 3435, 3468, 3501, 3535,
    3568, 3602, 3636, 3670, 3705, 3739, 3774, 3809, 3844, 3879, 3915, 3950, 3986, 4022, 4059, 4095,
};

inline constexpr auto LINEAR_TO_SRGB = [] {
  std::array<uint8_t, 4096> result{};
  int code = 0;
  for (int i = 0; i < 4096; ++i) {
    while (code < 255 && 2 * i >= SRGB_TO_LINEAR[code] + SRGB_TO_LINEAR[code + 1]) ++code;
    result[i] = code;
  }
  return result;
}();

inline uint8_t srgb_gray(uint8_t r, uint8_t g, uint8_t b) {
  const int luminance = 2126 * SRGB_TO_LINEAR[r] + 7152 * SRGB_TO_LINEAR[g] + 722 * SRGB_TO_LINEAR[b];
  return LINEAR_TO_SRGB[(luminance + 5000) / 10000];
}

// Compact an RGB888 JPEG scanline in place. Every output byte lands
// behind the next unread triple, including on odd-width images.
inline void grayscale_rgb_row(uint8_t *row, int width) {
  for (int x = 0; x < width; ++x)
    row[x] = srgb_gray(row[3 * x], row[3 * x + 1], row[3 * x + 2]);
}

}  // namespace esphome::remote_image
