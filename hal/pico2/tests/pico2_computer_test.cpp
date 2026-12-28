// pico::basic_computer on the simulated Pico 2: its start and each way in which it fails, what
// stops when, the sleep, and what a panic shows.
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/panic_lamp.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace pico = vtr::pico2;
namespace rp = vtr::rp2350;
using pico::testing::sim_pico;
using namespace vtr::time;

namespace {

vtr::task<void> blink(auto& time, auto& lamp, int times) {
  for (int n = 0; n < times; ++n) {
    lamp.toggle();
    co_await time.sleep_for(milliseconds(500));
  }
}
vtr::task<void> rest(auto& time, duration how_long) { co_await time.sleep_for(how_long); }

// What start() of a computer threw: its text, or "".
std::string refusal(auto& computer) {
  try {
    (void)computer.start();
  } catch (const vtr::io_failure& e) {
    return e.what();
  }
  return "";
}

// A part that writes down what is done to it, and does not start while `fails` names it.
std::vector<std::string> diary;
char fails = 0;
template <char Name>
struct noted_t : pico::wiring {
  template <class Chip>
  class part {
  public:
    explicit part(const Chip&) noexcept {}
    void first() noexcept { note("first"); }
    void start(auto&) {
      if (fails == Name)
        vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
      note("start");
    }
    static bool poll() noexcept { return false; }
    void stop() noexcept { note("stop"); }

  private:
    static void note(std::string_view what) { diary.push_back(std::string(what) + " " + Name); }
  };
};
template <char Name>
constexpr noted_t<Name> noted{};

} // namespace

TEST_CASE("pico computer: a lamp blinks at the times that the program says") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::led);
  auto [lamp] = computer.start();
  static_assert(vtr::gpio::toggle_output<std::remove_reference_t<decltype(lamp)>>);
  std::vector<std::int64_t> toggled;
  const std::int64_t begun = board.now().ns;
  for (int half = 0; half < 10; ++half)
    board.at(nanoseconds(begun + half * 500'000'000LL + 1'000'000),
             [&, half] { toggled.push_back(board.pins.level[pico::led_pin] == (half % 2 == 0)); });
  computer.run(blink(computer.time(), lamp, 10));
  CHECK_EQ(toggled, std::vector<std::int64_t>(10, 1));
  CHECK_EQ(board.pins.transitions(pico::led_pin), 10u);
  const std::int64_t took = board.now().ns - begun;
  CHECK(took >= 5'000'000'000);
  CHECK(took < 5'000'100'000);
  CHECK_EQ(board.faults(), 0u);
  // The processor was awake for the start and for some microseconds in each half second.
  CHECK_EQ(board.sleeps, 10u);
  CHECK(took - board.slept_ns < 100'000);
}

TEST_CASE("pico computer: the clocks run at 150 MHz from the crystal, the timer in microseconds") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::led);
  (void)computer.start();
  CHECK_EQ(board.clocks.sys_hz(), 150'000'000u);
  CHECK_EQ(board.clocks.ref_hz(), 12'000'000u);
  const instant before = computer.clock().now();
  const duration at = board.now();
  computer.clock().wait_us(1000);
  CHECK(computer.clock().now() - before >= microseconds(1000));
  CHECK(board.now() - at >= microseconds(999));
  CHECK(board.now() - at < microseconds(1005));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico computer: an output has its level before the clocks, and changes to it once") {
  sim_pico board;
  board.clocks.xin_hz = 0; // the start ends at the crystal
  pico::basic_computer computer(board.chip(), pico::output<17, pico::high>, pico::output<18>);
  CHECK(!refusal(computer).empty());
  CHECK(board.pins.level[17]);
  CHECK(board.pins.driven(17));
  CHECK_EQ(board.pins.transitions(17), 1u);
  CHECK(!board.pins.level[18]);
  CHECK(board.pins.driven(18));
  CHECK_EQ(board.pins.transitions(18), 0u);
}

