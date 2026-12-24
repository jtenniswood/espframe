#pragma once

#include "web_logs.h"

#include "cJSON.h"

namespace espframe::native {

// Field names are literals and outlive the response. On success the
// document owns the value, including any partially populated array.
inline cJSON *add_web_log_field(cJSON *object, const char *literal, cJSON *value) {
  if (value && cJSON_AddItemToObjectCS(object, literal, value))
    return value;
  cJSON_Delete(value);
  return nullptr;
}

inline cJSON *start_web_log_page(cJSON *body, const WebLogPage &page) {
  if (!body || !add_web_log_field(body, "boot", cJSON_CreateNumber(page.boot)) ||
      !add_web_log_field(body, "more", cJSON_CreateBool(page.more)))
    return nullptr;
  return add_web_log_field(body, "lines", cJSON_CreateArray());
}

// The request owns the log page until after the JSON response is sent.
// Borrow the message from that snapshot, never from the live ring buffer.
inline bool append_web_log_entry(cJSON *entries, const WebLogLine &line) {
  auto *entry = cJSON_CreateObject();
  if (!entry || !cJSON_AddItemToArray(entries, entry)) {
    cJSON_Delete(entry);
    return false;
  }
  return add_web_log_field(entry, "id", cJSON_CreateNumber(line.id)) &&
         add_web_log_field(entry, "level", cJSON_CreateNumber(line.level)) &&
         add_web_log_field(entry, "message", cJSON_CreateStringReference(line.message.data()));
}

}  // namespace espframe::native
