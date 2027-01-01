// http3::server (server.hpp) over the simulator's datagram network and the executor's
// timers, QUIC's handshake from quic's test double (fake_tls), against the HTTP/3 test
// client (vtr/http3/testing/client.hpp): each handler kind (buffered, awaited, pulling,
// streaming, mixed), the head's fields, a throwing handler, a refused response buffer, a
// peer's reset of a running request, the server's stop with a handler running, and pages
// over a lossy, reordering link from fixed seeds.
#include <new>
#include <optional>
#include <string>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/testing/panics.hpp>

#include "http3_server_scenario.hpp"

using namespace http3_server_scenario;

TEST_CASE("http3 server: a buffered handler's answer, its fields lowercased, over QUIC") {
  buffered_handler h;
  scenario<buffered_handler> sc(h, {.latency = time::milliseconds(5)}, 1,
                                h3::server_config{.server_name = "vtr"});
  sc.app.requests.push_back(get("/a?b=1"));
  REQUIRE(sc.run());
  const auto& x = sc.app.requests[0];
  CHECK(x.done);
  CHECK_EQ(x.status, 200u);
  CHECK_EQ(x.response_body, std::string("/a?b=1"));
  CHECK_EQ(x.field("x-path"), std::string("/a"));
  CHECK_EQ(x.field("content-type"), std::string("text/plain"));
  CHECK_EQ(x.field("content-length"), std::string("6"));
  CHECK_EQ(x.field("server"), std::string("vtr"));
  CHECK_EQ(sc.stats.requests, 1u);
  CHECK_EQ(sc.stats.responses, 1u);
  CHECK_EQ(sc.stats.connections, 1u);
}

TEST_CASE("http3 server: a serve's watch reads each connection after its turn, from its "
          "handshake to its confirmation") {
  buffered_handler h;
  turn_log watch;
  scenario<buffered_handler> sc(h, {.latency = time::milliseconds(5)}, 1, {}, &watch);
  sc.app.requests.push_back(get("/a"));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 200u);
  CHECK(watch.turns >= 3);
  CHECK(watch.handshaking >= 1); // the turn after the client's first Initial
  CHECK(watch.confirmed >= 1);
  CHECK(watch.handshaking + watch.confirmed <= watch.turns);
  CHECK_EQ(sc.stats.connections, 1u);
}

TEST_CASE("http3 server: whom a watch refuses at the end of the handshake has no request run") {
  for (const bool refuses : {false, true}) {
    buffered_handler h;
    turn_log none;
    no_room full;
    scenario<buffered_handler> sc(h, {.latency = time::milliseconds(5)}, 1, {},
                                  refuses ? nullptr : &none, &full);
    full.its = sc.srv->slots[0];
    sc.app.at_once = true; // the request comes with the client's Finished
    sc.app.requests.push_back(get("/a"));
    REQUIRE(sc.run());
    CHECK_EQ(full.refused, refuses ? 1u : 0u);
    CHECK_EQ(sc.stats.requests, refuses ? 0u : 1u);
    CHECK_EQ(sc.stats.connections, refuses ? 0u : 1u);
    CHECK_EQ(sc.app.requests[0].status, refuses ? 0u : 200u);
    CHECK_EQ(sc.client.close_reason().code ==
                 static_cast<std::uint64_t>(quic::transport_error::connection_refused),
             refuses);
  }
}

TEST_CASE("http3 server: awaited handlers run as tasks, a fast one answered past a slow one") {
  awaited_handler h{nullptr, time::milliseconds(300)};
  scenario<awaited_handler> sc(h);
  h.ex = &sc.fx.ex;
  sc.app.requests.push_back(get("/slow"));
  sc.app.requests.push_back(get("/fast"));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].response_body, std::string("/slow"));
  CHECK_EQ(sc.app.requests[1].response_body, std::string("/fast"));
  CHECK_EQ(h.started, 2u);
  CHECK_EQ(h.finished, 2u);
  CHECK_EQ(sc.stats.running_peak, 2u); // both at once
  CHECK_EQ(sc.server.running(), 0u);
}

