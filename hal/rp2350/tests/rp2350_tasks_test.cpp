// What a task awaits on an RP2350, against the register models: gpio_bank.hpp through the GPIO
// contract, and what the contract does not reach (claims, the wire, the interrupt bits of
// neighbours and of others, edges beside levels), timer_clock.hpp, and the two serial buses
// through i2c/immediate.hpp and spi/immediate.hpp.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/gpio/testing/contract.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/io/testing/clock_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rp2350/gpio_bank.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/spi.hpp>
#include <vtr/rp2350/testing/gpio_bus.hpp>
#include <vtr/rp2350/testing/i2c_model.hpp>
#include <vtr/rp2350/testing/models.hpp>
#include <vtr/rp2350/testing/spi_model.hpp>
#include <vtr/rp2350/timer_clock.hpp>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/spi/immediate.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using gpio::edge;
using gpio::edge_event;
using rp2350::testing::gbus;
using rp2350::testing::gpio_model;
using rp2350::testing::timer_model;
using ext = gpio_model::ext;
using bank_type = rp2350::gpio_bank<gbus>;
using fixed_pin = bank_type::pin<gpio::static_index<17>>;
using chosen_pin = bank_type::pin<gpio::dynamic_index>;

static_assert(gpio::toggle_output<fixed_pin> && gpio::edge_input<fixed_pin> &&
              gpio::level_input<fixed_pin>);
static_assert(gpio::edge_input<chosen_pin> && gpio::level_input<chosen_pin>);
static_assert(io::event_source<bank_type>);
static_assert(sizeof(fixed_pin) == sizeof(void*)); // a pin that is known costs its bank alone

namespace {

struct pins {
  gpio_model chip;
  rp2350::gpio<gbus> registers{rp2350::testing::make_gpio(chip)};
  bank_type bank{registers};
  // The events for which the pin interrupts (gpio_event).
  [[nodiscard]] std::uint32_t enabled(unsigned pin) const {
    const auto word = chip.io.peek(rp2350::gpio_regs::proc0_inte0 + 4 * (pin / 8));
    return static_cast<std::uint32_t>(word >> (4 * (pin % 8))) & 0xfu;
  }
  // What the interrupt line sees of the pin.
  [[nodiscard]] std::uint32_t pending(unsigned pin) { return registers.pending(pin); }
};

// The contract's fixture, over pins known when it is compiled or chosen at run time.
template <class Out, class In>
struct wired : pins {
  Out out;
  In in;
  unsigned out_pin, in_pin;
  template <class TakeOut, class TakeIn>
  wired(TakeOut take_out, TakeIn take_in)
      : out(take_out(bank)), in(take_in(bank)), out_pin(out.index().value()),
        in_pin(in.index().value()) {}
  using output_type = Out;
  using input_type = In;
  output_type& output() { return out; }
  input_type& input() { return in; }
  bool output_line() { return chip.level[out_pin]; }
  void drive_input(bool level) { chip.drive(in_pin, level ? ext::high : ext::low); }
  bool level_interrupt() { return (enabled(in_pin) & 3u) != 0; }
  bool run(task<void> work) {
    exec::run(std::move(work), bank);
    return true;
  }
};

template <class F>
void contract(F& fixture, const char* name) {
  const auto report = gpio::testing::run_case(fixture, name);
  if (!report.ok())
    std::fprintf(stderr, "  %s, line %d: %s\n", report.suite_case, report.line, report.expr);
  CHECK(report.ok());
  CHECK_EQ(rp2350::testing::faults(fixture.chip), 0u);
}

task<gpio::result<edge_event>> next_edge(gpio::edge_input auto& pin) {
  co_return co_await pin.wait_edge();
}
task<gpio::result<void>> until(gpio::level_input auto& pin, bool level) {
  co_return co_await pin.wait_level(level);
}
task<gpio::result<void>> low_after_edge(auto& pin) {
  if (const auto came = co_await pin.wait_edge(); !came)
    co_return std::unexpected(came.error());
  co_return co_await pin.wait_level(false);
}

} // namespace

