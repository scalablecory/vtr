// rp1 I2S: rp1::i2s_block on the simulated RP1, with designware's DW_apb_i2s model attached
// as I2S0 (a master build, source 14) or I2S1 (a slave build, source 15) and its interrupt as
// the block's MSI-X source, clk_i2s set to 1.536 MHz (48 kHz of 16-bit slots). Decision
// 0088's I2S contract on I2S0, polled and by MSI; clk_i2s unknown refused until set, and a
// new rate taken at the next open; I2S1 in the target role with and without the far end's
// clock; the pins of Table 4; a dropped link; and nothing reaching an unmodelled block.
#include "designware_rig.hpp"

#include <cstdio>
#include <cstdlib>
#include <vtr/coro/task.hpp>
#include <vtr/designware/testing/i2s_model.hpp>
#include <vtr/i2s/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rp1/i2s.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using designware::testing::i2s_model;

namespace {

constexpr auto no_i2s_error = static_cast<i2s::error>(0xff);
constexpr unsigned msi_line = 13;
constexpr std::uint32_t clk_i2s_hz = 1'536'000;

using block_t = rp1::i2s_block<window, vclock>;
static_assert(i2s::controller<block_t>);

inline rp1::peripheral<window> claim(chip& c, rp1::block_id id) {
  auto r = c.claim(id);
  if (!r)
    std::abort(); // the chip is brought up just before: a claim cannot fail
  return std::move(*r);
}

// The source a block's interrupt is (Table 2: I2S0 to I2S2 are 14 to 16).
constexpr unsigned vector_of(rp1::block_id id) {
  return 14 + static_cast<unsigned>(id) - static_cast<unsigned>(rp1::block_id::i2s0);
}

// The Pi 5 rig: the chip with clk_i2s's rate set (0: left unknown), the bus model as block
// `id` (a slave build for I2S1 and I2S2) with the contract's wire at its far end, and the
// block (by MSI when `irqs`).
struct rig {
  explicit rig(bool irqs = false, rp1::block_id id = rp1::block_id::i2s0,
               std::uint32_t clock_hz = clk_i2s_hz)
      : started(bring(fx, ch, clock_hz)), bus_model(options_for(id)), dev(bus_model, fx.rp1, id),
        interrupts(irqs), vector(vector_of(id)),
        blk(claim(ch, id), bus_model.clock, designware::i2s_config{.interrupts = irqs}) {
    bus_model.hook_ctx = this;
    bus_model.on_irq = [](void* ctx, bool level) {
      auto* r = static_cast<rig*>(ctx);
      r->fx.rp1.set_source(r->vector, level);
    };
    bus_model.connect(&far, &far);
    if (irqs)
      routed = blk.route(msi_lines{}, msi_line).has_value();
    start_error = blk.start().error_or(no_i2s_error);
  }
  static bool bring(fixture& f, chip& c, std::uint32_t clock_hz) {
    if (!f.bring_up(c).has_value())
      return false;
    c.set_clock_hz(rp1::clock_id::i2s, clock_hz);
    return true;
  }
  static i2s_model::options options_for(rp1::block_id id) {
    return {.master = id == rp1::block_id::i2s0};
  }

  fixture fx;
  chip ch;
  bool started;
  i2s_model bus_model;
  dw_block<i2s_model> dev;
  bool interrupts;
  unsigned vector;
  block_t blk;
  i2s::testing::wire far;
  fixed_buffer_pool<512, 16> pool;
  bool routed = true;
  i2s::error start_error = no_i2s_error;
  designware::testing::run_stats last{};

  [[nodiscard]] bool ready() const { return started && routed && start_error == no_i2s_error; }
  [[nodiscard]] bool clean() const {
    return fx.rp1.unmodelled == 0 && fx.rp1.faults == 0 && bus_model.violations() == 0;
  }

