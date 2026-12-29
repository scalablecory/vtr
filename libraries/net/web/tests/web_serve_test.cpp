// Coroutine handlers served by http's connection (its awaited kind) over simulated
// streams with a virtual clock: the connection's frames do not hold the handler's, a
// throw is a 500 before the head, a server stop reaches what a handler awaits, a peer that
// drops while a handler waits leaves nothing behind, and a handler fetches from an
// upstream server through the http client its application state holds. Each frame's
// size: web_frames (tests/frames.json). The run loop and exchanges are mirrored in
// libraries/net/http/tests/http_fixture.hpp: change both.
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vtr/allocators/pool.hpp>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/client.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/router.hpp>

#include "text_body.hpp"

namespace web = vtr::web;
namespace http = vtr::http;
using namespace vtr::time;
using std::string_view_literals::operator""sv;

namespace {

using stream_t = vtr::sim::legacy::stream;
using client_t = http::client<stream_t, vtr::exec::executor>;
// The request arenas' memory: every allocation a block of its own, counted.
using arenas_t = vtr::alloc::testing::test_memory;

// Records every frame it hands out, by size: an allocator of coro's family.
struct sized_frames {
  std::size_t allocations = 0, frees = 0, bytes = 0, largest = 0;
  void* allocate(std::size_t size, std::size_t align) noexcept {
    ++allocations;
    bytes += size;
    largest = std::max(largest, size);
    return vtr::alloc::default_pool::allocate(size, align);
  }
  void deallocate(void* frame, std::size_t size, std::size_t align) noexcept {
    ++frees;
    vtr::alloc::default_pool::deallocate(frame, size, align);
  }
};

// The application state the handlers see: the executor's timers and the upstream client.
struct app {
  vtr::exec::executor* ex = nullptr;
  client_t* upstream = nullptr;
  unsigned runs = 0, destroyed = 0;
  bool canceled = false;
  const vtr::alloc::testing::test_memory* memory = nullptr; // the arenas'
  std::size_t arena_used = 0; // the bytes out of `memory`, seen from inside the last handler
};

struct witness {
  app& owner;
  explicit witness(app& state) noexcept : owner(state) {}
  witness(const witness&) = delete;
  ~witness() { ++owner.destroyed; }
};

[[gnu::noinline]] void fill(char* at, std::size_t n) { std::memset(at, 'b', n); }
[[gnu::noinline]] bool whole(const char* at, std::size_t n) {
  for (std::size_t i = 0; i < n; ++i)
    if (at[i] != 'b')
      return false;
  return true;
}

web::handler_task<std::string_view> small(app& a, web::arena& arena) {
  (void)arena;
  witness w(a);
  ++a.runs;
  a.arena_used = a.memory->live_bytes;
  (void)co_await a.ex->sleep_for(milliseconds(10));
  co_return "small\n";
}

// Holds 4 KB across its suspension.
web::handler_task<std::string_view> big(app& a, web::arena& arena) {
  (void)arena;
  char buffer[4096];
  fill(buffer, sizeof buffer);
  ++a.runs;
  a.arena_used = a.memory->live_bytes;
  (void)co_await a.ex->sleep_for(milliseconds(10));
  co_return whole(buffer, sizeof buffer) ? "big\n" : "torn\n";
}

web::handler_task<web::status> fails(app& a, web::arena& arena) {
  (void)arena;
  ++a.runs;
  (void)co_await a.ex->sleep_for(milliseconds(10));
  throw std::runtime_error("handler failed");
}

// Sleeps a minute unless the server stops first.
web::handler_task<std::string_view> waits(app& a, web::arena& arena, vtr::io::cancel_token stop) {
  (void)arena;
  witness w(a);
  ++a.runs;
  const auto slept = co_await a.ex->sleep_for(seconds(60), stop);
  a.canceled = !slept.has_value();
  co_return slept ? "slept\n" : "stopped\n";
}

// GET <path> from the upstream through the application's client: its body, copied into
// the arena, or 502 when the upstream fails or answers other than 200.
web::handler_task<web::result<std::string_view, web::status_of<502>>>
fetch(app& a, web::arena& arena, std::string_view path) {
  ++a.runs;
  client_t& c = *a.upstream;
  if (!c.begin("GET", path.starts_with('b') ? "/broken" : "/time", "time.test") ||
      !co_await c.finish())
    co_return web::status_of<502>{};
  const auto head = co_await c.receive(arena);
  if (!head.has_value() || (*head)->status != 200)
    co_return web::status_of<502>{};
  std::string text;
  for (;;) {
    const auto piece = co_await c.read();
    if (!piece.has_value())
      co_return web::status_of<502>{};
    if (piece->empty())
      break;
    text.append(reinterpret_cast<const char*>(piece->data()), piece->size());
  }
  char* out = static_cast<char*>(arena.allocate(text.size(), 1));
  if (out == nullptr)
    co_return web::status_of<502>{};
  std::memcpy(out, text.data(), text.size());
  co_return std::string_view(out, text.size());
}

std::string_view plain() { return "plain\n"; }

// Sleeps a minute unless the server or peer stops first, with or without reading the body.
web::handler_task<std::string_view> waits_body(app& a, web::arena& arena, web::body_bytes body,
                                               vtr::io::cancel_token stop) {
  (void)arena;
  (void)body;
  witness w(a);
  ++a.runs;
  const auto slept = co_await a.ex->sleep_for(seconds(60), stop);
  a.canceled = !slept.has_value();
  co_return slept ? "slept\n" : "stopped\n";
}

web::handler_task<std::string_view>
reads_then_waits(app& a, web::arena& arena, web::body_reader& body, vtr::io::cancel_token stop) {
  (void)arena;
  witness w(a);
  ++a.runs;
  for (;;) {
    const auto piece = co_await body.read();
    if (!piece || piece->empty())
      break;
  }
  const auto slept = co_await a.ex->sleep_for(seconds(60), stop);
  a.canceled = !slept.has_value();
  co_return slept ? "slept\n" : "stopped\n";
}

web::handler_task<std::string_view>
unread_then_waits(app& a, web::arena& arena, web::body_reader& body, vtr::io::cancel_token stop) {
  (void)arena;
  (void)body;
  witness w(a);
  ++a.runs;
  const auto slept = co_await a.ex->sleep_for(seconds(60), stop);
  a.canceled = !slept.has_value();
  co_return slept ? "slept\n" : "stopped\n";
}

struct small_api : web::routes<web::get<"/r", small>> {};
struct big_api : web::routes<web::get<"/r", big>> {};
struct api
    : web::routes<web::get<"/small", small>, web::get<"/fails", fails>, web::get<"/waits", waits>,
                  web::get<"/fetch/{what}", fetch>, web::get<"/plain", plain>> {};
struct body_api
    : web::routes<web::post<"/body/waits", waits_body>, web::post<"/body/read", reads_then_waits>,
                  web::post<"/body/unread", unread_then_waits>, web::get<"/plain", plain>> {};

// The upstream: /time answers the time, anything else 500.
struct upstream_handler {
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/time") {
      (void)rs.write("12:00:00\n");
      return;
    }
    rs.status = 500;
  }
};

