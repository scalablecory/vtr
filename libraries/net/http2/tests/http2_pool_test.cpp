// The HTTP/2 server's connection buffers (server.hpp, "Memory"): what a connection holds idle and
// busy, and buffers smaller than a frame. Over simulated streams with a virtual clock.
#include "adapter_fixture.hpp"
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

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
