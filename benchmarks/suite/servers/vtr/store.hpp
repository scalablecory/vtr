// What the shop keeps, in PostgreSQL: the statements of the contract, and a function for each.
// Texts of an answer lie in the request's arena.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/timebase/timescale.hpp>

#include "in_arena.hpp"
#include "models.hpp"

namespace shop::store {

using timebase::utc_time;
using token_hash = std::array<std::byte, 32>;

struct account {
  std::int64_t id;
  std::string_view name, password_line;
};
inline task<std::optional<account>> account_of(postgres::database& db, alloc::arena& arena,
                                               std::string_view email) {
  const auto found = co_await db.one<account>(
      "select id, name, password_line from customers where email = $1", email);
  if (!found)
    co_return std::nullopt;
  co_return found.keep(arena);
}

inline task<void> sign_in(postgres::database& db, const token_hash& token, std::int64_t customer,
                          utc_time expires_at) {
  co_await db.execute(
      "insert into sessions (token_hash, customer_id, expires_at) values ($1, $2, $3)",
      std::span<const std::byte>(token), customer, expires_at);
}
inline task<void> sign_out(postgres::database& db, const token_hash& token) {
  co_await db.execute("delete from sessions where token_hash = $1",
                      std::span<const std::byte>(token));
}

struct session {
  std::int64_t id;
  std::string_view email, name;
  utc_time expires_at;
};
inline task<std::optional<session>> session_of(postgres::database& db, alloc::arena& arena,
                                               const token_hash& token) {
  const auto found =
      co_await db.one<session>("select c.id, c.email, c.name, s.expires_at "
                               "from sessions s join customers c on c.id = s.customer_id "
                               "where s.token_hash = $1 and s.expires_at > now()",
                               std::span<const std::byte>(token));
  if (!found)
    co_return std::nullopt;
  co_return found.keep(arena);
}

inline task<product_page> products(postgres::database& db, alloc::arena& arena,
                                   std::int32_t category, std::int64_t after) {
  const auto found =
      co_await db.all<listed_product>(arena,
                                      "select id, name, price_cents, stock from products "
                                      "where category = $1 and id > $2 order by id limit 20",
                                      category, after);
  product_page page{.products = found, .next = {}};
  if (found.size() == product_page::size)
    page.next = found.back().id;
  co_return page;
}

inline task<std::optional<product>> product_of(postgres::database& db, alloc::arena& arena,
                                               std::int64_t id) {
  const auto found = co_await db.one<product>(
      "select id, name, description, price_cents, stock from products where id = $1", id);
  if (!found)
    co_return std::nullopt;
  co_return found.keep(arena);
}

// Takes the products out of the stock and writes the order, or does neither: nothing, when one of
// them does not exist or has too few left.
inline task<std::optional<order>> place(postgres::database& db, alloc::arena& arena,
                                        std::int64_t customer, const order_request& wanted) {
  struct taken {
    std::int64_t id;
    std::string_view name;
    std::int32_t price_cents;
  };
  struct placed {
    std::int64_t id;
    utc_time placed_at;
  };
  const std::size_t count = wanted.lines.size();
  const auto ids = list_of<std::int64_t>(arena, count);
  const auto quantities = list_of<std::int32_t>(arena, count);
  std::ranges::transform(wanted.lines, ids.begin(), &wanted_line::product_id);
  std::ranges::transform(wanted.lines, quantities.begin(), &wanted_line::quantity);
  const std::span<const std::int64_t> all_ids = ids;
  const std::span<const std::int32_t> all_quantities = quantities;

  auto buy = co_await db.begin();
  // The rows are locked in the order of their ids, so that two orders never wait for each other.
  const auto [locked, found] = co_await when_all(
      buy.execute("select id from products where id = any($1::bigint[]) order by id for update",
                  all_ids),
      buy.all<taken>(arena,
                     "update products p set stock = p.stock - w.quantity "
                     "from unnest($1::bigint[], $2::int[]) as w(product_id, quantity) "
                     "where p.id = w.product_id and p.stock >= w.quantity "
                     "returning p.id, p.name, p.price_cents",
                     all_ids, all_quantities));
  if (found.size() != ids.size()) {
    co_await buy.rollback();
    co_return std::nullopt;
  }

  // They came in the server's order. The answer has them by their ids.
  const auto prices = list_of<std::int32_t>(arena, count);
  const auto lines = list_of<order_line>(arena, count);
  order out{.id = 0, .placed_at = {}, .total_cents = 0, .lines = lines};
  for (std::size_t i = 0; i < count; ++i) {
    const taken& it = *std::ranges::find(found, ids[i], &taken::id);
    lines[i] = {it.id, it.name, quantities[i], it.price_cents};
    out.total_cents += std::int64_t{it.price_cents} * quantities[i];
    prices[i] = it.price_cents;
  }
  std::ranges::sort(lines, {}, &order_line::product_id);

  const auto [written, kept] = co_await when_all(
      buy.one<placed>("with placed as ( "
                      "insert into orders (customer_id, total_cents) values ($1, $2) "
                      "returning id, placed_at "
                      "), kept as ( "
                      "insert into order_lines (order_id, product_id, quantity, price_cents) "
                      "select placed.id, l.* "
                      "from placed, unnest($3::bigint[], $4::int[], $5::int[]) as l "
                      ") select id, placed_at from placed",
                      customer, out.total_cents, all_ids, all_quantities,
                      std::span<const std::int32_t>(prices)),
      buy.commit());
  out.id = written->id;
  out.placed_at = at(written->placed_at);
  co_return out;
}

inline task<order_list> orders(postgres::database& db, alloc::arena& arena, std::int64_t customer) {
  struct row {
    std::int64_t id;
    utc_time placed_at;
    std::int64_t total_cents;
  };
  const auto rows = co_await db.all<row>("select id, placed_at, total_cents from orders "
                                         "where customer_id = $1 order by id desc limit 20",
                                         customer);
  const auto out = list_of<listed_order>(arena, rows.size());
  std::ranges::transform(rows, out.begin(), [](const row& each) {
    return listed_order{each.id, at(each.placed_at), each.total_cents};
  });
  co_return order_list{out};
}

inline task<std::optional<order>> order_of(postgres::database& db, alloc::arena& arena,
                                           std::int64_t id, std::int64_t customer) {
  struct row {
    std::int64_t id;
    utc_time placed_at;
    std::int64_t total_cents, product_id;
    std::string_view name;
    std::int32_t quantity, price_cents;
  };
  const auto rows = co_await db.all<row>(
      arena,
      "select o.id, o.placed_at, o.total_cents, l.product_id, p.name, l.quantity, l.price_cents "
      "from orders o join order_lines l on l.order_id = o.id join products p on p.id = "
      "l.product_id where o.id = $1 and o.customer_id = $2 order by l.product_id",
      id, customer);
  if (rows.empty())
    co_return std::nullopt;
  const auto lines = list_of<order_line>(arena, rows.size());
  std::ranges::transform(rows, lines.begin(), [](const row& each) {
    return order_line{each.product_id, each.name, each.quantity, each.price_cents};
  });
  co_return order{rows[0].id, at(rows[0].placed_at), rows[0].total_cents, lines};
}

} // namespace shop::store
