#include "immich_selection.h"
#include "photo_cycle.h"
#include "unavailable_previews.h"

#include "cJSON.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace espframe::native;
using namespace std::chrono;

void test_random_photo_order(const std::vector<ImmichPhoto> &photos) {
  // Try every order Immich can return for a small album, including a
  // refill that starts with the last photo of the previous round.
  for (size_t size = 1; size <= 4; ++size) {
    std::vector<ImmichPhoto> album(photos.begin(), photos.begin() + size);
    const auto by_id = [](const auto &a, const auto &b) { return a.id < b.id; };
    std::sort(album.begin(), album.end(), by_id);
    do {
      PhotoHistory history;
      for (size_t i = 0; i < size; ++i)
        history.append({photos[i].id});
      auto pending = album;
      order_random_photos(pending, history);
      assert(std::is_permutation(pending.begin(), pending.end(), album.begin(),
                                 [](const auto &a, const auto &b) { return a.id == b.id; }));
      while (!pending.empty()) {
        const auto &next = pending.back();
        assert(!history.recently_seen(next.id, size / 2));
        history.append({next.id});
        pending.pop_back();
      }
    } while (std::next_permutation(album.begin(), album.end(), by_id));
  }

  // A full batch in reverse playback order would otherwise repeat the
  // entire end of the last round immediately.
  PhotoHistory history;
  std::vector<ImmichPhoto> batch(photo_search_batch, photos.front());
  for (size_t i = 0; i < batch.size(); ++i) {
    batch[i].id[0] = "0123456789abcdef"[i];
    history.append({batch[i].id});
  }
  order_random_photos(batch, history);
  for (auto it = batch.rbegin(); it != batch.rend(); ++it) {
    assert(!history.recently_seen(it->id, photo_search_batch / 2));
    history.append({it->id});
  }

  history.start_at(1);
  history.append({photos[0].id, photos[1].id});
  history.append({photos[2].id, photos[3].id});
  std::vector<ImmichPhoto> pending{photos[0], photos[1], photos[2], photos[3]};
  order_random_photos(pending, history);
  assert(!history.recently_seen(pending.back().id, 1));

  // Fresh results keep their random order ahead of either member of a pair.
  pending = {photos[4], photos[1], photos[5], photos[2]};
  order_random_photos(pending, history);
  assert(pending.back().id == photos[5].id && pending[2].id == photos[4].id);

  // Both recently seen companions match. Avoid repeating the previous
  // slide even if it has a closer date, except for ordered album playback.
  history.start_at(20);
  history.append({photos[4].id});
  history.append({photos[1].id, photos[2].id});
  const auto rank = [&](size_t index, bool paged = false) {
    return portrait_companion_rank(photos[0], photos[index], history, paged);
  };
  assert(rank(4) < rank(1) && rank(4) < rank(2));
  assert(rank(1, true) < rank(4, true));
  assert(rank(5) < rank(4));
}

void test_unavailable_previews(const AssetId &first, const AssetId &second) {
  UnavailablePreviews unavailable;
  assert(!unavailable.contains(first, 0));
  for (const int status : {0, 401, 403, 408, 429, 500, 503})
    assert(!unavailable.remember_failure(first, status, 1));
  assert(!unavailable.contains(first, 1));
  for (const int status : {400, 404}) {
    assert(unavailable.remember_failure(first, status, 1));
    assert(unavailable.contains(first, 30'000'000));
    assert(!unavailable.contains(second, 1));
    assert(!unavailable.contains(first, 30'000'001));
    unavailable.clear();
  }
  assert(unavailable.remember_failure(first, 410, 2));
  assert(unavailable.remember_failure(second, 413, 3));
  for (char suffix : std::string_view{"0123456789abcdefghijklmnopqrst"}) {
    AssetId id = first;
    id[35] = suffix;
    id[0] = 'f';
    assert(unavailable.remember_failure(id, 200, 4));
  }
  assert(unavailable.contains(first, 4));
  assert(unavailable.contains(second, 4));

  // A new failure evicts the oldest entry, and refreshing an existing
  // failure extends its expiry without evicting another preview.
  assert(unavailable.remember_failure(second, 404, 5));
  assert(unavailable.contains(first, 5));
  AssetId third = second;
  third[0] = 'f';
  assert(unavailable.remember_failure(third, 404, 6));
  assert(!unavailable.contains(first, 6));
  assert(unavailable.contains(second, 30'000'004));
  assert(!unavailable.contains(second, 30'000'005));
}

void test_search_batch() {
  // Count live cJSON allocations separately from the retained photo metadata.
  static size_t live = 0;
  static size_t peak = 0;
  cJSON_Hooks hooks{
      [](size_t bytes) {
        void *ptr = std::malloc(bytes);
        assert(ptr);
        peak = std::max(peak, ++live);
        return ptr;
      },
      [](void *ptr) {
        if (ptr)
          --live;
        std::free(ptr);
      }};
  cJSON_InitHooks(&hooks);

  std::string batch = "[";
  size_t single_peak = 0;
  size_t paged_peak = 0;
  const auto as_page = [&] {
    return R"({"albums":{"items":[]},"assets":{"nextPage":8,"items":)" + batch + R"(],"total":23}})";
  };
  for (char suffix : std::string_view("0123456789abcdef")) {
    if (batch.size() > 1)
      batch += ",\n";
    batch += R"({"id":"c48e2980-18ac-4d7d-876a-a636759a1ae)";
    batch += suffix;
    batch += R"(","type":"IMAGE","width":800,"height":1200,"visibility":"timeline","isFavorite":false,
                "localDateTime":"2026-03-04T10:45:00.000Z","exifInfo":{"city":"London","country":"United Kingdom",
                "orientation":"1","exifImageWidth":800,"exifImageHeight":1200,"description":"escaped \" ],"},
                "people":[{"name":"Jane"}]})";
    if (suffix == '0') {
      assert(parse_photo_search(batch + ']', photo_search_batch, false, false).photos.size() == 1);
      assert(!live && peak);
      single_peak = peak;
      peak = 0;
      assert(parse_photo_search(as_page(), photo_search_batch, true, false).photos.size() == 1);
      assert(!live && peak);
      paged_peak = peak;
      peak = 0;
    }
  }
  const auto result = parse_photo_search(batch + ']', photo_search_batch, false, false);
  assert(!live && peak == single_peak);
  peak = 0;
  const auto page = parse_photo_search(as_page(), photo_search_batch, true, false);
  cJSON_InitHooks(nullptr);
  assert(result.valid && result.photos.size() == photo_search_batch);
  assert(result.photos.front().id[35] == '0' && result.photos.back().id[35] == 'f');
  assert(std::string_view(result.photos.front().metadata.city.data()) == "London");
  assert(page.valid && page.next_page == 8 && page.photos.size() == photo_search_batch);
  assert(page.photos.front().id == result.photos.front().id && page.photos.back().id == result.photos.back().id);
  assert(!live && peak == paged_peak);

  // A good first record must not hide a malformed remainder after the limit.
  for (const auto *tail : {"", ",]", " {}]", ",{]", "] null", ",\xef\xbb\xbf{}]"}) {
    const auto invalid = parse_photo_search(batch + tail, 1, false, false);
    assert(!invalid.valid && invalid.photos.empty());
  }
  assert(parse_photo_search("\xef\xbb\xbf [ \t ] \n", 1, false, false).valid);
  assert(parse_photo_search("[null,{},[1,2]]", 0, false, false).valid);

  // Escaped keys and duplicate fields keep cJSON's first-match semantics.
  const auto duplicates = parse_photo_search(
      R"({"\u0061ssets":{"items":[],"items":null,"nextPage":"4","nextPage":7},"assets":null})", 1, true, false);
  assert(duplicates.valid && duplicates.photos.empty() && duplicates.next_page == 4);
  assert(duplicates.photos.capacity() == 0);
  assert(parse_photo_search(as_page(), std::numeric_limits<size_t>::max(), true, false).photos.size() ==
         photo_search_batch);
  assert(!parse_photo_search(R"({"assets":{},"assets":{"items":[]}})", 1, true, false).valid);
  assert(!parse_photo_search(R"({"assets":{"items":null,"items":[]}})", 1, true, false).valid);
  for (const auto *tail : {",]}}", "]", "],}", "]},}", R"(]},"other":{"bad":}})", "]}} trailing"}) {
    const auto invalid = parse_photo_search(R"({"assets":{"nextPage":8,"items":)" + batch + tail, 1, true, false);
    assert(!invalid.valid && invalid.photos.empty() && !invalid.next_page);
  }
}

