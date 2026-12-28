// pi::serial_port on a simulated Pi: lines from the header with its interrupt and without, the
// pins, a loop that is busy, starts that fail, a second start, the shutdown, and a program without
// a pi::computer.
#include "bench.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vtr/coro/detached.hpp>
#include <vtr/raspberry_pi/computer.hpp>
#include <vtr/raspberry_pi/serial_port.hpp>
#include <vtr/testing/error_texts.hpp>

using namespace pi_tests;
namespace pi = vtr::raspberry_pi;
using bcm2835::gpio_function;
using time::milliseconds;
using time::seconds;

namespace {

using computer_type = sim_chip::computer_type;

struct desk {
  sim::world world{};
  sim_chip chip{world};
  computer_type computer{chip};
  pi::serial_port<computer_type> port;
  std::array<char, 40> room{};

  // The pins are as the firmware of a Pi 3 leaves them: the UART at the radio.
  explicit desk(std::uint32_t baud = 115'200) : port(computer, baud) {
    route(32, gpio_function::alt3);
    route(33, gpio_function::alt3);
  }
  ~desk() {
    port.shutdown();
    CHECK_EQ(chip.strange, 0u);
    CHECK_EQ(chip.serial.misuse, 0u);
    CHECK_EQ(chip.pins.pud_violations, 0u);
  }
  void route(std::uint32_t pin, gpio_function to) {
    bcm2835::gpio_bank<sim_chip::registers> pins(chip.board().at(pi::block::pins));
    (void)pins.select(gpio::dynamic_index{pin}, to);
  }
  // The next line, or "(none)" after a second without one.
  task<std::string> line() {
    io::cancel_source stop;
    world.after(seconds(1), [&stop] { stop.request_cancel(); });
    const auto got = co_await port.read_line(room, stop.token());
    std::string out = got ? std::string(*got) : "(none)";
    co_await computer.time().sleep_for(seconds(1)); // the call above is over
    co_return out;
  }
};

task<void> two_lines(desk& on) {
  co_await on.computer.time().sleep_for(milliseconds(150)); // the wire is silent
  on.chip.serial_sends("12.5 kg\r\n13.0 kg\r\n");
  std::string got = co_await on.line();
  CHECK_EQ(got, "12.5 kg");
  got = co_await on.line();
  CHECK_EQ(got, "13.0 kg");
}

} // namespace

TEST_CASE("pi serial port: it takes the header's pins, and gives the lines by its interrupt") {
  desk one;
  one.port.start();
  CHECK(one.chip.serial_is_wired());
  CHECK(one.chip.pins.function(32) == gpio_function::input);
  CHECK_EQ(one.chip.pins.pull[15], bcm2835::gpio_regs::pud_up);
  one.computer.run(two_lines(one));
  CHECK(one.chip.interrupts(pi::serial_interrupt) >= 2);
  CHECK_EQ(one.port.stats().lines, 2u);
  CHECK_EQ(one.port.stats().dropped(), 0u);
}

TEST_CASE("pi serial port: without its interrupt a line comes at the next look") {
  desk one;
  one.chip.break_line(pi::serial_interrupt);
  one.port.start();
  one.computer.run([](desk& on) -> task<void> {
    co_await on.computer.time().sleep_for(milliseconds(150));
    const time::instant sent = on.world.now();
    on.chip.serial_sends("12.5 kg\r\n");
    const std::string got = co_await on.line();
    CHECK_EQ(got, "12.5 kg");
    // line() waits a second more; the characters take 0.8 ms.
    CHECK((on.world.now() - sent).ns <= (seconds(1) + pi::look_period + milliseconds(1)).ns);
  }(one));
  CHECK_EQ(one.chip.interrupts(pi::serial_interrupt), 0u);
}

TEST_CASE("pi serial port: at a slow rate a line without the interrupt lies in several looks") {
  desk one(300); // ten characters take a third of a second
  one.chip.break_line(pi::serial_interrupt);
  one.port.start();
  one.computer.run([](desk& on) -> task<void> {
    co_await on.computer.time().sleep_for(milliseconds(200));
    on.chip.serial_sends("12.5 kg\r\n13.0 kg\r\n");
    std::string got = co_await on.line();
    CHECK_EQ(got, "12.5 kg");
    got = co_await on.line();
    CHECK_EQ(got, "13.0 kg");
    CHECK_EQ(on.port.stats().dropped(), 0u);
  }(one));
}

