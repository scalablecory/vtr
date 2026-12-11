// HTTP parser and server tests. The server runs over simulated byte streams with a virtual
// clock, so timeouts are exact and runs are deterministic.
//
// Sections, in order (each opens with a "// --- " banner): the parser; the server over
// simulated streams; trailers, Date and retention; streaming; sends per response; the head
// scans; responses without content; admission; resource failures.
// `tools/check.py list "http: <words>"` finds a case by name.
#include <cstdio>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/testing/failing.hpp>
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

// --- the parser --------------------------------------------------------------------------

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
      // RFC 9112 6.1: a final chunked after a coding we lack is unsupported, not unframed.
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip, chunked\r\n\r\n", 501},
      // RFC 9112 3.2: an invalid Host value; userinfo in an absolute-form target.
      {"GET / HTTP/1.1\r\nHost: a b\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a/b\r\n\r\n", 400},
      {"GET http://u@b/ HTTP/1.1\r\nHost: b\r\n\r\n", 400},
      // RFC 9110 9.3.6: CONNECT needs a port.
      {"CONNECT a: HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"CONNECT a HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"CONNECT a:99999 HTTP/1.1\r\nHost: a\r\n\r\n", 400},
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
  // A request line over the limit is a target too long for us (RFC 9112 3: 414).
  CHECK_EQ(reject_status("GET /" + std::string(9000, 'a') + " HTTP/1.1\r\nHost: a\r\n\r\n"), 414);
  CHECK_EQ(reject_status("GET /" + std::string(9000, 'a')), 414);
  // HTTP/1.0 without Host is fine, and not persistent unless asked.
  http::head_parser p;
  http::request_head h;
  CHECK(parse_all("GET / HTTP/1.0\r\n\r\n", h, p) == head_state::complete);
  CHECK(!h.keep_alive);
  // Absolute-form: the target's authority replaces Host (RFC 9112 3.2.2).
  p.reset();
  CHECK(parse_all("GET http://b.example:81/x?y HTTP/1.1\r\nHost: a\r\n\r\n", h, p) ==
        head_state::complete);
  CHECK(h.host == "b.example:81");
  p.reset();
  CHECK(parse_all("GET / HTTP/1.1\r\nHost: [::1]:8080\r\n\r\n", h, p) == head_state::complete);
}

namespace {
bool parses(std::string_view s, http::request_head& h) {
  http::head_parser p;
  return parse_all(s, h, p) == head_state::complete;
}
} // namespace

