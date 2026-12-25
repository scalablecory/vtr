// A board on which a gpsdo::clock has the lock, for programs that measure what a second of it
// costs: gpsdo_bench.cpp beside it, and platforms/mps2-an505/benchmarks/gpsdo_second.cpp.
#pragma once

#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/gpsdo/clock.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::gpsdo::testing {

// The quartz runs as the DAC pulls it, and every pulse is caught a count or two off.
class locked_board {
public:
  locked_board() {
    for (int i = 0; i < 4000; ++i)
      run(next());
    VTR_ASSERT(clock_.status().mode == mode::lock);
  }
  // One second goes by: what the first receiver gives the clock.
  clock_reading next() {
    const double pull = (static_cast<double>(dac_) - 32767.5) / 32767.5 * 1e-7;
    counts_ += 240e6 * (1 + pull + 2e-8); // the quartz itself is 20 parts in 10^9 fast
    ++second_;
    return {.caught = caught(0), .name = timebase::instant::from_seconds(second_)};
  }
  // The count at a receiver's pulse of this second.
  std::uint64_t caught(std::int64_t receiver) const {
    const std::int64_t off = (second_ * 7 + receiver * 3) % 5 - 2;
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(counts_) + off) & 0xffff'ffff;
  }
  void run(const clock_reading& seen) {
    clock_.second(seen, [this](std::int64_t code) { dac_ = code; });
  }
  const gpsdo::clock& own() const { return clock_; }

private:
  gpsdo::clock clock_{
      {.quartz = quartz::ovenized,
       .receiver = {.jitter = timebase::ns(5)},
       .timer_hz = 240'000'000,
       .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)}}};
  std::int64_t dac_ = 32768;        // the DAC's code
  double counts_ = 0;               // of the timer, since the start
  std::int64_t second_ = 1'000'000; // the name of the last pulse
};

} // namespace vtr::gpsdo::testing
