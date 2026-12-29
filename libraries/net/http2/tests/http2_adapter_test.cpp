// The HTTP/2 server and client adapters against each other over simulated streams (the
// simulated twin): fixed seeds, chunked delivery and partial writes; concurrent streams,
// bodies past the flow-control windows, limits (413, 431, 503), priorities, graceful
// shutdown, idle timeout, and a peer that is not HTTP/2; the requests' and responses'
// arenas, with peers driven by hand for request and response trailers.
#include "adapter_fixture.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// The prepared HPACK set /prep answers with.
constexpr auto prepared_ok = http2::prepare_response<200>([] {
  return std::array{http::field{"Content-Type", "application/json"}, http::field{"X-P", "1"}};
});

// Answers "METHOD target length" and the body; /big answers 200000 octets; /prep uses a
// prepared HPACK set; /bad answers status 99.
struct echo {
  std::string big = std::string(200000, 'z');
  // A Date source whose clock is not set until a test sets it (then responses carry Date).
  std::optional<std::int64_t> time;
  [[nodiscard]] std::optional<std::int64_t> unix_time() const noexcept { return time; }
  void operator()(const http::request& rq, http2::response& rs) {
    if (rq.path() == "/big") {
      rs.write(std::string_view(big).substr(0, 60000)); // the response pool's buffer size
      return;
    }
    if (rq.path() == "/prep") {
      rs.use(prepared_ok.view());
      rs.write("{}");
      return;
    }
    if (rq.path() == "/bad") {
      rs.status = 99;
      return;
    }
    if (rq.path() == "/keepalive") { // valid in HTTP/1.1, connection-specific in HTTP/2
      rs.add_field("Keep-Alive", "timeout=5");
      rs.write("x");
      return;
    }
    if (rq.path() == "/nocontent") {
      rs.status = 204;
      return;
    }
    rs.add_field("X-Seen-Host", rq.head.host);
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.target());
    rs.write(" ");
    rs.write_number(rq.body.size());
    if (!rq.trailers().empty()) {
      rs.write(" ");
      rs.write(rq.trailers()[0].value);
    }
    if (const std::string_view tag = rq.head.find("x-tag"); !tag.empty()) {
      rs.write(" tag=");
      rs.write(tag);
    }
  }
};

using fixture = fixture_t<echo>;

} // namespace

TEST_CASE("h2 twin: concurrent requests on one connection, each answered") {
  fixture f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::string post(20000, 'p');
  const http::field tag[] = {{"x-other", "1"}, {"x-tag", "7"}}; // kept with the body's head
  const http2::client_request rq[] = {
      {.authority = "a.example", .path = "/one"},
      {.method = "POST",
       .authority = "a.example",
       .path = "/two?x",
       .fields = tag,
       .body = as_bytes(post)},
      {.authority = "a.example", .path = "/prep"},
      {.authority = "a.example", .path = "/nocontent"},
      {.method = "HEAD", .authority = "a.example", .path = "/h"},
  };
  std::vector<slot> sl(5);
  std::vector<http2::client_response> rs;
  for (auto& x : sl)
    rs.push_back(x.r);
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK(ok);
  for (auto& x : rs) {
    if (x.result != http2::outcome::complete) {
      vtr::testing::write("  result ");
      vtr::testing::write_int(static_cast<int>(x.result));
      vtr::testing::write(" code ");
      vtr::testing::write_int(static_cast<int>(x.code));
      vtr::testing::write(" stream ");
      vtr::testing::write_int(x.stream);
      vtr::testing::write("\n");
    }
    CHECK(x.result == http2::outcome::complete);
  }
  CHECK_EQ(rs[0].status, 200);
  CHECK_EQ(std::string(reinterpret_cast<const char*>(sl[0].body.data()), rs[0].body_size),
           std::string("GET /one 0"));
  CHECK(head(rs[0]).find("x-seen-host: a.example\n") != std::string::npos);
  CHECK(head(rs[0]).find("content-length: 10\n") != std::string::npos);
  CHECK_EQ(std::string(reinterpret_cast<const char*>(sl[1].body.data()), rs[1].body_size),
           std::string("POST /two?x 20000 tag=7"));
  CHECK_EQ(std::string(reinterpret_cast<const char*>(sl[2].body.data()), rs[2].body_size),
           std::string("{}"));
  const std::string prep_head = head(rs[2]);
  CHECK(prep_head.find("content-type: application/json\n") != std::string::npos);
  CHECK(prep_head.find("x-p: 1\n") != std::string::npos);
  CHECK(prep_head.find("text/plain") == std::string::npos);
  CHECK_EQ(rs[3].status, 204);
  CHECK_EQ(rs[3].body_size, 0u);
  CHECK_EQ(rs[4].body_size, 0u); // HEAD: the length, no content
  CHECK(head(rs[4]).find("content-length: 9\n") != std::string::npos);
  CHECK_EQ(f.sstats.requests, 5u);
  CHECK_EQ(f.sstats.responses, 5u);
  // A second batch on the same connection.
  const http2::client_request again[] = {{.authority = "a", .path = "/3"}};
  slot s2;
  http2::client_response r2[] = {s2.r};
  REQUIRE(f.run(exchange(c, again, r2, &ok)));
  CHECK(ok);
  CHECK_EQ(std::string(reinterpret_cast<const char*>(s2.body.data()), r2[0].body_size),
           std::string("GET /3 0"));
  CHECK_EQ(f.sstats.connections, 1u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 twin: a Date source sends date only while it has a time (RFC 9110 6.6.1)") {
  fixture f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "a", .path = "/d"}};
  slot unset;
  http2::client_response r1[] = {unset.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, r1, &ok)));
  CHECK(ok);
  CHECK(head(r1[0]).find("date:") == std::string::npos);
  f.h.time = 784111777;
  slot set;
  http2::client_response r2[] = {set.r};
  REQUIRE(f.run(exchange(c, rq, r2, &ok)));
  CHECK(ok);
  CHECK(head(r2[0]).find("date: Sun, 06 Nov 1994 08:49:37 GMT\n") != std::string::npos);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 twin: chunked delivery, partial writes and bodies past the windows") {
  for (std::uint64_t seed : {1u, 2u, 3u}) {
    fixture f({.latency = microseconds(200), .max_chunk = 1000, .partial_write = 0.3}, seed);
    f.scfg.protocol.initial_window_size = 8192; // many WINDOW_UPDATEs
    f.ccfg.protocol.initial_window_size = 8192;
    f.ccfg.protocol.connection_window = 65535;
    auto s = f.serve();
    client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
    const std::string post(29000, 'q');
    const http2::client_request rq[] = {
        {.authority = "h", .path = "/big"},
        {.method = "PUT", .authority = "h", .path = "/up", .body = as_bytes(post)},
        {.authority = "h", .path = "/big", .priority = "u=1"},
    };
    std::vector<slot> sl(3);
    std::vector<http2::client_response> rs;
    for (auto& x : sl)
      rs.push_back(x.r);
    bool ok = false;
    REQUIRE(f.run(exchange(c, rq, rs, &ok)));
    CHECK(ok);
    CHECK_EQ(rs[0].body_size, 60000u);
    CHECK(std::string(reinterpret_cast<const char*>(sl[0].body.data()), 60000) ==
          std::string(60000, 'z'));
    CHECK_EQ(std::string(reinterpret_cast<const char*>(sl[1].body.data()), rs[1].body_size),
             std::string("PUT /up 29000"));
    CHECK_EQ(rs[2].body_size, 60000u);
    CHECK(!c.protocol().failed());
    REQUIRE(f.run(close(c)));
  }
}

