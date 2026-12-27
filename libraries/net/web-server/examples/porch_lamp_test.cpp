// The test of the lamp's API, on a network that the test makes up.
#include "porch.hpp"

#include <print>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/testing/caller.hpp>

int main() {
  net::testing::made_up_network net;
  house home;
  auto lamp = web::testing::caller<lamp_api>(net, home);

  const bool turned_on = lamp.put("/porch/on").status == 204 && home.porch;
  const bool says_so = lamp.get("/porch").body == "on\n";
  const bool turned_off = lamp.put("/porch/off").status == 204 && !home.porch;
  const bool no_cellar = lamp.get("/cellar").status == 404;

  std::println("on {}, says so {}, off {}, no cellar {}", turned_on, says_so, turned_off,
               no_cellar);
  return turned_on && says_so && turned_off && no_cellar ? 0 : 1;
}
