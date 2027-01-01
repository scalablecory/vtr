// http::client: against the server over simulated streams, and against scripted responses
// for each framing and each way a server can misbehave.
#include <optional>
#include <string>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/server.hpp>
#include <vtr/http/testing/entries.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using client_t = http::client<sim::legacy::stream, exec::executor>;

namespace {
http::testing::entries<> entries; // each parse's field entries (it starts empty for each)

// Answers "METHOD target length body" and, for /close, closes.
struct echo {
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/close")
      rs.close = true;
    rs.add_field("X-Seen-Host", rq.head.host);
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.target());
    rs.write(" ");
    rs.write_number(rq.body.size());
    rs.write(" ");
    rs.write({reinterpret_cast<const char*>(rq.body.data()), rq.body.size()});
  }
};

template <class H>
struct basic_fixture {
  basic_fixture() : b(w), clock(w), ex(clock_ref(clock)) {}
  sim::world w;
  sim::io_backend b;
  sim::virtual_clock clock;
  exec::executor ex;
  fixed_buffer_pool<16384, 8> conn_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  fixed_buffer_pool<4096, 8> client_pool;
  http::server_config scfg;
  http::server_stats sstats;
  http::client_config ccfg;
  http::client_stats cstats;
  H h;
  io::cancel_source stop;

  ~basic_fixture() {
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
  // A client end connected to the server.
  sim::legacy::stream serve() {
    auto [client, server] = sim::legacy::make_stream_pair(b);
    ex.spawn(http::serve_connection(std::move(server), ex, conn_pool, resp_pool, h, scfg, sstats,
                                    stop.token()));
    return std::move(client);
  }
};
using fixture = basic_fixture<echo>;

// The whole body, or "<error>".
task<std::string> body_of(client_t& c) {
  std::string out;
  for (;;) {
    auto p = co_await c.read();
    if (!p)
      co_return "<error>";
    if (p->empty())
      co_return out;
    out.append(reinterpret_cast<const char*>(p->data()), p->size());
  }
}

struct outcome {
  int status = 0;
  std::string body;
  bool reusable = false;
};

task<void> get(fixture& f, client_t& c, std::string_view target, outcome* out) {
  REQUIRE(c.begin("GET", target, "example.com"));
  REQUIRE(co_await c.finish());
  auto h = co_await c.receive(entries);
  REQUIRE(h.has_value());
  out->status = (*h)->status;
  out->body = co_await body_of(c);
  out->reusable = c.reusable();
  (void)f;
}

task<void> two_gets(fixture& f, outcome* a, outcome* b) {
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  co_await get(f, c, "/one", a);
  co_await get(f, c, "/two", b); // on the same connection
  s.close();
}
} // namespace

TEST_CASE("http client: requests on one kept-alive connection to the server") {
  fixture f;
  outcome a, b;
  REQUIRE(f.run(two_gets(f, &a, &b)));
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.body, std::string("GET /one 0 "));
  CHECK(a.reusable);
  CHECK_EQ(b.body, std::string("GET /two 0 "));
  CHECK_EQ(f.sstats.connections, 1u);
  CHECK_EQ(f.cstats.requests, 2u);
  CHECK_EQ(f.cstats.responses, 2u);
}

namespace {
task<void> posts(fixture& f, std::vector<std::string>* bodies) {
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  // Copied, buffered whole: a Content-Length.
  REQUIRE(c.begin("POST", "/a", "h"));
  REQUIRE(co_await c.write("hello"));
  REQUIRE(co_await c.finish());
  REQUIRE((co_await c.receive(entries)).has_value());
  bodies->push_back(co_await body_of(c));
  // Flushed early: chunked.
  REQUIRE(c.begin("POST", "/b", "h"));
  REQUIRE(co_await c.write("abc"));
  REQUIRE(co_await c.flush());
  REQUIRE(co_await c.write("def"));
  REQUIRE(co_await c.finish());
  REQUIRE((co_await c.receive(entries)).has_value());
  bodies->push_back(co_await body_of(c));
  // Owned buffers, with a declared length; the first carries the head.
  REQUIRE(c.begin("POST", "/c", "h"));
  REQUIRE(c.set_content_length(2000));
  for (char ch : {'x', 'y'}) {
    lease l = f.client_pool.try_acquire(600);
    std::memset(l.append(1000).data(), ch, 1000);
    REQUIRE(co_await c.write(std::move(l)));
  }
  REQUIRE(co_await c.finish());
  REQUIRE((co_await c.receive(entries)).has_value());
  bodies->push_back(co_await body_of(c));
  // Borrowed, more than a buffer holds, chunked.
  static const std::string big(9000, 'z');
  REQUIRE(c.begin("PUT", "/d", "h"));
  REQUIRE(co_await c.write_borrowed(std::as_bytes(std::span(big))));
  REQUIRE(co_await c.finish());
  REQUIRE((co_await c.receive(entries)).has_value());
  bodies->push_back(co_await body_of(c));
  CHECK(c.reusable());
  s.close();
}
} // namespace

