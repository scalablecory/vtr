// Server-sent events routes (events.hpp, decision 0117) served by http's connection over simulated
// streams with a virtual clock: the event stream's head and framing, chunked; the table's other
// routes and refusals as before; a HEAD; back-pressure (each send sent before its await ends); the
// writer's stop at the client's half-close and reset; a send after the client went; a field that
// would start a line refused, alone or in a batch; a route's failure, always after the head (a
// reset, not the table's error handler). The run loop and exchanges are mirrored in
// libraries/net/http/tests/http_fixture.hpp: change both.
#include <cstddef>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/events.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace http = vtr::http;
using namespace vtr::time;
using std::string_view_literals::operator""sv;

namespace {

using stream_t = vtr::sim::legacy::stream;

// What the events handlers share with the test.
struct feed {
  vtr::exec::executor* ex = nullptr;
  vtr::buffer_pool* responses = nullptr; // the server's response buffers
  int calls = 0;
  bool stopped = false, refused = false, ended = false;
  bool held_none = true; // every send's await ended with no response buffer held
  int sent = 0;          // sends that returned true
  bool last = true;      // what the last send returned
};

std::string_view hello() { return "hello\n"; }

vtr::task<void> numbers(web::event_writer& events, feed& f) {
  ++f.calls;
  const bool one = co_await events.send({.data = "one"});
  f.held_none = f.held_none && f.responses->available() == f.responses->count();
  const bool two = co_await events.send({.data = "a\nb", .name = "x", .id = "7"});
  f.held_none = f.held_none && f.responses->available() == f.responses->count();
  const bool note = co_await events.comment("keep");
  const bool retry = co_await events.retry(1500);
  f.sent = int{one} + int{two} + int{note} + int{retry};
}

// Waits a minute unless its stop comes first, then sends once more.
vtr::task<void> idle(web::event_writer& events, feed& f) {
  ++f.calls;
  (void)co_await events.send({.data = "ready"});
  const auto slept = co_await f.ex->sleep_for(seconds(60), events.stop());
  f.stopped = !slept.has_value();
  f.last = co_await events.send({.data = "after"});
  f.ended = true;
}

// Sends every 10 ms until a send fails (at most 1000).
vtr::task<void> flood(web::event_writer& events, feed& f) {
  ++f.calls;
  for (int i = 0; i < 1000; ++i) {
    const bool ok = co_await events.send({.data = "tick"});
    if (!ok) {
      f.last = false;
      break;
    }
    ++f.sent;
    (void)co_await f.ex->sleep_for(milliseconds(10));
  }
  f.ended = true;
}

vtr::task<void> bad(web::event_writer& events, feed& f) {
  ++f.calls;
  try {
    (void)events.send({.data = "x", .name = "a\nb"});
  } catch (const vtr::invalid_argument&) {
    f.refused = true;
  }
  co_return;
}

// A batch whose second event's id would start a line: refused before the first is written.
vtr::task<void> bad_batch(web::event_writer& events, feed& f) {
  ++f.calls;
  const web::server_event batch[] = {{.data = "fine"}, {.data = "x", .id = "1\r2"}};
  try {
    (void)events.send(std::span<const web::server_event>(batch));
  } catch (const vtr::invalid_argument&) {
    f.refused = true;
  }
  co_return;
}

// Three events in one list, none in the next, and one alone behind them.
vtr::task<void> list(web::event_writer& events, feed& f) {
  ++f.calls;
  const web::server_event three[] = {
      {.data = "one"}, {.data = "a\nb", .name = "x"}, {.data = "", .id = "3"}};
  const bool all = co_await events.send(std::span<const web::server_event>(three));
  const bool none = co_await events.send(std::span<const web::server_event>());
  const bool last = co_await events.send({.data = "last"});
  f.sent = int{all} + int{none} + int{last};
}

// Takes the request's head before its state, in either order: sends the request's
// Last-Event-ID and target, after the head's first await (the stream's own head sent).
vtr::task<void> resume(web::event_writer& events, const http::request_head& head, feed& f) {
  ++f.calls;
  const std::string text =
      "last " + std::string(head.find("Last-Event-ID")) + " at " + std::string(head.target);
  (void)co_await events.send({.data = text});
}
vtr::task<void> resume_after(web::event_writer& events, feed& f, const http::request_head& head) {
  return resume(events, head, f);
}

// Sends one event, then fails: after the event stream's head.
vtr::task<void> fails(web::event_writer& events, feed& f) {
  ++f.calls;
  (void)co_await events.send({.data = "one"});
  vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
}

// The table's error handler (errors.hpp): counts what it answers.
struct page_errors {
  int answered = 0;
  void answer_failure(const http::request_head&, const std::exception*,
                      http::response& rs) noexcept {
    ++answered;
    (void)rs.write("error page\n");
  }
};
static_assert(web::error_handler<page_errors>);

using api = web::routes<web::get<"/", hello>, web::events<"/numbers", numbers>,
                        web::events<"/idle", idle>, web::events<"/flood", flood>,
                        web::events<"/bad", bad>, web::events<"/bad_batch", bad_batch>,
                        web::events<"/list", list>, web::events<"/fails", fails>,
                        web::events<"/resume", resume>, web::events<"/resume_after", resume_after>>;
using router_t = web::router<api, feed, page_errors>;

struct fixture {
  fixture() : backend(world), clock(world), ex(clock_ref(clock)), app(state, errors) {
    state.ex = &ex;
    state.responses = &resp_pool;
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
  stream_t serve() {
    auto [client, server] = vtr::sim::legacy::make_stream_pair(backend);
    ex.spawn(http::serve_connection(std::move(server), ex, conn_pool, resp_pool, app, cfg, stats,
                                    stop.token()));
    return std::move(client);
  }

  vtr::sim::world world;
  vtr::sim::io_backend backend;
  vtr::sim::virtual_clock clock;
  vtr::exec::executor ex;
  vtr::fixed_buffer_pool<16384, 4> conn_pool;
  vtr::fixed_buffer_pool<4096, 4> resp_pool;
  vtr::fixed_buffer_pool<4096, 8> client_pool;
  http::server_config cfg;
  http::server_stats stats;
  vtr::io::cancel_source stop;
  feed state;
  page_errors errors;
  router_t app;
};

vtr::task<void> send_text(stream_t& s, vtr::lease buffer, std::string_view text) {
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await vtr::io::write_all(s, std::move(buffer));
}

// Sends `text`, half-closes when `half_close`, and reads the reply until EOF.
vtr::task<void> exchange(fixture& f, std::string text, std::string* reply, bool half_close = true) {
  stream_t s = f.serve();
  co_await send_text(s, f.client_pool.try_acquire(), text);
  if (half_close)
    (void)s.shutdown_write();
  for (;;) {
    auto c = co_await s.read(f.client_pool.try_acquire());
    if (!c.status || *c.status == 0)
      co_return;
    reply->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
}

// The body of a chunked response `reply`, its chunks joined ("" when it is not chunked).
std::string dechunk(const std::string& reply) {
  std::size_t at = reply.find("\r\n\r\n");
  if (at == std::string::npos)
    return {};
  at += 4;
  std::string body;
  for (;;) {
    const std::size_t line = reply.find("\r\n", at);
    if (line == std::string::npos)
      return body;
    const std::size_t size = std::stoul(reply.substr(at, line - at), nullptr, 16);
    if (size == 0)
      return body;
    body += reply.substr(line + 2, size);
    at = line + 2 + size + 2;
  }
}

} // namespace

TEST_CASE("web events: a GET to an events route streams text/event-stream, chunked") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /numbers HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.find("Content-Type: text/event-stream\r\n") != std::string::npos);
  CHECK(reply.find("Cache-Control: no-cache\r\n") != std::string::npos);
  CHECK(reply.find("Transfer-Encoding: chunked\r\n") != std::string::npos);
  CHECK_EQ(dechunk(reply), "data:one\n\nevent:x\nid:7\ndata:a\ndata:b\n\n:keep\nretry:1500\n"sv);
  CHECK(reply.ends_with("\r\n0\r\n\r\n"));
  CHECK_EQ(f.state.sent, 4);
  CHECK_EQ(f.stats.streamed, 1u);
}

