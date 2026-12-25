// What goes wrong at a USB port: a controller that does not start, a device that does not answer,
// a hub that is lost.
#include "pi_bench.hpp"
#include "usb_list.hpp"
#include "why.hpp"

#include <cstdarg>
#include <cstdio>
#include <vtr/usb/testing/next_port.hpp>

namespace {

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

vtr::task<void> look(bench& on) {
  vtr::usb::hub_device hub(on.host, on.executor, on.memory);
  vtr::usb::device board;
  if (const auto started = co_await start_hub(hub, board); !started) {
    print("the board's hub: %s\n", text(started.error()));
    co_return;
  }
  (void)co_await list_sockets(hub, &print);
}

} // namespace

int main() {
  namespace testing = vtr::usb::testing;
  static bench on;
  // guide: faults
  const auto start = [] {
    const auto started = on.start();
    std::puts(started ? "started" : why(started.error()));
  };
  on.memory_access.capacity = 0; // memory that it cannot reach
  start();
  on.memory_access.capacity = -1;
  start();

  testing::breaking<testing::storage_model> busy; // takes an address, then only says "not yet"
  busy.how = testing::breaks::silent;
  busy.at = 2;
  testing::breaking<testing::storage_model> broken; // its answers do not arrive
  broken.how = testing::breaks::error;
  testing::keyboard_model keyboard(vtr::usb::speed::low);
  on.hub.plug(2, &busy);
  on.hub.plug(3, &broken);
  on.hub.plug(4, &keyboard);
  on.run(look(on));

  on.world.after(vtr::time::milliseconds(1000), [&] { on.chip.detach(); }); // the hub itself
  on.run(look(on));
  on.run(look(on));
  // guide: end
}
