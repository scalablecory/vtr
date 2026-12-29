// web::serve on every core of a made-up machine (vtr/net/testing/made_up_cores.hpp): to its clients
// and to the person at the console it is one server. With real threads:
// web_server_threads_test.cpp.
#include "http2_caller.hpp"
#include "secure_caller.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/cores_error.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/testing/caller.hpp>

using namespace lamp_house;
using net::testing::made_up_cores;

namespace {

struct lamps {
  bool porch = false;
};
using all_lamps = sync::guarded<lamps>;
// What each core has for itself: its number.
struct desk {
  explicit desk(net::testing::made_up_core_network& net)
      : loop(&net.loop()), number(static_cast<char>('0' + net.core().index())) {}
  exec::executor* loop;
  char number;
};
std::string_view porch_of_all(const all_lamps& home) {
  return home.with([](const lamps& it) { return it.porch; }) ? "on" : "off";
}
web::no_content_t porch_on(all_lamps& home) {
  home.with([](lamps& it) { it.porch = true; });
  return web::no_content();
}
std::string_view which(const desk& mine) { return {&mine.number, 1}; }
std::string_view fails(desk&) { raise<io_failure>(errc::timed_out); }
web::handler_task<std::string_view> takes_its_time(web::arena&, desk& mine) {
  (void)co_await mine.loop->sleep_for(500_ms);
  co_return "done";
}
web::handler_task<std::string_view> takes_a_minute(web::arena&, desk& mine) {
  (void)co_await mine.loop->sleep_for(1_min);
  co_return "done";
}
task<void> hello(web::event_writer& out, desk& mine) {
  (void)co_await out.send({.data = "hello"});
  (void)co_await mine.loop->sleep_for(1_h, out.stop());
}
struct api : web::routes<web::get<"/porch", porch_of_all>, web::put<"/porch/on", porch_on>,
                         web::get<"/which", which>, web::get<"/fails", fails>,
                         web::get<"/slow", takes_its_time>, web::get<"/stubborn", takes_a_minute>,
                         web::events<"/news", hello>> {};

struct world {
  made_up_network net;
  all_lamps home;
  std::vector<std::string> got; // answers

  auto sleep(time::duration time) { return net.loop().sleep_for(time); }
  void stop() { net.press_ctrl_c(); }
  [[nodiscard]] std::vector<std::string> lines(std::string_view with) const {
    std::vector<std::string> found;
    std::ranges::copy_if(net.told(), std::back_inserter(found),
                         [&](const std::string& line) { return has(line, with); });
    return found;
  }
};

const auto serves = [](auto& net, auto& home, auto& mine, const auto&... how) {
  return web::serve<api>(net, home, mine, how...);
};
// Serves on `cores` cores until `client`, which begins after 10 ms, presses Ctrl-C.
template <class World, class Prepare, class... Option>
void play_on(std::size_t cores, World& at, task<void> (*client)(std::type_identity_t<World>&),
             Prepare prepare, const Option&... option) {
  made_up_cores on(at.net, cores);
  prepare(on);
  at.net.after(10_ms, [&] { REQUIRE(at.net.loop().spawn(client(at))); });
  on.run(serves, at.home, net::one_each<desk>(), option...);
}
const auto nothing_more = [](made_up_cores&) {};

// So many at once ask, and all answers are in `got`.
task<void> ask(world& on, std::string text) {
  on.got.push_back(co_await answer_to(on.net, std::move(text)));
}
task<void> ask_at_once(world& on, int clients, std::string_view path) {
  co_await exec::with_scope([&](exec::open_scope& all) {
    for (int i = 0; i < clients; ++i)
      all.start(ask(on, get(path)));
  });
}
std::ptrdiff_t count(const std::vector<std::string>& answers, std::string_view part) {
  return std::ranges::count_if(answers, [&](const std::string& one) { return has(one, part); });
}

task<void> twelve_at_once(world& on) {
  co_await ask_at_once(on, 12, "/which");
  on.stop();
}

} // namespace