TEST_CASE("http client: request bodies copied, chunked, owned and borrowed reach the server") {
  fixture f;
  f.scfg.limits.max_body = 1 << 20;
  std::vector<std::string> b;
  REQUIRE(f.run(posts(f, &b)));
  REQUIRE(b.size() == 4u);
  CHECK_EQ(b[0], std::string("POST /a 5 hello"));
  CHECK_EQ(b[1], std::string("POST /b 6 abcdef"));
  CHECK_EQ(b[2], "POST /c 2000 " + std::string(1000, 'x') + std::string(1000, 'y'));
  // The server got all 9000 bytes (the echo itself is cut at its 4 KiB response buffer).
  CHECK(b[3].starts_with("PUT /d 9000 "));
  CHECK_EQ(f.client_pool.available(), 8u);
}

namespace {
// Reads everything the client sent until `n` bytes have arrived.
task<std::string> read_n(fixture& f, sim::legacy::stream& ss, std::size_t n) {
  std::string out;
  while (out.size() < n) {
    auto r = co_await ss.read(f.conn_pool.try_acquire());
    if (!r.status || *r.status == 0)
      break;
    out.append(reinterpret_cast<const char*>(r.buffer.bytes().data()), r.buffer.size());
  }
  co_return out;
}
// A borrowed body larger than a request buffer: the buffered prefix (head and copied
// bytes), the chunk-size line, the caller's bytes and CR LF leave in one gather write.
task<void> borrowed_gather(fixture& f, bool chunked, std::string* wire,
                           sim::legacy::stream::mode_counts* writes) {
  auto [cs, ss] = sim::legacy::make_stream_pair(f.b);
  client_t c(cs, f.ex, f.client_pool, f.ccfg, f.cstats);
  static const std::string big(9000, 'z');
  REQUIRE(c.begin("PUT", "/g", "h"));
  if (!chunked)
    REQUIRE(c.set_content_length(3 + big.size()));
  REQUIRE(co_await c.write("abc")); // buffered behind the head
  REQUIRE(co_await c.write_borrowed(std::as_bytes(std::span(big))));
  *writes = cs.write_modes(); // before finish
  REQUIRE(co_await c.finish());
  CHECK_EQ(cs.write_modes().flush, 0u); // a request's end leaves with its turn
  const std::string head = chunked
                               ? "PUT /g HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n"
                               : "PUT /g HTTP/1.1\r\nHost: h\r\nContent-Length: 9003\r\n\r\n";
  const std::string want =
      chunked ? head + "3\r\nabc\r\n2328\r\n" + big + "\r\n0\r\n\r\n" : head + "abc" + big;
  *wire = co_await read_n(f, ss, want.size());
  CHECK(*wire == want);
}
} // namespace

TEST_CASE("http client: a borrowed body leaves with the buffered head and its framing in one "
          "write") {
  for (bool chunked : {true, false}) {
    fixture f;
    std::string wire;
    sim::legacy::stream::mode_counts w;
    REQUIRE(f.run(borrowed_gather(f, chunked, &wire, &w)));
    // One write for head, "abc", the chunk line, 9000 borrowed bytes and CR LF (it was
    // four before gather writes: the buffered prefix, the line, the bytes, CR LF).
    CHECK_EQ(w.more + w.write + w.flush, 1u);
    CHECK_EQ(f.client_pool.available(), 8u); // the table and the prefix went back
  }
}

namespace {
constexpr auto api_fields = http::prepare_request_fields([] {
  return std::array{http::field{"Host", "api.example"}, http::field{"Accept", "text/plain"}};
});
task<void> prepared(fixture& f, std::string* body, std::string* seen_host) {
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http::prepared_request rq{"GET", "/p", api_fields};
  REQUIRE(c.begin(rq));                              // Host comes from the set
  REQUIRE(c.add_field("Authorization", "Bearer t")); // per request, after it
  REQUIRE(!c.add_field("Content-Length", "1"));      // owned by the client
  REQUIRE(!c.add_field("Host", "other"));            // already in the head
  REQUIRE(co_await c.finish());
  auto h = co_await c.receive(entries);
  REQUIRE(h.has_value());
  *seen_host = std::string((*h)->find("X-Seen-Host"));
  *body = co_await body_of(c);
  s.close();
}
} // namespace

