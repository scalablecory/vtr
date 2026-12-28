// What the runtime of a Pico 2 program costs, in instructions, on the Cortex-M33 of QEMU's
// mps2-an505: a task that is called and ends, an exception that is thrown and caught, and a copy.
// Under QEMU's `-icount shift=0` its time moves on by 1 ns for each instruction, so a count of
// the timer is 50 of them. The chip's flash and its cache are not in these numbers.
#include <cstdint>
#include <cstring>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pico2/start_error.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>

#include "../tests/an505.hpp"

namespace {

using vtr::platform::print;

an505::text_part serial;

constexpr unsigned times = 1000;
constexpr std::uint32_t instructions_per_count = 50;

// Prints how many instructions one of `times` calls of `what` took.
template <class F>
void measure(const char* name, F&& what) {
  const std::uint32_t before = an505::at(an505::timer_value);
  what();
  const std::uint32_t counts = before - an505::at(an505::timer_value);
  print("%-32s %6u\n", name, static_cast<unsigned>(counts * instructions_per_count / times));
}

vtr::task<unsigned> leaf(unsigned n) { co_return n + 1; }
vtr::task<unsigned> caller() {
  unsigned sum = 0;
  for (unsigned n = 0; n < times; ++n)
    sum += co_await leaf(n);
  co_return sum;
}

// The tasks above wait for no time.
struct no_clock {
  static vtr::time::instant now() noexcept { return {}; }
};
struct nothing_else {
  static bool poll() noexcept { return false; }
  static void wait(vtr::time::instant) noexcept {}
};

} // namespace

int vtr::platform::app_main() noexcept {
  an505::at(an505::timer_reload) = 0xffff'ffff;
  an505::at(an505::timer_value) = 0xffff'ffff;
  an505::at(an505::timer) = 1;

  bool good = true;
  no_clock clock;
  exec::executor time{time::clock_ref(clock)};
  nothing_else rest;
  measure("a task called and ended",
          [&] { good = exec::run(time, caller(), rest) == times * (times + 1) / 2 && good; });

  void (*volatile thrower)() = [] { raise<io_failure>(pico2::start_error::crystal); };
  unsigned caught = 0;
  measure("a failure thrown and caught", [&] {
    for (unsigned n = 0; n < times; ++n) {
      try {
        thrower();
      } catch (const io_failure&) {
        ++caught;
      }
    }
  });
  good = good && caught == times;

  alignas(4) static char from[256], to[256];
  from[255] = 7;
  measure("memcpy of 256 bytes", [&] {
    for (unsigned n = 0; n < times; ++n) {
      std::memcpy(to, from, sizeof to);
      asm volatile("" ::: "memory");
    }
  });
  good = good && to[255] == 7;

  print("runtime bench %s\n", good ? "ok" : "WRONG");
  cortex_m::semihosting_exit(good ? 33 : 35);
}
