// What a shop has and what it sells, in a PostgreSQL database: what lamp_shop.cpp does with a real
// server, and lamp_shop_test.cpp with one that it makes up.
#pragma once

#include <cstdint>
#include <print>
#include <string_view>
#include <vtr/postgres/database.hpp>

using namespace vtr;

// A row, by the names of its columns.
struct lamp {
  std::int64_t id;
  std::string_view name;
  std::int32_t euros;
  std::int32_t stock;
};

inline constexpr char all_lamps[] = "select id, name, euros, stock from lamps order by id";
inline constexpr char take_from_stock[] = "update lamps set stock = stock - $2 "
                                          "where id = $1 and stock >= $2 returning stock";
inline constexpr char write_bill[] = "insert into bills (lamp, pieces, customer) "
                                     "values ($1, $2, $3) returning id";

inline task<bool> show_lamps(postgres::database& shop) {
  const auto lamps = co_await shop.all<lamp>(all_lamps);
  for (const lamp& each : lamps)
    std::println("{}  {:<12}{:>4} EUR {:>3} left", each.id, each.name, each.euros, each.stock);
  co_return true;
}

// Both happen, the lamps leave the stock and the bill is written, or neither.
inline task<bool> sell(postgres::database& shop, std::int64_t id, std::int32_t pieces,
                       std::string_view customer) {
  auto sale = co_await shop.begin();
  const auto left = co_await sale.one<std::int32_t>(take_from_stock, id, pieces);
  if (!left) {
    std::println("there are not {} of those", pieces);
    co_return false; // `sale` goes, and with it all that it did
  }
  const auto bill = co_await sale.one<std::int64_t>(write_bill, id, pieces, customer);
  co_await sale.commit();
  std::println("bill {} for {}, {} left", *bill, customer, *left);
  co_return true;
}
