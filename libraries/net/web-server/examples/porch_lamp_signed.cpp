// The lamp on the porch for the whole world, with the certificate that an authority signed.
#include "porch.hpp"

#include <cstdio>
#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>

int main(int argc, char** argv) try {
  if (argc != 4)
    return std::puts("usage: porch_lamp_signed NAME fullchain.pem privkey.pem"), 1;
  house home;
  net::run([&](auto& net) {
    return web::serve<lamp_api>(net, home, web::from_everywhere{}, web::called{argv[1]},
                                web::https{.credentials = web::from_files(argv[2], argv[3])});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
