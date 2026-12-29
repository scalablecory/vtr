// web::serve with web::h2 and without https, on a made-up network: what a connection's first bytes
// make of it, and what becomes of one that sends too few.
#include "http2_caller.hpp"
#include "lamp_house.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <vtr/http2/frame.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h2.hpp>

using namespace lamp_house;

namespace {

// What the scenes below leave for their checks.
std::vector<answer> answers;
bool closed = false;
time::duration waited{};

std::vector<wanted> a_page_and_a_switch() { return {{"/porch"}, {"/porch/on", "PUT"}}; }

// HTTP/2's own beginning, and a SETTINGS frame with nothing in it.
std::string preface() {
  return std::string(reinterpret_cast<const char*>(http2::client_preface.data()),
                     http2::client_preface.size());
}
const std::string settings("\0\0\0\4\0\0\0\0\0", 9);
const std::string settings_seen("\0\0\0\4\1\0\0\0\0", 9);

// The frames of a request for `path` (shorter than 127 letters), and of one that is taken back.
std::string request(std::string_view path, char stream) {
  std::string fields = "\x82\x86"; // GET, http
  fields += '\x04';
  fields += static_cast<char>(path.size());
  fields += path;
  fields += "\x01\x09localhost";
  std::string all{'\0', '\0', static_cast<char>(fields.size()), '\1', '\5', '\0', '\0', '\0'};
  return all + stream + fields;
}
std::string taken_back(char stream) {
  return std::string("\0\0\4\3\0\0\0\0", 8) + stream + std::string("\0\0\0\x08", 4);
}
// How often `part` is in `text`.
std::size_t times_in(std::string_view text, std::string_view part) {
  std::size_t count = 0;
  for (std::size_t at = text.find(part); at != text.npos; at = text.find(part, at + 1))
    ++count;
  return count;
}

// Says `text`, and waits until the server closes.
task<void> say_and_wait(scene& on, std::string text) {
  caller one(on.net);
  (void)co_await one.connect();
  const time::instant begun = on.net.loop().now();
  if (!text.empty())
    (void)co_await one.say(std::move(text));
  on.got.push_back(co_await one.hear(1_min));
  waited = on.net.loop().now() - begun;
  closed = one.closed;
}

} // namespace

TEST_CASE("web server h2c: a client that begins with HTTP/2 gets it, beside one of HTTP/1.1") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        clear_http2_caller one(on.net);
        co_await one.connect();
        answers = co_await one.ask(a_page_and_a_switch());
        on.got.push_back(co_await answer_to(on.net, get("/porch")));
        co_await one.close();
        on.stop();
      },
      web::h2{});
  REQUIRE(answers.size() == 2u);
  CHECK_EQ(answers[0].status, 200);
  CHECK(!answers[0].text.empty());
  CHECK_EQ(answers[1].status, 204);
  CHECK(at.home.lamp);
  CHECK(has(at.got[0], "HTTP/1.1 200 OK"));
  CHECK(has(at.got[0], "\r\n\r\non"));
}

TEST_CASE("web server h2c: HTTP/2's beginning may come a byte at a time") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        for (const char byte : preface() + settings) {
          (void)co_await one.say(std::string(1, byte));
          (void)co_await on.sleep(10_ms);
        }
        on.got.push_back(co_await one.hear());
        on.stop();
      },
      web::h2{});
  REQUIRE(at.got[0].size() > 9u);
  CHECK_EQ(at.got[0][3], '\4'); // SETTINGS, the server's
  CHECK(has(at.got[0], settings_seen));
}

TEST_CASE("web server h2c: a request that begins like HTTP/2 loses nothing") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say("P");
        (void)co_await on.sleep(100_ms);
        (void)co_await one.say("UT /porch/on HTTP/1.1\r\nHost: localhost\r\n"
                               "Content-Length: 0\r\n\r\n" +
                               get("/porch"));
        on.got.push_back(co_await one.hear());
        (void)co_await one.say(get("/nowhere"));
        on.got.push_back(co_await one.hear());
        caller longer(on.net);
        (void)co_await longer.connect();
        (void)co_await longer.say("PRI * HTTP/");
        (void)co_await on.sleep(100_ms);
        (void)co_await longer.say("1.1\r\nHost: localhost\r\n\r\n");
        on.got.push_back(co_await longer.hear());
        on.stop();
      },
      web::h2{});
  CHECK(at.home.lamp);
  CHECK(has(at.got[0], "HTTP/1.1 204"));
  CHECK(has(at.got[0], "\r\n\r\non"));
  CHECK(has(at.got[1], "HTTP/1.1 404"));
  CHECK(at.got[2].starts_with("HTTP/1.1 "));
}

TEST_CASE("web server h2c: a request to change to HTTP/2 is answered in HTTP/1.1") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        on.got.push_back(
            co_await answer_to(on.net, "GET /porch HTTP/1.1\r\nHost: localhost\r\n"
                                       "Connection: Upgrade, HTTP2-Settings\r\nUpgrade: h2c\r\n"
                                       "HTTP2-Settings: AAMAAABkAAQAAP__\r\n\r\n"));
        on.stop();
      },
      web::h2{});
  CHECK(has(at.got[0], "HTTP/1.1 200 OK"));
}