namespace {

// Pulling: reads the body through request::streamed_body and answers its length.
struct pulling_handler {
  static constexpr bool pulls_body = true;
  std::size_t pulled = 0;
  bool had_stream = false;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    std::string got;
    if (http::body_stream* body = rq.streamed_body()) {
      had_stream = true;
      for (;;) {
        auto piece = co_await body->read();
        if (!piece || piece->empty())
          break;
        got.append(reinterpret_cast<const char*>(piece->data()), piece->size());
      }
    }
    pulled = got.size();
    (void)rs.write(got);
  }
};

} // namespace

TEST_CASE("http3 server: a pulling handler reads a declared body through streamed_body") {
  pulling_handler h;
  scenario<pulling_handler> sc(h);
  h3::testing::exchange x = get("/up");
  x.method = "POST";
  x.body = std::string(3000, 'p');
  x.fields = {{"content-length", "3000"}};
  sc.app.requests.push_back(x);
  REQUIRE(sc.run());
  CHECK(h.had_stream);
  CHECK_EQ(h.pulled, 3000u);
  CHECK_EQ(sc.app.requests[0].response_body.size(), 3000u);
}

namespace {

// Pulling piece by piece: the octets and pieces read, how much of its request the client
// still held when the first piece came, and how the body ended. With `stall`, it waits for
// its stop after the first piece; with `answer_at_once`, it answers before reading.
struct piece_handler {
  static constexpr bool pulls_body = true;
  const h3::testing::client* app = nullptr;
  exec::executor* ex = nullptr;
  bool stall = false, answer_at_once = false;
  std::size_t pulled = 0, pieces = 0, unsent_at_first = 0;
  std::optional<io::error> failed;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    http::body_stream* body = answer_at_once ? nullptr : rq.streamed_body();
    while (body != nullptr) {
      auto piece = co_await body->read();
      if (!piece) {
        failed = piece.error();
        break;
      }
      if (piece->empty())
        break;
      if (pieces++ == 0)
        unsent_at_first = app->unsent();
      pulled += piece->size();
      if (stall) {
        co_await io::pause_until(*ex, ex->now() + time::seconds(3600), rq.stop());
        break;
      }
    }
    (void)rs.write(std::to_string(pulled));
  }
};

h3::testing::exchange post(std::size_t size) {
  h3::testing::exchange x = get("/up");
  x.method = "POST";
  x.body = std::string(size, 'b');
  return x;
}

} // namespace

TEST_CASE("http3 server: a pulled body past the stream's credit is read as it arrives") {
  piece_handler h;
  scenario<piece_handler> sc(h);
  h.app = &sc.app;
  const std::size_t size = 40000;
  REQUIRE(size > 4 * stream_window); // the client cannot send it without more credit
  sc.app.requests.push_back(post(size));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 200u);
  CHECK_EQ(sc.app.requests[0].response_body, std::to_string(size));
  CHECK_EQ(h.pulled, size);
  CHECK(h.pieces > 1);
  CHECK(h.unsent_at_first > 0); // the first piece came while the client still held the rest
  CHECK(!h.failed);
}

TEST_CASE("http3 server: a handler that stops reading its body holds the client back") {
  piece_handler h;
  h.stall = true;
  scenario<piece_handler> sc(h);
  h.app = &sc.app;
  h.ex = &sc.fx.ex;
  const std::size_t size = 64000;
  sc.app.close_when_done = false;
  sc.app.requests.push_back(post(size));
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return h.pieces == 1; }));
  // A second's sends and acknowledgments: the window the read left open, no more.
  (void)sc.fx.run_until([] { return false; }, time::seconds(1));
  CHECK_EQ(h.pieces, 1u);
  CHECK(sc.app.unsent() > size - 4 * stream_window);
  CHECK(!sc.app.requests[0].done);
  sc.fx.stop.request_cancel(); // the handler's stop ends it
  REQUIRE(sc.fx.run_until([&] { return sc.served; }));
  CHECK_EQ(sc.server.running(), 0u);
}

TEST_CASE("http3 server: a pulled body past max_body is answered 413") {
  piece_handler h;
  h3::server_config cfg{};
  cfg.protocol.max_body = 1000;
  scenario<piece_handler> sc(h, {.latency = time::milliseconds(5)}, 1, cfg);
  h.app = &sc.app;
  sc.app.requests.push_back(post(3000));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 413u);
  CHECK(h.failed == io::error::invalid_argument);
  CHECK_EQ(sc.stats.oversized_bodies, 1u);
}

