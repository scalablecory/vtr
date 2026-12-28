// Model of the RP2350's tick generators (datasheet 8.5), of TIMER0 and the watchdog, for tests
// and examples on a host. Not for images. The generators of the other blocks and the COUNT
// registers are not here: an access to one is counted in `unknown`.
#pragma once

#include <cstdint>
#include <vtr/rp2350/timer.hpp>

namespace vtr::rp2350::testing {

// One generator: a tick every `cycles` cycles of the reference clock.
struct tick_generator {
  bool on = false;
  bool dead = false; // set by a test: it never starts
  std::uint32_t cycles = 0;

  // Ticks in a second, of a reference clock at `ref_hz`.
  [[nodiscard]] std::uint64_t hz(std::uint64_t ref_hz) const noexcept {
    return on && !dead && cycles != 0 ? ref_hz / cycles : 0;
  }
};

// The block, as reads and writes at an offset in it.
struct ticks_model {
  tick_generator timer0, watchdog;
  unsigned unknown = 0;

  [[nodiscard]] std::uint32_t read(std::uint32_t offset) noexcept {
    const auto [of, reg] = find(offset);
    if (of == nullptr || reg != ticks_regs::ctrl) {
      ++unknown;
      return 0;
    }
    return of->on ? ticks_regs::ctrl_enable | (of->dead ? 0 : ticks_regs::ctrl_running) : 0;
  }
  void write(std::uint32_t offset, std::uint32_t value) noexcept {
    const auto [of, reg] = find(offset);
    if (of != nullptr && reg == ticks_regs::ctrl)
      of->on = (value & ticks_regs::ctrl_enable) != 0;
    else if (of != nullptr && reg == ticks_regs::cycles)
      of->cycles = value;
    else
      ++unknown;
  }

private:
  struct place {
    tick_generator* of;
    std::uint32_t reg;
  };
  [[nodiscard]] place find(std::uint32_t offset) noexcept {
    constexpr std::uint32_t size = ticks_regs::timer1 - ticks_regs::timer0;
    const std::uint32_t reg = offset % size, base = offset - reg;
    return {base == ticks_regs::timer0     ? &timer0
            : base == ticks_regs::watchdog ? &watchdog
                                           : nullptr,
            reg};
  }
};

} // namespace vtr::rp2350::testing
