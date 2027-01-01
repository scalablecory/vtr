// How a response with rooms (vtr/http/room.hpp, decision 0294) gets its last bytes out, whoever
// ends it: a flush after a window that cut a slice, a graceful stop, a body that nobody reads,
// several writers that flush, failures with a read or a refusal under way. Over simulated streams
// with a virtual clock and a raw client (pumped_peer.hpp).
#include "ending_fixture.hpp"
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

http::slice filled(http::room& of, std::string_view text) {
  http::slice piece = of.slice(0, text.size());
  std::memcpy(piece.bytes().data(), text.data(), text.size());
  return piece;
}

// The pages. What each does stands beside its path.
struct ends_site {
  exec::executor* ex = nullptr;
  int returned = 0; // handlers that ended without a throw
  int rooms = 0;    // rooms had by the endless pages
  int turns = 0;    // pieces that they wrote as text
  bool flushed = false, said_no = false, caught = false;
  std::optional<http::slice> kept;
  lease reading; // of `kept`
  buffer_pool* pool = nullptr;

  task<void> pause(duration time) { (void)co_await ex->sleep_for(time); }

  // One slice of `size` bytes in a room of its own.
  template <class Out>
  task<void> one(Out& out, std::size_t size, io::write_level level) {
    auto buf = co_await out.send_room();
    if (buf)
      out.write(filled(buf, std::string(size, 'x')), level);
  }
  // Small slices, each in a room of its own and each flushed.
  template <class Out>
  task<void> flushing(Out& out, char tag, int count) {
    for (int i = 0; i < count; ++i) {
      auto buf = co_await out.send_room();
      if (!buf)
        co_return;
      out.write(filled(buf, std::string(100, tag)));
      buf = {};
      if (!co_await out.flush())
        co_return;
    }
  }
  template <class Out>
  task<void> crumbs(Out& out, int count) {
    for (int i = 0; i < count; ++i) {
      auto buf = co_await out.send_room();
      if (!buf)
        co_return;
      out.write(filled(buf, "twelve bytes"));
    }
  }

