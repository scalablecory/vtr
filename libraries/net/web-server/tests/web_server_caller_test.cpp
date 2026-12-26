// web::testing::caller, with which a program tests its own API.
#include <span>
#include <string>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/caller.hpp>

#include "lamp_house.hpp"

using namespace lamp_house;

namespace {

std::string_view length_of(const http::request& asked, web::arena& room) {
  auto* const text = static_cast<char*>(room.allocate(20, 1));
  return {text, charconv::format_integer(asked.body.size(), std::span<char, 20>(text, 20))};
}
std::string_view colour(const http::request& asked) { return asked.head.find("X-Colour"); }

struct desk_api : web::routes<web::get<"/porch", porch>, web::put<"/porch/on", turn_on>,
                              web::get<"/think", think>, web::get<"/broken", broken>,
                              web::events<"/news", news>, web::post<"/length", length_of>,
                              web::get<"/colour", colour>> {};

} // namespace

TEST_CASE("web server caller: calls one after another, over the same objects") {
  made_up_network net;
  house home{.loop = &net.loop()};
  auto lamp = web::testing::caller<desk_api>(net, home);
  CHECK_EQ(lamp.get("/porch").body, "off");
  const auto changed = lamp.put("/porch/on");
  CHECK_EQ(changed.status, 204);
  CHECK(changed.whole);
  CHECK(home.lamp);
  const auto now = lamp.get("/porch");
  CHECK_EQ(now.status, 200);
  CHECK_EQ(now.body, "on");
  CHECK_EQ(now.field("content-type"), "text/plain; charset=utf-8");
  CHECK_EQ(now.field("X-Nothing"), "");
  CHECK_EQ(lamp.get("/nowhere").status, 404);
  CHECK_EQ(lamp.get("/think").body, "thought");
  CHECK(lamp.told().empty());
}

TEST_CASE("web server caller: bodies, fields and methods as they are given") {
  made_up_network net;
  house home;
  auto desk = web::testing::caller<desk_api>(net, home);
  CHECK_EQ(desk.post("/length", "12345").body, "5");
  CHECK_EQ(desk.post("/length").body, "0");
  CHECK_EQ(desk.post("/length", std::string(60'000, 'x')).body, "60000");
  CHECK_EQ(desk.post("/length", std::string(70'000, 'x')).status, 413);
  CHECK_EQ(desk.get("/colour", {{"X-Colour", "green"}}).body, "green");
  CHECK_EQ(desk.ask("DELETE", "/porch").status, 405);
  const auto head = desk.ask("HEAD", "/porch");
  CHECK_EQ(head.status, 200);
  CHECK(head.whole);
  CHECK(head.body.empty());
}

TEST_CASE("web server caller: a stream for a time, a failure's text, and the server's options") {
  made_up_network net;
  house home{.loop = &net.loop()};
  auto desk =
      web::testing::caller<desk_api>(net, home, web::port{81}, web::limits{.body_bytes = 3});
  const auto before = net.loop().now();
  const auto news = desk.listen("/news", 10_min);
  CHECK_EQ(news.status, 200);
  CHECK(has(news.body, "data:hello"));
  CHECK(!news.whole);
  CHECK(net.loop().now() - before >= 10_min);
  CHECK_EQ(desk.get("/broken").status, 500);
  REQUIRE(desk.told().size() == 1u);
  CHECK_EQ(desk.told()[0], "GET /broken failed: timed out");
  CHECK_EQ(desk.post("/length", "1234").status, 413);
}

TEST_CASE("web server caller: a server that does not start is the call's failure") {
  made_up_network net;
  house home;
  auto desk = web::testing::caller<desk_api>(net, home, web::limits{.requests = 0});
  bool refused = false;
  try {
    (void)desk.get("/porch");
  } catch (const invalid_argument& e) {
    refused = e.is(web::serve_error::bad_limits);
  }
  CHECK(refused);
}
