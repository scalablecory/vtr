// What a private lookup computes, in time: the client and the server, with TLS at both ends and the
// network between them, which the program makes up and whose clock is a number.
#include <array>
#include <string>
#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/dns/over_tls.hpp>
#include <vtr/dns/testing/private_server.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using namespace vtr;

namespace {

constexpr std::string_view there = "192.0.2.53";

// Looks up `count` names in turn, 16 of them, which are more than a resolver keeps.
task<void> look_up(auto& net, std::uint64_t count) {
  auto names = net.resolver();
  std::array<std::string, 16> hosts;
  for (std::size_t i = 0; i < hosts.size(); ++i)
    hosts[i] = "host-" + std::to_string(i) + ".example";
  for (std::uint64_t i = 0; i < count; ++i) {
    const auto found = co_await names.resolve(hosts[i % hosts.size()], dns::family::ipv4);
    VTR_ASSERT(found.code == dns::status::ok && !found.from_cache);
  }
}
task<void> in_private(auto& plain, std::uint64_t count, bool one_connection) {
  if (one_connection) {
    dns::over_tls net(plain, {{.address = there, .name = "dns.example"}});
    co_await look_up(net, count);
  }
  for (std::uint64_t i = 0; !one_connection && i < count; ++i) {
    dns::over_tls net(plain, {{.address = there, .name = "dns.example"}});
    co_await look_up(net, 1);
  }
}
void run(std::uint64_t count, bool one_connection) {
  net::testing::made_up_network net;
  for (int i = 0; i < 16; ++i)
    net.add_host("host-" + std::to_string(i) + ".example");
  dns::testing::private_server names(net, there, "dns.example");
  net::run(net, [&](auto& plain) { return in_private(plain, count, one_connection); });
  VTR_ASSERT(names.connections() == (one_connection ? 1 : count));
}

} // namespace

BENCHMARK("a lookup over a connection that is there, both ends", n) { run(n, true); }

BENCHMARK("a lookup with a handshake and a goodbye, both ends", n) { run(n, false); }

VTR_BENCH_MAIN
