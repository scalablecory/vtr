// The clock chip's board side on an RP2350 (a Raspberry Pi Pico 2 has one): the clocks, the
// I2C block, a delay, and the same driver as on the bench. Compiled for the chip by the
// build; it has not run on one.
#include <cstdint>
#include <span>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/skyworks/si534x.hpp>

namespace si534x = vtr::skyworks::si534x;

bool start_clock(std::span<const si534x::reg_write> plan);

namespace {

namespace rp = vtr::rp2350;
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

} // namespace

// guide: board
// Brings the Si5340 up. SDA is on GPIO 2 and SCL on GPIO 3, at the chip's fastest, 400 kHz.
bool start_clock(std::span<const si534x::reg_write> plan) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb), resets,
                                registers(rp::base::rosc)});
  if (!clocks.start(rp::plan_12mhz) || // from the board's 12 MHz crystal
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::i2c1)))
    return false;

  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  timer_delay delay{&timer};
  rp::gpio<registers> pins(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::i2c_master controller(registers(rp::base::i2c1), resets, rp::block_reset::i2c1,
                            rp::gpio_i2c_lines(pins, 2, 3), delay, clock_hz, 400'000);
  if (!controller.open())
    return false;

  // From here on, as on the bench.
  vtr::serial_bus::i2c_device bus(controller, si534x::i2c_address(0, 0));
  si534x::synth chip(bus, delay);
  return chip.bring_up(plan) && chip.enable_outputs(true);
}
// guide: end
