// pwm: the simulated controller against the contract suite (and a counter that cannot
// invert), quantization, the output level, the boundary an apply waits for, the races the
// update slot decides (a cancel or a newer apply after the load, against the boundary),
// abandoned applies, a slot destroyed under a waiter, and the faults (a load error, a
// stopped counter clock).
#include <vtr/coro/detached.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/pwm/sim.hpp>
#include <vtr/pwm/testing/contract.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <optional>

using namespace vtr;
using pwm::error;
using pwm::polarity;
using pwm::waveform;

namespace {

struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

template <class C>
bool drive(C& c, done_hook& hook, int max_steps = 100000) {
  for (int i = 0; i < max_steps && !hook.done; ++i) {
    if (c.poll())
      continue;
    const time::instant due = c.next_due();
    if (due == time::instant::max())
      break;
    c.advance_to(due);
  }
  return hook.done;
}

using ctl = pwm::sim::controller<2>;

struct fixture {
  explicit fixture(pwm::sim::options o = {}) : c(o) {}
  using controller_type = ctl;
  ctl c;
  ctl& controller() { return c; }
  bool run(task<void> t) {
    done_hook h;
    start_detached(std::move(t), &h);
    return drive(c, h);
  }
  time::instant now() { return c.now(); }
  void inject(error e) { c.fail_next(e); }
  bool level(std::uint32_t n) { return c.level(n); }
};

static_assert(pwm::controller<ctl>);
static_assert(pwm::channel<ctl::channel>);

template <class F>
void contract(F& f, const char* name) {
  const auto r = pwm::testing::run_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  pwm contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
}

constexpr waveform khz1{1'000'000, 250'000, polarity::normal, true};
constexpr waveform khz10{100'000, 50'000, polarity::normal, true};

task<void> apply_into(ctl::channel& ch, waveform w, pwm::result<waveform>& out,
                      io::cancel_token t = {}) {
  out = co_await ch.apply(w, t);
}

task<void> apply_slot(pwm::update_slot& s, waveform w, io::cancel_token t,
                      pwm::result<waveform>& out) {
  out = co_await pwm::apply_awaiter(s, w, t);
}

task<void> wait_slot(pwm::update_slot& s, pwm::result<waveform>& out) {
  out = co_await pwm::apply_awaiter(s, khz1, {});
}

// Starts an apply and runs poll() until nothing is due now (the load done), not past it.
void start(fixture& f, ctl::channel& ch, waveform w, pwm::result<waveform>& out, done_hook& h,
           io::cancel_token t = {}) {
  start_detached(apply_into(ch, w, out, t), &h);
  while (f.c.poll()) {
  }
}

} // namespace

TEST_CASE("pwm: the simulated controller passes the contract") {
  for (const char* name : pwm::testing::case_names) {
    fixture f;
    contract(f, name);
  }
}

TEST_CASE("pwm: a controller that does not take a load back passes the contract") {
  pwm::sim::options o;
  o.commits = true;
  for (const char* name : pwm::testing::case_names) {
    fixture f(o);
    contract(f, name);
  }
  fixture f(o);
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(error::fault)}, newer = got;
  done_hook h1, h2, h3;
  start(f, *ch, khz1, got, h1);
  io::cancel_source stop;
  start(f, *ch, khz10, got, h2, stop.token());
  stop.request_cancel();
  f.c.poll();
  CHECK(f.c.next_due() > f.c.now()); // the boundary is still what is waited for
  start(f, *ch, khz1, newer, h3);
  CHECK(!h2.done && !h3.done);
  REQUIRE(drive(f.c, h2));
  REQUIRE(got.has_value());
  CHECK(*got == khz10);
  REQUIRE(drive(f.c, h3)); // which waited behind it
  REQUIRE(newer.has_value());
  CHECK(ch->current() == khz1);
}

