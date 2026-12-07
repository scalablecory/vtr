// HTTP parser and server tests. The server runs over simulated byte streams with a virtual
// clock, so timeouts are exact and runs are deterministic.
#include <string>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using http::head_state;

namespace {
head_state parse_all(std::string_view s, http::request_head& h, http::head_parser& p,
                     const http::limits& lim = {}) {
  return p.feed({s.data(), s.size()}, lim, h);
}
std::uint16_t reject_status(std::string_view s, const http::limits& lim = {}) {
  http::head_parser p;
  http::request_head h;
  return parse_all(s, h, p, lim) == head_state::failed ? p.error().status : 0;
}
} // namespace

TEST_CASE("http: parses a request head across every segmentation") {
  const std::string_view req =
      "\r\nGET /a/b?q=1 HTTP/1.1\r\nHost: example\r\nX-Thing:  v a l \t\r\n"
      "Connection: keep-alive, close\r\nContent-Length: 0\r\n\r\nNEXT";
  for (std::size_t split = 0; split <= req.size(); ++split) {
    http::head_parser p;
    http::request_head h;
    auto st = p.feed({req.data(), split}, {}, h);
    if (st == head_state::incomplete)
      st = p.feed({req.data(), req.size()}, {}, h);
    REQUIRE(st == head_state::complete);
    CHECK_EQ(p.head_size(), req.size() - 4);
    CHECK(h.method == "GET");
    CHECK(h.target == "/a/b?q=1");
    CHECK(h.host == "example");
    CHECK(h.find("x-thing") == "v a l");
    CHECK(!h.keep_alive);
    CHECK(h.body == http::framing::none);
  }
  // Byte at a time.
  http::head_parser p;
  http::request_head h;
  head_state st = head_state::incomplete;
  for (std::size_t n = 1; n <= req.size() && st == head_state::incomplete; ++n)
    st = p.feed({req.data(), n}, {}, h);
  CHECK(st == head_state::complete);
}

TEST_CASE("http: rejects ambiguous framing and malformed heads") {
  struct {
    const char* req;
    std::uint16_t status;
  } cases[] = {
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n",
       400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip\r\n\r\n", 501},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked, gzip\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: "
       "chunked\r\n\r\n",
       400},
      {"POST / HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5, 6\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: +5\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 99999999999999999999\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 70000\r\n\r\n", 413},
      {"GET / HTTP/1.1\r\nHost: a\r\nX: a\r\n b\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost : a\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\nX: b\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\rX: b\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nX: a\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400},
      {"GET / HTTP/2.0\r\nHost: a\r\n\r\n", 505},
      {"GET / HTTP/1.1 \r\nHost: a\r\n\r\n", 400},
      {"GET  / HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"G(T / HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET nopath HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET /\x01 HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\r\nExpect: 200-ok\r\n\r\n", 417},
      {"GET / HTTP/1.1\r\nHost: a\r\nX: \x7f\r\n\r\n", 400},
  };
  for (auto& c : cases) {
    const auto got = reject_status(c.req);
    if (got != c.status)
      std::fprintf(stderr, "  request %s: got %u\n", c.req, got);
    CHECK_EQ(got, c.status);
  }
  // Size limits.
  std::string big = "GET / HTTP/1.1\r\nHost: a\r\nX: " + std::string(9000, 'a') + "\r\n\r\n";
  CHECK_EQ(reject_status(big), 431);
  std::string many = "GET / HTTP/1.1\r\nHost: a\r\n";
  for (int i = 0; i < 70; ++i)
    many += "X: y\r\n";
  CHECK_EQ(reject_status(many + "\r\n"), 431);
  // Incomplete but already over the limit fails early.
  std::string partial = "GET / HTTP/1.1\r\nX: " + std::string(9000, 'a');
  CHECK_EQ(reject_status(partial), 431);
  // HTTP/1.0 without Host is fine, and not persistent unless asked.
  http::head_parser p;
  http::request_head h;
  CHECK(parse_all("GET / HTTP/1.0\r\n\r\n", h, p) == head_state::complete);
  CHECK(!h.keep_alive);
}

TEST_CASE("http: chunked decoding across segmentation and its limits") {
  const std::string body = "4;ext=\"q\"\r\nWiki\r\n6\r\npedia \r\nE\r\nin "
                           "\r\n\r\nchunks.\r\n0\r\nTrailer: x\r\n\r\nREST";
  for (std::size_t step = 1; step <= 7; ++step) {
    std::string buf = body;
    http::chunked_decoder d;
    std::string decoded;
    std::size_t at = 0;
    bool done = false;
    while (!done && at < buf.size()) {
      const std::size_t n = std::min(step, buf.size() - at);
      // The decoder sees everything not yet consumed (as a connection buffer would).
      std::string window = buf.substr(at, n);
      auto r = d.feed({window.data(), window.size()}, {});
      REQUIRE(!r.failed);
      decoded.append(window.data(), r.produced);
      // Unconsumed bytes are offered again with the next step.
      at += r.consumed;
      done = r.done;
      if (r.consumed == 0 && !done)
        REQUIRE(false);
    }
    CHECK(done);
    CHECK(decoded == "Wikipedia in \r\n\r\nchunks.");
    CHECK(buf.substr(at) == "REST");
  }
  auto fails = [](std::string s, const http::limits& lim = {}) {
    http::chunked_decoder d;
    return d.feed({s.data(), s.size()}, lim).failed;
  };
  CHECK(fails("x\r\n"));
  CHECK(fails("ffffffffffffffffff\r\n"));
  CHECK(fails("5\nhello\r\n"));
  CHECK(fails("5\r\nhelloXX"));
  CHECK(fails("5;" + std::string(300, 'e') + "\r\n"));
  http::limits small;
  small.max_body = 8;
  CHECK(fails("5\r\nhello\r\n5\r\nworld\r\n", small));
}

// --- server over simulated streams --------------------------------------------------------
namespace {
struct echo_handler {
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/missing") {
      rs.status = 404;
      rs.write("no\n");
      return;
    }
    if (rq.path() == "/close")
      rs.close = true;
    rs.add_field("X-Path", rq.path());
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.target());
    rs.write(" ");
    rs.write_number(rq.body.size());
    rs.write(" ");
    rs.write({reinterpret_cast<const char*>(rq.body.data()), rq.body.size()});
  }
};

