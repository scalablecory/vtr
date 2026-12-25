// The BCM2835-family on-chip temperature sensor (`brcm,bcm2835-thermal`,
// `brcm,bcm2837-thermal`; 0x7e212000, two words). No public manual covers it: the layout is
// the one its device tree binding names and QEMU models (hw/misc/bcm2835_thermal.c), with
// Linux's bcm2835_thermal as the behavioural reference for its start-up:
//   CTL  0x00  PWRDN (0), RSTB (1: out of reset), CTRL (4:2), EN_INT (5), DIRECT (6),
//              CLR_INT (7), THOLD (17:8), RSTDELAY (25:18), REGULEN (26)
//   STAT 0x04  DATA (9:0), VALID (10), INTERRUPT (11)
// A reading is linear in DATA: millicelsius = offset + slope * DATA, the coefficients the
// tree's thermal zone gives (`coefficients = <slope offset>`). They differ by SoC: Linux's
// bcm2835.dtsi and bcm2836.dtsi have <(-538) 407000>, its bcm2837.dtsi <(-538) 412000>.
//
// The firmware normally starts the sensor (RSTB set at boot); init() starts it only when
// it is still in reset, as Linux does: CTRL 1, RSTDELAY 0xfe and REGULEN, then RSTB in a
// second write. read() waits for VALID at most thermal_max_polls reads.
//
// Its clock is CPRMAN's TSENS generator (from the oscillator; 1.92 MHz on QEMU); the
// sensor's interrupt (THOLD, EN_INT) is wired nowhere the tree says, so it is not used.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/regs/regs.hpp>

namespace vtr::bcm2835 {

namespace thermal_regs {
inline constexpr std::uint32_t ctl = 0x00, stat = 0x04;
inline constexpr std::uint32_t pwrdn = 1u << 0, rstb = 1u << 1, ctrl_shift = 2, rstdelay_shift = 18,
                               regulen = 1u << 26;
inline constexpr std::uint32_t data_mask = 0x3ffu, valid = 1u << 10;
} // namespace thermal_regs

inline constexpr unsigned thermal_max_polls = 10'000;

// What a count of DATA means. No default: another SoC's are 5 degrees off.
struct thermal_coefficients {
  std::int32_t slope;  // millicelsius per count of DATA
  std::int32_t offset; // millicelsius at DATA 0
};
// `brcm,bcm2835-thermal` and `brcm,bcm2836-thermal`, then `brcm,bcm2837-thermal`.
inline constexpr thermal_coefficients thermal_bcm2835{.slope = -538, .offset = 407'000};
inline constexpr thermal_coefficients thermal_bcm2837{.slope = -538, .offset = 412'000};

enum class thermal_error : std::uint8_t {
  not_valid, // STAT's VALID stayed clear for thermal_max_polls reads
};

// What happened, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(thermal_error why) noexcept {
  switch (why) {
  case thermal_error::not_valid:
    return "the chip's thermometer has no reading: is it switched on?";
  }
  return "unknown error";
}

template <regs::bus B>
class thermal {
public:
  thermal(B bus, thermal_coefficients k) noexcept : bus_(bus), k_(k) {}

  // Starts the sensor if it is still in reset (or powered down); true if this call
  // started it, false if the firmware had.
  bool init() noexcept {
    const std::uint32_t c = bus_.template read<std::uint32_t>(thermal_regs::ctl);
    if ((c & thermal_regs::rstb) && !(c & thermal_regs::pwrdn))
      return false;
    const std::uint32_t v = (1u << thermal_regs::ctrl_shift) |
                            (0xfeu << thermal_regs::rstdelay_shift) | thermal_regs::regulen;
    bus_.template write<std::uint32_t>(thermal_regs::ctl, v);
    bus_.template write<std::uint32_t>(thermal_regs::ctl, v | thermal_regs::rstb);
    return true;
  }
  // The temperature in millicelsius, once STAT holds a valid conversion.
  std::expected<std::int32_t, thermal_error> read() noexcept {
    for (unsigned i = 0; i < thermal_max_polls; ++i) {
      const std::uint32_t s = bus_.template read<std::uint32_t>(thermal_regs::stat);
      if (s & thermal_regs::valid)
        return convert(s & thermal_regs::data_mask);
    }
    ++timeouts_;
    return std::unexpected(thermal_error::not_valid);
  }
  // DATA (10 bits) as millicelsius under the coefficients. In 64 bits: no coefficient
  // pair the tree can carry overflows it.
  [[nodiscard]] std::int32_t convert(std::uint32_t data) const noexcept {
    const std::int64_t mc =
        std::int64_t{k_.offset} + std::int64_t{k_.slope} * (data & thermal_regs::data_mask);
    return mc > INT32_MAX ? INT32_MAX : mc < INT32_MIN ? INT32_MIN : static_cast<std::int32_t>(mc);
  }
  [[nodiscard]] std::uint64_t timeouts() const noexcept { return timeouts_; }
  [[nodiscard]] const thermal_coefficients& coefficients() const noexcept { return k_; }

private:
  B bus_;
  thermal_coefficients k_;
  std::uint64_t timeouts_ = 0;
};

} // namespace vtr::bcm2835
