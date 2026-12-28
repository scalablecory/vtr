// `adc<26>` and `temperature` on the simulated Pico 2: whole programs that read what lies at the
// pins, in volts and degrees. The converter's driver is rp2350_adc_test's.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>
#include <vtr/adc/adc.hpp>
#include <vtr/adc/volts.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace adc = vtr::adc;
namespace pico = vtr::pico2;
using pico::testing::sim_pico;
using namespace vtr::time;

namespace {

constexpr unsigned adc_line = 35;

vtr::task<adc::result<float>> volts_at(auto& input) { co_return co_await adc::read_volts(input); }
vtr::task<adc::result<float>> degrees_of(auto& inside) { co_return co_await inside.read_celsius(); }
vtr::task<void> pause(auto& time, duration length) { co_await time.sleep_for(length); }

bool near(float is, double wanted, double by) { return is > wanted - by && is < wanted + by; }

} // namespace

TEST_CASE("pico adc: each pin has its own voltage, and the chip its temperature") {
  sim_pico board;
  board.adc.apply(26, 0.5);
  board.adc.apply(27, 1.25);
  board.adc.apply(28, 2.75);
  board.adc.apply(29, 1.667);
  board.adc.warm(41);
  pico::basic_computer computer(board.chip(), pico::adc<28>, pico::temperature, pico::adc<26>,
                                pico::adc<29>, pico::adc<27>);
  auto [third, inside, first, supply, second] = computer.start();
  static_assert(adc::channel<std::remove_reference_t<decltype(first)>>);
  const auto volts = [&](auto& input) {
    const auto got = computer.run(volts_at(input));
    REQUIRE(got.has_value());
    return *got;
  };
  CHECK(near(volts(first), 0.5, 0.001));
  CHECK(near(volts(second), 1.25, 0.001));
  CHECK(near(volts(third), 2.75, 0.001));
  CHECK(near(volts(supply), 1.667, 0.001));
  const auto degrees = computer.run(degrees_of(inside));
  REQUIRE(degrees.has_value());
  CHECK(near(*degrees, 41, 0.5));
  board.adc.warm(-5);
  const auto colder = computer.run(degrees_of(inside));
  REQUIRE(colder.has_value());
  CHECK(near(*colder, -5, 0.5));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico adc: the first reading waits for the reference, asleep, and the next does not") {
  sim_pico board;
  board.adc.apply(26, 1);
  pico::basic_computer computer(board.chip(), pico::adc<26>);
  auto [knob] = computer.start();
  const duration begun = board.now();
  const std::int64_t slept = board.slept_ns;
  REQUIRE(computer.run(volts_at(knob)).has_value());
  const std::int64_t took = board.now().ns - begun.ns;
  CHECK(took >= milliseconds(2).ns);
  CHECK(took < milliseconds(4).ns);
  CHECK(board.slept_ns - slept > took * 9 / 10);
  const duration again = board.now();
  REQUIRE(computer.run(volts_at(knob)).has_value());
  CHECK(board.now().ns - again.ns < microseconds(20).ns);
  CHECK_EQ(board.faults(), 0u);
}

namespace {

vtr::task<adc::result<void>> take(auto& input, auto& memory, std::vector<float>& all) {
  const auto got = co_await adc::measure(input, memory, 1000);
  if (!got)
    co_return std::unexpected(got.error());
  for (const float volts : *got)
    all.push_back(volts);
  co_return adc::result<void>();
}

} // namespace

TEST_CASE("pico adc: a series of 100 at 1000 a second lets the processor sleep") {
  sim_pico board;
  // The voltage rises by 10 mV each millisecond.
  for (unsigned ms = 0; ms < 200; ++ms)
    board.at(milliseconds(ms), [&board, ms] { board.adc.apply(26, 0.01 * ms); });
  adc::samples<100> memory;
  pico::basic_computer computer(board.chip(), pico::adc<26>);
  auto [knob] = computer.start();
  computer.run(pause(computer.time(), milliseconds(5))); // the reference is steady
  const duration begun = board.now();
  const std::int64_t slept = board.slept_ns;
  std::vector<float> all;
  REQUIRE(computer.run(take(knob, memory, all)).has_value());
  const std::int64_t took = board.now().ns - begun.ns;
  CHECK(took > milliseconds(98).ns);
  CHECK(took < milliseconds(101).ns);
  CHECK(board.slept_ns - slept > took * 9 / 10);
  REQUIRE(all.size() == 100);
  std::string uneven;
  for (unsigned n = 1; n < all.size(); ++n)
    if (!near(all[n] - all[n - 1], 0.01, 0.002))
      uneven += std::to_string(n) + ": " + std::to_string(all[n - 1]) + ", " +
                std::to_string(all[n]) + "; ";
  CHECK_EQ(uneven, "");
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico adc: the reference that somebody measured counts for every input") {
  sim_pico board;
  board.adc.model.reference_uv = 3'100'000; // this board's
  board.adc.apply(26, 1.55);
  board.adc.warm(30);
  pico::basic_computer computer(board.chip(), pico::adc<26>, pico::temperature);
  auto [knob, inside] = computer.start();
  const auto before = computer.run(volts_at(knob));
  REQUIRE(before.has_value());
  CHECK(near(*before, 1.635, 0.002)); // what the usual board's reference makes of it
  knob.set_reference(3.092f);         // at the pin, with the sensor on
  const auto after = computer.run(volts_at(knob));
  REQUIRE(after.has_value());
  CHECK(near(*after, 1.55, 0.001));
  const auto degrees = computer.run(degrees_of(inside));
  REQUIRE(degrees.has_value());
  CHECK(near(*degrees, 30, 0.5));
}