TEST_CASE("pico computer: a start that fails says at what, and may be tried again") {
  struct trial {
    pico::start_error why;
    std::string_view says;
    void (*break_it)(sim_pico&);
    void (*mend)(sim_pico&);
  };
  const std::array trials{
      trial{pico::start_error::pins, "the pins did not come out of their reset",
            [](sim_pico& b) { b.stuck_in_reset = rp::reset_bit(rp::block_reset::pads_bank0); },
            [](sim_pico& b) { b.stuck_in_reset = 0; }},
      trial{pico::start_error::crystal, "the crystal does not start",
            [](sim_pico& b) { b.clocks.xin_hz = 0; },
            [](sim_pico& b) { b.clocks.xin_hz = 12'000'000; }},
      trial{pico::start_error::clocks, "the chip's clocks do not settle",
            [](sim_pico& b) { b.clocks.pll_never_locks = true; },
            [](sim_pico& b) { b.clocks.pll_never_locks = false; }},
      trial{pico::start_error::blocks, "a part of the chip did not come out of its reset",
            [](sim_pico& b) { b.stuck_in_reset = rp::reset_bit(rp::block_reset::timer0); },
            [](sim_pico& b) { b.stuck_in_reset = 0; }},
      trial{pico::start_error::timer, "the timer does not count",
            [](sim_pico& b) { b.ticks.timer0.dead = true; },
            [](sim_pico& b) { b.ticks.timer0.dead = false; }}};
  unsigned number = 2;
  for (const trial& t : trials) {
    sim_pico board;
    t.break_it(board);
    pico::basic_computer computer(board.chip(), pico::led);
    try {
      (void)computer.start();
      CHECK(false); // it started
    } catch (const vtr::io_failure& e) {
      CHECK(e.is(t.why));
      CHECK(std::string_view(e.what()).find(t.says) != std::string_view::npos);
    }
    CHECK_EQ(unsigned{pico::detail::blinks}, number++);
    t.mend(board);
    auto [lamp] = computer.start();
    CHECK_EQ(unsigned{pico::detail::blinks}, 0u);
    computer.run(blink(computer.time(), lamp, 2));
    CHECK_EQ(board.pins.transitions(pico::led_pin), 2u);
    CHECK_EQ(board.in_reset, 0u);
  }
}

TEST_CASE("pico computer: when a part does not start, all of the list are stopped") {
  diary.clear();
  sim_pico board;
  fails = 'b';
  {
    pico::basic_computer computer(board.chip(), noted<'a'>, noted<'b'>, noted<'c'>);
    CHECK(!refusal(computer).empty());
    CHECK_EQ(diary, (std::vector<std::string>{"first a", "first b", "first c", "start a", "stop a",
                                              "stop b", "stop c"}));
    CHECK_EQ(board.enabled(), 0u);
    diary.clear();
  }
  CHECK(diary.empty()); // the end stops nothing twice
  // The same computer may start later, and its end stops what then runs.
  {
    pico::basic_computer computer(board.chip(), noted<'a'>, noted<'b'>);
    CHECK(!refusal(computer).empty());
    fails = 0;
    diary.clear();
    (void)computer.start();
    CHECK_EQ(diary, (std::vector<std::string>{"first a", "first b", "start a", "start b"}));
    CHECK(board.enabled() != 0u);
    diary.clear();
  }
  CHECK_EQ(diary, (std::vector<std::string>{"stop a", "stop b"}));
  CHECK_EQ(board.enabled(), 0u);
}

TEST_CASE("pico computer: what an earlier program left in the timer is gone after the start") {
  sim_pico board;
  {
    pico::basic_computer earlier(board.chip(), pico::led);
    (void)earlier.start();
    earlier.run(rest(earlier.time(), seconds(100)));
    CHECK(earlier.clock().now() - instant{} > seconds(99));
  }
  pico::basic_computer computer(board.chip(), pico::led);
  (void)computer.start();
  CHECK(computer.clock().now() - instant{} < milliseconds(1));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico computer: a wait that is over before the sleep begins does not sleep on") {
  // The end of the wait is put at each tenth of a microsecond around the time that the call
  // itself takes to arm the alarm.
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::led);
  (void)computer.start();
  for (std::int64_t ns = -200; ns < 4000; ns += 100) {
    const instant until = computer.clock().now() + nanoseconds(ns);
    while (computer.clock().now() < until) {
      const duration before = board.now();
      computer.wait(until);
      CHECK(board.now() - before < microseconds(6));
    }
  }
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico computer: each wait sleeps, the longest for a thousand seconds") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::led);
  (void)computer.start();
  // Twice: what the first left pending would end the second at once.
  for (int n = 0; n < 2; ++n) {
    const duration before = board.now();
    computer.wait(computer.clock().now() + milliseconds(1));
    CHECK(board.now() - before >= microseconds(999));
    CHECK(board.now() - before < microseconds(1005));
  }
  const duration before = board.now();
  computer.wait(computer.clock().now() + seconds(3 * 3600)); // more than the alarm's 32 bits
  CHECK(board.now() - before >= seconds(999));
  CHECK(board.now() - before < seconds(1001));
  CHECK_EQ(board.sleeps, 3u);
}

