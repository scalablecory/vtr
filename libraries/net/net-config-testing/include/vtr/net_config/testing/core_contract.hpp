// The contract of net::network (vtr/net/testing/network_contract.hpp) on the network of each core
// of a machine, all of them at the same time:
//
//   std::atomic<std::size_t> held = 0;
//   net::run_on_every_core(board, {.hostname = "lab"},
//                          [](auto&, core_contract& ran, auto& all) -> task<void> {
//                            all += ran.held;
//                            co_return;
//                          },
//                          net::one_each<core_contract>(), held);
//   CHECK_EQ(held.load(), board.cores() * std::size(network_case_names));
//
// Not for images.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/address.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// Runs the contract when a core begins, before its program. What fails is printed.
struct core_contract {
  explicit core_contract(auto& net) {
    struct fixture {
      decltype(net) on;
      auto& network() noexcept { return on; }
      io::ipv6_address own_address() noexcept { return *on.own_address(); }
      std::uint16_t closed_port() noexcept { return 7; }
      bool run(task<void> work) {
        work.handle().resume();
        const time::instant until = on.loop().now() + time::seconds(60);
        exec::event_loop(on.loop(), [&] { return work.done() || on.loop().now() > until; }, on);
        return work.done();
      }
    } fixed{net};
    const bool ready = fixed.run([](auto& on) -> task<void> {
      while (!on.own_address() || on.tcp_ip().ipv6_link_local().is_any())
        (void)co_await on.loop().sleep_for(time::milliseconds(100));
    }(net));
    if (!ready)
      return;
    for (const char* name : network_case_names) {
      const auto report = run_network_case(fixed, name);
      if (!report.ok())
        std::printf("core %zu: %s: line %d: %s\n", net.core().index(), name, report.line,
                    report.expr);
      held += report.ok() ? 1 : 0;
    }
  }
  std::size_t held = 0; // cases; none without an address
};

} // namespace vtr::net::testing
