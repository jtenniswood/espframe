#include "immich_http.h"
#include "offline_album_sync.h"

#include "esp_crt_bundle.h"
#include "esp_timer.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <deque>
#include <filesystem>
#include <vector>

using espframe::native::ImmichHttp;

namespace {

constexpr auto base = "https://photos.example.test/immich/api";
constexpr auto preview_path = "/assets/photo/thumbnail?size=preview";
constexpr auto search_path = "/search/random";
constexpr auto api_key = "test-key";
constexpr auto query = "{\"size\":2}";
std::string_view expected_base = base;
const char *expected_api_key = api_key;

enum class Fault {
  None, Open, Headers, Truncated, Cancel, Expire, SlowHeaders, SlowBody, StalledBody,
  CancelDuringHeaders, CancelDuringBody, CancelAtEnd
};

struct Response {
  std::string body;
  bool persistent{true};
  bool chunked{};
  int status{200};
  Fault fault{Fault::None};
};

struct Request {
  unsigned socket;
  esp_http_client_method_t method;
  std::string url;
  std::string body;
  int open_timeout_ms;
};

std::atomic<bool> cancelled;
std::deque<Response> responses;
std::vector<Request> requests;
unsigned sockets{};
int64_t now_us{1'000'000};

}  // namespace

struct esp_http_client {
  unsigned socket{};
  esp_http_client_method_t method{};
  std::string url;
  Response response;
  size_t position{};
  int write_length{};
  int timeout_ms{};
  unsigned waits{};
  bool drained{true};
  std::string api_key;
};

esp_err_t esp_crt_bundle_attach(void *) { return ESP_OK; }
int64_t esp_timer_get_time() { return now_us; }

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config) {
  assert(std::string_view(config->url).starts_with(expected_base));
  assert(config->disable_auto_redirect && config->crt_bundle_attach == esp_crt_bundle_attach);
  return new esp_http_client;
}

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client) {
  delete client;
  return ESP_OK;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *name, const char *value) {
  if (std::string_view(name) == "x-api-key")
    client->api_key = value;
  else
    assert(std::string_view(name) == "Content-Type" && std::string_view(value) == "application/json");
  return ESP_OK;
}

esp_err_t esp_http_client_set_url(esp_http_client_handle_t client, const char *url) {
  assert(std::string_view(url).starts_with(expected_base));
  client->url = url;
  return ESP_OK;
}

esp_err_t esp_http_client_set_method(esp_http_client_handle_t client, esp_http_client_method_t method) {
  client->method = method;
  return ESP_OK;
}

esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t client, int timeout) {
  assert(timeout > 0 && timeout <= 3000);
  client->timeout_ms = timeout;
  return ESP_OK;
}

esp_err_t esp_http_client_open(esp_http_client_handle_t client, int length) {
  assert(client->drained && !responses.empty());
  assert(client->api_key == expected_api_key);
  client->response = std::move(responses.front());
  responses.pop_front();
  client->position = 0;
  client->waits = 0;
  client->drained = false;
  client->write_length = length;
  if (client->socket == 0)
    client->socket = ++sockets;
  requests.push_back({client->socket, client->method, client->url, {}, client->timeout_ms});
  assert((length > 0) == (client->method == HTTP_METHOD_POST));
  return client->response.fault == Fault::Open ? ESP_FAIL : ESP_OK;
}

int esp_http_client_write(esp_http_client_handle_t client, const char *body, int length) {
  assert(client->write_length == length && requests.back().body.empty());
  assert(client->timeout_ms == requests.back().open_timeout_ms);
  requests.back().body.assign(body, length);
  return length;
}

int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client) {
  assert(client->timeout_ms <= 250);
  const auto &response = client->response;
  if (response.fault == Fault::Expire) {
    now_us += 2'000'000;
    return ESP_FAIL;
  }
  if (response.fault == Fault::Headers)
    return ESP_FAIL;
  if ((response.fault == Fault::SlowHeaders && client->waits < 3) || response.fault == Fault::CancelDuringHeaders) {
    ++client->waits;
    cancelled = response.fault == Fault::CancelDuringHeaders;
    now_us += client->timeout_ms * 1000;
    return -ESP_ERR_HTTP_EAGAIN;
  }
  return response.chunked ? 0 : response.body.size() + (response.fault == Fault::Truncated ? 1 : 0);
}

int esp_http_client_get_status_code(esp_http_client_handle_t client) { return client->response.status; }

int esp_http_client_read(esp_http_client_handle_t client, char *target, int limit) {
  assert(client->timeout_ms <= 250);
  const auto &response = client->response;
  const bool cancelled_body = response.fault == Fault::CancelDuringBody && client->position != 0;
  if (response.fault == Fault::StalledBody || cancelled_body ||
      (response.fault == Fault::SlowBody && client->position != 0 && client->waits == 0)) {
    ++client->waits;
    cancelled = cancelled_body;
    now_us += client->timeout_ms * 1000;
    return -ESP_ERR_HTTP_EAGAIN;
  }
  const auto count = std::min({response.body.size() - client->position, static_cast<size_t>(limit), size_t{3}});
  std::memcpy(target, response.body.data() + client->position, count);
  client->position += count;
  client->drained = count == 0 || (!response.chunked && response.fault != Fault::Truncated &&
                                  client->position == response.body.size());
  if (response.fault == Fault::Cancel || (response.fault == Fault::CancelAtEnd && client->drained))
    cancelled = true;
  return static_cast<int>(count);
}

bool esp_http_client_is_complete_data_received(esp_http_client_handle_t client) {
  assert(client->drained);
  return client->response.fault != Fault::Truncated;
}

