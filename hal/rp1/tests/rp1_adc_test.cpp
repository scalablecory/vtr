// rp1 ADC: rp1::adc_block on the simulated RP1 with the ADC register model (adc_model.hpp)
// at the ADC's place (source 52), clk_adc set to 48 MHz. Decision 0099's ADC contract
// polled and by MSI; the temperature sensor against a long double reference of RP2040
// 4.9.5's formula; captures paced by DIV and taken from the FIFO without a CS poll; samples
// lost to a late poll; a conversion in flight kept out of the next operation; ERR; a
// converter that never finishes; clk_adc unknown and the rates refused; a cancel of a
// running capture; a dropped link; and nothing reaching an unmodelled block or field.
#include "adc_model.hpp"
#include "designware_rig.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vtr/adc/testing/contract.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rp1/adc.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;

namespace {

constexpr auto no_adc_error = static_cast<adc::error>(0xff);
constexpr unsigned adc_vector = 52; // Table 2
constexpr unsigned msi_line = 12;
constexpr std::uint32_t clk_adc_hz = 48'000'000;

using block_t = rp1::adc_block<window, vclock>;
static_assert(adc::controller<block_t>);
static_assert(adc::channel<block_t::channel>);

inline rp1::peripheral<window> claim(chip& c, rp1::block_id id) {
  auto r = c.claim(id);
  if (!r)
    std::abort(); // the chip is brought up just before: a claim cannot fail
  return std::move(*r);
}

// The Pi 5 rig: the chip with clk_adc's rate set, the ADC model at the ADC's place, its
// interrupt as source 52, and the block (by MSI when `irqs`).
struct rig {
  explicit rig(bool irqs = false, std::uint32_t clock_hz = clk_adc_hz,
               rp1::block_id id = rp1::block_id::adc)
      : started(bring(fx, ch, clock_hz)), interrupts(irqs),
        blk(attach_and_claim(id), am.clock, with_irqs(irqs)) {
    am.hook_ctx = this;
    am.on_irq = [](void* ctx, bool level) {
      auto* r = static_cast<rig*>(ctx);
      r->fx.rp1.set_source(adc_vector, level);
    };
    if (irqs)
      routed = blk.route(msi_lines{}, msi_line).has_value();
    block_started = blk.start().has_value();
  }
  static bool bring(fixture& f, chip& c, std::uint32_t clock_hz) {
    if (!f.bring_up(c).has_value())
      return false;
    c.set_clock_hz(rp1::clock_id::adc, clock_hz);
    return true;
  }
  rp1::peripheral<window> attach_and_claim(rp1::block_id id) {
    fx.rp1.attach(id, am);
    return claim(ch, id);
  }
  static rp1::adc_config with_irqs(bool irqs) {
    rp1::adc_config c;
    c.interrupts = irqs;
    return c;
  }

  fixture fx;
  chip ch;
  bool started;
  bool interrupts;
  adc_model am;
  block_t blk;
  bool routed = true, block_started = false;
  fixed_buffer_pool<64, 16> pool;
  designware::testing::run_stats last{};

  [[nodiscard]] bool ready() const { return started && routed && block_started; }
  [[nodiscard]] bool clean() const {
    return fx.rp1.unmodelled == 0 && fx.rp1.faults == 0 && am.unmodelled_use == 0 &&
           am.fifo_underflows == 0;
  }

