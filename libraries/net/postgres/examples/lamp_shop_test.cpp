// The test of lamp_shop.hpp: a sale on a good day and on bad ones, with a server that the test
// makes up. Nothing leaves the program.
#include "lamp_shop.hpp"

#include <algorithm>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/postgres/testing/beside.hpp>

using postgres::testing::beside;
using postgres::testing::reply;
using postgres::testing::whole_number;

int main() {
  // guide: cases
  const auto sells = [](postgres::database& shop) { return sell(shop, 1, 2, "Mia"); };
  net::testing::made_up_network net;
  postgres::testing::made_up_database knows;
  knows.on(write_bill, {{"id", 20}}, [](const auto&) { return reply::of({{whole_number(17)}}); });

  // There are five, and as many leave as are asked for.
  knows.on(take_from_stock, {{"stock", 23}},
           [](const auto& values) { return reply::of({{whole_number(5 - values.whole(1), 4)}}); });
  net::run(net, beside(knows, sells));

  // There are not enough, so nothing is kept.
  knows.on(take_from_stock, {{"stock", 23}}, [](const auto&) { return reply{}; });
  knows.log.clear();
  net::run(net, beside(knows, sells));
  std::println("kept: {}", std::ranges::contains(knows.log, "commit"));

  // The server goes while it keeps the sale, and nobody can say whether it did.
  knows.on(take_from_stock, {{"stock", 23}},
           [](const auto&) { return reply::of({{whole_number(3, 4)}}); });
  knows.on("commit", {}, [](const auto&) { return reply{.ends = true}; });
  net::testing::expect_failure(net, beside(knows, sells), postgres::error::maybe_done);
  // guide: end
}
