// Prepared heads (detail/heads.hpp): which responses the router answers with a head
// prepared at compile time (http::prepared_head of a text_head), which it leaves to the
// server, and the heads it lists for http2 (router::prepared_heads). That such a head is
// byte for byte the head the server would write is web_serve_test's (HTTP/1.1) and
// web_h2_test's (HTTP/2).
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <vtr/http/prepared.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/router.hpp>

#include "web_fixture.hpp"

namespace web = vtr::web;
namespace http = vtr::http;
using std::string_view_literals::operator""sv;
using web_test::fixture;

namespace {

// A body type an adapter writes with its own content type (results.hpp's body_writer).
struct csv {
  std::string_view text;
};

} // namespace

template <>
struct vtr::web::body_writer<csv> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const csv& value) noexcept {
    rs.content_type = "text/csv";
    (void)rs.write(value.text);
  }
};

namespace {

std::string_view text() { return "text"; }
web::result<std::string_view, web::conflict_t> clash(std::uint32_t id) {
  if (id == 1)
    return web::conflict();
  return "free"sv;
}
web::status any(std::uint32_t code) { return {static_cast<std::uint16_t>(code)}; }
web::created_with<std::string_view> made() { return web::created("made"sv, "/made/1"); }
csv table() { return {"a,b"}; }
// Binds the response: it may set its own fields, so the router uses no head for it.
web::result<std::string_view, web::status_of<451>> own(http::response& rs) {
  rs.content_type = "text/html";
  return "<p>own</p>"sv;
}

using api =
    web::routes<web::get<"/text", text>, web::get<"/clash/{id}", clash>,
                web::get<"/any/{code}", any>, web::post<"/made", made>, web::get<"/table", table>,
                web::get<"/own", own>, web::post<"/typed", text, web::content_type<"text/csv">>>;
using router_t = web::router<api>;

template <std::uint16_t Code>
const char* image_of() {
  return http::prepared_head<web::detail::text_head<Code>>.bytes.data();
}

template <class List, class H>
struct listed;
template <class... L, class H>
struct listed<http::head_list<L...>, H> : std::bool_constant<(std::is_same_v<L, H> || ...)> {};
// The first head a head_list holds.
template <class List>
struct first_of;
template <class F, class... L>
struct first_of<http::head_list<F, L...>> {
  using type = F;
};
template <class List>
using first_head = typename first_of<List>::type;

template <std::uint16_t Code>
constexpr bool lists = listed<router_t::prepared_heads, web::detail::text_head<Code>>::value;

} // namespace

TEST_CASE("web heads: a text result uses the prepared 200 head") {
  fixture f;
  router_t r;
  const auto a = f.send(r, "GET", "/text");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.body, "text"sv);
  CHECK(a.head == image_of<200>());
}

TEST_CASE("web heads: a declared outcome and web::created use their statuses' heads") {
  fixture f;
  router_t r;
  const auto c = f.send(r, "GET", "/clash/1");
  CHECK_EQ(c.status, 409);
  CHECK(c.head == image_of<409>());
  const auto ok = f.send(r, "GET", "/clash/2");
  CHECK_EQ(ok.status, 200);
  CHECK(ok.head == image_of<200>());
  const auto m = f.send(r, "POST", "/made");
  CHECK_EQ(m.status, 201);
  CHECK(m.head == image_of<201>());
}

TEST_CASE("web heads: a run-time status uses a head the table names, else none") {
  fixture f;
  router_t r;
  const auto listed = f.send(r, "GET", "/any/409");
  CHECK_EQ(listed.status, 409);
  CHECK(listed.head == image_of<409>());
  const auto unlisted = f.send(r, "GET", "/any/418");
  CHECK_EQ(unlisted.status, 418);
  CHECK(unlisted.head == nullptr);
}

TEST_CASE("web heads: the router's refusals use their heads") {
  fixture f;
  router_t r;
  const auto missing = f.send(r, "GET", "/nowhere");
  CHECK_EQ(missing.status, 404);
  CHECK(missing.head == image_of<404>());
  const auto method = f.send(r, "DELETE", "/text");
  CHECK_EQ(method.status, 405);
  CHECK(method.head == image_of<405>());
  CHECK_EQ(method.allow, "GET, HEAD"sv);
  const auto brew = f.send(r, "BREW", "/text");
  CHECK_EQ(brew.status, 501);
  CHECK(brew.head == image_of<501>());
  const auto bad = f.send(r, "GET", "*");
  CHECK_EQ(bad.status, 400);
  CHECK(bad.head == image_of<400>());
  const auto options = f.send(r, "OPTIONS", "*");
  CHECK_EQ(options.status, 200);
  CHECK(options.head == image_of<200>());
  const auto untyped = f.send(r, "POST", "/typed", {{"Content-Type", "text/plain"}});
  CHECK_EQ(untyped.status, 415);
  CHECK(untyped.head == image_of<415>());
}

TEST_CASE("web heads: a body type's own content type and a handler binding the response get "
          "no head") {
  fixture f;
  router_t r;
  const auto t = f.send(r, "GET", "/table");
  CHECK_EQ(t.status, 200);
  CHECK_EQ(t.content_type, "text/csv"sv);
  CHECK(t.head == nullptr);
  const auto o = f.send(r, "GET", "/own");
  CHECK_EQ(o.status, 200);
  CHECK_EQ(o.content_type, "text/html"sv);
  CHECK(o.head == nullptr);
}

TEST_CASE("web heads: the router lists the heads its routes and refusals use, and no other") {
  CHECK(lists<200>);
  CHECK(lists<201>);
  CHECK(lists<409>);
  CHECK(lists<400>);
  CHECK(lists<404>);
  CHECK(lists<405>);
  CHECK(lists<500>);
  CHECK(lists<501>);
  CHECK(lists<415>);  // the content_type predicate's failure
  CHECK(!lists<413>); // no body route
  CHECK(!lists<418>); // a run-time status no route declares
  CHECK(!lists<451>); // declared by a handler that binds the response
  CHECK(std::is_same_v<http::heads_of_t<router_t>, router_t::prepared_heads>);
}

TEST_CASE("web heads: a plain table lists its handlers' 200 before the router's refusals") {
  // use_text_head walks the list in order, so the common answer is found first.
  using plain = web::router<web::routes<web::get<"/text", text>>>;
  constexpr bool first_200 =
      std::is_same_v<first_head<plain::prepared_heads>, web::detail::text_head<200>>;
  CHECK(first_200);
}

TEST_CASE("web heads: a status without content has a head without Content-Type") {
  CHECK_EQ(std::string_view(http::prepared_head<web::detail::text_head<204>>.view().image),
           "HTTP/1.1 204 No Content\r\n"sv);
  CHECK_EQ(std::string_view(http::prepared_head<web::detail::text_head<404>>.view().image),
           "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain; charset=utf-8\r\n"sv);
}