bool esp_http_client_is_persistent_connection(esp_http_client_handle_t client) {
  assert(client->drained);
  return client->response.persistent;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t client) {
  client->socket = 0;
  return ESP_OK;
}

esp_err_t esp_http_client_clear_response_buffer(esp_http_client_handle_t client) {
  assert(client->socket == 0);
  client->drained = true;
  return ESP_OK;
}

int main(int argc, char **argv) {
  ImmichHttp client{cancelled};
  std::array<uint8_t, 5> output{};
  size_t received = 0;
  auto read = [&](std::string_view path = preview_path, std::string_view body = "", int64_t deadline = 0) {
    return client.read(std::string(expected_base) + std::string(path), expected_api_key, body, output, received,
                       deadline);
  };
  auto text = [&] { return std::string_view(reinterpret_cast<const char *>(output.data()), received); };

  // Both response formats can fill the caller's limit exactly and keep the
  // same connection. Switching methods must send only the search POST body.
  responses = {{"photo"}, {"query", true, true}, {"next"}};
  assert(read() == 200 && text() == "photo");
  assert(read(search_path, query) == 200 && text() == "query");
  assert(read() == 200 && text() == "next");
  assert(sockets == 1 && requests.size() == 3);
  assert(requests[0].open_timeout_ms == 3000);
  assert(requests[1].url.ends_with(search_path) && requests[1].body == query && requests[2].body.empty());

  responses = {{"", true, false, 200, Fault::Headers}, {"new"}};
  assert(read(search_path, query) == 200 && text() == "new");
  assert(sockets == 2 && requests.size() == 5);
  assert(requests[3].socket == 1 && requests[4].socket == 2 && requests[4].body == query);
  responses = {{"", true, false, 200, Fault::Open}, {"close", false}};
  assert(read() == 200 && text() == "close" && sockets == 3);

  // A semantic error, size limit, or incomplete body closes the stream.
  // A subsequent request never consumes leftover bytes from that response.
  responses = {{"warm"}, {"denied", true, false, 401}, {"bigger"}, {"bigger", true, true},
               {"cut", true, false, 200, Fault::Truncated}, {"ready"}};
  assert(read() == 200 && sockets == 4);
  assert(read() == 401 && received == 0 && sockets == 4);
  assert(read() == 413 && received == 0 && sockets == 5);
  assert(read() == 413 && received == 0 && sockets == 6);
  assert(read() == 0 && received == 0 && sockets == 7);
  assert(read() == 200 && text() == "ready" && sockets == 8);

  responses = {{"break", true, true, 200, Fault::Cancel}};
  assert(read() == 0 && received == 0 && sockets == 8);
  assert(read() == 0 && received == 0 && sockets == 8);
  cancelled = false;
  responses = {{"again"}, {"", true, false, 200, Fault::Expire}};
  assert(read() == 200 && sockets == 9);
  assert(read(preview_path, "", now_us + 400'000) == 0 && received == 0 && sockets == 9);
  assert(requests.back().open_timeout_ms == 400);

  responses = {{"warm"}, {"", true, false, 200, Fault::Headers}, {"", true, false, 200, Fault::Headers}, {"last"}};
  assert(read() == 200 && sockets == 10);
  assert(read() == 0 && received == 0 && sockets == 11 && responses.size() == 1);
  assert(read() == 200 && text() == "last" && sockets == 12);
  client.disconnect();
  responses = {{"fresh"}};
  assert(read() == 200 && sockets == 13 && responses.empty());

  // A short stall keeps the active request and bytes already received.
  responses = {{"heads", true, false, 200, Fault::SlowHeaders}, {"bytes", true, true, 200, Fault::SlowBody}};
  const auto before_slow = requests.size();
  const auto slow_started = now_us;
  assert(read(search_path, query) == 200 && text() == "heads");
  assert(read() == 200 && text() == "bytes");
  assert(sockets == 13 && requests.size() == before_slow + 2);
  assert(now_us - slow_started == 1'000'000);

  // The short optional budget still expires without a new request.
  responses = {{"stuck", true, false, 200, Fault::StalledBody}, {"next"}};
  const auto deadline = now_us + 2'300'000;
  assert(read(preview_path, "", deadline) == 0 && received == 0 && now_us == deadline);
  assert(requests.back().open_timeout_ms == 1000);
  assert(responses.size() == 1 && read() == 200 && text() == "next" && sockets == 14);

  // A receive timeout returns to the loader after one wait if the owner
  // has cancelled, even when some bytes of the obsolete body were copied.
  auto wait_started = now_us;
  responses = {{"halt", true, false, 200, Fault::CancelDuringHeaders}, {"after"}};
  assert(read() == 0 && received == 0 && cancelled && responses.size() == 1);
  assert(now_us - wait_started == 250'000);
  cancelled = false;
  assert(read() == 200 && text() == "after" && sockets == 15);
  wait_started = now_us;
  responses = {{"halt", true, false, 200, Fault::CancelDuringBody}, {"after"}};
  assert(read() == 0 && received == 0 && cancelled && responses.size() == 1);
  assert(now_us - wait_started == 250'000);
  cancelled = false;
  assert(read() == 200 && text() == "after" && sockets == 16);

  // Cancellation can race with a fully received fixed-length preview.
  // Return its bytes so the loader can keep them for a later swipe.
  responses = {{"whole", true, false, 200, Fault::CancelAtEnd}, {"after"}};
  assert(read() == 200 && text() == "whole" && cancelled);
  assert(read() == 0 && received == 0 && responses.size() == 1);
  cancelled = false;
  assert(read() == 200 && text() == "after" && sockets == 16);

  wait_started = now_us;
  responses = {{"stuck", true, false, 200, Fault::StalledBody}, {"next"}};
  assert(read() == 0 && received == 0 && now_us - wait_started == 12'000'000);
  assert(read() == 200 && text() == "next" && sockets == 17);

  client.reset();
  expected_base = "https://other-photos.test/api";
  expected_api_key = "replacement-key";
  responses = {{"new"}};
  assert(read() == 200 && text() == "new" && sockets == 18);

  std::array<uint8_t, 2> scratch{};
  std::string streamed;
  const auto stream = [&](size_t limit) {
    streamed.clear();
    return client.stream(std::string(expected_base) + preview_path, expected_api_key, scratch, limit,
                         {&streamed, [](void *context, std::span<const uint8_t> bytes) {
                           assert(bytes.size() <= 2);
                           static_cast<std::string *>(context)->append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
                           return true;
                         }}, received);
  };
  responses = {{"preview", true, true}, {"oversized", true, true}, {"success"}};
  assert(stream(7) == 200 && received == 7 && streamed == "preview");
  assert(stream(7) == 413 && received == 0 && streamed == "oversiz");
  assert(stream(7) == 200 && received == 7 && streamed == "success");

  ImmichHttp auth_client{cancelled, "x-api-key", true};
  std::array<uint8_t, 1024> auth_body{};
  const std::string denied = R"({"message":"Invalid API key","statusCode":401})";
  const auto auth_request = [&] {
    return auth_client.read(std::string(expected_base) + search_path, expected_api_key, query, auth_body, received);
  };
  responses = {{denied, true, true, 401}, {"<html>Sign in</html>", true, false, 401},
               {denied, true, false, 403}, {denied + std::string(512, ' '), true, true, 401},
               {denied, true, false, 401, Fault::StalledBody}, {"[]"}};
  assert(auth_request() == 401 && received == 0 && auth_client.key_revoked());
  assert(auth_request() == 401 && received == 0 && !auth_client.key_revoked());
  assert(auth_request() == 403 && received == 0 && !auth_client.key_revoked());
  assert(auth_request() == 401 && received == 0 && !auth_client.key_revoked());
  wait_started = now_us;
  assert(auth_request() == 401 && received == 0 && !auth_client.key_revoked() && now_us - wait_started == 500'000);
  assert(auth_request() == 200 && received == 2 && !auth_client.key_revoked());
  responses = {{denied, true, false, 401}};
  assert(auth_client.stream(std::string(expected_base) + preview_path, expected_api_key, auth_body, 64,
                            {nullptr, [](void *, std::span<const uint8_t>) { assert(false); return false; }},
                            received) == 401);
  assert(received == 0 && auth_client.key_revoked() && responses.empty());

  // Exercise the real transport and persistent files together with a
  // two-page Immich catalogue. An incomplete refresh leaves it playable.
  using namespace espframe::native;
  namespace fs = std::filesystem;
  const auto directory = fs::temp_directory_path() / ("espframe-sync-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(fs::create_directory(directory));
  OfflineCatalog catalog{directory.string()};
  OfflinePreviewFiles files{directory.string()};
  std::vector<OfflinePhoto> appended;
  const OfflineSyncObserver observer{
      &appended,
      [](void *context) { static_cast<std::vector<OfflinePhoto> *>(context)->clear(); },
      [](void *context, const OfflinePhoto &photo) { static_cast<std::vector<OfflinePhoto> *>(context)->push_back(photo); },
  };
  OfflineAlbumSync sync{catalog, files, cancelled, observer};
  const OfflineScope scope{1};
  catalog.open(scope);
  const PhotoSource album{PhotoSourceMode::Album, "c48e2980-18ac-4d7d-876a-a636759a1aec"};
  const auto start = [&](uint64_t limit = 64) {
    return sync.start(scope, album, std::string{expected_base}, expected_api_key, limit);
  };
  std::array<uint8_t, 1024> work{};
  const auto run = [&] {
    for (int i = 0; i < 16; ++i) {
      const auto result = sync.step(work);
      if (result != OfflineAlbumSync::Result::Progress)
        return result;
    }
    assert(false && "Sync should have completed or failed");
    return OfflineAlbumSync::Result::Retry;
  };
  const std::string version = R"({"major":3,"minor":2})";
  const std::string first = R"({"assets":{"items":[{"id":"03a5276c-f5d1-49db-b3b3-3c6036c5b1c5","updatedAt":"2026-12-23T04:15:00Z"}],"nextCursor":"second"}})";
  const std::string second = R"({"assets":{"items":[{"id":"b3b33c60-36c5-41c5-83a5-276cf5d149db","updatedAt":"2026-12-23T04:15:00Z"}],"nextCursor":null}})";
  const std::string image = "\xFF\xD8" "image" "\xFF\xD9";
  responses = {{version}, {R"({"total":2})"}, {first}, {image}, {second}, {image, true, true}};
  assert(start());
  assert(sync.step(work) == OfflineAlbumSync::Result::Progress);
  assert(sync.step(work) == OfflineAlbumSync::Result::Progress);
  assert(requests.back().url.ends_with("/search/statistics") && requests.back().body.find(album.album_id) != std::string::npos);
  assert(requests.back().body.find(R"("size")") == std::string::npos &&
         requests.back().body.find(R"("withExif")") == std::string::npos);
  assert(sync.estimate().photos == 2 && sync.estimate().download_bytes == 0);
  assert(sync.step(work) == OfflineAlbumSync::Result::Progress);
  assert(sync.step(work) == OfflineAlbumSync::Result::Progress);
  assert(sync.estimate().photos == 2 && sync.estimate().download_bytes == 2 * image.size());
  assert(run() == OfflineAlbumSync::Result::Complete && responses.empty());
  assert(sync.photos() == 2 && sync.downloaded() == 2 && sync.bytes() == 2 * image.size());
  assert(catalog.count() == 2 && files.read(*catalog.photo(0), work) == image.size());
  assert(requests[requests.size() - 2].body.find(R"("cursor":"second")") != std::string::npos);

  // A later page can overflow even after earlier pages fit. Restart the
  // replacement at a smaller batch size and reuse the prior previews.
  const auto adaptive_request = requests.size();
  responses = {{version}, {first}, {"oversized page", true, false, 413}, {first}, {second}};
  assert(start() && run() == OfflineAlbumSync::Result::Complete && responses.empty());
  assert(appended.size() == 2 && catalog.count() == 2 && sync.downloaded() == 0);
  assert(requests[adaptive_request + 1].body.find(R"("size":16)") != std::string::npos);
  assert(requests[adaptive_request + 2].body.find(R"("cursor":"second")") != std::string::npos);
  assert(requests[adaptive_request + 3].body.find(R"("size":4)") != std::string::npos);
  assert(requests[adaptive_request + 3].body.find(R"("cursor")") == std::string::npos);
  assert(requests[adaptive_request + 4].body.find(R"("cursor":"second")") != std::string::npos);

  const auto damaged = *catalog.photo(0);
  assert(files.discard(damaged));
  responses = {{image, true, false, 200, Fault::CancelDuringBody}};
  const auto repair = [&] { return sync.repair(damaged, expected_base, expected_api_key, work, work.size()); };
  assert(repair() == OfflineAlbumSync::Result::Paused && cancelled && responses.empty());
  cancelled = false;
  assert(files.size(damaged) == 0 && files.read(*catalog.photo(1), work) == image.size());
  responses = {{image + "changed"}};
  assert(repair() == OfflineAlbumSync::Result::Limited && responses.empty() && files.size(damaged) == 0);
  responses = {{image, true, true}};
  assert(repair() == OfflineAlbumSync::Result::Complete && responses.empty());
  assert(catalog.count() == 2 && files.read(damaged, work) == image.size());
  assert(catalog.photo(0)->revision == damaged.revision);

  responses = {{version}, {first}, {"busy", true, false, 503}};
  assert(start() && run() == OfflineAlbumSync::Result::Retry && responses.empty());
  catalog.open(scope);
  assert(catalog.count() == 2 && files.read(*catalog.photo(1), work) == image.size());

  responses = {{version}, {first}, {"denied", true, false, 403}};
  assert(start() && run() == OfflineAlbumSync::Result::Unauthorized && responses.empty());
  catalog.open(scope);
  assert(catalog.count() == 2 && files.read(*catalog.photo(0), work) == image.size());

  responses = {{version}, {first}, {denied, true, false, 401}};
  assert(start() && run() == OfflineAlbumSync::Result::KeyRevoked && responses.empty());
  catalog.open(scope);
  assert(catalog.count() == 2 && files.read(*catalog.photo(0), work) == image.size());

  // The album was edited. Reuse the unchanged image without another GET.
  responses = {{version}, {second}};
  assert(start() && run() == OfflineAlbumSync::Result::Complete && responses.empty());
  assert(catalog.count() == 1 && sync.downloaded() == 0);
  assert(std::string_view{catalog.photo(0)->id.data()}.starts_with("b3b3"));
  assert(appended.size() == 1 && appended[0].id == catalog.photo(0)->id &&
         appended[0].revision == catalog.photo(0)->revision);

  responses = {{version}, {first}};
  assert(start(3) && run() == OfflineAlbumSync::Result::Retry && responses.empty());
  assert(catalog.count() == 1 && files.read(*catalog.photo(0), work) == image.size());

  responses = {{version}, {R"({"assets":{"items":[],"nextCursor":null}})"}};
  assert(start() && run() == OfflineAlbumSync::Result::Complete && responses.empty());
  assert(catalog.count() == 0);
  const OfflineScope library_scope{2};
  const PhotoSource library{};
  const std::string library_page = R"({"assets":{"items":[
    {"id":"d8027d2e-1a0e-4160-aab3-23639936e3bb","updatedAt":"2026-12-23T04:15:00Z"},
    {"id":"0f568020-e62d-4701-a1a7-1277d72812dd","updatedAt":"2026-12-23T04:15:00Z"},
    {"id":"7378510c-9164-458e-a2ed-44051e60bb07","updatedAt":"2026-12-23T04:15:00Z"}],"nextCursor":null}})";
  responses = {{version}, {library_page}, {image}, {image}};
  assert(sync.start(library_scope, library, std::string{expected_base}, expected_api_key, 2 * image.size()));
  assert(run() == OfflineAlbumSync::Result::Limited && catalog.limited() && catalog.count() == 2);
  assert(responses.empty());
  catalog.open(library_scope);
  assert(catalog.limited());
  const auto retained_photo = *catalog.photo(0);
  const auto retained = retained_photo.id;
  const auto rotated_out = catalog.photo(1)->id;
  const std::string random = R"([
    {"id":"8ca0c462-173c-4e99-aaf5-62160f630aeb","updatedAt":"2026-12-23T07:00:00Z"}
  ])";
  const auto matched = [](const AssetId &id) { return "{\"id\":\"" + std::string(id.data()) + "\"}"; };
  const auto metadata = [](std::string items) {
    return "{\"assets\":{\"items\":[" + items + "],\"nextCursor\":null}}";
  };
  const auto start_library = [&](CaptureDateRange dates = {}) {
    return sync.start(library_scope, library, std::string{expected_base}, expected_api_key, 2 * image.size(), {}, dates);
  };
  const auto queue_empty_rotation = [&](const std::string &server_version = {}) {
    responses = {{server_version.empty() ? version : server_version}};
    for (unsigned i = 0; i < 8; ++i)
      responses.push_back({"[]"});
  };
  responses = {{version}, {random}, {image}, {metadata(matched(rotated_out) + ',' + matched(retained))}};
  assert(start_library());
  assert(run() == OfflineAlbumSync::Result::Limited && responses.empty());
  assert(catalog.count() == 2 && catalog.photo(1)->id == retained);
  assert(requests[requests.size() - 3].url.ends_with("/search/random"));
  assert(requests.back().url.ends_with("/search/metadata"));
  assert(requests.back().body == R"({"size":3,"filter":{"type":{"eq":"IMAGE"},"visibility":{"eq":"timeline"},"or":[{"id":{"eq":")" +
                                 std::string(retained.data()) + R"("}},{"id":{"eq":")" + rotated_out.data() + R"("}}]}})");
  const auto added_photo = *catalog.photo(0);
  const auto added = added_photo.id;

  queue_empty_rotation();
  responses.push_back({"response too large", true, false, 413});
  responses.push_back({metadata(matched(added))});
  responses.push_back({metadata(matched(retained))});
  assert(start_library() && run() == OfflineAlbumSync::Result::Limited && responses.empty());
  assert(catalog.count() == 2 && catalog.photo(0)->id == added && catalog.photo(1)->id == retained);

  // Incomplete and unrelated results cannot establish that a photo was removed.
  for (const auto &invalid : {std::string{R"({"assets":{"items":[],"nextCursor":"another-page"}})"},
                              std::string{R"({"assets":{"items":[{}],"nextCursor":null}})"},
                              metadata(matched(rotated_out))}) {
    queue_empty_rotation();
    responses.push_back({invalid});
    assert(start_library() && run() == OfflineAlbumSync::Result::Retry && responses.empty());
    assert(catalog.count() == 2 && catalog.photo(1)->id == retained);
  }

  // Flat Immich versions check one ID at a time. Deletions are applied even
  // when the random search yields no previews to add.
  const std::string flat_version = R"({"major":3,"minor":1})";
  queue_empty_rotation(flat_version);
  responses.push_back({"{\"assets\":{\"items\":[" + matched(added) + "],\"nextPage\":null}}"});
  responses.push_back({R"({"assets":{"items":[],"nextPage":null}})"});
  assert(start_library() && run() == OfflineAlbumSync::Result::Limited && responses.empty());
  assert(catalog.count() == 1 && catalog.photo(0)->id == added && sync.downloaded() == 0);
  assert(requests.back().body == R"({"size":2,"page":1,"type":"IMAGE","visibility":"timeline","id":")" +
                                 std::string(retained.data()) + R"("})");

  // An edited capture date can exclude even the final preview. Require the
  // server metadata for the active date filter rather than the cached date.
  queue_empty_rotation();
  const auto outside_window = "{\"id\":\"" + std::string(added.data()) + R"(","localDateTime":"2026-12-20T10:00:00Z"})";
  responses.push_back({metadata(outside_window)});
  const CaptureDateRange dates{.from = parse_calendar_day("2026-12-23"), .through = {}};
  assert(sync.start(library_scope, library, std::string{expected_base}, expected_api_key, image.size(), {}, dates));
  assert(run() == OfflineAlbumSync::Result::Limited && responses.empty() && catalog.count() == 0);
  assert(requests.back().body.find(R"("withExif":true)") != std::string::npos);

  // A preview outside the current catalogue can still be on disk. It
  // should rotate back into the selection without another preview request.
  assert(catalog.begin(library_scope) && catalog.append(added_photo) && catalog.append(retained_photo));
  assert(catalog.publish(5, true));
  const auto previous_random = R"([{"id":")" + std::string(rotated_out.data()) +
                               R"(","updatedAt":"2026-12-23T04:15:00Z"}])";
  responses = {{version}, {previous_random}, {metadata(matched(added) + ',' + matched(retained))}};
  assert(start_library() && run() == OfflineAlbumSync::Result::Limited && responses.empty());
  assert(catalog.count() == 2 && catalog.photo(0)->id == rotated_out && catalog.photo(1)->id == added);
  assert(sync.downloaded() == 0 && files.read(*catalog.photo(0), work) == image.size());

  // A short random result cannot shrink a large cache by the entire planned
  // replacement batch. The next snapshot retains every photo it still fits.
  const auto roll_directory = directory / "rolling-capacity";
  assert(fs::create_directory(roll_directory));
  OfflineCatalog roll_catalog{roll_directory.string()};
  OfflinePreviewFiles roll_files{roll_directory.string()};
  OfflineAlbumSync roll_sync{roll_catalog, roll_files, cancelled, observer};
  roll_catalog.open(library_scope);
  assert(roll_catalog.begin(library_scope));
  constexpr uint32_t original = 40;
  for (uint32_t i = 0; i < original; ++i) {
    OfflinePhoto photo{.revision = 1, .bytes = static_cast<uint32_t>(image.size())};
    std::snprintf(photo.id.data(), photo.id.size(), "51000000-0000-4000-a000-%012x", i);
    assert(roll_files.begin(photo) &&
           roll_files.write({reinterpret_cast<const uint8_t *>(image.data()), image.size()}) &&
           roll_files.finish() == image.size() && roll_catalog.append(photo));
  }
  assert(roll_catalog.publish(5, true));
  const auto first_old = roll_catalog.photo(0)->id;
  const auto penultimate = roll_catalog.photo(original - 2)->id;
  const auto membership_pages = [&](std::optional<AssetId> replacement = {}, std::optional<AssetId> removed = {}) {
    for (uint32_t begin = 0; begin < roll_catalog.count(); begin += photo_search_batch) {
      std::string items;
      for (uint32_t i = begin; i < std::min<uint32_t>(begin + photo_search_batch, roll_catalog.count()); ++i) {
        const auto id = roll_catalog.photo(i)->id;
        if (id == replacement || id == removed)
          continue;
        if (!items.empty())
          items += ',';
        items += matched(id);
      }
      responses.push_back({metadata(std::move(items))});
    }
  };
  const auto roll = [&](uint64_t writable = OfflineCatalog::max_preview_bytes) {
    assert(roll_sync.start(library_scope, library, std::string{expected_base}, expected_api_key, original * image.size()));
    for (unsigned i = 0; i < 24; ++i) {
      const auto result = roll_sync.step(work, 6, writable);
      if (result != OfflineAlbumSync::Result::Progress)
        return result;
    }
    assert(false && "Rolling refresh should have completed or failed");
    return OfflineAlbumSync::Result::Retry;
  };
  responses = {{version}, {random}};
  assert(roll(OfflineCatalog::snapshot_bytes(original) - 1) == OfflineAlbumSync::Result::Retry && responses.empty());
  assert(roll_catalog.completed_minute() == 5 && roll_catalog.count() == original);
  const auto with_oversize = R"([{"id":"68d31d45-2e51-44ca-8eb8-693cd8765eda"},)" +
                           random.substr(1);
  responses = {{version}, {with_oversize}, {image + std::string(64, 'x')}, {image}};
  for (unsigned i = 0; i < 7; ++i)
    responses.push_back({"[]"});
  membership_pages();
  assert(roll() == OfflineAlbumSync::Result::Limited && responses.empty());
  assert(roll_catalog.completed_minute() == 6 && roll_catalog.count() == original);
  assert(roll_sync.downloaded() == 1 && roll_sync.skipped() == 1);
  assert(roll_catalog.photo(1)->id == first_old && roll_catalog.photo(original - 1)->id == penultimate);
  assert(appended.size() == roll_catalog.count());
  for (uint32_t i = 0; i < roll_catalog.count(); ++i)
    assert(appended[i].id == roll_catalog.photo(i)->id && appended[i].revision == roll_catalog.photo(i)->revision);

  const auto updated = "[{\"id\":\"" + std::string(first_old.data()) +
                       R"(","updatedAt":"2026-12-25T07:00:00Z"}])";
  responses = {{version}, {updated}, {image}};
  for (unsigned i = 0; i < 7; ++i)
    responses.push_back({"[]"});
  membership_pages(first_old);
  assert(roll() == OfflineAlbumSync::Result::Limited && responses.empty());
  assert(roll_catalog.count() == original && roll_catalog.photo(0)->id == first_old);
  for (uint32_t i = 1; i < original; ++i)
    assert(roll_catalog.photo(i)->id != first_old);
  queue_empty_rotation();
  membership_pages({}, first_old);
  responses.pop_back();
  responses.back() = {"unavailable", true, false, 503};
  assert(roll() == OfflineAlbumSync::Result::Retry && responses.empty());
  assert(roll_catalog.count() == original && roll_catalog.photo(0)->id == first_old);
  queue_empty_rotation();
  membership_pages({}, first_old);
  // Trashed photos may still have timeline visibility. Even if a search
  // returns one, it is excluded from both random additions and retention.
  const auto trashed = "{\"id\":\"" + std::string(first_old.data()) + R"(","visibility":"timeline","isTrashed":true})";
  responses[1] = {"[" + trashed + "]"};
  responses[9].body.insert(std::strlen(R"({"assets":{"items":[)"), trashed + ',');
  assert(roll() == OfflineAlbumSync::Result::Limited && responses.empty());
  assert(roll_catalog.count() == original - 1 && roll_catalog.photo(0)->id == added);
  roll_catalog.close();

  const OfflineScope memories_scope{3};
  const PhotoSource memory{PhotoSourceMode::Memories, {}, 0, false};
  const std::string memories = R"([{"type":"on_this_day","assets":[
    {"type":"IMAGE","id":"91f2f3d6-a99c-470b-8e84-60ea6549d29e","updatedAt":"2026-12-23T07:00:00Z"}
  ]}])";
  using namespace std::chrono;
  responses = {{version}, {memories}, {image}};
  assert(sync.start(memories_scope, memory, std::string{expected_base}, expected_api_key, 2 * image.size(), {}, {},
                    sys_days{year{2026}/12/23}));
  assert(run() == OfflineAlbumSync::Result::Complete && responses.empty() && catalog.count() == 1);
  assert(requests[requests.size() - 2].url.ends_with("/memories?type=on_this_day&for=2026-12-23"));
  // The Memories endpoint supplies an entire date in one response. Drain
  // successive batches and deduplicate a photo repeated across the boundary.
  std::string large_memory = R"([{"type":"on_this_day","assets":[)";
  constexpr unsigned memory_count = 19;
  for (unsigned i = 0; i <= memory_count; ++i) {
    char id[37];
    std::snprintf(id, sizeof(id), "68000000-0000-4000-a000-%012x", i % memory_count);
    if (i)
      large_memory += ',';
    large_memory += R"({"type":"IMAGE","id":")" + std::string{id} +
                    R"(","updatedAt":"2026-12-23T07:00:00Z"})";
  }
  large_memory += "]}]";
  responses = {{version}, {large_memory}};
  for (unsigned i = 0; i < memory_count; ++i)
    responses.push_back({image});
  std::array<uint8_t, 4096> memory_work{};
  assert(sync.start(memories_scope, memory, std::string{expected_base}, expected_api_key, memory_count * image.size(), {}, {},
                    sys_days{year{2026}/12/23}));
  auto memory_result = OfflineAlbumSync::Result::Progress;
  for (unsigned i = 0; i < 40 && memory_result == OfflineAlbumSync::Result::Progress; ++i) {
    memory_work.fill(0);
    memory_result = sync.step(memory_work);
  }
  assert(memory_result == OfflineAlbumSync::Result::Complete && responses.empty());
  assert(catalog.count() == memory_count && sync.downloaded() == memory_count);
  assert(std::string_view{catalog.photo(memory_count - 1)->id.data()}.ends_with("000000000012"));

  // A key can list assets even when it lacks statistics permission.
  const auto fallback_directory = directory / "no-statistics";
  assert(fs::create_directory(fallback_directory));
  OfflineCatalog fallback_catalog{fallback_directory.string()};
  OfflinePreviewFiles fallback_files{fallback_directory.string()};
  OfflineAlbumSync fallback_sync{fallback_catalog, fallback_files, cancelled};
  fallback_catalog.open(scope);
  responses = {{version}, {"denied", true, false, 403}, {first}, {"missing", true, false, 404}, {second}, {image}};
  assert(fallback_sync.start(scope, album, std::string{expected_base}, expected_api_key, 64));
  for (size_t request = 0; request < 6; ++request)
    assert(fallback_sync.step(work) == OfflineAlbumSync::Result::Progress);
  assert(fallback_sync.step(work) == OfflineAlbumSync::Result::Complete && responses.empty());
  assert(fallback_sync.estimate().photos == 0 && fallback_sync.skipped() == 1 && fallback_catalog.count() == 1);

  const auto union_directory = directory / "flat-union";
  assert(fs::create_directory(union_directory));
  OfflineCatalog union_catalog{union_directory.string()};
  OfflinePreviewFiles union_files{union_directory.string()};
  OfflineAlbumSync union_sync{union_catalog, union_files, cancelled};
  union_catalog.open(scope);
  PhotoFilters union_filters;
  union_filters.criteria.inclusion_matching = "Match any enabled group";
  union_filters.criteria.people_enabled = true;
  union_filters.criteria.tags_enabled = true;
  union_filters.criteria.person_ids = "db732fce-d46b-4c20-909e-393e75e340b4,ab3c64c4-ff91-4383-9182-05527d0913a6";
  union_filters.criteria.tag_ids = "bdadc01c-ce72-4856-b190-9e777b906150";
  const PhotoSource custom{PhotoSourceMode::Custom, {}};
  const std::string_view photo_a = R"({"id":"03a5276c-f5d1-49db-b3b3-3c6036c5b1c5","updatedAt":"2026-12-23T04:15:00Z"})";
  const std::string_view photo_b = R"({"id":"b3b33c60-36c5-41c5-83a5-276cf5d149db","updatedAt":"2026-12-23T04:15:00Z"})";
  const std::string_view photo_c = R"({"id":"e950c40a-ff31-4966-a49b-882bbb4cb0f2","updatedAt":"2026-12-23T04:15:00Z"})";
  const auto flat_page = [](std::string items, std::string_view next = "null") {
    return R"({"assets":{"items":[)" + items + R"(],"nextPage":)" + std::string{next} + "}}";
  };
  const auto start_union = [&] {
    return union_sync.start(scope, custom, std::string{expected_base}, expected_api_key, 3 * image.size(), union_filters);
  };
  const auto first_request = requests.size();
  responses = {{flat_version}, {flat_page(std::string{photo_a}, R"("2")")},
               {image, true, false, 200, Fault::CancelDuringBody}, {image},
               {flat_page(std::string{photo_a} + ',' + std::string{photo_b})}, {image},
               {flat_page(std::string{photo_a} + ',' + std::string{photo_c})}, {image},
               {flat_page(std::string{photo_c})}};
  assert(start_union());
  unsigned pauses = 0;
  const auto run_union = [&] {
    for (int i = 0; i < 32; ++i) {
      const auto result = union_sync.step(work);
      if (result == OfflineAlbumSync::Result::Paused) {
        assert(cancelled);
        cancelled = false;
        ++pauses;
      } else if (result != OfflineAlbumSync::Result::Progress) {
        return result;
      }
    }
    assert(false && "Flat union should have completed or failed");
    return OfflineAlbumSync::Result::Retry;
  };
  assert(run_union() == OfflineAlbumSync::Result::Complete && responses.empty() && pauses == 1);
  assert(union_catalog.count() == 3 && union_sync.downloaded() == 3 && union_sync.estimate().photos == 0);
  assert(!fs::exists(union_directory / OfflineUnionIndex::staging_name));
  std::vector<std::string> queries;
  for (size_t n = first_request; n < requests.size(); ++n) {
    if (requests[n].url.ends_with("/search/metadata"))
      queries.push_back(requests[n].body);
  }
  assert(queries.size() == 4 && queries[0].find(R"("page":1)") != std::string::npos &&
         queries[1].find(R"("page":2)") != std::string::npos &&
         queries[2].find(R"("page":1)") != std::string::npos &&
         queries[3].find(R"("page":1)") != std::string::npos);
  assert(queries[0].find("db732fce-") != std::string::npos && queries[2].find("ab3c64c4-") != std::string::npos &&
         queries[3].find("bdadc01c-") != std::string::npos);

  responses = {{flat_version}, {flat_page("")}, {"busy", true, false, 503}};
  assert(start_union() && run_union() == OfflineAlbumSync::Result::Retry && responses.empty());
  union_catalog.open(scope);
  assert(union_catalog.count() == 3 && union_files.read(*union_catalog.photo(0), work) == image.size());
  assert(!fs::exists(union_directory / OfflineUnionIndex::staging_name));
  union_catalog.close();

  const auto shared_directory = directory / "shared-albums";
  assert(fs::create_directory(shared_directory));
  OfflineCatalog shared_catalog{shared_directory.string()};
  OfflinePreviewFiles shared_files{shared_directory.string()};
  OfflineAlbumSync shared_sync{shared_catalog, shared_files, cancelled};
  shared_catalog.open(scope);
  PhotoFilters shared_filters;
  shared_filters.criteria.shared_albums_only = true;
  shared_filters.criteria.album_ids = album.album_id;
  const auto start_shared = [&] {
    return shared_sync.start(scope, custom, std::string{expected_base}, expected_api_key, 3 * image.size(), shared_filters);
  };
  const auto shared_request = requests.size();
  responses = {{R"([{"id":"db732fce-d46b-4c20-909e-393e75e340b4"}])"}, {version},
               {R"({"total":1})"}, {second}, {image}};
  assert(start_shared());
  for (size_t request = 0; request < 5; ++request)
    assert(shared_sync.step(work) == OfflineAlbumSync::Result::Progress);
  assert(shared_sync.step(work) == OfflineAlbumSync::Result::Complete && responses.empty());
  assert(shared_catalog.count() == 1);
  assert(requests[shared_request].url.ends_with("/albums?isShared=true"));
  for (size_t request : {shared_request + 2, shared_request + 3}) {
    assert(requests[request].body.find("db732fce-d46b-4c20-909e-393e75e340b4") != std::string::npos);
    assert(requests[request].body.find(album.album_id) == std::string::npos);
  }
  responses = {{R"([{"id":)"}};
  assert(start_shared() && shared_sync.step(work) == OfflineAlbumSync::Result::Retry && responses.empty());
  assert(shared_catalog.count() == 1);
  responses = {{"[]"}};
  assert(start_shared() && shared_sync.step(work) == OfflineAlbumSync::Result::Complete && responses.empty());
  assert(shared_catalog.count() == 0);

  if (argc == 2 && std::string_view{argv[1]} == "--large-album") {
    constexpr uint32_t photos = 10'000;
    const OfflineScope large_scope{4};
    responses = {{version}};
    for (uint32_t start = 0; start < photos; start += photo_search_batch) {
      const auto size = std::min<uint32_t>(photo_search_batch, photos - start);
      std::string listing = R"({"assets":{"items":[)";
      for (uint32_t i = 0; i < size; ++i) {
        char id[37];
        std::snprintf(id, sizeof(id), "90000000-0000-4000-a000-%012x", start + i);
        if (i)
          listing += ',';
        listing += "{\"id\":\"" + std::string{id} + "\",\"updatedAt\":\"2026-12-23T02:00:00Z\"}";
      }
      listing += "],\"nextCursor\":";
      listing += start + size == photos ? "null" : "\"" + std::to_string(start + size) + "\"";
      listing += "}}";
      responses.push_back({std::move(listing)});
      for (uint32_t i = 0; i < size; ++i)
        responses.push_back({image, true, (i % 2) == 0});
    }
    assert(sync.start(large_scope, album, std::string{expected_base}, expected_api_key, image.size() * photos));
    std::array<uint8_t, 4096> large_work{};
    OfflineAlbumSync::Result result = OfflineAlbumSync::Result::Progress;
    for (uint32_t i = 0; i < photos * 2 && result == OfflineAlbumSync::Result::Progress; ++i)
      result = sync.step(large_work);
    assert(result == OfflineAlbumSync::Result::Complete && responses.empty());
    catalog.open(large_scope);
    assert(catalog.count() == photos);
    assert(files.read(*catalog.photo(0), large_work) == image.size());
    assert(files.read(*catalog.photo(photos - 1), large_work) == image.size());

    OfflineUnionIndex seen{directory.string()};
    using Seen = OfflineUnionIndex::Result;
    assert(seen.begin(cancelled) == Seen::Added);
    constexpr uint32_t ids = OfflineUnionIndex::bucket_count + 512;
    for (uint32_t i = 0; i < ids; ++i) {
      AssetId id{};
      std::snprintf(id.data(), id.size(), "90000000-0000-4000-a000-%012x", i);
      assert(seen.add(id, cancelled) == Seen::Added);
    }
    for (uint32_t i = ids; i > 0; --i) {
      AssetId id{};
      std::snprintf(id.data(), id.size(), "90000000-0000-4000-A000-%012X", i - 1);
      assert(seen.add(id, cancelled) == Seen::Duplicate);
    }
    seen.close();
    assert(!fs::exists(directory / OfflineUnionIndex::staging_name));
  }
  catalog.close();
  fs::remove_all(directory);
}
