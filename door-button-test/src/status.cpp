#include <Arduino.h>
#include <ETH.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <time.h>
#include "status_policy.h"
#include "status_payload.h"
#include "../private/device_secrets.h"

constexpr uint8_t RED = 13, GREEN = 14, BLUE = 32;
constexpr char DOOR_ID[] = "a1614180-d15d-49e7-8179-accbb6685a5c";
constexpr char STATE_URL[] = "https://home.grace/api/button/v1/state?door_id=a1614180-d15d-49e7-8179-accbb6685a5c";
constexpr time_t MIN_CLOCK = 1767225600; // 2026-01-01; TLS checks actual certificate dates.
bool initialized = false;
bool ntpStarted = false;
String gatewayNtp;
portMUX_TYPE stateMutex = portMUX_INITIALIZER_UNLOCKED;
StateSnapshot snapshot;
char shown = '?';
uint32_t lastReport = 0;

bool networkReady() {
  return initialized && ETH.linkUp() && static_cast<uint32_t>(ETH.localIP()) != 0;
}

void publish(StateSnapshot value) {
  portENTER_CRITICAL(&stateMutex);
  snapshot = value;
  portEXIT_CRITICAL(&stateMutex);
}

StateSnapshot current() {
  portENTER_CRITICAL(&stateMutex);
  StateSnapshot result = snapshot;
  portEXIT_CRITICAL(&stateMutex);
  return result;
}

void show(char c) {
  if (shown == c) return;
  digitalWrite(RED, LOW);
  digitalWrite(GREEN, LOW);
  digitalWrite(BLUE, LOW);
  if (c == 'r') digitalWrite(RED, HIGH);
  if (c == 'g') digitalWrite(GREEN, HIGH);
  if (c == 'b') digitalWrite(BLUE, HIGH);
  shown = c;
}

void networkEvent(WiFiEvent_t event) {
  if (event == ARDUINO_EVENT_ETH_START) ETH.setHostname("door-button-bench");
  // A dropped interface invalidates previously displayed state even if it reconnects quickly.
  if (event == ARDUINO_EVENT_ETH_DISCONNECTED || event == ARDUINO_EVENT_ETH_STOP) publish({});
}

void pollState() {
  const uint32_t started = millis();
  WiFiClientSecure tls;
  tls.setCACert(ROOT_CA); // Chain, hostname, and validity dates are verified.
  tls.setHandshakeTimeout(5);
  HTTPClient http;
  http.setConnectTimeout(5000);
  http.setTimeout(5000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  http.setReuse(false);
  if (!http.begin(tls, STATE_URL)) {
    publish({});
    Serial.println("STATE: unable to initialize HTTPS");
    return;
  }
  http.addHeader("Authorization", String("Bearer ") + DEVICE_TOKEN);
  http.addHeader("Accept", "application/json");
  http.addHeader("Cache-Control", "no-cache");
  // This is the only application HTTP request in the entire status environment.
  const int code = http.GET();
  StateSnapshot result;
  const int length = http.getSize();
  if (code == 200 && length > 0 && length <= 4096) {
    const String payload = http.getString();
    const uint32_t elapsed = millis() - started;
    if (payload.length() == static_cast<size_t>(length) && networkReady()) {
      result = parseStatus(payload.c_str(), payload.length(), DOOR_ID, elapsed, millis());
    }
  }
  http.end();
  publish(result);
  // Do not print tokens, request headers, or arbitrary response bodies.
  Serial.printf("STATE GET: HTTP=%d | result=%s | remaining_fresh_ms=%lu\n", code,
                result.state == DoorState::Locked ? "LOCKED" :
                result.state == DoorState::Unlocked ? "UNLOCKED" : "UNKNOWN",
                static_cast<unsigned long>(result.remainingMs));
}

#ifdef DOOR_CONTROL_ENABLED
#include "control_runtime.h"
#endif

void pollWorker(void *) {
  uint32_t lastPoll = millis() - 5000;
  for (;;) {
#ifdef DOOR_CONTROL_ENABLED
    processControl();
    recoverOverNetwork();
#endif
    if (millis() - lastPoll >= 5000) {
      if (networkReady() && time(nullptr) >= MIN_CLOCK) pollState();
      else publish({});
      lastPoll = millis();
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

void report() {
#ifdef DOOR_CONTROL_ENABLED
  Serial.printf("CONTROL | busy=%s | safety_stop=%s\n", controlBusy ? "YES" : "NO", controlFault ? "YES" : "NO");
#endif
  Serial.printf("STATUS | init=%s | link=%s | ip=%s | clock=%s | indication=%s\n",
                initialized ? "OK" : "FAILED", initialized && ETH.linkUp() ? "UP" : "DOWN",
                initialized ? ETH.localIP().toString().c_str() : "0.0.0.0",
                time(nullptr) >= MIN_CLOCK ? "READY" : "WAITING",
                shown == 'r' ? "LOCKED" : shown == 'g' ? "UNLOCKED" : "UNKNOWN");
}

void setup() {
  for (uint8_t pin : {RED, GREEN, BLUE}) {
    digitalWrite(pin, LOW);
    pinMode(pin, OUTPUT);
  }
  pinMode(33, INPUT_PULLUP);
  Serial.begin(115200);
  delay(300);
#ifdef DOOR_CONTROL_ENABLED
  Serial.println("\nDOOR BUTTON CONTROL v3 -- NETWORK RECOVERY");
  controlSetup();
#else
  Serial.println("\nDOOR BUTTON STATUS-ONLY v1 -- GET ONLY / BUTTON PRESSES IGNORED");
#endif
  Serial.println("Red=reported locked; green=reported unlocked; blinking blue=unknown/error/stale.");
  Serial.println("HTTPS verification REQUIRED; NTP time required; no insecure fallback.");
  WiFi.onEvent(networkEvent);
  initialized = ETH.begin(0, 12, 23, 18, ETH_PHY_LAN8720, ETH_CLOCK_GPIO17_OUT);
  if (xTaskCreate(pollWorker, "state-read", 12288, nullptr, 1, nullptr) != pdPASS) {
    Serial.println("STATE: worker creation failed; indication remains unknown");
  }
  report();
}

void loop() {
  const bool online = networkReady();
  if (online && !ntpStarted) {
    gatewayNtp = ETH.gatewayIP().toString();
    configTime(0, 0, "pool.ntp.org", "time.cloudflare.com", gatewayNtp.c_str());
    ntpStarted = true;
    Serial.println("Time synchronization started (pool.ntp.org, time.cloudflare.com, gateway)");
  }
  const bool ready = online && time(nullptr) >= MIN_CLOCK;
#ifdef DOOR_CONTROL_ENABLED
  controlInput();
  show(controlBusy || controlFault ? ((millis() / 500) % 2 == 0 ? 'b' : 'o') :
       statusIndicator(current(), ready, millis()));
#else
  show(statusIndicator(current(), ready, millis()));
#endif
  bool requested = false;
  while (Serial.available()) {
    const char c = Serial.read();
    if (c == 's') requested = true;
#ifdef DOOR_CONTROL_ENABLED
    controlSerial(c);
#endif
  }
  if (requested || millis() - lastReport >= 5000) {
    lastReport = millis();
    report();
  }
  // This loop never waits for HTTPS; it expires stale red/green even during a blocked request.
  delay(10);
}
