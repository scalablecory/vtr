// rp1 PWM: rp1::pwm_block on the simulated RP1 with the PWM register model (pwm_model.hpp)
// attached as PWM0 (vector 5) or PWM1 (vector 41). Decision 0088's PWM contract polled and
// by MSI; the waveform the model's counter makes; RANGE and DUTY changing only at an
// overflow; a stop through the inactive level; clk_pwm stopped before a start and while
// running; start's refusals; Table 4's PWM pins; a dropped link; and nothing reaching an
// unmodelled block or field.
#include "designware_rig.hpp"
#include "pwm_model.hpp"

#include <cstdio>
#include <cstdlib>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/pwm/testing/contract.hpp>
#include <vtr/rp1/pwm.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using pwm::polarity;
using pwm::waveform;

namespace {

constexpr auto no_pwm_error = static_cast<pwm::error>(0xff);
constexpr unsigned pwm0_vector = 5, pwm1_vector = 41; // Table 2's PWM0 and PWM1 interrupts
constexpr unsigned msi_line = 12;
constexpr waveform khz1{1'000'000, 250'000, polarity::normal, true};
constexpr waveform khz10{100'000, 50'000, polarity::normal, true};

using block_t = rp1::pwm_block<window, vclock>;
static_assert(pwm::controller<block_t>);
static_assert(pwm::channel<block_t::channel>);

inline rp1::peripheral<window> claim(chip& c, rp1::block_id id) {
  auto r = c.claim(id);
  if (!r)
    std::abort(); // the chip is brought up just before: a claim cannot fail
  return std::move(*r);
}

// The Pi 5 rig: the chip, the PWM model as block `id`, its interrupt as that block's
// source, and the block (by MSI when `irqs`).
struct rig {
  explicit rig(bool irqs = false, rp1::block_id id = rp1::block_id::pwm0, rp1::pwm_config cfg = {})
      : started(fx.bring_up(ch).has_value()),
        vector(id == rp1::block_id::pwm1 ? pwm1_vector : pwm0_vector), interrupts(irqs),
        blk(attach_and_claim(id), pm.clock, with_irqs(cfg, irqs)) {
    pm.hook_ctx = this;
    pm.on_irq = [](void* ctx, bool level) {
      auto* r = static_cast<rig*>(ctx);
      r->fx.rp1.set_source(r->vector, level);
    };
    if (irqs)
      routed = blk.route(msi_lines{}, msi_line).has_value();
    block_started = blk.start().has_value();
  }
  rp1::peripheral<window> attach_and_claim(rp1::block_id id) {
    fx.rp1.attach(id, pm);
    return claim(ch, id);
  }
  static rp1::pwm_config with_irqs(rp1::pwm_config c, bool irqs) {
    c.interrupts = irqs;
    return c;
  }

  fixture fx;
  chip ch;
  bool started;
  unsigned vector;
  bool interrupts;
  pwm_model pm;
  block_t blk;
  bool routed = true, block_started = false;
  designware::testing::run_stats last{};

  [[nodiscard]] bool ready() const { return started && routed && block_started; }
  [[nodiscard]] bool clean() const {
    return fx.rp1.unmodelled == 0 && fx.rp1.faults == 0 && pm.unmodelled_use == 0 &&
           pm.phase_past_range == 0 && pm.invert_while_running == 0;
  }
  // Lets the counters run for `d` with nothing polled.
  void pass(time::duration d) { pm.advance_to(pm.clock.at + d); }

  // The contract's fixture.
  using controller_type = block_t;
  block_t& controller() { return blk; }
  bool run(task<void> t) { return run_on(blk, pm, fx.rp1, std::move(t), interrupts, &last); }
  time::instant now() { return pm.clock.at; }
  bool level(std::uint32_t n) { return pm.level(n); }
  bool puts_out(std::uint32_t n, const waveform& w) { // clk_pwm is 50 MHz
    return pm.active_range(n) + 1 == w.period_ns / 20 && pm.active_duty(n) == w.duty_ns / 20;
  }
};

task<void> apply_into(block_t::channel& ch, waveform w, pwm::result<waveform>& out) {
  out = co_await ch.apply(w);
}

// What the model's counter held when an apply completed.
struct seen_at_completion {
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  bool running = false;
  std::uint32_t range = 0, duty = 0;
};

task<void> apply_and_observe(rig& r, block_t::channel& ch, waveform w, seen_at_completion& out) {
  out.got = co_await ch.apply(w);
  out.running = r.pm.running(ch.index());
  out.range = r.pm.active_range(ch.index());
  out.duty = r.pm.active_duty(ch.index());
}

// Starts `first`, then applies `second` once `first` is in effect.
task<void> one_then_another(rig& r, block_t::channel& first, block_t::channel& second, waveform w,
                            seen_at_completion& out_first, seen_at_completion& out_second) {
  co_await apply_and_observe(r, first, w, out_first);
  co_await apply_and_observe(r, second, w, out_second);
}

task<void> apply_with(block_t::channel& ch, waveform w, io::cancel_token cancel,
                      pwm::result<waveform>& out) {
  out = co_await ch.apply(w, cancel);
}

task<void> request(io::cancel_source& src) {
  src.request_cancel();
  co_return;
}

task<void> both(task<void> a, task<void> b) { co_await when_all(std::move(a), std::move(b)); }

void run_contract(bool interrupts) {
  for (const char* name : pwm::testing::case_names) {
    rig r(interrupts);
    REQUIRE(r.ready());
    const auto res = pwm::testing::run_case(r, name);
    if (!res.ok())
      std::fprintf(stderr, "  pwm contract case %s failed at line %d: %s\n", res.suite_case,
                   res.line, res.expr);
    CHECK(res.ok());
    CHECK(r.clean());
  }
}

} // namespace

TEST_CASE("rp1 pwm: PWM0 passes the PWM contract, polled") { run_contract(false); }
TEST_CASE("rp1 pwm: PWM0 passes the PWM contract, driven by its MSI") { run_contract(true); }

TEST_CASE("rp1 pwm: PWM0's channels sit on Table 4's pins and functions") {
  CHECK(rp1::pwm_pin_function(12, 0) == rp1::gpio_function::a0);
  CHECK(rp1::pwm_pin_function(15, 3) == rp1::gpio_function::a0);
  CHECK(rp1::pwm_pin_function(18, 2) == rp1::gpio_function::a3);
  CHECK(rp1::pwm_pin_function(19, 3) == rp1::gpio_function::a3);
  CHECK(!rp1::pwm_pin_function(12, 1).has_value());
  CHECK(!rp1::pwm_pin_function(18, 3).has_value());
  CHECK(!rp1::pwm_pin_function(16, 0).has_value());
  CHECK(rp1::has_function(12, *rp1::pwm_pin_function(12, 0)));
  CHECK(rp1::has_function(19, *rp1::pwm_pin_function(19, 3)));
}

TEST_CASE("rp1 pwm: the counter makes RANGE + 1 counts a period, high for DUTY of them") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  REQUIRE(got.has_value());
  CHECK_EQ(r.pm.active_range(0), 49'999u); // 1 ms at clk_pwm's 50 MHz
  CHECK_EQ(r.pm.active_duty(0), 12'500u);
  r.pass(time::milliseconds(3));
  REQUIRE(r.pm.periods(0) >= 3u);
  for (std::size_t i = 0; i < r.pm.periods(0); ++i) {
    CHECK_EQ(r.pm.period(0, i).ticks, 50'000u);
    CHECK_EQ(r.pm.period(0, i).high, 12'500u);
  }
  // High for the first quarter of a period, low after it.
  const time::instant start = r.pm.clock.at;
  CHECK(r.pm.level(0));
  r.pass(time::microseconds(251));
  CHECK(!r.pm.level(0));
  r.pass(time::microseconds(750)); // into the next period
  CHECK(r.pm.level(0));
  CHECK(r.pm.clock.at > start);
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: an inverted waveform is CTRL.INVERT, low for the duty") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(2);
  REQUIRE(ch.has_value());
  waveform inv = khz1;
  inv.polarity = polarity::inverted;
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch, inv, got)));
  REQUIRE(got.has_value());
  CHECK(got->polarity == polarity::inverted);
  CHECK(!r.pm.level(2));
  r.pass(time::microseconds(300));
  CHECK(r.pm.level(2));
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: a new period and duty start at an overflow, with no runt between") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(1);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  r.pass(time::microseconds(1'400)); // mid-period
  const std::size_t before = r.pm.periods(1);
  REQUIRE(r.run(apply_into(*ch, khz10, got)));
  REQUIRE(got.has_value());
  CHECK_EQ(r.pm.active_range(1), 4'999u);
  r.pass(time::microseconds(500));
  // Every period is a whole 1 kHz one until the change, then whole 10 kHz ones.
  bool switched = false;
  for (std::size_t i = 0; i < r.pm.periods(1); ++i) {
    const auto p = r.pm.period(1, i);
    if (p.ticks == 5'000u) {
      switched = true;
      CHECK_EQ(p.high, 2'500u);
    } else {
      CHECK(!switched);
      CHECK_EQ(p.ticks, 50'000u);
      CHECK_EQ(p.high, 12'500u);
    }
  }
  CHECK(switched);
  CHECK(r.pm.periods(1) > before);
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: a start completes only once its SET_UPDATE latched, beside another start") {
  rig r;
  REQUIRE(r.ready());
  auto ch0 = r.blk.attach(0);
  auto ch1 = r.blk.attach(1);
  auto ch2 = r.blk.attach(2);
  REQUIRE(ch0.has_value());
  REQUIRE(ch1.has_value());
  REQUIRE(ch2.has_value());
  seen_at_completion a, b, c;
  // Channel 1's start begins in the poll that sees channel 0's latch: GLOBAL_CTRL as read
  // then says nothing about it. Channel 2 starts beside channel 0, before any read.
  REQUIRE(r.run(
      both(one_then_another(r, *ch0, *ch1, khz1, a, b), apply_and_observe(r, *ch2, khz10, c))));
  for (const seen_at_completion* s : {&a, &b, &c}) {
    REQUIRE(s->got.has_value());
    CHECK(s->running);
  }
  CHECK_EQ(b.range, 49'999u);
  CHECK_EQ(c.range, 4'999u);
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: a load begun while another channel waits takes its own overflow, not a "
          "stale one") {
  rig r;
  REQUIRE(r.ready());
  auto ch0 = r.blk.attach(0);
  auto ch1 = r.blk.attach(1);
  auto ch2 = r.blk.attach(2);
  REQUIRE(ch0.has_value());
  REQUIRE(ch1.has_value());
  REQUIRE(ch2.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch0, khz1, got)));
  REQUIRE(r.run(apply_into(*ch1, khz10, got)));
  r.pass(time::microseconds(1'500)); // CHAN1_RELOAD set by many overflows since
  // Channel 0 waits up to 1 ms for its overflow; channel 2's start then channel 1's load
  // come while it does, with INTR read before channel 1's clear.
  waveform slow = khz10;
  slow.duty_ns = 20'000;
  seen_at_completion a, b, c;
  REQUIRE(r.run(
      both(apply_and_observe(r, *ch0, khz10, a), one_then_another(r, *ch2, *ch1, slow, c, b))));
  REQUIRE(a.got.has_value());
  REQUIRE(b.got.has_value());
  CHECK_EQ(a.range, 4'999u);
  CHECK_EQ(b.duty, 1'000u); // in effect when the apply completed
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: an apply canceled before the poll writes no RANGE or DUTY") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  const unsigned writes = r.pm.shadow_writes;
  io::cancel_source src;
  REQUIRE(r.run(both(apply_with(*ch, khz10, src.token(), got), request(src))));
  CHECK_EQ(got.error_or(no_pwm_error), pwm::error::canceled);
  CHECK_EQ(r.pm.shadow_writes, writes);
  CHECK_EQ(r.pm.active_range(0), 49'999u);
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: a cancel of an apply that waits behind another is due at once") {
  constexpr waveform slow{1'000'000'000, 250'000'000, polarity::normal, true};
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)}, behind = got;
  REQUIRE(r.run(apply_into(*ch, slow, got)));
  struct hook_type : detached_hook {
    bool done = false;
  } written, waiting;
  for (hook_type* hook : {&written, &waiting})
    hook->on_done = [](detached_hook* h) noexcept { static_cast<hook_type*>(h)->done = true; };
  io::cancel_source stop;
  start_detached(apply_into(*ch, khz1, got), &written);
  while (r.blk.poll()) {
  }
  start_detached(apply_with(*ch, khz10, stop.token(), behind), &waiting);
  while (r.blk.poll()) {
  }
  CHECK(r.blk.next_due() > r.now());
  stop.request_cancel(); // nothing of it has reached a register
  CHECK(r.blk.next_due() <= r.now());
  CHECK(r.blk.poll());
  CHECK(waiting.done && !written.done);
  CHECK_EQ(behind.error_or(no_pwm_error), pwm::error::canceled);
  CHECK(r.blk.next_due() > r.now()); // and no spin until the overflow
  CHECK(r.clean());
  while (!written.done) {
    r.pm.advance_to(r.blk.next_due());
    r.blk.poll();
  }
}

// Applies `next` to a channel running khz1, cancels it after `polls` polls, and goes on
// until the block has nothing left to do.
pwm::result<waveform> cancel_after(rig& on, block_t::channel& ch, waveform next, int polls) {
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  if (!on.run(apply_into(ch, khz1, got)) || !got)
    return got;
  got = std::unexpected(pwm::error::fault); // which stays, if the apply never ends
  io::cancel_source stop;
  detached_hook hook;
  hook.on_done = [](detached_hook*) noexcept {};
  start_detached(apply_with(ch, next, stop.token(), got), &hook);
  on.blk.poll();
  for (int i = 1; i < 100; ++i) {
    if (i == polls)
      stop.request_cancel();
    const time::instant due = on.blk.next_due();
    if (due > on.now() && due != time::instant::max())
      on.pm.advance_to(due);
    on.blk.poll();
  }
  return got;
}

TEST_CASE("rp1 pwm: a cancel after the poll that wrote leaves the apply its waveform") {
  waveform inverted = khz10, off = khz1;
  inverted.polarity = polarity::inverted;
  off.enabled = false;
  for (const waveform& next : {khz10, inverted, off})
    for (int polls = 1; polls < 8; ++polls) { // at each stage of the way to it
      rig r;
      REQUIRE(r.ready());
      auto ch = r.blk.attach(0);
      REQUIRE(ch.has_value());
      const auto got = cancel_after(r, *ch, next, polls);
      REQUIRE(got.has_value());
      CHECK(*got == next && ch->current() == next);
      CHECK_EQ(r.pm.running(0), next.enabled);
      if (next.enabled)
        CHECK(r.puts_out(0, next));
      CHECK(r.clean());
    }
}

TEST_CASE("rp1 pwm: disabling waits for an overflow at DUTY 0, then stops the channel") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(3);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  r.pass(time::microseconds(100)); // high, mid-pulse
  REQUIRE(r.pm.level(3));
  waveform off = khz1;
  off.enabled = false;
  REQUIRE(r.run(apply_into(*ch, off, got)));
  REQUIRE(got.has_value());
  CHECK(!ch->current().enabled);
  CHECK(!r.pm.level(3));
  // The last pulse ran whole: the period cut short holds the full duty.
  const auto last = r.pm.period(3, r.pm.periods(3) - 1);
  CHECK_EQ(last.ticks, 50'000u);
  CHECK_EQ(last.high, 12'500u);
  for (int i = 0; i < 10 && r.pm.running(3); ++i) { // the stop's SET_UPDATE
    r.pass(time::microseconds(20));
    (void)r.blk.poll();
  }
  CHECK(!r.pm.running(3));
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: a polarity change on a running channel restarts it through the inactive "
          "level") {
  rig r(true);
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  waveform inv = khz1;
  inv.polarity = polarity::inverted;
  const unsigned updates = r.pm.set_updates;
  REQUIRE(r.run(apply_into(*ch, inv, got)));
  REQUIRE(got.has_value());
  CHECK(ch->current() == *got);
  CHECK(got->polarity == polarity::inverted);
  CHECK_EQ(r.pm.set_updates - updates, 2u); // stopped, then started
  CHECK_EQ(r.pm.invert_while_running, 0u);
  CHECK(r.pm.running(0));
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: with clk_pwm stopped a start times out and leaves the channel off") {
  rig r;
  REQUIRE(r.ready());
  r.pm.clock_stopped = true;
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{waveform{}};
  const time::instant t0 = r.pm.clock.at;
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  CHECK_EQ(got.error_or(no_pwm_error), pwm::error::timeout);
  CHECK(r.pm.clock.at - t0 >= rp1::pwm_config{}.update_bound);
  CHECK(!ch->current().enabled);
  CHECK_EQ(r.blk.stats().timeouts, 1u);
  CHECK_EQ(r.pm.read(rp1::pwm_regs::global_ctrl) & rp1::pwm_regs::chan_en(0), 0u);
  r.pm.clock_stopped = false; // the clock back: a start works
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  CHECK(got.has_value());
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: with clk_pwm stopped on a running channel an apply times out at its bound") {
  rig r(true);
  REQUIRE(r.ready());
  auto ch = r.blk.attach(1);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  const waveform first = *got;
  r.pm.clock_stopped = true;
  const time::instant t0 = r.pm.clock.at;
  REQUIRE(r.run(apply_into(*ch, khz10, got)));
  CHECK_EQ(got.error_or(no_pwm_error), pwm::error::timeout);
  // Twice the 1 ms period plus the 2 ms slack, not sooner.
  CHECK(r.pm.clock.at - t0 >= time::milliseconds(4));
  CHECK(r.pm.clock.at - t0 < time::milliseconds(5));
  CHECK(ch->current() == first);
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: start refuses another block, an unknown clk_pwm and bound channels") {
  {
    rig r(false, rp1::block_id::i2c0); // the model put where I2C0 is: refused before access
    CHECK(!r.block_started);
    CHECK_EQ(r.blk.start().error_or(no_pwm_error), pwm::error::invalid_argument);
    CHECK_EQ(r.blk.attach(0).error_or(no_pwm_error), pwm::error::fault);
  }
  {
    rig r;
    REQUIRE(r.ready());
    r.ch.set_clock_hz(rp1::clock_id::pwm0, 0);
    CHECK_EQ(r.blk.start().error_or(no_pwm_error), pwm::error::unsupported);
    CHECK(!r.blk.started()); // the refused restart ended the first start
    CHECK_EQ(r.blk.attach(0).error_or(no_pwm_error), pwm::error::fault);
  }
  {
    rig r;
    REQUIRE(r.ready());
    auto ch = r.blk.attach(0);
    REQUIRE(ch.has_value());
    CHECK_EQ(r.blk.start().error_or(no_pwm_error), pwm::error::in_use);
  }
  {
    rp1::pwm_config bad;
    bad.update_poll = time::duration::zero();
    rig r(false, rp1::block_id::pwm0, bad);
    CHECK(!r.block_started);
  }
}

TEST_CASE("rp1 pwm: periods quantize to clk_pwm's counts between 2 and RANGE's limit") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  CHECK(ch->quantize({40, 20, polarity::normal, true}).has_value()); // two counts
  CHECK_EQ(ch->quantize({20, 0, polarity::normal, true}).error_or(no_pwm_error),
           pwm::error::unsupported); // one count
  const auto slow = ch->quantize({4'000'000'000u, 1'000'000'000u, polarity::normal, true});
  REQUIRE(slow.has_value()); // 4 s: 2 x 10^8 counts
  CHECK_EQ(slow->period_ns, 4'000'000'000u);
  const auto odd = ch->quantize({1'000'010, 333'333, polarity::normal, true});
  REQUIRE(odd.has_value());
  CHECK_EQ(odd->period_ns, 1'000'020u); // to the nearest 20 ns count
  CHECK_EQ(odd->duty_ns, 333'340u);
}

TEST_CASE("rp1 pwm: by MSI, polls follow the reload interrupt and INTE is clear when idle") {
  rig r(true, rp1::block_id::pwm1);
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  REQUIRE(r.run(apply_into(*ch, khz10, got)));
  REQUIRE(got.has_value());
  CHECK(r.fx.rp1.msis_for(pwm1_vector) > 0u);
  CHECK_EQ(r.fx.rp1.msi_count(), r.fx.rp1.msis_for(pwm1_vector));
  CHECK(r.last.irq_polls >= 1u);
  CHECK(r.last.polls < 10u); // the reload's MSI, not a poll per period
  CHECK_EQ(r.pm.read(rp1::pwm_regs::inte), 0u);
  CHECK(!r.fx.rp1.pcie().iack_masked(pwm1_vector));
  CHECK(r.clean());
}

TEST_CASE("rp1 pwm: a dropped link fails the apply with fault") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(pwm::error::fault)};
  REQUIRE(r.run(apply_into(*ch, khz1, got)));
  r.fx.rp1.link_down();
  REQUIRE(r.run(apply_into(*ch, khz10, got)));
  CHECK_EQ(got.error_or(no_pwm_error), pwm::error::fault);
  CHECK(r.blk.stats().gone > 0u);
}
