// What questions cost, on a network that is made up, where nothing takes time but the way: how
// many times something goes to the server and back, and how many connections there are.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/postgres/batch.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/postgres/testing/beside.hpp>

using namespace vtr;
using postgres::testing::reply;
using postgres::testing::whole_number;

namespace {

constexpr char price[] = "select euros from lamps where id = $1";
constexpr char take_one[] = "update lamps set stock = stock - 1 where id = $1";
constexpr char write_bill[] = "insert into bills (lamp) values ($1)";
constexpr time::duration there_and_back = time::microseconds(100); // on the machine itself

// guide: asked
task<void> one_question(postgres::database& shop) {
  (void)co_await shop.one<std::int32_t>(price, std::int64_t{1});
}
task<void> a_thousand(postgres::database& shop) {
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (int i = 0; i < 1000; ++i)
      scope.start(one_question(shop));
  });
}
task<void> one_after_the_other(postgres::database& shop) {
  auto sale = co_await shop.begin();
  (void)co_await sale.execute(take_one, std::int64_t{1});
  (void)co_await sale.execute(write_bill, std::int64_t{1});
  co_await sale.commit();
}
task<void> all_at_once(postgres::database& shop) {
  auto sale = co_await shop.begin();
  co_await vtr::when_all(sale.execute(take_one, std::int64_t{1}),
                         sale.execute(write_bill, std::int64_t{1}), sale.commit());
}
// guide: end

// guide: batch
// What this many lamps cost together, each looked up by its number.
task<std::int64_t> price_of(postgres::database& shop, alloc::arena& notes,
                            std::span<const std::int64_t> lamps) {
  postgres::batch asks(shop, notes);
  std::vector<postgres::answer<std::optional<std::int32_t>>> prices;
  for (const std::int64_t lamp : lamps)
    prices.push_back(asks.one<std::int32_t>(price, lamp)); // nothing is sent yet
  co_await asks.run();

  std::int64_t all = 0;
  for (const auto& each : prices)
    all += each.get().value_or(0); // no such lamp: nothing to pay
  co_return all;
}
// guide: end

task<void> five_hundred(postgres::database& shop) {
  alloc::page_supply pages;
  alloc::arena notes(pages);
  const std::vector<std::int64_t> lamps(500, 1);
  (void)co_await price_of(shop, notes, lamps);
}

task<void> measure(auto& net, postgres::database& shop, const char* what,
                   task<void> (*call)(postgres::database&)) {
  const time::instant start = net.loop().now();
  co_await call(shop);
  const auto trips = (net.loop().now() - start).ns / there_and_back.ns;
  std::printf("%-38s %2lld there and back, %2u connections\n", what, static_cast<long long>(trips),
              shop.stats().connections);
}

task<void> all_of_it(auto& net, std::string_view address) {
  postgres::database shop(net, {.address = address, .password = "secret"});
  co_await measure(net, shop, "the first question, with the sign-in:", one_question);
  co_await measure(net, shop, "the next one:", one_question);
  co_await measure(net, shop, "a thousand at once:", a_thousand);
  co_await measure(net, shop, "a thousand more:", a_thousand);
  co_await measure(net, shop, "500 in a batch:", five_hundred);
  co_await measure(net, shop, "a sale, one after the other:", one_after_the_other);
  co_await measure(net, shop, "a sale, all at once:", all_at_once);
}

} // namespace

int main() {
  net::testing::made_up_network net;
  postgres::testing::made_up_database knows;
  knows.user = "shop", knows.password = "secret";
  knows.on(price, {{"euros", 23}}, [](const auto&) { return reply::of({{whole_number(35, 4)}}); });
  knows.on(take_one, {}, [](const auto&) { return reply::done("UPDATE 1"); });
  knows.on(write_bill, {}, [](const auto&) { return reply::done("INSERT 0 1"); });
  net::run(net, postgres::testing::beside(knows, [](auto& on, std::string_view address) {
             return all_of_it(on, address);
           }));
}
