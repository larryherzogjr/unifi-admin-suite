#include "Arduino.h"
#include <ArduinoJson.h>
#include <cassert>
#include <ctime>
#include <iostream>
#include <vector>
#include "../src/status_policy.h"
using String = std::string;
constexpr time_t MIN_CLOCK = 0;
constexpr char ROOT_CA[] = "test", DEVICE_TOKEN[] = "test", DOOR_ID[] = "door";
constexpr int HTTPC_DISABLE_FOLLOW_REDIRECTS = 0;
bool online = true;
StateSnapshot state;
int polls = 0;
std::vector<int> codes;
std::vector<String> bodies;
std::vector<uint32_t> latencies;
bool pendingReply = true;
int responseTimeout = 0;
int recoveryGets = 0, recoveryCode = 200;
String recoveryBody;
bool networkReady() { return online; }
StateSnapshot current() { return state; }
void publish(StateSnapshot value) { state = value; }
void pollState() { ++polls; state = {DoorState::Locked, millis(), 30000}; }
uint32_t pdMS_TO_TICKS(uint32_t value) { return value; }
void vTaskDelay(uint32_t value) { clockMs += value; }
struct WiFiClientSecure {
  void setCACert(const char *) {}
  void setHandshakeTimeout(int) {}
};
struct HTTPClient {
  String response;
  void setConnectTimeout(int) {}
  void setTimeout(int value) { responseTimeout = value; }
  void setFollowRedirects(int) {}
  void setReuse(bool) {}
  bool begin(WiFiClientSecure &, const char *) { return true; }
  void addHeader(const char *, const String &) {}
  int GET() { ++recoveryGets; response = recoveryBody; return recoveryCode; }
  int POST(const String &body) {
    bodies.push_back(body);
    StaticJsonDocument<512> doc;
    assert(!deserializeJson(doc, body.c_str()));
    assert(doc["duration_min"].as<int>() == 180);
    response = String("{\"door_id\":\"door\",\"request_id\":\"") +
               doc["request_id"].as<const char *>() +
               "\",\"locked\":true,\"lock_at\":null,\"replayed\":true}";
    assert(!codes.empty());
    int code = codes.front(); codes.erase(codes.begin());
    if (code == 409) response = pendingReply ?
      "{\"error\":\"request is still being reconciled\"}" :
      "{\"error\":\"request_id conflicts with another request\"}";
    if (!latencies.empty()) {
      uint32_t duration = latencies.front(); latencies.erase(latencies.begin());
      clockMs += duration;
      if (duration > static_cast<uint32_t>(responseTimeout)) return -1;
    }
    return code;
  }
  int getSize() { return response.length(); }
  String getString() { return response; }
  void end() {}
};
#include "../src/control_runtime.h"
void reset() {
  journal = Preferences{};
  button = ButtonPolicy{};
  controlBusy = false; controlFault = false; queued = false;
  clockMs = 100; online = true; polls = 0;
  state = {DoorState::Locked, millis(), 30000};
  bodies.clear(); codes.clear(); latencies.clear(); pendingReply = true; responseTimeout = 0;
  resetInput = false; recoveryGets = 0; recoveryCode = 200; recoveryBody.clear();
}
void enqueue() { controlBusy = true; acceptedAt = millis(); queued = true; }
int main() {
  reset(); controlSetup(); processControl(); assert(bodies.empty());
  enqueue(); codes = {200}; processControl();
  assert(bodies.size() == 1 && journal.pending.empty() && !controlFault && !controlBusy && polls == 1);
  reset(); enqueue(); codes = {-1, 200}; processControl();
  assert(bodies.size() == 2 && bodies[0] == bodies[1] && !controlFault);
  reset(); enqueue(); codes = {200}; latencies = {7000}; processControl();
  assert(!controlFault && bodies.size() == 1 && responseTimeout == 35000);
  reset(); enqueue(); codes = {-1, 409, 200}; processControl();
  assert(!controlFault && journal.pending.empty() && bodies.size() == 3 &&
         bodies[0] == bodies[1] && bodies[1] == bodies[2]);
  reset(); enqueue(); codes = {409, 409, 409}; processControl();
  assert(controlFault && bodies.size() == 3 && !journal.pending.empty());
  reset(); enqueue(); codes = {-1, -1, -1}; processControl();
  assert(controlFault && !journal.pending.empty() && bodies.size() == 3);
  // Reboot with a persistent request does not resubmit or clear it.
  controlFault = false; controlSetup(); processControl();
  assert(controlFault && bodies.size() == 3 && !journal.pending.empty());
  reset(); enqueue(); codes = {409}; pendingReply = false; processControl();
  assert(controlFault && bodies.size() == 1);
  reset(); enqueue(); codes = {401}; processControl();
  assert(controlFault && bodies.size() == 1);
  reset(); enqueue(); codes = {-1, -1}; latencies = {50000, 50000}; processControl();
  assert(controlFault && bodies.size() == 2); // No retry after 90-second window.
  reset(); journal.writeOk = false; enqueue(); processControl();
  assert(controlFault && bodies.empty());
  reset(); journal.removeOk = false; enqueue(); codes = {200}; processControl();
  assert(controlFault && !journal.pending.empty());
  reset(); enqueue(); online = false; processControl();
  assert(bodies.empty() && journal.pending.empty() && !controlBusy);
  reset(); enqueue(); clockMs += 10001; processControl();
  assert(bodies.empty() && !controlBusy);
  reset(); controlBusy = true; levels[33] = HIGH; controlInput();
  clockMs += 40; controlInput(); levels[33] = LOW; controlInput();
  clockMs += 40; controlInput(); assert(!queued);
  controlBusy = false; clockMs += 100; controlInput(); assert(!queued); // No delayed press.
  reset();
  const char *completed = "f0a6829e-38b5-4c48-bba6-61cb8be064c7";
  journal.pending = completed; controlSetup();
  assert(!recoverCompleted(completed)); // Must disconnect network.
  online = false;
  assert(!recoverCompleted("00000000-0000-4000-8000-000000000000"));
  controlBusy = true; assert(!recoverCompleted(completed)); controlBusy = false;
  queued = true; assert(!recoverCompleted(completed)); queued = false;
  journal.removeOk = false; assert(!recoverCompleted(completed)); journal.removeOk = true;
  const std::string command = std::string("recover-completed ") + completed + "\n";
  for (char c : command) controlSerial(c);
  assert(!controlFault && journal.pending.empty() && bodies.empty());
  controlSetup(); assert(!controlFault); // Recovery survives reboot.
  // Simulate power loss with a journal: boot recovery uses only authenticated GET.
  for (const char *outcome : {"completed", "operator_resolved", "pending", "unknown"}) {
    static uint32_t tick = 100000;
    reset(); clockMs = tick; tick += 20000;
    journal.pending = completed; controlSetup();
    recoveryBody = String("{\"door_id\":\"door\",\"request_id\":\"") + completed +
      "\",\"request_status\":\"" + outcome +
      "\",\"locked\":false,\"lock_at\":\"2026-10-03T01:01:06+00:00\",\"replayed\":true}";
    recoverOverNetwork();
    const bool terminal = String(outcome) == "completed" || String(outcome) == "operator_resolved";
    assert(recoveryGets == 1 && bodies.empty());
    assert(controlFault == !terminal);
    assert(journal.pending.empty() == terminal);
    if (terminal) {
      assert(state.state == DoorState::Locked); // Fresh GET, not historical unlock.
      levels[33] = LOW; controlInput(); clockMs += 100; controlInput();
      assert(!queued); // Held button at recovery must not toggle.
    }
  }
  reset(); clockMs = 300000; journal.pending = completed; controlSetup();
  recoveryBody = "{\"request_status\":\"completed\"}";
  recoverOverNetwork(); assert(controlFault && !journal.pending.empty());
  clockMs += 10000; recoveryCode = 401;
  recoverOverNetwork(); assert(controlFault && bodies.empty());
  clockMs += 10000; online = false;
  int gets = recoveryGets; recoverOverNetwork(); assert(recoveryGets == gets);
  reset(); clockMs = 400000; journal.pending = completed; controlSetup();
  recoveryBody = String("{\"door_id\":\"other-door\",\"request_id\":\"") + completed +
    "\",\"request_status\":\"completed\",\"locked\":true,\"lock_at\":null,\"replayed\":true}";
  recoverOverNetwork(); assert(controlFault && !journal.pending.empty());
  clockMs += 10000;
  recoveryBody = String("{\"door_id\":\"door\",\"request_id\":\"") + completed +
    "\",\"request_status\":\"completed\",\"locked\":true,\"lock_at\":null,\"replayed\":true}";
  journal.removeOk = false;
  recoverOverNetwork(); assert(controlFault && !journal.pending.empty());
  clockMs += 10000; journal.removeOk = true;
  recoverOverNetwork(); assert(!controlFault && journal.pending.empty() && bodies.empty());
  std::cout << "Control runtime: success, duplicate-safe retry, persistence, reboot, failures, offline, expiry, busy tests passed\n";
}
