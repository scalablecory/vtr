// What the shop works with: its database, its cache, its passwords, and what it asks its network
// for. Each core that serves has one of its own.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/argon2.hpp>
#include <vtr/exec/core_use.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/json/bounded.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/net/network.hpp>
#include <vtr/passwords/keeper.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connection.hpp>

#include "in_arena.hpp"
#include "models.hpp"
#if __STDC_HOSTED__
#include "tally.hpp"
#else
#include "tally_in_image.hpp"
#endif

namespace shop {

using namespace vtr;

// Where the shop finds its servers: "127.0.0.1:5432".
struct places {
  std::string_view postgres, memcached;
  std::uint32_t connections = 100; // to PostgreSQL at most, from all cores together
};

// The address of the shop's database on that server.
inline json::bounded<char, 80> database_at(std::string_view server) {
  json::bounded<char, 80> out;
  for (const std::string_view part : {std::string_view("shop@"), server, std::string_view("/shop")})
    for (const char c : part)
      if (!out.push_back(c))
        raise<out_of_space>();
  return out;
}

// How much each core computes, where the shop is a machine; empty under an operating system.
using watched_cores = std::span<const exec::shared_core_watch>;

struct services {
  template <net::network Network>
  services(Network& net, const places& where, watched_cores by = {})
      : loop(&net.loop()), cores(by), database(net, {.address = database_at(where.postgres).view(),
                                                     .password = "shop",
                                                     .connections = where.connections}),
        sessions(net, {.address = where.memcached, .within = 1_s}),
        passwords(net.loop(), crypto::argon2_cost::small_machine(), net.entropy()),
        chance(net.entropy()), luck(random::generator::from(net.entropy())),
        clock(net.wall_clock()), counting(net) {}

  // What this core has counted.
  [[nodiscard]] counters counted() const {
    const auto ns = [](time::duration time) { return static_cast<std::uint64_t>(time.ns); };
    const auto db = database.stats();
    const auto cache = sessions.stats();
    return {
        .postgres = {db.connections, db.behind, db.waited, ns(db.waited_for)},
        .memcached = {cache.connected ? 1u : 0u, cache.behind, cache.waited, ns(cache.waited_for)},
        .busy_ns = {}};
  }
  // All cores until now, whichever asks. Throws: out_of_space.
  [[nodiscard]] std::span<const core_time> worked(alloc::arena& arena) const {
    const auto out = list_of<core_time>(arena, cores.size());
    const time::instant now = loop->now();
    for (std::size_t core = 0; core < out.size(); ++core) {
      const exec::core_use its = cores[core].at(now);
      out[core] = {static_cast<std::uint64_t>(its.busy.ns),
                   static_cast<std::uint64_t>(its.elapsed.ns)};
    }
    return out;
  }

  exec::executor* loop;
  watched_cores cores;
  postgres::database database;
  memcached::cache sessions;
  passwords::keeper passwords;
  random::entropy_ref chance; // for secrets
  random::generator luck;     // for the rows of the tests in techempower.hpp
  tls::clock_ref clock;
  tally counting;
};

} // namespace shop
