// The rangefinder's board side on an RP2350 (a Raspberry Pi Pico 2 has one): the clocks, the
// SPI block, a delay, the laser's pin, and the same function as on the bench. Compiled for
// the chip by the build; it has not run on one.
#include "sciosense_range.hpp"

#include <array>
#include <cstdint>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/spi.hpp>
#include <vtr/rp2350/timer.hpp>

bool rangefinder(void (*show)(std::expected<double, const char*>));

// guide: board
namespace rp = vtr::rp2350;
namespace as6500 = vtr::sciosense::as6500;
using registers = vtr::regs::mmio_bus<>;

constexpr std::uint32_t clock_hz = 150'000'000;

// The delay a driver asks for: a timer that counts the 150 MHz clock.
struct timer_delay {
  rp::timer<registers>* timer;
  void wait_us(std::uint32_t us) noexcept {
    const auto end = timer->count() + std::uint64_t{us} * (clock_hz / 1'000'000);
    while (timer->count() < end) {
    }
  }
};

// Measures ten times a second. The converter's data output is on GPIO 8, its select on 9,
// clock on 10 and data input on 11; GPIO 14 fires the laser. Returns false when the board or
// the converter does not start.
bool rangefinder(void (*show)(std::expected<double, const char*>)) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb),
                                resets});
  if (!clocks.start(rp::plan_12mhz) || // from the board's 12 MHz crystal
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::spi1)))
    return false;

  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  timer_delay delay{&timer};

  rp::gpio<registers> pins(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_chip_selects<registers, 1> selects(pins, {9});
  if (!pins.output(14, false) || !selects.open() || !pins.configure(8, rp::function::spi) ||
      !pins.configure(10, rp::function::spi) || !pins.configure(11, rp::function::spi))
    return false;
  rp::spi_master controller(registers(rp::base::spi1), resets, rp::block_reset::spi1, selects,
                            clock_hz);
  if (!controller.open())
    return false;

  vtr::serial_bus::spi_device bus(
      controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});
  as6500::tdc tdc(bus, delay);
  if (!tdc.start({.stops = 0b0011, .rstidx_pin = false})) // STOP1 and STOP2; RSTIDX not used
    return false;
  while (true) {
    show(distance(tdc, delay, [&] {
      pins.write(14, true);
      delay.wait_us(1);
      pins.write(14, false);
    }));
    delay.wait_us(100'000);
  }
}
// guide: end
