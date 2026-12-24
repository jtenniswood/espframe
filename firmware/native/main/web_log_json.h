#pragma once

#include "web_logs.h"

#include "cJSON.h"

namespace espframe::native {

// The request owns the log page until after the JSON response is sent.
// Borrow the message from that snapshot, never from the live ring buffer.
inline bool append_web_log_entry(cJSON *entries, const WebLogLine &line) {
  auto *entry = cJSON_CreateObject();
  if (!entry || !cJSON_AddItemToArray(entries, entry)) {
    cJSON_Delete(entry);
    return false;
  }
  const auto add = [entry](const char *literal, cJSON *value) {
    if (value && cJSON_AddItemToObjectCS(entry, literal, value))
      return true;
    cJSON_Delete(value);
    return false;
  };
  return add("id", cJSON_CreateNumber(line.id)) &&
         add("level", cJSON_CreateNumber(line.level)) &&
         add("message", cJSON_CreateStringReference(line.message.data()));
}

}  // namespace espframe::native
