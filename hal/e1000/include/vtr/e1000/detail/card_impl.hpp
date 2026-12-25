// What card.hpp's e1000::card is made of: the waits that it gives its nic_device, and the bodies
// of its member functions. Their declarations and contracts are in `../card.hpp`, which includes
// this file at its end.
#pragma once

#include <vtr/e1000/card.hpp>

namespace vtr::e1000 {

namespace detail {

[[noreturn, gnu::cold, gnu::noinline]] inline void raise_start_failure(init_error why) {
  switch (to_errc(why)) {
  case vtr::errc::invalid_argument:
    vtr::raise<vtr::invalid_argument>(why);
  case vtr::errc::no_space:
    vtr::raise<vtr::out_of_space>(why);
  default:
    vtr::raise<vtr::io_failure>(why);
  }
}

// nic_device's waits with a clock: a count of looks is as many microseconds, and both bound the
// wait, so that it also ends where the clock stands still (on the bench) or a look takes long
// (under a hypervisor). It has the function too, which starts the card's DMA once the card was
// reset, and ends it when the card does not.
template <class Opened, io::timer_service T, class Card>
struct clocked_waits {
  static constexpr bool ends_dma = true;
  using owner = Card;

  T* timers = nullptr;
  Opened function{};

  template <class Done>
  bool until(std::uint32_t polls, Done done) noexcept {
    const time::instant latest = timers->now() + time::microseconds(polls);
    for (std::uint32_t i = 0; i < polls; ++i) {
      const bool last = timers->now() >= latest; // before the look, which so is the last one
      if (done())
        return true;
      if (last)
        return false;
    }
    return false;
  }
  void begin_dma() noexcept { function.start_dma(); }
  void end_dma() noexcept { function.stop_dma(); }
};

} // namespace detail

template <class Chip, class Pc, io::timer_service T>
void card<Chip, Pc, T>::start(std::optional<pci::address> place, card_options options) {
  shutdown();
  if (place != place_)
    before_ = {};
  place_ = place;
  if (!place)
    vtr::raise<vtr::io_failure>(card_error::nobody);
  auto& function = dev_.around_.function;
  function = pc_->open(
      *place, {.bar = 0, .least = register_bytes, .most = register_bytes, .before = before_});
  before_ = function.bus();
  by_interrupt_ = options.interrupt.has_value();
  // MSI-X alone: the chips are set up to route a frame to a vector, and both have the table.
  if (by_interrupt_ && pc_->send_interrupts(*place, options.interrupt->address,
                                            options.interrupt->data) != pci::interrupt_kind::msix)
    vtr::raise<vtr::invalid_argument>(card_error::no_interrupts);

  auto* const memory = static_cast<std::byte*>(alloc::pages::allocate(ring_bytes, ring_align));
  if (memory == nullptr)
    vtr::raise<vtr::out_of_space>(card_error::no_memory);
  rings_ = {memory, ring_bytes};
  const auto started = dev_.init(function, pc_->dma(), rings_, *buffers_,
                                 {.rx_vector = by_interrupt_ ? std::uint16_t{0} : no_vector});
  if (!started) {
    const bool gone = function.template read<std::uint32_t>(reg::status::offset) == removed_status;
    shutdown();
    if (gone)
      vtr::raise<vtr::io_failure>(pci::open_error::absent);
    detail::raise_start_failure(started.error());
  }
  look_at_ = timers_->now() + status_period;
}

template <class Chip, class Pc, io::timer_service T>
void card<Chip, Pc, T>::shutdown() noexcept {
  if (rings_.empty())
    return; // and the function is left alone: another driver may have it by now
  dev_.shutdown();
  dev_.around_.function.stop_dma();
  alloc::pages::deallocate(rings_.data(), rings_.size(), ring_align);
  rings_ = {};
}

template <class Chip, class Pc, io::timer_service T>
bool card<Chip, Pc, T>::look() noexcept {
  look_at_ = timers_->now() + status_period;
  const auto& function = dev_.around_.function;
  if (function.template read<std::uint32_t>(reg::status::offset) == removed_status) {
    ++dev_.stats_.removals;
  } else if ((function.template read<std::uint32_t>(reg::rctl::offset) & bits::rctl_en) != 0) {
    return true; // and what the cable does is link_changed()'s to tell
  } else {
    dev_.around_.end_dma(); // it was reset, and nobody knows by whom or to what end
  }
  dev_.failed_ = true;
  dev_.ready_ = false;
  dev_.link_up_ = false;
  return false;
}

template <class Chip, class Pc, io::timer_service T>
io::outcome<void> card<Chip, Pc, T>::try_transmit(vtr::lease frame) {
  auto sent = dev_.try_transmit(std::move(frame));
  if (!sent && !look())
    io::raise_packet_failure(io::error::io_failure);
  return sent;
}

template <class Chip, class Pc, io::timer_service T>
bool card<Chip, Pc, T>::poll() noexcept {
  bool any = dev_.poll();
  if (dev_.ready() && (dev_.waiter_ != nullptr || dev_.tx_in_flight() != 0) &&
      timers_->now() >= look_at_ && !look())
    any = dev_.poll() || any; // which tells the receive that waits
  return any;
}

template <class Chip, class Pc, io::timer_service T>
time::instant card<Chip, Pc, T>::next_deadline() noexcept {
  const bool waited_for = dev_.waiter_ != nullptr;
  if (waited_for && (!dev_.ready() || dev_.waiter_->canceled_))
    return timers_->now(); // the next poll ends the receive
  if (!dev_.ready() || (!waited_for && dev_.tx_in_flight() == 0))
    return time::instant::max();
  return by_interrupt_ ? look_at_ : timers_->now() + poll_period;
}

} // namespace vtr::e1000