TEST_CASE("web events: a list of events arrives whole and in order, and an empty one is nothing") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /list HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK_EQ(dechunk(reply), "data:one\n\nevent:x\ndata:a\ndata:b\n\nid:3\ndata:\n\ndata:last\n\n"sv);
  CHECK_EQ(f.state.sent, 3);
}

TEST_CASE("web events: each send's await ends with its event sent") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /numbers HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(f.state.held_none); // no response buffer kept back after a send
}

TEST_CASE("web events: the table's other routes and refusals are answered as before") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET / HTTP/1.1\r\nHost: a\r\n\r\n"
                         "POST /numbers HTTP/1.1\r\nHost: a\r\nContent-Length: 0\r\n\r\n"
                         "GET /nowhere HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.find("hello\n") != std::string::npos);
  CHECK(reply.find("HTTP/1.1 405 Method Not Allowed\r\n") != std::string::npos);
  CHECK(reply.find("Allow: GET, HEAD\r\n") != std::string::npos);
  CHECK(reply.find("HTTP/1.1 404 Not Found\r\n") != std::string::npos);
  CHECK_EQ(f.state.calls, 0);
  CHECK_EQ(f.stats.streamed, 0u);
}

TEST_CASE("web events: a HEAD to an events route gets the head alone") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "HEAD /numbers HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.find("Content-Type: text/event-stream\r\n") != std::string::npos);
  CHECK(reply.ends_with("\r\n\r\n"));
  CHECK_EQ(f.state.calls, 0);
}

