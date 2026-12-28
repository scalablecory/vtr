// The RP2350's clock sources and generators (datasheet chapter 8): the crystal
// oscillator driven by an external clock on XIN (8.2), the two PLLs (8.6), and the
// generators of clk_ref, clk_sys, clk_peri, clk_usb and clk_adc (8.1).
//
// The PLLs take their reference from XIN through the XOSC (8.6.1: "On both PLLs, the
// FREF (reference) input is connected to the crystal oscillator's XIN"), so every clock
// but the ring oscillator's is in the domain of whatever drives XIN. A board that changes
// the clock on XIN (the GPSDO HAT's mux from a 12 MHz TCXO to a 10 MHz OCXO, decision
// 0086) does it with switch_reference(): every running clock is first moved to the ring
// oscillator through the glitchless muxes, the PLLs are stopped, the board's mux is
// switched, the new XIN clock is checked to be running, and the PLLs are relocked from
// it before the clocks move back. No clock in use is ever fed from a source that is
// changing (8.1.3.2's rules), which the register model checks.
//
// PLL settings are checked against 8.6.3's limits at compile time (checked_pll) when
// they are constants, and at run time (pll_output_hz) otherwise.
#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::rp2350 {

// --- XOSC (8.2.8, Tables 630 to 635) -----------------------------------------------------
namespace xosc_regs {
struct ctrl : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
using ctrl_enable = regs::field<ctrl, 12, 12>;    // 0xfab enable, 0xd1e disable
using ctrl_freq_range = regs::field<ctrl, 0, 12>; // 0xaa0 1-15 MHz ... 0xaa3 40-100 MHz
struct status : regs::reg<0x004, std::uint32_t, regs::access::rw> {
  using stable = regs::field<status, 31, 1, regs::access::ro>;
  using badwrite = regs::field<status, 24, 1, regs::access::w1c>;
  using enabled = regs::field<status, 12, 1, regs::access::ro>;
  using freq_range = regs::field<status, 0, 2, regs::access::ro>;
  using fields = regs::field_list<stable, badwrite, enabled, freq_range>;
};
struct dormant : regs::reg<0x008, std::uint32_t, regs::access::rw> {};
struct startup : regs::reg<0x00c, std::uint32_t, regs::access::rw> {};
using startup_x4 = regs::field<startup, 20, 1>;
using startup_delay = regs::field<startup, 0, 14>; // in units of 256 XIN cycles
// Writing a non-zero value starts a count down at the XIN rate; it reads 1 while
// running and 0 when done (8.2.5).
struct count : regs::reg<0x010, std::uint32_t, regs::access::rw> {};
inline constexpr std::uint32_t enable_code = 0xfab, disable_code = 0xd1e;
inline constexpr std::uint32_t range_1_15mhz = 0xaa0, range_10_30mhz = 0xaa1,
                               range_25_60mhz = 0xaa2, range_40_100mhz = 0xaa3;
} // namespace xosc_regs

// --- ROSC, the ring oscillator (8.3, Tables 638 and 645) ---------------------------------
namespace rosc_regs {
struct ctrl : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
using ctrl_enable = regs::field<ctrl, 12, 12>; // the XOSC's codes; FREQ_RANGE is below it
// Whether it runs steadily.
struct status : regs::reg<0x01c, std::uint32_t, regs::access::rw> {
  using stable = regs::field<status, 31, 1, regs::access::ro>;
  using badwrite = regs::field<status, 24, 1, regs::access::w1c>;
  using fields = regs::field_list<stable, badwrite>;
};
} // namespace rosc_regs

