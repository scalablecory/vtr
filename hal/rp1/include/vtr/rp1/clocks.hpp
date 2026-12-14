// RP1's PLLs and clock generators. The datasheet gives their blocks' addresses (RP1
// Peripherals 2.3.1, Table 2: clocks_main, pll_sys, pll_audio, pll_video; 2.5.6) and the
// tree's shape (2.5: a 50 MHz crystal, three PLLs, dividers with selectable sources; 2.5.2:
// the core PLL's VCO kept at 2 GHz on paper, clk_sys 200 MHz) but not their registers: it
// refers to the Linux RP1 clock driver. The register layout here is the one that driver's
// behaviour shows, and the same design as the RP2040's (RP2040 datasheet 2.17 clock
// generators, 2.18 PLL, whose programming sequence pll_lock follows). Every offset and
// field below is on the README's "To verify on hardware" list.
//
// A PLL is reprogrammed with pll_lock, a stepper with a bounded wait for LOCK; a lock that
// does not come within the bound puts the old setting back (the clock is not left on a
// setting that never locked) and reports timeout. Generators are divided, enabled and
// switched with plain writes. Changing a clock a running block uses is the caller's
// ordering problem: stop the block first, and tell the chip the new rate
// (chip::set_clock_hz) before a driver is attached at it.
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/rp1/rp1.hpp>

namespace vtr::rp1 {

// A PLL block's registers (pll_sys, pll_audio, pll_video), from its base.
namespace pll_reg {
inline constexpr std::uint32_t cs = 0x00, pwr = 0x04, fbdiv_int = 0x08, fbdiv_frac = 0x0c,
                               prim = 0x10, sec = 0x14;
inline constexpr std::uint32_t cs_lock = 1u << 31, cs_refdiv_mask = 0x3f;
// PWR's power-downs: the PLL, its DAC, the delta-sigma modulator (off for an integer
// divider), the post dividers, the four-phase outputs, the VCO.
inline constexpr std::uint32_t pwr_pd = 1u << 0, pwr_dacpd = 1u << 1, pwr_dsmpd = 1u << 2,
                               pwr_postdivpd = 1u << 3, pwr_4phasepd = 1u << 4, pwr_vcopd = 1u << 5,
                               pwr_all = 0x3f;
inline constexpr unsigned prim_postdiv1_shift = 16, prim_postdiv2_shift = 12;
inline constexpr std::uint32_t fbdiv_frac_mask = 0xff'ffff;
} // namespace pll_reg

// A PLL's setting: VCO = xosc x (fbdiv_int + fbdiv_frac / 2^24); its primary output
// VCO / (postdiv1 x postdiv2). REFDIV is always 1.
struct pll_config {
  std::uint32_t fbdiv_int = 0;
  std::uint32_t fbdiv_frac = 0;       // 24 bits
  std::uint32_t postdiv1 = 1;         // 1 to 7
  std::uint32_t postdiv2 = 1;         // 1 to 7
  std::uint32_t xosc_hz = 50'000'000; // the reference: RP1's crystal (2.5)
  // The VCO's limits: 16 x the reference to 2.4 GHz.
  static constexpr std::uint64_t vco_max_hz = 2'400'000'000ull;
  [[nodiscard]] constexpr std::uint64_t vco_hz() const noexcept {
    return std::uint64_t{xosc_hz} * fbdiv_int + ((std::uint64_t{xosc_hz} * fbdiv_frac) >> 24);
  }
  [[nodiscard]] constexpr std::uint64_t output_hz() const noexcept {
    return postdiv1 && postdiv2 ? vco_hz() / (postdiv1 * postdiv2) : 0;
  }
  // Refuses a fraction wider than 24 bits, a post divider outside 1 to 7, a reference of 0,
  // and a VCO outside 16 x xosc_hz to vco_max_hz.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const std::uint64_t vco = vco_hz();
    return xosc_hz != 0 && fbdiv_frac <= pll_reg::fbdiv_frac_mask && postdiv1 >= 1 &&
           postdiv1 <= 7 && postdiv2 >= 1 && postdiv2 <= 7 && vco >= std::uint64_t{xosc_hz} * 16 &&
           vco <= vco_max_hz;
  }
  friend constexpr bool operator==(const pll_config&, const pll_config&) = default;
};

// What a PLL holds now: its setting and whether it reports LOCK. device_gone for all ones.
template <window W>
result<std::pair<pll_config, bool>> read_pll(W pll) noexcept {
  const std::uint32_t cs = pll.template read<std::uint32_t>(pll_reg::cs);
  if (cs == 0xffffffffu)
    return std::unexpected(error::device_gone);
  const std::uint32_t prim = pll.template read<std::uint32_t>(pll_reg::prim);
  pll_config c{.fbdiv_int = pll.template read<std::uint32_t>(pll_reg::fbdiv_int) & 0xfff,
               .fbdiv_frac =
                   pll.template read<std::uint32_t>(pll_reg::fbdiv_frac) & pll_reg::fbdiv_frac_mask,
               .postdiv1 = (prim >> pll_reg::prim_postdiv1_shift) & 7,
               .postdiv2 = (prim >> pll_reg::prim_postdiv2_shift) & 7};
  return std::pair{c, (cs & pll_reg::cs_lock) != 0};
}

