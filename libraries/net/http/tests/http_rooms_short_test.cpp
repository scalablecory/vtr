// A response with rooms (vtr/http/room.hpp, decision 0294) over HTTP/1.1 when its handler changes
// its mind: a status that changes between the writes, a room asked for before it is chosen. Over
// simulated streams with a virtual clock.
#include "rooms_below.hpp"
#include "rooms_twin.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

namespace {

std::string sized(std::size_t size, char from) {
  std::string made(size, ' ');
  for (std::size_t i = 0; i < size; ++i)
    made[i] = static_cast<char>(from + static_cast<char>(i * 7 % 23));
  return made;
}

struct short_site {
  exec::executor* ex = nullptr;
  bool flushed = false, finished = false;
  int returned = 0;
  std::string wrote; // all that the page wrote

  task<void> pause(duration time) { (void)co_await ex->sleep_for(time); }
  bool put(auto& out, http::room& in, std::string_view text, io::write_level level = io::more) {
    http::slice piece = in.slice(0, text.size());
    std::memcpy(piece.bytes().data(), text.data(), text.size());
    in.consume(text.size());
    wrote += text;
    return out.write(std::move(piece), level);
  }
  // A status without content, a slice, another status, a slice.
  task<bool> changes(std::string_view path, auto& out) {
    if (!path.starts_with("/changes"))
      co_return false;
    auto buf = co_await out.send_room();
    out.status = 304;
    put(out, buf, "a", path == "/changes-waits-write" ? io::write : io::more);
    out.status = 200;
    put(out, buf, "b");
    if (path == "/changes-waits" || path == "/changes-waits-write")
      co_await pause(milliseconds(1));
    else if (path == "/changes-flush")
      flushed = co_await out.flush();
    co_return true;
  }
  // One waits for a room of a response without a body, and the other gives it one.
  task<void> asks_for_room(auto& out) {
    auto buf = co_await out.send_room();
    if (buf)
      put(out, buf, "late");
  }
  task<void> gives_a_body(auto& out) {
    out.status = 200;
    co_return;
  }
  task<bool> waits(std::string_view path, auto& out) {
    if (path == "/waiter") {
      out.status = 204;
      (void)co_await out.write(std::string_view(), io::write);
      co_await vtr::when_all(asks_for_room(out), gives_a_body(out));
    } else if (path == "/head-now") { // says so with no bytes, and then waits for an event
      (void)co_await out.write(std::string_view(), io::write);
      co_await pause(seconds(1));
    } else if (path == "/gives-up") {
      out.abort();
    } else if (path == "/trailer") { // fits a buffer, but not beside a table
      static const std::string value(3800, 't');
      (void)out.add_trailer("x-long", value);
      auto buf = co_await out.send_room();
      put(out, buf, "body");
      finished = co_await out.finish();
    } else {
      co_return false;
    }
    co_return true;
  }

  // Handlers that choose their status after they have asked for room.
  task<void> says_404(auto& out) {
    auto buf = co_await out.send_room();
    if (!buf)
      co_return;
    out.status = 404;
    put(out, buf, "none");
  }
  static task<void> reads(auto& in) {
    for (bool more = true; more;) {
      const auto piece = co_await in.read();
      more = piece.has_value() && !piece->empty();
    }
  }
  task<bool> late_status(std::string_view path, auto& in, auto& out) {
    if (path == "/late-two") { // has a room, and asks for a second
      auto first = co_await out.send_room();
      auto second = co_await out.send_room();
      if (!second)
        co_return true;
      out.status = 404;
      put(out, first, "no");
      put(out, second, "ne");
    } else if (path == "/late-waits") { // looks for it in a database first
      co_await pause(milliseconds(2));
      co_await says_404(out);
    } else if (path == "/late-reads") {
      co_await vtr::when_all(reads(in), says_404(out));
    } else {
      co_return false;
    }
    co_return true;
  }

  task<void> stream(const http::request_head& head, auto& in, http::room_stream auto& out) {
    const std::string path(head.target);
    bool known = co_await changes(path, out);
    if (!known)
      known = co_await late_status(path, in, out);
    if (!known)
      known = co_await waits(path, out);
    if (!known) {
      auto buf = co_await out.send_room();
      if (buf)
        put(out, buf, path == "/full" ? sized(3500, 'a') : "small");
    }
    ++returned;
  }
};
// The same with a whole answer for /plain, which can be held for the answer behind it.
struct short_mixed : short_site {
  bool streams(const http::request_head& head) const noexcept {
    return !head.target.starts_with("/plain");
  }
  task<void> operator()(const http::request& rq, http::response& rs) {
    (void)rs.write(rq.path() == "/plain-full" ? std::string_view(sized(3500, 'a')) : "plain");
    co_return;
  }
};

// Handlers that throw before they write or read anything, with text and with rooms.
struct throws_text {
  exec::executor* ex = nullptr;
  task<void> stream(const http::request_head&, auto&, auto&) {
    throw std::runtime_error("at once");
    co_return;
  }
};
struct throws_rooms {
  exec::executor* ex = nullptr;
  task<void> stream(const http::request_head&, auto&, http::room_stream auto&) {
    throw std::runtime_error("at once");
    co_return;
  }
};

// The 500 for a throw goes out, though the request's body never comes or can't be read.
template <class Site>
void throws_before_its_body() {
  for (const std::string_view rest :
       {"Content-Length: 50\r\n\r\nonly this", "Transfer-Encoding: chunked\r\n\r\nzz\r\n"}) {
    typename over_http1_of<4096>::template twin<Site> f(ends::options{});
    f.cfg.body_timeout = seconds(1);
    wire_answer& s = f.send("POST / HTTP/1.1\r\nHost: a\r\n" + std::string(rest));
    REQUIRE(f.until([&] { return s.closed; }));
    CHECK_EQ(s.status, 500);
    CHECK(!s.reset);
  }
}

std::string get(std::string_view path, std::string_view version = "1.1") {
  return "GET " + std::string(path) + " HTTP/" + std::string(version) + "\r\nHost: a\r\n\r\n";
}

using site = over_http1_of<4096>::twin<short_site>;

} // namespace

