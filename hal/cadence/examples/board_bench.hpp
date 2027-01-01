// The bench of the examples: the register model of the network controller with its PHY, a cable to
// some machines that answer, and a clock that is only a number.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vtr/cadence/gem.hpp>
#include <vtr/cadence/testing/sim_gem.hpp> // the model: only a bench needs it
#include <vtr/coro/task.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

constexpr auto home = vtr::io::ipv4_address::from_octets(192, 168, 1, 0);

// Time on the bench. The loop calls `wait` when there is nothing to do until the next timer, and
// it is that late at once. With something to do, each turn of the loop takes a microsecond.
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

// The other end of the cable: machines that answer "who has this address?" for their own.
struct machines_on_cable {
  vtr::cadence::testing::sim_gem& chip;
  std::vector<std::uint8_t> hosts{}; // the last number of each address

  bool poll() {
    if (chip.sent.empty())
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
    if (!asked || asked->op != ethernet::arp_op::request)
      return;
    const std::uint8_t host = asked->target_ip.octet(3);
    if (std::ranges::find(hosts, host) == hosts.end())
      return;
    const vtr::io::mac_address mine{{0x02, 0, 0, 0, 0, host}};
    std::array<std::byte, 60> back{};
    ethernet::write(back, {asked->sender_mac, mine, ethernet::type_arp});
    ethernet::write_arp(
        std::span(back).subspan(ethernet::header_size),
        {ethernet::arp_op::reply, mine, asked->target_ip, asked->sender_mac, asked->sender_ip});
    (void)chip.deliver(back);
  }
};

// A program's side of the controller.
struct bench {
  using driver = vtr::cadence::gem_device<vtr::cadence::testing::sim_gem::space::bus_type,
                                          vtr::cadence::testing::host_dma>;

  vtr::cadence::testing::sim_gem& chip;
  vtr::cadence::testing::host_dma& dma;
  machines_on_cable cable{chip};
  alignas(64) std::array<std::byte, driver::memory_needed(256, 256)> rings{};
  vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  bench_clock clock{};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  driver card{}; // the last member, so that it stops the controller before the others go

  auto start() { return card.init(chip.bus(), dma, rings, buffers, loop, {}); }
  void run(vtr::task<void> work) { vtr::exec::run(loop, std::move(work), clock, cable, card); }
};
