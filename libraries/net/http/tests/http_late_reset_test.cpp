// An answer that only a reset can cut, behind a finished one that is still on its way: the reset
// waits for `linger`, or the client would lose both (RFC 9293 3.10.7.4: a reset flushes what the
// receiver has queued, and abort() drops what wasn't sent). With rooms and as text, over simulated
// streams, TLS and the native TCP stack. And what may not wait: the first answer of a connection,
// a client that has gone, a server told to cut.
#include "rooms_below.hpp"
#include "rooms_twin.hpp"
#include <stdexcept>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

namespace {

// /page is a whole answer with its length, as long as `page` says. Every other path sends its head
// and "part", and throws.
struct text_site {
  std::size_t page = 3000;
  instant threw{};
  exec::executor* ex = nullptr;
  task<void> parts(const http::request_head& head, auto& out) {
    if (head.target == "/page") {
      out.content_length = page;
      for (std::size_t left = page; left != 0;) {
        const std::size_t piece = std::min<std::size_t>(left, 1000);
        (void)co_await out.write(std::string(piece, 'p'));
        left -= piece;
      }
      co_return;
    }
    if (head.target == "/throws-declared")
      out.content_length = 10;
    (void)co_await out.write(std::string_view("part"));
    if (head.target == "/throws-unflushed") { // the stream may still have all of it
      (void)co_await out.write(std::string(5000, 'u'));
      (void)co_await ex->sleep_for(microseconds(1));
    } else {
      (void)co_await out.flush();
    }
    threw = ex->now();
    throw std::runtime_error("behind the head");
  }
  task<void> stream(const http::request_head& head, auto&, auto& out) { return parts(head, out); }
};
struct room_site : text_site {
  task<void> stream(const http::request_head& head, auto&, http::room_stream auto& out) {
    return parts(head, out);
  }
};

std::string get(std::string_view path, std::string_view version) {
  return "GET " + std::string(path) + " HTTP/" + std::string(version) + "\r\nHost: a\r\n\r\n";
}
const std::string both = get("/page", "1.1") + get("/throws", "1.0");

template <class Site, class Below = simulated_below>
using site_over = typename over_http1_of<4096, 1, false, Below>::template twin<Site>;

// The first answer comes whole, and the second is seen to be cut.
template <class Site, class Below>
void page_arrives(std::size_t page, const ends::options& of, std::string_view version,
                  std::string_view next = "/throws-unflushed") {
  site_over<Site, Below> f(of);
  f.h.page = page;
  auto& s = f.send(get("/page", "1.1") + get(next, version));
  REQUIRE(f.until([&] { return f.connections() == 0; }, seconds(30)));
  REQUIRE(f.until([&] { return s.closed; }, seconds(30)));
  CHECK_EQ(s.got.size(), page);
  CHECK(s.ended);
  CHECK(version != "1.0" || s.broken);
  answer_bytes second;
  second.raw = s.behind;
  second.closed = true;
  second.broken = s.broken;
  second.look();
  CHECK(!second.ended || second.reset);
  CHECK_EQ(f.held(), 0u);
}
constexpr ends::options slow{.takes = 250, .latency = milliseconds(10)};

} // namespace

TEST_CASE("http late reset: a finished answer arrives whole though the next one is cut, over TLS") {
  const ends::options slower{.takes = 50, .latency = milliseconds(10)};
  for (const char* const version : {"1.0", "1.1"}) {
    for (const std::size_t page : {1, 75, 300}) {
      page_arrives<text_site, secure_below>(page, slower, version);
      page_arrives<room_site, secure_below>(page, slower, version);
    }
    for (const std::size_t page : {300, 1000, 4000, 9000}) {
      page_arrives<text_site, secure_below>(page, slow, version);
      page_arrives<room_site, secure_below>(page, slow, version);
    }
  }
}

TEST_CASE("http late reset: a finished answer arrives whole though the next one is cut, over the "
          "native TCP stack") {
  for (const char* const version : {"1.0", "1.1"})
    for (const std::size_t page : {1000, 20'000, 40'000, 60'000, 100'000})
      for (const char* const next : {"/throws", "/throws-unflushed"}) {
        page_arrives<text_site, native_below>(page, {.takes = 65535}, version, next);
        page_arrives<room_site, native_below>(page, {.takes = 65535}, version, next);
      }
}

TEST_CASE("http late reset: a client that has sent all and closed its side gets the finished "
          "answer too") {
  site_over<text_site, secure_below> f(slow);
  auto& s = f.send(get("/page", "1.1") + get("/throws-unflushed", "1.0"));
  REQUIRE(f.until([&] { return f.h.threw != instant{}; }));
  (void)s.client.shutdown_write();
  f.pass(milliseconds(1)); // the server has seen it
  CHECK(s.got.size() < 3000);
  CHECK_EQ(f.connections(), 1u);
  REQUIRE(f.until([&] { return s.closed; }, seconds(30)));
  CHECK_EQ(s.got.size(), 3000u);
  CHECK(s.broken);
}

TEST_CASE("http late reset: the first answer of a connection is reset at once") {
  site_over<text_site> f(ends::options{});
  wire_answer& s = f.send(get("/throws", "1.0"));
  REQUIRE(f.until([&] { return f.connections() == 0; }));
  CHECK(f.now() == f.h.threw);
  REQUIRE(f.until([&] { return s.closed; }));
  CHECK(s.broken);
}

TEST_CASE("http late reset: a client that goes on sending, or takes nothing more, holds the "
          "connection for no longer than linger") {
  for (const bool sends : {false, true}) {
    site_over<text_site> f(ends::options{});
    wire_answer& s = f.send(both);
    REQUIRE(f.until([&] { return f.h.threw != instant{}; }));
    f.stops_reading();
    for (int ms = 0; f.connections() != 0 && ms < 3000; ++ms) {
      if (sends && ms % 50 == 0)
        f.also(s, std::string(500, '#'));
      f.pass(milliseconds(1));
    }
    REQUIRE(f.connections() == 0);
    CHECK(f.now() - f.h.threw >= f.cfg.linger);
    CHECK(f.now() - f.h.threw <= f.cfg.linger + milliseconds(1));
    CHECK_EQ(f.held(), 0u);
  }
}

TEST_CASE("http late reset: a client that has gone, or the server's cut, ends the wait at once") {
  for (const bool gone : {false, true}) {
    io::cancel_source cut;
    site_over<text_site> f(ends::options{});
    f.cfg.cut = cut.token();
    wire_answer& s = f.send(both);
    REQUIRE(f.until([&] { return f.h.threw != instant{}; }));
    f.pass(milliseconds(100));
    CHECK_EQ(f.connections(), 1u);
    const instant at = f.now();
    if (gone)
      s.client.abort();
    else
      cut.request_cancel();
    REQUIRE(f.until([&] { return f.connections() == 0; }));
    CHECK(f.now() - at <= milliseconds(1));
  }
}

TEST_CASE("http late reset: text over HTTP/1.1 that is cut behind its head closes in good order, "
          "for its framing says so") {
  site_over<text_site> f(ends::options{});
  wire_answer& chunked = f.send(get("/throws", "1.1"));
  wire_answer& declared = f.send(get("/throws-declared", "1.0"));
  REQUIRE(f.until([&] { return chunked.closed && declared.closed; }));
  for (const wire_answer* each : {&chunked, &declared}) {
    CHECK_EQ(each->status, 200);
    CHECK_EQ(each->got, "part");
    CHECK(each->reset); // the client knows that it isn't whole
    CHECK(!each->broken);
  }
}
