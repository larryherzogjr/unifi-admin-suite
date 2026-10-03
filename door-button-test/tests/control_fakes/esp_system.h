#pragma once
#include <cstdint>
#include <cstddef>
inline void esp_fill_random(void *target, size_t length) {
  static uint8_t seed = 0;
  auto *bytes = static_cast<uint8_t *>(target);
  for (size_t i = 0; i < length; ++i) bytes[i] = ++seed;
}
