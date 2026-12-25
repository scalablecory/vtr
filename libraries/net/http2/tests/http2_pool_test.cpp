// The HTTP/2 server's connection buffers (server.hpp, "Memory"): what a connection holds idle and
// busy, buffers smaller than a frame, and a pool that runs dry, which is out of memory answered at
// once (decision 0124): a connection that finds no pair of buffers is closed, counted in no_buffer;
// a request that finds no output buffer closes its connection; one that finds no buffer for its
// body is refused (REFUSED_STREAM); a streamed response that finds no response buffer is answered
// 503, or reset after its head. None waits for a buffer to come back, and the next connection or
// request is served once buffers are back. Over simulated streams with a virtual clock.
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

// Takes every buffer `pool` has (a fixed pool: the bound keeps a growing one from running
// until memory is gone).
std::vector<lease> drain(buffer_pool& pool) {
  std::vector<lease> held;
  for (lease l = pool.try_acquire(); !l.empty(); l = pool.try_acquire()) {
    held.push_back(std::move(l));
    REQUIRE(held.size() < 1024u);
  }
  return held;
}

// A streaming handler whose response pool runs dry while it writes: /dry takes every
// response buffer before its first write, /dry-late after a piece it wrote and flushed (the
// head out); any other path answers "ok". `refused` counts the writes that returned false.
struct dry_h {
  buffer_pool* pool = nullptr;
  exec::executor* ex = nullptr; // /dry-late sleeps a second after its refused write
  std::vector<lease> held;
  int refused = 0;
  vtr::task<void> stream(const http::request_head& head, auto&, auto& out) {
    const std::string_view path = head.target;
    if (path != "/dry" && path != "/dry-late") {
      (void)co_await out.write(std::string_view("ok"));
      co_return;
    }
    if (path == "/dry-late") {
      (void)co_await out.write(std::string_view("piece"));
      (void)co_await out.flush();
    }
    held = drain(*pool);
    const bool written = co_await out.write(std::string_view("more"));
    refused += written ? 0 : 1;
    if (path == "/dry-late") // still running: the reset goes out without waiting for its end
      (void)co_await ex->sleep_for(seconds(1));
  }
};
using dry_fixture = fixture_t<dry_h>;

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
  // Over the body's buffer, its frames in pieces: gathered into the stream's arena.
  CHECK_EQ(s3.r.status, 200);
  CHECK_EQ(s3.text(), "ok 10000");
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

TEST_CASE("h2 pool: a body that finds the pool dry is refused at once, retryable, and the "
          "next is served") {
  sized_fixture f;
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
  CHECK(f.w.now() - start < milliseconds(100)); // no wait for a buffer to come back
  CHECK(s2.r.result == http2::outcome::refused);
  CHECK(s2.r.code == http2::error_code::refused_stream);
  CHECK_EQ(f.sstats.refused_no_buffer, 1u);
  CHECK_EQ(f.sstats.no_buffer, 0u);
  held.clear();
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, s3, &d3));
  REQUIRE(f.run_until([&] { return d3; }, seconds(5)));
  CHECK_EQ(s3.text(), "ok 100");
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 pool: a request that finds no output buffer closes the connection at once, "
          "counted in no_buffer") {
  sized_fixture f;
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
  CHECK(f.w.now() - start < milliseconds(100));
  REQUIRE(f.run_until([&] { return d2; }, seconds(5)));
  CHECK(s2.r.result != http2::outcome::complete);
  CHECK_EQ(f.sstats.requests, 1u);
}

TEST_CASE("h2 pool: a connection that finds the pool dry is closed at once, counted in "
          "no_buffer, and the next one is served once buffers are back") {
  fixture f;
  std::vector<lease> held = drain(f.conn_pool);
  held.pop_back(); // one buffer free: half a pair, which the connection gives back
  const instant start = f.w.now();
  auto s1 = f.serve();
  REQUIRE(f.run_until([&] { return f.sstats.no_buffer == 1; }, seconds(10)));
  CHECK(f.w.now() - start < milliseconds(100)); // no wait for a buffer to come back
  CHECK_EQ(f.sstats.requests, 0u);
  CHECK_EQ(f.conn_pool.stats().live_bytes, held.size() * f.conn_pool.buffer_size());
  held.clear();
  auto s2 = f.serve();
  client_t c(s2, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot sl;
  bool done = false;
  f.ex.spawn(get(c, sl, &done));
  REQUIRE(f.run_until([&] { return done; }, seconds(5)));
  CHECK_EQ(sl.r.status, 200);
  CHECK_EQ(sl.text(), "ok");
  CHECK_EQ(f.sstats.no_buffer, 1u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 pool: a streamed write that finds no response buffer before its head is "
          "answered 503 at once, counted in no_response_buffer, and the next is served") {
  dry_fixture f;
  f.h.pool = &f.resp_pool;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  for (std::uint64_t round = 1; round <= 3; ++round) {
    slot s1, s2;
    bool d1 = false, d2 = false;
    const instant start = f.w.now();
    f.ex.spawn(send(c, {.authority = "h", .path = "/dry"}, s1, &d1));
    REQUIRE(f.run_until([&] { return d1; }, seconds(10)));
    CHECK(f.w.now() - start < milliseconds(100)); // not left for the client's read_timeout
    CHECK(s1.r.result == http2::outcome::complete);
    CHECK_EQ(s1.r.status, 503);
    CHECK_EQ(f.sstats.no_response_buffer, round);
    CHECK_EQ(f.h.refused, static_cast<int>(round));
    f.h.held.clear();
    CHECK_EQ(f.resp_pool.stats().live_bytes, 0u);
    f.ex.spawn(send(c, {.authority = "h", .path = "/"}, s2, &d2));
    REQUIRE(f.run_until([&] { return d2; }, seconds(5)));
    CHECK_EQ(s2.r.status, 200);
    CHECK_EQ(s2.text(), "ok");
  }
  CHECK_EQ(f.sstats.timeouts, 0u);
  CHECK(!c.protocol().failed());
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 pool: a streamed write that finds no response buffer after its head resets "
          "the stream at once, counted in no_response_buffer, and the next is served") {
  dry_fixture f;
  f.h.pool = &f.resp_pool;
  f.h.ex = &f.ex;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  for (std::uint64_t round = 1; round <= 3; ++round) {
    slot s1, s2;
    bool d1 = false, d2 = false;
    const instant start = f.w.now();
    f.ex.spawn(send(c, {.authority = "h", .path = "/dry-late"}, s1, &d1));
    REQUIRE(f.run_until([&] { return d1; }, seconds(10)));
    CHECK(f.w.now() - start < milliseconds(100));
    CHECK(s1.r.result == http2::outcome::reset);
    CHECK(s1.r.code == http2::error_code::internal_error);
    CHECK_EQ(s1.r.status, 200); // the head went out before the pool ran dry
    CHECK_EQ(f.sstats.no_response_buffer, round);
    CHECK_EQ(f.h.refused, static_cast<int>(round));
    f.h.held.clear();
    CHECK_EQ(f.resp_pool.stats().live_bytes, 0u);
    f.ex.spawn(send(c, {.authority = "h", .path = "/"}, s2, &d2));
    REQUIRE(f.run_until([&] { return d2; }, seconds(5)));
    CHECK_EQ(s2.r.status, 200);
    CHECK_EQ(s2.text(), "ok");
  }
  CHECK_EQ(f.sstats.timeouts, 0u);
  CHECK(!c.protocol().failed());
  REQUIRE(f.run(close(c)));
}