// --- PLL (8.6.5, Tables 668 to 672) ------------------------------------------------------
namespace pll_regs {
struct cs : regs::reg<0x000, std::uint32_t, regs::access::rw> {
  using lock = regs::field<cs, 31, 1, regs::access::ro>;
  using lock_n = regs::field<cs, 30, 1, regs::access::w1c>;
  using bypass = regs::field<cs, 8, 1>;
  using refdiv = regs::field<cs, 0, 6>;
  using fields = regs::field_list<lock, lock_n>;
};
struct pwr : regs::reg<0x004, std::uint32_t, regs::access::rw> {};
inline constexpr std::uint32_t pwr_vcopd = 1u << 5, pwr_postdivpd = 1u << 3, pwr_dsmpd = 1u << 2,
                               pwr_pd = 1u << 0;
struct fbdiv_int : regs::reg<0x008, std::uint32_t, regs::access::rw> {};
struct prim : regs::reg<0x00c, std::uint32_t, regs::access::rw> {};
using prim_postdiv1 = regs::field<prim, 16, 3>;
using prim_postdiv2 = regs::field<prim, 12, 3>;
} // namespace pll_regs

// --- CLOCKS (8.1.7, Tables 575 to 605) ---------------------------------------------------
namespace clocks_regs {
struct ref_ctrl : regs::reg<0x030, std::uint32_t, regs::access::rw> {};
using ref_auxsrc = regs::field<ref_ctrl, 5, 2>;
using ref_src = regs::field<ref_ctrl, 0, 2>; // 0 ROSC, 1 aux, 2 XOSC, 3 LPOSC
struct ref_div : regs::reg<0x034, std::uint32_t, regs::access::rw> {};
using ref_div_int = regs::field<ref_div, 16, 8>;
struct ref_selected : regs::reg<0x038, std::uint32_t, regs::access::ro> {}; // one-hot of SRC
struct sys_ctrl : regs::reg<0x03c, std::uint32_t, regs::access::rw> {};
using sys_auxsrc = regs::field<sys_ctrl, 5, 3>; // 0 pll_sys, 1 pll_usb, 2 ROSC, 3 XOSC
using sys_src = regs::field<sys_ctrl, 0, 1>;    // 0 clk_ref, 1 aux
struct sys_div : regs::reg<0x040, std::uint32_t, regs::access::rw> {};
struct sys_selected : regs::reg<0x044, std::uint32_t, regs::access::ro> {};
// The generators without a glitchless mux share one CTRL layout: ENABLED (28, RO),
// ENABLE (11), KILL (10), AUXSRC (7:5); their DIV has INT at bit 16.
struct peri_ctrl : regs::reg<0x048, std::uint32_t, regs::access::rw> {};
struct peri_div : regs::reg<0x04c, std::uint32_t, regs::access::rw> {};
struct usb_ctrl : regs::reg<0x060, std::uint32_t, regs::access::rw> {};
struct usb_div : regs::reg<0x064, std::uint32_t, regs::access::rw> {};
struct adc_ctrl : regs::reg<0x06c, std::uint32_t, regs::access::rw> {};
struct adc_div : regs::reg<0x070, std::uint32_t, regs::access::rw> {};
// Which clocks run while a processor is awake, and while both sleep (6.5.1, 6.5.2, Tables 619 to
// 622): a bit per clock, all of them set after power-on.
inline constexpr std::uint32_t wake_en0 = 0x0ac, wake_en1 = 0x0b0, sleep_en0 = 0x0b4,
                               sleep_en1 = 0x0b8;
// CLK_SYS_RESUS_CTRL (8.1.5, Table 609): when it is enabled and clk_sys stands still, clk_sys runs
// from clk_ref until CLEAR, whatever its own registers say.
inline constexpr std::uint32_t resus_ctrl = 0x084, resus_clear = 1u << 16, resus_enable = 1u << 8;
inline constexpr std::uint32_t ctrl_enabled = 1u << 28, ctrl_enable = 1u << 11,
                               ctrl_kill = 1u << 10, ctrl_auxsrc_shift = 5,
                               ctrl_auxsrc_mask = 7u << 5, div_int_shift = 16;
// AUXSRC values used here (Tables 594, 600, 603).
inline constexpr std::uint32_t peri_aux_clk_sys = 0, usb_aux_pll_usb = 0, adc_aux_pll_usb = 0;
inline constexpr std::uint32_t sys_aux_pll_sys = 0;
inline constexpr std::uint32_t ref_src_rosc = 0, ref_src_xosc = 2;
} // namespace clocks_regs

