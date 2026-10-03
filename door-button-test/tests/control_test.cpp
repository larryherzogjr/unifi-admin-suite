#include <cassert>
#include <iostream>
#include "../src/button_policy.h"
#include "../src/toggle_payload.h"

int main() {
  ButtonPolicy b;
  assert(!b.update(true, 0));
  assert(!b.update(true, 100)); // Held at startup must not trigger.
  assert(!b.update(false, 110));
  assert(!b.update(false, 150));
  assert(!b.update(true, 200));
  assert(!b.update(false, 210)); // Bounce.
  assert(!b.update(true, 220));
  assert(!b.update(true, 259));
  assert(b.update(true, 260));
  assert(!b.update(true, 20000)); // No repeats while held.
  assert(!b.update(false, 20010));
  assert(!b.update(false, 20050));
  assert(!b.update(true, 20100));
  assert(b.update(true, 20140));
  ButtonPolicy rollover;
  assert(!rollover.update(false, 0xffffffd0));
  assert(!rollover.update(false, 0xfffffff8));
  assert(!rollover.update(true, 0xfffffff9));
  assert(rollover.update(true, 33));
  const char *locked = R"({"door_id":"door","request_id":"request","locked":true,"lock_at":null,"replayed":false})";
  assert(validToggle(locked, strlen(locked), "door", "request"));
  assert(!validToggle(locked, strlen(locked), "other", "request"));
  assert(!validToggle(locked, strlen(locked), "door", "other"));
  const char *unlocked = R"({"door_id":"door","request_id":"request","locked":false,"lock_at":"2026-10-02T23:00:00+00:00","replayed":true})";
  assert(validToggle(unlocked, strlen(unlocked), "door", "request"));
  const char *missing = R"({"door_id":"door","request_id":"request","locked":false,"lock_at":null,"replayed":false})";
  assert(!validToggle(missing, strlen(missing), "door", "request"));
  assert(!validToggle("{}", 2, "door", "request"));
  assert(!validToggle("bad", 3, "door", "request"));
  assert(!validToggle(locked, 4097, "door", "request"));
  std::cout << "Control debounce and response validation tests passed\n";
}
