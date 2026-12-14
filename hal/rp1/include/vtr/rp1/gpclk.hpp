// RP1's general-purpose clock outputs: CLOCKS_MAIN's generators GP0 to GP5 (clocks.hpp's
// generator::gp0 to gp5: CTRL, a 16-bit DIV_INT, a 16-bit DIV_FRAC, SEL) and the pad output
// enable of each, GPCLK_OE_CTRL. The datasheet lists GPCLK among bank 0's functions (3.1,
// Table 4: GPCLK[0] on GPIO 4 a0 and 20 a3, GPCLK[1] on 5 a0, 18 a8 and 21 a3, GPCLK[2] on
// 6 a0) and refers CLOCKS_MAIN to the Linux clock driver (2.5.6); GPCLK_OE_CTRL at
// CLOCKS_MAIN + 0 with bit n for GPCLKn is that driver's behaviour (unverified), as is the
// generators' layout (clocks.hpp).
//
// What it gives:
//   gpclk_divider(parent_hz, hz)   the 16.16 divider nearest parent_hz / hz, or nothing
//   gpclk_pin_function(pin, n)     Table 4's cell carrying GPCLKn on a bank 0 pin
//   clock_output<W>                one output: start (divider, source, generator on, then
//                                  the pad output), stop (pad output off, then the generator)
//
// Order: the pad output is enabled only after the generator runs, and disabled before the
// generator is stopped or reprogrammed, so the pin never carries a divider's or switch's
// transient. A start on a running output stops it first. Which SRC and AUXSRC index is
// which parent is not public (clocks.hpp): the composition names the parent's index and
// rate, and may give the parent PLL's window, which must report LOCK. GPCLK as an input
// (Table 4's "input and output", 3.1) is not offered.
//
// Context: one core; several outputs on one CLOCKS_MAIN write GPCLK_OE_CTRL through 2.4's
// set and clear aliases, so no read-modify-write races between them.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/rp1/clocks.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>