TEST_CASE("web server cores: all cores answer, each its part, and one line says that they serve") {
  world at;
  play_on(3, at, twelve_at_once, nothing_more);
  for (const std::string_view core : {"\r\n\r\n0", "\r\n\r\n1", "\r\n\r\n2"})
    CHECK_EQ(count(at.got, core), 4);
  CHECK(at.net.told() ==
        std::vector<std::string>{"serving on http://127.0.0.1:8080/porch, on 3 cores"});
}

TEST_CASE("web server cores: a program for every core says so on one core too") {
  world at;
  play_on(1, at, twelve_at_once, nothing_more);
  CHECK_EQ(count(at.got, "\r\n\r\n0"), 12);
  CHECK(at.net.told() ==
        std::vector<std::string>{"serving on http://127.0.0.1:8080/porch, on 1 core"});
}

TEST_CASE("web server cores: what one client changes, every other one sees") {
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        (void)co_await answer_to(on.net, "PUT /porch/on HTTP/1.1\r\nHost: localhost\r\n\r\n");
        co_await ask_at_once(on, 6, "/porch");
        on.stop();
      },
      nothing_more);
  CHECK_EQ(count(at.got, "\r\n\r\non"), 6);
}

TEST_CASE("web server cores: a core that comes late is told of, and does not hold up the rest") {
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        co_await ask_at_once(on, 2, "/which");
        (void)co_await on.sleep(4_s);
        on.stop();
      },
      [](made_up_cores& on) { on.starts_late(2, 3_s); });
  CHECK_EQ(count(at.got, "200 OK"), 2);
  CHECK(at.net.told() ==
        std::vector<std::string>{"serving on http://127.0.0.1:8080/porch, on 2 of 3 cores",
                                 "serving on http://127.0.0.1:8080/porch, on 3 cores"});
}

TEST_CASE("web server cores: limits::requests counts the requests of all cores") {
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        co_await ask_at_once(on, 9, "/slow");
        co_await ask_at_once(on, 4, "/slow"); // the places are free again
        on.stop();
      },
      nothing_more, web::limits{.requests = 4});
  CHECK_EQ(count(at.got, "\r\n\r\ndone"), 8);
  CHECK_EQ(count(at.got, "503 "), 5);
  CHECK_EQ(count(at.got, "Retry-After: 1\r\n"), 5);
}

TEST_CASE("web server cores: a stream of events takes a place too, and is refused without one") {
  world at;
  play_on(
      2, at,
      [](world& on) -> task<void> {
        caller first(on.net);
        REQUIRE(co_await first.connect());
        (void)co_await first.say(get("/news"));
        on.got.push_back(co_await first.hear(500_ms));
        on.got.push_back(co_await answer_to(on.net, get("/news")));
        on.got.push_back(co_await answer_to(on.net, get("/which")));
        first.hang_up();
        (void)co_await on.sleep(1_s);
        on.got.push_back(co_await answer_to(on.net, get("/which")));
        on.stop();
      },
      nothing_more, web::limits{.requests = 1});
  REQUIRE(at.got.size() == 4);
  CHECK(has(at.got[0], "data:hello"));
  CHECK(has(at.got[1], "503 "));
  CHECK(has(at.got[1], "Too many requests"));
  CHECK(has(at.got[2], "503 "));
  CHECK(has(at.got[3], "200 OK"));
}

TEST_CASE("web server cores: a request that is refused for its name needs no place") {
  world at;
  play_on(
      2, at,
      [](world& on) -> task<void> {
        caller first(on.net);
        REQUIRE(co_await first.connect());
        (void)co_await first.say(get("/news")); // has the one place
        (void)co_await first.hear(100_ms);
        on.got.push_back(co_await answer_to(on.net, get("/which", "evil.example")));
        on.got.push_back(co_await answer_to(on.net, get("/which")));
        on.stop();
      },
      nothing_more, web::limits{.requests = 1});
  REQUIRE(at.got.size() == 2);
  CHECK(has(at.got[0], "421 "));
  CHECK(has(at.got[1], "503 "));
}

