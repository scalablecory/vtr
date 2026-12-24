// Three old devices from a drawer: two are broken, and the third is found all the same.
#include "xhci_bench.hpp"
#include "xhci_ports.hpp"

#include <print>
#include <vtr/usb/testing/next_port.hpp>

namespace testing = vtr::usb::testing;

int main() {
  static bench on;

  // guide: drawer
  // A stick that takes an address and then says nothing.
  testing::breaking<testing::storage_model> silent;
  silent.how = testing::breaks::silent;
  silent.at = 2;
  // One that refuses the first thing it is asked.
  testing::breaking<testing::storage_model> refuses;
  refuses.how = testing::breaks::stall;
  testing::keyboard_model keyboard;
  on.chip.attach(5, &silent);
  on.chip.attach(6, &refuses);
  on.chip.attach(7, &keyboard);
  // guide: end

  if (!on.start())
    return 1;
  vtr::lease scratch = vtr::lease::borrow(usb_memory);
  const auto begun = on.executor.now();
  on.run(show_ports(on.controller, on.executor, scratch, [](const plugged_in& found) {
    std::println("port {}: {}", found.port, found.kind);
  }));
  std::println("{} ms in all", (on.executor.now() - begun).count_ms());
}
