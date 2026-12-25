// The lamps of a house and the routes that read and switch them, served by web_first.cpp
// and tested without a server by web_lamps_test.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/web/router.hpp>

namespace web = vtr::web;

// guide: lamps
struct lamp {
  std::string_view name;
  bool on = false;
};

// The application's state: the router hands it by reference to each handler that names
// it as a parameter.
struct house {
  std::array<lamp, 3> lamps{{{"hall"}, {"kitchen"}, {"porch"}}};
  std::uint64_t changes = 0; // counts each switch, for the events route
};

// "hall: off" and so on, a line per lamp, in the request's arena.
web::result<std::string_view, web::insufficient_storage_t> list(house& home, web::arena& arena) {
  auto text = arena.make_array<char>(home.lamps.size() * 32);
  if (!text)
    return web::insufficient_storage(); // the request's memory is gone: 507
  std::size_t used = 0;
  for (const lamp& each : home.lamps)
    used += static_cast<std::size_t>(std::snprintf(text.data() + used, text.size() - used,
                                                   "%.*s: %s\n", static_cast<int>(each.name.size()),
                                                   each.name.data(), each.on ? "on" : "off"));
  return std::string_view(text.data(), used);
}

// `id` is the `{id}` of the path, read as a number: "/lamps/x" is no route, so 404.
web::result<std::string_view, web::not_found_t> one(house& home, std::uint32_t id) {
  if (id >= home.lamps.size())
    return web::not_found();
  return std::string_view(home.lamps[id].on ? "on\n" : "off\n");
}

web::result<std::string_view, web::not_found_t> turn(house& home, std::uint32_t id, bool on) {
  if (id >= home.lamps.size())
    return web::not_found();
  if (home.lamps[id].on != on) {
    home.lamps[id].on = on;
    ++home.changes;
  }
  return std::string_view(on ? "on\n" : "off\n");
}
auto turn_on(house& home, std::uint32_t id) { return turn(home, id, true); }
auto turn_off(house& home, std::uint32_t id) { return turn(home, id, false); }

using lamp_routes = web::group<"/lamps", web::get<"", list>, web::get<"/{id}", one>,
                               web::post<"/{id}/on", turn_on>, web::post<"/{id}/off", turn_off>>;
// guide: end

// The table alone, for the test: a struct, so that the router's functions are named for it.
struct lamp_api : web::routes<lamp_routes> {};
