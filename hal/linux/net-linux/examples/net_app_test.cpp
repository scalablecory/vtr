// Tests knock.hpp without other computers: this one, and names that are made up.
#include "knock.hpp"

#include <array>
#include <cstdio>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>

// guide: test
task<void> test(net::system_network& net) {
  constexpr auto here = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
  auto door = net.listen({here, 0}); // 0: any port that is free
  net::testing::made_up_names names(
      net.loop(), {{"attic.example", here}, {"lost.example", {}, dns::status::timed_out}});
  const std::array<std::string_view, 3> hosts{"attic.example", "lost.example", "moon.example"};
  const auto found = co_await knock_everywhere(net, names, hosts, door.local_endpoint().port());
  for (const std::string& each : found)
    std::puts(each.c_str());
}
// guide: end

int main() try { net::run(test); } catch (const failure& e) { // this system gives no sockets
  return std::puts(e.what()), 1;
}
