// The heating of a house as a web API: its rooms, their temperatures, and what is asked for.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vtr/json/bounded.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/routes.hpp>

namespace json = vtr::json;
namespace web = vtr::web;

// What a client may say about a room.
struct wish {
  json::bounded<char, 20> name;
  double wanted = 0;
  static constexpr auto json =
      json::fields("name", &wish::name, "wanted", &wish::wanted, json::refuse_unknown);
};

// What it gets to see. `measured` is missing until the room's sensor has spoken.
struct room {
  std::uint32_t id = 0;
  json::bounded<char, 20> name;
  double wanted = 0;
  std::optional<double> measured;
  static constexpr auto json = json::fields("id", &room::id, "name", &room::name, "wanted",
                                            &room::wanted, "measured", &room::measured);
};

struct house {
  json::bounded<room, 8> rooms;
};

inline bool sensible(const wish& w) { return !w.name.empty() && w.wanted >= 5 && w.wanted <= 30; }

inline std::span<const room> all_rooms(const house& h) { return h.rooms.span(); }

inline web::result<room, web::not_found_t> one_room(const house& h, std::uint32_t id) {
  if (id >= h.rooms.size())
    return web::not_found();
  return h.rooms[id];
}

inline web::result<web::created_with<room>, web::unprocessable_t, web::insufficient_storage_t>
add_room(house& h, const wish& w) {
  if (!sensible(w))
    return web::unprocessable();
  const room added{static_cast<std::uint32_t>(h.rooms.size()), w.name, w.wanted, {}};
  if (!h.rooms.push_back(added))
    return web::insufficient_storage();
  return web::created(added);
}

inline web::result<room, web::not_found_t, web::unprocessable_t>
change_room(house& h, std::uint32_t id, const wish& w) {
  if (id >= h.rooms.size())
    return web::not_found();
  if (!sensible(w))
    return web::unprocessable();
  h.rooms[id].name = w.name;
  h.rooms[id].wanted = w.wanted;
  return h.rooms[id];
}

using house_api = web::routes<web::get<"/rooms", all_rooms>, web::get<"/rooms/{id}", one_room>,
                              web::post<"/rooms", add_room, web::json_limit<500>>,
                              web::put<"/rooms/{id}", change_room, web::json_limit<500>>>;
