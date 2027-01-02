// web::serve with web::h3 on a made-up network: the same pages in all versions, how a client over
// TCP learns of it, the limits that all versions share, and the server's end.
#include "http3_caller.hpp"
#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/when_all_range.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/refusals.hpp>
#include <vtr/web/serve_error.hpp>

using namespace lamp_house;

namespace {

using exchanges = std::vector<http3::testing::exchange>;
exchanges first, second; // what the scenes below leave for their checks
std::vector<answer> over_h2;

// Plain functions, since GCC 14 fails on such a list in a coroutine.
std::vector<wanted> some_of_all() {
  return {{"/porch"},
          {"/broken"},
          {"/nowhere"},
          {"/porch", "GET", "evil.example"},
          {"/porch/on", "PUT"}};
}
std::vector<wanted> with_passwords(const std::string& right) {
  return {{"/porch", "GET", "localhost", right},
          {"/porch"},
          {"/porch", "GET", "localhost", "aaaa-aaaa-aaaa"},
          {"/porch/on", "PUT"},
          {"/porch", "GET", "localhost", right}};
}
std::vector<wanted> refused_ones() {
  return {{"/nowhere"},
          {"/porch", "GET", "evil.example"},
          {.path = "/porch/on", .method = "PUT", .body = std::string(101, 'x')}};
}
std::vector<wanted> porches(std::size_t count) { return times(count, {"/porch"}); }
std::vector<wanted> thoughts(std::size_t count) { return times(count, {"/think"}); }
std::vector<wanted> news_and_a_thought() { return {{"/news"}, {"/think"}}; }
std::vector<wanted> stubborn_one() { return {{"/stubborn"}}; }

bool told(const made_up_network& net, std::string_view part) {
  return std::ranges::any_of(net.told(), [&](const std::string& line) { return has(line, part); });
}

task<void> stops_after(scene& on, time::duration time) {
  (void)co_await on.sleep(time);
  on.stop();
}
task<void> asks(scene& on, std::vector<wanted> all, exchanges& to) {
  to = co_await ask_over_quic(on.net, std::move(all));
}

} // namespace

TEST_CASE("web server h3: the same pages come over HTTP/3, which the answers over TCP tell of") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        first = co_await ask_over_quic(on.net, some_of_all());
        http2_caller two(on.net);
        co_await two.connect();
        over_h2 = co_await two.ask(porches(1));
        co_await two.close();
        secure_caller old(on.net);
        co_await old.connect();
        co_await old.say(get("/porch"));
        on.got.push_back(co_await old.hear());
        co_await old.say(get("/porch", "evil.example"));
        on.got.push_back(co_await old.hear());
        on.stop();
      },
      kept, web::h2{}, web::h3{});
  REQUIRE(first.size() == 5u);
  CHECK_EQ(first[0].status, 200);
  CHECK(first[0].response_body == "off" || first[0].response_body == "on");
  CHECK_EQ(first[1].status, 500);
  CHECK_EQ(first[2].status, 404);
  CHECK_EQ(first[3].status, 421);
  CHECK_EQ(first[4].status, 204);
  CHECK(at.home.lamp);
  REQUIRE(over_h2.size() == 1u);
  CHECK_EQ(over_h2[0].text, "on");
  REQUIRE(at.got.size() == 2u);
  CHECK(has(at.got[0], "HTTP/1.1 200 OK"));
  CHECK(has(at.got[0], "\r\nAlt-Svc: h3=\":8080\"; ma=3600\r\n"));
  CHECK(has(at.got[0], "\r\n\r\non"));
  CHECK(!told(at.net, "no memory")); // nobody was refused
}

TEST_CASE("web server h3: without web::h2 too, and in the other order") {
  scene at;
  const auto client = [](scene& on) -> task<void> {
    first = co_await ask_over_quic(on.net, porches(3));
    on.stop();
  };
  play(at, client, kept, web::h3{});
  CHECK_EQ(with_status(first, 200), 3u);
  first.clear();
  scene other;
  play(other, client, web::h3{}, web::h2{}, kept);
  CHECK_EQ(with_status(first, 200), 3u);
}