// Reprograms one PLL (RP2040 2.18.2's order): everything powered down; REFDIV 1, the
// feedback divider; the PLL and VCO powered up (the modulator too for a fraction), LOCK
// waited for within the bound; then the post dividers, powered up. If LOCK does not come,
// the setting read at construction is written back, powered as it was, and the outcome is
// timeout. Construction refuses an invalid setting (invalid_argument) and a PLL reading
// all ones (device_gone) without writing anything. `pll` is the PLL block's window.
template <window W>
class pll_lock {
public:
  // The lock wait's bound and how often LOCK is read within it.
  struct timing {
    std::uint32_t bound_us = 100'000; // the Linux driver's lock bound
    std::uint32_t poll_us = 10;
  };
  pll_lock(W pll, pll_config setting, std::uint64_t now_us, timing limits) noexcept
      : pll_(pll), c_(setting), t_(limits), start_(now_us) {
    if (!c_.valid()) {
      outcome_ = std::unexpected(error::invalid_argument);
      return;
    }
    old_pwr_ = pll_.template read<std::uint32_t>(pll_reg::pwr);
    const auto old = read_pll(pll_);
    if (!old || old_pwr_ == 0xffffffffu) {
      outcome_ = std::unexpected(error::device_gone);
      return;
    }
    old_ = old->first;
    pll_.template write<std::uint32_t>(pll_reg::pwr, pll_reg::pwr_all);
    program(c_.fbdiv_int, c_.fbdiv_frac);
    pll_.template write<std::uint32_t>(pll_reg::pwr,
                                       powered(c_.fbdiv_frac) | pll_reg::pwr_postdivpd);
  }
  pll_lock(W pll, pll_config setting, std::uint64_t now_us) noexcept
      : pll_lock(pll, setting, now_us, timing{}) {}

  // Advances at `now_us`; when to call again, or nothing once finished.
  std::optional<std::uint64_t> poll(std::uint64_t now_us) noexcept {
    if (outcome_)
      return std::nullopt;
    const std::uint32_t cs = pll_.template read<std::uint32_t>(pll_reg::cs);
    if (cs == 0xffffffffu) {
      outcome_ = std::unexpected(error::device_gone);
      return std::nullopt;
    }
    if (cs & pll_reg::cs_lock) {
      post_dividers(c_);
      pll_.template write<std::uint32_t>(pll_reg::pwr, powered(c_.fbdiv_frac));
      outcome_ = result<void>{};
      return std::nullopt;
    }
    if (now_us - start_ >= t_.bound_us) {
      pll_.template write<std::uint32_t>(pll_reg::pwr, pll_reg::pwr_all);
      program(old_.fbdiv_int, old_.fbdiv_frac);
      post_dividers(old_);
      pll_.template write<std::uint32_t>(pll_reg::pwr, old_pwr_);
      outcome_ = std::unexpected(error::timeout);
      return std::nullopt;
    }
    return now_us + t_.poll_us;
  }
  // Empty while waiting; then the result.
  [[nodiscard]] std::optional<result<void>> outcome() const noexcept { return outcome_; }

private:
  static constexpr std::uint32_t powered(std::uint32_t frac) noexcept {
    return (frac == 0 ? pll_reg::pwr_dsmpd : 0) | pll_reg::pwr_dacpd | pll_reg::pwr_4phasepd;
  }
  void program(std::uint32_t integer, std::uint32_t frac) noexcept {
    pll_.template write<std::uint32_t>(pll_reg::cs, 1); // REFDIV 1
    pll_.template write<std::uint32_t>(pll_reg::fbdiv_int, integer);
    pll_.template write<std::uint32_t>(pll_reg::fbdiv_frac, frac);
  }
  void post_dividers(const pll_config& c) noexcept {
    pll_.template write<std::uint32_t>(pll_reg::prim,
                                       c.postdiv1 << pll_reg::prim_postdiv1_shift |
                                           c.postdiv2 << pll_reg::prim_postdiv2_shift);
  }

  W pll_;
  pll_config c_, old_{};
  timing t_;
  std::uint64_t start_;
  std::uint32_t old_pwr_ = 0;
  std::optional<result<void>> outcome_;
};

// --- clock generators (clocks_main) -------------------------------------------------------

// The generators of clocks_main a block driver or a clock output uses.
enum class generator : std::uint8_t {
  sys,
  slow_sys,
  dma,
  uart,
  eth,
  pwm0,
  pwm1,
  audio_in,
  audio_out,
  i2s,
  adc,
  eth_tsu,
  sdio_timer,
  sdio_alt_src,
  gp0,
  gp1,
  gp2,
  gp3,
  gp4,
  gp5,
};
inline constexpr unsigned generator_count = static_cast<unsigned>(generator::gp5) + 1;

