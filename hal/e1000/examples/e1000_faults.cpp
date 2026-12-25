// A card's bad days: a program that is too slow, a cable that comes and goes, a card that is taken
// out of the machine, and one that does not start.
#include "card_bench.hpp"

#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/link_change.hpp>

namespace {

using vtr::time::seconds;

// guide: cable
// Tells when the cable is pulled out and plugged in. For every card that knows it.
template <class Card>
vtr::task<void> watch_cable(Card& card, vtr::exec::executor& time, vtr::io::cancel_token stop) {
  while (const auto in = co_await vtr::io::link_change(card, time, stop))
    std::printf("%2d s: the cable is %s\n", static_cast<int>(time.now().ns / 1'000'000'000),
                *in ? "in" : "out");
}

vtr::task<void> count_frames(bench& on, vtr::io::cancel_token stop, int& frames) {
  vtr::lease buffer = on.buffers.try_acquire();
  while (true) {
    auto got = co_await on.card.receive(std::move(buffer), stop);
    if (!got.status)
      co_return;
    ++frames;
    buffer = std::move(got.buffer);
  }
}

vtr::task<void> bad_day(bench& on) {
  int frames = 0;
  try {
    on.card.start(on.pc.place(0), {.interrupt = on.pc.line(0)});
    for (int i = 0; i < 300; ++i) // they come while the program does something else
      on.pc.wire_frame(60);
    vtr::io::cancel_source stop;
    co_await vtr::exec::when_any(stop, watch_cable(on.card, on.time, stop.token()),
                                 count_frames(on, stop.token(), frames));
  } catch (const vtr::failure& failed) {
    std::printf("after %d frames: %s\n", frames, failed.what());
  }
}
// guide: end

} // namespace

int main() {
  bench on;
  // guide: hands
  on.world.after(seconds(3), [&] { on.pc.unplug_cable(); });
  on.world.after(seconds(7), [&] { on.pc.plug_cable(); });
  on.world.after(seconds(12), [&] { on.pc.pull(0); }); // the card itself
  on.run(bad_day(on));
  on.run(bad_day(on)); // the slot is empty
  on.pc.plug(0);
  on.pc.card(0).opts().reset_sticks = true; // and the card that comes back is broken
  on.run(bad_day(on));
  // guide: end
}