TEST_CASE("web events: the writer's stop is requested when the client half-closes") {
  fixture f;
  std::string reply;
  const instant start = f.world.now();
  REQUIRE(f.run(exchange(f, "GET /idle HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(f.state.stopped);
  CHECK(f.world.now() - start < seconds(1));
  CHECK_EQ(dechunk(reply), "data:ready\n\ndata:after\n\n"sv); // it may still write
}

TEST_CASE("web events: the writer's stop is requested when the client resets") {
  fixture f;
  stream_t s = f.serve();
  f.ex.spawn(send_text(s, f.client_pool.try_acquire(), "GET /idle HTTP/1.1\r\nHost: a\r\n\r\n"));
  REQUIRE(f.run_until([&] { return f.state.calls == 1; }, seconds(1)));
  const instant reset_at = f.world.now();
  s.abort();
  REQUIRE(f.run_until([&] { return f.state.ended; }, seconds(120)));
  CHECK(f.state.stopped);
  CHECK(!f.state.last); // the send after the client went
  CHECK(f.world.now() - reset_at < seconds(1));
}

TEST_CASE("web events: a send after the client went returns false") {
  fixture f;
  stream_t s = f.serve();
  f.ex.spawn(send_text(s, f.client_pool.try_acquire(), "GET /flood HTTP/1.1\r\nHost: a\r\n\r\n"));
  REQUIRE(f.run_until([&] { return f.state.sent >= 3; }, seconds(5)));
  s.abort();
  REQUIRE(f.run_until([&] { return f.state.ended; }, seconds(5)));
  CHECK(!f.state.last);
  CHECK(f.state.sent < 1000);
}

TEST_CASE("web events: an event whose name would start a line is refused before a byte") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /bad HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(f.state.refused);
  CHECK_EQ(dechunk(reply), ""sv);
}

TEST_CASE("web events: a batch with an event whose id would start a line is refused before "
          "a byte") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /bad_batch HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(f.state.refused);
  CHECK_EQ(dechunk(reply), ""sv);
}

// An events route's handler runs after the event stream's head went out (router::stream
// flushes it first), so its failure is always one after the head: the error handler never
// sees it.
TEST_CASE("web events: a route that fails after its first event resets the stream, its error "
          "handler not called") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(
      f, "GET /fails HTTP/1.1\r\nHost: a\r\n\r\nGET / HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.find("data:one\n\n") != std::string::npos);
  CHECK(reply.find("error page") == std::string::npos);
  CHECK(reply.find("\r\n0\r\n\r\n") == std::string::npos); // no last chunk
  CHECK(reply.find("hello") == std::string::npos);         // the next request never served
  CHECK_EQ(f.errors.answered, 0);
  CHECK_EQ(f.stats.handler_failures, 1u);
  CHECK_EQ(f.app.stats().failures, 1u);
}

TEST_CASE("web events: a route that names const http::request_head& gets the request's head, "
          "beside its state in either order") {
  for (const std::string_view path : {"/resume", "/resume_after"}) {
    fixture f;
    std::string reply;
    REQUIRE(f.run(exchange(
        f, "GET " + std::string(path) + "?x HTTP/1.1\r\nHost: a\r\nLast-Event-ID: 41\r\n\r\n",
        &reply)));
    CHECK_EQ(dechunk(reply), "data:last 41 at " + std::string(path) + "?x\n\n");
    CHECK_EQ(f.state.calls, 1);
  }
}

TEST_CASE("web events: only a table with an events route is a mixed handler") {
  CHECK(http::mixed_handler<router_t>);
  CHECK(!http::mixed_handler<web::router<web::routes<web::get<"/", hello>>>>);
}
