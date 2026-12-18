// One route table served over HTTP/2 (decision 0108 items 13 and 16): web's router as http2's
// handler, plain and coroutine routes on one connection at once, a coroutine handler's throw
// answered 500 with the connection kept, the server's stop reaching what a handler awaits, and a
// body over a route's json_limit answered 413 and reset. The same table's HTTP/1.1 serving is
// web_serve_test's.
#include <deque>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/events.hpp>
#include <vtr/web/router.hpp>

#include "text_body.hpp"

namespace web = vtr::web;
namespace http2 = vtr::http2;
using namespace vtr::time;
using std::string_view_literals::operator""sv;

namespace {

using stream_t = vtr::sim::legacy::stream;
using client_t = http2::client<stream_t, vtr::exec::executor>;
using arenas_t = vtr::alloc::testing::test_memory; // the request arenas' memory

// The application state the handlers see.
struct app {
  vtr::exec::executor* ex = nullptr;
  unsigned runs = 0;
  bool canceled = false;
};

web::handler_task<std::string_view> slow(app& a, web::arena& arena) {
  (void)arena;
  ++a.runs;
  (void)co_await a.ex->sleep_for(milliseconds(200));
  co_return "slow\n";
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
  ++a.runs;
  const auto slept = co_await a.ex->sleep_for(seconds(60), stop);
  a.canceled = !slept.has_value();
  co_return slept ? "slept\n" : "stopped\n";
}

std::string_view plain() { return "plain\n"; }

struct api : web::routes<web::get<"/slow", slow>, web::get<"/fails", fails>,
                         web::get<"/waits", waits>, web::get<"/plain", plain>> {};

using router_t = web::router<api, app>;

// An events route (events.hpp) beside a plain one: two events, then the stream ends.
vtr::task<void> ticks(web::event_writer& events, app& a) {
  ++a.runs;
  (void)co_await events.send({.data = "1"});
  (void)co_await events.send({.data = "2", .name = "tick"});
}
struct events_api : web::routes<web::get<"/plain", plain>, web::events<"/ticks", ticks>> {};

// /plain's answer and a 404, written by handlers that bind the response (no prepared head).
void bound_plain(vtr::http::response& rs) { (void)rs.write("plain\n"); }
void bound_missing(vtr::http::response& rs) {
  rs.status = 404;
  (void)rs.write("Not Found\n");
}
struct heads_api : web::routes<web::get<"/plain", plain>, web::get<"/bound/plain", bound_plain>,
                               web::get<"/bound/missing", bound_missing>> {};

// web::created with a run-time Location: a valid one, one with a CR LF (which http's
// add_field refuses too) and one with a space (a valid field value, not a URI-reference).
web::created_with<std::string_view> made() { return web::created("made\n"sv, "/items/7"sv); }
web::created_with<std::string_view> split() {
  return web::created("made\n"sv, "/items/7\r\nx-a: b"sv);
}
web::created_with<std::string_view> spaced() { return web::created("made\n"sv, "/a b"sv); }
struct created_api
    : web::routes<web::get<"/made", made>, web::get<"/split", split>, web::get<"/spaced", spaced>> {
};

// A body route with a json_limit (predicates.hpp), its body read as text.
using web_testing::text_body;
constexpr std::size_t posted_limit = 1000;
std::string_view counted(app& a, text_body body) {
  ++a.runs;
  return body.text.size() == posted_limit ? "whole\n" : "short\n";
}
struct limited_api : web::routes<web::post<"/posted", counted, web::json_limit<posted_limit>>> {};

// One simulated world with an executor, the server's pools, config and arenas.
struct fixture {
  fixture()
      : backend(world), clock(world), ex(clock_ref(clock)), arenas(std::make_unique<arenas_t>()) {
    state.ex = &ex;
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
      const instant next = std::min(ex.next_timer(), world.next_event());
      if (next == instant::max() || next > end)
        return false;
      world.wait(next);
    }
    return true;
  }
  template <class Router>
  stream_t serve(Router& router) {
    auto [client, server] = vtr::sim::legacy::make_stream_pair(backend);
    ex.spawn(http2::serve_connection(std::move(server), ex, conn_pool, resp_pool, router, cfg,
                                     stats, stop.token(), *arenas));
    return std::move(client);
  }

