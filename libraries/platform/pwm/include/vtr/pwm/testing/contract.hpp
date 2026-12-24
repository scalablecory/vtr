// Contract suite for PWM controllers (decision 0088): the simulated controller (sim.hpp)
// and, with their register models, the BCM2835 PWM and RP1 PWM drivers.
//
// Fixture requirements:
//   typename F::controller_type;  F::controller_type& controller();  (two channels or more)
//   bool run(vtr::task<void>);   // drives poll() and time until the task ends
//   time::instant now();         // the controller's time
// Optional:
//   void inject(pwm::error e);   // the next waveform load fails with e
//   bool level(std::uint32_t n); // channel n's output now
//   bool puts_out(std::uint32_t n, const waveform& w); // what the hardware runs now is w
// Waveforms used: 1 kHz and 10 kHz, which every PWM block reaches; a waveform the counter
// cannot reach is one of 10 ns (no block's counter runs at 200 MHz or more) and an hour.
#pragma once

#include <iterator>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/time/time.hpp>

namespace vtr::pwm::testing {

using io::testing::report;

namespace cases {

constexpr waveform khz1{1'000'000, 250'000, polarity::normal, true};
constexpr waveform khz10{100'000, 50'000, polarity::normal, true};

template <class F>
vtr::task<void> attach_checks(F& f, report& r) {
  auto& c = f.controller();
  VTR_CONTRACT(r, c.attach(1'000'000).error() == error::invalid_argument);
  {
    auto a = c.attach(0);
    VTR_CONTRACT(r, a.has_value());
    VTR_CONTRACT(r, c.attach(0).error() == error::in_use);
    auto b = c.attach(1);
    VTR_CONTRACT(r, b.has_value());
  }
  VTR_CONTRACT(r, c.attach(0).has_value()); // freed when the channel went
  co_return;
}

template <class F>
vtr::task<void> quantize(F& f, report& r) {
  auto ch = f.controller().attach(0);
  VTR_CONTRACT(r, ch.has_value());
  const auto q = ch->quantize(khz1);
  VTR_CONTRACT(r, q.has_value());
  VTR_CONTRACT(r, ch->quantize(*q) == q); // a quantized waveform is its own quantization
  VTR_CONTRACT(r, q->duty_ns <= q->period_ns && q->enabled && q->polarity == khz1.polarity);
  // Within one tick of what was asked (a 1 kHz counter would be useless).
  const std::uint32_t dp =
      q->period_ns > khz1.period_ns ? q->period_ns - khz1.period_ns : khz1.period_ns - q->period_ns;
  VTR_CONTRACT(r, dp <= khz1.period_ns / 100);
  waveform w = khz1;
  w.duty_ns = w.period_ns + 1;
  VTR_CONTRACT(r, ch->quantize(w).error() == error::invalid_argument);
  w = khz1;
  w.period_ns = 0;
  w.duty_ns = 0;
  VTR_CONTRACT(r, ch->quantize(w).error() == error::invalid_argument);
  w = khz1;
  w.period_ns = 10;
  w.duty_ns = 5;
  VTR_CONTRACT(r, ch->quantize(w).error() == error::unsupported);
  waveform off{};
  VTR_CONTRACT(r, ch->quantize(off).has_value()); // disabled with no period: fine
  co_return;
}

// From a disabled channel, an apply takes effect at once.
template <class F>
vtr::task<void> start(F& f, report& r) {
  auto ch = f.controller().attach(0);
  VTR_CONTRACT(r, ch.has_value());
  VTR_CONTRACT(r, !ch->current().enabled);
  auto got = co_await ch->apply(khz1);
  VTR_CONTRACT(r, got.has_value() && *got == *ch->quantize(khz1));
  VTR_CONTRACT(r, ch->current() == *got);
}

// On a running channel, an apply takes effect at the next boundary: after it was made,
// within one period of the old waveform.
template <class F>
vtr::task<void> at_boundary(F& f, report& r) {
  auto ch = f.controller().attach(0);
  VTR_CONTRACT(r, ch.has_value());
  const auto first = co_await ch->apply(khz1);
  VTR_CONTRACT(r, first.has_value());
  const time::instant t0 = f.now();
  auto got = co_await ch->apply(khz10);
  VTR_CONTRACT(r, got.has_value() && ch->current() == *got && got->period_ns == 100'000);
  VTR_CONTRACT(r, f.now() > t0);
  VTR_CONTRACT(r, (f.now() - t0).ns <= khz1.period_ns);
}

template <class Ch>
vtr::task<void> apply_into(Ch& ch, waveform w, result<waveform>& out, io::cancel_token t = {}) {
  out = co_await ch.apply(w, t);
}

// Two applies before a boundary: the older never takes effect.
template <class F>
vtr::task<void> supersede(F& f, report& r) {
  auto ch = f.controller().attach(0);
  VTR_CONTRACT(r, ch.has_value());
  const auto first = co_await ch->apply(khz1);
  VTR_CONTRACT(r, first.has_value());
  waveform half = khz1;
  half.duty_ns = 500'000;
  result<waveform> a{std::unexpected(error::fault)}, b{std::unexpected(error::fault)};
  co_await vtr::when_all(apply_into(*ch, half, a), apply_into(*ch, khz10, b));
  VTR_CONTRACT(r, !a && a.error() == error::superseded);
  VTR_CONTRACT(r, b.has_value() && ch->current() == *b);
}

template <class F>
vtr::task<void> cancel_before(F& f, report& r) {
  auto ch = f.controller().attach(0);
  VTR_CONTRACT(r, ch.has_value());
  io::cancel_source src;
  src.request_cancel();
  auto got = co_await ch->apply(khz1, src.token());
  VTR_CONTRACT(r, !got && got.error() == error::canceled);
  VTR_CONTRACT(r, !ch->current().enabled);
}

inline vtr::task<void> cancel_now(io::cancel_source& s) {
  s.request_cancel();
  co_return;
}

// A cancel before the boundary: canceled, and the old waveform stays in effect.
template <class F>
vtr::task<void> cancel_pending(F& f, report& r) {
  auto ch = f.controller().attach(0);
  VTR_CONTRACT(r, ch.has_value());
  const auto first = co_await ch->apply(khz1);
  VTR_CONTRACT(r, first.has_value());
  io::cancel_source src;
  result<waveform> got{std::unexpected(error::fault)};
  co_await vtr::when_all(apply_into(*ch, khz10, got, src.token()), cancel_now(src));
  VTR_CONTRACT(r, !got && got.error() == error::canceled);
  VTR_CONTRACT(r, ch->current() == *first);
  auto again = co_await ch->apply(khz10); // the channel still works, and the cancel is gone
  VTR_CONTRACT(r, again.has_value() && ch->current() == *again);
}

// Whether channel 0's waveform is `w`, by the driver and, where the fixture has it, by the
// hardware.
template <class F, class Ch>
bool in_effect(F& fixture, const Ch& ch, const waveform& wave) {
  if constexpr (requires { fixture.puts_out(0u, wave); })
    return ch.current() == wave && fixture.puts_out(0u, wave);
  else
    return ch.current() == wave;
}

// Two milliseconds or more, spent in applies on `ch`: longer than any period in use.
template <class Ch>
vtr::task<void> pass_time(Ch& ch) {
  for (int i = 0; i < 3; ++i) {
    co_await ch.apply(khz1);
    co_await ch.apply(khz10);
  }
}

// Starts `other`, which takes a few register writes and no period: when that is done, the
// apply made on another channel before has been loaded. Then cancels.
template <class Ch>
vtr::task<void> start_and_cancel(Ch& other, io::cancel_source& src) {
  co_await other.apply(khz10);
  src.request_cancel();
}

// A cancel after the load, before the boundary. The driver may take the apply as past
// withdrawing or restore the old waveform; the result says which, and goes on being true.
template <class F>
vtr::task<void> cancel_loaded(F& fixture, report& checks) {
  auto ch = fixture.controller().attach(0);
  auto other = fixture.controller().attach(1);
  VTR_CONTRACT(checks, ch.has_value() && other.has_value());
  const auto first = co_await ch->apply(khz1);
  VTR_CONTRACT(checks, first.has_value());
  waveform half = khz1;
  half.duty_ns = 500'000;
  io::cancel_source src;
  result<waveform> got{std::unexpected(error::fault)};
  co_await vtr::when_all(apply_into(*ch, half, got, src.token()), start_and_cancel(*other, src));
  VTR_CONTRACT(checks, got.has_value() || got.error() == error::canceled);
  const waveform now = got.has_value() ? *got : *first;
  VTR_CONTRACT(checks, in_effect(fixture, *ch, now));
  co_await pass_time(*other);
  VTR_CONTRACT(checks, in_effect(fixture, *ch, now));
}

template <class Ch>
vtr::task<void> start_and_withdraw(Ch& other, Ch& ch, result<waveform>& out) {
  io::cancel_source never, src;
  co_await start_and_cancel(other, never);
  co_await vtr::when_all(apply_into(ch, khz10, out, src.token()), cancel_now(src));
}

// An apply made after the load and canceled at once is withdrawn, and never takes effect.
// The loaded one took effect or was superseded, as its result says.
template <class F>
vtr::task<void> cancel_behind(F& fixture, report& checks) {
  auto ch = fixture.controller().attach(0);
  auto other = fixture.controller().attach(1);
  VTR_CONTRACT(checks, ch.has_value() && other.has_value());
  const auto first = co_await ch->apply(khz1);
  VTR_CONTRACT(checks, first.has_value());
  waveform half = khz1;
  half.duty_ns = 500'000;
  result<waveform> got{std::unexpected(error::fault)}, late = got;
  co_await vtr::when_all(apply_into(*ch, half, got), start_and_withdraw(*other, *ch, late));
  VTR_CONTRACT(checks, !late && late.error() == error::canceled);
  VTR_CONTRACT(checks, got.has_value() || got.error() == error::superseded);
  const waveform now = got.has_value() ? *got : *first;
  VTR_CONTRACT(checks, in_effect(fixture, *ch, now));
  co_await pass_time(*other);
  VTR_CONTRACT(checks, in_effect(fixture, *ch, now));
}

// Disabling takes effect like any waveform; the output goes to its inactive level.
template <class F>
vtr::task<void> disable(F& f, report& r) {
  auto ch = f.controller().attach(1);
  VTR_CONTRACT(r, ch.has_value());
  waveform inv = khz1;
  inv.polarity = polarity::inverted;
  auto on = co_await ch->apply(inv);
  if (!on && on.error() == error::unsupported) {
    inv.polarity = polarity::normal;
    on = co_await ch->apply(inv);
  }
  VTR_CONTRACT(r, on.has_value());
  waveform off = *on;
  off.enabled = false;
  auto got = co_await ch->apply(off);
  VTR_CONTRACT(r, got.has_value() && !ch->current().enabled);
  if constexpr (requires { f.level(1u); })
    VTR_CONTRACT(r, f.level(1) == (off.polarity == polarity::inverted));
}

// Channels are independent: one's applies do not wait on or disturb another's.
template <class F>
vtr::task<void> two_channels(F& f, report& r) {
  auto a = f.controller().attach(0);
  auto b = f.controller().attach(1);
  VTR_CONTRACT(r, a.has_value() && b.has_value());
  result<waveform> ra{std::unexpected(error::fault)}, rb{std::unexpected(error::fault)};
  co_await vtr::when_all(apply_into(*a, khz1, ra), apply_into(*b, khz10, rb));
  VTR_CONTRACT(r, ra.has_value() && rb.has_value());
  VTR_CONTRACT(r, a->current() == *ra && b->current() == *rb);
}

// A request that is not a waveform is refused at once and changes nothing.
template <class F>
vtr::task<void> invalid_requests(F& f, report& r) {
  auto ch = f.controller().attach(0);
  VTR_CONTRACT(r, ch.has_value());
  const auto first = co_await ch->apply(khz1);
  waveform bad = khz1;
  bad.duty_ns = bad.period_ns * 2;
  auto got = co_await ch->apply(bad);
  VTR_CONTRACT(r, !got && got.error() == error::invalid_argument);
  bad = khz1;
  bad.period_ns = 10;
  bad.duty_ns = 1;
  got = co_await ch->apply(bad);
  VTR_CONTRACT(r, !got && got.error() == error::unsupported);
  VTR_CONTRACT(r, first.has_value() && ch->current() == *first);
}

template <class F>
vtr::task<void> failures(F& f, report& r) {
  if constexpr (requires { f.inject(error::fault); }) {
    auto ch = f.controller().attach(0);
    VTR_CONTRACT(r, ch.has_value());
    const auto first = co_await ch->apply(khz1);
    VTR_CONTRACT(r, first.has_value());
    f.inject(error::fault);
    auto got = co_await ch->apply(khz10);
    VTR_CONTRACT(r, !got && got.error() == error::fault);
    VTR_CONTRACT(r, ch->current() == *first);
    auto ok = co_await ch->apply(khz10);
    VTR_CONTRACT(r, ok.has_value() && ch->current() == *ok);
  } else {
    (void)f;
    (void)r;
  }
}

} // namespace cases

inline constexpr const char* case_names[] = {
    "attach_checks", "quantize",         "start",         "at_boundary",   "supersede",
    "cancel_before", "cancel_pending",   "cancel_loaded", "cancel_behind", "disable",
    "two_channels",  "invalid_requests", "failures"};

template <class F>
report run_case(F& f, std::string_view name) {
  using namespace cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry all[] = {
      {"attach_checks", &attach_checks<F>},
      {"quantize", &cases::quantize<F>},
      {"start", &start<F>},
      {"at_boundary", &at_boundary<F>},
      {"supersede", &supersede<F>},
      {"cancel_before", &cancel_before<F>},
      {"cancel_pending", &cancel_pending<F>},
      {"cancel_loaded", &cancel_loaded<F>},
      {"cancel_behind", &cancel_behind<F>},
      {"disable", &disable<F>},
      {"two_channels", &two_channels<F>},
      {"invalid_requests", &invalid_requests<F>},
      {"failures", &failures<F>},
  };
  static_assert(std::size(all) == std::size(case_names));
  report r;
  for (const auto& c : all) {
    if (name != c.name)
      continue;
    r.suite_case = c.name;
    if (!f.run(c.fn(f, r)))
      r.expr = "did not complete (stall or timeout)";
    return r;
  }
  r.suite_case = "unknown case";
  r.expr = "no PWM contract case of that name";
  return r;
}

} // namespace vtr::pwm::testing
