// The BCM2835 clock manager (CPRMAN, `brcm,bcm2835-cprman`, 0x7e101000; the BCM2836 and
// BCM2837 have the same one): the PLLs the firmware sets up, read; the per-peripheral clock
// generators, read and (those the ARM owns) programmed.
//
// Sources. The general-purpose clocks' registers (CM_GPnCTL, CM_GPnDIV) are in the BCM2835
// ARM Peripherals manual (6.3), and the PCM and PWM clocks are the same generator (the
// manual's errata). The other generators' offsets and divider widths, and the PLL and PLL
// channel registers (A2W), are in no public manual: they are as the device tree binding's
// clock indexes, Linux's clk-bcm2835 and QEMU's model (hw/misc/bcm2835_cprman.c) have them,
// used here as behavioural references only.
//
// A generator: CTL holds SRC (bits 3:0), ENAB (4), KILL (5), BUSY (7), MASH (10:9) and the
// password 0x5a in 31:24 (a write without it is ignored); DIV holds a divisor whose integer
// part starts at bit 12 (DIVI) with a fraction below it (DIVF; 12 bits on the GP, PCM and
// PWM clocks, fewer or none on others). The output is source * 4096 / DIV. The manual's
// rules, followed by set_rate(): never change SRC, MASH or DIV while BUSY is set; stop the
// generator (ENAB 0) and wait for BUSY to clear first; never assert ENAB in the same write
// that changes the others. With MASH n the integer divisor must be at least 1, 2, 3 or 5
// (n = 0..3), and MASH 0 ignores the fraction.
//
// A PLL's rate is xosc * (NDIV + FRAC / 2^20) / PDIV, doubled when its ANA1 prescaler bit
// is set; a PLL channel's is the PLL's / DIV (DIV 0 is 256) / a fixed divider. A PLL that
// is powered down (CTRL PWRDN) or in reset (CM_PLLx ANARST), or a disabled channel, gives
// 0. The PLLs belong to the firmware: this driver never writes them.
//
// Bounded waits: BUSY is polled at most cprman_max_polls times; a generator that does not
// stop is reported (clock_error::busy) with nothing written after the stop request.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/regs/regs.hpp>