  vtr::sim::world world;
  vtr::sim::io_backend backend;
  vtr::sim::virtual_clock clock;
  vtr::exec::executor ex;
  vtr::fixed_buffer_pool<32768, 12> conn_pool;
  vtr::fixed_buffer_pool<16384, 6> resp_pool;
  vtr::fixed_buffer_pool<32768, 2> client_pool;
  std::unique_ptr<arenas_t> arenas;
  http2::server_config cfg;
  http2::server_stats stats;
  http2::client_config ccfg;
  http2::client_stats cstats;
  vtr::io::cancel_source stop;
  app state;
};

// A batch of GETs and their responses' storage.
struct batch {
  explicit batch(std::vector<std::string> p) : paths(std::move(p)) {
    bodies.resize(paths.size(), std::vector<std::byte>(1024));
    rooms.resize(paths.size(), std::vector<std::byte>(vtr::alloc::arena::header_bytes + 2048));
    for (std::size_t i = 0; i < paths.size(); ++i) {
      rq.push_back({.authority = "a", .path = paths[i]});
      arenas.emplace_back(rooms[i]);
      rs.push_back({});
      rs[i].body_storage = bodies[i];
      rs[i].arena = &arenas[i];
    }
  }
  [[nodiscard]] std::string body(std::size_t i) const {
    return {reinterpret_cast<const char*>(bodies[i].data()), rs[i].body_size};
  }
  // The status, then "name: value\n" per field, of response `i`.
  [[nodiscard]] std::string head(std::size_t i) const {
    std::string out = std::to_string(rs[i].status) + "\n";
    for (const vtr::http::field& f : rs[i].fields)
      out.append(f.name).append(": ").append(f.value).append("\n");
    return out;
  }
  std::vector<std::string> paths;
  std::vector<std::vector<std::byte>> bodies, rooms;
  std::deque<vtr::alloc::arena> arenas; // each over its room alone; never moved
  std::vector<http2::client_request> rq;
  std::vector<http2::client_response> rs;
  bool ok = false;
};

vtr::task<void> exchange(client_t& c, batch& b) { b.ok = co_await c.exchange(b.rq, b.rs); }
vtr::task<void> close(client_t& c) { co_await c.close(); }

} // namespace

TEST_CASE("web over h2: plain and coroutine routes of one table on one connection at once") {
  fixture f;
  router_t r(f.state);
  auto s = f.serve(r);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/slow", "/slow", "/plain", "/nowhere"});
  const instant start = f.world.now();
  REQUIRE(f.run(exchange(c, b)));
  CHECK(b.ok);
  CHECK_EQ(b.rs[0].status, 200);
  CHECK_EQ(b.body(0), "slow\n"sv);
  CHECK_EQ(b.rs[1].status, 200);
  CHECK_EQ(b.rs[2].status, 200);
  CHECK_EQ(b.body(2), "plain\n"sv);
  CHECK_EQ(b.rs[3].status, 404);
  CHECK(f.world.now() - start < milliseconds(400)); // the two slow ones overlapped
  CHECK_EQ(f.state.runs, 2u);
  REQUIRE(f.run(close(c)));
  REQUIRE(f.run_until([&] { return f.arenas->live == 0; }, seconds(5)));
}

// Decisions 0028 and 0048: a prepared head's HPACK image decodes to the fields the server
// writes without it (http2_heads_test shows the image is what goes out).
TEST_CASE("web over h2: a prepared head decodes to the fields written without it") {
  fixture f;
  web::router<heads_api> r;
  auto s = f.serve(r);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/plain", "/bound/plain", "/nowhere", "/bound/missing"});
  REQUIRE(f.run(exchange(c, b)));
  CHECK(b.ok);
  CHECK(b.head(0).starts_with("200\ncontent-type: text/plain; charset=utf-8\nserver: vtr\n"));
  CHECK_EQ(b.head(0), b.head(1));
  CHECK(b.head(2).starts_with("404\n"));
  CHECK_EQ(b.head(2), b.head(3));
  REQUIRE(f.run(close(c)));
}

