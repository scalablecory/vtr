// web::serve with a password on a made-up network: who gets in, what a stranger gets and costs,
// where the password stays, and what the program's user hears. It uses nothing of TLS, which
// web_server_password_footprint holds.
#include "lamp_house.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/web/errors.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/testing/caller.hpp>

using namespace lamp_house;

namespace {

constexpr std::string_view password_file = "house.password";
const web::password kept{.kept = web::kept_in(password_file)};

std::string& file_text(made_up_network& net, std::string& room) {
  const auto& bytes = net.files()[std::string(password_file)].bytes;
  room.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  return room;
}
void put_file(made_up_network& net, std::string_view text) {
  const auto bytes = std::as_bytes(std::span(text));
  net.files()[std::string(password_file)].bytes.assign(bytes.begin(), bytes.end());
}
// The password that the server said last.
std::string password_of(made_up_network& net) {
  constexpr std::string_view shows = "the password is ";
  std::string last;
  for (const std::string& line : net.told())
    if (line.starts_with(shows))
      last = line.substr(shows.size(), 14);
  return last;
}
constexpr std::string_view the_form = "/?vtr-password-form-8d2f41c6";
// A form as a browser sends it: the page's own, of somebody who wants /porch, or another one.
std::string form(std::string_view body, std::string_view more = "Accept: text/html\r\n",
                 std::string_view target = the_form) {
  const std::string_view to =
      target == the_form && !body.starts_with("to=") ? "to=%2Fporch&" : std::string_view();
  const std::string all = std::string(to) + std::string(body);
  return "POST " + std::string(target) + " HTTP/1.1\r\nHost: localhost:8080\r\n" +
         std::string(more) + "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: " +
         std::to_string(all.size()) + "\r\n\r\n" + all;
}
std::string right_field(made_up_network& net) {
  return "Authorization: " + web::testing::detail::basic_field(password_of(net)) + "\r\n";
}
std::string with(std::string_view fields, std::string_view line = "GET /porch HTTP/1.1") {
  return std::string(line) + "\r\nHost: localhost:8080\r\n" + std::string(fields) + "\r\n";
}
std::string field_of(std::string_view answer, std::string_view name) {
  const std::string start = "\r\n" + std::string(name) + ": ";
  const std::size_t at = answer.find(start);
  if (at == std::string_view::npos)
    return {};
  const std::size_t from = at + start.size();
  return std::string(answer.substr(from, answer.find("\r\n", from) - from));
}
std::string cookie_of(std::string_view answer) {
  const std::string all = field_of(answer, "Set-Cookie");
  return all.substr(0, all.find(';'));
}
unsigned count(const std::vector<std::string>& told, std::string_view part) {
  return static_cast<unsigned>(
      std::ranges::count_if(told, [&](const std::string& line) { return has(line, part); }));
}
template <class... Option>
std::string why_not(scene& at, const Option&... option) {
  try {
    io::cancel_source stop;
    net::run(at.net, [&](auto& net) {
      return web::serve<lamp_api>(net, at.home, option..., stop.token());
    });
  } catch (const vtr::failure& e) {
    return e.what();
  }
  return "it served";
}
task<void> stops(scene& on) {
  on.stop();
  co_return;
}

} // namespace

