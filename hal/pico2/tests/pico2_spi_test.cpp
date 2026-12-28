// `spi` on the simulated Pico 2: what a chip hears and answers, at which pins and how fast.
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace pico = vtr::pico2;
namespace rp = vtr::rp2350;
namespace spi = vtr::spi;
using pico::testing::sim_pico;
using ext = rp::testing::gpio_model::ext;
using namespace vtr::time;

namespace {

// A chip that answers a command with its number and what follows it, and notes what it hears.
struct echo final : vtr::serial_bus::sim::spi_target {
  explicit echo(std::uint8_t first) : number(first) {}
  void select(const vtr::serial_bus::spi_config& how) noexcept override {
    ++selects;
    hz = how.max_hz;
    mode = static_cast<unsigned>(how.mode);
    heard.emplace_back();
  }
  std::uint8_t exchange(std::uint8_t mosi) noexcept override {
    heard.back().push_back(mosi);
    return heard.back().size() == 1 ? 0x55
                                    : static_cast<std::uint8_t>(number + heard.back().size() - 2);
  }
  void deselect() noexcept override { ++deselects; }

  std::uint8_t number;
  unsigned selects = 0, deselects = 0, mode = 9;
  std::uint32_t hz = 0;
  std::vector<std::vector<unsigned>> heard; // for each time that it was selected
};
using bytes = std::vector<unsigned>;

vtr::task<spi::result<unsigned>> ask(auto& chip, std::uint8_t command) {
  const auto got = co_await spi::command<3>(chip, command);
  if (!got)
    co_return std::unexpected(got.error());
  co_return std::to_integer<unsigned>((*got)[0]) << 16 | std::to_integer<unsigned>((*got)[1]) << 8 |
      std::to_integer<unsigned>((*got)[2]);
}
vtr::task<spi::result<void>> tell(auto& chip, std::uint8_t command,
                                  std::span<const std::byte> data) {
  co_return co_await spi::command(chip, command, data);
}

// Asks a chip at these pins at 1 MHz, and says how long the board took.
template <auto Bus>
duration ask_at(const pico::testing::spi_wires& at, auto select) {
  sim_pico board;
  echo part(0x20);
  board.connect({at.sck, at.mosi, at.miso, at.select, true}, part);
  pico::basic_computer computer(board.chip(), Bus);
  auto [bus] = computer.start();
  auto chip = bus.chip(select(), 1'000'000);
  const duration before = board.now();
  const auto got = computer.run(ask(chip, 0x9f));
  const duration took = board.now() - before;
  REQUIRE(got.has_value());
  CHECK_EQ(*got, 0x202122u);
  REQUIRE(part.heard.size() == 1u);
  CHECK(part.heard[0] == (bytes{0x9f, 0, 0, 0}));
  CHECK_EQ(part.hz, 1'000'000u);
  CHECK_EQ(part.deselects, 1u);
  CHECK_EQ(board.faults(), 0u);
  return took;
}

} // namespace

TEST_CASE("pico spi: a chip on each block and at other pins, in the time that the wire takes") {
  for (const duration took :
       {ask_at<pico::spi<18, 19, 16, 17>>({18, 19, 16, 17}, [] consteval { return 17u; }),
        ask_at<pico::spi<10, 11, 8, 22>>({10, 11, 8, 22}, [] consteval { return 22u; }),
        ask_at<pico::spi<2, 7, 20, 9>>({2, 7, 20, 9}, [] consteval { return 9u; }),
        ask_at<pico::spi<26, 15, 28, 0>>({26, 15, 28, 0}, [] consteval { return 0u; })}) {
    CHECK(took >= microseconds(32)); // four bytes at 1 MHz
    CHECK(took < microseconds(40));
  }
}

