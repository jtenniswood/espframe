#include "offline_access.h"

#include "esp_log.h"
#include "nvs_flash.h"
#include "psa/crypto.h"

#include <cstring>

namespace espframe::native {
namespace {

#if NATIVE_LEGACY_MIGRATION
constexpr char partition[] = "nvs";
#else
constexpr char partition[] = "native_config";
#endif
constexpr char storage_namespace[] = "offline_access";
constexpr char tag[] = "offline-access";
using AccessRecord = std::array<uint8_t, sizeof(OfflineScope) + sizeof(uint32_t)>;

}  // namespace

bool make_offline_scope(std::string_view url, std::string_view key, std::string_view selection,
                        uint32_t reset_epoch, uint32_t access_epoch, OfflineScope &scope) {
  psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
  if (psa_crypto_init() != PSA_SUCCESS || psa_hash_setup(&hash, PSA_ALG_SHA_256) != PSA_SUCCESS)
    return false;
  const auto field = [&](std::string_view part) {
    constexpr uint8_t separator = 0;
    return psa_hash_update(&hash, reinterpret_cast<const uint8_t *>(part.data()), part.size()) == PSA_SUCCESS &&
           psa_hash_update(&hash, &separator, 1) == PSA_SUCCESS;
  };
  size_t length = 0;
  // Preserve previously cached selections until Immich revokes the key.
  const bool done = field(url) && field(key) && field(selection) && field(std::to_string(reset_epoch)) &&
                    (!access_epoch || field(std::to_string(access_epoch))) &&
                    psa_hash_finish(&hash, scope.data(), scope.size(), &length) == PSA_SUCCESS;
  psa_hash_abort(&hash);
  return done && length == scope.size();
}

bool OfflineAccess::load(std::string_view url, std::string_view key, uint32_t reset_epoch) {
  if (this->loaded_)
    return true;
  if (url.empty() || key.empty() || !make_offline_scope(url, key, "offline-access", reset_epoch, 0, this->identity_) ||
      nvs_flash_init_partition(partition) != ESP_OK)
    return false;

  constexpr char digits[] = "0123456789abcdef";
  for (size_t i = 0; i + 1 < this->storage_key_.size(); ++i) {
    const auto value = this->identity_[i / 2];
    this->storage_key_[i] = digits[(i % 2 == 0 ? value >> 4 : value) & 0xf];
  }

  nvs_handle_t storage{};
  auto status = nvs_open_from_partition(partition, storage_namespace, NVS_READONLY, &storage);
  AccessRecord record{};
  size_t size = record.size();
  if (status == ESP_OK) {
    status = nvs_get_blob(storage, this->storage_key_.data(), record.data(), &size);
    nvs_close(storage);
  }
  if (status == ESP_OK) {
    if (size != record.size() || std::memcmp(record.data(), this->identity_.data(), this->identity_.size()) != 0)
      return false;
    std::memcpy(&this->sequence_, record.data() + this->identity_.size(), sizeof(this->sequence_));
    this->saved_sequence_ = this->sequence_;
  } else if (status != ESP_ERR_NVS_NOT_FOUND) {
    return false;
  }
  this->loaded_ = true;
  return true;
}

bool OfflineAccess::observe(bool revoked) {
  if (!this->loaded_)
    return false;
  const bool changed = revoked != this->blocked() && this->sequence_ != UINT32_MAX;
  if (changed)
    ++this->sequence_;
  if (this->sequence_ == this->saved_sequence_)
    return changed;

  nvs_handle_t storage{};
  bool saved = false;
  if (nvs_open_from_partition(partition, storage_namespace, NVS_READWRITE, &storage) == ESP_OK) {
    AccessRecord record;
    std::memcpy(record.data(), this->identity_.data(), this->identity_.size());
    std::memcpy(record.data() + this->identity_.size(), &this->sequence_, sizeof(this->sequence_));
    saved = nvs_set_blob(storage, this->storage_key_.data(), record.data(), record.size()) == ESP_OK &&
            nvs_commit(storage) == ESP_OK;
    nvs_close(storage);
  }
  if (saved)
    this->saved_sequence_ = this->sequence_;
  else
    ESP_LOGW(tag, "Unable to save the Immich access state");
  return changed;
}

}  // namespace espframe::native
