// The lamp on the porch, which everybody at home opens as http://lamp.local:8080/porch.
#include "porch.hpp"

#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/serve.hpp>

int main() try {
  house home;
  net::run([&](auto& net) {
    return web::serve<lamp_api>(net, home, web::from_everywhere{}, web::found_as{"lamp"});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
