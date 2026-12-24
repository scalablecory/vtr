// A door alarm: a switch in the door raises an interrupt, and in between the chip sleeps.
#include <vtr/coro/task.hpp>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/time/time.hpp>

namespace cm = vtr::cortex_m;

constexpr unsigned door_line = 3; // the interrupt that the switch's pin raises

vtr::task<void> alarm(vtr::exec::interrupt_source& interrupts) {
  for (int opened = 1; opened <= 3; ++opened) {
    co_await interrupts.wait(door_line);
    cm::print("door: opened %d\n", opened);
  }
}

// Stands for the people: it raises the switch's interrupt, one a second.
vtr::task<void> people(vtr::exec::executor& executor) {
  for (int i = 0; i < 3; ++i) {
    co_await executor.sleep_for(vtr::time::seconds(1));
    cm::self_interrupt(door_line);
  }
}

vtr::task<void> house(vtr::exec::executor& executor, vtr::exec::interrupt_source& interrupts) {
  vtr::exec::task_scope tasks(executor);
  tasks.spawn(alarm(interrupts));
  tasks.spawn(people(executor));
  co_await tasks.join();
}

void watch_door() {
  cm::timer_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::exec::interrupt_source interrupts(executor);
  cm::set_interrupt_sink(&interrupts);
  cm::idle_source idle; // WFI until the next interrupt or deadline
  vtr::exec::run(executor, house(executor, interrupts), idle, interrupts);
  const cm::interrupt_counts woken = cm::interrupts_taken();
  cm::print("door: %u interrupts of the clock, %u of the switch\n", unsigned(woken.timer),
            unsigned(woken.device));
}