  // The contract's fixture.
  using controller_type = block_t;
  block_t& controller() { return blk; }
  i2s::testing::wire& far_end() { return far; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return run_on(blk, bus_model, fx.rp1, std::move(t), interrupts, &last); }
  void pass(std::uint32_t frames) {
    bus_model.advance_to(bus_model.clock.at +
                         bus_model.frame_time() * static_cast<std::int64_t>(frames));
  }
  void inject(i2s::error e) {
    if (e == i2s::error::timeout)
      bus_model.stall = true;
    else
      bus_model.txfo_next = true;
  }
};

void run_contract(bool interrupts) {
  for (const char* name : i2s::testing::case_names) {
    rig r(interrupts);
    REQUIRE(r.ready());
    const auto res = i2s::testing::run_case(r, name);
    if (!res.ok())
      std::fprintf(stderr, "  i2s contract case %s failed at line %d: %s\n", res.suite_case,
                   res.line, res.expr);
    CHECK(res.ok());
    CHECK(r.clean());
    if (interrupts && std::string_view(name) == "play")
      CHECK(r.last.irq_polls > 0); // the MSI moved it
  }
}

lease frames16(rig& r, std::uint32_t frames) {
  lease buf = r.buffer();
  auto s = buf.append(4 * frames);
  for (std::uint32_t i = 0; i < 2 * frames; ++i)
    i2s::store_sample(s, i, 16, static_cast<std::int32_t>(i + 1));
  return buf;
}

i2s::stream_config stereo(i2s::role role = i2s::role::controller, std::uint8_t slot = 0) {
  i2s::stream_config c;
  c.role = role;
  c.slot_bits = slot;
  return c;
}

task<void> play_and_capture(block_t::port_type& p, lease out, lease in, i2s::completion& wrote,
                            i2s::completion& read) {
  wrote = co_await p.write(std::move(out));
  read = co_await p.read(std::move(in), 2);
}

i2s::error err(const i2s::completion& c) { return c.status.error_or(no_i2s_error); }

} // namespace

TEST_CASE("rp1 i2s: I2S0 passes the I2S contract, polled") { run_contract(false); }
TEST_CASE("rp1 i2s: I2S0 passes the I2S contract, driven by its MSI") { run_contract(true); }