TEST_CASE("http: request-line and field edge cases (RFC 9110 2-5, RFC 9112 2-3)") {
  http::request_head h;
  // 9110 4.2.1: an http URI with an empty host is invalid.
  CHECK_EQ(reject_status("GET http:///x HTTP/1.1\r\nHost: a\r\n\r\n"), 400);
  // 9110 5.1: unrecognized fields are kept for the handler.
  REQUIRE(parses("GET / HTTP/1.1\r\nHost: a\r\nX-Unknown-Thing: 1\r\n\r\n", h));
  CHECK(h.find("x-unknown-thing") == "1");
  // 9110 5.5: obs-text in a value is opaque.
  REQUIRE(parses("GET / HTTP/1.1\r\nHost: a\r\nX: caf\xe9 \xff\r\n\r\n", h));
  CHECK(h.find("X") == "caf\xe9 \xff");
  // 9110 5.6.1: empty list elements are ignored.
  REQUIRE(parses("GET / HTTP/1.1\r\nHost: a\r\nConnection: , ,close,\r\n\r\n", h));
  CHECK(!h.keep_alive);
  REQUIRE(parses("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: , chunked\r\n\r\n", h));
  CHECK(h.body == http::framing::chunked);
  // 9110 2.5: a higher minor version is processed as HTTP/1.1 (persistent by default).
  REQUIRE(parses("GET / HTTP/1.7\r\nHost: a\r\n\r\n", h));
  CHECK(h.keep_alive);
  // 9112 2.2: empty lines before the request line are ignored.
  REQUIRE(parses("\r\n\r\n\r\n\r\nGET / HTTP/1.1\r\nHost: a\r\n\r\n", h));
  // 9112 2.2: whitespace between the start line and the first field is rejected.
  CHECK_EQ(reject_status("GET / HTTP/1.1\r\n Host: a\r\n\r\n"), 400);
  // 9112 3: request lines of 8000 octets are supported.
  REQUIRE(parses("GET /" + std::string(7980, 'a') + " HTTP/1.1\r\nHost: a\r\n\r\n", h));
  // 9112 3.2.3, 3.2.4: authority-form only for CONNECT, asterisk-form only for OPTIONS.
  CHECK_EQ(reject_status("GET a:80 HTTP/1.1\r\nHost: a\r\n\r\n"), 400);
  CHECK_EQ(reject_status("GET * HTTP/1.1\r\nHost: a\r\n\r\n"), 400);
  CHECK(parses("OPTIONS * HTTP/1.1\r\nHost: a\r\n\r\n", h));
  CHECK(parses("CONNECT a:443 HTTP/1.1\r\nHost: a:443\r\n\r\n", h));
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
    if (rq.path() == "/nocontent")
      rs.status = 204; // what the handler writes after this is dropped
    if (rq.path() == "/notmodified")
      rs.status = 304;
    if (rq.path() == "/reset")
      rs.status = 205;
    if (rq.path() == "/status600")
      rs.status = 600; // not a status code (RFC 9110 15)
    if (rq.path() == "/status99")
      rs.status = 99;
    if (rq.path() == "/status100")
      rs.status = 100; // interim: a client would take the next response as this one's
    if (rq.path() == "/status101")
      rs.status = 101;             // no upgrade is implemented
    if (rq.path() == "/bighead") { // more fields than the head's 512 bytes hold
      static const std::string big(600, 'v');
      rs.add_field("X-Big", big);
    }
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

// Frame storage in the four classes the M1 composition uses. GCC keeps each coroutine
// separate; Clang at -O2 merges a connection's coroutines into larger frames (HALO): the
// 16 KiB class.
using frame_classes = frame_pool_set<fixed_frame_pool<512, 16>, fixed_frame_pool<1024, 16>,
                                     fixed_frame_pool<4096, 8>, fixed_frame_pool<16384, 4>>;
// Counts the requests made with an explicit alignment: a coroutine frame asks for
// `natural`, a single-instance pool for its block's alignment, so these are the blocks the
// connection's per-request pool took.
struct frame_set : frame_classes {
  std::size_t aligned_requests = 0;
  void* allocate(std::size_t n, std::size_t align = vtr::alloc::natural) noexcept {
    if (align != vtr::alloc::natural)
      ++aligned_requests;
    return frame_classes::allocate(n, align);
  }
};

template <class Handler, std::size_t RespSize = 4096>
struct fixture_t {
  fixture_t() : b(w), clock(w), ex(clock_ref(clock)) {}
  frame_set* frames = nullptr; // the connections' frames when set, else the default pool
  sim::world w;
  sim::io_backend b;
  sim::virtual_clock clock;
  exec::fixed_executor<64> ex;
  fixed_buffer_pool<16384, 8> conn_pool;
  fixed_buffer_pool<RespSize, 8> resp_pool;
  fixed_buffer_pool<4096, 32> client_pool;
  http::server_config cfg;
  http::server_stats stats;
  Handler h;
  io::cancel_source stop;

  ~fixture_t() {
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

using fixture = fixture_t<echo_handler>;

task<void> send_text(sim::stream& s, lease l, std::string_view text) {
  std::memcpy(l.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  (void)co_await io::write_all(s, std::move(l));
}

// Reads until EOF (or the deadline).
template <class F>
task<void> read_all(F& f, sim::stream& s, std::string* out, duration limit = seconds(120)) {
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
template <class F>
task<void> exchange(F& f, std::string text, std::string* reply, std::size_t chunk = 0,
                    duration gap = {}, bool half_close = true) {
  auto [client, server] = sim::make_stream_pair(f.b);
  if (f.frames)
    f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                      f.stats, f.stop.token(), *f.frames));
  else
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

TEST_CASE(
    "http: response heads: status line, one of each field, HEAD, Upgrade, HTTP/1.0 (RFC 9110)") {
  fixture f;
  std::string get, head, up, old;
  REQUIRE(f.run(exchange(f, "GET /x HTTP/1.1\r\nHost: a\r\n\r\n", &get)));
  REQUIRE(f.run(exchange(f, "HEAD /x HTTP/1.1\r\nHost: a\r\n\r\n", &head)));
  REQUIRE(f.run(exchange(
      f, "GET /x HTTP/1.1\r\nHost: a\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n", &up)));
  REQUIRE(f.run(exchange(
      f, "POST /x HTTP/1.0\r\nExpect: 100-continue\r\nContent-Length: 3\r\n\r\nabc", &old)));
  // RFC 9112 4: the status line keeps the space and a reason phrase.
  CHECK(get.starts_with("HTTP/1.1 200 OK\r\n"));
  // RFC 9110 5.3: each of the server's own fields once; 8.6: Content-Length when known;
  // 10.2.4: the Server field is one product token.
  for (std::string_view name : {"\r\nServer: ", "\r\nContent-Length: ", "\r\nContent-Type: "})
    CHECK_EQ(count(get, name), 1u);
  CHECK(get.find("\r\nServer: vtr\r\n") != std::string::npos);
  CHECK(get.ends_with("\r\n\r\nGET /x 0 "));
  // RFC 9110 9.3.2: HEAD gets the GET handler's fields and no content.
  CHECK(head.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(head.find("\r\nContent-Length: 10\r\n") != std::string::npos); // "HEAD /x 0 "
  CHECK(head.find("\r\nX-Path: /x\r\n") != std::string::npos);
  CHECK(head.ends_with("\r\n\r\n"));
  // RFC 9110 7.8: Upgrade is ignored, never offered.
  CHECK(up.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(up.find("Upgrade") == std::string::npos);
  CHECK(up.find("101") == std::string::npos);
  // RFC 9110 15.2: no 1xx to an HTTP/1.0 client, even one that sent Expect.
  CHECK(old.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(old.find("100 Continue") == std::string::npos);
  CHECK(old.ends_with("POST /x 3 abc"));
}

namespace {
constexpr auto prepared_ok = http::prepare_response<200>([] {
  return std::array{http::field{"Cache-Control", "no-store"},
                    http::field{"Content-Type", "text/html"}};
});
constexpr auto prepared_common = http::prepare([] {
  return std::array{http::field{"Server", "prepared"}, http::field{"Content-Type", "text/csv"},
                    http::field{"X-Set", "1"}};
});
struct prepared_handler {
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/ok") {
      CHECK(rs.use(prepared_ok));
      rs.add_field("X-Dynamic", "2");
      rs.write("hi");
    } else if (rq.path() == "/changed") { // status set after the prepared response
      CHECK(rs.use(prepared_ok));
      rs.status = 404;
      rs.write("no");
    } else if (rq.path() == "/fields") {
      CHECK(rs.use(prepared_common));
      rs.write("a,b");
    } else if (rq.path() == "/nocontent") { // a set with Content-Type on a 204
      CHECK(rs.use(prepared_common));
      rs.status = 204;
    } else if (rq.path() == "/request-set") {
      static constexpr auto req =
          http::prepare_request_fields([] { return std::array{http::field{"Host", "a"}}; });
      CHECK(!rs.use(req)); // a request's set is refused
      rs.write("x");
    }
  }
};
using prepared_fixture = fixture_t<prepared_handler>;

std::string head_of(const std::string& reply) {
  return reply.substr(0, reply.find("\r\n\r\n") + 4);
}
} // namespace

TEST_CASE("http: a prepared response is the head's start, its fields then the connection's") {
  prepared_fixture f;
  f.cfg.server_name = "vtr";
  std::string r;
  REQUIRE(f.run(exchange(f, "GET /ok HTTP/1.1\r\nHost: a\r\n\r\n", &r)));
  CHECK_EQ(head_of(r), std::string("HTTP/1.1 200 OK\r\nCache-Control: no-store\r\n"
                                   "Content-Type: text/html\r\nServer: vtr\r\n"
                                   "Content-Length: 2\r\nX-Dynamic: 2\r\n\r\n"));
}

TEST_CASE("http: a status changed after a prepared response gets its own status line") {
  prepared_fixture f;
  f.cfg.server_name = "vtr";
  std::string r;
  REQUIRE(f.run(exchange(f, "GET /changed HTTP/1.1\r\nHost: a\r\n\r\n", &r)));
  CHECK_EQ(head_of(r), std::string("HTTP/1.1 404 Not Found\r\nCache-Control: no-store\r\n"
                                   "Content-Type: text/html\r\nServer: vtr\r\n"
                                   "Content-Length: 2\r\n\r\n"));
}

TEST_CASE("http: a prepared set's Server and Content-Type replace the connection's") {
  prepared_fixture f;
  f.cfg.server_name = "vtr";
  std::string r, nc;
  REQUIRE(f.run(exchange(f, "GET /fields HTTP/1.1\r\nHost: a\r\n\r\n", &r)));
  CHECK_EQ(head_of(r), std::string("HTTP/1.1 200 OK\r\nServer: prepared\r\nContent-Type: "
                                   "text/csv\r\nX-Set: 1\r\nContent-Length: 3\r\n\r\n"));
  // Without content, the set's Content-Type is left out (RFC 9110 15.4.5).
  REQUIRE(f.run(exchange(f, "GET /nocontent HTTP/1.1\r\nHost: a\r\n\r\n", &nc)));
  CHECK_EQ(head_of(nc), std::string("HTTP/1.1 204 No Content\r\nServer: prepared\r\n"
                                    "X-Set: 1\r\n\r\n"));
  std::string rq;
  REQUIRE(f.run(exchange(f, "GET /request-set HTTP/1.1\r\nHost: a\r\n\r\n", &rq)));
  CHECK(rq.starts_with("HTTP/1.1 200 OK\r\nServer: vtr\r\n"));
}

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

TEST_CASE("http: the last request a connection may carry is answered with Connection: close") {
  fixture f;
  f.cfg.max_requests_per_connection = 2;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET /one HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /two HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /three HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 2u);
  CHECK_EQ(count(reply, "Connection: close\r\n"), 1u);
  CHECK(reply.find("GET /two") > reply.find("Connection: close")); // on the second, not the first
  CHECK(reply.find("GET /three") == std::string::npos);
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

// --- trailers, Date, retention ------------------------------------------------------------

TEST_CASE("http: trailers of a chunked body reach the handler; malformed ones get 400") {
  struct trailer_handler {
    std::string seen;
    void operator()(const http::request& rq, http::response& rs) {
      seen.clear();
      for (const auto& t : rq.trailers())
        seen += std::string(t.name) + "=" + std::string(t.value) + ";";
      rs.write(seen);
    }
  };
  fixture_t<trailer_handler> f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /t HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "3\r\nabc\r\n0\r\nX-Sum:  12 \r\nX-Other: y\r\n\r\n"
                         "GET /n HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n",
                         &reply, 2, milliseconds(1))));
  CHECK(reply.find("X-Sum=12;X-Other=y;") != std::string::npos);
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  // Field lookups do not see trailers, and trailers do not see fields.
  http::request_head h;
  h.fields[0] = {"Host", "a"};
  h.field_count = 1;
  http::parse_error e;
  REQUIRE(http::parse_trailers("Host: b\r\nT: 1\r\n\r\n", {}, h, e));
  CHECK(h.find("host") == "a");
  CHECK(h.find_trailer("host") == "b");
  CHECK(h.find("t").empty());
  CHECK(!http::parse_trailers("bad trailer\r\n\r\n", {}, h, e));
  CHECK_EQ(e.status, 400u);
  http::limits few;
  few.max_fields = 2;
  CHECK(!http::parse_trailers("A: 1\r\nB: 2\r\n\r\n", few, h, e));
  CHECK_EQ(e.status, 431u);
  std::string bad;
  REQUIRE(f.run(exchange(f,
                         "POST /t HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "0\r\nno colon here\r\n\r\n",
                         &bad)));
  CHECK(bad.starts_with("HTTP/1.1 400 "));
}

TEST_CASE("http: Date is sent only by handlers with a wall clock, as IMF-fixdate") {
  char d[29];
  http::format_http_date(784111777, d);
  CHECK(std::string_view(d, 29) == "Sun, 06 Nov 1994 08:49:37 GMT");
  http::format_http_date(0, d);
  CHECK(std::string_view(d, 29) == "Thu, 01 Jan 1970 00:00:00 GMT");
  http::format_http_date(951782400, d); // leap day
  CHECK(std::string_view(d, 29) == "Tue, 29 Feb 2000 00:00:00 GMT");
  http::format_http_date(4102444799, d);
  CHECK(std::string_view(d, 29) == "Thu, 31 Dec 2099 23:59:59 GMT");
  struct dated : echo_handler {
    std::int64_t unix_time() const noexcept { return 784111777; }
  };
  fixture_t<dated> f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET / HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.find("\r\nDate: Sun, 06 Nov 1994 08:49:37 GMT\r\n") != std::string::npos);
  fixture g;
  std::string plain;
  REQUIRE(g.run(exchange(g, "GET / HTTP/1.1\r\nHost: a\r\n\r\n", &plain)));
  CHECK(plain.find("Date:") == std::string::npos);
}

namespace {
struct forwarding_handler {
  http::retention_budget* budget;
  std::vector<http::retained> kept; // /keep holds the body past the call
  void operator()(const http::request& rq, http::response& rs) {
    auto r = rq.detach(*budget);
    if (!r) {
      rs.status = 503;
      rs.write("no budget\n");
      return;
    }
    if (rq.path() == "/keep") {
      kept.push_back(std::move(r));
      rs.write("kept\n");
      return;
    }
    // The head still reads fine from the detached storage while the handler runs.
    rs.add_field("X-Target", rq.target());
    rs.forward(std::move(r));
  }
};
} // namespace

TEST_CASE("http: a detached body is forwarded without a copy, charged to a budget") {
  http::retention_budget budget(2 * 16384);
  fixture_t<forwarding_handler> f;
  f.h.budget = &budget;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /echo HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello"
                         "POST /echo HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "2\r\nhi\r\n0\r\n\r\n"
                         "HEAD /echo HTTP/1.1\r\nHost: a\r\nContent-Length: 3\r\n\r\nabc",
                         &reply)));
  CHECK(reply.find("Content-Length: 5\r\nX-Target: /echo\r\n\r\nhello") != std::string::npos);
  CHECK(reply.find("Content-Length: 2\r\nX-Target: /echo\r\n\r\nhi") != std::string::npos);
  CHECK(reply.find("Content-Length: 3\r\nX-Target: /echo\r\n\r\n") != std::string::npos);
  CHECK(reply.find("abc") == std::string::npos); // HEAD: no body
  CHECK_EQ(budget.detached, 3u);
  CHECK_EQ(budget.used, 0u); // refunded after each send
  CHECK_EQ(budget.peak, 16384u);
  // Kept buffers stay charged; past the budget, detach is refused and the pool is intact.
  std::string keep;
  REQUIRE(f.run(exchange(f,
                         "POST /keep HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\n\r\n1"
                         "POST /keep HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\n\r\n2"
                         "POST /keep HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\n\r\n3",
                         &keep)));
  CHECK_EQ(count(keep, "kept"), 2u);
  CHECK_EQ(count(keep, "503"), 1u);
  CHECK_EQ(budget.used, 2u * 16384u);
  CHECK_EQ(budget.refused, 1u);
  CHECK(std::string_view(reinterpret_cast<const char*>(f.h.kept[1].bytes().data()), 1) == "2");
  f.h.kept.clear();
  CHECK_EQ(budget.used, 0u);
  CHECK_EQ(f.conn_pool.available(), 8u);
}

