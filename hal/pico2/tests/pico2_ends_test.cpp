// How a program on the simulated Pico 2 ends, and what its pins do then: each has the level of the
// list. And what stops its time, and what an earlier program left running.
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/panic_lamp.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/ti/tmp117.hpp>
#include <vtr/time/time.hpp>

namespace pico = vtr::pico2;
namespace pwm = vtr::pwm;
namespace rp = vtr::rp2350;
using pico::testing::sim_pico;
using ext = rp::testing::gpio_model::ext;
using namespace vtr::time;

namespace {

vtr::task<pwm::result<pwm::waveform>> set(pwm::channel auto& to, pwm::waveform wave) {
  co_return co_await to.apply(wave);
}
vtr::task<void> pause(auto& time, duration length) { co_await time.sleep_for(length); }

// Two outputs and two fans, all of them the other way than the list says.
constexpr pico::parts four(pico::output<17, pico::high>, pico::output<18>, pico::pwm<4>,
                           pico::pwm<6, pico::inverted>);
void turn_all_over(auto& computer) {
  computer[pico::output<17, pico::high>].write(false);
  computer[pico::output<18>].write(true);
  (void)computer.run(set(computer[pico::pwm<4>], pwm::duty(1'000, 0.9)));
  (void)computer.run(set(computer[pico::pwm<6, pico::inverted>], pwm::duty(25'000, 0.1)));
}
bool all_over(const sim_pico& board) {
  return !board.pins.level[17] && board.pins.level[18] && board.high_share(4) > 0.8 &&
         board.high_share(6) > 0.8;
}
bool at_rest(const sim_pico& board) {
  return board.pins.level[17] && board.pins.driven(17) && !board.pins.level[18] &&
         board.pins.driven(18) && board.high_share(4) == 0 && board.pins.driven(4) &&
         board.high_share(6) == 0 && board.pins.driven(6);
}

} // namespace

TEST_CASE("pico ends: after a panic each pin has the level of the list") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static sim_pico board;
        static pico::basic_computer computer(board.chip(), four);
        (void)computer.start();
        turn_all_over(computer);
        if (!all_over(board))
          return false;
        board.at(board.now() + microseconds(20), [] { std::_Exit(at_rest(board) ? 0 : 1); });
        pico::show_panic(board.chip());
        return false;
      },
      20));
}

TEST_CASE("pico ends: after the end of the computer each pin has the level of the list") {
  sim_pico board;
  {
    pico::basic_computer computer(board.chip(), four);
    (void)computer.start();
    turn_all_over(computer);
    CHECK(all_over(board));
  }
  CHECK(at_rest(board));
  CHECK_EQ(board.in_reset + board.unknown, 0u);
}

TEST_CASE("pico ends: a debugger that holds the other core stops neither timer nor watchdog") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::watchdog);
  auto [dog] = computer.start();
  CHECK_EQ(board.timer.s.peek(rp::timer_regs::dbgpause::offset), 0u);
  CHECK_EQ(board.dog.registers.peek(0) & 1u << 26, 0u);             // PAUSE_DBG1
  CHECK(static_cast<bool>(board.dog.registers.peek(0) & 1u << 25)); // a stop of this core does
  (void)dog;
}

TEST_CASE("pico ends: an I2C transaction ends also when the timer stands still") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static sim_pico board;
        pico::basic_computer computer(board.chip(), pico::i2c<2, 3>);
        auto [bus] = computer.start();
        auto chip = bus.chip(0x48);
        board.i2c[1].model.scl_stuck = true;
        board.pins.drive(3, ext::low);
        board.ticks.timer0.dead = true;
        board.access_ns = 100; // a slow program, so that the test is a quick one
        board.at(board.now() + milliseconds(500), [] { std::_Exit(1); });
        const auto read = [](auto& from) -> vtr::task<bool> {
          const auto got = co_await vtr::i2c::read_register<2>(from, 0x00);
          co_return got.has_value();
        };
        return !computer.run(read(chip));
      },
      60));
}

TEST_CASE("pico ends: a start that is tried again sends the last words first") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::text<0>, pico::watchdog);
  board.ticks.watchdog.dead = true;
  try {
    (void)computer.start();
    CHECK(false);
  } catch (const vtr::io_failure&) {
    pico::say("it did not start: once more");
  }
  board.ticks.watchdog.dead = false;
  (void)computer.start();
  pico::say("up");
  computer.run(pause(computer.time(), milliseconds(5)));
  CHECK_EQ(board.heard(0), std::string("it did not start: once more\r\nup\r\n"));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico ends: time() before the start panics with the sentence that run() has") {
  const auto [died, said] = vtr::testing::panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::led);
    (void)computer.time();
  });
  CHECK(died);
  CHECK(said.find("time() before start()") != std::string::npos);
}
