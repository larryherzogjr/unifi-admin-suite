#pragma once
#include <Preferences.h>
#include <esp_system.h>
#include <atomic>
#include "button_policy.h"
#include "toggle_payload.h"

Preferences journal;
ButtonPolicy button;
std::atomic<bool> controlBusy{false}, controlFault{false}, queued{false};
std::atomic<uint32_t> acceptedAt{0};
std::atomic<bool> resetInput{false};
constexpr char TOGGLE_URL[] = "https://home.grace/api/button/v1/toggle";
constexpr uint32_t CONTROL_RETRY_WINDOW_MS = 90000;
constexpr uint16_t CONTROL_RESPONSE_TIMEOUT_MS = 35000;

// Operator-only USB recovery after independently checking the server record.
// Never sends a request, changes a deadline, or clears a different request.
bool recoverCompleted(const char *id) {
  if (networkReady() || controlBusy || queued || !controlFault ||
      strlen(id) != 36 || journal.getString("pending") != id) return false;
  if (!journal.remove("pending") || journal.isKey("pending")) return false;
  publish({});
  button = ButtonPolicy{};
  controlFault = false;
  return true;
}

void controlSerial(char c) {
  static char line[96];
  static size_t used = 0;
  static bool overflow = false;
  if (c == '\r') return;
  if (c == '\n') {
    line[used] = '\0';
    constexpr char prefix[] = "recover-completed ";
    if (!overflow && strncmp(line, prefix, sizeof(prefix) - 1) == 0) {
      Serial.println(recoverCompleted(line + sizeof(prefix) - 1) ?
                     "RECOVERY: matching completed request cleared; no door command sent" :
                     "RECOVERY: refused; journal retained");
    }
    used = 0; overflow = false;
  } else if (used < sizeof(line) - 1) line[used++] = c;
  else overflow = true;
}

void controlSetup() {
  if (!journal.begin("door-control", false)) controlFault = true;
  else if (journal.isKey("pending")) controlFault = true;
  Serial.println("CONTROL: one press toggles; unlock duration is 180 minutes.");
  if (controlFault) Serial.println("CONTROL: persistent safety stop; operator investigation required. No POST on reboot.");
}

bool freshForControl() {
  const char indication = statusIndicator(current(), networkReady() && time(nullptr) >= MIN_CLOCK, millis());
  return indication == 'r' || indication == 'g';
}

void controlInput() {
  if (resetInput.exchange(false)) button = ButtonPolicy{};
  if (!button.update(digitalRead(33) == LOW, millis())) return;
  if (controlFault || controlBusy || !freshForControl()) {
    Serial.println("PRESS: ignored (busy, unknown, offline, or safety stop)");
    return;
  }
  controlBusy = true;
  acceptedAt = millis();
  queued = true;
  Serial.println("PRESS: accepted");
}

