// An API whose refusals all have one form (vtr/web/refusals.hpp), served by web::serve: each answer
// that no handler wrote, from a request that cannot be read to one connection too many.
#include "lamp_house.hpp"

#include <string>
#include <string_view>
#include <vtr/json/bounded.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/refusals.hpp>
#include <vtr/web/testing/caller.hpp>

using namespace lamp_house;

namespace {

// A result that writes a refusal itself, with a body or without one.
struct wrong_seat {
  std::string_view field;
};
// What a form may return: a body whose writer says no type, and a type without a body.
struct bare_words {
  std::string_view text;
};
struct only_a_type {};

} // namespace

namespace vtr::web {
template <>
struct body_writer<wrong_seat> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const wrong_seat& value) noexcept {
    rs.status = 422;
    if (value.field.empty())
      return;
    rs.content_type = "application/problem+json";
    (void)rs.write(value.field);
  }
};
template <>
struct body_writer<bare_words> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const bare_words& value) noexcept {
    (void)rs.write(value.text);
  }
};
template <>
struct body_writer<only_a_type> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const only_a_type&) noexcept {
    rs.content_type = "application/json";
  }
};
} // namespace vtr::web

namespace {

struct trouble {
  std::string_view error;
  static constexpr auto json = vtr::json::fields("error", &trouble::error);
};

// {"error":"not_found"}: the outcome's word, or one for the status.
struct in_json {
  static std::string_view word_of(const web::refused& why) noexcept {
    if (!why.word.empty())
      return why.word;
    switch (why.status) {
    case 400:
      return "bad_request";
    case 401:
      return "not_signed_in";
    case 404:
      return "not_found";
    case 405:
      return "wrong_method";
    case 408:
      return "too_slow";
    case 413:
    case 431:
      return "too_large";
    case 500:
      return "our_fault";
    case 503:
      return "busy";
    default:
      return "refused";
    }
  }
  web::with_status<trouble> answer_refusal(const web::refused& why) const noexcept {
    // This API knows no 415 and no 422.
    const bool unread = why.status == 415 || why.status == 422;
    return {static_cast<std::uint16_t>(unread ? 400 : why.status),
            {unread ? "bad_request" : word_of(why)}};
  }
};

struct wish {
  std::uint32_t lamp = 0;
  std::optional<web::problem> check() const {
    if (lamp > 9)
      return web::problem{"there are ten lamps", "/lamp"};
    return {};
  }
  static constexpr auto json = vtr::json::fields("lamp", &wish::lamp);
};
struct someone {
  int number = 0;
};
web::result<someone, web::unauthorized_t<"Bearer">, web::unauthorized_t<"Bearer", "expired">>
who_asks(const web::field<"authorization">& given) {
  if (given.value == "Bearer old")
    return web::unauthorized<"Bearer", "expired">();
  if (given.value != "Bearer me")
    return web::unauthorized<"Bearer">();
  return someone{1};
}
using lamp_answer = web::result<std::string_view, web::not_found_t, web::status_of<409, "taken">,
                                web::status_of<409, "broken_bulb">>;
lamp_answer lamp(house&, std::uint32_t number) {
  if (number == 1)
    return web::status_of<409, "taken">{};
  if (number == 2)
    return web::status_of<409, "broken_bulb">{};
  if (number == 3)
    return web::not_found();
  return std::string_view("on");
}
web::handler_task<lamp_answer> slow_lamp(web::arena&, house& home, std::uint32_t number) {
  (void)co_await home.loop->sleep_for(1_ms);
  co_return lamp(home, number);
}
web::handler_task<std::string_view> slow_fault(web::arena&, house& home) {
  (void)co_await home.loop->sleep_for(1_ms);
  raise<io_failure>(errc::timed_out);
}
std::string_view with_body(house&, const wish&) { return "done"; }
// Its own answer, which stays as it is.
void own_words(http::response& rs) {
  rs.status = 404;
  (void)rs.write("mine");
}
web::unavailable_t later() { return web::unavailable(4); }

struct plain_api : web::routes<web::get<"/lamp/{n}", lamp>, web::get<"/broken", broken>,
                               web::get<"/own", own_words>, web::get<"/later", later>,
                               web::put<"/on", turn_on>> {};
struct waiting_api : web::routes<web::get<"/lamp/{n}", slow_lamp>, web::get<"/broken", slow_fault>,
                                 web::get<"/own", own_words>, web::get<"/later", later>> {};
struct body_api : web::routes<web::post<"/wish", with_body, web::json_limit<100>>,
                              web::get<"/lamp/{n}", lamp>> {};
struct full_api
    : web::routes<web::group<"", web::filter<who_asks>, web::get<"/lamp/{n}", slow_lamp>,
                             web::post<"/wish", with_body, web::json_limit<100>>,
                             web::get<"/fast/{n}", lamp>>,
                  web::events<"/news", news>> {};

// The status and the body, without the fields.
std::string brief(std::string_view answer) {
  const auto end = answer.find("\r\n\r\n");
  return std::string(answer.substr(9, 3)) + " " +
         (end == std::string_view::npos ? "?" : std::string(answer.substr(end + 4)));
}
std::string asks(std::string_view path, std::string_view more = {}) {
  return "GET " + std::string(path) + " HTTP/1.1\r\nHost: localhost\r\n" + std::string(more) +
         "\r\n";
}
std::string with_field_of_size(std::size_t size) {
  return asks("/lamp/4", "X: " + std::string(size, 'x') + "\r\n");
}
std::string posts(std::string_view body, std::string_view more = {}) {
  return "POST /wish HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\n" +
         std::string(more) + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" +
         std::string(body);
}

} // namespace

