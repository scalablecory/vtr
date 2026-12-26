// This system's network against the suite for networks, on the loopback interface, and what it
// knows of the system. Systems that give none are in net_linux_start_test.cpp.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

constexpr io::ipv6_address loopback6 = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
constexpr io::ipv6_address loopback4 =
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));

struct fixture {
  explicit fixture(io::ipv6_address at)
      : own(at), closed(net.listen({io::ipv6_address::any(), 0}).local_endpoint().port()) {}
  net::system_network& network() { return net; }
  io::ipv6_address own_address() const { return own; }
  std::uint16_t closed_port() const { return closed; }
  // A case that hangs ends with the test's own limit.
  bool run(task<void> work) {
    exec::run(net.loop(), std::move(work), net);
    return true;
  }
  net::system_network net;
  io::ipv6_address own;
  std::uint16_t closed; // free a moment ago
};

bool passes(io::ipv6_address at) {
  bool all = true;
  for (const char* name : net::testing::network_case_names) {
    fixture tried(at);
    const auto got = net::testing::run_network_case(tried, name);
    if (!got.ok())
      std::printf("%s: line %d: %s\n", got.suite_case, got.line, got.expr);
    all &= got.ok();
  }
  return all;
}

} // namespace

TEST_CASE("net linux: the system's network passes the suite, over IPv6 and over IPv4") {
  CHECK(passes(loopback6));
  CHECK(passes(loopback4));
}

TEST_CASE("net linux: the time is the system's") {
  net::system_network net;
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  const auto seen = static_cast<long long>(net.wall_clock().unix_ms());
  CHECK(seen - now >= 0);
  CHECK(seen - now < 60'000);
}
