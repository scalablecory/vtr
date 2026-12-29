// The tests of benchmarks/suite/techempower.md, beside the shop: what each takes and gives, and
// its statements. A request's rows, and the tasks that ask for them, lie in its arena.
#pragma once

#include <algorithm>
#include <bitset>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/arena_allocator.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all_range.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/page.hpp>
#include <vtr/web/routes.hpp>

#include "cached.hpp"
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
using worlds = alloc::arena_std_vector<world>;

// How many rows are asked for, from 1 to 500; what is no number counts as 1.
struct count {
  static constexpr std::int32_t most = 500;
  std::int32_t value = 1;

  static std::optional<count> from_text(std::string_view text) noexcept {
    std::int32_t number = 0;
    const char* const end = text.data() + text.size();
    const auto [last, wrong] = std::from_chars(text.data(), end, number);
    if (last != end || wrong == std::errc::invalid_argument)
      return std::nullopt;
    if (wrong == std::errc::result_out_of_range)
      number = text.starts_with('-') ? 1 : most;
    return count{std::clamp(number, 1, most)};
  }
};
using queries = web::query<"queries", count>;

// An id, or a number to keep.
inline std::int32_t drawn(services& with) { return with.luck.between(1, rows); }

inline task<world> world_of(postgres::database& db, std::int32_t id) {
  const auto found = co_await db.one<world>("select id, randomnumber from world where id = $1", id);
  if (!found)
    raise<state_conflict>(errc::not_found);
  co_return *found;
}

// A statement for each, all of them on their way at once.
inline task<worlds> worlds_of(postgres::database& db, alloc::arena& arena,
                              std::span<const std::int32_t> ids) {
  alloc::arena_std_vector<task<world>> asked(arena);
  asked.reserve(ids.size());
  for (const std::int32_t id : ids)
    asked.push_back(world_of(db, id));
  co_return co_await when_all(std::move(asked));
}

inline task<void> renew(postgres::database& db, alloc::arena& arena,
                        std::span<const world> changed) {
  alloc::arena_std_vector<std::int32_t> ids(arena), numbers(arena);
  ids.reserve(changed.size());
  numbers.reserve(changed.size());
  for (const world& each : changed) {
    ids.push_back(each.id);
    numbers.push_back(each.randomnumber);
  }
  co_await db.execute(
      "with locked as ( "
      "select id from world where id = any($1::int[]) order by id for no key update "
      ") update world w set randomnumber = n.number "
      "from unnest($1::int[], $2::int[]) as n(id, number) join locked using (id) "
      "where w.id = n.id",
      std::span<const std::int32_t>(ids), std::span<const std::int32_t>(numbers));
}

using cached_worlds = recent_rows<world>; // of `cachedworld`

inline task<world> cached_world_of(postgres::database& db, std::int32_t id) {
  const auto found =
      co_await db.one<world>("select id, randomnumber from cachedworld where id = $1", id);
  if (!found)
    raise<state_conflict>(errc::not_found);
  co_return *found;
}

inline std::string_view plaintext() { return "Hello, World!"; }
inline greeting hello() { return {"Hello, World!"}; }

inline web::handler_task<world> one(services& with, web::arena&) {
  co_return co_await world_of(with.database, drawn(with));
}

inline web::handler_task<worlds> several(services& with, queries wanted, web::arena& arena) {
  alloc::arena_std_vector<std::int32_t> ids(arena);
  ids.reserve(static_cast<std::size_t>(wanted.value.value));
  for (std::int32_t i = 0; i < wanted.value.value; ++i)
    ids.push_back(drawn(with));
  co_return co_await worlds_of(with.database, arena, ids);
}

// As many ids as wanted, all of them different.
inline alloc::arena_std_vector<std::int32_t> different_ids(services& with, count wanted,
                                                           alloc::arena& arena) {
  alloc::arena_std_vector<std::int32_t> ids(arena);
  ids.reserve(static_cast<std::size_t>(wanted.value));
  std::bitset<rows + 1> taken;
  while (std::cmp_less(ids.size(), wanted.value))
    if (const std::int32_t id = drawn(with); !taken.test(static_cast<std::size_t>(id))) {
      taken.set(static_cast<std::size_t>(id));
      ids.push_back(id);
    }
  return ids;
}

inline web::handler_task<worlds> update(services& with, queries wanted, web::arena& arena) {
  const alloc::arena_std_vector<std::int32_t> ids = different_ids(with, wanted.value, arena);
  worlds found = co_await worlds_of(with.database, arena, ids);
  for (world& each : found)
    each.randomnumber = drawn(with);
  co_await renew(with.database, arena, found);
  co_return found;
}

// Reads what the cache lacks, with a statement for each row.
inline web::handler_task<worlds> cached(services& with, cached_worlds& kept,
                                        web::query<"count", count> wanted, web::arena& arena) {
  alloc::arena_std_vector<std::int32_t> ids(arena);
  ids.reserve(static_cast<std::size_t>(wanted.value.value));
  for (std::int32_t i = 0; i < wanted.value.value; ++i)
    ids.push_back(drawn(with));

  worlds all(arena);
  all.reserve(ids.size());
  alloc::arena_std_vector<task<world>> asked(arena);
  asked.reserve(ids.size());
  kept.look_up(
      ids, [&](const world& row) { all.push_back(row); },
      [&](std::int32_t id) { asked.push_back(cached_world_of(with.database, id)); });
  if (!asked.empty()) {
    const worlds read = co_await when_all(std::move(asked));
    kept.keep(read);
    all.insert(all.end(), read.begin(), read.end());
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
  alloc::arena_std_vector<fortune> all(arena);
  all.reserve(kept.size() + 1);
  all.assign(kept.begin(), kept.end());
  all.push_back({0, "Additional fortune added at request time."});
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