TEST_CASE("web server refusals: a plain table's are in the program's form, with their fields") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string none = co_await answer_to(on.net, asks("/none"));
        CHECK_EQ(brief(none), R"(404 {"error":"not_found"})");
        CHECK(has(none, "\r\nContent-Type: application/json\r\n"));
        CHECK(has(none, "\r\nContent-Length: 21\r\n"));
        const std::string taken = co_await answer_to(on.net, asks("/lamp/1"));
        CHECK_EQ(brief(taken), R"(409 {"error":"taken"})");
        const std::string bulb = co_await answer_to(on.net, asks("/lamp/2"));
        CHECK_EQ(brief(bulb), R"(409 {"error":"broken_bulb"})");
        const std::string three = co_await answer_to(on.net, asks("/lamp/3"));
        CHECK_EQ(brief(three), R"(404 {"error":"not_found"})");
        const std::string good = co_await answer_to(on.net, asks("/lamp/4"));
        CHECK_EQ(brief(good), "200 on");
        CHECK(has(good, "\r\nContent-Type: text/plain"));
        const std::string method = co_await answer_to(on.net, asks("/on"));
        CHECK_EQ(brief(method), R"(405 {"error":"wrong_method"})");
        CHECK(has(method, "\r\nAllow: PUT\r\n"));
        const std::string wait = co_await answer_to(on.net, asks("/later"));
        CHECK_EQ(brief(wait), R"(503 {"error":"busy"})");
        CHECK(has(wait, "\r\nRetry-After: 4\r\n"));
        const std::string own = co_await answer_to(on.net, asks("/own"));
        CHECK_EQ(brief(own), "404 mine");
        const std::string fault = co_await answer_to(on.net, asks("/broken"));
        CHECK_EQ(brief(fault), R"(500 {"error":"our_fault"})");
        const std::string set =
            co_await answer_to(on.net, "PUT /on HTTP/1.1\r\nHost: localhost\r\n\r\n");
        CHECK(set.starts_with("HTTP/1.1 204"));
        on.stop();
      },
      in_json{});
}