struct fixture {
  fixture() : b(w), clock(w), ex(clock_ref(clock)) {}
  sim::world w;
  sim::io_backend b;
  sim::virtual_clock clock;
  exec::fixed_executor<64> ex;
  fixed_buffer_pool<16384, 8> conn_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  fixed_buffer_pool<4096, 32> client_pool;
  http::server_config cfg;
  http::server_stats stats;
  echo_handler h;
  io::cancel_source stop;

  ~fixture() {
    // Stop lingering server connections before their streams and pools go away.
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
};

task<void> send_text(sim::stream& s, lease l, std::string_view text) {
  std::memcpy(l.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  (void)co_await io::write_all(s, std::move(l));
}

// Reads until EOF (or the deadline).
task<void> read_all(fixture& f, sim::stream& s, std::string* out, duration limit = seconds(120)) {
  io::cancel_source src;
  exec::executor::deadline dl(f.ex, src, f.ex.now() + limit);
  for (;;) {
    auto c = co_await s.read(f.client_pool.try_acquire(), src.token());
    if (!c.status || *c.status == 0)
      co_return;
    out->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
}

// Sends `text` (in pieces of `chunk` bytes, `gap` apart), optionally half-closes, and
// collects the reply until EOF.
task<void> exchange(fixture& f, std::string text, std::string* reply, std::size_t chunk = 0,
                    duration gap = {}, bool half_close = true) {
  auto [client, server] = sim::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  if (chunk == 0)
    chunk = text.size();
  for (std::size_t at = 0; at < text.size(); at += chunk) {
    co_await send_text(client, f.client_pool.try_acquire(),
                       std::string_view(text).substr(at, chunk));
    if (gap.ns)
      co_await f.ex.sleep_for(gap);
  }
  if (half_close)
    (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}

std::size_t count(const std::string& s, std::string_view what) {
  std::size_t n = 0;
  for (auto p = s.find(what); p != std::string::npos; p = s.find(what, p + 1))
    ++n;
  return n;
}
} // namespace

TEST_CASE("http: server answers pipelined keep-alive requests and closes on EOF") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET /one HTTP/1.1\r\nHost: a\r\n\r\n"
                         "POST /two HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello"
                         "HEAD /three HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /missing HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 3u);
  CHECK_EQ(count(reply, "HTTP/1.1 404 Not Found\r\n"), 1u);
  CHECK(reply.find("GET /one 0 ") != std::string::npos);
  CHECK(reply.find("POST /two 5 hello") != std::string::npos);
  CHECK(reply.find("X-Path: /three\r\nContent") == std::string::npos); // field order: extras last
  CHECK(reply.find("X-Path: /three\r\n\r\nHTTP/1.1 404") != std::string::npos); // HEAD: no body
  CHECK(reply.find("Content-Length: 14\r\nX-Path: /three") != std::string::npos);
  CHECK_EQ(f.stats.requests, 4u);
  CHECK(f.stats.pipelined >= 3u);
}

TEST_CASE("http: server decodes chunked bodies split across many segments") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /c HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "3\r\nabc\r\n4;x=y\r\ndefg\r\n0\r\nT: 1\r\n\r\n"
                         "GET /after HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n"
                         "GET /ignored HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply, 3, milliseconds(1))));
  CHECK(reply.find("POST /c 7 abcdefg") != std::string::npos);
  CHECK(reply.find("GET /after 0") != std::string::npos);
  CHECK(reply.find("Connection: close") != std::string::npos);
  CHECK(reply.find("/ignored") == std::string::npos);
}

TEST_CASE("http: smuggling attempts get 400 and the connection closes") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(
      f,
      "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 6\r\nTransfer-Encoding: chunked\r\n\r\n"
      "0\r\n\r\nGET /smuggled HTTP/1.1\r\nHost: a\r\n\r\n",
      &reply)));
  CHECK(reply.starts_with("HTTP/1.1 400 Bad Request\r\n"));
  CHECK(reply.find("Connection: close") != std::string::npos);
  CHECK(reply.find("smuggled") == std::string::npos);
  CHECK_EQ(f.stats.bad_requests, 1u);
}

