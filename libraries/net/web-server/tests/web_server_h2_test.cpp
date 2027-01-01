// web::serve with web::h2 on a made-up network: the same pages in both versions, what is counted
// for each of many requests on one connection, and the server's end.
#include "http2_caller.hpp"
#include <algorithm>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/refusals.hpp>
#include <vtr/web/testing/caller.hpp>

using namespace lamp_house;

namespace {

// What the scenes below leave for their checks.
std::vector<answer> first, second;

// What they ask for: plain functions, since GCC 14 fails on such a list in a coroutine.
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
          {.path = "/porch/on", .method = "PUT", .body = std::string(101, 'x')},
          {"/" + std::string(2000, 'x')}};
}
std::vector<wanted> news_and_a_thought() { return {{"/news"}, {"/think"}}; }
std::vector<wanted> thoughts(std::size_t count) { return times(count, {"/think"}); }

} // namespace

TEST_CASE("web server h2: the same pages come over HTTP/2 and over HTTP/1.1") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http2_caller one(on.net);
        co_await one.connect();
        first = co_await one.ask(some_of_all());
        co_await one.close();
        secure_caller old(on.net);
        co_await old.connect();
        co_await old.say(get("/porch"));
        on.got.push_back(co_await old.hear());
        co_await old.say(get("/porch", "evil.example"));
        on.got.push_back(co_await old.hear());
        on.stop();
      },
      kept, web::h2{});
  REQUIRE(first.size() == 5u);
  CHECK_EQ(first[0].status, 200);
  CHECK(first[0].text == "off" || first[0].text == "on");
  CHECK_EQ(first[1].status, 500);
  CHECK_EQ(first[2].status, 404);
  CHECK_EQ(first[3].status, 421);
  CHECK_EQ(first[4].status, 204);
  CHECK(at.home.lamp);
  CHECK(has(at.got[0], "HTTP/1.1 200 OK"));
  CHECK(has(at.got[0], "\r\n\r\non"));
  CHECK(has(at.got[1], first[3].text));
  CHECK(!first[3].text.empty());
}

TEST_CASE("web server h2: the limit on requests counts those of one connection, and each place "
          "comes back") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http2_caller one(on.net);
        co_await one.connect();
        first = co_await one.ask(thoughts(60));
        second = co_await one.ask(thoughts(5));
        co_await one.close();
        on.stop();
      },
      kept, web::h2{}, web::limits{.requests = 5});
  CHECK_EQ(first.size(), 60u);
  CHECK_EQ(with_status(first, 200), 5u);
  CHECK_EQ(with_status(first, 503), 55u);
  CHECK_EQ(at.home.most_thinking, 5);
  CHECK_EQ(with_status(second, 200), 5u);
}

TEST_CASE("web server h2: a refusal is in the program's words in both versions, one before the "
          "table was asked too") {
  struct in_our_words {
    std::string_view answer_refusal(const web::refused& why) const noexcept {
      switch (why.status) {
      case 404:
        return "we have no such page";
      case 413:
        return "we take 100 letters";
      case 421:
        return "that is not us";
      case 414: // HTTP/1.1 has a status of its own for the first line
      case 431:
        return "we do not read so much";
      default:
        return "no";
      }
    }
  };
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http2_caller one(on.net);
        co_await one.connect();
        first = co_await one.ask(refused_ones());
        co_await one.close();
        for (const wanted& it : refused_ones()) {
          secure_caller old(on.net);
          co_await old.connect();
          co_await old.say(it.method + " " + it.path + " HTTP/1.1\r\nHost: " + it.host +
                           "\r\nContent-Length: " + std::to_string(it.body.size()) + "\r\n\r\n" +
                           it.body);
          on.got.push_back(co_await old.hear());
        }
        on.stop();
      },
      in_our_words{}, kept, web::h2{}, web::limits{.header_bytes = 1000, .body_bytes = 100});
  REQUIRE(first.size() == 4u);
  REQUIRE(at.got.size() == 4u);
  const std::uint16_t status[] = {404, 421, 413, 431};
  const std::string_view text[] = {"we have no such page", "that is not us", "we take 100 letters",
                                   "we do not read so much"};
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK_EQ(first[i].status, status[i]);
    CHECK_EQ(first[i].text, text[i]);
    CHECK_EQ(at.got[i].substr(0, 12), "HTTP/1.1 " + std::to_string(i == 3 ? 414 : status[i]));
    CHECK(at.got[i].ends_with(text[i]));
  }
}

