// The bodies of the member functions of card.hpp's virtio::card. Their declarations and contracts
// are in `../card.hpp`, which includes this file at its end.
#pragma once

#include <vtr/virtio/card.hpp>

namespace vtr::virtio {

namespace detail {

[[noreturn, gnu::cold, gnu::noinline]] inline void raise_card_start_failure(init_error why) {
  switch (to_errc(why)) {
  case vtr::errc::unsupported:
    vtr::raise<vtr::invalid_argument>(why);
  case vtr::errc::no_space:
    vtr::raise<vtr::out_of_space>(why);
  default:
    vtr::raise<vtr::io_failure>(why);
  }
}

} // namespace detail

template <class Pc, io::timer_service T>
void card<Pc, T>::start(std::optional<pci::address> place, card_options options) {
  shutdown();
  place_ = place;
  if (!place)
    vtr::raise<vtr::io_failure>(card_error::nobody);
  using found = typename function_type::found;
  switch (function_.open(*place, is_card)) {
  case found::ready:
    break;
  case found::absent:
    vtr::raise<vtr::io_failure>(pci::open_error::absent);
  case found::unusable:
    vtr::raise<vtr::invalid_argument>(card_error::no_registers);
  case found::silent:
    vtr::raise<vtr::io_failure>(init_error::reset_timeout);
  }
  const auto& line = options.interrupt;
  by_interrupt_ = line.has_value();
  if (line && !function_.registers.set_msix(0, *line))
    vtr::raise<vtr::invalid_argument>(card_error::no_interrupts);
  const auto rings = function_.take_memory(device_type::memory_needed(max_queue));
  if (rings.empty())
    vtr::raise<vtr::out_of_space>(card_error::no_memory);
  function_.begin_dma();
  if (const auto started = device_.init(function_.registers, pc_->dma(), rings, *buffers_,
                                        {.rx_vector = line ? std::uint16_t{0} : no_vector});
      !started) {
    device_.shutdown();
    function_.end();
    detail::raise_card_start_failure(started.error());
  }
  look_at_ = timers_->now() + look_period;
}

template <class Pc, io::timer_service T>
void card<Pc, T>::shutdown() noexcept {
  device_.shutdown();
  function_.end();
}

template <class Pc, io::timer_service T>
bool card<Pc, T>::poll() noexcept {
  bool any = device_.poll();
  if (!device_.ready())
    return any;
  const time::instant now = timers_->now();
  if (now < look_at_)
    return any;
  look_at_ = now + look_period;
  if ((function_.registers.status() & status::needs_reset) != 0) {
    (void)device_.link_changed(); // which stops it, and io::link_change sees that it is not ready
    function_.end_dma();
    any = device_.poll() || any; // and this tells the receive that waits
  }
  return any;
}

template <class Pc, io::timer_service T>
time::instant card<Pc, T>::next_deadline() noexcept {
  if (device_.receive_ends())
    return timers_->now();
  if (!device_.ready() || !device_.receiving())
    return time::instant::max();
  return by_interrupt_ ? look_at_ : timers_->now() + poll_period;
}

} // namespace vtr::virtio