TEST_CASE("http: slow heads time out with 408 at an absolute deadline") {
  fixture f;
  std::string reply;
  // One byte every second never completes a head within the 10 s head timeout.
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(f, "GET / HTTP/1.1\r\nHost: a\r\nX: " + std::string(100, 'a'), &reply, 1,
                         seconds(1), false)));
  CHECK(reply.starts_with("HTTP/1.1 408 Request Timeout\r\n"));
  CHECK_EQ(f.stats.timeouts, 1u);
  CHECK(f.w.now() - start < seconds(130));
  // An idle connection closes silently after the idle timeout.
  std::string idle;
  REQUIRE(f.run(exchange(f, "", &idle, 1, {}, false)));
  CHECK(idle.empty());
}

namespace {
task<void> continue_flow(fixture& f, std::string* interim, std::string* reply) {
  auto [client, server] = sim::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  co_await send_text(
      client, f.client_pool.try_acquire(),
      "POST /e HTTP/1.1\r\nHost: a\r\nExpect: 100-continue\r\nContent-Length: 2\r\n\r\n");
  auto c = co_await client.read(f.client_pool.try_acquire());
  if (c.status)
    interim->assign(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  co_await send_text(client, f.client_pool.try_acquire(), "ok");
  (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}
} // namespace

TEST_CASE("http: 100-continue, body limits and oversize heads") {
  fixture f;
  std::string interim, reply;
  REQUIRE(f.run(continue_flow(f, &interim, &reply)));
  CHECK(interim == "HTTP/1.1 100 Continue\r\n\r\n");
  CHECK(reply.find("POST /e 2 ok") != std::string::npos);
  // A declared body larger than the connection buffer: 413 before reading it.
  f.cfg.limits.max_body = 1 << 20;
  std::string big;
  REQUIRE(f.run(exchange(f, "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 100000\r\n\r\n", &big)));
  CHECK(big.starts_with("HTTP/1.1 413 "));
  // A chunked body growing past the buffer: 413.
  std::string chunks = "POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";
  for (int i = 0; i < 20; ++i)
    chunks += "3e8\r\n" + std::string(1000, 'z') + "\r\n";
  std::string big2;
  REQUIRE(f.run(exchange(f, chunks, &big2, 1500)));
  CHECK(big2.starts_with("HTTP/1.1 413 "));
  // A head that exceeds the limit: 431.
  std::string head431;
  REQUIRE(
      f.run(exchange(f, "GET / HTTP/1.1\r\nHost: a\r\nX: " + std::string(9000, 'q') + "\r\n\r\n",
                     &head431, 2000)));
  CHECK(head431.starts_with("HTTP/1.1 431 "));
}
