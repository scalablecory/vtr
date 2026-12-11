// The BCM2835 system timer (BCM2835 ARM Peripherals chapter 12): a free-running 64-bit
// counter at 1 MHz and four 32-bit compare channels, each raising an interrupt (GPU
// interrupts 0 to 3, device tree `<1 n>`) when the counter's low word equals it. The
// VideoCore uses channels 0 and 2; channels 1 and 3 are the ARM's.
//
// A second clock and timer source beside the generic timer: it keeps counting where the
// generic timer's rate depends on a prescaler the firmware set.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

namespace system_timer_regs {
struct cs : regs::reg<0x00, std::uint32_t, regs::access::w1c> {}; // match flags M0 to M3
struct clo : regs::reg<0x04, std::uint32_t, regs::access::ro> {};
struct chi : regs::reg<0x08, std::uint32_t, regs::access::ro> {};
inline constexpr std::uint32_t compare = 0x0c; // + 4 * channel
} // namespace system_timer_regs

inline constexpr std::uint64_t system_timer_hz = 1'000'000;

template <regs::bus B>
class system_timer {
public:
  explicit system_timer(B bus) noexcept : r_(bus) {}

  // The 64-bit count. The two halves are read separately: a carry between them shows as
  // a changed high word, and the read is taken again (at most twice more: the high word
  // changes once every 71 minutes).
  [[nodiscard]] std::uint64_t count() noexcept {
    std::uint32_t hi = r_.template read<system_timer_regs::chi>().raw();
    for (int i = 0;; ++i) {
      const std::uint32_t lo = r_.template read<system_timer_regs::clo>().raw();
      const std::uint32_t hi2 = r_.template read<system_timer_regs::chi>().raw();
      if (hi2 == hi || i == 2)
        return (std::uint64_t{hi2} << 32) | (hi2 == hi ? lo : 0);
      hi = hi2;
    }
  }
  [[nodiscard]] time::instant now() noexcept {
    return time::instant{static_cast<std::int64_t>(count() * 1000)};
  }

  // Channel `ch` (1 or 3: the ARM's) matches when the low word reaches `at` (the match
  // flag set, its interrupt raised); its earlier match is cleared first. False for a
  // channel the VideoCore owns.
  bool arm(unsigned ch, std::uint32_t at) noexcept {
    if (ch != 1 && ch != 3)
      return false;
    r_.template write<system_timer_regs::cs>(1u << ch);
    r_.bus().template write<std::uint32_t>(system_timer_regs::compare + 4 * ch, at);
    return true;
  }
  // Arms channel `ch` `us` microseconds from now (at most 2^32 - 1).
  bool arm_after(unsigned ch, std::uint32_t us) noexcept {
    const auto lo = static_cast<std::uint32_t>(count());
    return arm(ch, lo + us);
  }
  [[nodiscard]] bool matched(unsigned ch) noexcept {
    return ch < 4 &&
           (r_.bus().template read<std::uint32_t>(system_timer_regs::cs::offset) & (1u << ch)) != 0;
  }
  // Acknowledges a match (the interrupt stops).
  void clear(unsigned ch) noexcept {
    if (ch < 4)
      r_.template write<system_timer_regs::cs>(1u << ch);
  }

private:
  regs::block<B> r_;
};

// The system timer as a time::clock, over a bus value (an mmio_bus is a pointer).
template <regs::bus B>
struct system_clock {
  B bus;
  [[nodiscard]] time::instant now() const noexcept { return system_timer<B>(bus).now(); }
};

} // namespace vtr::bcm2835
