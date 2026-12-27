// Asks the coffee machine in the kitchen how it is, wherever it is today, and prints what its web
// page says. The kitchen here is made up; on a real network the function is the same.
#include <print>
#include <string_view>
#include <vtr/neighbors/find_services.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/testing/server.hpp>

using namespace vtr;

// guide: ask
task<void> how_is_the_coffee(auto& net) {
  web::client web(net);
  const auto pages = co_await net::find_services(net, "_http._tcp");
  for (const net::service& machine : pages) {
    if (std::string_view(machine.name) != "Coffee machine")
      continue;
    const net::service_url where = machine.url("/status");
    auto page = co_await web.get(where);
    if (page.ok()) {
      const std::string_view said = co_await page.text();
      std::println("{}: {}", where.c_str(), said);
    } else {
      std::println("{} answers with error {}", where.c_str(), page.status());
    }
    co_return;
  }
  std::println("no coffee machine here");
}
// guide: end

int main() {
  using net::testing::made_up_link;
  net::testing::made_up_network kitchen;
  const net::testing::made_up_neighbor router(kitchen, made_up_link::cable, "router",
                                              {.offers = {{"Router", "_http._tcp", 80}}});
  net::testing::made_up_neighbor machine(kitchen, made_up_link::cable, "coffee",
                                         {.offers = {{"Coffee machine", "_http._tcp", 8080}}});
  web::testing::server pages(kitchen, "http://192.0.2.12:8080");
  pages.answer("/status", "two cups left");
  net::run(kitchen, [](auto& net) { return how_is_the_coffee(net); });
  machine.unplug();
  net::run(kitchen, [](auto& net) { return how_is_the_coffee(net); });
}