TEST_CASE("pi serial port: a line that is cut by the start, the cable or the UART is never one") {
  for (const std::uint32_t baud : {300u, 1'200u, 9'600u}) {
    desk one(baud); // started behind the 1 of 12.50
    one.port.start();
    one.computer.run([](desk& on) -> task<void> {
      on.chip.serial_sends("2.50 kg\r\n12.75 kg\r\n");
      const std::string got = co_await on.line();
      CHECK_EQ(got, "12.75 kg");
    }(one));
  }
  desk late(9'600);
  late.port.start();
  late.computer.run([](desk& on) -> task<void> {
    co_await on.computer.time().sleep_for(seconds(60));
    on.chip.serial_sends("12.75 kg\r\n1");
    std::string got = co_await on.line();
    CHECK_EQ(got, "12.75 kg");
    on.chip.serial_sends("7.25 kg\r\n27.50 kg\r\n"); // it was out after the 1, for two seconds
    got = co_await on.line();
    CHECK_EQ(got, "27.50 kg");
  }(late));
  desk full(9'600); // the UART overflows while the port is stopped
  full.port.start();
  full.port.shutdown();
  for (const char c : std::string_view("10.00 kg\r\n11.00 kg\r\n12.00 kg\r\n13.00 kg\r\n2"))
    full.chip.serial.receive(static_cast<std::uint8_t>(c));
  full.port.start();
  full.computer.run([](desk& on) -> task<void> {
    co_await on.computer.time().sleep_for(seconds(1));
    on.chip.serial_sends("4.50 kg\r\n25.00 kg\r\n");
    const std::string got = co_await on.line();
    CHECK_EQ(got, "25.00 kg");
    CHECK_EQ(on.port.stats().lost, 1u);
  }(full));
}

TEST_CASE("pi serial port: a damaged character, and one that a busy loop lost, cost their lines") {
  desk one;
  one.port.start();
  one.computer.run([](desk& on) -> task<void> {
    co_await on.computer.time().sleep_for(milliseconds(150));
    on.chip.serial_sends("1", arm::pl011::dr_fe);
    on.chip.serial_sends("x2.5 kg\r\n13.0 kg\r\n");
    std::string got = co_await on.line();
    CHECK_EQ(got, "13.0 kg");
    CHECK_EQ(on.port.stats().damaged, 1u);
    for (const char c : std::string_view("14.0 kg\r\n14.5 kg\r\n15.0 kg\r\n15.5 kg\r\n16"))
      on.chip.serial.receive(static_cast<std::uint8_t>(c)); // the loop did not come round
    on.chip.serial_sends(".0 kg\r\n16.5 kg\r\n");
    got = co_await on.line();
    CHECK_EQ(got, "16.5 kg");
    CHECK_EQ(on.port.stats().lost, 1u);
  }(one));
}

TEST_CASE("pi serial port: the rest of a line that began before the start is never a line") {
  for (const int later : {0, 1, 100}) { // seconds after the start
    desk one;
    one.chip.serial.receive('1'); // the UART holds one character while its FIFOs are off
    one.port.start();
    one.computer.run([](desk& on, int wait) -> task<void> {
      co_await on.computer.time().sleep_for(seconds(wait));
      on.chip.serial_sends("2.50 kg\r\n12.75 kg\r\n");
      const std::string got = co_await on.line();
      CHECK_EQ(got, "12.75 kg");
      CHECK_EQ(on.port.stats().dropped(), 1u);
    }(one, later));
  }
}

TEST_CASE("pi serial port: a start that cannot be says why, and the next one runs") {
  desk one;
  pi::serial_port<computer_type> fast(one.computer, 9'000'000);
  auto end = end_of([&] { fast.start(); });
  CHECK(end.kind == thrown::invalid_argument);
  CHECK_EQ(end.words, describe(pi::serial_error::baud_rate));
  one.chip.firmware.clocks[bcm2835::clock_id::uart].rate = 0;
  end = end_of([&] { one.port.start(); });
  CHECK_EQ(end.words, describe(pi::serial_error::baud_rate));
  one.chip.firmware.clocks[bcm2835::clock_id::uart].rate = 48'000'000;
  one.chip.mailbox.stopped = true;
  end = end_of([&] { one.port.start(); });
  CHECK(end.code == errc::timed_out);
  one.chip.mailbox.go_on();
  one.chip.unbound = pi::serial_interrupt;
  end = end_of([&] { one.port.start(); });
  CHECK_EQ(end.words, describe(pi::start_up_error::no_interrupt));
  CHECK_EQ(one.chip.serial.reg(arm::pl011::imsc::offset), 0u); // it does not listen
  one.chip.unbound = {0xff, 0};
  one.port.start();
  one.computer.run(two_lines(one));
}

TEST_CASE("pi serial port: a shutdown ends the wait with closed, and a second start goes on") {
  desk one;
  one.port.start();
  one.computer.run([](desk& on) -> task<void> {
    co_await on.computer.time().sleep_for(milliseconds(150));
    on.world.after(milliseconds(5), [&on] { on.port.shutdown(); });
    errc why{};
    try {
      (void)co_await on.port.read_line(on.room);
    } catch (const state_conflict& e) {
      why = e.code();
    }
    CHECK(why == errc::closed);
    on.port.start();
    co_await two_lines(on);
    on.chip.serial_sends("1");
    co_await on.computer.time().sleep_for(milliseconds(10));
    on.port.start(); // one that runs begins anew, and knows nothing of the 1
    on.chip.serial_sends("2.5 kg\r\n13.5 kg\r\n");
    const std::string got = co_await on.line();
    CHECK_EQ(got, "13.5 kg");
  }(one));
  one.port.shutdown();
  pi::serial_port other(one.computer, 9'600); // its place in the loop is free again
  other.start();
}

TEST_CASE("pi serial port: it asks the loop for a look, and for none when it is off") {
  desk one;
  CHECK(one.port.next_deadline() == time::instant::max());
  one.port.start();
  one.computer.run([](desk& on) -> task<void> {
    co_await on.computer.time().sleep_for(seconds(1));
    // An interrupt that never comes costs no more than that.
    CHECK_EQ((on.port.next_deadline() - on.world.now()).ns, pi::look_period.ns);
    on.chip.serial_sends("1");
    co_await on.computer.time().sleep_for(milliseconds(60));
    CHECK((on.port.next_deadline() - on.world.now()).ns <=
          milliseconds(41).ns); // a line has stopped
    on.port.shutdown();
    CHECK(on.port.next_deadline() == time::instant::max());
  }(one));
}

TEST_CASE("pi serial port: a program with a board and a loop of its own has it too") {
  sim::world world;
  sim_chip chip(world);
  exec::executor time{time::clock_ref(world)};
  board_type board(pi::pi3, time, chip.board());
  interrupt_source interrupts(time);
  chip.bind(pi::serial_interrupt, interrupts, 0);
  pi::serial_port port(board, 115'200);
  exec::on_line line(interrupts, 0, port);
  port.start();
  world.after(milliseconds(150), [&] { chip.serial_sends("12.5 kg\r\n"); });
  std::string got;
  exec::run(
      time,
      [](auto& from, std::string& out) -> task<void> {
        std::array<char, 40> room;
        out = co_await from.read_line(room);
      }(port, got),
      world, chip, interrupts, line);
  CHECK_EQ(got, "12.5 kg");
  CHECK(chip.interrupts(pi::serial_interrupt) >= 1);
}

TEST_CASE("pi serial port: it writes at the baud rate, and the loop goes on meanwhile") {
  desk one(9'600);
  one.port.start();
  one.computer.run([](desk& on) -> task<void> {
    const std::string label(100, 'x');
    unsigned ticks = 0;
    bool done = false;
    on.computer.time().spawn([](desk& at, unsigned& count, const bool& end) -> task<void> {
      while (!end) {
        co_await at.computer.time().sleep_for(milliseconds(1));
        ++count;
      }
    }(on, ticks, done));
    const time::instant began = on.world.now();
    co_await on.port.write(label);
    const time::duration took = on.world.now() - began;
    done = true;
    CHECK(took.ns >= milliseconds(104).ns); // a hundred characters of ten bits
    CHECK(took.ns <= milliseconds(108).ns);
    CHECK(ticks > 80u);
    CHECK(on.chip.serial_heard == label);
    co_await on.computer.time().sleep_for(milliseconds(5)); // the other task ends
  }(one));
}

TEST_CASE("pi serial port: it asks a scale, and says when none answers") {
  desk one(9'600);
  one.port.start();
  one.computer.run([](desk& on) -> task<void> {
    on.chip.on_serial_line = [&on](std::string_view question) {
      if (question == "S")
        on.world.after(milliseconds(200), [&on] { on.chip.serial_sends("S S 12.50 kg\r\n"); });
    };
    const auto weight = co_await on.port.ask("S\r\n", on.room, seconds(2));
    CHECK(weight == "S S 12.50 kg");
    on.chip.on_serial_line = nullptr;
    const time::instant asked = on.world.now();
    const auto none = co_await on.port.ask("S\r\n", on.room, seconds(2));
    CHECK(!none);
    CHECK((on.world.now() - asked).ns >= seconds(2).ns);
    // The wire has to be quiet for a tenth of a second behind the first answer.
    CHECK((on.world.now() - asked).ns <= milliseconds(2'110).ns);
  }(one));
}

TEST_CASE("pi serial port: a write ends when the UART stands still, on a token, and when it is "
          "shut down") {
  desk one(9'600);
  one.port.start();
  one.computer.run([](desk& on) -> task<void> {
    const auto why = [](desk& at) -> task<errc> {
      try {
        co_await at.port.write("Parcel 17\r\n");
      } catch (const failure& failed) {
        co_return failed.code();
      }
      co_return errc{};
    };
    on.chip.serial_stands_still = true;
    CHECK(co_await why(on) == errc::timed_out);
    io::cancel_source stop;
    on.world.after(milliseconds(20), [&stop] { stop.request_cancel(); });
    CHECK(!co_await on.port.write("Parcel 17\r\n", stop.token()));
    on.world.after(milliseconds(20), [&on] { on.port.shutdown(); });
    CHECK(co_await why(on) == errc::closed);
    on.chip.serial_stands_still = false;
    on.port.start();
    CHECK(co_await why(on) == errc{});
  }(one));
}

TEST_CASE("pi serial port: its error has words") {
  CHECK_EQ(std::string_view(describe(pi::serial_error::baud_rate)),
           "the clock of the serial port cannot make that baud rate");
  CHECK(to_errc(pi::serial_error::baud_rate) == errc::unsupported);
}