namespace {
wrong_seat seat(house&, std::uint32_t row) {
  return {row == 1 ? std::string_view(R"({"bad_field":"seats"})") : std::string_view()};
}
web::result<wrong_seat, web::not_found_t> maybe_seat(house& home, std::uint32_t row) {
  return seat(home, row);
}
std::string_view nowhere_else() { return "made"; }
web::created_with<std::string_view> made_at(std::uint32_t good) {
  return web::created(nowhere_else(), good == 1 ? std::string_view("/seats/7") : "a b");
}
// Sends the request's own bytes back, and says no all the same.
web::status_of<422> sends_back(const http::request& rq, http::response& rs) {
  static http::retention_budget budget{1 << 20};
  rs.forward(rq.detach(budget));
  return {};
}
web::result<web::created_with<std::string_view>, web::not_found_t> maybe_made(std::uint32_t good) {
  return made_at(good);
}
struct seats_api
    : web::routes<web::get<"/seat/{row}", seat>, web::post<"/back", sends_back>,
                  web::get<"/maybe/{row}", maybe_seat>, web::post<"/made/{good}", made_at>,
                  web::post<"/perhaps/{good}", maybe_made>> {};
struct in_bare_words {
  bare_words answer_refusal(const web::refused&) const noexcept { return {"no"}; }
};
struct in_a_type {
  only_a_type answer_refusal(const web::refused&) const noexcept { return {}; }
};
// Changes a status into one whose answer must have a field.
struct takes_for_another {
  web::with_status<std::string_view> answer_refusal(const web::refused& why) const noexcept {
    const auto asked = why.head == nullptr ? std::string_view() : why.head->target.substr(1);
    std::uint16_t instead = 0;
    for (const char digit : asked)
      instead = static_cast<std::uint16_t>(instead * 10 + (digit - '0'));
    return {instead, "form"};
  }
};
} // namespace

TEST_CASE("web server refusals: a body that a result writes for its own refusal stays, and an "
          "empty one is the form's") {
  scene at;
  play<seats_api>(
      at,
      [](scene& on) -> task<void> {
        for (const std::string_view path : {"/seat/", "/maybe/"}) {
          const std::string own = co_await answer_to(on.net, asks(std::string(path) + "1"));
          CHECK_EQ(brief(own), R"(422 {"bad_field":"seats"})");
          CHECK(has(own, "\r\nContent-Type: application/problem+json\r\n"));
          const std::string empty = co_await answer_to(on.net, asks(std::string(path) + "2"));
          CHECK_EQ(brief(empty), R"(400 {"error":"bad_request"})");
        }
        const std::string back = co_await answer_to(
            on.net, "POST /back HTTP/1.1\r\nHost: localhost\r\nContent-Length: 4\r\n\r\nseat");
        CHECK_EQ(brief(back), "422 seat"); // the form, which is not asked, would make a 400 of it
        CHECK(has(back, "\r\nContent-Type: text/plain; charset=utf-8\r\n"));
        for (const std::string_view path : {"/made/", "/perhaps/"}) {
          const auto create = [path](char good) {
            return "POST " + std::string(path) + good + " HTTP/1.1\r\nHost: localhost\r\n\r\n";
          };
          const std::string made = co_await answer_to(on.net, create('1'));
          CHECK_EQ(brief(made), "201 made");
          const std::string nowhere = co_await answer_to(on.net, create('2'));
          CHECK_EQ(brief(nowhere), R"(500 {"error":"our_fault"})");
        }
        on.stop();
      },
      in_json{});
}

TEST_CASE("web server refusals: a form's body without a type is text, and a type without a body "
          "is not kept") {
  const auto client = [](scene& on) -> task<void> {
    const std::string none = co_await answer_to(on.net, asks("/none"));
    CHECK(has(none, "\r\nContent-Type: text/plain; charset=utf-8\r\n"));
    CHECK(brief(none) == "404 no" || brief(none) == "404 Not Found\n");
    on.stop();
  };
  scene bare, typed;
  play<plain_api>(bare, client, in_bare_words{});
  play<plain_api>(typed, client, in_a_type{});
}

TEST_CASE("web server refusals: no form makes one that must have a field of another") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        for (const std::string_view kept : {"/401", "/405", "/407", "/426", "/399", "/600"}) {
          const std::string answer = co_await answer_to(on.net, asks(kept));
          CHECK_EQ(brief(answer), "404 form");
        }
        for (const std::string_view given : {"/400", "/402", "/406", "/408", "/425", "/599"}) {
          const std::string answer = co_await answer_to(on.net, asks(given));
          CHECK_EQ(brief(answer), std::string(given.substr(1)) + " form");
        }
        on.stop();
      },
      takes_for_another{});
}

