// A morning on which things go wrong: the cable is out, the network chip fails for a moment, and
// another time the Pi has no such chip.
#include "pi_bench.hpp"
#include "wake.hpp"

#include <cstdio>
#include <vtr/io/error.hpp>
#include <vtr/io/link_change.hpp>

namespace {

int seconds_now(bench& on) { return static_cast<int>(on.time.now().ns / 1'000'000'000); }

// guide: watch
// Tells when the cable or the chip has come or gone.
vtr::task<void> tell_changes(bench& on, vtr::io::cancel_token stop) {
  while (const auto up = co_await vtr::io::link_change(on.network, on.time, stop))
    std::printf("%2d s: the network is %s\n", seconds_now(on), *up ? "there" : "gone");
}
// guide: end

vtr::task<void> morning(bench& on) {
  const bool awake = co_await wake(on.network, on.buffers, on.time, on.pc.address);
  std::printf("%2d s: %s\n", seconds_now(on), awake ? "it is awake" : "it does not wake up");
}

// guide: why
// After `wake` found nobody: was it the network's fault?
void tell_why(auto& network) {
  if (!network.running())
    std::printf("the network chip does not run: %s\n", to_string(network.last_failure()).data());
  else if (!network.link_up())
    std::puts("no cable, or nothing at its other end");
}
// guide: end

vtr::task<void> bad_morning(bench& on) {
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, morning(on), tell_changes(on, stop.token()));
}

} // namespace

int main() {
  using vtr::time::seconds;
  {
    bench on;
    // guide: script
    on.pc.starts_in = seconds(12); // an old one
    on.world.after(seconds(3), [&] { on.chip.set_cable(false); });
    on.world.after(seconds(6), [&] { on.chip.set_cable(true); });
    on.world.after(seconds(8), [&] { on.hub.unplug(1); }); // the chip vanishes
    on.world.after(seconds(9), [&] { on.hub.plug(1, &on.chip); });
    on.run(bad_morning(on));
    // guide: end
    std::printf("the chip was started %u times\n",
                static_cast<unsigned>(on.network.stats().starts));
  }
  bench other;
  other.hub.unplug(1); // a 3B+ has another chip there
  other.run(morning(other));
  tell_why(other.network);
}
