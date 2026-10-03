#pragma once
#include <stdint.h>

// A stable release is required after boot, even if the switch boots pressed.
class ButtonPolicy {
  bool raw = true, stable = true, armed = false;
  uint32_t changed = 0;
public:
  bool update(bool down, uint32_t now) {
    if (down != raw) { raw = down; changed = now; }
    if (now - changed < 40) return false;
    if (!raw) armed = true;
    if (stable == raw) return false;
    stable = raw;
    if (!stable) return false;
    const bool pressed = armed;
    armed = false;
    return pressed;
  }
};