TEST_CASE("web server password: a browser signs in once, by the page at the address it opened") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        on.got.push_back(co_await answer_to(on.net, with("Accept: text/html\r\n")));
        on.got.push_back(co_await answer_to(on.net, form("name=owner&password=not-it")));
        on.got.push_back(
            co_await answer_to(on.net, form("name=owner&password=" + password_of(on.net))));
        const std::string cookie = "Cookie: " + cookie_of(on.got[2]) + "\r\n";
        on.got.push_back(co_await answer_to(on.net, with(cookie)));
        on.got.push_back(co_await answer_to(on.net, with(cookie, "PUT /porch/on HTTP/1.1")));
        on.stop();
      },
      web::password{});
  REQUIRE(at.got.size() == 5u);
  CHECK(at.got[0].starts_with("HTTP/1.1 403 "));
  CHECK(has(at.got[0], "<h1>localhost asks for its password</h1><p>Whoever set it up"));
  CHECK_EQ(field_of(at.got[0], "Content-Type"), "text/html; charset=utf-8");
  CHECK_EQ(field_of(at.got[0], "Cache-Control"), "no-store");
  CHECK_EQ(field_of(at.got[0], "Content-Security-Policy"),
           "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; base-uri 'none'; "
           "frame-ancestors 'none'");
  CHECK_EQ(field_of(at.got[0], "Set-Cookie"), "");
  CHECK_EQ(field_of(at.got[0], "WWW-Authenticate"), ""); // it opens a browser's window
  CHECK(has(at.got[0], "\r\nContent-Length: "));
  CHECK(at.got[1].starts_with("HTTP/1.1 403 "));
  CHECK(has(at.got[1], "That is not the password."));
  for (const int page : {0, 1}) // after a wrong one it is still known where to go
    CHECK(has(at.got[page], "action='/?vtr-password-form-8d2f41c6'><input type=hidden name=to "
                            "value='/porch'>"));
  CHECK_EQ(field_of(at.got[1], "Set-Cookie"), "");
  CHECK(at.got[2].starts_with("HTTP/1.1 303 "));
  CHECK_EQ(field_of(at.got[2], "Location"), "/porch");
  CHECK_EQ(field_of(at.got[2], "Cache-Control"), "no-store");
  CHECK(cookie_of(at.got[2]).starts_with("vtr-8080="));
  CHECK(at.got[3].ends_with("\r\n\r\noff"));
  CHECK(at.got[4].starts_with("HTTP/1.1 204 "));
  CHECK(at.home.lamp);
}

TEST_CASE("web server password: a stranger learns no path, and changes nothing") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        for (const char* line :
             {"GET / HTTP/1.1", "GET /porch HTTP/1.1", "GET /nowhere HTTP/1.1",
              "PUT /porch/on HTTP/1.1", "DELETE /porch HTTP/1.1", "OPTIONS * HTTP/1.1",
              "GET /broken HTTP/1.1", "GET /think HTTP/1.1", "GET /news HTTP/1.1",
              "POST /porch HTTP/1.1", "BREW /porch HTTP/1.1"})
          on.got.push_back(co_await answer_to(on.net, with("", line)));
        on.got.push_back(co_await answer_to(on.net, with("", "HEAD /porch HTTP/1.1")));
        on.stop();
      },
      web::password{});
  REQUIRE(at.got.size() == 12u);
  const auto after_date = [](std::string text) {
    const std::size_t date = text.find("\r\nDate: ");
    return date == std::string::npos ? text : text.erase(date, text.find("\r\n", date + 2) - date);
  };
  for (std::size_t i = 0; i < 11; ++i) {
    CHECK_EQ(after_date(at.got[i]), after_date(at.got[0]));
    CHECK(at.got[i].starts_with("HTTP/1.1 403 "));
  }
  CHECK(at.got[0].ends_with("as curl does with: -u :PASSWORD\n"));
  CHECK_EQ(field_of(at.got[0], "Content-Security-Policy"), "");
  // A HEAD has the same fields, and no content.
  CHECK(at.got[11].ends_with("\r\n\r\n"));
  CHECK_EQ(field_of(at.got[11], "Content-Length"), field_of(at.got[0], "Content-Length"));
  CHECK(!at.home.lamp);
  CHECK_EQ(at.home.most_thinking, 0);
  CHECK_EQ(count(at.net.told(), "failed"), 0u);
  CHECK_EQ(count(at.net.told(), "wrong password"), 0u); // who sends none tries none
}

TEST_CASE("web server password: what the server refuses anyway is refused first") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        on.got.push_back(co_await answer_to(on.net, get("/porch", "lamp.example")));
        // Another website's page signs nobody in, not even with the right password.
        on.got.push_back(co_await answer_to(
            on.net, form("password=" + password_of(on.net),
                         "Origin: http://evil.example\r\nAccept: text/html\r\n")));
        on.got.push_back(co_await answer_to(
            on.net, form("password=" + password_of(on.net),
                         "Origin: http://localhost:8080\r\nAccept: text/html\r\n")));
        on.stop();
      },
      web::password{});
  REQUIRE(at.got.size() == 3u);
  CHECK(at.got[0].starts_with("HTTP/1.1 421 "));
  CHECK(at.got[1].starts_with("HTTP/1.1 403 "));
  CHECK(has(at.got[1], "A page of another website sent this request"));
  CHECK_EQ(cookie_of(at.got[1]), "");
  CHECK(at.got[2].starts_with("HTTP/1.1 303 "));
}