TEST_CASE("web server h2c: a client that says nothing, or stops in the middle, is let go") {
  scene quiet, half;
  play(
      quiet,
      [](scene& on) -> task<void> {
        co_await say_and_wait(on, "");
        on.stop();
      },
      web::h2{}, web::times{.silence = 7_s, .head = 3_s});
  CHECK(closed);
  CHECK(quiet.got[0].empty());
  CHECK(waited >= 7_s);
  CHECK(waited < 8_s);
  play(
      half,
      [](scene& on) -> task<void> {
        co_await say_and_wait(on, preface().substr(0, 23));
        on.stop();
      },
      web::h2{}, web::times{.silence = 7_s, .head = 3_s});
  CHECK(closed);
  CHECK(half.got[0].empty());
  CHECK(waited >= 3_s);
  CHECK(waited < 4_s);
}

TEST_CASE("web server h2c: the server's end does not wait for a client that has begun nothing") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        auto stop_soon = [](scene& of) -> task<void> {
          (void)co_await of.sleep(1_s);
          of.stop();
        };
        co_await when_all(stop_soon(on), say_and_wait(on, "PRI * HT"), say_and_wait(on, ""));
      },
      web::h2{});
  CHECK(closed);
  CHECK(at.ended - at.stopped < 100_ms);
}

TEST_CASE("web server h2c: a client that goes leaves the places of all its requests") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        for (int round = 0; round < 5; ++round) {
          caller gone(on.net);
          (void)co_await gone.connect();
          (void)co_await gone.say(preface() + settings + request("/think", 1) +
                                  request("/think", 3) + request("/think", 5));
          (void)co_await on.sleep(100_ms);
          on.got.push_back(std::to_string(on.home.thinking));
          gone.hang_up();
          (void)co_await on.sleep(100_ms);
          on.got.push_back(std::to_string(on.home.thinking));
        }
        clear_http2_caller one(on.net);
        co_await one.connect();
        answers = co_await one.ask(times(3, {"/think"}));
        co_await one.close();
        on.stop();
      },
      web::h2{}, web::limits{.requests = 3});
  REQUIRE(at.got.size() == 10u);
  for (std::size_t i = 0; i < 10; i += 2) {
    CHECK_EQ(at.got[i], "3");
    CHECK_EQ(at.got[i + 1], "0");
  }
  CHECK_EQ(with_status(answers, 200), 3u);
}

TEST_CASE(
    "web server h2c: a request that is taken back leaves its place, and its connection stays") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(preface() + settings);
        char stream = 1;
        for (int round = 0; round < 5; ++round, stream += 4) {
          const char next = static_cast<char>(stream + 2);
          (void)co_await one.say(request("/think", stream) + request("/think", next));
          (void)co_await on.sleep(100_ms);
          on.got.push_back(std::to_string(on.home.thinking));
          (void)co_await one.say(taken_back(stream) + taken_back(next));
          (void)co_await on.sleep(100_ms);
          on.got.push_back(std::to_string(on.home.thinking));
        }
        (void)co_await one.hear();
        const char next = static_cast<char>(stream + 2);
        (void)co_await one.say(request("/think", stream) + request("/think", next));
        on.got.push_back(co_await one.hear(3_s));
        on.stop();
      },
      web::h2{}, web::limits{.requests = 2});
  REQUIRE(at.got.size() == 11u);
  for (std::size_t i = 0; i < 10; i += 2) {
    CHECK_EQ(at.got[i], "2");
    CHECK_EQ(at.got[i + 1], "0");
  }
  CHECK_EQ(times_in(at.got[10], "thought"), 2u);
}

TEST_CASE("web server h2c: the server's end tells an idle connection, and does not wait for it") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(preface() + settings + request("/porch", 1));
        on.got.push_back(co_await one.hear());
        on.stop();
        on.got.push_back(co_await one.hear());
        closed = one.closed;
      },
      web::h2{});
  CHECK(has(at.got[0], "off"));
  REQUIRE(at.got[1].size() >= 9u);
  CHECK_EQ(at.got[1][3], '\7'); // GOAWAY
  CHECK(closed);
  CHECK(at.ended - at.stopped < 2_s);
}

TEST_CASE("web server h2c: at the server's end a slow page is still answered") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        clear_http2_caller one(on.net);
        co_await one.connect();
        auto stop_later = [](scene& of) -> task<void> {
          (void)co_await of.sleep(1_s);
          of.stop();
        };
        auto ask = [](clear_http2_caller& it) -> task<void> {
          answers = co_await it.ask(times(1, {"/think"}));
        };
        co_await when_both(stop_later(on), ask(one));
      },
      web::h2{});
  REQUIRE(answers.size() == 1u);
  CHECK_EQ(answers[0].came, http2::outcome::complete);
  CHECK_EQ(answers[0].text, "thought");
}
