// The chips' models as a test bench for a program's own tasks: on the simulated controllers of
// serial-bus, through i2c/immediate.hpp and spi/immediate.hpp.
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <vtr/coro/task.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/spi/immediate.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/ti/testing/dac8830_model.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>
#include <vtr/ti/tmp117.hpp>

using namespace vtr;
namespace sim = vtr::serial_bus::sim;
namespace models = vtr::ti::testing;

namespace {

task<i2c::result<double>> temperature(i2c::chip auto& sensor) {
  const auto bytes = co_await i2c::read_register<2>(sensor, 0x00);
  if (!bytes)
    co_return std::unexpected(bytes.error());
  const auto now = ti::tmp117::decode_temperature(*bytes);
  if (!now)
    co_return std::unexpected(i2c::error::fault);
  co_return now->celsius();
}

// The DAC has no commands: its word is sixteen bits, of which the first eight go as one.
task<spi::result<void>> set(spi::chip auto& dac, std::uint16_t code) {
  co_return co_await spi::command(dac, static_cast<std::uint8_t>(code >> 8),
                                  std::array{static_cast<std::byte>(code)});
}

} // namespace

TEST_CASE("tmp117 model: a task reads it with read_register, and sees it unplugged") {
  sim::clock clock;
  sim::i2c_controller<1> wire;
  models::tmp117_model part(clock);
  REQUIRE(wire.attach(0x48, part));
  part.celsius = -18.25;
  clock.wait_us(1'000'000); // it measures by itself, once a second
  fixed_buffer_pool<16, 1> buffers;
  i2c::immediate bus(wire, 400'000); // the simulated bus does not tell its rate
  auto sensor = i2c::chip_at(bus, buffers, 0x48, 400'000);
  REQUIRE(sensor.has_value());
  const auto celsius = exec::run(temperature(*sensor), bus);
  REQUIRE(celsius.has_value());
  CHECK_EQ(*celsius, -18.25);
  part.nak = true;
  const auto gone = exec::run(temperature(*sensor), bus);
  REQUIRE(!gone.has_value());
  CHECK(gone.error() == i2c::error::nack_address);
}

TEST_CASE("dac8830 model: a task sets it with command, on its own chip select") {
  sim::spi_controller<2> wire;
  models::dac8830_model coarse, fine;
  REQUIRE(wire.attach(0, coarse));
  REQUIRE(wire.attach(1, fine));
  fixed_buffer_pool<16, 1> buffers;
  spi::immediate bus(wire);
  auto chip = spi::chip_at(bus, buffers, {.chip_select = 1, .max_hz = 25'000'000});
  REQUIRE(chip.has_value());
  CHECK(exec::run(set(*chip, 0x8123), bus).has_value());
  CHECK_EQ(fine.latch, 0x8123u);
  CHECK(coarse.latch != 0x8123u);
}
