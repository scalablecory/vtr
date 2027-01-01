// What rooms (vtr/http/room.hpp, decision 0294) put on the wire over HTTP/1.1, and what that
// version alone has: one send with its length, one chunk for many slices, a declared length, a body
// that only the close ends, answers behind one another on a connection, `Expect: 100-continue`, a
// request body that is not read. Over simulated streams with a virtual clock. How the last bytes go
// out is in http_rooms_ends_test.cpp, random pages in http_rooms_random_test.cpp.
#include "rooms_twin.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// Bytes that say where they stand.
std::string counted(std::size_t size, char from) {
  std::string made(size, ' ');
  for (std::size_t i = 0; i < size; ++i)
    made[i] = static_cast<char>(from + static_cast<char>(i * 7 % 23));
  return made;
}

struct wire_site {
  exec::executor* ex = nullptr;
  buffer_pool* pool = nullptr;
  std::string body_got;
  bool body_failed = false, flushed = false, finished = false, taken = true;
  int returned = 0;

  task<void> pause(duration time) { (void)co_await ex->sleep_for(time); }
  static bool put(auto& out, http::room& in, std::string_view text, io::write_level level) {
    http::slice piece = in.slice(0, text.size());
    std::memcpy(piece.bytes().data(), text.data(), text.size());
    in.consume(text.size());
    return out.write(std::move(piece), level);
  }
  task<void> read_all_of(auto& body) {
    for (;;) {
      auto piece = co_await body.read();
      body_failed = !piece.has_value();
      if (!piece || piece->empty())
        co_return;
      body_got.append(reinterpret_cast<const char*>(piece->data()), piece->size());
    }
  }

  task<bool> shapes(std::string_view path, auto& out) {
    auto buf = co_await out.send_room();
    if (path == "/sketch") { // filled in one order, and written in the other
      http::slice second = buf.slice(0, 6);
      http::slice first = buf.slice(6, 6);
      std::memcpy(second.bytes().data(), "second", 6);
      std::memcpy(first.bytes().data(), "first ", 6);
      out.write(std::move(first), io::more);
      out.write(std::move(second), io::flush);
      buf.consume(12);
    } else if (path == "/waits") {
      put(out, buf, "abc", io::more);
      put(out, buf, "de", io::more);
      co_await out.write(std::string_view("text"));
      put(out, buf, "f", io::more);
      co_await pause(milliseconds(1));
      put(out, buf, "g", io::more);
    } else if (path == "/long" || path == "/long-waits") { // long and short ones in turns
      for (const auto& [size, from] :
           {std::pair{5000, 'a'}, {10, 'A'}, {3000, 'a'}, {1024, 'A'}, {1023, 'a'}, {6000, 'A'}})
        put(out, buf, counted(static_cast<std::size_t>(size), from), io::more);
      if (path == "/long-waits")
        co_await pause(milliseconds(1));
    } else if (path == "/late-204") {
      put(out, buf, "nobody reads this", io::more);
      out.status = 204;
    } else {
      co_return false;
    }
    co_return true;
  }
  static std::string long_page() {
    return counted(5000, 'a') + counted(10, 'A') + counted(3000, 'a') + counted(1024, 'A') +
           counted(1023, 'a') + counted(6000, 'A');
  }
  task<bool> bodies(std::string_view path, auto& body, auto& out) {
    if (path.starts_with("/declared-")) {
      out.content_length = 5;
      auto buf = co_await out.send_room();
      const std::string_view text = path.substr(10);
      taken = put(out, buf, text.substr(0, 3), io::more);
      if (path == "/declared-waits+")
        co_await pause(milliseconds(1));
      taken = taken && put(out, buf, text.substr(3), io::more);
      finished = co_await out.finish();
    } else if (path == "/echo" || path == "/early-echo") {
      auto buf = co_await out.send_room();
      if (path == "/early-echo") {
        put(out, buf, "start ", io::flush);
        co_await pause(milliseconds(1));
      }
      co_await read_all_of(body);
      put(out, buf, "read " + std::to_string(body_got.size()), io::more);
    } else if (path == "/ignores" || path == "/ignores-asked") {
      auto buf = co_await out.send_room();
      put(out, buf, "no", path == "/ignores" ? io::more : io::write);
    } else {
      co_return false;
    }
    co_return true;
  }
  task<void> flushes(auto& out) {
    auto buf = co_await out.send_room();
    put(out, buf, std::string(3000, 'f'), io::more);
    flushed = co_await out.flush();
  }
  task<void> writes_behind(auto& out) {
    auto buf = co_await out.send_room();
    for (int i = 0; i < 20 && buf; ++i) {
      put(out, buf, "behind", io::more);
      co_await pause(microseconds(200));
    }
  }
  task<bool> times(std::string_view path, auto& out) {
    if (path == "/sleeps") { // says nothing for long
      co_await pause(milliseconds(50));
      auto buf = co_await out.send_room();
      put(out, buf, "awake", io::more);
    } else if (path == "/flush-after") { // all has gone, with io::write
      auto buf = co_await out.send_room();
      put(out, buf, "all", io::write);
      co_await pause(milliseconds(1));
      flushed = co_await out.flush();
      co_await pause(milliseconds(1));
      flushed = flushed && co_await out.flush();
    } else if (path == "/two") {
      co_await vtr::when_all(flushes(out), writes_behind(out));
    } else if (path == "/throws-late") {
      auto buf = co_await out.send_room();
      put(out, buf, "half", io::flush);
      co_await pause(milliseconds(1));
      throw std::runtime_error("midway");
    } else if (path == "/brimful") { // two long slices fill a send to its last byte
      const std::size_t half = pool->buffer_size() / 2;
      auto first = co_await out.send_room();
      auto second = co_await out.send_room();
      put(out, first, std::string(half, 'x'), io::more);
      put(out, second, std::string(half, 'y'), io::more);
      second.consume(1); // a gap: neighbors become one slice
      put(out, second, "tail", io::more);
      co_await pause(milliseconds(50));
    } else if (path == "/slow-tail") { // flushed, a last part behind it
      auto buf = co_await out.send_room();
      put(out, buf, std::string(2000, 's'), io::more);
    } else {
      co_return false;
    }
    co_return true;
  }
  task<bool> trailing(std::string_view path, auto& out) {
    static const std::string longer(5000, 't'), most(1500, 'm');
    if (path == "/trailer-too-long") {
      (void)out.add_trailer("x-long", longer);
    } else if (path == "/trailer-apart") { // no room for it behind the body
      (void)out.add_trailer("x-most", most);
      auto buf = co_await out.send_room();
      for (int i = 0; i < 3; ++i) { // short ones, which are copied, with a gap between them
        put(out, buf, std::string(900, 'b'), io::more);
        buf.consume(1);
      }
    } else {
      co_return false;
    }
    finished = co_await out.finish();
    co_return true;
  }

