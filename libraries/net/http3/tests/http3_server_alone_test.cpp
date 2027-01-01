// http3::server's answers when nothing else happens at the server: one connection, whose
// client is quiet, and no timer near but the connection's idle timeout. Whatever a handler
// does then has to give its connection a turn itself, or the client waits for a datagram
// that nobody sends. Each case compares the time at which the client saw the act with the
// time of the act: the way to it is 5 ms, and the bound allows for a lost turn of none.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "http3_server_scenario.hpp"

using namespace http3_server_scenario;

namespace {

// How long a handler rests before each act: everything sent before is acknowledged then,
// and no delayed acknowledgment or probe timeout is left that would give a turn.
constexpr time::duration rest = time::seconds(1);
// The longest time from an act to the client's seeing it.
constexpr time::duration soon = time::milliseconds(20);

// What the handlers below share: the rest, and when the last act was.
struct resting {
  exec::executor* ex = nullptr;
  time::instant acted{};
  vtr::task<void> pause(io::cancel_token stop, time::duration span = rest) {
    co_await io::pause_until(*ex, ex->now() + span, stop);
    acted = ex->now();
  }
};

// Buffered answers, by path.
struct awaited_acts : resting {
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    const std::string_view path = rq.path();
    co_await pause(rq.stop());
    if (path == "/body")
      (void)rs.write("body");
    else if (path == "/no-content")
      rs.status = 204;
    else if (path == "/invalid-status")
      rs.status = 99;
    else if (path == "/throws")
      throw std::runtime_error("the handler's");
    else if (path == "/many-fields")
      for (int i = 0; i < 80; ++i)
        (void)rs.add_field("X-Many", "v");
  }
};

// Streamed answers and pulled bodies, by path.
struct streamed_acts : resting {
  time::duration longest_read{}; // of the reads of "/upload"
  std::size_t reads = 0;

  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
    const std::string path(head.target);
    if (path == "/upload")
      co_return co_await upload(body, out);
    // Reads until the body ends or fails; the server answers a failure.
    if (path == "/drain" || path == "/drain/finish" || path == "/drain/talk") {
      if (path == "/drain/talk")
        (void)co_await out.write("a");
      for (;;) {
        const auto piece = co_await body.read();
        acted = ex->now();
        if (!piece || piece->empty())
          break;
      }
      if (path == "/drain/talk")
        (void)co_await out.write("b");
      if (path == "/drain/finish") {
        (void)co_await out.finish();
        const time::instant act = acted;
        co_await pause(out.stop(), time::seconds(10));
        acted = act;
      }
      co_return;
    }
    if (path == "/short" || path == "/abort" || path == "/throws-late" || path == "/unfinished" ||
        path == "/trailers" || path == "/finished" || path.starts_with("/rests/")) {
      if (path == "/short")
        out.content_length = 10;
      (void)co_await out.write("abc");
    }
    co_await pause(out.stop());
    if (path == "/throws" || path == "/throws-late")
      throw std::runtime_error("the handler's");
    if (path == "/abort")
      co_return out.abort();
    if (path == "/unfinished" || path == "/nothing")
      co_return;
    if (path == "/invalid-status" || path == "/head" || path.starts_with("/rests/")) {
      // The act is seen while the handler goes on: its end must not be what sends it.
      if (path == "/invalid-status")
        out.status = 99;
      if (path == "/rests/trailers")
        (void)out.add_trailer("X-Sum", "3");
      if (path == "/rests/piece")
        (void)co_await out.write(std::string(100, 'p'));
      else if (path == "/rests/more")
        (void)co_await out.write(std::string(100, 'p'), io::more);
      else if (path == "/rests/write")
        (void)co_await out.write(std::string(100, 'p'), io::write);
      else if (path == "/rests/flush")
        (void)co_await out.write(std::string(100, 'p'), io::flush);
      else if (path == "/rests/abort")
        out.abort();
      else if (path == "/rests/finish" || path == "/rests/trailers")
        (void)co_await out.finish();
      else
        (void)co_await out.flush();
      if (path == "/invalid-status") // answered when the handler has returned
        co_return;
      const time::instant act = acted;
      co_await pause(out.stop(), time::seconds(10));
      acted = act;
      co_return;
    }
    if (path == "/trailers")
      (void)out.add_trailer("X-Sum", "3");
    (void)co_await out.finish();
  }