  task<void> stream(const http::request_head& head, auto&, http::room_stream auto& out) {
    const std::string_view path = head.target;
    if (path == "/cut") { // `more` behind a slice that the window cuts, and a flush much later
      auto buf = co_await out.send_room();
      out.write(filled(buf, std::string(3000, 'a')), io::write);
      buf.consume(3000);
      co_await pause(microseconds(100));
      out.write(filled(buf, std::string(500, 'b')));
      co_await pause(milliseconds(100));
      flushed = co_await out.flush();
      co_await pause(seconds(10));
    } else if (path == "/long") { // returns at once, its body still to go
      co_await one(out, 12'000, io::more);
    } else if (path == "/bye" || path == "/bye-flushed") { // a last word when it is stopped
      co_await one(out, 5, io::flush);
      (void)co_await ex->sleep_for(seconds(60), out.stop());
      co_await one(out, 3000, io::write);
      if (path == "/bye-flushed")
        flushed = co_await out.flush();
    } else if (path == "/throws") {
      throw std::runtime_error("no page");
    } else if (path == "/stopped-throws") { // nothing said before its stream is stopped
      ++turns;
      (void)co_await ex->sleep_for(seconds(60), out.stop());
      throw std::runtime_error("stopped");
    } else if (path == "/late-204" || path == "/late-204-flushed") { // the status comes too late
      co_await one(out, 300, io::more);
      out.status = 204;
      if (path == "/late-204-flushed")
        flushed = co_await out.flush();
    } else if (path == "/text-then-slice") { // the slice asks for the text too
      (void)co_await out.write(std::string_view("text"));
      co_await one(out, 3, io::write);
      co_await pause(seconds(5));
    } else if (path == "/more-later") { // more than the transport takes, and a late end
      co_await one(out, 3, io::flush);
      co_await pause(milliseconds(5));
      co_await one(out, 6000, io::write);
      co_await pause(milliseconds(20));
    } else if (path == "/text-waits") { // text, and nothing after it for long
      (void)co_await out.write(std::string_view("text"));
      co_await pause(seconds(5));
    } else if (path == "/gone") { // finds out in a flush that nobody is there
      co_await one(out, 3, io::flush);
      co_await pause(milliseconds(50));
      flushed = co_await out.flush();
      said_no = !flushed;
    } else if (path == "/bad-status") {
      out.status = 600;
      co_await one(out, 3, io::more);
      const instant asked = ex->now();
      flushed = co_await out.flush();
      said_no = !flushed && ex->now() - asked < milliseconds(1);
    } else if (path == "/quiet" || path == "/none") { // one flushed slice, and nothing for long
      co_await pause(milliseconds(1));                // the server has nothing else to do by then
      if (path == "/none")
        out.status = 204;
      co_await one(out, 3, io::flush);
      co_await pause(seconds(5));
    } else if (path == "/endless") { // as long as somebody reads
      while (rooms < 100'000) {
        auto buf = co_await out.send_room();
        if (!buf)
          break;
        ++rooms;
        out.write(filled(buf, "a little"));
      }
    } else if (path == "/endless-text") {
      const std::string piece(1000, 't');
      for (bool read = true; read && turns < 100'000; ++turns)
        read = co_await out.write(piece);
    } else if (path == "/two-flush") {
      co_await when_all(flushing(out, 'a', 20), flushing(out, 'b', 20));
    } else if (path == "/three-slow") {
      co_await when_all(crumbs(out, 8), crumbs(out, 8), crumbs(out, 8));
    } else if (path == "/gaps") { // ten slices, written in an order that leaves gaps
      auto buf = co_await out.send_room();
      std::vector<http::slice> all;
      for (std::size_t i = 0; i < 10; ++i) {
        all.push_back(buf.slice(0, 2));
        std::memset(all.back().bytes().data(), static_cast<int>('0' + i), 2);
        buf.consume(2);
      }
      for (const std::size_t i : {0u, 2u, 4u, 6u, 8u, 1u, 9u, 3u, 7u, 5u})
        out.write(std::move(all[i]));
    } else if (path == "/returned-byte") { // what an emptied buffer is filled with, as data
      const std::string bytes(16, static_cast<char>(vtr::returned_byte));
      (void)co_await out.write(bytes);
      auto buf = co_await out.send_room();
      out.write(filled(buf, bytes));
    } else if (path == "/leased-throws") {
      auto buf = co_await out.send_room();
      kept = buf.slice(0, 100);
      reading = kept->lease();
      throw std::runtime_error("a read is under way");
    } else if (path == "/no-frame") { // the wait's frame is refused, and it says nothing of it
      co_await crumbs(out, 4);
      const refused_frames::refuse_nth none(1);
      try {
        (void)co_await out.send_room();
      } catch (const vtr::out_of_space&) {
        caught = true;
      }
    } else if (path == "/dry-throws") { // no buffer, and then a throw
      std::vector<lease> taken;
      for (lease each = pool->try_acquire(); !each.empty(); each = pool->try_acquire())
        taken.push_back(std::move(each));
      const http::room none = co_await out.send_room();
      caught = !none;
      taken.clear();
      throw std::runtime_error("no room");
    }
    ++returned;
  }
};

// The same with an answer of its own for a handler that throws.
struct sorry_site : ends_site {
  void failure_response(const http::request_head&, const std::exception*,
                        http2::response& rs) noexcept {
    rs.status = 500;
    (void)rs.write(sorry);
  }
  std::string sorry = "sorry";
};

// Answers some requests whole, and streams the others with rooms.
struct mixed_site : ends_site {
  bool streams(const http::request_head& head) const noexcept { return head.target != "/plain"; }
  task<void> operator()(const http::request&, http::response& rs) {
    (void)co_await ex->sleep_for(milliseconds(1));
    (void)rs.write("plain");
  }
};

// An object for each request, whose rooms outlive nothing of it.
struct each_site {
  struct for_one {
    explicit for_one(each_site& of) noexcept : all(&of) { ++all->alive; }
    for_one(const for_one&) = delete;
    for_one& operator=(const for_one&) = delete;
    ~for_one() { --all->alive; }
    task<void> stream(const http::request_head&, auto&, http::room_stream auto& out) {
      own = "of this object";
      auto buf = co_await out.send_room();
      out.write(filled(buf, own), io::flush);
      (void)co_await all->ex->sleep_for(milliseconds(5));
      out.write(filled(buf = co_await out.send_room(), own));
    }
    each_site* all;
    std::string own;
  };
  exec::executor* ex = nullptr;
  buffer_pool* pool = nullptr;
  int alive = 0;
};

// A served connection and its raw client, which gives each stream a window of `window` bytes.
template <class Site = ends_site>
struct ends_twin : stream_fixture<Site> {
  explicit ends_twin(std::uint32_t window = 65535, duration latency = microseconds(50))
      : offered(window) {
    this->h.pool = &this->resp_pool;
    this->stream_cfg.latency = latency;
  }
  std::uint32_t offered;
  peer_stream& ask(const char* path, const char* method = "GET") {
    if (!this->peer) {
      this->connect();
      http2::config offers;
      offers.initial_window_size = offered;
      this->peer.emplace(*this->client, http2::role::client, offers);
      this->st.peer = &*this->peer;
      this->start();
    }
    return open(this->st, method, path, 0);
  }
  void pass(duration time) {
    const instant end = this->w.now() + time;
    this->ex.spawn(sleep(this->ex, time));
    (void)this->until([&] { return this->w.now() >= end; }, time + seconds(1));
  }
  static task<void> sleep(exec::executor& on, duration time) { (void)co_await on.sleep_for(time); }
};

} // namespace

TEST_CASE("rooms: what was written with more behind a slice that the window cut goes with it") {
  ends_twin f(1000, milliseconds(1));
  peer_stream& s = f.ask("/cut");
  f.pass(milliseconds(90)); // the flush comes later
  CHECK_EQ(s.got, std::string(3000, 'a') + std::string(500, 'b'));
  CHECK(!f.h.flushed);
  f.pass(milliseconds(100));
  CHECK(f.h.flushed);
  CHECK_EQ(s.got, std::string(3000, 'a') + std::string(500, 'b'));
  CHECK(!s.ended);
}

TEST_CASE("rooms: text without a level goes when its handler waits, and its buffer comes back") {
  ends_twin f;
  peer_stream& text = f.ask("/text-waits");
  peer_stream& slice = f.ask("/quiet");
  f.pass(milliseconds(5));
  CHECK_EQ(slice.got, "xxx");
  CHECK_EQ(text.heads, 1);
  CHECK_EQ(text.got, "text");
  f.pass(milliseconds(5));
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a flush says no when the client has gone, though nothing is left to send") {
  ends_twin f;
  peer_stream& s = f.ask("/gone");
  f.pass(milliseconds(10));
  CHECK_EQ(s.got, "xxx");
  f.peer->c.reset(s.id, http2::error_code::cancel);
  f.st.wake();
  s.ended = true;
  REQUIRE(f.until([&] { return f.h.returned == 1; }));
  CHECK(f.h.said_no);
}

TEST_CASE("rooms: a flush of a response whose status HTTP refuses says no at once") {
  ends_twin f;
  peer_stream& s = f.ask("/bad-status");
  REQUIRE(f.until([&] { return s.ended && f.h.returned == 1; }));
  CHECK_EQ(s.status, 500);
  CHECK(f.h.said_no);
}

TEST_CASE("rooms: an answer whose handler has returned arrives whole through a graceful stop") {
  ends_twin f(1000, milliseconds(10));
  peer_stream& s = f.ask("/long");
  REQUIRE(f.until([&] { return !s.got.empty(); }));
  CHECK_EQ(f.h.returned, 1);
  CHECK(s.got.size() < 6000);
  f.stop.request_cancel();
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 12'000u);
  f.pass(milliseconds(1));
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: the last slice of a handler that was stopped arrives, flushed or not") {
  for (const char* const path : {"/bye", "/bye-flushed"}) {
    ends_twin f(1000, milliseconds(10));
    peer_stream& s = f.ask(path);
    REQUIRE(f.until([&] { return s.got.size() == 5; }));
    f.stop.request_cancel();
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK_EQ(s.got.size(), 3005u);
    CHECK_EQ(f.h.returned, 1);
    CHECK_EQ(f.h.flushed, std::string_view(path) == "/bye-flushed");
  }
}

TEST_CASE("rooms: `ending` stops a handler with rooms, whose last word and whose tail arrive") {
  for (const char* const path : {"/bye", "/bye-flushed", "/long"}) {
    ending_fixture<ends_site> f;
    f.h.pool = &f.resp_pool;
    f.stream_cfg.latency = milliseconds(10);
    http2::config offers;
    offers.initial_window_size = 1000;
    f.connect_apart(offers);
    f.start();
    peer_stream& s = open(f.st, "GET", path, 0);
    REQUIRE(f.until([&] { return !s.got.empty(); }));
    f.ending.request_cancel();
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK_EQ(s.got.size(), std::string_view(path) == "/long" ? 12'000u : 3005u);
    REQUIRE(f.until([&] { return f.over; }));
    CHECK_EQ(f.resp_pool.in_use(), 0u);
  }
}

TEST_CASE("rooms: `cut` after `ending` leaves a tail alone, and nothing of it stays") {
  ending_fixture<ends_site> f;
  f.stream_cfg.latency = milliseconds(10);
  http2::config offers;
  offers.initial_window_size = 1000;
  f.connect_apart(offers);
  f.start();
  peer_stream& s = open(f.st, "GET", "/long", 0);
  REQUIRE(f.until([&] { return !s.got.empty(); }));
  f.ending.request_cancel();
  f.pass(milliseconds(25));
  CHECK(!s.ended);
  f.cut.request_cancel();
  REQUIRE(f.until([&] { return s.ended && f.over; }));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 12'000u);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a connection that breaks ends a flush and a finish that wait for the loop") {
  for (const char* const path : {"/two-flush", "/three-slow", "/long", "/bye-flushed"}) {
    ends_twin f(12, milliseconds(10));
    f.scfg.write_timeout = seconds(30);
    peer_stream& s = f.ask(path);
    REQUIRE(f.until([&] { return !s.got.empty(); }));
    f.pump_stop.request_cancel();
    f.pass(milliseconds(1));
    f.client->close(); // the client is gone, without a word
    const instant gone = f.w.now();
    REQUIRE(f.until([&] { return f.sstats.active == 0; }, seconds(20)));
    CHECK(f.w.now() - gone < seconds(10)); // not write_timeout
    CHECK_EQ(f.h.returned, 1);
    CHECK_EQ(f.resp_pool.in_use(), 0u);
  }
}

TEST_CASE("rooms: a handler that throws after its connection broke holds nothing with its answer") {
  ends_twin<sorry_site> f;
  f.scfg.write_timeout = seconds(30);
  f.ask("/stopped-throws");
  REQUIRE(f.until([&] { return f.h.turns == 1; }));
  f.pump_stop.request_cancel();
  f.pass(milliseconds(1));
  f.client->close();
  const instant gone = f.w.now();
  REQUIRE(f.until([&] { return f.sstats.active == 0; }, seconds(60)));
  CHECK(f.w.now() - gone < seconds(10)); // not write_timeout: the loop takes no answer now
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a finish that comes while the transport is full ends when the connection does") {
  ends_twin f;
  f.stream_cfg.capacity = 2000;
  f.scfg.write_timeout = seconds(30);
  peer_stream& s = f.ask("/more-later");
  REQUIRE(f.until([&] { return !s.got.empty(); }));
  f.pump_stop.request_cancel(); // the client reads nothing: the loop waits in its write
  f.pass(milliseconds(50));
  CHECK_EQ(f.h.returned, 1);
  CHECK_EQ(f.sstats.active, 1u);
  const instant gone = f.w.now();
  f.client->close();
  REQUIRE(f.until([&] { return f.sstats.active == 0; }, seconds(60)));
  CHECK(f.w.now() - gone < seconds(10)); // not write_timeout
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a handler of both kinds gives rooms in its streamed answers alone") {
  ends_twin<mixed_site> f;
  peer_stream& plain = f.ask("/plain");
  peer_stream& roomy = f.ask("/gaps");
  peer_stream& again = f.ask("/plain");
  REQUIRE(f.until([&] { return plain.ended && roomy.ended && again.ended; }));
  CHECK_EQ(plain.got, "plain");
  CHECK_EQ(roomy.got, "00224466881199337755");
  CHECK_EQ(again.got, "plain");
  peer_stream& head = f.ask("/quiet", "HEAD");
  REQUIRE(f.until([&] { return head.ended; }, seconds(1)));
  CHECK(!head.reset);
}

TEST_CASE("rooms: a handler with an object for each request writes its own into rooms") {
  ends_twin<each_site> f;
  peer_stream& first = f.ask("/a");
  peer_stream& second = f.ask("/b");
  REQUIRE(f.until([&] { return first.got.size() == 14 && second.got.size() == 14; }));
  CHECK_EQ(f.h.alive, 2);
  REQUIRE(f.until([&] { return first.ended && second.ended && f.h.alive == 0; }));
  CHECK_EQ(first.got, "of this objectof this object");
  CHECK_EQ(second.got, first.got);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a client that takes the last buffer slowly gets it, past write_timeout") {
  ends_twin f(1000, milliseconds(100));
  f.scfg.write_timeout = seconds(1);
  peer_stream& s = f.ask("/long");
  const instant asked = f.w.now();
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 12'000u);
  CHECK(f.w.now() - asked > seconds(2));
}

TEST_CASE(
    "rooms: a client that never takes the tail loses it at window_timeout, with its buffers") {
  ends_twin f(0);
  f.scfg.window_timeout = seconds(2);
  peer_stream& s = f.ask("/long");
  f.pass(seconds(1));
  CHECK_EQ(f.h.returned, 1);
  CHECK_EQ(f.resp_pool.in_use(), 1u);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(s.reset);
  f.pass(milliseconds(1));
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a client that leaves in the tail frees it") {
  ends_twin f(0);
  peer_stream& s = f.ask("/long");
  f.pass(milliseconds(10));
  CHECK_EQ(f.resp_pool.in_use(), 1u);
  f.peer->c.reset(s.id, http2::error_code::cancel);
  f.st.wake();
  s.ended = true;
  f.pass(milliseconds(5));
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a reset gives back the buffer that was being sent, whatever the handler does") {
  ends_twin f(1, milliseconds(10));
  peer_stream& s = f.ask("/quiet");
  REQUIRE(f.until([&] { return s.got.size() == 1; })); // two bytes are still to go
  f.peer->c.reset(s.id, http2::error_code::cancel);
  f.st.wake();
  s.ended = true;
  f.pass(milliseconds(25));
  CHECK_EQ(f.h.returned, 0); // it sleeps on
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a flushed slice sends the head of a response without a body, HEAD or 204") {
  for (const bool head : {true, false}) {
    ends_twin f;
    peer_stream& s = head ? f.ask("/quiet", "HEAD") : f.ask("/none");
    f.pass(milliseconds(100));
    CHECK(s.ended && !s.reset);
    CHECK_EQ(s.status, head ? 200 : 204);
    CHECK_EQ(s.got, "");
    CHECK_EQ(f.h.returned, 0);
  }
}

TEST_CASE("rooms: a producer without an end is told at HEAD that nobody reads, in slices and in "
          "text") {
  ends_twin f;
  peer_stream& slices = f.ask("/endless", "HEAD");
  REQUIRE(f.until([&] { return slices.ended && f.h.returned == 1; }, seconds(1)));
  CHECK_EQ(slices.status, 200);
  CHECK(!slices.reset);
  CHECK(f.h.rooms <= 65536 / 8 + 1); // a buffer's worth, and it lets others have the core
  peer_stream& text = f.ask("/endless-text", "HEAD");
  REQUIRE(f.until([&] { return text.ended && f.h.returned == 2; }, seconds(1)));
  CHECK_EQ(text.status, 200);
  CHECK(f.h.turns <= 70);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a HEAD declares the length that its GET has, or none") {
  ends_twin f;
  peer_stream& get = f.ask("/gaps");
  peer_stream& head = f.ask("/gaps", "HEAD");
  REQUIRE(f.until([&] { return get.ended && head.ended; }));
  CHECK_EQ(get.length, "20");
  CHECK_EQ(head.length, "20");
  CHECK_EQ(head.got, "");
}

TEST_CASE("rooms: two writers flush at once, and neither waits for a time-out") {
  ends_twin f(1000, milliseconds(1));
  peer_stream& s = f.ask("/two-flush");
  REQUIRE(f.until([&] { return s.ended; }, seconds(2)));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 4000u);
  CHECK_EQ(f.h.returned, 1);
}

TEST_CASE("rooms: who stands in line longer than write_timeout keeps its place while buffers go") {
  ends_twin f(12, milliseconds(100));
  f.scfg.write_timeout = milliseconds(500);
  peer_stream& s = f.ask("/three-slow");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 24u * 12);
}

