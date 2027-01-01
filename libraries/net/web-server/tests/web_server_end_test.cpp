// How web::serve ends, on a network that the test makes up: nobody new, then who waits for
// nothing, then who has a request open, and in what time.
#include "lamp_house.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>
#include <vtr/allocators/pool.hpp>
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

TEST_CASE("web server end: who reads that it serves can press Ctrl-C at once") {
  scene at;
  std::vector<std::string> lines;
  play(
      at, [](scene& on) -> task<void> { co_await on.sleep(1_s); },
      web::tells{[&](std::string_view line) noexcept {
        lines.emplace_back(line);
        if (line.starts_with("serving on"))
          at.net.press_ctrl_c(); // panics when the program does not listen for it
      }});
  CHECK_EQ(lines.size(), 1u);
  CHECK(at.ended < time::instant{} + 100_ms);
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

TEST_CASE("web server end: a connection whose last request waited is closed at once too") {
  // http's read began beside that request's handler, and waits for the next one.
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    for (int n = 0; n < 2; ++n) { // the first answer ends nothing
      (void)co_await one.say(get("/think"));
      const std::string answer = co_await one.hear(3_s);
      CHECK(answer.ends_with("\r\n\r\nthought"));
      CHECK(!one.closed);
    }
    on.stop();
    (void)co_await one.hear();
    CHECK(one.closed);
    CHECK(!one.was_reset);
  });
  CHECK(at.ended - at.stopped < 10_ms);
  CHECK_EQ(at.net.told().size(), 1u);
}

namespace {
// The client sends on `After` milliseconds after the request, whose answer takes two seconds.
template <int After>
void answered_after_the_end() {
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/think"));
    (void)co_await on.sleep(100_ms);
    on.stop();
    (void)co_await on.sleep(time::milliseconds(After - 100));
    (void)co_await one.say("GET /por"); // never whole
    const std::string answer = co_await one.hear(20_s);
    CHECK(has(answer, "\r\n\r\nthought"));
    CHECK(one.closed);
    CHECK(!one.was_reset);
  });
}
} // namespace

TEST_CASE(
    "web server end: an answer given after the end arrives whole, though its client sends on") {
  answered_after_the_end<1900>();
  answered_after_the_end<2000>();
  answered_after_the_end<2001>();
  answered_after_the_end<2010>();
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
// A network that hears of Ctrl-C when the server has begun to end, a moment after its token. By
// then it has taken the memory that ended coroutines gave back, and filled it: who still writes
// there is seen.
struct late_key : made_up_network {
  static constexpr std::byte fill{0}; // a source that was asked already would write nothing
  struct block {
    std::byte* at;
    std::size_t size;
  };
  std::vector<block> taken;

  late_key() = default;
  late_key(const late_key&) = delete;
  late_key& operator=(const late_key&) = delete;
  ~late_key() {
    for (const block& one : taken)
      alloc::default_pool::deallocate(one.at, one.size);
  }
  task<bool> ctrl_c(io::cancel_token until) {
    (void)co_await loop().sleep_for(1_h, until);
    (void)co_await loop().sleep_for(10_ms);
    for (std::size_t size = 64; size <= 8192; size += 64)
      for (int i = 0; i < 8; ++i) {
        auto* const at = static_cast<std::byte*>(alloc::default_pool::allocate(size));
        REQUIRE(at != nullptr);
        std::fill_n(at, size, fill);
        taken.push_back({at, size});
      }
    co_return true;
  }
  [[nodiscard]] bool untouched() const {
    return !taken.empty() && std::ranges::all_of(taken, [](const block& one) {
      return std::ranges::count(std::span(one.at, one.size), fill) ==
             static_cast<std::ptrdiff_t>(one.size);
    });
  }
};
} // namespace

TEST_CASE("web server end: a Ctrl-C just behind the program's token changes nothing") {
  scene_on<late_key> at;
  play(at, [](scene_on<late_key>& on) -> task<void> {
    (void)co_await on.sleep(100_ms);
    on.stop();
  });
  CHECK(at.net.untouched());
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

namespace {
task<void> breaks(web::event_writer& out, house& home) {
  (void)co_await out.send({.data = "hello"});
  (void)co_await home.loop->sleep_for(50_ms);
  raise<io_failure>(errc::timed_out);
}
struct breaking_api : web::routes<web::get<"/porch", porch>, web::events<"/breaks", breaks>> {};
constexpr std::string_view over_1_0 = "GET /breaks HTTP/1.0\r\nHost: localhost\r\n\r\n";
constexpr std::string_view last_1_1 =
    "GET /porch HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";

// A whole answer and then `last`, behind which http goes on reading for `linger`. The client sends
// `more`, the server is stopped, and the client hears the rest.
template <const std::string_view& Last>
void stop_behind_the_last(scene& at, bool resets) {
  play<breaking_api>(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/porch") + std::string(Last));
    (void)co_await on.sleep(100_ms);
    (void)co_await one.say("GET /por"); // no request: nobody will answer it
    (void)co_await on.sleep(100_ms);
    on.stop();
    on.got.push_back(co_await one.hear(5_s));
    on.got.emplace_back(one.was_reset ? "reset" : "end");
  });
  REQUIRE(at.got.size() == 2u);
  CHECK(has(at.got[0], "\r\n\r\noffHTTP/1.1 200"));
  CHECK_EQ(at.got[1], resets ? "reset" : "end");
  for (const std::string& line : at.net.told())
    CHECK(!has(line, "ending:"));
}
} // namespace

TEST_CASE("web server end: a finished answer keeps its time before the reset that cuts the next") {
  scene at;
  stop_behind_the_last<over_1_0>(at, true);
  CHECK(has(at.got[0], "data:hello\n"));
  CHECK(at.ended - at.stopped > 800_ms); // http's linger is a second
  CHECK(at.ended - at.stopped < 900_ms);
}

TEST_CASE("web server end: a finished answer keeps its time though the next one is cut after the "
          "server's end") {
  scene at;
  play<breaking_api>(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    (void)co_await one.say(get("/porch") + std::string(over_1_0));
    (void)co_await on.sleep(20_ms);
    on.stop();
    on.got.push_back(co_await one.hear(5_s));
    CHECK(one.was_reset);
  });
  REQUIRE(at.got.size() == 1u);
  CHECK(has(at.got[0], "\r\n\r\noffHTTP/1.1 200"));
  CHECK(at.ended - at.stopped > 1_s);
  CHECK(at.ended - at.stopped < 1100_ms);
}

TEST_CASE("web server end: what a client sends behind the last answer is no request") {
  scene at;
  stop_behind_the_last<last_1_1>(at, false);
  CHECK(at.got[0].ends_with("\r\n\r\noff"));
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

TEST_CASE("web server end: a request that came whole with the one before counts as one") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    caller one(on.net);
    (void)co_await one.connect();
    // With a body, for http reads on beside the handler of one that has none.
    (void)co_await one.say(get("/porch") +
                           "GET /think HTTP/1.1\r\nHost: localhost\r\nContent-Length: 2\r\n\r\nhi");
    (void)co_await on.sleep(100_ms);
    on.stop(); // the second one is with its handler
    const std::string answers = co_await one.hear(3_s);
    CHECK(answers.ends_with("\r\n\r\nthought"));
  });
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[1], "ending: 1 request still gets its answer");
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
