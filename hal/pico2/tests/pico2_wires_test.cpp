// The parts that have a wire to somebody else, on the simulated Pico 2: input, i2c and text.
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/gpio/button.hpp>
#include <vtr/gpio/testing/contract.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>
#include <vtr/ti/tmp117_thermometer.hpp>

namespace pico = vtr::pico2;
namespace gpio = vtr::gpio;
namespace rp = vtr::rp2350;
using pico::testing::sim_pico;
using ext = rp::testing::gpio_model::ext;
using namespace vtr::time;

namespace {

// The events for which a pin interrupts.
std::uint32_t enabled(const sim_pico& board, unsigned pin) {
  return static_cast<std::uint32_t>(
             board.pins.io.peek(rp::gpio_regs::proc0_inte0 + 4 * (pin / 8)) >> (4 * (pin % 8))) &
         0xfu;
}

// gpio/testing/contract.hpp's fixture.
template <auto Out, auto In, unsigned OutPin, unsigned InPin>
struct wired {
  sim_pico board;
  using computer_type =
      pico::basic_computer<sim_pico::chip_type, std::remove_const_t<decltype(Out)>,
                           std::remove_const_t<decltype(In)>>;
  computer_type computer{board.chip(), Out, In};
  wired() {
    board.pins.drive(InPin, ext::low);
    (void)computer.start();
  }
  using output_type = std::remove_reference_t<decltype(computer[Out])>;
  using input_type = std::remove_reference_t<decltype(computer[In])>;
  output_type& output() { return computer[Out]; }
  input_type& input() { return computer[In]; }
  bool output_line() { return board.pins.level[OutPin]; }
  void drive_input(bool level) { board.pins.drive(InPin, level ? ext::high : ext::low); }
  bool level_interrupt() { return (enabled(board, InPin) & 3u) != 0; }
  bool run(vtr::task<void> work) {
    computer.run(std::move(work));
    return true;
  }
};
template <class F>
void contract() {
  for (const char* const name : gpio::testing::case_names) {
    F fixture;
    const auto report = gpio::testing::run_case(fixture, name);
    if (!report.ok())
      std::fprintf(stderr, "  %s, line %d: %s\n", report.suite_case, report.line, report.expr);
    CHECK(report.ok());
    CHECK_EQ(fixture.board.faults(), 0u);
  }
}

vtr::task<gpio::result<gpio::edge_event>> next_edge(auto& pin) {
  co_return co_await pin.wait_edge();
}
vtr::task<gpio::result<void>> until(auto& pin, bool level) {
  co_return co_await pin.wait_level(level);
}
vtr::task<void> rest(auto& time, duration how_long) { co_await time.sleep_for(how_long); }

vtr::task<vtr::i2c::result<std::uint16_t>> read_word(auto& chip, std::uint8_t reg) {
  const auto bytes = co_await vtr::i2c::read_register<2>(chip, reg);
  if (!bytes)
    co_return std::unexpected(bytes.error());
  co_return static_cast<std::uint16_t>(std::to_integer<unsigned>((*bytes)[0]) << 8 |
                                       std::to_integer<unsigned>((*bytes)[1]));
}

// Runs `times` reads of the TMP117's identity, and says how long the board took for one.
template <auto Bus>
duration read_identity(unsigned sda, unsigned scl) {
  sim_pico board;
  vtr::ti::testing::tmp117_model part(board.chips_time);
  board.connect(sda, scl, 0x48, part);
  pico::basic_computer computer(board.chip(), Bus);
  auto [bus] = computer.start();
  auto chip = bus.chip(0x48);
  const duration before = board.now();
  const auto id = computer.run(read_word(chip, 0x0f));
  const duration took = board.now() - before;
  REQUIRE(id.has_value());
  CHECK_EQ(*id, 0x0117u);
  CHECK_EQ(board.faults(), 0u);
  return took;
}

} // namespace

// --- input -----------------------------------------------------------------------------------

TEST_CASE("pico input: passes the GPIO contract, at both ends of a register of eight pins") {
  using pico::input;
  using pico::output;
  contract<wired<output<17>, input<8, pico::pull::down>, 17, 8>>();
  contract<wired<output<17>, input<7, pico::pull::none>, 17, 7>>();
  contract<wired<output<0>, input<29>, 0, 29>>();
}

TEST_CASE("pico input: a pin that nothing drives is pulled up, or as it is told") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::input<4>, pico::input<5, pico::pull::down>);
  auto [up, down] = computer.start();
  static_assert(gpio::edge_input<std::remove_reference_t<decltype(up)>>);
  static_assert(gpio::level_input<std::remove_reference_t<decltype(up)>>);
  CHECK(up.read());
  CHECK(!down.read());
  CHECK(!board.pins.driven(4));
}

