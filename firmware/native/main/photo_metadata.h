#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace espframe::native {

inline std::atomic<uint8_t> active_device_language{};

struct PhotoMetadata {
  std::optional<std::chrono::sys_days> capture_day;
  std::array<char, 65> city{};
  std::array<char, 65> country{};
  bool location_known{};
  std::optional<std::string> album_names{};
};

struct PhotoMetadataSettings {
  static constexpr std::string_view date_taken = "Date Taken";
  static constexpr std::string_view relative_date = "Relative Date";
  static constexpr std::string_view day_first = "1 January, 2026";
  static constexpr std::string_view month_first = "January 1, 2026";

  static constexpr std::string_view month_year = "January 2026";

  enum class TakenFormat { DayFirst, MonthFirst, MonthYear };

  static constexpr std::string_view city_and_country = "City, Country";
  static constexpr std::string_view city_only = "City";
  static constexpr std::string_view country_only = "Country";

  enum class LocationFormat { CityAndCountry, City, Country };

  bool show_date{true};
  bool show_location{true};
  bool show_album{};
  bool relative{};
  TakenFormat taken_style{TakenFormat::DayFirst};
  LocationFormat location_style{LocationFormat::CityAndCountry};
  uint8_t language{};

  bool needs_time() const { return show_date && relative; }
  const char *date_format() const { return relative ? relative_date.data() : date_taken.data(); }
  const char *taken_format() const {
    if (taken_style == TakenFormat::MonthYear) return month_year.data();
    if (taken_style == TakenFormat::MonthFirst) return month_first.data();
    return day_first.data();
  }
  const char *location_format() const {
    if (location_style == LocationFormat::City) return city_only.data();
    if (location_style == LocationFormat::Country) return country_only.data();
    return city_and_country.data();
  }
  static std::optional<LocationFormat> parse_location_format(std::string_view name) {
    if (name == city_and_country) return LocationFormat::CityAndCountry;
    if (name == city_only) return LocationFormat::City;
    if (name == country_only) return LocationFormat::Country;
    return std::nullopt;
  }
};

}  // namespace espframe::native
