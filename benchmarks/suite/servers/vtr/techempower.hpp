// The tests of benchmarks/suite/techempower.md, beside the shop: what each takes and gives, and
// its statements. A request's rows, and the tasks that ask for them, lie in its arena.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/postgres/batch.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/page.hpp>
#include <vtr/web/routes.hpp>

#include "cached.hpp"
#include "in_arena.hpp"
#include "services.hpp"

namespace shop::techempower {

inline constexpr std::int32_t rows = 10'000;

struct greeting {
  std::string_view message;
  static constexpr auto json = json::members();
};

struct world {
  std::int32_t id, randomnumber;
  static constexpr auto json = json::fields("id", &world::id, "randomNumber", &world::randomnumber);
};
using worlds = std::span<const world>;

// How many rows are asked for, from 1 to 500; what is no number counts as 1.
struct count {
  static constexpr std::int32_t most = 500;
  std::int32_t value = 1;

  static std::optional<count> from_text(std::string_view text) noexcept {
    const auto number = charconv::to_integer<std::int32_t>(text);
    if (number)
      return count{std::clamp(*number, 1, most)};
    if (number.error() == charconv::error::invalid)
      return std::nullopt;
    return count{text.starts_with('-') ? 1 : most}; // too large for an int32
  }
};
using queries = web::query<"queries", count>;

// An id, or a number to keep.
inline std::int32_t drawn(services& with) { return with.luck.between(1, rows); }

inline std::span<std::int32_t> drawn_ids(services& with, count wanted, alloc::arena& arena) {
  const auto ids = list_of<std::int32_t>(arena, static_cast<std::size_t>(wanted.value));
  std::ranges::generate(ids, [&] { return drawn(with); });
  return ids;
}

inline constexpr char find_world[] = "select id, randomnumber from world where id = $1";
inline constexpr char find_cached_world[] =
    "select id, randomnumber from cachedworld where id = $1";

// The rows of these ids, with a statement for each, all of them in one batch.
inline task<std::span<world>>
rows_of(postgres::database& db, alloc::arena& arena,
        postgres::statement<postgres::runs_in::shared_connection, std::int32_t> find,
        std::span<const std::int32_t> ids) {
  postgres::batch asks(db, arena);
  const auto found = list_of<postgres::answer<std::optional<world>>>(arena, ids.size());
  std::ranges::transform(ids, found.begin(),
                         [&](std::int32_t id) { return asks.one<world>(find, id); });
  co_await asks.run();
  const auto out = list_of<world>(arena, ids.size());
  std::ranges::transform(found, out.begin(), [](const auto& each) {
    const std::optional<world>& row = each.get();
    if (!row)
      raise<state_conflict>(errc::not_found);
    return *row;
  });
  co_return out;
}

inline task<void> renew(postgres::database& db, alloc::arena& arena, worlds changed) {
  const auto ids = list_of<std::int32_t>(arena, changed.size());
  const auto numbers = list_of<std::int32_t>(arena, changed.size());
  std::ranges::transform(changed, ids.begin(), &world::id);
  std::ranges::transform(changed, numbers.begin(), &world::randomnumber);
  co_await db.execute(
      "with locked as ( "
      "select id from world where id = any($1::int[]) order by id for no key update "
      ") update world w set randomnumber = n.number "
      "from unnest($1::int[], $2::int[]) as n(id, number) join locked using (id) "
      "where w.id = n.id",
      std::span<const std::int32_t>(ids), std::span<const std::int32_t>(numbers));
}

using cached_worlds = recent_rows<world, rows>; // of `cachedworld`

inline std::string_view plaintext() { return "Hello, World!"; }
inline greeting hello() { return {"Hello, World!"}; }

inline web::handler_task<world> one(services& with, web::arena&) {
  const auto found = co_await with.database.one<world>(find_world, drawn(with));
  if (!found)
    raise<state_conflict>(errc::not_found);
  co_return *found;
}

inline web::handler_task<worlds> several(services& with, queries wanted, web::arena& arena) {
  co_return co_await rows_of(with.database, arena, find_world,
                             drawn_ids(with, wanted.value, arena));
}

// As many ids as wanted, all of them different.
inline std::span<std::int32_t> different_ids(services& with, count wanted, alloc::arena& arena) {
  const auto ids = list_of<std::int32_t>(arena, static_cast<std::size_t>(wanted.value));
  std::array<bool, rows + 1> taken{};
  for (std::int32_t& each : ids)
    do
      each = drawn(with);
    while (std::exchange(taken[static_cast<std::size_t>(each)], true));
  return ids;
}

inline web::handler_task<worlds> update(services& with, queries wanted, web::arena& arena) {
  const auto found =
      co_await rows_of(with.database, arena, find_world, different_ids(with, wanted.value, arena));
  for (world& each : found)
    each.randomnumber = drawn(with);
  co_await renew(with.database, arena, found);
  co_return found;
}

// Reads what the cache lacks, with a statement for each row.
inline web::handler_task<worlds> cached(services& with, cached_worlds& kept,
                                        web::query<"count", count> wanted, web::arena& arena) {
  const auto ids = drawn_ids(with, wanted.value, arena);
  const auto all = list_of<world>(arena, ids.size());
  const auto lacking = list_of<std::int32_t>(arena, ids.size());
  std::size_t found = 0, missing = 0;
  kept.look_up(
      ids, [&](const world& row) { all[found++] = row; },
      [&](std::int32_t id) { lacking[missing++] = id; });
  if (missing != 0) {
    const auto read =
        co_await rows_of(with.database, arena, find_cached_world, lacking.first(missing));
    std::ranges::copy(read, all.begin() + static_cast<std::ptrdiff_t>(found));
    kept.keep(read);
  }
  co_return all;
}

struct fortune {
  std::int32_t id;
  std::string_view message;
};

inline web::handler_task<web::page> fortunes(services& with, web::arena& arena,
                                             http::response& answer) {
  const auto kept = co_await with.database.all<fortune>(arena, "select id, message from fortune");
  const auto all = list_of<fortune>(arena, kept.size() + 1);
  std::ranges::copy(kept, all.begin());
  all.back() = {0, "Additional fortune added at request time."};
  std::ranges::sort(all, {}, &fortune::message);

  web::page out(answer);
  out.add<"<!DOCTYPE html><html><head><title>Fortunes</title></head><body><table>"
          "<tr><th>id</th><th>message</th></tr>">();
  for (const fortune& each : all)
    out.add<"<tr><td>{id}</td><td>{message}</td></tr>">(each);
  out.add<"</table></body></html>">();
  co_return out;
}

using tests =
    web::group<"", web::get<"/plaintext", plaintext>, web::get<"/json", hello>,
               web::get<"/db", one>, web::get<"/queries", several>, web::get<"/fortunes", fortunes>,
               web::get<"/updates", update>, web::get<"/cached-queries", cached>>;

} // namespace shop::techempower