TEST_CASE("http3 server: a pulled body that stops arriving is answered 408") {
  piece_handler h;
  h3::server_config cfg{};
  cfg.read_timeout = time::milliseconds(200);
  scenario<piece_handler> sc(h, {.latency = time::milliseconds(5)}, 1, cfg);
  h.app = &sc.app;
  h3::testing::exchange x = post(100);
  x.open_ended = true; // its stream's end never comes
  sc.app.requests.push_back(x);
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 408u);
  CHECK_EQ(h.pulled, 100u);
  CHECK(h.failed == io::error::timed_out);
  CHECK_EQ(sc.stats.read_timeouts, 1u);
}

TEST_CASE("http3 server: an answer before the body is read stops the client sending it") {
  piece_handler h;
  h.answer_at_once = true;
  scenario<piece_handler> sc(h);
  h.app = &sc.app;
  sc.app.requests.push_back(post(40000));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 200u);
  CHECK_EQ(sc.app.requests[0].response_body, std::string("0"));
  CHECK_EQ(sc.app.requests[0].stop_code, h3::code(h3::error_code::no_error));
}

namespace {

// Streaming: `pieces` writes of `size` octets, then finish (or none, `implicit_end`).
struct streaming_handler {
  std::size_t pieces = 4, size = 100;
  bool implicit_end = false;
  bool last_write = false;
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
    (void)head;
    (void)body;
    out.content_type = "text/event-stream";
    (void)out.add_field("Cache-Control", "no-cache");
    const std::string piece(size, 's');
    for (std::size_t i = 0; i < pieces; ++i) {
      last_write = co_await out.write(piece);
      if (!last_write)
        co_return;
    }
    if (!implicit_end)
      (void)co_await out.finish();
  }
};

} // namespace

TEST_CASE("http3 server: a streaming handler's writes arrive as DATA frames, in order") {
  streaming_handler h;
  scenario<streaming_handler> sc(h);
  sc.app.requests.push_back(get("/events"));
  REQUIRE(sc.run());
  const auto& x = sc.app.requests[0];
  CHECK_EQ(x.status, 200u);
  CHECK_EQ(x.response_body, std::string(400, 's'));
  CHECK_EQ(x.data_frames, 4u);
  CHECK_EQ(x.field("content-type"), std::string("text/event-stream"));
  CHECK_EQ(x.field("cache-control"), std::string("no-cache"));
  CHECK(x.field("content-length").empty());
}

namespace {

// Buffered: the request's trailers back as the body, "name=value;" each.
struct trailer_echo {
  void operator()(const http::request& rq, http::response& rs) {
    std::string text;
    for (const http::field& f : rq.trailers())
      text += std::string(f.name) + "=" + std::string(f.value) + ";";
    (void)rs.write(text);
  }
};

// Streaming: reads the body to its end, then sends the request's trailer count as the body
// and `count` trailers t0..tN (past the inline ones when count is over four) and a
// framing field add_trailer must refuse. `status` 204 makes a response without content.
struct trailer_streamer {
  std::size_t count = 2;
  std::uint16_t status = 200;
  bool refused_length = false;
  std::size_t request_trailers = 99;
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body& body, Out& out) {
    for (;;) {
      auto piece = co_await body.read();
      if (!piece || piece->empty())
        break;
    }
    request_trailers = body.trailers().size();
    out.status = status;
    static constexpr std::string_view names[] = {"t0", "t1", "t2", "t3", "t4", "t5"};
    for (std::size_t i = 0; i < count; ++i)
      (void)out.add_trailer(names[i], "v");
    refused_length = !out.add_trailer("Content-Length", "1");
    if (write_body)
      (void)co_await out.write(std::to_string(request_trailers));
    finished = co_await out.finish();
  }
  bool write_body = true; // false: finish() sends the head
  bool finished = false;  // what finish() returned
};

} // namespace

