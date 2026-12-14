// RP1's clock outputs (gpclk.hpp) against the simulated RP1's CLOCKS_MAIN and PLL models:
// the 16.16 divider, Table 4's GPCLK pins, the output enabled only after its generator runs
// and disabled before it changes, the parent PLL's lock, and the refusals.
#include "fixture.hpp"

#include <vtr/rp1/clocks.hpp>
#include <vtr/rp1/gpclk.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using rp1::block_id;
using rp1::error;

namespace {
constexpr rp1::pll_config sys_200{.fbdiv_int = 20, .fbdiv_frac = 0, .postdiv1 = 5, .postdiv2 = 1};

[[nodiscard]] std::uint32_t oe(rp1::peripheral<window>& clocks) {
  return clocks.registers().read<std::uint32_t>(rp1::gpclk_regs::oe_ctrl);
}
} // namespace

// Table 4's GPCLK cells.
static_assert(rp1::gpclk_pin_function(4, 0) == rp1::gpio_function::a0);
static_assert(rp1::gpclk_pin_function(20, 0) == rp1::gpio_function::a3);
static_assert(rp1::gpclk_pin_function(5, 1) == rp1::gpio_function::a0);
static_assert(rp1::gpclk_pin_function(18, 1) == rp1::gpio_function::a8);
static_assert(rp1::gpclk_pin_function(21, 1) == rp1::gpio_function::a3);
static_assert(rp1::gpclk_pin_function(6, 2) == rp1::gpio_function::a0);
static_assert(!rp1::gpclk_pin_function(4, 1).has_value());
static_assert(!rp1::gpclk_pin_function(7, 0).has_value());
static_assert(rp1::has_function(18, *rp1::gpclk_pin_function(18, 1)));
static_assert(rp1::gpclk_generator(0) == rp1::generator::gp0);
static_assert(rp1::gpclk_generator(5) == rp1::generator::gp5);

TEST_CASE("rp1 gpclk: the divider is the 16.16 value nearest the ratio, refused outside its "
          "fields") {
  const auto ten = rp1::gpclk_divider(50'000'000, 10'000'000);
  REQUIRE(ten.has_value());
  CHECK_EQ(ten->integer, 5u);
  CHECK_EQ(ten->frac, 0u);
  // 200 MHz to 12.288 MHz: 16.2760416.. x 65536 = 1066666.67, rounded to 16 + 18091/65536.
  const auto mclk = rp1::gpclk_divider(200'000'000, 12'288'000);
  REQUIRE(mclk.has_value());
  CHECK_EQ(mclk->integer, 16u);
  CHECK_EQ(mclk->frac, 18'091u);
  const std::uint64_t got = mclk->output_hz(200'000'000);
  CHECK(got >= 12'287'900u);
  CHECK(got <= 12'288'100u);
  CHECK(rp1::gpclk_divider(50'000'000, 50'000'000).has_value());  // 1.0
  CHECK(!rp1::gpclk_divider(50'000'000, 50'001'000).has_value()); // below 1.0
  CHECK(rp1::gpclk_divider(50'000'000, 763).has_value());         // 65530.xx
  CHECK(!rp1::gpclk_divider(50'000'000, 762).has_value());        // past 0xffff.ffff
  CHECK(!rp1::gpclk_divider(0, 1).has_value());
  CHECK(!rp1::gpclk_divider(1, 0).has_value());
}

TEST_CASE("rp1 gpclk: a start runs the generator before the pad output, a stop the reverse") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto clocks = c.claim(block_id::clocks_main);
  REQUIRE(clocks.has_value());
  rp1::clock_output<window> gp1(*clocks, 1);
  const auto rate = gp1.start({.src = 1, .auxsrc = 3, .parent_hz = 200'000'000}, 25'000'000);
  REQUIRE(rate.has_value());
  CHECK_EQ(*rate, 25'000'000u);
  CHECK_EQ(gp1.rate_hz(), 25'000'000u);
  const auto g = rp1::read_generator(clocks->registers(), rp1::generator::gp1);
  REQUIRE(g.has_value());
  CHECK(g->enabled);
  CHECK_EQ(g->div.integer, 8u);
  CHECK_EQ(*g->selected, 1u);
  CHECK_EQ(oe(*clocks), 1u << 1);
  // Another rate on the running output: off, reprogrammed, on.
  REQUIRE(gp1.start({.src = 1, .auxsrc = 3, .parent_hz = 200'000'000}, 10'000'000).has_value());
  CHECK_EQ(rp1::read_generator(clocks->registers(), rp1::generator::gp1)->div.integer, 20u);
  CHECK_EQ(oe(*clocks), 1u << 1);
  // A second output leaves the first's enable alone (2.4's set and clear aliases).
  rp1::clock_output<window> gp0(*clocks, 0);
  REQUIRE(gp0.start({.src = 1, .auxsrc = 0, .parent_hz = 50'000'000}, 1'000'000).has_value());
  CHECK_EQ(oe(*clocks), 3u);
  REQUIRE(gp1.stop().has_value());
  CHECK_EQ(oe(*clocks), 1u);
  CHECK(!rp1::read_generator(clocks->registers(), rp1::generator::gp1)->enabled);
  CHECK_EQ(gp1.rate_hz(), 0u);
  CHECK_EQ(f.rp1.clocks().oe_glitches, 0u);
  CHECK_EQ(f.rp1.unmodelled, 0u);
}

