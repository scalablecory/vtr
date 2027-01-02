// http3::server with several connections: the state it keeps for each, reached from the QUIC
// connection and gone with it, the deadlines that give a turn to the connection that is due
// and to no other, and the count of each address's connections (detail/address_shares.hpp).
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "http3_server_scenario.hpp"

using namespace http3_server_scenario;

namespace {

using h3::detail::address_shares;

task<void> rest(exec::executor& ex, time::duration span, bool& over) {
  co_await io::pause_until(ex, ex.now() + span, io::cancel_token{});
  over = true;
}
// `span` goes by, also when nothing happens in it.
template <class Scenario>
void settle(Scenario& sc, time::duration span = time::milliseconds(200)) {
  bool over = false;
  sc.fx.ex.spawn(rest(sc.fx.ex, span, over));
  REQUIRE(sc.fx.run_until([&] { return over; }));
}

// Waits until its connection's end stops it.
struct waiting_handler {
  exec::executor* ex = nullptr;
  std::size_t running = 0;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    ++running;
    co_await io::pause_until(*ex, ex->now() + time::seconds(20), rq.stop());
    --running;
    (void)rs.write("late");
  }
};

constexpr time::duration idle = time::seconds(2);

// How many turns the server gives around the idle deadline of the first of its connections,
// with `others` beside it that were used a second later.
std::uint64_t turns_at_a_deadline(std::uint8_t others) {
  buffered_handler h;
  h3::server_config cfg;
  cfg.idle_timeout = idle;
  scenario<buffered_handler, alloc::default_pool, 3> sc(h, {.latency = time::milliseconds(5)}, 1,
                                                        cfg);
  std::vector<std::unique_ptr<peer>> peers;
  for (std::uint8_t i = 0; i <= others; ++i) {
    peers.push_back(std::make_unique<peer>(sc.fx, at(2, static_cast<std::uint16_t>(50001 + i)),
                                           static_cast<std::uint8_t>(11 + i)));
    sc.fx.ex.spawn(dial(sc.fx, *peers.back()));
    REQUIRE(sc.fx.run_until([&] { return peers.back()->app.requests[0].done; }));
    if (i == 0)
      settle(sc, time::seconds(1));
  }
  settle(sc, time::milliseconds(700));
  CHECK_EQ(sc.stats.idle_closes, 0u);
  const std::uint64_t before = sc.dstats.turns;
  settle(sc, time::milliseconds(600));
  CHECK_EQ(sc.stats.idle_closes, 1u);
  return sc.dstats.turns - before;
}

} // namespace

TEST_CASE("http3 server: a deadline gives turns to its own connection and to no other") {
  CHECK_EQ(turns_at_a_deadline(2), turns_at_a_deadline(0));
}

TEST_CASE("http3 server: each connection has its deadline, whichever comes first") {
  buffered_handler h;
  h3::server_config cfg;
  cfg.idle_timeout = idle;
  scenario<buffered_handler, alloc::default_pool, 3> sc(h, {.latency = time::milliseconds(5)}, 1,
                                                        cfg);
  peer a(sc.fx, at(2, 50001), 11), b(sc.fx, at(2, 50002), 12);
  sc.fx.ex.spawn(dial(sc.fx, a));
  REQUIRE(sc.fx.run_until([&] { return a.app.requests[0].done; }));
  settle(sc, time::seconds(1));
  sc.fx.ex.spawn(dial(sc.fx, b));
  REQUIRE(sc.fx.run_until([&] { return b.app.requests[0].done; }));
  // The first is used again, so its deadline moves behind the second's; the timer is still
  // set for the time where it was.
  a.app.requests.push_back(get("/again"));
  settle(sc, time::milliseconds(500));
  poke(sc);
  REQUIRE(sc.fx.run_until([&] { return a.app.requests[1].done; }));
  const time::instant used = sc.fx.ex.now();
  REQUIRE(sc.fx.run_until([&] { return sc.stats.idle_closes == 1; }));
  settle(sc, time::milliseconds(50));
  CHECK(!b.app.goaways.empty());
  CHECK(a.app.goaways.empty());
  REQUIRE(sc.fx.run_until([&] { return sc.stats.idle_closes == 2; }));
  CHECK(sc.fx.ex.now() >= used + idle - time::milliseconds(50));
  CHECK(sc.fx.ex.now() < used + idle + time::milliseconds(300));
}

