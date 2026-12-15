// hello_minimal: hello.cpp's plain routes with no host option (decision 0108 item 31), the
// program whose footprint gates prove that an application which asks for none of
// examples/hello-web's parts links none of their code. It serves:
//
//   /              the greeting
//   /items/{id}    an item of a fixed store, 404 past its end
//
// hello.cpp's /now takes web::wall_clock, which only web::ntp provides, so it is not here.
#include <cstdint>
#include <string_view>
#include <vtr/web/app.hpp>

namespace web = vtr::web;

namespace {

struct store {
  std::string_view items[3] = {"boot", "serve", "ship"};
};

std::string_view hello() { return "Hello from vtr!\n"; }

web::result<std::string_view, web::not_found_t> item(store& db, std::uint32_t id) {
  if (id < 3)
    return db.items[id];
  return web::not_found();
}

using api = web::routes<web::get<"/", hello>, web::get<"/items/{id}", item>>;

} // namespace

int vtr::platform::app_main() noexcept { return web::run<api>(store{}); }