TEST_CASE("http client: a prepared request with per-request fields") {
  fixture f;
  std::string body, host;
  REQUIRE(f.run(prepared(f, &body, &host)));
  CHECK_EQ(body, std::string("GET /p 0 "));
  CHECK_EQ(host, std::string("api.example"));
  // A set prepared for responses, or one without Host and no host given, is refused.
  fixed_buffer_pool<4096, 2> pool;
  sim::world w;
  sim::io_backend be(w);
  auto [x, y] = sim::legacy::make_stream_pair(be);
  http::client_stats st;
  client_t c(x, f.ex, pool, f.ccfg, st);
  constexpr auto resp_set = http::prepare([] { return std::array{http::field{"A", "1"}}; });
  CHECK(!c.begin(http::prepared_request{"GET", "/", resp_set}, "h"));
  constexpr auto no_host =
      http::prepare_request_fields([] { return std::array{http::field{"Accept", "*/*"}}; });
  CHECK(!c.begin(http::prepared_request{"GET", "/", no_host}));
  CHECK(c.begin(http::prepared_request{"GET", "/", no_host}, "h"));
  // Invalid lines are refused before anything is sent.
  client_t d(y, f.ex, pool, f.ccfg, st);
  CHECK(!d.begin("G T", "/", "h"));
  CHECK(!d.begin("GET", "/a b", "h"));
  CHECK(!d.begin("GET", "", "h"));
  CHECK(!d.begin("GET", "/", "h\r\nX: y"));
}

// --- scripted servers -----------------------------------------------------------------

namespace {
struct scripted {
  int status = 0;
  std::string body, trailer, request;
  bool ok = false, reusable = false, receive_failed = false, read_failed = false;
  std::optional<io::error> why; // receive() failed
};
// Sends a request for `method`, then has the "server" end answer `reply` (and close when
// `close` is set), in writes of `piece_size` bytes, and records what the client made of it.
task<void> script(fixture& f, std::string method, std::string reply, bool close, scripted* out,
                  std::size_t piece_size) {
  auto [cs, ss] = sim::legacy::make_stream_pair(f.b);
  client_t c(cs, f.ex, f.client_pool, f.ccfg, f.cstats);
  REQUIRE(c.begin(method, "/", "h"));
  REQUIRE(co_await c.finish());
  auto rq = co_await ss.read(f.conn_pool.try_acquire());
  REQUIRE(rq.status.has_value());
  out->request.assign(reinterpret_cast<const char*>(rq.buffer.bytes().data()), rq.buffer.size());
  for (std::size_t at = 0; at < reply.size(); at += piece_size) {
    lease l = f.conn_pool.try_acquire();
    const auto piece = std::string_view(reply).substr(at, piece_size);
    std::memcpy(l.append(static_cast<std::uint32_t>(piece.size())).data(), piece.data(),
                piece.size());
    (void)co_await io::write_all(ss, std::move(l));
  }
  if (close)
    (void)ss.shutdown_write();
  auto h = co_await c.receive(entries);
  if (!h) {
    out->receive_failed = true;
    out->why = h.error();
    co_return;
  }
  out->status = (*h)->status;
  out->body = co_await body_of(c);
  out->read_failed = out->body == "<error>";
  out->trailer = std::string((*h)->find_trailer("X-Sum"));
  out->reusable = c.reusable();
  out->ok = true;
}
// The reply goes in small pieces unless `piece_size` says otherwise.
scripted run_script(std::string method, std::string reply, bool close = false,
                    std::size_t piece_size = 7) {
  fixture f;
  f.ccfg.read_timeout = seconds(5);
  scripted s;
  VTR_ASSERT(
      f.run(script(f, std::move(method), std::move(reply), close, &s, piece_size), seconds(60)));
  return s;
}
} // namespace

TEST_CASE("http client: a GET goes out as one head with Host and no framing fields") {
  auto s = run_script("GET", "HTTP/1.1 204 No Content\r\n\r\n");
  CHECK_EQ(s.request, std::string("GET / HTTP/1.1\r\nHost: h\r\n\r\n"));
  CHECK_EQ(s.status, 204);
  CHECK(s.reusable);
}