TEST_CASE("pwm: a controller that does not take a load back works on after an early cancel") {
  pwm::sim::options o;
  o.commits = true;
  fixture f(o);
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(error::fault)};
  io::cancel_source stop;
  done_hook h1, h2;
  start_detached(apply_into(*ch, khz10, got, stop.token()), &h1);
  stop.request_cancel(); // before the poll that would load it
  while (f.c.poll()) {
  }
  REQUIRE(h1.done);
  CHECK_EQ(got.error(), error::canceled);
  start(f, *ch, khz1, got, h2);
  REQUIRE(h2.done);
  CHECK(got.has_value() && ch->current() == khz1);
}

TEST_CASE("pwm: a counter that cannot invert passes the contract and refuses inversion") {
  pwm::sim::options o;
  o.can_invert = false;
  o.clock_hz = 19'200'000; // the BCM2835's oscillator
  for (const char* name : pwm::testing::case_names) {
    fixture f(o);
    contract(f, name);
  }
  fixture f(o);
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  waveform w = khz1;
  w.polarity = polarity::inverted;
  CHECK_EQ(ch->quantize(w).error(), error::unsupported);
}

TEST_CASE("pwm: quantization rounds to the nearest tick and keeps the duty in the period") {
  // 19.2 MHz: 52.083 ns a tick. 1 kHz is 19200 ticks exactly.
  constexpr auto q = pwm::quantize(khz1, 19'200'000, 2, 0xffff'ffff);
  static_assert(q.has_value() && q->period_ns == 1'000'000 && q->duty_ns == 250'000);
  // 100 ns at 19.2 MHz: 1.92 ticks, rounds to 2 (104 ns); duty 99 ns: 1.9 -> 2 ticks.
  constexpr auto r = pwm::quantize({100, 99, polarity::normal, true}, 19'200'000, 2, 100);
  static_assert(r.has_value() && r->period_ns == 104 && r->duty_ns == 104);
  // 70 ns: 1.34 ticks, rounds to 1, below the minimum of 2.
  static_assert(pwm::quantize({70, 0, polarity::normal, true}, 19'200'000, 2, 100).error() ==
                error::unsupported);
  static_assert(pwm::quantize({200'000, 0, polarity::normal, true}, 19'200'000, 2, 100).error() ==
                error::unsupported); // 3840 ticks, past the maximum
  static_assert(pwm::quantize({0, 0, polarity::normal, false}, 1, 2, 3).has_value());
  static_assert(pwm::quantize({10, 11, polarity::normal, false}, 1, 2, 3).error() ==
                error::invalid_argument);
  static_assert(pwm::to_ticks(UINT32_MAX, 1'000'000'000u) == 4'294'967'295ull);
  static_assert(pwm::to_ns(1, 3) == 333'333'333u);
}

TEST_CASE("pwm: the output is active for the duty of each period, inverted when asked") {
  fixture f;
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(error::fault)};
  done_hook h;
  start(f, *ch, khz1, got, h);
  REQUIRE(h.done);
  const time::instant t0 = f.c.period_start(0);
  CHECK(f.c.level_at(0, t0));
  CHECK(f.c.level_at(0, t0 + time::nanoseconds(249'990)));
  CHECK(!f.c.level_at(0, t0 + time::nanoseconds(250'000)));
  CHECK(!f.c.level_at(0, t0 + time::nanoseconds(999'990)));
  CHECK(f.c.level_at(0, t0 + time::nanoseconds(1'000'000)));
  waveform inv = khz1;
  inv.polarity = polarity::inverted;
  done_hook h2;
  start_detached(apply_into(*ch, inv, got), &h2);
  REQUIRE(drive(f.c, h2));
  const time::instant t1 = f.c.period_start(0);
  CHECK(!f.c.level_at(0, t1));
  CHECK(f.c.level_at(0, t1 + time::nanoseconds(500'000)));
}

TEST_CASE("pwm: an apply on a running channel completes at the end of the period it was "
          "loaded in") {
  fixture f;
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(error::fault)};
  done_hook h;
  start(f, *ch, khz1, got, h);
  const time::instant t0 = f.c.period_start(0);
  f.c.advance_to(t0 + time::nanoseconds(300'000)); // into the first period
  done_hook h2;
  start(f, *ch, khz10, got, h2);
  CHECK(!h2.done);
  CHECK(ch->current() == khz1); // the old one still runs
  CHECK_EQ(f.c.next_due(), t0 + time::nanoseconds(1'000'000));
  REQUIRE(drive(f.c, h2));
  CHECK(got.has_value());
  CHECK(f.c.now() == t0 + time::nanoseconds(1'000'000));
  CHECK_EQ(f.c.period_start(0), t0 + time::nanoseconds(1'000'000)); // the new counter starts
}

TEST_CASE("pwm: a cancel after the load but before the boundary restores the old waveform") {
  fixture f;
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(error::fault)};
  done_hook h;
  start(f, *ch, khz1, got, h);
  const std::uint32_t loads = f.c.loads(0);
  io::cancel_source src;
  done_hook h2;
  start(f, *ch, khz10, got, h2, src.token());
  CHECK_EQ(f.c.loads(0), loads + 1); // loaded into the shadow registers
  src.request_cancel();
  CHECK(!h2.done); // not from inside request_cancel()
  REQUIRE(drive(f.c, h2));
  CHECK_EQ(got.error(), error::canceled);
  CHECK_EQ(f.c.loads(0), loads + 2); // the restore was loaded before the cancel completed
  CHECK(ch->current() == khz1);
  f.c.advance_to(f.c.now() + time::milliseconds(5));
  f.c.poll();
  CHECK(ch->current() == khz1); // and nothing takes effect later
}

TEST_CASE("pwm: a cancel that comes after the boundary reports the waveform in effect") {
  fixture f;
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(error::fault)};
  done_hook h;
  start(f, *ch, khz1, got, h);
  io::cancel_source src;
  done_hook h2;
  start(f, *ch, khz10, got, h2, src.token());
  f.c.advance_to(f.c.next_due()); // the boundary passes before the driver polls
  src.request_cancel();
  REQUIRE(drive(f.c, h2));
  REQUIRE(got.has_value());
  CHECK(ch->current() == khz10);
}

TEST_CASE("pwm: a newer apply after the older was loaded supersedes it if the load comes "
          "first") {
  fixture f;
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> a{std::unexpected(error::fault)}, b{std::unexpected(error::fault)};
  done_hook h;
  start(f, *ch, khz1, a, h);
  waveform half = khz1;
  half.duty_ns = 500'000;
  done_hook ha, hb;
  start(f, *ch, half, a, ha);  // loaded
  start(f, *ch, khz10, b, hb); // loaded over it before the boundary
  REQUIRE(drive(f.c, hb));
  CHECK(ha.done);
  CHECK_EQ(a.error(), error::superseded);
  CHECK(b.has_value());
}

TEST_CASE("pwm: an abandoned apply still takes effect; a destroyed slot detaches its waiter") {
  fixture f;
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  {
    pwm::result<waveform> got{std::unexpected(error::fault)};
    auto t = apply_into(*ch, khz1, got);
    t.handle().resume(); // suspended in apply
  } // destroyed while waiting
  for (int i = 0; i < 10; ++i)
    f.c.poll();
  CHECK(ch->current() == khz1);

  std::optional<pwm::update_slot> slot;
  slot.emplace();
  pwm::result<waveform> got{std::unexpected(error::fault)};
  auto t = wait_slot(*slot, got);
  t.handle().resume();
  CHECK(slot->waiting());
  slot.reset(); // the waiter is detached, never resumed
  CHECK_EQ(got.error(), error::fault);
}

TEST_CASE("pwm: update slot: a cancel completes only once the restore is loaded") {
  // A driver whose loads take effect later than its poll (a register write the hardware
  // latches at its own pace): the slot alone, stepped by hand.
  pwm::update_slot slot{khz1};
  pwm::result<waveform> got{std::unexpected(error::fault)};
  io::cancel_source src;
  done_hook h;
  start_detached(apply_slot(slot, khz10, src.token(), got), &h);
  REQUIRE(slot.dirty());
  slot.written(); // the shadow registers hold khz10
  CHECK(slot.changing());
  src.request_cancel();
  CHECK(!slot.service()); // the restore is not loaded yet: khz10 could still take effect
  CHECK(!h.done);
  REQUIRE(slot.dirty());
  CHECK(slot.target() == khz1);
  slot.written(); // the restore is loaded
  CHECK(slot.service());
  REQUIRE(h.done);
  CHECK_EQ(got.error(), error::canceled);
  CHECK(slot.current() == khz1);
  CHECK(!slot.changing());
}

TEST_CASE("pwm: update slot: a boundary before the restore wins over the cancel") {
  pwm::update_slot slot{khz1};
  pwm::result<waveform> got{std::unexpected(error::fault)};
  io::cancel_source src;
  done_hook h;
  start_detached(apply_slot(slot, khz10, src.token(), got), &h);
  slot.written();
  src.request_cancel();
  CHECK(!slot.service());
  slot.boundary(); // khz10 took effect before the restore was loaded
  CHECK(slot.service());
  REQUIRE(h.done);
  REQUIRE(got.has_value());
  CHECK(*got == khz10);
  CHECK(slot.current() == khz10);
  CHECK(!slot.dirty()); // and the restore is dropped, or khz10 would end after all
}

TEST_CASE("pwm: update slot: from commit() to the boundary nothing withdraws an apply") {
  pwm::update_slot slot{khz1};
  waveform half = khz1;
  half.duty_ns = 500'000;
  pwm::result<waveform> first = khz1, second = khz1;
  io::cancel_source stop_first, stop_second;
  done_hook h1, h2;
  start_detached(apply_slot(slot, khz10, stop_first.token(), first), &h1);
  slot.commit();
  CHECK(slot.committed() && !slot.dirty());
  stop_first.request_cancel();
  CHECK(!slot.service());
  CHECK(!slot.due() && !slot.dirty()); // seen, with nothing to do for it
  start_detached(apply_slot(slot, half, stop_second.token(), second), &h2);
  CHECK(slot.target() == khz10); // the driver goes on with the one it began
  CHECK(!slot.dirty() && !slot.due());
  slot.boundary(); // one that passes before the registers hold all of it
  CHECK(slot.current() == khz1);
  CHECK(slot.committed() && !slot.service());
  slot.written();
  CHECK(slot.target() == khz10);
  slot.boundary();
  CHECK(slot.current() == khz10);
  CHECK(slot.dirty() && slot.target() == half); // now the newer one
  CHECK(slot.service());
  REQUIRE(h1.done);
  REQUIRE(first.has_value());
  CHECK(*first == khz10);
  slot.commit();
  stop_second.request_cancel();
  slot.fail(error::fault); // a failure still ends it, and what is in effect is put back
  CHECK(!slot.committed() && slot.dirty());
  CHECK(slot.target() == khz10);
  CHECK(slot.service());
  REQUIRE(h2.done);
  CHECK_EQ(second.error(), error::fault);
}

TEST_CASE("pwm: update slot: service() is due for what no boundary decides, and only then") {
  pwm::update_slot slot{khz1};
  pwm::result<waveform> first = khz1, second = khz1, third = khz1;
  io::cancel_source stop_first, stop_third;
  done_hook h1, h2, h3;
  CHECK(!slot.due());
  start_detached(apply_slot(slot, khz10, stop_first.token(), first), &h1);
  CHECK(!slot.due()); // to be loaded: dirty() says so
  slot.written();
  CHECK(!slot.due()); // only the boundary decides it
  start_detached(apply_slot(slot, khz1, {}, second), &h2);
  CHECK(!slot.due());
  start_detached(apply_slot(slot, khz10, stop_third.token(), third), &h3);
  CHECK(slot.due()); // the second is replaced, and never was in the hardware
  while (slot.service()) {
  }
  CHECK(h2.done && !h1.done && !h3.done);
  CHECK_EQ(second.error(), error::superseded);
  CHECK(!slot.due());
  stop_third.request_cancel();
  CHECK(slot.due()); // nor was the third
  while (slot.service()) {
  }
  CHECK(h3.done && !h1.done);
  CHECK_EQ(third.error(), error::canceled);
  CHECK(!slot.due());
  stop_first.request_cancel();
  CHECK(!slot.due()); // held by the hardware, and the restore is asked for already
  slot.boundary();
  CHECK(slot.due());
  CHECK(slot.service());
  CHECK(h1.done && !slot.due());
  // A cancel of the apply that is held and wanted: the restore is to be asked for, once.
  io::cancel_source stop;
  done_hook h4;
  start_detached(apply_slot(slot, khz1, stop.token(), first), &h4);
  slot.written();
  stop.request_cancel();
  CHECK(slot.due());
  CHECK(!slot.service());
  CHECK(slot.dirty() && !slot.due());
  slot.fail(error::fault);
  CHECK(slot.due());
  CHECK(slot.service());
  CHECK_EQ(first.error(), error::fault);
}

TEST_CASE("pwm: update slot: a replaced apply canceled before the poll is still due") {
  pwm::update_slot slot{khz1};
  pwm::result<waveform> first = khz1, second = khz1;
  io::cancel_source stop;
  done_hook h1, h2;
  start_detached(apply_slot(slot, khz10, stop.token(), first), &h1);
  start_detached(apply_slot(slot, khz1, {}, second), &h2);
  stop.request_cancel();
  CHECK(slot.due()); // no restore to ask for, only its end
  CHECK(slot.service());
  CHECK(h1.done && !h2.done);
  CHECK_EQ(first.error(), error::canceled);
  CHECK(!slot.due());
}

TEST_CASE("pwm: a cancel of a loaded apply is due at once, long before the boundary") {
  fixture f;
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(error::fault)};
  done_hook h1, h2;
  start(f, *ch, khz1, got, h1);
  REQUIRE(h1.done);
  io::cancel_source stop;
  start(f, *ch, khz10, got, h2, stop.token());
  CHECK(f.c.next_due() > f.c.now());
  stop.request_cancel();
  CHECK(f.c.next_due() <= f.c.now());
  while (f.c.poll()) {
  }
  CHECK(h2.done); // the restore was loaded in the same poll
  CHECK_EQ(got.error(), error::canceled);
}

TEST_CASE("pwm: a load error fails the apply and leaves the old waveform in effect") {
  fixture f;
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(error::fault)};
  done_hook h;
  start(f, *ch, khz1, got, h);
  f.c.fail_next(error::fault);
  done_hook h2;
  start(f, *ch, khz10, got, h2);
  REQUIRE(drive(f.c, h2));
  CHECK_EQ(got.error(), error::fault);
  CHECK(ch->current() == khz1);
}

TEST_CASE("pwm: with the counter clock stopped, an apply times out at its bound") {
  pwm::sim::options o;
  o.bound = time::milliseconds(3);
  fixture f(o);
  auto ch = f.c.attach(0);
  REQUIRE(ch.has_value());
  pwm::result<waveform> got{std::unexpected(error::fault)};
  done_hook h;
  start(f, *ch, khz1, got, h);
  const time::instant t0 = f.c.now();
  f.c.stop_clock = true;
  done_hook h2;
  start(f, *ch, khz10, got, h2);
  REQUIRE(drive(f.c, h2));
  CHECK_EQ(got.error(), error::timeout);
  CHECK(f.c.now() - t0 <= time::milliseconds(4)); // the boundary it awaited, plus the bound
  CHECK(f.c.now() - t0 >= time::milliseconds(3));
  CHECK(ch->current() == khz1);
  f.c.stop_clock = false;
  done_hook h3;
  start(f, *ch, khz10, got, h3);
  REQUIRE(drive(f.c, h3));
  CHECK(got.has_value());
}

TEST_CASE("pwm: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(error::canceled, error::timed_out), "");
}
