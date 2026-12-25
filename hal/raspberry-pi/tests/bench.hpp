// A simulated Pi with a program's loop on it, for the tests of its card slot and its USB port.
#pragma once

#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/testing/sim_pi.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

namespace pi_tests {

using namespace vtr;
using io::testing::thrown;

using sim_chip = raspberry_pi::testing::sim_pi<sim::world>;
using board_type = sim_chip::board_type;
using interrupt_source = exec::basic_interrupt_source<raspberry_pi::testing::interrupt_gate>;

// How a call ended: the code (nothing: it returned), the kind that was thrown, and its words.
struct ended {
  std::optional<errc> code{};
  thrown kind = thrown::none;
  std::string words{};
};
template <class Call>
ended end_of(Call call) {
  ended how;
  try {
    call();
  } catch (const failure& e) {
    how = {e.code(), io::testing::kind_of(e), e.what()};
  }
  return how;
}

// The Pi, its board and the program's loop. `Part` is a card_slot or a usb_port, whose interrupt
// is `which`.
template <template <class> class Part>
struct bench {
  explicit bench(raspberry_pi::interrupt which, const raspberry_pi::testing::sim_options& how = {})
      : chip(world, how) {
    chip.bind(which, interrupts, 0);
  }
  ~bench() {
    part.shutdown();
    for (const char* broken : chip.slot.violations)
      std::fprintf(stderr, "  the driver of the card slot broke a rule: %s\n", broken);
    for (const char* broken : chip.usb.violations)
      std::fprintf(stderr, "  the USB driver broke a rule: %s\n", broken);
    CHECK(chip.slot.violations.empty());
    CHECK(chip.usb.violations.empty());
    CHECK(chip.card.violations.empty());
    CHECK_EQ(chip.slot.s.faults() + chip.usb.s.faults() + chip.pins.s.faults() +
                 chip.mailbox.s.faults(),
             0u);
    CHECK_EQ(chip.strange, 0u);
    CHECK_EQ(chip.mappings.live, 0);
  }
  bench(const bench&) = delete;
  bench& operator=(const bench&) = delete;

  ended start() {
    return end_of([this] { part.start(); });
  }
  void run(task<void> work) {
    exec::on_line line(interrupts, 0, part);
    exec::run(time, std::move(work), world, chip, interrupts, line);
  }
  task<void> sleep(time::duration t) { co_await io::pause_until(time, time.now() + t, {}); }

  sim::world world{};
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  sim_chip chip;
  board_type board{raspberry_pi::pi3, time, chip.board()};
  interrupt_source interrupts{time};
  Part<board_type> part{board};
};

} // namespace pi_tests