// One simulated world with an executor, the server's pools, config and arenas.
struct fixture {
  fixture()
      : backend(world), clock(world), ex(clock_ref(clock)), arenas(std::make_unique<arenas_t>()) {
    state.ex = &ex;
    state.memory = arenas.get();
  }
  ~fixture() {
    stop.request_cancel();
    run_until([this] { return ex.stats().live_tasks == 0; }, seconds(60));
  }
  bool run(vtr::task<void> t, duration limit = seconds(600)) {
    struct hook_t : vtr::detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](vtr::detached_hook* hk) noexcept { static_cast<hook_t*>(hk)->done = true; };
    vtr::start_detached(std::move(t), &hook);
    return run_until([&] { return hook.done; }, limit);
  }
  template <class Done>
  bool run_until(Done&& done, duration limit) {
    const instant end = world.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= world.poll();
      if (progress)
        continue;
      const instant d = std::min(ex.next_timer(), world.next_event());
      if (d == instant::max() || d > end)
        return false;
      world.wait(d);
    }
    return true;
  }

  vtr::sim::world world;
  vtr::sim::io_backend backend;
  vtr::sim::virtual_clock clock;
  vtr::exec::executor ex;
  vtr::fixed_buffer_pool<16384, 8> conn_pool;
  vtr::fixed_buffer_pool<4096, 8> resp_pool;
  vtr::fixed_buffer_pool<4096, 32> client_pool;
  std::unique_ptr<arenas_t> arenas;
  http::server_config cfg;
  http::server_stats stats;
  vtr::io::cancel_source stop;
  app state;
};

