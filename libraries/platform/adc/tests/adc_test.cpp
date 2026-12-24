// adc: the code conversions against a long double reference, the simulated converter
// against the contract suite (a 12-bit 3.3 V one and a 10-bit 1.8 V one with a one-code
// FIFO), and its own behaviour: samples lost to a late poll, a cancel of a running capture,
// a full queue, a conversion that never comes, and a channel freed under its operation.
#include <vtr/adc/adc.hpp>
#include <vtr/adc/sim.hpp>
#include <vtr/adc/testing/contract.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <cmath>
#include <cstdio>

using namespace vtr;
using adc::error;

namespace {

constexpr auto no_error = static_cast<error>(0xff);

struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

// Polls `c` and moves its time to what it is due at, until `hook` reports the task done.
template <class C>
bool drive_until(C& c, const done_hook& hook, int max_steps = 100000) {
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

template <class C>
bool drive(C& c, task<void> t) {
  done_hook hook;
  start_detached(std::move(t), &hook);
  return drive_until(c, hook);
}

using conv = adc::sim::converter<5>;

struct fixture {
  explicit fixture(adc::sim::options o = {}) : ctl(o) {}
  using controller_type = conv;
  fixed_buffer_pool<64, 16> pool;
  conv ctl;
  conv& controller() { return ctl; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, std::move(t)); }
  time::instant now() { return ctl.now(); }
  void set_input(std::uint32_t n, std::uint64_t microvolts) { ctl.set_input(n, microvolts); }
  void inject(error e) { ctl.fail_next(e); }
};

static_assert(adc::controller<conv>);
static_assert(adc::channel<conv::channel>);

void contract(adc::sim::options o) {
  for (const char* name : adc::testing::case_names) {
    fixture f(o);
    const auto r = adc::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  adc contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
  }
}

// The reference: floor(V x 2^bits / ref) clamped, and the step's middle, in long double.
std::uint32_t reference_code(std::uint64_t uv, unsigned bits, std::uint32_t ref) {
  const long double top = std::ldexp(1.0L, static_cast<int>(bits)) - 1.0L;
  long double c =
      std::floor(static_cast<long double>(uv) * std::ldexp(1.0L, static_cast<int>(bits)) /
                 static_cast<long double>(ref));
  if (c > top)
    c = top;
  return static_cast<std::uint32_t>(c);
}
std::uint64_t reference_uv(std::uint32_t code, unsigned bits, std::uint32_t ref) {
  return static_cast<std::uint64_t>(
      std::floor((static_cast<long double>(code) + 0.5L) * static_cast<long double>(ref) /
                 std::ldexp(1.0L, static_cast<int>(bits))));
}

task<void> capture_into(conv::channel& ch, lease buf, std::uint32_t samples, std::uint32_t rate,
                        adc::completion& out, io::cancel_token cancel = {}) {
  out = co_await ch.capture(std::move(buf), samples, rate, cancel);
}

task<void> read_into(conv::channel& ch, adc::result<std::uint32_t>& out) {
  out = co_await ch.read();
}

} // namespace