TEST_CASE("web server password: a stranger is refused while others have all the places") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        const std::string right =
            "Authorization: " + web::testing::detail::basic_field(password_of(on.net)) + "\r\n";
        (void)co_await one.say(with(right, "GET /think HTTP/1.1"));
        (void)co_await on.sleep(100_ms);
        on.got.push_back(co_await answer_to(on.net, with("Accept: text/html\r\n")));
        on.got.push_back(co_await one.hear(5_s));
        on.got.push_back(co_await answer_to(on.net, with(right)));
        on.stop();
      },
      web::password{}, web::limits{.requests = 1});
  REQUIRE(at.got.size() == 3u);
  CHECK(at.got[0].starts_with("HTTP/1.1 503 "));
  CHECK_EQ(field_of(at.got[0], "Retry-After"), "1");
  CHECK(at.got[1].ends_with("thought"));
  CHECK(at.got[2].ends_with("off")); // the place is free again
}

namespace {
constexpr int all_places = 4;
// As many forms as there are places, each without its end; then the one with the password comes.
task<void> half_forms_and_the_owner(scene& on) {
  const std::string whole = form("password=x");
  std::vector<std::unique_ptr<caller>> strangers;
  for (int i = 0; i < all_places; ++i) {
    strangers.push_back(std::make_unique<caller>(on.net));
    (void)co_await strangers.back()->connect();
    (void)co_await strangers.back()->say(whole.substr(0, whole.size() - 1));
  }
  (void)co_await on.sleep(100_ms);
  on.got.push_back(co_await answer_to(on.net, with(right_field(on.net))));
  (void)co_await strangers.front()->say("x"); // it was waiting for no more than that
  on.got.push_back(co_await strangers.front()->hear());
  on.stop();
  on.got.push_back(co_await strangers.back()->hear(1_min));
  CHECK(strangers.back()->closed);
}
} // namespace

TEST_CASE("web server password: strangers take no place from who has the password") {
  scene at;
  play(at, half_forms_and_the_owner, web::password{}, web::limits{.requests = all_places});
  REQUIRE(at.got.size() == 3u);
  CHECK(at.got[0].ends_with("off"));
  CHECK(at.got[1].starts_with("HTTP/1.1 403 "));
}

TEST_CASE("web server password: the server's end waits for no form that is still on its way") {
  scene at;
  play(at, half_forms_and_the_owner, web::password{});
  CHECK(at.ended - at.stopped < 100_ms); // web::times::last_answers is the longest else
  REQUIRE(at.got.size() == 3u);
  CHECK_EQ(at.got[2], "");
}

TEST_CASE("web server password: nor for one that is longer than the page's") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        const std::string whole = form("password=" + std::string(5'000, 'x'));
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(whole.substr(0, whole.size() - 1));
        on.got.push_back(co_await one.hear(100_ms));
        on.stop();
        on.got.push_back(co_await one.hear(1_min));
        CHECK(one.closed);
      },
      web::password{});
  CHECK(at.ended - at.stopped < 100_ms);
  REQUIRE(at.got.size() == 2u);
  CHECK_EQ(at.got[0], "");
  CHECK_EQ(at.got[1], "");
}

