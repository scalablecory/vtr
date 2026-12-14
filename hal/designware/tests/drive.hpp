// Drives a task against a designware controller and its register model in virtual time.
// Polled: poll the driver until it makes no progress, then move the model's clock to the
// next thing due (the model's next bus event or the driver's next_due()), and again.
// Interrupt-driven: poll only while the model's interrupt output is high or the driver's
// next_due() has come, counting the polls, so a test shows the interrupt alone moves the
// transfer. Shared by designware's tests.
#pragma once

#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/time/time.hpp>

namespace designware_tests {

struct done_hook : vtr::detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](vtr::detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

// What a run took.
struct run_stats {
  unsigned polls = 0;      // poll() calls
  unsigned irq_polls = 0;  // of them, made because the interrupt was high
  unsigned idle_irqs = 0;  // polls with the interrupt high that changed nothing in the model
};

template <class Driver, class Model>
bool settle_once(Driver& d, Model& m, bool interrupts, run_stats& s) {
  const bool irq = m.irq();
  const bool due = m.clock.t >= d.next_due();
  if (!interrupts || irq || due) {
    ++s.polls;
    if (irq && !due)
      ++s.irq_polls;
    if (d.poll())
      return true;
  }
  vtr::time::instant next = m.next_due();
  if (const vtr::time::instant dd = d.next_due(); dd < next)
    next = dd;
  if (next == vtr::time::instant::max())
    return false;
  if (next <= m.clock.t) {
    if (interrupts && m.irq()) {
      ++s.idle_irqs; // the line stays high with nothing for the driver: a storm
      if (s.idle_irqs > 1000)
        return false;
    }
    next = m.clock.t + vtr::time::nanoseconds(1);
  }
  m.advance_to(next);
  return true;
}

template <class Driver, class Model>
bool drive(Driver& d, Model& m, vtr::task<void> t, bool interrupts = false,
           run_stats* out_stats = nullptr, int max_steps = 400000) {
  done_hook hook;
  run_stats s;
  vtr::start_detached(std::move(t), &hook);
  for (int i = 0; i < max_steps && !hook.done; ++i)
    if (!settle_once(d, m, interrupts, s))
      break;
  if (out_stats != nullptr)
    *out_stats = s;
  return hook.done;
}

} // namespace designware_tests
