// The HTTP/2 server and client adapters against each other over simulated streams (the
// simulated twin): fixed seeds, chunked delivery and partial writes; concurrent streams,
// bodies past the flow-control windows, limits (413, 431, 503), priorities, graceful
// shutdown, idle timeout, and a peer that is not HTTP/2.
#include <string>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using client_t = http2::client<sim::stream, exec::executor>;

namespace {

// The prepared HPACK set /prep answers with.
constexpr auto prepared_ok = http2::prepare_response<200>([] {
  return std::array{http::field{"Content-Type", "application/json"}, http::field{"X-P", "1"}};
});

// Answers "METHOD target length" and the body; /big answers 200000 octets; /prep uses a
// prepared HPACK set; /bad answers status 99.
struct echo {
  std::string big = std::string(200000, 'z');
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

struct fixture {
  explicit fixture(sim::stream_config sc = {}, std::uint64_t seed = 1)
      : w(seed), b(w), clock(w), ex(clock_ref(clock)), stream_cfg(sc) {
    scfg.limits.max_body = 30000;
  }
  sim::world w;
  sim::io_backend b;
  sim::virtual_clock clock;
  exec::executor ex;
  sim::stream_config stream_cfg;
  fixed_buffer_pool<32768, 12> conn_pool;
  fixed_buffer_pool<65536, 6> resp_pool;
  fixed_buffer_pool<32768, 2> client_pool;
  http2::server_config scfg;
  http2::server_stats sstats;
  http2::client_config ccfg;
  http2::client_stats cstats;
  echo h;
  io::cancel_source stop;

  ~fixture() {
    stop.request_cancel();
    run_until([this] { return ex.stats().live_tasks == 0; }, seconds(60));
  }
  bool run(task<void> t, duration limit = seconds(600)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* hk) noexcept { static_cast<hook_t*>(hk)->done = true; };
    start_detached(std::move(t), &hook);
    return run_until([&] { return hook.done; }, limit);
  }
  template <class Done>
  bool run_until(Done&& done, duration limit) {
    const instant end = w.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= w.poll();
      if (progress)
        continue;
      const instant d = std::min(ex.next_timer(), w.next_event());
      if (d == instant::max() || d > end)
        return false;
      w.wait(d);
    }
    return true;
  }
  sim::stream serve() {
    auto [client, server] = sim::make_stream_pair(b, stream_cfg);
    ex.spawn(http2::serve_connection(std::move(server), ex, conn_pool, resp_pool, h, scfg, sstats,
                                     stop.token()));
    return std::move(client);
  }
};

struct slot {
  std::vector<std::byte> body = std::vector<std::byte>(250000);
  std::vector<char> fields = std::vector<char>(4096);
  http2::client_response r;
  slot() {
    r.body_storage = body;
    r.field_storage = fields;
  }
  [[nodiscard]] std::string text() const {
    return {reinterpret_cast<const char*>(body.data()), r.body_size};
  }
  [[nodiscard]] std::string head() const { return {fields.data(), r.field_size}; }
};

task<void> exchange(client_t& c, std::span<const http2::client_request> rq,
                    std::span<http2::client_response> rs, bool* ok) {
  *ok = co_await c.exchange(rq, rs);
}
task<void> close(client_t& c) { co_await c.close(); }

std::span<const std::byte> as_bytes(std::string_view s) {
  return std::as_bytes(std::span(s.data(), s.size()));
}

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
  CHECK(std::string(sl[0].fields.data(), rs[0].field_size).find("x-seen-host: a.example\n") !=
        std::string::npos);
  CHECK(std::string(sl[0].fields.data(), rs[0].field_size).find("content-length: 10\n") !=
        std::string::npos);
  CHECK_EQ(std::string(reinterpret_cast<const char*>(sl[1].body.data()), rs[1].body_size),
           std::string("POST /two?x 20000 tag=7"));
  CHECK_EQ(std::string(reinterpret_cast<const char*>(sl[2].body.data()), rs[2].body_size),
           std::string("{}"));
  const std::string prep_head(sl[2].fields.data(), rs[2].field_size);
  CHECK(prep_head.find("content-type: application/json\n") != std::string::npos);
  CHECK(prep_head.find("x-p: 1\n") != std::string::npos);
  CHECK(prep_head.find("text/plain") == std::string::npos);
  CHECK_EQ(rs[3].status, 204);
  CHECK_EQ(rs[3].body_size, 0u);
  CHECK_EQ(rs[4].body_size, 0u); // HEAD: the length, no content
  CHECK(std::string(sl[4].fields.data(), rs[4].field_size).find("content-length: 9\n") !=
        std::string::npos);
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
  CHECK(std::string(sl[4].fields.data(), rs[4].field_size).find("keep-alive") == std::string::npos);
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

TEST_CASE("h2 twin: an HTTP/1.1 request on the h2 server is a PROTOCOL_ERROR GOAWAY") {
  fixture f;
  auto s = f.serve();
  struct probe {
    static task<void> run(sim::stream& s, std::string* got) {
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
  using stream_type = sim::stream;
  using endpoint_type = io::ipv4_endpoint;
  unsigned accepts = 0;
  io::testing::ready<io::result<sim::stream>> accept(io::cancel_token = {}) {
    ++accepts;
    return {std::unexpected(io::error::closed)};
  }
  io::ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
task<void> serve_loop(fixture& f, counting_listener& listener) {
  co_await http2::serve(listener, f.ex, f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats, 4,
                        f.stop.token());
}
task<void> read_to_end(sim::stream& s, std::size_t* got) {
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