TEST_CASE("web server password: signing in leads to the longest address, or to the first page") {
  scene at;
  static const std::string longest = "/" + std::string(web::detail::most_own_path - 1, 'a');
  play(
      at,
      [](scene& on) -> task<void> {
        for (const std::string& target : {longest, longest + "a"}) {
          on.got.push_back(co_await answer_to(
              on.net, with("Accept: text/html\r\n", "GET " + target + " HTTP/1.1")));
          on.got.push_back(co_await answer_to(
              on.net, form("to=%2F" + target.substr(1) + "&password=" + password_of(on.net))));
        }
        on.stop();
      },
      web::password{});
  REQUIRE(at.got.size() == 4u);
  CHECK(has(at.got[0], "name=to value='" + longest + "'>"));
  CHECK(!has(at.got[0], "It leads to the first page here"));
  CHECK(at.got[1].starts_with("HTTP/1.1 303 "));
  CHECK_EQ(field_of(at.got[1], "Location"), longest);
  CHECK(cookie_of(at.got[1]).starts_with("vtr-8080="));
  CHECK(has(at.got[2], "name=to value='/'>"));
  CHECK(has(at.got[2], "It leads to the first page here"));
  CHECK(at.got[3].starts_with("HTTP/1.1 303 "));
  CHECK_EQ(field_of(at.got[3], "Location"), "/");
  CHECK(cookie_of(at.got[3]).starts_with("vtr-8080="));
}

namespace {
struct notes {
  int posts = 0;
  std::string body;
};
std::string_view note(notes& home, const http::request& rq) {
  ++home.posts;
  home.body.assign(reinterpret_cast<const char*>(rq.body.data()), rq.body.size());
  return "noted";
}
struct notes_api : web::routes<web::post<"/", note>, web::post<"/porch", note>> {};
} // namespace

TEST_CASE("web server password: the page's form never reaches the program") {
  made_up_network net;
  put_file(net, "k7qm-x3fd-9tzp\n");
  notes home;
  auto lamp = web::testing::caller<notes_api>(net, home, kept);
  const std::string password = "k7qm-x3fd-9tzp";
  const auto sends = [](auto&& who, const std::string& body) {
    return who.post(the_form, body, {{"Content-Type", "application/x-www-form-urlencoded"}});
  };
  // Two tabs show the page. The first has signed in, and the second sends its form with the
  // cookie; and once more, with a wrong password.
  const auto first = sends(lamp.stranger(), "to=%2Fporch&password=" + password);
  CHECK_EQ(first.status, 303);
  const auto second = sends(lamp, "to=%2Fporch%3Fa%3D1&password=" + password);
  CHECK_EQ(second.status, 303);
  CHECK_EQ(second.field("Location"), "/porch?a=1");
  const auto third = sends(lamp, "to=%2Fporch&password=wrong");
  CHECK_EQ(third.status, 303);
  CHECK_EQ(third.field("Location"), "/porch");
  CHECK_EQ(third.field("Set-Cookie"), "");
  // Made up by a stranger, its mark leads to the page that asks.
  CHECK_EQ(sends(lamp.stranger(), "a=b").status, 403);
  CHECK_EQ(home.posts, 0);
  CHECK_EQ(count(lamp.told(), "wrong password"), 0u);
}

TEST_CASE("web server password: the program's own form may have a field named password") {
  made_up_network net;
  put_file(net, "k7qm-x3fd-9tzp\n");
  notes home;
  auto lamp = web::testing::caller<notes_api>(net, home, kept);
  const std::string body = "ssid=home&password=wlan-secret";
  const auto sends = [&](auto&& who, std::string_view to) {
    return who.post(to, body, {{"Content-Type", "application/x-www-form-urlencoded"}}).status;
  };
  CHECK_EQ(sends(lamp, "/porch"), 200);
  CHECK_EQ(home.body, body);
  // From somebody whose cookie is gone it is no try, not even with the server's password in it.
  CHECK_EQ(sends(lamp.stranger(), "/porch"), 403);
  CHECK_EQ(lamp.stranger()
               .post("/porch", "password=k7qm-x3fd-9tzp",
                     {{"Content-Type", "application/x-www-form-urlencoded"}})
               .status,
           403);
  CHECK_EQ(home.posts, 1);
  CHECK_EQ(count(lamp.told(), "wrong password"), 0u);
}