TEST_CASE("http3 server: a connection made anew for another client ends its state and its "
          "handlers without a turn") {
  waiting_handler h;
  scenario<waiting_handler, alloc::default_pool, 3> sc(h);
  h.ex = &sc.fx.ex;
  peer a(sc.fx, at(2, 50001), 11), b(sc.fx, at(2, 50002), 12);
  sc.fx.ex.spawn(dial(sc.fx, a));
  REQUIRE(sc.fx.run_until([&] { return h.running == 1; }));
  sc.fx.ex.spawn(dial(sc.fx, b));
  REQUIRE(sc.fx.run_until([&] { return h.running == 2; }));
  CHECK_EQ(sc.server.sessions(), 2u);
  quic::connection& first = sc.srv->conn[0];
  REQUIRE(first.user() != nullptr);
  first.reset();
  CHECK(first.user() == nullptr);
  CHECK_EQ(h.running, 2u); // stopped, and not resumed from in there
  REQUIRE(sc.fx.run_until([&] { return h.running == 1; }, time::milliseconds(1)));
  CHECK_EQ(sc.server.sessions(), 1u);
  CHECK_EQ(sc.server.running(), 1u);
}

TEST_CASE("http3 server: the state of a connection without a handler goes with it at once") {
  buffered_handler h;
  h3::server_config cfg;
  cfg.idle_timeout = idle; // its deadline is waited for
  scenario<buffered_handler, alloc::default_pool, 3> sc(h, {.latency = time::milliseconds(5)}, 1,
                                                        cfg);
  peer a(sc.fx, at(2, 50001), 11);
  sc.fx.ex.spawn(dial(sc.fx, a));
  REQUIRE(sc.fx.run_until([&] { return a.app.requests[0].done; }));
  settle(sc);
  CHECK_EQ(sc.server.sessions(), 1u);
  sc.srv->conn[0].reset();
  CHECK_EQ(sc.server.sessions(), 0u);
  settle(sc, idle * 2);
  CHECK_EQ(sc.stats.idle_closes, 0u);
}

TEST_CASE("http3 server: a connection has no user once the server has ended") {
  buffered_handler h;
  scenario<buffered_handler, alloc::default_pool, 3> sc(h);
  peer a(sc.fx, at(2, 50001), 11);
  sc.fx.ex.spawn(dial(sc.fx, a));
  REQUIRE(sc.fx.run_until([&] { return a.app.requests[0].done; }));
  CHECK(sc.srv->conn[0].user() != nullptr);
  REQUIRE(sc.fx.shutdown());
  CHECK(sc.served);
  CHECK(sc.srv->conn[0].user() == nullptr);
  CHECK_EQ(sc.server.sessions(), 0u);
}

TEST_CASE("http3 server: an address's count is what a plain table of all addresses says") {
  heap_meter meter;
  alloc::arena_memory memory{
      .take = meter_take, .give = meter_give, .ctx = &meter, .keep_spare = false};
  {
    address_shares shares(memory);
    std::map<std::vector<std::uint8_t>, std::pair<address_shares::share*, std::size_t>> plain;
    std::uint32_t random = 7;
    const auto draw = [&random](std::uint32_t below) {
      random = random * 1664525u + 1013904223u;
      return (random >> 8) % below;
    };
    for (int step = 0; step < 20000; ++step) {
      // Few enough to meet again, and many that differ in one bit alone, the first or the last.
      io::ipv6_address address;
      address.bytes[15] = static_cast<std::uint8_t>(draw(8));
      address.bytes[draw(2) == 0 ? 0 : 7] = static_cast<std::uint8_t>(1u << draw(8));
      auto& [record, count] =
          plain[std::vector<std::uint8_t>(address.bytes.begin(), address.bytes.end())];
      // Twenty comings for one leaving, then the other way about, so it fills and empties.
      const bool fills = step / 2000 % 2 == 0;
      const bool comes = (draw(20) != 0) == fills;
      if (comes) {
        address_shares::share* const found = shares.find(address);
        REQUIRE(found != nullptr);
        CHECK_EQ(found->live, count);
        CHECK(found->address == address);
        CHECK(count == 0 || found == record);
        record = found;
        ++found->live;
        ++count;
      } else if (count != 0) {
        --record->live;
        --count;
        shares.give(*record);
      }
    }
    std::size_t with_any = 0;
    for (auto& [bytes, entry] : plain)
      with_any += entry.second != 0 ? 1 : 0;
    CHECK_EQ(meter.out, with_any * sizeof(address_shares::share));
    for (auto& [bytes, entry] : plain) {
      if (entry.second == 0)
        continue;
      entry.first->live = 0;
      shares.give(*entry.first);
    }
  }
  CHECK_EQ(meter.out, 0u);
}