ImmichPhoto cycle_photo(unsigned number, unsigned day = 1) {
  ImmichPhoto photo;
  std::snprintf(photo.id.data(), photo.id.size(), "%08u-18ac-4d7d-876a-a636759a1aec", number);
  std::snprintf(photo.file_created_at.data(), photo.file_created_at.size(), "2024-03-%02uT12:00:00.000Z", day);
  return photo;
}

void test_photo_cycle() {
  PhotoCycle cycle;
  // Play past both the batch and the 128-slide navigation history. A
  // new pass should start only after every page has been consumed.
  for (unsigned size : {1u, 4u, 16u, 150u, 150u}) {
    unsigned left = size;
    std::string cursor;
    do {
      cycle.begin(1);
      assert(cycle.refill() == 0 && cycle.page(0).cursor == cursor);
      PhotoSearchResult page;
      page.valid = true;
      for (unsigned i = 0; i < photo_search_batch && i < left; ++i)
        page.photos.push_back(cycle_photo(left - i));
      cursor = left > photo_search_batch ? std::to_string(left - photo_search_batch) : "";
      page.next_cursor = cursor;
      cycle.accept(0, std::move(page));
      const auto batch = cycle.take();
      assert(!batch.empty());
      for (const auto &photo : batch) {
        assert(photo.id == cycle_photo(left).id);
        --left;
      }
      assert(cycle.more() == (left > 0));
    } while (left);
  }

  // Interleaved, overlapping groups with equal timestamps, an empty
  // locally filtered page and a transport retry on the other branch.
  const auto a = cycle_photo(1, 3), b = cycle_photo(4, 2), c = cycle_photo(3, 2), d = cycle_photo(5);
  cycle.begin(2);
  cycle.accept(0, {{a, c}, 2, {}, true});
  assert(cycle.take().empty() && cycle.refill() == 1);
  cycle.accept(1, {{}, 0, "page2", true});
  assert(cycle.take().empty() && cycle.refill() == 1);
  cycle.accept(1, {});
  assert(cycle.refill() == 1 && cycle.page(1).cursor == "page2");
  cycle.page(1).shrink();
  assert(cycle.page(1).count == 4 && cycle.page(1).cursor == "page2");
  cycle.accept(1, {{a, b, c, d}, 0, {}, true});
  const auto first = cycle.take();
  assert(first.size() == 3 && first[0].id == a.id && first[1].id == b.id && first[2].id == c.id);
  assert(cycle.refill() == 0 && cycle.page(0).number == 2);
  cycle.page(0).shrink();
  assert(cycle.page(0).number == 5 && cycle.page(0).count == 4);
  cycle.accept(0, {{c, d}, 0, {}, true});  // A new upload pushed c onto this page too.
  const auto last = cycle.take();
  assert(last.size() == 1 && last[0].id == d.id && !cycle.more());

  // An unmatched portrait can pair across pages, even after an empty page.
  cycle.begin(1);
  cycle.accept(0, {{a}, 0, "more", true});
  auto portrait = cycle.take().front();
  portrait.portrait = true;
  cycle.defer_portrait(portrait);
  cycle.accept(0, {{}, 0, "last", true});
  assert(cycle.take().empty() && cycle.more());
  cycle.accept(0, {{b}, 0, {}, true});
  const auto pair = cycle.take();
  assert(pair.size() == 2 && pair.front().id == a.id && pair.back().id == b.id && !cycle.more());

  // With three compatible portraits, the last one needs the first partner
  // from the next pass. Two passes should yield AB, CA, BC.
  auto portraits = std::vector{a, b, c};
  for (auto &photo : portraits)
    photo.portrait = photo.orientation_known = true;
  cycle.begin(1);
  cycle.accept(0, {portraits, 0, {}, true});
  const auto odd = cycle.take();
  assert(odd.size() == 3 && !cycle.more());
  cycle.defer_portrait(odd.back());
  cycle.begin(1);
  cycle.accept(0, {portraits, 0, {}, true});
  const auto wrapped = cycle.take();
  assert(wrapped.size() == 3 && wrapped[0].id == c.id && wrapped[1].id == a.id && wrapped[2].id == b.id);
  assert(cycle.more() && !cycle.refill());
  cycle.defer_portrait(wrapped.back());
  const auto final_pair = cycle.take();
  assert(final_pair.size() == 2 && final_pair[0].id == b.id && final_pair[1].id == c.id && !cycle.more());

  // Filtering out just the last page still leaves a portrait waiting,
  // whereas a completely empty pass clears it.
  cycle.begin(1);
  cycle.accept(0, {{portrait}, 0, "filtered", true});
  cycle.defer_portrait(cycle.take().front());
  cycle.accept(0, {{}, 0, {}, true});
  assert(cycle.take().empty() && !cycle.more());
  cycle.begin(1);
  cycle.accept(0, {{b}, 0, {}, true});
  assert(cycle.take().size() == 2);
  cycle.defer_portrait(portrait);
  cycle.begin(1);
  cycle.accept(0, {{}, 0, {}, true});
  assert(cycle.take().empty() && !cycle.more());
  cycle.begin(1);
  cycle.accept(0, {{b}, 0, {}, true});
  assert(cycle.take().size() == 1);

  // A lone portrait must never pair with itself or leak into a changed selection.
  cycle.defer_portrait(portrait);
  cycle.begin(1);
  cycle.accept(0, {{portrait}, 0, {}, true});
  assert(cycle.take().size() == 1);
  cycle.begin(1);
  cycle.accept(0, {{a}, 0, "another", true});
  cycle.defer_portrait(cycle.take().front());
  cycle.reset();
  cycle.begin(1);
  assert(cycle.page(0).cursor.empty());
  cycle.accept(0, {{c}, 0, {}, true});
  assert(cycle.take().size() == 1 && !cycle.more());
}

