// What is plugged into this Raspberry Pi 3B? Here the board is a model.
#include "pi_bench.hpp"
#include "usb_list.hpp"

#include <cstdarg>
#include <cstdio>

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
  static bench on;
  vtr::usb::testing::keyboard_model keyboard(vtr::usb::speed::low);
  vtr::usb::testing::storage_model stick;
  on.hub.plug(3, &keyboard);
  on.hub.plug(4, &stick);
  if (!on.start()) {
    std::puts("the controller does not start");
    return 1;
  }
  on.run(look(on));
}
