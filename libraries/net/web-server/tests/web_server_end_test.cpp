// How web::serve ends, on a network that the test makes up: nobody new, then who waits for
// nothing, then who has a request open, and in what time.
#include "lamp_house.hpp"

#include <vtr/testing/testing.hpp>

using namespace lamp_house;

TEST_CASE("web server end: a request under way is answered, and nobody new is let in") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller one(on.net), late(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/think"));
    (void)co_await on.sleep(500_ms);
    on.stopped = on.net.loop().now();
    on.net.press_ctrl_c();
    (void)co_await on.sleep(10_ms);
    bool new_one = true;
    try {
      new_one = co_await late.connect();
    } catch (const connection_failure& e) {
      new_one = e.code() != errc::connection_refused;
    }
    CHECK(!new_one);
    const std::string answer = co_await one.hear(5_s);
    CHECK(answer.ends_with("\r\n\r\nthought"));
    CHECK(one.closed);
  });
  CHECK(!at.home.stopped);
  CHECK(at.ended - at.stopped < 1600_ms); // as soon as the answer was out, and not after 5 s
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[1], "ending: 1 request still gets its answer (Ctrl-C again ends at once)");
}

TEST_CASE("web server end: connections that wait for nothing are closed at once") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller fresh(on.net), used(on.net);
    (void)co_await fresh.connect();
    (void)co_await used.connect();
    (void)co_await used.say(get("/porch"));
    (void)co_await used.hear(100_ms);
    on.stop();
    (void)co_await fresh.hear();
    (void)co_await used.hear();
    CHECK(fresh.closed);
    CHECK(used.closed);
  });
  CHECK(at.ended - at.stopped < 10_ms);
  CHECK_EQ(at.net.told().size(), 1u); // no request, so nothing to say
}

TEST_CASE("web server end: a request that is half there has the time to be sent and answered") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say("GET /porch HT");
    (void)co_await on.sleep(100_ms);
    on.stop();
    (void)co_await on.sleep(1_s);
    (void)co_await one.say("TP/1.1\r\nHost: localhost\r\n\r\n");
    const std::string answer = co_await one.hear();
    CHECK(answer.ends_with("\r\n\r\noff"));
  });
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[1], "ending: 1 request is still being sent");
}

TEST_CASE("web server end: half a request behind another one has that time too") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/porch") +
                           "PUT /porch/on HTTP/1.1\r\nHost: localhost\r\nContent-Length: 2");
    (void)co_await on.sleep(100_ms);
    on.stop();
    (void)co_await on.sleep(1_s);
    (void)co_await one.say("\r\n\r\nhi");
    const std::string answers = co_await one.hear();
    CHECK(has(answers, "\r\n\r\noffHTTP/1.1 204"));
    CHECK(!one.was_reset);
  });
  CHECK(at.home.lamp);
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[1], "ending: 1 request is still being sent");
}

namespace {
// A network that hears of Ctrl-C when the server has begun to end, a moment after its token.
struct late_key : made_up_network {
  task<bool> ctrl_c(io::cancel_token until) {
    (void)co_await loop().sleep_for(1_h, until);
    (void)co_await loop().sleep_for(10_ms);
    co_return true;
  }
};
} // namespace

TEST_CASE("web server end: a Ctrl-C just behind the program's token changes nothing") {
  scene_on<late_key> at;
  play(at, [](scene_on<late_key>& on) -> task<void> {
    (void)co_await on.sleep(100_ms);
    on.stop();
  });
  CHECK_EQ(at.net.told().size(), 1u);
  CHECK(at.ended - at.stopped < 20_ms);
}

TEST_CASE("web server end: what is open after the time for the last answers is cut off") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller half(on.net), thinks(on.net);
        (void)co_await half.connect();
        (void)co_await thinks.connect();
        (void)co_await half.say("GET /por");
        (void)co_await thinks.say(get("/think"));
        (void)co_await on.sleep(10_ms);
        on.stop();
        const std::string none = co_await half.hear(5_s);
        CHECK(none.empty());
        CHECK(half.closed);
        (void)co_await thinks.hear(5_s);
        CHECK(thinks.closed);
      },
      web::times{.last_answers = 1_s});
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[1], "ending: 1 request still gets its answer, and 1 is still being sent");
  CHECK(at.home.stopped); // the handler's token said it
  CHECK(at.ended - at.stopped >= 1_s);
  CHECK(at.ended - at.stopped < 1100_ms);
}

TEST_CASE("web server end: an events stream is ended at once") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/news"));
    const std::string heard = co_await one.hear(1_s);
    CHECK(has(heard, "data:hello\n"));
    CHECK(!one.closed);
    on.stop();
    (void)co_await one.hear();
    CHECK(one.closed);
  });
  CHECK(at.home.stopped);
  CHECK(at.ended - at.stopped < 10_ms);
  CHECK_EQ(at.net.told().size(), 1u); // it gets no more, so nobody says that it does
}

TEST_CASE("web server end: a handler that takes no notice is waited for, and the user is told") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/stubborn"));
    (void)co_await on.sleep(10_ms);
    on.stop();
    (void)co_await one.hear(2_min);
  });
  CHECK(at.ended - at.stopped >= 59_s);
  REQUIRE(at.net.told().size() == 3u);
  CHECK_EQ(at.net.told()[1], "ending: 1 request still gets its answer");
  CHECK_EQ(at.net.told()[2], "still waiting: 1 handler goes on after its request was stopped");
}

TEST_CASE("web server end: requests that were sent one behind the other are all answered") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/think") + get("/porch") + get("/porch"));
    (void)co_await on.sleep(10_ms);
    on.stop();
    const std::string answers = co_await one.hear(3_s);
    CHECK(one.closed);
    CHECK(has(answers, "\r\n\r\nthoughtHTTP/1.1 200"));
    CHECK(has(answers, "\r\n\r\noffHTTP/1.1 200"));
    CHECK(answers.ends_with("\r\n\r\noff"));
  });
}

TEST_CASE("web server end: the same port serves again afterwards") {
  scene at;
  for (int round = 0; round < 3; ++round)
    play(at, [](scene& on) -> task<void> {
      on.got.push_back(co_await answer_to(on.net, get("/porch")));
      on.stop();
    });
  REQUIRE(at.got.size() == 3u);
  for (const std::string& answer : at.got)
    CHECK(answer.ends_with("\r\n\r\noff"));
}
