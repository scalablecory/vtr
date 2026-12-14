// Drives a task against a designware controller and its register model in virtual time
// (i2c_model.hpp, ssi_model.hpp; vclock.hpp). Polled: poll the driver until it makes no
// progress, then move the model's clock to the next thing due (the model's next bus event or
// the driver's next_due()), and again. Interrupt-driven: poll only while the model's
// interrupt output is high or the driver's next_due() has come, counting the polls, so a test
// shows the interrupt alone moves the transfer. Used by designware's tests and, through the
// endpoint, by RP1's. Not for images.
//
// `Driver` has poll() and next_due(); `Model` has irq(), next_due(), advance_to() and a
// vclock `clock`.
#pragma once

#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware::testing {

// A detached task's end.
struct done_hook : vtr::detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](vtr::detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

// What a run took.
struct run_stats {
  unsigned polls = 0;     // poll() calls
  unsigned irq_polls = 0; // of them, made because the interrupt was high
  unsigned idle_irqs = 0; // steps with the interrupt high that changed nothing in the model
};

// One step: a poll if it is due, else the model's clock moved to the next thing due. False
// when nothing is left to happen, or on an interrupt storm (over 1000 idle steps).
template <class Driver, class Model>
bool settle_once(Driver& driver, Model& model, bool interrupts, run_stats& out_stats) {
  const bool irq = model.irq();
  const bool due = model.clock.at >= driver.next_due();
  if (!interrupts || irq || due) {
    ++out_stats.polls;
    if (irq && !due)
      ++out_stats.irq_polls;
    if (driver.poll())
      return true;
  }
  time::instant next = model.next_due();
  if (const time::instant dd = driver.next_due(); dd < next)
    next = dd;
  if (next == time::instant::max())
    return false;
  if (next <= model.clock.at) {
    if (interrupts && model.irq()) {
      ++out_stats.idle_irqs; // the line stays high with nothing for the driver: a storm
      if (out_stats.idle_irqs > 1000)
        return false;
    }
    next = model.clock.at + time::nanoseconds(1);
  }
  model.advance_to(next);
  return true;
}

// Runs `work` to its end, at most `max_steps` steps; true if it ended.
template <class Driver, class Model>
bool drive(Driver& driver, Model& model, vtr::task<void> work, bool interrupts = false,
           run_stats* out_stats = nullptr, int max_steps = 400000) {
  done_hook hook;
  run_stats s;
  vtr::start_detached(std::move(work), &hook);
  for (int i = 0; i < max_steps && !hook.done; ++i)
    if (!settle_once(driver, model, interrupts, s))
      break;
  if (out_stats != nullptr)
    *out_stats = s;
  return hook.done;
}

} // namespace vtr::designware::testing