TEST_CASE("web server refusals: the same where handlers wait") {
  scene at;
  play<waiting_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string taken = co_await answer_to(on.net, asks("/lamp/1"));
        CHECK_EQ(brief(taken), R"(409 {"error":"taken"})");
        const std::string good = co_await answer_to(on.net, asks("/lamp/4"));
        CHECK_EQ(brief(good), "200 on");
        const std::string none = co_await answer_to(on.net, asks("/none"));
        CHECK_EQ(brief(none), R"(404 {"error":"not_found"})");
        const std::string own = co_await answer_to(on.net, asks("/own"));
        CHECK_EQ(brief(own), "404 mine");
        const std::string fault = co_await answer_to(on.net, asks("/broken"));
        CHECK_EQ(brief(fault), R"(500 {"error":"our_fault"})");
        on.stop();
      },
      in_json{});
}

TEST_CASE("web server refusals: a body that cannot be read, in the program's form and status") {
  scene at;
  play<body_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string good = co_await answer_to(on.net, posts(R"({"lamp":3})"));
        CHECK_EQ(brief(good), "200 done");
        const std::string broken_text = co_await answer_to(on.net, posts(R"({"lamp":)"));
        CHECK_EQ(brief(broken_text), R"(400 {"error":"bad_request"})");
        CHECK(!has(broken_text, "problem+json"));
        const std::string eleven = co_await answer_to(on.net, posts(R"({"lamp":11})"));
        CHECK_EQ(brief(eleven), R"(400 {"error":"bad_request"})");
        const std::string coded =
            co_await answer_to(on.net, posts(R"({"lamp":3})", "Content-Encoding: gzip\r\n"));
        CHECK_EQ(brief(coded), R"(400 {"error":"bad_request"})");
        CHECK(has(coded, "\r\nAccept-Encoding: identity\r\n"));
        const std::string large = co_await answer_to(on.net, posts(std::string(101, ' ')));
        CHECK_EQ(brief(large), R"(413 {"error":"too_large"})");
        const std::string taken = co_await answer_to(on.net, asks("/lamp/1"));
        CHECK_EQ(brief(taken), R"(409 {"error":"taken"})");
        on.stop();
      },
      in_json{});
}

TEST_CASE("web server refusals: a filter's, and what comes after it") {
  scene at;
  play<full_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string nobody = co_await answer_to(on.net, asks("/lamp/1"));
        CHECK_EQ(brief(nobody), R"(401 {"error":"not_signed_in"})");
        CHECK(has(nobody, "\r\nWWW-Authenticate: Bearer\r\n"));
        const std::string old =
            co_await answer_to(on.net, asks("/lamp/1", "Authorization: Bearer old\r\n"));
        CHECK_EQ(brief(old), R"(401 {"error":"expired"})");
        CHECK(has(old, "\r\nWWW-Authenticate: Bearer\r\n"));
        const std::string taken =
            co_await answer_to(on.net, asks("/lamp/1", "Authorization: Bearer me\r\n"));
        CHECK_EQ(brief(taken), R"(409 {"error":"taken"})");
        const std::string fast =
            co_await answer_to(on.net, asks("/fast/2", "Authorization: Bearer me\r\n"));
        CHECK_EQ(brief(fast), R"(409 {"error":"broken_bulb"})");
        const std::string word =
            co_await answer_to(on.net, asks("/lamp/one", "Authorization: Bearer me\r\n"));
        CHECK_EQ(brief(word), R"(404 {"error":"not_found"})");
        const std::string bad =
            co_await answer_to(on.net, posts("no", "Authorization: Bearer me\r\n"));
        CHECK_EQ(brief(bad), R"(400 {"error":"bad_request"})");
        const std::string large = co_await answer_to(
            on.net, posts(std::string(101, ' '), "Authorization: Bearer me\r\n"));
        CHECK_EQ(brief(large), R"(413 {"error":"too_large"})");
        // The second is an events route's path in another spelling, which is none.
        for (const std::string_view path : {"/none", "/new%73"}) {
          const std::string none = co_await answer_to(on.net, asks(path));
          CHECK_EQ(brief(none), R"(404 {"error":"not_found"})");
        }
        on.stop();
      },
      in_json{});
}

