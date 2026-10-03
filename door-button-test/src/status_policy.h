#pragma once
#include <stdint.h>

enum class DoorState { Unknown, Locked, Unlocked };
struct StateSnapshot {
  DoorState state = DoorState::Unknown;
  uint32_t receivedAt = 0;
  uint32_t remainingMs = 0;
};

inline char statusIndicator(const StateSnapshot &state, bool ready, uint32_t now) {
  if (ready && state.state != DoorState::Unknown &&
      now - state.receivedAt < state.remainingMs) {
    return state.state == DoorState::Locked ? 'r' : 'g';
  }
  return (now / 500) % 2 == 0 ? 'b' : 'o';
}
