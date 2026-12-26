// The lamp on the porch: GET /porch, PUT /porch/on, PUT /porch/off. The programs that serve it
// include this, and so does their test.
#pragma once

#include <string_view>
#include <vtr/web/results.hpp>
#include <vtr/web/routes.hpp>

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