TEST_CASE("h2 twin: limits answer 413, 431 and 500 and the connection goes on") {
  fixture f;
  f.scfg.protocol.max_header_list_size = 1000;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::string too_big_body(31000, 'b');
  const std::string long_value(2000, 'v');
  const http::field big_field[] = {{"x-long", long_value}};
  const http2::client_request rq[] = {
      {.method = "POST", .authority = "h", .path = "/x", .body = as_bytes(too_big_body)},
      {.authority = "h", .path = "/y", .fields = big_field},
      {.authority = "h", .path = "/bad"},
      {.authority = "h", .path = "/fine"},
      {.authority = "h", .path = "/keepalive"},
  };
  std::vector<slot> sl(5);
  std::vector<http2::client_response> rs;
  for (auto& x : sl)
    rs.push_back(x.r);
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK(ok);
  CHECK_EQ(rs[0].status, 413);
  CHECK_EQ(rs[1].status, 431);
  CHECK_EQ(rs[2].status, 500);
  CHECK_EQ(rs[3].status, 200);
  CHECK_EQ(rs[4].status, 500);
  CHECK(head(rs[4]).find("keep-alive") == std::string::npos);
  CHECK_EQ(f.sstats.oversized_heads, 1u);
  CHECK_EQ(f.sstats.body_too_large, 1u);
  CHECK_EQ(f.sstats.too_large, 1u);
  CHECK_EQ(f.sstats.invalid_status, 1u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 twin: bodies past max_request_buffers are refused, retryable") {
  fixture f;
  f.scfg.max_request_buffers = 1;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::string body(100, 'b');
  const http2::client_request rq[] = {
      {.method = "POST", .authority = "h", .path = "/1", .body = as_bytes(body)},
      {.method = "POST", .authority = "h", .path = "/2", .body = as_bytes(body)},
      {.authority = "h", .path = "/3"}, // no body: no buffer needed
  };
  std::vector<slot> sl(3);
  std::vector<http2::client_response> rs;
  for (auto& x : sl)
    rs.push_back(x.r);
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK(rs[0].result == http2::outcome::complete);
  CHECK(rs[1].result == http2::outcome::refused);
  CHECK(rs[1].code == http2::error_code::refused_stream);
  CHECK(rs[2].result == http2::outcome::complete);
  CHECK_EQ(f.sstats.refused_no_buffer, 1u);
  // Retried, it is served.
  slot s2;
  http2::client_response r2[] = {s2.r};
  REQUIRE(f.run(exchange(c, std::span(rq).subspan(1, 1), r2, &ok)));
  CHECK_EQ(r2[0].status, 200);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 twin: with no response buffer a request is answered 503") {
  fixture f;
  auto s = f.serve();
  // Hold every response buffer.
  std::vector<lease> held;
  for (;;) {
    auto l = f.resp_pool.try_acquire();
    if (l.empty())
      break;
    held.push_back(std::move(l));
  }
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "h", .path = "/"}};
  slot sl;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK_EQ(rs[0].status, 503);
  CHECK_EQ(f.sstats.no_response_buffer, 1u);
  held.clear();
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 twin: stopping the server sends GOAWAY and the connection ends") {
  fixture f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "h", .path = "/"}};
  slot sl;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  f.stop.request_cancel();
  REQUIRE(f.run_until([&] { return f.sstats.active == 0; }, seconds(10)));
  // The client sees the GOAWAY on its next exchange: the request is refused, not lost.
  slot s2;
  http2::client_response r2[] = {s2.r};
  REQUIRE(f.run(exchange(c, rq, r2, &ok)));
  CHECK(r2[0].result == http2::outcome::refused || r2[0].result == http2::outcome::failed);
}