namespace {
std::string_view kept_a_day(house&, http::response& rs) {
  (void)rs.add_field("cache-control", "max-age=86400");
  return "picture";
}
web::handler_task<std::string_view> kept_later(web::arena&, house& home, http::response& rs) {
  (void)co_await home.loop->sleep_for(1_ms);
  (void)rs.add_field("Cache-Control", "no-store");
  co_return "secret";
}
struct picture_head {
  static constexpr std::uint16_t status = 200;
  static constexpr auto fields() noexcept {
    return std::array{http::field{"Content-Type", "image/png"},
                      http::field{"cache-control", "immutable"}};
  }
};
std::string_view picture(house&, http::response& rs) {
  (void)rs.use(http::prepared_head<picture_head>.view());
  return "picture";
}
struct caching_api : web::routes<web::get<"/porch", porch>, web::get<"/think", think>,
                                 web::get<"/day", kept_a_day>, web::get<"/later", kept_later>,
                                 web::get<"/picture", picture>, web::events<"/news", news>> {};
} // namespace

TEST_CASE("web server password: no cache keeps a page behind it, unless the program says so") {
  made_up_network net;
  house home{.loop = &net.loop()};
  auto lamp = web::testing::caller<caching_api>(net, home, web::password{});
  constexpr std::string_view ours = "private, no-cache";
  const auto says = [](const web::testing::served_answer& answer) {
    std::string all;
    for (const auto& [name, value] : answer.fields)
      if (http::iequal(name, "Cache-Control"))
        all += value + ";";
    return all;
  };
  for (const char* page : {"/porch", "/think", "/nowhere"})
    CHECK_EQ(says(lamp.get(page)), std::string(ours) + ";");
  CHECK_EQ(says(lamp.get("/day")), "max-age=86400;");
  CHECK_EQ(says(lamp.get("/later")), "no-store;");
  CHECK_EQ(says(lamp.get("/picture")), "immutable;"); // in a prepared head
  CHECK_EQ(says(lamp.listen("/news", 1_s)), "no-cache;");
  // Without a password the server says nothing of it.
  made_up_network open;
  house other{.loop = &open.loop()};
  auto plain = web::testing::caller<caching_api>(open, other);
  CHECK_EQ(plain.get("/porch").field("Cache-Control"), "");
}

TEST_CASE("web server password: a stranger's body is thrown away, and the connection goes on") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        const std::string right =
            "Authorization: " + web::testing::detail::basic_field(password_of(on.net)) + "\r\n";
        const std::string body(50'000, 'x');
        (void)co_await one.say(
            with("Content-Length: 50000\r\nContent-Type: text/plain\r\n", "POST /porch HTTP/1.1"));
        on.got.push_back(co_await one.hear(100_ms)); // on the head alone
        (void)co_await one.say(body + with(right));
        on.got.push_back(co_await one.hear());
        // Of a form that is longer than the page's nothing is looked at, and the longest is.
        std::string text = "to=%2Fporch&password=" + password_of(on.net) + "&more=";
        const auto padded = [&](std::size_t size) {
          return text.substr(12) + std::string(size - text.size(), 'x');
        };
        on.got.push_back(co_await answer_to(on.net, form(padded(1025))));
        on.got.push_back(co_await answer_to(on.net, form(padded(1024))));
        // One that comes in pieces, a chunk each.
        std::string chunked = with("Accept: text/html\r\nTransfer-Encoding: chunked\r\n"
                                   "Content-Type: application/x-www-form-urlencoded\r\n",
                                   "POST /?vtr-password-form-8d2f41c6 HTTP/1.1");
        for (const char c : text)
          chunked += std::string("1\r\n") + c + "\r\n";
        on.got.push_back(co_await answer_to(on.net, chunked + "0\r\n\r\n"));
        // Its start would be the page's form, and the last piece is too much.
        caller slow(on.net);
        (void)co_await slow.connect();
        (void)co_await slow.say(chunked);
        on.got.push_back(co_await slow.hear(100_ms));
        (void)co_await slow.say("400\r\n" + std::string(1024, 'x') + "\r\n0\r\n\r\n");
        on.got.push_back(co_await slow.hear());
        on.stop();
      },
      web::password{});
  REQUIRE(at.got.size() == 7u);
  CHECK_EQ(at.got[5], "");
  CHECK(at.got[6].starts_with("HTTP/1.1 403 "));
  CHECK(at.got[0].starts_with("HTTP/1.1 403 "));
  CHECK(at.got[1].starts_with("HTTP/1.1 200 "));
  CHECK(at.got[1].ends_with("off"));
  CHECK(at.got[2].starts_with("HTTP/1.1 403 "));
  CHECK(has(at.got[2], "name=to value='/'>"));
  CHECK(at.got[3].starts_with("HTTP/1.1 303 "));
  CHECK(at.got[4].starts_with("HTTP/1.1 303 "));
  CHECK_EQ(field_of(at.got[4], "Location"), "/porch");
}