// Where a generator's registers are (CTRL, then DIV_INT at +4, DIV_FRAC at +8 where it has
// one, SEL at +0xc) and how wide its integer divider is.
struct generator_info {
  std::uint32_t ctrl = 0;
  std::uint8_t int_bits = 8;
  bool frac = false; // DIV_FRAC: 16 fractional bits in the register's top half
};
namespace detail {
inline constexpr std::array<generator_info, generator_count> generators{{
    {0x014, 24, false}, {0x024, 8, false}, {0x044, 8, false}, {0x054, 8, false}, {0x064, 8, false},
    {0x074, 16, true},  {0x084, 16, true}, {0x094, 8, false}, {0x0a4, 8, false}, {0x0b4, 8, false},
    {0x144, 8, false},  {0x134, 8, false}, {0x154, 8, false}, {0x164, 8, false}, {0x174, 16, true},
    {0x184, 16, true},  {0x194, 16, true}, {0x1a4, 16, true}, {0x1b4, 16, true}, {0x1c4, 16, true},
}};
} // namespace detail
[[nodiscard]] constexpr const generator_info& info(generator which) noexcept {
  return detail::generators[static_cast<unsigned>(which)];
}
namespace gen_reg {
inline constexpr std::uint32_t div_int = 0x4, div_frac = 0x8, sel = 0xc;
inline constexpr std::uint32_t ctrl_enable = 1u << 11, ctrl_auxsrc_shift = 5,
                               ctrl_auxsrc_mask = 0x1fu << 5, ctrl_src_mask = 0x3;
} // namespace gen_reg

// A generator's divider: the output is parent x 2^16 / (integer x 2^16 + frac).
struct divider {
  std::uint32_t integer = 1;
  std::uint32_t frac = 0; // in 1/65536; only on a generator with DIV_FRAC
  [[nodiscard]] constexpr std::uint64_t output_hz(std::uint64_t parent_hz) const noexcept {
    const std::uint64_t d = (std::uint64_t{integer} << 16) + frac;
    return d ? (parent_hz << 16) / d : 0;
  }
  friend constexpr bool operator==(const divider&, const divider&) = default;
};

// Generator g's divider, enable and selected source (SEL's lowest set bit; nothing when SEL
// reads 0) over `clocks` (clocks_main's window). device_gone for all ones.
struct generator_state {
  divider div;
  bool enabled = false;
  std::optional<unsigned> selected;
};
template <window W>
result<generator_state> read_generator(W clocks, generator which) noexcept {
  const generator_info& i = info(which);
  const std::uint32_t ctrl = clocks.template read<std::uint32_t>(i.ctrl);
  if (ctrl == 0xffffffffu)
    return std::unexpected(error::device_gone);
  generator_state s;
  s.enabled = (ctrl & gen_reg::ctrl_enable) != 0;
  s.div.integer =
      clocks.template read<std::uint32_t>(i.ctrl + gen_reg::div_int) & ((1u << i.int_bits) - 1);
  if (i.frac)
    s.div.frac = clocks.template read<std::uint32_t>(i.ctrl + gen_reg::div_frac) >> 16;
  if (const std::uint32_t sel = clocks.template read<std::uint32_t>(i.ctrl + gen_reg::sel))
    s.selected = static_cast<unsigned>(std::countr_zero(sel));
  return s;
}

// Sets the divider of generator `which`. invalid_argument for an integer of 0 or wider than
// the generator's field, or a fraction on a generator without DIV_FRAC (or 2^16 or more);
// nothing written.
template <window W>
result<void> set_divider(W clocks, generator which, divider value) noexcept {
  const generator_info& i = info(which);
  const divider& d = value;
  if (d.integer == 0 || (i.int_bits < 32 && d.integer >> i.int_bits) || d.frac > 0xffff ||
      (!i.frac && d.frac))
    return std::unexpected(error::invalid_argument);
  clocks.template write<std::uint32_t>(i.ctrl + gen_reg::div_int, d.integer);
  if (i.frac)
    clocks.template write<std::uint32_t>(i.ctrl + gen_reg::div_frac, d.frac << 16);
  return {};
}

// Selects the source of generator `which` (CTRL.SRC; with `auxsrc`, SRC 1 is the auxiliary mux and
// AUXSRC its input) and enables or stops it. Which index is which parent is per generator and on
// the README's "To verify on hardware" list. invalid_argument for a source past SRC's or AUXSRC's
// field.
template <window W>
result<void> set_generator(W clocks, generator which, unsigned src, unsigned auxsrc,
                           bool enable) noexcept {
  if (src > gen_reg::ctrl_src_mask ||
      auxsrc > (gen_reg::ctrl_auxsrc_mask >> gen_reg::ctrl_auxsrc_shift))
    return std::unexpected(error::invalid_argument);
  const std::uint32_t ctrl =
      src | auxsrc << gen_reg::ctrl_auxsrc_shift | (enable ? gen_reg::ctrl_enable : 0u);
  clocks.template write<std::uint32_t>(info(which).ctrl, ctrl);
  return {};
}

} // namespace vtr::rp1
