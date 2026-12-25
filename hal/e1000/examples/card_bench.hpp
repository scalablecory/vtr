// The bench of the examples: the register model of a card, a cable to a router that answers, and a
// clock that is only a number.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/e1000/e1000e.hpp>
#include <vtr/e1000/testing/sim_nic.hpp> // the model: only a bench needs it
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/address.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace e1000 = vtr::e1000;
using nic = e1000::testing::sim_nic<e1000::e1000e_chip>;

constexpr auto home_router = vtr::io::ipv4_address::from_octets(192, 168, 1, 1);

// Time on the bench. The loop calls `wait` when there is nothing to do until the next timer, and
// it is that late at once. Without a timer, `until` is instant::max(). With something to do, each
// turn of the loop takes a microsecond.
struct bench_clock {
  vtr::time::instant time{};
  vtr::time::instant now() const noexcept { return time; }
  bool poll() noexcept {
    time += vtr::time::microseconds(1);
    return false;
  }
  void wait(vtr::time::instant until) noexcept {
    if (until != vtr::time::instant::max() && until > time)
      time = until;
  }
};

// The other end of the cable: a router that answers "who has 192.168.1.1?".
struct router_on_cable {
  nic& chip;
  bool answers = true;

  bool poll() {
    if (!answers || chip.sent.empty()) // switched off it leaves the frames in `sent`
      return false;
    const auto frame = std::move(chip.sent.front());
    chip.sent.pop_front();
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
    (void)chip.deliver(back);
  }
};

// A program's side of the card.
struct bench {
  using driver = e1000::e1000e_device<nic::space::bus_type, e1000::testing::host_dma>;

  nic& chip;
  e1000::testing::host_dma& dma;
  router_on_cable cable{chip};
  alignas(128) std::array<std::byte, driver::memory_needed(256, 256)> rings{};
  vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  bench_clock clock{};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  driver card{}; // the last member, so that it stops the card before the others go

  auto start() { return card.init(chip.bus(), dma, rings, buffers, {}); }
  void run(vtr::task<void> work) { vtr::exec::run(loop, std::move(work), clock, cable, card); }
};
