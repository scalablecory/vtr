// rp1 I2C: rp1::i2c_block on the simulated RP1, with designware's DW_apb_i2c model attached
// as I2C1 and its interrupt as the block's MSI-X source (vector 8), and the bus-clear lines
// through GPIO bank 0's overrides (the GPIO model) wired to the bus model. Decision 0088's
// I2C contract, polled and by MSI; the block's checks; the rate from clk_sys; a bus clear
// through the pads; and nothing reaching an unmodelled block.
#include "designware_rig.hpp"
#include "gpio_model.hpp"

#include <cstdio>
#include <cstdlib>
#include <vtr/coro/task.hpp>
#include <vtr/designware/testing/i2c_model.hpp>
#include <vtr/i2c/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/i2c.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using designware::testing::i2c_model;
using i2c::message;
using i2c::testing::recorder;

namespace {

constexpr auto no_i2c_error = static_cast<i2c::error>(0xff);
constexpr unsigned i2c1_vector = 8;               // Table 2's I2C1 interrupt
constexpr std::uint32_t sda_pin = 2, scl_pin = 3; // the header's I2C1 pair
constexpr unsigned msi_line = 9;

using gmodel = gpio_model<model>;
using bank_t = rp1::gpio_bank<window, false>;
using lines_t = rp1::i2c_gpio_lines<window, false>;
using block_t = rp1::i2c_block<window, vclock, lines_t>;
using bare_block_t = rp1::i2c_block<window, vclock>;

static_assert(i2c::controller<block_t>);
static_assert(designware::i2c_lines<lines_t>);

inline rp1::gpio_blocks<window> blocks_of(chip& c) {
  auto r = rp1::claim_gpio(c);
  if (!r)
    std::abort(); // the chip is brought up just before: a claim cannot fail
  return std::move(*r);
}
inline rp1::peripheral<window> claim(chip& c, rp1::block_id id) {
  auto r = c.claim(id);
  if (!r)
    std::abort();
  return std::move(*r);
}
inline lines_t lines_of(bank_t& b) {
  auto r = lines_t::take(b, scl_pin, sda_pin);
  if (!r)
    std::abort();
  return std::move(*r);
}

// The Pi 5 rig: the chip, the GPIO model and bank, the bus model as I2C1, and the block.
// The bus model holds a line low through the GPIO model's drive(); the pads' pull-ups hold
// it high otherwise. A pin the host pulls and then releases is a pulse on SCL, or a STOP on
// SDA while SCL is up.
struct rig {
  explicit rig(bool irqs = false, rp1::block_id id = rp1::block_id::i2c1)
      : started(fx.bring_up(ch).has_value()), gm(fx.rp1),
        bank(blocks_of(ch), rp1::bank_voltage::v3_3), dev(bus_model, fx.rp1, rp1::block_id::i2c1),
        interrupts(irqs), blk(claim(ch, id), bus_model.clock, config(irqs), lines_of(bank)) {
    for (std::uint32_t n : {sda_pin, scl_pin})
      pads_ok = pads_ok && bank.set_pad(n, {.pull = rp1::pad_pull::up}).has_value();
    bus_model.connect(0x50, t50);
    bus_model.connect(0x51, t51);
    bus_model.hook_ctx = this;
    bus_model.on_lines = [](void* ctx) { static_cast<rig*>(ctx)->follow_bus(); };
    bus_model.on_irq = [](void* ctx, bool level) {
      static_cast<rig*>(ctx)->fx.rp1.set_source(i2c1_vector, level);
    };
    gm.hook_ctx = this;
    gm.on_pin = [](void* ctx, std::uint32_t n) { static_cast<rig*>(ctx)->follow_pin(n); };
    if (irqs)
      routed = blk.route(msi_lines{}, msi_line).has_value();
    block_started = blk.start().has_value();
  }
  static designware::i2c_config config(bool irqs) {
    return {.max_hz = 400'000, .interrupts = irqs};
  }
  void follow_bus() {
    bus_model.scl_low() ? gm.drive(scl_pin, false) : gm.release(scl_pin);
    bus_model.sda_low() ? gm.drive(sda_pin, false) : gm.release(sda_pin);
  }
  void follow_pin(std::uint32_t n) {
    if (n != scl_pin && n != sda_pin)
      return;
    const bool pulls = gm.state(n).drives;
    bool& was = n == scl_pin ? scl_pulled : sda_pulled;
    if (was && !pulls) {
      was = false;
      if (n == scl_pin)
        bus_model.scl_pulse();
      else if (!scl_pulled)
        bus_model.external_stop();
    }
    was = pulls;
  }

  fixture fx;
  chip ch;
  bool started;
  gmodel gm;
  bank_t bank;
  i2c_model bus_model;
  dw_block<i2c_model> dev;
  bool interrupts;
  block_t blk;
  recorder t50, t51;
  fixed_buffer_pool<128, 16> pool;
  bool pads_ok = true, routed = true, block_started = false;
  bool scl_pulled = false, sda_pulled = false;
  designware::testing::run_stats last{};

  [[nodiscard]] bool ready() const { return started && pads_ok && routed && block_started; }
  // Nothing reached an unmodelled block, every access was 32 bits, the bus model saw no
  // misuse, and the host never drove against the bus.
  [[nodiscard]] bool clean() const {
    return fx.rp1.unmodelled == 0 && fx.rp1.faults == 0 && bus_model.violations() == 0 &&
           gm.unknown == 0 && gm.state(sda_pin).contention == 0 &&
           gm.state(scl_pin).contention == 0;
  }

  // The contract's fixture.
  using controller_type = block_t;
  block_t& controller() { return blk; }
  recorder& target() { return t50; }
  recorder& second() { return t51; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return run_on(blk, bus_model, fx.rp1, std::move(t), interrupts, &last); }
  void inject(i2c::error e) {
    if (e == i2c::error::timeout)
      bus_model.stall_next = true;
    else
      bus_model.fail_next = true;
  }
  void lose_arbitration(std::uint32_t after) { bus_model.lose_at = static_cast<int>(after); }
  void stretch_past_bound(std::uint32_t at) {
    bus_model.stretch_at = static_cast<int>(at);
    bus_model.stretch = time::milliseconds(30);
  }
  void stick_bus(bool recoverable) { bus_model.set_sda_hold(recoverable ? 3 : -1); }
  void unstick_bus() { bus_model.set_sda_hold(0); }
};

template <class D>
task<void> send(D& d, lease buf, message msg, i2c::completion& out) {
  out = co_await d.transfer(std::move(buf), msg);
}

void run_contract(bool interrupts) {
  for (const char* name : i2c::testing::case_names) {
    rig r(interrupts);
    REQUIRE(r.ready());
    const auto res = i2c::testing::run_case(r, name);
    if (!res.ok())
      std::fprintf(stderr, "  i2c contract case %s failed at line %d: %s\n", res.suite_case,
                   res.line, res.expr);
    CHECK(res.ok());
    CHECK(r.clean());
  }
}

} // namespace

TEST_CASE("rp1 i2c: I2C1 passes the I2C contract, polled") { run_contract(false); }

TEST_CASE("rp1 i2c: I2C1 passes the I2C contract, driven by its MSI") { run_contract(true); }

TEST_CASE("rp1 i2c: a transfer by MSI polls only when one came, and acknowledges each") {
  rig r(true);
  REQUIRE(r.ready());
  auto d = r.blk.attach({i2c::address::seven(0x50), 400'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  lease buf = r.buffer();
  (void)buf.append(80);
  CHECK(r.run(send(*d, std::move(buf), message::write(80), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 80u);
  const unsigned msis = r.fx.rp1.msis_for(i2c1_vector);
  CHECK(msis > 0u);
  CHECK_EQ(r.fx.rp1.msi_count(), msis); // only I2C1's vector
  CHECK_EQ(r.fx.rp1.msis()[0].data, 0x60u + msi_line);
  CHECK(r.last.irq_polls > 0u);
  CHECK(r.last.irq_polls < 20u);                    // a FIFO's worth a wake, not a byte's
  CHECK(!r.fx.rp1.pcie().iack_masked(i2c1_vector)); // the last poll acknowledged
  CHECK(!r.fx.rp1.pcie().source(i2c1_vector));      // idle: the block's line is down
  CHECK(r.clean());
}

TEST_CASE("rp1 i2c: the rate comes from clk_sys, and the block is checked") {
  rig r;
  REQUIRE(r.ready());
  CHECK_EQ(r.blk.block().clock_hz(), 200'000'000u);
  auto d = r.blk.attach({i2c::address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  const designware::i2c_timing t = designware::i2c_timing_for(200'000'000, 100'000);
  CHECK_EQ(d->clock_hz(), t.hz);
  CHECK_EQ(r.blk.controller().fifo_depths().tx, 32u); // 3.5: 32-entry FIFOs
  // A block that is not I2C is refused before any access.
  rig wrong(false, rp1::block_id::uart0);
  CHECK(!wrong.block_started);
  CHECK_EQ(wrong.blk.start().error_or(no_i2c_error), i2c::error::invalid_argument);
  CHECK_EQ(wrong.fx.rp1.unmodelled, 0u);
}

TEST_CASE("rp1 i2c: a bus clear through the pads: nine pulses on SCL and a STOP on SDA") {
  rig r;
  REQUIRE(r.ready());
  auto d = r.blk.attach({i2c::address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  r.bus_model.set_sda_hold(3);
  CHECK(!r.gm.wire(sda_pin)); // the target holds SDA, the pads see it
  const unsigned scl_changes = r.gm.state(scl_pin).wire_changes;
  i2c::completion c;
  lease buf = r.buffer();
  auto s = buf.append(2);
  s[0] = std::byte{1};
  s[1] = std::byte{2};
  CHECK(r.run(send(*d, std::move(buf), message::write(2), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(r.bus_model.scl_pulses, 4u); // three to free SDA, the STOP's
  CHECK_EQ(r.bus_model.external_stops, 1u);
  CHECK_EQ(r.gm.state(scl_pin).wire_changes - scl_changes, 8u); // each pulse low and high
  CHECK(r.t50.got({1, 2}));
  CHECK_EQ(r.gm.state(scl_pin).ctrl & rp1::gpio_regs::ctrl_overrides_mask, 0u); // given back
  CHECK_EQ(r.gm.state(sda_pin).ctrl & rp1::gpio_regs::ctrl_overrides_mask, 0u);
  CHECK(r.clean());
}

TEST_CASE("rp1 i2c: SDA held for good through the pads is bus_stuck") {
  rig r;
  REQUIRE(r.ready());
  auto d = r.blk.attach({i2c::address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  r.bus_model.set_sda_hold(-1);
  i2c::completion c;
  CHECK(r.run(send(*d, r.buffer(), message::probe(), c)));
  CHECK_EQ(c.status.error_or(no_i2c_error), i2c::error::bus_stuck);
  CHECK_EQ(r.bus_model.scl_pulses, 9u);
  CHECK(r.clean());
}

TEST_CASE("rp1 i2c: the lines refuse a pin taken or one pin twice") {
  rig r;
  REQUIRE(r.ready());
  CHECK_EQ(lines_t::take(r.bank, 4, scl_pin).error_or(static_cast<gpio::error>(0xff)),
           gpio::error::in_use);
  CHECK_EQ(lines_t::take(r.bank, 5, 5).error_or(static_cast<gpio::error>(0xff)),
           gpio::error::invalid_argument);
  CHECK(!r.bank.taken(4)); // the first pin went back when the second was refused
}

TEST_CASE("rp1 i2c: a dropped link is fault") {
  rig r;
  REQUIRE(r.ready());
  auto d = r.blk.attach({i2c::address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  r.fx.rp1.link_down();
  i2c::completion c;
  CHECK(r.run(send(*d, r.buffer(), message::probe(), c)));
  CHECK_EQ(c.status.error_or(no_i2c_error), i2c::error::fault);
}
