// web::serve with web::h3 and clients that do not finish: those that vanish, whose place comes
// back, those that stay awake and send nothing, whose request ends, and the honest ones that look
// like them for a while, who get their answers.
#include "http3_caller.hpp"
#include <memory>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h3.hpp>

using namespace lamp_house;

namespace {

using exchange = http3::testing::exchange;

std::vector<wanted> a_porch() { return {{"/porch"}}; }

// The octets of a request that a client sends before it says no more: all but its end, a part of
// its body, a part of its fields.
enum class stops { at_the_answer, in_the_body, in_the_head };

void add_one(http3_caller& one, stops where) {
  if (where == stops::at_the_answer) {
    one.add({"/news"});
    return;
  }
  one.add({.path = "/porch/on", .method = "PUT", .body = std::string(64, 'x')});
  one.app.requests.back().send_budget = where == stops::in_the_head ? 7 : 60;
}

// One that names no idle timeout, and goes after 2 s without a word.
task<void> vanishes(scene& on, stops where) {
  http3_caller one(on.net);
  one.idle = {};
  one.app.close_when_done = false;
  add_one(one, where);
  io::cancel_source enough;
  const exec::executor::deadline limit(on.net.loop(), enough, on.net.loop().now() + 2_s);
  co_await one.run(8080, enough.token());
}

// Who comes over QUIC, and over TCP, gets this status.
task<void> look(scene& on) {
  const std::vector<exchange> over_udp = co_await ask_over_quic(on.net, a_porch(), 3_s);
  on.got.push_back(std::to_string(over_udp[0].status));
  std::string got;
  try {
    secure_caller old(on.net);
    co_await old.connect();
    co_await old.say(get("/porch"));
    got = co_await old.hear();
  } catch (const vtr::failure& e) {
    got = e.what();
  }
  on.got.push_back(got.substr(0, 12));
}

template <stops Where>
task<void> two_vanish(scene& on) {
  co_await when_both(vanishes(on, Where), vanishes(on, Where));
  co_await look(on);
  // The first PING begins QUIC's idle period again, so this is a third more than that.
  (void)co_await on.sleep(80_s);
  co_await look(on);
  on.stop();
}

void both_places_come_back(task<void> (*client)(scene&)) {
  scene at;
  play(at, client, kept, web::h3{}, web::limits{.connections = 2});
  REQUIRE(at.got.size() == 4u);
  CHECK_EQ(at.got[0], "0"); // they are taken
  CHECK(at.got[1] != "HTTP/1.1 200");
  CHECK_EQ(at.got[2], "200");
  CHECK_EQ(at.got[3], "HTTP/1.1 200");
}

// Asks `one` while something else goes on beside it.
task<void> asks_until(http3_caller& one, scene& on, time::duration time) {
  io::cancel_source enough;
  const exec::executor::deadline limit(on.net.loop(), enough, on.net.loop().now() + time);
  co_await one.run(8080, enough.token());
}

exchange first, second;    // what the scenes below leave for their checks
time::duration first_took; // until it had its answer
std::size_t was_told;      // how many GOAWAYs came

task<void> notes_the_first(http3_caller& one, scene& on) {
  const time::instant began = on.net.loop().now();
  while (!one.app.requests[0].done && on.net.loop().now() - began < 2_min)
    (void)co_await on.sleep(100_ms);
  first_took = on.net.loop().now() - began;
}

// A client that is there, answers the server's PINGs and never ends its first request. Its second
// one comes meanwhile.
template <stops Where>
task<void> stays_awake(scene& on) {
  http3_caller one(on.net);
  one.app.close_when_done = false;
  add_one(one, Where);
  one.add({"/think"});
  co_await when_both(asks_until(one, on, 50_s), notes_the_first(one, on));
  first = one.app.requests[0];
  second = one.app.requests[1];
  on.stop();
}

} // namespace

TEST_CASE("web server h3 gone: who vanishes in the middle of a body keeps no place") {
  both_places_come_back(two_vanish<stops::in_the_body>);
}
TEST_CASE("web server h3 gone: who vanishes in the middle of a head keeps no place") {
  both_places_come_back(two_vanish<stops::in_the_head>);
}
TEST_CASE("web server h3 gone: who vanishes from a quiet event stream keeps no place") {
  both_places_come_back(two_vanish<stops::at_the_answer>);
}

TEST_CASE("web server h3 gone: a body that does not end is answered 408 after its time, and the "
          "connection goes on") {
  scene at;
  play(at, stays_awake<stops::in_the_body>, kept, web::h3{});
  CHECK_EQ(first.status, 408);
  CHECK(first_took >= 30_s);
  CHECK(first_took < 31_s);
  CHECK_EQ(second.status, 200);
  CHECK(!at.home.lamp);
}
TEST_CASE("web server h3 gone: a head that does not end is answered 408 after its time") {
  scene at;
  play(at, stays_awake<stops::in_the_head>, kept, web::h3{},
       web::times{.head = 4_s, .body = 1_min});
  CHECK_EQ(first.status, 408);
  CHECK(first_took >= 4_s);
  CHECK(first_took < 5_s);
  CHECK_EQ(second.status, 200);
}

TEST_CASE("web server h3 gone: a body that comes an octet at a time within its time is taken") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http3_caller one(on.net);
        add_one(one, stops::in_the_body);
        auto sends = [](http3_caller& from, scene& of) -> task<void> {
          for (int i = 0; i < 28; ++i) {
            (void)co_await of.sleep(1_s);
            from.app.requests[0].send_budget += i < 27 ? 1 : 100;
            from.wake();
          }
        };
        co_await when_both(asks_until(one, on, 1_min), sends(one, on));
        first = one.app.requests[0];
        on.stop();
      },
      kept, web::h3{});
  CHECK_EQ(first.status, 204);
  CHECK(at.home.lamp);
}

TEST_CASE("web server h3 gone: an event stream that is quiet for an hour stays, as long as its "
          "client is there") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http3_caller one(on.net);
        one.idle = 30_s; // as browsers do
        one.add({"/news"});
        const time::instant began = on.net.loop().now();
        co_await asks_until(one, on, 2_h);
        first_took = on.net.loop().now() - began;
        first = one.app.requests[0];
        was_told = one.app.goaways.size();
        on.stop();
      },
      kept, web::h3{});
  CHECK_EQ(first.status, 200);
  CHECK(first.done);
  CHECK(!first.reset);
  CHECK(first_took >= 1_h);
  CHECK(!at.home.stopped); // it ended by itself
  CHECK_EQ(was_told, 0u);
}

TEST_CASE("web server h3 gone: a handler that takes a minute is waited for") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http3_caller one(on.net);
        one.idle = 15_s;
        one.add({"/stubborn"});
        co_await asks_until(one, on, 2_min);
        first = one.app.requests[0];
        on.stop();
      },
      kept, web::h3{});
  CHECK_EQ(first.status, 200);
  CHECK_EQ(first.response_body, "at last");
}
