// The parts that go on without the program, on the simulated Pico 2: pwm and watchdog.
#include <cstdint>
#include <string>
#include <type_traits>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace pico = vtr::pico2;
namespace pwm = vtr::pwm;
using pico::testing::sim_pico;
using namespace vtr::time;

namespace {

vtr::task<pwm::result<pwm::waveform>> set(pwm::channel auto& to, pwm::waveform wave) {
  co_return co_await to.apply(wave);
}

vtr::task<void> pause(auto& time, duration length) { co_await time.sleep_for(length); }

bool near(double share, double wanted) { return share > wanted - 1e-4 && share < wanted + 1e-4; }

} // namespace

TEST_CASE("pico pwm: a pin has the duty that was asked for, and is low before") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::pwm<16>);
  auto [fan] = computer.start();
  static_assert(pwm::channel<std::remove_reference_t<decltype(fan)>>);
  CHECK_EQ(board.high_share(16), 0.0);
  CHECK(!fan.current().enabled);
  const auto got = computer.run(set(fan, pwm::duty(25'000, 0.30)));
  REQUIRE(got.has_value());
  CHECK_EQ(got->period_ns, 40'000u);
  CHECK_EQ(got->duty_ns, 12'000u);
  CHECK(near(board.high_share(16), 0.30));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico pwm: every pin has its output of the chip") {
  const auto look = []<unsigned Pin>(std::integral_constant<unsigned, Pin>) {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::pwm<Pin>);
    auto [out] = computer.start();
    REQUIRE(computer.run(set(out, pwm::duty(1'000, 0.25))).has_value());
    CHECK(near(board.high_share(Pin), 0.25));
    CHECK_EQ(board.faults(), 0u);
  };
  look(std::integral_constant<unsigned, 0>{});
  look(std::integral_constant<unsigned, 7>{});
  look(std::integral_constant<unsigned, 15>{});
  look(std::integral_constant<unsigned, 17>{});
  look(std::integral_constant<unsigned, 25>{});
  look(std::integral_constant<unsigned, 29>{});
}

TEST_CASE("pico pwm: an inverted one says what the far end of the wire gets") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::pwm<16, pico::inverted>);
  auto [fan] = computer.start();
  static_assert(pwm::channel<std::remove_reference_t<decltype(fan)>>);
  CHECK_EQ(board.high_share(16), 0.0); // the far end is high: the fan turns at full speed
  REQUIRE(computer.run(set(fan, pwm::duty(25'000, 0.30))).has_value());
  CHECK(near(board.high_share(16), 0.70));
  CHECK(fan.current() == pwm::duty(25'000, 0.30));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico pwm: one that is high at rest is so until an apply is in effect") {
  sim_pico board;
  const auto rests = [&](unsigned pin) { return board.high_share(pin) == 1; };
  {
    pico::basic_computer computer(board.chip(), pico::pwm<16, pico::high>,
                                  pico::pwm<17, pico::high>, pico::pwm<2, pico::high>);
    bool all = true; // from the first moment on, also while the pin changes hands
    board.at(microseconds(100), [&] { all = all && board.pins.level[16]; });
    auto [fan, other, alone] = computer.start();
    CHECK(rests(16) && rests(17) && rests(2));
    CHECK_EQ(board.pins.transitions(16), 1u); // to high, once
    CHECK(all);
    CHECK(fan.current() == pwm::waveform{.polarity = pwm::polarity::inverted});
    // A refused one changes nothing.
    REQUIRE(computer.run(set(other, pwm::duty(1'000, 0.5))).has_value());
    CHECK(near(board.high_share(17), 0.5));
    CHECK(!computer.run(set(fan, pwm::duty(440, 0.5))).has_value());
    CHECK(rests(16));
    REQUIRE(computer.run(set(fan, pwm::duty(1'000, 0.25))).has_value());
    CHECK(near(board.high_share(16), 0.25));
    REQUIRE(computer.run(set(alone, pwm::duty(1'000, 0))).has_value());
    CHECK_EQ(board.high_share(2), 0.0);
    CHECK_EQ(board.faults(), 0u);
  }
  CHECK(rests(16) && rests(17) && rests(2));
}

TEST_CASE("pico pwm: a change sleeps until its period begins") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::pwm<2>);
  auto [servo] = computer.start();
  REQUIRE(computer.run(set(servo, pwm::pulse(milliseconds(20), microseconds(1000)))).has_value());
  const auto from = board.now();
  const std::int64_t slept = board.slept_ns;
  REQUIRE(computer.run(set(servo, pwm::pulse(milliseconds(20), microseconds(2000)))).has_value());
  const std::int64_t took = (board.now() - from).ns;
  CHECK(took > 19'900'000 && took < 20'100'000);
  CHECK(board.slept_ns - slept > took - 10'000);
  CHECK(board.sleeps < 6u); // and nothing wakes it in between
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico pwm: two pins of one counter have their own duties and one period") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::pwm<18>, pico::pwm<20>, pico::pwm<19>);
  auto [red, blue, green] = computer.start();
  REQUIRE(computer.run(set(red, pwm::duty(1'000, 0.2))).has_value());
  REQUIRE(computer.run(set(green, pwm::duty(1'000, 0.6))).has_value());
  REQUIRE(computer.run(set(blue, pwm::duty(440, 0.5))).has_value()); // a counter of its own
  CHECK(near(board.high_share(18), 0.2));
  CHECK(near(board.high_share(19), 0.6));
  CHECK(near(board.high_share(20), 0.5));
  const auto refused = computer.run(set(green, pwm::duty(440, 0.5)));
  REQUIRE(!refused);
  CHECK(refused.error() == pwm::error::unsupported);
  CHECK(near(board.high_share(19), 0.6));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico pwm: two outputs of the chip that are one do not compile together") {
  using pico::detail::apart;
  constexpr auto one = pico::pwm<0>.channels, same = pico::pwm<16>.channels;
  static_assert(one == same);
  CHECK(!apart(one, same));
  CHECK(apart(one, pico::pwm<1>.channels, pico::pwm<2>.channels, pico::pwm<31 - 2>.channels));
  // And a part that has no pin at all cannot be there twice.
  using pico::detail::set_of;
  using pico::detail::type_set;
  using dog = pico::watchdog_t;
  CHECK((std::is_same_v<set_of<dog, dog>, type_set<dog>>));
  CHECK((std::is_same_v<set_of<dog, void, int, dog>, type_set<dog, int>>));
}

TEST_CASE("pico pwm: the pin is low after the computer's end") {
  sim_pico board;
  {
    pico::basic_computer computer(board.chip(), pico::pwm<16>, pico::pwm<5, pico::inverted>);
    auto [lamp, fan] = computer.start();
    REQUIRE(computer.run(set(lamp, pwm::duty(1'000, 1))).has_value());
    REQUIRE(computer.run(set(fan, pwm::duty(25'000, 0.3))).has_value());
  }
  CHECK_EQ(board.high_share(16), 0.0);
  CHECK_EQ(board.high_share(5), 0.0); // the fan at full speed
  CHECK_EQ(board.in_reset + board.unknown + board.ticks.unknown, 0u);
}

TEST_CASE("pico pwm: a start that failed touches no block in its reset, and the next one works") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::pwm<16>, pico::watchdog);
  const auto start = [&] {
    try {
      (void)computer.start();
      return 0;
    } catch (const vtr::io_failure& why) {
      return why.is(pico::start_error::crystal)      ? 3
             : why.is(pico::watchdog_error::no_tick) ? 8
                                                     : -1;
    }
  };
  const std::uint32_t crystal = board.clocks.xin_hz;
  board.clocks.xin_hz = 0;
  CHECK_EQ(start(), 3);
  board.clocks.xin_hz = crystal;
  board.ticks.watchdog.dead = true;
  CHECK_EQ(start(), 8); // the watchdog, after the pin had started
  CHECK_EQ(pico::detail::blinks, 8u);
  board.ticks.watchdog.dead = false;
  CHECK_EQ(start(), 0);
  REQUIRE(computer.run(set(computer[pico::pwm<16>], pwm::duty(1'000, 0.5))).has_value());
  CHECK(near(board.high_share(16), 0.5));
  CHECK_EQ(board.in_reset, 0u);
}

TEST_CASE("pico watchdog: a task that comes round in time keeps the board") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::watchdog);
  auto [dog] = computer.start();
  CHECK(!board.dog.enabled());
  const auto work = [](auto& time, auto& dog_of) -> vtr::task<void> {
    for (int round = 0; round < 5; ++round) {
      dog_of.start(seconds(8));
      co_await time.sleep_for(milliseconds(7'999));
    }
  };
  computer.run(work(computer.time(), dog));
  CHECK(!board.dog.ended);
  CHECK(board.dog.resets_all());
  dog.stop();
  computer.run(pause(computer.time(), seconds(20)));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico watchdog: a task that is late loses the board, at the time that was set") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::watchdog);
  auto [dog] = computer.start();
  dog.start(milliseconds(1'500));
  computer.run(pause(computer.time(), milliseconds(1'499)));
  CHECK(!board.dog.ended);
  computer.run(pause(computer.time(), milliseconds(2)));
  CHECK(board.dog.ended);
  CHECK_EQ(board.faults(), 1u);
}

TEST_CASE("pico watchdog: a time that it cannot count panics") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::watchdog);
  auto [dog] = computer.start();
  dog.start(nanoseconds(1));
  CHECK_EQ(board.dog.left(), 1u); // never shorter than asked
  dog.start(milliseconds(16'777));
  // 4296 s in microseconds, cut to 32 bits, would be a second.
  for (const duration wrong :
       {duration{}, milliseconds(-1), seconds(17), seconds(4'296), duration{INT64_MAX}}) {
    const auto [died, said] = vtr::testing::panics_with([&] { dog.start(wrong); });
    CHECK(died);
    CHECK(said.find("up to 16.7 seconds") != std::string::npos);
  }
}

TEST_CASE("pico watchdog: the computer's end stops it") {
  sim_pico board;
  {
    pico::basic_computer computer(board.chip(), pico::watchdog);
    auto [dog] = computer.start();
    dog.start(seconds(8));
    CHECK(board.dog.enabled());
  }
  CHECK(!board.dog.enabled());
}