namespace vtr::bcm2835 {

namespace cprman_regs {
inline constexpr std::uint32_t password = 0x5a000000u;
inline constexpr std::uint32_t src_mask = 0xfu, enab = 1u << 4, kill = 1u << 5, busy = 1u << 7,
                               mash_shift = 9, mash_mask = 3u << 9;
inline constexpr std::uint32_t pll_pwrdn = 1u << 16, pll_anarst = 1u << 8;
inline constexpr std::uint32_t channel_disable = 1u << 8;
} // namespace cprman_regs

inline constexpr unsigned cprman_max_polls = 100'000;

// A generator's source (SRC). The peripheral generators' table; the VPU's ("core") differs
// from 4 up (PLLA core, PLLC core 0, PLLD core, PLLH aux, PLLC core 1, PLLC core 2).
enum class clock_source : std::uint8_t {
  gnd = 0,
  osc = 1,
  testdebug0 = 2,
  testdebug1 = 3,
  plla = 4,     // PLLA's peripheral channel (core: PLLA core)
  pllc = 5,     // PLLC's peripheral channel (core: PLLC core 0)
  plld = 6,     // PLLD's peripheral channel (core: PLLD core)
  hdmi_aux = 7, // PLLH's aux channel
};

enum class pll_id : std::uint8_t { a, b, c, d, h };

// A PLL's registers: CM_PLLx, A2W_PLLx_CTRL, A2W_PLLx_ANA1 and A2W_PLLx_FRAC, and the
// prescaler bit in ANA1.
struct pll_desc {
  pll_id id;
  std::uint32_t cm, ctrl, ana1, frac, prediv_bit;
};
namespace plls {
inline constexpr pll_desc a{pll_id::a, 0x104, 0x1100, 0x1014, 0x1200, 1u << 14};
inline constexpr pll_desc b{pll_id::b, 0x170, 0x11e0, 0x10f4, 0x12e0, 1u << 14};
inline constexpr pll_desc c{pll_id::c, 0x108, 0x1120, 0x1034, 0x1220, 1u << 14};
inline constexpr pll_desc d{pll_id::d, 0x10c, 0x1140, 0x1054, 0x1240, 1u << 14};
inline constexpr pll_desc h{pll_id::h, 0x110, 0x1160, 0x1074, 0x1260, 1u << 11};
} // namespace plls

// A PLL channel: its PLL, its A2W register, the fixed divider after DIV.
struct pll_channel_desc {
  pll_desc pll;
  std::uint32_t reg;
  std::uint32_t fixed_divider = 1;
};
namespace pll_channels {
inline constexpr pll_channel_desc plla_core{plls::a, 0x1400}, plla_per{plls::a, 0x1500};
inline constexpr pll_channel_desc pllb_arm{plls::b, 0x13e0};
inline constexpr pll_channel_desc pllc_core0{plls::c, 0x1620}, pllc_core1{plls::c, 0x1420},
    pllc_core2{plls::c, 0x1320}, pllc_per{plls::c, 0x1520};
inline constexpr pll_channel_desc plld_core{plls::d, 0x1440}, plld_per{plls::d, 0x1540};
inline constexpr pll_channel_desc pllh_aux{plls::h, 0x1360};
} // namespace pll_channels

enum class clock_parents : std::uint8_t { periph, core, osc_only };

// A clock generator: CTL's offset (DIV is the next word), the widths of DIVI and DIVF,
// which source table it uses, and whether the ARM may program it (the firmware owns the
// VPU's, which every other clock and the SDRAM hang from).
struct clock_desc {
  std::uint32_t ctl;
  std::uint8_t int_bits, frac_bits;
  clock_parents parents = clock_parents::periph;
  bool arm_owned = true;
};
namespace clocks {
inline constexpr clock_desc gp0{0x70, 12, 12}, gp1{0x78, 12, 12}, gp2{0x80, 12, 12};
inline constexpr clock_desc pcm{0x98, 12, 12}, pwm{0xa0, 12, 12};
inline constexpr clock_desc uart{0xf0, 10, 12}, emmc{0x1c0, 4, 8};
inline constexpr clock_desc tsens{0xe0, 5, 0, clock_parents::osc_only};
inline constexpr clock_desc timer{0xe8, 6, 12, clock_parents::osc_only};
inline constexpr clock_desc vpu{0x08, 12, 8, clock_parents::core, false};
} // namespace clocks

enum class clock_error : std::uint8_t {
  invalid_argument, // a rate of 0, a desc whose widths are impossible, a bad MASH
  unsupported,      // the firmware owns the generator, or the source is not one it takes
  no_source,        // the source runs at 0 Hz (its PLL is down, its channel off)
  out_of_range,     // the divisor needed is past DIVI's range for that MASH
  busy,             // the generator did not stop within cprman_max_polls polls
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(clock_error why) noexcept {
  switch (why) {
  case clock_error::invalid_argument:
    return "a clock cannot have this rate or these settings";
  case clock_error::unsupported:
    return "this clock belongs to the firmware, or cannot be made from that source";
  case clock_error::no_source:
    return "the source of the clock is switched off";
  case clock_error::out_of_range:
    return "the clock cannot be made so slow or so fast from its source";
  case clock_error::busy:
    return "the clock did not stop in time to be changed";
  }
  return "unknown error";
}

// A generator's state as its registers hold it.
struct clock_state {
  clock_source source = clock_source::gnd;
  bool enabled = false, busy = false;
  std::uint8_t mash = 0;
  std::uint32_t divisor = 0; // DIVI.DIVF as 12.12 fixed point (bits 23:0 of DIV)
};

template <regs::bus B>
class cprman {
public:
  // `osc_hz`: the crystal (the tree's `clocks` of the cprman node: 19.2 MHz on the Pi 1-3).
  cprman(B bus, std::uint32_t osc_hz) noexcept : bus_(bus), osc_(osc_hz) {}