private:
  // Reads a body larger than the stream's window, resting before each read: the client waits
  // for credit that only a turn of its connection sends.
  template <class Body, class Out>
  vtr::task<void> upload(Body& body, Out& out) {
    for (;;) {
      co_await pause(out.stop());
      const auto piece = co_await body.read();
      longest_read = std::max(longest_read, ex->now() - acted);
      ++reads;
      if (!piece || piece->empty())
        break;
    }
    acted = ex->now();
    (void)co_await out.finish();
  }
};

template <class Handler>
struct alone {
  explicit alone(h3::server_config cfg = {})
      : sc(handler, {.latency = time::milliseconds(5)}, 1, cfg) {
    handler.ex = &sc.fx.ex;
    sc.app.close_when_done = false;
  }
  // Asks `x` as the connection's only request and waits for `seen`: how long after the
  // handler's last act that was.
  template <class Seen>
  time::duration ask(h3::testing::exchange x, Seen seen) {
    sc.app.requests.push_back(std::move(x));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return handler.acted != time::instant{} && seen(answer()); },
                            time::seconds(120)));
    return sc.fx.world.now() - handler.acted;
  }
  time::duration ask(std::string path) {
    return ask(get(std::move(path)), [](const h3::testing::exchange& x) { return x.done; });
  }
  [[nodiscard]] const h3::testing::exchange& answer() const { return sc.app.requests[0]; }

  Handler handler;
  scenario<Handler> sc;
};

struct expected_answer {
  const char* path;
  std::uint16_t status;
  bool reset;
};

} // namespace

TEST_CASE("http3 server: every buffered answer goes out though nothing else happens") {
  for (const expected_answer& e : {expected_answer{"/body", 200, false},
                                   {"/no-content", 204, false},
                                   {"/invalid-status", 500, false},
                                   {"/throws", 500, false},
                                   {"/many-fields", 500, false}}) {
    alone<awaited_acts> a;
    const time::duration after = a.ask(e.path);
    CHECK_EQ(std::string_view(after <= soon ? "" : e.path), std::string_view());
    CHECK_EQ(a.answer().status, e.status);
    CHECK_EQ(a.answer().reset, e.reset);
  }
}

TEST_CASE("http3 server: every end of a streamed answer goes out though nothing else happens") {
  for (const expected_answer& e : {expected_answer{"/finished", 200, false},
                                   {"/unfinished", 200, false},
                                   {"/nothing", 200, false},
                                   {"/empty", 200, false},
                                   {"/trailers", 200, false},
                                   {"/short", 0, true}, // (it reads a head at the stream's end)
                                   {"/abort", 0, true},
                                   {"/throws", 500, false},
                                   {"/throws-late", 0, true}}) {
    alone<streamed_acts> a;
    const time::duration after = a.ask(e.path);
    CHECK_EQ(std::string_view(after <= soon ? "" : e.path), std::string_view());
    CHECK_EQ(a.answer().status, e.status);
    CHECK_EQ(a.answer().reset, e.reset);
    if (std::string_view(e.path) == "/trailers")
      CHECK_EQ(a.answer().response_trailers.size(), 1u);
  }
}