// --- pins ------------------------------------------------------------------------------------

TEST_CASE("rp2350 pins: pass the GPIO contract, known at compile time or chosen at run time") {
  for (const char* const name : gpio::testing::case_names) {
    wired<fixed_pin, bank_type::pin<gpio::static_index<40>>> fixed(
        [](bank_type& bank) { return *bank.take_output<17>(false); },
        [](bank_type& bank) { return *bank.take_input<40>(gpio::pull::down); });
    contract(fixed, name);
    wired<chosen_pin, chosen_pin> chosen(
        [](bank_type& bank) { return *bank.take_output(47, false); },
        [](bank_type& bank) { return *bank.take_input(0, gpio::pull::down); });
    contract(chosen, name);
  }
}

TEST_CASE("rp2350 pins: an output starts at its level, and the wire moves once at most") {
  pins p;
  auto high = p.bank.take_output<17>(true);
  REQUIRE(high.has_value());
  CHECK(p.chip.level[17]);
  CHECK_EQ(p.chip.transitions(17), 1u); // up from the pull-down that a reset leaves
  auto low = p.bank.take_output(40, false);
  REQUIRE(low.has_value());
  CHECK(p.chip.driven(40));
  CHECK_EQ(p.chip.transitions(40), 0u);
}

TEST_CASE("rp2350 pins: an input gets the pull that it asks for, or keeps its own") {
  pins p;
  const auto pulls = [&](unsigned pin) {
    return p.chip.pad(pin) & (rp2350::gpio_regs::pad_pue | rp2350::gpio_regs::pad_pde);
  };
  const auto up = p.bank.take_input<4>(gpio::pull::up);
  const auto down = p.bank.take_input<5>(gpio::pull::down);
  const auto none = p.bank.take_input<6>(gpio::pull::none);
  const auto as_reset = p.bank.take_input<7>();
  CHECK_EQ(pulls(4), rp2350::gpio_regs::pad_pue);
  CHECK_EQ(pulls(5), rp2350::gpio_regs::pad_pde);
  CHECK_EQ(pulls(6), 0u);
  CHECK_EQ(pulls(7), rp2350::gpio_regs::pad_pde);
  for (const auto own : {rp2350::pull::up, rp2350::pull::keeper, rp2350::pull::none}) {
    p.registers.input(8, own);
    const auto before = pulls(8);
    const auto kept = p.bank.take_input<8>();
    CHECK_EQ(pulls(8), before);
  }
}

TEST_CASE("rp2350 pins: a pin is taken once, and given back it drives nothing") {
  pins p;
  {
    auto lamp = p.bank.take_output<17>(true);
    REQUIRE(lamp.has_value());
    CHECK(p.bank.take_input<17>().error() == gpio::error::in_use);
    CHECK(p.bank.take_output(17, false).error() == gpio::error::in_use);
    CHECK(p.chip.level[17]); // the refused ones changed nothing
    CHECK(p.bank.take_input(48).error() == gpio::error::invalid_argument);
    auto moved = std::move(*lamp);
    CHECK(!*lamp && moved);
    CHECK(p.bank.taken(17));
    CHECK(p.chip.driven(17));
  }
  CHECK(!p.bank.taken(17));
  CHECK(!p.chip.driven(17));
  CHECK((p.chip.pad(17) & rp2350::gpio_regs::pad_pde) != 0); // its pull is as it was
  CHECK(p.bank.take_output<17>(false).has_value());
}