// Serves one connection as serve_connection does, its frame and the connection's from
// `frames`: under Clang the connection's coroutines are elided into this frame.
template <class Router>
vtr::task<void> serve_counted(std::allocator_arg_t, sized_frames& frames, stream_t s, fixture& f,
                              Router& r) {
  http::connection<stream_t, vtr::exec::executor, Router, sized_frames> c(
      s, f.ex, f.conn_pool, f.resp_pool, r, f.cfg, f.stats, frames, *f.arenas);
  co_await c.run(f.stop.token());
}

// Reads until EOF (or the deadline).
vtr::task<void> read_all(fixture& f, stream_t& s, std::string* out, duration limit = seconds(120)) {
  vtr::io::cancel_source src;
  vtr::exec::executor::deadline dl(f.ex, src, f.ex.now() + limit);
  for (;;) {
    auto c = co_await s.read(f.client_pool.try_acquire(), src.token());
    if (!c.status || *c.status == 0)
      co_return;
    out->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
}

// Sends `text` to a connection serving `r` (its frames from `frames` when given),
// half-closes unless `keep_open` (an awaited handler's peer watch takes the half-close
// for a drop), and collects the reply until EOF.
template <class Router>
vtr::task<void> exchange(fixture& f, Router& r, std::string text, std::string* reply,
                         sized_frames* frames = nullptr, bool keep_open = false) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  if (frames != nullptr)
    f.ex.spawn(serve_counted(std::allocator_arg, *frames, std::move(server), f, r));
  else
    f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, r, f.cfg,
                                      f.stats, f.stop.token(), vtr::default_frames, *f.arenas));
  vtr::lease buffer = f.client_pool.try_acquire();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await vtr::io::write_all(client, std::move(buffer));
  if (!keep_open)
    (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}

// Sends one request, then resets the stream `after` later, while the handler waits.
template <class Router>
vtr::task<void> drop_after(fixture& f, Router& r, std::string text, duration after) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, r, f.cfg,
                                    f.stats, f.stop.token(), vtr::default_frames, *f.arenas));
  vtr::lease buffer = f.client_pool.try_acquire();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await vtr::io::write_all(client, std::move(buffer));
  (void)co_await f.ex.sleep_for(after);
  client.abort();
}

// Sends `first`, then `second` `after` later (while the first's handler waits), reads
// until both are answered, then half-closes and reads to EOF.
template <class Router>
vtr::task<void> send_later(fixture& f, Router& r, std::string_view first, std::string_view second,
                           duration after, std::string* reply) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, r, f.cfg,
                                    f.stats, f.stop.token(), vtr::default_frames, *f.arenas));
  for (const std::string_view text : {first, second}) {
    vtr::lease buffer = f.client_pool.try_acquire();
    std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
    (void)co_await vtr::io::write_all(client, std::move(buffer));
    (void)co_await f.ex.sleep_for(after);
  }
  while (reply->find("plain\n") == std::string::npos) { // the second's answer
    auto c = co_await client.read(f.client_pool.try_acquire(), {});
    if (!c.status || *c.status == 0)
      co_return;
    reply->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
  (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}

// Sends `first`, then `rest` `after` later, half-closes, and reads to EOF.
template <class Router>
vtr::task<void> send_tail(fixture& f, Router& r, std::string_view first, std::string_view rest,
                          duration after, std::string* reply) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, r, f.cfg,
                                    f.stats, f.stop.token(), vtr::default_frames, *f.arenas));
  bool first_part = true;
  for (const std::string_view text : {first, rest}) {
    vtr::lease buffer = f.client_pool.try_acquire();
    std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
    (void)co_await vtr::io::write_all(client, std::move(buffer));
    if (first_part)
      (void)co_await f.ex.sleep_for(after);
    first_part = false;
  }
  (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}

