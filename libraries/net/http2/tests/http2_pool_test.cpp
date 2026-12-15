// The HTTP/2 server's connection buffers (server.hpp, "Memory"): what a connection holds
// idle and busy, buffers smaller than a frame, and a pool that runs dry: back-pressure,
// not a failure. A connection that finds no pair of buffers waits for one, holding none
// meanwhile, and is served once buffers come back; one that waits past idle_timeout is
// closed, counted in no_buffer. A request waits for its output buffer and its body's up
// to read_timeout; then the connection closes, or the stream is refused. Over simulated
// streams with a virtual clock.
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

// Answers "ok N", N the body's size, and "long" when the request carried x-long.
struct sized_h {
  void operator()(const http::request& rq, http::response& rs) {
    (void)rs.write("ok ");
    (void)rs.write_number(rq.body.size());
    if (!rq.head.find("x-long").empty())
      (void)rs.write(" long");
  }
};
// Connection buffers just large enough for an output buffer (response_room + 64): every
// DATA or HEADERS frame longer than that comes in pieces.
constexpr std::size_t small_buffer =
    http2::server_connection<sim::legacy::stream, exec::executor, sized_h>::response_room + 64;
using small_fixture = fixture_t<sized_h, small_buffer>;
using sized_fixture = fixture_t<sized_h>;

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

task<void> send(client_t& c, http2::client_request rq, slot& sl, bool* done) {
  const http2::client_request rqs[] = {rq};
  http2::client_response rs[] = {sl.r};
  (void)co_await c.exchange(rqs, rs);
  sl.r = rs[0];
  *done = true;
}

// Runs `f` for `span` of virtual time (nothing it waits for ends it).
template <class F>
void idle(F& f, duration span) {
  (void)f.run_until([] { return false; }, span);
}

} // namespace

