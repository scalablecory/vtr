// A program run on a network of net::run's own may not return a part of that network: it would
// be used after the network has gone. Case 0 compiles; each other case must fail with the
// message of run_on's static_assert (the list in ../CMakeLists.txt).
#include <optional>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/system_network.hpp>

namespace {

using namespace vtr;
using net::system_network;

[[maybe_unused]] task<int> number(system_network& /*net*/) { co_return 3; }
[[maybe_unused]] task<system_network::listener_type> door(system_network& net) {
  co_return net.listen({io::ipv6_address{}, 0});
}
[[maybe_unused]] task<std::optional<system_network::stream_type>> stream(system_network& net) {
  auto made = co_await net.connect({io::ipv6_address{}, 1}); // moved out of a variable
  if (!made)
    co_return std::nullopt;
  co_return std::move(*made);
}

} // namespace

int main() {
#if VTR_CASE == 0
  system_network mine; // the caller's own network lives on, so its parts may come back
  const auto kept = net::run(mine, door);
  return net::run(number) + static_cast<int>(kept.local_endpoint().port());
#elif VTR_CASE == 1
  net::run(door);
#elif VTR_CASE == 2
  net::run(stream);
#endif
}