TEST_CASE("web server password: a form that never comes whole ends with its time") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        const std::string whole = form("password=" + password_of(on.net));
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(whole.substr(0, whole.size() - 1));
        on.got.push_back(co_await one.hear(1_min));
        CHECK(one.closed);
        on.stop();
      },
      web::password{}, web::times{.body = 3_s});
  REQUIRE(at.got.size() == 1u);
  CHECK(at.got[0].starts_with("HTTP/1.1 408 "));
  CHECK_EQ(cookie_of(at.got[0]), "");
}

namespace {
struct apologizes {
  static void answer_failure(const http::request_head&, const std::exception*,
                             http::response& rs) noexcept {
    (void)rs.write("our own page");
  }
};
static_assert(web::error_handler<apologizes>);
} // namespace

TEST_CASE("web server password: streams, waiting handlers and failures are as without it") {
  made_up_network net;
  house home{.loop = &net.loop()};
  apologizes sorry;
  auto lamp = web::testing::caller<lamp_api>(net, home, sorry, web::password{});
  CHECK_EQ(lamp.get("/porch").body, "off");
  CHECK_EQ(lamp.put("/porch/on").status, 204);
  CHECK_EQ(lamp.get("/think").body, "thought");
  CHECK(has(lamp.listen("/news", 1_s).body, "data:hello"));
  CHECK(lamp.told().empty());
  const auto broken = lamp.get("/broken");
  CHECK_EQ(broken.status, 500);
  CHECK_EQ(broken.body, "our own page");
  CHECK_EQ(count(lamp.told(), "GET /broken failed"), 1u);
  CHECK_EQ(lamp.get("/nowhere").status, 404);
  CHECK_EQ(lamp.get("/").field("Location"), "/porch");
}

TEST_CASE("web server password: a table of plain functions alone takes it too") {
  struct plain : web::routes<web::get<"/porch", porch>, web::put<"/porch/on", turn_on>> {};
  made_up_network net;
  house home;
  auto lamp = web::testing::caller<plain>(net, home, web::password{});
  const auto off = lamp.get("/porch");
  CHECK_EQ(off.body, "off");
  CHECK_EQ(off.field("Cache-Control"), "private, no-cache");
  const auto refused = lamp.stranger().put("/porch/on");
  CHECK_EQ(refused.status, 403);
  CHECK(has(refused.body, "This server asks for its password"));
  CHECK(!home.lamp);
  CHECK_EQ(lamp.put("/porch/on").status, 204);
  CHECK(home.lamp);
}

TEST_CASE("web server password: the test's caller signs in by itself, and its stranger does not") {
  made_up_network net;
  house home;
  auto lamp = web::testing::caller<lamp_api>(net, home, kept);
  for (int i = 0; i < 2; ++i) { // made, then kept
    CHECK_EQ(lamp.get("/porch").body, "off");
    CHECK_EQ(lamp.stranger().get("/porch").status, 403);
    CHECK_EQ(lamp.stranger().put("/porch/on").status, 403);
    CHECK_EQ(lamp.stranger().post("/porch", "x").status, 403);
  }
  CHECK_EQ(lamp.get("/porch", {{"Authorization", "Basic Onh4"}}).status, 403);
  CHECK_EQ(lamp.told().size(), 1u);
  CHECK_EQ(count(lamp.told(), "a wrong password came from 127.0.0.1"), 1u);
  // The test writes the file itself.
  made_up_network other;
  put_file(other, "0000-1111-2222\n");
  auto there = web::testing::caller<lamp_api>(other, home, kept);
  CHECK_EQ(there.get("/porch").status, 200);
  // It is served over http for others too, where the program says so.
  made_up_network open;
  auto everybody =
      web::testing::caller<lamp_api>(open, home, web::from_everywhere{}, web::password_over_http{});
  CHECK_EQ(everybody.get("/porch").status, 200);
  CHECK(everybody.told().empty());
}

