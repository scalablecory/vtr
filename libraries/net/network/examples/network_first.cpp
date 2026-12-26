// Waits until a server takes connections: network_first HOST PORT. For a script that starts
// the database first, and then what needs it.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;

template <net::network Network>
task<bool> wait_for(Network& net, std::string_view host, std::uint16_t port) {
  auto names = net.resolver();
  for (int tries = 0; tries < 100; ++tries) {
    try {
      const auto stream = co_await net::connect(net, names, host, port);
      std::puts("it is there");
      co_return true;
    } catch (const connection_failure& e) { // no such name yet, or nobody answers
      if (tries == 0)
        std::printf("%s, and I wait\n", e.what());
    }
    co_await net.loop().sleep_for(100_ms);
  }
  co_return false;
}

int main(int argc, char** argv) try {
  if (argc != 3)
    return std::puts("usage: network_first HOST PORT"), 2;
  const auto port = static_cast<std::uint16_t>(std::atoi(argv[2]));
  return net::run([&](auto& net) { return wait_for(net, argv[1], port); }) ? 0 : 1;
} catch (const failure& e) { // this system gives no sockets
  return std::puts(e.what()), 1;
}
