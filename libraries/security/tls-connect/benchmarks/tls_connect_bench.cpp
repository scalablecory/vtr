// A secure connection from its name to its end, against a server of this program on the loopback
// interface: both halves of the handshake are in the number.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/tls/testing/test_credentials.hpp>

using namespace vtr;

namespace {

constexpr io::ipv6_address here = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);

task<void> serve(net::system_network& net, net::system_network::listener_type& door,
                 tls::testing::identity who, std::uint64_t times) {
  for (std::uint64_t i = 0; i < times; ++i) {
    auto stream = co_await door.accept();
    if (!stream)
      continue;
    tls::testing::secure_peer peer(net, std::move(*stream), who);
    try {
      const bool shaken = co_await peer.greet({});
      if (shaken)
        (void)co_await peer.hear({}); // its goodbye
    } catch (const failure&) {
    }
    // By a reset, once the client has said goodbye: else each connection keeps one of the
    // computer's ports for a minute (Linux) or two (Windows), and there are thousands.
    peer.stream().abort();
    co_await peer.quiet();
  }
}

task<void> connects(net::system_network& net, std::uint64_t times) {
  tls::testing::test_credentials theirs;
  auto door = net.listen({here, 0});
  net.loop().spawn(serve(net, door, theirs.who(), times));
  net::testing::made_up_names names(net.loop(), {{"server.test", here}});
  for (std::uint64_t i = 0; i < times; ++i) {
    auto stream = co_await tls::connect(net, names, "server.test", door.local_endpoint().port(),
                                        theirs.options());
    stream.shutdown_write();
  }
  while (net.loop().stats().live_tasks != 0)
    co_await net.loop().sleep_for(time::milliseconds(1));
}

} // namespace

BENCHMARK("tls connect: a connection and its goodbye, both ends", n) {
  net::run([&](auto& net) { return connects(net, n); });
}

VTR_BENCH_MAIN