TEST_CASE("web server password: shown at the first start, and kept in a file for its owner") {
  scene at;
  play(at, stops, kept);
  const std::string password = password_of(at.net);
  std::string room;
  CHECK_EQ(file_text(at.net, room), password + "\n");
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[0], "the password is " + password + ". It stays in house.password");
  CHECK_EQ(at.net.told()[1], "serving on http://127.0.0.1:8080/porch");
  play(at, stops, kept);
  CHECK_EQ(at.net.told()[2], "the password is in house.password");
  CHECK_EQ(file_text(at.net, room), password + "\n");
  // Its owner has removed it, or written another one.
  at.net.files().clear();
  play(at, stops, kept);
  CHECK(password_of(at.net) != password);
  put_file(at.net, "K7QM X3FD 9TZP\r\n");
  play(at, stops, kept);
  CHECK_EQ(at.net.told()[6], "the password is in house.password");
}

TEST_CASE("web server password: a browser stays signed in over a restart, until it is changed") {
  scene at;
  static std::string cookie;
  const auto signs_in = [](scene& on) -> task<void> {
    cookie = cookie_of(co_await answer_to(on.net, form("password=k7qmx3fd9tzp")));
    on.stop();
  };
  const auto comes_back = [](scene& on) -> task<void> {
    on.got.push_back(co_await answer_to(on.net, with("Cookie: " + cookie + "\r\n")));
    on.stop();
  };
  put_file(at.net, "k7qm-x3fd-9tzp\n");
  play(at, signs_in, kept);
  CHECK(!cookie.empty());
  play(at, comes_back, kept);
  put_file(at.net, "k7qm-x3fd-9tzq\n");
  play(at, comes_back, kept);
  REQUIRE(at.got.size() == 2u);
  CHECK(at.got[0].ends_with("off"));
  CHECK(at.got[1].starts_with("HTTP/1.1 403 "));
  CHECK_EQ(count(at.net.told(), "wrong password"), 0u); // an old cookie is no try
}

TEST_CASE("web server password: without a place each start has another one, and writes nothing") {
  scene at;
  play(at, stops, web::password{});
  const std::string first = password_of(at.net);
  CHECK_EQ(at.net.told()[0], "the password is " + first);
  play(at, stops, web::password{});
  CHECK(password_of(at.net) != first);
  CHECK(at.net.files().empty());
}

TEST_CASE("web server password: a file with something else in it stays, and says so") {
  scene at;
  for (const std::string& text :
       {std::string("swordfish\n"), std::string(), std::string(70, '\n'), std::string(5000, '0')}) {
    put_file(at.net, text);
    CHECK(has(why_not(at, kept), "is not one that it made: name another place, or remove it"));
    std::string room;
    CHECK_EQ(file_text(at.net, room), text);
  }
  CHECK(at.net.told().empty());
  put_file(at.net, "k7qm-x3fd-9tzp\n");
  at.net.files()[std::string(password_file)].locked = true;
  CHECK(has(why_not(at, kept), "the program's secret is there, and cannot be read"));
}

TEST_CASE("web server password: a file that others can read is told") {
  scene at;
  at.net.disk_without_rights();
  play(at, stops, kept);
  CHECK_EQ(count(at.net.told(), "house.password holds the server's password, and others on this "
                                "machine can read and change it"),
           1u);
}

namespace {
// A place as kept::value makes them, without its medium.
struct shelf {
  std::optional<web::kept_password> there;
  int saves = 0;
  task<std::optional<web::kept_password>> load() { co_return there; }
  task<void> save(web::kept_password value) {
    there = value;
    ++saves;
    co_return;
  }
};
} // namespace

TEST_CASE("web server password: a place of kept::value keeps it, and each start shows it") {
  scene at;
  shelf place;
  const web::password on_the_shelf{.kept = web::kept_in(place)};
  play(at, stops, on_the_shelf);
  const std::string first = at.net.told().at(0);
  CHECK(first.starts_with("the password is "));
  play(at, stops, on_the_shelf);
  CHECK_EQ(at.net.told().at(2), first);
  CHECK_EQ(place.saves, 1);
  REQUIRE(place.there.has_value());
  place.there->characters[3] = '-';
  CHECK(has(why_not(at, on_the_shelf), "is not one that it made"));
  CHECK_EQ(place.saves, 1);
}

