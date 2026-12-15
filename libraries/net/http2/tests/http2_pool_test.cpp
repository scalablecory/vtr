// The HTTP/2 server's connection buffers when its pool runs dry (server.hpp's README,
// "Limits"): back-pressure, not a failure. A connection that finds no pair of buffers
// waits for one, holding none meanwhile, and is served once buffers come back; one that
// waits past idle_timeout is closed, counted in no_buffer. Over simulated streams with a
// virtual clock.
#include "adapter_fixture.hpp"
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

struct ok_h {
  void operator()(const http::request&, http::response& rs) { (void)rs.write("ok"); }
};
using fixture = fixture_t<ok_h>;

// Takes every buffer `pool` has.
std::vector<lease> drain(buffer_pool& pool) {
  std::vector<lease> held;
  for (lease l = pool.try_acquire(); !l.empty(); l = pool.try_acquire())
    held.push_back(std::move(l));
  return held;
}

task<void> get(client_t& c, slot& sl, bool* done) {
  const http2::client_request rq[] = {{.authority = "h", .path = "/"}};
  http2::client_response rs[] = {sl.r};
  (void)co_await c.exchange(rq, rs);
  sl.r = rs[0];
  *done = true;
}

} // namespace

TEST_CASE("h2 pool: a connection that finds the pool dry waits for its buffers, then is "
          "served") {
  fixture f;
  std::vector<lease> held = drain(f.conn_pool);
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot sl;
  bool done = false;
  f.ex.spawn(get(c, sl, &done));
  CHECK(!f.run_until([&] { return done; }, seconds(2)));
  CHECK(f.sstats.buffer_waits > 0u);
  CHECK_EQ(f.sstats.no_buffer, 0u);
  CHECK_EQ(f.sstats.requests, 0u);
  held.clear();
  REQUIRE(f.run_until([&] { return done; }, seconds(5)));
  CHECK_EQ(sl.r.status, 200);
  CHECK_EQ(sl.text(), "ok");
  CHECK_EQ(f.sstats.no_buffer, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 pool: waiting connections hold no buffer, so one buffer pair coming back serves "
          "one of them") {
  fixture f;
  std::vector<lease> held = drain(f.conn_pool);
  held.pop_back(); // one buffer free: half a pair
  auto s1 = f.serve();
  auto s2 = f.serve();
  client_t c1(s1, f.ex, f.client_pool, f.ccfg, f.cstats);
  fixed_buffer_pool<32768, 2> second_client_pool; // a client takes two buffers
  client_t c2(s2, f.ex, second_client_pool, f.ccfg, f.cstats);
  slot sl1, sl2;
  bool done1 = false, done2 = false;
  f.ex.spawn(get(c1, sl1, &done1));
  f.ex.spawn(get(c2, sl2, &done2));
  CHECK(!f.run_until([&] { return done1 || done2; }, seconds(2)));
  held.pop_back(); // a second buffer: one pair
  REQUIRE(f.run_until([&] { return done1 || done2; }, seconds(2)));
  CHECK_EQ(f.sstats.no_buffer, 0u);
  held.clear();
  REQUIRE(f.run_until([&] { return done1 && done2; }, seconds(5)));
  CHECK_EQ(sl1.r.status, 200);
  CHECK_EQ(sl2.r.status, 200);
  REQUIRE(f.run(close(c1)));
  REQUIRE(f.run(close(c2)));
}

TEST_CASE("h2 pool: a connection that finds no buffers until idle_timeout is closed, counted in "
          "no_buffer") {
  fixture f;
  f.scfg.idle_timeout = seconds(5);
  const std::vector<lease> held = drain(f.conn_pool);
  const instant start = f.w.now();
  auto s = f.serve();
  REQUIRE(f.run_until([&] { return f.sstats.no_buffer == 1; }, seconds(30)));
  CHECK(f.w.now() - start >= seconds(5));
  CHECK(f.w.now() - start < seconds(6));
  CHECK_EQ(f.sstats.requests, 0u);
  // Paused between tries, not spinning: one try per accept_backoff.
  CHECK(f.sstats.buffer_waits > 0u);
  const auto tries = static_cast<std::uint64_t>(5000 / f.scfg.accept_backoff.count_ms());
  CHECK(f.sstats.buffer_waits <= tries + 1);
}