TEST_CASE("pico computer: a sleep longer than the timer's alarm reaches ends on time") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::led);
  (void)computer.start();
  const duration before = board.now();
  computer.run(rest(computer.time(), seconds(3 * 3600)));
  CHECK(board.now() - before >= seconds(3 * 3600));
  CHECK(board.now() - before < seconds(3 * 3600) + microseconds(50));
  CHECK_EQ(board.sleeps, 11u); // of a thousand seconds each at most
}

TEST_CASE("pico computer: a sleep that nothing can end is said, not slept") {
  const auto [panicked, text] = vtr::testing::panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::led);
    (void)computer.start();
    computer.wait(instant::max());
  });
  CHECK(panicked);
  CHECK(text.find("sleeps for ever") != std::string::npos);
}

TEST_CASE("pico computer: a part by its name stands beside its pin") {
  constexpr auto fan = pico::output<17>;
  constexpr auto heater = pico::output<18, pico::high>;
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::parts(fan, heater));
  (void)computer.start();
  computer[fan].write(true);
  computer[heater].write(false);
  CHECK(board.pins.level[17]);
  CHECK(!board.pins.level[18]);
  CHECK(computer[fan].read());
}

TEST_CASE("pico computer: what comes before the start, or twice, panics with its name") {
  using vtr::testing::panics_with;
  const auto [part, part_text] = panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::led);
    computer[pico::led].toggle();
  });
  CHECK(part);
  CHECK(part_text.find("a part before start()") != std::string::npos);
  const auto [run, run_text] = panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::led);
    computer.run([]() -> vtr::task<void> { co_return; }());
  });
  CHECK(run);
  CHECK(run_text.find("run() before start()") != std::string::npos);
  const auto [time, time_text] = panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::led);
    computer.run(rest(computer.time(), seconds(1)));
  });
  CHECK(time);
  CHECK(time_text.find("time() before start()") != std::string::npos);
  const auto [clock, clock_text] = panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::led);
    computer.clock().wait_us(1);
  });
  CHECK(clock);
  CHECK(clock_text.find("clock() before start()") != std::string::npos);
  const auto [twice, twice_text] = panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::led);
    (void)computer.start();
    (void)computer.start();
  });
  CHECK(twice);
  CHECK(twice_text.find("has started") != std::string::npos);
}

TEST_CASE("pico computer: a pin, a block or a PWM output that is taken twice is seen") {
  CHECK(pico::detail::apart(pico::pin_bit<2>(), pico::pin_bit<3>(), pico::pin_bit<29>()));
  CHECK(!pico::detail::apart(pico::pin_bit<2>(), pico::pin_bit<3>(), pico::pin_bit<2>()));
  CHECK(pico::detail::apart());
}

TEST_CASE("pico panic lamp: a failed start blinks its number, another panic goes on and on") {
  const auto round = [](std::uint8_t blinks) {
    std::string seen;
    pico::blink_round(blinks, [&](bool on) { seen += on ? '#' : '_'; }, [&] { seen += '.'; });
    return seen;
  };
  CHECK_EQ(round(0), std::string("#._."));
  CHECK_EQ(round(3), std::string("#._.#._.#._.") + "........");
}

TEST_CASE("pico panic lamp: it touches no pin that is still in its reset") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static sim_pico board;
        board.stuck_in_reset = rp::reset_bit(rp::block_reset::pads_bank0);
        board.at(milliseconds(50), [] { std::_Exit(board.in_reset == 0 ? 0 : 1); });
        pico::show_panic(board.chip());
        return false;
      },
      20));
}

TEST_CASE("pico panic lamp: it works in a chip that was never started, and moves no other pin") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static sim_pico board;
        // The lamp is written to 40 times in some microseconds of the simulated time.
        board.at(microseconds(1), [] {
          const auto& pins = board.pins;
          const bool good = pins.transitions(pico::led_pin) >= 4 &&
                            pins.changes.size() == pins.transitions(pico::led_pin) &&
                            board.faults() == 0;
          std::_Exit(good ? 0 : 1);
        });
        pico::show_panic(board.chip());
        return false;
      },
      20));
}
