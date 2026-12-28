// The RP2350's watchdog (datasheet 12.9): a countdown that starts the chip anew when a program
// no longer begins it again.
//
//   rp2350::watchdog dog(registers(base::watchdog), registers(base::psm), registers(base::ticks));
//   if (!dog.prepare(12)) ...           // the crystal's 12 MHz, for a microsecond
//   for (;;) {
//     dog.start(8'000'000);             // the chip starts anew when this does not come round
//     ...
//   }
//
// At its end the whole chip goes through its start-up but for the two oscillators (7.3, 7.4):
// the boot ROM begins the program again. **A pin keeps the level that it has at that instant**, and
// drives it on (9.7), until software opens its pad: one that PWM switches stays high or low.
//
// What it does not see: its ticks come from the crystal, through the reference clock (8.5). **When
// the crystal dies the count stops too.** A debugger that holds core 0, which runs the program,
// stops it as well; one that holds core 1 does not.
//
// `Bus` is a regs::bus. Context: any; one core.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/timer.hpp>

namespace vtr::rp2350 {

// 12.9.7, Tables 1358 to 1361.
namespace watchdog_regs {
struct ctrl : regs::reg<0x00, std::uint32_t, regs::access::rw> {};
struct load : regs::reg<0x04, std::uint32_t, regs::access::wo> {};
struct reason : regs::reg<0x08, std::uint32_t, regs::access::ro> {};
// The boot ROM looks here after a reset that was not power-on, and in the power manager's BOOT0: a
// magic number in either has it begin another program than the flash's (5.2.4 and before it).
inline constexpr std::uint32_t scratch4 = 0x1c, powman_boot0 = 0xd0;
inline constexpr std::uint32_t ctrl_enable = 1u << 30;
inline constexpr std::uint32_t ctrl_pause_dbg1 = 1u << 26; // core 1 held by a debugger stops it
inline constexpr std::uint32_t load_most = 0xffffff;
inline constexpr std::uint32_t reason_timer = 1u << 0;
} // namespace watchdog_regs
// The power-on state machine (7.4, Tables 563 to 565): what is forced off, what the watchdog
// resets, and what runs.
namespace psm_regs {
struct frce_off : regs::reg<0x04, std::uint32_t, regs::access::rw> {};
struct wdsel : regs::reg<0x08, std::uint32_t, regs::access::rw> {};
struct done : regs::reg<0x0c, std::uint32_t, regs::access::ro> {};
inline constexpr std::uint32_t proc1 = 1u << 24;
inline constexpr std::uint32_t rosc = 1u << 2, xosc = 1u << 3, everything = 0x1ff'ffff;
} // namespace psm_regs

// The longest time that start() takes, in microseconds: 16.7 s.
inline constexpr std::uint32_t watchdog_max_us = watchdog_regs::load_most;

// The countdown (see the top of this file).
template <regs::bus Bus>
class watchdog {
public:
  // The registers of the watchdog, of PSM and of TICKS (`base`). Writes nothing.
  watchdog(Bus dog, Bus psm, Bus ticks) noexcept : dog_(dog), psm_(psm), ticks_(ticks) {}

  // Stops it, says what it resets, and gives it its microsecond: `cycles` of the reference
  // clock. False when that does not tick; the watchdog would then never end.
  [[nodiscard]] bool prepare(std::uint32_t cycles) noexcept {
    clear_bits<watchdog_regs::ctrl>(dog_,
                                    watchdog_regs::ctrl_enable | watchdog_regs::ctrl_pause_dbg1);
    psm_.template write<std::uint32_t>(psm_regs::wdsel::offset,
                                       psm_regs::everything & ~(psm_regs::rosc | psm_regs::xosc));
    return start_timer_tick(ticks_, ticks_regs::watchdog, cycles);
  }
  // The chip starts anew `microseconds` from now, unless this is called again or stop() is.
  // False for 0 and for more than watchdog_max_us: nothing changes then.
  [[nodiscard]] bool start(std::uint32_t microseconds) noexcept {
    if (microseconds == 0 || microseconds > watchdog_max_us)
      return false;
    dog_.template write<std::uint32_t>(watchdog_regs::load::offset, microseconds);
    set_bits<watchdog_regs::ctrl>(dog_, watchdog_regs::ctrl_enable);
    return true;
  }
  void stop() noexcept { clear_bits<watchdog_regs::ctrl>(dog_, watchdog_regs::ctrl_enable); }

  // Whether the watchdog is why the chip started, which may be the boot ROM's doing: its reboot()
  // uses the watchdog (5.4.8.24). A reset by a debugger or by power clears it.
  [[nodiscard]] bool started_the_chip() noexcept {
    return (dog_.template read<std::uint32_t>(watchdog_regs::reason::offset) &
            watchdog_regs::reason_timer) != 0;
  }

private:
  Bus dog_, psm_, ticks_;
};

} // namespace vtr::rp2350