TEST_CASE("http3 server: a buffered handler is given its request's trailers") {
  trailer_echo h;
  scenario<trailer_echo> sc(h);
  auto x = get("/t");
  x.method = "POST";
  x.body = "body";
  x.trailers = {{"x-checksum", "abc"}, {"x-more", "1"}};
  sc.app.requests.push_back(x);
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 200u);
  CHECK_EQ(sc.app.requests[0].response_body, std::string("x-checksum=abc;x-more=1;"));
}

TEST_CASE("http3 server: a streaming handler's trailers end its response, past the inline ones") {
  trailer_streamer h{.count = 6};
  REQUIRE(h.count > 4); // past response_stream::inline_trailers
  scenario<trailer_streamer> sc(h);
  auto x = get("/t");
  x.method = "POST";
  x.body = "body";
  x.trailers = {{"x-checksum", "abc"}};
  sc.app.requests.push_back(x);
  REQUIRE(sc.run());
  const auto& got = sc.app.requests[0];
  CHECK(got.done);
  CHECK(!got.reset);
  CHECK_EQ(got.status, 200u);
  CHECK_EQ(got.response_body, std::string("1")); // the request's one trailer
  CHECK(h.refused_length);
  CHECK_EQ(got.response_trailers.size(), 6u);
  REQUIRE(got.response_trailers.size() == 6);
  CHECK_EQ(got.response_trailers[0].first, std::string("t0"));
  CHECK_EQ(got.response_trailers[5].first, std::string("t5"));
  CHECK_EQ(got.response_trailers[5].second, std::string("v"));
  CHECK_EQ(got.data_frames, 1u);
}

TEST_CASE("http3 server: a streaming response without content drops its trailers") {
  for (const bool write_body : {true, false}) { // the head sent by a write, or by finish()
    trailer_streamer h{.count = 1, .status = 204};
    h.write_body = write_body;
    scenario<trailer_streamer> sc(h);
    sc.app.requests.push_back(get("/t"));
    REQUIRE(sc.run());
    const auto& got = sc.app.requests[0];
    CHECK(got.done);
    CHECK(!got.reset);
    CHECK_EQ(got.status, 204u);
    CHECK(got.response_trailers.empty());
    CHECK_EQ(h.request_trailers, 0u);
    CHECK(h.finished);
  }
}

namespace {
// Streams the peer it was given ("peer <address>"), or "no peer" when called without one.
struct peer_streamer {
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body&, Out& out) {
    (void)co_await out.write("no peer");
    (void)co_await out.finish();
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body&, Out& out, io::ipv6_address peer) {
    char text[46];
    const std::string line = "peer " + std::string(text, io::format(peer, text));
    (void)co_await out.write(line);
    (void)co_await out.finish();
  }
};
} // namespace

TEST_CASE("http3 server: a streaming handler that asks for the peer gets the QUIC connection's "
          "remote address") {
  peer_streamer h;
  scenario<peer_streamer> sc(h);
  sc.app.requests.push_back(get("/events"));
  REQUIRE(sc.run());
  const auto& x = sc.app.requests[0];
  CHECK_EQ(x.status, 200u);
  REQUIRE(x.response_body.starts_with("peer "));
  CHECK(x.response_body != "peer ::");
}

TEST_CASE("http3 server: a streaming handler that returns without finish is ended for it") {
  streaming_handler h{.pieces = 2, .size = 10, .implicit_end = true};
  scenario<streaming_handler> sc(h);
  sc.app.requests.push_back(get("/events"));
  REQUIRE(sc.run());
  CHECK(!sc.app.requests[0].reset);
  CHECK_EQ(sc.app.requests[0].response_body, std::string(20, 's'));
}

namespace {

// Streaming: the status is the path's number ("/42": 42); "/w..." writes a piece first,
// else nothing is written before the implicit end.
struct status_streamer {
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body&, Out& out) {
    std::string_view path = head.target;
    const bool writes = path.starts_with("/w");
    path.remove_prefix(writes ? 2 : 1);
    out.status = static_cast<std::uint16_t>(std::stoi(std::string(path)));
    if (writes) {
      const bool went = co_await out.write("piece");
      wrote += went ? 1 : 0;
    }
  }
  std::size_t wrote = 0; // writes that succeeded
};

} // namespace