  task<void> stream(const http::request_head& head, auto& body, http::room_stream auto& out) {
    const std::string path(head.target);
    bool known = co_await bodies(path, body, out);
    if (!known)
      known = co_await times(path, out);
    if (!known)
      known = co_await trailing(path, out);
    if (!known)
      known = co_await shapes(path, out);
    if (!known)
      out.status = 404;
    ++returned;
  }
};

// The same with a whole answer for /plain, which can be held for the answer behind it.
struct mixed_wire : wire_site {
  bool streams(const http::request_head& head) const noexcept { return head.target != "/plain"; }
  task<void> operator()(const http::request&, http::response& rs) {
    (void)rs.write("plain");
    co_return;
  }
};

std::string get(std::string_view path, std::string_view version = "1.1") {
  return "GET " + std::string(path) + " HTTP/" + std::string(version) + "\r\nHost: a\r\n\r\n";
}

// A few parts with a pause behind each, and another answer that the handler ends itself; as text,
// and in the same words by a handler with rooms.
struct text_parts {
  exec::executor* ex = nullptr;
  task<void> parts(const http::request_head& head, auto& out) {
    const bool ends = head.target == "/ends";
    for (int i = 0; i < 3; ++i) {
      (void)co_await out.write(std::string_view("part "));
      if (i == 2 && !ends) // the last part goes with the end
        co_return;
      (void)co_await out.flush();
      (void)co_await ex->sleep_for(milliseconds(1));
    }
    if (ends)
      (void)co_await out.finish();
  }
  task<void> stream(const http::request_head& head, auto&, auto& out) { return parts(head, out); }
};
struct room_parts : text_parts {
  task<void> stream(const http::request_head& head, auto&, http::room_stream auto& out) {
    return parts(head, out);
  }
};

