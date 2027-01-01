// A response with rooms (vtr/http/room.hpp, decision 0294) over HTTP/1.1 when memory is short or
// its handler changes its mind: each coroutine frame refused in its turn, from before the handler
// starts; a pool that others empty in the middle of an answer; two buffers for everything; a status
// that changes between the writes. Over simulated streams with a virtual clock.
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
  // A handler that has a room and goes on writing into it; the test takes the pool's others.
  task<bool> long_ones(std::string_view path, auto& out) {
    if (path.starts_with("/in-hand")) {
      if (path == "/in-hand-declared")
        out.content_length = 1 + 1 + 15 + 16 + 17 + 255 + 1100;
      auto buf = co_await out.send_room();
      put(out, buf, "h", io::flush);
      co_await pause(milliseconds(5));
      for (const std::size_t size : {1, 15, 16, 17, 255, 1100}) {
        put(out, buf, sized(size, 'a'), size == 17 ? io::flush : io::more);
        buf.consume(1); // a gap: neighbors become one slice
        if (size == 16 || size == 255)
          co_await pause(milliseconds(1));
      }
      flushed = co_await out.flush();
    } else if (path == "/both") { // a room for slices, and one for text, before anything went
      auto buf = co_await out.send_room();
      put(out, buf, "slice ");
      for (int i = 0; i < 20; ++i) {
        wrote += sized(300, 'A');
        if (!co_await out.write(std::string_view(sized(300, 'A'))))
          co_return true;
        if (buf.size() >= 10)
          put(out, buf, "slice ");
      }
      flushed = co_await out.flush();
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
    } else if (path == "/head-then-two") { // asks for the head with a room in hand, then another
      auto first = co_await out.send_room();
      co_await pause(milliseconds(1));
      (void)co_await out.write(std::string_view(), io::write);
      auto second = co_await out.send_room();
      if (!second)
        co_return true;
      put(out, first, "fi");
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
  // Text in short pieces, with a pause behind each, beside a room that stays in hand.
  task<bool> pieces(std::string_view path, auto& out) {
    if (path == "/full") {
      auto buf = co_await out.send_room();
      put(out, buf, sized(3500, 'a'));
      co_return true;
    }
    if (path != "/pieces")
      co_return false;
    auto buf = co_await out.send_room();
    for (int i = 0; i < 3; ++i) { // copied behind the head, in the other buffer: over a segment
      put(out, buf, sized(900, 'a'));
      buf.consume(1);
    }
    co_await pause(milliseconds(1));
    for (int i = 0; i < 30; ++i) {
      wrote += sized(50, 'A');
      if (!co_await out.write(std::string_view(sized(50, 'A')), io::write))
        co_return true;
      co_await pause(milliseconds(1));
    }
    put(out, buf, "slice ");
    flushed = co_await out.flush();
    co_return true;
  }

  task<void> stream(const http::request_head& head, auto& in, http::room_stream auto& out) {
    const std::string path(head.target);
    bool known = co_await changes(path, out);
    if (!known)
      known = co_await late_status(path, in, out);
    if (!known)
      known = co_await pieces(path, out);
    if (!known)
      known = co_await waits(path, out);
    if (!known)
      known = co_await long_ones(path, out);
    if (!known) {
      auto buf = co_await out.send_room();
      if (buf)
        put(out, buf, "small");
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

// Writes `text` to the server and has the `nth` frame from there on refused: the client takes none
// behind this, and the server has not looked yet.
template <class Twin>
task<void> arms(Twin& f, typename Twin::answer_type& one, std::string text, std::size_t nth,
                std::optional<refused_frames::refuse_nth>& refusal) {
  lease piece = f.client_pool.try_acquire();
  std::memcpy(piece.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await one.client.write(std::move(piece));
  refusal.emplace(nth);
}

// Runs `request` with each of the server's frames refused in its turn, and calls `ended` with what
// the client has at the connection's end, or when `done`. Not for a frame of the connection itself
// (its reads, the coroutine of a request), whose refusal ends it without an answer, whatever its
// handler is: server_stats::frame_refusals counts those. Returns how many were refused.
template <class Site, class Below = simulated_below>
std::size_t each_refused(const std::string& request, auto&& ready, auto&& done, auto&& ended) {
  for (std::size_t nth = 1; nth < 100; ++nth) {
    std::optional<refused_frames::refuse_nth> refusal; // after the twin's end, no frame is refused
    typename over_http1_of<4096, 1, false, Below>::template twin<Site> f(ends::options{});
    ready(f);
    auto& s = f.send("");
    f.pass(milliseconds(1)); // the connection waits for a request
    f.ex.spawn(arms(f, s, request, nth, refusal));
    REQUIRE(f.until([&] { return f.connections() == 0 || done(f, s); }, seconds(30)));
    const bool any = refusal->refused() != 0;
    refusal.reset(); // (the test takes frames too)
    f.pass(milliseconds(1));
    if (f.stats.frame_refusals == 0)
      ended(s, any);
    f.stop();
    REQUIRE(f.until([&] { return f.connections() == 0; }, seconds(30)));
    CHECK_EQ(f.held(), 0u);
    if (!any)
      return nth - 1;
  }
  return 0;
}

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

TEST_CASE(
    "http rooms: when any frame is refused, the client has the answer or a page that says so, "
    "and the answer in front of it") {
  const auto ready = [](auto&) {};
  int pages = 0;
  const std::size_t alone = each_refused<short_site>(
      get("/small"), ready, [](auto&, const wire_answer& s) { return s.ended; },
      [&](const wire_answer& s, bool refused) {
        pages += s.status == 503;
        CHECK(!s.reset);
        CHECK(s.status == 200 || (refused && (s.status == 503 || s.status == 500)));
        CHECK(s.status != 200 || s.got == "small");
      });
  CHECK(alone > 0);
  CHECK(pages > 0);
  const auto second = [](const wire_answer& s) { return answer_bytes::looked_at(s.behind); };
  const std::size_t behind = each_refused<short_mixed>(
      get("/plain") + get("/small"), ready,
      [&](auto&, const wire_answer& s) { return s.ended && second(s).ended; },
      [&](const wire_answer& s, bool refused) {
        CHECK(!s.reset);
        CHECK(s.got == "plain" || (refused && s.status >= 500));
        if (s.status == 200) {
          const answer_bytes next = second(s);
          CHECK(next.ended);
          CHECK(next.status == 200 || (refused && (next.status == 503 || next.status == 500)));
        }
      });
  CHECK(behind > 0);
}

TEST_CASE("http rooms: a handler that threw is answered with its 500 when the request's body then "
          "fails, as with text") {
  throws_before_its_body<throws_rooms>();
  throws_before_its_body<throws_text>();
}

TEST_CASE("http rooms: a refused frame before the handler starts, and then a body that fails") {
  const auto ready = [](auto& f) { f.cfg.body_timeout = seconds(1); };
  const auto closed = [](auto&, const wire_answer& s) { return s.closed; };
  for (const std::string_view rest :
       {"Content-Length: 50\r\n\r\nonly this", "Transfer-Encoding: chunked\r\n\r\nzz\r\n"}) {
    const std::size_t count =
        each_refused<short_mixed>("POST /small HTTP/1.1\r\nHost: a\r\n" + std::string(rest), ready,
                                  closed, [](const wire_answer& s, bool) { CHECK(s.status != 0); });
    CHECK(count > 0);
  }
  // A client that goes in the middle of its body.
  const std::size_t count = each_refused<short_mixed>(
      "POST /small HTTP/1.1\r\nHost: a\r\nContent-Length: 50\r\n\r\nonly this", ready,
      [](auto& f, const wire_answer& s) {
        if (s.status != 0)
          f.hangs_up();
        return false;
      },
      [](const wire_answer&, bool) {});
  CHECK(count > 0);
}

TEST_CASE("http rooms: an answer that has begun ends whole without another buffer, while its "
          "handler has one") {
  for (const auto& [path, version] :
       {std::pair{"/in-hand", "1.1"}, {"/in-hand", "1.0"}, {"/in-hand-declared", "1.1"}}) {
    site f(ends::options{});
    wire_answer& s = f.send(get(path, version));
    REQUIRE(f.until([&] { return s.got == "h"; }));
    std::vector<lease> others; // slow clients have all the rest
    while (others.size() < 8 && f.held() < 8)
      others.push_back(f.resp_pool.try_acquire());
    CHECK_EQ(f.held(), 8u);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK(f.h.flushed);
    CHECK(s.got == f.h.wrote);
    others.clear();
    f.pass(milliseconds(1));
    CHECK_EQ(f.held(), 0u);
  }
}

// Takes buffers of the server's until `left` are free.
template <class Twin>
std::vector<lease> leaves(Twin& f, std::uint32_t left) {
  std::vector<lease> others;
  while (f.held() + left < 8)
    others.push_back(f.resp_pool.try_acquire());
  return others;
}

TEST_CASE("http rooms: two buffers are enough for a handler that writes slices and text") {
  for (const char* const path : {"/both", "/pieces"}) {
    site f(ends::options{});
    const auto others = leaves(f, 2);
    wire_answer& s = f.ask(path);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK_EQ(s.status, 200);
    CHECK(s.got == f.h.wrote);
  }
}

TEST_CASE("http rooms: two buffers are enough on the native TCP stack too, which keeps what it is "
          "given until the client has acknowledged it") {
  for (const char* const path : {"/both", "/pieces"}) {
    over_http1_of<4096, 1, false, native_below>::twin<short_site> f(ends::options{});
    const auto others = leaves(f, 2);
    auto& s = f.ask(path);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK_EQ(s.status, 200);
    CHECK(s.got == f.h.wrote);
  }
}

TEST_CASE("http rooms: a second room waits for a head that is asked for, which needs the last "
          "buffer, and for an earlier answer before it") {
  for (const bool behind : {false, true}) {
    over_http1_of<4096>::twin<short_mixed> f({.takes = 250, .latency = milliseconds(10)});
    const auto others = leaves(f, 2);
    wire_answer& s = f.send((behind ? get("/plain-full") : "") + get("/head-then-two"));
    const auto last = [&] { return behind ? answer_bytes::looked_at(s.behind) : answer_bytes(s); };
    REQUIRE(f.until([&] { return s.closed || (s.ended && last().ended); }));
    CHECK_EQ(last().status, 200);
    CHECK_EQ(last().got, "fine");
  }
}

TEST_CASE("http rooms: a room asked for before the status is chosen sends no head") {
  for (const std::uint32_t left : {1u, 2u, 3u}) {
    site f(ends::options{});
    const auto others = leaves(f, left);
    wire_answer& s = f.ask("/late-two");
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.status, left == 3 ? 404 : 503);
  }
  for (const std::uint32_t left : {1u, 2u}) { // while `100 Continue` is on its way
    site f({.takes = 5, .latency = milliseconds(10)});
    const auto others = leaves(f, left);
    wire_answer& s = f.send("POST /late-reads HTTP/1.1\r\nHost: a\r\nContent-Length: 2\r\n"
                            "Expect: 100-continue\r\n\r\n");
    REQUIRE(f.until([&] { return s.continues == 1; }));
    f.also(s, "ok");
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.status, left == 2 ? 404 : 503);
  }
}

TEST_CASE("http rooms: a room asked for while an earlier answer is on its way sends no head") {
  over_http1_of<4096>::twin<short_mixed> f({.takes = 250, .latency = milliseconds(10)});
  const auto others = leaves(f, 2);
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

TEST_CASE("http rooms: over TLS, whose write has a frame of its own, a refused frame is answered "
          "too") {
  const auto ready = [](auto&) {};
  int pages = 0, silent = 0;
  const std::size_t count = each_refused<short_site, secure_below>(
      get("/small"), ready, [](auto&, const auto& s) { return s.ended; },
      [&](const auto& s, bool refused) {
        pages += s.status == 503;
        silent += s.status == 0;
        CHECK(refused ? s.status == 0 || s.status >= 500 || s.got == "small" : s.got == "small");
      });
  CHECK(count > 0);
  CHECK(pages > 0);
  CHECK(silent <= 2); // two frames start what sends TLS's records, without which it has ended
  // An answer that was held for this one can go with the refused write: then the connection ends,
  // for the page would be taken for that answer.
  const auto second = [](const auto& s) { return answer_bytes::looked_at(s.behind); };
  int pages_behind = 0;
  CHECK(each_refused<short_mixed, secure_below>(
            get("/plain") + get("/late-waits"), ready,
            [&](auto&, const auto& s) { return s.ended && second(s).ended; },
            [&](const auto& s, bool refused) {
              CHECK(s.status != 503);
              CHECK(s.got == "plain" || refused);
              pages_behind += second(s).status == 503;
            }) > 0);
  CHECK(pages_behind > 0);
}