// --- streaming ----------------------------------------------------------------------------

namespace {
struct stream_handler {
  std::uint64_t reads = 0;
  exec::executor* ex = nullptr;
  buffer_pool *conn = nullptr, *resp = nullptr;
  std::uint32_t min_conn = ~0u, min_resp = ~0u;
  int finish_ok = -1, fifth_trailer = -1, write_after_fail = -1;
  bool borrowed_ok = false; // the last /borrowed write_borrowed succeeded
  template <class Body, class Out>
  task<void> stream(const http::request_head& h, Body& body, Out& out) {
    const std::string_view path = h.target.substr(0, h.target.find('?'));
    if (path == "/status600" || path == "/status100") {
      out.status = path == "/status600" ? 600 : 100;
      (void)co_await out.write("never sent");
      (void)co_await out.finish();
      co_return;
    }
    if (path == "/headlen") {
      // A HEAD response declaring what GET would send, with nothing written.
      out.content_length = 1234;
      finish_ok = co_await out.finish() ? 1 : 0;
      co_return;
    }
    if (path == "/short") {
      // Declares 10 bytes and sends 3: finish reports it, and the connection must close.
      out.content_length = 10;
      (void)co_await out.write("abc");
      (void)co_await out.flush();
      finish_ok = co_await out.finish() ? 1 : 0;
      co_return;
    }
    if (path == "/trailers") {
      // Fills most of a response buffer, then four trailers too large to share it with
      // the last chunk: they go in a second buffer. A fifth is refused.
      // Chunked once flushed: a small first piece, then most of a (4 KiB) buffer.
      if (!co_await out.write("s") || !co_await out.flush())
        co_return;
      if (!co_await out.write(std::string(4096 - 600, 't')))
        co_return;
      const std::string v(150, 'v');
      for (const char* n : {"X-A", "X-B", "X-C", "X-D"})
        (void)out.add_trailer(n, v);
      fifth_trailer = out.add_trailer("X-E", "e") ? 1 : 0;
      (void)co_await out.finish(); // while `v`, which the trailers borrow, is alive
      co_return;
    }
    if (path == "/starve") {
      // Every response buffer taken mid-body: the write fails, and later ones too.
      (void)co_await out.write("before");
      (void)co_await out.flush();
      std::vector<vtr::lease> held;
      for (auto l = resp->try_acquire(); !l.empty(); l = resp->try_acquire())
        held.push_back(std::move(l));
      const bool w1 = co_await out.write("during");
      const bool f1 = co_await out.flush();
      held.clear();
      const bool w2 = co_await out.write("after");
      write_after_fail = !w1 && !f1 && !w2 ? 1 : 0;
      co_return;
    }
    if (path == "/slow") {
      // A handler slower than the sender: it paces the reads; the server holds one
      // connection buffer, whatever the body size.
      std::uint64_t n = 0;
      for (;;) {
        auto piece = co_await body.read();
        if (!piece || piece->empty())
          break;
        n += piece->size();
        min_conn = std::min(min_conn, conn->available());
        co_await ex->sleep_for(milliseconds(5));
      }
      for (int i = 0; i < 20; ++i) { // and the response goes out one buffer at a time
        if (!co_await out.write(std::string(3000, 'r')))
          co_return;
        min_resp = std::min(min_resp, resp->available());
      }
      co_return;
    }
    if (path == "/lease") {
      // Owned buffers with room for chunk framing go out as they are; others are copied.
      for (int i = 0; i < 3; ++i) {
        vtr::lease l = resp->try_acquire(32);
        std::memset(l.append(1000).data(), '0' + i, 1000);
        if (i == 1)
          l = lease::borrow(no_headroom_);
        if (i == 1)
          std::memset(l.append(10).data(), 'n', 10);
        if (!co_await out.write(std::move(l)))
          co_return;
      }
      co_return;
    }
    if (path == "/ignore") {
      (void)co_await out.write("ignored\n");
      co_return;
    }
    if (path == "/headroom") { // one owned buffer with room for the head in front
      vtr::lease l = resp->try_acquire(512);
      std::memset(l.append(1000).data(), 'h', 1000);
      (void)co_await out.write(std::move(l));
      co_return;
    }
    if (path == "/borrowed") { // more than a response buffer, from the handler's memory
      static const std::string big = [] {
        std::string s(10000, 'b');
        for (std::size_t i = 0; i < s.size(); i += 7)
          s[i] = static_cast<char>('a' + i % 26);
        return s;
      }();
      if (h.target.find("len") != std::string_view::npos)
        out.content_length = big.size() + 2;
      (void)co_await out.write("<");
      // "?one": every free response buffer is held, so the borrowed write has only the
      // one its own flush of the head returns (M3N-11).
      std::vector<vtr::lease> held;
      if (h.target.find("one") != std::string_view::npos)
        while (resp->available() > 0)
          held.push_back(resp->try_acquire());
      borrowed_ok = co_await out.write_borrowed(std::as_bytes(std::span(big)));
      held.clear();
      (void)co_await out.write(">");
      co_return;
    }
    if (path == "/nocontent") {
      out.status = 204;
      (void)co_await out.write("dropped");
      (void)co_await out.flush();
      (void)co_await out.write("dropped too");
      co_return;
    }
    if (path == "/big") {
      // 100 000 bytes in pieces of 999: more than any one response buffer.
      std::string piece(999, 'x');
      for (std::size_t sent = 0; sent < 100000;) {
        const std::size_t n = std::min<std::size_t>(999, 100000 - sent);
        for (std::size_t i = 0; i < n; ++i)
          piece[i] = static_cast<char>('a' + (sent + i) % 26);
        if (!co_await out.write(std::string_view(piece).substr(0, n)))
          co_return;
        sent += n;
      }
      out.add_trailer("X-Sent", "100000");
      co_return;
    }
    if (path == "/len") {
      out.content_length = 6;
      (void)co_await out.write("abc");
      (void)co_await out.flush();
      (void)co_await out.write("def");
      (void)co_await out.finish();
      co_return;
    }
    // Default: read the whole body, report its size, a checksum and the trailers.
    std::uint64_t n = 0, sum = 0;
    for (;;) {
      auto piece = co_await body.read();
      ++reads;
      if (!piece) {
        out.status = 499; // handler saw the error; the server answers if not started
        co_return;
      }
      if (piece->empty())
        break;
      for (std::byte b : *piece)
        sum = sum * 31 + std::to_integer<unsigned>(b);
      n += piece->size();
    }
    std::string text = "n=" + std::to_string(n) + " sum=" + std::to_string(sum);
    for (const auto& t : body.trailers())
      text += " " + std::string(t.name) + "=" + std::string(t.value);
    (void)co_await out.write(text);
  }
  std::byte no_headroom_[10];
};
using sfixture = fixture_t<stream_handler>;

std::uint64_t pattern_sum(std::size_t n) {
  std::uint64_t sum = 0;
  for (std::size_t i = 0; i < n; ++i)
    sum = sum * 31 + static_cast<unsigned>('a' + i % 26);
  return sum;
}
std::string pattern(std::size_t n) {
  std::string s(n, 0);
  for (std::size_t i = 0; i < n; ++i)
    s[i] = static_cast<char>('a' + i % 26);
  return s;
}
// Decodes the chunked body that follows the first head in `reply`.
std::string dechunk(const std::string& reply, std::string* trailers) {
  const auto at = reply.find("\r\n\r\n");
  std::string raw = reply.substr(at + 4);
  http::chunked_decoder d;
  http::limits lim;
  lim.max_body = 1 << 20;
  auto r = d.feed({raw.data(), raw.size()}, lim);
  if (r.failed || !r.done)
    return "<bad chunked body>";
  *trailers = raw.substr(r.trailer_from, r.trailer_size);
  return raw.substr(0, r.produced);
}
} // namespace