  [[nodiscard]] std::uint32_t osc_hz() const noexcept { return osc_; }

  // --- the PLLs (read only) ---------------------------------------------------------------
  [[nodiscard]] std::uint64_t pll_rate(const pll_desc& p) noexcept {
    const std::uint32_t ctrl = read(p.ctrl);
    if ((ctrl & cprman_regs::pll_pwrdn) || (read(p.cm) & cprman_regs::pll_anarst))
      return 0;
    const std::uint64_t pdiv = (ctrl >> 12) & 7u;
    if (pdiv == 0)
      return 0;
    std::uint64_t ndiv = ctrl & 0x3ffu, fdiv = read(p.frac) & 0xfffffu;
    if (read(p.ana1) & p.prediv_bit) {
      ndiv *= 2;
      fdiv *= 2;
    }
    // At most 19.2e6-class crystals times 2^31: inside 64 bits.
    return (std::uint64_t{osc_} * ((ndiv << 20) + fdiv) / pdiv) >> 20;
  }
  [[nodiscard]] std::uint64_t channel_rate(const pll_channel_desc& c) noexcept {
    const std::uint32_t v = read(c.reg);
    if (v & cprman_regs::channel_disable)
      return 0;
    const std::uint64_t div = (v & 0xffu) == 0 ? 256 : (v & 0xffu);
    return pll_rate(c.pll) / (div * c.fixed_divider);
  }
  // A source's rate under a parent table.
  [[nodiscard]] std::uint64_t source_rate(clock_source s, clock_parents parents) noexcept {
    if (s == clock_source::osc)
      return osc_;
    if (parents == clock_parents::osc_only)
      return 0;
    const bool core = parents == clock_parents::core;
    switch (s) {
    case clock_source::plla:
      return channel_rate(core ? pll_channels::plla_core : pll_channels::plla_per);
    case clock_source::pllc:
      return channel_rate(core ? pll_channels::pllc_core0 : pll_channels::pllc_per);
    case clock_source::plld:
      return channel_rate(core ? pll_channels::plld_core : pll_channels::plld_per);
    case clock_source::hdmi_aux:
      return channel_rate(pll_channels::pllh_aux);
    default:
      return 0; // ground, the test/debug inputs
    }
  }

  // --- generators -------------------------------------------------------------------------
  [[nodiscard]] clock_state state(const clock_desc& c) noexcept {
    const std::uint32_t ctl = read(c.ctl);
    clock_state s;
    s.source = static_cast<clock_source>(ctl & cprman_regs::src_mask);
    s.enabled = (ctl & cprman_regs::enab) != 0;
    s.busy = (ctl & cprman_regs::busy) != 0;
    s.mash = static_cast<std::uint8_t>((ctl & cprman_regs::mash_mask) >> cprman_regs::mash_shift);
    s.divisor = read(c.ctl + 4) & 0xffffffu;
    return s;
  }
  // The generator's output in Hz: 0 when it is stopped, its source is off or its divisor
  // is 0. With MASH 0 the fraction does not count.
  [[nodiscard]] std::uint64_t rate(const clock_desc& c) noexcept {
    const clock_state s = state(c);
    if (!s.enabled || s.source > clock_source::hdmi_aux)
      return 0;
    std::uint32_t div = s.divisor & width_mask(c);
    if (s.mash == 0)
      div &= ~0xfffu;
    if (div == 0)
      return 0;
    return source_rate(s.source, c.parents) * 4096 / div;
  }

