// The ADC for tasks (adc.hpp) over its register model: decision 0099's contract, polled and by the
// interrupt; the temperature; that no sample of one request reaches another; what is lost and what
// is said when the program or the converter does not keep up; and each assumption's other side.
// The datasheet's constants stand here as numbers.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vtr/adc/adc.hpp>
#include <vtr/adc/testing/contract.hpp>
#include <vtr/adc/volts.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rp2350/adc.hpp>
#include <vtr/rp2350/testing/adc_model.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using adc::error;
using model = rp2350::testing::adc_model;

namespace {

constexpr auto no_error = static_cast<error>(0xff);

struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* hook) noexcept { static_cast<done_hook*>(hook)->done = true; };
  }
};

// Counts the cycles of clk_adc, 48 MHz, that the bench lets pass.
struct bench_clock {
  std::uint64_t cycles = 0;
  [[nodiscard]] time::instant now() const noexcept {
    return time::instant{static_cast<std::int64_t>(cycles * 1000 / 48)};
  }
};

using block_type = rp2350::adc_block<model::sp::bus_type, bench_clock>;
static_assert(adc::controller<block_type>);

struct bench {
  using controller_type = block_type;

  explicit bench(bool by_interrupt = true, bool begin = true) : interrupts(by_interrupt) {
    if (begin)
      started = block.start().has_value();
  }
  model chip;
  bench_clock clock;
  bool interrupts, started = false;
  block_type block{chip.registers.bus(), clock};
  fixed_buffer_pool<256, 8> pool;

  block_type& controller() { return block; }
  time::instant now() const { return clock.now(); }
  void set_input(std::uint32_t n, std::uint64_t microvolts) { chip.input_uv[n] = microvolts; }
  lease buffer() { return pool.try_acquire(); }
  void inject(error why) { (why == error::conversion ? chip.flag_next : chip.hang_next) = true; }

  void pass(std::uint64_t cycles) {
    chip.advance(cycles);
    clock.cycles += cycles;
  }
  // The loop: it sleeps until the interrupt or the driver's deadline, or looks every 20 us.
  bool until(const bool& done) {
    for (int round = 0; round < 200'000 && !done; ++round) {
      if (block.poll() || (interrupts && chip.interrupt()))
        continue;
      const time::instant due = block.next_deadline();
      std::uint64_t sleep = interrupts ? chip.until_interrupt() : 960;
      if (due != time::instant::max()) {
        const std::int64_t left = (due - now()).ns * 48 / 1000 + 1;
        const auto cycles = static_cast<std::uint64_t>(left > 0 ? left : 1);
        sleep = sleep == 0 || cycles < sleep ? cycles : sleep;
      }
      if (sleep == 0)
        return done; // it would sleep for ever
      pass(sleep);
    }
    return done;
  }
  bool run(task<void> work) {
    done_hook hook;
    start_detached(std::move(work), &hook);
    return until(hook.done);
  }
  bool clean() const {
    return chip.registers.faults() == 0 && chip.unmodelled == 0 && chip.started_busy == 0;
  }
};

task<void> read_into(block_type::channel& from, adc::result<std::uint32_t>& out,
                     std::uint32_t count = 1) {
  out = co_await from.read_sum(count);
}
task<void> capture_into(block_type::channel& from, lease buffer, std::uint32_t samples,
                        std::uint32_t rate, adc::completion& out, io::cancel_token stop = {}) {
  out = co_await from.capture(std::move(buffer), samples, rate, stop);
}
std::uint32_t code_of(std::uint64_t microvolts) {
  return static_cast<std::uint32_t>(microvolts * 4096 / 3'300'000);
}

} // namespace

TEST_CASE("rp2350 adc: the contract of a converter, by interrupt and polled") {
  for (const bool interrupts : {true, false})
    for (const char* const name : adc::testing::case_names) {
      bench b(interrupts);
      REQUIRE(b.started);
      const auto report = adc::testing::run_case(b, name);
      if (!report.ok())
        std::fprintf(stderr, "  %s, line %d: %s\n", report.suite_case, report.line, report.expr);
      CHECK(report.ok());
      CHECK(b.clean());
    }
}

