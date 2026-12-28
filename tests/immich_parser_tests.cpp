#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include "components/espframe/immich_helpers.h"

static std::string fixture(const char *name) {
  std::ifstream input(std::string("tests/fixtures/immich/") + name + ".json");
  assert(input.good());
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

static void test_independent_photo_selection() {
  const std::string base = "https://immich.example.test";
  const std::string photos = R"JSON([
    null,
    {"width":100,"height":200},
    {"id":"landscape","width":200,"height":100},
    {"id":"portrait-a","width":100,"height":200,"localDateTime":"2026-04-21T12:00:00"},
    {"id":"portrait-b","width":100,"height":200,"localDateTime":"2025-12-01T12:00:00"},
    {"id":"portrait-c","width":100,"height":200,"localDateTime":"2024-03-02T12:00:00"}
  ])JSON";
  const std::vector<std::string> ids = {"portrait-a", "portrait-b", "portrait-c"};
  // The same server response must allow each matching photo to be selected by
  // a frame's own random draw, including the bare-array metadata response.
  for (uint32_t draw = 0; draw < ids.size(); ++draw) {
    esp_random_test_value = draw;
    ImmichAssetMeta meta;
    assert(!parse_immich_asset(photos, base, &meta, "Portrait Only").empty());
    assert(meta.asset_id == ids[draw]);
    for (const auto &body : {photos, "{\"assets\":{\"items\":" + photos + "}}",
                            "{\"assets\":{\"assets\":" + photos + "}}"}) {
      assert(!parse_immich_metadata_asset(body, base, &meta, "Portrait Only").empty());
      assert(meta.asset_id == ids[draw]);
      if (draw == 1) assert(meta.date == "1 December, 2025");
    }
    assert(!parse_immich_asset(photos, base, &meta, "Landscape Only").empty());
    assert(meta.asset_id == "landscape");
  }

  // Different frame draws must also change playback order when Immich returns
  // identical batches. Every eligible photo stays in the batch exactly once.
  std::vector<std::vector<std::string>> orders;
  for (uint32_t draw : {0U, 1U}) {
    esp_random_test_value = draw;
    std::vector<ImmichAssetMeta> pool;
    assert(append_immich_asset_candidates(photos, base, pool, "Portrait Only") == 3);
    std::vector<std::string> order;
    while (!pool.empty()) {
      order.push_back(pool.back().asset_id);
      pool.pop_back();
    }
    orders.push_back(order);
    std::sort(order.begin(), order.end());
    assert(order == ids);
  }
  assert(orders[0] != orders[1]);
  std::vector<ImmichAssetMeta> pool;
  assert(append_immich_asset_candidates(photos, base, pool, "Portrait Only", 2) == 2);
  assert(pool.size() == 2);
  assert(append_immich_asset_candidates(photos, base, pool, "Portrait Only", 2) == 0);
  assert(append_immich_asset_candidates(photos, base, pool, "Portrait Only", 6) == 1);
  assert(pool.size() == 3);
  assert(append_immich_asset_candidates(photos, base, pool, "Portrait Only", 6) == 0);
  ImmichAssetMeta meta;
  assert(parse_immich_asset("[]", base, &meta).empty());
  assert(parse_immich_asset("[null,{}]", base, &meta).empty());
  assert(parse_immich_asset(photos, base, nullptr).empty());
  esp_random_test_value = 0;
}