// Sends `head`, then `more` `after` later, then aborts the client `after` again.
template <class Router>
vtr::task<void> send_then_drop(fixture& f, Router& r, std::string_view head, std::string_view more,
                               duration after) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, r, f.cfg,
                                    f.stats, f.stop.token(), vtr::default_frames, *f.arenas));
  for (const std::string_view text : {head, more}) {
    vtr::lease buffer = f.client_pool.try_acquire();
    std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
    (void)co_await vtr::io::write_all(client, std::move(buffer));
    (void)co_await f.ex.sleep_for(after);
  }
  client.abort();
}

constexpr std::string_view get_r = "GET /r HTTP/1.1\r\nHost: a\r\n\r\n";

} // namespace

TEST_CASE("web: a coroutine handler's frame is in the arena, not in the connection's frames") {
  // Two routers, one whose handler holds 4 KB across its wait and one whose handler holds
  // nothing: the connection takes the same frames for each, of the same sizes, on either
  // compiler, and the 4 KB is in the request's arena.
  struct measured {
    sized_frames frames;
    std::size_t arena_used = 0;
    std::string reply;
  };
  auto serve = [](auto& router, fixture& f) {
    measured m;
    VTR_ASSERT(f.run(exchange(f, router, std::string(get_r), &m.reply, &m.frames)));
    m.arena_used = f.state.arena_used;
    return m;
  };
  fixture fs, fb;
  web::router<small_api, app> rs(fs.state);
  web::router<big_api, app> rb(fb.state);
  const measured s = serve(rs, fs), b = serve(rb, fb);
  std::printf("connection frames: %zu (%zu B, largest %zu B) with either handler; arena %zu B "
              "with the small one, %zu B with the 4 KB one\n",
              s.frames.allocations, s.frames.bytes, s.frames.largest, s.arena_used, b.arena_used);
  CHECK(s.reply.ends_with("\r\n\r\nsmall\n"));
  CHECK(b.reply.ends_with("\r\n\r\nbig\n"));
  CHECK(s.frames.allocations > 0);
  CHECK_EQ(s.frames.allocations, b.frames.allocations);
  CHECK_EQ(s.frames.bytes, b.frames.bytes);
  CHECK_EQ(s.frames.largest, b.frames.largest);
  CHECK_EQ(b.frames.frees, b.frames.allocations);
  // The 4 KB, less the few words only the small handler's frame holds (its witness).
  CHECK(b.arena_used >= s.arena_used + 4096 - 64);
  CHECK_EQ(fb.arenas->live, 0u);
}

TEST_CASE("web: a served coroutine handler's throw is a 500 before the head, its route recorded") {
  fixture f;
  web::router<api, app> r(f.state);
  std::string reply;
  REQUIRE(f.run(exchange(f, r,
                         "GET /fails HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /plain HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK(reply.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  CHECK(reply.ends_with("\r\n\r\nplain\n")); // the connection is kept
  CHECK_EQ(f.stats.handler_failures, 1u);
  CHECK_EQ(r.stats().failures, 1u);
  CHECK_EQ(r.last_failure().path, "/fails"sv);
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a server stop reaches what a coroutine handler awaits through its stop token") {
  fixture f;
  web::router<api, app> r(f.state);
  std::string reply;
  f.ex.spawn(exchange(f, r, "GET /waits HTTP/1.1\r\nHost: a\r\n\r\n", &reply, nullptr, true));
  REQUIRE(f.run_until([&] { return f.state.runs == 1; }, seconds(1)));
  CHECK(!f.state.canceled);
  const instant stopped_at = f.world.now();
  f.stop.request_cancel();
  REQUIRE(f.run_until([&] { return f.state.destroyed == 1; }, seconds(5)));
  CHECK(f.state.canceled);
  CHECK(f.world.now() - stopped_at < seconds(1)); // not the minute it would have slept
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(5)));
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a peer that drops while a coroutine handler waits leaves nothing behind") {
  fixture f;
  web::router<api, app> r(f.state);
  f.ex.spawn(drop_after(f, r, "GET /small HTTP/1.1\r\nHost: a\r\n\r\n", milliseconds(2)));
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(30)));
  CHECK_EQ(f.state.runs, 1u);
  CHECK_EQ(f.state.destroyed, 1u); // the handler finished; its frame ended with the request
  CHECK_EQ(f.arenas->live, 0u);
  CHECK_EQ(f.arenas->gives, f.arenas->takes - f.arenas->refused);
}