TEST_CASE("pico adc: a reference that cannot be one is refused") {
  for (const float wrong : {0.0f, -3.3f, 3300.0f, __builtin_nanf("")}) {
    const auto [panicked, text] = vtr::testing::panics_with([wrong] {
      sim_pico board;
      pico::basic_computer computer(board.chip(), pico::adc<26>);
      auto [knob] = computer.start();
      knob.set_reference(wrong);
    });
    CHECK(panicked);
    CHECK(text.contains("the converter's reference is a voltage"));
  }
}

TEST_CASE("pico adc: a converter that does not get ready is said by its name, and start again") {
  sim_pico board;
  board.adc.apply(26, 1);
  board.adc.model.ready_after = 1'000'000'000;
  pico::basic_computer computer(board.chip(), pico::adc<26>);
  std::string said;
  try {
    (void)computer.start();
  } catch (const vtr::io_failure& e) {
    said = e.what();
    CHECK(e.is(pico::adc_error::silent));
  }
  CHECK(said.contains("the analogue-to-digital converter does not get ready"));
  board.adc.model.ready_after = 100;
  auto [knob] = computer.start();
  const auto volts = computer.run(volts_at(knob));
  REQUIRE(volts.has_value());
  CHECK(near(*volts, 1, 0.001));
}

TEST_CASE("pico adc: one that hangs answers with an error, and with a voltage once it lives") {
  sim_pico board;
  board.adc.apply(26, 1);
  pico::basic_computer computer(board.chip(), pico::adc<26>);
  auto [knob] = computer.start();
  REQUIRE(computer.run(volts_at(knob)).has_value());
  board.adc.model.hang_next = true;
  const auto none = computer.run(volts_at(knob));
  REQUIRE(!none.has_value());
  CHECK(none.error() == adc::error::timeout);
  const auto again = computer.run(volts_at(knob));
  REQUIRE(again.has_value());
  CHECK(near(*again, 1, 0.001));
}

TEST_CASE("pico adc: a converter whose clock stands ends the program as a bus fault") {
  const auto [panicked, text] = vtr::testing::panics_with([] {
    sim_pico board;
    pico::basic_computer computer(board.chip(), pico::adc<26>);
    auto [knob] = computer.start();
    // CLK_ADC_CTRL's ENABLE goes (8.1.6), as a program with the registers in its hand may do.
    board.clocks.clocks.bus().write<std::uint32_t>(vtr::rp2350::clocks_regs::adc_ctrl::offset, 0);
    (void)computer.run(volts_at(knob));
  });
  CHECK(panicked);
  CHECK(text.contains("a bus fault: the ADC was accessed while clk_adc stood still"));
}

TEST_CASE("pico adc: the sensor's current is in the voltages and in the temperature") {
  sim_pico board;
  board.adc.warm(25);
  board.adc.apply(26, 3);
  pico::basic_computer computer(board.chip(), pico::adc<26>, pico::temperature);
  auto [knob, inside] = computer.start();
  double sum = 0;
  for (unsigned tenth = 0; tenth < 50; ++tenth) { // five degrees, for the steps to even out
    board.adc.warm(25 + tenth * 0.1);
    const auto degrees = computer.run(degrees_of(inside));
    REQUIRE(degrees.has_value());
    sum += *degrees - (25 + tenth * 0.1);
  }
  CHECK(near(static_cast<float>(sum / 50), 0, 0.1));
  const auto volts = computer.run(volts_at(knob));
  REQUIRE(volts.has_value());
  CHECK(near(*volts, 3, 0.001));
}

namespace {

vtr::task<void> measure_four(auto& input, adc::result<unsigned>& out) {
  adc::samples<4> memory; // a local of the task
  const auto got = co_await adc::measure(input, memory, 40'000);
  if (got)
    out = static_cast<unsigned>(got->size());
  else
    out = std::unexpected(got.error());
}
vtr::task<adc::result<unsigned>> beside_a_display(auto& computer, auto& input, auto& display) {
  co_await computer.time().sleep_for(milliseconds(5));
  adc::result<unsigned> out = 0u;
  vtr::exec::task_scope sensor(computer.time());
  CHECK(sensor.spawn(measure_four(input, out)));
  co_await computer.time().sleep_for(microseconds(2));
  const std::array<std::byte, 59> picture{};
  const auto sent = co_await vtr::spi::command(display, 1, picture); // holds the core for 480 us
  CHECK(sent.has_value());
  co_await sensor.join();
  co_return out;
}

} // namespace

TEST_CASE("pico adc: a short series beside a display's picture has all its samples") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::adc<26>, pico::spi<18, 19, 16, 17>);
  auto [sensor, bus] = computer.start();
  auto display = bus.chip(17, 1'000'000);
  const auto got = computer.run(beside_a_display(computer, sensor, display));
  REQUIRE(got.has_value());
  CHECK_EQ(*got, 4u);
}