TEST_CASE("pico input: a press ends the sleep, and is seen within some microseconds") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::input<4>);
  auto [pin] = computer.start();
  REQUIRE(pin.arm(gpio::edge::falling));
  const duration pressed = board.now() + seconds(3);
  board.at(pressed, [&] { board.pins.drive(4, ext::low); });
  const auto seen = computer.run(next_edge(pin));
  REQUIRE(seen.has_value());
  CHECK(seen->seen == gpio::edge::falling);
  CHECK(board.now() >= pressed);
  CHECK(board.now() - pressed < microseconds(5));
  CHECK_EQ(board.sleeps, 1u);
}

TEST_CASE("pico input: a press while the program computes is not lost") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::input<4>, pico::input<5>);
  auto [pin, other] = computer.start();
  REQUIRE(pin.arm(gpio::edge::both));
  REQUIRE(other.arm(gpio::edge::both));
  const duration from = board.now();
  board.at(from + microseconds(100), [&] { board.pins.drive(4, ext::low); });
  board.at(from + microseconds(200), [&] { board.pins.drive(4, ext::high); });
  board.at(from + seconds(1), [&] { board.pins.drive(5, ext::low); });
  computer.clock().wait_us(1000); // the core is held
  const auto seen = computer.run(next_edge(pin));
  REQUIRE(seen.has_value());
  CHECK(seen->seen == gpio::edge::both);
  CHECK(board.now() - from < microseconds(1100));
  // The pin beside it, in the same register, has its own edge and only that.
  const auto then = computer.run(next_edge(other));
  REQUIRE(then.has_value());
  CHECK(then->seen == gpio::edge::falling);
  CHECK(board.now() - from >= seconds(1));
}

TEST_CASE("pico input: a button on it, pressed twice") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::input<4>);
  auto [pin] = computer.start();
  gpio::button button(pin, computer.time());
  for (int press = 0; press < 2; ++press) {
    const duration at = board.now() + milliseconds(500);
    board.at(at, [&] { board.pins.drive(4, ext::low); });
    board.at(at + milliseconds(100), [&] { board.pins.drive(4, ext::high); });
    const bool came = computer.run([](auto& b) -> vtr::task<bool> {
      const auto down = co_await b.pressed();
      const auto up = co_await b.released();
      co_return down.has_value() && up.has_value();
    }(button));
    CHECK(came);
    CHECK(board.now() - at >= milliseconds(100));
    CHECK(board.now() - at < milliseconds(200));
  }
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico input: what an earlier program waited for does not wake this one") {
  sim_pico board;
  board.pins.io.poke(rp::gpio_regs::proc0_inte0, 0x000f'0000u | 0x0000'f000u); // GPIO 4 and 3
  pico::basic_computer computer(board.chip(), pico::input<4>);
  (void)computer.start();
  CHECK_EQ(enabled(board, 4), 0u);
  CHECK_EQ(enabled(board, 3), 0xfu); // not in the list, and not its business
}

TEST_CASE("pico input: at the end of the computer the pin interrupts no more") {
  sim_pico board;
  {
    pico::basic_computer computer(board.chip(), pico::input<4>);
    auto [pin] = computer.start();
    REQUIRE(pin.arm(gpio::edge::both));
    CHECK_EQ(enabled(board, 4), 0xcu);
  }
  CHECK_EQ(enabled(board, 4), 0u);
}

TEST_CASE("pico input: a wait for a level sleeps until it comes") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::input<22>);
  auto [pin] = computer.start();
  const duration at = board.now() + seconds(2);
  board.at(at, [&] { board.pins.drive(22, ext::low); });
  CHECK(computer.run(until(pin, true)).has_value());
  CHECK(board.now() < at); // it was there
  CHECK(computer.run(until(pin, false)).has_value());
  CHECK(board.now() >= at);
  CHECK(board.now() - at < microseconds(5));
  CHECK_EQ(board.sleeps, 1u);
}

// --- i2c -------------------------------------------------------------------------------------

TEST_CASE("pico i2c: a register on each block and at other pins, in the time that the bus takes") {
  // Five bytes of nine bits: 112.5 us at 400 kHz, and the driver's looks around it.
  for (const duration took :
       {read_identity<pico::i2c<2, 3>>(2, 3), read_identity<pico::i2c<4, 5>>(4, 5),
        read_identity<pico::i2c<26, 3>>(26, 3), read_identity<pico::i2c<16, 29>>(16, 29)}) {
    CHECK(took > microseconds(112));
    CHECK(took < microseconds(140));
  }
  const duration slow = read_identity<pico::i2c<2, 3, 100'000>>(2, 3);
  CHECK(slow > microseconds(450));
  CHECK(slow < microseconds(500));
}