TEST_CASE("http3 server: a streaming handler's status outside 200 to 599 is answered 500") {
  status_streamer h;
  scenario<status_streamer> sc(h);
  for (const char* path : {"/42", "/0", "/100", "/199", "/600", "/w42", "/w100", "/200", "/599"})
    sc.app.requests.push_back(get(path));
  REQUIRE(sc.run());
  const std::uint16_t want[] = {500, 500, 500, 500, 500, 500, 500, 200, 599};
  for (std::size_t i = 0; i < sc.app.requests.size(); ++i) {
    const auto& x = sc.app.requests[i];
    CHECK(x.done);
    CHECK(!x.reset);
    CHECK_EQ(x.status, want[i]);
    CHECK(x.response_body.empty());
  }
  CHECK_EQ(sc.stats.invalid_status, 7u);
  CHECK_EQ(h.wrote, 0u); // the writes after an invalid status fail
}

TEST_CASE("http3 server: a streaming write past the window waits for QUIC to take it") {
  // 64 writes of 4 KiB through an 8 KiB window: each waits for the stream to drain, so the
  // stream's queue never holds the whole body.
  streaming_handler h{.pieces = 64, .size = 4096};
  h3::server_config cfg;
  cfg.write_window = 8192;
  heap_meter meter; // before the scenario: what it holds goes back to it at the scenario's end
  scenario<streaming_handler> sc(h, {.latency = time::milliseconds(5)}, 1, cfg);
  sc.app.requests.push_back(get("/big"));
  sc.fx.memory.take = meter_take;
  sc.fx.memory.give = meter_give;
  sc.fx.memory.ctx = &meter;
  sc.fx.memory.keep_spare = false;
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].response_body.size(), 64u * 4096u);
  CHECK(h.last_write);
  CHECK(meter.peak > 0u);
  CHECK(meter.peak < 64u * 1024u); // never the whole body at once
}

TEST_CASE("http3 server: a streaming write the stream does not take in time resets it") {
  // The link's round trip (10 ms) is past the write timeout (1 ms): the first write past
  // the window gives up, and the client sees a reset, never a cut body taken for whole.
  streaming_handler h{.pieces = 8, .size = 16384};
  h3::server_config cfg;
  cfg.write_window = 4096;
  cfg.write_timeout = time::milliseconds(1);
  scenario<streaming_handler> sc(h, {.latency = time::milliseconds(5)}, 1, cfg);
  sc.app.requests.push_back(get("/slow-reader"));
  REQUIRE(sc.run());
  CHECK(!h.last_write);
  CHECK(sc.app.requests[0].reset);
  CHECK_EQ(sc.app.requests[0].reset_code, h3::code(h3::error_code::internal_error));
  CHECK_EQ(sc.stats.write_timeouts, 1u);
}

namespace {

// Mixed: awaited for every request, streaming for those under /events.
struct mixed_handler {
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    (void)rs.write("plain");
    (void)rq;
    co_return;
  }
  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/events");
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
    (void)head;
    (void)body;
    (void)co_await out.write("streamed");
    (void)co_await out.finish();
  }
};

} // namespace

TEST_CASE("http3 server: a mixed handler streams the requests it claims, awaits the others") {
  mixed_handler h;
  scenario<mixed_handler> sc(h);
  sc.app.requests.push_back(get("/events"));
  sc.app.requests.push_back(get("/page"));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].response_body, std::string("streamed"));
  CHECK(sc.app.requests[0].field("content-length").empty());
  CHECK_EQ(sc.app.requests[1].response_body, std::string("plain"));
  CHECK_EQ(sc.app.requests[1].field("content-length"), std::string("5"));
}

namespace {

// Mixed, not pulling: an awaited request's body as the handler got it (its size), a
// streamed one's read through the reader.
struct mixed_body_handler {
  std::size_t calls = 0;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    ++calls;
    (void)rs.write(std::to_string(rq.body.size()));
    co_return;
  }
  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/events");
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
    (void)head;
    std::size_t n = 0;
    for (;;) {
      auto piece = co_await body.read();
      if (!piece || piece->empty())
        break;
      n += piece->size();
    }
    (void)co_await out.write(std::to_string(n));
    (void)co_await out.finish();
  }
};

} // namespace

