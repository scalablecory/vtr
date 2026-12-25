// adc/volts.hpp on the simulated converter: the voltage of a code against a long double
// reference, a reading and a series in volts, a series with a gap, and each way to fail.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>
#include <vtr/adc/sim.hpp>
#include <vtr/adc/volts.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using adc::error;
using time::microseconds;

namespace {

using converter = adc::sim::converter<2>;

struct bench {
  adc::samples<8> memory;
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor time{vtr::time::clock_ref(clock)};
  converter device;
  converter::channel input = *device.attach(1);

  explicit bench(const adc::sim::options& shape = {}) : device(shape) {}
  template <class T>
  T run(task<T> work) {
    return exec::run(time, std::move(work), world, device);
  }
};

task<adc::result<float>> reads(bench& b, io::cancel_token stop = {}) {
  co_return co_await adc::read_volts(b.input, stop);
}
// The series as a list, so that a check can show it.
task<adc::result<std::vector<float>>> measures(bench& b, std::uint32_t rate_hz,
                                               io::cancel_token stop = {}) {
  const auto got = co_await adc::measure(b.input, b.memory, rate_hz, stop);
  if (!got)
    co_return std::unexpected(got.error());
  std::vector<float> all;
  for (const float volts : *got)
    all.push_back(volts);
  co_return all;
}
task<adc::result<float>> reads_soon(bench& b) {
  co_return co_await io::within(b.time, microseconds(1), [&](io::cancel_token stop) {
    return adc::read_volts(b.input, stop);
  });
}

} // namespace

TEST_CASE("adc volts: a reading is the middle of its code's step, at every width") {
  const std::uint32_t reference_uv = 3'300'000;
  for (const std::uint8_t bits : {std::uint8_t{8}, std::uint8_t{12}, std::uint8_t{16}}) {
    bench b({.bits = bits, .reference_uv = reference_uv});
    for (const std::uint32_t pin_uv : {0u, 1u, 1'000'000u, 1'850'000u, 3'299'999u}) {
      b.device.set_input(1, pin_uv);
      const auto volts = b.run(reads(b));
      REQUIRE(volts.has_value());
      const long double step = 3.3L / std::ldexp(1.0L, bits);
      const long double exact =
          (static_cast<long double>(adc::code_for(pin_uv, bits, reference_uv)) + 0.5L) * step;
      CHECK(std::fabs(static_cast<long double>(*volts) - exact) <= exact * 2e-7L);
    }
  }
}

TEST_CASE("adc volts: the highest code is `most_volts`, and the one below it is less") {
  bench b;
  b.device.set_input(1, 9'000'000); // far above the reference
  const auto over = b.run(reads(b));
  REQUIRE(over.has_value());
  CHECK(*over >= adc::most_volts(b.input));
  b.device.set_input(1, 3'298'000); // code 4093
  const auto under = b.run(reads(b));
  REQUIRE(under.has_value());
  CHECK(*under < adc::most_volts(b.input));
}

TEST_CASE("adc volts: a series has every sample, in order") {
  bench b;
  for (int i = 0; i < 8; ++i) // a step of 0.3 V before each sample is taken
    b.world.after(microseconds(1000 * i),
                  [&b, i] { b.device.set_input(1, 300'000 * static_cast<std::uint64_t>(i + 1)); });
  const auto got = b.run(measures(b, 1000));
  REQUIRE(got.has_value());
  REQUIRE(got->size() == 8u);
  for (std::size_t i = 0; i < 8; ++i)
    CHECK(std::fabs((*got)[i] - 0.3f * static_cast<float>(i + 1)) < 0.001f);
}

TEST_CASE("adc volts: a series with a gap is `samples_lost`, and the next one is whole") {
  bench b;
  b.device.fail_next(error::samples_lost);
  CHECK(b.run(reads(b)).has_value()); // a reading has none to lose
  CHECK_EQ(b.run(measures(b, 1000)).error_or(error::fault), error::samples_lost);
  CHECK(b.run(measures(b, 1000)).has_value());
}

TEST_CASE("adc volts: what the converter says goes to the caller") {
  bench b;
  b.device.fail_next(error::conversion);
  CHECK_EQ(b.run(reads(b)).error_or(error::fault), error::conversion);
  b.device.fail_next(error::timeout);
  CHECK_EQ(b.run(measures(b, 1000)).error_or(error::fault), error::timeout);
  CHECK_EQ(b.run(measures(b, 0)).error_or(error::fault), error::invalid_argument);
  CHECK_EQ(b.run(measures(b, 1'000'000'000)).error_or(error::fault), error::unsupported);
}

TEST_CASE("adc volts: a stop and a limit end both calls") {
  bench b;
  io::cancel_source stop;
  stop.request_cancel();
  CHECK_EQ(b.run(reads(b, stop.token())).error_or(error::fault), error::canceled);
  CHECK_EQ(b.run(measures(b, 1000, stop.token())).error_or(error::fault), error::canceled);
  CHECK_EQ(b.run(reads_soon(b)).error_or(error::fault), error::timed_out);
}
