// The end of an HTTP/2 connection with two signals (server_connection::run(ending, cut)): at the
// first no new stream and the streaming handlers stopped, at the second the others. Over
// simulated streams with a virtual clock and a raw client (pumped_peer.hpp). The end with one
// signal is in http2_streaming_test.cpp and http2_awaited_test.cpp.
#include "pumped_peer.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// Paths under /s/ are streamed: /s/events writes "hello", then waits a minute or until its stop;
// /s/flood writes 1,000 bytes `flood_pieces` times without ever waiting for anything but its
// writes. The others are awaited: /wait takes three seconds and answers "whole", or "stopped"
// when its stop came first; /body answers how many bytes the body had, which it pulls with a
// pause after each piece where the handler `Pulls`.
template <bool Pulls>
struct ending_h {
  static constexpr bool pulls_body = Pulls;
  static constexpr int flood_pieces = 20000;
  exec::executor* ex = nullptr;
  int calls = 0, stopped = 0, began_stopped = 0;
  int streams_begun = 0, streams_stopped = 0, streams_ended = 0;
  int flooded = 0; // pieces that /s/flood has written

  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/s/");
  }
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    ++calls;
    if (rq.stop().requested())
      ++began_stopped;
    if (rq.path() == "/wait") {
      const auto slept = co_await ex->sleep_for(seconds(3), rq.stop());
      if (!slept)
        ++stopped;
      (void)rs.write(slept ? "whole" : "stopped");
      co_return;
    }
    std::uint64_t n = rq.body.size();
    if (http::body_stream* body = rq.streamed_body(); body != nullptr) {
      for (;;) {
        const auto piece = co_await body->read();
        if (!piece || piece->empty())
          break;
        n += piece->size();
        (void)co_await ex->sleep_for(milliseconds(2));
      }
    }
    (void)rs.write_number(n);
  }
  vtr::task<void> stream(const http::request_head& head, auto&, auto& out) {
    ++streams_begun;
    if (head.target == "/s/flood") {
      const std::string piece(1000, 'f');
      while (flooded < flood_pieces) {
        (void)co_await out.write(piece);
        if (!co_await out.flush())
          break;
        ++flooded;
      }
    } else {
      (void)co_await out.write(std::string_view("hello"));
      (void)co_await out.flush();
      const auto slept = co_await ex->sleep_for(seconds(60), out.stop());
      if (!slept)
        ++streams_stopped;
    }
    ++streams_ended;
  }
};

// Answers at once: no task of its own, so no stop.
struct plain_h {
  exec::executor* ex = nullptr;
  void operator()(const http::request&, http::response& rs) { (void)rs.write("plain"); }
};

// A connection served with the two signals, and the raw client on it.
template <class H, std::size_t ConnBuffer = 16384>
struct ending_fixture : stream_fixture<H, ConnBuffer> {
  io::cancel_source ending, cut;
  bool over = false; // run() has returned

  // Puts the raw client on a served connection; it offers the windows of `offers`.
  void connect_apart(http2::config offers = {}) {
    auto [ours, server] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
    this->ex.spawn(serve_apart(std::move(server), *this));
    this->client.emplace(std::move(ours));
    this->peer.emplace(*this->client, http2::role::client, offers);
    this->st.peer = &*this->peer;
  }
  static task<void> serve_apart(sim::legacy::stream s, ending_fixture& f) {
    alloc::arena_memory memory{};
    http2::server_connection<sim::legacy::stream, exec::executor, H> c(
        s, f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats, memory);
    co_await c.run(f.ending.token(), f.cut.token());
    f.over = true;
  }
  static task<void> sleep(exec::executor& ex, duration d) { (void)co_await ex.sleep_for(d); }
  void pass(duration d) { REQUIRE(this->run(sleep(this->ex, d))); }

  ~ending_fixture() { // before the two sources go
    ending.request_cancel();
    cut.request_cancel();
    this->pump_stop.request_cancel();
    this->run_until([this] { return this->ex.stats().live_tasks == 0; }, seconds(60));
  }
};

} // namespace

TEST_CASE("h2 ending: an open request is answered in full after `ending`, and every stream up to "
          "the last number is answered or refused") {
  ending_fixture<ending_h<false>> f;
  f.connect_apart();
  f.start();
  peer_stream& wait = open(f.st, "GET", "/wait", 0);
  REQUIRE(f.until([&] { return f.h.calls == 1; }));
  const instant asked = f.w.now();
  f.ending.request_cancel();
  peer_stream& late = open(f.st, "GET", "/wait", 0); // on its way while the GOAWAY is
  REQUIRE(f.until([&] { return late.ended; }));
  CHECK(late.reset);
  CHECK(late.code == http2::error_code::refused_stream);
  CHECK(f.w.now() - asked < seconds(1));
  CHECK(!wait.ended);
  REQUIRE(f.until([&] { return f.over; }));
  CHECK_EQ(wait.status, 200);
  CHECK_EQ(text(wait), "whole");
  CHECK_EQ(f.h.stopped, 0);
  CHECK_EQ(f.h.calls, 1);
  CHECK_EQ(f.sstats.refused_stopping, 1u);
  REQUIRE(f.st.last_numbers.size() == 2u);
  CHECK_EQ(f.st.last_numbers[0], (1u << 31) - 1); // first the highest: nothing is lost unsaid
  CHECK_EQ(f.st.last_numbers[1], late.id);
  // The three seconds of the handler, and the close: no other wait.
  CHECK(f.w.now() - asked >= seconds(3));
  CHECK(f.w.now() - asked < seconds(5));
}

