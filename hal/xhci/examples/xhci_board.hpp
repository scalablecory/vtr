// What every board does with an xHCI controller that it has found and mapped.
#pragma once

#include "xhci_ports.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/exec/event_loop.hpp>

// guide: show
struct no_sleep { // the loop asks again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

// `registers` is where the image has mapped them, as device memory.
template <class Dma, class Clock>
bool show_on(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&)) {
  using bus = vtr::regs::mmio_bus<>;
  alignas(64) static std::array<std::byte, 4096> memory; // the controller writes here
  static Dma dma;                                        // how the controller sees memory
  static Clock clock;
  static vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static vtr::xhci::host<bus, Dma> controller;

  if (!controller.init(bus(registers), size, dma, vtr::time::clock_ref(clock)))
    return false;
  vtr::lease scratch = vtr::lease::borrow(memory);
  no_sleep idle;
  vtr::exec::run(executor, show_ports(controller, executor, scratch, show), idle, controller);
  return controller.ready();
}
// guide: end