TEST_CASE("web over h2: web::created sends its Location after the prepared 201 head") {
  fixture f;
  web::router<created_api> r;
  auto s = f.serve(r);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/made", "/split", "/spaced"});
  REQUIRE(f.run(exchange(c, b)));
  CHECK(b.ok);
  CHECK_EQ(b.rs[0].status, 201);
  CHECK_EQ(b.body(0), "made\n"sv);
  CHECK(b.head(0).find("\nlocation: /items/7\n") != std::string::npos);
  CHECK_EQ(b.rs[1].status, 500);
  CHECK(b.head(1).find("location") == std::string::npos);
  CHECK(b.head(1).find("x-a") == std::string::npos);
  CHECK_EQ(b.rs[2].status, 500);
  CHECK(b.head(2).find("location") == std::string::npos);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("web over h2: a coroutine handler's throw is a 500 and the connection goes on") {
  fixture f;
  router_t r(f.state);
  auto s = f.serve(r);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/fails", "/plain"});
  REQUIRE(f.run(exchange(c, b)));
  CHECK(b.ok);
  CHECK_EQ(b.rs[0].status, 500);
  CHECK_EQ(b.rs[1].status, 200);
  CHECK_EQ(f.stats.handler_failures, 1u);
  CHECK_EQ(r.stats().failures, 1u);
  CHECK_EQ(r.last_failure().path, "/fails"sv);
  batch again({"/plain"});
  REQUIRE(f.run(exchange(c, again)));
  CHECK_EQ(again.rs[0].status, 200);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("web over h2: a server stop reaches what a coroutine handler awaits") {
  fixture f;
  router_t r(f.state);
  auto s = f.serve(r);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/waits"});
  f.ex.spawn(exchange(c, b));
  REQUIRE(f.run_until([&] { return f.state.runs == 1; }, seconds(1)));
  const instant stopped_at = f.world.now();
  f.stop.request_cancel();
  REQUIRE(f.run_until([&] { return b.rs[0].status != 0; }, seconds(5)));
  CHECK(f.state.canceled);
  CHECK_EQ(b.body(0), "stopped\n"sv);
  CHECK(f.world.now() - stopped_at < seconds(1)); // not the minute it would have slept
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(10)));
  CHECK_EQ(f.arenas->live, 0u);
}

// RFC 9113 8.1: a server may answer before the request ends, then reset the stream with
// NO_ERROR; the client keeps the response. The first body fits the request's arena, so
// only the limit refuses it; the second is larger than the stream's window, so the client
// cannot send it all unless the server reads past the limit.
TEST_CASE("web over h2: a body over the json_limit is 413, then the stream reset with NO_ERROR") {
  fixture f;
  f.cfg.limits.max_body = 1024 * 1024; // the route's limit, not the server's, refuses it
  web::router<limited_api, app> r(f.state);
  auto s = f.serve(r);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::vector<std::byte> over(8 * 1024, std::byte{'a'});
  const std::vector<std::byte> large(300 * 1024, std::byte{'a'});
  const std::vector<std::byte> exact(posted_limit, std::byte{'a'});
  batch b({"/posted", "/posted", "/posted"});
  for (auto& rq : b.rq)
    rq.method = "POST";
  b.rq[0].body = over;
  b.rq[1].body = large;
  b.rq[2].body = exact;
  REQUIRE(f.run(exchange(c, b)));
  CHECK_EQ(b.rs[0].status, 413);
  CHECK(b.rs[0].code == http2::error_code::no_error); // a reset, not a stream error
  CHECK_EQ(b.rs[1].status, 413);
  CHECK(b.rs[1].code == http2::error_code::no_error);
  CHECK(b.rs[1].sent < large.size()); // the window was not opened past what was read
  CHECK_EQ(b.rs[2].status, 200);
  CHECK_EQ(b.body(2), "whole\n"sv);
  CHECK_EQ(f.state.runs, 1u); // only the last handler was called
  CHECK_EQ(r.stats().refused, 2u);
  batch again({"/plain-missing"});
  REQUIRE(f.run(exchange(c, again))); // the connection goes on
  CHECK_EQ(again.rs[0].status, 404);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("web over h2: an events route streams text/event-stream beside a plain route") {
  fixture f;
  web::router<events_api, app> r(f.state);
  auto s = f.serve(r);
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/ticks", "/plain"});
  REQUIRE(f.run(exchange(c, b)));
  CHECK(b.ok);
  CHECK(b.head(0).starts_with("200\ncontent-type: text/event-stream\n"));
  CHECK(b.head(0).find("cache-control: no-cache\n") != std::string::npos);
  CHECK(b.head(0).find("content-length") == std::string::npos);
  CHECK_EQ(b.body(0), "data:1\n\nevent:tick\ndata:2\n\n"sv);
  CHECK_EQ(b.body(1), "plain\n"sv);
  CHECK_EQ(f.state.runs, 1u);
  REQUIRE(f.run(close(c)));
}