TEST_CASE("http client: response framings (RFC 9112 6.3)") {
  auto len = run_script("GET", "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello");
  CHECK_EQ(len.body, std::string("hello"));
  CHECK(len.reusable);
  auto chunked = run_script("GET", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                                   "3\r\nabc\r\n4;ext=1\r\ndefg\r\n0\r\nX-Sum: 7\r\n\r\n");
  CHECK_EQ(chunked.body, std::string("abcdefg"));
  CHECK_EQ(chunked.trailer, std::string("7"));
  CHECK(chunked.reusable);
  auto until_close = run_script("GET", "HTTP/1.1 200 OK\r\n\r\nall of it", true);
  CHECK_EQ(until_close.body, std::string("all of it"));
  CHECK(!until_close.reusable);
  auto head = run_script("HEAD", "HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\n");
  CHECK_EQ(head.body, std::string());
  CHECK(head.reusable);
  auto nm = run_script("GET", "HTTP/1.1 304 Not Modified\r\nContent-Length: 50\r\n\r\n");
  CHECK_EQ(nm.body, std::string());
  auto interim = run_script(
      "GET", "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nLink: </s>\r\n\r\n"
             "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
  CHECK_EQ(interim.status, 200);
  CHECK_EQ(interim.body, std::string("ok"));
  auto closing =
      run_script("GET", "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 1\r\n\r\nx");
  CHECK(!closing.reusable);
  auto old = run_script("GET", "HTTP/1.0 200 OK\r\nContent-Length: 1\r\n\r\nx");
  CHECK(!old.reusable);
  // 101 is final here: the connection stops being HTTP/1.1 (RFC 9110 15.2.2).
  auto switched = run_script(
      "GET", "HTTP/1.1 101 Switching Protocols\r\nUpgrade: x\r\nConnection: upgrade\r\n\r\n");
  CHECK_EQ(switched.status, 101);
  CHECK(!switched.reusable);
}

TEST_CASE("http client: responses that could be read two ways, or are malformed, are refused") {
  for (const char* bad : {
           "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nTransfer-Encoding: chunked\r\n\r\n",
           "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 4\r\n\r\n",
           "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n",
           "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked, gzip\r\n\r\n",
           "HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n",
           "HTTP/1.1 2000 OK\r\n\r\n",
           "HTTP/2.0 200 OK\r\n\r\n",
           "HTTP/1.1 200 OK\r\n folded: x\r\n\r\n",
           "HTTP/1.1 200 OK\r\nBad Name: x\r\n\r\n",
           "HTTP/1.1 200 OK\r\nX: a\x01b\r\n\r\n",
           "HTTP/1.1 099 Low\r\n\r\n",
       }) {
    auto s = run_script("GET", bad, true);
    CHECK(s.receive_failed);
  }
  auto bad_chunk =
      run_script("GET", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", true);
  CHECK(bad_chunk.read_failed);
}

TEST_CASE("http client: a body cut short is an error; extra bytes end reuse") {
  auto cut = run_script("GET", "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nshort", true);
  CHECK(cut.read_failed);
  auto cut_chunked =
      run_script("GET", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nab", true);
  CHECK(cut_chunked.read_failed);
  auto extra = run_script("GET", "HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nxjunk");
  CHECK_EQ(extra.body, std::string("x"));
  CHECK(!extra.reusable);
  auto eof_head = run_script("GET", "HTTP/1.1 200 OK\r\nContent-Le", true);
  CHECK(eof_head.receive_failed);
}

namespace {
task<void> unanswered(fixture& fx, bool* out) {
  auto [cs, ss] = sim::legacy::make_stream_pair(fx.b);
  client_t c(cs, fx.ex, fx.client_pool, fx.ccfg, fx.cstats);
  REQUIRE(c.begin("GET", "/", "h"));
  REQUIRE(co_await c.finish());
  *out = !(co_await c.receive(entries)).has_value();
  CHECK(c.broken());
  CHECK(!c.reusable());
  (void)ss;
}
} // namespace

TEST_CASE("http client: a server that never answers times out") {
  fixture f;
  f.ccfg.read_timeout = seconds(2);
  bool failed = false;
  REQUIRE(f.run(unanswered(f, &failed), seconds(30)));
  CHECK(failed);
  CHECK_EQ(f.cstats.timeouts, 1u);
}

namespace {
task<void> starved(fixture& fx, bool* finish_ok, bool* broken) {
  auto [cs, ss] = sim::legacy::make_stream_pair(fx.b);
  client_t c(cs, fx.ex, fx.client_pool, fx.ccfg, fx.cstats);
  std::vector<lease> held;
  for (lease l = fx.client_pool.try_acquire(); !l.empty(); l = fx.client_pool.try_acquire())
    held.push_back(std::move(l));
  REQUIRE(c.begin("GET", "/", "h")); // begin takes no buffer
  *finish_ok = co_await c.finish();
  *broken = c.broken();
  (void)ss;
}
// A stream whose every operation fails.
using failing_stream = io::legacy_stream<io::testing::failing_stream>;
using failing_client = http::client<failing_stream, exec::executor>;
task<void> failing(fixture& fx, bool* finish_ok, bool* broken) {
  failing_stream s;
  failing_client c(s, fx.ex, fx.client_pool, fx.ccfg, fx.cstats);
  REQUIRE(c.begin("POST", "/", "h"));
  REQUIRE(co_await c.write("x")); // buffered: no I/O yet
  *finish_ok = co_await c.finish();
  *broken = c.broken();
  CHECK(!c.begin("GET", "/", "h")); // a broken client takes no new request
}
} // namespace

TEST_CASE("http client: no buffer, or a failing stream, fails the request and breaks it") {
  {
    fixture f;
    bool ok = true, broken = false;
    REQUIRE(f.run(starved(f, &ok, &broken)));
    CHECK(!ok);
    CHECK(broken);
  }
  {
    fixture f;
    bool ok = true, broken = false;
    REQUIRE(f.run(failing(f, &ok, &broken)));
    CHECK(!ok);
    CHECK(broken);
    CHECK_EQ(f.client_pool.available(), 8u); // the request buffer came back
  }
}

TEST_CASE("http client: a response head over the limit or the buffer is refused") {
  fixture f;
  f.ccfg.lim.max_head = 64;
  scripted s;
  REQUIRE(f.run(script(f, "GET", "HTTP/1.1 200 OK\r\nX-Long: " + std::string(100, 'a') + "\r\n\r\n",
                       true, &s, 7),
                seconds(60)));
  CHECK(s.receive_failed);
  CHECK(s.why == io::error::message_too_long);
  CHECK_EQ(f.cstats.bad_responses, 1u);
  std::string fields; // 1,200 bytes, and over the limit with an entry for each
  for (int i = 0; i < 300; ++i)
    fields += "a:\r\n";
  s = run_script("GET", "HTTP/1.1 200 OK\r\n" + fields + "\r\n", true, 500);
  CHECK(s.why == io::error::message_too_long);
  s = run_script("GET", "HTTP/1.1 2x0 OK\r\n\r\n", true);
  CHECK(s.why == io::error::io_failure);
}

TEST_CASE("http client: interim heads, however many, leave nothing in the arena") {
  const std::string hint =
      "HTTP/1.1 103 Early Hints\r\nLink: " + std::string(400, 'l') + "\r\n\r\n";
  std::string reply;
  while (reply.size() < 4 * sizeof(entries.bytes))
    reply += hint;
  const auto s =
      run_script("GET", reply + "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok", false, 4000);
  CHECK_EQ(s.status, 200);
  CHECK_EQ(s.body, std::string("ok"));
}

// Phase 7 review findings (2026-12-09), each case failing before its fix.
namespace {

// Answers "METHOD target length" (no body echo: bodies here are larger than a response).
struct sizer {
  void operator()(const http::request& rq, http::response& rs) {
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.target());
    rs.write(" ");
    rs.write_number(rq.body.size());
  }
};

// /over declares 3 and writes more; /cut writes, flushes and gives up (aborts); others "fine".
struct streamer {
  template <class Body, class Out>
  task<void> stream(const http::request_head& h, Body& body, Out& out) {
    for (;;) {
      auto p = co_await body.read();
      if (!p || p->empty())
        break;
    }
    if (h.target == "/over") {
      out.content_length = 3;
      over_refused = !co_await out.write("abcHTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nevil");
      co_return;
    }
    if (h.target == "/cut") {
      (void)co_await out.write("partial");
      (void)co_await out.flush();
      out.abort(); // the source failed midway
      co_return;
    }
    (void)co_await out.write("fine");
  }
  bool over_refused = false;
};

// Takes the framing fields the connection writes itself.
struct adder {
  void operator()(const http::request&, http::response& rs) {
    te = rs.add_field("Transfer-Encoding", "chunked");
    cl = rs.add_field("Content-Length", "1");
    conn = rs.add_field("Connection", "keep-alive");
    other = rs.add_field("X-Other", "1");
    rs.write("ok");
  }
  bool te = true, cl = true, conn = true, other = false;
};

task<void> tail_short(basic_fixture<sizer>& f, bool* finish_ok, std::string* got) {
  auto s = f.serve();
  http::client<sim::legacy::stream, exec::executor> c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  REQUIRE(c.begin("POST", "/t", "h"));
  REQUIRE(co_await c.flush()); // the head goes alone: the body is chunked
  // The next buffer has 18 bytes of headroom, 4078 of room with 2 kept for the chunk's
  // CR LF: 4074 bytes leave 4 of tailroom, short of the 5 the last chunk needs.
  static const std::string body(4074, 'b');
  REQUIRE(co_await c.write(body));
  *finish_ok = co_await c.finish();
  if (*finish_ok) {
    auto h = co_await c.receive(entries);
    if (h)
      *got = co_await body_of(c);
  }
  s.close();
}

// Bytes beyond a declared Content-Length would reach the server as a second request.
task<void> over_declared(basic_fixture<sizer>& f, bool* write_ok, bool* broken) {
  auto s = f.serve();
  http::client<sim::legacy::stream, exec::executor> c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  REQUIRE(c.begin("POST", "/a", "h"));
  REQUIRE(c.set_content_length(3));
  *write_ok = co_await c.write("abcGET /smuggled HTTP/1.1\r\nHost: h\r\n\r\n");
  *broken = c.broken();
  (void)co_await c.finish();
  (void)co_await io::pause_until(f.ex, f.ex.now() + seconds(5), io::cancel_token{});
  s.close();
}

task<void> long_head(basic_fixture<sizer>& f, bool* short_ok, bool* long_ok, bool* field_ok,
                     bool* sent) {
  auto s = f.serve();
  http::client<sim::legacy::stream, exec::executor> c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  static const std::string fits = "/" + std::string(600, 'q');
  static const std::string too_long = "/" + std::string(1100, 'q');
  *long_ok = c.begin("GET", too_long, "h"); // refused: nothing started
  *short_ok = c.begin("GET", fits, "h");    // a 600-byte target fits the default 1024
  *field_ok = c.add_field("X-Big", std::string_view(too_long).substr(0, 500));
  *sent = co_await c.finish();
  auto h = co_await c.receive(entries);
  if (h)
    (void)co_await body_of(c);
  s.close();
}

task<void> over_response(basic_fixture<streamer>& f, std::string* first, bool* reusable) {
  auto s = f.serve();
  http::client<sim::legacy::stream, exec::executor> c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  REQUIRE(c.begin("GET", "/over", "h"));
  REQUIRE(co_await c.finish());
  auto h = co_await c.receive(entries);
  if (h)
    *first = co_await body_of(c);
  *reusable = c.reusable();
  s.close();
}

task<void> cut(basic_fixture<streamer>& f, std::string* body) {
  auto s = f.serve();
  http::client<sim::legacy::stream, exec::executor> c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  REQUIRE(c.begin("GET", "/cut", "h"));
  REQUIRE(co_await c.finish());
  auto h = co_await c.receive(entries);
  REQUIRE(h.has_value());
  *body = co_await body_of(c);
  s.close();
}

struct dripper {
  // Owns the server end: it outlives the client's task.
  static task<void> run(fixture& f, sim::legacy::stream ss, std::string_view reply) {
    for (char ch : reply) {
      co_await io::pause_until(f.ex, f.ex.now() + seconds(20), f.stop.token());
      if (f.stop.token().requested())
        co_return;
      lease l = f.conn_pool.try_acquire();
      l.append(1)[0] = std::byte(ch);
      if (!(co_await io::write_all(ss, std::move(l))).status)
        co_return;
    }
  }
};

// A server sending a byte every 20 s keeps within a 30 s read_timeout.
task<void> drip(fixture& f, bool head, bool* failed, instant* at) {
  auto [cs, ss] = sim::legacy::make_stream_pair(f.b);
  client_t c(cs, f.ex, f.client_pool, f.ccfg, f.cstats);
  REQUIRE(c.begin("GET", "/", "h"));
  REQUIRE(co_await c.finish());
  (void)co_await ss.read(f.conn_pool.try_acquire());
  static const std::string slow = "HTTP/1.1 200 OK\r\nX-Slow: " + std::string(100, 'a');
  static const std::string fast = "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n";
  if (!head) {
    lease l = f.conn_pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(fast.size())).data(), fast.data(), fast.size());
    (void)co_await io::write_all(ss, std::move(l));
  }
  f.ex.spawn(
      dripper::run(f, std::move(ss), head ? std::string_view(slow) : std::string_view(fast)));
  auto h = co_await c.receive(entries);
  if (h && !head)
    *failed = co_await body_of(c) == "<error>";
  else
    *failed = !h;
  *at = f.ex.now();
  cs.close();
}

task<void> raw_get(basic_fixture<adder>& f, std::string* seen) {
  auto s = f.serve();
  lease l = f.conn_pool.try_acquire();
  const std::string_view rq = "GET / HTTP/1.1\r\nHost: h\r\n\r\n";
  std::memcpy(l.append(static_cast<std::uint32_t>(rq.size())).data(), rq.data(), rq.size());
  (void)co_await io::write_all(s, std::move(l));
  io::cancel_source src;
  exec::executor::deadline dl(f.ex, src, f.ex.now() + seconds(2));
  auto r = co_await s.read(f.conn_pool.try_acquire(), src.token());
  if (r.status)
    seen->assign(reinterpret_cast<const char*>(r.buffer.bytes().data()), r.buffer.size());
  s.close();
}

} // namespace