TEST_CASE("pico spi: two chips with their own rates and modes, asked at the same time") {
  sim_pico board;
  echo slow(0x10), fast(0x70);
  board.connect({18, 19, 16, 17, true}, slow);
  board.connect({18, 19, 16, 20, true}, fast);
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17, 20>);
  auto [bus] = computer.start();
  auto first = bus.chip(17, 100'000);
  auto second = bus.chip(20, 200'000'000, spi::mode::mode3);
  const auto both = [](auto& one, auto& two) -> vtr::task<bool> {
    const auto [a, b] = co_await vtr::when_all(ask(one, 1), ask(two, 2));
    co_return a.has_value() && b.has_value() && *a == 0x101112 && *b == 0x707172;
  };
  CHECK(computer.run(both(first, second)));
  CHECK_EQ(slow.hz, 100'000u);
  CHECK_EQ(slow.mode, 0u);
  CHECK_EQ(fast.hz, 75'000'000u); // as fast as the chip runs
  CHECK_EQ(fast.mode, 3u);
  CHECK_EQ(slow.selects, 1u);
  CHECK_EQ(fast.selects, 1u);
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico spi: a display that only listens, and a sensor that only tells") {
  sim_pico board;
  echo display(0), sensor(0x30);
  board.connect({18, 19, pico::no_pin, 17, true}, display);
  board.connect({10, pico::no_pin, 12, 13, true}, sensor);
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, pico::no_pin, 17>,
                                pico::spi<10, pico::no_pin, 12, 13>);
  auto [out, in] = computer.start();
  auto screen = out.chip(17, 10'000'000);
  auto probe = in.chip(13, 1'000'000);
  const std::array data{std::byte{1}, std::byte{2}, std::byte{0xff}};
  CHECK(computer.run(tell(screen, 0x2c, data)).has_value());
  CHECK(display.heard == (std::vector<bytes>{{0x2c, 1, 2, 0xff}}));
  const auto nothing = computer.run(ask(screen, 9));
  REQUIRE(nothing.has_value());
  CHECK_EQ(*nothing, 0u); // it said something, on no wire
  const auto told = computer.run(ask(probe, 9));
  REQUIRE(told.has_value());
  CHECK_EQ(*told, 0x303132u);
  CHECK(sensor.heard == (std::vector<bytes>{{0, 0, 0, 0}})); // no wire to it
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico spi: a chip that is not there reads as ones, which spi::silent sees") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17>);
  auto [bus] = computer.start();
  auto chip = bus.chip(17, 1'000'000);
  const auto quiet = [](auto& of) -> vtr::task<bool> {
    const auto got = co_await spi::command<3>(of, 0x9f);
    co_return got.has_value() && spi::silent(*got) && (*got)[0] == std::byte{0xff};
  };
  CHECK(computer.run(quiet(chip)));
  CHECK(board.pins.level[16]); // the pull-up
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico spi: a select is high from the start, and at the end of the computer") {
  sim_pico board;
  echo part(1);
  board.connect({18, 19, 16, 17, true}, part);
  {
    pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17, 20>);
    auto [bus] = computer.start();
    CHECK(board.pins.driven(17) && board.pins.level[17]);
    CHECK(board.pins.driven(20) && board.pins.level[20]);
    auto chip = bus.chip(17, 1'000'000);
    CHECK(computer.run(ask(chip, 1)).has_value());
    CHECK_EQ(board.pins.transitions(17), 3u); // up at the start, and once down and up
    CHECK_EQ(board.pins.transitions(20), 1u);
  }
  CHECK(board.pins.driven(17) && board.pins.level[17]);
  CHECK_EQ(part.selects, 1u);
  CHECK_EQ(part.deselects, 1u);
}

TEST_CASE("pico spi: before the start a chip is selected, unless a resistor holds its select up") {
  sim_pico board;
  echo bare(1), held(2);
  board.connect({18, 19, 16, 17}, bare);
  board.connect({18, 19, 16, 20, true}, held);
  CHECK_EQ(bare.selects, 1u); // the pad's pull-down
  CHECK_EQ(held.selects, 0u);
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17, 20>);
  auto [bus] = computer.start();
  CHECK_EQ(bare.deselects, 1u);
  CHECK(bare.heard == std::vector<bytes>{{}}); // and it heard nothing meanwhile
  auto chip = bus.chip(20, 1'000'000);
  CHECK(computer.run(ask(chip, 1)).has_value());
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico spi: a chip that the list does not name is selected all the time, and disturbs") {
  sim_pico board;
  echo named(1), forgotten(2);
  board.connect({18, 19, 16, 17}, named);
  board.connect({18, 19, 16, 20}, forgotten);
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17>);
  auto [bus] = computer.start();
  auto chip = bus.chip(17, 1'000'000);
  (void)computer.run(ask(chip, 1));
  CHECK_EQ(board.spi[0].clashes, 4u);
}

