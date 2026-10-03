#include <Arduino.h>
#include <ETH.h>
#include "network_indicator.h"

// Olimex ESP32-PoE-ISO Rev.N, ESP32-WROOM-32E, 4 MB flash.
// No Wi-Fi activation, server, HTTP client, credentials, or door-control code.
constexpr uint8_t RED = 13;
constexpr uint8_t GREEN = 14;
constexpr uint8_t BLUE = 32;
bool initialized = false;
bool lastLink = false;
uint32_t lastIp = 0;
uint32_t lastReport = 0;
char previousColor = '?';

void setColor(char color) {
  if (color == previousColor) return;
  digitalWrite(RED, LOW);
  digitalWrite(GREEN, LOW);
  digitalWrite(BLUE, LOW);
  if (color == 'r') digitalWrite(RED, HIGH);
  if (color == 'b') digitalWrite(BLUE, HIGH);
  previousColor = color;
}

void networkEvent(WiFiEvent_t event) {
  // The Arduino Ethernet driver uses the shared event dispatcher, not Wi-Fi radio.
  if (event == ARDUINO_EVENT_ETH_START) ETH.setHostname("door-button-bench");
}

void report(bool link, IPAddress ip) {
  Serial.printf("ETH TEST ONLY | uptime=%lus | init=%s | link=%s | ip=%s\n",
                millis() / 1000UL, initialized ? "OK" : "FAILED",
                link ? "UP" : "DOWN", ip.toString().c_str());
  if (initialized && link && static_cast<uint32_t>(ip) != 0) {
    Serial.printf("MAC=%s | gateway=%s | subnet=%s | speed=%u Mbps | duplex=%s\n",
                  ETH.macAddress().c_str(), ETH.gatewayIP().toString().c_str(),
                  ETH.subnetMask().toString().c_str(), ETH.linkSpeed(),
                  ETH.fullDuplex() ? "full" : "half");
  }
}

void setup() {
  for (uint8_t pin : {RED, GREEN, BLUE}) {
    digitalWrite(pin, LOW);
    pinMode(pin, OUTPUT);
  }
  Serial.begin(115200);
  delay(300);
  Serial.println("\nDOOR BUTTON ETHERNET TEST v1 -- NO REAL DOOR CONTROL");
  Serial.println("Blinking blue=waiting for link/IP; steady blue=link+IP; blinking red=PHY init failure.");
  Serial.println("Button presses ignored. DHCP only; no application network requests or listener.");
  WiFi.onEvent(networkEvent);
  // Official Olimex WROOM configuration: PHY addr 0, power 12, MDC 23,
  // MDIO 18, LAN8720-compatible PHY, 50 MHz clock output on GPIO17.
  initialized = ETH.begin(0, 12, 23, 18, ETH_PHY_LAN8720, ETH_CLOCK_GPIO17_OUT);
  Serial.printf("ETH initialization: %s\n", initialized ? "OK" : "FAILED");
  report(false, IPAddress(0, 0, 0, 0));
}

void loop() {
  const uint32_t now = millis();
  const bool link = initialized && ETH.linkUp();
  const IPAddress ip = initialized ? ETH.localIP() : IPAddress(0, 0, 0, 0);
  const uint32_t numericIp = static_cast<uint32_t>(ip);
  setColor(networkIndicator(initialized, link, numericIp != 0, now));
  bool requested = false;
  while (Serial.available()) {
    if (Serial.read() == 's') requested = true;
  }
  if (requested || link != lastLink || numericIp != lastIp || now - lastReport >= 5000) {
    report(link, ip);
    lastReport = now;
    lastLink = link;
    lastIp = numericIp;
  }
  delay(10);
}