TEST_CASE("pico i2c: a chip that is not there, or on other pins, does not answer") {
  sim_pico board;
  vtr::ti::testing::tmp117_model part(board.chips_time);
  board.connect(6, 7, 0x48, part); // the same block, but other pins
  pico::basic_computer computer(board.chip(), pico::i2c<2, 3>);
  auto [bus] = computer.start();
  auto chip = bus.chip(0x48);
  const duration before = board.now();
  const auto none = computer.run(read_word(chip, 0x0f));
  REQUIRE(!none.has_value());
  CHECK(none.error() == vtr::i2c::error::nack_address);
  CHECK(board.now() - before < microseconds(60));
}

TEST_CASE("pico i2c: two chips on one bus, read at the same time") {
  sim_pico board;
  vtr::ti::testing::tmp117_model near(board.chips_time), far(board.chips_time);
  near.celsius = 21;
  far.celsius = -5;
  board.connect(2, 3, 0x48, near);
  board.connect(2, 3, 0x49, far);
  pico::basic_computer computer(board.chip(), pico::i2c<2, 3>);
  auto [bus] = computer.start();
  using vtr::ti::tmp117::thermometer;
  thermometer inside(bus.chip(0x48), computer.time()), outside(bus.chip(0x49), computer.time());
  const auto both = [](auto& time, auto& one, auto& two) -> vtr::task<bool> {
    (void)co_await vtr::when_all(one.latest({.cycle = 2}), two.latest({.cycle = 2}));
    co_await time.sleep_for(seconds(1));
    const auto [first, second] =
        co_await vtr::when_all(one.latest({.cycle = 2}), two.latest({.cycle = 2}));
    co_return first.has_value() && second.has_value() && first->celsius() == 21 &&
        second->celsius() == -5;
  };
  CHECK(computer.run(both(computer.time(), inside, outside)));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico i2c: a clock held low ends in a timeout, and the bus works when it is let go") {
  sim_pico board;
  vtr::ti::testing::tmp117_model part(board.chips_time);
  board.connect(2, 3, 0x48, part);
  pico::basic_computer computer(board.chip(), pico::i2c<2, 3>);
  auto [bus] = computer.start();
  auto chip = bus.chip(0x48);
  board.i2c[1].model.scl_stuck = true;
  board.pins.drive(3, ext::low);
  const duration before = board.now();
  const auto held = computer.run(read_word(chip, 0x0f));
  REQUIRE(!held.has_value());
  CHECK(held.error() == vtr::i2c::error::arbitration_lost);
  CHECK(board.now() - before < milliseconds(100)); // as i2c.hpp says: some tens
  board.i2c[1].model.scl_stuck = false;
  board.pins.drive(3, ext::none);
  const auto again = computer.run(read_word(chip, 0x0f));
  REQUIRE(again.has_value());
  CHECK_EQ(*again, 0x0117u);
}

TEST_CASE("pico i2c: an address that is taken, or that no chip can have, panics with that text") {
  const auto [twice, twice_text] = vtr::testing::panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::i2c<2, 3>);
    auto [bus] = computer.start();
    const auto one = bus.chip(0x48), two = bus.chip(0x48);
  });
  CHECK(twice);
  CHECK(twice_text.find("two chips at one I2C address") != std::string::npos);
  const auto [outside, outside_text] = vtr::testing::panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::i2c<2, 3>);
    auto [bus] = computer.start();
    (void)bus.chip(0x90); // as an address is written in some data sheets, with the read bit
  });
  CHECK(outside);
  CHECK(outside_text.find("between 0x08 and 0x77") != std::string::npos);
  const auto [failed, failed_text] = vtr::testing::panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::i2c<2, 3>);
    auto [bus] = computer.start();
    auto one = bus.chip(0x48);
    // The clock is held low, and the reset by which the driver answers that does not end.
    board.i2c[1].model.scl_stuck = true;
    board.pins.drive(3, ext::low);
    board.stuck_in_reset = rp::reset_bit(rp::block_reset::i2c1);
    (void)computer.run(read_word(one, 0x0f));
    (void)bus.chip(0x49);
  });
  CHECK(failed);
  CHECK(failed_text.find("failed in an earlier transaction") != std::string::npos);
}

// --- text ------------------------------------------------------------------------------------