namespace {
const std::string story(300'000, 's');
std::string_view tell_story(const house&) { return story; }
struct story_api : web::routes<web::get<"/story", tell_story>> {};

// How many datagrams bring the story to a client of a server with `option`.
template <class Option>
std::uint64_t datagrams_for_story(Option option) {
  static std::uint64_t count;
  count = 0;
  scene at;
  play<story_api>(
      at,
      [](scene& on) -> task<void> {
        http3_caller one(on.net);
        one.add({"/story"});
        co_await one.run(8080);
        const auto& got = one.app.requests.front();
        CHECK(got.response_body == story);
        count = one.stats.datagrams_in;
        on.stop();
      },
      kept, option);
  return count;
}
} // namespace

TEST_CASE("web server h3: a long page comes in larger datagrams, unless the program or the system "
          "says no") {
  const auto usual = datagrams_for_story(web::h3{});
  const auto small = datagrams_for_story(web::h3_in_small_datagrams{});
  std::printf("a page of 300,000: %llu datagrams, with small ones %llu\n",
              static_cast<unsigned long long>(usual), static_cast<unsigned long long>(small));
  CHECK(small >= story.size() / 1200);
  CHECK(usual * 100 <= small * 87); // full ones, also where the answer waits for its send ring
  net::testing::made_up_socket::keeps_whole = false; // a probe could arrive in fragments
  const auto cut = datagrams_for_story(web::h3{});
  net::testing::made_up_socket::keeps_whole = true;
  CHECK_EQ(cut, small);
}

TEST_CASE("web server h3: a refusal is in the program's words, and a password lets its own request "
          "in alone") {
  struct in_our_words {
    std::string_view answer_refusal(const web::refused& why) const noexcept {
      return why.status == 404   ? "we have no such page"
             : why.status == 413 ? "we take 100 letters"
             : why.status == 421 ? "that is not us"
                                 : "no";
    }
  };
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        first = co_await ask_over_quic(on.net, refused_ones());
        on.stop();
      },
      in_our_words{}, kept, web::h3{}, web::limits{.body_bytes = 100});
  REQUIRE(first.size() == 3u);
  const std::uint16_t status[] = {404, 421, 413};
  const std::string_view text[] = {"we have no such page", "that is not us", "we take 100 letters"};
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK_EQ(first[i].status, status[i]);
    if (status[i] != 413) // http3 answers a body that is too large itself, without a text
      CHECK_EQ(first[i].response_body, text[i]);
  }

  scene closed;
  play(
      closed,
      [](scene& on) -> task<void> {
        // The file is there once the server serves.
        (void)co_await ask_over_quic(on.net, porches(1));
        const auto& file = on.net.files()["house.password"].bytes;
        const std::string right(reinterpret_cast<const char*>(file.data()), 14);
        second = co_await ask_over_quic(on.net, with_passwords(right));
        on.stop();
      },
      kept, web::h3{}, web::password{.kept = web::kept_in("house.password")});
  REQUIRE(second.size() == 5u);
  for (const std::size_t in : {0, 4}) {
    CHECK_EQ(second[in].status, 200);
    CHECK_EQ(second[in].response_body, "off");
  }
  for (const std::size_t out : {1, 2, 3}) {
    CHECK_EQ(second[out].status, 403);
    CHECK(!has(second[out].response_body, "off"));
  }
  CHECK(!closed.home.lamp);
  CHECK(told(closed.net, "wrong password"));
}

TEST_CASE("web server h3: the limit on requests counts them, and each place comes back") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        first = co_await ask_over_quic(on.net, thoughts(60));
        second = co_await ask_over_quic(on.net, thoughts(5));
        on.stop();
      },
      kept, web::h3{}, web::limits{.requests = 5});
  CHECK_EQ(with_status(first, 200), 5u);
  CHECK_EQ(with_status(first, 503), 55u);
  CHECK_EQ(at.home.most_thinking, 5);
  CHECK_EQ(with_status(second, 200), 5u);
}

TEST_CASE(
    "web server h3: one connection has as many requests at once as it asks for, or as many as "
    "the program lets it") {
  for (const unsigned most : {web::no_limit, 7u}) {
    static std::size_t count; // seven at a time have 30 turns in the caller's minute
    count = most == web::no_limit ? 300 : 70;
    scene at;
    play(
        at,
        [](scene& on) -> task<void> {
          first = co_await ask_over_quic(on.net, thoughts(count));
          on.stop();
        },
        kept, web::h3{}, web::limits{.requests_per_connection = most});
    CHECK_EQ(with_status(first, 200), count);
    CHECK_EQ(at.home.most_thinking, most == web::no_limit ? 300 : 7);
  }
}

TEST_CASE("web server h3: the limit on connections is one for UDP and TCP together") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        // Two over QUIC that think, and nobody else comes in, over QUIC or TCP.
        auto one = [](scene& of) -> task<void> { co_await asks(of, thoughts(1), first); };
        auto late = [](scene& of) -> task<void> {
          (void)co_await of.sleep(500_ms);
          over_h2.clear();
          second = co_await ask_over_quic(of.net, porches(1), 1_s);
          caller old(of.net);
          (void)co_await old.connect();
          of.got.push_back(co_await old.hear());
        };
        auto two = [](scene& of) -> task<void> {
          exchanges other;
          co_await asks(of, thoughts(1), other);
          of.got.push_back(std::to_string(with_status(other, 200)));
        };
        co_await when_all(one(on), two(on), late(on));
        (void)co_await on.sleep(5_s); // both have ended
        second.swap(first);
        const exchanges after = co_await ask_over_quic(on.net, porches(1));
        on.got.push_back(std::to_string(with_status(after, 200)));
        on.stop();
      },
      kept, web::h3{}, web::limits{.connections = 2});
  CHECK_EQ(with_status(second, 200), 1u); // the first one's thought
  CHECK_EQ(with_status(first, 200), 0u);  // the late one's
  REQUIRE(at.got.size() == 3u);
  CHECK(!has(at.got[0], "200"));
  CHECK_EQ(at.got[1], "1");
  CHECK_EQ(at.got[2], "1");
}