TEST_CASE("web server cores: clients that go before their answer leave their places") {
  world at;
  play_on(
      2, at,
      [](world& on) -> task<void> {
        for (int i = 0; i < 5; ++i) {
          caller gone(on.net);
          REQUIRE(co_await gone.connect());
          (void)co_await gone.say(get("/slow"));
          (void)co_await on.sleep(50_ms);
          gone.hang_up();
          (void)co_await on.sleep(1_s);
        }
        on.got.push_back(co_await answer_to(on.net, get("/which")));
        on.stop();
      },
      nothing_more, web::limits{.requests = 1});
  REQUIRE(at.got.size() == 1);
  CHECK(has(at.got[0], "200 OK"));
}

TEST_CASE("web server cores: who has an answer and stays needs no place") {
  world at;
  play_on(
      2, at,
      [](world& on) -> task<void> {
        std::array<std::optional<caller>, 3> stay;
        for (auto& one : stay) {
          one.emplace(on.net);
          REQUIRE(co_await one->connect());
          (void)co_await one->say(get("/which"));
          on.got.push_back(co_await one->hear(100_ms));
        }
        on.stop();
      },
      nothing_more, web::limits{.requests = 1});
  CHECK_EQ(count(at.got, "200 OK"), 3);
}

TEST_CASE("web server cores: limits::connections counts the connections of all cores") {
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        std::array<std::optional<caller>, 4> open;
        for (auto& one : open) {
          one.emplace(on.net);
          REQUIRE(co_await one->connect());
        }
        (void)co_await on.sleep(100_ms);
        on.got.push_back(co_await answer_to(on.net, get("/which")));
        open[0].reset();
        (void)co_await on.sleep(100_ms);
        on.got.push_back(co_await answer_to(on.net, get("/which")));
        on.stop();
      },
      nothing_more, web::limits{.connections = 4});
  REQUIRE(at.got.size() == 2);
  CHECK(has(at.got[0], "503 "));
  CHECK(has(at.got[1], "200 OK"));
}

TEST_CASE("web server cores: failed handlers get one line a second, on whatever core") {
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        co_await ask_at_once(on, 6, "/fails");
        (void)co_await on.sleep(2_s);
        on.stop();
      },
      nothing_more);
  CHECK_EQ(count(at.got, "500 "), 6);
  const auto lines = at.lines("GET /fails failed");
  REQUIRE(lines.size() == 2);
  CHECK(has(lines[1], "(and 4 more before)"));
}

TEST_CASE("web server cores: at the end one line has the sum of what is still open") {
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        std::array<std::optional<caller>, 5> open;
        for (auto& one : open) {
          one.emplace(on.net);
          REQUIRE(co_await one->connect());
          (void)co_await one->say(get("/stubborn"));
        }
        (void)co_await on.sleep(100_ms);
        on.stop();
        (void)co_await on.sleep(10_s);
      },
      nothing_more);
  CHECK(at.lines("ending") ==
        std::vector<std::string>{
            "ending: 5 requests still get their answer (Ctrl-C again ends at once)"});
  CHECK(at.lines("still waiting") ==
        std::vector<std::string>{
            "still waiting: 5 handlers go on after their requests were stopped"});
}

TEST_CASE("web server cores: over https all are one server with one certificate") {
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        (void)co_await on.sleep(100_ms);
        std::array<std::optional<secure_caller>, 6> open;
        for (auto& one : open) { // each knows the one certificate that is in the file
          one.emplace(on.net);
          co_await one->connect();
          co_await one->say(get("/which"));
          on.got.push_back(co_await one->hear());
        }
        on.stop();
      },
      nothing_more, kept);
  for (const std::string_view core : {"\r\n\r\n0", "\r\n\r\n1", "\r\n\r\n2"})
    CHECK_EQ(count(at.got, core), 2);
  CHECK_EQ(at.lines("SHA-256").size(), 1U);
  CHECK_EQ(at.lines("serving on https://").size(), 1U);
}