TEST_CASE("pico text: a line is heard at the pin, whole and at its speed") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::text<0>);
  pico::say("too early"); // dropped
  (void)computer.start();
  const std::string line = "a line that is longer than the 32 characters that the chip keeps";
  const duration before = board.now();
  pico::say(line.c_str());
  const duration held = board.now() - before;
  computer.run(rest(computer.time(), milliseconds(10)));
  CHECK_EQ(board.heard(0), line + "\r\n");
  // It holds the core until the last 32 are in the chip.
  const auto rest_of = static_cast<std::int64_t>(line.size() + 2 - 32);
  CHECK(held >= microseconds(86 * rest_of));
  CHECK(held < microseconds(88 * (rest_of + 1)));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico text: a line of several pieces is one line, with an empty one among them") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::text<0>);
  pico::say("too ", "early"); // dropped
  (void)computer.start();
  const std::string room = "The room";
  pico::say(room, " has ", vtr::charconv::fixed(21.46, 1), "", " degrees, for ",
            vtr::charconv::digits(3), " days.");
  computer.run(rest(computer.time(), milliseconds(10)));
  CHECK_EQ(board.heard(0), "The room has 21.5 degrees, for 3 days.\r\n");
}

TEST_CASE("pico text: it goes out of each pin that a UART can send on") {
  const auto heard = [](auto text, unsigned pin) {
    sim_pico board;
    pico::basic_computer computer(board.chip(), text);
    (void)computer.start();
    pico::say("hello");
    computer.run(rest(computer.time(), milliseconds(1)));
    CHECK_EQ(board.heard(pin), std::string("hello\r\n"));
    CHECK_EQ(board.faults(), 0u);
  };
  [&]<unsigned... N>(std::integer_sequence<unsigned, N...>) {
    (heard(pico::text<2 * N>, 2 * N), ...);
  }(std::make_integer_sequence<unsigned, 15>{});
}

TEST_CASE("pico text: it starts first, and says why another part did not start") {
  sim_pico board;
  static int looked;
  looked = 0;
  // The I2C block hangs as soon as it is out of its reset.
  const auto hang = [&board](auto& self) -> void {
    if ((board.clocks.resets.peek(0) >> static_cast<unsigned>(rp::block_reset::i2c1) & 1u) == 0)
      board.i2c[1].model.hold_bus();
    else if (++looked < 100'000)
      board.at(board.now() + nanoseconds(100), [&self] { self(self); });
  };
  hang(hang);
  pico::basic_computer computer(board.chip(), pico::i2c<2, 3>, pico::text<0>);
  try {
    (void)computer.start();
    CHECK(false); // it started
  } catch (const vtr::io_failure& e) {
    CHECK(e.is(pico::i2c_error::silent));
    pico::say(e.what()); // what the panic does, when nobody catches it
  }
  CHECK_EQ(unsigned{pico::detail::blinks}, 7u);
  CHECK(pico::console != nullptr);
  pico::detail::pause{board.chip()}.wait_us(10'000);
  CHECK(board.heard(0).find("an I2C block does not answer") != std::string::npos);

  // Tried again, it is silent until it has started anew: its UART goes through a reset.
  board.stuck_in_reset = rp::reset_bit(rp::block_reset::uart0);
  try {
    (void)computer.start();
    CHECK(false);
  } catch (const vtr::io_failure& e) {
    CHECK(e.is(pico::start_error::blocks));
    pico::say(e.what());
  }
  CHECK_EQ(board.in_reset, 0u);
}

TEST_CASE("pico text: nobody is told after the end of the computer") {
  sim_pico board;
  {
    pico::basic_computer computer(board.chip(), pico::text<4>);
    (void)computer.start();
    CHECK(pico::console != nullptr);
  }
  CHECK(pico::console == nullptr);
  pico::say("nobody hears this");
  CHECK_EQ(board.faults(), 0u);
}

// --- the list --------------------------------------------------------------------------------

TEST_CASE("pico list: two buses on one block, and text beside them, are seen") {
  using pico::detail::apart;
  using one = decltype(pico::i2c<2, 3>);
  using same_block = decltype(pico::i2c<6, 7>);
  using other = decltype(pico::i2c<4, 5>);
  CHECK(!apart(one::blocks, same_block::blocks));
  CHECK(apart(one::blocks, other::blocks, decltype(pico::text<0>)::blocks));
  CHECK(!apart(one::pins, decltype(pico::text<2>)::pins));
  CHECK(!apart(one::pins, decltype(pico::input<3>)::pins));
}

TEST_CASE("pico list: a second text is seen, and an I2C rate that the chip cannot run at") {
  using here = decltype(pico::text<0>);
  using there = decltype(pico::text<4>);
  CHECK(!pico::detail::one_speaks<here, decltype(pico::input<9>), there>());
  CHECK(pico::detail::one_speaks<decltype(pico::input<9>), there>());
  CHECK(rp::i2c_timing_for(pico::processor_hz, 1'374).ok); // the numbers of i2c.hpp's refusals
  CHECK(!rp::i2c_timing_for(pico::processor_hz, 1'373).ok);
}
