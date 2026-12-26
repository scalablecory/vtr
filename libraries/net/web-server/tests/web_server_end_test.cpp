// How web::serve ends, on a network that the test makes up: nobody new, then who waits for
// nothing, then who has a request open, and in what time.
#include "lamp_house.hpp"

#include <vtr/testing/testing.hpp>

using namespace lamp_house;

TEST_CASE("web server end: a request under way is answered, and nobody new is let in") {
  made_up_network net;
  house home{.loop = &net.loop()};
  std::string answer;
  bool new_one = true, closed = false;
  time::instant asked, ended;
  together(
      net,
      [&](io::cancel_token) -> task<void> {
        co_await web::serve<lamp_api>(net, home);
        ended = net.loop().now();
      },
      [&](io::cancel_source&) -> task<void> {
        caller one(net), late(net);
        (void)co_await one.connect();
        asked = net.loop().now();
        (void)co_await one.say(get("/think"));
        (void)co_await net.loop().sleep_for(500_ms);
        net.press_ctrl_c();
        (void)co_await net.loop().sleep_for(10_ms);
        try {
          new_one = co_await late.connect();
        } catch (const connection_failure& e) {
          new_one = e.code() != errc::connection_refused;
        }
        answer = co_await one.hear(5_s);
        closed = one.closed;
      });
  CHECK(!new_one);
  CHECK(answer.ends_with("\r\n\r\nthought"));
  CHECK(closed);
  CHECK(!home.stopped);
  CHECK(ended - asked < 2100_ms); // as soon as the answer was out, and not after 5 s
  REQUIRE(net.told().size() == 2u);
  CHECK_EQ(net.told()[1], "ending: 1 request still gets its answer (Ctrl-C again ends at once)");
}

TEST_CASE("web server end: connections that wait for nothing are closed at once") {
  made_up_network net;
  house home;
  bool fresh_closed = false, used_closed = false;
  time::instant stopped, ended;
  together(
      net,
      [&](io::cancel_token stop) -> task<void> {
        co_await web::serve<lamp_api>(net, home, stop);
        ended = net.loop().now();
      },
      [&](io::cancel_source& stop) -> task<void> {
        caller fresh(net), used(net);
        (void)co_await fresh.connect();
        (void)co_await used.connect();
        (void)co_await used.say(get("/porch"));
        (void)co_await used.hear(100_ms);
        stopped = net.loop().now();
        stop.request_cancel();
        (void)co_await fresh.hear();
        (void)co_await used.hear();
        fresh_closed = fresh.closed;
        used_closed = used.closed;
      });
  CHECK(fresh_closed);
  CHECK(used_closed);
  CHECK(ended - stopped < 10_ms);
  CHECK_EQ(net.told().size(), 1u); // no request, so nothing to say
}

TEST_CASE("web server end: a request that is half there has the time to be sent and answered") {
  made_up_network net;
  house home;
  std::string answer;
  together(
      net, [&](io::cancel_token stop) { return web::serve<lamp_api>(net, home, stop); },
      [&](io::cancel_source& stop) -> task<void> {
        caller one(net);
        (void)co_await one.connect();
        (void)co_await one.say("GET /porch HT");
        (void)co_await net.loop().sleep_for(100_ms);
        stop.request_cancel();
        (void)co_await net.loop().sleep_for(1_s);
        (void)co_await one.say("TP/1.1\r\nHost: localhost\r\n\r\n");
        answer = co_await one.hear();
      });
  CHECK(answer.ends_with("\r\n\r\noff"));
}

