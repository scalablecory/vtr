// rp1_gpio_test's rig: the Pi 5's shape (fixture.hpp) brought up, the GPIO model attached,
// the three blocks claimed and a bank built over them, and the loop that drives a task by
// polling the bank. Shared by rp1_gpio_test's files.
#pragma once

#include "fixture.hpp"
#include "gpio_model.hpp"

#include <cstdlib>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/rp1/gpio.hpp>

namespace rp1_tests {

using gmodel = gpio_model<model>;
using bank_t = vtr::rp1::gpio_bank<window, true>;
using plain_bank = vtr::rp1::gpio_bank<window, false>;

// Polls `b` until `t` ends, at most `max_polls` times; true if it ended.
template <class B>
bool drive(B& b, vtr::task<void> t, int max_polls = 1000) {
  struct hook_t : vtr::detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](vtr::detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  vtr::start_detached(std::move(t), &hook);
  for (int i = 0; i < max_polls && !hook.done; ++i)
    b.poll();
  return hook.done;
}

inline vtr::rp1::gpio_blocks<window> blocks_of(chip& c) {
  auto r = vtr::rp1::claim_gpio(c);
  if (!r)
    std::abort(); // the chip is brought up just before: a claim cannot fail
  return std::move(*r);
}

// A started chip, the GPIO model and a bank of kind B (3.3 V unless given).
template <class B = bank_t>
struct rig {
  explicit rig(const gmodel::options& opts = {},
               vtr::rp1::bank_voltage voltage = vtr::rp1::bank_voltage::v3_3)
      : started(fx.bring_up(ch).has_value()), gm(fx.rp1, opts), bank(blocks_of(ch), voltage) {}
  fixture fx;
  chip ch;
  bool started;
  gmodel gm;
  B bank;
  // Nothing reached an unmodelled block or offset, and every access was 32 bits.
  [[nodiscard]] bool clean() const {
    return fx.rp1.unmodelled == 0 && fx.rp1.faults == 0 && gm.unknown == 0 &&
           gm.read_only_writes == 0 && gm.reserved_selects == 0 && gm.overvolted == 0;
  }
};

} // namespace rp1_tests
