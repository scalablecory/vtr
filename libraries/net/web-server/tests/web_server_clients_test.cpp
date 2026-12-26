// web::serve and clients that misbehave, on a network that the test makes up. Each costs its own
// connection and nobody else's; afterwards a good client is answered, no connection is left, and
// the server ends at once.
#include "lamp_house.hpp"

#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace lamp_house;

namespace {

// A page that is larger than what a connection buffers on its way.
constexpr std::size_t large = 1 << 20;
std::string_view book(house&) {
  static const std::string text(large, 'b');
  return text;
}
struct library_api
    : web::routes<web::get<"/porch", porch>, web::get<"/think", think>, web::get<"/book", book>,
                  web::events<"/news", news>, web::put<"/porch/on", turn_on>> {};

// What every case ends with.
task<void> good_client_and_end(scene& on) {
  const std::string answer = co_await answer_to(on.net, get("/porch"));
  CHECK(answer.ends_with("\r\n\r\noff"));
  on.stop();
}
void ended_at_once(const scene& at) { CHECK(at.ended - at.stopped < 10_ms); }

// A slow client's text, a byte each time.
task<bool> say_slowly(scene& on, caller& to, std::string text, time::duration each) {
  for (const char c : text) {
    bool said = false;
    try {
      said = co_await to.say(std::string(1, c));
    } catch (const vtr::connection_failure&) { // the server gave it up
    }
    if (!said)
      co_return false;
    (void)co_await on.sleep(each);
  }
  co_return true;
}

} // namespace

TEST_CASE("web server clients: one that sends a byte a second is given up after times::head") {
  scene at;
  play<library_api>(at, [](scene& on) -> task<void> {
    caller slow(on.net);
    (void)co_await slow.connect();
    const time::instant begun = on.net.loop().now();
    const bool all = co_await say_slowly(on, slow, get("/porch"), 1_s);
    CHECK(!all);
    const std::string last = co_await slow.hear();
    CHECK(slow.closed);
    CHECK(last.empty() || last.starts_with("HTTP/1.1 408"));
    CHECK(on.net.loop().now() - begun >= 10_s);
    CHECK(on.net.loop().now() - begun < 14_s);
    co_await good_client_and_end(on);
  });
  ended_at_once(at);
}

TEST_CASE("web server clients: one that is slow but in time is served") {
  scene at;
  play<library_api>(at, [](scene& on) -> task<void> {
    caller slow(on.net);
    (void)co_await slow.connect();
    const bool all = co_await say_slowly(on, slow, get("/porch"), 100_ms);
    CHECK(all);
    const std::string answer = co_await slow.hear();
    CHECK(answer.ends_with("\r\n\r\noff"));
    co_await good_client_and_end(on);
  });
  ended_at_once(at);
}

TEST_CASE("web server clients: one that connects and says nothing is closed after times::silence") {
  scene at;
  play<library_api>(at, [](scene& on) -> task<void> {
    caller silent(on.net);
    (void)co_await silent.connect();
    const time::instant begun = on.net.loop().now();
    const std::string none = co_await silent.hear(2_min);
    CHECK(none.empty());
    CHECK(silent.closed);
    CHECK(on.net.loop().now() - begun >= 29_s);
    CHECK(on.net.loop().now() - begun < 32_s);
    co_await good_client_and_end(on);
  });
  ended_at_once(at);
}

TEST_CASE("web server clients: a body that stops coming is a 408 after times::body") {
  scene at;
  play<library_api>(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(
        "PUT /porch/on HTTP/1.1\r\nHost: localhost\r\nContent-Length: 9\r\n\r\nab");
    const std::string answer = co_await one.hear(2_min);
    CHECK(answer.starts_with("HTTP/1.1 408"));
    CHECK(one.closed);
    CHECK(!on.home.lamp);
    co_await good_client_and_end(on);
  });
  ended_at_once(at);
}