// Each frame is refused in its turn, over HTTP/1.0: how many of them cut an answer that had begun.
// A refusal before that is answered (`answers_first`), but for text whose first send it was.
template <class Site>
int cut_by_a_refusal(bool answers_first) {
  int cut = 0;
  (void)each_refused<Site>(
      get("/parts", "1.0"), [](auto&) {}, [](auto&, const wire_answer& s) { return s.closed; },
      [&](const wire_answer& s, bool refused, bool connections_own) {
        CHECK(refused || !s.broken);
        if (s.status == 200)
          CHECK(s.broken || s.got == "part part part ");
        else
          CHECK(refused &&
                (s.status >= 500 || (s.status == 0 && (connections_own || !answers_first))));
        cut += s.status == 200 && s.broken;
      });
  return cut;
}
template <class Site>
void ends_before_its_body() {
  over_http1::twin<Site> f(ends::options{});
  f.cfg.body_timeout = seconds(1);
  wire_answer& s = f.send("POST /ends HTTP/1.0\r\nHost: a\r\nContent-Length: 50\r\n\r\nonly this");
  REQUIRE(f.until([&] { return s.closed; }));
  CHECK_EQ(s.got, "part part part ");
  CHECK(!s.broken);
}

using site = over_http1::twin<wire_site>;
using small_site = over_http1_of<4096>::twin<wire_site>;

std::string post(std::string_view path, std::string_view body, std::string_view fields = "") {
  return "POST " + std::string(path) +
         " HTTP/1.1\r\nHost: a\r\nContent-Length: " + std::to_string(body.size()) + "\r\n" +
         std::string(fields) + "\r\n" + std::string(body);
}
std::uint32_t writes_of(const wire_answer& one) {
  const auto modes = one.client.peer_write_modes();
  return modes.more + modes.write + modes.flush + modes.ended;
}

} // namespace

TEST_CASE("http rooms: a page that doesn't wait is one send with its length, in the order of its "
          "writes") {
  site f(ends::options{});
  wire_answer& s = f.ask("/sketch");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.got, "first second");
  CHECK_EQ(s.length, "12");
  CHECK_EQ(writes_of(s), 1u);
  CHECK_EQ(s.client.peer_write_modes().flush, 1u);
}

TEST_CASE("http rooms: what a handler wrote before it waited is one chunk, text among the slices, "
          "and the last chunk goes with the rest") {
  site f(ends::options{});
  wire_answer& s = f.ask("/waits");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.got, "abcdetextfg");
  CHECK(s.raw.ends_with("\r\n\r\na\r\nabcdetextf\r\n1\r\ng\r\n0\r\n\r\n"));
  CHECK_EQ(writes_of(s), 2u);
}

TEST_CASE(
    "http rooms: long slices go from where they lie and short ones beside them, in one send") {
  for (const char* const path : {"/long", "/long-waits"}) {
    site f(ends::options{});
    wire_answer& s = f.ask(path);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK(s.got == wire_site::long_page());
    CHECK_EQ(writes_of(s), std::string_view(path) == "/long" ? 1u : 2u);
    f.pass(milliseconds(1));
    CHECK_EQ(f.held(), 0u);
  }
}

TEST_CASE("http rooms: what a full send leaves in the list goes while the handler still waits") {
  site f(ends::options{});
  wire_answer& s = f.ask("/brimful");
  REQUIRE(f.until([&] { return !s.got.empty(); }));
  f.pass(milliseconds(5));
  CHECK_EQ(f.h.returned, 0);
  CHECK(s.got.ends_with("yytail"));
  CHECK_EQ(writes_of(s), 2u);
}

TEST_CASE("http rooms: a declared length is kept, and one that is not met closes the connection") {
  const auto asked = [](const char* path, bool finishes, bool takes) {
    site f(ends::options{});
    wire_answer& s = f.send(get(path) + get("/sketch"));
    (void)f.until([&] { return s.ended && f.h.returned != 0; });
    f.pass(milliseconds(5));
    CHECK_EQ(f.h.finished, finishes);
    CHECK_EQ(f.h.taken, takes);
    CHECK_EQ(s.closed, !finishes);
    CHECK_EQ(f.h.returned, finishes ? 2 : 1); // nothing is read behind a broken one
    return s.got;
  };
  CHECK_EQ(asked("/declared-12345", true, true), "12345");
  CHECK_EQ(asked("/declared-1234", false, true), "1234");
  CHECK_EQ(asked("/declared-123456", false, false), ""); // too much, before anything has gone
  CHECK_EQ(asked("/declared-waits+", false, false), "wai");
}