// A peer that sends a request to a slow coroutine route and drops would otherwise leave the
// handler running to its own end (here the minute it sleeps), holding the connection's
// slot, its arena and its response buffer: a client could hold max_connections handlers
// for as long as the slowest route takes, at the cost of one request each.
TEST_CASE("web: a peer that drops while a coroutine handler waits stops what the handler awaits") {
  fixture f;
  web::router<api, app> r(f.state);
  f.ex.spawn(drop_after(f, r, "GET /waits HTTP/1.1\r\nHost: a\r\n\r\n", milliseconds(2)));
  REQUIRE(f.run_until([&] { return f.state.runs == 1; }, seconds(1)));
  const instant dropped_by = f.world.now() + milliseconds(2);
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.state.canceled);
  CHECK(f.world.now() - dropped_by < seconds(1));
  CHECK_EQ(f.arenas->live, 0u);
}

// A client that half-closes after its request is taken for gone, as a reset is: what the
// handler awaits stops, and the answer it gives then still goes out.
TEST_CASE(
    "web: a peer that half-closes while a coroutine handler waits stops it, and is answered") {
  fixture f;
  web::router<api, app> r(f.state);
  std::string reply;
  const instant start = f.world.now();
  REQUIRE(f.run(exchange(f, r, "GET /waits HTTP/1.1\r\nHost: a\r\n\r\n", &reply), seconds(5)));
  CHECK(f.state.canceled);
  CHECK(f.world.now() - start < seconds(1));
  CHECK(reply.ends_with("\r\n\r\nstopped\n"));
  CHECK_EQ(f.arenas->live, 0u);
}