TEST_CASE("web server cores: a key that is damaged stops them all") {
  world at;
  at.net.files()[std::string(key_file)].bytes.assign(500, std::byte{7});
  bool failed = false;
  try {
    play_on(3, at, twelve_at_once, nothing_more, kept);
  } catch (const state_conflict&) {
    failed = true;
  }
  CHECK(failed);
  CHECK(at.lines("serving on").empty());
}

namespace {

std::string with_password(const std::string& password) {
  return "GET /which HTTP/1.1\r\nHost: localhost:8080\r\nAuthorization: " +
         web::testing::detail::basic_field(password) + "\r\n\r\n";
}
task<void> signs_in(world& on) {
  (void)co_await on.sleep(100_ms);
  const auto lines = on.lines("the password is ");
  REQUIRE(lines.size() == 1);
  const std::string right = with_password(lines[0].substr(16, 14));
  for (int i = 0; i < 6; ++i)
    on.got.push_back(co_await answer_to(on.net, right));
  for (int i = 0; i < 3; ++i)
    on.got.push_back(co_await answer_to(on.net, with_password("not-it")));
  on.stop();
}

} // namespace

TEST_CASE("web server cores: one password is good on all, and wrong ones get one line") {
  world at;
  play_on(3, at, signs_in, nothing_more, web::password{});
  CHECK_EQ(count(at.got, "200 OK"), 6);
  CHECK_EQ(count(at.got, "403 "), 3);
  const auto lines = at.lines("wrong password");
  CHECK_EQ(lines.size(), 2U); // the first, and at the end the rest
}

TEST_CASE("web server cores: a stranger takes no place of limits::requests") {
  world at;
  play_on(
      2, at,
      [](world& on) -> task<void> {
        (void)co_await on.sleep(100_ms);
        const std::string right = with_password(on.lines("the password is ").at(0).substr(16, 14));
        for (int i = 0; i < 3; ++i)
          on.got.push_back(co_await answer_to(on.net, get("/which")));
        on.got.push_back(co_await answer_to(on.net, right));
        on.stop();
      },
      nothing_more, web::password{}, web::limits{.requests = 1});
  CHECK_EQ(count(at.got, "403 "), 3);
  CHECK_EQ(count(at.got, "200 OK"), 1);
}

namespace {

// What came over HTTP/2, for each connection.
std::vector<std::vector<answer>> over_http2;

task<void> ask_over_one(world& on, std::vector<wanted> all) {
  clear_http2_caller one(on.net);
  co_await one.connect();
  over_http2.push_back(co_await one.ask(std::move(all)));
  co_await one.close();
}
task<void> ask_over_three(world& on, const wanted& what, std::size_t times_each) {
  co_await exec::with_scope([&](exec::open_scope& all) {
    for (int i = 0; i < 3; ++i)
      all.start(ask_over_one(on, times(times_each, what)));
  });
}
std::size_t with_status(std::uint16_t status) {
  std::size_t count = 0;
  for (const auto& one : over_http2)
    count += lamp_house::with_status(one, status);
  return count;
}
std::vector<wanted> right_and_wrong(const std::string& password) {
  return {{"/which", "GET", "localhost", password},
          {"/which", "GET", "localhost", "aaaa-aaaa-aaaa"},
          {"/which"}};
}

} // namespace

TEST_CASE("web server cores: a connection of HTTP/2 has all its answers from one core") {
  over_http2.clear();
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        co_await ask_over_three(on, {"/which"}, 5);
        on.stop();
      },
      nothing_more, web::h2{});
  REQUIRE(over_http2.size() == 3u);
  std::string cores;
  for (const auto& one : over_http2) {
    REQUIRE(one.size() == 5u);
    cores += one[0].text;
    for (const answer& it : one) {
      CHECK_EQ(it.status, 200);
      CHECK_EQ(it.text, one[0].text);
    }
  }
  std::ranges::sort(cores);
  CHECK_EQ(cores, "012");
}