// --- PLL parameters (8.6.3) --------------------------------------------------------------

struct pll_config {
  std::uint32_t refdiv = 1;   // 1 to 63
  std::uint32_t fbdiv = 0;    // 16 to 320
  std::uint32_t postdiv1 = 1; // 1 to 7, the larger of the two (8.6.3's tip, lower power)
  std::uint32_t postdiv2 = 1; // 1 to 7
  friend constexpr bool operator==(const pll_config&, const pll_config&) = default;
};

// Why a PLL setting is refused (8.6.3's constraints, Table 668's limits).
enum class pll_fault : std::uint8_t {
  refdiv,          // REFDIV outside 1 to 63
  ref_too_slow,    // FREF / REFDIV below 5 MHz
  fbdiv,           // FBDIV outside 16 to 320
  vco_low,         // VCO below 750 MHz
  vco_high,        // VCO above 1600 MHz
  postdiv,         // a post divider outside 1 to 7
  output_too_fast, // the output above the limit of the generator it feeds
};

// What is wrong with a setting, in words for the person who chose it.
[[nodiscard]] constexpr const char* describe(pll_fault why) noexcept {
  switch (why) {
  case pll_fault::refdiv:
    return "the crystal's divider is not between 1 and 63";
  case pll_fault::ref_too_slow:
    return "the crystal is divided to less than 5 MHz";
  case pll_fault::fbdiv:
    return "the multiplier is not between 16 and 320";
  case pll_fault::vco_low:
    return "the oscillator would run below 750 MHz: multiply by more";
  case pll_fault::vco_high:
    return "the oscillator would run above 1600 MHz: multiply by less";
  case pll_fault::postdiv:
    return "a divider of the output is not between 1 and 7";
  case pll_fault::output_too_fast:
    return "the clock is faster than what it drives can bear";
  }
  return "unknown error";
}

inline constexpr std::uint64_t pll_ref_min_hz = 5'000'000, vco_min_hz = 750'000'000,
                               vco_max_hz = 1'600'000'000, clk_sys_max_hz = 150'000'000,
                               clk_usb_hz = 48'000'000;

// The PLL's output for reference `xin_hz`, or why the setting is outside the PLL's limits.
// Integer division: an output that is not a whole number of hertz is truncated.
constexpr std::expected<std::uint64_t, pll_fault> pll_output_hz(std::uint64_t xin_hz, pll_config c,
                                                                std::uint64_t max_out_hz) noexcept {
  if (c.refdiv < 1 || c.refdiv > 63)
    return std::unexpected(pll_fault::refdiv);
  if (xin_hz / c.refdiv < pll_ref_min_hz)
    return std::unexpected(pll_fault::ref_too_slow);
  if (c.fbdiv < 16 || c.fbdiv > 320)
    return std::unexpected(pll_fault::fbdiv);
  const std::uint64_t vco = xin_hz / c.refdiv * c.fbdiv;
  if (vco < vco_min_hz)
    return std::unexpected(pll_fault::vco_low);
  if (vco > vco_max_hz)
    return std::unexpected(pll_fault::vco_high);
  if (c.postdiv1 < 1 || c.postdiv1 > 7 || c.postdiv2 < 1 || c.postdiv2 > 7)
    return std::unexpected(pll_fault::postdiv);
  const std::uint64_t out = vco / (c.postdiv1 * c.postdiv2);
  if (out > max_out_hz)
    return std::unexpected(pll_fault::output_too_fast);
  return out;
}

