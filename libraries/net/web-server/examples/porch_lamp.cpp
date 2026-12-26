// The lamp on the porch: GET /porch, PUT /porch/on, PUT /porch/off
#include <print>
#include <string_view>
#include <vtr/net/system_network.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct house {
  bool porch = false;
};

std::string_view porch(const house& home) { return home.porch ? "on\n" : "off\n"; }

web::no_content_t turn_on(house& home) {
  home.porch = true;
  return web::no_content();
}
web::no_content_t turn_off(house& home) {
  home.porch = false;
  return web::no_content();
}

struct lamp_api : web::routes<web::get<"/porch", porch>, web::put<"/porch/on", turn_on>,
                              web::put<"/porch/off", turn_off>> {};

int main() try {
  house home;
  net::run([&](auto& net) { return web::serve<lamp_api>(net, home); });
} catch (const failure& e) { // the port is taken
  std::println(stderr, "{}", e.what());
  return 1;
}