namespace {
// A server end whose peer never reads: reads come from the sim stream, every write waits
// until it is canceled (the peer's window stays shut).
struct unread_stream {
  sim::stream s;
  exec::executor* ex = nullptr;
  unsigned* blocked = nullptr;
  struct stalled_write : io::cancel_registration {
    exec::executor* ex;
    io::cancel_token t;
    vtr::lease l;
    unsigned* blocked;
    exec::schedule_node node{};
    bool await_ready() const noexcept { return t.requested(); }
    void await_suspend(std::coroutine_handle<> h) {
      node.handle = h;
      ++*blocked;
      if (!t.register_callback(*this, &fire))
        ex->post(node); // can never be canceled: the test fails on its time limit instead
    }
    static void fire(io::cancel_registration* r) noexcept {
      auto* self = static_cast<stalled_write*>(r);
      self->ex->post(self->node);
    }
    io::completion<std::size_t> await_resume() {
      return {std::unexpected(io::error::canceled), std::move(l)};
    }
    ~stalled_write() { ex->unpost(node); }
  };
  auto read(vtr::lease l, io::cancel_token t = {}) { return s.read(std::move(l), t); }
  stalled_write write(vtr::lease l, io::cancel_token t = {},
                      io::write_option = io::write_option::none) {
    return {{}, ex, t, std::move(l), blocked};
  }
  io::result<void> shutdown_write() { return s.shutdown_write(); }
  void close() { s.close(); }
};
static_assert(io::byte_stream<unread_stream>);

// A client asks for /big, which the server cannot send; then the server is stopped.
task<void> unread_big(sfixture& f, sim::stream* client, unsigned* blocked, instant* ended) {
  auto [c, s] = sim::make_stream_pair(f.b);
  *client = std::move(c);
  f.ex.spawn(http::serve_connection(unread_stream{std::move(s), &f.ex, blocked}, f.ex, f.conn_pool,
                                    f.resp_pool, f.h, f.cfg, f.stats, f.stop.token()));
  co_await send_text(*client, f.client_pool.try_acquire(), "GET /big HTTP/1.1\r\nHost: a\r\n\r\n");
  co_await f.ex.sleep_for(seconds(1)); // the first send is blocked by now
  f.stop.request_cancel();
  while (f.ex.stats().live_tasks > 0) // the connection (this task is not counted)
    co_await f.ex.sleep_for(milliseconds(10));
  *ended = f.ex.now();
}
} // namespace

TEST_CASE("http: a send blocked by a peer that does not read ends at stop") {
  // The send was bounded by write_timeout (30 s) only, not by the server's stop: shutdown
  // waited that long, and a composition tearing down sooner resumed it afterwards.
  sfixture f;
  sim::stream client;
  unsigned blocked = 0;
  instant ended{};
  const instant start = f.ex.now();
  REQUIRE(f.run(unread_big(f, &client, &blocked, &ended), seconds(120)));
  CHECK(blocked >= 1u);
  CHECK(ended - start < seconds(2));
}

TEST_CASE("http: streamed request bodies larger than the connection buffer") {
  sfixture f;
  const std::string body = pattern(100000); // the connection buffer is 16 KiB
  f.cfg.limits.max_body = 1 << 20;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /up HTTP/1.1\r\nHost: a\r\nContent-Length: 100000\r\n\r\n" + body +
                             "GET /after HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n",
                         &reply, 3000)));
  const std::string expect = "n=100000 sum=" + std::to_string(pattern_sum(100000));
  CHECK(reply.find(expect) != std::string::npos);
  CHECK(reply.find("n=0 sum=0") != std::string::npos); // the pipelined GET after it
  CHECK(f.h.reads > 7u);                               // pieces, not one buffer
  // Chunked, with trailers, in odd segment sizes.
  std::string chunked = "POST /up HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";
  for (std::size_t at = 0; at < body.size(); at += 7000) {
    const std::size_t n = std::min<std::size_t>(7000, body.size() - at);
    char line[16];
    std::snprintf(line, sizeof line, "%zx\r\n", n);
    chunked += line + body.substr(at, n) + "\r\n";
  }
  chunked += "0\r\nX-Check: yes\r\n\r\n";
  std::string reply2;
  REQUIRE(f.run(exchange(f, chunked, &reply2, 1777)));
  CHECK(reply2.find(expect + " X-Check=yes") != std::string::npos);
  // Past max_body: the handler sees an error and the server answers 413.
  f.cfg.limits.max_body = 50000;
  std::string reply3;
  REQUIRE(f.run(exchange(f, chunked, &reply3, 4000)));
  CHECK(reply3.starts_with("HTTP/1.1 413 "));
  CHECK(reply3.find("499") == std::string::npos);
}

TEST_CASE("http: a streamed response of unknown length is chunked, with trailers") {
  sfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /big HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.find("Transfer-Encoding: chunked\r\n") != std::string::npos);
  CHECK(reply.find("Content-Length") == std::string::npos);
  std::string trailers;
  CHECK(dechunk(reply, &trailers) == pattern(100000));
  CHECK(trailers == "X-Sent: 100000\r\n\r\n");
}

TEST_CASE("http: a streamed response with a declared length is not chunked") {
  sfixture f; // written across two flushes
  std::string len;
  REQUIRE(f.run(exchange(f, "GET /len HTTP/1.1\r\nHost: a\r\n\r\n", &len)));
  CHECK(len.find("Content-Length: 6\r\n") != std::string::npos);
  CHECK(len.ends_with("\r\n\r\nabcdef"));
}

TEST_CASE("http: a streamed response that ends before a flush gets a Content-Length") {
  sfixture f;
  std::string small;
  REQUIRE(f.run(exchange(f, "GET / HTTP/1.1\r\nHost: a\r\n\r\n", &small)));
  CHECK(small.find("Content-Length: 9\r\n") != std::string::npos);
  CHECK(small.ends_with("n=0 sum=0"));
}

TEST_CASE("http: a streamed response to HTTP/1.0 is not chunked; the body ends at close") {
  sfixture f;
  std::string old;
  REQUIRE(f.run(exchange(f, "GET /big HTTP/1.0\r\n\r\n", &old)));
  CHECK(old.find("Transfer-Encoding") == std::string::npos);
  CHECK(old.find("Connection: close") != std::string::npos);
  CHECK(old.ends_with(pattern(100000)));
}

TEST_CASE("http: a streamed response shorter than its Content-Length closes the connection") {
  sfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET /short HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /after HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK_EQ(f.h.finish_ok, 0);
  CHECK(reply.find("Content-Length: 10\r\n") != std::string::npos);
  CHECK(reply.ends_with("\r\n\r\nabc")); // nothing after: the pipelined request is not served
}

TEST_CASE("http: trailers that do not fit with the last chunk go in another buffer") {
  sfixture f;
  f.h.resp = &f.resp_pool;
  std::string reply;
  REQUIRE(
      f.run(exchange(f, "GET /trailers HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n", &reply)));
  CHECK_EQ(f.h.fifth_trailer, 0); // max_trailers is 4
  std::string trailers;
  CHECK(dechunk(reply, &trailers) == "s" + std::string(4096 - 600, 't'));
  const std::string v(150, 'v');
  CHECK(trailers == "X-A: " + v + "\r\nX-B: " + v + "\r\nX-C: " + v + "\r\nX-D: " + v + "\r\n\r\n");
}

TEST_CASE("http: a response stream that cannot get a buffer fails, and stays failed") {
  sfixture f;
  f.h.resp = &f.resp_pool;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET /starve HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /after HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK_EQ(f.h.write_after_fail, 1);
  CHECK(reply.find("before") != std::string::npos);
  CHECK(reply.find("after") == std::string::npos); // the connection closed
  CHECK_EQ(f.resp_pool.available(), 8u);
}

TEST_CASE("http: a streamed response to HEAD sends the head only") {
  sfixture f;
  std::string head;
  REQUIRE(f.run(exchange(f, "HEAD /big HTTP/1.1\r\nHost: a\r\n\r\n", &head)));
  CHECK(head.ends_with("Transfer-Encoding: chunked\r\n\r\n"));
}

TEST_CASE("http: a streamed HEAD response declares GET's length and keeps the connection") {
  sfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "HEAD /headlen HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /len HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK_EQ(f.h.finish_ok, 1); // no body to meet the length: not a failure
  CHECK(reply.find("Content-Length: 1234\r\n") != std::string::npos);
  CHECK(reply.ends_with("\r\n\r\nabcdef")); // the pipelined GET was served after it
}