TEST_CASE("web server cores: limits::requests counts those of HTTP/2 on all cores too") {
  over_http2.clear();
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        co_await ask_over_three(on, {"/slow"}, 5);
        co_await ask_over_one(on, times(7, {"/slow"})); // the places are free again
        on.stop();
      },
      nothing_more, web::h2{}, web::limits{.requests = 7});
  REQUIRE(over_http2.size() == 4u);
  CHECK_EQ(lamp_house::with_status(over_http2[3], 200), 7u);
  CHECK_EQ(with_status(200), 14u);
  CHECK_EQ(with_status(503), 8u);
}

TEST_CASE("web server cores: over HTTP/2 too one password is good on all, and wrong ones get one "
          "line") {
  over_http2.clear();
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        (void)co_await on.sleep(100_ms);
        const std::string right = on.lines("the password is ").at(0).substr(16, 14);
        for (int i = 0; i < 3; ++i)
          co_await ask_over_one(on, right_and_wrong(right));
        on.stop();
      },
      nothing_more, web::h2{}, web::password{});
  CHECK_EQ(with_status(200), 3u);
  CHECK_EQ(with_status(403), 6u);
  CHECK_EQ(at.lines("wrong password").size(), 2u); // the first, and at the end the rest
}

namespace {

struct at_home : world {
  net::testing::made_up_neighbor somebody{net, net::testing::made_up_link::cable, "phone"};
};

} // namespace

TEST_CASE("web server cores: one name for all, and each leads who comes by another one to it") {
  at_home at;
  play_on(
      3, at,
      [](at_home& on) -> task<void> {
        (void)co_await on.sleep(5_s);
        const io::ipv4_address found = co_await on.somebody.finds("lamp.local");
        CHECK(found == on.net.address_on(net::testing::made_up_link::cable));
        for (int i = 0; i < 3; ++i) {
          on.got.push_back(co_await answer_to(on.net, get("/which", "lamp.local")));
          on.got.push_back(co_await answer_to(on.net, get("/which", "evil.example")));
        }
        on.stop();
      },
      nothing_more, web::from_everywhere{}, web::found_as{"lamp"});
  CHECK_EQ(count(at.got, "200 OK"), 3);
  CHECK_EQ(count(at.got, "421 "), 3);
  CHECK_EQ(count(at.got, "<a href=\"http://lamp.local:8080/\">"), 3);
  CHECK_EQ(at.lines("serving on http://lamp.local:8080/porch").size(), 1U);
  CHECK_EQ(at.lines("refused evil.example").size(), 1U);
  CHECK(at.lines("lamp-2").empty());
}

TEST_CASE("web server cores: a port that is taken is told once, and ends the program") {
  world at;
  auto taken = at.net.listen({io::ipv6_address::any(), 8080});
  bool failed = false;
  try {
    play_on(3, at, twelve_at_once, nothing_more);
  } catch (const state_conflict& e) {
    failed = e.is(web::serve_error::port_taken);
  }
  CHECK(failed);
  CHECK(at.net.told() == std::vector<std::string>{
                             "port 8080 is in use: by another program, or this one runs already"});
}

namespace {

struct counted {
  std::atomic<int> visitors{0};
  using shared_by_threads = void;
};
std::string_view visit(counted& it) {
  ++it.visitors;
  return "welcome";
}
struct counted_api : web::routes<web::get<"/", visit>> {};
// The same object, of a filter alone.
struct visitor {
  int number = 0;
};
web::result<visitor, web::forbidden_t> lets_in(counted& it) { return visitor{++it.visitors}; }
std::string_view welcome() { return "welcome"; }
struct filtered_api : web::routes<web::group<"", web::filter<lets_in>, web::get<"/", welcome>>> {};
// Each core makes the object itself, though its type is one that all could share.
template <class Api, class Network>
task<void> makes_its_own(Network& net, const web::port& at) {
  counted mine;
  co_await web::serve<Api>(net, mine, at);
}
std::string why_not(world& at, std::size_t cores, auto program, auto&&... with) {
  made_up_cores on(at.net, cores);
  try {
    on.run(program, std::forward<decltype(with)>(with)...);
  } catch (const invalid_argument& e) {
    return e.what();
  }
  return "it served";
}

} // namespace

