// The bodies of card_slot.hpp's card_slot. Its declaration and contracts are in
// `../card_slot.hpp`, which includes this file at its end.
#pragma once

#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>

namespace vtr::raspberry_pi {

template <class Board>
void card_slot<Board>::start() {
  shutdown();
  (void)board_->check();
  const auto clock_hz = board_->firmware().clock_rate(bcm2835::clock_id::emmc);
  if (!clock_hz)
    detail::raise_firmware(clock_hz.error());
  if (*clock_hz == 0)
    vtr::raise<vtr::invalid_argument>(slot_error::no_clock);

  bcm2835::gpio_bank<typename Board::registers> pins(board_->at(block::pins));
  (void)bcm2835::route(pins, bcm2835::pin_groups::card_sdhci); // refuses only a pin over 53

  // The controller's capabilities read 0, and nothing is wired to its card detect.
  const auto started = this->init(board_->at(block::card), board_->clock(),
                                  {.base_clock_hz = *clock_hz, .card_detect_broken = true});
  if (started) {
    detail::take_seat(*board_, seat_, *this, card_interrupt);
    return;
  }
  if (started.error() == sdhci::init_error::reset_timeout)
    vtr::raise<vtr::io_failure>(started.error());
  vtr::raise<vtr::invalid_argument>(started.error());
}

template <class Board>
time::instant card_slot<Board>::next_deadline() noexcept {
  if (!this->has_requests())
    return time::instant::max();
  return board_->clock().now() + (this->waits_for_card() ? busy_period : look_period);
}

} // namespace vtr::raspberry_pi
