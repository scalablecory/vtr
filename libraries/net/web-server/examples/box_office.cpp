// The box office of a small theater, whose API says no in the form of its other answers:
//   GET /plays/{id}    POST /plays/{id}/tickets {"seats": 2}
#include <cstdint>
#include <cstdio>
#include <print>
#include <span>
#include <string_view>
#include <vtr/net/system_network.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/refusals.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct play {
  std::string_view name;
  std::uint32_t seats_left;
  bool open; // whether its tickets are sold yet
  static constexpr auto json = json::members();
};
struct theater {
  play plays[2] = {{"Hamlet", 3, true}, {"Faust", 90, false}};
};
struct order {
  std::uint32_t seats;
  static constexpr auto json = json::members();
};

// guide: refusals
struct refusal {
  std::string_view error;
  static constexpr auto json = json::members();
};

// Asked for the body of every answer that says no.
struct in_one_form {
  static refusal answer_refusal(const web::refused& why) noexcept {
    if (!why.word.empty()) // of an outcome below
      return {why.word};
    switch (why.status) {
    case 404:
      return {"not_found"};
    case 413:
      return {"too_large"};
    default:
      return {why.status < 500 ? "bad_request" : "try_later"};
    }
  }
};

web::result<play, web::not_found_t> look(const theater& house, std::uint32_t id) {
  if (id >= std::size(house.plays))
    return web::not_found();
  return house.plays[id];
}

using sold_out = web::status_of<409, "sold_out">;
using not_yet_open = web::status_of<409, "not_yet_open">;

web::result<play, web::not_found_t, sold_out, not_yet_open> sell(theater& house, std::uint32_t id,
                                                                 const order& wanted) {
  if (id >= std::size(house.plays))
    return web::not_found();
  play& it = house.plays[id];
  if (!it.open)
    return not_yet_open{};
  if (it.seats_left < wanted.seats)
    return sold_out{};
  it.seats_left -= wanted.seats;
  return it;
}

struct theater_api
    : web::routes<web::get<"/plays/{id}", look>, web::post<"/plays/{id}/tickets", sell>> {};

int main() try {
  theater house;
  const in_one_form refusals;
  net::run([&](auto& net) { return web::serve<theater_api>(net, house, refusals); });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
// guide: end
