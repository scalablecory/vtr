// A greenhouse on a Raspberry Pi without an operating system. The program looks at its
// thermometer once a second, and has a bug. A start-up calls greenhouse() once the machine is
// set up; platforms/aarch64-kernel's is booted with it.
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/time/time.hpp>

// guide: greenhouse
namespace a64 = vtr::aarch64;

struct thermometer {
  volatile int celsius;
};

vtr::task<void> watch(vtr::exec::executor& executor, const thermometer* sensor) {
  for (int second = 1; second <= 3; ++second) {
    co_await executor.sleep_for(vtr::time::seconds(1));
    const unsigned long long alarms = a64::interrupts_taken().timer;
    a64::print("second %d, timer interrupts: %llu\n", second, alarms);
  }
  a64::print("%d degrees\n", sensor->celsius); // the bug: is there a thermometer?
}

void greenhouse(const thermometer* sensor) {
  a64::counter_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  a64::idle_source idle; // stops the processor until the next interrupt
  vtr::exec::run(executor, watch(executor, sensor), idle);
}
// guide: end