TEST_CASE("web server cores: an object that each core has made is refused at the start, by name") {
  for (const std::size_t cores : {1U, 3U}) { // it does not depend on the machine
    world at;
    const std::string why = why_not(
        at, cores, [](auto& net, auto& port) { return makes_its_own<counted_api>(net, port); },
        web::port{});
    CHECK(has(why, "an object that net::run_on_every_core was not given"));
    REQUIRE(at.net.told().size() == 1);
    CHECK(has(at.net.told()[0], "counted"));
    CHECK(has(at.net.told()[0], "sync::guarded"));
    CHECK(has(at.net.told()[0], "net::one_each"));
  }
}

namespace {

counted visitors_of_all;

} // namespace

TEST_CASE("web server cores: a global object is refused too, with words that are true of it") {
  world at;
  const std::string why = why_not(
      at, 2,
      [](auto& net, auto& port) { return web::serve<counted_api>(net, visitors_of_all, port); },
      web::port{});
  CHECK(has(why, "a sync::guarded for all cores, a global one too"));
  REQUIRE(at.net.told().size() == 1);
  CHECK(has(at.net.told()[0], "was not given this object: "));
  CHECK(has(at.net.told()[0], "Give it there, a global one too"));
}

TEST_CASE("web server cores: so is one that only a filter takes") {
  world at;
  const std::string why = why_not(
      at, 2, [](auto& net, auto& port) { return makes_its_own<filtered_api>(net, port); },
      web::port{});
  CHECK(has(why, "an object that net::run_on_every_core was not given"));
  REQUIRE(at.net.told().size() == 1);
  CHECK(has(at.net.told()[0], "counted"));
}

TEST_CASE("web server cores: so is an arena memory that each core has made") {
  world at;
  counted all;
  const std::string why = why_not(
      at, 2,
      [](auto& net, auto& given) {
        return [](auto& on, counted& shared) -> task<void> {
          alloc::arena_memory own;
          co_await web::serve<counted_api>(on, shared, web::arenas_from{own});
        }(net, given);
      },
      all);
  CHECK(has(why, "an object that net::run_on_every_core was not given"));
}

TEST_CASE("web server cores: cores that serve one port in different ways are refused") {
  world at;
  counted all;
  const std::string why = why_not(
      at, 2,
      [](auto& net, auto& given) -> task<void> {
        if (net.core().first())
          return web::serve<counted_api>(net, given);
        return web::serve<counted_api>(net, given, web::https{});
      },
      all);
  CHECK(has(why, "in different ways"));
}

namespace {

// Core 1 has work beside its server, whose end ends that: at 8080, for 100 ms.
template <class Network>
task<void> work_a_while(Network& net, io::cancel_source& stop) {
  (void)co_await net.loop().sleep_for(100_ms);
  if (net.core().index() == 1)
    stop.request_cancel();
}
template <class Network>
task<void> end_soon(Network& net) {
  (void)co_await net.loop().sleep_for(100_ms);
  net.core().end_all();
}
template <class Network, class... Option>
task<void> serve_beside_work(Network& net, counted& all, std::atomic<int>& ended,
                             Option... option) {
  io::cancel_source stop;
  co_await when_all(web::serve<counted_api>(net, all, stop.token(), option...),
                    work_a_while(net, stop));
  ended += net.loop().now() < time::instant{} + 120_ms ? 1 : 0;
}
task<void> look_and_stop(world& on) {
  on.got.push_back(co_await answer_to(on.net, get("/")));
  on.stop();
}
// Three, so that each core that still serves has one.
task<void> look_in_secret_and_stop(world& on) {
  for (int i = 0; i < 3; ++i) {
    secure_caller one(on.net);
    co_await one.connect();
    co_await one.say(get("/"));
    on.got.push_back(co_await one.hear());
  }
  on.stop();
}
// The core with the name ends its server after ten seconds.
template <class Network>
task<void> serve_by_name(Network& net, counted& all) {
  io::cancel_source stop;
  const auto end_later = [](Network& on, io::cancel_source& of) -> task<void> {
    (void)co_await on.loop().sleep_for(10_s);
    if (on.core().first())
      of.request_cancel();
  };
  co_await when_all(web::serve<counted_api>(net, all, stop.token(), web::from_everywhere{},
                                            web::found_as{"lamp"}),
                    end_later(net, stop));
}

} // namespace