TEST_CASE("http rooms: over HTTP/1.0 the close ends the body, and a throw in it is a reset") {
  site f(ends::options{});
  wire_answer& whole = f.send(get("/waits", "1.0"));
  wire_answer& cut = f.send(get("/throws-late", "1.0"));
  wire_answer& chunked = f.send(get("/throws-late"));
  REQUIRE(f.until([&] { return whole.closed && cut.closed && chunked.closed; }));
  CHECK_EQ(whole.got, "abcdetextfg");
  CHECK(!whole.reset);
  CHECK(!whole.raw.contains("Transfer-Encoding"));
  CHECK(cut.broken);
  CHECK_EQ(chunked.got, "half");
  CHECK(chunked.reset); // no last chunk says so, and an orderly close loses nothing
  CHECK(!chunked.broken);
}

TEST_CASE("http rooms: over HTTP/1.0 an answer that a refused frame cuts ends with a reset, with "
          "rooms and as text") {
  CHECK(cut_by_a_refusal<room_parts>(true) > 0); // (Clang takes few frames: one for the text)
  CHECK(cut_by_a_refusal<text_parts>(false) > 0);
}

TEST_CASE(
    "http rooms: over HTTP/1.0 an answer that its handler ended stays whole when the request's "
    "body doesn't come, with rooms and as text") {
  ends_before_its_body<room_parts>();
  ends_before_its_body<text_parts>();
}

TEST_CASE("http rooms: answers follow one another on a connection, behind a HEAD and a late 204 "
          "too") {
  for (const char* const path : {"/sketch", "/waits", "/long-waits", "/late-204"}) {
    for (const bool head : {false, true}) {
      site f(ends::options{});
      const std::string first = get(path);
      wire_answer& s =
          f.send((head ? "HEAD" + first.substr(3) : first) + get("/waits") + get("/sketch"), head);
      REQUIRE(f.until([&] { return f.h.returned == 3; }));
      f.pass(milliseconds(1));
      const answer_bytes second = wire_answer::looked_at(s.behind);
      const answer_bytes third = wire_answer::looked_at(second.behind);
      CHECK_EQ(second.got, "abcdetextfg");
      CHECK_EQ(third.got, "first second");
      CHECK(third.behind.empty());
      CHECK(!s.closed);
      CHECK_EQ(f.held(), 0u);
    }
  }
}

TEST_CASE("http rooms: an answer that was held goes before a handler that says nothing for long, "
          "and with the first send of one that writes") {
  over_http1::twin<mixed_wire> f(ends::options{});
  wire_answer& s = f.send(get("/plain") + get("/sleeps"));
  f.pass(milliseconds(5));
  CHECK_EQ(s.got, "plain");
  CHECK(s.behind.empty());
  REQUIRE(f.until([&] { return wire_answer::looked_at(s.behind).got == "awake"; }));
  for (const char* const path : {"/sketch", "/long"}) {
    wire_answer& both = f.send(get("/plain") + get(path));
    REQUIRE(f.until([&] { return wire_answer::looked_at(both.behind).ended; }));
    CHECK_EQ(both.got, "plain");
    CHECK(wire_answer::looked_at(both.behind).got ==
          (std::string_view(path) == "/long" ? wire_site::long_page() : "first second"));
  }
}

TEST_CASE("http rooms: a request body is read beside them, asked for with 100 Continue before the "
          "head and never behind it") {
  const std::string body = counted(40'000, 'a');
  const std::string expect = "Expect: 100-continue\r\n";
  for (const bool early : {false, true}) {
    site f(ends::options{});
    const std::string all = post(early ? "/early-echo" : "/echo", body, expect);
    const std::size_t head = all.find("\r\n\r\n") + 4;
    wire_answer& s = f.send(all.substr(0, head));
    REQUIRE(f.until([&] { return early ? s.got == "start " : s.continues == 1; }));
    f.pass(milliseconds(5));
    CHECK_EQ(s.continues, early ? 0 : 1);
    f.also(s, all.substr(head));
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.got, early ? "start read 40000" : "read 40000");
    CHECK_EQ(s.continues, early ? 0 : 1);
    CHECK(f.h.body_got == body);
    CHECK(!f.h.body_failed);
  }
  site f(ends::options{}); // a client that doesn't wait for it
  wire_answer& s = f.send(post("/echo", body, expect) + get("/sketch"));
  REQUIRE(f.until([&] { return f.h.returned == 2; }));
  f.pass(milliseconds(1));
  CHECK_EQ(s.got, "read 40000");
  CHECK_EQ(wire_answer::looked_at(s.behind).got, "first second");
}