static void test_edited_photo_orientation() {
  const std::string base = "https://immich.example.test";
  const std::string cropped = R"({
    "id":"cropped","isEdited":true,"width":600,"height":900,
    "exifInfo":{"exifImageWidth":1600,"exifImageHeight":1200,"orientation":"1"}
  })";
  const std::string rotated = R"({
    "id":"rotated","isEdited":true,"width":1600,"height":1200,
    "exifInfo":{"exifImageWidth":1600,"exifImageHeight":1200,"orientation":"6"}
  })";
  ImmichAssetMeta meta;
  assert(!parse_immich_asset(cropped, base, &meta, "Portrait Only").empty());
  assert(meta.orientation_known && meta.is_portrait);
  assert(parse_immich_asset(cropped, base, &meta, "Landscape Only").empty());
  assert(!parse_immich_asset(rotated, base, &meta, "Landscape Only").empty());
  assert(meta.orientation_known && !meta.is_portrait);
  assert(parse_immich_asset(rotated, base, &meta, "Portrait Only").empty());
  assert(find_immich_portrait_companion_url("[" + rotated + "," + cropped + "]", base, "primary") ==
         base + "/api/assets/cropped/thumbnail?size=preview&edited=true");

  // A missing edited dimension still requires the complete original EXIF pair.
  const std::string incomplete = R"({
    "id":"partial","isEdited":true,"width":1600,"height":null,
    "exifInfo":{"exifImageWidth":1600,"exifImageHeight":1200,"orientation":"6"}
  })";
  assert(!parse_immich_asset(incomplete, base, &meta, "Portrait Only").empty());
  const std::string unedited = R"({
    "id":"original","isEdited":false,"width":1600,"height":1200,
    "exifInfo":{"exifImageWidth":1600,"exifImageHeight":1200,"orientation":"6"}
  })";
  assert(!parse_immich_asset(unedited, base, &meta, "Portrait Only").empty());
  assert(find_immich_portrait_companion_url("[" + unedited + "]", base, "primary") ==
         base + "/api/assets/original/thumbnail?size=preview&edited=true");
}

