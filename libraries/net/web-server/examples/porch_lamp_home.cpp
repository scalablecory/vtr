// The lamp on the porch for those who live here: https://lamp.local:8080/porch, with a password.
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
                                web::https{.credentials = web::kept_in("porch.key")},
                                web::password{.kept = web::kept_in("porch.password")});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