TEST_CASE("web server password: wrong ones are told once a minute, with their number") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        const auto tries = [&on](std::string fields) -> task<void> {
          (void)co_await answer_to(on.net, with(std::move(fields)));
        };
        for (int i = 0; i < 3; ++i)
          co_await tries("Authorization: Basic Onh4\r\n");
        (void)co_await answer_to(on.net, form("password=x"));
        (void)co_await answer_to(on.net, with(""));
        (void)co_await on.sleep(50_s);
        co_await tries("Authorization: Basic Onh4\r\n");
        (void)co_await on.sleep(10_s);
        co_await tries("Authorization: Basic Onh4\r\n");
        CHECK_EQ(on.net.told().size(), 4u);
        co_await tries("Authorization: Basic Onh4\r\n");
        co_await tries("Authorization: Basic Onh4\r\n");
        CHECK_EQ(on.net.told().size(), 4u);
        on.stop();
      },
      web::password{});
  REQUIRE(at.net.told().size() == 5u);
  CHECK_EQ(at.net.told()[2], "a wrong password came from 127.0.0.1");
  CHECK_EQ(at.net.told()[3], "a wrong password came from 127.0.0.1 (and 4 more before)");
  // Those that no line has told are told at the server's end.
  CHECK_EQ(at.net.told()[4], "a wrong password came from 127.0.0.1 (and 1 more before)");
}

TEST_CASE("web server password: over http and for everybody, each start says who can read it") {
  constexpr std::string_view open = "it goes over http, where others on the network can read it";
  scene at;
  play(at, stops, web::from_everywhere{}, web::password_over_http{});
  CHECK_EQ(at.net.told().at(1), open);
  scene alone;
  play(alone, stops, web::password_over_http{});
  CHECK_EQ(count(alone.net.told(), open), 0u);
}

namespace lamp_house {
// The program's side, which notes that it was asked.
struct asked_handler {
  static constexpr bool pulls_body = false;
  using prepared_heads = void;
  int answers = 0, failures = 0;
  void operator()(const http::request&, http::response&) { ++answers; }
  void failure_response(const http::request_head&, const std::exception*,
                        http::response&) noexcept {
    ++failures;
  }
};
} // namespace lamp_house

TEST_CASE("web server password: no stranger gets by, even if http took them for somebody else") {
  web::detail::serving all(web::limits{}, web::times{}, nullptr);
  web::detail::visit of(all);
  web::detail::sign_in who;
  who.password.take_file(std::as_bytes(std::span("k7qm-x3fd-9tzp", 14)));
  who.make_cookie(8080, false);
  asked_handler inner;
  auto wrong = [] noexcept {};
  web::detail::guarded_handler<asked_handler, decltype(wrong)> guarded(inner, of, who, wrong);
  alloc::arena_memory memory;
  alloc::arena room(memory);
  std::byte bytes[1024];
  auto buffer = lease::borrow(bytes);
  buffer.set_region(http::response::header_room, 0);
  const std::string right = web::testing::detail::basic_field("k7qm-x3fd-9tzp");
  const http::field field{"Authorization", right};
  http::request_head head;
  for (const bool knows : {false, true}) {
    head.fields = &field;
    head.field_count = knows ? 1 : 0;
    http::response rs(buffer);
    CHECK_EQ(guarded.streams(head), !knows);
    (void)guarded(http::request(head, {}, nullptr, room), rs);
    CHECK_EQ(rs.status, knows ? 200 : 403);
    guarded.failure_response(head, nullptr, rs);
    CHECK_EQ(inner.answers, knows ? 1 : 0);
    CHECK_EQ(inner.failures, knows ? 1 : 0); // the program's page of a failure
  }
  // Nor the form of the page that asks, though who sends it has the password.
  head.method = "POST";
  head.target = the_form;
  http::response rs(buffer);
  CHECK(guarded.streams(head));
  (void)guarded(http::request(head, {}, nullptr, room), rs);
  CHECK_EQ(rs.status, 403);
  CHECK_EQ(inner.answers, 1);
}
