// The bench of the examples: the USB of a Raspberry Pi 3B as models, with the network chip on the
// board's hub, and a PC that sleeps at the other end of the cable. Time is simulated.
#pragma once

#include "wake.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/lan95xx/testing/sim_lan95xx.hpp> // the model: only a bench needs it
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>

// A PC that sleeps until somebody calls it, and says hello `starts_in` later.
struct sleeping_pc {
  vtr::sim::world& world;
  vtr::lan95xx::testing::lan95xx_model& chip;
  vtr::io::mac_address address{{0x02, 0, 0, 0, 0, 0x4d}};
  vtr::time::duration starts_in = vtr::time::seconds(3);
  bool called = false;
  std::vector<vtr::usb::testing::bytes> heard{}; // every frame that the card has sent

  bool poll() {
    const auto frames = std::exchange(chip.from_host, {});
    for (const auto& frame : frames) {
      heard.push_back(frame);
      if (!called && calls_me(frame)) {
        called = true;
        world.after(starts_in, [this] { say_hello(); });
      }
    }
    return !frames.empty();
  }

private:
  bool calls_me(std::span<const std::byte> frame) const {
    std::array<std::byte, 16 * 6> name{};
    for (std::size_t i = 0; i < 16; ++i)
      vtr::ethernet::store_mac(&name[6 * i], address);
    return !std::ranges::search(frame, name).empty();
  }
  void say_hello() {
    vtr::usb::testing::bytes hello(60);
    vtr::ethernet::write(hello, {vtr::io::mac_address::broadcast(), address, 0x0800});
    chip.to_host.push_back(std::move(hello));
  }
};

struct bench {
  using usb_host = vtr::usb::testing::sim_host;

  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::usb::testing::hub_model hub{5};
  // As a Pi's chip, it has no address of its own.
  vtr::lan95xx::testing::lan95xx_model chip{
      {.eeprom_mac = vtr::io::mac_address::broadcast(), .bulk_packet = 512}};
  vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  usb_host usb;
  network_socket<usb_host> socket{usb, loop, buffers};
  sleeping_pc pc{.world = world, .chip = chip};

  bench() {
    chip.speed = hub.speed = vtr::usb::speed::high;
    hub.plug(1, &chip);
    usb.attach(&hub);
  }
  ~bench() { usb.shutdown(); }
  void run(vtr::task<void> work) { vtr::exec::run(loop, std::move(work), world, usb, pc); }
};