TEST_CASE("rp2350 adc: the registers that a read writes, as the datasheet numbers them") {
  bench b;
  auto input = b.block.attach(3);
  REQUIRE(input.has_value());
  b.chip.input_uv[3] = 1'650'000;
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  REQUIRE(b.run(read_into(*input, got)));
  CHECK_EQ(got.value_or(0), 2048u);
  CHECK_EQ(b.chip.registers.peek(0x00) & 0xf00fu, 0x3001u); // CS: AINSEL 3, EN
  CHECK_EQ(b.chip.registers.peek(0x08) & 0xfu, 0x5u);       // FCS: EN, ERR
  CHECK_EQ(rp2350::base::adc, 0x400a'0000u);
  CHECK_EQ(rp2350::adc_interrupt_line, 35u);
}

TEST_CASE("rp2350 adc: the temperature is the datasheet's formula") {
  // 12.4.6's example: 891 at 3.3 V is 20.1 degrees, and 24.3 with a reference 1 % lower.
  CHECK(std::fabs(rp2350::adc_celsius(891, 1, 3'300'000) - 20.1f) < 0.3f);
  CHECK(std::fabs(rp2350::adc_celsius(891, 1, 3'267'000) - 24.3f) < 0.3f);
  for (const std::uint32_t count : {1u, 16u, 64u})
    for (std::uint32_t code = 0; code < 4096; code += 5) {
      const long double volts = (code + 0.5L) * 3.27L / 4096;
      const long double want = 27.0L - (volts - 0.706L) / 0.001721L;
      const float got = rp2350::adc_celsius(code * count, count, 3'270'000);
      CHECK(std::fabs(static_cast<long double>(got) - want) < 0.001L);
    }
}

TEST_CASE("rp2350 adc: a sum has the noise of its mean, and its limits") {
  bench b;
  auto input = b.block.attach(1);
  REQUIRE(input.has_value());
  b.chip.input_uv[1] = 1'000'000;
  b.chip.noise = {3, -2, 1, -2};
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  REQUIRE(b.run(read_into(*input, got, 64)));
  CHECK_EQ(got.value_or(0), 64 * code_of(1'000'000));
  REQUIRE(b.run(read_into(*input, got, 65)));
  CHECK(got.error_or(no_error) == error::invalid_argument);
  REQUIRE(b.run(read_into(*input, got, 0)));
  CHECK(got.error_or(no_error) == error::invalid_argument);
  // One bad sample spoils a sum.
  b.chip.flag_next = true;
  REQUIRE(b.run(read_into(*input, got, 16)));
  CHECK(got.error_or(no_error) == error::conversion);
  CHECK(b.clean());
}

TEST_CASE("rp2350 adc: the sensor is on from its attach, and is read when it has settled") {
  bench b;
  CHECK_EQ(b.chip.registers.peek(0) & 2u, 0u); // it costs current
  b.pass(1'000'000);
  auto sensor = b.block.attach(4);
  REQUIRE(sensor.has_value());
  CHECK_EQ(b.chip.registers.peek(0) & 2u, 2u);
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  REQUIRE(b.run(read_into(*sensor, got, 16)));
  REQUIRE(got.has_value());
  CHECK(std::fabs(rp2350::adc_celsius(*got, 16, 3'300'000) - 27.0f) < 0.5f);
  // And at once from then on.
  const time::instant before = b.now();
  REQUIRE(b.run(read_into(*sensor, got)));
  CHECK((b.now() - before).ns < 100'000);
}

TEST_CASE("rp2350 adc: a sensor that is attached during a series settles, however soon that ends") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  b.pass(200'000);
  adc::completion series;
  done_hook hook;
  start_detached(capture_into(*input, b.buffer(), 50, 100'000, series), &hook);
  (void)b.block.poll();
  b.pass(480ull * 40);
  auto sensor = b.block.attach(4);
  REQUIRE(sensor.has_value());
  const time::instant attached = b.now();
  REQUIRE(b.until(hook.done));
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  REQUIRE(b.run(read_into(*sensor, got, 16)));
  CHECK((b.now() - attached).ns >= 3'000'000);
  REQUIRE(got.has_value());
  CHECK(std::fabs(rp2350::adc_celsius(*got, 16, 3'300'000) - 27.0f) < 0.5f);
}

TEST_CASE("rp2350 adc: a stopped capture's last sample is not the next request's") {
  // The stop at every cycle of a conversion and of the pause between two, and with a READY that is
  // up for a while after a conversion has begun.
  for (std::uint64_t at = 0; at < 3 * 130; ++at) {
    const std::uint64_t after = 960 + at % 130;
    bench b;
    b.chip.ready_lags = std::array{0u, 5u, 20u}[at / 130];
    auto one = b.block.attach(0), other = b.block.attach(1);
    REQUIRE(one.has_value() && other.has_value());
    b.pass(200'000);
    b.chip.input_uv[0] = 3'000'000;
    b.chip.input_uv[1] = 300'000;
    io::cancel_source stop;
    adc::completion series;
    adc::result<std::uint32_t> got{std::unexpected(no_error)};
    done_hook first, second;
    start_detached(capture_into(*one, b.buffer(), 100, 400'000, series, stop.token()), &first);
    start_detached(read_into(*other, got), &second);
    (void)b.block.poll(); // it begins
    b.pass(after);
    stop.request_cancel();
    REQUIRE(b.until(second.done));
    REQUIRE(first.done);
    CHECK(series.status.error_or(no_error) == error::canceled);
    CHECK_EQ(got.value_or(0), code_of(300'000));
    CHECK(b.clean());
  }
}

TEST_CASE("rp2350 adc: samples that nobody took in time are told as lost") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  b.pass(200'000);
  adc::completion series;
  done_hook hook;
  start_detached(capture_into(*input, b.buffer(), 40, 10'000, series), &hook);
  (void)b.block.poll();
  b.pass(48'000); // ten samples, and the FIFO has room for eight
  REQUIRE(b.until(hook.done));
  CHECK(series.status.has_value());
  CHECK(series.discontinuity);
  CHECK_EQ(series.transferred, 80u);
  CHECK(b.chip.lost > 0u);
  // The next one is whole.
  done_hook again;
  start_detached(capture_into(*input, b.buffer(), 40, 10'000, series), &again);
  REQUIRE(b.until(again.done));
  CHECK(series.status.has_value() && !series.discontinuity);
}

TEST_CASE("rp2350 adc: a short capture ends with its last sample, by interrupt") {
  for (std::uint32_t samples = 1; samples <= 11; ++samples) {
    bench b;
    auto input = b.block.attach(0);
    REQUIRE(input.has_value());
    b.pass(200'000);
    adc::completion series;
    const std::uint64_t from = b.clock.cycles;
    REQUIRE(b.run(capture_into(*input, b.buffer(), samples, 10'000, series)));
    CHECK(series.status.has_value());
    CHECK_EQ(series.transferred, 2 * samples);
    const std::uint64_t took = b.clock.cycles - from;
    CHECK(took <= (samples - 1) * 4800 + 96 + 10); // 10,000 a second of 48 MHz
    CHECK_EQ(b.chip.registers.peek(0x18), 0u);     // INTE off again
  }
}

TEST_CASE("rp2350 adc: the rates that the divider reaches") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  adc::completion series;
  const auto how = [&](std::uint32_t rate) {
    REQUIRE(b.run(capture_into(*input, b.buffer(), 2, rate, series)));
    return series.status.error_or(no_error);
  };
  CHECK(how(500'000) == no_error);
  CHECK(how(500'005) == no_error); // within the rounding
  CHECK(how(500'100) == error::unsupported);
  CHECK(how(733) == no_error);
  CHECK(how(732) == error::unsupported);
}

TEST_CASE("rp2350 adc: the fastest rates come as fast as they were asked for") {
  // A trigger during a conversion is ignored, so an INT of 95 would halve the rate (12.4.3.2).
  const auto cycles = [](std::uint32_t rate) {
    bench b;
    auto input = b.block.attach(0);
    REQUIRE(input.has_value());
    b.pass(200'000);
    b.chip.cycles_per_access = 0; // the clock does not see those
    adc::completion series;
    const std::uint64_t from = b.clock.cycles;
    REQUIRE(b.run(capture_into(*input, b.buffer(), 100, rate, series)));
    CHECK(series.status.has_value() && !series.discontinuity);
    return b.clock.cycles - from;
  };
  for (const std::uint32_t rate : {500'000u, 498'000u, 497'000u, 495'000u, 494'000u, 480'000u}) {
    const std::uint64_t wanted = 48'000'000ull * 99 / rate + 96, took = cycles(rate);
    CHECK(took >= wanted * 99 / 100);
    CHECK(took <= wanted * 101 / 100 + 10);
  }
}

TEST_CASE("rp2350 adc: a converter that never gets ready does not start, nor hold the core") {
  bench b(true, false);
  b.chip.ready_after = 1'000'000'000;
  CHECK(b.block.start().error_or(no_error) == error::timeout);
  CHECK(b.block.attach(0).error_or(no_error) == error::fault);
  CHECK_EQ(b.chip.registers.peek(0), 0u); // off
  b.chip.ready_after = 100;
  CHECK(b.block.start().has_value());
  CHECK(b.block.attach(0).has_value());
}

TEST_CASE("rp2350 adc: a configuration that cannot be is refused before anything is written") {
  using rp2350::adc_config;
  using time::milliseconds;
  CHECK(adc_config{}.valid());
  CHECK(adc_config{.reference_uv = 4'000'000, .clock_hz = 1, .settle = milliseconds(0)}.valid());
  const adc_config wrong[] = {{.reference_uv = 0},
                              {.reference_uv = 4'000'001},
                              {.clock_hz = 0},
                              {.settle = milliseconds(-1)},
                              {.slack = milliseconds(0)}};
  for (const adc_config& config : wrong) {
    CHECK(!config.valid());
    bench b(true, false);
    const auto before = b.chip.registers.peek(0);
    block_type block(b.chip.registers.bus(), b.clock, config);
    CHECK(block.start().error_or(no_error) == error::invalid_argument);
    CHECK(block.attach(0).error_or(no_error) == error::fault);
    CHECK_EQ(b.chip.registers.peek(0), before);
  }
}

TEST_CASE("rp2350 adc: without its clock the first access ends the program as a bus fault") {
  const auto [at_start, first] = vtr::testing::panics_with([] {
    bench b(true, false);
    b.chip.dead = true;
    (void)b.block.start();
  });
  CHECK(at_start);
  CHECK(first.contains("a bus fault"));
  const auto [later, second] = vtr::testing::panics_with([] {
    bench b;
    auto input = b.block.attach(0);
    b.pass(200'000);
    b.chip.dead = true;
    adc::result<std::uint32_t> got{std::unexpected(no_error)};
    (void)b.run(read_into(*input, got));
  });
  CHECK(later);
  CHECK(second.contains("a bus fault"));
}

TEST_CASE("rp2350 adc: a converter that hangs later is told by each request, and a capture ends") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  b.pass(200'000);
  adc::completion series;
  done_hook hook;
  start_detached(capture_into(*input, b.buffer(), 100, 10'000, series), &hook);
  (void)b.block.poll();
  b.pass(9'700); // three samples, and the fourth is set; the one after it hangs
  b.chip.hangs_for_good = b.chip.hang_next = true;
  const time::instant from = b.now();
  REQUIRE(b.until(hook.done));
  CHECK(series.status.error_or(no_error) == error::timeout);
  CHECK_EQ(series.transferred, 8u);
  CHECK((b.now() - from).ns < 4'000'000);
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  for (int n = 0; n < 6; ++n) { // more often than there are slots
    REQUIRE(b.run(read_into(*input, got)));
    CHECK(got.error_or(no_error) == error::timeout);
  }
  REQUIRE(b.run(capture_into(*input, b.buffer(), 4, 10'000, series)));
  CHECK(series.status.error_or(no_error) == error::timeout);
  b.chip.hangs_for_good = false;
  REQUIRE(b.run(read_into(*input, got))); // whose switching off and on helps now
  CHECK(got.error_or(no_error) == error::timeout);
  REQUIRE(b.run(read_into(*input, got)));
  CHECK(got.has_value());
}

TEST_CASE("rp2350 adc: a capture whose task has ended writes nothing more into its memory") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  b.chip.input_uv[0] = 1'000'000;
  b.pass(200'000);
  std::array<std::byte, 200> memory{};
  adc::completion series;
  {
    auto work = capture_into(*input, lease::borrow(memory), 100, 10'000, series);
    work.handle().resume();
    (void)b.block.poll();
    b.pass(30'000); // six samples wait in the FIFO
  }
  memory.fill(std::byte{0xaa});
  CHECK(b.block.poll());
  CHECK_EQ(std::ranges::count(memory, std::byte{0xaa}), 200);
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  REQUIRE(b.run(read_into(*input, got)));
  CHECK_EQ(got.value_or(0), code_of(1'000'000));
}

TEST_CASE("rp2350 adc: samples past the last one that was asked for are no loss") {
  // For each length: how long nobody looks, in samples, and whether one of the wanted is lost.
  for (std::uint32_t samples = 1; samples <= 12; ++samples)
    for (std::uint32_t away = 1; away <= 14; ++away) {
      bench b;
      auto input = b.block.attach(0);
      REQUIRE(input.has_value());
      b.pass(200'000);
      adc::completion series;
      done_hook hook;
      start_detached(capture_into(*input, b.buffer(), samples, 100'000, series), &hook);
      (void)b.block.poll();
      b.pass(480ull * away);
      REQUIRE(b.until(hook.done));
      CHECK(series.status.has_value());
      CHECK_EQ(series.transferred, 2 * samples);
      CHECK_EQ(series.discontinuity, samples > 8 && away > 8);
    }
}

TEST_CASE("rp2350 adc: a sample lost between the look at the FIFO and its first word is told") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  b.pass(200'000);
  adc::completion series;
  done_hook hook;
  // The second look finds all that is still wanted, and says nothing of what came between.
  start_detached(capture_into(*input, b.buffer(), 16, 100'000, series), &hook);
  (void)b.block.poll();
  b.pass(480ull * 7 + 120); // eight are there, and the ninth comes 456 cycles from now
  REQUIRE(b.chip.lost == 0u);
  b.chip.cycles_per_access = 400; // the processor is taken away at each access
  (void)b.block.poll();
  b.chip.cycles_per_access = 1;
  REQUIRE(b.chip.lost != 0u);
  b.pass(480ull * 9); // and it is full again
  REQUIRE(b.until(hook.done));
  CHECK(series.status.has_value());
  CHECK(series.discontinuity);
}

TEST_CASE("rp2350 adc: after stop() nothing is due, and a canceled request still ends") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  b.pass(200'000);
  io::cancel_source stop;
  adc::completion series;
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  done_hook first, second;
  start_detached(capture_into(*input, b.buffer(), 50, 10'000, series, stop.token()), &first);
  start_detached(read_into(*input, got), &second);
  (void)b.block.poll();
  b.pass(10'000);
  b.block.stop();
  CHECK(b.block.next_deadline() == time::instant::max());
  b.pass(10'000'000);
  const std::uint64_t writes = b.chip.registers.writes();
  CHECK(!b.block.poll());
  CHECK(!first.done && !second.done);
  stop.request_cancel();
  CHECK(b.block.next_deadline() <= b.now());
  CHECK(b.block.poll());
  CHECK(first.done);
  CHECK(series.status.error_or(no_error) == error::canceled);
  CHECK(b.block.next_deadline() == time::instant::max());
  CHECK_EQ(b.chip.registers.writes(), writes); // the block may be in its reset
  REQUIRE(b.block.start().has_value());
  REQUIRE(b.until(second.done));
  CHECK(got.has_value());
}

TEST_CASE("rp2350 adc: a hang that nothing ends is told every time") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  b.chip.hangs_for_good = b.chip.hang_next = true;
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  for (int n = 0; n < 6; ++n) {
    REQUIRE(b.run(read_into(*input, got)));
    CHECK(got.error_or(no_error) == error::timeout);
  }
}

TEST_CASE("rp2350 adc: READY that is late to go down does not end a read too soon") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  b.chip.ready_lags = 20;
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  for (const std::uint64_t microvolts : {500'000u, 2'500'000u, 1'000'000u}) {
    b.chip.input_uv[0] = microvolts;
    REQUIRE(b.run(read_into(*input, got)));
    CHECK_EQ(got.value_or(0), code_of(microvolts));
  }
  CHECK(b.clean());
}

TEST_CASE("rp2350 adc: a task that ends while it waits leaves nothing behind") {
  bench b;
  auto input = b.block.attach(0);
  REQUIRE(input.has_value());
  for (int n = 0; n < 9; ++n) { // more often than there are slots
    adc::completion series;
    {
      auto work = capture_into(*input, b.buffer(), 50, 10'000, series);
      work.handle().resume();
      b.pass(200'000);
      (void)b.block.poll();
      b.pass(10'000);
    }
    CHECK(b.block.poll());
  }
  adc::result<std::uint32_t> got{std::unexpected(no_error)};
  REQUIRE(b.run(read_into(*input, got)));
  CHECK(got.has_value());
  CHECK_EQ(b.pool.available(), 8u);
}

TEST_CASE("rp2350 adc: stop() switches it off, and before a start touches nothing") {
  bench b(true, false);
  b.block.stop();
  CHECK_EQ(b.chip.registers.writes(), 0u);
  REQUIRE(b.block.start().has_value());
  {
    auto sensor = b.block.attach(4);
    REQUIRE(sensor.has_value());
  }
  b.block.stop();
  CHECK_EQ(b.chip.registers.peek(0), 0u);
  CHECK_EQ(b.chip.registers.peek(0x18), 0u);
}
