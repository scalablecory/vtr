// The one-line calls of the bus libraries, compiled for each freestanding target, where a
// header-only template is otherwise built by nothing: 32-bit ones among them.
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/adc/sim.hpp>
#include <vtr/adc/volts.hpp>
#include <vtr/core/bytes.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/gpio/button.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/pwm/sim.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/spi/immediate.hpp>
#include <vtr/spi/sim.hpp>

namespace {

namespace i2c = vtr::i2c;
namespace spi = vtr::spi;

// A count in a memory chip: read when it is ready, raised and written, with a limit.
vtr::task<std::uint32_t> count_in(vtr::exec::executor& time, i2c::chip auto& memory) {
  const auto was = co_await i2c::when_ready(time, vtr::time::milliseconds(10),
                                            [&] { return i2c::read_register<4>(memory, 0x20); });
  if (!was)
    co_return 0;
  const std::uint32_t number = vtr::from_be<std::uint32_t>(*was) + 1;
  const auto stored =
      co_await vtr::io::within(time, vtr::time::seconds(1), [&](vtr::io::cancel_token stop) {
        return i2c::write_register(memory, 0x20, vtr::to_be(number), stop);
      });
  co_return stored ? number : 0;
}

// Who a flash chip is, and its writing allowed.
vtr::task<bool> there(spi::chip auto& flash) {
  const auto id = co_await spi::command<3>(flash, 0x9f);
  if (!id || spi::silent(*id))
    co_return false;
  const auto allowed = co_await spi::command(flash, 0x06);
  co_return allowed.has_value();
}

// A press, waited for.
vtr::task<bool> pressed(vtr::exec::executor& time, vtr::gpio::edge_input auto& pin) {
  vtr::gpio::button button(pin, time);
  const auto press = co_await button.pressed();
  co_return press.has_value();
}

// Whether a reading and the mean of a series are more than half of what there is.
vtr::task<bool> above_half(vtr::adc::channel auto& input, vtr::adc::samples<8>& memory) {
  const auto once = co_await vtr::adc::read_volts(input);
  const auto got = co_await vtr::adc::measure(input, memory, 1000);
  if (!once || !got)
    co_return false;
  float sum = 0;
  for (const float volts : *got)
    sum += volts;
  const float half = vtr::adc::most_volts(input) / 2;
  const bool mean_above = sum / 8 > half;
  co_return mean_above && *once > half;
}

// A driver that waits for its bus, for `immediate`: the shapes it asks for, and no more.
enum class wire_error : std::uint8_t { nak_address, nak_data, arbitration, timeout };
enum class wire_mode : std::uint8_t { mode0, mode1, mode2, mode3 };
struct wire_config {
  std::uint32_t chip_select;
  wire_mode mode;
  std::uint32_t max_hz;
};
struct waiting_wires {
  std::expected<void, wire_error> write_read(std::uint8_t, std::span<const std::uint8_t>,
                                             std::span<std::uint8_t> in) noexcept {
    for (std::uint8_t& byte : in)
      byte = 1;
    return {};
  }
  std::expected<void, wire_error> transfer(const wire_config&, std::span<const std::uint8_t>,
                                           std::span<std::uint8_t> in) noexcept {
    return write_read(0, {}, in);
  }
};

} // namespace

extern "C" std::uint32_t vtr_freestanding_i2c_immediate(vtr::exec::executor& time) {
  static vtr::fixed_buffer_pool<16, 2> buffers;
  static waiting_wires wires;
  i2c::immediate bus(wires, 100'000);
  auto memory = i2c::chip_at(bus, buffers, 0x50, 100'000);
  return memory ? vtr::exec::run(time, count_in(time, *memory), bus) : 0;
}

extern "C" bool vtr_freestanding_spi_immediate() {
  static vtr::fixed_buffer_pool<16, 2> buffers;
  static waiting_wires wires;
  spi::immediate bus(wires);
  auto flash = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 1'000'000});
  return flash && vtr::exec::run(there(*flash), bus);
}

extern "C" std::uint32_t vtr_freestanding_i2c(vtr::exec::executor& time) {
  static vtr::fixed_buffer_pool<16, 2> buffers;
  static i2c::sim::controller<1> bus;
  auto memory = i2c::chip_at(bus, buffers, 0x50, 100'000);
  return memory ? vtr::exec::run(time, count_in(time, *memory), bus) : 0;
}

extern "C" bool vtr_freestanding_spi() {
  static vtr::fixed_buffer_pool<16, 2> buffers;
  static spi::sim::controller<1> bus;
  auto flash = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 1'000'000});
  return flash && vtr::exec::run(there(*flash), bus);
}

extern "C" bool vtr_freestanding_gpio(vtr::exec::executor& time) {
  static vtr::gpio::sim::bank<8> pins;
  auto pin = pins.take_input<4>(vtr::gpio::pull::up);
  return pin && vtr::exec::run(time, pressed(time, *pin), pins);
}

extern "C" bool vtr_freestanding_adc() {
  static vtr::adc::samples<8> memory;
  static vtr::adc::sim::converter<1> converter;
  auto input = converter.attach(0);
  return input && vtr::exec::run(above_half(*input, memory), converter);
}

// Rate and part as an application has them, at run time.
extern "C" std::uint32_t vtr_freestanding_pwm(double hertz, double part) {
  static vtr::pwm::sim::controller<1> timer;
  auto output = timer.attach(0);
  const auto wanted = output ? output->quantize(vtr::pwm::duty(hertz, part))
                             : vtr::pwm::result<vtr::pwm::waveform>{};
  return wanted ? wanted->duty_ns : 0;
}
