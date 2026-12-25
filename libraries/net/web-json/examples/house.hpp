// The heating of a house as a web API: its rooms, their temperatures, and what is asked for.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <vtr/json/memory.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/routes.hpp>

namespace json = vtr::json;
namespace web = vtr::web;

// guide: wish
// What a client may say about a room.
struct wish {
  std::string name;
  double wanted = 0;
  static constexpr auto json = json::members(json::at_most(20, &wish::name), json::refuse_unknown);

  // Asked before a function gets it. What it finds is sent as 422, and no function is called.
  std::optional<web::problem> check() const {
    if (name.empty())
      return web::problem{"a room needs a name", "/name"};
    if (wanted < 5 || wanted > 30)
      return web::problem{"between 5 and 30", "/wanted"};
    return std::nullopt;
  }
};

// What it gets to see. `measured` is missing until the room's sensor has spoken.
struct room {
  std::uint32_t id = 0;
  std::string name;
  double wanted = 0;
  std::optional<double> measured;
  // Named one by one: strangers read these words, and a member renamed must not rename theirs.
  static constexpr auto json = json::fields("id", &room::id, "name", &room::name, "wanted",
                                            &room::wanted, "measured", &room::measured);
};
// guide: end

// guide: readings
// What the sensors say, a whole list at once. It is only looked at, so it stays in the
// request's memory: a std::span, as a std::string_view would be for a text.
struct reading {
  std::uint32_t room = 0;
  double celsius = 0;
  static constexpr auto json = json::members();
};
struct readings {
  std::span<const reading> list;
  static constexpr auto json = json::members();
};

// The longest body of readings, and what it can make the server take beside the body itself.
constexpr std::size_t longest = 4096;
static_assert(json::most_memory<readings>(longest) <= 4096);
// guide: end

// guide: api
struct house {
  std::vector<room> rooms;
};

inline std::vector<room> all_rooms(const house& h) { return h.rooms; }

inline web::result<room, web::not_found_t> one_room(const house& h, std::uint32_t id) {
  if (id >= h.rooms.size())
    return web::not_found();
  return h.rooms[id];
}

inline web::result<web::created_with<room>, web::insufficient_storage_t> add_room(house& h,
                                                                                  const wish& w) {
  if (h.rooms.size() == 8)
    return web::insufficient_storage();
  h.rooms.push_back({static_cast<std::uint32_t>(h.rooms.size()), w.name, w.wanted, {}});
  return web::created(h.rooms.back());
}

inline web::result<room, web::not_found_t> change_room(house& h, std::uint32_t id, const wish& w) {
  if (id >= h.rooms.size())
    return web::not_found();
  h.rooms[id].name = w.name;
  h.rooms[id].wanted = w.wanted;
  return h.rooms[id];
}

inline web::no_content_t take_readings(house& h, const readings& sent) {
  for (const reading& r : sent.list)
    if (r.room < h.rooms.size())
      h.rooms[r.room].measured = r.celsius;
  return web::no_content();
}

using house_api = web::routes<web::get<"/rooms", all_rooms>, web::get<"/rooms/{id}", one_room>,
                              web::post<"/rooms", add_room, web::json_limit<500>>,
                              web::put<"/rooms/{id}", change_room, web::json_limit<500>>,
                              web::post<"/readings", take_readings, web::json_limit<longest>>>;
// guide: end
