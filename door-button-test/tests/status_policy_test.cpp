#include <cassert>
#include <iostream>
#include "../src/status_policy.h"

int main() {
  StateSnapshot state;
  assert(statusIndicator(state, true, 0) == 'b');
  assert(statusIndicator(state, true, 500) == 'o');
  state = {DoorState::Locked, 100, 25000};
  assert(statusIndicator(state, true, 101) == 'r');
  assert(statusIndicator(state, true, 25099) == 'r');
  assert(statusIndicator(state, true, 25100) == 'b');
  assert(statusIndicator(state, false, 500) == 'o');
  state.state = DoorState::Unlocked;
  assert(statusIndicator(state, true, 101) == 'g');
  state = {DoorState::Locked, UINT32_MAX - 99, 200};
  assert(statusIndicator(state, true, 50) == 'r');
  assert(statusIndicator(state, true, 100) == 'b');
  state = {DoorState::Locked, 0, 0};
  assert(statusIndicator(state, true, 0) == 'b');
  std::cout << "PASS: unknown, locked, unlocked, stale, disconnected, rollover, zero freshness\n";
}
