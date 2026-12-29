// Sells the seats of a ferry on every core of the computer, each of them once:
//   GET /seats    POST /seats
#include <print>
#include <vtr/net/system_cores.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct ferry {
  int seats = 40;
  int sold = 0;
};
using shared_ferry = sync::guarded<ferry>; // which one core at a time looks at or changes

struct ticket {
  int seat;
  static constexpr auto json = json::members();
};
struct notice {
  int free;
  static constexpr auto json = json::members();
};

notice free_seats(shared_ferry& boat) {
  return {boat.with([](ferry& it) { return it.seats - it.sold; })};
}
// Looks and takes in one with(): another core may want the last seat at the same moment.
web::result<ticket, web::conflict_t> sell(shared_ferry& boat) {
  const int seat = boat.with([](ferry& it) { return it.sold < it.seats ? ++it.sold : 0; });
  if (seat == 0)
    return web::conflict();
  return ticket{seat};
}
struct ferry_api : web::routes<web::get<"/seats", free_seats>, web::post<"/seats", sell>> {};

int main() try {
  shared_ferry boat;
  net::run_on_every_core([](auto& net, auto& it) { return web::serve<ferry_api>(net, it); }, boat);
  std::println("{} seats sold", boat.with([](ferry& it) { return it.sold; }));
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