TEST_CASE("h2 pool: with connection buffers smaller than a frame, long DATA and header "
          "frames come in pieces and the connection is served") {
  small_fixture f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::string value(6000, 'v'); // a HEADERS frame longer than the buffer
  const http::field long_field[] = {{"x-long", value}};
  const std::string fits(3000, 'b');  // a DATA frame inside it
  const std::string body(10000, 'b'); // one longer than it, and than the body's buffer
  slot s1, s2, s3, s4;
  bool d1 = false, d2 = false, d3 = false, d4 = false;
  f.ex.spawn(send(c, {.authority = "h", .path = "/", .fields = long_field}, s1, &d1));
  REQUIRE(f.run_until([&] { return d1; }, seconds(5)));
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(fits)}, s2, &d2));
  REQUIRE(f.run_until([&] { return d2; }, seconds(5)));
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, s3, &d3));
  REQUIRE(f.run_until([&] { return d3; }, seconds(5)));
  f.ex.spawn(send(c, {.authority = "h", .path = "/"}, s4, &d4));
  REQUIRE(f.run_until([&] { return d4; }, seconds(5)));
  CHECK_EQ(s1.r.status, 200);
  CHECK_EQ(s1.text(), "ok 0 long");
  CHECK_EQ(s2.r.status, 200);
  CHECK_EQ(s2.text(), "ok 3000");
  CHECK_EQ(s3.r.status, 413); // over the body's buffer; its frames still read to the end
  CHECK_EQ(s4.r.status, 200);
  CHECK_EQ(f.sstats.no_buffer, 0u);
  CHECK(!c.protocol().failed());
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 pool: an idle connection holds its input buffer alone, a busy one its output "
          "and a body's too") {
  sized_fixture f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot s1, s2;
  bool d1 = false, d2 = false;
  f.ex.spawn(get(c, s1, &d1));
  REQUIRE(f.run_until([&] { return d1; }, seconds(5)));
  idle(f, milliseconds(200));
  CHECK_EQ(f.conn_pool.stats().live_bytes, f.conn_pool.buffer_size()); // in_ only
  CHECK_EQ(f.sstats.buffers_peak, 2u);
  const std::string body(100, 'b');
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, s2, &d2));
  REQUIRE(f.run_until([&] { return d2; }, seconds(5)));
  CHECK_EQ(s2.text(), "ok 100");
  CHECK_EQ(f.sstats.buffers_peak, 3u); // in, out and the body
  idle(f, milliseconds(200));
  CHECK_EQ(f.conn_pool.stats().live_bytes, f.conn_pool.buffer_size());
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 pool: a request that finds the pool dry waits for its output buffer, then for "
          "its body's, then is served") {
  sized_fixture f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot s1, s2;
  bool d1 = false, d2 = false;
  f.ex.spawn(get(c, s1, &d1));
  REQUIRE(f.run_until([&] { return d1; }, seconds(5)));
  idle(f, milliseconds(200));
  std::vector<lease> held = drain(f.conn_pool);
  const std::string body(100, 'b');
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, s2, &d2));
  CHECK(!f.run_until([&] { return d2; }, seconds(2)));
  const std::uint64_t waited = f.sstats.buffer_waits;
  CHECK(waited > 0u);
  held.pop_back(); // its output
  CHECK(!f.run_until([&] { return d2; }, seconds(2)));
  CHECK(f.sstats.buffer_waits > waited); // then its body's
  held.pop_back();
  REQUIRE(f.run_until([&] { return d2; }, seconds(2)));
  CHECK_EQ(s2.r.status, 200);
  CHECK_EQ(s2.text(), "ok 100");
  CHECK_EQ(f.sstats.refused_no_buffer, 0u);
  CHECK_EQ(f.sstats.no_buffer, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 pool: a body that finds no buffer until read_timeout is refused, retryable") {
  sized_fixture f;
  f.scfg.read_timeout = seconds(3);
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot s1, s2, s3;
  bool d1 = false, d2 = false, d3 = false;
  f.ex.spawn(get(c, s1, &d1));
  REQUIRE(f.run_until([&] { return d1; }, seconds(5)));
  idle(f, milliseconds(200));
  std::vector<lease> held = drain(f.conn_pool);
  held.pop_back(); // one: the output's
  const std::string body(100, 'b');
  const instant start = f.w.now();
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, s2, &d2));
  REQUIRE(f.run_until([&] { return d2; }, seconds(10)));
  CHECK(f.w.now() - start >= seconds(3));
  CHECK(f.w.now() - start < seconds(4));
  CHECK(s2.r.result == http2::outcome::refused);
  CHECK(s2.r.code == http2::error_code::refused_stream);
  CHECK_EQ(f.sstats.refused_no_buffer, 1u);
  const auto tries = static_cast<std::uint64_t>(3000 / f.scfg.accept_backoff.count_ms());
  CHECK(f.sstats.buffer_waits <= tries + 1); // paused between tries, not a spin
  held.clear();
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, s3, &d3));
  REQUIRE(f.run_until([&] { return d3; }, seconds(5)));
  CHECK_EQ(s3.text(), "ok 100");
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 pool: a request that finds no output buffer until read_timeout closes the "
          "connection, counted in no_buffer") {
  sized_fixture f;
  f.scfg.read_timeout = seconds(3);
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot s1, s2;
  bool d1 = false, d2 = false;
  f.ex.spawn(get(c, s1, &d1));
  REQUIRE(f.run_until([&] { return d1; }, seconds(5)));
  idle(f, milliseconds(200));
  const std::vector<lease> held = drain(f.conn_pool);
  const instant start = f.w.now();
  f.ex.spawn(get(c, s2, &d2));
  REQUIRE(f.run_until([&] { return f.sstats.no_buffer == 1; }, seconds(10)));
  CHECK(f.w.now() - start >= seconds(3));
  CHECK(f.w.now() - start < seconds(4));
  REQUIRE(f.run_until([&] { return d2; }, seconds(5)));
  CHECK(s2.r.result != http2::outcome::complete);
  CHECK_EQ(f.sstats.requests, 1u);
}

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
