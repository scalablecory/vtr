// Sells the 40 seats of a ferry on every core of a computer, each of them once, over HTTP and
// HTTPS: the program of the guide of web-server, for any computer that net::run_on_every_core
// runs on. ferry_image.cpp is its main on a PC that has nothing else on it.
//
//   GET /seats    POST /seats    GET /core
#pragma once

#include <cstddef>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/serve.hpp>

namespace web = vtr::web;
namespace json = vtr::json;

struct ferry {
  int seats = 40;
  int sold = 0;
};
using shared_ferry = vtr::sync::guarded<ferry>; // which one core at a time looks at or changes

// One on each core.
struct ticket_desk {
  explicit ticket_desk(auto& net) : core(net.core().index()) {}
  std::size_t core;
};

struct ticket {
  int seat;
  static constexpr auto json = json::members();
};
struct notice {
  int free;
  static constexpr auto json = json::members();
};
struct which_core {
  std::size_t core;
  static constexpr auto json = json::members();
};

inline notice free_seats(shared_ferry& boat) {
  return {boat.with([](ferry& it) { return it.seats - it.sold; })};
}
// Looks and takes in one with(): another core may want the last seat at the same moment.
inline web::result<ticket, web::conflict_t> sell(shared_ferry& boat) {
  const int seat = boat.with([](ferry& it) { return it.sold < it.seats ? ++it.sold : 0; });
  if (seat == 0)
    return web::conflict();
  return ticket{seat};
}
inline which_core look_at_desk(ticket_desk& desk) { return {desk.core}; }
struct ferry_api : web::routes<web::get<"/seats", free_seats>, web::post<"/seats", sell>,
                               web::get<"/core", look_at_desk>> {};

// On each core, until all are stopped. In the network it is ferry.local.
vtr::task<void> sell_tickets(auto& net, shared_ferry& boat, ticket_desk& desk) {
  co_await vtr::when_all(
      web::serve<ferry_api>(net, boat, desk, web::port{80}, web::from_everywhere{},
                            web::found_as{"ferry"}),
      web::serve<ferry_api>(net, boat, desk, web::port{443}, web::from_everywhere{}, web::https{}));
}
