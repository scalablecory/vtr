// What the shop works with: its database, its cache, its passwords, and what it asks its network
// for. Each core that serves has one of its own.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/crypto/argon2.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/net/network.hpp>
#include <vtr/passwords/keeper.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connection.hpp>

#include "models.hpp"
#include "tally.hpp"

namespace shop {

using namespace vtr;

// Where the shop finds its servers: "127.0.0.1:5432".
struct places {
  std::string_view postgres, memcached;
  std::uint32_t connections = 100; // to PostgreSQL at most, from all cores together
};

struct services {
  template <net::network Network>
  services(Network& net, const places& where)
      : database(net, {.address = "shop@" + std::string(where.postgres) + "/shop",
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

  postgres::database database;
  memcached::cache sessions;
  passwords::keeper passwords;
  random::entropy_ref chance; // for secrets
  random::generator luck;     // for the rows of the tests in techempower.hpp
  tls::clock_ref clock;
  tally counting;
};

} // namespace shop
