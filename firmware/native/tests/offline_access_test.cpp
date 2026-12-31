#include "offline_access.h"
#include "nvs_flash.h"

#include <cassert>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

using namespace espframe::native;

namespace {

constexpr char url[] = "https://photos.example.test/api";
constexpr char key[] = "initial-key";
constexpr char next_key[] = "another-key";
std::map<std::string, std::vector<uint8_t>> flash;
std::pair<std::string, std::vector<uint8_t>> pending;
bool flash_available = true;
bool fail_commit = false;
unsigned writes = 0;

}  // namespace

esp_err_t nvs_flash_init_partition(const char *partition) {
  assert(std::string_view(partition) == "native_config");
  return flash_available ? ESP_OK : -1;
}

esp_err_t nvs_open_from_partition(const char *, const char *space, int mode, nvs_handle_t *handle) {
  assert(std::string_view(space) == "offline_access");
  if (mode == NVS_READONLY && flash.empty())
    return ESP_ERR_NVS_NOT_FOUND;
  *handle = mode;
  return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *name, void *value, size_t *size) {
  assert(handle == NVS_READONLY && std::strlen(name) == 15);
  const auto record = flash.find(name);
  if (record == flash.end())
    return ESP_ERR_NVS_NOT_FOUND;
  if (*size < record->second.size())
    return -1;
  *size = record->second.size();
  std::memcpy(value, record->second.data(), *size);
  return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *name, const void *value, size_t size) {
  assert(handle == NVS_READWRITE && std::strlen(name) == 15);
  const auto *begin = static_cast<const uint8_t *>(value);
  pending = {name, {begin, begin + size}};
  return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle) {
  assert(handle == NVS_READWRITE && !pending.first.empty());
  if (fail_commit)
    return -1;
  flash[pending.first] = pending.second;
  ++writes;
  return ESP_OK;
}

void nvs_close(nvs_handle_t) { pending = {}; }

int main() {
  OfflineAccess live;
  assert(live.load(url, key, 0) && !live.blocked() && live.epoch() == 0);
  OfflineScope original{};
  assert(make_offline_scope(url, key, "selected album", 0, live.epoch(), original));
  assert(!live.observe(false) && writes == 0);

  assert(live.observe(true) && live.blocked() && live.epoch() == 1 && writes == 1);
  assert(!live.observe(true) && writes == 1);

  // An offline boot can read the denial without a card, account change or
  // fresh request. Another key, server, or factory reset has a fresh scope.
  OfflineAccess restarted, different_key, different_url, reset;
  assert(restarted.load(url, key, 0) && restarted.blocked() && restarted.epoch() == 1);
  assert(different_key.load(url, next_key, 0) && !different_key.blocked() && different_key.epoch() == 0);
  assert(different_url.load("https://new-photos.example.test/api", key, 0) && !different_url.blocked());
  assert(reset.load(url, key, 1) && !reset.blocked() && reset.epoch() == 0);

  // The same credentials can come back after a server restore. Their new
  // catalogue has a distinct scope, including on the next offline boot.
  assert(restarted.observe(false) && !restarted.blocked() && restarted.epoch() == 1 && writes == 2);
  OfflineScope rebuilt{};
  assert(make_offline_scope(url, key, "selected album", 0, restarted.epoch(), rebuilt) && rebuilt != original);
  OfflineAccess restored;
  assert(restored.load(url, key, 0) && !restored.blocked() && restored.epoch() == 1);

  fail_commit = true;
  assert(restored.observe(true) && restored.blocked() && restored.epoch() == 2 && writes == 2);
  fail_commit = false;
  assert(!restored.observe(true) && restored.blocked() && writes == 3);
  assert(different_key.observe(true) && writes == 4);
  OfflineAccess again;
  assert(again.load(url, key, 0) && again.blocked() && again.epoch() == 2);
  assert(again.observe(false) && again.epoch() == 2 && writes == 5);
  OfflineScope extended{};
  assert(make_offline_scope(url, key, "selected album", 0, again.epoch(), extended) && extended != rebuilt);

  OfflineAccess failed;
  flash_available = false;
  assert(!failed.load(url, key, 0));
  flash_available = true;
  assert(failed.load(url, key, 0) && failed.epoch() == 2);
}
