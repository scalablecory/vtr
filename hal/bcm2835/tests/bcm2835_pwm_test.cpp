// bcm2835 PWM: the controller against decision 0088's PWM contract suite over the register
// model (pwm_model.hpp), under both readings of when RNG and DAT take effect, and what the
// contract does not reach: that no apply completes before its waveform is in effect,
// whatever the phase; the active time never past the period; a disabled channel's level
// whatever a stopped channel would put out; a polarity change through the inactive level;
// writes spaced and repeated on BERR, and given up; who owns the clock.
#include "thrown_by.hpp"

#include <cstdio>
#include <vtr/bcm2835/pwm.hpp>
#include <vtr/bcm2835/testing/bus_drive.hpp>
#include <vtr/bcm2835/testing/pwm_model.hpp>
#include <vtr/bcm2835/testing/routed_bus.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pwm/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::gpio_function;
using bcm2835::testing::cprman_model;
using bcm2835::testing::drive;
using bcm2835::testing::pwm_model;
using bcm2835::testing::thrown_by;
using pwm::error;
using pwm::polarity;
using pwm::waveform;
namespace clocks = bcm2835::clocks;

namespace {

using routed_bus = bcm2835::testing::routed_bus<pwm_model::space>;
static_assert(regs::bus<routed_bus>);

using block_t = bcm2835::pwm_block<routed_bus, bcm2835::testing::vclock>;
static_assert(pwm::controller<block_t>);

struct fixture {
  using controller_type = block_t;
  cprman_model clock_regs;
  pwm_model regs{clock_regs};
  bcm2835::cprman<routed_bus> clk{routed_bus(clock_regs), 19'200'000};
  block_t block{routed_bus(regs.window), clk, regs.clock};
  block_t& controller() { return block; }
  bool run(task<void> t) { return drive(block, regs, std::move(t)); }
  time::instant now() { return regs.clock.t; }
  bool level(std::uint32_t n) { return regs.level(n); }
  bool puts_out(std::uint32_t n, const waveform& w) {
    return regs.ch[n].range == pwm::to_ticks(w.period_ns, regs.hz) &&
           regs.ch[n].duty == pwm::to_ticks(w.duty_ns, regs.hz);
  }
  void inject(error) { regs.fail_writes = bcm2835::pwm_write_tries; }
};

task<void> apply(block_t::channel& ch, waveform w, pwm::result<waveform>& out) {
  out = co_await ch.apply(w);
}
task<void> apply_until(block_t::channel& ch, waveform w, io::cancel_token stop,
                       pwm::result<waveform>& out) {
  out = co_await ch.apply(w, stop);
}

// 19.2 MHz: 1 us is 19.2 ticks, so these are whole.
constexpr waveform ms1{1'000'000, 250'000, polarity::normal, true};      // 19200, 4800
constexpr waveform ms1_long{1'000'000, 750'000, polarity::normal, true}; // 19200, 14400
constexpr waveform us100{100'000, 50'000, polarity::normal, true};       // 1920, 960
constexpr pwm::result<waveform> none = std::unexpected(error::fault);

// Whether the running period of channel n is w's.
bool runs(const fixture& f, std::uint32_t n, const waveform& w) {
  return f.regs.ch[n].range == pwm::to_ticks(w.period_ns, 19'200'000) &&
         f.regs.ch[n].duty == pwm::to_ticks(w.duty_ns, 19'200'000);
}

} // namespace

TEST_CASE("bcm2835 pwm: the pins of the manual's 9.5, each with its channel and function") {
  struct cell {
    std::uint32_t pin, channel;
    gpio_function function;
  };
  constexpr cell cells[] = {
      {12, 0, gpio_function::alt0}, {13, 1, gpio_function::alt0}, {18, 0, gpio_function::alt5},
      {19, 1, gpio_function::alt5}, {40, 0, gpio_function::alt0}, {41, 1, gpio_function::alt0},
      {45, 1, gpio_function::alt0}, {52, 0, gpio_function::alt1}, {53, 1, gpio_function::alt1}};
  unsigned found = 0;
  for (std::uint32_t pin = 0; pin < 60; ++pin)
    if (const auto route = bcm2835::pwm_on(pin)) {
      REQUIRE(found < 9);
      CHECK_EQ(cells[found].pin, pin);
      CHECK_EQ(cells[found].channel, std::uint32_t{route->channel});
      CHECK(cells[found].function == route->function);
      ++found;
    }
  CHECK_EQ(found, 9u);
}

TEST_CASE("bcm2835 pwm: it passes the PWM contract, whenever RNG and DAT take effect") {
  for (const bool immediate : {false, true})
    for (const char* name : pwm::testing::case_names) {
      fixture f;
      f.regs.immediate = immediate;
      const auto r = pwm::testing::run_case(f, name);
      if (!r.ok())
        std::fprintf(stderr, "  pwm contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                     r.expr);
      CHECK(r.ok());
      CHECK_EQ(f.regs.violations, 0u);
      CHECK_EQ(f.regs.window.faults() + f.clock_regs.s.faults(), 0u);
    }
}

TEST_CASE("bcm2835 pwm: the clock is the block's from construction to destruction") {
  cprman_model clock_regs;
  pwm_model regs(clock_regs);
  bcm2835::cprman<routed_bus> clk(routed_bus(clock_regs), 19'200'000);
  const routed_bus bus(regs.window);
  using vtr::invalid_argument;
  CHECK(thrown_by<invalid_argument>([&] { block_t(bus, clk, regs.clock, {.hz = 1'000}); }) ==
        bcm2835::error::bad_rate);
  CHECK(thrown_by<invalid_argument>([&] {
          block_t(bus, clk, regs.clock, {.source = bcm2835::clock_source::plld, .hz = 250'000'000});
        }) == bcm2835::error::too_fast);
  CHECK(bcm2835::pwm_config{}.valid());
  for (const bcm2835::pwm_config& config : {bcm2835::pwm_config{.hz = 0}, {.mash = 4}}) {
    CHECK(!config.valid());
    CHECK(thrown_by<invalid_argument>([&] { block_t(bus, clk, regs.clock, config); }) ==
          bcm2835::error::bad_config);
  }
  CHECK(!clk.state(clocks::pwm).enabled);
  CHECK_EQ(regs.writes, 0u);
  {
    block_t block(bus, clk, regs.clock);
    CHECK_EQ(block.clock_hz(), 19'200'000u);
    CHECK(thrown_by<vtr::state_conflict>([&] { block_t(bus, clk, regs.clock); }) ==
          bcm2835::error::in_use);
    CHECK(clk.state(clocks::pwm).enabled); // the refused one left it running
    auto ch = block.attach(0);
    REQUIRE(ch.has_value());
    pwm::result<waveform> got = none;
    CHECK(drive(block, regs, apply(*ch, ms1, got)));
    CHECK(regs.on(0));
  }
  CHECK(!regs.on(0));
  CHECK(!clk.state(clocks::pwm).enabled);
  CHECK_EQ(regs.violations, 0u);
}

TEST_CASE("bcm2835 pwm: no apply completes before its waveform is in effect, at any phase") {
  // Applies from 0 to 1.1 periods into a waveform, in steps that visit both sides of the
  // boundary; the second and third apply find the phase less and less known.
  constexpr waveform steps[] = {ms1_long, us100, ms1};
  for (const bool immediate : {false, true})
    for (std::int64_t late = 0; late <= 1'100'000; late += 9'973) {
      fixture f;
      f.regs.immediate = immediate;
      auto ch = f.block.attach(0);
      REQUIRE(ch.has_value());
      pwm::result<waveform> got = none;
      REQUIRE(f.run(apply(*ch, ms1, got)));
      std::int64_t period = ms1.period_ns;
      for (const waveform& next : steps) {
        f.regs.advance_to(f.now() + time::nanoseconds(late));
        const time::instant asked = f.now();
        got = none;
        REQUIRE(f.run(apply(*ch, next, got)));
        CHECK(got.has_value());
        CHECK(runs(f, 0, next));
        // Within the longer of the two periods, and the writes' and their delay's time.
        const std::int64_t longer = period > next.period_ns ? period : next.period_ns;
        CHECK((f.now() - asked).ns <= longer + 5'000);
        period = next.period_ns;
      }
      CHECK_EQ(f.regs.violations, 0u); // no period active past its end among them
    }
}

TEST_CASE("bcm2835 pwm: a change of duty gives whole periods of the old and the new only") {
  fixture f;
  auto ch = f.block.attach(1);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got = none;
  for (int i = 0; i < 20; ++i) {
    REQUIRE(f.run(apply(*ch, i % 2 == 0 ? ms1 : ms1_long, got)));
    f.regs.advance_to(f.now() + time::nanoseconds(1'037'000));
  }
  for (const auto& run : f.regs.ch[1].log) {
    CHECK_EQ(run.range, 19'200u);
    CHECK(run.duty == 4'800 || run.duty == 14'400);
  }
  CHECK(f.regs.ch[1].log.size() >= 19u);
}

TEST_CASE("bcm2835 pwm: a disabled channel holds its inactive level, stopped or not") {
  for (const bool off_is_low : {false, true})
    for (const polarity p : {polarity::normal, polarity::inverted}) {
      fixture rig;
      rig.regs.off_is_low = off_is_low; // what a stopped channel would put out
      auto ch = rig.block.attach(0);
      REQUIRE(ch.has_value());
      const bool inactive = p == polarity::inverted;
      waveform off{};
      off.polarity = p;
      pwm::result<waveform> got = none;
      REQUIRE(rig.run(apply(*ch, off, got))); // from a stopped channel
      CHECK(got.has_value());
      CHECK_EQ(rig.regs.level(0), inactive);
      waveform on = us100;
      on.polarity = p;
      REQUIRE(rig.run(apply(*ch, on, got)));
      CHECK_EQ(rig.regs.level(0), !inactive); // the period starts active
      off = on;
      off.enabled = false;
      REQUIRE(rig.run(apply(*ch, off, got)));
      CHECK(!ch->current().enabled);
      for (int i = 0; i < 50; ++i) {
        CHECK_EQ(rig.regs.level(0), inactive);
        bcm2835::testing::settle(rig.block, rig.regs);
        rig.regs.advance_to(rig.now() + time::nanoseconds(3'700));
      }
      // Stopped where that is certain to be low; at once in effect then, else after a
      // period at the inactive level.
      CHECK_EQ(rig.regs.on(0), inactive);
      const std::size_t before = rig.regs.ch[0].log.size();
      const time::instant asked = rig.now();
      REQUIRE(rig.run(apply(*ch, on, got)));
      CHECK((rig.now() - asked).ns < (inactive ? 110'000 : 5'000));
      CHECK(runs(rig, 0, on));
      for (std::size_t i = before; i < rig.regs.ch[0].log.size(); ++i)
        CHECK_EQ(rig.regs.ch[0].log[i].duty, 0u);
    }
}

TEST_CASE("bcm2835 pwm: a polarity change goes through a whole period at the inactive level") {
  fixture f;
  auto ch = f.block.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got = none;
  REQUIRE(f.run(apply(*ch, us100, got)));
  waveform inverted = ms1;
  inverted.polarity = polarity::inverted;
  REQUIRE(f.run(apply(*ch, inverted, got)));
  REQUIRE(got.has_value());
  CHECK(ch->current() == *got);
  CHECK(runs(f, 0, ms1));
  // POLA was set after a period of duty 0 and before the new waveform.
  const auto& log = f.regs.ch[0].log;
  REQUIRE(log.size() >= 2);
  CHECK_EQ(log[0].duty, 960u);
  CHECK_EQ(log[1].duty, 0u);
  for (std::size_t i = 2; i < log.size(); ++i)
    CHECK_EQ(log[i].duty, 0u);
  CHECK_EQ(f.regs.violations, 0u);
  CHECK(!f.regs.level(0)); // active low
}

TEST_CASE("bcm2835 pwm: both channels at once: every write spaced, the CTL bits apart") {
  fixture f;
  auto a = f.block.attach(0);
  auto b = f.block.attach(1);
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  waveform inverted = us100;
  inverted.polarity = polarity::inverted;
  pwm::result<waveform> ra = none, rb = none;
  bcm2835::testing::done_hook ha, hb;
  start_detached(apply(*a, ms1, ra), &ha);
  start_detached(apply(*b, inverted, rb), &hb);
  bcm2835::testing::settle(f.block, f.regs);
  REQUIRE(ha.done);
  REQUIRE(hb.done);
  CHECK(ra.has_value());
  CHECK(rb.has_value());
  CHECK(runs(f, 0, ms1));
  CHECK(runs(f, 1, us100));
  CHECK_EQ(f.regs.ctl, 0x9181u);
  CHECK_EQ(f.regs.violations, 0u); // two writes too close would be one
  CHECK_EQ(f.block.bus_errors(), 0u);
}

TEST_CASE("bcm2835 pwm: a write BERR reports is made again; three in a row fail the apply") {
  fixture f;
  auto ch = f.block.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got = none;
  REQUIRE(f.run(apply(*ch, ms1, got)));
  f.regs.fail_writes = 2;
  REQUIRE(f.run(apply(*ch, us100, got)));
  CHECK(got.has_value());
  CHECK(runs(f, 0, us100));
  CHECK_EQ(f.block.bus_errors(), 2u);
  CHECK_EQ(f.block.faults(), 0u);
  f.regs.fail_writes = 3;
  REQUIRE(f.run(apply(*ch, ms1, got)));
  REQUIRE(!got.has_value());
  CHECK(got.error() == error::fault);
  CHECK_EQ(f.block.faults(), 1u);
  bcm2835::testing::settle(f.block, f.regs); // what was in effect is written back
  CHECK(runs(f, 0, us100));
  CHECK(ch->current() == us100);
  // The same for DAT, which a change of duty alone writes.
  REQUIRE(f.run(apply(*ch, ms1, got)));
  f.regs.fail_writes = 3;
  REQUIRE(f.run(apply(*ch, ms1_long, got)));
  CHECK(!got.has_value());
  bcm2835::testing::settle(f.block, f.regs);
  CHECK(runs(f, 0, ms1));
}

TEST_CASE("bcm2835 pwm: an apply that waits while a bad CTL write stops its channel waits anew") {
  fixture f;
  auto a = f.block.attach(0);
  auto b = f.block.attach(1);
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  pwm::result<waveform> ra = none, rb = none;
  REQUIRE(f.run(apply(*a, ms1, ra)));
  bcm2835::testing::done_hook ha, hb;
  start_detached(apply(*a, ms1_long, ra), &ha);
  while (f.regs.ch[0].duty_reg != 14'400)
    REQUIRE(bcm2835::testing::settle_once(f.block, f.regs));
  // Most of the period later, the other channel's start goes wrong once.
  f.regs.advance_to(f.now() + time::microseconds(900));
  start_detached(apply(*b, us100, rb), &hb);
  while (f.regs.ch[1].duty_reg != 960 || f.regs.ch[1].range_reg != 1'920)
    REQUIRE(bcm2835::testing::settle_once(f.block, f.regs));
  REQUIRE(!ha.done);
  f.regs.fail_writes = 1;
  while (!f.regs.on(1))
    REQUIRE(bcm2835::testing::settle_once(f.block, f.regs));
  const time::instant repaired = f.now();
  CHECK(f.regs.on(0));
  while (!ha.done)
    REQUIRE(bcm2835::testing::settle_once(f.block, f.regs));
  CHECK((f.now() - repaired).ns >= 1'000'000); // a whole period from the repair
  CHECK(runs(f, 0, ms1_long));
  bcm2835::testing::settle(f.block, f.regs);
  CHECK(hb.done);
  CHECK(rb.has_value());
}

TEST_CASE("bcm2835 pwm: after a CTL write given up on the other channel's waveform is back") {
  fixture f;
  auto ch = f.block.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got = none;
  REQUIRE(f.run(apply(*ch, us100, got)));
  auto other = f.block.attach(1);
  REQUIRE(other.has_value());
  pwm::result<waveform> second = none;
  bcm2835::testing::done_hook hook;
  start_detached(apply(*other, ms1, second), &hook);
  while (f.regs.ch[1].duty_reg != 4'800 || f.regs.ch[1].range_reg != 19'200)
    REQUIRE(bcm2835::testing::settle_once(f.block, f.regs));
  f.regs.fail_writes = 3; // the next write is CTL's
  bcm2835::testing::settle(f.block, f.regs);
  REQUIRE(hook.done);
  CHECK(!second.has_value());
  CHECK(f.regs.on(0)); // the first channel's waveform is put back
  CHECK(runs(f, 0, us100));
  REQUIRE(f.run(apply(*other, ms1, second)));
  CHECK(second.has_value());
  CHECK(runs(f, 1, ms1));
  CHECK(f.regs.on(0) && f.regs.on(1));
}

TEST_CASE("bcm2835 pwm: a canceled or replaced apply that waits behind another is due at once") {
  constexpr waveform s1{1'000'000'000, 250'000'000, polarity::normal, true};
  constexpr waveform s1_long{1'000'000'000, 750'000'000, polarity::normal, true};
  fixture f;
  auto ch = f.block.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> first = none, a = none, b = none, c = none;
  REQUIRE(f.run(apply(*ch, s1, first)));
  bcm2835::testing::done_hook ha, hb, hc;
  start_detached(apply(*ch, s1_long, a), &ha);
  while (f.regs.ch[0].duty_reg != pwm::to_ticks(s1_long.duty_ns, 19'200'000))
    REQUIRE(bcm2835::testing::settle_once(f.block, f.regs));
  f.regs.advance_to(f.now() + time::milliseconds(1));
  while (f.block.poll()) {
  }
  const auto waits = [&] { return f.block.next_due() > f.now() + time::milliseconds(900); };
  CHECK(waits()); // written, and most of a second from the period's end
  io::cancel_source stop;
  start_detached(apply(*ch, us100, b), &hb);
  CHECK(waits());
  start_detached(apply_until(*ch, ms1, stop.token(), c), &hc); // which replaces it
  CHECK(f.block.next_due() <= f.now());
  CHECK(f.block.poll());
  REQUIRE(hb.done);
  CHECK(b.error() == error::superseded);
  CHECK(waits());
  stop.request_cancel(); // nothing of it has reached a register
  CHECK(f.block.next_due() <= f.now());
  CHECK(f.block.poll());
  REQUIRE(hc.done);
  CHECK(c.error() == error::canceled);
  CHECK(waits());
  CHECK(!ha.done);
}

TEST_CASE("bcm2835 pwm: a cancel at any step ends before the first write or with the waveform") {
  constexpr waveform inverted{1'000'000, 250'000, polarity::inverted, true};
  constexpr waveform off{1'000'000, 250'000, polarity::normal, false};
  for (const bool immediate : {false, true})
    for (const waveform& next : {ms1_long, us100, inverted, off}) {
      bool withdrawn = false, kept = false;
      for (int steps = 0; steps < 40; ++steps) {
        fixture f;
        f.regs.immediate = immediate;
        auto ch = f.block.attach(0);
        REQUIRE(ch.has_value());
        pwm::result<waveform> got = none;
        REQUIRE(f.run(apply(*ch, ms1, got)));
        bcm2835::testing::settle(f.block, f.regs);
        const std::uint64_t before = f.regs.writes;
        bcm2835::testing::done_hook hook;
        io::cancel_source stop;
        got = none;
        start_detached(apply_until(*ch, next, stop.token(), got), &hook);
        for (int i = 0; i < steps && !hook.done; ++i)
          bcm2835::testing::settle_once(f.block, f.regs);
        const bool wrote = f.regs.writes != before;
        stop.request_cancel();
        bcm2835::testing::settle(f.block, f.regs);
        f.regs.advance_to(f.now() + time::milliseconds(3));
        REQUIRE(hook.done);
        CHECK_EQ(got.has_value(), wrote);
        (wrote ? kept : withdrawn) = true;
        if (!wrote) {
          CHECK(got.error() == error::canceled);
          CHECK_EQ(f.regs.writes, before);
        }
        const waveform now = wrote ? next : ms1;
        CHECK(ch->current() == now);
        CHECK_EQ(f.regs.on(0), now.enabled);
        if (now.enabled)
          CHECK(runs(f, 0, now));
        CHECK_EQ(f.regs.violations, 0u);
      }
      CHECK(withdrawn && kept);
    }
}

TEST_CASE("bcm2835 pwm: the channels take turns at the registers") {
  fixture f;
  auto a = f.block.attach(0);
  auto b = f.block.attach(1);
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  pwm::result<waveform> ra = none, rb = none;
  bcm2835::testing::done_hook ha, hb;
  start_detached(apply(*a, ms1, ra), &ha);
  start_detached(apply(*b, us100, rb), &hb);
  const auto before = f.regs.writes;
  while (f.regs.writes < before + 2) // of the three that each start takes
    REQUIRE(bcm2835::testing::settle_once(f.block, f.regs));
  const auto touched = [&](std::uint32_t n, const waveform& w) {
    return f.regs.ch[n].range_reg == pwm::to_ticks(w.period_ns, 19'200'000) ||
           f.regs.ch[n].duty_reg == pwm::to_ticks(w.duty_ns, 19'200'000);
  };
  CHECK(touched(0, ms1));
  CHECK(touched(1, us100));
  bcm2835::testing::settle(f.block, f.regs);
  CHECK(ha.done && hb.done);
}

TEST_CASE("bcm2835 pwm: a block that takes no write is tried at intervals, not in a spin") {
  fixture f;
  auto ch = f.block.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got = none;
  REQUIRE(f.run(apply(*ch, us100, got))); // what is to be restored
  f.regs.fail_writes = 1'000'000;
  bcm2835::testing::done_hook hook;
  start_detached(apply(*ch, ms1, got), &hook);
  const std::uint64_t before = f.regs.writes;
  const time::instant until = f.now() + time::milliseconds(100);
  while (f.now() < until)
    REQUIRE(bcm2835::testing::settle_once(f.block, f.regs));
  CHECK(hook.done);
  CHECK(!got.has_value());
  CHECK(f.regs.writes - before >= 90u * 6u);
  // 100 ms at a try a millisecond, each three writes and three clears of BERR.
  CHECK(f.regs.writes - before <= 101u * 6u);
}