// A final status is 200 to 599: a 1xx is interim (RFC 9110 15.2), so a client sent one
// as the only response takes the next response on the connection as this request's
// (M3 review M3N-2); 101 needs an upgrade the server does not implement.
TEST_CASE("http: a streamed final status outside 200 to 599 is answered 500 and closes") {
  for (const char* path : {"/status600", "/status100"}) {
    sfixture f;
    std::string reply;
    REQUIRE(f.run(exchange(f,
                           std::string("GET ") + path + " HTTP/1.1\r\nHost: a\r\n\r\n" +
                               "GET /len HTTP/1.1\r\nHost: a\r\n\r\n",
                           &reply)));
    CHECK(reply.starts_with("HTTP/1.1 500 "));
    CHECK(reply.find(path + 7) == std::string::npos);
    CHECK(reply.find("never sent") == std::string::npos);
    CHECK(reply.find("abcdef") == std::string::npos); // closed: the GET was not served
    CHECK_EQ(f.stats.invalid_status, 1u);
  }
}

TEST_CASE("http: a buffered final status outside 200 to 599 is answered 500 and closes") {
  for (const char* path : {"/status600", "/status99", "/status100", "/status101"}) {
    fixture f;
    std::string reply;
    REQUIRE(f.run(exchange(f,
                           std::string("GET ") + path + " HTTP/1.1\r\nHost: a\r\n\r\n" +
                               "GET /x HTTP/1.1\r\nHost: a\r\n\r\n",
                           &reply)));
    CHECK(reply.starts_with("HTTP/1.1 500 "));
    CHECK(reply.find("GET /x") == std::string::npos);
    CHECK_EQ(f.stats.invalid_status, 1u);
  }
}

TEST_CASE("http: a body the streaming handler ignores is drained; the next request is served") {
  sfixture f;
  f.cfg.limits.max_body = 1 << 20;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /ignore HTTP/1.1\r\nHost: a\r\nContent-Length: 40000\r\n\r\n" +
                             std::string(40000, 'q') +
                             "GET / HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n",
                         &reply, 4000)));
  CHECK(reply.find("ignored") != std::string::npos);
  CHECK(reply.find("n=0 sum=0") != std::string::npos);
}

TEST_CASE("http: with 100-continue and a handler that does not read, no 100 and a close") {
  // The response, then close, and the body is never requested (RFC 9110 10.1.1).
  sfixture f;
  f.cfg.limits.max_body = 1 << 20;
  std::string waited;
  REQUIRE(f.run(exchange(
      f, "POST /ignore HTTP/1.1\r\nHost: a\r\nExpect: 100-continue\r\nContent-Length: 9\r\n\r\n",
      &waited)));
  CHECK(waited.find("100 Continue") == std::string::npos);
  CHECK(waited.find("ignored") != std::string::npos);
  CHECK(waited.find("Connection: close") != std::string::npos);
}

TEST_CASE("http: with 100-continue a handler that reads gets the 100 sent first") {
  sfixture f;
  f.cfg.limits.max_body = 1 << 20;
  std::string go;
  REQUIRE(f.run(exchange(
      f, "POST / HTTP/1.1\r\nHost: a\r\nExpect: 100-continue\r\nContent-Length: 2\r\n\r\n", &go)));
  CHECK(go.starts_with("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 "));
}

TEST_CASE("http: streaming keeps one connection buffer; owned buffers are sent as they are") {
  sfixture f;
  f.cfg.limits.max_body = 1 << 20;
  f.h.ex = &f.ex;
  f.h.conn = &f.conn_pool;
  f.h.resp = &f.resp_pool;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /slow HTTP/1.1\r\nHost: a\r\nContent-Length: 200000\r\n\r\n" +
                             std::string(200000, 'u'),
                         &reply, 4000)));
  std::string trailers;
  CHECK_EQ(dechunk(reply, &trailers).size(), 60000u);
  CHECK_EQ(f.h.min_conn, 7u); // this connection's buffer only
  CHECK(f.h.min_resp >= 7u);  // at most one response buffer in flight
  std::string leased;
  REQUIRE(f.run(exchange(f, "GET /lease HTTP/1.1\r\nHost: a\r\n\r\n", &leased)));
  CHECK(dechunk(leased, &trailers) ==
        std::string(1000, '0') + std::string(10, 'n') + std::string(1000, '2'));
  CHECK_EQ(f.resp_pool.available(), 8u);
}

// --- sends per response (decision 0027 options; the buffering item of phase 7) -------------

namespace {
// As exchange(), also reporting the writes the server made on its end, by option.
template <class F>
task<void> exchange_counting(F& f, std::string text, std::string* reply,
                             sim::stream::option_counts* writes) {
  auto [client, server] = sim::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  for (std::size_t at = 0; at < text.size(); at += 4000) // a client buffer holds 4096
    co_await send_text(client, f.client_pool.try_acquire(),
                       std::string_view(text).substr(at, 4000));
  (void)client.shutdown_write();
  co_await read_all(f, client, reply);
  *writes = client.peer_write_options();
}
std::uint32_t total(const sim::stream::option_counts& w) {
  return w.none + w.flush + w.flush_and_shutdown_write;
}
} // namespace

TEST_CASE("http: a response that closes the connection is one send, shutting down with it") {
  fixture f;
  std::string close, keep;
  sim::stream::option_counts wc{}, wk{};
  REQUIRE(f.run(exchange_counting(f, "GET /close HTTP/1.1\r\nHost: a\r\n\r\n", &close, &wc)));
  CHECK(close.find("Connection: close\r\n") != std::string::npos);
  CHECK_EQ(wc.flush_and_shutdown_write, 1u); // the FIN can ride with the response
  CHECK_EQ(total(wc), 1u);
  // Kept alive, the response is a plain send; the close comes later with the client's EOF.
  REQUIRE(f.run(exchange_counting(f, "GET / HTTP/1.1\r\nHost: a\r\n\r\n", &keep, &wk)));
  CHECK_EQ(wk.none, 1u);
  CHECK_EQ(total(wk), 1u);
  // An error response closes too.
  std::string bad;
  sim::stream::option_counts wb{};
  REQUIRE(f.run(exchange_counting(f, "GET / HTTP/9.9\r\nHost: a\r\n\r\n", &bad, &wb)));
  CHECK(bad.starts_with("HTTP/1.1 505"));
  CHECK_EQ(wb.flush_and_shutdown_write, 1u);
  CHECK_EQ(total(wb), 1u);
}

TEST_CASE("http: pipelined responses leave together when the next request is already here") {
  { // three requests in one read: three responses in one send
    fixture f;
    std::string reply;
    sim::stream::option_counts w{};
    REQUIRE(f.run(exchange_counting(f,
                                    "GET /a HTTP/1.1\r\nHost: a\r\n\r\n"
                                    "POST /b HTTP/1.1\r\nHost: a\r\nContent-Length: 2\r\n\r\nhi"
                                    "GET /c HTTP/1.1\r\nHost: a\r\n\r\n",
                                    &reply, &w)));
    CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 3u);
    CHECK(reply.find("GET /a 0 ") < reply.find("POST /b 2 hi"));
    CHECK(reply.find("POST /b 2 hi") < reply.find("GET /c 0 "));
    CHECK_EQ(total(w), 1u); // it was three before
    CHECK_EQ(f.stats.batched, 2u);
  }
  { // 2 KiB response buffers, 1 KiB echoes: the second has no room behind the first
    fixture_t<echo_handler, 2048> f;
    const std::string query(1000, 'q');
    const std::string get = "GET /e?" + query + " HTTP/1.1\r\nHost: a\r\n\r\n";
    std::string reply;
    sim::stream::option_counts w{};
    REQUIRE(f.run(exchange_counting(f, get + get + "GET /z HTTP/1.1\r\nHost: a\r\n\r\n", &reply,
                                    &w)));
    CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 3u);
    CHECK_EQ(count(reply, query), 2u);
    CHECK(reply.find("GET /z 0 ") > reply.rfind(query)); // in request order
    // The first held; the second, with no room behind it, sent after it in a send of its
    // own (and held no more); the third alone.
    CHECK_EQ(total(w), 3u);
    CHECK_EQ(f.stats.batched, 1u);
  }
  // Not held: the next request's head is cut short, or its body is not all here (the
  // client may be waiting for this response before it sends more).
  for (const char* rest : {"GET /b HTTP/1.1\r\nHo",
                           "POST /b HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhe",
                           "POST /b HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"}) {
    fixture f;
    std::string reply;
    sim::stream::option_counts w{};
    REQUIRE(f.run(exchange_counting(f, std::string("GET /a HTTP/1.1\r\nHost: a\r\n\r\n") + rest,
                                    &reply, &w)));
    CHECK(reply.find("GET /a 0 ") != std::string::npos);
    CHECK_EQ(f.stats.batched, 0u);
  }
}