TEST_CASE("http3 server: a mixed handler's awaited request is gathered, its streamed one pulled") {
  mixed_body_handler h;
  scenario<mixed_body_handler> sc(h);
  h3::testing::exchange awaited = post(20000), streamed = post(20000);
  streamed.path = "/events";
  sc.app.requests.push_back(awaited);
  sc.app.requests.push_back(streamed);
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].response_body, std::string("20000")); // whole, in rq.body
  CHECK_EQ(sc.app.requests[1].response_body, std::string("20000"));
  CHECK_EQ(h.calls, 1u);
  CHECK_EQ(sc.stats.requests, 2u); // the gathered one counted once
}

TEST_CASE("http3 server: a gathered body past max_body is answered 413 without the handler") {
  mixed_body_handler h;
  h3::server_config cfg{};
  cfg.protocol.max_body = 1000;
  scenario<mixed_body_handler> sc(h, {.latency = time::milliseconds(5)}, 1, cfg);
  sc.app.requests.push_back(post(3000));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 413u);
  CHECK_EQ(h.calls, 0u);
  CHECK_EQ(sc.stats.protocol_answers, 1u);
}

namespace {

struct thrown : std::exception {
  const char* what() const noexcept override { return "thrown"; }
};

// Throws for /throw; with `answers`, answers its failures 503 with a body.
struct throwing_handler {
  std::size_t failures = 0;
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/throw")
      throw thrown{};
    (void)rs.write("ok");
  }
  void on_failure(const http::request_head&, const std::exception* what) noexcept {
    failures += what != nullptr ? 1 : 0;
  }
  void failure_response(const http::request_head&, const std::exception*,
                        http::response& rs) noexcept {
    rs.status = 503;
    (void)rs.write("answered");
  }
};

} // namespace

TEST_CASE("http3 server: a handler that throws is answered by its failure_response") {
  throwing_handler h;
  scenario<throwing_handler> sc(h);
  sc.app.requests.push_back(get("/throw"));
  sc.app.requests.push_back(get("/fine"));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 503u);
  CHECK_EQ(sc.app.requests[0].response_body, std::string("answered"));
  CHECK_EQ(sc.app.requests[1].response_body, std::string("ok"));
  CHECK_EQ(h.failures, 1u);
  CHECK_EQ(sc.stats.handler_failures, 1u);
}

namespace {
struct no_memory_handler {
  void operator()(const http::request&, http::response&) { throw std::bad_alloc(); }
};
} // namespace

TEST_CASE("http3 server: a handler's std::bad_alloc ends the program, with no answer to it") {
  CHECK(vtr::testing::panics_saying("out of memory: operator new", [] {
    no_memory_handler h;
    scenario<no_memory_handler> sc(h);
    sc.app.requests.push_back(get("/"));
    (void)sc.run();
  }));
}

namespace {

// Streams a head and a piece, then throws.
struct stream_throwing {
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
    (void)body;
    if (head.target == "/before")
      throw thrown{};
    (void)co_await out.write("part");
    throw thrown{};
  }
};

} // namespace

TEST_CASE("http3 server: a streaming failure before the head is a 500, after it a reset") {
  stream_throwing h;
  scenario<stream_throwing> sc(h);
  sc.app.requests.push_back(get("/before"));
  sc.app.requests.push_back(get("/after"));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 500u);
  CHECK(!sc.app.requests[0].reset);
  CHECK(sc.app.requests[1].reset);
  CHECK_EQ(sc.app.requests[1].reset_code, h3::code(h3::error_code::internal_error));
  CHECK_EQ(sc.stats.handler_failures, 2u);
}

namespace {

// Takes every buffer of `pool` (32), into the vector returned.
std::vector<vtr::lease> drain(buffer_pool& pool) {
  std::vector<vtr::lease> held;
  for (int i = 0; i < 64; ++i) { // bounded: a pool that does not run dry fails the REQUIRE
    vtr::lease taken = pool.try_acquire();
    if (taken.empty())
      break;
    held.push_back(std::move(taken));
  }
  return held;
}

} // namespace