TEST_CASE("http client: a chunked body leaving no room for the last chunk still finishes") {
  basic_fixture<sizer> f;
  f.scfg.limits.max_body = 1 << 20;
  bool ok = false;
  std::string got;
  REQUIRE(f.run(tail_short(f, &ok, &got)));
  CHECK(ok);
  CHECK_EQ(got, std::string("POST /t 4074"));
}

TEST_CASE("http client: bytes beyond a declared length are refused before any is sent") {
  basic_fixture<sizer> f;
  bool write_ok = true, broken = false;
  REQUIRE(f.run(over_declared(f, &write_ok, &broken)));
  CHECK(!write_ok);
  CHECK(broken);
  CHECK_EQ(f.sstats.requests, 0u); // not even the head went out: no request, no smuggling
}

TEST_CASE("http client: a head over max_request_head is refused when built, not sent") {
  basic_fixture<sizer> f;
  bool short_ok = false, long_ok = true, field_ok = true, sent = false;
  REQUIRE(f.run(long_head(f, &short_ok, &long_ok, &field_ok, &sent)));
  CHECK(!long_ok);
  CHECK(short_ok);
  CHECK(!field_ok); // 600 + 500 would exceed 1024
  CHECK(sent);
  CHECK_EQ(f.sstats.requests, 1u);
}

