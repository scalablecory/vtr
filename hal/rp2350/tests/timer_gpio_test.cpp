// The 64-bit timer and the GPIO driver against their register models (testing/models.hpp).
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/testing/gpio_bus.hpp>
#include <vtr/rp2350/testing/models.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::rp2350;
using testing::gpio_model;
using testing::timer_model;

namespace {
using tbus = timer_model::sp::bus_type;
} // namespace

// --- timer ---------------------------------------------------------------------------------

TEST_CASE("rp2350 timer: count reads the raw pair and is consistent across a carry") {
  timer_model m;
  timer<tbus> t(m.s.bus());
  // Each read moves the count on by one; the low word wraps between the high and low
  // reads of the first attempt.
  m.count = 0x00000004'fffffffeull;
  const std::uint64_t v = t.count();
  // Reads: high (…ffff), low (0x5'00000000), high again (5): a carry; the second pair is
  // high 5, low 0x00000002, high 5.
  CHECK_EQ(v >> 32, 5u);
  CHECK(v > 0x00000004'ffffffffull);
  CHECK(v <= m.count);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("rp2350 timer: count is monotonic over a long run of carries") {
  timer_model m;
  timer<tbus> t(m.s.bus());
  m.per_read = 0x40000000; // a quarter of the low word per read: carries all the time
  std::uint64_t last = 0;
  for (int i = 0; i < 1000; ++i) {
    const std::uint64_t v = t.count();
    CHECK(v >= last);
    CHECK(v <= m.count);
    last = v;
  }
}

TEST_CASE("rp2350 timer: count never uses the latching TIMELR/TIMEHR pair") {
  timer_model m;
  timer<tbus> t(m.s.bus());
  (void)t.count();
  // The latching registers are at 0x008 and 0x00c; a read there would change nothing in
  // the model, so count the raw reads instead: three per consistent read.
  CHECK_EQ(m.s.reads(), 3u);
}

TEST_CASE("rp2350 timer: source and debug pause are written as asked") {
  timer_model m;
  timer<tbus> t(m.s.bus());
  t.set_source(timer<tbus>::source::clk_sys);
  t.run_through_debug();
  CHECK_EQ(m.s.peek(timer_regs::source::offset), 1u);
  CHECK_EQ(m.s.peek(timer_regs::dbgpause::offset), 0u);
}

TEST_CASE("rp2350 timer: an alarm ahead is armed and fires on its low word") {
  timer_model m;
  timer<tbus> t(m.s.bus());
  m.count = 1000;
  using st = timer<tbus>::alarm_state;
  REQUIRE(t.arm(2, 1100) == st::armed);
  CHECK(!t.fired(2));
  m.advance(200);
  CHECK(t.fired(2));
  t.acknowledge(2);
  CHECK(!t.fired(2));
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("rp2350 timer: arming again clears an earlier firing nobody acknowledged") {
  timer_model m;
  timer<tbus> t(m.s.bus());
  m.count = 1000;
  using st = timer<tbus>::alarm_state;
  REQUIRE(t.arm(1, 1010) == st::armed);
  m.advance(20);
  REQUIRE(t.fired(1));
  REQUIRE(t.arm(1, 5000) == st::armed); // not acknowledged in between
  CHECK(!t.fired(1));
  m.advance(4000);
  CHECK(t.fired(1));
}

TEST_CASE("rp2350 timer: an alarm already passed is reported and disarmed") {
  timer_model m;
  timer<tbus> t(m.s.bus());
  m.count = 5000;
  using st = timer<tbus>::alarm_state;
  CHECK(t.arm(0, 4000) == st::passed);
  CHECK_EQ(m.s.peek(timer_regs::armed::offset) & 1u, 0u);
  // At the edge: the count reaches the alarm on the read-back's own read, so the alarm
  // fired: armed, with its interrupt already set.
  m.count = 7000;
  CHECK(t.arm(1, 7001) == st::armed);
  CHECK(t.fired(1));
  CHECK(t.arm(4, 9000) == st::refused);
}

TEST_CASE("rp2350 timer: an alarm across the low word's wrap is ahead, not passed") {
  timer_model m;
  timer<tbus> t(m.s.bus());
  m.count = 0x1'fffffff0ull;
  using st = timer<tbus>::alarm_state;
  CHECK(t.arm(3, 0x10) == st::armed);
  m.advance(0x30);
  CHECK(t.fired(3));
}

namespace {
// The TICKS block: a CTRL register reads RUNNING (bit 1) once ENABLE (bit 0) is set.
struct tick_bus {
  std::uint32_t* regs;
  template <vtr::regs::word T>
  T read(std::uint32_t off) noexcept {
    const bool ctrl = off == ticks_regs::timer0 || off == ticks_regs::timer1;
    return static_cast<T>(regs[off / 4] | (ctrl && (regs[off / 4] & 1) ? 2u : 0u));
  }
  template <vtr::regs::word T>
  void write(std::uint32_t off, T v) noexcept {
    regs[off / 4] = static_cast<std::uint32_t>(v);
  }
};
} // namespace

TEST_CASE("rp2350 timer: the tick generator refuses cycles outside 1 to 511") {
  std::uint32_t regs[16]{};
  tick_bus b{regs};
  CHECK(!start_timer_tick(b, ticks_regs::timer0, 0));
  CHECK(!start_timer_tick(b, ticks_regs::timer0, 512));
  CHECK_EQ(regs[(ticks_regs::timer0 + ticks_regs::cycles) / 4], 0u); // refused: nothing written
  CHECK(start_timer_tick(b, ticks_regs::timer0, 12));
  CHECK_EQ(regs[(ticks_regs::timer0 + ticks_regs::cycles) / 4], 12u);
  CHECK_EQ(regs[(ticks_regs::timer0 + ticks_regs::ctrl) / 4], ticks_regs::ctrl_enable);
}

// --- GPIO ----------------------------------------------------------------------------------

namespace {
using testing::faults;
using testing::gbus;
gpio<gbus> make(gpio_model& m) { return testing::make_gpio(m); }
} // namespace

TEST_CASE("rp2350 gpio: a pin at reset is isolated with its pull-down; configure releases it") {
  gpio_model m;
  auto g = make(m);
  CHECK(!m.level[28]);
  REQUIRE(g.configure(38, function::i2c, {pull::up, drive::ma4, true, true, true, false}));
  CHECK_EQ(m.ctrl(38) & 0x1f, 3u);
  CHECK_EQ(m.pad(38) & gpio_regs::pad_iso, 0u);
  CHECK(m.pad(38) & gpio_regs::pad_pue);
  CHECK(m.pad(38) & gpio_regs::pad_ie);
  CHECK(m.level[38]); // pulled up
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 gpio: an output starting high rises once, with no low pulse") {
  gpio_model m;
  auto g = make(m);
  REQUIRE(g.output(25, true)); // SYN_OE_N: outputs off at reset (pulled up outside)
  CHECK(m.level[25]);
  CHECK_EQ(m.transitions(25), 1u);
  CHECK(m.driven(25));
  // A pin held up from outside before the MCU drives it: no transition at all.
  m.drive(19, gpio_model::ext::high);
  m.drive(19, gpio_model::ext::none);
  m.changes.clear();
  m.drive(19, gpio_model::ext::high);
  const unsigned before = m.transitions(19);
  REQUIRE(g.output(19, true));
  m.drive(19, gpio_model::ext::none);
  CHECK_EQ(m.transitions(19), before);
  CHECK_EQ(m.contention, 0u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 gpio: the new pull and the new function reach the pin together") {
  // An output starting low with a pull-up, from reset (pulled down, isolated): the pull-up
  // must not show before the function that drives the pin low (9.7).
  gpio_model m;
  auto g = make(m);
  pad_config pad;
  pad.pull_mode = pull::up;
  REQUIRE(g.output(23, false, pad));
  CHECK(!m.level[23]);
  CHECK_EQ(m.transitions(23), 0u);
  CHECK(m.driven(23));
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 gpio: write, toggle and read on the low and high banks") {
  gpio_model m;
  auto g = make(m);
  REQUIRE(g.output(28, false)); // XIN_SEL: TCXO at reset
  REQUIRE(g.output(46, false)); // OCXO_PWR_EN on the HI registers
  g.write(28, true);
  g.write(46, true);
  CHECK(m.level[28]);
  CHECK(m.level[46]);
  CHECK(g.read(28));
  CHECK(g.read(46));
  g.toggle(46);
  CHECK(!m.level[46]);
  CHECK(!g.read(46));
  CHECK(m.level[28]); // the low bank untouched
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 gpio: an input reads what the outside drives") {
  gpio_model m;
  auto g = make(m);
  REQUIRE(g.input(17, pull::none)); // ANT_FAULT_N, pulled up outside
  m.drive(17, gpio_model::ext::high);
  CHECK(g.read(17));
  m.drive(17, gpio_model::ext::low);
  CHECK(!g.read(17));
  CHECK(!m.driven(17));
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 gpio: release stops driving a pin and leaves its pull") {
  gpio_model m;
  auto g = make(m);
  REQUIRE(g.output(4, true)); // MCU_U1_TX as a GPIO
  CHECK(m.driven(4));
  REQUIRE(g.release(4, pull::down)); // +3V3_GNSS off: stop driving the receiver
  CHECK(!m.driven(4));
  CHECK(!m.level[4]);
  CHECK_EQ(m.ctrl(4) & 0x1f, 31u);
  CHECK(m.pad(4) & gpio_regs::pad_od);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 gpio: pins past 47 are refused and touch nothing") {
  gpio_model m;
  auto g = make(m);
  const auto w = m.io.writes() + m.pads.writes() + m.sio.writes();
  CHECK(!g.configure(48, function::sio));
  CHECK(!g.output(48, true));
  CHECK(!g.input(60));
  CHECK(!g.release(48));
  g.write(48, true);
  g.toggle(99);
  g.enable_interrupt(48, edge_high);
  g.acknowledge(48, edge_high);
  CHECK(!g.read(48));
  CHECK_EQ(g.pending(48), 0u);
  CHECK_EQ(m.io.writes() + m.pads.writes() + m.sio.writes(), w);
}

TEST_CASE("rp2350 gpio: a falling edge interrupts proc 0 until acknowledged") {
  gpio_model m;
  auto g = make(m);
  REQUIRE(g.input(15, pull::none)); // TDC1_INT_N
  m.drive(15, gpio_model::ext::high);
  // An edge from before the enable does not count.
  m.drive(15, gpio_model::ext::low);
  m.drive(15, gpio_model::ext::high);
  g.enable_interrupt(15, edge_low);
  CHECK_EQ(g.pending(15), 0u);
  m.drive(15, gpio_model::ext::low);
  CHECK_EQ(g.pending(15), edge_low);
  CHECK_EQ(g.pending(16), 0u); // the neighbour in the same register
  g.acknowledge(15, edge_low);
  CHECK_EQ(g.pending(15), 0u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE("rp2350 gpio: a level interrupt follows the pin and needs no acknowledge") {
  gpio_model m;
  auto g = make(m);
  REQUIRE(g.input(18, pull::none)); // SYN_INT_N
  m.drive(18, gpio_model::ext::high);
  g.enable_interrupt(18, level_low);
  CHECK_EQ(g.pending(18), 0u);
  m.drive(18, gpio_model::ext::low);
  CHECK_EQ(g.pending(18), level_low);
  m.drive(18, gpio_model::ext::high);
  CHECK_EQ(g.pending(18), 0u);
  // Re-enabling with other events replaces the old ones.
  g.enable_interrupt(18, edge_high);
  m.drive(18, gpio_model::ext::low);
  CHECK_EQ(g.pending(18), 0u);
  CHECK_EQ(faults(m), 0u);
}

TEST_CASE(
    "rp2350 gpio: the I2C recovery lines are open drain on SIO, then the I2C function again") {
  gpio_model m;
  auto g = make(m);
  gpio_i2c_lines<gbus> lines(g, 38, 39);
  lines.to_i2c();
  CHECK_EQ(m.ctrl(38) & gpio_regs::ctrl_funcsel_mask, static_cast<std::uint32_t>(function::i2c));
  CHECK_EQ(m.ctrl(39) & gpio_regs::ctrl_funcsel_mask, static_cast<std::uint32_t>(function::i2c));
  CHECK(m.pad(38) & gpio_regs::pad_pue);
  lines.to_gpio();
  CHECK_EQ(m.ctrl(38) & gpio_regs::ctrl_funcsel_mask, static_cast<std::uint32_t>(function::sio));
  CHECK(!m.driven(38));
  CHECK(!m.driven(39));
  CHECK(lines.sda()); // released: the pull-up holds it high
  CHECK(lines.scl());
  lines.pull_sda(true);
  CHECK(m.driven(38));
  CHECK(!lines.sda()); // pulled low, never driven high
  lines.pull_sda(false);
  CHECK(lines.sda());
  m.drive(39, gpio_model::ext::low); // a device holding SCL
  CHECK(!lines.scl());
  lines.pull_scl(true);
  lines.pull_scl(false);
  CHECK_EQ(m.contention, 0u); // the pin only ever pulls low, so never fights the device
  m.drive(39, gpio_model::ext::none);
  lines.to_i2c();
  CHECK_EQ(m.ctrl(39) & gpio_regs::ctrl_funcsel_mask, static_cast<std::uint32_t>(function::i2c));
  CHECK_EQ(faults(m), 0u);
}
