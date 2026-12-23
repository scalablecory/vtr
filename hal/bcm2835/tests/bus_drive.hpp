// Drives a task against a polled bcm2835 driver and its register model in virtual time:
// poll the driver until it makes no progress, then move the model's clock to the next
// thing due (the model's next bus event or the driver's bound), and again, until the task
// ends. Shared by the bus tests (BSC, SPI0, the AUX SPIs, DMA, PWM, PCM).
#pragma once

#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835::model {

struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

// Moves the driver and the model on until nothing is due; false if that is never.
template <class Driver, class Model>
bool settle_once(Driver& d, Model& m) {
  if (d.poll())
    return true;
  time::instant due = m.next_due();
  if (const time::instant dd = d.next_due(); dd < due)
    due = dd;
  if (due == time::instant::max())
    return false;
  if (due < m.clock.t)
    due = m.clock.t;
  m.advance_to(due);
  return true;
}

template <class Driver, class Model>
bool drive(Driver& d, Model& m, task<void> t, int max_steps = 200000) {
  done_hook hook;
  start_detached(std::move(t), &hook);
  for (int i = 0; i < max_steps && !hook.done; ++i)
    if (!settle_once(d, m))
      break;
  return hook.done;
}

// Runs the driver and model until nothing more is due (or max_steps).
template <class Driver, class Model>
void settle(Driver& d, Model& m, int max_steps = 200000) {
  for (int i = 0; i < max_steps; ++i)
    if (!settle_once(d, m))
      return;
}

// How an interrupt-driven run went: whether its task ended, how often the driver was
// polled, and the most polls in a row that made no progress with the line still high (a
// level line the driver does not release would fire for ever).
struct line_run {
  bool done = false;
  unsigned polls = 0, stuck_high = 0;
};

// As drive(), but the way a composition with interrupts runs a driver: poll() is called
// only while `line()` is high or when next_due() has come (a submission makes it due), and
// time moves on otherwise. `latency` passes between either and the poll.
template <class Driver, class Model, class Line>
line_run drive_on_line(Driver& d, Model& m, Line line, task<void> t, unsigned max_polls = 20000,
                       time::duration latency = {}) {
  done_hook hook;
  line_run run;
  start_detached(std::move(t), &hook);
  unsigned high = 0;
  while (!hook.done && run.polls < max_polls) {
    if (line() || d.next_due() <= m.clock.t) {
      ++run.polls;
      if (latency.ns != 0)
        m.advance_to(m.clock.t + latency);
      high = !d.poll() && line() ? high + 1 : 0;
      run.stuck_high = high > run.stuck_high ? high : run.stuck_high;
      if (high > 100)
        break;
      continue;
    }
    time::instant due = m.next_due();
    if (const time::instant dd = d.next_due(); dd < due)
      due = dd;
    if (due == time::instant::max())
      break;
    m.advance_to(due);
  }
  run.done = hook.done;
  return run;
}

} // namespace vtr::bcm2835::model
