// Tests knock.hpp without other computers, on a network that the test makes up.
#include "knock.hpp"

#include <array>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/server.hpp>

int main() {
  // guide: test
  const std::array<std::string_view, 4> hosts{"attic.example", "cellar.example", "garage.example",
                                              "moon.example"};
  net::testing::made_up_network net;
  net::testing::server attic(net, "attic.example", 80, {});
  net.add_host("cellar.example"); // no server is there, so it refuses
  net.add_host("garage.example");
  net.silence("garage.example");
  net::run(net, [&](auto& on) { return tell(on, hosts); });
  // guide: end
}