TEST_CASE("rp2350 pins: a report names the edge that came, for each pin of a register") {
  pins p;
  auto first = *p.bank.take_input<8>(gpio::pull::down);
  auto second = *p.bank.take_input<9>(gpio::pull::down);
  auto third = *p.bank.take_input<15>(gpio::pull::down);
  CHECK(first.arm(edge::rising).has_value());
  CHECK(second.arm(edge::falling).has_value());
  CHECK(third.arm(edge::both).has_value());
  REQUIRE(p.enabled(8) == 0x8u); // else the waits below would have no end
  REQUIRE(p.enabled(9) == 0x4u);
  REQUIRE(p.enabled(15) == 0xcu);
  for (const unsigned pin : {8u, 9u, 15u}) {
    p.chip.drive(pin, ext::high);
    p.chip.drive(pin, ext::low);
  }
  CHECK(!p.bank.poll()); // nobody waits, and the edges are kept
  CHECK_EQ(p.pending(8) | p.pending(9) | p.pending(15), 0u);
  CHECK(*exec::run(next_edge(first), p.bank) == (edge_event{edge::rising, 1}));
  CHECK(*exec::run(next_edge(second), p.bank) == (edge_event{edge::falling, 1}));
  CHECK(*exec::run(next_edge(third), p.bank) == (edge_event{edge::both, 1}));
  p.chip.drive(15, ext::high);
  CHECK(*exec::run(next_edge(third), p.bank) == (edge_event{edge::rising, 1}));
}

TEST_CASE("rp2350 pins: arming forgets an edge from before, and disarming ends the interrupt") {
  pins p;
  auto pin = *p.bank.take_input<20>(gpio::pull::down);
  p.chip.drive(20, ext::high);
  CHECK(pin.arm(edge::both).has_value());
  CHECK_EQ(p.enabled(20), 0xcu);
  CHECK_EQ(p.pending(20), 0u);
  CHECK(pin.arm(edge::falling).has_value());
  CHECK_EQ(p.enabled(20), 0x4u);
  pin.disarm();
  CHECK_EQ(p.enabled(20), 0u);
  p.chip.drive(20, ext::low);
  CHECK(!p.bank.poll());
  CHECK(exec::run(next_edge(pin), p.bank).error() == gpio::error::not_armed);
}

TEST_CASE("rp2350 pins: one pin is waited for by its edges and by its level at once") {
  pins p;
  auto pin = *p.bank.take_input<30>(gpio::pull::down);
  CHECK(pin.arm(edge::falling).has_value());
  auto high = until(pin, true);
  high.handle().resume();
  auto fell = next_edge(pin);
  fell.handle().resume();
  CHECK_EQ(p.enabled(30), 0x6u); // high, and the falling edge
  p.chip.drive(30, ext::high);
  CHECK(p.bank.poll());
  CHECK(high.done() && !fell.done());
  CHECK_EQ(p.enabled(30), 0x4u); // the edge stays armed
  p.chip.drive(30, ext::low);
  CHECK(p.bank.poll());
  CHECK(fell.done());
}

TEST_CASE("rp2350 pins: a wait for low, begun while a wait for high ends, waits for low") {
  pins p;
  auto pin = *p.bank.take_input<30>(gpio::pull::down);
  CHECK(pin.arm(edge::rising).has_value());
  auto high = until(pin, true);
  high.handle().resume();
  auto low = low_after_edge(pin);
  low.handle().resume();
  p.chip.drive(30, ext::high);
  CHECK(p.bank.poll()); // ends both waits, and the edge's task begins the next one
  CHECK(high.done() && !low.done());
  CHECK_EQ(p.enabled(30), 0x9u); // low, and the rising edge
  CHECK(!p.bank.poll());
  CHECK(!low.done());
  p.chip.drive(30, ext::low);
  CHECK(p.bank.poll());
  CHECK(low.done());
}

TEST_CASE("rp2350 pins: who waits for a pin that is given back ends disarmed") {
  pins p;
  std::optional pin = *p.bank.take_input<30>(gpio::pull::down);
  auto level = until(*pin, true);
  level.handle().resume();
  pin.reset();
  CHECK_EQ(p.enabled(30), 0u);
  auto next = *p.bank.take_input<30>(gpio::pull::down); // the next owner's wait is its own
  auto again = until(next, true);
  again.handle().resume();
  CHECK(p.bank.poll());
  CHECK(level.done() && !again.done());
  CHECK_EQ(p.enabled(30), 0x2u);
  p.chip.drive(30, ext::high);
  CHECK(p.bank.poll());
  CHECK(again.done());
}

