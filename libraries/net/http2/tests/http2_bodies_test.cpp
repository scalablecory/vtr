// Bodies, responses and fields beyond one buffer on HTTP/2 (decision 0124 item 1; server.hpp,
// "Memory"): a request body longer than the body's buffer gathered into the stream's arena
// up to limits.max_body, a buffered response written past its response buffer into further
// buffers and sent as DATA to its end, and twenty added fields in one HEADERS. Then the
// refusals: the gathered body's memory refused (503, counted), a body over max_body (413).
// Over simulated streams with a virtual clock.
#include "adapter_fixture.hpp"
#include <string>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

char pattern_at(std::size_t i) { return static_cast<char>('a' + i % 23); }
std::string pattern(std::size_t n) {
  std::string s(n, '\0');
  for (std::size_t i = 0; i < n; ++i)
    s[i] = pattern_at(i);
  return s;
}

constexpr std::size_t big_response = 100 * 1024;

const char* const field_names[20] = {"x-f00", "x-f01", "x-f02", "x-f03", "x-f04", "x-f05", "x-f06",
                                     "x-f07", "x-f08", "x-f09", "x-f10", "x-f11", "x-f12", "x-f13",
                                     "x-f14", "x-f15", "x-f16", "x-f17", "x-f18", "x-f19"};
const char* const field_values[20] = {"v0",  "v1",  "v2",  "v3",  "v4",  "v5",  "v6",
                                      "v7",  "v8",  "v9",  "v10", "v11", "v12", "v13",
                                      "v14", "v15", "v16", "v17", "v18", "v19"};

// More fields than the server's own table for one HEADERS holds (64 entries with the
// pseudo-header and its own fields).
constexpr std::size_t many_fields = 80;
std::string many_name(std::size_t i) { return "x-m" + std::to_string(i); }

// POST answers the body's size and whether it is the pattern; /big a pattern of big_response
// bytes in 1000-byte writes; /fields twenty added fields; /many many_fields of them.
struct bodies_h {
  bool big_written = false;
  std::string names[many_fields]; // /many's names, alive until the response is sent
  void operator()(const http::request& rq, http::response& rs) {
    const std::string_view path = rq.path();
    if (path == "/big") {
      const std::string all = pattern(big_response);
      big_written = true;
      for (std::size_t at = 0; at < all.size(); at += 1000)
        big_written = rs.write(std::string_view(all).substr(at, 1000)) && big_written;
    } else if (path == "/fields") {
      for (std::size_t i = 0; i < 20; ++i)
        CHECK(rs.add_field(field_names[i], field_values[i]));
      rs.write("ok");
    } else if (path == "/many") {
      for (std::size_t i = 0; i < many_fields; ++i) {
        names[i] = many_name(i);
        CHECK(rs.add_field(names[i], "v"));
      }
      rs.write("ok");
    } else {
      bool same = true;
      for (std::size_t i = 0; i < rq.body.size(); ++i)
        same = same && static_cast<char>(rq.body[i]) == pattern_at(i);
      rs.write("size ");
      rs.write_number(rq.body.size());
      rs.write(same ? " same" : " differs");
    }
  }
};

// An awaited handler (a coroutine, run as the stream's task): answers a POST as bodies_h
// does, after a suspension, so the body it reads was gathered before its task started.
struct awaited_bodies_h {
  exec::executor* ex = nullptr;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    (void)co_await ex->sleep_for(milliseconds(1));
    bool same = true;
    for (std::size_t i = 0; i < rq.body.size(); ++i)
      same = same && static_cast<char>(rq.body[i]) == pattern_at(i);
    rs.write("awaited ");
    rs.write_number(rq.body.size());
    rs.write(same ? " same" : " differs");
  }
};

// The response buffers, a base of their own so they outlive the fixture's drain.
struct responses_base {
  fixed_buffer_pool<16384, 16> responses;
};

// Buffers of 16 KiB for the connection and the responses (so 100 KiB is several of them).
template <class H>
struct bodies_fixture_of : responses_base, fixture_t<H, 16384> {
  bodies_fixture_of() {
    this->scfg.limits.max_body = 64 * 1024;
    if constexpr (requires { this->h.ex; })
      this->h.ex = &this->ex;
  }
  sim::legacy::stream serve_over(alloc::arena_memory& memory) {
    auto [client, server] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
    this->ex.spawn(http2::serve_connection(std::move(server), this->ex, this->conn_pool, responses,
                                           this->h, this->scfg, this->sstats, this->stop.token(),
                                           memory));
    return std::move(client);
  }
};
using bodies_fixture = bodies_fixture_of<bodies_h>;

task<void> send(client_t& c, http2::client_request rq, slot& sl, bool* done) {
  const http2::client_request rqs[] = {rq};
  http2::client_response rs[] = {sl.r};
  (void)co_await c.exchange(rqs, rs);
  sl.r = rs[0];
  *done = true;
}

// Runs `f` for `span` of virtual time (nothing it waits for ends it).
void idle(bodies_fixture& f, duration span) {
  (void)f.run_until([] { return false; }, span);
}

// Refuses blocks larger than a page: the stream's head arena is served, a gathered body's
// run is not.
void* refuse_large(void*, std::size_t bytes, std::size_t align) noexcept {
  return bytes > alloc::page_bytes ? nullptr : alloc::default_take(nullptr, bytes, align);
}

} // namespace

