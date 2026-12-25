// The heating of a house as a web API, and a talk with it that needs no network.
#include <cstdint>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/web/json.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/testing/ask.hpp>

namespace json = vtr::json;
namespace web = vtr::web;

// What a client may say about a room.
struct wish {
  std::string name;
  double wanted = 0;
  static constexpr auto json = json::members(json::at_most(20, &wish::name), json::refuse_unknown);

  // Asked before a handler gets it: an answer is sent as 422, and the handler is not called.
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

// What the sensors say, a whole list at once. It is only looked at, so it stays in the
// request's memory: a span, as a string_view would be for a text.
struct reading {
  std::uint32_t room = 0;
  double celsius = 0;
  static constexpr auto json = json::members();
};
struct readings {
  std::span<const reading> list;
  static constexpr auto json = json::members();
};

struct house {
  std::vector<room> rooms;
};

std::vector<room> all_rooms(const house& h) { return h.rooms; }

web::result<web::created_with<room>, web::insufficient_storage_t> add_room(house& h,
                                                                           const wish& w) {
  if (h.rooms.size() == 8)
    return web::insufficient_storage();
  h.rooms.push_back({static_cast<std::uint32_t>(h.rooms.size()), w.name, w.wanted, {}});
  return web::created(h.rooms.back());
}

web::result<room, web::not_found_t> change_room(house& h, std::uint32_t id, const wish& w) {
  if (id >= h.rooms.size())
    return web::not_found();
  h.rooms[id].name = w.name;
  h.rooms[id].wanted = w.wanted;
  return h.rooms[id];
}

web::no_content_t take_readings(house& h, const readings& sent) {
  for (const reading& r : sent.list)
    if (r.room < h.rooms.size())
      h.rooms[r.room].measured = r.celsius;
  return web::no_content();
}

using house_api = web::routes<web::get<"/rooms", all_rooms>, web::post<"/rooms", add_room>,
                              web::put<"/rooms/{id}", change_room>,
                              web::post<"/readings", take_readings>>;

int main() {
  house home;
  web::router<house_api, house> app(home);
  const auto talk = [&](std::string_view method, std::string_view path,
                        std::string_view body = "") {
    const auto got = web::testing::ask(app, method, path, body);
    std::println("{} {} {}\n  {} {}", method, path, body, got.status, got.body);
  };
  talk("POST", "/rooms", R"({"name": "kitchen", "wanted": 21})");
  talk("PUT", "/rooms/0", R"({"name": "kitchen", "wanted": 95})");
  talk("PUT", "/rooms/0", R"({"name": "kitchen", "wanted": "18.5"})");
  talk("PUT", "/rooms/7", R"({"name": "attic", "wanted": 16})");
  talk("POST", "/readings", R"({"list": [{"room": 0, "celsius": 19.5}]})");
  talk("GET", "/rooms");
}
