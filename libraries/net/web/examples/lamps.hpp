// The lamps of a house and the routes that read and switch them, served by web_first.cpp
// and tested without a server by web_lamps_test.cpp.
#pragma once

// guide: lamps
#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vtr/web/router.hpp>

namespace web = vtr::web;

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

// "hall: off" and so on, a line per lamp (only those that are on, for "?lit=true"), in
// the request's arena. A `lit` that is not "true" or "false" counts as false.
web::result<std::string_view, web::unavailable_t> list(house& home, web::arena& arena,
                                                       web::query<"lit", bool, false> lit) {
  std::size_t size = 0;
  for (const lamp& each : home.lamps)
    size += each.name.size() + std::strlen(": off\n");
  auto text = arena.make_array<char>(size);
  if (!text)
    return web::unavailable(1); // the request's memory is gone: 503, ask again in 1 s
  std::size_t used = 0;
  for (const lamp& each : home.lamps) {
    if (lit.value && !each.on)
      continue;
    const std::string_view state = each.on ? ": on\n" : ": off\n";
    std::memcpy(text.data() + used, each.name.data(), each.name.size());
    std::memcpy(text.data() + used + each.name.size(), state.data(), state.size());
    used += each.name.size() + state.size();
  }
  return std::string_view(text.data(), used);
}

// `id` is the `{id}` of the path, read as a number: "/lamps/x" is no route, so the
// router's 404; "/lamps/7" is this one's.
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

// The table alone, for the test: a struct, so that the router's functions are named for it.
struct lamp_api : web::routes<lamp_routes> {};
// guide: end