TEST_CASE("http: a forwarded body leaves with its head in one send when they fit together") {
  http::retention_budget budget(4 * 16384);
  fixture_t<forwarding_handler> f;
  f.h.budget = &budget;
  const std::string big(5000, 'z'); // more than a response buffer holds after its head
  const std::string pad(300, 'p');  // a request head long enough to hold the response's
  struct run_case {
    std::string request;
    std::uint32_t sends;
  };
  for (const run_case& c : {
           run_case{"POST /echo HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello", 1},
           run_case{"POST /echo HTTP/1.1\r\nHost: a\r\nX-Pad: " + pad +
                        "\r\nContent-Length: 5000\r\n\r\n" + big,
                    1},
           run_case{"POST /echo HTTP/1.1\r\nHost: a\r\nContent-Length: 5000\r\n\r\n" + big, 2},
       }) {
    std::string reply;
    sim::stream::option_counts w{};
    REQUIRE(f.run(exchange_counting(f, c.request, &reply, &w)));
    const std::string body = c.request.substr(c.request.find("\r\n\r\n") + 4);
    CHECK(reply.ends_with("\r\n\r\n" + body)); // the head, then the body, intact
    CHECK_EQ(total(w), c.sends);
  }
  CHECK_EQ(budget.used, 0u);
  CHECK_EQ(f.conn_pool.available(), 8u);
}

TEST_CASE("http: a streamed owned buffer with headroom carries the head in its send") {
  sfixture f;
  f.h.resp = &f.resp_pool;
  std::string reply, trailers;
  sim::stream::option_counts w{};
  REQUIRE(f.run(exchange_counting(
      f, "GET /headroom HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n", &reply, &w)));
  CHECK_EQ(dechunk(reply, &trailers), std::string(1000, 'h'));
  CHECK_EQ(total(w), 2u); // head and content, then the last chunk
  CHECK_EQ(w.flush_and_shutdown_write, 1u);
  CHECK_EQ(f.resp_pool.available(), 8u);
}

TEST_CASE("http: a handler's flush reaches the stream as a flush; full buffers do not") {
  sfixture f;
  std::string reply;
  sim::stream::option_counts w{};
  REQUIRE(f.run(exchange_counting(f, "GET /trailers HTTP/1.1\r\nHost: a\r\n\r\n", &reply, &w)));
  CHECK_EQ(w.flush, 1u); // the handler's one flush(), after "s"
  CHECK(w.none >= 1u);   // the rest
}

TEST_CASE("http: borrowed content is sent from the handler's memory, chunked or with a length") {
  sfixture f;
  std::string chunked, sized, trailers;
  REQUIRE(f.run(exchange(f, "GET /borrowed HTTP/1.1\r\nHost: a\r\n\r\n", &chunked)));
  const std::string body = dechunk(chunked, &trailers);
  REQUIRE(body.size() == 10002u);
  CHECK(body.front() == '<' && body.back() == '>');
  CHECK(body[1] == 'a' && body[8] == 'h' && body[2] == 'b');
  REQUIRE(f.run(exchange(f, "GET /borrowed?len HTTP/1.1\r\nHost: a\r\n\r\n", &sized)));
  CHECK(sized.find("Content-Length: 10002\r\n") != std::string::npos);
  CHECK(sized.ends_with(">"));
  CHECK_EQ(sized.substr(sized.find("\r\n\r\n") + 4), body);
  CHECK_EQ(f.resp_pool.available(), 8u);
  // The chunk around the borrowed bytes is one gather write: the head with "<", the
  // size line, bytes and CRLF together, then ">" with the last chunk.
  std::string again;
  sim::stream::option_counts w{};
  REQUIRE(f.run(exchange_counting(f, "GET /borrowed HTTP/1.1\r\nHost: a\r\n\r\n", &again, &w)));
  CHECK_EQ(again, chunked);
  CHECK_EQ(w.none + w.flush + w.flush_and_shutdown_write, 3u);
  CHECK_EQ(f.resp_pool.available(), 8u);
}

// M3 review M3N-11: a borrowed chunk takes one response buffer (the gather table, which
// every response buffer has room for), never a second while holding it: with small
// buffers and a single one free, it still goes.
TEST_CASE("http: a borrowed chunk needs one response buffer") {
  fixture_t<stream_handler, 1024> f;
  f.h.ex = &f.ex;
  f.h.conn = &f.conn_pool;
  f.h.resp = &f.resp_pool;
  std::string chunked, trailers;
  REQUIRE(f.run(exchange(f, "GET /borrowed?one HTTP/1.1\r\nHost: a\r\n\r\n", &chunked)));
  CHECK(f.h.borrowed_ok);
  const std::string body = dechunk(chunked, &trailers);
  CHECK_EQ(body.size(), 10002u);
  CHECK(body.front() == '<' && body.back() == '>');
  CHECK_EQ(f.resp_pool.available(), 8u);
}

// --- the head scans: SIMD against portable -----------------------------------------------

#include <vtr/http/detail/scan.hpp>

TEST_CASE("http: SIMD and portable scans agree, at every alignment and boundary") {
  // A deterministic generator over an alphabet rich in the bytes the scans care about.
  std::uint64_t x = 0x9e3779b97f4a7c15;
  auto next = [&] {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return x;
  };
  const char alphabet[] = {'\r',   '\n',   'a',    ' ',    '\t',   '\x7f', '\x00', '\x1f',
                           '\x20', '\x21', '\x7e', '\x80', '\xff', ':',    '/'};
  std::uint64_t compared = 0;
  for (int round = 0; round < 3000; ++round) {
    std::string s(next() % 80, 'x');
    for (char& c : s)
      if (next() % 4 == 0)
        c = alphabet[next() % sizeof alphabet];
    for (std::size_t from = 0; from <= s.size(); ++from) {
      CHECK_EQ(http::detail::find_head_end(s, from), http::detail::find_head_end_portable(s, from));
      CHECK_EQ(http::detail::find_crlf(s, from), http::detail::find_crlf_portable(s, from));
      const std::string_view t = std::string_view(s).substr(from);
      CHECK_EQ(http::detail::invalid_value_char(t), http::detail::invalid_value_char_portable(t));
      CHECK_EQ(http::detail::invalid_target_char(t), http::detail::invalid_target_char_portable(t));
      // A value followed by readable bytes (bad ones too, which must not count).
      const std::string_view v = t.substr(0, next() % (t.size() + 1));
      CHECK_EQ(http::detail::invalid_value_char(v, s.data() + s.size()),
               http::detail::invalid_value_char_portable(v));
      ++compared;
    }
  }
  CHECK(compared > 100000u);
  // The terminator straddling a 16-byte block, and at the very end.
  for (std::size_t at = 0; at < 40; ++at) {
    std::string s(at, 'a');
    s += "\r\n\r\n";
    CHECK_EQ(http::detail::find_head_end(s, 0), at);
    s.pop_back();
    CHECK_EQ(http::detail::find_head_end(s, 0), http::detail::not_found);
  }
}

// --- responses without content -----------------------------------------------------------

TEST_CASE("http: 204 and 304 responses carry no content or framing fields") {
  // RFC 9110 6.4.1, 8.6 and RFC 9112 6.1. The connection stays usable afterwards.
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET /nocontent HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /notmodified HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /x HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  const auto second = reply.find("HTTP/1.1 304");
  const auto third = reply.find("HTTP/1.1 200");
  REQUIRE(reply.starts_with("HTTP/1.1 204 No Content\r\n"));
  REQUIRE(second != std::string::npos && third != std::string::npos && second < third);
  const std::string first_two = reply.substr(0, third);
  CHECK(first_two.find("Content-Length") == std::string::npos);
  CHECK(first_two.find("Transfer-Encoding") == std::string::npos);
  CHECK(first_two.find("Content-Type") == std::string::npos); // nothing to describe
  CHECK(reply.substr(third).find("\r\nContent-Type: ") != std::string::npos);
  CHECK(first_two.find("GET") == std::string::npos); // no body
  CHECK(reply.substr(second).find("\r\n\r\nHTTP/1.1 200") != std::string::npos);
  CHECK(reply.ends_with("GET /x 0 "));
  // 205: no content, but framed with Content-Length: 0 (RFC 9110 15.3.6, RFC 9112 6.3).
  fixture f2;
  std::string reset;
  REQUIRE(f2.run(exchange(f2, "GET /reset HTTP/1.1\r\nHost: a\r\n\r\n", &reset)));
  CHECK(reset.starts_with("HTTP/1.1 205 Reset Content\r\n"));
  CHECK(reset.find("\r\nContent-Length: 0\r\n") != std::string::npos);
  CHECK(reset.ends_with("\r\n\r\n"));
  // A streaming handler's 204: nothing it writes is sent, and nothing is chunked.
  sfixture g;
  std::string streamed;
  REQUIRE(g.run(exchange(g,
                         "GET /nocontent HTTP/1.1\r\nHost: a\r\n\r\n"
                         "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 2\r\n\r\nhi",
                         &streamed)));
  REQUIRE(streamed.starts_with("HTTP/1.1 204 No Content\r\n"));
  const auto next = streamed.find("HTTP/1.1 200");
  REQUIRE(next != std::string::npos);
  CHECK(streamed.substr(0, next).find("dropped") == std::string::npos);
  CHECK(streamed.substr(0, next).find("Transfer-Encoding") == std::string::npos);
  CHECK(streamed.substr(0, next).ends_with("\r\n\r\n"));
}