// A request pipelined behind one whose handler waits is read by the peer watch (not a drop)
// and served after it.
TEST_CASE("web: a request pipelined while a coroutine handler waits is answered after it") {
  fixture f;
  web::router<api, app> r(f.state);
  std::string reply;
  REQUIRE(f.run(send_later(f, r, "GET /small HTTP/1.1\r\nHost: a\r\n\r\n",
                           "GET /plain HTTP/1.1\r\nHost: a\r\n\r\n", milliseconds(2), &reply),
                seconds(5)));
  CHECK(!f.state.canceled);
  const auto small_at = reply.find("\r\n\r\nsmall\n"), plain_at = reply.find("\r\n\r\nplain\n");
  CHECK(small_at != std::string::npos);
  CHECK(plain_at != std::string::npos);
  CHECK(small_at < plain_at);
  CHECK_EQ(f.stats.pipelined, 1u);
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a peer that half-closes after a body stops the handler, and is answered") {
  fixture f;
  web::router<body_api, app> r(f.state);
  std::string reply;
  const instant start = f.world.now();
  REQUIRE(
      f.run(exchange(f, r, "POST /body/waits HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello",
                     &reply),
            seconds(5)));
  CHECK(f.state.canceled);
  CHECK(f.world.now() - start < seconds(1));
  CHECK(reply.ends_with("\r\n\r\nstopped\n"));
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a peer that half-closes after a streamed body stops the handler, and is answered") {
  fixture f;
  web::router<body_api, app> r(f.state);
  std::string reply;
  const instant start = f.world.now();
  REQUIRE(
      f.run(exchange(f, r, "POST /body/read HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello",
                     &reply),
            seconds(5)));
  CHECK(f.state.canceled);
  CHECK(f.world.now() - start < seconds(1));
  CHECK(reply.ends_with("\r\n\r\nstopped\n"));
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a peer that drops during an upload stops a handler that does not read the body") {
  fixture f;
  web::router<body_api, app> r(f.state);
  f.ex.spawn(drop_after(f, r,
                        "POST /body/unread HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\nabc",
                        milliseconds(2)));
  REQUIRE(f.run_until([&] { return f.state.runs == 1; }, seconds(1)));
  const instant dropped_by = f.world.now() + milliseconds(2);
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.state.canceled);
  CHECK(f.world.now() - dropped_by < seconds(1));
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a request pipelined behind a handler waiting with a body does not stop it") {
  fixture f;
  web::router<body_api, app> r(f.state);
  std::string reply;
  REQUIRE(f.run(send_later(f, r,
                           "POST /body/waits HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello",
                           "GET /plain HTTP/1.1\r\nHost: a\r\n\r\n", milliseconds(2), &reply),
                seconds(120)));
  CHECK(!f.state.canceled);
  const auto slept_at = reply.find("\r\n\r\nslept\n"), plain_at = reply.find("\r\n\r\nplain\n");
  CHECK(slept_at != std::string::npos);
  CHECK(plain_at != std::string::npos);
  CHECK(slept_at < plain_at);
  CHECK_EQ(f.stats.pipelined, 1u);
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a request pipelined behind a handler waiting after a streamed body does not stop "
          "it") {
  fixture f;
  web::router<body_api, app> r(f.state);
  std::string reply;
  REQUIRE(f.run(send_later(f, r,
                           "POST /body/read HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello",
                           "GET /plain HTTP/1.1\r\nHost: a\r\n\r\n", milliseconds(2), &reply),
                seconds(120)));
  CHECK(!f.state.canceled);
  const auto slept_at = reply.find("\r\n\r\nslept\n"), plain_at = reply.find("\r\n\r\nplain\n");
  CHECK(slept_at != std::string::npos);
  CHECK(plain_at != std::string::npos);
  CHECK(slept_at < plain_at);
  CHECK_EQ(f.stats.pipelined, 1u);
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a request pipelined with a chunked body is served without stopping the handler") {
  fixture f;
  web::router<body_api, app> r(f.state);
  std::string reply;
  REQUIRE(
      f.run(exchange(f, r,
                     "POST /body/waits HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                     "5\r\nhello\r\n0\r\n\r\n"
                     "GET /plain HTTP/1.1\r\nHost: a\r\n\r\n",
                     &reply),
            seconds(120)));
  CHECK(!f.state.canceled);
  const auto slept_at = reply.find("\r\n\r\nslept\n"), plain_at = reply.find("\r\n\r\nplain\n");
  CHECK(slept_at != std::string::npos);
  CHECK(plain_at != std::string::npos);
  CHECK(slept_at < plain_at);
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a body completed with a pipelined request and a half-close does not stop the "
          "handler") {
  fixture f;
  web::router<body_api, app> r(f.state);
  std::string reply;
  REQUIRE(
      f.run(send_tail(f, r, "POST /body/unread HTTP/1.1\r\nHost: a\r\nContent-Length: 7\r\n\r\nabc",
                      "defgGET /plain HTTP/1.1\r\nHost: a\r\n\r\n", milliseconds(2), &reply),
            seconds(120)));
  CHECK(!f.state.canceled);
  const auto slept_at = reply.find("\r\n\r\nslept\n"), plain_at = reply.find("\r\n\r\nplain\n");
  CHECK(slept_at != std::string::npos);
  CHECK(plain_at != std::string::npos);
  CHECK(slept_at < plain_at);
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a peer that half-closes after a chunked streamed body stops the handler, and is "
          "answered") {
  fixture f;
  web::router<body_api, app> r(f.state);
  std::string reply;
  const instant start = f.world.now();
  REQUIRE(f.run(exchange(f, r,
                         "POST /body/read HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "5\r\nhello\r\n0\r\n\r\n",
                         &reply),
                seconds(5)));
  CHECK(f.state.canceled);
  CHECK(f.world.now() - start < seconds(1));
  CHECK(reply.ends_with("\r\n\r\nstopped\n"));
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a peer that drops during a chunked upload stops a handler that does not read the "
          "body") {
  fixture f;
  web::router<body_api, app> r(f.state);
  f.ex.spawn(drop_after(f, r,
                        "POST /body/unread HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n"
                        "\r\n5\r\nhe",
                        milliseconds(2)));
  REQUIRE(f.run_until([&] { return f.state.runs == 1; }, seconds(1)));
  const instant dropped_by = f.world.now() + milliseconds(2);
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.state.canceled);
  CHECK(f.world.now() - dropped_by < seconds(1));
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a peer that drops after part of the body arrives stops a handler that does not "
          "read it") {
  fixture f;
  const instant start = f.world.now();
  web::router<body_api, app> r(f.state);
  f.ex.spawn(send_then_drop(f, r,
                            "POST /body/unread HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\n",
                            "abc", milliseconds(2)));
  REQUIRE(f.run_until([&] { return f.state.runs == 1; }, seconds(1)));
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.state.canceled);
  CHECK(f.world.now() - start < seconds(1));
  CHECK_EQ(f.arenas->live, 0u);
}