TEST_CASE("rooms: slices written in any order are never taken for written ones") {
  ends_twin f;
  peer_stream& s = f.ask("/gaps");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.got, "00224466881199337755");
}

TEST_CASE("rooms: a body of the bytes that a returned buffer is filled with is only a body") {
  ends_twin f;
  peer_stream& s = f.ask("/returned-byte");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.got, std::string(32, static_cast<char>(vtr::returned_byte)));
}

TEST_CASE("rooms: failure_response answers a throw while a read holds a slice") {
  ends_twin<sorry_site> f;
  peer_stream& s = f.ask("/leased-throws");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!s.reset);
  CHECK_EQ(s.status, 500);
  CHECK_EQ(s.got, "sorry");
  CHECK_EQ(f.resp_pool.in_use(), 1u); // the read's
  f.h.kept.reset();
  f.h.reading.reset();
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE(
    "rooms: failure_response's answer of several buffers arrives whole, whatever the window") {
  for (const std::uint32_t window : {1000u, 65535u, 1u << 20}) {
    ends_twin<sorry_site> f(window);
    for (int i = 0; f.h.sorry.size() < 150'000; ++i) // of 64 KiB each: three buffers
      f.h.sorry += std::to_string(i);
    peer_stream& s = f.ask("/throws");
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK_EQ(s.status, 500);
    CHECK_EQ(s.got.size(), f.h.sorry.size());
    CHECK(s.got == f.h.sorry);
    f.pass(milliseconds(1));
    CHECK_EQ(f.resp_pool.in_use(), 0u);
  }
}

TEST_CASE("rooms: a status without content that is set after a slice sends no DATA") {
  for (const char* const path : {"/late-204", "/late-204-flushed"}) {
    ends_twin f;
    peer_stream& s = f.ask(path);
    REQUIRE(f.until([&] { return s.ended && f.h.returned == 1; }));
    CHECK(!s.reset);
    CHECK_EQ(s.heads, 1);
    CHECK_EQ(s.status, 204);
    CHECK_EQ(s.got, "");
    f.pass(milliseconds(1));
    CHECK_EQ(f.resp_pool.in_use(), 0u);
  }
}

TEST_CASE("rooms: text that went with a slice leaves no buffer with a quiet handler") {
  ends_twin f;
  peer_stream& s = f.ask("/text-then-slice");
  f.pass(milliseconds(5));
  CHECK_EQ(s.got, "textxxx");
  CHECK_EQ(f.h.returned, 0);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a throw after refused memory gets one answer, failure_response's") {
  ends_twin<sorry_site> f(2, milliseconds(1)); // the page takes three turns
  peer_stream& s = f.ask("/dry-throws");
  REQUIRE(f.until([&] { return s.ended; }));
  f.pass(milliseconds(5));
  CHECK(f.h.caught);
  CHECK_EQ(s.heads, 1);
  CHECK_EQ(s.status, 500);
  CHECK_EQ(s.got, "sorry");
  CHECK(!f.st.closed);
}

TEST_CASE("rooms: a refused wait that the handler keeps to itself ends as a 503, not as a shorter "
          "page") {
  ends_twin f;
  peer_stream& s = f.ask("/no-frame");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(f.h.caught);
  CHECK_EQ(s.status, 503);
  CHECK_EQ(s.got, "");
  f.pass(milliseconds(1));
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}
