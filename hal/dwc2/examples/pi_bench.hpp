// The bench of the examples: a Raspberry Pi 3B's USB as models. The controller has one port, with
// the board's hub on it, whose sockets take the models of devices. Time is simulated.
#pragma once

#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/dwc2/splits.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp> // the model: only a bench needs it
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/sim_storage.hpp>

struct bench {
  using registers = vtr::dwc2::testing::sim_dwc2::space::bus_type;
  using driver = vtr::dwc2::host<vtr::dwc2::splits<registers>, vtr::dwc2::testing::host_dma>;

  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::dwc2::testing::host_dma memory_access;
  vtr::dwc2::testing::sim_dwc2 chip{memory_access};
  vtr::usb::testing::hub_model hub{5};
  vtr::paged_buffer_pool<> memory{2048};
  driver host;

  bench() {
    hub.speed = vtr::usb::speed::high; // as the board's
    hub.device_descriptor[6] = std::byte{1};
    chip.attach(&hub);
  }
  auto start() { return host.init(chip.bus(), memory_access); }
  void run(vtr::task<void> work) {
    // USB goes on eight times a millisecond, whether the program has something to do or not.
    struct {
      bench* on;
      bool poll() {
        on->world.wait(on->world.now() + vtr::time::microseconds(125));
        on->chip.step();
        return true;
      }
    } bus{this};
    vtr::exec::run(executor, std::move(work), world, bus, host);
  }
};
