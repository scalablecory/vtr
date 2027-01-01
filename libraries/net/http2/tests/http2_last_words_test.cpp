// What a stopped server still sends, and until when: a handler's last word with every level, a
// response that the stop finds in the middle of a write, a writer without an end, and a client
// whose windows stay shut. Also how long a writer stands in line while nobody is stopped, and what
// a stream gives back when its response has gone. Over simulated streams with a virtual clock and a
// raw client (pumped_peer.hpp); random writers and stops are in http2_rooms_random_test.cpp.
#include "ending_fixture.hpp"
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vtr/coro/when_all.hpp>
#include <vtr/http/room.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// The pages. What each does stands beside its path.
struct words_site {
  exec::executor* ex = nullptr;
  int returned = 0;
  int written = 0;  // writes of lines() that have returned
  int turns = 0;    // pieces that an endless page wrote
  bool said = true; // what the last write or flush answered
  io::write_level level = io::more;
  duration longest{}; // that a write waited

  bool streams(const http::request_head& head) const noexcept { return head.target != "/buffered"; }
  // /buffered: 3,000 bytes, in one answer.
  task<void> operator()(const http::request&, http::response& rs) {
    (void)rs.write(std::string(3000, 'x'));
    ++returned;
    co_return;
  }

  task<void> lines(auto& out, char letter, int count, std::size_t size) {
    for (int i = 0; i < count; ++i) {
      const instant before = ex->now();
      const bool taken = co_await out.write(std::string(size, letter), level);
      said = said && taken;
      ++written;
      longest = std::max(longest, ex->now() - before);
    }
  }

  task<void> comes_later(auto& out) {
    for (int i = 0; i < turns; ++i)
      co_await ex->yield();
    (void)co_await out.write(std::string(100, 'b'), io::write);
  }