namespace vtr::rp1 {

namespace gpclk_regs {
inline constexpr std::uint32_t oe_ctrl = 0x000; // unverified: Linux clk-rp1's GPCLK_OE_CTRL
} // namespace gpclk_regs
inline constexpr unsigned gpclk_count = 6;

// GPCLKn's generator.
[[nodiscard]] constexpr generator gpclk_generator(unsigned output) noexcept {
  return static_cast<generator>(static_cast<unsigned>(generator::gp0) + output);
}

// The divider whose output (divider::output_hz) is nearest `hz` from `parent_hz`: 16
// integer and 16 fractional bits. Nothing when it falls outside 1.0 to 0xffff.ffff, or
// either rate is 0.
[[nodiscard]] constexpr std::optional<divider> gpclk_divider(std::uint64_t parent_hz,
                                                             std::uint64_t hz) noexcept {
  if (parent_hz == 0 || hz == 0 || parent_hz > (std::uint64_t{1} << 40))
    return std::nullopt;
  const std::uint64_t d = ((parent_hz << 16) + hz / 2) / hz;
  if (d < (std::uint64_t{1} << 16) || d > 0xffff'ffffu)
    return std::nullopt;
  return divider{.integer = static_cast<std::uint32_t>(d >> 16),
                 .frac = static_cast<std::uint32_t>(d & 0xffffu)};
}

// The function of bank 0 pin `pin` that carries GPCLK `output` (Table 4); nothing when no
// cell of the pin does.
[[nodiscard]] constexpr std::optional<gpio_function> gpclk_pin_function(std::uint32_t pin,
                                                                        unsigned output) noexcept {
  switch (pin) {
  case 4:
    return output == 0 ? std::optional{gpio_function::a0} : std::nullopt;
  case 20:
    return output == 0 ? std::optional{gpio_function::a3} : std::nullopt;
  case 5:
    return output == 1 ? std::optional{gpio_function::a0} : std::nullopt;
  case 18:
    return output == 1 ? std::optional{gpio_function::a8} : std::nullopt;
  case 21:
    return output == 1 ? std::optional{gpio_function::a3} : std::nullopt;
  case 6:
    return output == 2 ? std::optional{gpio_function::a0} : std::nullopt;
  default:
    return std::nullopt;
  }
}

// The parent a start divides: CTRL.SRC and AUXSRC (set_generator's indices) and its rate.
struct gpclk_source {
  unsigned src = 1;            // 1: the auxiliary mux
  unsigned auxsrc = 0;         // its input
  std::uint64_t parent_hz = 0; // what that parent runs at (from the composition)
};

// One clock output (see the header comment). `clocks` is CLOCKS_MAIN's claimed block, which
// must outlive it (its windows are copied).
template <window W>
class clock_output {
public:
  clock_output(const peripheral<W>& clocks, unsigned output) noexcept
      : regs_(clocks.registers()), set_(clocks.atomic(alias::set_bits)),
        clear_(clocks.atomic(alias::clear_bits)), n_(output) {}

  // Divides `source` to the nearest rate to `hz` and turns the output on; the rate it runs
  // at. invalid_argument for an output past gpclk_count, a block without 2.4's aliases (not
  // CLOCKS_MAIN), a divider gpclk_divider refuses, or a source past CTRL's fields (nothing
  // written); not_started when `parent_pll` is given and does not report LOCK; device_gone
  // when CLOCKS_MAIN or the PLL reads all ones (the output left off).
  result<std::uint64_t> start(const gpclk_source& source, std::uint64_t hz,
                              std::optional<W> parent_pll = std::nullopt) noexcept {
    // An output past gpclk_count, or a block without the aliases, is refused by stop(),
    // below, before any write.
    const auto div = gpclk_divider(source.parent_hz, hz);
    if (!div || source.src > gen_reg::ctrl_src_mask ||
        source.auxsrc > (gen_reg::ctrl_auxsrc_mask >> gen_reg::ctrl_auxsrc_shift))
      return std::unexpected(error::invalid_argument);
    if (parent_pll) {
      const auto pll = read_pll(*parent_pll);
      if (!pll)
        return std::unexpected(pll.error());
      if (!pll->second)
        return std::unexpected(error::not_started);
    }
    if (auto s = stop(); !s)
      return std::unexpected(s.error());
    const generator g = gpclk_generator(n_);
    (void)set_divider(regs_, g, *div); // checked by gpclk_divider: 16.16 fits GPn's fields
    (void)set_generator(regs_, g, source.src, source.auxsrc, true);
    const auto now = read_generator(regs_, g);
    if (!now)
      return std::unexpected(now.error());
    if (!now->enabled || !(now->div == *div)) {
      (void)set_generator(regs_, g, source.src, source.auxsrc, false);
      return std::unexpected(error::device_gone); // CLOCKS_MAIN did not take the setting
    }
    set_->template write<std::uint32_t>(gpclk_regs::oe_ctrl, 1u << n_);
    rate_hz_ = div->output_hz(source.parent_hz);
    return rate_hz_;
  }

  // Turns the pad output off, then stops the generator. device_gone when CLOCKS_MAIN reads
  // all ones (both writes made regardless).
  result<void> stop() noexcept {
    if (n_ >= gpclk_count || !clear_)
      return std::unexpected(error::invalid_argument);
    clear_->template write<std::uint32_t>(gpclk_regs::oe_ctrl, 1u << n_);
    const generator g = gpclk_generator(n_);
    const std::uint32_t ctrl = regs_.template read<std::uint32_t>(info(g).ctrl);
    rate_hz_ = 0;
    if (ctrl == 0xffff'ffffu)
      return std::unexpected(error::device_gone);
    regs_.template write<std::uint32_t>(info(g).ctrl, ctrl & ~gen_reg::ctrl_enable);
    return {};
  }

  // The rate the last start set; 0 when stopped.
  [[nodiscard]] std::uint64_t rate_hz() const noexcept { return rate_hz_; }
  [[nodiscard]] unsigned output() const noexcept { return n_; }

private:
  W regs_;
  std::optional<W> set_, clear_; // CLOCKS_MAIN's set and clear aliases
  unsigned n_;
  std::uint64_t rate_hz_ = 0;
};

} // namespace vtr::rp1
