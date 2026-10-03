#include <cassert>
#include <iostream>
#include <string>
#include "../src/status_payload.h"

StateSnapshot parse(const char *json, uint32_t elapsed = 100) {
  return parseStatus(json, std::strlen(json), "test-door", elapsed, 1000);
}
int main() {
  auto valid = parse(R"({"door_id":"test-door","locked":true,"cache_age_sec":2.5})");
  assert(valid.state == DoorState::Locked && valid.remainingMs == 27400 && valid.receivedAt == 1000);
  assert(parse(R"({"door_id":"test-door","locked":false,"cache_age_sec":0})").state == DoorState::Unlocked);
  for (const char *invalid : {
      "{", "null", "[]", "{}",
      R"({"door_id":"other","locked":true,"cache_age_sec":1})",
      R"({"door_id":"test-door","locked":"false","cache_age_sec":1})",
      R"({"door_id":"test-door","locked":1,"cache_age_sec":1})",
      R"({"door_id":"test-door","locked":true,"cache_age_sec":"1"})",
      R"({"door_id":"test-door","locked":true,"cache_age_sec":-1})",
      R"({"door_id":"test-door","locked":true,"cache_age_sec":30})",
      R"({"door_id":"test-door","locked":true})"}) {
    assert(parse(invalid).state == DoorState::Unknown);
  }
  assert(parse(R"({"door_id":"test-door","locked":true,"cache_age_sec":29.9})").state == DoorState::Unknown);
  assert(parse(R"({"door_id":"test-door","locked":true,"cache_age_sec":0})",30000).state == DoorState::Unknown);
  std::string large(4097, ' ');
  assert(parseStatus(large.data(),large.size(),"test-door",0,0).state == DoorState::Unknown);
  std::cout << "PASS: state payload, type checks, door scope, age/latency limits, malformed and oversized data\n";
}
