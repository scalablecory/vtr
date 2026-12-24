// Notices what is plugged in and pulled out while the program runs.
#include "xhci_bench.hpp"
#include "xhci_ports.hpp"

#include <array>
#include <print>

using vtr::time::milliseconds;

// guide: watch
// Until `stop` is requested, or the controller itself has stopped.
template <class Controller>
vtr::task<void> watch(Controller& controller, vtr::exec::executor& time, vtr::lease& scratch,
                      vtr::io::cancel_token stop) {
  constexpr int enough = 2;     // the first try often meets a plug that is still moving
  std::array<int, 256> tries{}; // by port; 0: nothing is there
  while (controller.ready() && !stop.requested()) {
    for (unsigned port = 1; port <= controller.ports() && !stop.requested(); ++port) {
      if (!controller.port(port).connected) {
        if (tries[port] != 0)
          std::println("port {}: gone", port);
        tries[port] = 0;
      } else if (tries[port] < enough) {
        ++tries[port];
        vtr::usb::device device;
        const auto met = co_await meet(controller, time, port, device, scratch, stop);
        if (met) {
          std::println("port {}: {:04x}:{:04x}", port, device.descriptor.vendor,
                       device.descriptor.product);
          tries[port] = enough;
        } else if (!stop.requested()) {
          std::println("port {}: {}", port, to_string(met.error()));
        }
      }
    }
    co_await time.sleep_for(milliseconds(100), stop);
  }
}
// guide: end

int main() {
  static bench on;
  vtr::usb::testing::keyboard_model keyboard;
  vtr::usb::testing::storage_model stick;
  vtr::usb::testing::keyboard_model loose;
  if (!on.start())
    return 1;

  // guide: bench
  vtr::io::cancel_source stop;
  on.chip.attach(5, &keyboard);
  on.world.after(milliseconds(1000), [&] { on.chip.attach(6, &stick); });
  on.world.after(milliseconds(2000), [&] { on.chip.detach(5); });
  on.world.after(milliseconds(3000), [&] { on.chip.attach(5, &loose); });
  on.world.after(milliseconds(3150), [&] { on.chip.detach(5); }); // the plug still moves
  on.world.after(milliseconds(3155), [&] { on.chip.attach(5, &loose); });
  on.world.after(milliseconds(4000), [&] { stop.request_cancel(); });

  vtr::lease scratch = vtr::lease::borrow(usb_memory);
  on.run(watch(on.controller, on.executor, scratch, stop.token()));
  // guide: end
}
