// The bench of the examples: a Raspberry Pi 3B as a model, with the network chip on its hub, and a
// PC that sleeps at the other end of the cable. Time is simulated.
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
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/address.hpp>
#include <vtr/lan95xx/testing/sim_lan95xx.hpp> // the models: only a bench needs them
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/network_socket.hpp>
#include <vtr/raspberry_pi/testing/sim_pi.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>

// A PC that sleeps until somebody calls it, and says hello `starts_in` later.
struct sleeping_pc {
  vtr::sim::world& world;
  vtr::lan95xx::testing::lan95xx_model& chip;
  vtr::io::mac_address address{{0x02, 0, 0, 0, 0, 0x4d}};
  vtr::time::duration starts_in = vtr::time::seconds(3);
  bool called = false;
  std::vector<vtr::usb::testing::bytes> heard{}; // every frame that the Pi has sent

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
  using sim_pi = vtr::raspberry_pi::testing::sim_pi<vtr::sim::world>;
  using board_type = sim_pi::board_type;
  using usb_type = vtr::raspberry_pi::usb_port<board_type>;

  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  sim_pi pi{world};
  vtr::usb::testing::hub_model hub{5};
  // As a Pi's chip, it has no address of its own.
  vtr::lan95xx::testing::lan95xx_model chip{
      {.eeprom_mac = vtr::io::mac_address::broadcast(), .bulk_packet = 512}};
  sleeping_pc pc{.world = world, .chip = chip};
  vtr::exec::basic_interrupt_source<vtr::raspberry_pi::testing::interrupt_gate> interrupts{time};

  // The program's side.
  vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  board_type board{vtr::raspberry_pi::pi3, time, pi.board()};
  usb_type usb{board};
  vtr::raspberry_pi::network_socket<usb_type, board_type, vtr::exec::executor> network{
      usb, board, time, buffers};

  bench() {
    chip.speed = hub.speed = vtr::usb::speed::high;
    hub.plug(1, &chip);
    pi.usb.attach(&hub);
    pi.bind(vtr::raspberry_pi::usb_interrupt, interrupts, 0);
    usb.start();
    network.start(); // asks the firmware for the Pi's own address
  }
  ~bench() { usb.shutdown(); }
  void run(vtr::task<void> work) {
    vtr::exec::on_line usb_line(interrupts, 0, usb);
    vtr::exec::run(time, with_network(usb, network, time, buffers, std::move(work)), world, pi,
                   interrupts, usb_line, pc);
  }
};