  // The divisor (12.12) the generator would use for `hz` from a source of `source_hz`, as
  // DIV can hold it with that MASH: the nearest at the generator's fraction width (the
  // nearest integer with MASH 0). Refused out of DIVI's range or below MASH's minimum.
  [[nodiscard]] static std::expected<std::uint32_t, clock_error>
  divisor_for(const clock_desc& c, std::uint64_t source_hz, std::uint32_t hz,
              std::uint8_t mash) noexcept {
    if (hz == 0 || mash > 3 || c.int_bits == 0 || c.int_bits > 12 || c.frac_bits > 12)
      return std::unexpected(clock_error::invalid_argument);
    if (source_hz == 0)
      return std::unexpected(clock_error::no_source);
    const std::uint32_t step = mash == 0 ? 4096u : 1u << (12 - c.frac_bits);
    const std::uint64_t exact = (source_hz * 4096 + hz / 2) / hz; // 12.12, nearest
    const std::uint64_t div = (exact + step / 2) / step * step;
    static constexpr std::uint32_t min_divi[4] = {1, 2, 3, 5};
    const std::uint64_t divi = div >> 12;
    if (divi < min_divi[mash] || divi > (1u << c.int_bits) - 1)
      return std::unexpected(clock_error::out_of_range);
    return static_cast<std::uint32_t>(div);
  }

  // Programs the generator to `hz` (as near as its divisor allows) from `source`, with MASH
  // `mash` (0: integer divisor; 1 to 3: noise-shaped fractional divisor). Stops it, waits
  // for BUSY to clear, writes DIV, then SRC and MASH, then ENAB in a write of its own. The
  // rate it runs at, or why not (nothing is written when refused before the stop).
  std::expected<std::uint64_t, clock_error> set_rate(const clock_desc& c, clock_source source,
                                                     std::uint32_t hz,
                                                     std::uint8_t mash = 0) noexcept {
    if (!c.arm_owned)
      return std::unexpected(clock_error::unsupported);
    if (source > clock_source::hdmi_aux || source == clock_source::gnd ||
        source == clock_source::testdebug0 || source == clock_source::testdebug1 ||
        (c.parents == clock_parents::osc_only && source != clock_source::osc))
      return std::unexpected(clock_error::unsupported);
    const std::uint64_t from = source_rate(source, c.parents);
    const auto div = divisor_for(c, from, hz, mash);
    if (!div)
      return std::unexpected(div.error());
    if (auto s = stop(c); !s)
      return std::unexpected(s.error());
    write(c.ctl + 4, *div);
    const std::uint32_t ctl =
        static_cast<std::uint32_t>(source) | (std::uint32_t{mash} << cprman_regs::mash_shift);
    write(c.ctl, ctl);
    write(c.ctl, ctl | cprman_regs::enab);
    const std::uint32_t used = mash == 0 ? *div & ~0xfffu : *div;
    return from * 4096 / used;
  }
  // Stops the generator (ENAB 0) and waits for BUSY to clear; busy if it does not.
  std::expected<void, clock_error> stop(const clock_desc& c) noexcept {
    if (!c.arm_owned)
      return std::unexpected(clock_error::unsupported);
    const std::uint32_t ctl = read(c.ctl);
    if (ctl & cprman_regs::enab)
      write(c.ctl, ctl & ~cprman_regs::enab & 0x00ffffffu);
    for (unsigned i = 0; i < cprman_max_polls; ++i)
      if ((read(c.ctl) & cprman_regs::busy) == 0)
        return {};
    ++timeouts_;
    return std::unexpected(clock_error::busy);
  }
  // Generators that did not stop within the bound.
  [[nodiscard]] std::uint64_t timeouts() const noexcept { return timeouts_; }

private:
  static std::uint32_t width_mask(const clock_desc& c) noexcept {
    const std::uint32_t frac = ((1u << c.frac_bits) - 1) << (12 - c.frac_bits);
    return (((1u << c.int_bits) - 1) << 12) | frac;
  }
  std::uint32_t read(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void write(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(off, cprman_regs::password | (v & 0x00ffffffu));
  }
  B bus_;
  std::uint32_t osc_;
  std::uint64_t timeouts_ = 0;
};

} // namespace vtr::bcm2835
