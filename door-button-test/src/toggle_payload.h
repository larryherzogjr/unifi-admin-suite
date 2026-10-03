#pragma once
#include <ArduinoJson.h>
#include <cstring>

inline bool validToggle(const char *payload, size_t length, const char *door,
                        const char *request) {
  if (!length || length > 4096) return false;
  StaticJsonDocument<2048> doc;
  if (deserializeJson(doc, payload, length)) return false;
  if (!doc["door_id"].is<const char *>() ||
      strcmp(doc["door_id"], door) != 0 ||
      !doc["request_id"].is<const char *>() ||
      strcmp(doc["request_id"], request) != 0 ||
      !doc["locked"].is<bool>() || !doc["replayed"].is<bool>() ||
      !doc.containsKey("lock_at")) return false;
  return doc["locked"].as<bool>() ? doc["lock_at"].isNull() :
      (doc["lock_at"].is<const char *>() && strlen(doc["lock_at"]) >= 20);
}
