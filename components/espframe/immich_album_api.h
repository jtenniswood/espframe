#pragma once

#include <mutex>
#include <string>

#include "esphome/components/web_server_base/web_server_base.h"

namespace esphome::espframe {

class ImmichAlbumApiHandler final : public AsyncWebHandler {
 public:
  void set_connection(const std::string &url, const std::string &key, bool verify_ssl);
  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;

 private:
  std::mutex connection_mutex_;
  std::string url_;
  std::string key_;
  bool verify_ssl_{false};
};

}  // namespace esphome::espframe
