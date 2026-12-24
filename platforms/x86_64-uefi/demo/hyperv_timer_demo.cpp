// hyperv::idle_source's synthetic timer, which stays armed while the deadline only moves
// later (timer_cases.hpp), under QEMU/KVM's hv-* properties and on a real Hyper-V: it needs
// no device. Also an idle source made after another left its timer armed, and what a write
// of the timer's count and a wait cost there.
#include "timer_cases.hpp"
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>

namespace {
using namespace vtr;
using platform::print;

hyperv::page reference_page, message_page, event_page;

using cases = demo::timer_cases<hyperv::reference_clock, hyperv::idle_source>;

bool timer_behaves(cases timers) {
  bool ok = timers.nearer_after_later();
  ok = timers.early_wake() && ok;
  // A count in the past expires at once, and the expiry leaves the timer disabled.
  ok = timers.early_shot([] { hyperv::msr_access::write(hyperv::reg::timer0_count, 1); }) && ok;
  ok = timers.past() && ok;
  timers.arm(timers.in_ms(500)); // left armed, for the idle source after this one
  return ok;
}

// The tick an earlier idle source left behind is not taken for one this timer holds.
bool starts_unarmed(cases timers) {
  const bool empty = timers.armed == 0;
  bool met = false;
  if (empty) { // else nothing would end the wait
    const auto deadline = timers.in_ms(20);
    timers.idle.wait(deadline);
    const auto late = timers.clock.now() - deadline;
    met = late >= time::duration{} && late < time::milliseconds(100);
  }
  print("timer: a new idle source starts unarmed %d, deadline met %d\n", empty, met);
  return empty && met;
}

// A wait with no deadline halts, though no tick is armed. An expiry the idle source does not
// know of ends it here.
bool sleeps_without_deadline(cases timers) {
  const auto due = timers.in_ms(20);
  timers.armed = 0;
  hyperv::msr_access::write(hyperv::reg::timer0_count, hyperv::timer_count(due));
  timers.idle.wait(time::instant::max());
  const bool slept = timers.clock.now() >= due;
  print("timer: without a deadline it sleeps %d\n", slept);
  return slept;
}

// The mean of a thousand calls, in ns.
template <class F>
void row(const char* what, const hyperv::reference_clock& clock, F call) {
  constexpr int calls = 1000;
  const auto from = clock.now();
  for (int i = 0; i < calls; ++i)
    call(i);
  print("%s: %lld ns\n", what, static_cast<long long>((clock.now() - from).ns / calls));
}

void costs(cases timers) {
  const auto far = timers.in_ms(60'000);
  row("cost: a write of the timer's count", timers.clock,
      [&](int) { hyperv::msr_access::write(hyperv::reg::timer0_count, hyperv::timer_count(far)); });
  timers.arm(far);
  // Each ends at once, for the line raised, and none halts.
  row("cost: a wait whose deadline moved later", timers.clock,
      [&](int i) { timers.arm(far + time::microseconds(i)); });
  row("cost: a wait whose deadline moved nearer", timers.clock,
      [&](int i) { timers.arm(far - time::microseconds(i + 1)); });
}

bool guest() {
  const hyperv::features offered = hyperv::require_hyperv();
  hyperv::reference_clock clock(offered, reference_page);
  hyperv::synic synic(offered, message_page, event_page);
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  bool ok = false;
  {
    hyperv::idle_source idle(offered, clock, synic);
    print("timer: by %s\n", idle.uses_messages() ? "message" : "vector");
    ok = timer_behaves({clock, ex, irq, idle});
  }
  const bool cleared = x86_64::detail::this_core_block()->timer_armed == 0;
  print("timer: a destroyed idle source leaves nothing armed %d\n", cleared);
  // As a source of another kind might leave it.
  x86_64::detail::this_core_block()->timer_armed = hyperv::timer_count(clock.now()) + 10;
  {
    hyperv::idle_source idle(offered, clock, synic);
    ok = starts_unarmed({clock, ex, irq, idle}) && ok;
    ok = sleeps_without_deadline({clock, ex, irq, idle}) && ok;
    costs({clock, ex, irq, idle});
  }
  platform::set_interrupt_sink(nullptr);
  return ok && cleared;
}
} // namespace

int vtr::platform::app_main() noexcept {
  try {
    if (guest()) {
      print("hyperv timer demo ok\n");
      return 0;
    }
    print("hyperv timer demo FAILED\n");
  } catch (const failure& e) {
    print("hyperv refused: %s\n", e.what());
  }
  return 1;
}
