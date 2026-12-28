// What the computer adds to a program that sleeps: one wait with its alarm and its wake, and one
// turn of a task that toggles a lamp. The simulated board's own work is part of both.
#include <vtr/bench/bench.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>

using namespace vtr;

namespace {

struct rig {
  pico2::testing::sim_pico board{};
  pico2::basic_computer<pico2::testing::sim_pico::chip_type, decltype(auto(pico2::led))> computer{
      board.chip(), pico2::led};
  rig() { (void)computer.start(); }
};

task<void> blink(exec::executor& time, auto& lamp, std::uint64_t times) {
  for (std::uint64_t n = 0; n < times; ++n) {
    lamp.toggle();
    co_await time.sleep_for(time::milliseconds(1));
  }
}

} // namespace

BENCHMARK("pico2: wait() for a millisecond (with the simulated board)", n) {
  rig r;
  for (std::uint64_t i = 0; i < n; ++i)
    r.computer.wait(r.computer.clock().now() + time::milliseconds(1));
  bench::do_not_optimize(r.board.sleeps);
}

BENCHMARK("pico2: a turn of a blinking task (with the simulated board)", n) {
  rig r;
  r.computer.run(blink(r.computer.time(), r.computer[pico2::led], n));
  bench::do_not_optimize(r.board.sleeps);
}

VTR_BENCH_MAIN
