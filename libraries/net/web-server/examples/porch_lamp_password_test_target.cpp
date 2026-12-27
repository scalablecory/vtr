// The test of the lamp with a password: the caller signs in by itself, and `stranger` does not.
// A target of decision 0266: web::password does not exist yet.
#include "porch.hpp"

#include <print>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/testing/caller.hpp>

int main() {
  net::testing::made_up_network net;
  house home;
  auto lamp = web::testing::caller<lamp_api>(net, home, web::password{});

  const bool family = lamp.put("/porch/on").status == 204 && home.porch;
  const bool stranger = lamp.stranger().put("/porch/off").status == 401 && home.porch;

  std::println("family {}, stranger kept out {}", family, stranger);
  return family && stranger ? 0 : 1;
}
