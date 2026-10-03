#pragma once
#include <ArduinoJson.h>
#include <cmath>
#include <cstring>
#include "status_policy.h"

inline StateSnapshot parseStatus(const char *payload, size_t length, const char *door,
                                 uint32_t elapsed, uint32_t now) {
  StateSnapshot result;
  if (length == 0 || length > 4096) return result;
  StaticJsonDocument<2048> doc;
  const auto error = deserializeJson(doc, payload, length);
  const double age = doc["cache_age_sec"].as<double>();
  if (!error && doc["door_id"].is<const char *>() &&
      std::strcmp(doc["door_id"], door) == 0 && doc["locked"].is<bool>() &&
      doc["cache_age_sec"].is<double>() && std::isfinite(age) && age >= 0 &&
      age < 30 && age * 1000.0 + elapsed < 30000) {
    result.state = doc["locked"].as<bool>() ? DoorState::Locked : DoorState::Unlocked;
    result.receivedAt = now;
    result.remainingMs = 30000 - static_cast<uint32_t>(std::ceil(age * 1000.0)) - elapsed;
  }
  return result;
}