void test_cycle_search() {
  using Api = ImmichSearchApi;
  const PhotoSource album{PhotoSourceMode::Album, "c48e2980-18ac-4d7d-876a-a636759a1aec"};
  const PhotoSource favorites{PhotoSourceMode::Favorites, {}};
  assert(make_photo_search(16, {}, Api::Unknown, {}, 1, false, {}, 0, true).path.empty());
  const auto photos = parse_photo_search(R"({"assets":{"items":[
    {"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","localDateTime":"2024-03-01T00:12:00.000Z",
     "fileCreatedAt":"2024-02-29T23:12:00.123Z"},
    {"id":"0406c468-dabf-4777-bb93-ac6fdac62857"}
  ]}})", 16, true, false).photos;
  assert(photos.size() == 2 && photos[0].metadata.capture_day == parse_calendar_day("2024-03-01"));
  assert(std::string_view(photos[0].file_created_at.data()) == "2024-02-29T23:12:00.123Z");
  assert(photos[1].file_created_at.front() == '\0');
  const auto page = parse_photo_search(
      R"({"assets":{"items":[{"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","width":9,"height":7}],"nextCursor":"a\"b\\c"}})",
      16, true, false, {}, false, PhotoOrientation::Portrait);
  assert(page.valid && page.photos.empty() && !page.next_page && page.next_cursor == R"(a"b\c)");
  const auto next = make_photo_search(4, album, Api::Structured, {}, 2, true, {}, 0, true, page.next_cursor);
  assert(next.body.find(R"("cursor":"a\"b\\c","withExif":true)") != std::string::npos);
  assert(next.body.find("page") == std::string::npos);
  assert(parse_photo_search(R"({"assets":{"items":[],"nextCursor":null}})", 4, true, false).next_cursor.empty());
  assert(parse_photo_search(R"({"assets":{"items":[],"nextCursor":3}})", 4, true, false).next_cursor.empty());
  assert(!parse_photo_search(R"({"assets":{"items":null,"nextCursor":"abc"}})", 4, true, false).valid);

  for (const auto &source : {PhotoSource{}, favorites, album}) {
    const auto legacy = make_photo_search(4, source, Api::Legacy, {}, 7, false, {}, 0, true, "unused");
    assert(legacy.path == "/search/metadata" && legacy.paged && legacy.body.find(R"("page":7)") != std::string::npos);
    assert(legacy.body.find("cursor") == std::string::npos);
    const auto modern = make_photo_search(4, source, Api::Structured, {}, 1, false, {}, 0, true);
    assert(modern.path == "/search/metadata" && modern.paged);
    assert(modern.body == make_photo_search(4, source, Api::Structured).body);
  }
}