TEST_CASE("http3 server: a request its connection answers itself counts in protocol_answers") {
  buffered_handler h;
  scenario<buffered_handler> sc(h);
  h3::testing::exchange big = get("/big");
  const std::string value(17000, 'v');
  REQUIRE(value.size() > h3::config{}.max_field_section_size);
  big.fields = {{"x-big", value}};
  sc.app.requests.push_back(get("/"));
  sc.app.requests.push_back(big);
  sc.app.close_when_done = false; // counted while the connection lives, not at its end
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done && sc.app.requests[1].done; }));
  const std::uint64_t turns = sc.dstats.turns;
  // Later turns (the server's PING and the client's acknowledgment) add nothing more.
  poke(sc);
  REQUIRE(sc.fx.run_until([&] { return sc.dstats.turns > turns + 1; }));
  CHECK_EQ(sc.app.requests[0].status, 200u);
  CHECK_EQ(sc.app.requests[1].status, 431u);
  CHECK_EQ(sc.server.sessions(), 1u);
  CHECK_EQ(sc.stats.requests, 1u); // the handler saw the first alone
  CHECK_EQ(sc.stats.protocol_answers, 1u);
}

TEST_CASE("http3 server: no response buffer is answered 503 at once, buffered") {
  buffered_handler h;
  scenario<buffered_handler> sc(h);
  const std::vector<vtr::lease> held = drain(sc.fx.responses);
  REQUIRE(held.size() == 32u);
  sc.app.requests.push_back(get("/"));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 503u);
  CHECK_EQ(sc.stats.no_response_buffer, 1u);
}

TEST_CASE("http3 server: no response buffer is answered 503 at once, awaited") {
  awaited_handler h{nullptr, time::milliseconds(1)};
  scenario<awaited_handler> sc(h);
  h.ex = &sc.fx.ex;
  const std::vector<vtr::lease> held = drain(sc.fx.responses);
  REQUIRE(held.size() == 32u);
  sc.app.requests.push_back(get("/"));
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 503u);
  CHECK_EQ(h.started, 0u); // never called
  CHECK_EQ(sc.stats.no_response_buffer, 1u);
  CHECK_EQ(sc.server.running(), 0u);
}

TEST_CASE("http3 server: a handler task's frame refused is answered 503 at once, the next "
          "served") {
  awaited_handler h{nullptr, time::milliseconds(1)};
  scenario<awaited_handler, testing::counting_frames> sc(h);
  h.ex = &sc.fx.ex;
  sc.frames.refusals = 1; // the first task's frame
  const std::size_t responses_free = sc.fx.responses.available();
  sc.app.requests.push_back(get("/a"));
  sc.app.close_when_done = false;
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }));
  CHECK_EQ(sc.app.requests[0].status, 503u);
  CHECK_EQ(h.started, 0u); // never called
  CHECK_EQ(sc.stats.no_frame, 1u);
  CHECK_EQ(sc.frames.refused, 1u);
  CHECK_EQ(sc.server.running(), 0u);
  CHECK_EQ(sc.fx.responses.available(), responses_free); // its response buffer went back
  // The next request, on the same connection, has its frame and its answer.
  sc.app.requests.push_back(get("/b"));
  sc.app.close_when_done = true;
  REQUIRE(sc.fx.run_until([&] { return sc.fetched; }));
  CHECK_EQ(sc.app.requests[1].status, 200u);
  CHECK_EQ(sc.app.requests[1].response_body, std::string("/b"));
  CHECK_EQ(sc.stats.no_frame, 1u);
  CHECK_EQ(sc.frames.allocations, 1u);
  CHECK_EQ(sc.frames.in_use(), 0u);
}

namespace {

// Awaited: waits until its stop, counting the stops seen.
struct waiting_handler {
  exec::executor* ex;
  std::size_t stopped = 0;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    co_await io::pause_until(*ex, ex->now() + time::seconds(3600), rq.stop());
    stopped += rq.stop().requested() ? 1 : 0;
    (void)rs.write("late");
  }
};

} // namespace