TEST_CASE("web server refusals: what the server refuses before the program sees it") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string line = co_await answer_to(on.net, "GET\r\n\r\n");
        CHECK_EQ(brief(line), R"(400 {"error":"bad_request"})");
        CHECK(has(line, "\r\nContent-Type: application/json\r\n"));
        CHECK(has(line, "\r\nConnection: close\r\n"));
        const std::string long_head = co_await answer_to(on.net, with_field_of_size(21'000));
        CHECK_EQ(brief(long_head), R"(431 {"error":"too_large"})");
        const std::string body = co_await answer_to(
            on.net, "PUT /on HTTP/1.1\r\nHost: localhost\r\nContent-Length: 9999999\r\n\r\n");
        CHECK_EQ(brief(body), R"(413 {"error":"too_large"})");
        const std::string version =
            co_await answer_to(on.net, "GET / HTTP/3.0\r\nHost: localhost\r\n\r\n");
        CHECK_EQ(brief(version), R"(505 {"error":"refused"})");
        const std::string name = co_await answer_to(on.net, get("/lamp/4", "other.example"));
        CHECK_EQ(brief(name), R"(421 {"error":"refused"})");
        caller slow(on.net);
        (void)co_await slow.connect();
        (void)co_await slow.say("GET /lamp/4 HT");
        const std::string late = co_await slow.hear(20_s);
        CHECK_EQ(brief(late), R"(408 {"error":"too_slow"})");
        on.stop();
      },
      in_json{});
}

TEST_CASE("web server refusals: a HEAD request gets the fields of a refusal and no body") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string none =
            co_await answer_to(on.net, "HEAD /none HTTP/1.1\r\nHost: localhost\r\n\r\n");
        CHECK_EQ(brief(none), "404 ");
        CHECK(has(none, "\r\nContent-Length: 21\r\n"));
        // Refused by the server: one whose head is there, and one whose head is not.
        const std::string body = co_await answer_to(
            on.net, "HEAD /none HTTP/1.1\r\nHost: localhost\r\nContent-Length: 9999999\r\n\r\n");
        CHECK_EQ(brief(body), "413 ");
        CHECK(has(body, "\r\nContent-Length: 21\r\n"));
        // Empty lines may stand before a request.
        for (const std::string_view before : {"", "\r\n", "\r\n\r\n"}) {
          const std::string field = co_await answer_to(
              on.net, std::string(before) + "HEAD /none HTTP/1.1\r\nno field\r\n\r\n");
          CHECK_EQ(brief(field), "400 ");
        }
        on.stop();
      },
      in_json{});
}

TEST_CASE("web server refusals: one connection too many is told in the program's form") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        caller first(on.net), second(on.net);
        (void)co_await first.connect();
        (void)co_await second.connect();
        (void)co_await second.say(get("/lamp/4"));
        const std::string busy = co_await second.hear();
        CHECK_EQ(brief(busy), R"(503 {"error":"busy"})");
        CHECK(has(busy, "\r\nContent-Type: application/json\r\n"));
        CHECK(has(busy, "\r\nContent-Length: 16\r\n"));
        CHECK(has(busy, "\r\nRetry-After: 1\r\n"));
        CHECK(has(busy, "\r\nConnection: close\r\n"));
        CHECK(second.closed);
        on.stop();
      },
      in_json{}, web::limits{.connections = 1});
}

TEST_CASE("web server refusals: one request too many too") {
  scene at;
  play<full_api>(
      at,
      [](scene& on) -> task<void> {
        caller news_reader(on.net), other(on.net);
        (void)co_await news_reader.connect();
        (void)co_await other.connect();
        (void)co_await news_reader.say(get("/news"));
        (void)co_await on.sleep(1_s);
        (void)co_await other.say(asks("/fast/4", "Authorization: Bearer me\r\n"));
        const std::string busy = co_await other.hear(1_s);
        CHECK_EQ(brief(busy), R"(503 {"error":"busy"})");
        CHECK(has(busy, "\r\nRetry-After: 1\r\n"));
        CHECK(!other.closed);
        on.stop();
      },
      in_json{}, web::limits{.requests = 1});
}