int main() {
  test_edited_photo_orientation();
  test_independent_photo_selection();
  const std::string base = "https://immich.example.test";
  const std::string candidates = R"JSON([
    {"id":"primary","width":100,"height":200,"localDateTime":"2026-04-21T12:00:00"},
    {"id":"landscape","width":200,"height":100,"localDateTime":"2026-04-21T12:00:00"},
    {"id":"unknown-date","width":100,"height":200},
    {"id":"before","width":100,"height":200,"localDateTime":"2026-04-21T11:59:55"},
    {"id":"after","width":100,"height":200,"localDateTime":"2026-04-21T12:00:05"}
  ])JSON";
  auto companion = [&](const std::string &body, const std::string &date, uint32_t *next = nullptr) {
    return find_immich_portrait_companion_url(body, base, "primary", date, next);
  };
  const std::string suffix = "/thumbnail?size=preview&edited=true";
  // A full first page can miss a companion that exists on a later cursor page.
  std::string first_page = "{\"assets\":{\"nextCursor\":\"opaque-page-2\",\"items\":[";
  for (int i = 0; i < 20; ++i) {
    if (i) first_page += ",";
    first_page += "{\"id\":\"landscape-" + std::to_string(i) + "\",\"width\":200,\"height\":100}";
  }
  first_page += "]}}";
  std::string cursor;
  uint32_t page = 99;
  assert(find_immich_portrait_companion_url(first_page, base, "primary", "", &page, &cursor).empty());
  assert(page == 0 && cursor == "opaque-page-2");
  const std::string second_page = "{\"assets\":{\"nextCursor\":null,\"items\":" + candidates + "}}";
  assert(!find_immich_portrait_companion_url(second_page, base, "primary", "", &page, &cursor).empty());
  assert(cursor.empty());
  for (const auto *invalid_cursor : {"42", "null", "{}"}) {
    cursor = "stale";
    find_immich_portrait_companion_url(std::string("{\"assets\":{\"items\":[],\"nextCursor\":") + invalid_cursor + "}}",
                                     base, "primary", "", nullptr, &cursor);
    assert(cursor.empty());
  }

  // Skip self/landscape, prefer a valid timestamp, and retain the first equal-distance match.
  assert(companion(candidates, "2026-04-21T12:00:00") == base + "/api/assets/before" + suffix);
  assert(companion(candidates, "invalid") == base + "/api/assets/unknown-date" + suffix);
  for (const auto *key : {"items", "assets"}) {
    uint32_t next = 0;
    assert(companion(std::string("{\"assets\":{\"nextPage\":\"3\",\"") + key + "\":" + candidates + "}}",
                     "2026-04-21T12:00:00", &next) == base + "/api/assets/before" + suffix);
    assert(next == 3);
  }
  std::string next_cursor;
  assert(find_immich_portrait_companion_url(
           "{\"assets\":{\"nextCursor\":\"cursor-2\",\"items\":" + candidates + "}}",
           base, "primary", "2026-04-21T12:00:00", nullptr, &next_cursor) ==
         base + "/api/assets/before" + suffix);
  assert(next_cursor == "cursor-2");
  assert(companion(R"JSON([{"id":"rotated","exifInfo":{"exifImageWidth":200,"exifImageHeight":100,"orientation":"6","dateTimeOriginal":"2026-04-21T12:00:00"}}])JSON",
                   "2026-04-21T12:00:00") == base + "/api/assets/rotated" + suffix);
  assert(companion("[]", "2026-04-21T12:00:00").empty());
  assert(companion("{", "2026-04-21T12:00:00").empty());
  const std::string portrait_id = "11111111-1111-4111-8111-111111111111";
  ImmichAssetMeta meta;
  assert(parse_immich_asset(fixture("asset-portrait"), base, &meta) ==
         base + "/api/assets/" + portrait_id + "/thumbnail?size=preview&edited=true");
  assert(meta.asset_id == portrait_id && meta.is_portrait && meta.orientation_known);
  assert(meta.date == "21 April, 2026" && meta.location == "London, UK" && meta.person == "Alex");
  assert(!parse_immich_asset(fixture("random-assets"), base, &meta, "Portrait Only").empty());
  assert(meta.asset_id == portrait_id);
  for (const auto *shape : {"metadata-items", "metadata-assets"}) {
    auto body = fixture(shape);
    size_t count = 999;
    assert(parse_immich_metadata_item_count(body, &count) && count == 2);
    assert(!parse_immich_metadata_asset(body, base, &meta, "Portrait Only").empty());
    assert(meta.asset_id == portrait_id);
    assert(!parse_immich_metadata_asset(body, base, &meta, "Landscape Only").empty());
    assert(!meta.is_portrait && meta.date == "1 December, 2025");
  }
  size_t count = 999;
  assert(parse_immich_metadata_item_count(fixture("metadata-empty"), &count) && count == 0);
  assert(parse_immich_metadata_asset(fixture("metadata-empty"), base, &meta).empty());
  for (const auto *invalid : {"{", "null", "{}", "{\"assets\":{\"items\":42}}"}) {
    count = 999;
    assert(!parse_immich_metadata_item_count(invalid, &count) && count == 999);
    assert(parse_immich_metadata_asset(invalid, base, &meta).empty());
    assert(parse_immich_asset(invalid, base, &meta).empty());
  }
  assert(parse_immich_statistics_total("{\"images\":12}") == 12);
  assert(parse_immich_statistics_total("{\"total\":-1}") == 0);
  uint32_t album_count = 99;
  assert(parse_immich_album_asset_count("{\"assetCount\":0}", &album_count) && album_count == 0);
  assert(!parse_immich_album_asset_count("{\"assetCount\":\"0\"}", &album_count));
  assert(parse_immich_metadata_next_cursor(
           "{\"assets\":{\"nextCursor\":\"cursor-3\"}}") == "cursor-3");
  assert(parse_immich_metadata_next_cursor(
           "{\"assets\":{\"nextCursor\":null}}").empty());
  const std::string scoped_asset =
      "{\"assets\":{\"items\":[{\"id\":\"asset-1\",\"people\":[{\"id\":\"33333333-3333-4333-8333-333333333333\"},{\"id\":\"55555555-5555-4555-8555-555555555555\"}],\"tags\":[{\"id\":\"44444444-4444-4444-8444-444444444444\"}]}]}}";
  assert(immich_asset_filter_scope(
           scoped_asset, "asset-1",
           "33333333-3333-4333-8333-333333333333,55555555-5555-4555-8555-555555555555",
           "people") ==
         "33333333-3333-4333-8333-333333333333,55555555-5555-4555-8555-555555555555");
  assert(immich_asset_filter_scope(
           scoped_asset, "asset-1",
           "44444444-4444-4444-8444-444444444444,55555555-5555-4555-8555-555555555555",
           "tags") == "44444444-4444-4444-8444-444444444444");
  assert(immich_asset_filter_scope(
           "{\"id\":\"asset-1\",\"tags\":[{\"id\":\"44444444-4444-4444-8444-444444444444\"}]}",
           "asset-1", "44444444-4444-4444-8444-444444444444", "tags") ==
         "44444444-4444-4444-8444-444444444444");
  const std::string first = "33333333-3333-4333-8333-333333333333";
  const std::string second = "55555555-5555-4555-8555-555555555555";
  assert(immich_asset_filter_scope(scoped_asset, "asset-1", second + ", bad, " + first + "," + second,
                                   "people") == second + "," + first + "," + second);
  // Shared-albums list (GET /api/albums?isShared=true): collects every ID and
  // reports whether the body parsed, so a truncated response is not mistaken
  // for "no shared albums".
  const std::string shared_a = "11111111-1111-4111-8111-111111111111";
  const std::string shared_b = "22222222-2222-4222-8222-222222222222";
  bool shared_ok = false;
  assert(build_album_id_csv("[{\"id\":\"" + shared_a + "\",\"albumName\":\"A\"},"
                            "{\"albumName\":\"no id\"},"
                            "{\"id\":\"" + shared_b + "\"}]", &shared_ok) == shared_a + "," + shared_b);
  assert(shared_ok);
  assert(build_album_id_csv("[]", &shared_ok).empty() && shared_ok);
  assert(build_album_id_csv("[{\"id\":\"" + shared_a, &shared_ok).empty() && !shared_ok);
  assert(build_album_id_csv("{}", &shared_ok).empty() && !shared_ok);
  // Album names for an asset (GET /api/albums?assetId=): only albums in the
  // active filter are named, in the order Immich returned them.
  const std::string album_a = "11111111-1111-4111-8111-111111111111";
  const std::string album_b = "22222222-2222-4222-8222-222222222222";
  const std::string album_c = "33333333-3333-4333-8333-333333333333";
  const std::string albums_body =
      "[{\"id\":\"" + album_a + "\",\"albumName\":\"Holiday\"},"
      "{\"id\":\"" + album_b + "\",\"albumName\":\"Family\"},"
      "{\"id\":\"" + album_c + "\",\"albumName\":\"Other\"}]";
  assert(parse_immich_albums_response(albums_body, album_a + "," + album_c) == "Holiday, Other");
  assert(parse_immich_albums_response(albums_body, album_b) == "Family");
  assert(parse_immich_albums_response(
             albums_body, "44444444-4444-4444-8444-444444444444").empty());
  assert(parse_immich_albums_response(albums_body, "").empty());
  assert(parse_immich_albums_response("not json", album_a).empty());
  assert(parse_immich_albums_response("{}", album_a).empty());
  assert(parse_immich_albums_response("[{\"id\":\"" + album_a + "\"}]", album_a).empty());
  const std::string family_then_empty =
      "[{\"id\":\"" + album_b + "\",\"albumName\":\"Family\"},"
      "{\"id\":\"" + album_a + "\",\"albumName\":\"\"}]";
  assert(parse_immich_albums_response(family_then_empty, album_a + "," + album_b) == "Family");
  assert(parse_immich_albums_response(R"([
    {"id":"bad","albumName":"Unselected"},
    {"id":"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","albumName":"  "},
    {"id":"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","albumName":"  Montréal  "}
  ])", "bad, AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA") == "Montréal");
  const auto long_albums = [&](size_t count) {
    return "[{\"id\":\"" + album_a + "\",\"albumName\":\"" + std::string(count, 'a') + "\"},"
           "{\"id\":\"" + album_b + "\",\"albumName\":\"Été\"}]";
  };
  // The second name must fit a complete UTF-8 character after the comma.
  assert(parse_immich_albums_response(long_albums(127), album_a + "," + album_b) == std::string(127, 'a'));
  assert(parse_immich_albums_response(long_albums(126), album_a + "," + album_b) == std::string(126, 'a') + ", É");
  assert(parse_immich_albums_response(long_albums(500), album_a) == std::string(130, 'a'));
  std::cout << "Immich production parser tests passed\n";
}
