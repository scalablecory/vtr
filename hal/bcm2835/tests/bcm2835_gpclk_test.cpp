// bcm2835 clock outputs over the models of CPRMAN (clock_models.hpp) and the GPIO block
// (gpio_model.hpp): the pin carries the clock only while the generator runs, the manual's
// limits on what a pin may carry, who owns the generator and the pin and until when, and a
// generator that does not stop or does not run. Also the library's error codes.
#include "thrown_by.hpp"

#include <string_view>
#include <vtr/bcm2835/gpclk.hpp>
#include <vtr/bcm2835/testing/clock_models.hpp>
#include <vtr/bcm2835/testing/gpio_model.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::clock_source;
using bcm2835::gpio_function;
using bcm2835::testing::thrown_by;
namespace clocks = bcm2835::clocks;

namespace {

using cprman_t = bcm2835::cprman<bcm2835::testing::cprman_model::space::bus_type>;
using bank_t = bcm2835::gpio_bank<bcm2835::testing::gpio_model::space::bus_type>;
using output_t = bcm2835::clock_output<bcm2835::testing::cprman_model::space::bus_type, bank_t>;

struct fixture {
  static constexpr std::uint32_t pin = 4;
  fixture() {
    regs.pin_context = &pins;
    regs.pin_carries = [](void* p) {
      return static_cast<bcm2835::testing::gpio_model*>(p)->function(pin) != gpio_function::input;
    };
  }
  bcm2835::testing::cprman_model regs;
  bcm2835::testing::gpio_model pins;
  cprman_t clk{regs.s.bus(), 19'200'000};
  bank_t bank{pins.s.bus()};
  [[nodiscard]] bool running() { return clk.state(clocks::gp0).enabled; }
};

} // namespace

TEST_CASE("bcm2835 gpclk: every pin with a clock names its generator and function") {
  // The manual's 6.2 table, GPCLKn's cells.
  struct cell {
    std::uint32_t pin;
    unsigned index;
    gpio_function function;
  };
  constexpr cell cells[] = {{4, 0, gpio_function::alt0},  {5, 1, gpio_function::alt0},
                            {6, 2, gpio_function::alt0},  {20, 0, gpio_function::alt5},
                            {21, 1, gpio_function::alt5}, {32, 0, gpio_function::alt0},
                            {34, 0, gpio_function::alt0}, {42, 1, gpio_function::alt0},
                            {43, 2, gpio_function::alt0}, {44, 1, gpio_function::alt0}};
  unsigned found = 0;
  for (std::uint32_t pin = 0; pin < 60; ++pin)
    if (const auto route = bcm2835::gpclk_on(pin)) {
      REQUIRE(found < 10);
      CHECK_EQ(cells[found].pin, pin);
      CHECK_EQ(cells[found].index, unsigned{route->index});
      CHECK(cells[found].function == route->function);
      ++found;
    }
  CHECK_EQ(found, 10u);
}

TEST_CASE("bcm2835 gpclk: the pin carries the clock only while the generator runs") {
  fixture f;
  f.regs.start_reads = 2;
  {
    output_t out(f.clk, f.bank, 4);
    CHECK(f.pins.function(4) == gpio_function::input);
    CHECK_EQ(out.start(clock_source::osc, 1'000'000), 19'200'000u / 19);
    CHECK(f.pins.function(4) == gpio_function::alt0);
    CHECK(f.running());
    CHECK_EQ(out.rate_hz(), 19'200'000u / 19);
    // Another rate while it runs: off the pin, changed, and back on.
    const std::uint64_t faster = out.start(clock_source::plld, 25'000'000);
    CHECK_EQ(faster, f.clk.rate(clocks::gp0));
    CHECK(f.pins.function(4) == gpio_function::alt0);
    out.stop();
    CHECK(f.pins.function(4) == gpio_function::input);
    CHECK(!f.running());
    CHECK_EQ(out.rate_hz(), 0u);
    out.stop(); // nothing to do
    CHECK_EQ(out.start(clock_source::osc, 19'200'000), 19'200'000u);
  }
  // Destroyed while running: the generator stopped, the pin an input and free again.
  CHECK(!f.running());
  CHECK(f.pins.function(4) == gpio_function::input);
  CHECK(!f.bank.taken(4));
  CHECK_EQ(f.regs.exposed, 0u); // no generator write while the pin carried it
  CHECK_EQ(f.regs.violations, 0u);
}

