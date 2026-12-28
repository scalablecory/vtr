// The bodies of serial_port.hpp's serial_port. Its declaration and contracts are in
// `../serial_port.hpp`, which includes this file at its end.
#pragma once

#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/raspberry_pi/serial_port.hpp>

namespace vtr::raspberry_pi {

template <class Board>
void serial_port<Board>::start(serial::line_rules rules) {
  shutdown();
  (void)board_->check();
  const auto clock_hz = board_->firmware().clock_rate(bcm2835::clock_id::uart);
  if (!clock_hz)
    detail::raise_firmware(clock_hz.error());

  // The receiver is at the header alone, before the UART listens: the firmware has it at the
  // Bluetooth radio. At rest the line is high, also with nothing plugged in.
  bcm2835::gpio_bank<typename Board::registers> pins(board_->at(block::pins));
  (void)bcm2835::route(pins, bcm2835::pin_groups::uart0_bluetooth_off); // refuses a pin over 53
  (void)bcm2835::route(pins, bcm2835::pin_groups::uart0);
  constexpr std::uint32_t receives = 15;
  (void)pins.configure_pad(gpio::dynamic_index{receives}, {.pull = gpio::pull::up});

  if (*clock_hz == 0 || !this->uart().open(*clock_hz, baud_))
    vtr::raise<vtr::invalid_argument>(serial_error::baud_rate);
  port_type::start(rules);
  detail::take_seat(*board_, seat_, *this, serial_interrupt);
}

template <class Board>
time::instant serial_port<Board>::next_deadline() const noexcept {
  const time::instant due = port_type::next_deadline();
  if (!this->listening())
    return due;
  // In the middle of a line twice as often: looks that lie a pause apart would make one of it.
  const bool in_a_line = due != time::instant::max();
  const time::instant look = board_->clock().now() + (in_a_line ? look_period / 2 : look_period);
  return due < look ? due : look;
}

} // namespace vtr::raspberry_pi
