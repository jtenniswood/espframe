#include "photo_caption.h"
#include "clock_overlay.h"
#include "i18n.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

using namespace espframe::native;
using namespace std::chrono;

void verify_packed_masks() {
  // One 3x2 glyph. Set every unused low nibble to 15 so painting padding
  // would visibly overwrite the adjacent column.
  constexpr uint8_t glyphs[]{
      1, 0, 'A', 0, 0, 0, 0, 0,
      3, 0, 0, 3, 2, 8, 8, 3, 2,
      0xf0, 0x8f, 0x07, 0x0f,  // Face
      0x0f, 0x0f, 0x20, 0x1f,  // Shadow
  };
  PhotoCaption caption;
  caption.location.text[0] = 'A';
  caption.location.length = 1;
  caption.location.width = 3;
  constexpr uint16_t background = 0x39e7;
  constexpr uint16_t expected[2][3]{{0xffff, 0x0000, 0xa534}, {0x31a6, 0x94b2, 0x39c7}};
  for (const auto rotation : {ScreenRotation::Normal, ScreenRotation::UpsideDown,
                              ScreenRotation::Clockwise, ScreenRotation::Counterclockwise}) {
    const Viewport viewport{rotation};
    std::vector<uint16_t> frame(pixel_count, background);
    paint_photo_caption(frame.data(), glyphs, {}, caption, rotation, PhotoCaptionFade::opaque);
    const int left = viewport.width - 45 - caption.location.width;
    const int top = viewport.height - 50 - 38;
    for (int y = 0; y < 2; ++y) {
      for (int x = 0; x < 3; ++x)
        assert(frame[viewport.offset(left + x, top + y)] == expected[y][x]);
    }
    assert(std::count(frame.begin(), frame.end(), background) == pixel_count - 6);

    // At the first fade step, a strength of 34 rounds even the darkest
    // shadow to zero. At 35 only the fully covered shadow pixel appears.
    std::fill(frame.begin(), frame.end(), background);
    paint_photo_caption(frame.data(), glyphs, {}, caption, rotation, 1, 34);
    assert(frame[viewport.offset(left + 1, top)] == background);
    assert(frame[viewport.offset(left, top)] != background);
    std::fill(frame.begin(), frame.end(), background);
    paint_photo_caption(frame.data(), glyphs, {}, caption, rotation, 1, 35);
    assert(frame[viewport.offset(left + 1, top)] < background);
  }
}

