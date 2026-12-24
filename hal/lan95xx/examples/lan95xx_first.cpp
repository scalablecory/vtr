// Wakes a PC over the network. Here the Raspberry Pi and the PC are models.
#include "pi_bench.hpp"
#include "wake.hpp"

#include <cstdio>

namespace {

vtr::task<void> morning(bench& on, vtr::io::mac_address who) {
  const auto start = on.loop.now();
  if (co_await wake(on.socket, on.buffers, on.loop, who))
    std::printf("it is awake, after %d s\n",
                static_cast<int>((on.loop.now() - start).ns / 1'000'000'000));
  else
    std::puts("it does not wake up");
}

} // namespace

int main() {
  static bench on;
  on.socket.card.use_address({{0xb8, 0x27, 0xeb, 0x12, 0x34, 0x56}}); // the Pi's own

  on.run(morning(on, on.pc.address));
  on.run(morning(on, {{0x02, 0, 0, 0, 0, 0x99}})); // no such PC
}
