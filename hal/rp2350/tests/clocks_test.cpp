// The clock driver against the clock-tree model (testing/clocks_model.hpp): the bring-up
// from the boot ROM's state, the XIN switch between the 12 MHz TCXO and the 10 MHz OCXO
// in both directions, and each failure (no clock on XIN, a PLL that never locks, a mux
// that never switches, a plan outside the limits). Every test checks that the model saw
// no glitch and no register fault.
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/testing/clocks_model.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::rp2350;

TEST_CASE("clocks: each error and each fault of a PLL setting has a text") {
  using vtr::testing::error_text_fault;
  CHECK_EQ(error_text_fault(pll_fault::refdiv, pll_fault::output_too_fast), "");
  CHECK_EQ(error_text_fault(clock_error::reset_stuck, clock_error::rosc_not_stable), "");
}

using testing::clocks_model;

namespace {
using bus = clocks_model::sp::bus_type;
clocks<bus> driver(clocks_model& m) {
  return clocks<bus>({m.clocks.bus(), m.xosc.bus(), m.pll_sys.bus(), m.pll_usb.bus(),
                      m.resets.bus(), m.rosc.bus()});
}
unsigned faults(const clocks_model& m) {
  return m.faults() + m.clocks.alias_reads + m.xosc.alias_reads;
}
// What an earlier program wrote.
void write(clocks_model::sp& block, std::uint32_t offset, std::uint32_t value) {
  block.bus().write<std::uint32_t>(offset, value);
}
constexpr std::uint32_t rosc_stop = 0xd1efa4; // CTRL: DISABLE, and the slowest range
} // namespace

// --- PLL limits (8.6.3) --------------------------------------------------------------------

static_assert(pll_output_hz(10'000'000, {1, 150, 5, 2}, clk_sys_max_hz).value() == 150'000'000);
static_assert(pll_output_hz(10'000'000, {1, 144, 6, 5}, clk_usb_hz).value() == 48'000'000);
static_assert(pll_output_hz(12'000'000, {1, 125, 5, 2}, clk_sys_max_hz).value() == 150'000'000);
static_assert(pll_output_hz(12'000'000, {1, 100, 5, 5}, clk_usb_hz).value() == 48'000'000);
static_assert(plan_10mhz.startup_delay() == 40 && plan_12mhz.startup_delay() == 47);

TEST_CASE("rp2350 pll limits: each of 8.6.3's constraints refuses its first value outside") {
  CHECK(pll_output_hz(12'000'000, {0, 100, 5, 5}, clk_usb_hz).error() == pll_fault::refdiv);
  CHECK(pll_output_hz(12'000'000, {64, 100, 5, 5}, clk_usb_hz).error() == pll_fault::refdiv);
  CHECK(pll_output_hz(12'000'000, {3, 100, 5, 5}, clk_usb_hz).error() == pll_fault::ref_too_slow);
  CHECK(pll_output_hz(10'000'000, {2, 150, 5, 2}, clk_sys_max_hz).has_value()); // exactly 5 MHz
  CHECK(pll_output_hz(160'000'000, {1, 15, 7, 7}, ~0ull).error() == pll_fault::fbdiv);
  CHECK(pll_output_hz(5'000'000, {1, 321, 7, 7}, ~0ull).error() == pll_fault::fbdiv);
  CHECK(pll_output_hz(12'000'000, {1, 62, 7, 7}, ~0ull).error() == pll_fault::vco_low);   // 744
  CHECK(pll_output_hz(12'000'000, {1, 63, 7, 7}, ~0ull).has_value());                     // 756
  CHECK(pll_output_hz(12'000'000, {1, 134, 7, 7}, ~0ull).error() == pll_fault::vco_high); // 1608
  CHECK(pll_output_hz(12'000'000, {1, 133, 7, 7}, ~0ull).has_value());                    // 1596
  CHECK(pll_output_hz(12'000'000, {1, 100, 0, 5}, ~0ull).error() == pll_fault::postdiv);
  CHECK(pll_output_hz(12'000'000, {1, 100, 5, 8}, ~0ull).error() == pll_fault::postdiv);
  CHECK(pll_output_hz(12'000'000, {1, 125, 5, 1}, clk_sys_max_hz).error() ==
        pll_fault::output_too_fast);
}

// --- bring-up ------------------------------------------------------------------------------

