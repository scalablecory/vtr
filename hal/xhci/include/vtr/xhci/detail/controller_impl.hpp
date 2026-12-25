// The bodies of controller.hpp's xhci::controller. Its declaration and contracts are in
// `../controller.hpp`, which includes this file at its end.
#pragma once

#include <algorithm>
#include <vtr/xhci/controller.hpp>

namespace vtr::xhci {

namespace detail {

[[noreturn, gnu::cold, gnu::noinline]] inline void raise_start_failure(init_error why) {
  switch (to_errc(why)) {
  case vtr::errc::unsupported:
    vtr::raise<vtr::invalid_argument>(why);
  case vtr::errc::no_space:
    vtr::raise<vtr::out_of_space>(why);
  default:
    vtr::raise<vtr::io_failure>(why);
  }
}

// How much of its BAR is mapped, if it is so large. The specification sets no bound; the
// controllers of PCs have 64 KiB.
inline constexpr std::uint64_t most_registers = 1024 * 1024;

} // namespace detail

template <class Pc, io::timer_service T>
void controller<Pc, T>::start(std::optional<place_type> place, controller_options options) {
  shutdown();
  const auto before = place == place_ ? function_.bus() : decltype(function_.bus()){};
  place_ = place;
  if (!place)
    vtr::raise<vtr::io_failure>(controller_error::nobody);
  function_ = pc_->open(
      *place, {.bar = 0, .least = cap::bytes, .most = detail::most_registers, .before = before});
  by_interrupt_ = options.interrupt.has_value();
  if (by_interrupt_) {
    const auto how =
        pc_->send_interrupts(*place, options.interrupt->address, options.interrupt->data);
    if (how == decltype(how)::none)
      vtr::raise<vtr::invalid_argument>(controller_error::no_interrupts);
  }
  const auto started = host_.init(function_, function_.size(), pc_->dma(),
                                  time::clock_ref(*timers_), [this]() noexcept {
                                    on_ = true;
                                    function_.start_dma();
                                  });
  if (!started) {
    end_dma();
    detail::raise_start_failure(started.error());
  }
}

template <class Pc, io::timer_service T>
void controller<Pc, T>::shutdown() noexcept {
  host_.shutdown();
  end_dma();
}

template <class Pc, io::timer_service T>
void controller<Pc, T>::end_dma() noexcept {
  if (!on_)
    return; // and the function is left alone: another driver may have it by now
  on_ = false;
  function_.stop_dma();
  host_.dma_ended();
}

template <class Pc, io::timer_service T>
bool controller<Pc, T>::poll() noexcept {
  const bool any = host_.poll();
  if (!on_ || host_.ready())
    return any;
  end_dma(); // it has stopped by itself
  return true;
}

template <class Pc, io::timer_service T>
time::instant controller<Pc, T>::next_deadline() noexcept {
  const time::instant due = host_.next_due();
  if (!host_.ready() || host_.running() == 0)
    return due;
  return std::min(due, timers_->now() + (by_interrupt_ ? status_period : poll_period));
}

} // namespace vtr::xhci