TEST_CASE("h2 twin: an idle connection is closed after idle_timeout with GOAWAY") {
  fixture f;
  f.scfg.idle_timeout = seconds(5);
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "h", .path = "/"}};
  slot sl;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  const instant t0 = f.w.now();
  REQUIRE(f.run_until([&] { return f.sstats.active == 0; }, seconds(30)));
  CHECK(f.w.now() - t0 >= seconds(5));
  CHECK_EQ(f.sstats.timeouts, 1u);
}

TEST_CASE("h2 twin: an idle peer gets GOAWAY(NO_ERROR) at idle_timeout, the output buffer "
          "taken again for it") {
  fixture f;
  f.scfg.idle_timeout = seconds(5);
  auto s = f.serve();
  struct probe {
    static task<void> run(sim::legacy::stream& s, std::string* got) {
      static std::byte buf[64];
      const std::string_view preface = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
      std::memcpy(buf, preface.data(), preface.size());
      buf[preface.size() + 3] = std::byte{0x4}; // an empty SETTINGS frame after it
      const std::size_t n = preface.size() + 9;
      lease out = lease::borrow(std::span(buf, n));
      out.commit(static_cast<std::uint32_t>(n));
      auto w = co_await io::write_all(s, std::move(out));
      (void)w;
      static std::byte in[512];
      lease r = lease::borrow(in);
      r.clear();
      for (;;) {
        auto c = co_await s.read(std::move(r), {});
        r = std::move(c.buffer);
        if (!c.status || *c.status == 0)
          break;
      }
      got->assign(reinterpret_cast<const char*>(r.bytes().data()), r.size());
    }
  };
  std::string got;
  REQUIRE(f.run(probe::run(s, &got)));
  CHECK_EQ(f.sstats.timeouts, 1u);
  // SETTINGS, its ack, then GOAWAY(NO_ERROR) (its buffer given back while the read waited).
  REQUIRE(got.size() >= 17u);
  CHECK_EQ(static_cast<int>(got[got.size() - 14]), 0x7); // the GOAWAY type octet
  CHECK_EQ(got.substr(got.size() - 4), std::string(4, '\0'));
}

TEST_CASE("h2 twin: an HTTP/1.1 request on the h2 server is a PROTOCOL_ERROR GOAWAY") {
  fixture f;
  auto s = f.serve();
  struct probe {
    static task<void> run(sim::legacy::stream& s, std::string* got) {
      static std::byte buf[512];
      const std::string_view req = "GET / HTTP/1.1\r\nHost: h\r\n\r\n";
      std::memcpy(buf, req.data(), req.size());
      lease out = lease::borrow(std::span(buf, req.size()));
      out.commit(static_cast<std::uint32_t>(req.size()));
      auto w = co_await io::write_all(s, std::move(out));
      (void)w;
      static std::byte in[512];
      lease r = lease::borrow(in);
      r.clear();
      for (;;) {
        auto c = co_await s.read(std::move(r), {});
        r = std::move(c.buffer);
        if (!c.status || *c.status == 0)
          break;
      }
      got->assign(reinterpret_cast<const char*>(r.bytes().data()), r.size());
    }
  };
  std::string got;
  REQUIRE(f.run(probe::run(s, &got)));
  // SETTINGS, then GOAWAY(PROTOCOL_ERROR): the last frame's code is 1.
  REQUIRE(got.size() >= 17u);
  CHECK_EQ(static_cast<int>(got[got.size() - 14]), 0x7); // the GOAWAY type octet
  CHECK_EQ(static_cast<int>(got.back()), 1);
  CHECK_EQ(f.sstats.protocol.connection_errors, 1u);
}

TEST_CASE("h2 server_config and client_config: valid refuses what the loops cannot run with") {
  CHECK(http2::server_config{}.valid());
  CHECK(http2::client_config{}.valid());
  const auto server_with = [](auto set) {
    http2::server_config c;
    set(c);
    return c.valid();
  };
  CHECK(!server_with([](auto& c) { c.protocol.max_frame_size = 1000; }));
  CHECK(!server_with([](auto& c) { c.idle_timeout = duration{}; }));
  CHECK(!server_with([](auto& c) { c.read_timeout = duration{}; }));
  CHECK(!server_with([](auto& c) { c.write_timeout = duration{}; }));
  CHECK(!server_with([](auto& c) { c.linger = seconds(-1); }));
  CHECK(!server_with([](auto& c) { c.head_timeout = seconds(-1); }));
  CHECK(!server_with([](auto& c) { c.accept_backoff = duration{}; }));
  CHECK(!server_with([](auto& c) { c.max_request_buffers = 0; }));
  CHECK(server_with([](auto& c) { c.linger = duration{}; })); // close without draining
  http2::client_config cc;
  cc.protocol.connection_window = 1000;
  CHECK(!cc.valid());
  cc = {};
  cc.read_timeout = duration{};
  CHECK(!cc.valid());
  cc = {};
  cc.write_timeout = seconds(-1);
  CHECK(!cc.valid());
}