TEST_CASE("http rooms: a body that is not read is discarded, before an answer that is not due and "
          "after one that is") {
  for (const bool asked : {false, true}) {
    site f(ends::options{});
    const std::string all = post(asked ? "/ignores-asked" : "/ignores", std::string(5000, 'b'));
    wire_answer& s = f.send(all.substr(0, 3000));
    f.pass(milliseconds(10));
    CHECK_EQ(s.ended, asked);
    f.also(s, all.substr(3000) + get("/sketch"));
    REQUIRE(f.until([&] { return f.h.returned == 2; }));
    f.pass(milliseconds(1));
    CHECK_EQ(s.got, "no");
    CHECK_EQ(s.length, "2");
    CHECK_EQ(wire_answer::looked_at(s.behind).got, "first second");
  }
}

TEST_CASE("http rooms: an answer without its request's body, for which the client still waits, "
          "closes the connection and says so") {
  for (const char* const path : {"/ignores", "/ignores-asked"}) {
    site f(ends::options{});
    const std::string all = post(path, std::string(5000, 'b'), "Expect: 100-continue\r\n");
    wire_answer& s = f.send(all.substr(0, all.find("\r\n\r\n") + 4));
    REQUIRE(f.until([&] { return s.closed; }));
    CHECK_EQ(s.got, "no");
    CHECK_EQ(s.continues, 0);
    CHECK(!s.reset);
    CHECK(s.raw.contains("Connection: close\r\n"));
  }
}

TEST_CASE("http rooms: a flush after all went with io::write makes one send, and a second none") {
  site f(ends::options{});
  wire_answer& s = f.ask("/flush-after");
  REQUIRE(f.until([&] { return s.got == "all"; }));
  REQUIRE(f.until([&] { return f.h.returned == 1; }));
  CHECK(f.h.flushed);
  CHECK_EQ(s.client.peer_write_modes().flush, 1u);
}

TEST_CASE("http rooms: a flush beside another writer leaves nothing of its own with a layer that "
          "holds what has more behind it") {
  site f({.takes = 1000, .latency = microseconds(100)});
  f.pipe.holds_more = true;
  wire_answer& s = f.ask("/two");
  REQUIRE(f.until([&] { return f.h.flushed; }));
  f.pass(milliseconds(1)); // the last of it is on its way
  CHECK_EQ(count(s.got, "f"), 3000u);
  CHECK_EQ(f.h.returned, 0);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(count(s.got, "behind"), 20u);
}

TEST_CASE(
    "http rooms: trailers go in a send of their own when the body's has no place for them, and "
    "fail the answer when no buffer has") {
  small_site f(ends::options{});
  wire_answer& apart = f.ask("/trailer-apart");
  REQUIRE(f.until([&] { return apart.ended; }));
  CHECK(!apart.reset);
  CHECK(f.h.finished);
  CHECK(apart.got == std::string(2700, 'b'));
  CHECK_EQ(writes_of(apart), 2u);
  CHECK_EQ(apart.trailers, "x-most: " + std::string(1500, 'm') + "\n");
  wire_answer& over = f.ask("/trailer-too-long");
  REQUIRE(f.until([&] { return over.closed; }));
  CHECK(!f.h.finished);
  CHECK(over.reset);
}

TEST_CASE(
    "http rooms: a connection that is destroyed under a send gives every buffer back when the "
    "stream is done with it") {
  for (const char* const path : {"/long-waits", "/slow-tail", "/two"}) {
    site f({.takes = 0});
    auto [client, server] = sim::legacy::make_stream_pair(f.b, f.pipe);
    REQUIRE(f.run(send_text(client, f.client_pool.try_acquire(), get(path))));
    std::optional<task<void>> serving = f.serves(std::move(server));
    serving->handle().resume();
    f.pass(milliseconds(10));
    CHECK(f.held() != 0);
    serving.reset();
    client.close();
    f.pass(milliseconds(10));
    CHECK_EQ(f.held(), 0u);
  }
}
