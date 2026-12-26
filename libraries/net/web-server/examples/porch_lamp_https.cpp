// The lamp on the porch for the phones in the house, over https, with a key that stays.
#include "porch.hpp"

#include <cstdio>
#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: porch_lamp_https NAME-OR-ADDRESS-OF-THIS-MACHINE"), 1;
  house home;
  net::run([&](auto& net) {
    return web::serve<lamp_api>(net, home, web::from_everywhere{}, web::called{argv[1]},
                                web::https{.credentials = web::kept_in("porch.key")});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