  task<void> stream(const http::request_head& head, auto&, auto& out) {
    const std::string_view path = head.target;
    if (path == "/last-word") { // 3,000 bytes, and one when it is stopped
      (void)co_await out.write(std::string(3000, 'x'));
      (void)co_await ex->sleep_for(seconds(60), out.stop());
      said = co_await out.write(std::string_view("bye"), level);
    } else if (path == "/long") { // more than a buffer, in one write
      said = co_await out.write(std::string(200'000, 'x'), level);
    } else if (path == "/endless") { // does not listen to its stop
      while (said && turns < 100'000) {
        said = co_await out.write(std::string(1000, 'e'), level);
        ++turns;
      }
    } else if (path == "/late-head") { // begins when half of a write_timeout has passed
      (void)co_await ex->sleep_for(seconds(60), out.stop());
      (void)co_await ex->sleep_for(seconds(20));
      said = co_await out.write(std::string(3000, 'x'));
    } else if (path == "/three") { // three writers, each with two full buffers
      co_await when_all(lines(out, 'a', 2, 65'536), lines(out, 'b', 2, 65'536),
                        lines(out, 'c', 2, 65'536));
    } else if (path == "/crossed") { // a second writer comes `turns` rounds after the first
      (void)co_await out.flush();
      co_await when_all(lines(out, 'a', 1, 100), comes_later(out));
    } else if (path == "/trailed") { // trailers of 20,000 bytes, and a wait after the end
      (void)co_await out.write(std::string_view("text"));
      for (int i = 0; i < 20; ++i)
        (void)out.add_trailer("x-" + std::to_string(i), std::string(100, 't'));
      said = co_await out.finish();
      (void)co_await ex->sleep_for(seconds(1));
    } else if (path == "/events") { // a line each 10 ms
      for (int i = 0; i < 20; ++i) {
        (void)co_await out.write(std::string_view("line\n"));
        (void)co_await ex->sleep_for(milliseconds(10));
      }
    }
    ++returned;
  }
};

// Writes in rooms, and does not listen to its stop.
struct rooms_site {
  exec::executor* ex = nullptr;
  int returned = 0, turns = 0;
  task<void> stream(const http::request_head&, auto&, http::room_stream auto& out) {
    while (turns < 100'000) {
      auto buf = co_await out.send_room();
      if (!buf)
        break;
      http::slice piece = buf.slice(0, 1000);
      std::memset(piece.bytes().data(), 'r', 1000);
      out.write(std::move(piece));
      ++turns;
    }
    ++returned;
  }
};

// Fails after `pause`, before it has written anything, and has a page of `size` bytes for that.
struct refusing_site {
  exec::executor* ex = nullptr;
  std::size_t size = 30;
  duration pause{};
  task<void> stream(const http::request_head&, auto&, auto&) {
    (void)co_await ex->sleep_for(pause);
    throw std::runtime_error("planted");
  }
  void refusal_response(const http::request_head*, std::string_view, http::response& rs) noexcept {
    (void)rs.write(std::string(size, 'n'));
  }
};

http2::config window_of(std::uint32_t bytes) {
  http2::config offers;
  offers.initial_window_size = bytes;
  return offers;
}

// Sends a PING each second, as a client does that is there and reads nothing.
task<void> pings(exec::executor& ex, pump_state& st, io::cancel_token stop) {
  while (!stop.requested()) {
    const std::byte opaque[8]{};
    st.peer->used += http2::write_ping(st.peer->spare().data(), opaque, false);
    st.wake();
    (void)co_await ex.sleep_for(seconds(1), stop);
  }
}

// A server with the default limits, and a client whose windows are shut after `window` bytes.
struct shut_twin : ending_fixture<words_site> {
  io::cancel_source quiet;
  explicit shut_twin(std::uint32_t window) {
    connect_apart(window_of(window));
    st.keeps_shut = true;
    start();
    ex.spawn(pings(ex, st, quiet.token()));
  }
  ~shut_twin() { quiet.request_cancel(); }
};

} // namespace

TEST_CASE("h2 last words: what a handler writes after its stop arrives, with every level and every "
          "window") {
  for (const std::uint32_t window : {65'535u, 1000u})
    for (const io::write_level level : {io::more, io::write, io::flush})
      for (const bool apart : {true, false}) {
        ending_fixture<words_site> f;
        f.h.level = level;
        f.stream_cfg.latency = milliseconds(10);
        if (apart) {
          f.connect_apart(window_of(window));
        } else {
          f.connect();
          f.peer.emplace(*f.client, http2::role::client, window_of(window));
          f.st.peer = &*f.peer;
        }
        f.start();
        peer_stream& s = open(f.st, "GET", "/last-word", 0);
        REQUIRE(f.until([&] { return !s.got.empty(); }));
        (apart ? f.ending : f.stop).request_cancel();
        REQUIRE(f.until([&] { return s.ended; }));
        CHECK(!s.reset);
        CHECK(f.h.said);
        CHECK_EQ(s.got, std::string(3000, 'x') + "bye");
      }
}

TEST_CASE("h2 last words: a stop in the middle of a write cuts nothing of it") {
  for (const io::write_level level : {io::more, io::write, io::flush}) {
    ending_fixture<words_site> f;
    f.h.level = level;
    f.stream_cfg.latency = milliseconds(1);
    f.connect_apart(window_of(1000));
    f.start();
    peer_stream& s = open(f.st, "GET", "/long", 0);
    REQUIRE(f.until([&] { return s.got.size() > 5000; }));
    CHECK_EQ(f.h.returned, 0);
    f.ending.request_cancel();
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK(f.h.said);
    CHECK_EQ(s.got.size(), 200'000u);
    CHECK_EQ(f.sstats.stop_timeouts, 0u);
  }
}

TEST_CASE("h2 last words: a writer without an end is reset a write_timeout after the stop, and "
          "the client is told of the stop at once") {
  for (const io::write_level level : {io::more, io::write, io::flush}) {
    ending_fixture<words_site> f;
    f.h.level = level;
    f.scfg.write_timeout = milliseconds(200);
    f.stream_cfg.latency = milliseconds(1);
    f.connect_apart();
    f.start();
    peer_stream& s = open(f.st, "GET", "/endless", 0);
    REQUIRE(f.until([&] { return s.got.size() > 50'000; }));
    const instant asked = f.w.now();
    f.ending.request_cancel();
    f.pass(milliseconds(100));
    CHECK(!s.ended);
    CHECK_EQ(f.st.last_numbers.size(), 2u); // told at once, though the output is never empty
    REQUIRE(f.until([&] { return s.ended && f.h.returned == 1; }));
    CHECK(s.reset);
    CHECK(s.code == http2::error_code::cancel);
    CHECK(!f.h.said);
    CHECK(f.w.now() - asked >= milliseconds(200));
    CHECK(f.w.now() - asked < milliseconds(210));
    CHECK_EQ(f.sstats.stop_timeouts, 1u);
    REQUIRE(f.until([&] { return f.over; }));
    CHECK_EQ(f.resp_pool.in_use(), 0u);
  }
}

TEST_CASE("h2 last words: a writer in rooms without an end is reset then too") {
  ending_fixture<rooms_site> f;
  f.scfg.write_timeout = milliseconds(200);
  f.stream_cfg.latency = milliseconds(1);
  f.connect_apart();
  f.start();
  peer_stream& s = open(f.st, "GET", "/", 0);
  REQUIRE(f.until([&] { return s.got.size() > 50'000; }));
  const instant asked = f.w.now();
  f.ending.request_cancel();
  REQUIRE(f.until([&] { return s.ended && f.h.returned == 1; }));
  CHECK(s.reset);
  CHECK(f.w.now() - asked >= milliseconds(200));
  CHECK(f.w.now() - asked < milliseconds(210));
  CHECK_EQ(f.sstats.stop_timeouts, 1u);
}

TEST_CASE(
    "h2 last words: a response whose head goes after the stop has a write_timeout from then") {
  ending_fixture<words_site> f; // write_timeout is 30 s, and the page begins after 20
  f.stream_cfg.latency = seconds(3);
  f.connect_apart(window_of(1000)); // three turns of 6 s: until 38 s after the stop
  f.start();
  peer_stream& s = open(f.st, "GET", "/late-head", 0);
  f.pass(seconds(10));
  f.ending.request_cancel();
  REQUIRE(f.until([&] { return s.ended; }, seconds(100)));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 3000u);
}

TEST_CASE("h2 last words: a refusal's page has a write_timeout after the stop, or after its own "
          "head, as a response has") {
  for (const bool late : {false, true}) {
    ending_fixture<refusing_site> f;
    f.scfg.write_timeout = seconds(3);
    f.stream_cfg.latency = milliseconds(300); // within `linger`, so that the reset arrives
    f.h.size = late ? 3500 : 20'000;          // 1,000 bytes in 600 ms
    f.h.pause = milliseconds(late ? 2500 : 0);
    f.connect_apart(window_of(1000));
    f.start();
    peer_stream& s = open(f.st, "GET", "/", 0);
    f.pass(seconds(1));
    CHECK_EQ(s.status, late ? 0 : 500);
    const instant asked = f.w.now();
    f.ending.request_cancel();
    REQUIRE(f.until([&] { return s.ended; }, seconds(200)));
    CHECK_EQ(s.status, 500);
    CHECK_EQ(s.reset, !late);
    CHECK_EQ(f.sstats.stop_timeouts, late ? 0u : 1u);
    CHECK(f.w.now() - asked >= seconds(3));
    CHECK(f.w.now() - asked < seconds(4));
  }
}

TEST_CASE("h2 streaming: a refusal's page has its end") {
  ending_fixture<refusing_site> f;
  f.start();
  peer_stream& s = open(f.st, "GET", "/", 0);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!s.reset);
  CHECK_EQ(s.status, 500);
  CHECK_EQ(s.got, std::string(30, 'n'));
}

TEST_CASE("h2 last words: a client that opens no window holds an ending server for write_timeout, "
          "with the limits as they come") {
  for (const char* const path : {"/last-word", "/long", "/endless", "/buffered"}) {
    shut_twin f(1000);
    REQUIRE(f.scfg.window_timeout == duration{});
    peer_stream& s = open(f.st, "GET", path, 0);
    f.pass(seconds(25)); // before a write waits for write_timeout
    CHECK_EQ(s.got.size(), 1000u);
    CHECK(!s.ended);
    const instant asked = f.w.now();
    f.ending.request_cancel();
    REQUIRE(f.until([&] { return s.ended; }, seconds(40)));
    CHECK(s.reset);
    CHECK(f.w.now() - asked >= seconds(5));
    CHECK(f.w.now() - asked < seconds(31));
    REQUIRE(f.until([&] { return f.over; }, seconds(10)));
  }
}

TEST_CASE("h2 streaming: who stands in line for longer than write_timeout keeps its place while "
          "the pieces before it go") {
  ending_fixture<words_site> f;
  f.scfg.write_timeout = milliseconds(500);
  f.stream_cfg.latency = milliseconds(50);
  f.connect_apart(window_of(20'000)); // a buffer takes four turns of 100 ms
  f.start();
  peer_stream& s = open(f.st, "GET", "/three", 0);
  REQUIRE(f.until([&] { return s.ended; }, seconds(60)));
  CHECK(f.h.longest > f.scfg.write_timeout);
  CHECK(f.h.said);
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 6 * 65'536u);
}

TEST_CASE(
    "h2 streaming: a write whose bytes are taken does not wait for those of a writer who came "
    "behind it") {
  for (int turns = 0; turns < 8; ++turns) { // one of them: taken, and its writer not yet awake
    shut_twin f(1);
    f.h.level = io::write;
    f.h.turns = turns;
    open(f.st, "GET", "/crossed", 0);
    f.pass(seconds(1));
    CHECK_EQ(f.h.written, 1);
    CHECK(f.h.said);
    CHECK_EQ(f.h.longest.ns, 0);
  }
}

TEST_CASE("h2 streaming: a response that has gone gives its trailers back while its handler goes "
          "on") {
  alloc::arena_memory memory{}; // the connection gives it back at the fixture's end
  ending_fixture<words_site> f;
  f.memory = &memory;
  f.start();
  peer_stream& s = open(f.st, "GET", "/trailed", 0);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.heads, 2);
  CHECK_EQ(f.h.returned, 0);
  CHECK_EQ(memory.stats.pages_taken - memory.stats.pages_given, 1u); // the request's own
}

TEST_CASE("h2 streaming: a stream that is alone costs no round of the ready tasks") {
  ending_fixture<words_site> f;
  f.start();
  peer_stream& s = open(f.st, "GET", "/events", 0);
  REQUIRE(f.until([&] { return s.got.size() == 25; }));
  const std::uint64_t before = f.ex.stats().resumed;
  REQUIRE(f.until([&] { return s.got.size() == 75; }));
  CHECK_EQ(f.ex.stats().resumed - before, 10u); // its handler, once for each line
}
