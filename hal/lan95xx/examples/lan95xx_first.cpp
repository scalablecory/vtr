// Wakes a PC over the network. Here the Raspberry Pi and the PC are models.
#include "pi_bench.hpp"
#include "wake.hpp"

#include <cstdio>

namespace {

vtr::task<void> wake_one(bench& on, vtr::io::mac_address who) {
  const auto start = on.time.now();
  if (co_await wake(on.network, on.buffers, on.time, who))
    std::printf("it is awake, after %d s\n",
                static_cast<int>((on.time.now() - start).ns / 1'000'000'000));
  else
    std::puts("it does not wake up");
}

vtr::task<void> morning(bench& on) {
  co_await wake_one(on, on.pc.address);
  co_await wake_one(on, {{0x02, 0, 0, 0, 0, 0x99}}); // no such PC
}

} // namespace

int main() {
  bench on;
  on.run(morning(on));
}
