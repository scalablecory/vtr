// The bench of the examples: a simulated PC with a network card, whose cable goes to a router that
// answers, and simulated time.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/e1000/card.hpp>
#include <vtr/e1000/testing/sim_pc.hpp> // the PC: only a bench needs it
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/address.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/world.hpp>

namespace e1000 = vtr::e1000;
using simulated_pc = e1000::testing::sim_pc<e1000::e1000e_chip, vtr::sim::world>;

constexpr auto home_router = vtr::io::ipv4_address::from_octets(192, 168, 1, 1);

// The other end of the cable: a router that answers "who has 192.168.1.1?".
struct router_on_cable {
  simulated_pc& pc;
  bool answers = true;

  bool poll() {
    auto& sent = pc.card(0).sent;
    if (!answers || sent.empty()) // switched off it leaves the frames in `sent`
      return false;
    const auto frame = std::move(sent.front());
    sent.pop_front();
    answer(frame);
    return true;
  }

private:
  void answer(std::span<const std::byte> frame) {
    namespace ethernet = vtr::ethernet;
    const auto top = ethernet::parse(frame);
    if (!top || top->type != ethernet::type_arp)
      return;
    const auto asked = ethernet::parse_arp(frame.subspan(ethernet::header_size));
    if (!asked || asked->op != ethernet::arp_op::request || asked->target_ip != home_router)
      return;
    constexpr vtr::io::mac_address mine{{0x02, 0, 0, 0, 0, 0x01}};
    std::array<std::byte, 60> back{};
    ethernet::write(back, {asked->sender_mac, mine, ethernet::type_arp});
    ethernet::write_arp(std::span(back).subspan(ethernet::header_size),
                        {ethernet::arp_op::reply, mine, home_router, asked->sender_mac, {}});
    pc.wire(back);
  }
};

// A PC with a card in it, and a program's side of that card.
struct bench {
  bench() { pc.add(); }

  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  simulated_pc pc{world};
  router_on_cable router{pc};
  vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  e1000::e1000e_card<simulated_pc, vtr::exec::executor> card{pc, time, buffers};

  void run(vtr::task<void> work) { vtr::exec::run(time, std::move(work), world, pc, router, card); }
};