TEST_CASE("web server clients: half a head and a hang-up, a thousand times, leave nothing") {
  scene at;
  play<library_api>(
      at,
      [](scene& on) -> task<void> {
        for (int i = 0; i < 1000; ++i) { // more often than there are places
          caller one(on.net);
          (void)co_await one.connect();
          (void)co_await one.say("GET /porch HTTP/1.1\r\nHo");
          one.hang_up();
        }
        (void)co_await on.sleep(1_ms);
        co_await good_client_and_end(on);
      },
      web::limits{.connections = 3});
  ended_at_once(at);
}

TEST_CASE("web server clients: a hang-up in the middle of an answer ends that answer alone") {
  scene at;
  play<library_api>(
      at,
      [](scene& on) -> task<void> {
        for (int i = 0; i < 50; ++i) {
          caller one(on.net), thinks(on.net);
          (void)co_await one.connect();
          (void)co_await thinks.connect();
          (void)co_await one.say(get("/book"));
          (void)co_await thinks.say(get("/think"));
          (void)co_await on.sleep(1_ms);
          one.hang_up();
          thinks.hang_up();
        }
        (void)co_await on.sleep(3_s); // the handlers, which nobody waits for any more
        CHECK_EQ(on.home.thinking, 0);
        co_await good_client_and_end(on);
      },
      web::limits{.connections = 2 * 50 + 1});
  ended_at_once(at);
}

TEST_CASE("web server clients: one that never reads its answer is cut off after times::sending") {
  scene at;
  play<library_api>(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/book"));
    (void)co_await on.sleep(29_s); // it still waits
    const std::string meanwhile = co_await answer_to(on.net, get("/porch"));
    CHECK(meanwhile.ends_with("\r\n\r\noff"));
    (void)co_await on.sleep(3_s);
    const std::string part = co_await one.hear();
    CHECK(one.closed);
    CHECK(part.size() < large);
    co_await good_client_and_end(on);
  });
  ended_at_once(at);
}

TEST_CASE("web server clients: one that never reads holds the end up for times::last_answers") {
  scene at;
  play<library_api>(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/book"));
    (void)co_await on.sleep(1_s);
    on.stop();
    (void)co_await on.sleep(20_s);
  });
  CHECK(at.ended - at.stopped >= 5_s);
  CHECK(at.ended - at.stopped < 5100_ms);
}

TEST_CASE("web server clients: a hundred requests in one piece are answered in their order") {
  scene at;
  play<library_api>(at, [](scene& on) -> task<void> {
    std::string all;
    for (int i = 0; i < 50; ++i)
      all += get("/porch") + get("/nowhere");
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(all);
    const std::string answers = co_await one.hear();
    std::size_t place = 0;
    int in_order = 0;
    for (; in_order < 100; ++in_order) {
      place = answers.find("HTTP/1.1 ", place);
      if (place == std::string::npos ||
          answers.substr(place + 9, 3) != (in_order % 2 == 0 ? "200" : "404"))
        break;
      ++place;
    }
    CHECK_EQ(in_order, 100);
    CHECK(answers.find("HTTP/1.1 ", place) == std::string::npos);
    CHECK(!one.closed);
    co_await good_client_and_end(on);
  });
  ended_at_once(at);
}

TEST_CASE("web server clients: one that speaks no HTTP is told so and closed") {
  scene at;
  play<library_api>(at, [](scene& on) -> task<void> {
    random::seeded_source chance(7);
    for (int i = 0; i < 200; ++i) {
      std::string noise(static_cast<std::size_t>(1 + i), '\0');
      (void)chance.fill(std::as_writable_bytes(std::span(noise)));
      noise += "\r\n\r\n";
      caller one(on.net);
      (void)co_await one.connect();
      (void)co_await one.say(noise);
      const std::string answer = co_await one.hear();
      CHECK(one.closed);
      CHECK(answer.empty() || answer.starts_with("HTTP/1.1 400") ||
            answer.starts_with("HTTP/1.1 501") || answer.starts_with("HTTP/1.1 505"));
    }
    // TLS, from a browser that was given https:// for this port.
    const std::string hello = co_await answer_to(on.net, std::string("\x16\x03\x01\x02\x00", 5) +
                                                             std::string(512, '\x01'));
    CHECK(hello.empty() || hello.starts_with("HTTP/1.1 400"));
    co_await good_client_and_end(on);
  });
  ended_at_once(at);
}
