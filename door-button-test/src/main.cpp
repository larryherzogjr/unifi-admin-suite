#include <Arduino.h>

// Olimex ESP32-PoE-ISO WROOM only. No SD card or UEXT peripherals.
// These outputs drive MOSFET module INPUTS, never the button LEDs directly.
constexpr uint8_t BUTTON = 33;
constexpr uint8_t RED = 13;
constexpr uint8_t GREEN = 14;
constexpr uint8_t BLUE = 32;
constexpr uint32_t DEBOUNCE_MS = 40;
bool rawPressed = false;
bool stablePressed = false;
bool armed = false;
bool demo = false;
bool demoGreen = false;
uint32_t changedAt = 0;
uint32_t heartbeatAt = 0;
uint32_t presses = 0;

void color(char c) {
  digitalWrite(RED, LOW);
  digitalWrite(GREEN, LOW);
  digitalWrite(BLUE, LOW);
  if (c == 'r') digitalWrite(RED, HIGH);
  if (c == 'g') digitalWrite(GREEN, HIGH);
  if (c == 'b') digitalWrite(BLUE, HIGH);
}

void status() {
  Serial.printf("BENCH ONLY | uptime=%lus | button=%s | presses=%lu | demo=%s\n",
                millis() / 1000UL, stablePressed ? "PRESSED" : "released",
                static_cast<unsigned long>(presses), demo ? "ON" : "OFF");
}

void setup() {
  for (uint8_t pin : {RED, GREEN, BLUE}) {
    digitalWrite(pin, LOW);
    pinMode(pin, OUTPUT);
  }
  pinMode(BUTTON, INPUT_PULLUP);
  rawPressed = stablePressed = digitalRead(BUTTON) == LOW;
  changedAt = millis();
  Serial.begin(115200);
  delay(300);
  Serial.println("\nDOOR BUTTON BENCH TEST v1 -- NO NETWORK / NO REAL DOOR CONTROL");
  Serial.println("GPIO33=input; GPIO13=red; GPIO14=green; GPIO32=blue");
  Serial.println("Commands: r/g/b=color, o=off, t=local red/green demo, s=status");
  Serial.println("Outputs start OFF. Release button before first press.");
  status();
}

void loop() {
  const uint32_t now = millis();
  const bool pressed = digitalRead(BUTTON) == LOW;
  if (pressed != rawPressed) {
    rawPressed = pressed;
    changedAt = now;
  }
  if (now - changedAt >= DEBOUNCE_MS) {
    if (!rawPressed) armed = true;
    if (stablePressed != rawPressed) {
      stablePressed = rawPressed;
      if (stablePressed && armed) {
        armed = false;
        ++presses;
        Serial.println("PRESS -- LOCAL TEST ONLY");
        if (demo) {
          demoGreen = !demoGreen;
          color(demoGreen ? 'g' : 'r');
        }
      } else if (!stablePressed) {
        Serial.println("RELEASE");
      }
      status();
    }
  }
  if (Serial.available()) {
    const char command = Serial.read();
    if (command == 'r' || command == 'g' || command == 'b' || command == 'o') {
      demo = false;
      color(command);
      Serial.printf("LED command: %c (test indication only)\n", command);
    } else if (command == 't') {
      demo = true;
      demoGreen = false;
      color('r');
      Serial.println("LOCAL DEMO enabled: each press toggles red/green. No timer or real door actions.");
    } else if (command == 's') {
      status();
    }
  }
  if (now - heartbeatAt >= 5000) {
    heartbeatAt = now;
    status();
  }
  delay(1);
}