// A PLL setting checked at compile time: a constant outside the limits does not compile.
template <std::uint64_t XinHz, pll_config C, std::uint64_t MaxOutHz>
consteval pll_config checked_pll() {
  static_assert(pll_output_hz(XinHz, C, MaxOutHz).has_value(),
                "PLL setting outside the RP2350's limits (datasheet 8.6.3)");
  return C;
}

// Everything the clock tree is built from: the XIN frequency and both PLLs. clk_ref runs
// from XIN undivided (at most 25 MHz, 8.2.2), clk_sys from pll_sys, clk_peri from
// clk_sys, clk_usb and clk_adc from pll_usb.
struct clock_plan {
  std::uint32_t xin_hz = 0;
  pll_config sys, usb;
  [[nodiscard]] constexpr std::uint64_t sys_hz() const noexcept {
    return pll_output_hz(xin_hz, sys, clk_sys_max_hz).value_or(0);
  }
  [[nodiscard]] constexpr std::uint64_t usb_hz() const noexcept {
    return pll_output_hz(xin_hz, usb, clk_usb_hz).value_or(0);
  }
  // XOSC STARTUP.DELAY for 1 ms of XIN cycles, in units of 256 cycles, rounded up (8.2.4).
  [[nodiscard]] constexpr std::uint32_t startup_delay() const noexcept {
    return static_cast<std::uint32_t>((std::uint64_t{xin_hz} / 1000 + 255) / 256);
  }
};

// A plan checked at compile time: clk_sys at most 150 MHz, clk_usb exactly 48 MHz, XIN
// within the XOSC's 1 to 15 MHz range (the one a CMOS clock on XIN is run in here).
template <std::uint32_t XinHz, pll_config Sys, pll_config Usb>
consteval clock_plan checked_plan() {
  static_assert(XinHz >= 1'000'000 && XinHz <= 15'000'000, "XIN outside 1 to 15 MHz");
  constexpr pll_config s = checked_pll<XinHz, Sys, clk_sys_max_hz>();
  constexpr pll_config u = checked_pll<XinHz, Usb, clk_usb_hz>();
  static_assert(pll_output_hz(XinHz, u, clk_usb_hz).value() == clk_usb_hz,
                "clk_usb must be 48 MHz (Table 573)");
  return clock_plan{XinHz, s, u};
}

// The boot ROM's 12 MHz (8.6.4's RP2350 defaults) and the OCXO's 10 MHz (hardware
// profile: 10 x 150 / 5 / 2 = 150 MHz, 10 x 144 / 6 / 5 = 48 MHz).
inline constexpr clock_plan plan_12mhz =
    checked_plan<12'000'000, pll_config{1, 125, 5, 2}, pll_config{1, 100, 5, 5}>();
inline constexpr clock_plan plan_10mhz =
    checked_plan<10'000'000, pll_config{1, 150, 5, 2}, pll_config{1, 144, 6, 5}>();

// --- the driver --------------------------------------------------------------------------

