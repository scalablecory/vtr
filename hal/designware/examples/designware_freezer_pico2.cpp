// The board's side of designware_freezer.hpp: a Raspberry Pi Pico 2, with the sensor's SDA on
// GPIO 2 and SCL on GPIO 3. Compiled for the chip by the build; it has not run on one.
#include "designware_freezer.hpp"

#include <array>
#include <optional>
#include <vtr/coro/detached.hpp>
#include <vtr/designware/i2c.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/timer.hpp>

bool watch_freezer(void (*show)(vtr::i2c::result<double>));

// guide: board
namespace rp = vtr::rp2350;
namespace i2c = vtr::i2c;
using registers = vtr::regs::mmio_bus<>;

constexpr std::uint32_t clock_hz = 150'000'000;

// The time, from a timer that counts the 150 MHz clock.
struct chip_clock {
  rp::timer<registers> timer{registers(rp::base::timer0)};
  vtr::time::instant now() noexcept {
    return {static_cast<std::int64_t>(timer.count() * 20 / 3)}; // in nanoseconds
  }
};

vtr::task<void> keep(vtr::task<i2c::result<double>> work,
                     std::optional<i2c::result<double>>& out_now) {
  out_now = co_await std::move(work);
}

// Shows the temperature every minute. Returns false if the chip does not start.
bool watch_freezer(void (*show)(i2c::result<double>)) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb),
                                resets});
  if (!clocks.start(rp::plan_12mhz) || // from the board's 12 MHz crystal
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::i2c1)))
    return false;
  chip_clock clock;
  clock.timer.set_source(rp::timer<registers>::source::clk_sys);

  rp::gpio<registers> pins(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_i2c_lines wires(pins, 2, 3); // SDA, SCL
  wires.to_i2c();
  vtr::designware::i2c_controller bus(registers(rp::base::i2c1), clock,
                                      {.clock_hz = clock_hz, .fifo_depth = 16}, wires);
  if (!bus.start())
    return false;
  auto sensor = bus.attach({.address = i2c::address::seven(0x48), .max_hz = 400'000});
  if (!sensor)
    return false;

  static std::array<std::byte, 3> storage;
  while (true) {
    const auto next = clock.now() + vtr::time::seconds(60);
    std::optional<i2c::result<double>> now; // empty until the task has ended
    if (!vtr::start_detached(keep(freezer::ask(*sensor, vtr::lease::borrow(storage)), now)))
      return false; // no memory for the task
    while (!now.has_value())
      bus.poll();
    show(*now);
    while (clock.now() < next) {
    }
  }
}
// guide: end