// Runs only in the network worker. Recovery sends GETs, never another toggle.
void recoverOverNetwork() {
  static uint32_t lastCheck = 0;
  if (!controlFault || controlBusy || queued || !networkReady() ||
      time(nullptr) < MIN_CLOCK || millis() - lastCheck < 10000) return;
  lastCheck = millis();
  const String id = journal.getString("pending");
  if (id.length() != 36) return;
  for (size_t i = 0; i < 36; ++i) {
    const char c = id.c_str()[i];
    const bool hyphen = i == 8 || i == 13 || i == 18 || i == 23;
    if (hyphen ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return;
  }
  controlBusy = true;
  WiFiClientSecure tls;
  tls.setCACert(ROOT_CA);
  tls.setHandshakeTimeout(5);
  HTTPClient http;
  http.setConnectTimeout(5000);
  http.setTimeout(5000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  http.setReuse(false);
  const String url = String("https://home.grace/api/button/v1/state?door_id=") + DOOR_ID + "&request_id=" + id;
  bool resolved = false;
  int code = 0;
  if (http.begin(tls, url.c_str())) {
    http.addHeader("Authorization", String("Bearer ") + DEVICE_TOKEN);
    http.addHeader("Accept", "application/json");
    http.addHeader("Cache-Control", "no-cache");
    code = http.GET();
    const int length = http.getSize();
    if (code == 200 && length > 0 && length <= 4096) {
      const String body = http.getString();
      StaticJsonDocument<2048> doc;
      if (body.length() == static_cast<size_t>(length) &&
          !deserializeJson(doc, body.c_str(), body.length()) &&
          doc["request_status"].is<const char *>()) {
        const char *status = doc["request_status"];
        resolved = (strcmp(status, "completed") == 0 || strcmp(status, "operator_resolved") == 0) &&
                   validToggle(body.c_str(), body.length(), DOOR_ID, id.c_str());
      }
    }
    http.end();
  }
  if (resolved && journal.getString("pending") == id &&
      journal.remove("pending") && !journal.isKey("pending")) {
    publish({}); // Historical result is not current door state.
    pollState();
    resetInput = true; // Main loop requires stable release; no deferred press.
    controlFault = false;
    Serial.println("RECOVERY: server recorded request resolved; no toggle sent");
  }
  Serial.printf("RECOVERY GET: HTTP=%d safety_stop=%s\n", code, controlFault ? "YES" : "NO");
  controlBusy = false;
}

void processControl() {
  if (!queued.exchange(false)) return;
  // Never execute an old press after connectivity returns.
  if (millis() - acceptedAt.load() > 10000 || !freshForControl()) {
    controlBusy = false;
    Serial.println("PRESS: expired before sending; no action");
    return;
  }
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes)); // Request identity, not a secret.
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  char id[37];
  snprintf(id, sizeof(id), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
           bytes[0],bytes[1],bytes[2],bytes[3],bytes[4],bytes[5],bytes[6],bytes[7],
           bytes[8],bytes[9],bytes[10],bytes[11],bytes[12],bytes[13],bytes[14],bytes[15]);
  if (journal.putString("pending", id) != 36 || journal.getString("pending") != id) {
    controlFault = true;
    controlBusy = false;
    Serial.println("CONTROL: journal failure; nothing sent");
    return;
  }
  Serial.printf("CONTROL request_id=%s\n", id);
  const String body = String("{\"door_id\":\"") + DOOR_ID + "\",\"request_id\":\"" + id + "\",\"duration_min\":180}";
  const uint32_t started = millis();
  bool confirmed = false;
  for (int attempt = 0; attempt < 3; ++attempt) {
    if (!networkReady() || time(nullptr) < MIN_CLOCK || millis() - started >= CONTROL_RETRY_WINDOW_MS) break;
    WiFiClientSecure tls;
    tls.setCACert(ROOT_CA);
    tls.setHandshakeTimeout(5);
    HTTPClient http;
    http.setConnectTimeout(5000);
    // nginx waits 30 seconds for the backend, including audit enrichment.
    http.setTimeout(CONTROL_RESPONSE_TIMEOUT_MS);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    http.setReuse(false);
    if (!http.begin(tls, TOGGLE_URL)) break;
    http.addHeader("Authorization", String("Bearer ") + DEVICE_TOKEN);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Accept", "application/json");
    const int code = http.POST(body);
    const int length = http.getSize();
    bool pending = false;
    if ((code == 200 || code == 409) && length > 0 && length <= 4096) {
      const String payload = http.getString();
      confirmed = code == 200 && payload.length() == static_cast<size_t>(length) &&
                  validToggle(payload.c_str(), payload.length(), DOOR_ID, id);
      if (code == 409 && payload.length() == static_cast<size_t>(length)) {
        StaticJsonDocument<512> error;
        pending = !deserializeJson(error, payload.c_str(), payload.length()) &&
                  error["error"].is<const char *>() &&
                  strcmp(error["error"], "request is still being reconciled") == 0;
      }
    }
    http.end();
    Serial.printf("CONTROL: attempt=%d HTTP=%d confirmed=%s\n", attempt + 1, code, confirmed ? "YES" : "NO");
    if (confirmed || (code >= 400 && code < 500 && !pending)) break;
    // Bounded retries of this exact identity: a pending duplicate can finish
    // during audit logging. Other conflicts are not treated as pending.
    if (attempt < 2) vTaskDelay(pdMS_TO_TICKS(2000));
  }
  if (!confirmed || !journal.remove("pending") || journal.isKey("pending")) {
    controlFault = true;
    Serial.println("CONTROL: safety stop retained across reboot; investigate request before recovery");
  }
  publish({});
  if (networkReady() && time(nullptr) >= MIN_CLOCK) pollState();
  controlBusy = false;
}
