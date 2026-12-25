// The bench of the examples: the register model of an xHCI controller with eight ports, 1 to
// 4 of USB 3 and 5 to 8 of USB 2, and simulated time.
#pragma once

#include <array>
#include <cstddef>
#include <utility>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/sim_storage.hpp>
#include <vtr/xhci/testing/sim_xhci.hpp> // the model: only a bench needs it
#include <vtr/xhci/xhci.hpp>

struct bench {
  using driver =
      vtr::xhci::host<vtr::xhci::testing::sim_xhci::bus_type, vtr::xhci::testing::host_dma>;

  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::xhci::testing::host_dma memory_access;
  vtr::xhci::testing::sim_xhci chip{memory_access};
  driver controller;

  auto start() {
    return controller.init(chip.bus(), chip.window, memory_access, vtr::time::clock_ref(clock));
  }
  void run(vtr::task<void> work) {
    struct {
      vtr::xhci::testing::sim_xhci* chip;
      bool poll() noexcept { return chip->step(); }
    } moves{&chip};
    vtr::exec::run(executor, std::move(work), world, moves, controller);
  }
};

// The controller writes in here by itself, so it is never destroyed.
alignas(64) inline constinit std::array<std::byte, 4096> usb_memory{};
