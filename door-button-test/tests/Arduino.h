#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
constexpr int LOW = 0, HIGH = 1, OUTPUT = 1, INPUT_PULLUP = 2;
inline uint32_t clockMs = 0;
inline int levels[40] = {};
inline uint32_t millis() { return clockMs; }
inline void delay(uint32_t ms) { clockMs += ms; }
inline void digitalWrite(int pin, int value) { levels[pin] = value; }
inline int digitalRead(int pin) { return levels[pin]; }
inline void pinMode(int, int) {}
struct FakeSerial {
  std::string input;
  void begin(int) {}
  void println(const char*) {}
  template <typename... T> void printf(const char*, T...) {}
  bool available() { return !input.empty(); }
  char read() { char c = input.front(); input.erase(0, 1); return c; }
};
inline FakeSerial Serial;
