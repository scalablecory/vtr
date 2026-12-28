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
#include <vtr/rp2350/earlier_program.hpp>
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

// As the start-up of an image does it (platforms/rp2350-pico2/src/board.cpp).
static void end_earlier(sim_pico& board, rp::pin_levels list = {}) {
  const auto chip = board.chip();
  rp::end_earlier_program<sim_pico::registers>(
      {.resets = chip.at(rp::base::resets),
       .psm = chip.at(rp::base::psm),
       .watchdog = chip.at(rp::base::watchdog),
       .powman = chip.at(rp::base::powman),
       .clocks = chip.at(rp::base::clocks),
       .pins = {chip.at(rp::base::io_bank0), chip.at(rp::base::pads_bank0),
                chip.at(rp::base::sio)}},
      list);
}

TEST_CASE("pico ends: what an earlier program left running ends when a debugger starts a new one") {
  using rp::block_reset;
  sim_pico board;
  const auto chip = board.chip();
  // The earlier program, whose end nobody ran: a debugger reset its processor alone.
  pico::basic_computer earlier(chip, pico::pwm<16>, pico::output<12, pico::high>, pico::watchdog);
  (void)earlier.start();
  (void)earlier.run(set(earlier[pico::pwm<16>], pwm::duty(1'000, 0.5)));
  earlier[pico::watchdog].start(seconds(8));
  board.dog.core1_runs = true;
  rp::gpio<sim_pico::registers> pins(
      {chip.at(rp::base::io_bank0), chip.at(rp::base::pads_bank0), chip.at(rp::base::sio)});
  (void)pins.input(10);
  chip.at(rp::base::io_bank0)
      .write<std::uint32_t>(rp::gpio_regs::proc0_inte0 + 4, 1u << 8); // GPIO 10 is low
  rp::resets<sim_pico::registers> held(chip.at(rp::base::resets));
  (void)held.release(rp::reset_bit(block_reset::dma));

  end_earlier(board);
  CHECK(!board.dog.core1_runs);
  CHECK_EQ(board.dog.psm.peek(rp::psm_regs::frce_off::offset), 0u); // it waits, and is not off
  CHECK(!board.dog.enabled());
  CHECK(held.in_reset(block_reset::dma) && held.in_reset(block_reset::pwm));
  CHECK(held.in_reset(block_reset::timer1) && held.in_reset(block_reset::usbctrl));
  for (const block_reset used : {block_reset::io_qspi, block_reset::pads_qspi, block_reset::pll_sys,
                                 block_reset::pll_usb, block_reset::syscfg, block_reset::jtag})
    CHECK_EQ(rp::blocks_to_hold & rp::reset_bit(used), 0u);
  CHECK(!board.pins.driven(16) && !board.pins.driven(12));
  CHECK_EQ(board.pins.sio.peek(rp::gpio_regs::sio_oe), 0u);

  pico::basic_computer computer(chip, pico::input<4>);
  (void)computer.start();
  board.sleeps = 0;
  computer.run(pause(computer.time(), seconds(10)));
  CHECK(board.sleeps <= 2); // what was pending before may end one
  CHECK(!board.dog.ended);
}

// The watchdog resets the pads and their functions at once, and a pad keeps what it had.
TEST_CASE("pico ends: a pin that a reset has frozen is let go") {
  sim_pico board;
  const auto chip = board.chip();
  rp::gpio<sim_pico::registers> pins(
      {chip.at(rp::base::io_bank0), chip.at(rp::base::pads_bank0), chip.at(rp::base::sio)});
  pico::basic_computer earlier(chip, pico::output<12, pico::high>);
  (void)earlier.start();
  (void)pins.output(40, true); // of the chip's larger package
  rp::resets<sim_pico::registers> blocks(chip.at(rp::base::resets));
  blocks.hold(rp::reset_bit(rp::block_reset::io_bank0) |
              rp::reset_bit(rp::block_reset::pads_bank0));
  CHECK(board.pins.level[12] && board.pins.level[40]);
  end_earlier(board);
  CHECK(!board.pins.driven(12) && !board.pins.driven(40));
  CHECK(!board.pins.level[12] && !board.pins.level[40]); // pulled down
}

// A lamp that rests lit and a heater on PWM, over the watchdog's restart and the next start.
TEST_CASE("pico ends: after the watchdog's restart the start-up puts each pin at rest") {
  constexpr pico::parts list(pico::output<17, pico::high>, pico::pwm<4>, pico::watchdog);
  constexpr rp::pin_levels levels{1u << 17 | 1u << 4, 1u << 17};
  unsigned stood_high = 0, stood_low = 0;
  for (int instant = 0; instant < 20; ++instant) {
    sim_pico board;
    {
      pico::basic_computer hangs(board.chip(), list);
      auto [lamp, heater, dog] = hangs.start();
      lamp.write(false);
      (void)hangs.run(set(heater, pwm::duty(1'000, 0.3)));
      hangs.clock().wait_us(static_cast<std::uint32_t>(50 * instant)); // one period in all
      board.restart_by_watchdog();
      // Nobody decides: the lamp is dark, and the heater stands at what it had just then.
      CHECK(!board.pins.level[17] && board.pins.driven(17) && board.pins.driven(4));
      (board.pins.level[4] ? stood_high : stood_low) += 1;

      const unsigned lamp_moved = board.pins.transitions(17);
      end_earlier(board, levels);
      CHECK(board.pins.level[17] && board.pins.driven(17));
      CHECK(!board.pins.level[4] && board.pins.driven(4));
      CHECK_EQ(board.pins.transitions(17), lamp_moved + 1);
      const unsigned moved = board.pins.transitions(17) + board.pins.transitions(4);
      pico::basic_computer computer(board.chip(), list);
      auto [lit, cold, next] = computer.start();
      CHECK(next.started_the_board());
      CHECK(board.pins.level[17] && !board.pins.level[4]);
      CHECK_EQ(board.pins.transitions(17) + board.pins.transitions(4), moved); // not once between
    }
    CHECK_EQ(board.in_reset + board.unknown, 0u);
  }
  CHECK(stood_high >= 4 && stood_high <= 8); // about 0.3 of them
  CHECK_EQ(stood_high + stood_low, 20u);
}

TEST_CASE("pico ends: clocks that an earlier program switched off for the sleep run again") {
  for (const bool ended : {false, true}) {
    sim_pico board;
    // It let only the bus and the memory run while it slept (datasheet 6.5.2).
    auto tree = board.chip().at(rp::base::clocks);
    tree.write<std::uint32_t>(rp::clocks_regs::sleep_en0, 1u << 6);
    tree.write<std::uint32_t>(rp::clocks_regs::sleep_en1, 0x3ff << 4);
    if (ended)
      end_earlier(board);
    pico::basic_computer computer(board.chip(), pico::watchdog);
    auto [dog] = computer.start();
    CHECK(!dog.started_the_board());
    bool late = false;
    vtr::io::cancel_source stop;
    board.at(seconds(3), [&] {
      late = true;
      board.chip().at(rp::base::clocks).write<std::uint32_t>(rp::clocks_regs::sleep_en1, ~0u);
    });
    computer.run(pause(computer.time(), seconds(1)));
    CHECK_EQ(late, !ended);
  }
}

TEST_CASE("pico ends: no earlier program is begun by the next reset") {
  sim_pico board;
  board.chip().at(rp::base::watchdog).write<std::uint32_t>(rp::watchdog_regs::scratch4, 1);
  board.chip().at(rp::base::powman).write<std::uint32_t>(rp::watchdog_regs::powman_boot0, 1);
  end_earlier(board);
  CHECK_EQ(board.dog.registers.peek(rp::watchdog_regs::scratch4), 0u);
  CHECK_EQ(board.dog.powman.peek(rp::watchdog_regs::powman_boot0), 0u);
}

TEST_CASE("pico ends: a start finds its way from clocks that an earlier program stopped") {
  // It stopped the ring oscillator, which it did not use, and let the chip watch clk_sys. Then it
  // switched off the PLL that clk_sys ran from, and the chip moved clk_sys to the crystal.
  sim_pico board;
  {
    pico::basic_computer earlier(board.chip(), pico::led);
    (void)earlier.start();
  }
  board.chip().at(rp::base::rosc).write<std::uint32_t>(0, 0xd1efa4);
  board.chip()
      .at(rp::base::clocks)
      .write<std::uint32_t>(rp::clocks_regs::resus_ctrl, rp::clocks_regs::resus_enable | 0xff);
  board.chip().at(rp::base::pll_sys).write<std::uint32_t>(rp::pll_regs::pwr::offset, 0x2d);
  REQUIRE(board.clocks.rescued);
  CHECK_EQ(board.clocks.sys_hz(), 12'000'000u);
  board.clocks.glitch = {}; // the earlier program's

  end_earlier(board);
  pico::basic_computer computer(board.chip(), pico::led);
  (void)computer.start();
  CHECK_EQ(board.clocks.sys_hz(), std::uint64_t{pico::processor_hz});
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico ends: a ring oscillator that does not start is told as the clocks") {
  sim_pico board;
  {
    pico::basic_computer earlier(board.chip(), pico::led);
    (void)earlier.start();
  }
  board.chip().at(rp::base::rosc).write<std::uint32_t>(0, 0xd1efa4);
  board.clocks.rosc_never_stable = true;
  pico::basic_computer computer(board.chip(), pico::led);
  bool told = false;
  try {
    (void)computer.start();
  } catch (const vtr::io_failure& e) {
    told = e.is(pico::start_error::clocks);
  }
  CHECK(told);
}

TEST_CASE("pico ends: a second core that does not stop holds nobody up") {
  sim_pico board;
  const auto chip = board.chip();
  board.dog.core1_runs = board.dog.core1_stuck = true;
  end_earlier(board);
  pico::basic_computer computer(chip, pico::led);
  (void)computer.start();
  CHECK_EQ(board.faults(), 0u);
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
