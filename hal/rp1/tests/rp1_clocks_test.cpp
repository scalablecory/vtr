// RP1's block table, clock rates, PLLs and clock generators (clocks.hpp) against the
// simulated RP1's CLOCKS_MAIN and PLL models.
#include "fixture.hpp"

#include <vtr/rp1/clocks.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using rp1::block_id;
using rp1::error;

namespace {
// pll_sys as the Pi 5's tree sets it: a 1 GHz VCO (50 MHz x 20), divided by 5 x 1: 200 MHz.
constexpr rp1::pll_config sys_200{.fbdiv_int = 20, .fbdiv_frac = 0, .postdiv1 = 5, .postdiv2 = 1};
// pll_audio: 1.536 GHz, 50 MHz x 30.72 (a fractional divider).
constexpr rp1::pll_config audio{
    .fbdiv_int = 30, .fbdiv_frac = 0xb8'51ec, .postdiv1 = 5, .postdiv2 = 5};

// Drives a stepper to its end, advancing the configuration space's clock; the polls taken.
template <class Stepper>
unsigned run(fixture& f, Stepper& s) {
  unsigned polls = 0;
  while (const auto next = s.poll(f.cfg.now)) {
    f.cfg.now = *next > f.cfg.now ? *next : f.cfg.now + 1;
    if (++polls > 100'000)
      break;
  }
  return polls;
}
} // namespace

// --- the block table -----------------------------------------------------------------------

TEST_CASE("rp1 blocks: Table 2's blocks are in address order, disjoint and inside BAR1") {
  std::uint64_t end = 0;
  for (unsigned b = 0; b + 1 < rp1::block_count; ++b) {
    const auto& i = rp1::info(static_cast<block_id>(b));
    CHECK(i.offset >= end);
    end = std::uint64_t{i.offset} + i.bytes;
    CHECK(end <= model::bar1_bytes);
  }
  CHECK_EQ(rp1::info(block_id::pcie).offset, 0x10'8000u);
  CHECK_EQ(rp1::info(block_id::io_bank0).offset, 0xd'0000u);
  CHECK_EQ(rp1::info(block_id::dma).offset, 0x18'8000u);
  CHECK_EQ(rp1::info(block_id::usbhost1).bytes, 0x10'0000u);
}

TEST_CASE("rp1 blocks: each of the 61 sources belongs to one block, the USB hosts' are edges") {
  unsigned owners[rp1::source_count]{};
  for (unsigned b = 0; b < rp1::block_count; ++b) {
    const auto& i = rp1::info(static_cast<block_id>(b));
    for (unsigned k = 0; k < i.sources; ++k) {
      REQUIRE(i.first_source + k < rp1::source_count);
      ++owners[i.first_source + k];
    }
  }
  for (unsigned s = 0; s < rp1::source_count; ++s)
    CHECK_EQ(owners[s], s == 57 ? 0u : 1u); // 57 is PROC_MISC: RP1's own processors'
  for (unsigned s = 0; s < rp1::source_count; ++s)
    CHECK_EQ(rp1::edge_source(s), s >= 30 && s < 40);
}

TEST_CASE("rp1 clocks: a block reports its clock's rate, which the composition can correct") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto i2c = c.claim(block_id::i2c5);
  auto uart = c.claim(block_id::uart3);
  auto pwm = c.claim(block_id::pwm1);
  auto i2s = c.claim(block_id::i2s0);
  REQUIRE(i2c.has_value());
  REQUIRE(uart.has_value());
  REQUIRE(pwm.has_value());
  REQUIRE(i2s.has_value());
  CHECK_EQ(i2c->clock_hz(), 200'000'000u);
  CHECK_EQ(uart->clock_hz(), 48'000'000u);
  CHECK_EQ(pwm->clock_hz(), 50'000'000u);
  CHECK_EQ(i2s->clock_hz(), 0u);
  c.set_clock_hz(rp1::clock_id::i2s, 12'288'000);
  CHECK_EQ(i2s->clock_hz(), 12'288'000u);
  c.set_clock_hz(rp1::clock_id::none, 1);
  CHECK_EQ(c.clock_hz(rp1::clock_id::none), 0u);
}

// --- PLLs ------------------------------------------------------------------------------------

TEST_CASE("rp1 clocks: a PLL setting is refused outside the VCO's range or the dividers'") {
  CHECK(sys_200.valid());
  CHECK(audio.valid());
  CHECK_EQ(sys_200.output_hz(), 200'000'000u);
  CHECK_EQ(audio.vco_hz() / 1000, 1'536'000u);
  CHECK(!rp1::pll_config{.fbdiv_int = 15}.valid()); // 750 MHz VCO
  CHECK(rp1::pll_config{.fbdiv_int = 16}.valid());  // 800 MHz
  CHECK(rp1::pll_config{.fbdiv_int = 48}.valid());  // 2.4 GHz
  CHECK(!rp1::pll_config{.fbdiv_int = 48, .fbdiv_frac = 1}.valid());
  CHECK(!rp1::pll_config{.fbdiv_int = 20, .fbdiv_frac = 1u << 24}.valid());
  CHECK(!rp1::pll_config{.fbdiv_int = 20, .postdiv1 = 0}.valid());
  CHECK(!rp1::pll_config{.fbdiv_int = 20, .postdiv1 = 8}.valid());
  CHECK(!rp1::pll_config{.fbdiv_int = 20, .postdiv2 = 0}.valid());
  CHECK(!rp1::pll_config{.fbdiv_int = 20, .postdiv2 = 8}.valid());
  CHECK(!rp1::pll_config{.fbdiv_int = 20, .xosc_hz = 0}.valid());
  // Another reference moves the VCO's lower bound with it: 25 MHz x 32 is 800 MHz.
  CHECK(rp1::pll_config{.fbdiv_int = 32, .xosc_hz = 25'000'000}.valid());
  CHECK(!rp1::pll_config{.fbdiv_int = 15, .xosc_hz = 25'000'000}.valid());
}

TEST_CASE("rp1 clocks: a PLL is reprogrammed powered down, locks within the bound, then divides") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto pll = c.claim(block_id::pll_audio);
  REQUIRE(pll.has_value());
  rp1::pll_lock<window> lock(pll->registers(), audio, f.cfg.now);
  CHECK(!f.rp1.pll(1).locked());
  const std::uint64_t start = f.cfg.now;
  run(f, lock);
  REQUIRE(lock.outcome().has_value());
  CHECK(lock.outcome()->has_value());
  CHECK(f.cfg.now - start >= 200u);  // the model's lock time
  CHECK(f.cfg.now - start < 1'000u); // polled, not waited out
  const auto now = rp1::read_pll(pll->registers());
  REQUIRE(now.has_value());
  CHECK(now->first == audio);
  CHECK(now->second);
  CHECK_EQ(f.rp1.pll(1).fbdiv_writes_powered, 0u);
  CHECK_EQ(f.rp1.pll(1).postdiv_glitches, 0u);
  const std::uint32_t pwr = pll->registers().read<std::uint32_t>(rp1::pll_reg::pwr);
  CHECK_EQ(pwr & rp1::pll_reg::pwr_dsmpd, 0u); // the modulator on for a fraction
  CHECK_EQ(pwr & rp1::pll_reg::pwr_postdivpd, 0u);
}

TEST_CASE("rp1 clocks: an integer PLL setting leaves the modulator powered down") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto pll = c.claim(block_id::pll_sys);
  REQUIRE(pll.has_value());
  rp1::pll_lock<window> lock(pll->registers(), sys_200, f.cfg.now);
  run(f, lock);
  REQUIRE(lock.outcome().has_value());
  CHECK(lock.outcome()->has_value());
  const std::uint32_t pwr = pll->registers().read<std::uint32_t>(rp1::pll_reg::pwr);
  CHECK((pwr & rp1::pll_reg::pwr_dsmpd) != 0);
  CHECK_EQ(f.rp1.pll(0).postdiv_glitches, 0u);
}

TEST_CASE("rp1 clocks: a PLL that never locks times out at the bound with its old setting back") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto pll = c.claim(block_id::pll_sys);
  REQUIRE(pll.has_value());
  rp1::pll_lock<window> first(pll->registers(), sys_200, f.cfg.now);
  run(f, first);
  REQUIRE(first.outcome()->has_value());
  const std::uint32_t pwr_before = pll->registers().read<std::uint32_t>(rp1::pll_reg::pwr);
  f.rp1.pll(0).never_lock = true;
  const std::uint64_t start = f.cfg.now;
  rp1::pll_lock<window> second(pll->registers(), {.fbdiv_int = 24, .postdiv1 = 6, .postdiv2 = 1},
                               f.cfg.now, {.bound_us = 5'000, .poll_us = 100});
  const unsigned polls = run(f, second);
  CHECK(second.outcome().value_or(still_waiting).error_or(no_error) == error::timeout);
  CHECK_EQ(f.cfg.now - start, 5'000u);
  CHECK_EQ(polls, 50u);
  const auto now = rp1::read_pll(pll->registers());
  CHECK(now->first == sys_200);
  CHECK_EQ(pll->registers().read<std::uint32_t>(rp1::pll_reg::pwr), pwr_before);
  CHECK_EQ(f.rp1.pll(0).fbdiv_writes_powered, 0u);
}

TEST_CASE("rp1 clocks: an invalid PLL setting is refused before any write") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto pll = c.claim(block_id::pll_video);
  REQUIRE(pll.has_value());
  const std::uint32_t pwr = pll->registers().read<std::uint32_t>(rp1::pll_reg::pwr);
  rp1::pll_lock<window> lock(pll->registers(), {.fbdiv_int = 60}, f.cfg.now);
  CHECK(!lock.poll(f.cfg.now).has_value());
  CHECK(lock.outcome().value_or(still_waiting).error_or(no_error) == error::invalid_argument);
  CHECK_EQ(pll->registers().read<std::uint32_t>(rp1::pll_reg::fbdiv_int), 0u);
  CHECK_EQ(pll->registers().read<std::uint32_t>(rp1::pll_reg::pwr), pwr);
}

TEST_CASE("rp1 clocks: a PLL that reads all ones is gone, at the start and while waiting") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto pll = c.claim(block_id::pll_sys);
  REQUIRE(pll.has_value());
  rp1::pll_lock<window> waiting(pll->registers(), sys_200, f.cfg.now);
  CHECK(waiting.poll(f.cfg.now).has_value());
  f.rp1.link_down();
  CHECK(!waiting.poll(f.cfg.now).has_value());
  CHECK(waiting.outcome().value_or(still_waiting).error_or(no_error) == error::device_gone);
  rp1::pll_lock<window> at_start(pll->registers(), sys_200, f.cfg.now);
  CHECK(at_start.outcome().value_or(still_waiting).error_or(no_error) == error::device_gone);
  CHECK(rp1::read_pll(pll->registers()).error_or(no_error) == error::device_gone);
}

// --- generators ------------------------------------------------------------------------------

TEST_CASE("rp1 clocks: a generator's divider, source and enable are written and read back") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto clocks = c.claim(block_id::clocks_main);
  REQUIRE(clocks.has_value());
  auto w = clocks->registers();
  REQUIRE(rp1::set_divider(w, rp1::generator::pwm0, {.integer = 3, .frac = 0x8000}).has_value());
  REQUIRE(rp1::set_generator(w, rp1::generator::pwm0, 1, 2, true).has_value());
  const auto g = rp1::read_generator(w, rp1::generator::pwm0);
  REQUIRE(g.has_value());
  CHECK_EQ(g->div.integer, 3u);
  CHECK_EQ(g->div.frac, 0x8000u);
  CHECK(g->enabled);
  CHECK_EQ(*g->selected, 1u);
  CHECK_EQ(w.read<std::uint32_t>(0x74), 1u | 2u << 5 | 1u << 11);
  CHECK_EQ(w.read<std::uint32_t>(0x7c), 0x8000'0000u);
  CHECK_EQ(g->div.output_hz(200'000'000), 57'142'857u); // 200 MHz / 3.5
  REQUIRE(rp1::set_generator(w, rp1::generator::sys, 2, 0, false).has_value());
  CHECK(!rp1::read_generator(w, rp1::generator::sys)->enabled);
}

TEST_CASE("rp1 clocks: a divider past its field, or a fraction it has no field for, is refused") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto clocks = c.claim(block_id::clocks_main);
  REQUIRE(clocks.has_value());
  auto w = clocks->registers();
  CHECK(rp1::set_divider(w, rp1::generator::uart, {.integer = 0}).error_or(no_error) ==
        error::invalid_argument);
  CHECK(rp1::set_divider(w, rp1::generator::uart, {.integer = 256}).error_or(no_error) ==
        error::invalid_argument);
  CHECK(rp1::set_divider(w, rp1::generator::uart, {.integer = 255}).has_value());
  CHECK(rp1::set_divider(w, rp1::generator::uart, {.integer = 2, .frac = 1}).error_or(no_error) ==
        error::invalid_argument);
  CHECK(rp1::set_divider(w, rp1::generator::gp0, {.integer = 0xffff, .frac = 0xffff}).has_value());
  CHECK(rp1::set_divider(w, rp1::generator::gp0, {.integer = 0x10000}).error_or(no_error) ==
        error::invalid_argument);
  CHECK(rp1::set_divider(w, rp1::generator::gp0, {.integer = 1, .frac = 0x10000})
            .error_or(no_error) == error::invalid_argument);
  CHECK(rp1::set_divider(w, rp1::generator::sys, {.integer = 0xff'ffff}).has_value());
  CHECK(rp1::set_divider(w, rp1::generator::sys, {.integer = 0x100'0000}).error_or(no_error) ==
        error::invalid_argument);
  CHECK(rp1::set_generator(w, rp1::generator::sys, 4, 0, true).error_or(no_error) ==
        error::invalid_argument);
  CHECK(rp1::set_generator(w, rp1::generator::sys, 0, 32, true).error_or(no_error) ==
        error::invalid_argument);
  CHECK_EQ(rp1::divider{.integer = 0}.output_hz(1000), 0u);
  f.rp1.link_down();
  CHECK(rp1::read_generator(w, rp1::generator::sys).error_or(no_error) == error::device_gone);
}