TEST_CASE("http rooms: a status that changes between the writes loses none of their bytes") {
  for (const char* const path :
       {"/changes", "/changes-waits", "/changes-waits-write", "/changes-flush"}) {
    site f(ends::options{});
    wire_answer& s = f.ask(path);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK_EQ(s.status, 200);
    REQUIRE(s.got == "ab"); // (what loses a byte sends for ever in the last of these)
    CHECK_EQ(f.h.flushed, std::string_view(path) == "/changes-flush");
  }
}

TEST_CASE("http rooms: who waits for a room of an answer without a body has one when the answer "
          "gets a body") {
  site f(ends::options{});
  wire_answer& s = f.ask("/waiter");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.status, 200);
  CHECK_EQ(s.got, "late");
}

TEST_CASE("http rooms: io::write with no bytes sends the head") {
  site f(ends::options{});
  wire_answer& s = f.ask("/head-now");
  REQUIRE(f.until([&] { return s.status == 200; }, milliseconds(100)));
  CHECK_EQ(f.h.returned, 0);
}

TEST_CASE(
    "http rooms: an answer that is given up at once takes none with it that was held for it") {
  over_http1_of<4096>::twin<short_mixed> f(ends::options{});
  wire_answer& s = f.send(get("/plain") + get("/gives-up"));
  REQUIRE(f.until([&] { return s.closed; }));
  CHECK_EQ(s.got, "plain");
  CHECK(!s.broken);
  CHECK(s.behind.empty());
  CHECK_EQ(f.stats.batched, 1u); // it was held
}

TEST_CASE("http rooms: trailers that fit a buffer are sent") {
  site f(ends::options{});
  wire_answer& s = f.ask("/trailer");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!s.reset);
  CHECK(f.h.finished);
  CHECK(s.trailers == "x-long: " + std::string(3800, 't') + "\n");
}

TEST_CASE("http rooms: a handler that threw is answered with its 500 when the request's body then "
          "fails, as with text") {
  throws_before_its_body<throws_rooms>();
  throws_before_its_body<throws_text>();
}

TEST_CASE("http rooms: a room asked for before the status is chosen sends no head") {
  {
    site f(ends::options{});
    wire_answer& s = f.ask("/late-two");
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.status, 404);
  }
  // While `100 Continue` is on its way.
  site f({.takes = 5, .latency = milliseconds(10)});
  wire_answer& s = f.send("POST /late-reads HTTP/1.1\r\nHost: a\r\nContent-Length: 2\r\n"
                          "Expect: 100-continue\r\n\r\n");
  REQUIRE(f.until([&] { return s.continues == 1; }));
  f.also(s, "ok");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.status, 404);
}

TEST_CASE("http rooms: a room asked for while an earlier answer is on its way sends no head") {
  over_http1_of<4096>::twin<short_mixed> f({.takes = 250, .latency = milliseconds(10)});
  wire_answer& s = f.send(get("/plain-full") + get("/late-waits"));
  const auto second = [&] { return answer_bytes::looked_at(s.behind); };
  REQUIRE(f.until([&] { return s.closed || (s.ended && second().ended); }));
  CHECK_EQ(s.got.size(), 3500u);
  CHECK_EQ(f.stats.batched, 1u); // it was held
  CHECK_EQ(second().status, 404);
  CHECK_EQ(second().got, "none");
}

TEST_CASE("http rooms: an answer that was held has a write_timeout of its own") {
  over_http1_of<4096>::twin<short_mixed> f(
      {.takes = 250, .latency = milliseconds(20), .write_timeout = seconds(1)});
  wire_answer& s = f.send(get("/plain-full") + get("/full"));
  const auto second = [&] { return answer_bytes::looked_at(s.behind); };
  REQUIRE(f.until([&] { return s.closed || (s.ended && second().ended); }));
  CHECK(!s.broken);
  CHECK_EQ(s.got.size(), 3500u);
  CHECK_EQ(second().got.size(), 3500u);
  CHECK(f.now() - instant{} > seconds(1)); // both together
}
