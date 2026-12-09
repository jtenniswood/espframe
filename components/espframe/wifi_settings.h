#pragma once

#include <string>

#include "esphome/components/web_server_base/web_server_base.h"

namespace esphome::espframe {

class ResetCoordinator;

class WifiSettingsHandler final : public AsyncWebHandler {
 public:
  explicit WifiSettingsHandler(ResetCoordinator *reset) : reset_(reset) {}
  void setup();
  void load_backup_network();
  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;

 private:
  ResetCoordinator *reset_;
  std::string primary_key_;
};

}  // namespace esphome::espframe
