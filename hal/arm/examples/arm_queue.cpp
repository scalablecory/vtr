// The till of arm_scanner.hpp opens late: two codes wait in the port already, so one read brings
// both. It wants one, and sells one.
#include "arm_scanner.hpp"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace uart = vtr::arm::pl011;

struct stopped_clock { // nothing here waits for a time
  vtr::time::instant now() const noexcept { return {}; }
};

vtr::task<void> sell_one(auto& scanner, auto& buffers, std::optional<int>& out_taken) {
  out_taken = co_await till::take_codes(scanner, buffers, 1, [](std::string_view code) {
    std::printf("sold: %.*s\n", static_cast<int>(code.size()), code.data());
  });
}

int main() {
  vtr::arm::testing::pl011_model model;
  uart::port port(model.bus(), stopped_clock{});
  if (!port.open(48'000'000, 9600))
    return 1;
  auto scanner = port.connect();

  for (const char sent : std::string_view("4006381333931\r5901234123457\r")) {
    model.receive(static_cast<std::uint8_t>(sent));
    port.poll(); // the port keeps it until somebody reads
  }

  vtr::fixed_buffer_pool<64, 2> buffers;
  std::optional<int> taken;
  vtr::start_detached(sell_one(scanner, buffers, taken));
  for (int look = 0; !taken && look < 100; ++look) {
    model.step(); // the beep goes out
    port.poll();
  }
  std::printf("%d of 2 codes\n", taken.value_or(-1));
}