namespace {
// Counts accepts; has nothing to hand out (which ends serve()).
struct counting_listener {
  using stream_type = sim::legacy::stream;
  using endpoint_type = io::ipv4_endpoint;
  unsigned accepts = 0;
  io::testing::ready<io::result<sim::legacy::stream>> accept(io::cancel_token = {}) {
    ++accepts;
    return {std::unexpected(io::error::closed)};
  }
  io::ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
task<void> serve_loop(fixture& f, counting_listener& listener) {
  co_await http2::serve(listener, f.ex, f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats, 4,
                        f.stop.token());
}
task<void> read_to_end(sim::legacy::stream& s, std::size_t* got) {
  static std::byte in[512];
  lease r = lease::borrow(in);
  r.clear();
  for (;;) {
    auto c = co_await s.read(std::move(r), {});
    r = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      break;
  }
  *got = r.size();
}
} // namespace

namespace {
// Hands out queued server ends, then reports the listener closed (which ends serve()).
struct queue_listener {
  using stream_type = sim::legacy::stream;
  using endpoint_type = io::ipv4_endpoint;
  std::vector<sim::legacy::stream> queued;
  io::testing::ready<io::result<sim::legacy::stream>> accept(io::cancel_token = {}) {
    if (queued.empty())
      return {std::unexpected(io::error::closed)};
    sim::legacy::stream s = std::move(queued.front());
    queued.erase(queued.begin());
    return {std::move(s)};
  }
  io::ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
task<void> serve_queued(fixture& f, queue_listener& listener,
                        vtr::testing::counting_frames& frames) {
  co_await http2::serve(listener, f.ex, f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats, 4,
                        f.stop.token(), frames);
}
} // namespace

TEST_CASE("h2 twin: a connection whose task's frame is refused is closed at once, counted, and "
          "the next connection is served") {
  fixture f;
  vtr::testing::counting_frames frames;
  frames.refusals = 1; // the first connection's frame
  auto [c1, s1] = sim::legacy::make_stream_pair(f.b);
  auto [c2, s2] = sim::legacy::make_stream_pair(f.b);
  queue_listener listener;
  listener.queued.push_back(std::move(s1));
  listener.queued.push_back(std::move(s2));
  REQUIRE(f.run(serve_queued(f, listener, frames)));
  CHECK_EQ(frames.refused, 1u);
  CHECK_EQ(f.sstats.frame_refusals, 1u);
  std::size_t got = 99;
  REQUIRE(f.run(read_to_end(c1, &got)));
  CHECK_EQ(got, 0u); // closed before its SETTINGS
  client_t c(c2, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "a", .path = "/next"}};
  slot s;
  http2::client_response rs[] = {s.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK(ok);
  CHECK_EQ(rs[0].status, 200);
  CHECK_EQ(std::string(reinterpret_cast<const char*>(s.body.data()), rs[0].body_size),
           std::string("GET /next 0"));
  REQUIRE(f.run(close(c)));
  CHECK_EQ(f.sstats.connections, 1u);
}

TEST_CASE("h2 twin: with an invalid server_config, serve accepts nothing and a connection is "
          "closed at once, unanswered") {
  {
    fixture f;
    f.scfg.accept_backoff = duration{};
    counting_listener listener;
    REQUIRE(f.run(serve_loop(f, listener)));
    CHECK_EQ(listener.accepts, 0u);
    f.scfg.accept_backoff = milliseconds(100);
    REQUIRE(f.run(serve_loop(f, listener)));
    CHECK_EQ(listener.accepts, 1u);
  }
  {
    fixture f;
    f.scfg.max_request_buffers = 0;
    auto s = f.serve();
    std::size_t got = 99;
    REQUIRE(f.run(read_to_end(s, &got)));
    CHECK_EQ(got, 0u); // not even SETTINGS
    CHECK_EQ(f.sstats.invalid_config, 1u);
    CHECK_EQ(f.sstats.protocol.connection_errors, 0u);
  }
}

TEST_CASE("h2 twin: a client with an invalid config sends nothing and fails every response") {
  for (int which = 0; which < 2; ++which) {
    fixture f;
    if (which == 0)
      f.ccfg.read_timeout = duration{};
    else
      f.ccfg.protocol.max_frame_size = http2::max_max_frame_size + 1;
    auto s = f.serve();
    client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
    CHECK_EQ(c.protocol().failed(), which == 1); // a protocol config fails the core at once
    const http2::client_request rq[] = {{.authority = "h", .path = "/"},
                                        {.authority = "h", .path = "/2"}};
    slot a, b;
    http2::client_response rs[] = {a.r, b.r};
    bool ok = true;
    REQUIRE(f.run(exchange(c, rq, rs, &ok)));
    CHECK(!ok);
    CHECK(rs[0].result == http2::outcome::failed);
    CHECK(rs[1].result == http2::outcome::failed);
    CHECK_EQ(f.cstats.requests, 0u);
    CHECK_EQ(f.sstats.requests, 0u);
  }
}

// --- arenas ---------------------------------------------------------------------------------

namespace {
// The arenas' memory (vtr/arena/testing/memory.hpp): counts what it gives and gets back,
// fails the k-th take (`fail_at`), refuses every take with `none` and poisons what comes
// back. Without pages every allocation is a take of its own.
using alloc::testing::test_memory;

// Records where a request's own allocation lives; /take keeps the request's arena and its
// head.
struct arena_probe {
  explicit arena_probe(test_memory& m) : memory(&m), kept(m) {}
  test_memory* memory;
  unsigned calls = 0;
  // The handler's allocation succeeded, and every block out of the memory (the head's,
  // the trailers', the handler's) is the request arena's.
  bool in_arena = false;
  std::string trailer;
  alloc::arena kept;
  http::request_head kept_head;
  void operator()(const http::request& rq, http2::response& rs) {
    ++calls;
    void* mine = rq.arena().allocate(64, 8);
    in_arena = mine != nullptr && memory->live > 0 && rq.arena().held() == memory->live_bytes;
    if (!rq.trailers().empty())
      trailer = rq.trailers()[0].value;
    const std::string path(rq.path()); // the head may go with a take below
    if (path == "/take") {
      rq.take_arena(kept);
      kept_head = rq.head;
    }
    if (path == "/early" || path == "/early-throw") {
      // Takes the request's arena into a local, released when the block ends or the throw
      // unwinds it: the head (in that arena) is gone after.
      alloc::arena local(*rq.arena().memory());
      rq.take_arena(local);
      if (path == "/early-throw")
        throw std::runtime_error("taken");
    }
    if (path == "/big") {
      static const std::string big(60000, 'z');
      rs.write(big);
      return;
    }
    rs.write("ok");
  }
  // The size of the target on_failure saw (only its size: its bytes may be gone).
  std::size_t failed_target_size = SIZE_MAX;
  void on_failure(const http::request_head& head, const std::exception* what) noexcept {
    (void)what;
    failed_target_size = head.target.size();
  }
};

template <class H>
sim::legacy::stream serve_with(fixture& f, H& h, test_memory& memory) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  f.ex.spawn(http2::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, h, f.scfg,
                                     f.sstats, f.stop.token(), memory.memory()));
  return std::move(client);
}

// A pulling handler that takes the request's arena into a local before the body's end and
// lets it go at once, the head with it; then reads the body whole and answers its length.
struct early_taker {
  static constexpr bool pulls_body = true;
  std::uint64_t read = 0;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    http::body_stream* b = rq.streamed_body();
    {
      alloc::arena local(*rq.arena().memory());
      rq.take_arena(local);
    }
    while (b != nullptr) {
      auto piece = co_await b->read();
      if (!piece || piece->empty())
        break;
      read += piece->size();
    }
    (void)rs.write(std::to_string(read));
  }
};