int main(int argc, char **argv) {
  assert(argc == 3);
  verify_packed_masks();
  std::ifstream glyphs(argv[1], std::ios::binary);
  const std::vector<uint8_t> atlas{std::istreambuf_iterator<char>{glyphs}, {}};
  std::ifstream date_glyphs(argv[2], std::ios::binary);
  const std::vector<uint8_t> dates{std::istreambuf_iterator<char>{date_glyphs}, {}};
  assert(atlas.size() > 1000 && atlas.size() < 640 * 1024);
  assert(dates.size() > 1000 && dates.size() < 96 * 1024);

  const auto paint = [&](uint16_t *frame, const PhotoMetadata &metadata, const PhotoMetadataSettings &style,
                         ScreenRotation rotation, bool clock, const std::optional<std::tm> &time = {}) {
    const auto caption = prepare_photo_caption(atlas, dates, metadata, style, clock, time, rotation);
    paint_photo_caption(frame, atlas, dates, caption, rotation, PhotoCaptionFade::opaque);
  };

  PhotoMetadata photo;
  photo.capture_day = sys_days{year(2024)/2/29};
  std::strcpy(photo.city.data(), "São Paulo");
  std::strcpy(photo.country.data(), "Brazil");
  using TakenFormat = PhotoMetadataSettings::TakenFormat;
  PhotoMetadataSettings settings;
  const auto location = [&](const PhotoMetadata &metadata) {
    return prepare_photo_caption(atlas, dates, metadata, settings, false).location;
  };
  const auto combined = location(photo);
  assert(std::string_view(combined.text.data(), combined.length) == "São Paulo, Brazil");
  auto pair = photo;
  pair.country = pair.city;
  const auto once = location(pair);
  assert(std::string_view(once.text.data(), once.length) == "São Paulo");
  std::fill_n(pair.city.begin(), pair.city.size() - 1, 'A');
  std::fill_n(pair.country.begin(), pair.country.size() - 1, 'B');
  const auto longest = location(pair);
  assert(longest.ellipsis && longest.length > 0 && longest.length < longest.text.size());
  // Two full fields of narrow characters fit without a trailing NUL.
  std::fill_n(pair.city.begin(), pair.city.size() - 1, 'i');
  std::fill_n(pair.country.begin(), pair.country.size() - 1, 'l');
  const auto full = location(pair);
  assert(!full.ellipsis && full.length == full.text.size());
  assert(std::string_view(full.text.data(), full.length) == std::string(64, 'i') + ", " + std::string(64, 'l'));
  // A narrower layout must stop at a complete UTF-8 character.
  const std::string city_name = "São Paulo";
  std::strcpy(pair.city.data(), city_name.c_str());
  std::string country_name;
  for (int i = 0; i < 32; ++i)
    country_name += "é";
  std::strcpy(pair.country.data(), country_name.c_str());
  const auto portrait = prepare_photo_caption(atlas, dates, pair, settings, true, {}, ScreenRotation::Clockwise);
  const auto &shortened = portrait.location;
  assert(portrait.fits_beside_clock(ScreenRotation::Clockwise));
  const auto prefix = city_name + ", ";
  assert(shortened.ellipsis && shortened.length > prefix.size() && (shortened.length - prefix.size()) % 2 == 0);
  assert(std::string_view(shortened.text.data(), shortened.length) == (prefix + country_name).substr(0, shortened.length));

  assert(photo_caption_date(photo, settings, {}) == "29 February, 2024");
  settings.taken_style = TakenFormat::MonthFirst;
  assert(photo_caption_date(photo, settings, {}) == "February 29, 2024");
  settings.relative = true;
  std::tm local{};
  local.tm_year = 124;
  local.tm_mon = 2;
  local.tm_mday = 1;
  assert(photo_caption_date(photo, settings, local) == "1 day ago");
  assert(photo_caption_date(photo, settings, {}) == "February 29, 2024");
  settings.taken_style = TakenFormat::DayFirst;
  assert(photo_caption_date(photo, settings, {}) == "29 February, 2024");
  assert(photo_caption_date(PhotoMetadata{}, settings, {}).empty());

  settings.language = find_espframe_language("de");
  assert(photo_caption_date(photo, settings, local) == "vor 1 Tag");
  assert(photo_caption_date(photo, settings, {}) == "29 Februar, 2024");
  settings.taken_style = TakenFormat::MonthYear;
  assert(photo_caption_date(photo, settings, {}) == "Februar 2024");
  assert(photo_caption_date(photo, settings, local) == "vor 1 Tag");
  settings.taken_style = TakenFormat::DayFirst;
  settings.language = find_espframe_language("ru");
  assert(photo_caption_date(photo, settings, {}) == "29 Февраль, 2024");
  settings.language = find_espframe_language("he");
  assert(photo_caption_date(photo, settings, {}) == "2024 ,ראורבפ 29");
  settings.taken_style = TakenFormat::MonthFirst;
  assert(photo_caption_date(photo, settings, {}) == "2024 ,29 ראורבפ");
  local.tm_mday = 12;
  assert(photo_caption_date(photo, settings, local) == "םימי 12 ינפל");
  settings.language = 0;
  settings.taken_style = TakenFormat::DayFirst;
  local.tm_mday = 1;

  constexpr uint16_t background = 0x53a9;
  const std::vector<uint16_t> blank(pixel_count, background);
  auto normal = blank;
  auto rotation = blank;
  paint(normal.data(), photo, settings, ScreenRotation::Normal, true, local);
  paint(rotation.data(), photo, settings, ScreenRotation::UpsideDown, true, local);
  assert(normal != blank && std::equal(normal.begin(), normal.end(), rotation.rbegin()));
  assert(std::equal(normal.begin(), normal.begin() + 800 * panel_width, blank.begin()));
  auto album_photo = photo;
  album_photo.album_names = "Holiday, Family";
  assert(prepare_photo_caption(atlas, dates, album_photo, settings, false).album.width == 0);
  auto album_settings = settings;
  album_settings.show_album = true;
  for (const auto angle : {ScreenRotation::Normal, ScreenRotation::UpsideDown,
                           ScreenRotation::Clockwise, ScreenRotation::Counterclockwise}) {
    const auto caption = prepare_photo_caption(atlas, dates, album_photo, album_settings, true, local, angle);
    assert(std::string_view(caption.album.text.data(), caption.album.length) == "Holiday, Family");
    auto with_album = blank;
    auto without_album = blank;
    paint_photo_caption(with_album.data(), atlas, dates, caption, angle, PhotoCaptionFade::opaque);
    paint(without_album.data(), album_photo, settings, angle, true, local);
    assert(with_album != without_album);

    auto only_album = album_settings;
    only_album.show_date = only_album.show_location = false;
    const auto line = prepare_photo_caption(atlas, dates, album_photo, only_album, false, local, angle);
    assert(line.band_rows() && !line.date.width && !line.location.width);
    auto plain = blank;
    auto shadowed = blank;
    paint_photo_caption(plain.data(), atlas, dates, line, angle, PhotoCaptionFade::opaque, 0);
    paint_photo_caption(shadowed.data(), atlas, dates, line, angle, PhotoCaptionFade::opaque, 100);
    assert(plain != blank && plain != shadowed);
  }

  auto country_only = blank;
  const auto city = photo.city;
  photo.city = {};
  paint(country_only.data(), photo, settings, ScreenRotation::Normal, true, local);
  assert(normal != country_only);
  auto unsupported_city = blank;
  std::strcpy(photo.city.data(), "東京");
  paint(unsupported_city.data(), photo, settings, ScreenRotation::Normal, true, local);
  assert(unsupported_city == country_only);
  photo.city = city;

  using LocationFormat = PhotoMetadataSettings::LocationFormat;
  auto city_only = blank;
  auto city_photo = photo;
  city_photo.country = {};
  paint(city_only.data(), city_photo, settings, ScreenRotation::Normal, true, local);
  assert(city_only != normal && city_only != country_only);
  settings.location_style = LocationFormat::City;
  auto city_format = blank;
  paint(city_format.data(), photo, settings, ScreenRotation::Normal, true, local);
  assert(city_format == city_only);
  auto city_format_without_city = blank;
  auto country_photo = photo;
  country_photo.city = {};
  paint(city_format_without_city.data(), country_photo, settings, ScreenRotation::Normal, true, local);
  assert(city_format_without_city == country_only);
  settings.location_style = LocationFormat::Country;
  auto country_format = blank;
  paint(country_format.data(), photo, settings, ScreenRotation::Normal, true, local);
  assert(country_format == country_only);
  auto country_format_without_country = blank;
  paint(country_format_without_country.data(), city_photo, settings, ScreenRotation::Normal, true, local);
  assert(country_format_without_country == city_only);
  settings.location_style = LocationFormat::CityAndCountry;
  auto both_format = blank;
  paint(both_format.data(), photo, settings, ScreenRotation::Normal, true, local);
  assert(both_format == normal);

  auto capture_date_only = blank;
  settings.show_location = false;
  paint(capture_date_only.data(), photo, settings, ScreenRotation::Normal, false);
  assert(capture_date_only != blank);
  auto absolute_date = blank;
  settings.relative = false;
  paint(absolute_date.data(), photo, settings, ScreenRotation::Normal, false, local);
  assert(absolute_date == capture_date_only);

  auto date_as_location = blank;
  auto location_photo = photo;
  const auto date = photo_caption_date(photo, settings, {});
  std::strcpy(location_photo.city.data(), date.c_str());
  location_photo.country = {};
  auto location_style = settings;
  location_style.show_date = false;
  location_style.show_location = true;
  paint(date_as_location.data(), location_photo, location_style, ScreenRotation::Normal, false);
  assert(date_as_location == capture_date_only);

  settings.taken_style = TakenFormat::MonthYear;
  for (size_t language = 1; language < espframe_i18n_catalogue::LANGUAGE_COUNT; ++language) {
    settings.language = static_cast<uint8_t>(language);
    auto localized = blank;
    auto flipped = blank;
    paint(localized.data(), photo, settings, ScreenRotation::Normal, true);
    paint(flipped.data(), photo, settings, ScreenRotation::UpsideDown, true);
    assert(localized != blank && std::equal(localized.begin(), localized.end(), flipped.rbegin()));
  }
  settings.language = 0;

  settings.show_date = false;
  settings.show_location = true;
  std::strcpy(photo.city.data(), "A long city name on the far northern coastline of the country");
  std::strcpy(photo.country.data(), "Another long name for the surrounding territory and islands");
  auto clock_visible = blank;
  auto clock_hidden = blank;
  rotation = blank;
  paint(clock_visible.data(), photo, settings, ScreenRotation::Normal, true);
  paint(clock_hidden.data(), photo, settings, ScreenRotation::Normal, false);
  paint(rotation.data(), photo, settings, ScreenRotation::UpsideDown, true);
  assert(clock_visible != blank && std::equal(clock_visible.begin(), clock_visible.end(), rotation.rbegin()));
  const auto clock_rows = (ClockOverlay::first_row + ClockOverlay::rows) * panel_width;
  assert(std::equal(clock_visible.begin(), clock_visible.begin() + clock_rows, blank.begin()));
  assert(!std::equal(clock_hidden.begin(), clock_hidden.begin() + clock_rows, blank.begin()));

  const auto caption = prepare_photo_caption(atlas, dates, photo, settings, true);
  const int first_caption_row = panel_height - caption.band_rows();
  auto translucent = blank;
  paint_photo_caption(translucent.data(), atlas, dates, caption, ScreenRotation::Normal, 7);
  assert(translucent != blank && translucent != clock_visible);
  assert(std::equal(translucent.begin(), translucent.begin() + first_caption_row * panel_width, blank.begin()));
  std::vector<uint16_t> shadow_tones;
  for (const auto pixel : clock_visible) {
    if (pixel < background && std::find(shadow_tones.begin(), shadow_tones.end(), pixel) == shadow_tones.end())
      shadow_tones.push_back(pixel);
  }
  assert(shadow_tones.size() >= 3);
  auto no_shadow = blank;
  auto half_shadow = blank;
  auto strongest_shadow = blank;
  paint_photo_caption(no_shadow.data(), atlas, dates, caption, ScreenRotation::Normal, PhotoCaptionFade::opaque, 0);
  paint_photo_caption(half_shadow.data(), atlas, dates, caption, ScreenRotation::Normal, PhotoCaptionFade::opaque, 35);
  paint_photo_caption(strongest_shadow.data(), atlas, dates, caption, ScreenRotation::Normal, PhotoCaptionFade::opaque,
                      100);
  assert(no_shadow != blank && half_shadow != no_shadow && half_shadow != clock_visible);
  assert(strongest_shadow != clock_visible);
  for (size_t i = 0; i < blank.size(); ++i) {
    assert(no_shadow[i] >= background);
    assert(strongest_shadow[i] <= clock_visible[i] && clock_visible[i] <= half_shadow[i] && half_shadow[i] <= no_shadow[i]);
    if (clock_visible[i] == 0xffff)
      assert(no_shadow[i] == 0xffff);
  }
  auto invisible = blank;
  paint_photo_caption(invisible.data(), atlas, dates, caption, ScreenRotation::Normal, 0);
  assert(invisible == blank);

  settings.show_date = settings.show_location = false;
  normal = blank;
  paint(normal.data(), photo, settings, ScreenRotation::Normal, true, local);
  assert(normal == blank);

  PhotoCaptionFade fade;
  assert(fade.update(0, 1).opacity == 0);
  assert(fade.update(249'999, 1).opacity == 0);
  assert((fade.update(320'000, 1) == PhotoCaptionSample{1, 7}));
  assert((fade.update(390'000, 1) == PhotoCaptionSample{1, PhotoCaptionFade::opaque}));

  assert((fade.update(500'000, std::nullopt) == PhotoCaptionSample{1, PhotoCaptionFade::opaque}));
  assert((fade.update(535'000, std::nullopt) == PhotoCaptionSample{1, 7}));
  assert(fade.update(570'000, std::nullopt).opacity == 0);

  // A new swipe before the caption appears restarts the still period.
  assert(fade.update(600'000, 2).opacity == 0);
  assert(fade.update(849'999, 2).opacity == 0);
  assert(fade.update(850'000, std::nullopt).opacity == 0);
  assert(fade.update(900'000, 2).opacity == 0);
  assert(fade.update(1'149'999, 2).opacity == 0);
  assert((fade.update(1'290'000, 2) == PhotoCaptionSample{2, PhotoCaptionFade::opaque}));

  // Contact clears a visible caption before the first swipe frame.
  fade.interrupt();
  assert(fade.update(1'300'000, std::nullopt).opacity == 0);
  assert(fade.update(1'400'000, 3).opacity == 0);
  assert(fade.update(1'649'999, 3).opacity == 0);
  assert((fade.update(1'790'000, 3) == PhotoCaptionSample{3, PhotoCaptionFade::opaque}));

  // Touch also interrupts an outgoing caption already fading over a photo.
  assert(fade.update(1'800'000, std::nullopt).opacity != 0);
  fade.interrupt();
  assert(fade.update(1'810'000, std::nullopt).opacity == 0);
}