// --- admission: the connection limit and rejections --------------------------------------

namespace {
// Hands out queued server ends, then reports the listener closed (which ends serve()).
struct queue_listener {
  using stream_type = sim::stream;
  using endpoint_type = io::ipv4_endpoint;
  std::vector<sim::stream> queued;
  io::testing::ready<io::result<sim::stream>> accept(io::cancel_token = {}) {
    if (queued.empty())
      return {std::unexpected(io::error::closed)};
    sim::stream s = std::move(queued.front());
    queued.erase(queued.begin());
    return {std::move(s)};
  }
  io::ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
static_assert(io::stream_listener<queue_listener>);

task<void> over_capacity(fixture& f, std::string* first, std::string* second) {
  auto [c1, s1] = sim::make_stream_pair(f.b);
  auto [c2, s2] = sim::make_stream_pair(f.b);
  queue_listener l;
  l.queued.push_back(std::move(s1));
  l.queued.push_back(std::move(s2));
  co_await http::serve(l, f.ex, f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg, f.stats, 1,
                       f.stop.token());
  // The first connection is being served (it waits for a request); the second was over
  // the limit of one.
  co_await read_all(f, c2, second, seconds(5));
  co_await send_text(c1, f.client_pool.try_acquire(), "GET / HTTP/1.1\r\nHost: a\r\n\r\n");
  (void)c1.shutdown_write();
  co_await read_all(f, c1, first, seconds(5));
}
} // namespace

TEST_CASE("http: a connection over the limit gets 503 before it is closed") {
  // It was closed without a response: the client could not tell overload from a fault.
  fixture f;
  std::string first, second;
  REQUIRE(f.run(over_capacity(f, &first, &second), seconds(30)));
  CHECK_EQ(f.stats.rejected_connections, 1u);
  CHECK(second.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK(second.find("\r\nRetry-After: 1\r\n") != std::string::npos);
  CHECK(second.find("\r\nConnection: close\r\n") != std::string::npos);
  CHECK(first.starts_with("HTTP/1.1 200 OK\r\n")); // the one being served is unaffected
}

namespace {
// A server end that records what the server did with it: bytes read before close(), and
// whether writing was shut down first. Closing with input unread resets a TCP connection.
struct close_watch {
  std::size_t read = 0, read_at_close = 0;
  bool shut = false, closed = false;
};
struct watched_stream {
  sim::stream s;
  close_watch* w = nullptr;
  struct counting_read {
    io::slot_awaiter<sim::stream::read_ops> a;
    close_watch* w;
    bool await_ready() { return a.await_ready(); }
    template <class H>
    auto await_suspend(H h) {
      return a.await_suspend(h);
    }
    io::completion<std::size_t> await_resume() {
      auto c = a.await_resume();
      if (c.status)
        w->read += *c.status;
      return c;
    }
  };
  counting_read read(vtr::lease l, io::cancel_token t = {}) { return {s.read(std::move(l), t), w}; }
  auto write(vtr::lease l, io::cancel_token t = {}, io::write_option o = io::write_option::none) {
    return s.write(std::move(l), t, o);
  }
  io::result<void> shutdown_write() {
    w->shut = true;
    return s.shutdown_write();
  }
  void close() {
    if (w != nullptr && !w->closed) {
      w->closed = true;
      w->read_at_close = w->read;
    }
    s.close();
  }
};
static_assert(io::byte_stream<watched_stream>);

struct watched_listener {
  using stream_type = watched_stream;
  using endpoint_type = io::ipv4_endpoint;
  std::vector<watched_stream> queued;
  io::testing::ready<io::result<watched_stream>> accept(io::cancel_token = {}) {
    if (queued.empty())
      return {std::unexpected(io::error::closed)};
    watched_stream s = std::move(queued.front());
    queued.erase(queued.begin());
    return {std::move(s)};
  }
  io::ipv4_endpoint local_endpoint() const noexcept { return {}; }
};

constexpr std::string_view busy_request = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";

// Two connections with a limit of one; the second has sent its request before it is
// accepted, then waits for the answer.
task<void> rejected_after_request(fixture& f, close_watch* w, std::string* second) {
  auto [c1, s1] = sim::make_stream_pair(f.b);
  auto [c2, s2] = sim::make_stream_pair(f.b);
  co_await send_text(c2, f.client_pool.try_acquire(), busy_request);
  (void)c2.shutdown_write();
  watched_listener l;
  static close_watch unused;
  l.queued.push_back({std::move(s1), &unused});
  l.queued.push_back({std::move(s2), w});
  co_await http::serve(l, f.ex, f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg, f.stats, 1,
                       f.stop.token());
  co_await read_all(f, c2, second, seconds(5));
  c1.close();
}
} // namespace

TEST_CASE("http: a rejected connection whose request arrived is closed gracefully") {
  // The accept loop wrote the 503 and closed at once, with the request unread: on TCP
  // that close is a reset, which can reach the client before (or instead of) the 503.
  fixture f;
  f.cfg.lingering_rejections = 1;
  close_watch w;
  std::string second;
  REQUIRE(f.run(rejected_after_request(f, &w, &second), seconds(30)));
  CHECK(second.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK(w.shut);
  CHECK(w.closed);
  CHECK_EQ(w.read_at_close, busy_request.size()); // the request was read, not left unread
  CHECK_EQ(f.stats.rejecting, 0u);
  CHECK_EQ(f.stats.rejected_connections, 1u);
}

TEST_CASE("http: without lingering rejections the 503 is written and closed at once") {
  // lingering_rejections 0 (the default) keeps the inline close: no task, no frame.
  fixture f;
  close_watch w;
  std::string second;
  REQUIRE(f.run(rejected_after_request(f, &w, &second), seconds(30)));
  CHECK(second.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK(w.closed);
  CHECK_EQ(w.read_at_close, 0u);
}

namespace {
// Reads the response to a closing request, then reports the connection buffers in use
// while the server lingers (the client has not closed its side yet).
task<void> linger_buffers(fixture& f, std::string* reply, std::uint32_t* in_use) {
  auto [client, server] = sim::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  co_await send_text(client, f.client_pool.try_acquire(), "GET /close HTTP/1.1\r\nHost: a\r\n\r\n");
  co_await read_all(f, client, reply, seconds(5)); // to the server's FIN
  *in_use = 8 - f.conn_pool.available();
  client.close();
}
} // namespace

TEST_CASE("http: a lingering connection drains into its own buffer, not a second one") {
  // finish() took a second connection buffer to drain into while the connection still
  // held its own: under churn, lingering connections emptied the pool.
  fixture f;
  std::string reply;
  std::uint32_t in_use = 0;
  REQUIRE(f.run(linger_buffers(f, &reply, &in_use), seconds(30)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK_EQ(in_use, 1u);
}

// --- resource failures: timers, buffers, frames and accepts ------------------------------

namespace {
// The server's timer arms for one request, sent whole or in `pieces` pieces 1 ms apart
// (the client's own arms, one sleep per piece and the read deadline, are subtracted).
template <class F>
std::uint64_t server_arms(std::size_t pieces) {
  F f;
  const std::string rq =
      "POST /p HTTP/1.1\r\nHost: a\r\nContent-Length: 40\r\n\r\n" + std::string(40, 'b');
  const std::size_t chunk = pieces ? (rq.size() + pieces - 1) / pieces : 0;
  std::string reply;
  const auto before = f.ex.stats().timers_armed;
  REQUIRE(f.run(exchange(f, rq, &reply, chunk, pieces ? milliseconds(1) : duration{})));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  const std::uint64_t client = 1 + (pieces ? (rq.size() + chunk - 1) / chunk : 0);
  return f.ex.stats().timers_armed - before - client;
}
} // namespace

TEST_CASE("http: a request in many pieces arms one timer per phase, not one per read") {
  // Each read armed and removed its own deadline: a head and body in 30 pieces cost 30
  // heap insertions and removals instead of one per phase (head, body).
  CHECK_EQ(server_arms<fixture>(30), server_arms<fixture>(0) + 2);
  CHECK_EQ(server_arms<sfixture>(30), server_arms<sfixture>(0) + 2);
}

TEST_CASE("http: a connection with no connection buffer gets 503 and a graceful close") {
  // It was closed at once with its request unread (a reset at the client), uncounted.
  fixture f;
  std::vector<lease> held;
  for (lease l = f.conn_pool.try_acquire(); !l.empty(); l = f.conn_pool.try_acquire())
    held.push_back(std::move(l));
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET / HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK(reply.find("no connection buffer") != std::string::npos);
  CHECK_EQ(f.stats.no_buffer, 1u);
}

TEST_CASE("http: a response head that does not fit is answered with 500, not dropped") {
  // The connection closed without a word when the handler's fields overflowed the head.
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /bighead HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  CHECK(reply.find("response head too large") != std::string::npos);
  CHECK(reply.find("X-Big") == std::string::npos);
  CHECK_EQ(f.stats.oversized_heads, 1u);
}

namespace {
template <class F>
std::size_t frames_for(F& f, frame_set& set, int requests, const char* req) {
  std::string text, reply;
  for (int i = 0; i < requests; ++i)
    text += req;
  const std::size_t before = set.allocations();
  VTR_ASSERT(f.run(exchange(f, text, &reply)));
  VTR_ASSERT(count(reply, "HTTP/1.1 200 OK\r\n") == static_cast<std::size_t>(requests));
  return set.allocations() - before;
}
} // namespace

TEST_CASE("http: a connection's coroutine frames come from the allocator it is given") {
  // Each request used to take its frames from the general allocator (a first-fit list with
  // O(n) free on UEFI). Given an allocator, every frame of the server's own coroutines
  // comes from it, and the number per request is fixed.
  {
    fixture f;
    frame_set set;
    f.frames = &set;
    const auto one =
        frames_for(f, set, 1, "POST /p HTTP/1.1\r\nHost: a\r\nContent-Length: 2\r\n\r\nhi");
    const auto five =
        frames_for(f, set, 5, "POST /p HTTP/1.1\r\nHost: a\r\nContent-Length: 2\r\n\r\nhi");
    std::printf("buffered: %zu frames for 1 request, %zu per further request, largest %zu B\n", one,
                (five - one) / 4, set.largest());
    CHECK(one > 0);
    CHECK_EQ((five - one) % 4, 0u); // the same number for each request
    CHECK(five - one <= 4 * 8);
    CHECK_EQ(set.fallbacks(), 0u);
    CHECK_EQ(set.in_use(), 0u);
    // Each connection's requests share one block (CA-8): two connections, two blocks,
    // whether they served one request or five.
    CHECK_EQ(set.aligned_requests, 2u);
  }
  {
    sfixture f;
    frame_set set;
    f.frames = &set;
    const auto one = frames_for(f, set, 1, "GET /s HTTP/1.1\r\nHost: a\r\n\r\n");
    const auto five = frames_for(f, set, 5, "GET /s HTTP/1.1\r\nHost: a\r\n\r\n");
    std::printf("streaming: %zu frames for 1 request, %zu per further request, largest %zu B\n",
                one, (five - one) / 4, set.largest());
    CHECK_EQ((five - one) % 4, 0u);
    CHECK_EQ(set.fallbacks(), 0u);
    CHECK_EQ(set.in_use(), 0u);
  }
}

TEST_CASE("http: a declared body that never fully arrives gets 408, buffered handler") {
  fixture f;
  // Length and chunked: 408 at the body deadline.
  std::string slow, slow_chunked;
  REQUIRE(f.run(exchange(f, "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 100\r\n\r\nabc", &slow,
                         0, {}, false)));
  CHECK(slow.starts_with("HTTP/1.1 408 Request Timeout\r\n"));
  REQUIRE(
      f.run(exchange(f, "POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nab",
                     &slow_chunked, 0, {}, false)));
  CHECK(slow_chunked.starts_with("HTTP/1.1 408 Request Timeout\r\n"));
  CHECK_EQ(f.stats.timeouts, 2u);
}

TEST_CASE("http: a chunk size that is not hexadecimal gets 400, buffered handler") {
  fixture f;
  std::string bad;
  REQUIRE(f.run(exchange(
      f, "POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\nab\r\n0\r\n\r\n",
      &bad)));
  CHECK(bad.starts_with("HTTP/1.1 400 Bad Request\r\n"));
  CHECK(bad.find("Connection: close\r\n") != std::string::npos);
}

TEST_CASE("http: with every response buffer in use a request gets 503, buffered handler") {
  fixture f;
  // 503 from the connection's own buffer.
  std::vector<lease> held;
  for (lease l = f.resp_pool.try_acquire(); !l.empty(); l = f.resp_pool.try_acquire())
    held.push_back(std::move(l));
  std::string busy;
  REQUIRE(f.run(exchange(f, "GET / HTTP/1.1\r\nHost: a\r\n\r\n", &busy)));
  CHECK(busy.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
}

TEST_CASE("http: a failing accept backs off, one attempt per 100 ms") {
  // Accepts that fail for want of a resource used to be retried at once: a spin on one
  // core. In a forked child bounded by an alarm, a spin fails the test, not hangs it.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    bool ok = true;
    {
      fixture f;
      io::testing::failing_listener l; // no_buffer_space on every accept
      f.ex.spawn(http::serve(l, f.ex, f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg, f.stats, 4,
                             f.stop.token()));
      (void)f.run_until([&] { return f.w.now() >= instant{seconds(10).ns}; }, seconds(11));
      ok &= l.accepts >= 90 && l.accepts <= 110 && f.stats.accept_errors == l.accepts;
    }
    vtr::testing::exit_child(ok ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the accept loop spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

namespace {
task<void> serve_then_mark(fixture& fx, io::testing::failing_listener& li, bool* d) {
  co_await http::serve(li, fx.ex, fx.ex, fx.conn_pool, fx.resp_pool, fx.h, fx.cfg, fx.stats, 4,
                       fx.stop.token());
  *d = true;
}
} // namespace

TEST_CASE("http: a closed listener ends serve()") {
  fixture f;
  io::testing::failing_listener l;
  l.err = io::error::closed;
  bool done = false;
  REQUIRE(f.run(serve_then_mark(f, l, &done), seconds(1)));
  CHECK(done);
  CHECK_EQ(l.accepts, 1u);             // no retry after closed
  CHECK_EQ(f.stats.accept_errors, 0u); // and not counted as an error
}

namespace {
// Arms deadlines until the executor's timer heap is full; they never fire in the test.
struct full_timer_heap {
  explicit full_timer_heap(exec::executor& ex) {
    for (;;) {
      auto d = std::make_unique<exec::executor::deadline>(ex, src, ex.now() + seconds(100000));
      if (!d->active())
        break;
      held.push_back(std::move(d));
    }
  }
  io::cancel_source src;
  std::vector<std::unique_ptr<exec::executor::deadline>> held;
};

task<void> slow_client(sim::stream& client, lease l, std::size_t* got, bool* eof) {
  co_await send_text(client, std::move(l), "GET / HTTP/1.1\r\nHo"); // and nothing more
  fixed_buffer_pool<4096, 1> pool;
  for (;;) {
    auto r = co_await client.read(pool.try_acquire());
    if (!r.status || *r.status == 0) {
      *eof = true;
      co_return;
    }
    *got += *r.status;
  }
}
} // namespace

TEST_CASE("http: a head read whose deadline cannot be armed fails, so a slow sender is dropped") {
  // With the timer heap full, the head deadline used to be skipped silently: a client that
  // sent half a head held its connection for ever. The read now fails and is counted.
  fixture f;
  auto [client, server] = sim::make_stream_pair(f.b);
  full_timer_heap full(f.ex);
  REQUIRE(!full.held.empty());
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  std::size_t got = 0;
  bool eof = false;
  REQUIRE(f.run(slow_client(client, f.client_pool.try_acquire(), &got, &eof), seconds(10)));
  CHECK(eof);
  CHECK_EQ(got, 0u);
  CHECK(f.stats.timer_failures >= 1u);
  CHECK(f.ex.stats().timer_arm_failures >= 1u);
}

namespace {
// Answers 200, after filling the timer heap: the response's write deadline cannot be armed.
struct heap_filling_handler {
  exec::executor* ex = nullptr;
  std::unique_ptr<full_timer_heap> full;
  void operator()(const http::request&, http::response& rs) {
    full = std::make_unique<full_timer_heap>(*ex);
    rs.write("ok");
  }
};
} // namespace

TEST_CASE("http: a response whose write deadline cannot be armed is not sent unguarded") {
  // A send without its deadline could be held for ever by a peer that never reads.
  fixture_t<heap_filling_handler> f;
  f.h.ex = &f.ex;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET / HTTP/1.1\r\nHost: a\r\n\r\n", &reply), seconds(10)));
  CHECK(reply.empty());
  CHECK(f.stats.timer_failures >= 1u);
  f.h.full.reset();
}

TEST_CASE("http: failed accepts are classified: stop, retry at once, or back off") {
  using io::accept_action;
  CHECK(io::after_failed_accept(io::error::canceled) == accept_action::stop);
  CHECK(io::after_failed_accept(io::error::closed) == accept_action::stop);
  CHECK(io::after_failed_accept(io::error::connection_aborted) == accept_action::retry_now);
  CHECK(io::after_failed_accept(io::error::connection_reset) == accept_action::retry_now);
  CHECK(io::after_failed_accept(io::error::no_buffer_space) == accept_action::back_off);
  CHECK(io::after_failed_accept(io::error::io_failure) == accept_action::back_off);
}
