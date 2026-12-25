#pragma once

#include "esp_http_client.h"

#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace espframe::native {

// Owned by the Immich worker. Both GETs and the JSON search POSTs are
// read-only. A stale connection can be retried before a response arrives.
class ImmichHttp {
 public:
  static constexpr int64_t transfer_budget_us = 12'000'000;

  explicit ImmichHttp(const std::atomic<bool> &cancelled, const char *auth_header = "x-api-key")
      : cancelled_(cancelled), auth_header_(auth_header) {}
  ~ImmichHttp();
  ImmichHttp(const ImmichHttp &) = delete;
  ImmichHttp &operator=(const ImmichHttp &) = delete;

  int read(const std::string &url, const char *api_key, std::string_view query, std::span<uint8_t> output,
           size_t &received, int64_t deadline_us = 0);
  struct BodySink {
    void *context;
    bool (*write)(void *, std::span<const uint8_t>);
  };

  // Read a preview into a bounded staging buffer and flush each received
  // chunk to the sink. The caller commits the file only after a 200 response.
  int stream(const std::string &url, const char *api_key, std::span<uint8_t> scratch, size_t limit,
             BodySink sink, size_t &received, int64_t deadline_us = 0);
  void disconnect();
  void reset();

 private:
  struct Reply {
    int status{};
    bool headers_received{};
  };

  bool init_(const char *url, const char *api_key);
  int receive_(const std::string &url, const char *api_key, std::string_view query, std::span<uint8_t> output,
               size_t limit, const BodySink *sink, size_t &received, int64_t deadline_us);
  Reply read_once_(std::string_view query, std::span<uint8_t> output, size_t limit, const BodySink *sink,
                   size_t &received, int64_t deadline_us, int request_timeout_ms);

  const std::atomic<bool> &cancelled_;
  const char *auth_header_;
  esp_http_client_handle_t client_{};
  bool reusable_{};
#if NATIVE_TAILSCALE
  uint32_t tailnet_generation_{};
  std::string tailnet_hostname_;
  std::string tailnet_address_;
#endif
};

}  // namespace espframe::native