// A raw client: POST /t with a field, a 3-octet body and a trailer; records the response's
// status (0: none, or the stream reset) and body.
task<void> post_with_trailer(raw_peer& p, io::cancel_token stop, std::uint16_t* status,
                             std::string* body) {
  const http::field pseudo[] = {
      {":method", "POST"}, {":scheme", "http"}, {":path", "/t"}, {":authority", "h"}};
  const http::field fields[] = {{"x-tag", "7"}};
  const http::field trailers[] = {{"x-trailer", "tv"}};
  p.used += p.c.write_control(p.spare()); // the preface and SETTINGS
  std::uint32_t id = 0;
  auto w = p.c.write_request({pseudo, {}, fields}, false, p.spare(), id);
  CHECK(w.has_value());
  if (!w)
    co_return;
  p.used += *w;
  p.used += p.c.write_data(id, as_bytes("abc"), false, p.spare()).written;
  auto t = p.c.write_headers(id, {{}, {}, trailers}, true, p.spare());
  CHECK(t.has_value());
  if (!t)
    co_return;
  p.used += *t;
  bool ended = false;
  // The awaits are in the body, not the loop condition (.claude/rules/code.md).
  while (!ended) {
    if (!co_await flush(p))
      break;
    if (!co_await read_some(p, stop))
      break;
    for (;;) {
      const http2::receive_result r = p.c.receive(std::span(p.in.data(), p.have));
      if (r.ev.kind == http2::event_kind::none) {
        p.take(r.consumed);
        break;
      }
      if (r.ev.stream == id) {
        if (r.ev.kind == http2::event_kind::headers)
          *status = r.ev.status;
        if (r.ev.kind == http2::event_kind::data) {
          body->append(reinterpret_cast<const char*>(r.ev.data.data()), r.ev.data.size());
          p.c.consume(id, r.ev.data.size());
        }
        ended = r.ev.end_stream || r.ev.kind == http2::event_kind::reset ||
                r.ev.kind == http2::event_kind::stream_error;
      }
      p.take(r.consumed);
    }
  }
}

// A raw server: answers the first request with 200, a field, "hi" and a trailer.
task<void> answer_with_trailer(raw_peer& p, io::cancel_token stop) {
  const http::field status[] = {{":status", "200"}};
  const http::field fields[] = {{"x-a", "1"}};
  const http::field trailers[] = {{"x-t", "2"}};
  bool answered = false;
  for (;;) {
    if (!co_await flush(p))
      break;
    if (!co_await read_some(p, stop))
      break;
    for (;;) {
      const http2::receive_result r = p.c.receive(std::span(p.in.data(), p.have));
      if (r.ev.kind == http2::event_kind::none) {
        p.take(r.consumed);
        break;
      }
      if (r.ev.kind == http2::event_kind::headers && r.ev.end_stream && !answered) {
        answered = true;
        const std::uint32_t id = r.ev.stream;
        auto h = p.c.write_headers(id, {status, {}, fields}, false, p.spare());
        CHECK(h.has_value());
        p.used += h.value_or(0);
        p.used += p.c.write_data(id, as_bytes("hi"), false, p.spare()).written;
        auto t = p.c.write_headers(id, {{}, {}, trailers}, true, p.spare());
        CHECK(t.has_value());
        p.used += t.value_or(0);
      }
      p.take(r.consumed);
    }
  }
}
} // namespace

TEST_CASE("h2 twin: each request's head, trailers and handler allocations live in an arena "
          "over the composition's memory, given back when its stream ends") {
  fixture f;
  test_memory memory;
  arena_probe h{memory};
  auto s = serve_with(f, h, memory);
  raw_peer p(s, http2::role::client);
  std::uint16_t status = 0;
  std::string body;
  REQUIRE(f.run(post_with_trailer(p, f.stop.token(), &status, &body)));
  CHECK_EQ(status, 200);
  CHECK_EQ(body, std::string("ok"));
  CHECK_EQ(h.calls, 1u);
  CHECK(h.in_arena);
  CHECK_EQ(h.trailer, std::string("tv"));
  // The head's six allocations, the trailers' two and the handler's, all given back.
  CHECK_EQ(memory.takes, 9u);
  CHECK_EQ(memory.live, 0u);
}

