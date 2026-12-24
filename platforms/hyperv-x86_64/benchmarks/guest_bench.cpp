// What the hypervisor costs the image, timed in the guest: a read of its clock (the
// reference TSC page) beside one of the CPU's, a hypercall that does nothing, and how late
// the executor resumes a sleeper, which takes the synthetic timer, the halt and the
// interrupt. Fails if the clock runs backwards or a sleeper wakes early.
#include <cstdint>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;

hyperv::page hypercall_code, reference_page, message_page, event_page;

// The fastest of five rounds, in ps for one call.
template <class F>
std::uint64_t ps_per_call(F&& call, unsigned calls) {
  std::uint64_t best = ~0ull;
  for (int round = 0; round < 5; ++round) {
    const auto from = platform::tsc_clock{}.now();
    for (unsigned i = 0; i < calls; ++i)
      call();
    const auto took = platform::tsc_clock{}.now() - from;
    const auto each = static_cast<std::uint64_t>(took.ns) * 1000 / calls;
    best = each < best ? each : best;
  }
  return best;
}

void row(const char* what, std::uint64_t ps) {
  platform::print("%-20s %6llu.%llu ns\n", what, static_cast<unsigned long long>(ps / 1000),
                  static_cast<unsigned long long>(ps % 1000 / 100));
}

struct lateness {
  std::int64_t least = INT64_MAX, most = INT64_MIN, sum = 0;
  int sleeps = 0;
};

task<void> sleep_often(exec::executor& ex, lateness& out) {
  for (; out.sleeps < 1000; ++out.sleeps) {
    const auto due = ex.now() + time::microseconds(200);
    (void)co_await ex.sleep_until(due);
    const std::int64_t late = (ex.now() - due).ns;
    out.least = late < out.least ? late : out.least;
    out.most = late > out.most ? late : out.most;
    out.sum += late;
  }
}

bool bench() {
  const hyperv::features offered = hyperv::require_hyperv();
  hyperv::hypercall_page calls{offered, hypercall_code};
  hyperv::reference_clock clock{offered, reference_page};
  hyperv::synic synic{offered, message_page, event_page};
  hyperv::idle_source idle{offered, clock, synic};
  exec::executor ex{time::clock_ref(clock)};

  auto last = clock.now();
  bool forwards = true;
  row("clock, Hyper-V's", ps_per_call(
                              [&] {
                                const auto now = clock.now();
                                forwards &= now >= last;
                                last = now;
                              },
                              100'000));
  row("clock, the CPU's", ps_per_call([] { (void)platform::tsc_clock{}.now(); }, 100'000));
  // No call has code 0: the host looks at it and refuses.
  row("hypercall", ps_per_call([&] { (void)calls.call(0, 0, 0); }, 2'000));

  lateness late;
  exec::run(ex, sleep_often(ex, late), idle);
  platform::print("sleep of 200 us      late by %lld ns, %lld to %lld\n",
                  static_cast<long long>(late.sum / late.sleeps),
                  static_cast<long long>(late.least), static_cast<long long>(late.most));
  return forwards && late.least >= 0;
}
} // namespace

int vtr::platform::app_main() noexcept {
  try {
    const bool passed = bench();
    print(passed ? "guest bench ok\n" : "guest bench FAILED\n");
    return passed ? 0 : 1;
  } catch (const failure& failed) {
    print("hyperv refused: %s\n", failed.what());
    return 1;
  }
}
