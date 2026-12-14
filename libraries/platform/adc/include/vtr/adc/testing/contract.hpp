// Contract suite for ADC controllers (decision 0099): the simulated converter (sim.hpp)
// and, with its register model, the RP1 ADC driver.
//
// Fixture requirements:
//   typename F::controller_type;  F::controller_type& controller();  (two inputs or more)
//   bool run(vtr::task<void>);        // drives poll() and time until the task ends
//   time::instant now();              // the controller's time
//   void set_input(std::uint32_t n, std::uint64_t microvolts);  // the far side of input n
//   vtr::lease buffer();              // fresh, tailroom >= 64 bytes
// Optional:
//   void inject(adc::error e);        // the next operation's conversion fails with e
//                                     // (conversion: flagged; timeout: never comes)
// A read is held to within one code of an ideal converter (code_for): a model converts
// ideally, and a part's offset is not what the suite checks. Captures run at 10 kHz, which
// every converter here paces. A cancel of a running capture needs a trigger while it runs,
// so it is each implementation's own test.
#pragma once

#include <cstdint>
#include <iterator>
#include <string_view>
#include <vtr/adc/adc.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/time/time.hpp>

namespace vtr::adc::testing {

using io::testing::report;

namespace cases {

inline constexpr std::uint32_t rate_hz = 10'000;
inline constexpr std::uint32_t samples = 16;
inline constexpr auto no_error = static_cast<error>(0xff);

[[nodiscard]] constexpr bool within_one(std::uint32_t got, std::uint32_t want) noexcept {
  return got + 1 >= want && got <= want + 1;
}

// The index-th captured code in `buf`.
[[nodiscard]] inline std::uint32_t sample(const vtr::lease& buf, std::uint32_t index) noexcept {
  const auto b = buf.bytes();
  return std::to_integer<std::uint32_t>(b[2 * index]) |
         (std::to_integer<std::uint32_t>(b[2 * index + 1]) << 8);
}

template <class F>
vtr::task<void> attach_checks(F& fx, report& rep) {
  auto& c = fx.controller();
  VTR_CONTRACT(rep, c.attach(1'000'000).error_or(no_error) == error::invalid_argument);
  {
    auto a = c.attach(0);
    VTR_CONTRACT(rep, a.has_value());
    VTR_CONTRACT(rep, c.attach(0).error_or(no_error) == error::in_use);
    VTR_CONTRACT(rep, c.attach(1).has_value());
    VTR_CONTRACT(rep, a->bits() >= 8 && a->bits() <= 16 && a->reference_uv() > 0);
  }
  VTR_CONTRACT(rep, c.attach(0).has_value()); // freed when the channel went
  co_return;
}

// A read is the input's code: the bottom, the middle, the top, and clamped above the top.
template <class F>
vtr::task<void> read_codes(F& fx, report& rep) {
  auto ch = fx.controller().attach(0);
  VTR_CONTRACT(rep, ch.has_value());
  const std::uint8_t bits = ch->bits();
  const std::uint32_t ref = ch->reference_uv();
  const std::uint32_t top = (1u << bits) - 1;
  const std::uint64_t inputs[] = {0, ref / 3, ref / 2, ref - ref / 4096, ref, ref * 2ull};
  for (const std::uint64_t uv : inputs) {
    fx.set_input(0, uv);
    const auto got = co_await ch->read();
    VTR_CONTRACT(rep, got.has_value());
    if (got)
      VTR_CONTRACT(rep, within_one(*got, code_for(uv, bits, ref)) && *got <= top);
  }
  // Another input converts its own voltage.
  auto other = fx.controller().attach(1);
  VTR_CONTRACT(rep, other.has_value());
  fx.set_input(1, ref / 4);
  const auto quarter = co_await other->read();
  VTR_CONTRACT(rep, quarter.has_value() && within_one(*quarter, code_for(ref / 4, bits, ref)));
}

// A capture appends its samples, paced at its rate, with nothing lost.
template <class F>
vtr::task<void> capture(F& fx, report& rep) {
  auto ch = fx.controller().attach(1);
  VTR_CONTRACT(rep, ch.has_value());
  const std::uint32_t ref = ch->reference_uv();
  fx.set_input(1, ref / 2);
  vtr::lease buf = fx.buffer();
  buf.append(2)[0] = std::byte{0x5a}; // what the lease held stays in front
  const time::instant began = fx.now();
  completion c = co_await ch->capture(std::move(buf), samples, rate_hz);
  VTR_CONTRACT(rep, c.status.has_value());
  VTR_CONTRACT(rep, c.transferred == samples * sample_bytes && !c.discontinuity);
  VTR_CONTRACT(rep, c.buffer.size() == 2 + samples * sample_bytes);
  VTR_CONTRACT(rep, c.buffer.bytes()[0] == std::byte{0x5a});
  c.buffer.trim_front(2);
  const std::uint32_t want = code_for(ref / 2, ch->bits(), ref);
  bool all = true;
  for (std::uint32_t i = 0; i < samples; ++i)
    all = all && within_one(sample(c.buffer, i), want);
  VTR_CONTRACT(rep, all);
  // Paced: the samples span at least samples - 1 periods.
  VTR_CONTRACT(rep, fx.now() - began >= time::microseconds(1'000'000 / rate_hz * (samples - 1)));
}

// Malformed requests give the buffer back and change nothing.
template <class F>
vtr::task<void> invalid_requests(F& fx, report& rep) {
  auto ch = fx.controller().attach(0);
  VTR_CONTRACT(rep, ch.has_value());
  completion none = co_await ch->capture(fx.buffer(), 0, rate_hz);
  VTR_CONTRACT(rep, none.status.error_or(no_error) == error::invalid_argument);
  VTR_CONTRACT(rep, !none.buffer.empty() && none.transferred == 0);
  vtr::lease buf = fx.buffer();
  const std::uint32_t room = buf.tailroom();
  completion big = co_await ch->capture(std::move(buf), room / sample_bytes + 1, rate_hz);
  VTR_CONTRACT(rep, big.status.error_or(no_error) == error::invalid_argument);
  VTR_CONTRACT(rep, big.buffer.size() == 0);
  completion still = co_await ch->capture(fx.buffer(), 1, 0);
  VTR_CONTRACT(rep, still.status.error_or(no_error) == error::invalid_argument);
  completion fast = co_await ch->capture(fx.buffer(), 2, 1'000'000'000);
  VTR_CONTRACT(rep, fast.status.error_or(no_error) == error::unsupported);
  const auto after = co_await ch->read(); // the controller still works
  VTR_CONTRACT(rep, after.has_value());
}

template <class F>
vtr::task<void> read_into(typename F::controller_type::channel_type& ch, result<std::uint32_t>& out,
                          time::instant& out_at, F& fx, io::cancel_token cancel = {}) {
  out = co_await ch.read(cancel);
  out_at = fx.now();
}

template <class F>
vtr::task<void> capture_into(typename F::controller_type::channel_type& ch, vtr::lease buf,
                             completion& out, time::instant& out_at, F& fx) {
  out = co_await ch.capture(std::move(buf), samples, rate_hz);
  out_at = fx.now();
}

// Requests on two inputs at once complete one after the other, in submission order.
template <class F>
vtr::task<void> queued_in_order(F& fx, report& rep) {
  auto a = fx.controller().attach(0);
  auto b = fx.controller().attach(1);
  VTR_CONTRACT(rep, a.has_value() && b.has_value());
  const std::uint32_t ref = a->reference_uv();
  fx.set_input(0, ref / 8);
  fx.set_input(1, ref - ref / 8);
  completion cap;
  result<std::uint32_t> got{std::unexpected(no_error)};
  time::instant cap_at{}, read_at{};
  co_await vtr::when_all(capture_into(*a, fx.buffer(), cap, cap_at, fx),
                         read_into(*b, got, read_at, fx));
  VTR_CONTRACT(rep, cap.status.has_value() && cap.transferred == samples * sample_bytes);
  VTR_CONTRACT(rep, got.has_value() && within_one(*got, code_for(ref - ref / 8, a->bits(), ref)));
  VTR_CONTRACT(rep, read_at >= cap_at);
  // The capture's samples are input 0's, not input 1's.
  VTR_CONTRACT(rep,
               cap.buffer.size() == samples * sample_bytes &&
                   within_one(sample(cap.buffer, samples - 1), code_for(ref / 8, a->bits(), ref)));
}

inline vtr::task<void> request(io::cancel_source& src) {
  src.request_cancel();
  co_return;
}

// A read canceled while queued behind another completes canceled; the other is unaffected.
template <class F>
vtr::task<void> cancel_queued(F& fx, report& rep) {
  auto a = fx.controller().attach(0);
  auto b = fx.controller().attach(1);
  VTR_CONTRACT(rep, a.has_value() && b.has_value());
  io::cancel_source src;
  completion cap;
  result<std::uint32_t> got{std::unexpected(no_error)};
  time::instant cap_at{}, read_at{};
  co_await vtr::when_all(capture_into(*a, fx.buffer(), cap, cap_at, fx),
                         read_into(*b, got, read_at, fx, src.token()), request(src));
  VTR_CONTRACT(rep, got.error_or(no_error) == error::canceled);
  VTR_CONTRACT(rep, read_at < cap_at); // at once, not when its turn came
  VTR_CONTRACT(rep, cap.status.has_value() && cap.transferred == samples * sample_bytes);
  // A token requested before the read: canceled without converting.
  const auto early = co_await b->read(src.token());
  VTR_CONTRACT(rep, early.error_or(no_error) == error::canceled);
}

template <class F>
vtr::task<void> failures(F& fx, report& rep) {
  if constexpr (requires { fx.inject(error::conversion); }) {
    auto ch = fx.controller().attach(0);
    VTR_CONTRACT(rep, ch.has_value());
    fx.inject(error::conversion);
    const auto bad = co_await ch->read();
    VTR_CONTRACT(rep, bad.error_or(no_error) == error::conversion);
    fx.inject(error::conversion);
    completion cut = co_await ch->capture(fx.buffer(), samples, rate_hz);
    VTR_CONTRACT(rep, cut.status.error_or(no_error) == error::conversion);
    VTR_CONTRACT(rep, cut.transferred < samples * sample_bytes && !cut.buffer.empty());
    fx.inject(error::timeout);
    const auto late = co_await ch->read();
    VTR_CONTRACT(rep, late.error_or(no_error) == error::timeout);
    const auto ok = co_await ch->read(); // the next one converts
    VTR_CONTRACT(rep, ok.has_value());
  } else {
    (void)fx;
    (void)rep;
  }
}

} // namespace cases

inline constexpr const char* case_names[] = {"attach_checks",    "read_codes",      "capture",
                                             "invalid_requests", "queued_in_order", "cancel_queued",
                                             "failures"};

// Runs the case `name` against fixture `fx`; the report names what failed.
template <class F>
report run_case(F& fx, std::string_view name) {
  using namespace cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry all[] = {
      {"attach_checks", &attach_checks<F>},
      {"read_codes", &read_codes<F>},
      {"capture", &cases::capture<F>},
      {"invalid_requests", &invalid_requests<F>},
      {"queued_in_order", &queued_in_order<F>},
      {"cancel_queued", &cancel_queued<F>},
      {"failures", &failures<F>},
  };
  static_assert(std::size(all) == std::size(case_names));
  report rep;
  for (const auto& c : all) {
    if (name != c.name)
      continue;
    rep.suite_case = c.name;
    if (!fx.run(c.fn(fx, rep)))
      rep.expr = "did not complete (stall or timeout)";
    return rep;
  }
  rep.suite_case = "unknown case";
  rep.expr = "no ADC contract case of that name";
  return rep;
}

} // namespace vtr::adc::testing
