// Target program (decision 0246, proposed): it is not built, and `e1000::card`, `io::link_change`
// and the simulated PC do not exist yet.
//
// Tells when the cable of a PC's network card is plugged in or pulled out, and counts what comes
// over it meanwhile.
#include <cstdio>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/e1000/card.hpp>
#include <vtr/e1000/igb.hpp>
#include <vtr/e1000/testing/sim_pc.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/world.hpp>

namespace e1000 = vtr::e1000;

// Works for every card that can say whether its cable is in.
vtr::task<void> watch_cable(auto& card, auto& time, vtr::io::cancel_token stop, auto print) {
  print("the cable is %s\n", card.link_up() ? "in" : "out");
  while (const auto in = co_await vtr::io::link_change(card, time, stop))
    print("the cable is %s\n", *in ? "in" : "out");
}

vtr::task<void> count_frames(auto& card, vtr::buffer_pool& buffers, vtr::io::cancel_token stop,
                             int& frames) {
  vtr::lease buffer = buffers.try_acquire();
  while (true) {
    auto got = co_await card.receive(std::move(buffer), stop);
    if (!got.status)
      co_return;
    ++frames;
    buffer = std::move(got.buffer);
  }
}

vtr::task<void> pause(auto& time, vtr::time::duration how_long, vtr::io::cancel_token stop) {
  (void)co_await time.sleep_for(how_long, stop);
}

// `line` is the message that the card sends when a frame has come.
vtr::task<void> test_socket(auto& pc, auto& card, auto& time, vtr::buffer_pool& buffers,
                            vtr::machine::msi_message line, vtr::time::duration how_long,
                            auto print) {
  int frames = 0;
  try {
    card.start(pc.first(e1000::is_card<e1000::igb_chip>), {.interrupt = line});
    vtr::io::cancel_source stop;
    const auto until = stop.token();
    co_await vtr::exec::when_any(stop, watch_cable(card, time, until, print),
                                 count_frames(card, buffers, until, frames),
                                 pause(time, how_long, until));
  } catch (const vtr::failure& e) {
    print("%s\n", e.what());
  }
  print("%d frames\n", frames);
}

int main() {
  using vtr::time::seconds;
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{2048}; // the card keeps 255 of them while it runs
  e1000::testing::sim_pc<e1000::igb_chip> pc(world);
  e1000::card<e1000::igb_chip, decltype(pc)> card(pc, buffers);
  const auto test = [&] {
    vtr::exec::run(time,
                   test_socket(pc, card, time, buffers, pc.line(0), seconds(10), &std::printf),
                   world, pc, card);
  };
  test(); // there is no such card
  pc.add({.link = true});
  world.after(seconds(2), [&] { pc.unplug_cable(); });
  world.after(seconds(5), [&] { pc.plug_cable(); });
  world.after(seconds(6), [&] { pc.wire_frame(60); });
  test();
}
// this machine has no card of this kind
// 0 frames
// the cable is in
// the cable is out
// the cable is in
// 1 frames