TEST_CASE("h2 twin: a request without a body takes its arena the same way") {
  fixture f;
  test_memory memory;
  arena_probe h{memory};
  auto s = serve_with(f, h, memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http::field tag[] = {{"x-tag", "1"}};
  const http2::client_request rq[] = {{.authority = "h", .path = "/g", .fields = tag}};
  slot sl;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK_EQ(rs[0].status, 200);
  CHECK(h.in_arena);
  CHECK_EQ(memory.live, 0u);
  CHECK_EQ(memory.gives, memory.takes);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 twin: a handler that takes the request's arena keeps its fields after the "
          "stream and the connection end") {
  test_memory memory;
  arena_probe h{memory};
  {
    fixture f;
    auto s = serve_with(f, h, memory);
    client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
    const http::field keep[] = {{"x-keep", "kept value"}};
    const http2::client_request rq[] = {{.authority = "h", .path = "/take", .fields = keep}};
    slot sl;
    http2::client_response rs[] = {sl.r};
    bool ok = false;
    REQUIRE(f.run(exchange(c, rq, rs, &ok)));
    CHECK_EQ(rs[0].status, 200);
    REQUIRE(f.run(close(c)));
  }
  CHECK_EQ(memory.gives, 0u); // the handler has every block
  CHECK_EQ(memory.live_bytes, h.kept.held());
  CHECK_EQ(h.kept_head.find("x-keep"), std::string_view("kept value"));
  CHECK_EQ(h.kept_head.target, std::string_view("/take"));
  h.kept.release();
  CHECK_EQ(memory.live, 0u);
}

TEST_CASE("h2 twin: a HEAD request whose handler frees the arena it took is answered without "
          "content") {
  // The head is in the arena the handler took and freed (the test memory overwrites a block
  // given back): the server knows the request is HEAD without it. A server that reads the
  // method after the handler crashes, so the exchange runs in a child.
  CHECK(vtr::testing::holds_in_child([] {
    fixture f;
    test_memory memory;
    arena_probe h{memory};
    auto s = serve_with(f, h, memory);
    client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
    const http2::client_request rq[] = {{.method = "HEAD", .authority = "h", .path = "/early"}};
    slot sl;
    http2::client_response rs[] = {sl.r};
    bool ok = false;
    return f.run(exchange(c, rq, rs, &ok)) && rs[0].status == 200 &&
           rs[0].body_size == 0 && // HEAD: no content
           f.run(close(c));
  }));
}

TEST_CASE("h2 twin: a handler that took the arena into a local and threw gives on_failure an "
          "empty head") {
  // As http/1's failed_head: the head went with the arena the unwinding freed.
  fixture f;
  test_memory memory;
  arena_probe h{memory};
  auto s = serve_with(f, h, memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "h", .path = "/early-throw"}};
  slot sl;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK_EQ(rs[0].status, 500);
  CHECK_EQ(h.failed_target_size, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 twin: a pulling handler that took the arena before its body's end reads the body "
          "and its trailers are not stored in the head it freed") {
  // The trailers arrive after the take: writing them into the head (in the freed arena)
  // is a use-after-free, which linux-asan reports.
  fixture f;
  test_memory memory;
  early_taker h;
  auto s = serve_with(f, h, memory);
  raw_peer p(s, http2::role::client);
  std::uint16_t status = 0;
  std::string body;
  REQUIRE(f.run(post_with_trailer(p, f.stop.token(), &status, &body)));
  CHECK_EQ(status, 200);
  CHECK_EQ(body, "3");
  CHECK_EQ(h.read, 3u);
}

TEST_CASE("h2 twin: a request's arena is given back while its response's body is still "
          "being sent") {
  fixture f;
  f.ccfg.protocol.initial_window_size = 8192; // the /big body waits for WINDOW_UPDATEs
  test_memory memory(nullptr, 4096);          // a request's arena is one page
  memory.max_live = 1;
  arena_probe h{memory};
  auto s = serve_with(f, h, memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "h", .path = "/big"},
                                      {.authority = "h", .path = "/after"}};
  slot a, b;
  http2::client_response rs[] = {a.r, b.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK_EQ(rs[0].status, 200);
  CHECK_EQ(rs[0].body_size, 60000u);
  CHECK_EQ(rs[1].status, 200); // the one page was free again
  CHECK_EQ(f.sstats.arena_refusals, 0u);
  CHECK_EQ(memory.refused, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 twin: a request whose arena's memory refuses is answered 503 unhandled") {
  fixture f;
  test_memory memory;
  memory.none = true;
  arena_probe h{memory};
  auto s = serve_with(f, h, memory);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "h", .path = "/"}};
  slot sl;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK_EQ(rs[0].status, 503);
  CHECK_EQ(f.sstats.arena_refusals, 1u);
  CHECK_EQ(h.calls, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 twin: a refusal of the arena's memory at any part of a request's head or "
          "trailers answers 503, never a truncated request") {
  // The allocations: the head, its fields' text and entries, method, path, authority, then
  // the trailers' text and entries, then the handler's own.
  for (std::size_t k = 1; k <= 9; ++k) {
    fixture f;
    test_memory memory;
    memory.fail_at = k;
    arena_probe h{memory};
    auto s = serve_with(f, h, memory);
    raw_peer p(s, http2::role::client);
    std::uint16_t status = 0;
    std::string body;
    REQUIRE(f.run(post_with_trailer(p, f.stop.token(), &status, &body)));
    if (k <= 8) {
      CHECK_EQ(status, 503);
      CHECK_EQ(h.calls, 0u);
      CHECK_EQ(f.sstats.arena_refusals, 1u);
      CHECK_EQ(f.sstats.too_large, 0u);
    } else { // the handler's own allocation: it sees nullptr, the request is whole
      CHECK_EQ(status, 200);
      CHECK_EQ(h.calls, 1u);
      CHECK(!h.in_arena);
      CHECK_EQ(h.trailer, std::string("tv"));
    }
    CHECK_EQ(memory.live, 0u);
  }
}

TEST_CASE("h2 client: a response's fields and trailers are copied into the caller's arena") {
  fixture f;
  auto [client_end, server_end] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  raw_peer p(server_end, http2::role::server);
  f.ex.spawn(answer_with_trailer(p, f.stop.token()));
  client_t c(client_end, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "h", .path = "/"}};
  slot sl;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK(rs[0].result == http2::outcome::complete);
  CHECK_EQ(std::string(reinterpret_cast<const char*>(sl.body.data()), rs[0].body_size),
           std::string("hi"));
  CHECK_EQ(head(rs[0]), std::string("x-a: 1\nx-t: 2\n"));
  REQUIRE(rs[0].fields.size() == 1u);
  REQUIRE(rs[0].trailers.size() == 1u);
  const auto in_room = [&](const void* q) {
    const auto* b = static_cast<const std::byte*>(q);
    return b >= sl.room.data() && b < sl.room.data() + sl.room.size();
  };
  CHECK(in_room(rs[0].fields.data()) && in_room(rs[0].fields[0].value.data()));
  CHECK(in_room(rs[0].trailers.data()) && in_room(rs[0].trailers[0].name.data()));
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 client: an arena whose memory refuses a response's fields or trailers fails it as "
          "too_large, never truncated") {
  // The allocations: the fields' text and entries, then the trailers' text and entries.
  for (unsigned k = 1; k <= 4; ++k) {
    fixture f;
    auto [client_end, server_end] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
    raw_peer p(server_end, http2::role::server);
    f.ex.spawn(answer_with_trailer(p, f.stop.token()));
    client_t c(client_end, f.ex, f.client_pool, f.ccfg, f.cstats);
    const http2::client_request rq[] = {{.authority = "h", .path = "/"}};
    slot sl;
    test_memory memory; // every allocation a run of its own: the k-th take is the k-th site
    memory.fail_at = k;
    alloc::arena arena(memory);
    sl.r.arena = &arena;
    http2::client_response rs[] = {sl.r};
    bool ok = false;
    REQUIRE(f.run(exchange(c, rq, rs, &ok)));
    CHECK(rs[0].result == http2::outcome::too_large);
    CHECK_EQ(f.cstats.responses, 0u);
    REQUIRE(f.run(close(c)));
  }
}