TEST_CASE("web server end: what is open after the time for the last answers is cut off") {
  made_up_network net;
  house home{.loop = &net.loop()};
  time::instant stopped, ended;
  together(
      net,
      [&](io::cancel_token stop) -> task<void> {
        co_await web::serve<lamp_api>(net, home, web::times{.last_answers = 1_s}, stop);
        ended = net.loop().now();
      },
      [&](io::cancel_source& stop) -> task<void> {
        caller half(net), thinks(net);
        (void)co_await half.connect();
        (void)co_await thinks.connect();
        (void)co_await half.say("GET /por");
        (void)co_await thinks.say(get("/think"));
        (void)co_await net.loop().sleep_for(10_ms);
        stopped = net.loop().now();
        stop.request_cancel();
        const std::string none = co_await half.hear(5_s);
        CHECK(none.empty());
        CHECK(half.closed);
        (void)co_await thinks.hear(5_s);
        CHECK(thinks.closed);
      });
  CHECK(home.stopped); // the handler's token said it
  CHECK(ended - stopped >= 1_s);
  CHECK(ended - stopped < 1100_ms);
}

TEST_CASE("web server end: an events stream is ended at once") {
  made_up_network net;
  house home{.loop = &net.loop()};
  std::string heard;
  time::instant stopped, ended;
  together(
      net,
      [&](io::cancel_token stop) -> task<void> {
        co_await web::serve<lamp_api>(net, home, stop);
        ended = net.loop().now();
      },
      [&](io::cancel_source& stop) -> task<void> {
        caller one(net);
        (void)co_await one.connect();
        (void)co_await one.say(get("/news"));
        heard = co_await one.hear(1_s);
        CHECK(!one.closed);
        stopped = net.loop().now();
        stop.request_cancel();
        (void)co_await one.hear();
        CHECK(one.closed);
      });
  CHECK(has(heard, "data:hello\n"));
  CHECK(home.stopped);
  CHECK(ended - stopped < 10_ms);
}

TEST_CASE("web server end: a handler that takes no notice is waited for, and the user is told") {
  made_up_network net;
  house home{.loop = &net.loop()};
  time::instant stopped, ended;
  together(
      net,
      [&](io::cancel_token stop) -> task<void> {
        co_await web::serve<lamp_api>(net, home, stop);
        ended = net.loop().now();
      },
      [&](io::cancel_source& stop) -> task<void> {
        caller one(net);
        (void)co_await one.connect();
        (void)co_await one.say(get("/stubborn"));
        (void)co_await net.loop().sleep_for(10_ms);
        stopped = net.loop().now();
        stop.request_cancel();
        (void)co_await one.hear(2_min);
      });
  CHECK(ended - stopped >= 59_s);
  REQUIRE(net.told().size() == 3u);
  CHECK_EQ(net.told()[1], "ending: 1 request still gets its answer");
  CHECK_EQ(net.told()[2], "still waiting: 1 handler goes on after its request was stopped");
}

TEST_CASE("web server end: requests that were sent one behind the other are all answered") {
  made_up_network net;
  house home{.loop = &net.loop()};
  std::string answers;
  together(
      net, [&](io::cancel_token stop) { return web::serve<lamp_api>(net, home, stop); },
      [&](io::cancel_source& stop) -> task<void> {
        caller one(net);
        (void)co_await one.connect();
        (void)co_await one.say(get("/think") + get("/porch") + get("/porch"));
        (void)co_await net.loop().sleep_for(10_ms);
        stop.request_cancel();
        answers = co_await one.hear(3_s);
        CHECK(one.closed);
      });
  CHECK(has(answers, "\r\n\r\nthoughtHTTP/1.1 200"));
  CHECK(has(answers, "\r\n\r\noffHTTP/1.1 200"));
  CHECK(answers.ends_with("\r\n\r\noff"));
}

TEST_CASE("web server end: the same port serves again afterwards") {
  made_up_network net;
  house home;
  for (int round = 0; round < 3; ++round) {
    std::string answer;
    together(
        net, [&](io::cancel_token stop) { return web::serve<lamp_api>(net, home, stop); },
        [&](io::cancel_source& stop) -> task<void> {
          answer = co_await answer_to(net, get("/porch"));
          stop.request_cancel();
        });
    CHECK(answer.ends_with("\r\n\r\noff"));
  }
}