TEST_CASE("rp2350 pins: an interrupt that the program enabled itself is left to it") {
  pins p;
  auto pin = *p.bank.take_input<8>(gpio::pull::down);
  p.registers.input(9, rp2350::pull::down);
  p.registers.enable_interrupt(9, rp2350::edge_high | rp2350::level_high);
  CHECK(pin.arm(edge::rising).has_value());
  p.chip.drive(8, ext::high);
  p.chip.drive(9, ext::high);
  CHECK(*exec::run(next_edge(pin), p.bank) == (edge_event{edge::rising, 1}));
  CHECK_EQ(p.pending(9), std::uint32_t{rp2350::edge_high | rp2350::level_high});
}

TEST_CASE("rp2350 pins: a bank whose pins nobody waits for reads no register") {
  pins p;
  auto lamp = *p.bank.take_output<17>(false);
  auto pin = *p.bank.take_input<8>();
  const auto before = p.chip.io.reads();
  CHECK(!p.bank.poll());
  CHECK_EQ(p.chip.io.reads(), before);
  CHECK(pin.arm(edge::rising).has_value());
  CHECK(!p.bank.poll());
  CHECK_EQ(p.chip.io.reads(), before + 1); // eight pins in one
}

// --- the clock -------------------------------------------------------------------------------

namespace {
using timer_bus = timer_model::sp::bus_type;
}
static_assert(time::clock<rp2350::timer_clock<timer_bus>>);
static_assert(serial_bus::delay<rp2350::timer_clock<timer_bus>>);