TEST_CASE("bcm2835 gpclk: the peak rate is Table 6-33's, and past 25 or 125 MHz is refused") {
  // Table 6-33: source, DIVI and DIVF (of 1024), and the highest output for MASH 1 to 3.
  constexpr auto divisor = [](std::uint32_t divi, std::uint32_t divf) {
    return (divi << 12) | (divf * 4);
  };
  CHECK_EQ(bcm2835::gpclk_peak_hz(650'000'000, divisor(35, 492), 1) / 10'000, 1857u);
  CHECK_EQ(bcm2835::gpclk_peak_hz(650'000'000, divisor(35, 492), 2) / 10'000, 1911u);
  CHECK_EQ(bcm2835::gpclk_peak_hz(650'000'000, divisor(35, 492), 3) / 10'000, 2031u);
  CHECK_EQ(bcm2835::gpclk_peak_hz(200'000'000, divisor(10, 939), 3) / 10'000, 2857u);
  fixture f;
  output_t out(f.clk, f.bank, 4);
  const auto refusal = [&](std::uint32_t hz, std::uint8_t mash) {
    return thrown_by<vtr::invalid_argument>([&] { out.start(clock_source::plld, hz, mash); });
  };
  // PLLD's peripheral channel is 500 MHz: 21 MHz is DIVI 23, whose third stage peaks at 25
  // MHz exactly, and 22 MHz DIVI 22, at 26.3.
  CHECK(!refusal(21'000'000, 3).has_value());
  CHECK(refusal(22'000'000, 3) == bcm2835::error::too_fast);
  CHECK(!refusal(22'000'000, 2).has_value());
  CHECK(!refusal(125'000'000, 0).has_value());
  CHECK_EQ(out.rate_hz(), f.clk.rate(clocks::gp0)); // refusals below leave it running
  CHECK(refusal(167'000'000, 0) == bcm2835::error::too_fast);
  CHECK(refusal(100'000, 0) == bcm2835::error::bad_rate);
  CHECK(refusal(1'000'000, 4) == bcm2835::error::bad_config);
  CHECK(f.running());
  CHECK(f.pins.function(4) == gpio_function::alt0);
}

TEST_CASE("bcm2835 gpclk: a pin or a generator somebody else has is refused") {
  fixture f;
  CHECK(thrown_by<vtr::invalid_argument>([&] { output_t(f.clk, f.bank, 7); }) ==
        bcm2835::error::bad_pin);
  output_t out(f.clk, f.bank, 4);
  CHECK(thrown_by<vtr::state_conflict>([&] { output_t(f.clk, f.bank, 4); }) ==
        bcm2835::error::in_use);
  out.start(clock_source::osc, 1'000'000);
  // GP0 again, on its other pin.
  output_t other(f.clk, f.bank, 32);
  CHECK(thrown_by<vtr::state_conflict>([&] { other.start(clock_source::osc, 2'000'000); }) ==
        bcm2835::error::in_use);
  CHECK(f.pins.function(32) == gpio_function::input);
  CHECK_EQ(f.clk.rate(clocks::gp0), 19'200'000u / 19); // not touched
  other.stop();                                        // nor by a stop of the one refused
  CHECK(f.running());
  out.stop();
  CHECK_EQ(other.start(clock_source::osc, 19'200'000), 19'200'000u);
  // A source that is off.
  f.regs.s.poke(bcm2835::plls::d.ctrl, 0x21034 | bcm2835::cprman_regs::pll_pwrdn);
  CHECK(thrown_by<vtr::state_conflict>([&] { out.start(clock_source::plld, 1'000'000); }) ==
        bcm2835::error::no_source);
}

TEST_CASE("bcm2835 gpclk: a generator that does not stop leaves the pin an input") {
  fixture f;
  {
    output_t out(f.clk, f.bank, 4);
    out.start(clock_source::osc, 1'000'000);
    f.regs.stuck_busy = true;
    CHECK(thrown_by<vtr::io_failure>([&] { out.stop(); }) == bcm2835::error::stuck);
    CHECK(f.pins.function(4) == gpio_function::input);
    CHECK(thrown_by<vtr::io_failure>([&] { out.start(clock_source::osc, 2'000'000); }) ==
          bcm2835::error::stuck);
    CHECK(f.pins.function(4) == gpio_function::input);
    f.regs.stuck_busy = false; // it stops after all: still this output's to start
    CHECK_EQ(out.start(clock_source::osc, 19'200'000), 19'200'000u);
    f.regs.stuck_busy = true;
  } // and the destructor ends
  CHECK(f.pins.function(4) == gpio_function::input);
  CHECK_EQ(f.regs.violations, 0u);
}

TEST_CASE("bcm2835 gpclk: a generator that never runs is not put on the pin") {
  fixture f;
  output_t out(f.clk, f.bank, 4);
  f.regs.never_runs = true;
  CHECK(thrown_by<vtr::io_failure>([&] { out.start(clock_source::osc, 1'000'000); }) ==
        bcm2835::error::stuck);
  CHECK(f.pins.function(4) == gpio_function::input);
  CHECK(!f.running());
  CHECK_EQ(out.rate_hz(), 0u);
}

TEST_CASE("bcm2835 error: each code has its own text and an errc") {
  using bcm2835::error;
  struct row {
    error code;
    vtr::errc expected;
  };
  constexpr row rows[] = {{error::bad_config, vtr::errc::invalid_argument},
                          {error::bad_pin, vtr::errc::invalid_argument},
                          {error::bad_rate, vtr::errc::out_of_range},
                          {error::too_fast, vtr::errc::out_of_range},
                          {error::in_use, vtr::errc::exists},
                          {error::no_source, vtr::errc::not_found},
                          {error::stuck, vtr::errc::timed_out}};
  static_assert(vtr::library_error<error>);
  for (const row& r : rows) {
    CHECK(to_errc(r.code) == r.expected);
    const std::string_view text = domain_of(r.code).describe(static_cast<std::uint16_t>(r.code));
    CHECK(text.starts_with("bcm2835: ") && text != "bcm2835: unknown error");
    for (const row& other : rows)
      CHECK(other.code == r.code || text != describe(other.code));
  }
}