TEST_CASE("rp2350 clocks: start from the boot state runs clk_sys at 150 MHz and USB at 48 MHz") {
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  CHECK_EQ(m.ref_hz(), 12'000'000u);
  CHECK_EQ(m.sys_hz(), 150'000'000u);
  CHECK_EQ(m.peri_hz(), 150'000'000u);
  CHECK_EQ(m.usb_hz(), 48'000'000u);
  CHECK_EQ(m.adc_hz(), 48'000'000u);
  CHECK_EQ(c.sys_hz(), 150'000'000u);
  CHECK(!c.on_rosc());
  CHECK_EQ(m.glitches(), 0u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 clocks: start again while running from the PLLs is glitch-free") {
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  REQUIRE(c.start(plan_12mhz).has_value());
  CHECK_EQ(m.sys_hz(), 150'000'000u);
  CHECK_EQ(m.glitches(), 0u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 clocks: a model with no clock on XIN never reports the XOSC stable") {
  clocks_model m;
  m.xin_hz = 0;
  auto c = driver(m);
  CHECK(c.start(plan_12mhz).error() == clock_error::xosc_not_stable);
  CHECK(c.on_rosc());
  CHECK_EQ(m.sys_hz(), clocks_model::rosc_hz);
  CHECK_EQ(m.glitches(), 0u);
}

// --- after an earlier program ----------------------------------------------------------------

TEST_CASE("rp2350 clocks: a ring oscillator that an earlier program stopped is started first") {
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  write(m.rosc, 0, rosc_stop);
  CHECK_EQ(m.rosc_now_hz(), 0u);
  REQUIRE(c.start(plan_12mhz).has_value());
  CHECK_EQ(m.rosc_now_hz(), clocks_model::rosc_hz);
  CHECK_EQ(m.rosc.peek(0) & 0xfff, 0xfa4u); // the range that it had
  CHECK_EQ(m.sys_hz(), 150'000'000u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 clocks: a ring oscillator that does not start leaves the clocks as they were") {
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  write(m.rosc, 0, rosc_stop);
  m.rosc_never_stable = true;
  CHECK(c.start(plan_12mhz).error() == clock_error::rosc_not_stable);
  CHECK_EQ(m.sys_hz(), 150'000'000u);
  CHECK_EQ(c.sys_hz(), 150'000'000u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 clocks: a rescue of clk_sys ends once clk_sys has a clock again") {
  // clk_sys ran from the PLL and clk_ref from the ring oscillator, and the PLL was switched off.
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  write(m.clocks, clocks_regs::ref_ctrl::offset, 0);
  write(m.clocks, clocks_regs::resus_ctrl, clocks_regs::resus_enable | 0xff);
  write(m.pll_sys, pll_regs::pwr::offset, 0x2d);
  REQUIRE(m.rescued);
  CHECK_EQ(m.sys_hz(), clocks_model::rosc_hz);
  m.glitch = {}; // the earlier program's
  REQUIRE(c.start(plan_12mhz).has_value());
  CHECK(!m.rescued);
  CHECK_EQ(m.sys_hz(), 150'000'000u);
  CHECK_EQ(m.clocks.peek(clocks_regs::resus_ctrl), 0u); // nobody expects a later rescue
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 clocks: the model stands still when a rescue is cleared before the repair") {
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  write(m.clocks, clocks_regs::ref_ctrl::offset, 0);
  write(m.clocks, clocks_regs::resus_ctrl, clocks_regs::resus_enable | 0xff);
  write(m.pll_sys, pll_regs::pwr::offset, 0x2d);
  REQUIRE(m.rescued);
  CHECK_EQ(m.glitch[clocks_model::sys_stopped], 0u);
  write(m.clocks, clocks_regs::resus_ctrl, clocks_regs::resus_clear);
  CHECK_EQ(m.sys_hz(), 0u);
  CHECK_EQ(m.glitch[clocks_model::sys_stopped], 1u);
}

TEST_CASE("rp2350 clocks: a divided or killed clk_peri is at clk_sys's speed again") {
  for (const bool killed : {false, true}) {
    clocks_model m;
    auto c = driver(m);
    REQUIRE(c.start(plan_12mhz).has_value());
    if (killed)
      write(m.clocks, clocks_regs::peri_ctrl::offset,
            clocks_regs::ctrl_enable | clocks_regs::ctrl_kill);
    else
      write(m.clocks, clocks_regs::peri_div::offset, 2u << clocks_regs::div_int_shift);
    CHECK(m.peri_hz() != 150'000'000u);
    REQUIRE(c.start(plan_12mhz).has_value());
    CHECK_EQ(m.peri_hz(), 150'000'000u);
    CHECK_EQ(faults(m), 0u);
  }
}

// --- the XIN switch ------------------------------------------------------------------------

TEST_CASE("rp2350 clocks: TCXO to OCXO switch runs every clock from the ROSC while XIN changes") {
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  std::uint64_t sys_during = 0, usb_during = 1, peri_during = 0;
  bool plls_off = false;
  auto r = c.switch_reference(plan_10mhz, [&] {
    sys_during = m.sys_hz();
    peri_during = m.peri_hz();
    usb_during = m.usb_hz();
    plls_off = !m.pll_sys_locked() && !m.pll_usb_locked();
    m.set_xin(10'000'000);
  });
  REQUIRE(r.has_value());
  CHECK_EQ(sys_during, clocks_model::rosc_hz);
  CHECK_EQ(peri_during, clocks_model::rosc_hz);
  CHECK_EQ(usb_during, 0u);
  CHECK(plls_off);
  CHECK_EQ(m.xin_changes, 1u);
  CHECK_EQ(m.ref_hz(), 10'000'000u);
  CHECK_EQ(m.sys_hz(), 150'000'000u);
  CHECK_EQ(m.usb_hz(), 48'000'000u);
  CHECK_EQ(m.adc_hz(), 48'000'000u);
  CHECK_EQ(m.peri_hz(), 150'000'000u);
  CHECK_EQ(c.ref_hz(), 10'000'000u);
  CHECK_EQ(m.glitches(), 0u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 clocks: OCXO back to TCXO is glitch-free as well") {
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  REQUIRE(c.switch_reference(plan_10mhz, [&] { m.set_xin(10'000'000); }).has_value());
  REQUIRE(c.switch_reference(plan_12mhz, [&] { m.set_xin(12'000'000); }).has_value());
  CHECK_EQ(m.sys_hz(), 150'000'000u);
  CHECK_EQ(m.usb_hz(), 48'000'000u);
  CHECK_EQ(m.glitches(), 0u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 clocks: the model counts a switch of XIN under a running PLL as a glitch") {
  // The check the switch is held to: a board that flips the mux with clk_sys on the PLL.
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  m.set_xin(10'000'000);
  CHECK_EQ(m.glitch[clocks_model::xin_live], 1u);
}

TEST_CASE("rp2350 clocks: a dead OCXO is found by the XOSC counter; the TCXO comes back") {
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  auto r = c.switch_reference(plan_10mhz, [&] { m.set_xin(0); });
  REQUIRE(!r.has_value());
  CHECK(r.error() == clock_error::xin_dead);
  CHECK(c.on_rosc());
  CHECK_EQ(m.sys_hz(), clocks_model::rosc_hz);
  // The caller switches the mux back and restores the old plan.
  REQUIRE(c.switch_reference(plan_12mhz, [&] { m.set_xin(12'000'000); }).has_value());
  CHECK_EQ(m.sys_hz(), 150'000'000u);
  CHECK_EQ(m.glitches(), 0u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 clocks: a PLL that never locks leaves the clocks on the ROSC") {
  clocks_model m;
  auto c = driver(m);
  REQUIRE(c.start(plan_12mhz).has_value());
  auto r = c.switch_reference(plan_10mhz, [&] {
    m.set_xin(10'000'000);
    m.pll_never_locks = true; // from now on: clk_sys no longer runs from one
  });
  REQUIRE(!r.has_value());
  CHECK(r.error() == clock_error::pll_sys_no_lock);
  CHECK(c.on_rosc());
  CHECK_EQ(m.sys_hz(), clocks_model::rosc_hz);
  CHECK_EQ(m.usb_hz(), 0u);
  CHECK_EQ(m.glitches(), 0u);
}

TEST_CASE("rp2350 clocks: a glitchless mux that never reports the switch is an error") {
  clocks_model m;
  m.switch_reads = max_polls + 10;
  auto c = driver(m);
  CHECK(c.start(plan_12mhz).error() == clock_error::mux_stuck);
  CHECK_EQ(m.glitches(), 0u);
}

TEST_CASE("rp2350 clocks: a plan outside the limits is refused before any register is touched") {
  clocks_model m;
  auto c = driver(m);
  clock_plan bad = plan_10mhz;
  bad.sys.fbdiv = 170; // a 1700 MHz VCO
  const auto writes = m.clocks.writes() + m.pll_sys.writes();
  CHECK(c.start(bad).error() == clock_error::bad_plan);
  CHECK(c.switch_reference(bad, [&] { m.set_xin(10'000'000); }).error() == clock_error::bad_plan);
  clock_plan no_usb = plan_10mhz;
  no_usb.usb.fbdiv = 150; // 50 MHz, not 48
  CHECK(c.start(no_usb).error() == clock_error::bad_plan);
  CHECK_EQ(m.clocks.writes() + m.pll_sys.writes(), writes);
  CHECK_EQ(m.xin_changes, 0u);
}