TEST_CASE("web server cores: a program ends the server of its core, and a line says who goes on") {
  world at;
  counted all;
  std::atomic<int> ended = 0;
  at.net.after(150_ms, [&] { REQUIRE(at.net.loop().spawn(look_and_stop(at))); });
  made_up_cores on(at.net, 3);
  on.run([](auto& net, auto& given, auto& done) { return serve_beside_work(net, given, done); },
         all, ended);
  CHECK_EQ(ended.load(), 1);
  REQUIRE(at.got.size() == 1);
  CHECK(has(at.got[0], "welcome"));
  CHECK_EQ(
      at.lines("the program ended its server on one core, and others may still serve: ").size(),
      1U);
}

TEST_CASE("web server cores: over https the others go on too when one core's server ends") {
  world at;
  counted all;
  std::atomic<int> ended = 0;
  at.net.after(150_ms, [&] { REQUIRE(at.net.loop().spawn(look_in_secret_and_stop(at))); });
  made_up_cores on(at.net, 3);
  on.run([](auto& net, auto& given, auto& done,
            const auto& how) { return serve_beside_work(net, given, done, how); },
         all, ended, kept);
  CHECK_EQ(ended.load(), 1);
  CHECK_EQ(count(at.got, "welcome"), 3);
  CHECK_EQ(at.lines("and others may still serve: ").size(), 1U);
}

TEST_CASE("web server cores: a line says that the server's name ends with the core that has it") {
  at_home at;
  counted all;
  at.net.after(20_s, [&] { at.stop(); });
  made_up_cores on(at.net, 3);
  on.run([](auto& net, auto& given) { return serve_by_name(net, given); }, all);
  CHECK_EQ(at.lines("others may still serve, but the name lamp.local is no longer answered").size(),
           1U);
}

TEST_CASE("web server cores: net.core().end_all() on one core ends the server on all") {
  world at;
  counted all;
  at.net.after(1_s, [&] { at.stop(); }); // if nobody has ended by then
  made_up_cores on(at.net, 3);
  on.run(
      [](auto& net, auto& given) -> task<void> {
        if (net.core().index() == 1)
          REQUIRE(net.loop().spawn(end_soon(net)));
        co_await web::serve<counted_api>(net, given);
      },
      all);
  CHECK(at.net.loop().now() < time::instant{} + 200_ms);
  CHECK(at.lines("the program ended").empty());
}

TEST_CASE("web server cores: a core that throws ends the server on all") {
  world at;
  counted all;
  bool thrown = false;
  made_up_cores on(at.net, 3);
  try {
    on.run(
        [](auto& net, auto& given) {
          return [](auto& core_net, counted& shared) -> task<void> {
            if (!core_net.core().first()) {
              co_await web::serve<counted_api>(core_net, shared);
              co_return;
            }
            (void)co_await core_net.loop().sleep_for(100_ms);
            throw std::runtime_error("no lamp");
          }(net, given);
        },
        all);
  } catch (const std::runtime_error&) {
    thrown = true;
  }
  CHECK(thrown);
}
