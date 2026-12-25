// What the object costs over the driver that it is made of: one command to the card and the poll
// that ends it, through card_slot and through sdhci's host at the same registers, and what a loop
// asks of a slot that has nothing to do. The model's steps are part of the first two times.
#include <vtr/bench/bench.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/raspberry_pi/testing/sim_pi.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {
using sim_chip = raspberry_pi::testing::sim_pi<sim::world>;
using slot_type = raspberry_pi::card_slot<sim_chip::board_type>;

struct waiter : sd::request {
  bool done = false;
};
void mark(sd::request& r) noexcept { static_cast<waiter&>(r).done = true; }

struct rig {
  sim::world world{};
  sim::virtual_clock clock{world};
  sim_chip chip{world};
  sim_chip::board_type board{raspberry_pi::pi3, clock, chip.board()};
  slot_type slot{board};
  rig() { slot.start(); }

  template <class Host>
  void command(Host& host) {
    waiter w;
    w.cmd = {0, 0, sd::response_type::none};
    w.on_complete = &mark;
    host.submit(w);
    while (!w.done) {
      chip.slot.step();
      host.poll();
    }
    bench::do_not_optimize(w.status);
  }
};
} // namespace

BENCHMARK("raspberry-pi: a command through card_slot (driver and model)", n) {
  rig r;
  for (std::uint64_t i = 0; i < n; ++i)
    r.command(r.slot);
}

BENCHMARK("raspberry-pi: the same through sdhci's host (driver and model)", n) {
  rig r;
  r.slot.shutdown();
  slot_type::host_type host;
  (void)host.init(r.board.at(raspberry_pi::block::card), r.board.clock(),
                  {.base_clock_hz = 200'000'000, .card_detect_broken = true});
  for (std::uint64_t i = 0; i < n; ++i)
    r.command(host);
  host.shutdown();
}

BENCHMARK("raspberry-pi: next_deadline of a slot with nothing to do", n) {
  rig r;
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(r.slot.next_deadline());
}

VTR_BENCH_MAIN
