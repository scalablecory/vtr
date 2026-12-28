// The RP2350's 64-bit system timers, TIMER0 and TIMER1 (datasheet 12.8), and the tick
// generators that drive them (8.5).
//
// A timer counts either ticks of its tick generator (clk_ref divided by CYCLES, 8.5) or,
// new on the RP2350, every clk_sys cycle (SOURCE.CLK_SYS, Table 1353). The GPSDO HAT counts
// clk_sys: with clk_sys locked to the OCXO the count is the board's epoch at 6.67 ns.
//
// The count is read through TIMERAWH and TIMERAWL, which do not latch (12.8.4.1): the
// latching pair TIMELR/TIMEHR is torn when an interrupt handler reads it between the two
// halves of a thread's read. The high word is read before and after the low word; when
// they differ a carry happened between the reads and the pair is read again.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::rp2350 {

namespace timer_regs { // Table 1338
struct timehw : regs::reg<0x000, std::uint32_t, regs::access::wo> {};
struct timelw : regs::reg<0x004, std::uint32_t, regs::access::wo> {};
struct timehr : regs::reg<0x008, std::uint32_t, regs::access::ro> {};
struct timelr : regs::reg<0x00c, std::uint32_t, regs::access::ro> {};
inline constexpr std::uint32_t alarm0 = 0x010; // + 4 * n, n < 4
struct armed : regs::reg<0x020, std::uint32_t, regs::access::w1c> {};
struct timerawh : regs::reg<0x024, std::uint32_t, regs::access::ro> {};
struct timerawl : regs::reg<0x028, std::uint32_t, regs::access::ro> {};
struct dbgpause : regs::reg<0x02c, std::uint32_t, regs::access::rw> {};
struct pause : regs::reg<0x030, std::uint32_t, regs::access::rw> {};
struct locked : regs::reg<0x034, std::uint32_t, regs::access::rw> {};
struct source : regs::reg<0x038, std::uint32_t, regs::access::rw> {}; // 1: clk_sys
struct intr : regs::reg<0x03c, std::uint32_t, regs::access::w1c> {};
struct inte : regs::reg<0x040, std::uint32_t, regs::access::rw> {};
struct intf : regs::reg<0x044, std::uint32_t, regs::access::rw> {};
struct ints : regs::reg<0x048, std::uint32_t, regs::access::ro> {};
} // namespace timer_regs

namespace ticks_regs { // Table 649: CTRL, CYCLES, COUNT per generator, 12 bytes apart
inline constexpr std::uint32_t timer0 = 0x018, timer1 = 0x024, watchdog = 0x030;
inline constexpr std::uint32_t ctrl = 0, cycles = 4, count = 8;
inline constexpr std::uint32_t ctrl_enable = 1u << 0, ctrl_running = 1u << 1;
} // namespace ticks_regs

// The tick generator of TIMER0, TIMER1 or the watchdog: a tick every `cycles` clk_ref cycles (1
// to 511, Table 651). False if `cycles` is out of range or the generator did not report RUNNING.
template <regs::bus B>
bool start_timer_tick(B bus, std::uint32_t generator, std::uint32_t cycles) noexcept {
  if (cycles < 1 || cycles > 511)
    return false;
  bus.template write<std::uint32_t>(generator + ticks_regs::ctrl, 0);
  bus.template write<std::uint32_t>(generator + ticks_regs::cycles, cycles);
  bus.template write<std::uint32_t>(generator + ticks_regs::ctrl, ticks_regs::ctrl_enable);
  for (unsigned i = 0; i < max_polls; ++i)
    if (bus.template read<std::uint32_t>(generator + ticks_regs::ctrl) & ticks_regs::ctrl_running)
      return true;
  return false;
}

template <regs::bus B>
class timer {
public:
  enum class source : std::uint8_t { tick = 0, clk_sys = 1 };

  explicit timer(B bus) noexcept : r_(bus) {}

  // What the timer counts. The count is not reset: a change of source is a change of
  // rate from the next count on.
  void set_source(source s) noexcept {
    r_.template write<timer_regs::source>(static_cast<std::uint32_t>(s));
  }
  // Debug pause off: a debugger halting a core does not stop the epoch.
  void run_through_debug() noexcept { r_.template write<timer_regs::dbgpause>(0); }

  // The 64-bit count. A carry between the two halves shows as a changed high word and the
  // pair is read again; the high word changes once in 2^32 counts (28.6 s at 150 MHz), so
  // the second pair is consistent, and a third read is never needed unless the bus
  // stalls for 2^32 counts. If it does, the newer high word with a low word of 0 is
  // returned: a value the counter held between the reads.
  [[nodiscard]] std::uint64_t count() noexcept {
    std::uint32_t hi = r_.template read<timer_regs::timerawh>().raw();
    for (int i = 0;; ++i) {
      const std::uint32_t lo = r_.template read<timer_regs::timerawl>().raw();
      const std::uint32_t hi2 = r_.template read<timer_regs::timerawh>().raw();
      if (hi2 == hi)
        return (std::uint64_t{hi} << 32) | lo;
      if (i == 2)
        return std::uint64_t{hi2} << 32;
      hi = hi2;
    }
  }

  // What arming an alarm did.
  enum class alarm_state : std::uint8_t {
    refused, // no such alarm (0 to 3)
    armed,   // the alarm fires (sets its INTR bit) when the low word equals `at`
    passed,  // the low word was at or past `at` when the alarm was written: the alarm
             // matches on equality only (Table 1338), so the caller treats it as fired
  };
  // Alarm `n` fires when the count's low word reaches `at`, at most 2^31 - 1 counts ahead;
  // its earlier interrupt is cleared first. The count is read after the write, so an
  // alarm written too late is reported as passed (and disarmed) rather than firing after
  // the low word wraps.
  alarm_state arm(unsigned n, std::uint32_t at) noexcept {
    if (n > 3)
      return alarm_state::refused;
    r_.template write<timer_regs::intr>(1u << n);
    r_.bus().template write<std::uint32_t>(timer_regs::alarm0 + 4 * n, at);
    const std::uint32_t lo = r_.template read<timer_regs::timerawl>().raw();
    if (static_cast<std::int32_t>(lo - at) >= 0 && !fired(n)) {
      r_.template write<timer_regs::armed>(1u << n);
      return alarm_state::passed;
    }
    return alarm_state::armed;
  }
  void disarm(unsigned n) noexcept {
    if (n < 4)
      r_.template write<timer_regs::armed>(1u << n);
  }
  [[nodiscard]] bool fired(unsigned n) noexcept {
    return n < 4 && (r_.template read<timer_regs::intr>().raw() & (1u << n)) != 0;
  }
  void acknowledge(unsigned n) noexcept {
    if (n < 4)
      r_.template write<timer_regs::intr>(1u << n);
  }
  void enable_interrupt(unsigned n, bool on) noexcept {
    if (n > 3)
      return;
    if (on)
      set_bits<timer_regs::inte>(r_.bus(), 1u << n);
    else
      clear_bits<timer_regs::inte>(r_.bus(), 1u << n);
  }

private:
  regs::block<B> r_;
};

} // namespace vtr::rp2350