enum class clock_error : std::uint8_t {
  reset_stuck,     // a PLL did not come out of reset
  xosc_not_stable, // the XOSC did not report STABLE
  xin_dead,        // the XOSC's counter did not run down: no clock on XIN
  pll_sys_no_lock, // pll_sys did not lock
  pll_usb_no_lock, // pll_usb did not lock
  mux_stuck,       // a glitchless mux did not report the new source
  generator_stuck, // a generator did not stop when disabled
  bad_plan,        // the plan is outside the limits (checked before anything is touched)
  rosc_not_stable, // the ring oscillator did not report STABLE: the clocks stay as they were
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(clock_error why) noexcept {
  switch (why) {
  case clock_error::reset_stuck:
    return "the chip's clocks did not come out of their reset";
  case clock_error::xosc_not_stable:
    return "the crystal does not start: check it and its parts";
  case clock_error::xin_dead:
    return "no clock comes from the crystal: check it and its parts";
  case clock_error::pll_sys_no_lock:
    return "the clock of the processor does not settle";
  case clock_error::pll_usb_no_lock:
    return "the clock of the USB port does not settle";
  case clock_error::mux_stuck:
    return "the chip did not change over to its new clock";
  case clock_error::generator_stuck:
    return "one of the chip's clocks did not stop in time to be changed";
  case clock_error::bad_plan:
    return "the clocks asked for are out of the chip's range";
  case clock_error::rosc_not_stable:
    return "the chip's own oscillator does not start";
  }
  return "unknown error";
}

template <regs::bus B>
class clocks {
public:
  // `chip.at(address)` gives the registers of the block at that address: `mapped_chip{}` on the
  // chip itself. It is asked here only, and not kept.
  template <class Chip>
    requires requires(Chip& chip, std::uintptr_t block) {
      { chip.at(block) } -> std::convertible_to<B>;
    }
  explicit clocks(Chip&& chip) noexcept
      : c_(chip.at(base::clocks)), x_(chip.at(base::xosc)), ps_(chip.at(base::pll_sys)),
        pu_(chip.at(base::pll_usb)), rs_(chip.at(base::resets)), ro_(chip.at(base::rosc)) {}

  // From whatever the boot ROM or an earlier program left to `plan`: the XOSC started on XIN, both
  // PLLs locked, clk_ref on the XOSC, clk_sys on pll_sys, clk_peri on clk_sys, clk_usb and clk_adc
  // on pll_usb. On an error the clocks are left on the ring oscillator (on_rosc()), or as they were
  // for rosc_not_stable, or half way there for mux_stuck. The ring oscillator is started when it
  // stood still, and keeps the speed that it was given.
  std::expected<void, clock_error> start(const clock_plan& plan) noexcept {
    if (!valid(plan))
      return std::unexpected(clock_error::bad_plan);
    if (auto r = park(); !r)
      return r;
    stop_plls();
    using namespace xosc_regs;
    x_.template write<startup>(
        regs::value<startup>{}.template set<startup_delay>(plan.startup_delay()));
    x_.template write<ctrl>(regs::value<ctrl>{}
                                .template set<ctrl_enable>(enable_code)
                                .template set<ctrl_freq_range>(range_1_15mhz));
    if (!poll([&] { return x_.template read<status>().template get<status::stable>() != 0; }))
      return std::unexpected(clock_error::xosc_not_stable);
    return bring_up(plan);
  }

  // Changes the clock on XIN to the one `plan` describes, with `change_xin()` switching
  // the board's mux (a GPIO write). Every clock runs from the ring oscillator while XIN
  // changes; the XOSC's counter then checks that the new clock runs before the PLLs lock
  // to it. On an error the clocks are left on the ring oscillator: the caller may switch
  // the mux back and call this again with the old plan.
  //
  // clk_sys, clk_peri and the 64-bit timers counting clk_sys run at the ring
  // oscillator's rate (4.6 to 96 MHz, 8.3.1) for the duration: a UART on clk_peri is
  // off rate and a timebase on clk_sys is discontinuous across the switch.
  template <class ChangeXin>
  std::expected<void, clock_error> switch_reference(const clock_plan& plan,
                                                    ChangeXin&& change_xin) noexcept {
    if (!valid(plan))
      return std::unexpected(clock_error::bad_plan);
    if (auto r = park(); !r)
      return r;
    stop_plls();
    change_xin();
    // 8.2.5: COUNT runs down at the XIN rate and reads 0 when done; 1 ms of the new clock.
    x_.template write<xosc_regs::count>(plan.xin_hz / 1000 > 0xffff ? 0xffffu : plan.xin_hz / 1000);
    if (!poll([&] { return x_.template read<xosc_regs::count>().raw() == 0; }))
      return std::unexpected(clock_error::xin_dead);
    return bring_up(plan);
  }

