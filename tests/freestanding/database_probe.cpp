// The clients of databases for every freestanding target, as network_probe.cpp has those of the
// web: templates over a network, on one of a board's kind that is broken. Built, never run.
#include "broken_board.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/net/run.hpp>
#include <vtr/postgres/batch.hpp>
#include <vtr/postgres/database.hpp>

namespace network_freestanding {

struct lamp {
  std::int64_t id;
  std::string_view name;
  std::optional<double> watts;
};

task<std::size_t> buy(board& net, alloc::arena& notes, io::cancel_token stop) {
  postgres::database shop(net, {.address = "shop@db.example/shop", .password = "word"});
  const auto found = co_await shop.one<lamp>("select id, name, watts from lamps where id = $1", 7);
  const auto all = co_await shop.all<lamp>("select id, name, watts from lamps");
  const auto names =
      co_await shop.all<std::string_view>(notes, "select name from lamps where name <> $1", "");
  postgres::batch asks(shop, notes);
  const auto one = asks.one<lamp>("select id, name, watts from lamps where id = $1", 7);
  const auto every = asks.all<lamp>("select id, name, watts from lamps where name <> $1", "");
  const auto gone = asks.execute("delete from lamps where id = $1", 7);
  co_await asks.run();
  const std::size_t in_batch =
      (one.get() ? 1U : 0U) + every.get().size() + static_cast<std::size_t>(gone.get());
  auto sale = co_await shop.begin(stop);
  if (sale)
    co_await vtr::when_all(sale->execute("delete from lamps where id = $1", 7, stop),
                           sale->commit());
  const auto opened = static_cast<std::size_t>(shop.stats().opened);
  co_return (found ? 1 : 0) + all.size() + names.size() + in_batch + opened;
}
task<std::size_t> remember(board& net, io::cancel_token stop) {
  memcached::cache kept(net, {.address = "cache.example"});
  const auto old = co_await kept.get("lamp", stop);
  const bool filled = co_await kept.fill(old, "blue", memcached::until_evicted);
  const auto now = co_await kept.find("lamp");
  const memcached::removal is = co_await kept.remove("lamp");
  co_await kept.remove_surely("lamp");
  co_return (filled == static_cast<bool>(now) ? 1U : 0U) +
      (is == memcached::removal::gone ? 1U : 0U) + static_cast<std::size_t>(kept.stats().opened);
}

} // namespace network_freestanding

std::size_t database_probe(network_freestanding::board& net, vtr::alloc::arena& notes);
std::size_t database_probe(network_freestanding::board& net, vtr::alloc::arena& notes) {
  return vtr::net::run(net, [&](network_freestanding::board& on) {
    return network_freestanding::buy(on, notes, {});
  });
}
std::size_t cache_probe(network_freestanding::board& net);
std::size_t cache_probe(network_freestanding::board& net) {
  return vtr::net::run(
      net, [](network_freestanding::board& on) { return network_freestanding::remember(on, {}); });
}
