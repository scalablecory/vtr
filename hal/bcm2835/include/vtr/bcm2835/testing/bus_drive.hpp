// Drives a task against a polled bcm2835 driver and its register model in virtual time:
// poll the driver until it makes no progress, then move the model's clock to the next
// thing due (the model's next bus event or the driver's bound), and again, until the task
// ends. For every driver here with a poll() and a next_due(), and its model (BSC, SPI0, the
// AUX SPIs, DMA, PWM, PCM). A program that includes it links coro. Not for images.
#pragma once

#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835::testing {

// The hook of a detached task: `done` says that the task ended. It must outlive the task.
struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

// Moves the driver and the model on until nothing is due; false if that is never.
template <class Driver, class Model>
bool settle_once(Driver& driver, Model& model) {
  if (driver.poll())
    return true;
  time::instant due = model.next_due();
  if (const time::instant bound = driver.next_due(); bound < due)
    due = bound;
  if (due == time::instant::max())
    return false;
  if (due < model.clock.t)
    due = model.clock.t;
  model.advance_to(due);
  return true;
}

// Runs `work` to its end; false when it did not end within `max_steps`, or nothing was left
// that would move it on.
template <class Driver, class Model>
bool drive(Driver& driver, Model& model, task<void> work, int max_steps = 200000) {
  done_hook hook;
  start_detached(std::move(work), &hook);
  for (int i = 0; i < max_steps && !hook.done; ++i)
    if (!settle_once(driver, model))
      break;
  return hook.done;
}

// Runs the driver and model until nothing more is due (or max_steps).
template <class Driver, class Model>
void settle(Driver& driver, Model& model, int max_steps = 200000) {
  for (int i = 0; i < max_steps; ++i)
    if (!settle_once(driver, model))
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
line_run drive_on_line(Driver& driver, Model& model, Line line, task<void> work,
                       unsigned max_polls = 20000, time::duration latency = {}) {
  done_hook hook;
  line_run run;
  start_detached(std::move(work), &hook);
  unsigned high = 0;
  while (!hook.done && run.polls < max_polls) {
    if (line() || driver.next_due() <= model.clock.t) {
      ++run.polls;
      if (latency.ns != 0)
        model.advance_to(model.clock.t + latency);
      high = !driver.poll() && line() ? high + 1 : 0;
      run.stuck_high = high > run.stuck_high ? high : run.stuck_high;
      if (high > 100)
        break;
      continue;
    }
    time::instant due = model.next_due();
    if (const time::instant bound = driver.next_due(); bound < due)
      due = bound;
    if (due == time::instant::max())
      break;
    model.advance_to(due);
  }
  run.done = hook.done;
  return run;
}

} // namespace vtr::bcm2835::testing