  // The contract's fixture.
  using controller_type = block_t;
  block_t& controller() { return blk; }
  bool run(task<void> t) { return run_on(blk, am, fx.rp1, std::move(t), interrupts, &last); }
  time::instant now() { return am.clock.at; }
  void set_input(std::uint32_t n, std::uint64_t microvolts) { am.input_uv[n] = microvolts; }
  lease buffer() { return pool.try_acquire(); }
  void inject(adc::error e) {
    if (e == adc::error::conversion)
      am.flag_next = true;
    else
      am.stall_next = true;
  }
};

// Polls the block and moves the model's time on until `hook` reports its task done.
bool drive_until(rig& r, const designware::testing::done_hook& hook) {
  for (int i = 0; i < 100'000 && !hook.done; ++i) {
    if (r.blk.poll())
      continue;
    time::instant next = r.am.next_due();
    if (const time::instant due = r.blk.next_due(); due < next)
      next = due;
    if (next == time::instant::max())
      break;
    if (next <= r.am.clock.at)
      next = r.am.clock.at + time::nanoseconds(1);
    r.am.advance_to(next);
  }
  return hook.done;
}

void run_contract(bool interrupts) {
  for (const char* name : adc::testing::case_names) {
    rig r(interrupts);
    REQUIRE(r.ready());
    const auto res = adc::testing::run_case(r, name);
    if (!res.ok())
      std::fprintf(stderr, "  adc contract case %s failed at line %d: %s\n", res.suite_case,
                   res.line, res.expr);
    CHECK(res.ok());
    CHECK(r.clean());
  }
}

task<void> read_into(block_t::channel& ch, adc::result<std::uint32_t>& out) {
  out = co_await ch.read();
}

task<void> capture_into(block_t::channel& ch, lease buf, std::uint32_t samples, std::uint32_t rate,
                        adc::completion& out, io::cancel_token cancel = {}) {
  out = co_await ch.capture(std::move(buf), samples, rate, cancel);
}

task<void> capture_then_read(block_t::channel& a, block_t::channel& b, lease buf,
                             adc::completion& out_cap, adc::result<std::uint32_t>& out_read) {
  out_cap = co_await a.capture(std::move(buf), 8, 500'000); // back to back: one in flight
  out_read = co_await b.read();
}

// RP2040 datasheet 4.9.5 in long double: T = 27 - (code x 3.3 / 4096 - 0.706) / 0.001721.
long double reference_celsius(std::uint32_t code, std::uint32_t reference_uv) {
  const long double v =
      static_cast<long double>(code) * (static_cast<long double>(reference_uv) / 1e6L) / 4096.0L;
  return 27.0L - (v - 0.706L) / 0.001721L;
}

std::uint32_t sample(const lease& buf, std::uint32_t i) {
  const auto b = buf.bytes();
  return std::to_integer<std::uint32_t>(b[2 * i]) |
         (std::to_integer<std::uint32_t>(b[2 * i + 1]) << 8);
}

} // namespace

TEST_CASE("rp1 adc: the ADC passes the ADC contract, polled") { run_contract(false); }
TEST_CASE("rp1 adc: the ADC passes the ADC contract, driven by its MSI") { run_contract(true); }

TEST_CASE("rp1 adc: the sensor's code is RP2040 4.9.5's temperature, to the nearest milli-degree") {
  int wrong = 0;
  for (const std::uint32_t ref : {3'300'000u, 3'000'000u, 1'800'000u})
    for (std::uint32_t code = 0; code < 4096; ++code) {
      // Nearest: within half a milli-degree (a long double tie lands within 1e-6 of it).
      const long double want = reference_celsius(code, ref) * 1000.0L;
      const std::int32_t got = rp1::adc_temperature_millicelsius(code, ref);
      if (std::fabs(static_cast<long double>(got) - want) > 0.5L + 1e-6L) {
        ++wrong;
        std::fprintf(stderr, "  code %u ref %u: %d, reference %.6Lf\n", code, ref, got,
                     reference_celsius(code, ref) * 1000.0L);
      }
    }
  CHECK_EQ(wrong, 0);
  // 0.706 V is 27 degrees: code 876 is 0.70576 V, 27.138 degrees.
  CHECK_EQ(rp1::adc_temperature_millicelsius(876, 3'300'000), 27'138);
  // An exact half (code 1160: 132812.5 below 27 degrees) rounds away from zero.
  CHECK_EQ(rp1::adc_temperature_millicelsius(1160, 3'300'000), -105'813);
}

TEST_CASE("rp1 adc: input 4 is the sensor, powered by TS_EN for its conversion") {
  rig r;
  REQUIRE(r.ready());
  auto sensor = r.blk.attach(rp1::adc_temperature_input);
  REQUIRE(sensor.has_value());
  r.am.input_uv[rp1::adc_temperature_input] = 706'000 - 1'721 * 13; // 40 degrees
  adc::result<std::uint32_t> got{std::unexpected(no_adc_error)};
  REQUIRE(r.run(read_into(*sensor, got)));
  REQUIRE(got.has_value());
  const std::int32_t mc = rp1::adc_temperature_millicelsius(*got, sensor->reference_uv());
  CHECK(mc > 39'000);
  CHECK(mc < 41'000);
  CHECK(r.clean());
}

TEST_CASE("rp1 adc: a capture is paced by DIV and taken from the FIFO, never by polling CS") {
  for (const bool irqs : {false, true}) {
    rig r(irqs);
    REQUIRE(r.ready());
    auto ch = r.blk.attach(2);
    REQUIRE(ch.has_value());
    r.am.input_uv[2] = 1'234'567;
    const unsigned cs_before = r.am.cs_reads;
    adc::completion out;
    const time::instant began = r.am.clock.at;
    REQUIRE(r.run(capture_into(*ch, r.buffer(), 30, 50'000, out)));
    REQUIRE(out.status.has_value());
    CHECK(!out.discontinuity);
    CHECK_EQ(out.transferred, 60u);
    for (std::uint32_t i = 0; i < 30; ++i)
      CHECK_EQ(sample(out.buffer, i), adc::code_for(1'234'567, 12, 3'300'000));
    // 30 samples 20 us apart: the 30th lands 29 periods and one conversion after the start,
    // seen at once by MSI and within the two periods between polls otherwise.
    const std::int64_t took = (r.am.clock.at - began).ns;
    CHECK(took >= 29 * 20'000 + 2'000);
    CHECK(took <= (irqs ? 29 : 31) * 20'000 + 2'000);
    CHECK_EQ(r.am.cs_reads, cs_before);
    CHECK_EQ(r.am.dropped, 0u);
    CHECK(r.clean());
  }
}

TEST_CASE("rp1 adc: polled at its own next_due, a capture never lets the FIFO overflow") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  adc::completion out;
  designware::testing::done_hook hook;
  start_detached(capture_into(*ch, r.buffer(), 30, 100'000, out), &hook);
  for (int i = 0; i < 1'000 && !hook.done; ++i) { // time moves only to the driver's due
    (void)r.blk.poll();
    if (hook.done)
      break;
    const time::instant due = r.blk.next_due();
    REQUIRE(due != time::instant::max());
    r.am.advance_to(due > r.am.clock.at ? due : r.am.clock.at + time::nanoseconds(1));
  }
  REQUIRE(hook.done);
  REQUIRE(out.status.has_value());
  CHECK(!out.discontinuity);
  CHECK_EQ(r.am.dropped, 0u);
  CHECK(r.clean());
}

TEST_CASE("rp1 adc: a late poll loses samples to OVER, and the capture goes on with a gap") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  adc::completion out;
  designware::testing::done_hook hook;
  start_detached(capture_into(*ch, r.buffer(), 20, 100'000, out), &hook);
  r.blk.poll();                                             // the capture starts
  r.am.advance_to(r.am.clock.at + time::microseconds(100)); // ten samples, a FIFO of four
  REQUIRE(drive_until(r, hook));
  REQUIRE(out.status.has_value());
  CHECK(out.discontinuity);
  CHECK_EQ(out.transferred, 40u);
  CHECK_EQ(r.am.dropped, 6u);
  CHECK_EQ(r.blk.stats().overflows, 1u);
  CHECK(r.clean());
}

TEST_CASE("rp1 adc: a conversion in flight when a capture ends never lands in the next read") {
  rig r;
  REQUIRE(r.ready());
  auto a = r.blk.attach(0);
  auto b = r.blk.attach(1);
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  r.am.input_uv[0] = 3'000'000;
  r.am.input_uv[1] = 100'000;
  adc::completion cap;
  adc::result<std::uint32_t> got{std::unexpected(no_adc_error)};
  REQUIRE(r.run(capture_then_read(*a, *b, r.buffer(), cap, got)));
  REQUIRE(cap.status.has_value());
  REQUIRE(got.has_value());
  CHECK_EQ(*got, adc::code_for(100'000, 12, 3'300'000));
  CHECK(!r.am.running());
  CHECK(r.clean());
}

TEST_CASE("rp1 adc: start refuses another block, an unknown clk_adc and a bad config") {
  {
    rig r(false, clk_adc_hz, rp1::block_id::i2c0);
    CHECK(!r.block_started);
  }
  {
    rig r(false, 0); // clk_adc's default rate is not public
    CHECK(r.started);
    CHECK(!r.block_started);
    CHECK_EQ(r.blk.start().error_or(no_adc_error), adc::error::unsupported);
    CHECK_EQ(r.blk.attach(0).error_or(no_adc_error), adc::error::fault);
  }
  {
    rig r(false, 95'999); // below 96 cycles a millisecond: a read's bound could not hold
    CHECK(!r.block_started);
    CHECK_EQ(r.blk.start().error_or(no_adc_error), adc::error::unsupported);
  }
  {
    rig r;
    rp1::adc_config bad;
    bad.reference_uv = 0;
    block_t other(claim(r.ch, rp1::block_id::pwm0), r.am.clock, bad);
    CHECK_EQ(other.start().error_or(no_adc_error), adc::error::invalid_argument);
  }
}

TEST_CASE("rp1 adc: start during a capture is refused and the capture loses no sample") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(1);
  REQUIRE(ch.has_value());
  designware::testing::done_hook hook;
  adc::completion out;
  start_detached(capture_into(*ch, r.buffer(), 8, 10'000, out), &hook);
  CHECK_EQ(r.blk.start().error_or(no_adc_error), adc::error::in_use); // queued
  r.blk.poll();
  r.am.advance_to(r.am.clock.at + time::microseconds(250)); // samples wait in the FIFO
  CHECK_EQ(r.blk.start().error_or(no_adc_error), adc::error::in_use);
  REQUIRE(drive_until(r, hook));
  CHECK(out.status.has_value());
  CHECK_EQ(out.transferred, 16u);
  CHECK(r.blk.start().has_value()); // nothing in flight
  CHECK(r.clean());
}

TEST_CASE("rp1 adc: after a refused restart a bound channel's reads fail at once") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(1);
  REQUIRE(ch.has_value());
  r.fx.rp1.link_down();
  CHECK_EQ(r.blk.start().error_or(no_adc_error), adc::error::fault);
  CHECK(!r.blk.started());
  r.fx.rp1.link_down(false);
  adc::result<std::uint32_t> got{std::unexpected(no_adc_error)};
  REQUIRE(r.run(read_into(*ch, got)));
  CHECK_EQ(got.error_or(no_adc_error), adc::error::fault);
  CHECK(r.blk.start().has_value());
  REQUIRE(r.run(read_into(*ch, got)));
  CHECK(got.has_value());
}

TEST_CASE("rp1 adc: rates faster than a conversion or slower than DIV reaches are unsupported") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  adc::completion out;
  REQUIRE(r.run(capture_into(*ch, r.buffer(), 4, 500'100, out))); // 95.98 cycles
  CHECK_EQ(out.status.error_or(no_adc_error), adc::error::unsupported);
  REQUIRE(r.run(capture_into(*ch, r.buffer(), 4, 500'000, out))); // 96: the fastest
  CHECK(out.status.has_value());
  REQUIRE(r.run(capture_into(*ch, r.buffer(), 2, 732, out))); // 65573 cycles: INT past 16 bits
  CHECK_EQ(out.status.error_or(no_adc_error), adc::error::unsupported);
  REQUIRE(r.run(capture_into(*ch, r.buffer(), 2, 733, out))); // 65484 cycles
  CHECK(out.status.has_value());
  CHECK(r.clean());
}

TEST_CASE("rp1 adc: a cancel stops a running capture at a sample, with the samples before it") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(3);
  REQUIRE(ch.has_value());
  io::cancel_source src;
  adc::completion out;
  designware::testing::done_hook hook;
  start_detached(capture_into(*ch, r.buffer(), 30, 1'000, out, src.token()), &hook);
  r.blk.poll();
  for (int i = 0; i < 6; ++i) { // a poll a millisecond: six samples by the last
    r.am.advance_to(r.am.clock.at + time::microseconds(1'000));
    r.blk.poll();
  }
  REQUIRE(!hook.done);
  src.request_cancel();
  r.blk.poll();
  REQUIRE(hook.done);
  CHECK_EQ(out.status.error_or(no_adc_error), adc::error::canceled);
  CHECK_EQ(out.transferred, 12u);
  r.am.advance_to(r.am.clock.at + time::microseconds(5));
  CHECK(!r.am.running()); // START_MANY cleared: nothing more converts
  CHECK(r.clean());
}

TEST_CASE("rp1 adc: the cancel of a queued capture makes poll() due") {
  rig r(true); // by MSI: next_due() is the running one's bound
  REQUIRE(r.ready());
  auto ch = r.blk.attach(3);
  REQUIRE(ch.has_value());
  io::cancel_source source;
  adc::completion running, queued;
  start_detached(capture_into(*ch, r.buffer(), 30, 1'000, running));
  start_detached(capture_into(*ch, r.buffer(), 30, 1'000, queued, source.token()));
  r.blk.poll();
  CHECK(r.blk.next_due() > r.am.clock.at);
  source.request_cancel();
  CHECK(r.blk.next_due() <= r.am.clock.at);
  r.blk.poll();
  REQUIRE(!queued.status.has_value());
  CHECK_EQ(queued.status.error(), adc::error::canceled);
  CHECK(r.blk.next_due() > r.am.clock.at); // the running one goes on
  adc::result<std::uint32_t> after{std::unexpected(no_adc_error)};
  CHECK(r.run(read_into(*ch, after)));
  CHECK(running.status.has_value());
  CHECK_EQ(running.transferred, 60u);
}

TEST_CASE("rp1 adc: clk_adc stopped fails a read at its bound and a capture at its") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  r.am.clock_stopped = true;
  adc::result<std::uint32_t> got{std::unexpected(no_adc_error)};
  time::instant began = r.am.clock.at;
  REQUIRE(r.run(read_into(*ch, got)));
  CHECK_EQ(got.error_or(no_adc_error), adc::error::timeout);
  CHECK_EQ((r.am.clock.at - began).ns, 1'000'000);
  adc::completion out;
  began = r.am.clock.at;
  REQUIRE(r.run(capture_into(*ch, r.buffer(), 10, 10'000, out)));
  CHECK_EQ(out.status.error_or(no_adc_error), adc::error::timeout);
  // A conversion time after the read's stop, then 2 us + 2 x 10 periods + 1 ms.
  CHECK_EQ((r.am.clock.at - began).ns, 2'000 + 2'000 + 2'000'000 + 1'000'000);
  CHECK_EQ(r.blk.stats().timeouts, 2u);
  CHECK(r.clean());
}

TEST_CASE("rp1 adc: a dropped link fails the operation with fault") {
  rig r;
  REQUIRE(r.ready());
  auto ch = r.blk.attach(0);
  REQUIRE(ch.has_value());
  r.fx.rp1.link_down();
  adc::result<std::uint32_t> got{std::unexpected(no_adc_error)};
  REQUIRE(r.run(read_into(*ch, got)));
  CHECK_EQ(got.error_or(no_adc_error), adc::error::fault);
  CHECK(r.blk.stats().gone > 0u);
}

TEST_CASE("rp1 adc: by MSI, a read takes one poll after the start and INTE is clear when idle") {
  rig r(true);
  REQUIRE(r.ready());
  auto ch = r.blk.attach(1);
  REQUIRE(ch.has_value());
  adc::result<std::uint32_t> got{std::unexpected(no_adc_error)};
  REQUIRE(r.run(read_into(*ch, got)));
  REQUIRE(got.has_value());
  CHECK(r.last.polls <= 3u);
  CHECK(r.last.irq_polls >= 1u);
  CHECK_EQ(r.am.read(rp1::adc_regs::inte), 0u);
  CHECK(!r.fx.rp1.pcie().iack_masked(adc_vector));
  CHECK(r.clean());
}