TEST_CASE("http3 server: the peer's reset of a running request stops its handler") {
  waiting_handler h{nullptr};
  scenario<waiting_handler> sc(h);
  h.ex = &sc.fx.ex;
  sc.app.close_when_done = false;
  sc.app.requests.push_back(get("/wait"));
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 1; }));
  (void)sc.client.stop_sending(0, h3::code(h3::error_code::request_cancelled));
  (void)sc.client.reset_stream(0, h3::code(h3::error_code::request_cancelled));
  REQUIRE(sc.fx.run_until([&] { return h.stopped == 1 && sc.server.running() == 0; }));
  CHECK_EQ(sc.stats.peer_resets, 1u);
  CHECK_EQ(sc.server.sessions(), 1u); // the connection goes on
}

TEST_CASE("http3 server: its stop ends every running handler, then serve returns") {
  waiting_handler h{nullptr};
  scenario<waiting_handler> sc(h);
  h.ex = &sc.fx.ex;
  sc.app.close_when_done = false;
  sc.app.requests.push_back(get("/wait"));
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 1; }));
  sc.fx.stop.request_cancel();
  REQUIRE(sc.fx.run_until([&] { return sc.served; }));
  CHECK_EQ(h.stopped, 1u);
  CHECK_EQ(sc.server.running(), 0u);
  CHECK_EQ(sc.server.sessions(), 0u);
}

namespace {

// Writes its path, then answers "/304" with 304: the body a GET's handler writes, which a
// HEAD's response and a 304 carry none of.
struct head_or_304_handler {
  void operator()(const http::request& rq, http::response& rs) {
    (void)rs.write(rq.target());
    if (rq.path() == "/304")
      rs.status = 304;
  }
};

} // namespace

// A response without content (a HEAD's, a 304) is its head alone, whatever the handler
// wrote: the head ends the stream, and the body is dropped, never a reset.
TEST_CASE("http3 server: a HEAD answered by a handler that writes a body, and a 304 with "
          "one, are their heads alone, never a reset") {
  head_or_304_handler h;
  scenario<head_or_304_handler> sc(h);
  h3::testing::exchange head = get("/page");
  head.method = "HEAD";
  sc.app.requests.push_back(head);
  sc.app.requests.push_back(get("/304"));
  REQUIRE(sc.run());
  for (const auto& x : sc.app.requests) {
    CHECK(x.done);
    CHECK(!x.reset);
    CHECK_EQ(x.reset_code, 0u);
    CHECK_EQ(x.response_body, std::string());
  }
  CHECK_EQ(sc.app.requests[0].status, 200u);
  CHECK_EQ(sc.app.requests[0].field("content-length"), std::string("5"));
  CHECK_EQ(sc.app.requests[1].status, 304u);
}

namespace {

// Declares 12 bytes and writes none, as a handler that skips the body of a HEAD.
struct declares_only {
  vtr::task<void> stream(const http::request_head&, auto&, auto& out) {
    out.content_length = 12;
    ended = co_await out.finish();
  }
  bool ended = false;
};

} // namespace

TEST_CASE("http3 server: a streamed HEAD declares the length that its handler gave, and a GET "
          "whose handler writes less is reset") {
  declares_only h;
  {
    scenario<declares_only> sc(h);
    h3::testing::exchange head = get("/page");
    head.method = "HEAD";
    sc.app.requests.push_back(head);
    REQUIRE(sc.run());
    CHECK(!sc.app.requests[0].reset);
    CHECK_EQ(sc.app.requests[0].field("content-length"), std::string("12"));
    CHECK(h.ended);
  }
  scenario<declares_only> sc(h);
  sc.app.requests.push_back(get("/page"));
  (void)sc.run();
  CHECK(sc.app.requests[0].reset);
  CHECK(!h.ended);
}

TEST_CASE("http3 server: pages over a lossy, reordering link, fixed seeds") {
  for (std::uint64_t seed : {2u, 5u, 9u}) {
    streaming_handler h{.pieces = 8, .size = 1000};
    scenario<streaming_handler> sc(h,
                                   {.latency = time::milliseconds(10),
                                    .jitter = time::milliseconds(8),
                                    .loss = 0.1,
                                    .duplicate = 0.05},
                                   seed);
    for (int i = 0; i < 4; ++i)
      sc.app.requests.push_back(get("/p" + std::to_string(i)));
    REQUIRE(sc.run());
    for (const auto& x : sc.app.requests) {
      CHECK_EQ(x.status, 200u);
      CHECK_EQ(x.response_body.size(), 8000u);
    }
  }
}
