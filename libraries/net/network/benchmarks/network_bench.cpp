// What a connection by name costs above one to an address: both to a listener of this program
// on the loopback interface, with an address as the name, so that no server is asked.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

namespace {

constexpr io::ipv6_address here =
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));

task<void> connects(net::system_network& net, std::uint64_t times, bool by_name) {
  auto door = net.listen({here, 0});
  auto names = net.resolver();
  const std::uint16_t port = door.local_endpoint().port();
  for (std::uint64_t i = 0; i < times; ++i) {
    if (by_name) {
      auto made = co_await net::connect(net, names, "127.0.0.1", port);
      made.abort(); // no port is left waiting
    } else {
      auto made = co_await net.connect({here, port});
      if (made)
        made->abort();
    }
    auto taken = co_await door.accept();
    if (taken)
      taken->abort();
  }
}

} // namespace

BENCHMARK("network: connect to an address", n) {
  net::run([&](auto& net) { return connects(net, n, false); });
}
BENCHMARK("network: connect to a name that is an address", n) {
  net::run([&](auto& net) { return connects(net, n, true); });
}

VTR_BENCH_MAIN
