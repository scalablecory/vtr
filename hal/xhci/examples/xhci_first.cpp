// Says what is plugged into each port of a simulated xHCI controller.
#include "xhci_bench.hpp"
#include "xhci_ports.hpp"

#include <print>

int main() {
  static bench on;
  vtr::usb::testing::storage_model stick(
      {.speed = vtr::usb::speed::super, .bulk_packet = 1024, .blocks = 65536});
  vtr::usb::testing::keyboard_model keyboard;
  vtr::usb::testing::hub_model hub;
  on.chip.attach(1, &stick);
  on.chip.attach(5, &keyboard);
  on.chip.attach(8, &hub);

  if (!on.start()) {
    std::println("the controller does not start");
    return 1;
  }
  std::println("{} ports", on.controller.ports());
  vtr::lease scratch = vtr::lease::borrow(usb_memory);
  on.run(show_ports(on.controller, on.executor, scratch, [](const plugged_in& found) {
    std::println("port {}, USB {}: {:04x}:{:04x}, {}", found.port, found.usb_version, found.vendor,
                 found.product, found.kind);
  }));
}
