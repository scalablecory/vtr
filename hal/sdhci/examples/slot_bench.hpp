// The bench of the examples: a card slot and a card, both models, and a clock that is only a
// number.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sdhci/sdhci.hpp>
#include <vtr/sdhci/testing/sim_sdhci.hpp> // the model: only a bench needs it
#include <vtr/time/time.hpp>

// The slot's controller as a register model, with a card in it.
struct slot_model {
  vtr::sd::testing::sim_card card;
  vtr::sdhci::testing::sim_sdhci<> chip{card};

  explicit slot_model(vtr::sd::testing::card_options o = {.blocks = 131072}) : card(o) {} // 64 MB
  void pull_card() { chip.inserted = false, card.removed = true; }
  void put_card() {
    card.power_cycle();
    chip.inserted = true, card.removed = false;
  }
  bool poll() { return chip.step(); } // the chip works while the program waits
};

// Time on the bench. The loop calls `wait` when there is nothing to do until the next timer, and
// it is that late at once. Without a timer, `until` is instant::max(). With something to do, each
// turn of the loop takes a microsecond.
struct bench_clock {
  vtr::time::instant time{};
  vtr::time::instant now() const noexcept { return time; }
  bool poll() noexcept {
    time += vtr::time::microseconds(1);
    return false;
  }
  void wait(vtr::time::instant until) noexcept {
    if (until != vtr::time::instant::max() && until > time)
      time = until;
  }
};

// A program's side of the slot.
struct bench {
  using driver = vtr::sdhci::host<vtr::sdhci::testing::sim_sdhci<>::space::bus_type>;

  slot_model& slot;
  bench_clock clock{};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  driver host{};

  bool start() { return host.init(slot.chip.bus(), vtr::time::clock_ref(clock)).has_value(); }
  void run(vtr::task<void> work) { vtr::exec::run(loop, std::move(work), clock, slot, host); }
};
