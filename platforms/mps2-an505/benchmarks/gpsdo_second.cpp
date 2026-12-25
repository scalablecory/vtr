// What a locked second of a gpsdo::clock, and of an ensemble_clock of three receivers beside
// it, costs a Cortex-M33 whose doubles are software, and how much stack each takes. Under
// QEMU's `-icount shift=0` the board's clock moves on by 1 ns for each instruction, so the ns
// printed are instructions (the README has the command). Without that option they are the
// emulator's time and mean little.
#include <cstddef>
#include <cstdint>

#include <vtr/fmath/sqrt.hpp>
#include <vtr/gpsdo/clock.hpp>
#include <vtr/gpsdo/ensemble_clock.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/timebase/units.hpp>

#include "locked_board.hpp"

extern "C" std::uint32_t __stack_bottom[]; // link.ld

namespace {
using namespace vtr;

constexpr unsigned seconds = 1000;
constexpr std::uint32_t unused = 0x5afe'5afe;

// Marks the stack below the caller, and says afterwards how far down it was written.
class stack_mark {
public:
  [[gnu::noinline]] stack_mark() : from_(static_cast<std::uint32_t*>(__builtin_frame_address(0))) {
    // 256 bytes for this function's own frame.
    for (volatile std::uint32_t* word = __stack_bottom; word < from_ - 64; ++word)
      *word = unused;
  }
  [[gnu::noinline]] std::size_t used() const {
    const volatile std::uint32_t* word = __stack_bottom;
    while (word < from_ && *word == unused)
      ++word;
    return static_cast<std::size_t>(from_ - word) * sizeof *word;
  }

private:
  std::uint32_t* from_;
};

void report(const char* what, std::int64_t total, unsigned n) {
  platform::print("%-28s %8llu\n", what, static_cast<unsigned long long>(total) / n);
}
} // namespace

int vtr::platform::app_main() noexcept {
  platform::clock clock;

  // What reading the clock twice adds to each span below.
  std::int64_t reading = 0;
  for (unsigned i = 0; i < seconds; ++i) {
    const auto from = clock.now();
    reading += (clock.now() - from).ns;
  }

  // The stack is the most that a call took from the first one on, the counts are those of
  // seconds in which nothing starts.
  const stack_mark for_clock;
  static gpsdo::testing::locked_board board;
  const std::size_t clock_stack = for_clock.used();
  const stack_mark for_ensemble;
  static gpsdo::ensemble_clock<3> all({.members = {gpsdo::receiver{.jitter = timebase::ns(5)},
                                                   gpsdo::receiver{.jitter = timebase::ns(6)},
                                                   gpsdo::receiver{.jitter = timebase::ns(20)}}});
  std::int64_t alone = 0, together = 0;
  for (unsigned i = 0; i < 200 + seconds; ++i) {
    const gpsdo::clock_reading first = board.next();
    const gpsdo::clock_reading three[] = {
        first, {.caught = board.caught(1)}, {.caught = board.caught(2)}};
    const auto start = clock.now();
    board.run(first);
    const auto half = clock.now();
    all.second(board.own(), three);
    const auto end = clock.now();
    if (i >= 200) {
      alone += (half - start).ns;
      together += (end - half).ns;
    }
  }
  const std::size_t ensemble_stack = for_ensemble.used();

  volatile double value = 2;
  const auto start = clock.now();
  for (unsigned i = 0; i < seconds; ++i)
    value = fmath::sqrt(value + i);
  const std::int64_t roots = (clock.now() - start).ns;

  report("clock, one second", alone - reading, seconds);
  report("ensemble_clock<3>, besides", together - reading, seconds);
  report("fmath::sqrt and an addition", roots, seconds);
  report("clock, bytes of stack", static_cast<std::int64_t>(clock_stack), 1);
  report("ensemble_clock<3>, the same", static_cast<std::int64_t>(ensemble_stack), 1);
  const bool ok = board.own().status().mode == gpsdo::mode::lock && all.trusts(0) &&
                  all.trusts(1) && all.trusts(2);
  platform::print(ok ? "gpsdo second ok\n" : "gpsdo second FAILED\n");
  return ok ? 0 : 1;
}