TEST_CASE("rp1 gpclk: a parent PLL without LOCK is refused, a locked one accepted") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto clocks = c.claim(block_id::clocks_main);
  auto pll = c.claim(block_id::pll_sys);
  REQUIRE(clocks.has_value());
  REQUIRE(pll.has_value());
  rp1::clock_output<window> gp2(*clocks, 2);
  const rp1::gpclk_source from_sys{.src = 1, .auxsrc = 1, .parent_hz = 200'000'000};
  CHECK_EQ(gp2.start(from_sys, 1'000'000, pll->registers()).error_or(no_error), error::not_started);
  CHECK_EQ(oe(*clocks), 0u);
  CHECK(!rp1::read_generator(clocks->registers(), rp1::generator::gp2)->enabled);
  rp1::pll_lock<window> lock(pll->registers(), sys_200, f.cfg.now);
  while (const auto next = lock.poll(f.cfg.now))
    f.cfg.now = *next;
  REQUIRE(lock.outcome().has_value());
  REQUIRE(lock.outcome()->has_value());
  const auto ok = gp2.start(from_sys, 1'000'000, pll->registers());
  REQUIRE(ok.has_value());
  CHECK_EQ(*ok, 1'000'000u);
  CHECK_EQ(oe(*clocks), 1u << 2);
  CHECK_EQ(f.rp1.clocks().oe_glitches, 0u);
}

TEST_CASE("rp1 gpclk: a bad output, divider, source or block is refused before any write") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto clocks = c.claim(block_id::clocks_main);
  REQUIRE(clocks.has_value());
  const std::uint32_t ctrl0 =
      clocks->registers().read<std::uint32_t>(rp1::info(rp1::generator::gp0).ctrl);
  const rp1::gpclk_source ok{.src = 1, .auxsrc = 0, .parent_hz = 50'000'000};
  rp1::clock_output<window> gp6(*clocks, 6);
  CHECK_EQ(gp6.start(ok, 1'000'000).error_or(no_error), error::invalid_argument);
  CHECK_EQ(gp6.stop().error_or(no_error), error::invalid_argument);
  rp1::clock_output<window> gp0(*clocks, 0);
  CHECK_EQ(gp0.start(ok, 100'000'000).error_or(no_error),
           error::invalid_argument); // faster than the parent
  CHECK_EQ(gp0.start({.src = 4, .auxsrc = 0, .parent_hz = 50'000'000}, 1'000).error_or(no_error),
           error::invalid_argument);
  CHECK_EQ(
      gp0.start({.src = 1, .auxsrc = 32, .parent_hz = 50'000'000}, 1'000'000).error_or(no_error),
      error::invalid_argument);
  CHECK_EQ(gp0.start({.src = 1, .auxsrc = 0, .parent_hz = 0}, 1'000'000).error_or(no_error),
           error::invalid_argument);
  CHECK_EQ(clocks->registers().read<std::uint32_t>(rp1::info(rp1::generator::gp0).ctrl), ctrl0);
  CHECK_EQ(oe(*clocks), 0u);
  auto uart = c.claim(block_id::uart0); // no atomic aliases: not CLOCKS_MAIN
  REQUIRE(uart.has_value());
  rp1::clock_output<window> wrong(*uart, 0);
  CHECK_EQ(wrong.start(ok, 1'000'000).error_or(no_error), error::invalid_argument);
  CHECK_EQ(f.rp1.unmodelled, 0u);
}

TEST_CASE("rp1 gpclk: CLOCKS_MAIN or the PLL reading all ones is device_gone") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto clocks = c.claim(block_id::clocks_main);
  auto pll = c.claim(block_id::pll_audio);
  REQUIRE(clocks.has_value());
  REQUIRE(pll.has_value());
  rp1::clock_output<window> gp0(*clocks, 0);
  f.rp1.link_down();
  const rp1::gpclk_source src{.src = 1, .auxsrc = 0, .parent_hz = 50'000'000};
  CHECK_EQ(gp0.start(src, 1'000'000).error_or(no_error), error::device_gone);
  CHECK_EQ(gp0.start(src, 1'000'000, pll->registers()).error_or(no_error), error::device_gone);
  CHECK_EQ(gp0.stop().error_or(no_error), error::device_gone);
}
