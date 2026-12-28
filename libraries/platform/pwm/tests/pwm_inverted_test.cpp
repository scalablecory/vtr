// pwm/inverted.hpp: the simulated controller behind wires that are turned round passes the
// contract suite, with the levels looked at behind them; a timer that cannot invert; the errors
// of attach; what the line does before the first apply.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/exec/run.hpp>
#include <vtr/pwm/inverted.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/pwm/sim.hpp>
#include <vtr/pwm/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using pwm::error;
using pwm::polarity;
using pwm::waveform;

namespace {

using timer_type = pwm::sim::controller<2>;
using line_type = pwm::inverted<timer_type::channel>;

static_assert(pwm::channel<line_type>);
static_assert(sizeof(line_type) == sizeof(timer_type::channel));

// The controller as the program at the far end of the wires sees it.
struct behind_wires {
  using channel_type = line_type;
  timer_type timer;
  pwm::result<line_type> attach(std::uint32_t index) noexcept {
    return pwm::attach_inverted(timer, index);
  }
};

struct fixture {
  using controller_type = behind_wires;
  behind_wires wires;
  behind_wires& controller() { return wires; }
  bool run(task<void> work) {
    exec::run(std::move(work), wires.timer);
    return true;
  }
  time::instant now() { return wires.timer.now(); }
  void inject(error why) { wires.timer.fail_next(why); }
  bool level(std::uint32_t index) { return !wires.timer.level(index); }
};

template <class Channel>
task<pwm::result<waveform>> apply(Channel& to, waveform wave, io::cancel_token stop = {}) {
  co_return co_await to.apply(wave, stop);
}

// For how many of a hundred looks in one period of 40 us the pin is high.
int high(const timer_type& timer, std::uint32_t index) {
  int seen = 0;
  for (int i = 0; i < 100; ++i)
    seen += timer.level_at(index, timer.now() + time::nanoseconds(400 * i)) ? 1 : 0;
  return seen;
}

} // namespace

TEST_CASE("pwm inverted: channels on wires that are turned round pass the contract") {
  for (const char* name : pwm::testing::case_names) {
    fixture bench;
    const auto got = pwm::testing::run_case(bench, name);
    if (!got.ok())
      std::fprintf(stderr, "  %s failed at line %d: %s\n", got.suite_case, got.line, got.expr);
    CHECK(got.ok());
  }
}

TEST_CASE("pwm inverted: the pin is low for the part that the far end is to be high") {
  timer_type timer;
  auto fan = pwm::attach_inverted(timer, 0);
  REQUIRE(fan.has_value());
  const auto wanted = pwm::duty(25'000, 0.30);
  const auto got = exec::run(apply(*fan, wanted), timer);
  REQUIRE(got.has_value());
  CHECK(*got == wanted); // as it was asked for, not as it is at the pin
  CHECK(fan->current() == wanted);
  CHECK(fan->quantize(wanted) == wanted);
  CHECK_EQ(high(timer, 0), 70);
}

TEST_CASE("pwm inverted: a waveform that asks for the other polarity gets the pin's own") {
  timer_type timer;
  auto line = pwm::attach_inverted(timer, 0);
  REQUIRE(line.has_value());
  auto wanted = pwm::duty(25'000, 0.30);
  wanted.polarity = polarity::inverted;
  REQUIRE(exec::run(apply(*line, wanted), timer).has_value());
  CHECK_EQ(high(timer, 0), 30);
  CHECK(line->current() == wanted);
}

TEST_CASE("pwm inverted: off is low at the far end, and before the first apply it is high") {
  timer_type timer;
  auto fan = pwm::attach_inverted(timer, 0);
  REQUIRE(fan.has_value());
  CHECK(!timer.level(0)); // attach moved nothing
  CHECK(fan->current() == waveform{.polarity = polarity::inverted});
  REQUIRE(exec::run(apply(*fan, {}), timer).has_value());
  CHECK(timer.level(0));
  CHECK(fan->current() == waveform{});
}

TEST_CASE("pwm inverted: a timer that cannot invert is told by attach, and its channel is free") {
  timer_type timer({.can_invert = false});
  CHECK_EQ(pwm::attach_inverted(timer, 0).error_or(error::fault), error::unsupported);
  CHECK(timer.attach(0).has_value());
}

TEST_CASE("pwm inverted: the errors of attach are passed on, and a stop ends an apply") {
  timer_type timer;
  auto taken = timer.attach(0);
  REQUIRE(taken.has_value());
  CHECK_EQ(pwm::attach_inverted(timer, 0).error_or(error::fault), error::in_use);
  CHECK_EQ(pwm::attach_inverted(timer, 2).error_or(error::fault), error::invalid_argument);
  auto line = pwm::attach_inverted(timer, 1);
  REQUIRE(line.has_value());
  io::cancel_source stop;
  stop.request_cancel();
  const auto got = exec::run(apply(*line, pwm::duty(25'000, 0.5), stop.token()), timer);
  CHECK_EQ(got.error_or(error::fault), error::canceled);
}
