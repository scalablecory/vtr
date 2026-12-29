// The words of outcomes (results.hpp), and a state object that writes the refusals
// (refusals.hpp), at the router alone. What a server refuses itself, streams, bodies and a
// table with filters are in web-server's web_server_refusals_test.
#include "web_fixture.hpp"

#include <string_view>
#include <type_traits>
#include <vtr/testing/testing.hpp>
#include <vtr/web/refusals.hpp>
#include <vtr/web/router.hpp>

using namespace vtr;
using web_test::fixture;

namespace {

struct hall {};
using sold = web::result<std::string_view, web::not_found_t, web::status_of<409, "sold_out">,
                         web::status_of<409, "not_yet_open">, web::conflict_t>;
sold sell(hall&, unsigned number) {
  switch (number) {
  case 1:
    return web::status_of<409, "sold_out">{};
  case 2:
    return web::status_of<409, "not_yet_open">{};
  case 3:
    return web::conflict();
  case 4:
    return web::not_found();
  default:
    return std::string_view("sold\n");
  }
}
using pass = web::result<std::string_view, web::unauthorized_t<"Bearer">,
                         web::unauthorized_t<"Bearer", "expired">>;
pass enter(hall&, unsigned number) {
  if (number == 1)
    return web::unauthorized<"Bearer">();
  return web::unauthorized<"Bearer", "expired">();
}
web::status_of<423, "locked"> locked(hall&) { return {}; }

struct hall_api : web::routes<web::get<"/seats/{n}", sell>, web::get<"/door/{n}", enter>,
                              web::get<"/safe", locked>> {};

// Writes what it was asked about.
struct tells_all {
  mutable unsigned asked = 0;
  std::string_view answer_refusal(const web::refused& why) const noexcept {
    ++asked;
    return why.word.empty() ? why.head->target : why.word;
  }
};

// Which outcomes a result takes.
template <class Outcome, class... Declared>
constexpr bool takes = std::is_constructible_v<web::result<int, Declared...>, Outcome>;
using one = web::status_of<409, "one">;
using other = web::status_of<409, "other">;

} // namespace

TEST_CASE("web refusals: an outcome's word is the text of its answer") {
  fixture f;
  hall h;
  web::router<hall_api, hall> r(h);
  const auto sold_out = f.send(r, "GET", "/seats/1");
  CHECK_EQ(sold_out.status, 409);
  CHECK_EQ(sold_out.body, "sold_out\n");
  CHECK_EQ(sold_out.content_type, "text/plain; charset=utf-8");
  const auto not_yet = f.send(r, "GET", "/seats/2");
  CHECK_EQ(not_yet.status, 409);
  CHECK_EQ(not_yet.body, "not_yet_open\n");
  const auto bare = f.send(r, "GET", "/seats/3");
  CHECK_EQ(bare.status, 409);
  CHECK_EQ(bare.body, "Conflict\n");
  CHECK_EQ(f.send(r, "GET", "/seats/4").body, "Not Found\n");
  CHECK_EQ(f.send(r, "GET", "/seats/5").body, "sold\n");
  const auto safe = f.send(r, "GET", "/safe");
  CHECK_EQ(safe.status, 423);
  CHECK_EQ(safe.body, "locked\n");
}

TEST_CASE("web refusals: a 401 with a word keeps its challenge") {
  fixture f;
  hall h;
  web::router<hall_api, hall> r(h);
  const auto nobody = f.send(r, "GET", "/door/1");
  CHECK_EQ(nobody.status, 401);
  CHECK_EQ(nobody.body, "Unauthorized\n");
  CHECK_EQ(nobody.www_authenticate, "Bearer");
  const auto old = f.send(r, "GET", "/door/2");
  CHECK_EQ(old.status, 401);
  CHECK_EQ(old.body, "expired\n");
  CHECK_EQ(old.www_authenticate, "Bearer");
}

TEST_CASE("web refusals: a result takes the outcomes that it declares, by their words too") {
  CHECK(takes<one, one, other>);
  CHECK(!takes<one, other>);
  CHECK(!takes<one, web::conflict_t>);
  CHECK(!takes<web::conflict_t, one>);
  // One that declares none could not say the word.
  CHECK(!takes<one>);
  CHECK(takes<web::conflict_t>);
  CHECK(!std::is_convertible_v<one, web::status>);
  CHECK(std::is_convertible_v<web::conflict_t, web::status>);
}

TEST_CASE("web refusals: a state object with answer_refusal is asked once for each refusal, and "
          "for nothing else") {
  fixture f;
  hall h;
  const tells_all form;
  web::router<hall_api, hall, const tells_all> r(h, form);
  CHECK_EQ(f.send(r, "GET", "/seats/1").body, "sold_out");
  CHECK_EQ(f.send(r, "GET", "/seats/3").body, "/seats/3");
  CHECK_EQ(f.send(r, "GET", "/nowhere?a=b").body, "/nowhere?a=b");
  const auto wrong = f.send(r, "DELETE", "/safe");
  CHECK_EQ(wrong.status, 405);
  CHECK_EQ(wrong.body, "/safe");
  CHECK(wrong.has_allow);
  const auto old = f.send(r, "GET", "/door/2");
  CHECK_EQ(old.body, "expired");
  CHECK_EQ(old.www_authenticate, "Bearer");
  CHECK_EQ(form.asked, 5u);
  const auto good = f.send(r, "GET", "/seats/5");
  CHECK_EQ(good.status, 200);
  CHECK_EQ(good.body, "sold\n");
  CHECK_EQ(form.asked, 5u);
}
