// Who is on this network? Here the board is a register model, with three machines on its cable.
#include "board_bench.hpp"
#include "who_is_here.hpp"

#include <cstdarg>
#include <cstdio>
#include <vtr/core/failure.hpp>

namespace {

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

vtr::task<void> look_around(bench& on) {
  try {
    const char* wrong = co_await connect(on.card, on.loop);
    if (wrong != nullptr) {
      print("%s\n", wrong);
      co_return;
    }
    const unsigned machines = co_await who_is_here(on.card, on.buffers, on.loop, home, &print);
    print("%u machines\n", machines);
  } catch (const vtr::failure& failed) {
    print("the network controller fails: %s\n", failed.what());
  }
}

} // namespace

int main() {
  vtr::cadence::testing::host_dma dma; // the way the controller reaches memory
  vtr::cadence::testing::sim_gem chip(dma);
  static bench on{.chip = chip, .dma = dma};
  on.cable.hosts = {1, 20, 77};
  if (!on.start()) {
    std::puts("the network controller does not start");
    return 1;
  }
  on.run(look_around(on));

  chip.set_cable(false); // somebody pulls the cable out
  on.run(look_around(on));

  on.card.shutdown(); // `on` outlives the chip that it uses
}