TEST_CASE("adc: codes and voltages match a long double reference at every width") {
  int wrong = 0;
  for (unsigned bits = 8; bits <= 16; ++bits) {
    for (const std::uint32_t ref : {1'800'000u, 3'300'000u, 5'000'000u}) {
      for (std::uint64_t uv = 0; uv <= ref + 10'000; uv += 997) {
        wrong += adc::code_for(uv, static_cast<std::uint8_t>(bits), ref) !=
                 reference_code(uv, bits, ref);
      }
      for (std::uint32_t code = 0; code < (1u << bits); code += 7)
        wrong += adc::to_microvolts(code, static_cast<std::uint8_t>(bits), ref) !=
                 reference_uv(code, bits, ref);
    }
  }
  CHECK_EQ(wrong, 0);
  CHECK_EQ(adc::code_for(5'000'000'000ull, 12, 3'300'000), 4'095u); // clamped
  CHECK_EQ(adc::code_for(1, 12, 0), 0u);
  CHECK_EQ(adc::to_microvolts(4'095, 12, 3'300'000), 3'299'597u);
}

TEST_CASE("adc: the simulated 12-bit converter passes the ADC contract") { contract({}); }

TEST_CASE("adc: a 10-bit 1.8 V converter with a one-code FIFO passes the ADC contract") {
  contract({.bits = 10, .reference_uv = 1'800'000, .fifo = 1});
}

TEST_CASE("adc: samples a late poll could not take are lost, and the capture says so") {
  fixture f;
  auto ch = f.ctl.attach(0);
  REQUIRE(ch.has_value());
  f.ctl.set_input(0, 1'000'000);
  adc::completion out;
  done_hook hook;
  start_detached(capture_into(*ch, f.buffer(), 20, 10'000, out), &hook);
  f.ctl.poll();
  f.ctl.advance_to(f.ctl.now() + time::microseconds(1'000)); // ten samples; the FIFO holds 4
  REQUIRE(drive_until(f.ctl, hook));
  REQUIRE(out.status.has_value());
  CHECK(out.discontinuity);
  CHECK_EQ(out.transferred, 40u);
  CHECK(f.ctl.conversions() > 20u); // the lost ones were converted too
}

TEST_CASE("adc: a cancel stops a running capture at a sample, with the samples before it") {
  fixture f;
  auto ch = f.ctl.attach(1);
  REQUIRE(ch.has_value());
  io::cancel_source src;
  adc::completion out;
  done_hook hook;
  start_detached(capture_into(*ch, f.buffer(), 30, 1'000, out, src.token()), &hook);
  f.ctl.poll();
  for (int i = 0; i < 5; ++i) { // five samples, a millisecond apart
    f.ctl.advance_to(f.ctl.next_due());
    f.ctl.poll();
  }
  REQUIRE(!hook.done);
  src.request_cancel();
  REQUIRE(drive_until(f.ctl, hook));
  CHECK_EQ(out.status.error_or(no_error), error::canceled);
  CHECK_EQ(out.transferred, 10u);
  CHECK_EQ(out.buffer.size(), 10u);
  CHECK(!out.discontinuity);
}

TEST_CASE("adc: the cancel of a queued capture makes poll() due") {
  fixture f;
  auto ch = f.ctl.attach(1);
  REQUIRE(ch.has_value());
  io::cancel_source source;
  adc::completion running, queued;
  done_hook hook;
  start_detached(capture_into(*ch, f.buffer(), 30, 1'000, running), &hook);
  start_detached(capture_into(*ch, f.buffer(), 30, 1'000, queued, source.token()));
  f.ctl.poll();
  CHECK(f.ctl.next_due() > f.ctl.now());
  source.request_cancel();
  CHECK(f.ctl.next_due() <= f.ctl.now());
  f.ctl.poll();
  REQUIRE(!queued.status.has_value());
  CHECK_EQ(queued.status.error(), error::canceled);
  CHECK(f.ctl.next_due() > f.ctl.now()); // the running one goes on
  REQUIRE(drive_until(f.ctl, hook));
  CHECK(running.status.has_value());
}

TEST_CASE("adc: a fifth request with four queued is no_buffer_space") {
  fixture f;
  auto ch = f.ctl.attach(0);
  REQUIRE(ch.has_value());
  adc::result<std::uint32_t> got[5] = {std::unexpected(no_error), std::unexpected(no_error),
                                       std::unexpected(no_error), std::unexpected(no_error),
                                       std::unexpected(no_error)};
  done_hook hooks[5];
  for (int i = 0; i < 5; ++i)
    start_detached(read_into(*ch, got[i]), &hooks[i]);
  CHECK(hooks[4].done);
  CHECK_EQ(got[4].error_or(no_error), error::no_buffer_space);
  REQUIRE(drive_until(f.ctl, hooks[3]));
  for (int i = 0; i < 4; ++i)
    CHECK(got[i].has_value());
}

TEST_CASE("adc: a conversion that never comes fails at its bound, not before") {
  fixture f;
  auto ch = f.ctl.attach(0);
  REQUIRE(ch.has_value());
  f.ctl.fail_next(error::timeout);
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  const time::instant began = f.ctl.now();
  REQUIRE(f.run(read_into(*ch, got)));
  CHECK_EQ(got.error_or(no_error), error::timeout);
  // A conversion, twice its period, and the slack: 2 + 4 us + 1 ms.
  CHECK_EQ((f.ctl.now() - began).ns, 1'006'000);
  CHECK_EQ(f.ctl.conversions(), 0u);
}

TEST_CASE("adc: a channel destroyed under its capture frees the input; the capture completes") {
  fixture f;
  adc::completion out;
  done_hook hook;
  {
    auto ch = f.ctl.attach(2);
    REQUIRE(ch.has_value());
    start_detached(capture_into(*ch, f.buffer(), 4, 10'000, out), &hook);
  }
  CHECK(f.ctl.attach(2).has_value());
  REQUIRE(drive_until(f.ctl, hook));
  CHECK(out.status.has_value());
  CHECK_EQ(out.transferred, 8u);
}

TEST_CASE("adc: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(error::canceled, error::conversion), "");
}
