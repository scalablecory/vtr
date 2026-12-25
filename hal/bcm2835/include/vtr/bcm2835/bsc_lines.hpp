// The two wires of a BSC I²C master (bsc.hpp), as the GPIO block sees them:
//
//   pi::bus_lines lines(registers(0x3f20'0000), 2, 3);          // BSC1's SDA and SCL
//   pi::bsc bus(registers(0x3f80'4000), clock, config, lines);
//
// The BSC does not look at its wires. With SDA held low every address seems to be there, and
// every byte that is read is 0. A pin's level can be read whatever its function is, so a
// controller that is given its lines looks at them before it sends a START and after its STOP.
// Nobody may hold one then: a target pulls SDA only while the controller clocks.
//
// On QEMU this must stay off: its GPLEV shows only what the program itself drives, so each
// transaction would be `bus_stuck`.
#pragma once

#include <cstdint>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::bcm2835 {

// The wires of one controller: the GPIO block's bus, and the numbers of the pins that are
// routed to it (pins.hpp). It reads one register, and changes nothing.
template <regs::bus B>
class bus_lines {
public:
  // Both pins are in one half of the bank (0 to 31, or 32 to 53), as each BSC's are.
  bus_lines(B gpio, std::uint32_t sda, std::uint32_t scl) noexcept
      : bus_(gpio), offset_(gpio_regs::level + 4 * (sda / 32)),
        both_(1u << (sda % 32) | 1u << (scl % 32)) {
    VTR_ASSERT(sda < gpio_pin_count && scl < gpio_pin_count && sda / 32 == scl / 32);
  }
  // Both are high: nobody holds one.
  [[nodiscard]] bool idle() noexcept {
    return (bus_.template read<std::uint32_t>(offset_) & both_) == both_;
  }

private:
  B bus_;
  std::uint32_t offset_, both_;
};

// For a controller that does not look: no field, no code.
struct no_lines {};

namespace detail {
// What a controller with lines waits for: that they are high before a START, or after a STOP.
enum class bsc_moment : std::uint8_t { none, before_start, after_stop };
template <class Lines>
struct bsc_watch {
  Lines lines;
  bsc_moment waits = bsc_moment::none;
};
template <>
struct bsc_watch<no_lines> {
  [[no_unique_address]] no_lines lines;
};
} // namespace detail

} // namespace vtr::bcm2835