  [[nodiscard]] bool on_rosc() const noexcept { return plan_.xin_hz == 0; }
  // The plan running, or a plan with xin_hz 0 while on the ring oscillator.
  [[nodiscard]] const clock_plan& plan() const noexcept { return plan_; }
  [[nodiscard]] std::uint64_t sys_hz() const noexcept { return plan_.sys_hz(); }
  [[nodiscard]] std::uint64_t peri_hz() const noexcept { return plan_.sys_hz(); }
  [[nodiscard]] std::uint64_t ref_hz() const noexcept { return plan_.xin_hz; }

private:
  static constexpr clock_plan nullptr_plan() noexcept { return clock_plan{}; }
  static constexpr bool valid(const clock_plan& p) noexcept {
    return p.xin_hz >= 1'000'000 && p.xin_hz <= 15'000'000 &&
           pll_output_hz(p.xin_hz, p.sys, clk_sys_max_hz).has_value() &&
           pll_output_hz(p.xin_hz, p.usb, clk_usb_hz).value_or(0) == clk_usb_hz;
  }
  template <class F>
  static bool poll(F&& done) noexcept {
    for (unsigned i = 0; i < max_polls; ++i)
      if (done())
        return true;
    return false;
  }

  // Every clock off the XOSC and the PLLs: clk_ref to the ROSC, clk_sys to clk_ref (both
  // glitchless, 8.1.3.2), clk_usb and clk_adc stopped (their aux muxes would glitch).
  // clk_peri stays on clk_sys, which is now the ROSC. Each clock goes only to one that runs,
  // since an earlier program may have stopped any that it did not use.
  std::expected<void, clock_error> park() noexcept {
    using namespace clocks_regs;
    ro_.template set<rosc_regs::ctrl_enable>(xosc_regs::enable_code);
    if (!poll([&] {
          return ro_.template read<rosc_regs::status>().template get<rosc_regs::status::stable>() !=
                 0;
        }))
      return std::unexpected(clock_error::rosc_not_stable);
    plan_ = nullptr_plan();
    c_.template set<ref_src>(ref_src_rosc);
    if (!poll([&] { return c_.template read<ref_selected>().raw() == 1u << ref_src_rosc; }))
      return std::unexpected(clock_error::mux_stuck);
    c_.template set<sys_src>(0);
    if (!poll([&] { return c_.template read<sys_selected>().raw() == 1u; }))
      return std::unexpected(clock_error::mux_stuck);
    // A rescue that has happened ends here and not before: 8.1.5 has clk_sys repaired first. It
    // is off from now on.
    c_.bus().template write<std::uint32_t>(resus_ctrl, resus_clear);
    c_.bus().template write<std::uint32_t>(resus_ctrl, 0);
    if (!stop_generator<usb_ctrl>() || !stop_generator<adc_ctrl>())
      return std::unexpected(clock_error::generator_stuck);
    // clk_peri on clk_sys, undivided and running (it is off after reset): switching its aux mux
    // while it runs would glitch, so it stops first when it is otherwise.
    if ((c_.template read<peri_ctrl>().raw() & (ctrl_auxsrc_mask | ctrl_kill)) !=
            peri_aux_clk_sys << ctrl_auxsrc_shift ||
        c_.template read<peri_div>().raw() != 1u << div_int_shift) {
      if (!stop_generator<peri_ctrl>())
        return std::unexpected(clock_error::generator_stuck);
      c_.template write<peri_ctrl>(peri_aux_clk_sys << ctrl_auxsrc_shift);
      c_.template write<peri_div>(1u << div_int_shift);
    }
    if (!start_generator<peri_ctrl>())
      return std::unexpected(clock_error::generator_stuck);
    return {};
  }