TEST_CASE("pico adc: a loop of one's own that waits while a stop is pending does not sleep") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::adc<26>);
  auto [knob] = computer.start();
  vtr::io::cancel_source stop;
  adc::samples<4> memory;
  auto series = [](auto& input, auto& into, vtr::io::cancel_token token) -> vtr::task<void> {
    (void)co_await adc::measure(input, into, 1000, token);
  }(knob, memory, stop.token());
  series.handle().resume();
  board.at(seconds(5), [] {}); // else it would sleep for ever
  stop.request_cancel();
  const std::int64_t before = board.now().ns;
  computer.wait(instant::max());
  CHECK(board.now().ns - before < milliseconds(1).ns);
  (void)computer.poll();
  CHECK(series.handle().done());
}

namespace {

struct seen {
  std::array<unsigned, 5> good{}, bad{};
};
vtr::task<void> read_often(auto& input, unsigned at, seen& all) {
  for (unsigned n = 0; n < 20; ++n) {
    const auto volts = co_await adc::read_volts(input);
    ++(volts.has_value() ? all.good : all.bad)[at];
  }
}
vtr::task<void> read_all(auto& computer, auto& a, auto& b, auto& c, auto& d, auto& e, seen& all) {
  vtr::exec::task_scope readers(computer.time());
  CHECK(readers.spawn(read_often(a, 0, all)));
  CHECK(readers.spawn(read_often(b, 1, all)));
  CHECK(readers.spawn(read_often(c, 2, all)));
  CHECK(readers.spawn(read_often(d, 3, all)));
  CHECK(readers.spawn(read_often(e, 4, all)));
  co_await readers.join();
}

} // namespace

TEST_CASE("pico adc: a task for each input at the same time, and none is refused") {
  sim_pico board;
  pico::basic_computer computer(board.chip(), pico::adc<26>, pico::adc<27>, pico::adc<28>,
                                pico::adc<29>, pico::temperature);
  auto [a, b, c, d, e] = computer.start();
  seen all;
  computer.run(read_all(computer, a, b, c, d, e, all));
  for (unsigned n = 0; n < 5; ++n) {
    CHECK_EQ(all.good[n], 20u);
    CHECK_EQ(all.bad[n], 0u);
  }
  CHECK_EQ(board.faults(), 0u);
}

namespace {

vtr::task<void> stop_after(auto& time, duration much, vtr::io::cancel_source& end) {
  co_await time.sleep_for(much);
  end.request_cancel();
}
vtr::task<adc::result<void>> measure_until(auto& computer, auto& input, auto& memory,
                                           duration much) {
  vtr::io::cancel_source stop;
  vtr::exec::task_scope clock(computer.time());
  CHECK(clock.spawn(stop_after(computer.time(), much, stop)));
  const auto got = co_await adc::measure(input, memory, 1000, stop.token());
  co_await clock.join();
  if (!got)
    co_return std::unexpected(got.error());
  co_return adc::result<void>();
}

} // namespace

TEST_CASE("pico adc: a series that is stopped ends then, and the next reading is right") {
  sim_pico board;
  board.adc.apply(26, 2);
  adc::samples<1000> memory;
  pico::basic_computer computer(board.chip(), pico::adc<26>);
  auto [knob] = computer.start();
  const duration begun = board.now();
  const auto got = computer.run(measure_until(computer, knob, memory, milliseconds(50)));
  REQUIRE(!got.has_value());
  CHECK(got.error() == adc::error::canceled);
  CHECK(board.now().ns - begun.ns < milliseconds(60).ns);
  const auto volts = computer.run(volts_at(knob));
  REQUIRE(volts.has_value());
  CHECK(near(*volts, 2, 0.001));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico adc: the converter is off after the end, and a program without it has it off") {
  sim_pico board;
  {
    pico::basic_computer computer(board.chip(), pico::adc<26>, pico::temperature);
    auto [knob, inside] = computer.start();
    CHECK(board.adc.model.powered());
    CHECK(((board.enabled() >> adc_line) & 1u) != 0);
    REQUIRE(computer.run(volts_at(knob)).has_value());
    (void)inside;
  }
  CHECK(!board.adc.model.powered());
  CHECK_EQ(board.enabled(), 0u);
  pico::basic_computer computer(board.chip(), pico::led);
  (void)computer.start();
  CHECK(!board.adc.model.powered());
  CHECK(((board.enabled() >> adc_line) & 1u) == 0);
  CHECK_EQ(board.faults(), 0u);
}