namespace {
// What each core has for itself.
struct desk {
  explicit desk(net::testing::made_up_core_network& net) : loop(&net.loop()) {}
  exec::executor* loop;
};
std::string_view lamp_there(const desk&) { return "on"; }
task<void> news_there(web::event_writer& out, desk& mine) {
  (void)co_await out.send({.data = "hello"});
  (void)co_await mine.loop->sleep_for(1_h, out.stop());
}
struct api_there : web::routes<web::get<"/lamp", lamp_there>, web::events<"/news", news_there>> {};

task<void> asks_two_cores(made_up_network& net) {
  caller reader(net);
  REQUIRE(co_await reader.connect());
  (void)co_await reader.say(get("/news")); // has the one place
  (void)co_await reader.hear(100_ms);
  for (const std::string_view path : {"/lamp", "/news", "/lamp", "/news"}) {
    const std::string busy = co_await answer_to(net, get(path));
    CHECK_EQ(brief(busy), R"(503 {"error":"busy"})");
    CHECK(has(busy, "\r\nRetry-After: 1\r\n"));
  }
  CHECK_EQ(brief(co_await answer_to(net, "GET\r\n\r\n")), R"(400 {"error":"bad_request"})");
  // A connection on each core that was refused a stream, and is served when there is room again.
  caller kept[2]{caller(net), caller(net)};
  for (caller& one : kept) {
    REQUIRE(co_await one.connect());
    (void)co_await one.say(get("/news"));
    CHECK_EQ(brief(co_await one.hear(100_ms)), R"(503 {"error":"busy"})");
  }
  reader.hang_up();
  (void)co_await net.loop().sleep_for(1_s);
  for (caller& one : kept) {
    (void)co_await one.say(get("/lamp"));
    CHECK_EQ(brief(co_await one.hear(100_ms)), "200 on");
  }
  for (int core = 0; core < 2; ++core)
    CHECK_EQ(brief(co_await answer_to(net, get("/none"))), R"(404 {"error":"not_found"})");
  net.press_ctrl_c();
}
} // namespace

TEST_CASE("web server refusals: on several cores they have the form too") {
  made_up_network net;
  net::testing::made_up_cores cores(net, 2);
  const in_json form;
  net.after(10_ms, [&] { REQUIRE(net.loop().spawn(asks_two_cores(net))); });
  cores.run(
      [](auto& at, auto& mine, const auto& say_no) {
        return web::serve<api_there>(at, mine, say_no, web::limits{.requests = 1});
      },
      net::one_each<desk>(), form);
}

namespace {
// A database that is away is busy, and nothing else is: the body is left to the refusals.
struct away_is_busy {
  static void answer_failure(const http::request_head&, const std::exception* thrown,
                             http::response& rs) noexcept {
    if (dynamic_cast<const vtr::io_failure*>(thrown) != nullptr)
      rs.status = 503;
  }
};
// It says more than fits.
struct too_much {
  std::string_view answer_refusal(const web::refused& why) const noexcept {
    static const std::string much(100'000, 'x');
    return why.status == 400 ? std::string_view(much) : "short";
  }
};
struct with_a_success {
  web::with_status<std::string_view> answer_refusal(const web::refused& why) const noexcept {
    return {static_cast<std::uint16_t>(why.status == 404 ? 200 : 401), why.text};
  }
};
} // namespace

TEST_CASE("web server refusals: a failure's status is the error handler's, its body the form's") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string fault = co_await answer_to(on.net, asks("/broken"));
        CHECK_EQ(brief(fault), R"(503 {"error":"busy"})");
        on.stop();
      },
      in_json{}, away_is_busy{});
}

namespace {
// The path of what is refused, for the test to see which request the form was asked about.
struct names_the_path {
  std::string_view answer_refusal(const web::refused& why) const noexcept {
    return why.head == nullptr ? "of nobody" : why.head->target;
  }
};
// Writes a page of its own for a failure.
struct own_page {
  static void answer_failure(const http::request_head&, const std::exception*,
                             http::response& rs) noexcept {
    (void)rs.write("own page");
  }
};
// Lets the request go before it refuses, and fills the memory that it lay in.
web::not_found_t forgets(const http::request& rq) {
  static std::string filled;
  {
    alloc::arena mine(*rq.arena().memory());
    rq.take_arena(mine);
  }
  filled.assign(5000, 'x');
  return web::not_found();
}
web::not_found_t forgets_and_throws(const http::request& rq) {
  (void)forgets(rq);
  raise<io_failure>(errc::timed_out);
}
// Its status is none, so the server refuses in its place.
web::status forgets_and_errs(const http::request& rq) {
  (void)forgets(rq);
  return {700};
}
struct forgetful_api
    : web::routes<web::get<"/forgets", forgets>, web::get<"/broken", broken>,
                  web::get<"/throws", forgets_and_throws>, web::get<"/errs", forgets_and_errs>> {};
} // namespace

