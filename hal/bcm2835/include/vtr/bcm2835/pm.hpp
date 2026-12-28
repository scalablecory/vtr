// The BCM2835 power-management block's watchdog, reset and power-off
// (`brcm,bcm2835-pm-wdt`, 0x7e100000). No public datasheet chapter covers it: the layout
// is the one the device tree binding names and QEMU models.
//
// Every write carries the password 0x5a in bits 31:24; the block ignores a write without it. RSTC's
// WRCFG field (bits 5:4) chooses what the watchdog does when WDOG's count (bits 19:0) reaches zero:
// 2 is a full reset. RSTS's partition bits (0, 2, 4, 6, 8, 10) tell the firmware which partition to
// boot after a reset; partition 63 (all six set, 0x555) is the convention for "halt" that the Pi
// firmware, Linux and QEMU follow, so a reset with it powers off.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

namespace pm_regs {
struct rstc : regs::reg<0x1c, std::uint32_t, regs::access::rw> {};
struct rsts : regs::reg<0x20, std::uint32_t, regs::access::rw> {};
struct wdog : regs::reg<0x24, std::uint32_t, regs::access::rw> {};
inline constexpr std::uint32_t password = 0x5a000000u;
inline constexpr std::uint32_t wrcfg_mask = 0x30u, wrcfg_full_reset = 0x20u, reset = 0x102u;
inline constexpr std::uint32_t partition_mask = 0x555u, halt_partition = 0x555u;
inline constexpr std::uint32_t wdog_mask = 0xfffffu;
} // namespace pm_regs

// WDOG counts 65536 ticks a second: Linux's drivers/watchdog/bcm2835_wdt.c, "#define
// SECS_TO_WDOG_TICKS(x) ((x) << 16)". No public manual gives the rate. The count has 20
// bits: 16.0 s at most.
inline constexpr std::uint32_t watchdog_ticks_per_s = 65'536;
inline constexpr std::uint32_t watchdog_max_ticks = pm_regs::wdog_mask;
// The longest time watchdog_start takes: a tick less than 16 seconds.
inline constexpr time::duration watchdog_max =
    time::nanoseconds(std::int64_t{watchdog_max_ticks} * 1'000'000'000 / watchdog_ticks_per_s);

template <regs::bus B>
class pm {
public:
  explicit pm(B bus) noexcept : r_(bus) {}

  // Starts (or restarts: the same call is the keep-alive) the watchdog: a full reset when `after`
  // is over, and less than a tick later, unless called again. False for no time at all and above
  // watchdog_max: nothing is written, so a watchdog that runs keeps its count.
  [[nodiscard]] bool watchdog_start(time::duration after) noexcept {
    if (after <= time::duration{} || after > watchdog_max)
      return false;
    const std::int64_t ticks =
        (after.ns * watchdog_ticks_per_s + (1'000'000'000 - 1)) / 1'000'000'000;
    r_.template write<pm_regs::wdog>(pm_regs::password | static_cast<std::uint32_t>(ticks));
    const std::uint32_t c = r_.template read<pm_regs::rstc>().raw() & ~pm_regs::wrcfg_mask;
    r_.template write<pm_regs::rstc>(pm_regs::password | (c & 0x00ffffffu) |
                                     pm_regs::wrcfg_full_reset);
    return true;
  }
  // Stops it (no reset).
  void watchdog_stop() noexcept {
    r_.template write<pm_regs::rstc>(pm_regs::password | pm_regs::reset);
  }
  // The time left before the reset (0 when stopped or expired). Stopping leaves WDOG's count as it
  // is, so RSTC says whether it runs.
  [[nodiscard]] time::duration watchdog_left() noexcept {
    if ((r_.template read<pm_regs::rstc>().raw() & pm_regs::wrcfg_mask) !=
        pm_regs::wrcfg_full_reset)
      return {};
    const std::int64_t ticks = r_.template read<pm_regs::wdog>().raw() & pm_regs::wdog_mask;
    return time::nanoseconds(ticks * 1'000'000'000 / watchdog_ticks_per_s);
  }
  // Resets the SoC: the watchdog fires after 10 ticks. Booting partition 0.
  void reset() noexcept { fire(0); }
  // Powers off: a reset into the halt partition (the firmware then stops the SoC; QEMU
  // shuts down).
  void power_off() noexcept { fire(pm_regs::halt_partition); }

private:
  void fire(std::uint32_t partition) noexcept {
    const std::uint32_t s = r_.template read<pm_regs::rsts>().raw() & ~pm_regs::partition_mask;
    r_.template write<pm_regs::rsts>(pm_regs::password | (s & 0x00ffffffu) | partition);
    r_.template write<pm_regs::wdog>(pm_regs::password | 10);
    const std::uint32_t c = r_.template read<pm_regs::rstc>().raw() & ~pm_regs::wrcfg_mask;
    r_.template write<pm_regs::rstc>(pm_regs::password | (c & 0x00ffffffu) |
                                     pm_regs::wrcfg_full_reset);
  }
  regs::block<B> r_;
};

} // namespace vtr::bcm2835
