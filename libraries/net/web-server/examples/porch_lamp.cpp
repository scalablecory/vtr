// Serves the lamp on the porch to this machine.
#include "porch.hpp"

#include <print>
#include <vtr/allocators/new_or_crash.hpp> // `new` without memory ends the program
#include <vtr/net/system_network.hpp>
#include <vtr/web/serve.hpp>

int main() try {
  house home;
  net::run([&](auto& net) { return web::serve<lamp_api>(net, home); });
} catch (const failure& e) { // the port is taken
  std::println(stderr, "{}", e.what());
  return 1;
}
