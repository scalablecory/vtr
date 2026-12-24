// A strobe light that flashes every 10 ms, and measures how late each flash comes.
#include <algorithm>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace x86 = vtr::x86_64;

vtr::task<void> flash(vtr::exec::executor& executor) {
  vtr::time::instant due = executor.now();
  long long latest = 0;
  int early = 0;
  for (int i = 0; i < 100; ++i) {
    due = due + vtr::time::milliseconds(10);
    co_await executor.sleep_until(due);
    // The lamp goes on here.
    const long long late = (executor.now() - due).ns;
    early += late < 0;
    latest = std::max(latest, late);
  }
  x86::print("strobe: 100 flashes, %d too early\n", early);
  x86::print("strobe: the latest was %lld us late\n", latest / 1000);
}

void strobe() {
  x86::tsc_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  x86::idle_source idle; // stops the processor until the next interrupt
  vtr::exec::run(executor, flash(executor), idle);
}