TEST_CASE("web server h2: a client that is told how many requests it may have at once holds the "
          "others back") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http2_caller one(on.net);
        co_await one.connect();
        first = co_await one.ask(thoughts(1)); // it knows the limit then
        first = co_await one.ask(thoughts(6));
        co_await one.close();
        on.stop();
      },
      kept, web::h2{}, web::limits{.requests_per_connection = 2});
  CHECK_EQ(with_status(first, 200), 6u);
  CHECK_EQ(at.home.most_thinking, 2);
  scene none;
  const auto refused = [&] {
    try {
      play(
          none, [](scene&) -> task<void> { co_return; }, kept, web::h2{},
          web::limits{.requests_per_connection = 0});
    } catch (const vtr::invalid_argument&) {
      return true;
    }
    return false;
  };
  CHECK(refused());
}

TEST_CASE("web server h2: a right password lets its own request in, and no other one on the "
          "connection") {
  scene at;
  const web::password locked{.kept = web::kept_in("house.password")};
  play(
      at,
      [](scene& on) -> task<void> {
        http2_caller one(on.net);
        co_await one.connect();
        const auto& file = on.net.files()["house.password"].bytes;
        const std::string right(reinterpret_cast<const char*>(file.data()), 14);
        first = co_await one.ask(with_passwords(right));
        co_await one.close();
        on.stop();
      },
      kept, web::h2{}, locked);
  REQUIRE(first.size() == 5u);
  for (const std::size_t in : {0, 4}) {
    CHECK_EQ(first[in].status, 200);
    CHECK_EQ(first[in].text, "off");
  }
  for (const std::size_t out : {1, 2, 3}) {
    CHECK_EQ(first[out].status, 403);
    CHECK(!has(first[out].text, "off"));
  }
  CHECK(!at.home.lamp);
  const bool told = std::ranges::any_of(
      at.net.told(), [](const std::string& line) { return has(line, "wrong password"); });
  CHECK(told);
}

TEST_CASE("web server h2: at the end a slow page is still answered beside an event stream that "
          "is stopped") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http2_caller one(on.net);
        co_await one.connect();
        auto stop_later = [](scene& of) -> task<void> {
          (void)co_await of.sleep(1_s);
          of.stop();
        };
        auto ask = [](http2_caller& it) -> task<void> {
          first = co_await it.ask(news_and_a_thought());
        };
        co_await when_both(stop_later(on), ask(one));
      },
      kept, web::h2{});
  REQUIRE(first.size() == 2u);
  CHECK_EQ(first[0].came, http2::outcome::complete); // its handler heard the stop and returned
  CHECK(has(first[0].text, "hello"));
  CHECK_EQ(first[1].came, http2::outcome::complete);
  CHECK_EQ(first[1].text, "thought");
  CHECK(at.home.stopped); // the event stream's; think's says so only when it was cut short
  CHECK(at.ended - at.stopped < 3_s);
}

TEST_CASE("web server h2: a request that is too slow at the end is cut, with its connection") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        http2_caller one(on.net);
        co_await one.connect();
        auto stop_later = [](scene& of) -> task<void> {
          (void)co_await of.sleep(200_ms);
          of.stop();
        };
        auto ask = [](http2_caller& it) -> task<void> { first = co_await it.ask(thoughts(1)); };
        co_await when_both(stop_later(on), ask(one));
      },
      kept, web::h2{}, web::times{.last_answers = 1_s});
  REQUIRE(first.size() == 1u);
  CHECK(first[0].came != http2::outcome::complete);
  CHECK(at.home.stopped);
  CHECK(at.ended - at.stopped >= 1_s);
  CHECK(at.ended - at.stopped < 1500_ms);
}
