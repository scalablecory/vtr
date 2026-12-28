// The bodies of usb_port.hpp's usb_port. Its declaration and contracts are in `../usb_port.hpp`,
// which includes this file at its end.
#pragma once

#include <vtr/raspberry_pi/usb_port.hpp>

namespace vtr::raspberry_pi {

template <class Board>
void usb_port<Board>::start() {
  shutdown();
  (void)board_->check();
  const auto powered = board_->firmware().set_power_domain(bcm2835::power_device::usb_hcd, true);
  const auto started = this->init(board_->at(block::usb), board_->dma());
  if (started) { // whatever the firmware says of the power
    detail::take_seat(*board_, seat_, *this, usb_interrupt);
    return;
  }
  switch (started.error()) {
  case dwc2::init_error::no_device:
    if (!powered)
      detail::raise_firmware(powered.error());
    vtr::raise<vtr::io_failure>(started.error());
  case dwc2::init_error::reset_timeout:
  case dwc2::init_error::mode_timeout:
    vtr::raise<vtr::io_failure>(started.error());
  case dwc2::init_error::unsupported:
  case dwc2::init_error::no_memory:
    break;
  }
  vtr::raise<vtr::invalid_argument>(started.error());
}

template <class Board>
time::instant usb_port<Board>::next_deadline() noexcept {
  return this->running() == 0 ? time::instant::max() : board_->clock().now() + look_period;
}

} // namespace vtr::raspberry_pi