TEST_CASE("web server h3: one over TCP and one over QUIC leave no room for a third of two") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller old(on.net);
        const bool came = co_await old.connect();
        on.got.push_back(came ? "came" : "did not");
        auto late = [](scene& of) -> task<void> {
          (void)co_await of.sleep(500_ms);
          second = co_await ask_over_quic(of.net, porches(1), 1_s);
        };
        co_await when_both(asks(on, thoughts(1), first), late(on));
        on.stop();
      },
      kept, web::h3{}, web::limits{.connections = 2});
  REQUIRE(at.got.size() == 1u);
  CHECK_EQ(at.got[0], "came");
  CHECK_EQ(with_status(first, 200), 1u);
  CHECK_EQ(with_status(second, 200), 0u);
}

TEST_CASE(
    "web server h3: one in its closing period takes no place from the next, over TCP or UDP") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        // Gone after 10 ms, and not only when its own closing period is over.
        first = co_await ask_over_quic(on.net, porches(1), 10_ms);
        second = co_await ask_over_quic(on.net, porches(1), 10_ms);
        (void)co_await on.sleep(5_s);
        (void)co_await ask_over_quic(on.net, porches(1), 10_ms);
        secure_caller old(on.net);
        co_await old.connect();
        co_await old.say(get("/porch"));
        on.got.push_back(co_await old.hear());
        on.stop();
      },
      kept, web::h3{}, web::limits{.connections = 1});
  CHECK_EQ(with_status(first, 200), 1u);
  CHECK_EQ(with_status(second, 200), 1u);
  REQUIRE(at.got.size() == 1u);
  CHECK(has(at.got[0], "200"));
}

TEST_CASE("web server h3: more closing ones than the limit count, until their period ends") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        first.clear();
        for (int i = 0; i < 4; ++i) {
          const exchanges one = co_await ask_over_quic(on.net, porches(1), 10_ms);
          first.push_back(one[0]);
        }
        (void)co_await on.sleep(5_s);
        second = co_await ask_over_quic(on.net, porches(1));
        on.stop();
      },
      kept, web::h3{}, web::limits{.connections = 1});
  REQUIRE(first.size() == 4u);
  CHECK_EQ(first[1].status, 200);
  CHECK(with_status(first, 200) < 4u);
  CHECK_EQ(with_status(second, 200), 1u);
}

TEST_CASE("web server h3: who is refused for the program's own limit is not told to lack memory") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        std::vector<std::unique_ptr<caller>> all;
        for (int i = 0; i < 300; ++i) {
          all.push_back(std::make_unique<caller>(on.net));
          (void)co_await all.back()->connect();
        }
        first = co_await ask_over_quic(on.net, porches(1), 1_s);
        on.stop();
      },
      kept, web::h3{}, web::limits{.connections = 300});
  CHECK_EQ(with_status(first, 200), 0u);
  CHECK(!told(at.net, "HTTP/3"));
  CHECK_EQ(web::detail::no_memory_line(812).view(),
           "HTTP/3 had no memory for more than 812 connections at once, and refused some");
}

TEST_CASE("web server h3: at the end a slow page is still answered beside an event stream that is "
          "cut") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        co_await when_both(stops_after(on, 1_s), asks(on, news_and_a_thought(), first));
      },
      kept, web::h3{});
  REQUIRE(first.size() == 2u);
  CHECK(first[0].done);
  CHECK_EQ(first[1].status, 200);
  CHECK_EQ(first[1].response_body, "thought");
  CHECK(at.home.stopped);
  CHECK(at.ended - at.stopped > 900_ms); // the page's own time
  CHECK(at.ended - at.stopped < 5_s);
}

TEST_CASE("web server h3: a request that is too slow at the end is cut, and the server ends") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        co_await when_both(stops_after(on, 200_ms), asks(on, stubborn_one(), first));
      },
      kept, web::h3{}, web::times{.last_answers = 1_s});
  REQUIRE(first.size() == 1u);
  CHECK(first[0].response_body != "at last");
  CHECK(at.ended - at.stopped >= 1_s);
}

TEST_CASE("web server h3: a client that is quiet at the end holds nobody up") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http3_caller quiet(on.net);
        quiet.app.close_when_done = false;
        quiet.add({"/porch"});
        co_await when_both(quiet.run(8080), stops_after(on, 2_s));
        first.assign(quiet.app.requests.begin(), quiet.app.requests.end());
      },
      kept, web::h3{});
  CHECK_EQ(with_status(first, 200), 1u);
  CHECK(at.ended - at.stopped < 2_s);
}

TEST_CASE("web server h3: a UDP port that another program has is refused, with a line") {
  scene at;
  auto taken = at.net.bind({here, 8080});
  const auto refused = [&] {
    try {
      play(at, [](scene&) -> task<void> { co_return; }, kept, web::h3{});
    } catch (const vtr::state_conflict& e) {
      return e.is(web::serve_error::port_taken);
    }
    return false;
  };
  CHECK(refused());
  CHECK(told(at.net, "HTTP/3 takes UDP port 8080 beside the one of TCP, and it is in use"));
}
