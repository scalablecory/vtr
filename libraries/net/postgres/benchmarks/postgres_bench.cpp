// What a statement takes over the loopback interface, with a server that is made up and runs in
// this program too, so its half is in each number. What PostgreSQL itself takes is in none.
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/postgres/testing/beside.hpp>

using namespace vtr;
using postgres::testing::made_up_database;
using postgres::testing::reply;
using postgres::testing::whole_number;

namespace {

struct product {
  std::int64_t id;
  std::string_view name;
  std::int32_t cents;
};
constexpr char find_product[] = "select id, name, cents from products where id = $1";
constexpr char all_products[] = "select id, name, cents from products";

void teach(made_up_database& knows) {
  const std::vector<postgres::testing::column_type> columns{
      {"id", 20}, {"name", 25}, {"cents", 23}};
  const auto lamp = [](std::int64_t id) {
    return reply::row{whole_number(id), "a lamp for the desk", whole_number(3500, 4)};
  };
  knows.on(find_product, columns,
           [=](const auto& values) { return reply::of({lamp(values.whole(0))}); });
  knows.on(all_products, columns, [=](const auto&) {
    std::vector<reply::row> rows;
    for (std::int64_t id = 1; id <= 1000; ++id)
      rows.push_back(lamp(id));
    return reply::of(std::move(rows));
  });
}

task<void> find(postgres::database& shop, std::int64_t id) {
  const auto found = co_await shop.one<product>(find_product, id);
  if (!found || found->id != id)
    panic("postgres_bench: another row");
}

// `times` statements, as many of them at once as `together`.
task<void> finds(auto& net, std::string_view address, std::uint64_t times, unsigned together) {
  postgres::database shop(net, {.address = address, .connections = 2});
  std::uint64_t left = times;
  const auto asks = [](postgres::database& in, std::uint64_t& rest) -> task<void> {
    while (rest != 0) {
      const std::uint64_t id = rest--;
      co_await find(in, static_cast<std::int64_t>(id));
    }
  };
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (unsigned number = 0; number < together; ++number)
      scope.start(asks(shop, left));
  });
}
task<void> lists(auto& net, std::string_view address, std::uint64_t times) {
  postgres::database shop(net, {.address = address, .connections = 2});
  for (std::uint64_t i = 0; i < times; ++i) {
    const auto all = co_await shop.all<product>(all_products);
    std::int64_t cents = 0;
    for (const product& each : all)
      cents += each.cents;
    if (cents != 3'500'000)
      panic("postgres_bench: other rows");
  }
}

} // namespace

BENCHMARK("postgres: one row, one statement after the other", n) {
  made_up_database knows;
  teach(knows);
  net::run(postgres::testing::beside(
      knows, [&](auto& net, std::string_view address) { return finds(net, address, n, 1); }));
}
BENCHMARK("postgres: one row, 64 statements at once on 2 connections", n) {
  made_up_database knows;
  teach(knows);
  net::run(postgres::testing::beside(
      knows, [&](auto& net, std::string_view address) { return finds(net, address, n, 64); }));
}
BENCHMARK("postgres: one row, 2,000 statements at once on 2 connections", n) {
  made_up_database knows;
  teach(knows);
  net::run(postgres::testing::beside(
      knows, [&](auto& net, std::string_view address) { return finds(net, address, n, 2000); }));
}
BENCHMARK("postgres: 1,000 rows", n) {
  made_up_database knows;
  teach(knows);
  net::run(postgres::testing::beside(
      knows, [&](auto& net, std::string_view address) { return lists(net, address, n); }));
}

VTR_BENCH_MAIN