void test_cycle_filters() {
  using Api = ImmichSearchApi;
  const std::string a = "c48e2980-18ac-4d7d-876a-a636759a1aec";
  const std::string b = "0406c468-dabf-4777-bb93-ac6fdac62857";
  PhotoFilters filters;
  auto &criteria = filters.criteria;
  assert(cycle_photo_filter_count(filters, Api::Structured) == 1);
  criteria.albums_enabled = true;
  assert(cycle_photo_filter_count(filters, Api::Structured) == 0);
  criteria.album_ids = a + "," + b;
  criteria.people_enabled = true;
  criteria.person_ids = b + "," + a;
  criteria.person_matching = "All selected people";
  criteria.tags_enabled = true;
  criteria.excluded_tag_ids = b;
  assert(cycle_photo_filter_count(filters, Api::Legacy) == 0);
  assert(cycle_photo_filter_count(filters, Api::Structured) == 1);
  const auto combined = cycle_photo_filter_branch(filters, Api::Structured, 0);
  assert(combined.group == "All" && combined.album_ids == criteria.album_ids && combined.person_ids == criteria.person_ids);
  const auto request = make_filtered_photo_search(16, filters, combined, Api::Structured, {}, 8, false, {}, 0, true, "a\"b");
  assert(request.paged && request.path == "/search/metadata");
  assert(request.body.find(R"("cursor":"a\"b")") != std::string::npos && request.body.find("page") == std::string::npos);
  assert(request.body.find(R"("albumIds":{"any":["c48e2980-18ac-4d7d-876a-a636759a1aec","0406c468-dabf-4777-bb93-ac6fdac62857"]})") != std::string::npos);
  assert(request.body.find(R"("personIds":{"all":)") != std::string::npos);

  criteria.inclusion_matching = "Match any enabled group";
  assert(cycle_photo_filter_count(filters, Api::Structured) == 2);
  const auto albums = cycle_photo_filter_branch(filters, Api::Structured, 0);
  const auto people = cycle_photo_filter_branch(filters, Api::Structured, 1);
  assert(albums.group == "Album" && albums.album_ids == criteria.album_ids && albums.person_ids.empty());
  assert(people.group == "Person" && people.person_ids == criteria.person_ids && people.album_ids.empty());
  for (const auto &branch : {albums, people}) {
    const auto query = make_filtered_photo_search(16, filters, branch, Api::Structured, {}, 1, false, {}, 0, true);
    assert(query.body.find(R"("tagIds":{"none":["0406c468-dabf-4777-bb93-ac6fdac62857"]})") != std::string::npos);
  }
  criteria.albums_enabled = criteria.people_enabled = false;
  assert(cycle_photo_filter_count(filters, Api::Structured) == 1);
  assert(cycle_photo_filter_branch(filters, Api::Structured, 0).group.empty());

  criteria.albums_enabled = criteria.people_enabled = true;
  criteria.excluded_tag_ids.clear();
  criteria.tag_ids = a + "," + b;
  assert(cycle_photo_filter_count(filters, Api::Legacy) == 5);
  assert(cycle_photo_filter_branch(filters, Api::Legacy, 0).album_ids == a);
  assert(cycle_photo_filter_branch(filters, Api::Legacy, 1).album_ids == b);
  assert(cycle_photo_filter_branch(filters, Api::Legacy, 2).person_ids == criteria.person_ids);
  assert(cycle_photo_filter_branch(filters, Api::Legacy, 3).tag_ids == a);
  const auto last = cycle_photo_filter_branch(filters, Api::Legacy, 4);
  assert(last.group == "Tag" && last.tag_ids == b && last.album_ids.empty() && last.person_ids.empty());
  const auto flat = make_filtered_photo_search(4, filters, last, Api::Legacy, {}, 7, false, {}, 0, true);
  assert(flat.paged && flat.path == "/search/metadata" && flat.body.find(R"("page":7)") != std::string::npos);

  criteria.inclusion_matching = "Match all enabled groups";
  assert(cycle_photo_filter_count(filters, Api::Legacy) == 0);  // Compound any-tag requires structured search.
  criteria.tags_enabled = false;
  assert(cycle_photo_filter_count(filters, Api::Legacy) == 2);
  const auto second = cycle_photo_filter_branch(filters, Api::Legacy, 1);
  assert(second.group == "All" && second.album_ids == b && second.person_ids == criteria.person_ids && second.tag_ids.empty());
}

int main() {
  test_photo_cycle();
  test_cycle_search();
  test_cycle_filters();
  test_search_batch();
  const std::string album_filter = "11111111-1111-4111-8111-111111111111,22222222-2222-4222-8222-222222222222";
  const auto album_list = R"([
    {"id":"11111111-1111-4111-8111-111111111111","albumName":"Holiday"},
    {"id":"33333333-3333-4333-8333-333333333333","albumName":"Outside filter"},
    {"id":"22222222-2222-4222-8222-222222222222","albumName":"Family"}
  ])";
  assert(parse_photo_album_names(album_list, album_filter) == "Holiday, Family");
  assert(parse_photo_album_names(album_list, "") == "");
  assert(parse_photo_album_names(R"([
    {"id":"bad","albumName":"Unselected"},
    {"id":"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","albumName":"  "},
    {"id":"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","albumName":"  Montréal  "}
  ])", "bad, AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA") == "Montréal");
  const std::string long_name(128, 'a');
  const auto long_list = R"([{"id":"11111111-1111-4111-8111-111111111111","albumName":")" + long_name +
                         R"(日"},{"id":"22222222-2222-4222-8222-222222222222","albumName":"Other"}])";
  assert(parse_photo_album_names(long_list, album_filter) == long_name);
  assert(parse_photo_album_names("[]", album_filter) == "");
  assert(!parse_photo_album_names("{}", album_filter));
  assert(!parse_photo_album_names("[{", album_filter));

  constexpr std::string_view response = R"([
    {"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","localDateTime":"2024-03-01T00:12:00.000Z","width":700,"height":900,
     "exifInfo":{"city":" São Paulo ","country":"Brazil","dateTimeOriginal":"2024-02-29T23:12:00Z"}},
    {"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","width":900,"height":700},
    {"id":"eb492926-9046-408b-be47-a959620753bb","localDateTime":"2024-03-01T19:00:00.000Z","width":60,"height":90},
    {"id":"4aa2c696-c8d4-46c2-8dc2-3eda9087fb32","localDateTime":"2024-03-01T10:00:00.000Z",
     "exifInfo":{"exifImageWidth":2400,"exifImageHeight":1800,"orientation":"6"}},
    {"id":"0406c468-dabf-4777-bb93-ac6fdac62857","localDateTime":"2024-03-01T10:00:00.000Z","width":4000,"height":3000,
     "exifInfo":{"exifImageWidth":3000,"exifImageHeight":4000,"orientation":"1"}},
    {"id":"9e6e26d9-e821-4b7d-ae03-aa10ffc2201e","localDateTime":"2024-02-29T23:00:00.000Z","width":80,"height":90},
    {"id":"9e6e26d9-e821-4b7d-ae03-aa10ffc22010","localDateTime":"2023-02-29T23:00:00.000Z","width":80,"height":90},
    {"id":"not-a-uuid","localDateTime":"2024-03-01T19:00:00.000Z","width":80,"height":90}
  ] )";

  const auto photos = parse_photo_search(response, 16, false, false).photos;
  assert(photos.size() == 6);
  test_random_photo_order(photos);
  const auto &primary = photos[0];
  test_unavailable_previews(primary.id, photos[1].id);
  assert(primary.portrait && primary.metadata.capture_day == sys_days{year(2024)/3/1});
  const auto landscape = parse_photo_search(R"([
    {"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","width":80,"height":120},
    {"id":"0406c468-dabf-4777-bb93-ac6fdac62857","width":80,"height":80}])",
    1, false, false, {}, false, PhotoOrientation::Landscape);
  assert(landscape.valid && landscape.photos.size() == 1 && landscape.photos.front().id == photos[3].id);
  assert(std::string_view(primary.metadata.city.data()) == "São Paulo");
  assert(std::string_view(primary.metadata.country.data()) == "Brazil");
  assert(primary.metadata.location_known && !photos[1].metadata.location_known);
  const auto details = parse_photo_asset(R"({
    "id":"eb492926-9046-408b-be47-a959620753bb","type":"IMAGE",
    "exifInfo":{"city":"Amsterdam","country":"Netherlands"}
  })");
  assert(details && details->id == photos[1].id && details->metadata.location_known);
  assert(std::string_view(details->metadata.city.data()) == "Amsterdam");
  assert(!is_portrait_companion(primary, primary));
  assert(is_portrait_companion(primary, photos[1]));
  assert(is_portrait_companion(primary, photos[2]));
  assert(!is_portrait_companion(primary, photos[3])); // Normalized dimensions take precedence over EXIF.
  assert(photos[4].portrait && !is_portrait_companion(primary, photos[4]));
  assert(is_portrait_companion(primary, photos[4], 1)); // February 29 is one local day before March 1.
  auto two_days_away = photos[4];
  two_days_away.metadata.capture_day = *primary.metadata.capture_day + days{2};
  assert(!is_portrait_companion(primary, two_days_away, 1) && is_portrait_companion(primary, two_days_away, 2));
  auto month_away = photos[4];
  month_away.metadata.capture_day = *primary.metadata.capture_day + days{30};
  assert(!is_portrait_companion(primary, month_away, 14) && is_portrait_companion(primary, month_away, 30));
  month_away.metadata.capture_day = *primary.metadata.capture_day + days{365};
  assert(!is_portrait_companion(primary, month_away, 30));
  assert(is_portrait_companion(primary, month_away, portrait_pairing_any_time));
  month_away.metadata.capture_day.reset();
  assert(can_start_portrait_pair(month_away, portrait_pairing_any_time));
  assert(is_portrait_companion(primary, month_away, portrait_pairing_any_time));
  assert(!is_portrait_companion(primary, primary, portrait_pairing_any_time));
  assert(!is_portrait_companion(primary, photos[3], portrait_pairing_any_time));
  const std::array wider_pair{primary, two_days_away};
  const auto only_pairs = [](std::span<const ImmichPhoto> candidates, unsigned days = 0, const AssetId &exclude = {}) {
    return find_pair_or_landscape_seed(candidates, days, exclude, PhotoOrientation::Portrait);
  };
  assert(!only_pairs(wider_pair, 1) && only_pairs(wider_pair, 2) == 1);
  assert(!photos[5].metadata.capture_day && !is_portrait_companion(primary, photos[5]));
  assert(primary.orientation_known && photos[2].orientation_known && photos[3].orientation_known);
  assert(primary.can_stage_unpaired(PhotoOrientation::Portrait, false));
  assert(!primary.can_stage_unpaired(PhotoOrientation::Landscape, false));
  assert(!primary.can_stage_unpaired(PhotoOrientation::Any, true));
  assert(photos[3].can_stage_unpaired(PhotoOrientation::Any, true));
  assert(can_start_portrait_pair(primary));
  assert(!can_start_portrait_pair(photos[3]));
  assert(!can_start_portrait_pair(photos[5]));
  assert(only_pairs(photos) == 2);
  assert(only_pairs(photos, 0, photos[2].id) == 1);
  assert(!only_pairs(wider_pair, 2, primary.id));
  assert(!only_pairs(wider_pair, 2, two_days_away.id));
  assert(!only_pairs(std::span(photos).last(3)));
  auto undated_landscape = photos[3];
  undated_landscape.metadata.capture_day.reset();
  assert(can_play_with_required_pairs(undated_landscape, PhotoOrientation::Any));
  assert(!can_play_with_required_pairs(undated_landscape, PhotoOrientation::Portrait));
  assert(!can_play_with_required_pairs(photos[5], PhotoOrientation::Any));
  const std::array mixed{primary, photos[1], undated_landscape, photos[4]};
  assert(find_pair_or_landscape_seed(mixed, 0, {}, PhotoOrientation::Any) == 2);
  assert(find_pair_or_landscape_seed(mixed, 0, undated_landscape.id, PhotoOrientation::Any) == 1);
  assert(only_pairs(mixed) == 1);
  const auto uncertain = parse_photo_search(R"([
    {"id":"ef492926-9046-408b-be47-a959620753bb","localDateTime":"2024-03-01T19:00:00Z","width":null,"height":null},
    {"id":"ec492926-9046-408b-be47-a959620753bb","localDateTime":"2024-03-01T19:00:00Z","exifInfo":{"exifImageWidth":1920,"exifImageHeight":1080}},
    {"id":"ed492926-9046-408b-be47-a959620753bb","localDateTime":"2024-03-01T19:00:00Z","isEdited":true,"width":1920,"height":1080}
  ])", 3, false, false).photos;
  assert(uncertain.size() == 3);
  for (const auto &photo : uncertain)
    assert(!photo.orientation_known && can_start_portrait_pair(photo) &&
           photo.may_match_orientation(PhotoOrientation::Portrait) && photo.may_match_orientation(PhotoOrientation::Landscape) &&
           !photo.can_stage_unpaired(PhotoOrientation::Any, false));
  assert(!only_pairs(uncertain));
  const auto cropped = parse_photo_asset(R"({
    "id":"ed492926-9046-408b-be47-a959620753bb","type":"IMAGE","localDateTime":"2024-03-01T19:00:00Z",
    "isEdited":true,"width":600,"height":900,"exifInfo":{"exifImageWidth":1920,"exifImageHeight":1080}
  })");
  assert(cropped && !cropped->orientation_known && is_portrait_companion(primary, *cropped));
  assert(!is_portrait_companion(primary, uncertain.back()));
  auto undated_preview = uncertain.front();
  undated_preview.metadata.capture_day.reset();
  assert(can_play_with_required_pairs(undated_preview, PhotoOrientation::Any));
  assert(!can_play_with_required_pairs(undated_preview, PhotoOrientation::Portrait));
  assert(parse_photo_search(response, 2, false, false).photos.size() == 2);
  const auto visible = parse_photo_search(R"([
    {"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","visibility":"archive"},
    {"id":"eb492926-9046-408b-be47-a959620753bb","visibility":"hidden"},
    {"id":"0406c468-dabf-4777-bb93-ac6fdac62857","visibility":"timeline"}
  ])", 3, false, false);
  assert(visible.photos.size() == 1);
  assert(std::string_view(visible.photos.front().id.data()) == "0406c468-dabf-4777-bb93-ac6fdac62857");
  assert(!parse_photo_search("[] invalid", 16, false, false).valid);
  assert(!parse_photo_search("{\"assets\":[]}", 16, true, false).valid);

  const auto march_first = parse_calendar_day("2024-03-01");
  const auto leap_day = parse_calendar_day("2024-02-29");
  assert(march_first && leap_day);
  assert(!parse_calendar_day("2023-02-29"));
  assert(!parse_calendar_day("2024-2-09"));
  assert(!parse_calendar_day("2024-02-29T00:00:00"));
  const CaptureDateRange march{march_first, march_first};
  const auto march_photos = parse_photo_search(response, 16, false, false, march).photos;
  assert(march_photos.size() == 4 && march_photos.front().id == primary.id);
  assert(parse_photo_search(response, 16, false, false, {{}, leap_day}).photos.size() == 1);
  CaptureDateSettings relative;
  relative.enabled = relative.relative = true;
  assert(!relative.resolve({}));
  assert(relative.resolve(leap_day)->from == parse_calendar_day("2023-02-28"));
  relative.years = false;
  const auto rolling = relative.resolve(parse_calendar_day("2024-03-31"));
  assert(rolling && rolling->from == leap_day && rolling->through == parse_calendar_day("2024-03-31"));

  using Api = ImmichSearchApi;
  const auto all = make_photo_search(4, {}, Api::Unknown);
  assert(all.path == "/search/random" && !all.paged && all.body == R"({"type":"IMAGE","visibility":"timeline","size":4})");
  assert(make_photo_search(12, {}, Api::Unknown, primary.metadata.capture_day).body ==
         R"({"type":"IMAGE","visibility":"timeline","size":12,"withExif":true,"takenAfter":"2024-02-29T00:00:00.000Z","takenBefore":"2024-03-02T23:59:59.999Z"})");
  assert(make_photo_search(4, {}, Api::Legacy, {}, 1, false, {march_first, {}}).body ==
         R"({"type":"IMAGE","visibility":"timeline","size":4,"takenAfter":"2024-02-29T00:00:00.000Z"})");
  assert(make_photo_search(4, {}, Api::Structured, {}, 1, false, {{}, leap_day}).body ==
         R"({"size":4,"filter":{"type":{"eq":"IMAGE"},"visibility":{"eq":"timeline"},"takenAt":{"lte":"2024-03-01T23:59:59.999Z"}}})");
  assert(make_photo_search(4, {}, Api::Structured, leap_day, 1, true, march).path.empty());
  const CaptureDateRange pairing_scope{leap_day, parse_calendar_day("2024-03-02")};
  const auto expanded = make_photo_search(12, {}, Api::Structured, march_first, 1, false, pairing_scope, 2);
  assert(expanded.dates == pairing_scope);
  const auto any_time = make_photo_search(12, {}, Api::Structured, march_first, 1, false, march,
                                          portrait_pairing_any_time);
  assert(any_time.dates == march);
  assert(any_time.body.find(R"("takenAt":)") != std::string::npos);
  const auto unfiltered_any_time = make_photo_search(12, {}, Api::Structured, march_first, 1, false, {},
                                                     portrait_pairing_any_time);
  assert(unfiltered_any_time.body.find("takenAt") == std::string::npos);
  assert(expanded.body.find(R"("takenAt":{"gte":"2024-02-28T00:00:00.000Z","lte":"2024-03-03T23:59:59.999Z"})") !=
         std::string::npos);
  assert(parse_photo_search(response, 16, false, false, expanded.dates).photos.size() == 5);
  assert(make_photo_search(4, {}, Api::Structured, leap_day, 1, true, march, 2).path.empty());

  assert(parse_search_api(R"({"major":2,"minor":5,"patch":6})") == Api::Legacy);
  assert(parse_search_api(R"({"major":3,"minor":1,"patch":9})") == Api::Legacy);
  assert(parse_search_api(R"({"major":3,"minor":2,"patch":0})") == Api::Structured);
  assert(parse_search_api(R"({"major":4,"minor":0,"patch":0})") == Api::Structured);
  assert(parse_search_api(R"({"major":"3","minor":2})") == Api::Unknown);
  assert(parse_search_api(R"({"major":3})") == Api::Unknown);

  const PhotoSource album{PhotoSourceMode::Album, "c48e2980-18ac-4d7d-876a-a636759a1aec"};
  const PhotoSource favorites{PhotoSourceMode::Favorites, {}};
  assert(make_photo_search(16, album, Api::Unknown).path.empty());
  assert(make_photo_search(16, favorites, Api::Unknown).path.empty());
  assert(make_photo_search(16, {PhotoSourceMode::Album, {}}, Api::Legacy).path.empty());
  const auto legacy = make_photo_search(16, album, Api::Legacy, {}, 7);
  assert(legacy.path == "/search/metadata" && legacy.paged);
  assert(legacy.body == R"({"type":"IMAGE","visibility":"timeline","size":16,"page":7,"albumIds":["c48e2980-18ac-4d7d-876a-a636759a1aec"]})");
  const auto modern = make_photo_search(16, album, Api::Structured);
  assert(modern.path == "/search/random" && !modern.paged);
  RejectedAlbumSearches rejected;
  assert(!rejected.remember(make_photo_search(16, favorites, Api::Structured), 400, 1));
  assert(!rejected.remember(modern, 503, 1));
  assert(!rejected.delayed(modern, 2));
  assert(rejected.remember(modern, 400, 10));
  const PhotoSource accessible{PhotoSourceMode::Album, "0406c468-dabf-4777-bb93-ac6fdac62857"};
  assert(!rejected.delayed(make_photo_search(16, accessible, Api::Structured), 11));
  assert(!rejected.delayed(legacy, 11));
  assert(rejected.remember(legacy, 400, 12) && rejected.delayed(legacy, 13));
  assert(rejected.delayed(modern, 30'000'009) && !rejected.delayed(modern, 30'000'010));
  assert(rejected.delayed(legacy, 30'000'010));
  rejected = {};
  assert(!rejected.delayed(legacy, 30'000'011));
  assert(modern.body == R"({"size":16,"filter":{"type":{"eq":"IMAGE"},"visibility":{"eq":"timeline"},"albumIds":{"any":["c48e2980-18ac-4d7d-876a-a636759a1aec"]}}})");
  assert(make_photo_search(4, album, Api::Legacy).body ==
         R"({"type":"IMAGE","visibility":"timeline","size":4,"page":1,"albumIds":["c48e2980-18ac-4d7d-876a-a636759a1aec"]})");
  assert(make_photo_search(12, album, Api::Legacy, primary.metadata.capture_day).body ==
         R"({"type":"IMAGE","visibility":"timeline","size":12,"page":1,"withExif":true,"albumIds":["c48e2980-18ac-4d7d-876a-a636759a1aec"],"takenAfter":"2024-02-29T00:00:00.000Z","takenBefore":"2024-03-02T23:59:59.999Z"})");
  assert(make_photo_search(12, album, Api::Structured, primary.metadata.capture_day).body ==
         R"({"size":12,"withExif":true,"filter":{"type":{"eq":"IMAGE"},"visibility":{"eq":"timeline"},"albumIds":{"any":["c48e2980-18ac-4d7d-876a-a636759a1aec"]},"takenAt":{"gte":"2024-02-29T00:00:00.000Z","lte":"2024-03-02T23:59:59.999Z"}}})");
  assert(make_photo_search(4, favorites, Api::Legacy).body == R"({"type":"IMAGE","visibility":"timeline","size":4,"isFavorite":true})");
  assert(make_photo_search(12, favorites, Api::Structured, primary.metadata.capture_day).body ==
         R"({"size":12,"withExif":true,"filter":{"type":{"eq":"IMAGE"},"visibility":{"eq":"timeline"},"isFavorite":{"eq":true},"takenAt":{"gte":"2024-02-29T00:00:00.000Z","lte":"2024-03-02T23:59:59.999Z"}}})");

  assert(make_photo_search(4, {}, Api::Legacy, {}, 1, true).body ==
         R"({"type":"IMAGE","visibility":"timeline","size":4,"withExif":true})");
  assert(make_photo_search(4, favorites, Api::Structured, {}, 1, true).body ==
         R"({"size":4,"withExif":true,"filter":{"type":{"eq":"IMAGE"},"visibility":{"eq":"timeline"},"isFavorite":{"eq":true}}})");

  const auto legacy_sync = make_offline_source_search(16, album, {}, Api::Legacy, 7, {});
  assert(legacy_sync.path == "/search/metadata" && legacy_sync.paged);
  assert(legacy_sync.body == R"({"page":7,"size":16,"withExif":true,"type":"IMAGE","visibility":"timeline","albumIds":["c48e2980-18ac-4d7d-876a-a636759a1aec"]})");
  const auto cursor_sync = make_offline_source_search(16, album, {}, Api::Structured, 7, "opaque\"cursor");
  assert(cursor_sync.path == "/search/metadata" && cursor_sync.paged);
  assert(cursor_sync.body == R"({"cursor":"opaque\"cursor","size":16,"withExif":true,"filter":{"type":{"eq":"IMAGE"},"visibility":{"eq":"timeline"},"albumIds":{"any":["c48e2980-18ac-4d7d-876a-a636759a1aec"]}}})");
  const auto structured_page = parse_photo_search(
      R"({"assets":{"items":[{"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","updatedAt":"2026-12-23T02:12:04Z"}],"nextCursor":"more"}})",
      16, true, false, {}, false, PhotoOrientation::Any, Api::Structured);
  assert(structured_page.valid && structured_page.next_cursor == "more" && structured_page.photos.size() == 1);

  // Sync must reject excess records before filtering and honor the first continuation field.
  const auto excess_page = parse_photo_search(
      R"({"assets":{"items":[{},{}],"nextCursor":null}})", 1, true, false, {}, false,
      PhotoOrientation::Any, Api::Structured);
  assert(!excess_page.valid);
  const auto malformed_first_cursor = parse_photo_search(
      R"({"assets":{"nextCursor":7,"items":[],"nextCursor":null}})", 16, true, false, {}, false,
      PhotoOrientation::Any, Api::Structured);
  assert(!malformed_first_cursor.valid);
  assert(structured_page.photos[0].preview_revision != 0);
  assert(!parse_photo_search(R"({"assets":{"items":[]}})", 16, true, false, {}, false,
                             PhotoOrientation::Any, Api::Structured).valid);
  assert(parse_photo_search(R"({"assets":{"items":[],"nextCursor":null}})", 16, true, false, {}, false,
                            PhotoOrientation::Any, Api::Structured).valid);
  assert(!parse_photo_search(R"({"assets":{"items":[],"nextPage":"wrong"}})", 16, true, false, {}, false,
                             PhotoOrientation::Any, Api::Legacy).valid);
  const auto classic_favorites = make_offline_source_search(4, favorites, {}, Api::Legacy, 2, {});
  assert(classic_favorites.body == R"({"page":2,"size":4,"withExif":true,"type":"IMAGE","visibility":"timeline","isFavorite":true})");
  assert(make_offline_source_search(4, {}, {}, Api::Structured, 1, {}).path == "/search/metadata");
  PhotoFilters composed;
  composed.criteria.inclusion_matching = "Match any enabled group";
  composed.criteria.albums_enabled = true;
  composed.criteria.tags_enabled = true;
  composed.criteria.album_ids = album.album_id;
  composed.criteria.tag_ids = "b3b33c60-36c5-41c5-83a5-276cf5d149db";
  const PhotoSource custom{PhotoSourceMode::Custom, {}};
  const auto union_search = make_offline_source_search(8, custom, composed, Api::Structured, 1, {});
  assert(union_search.body.find(R"("or":[{"albumIds":{"any":["c48e2980-18ac-4d7d-876a-a636759a1aec"]}},{"tagIds":{"any":["b3b33c60-36c5-41c5-83a5-276cf5d149db"]}}])") != std::string::npos);
  assert(make_offline_source_search(8, custom, composed, Api::Legacy, 1, {}).path.empty());
  auto flat_branches = offline_legacy_branches(composed);
  assert(flat_branches.size() == 2 && flat_branches[0].album_ids == album.album_id &&
         flat_branches[1].tag_ids == composed.criteria.tag_ids);
  composed.criteria.inclusion_matching = "Match all enabled groups";
  composed.criteria.album_ids += ",4d111e0c-f0e5-44a7-8cc9-c3456ff422ae";
  composed.criteria.favorites_enabled = true;
  composed.criteria.favorite_mode = "Favorites only";
  flat_branches = offline_legacy_branches(composed);
  assert(flat_branches.size() == 2 && flat_branches[0].album_ids == album.album_id &&
         flat_branches[1].album_ids == "4d111e0c-f0e5-44a7-8cc9-c3456ff422ae");
  assert(flat_branches[0].tag_ids == composed.criteria.tag_ids && flat_branches[1].tag_ids == composed.criteria.tag_ids);
  const auto flat_match = make_offline_source_search(8, custom, composed, Api::Legacy, 2, {}, {}, &flat_branches[1]);
  assert(flat_match.body.find(R"("page":2)") != std::string::npos &&
         flat_match.body.find(R"("isFavorite":true)") != std::string::npos &&
         flat_match.body.find(R"("tagIds":["b3b33c60-36c5-41c5-83a5-276cf5d149db"])") != std::string::npos &&
         flat_match.body.find(album.album_id) == std::string::npos);
  composed.criteria.excluded_tag_ids = "2ad732ad-daf1-44ba-932d-21cb08690744";
  assert(offline_legacy_branches(composed).empty());
  auto shared_scope_filters = composed;
  shared_scope_filters.criteria.shared_albums_only = true;
  const auto shared_scope = offline_source_selector(custom, shared_scope_filters);
  assert(!shared_scope.empty() && shared_scope != offline_source_selector(custom, composed));
  shared_scope_filters.criteria.albums_enabled = false;
  shared_scope_filters.criteria.album_ids.clear();
  assert(offline_source_selector(custom, shared_scope_filters) == shared_scope);
  shared_scope_filters.criteria.excluded_album_ids = album.album_id;
  assert(offline_source_selector(custom, shared_scope_filters) != shared_scope);
  const auto page = parse_photo_search(R"({"assets":{"items":[{"id":"c48e2980-18ac-4d7d-876a-a636759a1aec"}],"nextPage":"8"}})",
                                       16, true, false);
  assert(page.valid && page.photos.size() == 1 && page.next_page == 8 && page.has_next_page(7));
  const auto filtered_page = parse_photo_search(
      R"({"assets":{"items":[{"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","width":900,"height":700}],"nextPage":"8"}})",
      16, true, false, {}, false, PhotoOrientation::Portrait);
  assert(filtered_page.valid && filtered_page.photos.empty() && filtered_page.has_next_page(7));
  assert(!filtered_page.has_next_page(8) && !filtered_page.has_next_page(9));
  const auto last_page = parse_photo_search(R"({"assets":{"items":[],"nextPage":null}})", 16, true, false);
  assert(last_page.valid && last_page.photos.empty() && !last_page.has_next_page(8));
  const auto invalid_page = parse_photo_search(R"({"assets":{"items":null,"nextPage":"9"}})", 16, true, false);
  assert(!invalid_page.valid && !invalid_page.has_next_page(8));
  assert(!parse_photo_search(response, 16, true, false).valid);
  const auto favorite_results = parse_photo_search(R"([
    {"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","isFavorite":false},
    {"id":"eb492926-9046-408b-be47-a959620753bb","isFavorite":true},
    {"id":"0406c468-dabf-4777-bb93-ac6fdac62857"}])", 16, false, true);
  assert(favorite_results.valid && favorite_results.photos.size() == 1);
  assert(std::string_view(favorite_results.photos[0].id.data()) == "eb492926-9046-408b-be47-a959620753bb");
  const auto not_favorites = parse_photo_search(R"([
    {"id":"c48e2980-18ac-4d7d-876a-a636759a1aec","isFavorite":false},
    {"id":"eb492926-9046-408b-be47-a959620753bb","isFavorite":true},
    {"id":"0406c468-dabf-4777-bb93-ac6fdac62857"}])", 16, false, false, {}, true);
  assert(not_favorites.valid && not_favorites.photos.size() == 1 && not_favorites.photos[0].id == photos[0].id);

  const auto shared_ids = parse_shared_album_ids(R"([
    {"id":"11111111-1111-4111-8111-111111111111","shared":false},
    {"id":"invalid"},
    {"id":"22222222-2222-4222-8222-222222222222"}])");
  assert(shared_ids == "11111111-1111-4111-8111-111111111111,22222222-2222-4222-8222-222222222222");
  assert(parse_shared_album_ids("[]") == "");
  assert(!parse_shared_album_ids("{}"));
  assert(!parse_shared_album_ids("[{"));
  assert(!parse_shared_album_ids("[]garbage"));

  PhotoFilters filters;
  auto &criteria = filters.criteria;
  criteria.albums_enabled = true;
  assert(photo_filter_status(filters, Api::Structured) == PhotoFilterStatus::Incomplete);
  criteria.album_ids = album.album_id + ",0406c468-dabf-4777-bb93-ac6fdac62857";
  criteria.people_enabled = true;
  criteria.person_ids = "eb492926-9046-408b-be47-a959620753bb";
  criteria.tags_enabled = true;
  criteria.excluded_tag_ids = "4aa2c696-c8d4-46c2-8dc2-3eda9087fb32";
  criteria.favorites_enabled = true;
  criteria.favorite_mode = "Exclude favorites";
  criteria.rating_enabled = true;
  criteria.minimum_rating = 4;
  criteria.location_enabled = true;
  criteria.city = "Ville \"Nouvelle\"";
  filters.album_order = "Album list order";
  assert(photo_filter_status(filters, Api::Legacy) == PhotoFilterStatus::Unsupported);
  assert(photo_filter_status(filters, Api::Unknown) == PhotoFilterStatus::Unsupported);
  assert(make_filtered_photo_search(16, filters, {}, Api::Legacy, {}, 1, false, {}, 0).path.empty());
  uint8_t group_index = 0;
  int album_index = 0;
  const auto first = next_photo_filter_branch(filters, Api::Structured, group_index, album_index);
  const auto second = next_photo_filter_branch(filters, Api::Structured, group_index, album_index);
  assert(first.album_ids == album.album_id && second.album_ids == "0406c468-dabf-4777-bb93-ac6fdac62857");
  const auto filtered = make_filtered_photo_search(16, filters, first, Api::Structured, {}, 1, false, march, 0);
  assert(filtered.path == "/search/random" && !filtered.paged && filtered.dates == march);
  assert(rejected.remember(filtered, 400, 1) && rejected.delayed(filtered, 2));
  const auto alternate = make_filtered_photo_search(16, filters, second, Api::Structured, {}, 1, false, march, 0);
  assert(!rejected.delayed(alternate, 2));
  assert(rejected.remember(alternate, 400, 3));
  assert(rejected.delayed(filtered, 4) && rejected.delayed(alternate, 5));
  assert(!rejected.delayed(filtered, 30'000'001) && rejected.delayed(alternate, 30'000'001));
  for (const auto value : {
           R"("albumIds":{"any":["c48e2980-18ac-4d7d-876a-a636759a1aec"]})",
           R"("personIds":{"any":["eb492926-9046-408b-be47-a959620753bb"]})",
           R"("tagIds":{"none":["4aa2c696-c8d4-46c2-8dc2-3eda9087fb32"]})",
           R"("isFavorite":{"eq":false})", R"("rating":{"gte":4})", R"("city":{"eq":"Ville \"Nouvelle\""})",
       }) {
    assert(filtered.body.find(value) != std::string::npos);
    const auto companion = make_filtered_photo_search(16, filters, first, Api::Structured, march_first, 1, true, march, 2);
    assert(companion.dates == march && companion.body.find(value) != std::string::npos);
    assert(companion.body.find(R"("withExif":true)") != std::string::npos);
  }
  assert(filtered.body.find("withExif") == std::string::npos);
  criteria.rating_enabled = criteria.tags_enabled = false;
  criteria.inclusion_matching = "Match any enabled group";
  const auto album_branch = next_photo_filter_branch(filters, Api::Legacy, group_index, album_index);
  const auto person_branch = next_photo_filter_branch(filters, Api::Legacy, group_index, album_index);
  assert(album_branch.group == "Album" && album_branch.person_ids.empty());
  assert(person_branch.group == "Person" && person_branch.album_ids.empty());
  const auto flat = make_filtered_photo_search(8, filters, album_branch, Api::Legacy, {}, 7, false, {}, 0);
  assert(flat.path == "/search/metadata" && flat.paged && flat.body.find(R"("page":7)") != std::string::npos);
  assert(flat.body.find(R"("isFavorite":false)") != std::string::npos);
  assert(flat.body.find("tagIds") == std::string::npos && flat.body.find("rating") == std::string::npos);
}