TEST_CASE("h2 ending: `cut` stops the handler that `ending` left running, and its answer is sent") {
  ending_fixture<ending_h<false>> f;
  f.connect_apart();
  f.start();
  peer_stream& wait = open(f.st, "GET", "/wait", 0);
  REQUIRE(f.until([&] { return f.h.calls == 1; }));
  f.ending.request_cancel();
  f.pass(seconds(1));
  CHECK_EQ(f.h.stopped, 0);
  const instant cut = f.w.now();
  f.cut.request_cancel();
  REQUIRE(f.until([&] { return wait.ended; }));
  CHECK_EQ(f.h.stopped, 1);
  CHECK_EQ(text(wait), "stopped");
  CHECK(f.w.now() - cut < milliseconds(100));
  REQUIRE(f.until([&] { return f.over; }));
}

TEST_CASE("h2 ending: a stream without an end of its own stops at `ending`, and the request beside "
          "it goes on") {
  ending_fixture<ending_h<false>> f;
  f.connect_apart();
  f.start();
  peer_stream& events = open(f.st, "GET", "/s/events", 0);
  peer_stream& wait = open(f.st, "GET", "/wait", 0);
  REQUIRE(f.until([&] { return text(events) == "hello" && f.h.calls == 1; }));
  const instant asked = f.w.now();
  f.ending.request_cancel();
  REQUIRE(f.until([&] { return events.ended; }));
  CHECK(f.w.now() - asked < milliseconds(100));
  CHECK_EQ(f.h.streams_stopped, 1);
  CHECK(events.reset); // the client is told that the body was cut short
  CHECK(!wait.ended);
  REQUIRE(f.until([&] { return wait.ended; }));
  CHECK_EQ(text(wait), "whole");
  REQUIRE(f.until([&] { return f.over; }));
}

TEST_CASE("h2 ending: a handler that writes without a pause is stopped at `ending` too") {
  ending_fixture<ending_h<false>> f;
  http2::config wide; // the client's windows never close
  wide.initial_window_size = http2::max_window;
  wide.connection_window = http2::max_window;
  // Each write waits for the client to read, and the handler has written again by then: the
  // server's output is never empty.
  f.stream_cfg.capacity = 1000;
  f.connect_apart(wide);
  f.start();
  peer_stream& flood = open(f.st, "GET", "/s/flood", 0);
  REQUIRE(f.until([&] { return f.h.flooded > 100; }));
  const int before = f.h.flooded;
  f.ending.request_cancel();
  REQUIRE(f.until([&] { return f.h.streams_ended == 1; }));
  CHECK(f.h.flooded < before + 100);
  CHECK(f.h.flooded < f.h.flood_pieces);
  REQUIRE(f.until([&] { return f.over; }));
  CHECK(flood.ended);
}

TEST_CASE("h2 ending: a request whose body is still arriving at `ending` is served, and one that "
          "is complete after `cut` begins with its stop requested") {
  ending_fixture<ending_h<false>> f;
  f.connect_apart();
  f.start();
  peer_stream& first = open(f.st, "POST", "/body", 1000);
  first.stop_at = 500;
  peer_stream& second = open(f.st, "POST", "/body", 2000);
  second.stop_at = 500;
  REQUIRE(f.until([&] { return f.sstats.requests == 2; }));
  f.ending.request_cancel();
  f.pass(milliseconds(100));
  CHECK_EQ(f.h.calls, 0);
  first.stop_at = first.size;
  f.st.wake();
  REQUIRE(f.until([&] { return first.ended; }));
  CHECK_EQ(text(first), "1000");
  CHECK_EQ(f.h.began_stopped, 0);
  f.cut.request_cancel();
  second.stop_at = second.size;
  f.st.wake();
  REQUIRE(f.until([&] { return second.ended; }));
  CHECK_EQ(text(second), "2000");
  CHECK_EQ(f.h.began_stopped, 1);
  REQUIRE(f.until([&] { return f.over; }));
}

TEST_CASE("h2 ending: a pulled body that waits for room at `ending` arrives whole") {
  // 8 KB buffers: five hold 40 KB, and the client sends 60,000 bytes before it has read our
  // SETTINGS, so that some of them are parked.
  ending_fixture<ending_h<true>, 8192> f;
  f.connect_apart();
  raw_peer& p = *f.peer;
  p.used += p.c.write_control(p.spare());
  peer_stream& post = open(f.st, "POST", "/body", 60000);
  write_bodies(f.st);
  CHECK(post.end_sent);
  f.start();
  REQUIRE(f.until([&] { return f.sstats.parked == 1; }));
  f.ending.request_cancel();
  REQUIRE(f.until([&] { return post.ended; }));
  CHECK_EQ(text(post), "60000");
  CHECK_EQ(f.sstats.parked_resets, 0u);
  REQUIRE(f.until([&] { return f.over; }));
}

TEST_CASE("h2 ending: a handler that answers at once ends with the two signals as with one") {
  ending_fixture<plain_h> f;
  f.connect_apart();
  f.start();
  peer_stream& get = open(f.st, "GET", "/", 0);
  REQUIRE(f.until([&] { return get.ended; }));
  CHECK_EQ(text(get), "plain");
  f.ending.request_cancel();
  REQUIRE(f.until([&] { return f.over; }));
  REQUIRE(f.st.last_numbers.size() == 2u);
  CHECK_EQ(f.st.last_numbers[1], get.id);
}