TEST_CASE("http3 server: whatever a streaming handler does goes out while it rests afterwards") {
  for (const char* path : {"/rests/finish", "/rests/trailers", "/rests/abort"}) {
    alone<streamed_acts> a;
    const time::duration after = a.ask(path);
    CHECK_EQ(std::string_view(after <= soon ? "" : path), std::string_view());
    CHECK_EQ(a.sc.server.running(), 1u);
  }
  {
    alone<streamed_acts> a;
    CHECK(a.ask(get("/head"), [](const auto& x) { return x.received != 0; }) <= soon);
    CHECK_EQ(a.sc.server.running(), 1u);
  }
  for (const char* path : {"/rests/piece", "/rests/more", "/rests/write", "/rests/flush"}) {
    alone<streamed_acts> a;
    // More than the head and the first piece have.
    CHECK(a.ask(get(path), [](const auto& x) { return x.received > 100; }) <= soon);
    CHECK_EQ(a.sc.server.running(), 1u);
  }
  alone<streamed_acts> a;
  CHECK(a.ask(get("/invalid-status"), [](const auto& x) { return x.done; }) <= soon);
  CHECK_EQ(a.answer().status, 500u);
}

TEST_CASE("http3 server: reading a body gives its client credit though nothing else happens") {
  alone<streamed_acts> a;
  h3::testing::exchange x = get("/upload");
  x.method = "POST";
  x.body.assign(5 * stream_window, 'u');
  CHECK(a.ask(std::move(x), [](const auto& got) { return got.done; }) <= soon);
  CHECK_EQ(a.answer().status, 200u);
  CHECK(a.handler.reads > 5u); // the client had to wait for credit
  CHECK(a.handler.longest_read <= soon);
}

TEST_CASE("http3 server: a body that fails is answered though nothing else happens") {
  for (const char* const path : {"/drain", "/drain/finish"}) {
    h3::server_config cfg;
    cfg.read_timeout = time::seconds(3);
    alone<streamed_acts> a(cfg);
    h3::testing::exchange x = get(path);
    x.method = "POST";
    x.body = "a part";
    x.open_ended = true;
    // The first act is the piece's reading: the answer is seen after the last.
    CHECK(a.ask(std::move(x), [](const auto& got) { return got.done; }) <= soon);
    CHECK_EQ(a.answer().status, 408u);
    CHECK_EQ(a.sc.stats.read_timeouts, 1u);
  }
  // The handler returns, or calls finish() and rests. One that had begun its response, and goes
  // on as if nothing were, has it reset: 200 and an end would say that the upload arrived.
  for (const char* const path : {"/drain", "/drain/finish", "/drain/talk"}) {
    h3::server_config cfg;
    cfg.protocol.max_body = 1000;
    alone<streamed_acts> a(cfg);
    h3::testing::exchange x = get(path);
    x.method = "POST";
    x.body.assign(2000, 'u');
    CHECK(a.ask(std::move(x), [](const auto& got) { return got.done; }) <= soon);
    const bool begun = std::string_view(path) == "/drain/talk";
    CHECK_EQ(a.answer().reset, begun);
    CHECK_EQ(a.answer().status == 413u, !begun);
  }
}

TEST_CASE("http3 server: a stop ends a quiet connection a closing period after its last answer") {
  // The handler rests while the server is told to stop. After its answer only the server's
  // own timer is left, long before drain_timeout.
  alone<awaited_acts> a;
  a.sc.app.requests.push_back(get("/body"));
  a.sc.fx.ex.spawn(fetch(a.sc.fx, a.sc.cs, a.sc.client, a.sc.ctls, a.sc.app, a.sc.fetched));
  REQUIRE(a.sc.fx.run_until([&] { return a.sc.server.running() == 1; }));
  a.sc.stop_server();
  REQUIRE(a.sc.fx.run_until([&] { return !a.sc.app.goaways.empty(); }, time::milliseconds(20)));
  REQUIRE(a.sc.fx.run_until([&] { return a.sc.served; }, time::seconds(4)));
  CHECK_EQ(a.answer().status, 200u);
  CHECK_EQ(a.sc.stats.drain_closes, 0u);
}
