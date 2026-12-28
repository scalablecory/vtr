// A console whose far end stops taking text: after each "nobody reads now" the test's harness
// leaves the pipe unread for 8 s (qemu_run.py --pause-seconds 8, set by every test that runs
// this demo), and QEMU's UART then never says that it has room. The image writes until the
// pipe is full, and checks that only one write waited, for at most 400 ms, and that the
// hundreds after it took next to no time. Once the pipe is read again it says how it went.
// Then nobody reads again, and it panics, which has to end the image although nobody hears
// it. For each board whose UART in QEMU says that it is full; the PL011 and the BCM2835
// mini UART there hold the CPU in the write instead.
#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>

namespace {
using namespace vtr;

// Pipe and UART hold 64 KiB and at most 64 bytes; 128 KiB fills them.
constexpr unsigned writes = 8192;
constexpr char text[] = "0123456789abcde\n";

void wait_until(time::instant when) {
  const platform::clock clock;
  while (clock.now() < when) {
  }
}

struct outcome {
  time::duration longest{}; // the longest write
  unsigned waited = 0;      // the writes that took 20 ms or more
  time::duration after{};   // all the writes behind the first of those
  unsigned count_after = 0;
};

// Writes for as long as nobody reads, four seconds at most: a busy machine may take seconds
// to push the pipe full one port exit at a time, then the writes behind the stall are quick.
outcome fill() {
  const platform::clock clock;
  outcome seen;
  const time::instant end = clock.now() + time::seconds(4);
  for (unsigned i = 0; i < writes && clock.now() < end; ++i) {
    const time::instant from = clock.now();
    platform::write(text, sizeof text - 1);
    const time::duration took = clock.now() - from;
    if (seen.waited != 0) {
      seen.after = seen.after + took;
      ++seen.count_after;
    }
    if (took >= time::milliseconds(20))
      ++seen.waited;
    if (took > seen.longest)
      seen.longest = took;
  }
  return seen;
}
} // namespace

int vtr::platform::app_main() noexcept {
  const platform::clock clock;
  print("console stall: nobody reads now\n");
  const time::instant from = clock.now();
  wait_until(from + time::milliseconds(300)); // the reader has seen that line
  const outcome seen = fill();
  // The reader is back after its 8 s pause, and has read it all.
  wait_until(from + time::seconds(10));
  const bool passed = seen.waited == 1 && seen.longest < time::milliseconds(400) &&
                      seen.count_after >= 500 && seen.after < time::milliseconds(200);
  print("console stall: %u write(s) waited, the longest %lld us; %u after it took %lld us\n",
        seen.waited, static_cast<long long>(seen.longest.ns / 1000), seen.count_after,
        static_cast<long long>(seen.after.ns / 1000));
  if (!passed) {
    print("console stall: FAILED\n");
    return 2;
  }
  print("console stall: ok\nconsole stall: nobody reads now\n");
  wait_until(clock.now() + time::milliseconds(300));
  (void)fill();
  panic("nobody hears this");
}
