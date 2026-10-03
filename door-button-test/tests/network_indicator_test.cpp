#include <cassert>
#include <iostream>
#include "../src/network_indicator.h"

int main() {
  assert(networkIndicator(false, false, false, 0) == 'r');
  assert(networkIndicator(false, false, false, 500) == 'o');
  assert(networkIndicator(true, false, false, 0) == 'b');
  assert(networkIndicator(true, false, false, 500) == 'o');
  assert(networkIndicator(true, true, false, 500) == 'o');
  assert(networkIndicator(true, true, true, 500) == 'b');
  assert(networkIndicator(true, false, true, 500) == 'o'); // Stale IP after loss of link.
  assert(networkIndicator(true, true, true, UINT32_MAX) == 'b');
  std::cout << "PASS: network initialization, waiting, DHCP, link loss and rollover\n";
}
