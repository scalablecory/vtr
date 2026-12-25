// What a controller that does not start says, and how one that has stopped is started again.
#include "xhci_bench.hpp"
#include "xhci_ports.hpp"

#include <print>

int main() {
  static bench on;
  vtr::usb::testing::keyboard_model keyboard;
  on.chip.attach(5, &keyboard);

  // guide: start
  const auto start = [] {
    const auto started = on.start();
    std::println("{}", started ? "started" : describe(started.error()));
  };
  on.chip.cnr_sticks = true; // a chip that never gets ready
  start();
  on.chip.cnr_sticks = false;
  on.memory_access.refuse_static = true; // memory that it cannot reach
  start();
  on.memory_access.refuse_static = false;
  start();
  // guide: end

  // guide: again
  const auto look = [] {
    vtr::lease scratch = vtr::lease::borrow(usb_memory);
    on.run(show_ports(on.controller, on.executor, scratch, [](const plugged_in& found) {
      std::println("port {}: {}", found.port, found.kind);
    }));
    if (!on.controller.ready())
      std::println("the controller has stopped");
  };
  look();
  on.chip.host_error(); // it reports an error of its own
  look();
  start();
  look();
  // guide: end
}
