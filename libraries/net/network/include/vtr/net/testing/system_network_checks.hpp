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
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

inline constexpr io::ipv6_address loopback6 = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
inline constexpr io::ipv6_address loopback4 =
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));

// Both ends of a connection of the network to itself. The port of `from` is held for as long as
// it is open, and nobody listens on it.
template <network Network>
struct connection {
  typename Network::stream_type from, to;
};
template <network Network>
task<void> connect_to_itself(Network& net, io::ipv6_address at, connection<Network>* out) {
  auto door = net.listen({at, 0});
  auto from = co_await net.connect(door.local_endpoint());
  auto to = co_await door.accept();
  if (from && to)
    *out = {std::move(*from), std::move(*to)};
}

// The contract suite's fixture over a Network of its own that reaches itself at `at`.
template <network Network>
struct loopback_fixture {
  explicit loopback_fixture(io::ipv6_address at) : own(at) {
    exec::run(net.loop(), connect_to_itself(net, at, &held), net);
  }
  Network& network() { return net; }
  io::ipv6_address own_address() const { return own; }
  std::uint16_t closed_port() const { return held.from.local_endpoint().port(); }
  // A case that hangs ends with the test's own limit.
  bool run(task<void> work) {
    exec::run(net.loop(), std::move(work), net);
    return true;
  }
  Network net;
  io::ipv6_address own;
  connection<Network> held;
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

// Whether a connect to the unspecified address, [::] or 0.0.0.0 mapped, reaches this computer.
template <network Network>
task<bool> unspecified_is_here(Network& net) {
  auto door6 = net.listen({loopback6, 0});
  auto door4 = net.listen({loopback4, 0});
  const auto any4 = io::ipv6_address::mapped(io::ipv4_address{});
  auto six = co_await net.connect({io::ipv6_address{}, door6.local_endpoint().port()});
  auto four = co_await net.connect({any4, door4.local_endpoint().port()});
  co_return six&& four;
}

// How many of 100 listeners of `listens(at)`, kept open, have a number at which `net` can't open a
// UDP socket, while 2,000 UDP sockets are open at other numbers: so many that some would, by
// chance or in a row, if only TCP were asked for a free one. Nothing is sent.
template <network Network, class Listens>
int without_udp(Network& net, Listens listens) {
  const io::ipv6_endpoint any(loopback4, 0);
  std::vector<typename Network::socket_type> in_the_way;
  std::vector<decltype(listens(any))> doors;
  for (int i = 0; i < 2000; ++i)
    in_the_way.push_back(net.bind(any));
  int refused = 0;
  for (int i = 0; i < 100; ++i) {
    doors.push_back(listens(any));
    try {
      (void)net.bind(doors.back()->local_endpoint());
    } catch (const state_conflict&) {
      ++refused;
    }
  }
  return refused;
}

// What the connections of a burst share.
template <network Network>
struct burst_state {
  std::vector<typename Network::stream_type> open; // until all have ended
  int left;
  io::cancel_source ended;
};
template <network Network>
task<void> one_of_burst(Network& net, io::ipv6_endpoint to, burst_state<Network>& all) {
  try {
    if (auto made = co_await net.connect(to))
      all.open.push_back(std::move(*made));
  } catch (const failure& e) {
    std::printf("one of a burst: %s\n", e.what());
  }
  if (--all.left == 0)
    all.ended.request_cancel();
}
// How many of `count` connects at once reach a server of this computer that is busy for a moment
// before it accepts the first. More than a listener's backlog, some find it full.
template <network Network>
task<int> burst(Network& net, int count) {
  auto door = net.listen({loopback6, 0});
  burst_state<Network> all{{}, count, {}};
  for (int i = 0; i < count; ++i)
    net.loop().spawn(one_of_burst(net, door.local_endpoint(), all));
  (void)co_await net.loop().sleep_for(time::milliseconds(100));
  std::vector<typename Network::stream_type> taken;
  while (auto each = co_await door.accept(all.ended.token()))
    taken.push_back(std::move(*each));
  co_return static_cast<int>(all.open.size());
}

// Whether the network's time of day is the C++ library's, within a minute.
template <network Network>
bool has_the_time() {
  Network net;
  const auto now = static_cast<long long>(std::time(nullptr)) * 1000; // of the second begun
  const auto seen = static_cast<long long>(net.wall_clock().unix_ms());
  return seen - now >= -1000 && seen - now < 60'000;
}

// Whether its nanoseconds are of the same time as its milliseconds, and finer than a microsecond.
// Not while the system's clock is set back.
template <network Network>
bool has_fine_time() {
  Network net;
  bool fine = false;
  for (int i = 0; i < 100; ++i) {
    const std::uint64_t before = net.wall_clock().unix_ms();
    const std::uint64_t ns = net.wall_clock().unix_ns();
    const std::uint64_t after = net.wall_clock().unix_ms();
    if (ns / 1'000'000 < before || ns / 1'000'000 > after)
      return false;
    fine |= ns % 1000 != 0;
  }
  return fine;
}

} // namespace vtr::net::testing