TEST_CASE("web: a coroutine handler fetches from an upstream through the client in its state") {
  fixture f;
  // The upstream server, on its own stream pair; the application's client on the other end.
  auto [near, far] = vtr::sim::legacy::make_stream_pair(f.backend);
  upstream_handler up;
  http::server_stats up_stats;
  f.ex.spawn(http::serve_connection(std::move(far), f.ex, f.conn_pool, f.resp_pool, up, f.cfg,
                                    up_stats, f.stop.token()));
  http::client_config ccfg;
  http::client_stats cstats;
  client_t c(near, f.ex, f.client_pool, ccfg, cstats);
  f.state.upstream = &c;
  web::router<api, app> r(f.state);
  std::string reply;
  REQUIRE(f.run(exchange(f, r,
                         "GET /fetch/time HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /fetch/broken HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  const auto first = reply.find("HTTP/1.1 200 OK\r\n");
  const auto second = reply.find("HTTP/1.1 502 Bad Gateway\r\n");
  CHECK_EQ(first, 0u);
  CHECK(second != std::string::npos);
  CHECK(reply.substr(0, second).ends_with("\r\n\r\n12:00:00\n"));
  CHECK_EQ(up_stats.requests, 2u);
  CHECK_EQ(f.state.runs, 2u);
  CHECK_EQ(f.arenas->live, 0u);
}

namespace {
struct boot_clock {
  std::int64_t unix_time() const noexcept { return 784111777; }
};
struct plain_api : web::routes<web::get<"/plain", plain>> {};

// The same answers as /plain and a 404 refusal, written by a handler that binds the
// response: the router uses no prepared head for it, so the server writes the head.
void bound_plain(http::response& rs) { (void)rs.write("plain\n"); }
void bound_missing(http::response& rs) {
  rs.status = 404;
  (void)rs.write("Not Found\n");
}
struct heads_api : web::routes<web::get<"/plain", plain>, web::get<"/bound/plain", bound_plain>,
                               web::get<"/bound/missing", bound_missing>> {};
} // namespace

// Decisions 0028 and 0048: a prepared head is the head the server writes at run time.
TEST_CASE("web: a served prepared head is byte for byte the head the server writes without it") {
  fixture f;
  f.cfg.server_name = "vtr";
  boot_clock clock;
  web::router<heads_api, boot_clock> r(clock);
  const auto get = [&](std::string_view path) {
    std::string reply;
    CHECK(
        f.run(exchange(f, r, "GET " + std::string(path) + " HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
    return reply;
  };
  const std::string plain_reply = get("/plain");
  CHECK(plain_reply.starts_with("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                                "Server: vtr\r\nDate: "));
  CHECK_EQ(plain_reply, get("/bound/plain"));
  const std::string missing = get("/nowhere");
  CHECK(missing.starts_with("HTTP/1.1 404 Not Found\r\n"));
  CHECK_EQ(missing, get("/bound/missing"));
}

// RFC 9110 6.6.1: a server with a clock sends Date; the router has one only over a clock.
TEST_CASE("web: a served router over a wall clock state sends Date, and one without sends none") {
  fixture f;
  boot_clock clock;
  web::router<plain_api, boot_clock> dated(clock);
  web::router<plain_api> undated;
  std::string with, without;
  REQUIRE(f.run(exchange(f, dated, "GET /plain HTTP/1.1\r\nHost: a\r\n\r\n", &with)));
  REQUIRE(f.run(exchange(f, undated, "GET /plain HTTP/1.1\r\nHost: a\r\n\r\n", &without)));
  CHECK(with.find("\r\nDate: Sun, 06 Nov 1994 08:49:37 GMT\r\n") != std::string::npos);
  CHECK(without.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK_EQ(without.find("\r\nDate:"), std::string::npos);
}

// RFC 9110 9.3.7: a successful OPTIONS without content sends Content-Length: 0.
TEST_CASE("web: a served OPTIONS * is 200 with Allow and Content-Length 0") {
  fixture f;
  web::router<plain_api> r;
  std::string reply;
  REQUIRE(f.run(exchange(f, r,
                         "OPTIONS * HTTP/1.1\r\nHost: a\r\n\r\n"
                         "BREW /plain HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  const auto second = reply.find("HTTP/1.1 501 Not Implemented\r\n");
  REQUIRE(second != std::string::npos);
  const std::string first = reply.substr(0, second);
  CHECK(first.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(first.find("\r\nAllow: GET, HEAD\r\n") != std::string::npos);
  CHECK(first.find("\r\nContent-Length: 0\r\n") != std::string::npos);
  CHECK(first.ends_with("\r\n\r\n"));
  CHECK_EQ(r.stats().server_options, 1u);
  CHECK_EQ(r.stats().not_implemented, 1u);
}

namespace {
std::string_view posted(web_testing::text_body body) {
  return body.text.size() <= 1000 ? "posted\n" : "over\n";
}
struct limited_api
    : web::routes<web::post<"/posted", posted, web::json_limit<1000>>, web::get<"/plain", plain>> {
};
std::string post_of(std::size_t size) {
  return "POST /posted HTTP/1.1\r\nHost: a\r\nContent-Length: " + std::to_string(size) +
         "\r\n\r\n" + std::string(size, 'a');
}
} // namespace

// RFC 9110 15.5.14: a body over the route's limit is 413. On HTTP/1.1 the server reads and
// discards what the router left (at most its own max_body: a longer declared length is the
// server's 413, before the router), so the connection is kept for the next request.
TEST_CASE("web: a served body over a json_limit is 413 and the connection is kept") {
  fixture f;
  web::router<limited_api> r;
  std::string reply;
  REQUIRE(f.run(exchange(f, r, post_of(2000) + "GET /plain HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.starts_with("HTTP/1.1 413 "));
  CHECK(reply.find("over\n") == std::string::npos); // the handler was not called
  CHECK(reply.ends_with("\r\n\r\nplain\n"));
  CHECK_EQ(r.stats().refused, 1u);
  std::string exact;
  REQUIRE(f.run(exchange(f, r, post_of(1000), &exact)));
  CHECK(exact.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(exact.ends_with("\r\n\r\nposted\n"));
}

TEST_CASE("web: a declared length over the server's max_body is the server's 413, then close") {
  fixture f;
  f.cfg.limits.max_body = 1500;
  web::router<limited_api> r;
  std::string reply;
  REQUIRE(f.run(exchange(f, r, post_of(2000) + "GET /plain HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.starts_with("HTTP/1.1 413 "));
  CHECK(reply.find("plain\n") == std::string::npos); // closed: the next request unread
  CHECK_EQ(r.stats().refused, 0u);                   // the router never saw it
}
