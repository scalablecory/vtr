// A price that changes while a page is about to remember the old one, step by step. The memcached
// is made up, and the database is a string.
#include <print>
#include <string>
#include <vtr/memcached/cache.hpp>
#include <vtr/memcached/testing/beside.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using namespace vtr;

// guide: change
task<void> change_price(memcached::cache& prices, std::string& in_database) {
  in_database = "17.00"; // there first
  (void)co_await prices.remove("price:lamp");
}

task<void> morning(memcached::cache& prices) {
  std::string in_database = "19.50";
  const auto first = co_await prices.get("price:lamp"); // there is none
  const std::string old = in_database;
  co_await change_price(prices, in_database); // somebody else, just now
  const bool kept = co_await prices.fill(first, old, 5_min);
  std::println("the first page shows {}, and it is {}", old, kept ? "kept" : "not kept");

  const auto second = co_await prices.get("price:lamp");
  (void)co_await prices.fill(second, in_database, 5_min);
  const auto third = co_await prices.get("price:lamp");
  std::println("the third page finds {}", third ? third.text() : "nothing");
}
// guide: end

int main() {
  net::testing::made_up_network net;
  net::run(net, memcached::testing::beside(
                    [](auto&, memcached::cache& prices, auto&) { return morning(prices); }));
}
