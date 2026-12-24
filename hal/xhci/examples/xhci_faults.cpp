// What a controller that does not start says, and how one that has stopped is started again.
#include "xhci_bench.hpp"
#include "xhci_ports.hpp"

#include <print>

// guide: why
const char* why(vtr::xhci::init_error error) {
  switch (error) {
  case vtr::xhci::init_error::no_device:
    return "no xHCI controller at this address";
  case vtr::xhci::init_error::unsupported:
    return "a controller without 4 KiB pages";
  case vtr::xhci::init_error::reset_timeout:
    return "it does not come out of its reset";
  case vtr::xhci::init_error::halt_timeout:
    return "it does not stop, or does not start";
  case vtr::xhci::init_error::no_memory:
    return "no memory, or none that the controller can reach";
  }
  return "";
}
// guide: end

int main() {
  static bench on;
  vtr::usb::testing::keyboard_model keyboard;
  on.chip.attach(5, &keyboard);

  // guide: start
  const auto start = [] {
    const auto started = on.start();
    std::println("{}", started ? "started" : why(started.error()));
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
