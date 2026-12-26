// What the network of an operating system has to pass on that system itself, over the loopback
// interface: the contract suite (vtr/net/testing/network_contract.hpp), and what every such
// network has beside the concept. For the tests of net-linux and net-windows, which give what
// only a system's own calls can tell.
#pragma once

#include <concepts>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/io/address.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/testing/network_contract.hpp>

namespace vtr::net::testing {

inline constexpr io::ipv6_address loopback6 = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
inline constexpr io::ipv6_address loopback4 =
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));

// The contract suite's fixture over a Network of its own that reaches itself at `at`.
template <network Network>
struct loopback_fixture {
  explicit loopback_fixture(io::ipv6_address at)
      : own(at), closed(net.listen({at, 0}).local_endpoint().port()) {}
  Network& network() { return net; }
  io::ipv6_address own_address() const { return own; }
  std::uint16_t closed_port() const { return closed; }
  // A case that hangs ends with the test's own limit.
  bool run(task<void> work) {
    exec::run(net.loop(), std::move(work), net);
    return true;
  }
  Network net;
  io::ipv6_address own;
  std::uint16_t closed; // free a moment ago
};

// Runs the whole suite at `at`, and prints what did not hold.
template <network Network>
bool passes_suite(io::ipv6_address at) {
  bool all = true;
  for (const char* name : network_case_names) {
    loopback_fixture<Network> tried(at);
    const auto got = run_network_case(tried, name);
    if (!got.ok())
      std::printf("%s: line %d: %s\n", got.suite_case, got.line, got.expr);
    all &= got.ok();
  }
  return all;
}

// Whether `goes_at_once(stream)`, which asks the system for Nagle's algorithm, holds for both
// ends of a connection.
template <network Network, std::predicate<const typename Network::stream_type&> Ask>
task<bool> both_ends(Network& net, Ask goes_at_once) {
  auto door = net.listen({loopback6, 0});
  auto to = co_await net.connect(door.local_endpoint());
  auto from = co_await door.accept();
  co_return to&& from&& goes_at_once(*to) && goes_at_once(*from);
}

// Whether the network's time of day is the C++ library's, within a minute.
template <network Network>
bool has_the_time() {
  Network net;
  const auto now = static_cast<long long>(std::time(nullptr)) * 1000; // of the second begun
  const auto seen = static_cast<long long>(net.wall_clock().unix_ms());
  return seen - now >= -1000 && seen - now < 60'000;
}

} // namespace vtr::net::testing