TEST_CASE("rp1 i2s: clk_i2s unknown is refused until set, and a new rate holds at open") {
  rig r(false, rp1::block_id::i2s0, 0);
  REQUIRE(r.started);
  CHECK_EQ(r.start_error, i2s::error::unsupported);
  CHECK_EQ(r.blk.open(stereo()).error(), i2s::error::unsupported);
  r.ch.set_clock_hz(rp1::clock_id::i2s, clk_i2s_hz);
  CHECK(r.blk.start().has_value());
  {
    auto p = r.blk.open(stereo());
    REQUIRE(p.has_value());
    CHECK_EQ(p->frame_rate(), 48'000u);
    CHECK_EQ(r.blk.open(stereo()).error(), i2s::error::in_use);
  }
  // 48 kHz of 32-bit slots needs twice the clock: refused at 1.536 MHz, opened at 3.072.
  CHECK_EQ(r.blk.open(stereo(i2s::role::controller, 32)).error(), i2s::error::unsupported);
  r.ch.set_clock_hz(rp1::clock_id::i2s, 2 * clk_i2s_hz);
  auto wide = r.blk.open(stereo(i2s::role::controller, 32));
  REQUIRE(wide.has_value());
  CHECK_EQ(wide->frame_rate(), 48'000u);
  CHECK(r.clean());
}

TEST_CASE("rp1 i2s: Table 4 puts I2S0 on a2 and I2S1 on a4 over GPIO 18 to 27") {
  unsigned on_a2 = 0, on_a4 = 0, elsewhere = 0;
  for (std::uint32_t pin = 0; pin < 28; ++pin) {
    const auto i2s0 = rp1::i2s_pin_function(pin, 0), i2s1 = rp1::i2s_pin_function(pin, 1);
    const bool in_range = pin >= 18 && pin <= 27;
    if (i2s0 == rp1::gpio_function::a2 && in_range && rp1::has_function(pin, *i2s0))
      ++on_a2;
    if (i2s1 == rp1::gpio_function::a4 && in_range && rp1::has_function(pin, *i2s1))
      ++on_a4;
    if (!in_range && (i2s0 || i2s1))
      ++elsewhere;
    if (rp1::i2s_pin_function(pin, 2))
      ++elsewhere; // I2S2 has no pins in bank 0
  }
  CHECK_EQ(on_a2, 10u);
  CHECK_EQ(on_a4, 10u);
  CHECK_EQ(elsewhere, 0u);
  CHECK(!rp1::i2s_pin_function(28, 0));
  CHECK(rp1::is_i2s(rp1::block_id::i2s2) && !rp1::is_i2s(rp1::block_id::spi0));
}

TEST_CASE("rp1 i2s: a block that is not I2S is refused") {
  fixture fx;
  chip ch;
  REQUIRE(fx.bring_up(ch).has_value());
  ch.set_clock_hz(rp1::clock_id::i2s, clk_i2s_hz);
  i2s_model unused;
  block_t blk(claim(ch, rp1::block_id::spi0), unused.clock, {});
  CHECK_EQ(blk.start().error_or(no_i2s_error), i2s::error::invalid_argument);
  CHECK_EQ(fx.rp1.unmodelled, 0u);
}

TEST_CASE("rp1 i2s: a restart refused for its unknown clock leaves the open port at work") {
  rig r(false);
  REQUIRE(r.ready());
  {
    auto p = r.blk.open(stereo());
    REQUIRE(p.has_value());
    CHECK_EQ(r.blk.start().error_or(no_i2s_error), i2s::error::in_use);
    r.ch.set_clock_hz(rp1::clock_id::i2s, 0);
    CHECK_EQ(r.blk.start().error_or(no_i2s_error), i2s::error::unsupported);
    r.far.next = 7;
    i2s::completion wrote, read;
    REQUIRE(r.run(play_and_capture(*p, frames16(r, 2), r.buffer(), wrote, read)));
    CHECK_EQ(err(wrote), no_i2s_error);
    CHECK_EQ(err(read), no_i2s_error);
    CHECK(r.far.heard({1, 2, 3, 4}));
  }
  CHECK_EQ(r.blk.open(stereo()).error(), i2s::error::unsupported);
  r.ch.set_clock_hz(rp1::clock_id::i2s, clk_i2s_hz);
  CHECK(r.blk.open(stereo()).has_value()); // no start needed: the block was not touched
  CHECK(r.clean());
}

TEST_CASE("rp1 i2s: I2S1 takes the far end's clock in the target role, by MSI") {
  rig r(true, rp1::block_id::i2s1);
  REQUIRE(r.ready());
  CHECK(!r.blk.controller().build().master);
  CHECK_EQ(r.blk.open(stereo()).error(), i2s::error::unsupported); // it drives no clock
  auto p = r.blk.open(stereo(i2s::role::target));
  REQUIRE(p.has_value());
  // No clock yet: the write times out at its bound.
  i2s::completion wrote, read;
  REQUIRE(r.run(play_and_capture(*p, frames16(r, 2), r.buffer(), wrote, read)));
  CHECK_EQ(err(wrote), i2s::error::timeout);
  CHECK_EQ(err(read), i2s::error::timeout);
  // The far end's clock comes.
  r.bus_model.set_far_rate(48'000);
  r.far.next = 7;
  i2s::completion wrote2, read2;
  REQUIRE(r.run(play_and_capture(*p, frames16(r, 2), r.buffer(), wrote2, read2)));
  CHECK_EQ(err(wrote2), no_i2s_error);
  CHECK(r.far.heard({1, 2, 3, 4}));
  CHECK_EQ(err(read2), no_i2s_error);
  CHECK(i2s::load_sample(read2.buffer.bytes(), 0, 16) >= 7);
  CHECK(r.last.irq_polls > 0);
  CHECK(r.clean());
}

TEST_CASE("rp1 i2s: a dropped link is fault") {
  rig r(true);
  REQUIRE(r.ready());
  auto p = r.blk.open(stereo());
  REQUIRE(p.has_value());
  r.fx.rp1.link_down();
  i2s::completion wrote, read;
  REQUIRE(r.run(play_and_capture(*p, frames16(r, 2), r.buffer(), wrote, read)));
  CHECK_EQ(err(wrote), i2s::error::fault);
  CHECK_EQ(err(read), i2s::error::fault);
  CHECK(r.blk.controller().stats().gone >= 2);
  CHECK(r.clean());
}