TEST_CASE("http client: head_timeout and body_timeout bound a dripping server") {
  for (bool head : {true, false}) {
    fixture f;
    f.ccfg.read_timeout = seconds(30);
    f.ccfg.head_timeout = seconds(60);
    f.ccfg.body_timeout = seconds(90);
    bool failed = false;
    instant at{};
    const instant t0 = f.ex.now();
    REQUIRE(f.run(drip(f, head, &failed, &at), seconds(3600)));
    CHECK(failed);
    CHECK(at - t0 <= seconds(head ? 61 : 91));
    CHECK(at - t0 >= seconds(head ? 59 : 89));
  }
}

TEST_CASE("http server: a streamed body over its declared length is refused, not sent") {
  basic_fixture<streamer> f;
  std::string first;
  bool reusable = true;
  REQUIRE(f.run(over_response(f, &first, &reusable)));
  CHECK(f.h.over_refused);
  // The write was refused whole, so nothing went out: the connection closed unanswered.
  CHECK(first.empty());
  CHECK(!reusable);
  CHECK_EQ(f.cstats.responses, 0u);
}

TEST_CASE("http server: an aborted chunked response is seen cut short") {
  basic_fixture<streamer> f;
  std::string body;
  REQUIRE(f.run(cut(f, &body)));
  CHECK_EQ(body, std::string("<error>"));
}

