// One of the chip's timers as the program's clock (decision 0243, item 14):
//
//   rp2350::timer_clock clock(timer, 150'000'000);
//   exec::executor time{time::clock_ref(clock)};
//
// The timer runs before (timer.hpp: `set_source(clk_sys)` counts every cycle of the
// processor's clock, a tick generator divides it), and the number says how often it counts in
// a second. A change of that rate makes the time wrong from then on.
//
// It is a time::clock, and a serial_bus::delay as well, which `i2c_master` wants. It has no
// alarm: a loop that sleeps needs one of its own (`timer::arm`).
#pragma once

#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/time/tick_scale.hpp>
#include <vtr/time/time.hpp>

namespace vtr::rp2350 {

// The time since the timer began to count, and a pause that holds the core.
template <regs::bus B>
class timer_clock {
public:
  // `count_hz` is not 0.
  timer_clock(const timer<B>& counter, std::uint32_t count_hz) noexcept
      : counter_(counter), scale_(scale_of(count_hz)) {}

  // Since the timer began to count.
  [[nodiscard]] time::instant now() noexcept {
    return {static_cast<std::int64_t>(scale_.to_ns(counter_.count()))};
  }
  // Holds the core for `microseconds` at least, and for ever when the timer stands still (its
  // clock has died, or a debugger holds a core): only a watchdog ends that.
  void wait_us(std::uint32_t microseconds) noexcept {
    const time::instant end = now() + time::microseconds(microseconds);
    while (now() < end) {
    }
  }

private:
  static time::tick_scale scale_of(std::uint32_t hz) noexcept {
    VTR_ASSERT(hz != 0);
    return time::tick_scale::from_hz(hz);
  }
  timer<B> counter_;
  time::tick_scale scale_;
};

} // namespace vtr::rp2350
