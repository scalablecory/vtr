// pwm/say.hpp: a pulse and a duty as waveforms, to the nanosecond and at the ends of their
// range, and what is no waveform refused where every other one is.
#include <cstdint>
#include <limits>
#include <vtr/pwm/pwm.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using pwm::error;
using pwm::waveform;
using time::microseconds;
using time::milliseconds;
using time::nanoseconds;

namespace {

// What a counter of 1 GHz, with a tick for each nanosecond, says to it.
error said(const waveform& wanted) {
  return pwm::quantize(wanted, 1'000'000'000, 1, UINT32_MAX).error_or(error::fault);
}
constexpr error taken = error::fault; // no error

} // namespace

TEST_CASE("pwm: pulse says how long a period and its active part are") {
  CHECK(pwm::pulse(milliseconds(20), microseconds(1500)) ==
        waveform({.period_ns = 20'000'000, .duty_ns = 1'500'000, .enabled = true}));
}

TEST_CASE("pwm: pulse takes all of a period, none of it, and one of 4.29 s, and no more") {
  const auto longest = nanoseconds(UINT32_MAX);
  CHECK_EQ(said(pwm::pulse(milliseconds(1), milliseconds(1))), taken);
  CHECK_EQ(said(pwm::pulse(milliseconds(1), {})), taken);
  CHECK_EQ(pwm::pulse(longest, longest).duty_ns, UINT32_MAX);
  CHECK_EQ(said(pwm::pulse(longest + nanoseconds(1), {})), error::invalid_argument);
  // Each would be 1 ns in 32 bits.
  CHECK_EQ(said(pwm::pulse(longest + nanoseconds(2), {})), error::invalid_argument);
  CHECK_EQ(said(pwm::pulse(milliseconds(1), nanoseconds(0) - longest)), error::invalid_argument);
  CHECK_EQ(said(pwm::pulse(milliseconds(1), milliseconds(1) + nanoseconds(1))),
           error::invalid_argument);
  CHECK_EQ(said(pwm::pulse(milliseconds(1), nanoseconds(-1))), error::invalid_argument);
  CHECK_EQ(said(pwm::pulse({}, {})), error::invalid_argument);
}

TEST_CASE("pwm: duty says how often and how much, rounded to the nearest nanosecond") {
  CHECK(pwm::duty(25'000, 0.30) ==
        waveform({.period_ns = 40'000, .duty_ns = 12'000, .enabled = true}));
  CHECK(pwm::duty(440, 0.5) ==
        waveform({.period_ns = 2'272'727, .duty_ns = 1'136'364, .enabled = true}));
  CHECK_EQ(pwm::duty(600, 0).period_ns, 1'666'667u); // 1'666'666.67
}

TEST_CASE("pwm: duty takes parts from 0 to 1 and rates down to one in 4.29 s, and no more") {
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK_EQ(said(pwm::duty(1000, 0)), taken);
  CHECK_EQ(said(pwm::duty(1000, 1)), taken);
  CHECK_EQ(pwm::duty(1000, 1).duty_ns, 1'000'000u);
  CHECK_EQ(said(pwm::duty(0.25, 0.5)), taken);
  CHECK_EQ(said(pwm::duty(0.2, 0.5)), error::invalid_argument);
  CHECK_EQ(said(pwm::duty(1000, 1.01)), error::invalid_argument);
  CHECK_EQ(said(pwm::duty(1000, -0.01)), error::invalid_argument);
  CHECK_EQ(said(pwm::duty(1000, nan)), error::invalid_argument);
  CHECK_EQ(said(pwm::duty(nan, 0.5)), error::invalid_argument);
  CHECK_EQ(said(pwm::duty(0, 0.5)), error::invalid_argument);
  CHECK_EQ(said(pwm::duty(-1000, 0.5)), error::invalid_argument);
  CHECK_EQ(said(pwm::duty(3e9, 0.5)), error::invalid_argument); // shorter than a nanosecond
}