TEST_CASE("http response parser: a status line ending right after the code") {
  http::limits lim;
  for (std::string_view line : {"HTTP/1.1 204\r\n\r\n", "HTTP/1.1 204 \r\n\r\n"}) {
    http::response_parser p;
    http::response_head h;
    // Exactly the line's bytes, so a read past it is outside the buffer (ASan).
    std::vector<char> exact(line.begin(), line.end());
    REQUIRE(p.feed({exact.data(), exact.size()}, lim, false, h, entries) ==
            http::head_state::complete);
    CHECK_EQ(h.status, 204);
    CHECK(h.reason.empty());
  }
  http::response_parser p;
  http::response_head h;
  CHECK(p.feed("HTTP/1.1 204x\r\n\r\n", lim, false, h, entries) == http::head_state::failed);
}

// RFC 9112 5.2 (rfc9112.md row 36): a user agent replaces each obs-fold with SP before it
// interprets the value; the const feed (for a caller that cannot rewrite) still refuses.
TEST_CASE("http response parser: a user agent unfolds obs-fold before interpreting a value") {
  http::limits lim;
  const std::string_view text = "HTTP/1.1 200 OK\r\nX-Long: a\r\n  b\r\n\tc\r\nContent-Length:\r\n"
                                " 2\r\nX-After: z\r\n\r\n";
  std::vector<char> buf(text.begin(), text.end());
  http::response_parser p;
  http::response_head h;
  REQUIRE(p.feed_unfolding({buf.data(), buf.size()}, lim, false, h, entries) ==
          http::head_state::complete);
  CHECK_EQ(h.field_count, 3u);
  CHECK_EQ(h.find("X-Long"), std::string_view("a    b  \tc"));
  CHECK_EQ(h.content_length, 2u);
  CHECK(h.body == http::response_framing::length);
  CHECK_EQ(h.find("X-After"), std::string_view("z"));
  CHECK_EQ(p.head_size(), text.size());
  // Whitespace before the first field is not a fold (RFC 9112 2.2): refused.
  std::string_view first = "HTTP/1.1 200 OK\r\n X: a\r\n\r\n";
  std::vector<char> buf2(first.begin(), first.end());
  http::response_parser p2;
  CHECK(p2.feed_unfolding({buf2.data(), buf2.size()}, lim, false, h, entries) ==
        http::head_state::failed);
  http::response_parser p3;
  CHECK(p3.feed(text, lim, false, h, entries) == http::head_state::failed);
}

TEST_CASE("http client: a folded field in a response is unfolded, not refused") {
  auto s = run_script("GET", "HTTP/1.1 200 OK\r\nContent-Length:\r\n 2\r\n\r\nok");
  CHECK(!s.receive_failed);
  CHECK_EQ(s.body, std::string("ok"));
}

TEST_CASE("http client: a response read ahead to the buffer's end still has room for its field "
          "entries") {
  std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: 3800\r\n";
  for (int i = 0; i < 30; ++i)
    reply += "X-F" + std::to_string(i) + ": v\r\n";
  auto s = run_script("GET", reply + "\r\n" + std::string(3800, 'b'), false, 16384); // one write
  CHECK(!s.receive_failed);
  CHECK_EQ(s.status, 200);
  CHECK_EQ(s.body, std::string(3800, 'b'));
}

TEST_CASE("http client: a folded trailer field in a response is unfolded, not refused (RFC 9112 "
          "5.2)") {
  // Review P9A-6: the head was unfolded, a chunked response's trailer section was refused.
  auto s = run_script("GET", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                             "2\r\nok\r\n0\r\nX-T: a\r\n b\r\n\r\n");
  CHECK(!s.receive_failed);
  CHECK(!s.read_failed);
  CHECK(s.ok);
  CHECK_EQ(s.body, std::string("ok"));
}

