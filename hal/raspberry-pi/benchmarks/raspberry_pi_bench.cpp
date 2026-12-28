// What the object costs over the driver that it is made of: one command to the card and the poll
// that ends it, through card_slot and through sdhci's host at the same registers, and what a loop
// asks of a slot that has nothing to do. The model's steps are part of the first two times. Then
// what it costs that a part takes its seat in a computer, and is not named to the loop.
#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/raspberry_pi/computer.hpp>
#include <vtr/raspberry_pi/serial_port.hpp>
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

// A part with nothing to do: what is left is what the loop costs.
struct idle_part {
  std::uint64_t polled = 0;
  bool poll() noexcept {
    ++polled;
    return false;
  }
  [[nodiscard]] time::instant next_deadline() const noexcept { return time::instant::max(); }
};
constexpr std::array part_interrupts{raspberry_pi::usb_interrupt, raspberry_pi::card_interrupt,
                                     raspberry_pi::serial_interrupt};

// What exec::run does in a round in which nothing happened: it polls, and asks how long it may
// sleep.
template <class... Sources>
void round_of(std::uint64_t n, Sources&... sources) {
  const auto due_of = [](auto& source) {
    if constexpr (requires { source.next_deadline(); })
      return source.next_deadline();
    else
      return time::instant::max();
  };
  for (std::uint64_t i = 0; i < n; ++i) {
    bool any = false;
    time::instant due = time::instant::max();
    ((any |= sources.poll()), ...);
    ((due = due_of(sources) < due ? due_of(sources) : due), ...);
    bench::do_not_optimize(any);
    bench::do_not_optimize(due);
  }
}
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

BENCHMARK("raspberry-pi: a round of a computer with three idle parts", n) {
  sim::world world;
  sim_chip chip(world);
  sim_chip::computer_type computer(chip);
  std::array<idle_part, 3> parts;
  std::array<raspberry_pi::seat, 3> seats;
  for (std::size_t at = 0; at < parts.size(); ++at)
    if (!computer.take(seats[at], parts[at], part_interrupts[at]))
      vtr::panic("no interrupt");
  round_of(n, computer);
  bench::do_not_optimize(parts);
}

BENCHMARK("raspberry-pi: the same three, each named to the loop", n) {
  sim::world world;
  exec::executor time{time::clock_ref(world)};
  exec::interrupt_source interrupts(time);
  std::array<idle_part, 3> parts;
  exec::on_line first(interrupts, 0, parts[0]), second(interrupts, 1, parts[1]),
      third(interrupts, 2, parts[2]);
  round_of(n, interrupts, first, second, third);
  bench::do_not_optimize(parts);
}

VTR_BENCH_MAIN