namespace {
// A raw server that answers the first request after `pings` PINGs and `settings` SETTINGS
// in the same write, then reads until it has every acknowledgement (counted in `acks`, the
// one of its first SETTINGS among them).
task<void> answer_after_burst(raw_peer& p, io::cancel_token stop, int pings, int settings,
                              int* acks) {
  const http::field status[] = {{":status", "200"}};
  bool answered = false;
  while (*acks < pings + settings + 1) {
    if (!co_await flush(p))
      break;
    if (!co_await read_some(p, stop))
      break;
    for (std::size_t at = 0; at + 9 <= p.have;) { // acknowledgements, before the core reads
      const http2::frame_header h = http2::read_frame_header(p.in.data() + at);
      if (at + 9 + h.length > p.have)
        break;
      const bool ack = (h.flags & http2::flags::ack) != 0;
      if (ack && (h.type == http2::frame_type::ping || h.type == http2::frame_type::settings))
        ++*acks;
      at += 9 + h.length;
    }
    for (;;) {
      const http2::receive_result r = p.c.receive(std::span(p.in.data(), p.have));
      p.take(r.consumed);
      if (r.ev.kind == http2::event_kind::none && !r.control_due)
        break;
      if (r.ev.kind == http2::event_kind::headers && r.ev.end_stream && !answered) {
        answered = true;
        for (int i = 0; i < pings; ++i) {
          const std::byte opaque[8] = {
              std::byte{9}, std::byte{0}, std::byte{0}, std::byte{0},
              std::byte{0}, std::byte{0}, std::byte{0}, static_cast<std::byte>(i)};
          p.used += http2::write_ping(p.spare().data(), opaque, false);
        }
        for (int i = 0; i < settings; ++i)
          p.used += http2::write_settings(p.spare().data(), {});
        auto h = p.c.write_headers(r.ev.stream, {status, {}, {}}, true, p.spare());
        CHECK(h.has_value());
        p.used += h.value_or(0);
      }
    }
  }
}
} // namespace

TEST_CASE("h2 client: a server's PINGs and SETTINGS in one write past their bounds are each "
          "answered, the response complete") {
  fixture f;
  auto [client_end, server_end] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  raw_peer p(server_end, http2::role::server);
  const int pings = 50, settings = 12;
  REQUIRE(pings > static_cast<int>(f.ccfg.protocol.max_pending_pings));
  REQUIRE(settings > static_cast<int>(f.ccfg.protocol.max_pending_settings_acks));
  int acks = 0;
  f.ex.spawn(answer_after_burst(p, f.stop.token(), pings, settings, &acks));
  client_t c(client_end, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "h", .path = "/"}};
  slot sl;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK(rs[0].result == http2::outcome::complete);
  CHECK_EQ(rs[0].status, 200);
  // Every answer was written by the time the response was taken.
  CHECK(f.run_until([&] { return acks >= pings + settings + 1; }, seconds(5)));
  CHECK_EQ(acks, pings + settings + 1);
  CHECK_EQ(p.st.connection_errors, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 client: a response with fields and no arena fails as too_large") {
  fixture f;
  auto [client_end, server_end] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  raw_peer p(server_end, http2::role::server);
  f.ex.spawn(answer_with_trailer(p, f.stop.token()));
  client_t c(client_end, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "h", .path = "/"}};
  slot sl;
  sl.r.arena = nullptr;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK(rs[0].result == http2::outcome::too_large);
  CHECK(rs[0].fields.empty());
  CHECK_EQ(f.cstats.responses, 0u);
  REQUIRE(f.run(close(c)));
}