TEST_CASE("http response parser: unfolding trailers joins a continuation to its field and "
          "still refuses a fold before the first field") {
  http::limits lim;
  http::response_head h;
  http::parse_error err;
  std::string folded = "X-T: a\r\n b\r\nY: c\r\n\r\n";
  REQUIRE(http::parse_response_trailers_unfolding(folded, lim, h, entries, err));
  REQUIRE(h.trailer_count == 2u);
  CHECK(h.trailers()[0].name == "X-T");
  CHECK(h.trailers()[0].value == "a   b");
  CHECK(h.trailers()[1].value == "c");
  std::string leading = " X: a\r\n\r\n";
  http::response_head h2;
  CHECK(!http::parse_response_trailers_unfolding(leading, lim, h2, entries, err));
}

TEST_CASE("http response parser: a status above 599 is read as a 5xx (RFC 9110 15)") {
  // Phase 7 review: 600 to 999 were taken as is, so a caller testing "< 600" or a class
  // switch saw a code no class covers.
  http::limits lim;
  for (std::string_view line : {"HTTP/1.1 600 X\r\n\r\n", "HTTP/1.1 999 X\r\n\r\n"}) {
    http::response_parser p;
    http::response_head h;
    REQUIRE(p.feed(line, lim, false, h, entries) == http::head_state::complete);
    CHECK_EQ(h.status, 500);
  }
  http::response_parser p;
  http::response_head h;
  REQUIRE(p.feed("HTTP/1.1 599 X\r\n\r\n", lim, false, h, entries) == http::head_state::complete);
  CHECK_EQ(h.status, 599);
}

TEST_CASE("http server: add_field refuses the fields the connection writes (no splitting)") {
  basic_fixture<adder> f;
  std::string seen;
  REQUIRE(f.run(raw_get(f, &seen)));
  CHECK(!f.h.te);
  CHECK(!f.h.cl);
  CHECK(!f.h.conn);
  CHECK(f.h.other);
  CHECK(seen.find("Transfer-Encoding") == std::string::npos);
  CHECK(seen.find("X-Other: 1") != std::string::npos);
}

// --- configurations that are not valid -----------------------------------------------------

TEST_CASE("http client_config: valid refuses empty limits, timeouts that are not positive and "
          "no room for a request head") {
  CHECK(http::client_config{}.valid());
  const auto with = [](auto set) {
    http::client_config c;
    set(c);
    return c.valid();
  };
  CHECK(!with([](auto& c) { c.lim.max_head = 0; }));
  CHECK(!with([](auto& c) { c.write_timeout = duration{}; }));
  CHECK(!with([](auto& c) { c.read_timeout = seconds(-1); }));
  CHECK(!with([](auto& c) { c.head_timeout = duration{}; }));
  CHECK(!with([](auto& c) { c.body_timeout = duration{}; }));
  CHECK(!with([](auto& c) { c.max_request_head = 38; }));
  CHECK(with([](auto& c) { c.max_request_head = 39; }));
}

TEST_CASE("http client: with an invalid config begin refuses every request and nothing is sent") {
  fixture f;
  f.ccfg.read_timeout = duration{};
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  CHECK(!c.begin("GET", "/", "example.com"));
  CHECK(c.reusable()); // nothing started
  CHECK_EQ(f.cstats.requests, 0u);
  f.ccfg.read_timeout = seconds(5);
  CHECK(c.begin("GET", "/", "example.com"));
}

TEST_CASE("http server_config: valid refuses empty limits, timeouts that are not positive, no "
          "requests and a server name that would inject a field") {
  CHECK(http::server_config{}.valid());
  const auto with = [](auto set) {
    http::server_config c;
    set(c);
    return c.valid();
  };
  CHECK(!with([](auto& c) { c.limits.max_head = 0; }));
  CHECK(!with([](auto& c) { c.idle_timeout = duration{}; }));
  CHECK(!with([](auto& c) { c.head_timeout = duration{}; }));
  CHECK(!with([](auto& c) { c.body_timeout = duration{}; }));
  CHECK(!with([](auto& c) { c.write_timeout = duration{}; }));
  CHECK(!with([](auto& c) { c.linger = seconds(-1); }));
  CHECK(!with([](auto& c) { c.max_requests_per_connection = 0; }));
  CHECK(!with([](auto& c) { c.server_name = "vtr\r\nSet-Cookie: x=1"; }));
  CHECK(!with([](auto& c) { c.accept_backoff = duration{}; }));
  CHECK(!with([](auto& c) { c.reject_timeout = duration{}; }));
  CHECK(with([](auto& c) { c.server_name = ""; })); // no Server field
  CHECK(with([](auto& c) { c.linger = duration{}; }));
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
  co_await http::serve(listener, f.ex, f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats, 4,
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

TEST_CASE("http server: with an invalid config serve accepts nothing and a connection is closed "
          "at once, unanswered") {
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
    f.scfg.server_name = "a\nb";
    auto s = f.serve();
    std::size_t got = 99;
    REQUIRE(f.run(read_to_end(s, &got)));
    CHECK_EQ(got, 0u);
    CHECK_EQ(f.sstats.invalid_config, 1u);
    CHECK_EQ(f.sstats.requests, 0u);
  }
}
