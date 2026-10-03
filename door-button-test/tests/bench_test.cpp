#include <cassert>
#include <iostream>
#include "../src/main.cpp"

void advance(uint32_t ms) { clockMs += ms; loop(); }
void input(bool pressed) { levels[BUTTON] = pressed ? LOW : HIGH; loop(); }
void command(char c) { Serial.input = c; loop(); }
void assertColor(int r, int g, int b) {
  assert(levels[RED] == r && levels[GREEN] == g && levels[BLUE] == b);
}
int main() {
  levels[BUTTON] = LOW;  // Held during boot must not generate a press.
  setup();
  assertColor(0, 0, 0);
  advance(100);
  assert(presses == 0);
  input(false); advance(40);
  input(true); advance(10); input(false); advance(40);
  assert(presses == 0); // Bounce rejected.
  input(true); advance(40);
  assert(presses == 1);
  advance(10000);
  assert(presses == 1); // Hold does not repeat.
  input(false); advance(40);
  command('r'); assertColor(1, 0, 0);
  command('g'); assertColor(0, 1, 0);
  command('b'); assertColor(0, 0, 1);
  command('o'); assertColor(0, 0, 0);
  command('t'); assertColor(1, 0, 0);
  input(true); advance(40); assertColor(0, 1, 0);
  input(false); advance(40);
  input(true); advance(40); assertColor(1, 0, 0);
  command('o');
  input(false); advance(40); input(true); advance(40);
  assertColor(0, 0, 0); // Off disables demo.
  input(false); advance(40);
  clockMs = UINT32_MAX - 20;
  const auto before = presses;
  input(true); advance(40);
  assert(presses == before + 1); // Debounce survives millis rollover.
  std::cout << "PASS: startup, debounce, hold, colors, demo, off, rollover\n";
}
