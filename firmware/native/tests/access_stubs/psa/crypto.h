#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

// Only firmware uses the PSA implementation. For host tests this supplies
// distinct, repeatable identities to exercise credential scope and storage.
struct psa_hash_operation_t {
  std::string bytes;
};

#define PSA_HASH_OPERATION_INIT {}
inline constexpr int PSA_SUCCESS = 0;
inline constexpr int PSA_ALG_SHA_256 = 1;

inline int psa_crypto_init() { return PSA_SUCCESS; }
inline int psa_hash_setup(psa_hash_operation_t *, int) { return PSA_SUCCESS; }
inline int psa_hash_update(psa_hash_operation_t *hash, const uint8_t *data, size_t size) {
  hash->bytes.append(reinterpret_cast<const char *>(data), size);
  return PSA_SUCCESS;
}
inline int psa_hash_finish(psa_hash_operation_t *hash, uint8_t *digest, size_t size, size_t *length) {
  for (size_t i = 0; i < size; ++i)
    digest[i] = static_cast<uint8_t>(std::hash<std::string>{}(hash->bytes + static_cast<char>(i)));
  *length = size;
  return PSA_SUCCESS;
}
inline int psa_hash_abort(psa_hash_operation_t *) { return PSA_SUCCESS; }