TEST_CASE("h2 bodies: a 60 KiB body reaches a buffered handler whole, then the next request") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  auto s = f.serve_over(memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::string body = pattern(60 * 1024);
  slot s1, s2;
  bool d1 = false, d2 = false;
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, s1, &d1));
  REQUIRE(f.run_until([&] { return d1; }, seconds(5)));
  CHECK_EQ(s1.r.status, 200);
  CHECK_EQ(s1.text(), "size 61440 same");
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes("abc")}, s2, &d2));
  REQUIRE(f.run_until([&] { return d2; }, seconds(5)));
  CHECK_EQ(s2.text(), "size 3 same");
  CHECK_EQ(f.sstats.arena_refusals, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 bodies: a 60 KiB body reaches an awaited handler whole, gathered past the "
          "connection buffer") {
  bodies_fixture_of<awaited_bodies_h> f;
  alloc::arena_memory memory{};
  auto s = f.serve_over(memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::string body = pattern(60 * 1024);
  REQUIRE(body.size() > 16384u * 3); // past the stream's buffer, several times over
  slot sl;
  bool done = false;
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, sl, &done));
  REQUIRE(f.run_until([&] { return done; }, seconds(5)));
  CHECK_EQ(sl.r.status, 200);
  CHECK_EQ(sl.text(), "awaited 61440 same");
  CHECK_EQ(f.sstats.arena_refusals, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 bodies: a 100 KiB buffered response arrives whole, its length declared") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  auto s = f.serve_over(memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot sl;
  bool done = false;
  f.ex.spawn(send(c, {.authority = "h", .path = "/big"}, sl, &done));
  REQUIRE(f.run_until([&] { return done; }, seconds(5)));
  CHECK(f.h.big_written);
  CHECK_EQ(sl.r.status, 200);
  CHECK(sl.r.result == http2::outcome::complete);
  CHECK(sl.text() == pattern(big_response));
  CHECK(head(sl.r).find("content-length: 102400\n") != std::string::npos);
  REQUIRE(f.run(close(c)));
  idle(f, milliseconds(100));
  CHECK_EQ(f.responses.stats().live_bytes, 0u); // every further buffer went back
}

TEST_CASE("h2 bodies: a HEAD of a 100 KiB response declares its length and sends no DATA") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  auto s = f.serve_over(memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot sl;
  bool done = false;
  f.ex.spawn(send(c, {.method = "HEAD", .authority = "h", .path = "/big"}, sl, &done));
  REQUIRE(f.run_until([&] { return done; }, seconds(5)));
  CHECK_EQ(sl.r.status, 200);
  CHECK_EQ(sl.r.body_size, 0u);
  CHECK(head(sl.r).find("content-length: 102400\n") != std::string::npos);
  REQUIRE(f.run(close(c)));
  idle(f, milliseconds(100));
  CHECK_EQ(f.responses.stats().live_bytes, 0u);
}

TEST_CASE("h2 bodies: twenty added fields go out in order in one HEADERS") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  auto s = f.serve_over(memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot sl;
  bool done = false;
  f.ex.spawn(send(c, {.authority = "h", .path = "/fields"}, sl, &done));
  REQUIRE(f.run_until([&] { return done; }, seconds(5)));
  CHECK_EQ(sl.r.status, 200);
  CHECK_EQ(sl.text(), "ok");
  std::string expected;
  for (std::size_t i = 0; i < 20; ++i)
    expected += std::string(field_names[i]) + ": " + field_values[i] + "\n";
  CHECK(head(sl.r).find(expected) != std::string::npos);
  CHECK_EQ(f.sstats.oversized_heads, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 bodies: more added fields than the server's own table go out in one HEADERS") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  auto s = f.serve_over(memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  slot sl;
  bool done = false;
  f.ex.spawn(send(c, {.authority = "h", .path = "/many"}, sl, &done));
  REQUIRE(f.run_until([&] { return done; }, seconds(5)));
  CHECK_EQ(sl.r.status, 200);
  CHECK_EQ(sl.text(), "ok");
  std::string expected;
  for (std::size_t i = 0; i < many_fields; ++i)
    expected += many_name(i) + ": v\n";
  CHECK(head(sl.r).find(expected) != std::string::npos);
  CHECK_EQ(f.sstats.oversized_heads, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 bodies: a long body whose memory is refused is answered 503, counted") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  memory.take = &refuse_large;
  auto s = f.serve_over(memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::string body = pattern(40000);
  slot s1, s2;
  bool d1 = false, d2 = false;
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, s1, &d1));
  REQUIRE(f.run_until([&] { return d1; }, seconds(5)));
  CHECK_EQ(s1.r.status, 503);
  CHECK_EQ(f.sstats.arena_refusals, 1u);
  // One that fits the body's buffer is served from it.
  const std::string small = pattern(4000);
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(small)}, s2, &d2));
  REQUIRE(f.run_until([&] { return d2; }, seconds(5)));
  CHECK_EQ(s2.text(), "size 4000 same");
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 bodies: a body over max_body is answered 413 though it would be gathered") {
  bodies_fixture f;
  f.scfg.limits.max_body = 50000;
  alloc::arena_memory memory{};
  auto s = f.serve_over(memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::string body = pattern(60 * 1024);
  slot sl;
  bool done = false;
  f.ex.spawn(send(c, {.method = "POST", .authority = "h", .body = as_bytes(body)}, sl, &done));
  REQUIRE(f.run_until([&] { return done; }, seconds(5)));
  CHECK_EQ(sl.r.status, 413);
  CHECK(!c.protocol().failed());
  REQUIRE(f.run(close(c)));
}