namespace {
// What a raw client saw of the server: REFUSED_STREAM resets, PING acknowledgements, and
// a GOAWAY's code.
struct burst_seen {
  int refused = 0, ping_acks = 0;
  bool goaway = false;
  http2::error_code goaway_code = http2::error_code::no_error;
};

// A raw client that writes the preface, SETTINGS, `pings` PINGs and `posts` POST requests
// (HEADERS without END_STREAM) in one write, then reads until it has seen `want_refused`
// refusals and `pings` acknowledgements, a GOAWAY, or the connection's end.
task<void> burst(raw_peer& p, io::cancel_token stop, int pings, int posts, int want_refused,
                 burst_seen* seen) {
  const http::field pseudo[] = {
      {":method", "POST"}, {":scheme", "http"}, {":path", "/u"}, {":authority", "h"}};
  p.used += p.c.write_control(p.spare());
  for (int i = 0; i < pings; ++i) {
    const std::byte opaque[8] = {
        std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4},
        std::byte{5}, std::byte{6}, std::byte{7}, static_cast<std::byte>(i)};
    p.used += http2::write_ping(p.spare().data(), opaque, false);
  }
  for (int i = 0; i < posts; ++i) {
    std::uint32_t id = 0;
    auto w = p.c.write_request({pseudo, {}, {}}, false, p.spare(), id);
    CHECK(w.has_value());
    if (!w)
      co_return;
    p.used += *w;
  }
  while (!seen->goaway && (seen->refused < want_refused || seen->ping_acks < pings)) {
    if (!co_await flush(p))
      break;
    if (!co_await read_some(p, stop))
      break;
    // PING acknowledgements are not events: count them in the bytes before the core reads.
    for (std::size_t at = 0; at + 9 <= p.have;) {
      const http2::frame_header h = http2::read_frame_header(p.in.data() + at);
      if (at + 9 + h.length > p.have)
        break;
      if (h.type == http2::frame_type::ping && (h.flags & http2::flags::ack))
        ++seen->ping_acks;
      at += 9 + h.length;
    }
    for (;;) {
      const http2::receive_result r = p.c.receive(std::span(p.in.data(), p.have));
      if (r.ev.kind == http2::event_kind::reset && r.ev.code == http2::error_code::refused_stream)
        ++seen->refused;
      if (r.ev.kind == http2::event_kind::goaway) {
        seen->goaway = true;
        seen->goaway_code = r.ev.code;
      }
      p.take(r.consumed);
      if (r.ev.kind == http2::event_kind::none)
        break;
    }
  }
}
} // namespace

TEST_CASE("h2 twin: requests refused in one burst past the owed-reset bound are each refused, "
          "the connection kept") {
  fixture f;
  auto s = f.serve();
  raw_peer p(s, http2::role::client);
  burst_seen seen;
  // max_request_buffers (4) are taken; the next 17 are refused, one past the 16 resets the
  // core holds unwritten.
  const int posts = static_cast<int>(f.scfg.max_request_buffers) + 17;
  REQUIRE(f.run(burst(p, f.stop.token(), 0, posts, 17, &seen), seconds(10)));
  CHECK_EQ(seen.refused, 17);
  CHECK(!seen.goaway);
  CHECK_EQ(f.sstats.protocol.reset_floods, 0u);
  CHECK_EQ(f.sstats.refused_no_buffer, 17u);
}

TEST_CASE("h2 twin: PINGs in one read past max_pending_pings are each answered, the connection "
          "kept") {
  fixture f;
  auto s = f.serve();
  raw_peer p(s, http2::role::client);
  burst_seen seen;
  const int pings = static_cast<int>(f.scfg.protocol.max_pending_pings) + 1;
  REQUIRE(f.run(burst(p, f.stop.token(), pings, 0, 0, &seen), seconds(10)));
  CHECK_EQ(seen.ping_acks, pings);
  CHECK(!seen.goaway);
  CHECK_EQ(f.sstats.protocol.ping_floods, 0u);
}

TEST_CASE("h2 twin: one write of 200 PINGs and 100 uploads, past every owed-answer bound, is "
          "answered whole to a client that reads, the connection kept") {
  fixture f;
  auto s = f.serve();
  raw_peer p(s, http2::role::client);
  burst_seen seen;
  const int pings = 200, posts = 100; // the client's table holds 100 streams
  const int refused = posts - static_cast<int>(f.scfg.max_request_buffers);
  REQUIRE(pings > static_cast<int>(f.scfg.protocol.max_pending_pings) * 10);
  REQUIRE(refused > static_cast<int>(http2::resets_owed_bound) * 5);
  REQUIRE(f.run(burst(p, f.stop.token(), pings, posts, refused, &seen), seconds(10)));
  CHECK_EQ(seen.ping_acks, pings);
  CHECK_EQ(seen.refused, refused);
  CHECK(!seen.goaway);
  CHECK_EQ(f.sstats.protocol.ping_floods, 0u);
  CHECK_EQ(f.sstats.protocol.reset_floods, 0u);
  CHECK_EQ(f.sstats.protocol.connection_errors, 0u);
}
