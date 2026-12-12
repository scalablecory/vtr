// Host test of the console's formatter (console.cpp built for the host): formatting into a
// buffer touches no port, and format(nullptr, 0, ...) only counts (the size query). A port
// access here would be a privileged instruction in user mode and kill the test.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vtr/testing/testing.hpp>
#include <vtr/x86_64/x86_64.hpp>

using namespace vtr;

TEST_CASE("console: format writes into its buffer and truncates with a NUL") {
  char buf[32];
  CHECK_EQ(x86_64::format(buf, sizeof buf, "x=%d %s %x", 42, "ok", 0xbeefu), 12u);
  CHECK(std::strcmp(buf, "x=42 ok beef") == 0);
  char small[5];
  CHECK_EQ(x86_64::format(small, sizeof small, "%d", 123456), 4u);
  CHECK(std::strcmp(small, "1234") == 0);
}

TEST_CASE("console: the h, hh, j and t lengths read the argument printf passes") {
  // Phase 7 review: h and j were unknown, so "%hu" printed "%h" and lost the argument
  // order, and "%jd" of a 64-bit value read 32 bits.
  char buf[64];
  const short s = -2;
  const unsigned char c = 200;
  const std::intmax_t big = -(std::intmax_t{1} << 40);
  const std::ptrdiff_t d = -(std::ptrdiff_t{1} << 33);
  x86_64::format(buf, sizeof buf, "%hd %hhu %jd %td %hx", s, c, big, d, 0x12345);
  CHECK(std::strcmp(buf, "-2 200 -1099511627776 -8589934592 2345") == 0);
}

// (time_tsc lives in the same header and needs only RDTSC, unprivileged.)
TEST_CASE("tsc: a calibration whose stalls fail gives 0, not a garbage frequency") {
  // Phase 7 review: Stall's status was ignored, so a failing Stall timed nothing and the
  // TSC ran at a tiny "frequency".
  CHECK_EQ(x86_64::time_tsc([](std::uint64_t) { return false; }), 0u);
  // One that waits a while and still fails (a millisecond, not ten): timing it would give
  // a frequency a tenth of the real one, in range and wrong.
  CHECK_EQ(x86_64::time_tsc([](std::uint64_t) {
             const std::uint64_t t0 = x86_64::cpu::rdtsc();
             while (x86_64::cpu::rdtsc() - t0 < 2'000'000) {
             }
             return false;
           }),
           0u);
  // A stall that succeeds: a busy wait of about 10 ms of TSC. A preemption around it
  // stretches what is timed (it failed so on a loaded machine, 2026-12-10, and again with
  // five tries at load 57, 2026-12-11), so the least of up to 200 tries counts, stopping
  // at the first in range (at most about 6 s).
  std::uint64_t hz = UINT64_MAX;
  for (int i = 0; i < 200 && hz >= 2'100'000'000u; ++i)
    hz = std::min(hz, x86_64::time_tsc([](std::uint64_t) {
                    const std::uint64_t t0 = x86_64::cpu::rdtsc();
                    while (x86_64::cpu::rdtsc() - t0 < 20'000'000) {
                    }
                    return true;
                  }));
  CHECK(hz >= 2'000'000'000u && hz < 2'100'000'000u);
}

TEST_CASE("console: format(nullptr, 0) counts without writing anywhere") {
  // Phase 7 review: a null buffer meant "the serial port", so the size query wrote to COM1.
  CHECK_EQ(x86_64::format(nullptr, 0, "x=%d", 42), 0u);
}