TEST_CASE("pico spi: the clock rests at its mode's level before a chip is selected") {
  sim_pico board;
  echo one(1), two(2);
  board.connect({18, 19, 16, 17, true}, one);
  board.connect({18, 19, 16, 20, true}, two);
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17, 20>);
  auto [bus] = computer.start();
  auto low = bus.chip(17, 1'000'000);
  auto high = bus.chip(20, 1'000'000, spi::mode::mode3);
  for (unsigned times = 0; times < 2; ++times) {
    CHECK(computer.run(ask(low, 1)).has_value());
    CHECK_EQ(one.mode, 0u); // what the block had at the select
    CHECK(computer.run(ask(high, 1)).has_value());
    CHECK_EQ(two.mode, 3u);
  }
  CHECK_EQ(board.spi[0].unready, 0u);
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico spi: a chip that starts slowly gets its fast clock with rate()") {
  sim_pico board;
  echo part(0x40);
  board.connect({18, 19, 16, 17}, part);
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17>);
  auto [bus] = computer.start();
  auto chip = bus.chip(17, 400'000);
  CHECK(computer.run(ask(chip, 1)).has_value());
  CHECK(part.hz <= 400'000 && part.hz > 390'000);
  chip.rate(25'000'000);
  const auto got = computer.run(ask(chip, 1));
  REQUIRE(got.has_value());
  CHECK_EQ(*got, 0x404142u);
  CHECK_EQ(part.hz, 25'000'000u);
  const auto [slow, slow_text] = vtr::testing::panics_with([&] { chip.rate(9'999); });
  CHECK(slow);
  CHECK(slow_text.contains("given in Hz"));
  const auto now = std::move(chip);
  // NOLINTNEXTLINE(bugprone-use-after-move): that is what it refuses
  const auto [gone, gone_text] = vtr::testing::panics_with([&] { chip.rate(1'000'000); });
  CHECK(gone);
  CHECK(gone_text.contains("moved from"));
}

TEST_CASE("pico spi: a block that stands still ends in a timeout, and works when it runs again") {
  sim_pico board;
  echo part(0x40);
  board.connect({18, 19, 16, 17}, part);
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17>);
  auto [bus] = computer.start();
  auto chip = bus.chip(17, 1'000'000);
  board.spi[0].model.stuck_clock = true;
  for (unsigned times = 0; times < 5; ++times) {
    const duration before = board.now();
    const auto held = computer.run(ask(chip, 1));
    REQUIRE(!held.has_value());
    CHECK(held.error() == spi::error::timeout);
    CHECK(board.now() - before < milliseconds(20));
    CHECK(board.pins.level[17]);
  }
  board.spi[0].model.stuck_clock = false;
  const auto again = computer.run(ask(chip, 2));
  REQUIRE(again.has_value());
  CHECK_EQ(*again, 0x404142u);
  CHECK(part.heard.back() == (bytes{2, 0, 0, 0})); // nothing is left of the earlier ones
}

TEST_CASE("pico spi: the slowest clock is within the driver's patience") {
  sim_pico board;
  echo part(0x40);
  board.connect({18, 19, 16, 17}, part);
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17>);
  auto [bus] = computer.start();
  auto chip = bus.chip(17, 10'000);
  const auto got = computer.run(ask(chip, 1));
  REQUIRE(got.has_value());
  CHECK_EQ(*got, 0x404142u);
  CHECK(part.hz <= 10'000 && part.hz > 9'900);
}

TEST_CASE("pico spi: a transaction of 64 bytes goes, and one of 65 is refused") {
  sim_pico board;
  echo part(0);
  board.connect({18, 19, 16, 17, true}, part);
  pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17>);
  auto [bus] = computer.start();
  auto chip = bus.chip(17, 10'000'000);
  const std::vector<std::byte> data(64);
  const auto over = computer.run(tell(chip, 1, data));
  REQUIRE(!over.has_value());
  CHECK(over.error() == spi::error::invalid_argument);
  CHECK_EQ(part.selects, 0u);
  CHECK(computer.run(tell(chip, 1, std::span(data).first(63))).has_value());
  CHECK_EQ(part.heard.back().size(), 64u);
}

TEST_CASE("pico spi: a select that is taken, and a clock given in kHz, panic with that text") {
  const auto [twice, twice_text] = vtr::testing::panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17>);
    auto [bus] = computer.start();
    const auto one = bus.chip(17, 1'000'000), two = bus.chip(17, 1'000'000);
  });
  CHECK(twice);
  CHECK(twice_text.contains("two chips at one SPI chip select (rate() changes the clock"));
  const auto [slow, slow_text] = vtr::testing::panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::spi<18, 19, 16, 17>);
    auto [bus] = computer.start();
    (void)bus.chip(17, 9'999);
  });
  CHECK(slow);
  CHECK(slow_text.find("given in Hz") != std::string::npos);
}

TEST_CASE("pico spi: what a list needs twice is seen") {
  using pico::detail::apart;
  using one = decltype(pico::spi<18, 19, 16, 17>);
  using same_block = decltype(pico::spi<2, 3, 0, 1>);
  using other = decltype(pico::spi<10, 11, 12, 13>);
  CHECK(!apart(one::blocks, same_block::blocks));
  CHECK(apart(one::blocks, other::blocks));
  CHECK(!apart(one::pins, decltype(pico::output<17>)::pins));
  CHECK_EQ(one::pins, 0xf0000u);
  CHECK_EQ(one::drives, 1u << 17);
  CHECK_EQ(one::rests_high, 1u << 17);
}
