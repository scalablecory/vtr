// A morning on which things go wrong: the cable is out, the network chip fails for a moment, and
// another time nobody has given it an address.
#include "pi_bench.hpp"
#include "wake.hpp"

#include <cstdio>
#include <vtr/io/error.hpp>

namespace {

int seconds_now(bench& on) { return static_cast<int>(on.loop.now().ns / 1'000'000'000); }

// guide: watch
// Four times a second: has the cable or the chip come or gone?
vtr::task<void> tell_changes(bench& on, vtr::io::cancel_token stop) {
  while (co_await on.loop.sleep_for(vtr::time::milliseconds(250), stop))
    while (const auto now_up = on.socket.card.link_changed())
      std::printf("%2d s: the network is %s\n", seconds_now(on), *now_up ? "back" : "gone");
}
// guide: end

vtr::task<void> morning(bench& on) {
  const bool awake = co_await wake(on.socket, on.buffers, on.loop, on.pc.address);
  std::printf("%2d s: %s\n", seconds_now(on), awake ? "it is awake" : "it does not wake up");
}

// guide: why
// After `wake` found nobody: was it the network's fault?
void tell_why(bench& on) {
  const auto& card = on.socket.card;
  if (!card.ready())
    std::printf("the chip does not start: %s\n", to_string(on.socket.keeper.last_error()).data());
  else if (!card.link_up())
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
    static bench on;
    on.socket.card.use_address({{0xb8, 0x27, 0xeb, 0x12, 0x34, 0x56}});
    // guide: script
    on.pc.starts_in = seconds(12); // an old one
    on.world.after(seconds(3), [] { on.chip.set_cable(false); });
    on.world.after(seconds(6), [] { on.chip.set_cable(true); });
    on.world.after(seconds(8), [] { on.hub.unplug(1); }); // the chip vanishes
    on.world.after(seconds(9), [] { on.hub.plug(1, &on.chip); });
    on.run(bad_morning(on));
    // guide: end
    std::printf("the chip was started %u times\n",
                static_cast<unsigned>(on.socket.keeper.stats().recoveries));
  }
  static bench other; // nobody gives it an address
  other.run(morning(other));
  tell_why(other);
}