  template <class Ctrl>
  bool stop_generator() noexcept {
    clear_bits<Ctrl>(c_.bus(), clocks_regs::ctrl_enable);
    return poll([&] { return (c_.template read<Ctrl>().raw() & clocks_regs::ctrl_enabled) == 0; });
  }
  template <class Ctrl>
  bool start_generator() noexcept {
    set_bits<Ctrl>(c_.bus(), clocks_regs::ctrl_enable);
    return poll([&] { return (c_.template read<Ctrl>().raw() & clocks_regs::ctrl_enabled) != 0; });
  }

  void stop_plls() noexcept {
    const std::uint32_t off =
        pll_regs::pwr_pd | pll_regs::pwr_dsmpd | pll_regs::pwr_postdivpd | pll_regs::pwr_vcopd;
    ps_.template write<pll_regs::pwr>(off);
    pu_.template write<pll_regs::pwr>(off);
  }

  // 8.6.4's sequence: reference and feedback dividers, then the VCO powered and locked,
  // then the post dividers, so the PLL never outputs a clock that is not yet locked.
  bool start_pll(regs::block<B>& p, block_reset which, pll_config cfg) noexcept {
    resets<B> rs(rs_.bus());
    if (!rs.cycle(reset_bit(which)))
      return false;
    using namespace pll_regs;
    p.template write<cs>(regs::value<cs>{}.template set<cs::refdiv>(cfg.refdiv));
    p.template write<fbdiv_int>(cfg.fbdiv);
    clear_bits<pwr>(p.bus(), pwr_pd | pwr_vcopd);
    if (!poll([&] { return p.template read<cs>().template get<cs::lock>() != 0; }))
      return false;
    p.template write<prim>(regs::value<prim>{}
                               .template set<prim_postdiv1>(cfg.postdiv1)
                               .template set<prim_postdiv2>(cfg.postdiv2));
    clear_bits<pwr>(p.bus(), pwr_postdivpd);
    return true;
  }

  std::expected<void, clock_error> bring_up(const clock_plan& plan) noexcept {
    using namespace clocks_regs;
    if (!start_pll(ps_, block_reset::pll_sys, plan.sys))
      return std::unexpected(clock_error::pll_sys_no_lock);
    if (!start_pll(pu_, block_reset::pll_usb, plan.usb))
      return std::unexpected(clock_error::pll_usb_no_lock);
    // clk_ref: the XOSC, undivided.
    c_.template write<ref_div>(regs::value<ref_div>{}.template set<ref_div_int>(1));
    c_.template set<ref_src>(ref_src_xosc);
    if (!poll([&] { return c_.template read<ref_selected>().raw() == 1u << ref_src_xosc; }))
      return std::unexpected(clock_error::mux_stuck);
    // clk_sys: its aux mux to pll_sys while the glitchless mux is on clk_ref (8.1.3.2),
    // undivided, then the glitchless mux to aux.
    c_.template set<sys_auxsrc>(sys_aux_pll_sys);
    c_.template write<sys_div>(1u << div_int_shift);
    c_.template set<sys_src>(1);
    if (!poll([&] { return c_.template read<sys_selected>().raw() == 2u; }))
      return std::unexpected(clock_error::mux_stuck);
    // clk_usb and clk_adc: stopped by park(), so their aux muxes are safe to set.
    c_.template write<usb_ctrl>(usb_aux_pll_usb << ctrl_auxsrc_shift);
    c_.template write<usb_div>(1u << div_int_shift);
    if (!start_generator<usb_ctrl>())
      return std::unexpected(clock_error::generator_stuck);
    c_.template write<adc_ctrl>(adc_aux_pll_usb << ctrl_auxsrc_shift);
    c_.template write<adc_div>(1u << div_int_shift);
    if (!start_generator<adc_ctrl>())
      return std::unexpected(clock_error::generator_stuck);
    plan_ = plan;
    return {};
  }

  regs::block<B> c_, x_, ps_, pu_, rs_, ro_;
  clock_plan plan_{};
};
template <class Chip>
clocks(Chip&& chip) -> clocks<decltype(chip.at(base::clocks))>;

} // namespace vtr::rp2350
