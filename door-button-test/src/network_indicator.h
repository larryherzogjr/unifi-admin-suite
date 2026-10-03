#pragma once
#include <stdint.h>

// Test indication only. No indication represents the door's state.
inline char networkIndicator(bool initialized, bool link, bool hasIp, uint32_t now) {
  if (!initialized) return (now / 500) % 2 == 0 ? 'r' : 'o';
  if (link && hasIp) return 'b';
  return (now / 500) % 2 == 0 ? 'b' : 'o';
}
