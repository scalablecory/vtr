// The lamp on the porch, for the people in the house: https://lamp.local:8080/, with a password.
// A target of decision 0266: web::password does not exist yet.
#include "porch.hpp"

#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/serve.hpp>

int main() try {
  house home;
  net::run([&](auto& net) {
    return web::serve<lamp_api>(net, home, web::from_everywhere{}, web::found_as{"lamp"},
                                web::https{.credentials = web::kept_in("lamp.key")},
                                web::password{.kept = web::kept_in("lamp.password")});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