TEST_CASE("rp2350 clock: counts in the timer's rate, for years") {
  timer_model chip;
  chip.per_read = 0;
  rp2350::timer_clock clock(rp2350::timer(chip.s.bus()), 150'000'000);
  CHECK_EQ(clock.now().ns, 0);
  chip.count = 15;
  CHECK(clock.now().ns >= 99 && clock.now().ns <= 100);
  constexpr std::uint64_t year = 31'557'600;
  chip.count = 10 * year * 150'000'000;
  const std::int64_t off = clock.now().ns - static_cast<std::int64_t>(10 * year * 1'000'000'000);
  CHECK(off <= 0 && off > -20'000'000); // 0.02 s in ten years: the scale has 32 bits
  chip.per_read = 1;
  CHECK(io::testing::clock_contract(clock, [&](time::duration d) {
          chip.advance(static_cast<std::uint64_t>(d.ns) * 150 / 1000 + 1);
        }) == nullptr);
}

TEST_CASE("rp2350 clock: a delay lasts as long as it is asked to, and not much longer") {
  timer_model chip;
  rp2350::timer_clock clock(rp2350::timer(chip.s.bus()), 150'000'000);
  const std::uint64_t before = chip.count;
  clock.wait_us(7);
  const std::uint64_t took = chip.count - before; // the model counts one for each read
  CHECK(took >= 7 * 150);
  CHECK(took <= 7 * 150 + 8);
}

// --- the serial buses ------------------------------------------------------------------------

namespace {

using i2c_bus = rp2350::testing::i2c_model::sp::bus_type;
using master =
    rp2350::i2c_master<i2c_bus, rp2350::testing::model_lines, rp2350::testing::count_delay>;
static_assert(i2c::tells_rate<master>);

// A TMP117's place on I2C1: registers of two bytes.
rp2350::testing::i2c_device thermometer() {
  rp2350::testing::i2c_device part;
  part.addr = 0x48;
  part.reg_bytes = 2;
  part.mem[0] = 0x0c;
  part.mem[1] = 0x80;
  return part;
}
struct i2c_bench {
  fixed_buffer_pool<16, 2> pool;
  rp2350::testing::i2c_model chip{{thermometer()}};
  std::uint64_t waited = 0;
  master driver{chip.s.bus(), chip.resets.bus(), rp2350::block_reset::i2c1,
                {&chip},      {&waited},         150'000'000,
                400'000};
};
task<i2c::result<std::array<std::byte, 2>>> reads(i2c::chip auto& chip, std::uint8_t reg) {
  co_return co_await i2c::read_register<2>(chip, reg);
}
task<i2c::result<void>> writes(i2c::chip auto& chip, std::uint8_t reg,
                               std::array<std::byte, 2> value) {
  co_return co_await i2c::write_register(chip, reg, value);
}
task<spi::result<std::array<std::byte, 3>>> asks(spi::chip auto& chip) {
  co_return co_await spi::command<3>(chip, 0x9f);
}

} // namespace

TEST_CASE("rp2350 i2c: a chip's registers in one line each, on the driver that waits") {
  i2c_bench b;
  i2c::immediate bus(b.driver);
  CHECK(i2c::chip_at(bus, b.pool, 0x48, 400'000).error() == i2c::error::fault); // not open yet
  REQUIRE(b.driver.open());
  CHECK(b.driver.clock_hz() > 350'000 && b.driver.clock_hz() <= 400'000);
  CHECK(i2c::chip_at(bus, b.pool, 0x48, 100'000).error() == i2c::error::unsupported);
  auto part = i2c::chip_at(bus, b.pool, 0x48, 400'000);
  REQUIRE(part.has_value());
  const auto value = std::array{std::byte{0x0c}, std::byte{0x80}};
  CHECK(*exec::run(reads(*part, 0), bus) == value);
  CHECK_EQ(b.chip.restarts, 1u);
  CHECK_EQ(b.chip.stops, 1u);
  CHECK(exec::run(writes(*part, 3, value), bus).has_value());
  CHECK_EQ(b.chip.devices[0].mem[6], 0x0cu);
  CHECK_EQ(b.chip.devices[0].mem[7], 0x80u);
  auto nobody = i2c::chip_at(bus, b.pool, 0x49, 400'000);
  REQUIRE(nobody.has_value());
  CHECK(exec::run(reads(*nobody, 0), bus).error() == i2c::error::nack_address);
  b.chip.sda_stuck_pulses = 100; // a wire that touches ground
  CHECK(exec::run(reads(*part, 0), bus).error() == i2c::error::arbitration_lost);
  CHECK_EQ(b.pool.available(), 2u);
}

TEST_CASE("rp2350 spi: a chip's commands in one line each, on the driver that waits") {
  fixed_buffer_pool<16, 2> pool;
  rp2350::testing::spi_model chip(2);
  chip.devices[1].mode = rp2350::spi_mode::mode3;
  chip.devices[1].replies = {0xff, 0xef, 0x40, 0x18};
  rp2350::spi_master driver(chip.s.bus(), chip.resets.bus(), rp2350::block_reset::spi1,
                            rp2350::testing::model_cs{&chip}, chip.clk_hz);
  static_assert(spi::tells_rate<decltype(driver)> && spi::counts_selects<decltype(driver)>);
  REQUIRE(driver.open());
  spi::immediate bus(driver);
  CHECK(spi::chip_at(bus, pool, {.chip_select = 2, .max_hz = 1'000'000}).error() ==
        spi::error::invalid_argument);
  CHECK(spi::chip_at(bus, pool, {.chip_select = 0, .max_hz = 2'000}).error() ==
        spi::error::unsupported); // the block's slowest clock is 2306 Hz
  auto flash =
      spi::chip_at(bus, pool, {.chip_select = 1, .mode = spi::mode::mode3, .max_hz = 990'000});
  REQUIRE(flash.has_value());
  const auto id = exec::run(asks(*flash), bus);
  REQUIRE(id.has_value());
  CHECK(*id == (std::array{std::byte{0xef}, std::byte{0x40}, std::byte{0x18}}));
  CHECK_EQ(chip.devices[1].wrong_mode + chip.devices[1].too_fast, 0u);
  CHECK_EQ(flash->device().clock_hz(), driver.rate_hz());
  chip.stuck_clock = true;
  CHECK(exec::run(asks(*flash), bus).error() == spi::error::timeout);
}