TEST_CASE("web server refusals: the form sees the request, but not one that its handler let go") {
  scene at;
  play<forgetful_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string none = co_await answer_to(on.net, asks("/none?of=these"));
        CHECK_EQ(brief(none), "404 /none?of=these");
        const std::string fault = co_await answer_to(on.net, asks("/broken"));
        CHECK_EQ(brief(fault), "500 /broken");
        const std::string gone = co_await answer_to(on.net, asks("/forgets"));
        CHECK_EQ(brief(gone), "404 of nobody");
        const std::string gone_too = co_await answer_to(on.net, asks("/throws"));
        CHECK_EQ(brief(gone_too), "500 of nobody");
        const std::string gone_as_well = co_await answer_to(on.net, asks("/errs"));
        CHECK_EQ(brief(gone_as_well), "500 of nobody");
        on.stop();
      },
      names_the_path{});
}

TEST_CASE("web server refusals: a page that the error handler writes itself stays") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string fault = co_await answer_to(on.net, asks("/broken"));
        CHECK_EQ(brief(fault), "500 own page");
        on.stop();
      },
      in_json{}, own_page{});
}

TEST_CASE("web server refusals: behind a password the form is for who is signed in") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        std::string password;
        for (const std::string& line : on.net.told())
          if (const std::string_view shows = "the password is "; line.starts_with(shows))
            password = line.substr(shows.size(), 14);
        const std::string mine =
            "Authorization: " + web::testing::detail::basic_field(password) + "\r\n";
        const std::string none = co_await answer_to(on.net, asks("/none", mine));
        CHECK_EQ(brief(none), R"(404 {"error":"not_found"})");
        const std::string bad_chunk =
            asks("/none", mine + "Transfer-Encoding: chunked\r\n") + "z\r\n";
        const std::string own = co_await answer_to(on.net, bad_chunk);
        CHECK_EQ(brief(own), R"(400 {"error":"bad_request"})");
        const std::string stranger = co_await answer_to(on.net, asks("/none"));
        CHECK(stranger.starts_with("HTTP/1.1 403 "));
        CHECK(!has(stranger, "error"));
        const std::string unread = co_await answer_to(on.net, "GET\r\n\r\n");
        CHECK_EQ(brief(unread), "400 malformed request line\n");
        on.stop();
      },
      in_json{}, web::password{});
}

TEST_CASE("web server refusals: behind a password a connection too many hears nothing of the "
          "program") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        caller first(on.net), over(on.net);
        (void)co_await first.connect();
        (void)co_await over.connect();
        CHECK_EQ(brief(co_await over.hear()), "503 ");
        on.stop();
      },
      in_json{}, web::password{}, web::limits{.connections = 1});
}

TEST_CASE("web server refusals: a form that has no room leaves the reason phrase") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string line = co_await answer_to(on.net, "GET\r\n\r\n");
        CHECK_EQ(brief(line), "400 Bad Request\n");
        caller one(on.net), over(on.net);
        (void)co_await one.connect();
        (void)co_await over.connect();
        const std::string busy = co_await over.hear(1_s);
        CHECK_EQ(brief(busy), "503 short");
        on.stop();
      },
      too_much{}, web::limits{.connections = 1});
}

TEST_CASE("web server refusals: no form makes a refusal a success, or a 401 without a challenge") {
  scene at;
  play<plain_api>(
      at,
      [](scene& on) -> task<void> {
        const std::string none = co_await answer_to(on.net, asks("/none"));
        CHECK_EQ(brief(none), "404 Not Found\n"); // and it said nothing: `text` is the server's
        const std::string line = co_await answer_to(on.net, "GET\r\n\r\n");
        CHECK_EQ(brief(line), "400 malformed request line");
        on.stop();
      },
      with_a_success{});
}
